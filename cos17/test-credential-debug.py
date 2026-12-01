"""Host checks for the isolated credential diagnostic build."""
import base64
import hashlib
import importlib.util
import json
import os
import shutil
from pathlib import Path
import tempfile
import subprocess
import unittest
import zlib

HERE = Path(__file__).resolve().parent


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


prepare = load('credential_prepare', HERE / 'prepare-credential-debug.py')
config = load('credential_check', HERE / 'check-credential-debug.py')


class DiagnosticTests(unittest.TestCase):
    def bpf_sources(self, destination):
        originals = {}
        for name in ('core.c', 'cgroup.c'):
            relative = 'kernel/bpf/' + name
            data = subprocess.check_output(['git', 'show', 'HEAD:' + relative], cwd=HERE.parent)
            path = destination / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
            originals[name] = data.decode()
        return originals

    def test_bpf_tracing_retains_reclamation_and_rejects_reapplication(self):
        with tempfile.TemporaryDirectory() as temporary:
            source = Path(temporary)
            before = self.bpf_sources(source)
            prepare.instrument_bpf_lifetime(source)
            core = (source / 'kernel/bpf/core.c').read_text()
            cgroup = (source / 'kernel/bpf/cgroup.c').read_text()
            self.assertEqual(core.count('kfree_rcu(progs, rcu);'),
                             before['core.c'].count('kfree_rcu(progs, rcu);'))
            self.assertIn('if (!progs || progs == &empty_prog_array.hdr)\n\t\treturn;', core)
            self.assertEqual(cgroup.count('rcu_replace_pointer('), before['cgroup.c'].count('rcu_replace_pointer('))
            self.assertEqual(cgroup.count('bpf_prog_array_free(old_array);'),
                             before['cgroup.c'].count('bpf_prog_array_free(old_array);'))
            self.assertNotIn('pr_info(', core[len(before['core.c']):])
            self.assertIn('#define R8S_BPF_SLOTS 4096', core)
            self.assertIn('if (duplicate) {\n\t\tpr_err(', core)
            self.assertIn('r8s_bpf_array_event(progs, 1, NULL, 0, (void *)_RET_IP_);\n\tkfree_rcu(progs, rcu);', core)
            self.assertIn('r8s_bpf_array_event(new_array, 2, cgrp, type', cgroup)
            with self.assertRaisesRegex(ValueError, 'Unexpected BPF'):
                prepare.instrument_bpf_lifetime(source)

    def test_tracker_distinguishes_reuse_from_a_second_free(self):
        compiler = os.environ.get('R8S_DIAGNOSTIC_HOST_CC') or shutil.which('cc') or shutil.which('clang')
        if not compiler:
            self.skipTest('A host C compiler is required for tracker execution')
        preamble = r"""
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
struct bpf_prog_array { int unused; };
static struct { struct bpf_prog_array hdr; } empty_prog_array;
static int reports, stacks;
#define DEFINE_RAW_SPINLOCK(name) int name
#define raw_spin_lock_irqsave(lock, flags) ((void)(lock), (flags) = 0)
#define raw_spin_unlock_irqrestore(lock, flags) ((void)(lock), (void)(flags))
#define pr_err(...) (++reports)
#define dump_stack() (++stacks)
"""
        exercise = r"""
int main(void) {
    struct bpf_prog_array array;
    void *owner = (void *)0x1234;
    r8s_bpf_array_event(NULL, 1, NULL, 0, NULL);
    r8s_bpf_array_event(&empty_prog_array.hdr, 1, NULL, 0, NULL);
    r8s_bpf_array_event(&array, 0, NULL, 0, (void *)0x1000);
    r8s_bpf_array_event(&array, 2, owner, 6, NULL);
    r8s_bpf_array_event(&array, 1, NULL, 0, (void *)0x2000);
    if (reports || stacks) return 1;
    r8s_bpf_array_event(&array, 0, NULL, 0, (void *)0x3000);
    r8s_bpf_array_event(&array, 1, NULL, 0, (void *)0x4000);
    if (reports || stacks) return 2;
    unsigned int index = ((uintptr_t)&array >> 6) & (R8S_BPF_SLOTS - 1);
    if (r8s_bpf_slots[index].allocation != (void *)0x3000 ||
        r8s_bpf_slots[index].first_free != (void *)0x4000 ||
        !r8s_bpf_slots[index].queued) return 3;
    r8s_bpf_array_event(&array, 1, NULL, 0, (void *)0x5000);
    if (reports != 1 || stacks != 1) return 4;
    r8s_bpf_array_event(&array, 1, NULL, 0, (void *)0x6000);
    if (reports != 1 || stacks != 1) return 5;
    memset(r8s_bpf_slots, 0, sizeof(r8s_bpf_slots));
    r8s_bpf_reported = false;
    for (uintptr_t i = 1; i <= 9; i++) {
        struct bpf_prog_array *p = (void *)(i * R8S_BPF_SLOTS * 64);
        r8s_bpf_array_event(p, 0, NULL, 0, NULL);
        r8s_bpf_array_event(p, 1, NULL, 0, NULL);
    }
    if (!r8s_bpf_evictions || reports != 1) return 6;
    return 0;
}
"""
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            source = directory / 'tracker.c'
            output = directory / ('tracker.exe' if os.name == 'nt' else 'tracker')
            source.write_text(preamble + prepare.BPF_TRACKER + exercise)
            command = [compiler]
            if Path(compiler).name.lower() in ('zig', 'zig.exe'):
                command.append('cc')
            subprocess.run(command + ['-O2', str(source), '-o', str(output)], check=True, capture_output=True)
            subprocess.run([str(output)], check=True, capture_output=True)

    def test_unknown_bpf_activation_is_rejected_before_any_write(self):
        with tempfile.TemporaryDirectory() as temporary:
            source = Path(temporary)
            before = self.bpf_sources(source)
            cgroup = source / 'kernel/bpf/cgroup.c'
            cgroup.write_text(before['cgroup.c'].replace('rcu_replace_pointer(', 'unsupported_replace('))
            with self.assertRaisesRegex(ValueError, 'Unexpected BPF'):
                prepare.instrument_bpf_lifetime(source)
            self.assertEqual((source / 'kernel/bpf/core.c').read_bytes(), before['core.c'].encode())

    def bundle(self, unsafe=False):
        files = {'apply.py': b'# fixture\n'}
        profile = {'base_commit': 'ad40137081f6481eec53073d74d5663c78c2b82d',
                   'ksu_commit': 'c81cdf51c3bb606836c6fc9a7cc858053eb0bc62'}
        for group, count in (('kernel_patches', 17), ('ksu_patches', 2)):
            profile[group] = []
            for i in range(count):
                name = f'{group}/{i}.patch'
                data = str(i).encode()
                files[name] = data
                profile[group].append({'path': name, 'sha256': hashlib.sha256(data).hexdigest()})
        files['profile.json'] = json.dumps(profile).encode()
        if unsafe:
            files['../apply.py'] = files.pop('apply.py')
        raw = json.dumps({k: base64.b64encode(v).decode() for k, v in files.items()}).encode()
        return base64.b64encode(zlib.compress(raw)), hashlib.sha256(raw).hexdigest()

    def test_bundle_round_trip(self):
        with tempfile.TemporaryDirectory() as temporary:
            data, checksum = self.bundle()
            destination = Path(temporary) / 'inputs'
            prepare.unpack(destination, data, checksum)
            self.assertEqual(len(list(destination.rglob('*.patch'))), 19)

    def test_rejects_wrong_digest_before_writing(self):
        with tempfile.TemporaryDirectory() as temporary:
            data, _ = self.bundle()
            destination = Path(temporary) / 'inputs'
            with self.assertRaises(ValueError):
                prepare.unpack(destination, data, '0' * 64)
            self.assertFalse(destination.exists())

    def test_rejects_path_escape_before_writing(self):
        with tempfile.TemporaryDirectory() as temporary:
            data, checksum = self.bundle(unsafe=True)
            destination = Path(temporary) / 'inputs'
            with self.assertRaises(ValueError):
                prepare.unpack(destination, data, checksum)
            self.assertFalse(destination.exists())

    def test_rejects_missing_debugging_or_changed_production_options(self):
        before = {'MODEL_R8S': 'y', 'KSU': 'y', 'SEC_INPUT_BOOSTER': 'y'}
        after = before | config.REQUIRED
        config.check(before, after)
        with self.assertRaises(ValueError):
            config.check(before, after | {'DEBUG_CREDENTIALS': 'n'})
        with self.assertRaises(ValueError):
            config.check(before, after | {'SEC_INPUT_BOOSTER': 'n'})

    def test_instrumentation_stops_before_installer(self):
        with tempfile.TemporaryDirectory() as temporary:
            source = Path(temporary)
            (source / 'cos17').mkdir()
            (source / 'build.sh').write_text(
                'make ${MAKE_ARGS} -j$CORES exynos9830_defconfig $MODEL.config $KSU $RECOVERY || abort\n'
                'make ${MAKE_ARGS} -j$CORES || abort\n'
                'if [ -z "$RECOVERY" ] && [ -z "$DTBS" ]; then\n# Build zip\nfi\n')
            prepare.instrument(source, HERE / 'credential-debug.config')
            text = (source / 'build.sh').read_text()
            self.assertLess(text.index('olddefconfig'), text.index('make ${MAKE_ARGS} -j$CORES || abort'))
            self.assertLess(text.index('exit 0 # Diagnostic'), text.index('# Build zip'))
            with self.assertRaises(ValueError):
                prepare.instrument(source, HERE / 'credential-debug.config')


if __name__ == '__main__':
    unittest.main()

"""Prepare an isolated diagnostic checkout using checksum-pinned private inputs."""
import base64
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import sys
import zlib


def unpack(destination, encoded, expected):
    raw = zlib.decompress(base64.b64decode(encoded, validate=True))
    if not re.fullmatch(r'[0-9a-f]{64}', expected) or hashlib.sha256(raw).hexdigest() != expected:
        raise ValueError('Diagnostic input checksum mismatch')
    files = json.loads(raw)
    if len(files) != 21 or not {'profile.json', 'apply.py'} <= files.keys():
        raise ValueError('Incomplete diagnostic inputs')
    decoded = {}
    for name, content in files.items():
        path = PurePosixPath(name)
        if path.is_absolute() or '..' in path.parts or '\\' in name or ':' in name:
            raise ValueError('Unsafe diagnostic input path')
        data = base64.b64decode(content, validate=True)
        if len(data) > 2 * 1024 * 1024:
            raise ValueError('Oversized diagnostic input')
        decoded[name] = data
    profile = json.loads(decoded['profile.json'])
    if profile['base_commit'] != 'ad40137081f6481eec53073d74d5663c78c2b82d' or profile['ksu_commit'] != 'c81cdf51c3bb606836c6fc9a7cc858053eb0bc62':
        raise ValueError('Unexpected diagnostic source pins')
    for group, count in (('kernel_patches', 17), ('ksu_patches', 2)):
        if len(profile[group]) != count:
            raise ValueError('Unexpected diagnostic patch count')
        for item in profile[group]:
            if hashlib.sha256(decoded[item['path']]).hexdigest() != item['sha256']:
                raise ValueError('Diagnostic patch checksum mismatch')
    for name, data in decoded.items():
        path = destination / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
    return profile


BPF_TRACKER = r"""
/* Diagnostic checkout only: retain ownership without serial-console traffic. */
#define R8S_BPF_SLOTS 4096
struct r8s_bpf_lifetime {
	struct bpf_prog_array *array;
	void *allocation, *first_free, *owner;
	unsigned long generation;
	unsigned int type;
	bool queued;
};
static struct r8s_bpf_lifetime r8s_bpf_slots[R8S_BPF_SLOTS];
static DEFINE_RAW_SPINLOCK(r8s_bpf_lock);
static unsigned long r8s_bpf_generation, r8s_bpf_evictions;
static bool r8s_bpf_reported;

void r8s_bpf_array_event(struct bpf_prog_array *, unsigned int,
			 void *, unsigned int, void *);

void r8s_bpf_array_event(struct bpf_prog_array *array, unsigned int event,
			 void *owner, unsigned int type, void *caller)
{
	struct r8s_bpf_lifetime *slot, report = {};
	unsigned long flags, evictions = 0;
	unsigned int first, index, probe;
	bool duplicate = false;

	if (!array || array == &empty_prog_array.hdr)
		return;
	first = ((unsigned long)array >> 6) & (R8S_BPF_SLOTS - 1);
	raw_spin_lock_irqsave(&r8s_bpf_lock, flags);
	index = first;
	for (probe = 0; probe < 8; probe++) {
		index = (first + probe) & (R8S_BPF_SLOTS - 1);
		if (!r8s_bpf_slots[index].array ||
		    r8s_bpf_slots[index].array == array)
			break;
	}
	if (probe == 8) {
		index = first;
		r8s_bpf_evictions++;
	}
	slot = &r8s_bpf_slots[index];
	if (slot->array != array || event == 0) {
		*slot = (struct r8s_bpf_lifetime) {
			.array = array, .generation = ++r8s_bpf_generation,
		};
	}
	if (event == 0) {
		slot->allocation = caller;
	} else if (event == 1) {
		if (slot->queued && !r8s_bpf_reported) {
			report = *slot;
			evictions = r8s_bpf_evictions;
			r8s_bpf_reported = true;
			duplicate = true;
		} else if (!slot->queued) {
			slot->first_free = caller;
		}
		slot->queued = true;
	} else {
		slot->owner = owner;
		slot->type = type;
	}
	raw_spin_unlock_irqrestore(&r8s_bpf_lock, flags);
	if (duplicate) {
		pr_err("r8s-bpf-lifetime duplicate array=%px generation=%lu allocation=%pS first_free=%pS second_free=%pS owner=%px type=%u evictions=%lu\n",
			array, report.generation, report.allocation,
			report.first_free, caller, report.owner, report.type,
			evictions);
		dump_stack();
	}
}
"""


def instrument_bpf_lifetime(source):
    """Record owners silently; report a repeated free without suppressing it."""
    core = source / 'kernel/bpf/core.c'
    cgroup = source / 'kernel/bpf/cgroup.c'
    original_core, original_cgroup = core.read_text(), cgroup.read_text()
    allocation = '''	if (prog_cnt)
		return kzalloc(sizeof(struct bpf_prog_array) +
			       sizeof(struct bpf_prog_array_item) *
			       (prog_cnt + 1),
			       flags);
'''
    traced_allocation = '''	if (prog_cnt) {
		struct bpf_prog_array *array;

		array = kzalloc(sizeof(struct bpf_prog_array) +
				sizeof(struct bpf_prog_array_item) *
				(prog_cnt + 1), flags);
		r8s_bpf_array_event(array, 0, NULL, 0, (void *)_RET_IP_);
		return array;
	}
'''
    release = '''	if (!progs || progs == &empty_prog_array.hdr)
		return;
	kfree_rcu(progs, rcu);
'''
    traced_release = '''	if (!progs || progs == &empty_prog_array.hdr)
		return;
	r8s_bpf_array_event(progs, 1, NULL, 0, (void *)_RET_IP_);
	kfree_rcu(progs, rcu);
'''
    activation = '''	old_array = rcu_replace_pointer(cgrp->bpf.effective[type], old_array,
					lockdep_is_held(&cgroup_mutex));
'''
    traced_activation = '''	struct bpf_prog_array *new_array = old_array;

	old_array = rcu_replace_pointer(cgrp->bpf.effective[type], old_array,
					lockdep_is_held(&cgroup_mutex));
	r8s_bpf_array_event(new_array, 2, cgrp, type, (void *)_RET_IP_);
'''
    declaration = 'struct bpf_prog_array *bpf_prog_array_alloc(u32 prog_cnt, gfp_t flags)\n'
    include = '#include "../cgroup/cgroup-internal.h"\n'
    prototype = '\nextern void r8s_bpf_array_event(struct bpf_prog_array *, unsigned int,\n\t\t\t\tvoid *, unsigned int, void *);\n'
    changes = ((original_core, allocation, traced_allocation),
               (original_core, release, traced_release),
               (original_cgroup, activation, traced_activation),
               (original_core, declaration, BPF_TRACKER + '\n' + declaration),
               (original_cgroup, include, include + prototype))
    if any(text.count(old) != 1 for text, old, new in changes) or 'r8s_bpf_array_event' in original_core:
        raise ValueError('Unexpected BPF array lifetime implementation')
    core.write_text(original_core.replace(allocation, traced_allocation)
                    .replace(release, traced_release)
                    .replace(declaration, BPF_TRACKER + '\n' + declaration), newline='\n')
    cgroup.write_text(original_cgroup.replace(activation, traced_activation)
                      .replace(include, include + prototype), newline='\n')


def instrument(source, fragment):
    path = source / 'build.sh'
    text = path.read_text()
    anchor = 'make ${MAKE_ARGS} -j$CORES exynos9830_defconfig $MODEL.config $KSU $RECOVERY || abort\n'
    stop = 'if [ -z "$RECOVERY" ] && [ -z "$DTBS" ]; then\n'
    if text.count(anchor) != 1 or text.count(stop) != 1 or 'Diagnostic checkout only:' in text:
        raise ValueError('Unexpected kernel build entry point')
    (source / 'cos17/credential-debug.config').write_bytes(fragment.read_bytes())
    extra = '''
# Diagnostic checkout only: retain the production r8s settings before merging.
cp out/.config out/release.config
ARCH=arm64 KCONFIG_CONFIG=out/.config scripts/kconfig/merge_config.sh -m out/.config cos17/credential-debug.config || abort
make ${MAKE_ARGS} olddefconfig || abort
python3 cos17/check-credential-debug.py out/release.config out/.config || abort
'''
    text = text.replace(anchor, anchor + extra)
    # Stop after producing Image, DTB and DTBO; no installer or foreign ramdisk.
    text = text.replace(stop, 'exit 0 # Diagnostic components only.\n\n' + stop)
    path.write_text(text, newline='\n')


if __name__ == '__main__':
    destination, source, fragment = map(Path, sys.argv[1:])
    encoded = ''.join(os.environ['R8S_DIAGNOSTIC_PROFILE_' + str(i)] for i in (1, 2, 3))
    unpack(destination, encoded, os.environ['R8S_DIAGNOSTIC_SHA256'])
    instrument(source, fragment)
    instrument_bpf_lifetime(source)
    print('Pinned diagnostic inputs and instrumentation verified')

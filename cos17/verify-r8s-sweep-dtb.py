# SPDX-License-Identifier: GPL-2.0
"""Verify the base DTB and DVFS configuration against the 2026-11-27 Sweep image."""
from hashlib import sha256
from pathlib import Path
from struct import unpack_from
import re
import sys


def properties(blob):
    magic, total, _, entry_size, count, first, _, _ = unpack_from('>8I', blob)
    if magic != 0xd7b7ab1e or total != len(blob) or count != 1 or entry_size < 32:
        raise ValueError('Expected the single Exynos base DTB in its Samsung table')
    length, offset = unpack_from('>2I', blob, first)
    dtb = blob[offset:offset + length]
    magic, total, start, strings, *_ = unpack_from('>7I', dtb)
    if magic != 0xd00dfeed or total > len(dtb):
        raise ValueError('Invalid FDT header')
    path = []
    result = {}
    pos = start
    while pos < total:
        token, = unpack_from('>I', dtb, pos)
        pos += 4
        if token == 1:
            end = dtb.index(b'\0', pos)
            path.append(dtb[pos:end].decode())
            pos = (end + 4) & ~3
        elif token == 2:
            path.pop()
        elif token == 3:
            size, name_offset = unpack_from('>2I', dtb, pos)
            pos += 8
            name_start = strings + name_offset
            name_end = dtb.index(b'\0', name_start)
            key = ('/'.join(path), dtb[name_start:name_end].decode())
            if key in result:
                raise ValueError(f'Duplicate property {key}')
            result[key] = dtb[pos:pos + size]
            pos = (pos + size + 3) & ~3
        elif token == 9:
            return result
        elif token != 4:
            raise ValueError(f'Unexpected FDT token {token}')
    raise ValueError('Missing end of FDT')


REFERENCE = {
    '/thermal-zones': (297, '5735eb3ef01e59a8ce0f29691579edcf9b191ff759c52ffc9572eb713801d22e'),
    '/mali@18500000': (61, '54577c28be7a83ba94fffd7d0332092639b7f245d5bf1d670726ca510be750d5'),
    '/cpufreq': (99, 'bec93b69bcd0233fc7d72a1c6057d0c76d46a0ad2efa29db220d98b0687e1be1'),
    '/exynos-hiu': (12, '6e29d6b7db14a000831093cee09d0d0994b44bf20ee14a1c058703f88b845e23'),
}
BASE_DTB = (11737, '3ffa1cb754e20e7c387f381fd8008a6700261c871de50dccde89201e0ee86926')
CLOCK_CONFIG = (112, '67363644e23cf73cd7555ef67e6ab0f2e3cf466276dfea882c6ac90dd2fcadbf')
CLOCK_OPTIONS = re.compile(
    r'^(?:# )?CONFIG_(?:THERMAL|\w*TMU|\w*HIU|\w*ACPM|CPU_FREQ|MALI|\w*ENERGYSTEP|SCHED_EMS|DEVFREQ)'
)


def digest(properties, prefix):
    rows = sorted((path, name, value.hex()) for (path, name), value in properties.items()
                  if path.startswith(prefix))
    return len(rows), sha256(repr(rows).encode()).hexdigest()


if __name__ == '__main__':
    data = properties(Path(sys.argv[1]).read_bytes())
    for prefix, reference in REFERENCE.items():
        observed = digest(data, prefix)
        if observed != reference:
            raise ValueError(f'{prefix} differs from the Sweep reference: {observed}')
    print('PASS: Sweep thermal, Mali, CPUFreq/UFC and HIU DT properties')
    observed = digest(data, '')
    if observed != BASE_DTB:
        raise ValueError(f'Base DTB differs from the Sweep reference: {observed}')
    print(f'PASS: all {observed[0]} base DTB properties match Sweep')

    if len(sys.argv) == 3:
        lines = sorted(line for line in Path(sys.argv[2]).read_text().splitlines()
                       if CLOCK_OPTIONS.match(line))
        observed = len(lines), sha256('\n'.join(lines).encode()).hexdigest()
        if observed != CLOCK_CONFIG:
            raise ValueError(f'DVFS or thermal configuration differs from Sweep: {observed}')
        print(f'PASS: all {observed[0]} DVFS and thermal configuration entries match Sweep')

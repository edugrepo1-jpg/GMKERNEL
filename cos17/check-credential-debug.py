"""Reject changes outside the explicit credential/RCU diagnostic options."""
from pathlib import Path
import re
import sys

REQUIRED = {
    'DEBUG_KERNEL': 'y', 'DEBUG_CREDENTIALS': 'y', 'DEBUG_OBJECTS': 'y',
    'DEBUG_OBJECTS_RCU_HEAD': 'y', 'DEBUG_OBJECTS_FREE': 'y',
    'DEBUG_OBJECTS_ENABLE_DEFAULT': '1', 'DEBUG_OBJECTS_SELFTEST': 'n',
    'SEC_DEBUG_OBJECTS_FREE': 'n', 'SEC_DEBUG_OBJECTS_FIXUP': 'n',
}
# Kconfig selects these only when enabling debug objects / credentials.
DERIVED = {'DEBUG_NOTIFIERS', 'DEBUG_OBJECTS_TIMERS', 'DEBUG_OBJECTS_WORK',
           'DEBUG_OBJECTS_PERCPU_COUNTER', 'HAVE_DEBUG_BUGVERBOSE',
           'DEBUG_OBJECTS_RCU_HEAD'}


def read(path):
    result = {}
    for line in Path(path).read_text().splitlines():
        match = re.fullmatch(r'CONFIG_(\w+)=(.*)', line)
        if match:
            result[match[1]] = match[2]
        else:
            match = re.fullmatch(r'# CONFIG_(\w+) is not set', line)
            if match:
                result[match[1]] = 'n'
    return result


def check(before, after):
    for key, value in REQUIRED.items():
        if after.get(key, 'n') != value:
            raise ValueError('Diagnostic option missing: CONFIG_' + key)
    changes = {key for key in before.keys() | after.keys()
               if before.get(key, 'n') != after.get(key, 'n')}
    unexpected = changes - REQUIRED.keys() - DERIVED
    if unexpected:
        raise ValueError('Non-diagnostic configuration changed: ' + ', '.join(sorted(unexpected)))
    if after.get('MODEL_R8S') != 'y' or after.get('KSU') != 'y':
        raise ValueError('Unexpected diagnostic target')
    print('Credential/RCU options present; other configuration retained')


if __name__ == '__main__':
    check(read(sys.argv[1]), read(sys.argv[2]))

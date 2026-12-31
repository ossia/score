"""Build a reproducible header path inventory before Ninja starts writing outputs."""
from collections import defaultdict
import hashlib
import json
import os
from pathlib import Path
import subprocess


def inventory():
    # Keep non-header extensions too: extensionless headers, symlinks and
    # __has_include tests are meaningful. Record directory digests for CI.
    dirs = defaultdict(hashlib.sha256)
    for root in ('../src', '../tests', '../3rdparty', '/usr/include', '.'):
        select = (['-type', 'f', '-name', '*.h*'] if root == '.' else
                  ['-name', '.git', '-prune', '-o', '!', '-type', 'd'])
        data = subprocess.check_output(['find', root, *select, '-printf', r'%p\0%l\0'])
        fields = data.split(b'\0')[:-1]
        for path, target in sorted(zip(fields[::2], fields[1::2], strict=True)):
            directory, name = os.path.split(path)
            dirs[os.fsdecode(directory)].update(name + b'\0' + target + b'\0')
    return {k: h.hexdigest() for k, h in dirs.items()}


if __name__ == '__main__':
    data = json.dumps(inventory(), sort_keys=True).encode()
    Path('cwk-inventory.json').write_bytes(data)
    print(hashlib.sha256(data).hexdigest())

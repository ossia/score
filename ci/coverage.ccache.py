#!/usr/bin/env python3
"""Cache one -O0 gcov object. The original driver still handles every miss."""
from pathlib import Path
import os
import subprocess
import sys


def main(launcher, driver, *args):
    obj = Path(args[args.index('-o') + 1])
    work = obj.with_suffix('.cwk')
    # ccache restores the .o, .gcno and depfile, not prior runtime counts
    # or sidecars. Never report timings from a previous compilation on a hit.
    for ext in ('.gcda', '.gcno'):
        obj.with_suffix(ext).unlink(missing_ok=True)
    for name in ('inputs.json', 'worker-times', 'backends', 'cwk-main.c', 'cwk-main.cc'):
        (work/name).unlink(missing_ok=True)
    env = dict(os.environ, CCACHE_PREFIX=launcher, CCACHE_DEPEND='1',
               CCACHE_EXTRAFILES=f'{launcher}:{Path(__file__).resolve()}')
    if '-include-pch' in args:
        # Required by ccache for Clang PCH. Do not relax this for other TUs.
        env['CCACHE_SLOPPINESS'] = 'pch_defines,time_macros'
    rc = subprocess.call(['ccache', driver, *args], env=env)
    if rc:
        return rc
    if not obj.with_suffix('.gcno').is_file():
        sys.exit(f'ccache did not restore coverage notes for {obj}')
    # llvm-cov may refer to the synthetic main even for one input. Clangwerk
    # .8 writes a fixed, language-specific stub with max_layers + 1 steps.
    c = driver.endswith('/clang')
    stub = work/('cwk-main.c' if c else 'cwk-main.cc')
    if not stub.exists():
        work.mkdir(exist_ok=True)
        stmt = 'extern int cwk_step;' if c else ';'
        stub.write_text(f'#pragma cwk step\n{stmt}\n' * 17)
    return 0


if __name__ == '__main__':
    sys.exit(main(*sys.argv[1:]))

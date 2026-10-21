#!/usr/bin/env python3
"""What a stage config lost by starting from allnoconfig.

lt02/build.sh starts every stage from allnoconfig, which answers n to every
bool, default y or not, and writes the string and number defaults of that
all-n world (CONFIG_LSM without selinux, for one) that olddefconfig then keeps.
The Android userspace was written against kernels from a defconfig, where those
defaults hold. Given the same fragment over alldefconfig (every default kept)
and the stage .config, this prints, one per line:

    CONFIG_X alldef=y stage=n      a bool or tristate on by default, off here
    CONFIG_X alldef="a" stage="b"  a string or number that differs

U1 lost CONFIG_LSM's selinux and COMPAT_32BIT_TIME this way (21/10), each
found by a boot that aborted. Exit 0 always: the list is for a person to judge
(lt02/ANDROID10.md holds the verdicts for U1).

usage: lt02/tools/config-drops.py <alldefconfig+fragment .config> <stage .config>
"""
import re
import sys

SET = re.compile(r'^(CONFIG_\w+)=(.*)$')
UNSET = re.compile(r'^# (CONFIG_\w+) is not set$')


def load(path):
    values = {}
    for line in open(path):
        line = line.rstrip('\n')
        m = SET.match(line) or UNSET.match(line)
        if m:
            values[m.group(1)] = m.group(2) if m.re is SET else 'n'
    return values


def drops(alldef, stage):
    out = []
    for sym in sorted(alldef):
        a, s = alldef[sym], stage.get(sym, 'n')
        if a in ('y', 'm'):
            if s == 'n':
                out.append(f'{sym} alldef={a} stage=n')
        elif a != 'n' and sym in stage and s != a:
            out.append(f'{sym} alldef={a} stage={s}')
    return out


def main(argv):
    if len(argv) != 2:
        sys.exit(__doc__)
    print('\n'.join(drops(load(argv[0]), load(argv[1]))))


if __name__ == '__main__':
    main(sys.argv[1:])

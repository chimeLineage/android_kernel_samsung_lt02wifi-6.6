#!/usr/bin/env python3
"""Fails when a .config does not honour every line of the given fragments.

usage: check-config.py <.config> <fragment>...

"CONFIG_X=v" in a fragment must appear as the same assignment in .config;
"# CONFIG_X is not set" must be unset or "is not set" there. Kconfig drops
an option silently when a dependency is missing; this makes it loud.
"""
import re
import sys

SET = re.compile(r'^(CONFIG_\w+)=(.*)$')
UNSET = re.compile(r'^# (CONFIG_\w+) is not set$')


def parse(path):
    values = {}
    with open(path) as f:
        for n, raw in enumerate(f, 1):
            line = raw.strip()
            m = SET.match(line)
            if m:
                values[m[1]] = (m[2], n)
                continue
            m = UNSET.match(line)
            if m:
                values[m[1]] = (None, n)
    return values


def main(argv):
    if len(argv) < 3:
        print(__doc__.strip().splitlines()[2], file=sys.stderr)
        return 2
    have = parse(argv[1])
    wrong = []
    for frag in argv[2:]:
        for key, (want, n) in parse(frag).items():
            got = have.get(key, (None, 0))[0]
            if got != want and not (want is None and got == 'n'):
                wrong.append(f'{frag}:{n}: {key} wants {want or "unset"}, '
                             f'.config has {got or "unset"}')
    for w in wrong:
        print(w)
    if wrong:
        print(f'{len(wrong)} option(s) not honoured')
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))

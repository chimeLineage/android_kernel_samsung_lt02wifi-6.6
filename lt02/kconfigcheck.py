#!/usr/bin/env python3
"""The postmarketOS kernel requirements (pmaports kconfigcheck.toml) against a kernel .config.

The same rules pmbootstrap applies with "pmbootstrap kconfig check", read here without pmbootstrap, so a
config for the SM-T210 can be checked and completed while it is written. A rule section is
["category:<name>"."<version range>"."<archs>"], its keys are option names without CONFIG_, and the value
is "y" (built in preferred, a module passes), "m" (module preferred, built in passes), "n" (off), a
string, or a list whose items must all be in the option's comma-separated string.

usage: kconfigcheck.py check    TOML ALIAS VERSION ARCH CONFIG   (prints each problem; exit 1 if any)
       kconfigcheck.py fragment TOML ALIAS VERSION ARCH          (prints the rules as a config fragment)
  ALIAS: an alias of [aliases] ("community") or one "category:<name>"
  VERSION: the kernel version, as "6.6.143"; ARCH: the pmOS arch, as "armv7"
"""
import re
import sys
import tomllib


def version(v):
    """'6.6.143' or '6.1_rc1' as a tuple of ints; an rc sorts before the release."""
    m = re.fullmatch(r'(\d+)(?:\.(\d+))?(?:\.(\d+))?(?:_rc(\d+))?', v)
    if not m:
        sys.exit(f'kconfigcheck: version not understood: {v!r}')
    major, minor, patch, rc = m.groups()
    return (int(major), int(minor or 0), int(patch or 0), int(rc) if rc else 1 << 30)


def in_range(kernel, rule):
    """rule like '>=6.6', '<5.2.0' or '>=6.10.0 <6.18_rc1' (every condition has to hold)"""
    for cond in rule.split():
        m = re.fullmatch(r'(>=|<=|>|<|==)?(.+)', cond)
        op, v = m.group(1) or '==', version(m.group(2))
        if not {'>=': kernel >= v, '<=': kernel <= v, '>': kernel > v, '<': kernel < v, '==': kernel == v}[op]:
            return False
    return True


def rules(toml, alias, kernel, arch):
    """[(option, wanted, 'category:x vrange archs')] for every section that applies; every one of them has
    to hold, so an option asked twice is checked twice."""
    data = tomllib.load(open(toml, 'rb'))
    cats = data.get('aliases', {}).get(alias, [alias])
    out = []
    for cat in cats:
        for vrange, by_arch in data.get(cat, {}).items():
            if not in_range(kernel, vrange):
                continue
            for archs, opts in by_arch.items():
                if archs != 'all' and arch not in archs.split():
                    continue
                for opt, want in opts.items():
                    out.append((opt, want, f'{cat} {vrange} {archs}'))
    if not out and not any(c in data for c in cats):
        sys.exit(f'kconfigcheck: no category or alias {alias!r} in {toml}')
    return out


def read_config(path):
    cfg = {}
    for line in open(path):
        line = line.rstrip('\n')
        m = re.fullmatch(r'CONFIG_(\w+)=(.*)', line)
        if m:
            v = m.group(2)
            cfg[m.group(1)] = v[1:-1] if v.startswith('"') and v.endswith('"') else v
            continue
        m = re.fullmatch(r'# CONFIG_(\w+) is not set', line)
        if m:
            cfg[m.group(1)] = 'n'
    return cfg


def problem(have, want):
    """None if the config value satisfies the rule, else why not."""
    if isinstance(want, bool):
        want = 'y' if want else 'n'
    if isinstance(want, list):
        items = (have or '').split(',') if have not in (None, 'n') else []
        missing = [w for w in want if w not in items]
        return f'missing {missing}' if missing else None
    # the toml: "y: built-in, preferred but module is OK"; "m: module, preferred but built-in is OK"
    if want in ('y', 'm'):
        return None if have in ('y', 'm') else f'is {have or "unset"}, wants {want} (y or m)'
    if want == 'n':
        return None if have in (None, 'n') else f'is {have}, wants n'
    return None if have == str(want) else f'is {have!r}, wants {want!r}'


def as_fragment(opt, want):
    if isinstance(want, bool):
        want = 'y' if want else 'n'
    if isinstance(want, list):
        return f'CONFIG_{opt}="{",".join(want)}"'
    if want == 'n':
        return f'# CONFIG_{opt} is not set'
    if want in ('y', 'm'):
        return f'CONFIG_{opt}={want}'
    return f'CONFIG_{opt}="{want}"' if not re.fullmatch(r'-?\d+|0x[0-9a-fA-F]+', str(want)) else f'CONFIG_{opt}={want}'


def main(argv):
    if len(argv) == 7 and argv[1] == 'check':
        _, _, toml, alias, ver, arch, config = argv[:7]
        cfg = read_config(config)
        bad = 0
        for opt, want, where in sorted(rules(toml, alias, version(ver), arch), key=lambda r: r[0]):
            why = problem(cfg.get(opt), want)
            if why:
                print(f'CONFIG_{opt} {why} ({where})')
                bad += 1
        print(f'{bad} problems')
        return 1 if bad else 0
    if len(argv) == 6 and argv[1] == 'fragment':
        _, _, toml, alias, ver, arch = argv
        lines = {}
        for opt, want, where in rules(toml, alias, version(ver), arch):
            line = as_fragment(opt, want)
            if lines.setdefault(opt, (line, where))[0] != line:
                sys.exit(f'kconfigcheck: CONFIG_{opt} asked as {lines[opt][0]!r} ({lines[opt][1]}) '
                         f'and {line!r} ({where})')
        for opt in sorted(lines):
            print(lines[opt][0])
        return 0
    print(__doc__, file=sys.stderr)
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv))

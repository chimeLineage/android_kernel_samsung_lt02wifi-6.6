#!/usr/bin/env python3
"""Lists one pin table of the vendor 3.4 board file as a Markdown table.

usage: vendor-pins.py <board-lt02-pins.c> <mfp header> <array name>

Each entry of the array becomes a row: the pad and alternate function the
entry's MFP_CFG() names in the vendor header (mfp-pxa986-lt02.h), the
function macro, the MFP flags, the vendor comment and the #if block it sits
in. The SM-T210 here reports
board_id=0x05 (LT02_R0_5), which board-lt02-pins.c maps to lt02_r0_3_pins.
"""
import re
import sys

ENTRY = re.compile(r'^\s*([A-Z][A-Z0-9_]*)\s*((?:\|\s*[A-Z][A-Z0-9_()]*\s*)*),?\s*(?:/\*\s*(.*?)\s*\*/)?\s*(?://\s*(.*))?$')
# "#define X MFP_CFG(PAD, AFn)", "MFP_CFG_DRV(PAD, AFn, DSnX)" or
# "(MFP_CFG(PAD, AFn) | MFP_LPM_INPUT)"
CFG = re.compile(r'^\s*#define\s+([A-Z][A-Z0-9_]*)\s+\(?\s*MFP_CFG(?:_DRV)?\(\s*([A-Za-z0-9_]+)\s*,'
                 r'\s*AF(\d)\s*(?:,\s*(DS\d+X)\s*)?\)\s*((?:\|\s*[A-Z][A-Z0-9_]*\s*)*)\)?', re.M)
# "#define X Y" or "#define X (Y | MFP_PULL_FLOAT)"; board-lt02-pins.c redefines
# some of these per array, so the last one before the array's end wins
ALIAS = re.compile(r'^\s*#define\s+([A-Z][A-Z0-9_]*)\s+\(?\s*([A-Z][A-Z0-9_]*)\s*((?:\|\s*[A-Z][A-Z0-9_]*\s*)*)\)?\s*$', re.M)
RAW = re.compile(r'^MFP_PIN_(\w+)$')


def resolve(macro, cfgs, aliases):
    """Returns (pad, af, flags) for an entry macro, following #define aliases."""
    seen = set()
    extra = []
    while macro in aliases and macro not in cfgs and macro not in seen:
        seen.add(macro)
        macro, more = aliases[macro]
        extra.append(more)
    if macro in cfgs:
        pad, af, flags = cfgs[macro]
    elif RAW.match(macro):
        pad, af, flags = RAW.match(macro)[1], '', ''
    else:
        raise SystemExit(f'{macro}: no MFP_CFG in the header and no alias')
    return pad, af, ' '.join(x for x in [flags] + extra if x)


def entries(text, name):
    start = re.search(r'\b' + re.escape(name) + r'\[\]\s*__initdata\s*=\s*\{', text)
    if not start:
        raise SystemExit(f'array {name} not found')
    body = text[start.end():text.index('};', start.end())]
    stack = []
    in_comment = False
    for line in body.splitlines():
        s = line.strip()
        if in_comment:
            in_comment = '*/' not in s
            continue
        if s.startswith('/*') and '*/' not in s:
            in_comment = True
            continue
        if not s or s.startswith('//') or s.startswith('/*'):
            continue
        if s.startswith('#if'):
            stack.append(s)
            continue
        if s.startswith('#else'):
            stack[-1] = stack[-1] + ' (else)'
            continue
        if s.startswith('#endif'):
            stack.pop()
            continue
        if s.startswith('#'):
            continue
        m = ENTRY.match(line)
        if not m:
            raise SystemExit(f'unparsed line in {name}: {line!r}')
        macro, flags, comment, tail = m.groups()
        flags = ' '.join(f.strip() for f in flags.split('|') if f.strip())
        yield macro, flags, (comment or tail or '').strip(), ' / '.join(stack)


def main(argv):
    if len(argv) != 4:
        print(__doc__.strip().splitlines()[2], file=sys.stderr)
        return 2
    text = open(argv[1]).read()
    header = open(argv[2]).read()
    cfgs = {}
    for m in CFG.finditer(header):
        extra = ' '.join(f.strip() for f in m[5].split('|') if f.strip())
        cfgs[m[1]] = (m[2], m[3], ' '.join(x for x in ('MFP_' + m[4] if m[4] else '', extra) if x))
    start = re.search(r'\b' + re.escape(argv[3]) + r'\[\]', text)
    end = text.index('};', start.end()) if start else len(text)
    aliases = {}
    for m in ALIAS.finditer(text[:end]):
        if not m[2].startswith('MFP_CFG'):
            aliases[m[1]] = (m[2], ' '.join(f.strip() for f in m[3].split('|') if f.strip()))
    print('| pad | AF | macro | flags | vendor comment | condition |')
    print('|---|---|---|---|---|---|')
    for macro, flags, comment, cond in entries(text, argv[3]):
        pad, af, drive = resolve(macro, cfgs, aliases)
        flags = ' '.join(x for x in (drive, flags) if x)
        print(f'| {pad} | {af} | {macro} | {flags} | {comment} | {cond} |')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))

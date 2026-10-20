#!/usr/bin/env python3
"""Lines up the registers stages D4 and later dump on 6.6 (their kernel log, the
last_kmsg TWRP reads) with the ones lt02/tools/regs-twrp.sh read on the vendor
3.4 kernel, and prints one line per register: name, address, the 3.4 value,
the 6.6 value and, when they differ, the bits that changed (3.4 XOR 6.6).

usage: lt02/tools/compara-regs.py <regs-34.txt> <last_kmsg.txt> [--diff]
       --diff  only the registers that differ

Exit 1 when the two sides do not hold the same registers at the same
addresses (a dump cut by a fault, a list changed between the two runs) or a
line is out of format; the table is still printed for what both hold.
"""
import re
import sys

REG34 = re.compile(r'reg (\S+) (0x[0-9a-f]{8}) (0x[0-9a-f]{8})')
REG66 = re.compile(r'lt02-d\d+: reg (\S+) (0x[0-9a-f]{8})(?: (0x[0-9a-f]{8})| (mmap2 failed))$')
DUMP66 = re.compile(r'lt02-d\d+: reg ')


def le(caminho, padrao, linha_do_dump):
    regs, erros = {}, []
    for n, linha in enumerate(open(caminho, errors='replace'), 1):
        linha = linha.rstrip('\n')
        if not linha_do_dump(linha):
            continue
        m = padrao.search(linha)
        if not m:
            erros.append(f'{caminho}:{n}: out of format: {linha!r}')
            continue
        nome, end, val = m.group(1), m.group(2), m.group(3)
        if m.lastindex == 4 and m.group(4):
            erros.append(f'{caminho}:{n}: {nome} at {end}: mmap2 failed on 6.6')
            continue
        if nome in regs:
            erros.append(f'{caminho}:{n}: {nome} twice')
        regs[nome] = (end, int(val, 16))
    return regs, erros


def main(argv):
    args = [a for a in argv if a != '--diff']
    so_diff = len(args) != len(argv)
    if len(args) != 2:
        sys.exit(__doc__)
    r34, e34 = le(args[0], REG34, lambda linha: linha.startswith('reg '))
    r66, e66 = le(args[1], REG66, DUMP66.search)
    erros = e34 + e66
    if not r34:
        erros.append(f'{args[0]}: no registers')
    if not r66:
        erros.append(f'{args[1]}: no lt02-dN registers')
    for nome in r34:
        if nome not in r66:
            erros.append(f'{nome}: only on 3.4')
    for nome in r66:
        if nome not in r34:
            erros.append(f'{nome}: only on 6.6')
    difs = 0
    print(f'{"register":28} {"address":10} {"3.4":10} {"6.6":10} bits changed')
    for nome, (end, v34) in r34.items():
        if nome not in r66:
            continue
        end66, v66 = r66[nome]
        if end66 != end:
            erros.append(f'{nome}: at {end} on 3.4, {end66} on 6.6')
            continue
        if v34 != v66:
            difs += 1
        elif so_diff:
            continue
        mudou = f'{v34 ^ v66:#010x}' if v34 != v66 else ''
        print(f'{nome:28} {end:10} {v34:#010x} {v66:#010x} {mudou}')
    print(f'{difs} of {len(set(r34) & set(r66))} registers differ')
    for e in erros:
        print('ERROR', e, file=sys.stderr)
    return 1 if erros else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))

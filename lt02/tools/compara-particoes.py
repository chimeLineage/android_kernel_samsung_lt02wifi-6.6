#!/usr/bin/env python3
"""Lines up the eMMC partitions the 6.6 reports (stage D7 and later:
"lt02-dN: part N NAME SECTORS" in the kernel log TWRP reads) with what TWRP
sees on the vendor 3.4 (boot66/emmc-34-twrp.txt: /proc/partitions, in 1 KiB
blocks, and the by-name links), one line per partition: number, name and size
on each side, and what differs.

usage: lt02/tools/compara-particoes.py <emmc-34-twrp.txt> <last_kmsg.txt>

Exit 1 when a partition is missing on one side, its name or size differs, or
either file has none; the table is printed anyway.
"""
import re
import sys

PART34 = re.compile(r'^\s*179\s+\d+\s+(\d+)\s+mmcblk0p(\d+)\s*$')
NOME34 = re.compile(r'\s(\w+) -> /dev/block/mmcblk0p(\d+)\s*$')
PART66 = re.compile(r'lt02-d\d+: part (\d+) (\S+) (\d+)\s*$')


def le34(caminho):
    tamanhos, nomes = {}, {}
    for linha in open(caminho, errors='replace'):
        m = PART34.match(linha)
        if m:
            tamanhos[int(m.group(2))] = int(m.group(1)) * 2   # 1 KiB blocks to sectors
        m = NOME34.search(linha)
        if m:
            nomes[int(m.group(2))] = m.group(1)
    return {n: (nomes.get(n, '-'), s) for n, s in tamanhos.items()}


def le66(caminho):
    return {int(m.group(1)): (m.group(2), int(m.group(3)))
            for m in map(PART66.search, open(caminho, errors='replace')) if m}


def main(argv):
    if len(argv) != 2:
        sys.exit(__doc__)
    p34, p66 = le34(argv[0]), le66(argv[1])
    erros = []
    if not p34:
        erros.append(f'{argv[0]}: no mmcblk0 partitions')
    if not p66:
        erros.append(f'{argv[1]}: no lt02-dN part lines')
    print(f'{"part":>4} {"3.4":12} {"sectors":>10} {"6.6":12} {"sectors":>10}')
    for n in sorted(set(p34) | set(p66)):
        n34, s34 = p34.get(n, ('(none)', 0))
        n66, s66 = p66.get(n, ('(none)', 0))
        dif = []
        if n not in p34 or n not in p66:
            dif.append('only on ' + ('6.6' if n not in p34 else '3.4'))
        else:
            if n34 != n66:
                dif.append('name')
            if s34 != s66:
                dif.append('size')
        if dif:
            erros.append(f'p{n}: {", ".join(dif)}')
        print(f'{n:>4} {n34:12} {s34:>10} {n66:12} {s66:>10} {" ".join(dif)}')
    print(f'{len(set(p34) & set(p66))} partitions on both sides, {len(erros)} differences')
    for e in erros:
        print('ERROR', e, file=sys.stderr)
    return 1 if erros else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))

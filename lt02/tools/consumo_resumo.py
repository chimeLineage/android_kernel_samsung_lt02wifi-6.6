#!/usr/bin/env python3
"""Sums up the log of lt02/tools/consumo-sem-usb.sh: per phase (ondemand,
performance, ondemand again), the mean battery current (the STC3115 sign: negative
while discharging) and power, the samples taken with USB out, and the share of
samples at each core frequency. Appends one CSV line per phase.

Refuses a log whose logger never saw the cable go ("fim sem-unplug"), that did not
finish its phases ("fim ok" missing), or where a sample has USB back in (the
charger would feed the system again); the samples before the replug still print.

usage: consumo_resumo.py <log> <kernel release> <csv>
"""
import os
import sys
import time


def main(argv):
    if len(argv) != 3:
        sys.exit(__doc__)
    log, rel, csv = argv
    linhas = open(log).read().split('\n')
    if 'fim sem-unplug' in linhas:
        sys.exit('consumo: the cable never went out: no measuring')
    fases = []          # [governor, [(uA, uV, khz)]]
    usb_volta = False
    for l in linhas:
        c = l.split()
        if c[:1] == ['fase']:
            fases.append([c[1], []])
        elif c[:1] == ['a'] and len(c) == 6:
            if c[5] != '0':
                usb_volta = True
                break
            fases[-1][1].append((int(c[2]), int(c[3]), int(c[4])))
    falhas = []
    if not any(l.startswith('fim ok') for l in linhas):
        falhas.append('the logger did not finish its phases')
    if usb_volta:
        falhas.append('USB came back during the measuring')
    novo = not os.path.exists(csv) or os.path.getsize(csv) == 0
    os.makedirs(os.path.dirname(csv) or '.', exist_ok=True)
    with open(csv, 'a') as out:
        if novo:
            out.write('data,kernel,fase,governor,amostras,corrente_ma,potencia_mw,khz_mais_comum,pct_khz_mais_comum\n')
        for n, (gov, am) in enumerate(fases, 1):
            if not am:
                continue
            ma = sum(a[0] for a in am) / len(am) / 1000
            mw = sum(a[0] * a[1] for a in am) / len(am) / 1e9
            khz = {}
            for a in am:
                khz[a[2]] = khz.get(a[2], 0) + 1
            top = max(khz, key=khz.get)
            pct = 100 * khz[top] / len(am)
            print(f'phase {n} {gov}: {len(am)} samples, {ma:.1f} mA, {mw:.0f} mW, '
                  + ', '.join(f'{k // 1000} MHz {100 * v / len(am):.0f}%' for k, v in sorted(khz.items())))
            out.write(f'{time.strftime("%Y-%m-%d %H:%M")},{rel},{n},{gov},{len(am)},{ma:.1f},{mw:.0f},{top},{pct:.0f}\n')
    if falhas:
        sys.exit('consumo: ' + '; '.join(falhas))


if __name__ == '__main__':
    main(sys.argv[1:])

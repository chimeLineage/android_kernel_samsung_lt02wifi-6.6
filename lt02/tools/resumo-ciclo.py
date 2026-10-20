#!/usr/bin/env python3
"""Sums up one bring-up run from its kernel log (the last_kmsg TWRP reads after
it) as one CSV line:

    resultado,ultimo_t_ms,linhas,avisos,guarda

resultado    "completo" when the init got to its reboot ("Restarting system
             with command 'recovery'"), "parou" when the log ends before
             (a freeze the watchdog or someone reset), "sem_init" when no
             loop line came at all
ultimo_t_ms  the t= of the last loop line ("lt02-dN: #K ... t=Nms"), or empty
linhas       how many loop lines
avisos       how many kernel warnings: BUG, WARNING, lockdep, soft lockup,
             RCU stall, Oops, Unable to handle
guarda       "armada" when the boot guard armed the three markers
             (0xEF bit 0, 0xEA=0x20, RTC_BR0 "reco"), else "nao"

usage: lt02/tools/resumo-ciclo.py <last_kmsg.txt> [--cabecalho]
"""
import re
import sys

LOOP = re.compile(r'lt02-d\d+: #\d+ .*\bt=(\d+)ms')
AVISO = re.compile(r'\bBUG\b|WARNING:|possible circular locking|lockdep|soft lockup|'
                   r'rcu: INFO|rcu_preempt detected stalls|Internal error: Oops|Unable to handle')
GUARDA = re.compile(r'lt02_bootguard: armed \(PMIC 0xEF=0x[0-9a-f]*[13579bdf] 0xEA=0x20, '
                    r'RTC_BR0=0x7265636f\)')
REBOOT = "reboot: Restarting system with command 'recovery'"


def resume(texto):
    ts = [int(m.group(1)) for m in LOOP.finditer(texto)]
    # the lockdep banner at boot ("RCU lockdep checking is enabled") is not a warning
    avisos = sum(1 for linha in texto.splitlines()
                 if AVISO.search(linha) and 'lockdep checking is enabled' not in linha)
    if REBOOT in texto:
        resultado = 'completo'
    elif ts:
        resultado = 'parou'
    else:
        resultado = 'sem_init'
    return [resultado, str(ts[-1]) if ts else '', str(len(ts)), str(avisos),
            'armada' if GUARDA.search(texto) else 'nao']


def main(argv):
    if not argv or argv[0].startswith('-'):
        sys.exit(__doc__)
    if '--cabecalho' in argv[1:]:
        print('resultado,ultimo_t_ms,linhas,avisos,guarda')
    print(','.join(resume(open(argv[0], errors='replace').read())))


if __name__ == '__main__':
    main(sys.argv[1:])

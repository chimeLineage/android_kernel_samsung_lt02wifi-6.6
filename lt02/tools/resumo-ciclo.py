#!/usr/bin/env python3
"""Sums up one bring-up run from its kernel log (the last_kmsg TWRP reads after
it) as one CSV line:

    resultado,ultimo_t_ms,linhas,avisos,guarda

resultado    D stages: "completo" when the init got to its reboot ("Restarting
             system with command 'recovery'"), "parou" when the log ends before
             (a freeze the watchdog or someone reset), "sem_init" when no
             loop line came at all.
             The Android init of stage U1 (no loop lines, its own log lines):
             "<stage>/<end>", the farthest of init0 (the init logged a line),
             init1 (first stage started),
             system (first stage mounted /system and switched root), init2
             (second stage started), zygote (zygote started), boot_completo
             (sys.boot_completed=1), desarmada (the boot completed and
             disarmed the guard); and how the log ends:
             reboot_<command> (a reboot: "bootloader" is the init's fatal
             error target), panic, prazo (the log stops after the boot
             deadline's last stretch began: the watchdog reset at the
             deadline), watchdog (it stops with no deadline line: a hang the
             watchdog caught, or the keys), teclas (it stops after the boot
             disarmed the guard and its watchdog: only the keys reset it)
ultimo_t_ms  the t= of the last loop line ("lt02-dN: #K ... t=Nms"), or empty;
             for U1 the kernel time of the last log line
linhas       how many loop lines; for U1 how many lines of the init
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
# The 17.1 init, system/core/init: first_stage_init.cpp:182, switch_root.cpp:75,
# init.cpp:687, service.cpp:962; the guard's report when the boot disarms it
ETAPAS = [('init0', '] init: '),
          ('init1', 'init: init first stage started!'),
          ('system', "init: Switching root to '/system'"),
          ('init2', 'init: init second stage started!'),
          ('zygote', "init: starting service 'zygote'"),
          ('boot_completo', 'init: processing action (sys.boot_completed=1)'),
          ('desarmada', 'lt02_bootguard: disarmed')]
RESTART = re.compile(r"reboot: Restarting system(?: with command '([^']*)')?")
# The guard's reboot notifier logs before the kernel's own line, which a fast
# reset can cut off the log (U1 teste-1, 21/10)
GUARD_REBOOT = re.compile(r'lt02_bootguard: reboot \(([^)]*)\)')
PRAZO = 'lt02_bootguard: boot deadline: '
TEMPO = re.compile(r'^\[\s*(\d+)\.(\d{6})\]')


def resume_android(texto):
    etapa = ''
    for nome, marca in ETAPAS:
        if marca in texto:
            etapa = nome
    reinicios = RESTART.findall(texto) or GUARD_REBOOT.findall(texto)
    if reinicios:
        fim = 'reboot_' + (reinicios[-1] or 'sem_comando')
    elif 'Kernel panic - not syncing' in texto:
        fim = 'panic'
    elif etapa == 'desarmada':
        fim = 'teclas'
    elif PRAZO in texto:
        fim = 'prazo'
    else:
        fim = 'watchdog'
    tempos = [m for m in map(TEMPO.match, texto.splitlines()) if m]
    ultimo = str(int(tempos[-1].group(1)) * 1000 + int(tempos[-1].group(2)) // 1000) if tempos else ''
    linhas = sum(1 for linha in texto.splitlines() if '] init: ' in linha)
    return f'{etapa}/{fim}', ultimo, str(linhas)


def resume(texto):
    ts = [int(m.group(1)) for m in LOOP.finditer(texto)]
    # the lockdep banner at boot ("RCU lockdep checking is enabled") is not a warning
    avisos = sum(1 for linha in texto.splitlines()
                 if AVISO.search(linha) and 'lockdep checking is enabled' not in linha)
    guarda = 'armada' if GUARDA.search(texto) else 'nao'
    if not ts and any(marca in texto for _, marca in ETAPAS[:-1]):
        return [*resume_android(texto), str(avisos), guarda]
    if REBOOT in texto:
        resultado = 'completo'
    elif ts:
        resultado = 'parou'
    else:
        resultado = 'sem_init'
    return [resultado, str(ts[-1]) if ts else '', str(len(ts)), str(avisos), guarda]


def main(argv):
    if not argv or argv[0].startswith('-'):
        sys.exit(__doc__)
    if '--cabecalho' in argv[1:]:
        print('resultado,ultimo_t_ms,linhas,avisos,guarda')
    print(','.join(resume(open(argv[0], errors='replace').read())))


if __name__ == '__main__':
    main(sys.argv[1:])

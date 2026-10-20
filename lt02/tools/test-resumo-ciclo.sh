#!/bin/bash
# Gate test of lt02/tools/resumo-ciclo.py on logs shaped like the tablet's
# last_kmsg: a complete run with the guard armed, a run that stopped, a boot
# with no loop line, warnings counted (the lockdep banner is not one), and a
# guard armed with only two markers taken as not armed.
# usage: lt02/tools/test-resumo-ciclo.sh
set -u
K=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
falhas=0
confere() {  # confere <name> <expected csv> <log file>
    got=$(python3 -I "$K/lt02/tools/resumo-ciclo.py" "$3")
    if [ "$got" = "$2" ]; then echo "ok    $1"; else echo "FALHA $1: $got, esperado $2"; falhas=$((falhas + 1)); fi
}

GUARDA='[    0.500644] lt02_bootguard: armed (PMIC 0xEF=0x03 0xEA=0x20, RTC_BR0=0x7265636f)'
LOOP1='[  299.493416] lt02-d5: #280 hb=0 t=299487ms t0=00005952 m0=00007ea6 cer=3'
LOOP2='[  300.453073] lt02-d5: #281 hb=0 t=300446ms t0=000054f8 m0=00007ea5 cer=3'
printf '%s\n' '[    0.000000] rcu: 	RCU lockdep checking is enabled.' "$GUARDA" "$LOOP1" "$LOOP2" \
    '[  300.522077] reboot: Restarting system with command '"'"'recovery'"'" > "$T/completo"
confere "completo, guarda armada, banner do lockdep nao conta" "completo,300446,2,0,armada" "$T/completo"

printf '%s\n' "$GUARDA" "$LOOP1" > "$T/parou"
confere "parou no meio" "parou,299487,1,0,armada" "$T/parou"

printf '%s\n' "$GUARDA" '[    0.3] Run /init as init process' > "$T/seminit"
confere "sem linha do laco" "sem_init,,0,0,armada" "$T/seminit"

printf '%s\n' '[    0.4] lt02_bootguard: armed (PMIC 0xEF=0x03, RTC_BR0=0x7265636f)' "$LOOP1" \
    '[   12.0] WARNING: CPU: 0 PID: 1 at kernel/locking/lockdep.c:4000' \
    '[   12.1] BUG: sleeping function called from invalid context' \
    '[   40.0] watchdog: BUG: soft lockup - CPU#0 stuck for 22s!' > "$T/avisos"
confere "tres avisos, guarda com dois marcadores nao conta" "parou,299487,1,3,nao" "$T/avisos"

[ $falhas = 0 ] && echo PASSOU || { echo "FALHOU ($falhas)"; exit 1; }

#!/bin/bash
# Gate test of lt02/tools/resumo-ciclo.py on logs shaped like the tablet's
# last_kmsg: a complete run with the guard armed, a run that stopped, a boot
# with no loop line, warnings counted (the lockdep banner is not one), a guard
# armed with only two markers taken as not armed; and U1 runs of the 17.1 init:
# the deadline reached, the init's fatal reboot, a completed boot, a panic, an
# init that aborts before its first stage with only the guard's reboot line.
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

# U1: the Android init of the 17.1, no loop lines
G2='[    1.200000] lt02_bootguard: armed (PMIC 0xEF=0x03 0xEA=0x20, RTC_BR0=0x7265636f)'
I1='[    2.500000] init: init first stage started!'
SR="[    4.100000] init: Switching root to '/system'"
I2='[    6.300000] init: init second stage started!'
ZY="[   21.000000] init: starting service 'zygote'..."
printf '%s\n' "$G2" '[    1.300000] lt02_bootguard: boot deadline 300 s: the watchdog resets into the recovery unless the boot disarms' \
    "$I1" "$SR" "$I2" "$ZY" \
    '[  250.000000] lt02_bootguard: boot deadline: 51 s left, the watchdog resets then unless the boot disarms' \
    '[  290.123456] init: Service '"'"'zygote'"'"' (pid 300) exited with status 1' > "$T/u1prazo"
confere "U1: zygote, o prazo venceu" "zygote/prazo,290123,5,0,armada" "$T/u1prazo"

printf '%s\n' "$G2" "$I1" '[    9.000000] init: Waiting for /dev/block/by-name/SYSTEM' \
    "[   12.000000] reboot: Restarting system with command 'bootloader'" > "$T/u1fatal"
confere "U1: primeiro estagio sem o /system, erro fatal do init" "init1/reboot_bootloader,12000,2,0,armada" "$T/u1fatal"

printf '%s\n' "$G2" "$I1" "$SR" "$I2" "$ZY" \
    '[  200.000000] lt02_bootguard: disarmed (PMIC 0xEF=0x02 0xEA=0x10, RTC_BR0=0x00000000)' \
    '[  200.000100] lt02_bootguard: boot deadline stopped 199 s after it started' > "$T/u1completo"
confere "U1: boot completo desarma a guarda" "desarmada/teclas,200000,4,0,armada" "$T/u1completo"

printf '%s\n' "$G2" "$I1" "$SR" '[    5.000000] init: Loading SELinux policy' \
    '[    5.500000] Kernel panic - not syncing: Attempted to kill init! exitcode=0x00000100' > "$T/u1panic"
confere "U1: panic no meio" "system/panic,5500,3,0,armada" "$T/u1panic"

printf '%s\n' "$G2" '[    2.536090] Run /init as init process' \
    '[    2.552313] init: mount("selinuxfs", "/sys/fs/selinux", "selinuxfs", 0, NULL) failed No such file or directory' \
    '[    2.554485] init: Init encountered errors starting first stage, aborting' \
    '[    2.561818] init: Reboot ending, jumping to kernel' \
    '[    2.565023] lt02_bootguard: reboot (bootloader) (PMIC 0xEF=0x03 0xEA=0x20, RTC_BR0=0x7265636f)' > "$T/u1selinux"
confere "U1: init aborta antes do primeiro estagio, reboot so na linha da guarda" \
    "init0/reboot_bootloader,2565,3,0,armada" "$T/u1selinux"

printf '%s\n' "$G2" "$I1" "$SR" "$I2" "$ZY" \
    '[  133.324347] init: processing action (sys.boot_completed=1) from (/init.rc:810)' \
    '[  134.000000] lt02_bootguard: disarm refused: lt02_bootguard.hold=1 keeps the guard and its deadline' \
    '[  250.000000] lt02_bootguard: boot deadline: 50 s left, the watchdog resets then unless the boot disarms' > "$T/u1hold"
confere "U1: boot completo com hold, o prazo venceu" "boot_completo/prazo,250000,5,0,armada" "$T/u1hold"

[ $falhas = 0 ] && echo PASSOU || { echo "FALHOU ($falhas)"; exit 1; }

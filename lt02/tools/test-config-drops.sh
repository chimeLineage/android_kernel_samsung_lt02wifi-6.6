#!/bin/bash
# Gate test of lt02/tools/config-drops.py on configs written here: a default y
# that the stage has off (set to n and absent), a tristate m, a string that
# differs (the CONFIG_LSM of U1 before 20109657f), a symbol off in both, a y
# kept, and a string the stage does not have at all, which is not reported.
# usage: lt02/tools/test-config-drops.sh
set -u
K=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
cat > "$T/alldef" <<'EOF'
CONFIG_COMPAT_32BIT_TIME=y
CONFIG_PID_NS=y
CONFIG_ZRAM=m
CONFIG_LSM="landlock,lockdown,yama,loadpin,safesetid,selinux,smack,tomoyo,apparmor,bpf"
CONFIG_HZ=100
# CONFIG_DEVMEM is not set
CONFIG_PRINTK=y
CONFIG_ONLY_IN_ALLDEF="x"
EOF
cat > "$T/stage" <<'EOF'
# CONFIG_COMPAT_32BIT_TIME is not set
# CONFIG_ZRAM is not set
CONFIG_LSM="landlock,lockdown,yama,loadpin,safesetid,bpf"
CONFIG_HZ=100
# CONFIG_DEVMEM is not set
CONFIG_PRINTK=y
EOF
esperado='CONFIG_COMPAT_32BIT_TIME alldef=y stage=n
CONFIG_LSM alldef="landlock,lockdown,yama,loadpin,safesetid,selinux,smack,tomoyo,apparmor,bpf" stage="landlock,lockdown,yama,loadpin,safesetid,bpf"
CONFIG_PID_NS alldef=y stage=n
CONFIG_ZRAM alldef=m stage=n'
got=$(python3 -I "$K/lt02/tools/config-drops.py" "$T/alldef" "$T/stage")
if [ "$got" = "$esperado" ]; then
    echo "ok    y desligado, ausente, m, string diferente; iguais e so-no-alldef ficam de fora"
    echo PASSOU
else
    printf 'FALHA\n--- obtido\n%s\n--- esperado\n%s\n' "$got" "$esperado"
    echo "FALHOU (1)"; exit 1
fi

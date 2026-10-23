#!/bin/bash
# Gate test of lt02/tools/gpu_s2idle_resumo.py on dmesg shaped like the
# tablet's (2026-10-23): a cycle that slept and hung the GPU, one the GPU
# refused (-EBUSY), one the alarmtimer aborted, two suspend entries before
# their exits (the suspend HAL writing "mem" while the script waits), a failed
# reset, lines outside the run that do not count, and a run with no end.
# usage: lt02/tools/test-gpu-s2idle.sh
set -u
K=$(cd "$(dirname "$0")/../.." && pwd)
R="$K/lt02/tools/gpu_s2idle_resumo.py"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
falhas=0
confere() {  # confere <name> <expected csv> <expected exit> <log> [run id]
    got=$(python3 -I "$R" "$4" "${5:-A}" 2> /dev/null); rc=$?
    if [ "$got" = "$2" ] && [ "$rc" = "$3" ]; then echo "ok    $1"
    else echo "FALHA $1: '$got' saida $rc, esperado '$2' saida $3"; falhas=$((falhas + 1)); fi
}

cat > "$T/rodada" <<'EOF'
[100.0] etnaviv-gpu c0400000.gpu: recover hung GPU!
[101.0] gpu-s2idle A inicio 4
[104.0] gpu-s2idle A ciclo 1
[104.1] PM: suspend entry (s2idle)
[160.0] PM: suspend exit
[161.0] etnaviv-gpu c0400000.gpu: recover hung GPU!
[161.0] etnaviv-gpu c0400000.gpu: offending task: BootAnimation (/system/bin/bootanimation)
[167.0] gpu-s2idle A ciclo 2
[167.1] PM: suspend entry (s2idle)
[167.2] etnaviv-gpu c0400000.gpu: PM: failed to suspend: error -16
[167.3] Abort: Device c0400000.gpu failed to suspend: error -16
[167.4] PM: suspend exit
[173.0] gpu-s2idle A ciclo 3
[173.1] PM: suspend entry (s2idle)
[229.0] PM: suspend entry (s2idle)
[229.1] PM: suspend exit
[229.2] PM: suspend exit
[235.0] gpu-s2idle A ciclo 4
[235.1] PM: suspend entry (s2idle)
[235.4] Abort: Device alarmtimer.0.auto failed to suspend: error -16
[235.5] PM: suspend exit
[241.0] gpu-s2idle A fim
[300.0] etnaviv-gpu c0400000.gpu: GPU failed to reset: FE not idle, 3D not idle, 2D not idle
EOF
confere "travada no 1, GPU recusou o 2, entradas aninhadas no 3, alarmtimer no 4" \
    "4,2,2,1,1,0,alarmtimer.0.auto+c0400000.gpu" 1 "$T/rodada"

grep -v 'recover hung' "$T/rodada" > "$T/limpa"
confere "sem travada dentro da rodada: sai com 0 (a de fora nao conta)" \
    "4,2,2,1,0,0,alarmtimer.0.auto+c0400000.gpu" 0 "$T/limpa"

sed 's/^\[241.0\] gpu-s2idle A fim$/[240.0] etnaviv-gpu c0400000.gpu: GPU failed to reset: FE not idle\n&/' "$T/limpa" > "$T/reset"
confere "reset falho dentro da rodada" "4,2,2,1,0,1,alarmtimer.0.auto+c0400000.gpu" 1 "$T/reset"

grep -v 'gpu-s2idle A fim' "$T/rodada" > "$T/semfim"
confere "rodada sem fim" "" 2 "$T/semfim"
confere "outra rodada" "" 2 "$T/rodada" B

python3 -I "$R" "$T/rodada" > /dev/null 2>&1; [ $? = 2 ] && echo "ok    uso errado sai com 2" || { echo "FALHA uso errado"; falhas=$((falhas + 1)); }

[ "$falhas" = 0 ] && echo "test-gpu-s2idle: ok" || { echo "test-gpu-s2idle: $falhas falhas"; exit 1; }

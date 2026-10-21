#!/bin/bash
# Gate test of lt02/tools/tecla-power.py on logcat lines shaped like the
# tablet's (21/10): a cycle with the ColorFade (the first press DraVee made,
# 935 ms to the panel off), a cycle without it, with a slow setLight counted,
# the screen on lines before a "Waking up" not taken, a cycle cut before the
# wake is an error and exit 1, a log with no press is an error.
# usage: lt02/tools/test-tecla-power.sh
set -u
K=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
falhas=0
confere() {  # confere <name> <expected stdout> <expected exit> <log file>
    got=$(python3 -I "$K/lt02/tools/tecla-power.py" "$4" 2> "$T/err"); rc=$?
    if [ "$got" = "$2" ] && [ $rc = "$3" ]; then echo "ok    $1"
    else echo "FALHA $1: rc=$rc, $got"; falhas=$((falhas + 1)); fi
}
H=ciclo,apagar_ms,fade_ms,acender_painel_ms,acender_ms,luz_lenta

cat > "$T/fade" <<'EOF'
10-20 17:27:28.955   309   420 I intercept_power: [ACTION_DOWN,0,0]
10-20 17:27:29.162   309   420 I PowerManagerService: Going to sleep due to power_button (uid 1000)...
10-20 17:27:30.004   309   351 I DisplayPowerController: Blocking screen off
10-20 17:27:30.097   158   158 D SurfaceFlinger: Setting power mode 0 on display 0
10-20 17:27:30.607   309   420 I PowerManagerService: Waking up from Asleep (uid=1000, reason=WAKE_REASON_POWER_BUTTON, details=android.policy:POWER)...
10-20 17:27:30.643   158   158 D SurfaceFlinger: Setting power mode 2 on display 0
10-20 17:27:30.725   309   351 I DisplayPowerController: Unblocked screen on after 101 ms
EOF
confere "ciclo com o fade (o power do DraVee, 21/10)" "$H
1,935,842,36,118,0" 0 "$T/fade"

cat > "$T/semfade" <<'EOF'
10-20 18:19:27.500   158   158 D SurfaceFlinger: Setting power mode 2 on display 0
10-20 18:19:27.510   309   351 I DisplayPowerController: Unblocked screen on after 90 ms
10-20 18:19:27.560   309   420 I PowerManagerService: Going to sleep due to power_button (uid 1000)...
10-20 18:19:27.566   309   351 I DisplayPowerController: Blocking screen off
10-20 18:19:27.580   309   476 D LightsService: Excessive delay setting light
10-20 18:19:27.603   158   158 D SurfaceFlinger: Setting power mode 0 on display 0
10-20 18:19:32.600   309   420 I PowerManagerService: Waking up from Asleep (uid=1000, reason=WAKE_REASON_POWER_BUTTON, details=android.policy:POWER)...
10-20 18:19:32.633   158   158 D SurfaceFlinger: Setting power mode 2 on display 0
10-20 18:19:32.765   309   351 I DisplayPowerController: Unblocked screen on after 120 ms
EOF
confere "sem fade, luz lenta contada, tela acesa antes do ciclo ignorada" "$H
1,43,6,33,165,1" 0 "$T/semfade"

head -4 "$T/fade" > "$T/cortado"
confere "ciclo sem acordar e erro" "$H" 1 "$T/cortado"
grep -q 'cycle 1 has no acordar, on, desenho' "$T/err" && echo "ok    o erro diz o que falta" \
    || { echo "FALHA mensagem: $(cat "$T/err")"; falhas=$((falhas + 1)); }

echo '10-20 18:19:27.500   158   158 D SurfaceFlinger: Setting power mode 2 on display 0' > "$T/vazio"
confere "log sem tecla e erro" "$H" 1 "$T/vazio"

[ $falhas -eq 0 ] && echo PASSOU || { echo "$falhas falha(s)"; exit 1; }

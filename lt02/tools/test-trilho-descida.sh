#!/bin/bash
# Gate test of lt02/tools/trilho-descida.sh with a fake adb: the cpufreq policy
# and the regulators are folders, dmesg prints the rail line of profile 7, and
# vcc_main reads the top level at the top point, then, after a change to the
# bottom point, the top level once more (the delay) and level 0 from the next
# read on. Checks: that rail passes and puts the governor back; a rail that
# goes down at once fails; one that never comes down fails; a non-root adb and
# a kernel with no rail line are refused. Under a second.
set -euo pipefail
AQUI=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
falha() { echo "FAILED: $*" >&2; exit 1; }

mkdir -p "$T/bin" "$T/pol" "$T/reg/regulator.0" "$T/reg/regulator.1" "$T/reg/regulator.2"
echo "312000 624000 1066000 1205000 1248000" > "$T/pol/scaling_available_frequencies"
echo ondemand > "$T/pol/scaling_governor"
echo 312000 > "$T/pol/scaling_setspeed"
echo vcc_lcd > "$T/reg/regulator.0/name"; echo 3300000 > "$T/reg/regulator.0/microvolts"
echo vcc_main > "$T/reg/regulator.1/name"
echo vcc_sdh > "$T/reg/regulator.2/name"; echo 2800000 > "$T/reg/regulator.2/microvolts"
echo "[    1.03] pxa988-ddr c0100000.memory-controller: rail: fused profile 7 (fuses 0x1003e968 0x3fffc007), 1050/1138/1225/1313 mV, now 1312500 uV" > "$T/dmesg"

cat > "$T/bin/adb" <<EOF
#!/bin/bash
T=$T
EOF
cat >> "$T/bin/adb" <<'EOF'
shift 2
[ "$1" = shell ] || { echo "fake adb: $*" >&2; exit 1; }
c=${2//\/sys\/devices\/system\/cpu\/cpu0\/cpufreq/$T/pol}
c=${c//\/sys\/class\/regulator/$T/reg}
export T
bash -c '
id() { [ -n "${FAKE_USER:-}" ] && echo 2000 || echo 0; }
dmesg() { [ -n "${FAKE_NO_RAIL:-}" ] || command cat "$T/dmesg"; }
sleep() { :; }
cat() {
    case $1 in
        "$T/reg/regulator.1/microvolts")
            sp=$(command cat "$T/pol/scaling_setspeed")
            if [ "$sp" != "$(command cat "$T/sp" 2>/dev/null)" ]; then echo "$sp" > "$T/sp"; echo 0 > "$T/reads"; fi
            n=$(command cat "$T/reads"); echo $((n + 1)) > "$T/reads"
            if [ "$sp" = 1248000 ] || [ -n "${FAKE_NO_DOWN:-}" ]; then echo 1312500
            elif [ "$n" = 0 ] && [ -z "${FAKE_NO_DELAY:-}" ]; then echo 1312500
            else echo 1050000; fi ;;
        *) command cat "$@" ;;
    esac
}
'"$c"
EOF
chmod +x "$T/bin/adb"
run() { rm -f "$T/sp" "$T/reads"; PATH=$T/bin:$PATH "$@"; }

run bash "$AQUI/trilho-descida.sh" > "$T/out1" 2>&1 || falha "healthy rail failed: $(cat "$T/out1")"
grep -q 'levels 1050000..1312500 uV; at 1248000 kHz 1312500, right after 312000 kHz 1312500, 0.5 s later 1050000' "$T/out1" \
    || falha "healthy report: $(cat "$T/out1")"
[ "$(cat "$T/pol/scaling_governor")" = ondemand ] || falha "governor not put back"

if run env FAKE_NO_DELAY=1 bash "$AQUI/trilho-descida.sh" > "$T/out2" 2>&1; then falha "no delay passed"; fi
grep -q 'went down at once' "$T/out2" || falha "no delay: $(cat "$T/out2")"

if run env FAKE_NO_DOWN=1 bash "$AQUI/trilho-descida.sh" > "$T/out3" 2>&1; then falha "never down passed"; fi
grep -q 'did not come down' "$T/out3" || falha "never down: $(cat "$T/out3")"

if run env FAKE_USER=1 bash "$AQUI/trilho-descida.sh" > "$T/out4" 2>&1; then falha "non-root adb passed"; fi
grep -q 'adb is not root' "$T/out4" || falha "non-root: $(cat "$T/out4")"

if run env FAKE_NO_RAIL=1 bash "$AQUI/trilho-descida.sh" > "$T/out5" 2>&1; then falha "no rail passed"; fi
grep -q 'no rail line' "$T/out5" || falha "no rail: $(cat "$T/out5")"
echo "test-trilho-descida: ok"

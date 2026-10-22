#!/bin/bash
# Gate test of lt02/tools/cpufreq-pontos.sh and cpufreq-estresse.sh with a fake
# adb: the cpufreq policy is a folder, regread prints the clock registers of the
# point last written to scaling_setspeed (APMU_CCSR core divider, PLL_SEL source,
# the PLL registers read on the tablet on 2026-10-22, the CIU SRAM timing of
# the vendor's table), each scaling_setspeed
# write in the stress loop counts in stats/total_trans, dmesg is a file. Checks:
# a healthy run passes, writes one CSV line per point and puts the governor back;
# registers stuck at 1205 MHz fail every other point; the SRAM timing left at
# 1205's fails the three points below it; a non-root adb is refused;
# a pxa988-clk error logged during the stress fails it. About 2 s.
set -euo pipefail
AQUI=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
falha() { echo "FAILED: $*" >&2; exit 1; }

mkdir -p "$T/bin" "$T/pol/stats"
echo "312000 624000 1066000 1205000" > "$T/pol/scaling_available_frequencies"
echo ondemand > "$T/pol/scaling_governor"
echo 1205000 > "$T/pol/scaling_setspeed"
: > "$T/trans"; : > "$T/dmesg"

cat > "$T/bin/adb" <<EOF
#!/bin/bash
T=$T
EOF
cat >> "$T/bin/adb" <<'EOF'
shift 2
[ "$1" = shell ] || { echo "fake adb: $*" >&2; exit 1; }
c=${2//\/sys\/devices\/system\/cpu\/cpu0\/cpufreq/$T/pol}
c=${c//\/data\/local\/tmp\/regread/regread}
# the stress loop's change: count it
loop='echo $f > $P/scaling_setspeed;'
case $c in *"$loop"*)
    c=${c//"$loop"/"$loop echo >> \$T/trans;"}
    [ -n "${FAKE_DMESG_ERR:-}" ] && echo "pxa988-clk: cpu: no FC done for 312 MHz" >> "$T/dmesg" ;;
esac
export T
bash -c '
id() { [ -n "${FAKE_USER:-}" ] && echo 2000 || echo 0; }
uname() { echo 6.6-test; }
dmesg() { command cat "$T/dmesg"; }
regread() {
    f=$(command cat "$T/pol/scaling_setspeed")
    if [ "$1" = 0xd4282cc8 ]; then
        [ -n "${FAKE_SRAM_STUCK:-}" ] && f=1205000
        case $f in
            312000|624000) l1=0x88888888 l2=0x00008444 ;;
            1066000) l1=0x99999999 l2=0x00009555 ;;
            *) l1=0xaaaaaaaa l2=0x0000a555 ;;
        esac
        printf "0xd4282cc8 %s\n0xd4282ccc %s\n" $l1 $l2
        return
    fi
    [ -n "${FAKE_STUCK:-}" ] && f=1205000
    case $f in
        312000) ccsr=0x02fd8241 sel=0x000000f0 ;;
        624000) ccsr=0x02fd8240 sel=0x000000f0 ;;
        1066000) ccsr=0x02fd8240 sel=0x000000f8 ;;
        *) ccsr=0x02fd8240 sel=0x000000f4 ;;
    esac
    printf "0xd428280c %s\n0xd42828c4 %s\n0xd4050034 0x001bd800\n0xd4090104 0x668b5228\n0xd405001c 0x000c1163\n0xd4090108 0x66825008\n" $ccsr $sel
}
cat() {
    case $1 in
        "$T/pol/scaling_cur_freq") command cat "$T/pol/scaling_setspeed" ;;
        "$T/pol/stats/total_trans") wc -l < "$T/trans" ;;
        *) command cat "$@" ;;
    esac
}
'"$c"
EOF
chmod +x "$T/bin/adb"
run() { PATH=$T/bin:$PATH CSV=$T/medidas.csv "$@"; }

# points: healthy
run env DORME=0 bash "$AQUI/cpufreq-pontos.sh" > "$T/out1" 2>&1 || falha "healthy points run failed: $(cat "$T/out1")"
[ "$(grep -c '^20.*,6.6-test,' "$T/medidas.csv")" = 4 ] || falha "CSV lines: $(cat "$T/medidas.csv")"
head -1 "$T/medidas.csv" | grep -q '^data,kernel,ponto_khz,core_mhz_regs,md5_64mib_ms,sleep_s,sleep_ms$' || falha "CSV header"
grep -q ',312000,312,' "$T/medidas.csv" || falha "312 MHz not decoded from the registers"
grep -q ',1066000,1066,' "$T/medidas.csv" || falha "1066 MHz not decoded from the registers"
[ "$(cat "$T/pol/scaling_governor")" = ondemand ] || falha "governor not put back"

# points: registers that do not follow
if run env DORME=0 FAKE_STUCK=1 bash "$AQUI/cpufreq-pontos.sh" > "$T/out2" 2>&1; then falha "stuck registers passed"; fi
[ "$(grep -c 'the registers say core 1205 MHz' "$T/out2")" = 3 ] || falha "stuck: $(cat "$T/out2")"
grep -q '3 failure(s)' "$T/out2" || falha "stuck count: $(cat "$T/out2")"

# points: the SRAM timing does not follow
if run env DORME=0 FAKE_SRAM_STUCK=1 bash "$AQUI/cpufreq-pontos.sh" > "$T/out2b" 2>&1; then falha "stuck SRAM timing passed"; fi
[ "$(grep -c 'SRAM timing 0xaaaaaaaa 0x0000a555, the vendor' "$T/out2b")" = 3 ] || falha "SRAM: $(cat "$T/out2b")"
grep -q '624000: SRAM timing 0xaaaaaaaa 0x0000a555, the vendor.s is 0x88888888 0x00008444' "$T/out2b" || falha "SRAM 624: $(cat "$T/out2b")"

# points: adb not root
if run env FAKE_USER=1 bash "$AQUI/cpufreq-pontos.sh" > "$T/out3" 2>&1; then falha "non-root adb passed"; fi
grep -q 'adb is not root' "$T/out3" || falha "non-root: $(cat "$T/out3")"

# stress: healthy
run bash "$AQUI/cpufreq-estresse.sh" 120 > "$T/out4" 2>&1 || falha "healthy stress failed: $(cat "$T/out4")"
# whole rounds of the 12 ordered pairs of 4 points, no point twice in a row: 23 writes a round
feitas=$(sed -n 's/^changes=\([0-9]*\) .*/\1/p' "$T/out4")
[ -n "$feitas" ] && [ "$feitas" -ge 120 ] && [ $((feitas % 23)) = 0 ] || falha "stress count: $(cat "$T/out4")"
grep -q "total_trans 0 -> $feitas;" "$T/out4" || falha "stress trans: $(cat "$T/out4")"
grep -q 'core 1205 MHz at the end' "$T/out4" || falha "stress end point: $(cat "$T/out4")"
[ "$(cat "$T/pol/scaling_governor")" = ondemand ] || falha "stress did not put the governor back"

# stress: the driver logs an error during the run
if run env FAKE_DMESG_ERR=1 bash "$AQUI/cpufreq-estresse.sh" 120 > "$T/out5" 2>&1; then falha "stress with a driver error passed"; fi
grep -q 'the kernel logged pxa988-clk errors' "$T/out5" || falha "stress error: $(cat "$T/out5")"
echo "test-cpufreq-tools: ok"

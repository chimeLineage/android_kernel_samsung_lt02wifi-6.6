#!/bin/bash
# Gate test of lt02/tools/boots-android.sh with a fake adb: each reboot from
# Android lands where the next word of the boot list says (ok: Android with
# sys.boot_completed, falha: TWRP), a reboot from TWRP lands in Android, and
# TWRP's /proc/last_kmsg names the cycle, and bootwatch stops on every third
# read. Checks: all good boots pass with a CSV line each, waiting for
# bootwatch; a failure fails the run, keeps its log under its cycle number,
# runs limpa-param only when valid_boot reads 0 and logs that write; a tablet
# not in Android at the start is refused. sleep is a no-op. Under a second.
set -euo pipefail
AQUI=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
falha() { echo "FAILED: $*" >&2; exit 1; }
mkdir -p "$T/bin" "$T/home/Arquivo/Android/lt02wifi"
printf '#!/bin/sh\nexit 0\n' > "$T/bin/sleep"
{
    echo '#!/bin/bash'
    echo "T=$T"
    cat <<'FAKE'
st=$(cat "$T/state")
if [ "$1" = devices ]; then echo "List of devices attached"; printf '4100dca096e1a000\t%s\n' "$st"; exit 0; fi
shift 2
case "$1" in
    reboot)
        if [ "$st" = device ]; then
            set -- $(cat "$T/boots"); echo "${*:2}" > "$T/boots"
            n=$(( $(cat "$T/n") + 1 )); echo $n > "$T/n"
            [ "$1" = ok ] && echo device > "$T/state" || echo recovery > "$T/state"
        else
            echo device > "$T/state"
        fi ;;
    shell)
        case "$2" in
            'getprop sys.boot_completed') [ "$st" = device ] && echo 1 ;;
            'getprop init.svc.bootwatch')
                w=$(( $(cat "$T/bw" 2>/dev/null || echo 0) + 1 )); echo $w > "$T/bw"
                [ $((w % 3)) = 0 ] && echo stopped || echo running ;;
            'uname -v') echo "#55 SMP PREEMPT" ;;
            'cat /proc/last_kmsg') echo "6.6 log of boot $(cat "$T/n")" ;;
            *'/proc/mounts'*) echo pronto ;;
            '/data/local/tmp/limpa-param -n') echo "valid_boot antes=${FAKE_VB:-1}" ;;
            '/data/local/tmp/limpa-param') echo "valid_boot antes=0"; echo "valid_boot depois=1"; echo x >> "$T/escritas" ;;
            *) echo "fake adb shell: $2" >&2; exit 1 ;;
        esac ;;
esac
FAKE
} > "$T/bin/adb"
chmod +x "$T/bin/adb" "$T/bin/sleep"
run() {
    echo device > "$T/state"; echo 0 > "$T/n"; echo "$1" > "$T/boots"; rm -rf "$T/out" "$T/escritas"
    shift
    HOME=$T/home PATH=$T/bin:$PATH "$@"
}

run "ok ok ok" bash "$AQUI/boots-android.sh" "$T/out" 3 > "$T/o1" 2>&1 || falha "good boots failed: $(cat "$T/o1")"
grep -q '^3 of 3 boots completed, 0 failed$' "$T/o1" || falha "good summary: $(cat "$T/o1")"
[ "$(cat "$T/bw")" = 9 ] || falha "did not wait for bootwatch after each good boot ($(cat "$T/bw") reads)"
[ "$(grep -c ',#55,ok,' "$T/out/boots.csv")" = 3 ] || falha "good CSV: $(cat "$T/out/boots.csv")"

if run "ok falha ok" env FAKE_VB=0 bash "$AQUI/boots-android.sh" "$T/out" 3 > "$T/o2" 2>&1; then falha "a failed boot passed"; fi
grep -q '^2 of 3 boots completed, 1 failed$' "$T/o2" || falha "failure summary: $(cat "$T/o2")"
grep -q '6.6 log of boot 2' "$T/out/falha-2.txt" || falha "failure log: $(cat "$T/out/falha-2.txt" 2>&1)"
grep -q '^2,.*,twrp,falha,' "$T/out/boots.csv" || falha "failure CSV: $(cat "$T/out/boots.csv")"
[ "$(wc -l < "$T/escritas")" = 1 ] || falha "limpa-param did not run once with valid_boot 0"
grep -q 'limpa-param, boots-android ciclo 2' "$T/home/Arquivo/Android/lt02wifi/PROGRESSO-aogo.md" || falha "PARAM write not logged"

if run "falha" bash "$AQUI/boots-android.sh" "$T/out" 1 > "$T/o3" 2>&1; then falha "a failed boot passed (valid_boot 1)"; fi
[ ! -e "$T/escritas" ] || falha "limpa-param wrote with valid_boot 1"

echo recovery > "$T/state"
if HOME=$T/home PATH=$T/bin:$PATH bash "$AQUI/boots-android.sh" "$T/out" 1 > "$T/o4" 2>&1; then falha "start in TWRP passed"; fi
grep -q 'not in Android' "$T/o4" || falha "start in TWRP: $(cat "$T/o4")"
echo "test-boots-android: ok"

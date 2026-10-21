#!/bin/bash
# Host test of lt02/tools/android-reqs.py on a fake kernel tree: a symbol the
# tree defines and the .config meets, one it does not meet, one in MOVED, the
# ARM group of a conditional xml read and the x86 one skipped, and a symbol
# neither in the tree nor in MOVED failing the run.
set -u
K=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d "$K/lt02/.test.XXXXXX") || exit 1
trap 'rm -rf "$T"' EXIT
R="python3 -I $K/lt02/tools/android-reqs.py"
falhas=0
ok()    { echo "ok    $1"; }
falha() { echo "FALHA $1"; falhas=$((falhas + 1)); }

mkdir -p "$T/tree/init" && cd "$T/tree" && git init -q .
printf 'config AIO\n\tbool "aio"\n\nconfig FUTEX\n\tbool\n\nconfig OABI_COMPAT\n\tbool\n\nconfig RETPOLINE\n\tbool\n' > init/Kconfig
git add init/Kconfig
printf 'CONFIG_AIO=y\nCONFIG_FUTEX=n\nCONFIG_EMBEDDED=y\n' > "$T/base.config"
cat > "$T/cond.xml" <<'XML'
<kernel minlts="4.19.42" />
<group>
	<conditions><config><key>CONFIG_ARM</key><value type="bool">y</value></config></conditions>
	<config><key>CONFIG_OABI_COMPAT</key><value type="bool">n</value></config>
</group>
<group>
	<conditions><config><key>CONFIG_X86</key><value type="bool">y</value></config></conditions>
	<config><key>CONFIG_RETPOLINE</key><value type="bool">y</value></config>
</group>
XML
printf 'CONFIG_AIO=y\n' > "$T/.config"

out=$($R "$T/tree" "$T/.config" "$T/base.config" "$T/cond.xml" 2>&1); rc=$?
[ $rc = 0 ] || falha "run failed: $out"
grep -q '| `AIO` | y | base.config:1 | init/Kconfig:1 | y | present |' <<< "$out" && ok "present and met" || falha "AIO: $out"
grep -q '| `FUTEX` | n |.*| n | present |' <<< "$out" && ok "n asked, unset: met" || falha "FUTEX: $out"
grep -q '| `EMBEDDED` |.*renamed: EXPERT |' <<< "$out" && ok "renamed from MOVED" || falha "EMBEDDED: $out"
grep -q '| `OABI_COMPAT` | n | cond.xml:4 |' <<< "$out" && ok "ARM group of the xml" || falha "OABI_COMPAT: $out"
grep -q 'RETPOLINE' <<< "$out" && falha "x86 group read" || ok "x86 group skipped"
printf 'CONFIG_AIO=n\n' > "$T/.config"
$R "$T/tree" "$T/.config" "$T/base.config" | grep -q '| `AIO` |.*present, not met in u1 |' \
    && ok "present, not met" || falha "AIO not met not flagged"
printf 'CONFIG_NOPE_NEVER=y\n' >> "$T/base.config"
out=$($R "$T/tree" "$T/.config" "$T/base.config" 2>&1) && falha "unknown symbol passed" \
    || { grep -q 'NOPE_NEVER (base.config:4)' <<< "$out" && ok "unknown symbol fails with its line" || falha "unknown: $out"; }

[ $falhas = 0 ] && echo "android-reqs: PASSED" || { echo "android-reqs: $falhas failure(s)"; exit 1; }

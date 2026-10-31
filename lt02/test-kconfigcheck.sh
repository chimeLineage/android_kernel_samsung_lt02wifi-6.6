#!/bin/bash
# Gate test of lt02/kconfigcheck.py, offline, under a second: a small kconfigcheck.toml with an alias, version
# ranges (one compound), an arch filter, a list and a string, against a config. Checks that only the sections
# for 6.6 on armv7 apply, that y and m each accept a module or built in, that n fails on y, that a list item
# missing from the string fails, that the fragment prints the rules and refuses an option asked two ways.
# Mutants (compound range read as its first condition only, arch filter ignored, y refusing a module) fail.
# usage: lt02/test-kconfigcheck.sh
set -u
S=$(cd "$(dirname "$0")" && pwd)/kconfigcheck.py
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
falhas=0
ok()    { echo "ok    $1"; }
falha() { echo "FALHA $1"; falhas=$((falhas + 1)); }

cat > "$T/k.toml" <<'TOML'
[aliases]
community = ["category:default", "category:extra"]

["category:default".">=0.0.0"."all"]
DEVTMPFS = "y"
FUSE_FS = "m"
KINETO_GAN = "n"
CMDLINE_X = "abc"
BINDERS = ["binder", "hwbinder"]

["category:default".">=6.0.0 <6.5_rc1"."all"]
ONLY_60_TO_64 = "y"

["category:default".">=6.6"."armv7"]
NEON_ONLY = "y"

["category:default".">=6.6"."aarch64"]
ARM64_ONLY = "y"

["category:extra"."<6.6"."all"]
OLD_ONLY = "y"
TOML
cat > "$T/bom.config" <<'CFG'
CONFIG_DEVTMPFS=m
CONFIG_FUSE_FS=y
# CONFIG_KINETO_GAN is not set
CONFIG_CMDLINE_X="abc"
CONFIG_BINDERS="hwbinder,vndbinder,binder"
CONFIG_NEON_ONLY=y
CFG
cat > "$T/ruim.config" <<'CFG'
CONFIG_FUSE_FS=y
CONFIG_KINETO_GAN=y
CONFIG_CMDLINE_X="abd"
CONFIG_BINDERS="binder"
CFG

roda() { python3 -I "$1" check "$T/k.toml" community 6.6.143 armv7 "$2" > "$T/o" 2>&1; }
roda "$S" "$T/bom.config" && grep -qx '0 problems' "$T/o" \
    && ok "config boa: 0 problemas (y aceita m, m aceita y, lista em qualquer ordem)" || falha "config boa: $(cat "$T/o")"
roda "$S" "$T/ruim.config"; rc=$?
[ $rc = 1 ] && grep -qx '5 problems' "$T/o" && ok "config ruim: exit 1 e 5 problemas" || falha "config ruim rc=$rc: $(cat "$T/o")"
for o in DEVTMPFS KINETO_GAN CMDLINE_X BINDERS NEON_ONLY; do
    grep -q "^CONFIG_$o " "$T/o" || falha "faltou o problema de $o"
done
grep -qE 'ONLY_60_TO_64|ARM64_ONLY|OLD_ONLY' "$T/o" && falha "regra fora da versao ou da arquitetura entrou: $(cat "$T/o")" \
    || ok "so as regras de 6.6 em armv7 contam"
python3 -I "$S" fragment "$T/k.toml" community 6.6.143 armv7 > "$T/f" 2>&1
grep -qx 'CONFIG_BINDERS="binder,hwbinder"' "$T/f" && grep -qx '# CONFIG_KINETO_GAN is not set' "$T/f" \
    && grep -qx 'CONFIG_CMDLINE_X="abc"' "$T/f" && [ "$(wc -l < "$T/f")" = 6 ] \
    && ok "fragment: as 6 regras que valem, no formato do .config" || falha "fragment: $(cat "$T/f")"
printf '\n["category:extra".">=0.0.0"."all"]\nDEVTMPFS = "n"\n' >> "$T/k.toml"
python3 -I "$S" fragment "$T/k.toml" community 6.6.143 armv7 > "$T/f" 2>&1 && falha "fragment aceitou opcao pedida de dois jeitos" \
    || { grep -q 'CONFIG_DEVTMPFS asked as' "$T/f" && ok "fragment recusa opcao pedida de dois jeitos" || falha "fragment: $(cat "$T/f")"; }
head -n -3 "$T/k.toml" > "$T/k2.toml" && mv "$T/k2.toml" "$T/k.toml"

# Mutants
sed 's/    for cond in rule.split():/    for cond in rule.split()[:1]:/' "$S" > "$T/m1.py"
roda "$T/m1.py" "$T/bom.config"; grep -q ONLY_60_TO_64 "$T/o" && ok "mutante da faixa composta pego" \
    || falha "mutante da faixa composta passou"
sed "s/if archs != 'all' and arch not in archs.split():/if False:/" "$S" > "$T/m2.py"
roda "$T/m2.py" "$T/bom.config"; grep -q ARM64_ONLY "$T/o" && ok "mutante sem filtro de arquitetura pego" \
    || falha "mutante sem filtro de arquitetura passou"
sed "s/    if want in ('y', 'm'):/    if want == 'm':/" "$S" > "$T/m3.py"
roda "$T/m3.py" "$T/bom.config"; grep -q '^CONFIG_DEVTMPFS' "$T/o" && ok "mutante que recusa modulo pro y pego" \
    || falha "mutante que recusa modulo pro y passou"

[ $falhas = 0 ] && echo PASSOU || { echo "$falhas falhas"; exit 1; }

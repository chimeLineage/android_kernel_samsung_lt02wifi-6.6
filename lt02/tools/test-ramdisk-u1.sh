#!/bin/bash
# Gate test of lt02/tools/ramdisk-u1.py on boot images built here: the fstab
# rewritten to /dev/block/by-name/ with every other entry, mode and byte kept;
# refused, with nothing written, for an fstab without the old path, a ramdisk
# without the fstab, a hard link, and a file that is no boot image. With the
# 17.1 #13 boot.img present (boot17/b13), the same checks on the real ramdisk.
# usage: lt02/tools/test-ramdisk-u1.sh
set -u
K=$(cd "$(dirname "$0")/../.." && pwd)
R=$K/lt02/tools/ramdisk-u1.py
B13=$HOME/Arquivo/Android/lt02wifi/boot17/b13/boot.img
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
falhas=0
ok() { echo "ok    $1"; }
falha() { echo "FALHA $1"; falhas=$((falhas + 1)); }

# bootimg <ramdisk dir> <out>: boot image v0, page 2048, a 3000 byte kernel
bootimg() {
    (cd "$1" && find . -mindepth 1 | sort | cpio -o -H newc --quiet) | gzip -9 > "$2.rd"
    python3 -I - "$2.rd" "$2" <<'PY'
import struct, sys
rd = open(sys.argv[1], 'rb').read()
page, kernel = 2048, b'K' * 3000
head = b'ANDROID!' + struct.pack('<8I', len(kernel), 0x8000, len(rd), 0x1000000, 0, 0, 0x100, page)
pad = lambda b: b + b'\0' * (-len(b) % page)
open(sys.argv[2], 'wb').write(pad(head) + pad(kernel) + pad(rd))
PY
}
# listing <ramdisk.gz>: name, mode, owner, time of each entry, sizes left out
listing() { zcat "$1" | cpio -itv --quiet 2>/dev/null | awk '{ $5 = ""; print }'; }
extrai() { rm -rf "$2"; mkdir -p "$2" && (cd "$2" && zcat "$1" | cpio -idm --quiet 2>/dev/null); }

D=$T/raiz; mkdir -p "$D/dev" "$D/sys"
printf '%s\n' '# Particoes pelo /dev/block/platform/sdhci-pxav3.2/by-name do stock' \
    '/dev/block/platform/sdhci-pxav3.2/by-name/SYSTEM /system ext4 ro wait,first_stage_mount' \
    '/dev/block/platform/sdhci-pxav3.2/by-name/CACHE /cache ext4 noatime wait,check' \
    '/devices/platform/sdhci-pxav3.0/mmc_host* auto auto defaults voldmanaged=sdcard1:auto' > "$D/fstab.pxa988"
head -c 5000 /dev/urandom > "$D/init"
chmod 0640 "$D/fstab.pxa988"; chmod 0750 "$D/init"
bootimg "$D" "$T/boot.img"

saida=$(python3 -I "$R" "$T/boot.img" "$T/u1.gz" 2>&1)
extrai "$T/u1.gz" "$T/x"
if [ "$(grep -c '^/dev/block/by-name/' "$T/x/fstab.pxa988")" = 2 ] \
    && ! grep -v '^#' "$T/x/fstab.pxa988" | grep -q sdhci-pxav3.2 \
    && grep -q '^/devices/platform/sdhci-pxav3.0/mmc_host\*' "$T/x/fstab.pxa988"; then
    ok "fstab: as duas particoes em /dev/block/by-name, o microSD e o comentario intocados"
else
    falha "fstab reescrito errado: $(cat "$T/x/fstab.pxa988") [$saida]"
fi
cmp -s "$D/init" "$T/x/init" && ok "init byte a byte igual" || falha "init mudou"
[ "$(listing "$T/u1.gz")" = "$(listing "$T/boot.img.rd")" ] \
    && ok "mesma lista de entradas, modos, donos e datas" || falha "lista mudou: $(diff <(listing "$T/boot.img.rd") <(listing "$T/u1.gz"))"
echo "$saida" | grep -q "fstab.pxa988: 2 paths" && ok "relata 2 caminhos trocados" || falha "relato: $saida"

recusa() {  # recusa <name> <boot.img> <expected message>
    rm -f "$T/out.gz"
    if saida=$(python3 -I "$R" "$2" "$T/out.gz" 2>&1); then
        falha "$1: aceitou"
    elif [ -e "$T/out.gz" ]; then
        falha "$1: recusou mas escreveu a saida"
    elif echo "$saida" | grep -q "$3"; then
        ok "$1"
    else
        falha "$1: mensagem [$saida]"
    fi
}
cp "$D/fstab.pxa988" "$T/fstab-bom"
printf '%s\n' '/dev/block/platform/sdhci-pxav3.2/by-name/SYSTEM /system ext4 ro wait' \
    '/dev/block/platform/sdhci-pxav3.2/mmcblk0p11 /cache ext4 noatime wait' > "$D/fstab.pxa988"
bootimg "$D" "$T/sobra.img"
recusa "fstab que ainda nomeia sdhci-pxav3.2 fora de comentario" "$T/sobra.img" "still names sdhci-pxav3.2"

cp "$T/fstab-bom" "$D/fstab.pxa988"
sed -i 's#/dev/block/platform/sdhci-pxav3.2/by-name/#/dev/mmcblk0p#' "$D/fstab.pxa988"
bootimg "$D" "$T/semvelho.img"
recusa "fstab sem o caminho antigo" "$T/semvelho.img" "names no partition"

rm "$D/fstab.pxa988"; bootimg "$D" "$T/semfstab.img"
recusa "ramdisk sem fstab" "$T/semfstab.img" "no fstab.pxa988"

ln "$D/init" "$D/init2"; bootimg "$D" "$T/hardlink.img"
recusa "hard link" "$T/hardlink.img" "hard link"

head -c 4096 /dev/zero > "$T/zeros.img"
recusa "arquivo que nao e boot image" "$T/zeros.img" "not an Android boot image"

if [ -f "$B13" ]; then
    python3 -I - "$B13" "$T/b13.rd" <<'PY'
import struct, sys
b = open(sys.argv[1], 'rb').read()
ks, _, rs, _, _, _, _, ps = struct.unpack_from('<8I', b, 8)
o = ps + (ks + ps - 1) // ps * ps
open(sys.argv[2], 'wb').write(b[o:o + rs])
PY
    if ! saida=$(python3 -I "$R" "$B13" "$T/b13u1.gz" 2>&1); then
        falha "17.1 #13: recusou [$saida]"
        echo "FALHOU ($falhas)"; exit 1
    fi
    extrai "$T/b13.rd" "$T/b13"; extrai "$T/b13u1.gz" "$T/b13u1"
    so=$(LC_ALL=C diff -rq "$T/b13" "$T/b13u1" | awk '{ print $2 }' | xargs -r -n1 basename)
    [ "$so" = fstab.pxa988 ] && ok "17.1 #13: so o fstab muda" || falha "17.1 #13: diferem [$so]"
    [ "$(listing "$T/b13u1.gz")" = "$(listing "$T/b13.rd")" ] \
        && ok "17.1 #13: mesma lista de entradas" || falha "17.1 #13: lista mudou"
    n=$(grep -c '^/dev/block/by-name/' "$T/b13u1/fstab.pxa988")
    [ "$n" = 6 ] && ok "17.1 #13: 6 particoes em /dev/block/by-name" || falha "17.1 #13: $n particoes"
    [ "$(stat -c %s "$T/b13u1.gz")" -le 1048576 ] && ok "17.1 #13: cabe em 1 MiB" || falha "17.1 #13: passa de 1 MiB"
else
    echo "pulado 17.1 #13: sem $B13"
fi

[ $falhas = 0 ] && echo PASSOU || { echo "FALHOU ($falhas)"; exit 1; }

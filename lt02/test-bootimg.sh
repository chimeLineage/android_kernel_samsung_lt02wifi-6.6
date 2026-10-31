#!/bin/bash
# Gate test of lt02/bootimg.sh, offline: a fake stage dir with a real DTB, a
# reference boot.img made with the 17.1 header values and a fake 17.1 zip.
# Checks that the boot image keeps every load address and the page size of the
# reference, carries the zImage with the DTB appended and an empty ramdisk, that
# EXTRA_BOOTARGS land in the appended DTB (the Sbl ignores the boot.img command
# line) and the DTB stays untouched without them, and that both TWRP zips write
# the right boot.img to the KERNEL partition behind the device assert; a stage
# dir with ramdisk.cpio.gz gets that ramdisk instead of the empty one. RAMDISK,
# which no stage uses any more, is refused. Mutants of the script (DTB not
# appended, 4096 byte pages, extra arguments dropped, ramdisk.cpio.gz ignored) fail.
# usage: lt02/test-bootimg.sh
set -u
K=$(cd "$(dirname "$0")/.." && pwd)
MK=${MKBOOTIMG:-$HOME/Arquivo/Android/lt02wifi/src/lineage-17.1/system/core/mkbootimg/mkbootimg.py}
DTC=${DTC:-$HOME/BuildDir/lineage-24/prebuilts/misc/linux-x86/dtc/dtc}
[ -f "$MK" ] || { echo "FALHA mkbootimg.py not found: $MK"; exit 1; }
[ -x "$DTC" ] || { echo "FALHA dtc not found: $DTC"; exit 1; }
T=$(mktemp -d "$K/lt02/.test.XXXXXX") || exit 1
trap 'rm -rf "$T"' EXIT
falhas=0
ok()    { echo "ok    $1"; }
falha() { echo "FALHA $1"; falhas=$((falhas + 1)); }

BASE="console=tty0 loglevel=7 nosmp rdinit=/init"
E=$T/d1-test; mkdir "$E"
head -c 70000 /dev/urandom > "$E/zImage"
printf '/dts-v1/;\n/ {\n\tmodel = "teste";\n\tchosen {\n\t\tbootargs = "%s";\n\t};\n};\n' "$BASE" \
    | "$DTC" -q -I dts -O dtb -o "$E/pxa986-samsung-lt02wifi.dtb" - || { echo "FALHA dtb de teste"; exit 1; }
head -c 5000 /dev/urandom > "$T/k171"; head -c 3000 /dev/urandom > "$T/r171"
python3 -I "$MK" --kernel "$T/k171" --ramdisk "$T/r171" --base 0x10000000 --kernel_offset 0x8000 \
    --ramdisk_offset 0x1000000 --second_offset 0xf00000 --tags_offset 0x100 --pagesize 2048 \
    --header_version 0 --cmdline "androidboot.hardware=pxa988" -o "$T/boot171.img"
mkdir -p "$T/z/META-INF/com/google/android"
printf 'binario do twrp' > "$T/z/META-INF/com/google/android/update-binary"
printf '%s\n' 'assert(getprop("ro.product.device") == "lt02wifi" || getprop("ro.product.device") == "lt02" || abort("E3004: no"););' \
    'ui_print("17.1");' > "$T/z/META-INF/com/google/android/updater-script"
(cd "$T/z" && python3 -I -m zipfile -c "$T/z171.zip" META-INF) || { echo "FALHA zip falso"; exit 1; }

roda() {  # roda <script> [EXTRA_BOOTARGS]
    rm -f "$E"/boot.img "$E"/*.zip "$E"/SHA256SUMS "$E"/appended.dt*
    BOOT171=$T/boot171.img ZIP171=$T/z171.zip MKBOOTIMG=$MK DTC=$DTC EXTRA_BOOTARGS=${2:-} \
        bash "$1" "$E" > "$T/saida" 2>&1
}

confere() {  # confere <bootargs esperados>: prints the failures, exit 0 when all pass
    [ -f "$E/boot.img" ] || { echo "sem boot.img"; return 1; }
    "$DTC" -q -I dtb -O dts "$E/appended.dtb" 2>/dev/null | sed -n 's/.*bootargs = "\(.*\)";/\1/p' > "$T/bootargs"
    python3 -I - "$E" "$T/boot171.img" "$1" "$T/bootargs" <<'PY'
import gzip, struct, sys, zipfile
e, ref, want, got_file = sys.argv[1:]
got = open(got_file).read().strip()
falhas = []
def hdr(p):
    h = open(p, 'rb').read(1648)
    return struct.unpack('<10I', h[8:48]), h[64:576].split(b'\0')[0].decode()
(ks, ka, rs, ra, ss, sa, ta, pg, hv, osv), cmd = hdr(f'{e}/boot.img')
(_, rka, _, rra, _, rsa, rta, rpg, rhv, _), _ = hdr(ref)
if (ka, ra, sa, ta, pg, hv) != (rka, rra, rsa, rta, rpg, rhv):
    falhas.append('enderecos ou pagina diferentes do boot.img do 17.1: '
                  f'{(hex(ka), hex(ra), hex(sa), hex(ta), pg, hv)} x {(hex(rka), hex(rra), hex(rsa), hex(rta), rpg, rhv)}')
img = open(f'{e}/boot.img', 'rb').read()
if img[pg:pg + ks] != open(f'{e}/zImage', 'rb').read() + open(f'{e}/appended.dtb', 'rb').read():
    falhas.append('kernel do boot.img nao e zImage + DTB anexado')
if got != want:
    falhas.append(f'bootargs do DTB anexado: {got!r}, esperado {want!r}')
roff = pg + (ks + pg - 1) // pg * pg
rd = img[roff:roff + rs]
cpio = gzip.decompress(rd)
if not cpio.startswith(b'070701') or b'TRAILER!!!' not in cpio or cpio.count(b'070701') != 1:
    falhas.append('ramdisk nao e um cpio vazio')
if cmd != want:
    falhas.append(f'cmdline do cabecalho: {cmd!r}, esperado {want!r}')
for nome, boot in (('d1-test.zip', img), ('volta-17.1.zip', open(ref, 'rb').read())):
    z = zipfile.ZipFile(f'{e}/{nome}')
    s = z.read('META-INF/com/google/android/updater-script').decode()
    if z.read('boot.img') != boot:
        falhas.append(f'{nome}: boot.img errado')
    if z.read('META-INF/com/google/android/update-binary') != b'binario do twrp':
        falhas.append(f'{nome}: update-binary nao veio do zip do 17.1')
    if not s.startswith('assert(getprop("ro.product.device")'):
        falhas.append(f'{nome}: sem o assert do aparelho')
    if 'package_extract_file("boot.img", "/dev/block/platform/sdhci-pxav3.2/by-name/KERNEL");' not in s:
        falhas.append(f'{nome}: nao grava a particao KERNEL')
print('\n'.join(falhas)); sys.exit(1 if falhas else 0)
PY
}

if roda "$K/lt02/bootimg.sh" && out=$(confere "$BASE"); then
    ok "boot.img com o cabecalho do 17.1, zImage + DTB e ramdisk vazio; zips gravam a KERNEL"
else
    falha "bootimg.sh: $(cat "$T/saida") ${out:-}"
fi
cmp -s "$E/appended.dtb" "$E/pxa986-samsung-lt02wifi.dtb" && ok "sem EXTRA_BOOTARGS o DTB vai intocado" \
    || falha "sem EXTRA_BOOTARGS o DTB anexado mudou"
grep -q 'd1-test.zip' "$E/SHA256SUMS" 2>/dev/null && ok "SHA256SUMS com os artefatos" || falha "SHA256SUMS"
if roda "$K/lt02/bootimg.sh" nohlt && out=$(confere "$BASE nohlt"); then
    ok "EXTRA_BOOTARGS entram no bootargs do DTB anexado e no cabecalho"
else
    falha "EXTRA_BOOTARGS: $(cat "$T/saida") ${out:-}"
fi

# The stage's own ramdisk (P1, postmarketOS): it goes into the boot.img as it is
rd_confere() {  # prints the failures, exit 0 when the boot.img ramdisk is $E/ramdisk.cpio.gz
    python3 -I - "$E" <<'PY'
import struct, sys
e = sys.argv[1]
img = open(f'{e}/boot.img', 'rb').read()
ks, ka, rs, ra, ss, sa, ta, pg = struct.unpack('<8I', img[8:40])
roff = pg + (ks + pg - 1) // pg * pg
ok = img[roff:roff + rs] == open(f'{e}/ramdisk.cpio.gz', 'rb').read()
print('' if ok else 'o ramdisk do boot.img nao e o ramdisk.cpio.gz da etapa'); sys.exit(0 if ok else 1)
PY
}
python3 -I -c 'import gzip, sys; open(sys.argv[1], "wb").write(gzip.compress(b"070701" + b"x" * 5000, mtime=0))' \
    "$E/ramdisk.cpio.gz"
if roda "$K/lt02/bootimg.sh" && out=$(rd_confere); then
    grep -q 'ramdisk.cpio.gz (' "$T/saida" && ok "ramdisk.cpio.gz da etapa vai pro boot.img" \
        || falha "ramdisk.cpio.gz: a saida nao diz qual ramdisk: $(tail -1 "$T/saida")"
else
    falha "ramdisk.cpio.gz: $(cat "$T/saida") ${out:-}"
fi
sed 's|if \[ -f "$E/ramdisk.cpio.gz" \]; then|if false; then|' "$K/lt02/bootimg.sh" > "$T/m4.sh"
roda "$T/m4.sh"; rd_confere > /dev/null && falha "mutante que ignora o ramdisk.cpio.gz passou" \
    || ok "mutante que ignora o ramdisk.cpio.gz pego"
rm -f "$E/ramdisk.cpio.gz"

# Mutantes
sed 's|cat "$E/zImage" "$E/appended.dtb" > "$E/zImage-dtb"|cp "$E/zImage" "$E/zImage-dtb"|' "$K/lt02/bootimg.sh" > "$T/m1.sh"
roda "$T/m1.sh"; confere "$BASE" > /dev/null && falha "mutante sem DTB anexado passou" || ok "mutante sem DTB anexado pego"
sed "s|'--pagesize', str(page)|'--pagesize', '4096'|" "$K/lt02/bootimg.sh" > "$T/m2.sh"
roda "$T/m2.sh"; confere "$BASE" > /dev/null && falha "mutante com pagina de 4096 passou" || ok "mutante com pagina de 4096 pego"
sed 's|if \[ -n "$EXTRA_BOOTARGS" \]; then|if false; then|' "$K/lt02/bootimg.sh" > "$T/m3.sh"
roda "$T/m3.sh" nohlt; confere "$BASE nohlt" > /dev/null && falha "mutante que ignora EXTRA_BOOTARGS passou" \
    || ok "mutante que ignora EXTRA_BOOTARGS pego"

rm -f "$E"/boot.img
BOOT171=$T/boot171.img ZIP171=$T/z171.zip MKBOOTIMG=$MK DTC=$DTC RAMDISK=$T/r171 bash "$K/lt02/bootimg.sh" "$E" \
    > "$T/saida" 2>&1 && falha "RAMDISK passou" \
    || { [ ! -f "$E/boot.img" ] && grep -q 'RAMDISK is gone' "$T/saida" && ok "RAMDISK recusado" \
         || falha "RAMDISK: $(cat "$T/saida")"; }
roda "$K/lt02/bootimg.sh"; rm -f "$E/zImage"
BOOT171=$T/boot171.img ZIP171=$T/z171.zip MKBOOTIMG=$MK DTC=$DTC bash "$K/lt02/bootimg.sh" "$E" > "$T/saida" 2>&1 \
    && falha "sem zImage passou" || { grep -q 'missing:' "$T/saida" && ok "sem zImage para com 'missing'" || falha "sem zImage: $(cat "$T/saida")"; }

[ $falhas = 0 ] && echo PASSOU || { echo "FALHOU ($falhas)"; exit 1; }

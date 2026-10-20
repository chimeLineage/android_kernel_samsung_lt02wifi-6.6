#!/bin/bash
# Gate test of lt02/bootimg.sh, offline: a fake stage dir with a real DTB, a
# reference boot.img made with the 17.1 header values and a fake 17.1 zip.
# Checks that the boot image keeps every load address and the page size of the
# reference, carries the zImage with the DTB appended and an empty ramdisk, that
# EXTRA_BOOTARGS land in the appended DTB (the Sbl ignores the boot.img command
# line) and the DTB stays untouched without them, and that both TWRP zips write
# the right boot.img to the KERNEL partition behind the device assert. With
# RAMDISK, the boot image carries that ramdisk padded with zeros to the 1 MiB the
# Sbl announces, and a ramdisk over 1 MiB, not gzip, without /init or missing is
# refused. Mutants of the script (DTB not appended, 4096 byte pages, extra
# arguments dropped, no 1 MiB limit, no padding) fail.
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

# Ramdisks for RAMDISK=: a gzip newc cpio with the given entries (name, size of
# random content), and a file that is not gzip
cpio() {  # cpio <out> <name> <size> [<name> <size>...]
    python3 -I - "$@" <<'PY'
import gzip, os, sys
out, args = sys.argv[1], sys.argv[2:]
def entry(name, data, mode):
    n = name.encode() + b'\0'
    h = b'070701' + b''.join(b'%08X' % v for v in (1, mode, 0, 0, 1, 0, len(data), 0, 0, 0, 0, len(n), 0))
    r = h + n
    r += b'\0' * (-len(r) % 4)
    return r + data + b'\0' * (-len(data) % 4)
a = b''.join(entry(args[i], os.urandom(int(args[i + 1])), 0o100755) for i in range(0, len(args), 2))
a += entry('TRAILER!!!', b'', 0)
open(out, 'wb').write(gzip.compress(a, mtime=0))
PY
}
cpio "$T/rd-ok.cpio.gz" init 200000 fstab.pxa988 2000
cpio "$T/rd-grande.cpio.gz" init 1100000
cpio "$T/rd-sem-init.cpio.gz" fstab.pxa988 2000
head -c 4000 /dev/urandom > "$T/rd-nao-gzip"
RAMDISK_T=

roda() {  # roda <script> [EXTRA_BOOTARGS]; RAMDISK_T is passed as RAMDISK
    rm -f "$E"/boot.img "$E"/*.zip "$E"/SHA256SUMS "$E"/appended.dt* "$E"/ramdisk.cpio.gz
    BOOT171=$T/boot171.img ZIP171=$T/z171.zip MKBOOTIMG=$MK DTC=$DTC EXTRA_BOOTARGS=${2:-} \
        RAMDISK=$RAMDISK_T bash "$1" "$E" > "$T/saida" 2>&1
}

confere() {  # confere <bootargs esperados> [<ramdisk dado>]: prints the failures, exit 0 when all pass
    [ -f "$E/boot.img" ] || { echo "sem boot.img"; return 1; }
    "$DTC" -q -I dtb -O dts "$E/appended.dtb" 2>/dev/null | sed -n 's/.*bootargs = "\(.*\)";/\1/p' > "$T/bootargs"
    python3 -I - "$E" "$T/boot171.img" "$1" "$T/bootargs" "${2:-}" <<'PY'
import gzip, struct, sys, zipfile
e, ref, want, got_file, given = sys.argv[1:]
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
if given:
    g = open(given, 'rb').read()
    if rs != 0x100000:
        falhas.append(f'ramdisk de {rs} bytes no boot.img, esperado 1 MiB (a janela do initrd= do Sbl)')
    if not rd.startswith(g) or rd[len(g):].strip(b'\0'):
        falhas.append('ramdisk do boot.img nao e o RAMDISK dado seguido de zeros')
else:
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

# Mutantes
sed 's|cat "$E/zImage" "$E/appended.dtb" > "$E/zImage-dtb"|cp "$E/zImage" "$E/zImage-dtb"|' "$K/lt02/bootimg.sh" > "$T/m1.sh"
roda "$T/m1.sh"; confere "$BASE" > /dev/null && falha "mutante sem DTB anexado passou" || ok "mutante sem DTB anexado pego"
sed "s|'--pagesize', str(page)|'--pagesize', '4096'|" "$K/lt02/bootimg.sh" > "$T/m2.sh"
roda "$T/m2.sh"; confere "$BASE" > /dev/null && falha "mutante com pagina de 4096 passou" || ok "mutante com pagina de 4096 pego"
sed 's|if \[ -n "$EXTRA_BOOTARGS" \]; then|if false; then|' "$K/lt02/bootimg.sh" > "$T/m3.sh"
roda "$T/m3.sh" nohlt; confere "$BASE nohlt" > /dev/null && falha "mutante que ignora EXTRA_BOOTARGS passou" \
    || ok "mutante que ignora EXTRA_BOOTARGS pego"

# RAMDISK
RAMDISK_T=$T/rd-ok.cpio.gz
if roda "$K/lt02/bootimg.sh" && out=$(confere "$BASE" "$RAMDISK_T"); then
    ok "RAMDISK vai no boot.img com zeros ate 1 MiB, o resto igual"
else
    falha "RAMDISK: $(cat "$T/saida") ${out:-}"
fi
grep -q ' ramdisk.cpio.gz$' "$E/SHA256SUMS" 2>/dev/null && ok "SHA256SUMS com o ramdisk.cpio.gz" || falha "SHA256SUMS sem o ramdisk"
recusa() {  # recusa <script> <ramdisk> <trecho da mensagem>: 0 when the script refuses it with that message
    RAMDISK_T=$2; roda "$1" && return 1
    [ ! -f "$E/boot.img" ] && grep -q "$3" "$T/saida"
}
recusa "$K/lt02/bootimg.sh" "$T/rd-grande.cpio.gz" 'the Sbl gives the kernel 1048576' \
    && ok "RAMDISK acima de 1 MiB recusado" || falha "RAMDISK acima de 1 MiB: $(cat "$T/saida")"
recusa "$K/lt02/bootimg.sh" "$T/rd-nao-gzip" 'not gzip' \
    && ok "RAMDISK que nao e gzip recusado" || falha "RAMDISK nao gzip: $(cat "$T/saida")"
recusa "$K/lt02/bootimg.sh" "$T/rd-sem-init.cpio.gz" 'no /init' \
    && ok "RAMDISK sem /init recusado" || falha "RAMDISK sem /init: $(cat "$T/saida")"
recusa "$K/lt02/bootimg.sh" "$T/nao-existe.cpio.gz" 'missing:' \
    && ok "RAMDISK ausente para com 'missing'" || falha "RAMDISK ausente: $(cat "$T/saida")"
sed '/if len(data) > window:/,+2d' "$K/lt02/bootimg.sh" > "$T/m4.sh"
recusa "$T/m4.sh" "$T/rd-grande.cpio.gz" 'the Sbl gives the kernel' \
    && falha "mutante sem o limite de 1 MiB passou" || ok "mutante sem o limite de 1 MiB pego"
sed "s|data + b'\\\\0' \* (window - len(data))|data|" "$K/lt02/bootimg.sh" > "$T/m5.sh"
cmp -s "$T/m5.sh" "$K/lt02/bootimg.sh" && falha "mutante sem enchimento nao mudou o script"
RAMDISK_T=$T/rd-ok.cpio.gz; roda "$T/m5.sh"; confere "$BASE" "$RAMDISK_T" > /dev/null \
    && falha "mutante sem enchimento ate 1 MiB passou" || ok "mutante sem enchimento ate 1 MiB pego"
RAMDISK_T=

roda "$K/lt02/bootimg.sh"; rm -f "$E/zImage"
BOOT171=$T/boot171.img ZIP171=$T/z171.zip MKBOOTIMG=$MK DTC=$DTC bash "$K/lt02/bootimg.sh" "$E" > "$T/saida" 2>&1 \
    && falha "sem zImage passou" || { grep -q 'missing:' "$T/saida" && ok "sem zImage para com 'missing'" || falha "sem zImage: $(cat "$T/saida")"; }

[ $falhas = 0 ] && echo PASSOU || { echo "FALHOU ($falhas)"; exit 1; }

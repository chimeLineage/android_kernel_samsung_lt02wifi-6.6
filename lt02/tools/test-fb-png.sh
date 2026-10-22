#!/bin/bash
# Gate test of lt02/tools/fb-png.py, offline: a synthetic 1024x600 a8b8g8r8
# dump with a red top-left pixel and a blue bottom-right one comes out with
# those colours in those places (bytes R, G, B, A; alpha dropped), turned
# clockwise by --rotate 90 (the red pixel goes to the top-right corner of a
# 600x1024 image); --bgra reads the bootloader's order, the same dump with red
# and blue the other way, with --rotate too; a dump of the wrong size, a
# rotation that is not a quarter turn and extra arguments are refused.
# usage: lt02/tools/test-fb-png.sh
set -u
K=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
falhas=0
ok()    { echo "ok    $1"; }
falha() { echo "FALHA $1"; falhas=$((falhas + 1)); }
FB="python3 -I $K/lt02/tools/fb-png.py"

python3 -I - "$T/fb.raw" <<'PY'
import sys
w, h = 1024, 600
d = bytearray(w * h * 4)
d[0:4] = bytes((255, 0, 0, 7))                       # (0, 0) red, alpha 7
o = ((h - 1) * w + (w - 1)) * 4
d[o:o + 4] = bytes((0, 0, 255, 0))                   # (1023, 599) blue, alpha 0
open(sys.argv[1], 'wb').write(d)
PY

px() { python3 -I -c "from PIL import Image; i=Image.open('$1'); print(i.size, i.mode, i.getpixel(($2, $3)))"; }

saida=$($FB "$T/fb.raw" "$T/a.png" 2>&1)
case $saida in *"1024x600, 100.0% black"*) ok "prints size and black share" ;; *) falha "summary line: $saida" ;; esac
[ "$(px "$T/a.png" 0 0)" = "(1024, 600) RGB (255, 0, 0)" ] && ok "red stays at top-left, alpha dropped" || falha "top-left: $(px "$T/a.png" 0 0)"
[ "$(px "$T/a.png" 1023 599)" = "(1024, 600) RGB (0, 0, 255)" ] && ok "blue at bottom-right" || falha "bottom-right: $(px "$T/a.png" 1023 599)"

$FB "$T/fb.raw" "$T/r.png" --rotate 90 > /dev/null 2>&1
[ "$(px "$T/r.png" 599 0)" = "(600, 1024) RGB (255, 0, 0)" ] && ok "--rotate 90 is clockwise" || falha "rotate 90: $(px "$T/r.png" 599 0)"
[ "$(px "$T/r.png" 0 1023)" = "(600, 1024) RGB (0, 0, 255)" ] && ok "--rotate 90 moves the blue corner too" || falha "rotate 90 blue: $(px "$T/r.png" 0 1023)"

$FB "$T/fb.raw" "$T/b.png" --bgra > /dev/null 2>&1
[ "$(px "$T/b.png" 0 0)" = "(1024, 600) RGB (0, 0, 255)" ] && ok "--bgra: R, G, B, A bytes read as B, G, R, A" || falha "bgra top-left: $(px "$T/b.png" 0 0)"
$FB "$T/fb.raw" "$T/br.png" --bgra --rotate 90 > /dev/null 2>&1
[ "$(px "$T/br.png" 0 1023)" = "(600, 1024) RGB (255, 0, 0)" ] && ok "--bgra with --rotate 90" || falha "bgra rotate: $(px "$T/br.png" 0 1023)"

head -c 4096 "$T/fb.raw" > "$T/curto.raw"
$FB "$T/curto.raw" "$T/x.png" > "$T/err" 2>&1 && falha "short dump accepted" || grep -q "4096 bytes" "$T/err" && ok "short dump refused" || falha "short dump message: $(cat "$T/err")"
$FB "$T/fb.raw" "$T/x.png" --rotate 45 > "$T/err" 2>&1 && falha "rotate 45 accepted" || grep -q "not 45" "$T/err" && ok "rotate 45 refused" || falha "rotate 45 message: $(cat "$T/err")"
$FB "$T/fb.raw" "$T/x.png" --rotate > /dev/null 2>&1 && falha "--rotate without a value accepted" || ok "--rotate without a value refused"
$FB "$T/fb.raw" "$T/x.png" extra > /dev/null 2>&1 && falha "extra argument accepted" || ok "extra argument refused"

[ $falhas = 0 ] && echo "test-fb-png: all passed" || { echo "test-fb-png: $falhas failed"; exit 1; }

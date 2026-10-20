#!/bin/bash
# Host test of lt02/tools/fbinfo.c and fbformat.h:
# 1. the format table equals SIMPLEFB_FORMATS of this 6.6 tree;
# 2. fbformat_name() maps the layouts the SM-T210 can report (Android RGBA,
#    BGRA, RGB565, no alpha) and returns none for an unknown one;
# 3. fbinfo.c builds for ARM, whose _Static_asserts pin the ioctl structs
#    to the kernel sizes (68 and 160 bytes), with no undefined symbols.
set -u
K=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d "$K/lt02/.test.XXXXXX") || exit 1
trap 'rm -rf "$T"' EXIT
CLANG_DIR=${CLANG_DIR:-$HOME/BuildDir/lineage-24/prebuilts/clang/host/linux-x86/clang-r547379/bin}
falhas=0
ok() { echo "ok   $1"; }
fail() { echo "FAIL $1"; falhas=$((falhas + 1)); }

python3 - "$K/include/linux/platform_data/simplefb.h" "$K/lt02/tools/fbformat.h" > "$T/parity" 2>&1 <<'EOF'
import re, sys
row = re.compile(r'\{\s*"(\w+)",\s*(\d+),\s*\{(\d+),\s*(\d+)\},\s*\{(\d+),\s*(\d+)\},'
                 r'\s*\{(\d+),\s*(\d+)\},\s*\{(\d+),\s*(\d+)\}')
kernel = [m.groups() for m in row.finditer(open(sys.argv[1]).read())]
ours = [m.groups() for m in row.finditer(open(sys.argv[2]).read())]
if not kernel:
    sys.exit('no SIMPLEFB_FORMATS rows found')
if kernel != ours:
    print('kernel:', kernel)
    print('ours:  ', ours)
    sys.exit(1)
print(len(ours), 'formats')
EOF
if [ $? = 0 ]; then ok "format table equals SIMPLEFB_FORMATS ($(cat "$T/parity"))"; else fail "format table"; cat "$T/parity"; fi

cat > "$T/t.c" <<'EOF'
#include <stdio.h>
#include <string.h>
#include "fbformat.h"
static int bad;
static void want(const char *exp, unsigned int bpp, unsigned int ro, unsigned int rl,
                 unsigned int go, unsigned int gl, unsigned int bo, unsigned int bl,
                 unsigned int to, unsigned int tl)
{
    struct fbformat_bits r = {ro, rl}, g = {go, gl}, b = {bo, bl}, t = {to, tl};
    const char *got = fbformat_name(bpp, r, g, b, t);
    if ((exp == 0) != (got == 0) || (exp && strcmp(exp, got))) {
        printf("bpp %u r %u/%u g %u/%u b %u/%u t %u/%u: want %s, got %s\n",
               bpp, ro, rl, go, gl, bo, bl, to, tl, exp ? exp : "none", got ? got : "none");
        bad = 1;
    }
}
int main(void)
{
    want("a8b8g8r8", 32, 0, 8, 8, 8, 16, 8, 24, 8);   /* Android RGBA_8888 */
    want("x8b8g8r8", 32, 0, 8, 8, 8, 16, 8, 0, 0);    /* RGBX */
    want("x8b8g8r8", 32, 0, 8, 8, 8, 16, 8, 24, 0);   /* absent alpha, any offset */
    want("a8r8g8b8", 32, 16, 8, 8, 8, 0, 8, 24, 8);   /* BGRA */
    want("r5g6b5", 16, 11, 5, 5, 6, 0, 5, 0, 0);
    want(0, 32, 8, 8, 16, 8, 24, 8, 0, 8);            /* no such layout */
    want(0, 24, 0, 8, 8, 8, 16, 8, 0, 0);             /* BGR888 is not listed */
    return bad;
}
EOF
if cc -std=c11 -Wall -Wextra -Werror -I"$K/lt02/tools" -o "$T/t" "$T/t.c" 2> "$T/cc" && "$T/t" > "$T/out"; then
    ok "fbformat_name maps the expected layouts"
else
    fail "fbformat_name"; cat "$T/cc" "$T/out" 2>/dev/null
fi

if [ -x "$CLANG_DIR/clang" ]; then
    if "$CLANG_DIR/clang" --target=armv7a-linux-gnueabihf -marm -O2 -ffreestanding \
        -fno-stack-protector -fno-pic -nostdlib -static -fuse-ld=lld -Wl,-e,_start \
        -Wall -Wextra -Werror -o "$T/fbinfo" "$K/lt02/tools/fbinfo.c" 2> "$T/arm" \
        && ! "$CLANG_DIR/llvm-nm" "$T/fbinfo" | grep -q ' U '; then
        ok "fbinfo builds for ARM, struct sizes asserted, nothing undefined"
    else
        fail "fbinfo ARM build"; cat "$T/arm"
    fi
else
    fail "clang not found at $CLANG_DIR"
fi
[ $falhas = 0 ] && echo "fbinfo: PASSED" || { echo "fbinfo: $falhas failure(s)"; exit 1; }

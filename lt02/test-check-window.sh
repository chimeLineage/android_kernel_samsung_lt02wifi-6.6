#!/bin/bash
# Host test of lt02/check-window.py: without ARM_ZIMAGE_RELOC_MIN, a kernel whose zImage copy reaches
# 0x01100000 fails and a smaller one passes; with it, the pmos layout (kernel under the window, copy past
# it) passes, and a copy inside the window, a kernel inside it, a copy into the reserved memory and a
# config without CONFIG_CMDLINE_INITRD_SIZE each fail. A mutant that skips the kernel's own bound under
# ARM_ZIMAGE_RELOC_MIN is caught.
set -u
K=$(cd "$(dirname "$0")/.." && pwd)
T=$(mktemp -d "$K/lt02/.test.XXXXXX") || exit 1
trap 'rm -rf "$T"' EXIT
falhas=0
expect() { # expect <rc> <name> <_end> <zImage bytes> <config text> [script]
    printf 'c0008000 T _text\n%s B _end\n' "$3" > "$T/System.map"
    printf '%s\n' "$5" > "$T/config"
    head -c "$4" /dev/zero > "$T/zImage"
    head -c 30000 /dev/zero > "$T/dtb"
    python3 "${6:-$K/lt02/check-window.py}" "$T/System.map" "$T/config" "$T/zImage" "$T/dtb" > "$T/out" 2>&1
    rc=$?
    if [ "$rc" = "$1" ]; then echo "ok   $2"; else echo "FAIL $2 (rc $rc, want $1)"; cat "$T/out"; falhas=$((falhas + 1)); fi
}
I='CONFIG_CMDLINE_INITRD_SIZE="16M"'
R='CONFIG_ARM_ZIMAGE_RELOC_MIN=0x02100000'
# P1 of 31/10: _end 0x006bc8f8, 2.1 MB zImage
expect 0 "small kernel, copy under the window" c06bc8f8 2100000 "$I"
# pmos of 31/10: _end 0x01071fd0, 5.4 MB zImage
expect 1 "pmos kernel, copy into the window" c1071fd0 5435904 "$I"
expect 0 "pmos kernel, copy past the window" c1071fd0 5435904 "$I"$'\n'"$R"
expect 1 "copy inside the window" c1071fd0 5435904 "$I"$'\n''CONFIG_ARM_ZIMAGE_RELOC_MIN=0x02000000'
expect 1 "kernel inside the window" c1100000 5435904 "$I"$'\n'"$R"
expect 1 "copy into the reserved memory" c1071fd0 5435904 "$I"$'\n''CONFIG_ARM_ZIMAGE_RELOC_MIN=0x05a00000'
expect 2 "no CMDLINE_INITRD_SIZE" c06bc8f8 2100000 "$R" 2>/dev/null
grep -q 'CMDLINE_INITRD_SIZE' "$T/out" || { echo "FAIL no CMDLINE_INITRD_SIZE: error does not name it"; falhas=$((falhas + 1)); }
expect 1 "16M window ends past a 0x02000000 copy" c1071fd0 5435904 'CONFIG_CMDLINE_INITRD_SIZE="0x1000000"'$'\n''CONFIG_ARM_ZIMAGE_RELOC_MIN=0x02000000'
# Mutant: the kernel's own bound dropped under ARM_ZIMAGE_RELOC_MIN; the "kernel inside the window"
# case has to tell it apart (it passes the mutant)
sed 's/    if end >= WINDOW:/    if False:/' "$K/lt02/check-window.py" > "$T/m1.py"
grep -q 'if False:' "$T/m1.py" || { echo "FAIL mutant not applied"; falhas=$((falhas + 1)); }
expect 0 "mutant without the kernel bound passes the case that catches it" c1100000 5435904 "$I"$'\n'"$R" "$T/m1.py"
[ $falhas = 0 ] && echo "check-window: PASSED" || { echo "check-window: $falhas failure(s)"; exit 1; }

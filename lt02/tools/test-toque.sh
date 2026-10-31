#!/bin/bash
# Gate test of lt02/tools/toque-injeta.py and toque-grava.py on a plain file in
# place of /dev/input/eventN: the injected touch is the multitouch down batch
# (slot, tracking id, x, y, major, BTN_TOUCH, ABS_X, ABS_Y, SYN) and the up
# batch, 16 bytes per event; the command held runs between them and its
# failure is exit 1 with the touch still lifted; a missing device is exit 1;
# the recorder reads the injected file back event by event.
# usage: lt02/tools/test-toque.sh
set -u
K=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
falhas=0
confere() {  # confere <name> <got> <expected>
    if [ "$2" = "$3" ]; then echo "ok    $1"
    else echo "FALHA $1: got [$2], expected [$3]"; falhas=$((falhas + 1)); fi
}

: > "$T/dev"
out=$(python3 -I "$K/lt02/tools/toque-injeta.py" "$T/dev" 456 385 0 sh -c "stat -c %s $T/dev > $T/meio"); rc=$?
confere "touch reported" "$out rc=$rc" "touch 456,385 held 0 s rc=0"
confere "down batch before the command" "$(cat "$T/meio")" "144"
confere "down and up batches" "$(stat -c %s "$T/dev")" "208"

python3 -I "$K/lt02/tools/toque-grava.py" "$T/dev" "$T/log" 5
confere "recorder start line" "$(head -1 "$T/log" | cut -d' ' -f1)" "start"
confere "recorded events" "$(tail -n +2 "$T/log" | cut -d' ' -f2- | tr '\n' ';')" \
    "3 47 0;3 57 4242;3 53 456;3 54 385;3 48 20;1 330 1;3 0 456;3 1 385;0 0 0;3 47 0;3 57 -1;1 330 0;0 0 0;"

: > "$T/dev2"
python3 -I "$K/lt02/tools/toque-injeta.py" "$T/dev2" 1 2 0 false > /dev/null 2> "$T/err"; rc=$?
confere "failing command is exit 1" "$rc $(cat "$T/err")" "1 command exited 1"
confere "touch lifted after a failing command" "$(stat -c %s "$T/dev2")" "208"

python3 -I "$K/lt02/tools/toque-injeta.py" "$T/nao-existe" 1 2 0 > /dev/null 2> "$T/err"; rc=$?
confere "missing device is exit 1" "$rc $(cat "$T/err")" "1 $T/nao-existe: No such file or directory"

[ $falhas = 0 ] && echo PASSED || { echo "FAILED: $falhas"; exit 1; }

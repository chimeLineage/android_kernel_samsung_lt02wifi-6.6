#!/bin/bash
# Gate test of lt02/tools/wifi_scan_sinal.py on made-up logs: the EXT_SCAN hex dumps are packed here as the
# firmware sends them (event header, BSS_SCAN_RSP with the DS IE, BSS_SCAN_INFO with rssi and the receive
# channel) and split over 16-byte dump lines. Checks: the last own-channel reading shown is ok; a reading
# from another channel shown is WRONG and exits 1; a BSS heard only on other channels is counted apart;
# logs with no scan in common exit 2. Offline, under a second.
set -u
K=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
falhas=0
confere() { if [ "$2" = "$3" ]; then echo "ok    $1"; else echo "FALHA $1: '$2', expected '$3'"; falhas=$((falhas + 1)); fi; }
python3 -I - "$T" <<'PY'
import struct, sys
d = sys.argv[1]
def bss(bssid, ds, rx, rssi):
    mac = bytes(int(x, 16) for x in bssid.split(':'))
    body = mac + bytes(12) + bytes([0, 4]) + b'Rede' + bytes([3, 1, ds])
    info = struct.pack('<hhBBBBQ', rssi, -95, 0, 0, rx, 0, 0)
    return struct.pack('<HH', 0x0156, len(body)) + body + struct.pack('<HH', 0x0157, len(info)) + info
def report(sets):
    tlvs = b''.join(bss(*s) for s in sets)
    return struct.pack('<HBBB3sHB', 0x58, 0, 0, 0, bytes(3), len(tlvs), len(sets)) + tlvs
def dump(b, ts):
    return ''.join(f'[{ts:12.6f}] EXT_SCAN buffer:{o:08x}: ' + ' '.join('%02x' % x for x in b[o:o + 16]) + '\n'
                   for o in range(0, len(b), 16))
A, B = 'bc:7f:7b:2b:66:ac', '80:cc:12:6e:aa:88'
log = '[  10.000000] wifi-scan-sinal: scan 1\n'
log += dump(report([(A, 6, 5, -47), (A, 6, 6, -46)]), 10.1)
log += dump(report([(A, 6, 7, -48), (A, 6, 6, -44), (A, 6, 11, -78), (B, 6, 7, -83)]), 10.2)
log += '[  20.000000] wifi-scan-sinal: scan 2\n'
log += dump(report([(A, 6, 6, -45), (A, 6, 13, -81)]), 20.1)
open(f'{d}/dmesg.txt', 'w').write(log)
iw = ('== scan 1\nBSS bc:7f:7b:2b:66:ac(on wlan0) -- associated\n\tsignal: -44.00 dBm\n'
      'BSS 80:cc:12:6e:aa:88(on wlan0)\n\tsignal: -83.00 dBm\n'
      '== scan 2\nBSS bc:7f:7b:2b:66:ac(on wlan0)\n\tsignal: -81.00 dBm\n')
open(f'{d}/iw.txt', 'w').write(iw)
open(f'{d}/iw-ok.txt', 'w').write(iw.replace('-81.00', '-45.00'))
open(f'{d}/iw-outro.txt', 'w').write('== scan 9\nBSS bc:7f:7b:2b:66:ac(on wlan0)\n\tsignal: -46.00 dBm\n')
PY
P="python3 -I $K/lt02/tools/wifi_scan_sinal.py"
saida=$($P "$T/dmesg.txt" "$T/iw-ok.txt"); rc=$?
confere "own-channel readings shown: exit 0" "$rc" 0
confere "scan 1: the last of two own-channel readings (-44), the ch5/7/11 ones listed apart" \
    "$(echo "$saida" | grep '^scan 1 bc:')" "scan 1 bc:7f:7b:2b:66:ac own_channel=-44 iw=-44 ok other=ch5:-47 ch7:-48 ch11:-78"
confere "BSS heard only on channel 7 is counted apart" "$(echo "$saida" | tail -1)" "ok=2 wrong=0 no_own_reading=1"
saida=$($P "$T/dmesg.txt" "$T/iw.txt"); rc=$?
confere "channel 13 reading shown: exit 1" "$rc" 1
confere "scan 2 marked WRONG" "$(echo "$saida" | grep '^scan 2')" \
    "scan 2 bc:7f:7b:2b:66:ac own_channel=-45 iw=-81 WRONG other=ch13:-81"
$P "$T/dmesg.txt" "$T/iw-outro.txt" > /dev/null 2>&1; confere "no scan in common: exit 2" "$?" 2
$P "$T/dmesg.txt" > /dev/null 2>&1; confere "one argument: exit 2" "$?" 2
[ "$falhas" = 0 ] && echo "test-wifi-scan-sinal: ok" || { echo "test-wifi-scan-sinal: $falhas failures"; exit 1; }

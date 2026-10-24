#!/usr/bin/env python3
"""Checks that the scan signal cfg80211 keeps for each BSS came in on the BSS's own channel.

lt02/tools/wifi-scan-sinal.sh writes, for each scan, a kernel log line "wifi-scan-sinal: scan N" and then
the firmware's extended scan reports (mwifiex debug_mask CMD_D: "EXT_SCAN buffer:" hex dumps), and saves
`iw dev wlan0 scan` of that scan under a line "== scan N". In each report a BSS_SCAN_RSP TLV (0x0156,
bssid and beacon with its DS IE) is followed by a BSS_SCAN_INFO TLV (0x0157: rssi, the channel the
firmware was on when the frame came in). The SD8787 hears a 2.4 GHz beacon up to seven channels away, 30 dB
weaker; the signal iw shows has to be the last reading taken on the BSS's own channel in that scan.

usage: wifi_scan_sinal.py <dmesg.txt> <iw.txt>
Prints one line per scan and BSS (own-channel reading, reading iw shows, the readings from other channels)
and a last line "ok=N wrong=N no_own_reading=N". Exit 1 when one is wrong, 2 on a usage error or when no
scan pairs up.
"""
import re
import struct
import sys

MARK = re.compile(r'wifi-scan-sinal: scan (\d+)')
DUMP = re.compile(r'EXT_SCAN buffer:([0-9a-f]{8}): ((?:[0-9a-f]{2} ?)+)')


def reports(lines):
    """Firmware readings per scan: {scan: [(bssid, ds, rx_channel, rssi)]}, in arrival order."""
    out, scan, buf = {}, None, None
    bufs = []
    for line in lines:
        m = MARK.search(line)
        if m:
            scan = int(m.group(1))
            out.setdefault(scan, [])
            continue
        m = DUMP.search(line)
        if not m or scan is None:
            continue
        off = int(m.group(1), 16)
        data = bytes.fromhex(m.group(2).replace(' ', ''))
        if off == 0:
            buf = bytearray()
            bufs.append((scan, buf))
        if buf is not None:
            buf += data
    for scan, b in bufs:
        out[scan].extend(parse_report(bytes(b)))
    return out


def parse_report(b):
    """One EXT_SCAN event: header (event id, bss index and type, more_event, 3 reserved, buf_size,
    num_of_set), then the TLVs."""
    if len(b) < 11:
        return []
    size = struct.unpack_from('<H', b, 8)[0]
    end = min(11 + size, len(b))
    p, last, got = 11, None, []
    while p + 4 <= end:
        t, n = struct.unpack_from('<HH', b, p)
        body = b[p + 4:p + 4 + n]
        if t == 0x0156 and len(body) >= 18:
            bssid = ':'.join('%02x' % x for x in body[:6])
            ies, q, ds = body[18:], 0, None
            while q + 2 <= len(ies):
                if ies[q] == 3 and ies[q + 1] >= 1 and q + 2 < len(ies):
                    ds = ies[q + 2]
                q += 2 + ies[q + 1]
            last = (bssid, ds)
        elif t == 0x0157 and last and len(body) >= 7:
            rssi, _anpi, _cca, _radio, rx = struct.unpack_from('<hhBBB', body, 0)
            got.append((last[0], last[1], rx, rssi))
            last = None
        p += 4 + n
    return got


def iw_signals(lines):
    """{scan: {bssid: dBm}} from `iw dev wlan0 scan` outputs, each after a line "== scan N"."""
    out, scan, bssid = {}, None, None
    for line in lines:
        m = re.match(r'== scan (\d+)', line)
        if m:
            scan = int(m.group(1))
            out[scan] = {}
            continue
        m = re.match(r'BSS ([0-9a-f:]{17})', line)
        if m:
            bssid = m.group(1)
            continue
        m = re.match(r'\s+signal: (-?\d+)\.\d+ dBm', line)
        if m and scan is not None and bssid:
            out[scan][bssid] = int(m.group(1))
    return out


def main():
    if len(sys.argv) != 3:
        print(__doc__.strip().split('\n\n')[2], file=sys.stderr)
        return 2
    with open(sys.argv[1], errors='replace') as f:
        fw = reports(f)
    with open(sys.argv[2], errors='replace') as f:
        iw = iw_signals(f)
    scans = sorted(set(fw) & set(iw))
    if not scans:
        print('no scan has both firmware reports and iw output', file=sys.stderr)
        return 2
    ok = wrong = none = 0
    for s in scans:
        for bssid, shown in sorted(iw[s].items()):
            seen = [r for r in fw[s] if r[0] == bssid]
            own = [r[3] for r in seen if r[1] is not None and r[2] == r[1]]
            other = ' '.join(f'ch{r[2]}:{r[3]}' for r in seen if r[2] != r[1])
            if not own:
                none += 1
                continue
            good = shown == own[-1]
            ok += good
            wrong += not good
            print(f'scan {s} {bssid} own_channel={own[-1]} iw={shown} {"ok" if good else "WRONG"}'
                  f'{" other=" + other if other else ""}')
    print(f'ok={ok} wrong={wrong} no_own_reading={none}')
    return 1 if wrong else 0


if __name__ == '__main__':
    sys.exit(main())

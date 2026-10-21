#!/usr/bin/env python3
"""Android kernel requirements against this kernel tree, as a markdown table.

usage: android-reqs.py <kernel tree> <.config> <requirement file>...

A requirement file is a config fragment ("CONFIG_X=y", "# CONFIG_X is not set")
or an android-base-conditional.xml, of which only the groups whose conditions
hold for ARM with OF are read. Every symbol gets one row: what Android asks,
where the tree defines it (Kconfig file:line), its value in the .config, and a
verdict. A symbol the tree does not define must be in MOVED below, with what
replaces it; an unknown one fails the run, so a new kernel or a new Android list
cannot slip a requirement through unexamined.
"""
import re
import subprocess
import sys
import xml.etree.ElementTree as ET

# Symbols the 6.6 no longer defines: (verdict, what replaces them, source)
MOVED = {
    'ANDROID': ('removed', 'nothing: the binder options depend on nothing',
                'drivers/android/Kconfig:2 (menu "Android", no config ANDROID)'),
    'BACKLIGHT_LCD_SUPPORT': ('removed', 'BACKLIGHT_CLASS_DEVICE with no menu above it',
                              'drivers/video/backlight/Kconfig:136'),
    'EXT4_ENCRYPTION': ('renamed', 'FS_ENCRYPTION (fscrypt, shared by ext4 and f2fs)', 'fs/crypto/Kconfig:2'),
    'F2FS_FS_ENCRYPTION': ('renamed', 'FS_ENCRYPTION', 'fs/crypto/Kconfig:2'),
    'ION': ('removed', 'DMA-BUF heaps (DMABUF_HEAPS, DMABUF_HEAPS_SYSTEM): the 17.1 gralloc and codecs that '
                       'allocate from /dev/ion need them instead',
            'drivers/dma-buf/Kconfig:68, drivers/dma-buf/heaps/Kconfig:11'),
    'REFCOUNT_FULL': ('removed', 'refcount_t always saturates and warns (the full checks are the only ones)',
                      'lib/refcount.c:13'),
    'SCHED_TUNE': ('removed', 'UCLAMP_TASK (the 17.1 cgroups.json still names a schedtune controller)',
                   'init/Kconfig:812'),
    'SDCARD_FS': ('removed', 'nothing in the ACK 6.6: the 17.1 sdcard daemon has no FUSE path left, so '
                             'emulated storage needs sdcardfs ported or a newer userspace',
                  'fs/ (no sdcardfs), lineage-17.1 system/core/sdcard/sdcard.cpp:86'),
    'TABLET_USB_GTCO': ('removed', 'the gtco driver is gone; HID ignores those tablets',
                        'drivers/hid/hid-quirks.c:752 (hid_ignore_list)'),
    'ARM_CRYPTO': ('removed', 'the arm crypto options are in a plain menu',
                   'arch/arm/crypto/Kconfig:3'),
    'DEVKMEM': ('removed', '/dev/kmem is gone (Android asks for n: met)',
                'drivers/char/Kconfig:310 (DEVMEM only)'),
    'EMBEDDED': ('renamed', 'EXPERT', 'init/Kconfig:1500'),
    'INET6_XFRM_MODE_TRANSPORT': ('removed', 'built into XFRM', 'net/xfrm/xfrm_input.c:407'),
    'INET6_XFRM_MODE_TUNNEL': ('removed', 'built into XFRM', 'net/xfrm/xfrm_input.c:349'),
    'INET_XFRM_MODE_TRANSPORT': ('removed', 'built into XFRM', 'net/xfrm/xfrm_input.c:389'),
    'INET_XFRM_MODE_TUNNEL': ('removed', 'built into XFRM', 'net/xfrm/xfrm_input.c:349'),
    'MEMCG_SWAP': ('removed', 'MEMCG with SWAP account swap', 'init/Kconfig:958, mm/Kconfig:15'),
    'SECURITY_PERF_EVENTS_RESTRICT': ('removed', 'perf_event_paranoid (default 2) and perfmon_capable()',
                                      'kernel/events/core.c:437, :13442'),
    'USB_CONFIGFS_F_ACC': ('renamed', 'ANDROID_USB_CONFIGFS_F_ACC', 'drivers/usb/gadget/Kconfig:532'),
    'USB_CONFIGFS_F_AUDIO_SRC': ('removed', 'no f_audio_source in the ACK 6.6 (USB_CONFIGFS_F_UAC2 is the upstream audio function)',
                                 'drivers/usb/gadget/Kconfig:426'),
    'USB_CONFIGFS_UEVENT': ('renamed', 'ANDROID_USB_CONFIGFS_UEVENT', 'drivers/usb/gadget/Kconfig:243'),
}


def fragment(path):
    for n, line in enumerate(open(path), 1):
        m = re.match(r'^(CONFIG_\w+)=(.*)$', line) or re.match(r'^# (CONFIG_\w+) is not set', line)
        if m:
            yield m.group(1)[7:], (m.group(2) if m.lastindex == 2 else 'n'), f'{path.split("/")[-1]}:{n}'


def conditional(path):
    """ARM groups of the conditional xml: conditions on CONFIG_ARM=y, CONFIG_ACPI=n,
    CONFIG_USB_RTL8152=n (the last two hold or are made to hold here)."""
    text = open(path).read()
    root = ET.fromstring('<r>' + re.sub(r'<kernel[^>]*/>', '', text) + '</r>')
    holds = {('CONFIG_ARM', 'y'), ('CONFIG_ACPI', 'n')}
    for g in root.iter('group'):
        conds = {(c.findtext('key'), c.findtext('value')) for c in g.find('conditions').iter('config')}
        if not conds <= holds:
            continue
        for c in g.findall('config'):
            line = text[:text.index(f'<key>{c.findtext("key")}</key>')].count('\n') + 1
            yield c.findtext('key')[7:], c.findtext('value'), f'{path.split("/")[-1]}:{line}'


def main():
    tree, config, reqs = sys.argv[1], sys.argv[2], sys.argv[3:]
    files = subprocess.run(['git', '-C', tree, 'ls-files'], capture_output=True, text=True,
                           check=True).stdout.split()
    where = {}
    for f in files:
        if not re.search(r'(^|/)Kconfig[^/]*$', f):
            continue
        for n, line in enumerate(open(f'{tree}/{f}', errors='replace'), 1):
            m = re.match(r'^\s*(?:menu)?config\s+(\w+)\s*$', line)
            if m:
                where.setdefault(m.group(1), f'{f}:{n}')
    have = {}
    for line in open(config):
        m = re.match(r'^CONFIG_(\w+)=(.*)$', line)
        if m:
            have[m.group(1)] = m.group(2)
    rows, unknown, seen = [], [], set()
    for path in reqs:
        for sym, want, src in (conditional(path) if path.endswith('.xml') else fragment(path)):
            if sym in seen:
                continue
            seen.add(sym)
            got = have.get(sym, 'n')
            if sym in where:
                met = (got == 'n') if want == 'n' else (got == want)
                verdict = 'present' + ('' if met else ', not met in u1')
                rows.append((sym, want, src, where[sym], got, verdict))
            elif sym in MOVED:
                kind, repl, cite = MOVED[sym]
                rows.append((sym, want, src, cite, '-', f'{kind}: {repl}'))
            else:
                unknown.append(f'{sym} ({src})')
    if unknown:
        sys.exit('not in the tree and not in MOVED: ' + ', '.join(unknown))
    print('| symbol | Android 10 asks | asked in | 6.6 | u1 | verdict |')
    print('|---|---|---|---|---|---|')
    for r in rows:
        print('| `%s` | %s | %s | %s | %s | %s |' % r)
    print(f'\n{len(rows)} requirements: '
          f'{sum(r[5] == "present" for r in rows)} present and met in u1, '
          f'{sum(r[5].startswith("present,") for r in rows)} present and not met, '
          f'{sum(r[5].startswith("renamed") for r in rows)} renamed, '
          f'{sum(r[5].startswith("removed") for r in rows)} removed.')


if __name__ == '__main__':
    main()

#!/usr/bin/env python3
"""One held touch injected into an evdev touchscreen, to test a compositor's
touch mapping without a finger: write the events to /dev/input/eventN (root),
and the input core hands them to every reader, the compositor included.

    toque-injeta.py DEV X Y SECONDS [COMMAND...]

X and Y are in the device's own axes (what evtest shows for it); COMMAND runs
while the touch is held (a drmgrab of the screen, say), then the touch lifts.
Multitouch protocol B in slot 0, plus BTN_TOUCH and ABS_X/ABS_Y. The events
are the 16 byte input_event of 32-bit ARM (unsigned long sec and usec, u16
type and code, s32 value); the kernel passes a batch on only with two values
or more before its SYN_REPORT, which every write here has.

Exit 1 when DEV cannot be opened or COMMAND fails (the touch is lifted first).
"""
import os
import struct
import subprocess
import sys

EV_SYN, EV_KEY, EV_ABS = 0, 1, 3
ABS_X, ABS_Y, ABS_MT_SLOT, ABS_MT_TOUCH_MAJOR = 0, 1, 47, 48
ABS_MT_POSITION_X, ABS_MT_POSITION_Y, ABS_MT_TRACKING_ID = 53, 54, 57
BTN_TOUCH = 330
TRACKING_ID = 4242


def ev(typ, code, value):
    return struct.pack("IIHHi", 0, 0, typ, code, value)


def down(x, y):
    return (ev(EV_ABS, ABS_MT_SLOT, 0) + ev(EV_ABS, ABS_MT_TRACKING_ID, TRACKING_ID) +
            ev(EV_ABS, ABS_MT_POSITION_X, x) + ev(EV_ABS, ABS_MT_POSITION_Y, y) +
            ev(EV_ABS, ABS_MT_TOUCH_MAJOR, 20) + ev(EV_KEY, BTN_TOUCH, 1) +
            ev(EV_ABS, ABS_X, x) + ev(EV_ABS, ABS_Y, y) + ev(EV_SYN, 0, 0))


def up():
    return (ev(EV_ABS, ABS_MT_SLOT, 0) + ev(EV_ABS, ABS_MT_TRACKING_ID, -1) +
            ev(EV_KEY, BTN_TOUCH, 0) + ev(EV_SYN, 0, 0))


def main(argv):
    if len(argv) < 5:
        print(__doc__.strip().splitlines()[3].strip(), file=sys.stderr)
        return 2
    dev, x, y, hold = argv[1], int(argv[2]), int(argv[3]), float(argv[4])
    try:
        fd = os.open(dev, os.O_WRONLY)
    except OSError as e:
        print(f"{dev}: {e.strerror}", file=sys.stderr)
        return 1
    rc = 0
    try:
        os.write(fd, down(x, y))
        if hold > 0:
            import time
            time.sleep(hold)
        if argv[5:]:
            rc = subprocess.run(argv[5:]).returncode
            if rc:
                print(f"command exited {rc}", file=sys.stderr)
    finally:
        os.write(fd, up())
        os.close(fd)
    print(f"touch {x},{y} held {hold:g} s")
    return 1 if rc else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))

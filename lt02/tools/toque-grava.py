#!/usr/bin/env python3
"""Every event of an evdev node written as it comes, one line each, so a log
of a person's touches survives whatever stops the recording:

    toque-grava.py DEV OUT SECONDS

OUT gets "start <monotonic>", then "sec.usec type code value" per event,
flushed line by line. It stops after SECONDS or at the end of DEV when DEV is
a plain file (a capture to replay). Run it under systemd-run when it has to
outlive an ssh session: started from one in the background, it dies with it.
The event layout is 32-bit ARM's 16 bytes (see toque-injeta.py).
"""
import select
import struct
import sys
import time


def main(argv):
    if len(argv) != 4:
        print("usage: toque-grava.py DEV OUT SECONDS", file=sys.stderr)
        return 2
    dev, out, secs = argv[1], argv[2], float(argv[3])
    end = time.monotonic() + secs
    with open(dev, "rb", buffering=0) as f, open(out, "w", buffering=1) as o:
        o.write("start %.3f\n" % time.monotonic())
        while time.monotonic() < end:
            ready, _, _ = select.select([f], [], [], 0.5)
            if not ready:
                continue
            data = f.read(16)
            if len(data) < 16:
                break
            sec, usec, typ, code, value = struct.unpack("IIHHi", data)
            o.write("%d.%06d %d %d %d\n" % (sec, usec, typ, code, value))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))

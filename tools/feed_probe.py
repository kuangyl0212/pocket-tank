#!/usr/bin/env python3
"""Reproduce a feed on the board side through the serial director console.

Safe-posture open: DTR/RTS true before Open() (verified not to reset the
board). Captures a short pre-feed baseline, injects `feed 3`, then keeps
logging the post-feed window. Timestamps are local seconds from open.

Usage:
    python feed_probe.py [PORT] [PRE_S] [POST_S]
Defaults: COM10, 3 s baseline, 18 s post-feed.
"""
import sys
import time
import serial

def main():
    port = sys.argv[1] if len(sys.argv) > 1 else "COM10"
    pre = float(sys.argv[2]) if len(sys.argv) > 2 else 3.0
    post = float(sys.argv[3]) if len(sys.argv) > 3 else 18.0
    ser = serial.Serial()
    ser.port = port
    ser.baudrate = 115200
    ser.timeout = 0.2
    ser.dtr = True
    ser.rts = True
    ser.open()
    t0 = time.monotonic()
    buf = ""
    fed = False
    try:
        while True:
            now = time.monotonic() - t0
            if not fed and now >= pre:
                ser.write(b"feed 3\n")
                ser.flush()
                fed = True
                print(f"{now:8.2f}s >>> INJECT feed 3", flush=True)
            if fed and now >= pre + post:
                break
            chunk = ser.read(256)
            if not chunk:
                continue
            buf += chunk.decode("utf-8", "replace")
            while "\n" in buf:
                line, buf = buf.split("\n", 1)
                line = line.strip()
                if line:
                    print(f"{time.monotonic() - t0:8.2f}s {line}", flush=True)
    except KeyboardInterrupt:
        pass
    finally:
        ser.close()

if __name__ == "__main__":
    main()

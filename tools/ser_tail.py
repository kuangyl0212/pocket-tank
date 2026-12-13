#!/usr/bin/env python3
"""Serial tail for the PocketReef board (COM10), safe-posture open.

The board resets when DTR/RTS is asserted after Open(); the verified
non-reset posture is to set DtrEnable=true and RtsEnable=true BEFORE
Open() and read within 3 s. Reads are timestamped locally and echoed
to stdout (one line per board log line).

Usage:
    python ser_tail.py [PORT] [SECONDS]
Defaults: COM10, 30 s. Ctrl-C stops early.
"""
import sys
import time
import serial

def main():
    port = sys.argv[1] if len(sys.argv) > 1 else "COM10"
    secs = float(sys.argv[2]) if len(sys.argv) > 2 else 30.0
    ser = serial.Serial()
    ser.port = port
    ser.baudrate = 115200
    ser.timeout = 0.2
    # Verified non-reset posture: both lines on before Open().
    ser.dtr = True
    ser.rts = True
    ser.open()
    t0 = time.monotonic()
    buf = ""
    try:
        while time.monotonic() - t0 < secs:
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

#!/usr/bin/env python3
"""ppm2png.py in.ppm out.png — minimal P6 -> PNG (stdlib only, no Pillow)."""
import sys, zlib, struct

def main(src, dst):
    with open(src, "rb") as f:
        data = f.read()
    # header: P6\n<w> <h>\n255\n
    parts, idx = [], 0
    while len(parts) < 4:
        while data[idx:idx + 1].isspace():
            idx += 1
        if data[idx:idx + 1] == b'#':
            idx = data.index(b'\n', idx) + 1
            continue
        start = idx
        while not data[idx:idx + 1].isspace():
            idx += 1
        parts.append(data[start:idx])
    idx += 1
    assert parts[0] == b'P6', parts[0]
    w, h = int(parts[1]), int(parts[2])
    px = data[idx:idx + w * h * 3]
    assert len(px) == w * h * 3, (len(px), w * h * 3)
    raw = b''.join(b'\x00' + px[y * w * 3:(y + 1) * w * 3] for y in range(h))

    def chunk(t, payload):
        c = struct.pack('>I', len(payload)) + t + payload
        return c + struct.pack('>I', zlib.crc32(t + payload) & 0xffffffff)

    png = (b'\x89PNG\r\n\x1a\n'
           + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0))
           + chunk(b'IDAT', zlib.compress(raw, 9))
           + chunk(b'IEND', b''))
    with open(dst, 'wb') as f:
        f.write(png)
    print(f"{dst}: {w}x{h}")

if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2])

import sys, zlib, struct
sys.path.insert(0,'/home/forest/pt/sim/headless-linux')
from rle_est import read_ppm, downsample, r565

def stats(path):
    w,h,b=read_ppm(path)
    fb=downsample(w,h,b)
    raw=b''.join(struct.pack('<H',v) for row in fb for v in row)
    z9=len(zlib.compress(raw,9))
    # rgb332
    idx=[]
    pal={}
    for row in fb:
        for v in row:
            r=(v>>11)&31; g=(v>>5)&63; bb=v&31
            c=((r>>3)<<5)|((g>>3)<<2)|(bb>>3)
            idx.append(c)
    raw8=bytes(idx)
    z8=len(zlib.compress(raw8,9))
    uniq=len(set(idx))
    print(f"{path}: rgb565 {len(raw)} -> zlib {z9}; rgb332 {len(raw8)} uniq {uniq} -> zlib {z8}")

for p in sys.argv[1:]:
    stats(p)

# delta of two frames, xor per channel byte then zlib
def delta(a,b):
    w,h,ba=read_ppm(a); w2,h2,bb=read_ppm(b)
    fa=downsample(w,h,ba); fb=downsample(w2,h2,bb)
    d=bytearray()
    for y in range(240):
        for x in range(240):
            v=fa[y][x]^fb[y][x]
            d+=struct.pack('<H',v)
    print(f"delta {a} vs {b}: zlib {len(zlib.compress(bytes(d),9))}")
if len(sys.argv)>=3:
    delta(sys.argv[1],sys.argv[2])

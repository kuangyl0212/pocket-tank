import sys, zlib, struct
sys.path.insert(0,'/home/forest/pt/sim/headless-linux')
from rle_est import read_ppm, downsample

def write_ppm(path, rows):
    with open(path,'wb') as f:
        f.write(b'P6\n240 240\n255\n')
        for row in rows:
            b=bytearray()
            for v in row:
                b += bytes(((v>>11)&31)*255//31, ((v>>5)&63)*255//63, (v&31)*255//31)
            f.write(bytes(b))

def pal_frame(path):
    w,h,body=read_ppm(path)
    fb=downsample(w,h,body)
    # exact palette, hash map
    pal=[]; idx={}
    rows=[]
    for y in range(240):
        row=[]
        for v in fb[y]:
            i=idx.get(v)
            if i is None:
                i=len(pal); idx[v]=i; pal.append(v)
            if i>=256: raise SystemExit('over 256 colors')
            row.append(i)
        rows.append(row)
    raw=bytes(i for row in rows for i in row)
    z=len(zlib.compress(raw,9))
    print(f"{path}: palette {len(pal)} colors, indices {len(raw)} -> zlib {z} (+{2*len(pal)} palette)")
    # rgb332
    r332=[ [((((v>>11)&31)>>3)<<5)|((((v>>5)&63)>>3)<<2)|((v&31)>>3) for v in row] for row in fb]
    z332=len(zlib.compress(bytes(i for row in r332 for i in row),9))
    print(f"{path}: rgb332 zlib {z332}")
    return rows,pal,r332

if __name__=='__main__':
    rows,pal,r332=pal_frame(sys.argv[1])
    # reconstruct palette image
    write_ppm('/tmp/pal.ppm', [[pal[i] for i in row] for row in rows])
    # reconstruct rgb332 image
    def to565(c):
        r=(c>>5)&7; g=(c>>2)&7; b=c&3
        return ((r*31//7)<<11)|((g*63//7)<<5)|(b*31//3)
    write_ppm('/tmp/r332.ppm', [[to565(c) for c in row] for row in r332])

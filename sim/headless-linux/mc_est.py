import sys, zlib
sys.path.insert(0,'/home/forest/pt/sim/headless-linux')
from rle_est import read_ppm, downsample

def load(p):
    w,h,b=read_ppm(p); return downsample(w,h,b)

def bin_of(v):
    r=(v>>11)&31; g=(v>>5)&63; b=v&31
    return ((r>>1)<<8)|((g>>2)<<4)|(b>>1)

def median_cut(hist, maxc=256):
    # entries: [count, rsum,gsum,bsum, list of bins]
    def stats(bins):
        c=rs=gs=bs=0
        for b in bins:
            n,r,g,bb=hist[b]
            c+=n; rs+=r; gs+=g; bs+=bb
        return c,rs,gs,bs
    boxes=[]
    allbins=[b for b in hist]
    boxes.append((allbins,)+stats(allbins))
    while len(boxes)<maxc:
        # pick box with most count and >1 bin
        bi=max(range(len(boxes)), key=lambda i: (boxes[i][1] if len(boxes[i][0])>1 else -1))
        bins,c,rs,gs,bs=boxes[bi]
        if len(bins)<2: break
        # choose channel with largest range
        def chan(b):
            r=(b>>8)&15; g=(b>>4)&15; bb=b&15
            return r,g,bb
        ranges=[0,0,0]
        for ch in range(3):
            vals=[chan(b)[ch] for b in bins]
            ranges[ch]=max(vals)-min(vals)
        ch=max(range(3), key=lambda i:ranges[i])
        bins.sort(key=lambda b: chan(b)[ch])
        # split at weighted median
        half=c/2; acc=0; k=0
        for i,b in enumerate(bins):
            acc+=hist[b][0]
            if acc>=half: k=i; break
        k=max(1,min(len(bins)-1,k+1))
        left=bins[:k]; right=bins[k:]
        boxes[bi]=(left,)+stats(left)
        boxes.append((right,)+stats(right))
    return boxes, stats

def run(path):
    fb=load(path)
    hist={}
    for row in fb:
        for v in row:
            b=bin_of(v); r=(v>>11)&31; g=(v>>5)&63; bl=v&31
            if b not in hist: hist[b]=[0,0,0,0]
            e=hist[b]; e[0]+=1; e[1]+=r; e[2]+=g; e[3]+=bl
    boxes,stats=median_cut(hist,256)
    binmap={}
    pal=[]
    for i,(bins,c,rs,gs,bs) in enumerate(boxes):
        if c==0: continue
        r=rs//c; g=gs//c; bl=bs//c
        pal.append((r,g,bl))
        for b in bins: binmap[b]=i
    print(path, "colors",len(pal),"unique bins",len(hist))
    idx=bytearray()
    for row in fb:
        for v in row:
            idx.append(binmap[bin_of(v)])
    print(path,"zlib",len(zlib.compress(bytes(idx),9)),"+pal",len(pal)*3)
    # reconstruct
    rows=[]
    for y in range(240):
        row=[]
        for x in range(240):
            i=idx[y*240+x]; r,g,b=pal[i]
            row.append(((r<<11)|(g<<5)|b))
        rows.append(row)
    with open('/tmp/mc.ppm','wb') as f:
        f.write(b'P6\n240 240\n255\n')
        for row in rows:
            f.write(bytes(x for v in row for x in (((v>>11)&31)*255//31,((v>>5)&63)*255//63,(v&31)*255//31)))

run(sys.argv[1])

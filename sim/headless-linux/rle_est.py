import sys

def read_ppm(path):
    with open(path,'rb') as f:
        data=f.read()
    # P6\n448 448\n255\n
    parts=data.split(b'\n',3)
    assert parts[0]==b'P6'
    w,h=map(int,parts[1].split())
    maxv=int(parts[2])
    body=parts[3]
    return w,h,body

def r565(r,g,b):
    return ((r>>3)<<11)|((g>>2)<<5)|(b>>3)

def downsample(w,h,body):
    ow=oh=240
    # exact spans like pt_screen rnd()
    def span(px,total,out):
        a=(px*total+out//2)//out
        b=((px+1)*total+out//2)//out-1
        if b<a: b=a
        if b>total-1: b=total-1
        return a,b
    out=[]
    for py in range(oh):
        y0,y1=span(py,h,oh)
        row=[]
        for px in range(ow):
            x0,x1=span(px,w,ow)
            rs=gs=bs=0
            for y in (y0,y1):
                base=y*w*3
                for x in (x0,x1):
                    i=base+x*3
                    rs+=body[i]; gs+=body[i+1]; bs+=body[i+2]
            row.append(r565(rs//4,gs//4,bs//4))
        out.append(row)
    return out

def rle_tile(fb,tx,ty,tw=16,th=16):
    runs=0; lens=[]
    vals=[]
    for y in range(ty,min(ty+th,240)):
        run=0; last=None
        for x in range(tx,min(tx+tw,240)):
            v=fb[y][x]
            if v==last and run<255:
                run+=1
            else:
                if run: lens.append(run); vals.append(last)
                last=v; run=1
        if run: lens.append(run); vals.append(last)
    # count split at 255 already handled; cost 3 bytes per run
    return len(lens), 3*len(lens)

def frame_cost(fb, prev=None):
    hdr=6
    rec=0; payload=0; tiles=0; full=0
    for ty in range(0,240,16):
        for tx in range(0,240,16):
            if prev is not None:
                same=True
                for y in range(ty,min(ty+16,240)):
                    if fb[y][tx:min(tx+16,240)]!=prev[y][tx:min(tx+16,240)]:
                        same=False; break
                if same: continue
            n,c=rle_tile(fb,tx,ty)
            tiles+=1; rec+=5; payload+=c; full+=c
    return hdr+tiles*5+payload, tiles

if __name__=='__main__':
    w,h,a=read_ppm(sys.argv[1])
    fa=downsample(w,h,a)
    ca,ta=frame_cost(fa)
    print(f"full {sys.argv[1]}: {ca} bytes, {ta} tiles")
    if len(sys.argv)>2:
        w,h,b=read_ppm(sys.argv[2])
        fb=downsample(w,h,b)
        cd,td=frame_cost(fb,fa)
        print(f"dirty {sys.argv[2]} vs {sys.argv[1]}: {cd} bytes, {td} tiles")

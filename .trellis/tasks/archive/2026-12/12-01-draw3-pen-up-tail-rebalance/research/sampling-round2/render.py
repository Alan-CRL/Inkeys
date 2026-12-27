import re,io,sys,zlib,struct,math
src,out=sys.argv[1],sys.argv[2]; ids=[int(x) for x in sys.argv[3].split(',')]
P=int(sys.argv[4]) if len(sys.argv)>4 else 520
t=io.open(src,encoding='utf-8',errors='replace').read()
recs=t.split('\nrecord=')[1:]
def pts(r,k):
    return [(float(a),float(b)) for a,b in re.findall(r'^%s \d+ (\S+) (\S+)'%k,r,re.M)]
cols=min(3,len(ids)); rows=(len(ids)+cols-1)//cols
W,H=cols*P,rows*P
img=bytearray(b'\xff'*(W*H*3))
def px(x,y,c):
    x=int(x);y=int(y)
    if 0<=x<W and 0<=y<H:
        o=(y*W+x)*3; img[o:o+3]=bytes(c)
def line(a,b,c,w=1):
    n=int(max(abs(b[0]-a[0]),abs(b[1]-a[1])))+1
    for i in range(n+1):
        x=a[0]+(b[0]-a[0])*i/n; y=a[1]+(b[1]-a[1])*i/n
        for dx in range(w):
            for dy in range(w): px(x+dx,y+dy,c)
def dot(p,c,s=3):
    for dx in range(-s,s+1):
        for dy in range(-s,s+1): px(p[0]+dx,p[1]+dy,c)
def segd(p,a,b):
    dx,dy=b[0]-a[0],b[1]-a[1]; n=dx*dx+dy*dy
    u=0 if n==0 else max(0,min(1,((p[0]-a[0])*dx+(p[1]-a[1])*dy)/n))
    return math.hypot(p[0]-a[0]-u*dx,p[1]-a[1]-u*dy)
for k,i in enumerate(ids):
    r=recs[i-1]; M=pts(r,'model'); C=pts(r,'completed'); R=pts(r,'raw')
    rep=float(re.search(r'repair=([\d.]+)',r).group(1))
    need=max(rep*1.5,60) if len(sys.argv)<6 else float(sys.argv[5])
    # tail of model within arc 'need'
    acc=0; j=len(M)-1
    while j>0 and acc<need: acc+=math.dist(M[j],M[j-1]); j-=1
    T=M[j:]
    xs=[p[0] for p in T]; ys=[p[1] for p in T]
    x0,x1,y0,y1=min(xs),max(xs),min(ys),max(ys)
    s=(P-60)/max(x1-x0,y1-y0,1e-3)
    ox=(k%cols)*P+30-(x0*s)+((P-60)-(x1-x0)*s)/2; oy=(k//cols)*P+30-(y0*s)+((P-60)-(y1-y0)*s)/2
    X0,Y0=(k%cols)*P,(k//cols)*P
    def tr(p): return (p[0]*s+ox,p[1]*s+oy)
    def inside(q): return X0<=q[0]<X0+P and Y0<=q[1]<Y0+P
    def poly(L,c,w):
        for a,b in zip(L,L[1:]):
            A,B=tr(a),tr(b)
            if inside(A) and inside(B): line(A,B,c,w)
    for x in range(P): px(X0+x,Y0,(200,200,200)); px(X0,Y0+x,(200,200,200))
    poly(R,(120,160,255),1)
    for p in R:
        q=tr(p)
        if inside(q): dot(q,(0,90,255),3)
    poly(M,(0,0,0),2)
    poly(C,(230,0,0),2)
    # first changed completed point
    for p in C:
        if min(segd(p,a,b) for a,b in zip(M,M[1:]))>0.08:
            q=tr(p)
            if inside(q): dot(q,(0,170,0),4)
            break
    # scale bar 10px
    line((X0+10,Y0+P-12),(X0+10+10*s,Y0+P-12),(0,0,0),3)
    # id ticks: i small squares count mod (binary bars)
    for b in range(8):
        if (i>>b)&1: dot((X0+P-12-b*10,Y0+10),(150,0,150),3)
raw=b''.join(b'\x00'+bytes(img[y*W*3:(y+1)*W*3]) for y in range(H))
def ch(t,d): return struct.pack('>I',len(d))+t+d+struct.pack('>I',zlib.crc32(t+d)&0xffffffff)
open(out,'wb').write(b'\x89PNG\r\n\x1a\n'+ch(b'IHDR',struct.pack('>IIBBBBB',W,H,8,2,0,0,0))+ch(b'IDAT',zlib.compress(raw,6))+ch(b'IEND',b''))
print(out,W,H)

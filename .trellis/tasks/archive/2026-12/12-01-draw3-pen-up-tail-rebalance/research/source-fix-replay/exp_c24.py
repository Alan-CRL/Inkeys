# C2.4 实验：圆弧中途抬笔。比较 (A) 现行 Up；(B) 先在抬笔点发 Move 再发 Up；(C) 虚拟续写（沿切线/沿圆弧继续喂 Move）后在抬笔点处截断。
import real, math
F=1/120
def arc(R,v,theta_end,t):  # 位置：圆心(0,R)，从原点出发沿 +x，逆时针参数
    a=min(v*t/R,1e9); return (R*math.sin(a), R*(1-math.cos(a)))
def run(R,v,turn,mode):
    m=real.Model(); m.update(0,0,0,0)
    n=max(3,round(turn*R/v/F)); pts=[]
    for i in range(1,n+1):
        x,y=arc(R,v,0,i*F); pts+=m.update(1,x,y,i*F)
    tU=n*F; U=arc(R,v,0,tU); aU=v*tU/R
    tan=(math.cos(aU),math.sin(aU)); nrm=(-math.sin(aU),math.cos(aU))  # nrm 指向圆心
    pre=len(pts); post=[]
    if mode=='A':
        post=m.update(2,U[0],U[1],tU+0.004)
    elif mode=='B':
        post=m.update(1,U[0],U[1],tU+0.004)
        try: post=post+m.update(2,U[0],U[1],tU+0.004)
        except RuntimeError: post.append(('ERR',))
    else:
        for k in range(1,40):
            tt=tU+k*F
            if mode=='Ctan': x,y=U[0]+tan[0]*v*k*F,U[1]+tan[1]*v*k*F
            else: x,y=arc(R,v,0,tt)
            r=m.update(1,x,y,tt); done=False
            for q in r:
                s=(q[0]-U[0])*tan[0]+(q[1]-U[1])*tan[1]
                if s>=0 and post:
                    p=post[-1]; s0=(p[0]-U[0])*tan[0]+(p[1]-U[1])*tan[1]; u=-s0/(s-s0) if s!=s0 else 0
                    post.append((p[0]+(q[0]-p[0])*u,p[1]+(q[1]-p[1])*u)); done=True; break
                post.append(q)
            if done: break
    P=[p for p in post if p[0]!='ERR']; err=any(p[0]=='ERR' for p in post)
    rad=lambda p: math.hypot(p[0],p[1]-R)-R   # + = 圆外
    last=P[-1]; lat=-((last[0]-U[0])*nrm[0]+(last[1]-U[1])*nrm[1]); along=(last[0]-U[0])*tan[0]+(last[1]-U[1])*tan[1]
    lagpt=pts[-1]; lag=math.hypot(lagpt[0]-U[0],lagpt[1]-U[1])
    mx=max(rad(p) for p in P); mn=min(rad(p) for p in P)
    # 末端折角：最后一段方向与“末点->U”的夹角
    kink=0
    if len(P)>=2 and math.hypot(last[0]-U[0],last[1]-U[1])>0.05:
        a=(last[0]-P[-2][0],last[1]-P[-2][1]); b=(U[0]-last[0],U[1]-last[1])
        kink=math.degrees(abs(math.atan2(a[0]*b[1]-a[1]*b[0],a[0]*b[0]+a[1]*b[1])))
    return lag,rad(pts[-1]),along,lat,mx,mn,kink,len(P),err
print('R v | lag preR | mode: end along / end lateral(+out) | post radial max/min | pin angle | n')
for R,v in ((40,600),(40,1500),(80,1500),(80,3000),(150,3000),(150,1000)):
    for mode in ('A','B','Ctan','Carc'):
        lag,pr,al,lat,mx,mn,kink,n,err=run(R,v,2.0,mode)
        print(f'R={R:3d} v={v:4d} | lag {lag:5.1f} preR {pr:+5.2f} | {mode:4s}: {al:+6.2f} / {lat:+6.2f} | {mx:+6.2f}/{mn:+6.2f} | {kink:5.1f} | {n}{" UP-ERR" if err else ""}')

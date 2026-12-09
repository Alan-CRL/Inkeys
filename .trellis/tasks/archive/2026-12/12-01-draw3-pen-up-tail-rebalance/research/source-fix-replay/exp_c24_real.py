# C2.4：用实机 InputTrace 的手写笔输入回放，对比收尾方式。
# A=现行 Up；S=只喂一个到抬笔点的 Move 就结束；T=沿末端切线匀速续写后在抬笔点处截断；K=按末端速度+转弯速率续写后截断。
import real, re, io, math, sys, json
LOG=r'D:\Project\Inkeys\Repo\Inkeys\Build\ARM64\Debug\Inkeys\Logs\2026-12-01T08-49-58.log'
F=1/120
strokes={}
for l in io.open(LOG,encoding='utf-8',errors='replace'):
    m=re.search(r'point device=(\w+) .*?generation=(\d+) phase=(\d) .*? x=(\S+) y=(\S+) .*?qpc=(\d+)',l)
    if m: strokes.setdefault((m.group(1),int(m.group(2))),[]).append((int(m.group(3)),float(m.group(4)),float(m.group(5)),int(m.group(6))/1e7))
def feed(pts):
    m=real.Model(); t0=pts[0][3]; out=[]; last=None
    for ph,x,y,t in pts:
        if ph==2: break
        if last and (x,y,t)==last: continue
        out+=m.update(0 if ph==0 else 1,x,y,t-t0); last=(x,y,t)
    return m,out,t0
def variants(pts):
    up=[p for p in pts if p[0]==2][0]; U=(up[1],up[2]); mv=[p for p in pts if p[0]!=2]
    D=[mv[0]]
    for p in mv[1:]:
        if math.hypot(p[1]-D[-1][1],p[2]-D[-1][2])>0.3 and p[3]>D[-1][3]: D.append(p)
    res={'U':U,'raw':[(p[1],p[2]) for p in mv]+[U]}
    m,out,t0=feed(pts); tU=max(up[3],mv[-1][3]+1e-4)-t0
    res['pre']=[(q[0],q[1]) for q in out]
    try: res['A']=[(q[0],q[1]) for q in m.update(2,U[0],U[1],tU)]
    except RuntimeError: res['A']=[]
    m,out,t0=feed(pts)
    try: res['S']=[(q[0],q[1]) for q in m.update(1,U[0],U[1],tU)]
    except RuntimeError: res['S']=[]
    if len(D)<3: return res
    # 末端运动估计：用抬笔点和最后几个不同输入点
    Q=D[-3:]+([(2,U[0],U[1],tU+t0)] if math.hypot(U[0]-D[-1][1],U[1]-D[-1][2])>0.3 and tU+t0>D[-1][3] else [])
    a,b,c=Q[-3],Q[-2],Q[-1]
    v1=((b[1]-a[1])/(b[3]-a[3]),(b[2]-a[2])/(b[3]-a[3])); v2=((c[1]-b[1])/(c[3]-b[3]),(c[2]-b[2])/(c[3]-b[3]))
    sp=math.hypot(*v2); 
    if sp<30: return res
    th=math.atan2(v2[1],v2[0]); dth=math.atan2(v1[0]*v2[1]-v1[1]*v2[0],v1[0]*v2[0]+v1[1]*v2[1]); w=dth/((c[3]-a[3])/2)
    w=max(-sp/15,min(sp/15,w))   # 转弯半径不小于 15 px
    tan=(math.cos(th),math.sin(th))
    for name,om in (('T',0.0),('K',w)):
        m,out,t0=feed(pts); P=[]; x,y,ang=U[0],U[1],th
        try:
            r=m.update(1,U[0],U[1],tU); 
        except RuntimeError: r=[]
        P+=[(q[0],q[1]) for q in r]; done=False
        for k in range(1,60):
            ang+=om*F; x+=math.cos(ang)*sp*F; y+=math.sin(ang)*sp*F
            for q in m.update(1,x,y,tU+k*F):
                s=(q[0]-U[0])*tan[0]+(q[1]-U[1])*tan[1]
                if s>=0 and P:
                    p=P[-1]; s0=(p[0]-U[0])*tan[0]+(p[1]-U[1])*tan[1]; u=-s0/(s-s0) if s>s0 else 0
                    P.append((p[0]+(q[0]-p[0])*u,p[1]+(q[1]-p[1])*u)); done=True; break
                P.append((q[0],q[1]))
            if done: break
        res[name]=P
    res['speed']=sp; res['omega']=w
    return res
if __name__=='__main__':
    import statistics as st
    rows=[]
    allres={}
    for (dev,g),pts in sorted(strokes.items(),key=lambda x:x[0][1]):
        if dev!='Pen' or not any(p[0]==2 for p in pts) or len(pts)<6: continue
        r=variants(pts); allres[g]=r
        U=r['U']; d=lambda L: math.dist(L[-1],U) if L else float('nan')
        preend=r['pre'][-1] if r['pre'] else U
        rows.append((g,math.dist(preend,U),d(r.get('A')),d(r.get('S')),d(r.get('T')),d(r.get('K')),r.get('speed',0)))
    print('gen lag  A_end S_end T_end K_end speed')
    for x in rows: print('%3d %6.1f %5.1f %6.1f %5.1f %5.1f %6.0f'%x)
    f=lambda i:[x[i] for x in rows if x[i]==x[i]]
    print('median lag %.1f | A %.1f | S(short by) %.1f | T %.1f | K %.1f'%tuple(st.median(f(i)) for i in (1,2,3,4,5)))
    json.dump({str(k):v for k,v in allres.items()},open('c24_real.json','w'))

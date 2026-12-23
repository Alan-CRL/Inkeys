# 单个自检：在独立隐藏桌面启动 + 主线程采样 + 输出 JSON 摘要。用法：probe.py <hidden|normal> <采样秒> <超时秒> <输出前缀> <root正则> <exe> <参数>
import sys,os,time,json,re,collections,ctypes as C,ctypes.wintypes as W
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
import sampler as S, desk as D
k=S.k; d=S.d; u=D.u
mode,period,limit,out,root,exe=sys.argv[1],float(sys.argv[2]),float(sys.argv[3]),sys.argv[4],re.compile(sys.argv[5]),sys.argv[6]; args=sys.argv[7:]
name=None;desk=None
if mode=='hidden':
    name='InkeysProbe%d'%os.getpid(); desk=u.CreateDesktopW(name,None,None,0,0x10000000,None)
sa=D.SA(C.sizeof(D.SA),None,True); f=k.CreateFileW(out+'.log',0x40000000,3,C.byref(sa),2,0x80,None)
s=D.SI(); s.cb=C.sizeof(D.SI); s.flags=0x100; s.o=s.e=f; s.desk=('winsta0\\'+name) if name else None; p=D.PI(); t0=time.time()
assert k.CreateProcessW(exe,C.create_unicode_buffer(' '.join(['"%s"'%exe]+args)),None,None,True,0x08000000,None,os.path.dirname(exe),C.byref(s),C.byref(p)),C.get_last_error()
h,t=p.p,p.t; raw=C.create_string_buffer(0x3a0); base=(C.addressof(raw)+15)&~15; q=(C.c_ulonglong*2)(); samples=[]; inited=False
d.SymSetOptions(0x2|0x4|0x10|0x200); d.SymInitializeW.argtypes=[W.HANDLE,W.LPCWSTR,W.BOOL]
g=lambda o:C.c_ulonglong.from_address(base+o).value
while k.WaitForSingleObject(W.HANDLE(h),int(period*1000))==0x102 and time.time()-t0<limit:
    if k.SuspendThread(t)==0xffffffff: continue
    C.c_uint32.from_address(base).value=0x400003; st=[]
    if k.GetThreadContext(t,base):
        fp=g(0xF0); st=[g(0x108),g(0xF8)]
        for _ in range(60):
            if not fp or fp&7 or not k.ReadProcessMemory(h,fp,q,16,None): break
            st.append(q[1]&0x7fffffffffff); nf=q[0]
            if nf<=fp: break
            fp=nf
    k.ResumeThread(t); samples.append(st)
    if not inited and time.time()-t0>.6: inited=bool(d.SymInitializeW(h,os.path.dirname(exe),True))
to=k.WaitForSingleObject(W.HANDLE(h),0)==0x102
if to: k.TerminateProcess(W.HANDLE(h),0xDEAD); k.WaitForSingleObject(W.HANDLE(h),5000)
el=time.time()-t0; code=W.DWORD(); k.GetExitCodeProcess(W.HANDLE(h),C.byref(code))
ct=[C.c_ulonglong() for _ in range(4)]; k.GetProcessTimes(W.HANDLE(h),*[C.byref(x) for x in ct]); cpu=(ct[2].value+ct[3].value)/1e7
if not inited: d.SymInitializeW(h,os.path.dirname(exe),False)
cache={}
def sym(a):
    if a not in cache:
        x=S.SI(); x.Size=88; x.MaxNameLen=2000; dp=C.c_ulonglong(); cache[a]=x.Name.decode('utf-8','replace') if d.SymFromAddr(h,C.c_ulonglong(a),C.byref(dp),C.byref(x)) else hex(a)
    return cache[a]
W_=re.compile(r'^(Nt|Zw)(Wait|Delay|User|RemoveIo|AlpcSend|Gdi)'); L1=collections.Counter(); wt=0; edge=collections.Counter()
for st in samples:
    if not st: continue
    n=[sym(a) for a in st]; i=next((i for i in range(len(n)-1,-1,-1) if root.search(n[i])),None)
    path=n[max(0,(i if i is not None else len(n))-4):(i+1 if i is not None else len(n))][::-1]
    L1[' > '.join(x[:70] for x in path[1:3]) or '?']+=1; edge[n[0]]+=1; wt+=bool(n and W_.search(n[0]))
r=dict(mode=mode,args=args,rc=code.value,timeout=to,elapsed=round(el,2),cpu=round(cpu,2),samples=len(samples),wait=round(wt/max(1,len(samples)),2),top=[(a,round(c*el/max(1,len(samples)),1)) for a,c in L1.most_common(12)],leaf=[(a[:60],round(c/max(1,len(samples)),2)) for a,c in edge.most_common(6)])
json.dump(r,open(out+'.json','w'),indent=1)
print('%-46s %-7s rc=0x%X wall=%.1fs cpu=%.1fs wait=%d%%'%(args[0] if args else '',('TIMEOUT' if to else 'ok' if code.value==0 else 'FAIL'),code.value,el,cpu,100*r['wait']),flush=True)
if desk: u.CloseDesktop(W.HANDLE(desk))

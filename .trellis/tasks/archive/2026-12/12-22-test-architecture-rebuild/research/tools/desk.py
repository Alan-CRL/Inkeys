# 实验：在独立隐藏桌面（CreateDesktop）启动自检进程；并行时每个进程一个桌面。用法：desk.py <hidden|normal> <并行数> <超时秒> <输出目录> <exe> <参数>...
import ctypes as C, ctypes.wintypes as W, sys, os, time, msvcrt, threading, queue
k=C.WinDLL('kernel32',use_last_error=True); u=C.WinDLL('user32',use_last_error=True)
class SA(C.Structure): _fields_=[('n',W.DWORD),('sd',C.c_void_p),('inh',W.BOOL)]
class SI(C.Structure): _fields_=[('cb',W.DWORD),('r',W.LPWSTR),('desk',W.LPWSTR),('title',W.LPWSTR)]+[(x,W.DWORD) for x in 'x y xs ys xc yc fa flags'.split()]+[('show',W.WORD),('cb2',W.WORD),('r2',C.c_void_p),('i',W.HANDLE),('o',W.HANDLE),('e',W.HANDLE)]
class PI(C.Structure): _fields_=[('p',W.HANDLE),('t',W.HANDLE),('pid',W.DWORD),('tid',W.DWORD)]
u.CreateDesktopW.restype=W.HANDLE; u.CreateDesktopW.argtypes=[W.LPCWSTR,C.c_void_p,C.c_void_p,W.DWORD,W.DWORD,C.c_void_p]
k.CreateFileW.restype=W.HANDLE; k.CreateFileW.argtypes=[W.LPCWSTR,W.DWORD,W.DWORD,C.c_void_p,W.DWORD,W.DWORD,W.HANDLE]
u.GetForegroundWindow.restype=W.HWND
def one(mode,exe,arg,out,limit,slot):
    desk=None; name=None
    if mode=='hidden':
        name='InkeysTest%d_%d'%(os.getpid(),slot); desk=u.CreateDesktopW(name,None,None,0,0x10000000,None)
        if not desk: return arg,'NODESK',C.get_last_error(),0
    sa=SA(C.sizeof(SA),None,True); f=k.CreateFileW(os.path.join(out,arg.strip('-')+'.log'),0x40000000,3,C.byref(sa),2,0x80,None)
    s=SI(); s.cb=C.sizeof(SI); s.flags=0x100; s.o=s.e=f; s.desk=('winsta0\\'+name) if name else None
    p=PI(); t0=time.time()
    ok=k.CreateProcessW(exe,C.create_unicode_buffer('"%s" %s'%(exe,arg)),None,None,True,0x08000000,None,os.path.dirname(exe),C.byref(s),C.byref(p))
    if not ok: return arg,'NOPROC',C.get_last_error(),0
    r=k.WaitForSingleObject(p.p,int(limit*1000)); code=W.DWORD()
    if r!=0: k.TerminateProcess(p.p,0xDEAD); k.WaitForSingleObject(p.p,5000)
    k.GetExitCodeProcess(p.p,C.byref(code)); el=time.time()-t0
    for h in (p.p,p.t,f): k.CloseHandle(W.HANDLE(h))
    if desk: u.CloseDesktop(W.HANDLE(desk))
    return arg,('TIMEOUT' if r!=0 else 'ok' if code.value==0 else 'FAIL'),code.value,el
if __name__=='__main__':
    mode,par,limit,out,exe=sys.argv[1],int(sys.argv[2]),float(sys.argv[3]),sys.argv[4],sys.argv[5]; args=sys.argv[6:]
    os.makedirs(out,exist_ok=True); q=queue.Queue(); [q.put(a) for a in args]; lock=threading.Lock(); t0=time.time(); fg0=u.GetForegroundWindow(); chg=[0]; stop=[0]
    def watch():
        last=fg0
        while not stop[0]:
            f=u.GetForegroundWindow()
            if f!=last: chg[0]+=1; last=f
            time.sleep(.02)
    def work(i):
        while True:
            try: a=q.get_nowait()
            except queue.Empty: return
            r=one(mode,exe,a,out,limit,i)
            with lock: print('%-48s %-8s rc=0x%X %.1fs'%r,flush=True)
    w=threading.Thread(target=watch); w.start(); ts=[threading.Thread(target=work,args=(i,)) for i in range(par)]; [t.start() for t in ts]; [t.join() for t in ts]; stop[0]=1; w.join()
    print('wall %.1fs  user-desktop foreground changes=%d'%(time.time()-t0,chg[0]))

# 只读采样器：周期性挂起主线程，沿 FP 链取栈，结束后用 dbghelp 符号化并按测试函数汇总。
import ctypes as C, ctypes.wintypes as W, subprocess, sys, time, collections, json, os
k=C.WinDLL('kernel32',use_last_error=True); d=C.WinDLL('dbghelp',use_last_error=True)
k.OpenThread.restype=W.HANDLE; k.OpenProcess.restype=W.HANDLE; k.CreateToolhelp32Snapshot.restype=W.HANDLE
k.ReadProcessMemory.argtypes=[W.HANDLE,C.c_void_p,C.c_void_p,C.c_size_t,C.c_void_p]
k.GetThreadContext.argtypes=[W.HANDLE,C.c_void_p]; k.SuspendThread.argtypes=[W.HANDLE]; k.ResumeThread.argtypes=[W.HANDLE]
class TE(C.Structure): _fields_=[('s',W.DWORD),('u',W.DWORD),('tid',W.DWORD),('pid',W.DWORD),('a',W.LONG),('b',W.LONG),('f',W.DWORD)]
class SI(C.Structure): _fields_=[('Size',C.c_ulong),('TypeIndex',C.c_ulong),('R',C.c_ulonglong*2),('Index',C.c_ulong),('Sz',C.c_ulong),('ModBase',C.c_ulonglong),('Flags',C.c_ulong),('Value',C.c_ulonglong),('Address',C.c_ulonglong),('Register',C.c_ulong),('Scope',C.c_ulong),('Tag',C.c_ulong),('NameLen',C.c_ulong),('MaxNameLen',C.c_ulong),('Name',C.c_char*2048)]
def main_tid(pid):
    s=k.CreateToolhelp32Snapshot(4,0); e=TE(); e.s=C.sizeof(TE); ok=k.Thread32First(W.HANDLE(s),C.byref(e)); r=None
    while ok:
        if e.pid==pid and r is None: r=e.tid
        ok=k.Thread32Next(W.HANDLE(s),C.byref(e))
    k.CloseHandle(W.HANDLE(s)); return r
def run(cmd,log,period,limit):
    f=open(log,'wb'); p=subprocess.Popen(cmd,stdout=f,stderr=subprocess.STDOUT,cwd=os.path.dirname(cmd[0]),creationflags=0x08000000)
    h=k.OpenProcess(0x0410,False,p.pid); time.sleep(.05); tid=main_tid(p.pid); t=k.OpenThread(0x000A|0x0040,False,tid)
    raw=C.create_string_buffer(0x390+16); base=(C.addressof(raw)+15)&~15; samples=[]; t0=time.time(); q=(C.c_ulonglong*2)()
    d.SymSetOptions(0x2|0x4|0x10|0x200); inited=False
    while p.poll() is None and time.time()-t0<limit:
        time.sleep(period)
        if k.SuspendThread(t)==0xffffffff: break
        C.c_uint32.from_address(base).value=0x400003; st=[]
        if k.GetThreadContext(t,base):
            g=lambda o:C.c_ulonglong.from_address(base+o).value
            fp=g(0xF0); st=[g(0x108),g(0xF8)]
            for _ in range(80):
                if not fp or fp&7 or not k.ReadProcessMemory(h,fp,q,16,None): break
                st.append(q[1]&0x7fffffffffff); nf=q[0]
                if nf<=fp: break
                fp=nf
        k.ResumeThread(t); samples.append((time.time()-t0,st))
        if not inited and time.time()-t0>1: inited=bool(d.SymInitializeW(W.HANDLE(h),os.path.dirname(cmd[0]),True))
    timed=p.poll() is None
    if timed: p.kill()
    p.wait(); el=time.time()-t0; cache={}
    if not inited: d.SymInitializeW(W.HANDLE(h),os.path.dirname(cmd[0]),False)
    def sym(a):
        if a not in cache:
            s=SI(); s.Size=88; s.MaxNameLen=2000; disp=C.c_ulonglong()
            cache[a]=s.Name.decode('utf-8','replace') if d.SymFromAddr(W.HANDLE(h),C.c_ulonglong(a),C.byref(disp),C.byref(s)) else hex(a)
        return cache[a]
    return p.returncode,timed,el,[(round(a,3),[sym(x) for x in s]) for a,s in samples]
if __name__=='__main__':
    period=float(sys.argv[1]); limit=float(sys.argv[2]); out=sys.argv[3]
    rc,to,el,s=run(sys.argv[4:],out+'.log',period,limit)
    json.dump({'cmd':sys.argv[4:],'rc':rc,'timeout':to,'elapsed':el,'samples':s},open(out+'.json','w'))
    print('rc',rc,'timeout',to,'elapsed %.1f'%el,'samples',len(s))

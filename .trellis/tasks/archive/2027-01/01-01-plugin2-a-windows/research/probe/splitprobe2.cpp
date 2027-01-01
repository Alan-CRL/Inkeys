// 跨线程 owner 实验（E1–E4）。第二部分：输入队列、层级与残留关系。每项都用全新的线程。用法：queueprobe <hidden|real>
// 宿主链：root <- D <- Bar，三者在线程 A；插件窗口在线程 B；操作可由 A 或主线程 C 发起。
#include <windows.h>
#include <atomic>
#include <cstdio>
#include <functional>
#include <thread>
#include <vector>
#include <string>
#include <algorithm>
#include <tlhelp32.h>
#include <dbghelp.h>
#pragma comment(lib,"dbghelp.lib")
#pragma comment(lib,"imm32.lib")
#pragma comment(lib,"user32.lib")
#pragma comment(lib,"gdi32.lib")
static HDESK g_desk;
static double Now(){ LARGE_INTEGER c,f; QueryPerformanceCounter(&c); QueryPerformanceFrequency(&f); return c.QuadPart*1000.0/f.QuadPart; }
static LRESULT CALLBACK Proc(HWND h,UINT m,WPARAM a,LPARAM b){ return DefWindowProcW(h,m,a,b); }
struct Worker
{
	std::thread t; DWORD id=0; HANDLE ready=CreateEventW(0,0,0,0);
	Worker(){ t=std::thread([this]{ SetThreadDesktop(g_desk); MSG m; PeekMessageW(&m,0,0,0,0); id=GetCurrentThreadId(); SetEvent(ready);
		while(GetMessageW(&m,0,0,0)>0){ if(m.message==WM_APP&&!m.hwnd){ auto* f=(std::function<void()>*)m.lParam; (*f)(); delete f; } else DispatchMessageW(&m);} }); WaitForSingleObject(ready,INFINITE); }
	void Post(std::function<void()> f){ PostThreadMessageW(id,WM_APP,0,(LPARAM)new std::function<void()>(std::move(f))); }
	void Run(std::function<void()> f){ HANDLE e=CreateEventW(0,0,0,0); Post([&]{ f(); SetEvent(e); }); WaitForSingleObject(e,INFINITE); CloseHandle(e); }
	~Worker(){ PostThreadMessageW(id,WM_QUIT,0,0); t.join(); }
};
static HWND Make(HWND owner,int i,DWORD style,DWORD ex){ return CreateWindowExW(ex,L"ownerprobe",L"p",style,200+i*20,200+i*20,60,40,owner,0,GetModuleHandleW(0),0); }
static bool Top(HWND h){ return GetWindowLongPtrW(h,GWL_EXSTYLE)&WS_EX_TOPMOST; }
static double Owner(HWND h,HWND o,DWORD* err=nullptr){ double t=Now(); SetLastError(0); SetWindowLongPtrW(h,GWLP_HWNDPARENT,(LONG_PTR)o); if(err)*err=GetLastError(); return Now()-t; }
static constexpr UINT NM=SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE;
static double Pos(HWND h,HWND after,UINT f){ double t=Now(); SetWindowPos(h,after,0,0,0,0,f); return Now()-t; }
static bool g_trace; static std::atomic<long> g_tick;
// 看门狗：8 秒没有进展就打印全部线程的调用栈并退出。
static void Watch(){ std::thread([]{ long last=-1; for(;;){ Sleep(5000); if(g_tick!=last){ last=g_tick; continue; }
	HANDLE proc=GetCurrentProcess(); DWORD self=GetCurrentThreadId(); static DWORD64 pc[64][24]; static DWORD ids[64]; int n=0;
	SymSetOptions(SYMOPT_UNDNAME); SymInitialize(proc,0,TRUE);
	HANDLE snap=CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD,0); THREADENTRY32 te{sizeof(te)}; for(BOOL ok=Thread32First(snap,&te);ok&&n<64;ok=Thread32Next(snap,&te)) if(te.th32OwnerProcessID==GetCurrentProcessId()&&te.th32ThreadID!=self) ids[n++]=te.th32ThreadID;
	for(int k=0;k<n;++k){ HANDLE t=OpenThread(THREAD_ALL_ACCESS,FALSE,ids[k]); if(!t) continue; SuspendThread(t); CONTEXT cx{}; cx.ContextFlags=CONTEXT_FULL; GetThreadContext(t,&cx);
		for(int i=0;i<24&&cx.Rip;++i){ pc[k][i]=cx.Rip; DWORD64 base; auto* fn=RtlLookupFunctionEntry(cx.Rip,&base,0); if(!fn){ cx.Rip=*(DWORD64*)cx.Rsp; cx.Rsp+=8; } else { void* hd; DWORD64 ef; RtlVirtualUnwind(0,base,cx.Rip,fn,&cx,&hd,&ef,0); } } ResumeThread(t); CloseHandle(t); }
	for(int k=0;k<n;++k){ fprintf(stderr,"\n线程 %lu:",ids[k]); for(int i=0;i<24&&pc[k][i];++i){ char b[sizeof(SYMBOL_INFO)+256]{}; auto* si=(SYMBOL_INFO*)b; si->SizeOfStruct=sizeof(SYMBOL_INFO); si->MaxNameLen=255; DWORD64 d=0; if(SymFromAddr(proc,pc[k][i],&d,si)) fprintf(stderr," %s+%llx",si->Name,d); else fprintf(stderr," %llx",pc[k][i]); } } fprintf(stderr,"\n卡住，退出\n"); TerminateProcess(GetCurrentProcess(),9); } }).detach(); }
static void T(const char* n){ ++g_tick; if(g_trace) printf("<%s>",n); }
static int Z(HWND t){ std::vector<HWND> v; EnumDesktopWindows(g_desk,[](HWND h,LPARAM p)->BOOL{((std::vector<HWND>*)p)->push_back(h);return TRUE;},(LPARAM)&v); auto i=std::find(v.begin(),v.end(),t); return i==v.end()?-1:int(i-v.begin()); }
// 停住 B：不取消息，直到 release
struct Stall{ HANDLE in=CreateEventW(0,0,0,0),rel=CreateEventW(0,1,0,0),out=CreateEventW(0,0,0,0);
	Stall(Worker& b){ b.Post([this]{ SetEvent(in); WaitForSingleObject(rel,INFINITE); SetEvent(out); }); WaitForSingleObject(in,INFINITE); }
	void End(){ if(rel){ SetEvent(rel); WaitForSingleObject(out,INFINITE); CloseHandle(rel); rel=0; } } ~Stall(){ End(); } };
// 在线程 w 上执行 f；若超过 limit 毫秒还没返回，先执行 rescue，再报告两段时间。
static void Guard(const char* name,Worker& w,std::function<void()> f,double limit,std::function<void()> rescue,const char* rescueName,Stall& s)
{
	HANDLE e=CreateEventW(0,0,0,0); double t=Now(),done=0; w.Post([&]{ f(); done=Now(); SetEvent(e); });
	if(WaitForSingleObject(e,(DWORD)limit)==WAIT_OBJECT_0){ printf("  %-46s 返回 %.2f ms\n",name,done-t); CloseHandle(e); return; }
	double r=Now(); rescue(); double rd=Now()-r;
	if(WaitForSingleObject(e,800)==WAIT_OBJECT_0) printf("  %-46s 阻塞；%s(%.2f ms) 后 %.2f ms 恢复\n",name,rescueName,rd,done-r);
	else{ s.End(); WaitForSingleObject(e,INFINITE); printf("  %-46s 阻塞；%s 无效，直到对方恢复才返回（共 %.0f ms）\n",name,rescueName,done-t); }
	CloseHandle(e);
}

struct Rig{ Worker A,B; HWND root,D,Bar,p; 
	Rig(DWORD s=WS_POPUP|WS_VISIBLE){ const DWORD hex=WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE; A.Run([&]{ root=Make(0,0,WS_POPUP|WS_VISIBLE,hex); D=Make(root,1,WS_POPUP|WS_VISIBLE,hex); Bar=Make(D,2,WS_POPUP|WS_VISIBLE,hex); Pos(root,HWND_TOPMOST,NM); Pos(root,HWND_TOPMOST,NM); }); T("a"); B.Run([&]{ p=Make(0,5,s,0); }); T("b"); }
	~Rig(){ T("dp"); if(IsWindow(p)) B.Run([&]{ DestroyWindow(p); }); T("dr"); A.Run([&]{ DestroyWindow(root); }); T("dd"); }
	bool Shared(){ HWND f=0; A.Run([&]{ SetFocus(0); SetFocus(p); f=GetFocus(); SetFocus(0); }); return f==p; } };
int main(int c,char** v)
{
	setvbuf(stdout,0,_IONBF,0); SetConsoleOutputCP(65001);
	bool real=c>1&&!strcmp(v[1],"real");
	g_trace=c>2; Watch(); if(c>1) ImmDisableIME((DWORD)-1); g_desk=real?GetThreadDesktop(GetCurrentThreadId()):CreateDesktopW((L"queueprobe"+std::to_wstring(GetCurrentProcessId())).c_str(),0,0,0,GENERIC_ALL,0); SetThreadDesktop(g_desk);
	WNDCLASSW k{}; k.lpfnWndProc=Proc; k.hInstance=GetModuleHandleW(0); k.lpszClassName=L"ownerprobe"; k.hbrBackground=(HBRUSH)(COLOR_WINDOW+1); RegisterClassW(&k);
	printf("桌面=%s\n",real?"真实":"隐藏");
	// 第四部分：拆开输入队列的副作用。Share(a,b)：a 线程能否给 b 线程的窗口设焦点。
	const auto Share=[](Worker& a,HWND h){ bool r=false; a.Run([&]{ HWND old=GetFocus(); SetFocus(h); r=GetFocus()==h; SetFocus(old); }); return r; };
	const auto split=[](HWND h,HWND o){ const double t=Now(); const BOOL k=AttachThreadInput(GetWindowThreadProcessId(h,0),GetWindowThreadProcessId(o,0),FALSE); printf("[拆 %d %.2fms]",k,Now()-t); return k; };
	{ Rig r; HWND q; r.B.Run([&]{ q=Make(0,6,WS_POPUP|WS_VISIBLE,0); }); printf("M1 同线程两个窗口："); Owner(r.p,r.Bar); split(r.p,r.Bar); Owner(q,r.Bar); printf(" 第二个挂上后共用=%d",Share(r.A,r.p)); split(q,r.Bar); printf(" 拆后=%d",Share(r.A,r.p)); Owner(r.p,0); printf(" 解除第一个后=%d",Share(r.A,q)); Owner(q,0); printf(" 全解除=%d",Share(r.A,q)); Owner(r.p,r.Bar); printf(" 再挂=%d",Share(r.A,r.p)); split(r.p,r.Bar); printf(" 再拆=%d\n",Share(r.A,r.p)); }
	{ Rig r; Worker C; HWND w; C.Run([&]{ w=Make(0,6,WS_POPUP|WS_VISIBLE,0); }); Owner(w,r.D); printf("M2 设置线程 C 挂画布：C-A 共用=%d；",Share(C,r.Bar)); Owner(r.p,r.D); printf("插件也挂：B-C=%d ",Share(C,r.p)); split(r.p,r.D); printf(" 拆插件后：B-A=%d B-C=%d C-A 仍共用=%d；",Share(r.A,r.p),Share(C,r.p),Share(C,r.Bar)); Owner(r.p,0); printf("插件解除后 C-A=%d\n",Share(C,r.Bar)); Owner(w,0); C.Run([&]{ DestroyWindow(w); }); }
	{ Rig r; Worker E; HWND e; E.Run([&]{ e=Make(0,6,WS_POPUP|WS_VISIBLE,0); }); AttachThreadInput(r.B.id,E.id,TRUE); printf("M3 插件自己连着另一条线程 E：B-E=%d；",Share(E,r.p)); Owner(r.p,r.Bar); split(r.p,r.Bar); printf(" 拆后 B-E=%d B-A=%d E-A=%d\n",Share(E,r.p),Share(r.A,r.p),Share(r.A,e)); AttachThreadInput(r.B.id,E.id,FALSE); E.Run([&]{ DestroyWindow(e); }); }
	{ Rig r; AttachThreadInput(r.B.id,r.A.id,TRUE); printf("M4 插件自己先连过主栏线程："); Owner(r.p,r.Bar); split(r.p,r.Bar); printf(" 拆一次后共用=%d",Share(r.A,r.p)); split(r.p,r.Bar); printf(" 拆两次后=%d\n",Share(r.A,r.p)); }
	{ Rig r; const auto look=[&](const char* n){ HWND f,a,c; r.B.Run([&]{ f=GetFocus(); a=GetActiveWindow(); c=GetCapture(); }); printf(" %s 焦点=%d 激活=%d 捕获=%d 前台=%d;",n,f==r.p,a==r.p,c==r.p,GetForegroundWindow()==r.p); }; r.B.Run([&]{ SetForegroundWindow(r.p); SetActiveWindow(r.p); SetFocus(r.p); SetCapture(r.p); }); printf("M5"); look("起初"); Owner(r.p,r.Bar); look("挂上"); split(r.p,r.Bar); look("拆开"); Owner(r.p,r.D); look("换画布"); Owner(r.p,0); look("解除"); Owner(r.p,r.Bar); look("再挂"); split(r.p,r.Bar); look("再拆"); puts(""); }
	{ Rig r; const auto look=[&](const char* n){ HWND f,a,c; r.A.Run([&]{ f=GetFocus(); a=GetActiveWindow(); c=GetCapture(); }); printf(" %s 焦点=%d 激活=%d 捕获=%d;",n,f==r.D,a==r.D,c==r.D); }; r.A.Run([&]{ SetActiveWindow(r.D); SetFocus(r.D); SetCapture(r.D); }); printf("M6 画布正在绘制（持有捕获）"); look("起初"); Owner(r.p,r.Bar); look("插件挂上"); split(r.p,r.Bar); look("拆开"); Owner(r.p,0); look("解除"); puts(""); }
	{ Rig r; Owner(r.p,r.Bar); Stall s(r.B); printf("M7 插件停住时拆："); split(r.p,r.Bar); s.End(); puts(""); } { Rig r; Owner(r.p,r.Bar); Stall s(r.A); printf("M7 主栏线程停住时拆："); split(r.p,r.Bar); s.End(); puts(""); }
}

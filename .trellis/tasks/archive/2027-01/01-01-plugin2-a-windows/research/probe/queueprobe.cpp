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
	g_trace=c>2; Watch(); if(c>3) ImmDisableIME((DWORD)-1); g_desk=real?GetThreadDesktop(GetCurrentThreadId()):CreateDesktopW((L"queueprobe"+std::to_wstring(GetCurrentProcessId())).c_str(),0,0,0,GENERIC_ALL,0); SetThreadDesktop(g_desk);
	WNDCLASSW k{}; k.lpfnWndProc=Proc; k.hInstance=GetModuleHandleW(0); k.lpszClassName=L"ownerprobe"; k.hbrBackground=(HBRUSH)(COLOR_WINDOW+1); RegisterClassW(&k);
	printf("桌面=%s\n",real?"真实":"隐藏");
	{ Rig r; printf("Q1 从未挂接：共用=%d\n",r.Shared()); }
	{ Rig r; Owner(r.p,r.Bar); printf("Q2 挂接后：共用=%d；",r.Shared()); Owner(r.p,0); printf("解除后：共用=%d\n",r.Shared()); }
	{ Rig r; for(int i=0;i<5;++i){ Owner(r.p,r.Bar); Owner(r.p,0);} printf("Q3 挂接解除 5 次后：共用=%d\n",r.Shared()); }
	{ Rig r; Owner(r.p,r.Bar); Owner(r.p,r.D); Owner(r.p,0); printf("Q4 换过目标再解除：共用=%d\n",r.Shared()); }
	{ Rig r; Owner(r.p,r.Bar); HWND q; r.B.Run([&]{ DestroyWindow(r.p); r.p=Make(0,5,WS_POPUP|WS_VISIBLE,0); }); (void)q; printf("Q5 挂着时插件自己销毁窗口，另建一个：共用=%d\n",r.Shared()); }
	{ Rig r; HWND o; r.A.Run([&]{ o=Make(0,7,WS_POPUP|WS_VISIBLE,0); }); Owner(r.p,o); r.A.Run([&]{ DestroyWindow(o); }); bool now=IsWindow(r.p); Sleep(200); r.B.Run([]{}); printf("Q6 直接销毁 owner：IsWindow 立即=%d 200ms 后=%d owner=%p 可见=%d 共用=%d\n",now,IsWindow(r.p),IsWindow(r.p)?GetWindow(r.p,GW_OWNER):0,IsWindowVisible(r.p),IsWindow(r.p)&&r.Shared()); }
	{ Rig r; HWND o; r.A.Run([&]{ o=Make(0,7,WS_POPUP|WS_VISIBLE,0); }); Owner(r.p,o); Owner(r.p,0); r.A.Run([&]{ DestroyWindow(o); }); printf("Q7 先解除再销毁 owner：IsWindow=%d 共用=%d\n",IsWindow(r.p),r.Shared()); }
	{ Rig r; HWND o,x; r.A.Run([&]{ o=Make(0,7,WS_POPUP|WS_VISIBLE,0); x=Make(o,8,WS_POPUP|WS_VISIBLE,0); DestroyWindow(o); }); printf("Q8 对照，同一线程的 owned 窗口：IsWindow=%d\n",IsWindow(x)); }
	{ Rig r; Owner(r.p,r.Bar); Owner(r.p,0); Stall s(r.B); Guard("Q9 解除后对停住窗口 ASYNC 取消置顶",r.A,[&]{ Pos(r.p,HWND_NOTOPMOST,NM|SWP_NOOWNERZORDER|SWP_ASYNCWINDOWPOS); },400,[]{},"-",s); }
	{ Rig r; Owner(r.p,r.Bar); Stall s(r.B); HWND x; Guard("Q10 停住时新建主栏的可见子级弹窗",r.A,[&]{ x=Make(r.Bar,9,WS_POPUP|WS_VISIBLE,WS_EX_NOACTIVATE); },400,[]{},"-",s); }
	{ Rig r; Owner(r.p,r.Bar); Stall s(r.B); HWND x; Guard("Q11 停住时新建主栏的隐藏子级弹窗",r.A,[&]{ x=Make(r.Bar,9,WS_POPUP,WS_EX_NOACTIVATE); },400,[]{},"-",s); }
	{ Rig r; Owner(r.p,r.Bar); Stall s(r.B); Guard("Q12 停住时隐藏再显示画布",r.A,[&]{ ShowWindow(r.D,SW_HIDE); ShowWindow(r.D,SW_SHOWNOACTIVATE); },400,[]{},"-",s); }
	{ Rig r; Owner(r.p,r.Bar); Stall s(r.B); Guard("Q13 停住时改主栏扩展样式并 FRAMECHANGED",r.A,[&]{ SetWindowLongPtrW(r.Bar,GWL_EXSTYLE,GetWindowLongPtrW(r.Bar,GWL_EXSTYLE)|WS_EX_TRANSPARENT|WS_EX_LAYERED); SetWindowPos(r.Bar,0,0,0,0,0,NM|SWP_NOZORDER|SWP_FRAMECHANGED); },400,[]{},"-",s); }
	{ Rig r; Owner(r.p,r.Bar); Stall s(r.B); Guard("Q14 停住时 SW_SHOWNA 已显示的主栏",r.A,[&]{ ShowWindow(r.Bar,SW_SHOWNA); },400,[]{},"-",s); }
	{ Rig r; Owner(r.p,r.Bar); Stall s(r.B); Guard("Q15 停住时画布 NOOWNERZORDER 置顶",r.A,[&]{ Pos(r.D,HWND_TOPMOST,NM|SWP_NOOWNERZORDER); },400,[]{},"-",s); }
	for(DWORD st:{(DWORD)(WS_POPUP|WS_VISIBLE),(DWORD)(WS_OVERLAPPEDWINDOW|WS_VISIBLE),(DWORD)WS_POPUP}) for(int tgt=0;tgt<2;++tgt){ Rig r(st); Owner(r.p,tgt?r.D:r.Bar); auto show=[&](const char* n){ printf(" %s 置顶=%d 插件Z=%d 主栏Z=%d 画布Z=%d；",n,Top(r.p),Z(r.p),Z(r.Bar),Z(r.D)); };
		printf("L 样式=%08lx 目标=%s：",st,tgt?"画布":"主栏"); show("挂上"); for(int i=1;i<=2;++i){ r.A.Run([&]{ Pos(r.root,HWND_TOPMOST,NM); }); show(i==1?"根置顶一次":"两次"); }
		r.A.Run([&]{ Pos(r.p,HWND_TOPMOST,NM|SWP_NOOWNERZORDER); for(int i=0;i<2;++i) Pos(r.root,HWND_TOPMOST,NM); }); show("补标志+两次"); Owner(r.p,0); r.A.Run([&]{ Pos(r.p,HWND_NOTOPMOST,NM|SWP_NOOWNERZORDER); }); show("解除并取消置顶"); puts(""); }
	{ Rig r; Owner(r.p,r.Bar); r.A.Run([&]{ Pos(r.p,HWND_TOPMOST,NM|SWP_NOOWNERZORDER); for(HWND h:{r.root,r.D,r.Bar}) ShowWindow(h,SW_HIDE); }); HWND w; r.A.Run([&]{ w=Make(0,20,WS_POPUP|WS_VISIBLE,0); }); r.A.Run([&]{ Pos(r.p,HWND_NOTOPMOST,NM|SWP_NOOWNERZORDER); Pos(r.p,HWND_TOPMOST,NM|SWP_NOOWNERZORDER); }); printf("W 白板：桌面组隐藏后插件可见=%d 置顶=%d Z=%d 白板Z=%d；桌面组可见=%d%d%d\n",IsWindowVisible(r.p),Top(r.p),Z(r.p),Z(w),IsWindowVisible(r.root),IsWindowVisible(r.D),IsWindowVisible(r.Bar)); r.A.Run([&]{ DestroyWindow(w); }); }
}

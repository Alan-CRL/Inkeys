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
	// 第三部分：挂接后再用 AttachThreadInput(FALSE) 拆开输入队列，归属保留。
	const auto split=[](Rig& r){ const BOOL a=AttachThreadInput(r.B.id,r.A.id,FALSE); const DWORD ea=GetLastError(); const BOOL b=a?FALSE:AttachThreadInput(r.A.id,r.B.id,FALSE); return a?1:b?2:-(int)ea; };
	HWND ppt=0;
	const auto safe=[&](const char* n,std::function<void(Rig&)> f){ for(int canvas=0;canvas<2;++canvas){ Rig r; r.A.Run([&]{ ppt=Make(r.D,3,WS_POPUP|WS_VISIBLE,WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW); }); Owner(r.p,canvas?r.D:r.Bar); r.A.Run([&]{ Pos(r.root,HWND_TOPMOST,NM); Pos(r.root,HWND_TOPMOST,NM); }); split(r); Stall s(r.B); Guard(n,r.A,[&]{ f(r); },300,[]{},"-",s); } };
	safe("N1 翻页窗排到主栏下 NOOWNERZORDER",[&](Rig& r){ Pos(ppt,r.Bar,NM|SWP_NOOWNERZORDER); });
	safe("N2 翻页窗隐藏再显示",[&](Rig& r){ ShowWindow(ppt,SW_HIDE); ShowWindow(ppt,SW_SHOWNOACTIVATE); });
	safe("N3 移动画布 NOZORDER",[&](Rig& r){ SetWindowPos(r.D,0,5,5,300,200,SWP_NOZORDER|SWP_NOACTIVATE); });
	safe("N4 画布批量显隐",[&](Rig& r){ HDWP h=BeginDeferWindowPos(2); h=DeferWindowPos(h,r.D,0,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_HIDEWINDOW); h=DeferWindowPos(h,r.root,0,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_SHOWWINDOW); EndDeferWindowPos(h); });
	safe("N5 改画布区域",[&](Rig& r){ SetWindowRgn(r.D,CreateRectRgn(0,0,50,30),TRUE); });
	safe("N6 释放捕获与取消模式",[&](Rig& r){ SetCapture(r.D); SendMessageW(r.D,WM_CANCELMODE,0,0); ReleaseCapture(); });
}

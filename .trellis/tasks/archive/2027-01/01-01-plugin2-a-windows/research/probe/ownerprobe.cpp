// 跨线程 owner 实验（E1–E4）。用法：ownerprobe <hidden|real>
// 宿主链：root <- D <- Bar，三者在线程 A；插件窗口在线程 B；操作可由 A 或主线程 C 发起。
#include <windows.h>
#include <atomic>
#include <cstdio>
#include <functional>
#include <thread>
#include <vector>
#include <algorithm>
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
int main(int c,char** v)
{
	setvbuf(stdout,0,_IONBF,0); SetConsoleOutputCP(65001);
	bool real=c>1&&!strcmp(v[1],"real");
	g_desk=real?GetThreadDesktop(GetCurrentThreadId()):CreateDesktopW(L"ownerprobe",0,0,0,GENERIC_ALL,0); SetThreadDesktop(g_desk);
	WNDCLASSW k{}; k.lpfnWndProc=Proc; k.hInstance=GetModuleHandleW(0); k.lpszClassName=L"ownerprobe"; k.hbrBackground=(HBRUSH)(COLOR_WINDOW+1); RegisterClassW(&k);
	printf("桌面=%s\n",real?"真实":"隐藏");
	Worker A,B; HWND root,D,Bar; const DWORD hex=WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE;
	A.Run([&]{ root=Make(0,0,WS_POPUP|WS_VISIBLE,hex); D=Make(root,1,WS_POPUP|WS_VISIBLE,hex); Bar=Make(D,2,WS_POPUP|WS_VISIBLE,hex|WS_EX_LAYERED); SetLayeredWindowAttributes(Bar,0,255,LWA_ALPHA); Pos(root,HWND_TOPMOST,NM); Pos(root,HWND_TOPMOST,NM); });
	struct Kind{ const char* n; DWORD s,e; } kinds[]={{"可见弹出",WS_POPUP|WS_VISIBLE,0},{"可见带边框",WS_OVERLAPPEDWINDOW|WS_VISIBLE,0},{"隐藏弹出",WS_POPUP,0},{"可见且已置顶",WS_POPUP|WS_VISIBLE,WS_EX_TOPMOST},{"分层",WS_POPUP|WS_VISIBLE,WS_EX_LAYERED}};
	for(auto& kd:kinds)
	{
		HWND p; auto make=[&]{ B.Run([&]{ p=Make(0,5,kd.s,kd.e); if(kd.e&WS_EX_LAYERED) SetLayeredWindowAttributes(p,0,255,LWA_ALPHA); }); }; make();
		printf("[%s]\n",kd.n); DWORD e1,e2;
		double a=Owner(p,Bar,&e1); bool t1=Top(p); int zp=Z(p),zb=Z(Bar); double d=Owner(p,0,&e2);
		printf("  E1 对方正常：挂上 %.2f ms err=%lu，之后置顶=%d Z=%d(主栏 %d)；解除 %.2f ms err=%lu，之后置顶=%d\n",a,e1,t1,zp,zb,d,e2,Top(p));
		double ma=0,md=0; for(int i=0;i<300;++i){ ma=(std::max)(ma,Owner(p,Bar)); md=(std::max)(md,Owner(p,0)); } printf("  E1 300 轮最大：挂上 %.2f 解除 %.2f ms\n",ma,md);
		Pos(p,HWND_NOTOPMOST,NM|SWP_NOOWNERZORDER);
		{ Stall s(B); HANDLE e=CreateEventW(0,0,0,0); double oa=-1,od=-1; std::thread th([&]{ SetThreadDesktop(g_desk); oa=Owner(p,Bar); od=Owner(p,0); SetEvent(e); });
			if(WaitForSingleObject(e,1500)==WAIT_OBJECT_0) printf("  E1 对方停住：挂上 %.2f 解除 %.2f ms\n",oa,od); else { s.End(); WaitForSingleObject(e,INFINITE); printf("  E1 对方停住：阻塞！挂上 %.0f 解除 %.0f ms\n",oa,od);} th.join(); CloseHandle(e); }
		{ Stall s(A); HANDLE e=CreateEventW(0,0,0,0); double oa=-1,od=-1; std::thread th([&]{ SetThreadDesktop(g_desk); oa=Owner(p,Bar); od=Owner(p,0); SetEvent(e); });
			if(WaitForSingleObject(e,1500)==WAIT_OBJECT_0) printf("  E1 宿主窗口线程停住：挂上 %.2f 解除 %.2f ms\n",oa,od); else { s.End(); WaitForSingleObject(e,INFINITE); printf("  E1 宿主窗口线程停住：阻塞！挂上 %.0f 解除 %.0f ms\n",oa,od);} th.join(); CloseHandle(e); }
		auto detach=[&]{ Owner(p,0); };
		auto reset=[&]{ Pos(p,HWND_NOTOPMOST,NM|SWP_NOOWNERZORDER); };
		printf("  E2 对方停住时宿主线程的动作：\n");
		auto run=[&](const char* n,std::function<void()> pre,std::function<void()> f){ Owner(p,Bar); pre(); { Stall s(B); Guard(n,A,f,600,detach,"解除挂接",s); } Owner(p,0); reset(); };
		auto stable=[&]{ A.Run([&]{ Pos(root,HWND_TOPMOST,NM); Pos(root,HWND_TOPMOST,NM); }); }; auto none=[]{};
		run("根置顶（刚挂上，未入带）",none,[&]{ Pos(root,HWND_TOPMOST,NM); });
		run("根置顶（稳定态）",stable,[&]{ Pos(root,HWND_TOPMOST,NM); });
		run("根置顶 ASYNC（稳定态）",stable,[&]{ Pos(root,HWND_TOPMOST,NM|SWP_ASYNCWINDOWPOS); });
		run("根置顶 NOSENDCHANGING（稳定态）",stable,[&]{ Pos(root,HWND_TOPMOST,NM|SWP_NOSENDCHANGING); });
		run("根取消置顶",stable,[&]{ Pos(root,HWND_NOTOPMOST,NM); }); stable();
		run("移动主栏（NOZORDER）",stable,[&]{ SetWindowPos(Bar,0,240+rand()%9,240,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE); });
		run("移动主栏（NOZORDER|NOOWNERZORDER）",stable,[&]{ SetWindowPos(Bar,0,260+rand()%9,240,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOOWNERZORDER|SWP_NOACTIVATE); });
		run("隐藏再显示主栏",stable,[&]{ ShowWindow(Bar,SW_HIDE); ShowWindow(Bar,SW_SHOWNOACTIVATE); });
		run("插件窗口 NOOWNERZORDER 置顶",none,[&]{ Pos(p,HWND_TOPMOST,NM|SWP_NOOWNERZORDER); });
		run("插件窗口 NOOWNERZORDER|ASYNC 置顶",none,[&]{ Pos(p,HWND_TOPMOST,NM|SWP_NOOWNERZORDER|SWP_ASYNCWINDOWPOS); });
		run("先解除再根置顶",stable,[&]{ Owner(p,0); Pos(root,HWND_TOPMOST,NM); });
		run("销毁另一个 owned 窗口",[&]{},[&]{ HWND x=Make(Bar,9,WS_POPUP|WS_VISIBLE,hex); DestroyWindow(x); });
		stable();
		HWND o; for(int pre=0;pre<3;++pre){ A.Run([&]{ o=Make(0,7,WS_POPUP|WS_VISIBLE,hex); }); if(!IsWindow(p)) make(); Owner(p,o);
			if(pre<2){ if(pre) Owner(p,0); A.Run([&]{ DestroyWindow(o); }); printf("  E3 %s销毁 owner：插件窗口%s，IsWindow=%d\n",pre?"先解除再":"直接",IsWindow(p)?"还在":"被连带销毁",IsWindow(p)); }
			else { bool alive; { Stall s(B); Guard("E3 对方停住时直接销毁 owner",A,[&]{ DestroyWindow(o); },600,detach,"解除挂接",s); alive=IsWindow(p);} Sleep(30); printf("  E3 对方停住：销毁后 IsWindow 停住时=%d 恢复后=%d\n",alive,IsWindow(p)); } }
		if(!IsWindow(p)) make();
		if(&kd==kinds){ // 输入队列是否连通：同一队列内才能跨线程设焦点
			auto focus=[&]{ HWND f=0; DWORD er=0; A.Run([&]{ SetFocus(0); SetLastError(0); SetFocus(p); er=GetLastError(); f=GetFocus(); }); printf("  输入队列：主栏线程对插件窗口 SetFocus -> 焦点%s err=%lu\n",f==p?"成功（共用队列）":"失败（各自独立）",er); };
			printf("  未挂接 "); focus(); Owner(p,Bar); printf("  已挂接 "); focus(); Owner(p,0); printf("  已解除 "); focus();
		}
		B.Run([&]{ DestroyWindow(p); });
	}
	HWND p; B.Run([&]{ p=Make(0,5,WS_POPUP|WS_VISIBLE,0); });
	for(int tmo:{20,50}){ DWORD_PTR r; double mx=0; int fail=0; for(int i=0;i<500;++i){ double t=Now(); if(!SendMessageTimeoutW(p,WM_NULL,0,0,SMTO_ABORTIFHUNG,tmo,&r)) ++fail; mx=(std::max)(mx,Now()-t);} printf("E4 时限 %d：正常线程 500 次，误判 %d，最长 %.2f ms\n",tmo,fail,mx);
		{ Stall s(B); int ok=0; double lo=1e9,hi=0; for(int i=0;i<10;++i){ double t=Now(); if(SendMessageTimeoutW(p,WM_NULL,0,0,SMTO_ABORTIFHUNG,tmo,&r)) ++ok; double x=Now()-t; lo=(std::min)(lo,x); hi=(std::max)(hi,x);} printf("E4 时限 %d：停住线程 10 次，误判为正常 %d，耗时 %.1f–%.1f ms\n",tmo,ok,lo,hi); }
		{ std::atomic<bool> stop=false; int f2=0; double hi=0; std::function<void()> busy=[&]{ Sleep(15); }; std::thread load([&]{ while(!stop){ B.Run(busy); } }); for(int i=0;i<60;++i){ double t=Now(); if(!SendMessageTimeoutW(p,WM_NULL,0,0,SMTO_ABORTIFHUNG,tmo,&r)) ++f2; hi=(std::max)(hi,Now()-t);} stop=true; load.join(); printf("E4 时限 %d：每条消息占 15 ms 的忙线程 60 次，误判 %d，最长 %.1f ms\n",tmo,f2,hi);} }
	{ Stall s(B); Sleep(real?6000:6000); DWORD_PTR r; double t=Now(); BOOL ok=SendMessageTimeoutW(p,WM_NULL,0,0,SMTO_ABORTIFHUNG,50,&r); printf("E4 停住 6 秒后：ok=%d 耗时 %.2f ms IsHungAppWindow=%d\n",ok,Now()-t,IsHungAppWindow(p)); }
	B.Run([&]{ DestroyWindow(p); }); A.Run([&]{ DestroyWindow(root); });
}

// 真实桌面、模拟鼠标（须先取得用户同意），只操作自己创建的窗口。
// 1. 前台窗口（模拟白板）上有焦点时，别的线程的窗口挂上来，焦点与前台是否保持。
// 2. 带标题栏的窗口挂在另一线程的窗口上（与设置窗口挂画布相同），拖动是否卡。
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <thread>
#include <vector>
#pragma comment(lib,"user32.lib")
static double Now(){ LARGE_INTEGER c,f; QueryPerformanceCounter(&c); QueryPerformanceFrequency(&f); return c.QuadPart*1000.0/f.QuadPart; }
struct W{ std::thread t; DWORD id=0; HANDLE e=CreateEventW(0,0,0,0); W(){ t=std::thread([this]{ MSG m; PeekMessageW(&m,0,0,0,0); id=GetCurrentThreadId(); SetEvent(e); while(GetMessageW(&m,0,0,0)>0) if(!m.hwnd&&m.message==WM_APP){ auto* f=(std::function<void()>*)m.lParam; (*f)(); delete f; } else DispatchMessageW(&m); }); WaitForSingleObject(e,INFINITE); }
	void Run(std::function<void()> f){ HANDLE d=CreateEventW(0,0,0,0); PostThreadMessageW(id,WM_APP,0,(LPARAM)new std::function<void()>([&]{ f(); SetEvent(d); })); WaitForSingleObject(d,INFINITE); CloseHandle(d); } ~W(){ PostThreadMessageW(id,WM_QUIT,0,0); t.join(); } };
static void Button(bool d){ INPUT i{INPUT_MOUSE}; i.mi.dwFlags=d?MOUSEEVENTF_LEFTDOWN:MOUSEEVENTF_LEFTUP; SendInput(1,&i,sizeof(i)); }
static void Move(int x,int y){ INPUT i{INPUT_MOUSE}; i.mi.dwFlags=MOUSEEVENTF_MOVE|MOUSEEVENTF_ABSOLUTE|MOUSEEVENTF_VIRTUALDESK; i.mi.dx=MulDiv(x-GetSystemMetrics(SM_XVIRTUALSCREEN),65536,GetSystemMetrics(SM_CXVIRTUALSCREEN))+1; i.mi.dy=MulDiv(y-GetSystemMetrics(SM_YVIRTUALSCREEN),65536,GetSystemMetrics(SM_CYVIRTUALSCREEN))+1; SendInput(1,&i,sizeof(i)); }
int main()
{
	SetProcessDPIAware(); SetConsoleOutputCP(65001); setvbuf(stdout,0,_IONBF,0); POINT home; GetCursorPos(&home);
	WNDCLASSW k{}; k.lpfnWndProc=DefWindowProcW; k.hInstance=GetModuleHandleW(0); k.lpszClassName=L"inputprobe"; k.hbrBackground=(HBRUSH)(COLOR_WINDOW+1); k.hCursor=LoadCursorW(0,(LPCWSTR)IDC_ARROW); RegisterClassW(&k);
	W A,B; HWND board,bar,p; A.Run([&]{ board=CreateWindowExW(WS_EX_TOPMOST,k.lpszClassName,L"board",WS_POPUP|WS_VISIBLE,500,200,900,600,0,0,0,0); bar=CreateWindowExW(WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW|WS_EX_TOPMOST,k.lpszClassName,L"bar",WS_POPUP|WS_VISIBLE,900,820,200,60,0,0,0,0); });
	B.Run([&]{ p=CreateWindowExW(WS_EX_NOACTIVATE,k.lpszClassName,L"plugin",WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU,700,300,300,200,0,0,0,0); ShowWindow(p,SW_SHOWNOACTIVATE); SetWindowPos(p,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE); });
	auto owner=[&](HWND o,bool split){ SetWindowLongPtrW(p,GWLP_HWNDPARENT,(LONG_PTR)o); if(o&&split) AttachThreadInput(B.id,A.id,FALSE); };
	auto look=[&](const char* n){ Sleep(80); HWND f=0,a=0; A.Run([&]{ f=GetFocus(); a=GetActiveWindow(); }); printf("  %-14s 前台=%d 激活=%d 焦点=%d\n",n,GetForegroundWindow()==board,a==board,f==board); };
	for(bool split:{false,true}){ A.Run([&]{ SetWindowPos(board,0,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER); }); Move(520,760); Sleep(50); if(WindowFromPoint({520,760})!=board){ puts("被挡住"); break; } Button(true); Sleep(20); Button(false); A.Run([&]{ SetFocus(board); }); printf("[白板在前台，插件窗口挂到白板，%s]\n",split?"拆开":"不拆"); look("挂接前"); owner(board,split); look("挂上后"); owner(0,false); look("解除后"); }
	for(int mode:{0,1,2,0,1,2}){ owner(mode?bar:0,mode==2); B.Run([&]{ SetWindowPos(p,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOOWNERZORDER); SetWindowPos(p,HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOOWNERZORDER); }); Sleep(200); RECT r; GetWindowRect(p,&r); const int x=(r.left+r.right)/2,y=r.top+14; Move(x,y); Sleep(50); if(WindowFromPoint({x,y})!=p){ puts("被挡住"); continue; } std::vector<double> v; int lost=0; Button(true); Sleep(30); Move(x+12,y); Sleep(60);
		for(int i=0;i<120;++i){ RECT a; GetWindowRect(p,&a); const double q=i*.05; double t=Now(); Move(x+int(150*sin(q))+12,y+int(60*(1-cos(q)))); RECT b=a; bool ok=false; while(Now()-t<100){ GetWindowRect(p,&b); if(b.left!=a.left||b.top!=a.top){ ok=true; break; } SwitchToThread(); } ok?v.push_back(Now()-t):(void)++lost; while(Now()-t<7) SwitchToThread(); } Button(false);
		std::sort(v.begin(),v.end()); double s=0; for(double z:v) s+=z; printf("[拖动 %s] 平均 %.2f P95 %.2f ms，没跟上 %d/120\n",mode==0?"不挂接":mode==1?"挂接不拆":"挂接并拆开",v.empty()?0:s/v.size(),v.empty()?0:v[size_t(v.size()*.95)],lost); SetWindowPos(p,0,700,300,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_ASYNCWINDOWPOS); }
	owner(0,false); B.Run([&]{ DestroyWindow(p); }); A.Run([&]{ DestroyWindow(bar); DestroyWindow(board); }); Move(home.x,home.y);
}

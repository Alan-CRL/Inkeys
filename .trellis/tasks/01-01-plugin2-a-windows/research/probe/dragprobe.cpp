// 用模拟鼠标对比挂接前后的输入延迟。须先取得用户同意。只在示例窗口与主栏上操作，结束后放回鼠标。用法：dragprobe <Inkeys 进程号>
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>
#pragma comment(lib,"user32.lib")
static double Now(){ LARGE_INTEGER c,f; QueryPerformanceCounter(&c); QueryPerformanceFrequency(&f); return c.QuadPart*1000.0/f.QuadPart; }
static void Stat(const char* n,std::vector<double> v){ if(v.empty()){ printf("  %s 无数据\n",n); return; } std::sort(v.begin(),v.end()); double s=0; for(double x:v) s+=x; printf("  %-22s 平均 %6.2f 中位 %6.2f P95 %6.2f 最大 %6.2f ms 次数 %zu\n",n,s/v.size(),v[v.size()/2],v[size_t(v.size()*.95)],v.back(),v.size()); }
static void Button(bool down){ INPUT i{INPUT_MOUSE}; i.mi.dwFlags=down?MOUSEEVENTF_LEFTDOWN:MOUSEEVENTF_LEFTUP; SendInput(1,&i,sizeof(i)); }
static void Move(int x,int y){ INPUT i{INPUT_MOUSE}; i.mi.dwFlags=MOUSEEVENTF_MOVE|MOUSEEVENTF_ABSOLUTE|MOUSEEVENTF_VIRTUALDESK; const int l=GetSystemMetrics(SM_XVIRTUALSCREEN),t=GetSystemMetrics(SM_YVIRTUALSCREEN),w=GetSystemMetrics(SM_CXVIRTUALSCREEN),h=GetSystemMetrics(SM_CYVIRTUALSCREEN); i.mi.dx=MulDiv(x-l,65536,w)+1; i.mi.dy=MulDiv(y-t,65536,h)+1; SendInput(1,&i,sizeof(i)); }
static double Ping(HWND h){ DWORD_PTR r; double t=Now(); SendMessageTimeoutW(h,WM_NULL,0,0,SMTO_ABORTIFHUNG,500,&r); return Now()-t; }
int main(int,char** v)
{
	SetProcessDPIAware(); SetConsoleOutputCP(65001); setvbuf(stdout,0,_IONBF,0); const double begin=Now(),limit=40000; const DWORD pid=atoi(v[1]); HWND demo=FindWindowW(L"InkeysSampleHelloWindowDemo",0),bar=0; DWORD p=0; if(demo) GetWindowThreadProcessId(demo,&p); if(!demo||p!=pid) return puts("没有示例窗口"),1;
	for(HWND h=0;(h=FindWindowExW(0,h,0,0));){ GetWindowThreadProcessId(h,&p); if(p==pid&&h!=demo&&IsWindowVisible(h)&&(GetWindowLongW(h,GWL_EXSTYLE)&WS_EX_TOPMOST)){ bar=h; break; } }
	POINT home; GetCursorPos(&home); SetWindowPos(demo,0,600,250,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_ASYNCWINDOWPOS); Sleep(200);
	struct S{ int cmd; const char* n; bool split=false; } states[]={{1,"挂到主栏"},{1,"挂到主栏，拆开输入队列",true},{2,"挂到画布"},{2,"挂到画布，拆开输入队列",true},{4,"不挂接"}};
	for(auto& s:states){ if(Now()-begin>=limit) break; PostMessageW(demo,WM_COMMAND,s.cmd,0); Sleep(800); RECT r; GetWindowRect(demo,&r); int x=(r.left+r.right)/2,y=r.top+14; printf("[%s] owner=%p\n",s.n,GetWindow(demo,GW_OWNER)); if(s.split){ const DWORD a=GetWindowThreadProcessId(demo,0),b=GetWindowThreadProcessId(bar,0); const BOOL k1=AttachThreadInput(a,b,FALSE),k2=k1?FALSE:AttachThreadInput(b,a,FALSE); printf("  拆开结果 %d/%d\n",k1,k2); }
		Move(x,y); Sleep(60); if(GetAncestor(WindowFromPoint({x,y}),GA_ROOT)!=demo){ puts("  标题栏被挡住，跳过"); continue; }
		std::vector<double> follow,ping; int lost=0; Button(true); Sleep(30); Move(x+12,y); Sleep(60);
		for(int i=0;i<120&&Now()-begin<limit;++i){ RECT a; GetWindowRect(demo,&a); const double k=i*0.05; const int nx=x+int(150*sin(k))+12,ny=y+int(60*(1-cos(k))); double t=Now(); Move(nx,ny); RECT b=a; bool moved=false; while(Now()-t<100){ GetWindowRect(demo,&b); if(b.left!=a.left||b.top!=a.top){ moved=true; break; } SwitchToThread(); } if(moved) follow.push_back(Now()-t); else ++lost; while(Now()-t<7) SwitchToThread(); if(i%5==0&&bar) ping.push_back(Ping(bar)); }
		Button(false); Stat("拖动窗口跟随延迟",follow); Stat("拖动时主栏响应",ping); printf("  100ms 内没跟上 %d 次\n",lost); SetWindowPos(demo,0,600,250,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_ASYNCWINDOWPOS);
		if(bar){ GetWindowRect(bar,&r); ping.clear(); for(int i=0;i<100&&Now()-begin<limit;++i){ Move(r.left+(r.right-r.left)*(i%75)/75,(r.top+r.bottom)/2+(i%7)-3); ping.push_back(Ping(bar)); Sleep(7); } Stat("划过主栏时响应",ping); } }
	Move(home.x,home.y);
}

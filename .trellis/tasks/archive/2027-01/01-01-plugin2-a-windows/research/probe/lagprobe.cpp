// 测量卡顿：对 Inkeys 进程统计层级事件频率、窗口消息往返延迟、合成帧间隔、各线程 CPU。不模拟输入。
// 用法：lagprobe <进程号> <秒> [给示例窗口发的命令号，先发再测]
#include <windows.h>
#include <dwmapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include <cstdio>
#include <map>
#include <string>
#include <thread>
#include <atomic>
#include <vector>
#pragma comment(lib,"user32.lib")
#pragma comment(lib,"dwmapi.lib")
static double Now(){ LARGE_INTEGER c,f; QueryPerformanceCounter(&c); QueryPerformanceFrequency(&f); return c.QuadPart*1000.0/f.QuadPart; }
static std::map<std::pair<DWORD,HWND>,int> ev;
static void CALLBACK Hook(HWINEVENTHOOK,DWORD e,HWND h,LONG,LONG,DWORD,DWORD){ ++ev[{e,h}]; }
static void Stat(const char* n,std::vector<double> v){ if(v.empty()){ printf("%s 无数据\n",n); return; } std::sort(v.begin(),v.end()); double s=0; for(double x:v) s+=x; printf("%-34s 平均 %6.2f 中位 %6.2f P99 %6.2f 最大 %6.2f ms 次数 %zu\n",n,s/v.size(),v[v.size()/2],v[size_t(v.size()*.99)],v.back(),v.size()); }
static std::map<DWORD,ULONGLONG> Cpu(DWORD pid){ std::map<DWORD,ULONGLONG> m; HANDLE s=CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD,0); THREADENTRY32 t{sizeof(t)}; for(BOOL k=Thread32First(s,&t);k;k=Thread32Next(s,&t)) if(t.th32OwnerProcessID==pid) if(HANDLE h=OpenThread(THREAD_QUERY_LIMITED_INFORMATION,0,t.th32ThreadID)){ FILETIME a,b,x,y; if(GetThreadTimes(h,&a,&b,&x,&y)) m[t.th32ThreadID]=((ULONGLONG)x.dwHighDateTime<<32|x.dwLowDateTime)+((ULONGLONG)y.dwHighDateTime<<32|y.dwLowDateTime); CloseHandle(h); } CloseHandle(s); return m; }
int main(int c,char** v)
{
	SetConsoleOutputCP(65001); const DWORD pid=atoi(v[1]); const double secs=atof(v[2]);
	struct W{ HWND h; std::string n; DWORD t; }; static std::vector<W> w; static DWORD want=pid;
	EnumWindows([](HWND h,LPARAM)->BOOL{ DWORD p; DWORD t=GetWindowThreadProcessId(h,&p); if(p==want&&IsWindowVisible(h)){ char n[128]; GetClassNameA(h,n,128); w.push_back({h,n,t}); } return TRUE; },0);
	HWND demo=FindWindowW(L"InkeysSampleHelloWindowDemo",0); if(c>3&&demo){ PostMessageW(demo,WM_COMMAND,atoi(v[3]),0); Sleep(700); }
	for(auto& x:w) printf("窗口 %p tid=%lu top=%d owner=%p %s\n",x.h,x.t,(GetWindowLongW(x.h,GWL_EXSTYLE)&8)!=0,GetWindow(x.h,GW_OWNER),x.n.c_str());
	HWINEVENTHOOK k=SetWinEventHook(EVENT_MIN,EVENT_MAX,0,Hook,pid,0,WINEVENT_OUTOFCONTEXT); auto c0=Cpu(pid); const double start=Now();
	std::atomic<bool> stop=false; std::vector<double> frames; std::map<DWORD,std::vector<double>> rt;
	std::thread dwm([&]{ double last=0; while(!stop){ DwmFlush(); double n=Now(); if(last) frames.push_back(n-last); last=n; } });
	std::thread ping([&]{ while(!stop){ std::map<DWORD,bool> done; for(auto& x:w) if(!done[x.t]){ done[x.t]=true; DWORD_PTR r; double t=Now(); SendMessageTimeoutW(x.h,WM_NULL,0,0,SMTO_ABORTIFHUNG,1000,&r); rt[x.t].push_back(Now()-t); } Sleep(5); } });
	MSG m; while(Now()-start<secs*1000){ MsgWaitForMultipleObjects(0,0,0,50,QS_ALLINPUT); while(PeekMessageW(&m,0,0,0,PM_REMOVE)) DispatchMessageW(&m); }
	stop=true; dwm.join(); ping.join(); UnhookWinEvent(k); auto c1=Cpu(pid);
	Stat("合成帧间隔",frames); for(auto& [t,x]:rt){ char n[64]; sprintf_s(n,"消息往返 tid=%lu",t); Stat(n,x); }
	std::vector<std::pair<double,DWORD>> u; for(auto& [t,x]:c1) u.push_back({(x-(c0.count(t)?c0[t]:x))/1e4/secs/10,t}); std::sort(u.rbegin(),u.rend()); printf("CPU(单核%%)："); for(size_t i=0;i<u.size()&&i<8;++i) printf(" %lu=%.1f",u[i].second,u[i].first); puts("");
	std::vector<std::pair<int,std::pair<DWORD,HWND>>> e; for(auto& [a,b]:ev) e.push_back({b,a}); std::sort(e.rbegin(),e.rend()); printf("窗口事件："); for(size_t i=0;i<e.size()&&i<10;++i) printf(" %04lx@%p x%d",e[i].second.first,e[i].second.second,e[i].first); puts("");
}

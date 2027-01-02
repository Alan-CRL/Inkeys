// 置顶断链最小实验。窗口关系与产品一致：root <- P <- D <- {四个翻页控件, Bar}。
// 用法：zprobe <hidden|real> <visible 0|1> <recover|race|all> [轮数]
#include <windows.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include <map>
#pragma comment(lib,"user32.lib")
#pragma comment(lib,"gdi32.lib")
#pragma comment(lib,"imm32.lib")
static HDESK g_desk; static bool g_visible, g_real;
static constexpr UINT NM = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE;
static constexpr UINT NOOWN = NM | SWP_NOOWNERZORDER;
static std::atomic<bool> stop; static std::atomic<long long> hits;
static constexpr int N = 8; // 0 root 1 P 2 D 3..6 ppt 7 bar
static HWND w[N];
static int g_hookIdx=-1; static UINT g_hookMsg; static int g_hookOp; static HWND g_helper; static HWND g_ext, g_ext2;
static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM a, LPARAM b){
	if(m==g_hookMsg&&g_hookIdx>=0&&w[g_hookIdx]==h){ g_hookIdx=-1; SendMessageW(g_helper,WM_APP,g_hookOp,0); } if(m==WM_MOUSEACTIVATE) return MA_NOACTIVATE; return DefWindowProcW(h,m,a,b);}
static void Pump(){ MSG m; while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)) DispatchMessageW(&m); }
static bool Top(HWND h){ return GetWindowLongPtrW(h,GWL_EXSTYLE)&WS_EX_TOPMOST; }
// 逐个 GetWindow 遍历会被并发改动带偏甚至不结束；EnumDesktopWindows 先取整份快照。
static std::vector<HWND> Snap(){ std::vector<HWND> v; EnumDesktopWindows(g_desk,[](HWND h,LPARAM p)->BOOL{((std::vector<HWND>*)p)->push_back(h);return TRUE;},(LPARAM)&v); return v; }
static int ZIn(const std::vector<HWND>& v,HWND t){ for(size_t i=0;i<v.size();++i) if(v[i]==t) return (int)i; return -1; }
static int Z(HWND t){ return ZIn(Snap(),t); }
static HWND Make(const wchar_t* name, HWND owner, int i, DWORD ex=0){
	return CreateWindowExW(ex|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"zprobe",name,WS_POPUP|(g_visible?WS_VISIBLE:0),40+i*30,40+i*20,60,40,owner,nullptr,GetModuleHandleW(nullptr),nullptr);
}
static void Build(){ w[0]=Make(L"root",nullptr,0); w[1]=Make(L"P",w[0],1); w[2]=Make(L"D",w[1],2); for(int i=3;i<8;++i) w[i]=Make(i==7?L"bar":L"ppt",w[2],i); }
static void Destroy(){ if(w[0]) DestroyWindow(w[0]); Pump(); }
static std::string Bits(){ std::string s; for(HWND h:w) s+=Top(h)?'1':'0'; return s; }
static bool Order(){ int z[N]; auto v=Snap(); for(int i=0;i<N;++i) z[i]=ZIn(v,w[i]); if(!(z[1]<z[0]&&z[2]<z[1])) return false; for(int i=3;i<N;++i) if(z[i]>=z[2]) return false; return true; }
static std::string State(){ return Bits()+(Order()?" ord":" BAD"); }
static void Set(HWND h,HWND after,UINT f){ if(!SetWindowPos(h,after,0,0,0,0,f)) printf("  SetWindowPos err=%lu\n",GetLastError()); }
static void Clean(bool top){ for(int i=0;i<N;++i) Set(w[i],top?HWND_TOPMOST:HWND_NOTOPMOST,NOOWN); }

static std::string Ime(){ HWND h=ImmGetDefaultIMEWnd(w[0]); if(!h) return " ime=none"; HWND o=GetWindow(h,GW_OWNER); int oi=-1; for(int i=0;i<N;++i) if(w[i]==o) oi=i;
	int zi=-1,zr=-1,k=0; for(HWND x=GetTopWindow(nullptr);x;x=GetWindow(x,GW_HWNDNEXT),++k){ if(x==h) zi=k; if(x==w[0]) zr=k; }
	return std::string(" ime")+(Top(h)?"+":"-")+"own"+std::to_string(oi)+(zi<zr?"^":"v"); }
// 断链时让根的默认输入法窗口也处于置顶层，与产品失败现场一致。
static void ImeRecover(bool disable){
	printf("== ime：断链 + 默认输入法窗口已置顶 disable=%d（ime 后缀：+置顶 ownN 归属 ^在根之上）\n",disable);
	if(disable) ImmDisableIME(GetCurrentThreadId());
	for(int cut:{1,2,3,7}) for(int m=0;m<4;++m){
		Build(); Clean(false); for(int i=N-1;i>=cut;--i) Set(w[i],HWND_TOPMOST,NOOWN); for(int i=cut;i<N;++i) Set(w[i],HWND_TOPMOST,NOOWN);
		if(HWND h=ImmGetDefaultIMEWnd(w[0])) Set(h,w[cut],NOOWN);
		if(HWND h=ImmGetDefaultIMEWnd(w[0]); h&&!Top(h)) Set(h,HWND_TOPMOST,NOOWN);
		const char* n[]={"plain","not,top,top","noown,top,top","hide-ime"}; std::string s="cut="+std::to_string(cut)+" "+n[m]+": "+State()+Ime();
		for(int k=0;k<3;++k){
			if(m==1){ Set(w[0],HWND_NOTOPMOST,NM); Set(w[0],HWND_TOPMOST,NM); } if(m==2) Set(w[0],HWND_TOPMOST,NOOWN);
			if(m==3&&!k) if(HWND h=ImmGetDefaultIMEWnd(w[0])) Set(h,HWND_NOTOPMOST,NOOWN);
			Set(w[0],HWND_TOPMOST,NM); s+=" -> "+State()+Ime();
		}
		puts(s.c_str()); Destroy();
	}
}
// 逐项叠加现场差异：1 竞争置顶窗夹在链与根之间 2 普通窗口夹在中间 4 根有子窗口 8 根与链分层样式 16 现场顺序由其他线程的窗口构成
static void Layout(){
	puts("== layout：断链 + 现场其他窗口");
	std::atomic<bool> ready=false,quit=false; HWND oc=nullptr,on=nullptr; int want=0; std::atomic<int> req=0;
	std::thread t([&]{ SetThreadDesktop(g_desk); ready=true; while(!quit){ Pump(); if(req==1){ oc=Make(L"oc",nullptr,13,WS_EX_TOPMOST); on=Make(L"on",nullptr,14); req=0; } if(req==2){ DestroyWindow(oc); DestroyWindow(on); req=0; } Sleep(0);} });
	while(!ready) Sleep(1);
	for(int cut:{1,2,7}) for(int f=0;f<32;++f){
		Build(); HWND c=nullptr,n=nullptr;
		if(f&4) CreateWindowExW(0,L"Static",L"child",WS_CHILD|WS_VISIBLE,0,0,10,10,w[0],nullptr,GetModuleHandleW(nullptr),nullptr);
		if(f&8) for(HWND h:w) SetWindowLongPtrW(h,GWL_EXSTYLE,GetWindowLongPtrW(h,GWL_EXSTYLE)|WS_EX_LAYERED|WS_EX_TRANSPARENT);
		if(f&16){ req=1; while(req) Sleep(0); c=oc; n=on; } else { if(f&1) c=Make(L"c",nullptr,13,WS_EX_TOPMOST); if(f&2) n=Make(L"n",nullptr,14); }
		Clean(false); if(n) Set(n,HWND_TOP,NM); if(c) Set(c,HWND_TOPMOST,NM);
		for(int i=cut;i<N;++i) Set(w[i],HWND_TOPMOST,NOOWN);
		std::string s=State(); for(int k=0;k<3;++k){ Set(w[0],HWND_TOPMOST,NM); s+=" -> "+State(); }
		if(s.substr(s.size()-12)!="11111111 ord") printf("STUCK cut=%d f=%d: %s\n",cut,f,s.c_str());
		if(f&16){ req=2; while(req) Sleep(0); } else { if(c) DestroyWindow(c); if(n) DestroyWindow(n); } Destroy();
	}
	quit=true; t.join(); puts("done");
}
static std::string Name(HWND h){ for(int i=0;i<N;++i) if(w[i]==h) return "#"+std::to_string(i); if(h==HWND_TOPMOST) return "TOPMOST"; if(!h) return "TOP"; if(h==HWND_BOTTOM) return "BOTTOM"; wchar_t c[64]{}; InternalGetWindowText(h,c,64); std::string s; for(wchar_t*q=c;*q;++q) s+=(char)*q; return "["+s+"]"; }
static std::string g_trace;
static LRESULT CALLBACK Trace(int code,WPARAM wp,LPARAM lp){ auto*m=(CWPSTRUCT*)lp; if(code>=0&&(m->message==WM_WINDOWPOSCHANGING||m->message==WM_WINDOWPOSCHANGED)){ auto*q=(WINDOWPOS*)m->lParam; g_trace+=(m->message==WM_WINDOWPOSCHANGING?" ":" !")+Name(m->hwnd)+"<-"+Name(q->hwndInsertAfter); } return CallNextHookEx(nullptr,code,wp,lp); }
static std::string Walk(){ std::string s; for(HWND h=GetTopWindow(nullptr);h;h=GetWindow(h,GW_HWNDNEXT)) s+=Name(h)+(Top(h)?"+ ":"- "); return s; }
// 另一线程的普通窗口先取得前台（随后保持显示或隐藏），再恢复断链。
static void Fg(){
	std::atomic<bool> quit=false; std::atomic<int> req=0; HWND n=nullptr; int mode=0;
	std::thread t([&]{ SetThreadDesktop(g_desk); while(!quit){ Pump(); if(req==1){
			n=CreateWindowExW(WS_EX_APPWINDOW,L"zprobe",L"fg",WS_OVERLAPPEDWINDOW,200,200,200,120,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
			if(mode){ ShowWindow(n,SW_SHOW); SetForegroundWindow(n); SetActiveWindow(n); SetFocus(n); } if(mode==2) ShowWindow(n,SW_HIDE); Pump(); req=0; } if(req==2){ DestroyWindow(n); req=0; } Sleep(0);} });
	const char* mn[]={"never-active","foreground-shown","foreground-then-hidden"};
	for(mode=0;mode<3;++mode) for(int cut:{8,1,2,7}) for(int rootLast=0;rootLast<2;++rootLast){
		if(rootLast) Build(); req=1; while(req) Sleep(0); if(!rootLast) Build();
		Clean(false); for(int i=cut;i<N;++i) Set(w[i],HWND_TOPMOST,NOOWN);
		printf("%s cut=%d fgAbove=%d fg=%s: %s\n   before %s\n",mn[mode],cut,rootLast,Name(GetForegroundWindow()).c_str(),State().c_str(),Walk().c_str());
		HHOOK h=SetWindowsHookExW(WH_CALLWNDPROC,Trace,nullptr,GetCurrentThreadId()); std::string s;
		for(int k=0;k<3;++k){ g_trace.clear(); Set(w[0],HWND_TOPMOST,NM); if(!k) printf("   trace1%s\n",g_trace.c_str()); s+=" -> "+State(); }
		UnhookWindowsHookEx(h); printf("   %s%s\n",s.c_str(),s.substr(s.size()-12)=="11111111 ord"?"":"   <== STUCK");
		Destroy(); req=2; while(req) Sleep(0);
	}
	quit=true; t.join();
}
// 恢复方式对照。S 为后挂到 D 下的设置窗口（现象 B）。
static HWND g_s;
static std::string St(){ std::string s=State(); if(g_s) s+=std::string(" S")+(Top(g_s)?"+":"-")+(Z(g_s)<Z(w[2])?"^":"v"); return s; }
static bool Good(){ return State()=="11111111 ord"&&(!g_s||(Top(g_s)&&Z(g_s)<Z(w[2]))); }
static void Apply(int m){
	const HWND T=HWND_TOPMOST,NT=HWND_NOTOPMOST;
	switch(m){
	case 0: Set(w[0],T,NM); Set(w[0],T,NM); break;
	case 1: Set(w[0],NT,NM); Set(w[0],T,NM); break;
	case 2: Set(w[0],NT,NM); Set(w[0],T,NM); Set(w[0],T,NM); break;
	case 3: Set(w[0],T,NOOWN); Set(w[0],T,NM); Set(w[0],T,NM); break;
	case 4: Set(w[0],HWND_TOP,NM); Set(w[0],T,NM); break;
	case 5: for(HWND h:w) Set(h,T,NOOWN); if(g_s) Set(g_s,T,NOOWN); break;
	case 7: { // 候选：只补掉队成员（根到叶），再对根规整
		for(HWND h:w) if(!Top(h)) Set(h,T,NOOWN); if(g_s&&!Top(g_s)) Set(g_s,T,NOOWN); Set(w[0],T,NM); Set(w[0],T,NM); break; }
	case 8: { // 现行产品算法
		const bool changed=!Top(w[0]); Set(w[0],T,NM); if(changed) Set(w[0],T,NM); break; }
	case 6: { HDWP d=BeginDeferWindowPos(10); for(HWND h:w) d=DeferWindowPos(d,h,T,0,0,0,0,NOOWN); if(g_s) d=DeferWindowPos(d,g_s,T,0,0,0,0,NOOWN); if(!d||!EndDeferWindowPos(d)) puts("defer failed"); break; }
	}
}
static void Heal(){
	const char* mn[]={"root top,top","root not,top","root not,top,top","root noown,top,top","root HWND_TOP,top","each noown","defer each noown","missing,top,top"};
	std::atomic<bool> quit=false,ready=false; HWND fg=GetForegroundWindow(); std::thread t;
	if(!g_real){ t=std::thread([&]{ SetThreadDesktop(g_desk); fg=CreateWindowExW(WS_EX_APPWINDOW,L"zprobe",L"fg",WS_OVERLAPPEDWINDOW,200,200,200,120,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr); ShowWindow(fg,SW_SHOW); SetForegroundWindow(fg); SetActiveWindow(fg); ready=true; while(!quit){ Pump(); Sleep(1);} DestroyWindow(fg); }); while(!ready) Sleep(1); }
	printf("fg topmost=%d\n",Top(fg));
	for(int pat:{0b11111111,0,0b01111111,0b00111111,0b00011111,0b00000001,0b10111111,0b11011111,0b11111110}) for(int s=0;s<2;++s){
		printf("start "); bool head=false;
		for(int m=0;m<8;++m){
			Build(); Clean(false); g_s=s?Make(L"S",w[2],9):nullptr;
			// 全部放到前台窗口之后，再只让部分成员进入置顶层
			for(HWND h:w) Set(h,fg,NOOWN); if(g_s) Set(g_s,fg,NOOWN);
			for(int i=0;i<N;++i) if(pat>>(N-1-i)&1) Set(w[i],HWND_TOPMOST,NOOWN);
			if(!head){ printf("%s\n",St().c_str()); head=true; }
			Apply(m); printf("   %-20s %s %s\n",mn[m],St().c_str(),Good()?"OK":"<== FAIL");
			if(g_s) DestroyWindow(g_s); g_s=nullptr; Destroy();
		}
	}
	if(t.joinable()){ quit=true; t.join(); }
}
// 真实桌面：前台归属对根调用的影响。短暂抢前台并点击一次，结束后归还。
static void Table(const char* title,HWND above){
	DWORD pid=0; GetWindowThreadProcessId(GetForegroundWindow(),&pid);
	printf("-- %s: fgOwn=%d aboveOwn=%s\n",title,pid==GetCurrentProcessId(),Name(above)=="[fg]"?"own":"other");
	const char* mn[]={"top,top","not,top","not,top,top","noown,top,top","HWND_TOP,top","each noown","defer each","missing,top,top"};
	for(int pat:{0b11111111,0,0b01111111,0b00111111,0b00000001}){
		const bool s=pat==0b11111111; std::string line;
		for(int m:{0,2,5,7}){
			Build(); Clean(false); g_s=s?Make(L"S",w[2],9):nullptr;
			for(HWND h:w) Set(h,above,NOOWN); if(g_s) Set(g_s,above,NOOWN);
			for(int i=0;i<N;++i) if(pat>>(N-1-i)&1) Set(w[i],HWND_TOPMOST,NOOWN);
			if(line.empty()) line=St()+" | ";
			Apply(m); line+=std::string(mn[m])+"="+(Good()?"OK":St())+" | ";
			if(g_s) DestroyWindow(g_s); g_s=nullptr; Destroy();
		}
		puts(line.c_str());
	}
}
static void Real2(){
	const ULONGLONG t0=GetTickCount64(); const HWND prev=GetForegroundWindow(); POINT cur{}; GetCursorPos(&cur);
	HWND fg=nullptr,pad=nullptr; std::atomic<int> req=0; std::atomic<bool> quit=false;
	std::thread t([&]{ fg=CreateWindowExW(WS_EX_APPWINDOW,L"zprobe",L"fg",WS_OVERLAPPEDWINDOW,200,200,200,120,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
		pad=CreateWindowExW(WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW|WS_EX_TOPMOST,L"zprobe",L"pad",WS_POPUP,420,200,80,80,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
		while(!quit){ Pump(); if(req==1){ ShowWindow(fg,SW_SHOW); SetForegroundWindow(fg); SetActiveWindow(fg); SetFocus(fg); req=0; } if(req==2){ SetForegroundWindow(prev); req=0; } if(req==3){ ShowWindow(fg,SW_HIDE); req=0; } if(req==4){ ShowWindow(pad,SW_SHOWNOACTIVATE); req=0; } if(req==5){ ShowWindow(pad,SW_HIDE); req=0; } Sleep(1);} DestroyWindow(fg); DestroyWindow(pad); });
	const auto Do=[&](int r){ req=r; while(req) Sleep(1); Sleep(60); Pump(); };
	Table("1 other process foreground, no input",prev);
	Do(4); // 点击自己的不激活窗口（等同点主栏），前台仍归别的程序
	INPUT in[2]{}; in[0].type=in[1].type=INPUT_MOUSE; in[0].mi.dwFlags=MOUSEEVENTF_LEFTDOWN; in[1].mi.dwFlags=MOUSEEVENTF_LEFTUP; SetCursorPos(460,240); Sleep(20); if(WindowFromPoint({460,240})==pad) SendInput(2,in,sizeof(INPUT)); else puts("pad not hit"); Sleep(40); SetCursorPos(cur.x,cur.y); Do(5);
	Table("2 after click on own no-activate window",prev);
	Do(1); Table("3 own window foreground",fg);
	Do(3); Table("4 own window foreground then hidden",fg); 
	Do(1); Do(2); Table("5 foreground returned to other process, above=own fg window",fg);
	Table("6 foreground returned, above=other",prev);
	SetForegroundWindow(prev); quit=true; t.join(); printf("elapsed %llu ms\n",GetTickCount64()-t0);
}
// 持续干扰下的长跑：外部置顶窗口不断建立与销毁，普通前台窗口夹在链后，设置窗口反复改挂。
static void Soak(int m,int seconds){
	stop=false; std::atomic<bool> ready=false; HWND fg=nullptr;
	std::thread t([&]{ SetThreadDesktop(g_desk); fg=CreateWindowExW(WS_EX_APPWINDOW,L"zprobe",L"fg",WS_OVERLAPPEDWINDOW,200,200,200,120,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr); ShowWindow(fg,SW_SHOW); SetForegroundWindow(fg); SetActiveWindow(fg); ready=true;
		unsigned r=1; while(!stop){ HWND x=Make(L"x",nullptr,12,WS_EX_TOPMOST); r=r*1103515245u+12345u; for(volatile unsigned i=0;i<(r>>16)%60000;++i); DestroyWindow(x); Pump(); r=r*1103515245u+12345u; for(volatile unsigned i=0;i<(r>>16)%60000;++i); } DestroyWindow(fg); });
	while(!ready) Sleep(1); Sleep(200); int rounds=0,once=0,after3=0,rev=0; const ULONGLONG end=GetTickCount64()+seconds*1000; std::map<std::string,int> st;
	while(GetTickCount64()<end){ ++rounds; Build(); Clean(false); g_s=nullptr; for(HWND h:w) Set(h,fg,NOOWN); g_s=nullptr;
		Apply(m); if(!Good()){ ++once; ++st[St()]; } bool ok=false; for(int k=0;k<3&&!ok;++k){ Apply(m); ok=Good(); } if(!ok) ++after3; Destroy(); }
	stop=true; t.join(); printf("soak method=%d rounds=%d broken-after-one-refresh=%d still-broken-after-3-more=%d\n",m,rounds,once,after3); for(auto&[k,v]:st) printf("   %s x%d\n",k.c_str(),v);
}
// 最近一次输入归谁：子进程提供“别的程序”的普通窗口，交替点击两边。
static void ClickAt(int x,int y,HWND expect){ POINT c; GetCursorPos(&c); SetCursorPos(x,y); Sleep(30); Pump(); if(WindowFromPoint({x,y})!=expect) printf("   click target mismatch %s\n",Name(WindowFromPoint({x,y})).c_str());
	INPUT in[2]{}; in[0].type=in[1].type=INPUT_MOUSE; in[0].mi.dwFlags=MOUSEEVENTF_LEFTDOWN; in[1].mi.dwFlags=MOUSEEVENTF_LEFTUP; SendInput(2,in,sizeof(INPUT)); for(int i=0;i<15;++i){ Sleep(10); Pump(); } SetCursorPos(c.x,c.y); }
static void Owner(const char* title,HWND above){
	std::string line; for(int pat:{0b11111111,0,0b01111111,0b00011111,0b00000001}){ Build(); Clean(false); g_s=nullptr; for(HWND h:w) Set(h,above,NOOWN); for(int i=0;i<N;++i) if(pat>>(N-1-i)&1) Set(w[i],HWND_TOPMOST,NOOWN);
		if(pat==0b11111111){ Destroy(); continue; } Apply(0); line+=State()=="11111111 ord"?" healed":" STUCK"; Destroy(); }
	DWORD pid=0; GetWindowThreadProcessId(GetForegroundWindow(),&pid); printf("%-46s fg=%-5s%s\n",title,pid==GetCurrentProcessId()?"own":"other",line.c_str());
}
static void Child(){ HWND h=CreateWindowExW(WS_EX_APPWINDOW,L"zprobe",L"zprobe-other",WS_OVERLAPPEDWINDOW|WS_VISIBLE,300,300,300,200,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr); SetForegroundWindow(h); const ULONGLONG e=GetTickCount64()+12000; while(GetTickCount64()<e&&IsWindow(h)){ Pump(); Sleep(5);} }
static void Input(){
	wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr,exe,MAX_PATH); std::wstring cmd=std::wstring(L"\"")+exe+L"\" real 0 child"; STARTUPINFOW si{sizeof(si)}; PROCESS_INFORMATION pi{}; CreateProcessW(exe,cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&si,&pi);
	HWND other=nullptr; for(int i=0;i<100&&!other;++i){ Sleep(20); other=FindWindowW(L"zprobe",L"zprobe-other"); } Sleep(200); SetWindowPos(other,HWND_TOP,0,0,0,0,NM);
	HWND pad=CreateWindowExW(WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW|WS_EX_TOPMOST,L"zprobe",L"pad",WS_POPUP,620,300,80,80,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr); ShowWindow(pad,SW_SHOWNOACTIVATE); Pump();
	Owner("start",other);
	ClickAt(400,420,other); Owner("clicked other",other);
	ClickAt(660,340,pad); Owner("clicked own no-activate",other);
	ClickAt(400,420,other); Owner("clicked other again",other);
	ClickAt(660,340,pad); Owner("clicked own no-activate again",other);
	{ INPUT k[2]{}; k[0].type=k[1].type=INPUT_KEYBOARD; k[0].ki.wVk=k[1].ki.wVk=VK_SHIFT; k[1].ki.dwFlags=KEYEVENTF_KEYUP; SendInput(2,k,sizeof(INPUT)); Sleep(80); Pump(); } Owner("key press to foreground other",other);
	ClickAt(660,340,pad); Sleep(1500); Pump(); Owner("own click, 1.5s later",other);
	DestroyWindow(pad); TerminateProcess(pi.hProcess,0);
}
// 逐个动作后探测当前处于哪套规则：H=对根两次能救回，S=救不回。三列依次为夹层窗口 = 别的进程窗口 / 当前前台 / 本进程窗口。
static char Mode1(HWND above){ if(!above||Top(above)) return '-'; Build(); Clean(false); for(HWND h:w) Set(h,above,NOOWN); for(int i=3;i<N;++i) Set(w[i],HWND_TOPMOST,NOOWN); Apply(0); const char r=State()=="11111111 ord"?'H':'S'; Destroy(); return r; }
static void Toggle(){
	wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr,exe,MAX_PATH); std::wstring cmd=std::wstring(L"\"")+exe+L"\" real 0 child"; STARTUPINFOW si{sizeof(si)}; PROCESS_INFORMATION pi{};
	HWND other=nullptr,own=nullptr; g_s=nullptr;
	auto P=[&](const char* n){ const HWND f=GetForegroundWindow(); DWORD pid=0; GetWindowThreadProcessId(f,&pid); const char* who=!f?"null":pid==GetCurrentProcessId()?"own":f==other?"child":"user"; std::string s; for(HWND a:{other,f,own}) s+=Mode1(a); GUITHREADINFO g{sizeof(g)}; GetGUIThreadInfo(0,&g);
		HWND at=GetTopWindow(nullptr); while(at&&(Top(at)||!IsWindowVisible(at))) at=GetWindow(at,GW_HWNDNEXT); printf("%-34s fg=%-5s active=%d topNormal=%s %s\n",n,who,g.hwndActive!=nullptr,at==other?"child":at==own?"own":"user",s.c_str()); };
	P("start"); Sleep(300); P("start+300ms");
	CreateProcessW(exe,cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&si,&pi); for(int i=0;i<100&&!other;++i){ Sleep(20); other=FindWindowW(L"zprobe",L"zprobe-other"); } Sleep(200); P("child window shown");
	own=CreateWindowExW(WS_EX_APPWINDOW,L"zprobe",L"own",WS_OVERLAPPEDWINDOW,620,420,260,160,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr); P("own created hidden"); ShowWindow(own,SW_SHOWNOACTIVATE); Pump(); P("own shown no-activate");
	INPUT k[2]{}; k[0].type=k[1].type=INPUT_KEYBOARD; k[0].ki.wVk=k[1].ki.wVk=VK_SHIFT; k[1].ki.dwFlags=KEYEVENTF_KEYUP; SendInput(2,k,sizeof(INPUT)); Sleep(80); P("SendInput shift");
	SetWindowPos(other,HWND_TOPMOST,0,0,0,0,NM); SetWindowPos(other,HWND_NOTOPMOST,0,0,0,0,NM); ClickAt(400,420,other); P("clicked child");
	const BOOL r=SetForegroundWindow(own); Sleep(80); Pump(); P(r?"SetForeground(own)=1":"SetForeground(own)=0"); P("again");
	ClickAt(400,420,other); P("clicked child again"); P("again");
	ShowWindow(own,SW_HIDE); Pump(); P("own hidden"); DestroyWindow(own); own=nullptr; Pump(); P("own destroyed"); Sleep(1000); P("1s later");
	TerminateProcess(pi.hProcess,0); other=nullptr; Sleep(200); P("child gone");
}
static void Recover(){
	puts("== recover：人为造出断链，再按不同方式对根调用（位序 root P D ppt*4 bar）");
	for(int comp=0;comp<2;++comp) for(int cut=1;cut<N;++cut){
		if(cut>3&&cut<7) continue;
		struct{const char*n;int m;}ms[]={{"plain",0},{"noown",1},{"not+top",2},{"noown+plain",3}};
		for(auto&me:ms){
			Build(); HWND c=comp?Make(L"comp",nullptr,9,WS_EX_TOPMOST):nullptr;
			Clean(false); for(int i=cut;i<N;++i) Set(w[i],HWND_TOPMOST,NOOWN);
			if(c) Set(c,HWND_TOPMOST,NM); // 竞争窗在最上
			std::string s="cut="+std::to_string(cut)+" comp="+std::to_string(comp)+" "+me.n+": "+State();
			for(int k=0;k<4;++k){
				switch(me.m){case 0:Set(w[0],HWND_TOPMOST,NM);break;case 1:Set(w[0],HWND_TOPMOST,NOOWN);break;
				case 2:Set(w[0],HWND_NOTOPMOST,NM);Set(w[0],HWND_TOPMOST,NM);break;
				case 3:Set(w[0],HWND_TOPMOST,NOOWN);Set(w[0],HWND_TOPMOST,NM);break;}
				s+=" -> "+State(); if(c) s+=Z(c)<Z(w[0])?"(c>root)":"";
			}
			puts(s.c_str()); if(c) DestroyWindow(c); Destroy();
		}
	}
}


static void Disturb(int kind){
	SetThreadDesktop(g_desk); HWND a=nullptr,b=nullptr;
	if(kind!=2){ a=Make(L"dist-a",nullptr,10,WS_EX_TOPMOST); b=Make(L"dist-b",nullptr,11); }
	while(!stop){ Pump(); ++hits;
		switch(kind){
		case 0: Set(a,HWND_TOPMOST,NM); break;                                  // 另一个置顶软件反复抢顶
		case 1: Set(b,HWND_TOPMOST,NM); Set(b,HWND_NOTOPMOST,NM); break;         // 普通窗口进出置顶层
		case 2: { HWND t=Make(L"t",nullptr,12,WS_EX_TOPMOST); DestroyWindow(t); } break; // 建了又销毁
		case 3: Set(b,HWND_TOP,NM); Set(b,HWND_BOTTOM,NM); break;                // 普通层内移动
		case 4: Sleep(1); break;                                                // 对照：不干扰
		}
	}
	if(a) DestroyWindow(a); if(b) DestroyWindow(b); Pump();
}
static void Race(int rounds){
	puts("== race：另一线程改动层级的同时，根 NOTOPMOST -> TOPMOST -> TOPMOST");
	const char* kn[]={"other-topmost","band-switch","create-destroy","normal-move","none"};
	for(int kind:{4,0,1,2,3}){
		stop=false; hits=0; std::thread t(Disturb,kind); Sleep(50);
		std::map<std::string,int> first,second,quiet; int b1=0,b2=0,bq=0;
		Build();
		for(int r=0;r<rounds;++r){
			Clean(false); Set(w[0],HWND_NOTOPMOST,NM); Pump();
			Set(w[0],HWND_TOPMOST,NM); std::string s1=Bits(); 
			Set(w[0],HWND_TOPMOST,NM); std::string s2=Bits();
			if(s1!="11111111"){++b1;++first[s1];} if(s2!="11111111"){++b2;++second[s2];
				for(int i=0;i<5;++i) Set(w[0],HWND_TOPMOST,NM); if(Bits()!="11111111"){++bq;++quiet[Bits()];} }
		}
		Destroy(); stop=true; t.join();
		printf("%-15s rounds=%d disturb=%lld broken after 1st=%d 2nd=%d 7th=%d\n",kn[kind],rounds,hits.load(),b1,b2,bq);
		for(auto*m:{&first,&second,&quiet}){ printf("   "); for(auto&[k,v]:*m) printf("%s x%d  ",k.c_str(),v); puts(""); }
	}
}
static HWND g_tmp;
static LRESULT CALLBACK Helper(HWND h,UINT m,WPARAM a,LPARAM b){
	if(m==WM_APP){ switch(a){
		case 1: g_tmp=Make(L"new",nullptr,12,WS_EX_TOPMOST); break;                    // 别处新建置顶窗口
		case 2: DestroyWindow(g_ext); break;                                            // 最上面的置顶窗口销毁
		case 3: Set(g_ext2,HWND_TOPMOST,NM); break;                                     // 普通窗口进入置顶层
		case 4: Set(g_ext,HWND_NOTOPMOST,NM); break;                                    // 最上面的置顶窗口退出
		case 5: Set(g_ext2,HWND_TOP,NM); break;                                         // 普通层内移动
		case 6: g_tmp=Make(L"newplain",nullptr,12); break;                              // 新建普通窗口
		case 7: DestroyWindow(g_ext2); break;                                           // 普通窗口销毁
		case 20: g_ext2=Make(L"ext2",nullptr,13); if(b) g_ext=Make(L"ext",nullptr,14,WS_EX_TOPMOST); break; // 布置
		case 21: for(HWND x:{g_ext,g_ext2,g_tmp}) if(x&&IsWindow(x)) DestroyWindow(x); g_ext=g_ext2=g_tmp=nullptr; break;
	} Pump(); return 0; }
	return DefWindowProcW(h,m,a,b);
}
static void Inject(){
	std::atomic<bool> ready=false; DWORD tid=0;
	std::thread t([&]{ SetThreadDesktop(g_desk); tid=GetCurrentThreadId(); WNDCLASSW k{}; k.lpfnWndProc=Helper; k.hInstance=GetModuleHandleW(nullptr); k.lpszClassName=L"zhelper"; RegisterClassW(&k);
		g_helper=CreateWindowExW(0,L"zhelper",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,k.hInstance,nullptr); ready=true; MSG m; while(GetMessageW(&m,nullptr,0,0)) DispatchMessageW(&m); });
	while(!ready) Sleep(1);
	const char* on[]={"none","new-topmost","top-destroyed","normal->topmost","topmost->normal","normal-move","new-normal","normal-destroyed"};
	for(int ext=0;ext<2;++ext) for(int op=1;op<=7;++op){ if(!ext&&(op==2||op==4)) continue;
		for(UINT msg:{(UINT)WM_WINDOWPOSCHANGING,(UINT)WM_WINDOWPOSCHANGED}){
			std::map<std::string,std::string> group;
			for(int i=0;i<N;++i){
				SendMessageW(g_helper,WM_APP,20,ext); Build(); Clean(false); Set(w[0],HWND_NOTOPMOST,NM); Pump();
				g_hookMsg=msg; g_hookOp=op; g_hookIdx=i; std::string s;
				for(int k=0;k<3;++k){ Set(w[0],HWND_TOPMOST,NM); s+=(k?" -> ":"")+State(); }
				if(g_hookIdx>=0) s+=" (not hit)"; g_hookIdx=-1; group[s]+=std::to_string(i);
				Destroy(); SendMessageW(g_helper,WM_APP,21,0);
			}
			for(auto&[k,v]:group) printf("ext=%d %-16s %-8s at idx{%s}: %s\n",ext,on[op],msg==WM_WINDOWPOSCHANGING?"CHANGING":"CHANGED",v.c_str(),k.c_str());
		}
	}
	PostThreadMessageW(tid,WM_QUIT,0,0); t.join();
}
static std::atomic<int> g_stage, g_dstage; static std::atomic<int> gate; // 0 运行 1 请求暂停 2 已暂停
static void Dump(){
	int z=-1; for(HWND h:Snap()){ ++z;
		wchar_t c[64]{},n[64]{}; GetClassNameW(h,c,64); InternalGetWindowText(h,n,64);
		if(g_real&&GetWindowThreadProcessId(h,nullptr)!=GetCurrentThreadId()&&wcscmp(c,L"zprobe")) continue;
		int id=-1; for(int i=0;i<N;++i) if(w[i]==h) id=i; HWND o=GetWindow(h,GW_OWNER); int oi=-1; for(int i=0;i<N;++i) if(o&&w[i]==o) oi=i;
		printf("     z=%d top=%d idx=%d owner#%d%s tid=%lu [%ls/%ls]\n",z,Top(h),id,oi,o&&oi<0?"(other)":"",GetWindowThreadProcessId(h,nullptr),c,n);
	}
}
static void Disturb2(int kind,unsigned pause){
	SetThreadDesktop(g_desk); HWND a=nullptr;
	if(kind==1) a=Make(L"dist",nullptr,11);
	while(!stop){
		if(gate==1){ gate=2; while(gate==2&&!stop) Sleep(0); continue; }
		Pump(); ++hits;
		if(kind==1){ g_dstage=1; Set(a,HWND_TOPMOST,NM); g_dstage=2; Set(a,HWND_NOTOPMOST,NM); g_dstage=3; }
		else if(kind==2){ HWND t=Make(L"t",nullptr,12,WS_EX_TOPMOST); if(pause) Sleep(0); DestroyWindow(t); }
		else if(kind==3){ std::thread([]{ SetThreadDesktop(g_desk); HWND t=Make(L"thr",nullptr,12); Set(t,HWND_TOPMOST,NM); Pump(); DestroyWindow(t); Pump(); }).join(); }
	}
	if(a) DestroyWindow(a); Pump();
}
static void Sticky(int kind,int seconds){
	stop=false; gate=0; std::thread t(Disturb2,kind,1); Sleep(30); Build(); 
	std::map<std::string,int> st,rec; int rounds=0,broken=0,dumped=0;
	std::thread([&]{ for(int i=0;i<16;++i){ Sleep(1000); fprintf(stderr,"[%d stage=%d dstage=%d gate=%d rounds=%d hits=%lld]",i,g_stage.load(),g_dstage.load(),gate.load(),rounds,hits.load()); } fputs("STALL\n",stderr); fflush(stdout); _exit(3); }).detach(); const ULONGLONG end=GetTickCount64()+seconds*1000;
	while(GetTickCount64()<end){
		++rounds; g_stage=1; Clean(false); g_stage=2; Set(w[0],HWND_NOTOPMOST,NM); g_stage=3; Pump(); g_stage=4;
		if(Bits()!="00000000") ++st["pre:"+Bits()];
		Set(w[0],HWND_TOPMOST,NM); std::string f=State(); Set(w[0],HWND_TOPMOST,NM); std::string s=State();
		++st["1st "+f]; ++st["2nd "+s];
		if(s=="11111111 ord") continue;
		g_stage=5; ++broken; gate=1; while(gate!=2) Sleep(0);
		s=State(); ++st["paused "+s]; if(dumped++<2){ printf("   broken %s\n",s.c_str()); Dump(); }
		std::string how="never"; int k=1;
		for(;k<=10;++k){ Set(w[0],HWND_TOPMOST,NM); Pump(); if(Bits()=="11111111"&&Order()){how="plain x"+std::to_string(k);break;} }
		if(how=="never"){ Set(w[0],HWND_NOTOPMOST,NM); Set(w[0],HWND_TOPMOST,NM); Set(w[0],HWND_TOPMOST,NM); if(Bits()=="11111111"&&Order()) how="not,top,top"; }
		if(how=="never"){ Set(w[0],HWND_TOPMOST,NOOWN); Set(w[0],HWND_TOPMOST,NM); Set(w[0],HWND_TOPMOST,NM); if(Bits()=="11111111"&&Order()) how="noown,top,top"; else how+=" "+State(); }
		g_stage=6; ++rec[how]; gate=0;
	}
	stop=true; t.join(); Destroy();
	printf("sticky kind=%d rounds=%d broken=%d disturb=%lld\n",kind,rounds,broken,hits.load());
	for(auto&[k,v]:st) printf("   state %s x%d\n",k.c_str(),v); for(auto&[k,v]:rec) printf("   recovered by %s x%d\n",k.c_str(),v);
}
int main(int c,char**v){
	bool hidden=c<2||!strcmp(v[1],"hidden"); g_visible=c>2&&atoi(v[2]); std::string what=c>3?v[3]:"all"; int rounds=c>4?atoi(v[4]):2000;
	g_desk=hidden?CreateDesktopW((L"zprobe-"+std::to_wstring(GetCurrentProcessId())).c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr):GetThreadDesktop(GetCurrentThreadId());
	SetThreadDesktop(g_desk);
	WNDCLASSW k{}; k.lpfnWndProc=Proc; k.hInstance=GetModuleHandleW(nullptr); k.lpszClassName=L"zprobe"; k.hbrBackground=(HBRUSH)(COLOR_HIGHLIGHT+1); RegisterClassW(&k);
	g_real=!hidden; printf("desktop=%s visible=%d\n",hidden?"hidden":"real",g_visible);
	if(what=="sticky"){ Sticky(rounds,c>5?atoi(v[5]):20); return 0; }
	if(what=="layout"){ Layout(); return 0; } if(what=="fg"){ Fg(); return 0; } if(what=="heal"){ Heal(); return 0; } if(what=="real2"){ Real2(); return 0; } if(what=="soak"){ Soak(rounds,c>5?atoi(v[5]):12); return 0; } if(what=="child"){ Child(); return 0; } if(what=="input"){ Input(); return 0; } if(what=="toggle"){ Toggle(); return 0; } if(what=="ime"){ ImeRecover(false); return 0; } if(what=="noime"){ ImeRecover(true); return 0; }
	if(what=="inject"){ Inject(); return 0; }
	if(what=="recover"||what=="all") Recover(); if(what=="race"||what=="all") Race(rounds);
}

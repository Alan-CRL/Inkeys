// 以调试方式运行一个程序；出现未处理异常时打印出错线程的调用栈。用法：crashwatch <命令行>
#include <windows.h>
#include <winternl.h>
#include <dbghelp.h>
#include <cstdio>
#include <map>
#include <string>
#pragma comment(lib,"dbghelp.lib")
int wmain(int c,wchar_t** v)
{
	std::wstring line; for(int i=1;i<c;++i){ line+=L'"'; line+=v[i]; line+=L"\" "; }
	STARTUPINFOW si{sizeof(si)}; PROCESS_INFORMATION pi{};
	if(!CreateProcessW(0,line.data(),0,0,TRUE,DEBUG_ONLY_THIS_PROCESS|(GetEnvironmentVariableW(L"CW_LOW",0,0)?IDLE_PRIORITY_CLASS:0),0,0,&si,&pi)){ fprintf(stderr,"start %lu\n",GetLastError()); return 99; }
	{ // 清掉 PEB 的 BeingDebugged：开发加载的插件在有调试器时会无限等待，掩盖启动超时
		using Query=LONG(WINAPI*)(HANDLE,int,void*,ULONG,ULONG*); PROCESS_BASIC_INFORMATION b{}; const auto q=(Query)GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"NtQueryInformationProcess"); BYTE zero=0;
		if(!q||q(pi.hProcess,0,&b,sizeof(b),0)||!WriteProcessMemory(pi.hProcess,(BYTE*)b.PebBaseAddress+2,&zero,1,0)) fprintf(stderr,"peb\n"); }
	SymSetOptions(SYMOPT_UNDNAME|SYMOPT_LOAD_LINES|SYMOPT_DEFERRED_LOADS); SymInitialize(pi.hProcess,0,FALSE); std::map<DWORD,HANDLE> threads;
	const auto stack=[&](HANDLE t){ CONTEXT x{}; x.ContextFlags=CONTEXT_FULL; GetThreadContext(t,&x); STACKFRAME64 f{}; f.AddrPC={x.Rip,0,AddrModeFlat}; f.AddrFrame={x.Rbp,0,AddrModeFlat}; f.AddrStack={x.Rsp,0,AddrModeFlat};
		for(int i=0;i<30&&StackWalk64(IMAGE_FILE_MACHINE_AMD64,pi.hProcess,t,&f,&x,0,SymFunctionTableAccess64,SymGetModuleBase64,0)&&f.AddrPC.Offset;++i){ char b[sizeof(SYMBOL_INFO)+512]{}; auto* s=(SYMBOL_INFO*)b; s->SizeOfStruct=sizeof(SYMBOL_INFO); s->MaxNameLen=511; DWORD64 d=0; IMAGEHLP_MODULE64 m{sizeof(m)}; SymGetModuleInfo64(pi.hProcess,f.AddrPC.Offset,&m); IMAGEHLP_LINE64 l{sizeof(l)}; DWORD ld=0;
			SymFromAddr(pi.hProcess,f.AddrPC.Offset,&d,s); const bool has=SymGetLineFromAddr64(pi.hProcess,f.AddrPC.Offset,&ld,&l); fprintf(stderr,"  %s!%s+%llx %s:%lu\n",m.ModuleName,s->Name,d,has?l.FileName:"",has?l.LineNumber:0); } };
	HANDLE held=0; ULONGLONG until=0;
	// CW_FUZZ：随机挂起刚创建线程或正在加载 DLL 的线程 0–1.5 秒，打乱先后顺序。
	const bool fuzz=GetEnvironmentVariableW(L"CW_FUZZ",0,0)!=0; srand(GetCurrentProcessId()*7919+GetTickCount()); std::map<DWORD,ULONGLONG> paused;
	for(;;){ DEBUG_EVENT e{}; const bool got=WaitForDebugEvent(&e,held||!paused.empty()?20:INFINITE); for(auto i=paused.begin();i!=paused.end();) if(GetTickCount64()>=i->second){ if(threads.count(i->first)) ResumeThread(threads[i->first]); i=paused.erase(i); } else ++i; if(held&&GetTickCount64()>=until){ ResumeThread(held); held=0; } if(!got) continue; DWORD how=DBG_CONTINUE;
		switch(e.dwDebugEventCode){
		case CREATE_PROCESS_DEBUG_EVENT: threads[e.dwThreadId]=e.u.CreateProcessInfo.hThread; SymLoadModuleEx(pi.hProcess,e.u.CreateProcessInfo.hFile,0,0,(DWORD64)e.u.CreateProcessInfo.lpBaseOfImage,0,0,0); break;
		case CREATE_THREAD_DEBUG_EVENT: threads[e.dwThreadId]=e.u.CreateThread.hThread; break;
		case EXIT_THREAD_DEBUG_EVENT: threads.erase(e.dwThreadId); break;
		case LOAD_DLL_DEBUG_EVENT: SymLoadModuleEx(pi.hProcess,e.u.LoadDll.hFile,0,0,(DWORD64)e.u.LoadDll.lpBaseOfDll,0,0,0); { wchar_t want[64]{},path[512]{}; // CW_DELAY=某个 DLL 名：加载它时只让加载它的线程停 6 秒，模拟冷启动超时
			if(GetEnvironmentVariableW(L"CW_DELAY",want,64)&&e.u.LoadDll.hFile&&GetFinalPathNameByHandleW(e.u.LoadDll.hFile,path,512,0)&&std::wstring(path).ends_with(want)){ fprintf(stderr,"delay %ls\n",path); held=threads[e.dwThreadId]; SuspendThread(held); until=GetTickCount64()+6000; } }
			if(e.u.LoadDll.hFile) CloseHandle(e.u.LoadDll.hFile); break;
		case EXCEPTION_DEBUG_EVENT: { auto& r=e.u.Exception.ExceptionRecord; how=r.ExceptionCode==EXCEPTION_BREAKPOINT?DBG_CONTINUE:DBG_EXCEPTION_NOT_HANDLED;
			if(r.ExceptionCode==EXCEPTION_ACCESS_VIOLATION||!e.u.Exception.dwFirstChance){ fprintf(stderr,"[异常] code=%08lx first=%lu addr=%p info=%llx,%llx thread=%lu\n",r.ExceptionCode,e.u.Exception.dwFirstChance,r.ExceptionAddress,(unsigned long long)r.ExceptionInformation[0],(unsigned long long)r.ExceptionInformation[1],e.dwThreadId); stack(threads[e.dwThreadId]); } break; }
		case EXIT_PROCESS_DEBUG_EVENT: { DWORD code=e.u.ExitProcess.dwExitCode; ContinueDebugEvent(e.dwProcessId,e.dwThreadId,how); return (int)code; } }
		if(fuzz&&!paused.count(e.dwThreadId)&&threads.count(e.dwThreadId)&&(e.dwDebugEventCode==LOAD_DLL_DEBUG_EVENT||e.dwDebugEventCode==CREATE_THREAD_DEBUG_EVENT)&&rand()%12==0){ SuspendThread(threads[e.dwThreadId]); paused[e.dwThreadId]=GetTickCount64()+rand()%1500; }
		ContinueDebugEvent(e.dwProcessId,e.dwThreadId,how); }
}

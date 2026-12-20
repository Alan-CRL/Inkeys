// x86 Native Tools: cl /utf-8 /EHsc /MT /O2 RtsMouseProbe.cpp /link /subsystem:windows,6.01
#define _WIN32_WINNT 0x0601
#define UNICODE
#include <windows.h>
#include <msinkaut.h>
#include <rtscom.h>
#include <tpcshrd.h>
#include <wrl/client.h>
#include <cstdio>
#include <cwchar>
#pragma comment(lib,"ole32.lib")
#pragma comment(lib,"user32.lib")
#pragma comment(lib,"gdi32.lib")
#pragma comment(lib,"uuid.lib")
using Microsoft::WRL::ComPtr;

static FILE* logFile;
static wchar_t path[MAX_PATH];
static SRWLOCK lock = SRWLOCK_INIT;
static LONG downs, buttons;
static wchar_t last[160] = L"等待 RTS 输入";
static LONGLONG tick() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}
struct Guard {
    Guard() { AcquireSRWLockExclusive(&lock); }
    ~Guard() { ReleaseSRWLockExclusive(&lock); }
};
static void guidText(const GUID& id, wchar_t (&s)[40]) {
    StringFromGUID2(id,s,40);
}
static void raw(const LONG* p, ULONG count, ULONG length, LONG index) {
    // length 是 LONG 总数。属性缺失或长度异常时仍保留原始值。
    const ULONG stride = count && length % count == 0 ? length/count : 0;
    if (!p || !stride) fprintf(logFile," invalid-layout");
    for (ULONG i=0; p && i<length; ++i) {
        if (stride && i%stride==0) {
            fprintf(logFile," [%lu]",i/stride);
            if (index>=0 && ULONG(index)<stride)
                fprintf(logFile," status=0x%08lX",ULONG(p[i+index]));
        }
        fprintf(logFile," %ld",p[i]);
    }
    fputc('\n',logFile);
}

class Probe final : public IStylusSyncPlugin {
    LONG refs=1;
    TABLET_CONTEXT_ID context=0;
    LONG status=-1;
    ULONG width=0;
    bool known=false;
    void describe(IRealTimeStylus* r, TABLET_CONTEXT_ID id) {
        PACKET_PROPERTY* props=nullptr;
        FLOAT x=0,y=0;
        ULONG n=0;
        HRESULT hr=r->GetPacketDescriptionData(id,&x,&y,&n,&props);
        ComPtr<IInkTablet> tablet;
        ComPtr<IInkTablet2> ext;
        TabletDeviceKind kind=TDK_Mouse;
        HRESULT device=r->GetTabletFromTabletContextId(id,&tablet);
        if (SUCCEEDED(device) && tablet) device=tablet.As(&ext);
        if (ext) device=ext->get_DeviceKind(&kind);
        known=SUCCEEDED(hr) && props && n;
        context=id;
        width=known?n:0;
        status=-1;
        Guard g;
        fprintf(logFile,"layout tcid=%lu hr=%08lX device=%s count=%lu\n",ULONG(id),hr,
            FAILED(device)||!ext?"unknown":kind==TDK_Mouse?"mouse":kind==TDK_Pen?"pen":"touch",width);
        for (ULONG i=0;i<width;++i) {
            const GUID& key=props[i].guid;
            if (key==GUID_PACKETPROPERTY_GUID_PACKET_STATUS) status=LONG(i);
            wchar_t s[40]{};
            guidText(key,s);
            fprintf(logFile,"  %lu %ls %s\n",i,s,status==LONG(i)?"PacketStatus":
                key==GUID_PACKETPROPERTY_GUID_X?"X":key==GUID_PACKETPROPERTY_GUID_Y?"Y":"");
        }
        CoTaskMemFree(props);
    }
    HRESULT packet(IRealTimeStylus* r,const StylusInfo* info,const char* event,
                   ULONG count,ULONG length,LONG* data) {
        // 在查描述和写日志之前采样，异步键态只作对照，不作为按键标签。
        auto t=tick();
        int l=!!(GetAsyncKeyState(VK_LBUTTON)&0x8000);
        int b=!!(GetAsyncKeyState(VK_RBUTTON)&0x8000);
        if (!info) return S_OK;
        if (!known || info->tcid!=context) describe(r,info->tcid);
        LONG index=count && length/count==width && length%count==0 ? status : -1;
        Guard g;
        if (*event=='D') {
            ++downs;
            wchar_t value[32]=L"无此字段";
            if (data && index>=0) swprintf_s(value,L"0x%08lX",ULONG(data[index]));
            swprintf_s(last,L"最近 Down   cid=%lu    PacketStatus=%s    异步 L=%d R=%d",
                ULONG(info->cid),value,l,b);
        }
        fprintf(logFile,"%lld RTS %s tcid=%lu cid=%lu inverted=%d asyncL=%d asyncR=%d count=%lu length=%lu",
            t,event,ULONG(info->tcid),ULONG(info->cid),int(info->bIsInvertedCursor),l,b,count,length);
        raw(data,count,length,index);
        return S_OK;
    }
    HRESULT button(STYLUS_ID id,const GUID* key,const char* event) {
        auto t=tick();
        wchar_t s[40]=L"null";
        if (key) guidText(*key,s);
        Guard g;
        ++buttons;
        fprintf(logFile,"%lld RTS Button%s cid=%lu guid=%ls\n",t,event,ULONG(id),s);
        return S_OK;
    }
public:
    ComPtr<IUnknown> ftm;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** out) override {
        if (!out) return E_POINTER;
        *out=nullptr;
        if (id==IID_IMarshal && ftm) return ftm->QueryInterface(id,out);
        if (id!=IID_IUnknown && id!=__uuidof(IStylusPlugin) && id!=__uuidof(IStylusSyncPlugin)) return E_NOINTERFACE;
        *out=static_cast<IStylusSyncPlugin*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs); }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG n=InterlockedDecrement(&refs);
        if (!n) delete this;
        return n;
    }
#define CB(name,...) HRESULT STDMETHODCALLTYPE name(__VA_ARGS__) override
    CB(DataInterest,RealTimeStylusDataInterest* d) {
        *d=RealTimeStylusDataInterest(RTSDI_StylusDown|RTSDI_StylusUp|RTSDI_Packets|
            RTSDI_StylusButtonDown|RTSDI_StylusButtonUp|RTSDI_Error|RTSDI_RealTimeStylusEnabled);
        return S_OK;
    }
    CB(RealTimeStylusEnabled,IRealTimeStylus* r,ULONG n,const TABLET_CONTEXT_ID* ids) {
        for (ULONG i=0;ids && i<n;++i) describe(r,ids[i]);
        return S_OK;
    }
    CB(StylusDown,IRealTimeStylus* r,const StylusInfo* i,ULONG n,LONG* p,LONG**) { return packet(r,i,"Down",1,n,p); }
    CB(StylusUp,IRealTimeStylus* r,const StylusInfo* i,ULONG n,LONG* p,LONG**) { return packet(r,i,"Up",1,n,p); }
    CB(Packets,IRealTimeStylus* r,const StylusInfo* i,ULONG n,ULONG len,LONG* p,ULONG*,LONG**) { return packet(r,i,"Move",n,len,p); }
    CB(StylusButtonDown,IRealTimeStylus*,STYLUS_ID id,const GUID* k,POINT*) { return button(id,k,"Down"); }
    CB(StylusButtonUp,IRealTimeStylus*,STYLUS_ID id,const GUID* k,POINT*) { return button(id,k,"Up"); }
    CB(Error,IRealTimeStylus*,IStylusPlugin*,RealTimeStylusDataInterest d,HRESULT hr,LONG_PTR*) {
        Guard g;
        fprintf(logFile,"%lld Error event=%d hr=%08lX\n",tick(),int(d),hr);
        return S_OK;
    }
    CB(RealTimeStylusDisabled,IRealTimeStylus*,ULONG,const TABLET_CONTEXT_ID*) { return S_OK; }
    CB(StylusInRange,IRealTimeStylus*,TABLET_CONTEXT_ID,STYLUS_ID) { return S_OK; }
    CB(StylusOutOfRange,IRealTimeStylus*,TABLET_CONTEXT_ID,STYLUS_ID) { return S_OK; }
    CB(InAirPackets,IRealTimeStylus*,const StylusInfo*,ULONG,ULONG,LONG*,ULONG*,LONG**) { return S_OK; }
    CB(CustomStylusDataAdded,IRealTimeStylus*,const GUID*,ULONG,const BYTE*) { return S_OK; }
    CB(SystemEvent,IRealTimeStylus*,TABLET_CONTEXT_ID,STYLUS_ID,SYSTEM_EVENT,SYSTEM_EVENT_DATA) { return S_OK; }
    CB(TabletAdded,IRealTimeStylus*,IInkTablet*) { return S_OK; }
    CB(TabletRemoved,IRealTimeStylus*,LONG) { return S_OK; }
    CB(UpdateMapping,IRealTimeStylus*) { return S_OK; }
#undef CB
};

static LRESULT CALLBACK proc(HWND h,UINT m,WPARAM w,LPARAM p) {
    RECT rc;
    GetClientRect(h,&rc);
    switch (m) {
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_LBUTTONUP: case WM_RBUTTONUP: case WM_MOUSEMOVE: {
        if (m==WM_MOUSEMOVE && !(w&(MK_LBUTTON|MK_RBUTTON))) break;
        auto t=tick();
        Guard g;
        int x=short(LOWORD(p)),y=short(HIWORD(p));
        fprintf(logFile,"%lld WM %s x=%d y=%d zone=%c flags=%08lX msgtime=%ld extra=%p\n",t,
            m==WM_LBUTTONDOWN?"LDown":m==WM_RBUTTONDOWN?"RDown":m==WM_LBUTTONUP?"LUp":m==WM_RBUTTONUP?"RUp":"Move",
            x,y,y<90||y>=rc.bottom-65?'-':x<rc.right/2?'L':'R',ULONG(w),GetMessageTime(),(void*)GetMessageExtraInfo());
        break;
    }
    case WM_TIMER: {
        Guard g;
        fflush(logFile);
        InvalidateRect(h,nullptr,FALSE);
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc=BeginPaint(h,&ps);
        FillRect(dc,&rc,GetSysColorBrush(COLOR_WINDOW));
        auto old=SelectObject(dc,GetStockObject(DEFAULT_GUI_FONT));
        SetBkMode(dc,TRANSPARENT);
        wchar_t line[256];
        {
            Guard g;
            swprintf_s(line,L"RTS Down  %ld     按钮回调  %ld     %s",downs,buttons,ferror(logFile)?L"日志写入失败":last);
        }
        TextOutW(dc,16,16,line,int(wcslen(line)));
        RECT help{16,48,rc.right,90};
        DrawTextW(dc,L"请在对应区域内按住并拖动，松开后再换区。关闭窗口自动保存日志。",-1,&help,DT_LEFT);
        for (int i=0;i<2;++i) {
            RECT zone{i*rc.right/2+3,90,(i+1)*rc.right/2-3,rc.bottom-65};
            HBRUSH brush=CreateSolidBrush(i?RGB(255,235,209):RGB(211,236,255));
            FillRect(dc,&zone,brush);
            DeleteObject(brush);
            DrawTextW(dc,i?L"右键拖动  R":L"左键拖动  L",-1,&zone,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
        }
        RECT footer{12,rc.bottom-55,rc.right-12,rc.bottom};
        DrawTextW(dc,path,-1,&footer,DT_WORDBREAK|DT_NOPREFIX);
        SelectObject(dc,old);
        EndPaint(h,&ps);
        return 0;
    }
    case WM_CLOSE: PostQuitMessage(0); return 0;
    case WM_CONTEXTMENU: return 0;
    }
    return DefWindowProcW(h,m,w,p);
}

static int run(HINSTANCE instance) {
    WNDCLASSW wc{};
    wc.hInstance=instance;
    wc.lpfnWndProc=proc;
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    wc.lpszClassName=L"RtsMouseProbe";
    RegisterClassW(&wc);
    HWND h=CreateWindowW(wc.lpszClassName,L"RTS 鼠标数据包对照",WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT,CW_USEDEFAULT,840,500,nullptr,nullptr,instance,nullptr);
    if (!h) return 2;
    ComPtr<IRealTimeStylus> r;
    ComPtr<Probe> plugin;
    plugin.Attach(new Probe);
    HRESULT hr=CoCreateFreeThreadedMarshaler(plugin.Get(),&plugin->ftm);
    if (SUCCEEDED(hr)) hr=CoCreateInstance(__uuidof(RealTimeStylus),nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&r));
    if (SUCCEEDED(hr)) hr=r->put_HWND(reinterpret_cast<HANDLE_PTR>(h));
    if (SUCCEEDED(hr)) hr=r->SetAllTabletsMode(TRUE);
    GUID props[]={GUID_PACKETPROPERTY_GUID_X,GUID_PACKETPROPERTY_GUID_Y,GUID_PACKETPROPERTY_GUID_PACKET_STATUS,GUID_PACKETPROPERTY_GUID_NORMAL_PRESSURE};
    if (SUCCEEDED(hr)) {
        HRESULT requested=r->SetDesiredPacketDescription(_countof(props),props);
        fprintf(logFile,"desired=%08lX (default on failure)\n",requested);
        hr=r->AddStylusSyncPlugin(0,plugin.Get());
    }
    const bool added=SUCCEEDED(hr);
    if (added) hr=r->put_Enabled(TRUE);
    if (SUCCEEDED(hr)) {
        SetTimer(h,1,200,nullptr);
        ShowWindow(h,SW_SHOW);
        MSG msg{};
        while (GetMessageW(&msg,nullptr,0,0)>0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    } else {
        wchar_t error[400];
        swprintf_s(error,L"RTS 初始化失败 0x%08lX\n%s",hr,path);
        fprintf(logFile,"startup=%08lX\n",hr);
        MessageBoxW(h,error,L"RTS",MB_ICONERROR);
    }
    if (added) {
        r->put_Enabled(FALSE);
        ComPtr<IStylusSyncPlugin> removed;
        r->RemoveStylusSyncPlugin(0,&removed);
    }
    DestroyWindow(h);
    return FAILED(hr)?3:0;
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR args,int) {
    if (!wcscmp(args,L"--self-test")) {
        if (tmpfile_s(&logFile)) return 10;
        LONG values[]={10,20,1,30,40,9};
        raw(values,2,6,2);
        raw(values,1,3,-1);
        rewind(logFile);
        char buf[256]{};
        fread(buf,1,sizeof(buf)-1,logFile);
        fclose(logFile);
        return strcmp(buf," [0] status=0x00000001 10 20 1 [1] status=0x00000009 30 40 9\n [0] 10 20 1\n")?11:0;
    }
    wchar_t dir[MAX_PATH]{};
    GetModuleFileNameW(nullptr,dir,MAX_PATH);
    auto slash=wcsrchr(dir,L'\\');
    if (!slash) return 1;
    slash[1]=0;
    SYSTEMTIME s;
    GetLocalTime(&s);
    if (swprintf_s(path,L"%sRTS-%04u%02u%02u-%02u%02u%02u-%lu.log",dir,s.wYear,s.wMonth,s.wDay,s.wHour,s.wMinute,s.wSecond,GetCurrentProcessId())<0 ||
        _wfopen_s(&logFile,path,L"wx")) {
        MessageBoxW(nullptr,L"无法创建日志，请将程序移到可写的短路径目录。",L"RTS",MB_ICONERROR);
        return 1;
    }
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    fprintf(logFile,"qpcHz=%lld swap=%d\n",freq.QuadPart,GetSystemMetrics(SM_SWAPBUTTON));
    if (FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED))) return 2;
    int result=run(instance);
    CoUninitialize();
    fclose(logFile);
    return result;
}

# Microsoft Q&A 求助帖（英文）

建议标签：Windows API - Win32、Windows development。提交前把 `<!-- -->` 占位替换掉。帖内的最小复现源码与 `ResTest/TouchContactProbe` 的完整采集 demo 是两份代码：前者只为提问而写，已用 cl /W4 /WX 在 ARM64、x64、x86 编译通过。上一版（无启动参数）已在 Surface Pro 11 上运行：RTS 正常出包，同窗口没有任何触摸 WM_POINTER 输出；完整 demo 日志 touch-20261126-155628-12464.log 显示同窗口只收到 WM_POINTERCAPTURECHANGED。当前版本（加入 `pointer` 参数与逐条 Pointer 消息打印）已在 Surface Pro 11（200%）上两种模式各跑一次：RTS 模式 5 次接触共 134 个 RTS 包，Pointer 消息只有 5 条 capture_changed（各在一次 RTS up 之后），没有 down/update/up；pointer 模式 5 次接触均有 rcContactRaw。A 宽度与 Pointer 宽度同为 128 px 档位，逐接触面积中位数 A/P=1.11、B/P=2.14（两轮独立按压），与帖内表格一致。

发帖被拒（“special characters we can't process”）时的处理：英文正文已改为纯 ASCII（× 改为 * 或 x，– 改为 -）。若仍被拒，多半是站点防火墙拦截了代码块里的 #include <...>、#pragma 或 printf 格式串：删掉正文的 cpp 代码块，改为上传附件 rts_contact_repro.cpp.txt（Q&A 允许 TXT，≤3 MB），并把“Minimal repro”一节的说明改成 The full source is attached as rts_contact_repro.cpp.txt.

---

**Title:** RealTimeStylus touch contact width and height use different units on different touch screens

**Body:**

I'm building a native Win32 ink application that uses the RealTimeStylus (RTS) COM API (`IRealTimeStylus` + `IStylusSyncPlugin`, `MultiTouchEnabled = TRUE`, `SetAllTabletsMode(TRUE)`). We also support Windows 7, so we need the touch contact size from RTS itself, without relying on the WM_POINTER APIs.

I request `GUID_PACKETPROPERTY_GUID_WIDTH` and `GUID_PACKETPROPERTY_GUID_HEIGHT` in the packet description. The values arrive, but I can't find a documented way to convert them to pixels. On two devices, the same conversion is off by a factor of about 8 in area on one device and about 40 on the other. Each device needs a different formula.

I use the `rcContactRaw` from `GetPointerTouchInfo` on the same machine as the pixel reference, measured in a separate run without RTS (see below). On both devices, it equals the HID Width/Height usage (read with `GetRawPointerDeviceData`) * screen pixels / X-Y logical range, to within 1 px.

### Notation

All values come from `IRealTimeStylus::GetPacketDescriptionData` and the `PROPERTY_METRICS` of each packet property.

- **S**: `pfInkToDeviceScaleX/Y` of the first tablet context (the mouse context). Packet X * S gives client pixels on both devices, as expected.
- **C**: `pfInkToDeviceScaleX/Y` of the touch context that produced the packet.
- **spanToAxis**: (X counts per cm) / (WIDTH counts per cm), from the declared `fResolution` and `Units` of each property. The same applies to Y and HEIGHT.

### Device 1: Surface Pro 11, Windows 11 ARM64, 2880x1920 display

Touch context metrics (identical at every scale factor):

| Property | Units | Resolution | Logical max |
| --- | --- | ---: | ---: |
| X | cm | 1000.29 | 27388 |
| Y | cm | 1000.44 | 18258 |
| WIDTH | cm | 1000.00 | 27388 |
| HEIGHT | cm | 1000.00 | 18258 |

The same finger touch, where HID Width = 1217 and `rcContactRaw` width = 127-128 px:

| Display scale | S | C (x) | RTS packet WIDTH | WIDTH * C |
| --- | ---: | ---: | ---: | ---: |
| 100% | 0.037795 | 0.359423 | 3386 | 1217 |
| 200% | 0.075591 | 0.718845 | 1693 | 1217 |
| 300% | 0.113386 | 1.078268 | 1129 | 1217 |

So on this device, the packet WIDTH changes with the DPI, like X/Y in ink space. `raw * spanToAxis * S` matches `rcContactRaw` at every scale (area ratio 0.995-1.010).

### Device 2: large-format display with a four-side infrared touch frame, 3840x2160, 300% scale, Windows 10 64-bit

Touch context metrics:

| Property | Units | Resolution | Logical max |
| --- | --- | ---: | ---: |
| X | cm | 377.1958 | 32767 |
| Y | cm | 657.57574 | 32767 |
| WIDTH | cm | 100 | 18950 |
| HEIGHT | cm | 100 | 10660 |

S = 0.11338583, C = (0.9675294, 1.7200525), so S/C = (0.11719, 0.06592) = (3840/32767, 2160/32767).

In one press, the RTS packet was WIDTH * HEIGHT = 1270 * 2059 (median of the stable phase). A Pointer press in the same session had HID 1189 * 1987. The RTS value is about the raw HID count; it is not scaled the way device 1 is. Here `raw * S / C`, which treats the value as X/Y logical counts, matches `rcContactRaw` (area ratio 0.98). The formula that fits device 1 gives about 40x the area, because spanToAxis is 3.77 / 6.58 on this device.

### Summary

| Formula (area / rcContactRaw area) | Surface 100% | Surface 200% | Surface 300% | IR frame 300% |
| --- | ---: | ---: | ---: | ---: |
| `raw * spanToAxis * S` | 0.997 | 1.010 | 0.995 | 40.4 |
| `raw * S / C` | 7.71 | 1.95 | 0.86 | 0.979 |
| `raw * spanToAxis * S / C` | 7.72 | 1.96 | 0.86 | 24.3 |

The declared WIDTH/HEIGHT range on device 2 (1895 * 1066 mm at 0.1 mm per count) is almost the same as the physical size that the mouse context reports for the whole screen (1900 * 1070 mm). It is very different from the X/Y range (868.7 * 498.3 mm). If the firmware really reported 0.1 mm per count, the true contact would be about 5x larger in area than `rcContactRaw`. Windows' own Pointer conversion seems to ignore the WIDTH/HEIGHT metrics and use the X/Y logical range.

### WM_POINTER is not delivered while RTS is enabled

I first tried to read `rcContactRaw` for the same contacts on the same window, to calibrate the RTS values on Windows 8 and later. On the Surface Pro 11, once RTS is enabled on the window, the window receives no WM_POINTERDOWN / WM_POINTERUPDATE / WM_POINTERUP for touch at all. It only receives one WM_POINTERCAPTURECHANGED per contact, right after the RTS `StylusUp` of that contact. Without RTS, the same window receives the normal touch WM_POINTER messages. So the comparison above uses separate runs with similar presses.

### Questions

1. In an RTS packet from a touch tablet context, which unit or coordinate space are WIDTH and HEIGHT in? Ink space (HIMETRIC, like X/Y), the digitizer logical counts of the X/Y axes, or the units declared in the WIDTH/HEIGHT `PROPERTY_METRICS`?
2. Why does the value scale with the window DPI on device 1 but not on device 2? Does this depend on the HID descriptor, the driver, or a Windows component, and can an application detect which case applies?
3. Is there a supported way to convert RTS WIDTH/HEIGHT to pixels that works for any touch device, including on Windows 7?
4. Is it by design that an HWND with RTS enabled stops receiving touch WM_POINTER messages? Is there a supported way to get both the RTS packets and the Pointer contact rectangle for the same touch contact, for example from another window or another API?

### Minimal repro

A single-file console program (Windows SDK only). Build it from a Developer Command Prompt with `cl /std:c++20 /EHsc /W4 rts_contact_repro.cpp`, run it from that console, and touch the window with one finger.

- `rts_contact_repro.exe`: enables RTS on the window. Prints the property metrics, the raw RTS WIDTH/HEIGHT of each touch packet with both candidate conversions, and every WM_POINTER message the window still receives.
- `rts_contact_repro.exe pointer`: does not create RTS. Prints the `rcContactRaw` size of each touch frame.

```cpp
// rts_contact_repro.cpp - minimal repro: RealTimeStylus touch WIDTH/HEIGHT vs. WM_POINTER rcContactRaw.
//
//   rts_contact_repro.exe          RTS mode: enables RTS on the window and prints
//                                  - the PROPERTY_METRICS of X/Y/WIDTH/HEIGHT and the scales S and C of every tablet context
//                                  - raw WIDTH/HEIGHT of each touch packet and two candidate conversions to pixels
//                                  - every WM_POINTER message the same window still receives
//   rts_contact_repro.exe pointer  Pointer mode: RTS is not created; prints the rcContactRaw size of each
//                                  touch frame (used as the pixel reference)
//
// Run both modes one after the other and press the same finger at the same spot with similar force.
//
// Build from a Visual Studio Developer Command Prompt:
//   cl /std:c++20 /EHsc /W4 rts_contact_repro.cpp
// Run it from that console and touch the window with one finger.
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <tchar.h>     // tpcshrd.h uses _T() for MICROSOFT_TABLETPENSERVICE_PROPERTY
#include <rtscom.h>
#include <tpcshrd.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "user32.lib")

namespace
{
const GUID kProps[] = {GUID_PACKETPROPERTY_GUID_X, GUID_PACKETPROPERTY_GUID_Y,
                       GUID_PACKETPROPERTY_GUID_WIDTH, GUID_PACKETPROPERTY_GUID_HEIGHT};
const char* const kNames[] = {"X", "Y", "WIDTH", "HEIGHT"};
enum { kX, kY, kW, kH, kCount };

struct Context
{
    ULONG packetSize = 0;
    int index[kCount] = {-1, -1, -1, -1};   // position of each property in a packet, -1 if absent
    PROPERTY_METRICS metrics[kCount] = {};
    float cx = 0, cy = 0;                   // C: ink-to-device scale of this context
};

double CountsPerCm(const PROPERTY_METRICS& m)
{
    if (m.Units == PROPERTY_UNITS_CENTIMETERS) return m.fResolution;
    if (m.Units == PROPERTY_UNITS_INCHES) return m.fResolution / 2.54;
    return 0;
}

class Plugin final : public IStylusSyncPlugin
{
    LONG refs_ = 1;
    IUnknown* ftm_ = nullptr;
    std::mutex mutex_;
    std::map<TABLET_CONTEXT_ID, Context> contexts_;
    float sx_ = 0, sy_ = 0;   // S: scale of the first context; packet X * S = client pixels

    void Load(IRealTimeStylus* rts)
    {
        std::lock_guard lock(mutex_);
        contexts_.clear();
        ULONG count = 0;
        TABLET_CONTEXT_ID* ids = nullptr;
        if (FAILED(rts->GetAllTabletContextIds(&count, &ids))) return;
        for (ULONG i = 0; i < count; ++i)
        {
            Context c;
            PACKET_PROPERTY* props = nullptr;
            if (FAILED(rts->GetPacketDescriptionData(ids[i], &c.cx, &c.cy, &c.packetSize, &props))) continue;
            if (i == 0) { sx_ = c.cx; sy_ = c.cy; }
            for (ULONG j = 0; j < c.packetSize; ++j)
                for (int k = 0; k < kCount; ++k)
                    if (IsEqualGUID(props[j].guid, kProps[k]))
                    {
                        c.index[k] = static_cast<int>(j);
                        c.metrics[k] = props[j].PropertyMetrics;
                    }
            CoTaskMemFree(props);
            printf("context tcid=%lu C=(%g, %g)\n", ids[i], c.cx, c.cy);
            for (int k = 0; k < kCount; ++k)
                if (c.index[k] >= 0)
                    printf("  %-6s units=%d resolution=%g logical=[%ld, %ld]\n", kNames[k], static_cast<int>(c.metrics[k].Units),
                        c.metrics[k].fResolution, c.metrics[k].nLogicalMin, c.metrics[k].nLogicalMax);
            contexts_[ids[i]] = c;
        }
        CoTaskMemFree(ids);
        printf("S=(%g, %g)\n", sx_, sy_);
    }

    void Print(const char* phase, const StylusInfo* info, ULONG count, ULONG total, const LONG* data)
    {
        std::lock_guard lock(mutex_);
        const auto it = contexts_.find(info->tcid);
        if (it == contexts_.end() || count == 0 || total / count != it->second.packetSize) return;
        const Context& c = it->second;
        // Mouse and pen contexts usually have no WIDTH/HEIGHT; only touch packets are printed.
        if (c.index[kW] < 0 || c.index[kH] < 0 || c.cx == 0 || c.cy == 0) return;
        if (CountsPerCm(c.metrics[kW]) == 0 || CountsPerCm(c.metrics[kH]) == 0) return;
        // spanToAxis: WIDTH/HEIGHT counts converted to X/Y counts using the declared resolutions.
        const double spanToAxisW = CountsPerCm(c.metrics[kX]) / CountsPerCm(c.metrics[kW]);
        const double spanToAxisH = CountsPerCm(c.metrics[kY]) / CountsPerCm(c.metrics[kH]);
        for (ULONG p = 0; p < count; ++p)
        {
            const LONG* packet = data + static_cast<size_t>(p) * c.packetSize;
            const double w = packet[c.index[kW]], h = packet[c.index[kH]];
            printf("RTS     %-6s cid=%lu raw=%.0f x %.0f   A=%.1f x %.1f px   B=%.1f x %.1f px\n", phase, info->cid, w, h,
                w * spanToAxisW * std::fabs(sx_), h * spanToAxisH * std::fabs(sy_),   // A: raw * spanToAxis * S
                w * std::fabs(sx_ / c.cx), h * std::fabs(sy_ / c.cy));                 // B: raw * S / C
        }
    }

public:
    HRESULT Init() { return CoCreateFreeThreadedMarshaler(this, &ftm_); }
    ~Plugin() { if (ftm_) ftm_->Release(); }

    // IUnknown. A sync plugin must aggregate the free-threaded marshaler.
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override
    {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (iid == __uuidof(IMarshal) && ftm_) return ftm_->QueryInterface(iid, object);
        if (iid != __uuidof(IUnknown) && iid != __uuidof(IStylusPlugin) && iid != __uuidof(IStylusSyncPlugin)) return E_NOINTERFACE;
        *object = static_cast<IStylusSyncPlugin*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs_); }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG n = InterlockedDecrement(&refs_);
        if (n == 0) delete this;
        return n;
    }

    // IStylusPlugin
    HRESULT STDMETHODCALLTYPE DataInterest(RealTimeStylusDataInterest* interest) override
    {
        *interest = static_cast<RealTimeStylusDataInterest>(RTSDI_RealTimeStylusEnabled | RTSDI_UpdateMapping |
            RTSDI_TabletAdded | RTSDI_TabletRemoved | RTSDI_StylusDown | RTSDI_StylusUp | RTSDI_Packets);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE RealTimeStylusEnabled(IRealTimeStylus* rts, ULONG, const TABLET_CONTEXT_ID*) override { Load(rts); return S_OK; }
    HRESULT STDMETHODCALLTYPE UpdateMapping(IRealTimeStylus* rts) override { Load(rts); return S_OK; }
    HRESULT STDMETHODCALLTYPE TabletAdded(IRealTimeStylus* rts, IInkTablet*) override { Load(rts); return S_OK; }
    HRESULT STDMETHODCALLTYPE TabletRemoved(IRealTimeStylus* rts, LONG) override { Load(rts); return S_OK; }
    HRESULT STDMETHODCALLTYPE StylusDown(IRealTimeStylus*, const StylusInfo* info, ULONG size, LONG* packet, LONG**) override
    {
        Print("down", info, 1, size, packet);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE StylusUp(IRealTimeStylus*, const StylusInfo* info, ULONG size, LONG* packet, LONG**) override
    {
        Print("up", info, 1, size, packet);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Packets(IRealTimeStylus*, const StylusInfo* info, ULONG count, ULONG total, LONG* packets, ULONG*, LONG**) override
    {
        Print("move", info, count, total, packets);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE RealTimeStylusDisabled(IRealTimeStylus*, ULONG, const TABLET_CONTEXT_ID*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE StylusInRange(IRealTimeStylus*, TABLET_CONTEXT_ID, STYLUS_ID) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE StylusOutOfRange(IRealTimeStylus*, TABLET_CONTEXT_ID, STYLUS_ID) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE StylusButtonDown(IRealTimeStylus*, STYLUS_ID, const GUID*, POINT*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE StylusButtonUp(IRealTimeStylus*, STYLUS_ID, const GUID*, POINT*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE InAirPackets(IRealTimeStylus*, const StylusInfo*, ULONG, ULONG, LONG*, ULONG*, LONG**) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE CustomStylusDataAdded(IRealTimeStylus*, const GUID*, ULONG, const BYTE*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SystemEvent(IRealTimeStylus*, TABLET_CONTEXT_ID, STYLUS_ID, SYSTEM_EVENT, SYSTEM_EVENT_DATA) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE Error(IRealTimeStylus*, IStylusPlugin*, RealTimeStylusDataInterest, HRESULT, LONG_PTR*) override { return S_OK; }
};

// Prints every pointer message the window receives. In RTS mode this shows which WM_POINTER messages
// still reach a window that has RTS enabled. The messages are only read and then passed to DefWindowProc.
LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    const char* name = msg == WM_POINTERDOWN ? "down" : msg == WM_POINTERUPDATE ? "update" : msg == WM_POINTERUP ? "up" : nullptr;
    if (name)
    {
        const UINT32 id = GET_POINTERID_WPARAM(wp);
        POINTER_INPUT_TYPE type{};
        POINTER_TOUCH_INFO touch{};
        UINT32 cursor = 0;
        GetPointerType(id, &type);
        GetPointerCursorId(id, &cursor);
        if (type == PT_TOUCH && GetPointerTouchInfo(id, &touch) && (touch.touchMask & TOUCH_MASK_CONTACTAREA))
            printf("POINTER %-6s id=%u cursor=%u rcContactRaw=%ld x %ld px\n", name, id, cursor,
                touch.rcContactRaw.right - touch.rcContactRaw.left, touch.rcContactRaw.bottom - touch.rcContactRaw.top);
        else
            printf("POINTER %-6s id=%u cursor=%u type=%d (no touch contact area)\n", name, id, cursor, static_cast<int>(type));
    }
    else if (msg == WM_POINTERCAPTURECHANGED)
    {
        printf("POINTER capture_changed id=%u\n", GET_POINTERID_WPARAM(wp));
    }
    else if (msg == WM_DESTROY)
    {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool Check(const char* step, HRESULT hr)
{
    if (FAILED(hr)) printf("%s failed: 0x%08lX\n", step, static_cast<unsigned long>(hr));
    return SUCCEEDED(hr);
}
}

int main(int argc, char** argv)
{
    const bool pointerMode = argc > 1 && strcmp(argv[1], "pointer") == 0;
    // Per-monitor DPI awareness, so that S, rcContactRaw and the window all use physical pixels.
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (!Check("CoInitializeEx", CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;

    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = L"RtsContactRepro";
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"RTS contact repro", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT, 1000, 700, nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd) return 1;
    printf("mode=%s window DPI=%u\n", pointerMode ? "pointer" : "rts", GetDpiForWindow(hwnd));

    IRealTimeStylus* rts = nullptr;
    IRealTimeStylus3* rts3 = nullptr;
    Plugin* plugin = new Plugin();
    bool ok = true;
    if (!pointerMode)
    {
        // Ask the tablet service for multi-touch data and turn off press-and-hold / flicks on this window.
        SetPropW(hwnd, MICROSOFT_TABLETPENSERVICE_PROPERTY,
            reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(TABLET_ENABLE_MULTITOUCHDATA | TABLET_DISABLE_PRESSANDHOLD | TABLET_DISABLE_FLICKS)));
        ok = Check("CoCreateInstance", CoCreateInstance(__uuidof(RealTimeStylus), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&rts))) &&
            Check("put_HWND", rts->put_HWND(reinterpret_cast<HANDLE_PTR>(hwnd))) &&
            Check("SetAllTabletsMode", rts->SetAllTabletsMode(TRUE)) &&
            Check("SetDesiredPacketDescription", rts->SetDesiredPacketDescription(kCount, kProps)) &&
            Check("QueryInterface(IRealTimeStylus3)", rts->QueryInterface(IID_PPV_ARGS(&rts3))) &&
            Check("put_MultiTouchEnabled", rts3->put_MultiTouchEnabled(TRUE)) &&
            Check("CoCreateFreeThreadedMarshaler", plugin->Init()) &&
            Check("AddStylusSyncPlugin", rts->AddStylusSyncPlugin(0, plugin)) &&
            Check("put_Enabled", rts->put_Enabled(TRUE));
    }

    if (ok)
    {
        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0)
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (rts)
    {
        rts->put_Enabled(FALSE);
        rts->RemoveAllStylusSyncPlugins();
        rts->Release();
    }
    if (rts3) rts3->Release();
    plugin->Release();
    CoUninitialize();
    return ok ? 0 : 1;
}
```

Thanks for any pointers to documentation or to the component that defines this behavior.

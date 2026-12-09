// 临时调查探针（第三轮）：窗口由 owner 线程创建并泵消息，另一线程调用 Mag 接口（与产品的线程分工一致）。
// 回答：跨线程能否注册回调；回调在哪个线程触发；设源返回时回调是否已完成；回调整帧与 PrintWindow 是否一致。
// 屏幕左上角两个 48px 小方块；不保存屏幕内容；约 20 秒后自动退出，另有 90 秒看门狗。
#define NOMINMAX
#include <windows.h>
#include <magnification.h>
#include <dwmapi.h>
#include <mmsystem.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <future>
#include <thread>
#include <vector>

using Clock = std::chrono::steady_clock;
static double Since(Clock::time_point a) { return std::chrono::duration<double, std::milli>(Clock::now() - a).count(); }
static double Median(std::vector<double> v) { if (v.empty()) return -1; std::sort(v.begin(), v.end()); return v[v.size() / 2]; }
static int W = 0, H = 0;
static HWND host = nullptr, child = nullptr, marker = nullptr, beacon = nullptr;
static std::atomic<COLORREF> beaconColor = RGB(1, 2, 3);
constexpr int MX = 32, MY = 32, BX = 88, BY = 32;
static const COLORREF palette[6] = { RGB(200,40,90), RGB(30,180,220), RGB(240,200,20), RGB(20,220,60), RGB(120,60,240), RGB(250,120,10) };
constexpr UINT WM_REGISTER = WM_APP + 1;

static std::atomic<int> cbCount = 0; static std::atomic<DWORD> cbThread = 0; static MAGIMAGEHEADER cbSource{}; static std::vector<unsigned char> cbBuffer;
static BOOL CALLBACK Scaling(HWND, void* source, MAGIMAGEHEADER sh, void* destination, MAGIMAGEHEADER dh, RECT, RECT, HRGN)
{
	cbSource = sh; cbThread = GetCurrentThreadId();
	const size_t bytes = static_cast<size_t>(sh.stride) * sh.height;
	if (source && bytes && bytes <= cbBuffer.size()) std::memcpy(cbBuffer.data(), static_cast<unsigned char*>(source) + sh.offset, bytes);
	if (source && destination && sh.stride == dh.stride && sh.height == dh.height && static_cast<size_t>(dh.stride) * dh.height + dh.offset <= dh.cbSize)
		std::memcpy(static_cast<unsigned char*>(destination) + dh.offset, static_cast<unsigned char*>(source) + sh.offset, bytes);
	++cbCount; return TRUE;
}
using SetCallback = BOOL(WINAPI*)(HWND, MagImageScalingCallback);
static SetCallback setCallback = nullptr;

static LRESULT CALLBACK BlockProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	if (message == WM_PAINT)
	{
		PAINTSTRUCT ps; HDC dc = BeginPaint(hwnd, &ps); RECT r; GetClientRect(hwnd, &r);
		HBRUSH brush = CreateSolidBrush(hwnd == marker ? RGB(255, 0, 255) : beaconColor.load());
		FillRect(dc, &r, brush); DeleteObject(brush); EndPaint(hwnd, &ps); return 0;
	}
	if (message == WM_ERASEBKGND) return 1;
	return DefWindowProcW(hwnd, message, wParam, lParam);
}
static LRESULT CALLBACK HostProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	if (message == WM_REGISTER) return setCallback ? setCallback(child, wParam ? &Scaling : nullptr) : FALSE;
	return DefWindowProcW(hwnd, message, wParam, lParam);
}
static void Owner(std::promise<DWORD> ready)
{
	const HINSTANCE instance = GetModuleHandleW(nullptr);
	const BOOL initialized = MagInitialize();
	WNDCLASSW wc{}; wc.hInstance = instance; wc.lpfnWndProc = BlockProc; wc.lpszClassName = L"InkeysMagThreadProbe.Block"; RegisterClassW(&wc);
	WNDCLASSW hc{}; hc.hInstance = instance; hc.lpfnWndProc = HostProc; hc.lpszClassName = L"InkeysMagThreadProbe.Host"; RegisterClassW(&hc);
	const DWORD blockEx = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED;
	marker = CreateWindowExW(blockEx, wc.lpszClassName, L"", WS_POPUP, MX - 24, MY - 24, 48, 48, nullptr, nullptr, instance, nullptr);
	beacon = CreateWindowExW(blockEx, wc.lpszClassName, L"", WS_POPUP, BX - 24, BY - 24, 48, 48, nullptr, nullptr, instance, nullptr);
	SetLayeredWindowAttributes(marker, 0, 255, LWA_ALPHA); SetLayeredWindowAttributes(beacon, 0, 255, LWA_ALPHA);
	host = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT, hc.lpszClassName, L"", WS_POPUP | WS_CLIPCHILDREN, 0, 0, W, H - 1, nullptr, nullptr, instance, nullptr);
	SetLayeredWindowAttributes(host, 0, 0, LWA_ALPHA);
	child = CreateWindowExW(0, WC_MAGNIFIER, L"", WS_CHILD | WS_VISIBLE, 0, 0, W, H - 1, host, nullptr, instance, nullptr);
	MAGTRANSFORM m{}; m.v[0][0] = 1; m.v[1][1] = 1; m.v[2][2] = 1; MagSetWindowTransform(child, &m);
	ShowWindow(marker, SW_SHOWNOACTIVATE); ShowWindow(beacon, SW_SHOWNOACTIVATE); ShowWindow(host, SW_SHOWNOACTIVATE);
	std::printf("owner tid=%lu MagInitialize=%d windows=%d\n", GetCurrentThreadId(), initialized, marker && beacon && host && child);
	ready.set_value(GetCurrentThreadId());
	MSG message; while (GetMessageW(&message, nullptr, 0, 0) > 0) { TranslateMessage(&message); DispatchMessageW(&message); }
	DestroyWindow(host); DestroyWindow(marker); DestroyWindow(beacon);
	std::printf("MagUninitialize=%d\n", MagUninitialize());
}
static void SetBeacon(int i) { beaconColor = palette[i % 6]; InvalidateRect(beacon, nullptr, FALSE); UpdateWindow(beacon); DwmFlush(); DwmFlush(); }
static bool Near(const unsigned char* p, COLORREF c) { return std::abs(p[2] - GetRValue(c)) <= 14 && std::abs(p[1] - GetGValue(c)) <= 14 && std::abs(p[0] - GetBValue(c)) <= 14; }
static void SubmitFilter() { HWND list[2] = { host, marker }; MagSetWindowFilterList(child, MW_FILTERMODE_EXCLUDE, 2, list); }

int main()
{
	std::thread([] { Sleep(90000); std::printf("WATCHDOG exit\n"); ExitProcess(9); }).detach();
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2); timeBeginPeriod(1);
	W = GetSystemMetrics(SM_CXSCREEN); H = GetSystemMetrics(SM_CYSCREEN);
	cbBuffer.resize(static_cast<size_t>(W) * H * 4 + 4096);
	std::promise<DWORD> ready; auto future = ready.get_future(); std::thread owner(Owner, std::move(ready)); const DWORD ownerThread = future.get();
	setCallback = reinterpret_cast<SetCallback>(GetProcAddress(GetModuleHandleW(L"Magnification.dll"), "MagSetImageScalingCallback"));
	std::printf("screen=%dx%d worker tid=%lu export=%d\n", W, H, GetCurrentThreadId(), setCallback != nullptr);
	const RECT full{ 0, 0, W, H - 1 };
	SubmitFilter(); MagSetWindowSource(child, full); Sleep(900);

	// DIB 供 PrintWindow 对照
	BITMAPINFO info{}; info.bmiHeader.biSize = sizeof(info.bmiHeader); info.bmiHeader.biWidth = W; info.bmiHeader.biHeight = -H; info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32;
	HDC screen = GetDC(nullptr); HDC dc = CreateCompatibleDC(screen); ReleaseDC(nullptr, screen); void* bits = nullptr;
	HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0); SelectObject(dc, bitmap);

	for (int mode = 0; mode < 2; ++mode)
	{
		// mode 0：工作线程直接注册（跨线程）；mode 1：投递给 owner 线程注册。
		const BOOL registered = mode == 0 ? (setCallback ? setCallback(child, &Scaling) : FALSE) : static_cast<BOOL>(SendMessageW(host, WM_REGISTER, 1, 0));
		std::printf("== register %s: result=%d error=%lu\n", mode == 0 ? "from worker thread" : "on owner thread", registered, registered ? 0 : GetLastError());
		int n = 0, sync = 0, late = 0, never = 0, fresh = 0, excluded = 0, onOwner = 0; std::vector<double> setMs;
		for (int i = 0; i < 16; ++i)
		{
			SetBeacon(i); SubmitFilter();
			const int c0 = cbCount; const auto a = Clock::now();
			MagSetWindowSource(child, full); const double ms = Since(a); const int c1 = cbCount;
			int c2 = c1; if (c1 == c0) { Sleep(50); c2 = cbCount; }
			if (i < 3) continue;
			++n; setMs.push_back(ms);
			if (c1 > c0) ++sync; else if (c2 > c0) ++late; else { ++never; continue; }
			onOwner += cbThread == ownerThread;
			const unsigned char* base = cbBuffer.data(); const size_t pitch = cbSource.stride;
			fresh += Near(base + BY * pitch + BX * 4, beaconColor); excluded += !Near(base + MY * pitch + MX * 4, RGB(255, 0, 255));
		}
		std::printf("   setSource median=%.2f ms | callback done when setSource returns=%d, late=%d, never=%d of %d | on owner thread=%d | fresh=%d excluded=%d\n",
			Median(setMs), sync, late, never, n, onOwner, fresh, excluded);
		if (sync + late > 0)
		{
			const auto begin = Clock::now(); const int c0 = cbCount; int calls = 0;
			while (Since(begin) < 3000) { SubmitFilter(); MagSetWindowSource(child, full); ++calls; }
			std::printf("   throughput: %.1f calls/s, %.1f callbacks/s\n", calls / 3.0, (cbCount - c0) / 3.0);
			// 整帧对照：回调图与紧接着的 PrintWindow 图逐像素比较（屏幕可能在两次之间变化，报告不同像素数）。
			for (int k = 0; k < 4; ++k)
			{
				SubmitFilter(); MagSetWindowSource(child, full);
				std::vector<unsigned char> snapshot(cbBuffer.begin(), cbBuffer.begin() + static_cast<size_t>(cbSource.stride) * cbSource.height);
				PrintWindow(child, dc, PW_RENDERFULLCONTENT); GdiFlush();
				size_t different = 0, largest = 0; const auto* pw = static_cast<const unsigned char*>(bits);
				for (UINT y = 0; y < cbSource.height; ++y) for (UINT x = 0; x < cbSource.width; ++x)
				{
					const unsigned char* p = snapshot.data() + static_cast<size_t>(y) * cbSource.stride + x * 4; const unsigned char* q = pw + (static_cast<size_t>(y) * W + x) * 4;
					const size_t d = static_cast<size_t>(std::max({ std::abs(p[0] - q[0]), std::abs(p[1] - q[1]), std::abs(p[2] - q[2]) }));
					if (d) ++different; largest = std::max(largest, d);
				}
				std::printf("   full-frame vs PrintWindow #%d: different=%zu of %u (%.4f%%) maxChannelDiff=%zu\n", k, different, cbSource.width * cbSource.height,
					100.0 * different / (static_cast<double>(cbSource.width) * cbSource.height), largest);
			}
		}
		const BOOL cleared = mode == 0 ? (setCallback ? setCallback(child, nullptr) : FALSE) : static_cast<BOOL>(SendMessageW(host, WM_REGISTER, 0, 0));
		const int c0 = cbCount; SubmitFilter(); MagSetWindowSource(child, full); Sleep(50);
		std::printf("   unregister=%d, callbacks after unregister=%d\n", cleared, cbCount - c0);
	}
	PostThreadMessageW(ownerThread, WM_QUIT, 0, 0); owner.join();
	std::printf("done\n");
	return 0;
}

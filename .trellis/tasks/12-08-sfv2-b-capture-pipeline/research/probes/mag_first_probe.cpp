// 临时调查探针（B 第 0 步）：采集线程按给定节拍设源时，Mag 窗口所属线程的消息被拖延多久。
// 窗口由 owner 线程创建并泵消息；采集线程登记缩放回调并按节拍调用 MagSetWindowSource（与产品的线程分工一致）；
// 另一线程每 5 ms 向 Host 窗口投递一条带时间戳的消息，窗口过程里算“投递到处理”的延迟。
// 屏幕左上角一个 48px 小方块；不保存屏幕内容；约 30 秒后自动退出，另有 90 秒看门狗。
#define NOMINMAX
#include <windows.h>
#include <magnification.h>
#include <mmsystem.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <future>
#include <mutex>
#include <thread>
#include <vector>

using Clock = std::chrono::steady_clock;
static double Since(Clock::time_point a) { return std::chrono::duration<double, std::milli>(Clock::now() - a).count(); }
static double Quantile(std::vector<double> v, double q) { if (v.empty()) return -1; std::sort(v.begin(), v.end()); return v[static_cast<size_t>(q * (v.size() - 1))]; }
static int W = 0, H = 0, CW = 0, CH = 0; static float scale = 1; static MAGIMAGEHEADER cbHeader{};
static HWND host = nullptr, child = nullptr, marker = nullptr;
constexpr UINT WM_PING = WM_APP + 2;
static LARGE_INTEGER frequency{};
static std::mutex latencyMutex; static std::vector<double> latencies;

static std::atomic<int> cbCount = 0; static std::vector<unsigned char> cbBuffer; static std::atomic<double> cbCopyMs = 0;
static HWND cbWindow = nullptr; static GUID cbFormat{}; static MAGIMAGEHEADER cbDest{};
static BOOL CALLBACK Scaling(HWND window, void* source, MAGIMAGEHEADER sh, void* destination, MAGIMAGEHEADER dh, RECT, RECT, HRGN)
{
	cbWindow = window; cbFormat = sh.format; cbDest = dh;
	const auto begin = Clock::now(); cbHeader = sh;
	const size_t bytes = static_cast<size_t>(sh.stride) * sh.height;
	if (source && bytes && bytes <= cbBuffer.size()) std::memcpy(cbBuffer.data(), static_cast<unsigned char*>(source) + sh.offset, bytes);
	if (source && destination && sh.stride == dh.stride && sh.height == dh.height && static_cast<size_t>(dh.stride) * dh.height + dh.offset <= dh.cbSize)
		std::memcpy(static_cast<unsigned char*>(destination) + dh.offset, static_cast<unsigned char*>(source) + sh.offset, bytes);
	cbCopyMs = Since(begin); ++cbCount; return TRUE;
}
using SetCallback = BOOL(WINAPI*)(HWND, MagImageScalingCallback);

static LRESULT CALLBACK BlockProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	if (message == WM_PAINT)
	{
		PAINTSTRUCT ps; HDC dc = BeginPaint(hwnd, &ps); RECT r; GetClientRect(hwnd, &r);
		HBRUSH brush = CreateSolidBrush(RGB(255, 0, 255)); FillRect(dc, &r, brush); DeleteObject(brush); EndPaint(hwnd, &ps); return 0;
	}
	if (message == WM_ERASEBKGND) return 1;
	return DefWindowProcW(hwnd, message, wParam, lParam);
}
static LRESULT CALLBACK HostProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	if (message == WM_PING)
	{
		LARGE_INTEGER now; QueryPerformanceCounter(&now);
		const double ms = static_cast<double>(now.QuadPart - static_cast<LONGLONG>(lParam)) * 1000.0 / frequency.QuadPart;
		std::lock_guard lock(latencyMutex); latencies.push_back(ms); return 0;
	}
	return DefWindowProcW(hwnd, message, wParam, lParam);
}
static void Owner(std::promise<DWORD> ready)
{
	const HINSTANCE instance = GetModuleHandleW(nullptr);
	const BOOL initialized = MagInitialize();
	WNDCLASSW wc{}; wc.hInstance = instance; wc.lpfnWndProc = BlockProc; wc.lpszClassName = L"InkeysMagLatencyProbe.Block"; RegisterClassW(&wc);
	WNDCLASSW hc{}; hc.hInstance = instance; hc.lpfnWndProc = HostProc; hc.lpszClassName = L"InkeysMagLatencyProbe.Host"; RegisterClassW(&hc);
	const DWORD blockEx = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED;
	marker = CreateWindowExW(blockEx, wc.lpszClassName, L"", WS_POPUP, 8, 8, 48, 48, nullptr, nullptr, instance, nullptr);
	SetLayeredWindowAttributes(marker, 0, 255, LWA_ALPHA);
	host = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT, hc.lpszClassName, L"", WS_POPUP | WS_CLIPCHILDREN, 0, 0, W, H - 1, nullptr, nullptr, instance, nullptr);
	SetLayeredWindowAttributes(host, 0, 0, LWA_ALPHA);
	child = CreateWindowExW(0, WC_MAGNIFIER, L"", WS_CHILD | WS_VISIBLE, 0, 0, W, H - 1, host, nullptr, instance, nullptr);
	ShowWindow(marker, SW_SHOWNOACTIVATE);
	std::printf("owner tid=%lu MagInitialize=%d windows=%d\n", GetCurrentThreadId(), initialized, marker && host && child);
	ready.set_value(GetCurrentThreadId());
	MSG message; while (GetMessageW(&message, nullptr, 0, 0) > 0) { TranslateMessage(&message); DispatchMessageW(&message); }
	DestroyWindow(host); DestroyWindow(marker);
	std::printf("MagUninitialize=%d\n", MagUninitialize());
}
static void SubmitFilter() { HWND list[2] = { host, marker }; MagSetWindowFilterList(child, MW_FILTERMODE_EXCLUDE, 2, list); }

int main(int argc, char** argv)
{
	if (argc > 1) scale = static_cast<float>(std::atof(argv[1]));
	std::thread([] { Sleep(90000); std::printf("WATCHDOG exit\n"); ExitProcess(9); }).detach();
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2); timeBeginPeriod(1);
	QueryPerformanceFrequency(&frequency);
	W = GetSystemMetrics(SM_CXSCREEN); H = GetSystemMetrics(SM_CYSCREEN);
	CW = static_cast<int>(W * scale); CH = static_cast<int>((H - 1) * scale);
	// 锁屏时输入桌面不是 Default，Mag 取不到正常画面；打印出来供判断结果是否可信。
	wchar_t desktopName[64] = L"(open failed)";
	if (HDESK desktop = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS)) { DWORD needed = 0; GetUserObjectInformationW(desktop, UOI_NAME, desktopName, sizeof(desktopName), &needed); CloseDesktop(desktop); }
	DEVMODEW mode{}; mode.dmSize = sizeof(mode); EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode);
	std::printf("screen=%dx%d refresh=%lu input_desktop=%ls\n", W, H, mode.dmDisplayFrequency, desktopName);
	cbBuffer.resize(static_cast<size_t>(W) * H * 4 + 4096);
	std::promise<DWORD> ready; auto future = ready.get_future(); std::thread owner(Owner, std::move(ready)); const DWORD ownerThread = future.get();
	const auto setCallback = reinterpret_cast<SetCallback>(GetProcAddress(GetModuleHandleW(L"Magnification.dll"), "MagSetImageScalingCallback"));
	const RECT full{ 0, 0, W, H - 1 };
	// 参数 2：首次设源前的等待毫秒数；参数 3：两次设源之间的等待毫秒数。
	const int before = argc > 2 ? std::atoi(argv[2]) : 0, between = argc > 3 ? std::atoi(argv[3]) : 30;
	const auto begin = Clock::now();
	ShowWindow(host, SW_SHOWNOACTIVATE);
	const BOOL registered = setCallback ? setCallback(child, &Scaling) : FALSE;
	RECT source = full;
	if (scale != 1)
	{
		SetWindowPos(child, nullptr, 0, 0, CW, CH, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
		MAGTRANSFORM m{}; m.v[0][0] = scale; m.v[1][1] = scale; m.v[2][2] = 1; MagSetWindowTransform(child, &m);
		source = { 0, 0, static_cast<LONG>(CW / scale), static_cast<LONG>(CH / scale) };
	}
	std::printf("register=%d scale=%.2f child=%dx%d prepared_ms=%.1f wait_before=%d between=%d\n", registered, scale, CW, CH, Since(begin), before, between);
	if (before) Sleep(before);
	SubmitFilter();
	for (int round = 1; round <= 12; ++round)
	{
		const int c0 = cbCount; const auto call = Clock::now();
		const BOOL ok = MagSetWindowSource(child, source);
		const double took = Since(call); const int sync = cbCount - c0;
		if (between) Sleep(between);
		std::printf("round=%d t=%.0fms set_ok=%d set_ms=%.1f callbacks_during_call=%d callbacks_after_wait=%d header=%ux%u\n", round, Since(begin), ok, took, sync, cbCount - c0, cbHeader.width, cbHeader.height);
	}
	std::printf("callback hwnd_is_child=%d hwnd_is_host=%d format=%08lx-%04x-%04x-%02x%02x stride=%u offset=%u cb=%llu dest=%ux%u stride=%u same_format=%d\n", cbWindow == child, cbWindow == host, cbFormat.Data1, cbFormat.Data2, cbFormat.Data3, cbFormat.Data4[0], cbFormat.Data4[1], cbHeader.stride, cbHeader.offset, static_cast<unsigned long long>(cbHeader.cbSize), cbDest.width, cbDest.height, cbDest.stride, IsEqualGUID(cbFormat, cbDest.format));
	{
		wchar_t name[128] = L"";
		GetClassNameW(cbWindow, name, 128);
		DWORD pid = 0; const DWORD tid = GetWindowThreadProcessId(cbWindow, &pid);
		std::printf("callback hwnd=%p child=%p host=%p is_window=%d parent_is_child=%d is_child_of_child=%d is_child_of_host=%d class=%ls same_process=%d owner_thread=%d\n",
			static_cast<void*>(cbWindow), static_cast<void*>(child), static_cast<void*>(host), IsWindow(cbWindow), GetParent(cbWindow) == child, IsChild(child, cbWindow), IsChild(host, cbWindow),
			name, pid == GetCurrentProcessId(), tid == ownerThread);
	}
	if (setCallback) setCallback(child, nullptr);
	PostThreadMessageW(ownerThread, WM_QUIT, 0, 0); owner.join();
	std::printf("done\n");
	return 0;
}

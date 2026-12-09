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
static BOOL CALLBACK Scaling(HWND, void* source, MAGIMAGEHEADER sh, void* destination, MAGIMAGEHEADER dh, RECT, RECT, HRGN)
{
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
	host = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT, hc.lpszClassName, L"", WS_POPUP | WS_CLIPCHILDREN, 0, 0, CW, CH, nullptr, nullptr, instance, nullptr);
	SetLayeredWindowAttributes(host, 0, 0, LWA_ALPHA);
	child = CreateWindowExW(0, WC_MAGNIFIER, L"", WS_CHILD | WS_VISIBLE, 0, 0, CW, CH, host, nullptr, instance, nullptr);
	MAGTRANSFORM m{}; m.v[0][0] = scale; m.v[1][1] = scale; m.v[2][2] = 1; MagSetWindowTransform(child, &m);
	ShowWindow(marker, SW_SHOWNOACTIVATE); ShowWindow(host, SW_SHOWNOACTIVATE);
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
	SubmitFilter(); MagSetWindowSource(child, full); Sleep(900);
	const BOOL registered = setCallback ? setCallback(child, &Scaling) : FALSE;
	std::printf("export=%d register=%d scale=%.2f child=%dx%d\n", setCallback != nullptr, registered, scale, CW, CH);

	std::atomic<bool> pinging = true;
	std::thread pinger([&] {
		while (pinging) { LARGE_INTEGER now; QueryPerformanceCounter(&now); PostMessageW(host, WM_PING, 0, static_cast<LPARAM>(now.QuadPart)); Sleep(5); }
	});
	// 0 表示不采集（基线）；-1 表示只留 4 ms 最小空隙、尽量快。
	for (const int hz : { 0, 30, 45, 60, -1 })
	{
		Sleep(200); { std::lock_guard lock(latencyMutex); latencies.clear(); }
		std::vector<double> setMs, copyMs; int failures = 0; const int c0 = cbCount; const auto begin = Clock::now();
		const double period = hz > 0 ? 1000.0 / hz : 0; double next = 0;
		while (Since(begin) < 5000)
		{
			if (hz == 0) { Sleep(50); continue; }
			const auto a = Clock::now(); SubmitFilter();
			if (!MagSetWindowSource(child, full)) ++failures;
			setMs.push_back(Since(a)); copyMs.push_back(cbCopyMs);
			// 节拍：下一轮不早于周期点，且距上一轮结束不少于 4 ms。
			next = std::max(next + period, Since(begin) + 4.0);
			while (Since(begin) < next) { const double remaining = next - Since(begin); if (remaining > 1.5) Sleep(static_cast<DWORD>(remaining - 1)); else YieldProcessor(); }
		}
		const double seconds = Since(begin) / 1000.0;
		Sleep(100); std::vector<double> sample; { std::lock_guard lock(latencyMutex); sample = latencies; }
		std::printf("rate=%s%d calls/s=%.1f callbacks/s=%.1f failures=%d set_p50=%.2f set_p95=%.2f copy_p50=%.2f | pings=%zu latency_p50=%.2f p95=%.2f p99=%.2f max=%.2f ms\n",
			hz < 0 ? "max" : "", hz < 0 ? 0 : hz, setMs.size() / seconds, (cbCount - c0) / seconds, failures, Quantile(setMs, .5), Quantile(setMs, .95), Quantile(copyMs, .5),
			sample.size(), Quantile(sample, .5), Quantile(sample, .95), Quantile(sample, .99), Quantile(sample, 1.0));
	}
	pinging = false; pinger.join();
	std::printf("callback source=%ux%u stride=%u\n", cbHeader.width, cbHeader.height, cbHeader.stride);
	if (setCallback) setCallback(child, nullptr);
	PostThreadMessageW(ownerThread, WM_QUIT, 0, 0); owner.join();
	std::printf("done\n");
	return 0;
}

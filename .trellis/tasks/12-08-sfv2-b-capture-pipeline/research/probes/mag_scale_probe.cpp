// 临时调查探针（B）：Mag 倍率 0.5 的缩小图是什么滤波；Host 不缩、只缩子窗口是否同样快；恢复 1:1 是否正常。
// 屏幕左上角一个 48px 小方块；不保存屏幕内容；约 8 秒后自动退出，另有 60 秒看门狗。
#define NOMINMAX
#include <windows.h>
#include <magnification.h>
#include <mmsystem.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <future>
#include <thread>
#include <vector>

using Clock = std::chrono::steady_clock;
static double Since(Clock::time_point a) { return std::chrono::duration<double, std::milli>(Clock::now() - a).count(); }
static double Median(std::vector<double> v) { if (v.empty()) return -1; std::sort(v.begin(), v.end()); return v[v.size() / 2]; }
static int W = 0, H = 0;
static HWND host = nullptr, child = nullptr, marker = nullptr;
static std::atomic<int> cbCount = 0; static std::vector<unsigned char> cbBuffer; static MAGIMAGEHEADER cbHeader{};
static BOOL CALLBACK Scaling(HWND, void* source, MAGIMAGEHEADER sh, void* destination, MAGIMAGEHEADER dh, RECT, RECT, HRGN)
{
	cbHeader = sh;
	const size_t bytes = static_cast<size_t>(sh.stride) * sh.height;
	if (source && bytes && bytes <= cbBuffer.size()) std::memcpy(cbBuffer.data(), static_cast<unsigned char*>(source) + sh.offset, bytes);
	if (source && destination && sh.stride == dh.stride && sh.height == dh.height && static_cast<size_t>(dh.stride) * dh.height + dh.offset <= dh.cbSize)
		std::memcpy(static_cast<unsigned char*>(destination) + dh.offset, static_cast<unsigned char*>(source) + sh.offset, bytes);
	++cbCount; return TRUE;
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
static void Owner(std::promise<DWORD> ready)
{
	const HINSTANCE instance = GetModuleHandleW(nullptr);
	MagInitialize();
	WNDCLASSW wc{}; wc.hInstance = instance; wc.lpfnWndProc = BlockProc; wc.lpszClassName = L"InkeysMagScaleProbe.Block"; RegisterClassW(&wc);
	WNDCLASSW hc{}; hc.hInstance = instance; hc.lpfnWndProc = DefWindowProcW; hc.lpszClassName = L"InkeysMagScaleProbe.Host"; RegisterClassW(&hc);
	const DWORD blockEx = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED;
	marker = CreateWindowExW(blockEx, wc.lpszClassName, L"", WS_POPUP, 8, 8, 48, 48, nullptr, nullptr, instance, nullptr);
	SetLayeredWindowAttributes(marker, 0, 255, LWA_ALPHA);
	host = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT, hc.lpszClassName, L"", WS_POPUP | WS_CLIPCHILDREN, 0, 0, W, H - 1, nullptr, nullptr, instance, nullptr);
	SetLayeredWindowAttributes(host, 0, 0, LWA_ALPHA);
	child = CreateWindowExW(0, WC_MAGNIFIER, L"", WS_CHILD | WS_VISIBLE, 0, 0, W, H - 1, host, nullptr, instance, nullptr);
	MAGTRANSFORM m{}; m.v[0][0] = 1; m.v[1][1] = 1; m.v[2][2] = 1; MagSetWindowTransform(child, &m);
	ShowWindow(marker, SW_SHOWNOACTIVATE); ShowWindow(host, SW_SHOWNOACTIVATE);
	ready.set_value(GetCurrentThreadId());
	MSG message; while (GetMessageW(&message, nullptr, 0, 0) > 0) { TranslateMessage(&message); DispatchMessageW(&message); }
	DestroyWindow(host); DestroyWindow(marker); MagUninitialize();
}
static void SubmitFilter() { HWND list[2] = { host, marker }; MagSetWindowFilterList(child, MW_FILTERMODE_EXCLUDE, 2, list); }
static bool Configure(int w, int h, float scale)
{
	// 与产品一致：由非窗口所属线程改子窗口尺寸与变换。
	const BOOL sized = SetWindowPos(child, nullptr, 0, 0, w, h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOMOVE);
	MAGTRANSFORM m{}; m.v[0][0] = scale; m.v[1][1] = scale; m.v[2][2] = 1; const BOOL transformed = MagSetWindowTransform(child, &m);
	return sized && transformed;
}
static double Timing(const RECT& source, int calls = 40)
{
	std::vector<double> ms; for (int i = 0; i < calls; ++i) { SubmitFilter(); const auto a = Clock::now(); MagSetWindowSource(child, source); ms.push_back(Since(a)); Sleep(4); }
	return Median(ms);
}
static int Luma(const unsigned char* p) { return (p[2] * 54 + p[1] * 183 + p[0] * 19) >> 8; }

int main()
{
	std::thread([] { Sleep(60000); std::printf("WATCHDOG exit\n"); ExitProcess(9); }).detach();
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2); timeBeginPeriod(1);
	W = GetSystemMetrics(SM_CXSCREEN); H = GetSystemMetrics(SM_CYSCREEN);
	cbBuffer.resize(static_cast<size_t>(W) * H * 4 + 4096);
	std::promise<DWORD> ready; auto future = ready.get_future(); std::thread owner(Owner, std::move(ready)); const DWORD ownerThread = future.get();
	const auto setCallback = reinterpret_cast<SetCallback>(GetProcAddress(GetModuleHandleW(L"Magnification.dll"), "MagSetImageScalingCallback"));
	const int halfW = W / 2, halfH = (H - 1) / 2;
	const RECT full{ 0, 0, W, H - 1 }, even{ 0, 0, halfW * 2, halfH * 2 };
	SubmitFilter(); MagSetWindowSource(child, full); Sleep(900);
	std::printf("screen=%dx%d register=%d\n", W, H, setCallback ? setCallback(child, &Scaling) : 0);

	// 1:1 取一帧作基准。
	for (int i = 0; i < 3; ++i) { SubmitFilter(); MagSetWindowSource(child, full); Sleep(20); }
	std::vector<unsigned char> reference(cbBuffer.begin(), cbBuffer.begin() + static_cast<size_t>(cbHeader.stride) * cbHeader.height);
	const size_t referencePitch = cbHeader.stride; const int referenceW = cbHeader.width, referenceH = cbHeader.height;
	std::printf("1:1 source=%dx%d set_p50=%.2f ms\n", referenceW, referenceH, Timing(full));

	// 只缩子窗口，Host 保持全屏。
	const bool configured = Configure(halfW, halfH, 0.5f);
	for (int i = 0; i < 3; ++i) { SubmitFilter(); MagSetWindowSource(child, even); Sleep(20); }
	std::vector<unsigned char> half(cbBuffer.begin(), cbBuffer.begin() + static_cast<size_t>(cbHeader.stride) * cbHeader.height);
	const size_t halfPitch = cbHeader.stride; const int gotW = cbHeader.width, gotH = cbHeader.height;
	RECT client{}, source{}; GetClientRect(child, &client); MagGetWindowSource(child, &source);
	std::printf("0.5 configure=%d source=%dx%d client=%ldx%ld mag_source=%ld,%ld,%ld,%ld set_p50(child half, host full)=%.2f ms\n",
		configured, gotW, gotH, client.right, client.bottom, source.left, source.top, source.right, source.bottom, Timing(even));

	if (gotW == halfW && gotH == halfH && referenceW >= halfW * 2 && referenceH >= halfH * 2)
	{
		// 假设：2×2 均值、四种相位的最近邻。统计亮度差的均值与超过 8 的像素比例。
		const char* names[5] = { "box 2x2", "nearest(0,0)", "nearest(1,0)", "nearest(0,1)", "nearest(1,1)" };
		double sum[5]{}; long long large[5]{};
		for (int y = 0; y < halfH; ++y) for (int x = 0; x < halfW; ++x)
		{
			const unsigned char* a = reference.data() + static_cast<size_t>(2 * y) * referencePitch + static_cast<size_t>(2 * x) * 4;
			const int p00 = Luma(a), p10 = Luma(a + 4), p01 = Luma(a + referencePitch), p11 = Luma(a + referencePitch + 4);
			const int value = Luma(half.data() + static_cast<size_t>(y) * halfPitch + static_cast<size_t>(x) * 4);
			const int candidates[5] = { (p00 + p10 + p01 + p11 + 2) / 4, p00, p10, p01, p11 };
			for (int k = 0; k < 5; ++k) { const int d = std::abs(value - candidates[k]); sum[k] += d; large[k] += d > 8; }
		}
		const double pixels = static_cast<double>(halfW) * halfH;
		for (int k = 0; k < 5; ++k) std::printf("   vs %-13s mean_abs=%.3f over8=%.3f%%\n", names[k], sum[k] / pixels, 100.0 * large[k] / pixels);
		// 两次 1:1 抓取之间屏幕自身的变化量，作为噪声底。
	}
	// 恢复 1:1，确认回调重新给全尺寸图。
	const bool restored = Configure(W, H - 1, 1.0f);
	for (int i = 0; i < 3; ++i) { SubmitFilter(); MagSetWindowSource(child, full); Sleep(20); }
	size_t different = 0;
	if (cbHeader.width == static_cast<UINT>(referenceW) && cbHeader.height == static_cast<UINT>(referenceH))
		for (int y = 0; y < referenceH; ++y) for (int x = 0; x < referenceW; ++x)
			different += std::abs(Luma(cbBuffer.data() + static_cast<size_t>(y) * cbHeader.stride + static_cast<size_t>(x) * 4) - Luma(reference.data() + static_cast<size_t>(y) * referencePitch + static_cast<size_t>(x) * 4)) > 8;
	std::printf("restore=%d source=%ux%u set_p50=%.2f ms | pixels changed vs first 1:1 frame (screen noise floor)=%.3f%%\n",
		restored, cbHeader.width, cbHeader.height, Timing(full), 100.0 * different / (static_cast<double>(referenceW) * referenceH));
	if (setCallback) setCallback(child, nullptr);
	PostThreadMessageW(ownerThread, WM_QUIT, 0, 0); owner.join();
	std::printf("done\n");
	return 0;
}

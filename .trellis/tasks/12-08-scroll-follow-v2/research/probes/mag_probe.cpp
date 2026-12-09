// 临时调查探针：对同一个隐藏的 Magnification 窗口比较多种取像素方式的耗时与正确性。
// 屏幕左上角会出现两个 48px 小方块：洋红块在排除列表内（验证排除），变色块不在列表内（验证画面新鲜度）。
// 不保存任何屏幕内容，只输出计时与判定；约 1 分钟后自动退出，另有 150 秒看门狗。
#define NOMINMAX
#include <windows.h>
#include <magnification.h>
#include <dwmapi.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <mmsystem.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

using Clock = std::chrono::steady_clock;
static double Since(Clock::time_point a) { return std::chrono::duration<double, std::milli>(Clock::now() - a).count(); }
static double Median(std::vector<double> v) { if (v.empty()) return -1; std::sort(v.begin(), v.end()); return v[v.size() / 2]; }
static double P95(std::vector<double> v) { if (v.empty()) return -1; std::sort(v.begin(), v.end()); return v[static_cast<size_t>(0.95 * (v.size() - 1))]; }

static int W = 0, H = 0;
static HWND host = nullptr, child = nullptr, marker = nullptr, beacon = nullptr;
static COLORREF beaconColor = RGB(1, 2, 3);
constexpr int MX = 32, MY = 32, BX = 88, BY = 32; // 两个方块的中心（物理像素）
static const COLORREF palette[6] = { RGB(200,40,90), RGB(30,180,220), RGB(240,200,20), RGB(20,220,60), RGB(120,60,240), RGB(250,120,10) };

static LRESULT CALLBACK BeaconProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	if (message == WM_PAINT)
	{
		PAINTSTRUCT ps; HDC dc = BeginPaint(hwnd, &ps); RECT r; GetClientRect(hwnd, &r);
		HBRUSH brush = CreateSolidBrush(hwnd == marker ? RGB(255, 0, 255) : beaconColor);
		FillRect(dc, &r, brush); DeleteObject(brush); EndPaint(hwnd, &ps); return 0;
	}
	if (message == WM_ERASEBKGND) return 1;
	return DefWindowProcW(hwnd, message, wParam, lParam);
}
static void Pump(int ms)
{
	const auto begin = Clock::now(); MSG m;
	do { while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); } if (ms > 0) Sleep(1); } while (Since(begin) < ms);
}
static void SetBeacon(int i)
{
	beaconColor = palette[i % 6]; InvalidateRect(beacon, nullptr, FALSE); UpdateWindow(beacon);
	DwmFlush(); DwmFlush(); // 等两次合成，保证新颜色已在屏幕上
}
static bool Near(int r, int g, int b, COLORREF c) { return std::abs(r - GetRValue(c)) <= 14 && std::abs(g - GetGValue(c)) <= 14 && std::abs(b - GetBValue(c)) <= 14; }
struct Verdict { bool fresh = false, excluded = false, nonBlack = false; };
// base 指向首行；pitch 为每行字节数；bottomUp/rgb 用于探测回调图像的方向与通道次序。
static Verdict CheckBytes(const unsigned char* base, size_t pitch, int w, int h, double scale, bool bottomUp = false, bool rgb = false)
{
	auto at = [&](int x, int y, int& r, int& g, int& b)
	{
		x = std::clamp(static_cast<int>(x * scale), 0, w - 1); y = std::clamp(static_cast<int>(y * scale), 0, h - 1);
		if (bottomUp) y = h - 1 - y;
		const unsigned char* p = base + static_cast<size_t>(y) * pitch + static_cast<size_t>(x) * 4;
		if (rgb) { r = p[0]; g = p[1]; b = p[2]; } else { b = p[0]; g = p[1]; r = p[2]; }
	};
	Verdict v; int r, g, b;
	at(BX, BY, r, g, b); v.fresh = Near(r, g, b, beaconColor);
	at(MX, MY, r, g, b); v.excluded = !Near(r, g, b, RGB(255, 0, 255));
	long long sum = 0; for (int i = 1; i < 16; ++i) { at(static_cast<int>(w / scale) * i / 16, static_cast<int>(h / scale) * i / 16, r, g, b); sum += r + g + b; }
	v.nonBlack = sum > 0;
	return v;
}
struct Dib
{
	HDC dc = nullptr; HBITMAP bitmap = nullptr; HGDIOBJ old = nullptr; unsigned char* bits = nullptr; int w = 0, h = 0;
	void Create(int width, int height)
	{
		BITMAPINFO info{}; info.bmiHeader.biSize = sizeof(info.bmiHeader); info.bmiHeader.biWidth = width; info.bmiHeader.biHeight = -height;
		info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32; info.bmiHeader.biCompression = BI_RGB;
		HDC screen = GetDC(nullptr); dc = CreateCompatibleDC(screen); ReleaseDC(nullptr, screen);
		void* p = nullptr; bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &p, nullptr, 0); bits = static_cast<unsigned char*>(p);
		old = SelectObject(dc, bitmap); w = width; h = height;
	}
};
static Dib dib;
static void Resize(int w, int h, float scale)
{
	SetWindowPos(host, nullptr, 0, 0, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
	SetWindowPos(child, nullptr, 0, 0, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
	MAGTRANSFORM m{}; m.v[0][0] = scale; m.v[1][1] = scale; m.v[2][2] = 1.0f;
	const BOOL ok = MagSetWindowTransform(child, &m);
	std::printf("  resize window=%dx%d scale=%.2f MagSetWindowTransform=%d\n", w, h, scale, ok);
	Pump(500);
}
struct UpdateTiming { double filter = 0, source = 0, redraw = 0; };
static bool resubmitFilter = true; static std::vector<double> filterMs;
static void SubmitFilter()
{
	if (!resubmitFilter) return;
	const auto a = Clock::now(); HWND list[2] = { host, marker };
	MagSetWindowFilterList(child, MW_FILTERMODE_EXCLUDE, 2, list); filterMs.push_back(Since(a));
}
static UpdateTiming Update(RECT source, bool redraw)
{
	UpdateTiming t; SubmitFilter(); auto a = Clock::now();
	MagSetWindowSource(child, source); t.source = Since(a);
	a = Clock::now(); InvalidateRect(child, nullptr, TRUE);
	if (redraw) RedrawWindow(child, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
	t.redraw = Since(a); return t;
}
static void RunPrintWindow(const char* name, int w, int h, RECT source, double scale, int settleMs, bool redraw)
{
	std::vector<double> src, rd, pw; int fresh = 0, excluded = 0, nonBlack = 0, n = 0;
	for (int i = 0; i < 16; ++i)
	{
		SetBeacon(i);
		const auto u = Update(source, redraw);
		Pump(settleMs);
		const auto a = Clock::now();
		const BOOL printed = PrintWindow(child, dib.dc, PW_RENDERFULLCONTENT); GdiFlush();
		const double p = Since(a);
		if (i < 3) continue; // 预热
		const auto v = CheckBytes(dib.bits, static_cast<size_t>(dib.w) * 4, w, h, scale);
		++n; fresh += v.fresh; excluded += v.excluded; nonBlack += v.nonBlack && printed;
		src.push_back(u.source); rd.push_back(u.redraw); pw.push_back(p);
	}
	std::printf("[PW] %-34s setSource=%.2f redraw=%.2f printWindow=%.2f (p95 %.2f) ms | fresh=%d/%d excluded=%d/%d nonblack=%d/%d\n",
		name, Median(src), Median(rd), Median(pw), P95(pw), fresh, n, excluded, n, nonBlack, n);
}

// ---- 缩放回调 ----
static std::atomic<int> cbCount = 0; static MAGIMAGEHEADER cbSource{}, cbDest{}; static std::vector<unsigned char> cbBuffer; static double cbCopyMs = 0; static DWORD cbThread = 0;
static BOOL CALLBACK Scaling(HWND, void* source, MAGIMAGEHEADER sh, void* destination, MAGIMAGEHEADER dh, RECT, RECT, HRGN)
{
	const auto a = Clock::now(); cbSource = sh; cbDest = dh; cbThread = GetCurrentThreadId();
	const size_t bytes = static_cast<size_t>(sh.stride) * sh.height;
	if (source && bytes && bytes <= cbBuffer.size()) std::memcpy(cbBuffer.data(), static_cast<unsigned char*>(source) + sh.offset, bytes);
	cbCopyMs = Since(a);
	// 同格式直通给系统继续显示，行为与不注册回调时一致。
	if (source && destination && sh.stride == dh.stride && sh.height == dh.height && static_cast<size_t>(dh.stride) * dh.height + dh.offset <= dh.cbSize)
		std::memcpy(static_cast<unsigned char*>(destination) + dh.offset, static_cast<unsigned char*>(source) + sh.offset, bytes);
	++cbCount; return TRUE;
}
static void RunCallback(const char* name, int w, int h, RECT source, bool redraw = true, double scale = 1.0)
{
	std::vector<double> src, rd, copy; int n = 0, inSource = 0, inRedraw = 0, later = 0, best = -1; int freshBy[4] = {}, excludedBy[4] = {};
	for (int i = 0; i < 16; ++i)
	{
		SetBeacon(i);
		SubmitFilter();
		const int c0 = cbCount; auto a = Clock::now();
		MagSetWindowSource(child, source); const double s = Since(a); const int c1 = cbCount;
		a = Clock::now(); if (redraw) { InvalidateRect(child, nullptr, TRUE); RedrawWindow(child, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN); }
		const double r = Since(a); const int c2 = cbCount;
		const int c3 = cbCount; // 不再泵消息：只看调用返回时回调是否已给出像素
		if (i < 3) continue;
		++n; inSource += c1 - c0; inRedraw += c2 - c1; later += c3 - c2; src.push_back(s); rd.push_back(r); copy.push_back(cbCopyMs);
		if (c3 == c0) continue;
		for (int mode = 0; mode < 4; ++mode)
		{
			const auto v = CheckBytes(cbBuffer.data(), cbSource.stride, cbSource.width, cbSource.height, scale, (mode & 1) != 0, (mode & 2) != 0);
			freshBy[mode] += v.fresh; excludedBy[mode] += v.fresh && v.excluded;
		}
	}
	for (int mode = 0; mode < 4; ++mode) if (best < 0 || freshBy[mode] > freshBy[best]) best = mode;
	std::printf("[CB] %-34s setSource=%.2f redraw=%.2f copyInCallback=%.2f ms | callbacks: inSetSource=%d inRedraw=%d later=%d of %d | src=%ux%u stride=%u fmt=%08lX dst=%ux%u tid=%lu(main %lu)\n",
		name, Median(src), Median(rd), Median(copy), inSource, inRedraw, later, n, cbSource.width, cbSource.height, cbSource.stride, cbSource.format.Data1, cbDest.width, cbDest.height, cbThread, GetCurrentThreadId());
	std::printf("     layout=%s/%s fresh=%d/%d excluded(of fresh)=%d\n", (best & 1) ? "bottom-up" : "top-down", (best & 2) ? "RGB" : "BGR", freshBy[best], n, excludedBy[best]);
	(void)w; (void)h;
}

int main()
{
	std::thread([] { Sleep(150000); std::printf("WATCHDOG exit\n"); std::fflush(stdout); ExitProcess(9); }).detach();
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
	timeBeginPeriod(1);
	winrt::init_apartment(winrt::apartment_type::multi_threaded);
	W = GetSystemMetrics(SM_CXSCREEN); H = GetSystemMetrics(SM_CYSCREEN);
	const HINSTANCE instance = GetModuleHandleW(nullptr);
	std::printf("screen=%dx%d MagInitialize=%d\n", W, H, MagInitialize());
	WNDCLASSW wc{}; wc.hInstance = instance; wc.lpfnWndProc = BeaconProc; wc.lpszClassName = L"InkeysMagProbe.Block"; RegisterClassW(&wc);
	WNDCLASSW hc{}; hc.hInstance = instance; hc.lpfnWndProc = DefWindowProcW; hc.lpszClassName = L"InkeysMagProbe.Host"; RegisterClassW(&hc);
	const DWORD blockEx = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED;
	marker = CreateWindowExW(blockEx, wc.lpszClassName, L"", WS_POPUP, MX - 24, MY - 24, 48, 48, nullptr, nullptr, instance, nullptr);
	beacon = CreateWindowExW(blockEx, wc.lpszClassName, L"", WS_POPUP, BX - 24, BY - 24, 48, 48, nullptr, nullptr, instance, nullptr);
	SetLayeredWindowAttributes(marker, 0, 255, LWA_ALPHA); SetLayeredWindowAttributes(beacon, 0, 255, LWA_ALPHA);
	// 与产品一致：分层 Host 透明度 0，子窗口为 WC_MAGNIFIER；高度少 1 像素以避开全屏窗口规则。另加点击穿透，探针期间不拦截用户操作。
	host = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT, hc.lpszClassName, L"", WS_POPUP | WS_CLIPCHILDREN, 0, 0, W, H - 1, nullptr, nullptr, instance, nullptr);
	SetLayeredWindowAttributes(host, 0, 0, LWA_ALPHA);
	child = CreateWindowExW(0, WC_MAGNIFIER, L"", WS_CHILD | WS_VISIBLE, 0, 0, W, H - 1, host, nullptr, instance, nullptr);
	if (!marker || !beacon || !host || !child) { std::printf("window creation failed error=%lu\n", GetLastError()); return 1; }
	HWND filter[2] = { host, marker };
	std::printf("MagSetWindowFilterList=%d\n", MagSetWindowFilterList(child, MW_FILTERMODE_EXCLUDE, 2, filter));
	ShowWindow(marker, SW_SHOWNOACTIVATE); ShowWindow(beacon, SW_SHOWNOACTIVATE); ShowWindow(host, SW_SHOWNOACTIVATE);
	dib.Create(W, H); cbBuffer.resize(static_cast<size_t>(W) * H * 4 + 4096);
	const RECT full{ 0, 0, W, H - 1 }, quarter{ 0, 0, W / 2, (H - 1) / 2 }, ninth{ 0, 0, W / 3, (H - 1) / 3 };
	Resize(W, H - 1, 1.0f); Update(full, true); Pump(900);
	SetBeacon(0);
	{ HDC screen = GetDC(nullptr); const COLORREF m = GetPixel(screen, MX, MY), b = GetPixel(screen, BX, BY); ReleaseDC(nullptr, screen);
		std::printf("screen truth: marker=(%d,%d,%d) beacon=(%d,%d,%d) expected beacon=(%d,%d,%d)\n", GetRValue(m), GetGValue(m), GetBValue(m), GetRValue(b), GetGValue(b), GetBValue(b), GetRValue(beaconColor), GetGValue(beaconColor), GetBValue(beaconColor)); }

	std::printf("== PrintWindow (filter resubmitted every update) ==\n");
	RunPrintWindow("full 1:1 redraw settle10", W, H - 1, full, 1.0, 10, true);
	RunPrintWindow("full 1:1 no-redraw settle0", W, H - 1, full, 1.0, 0, false);
	resubmitFilter = false;
	RunPrintWindow("same, filter NOT resubmitted", W, H - 1, full, 1.0, 0, false);
	resubmitFilter = true;
	{
		// 连续吞吐：只设源 + PrintWindow，不重绘、不等待。
		const auto begin = Clock::now(); int n = 0; std::vector<double> each;
		while (Since(begin) < 3000) { const auto a = Clock::now(); Update(full, false); PrintWindow(child, dib.dc, PW_RENDERFULLCONTENT); GdiFlush(); each.push_back(Since(a)); ++n; }
		std::printf("[PW] throughput setSource+PrintWindow: %.1f fps, per-cycle median=%.2f p95=%.2f ms\n", n / 3.0, Median(each), P95(each));
	}

	std::printf("== MagSetImageScalingCallback ==\n");
	using SetCallback = BOOL(WINAPI*)(HWND, MagImageScalingCallback);
	const auto setCallback = reinterpret_cast<SetCallback>(GetProcAddress(GetModuleHandleW(L"Magnification.dll"), "MagSetImageScalingCallback"));
	if (!setCallback) std::printf("MagSetImageScalingCallback export missing\n");
	else
	{
		std::printf("register=%d\n", setCallback(child, &Scaling));
		RunCallback("full 1:1 setSource+redraw", W, H - 1, full, true);
		RunCallback("full 1:1 setSource only", W, H - 1, full, false);
		{
			const auto begin = Clock::now(); const int c0 = cbCount; int n = 0; std::vector<double> each;
			while (Since(begin) < 3000) { const auto a = Clock::now(); SubmitFilter(); MagSetWindowSource(child, full); each.push_back(Since(a)); ++n; }
			std::sort(each.begin(), each.end());
			std::printf("[CB] throughput setSource only: %.1f calls/s, callbacks=%d, per-call min=%.2f median=%.2f p95=%.2f ms\n", n / 3.0, cbCount - c0, each.front(), Median(each), P95(each));
		}
		Resize(W / 2, (H - 1) / 2, 1.0f);
		RunCallback("1/4 area ROI setSource only", W / 2, (H - 1) / 2, quarter, false);
		Resize(W / 2, (H - 1) / 2, 0.5f);
		RunCallback("full source scale 0.5 setSource only", W / 2, (H - 1) / 2, full, false, 0.5);
		{
			const auto begin = Clock::now(); int n = 0;
			while (Since(begin) < 2000) { SubmitFilter(); MagSetWindowSource(child, full); ++n; }
			std::printf("[CB] throughput scale 0.5 setSource only: %.1f calls/s\n", n / 2.0);
		}
		std::printf("unregister=%d\n", setCallback(child, nullptr));
		Resize(W, H - 1, 1.0f);
	}
	{
		const auto begin = Clock::now(); int n = 0; std::vector<double> each;
		while (Since(begin) < 2000) { const auto a = Clock::now(); MagSetWindowSource(child, full); each.push_back(Since(a)); ++n; }
		std::sort(each.begin(), each.end());
		std::printf("[--] setSource only, no callback: %.1f calls/s min=%.2f median=%.2f ms\n", n / 2.0, each.front(), Median(each));
	}
	if (!filterMs.empty()) std::printf("[--] MagSetWindowFilterList per call median=%.3f p95=%.3f ms\n", Median(filterMs), P95(filterMs));

	std::printf("== DwmGetDxSharedSurface (undocumented, observation only) ==\n");
	winrt::com_ptr<ID3D11Device> device; winrt::com_ptr<ID3D11DeviceContext> context;
	D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, device.put(), nullptr, context.put());
	{
		using Shared = BOOL(WINAPI*)(HWND, HANDLE*, LUID*, ULONG*, ULONG*, ULONGLONG*);
		const auto shared = reinterpret_cast<Shared>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "DwmGetDxSharedSurface"));
		for (HWND target : { host, child })
		{
			HANDLE handle = nullptr; LUID luid{}; ULONG format = 0, flags = 0; ULONGLONG id = 0;
			const BOOL ok = shared ? shared(target, &handle, &luid, &format, &flags, &id) : FALSE;
			std::printf("  %s: export=%d ok=%d handle=%p format=%lu\n", target == host ? "host" : "child", shared != nullptr, ok, handle, format);
			if (ok && handle && device)
			{
				winrt::com_ptr<ID3D11Texture2D> texture; const HRESULT hr = device->OpenSharedResource(handle, __uuidof(ID3D11Texture2D), texture.put_void());
				D3D11_TEXTURE2D_DESC d{}; if (texture) texture->GetDesc(&d);
				std::printf("    OpenSharedResource hr=0x%08lX size=%ux%u format=%d\n", hr, d.Width, d.Height, d.Format);
				if (texture && target == host)
				{
					D3D11_TEXTURE2D_DESC sd = d; sd.Usage = D3D11_USAGE_STAGING; sd.BindFlags = 0; sd.MiscFlags = 0; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
					winrt::com_ptr<ID3D11Texture2D> staging; device->CreateTexture2D(&sd, nullptr, staging.put());
					for (int wait : { 0, 20, 40 })
					{
						std::vector<double> rb; int fresh = 0, excluded = 0, n = 0;
						for (int i = 0; i < 12 && staging; ++i)
						{
							SetBeacon(i); Update(full, false); Pump(wait);
							const auto a = Clock::now(); context->CopyResource(staging.get(), texture.get()); D3D11_MAPPED_SUBRESOURCE m{};
							if (FAILED(context->Map(staging.get(), 0, D3D11_MAP_READ, 0, &m))) continue;
							std::memcpy(cbBuffer.data(), m.pData, std::min<size_t>(cbBuffer.size(), static_cast<size_t>(m.RowPitch) * d.Height));
							const double ms = Since(a); const auto v = CheckBytes(cbBuffer.data(), m.RowPitch, d.Width, d.Height, 1.0); context->Unmap(staging.get(), 0);
							if (i < 2) continue;
							++n; fresh += v.fresh; excluded += v.excluded; rb.push_back(ms);
						}
						std::printf("    [Shared] setSource then wait %dms: readback=%.2f ms fresh=%d/%d excluded=%d/%d\n", wait, Median(rb), fresh, n, excluded, n);
					}
				}
			}
		}
	}

	std::printf("== Windows.Graphics.Capture on Mag host ==\n");
	try
	{
		namespace wgc = winrt::Windows::Graphics::Capture; namespace wdx = winrt::Windows::Graphics::DirectX;
		auto interop = winrt::get_activation_factory<wgc::GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
		wgc::GraphicsCaptureItem item{ nullptr };
		winrt::check_hresult(interop->CreateForWindow(host, winrt::guid_of<wgc::GraphicsCaptureItem>(), winrt::put_abi(item)));
		auto dxgi = device.as<IDXGIDevice>(); winrt::com_ptr<::IInspectable> inspectable;
		winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgi.get(), inspectable.put()));
		auto d3d = inspectable.as<wdx::Direct3D11::IDirect3DDevice>();
		auto pool = wgc::Direct3D11CaptureFramePool::CreateFreeThreaded(d3d, wdx::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, item.Size());
		auto session = pool.CreateCaptureSession(item);
		bool cursorOff = false, borderOff = false;
		try { session.IsCursorCaptureEnabled(false); cursorOff = true; } catch (...) {}
		try { session.IsBorderRequired(false); borderOff = true; } catch (...) {}
		session.StartCapture();
		std::printf("  item=%dx%d cursorOff=%d borderOff=%d\n", item.Size().Width, item.Size().Height, cursorOff, borderOff);
		D3D11_TEXTURE2D_DESC sd{}; sd.Width = item.Size().Width; sd.Height = item.Size().Height; sd.MipLevels = 1; sd.ArraySize = 1; sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
		sd.SampleDesc.Count = 1; sd.Usage = D3D11_USAGE_STAGING; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		winrt::com_ptr<ID3D11Texture2D> staging; device->CreateTexture2D(&sd, nullptr, staging.put());
		Pump(500);
		for (int variant = 0; variant < 2; ++variant)
		{
			const bool redraw = variant == 0;
			std::vector<double> latency, readback, upd; int fresh = 0, excluded = 0, n = 0, stale = 0, frames = 0, borderish = 0;
			for (int i = 0; i < 16; ++i)
			{
				SetBeacon(i);
				while (pool.TryGetNextFrame()) {}
				const auto began = Clock::now(); const auto u = Update(full, redraw); const double updateMs = Since(began);
				bool got = false; Verdict v; double rb = 0;
				while (Since(began) < 400 && !got)
				{
					auto frame = pool.TryGetNextFrame();
					if (!frame) { Pump(1); continue; }
					++frames;
					auto access = frame.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
					winrt::com_ptr<ID3D11Texture2D> texture; winrt::check_hresult(access->GetInterface(__uuidof(ID3D11Texture2D), texture.put_void()));
					const auto a = Clock::now(); context->CopyResource(staging.get(), texture.get());
					D3D11_MAPPED_SUBRESOURCE mapped{};
					if (SUCCEEDED(context->Map(staging.get(), 0, D3D11_MAP_READ, 0, &mapped)))
					{
						std::memcpy(cbBuffer.data(), mapped.pData, std::min<size_t>(cbBuffer.size(), static_cast<size_t>(mapped.RowPitch) * sd.Height));
						rb = Since(a);
						v = CheckBytes(cbBuffer.data(), mapped.RowPitch, sd.Width, sd.Height, 1.0);
						// 第 0 行第 W/2 列若为明显的黄/橙色，说明系统捕获边框被 Mag 自己抓了进去。
						const unsigned char* p = cbBuffer.data() + static_cast<size_t>(sd.Width / 2) * 4;
						if (i >= 3 && p[2] > 200 && p[1] > 150 && p[0] < 80) ++borderish;
						context->Unmap(staging.get(), 0);
					}
					if (v.fresh) got = true; else if (i >= 3) ++stale;
				}
				if (i < 3) continue;
				++n; upd.push_back(updateMs); (void)u;
				if (got) { ++fresh; excluded += v.excluded; latency.push_back(Since(began)); readback.push_back(rb); }
			}
			std::printf("[WGC] %-22s update=%.2f ms | fresh within 400ms=%d/%d excluded=%d latency(update start→fresh pixels in memory) median=%.2f p95=%.2f ms readback=%.2f ms staleFramesSkipped=%d frames=%d borderColorHits=%d\n",
				redraw ? "sync redraw" : "invalidate only", Median(upd), fresh, n, excluded, Median(latency), P95(latency), Median(readback), stale, frames, borderish);
		}
		session.Close(); pool.Close();
	}
	catch (const winrt::hresult_error& e) { std::printf("  WGC failed hr=0x%08lX\n", static_cast<unsigned long>(e.code())); }

	DestroyWindow(host); DestroyWindow(marker); DestroyWindow(beacon);
	std::printf("MagUninitialize=%d done\n", MagUninitialize());
	return 0;
}

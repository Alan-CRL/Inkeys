// Window-state QoS probe: python orchestrator launches one instance per variant; WPR ChangePriority shows Qos/priority.
// Usage: qos_probe.exe VARIANT SECONDS
//   none      : no window
//   hidden    : window created but never shown
//   normal    : WS_OVERLAPPEDWINDOW shown with SW_SHOWNOACTIVATE (visible, not foreground)
//   normalfg  : same, then brought to foreground (Alt + SetForegroundWindow)
//   overlay   : Inkeys-like full-screen overlay: NOACTIVATE|TOOLWINDOW|TOPMOST|LAYERED|TRANSPARENT, alpha 1
//   overlaynt : like overlay but without TOOLWINDOW
//   overlayna : like overlay but without NOACTIVATE
#include <windows.h>
#include <d3d11.h>
#include <cstdio>
#include <cwchar>
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }

int wmain(int argc, wchar_t** argv)
{
	const wchar_t* variant = argc > 1 ? argv[1] : L"none";
	const DWORD seconds = argc > 2 ? static_cast<DWORD>(_wtoi(argv[2])) : 3;
	SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
	ID3D11Device* device = nullptr; ID3D11DeviceContext* context = nullptr;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context))) return 1;
	D3D11_TEXTURE2D_DESC d = {}; d.Width = d.Height = 64; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
	d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_RENDER_TARGET;
	ID3D11Texture2D* tex = nullptr; ID3D11RenderTargetView* rtv = nullptr;
	device->CreateTexture2D(&d, nullptr, &tex); device->CreateRenderTargetView(tex, nullptr, &rtv);

	HWND hwnd = nullptr;
	if (std::wcscmp(variant, L"none") != 0)
	{
		WNDCLASSW wc = {}; wc.lpfnWndProc = Proc; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"QosProbe";
		wc.hCursor = LoadCursorW(nullptr, IDC_ARROW); wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
		RegisterClassW(&wc);
		const bool overlay = std::wcsncmp(variant, L"overlay", 7) == 0;
		DWORD ex = 0, style = WS_OVERLAPPEDWINDOW;
		int x = 100, y = 100, w = 400, h = 300;
		if (overlay)
		{
			ex = WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT;
			if (std::wcscmp(variant, L"overlaynt") == 0) ex &= ~WS_EX_TOOLWINDOW;
			if (std::wcscmp(variant, L"overlayna") == 0) ex &= ~WS_EX_NOACTIVATE;
			style = WS_POPUP; x = 0; y = 0; w = GetSystemMetrics(SM_CXSCREEN); h = GetSystemMetrics(SM_CYSCREEN);
		}
		hwnd = CreateWindowExW(ex, wc.lpszClassName, L"QosProbe", style, x, y, w, h, nullptr, nullptr, wc.hInstance, nullptr);
		if (overlay) SetLayeredWindowAttributes(hwnd, 0, 1, LWA_ALPHA); // 几乎全透明，类似透明画布
		if (std::wcscmp(variant, L"hidden") != 0) ShowWindow(hwnd, SW_SHOWNOACTIVATE);
		if (std::wcscmp(variant, L"normalfg") == 0)
		{
			keybd_event(VK_MENU, 0, 0, 0); keybd_event(VK_MENU, 0, KEYEVENTF_KEYUP, 0);
			SetForegroundWindow(hwnd);
		}
	}
	const HWND fg = GetForegroundWindow();
	std::printf("pid=%lu variant=%ls hwnd=%p foregroundIsSelf=%d\n", GetCurrentProcessId(), variant, hwnd, fg == hwnd && hwnd);
	std::fflush(stdout);
	const ULONGLONG end = GetTickCount64() + seconds * 1000ull;
	while (GetTickCount64() < end)
	{
		MSG msg; while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
		const float c[4] = { 0.1f, 0.2f, 0.3f, 1.0f };
		context->ClearRenderTargetView(rtv, c); context->Flush(); Sleep(16);
	}
	if (hwnd) DestroyWindow(hwnd);
	rtv->Release(); tex->Release(); context->Release(); device->Release();
	return 0;
}

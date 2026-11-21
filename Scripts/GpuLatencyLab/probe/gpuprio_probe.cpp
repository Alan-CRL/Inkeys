// Probe: device-level IDXGIDevice::SetGPUThreadPriority acceptance and mapping (read via WPR ChangePriority).
// Usage: gpuprio_probe.exe [holdMs]   prints one line per step: wall time, value, hr, Get result.
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <cstdio>
#include <vector>
#include <cwchar>
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

static void Stamp(const char* tag, int value, HRESULT hr, INT got)
{
	SYSTEMTIME t; GetLocalTime(&t);
	std::printf("%02d:%02d:%02d.%03d %s value=0x%08X(%d) hr=0x%08X get=0x%08X(%d)\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds,
		tag, static_cast<unsigned>(value), value & 0x1F, static_cast<unsigned>(hr), static_cast<unsigned>(got), got);
	std::fflush(stdout);
}

int wmain(int argc, wchar_t** argv)
{
	const DWORD holdMs = argc > 1 ? static_cast<DWORD>(_wtoi(argv[1])) : 1500;
	ID3D11Device* device = nullptr; ID3D11DeviceContext* context = nullptr;
	HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
		nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context);
	if (FAILED(hr)) { std::printf("D3D11CreateDevice failed 0x%08X\n", static_cast<unsigned>(hr)); return 1; }
	IDXGIDevice* dxgi = nullptr;
	device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgi));
	// Small render target so the context submits real work at each step.
	D3D11_TEXTURE2D_DESC d = {}; d.Width = d.Height = 256; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
	d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_RENDER_TARGET;
	ID3D11Texture2D* tex = nullptr; ID3D11RenderTargetView* rtv = nullptr;
	device->CreateTexture2D(&d, nullptr, &tex); device->CreateRenderTargetView(tex, nullptr, &rtv);
	const int kAbs = 0x40000000;
	std::vector<std::pair<const char*, int>> steps = {
		{"rel", 0}, {"rel", 2}, {"rel", 5}, {"rel", 7},
		{"abs", kAbs | 1}, {"abs", kAbs | 8}, {"abs", kAbs | 12}, {"abs", kAbs | 16}, {"abs", kAbs | 17},
		{"abs", kAbs | 18}, {"abs", kAbs | 20}, {"abs", kAbs | 23}, {"abs", kAbs | 26}, {"abs", kAbs | 29},
		{"rel", 0},
	};
	// eco 模式：先把自身设为执行速度节流（模拟被系统判为后台省电），再看设备级优先级能否越过节流生效。
	if (argc > 2 && std::wcscmp(argv[2], L"eco") == 0)
	{
		PROCESS_POWER_THROTTLING_STATE state = { PROCESS_POWER_THROTTLING_CURRENT_VERSION,
			PROCESS_POWER_THROTTLING_EXECUTION_SPEED, PROCESS_POWER_THROTTLING_EXECUTION_SPEED };
		const BOOL ok = SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state));
		std::printf("eco throttling on ok=%d\n", ok);
		steps = { {"rel", 0}, {"rel", 7}, {"abs", kAbs | 16}, {"abs", kAbs | 18}, {"abs", kAbs | 20}, {"rel", 0} };
	}
	std::printf("pid=%lu\n", GetCurrentProcessId());
	for (const auto& step : steps)
	{
		const HRESULT setHr = dxgi->SetGPUThreadPriority(step.second);
		INT got = -999; dxgi->GetGPUThreadPriority(&got);
		Stamp(step.first, step.second, setHr, got);
		const DWORD end = GetTickCount() + holdMs;
		while (GetTickCount() < end)
		{
			const float c[4] = { 0.1f, 0.2f, 0.3f, 1.0f };
			context->ClearRenderTargetView(rtv, c); context->Flush(); Sleep(16);
		}
	}
	rtv->Release(); tex->Release(); dxgi->Release(); context->Release(); device->Release();
	return 0;
}

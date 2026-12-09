// 临时调查探针：无窗口，只测 DXGI Desktop Duplication 的取帧节奏与 GPU→CPU 读回耗时。
// 不保存任何屏幕内容，仅输出计时数字。
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <vector>

using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;
static double Ms(Clock::time_point a) { return std::chrono::duration<double, std::milli>(Clock::now() - a).count(); }
static void Report(const char* name, std::vector<double> v)
{
	if (v.empty()) { std::printf("%-28s no samples\n", name); return; }
	std::sort(v.begin(), v.end());
	double sum = 0; for (double x : v) sum += x;
	std::printf("%-28s n=%zu mean=%.3f p50=%.3f p95=%.3f max=%.3f ms\n", name, v.size(), sum / v.size(),
		v[v.size() / 2], v[static_cast<size_t>(0.95 * (v.size() - 1))], v.back());
}

int main()
{
	ComPtr<ID3D11Device> device; ComPtr<ID3D11DeviceContext> context;
	D3D_FEATURE_LEVEL level{};
	HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
		D3D11_SDK_VERSION, &device, &level, &context);
	if (FAILED(hr)) { std::printf("D3D11CreateDevice hr=0x%08lX\n", hr); return 1; }
	ComPtr<IDXGIDevice> dxgiDevice; device.As(&dxgiDevice);
	ComPtr<IDXGIAdapter> adapter; dxgiDevice->GetAdapter(&adapter);
	DXGI_ADAPTER_DESC adapterDesc{}; adapter->GetDesc(&adapterDesc);
	std::printf("adapter=%ls level=0x%X\n", adapterDesc.Description, level);
	ComPtr<IDXGIOutputDuplication> duplication; DXGI_OUTPUT_DESC outputDesc{};
	for (UINT i = 0;; ++i)
	{
		ComPtr<IDXGIOutput> output;
		if (adapter->EnumOutputs(i, &output) == DXGI_ERROR_NOT_FOUND) break;
		output->GetDesc(&outputDesc);
		if (outputDesc.DesktopCoordinates.left != 0 || outputDesc.DesktopCoordinates.top != 0) continue;
		ComPtr<IDXGIOutput1> output1; output.As(&output1);
		hr = output1->DuplicateOutput(device.Get(), &duplication);
		std::printf("DuplicateOutput output=%u hr=0x%08lX\n", i, hr);
		break;
	}
	if (!duplication) { std::printf("no duplication (primary output may be on another adapter)\n"); return 2; }
	DXGI_OUTDUPL_DESC dupDesc{}; duplication->GetDesc(&dupDesc);
	const UINT width = dupDesc.ModeDesc.Width, height = dupDesc.ModeDesc.Height;
	std::printf("mode=%ux%u format=%d rotation=%d inSystemMemory=%d\n", width, height, dupDesc.ModeDesc.Format, dupDesc.Rotation, dupDesc.DesktopImageInSystemMemory);

	auto makeTexture = [&](UINT w, UINT h, UINT mips, D3D11_USAGE usage, UINT bind, UINT cpu, UINT misc)
	{
		D3D11_TEXTURE2D_DESC d{}; d.Width = w; d.Height = h; d.MipLevels = mips; d.ArraySize = 1; d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
		d.SampleDesc.Count = 1; d.Usage = usage; d.BindFlags = bind; d.CPUAccessFlags = cpu; d.MiscFlags = misc;
		ComPtr<ID3D11Texture2D> t; const HRESULT r = device->CreateTexture2D(&d, nullptr, &t);
		if (FAILED(r)) std::printf("CreateTexture2D %ux%u hr=0x%08lX\n", w, h, r);
		return t;
	};
	auto held = makeTexture(width, height, 1, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0);
	auto mipped = makeTexture(width, height, 3, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, 0, D3D11_RESOURCE_MISC_GENERATE_MIPS);
	ComPtr<ID3D11ShaderResourceView> mippedView; if (mipped) device->CreateShaderResourceView(mipped.Get(), nullptr, &mippedView);
	auto stagingFull = makeTexture(width, height, 1, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0);
	auto stagingHalf = makeTexture(width / 2, height / 2, 1, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0);
	auto stagingQuarter = makeTexture(width / 4, height / 4, 1, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0);
	const UINT roiW = width / 3, roiH = height / 3;
	auto stagingRoi = makeTexture(roiW, roiH, 1, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0);
	if (!held || !mipped || !mippedView || !stagingFull || !stagingHalf || !stagingQuarter || !stagingRoi) return 3;
	std::vector<unsigned char> sink(static_cast<size_t>(width) * height * 4);

	// 取首帧（首帧必然是整帧），保存在自有纹理中用于读回计时，不依赖桌面是否持续变化。
	{
		DXGI_OUTDUPL_FRAME_INFO info{}; ComPtr<IDXGIResource> resource;
		hr = E_FAIL;
		for (int attempt = 0; attempt < 20 && FAILED(hr); ++attempt) hr = duplication->AcquireNextFrame(500, &info, &resource);
		if (FAILED(hr)) { std::printf("first AcquireNextFrame hr=0x%08lX\n", hr); return 4; }
		ComPtr<ID3D11Texture2D> frame; resource.As(&frame);
		context->CopyResource(held.Get(), frame.Get()); context->Flush();
		duplication->ReleaseFrame();
	}
	auto readback = [&](ID3D11Texture2D* staging, UINT w, UINT h)
	{
		D3D11_MAPPED_SUBRESOURCE mapped{};
		if (FAILED(context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped))) return;
		for (UINT y = 0; y < h; ++y) std::memcpy(sink.data() + static_cast<size_t>(y) * w * 4, static_cast<unsigned char*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch, static_cast<size_t>(w) * 4);
		context->Unmap(staging, 0);
	};
	std::vector<double> full, half, quarter, roi;
	for (int i = 0; i < 60; ++i)
	{
		auto t = Clock::now();
		context->CopyResource(stagingFull.Get(), held.Get()); readback(stagingFull.Get(), width, height); full.push_back(Ms(t));
		t = Clock::now();
		context->CopySubresourceRegion(mipped.Get(), 0, 0, 0, 0, held.Get(), 0, nullptr); context->GenerateMips(mippedView.Get());
		context->CopySubresourceRegion(stagingHalf.Get(), 0, 0, 0, 0, mipped.Get(), 1, nullptr); readback(stagingHalf.Get(), width / 2, height / 2); half.push_back(Ms(t));
		t = Clock::now();
		context->CopySubresourceRegion(mipped.Get(), 0, 0, 0, 0, held.Get(), 0, nullptr); context->GenerateMips(mippedView.Get());
		context->CopySubresourceRegion(stagingQuarter.Get(), 0, 0, 0, 0, mipped.Get(), 2, nullptr); readback(stagingQuarter.Get(), width / 4, height / 4); quarter.push_back(Ms(t));
		t = Clock::now();
		const D3D11_BOX box{ roiW, roiH, 0, roiW * 2, roiH * 2, 1 };
		context->CopySubresourceRegion(stagingRoi.Get(), 0, 0, 0, 0, held.Get(), 0, &box); readback(stagingRoi.Get(), roiW, roiH); roi.push_back(Ms(t));
	}
	Report("readback full", full);
	Report("readback half (GPU mip1)", half);
	Report("readback quarter (GPU mip2)", quarter);
	Report("readback 1/3x1/3 ROI native", roi);

	// 观察 6 秒内系统实际交付的帧：桌面静止时没有新帧属于正常现象。
	std::vector<double> waits, intervals, pipeline; unsigned frames = 0, timeouts = 0, mouseOnly = 0, accumulated = 0, moveFrames = 0; UINT dirtyBytesMax = 0;
	std::vector<unsigned char> metadata(1 << 16);
	const auto begin = Clock::now(); auto last = begin;
	while (Ms(begin) < 6000)
	{
		DXGI_OUTDUPL_FRAME_INFO info{}; ComPtr<IDXGIResource> resource;
		const auto t = Clock::now();
		hr = duplication->AcquireNextFrame(100, &info, &resource);
		if (hr == DXGI_ERROR_WAIT_TIMEOUT) { ++timeouts; continue; }
		if (FAILED(hr)) { std::printf("AcquireNextFrame hr=0x%08lX\n", hr); break; }
		waits.push_back(Ms(t));
		if (info.LastPresentTime.QuadPart == 0) ++mouseOnly;
		else
		{
			++frames; accumulated += info.AccumulatedFrames; intervals.push_back(Ms(last)); last = Clock::now();
			UINT bytes = 0;
			if (SUCCEEDED(duplication->GetFrameMoveRects(static_cast<UINT>(metadata.size()), reinterpret_cast<DXGI_OUTDUPL_MOVE_RECT*>(metadata.data()), &bytes)) && bytes) ++moveFrames;
			if (SUCCEEDED(duplication->GetFrameDirtyRects(static_cast<UINT>(metadata.size()), reinterpret_cast<RECT*>(metadata.data()), &bytes))) dirtyBytesMax = std::max(dirtyBytesMax, bytes);
			// 模拟生产路径：GPU 降到 1/2 后读回。
			ComPtr<ID3D11Texture2D> frame; resource.As(&frame);
			const auto p = Clock::now();
			context->CopySubresourceRegion(mipped.Get(), 0, 0, 0, 0, frame.Get(), 0, nullptr); context->GenerateMips(mippedView.Get());
			context->CopySubresourceRegion(stagingHalf.Get(), 0, 0, 0, 0, mipped.Get(), 1, nullptr); readback(stagingHalf.Get(), width / 2, height / 2);
			pipeline.push_back(Ms(p));
		}
		duplication->ReleaseFrame();
	}
	std::printf("observe 6s: image_frames=%u (%.1f fps) accumulated=%u mouse_only=%u timeouts=%u move_rect_frames=%u dirty_rects_max=%zu\n",
		frames, frames / 6.0, accumulated, mouseOnly, timeouts, moveFrames, dirtyBytesMax / sizeof(RECT));
	Report("frame interval", intervals);
	Report("acquire wait", waits);
	Report("live half readback", pipeline);
	return 0;
}

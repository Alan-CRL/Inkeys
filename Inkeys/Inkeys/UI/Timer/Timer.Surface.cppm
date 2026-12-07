module;

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <d2d1_1.h>
#include <dcomp.h>
#include <dwrite.h>
#include <wrl/client.h>

export module Inkeys.UI.Timer.Surface;

// 计时器面板的"呈现面"：swapchain + DComp visual + D2D1 上下文，只管像素，不管布局和消息。
//
// 为什么用 DComp 而不是工具栏那条路：Bar 是 WS_EX_LAYERED + UpdateLayeredWindowIndirect，
// 每帧把画面摊成 DIB 交给 GDI，治好透明度要付一次 CPU 回读；计时器面板每帧都在动
// （秒数、弹簧、收起形态），回读太贵。Draw3 的透明画布已经走了 DComp
// （Drawing/Draw3/Draw3.TransparentPresentation.cpp），这里跟它同一条路。
//
// 关键约束都踩过一遍：
//   - swapchain 必须 DXGI_ALPHA_MODE_PREMULTIPLIED，D2D target 也必须 PREMULTIPLIED，
//     否则圆角外不是透明而是黑底；
//   - Clear 要用 (0,0,0,0)，不 Clear 会看到上一帧残影；
//   - 每帧 Present 之后还要 compDevice->Commit()，缺了这一步画面停在第一帧；
//   - DCompositionCreateDevice 吃的是 IDXGIDevice，和 swapchain 必须同一颗设备。
export namespace Inkeys::UI::Timer
{
	using Microsoft::WRL::ComPtr;

	struct SurfaceDesc
	{
		HWND hwnd = nullptr;
		// 传 nullptr 就自己建一颗（预览/工具）；正式集成把 Inkeys 现有的
		// ID3D11Device 递进来，swapchain 和 DComp 必须跟它同一颗。
		ID3D11Device* device = nullptr;
		int widthPx = 0;
		int heightPx = 0;
		// true：无边框透明窗口（DComp 合成）；false：普通不透明窗口。
		bool composition = true;
	};

	class Surface
	{
	public:
		Surface() noexcept = default;
		Surface(const Surface&) = delete;
		Surface& operator=(const Surface&) = delete;
		~Surface() { Shutdown(); }

		[[nodiscard]] bool Create(const SurfaceDesc& desc) noexcept;
		void Shutdown() noexcept;

		// 窗口尺寸变了：重建 swapchain 的缓冲和 D2D target，别的都不动。
		[[nodiscard]] bool Resize(int widthPx, int heightPx) noexcept;
		[[nodiscard]] bool Resize(HWND hwnd) noexcept;

		// Present(0, 0) 之后按需 Commit；合成模式下少了 Commit 画面就冻在那一帧。
		// 传 dirtyPx 就只声明这块变了（Present1），合成器不用整面重搬。
		[[nodiscard]] bool Present(const RECT* dirtyPx = nullptr) noexcept;
		// 合成模式下整面清成全透明；不透明窗口忽略。
		void ClearTransparent() noexcept;
		// D2DERR_RECREATE_TARGET 之后重建 target（设备丢了不用重建整条链）。
		[[nodiscard]] bool RecreateTarget() noexcept { return CreateTarget(); }

		[[nodiscard]] ID3D11Device* Device() const noexcept { return device_.Get(); }
		[[nodiscard]] ID2D1Factory1* D2DFactory() const noexcept { return factory_.Get(); }
		[[nodiscard]] ID2D1DeviceContext* Context() const noexcept { return context_.Get(); }
		[[nodiscard]] IDWriteFactory* Write() const noexcept { return write_.Get(); }
		[[nodiscard]] ID2D1Bitmap1* Target() const noexcept { return target_.Get(); }
		[[nodiscard]] bool Composition() const noexcept { return composition_; }
		[[nodiscard]] int WidthPx() const noexcept { return static_cast<int>(width_); }
		[[nodiscard]] int HeightPx() const noexcept { return static_cast<int>(height_); }

	private:
		[[nodiscard]] bool CreateComposition(HWND hwnd) noexcept;
		[[nodiscard]] bool CreateTarget() noexcept;

		ComPtr<ID3D11Device> device_;
		ComPtr<IDXGISwapChain1> swapChain_;
		ComPtr<ID2D1Factory1> factory_;
		ComPtr<ID2D1Device> d2dDevice_;
		ComPtr<ID2D1DeviceContext> context_;
		ComPtr<ID2D1Bitmap1> target_;
		ComPtr<IDWriteFactory> write_;
		ComPtr<IDCompositionDevice> compDevice_;
		ComPtr<IDCompositionTarget> compTarget_;
		ComPtr<IDCompositionVisual> compVisual_;
		bool composition_ = false;
		UINT width_ = 0;
		UINT height_ = 0;
	};

	inline bool Surface::Create(const SurfaceDesc& desc) noexcept
	{
		Shutdown();
		if (!desc.hwnd && desc.composition) return false;
		if (desc.widthPx <= 0 || desc.heightPx <= 0) return false;
		composition_ = desc.composition;
		width_ = static_cast<UINT>(desc.widthPx);
		height_ = static_cast<UINT>(desc.heightPx);

		if (desc.device)
		{
			device_ = desc.device;
		}
		else
		{
			const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
			const D3D_FEATURE_LEVEL levels[] = {
				D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
			D3D_FEATURE_LEVEL got{};
			if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
				levels, 2, D3D11_SDK_VERSION, device_.GetAddressOf(), &got, nullptr)))
				return false;
		}

		ComPtr<IDXGIDevice> dxgiDevice;
		if (FAILED(device_.As(&dxgiDevice))) return false;

		ComPtr<IDXGIAdapter> adapter;
		if (FAILED(dxgiDevice->GetAdapter(adapter.GetAddressOf()))) return false;
		ComPtr<IDXGIFactory2> dxgiFactory;
		if (FAILED(adapter->GetParent(IID_PPV_ARGS(dxgiFactory.GetAddressOf())))) return false;

		DXGI_SWAP_CHAIN_DESC1 desc1{};
		desc1.Width = width_;
		desc1.Height = height_;
		desc1.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
		desc1.SampleDesc.Count = 1;
		desc1.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
		desc1.BufferCount = 2;
		desc1.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
		desc1.AlphaMode = composition_ ? DXGI_ALPHA_MODE_PREMULTIPLIED
			: DXGI_ALPHA_MODE_IGNORE;

		if (composition_)
		{
			if (FAILED(dxgiFactory->CreateSwapChainForComposition(device_.Get(), &desc1, nullptr,
				swapChain_.GetAddressOf())))
				return false;
			if (!CreateComposition(desc.hwnd)) return false;
		}
		else if (FAILED(dxgiFactory->CreateSwapChainForHwnd(device_.Get(), desc.hwnd, &desc1,
			nullptr, nullptr, swapChain_.GetAddressOf())))
			return false;

		if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1),
			nullptr, reinterpret_cast<void**>(factory_.GetAddressOf()))))
			return false;
		if (FAILED(factory_->CreateDevice(dxgiDevice.Get(), d2dDevice_.GetAddressOf())))
			return false;
		if (FAILED(d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,
			context_.GetAddressOf())))
			return false;
		if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
			reinterpret_cast<IUnknown**>(write_.GetAddressOf()))))
			return false;
		return CreateTarget();
	}

	// DCompositionCreateDevice 是 Windows 8 才有的导出。仓库里 Draw3 一直动态取它
	// （Drawing/Draw3/Draw3.TransparentPresentation.cpp），这里照做：直接调用会在链接时
	// 变成一条加载期导入，Win7 上进程连 main 都进不去，宿主别的功能全跟着陪葬——而计时器
	// 用户可能一次都没开过。拿不到就当作"这台机器没有合成面"：面板打不开，宿主照常启动。
	inline HRESULT CreateCompositionDevice(IDXGIDevice* device, REFIID iid, void** out) noexcept
	{
		using CreateDeviceFn = HRESULT(WINAPI*)(IDXGIDevice*, REFIID, void**);
		static const CreateDeviceFn create = []() noexcept -> CreateDeviceFn
		{
			const HMODULE module = LoadLibraryW(L"dcomp.dll");
			if (!module) return nullptr;
			return reinterpret_cast<CreateDeviceFn>(
				GetProcAddress(module, "DCompositionCreateDevice"));
		}();
		if (!create) return E_NOINTERFACE;
		return create(device, iid, out);
	}

	inline bool Surface::CreateComposition(HWND hwnd) noexcept
	{
		ComPtr<IDXGIDevice> dxgiDevice;
		if (FAILED(device_.As(&dxgiDevice))) return false;
		if (FAILED(CreateCompositionDevice(dxgiDevice.Get(), __uuidof(IDCompositionDevice),
			reinterpret_cast<void**>(compDevice_.GetAddressOf()))))
			return false;
		if (FAILED(compDevice_->CreateTargetForHwnd(hwnd, TRUE, compTarget_.GetAddressOf())))
			return false;
		if (FAILED(compDevice_->CreateVisual(compVisual_.GetAddressOf()))) return false;
		if (FAILED(compVisual_->SetContent(swapChain_.Get()))) return false;
		if (FAILED(compTarget_->SetRoot(compVisual_.Get()))) return false;
		return SUCCEEDED(compDevice_->Commit());
	}

	inline bool Surface::CreateTarget() noexcept
	{
		ComPtr<IDXGISurface> surface;
		if (FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(surface.GetAddressOf())))) return false;
		const auto properties = D2D1::BitmapProperties1(
			D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
			D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
				composition_ ? D2D1_ALPHA_MODE_PREMULTIPLIED : D2D1_ALPHA_MODE_IGNORE));
		target_.Reset();
		if (FAILED(context_->CreateBitmapFromDxgiSurface(surface.Get(), &properties,
			target_.GetAddressOf())))
			return false;
		context_->SetTarget(target_.Get());
		context_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
		return true;
	}

	inline bool Surface::Resize(int widthPx, int heightPx) noexcept
	{
		if (!swapChain_ || !context_) return false;
		if (widthPx <= 0 || heightPx <= 0) return false;
		// 尺寸没变就别白跑一遍 ResizeBuffers；但**target 空着**（上一次 ResizeBuffers 成功、
		// CreateBitmapFromDxgiSurface 失败）要在这里补建，否则同尺寸帧永远「成功」，
		// 后面每帧都在没有 target 的上下文上画，画面再也回不来。
		if (static_cast<UINT>(widthPx) == width_ && static_cast<UINT>(heightPx) == height_)
			return target_.Get() ? true : CreateTarget();
		context_->SetTarget(nullptr);
		target_.Reset();
		if (FAILED(swapChain_->ResizeBuffers(0, static_cast<UINT>(widthPx),
			static_cast<UINT>(heightPx), DXGI_FORMAT_UNKNOWN, 0)))
			return false;
		width_ = static_cast<UINT>(widthPx);
		height_ = static_cast<UINT>(heightPx);
		return CreateTarget();
	}

	inline bool Surface::Resize(HWND hwnd) noexcept
	{
		RECT client{};
		if (!hwnd || !GetClientRect(hwnd, &client)) return false;
		return Resize(client.right - client.left, client.bottom - client.top);
	}

	inline bool Surface::Present(const RECT* dirtyPx) noexcept
	{
		if (!swapChain_) return false;
		// 同步间隔必须是 0：合成模式下画面由 DWM 在垂直回扫时取走，自己再等一次
		// vsync 只是把 UI 线程按在 vblank 上——帧和 vblank 一错开就变成隔帧丢，
		// 4K 上更明显（一次 Present 堵住 16 ms，下一拍必然赶不上）。
		bool presented = false;
		if (dirtyPx)
		{
			DXGI_PRESENT_PARAMETERS params{};
			params.DirtyRectsCount = 1;
			params.pDirtyRects = const_cast<RECT*>(dirtyPx);
			presented = SUCCEEDED(swapChain_->Present1(0, 0, &params));
		}
		if (!presented && FAILED(swapChain_->Present(0, 0))) return false;
		if (compDevice_) return SUCCEEDED(compDevice_->Commit());
		return true;
	}

	inline void Surface::ClearTransparent() noexcept
	{
		if (!composition_ || !context_) return;
		context_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
	}

	inline void Surface::Shutdown() noexcept
	{
		if (context_) context_->SetTarget(nullptr);
		target_.Reset();
		compVisual_.Reset();
		compTarget_.Reset();
		compDevice_.Reset();
		swapChain_.Reset();
		context_.Reset();
		d2dDevice_.Reset();
		write_.Reset();
		factory_.Reset();
		device_.Reset();
		composition_ = false;
		width_ = 0;
		height_ = 0;
	}
}

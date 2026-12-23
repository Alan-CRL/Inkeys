module;

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "Draw3.EnvironmentTarget.h"
#include "../../../../Tests/support/Record.h"
#include <d2d1_1.h>
#include <d3d11.h>
#include <dwrite.h>
#include <DirectXMath.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstdlib>
#include <memory>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <vector>

module Inkeys.Drawing.Draw3.renderer;
import Inkeys.Drawing.Draw3.graphics_initialization;
import Inkeys.Drawing.Draw3.transparent_presentation;
import Inkeys.UI.RenderPipeline;
import Inkeys.UI.Bar;

namespace Inkeys::Drawing::Draw3
{
	namespace
	{
		using Microsoft::WRL::ComPtr;
		using namespace Inkeys::UI::UI3;
		namespace Bar = Inkeys::UI::Bar;
		namespace Pipeline = Inkeys::UI::RenderPipeline;
		constexpr UINT extent = 128;
		using Pixels = std::vector<std::uint32_t>;

		bool Expect(bool passed, const char* stage, std::source_location where = std::source_location::current())
		{
			(void)Inkeys::Testing::Record(passed, stage, where);
			if (!passed) std::fprintf(stderr, "[Draw3D2D] FAIL %s\n", stage);
			return passed;
		}

		Pixels ReadPixels(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* source)
		{
			D3D11_TEXTURE2D_DESC desc{};
			source->GetDesc(&desc);
			desc.Usage = D3D11_USAGE_STAGING;
			desc.BindFlags = desc.MiscFlags = 0;
			desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			ComPtr<ID3D11Texture2D> staging;
			if (FAILED(device->CreateTexture2D(&desc, nullptr, &staging))) return {};
			Pixels pixels(static_cast<std::size_t>(desc.Width) * desc.Height);
			context->CopyResource(staging.Get(), source);
			D3D11_MAPPED_SUBRESOURCE mapped{};
			if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return {};
			for (UINT y = 0; y < desc.Height; ++y)
				std::memcpy(pixels.data() + y * desc.Width,
					static_cast<const BYTE*>(mapped.pData) + y * mapped.RowPitch, desc.Width * 4);
			context->Unmap(staging.Get(), 0);
			return pixels;
		}

		struct Scene
		{
			UIRendering renderer;
			FrameTarget target{renderer, FrameTargetKind::ExternalContext};
			BarPenPreviewRenderer preview;
			BarUISetClass statusOwner;
			ButtonFrameRing ring;
			UiShapeClass rounded{0, 0, 24, 20, 5, 5, 2, RGB(45, 90, 170), RGB(255, 255, 255)};
			UiSuperellipseClass super{0, 0, 24, 20, 4, 2, RGB(37, 181, 81), RGB(255, 255, 255)};
			UiSuperellipseClass statusMain{76, 102, 24, 16, 3, 1, RGB(45, 90, 170), std::nullopt};
			UiWordClass word{0, 0, 32, 28, L"Ab", 14, RGB(255, 255, 255)};
			UiSVGClass svg;
			UiPNGClass png;

			bool Initialize()
			{
				// 1×1 不透明青色 PNG，实际经过 PNG 解码及每设备位图上传。
				constexpr BYTE icon[]{
					0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
					0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
					0x08, 0x06, 0x00, 0x00, 0x00, 0x1f, 0x15, 0xc4, 0x89, 0x00, 0x00, 0x00,
					0x0d, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0x10, 0xda, 0x7c, 0xfb,
					0x3f, 0x00, 0x05, 0x1b, 0x02, 0xa0, 0x0f, 0x83, 0xb6, 0xb5, 0x00, 0x00,
					0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
				};
				renderer.SetFrameZoom(1);
				rounded.enable.Initialization(true);
				super.enable.Initialization(true);
				word.enable.Initialization(true);
				rounded.pct.SetDirect(1);
				super.pct.SetDirect(1);
				word.pct.SetDirect(1);
				svg.Initialization(0, 0, std::nullopt, std::nullopt);
				svg.InitializationFromString(LR"(<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16"><rect x="2" y="2" width="12" height="12" fill="#fa8040"/></svg>)");
				svg.enable.Initialization(true);
				svg.w.SetDirect(16); svg.h.SetDirect(16); svg.pct.SetDirect(1);
				png.Initialization(0, 0);
				png.enable.Initialization(true);
				png.w.SetDirect(16); png.h.SetDirect(16); png.pct.SetDirect(1);
				if (!png.InitializationFromMemory(icon, sizeof(icon))) return false;
				// 队首和后排胶囊重叠，实际走圆角几何、矩形遮罩及 CombineWithGeometry。
				Bar::StatusIndicatorSpec first;
				first.key = 1;
				first.text = L"A";
				first.accentArgb = 0xffffaa44;
				auto second = first;
				second.key = 2;
				second.text = L"B";
				second.accentArgb = 0xff66ff88;
				Bar::PublishStatusIndicator(first);
				Bar::PublishStatusIndicator(second);
				Bar::PublishStatusIndicatorProgress(first.key, .625f, false);
				auto& panel = statusOwner.statusIndicator;
				panel.Advance(statusOwner, 1, 1, 1, false, true);
				Bar::StatusIndicatorLayoutInput layout;
				layout.mainCenterX = 76;
				layout.mainCenterY = 102;
				layout.mainWidth = 24;
				layout.mainHeight = 16;
				layout.baseBounds = layout.work = {0, 0, extent, extent};
				panel.Layout(layout, 1);
				return Bar::StatusIndicatorCount() == 2;
			}

			HRESULT Draw(ID2D1DeviceContext* dc, std::uint64_t generation)
			{
				HRESULT hr = target.AttachExternalContext(dc, generation, extent, extent);
				if (FAILED(hr)) return hr;
				dc->SetDpi(96, 96);
				dc->SetTransform(D2D1::IdentityMatrix());
				dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
				dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_ALIASED);
				dc->Clear(D2D1::ColorF(0, 0.f));
				if (!renderer.Shape(dc, rounded, {4, 4}) || !renderer.Superellipse(dc, super, {36, 4})
					|| !renderer.DrawProgressRing(dc, {80, 15}, 10, 3, .625f, RGB(80, 80, 80),
						RGB(255, 210, 0), 1, 1, true) || !renderer.GetRoundStrokeStyle(dc)
					|| !renderer.Word(dc, word, {96, 2}) || !renderer.Svg(dc, svg, {8, 40})
					|| !renderer.Png(dc, png, {40, 40})
					|| !ring.Draw(dc, 64, 32, 32, 32, 5, 1, 1, 1, {0, .6, true}, RGB(60, 210, 100), 1))
					return E_FAIL;
				auto* curve = preview.GetThicknessPreviewPath(renderer, dc);
				auto* fixed = preview.GetThicknessPreviewStrokeStyle(renderer, dc);
				auto* selector = preview.GetThicknessFineDialSelectorGeometry(renderer, dc);
				auto* brush = renderer.ContentSolidBrush(RGB(220, 90, 50));
				if (!curve || !fixed || !selector || !brush) return E_FAIL;
				dc->SetTransform(D2D1::Matrix3x2F::Scale(24, 8) * D2D1::Matrix3x2F::Translation(100, 48));
				dc->DrawGeometry(curve, brush, 2, fixed);
				dc->SetTransform(D2D1::Matrix3x2F::Scale(16, 12) * D2D1::Matrix3x2F::Translation(16, 72));
				dc->FillGeometry(selector, brush);
				dc->SetTransform(D2D1::IdentityMatrix());
				dc->PushAxisAlignedClip(D2D1::RectF(32, 64, extent, extent), D2D1_ANTIALIAS_MODE_ALIASED);
				statusOwner.statusIndicator.Draw(renderer, dc, statusMain, 0);
				dc->PopAxisAlignedClip();
				return svg.cacheDeviceGeneration == generation && png.cacheDeviceGeneration == generation ? S_OK : E_FAIL;
			}
		};

		// 检查各图元独占的区域都有可见像素，防止两边都没画的图元通过整图相等检查。
		bool AllCellsVisible(const Pixels& image)
		{
			if (image.size() != extent * extent) return false;
			for (UINT cell = 0; cell < 9; ++cell)
			{
				const UINT left = cell % 4 * 32, top = cell / 4 * 32;
				bool visible = false;
				for (UINT y = top; y < top + 32 && !visible; ++y)
					for (UINT x = left; x < left + 32; ++x)
						visible |= (image[y * extent + x] >> 24) != 0;
				if (!visible) return false;
			}
			for (UINT y = 64; y < extent; ++y)
				for (UINT x = 32; x < extent; ++x)
					if (image[y * extent + x] >> 24) return true;
			return false;
		}

		struct D2DFrame
		{
			D3D_DRIVER_TYPE driver;
			Pixels pixels;
			D2D1_PIXEL_FORMAT format{};
			float dpiX = 0, dpiY = 0;

			void CaptureTarget(ID2D1Bitmap1* bitmap)
			{
				format = bitmap->GetPixelFormat();
				bitmap->GetDpi(&dpiX, &dpiY);
			}
		};

		bool MatchD2DPixels(const D2DFrame& reference, const D2DFrame& actual)
		{
			if (reference.pixels.size() != actual.pixels.size())
			{
				std::fprintf(stderr, "[Draw3D2D] pixel counts differ reference=%zu actual=%zu\n",
					reference.pixels.size(), actual.pixels.size());
			}
			else
			{
				std::size_t count = 0, left = extent, top = extent, right = 0, bottom = 0;
				int maxChannelDelta = 0;
				for (std::size_t i = 0; i < reference.pixels.size(); ++i)
				{
					const auto expected = reference.pixels[i], observed = actual.pixels[i];
					if (expected == observed) continue;
					const auto x = i % extent, y = i / extent;
					left = (std::min)(left, x);
					top = (std::min)(top, y);
					right = (std::max)(right, x);
					bottom = (std::max)(bottom, y);
					for (unsigned shift = 0; shift < 32; shift += 8)
					{
						const int expectedChannel = (expected >> shift) & 0xffu;
						const int observedChannel = (observed >> shift) & 0xffu;
						maxChannelDelta = (std::max)(maxChannelDelta, std::abs(expectedChannel - observedChannel));
					}
					if (++count <= 8)
						std::fprintf(stderr, "[Draw3D2D] x=%zu y=%zu reference=%08x actual=%08x\n",
							x, y, static_cast<unsigned>(expected), static_cast<unsigned>(observed));
				}
				if (count == 0) return true;
				std::fprintf(stderr, "[Draw3D2D] differing_pixels=%zu max_channel_delta=%d bbox_inclusive=(%zu,%zu)-(%zu,%zu)\n",
					count, maxChannelDelta, left, top, right, bottom);
			}
			const auto logTarget = [](const char* side, const D2DFrame& frame) {
				const char* driver = frame.driver == D3D_DRIVER_TYPE_HARDWARE ? "hardware"
					: frame.driver == D3D_DRIVER_TYPE_WARP ? "warp" : "unknown";
				std::fprintf(stderr, "[Draw3D2D] %s driver=%s target_dpi=%gx%g dxgi_format=%u alpha_mode=%u\n",
					side, driver, frame.dpiX, frame.dpiY,
					static_cast<unsigned>(frame.format.format), static_cast<unsigned>(frame.format.alphaMode));
			};
			logTarget("reference", reference);
			logTarget("actual", actual);
			return false;
		}

		HRESULT CreateHardwareReference(const GraphicsDeviceResources& graphics, GraphicsDeviceResources& reference)
		{
			// 同一适配器上创建第二套设备和工厂，固定光栅器来源，同时保留跨设备缓存验证。
			const HRESULT hr = D3D11CreateDevice(graphics.adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
				D3D11_CREATE_DEVICE_BGRA_SUPPORT, &graphics.featureLevel, 1, D3D11_SDK_VERSION,
				reference.device.GetAddressOf(), nullptr, reference.context.GetAddressOf());
			if (FAILED(hr)) return hr;
			const HRESULT queried = reference.device.As(&reference.dxgiDevice);
			if (FAILED(queried)) return queried;
			return RecreateD2DResources(reference);
		}

		D2DFrame DrawReference(Scene& scene, ID3D11Device* device, ID3D11DeviceContext* context,
			ID2D1DeviceContext* dc, std::uint64_t generation, D3D_DRIVER_TYPE driver)
		{
			D2DFrame frame{driver};
			ComPtr<ID2D1Bitmap1> bitmap;
			// 硬件参照与 Draw3 目标都只用于写入，WARP 沿用 UI3 的原始参照目标。
			const auto options = driver == D3D_DRIVER_TYPE_HARDWARE
				? D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW : D2D1_BITMAP_OPTIONS_TARGET;
			auto properties = D2D1::BitmapProperties1(options,
				D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
			D3D11_TEXTURE2D_DESC desc{};
			desc.Width = desc.Height = extent;
			desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
			desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
			desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
			ComPtr<ID3D11Texture2D> texture;
			ComPtr<IDXGISurface> surface;
			if (FAILED(device->CreateTexture2D(&desc, nullptr, &texture)) || FAILED(texture.As(&surface))
				|| FAILED(dc->CreateBitmapFromDxgiSurface(surface.Get(), &properties, &bitmap))) return frame;
			frame.CaptureTarget(bitmap.Get());
			dc->SetTarget(bitmap.Get());
			dc->BeginDraw();
			const HRESULT sceneResult = scene.Draw(dc, generation);
			const HRESULT ended = dc->EndDraw();
			dc->SetTarget(nullptr);
			if (SUCCEEDED(sceneResult) && SUCCEEDED(ended)) frame.pixels = ReadPixels(device, context, texture.Get());
			return frame;
		}

		Pixels DrawInkMarker(InkRenderer& renderer)
		{
			// 此处故意沿用调用者选择的双 RTV 和视口，能检出 D2D 结束后漏绑任一项。
			renderer.ClearRTV(renderer.layerL0.addRTV.Get(), {0, 0, 0, 0});
			renderer.ClearRTV(renderer.layerL0.retainRTV.Get(), {1, 1, 1, 1});
			const InkPoint line[]{{12, 16, 4, 0}, {54, 16, 4, 1}};
			if (renderer.DrawStroke(line, {1, 0, 0, 1}) != 0) return {};
			renderer.ClearRTV(renderer.backBufferRTV.Get(), {1, 1, 1, 1});
			if (!renderer.ApplyOperatorLayer(renderer.backBufferRTV.Get(), renderer.layerL0,
				RECT{0, 0, extent, extent})) return {};
			renderer.SetOperatorTarget(renderer.layerL0);
			return ReadPixels(renderer.device.Get(), renderer.context.Get(), renderer.backBufferTexture.Get());
		}
	}

	bool ValidateD2DInterop(D3D_DRIVER_TYPE driver, HWND recoveryWindow)
	{
		const HRESULT initialized = Pipeline::Initialize();
		if (!Expect(SUCCEEDED(initialized), "UI3 initialize")) return false;
		struct Shutdown
		{
			bool owns;
			~Shutdown() { if (owns) Pipeline::Shutdown(); }
		} shutdown{initialized == S_OK};
		const auto epoch = Pipeline::GetDeviceEpoch();
		GraphicsDeviceResources graphics;
		const bool hardware = driver == D3D_DRIVER_TYPE_HARDWARE;
		if (!Expect(InitializeGraphicsDevice(graphics, hardware, false) && graphics.driverType == driver
			&& graphics.d2dContext && (graphics.d2dGeneration >> 63) == 1 && (epoch.generation >> 63) == 0,
			"requested driver and disjoint epochs")) return false;
		GraphicsDeviceResources hardwareReference;
		ComPtr<ID2D1DeviceContext> referenceContext;
		if (hardware)
		{
			const HRESULT hr = CreateHardwareReference(graphics, hardwareReference);
			if (FAILED(hr))
			{
				std::fprintf(stderr, "[Draw3D2D] FAIL hardware reference device hr=0x%08lx\n",
					static_cast<unsigned long>(hr));
				return false;
			}
			if (!Expect(hardwareReference.device.Get() != graphics.device.Get()
				&& hardwareReference.d2dDevice.Get() != graphics.d2dDevice.Get()
				&& hardwareReference.d2dGeneration != graphics.d2dGeneration, "independent hardware devices and epochs"))
				return false;
			referenceContext = hardwareReference.d2dContext;
		}
		else if (!Expect(epoch.backend == Pipeline::Backend::Warp && epoch.d2dDevice
			&& SUCCEEDED(epoch.d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &referenceContext)),
			"UI3 WARP reference context")) return false;
		ComPtr<ID2D1Factory> referenceFactory;
		referenceContext->GetFactory(&referenceFactory);
		if (!Expect(referenceFactory && referenceFactory.Get() != graphics.d2dFactory.Get(),
			"independent D2D factories")) return false;
		InkRenderer renderer;
		TransparentPresentationController presenter;
		struct Release
		{
			InkRenderer& renderer;
			TransparentPresentationController& presenter;
			~Release() { presenter.Shutdown(); if (renderer.device) renderer.ReleaseResources(); }
		} release{renderer, presenter};
		if (recoveryWindow)
		{
			TransparentPresentationOptions options;
			options.requireMode = true;
			options.requiredMode = TransparentPresentMode::UlwDirtyRect;
			options.enableHardwareAcceleration = hardware;
			options.allowWarpFallback = false;
			TransparentPresentationCallbacks callbacks;
			// 像素探针的隐藏窗口已带 ULW 样式；这里读回并核对呈现器实际要求的位。
			callbacks.setExtendedStyleFlags = [](void*, HWND window, DWORD set, DWORD clear) {
				const auto style = static_cast<DWORD>(GetWindowLongPtrW(window, GWL_EXSTYLE));
				return (style & set) == set && (style & clear) == 0;
			};
			EnvironmentTarget target{};
			target.primary = recoveryWindow;
			if (!Expect(presenter.Initialize(target, graphics, renderer, extent, extent, callbacks, options) && presenter.D2DAvailable(),
				"presenter for device recovery")) return false;
		}
		else if (!Expect(renderer.Init(graphics.device.Get(), graphics.context.Get(), nullptr, extent, extent, driver, true),
			"offscreen renderer")) return false;

		auto shared = std::make_unique<Scene>();
		auto drawOnly = std::make_unique<Scene>();
		auto referenceOnly = std::make_unique<Scene>();
		if (!Expect(shared->Initialize() && drawOnly->Initialize() && referenceOnly->Initialize(), "scene assets")) return false;
		const auto drawReference = [&](Scene& scene) {
			return hardware
				? DrawReference(scene, hardwareReference.device.Get(), hardwareReference.context.Get(),
					referenceContext.Get(), hardwareReference.d2dGeneration, D3D_DRIVER_TYPE_HARDWARE)
				: DrawReference(scene, epoch.d3dDevice.Get(), epoch.immediateContext.Get(),
					referenceContext.Get(), epoch.generation, D3D_DRIVER_TYPE_WARP);
		};
		const auto reference = drawReference(*referenceOnly);
		if (!Expect(AllCellsVisible(reference.pixels), "reference contains each primitive")) return false;
		const auto render = [&](const auto& draw) {
			auto* texture = renderer.layerL0.addTexture.Get();
			return recoveryWindow ? presenter.DrawD2DToTexture(texture, draw)
				: renderer.DrawD2DToTexture(graphics, texture, draw);
		};
		const auto matchesReference = [&](Scene& scene) {
			D2DFrame actual{graphics.driverType};
			const HRESULT hr = render([&](ID2D1DeviceContext* dc, std::uint64_t generation) {
				ComPtr<ID2D1Image> target;
				dc->GetTarget(&target);
				ComPtr<ID2D1Bitmap1> bitmap;
				if (target && SUCCEEDED(target.As(&bitmap))) actual.CaptureTarget(bitmap.Get());
				return scene.Draw(dc, generation);
			});
			if (FAILED(hr))
			{
				std::fprintf(stderr, "[Draw3D2D] draw hr=0x%08lx\n", static_cast<unsigned long>(hr));
				return false;
			}
			actual.pixels = ReadPixels(graphics.device.Get(), graphics.context.Get(), renderer.layerL0.addTexture.Get());
			return MatchD2DPixels(reference, actual);
		};

		renderer.SetOperatorTarget(renderer.layerL0);
		const Pixels before = DrawInkMarker(renderer);
		if (!Expect(before.size() == extent * extent && before[16 * extent + 24] == 0xffff0000u
			&& before[0] == 0xffffffffu, "D3D marker before D2D")) return false;
		if (!Expect(MatchD2DPixels(reference, drawReference(*shared)), "reference warms shared instances")
			|| !Expect(matchesReference(*shared), "reference to Draw3 with same instances")
			|| !Expect(MatchD2DPixels(reference, drawReference(*shared)), "Draw3 back to reference with same instances")
			|| !Expect(matchesReference(*drawOnly), "Draw3 with independent instances")
			|| !Expect(before == DrawInkMarker(renderer), "D3D marker after D2D")) return false;

		const auto oldContext = graphics.d2dContext;
		const auto oldFactory = graphics.d2dFactory;
		const auto oldD2DDevice = graphics.d2dDevice;
		const auto oldDevice = graphics.device;
		const auto oldGeneration = graphics.d2dGeneration;
		const auto clear = [](ID2D1DeviceContext* dc, std::uint64_t) -> HRESULT {
			dc->Clear(D2D1::ColorF(0, 0.f));
			return S_OK;
		};
		// 后备缓冲的目标位图由渲染器缓存：同一 D2D 设备代次下再次绘制不新建。
		const auto backBufferDraw = [&] { return renderer.DrawD2DToTexture(graphics, renderer.backBufferTexture.Get(), clear); };
		const auto warmTargets = renderer.DrawObjects().d2dTargetBitmaps;
		if (!Expect(SUCCEEDED(backBufferDraw()) && SUCCEEDED(backBufferDraw())
			&& renderer.DrawObjects().d2dTargetBitmaps - warmTargets <= 1, "back buffer target bitmap is reused")) return false;
		const auto cachedTargets = renderer.DrawObjects().d2dTargetBitmaps;
		renderer.injectedD2DEndDrawResult_ = D2DERR_RECREATE_TARGET;
		auto result = render(clear);
		ComPtr<ID2D1Image> oldTarget;
		oldContext->GetTarget(&oldTarget);
		if (!Expect(result == D2DERR_RECREATE_TARGET && !oldTarget && graphics.d2dContext
			&& graphics.d2dContext.Get() != oldContext.Get() && graphics.d2dFactory.Get() != oldFactory.Get()
			&& graphics.device.Get() == oldDevice.Get() && graphics.d2dDevice.Get() != oldD2DDevice.Get()
			&& graphics.d2dGeneration != oldGeneration && matchesReference(*drawOnly)
			&& before == DrawInkMarker(renderer), "recreate D2D and render again")) return false;
		// D2D 设备代次变化：缓存的后备缓冲位图属于旧设备，必须恰好重建一次，之后再次命中。
		// 期间 render(clear) 与 matchesReference 各给 L0 临时建一张，共 +3。
		if (!Expect(SUCCEEDED(backBufferDraw()) && renderer.DrawObjects().d2dTargetBitmaps == cachedTargets + 3
			&& SUCCEEDED(backBufferDraw()) && renderer.DrawObjects().d2dTargetBitmaps == cachedTargets + 3,
			"back buffer target bitmap rebuilt after D2D recreation")) return false;
		if (recoveryWindow)
		{
			// 交换链后备缓冲：D2D 画过之后缩放。缓存位图持有缓冲引用，必须早于 ResizeBuffers 释放，否则缩放失败。
			// 用从不显示的 STATIC 窗口独占一条 flip 交换链（同一 HWND 只能有一条）。
			const HWND window = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, int(extent), int(extent),
				nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
			struct WindowGuard { HWND handle; ~WindowGuard() { if (handle) DestroyWindow(handle); } } windowGuard{window};
			ComPtr<IDXGISwapChain1> chain;
			DXGI_SWAP_CHAIN_DESC1 description{};
			description.Width = description.Height = extent;
			description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
			description.SampleDesc.Count = 1;
			description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
			description.BufferCount = 2;
			description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
			if (window && graphics.factory)
				graphics.factory->CreateSwapChainForHwnd(graphics.device.Get(), window, &description, nullptr, nullptr, chain.GetAddressOf());
			InkRenderer swapRenderer;
			struct SwapGuard { InkRenderer& renderer; ~SwapGuard() { if (renderer.device) renderer.ReleaseResources(); } } swapGuard{swapRenderer};
			const auto drawSwap = [&] { return swapRenderer.DrawD2DToTexture(graphics, swapRenderer.backBufferTexture.Get(), clear); };
			const bool swapReady = chain && swapRenderer.Init(graphics.device.Get(), graphics.context.Get(), chain.Get(), extent, extent, driver, true);
			const bool resized = swapReady && SUCCEEDED(drawSwap()) && swapRenderer.Resize(chain.Get(), extent + 8, extent) && SUCCEEDED(drawSwap());
			// 第二个渲染器共用立即上下文：先释放它（会解绑输出），再恢复主渲染器的输出目标。
			if (swapRenderer.device) swapRenderer.ReleaseResources();
			renderer.SetOperatorTarget(renderer.layerL0);
			if (!Expect(resized, "swap chain back buffer resizes after D2D draw")) return false;
		}

		const auto beforeRemoval = graphics.d2dGeneration;
		renderer.injectedD2DEndDrawResult_ = DXGI_ERROR_DEVICE_REMOVED;
		result = render(clear);
		if (!Expect(result == DXGI_ERROR_DEVICE_REMOVED, "device removal propagated")) return false;
		if (recoveryWindow)
		{
			if (!Expect(presenter.RecoveryPending() && presenter.LastFailure() == result
				&& presenter.RecoverFromRuntimeFailure(), "production device recovery")) return false;
		}
		else
		{
			// 无 HWND 无法恢复呈现会话，单独验证恢复路径实际共用的设备与渲染器初始化。
			renderer.ReleaseResources();
			if (!Expect(InitializeGraphicsDevice(graphics, hardware, false)
				&& renderer.Init(graphics.device.Get(), graphics.context.Get(), nullptr, extent, extent, driver, true),
				"offscreen device recovery")) return false;
		}
		renderer.SetOperatorTarget(renderer.layerL0);
		if (!Expect(graphics.device.Get() != oldDevice.Get() && graphics.d2dGeneration != beforeRemoval
			&& matchesReference(*drawOnly) && before == DrawInkMarker(renderer), "pixels after device recovery")) return false;
		std::fprintf(stderr, "[Draw3D2D] PASS driver=%s hwnd=%d\n", hardware ? "hardware" : "warp", recoveryWindow != nullptr);
		return true;
	}
}

module;

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "Draw3.DiagnosticOutput.h"
#include "Draw3.EraserCursor.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <d3d11.h>
#include <functional>
#include <DirectXMath.h>
#include <iostream>
#include <memory>
#include <mutex>
#include <ratio>
#include <thread>
#include <span>
#include <utility>
#include <vector>
#include <windows.h>
#include <wrl/client.h>

module Inkeys.Drawing.Draw3.renderer;

import Inkeys.Drawing.Draw3.diagnostics;

namespace Inkeys::Drawing::Draw3
{
	// 本实现单元只负责普通笔、荧光笔和瞬态光标 primitive。
	using renderer_detail::GlobalShaderConstants;

	float ClampShapeRoundedCornerRadius(
		const ShapePrimitive& primitive, float configuredRadius) noexcept
	{
		if (!std::isfinite(configuredRadius)) return 0.0f;
		const float halfWidth = std::abs(primitive.end.x - primitive.start.x) * 0.5f;
		const float halfHeight = std::abs(primitive.end.y - primitive.start.y) * 0.5f;
		return std::clamp(configuredRadius, 0.0f, std::min(halfWidth, halfHeight));
	}

	int InkRenderer::DrawStrokeOrDot(std::span<const InkPoint> points, DirectX::XMFLOAT4 color,
		StrokeShape shape, InkOperatorKind operatorKind)
	{
		if (points.empty()) return 0;
		if (points.size() >= 2) return DrawStroke(points, color, shape, operatorKind);

		std::array<InkPoint, 2> dotPoints = {};
		// 圆角工具使用极短胶囊段生成点击圆点；平头笔由独立 primitive 路径处理。
		dotPoints[0] = points.front();
		InkPoint dotEnd = points.front();
		if (shape != StrokeShape::EraseRectSweep)
			dotEnd.x += std::max(0.25f, dotEnd.r * 0.05f);
		dotPoints[1] = dotEnd;
		return DrawStroke(dotPoints, color, shape, operatorKind);
	}

	int InkRenderer::DrawStroke(std::span<const InkPoint> points, DirectX::XMFLOAT4 color,
		StrokeShape shape, InkOperatorKind operatorKind)
	{
		const size_t totalPoints = points.size();
		if (totalPoints < 2) return 0;

		size_t startIndex = 0;
		while (startIndex < totalPoints - 1)
		{
			const size_t remaining = totalPoints - startIndex;
			const size_t batchCount = std::min(remaining, kMaxBufferCapacity);
			// 超大坐标或尺寸可能使单精度运算丢失像素级的裁剪余量。
			constexpr float kSweepGeometryLimit = 65536.0f;
			UINT stripCount = 1;
			if (shape == StrokeShape::RoundCapsule && sweepOnlyStrokeGeometryEnabled_)
			{
				float maxRadius = 0.0f;
				for (const InkPoint& point : points.subspan(startIndex, batchCount))
				{
					if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.r) ||
						point.r < 0.0f || std::abs(point.x) > kSweepGeometryLimit ||
						std::abs(point.y) > kSweepGeometryLimit || point.r > kSweepGeometryLimit)
					{
						maxRadius = 0.0f;
						break;
					}
					maxRadius = (std::max)(maxRadius, point.r);
				}
				// 档位让每条横条高约 6–12 像素，洞周围的阶梯余量随半径线性增长；须与顶点着色器里的档位一致。
				stripCount = maxRadius < 24.0f ? 1 : maxRadius < 48.0f ? 8 : maxRadius < 96.0f ? 16
					: maxRadius < 192.0f ? 32 : 64;
			}
			bool rectHoleMode = false;
			if (shape == StrokeShape::EraseRectSweep && sweepOnlyStrokeGeometryEnabled_ && batchCount >= 3)
			{
				// 矩形扫掠的 r/time 分别存半宽、半高；任一点无效时整批回退。
				float maxHalfExtent = 0.0f;
				for (const InkPoint& point : points.subspan(startIndex, batchCount))
				{
					if (!std::isfinite(point.x) || !std::isfinite(point.y) ||
						!std::isfinite(point.r) || !std::isfinite(point.time) ||
						std::abs(point.x) > kSweepGeometryLimit || std::abs(point.y) > kSweepGeometryLimit ||
						point.r <= 0.0f || point.time <= 0.0f ||
						point.r > kSweepGeometryLimit || point.time > kSweepGeometryLimit)
					{
						maxHalfExtent = 0.0f;
						break;
					}
					maxHalfExtent = (std::max)({ maxHalfExtent, point.r, point.time });
				}
				rectHoleMode = maxHalfExtent >= 24.0f;
			}
			D3D11_MAP mapType = D3D11_MAP_WRITE_NO_OVERWRITE;
			if (useDefaultStructuredUpload_ || !mapNoOverwriteOnDynamicBufferSRV ||
				m_bufferHead + batchCount > kMaxBufferCapacity)
			{
				// 不支持动态 SRV 扩展时每批丢弃；支持时仅在环形缓冲区写满后丢弃。
				mapType = D3D11_MAP_WRITE_DISCARD;
				m_bufferHead = 0;
			}

			const auto bufferOffset = static_cast<uint32_t>(m_bufferHead);
			if (FAILED(UploadStructuredBuffer(inkDataBuffer.Get(), points.data() + startIndex,
				static_cast<UINT>(batchCount * sizeof(InkPoint)), bufferOffset * sizeof(InkPoint), mapType))) return -1;

			D3D11_MAPPED_SUBRESOURCE mapped = {};

			if (FAILED(context->Map(globalCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return -1;
			auto* constants = static_cast<GlobalShaderConstants*>(mapped.pData);
			constants->width = viewportWidth;
			constants->height = viewportHeight;
			constants->color = color;
			constants->shapeType = static_cast<float>(static_cast<uint32_t>(shape));
			constants->bufferOffset = bufferOffset; // 上传后 head 已推进，着色器仍使用本批起点。
			constants->operatorKind = static_cast<uint32_t>(operatorKind);
			constants->padding[0] = 0.0f;
			constants->padding[1] = rectHoleMode ? 1.0f : stripCount == 1 ? 0.0f : static_cast<float>(stripCount);
			constants->padding[2] = 0.0f;
			context->Unmap(globalCB.Get(), 0);

			context->IASetInputLayout(nullptr);
			context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
			context->VSSetShader(vertexShader.Get(), nullptr, 0);
			ID3D11ShaderResourceView* shaderResources[] = { inkDataSRV.Get() };
			context->VSSetShaderResources(0, 1, shaderResources);
			ID3D11Buffer* constantBuffers[] = { globalCB.Get() };
			context->VSSetConstantBuffers(0, 1, constantBuffers);
			context->PSSetShader(pixelShader.Get(), nullptr, 0);
			context->PSSetConstantBuffers(0, 1, constantBuffers); // operatorKind 由像素着色器读取，必须单独绑定到 PS。
			context->OMSetBlendState(operatorBlendOverride_ ? operatorBlendOverride_ : strokeOperatorBlendState.Get(),
				nullptr, 0xFFFFFFFF); // Add 取 MAX、Retain 取 MIN，整笔覆盖率只累计一次。
			context->RSSetState(rasterState.Get());
			const UINT verticesPerSegment = rectHoleMode ? 24 : stripCount == 1 ? 6 : 12 * stripCount;
			context->Draw((static_cast<UINT>(batchCount) - 1) * verticesPerSegment, 0);

			ID3D11ShaderResourceView* nullResources[] = { nullptr };
			context->VSSetShaderResources(0, 1, nullResources);
			// 相邻批次共享一个端点，避免分段处出现断裂。
			startIndex += batchCount - 1;
		}
		return 0;
	}

	int InkRenderer::DrawHighlighterPrimitives(std::span<const HighlighterPrimitive> primitives,
		DirectX::XMFLOAT4 color, InkOperatorKind operatorKind)
	{
		if (primitives.empty()) return 0;

		size_t startIndex = 0;
		while (startIndex < primitives.size())
		{
			const size_t batchCount = std::min(primitives.size() - startIndex, kMaxBufferCapacity);
			if (FAILED(UploadStructuredBuffer(highlighterPrimitiveBuffer.Get(), primitives.data() + startIndex,
				static_cast<UINT>(batchCount * sizeof(HighlighterPrimitive)), 0, D3D11_MAP_WRITE_DISCARD))) return -1;

			D3D11_MAPPED_SUBRESOURCE mapped = {};

			if (FAILED(context->Map(globalCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return -1;
			auto* constants = static_cast<GlobalShaderConstants*>(mapped.pData);
			constants->width = viewportWidth;
			constants->height = viewportHeight;
			constants->color = color;
			constants->shapeType = 3.0f;
			constants->bufferOffset = 0; // 两种上传策略均逐批从零开始，不依赖 NO_OVERWRITE。
			constants->operatorKind = static_cast<uint32_t>(operatorKind);
			context->Unmap(globalCB.Get(), 0);

			context->IASetInputLayout(nullptr);
			context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
			context->VSSetShader(vertexShader.Get(), nullptr, 0);
			ID3D11ShaderResourceView* primitiveResources[] = { highlighterPrimitiveSRV.Get() };
			context->VSSetShaderResources(3, 1, primitiveResources);
			ID3D11Buffer* constantBuffers[] = { globalCB.Get() };
			context->VSSetConstantBuffers(0, 1, constantBuffers);
			context->PSSetShader(pixelShader.Get(), nullptr, 0);
			context->PSSetConstantBuffers(0, 1, constantBuffers);
			context->OMSetBlendState(operatorBlendOverride_ ? operatorBlendOverride_ : strokeOperatorBlendState.Get(),
				nullptr, 0xFFFFFFFF);
			context->RSSetState(rasterState.Get());
			context->Draw(static_cast<UINT>(batchCount) * 6, 0);

			ID3D11ShaderResourceView* nullResource[] = { nullptr };
			context->VSSetShaderResources(3, 1, nullResource);
			startIndex += batchCount;
		}
		return 0;
	}

	void InkRenderer::ConfigureShapePrimitives(float dpiScale) noexcept
	{
		const float scale = std::isfinite(dpiScale) ? std::max(dpiScale, 0.01f) : 1.0f;
		shapeRoundedCornerRadiusPixels_ = kShapeRoundedCornerRadiusAt96Dpi * scale;
	}

	int InkRenderer::DrawShapePrimitives(std::span<const ShapePrimitive> primitives,
		ShapePrimitiveKind kind, DirectX::XMFLOAT4 color, InkOperatorKind operatorKind,
		ID3D11BlendState* blendStateOverride, float cornerRadiusOverride,
		ID3D11RasterizerState* rasterStateOverride)
	{
		if (primitives.empty()) return 0;
		if (kind != ShapePrimitiveKind::WhiteboardBackground && !IsLineShapePrimitive(kind) && !IsRectangleShapePrimitive(kind)) return -1;
		constexpr size_t kMaximumPrimitiveBatch = kMaxBufferCapacity / 2;

		size_t startIndex = 0;
		while (startIndex < primitives.size())
		{
			const size_t batchCount = std::min(
				primitives.size() - startIndex, kMaximumPrimitiveBatch);
			const size_t pointCount = batchCount * 2;
			D3D11_MAP mapType = D3D11_MAP_WRITE_NO_OVERWRITE;
			if (useDefaultStructuredUpload_ || !mapNoOverwriteOnDynamicBufferSRV ||
				m_bufferHead + pointCount > kMaxBufferCapacity)
			{
				// Shape 与普通笔共用动态 SRV，能力不足时也必须逐批从零偏移上传。
				mapType = D3D11_MAP_WRITE_DISCARD;
				m_bufferHead = 0;
			}

			const auto bufferOffset = static_cast<uint32_t>(m_bufferHead);
			if (FAILED(UploadStructuredBuffer(inkDataBuffer.Get(), primitives.data() + startIndex,
				static_cast<UINT>(batchCount * sizeof(ShapePrimitive)), bufferOffset * sizeof(InkPoint), mapType))) return -1;

			if (kind == ShapePrimitiveKind::WhiteboardBackground)
			{
				if (!BindWhiteboardShapeShaders(bufferOffset, color)) return -1;
			}
			else
			{
				D3D11_MAPPED_SUBRESOURCE mapped = {};

				if (FAILED(context->Map(globalCB.Get(), 0,
					D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return -1;
				auto* constants = static_cast<GlobalShaderConstants*>(mapped.pData);
				constants->width = viewportWidth;
				constants->height = viewportHeight;
				constants->color = color;
				constants->shapeType = static_cast<float>(static_cast<uint32_t>(kind));
				constants->bufferOffset = bufferOffset;
				constants->operatorKind = static_cast<uint32_t>(operatorKind);
				constants->padding[0] = cornerRadiusOverride >= 0.0f
					? cornerRadiusOverride : shapeRoundedCornerRadiusPixels_;
				constants->padding[1] = 0.0f;
				constants->padding[2] = 0.0f;
				context->Unmap(globalCB.Get(), 0);

				context->VSSetShader(vertexShader.Get(), nullptr, 0);
				ID3D11Buffer* constantBuffers[] = { globalCB.Get() };
				context->VSSetConstantBuffers(0, 1, constantBuffers);
				context->PSSetShader(pixelShader.Get(), nullptr, 0);
				context->PSSetConstantBuffers(0, 1, constantBuffers);
			}
			context->IASetInputLayout(nullptr);
			context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
			ID3D11ShaderResourceView* shaderResources[] = { inkDataSRV.Get() };
			context->VSSetShaderResources(0, 1, shaderResources);
			context->OMSetBlendState(blendStateOverride ? blendStateOverride
				: operatorBlendOverride_ ? operatorBlendOverride_ : strokeOperatorBlendState.Get(), nullptr, 0xFFFFFFFF);
			// 仅白板纹理 under pass 传入 scissor 光栅状态；其余调用保持原固定状态。
			context->RSSetState(rasterStateOverride ? rasterStateOverride : rasterState.Get());
			context->Draw(static_cast<UINT>(batchCount) * 6, 0);

			ID3D11ShaderResourceView* nullResource[] = { nullptr };
			context->VSSetShaderResources(0, 1, nullResource);
			startIndex += batchCount;
		}
		return 0;
	}

	void InkRenderer::WarmUpShapeShaders() noexcept
	{
		if (!context || !layerL0.addRTV || !layerL0.retainRTV) return;
		D3D11_VIEWPORT savedViewport = {};
		UINT viewportCount = 1;
		context->RSGetViewports(&viewportCount, &savedViewport);
		const D3D11_VIEWPORT emptyViewport = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f };
		context->RSSetViewports(1, &emptyViewport);
		SetOperatorTarget(layerL0);
		const std::array<ShapePrimitive, 1> primitive = { ShapePrimitive{
			{ 0.0f, 0.0f, 2.5f, 0.0f }, { 16.0f, 12.0f, 0.0f, 0.0f } } };
		DrawShapePrimitives(primitive, ShapePrimitiveKind::SolidLine,
			DirectX::XMFLOAT4(1.0f, 0.0f, 0.0f, 1.0f));
		DrawShapePrimitives(primitive, ShapePrimitiveKind::DashedLine,
			DirectX::XMFLOAT4(1.0f, 0.0f, 0.0f, 1.0f));
		DrawShapePrimitives(primitive, ShapePrimitiveKind::OutlineRectangle,
			DirectX::XMFLOAT4(1.0f, 0.0f, 0.0f, 1.0f));
		DrawShapePrimitives(primitive, ShapePrimitiveKind::FilledRectangle,
			DirectX::XMFLOAT4(1.0f, 0.0f, 0.0f, 1.0f));
		context->RSSetViewports(1, &savedViewport);
	}

	HRESULT InkRenderer::DrawCursorTile(ID3D11Texture2D* target, UINT subresource, POINT offset,
		SIZE request, SIZE extent, const std::function<bool()>& draw, Microsoft::WRL::ComPtr<ID3D11RenderTargetView>* cachedView)
	{
		using Microsoft::WRL::ComPtr;
		D3D11_TEXTURE2D_DESC desc{};
		target->GetDesc(&desc);
		D3D11_RENDER_TARGET_VIEW_DESC view{};
		view.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
		const UINT mip = subresource % desc.MipLevels;
		if (desc.ArraySize == 1)
		{
			view.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
			view.Texture2D.MipSlice = mip;
		}
		else
		{
			view.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
			view.Texture2DArray = {mip, subresource / desc.MipLevels, 1};
		}
		// 缓存的 RTV 随调用方的纹理保存（同设备、子资源 0）；DComp 图集每次 BeginDraw 都可能换纹理，不传缓存。
		if (subresource != 0) cachedView = nullptr;
		ComPtr<ID3D11RenderTargetView> rtv;
		if (cachedView) rtv = *cachedView;
		HRESULT hr = S_OK;
		if (!rtv)
		{
			hr = device->CreateRenderTargetView(target, &view, rtv.GetAddressOf());
			if (FAILED(hr)) return hr;
			++drawObjectCounters_.renderTargetViews;
			if (cachedView) *cachedView = rtv;
		}

		ID3D11RenderTargetView* targets[2]{};
		ComPtr<ID3D11RenderTargetView> savedTargets[2];
		context->OMGetRenderTargets(2, targets, nullptr);
		savedTargets[0].Attach(targets[0]);
		savedTargets[1].Attach(targets[1]);
		D3D11_VIEWPORT viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
		D3D11_RECT scissors[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
		UINT viewportCount = ARRAYSIZE(viewports), scissorCount = ARRAYSIZE(scissors);
		context->RSGetViewports(&viewportCount, viewports);
		context->RSGetScissorRects(&scissorCount, scissors);
		const float width = viewportWidth, height = viewportHeight;
		auto savedTexture = std::move(backBufferTexture);
		auto savedView = std::move(backBufferRTV);
		backBufferTexture = target;
		backBufferRTV = rtv;
		try
		{
			// DComp 可能交回图集中的非零偏移和数组切片。整块清除仅用于真正独占整张的目标。
			const RECT surface{0, 0, LONG((std::max)(1u, desc.Width >> mip)), LONG((std::max)(1u, desc.Height >> mip))};
			const RECT dirty{offset.x, offset.y, offset.x + request.cx, offset.y + request.cy};
			if (EqualRect(&surface, &dirty))
				ClearRTV(rtv.Get(), kTransparentLayerClearColor);
			else
			{
				SetScreenSize(float(surface.right), float(surface.bottom));
				if (!ClearInvalidRects(rtv.Get(), {&dirty, 1}, surface)) hr = E_FAIL;
			}
			if (SUCCEEDED(hr))
			{
				viewportWidth = float(extent.cx);
				viewportHeight = float(extent.cy);
				const D3D11_VIEWPORT local{float(offset.x), float(offset.y), viewportWidth, viewportHeight, 0, 1};
				context->RSSetViewports(1, &local);
				if (!draw()) hr = E_FAIL;
			}
		}
		catch (...) { hr = E_FAIL; }
		backBufferTexture = std::move(savedTexture);
		backBufferRTV = std::move(savedView);
		viewportWidth = width;
		viewportHeight = height;
		InvalidateD3DState(targets, {viewports, viewportCount}, {scissors, scissorCount});
		if (FAILED(hr))
		{
			// bool 绘制接口报告失败时保留设备丢失原因，交给呈现器恢复。
			const HRESULT reason = device->GetDeviceRemovedReason();
			if (FAILED(reason)) return reason;
		}
		return hr;
	}

	InkRenderer::EraserCursorPreparation::EraserCursorPreparation(EraserCursorRecipe next, bool measure)
		: recipe(next)
	{
		worker = std::thread([this, measure]
		{
			EraserCursorRaster result;
			using Clock = std::chrono::steady_clock;
			const auto start = measure ? Clock::now() : Clock::time_point{};
			try
			{
				result = RasterizeEraserCursor(recipe.appearance, recipe.shortSidePx,
					ResolveEraserCursorCornerRadius(recipe.baseShortSidePx, recipe.dpiScale, recipe.shortSidePx),
					[this] { return cancelled.load(std::memory_order_relaxed); });
			}
			catch (...) {} // 提前准备分配失败，跨档时仍可按同步路径重试。
			std::unique_lock lock(mutex);
			if (measure) cpuMs = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
			raster = std::move(result);
			finished = true;
			changed.notify_all();
			// 绘制线程可能已经休眠，后台自行释放五秒内没有被取走的 mip 链。
			keepUntil = std::chrono::steady_clock::now() + retention;
			while (!raster.levels.empty() && !cancelled.load() && std::chrono::steady_clock::now() < keepUntil)
			{
				const auto deadline = keepUntil;
				changed.wait_until(lock, deadline, [this] { return cancelled.load(); });
			}
			raster = {};
		});
	}

	InkRenderer::EraserCursorPreparation::~EraserCursorPreparation()
	{
		{
			std::lock_guard lock(mutex);
			cancelled.store(true);
		}
		changed.notify_all();
		worker.join();
	}

	void InkRenderer::PrepareNextEraserCursor(const EraserCursorRecipe& current, float drawShortSide) noexcept
	{
		if (current.shortSidePx < 128 || current.shortSidePx >= 1024 ||
			drawShortSide <= static_cast<float>(current.shortSidePx)) return;
		auto next = current;
		next.shortSidePx *= 2;
		if (eraserPreparation_ && eraserPreparation_->recipe == next)
		{
			std::lock_guard lock(eraserPreparation_->mutex);
			if (!eraserPreparation_->finished) return;
			if (!eraserPreparation_->raster.levels.empty())
			{
				eraserPreparation_->keepUntil = std::chrono::steady_clock::now() + EraserCursorPreparation::retention;
				return;
			}
		}
		eraserPreparation_.reset();
		try { eraserPreparation_ = std::make_unique<EraserCursorPreparation>(next, eraserCursorTimingEnabled_); }
		catch (...) {} // 线程或内存不足时保留当前纹理，实际跨档再同步生成。
	}

	void InkRenderer::InvalidateEraserCursorCache() noexcept
	{
		eraserPreparation_.reset();
		if (context)
		{
			ID3D11ShaderResourceView* empty[] = { nullptr };
			context->PSSetShaderResources(15, 1, empty);
		}
		std::vector<EraserCursorSprite>().swap(eraserCursorSprites_);
	}

	uint32_t InkRenderer::CachedEraserCursorBakeShortSide(const DrawingCursorAppearance& appearance) const noexcept
	{
		for (const auto& sprite : eraserCursorSprites_)
			if (sprite.srv && sprite.recipe.appearance == appearance.eraserCursor)
				return sprite.recipe.shortSidePx;
		return 0;
	}

	InkRenderer::EraserCursorSprite* InkRenderer::EnsureEraserCursorSprite(
		const DrawingCursorAppearance& appearance) noexcept
	{
		if (!device || !eraserCursorSampler_) return nullptr;
		const float drawShortSide = std::min(appearance.width, appearance.height);
		if (!std::isfinite(appearance.eraserBaseShortSide) || appearance.eraserBaseShortSide <= 0.0f ||
			!std::isfinite(appearance.eraserDpiScale) || appearance.eraserDpiScale <= 0.0f)
			return nullptr;
		try
		{
			auto found = std::find_if(eraserCursorSprites_.begin(), eraserCursorSprites_.end(),
				[&](const EraserCursorSprite& sprite) { return sprite.recipe.appearance == appearance.eraserCursor; });
			const EraserCursorRecipe recipe = ResolveEraserCursorRecipe(appearance.eraserCursor,
				appearance.eraserBaseShortSide, appearance.eraserDpiScale, drawShortSide,
				found == eraserCursorSprites_.end() ? nullptr : &found->recipe);
			// 外观、DPI、基准和设备代次均不能借用旧结果；跳过预备档时也只生成实际所需档。
			const bool obsolete = eraserPreparation_ && (eraserPreparation_->recipe.appearance != recipe.appearance ||
				eraserPreparation_->recipe.baseShortSidePx != recipe.baseShortSidePx ||
				eraserPreparation_->recipe.dpiScale != recipe.dpiScale ||
				eraserPreparation_->recipe.shortSidePx < recipe.shortSidePx);
			if (found != eraserCursorSprites_.end() && found->recipe == recipe)
			{
				if (obsolete) eraserPreparation_.reset();
				if (found->srv) PrepareNextEraserCursor(recipe, drawShortSide);
				return found->srv ? &*found : nullptr;
			}
			const uint32_t previousSide = found != eraserCursorSprites_.end() ? found->recipe.shortSidePx : 0;
			const bool sameBase = previousSide && found->recipe.baseShortSidePx == recipe.baseShortSidePx &&
				found->recipe.dpiScale == recipe.dpiScale;
			const uint32_t fromSide = sameBase ? previousSide : ResolveEraserCursorBakeShortSide(recipe.baseShortSidePx, 0);
			const bool expensiveUpgrade = recipe.shortSidePx >= 256 && recipe.shortSidePx > fromSide;
			if (found == eraserCursorSprites_.end())
			{
				eraserCursorSprites_.emplace_back();
				found = eraserCursorSprites_.end() - 1;
			}
			// 先登记尝试配方；失败后等外观/尺寸/DPI或设备变化，避免逐帧重复分配。
			found->texture.Reset();
			found->srv.Reset();
			found->recipe = recipe;
			found->width = found->height = 0;
			const bool measure = eraserCursorTimingEnabled_ && (expensiveUpgrade || (previousSide && previousSide != recipe.shortSidePx));
			const double startMs = measure ? GetQpcTimeMilliseconds() : 0.0;
			if (obsolete) eraserPreparation_.reset();
			bool hit = false;
			EraserCursorRaster raster;
			double cpuMs = -1.0;
			if (eraserPreparation_ && eraserPreparation_->recipe == recipe)
			{
				auto& job = *eraserPreparation_;
				{
					std::unique_lock lock(job.mutex);
					hit = job.finished && !job.raster.levels.empty();
					job.changed.wait(lock, [&job] { return job.finished; });
					raster = std::move(job.raster);
					cpuMs = job.cpuMs;
					job.cancelled.store(true);
				}
				// 唤醒保活中的 worker；跨档命中后直接上传，不在本帧等待线程退出。
				job.changed.notify_one();
			}
			if (raster.levels.empty())
			{
				const double rasterStart = measure ? GetQpcTimeMilliseconds() : 0.0;
				++eraserSyncRasterizations_;
				raster = RasterizeEraserCursor(recipe.appearance, recipe.shortSidePx,
					ResolveEraserCursorCornerRadius(recipe.baseShortSidePx, recipe.dpiScale, recipe.shortSidePx));
				if (measure) cpuMs = GetQpcTimeMilliseconds() - rasterStart;
			}
			if (expensiveUpgrade)
			{
				if (hit) ++eraserPreparationHits_;
				else ++eraserPreparationMisses_;
			}
			if (measure) DiagnosticOutput::Printf(DiagnosticOutput::Stream::Output,
				"[Draw3Diag][eraser-bake] previous=%u next=%u shape=%u pattern=%u cpuMs=%.3f hits=%llu misses=%llu waitMs=%.3f\n",
				previousSide, recipe.shortSidePx, static_cast<unsigned>(recipe.appearance.shape),
				static_cast<unsigned>(recipe.appearance.pattern), cpuMs, eraserPreparationHits_, eraserPreparationMisses_,
				expensiveUpgrade && !hit ? GetQpcTimeMilliseconds() - startMs : 0.0);
			if (raster.levels.empty()) return nullptr;
			std::vector<D3D11_SUBRESOURCE_DATA> initialData(raster.levels.size());
			for (size_t level = 0; level < raster.levels.size(); ++level)
			{
				initialData[level].pSysMem = raster.levels[level].bgra.data();
				initialData[level].SysMemPitch = raster.levels[level].width * 4;
			}
			D3D11_TEXTURE2D_DESC description = {};
			description.Width = raster.levels.front().width;
			description.Height = raster.levels.front().height;
			description.MipLevels = static_cast<UINT>(raster.levels.size());
			description.ArraySize = 1;
			description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
			description.SampleDesc.Count = 1;
			description.Usage = D3D11_USAGE_IMMUTABLE;
			description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
			// Win7 WARP 也直接上传完整 mip，不依赖共享设备或 GenerateMips。
			if (FAILED(device->CreateTexture2D(&description, initialData.data(), texture.GetAddressOf())) ||
				FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, srv.GetAddressOf())))
				return nullptr;
			found->width = description.Width;
			found->height = description.Height;
			found->texture = std::move(texture);
			found->srv = std::move(srv);
			PrepareNextEraserCursor(recipe, drawShortSide);
			return &*found;
		}
		catch (...)
		{
			return nullptr;
		}
	}

	ID3D11ShaderResourceView* InkRenderer::EnsureSystemArrowSprite(
		const std::shared_ptr<const SystemArrowRaster>& arrow) noexcept
	{
		if (systemArrowRaster_ == arrow) return systemArrowSrv_.Get();
		if (!device || !eraserCursorSampler_) return nullptr;
		D3D11_TEXTURE2D_DESC description{};
		description.Width = arrow->size.cx;
		description.Height = arrow->size.cy;
		description.MipLevels = description.ArraySize = 1;
		description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
		description.SampleDesc.Count = 1;
		description.Usage = D3D11_USAGE_IMMUTABLE;
		description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		D3D11_SUBRESOURCE_DATA pixels{ arrow->bgra.data(), description.Width * 4 };
		Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
		if (FAILED(device->CreateTexture2D(&description, &pixels, texture.GetAddressOf())) ||
			FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, srv.GetAddressOf())))
			return nullptr;
		systemArrowRaster_ = arrow;
		systemArrowSrv_ = std::move(srv);
		return systemArrowSrv_.Get();
	}

	bool InkRenderer::DrawTransientDrawingCursor(const DrawingCursorVisual& visual)
	{
		if (!visual.visible) return true;
		// 只在绘制线程采样首个请求及每秒一次；关闭诊断时不查询 GPU 状态或格式化日志。
		static thread_local ULONGLONG previousDiagnosticTick = 0;
		static thread_local bool diagnosticSampled = false;
		bool inspectGpu = false;
		ULONGLONG diagnosticTick = 0;
		if (StartupEnvironmentDiagnosticsEnabled())
		{
			diagnosticTick = GetTickCount64();
			inspectGpu = !diagnosticSampled || diagnosticTick - previousDiagnosticTick >= 1000;
			if (inspectGpu)
			{
				diagnosticSampled = true;
				previousDiagnosticTick = diagnosticTick;
			}
		}
		const auto recordGpu = [&](const char* stage, HRESULT result, bool inspectBindings)
		{
			if (!inspectGpu) return;
			using Microsoft::WRL::ComPtr;
			std::array<D3D11_VIEWPORT, D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE> viewports = {};
			UINT viewportCount = 0;
			ComPtr<ID3D11RenderTargetView> boundRtv;
			ComPtr<ID3D11Resource> boundResource;
			ComPtr<IUnknown> targetIdentity, backBufferIdentity;
			ComPtr<ID3D11VertexShader> boundVs;
			ComPtr<ID3D11PixelShader> boundPs;
			ComPtr<ID3D11Buffer> boundVsCb, boundPsCb;
			ComPtr<ID3D11ShaderResourceView> boundSrv;
			if (inspectBindings && context)
			{
				viewportCount = static_cast<UINT>(viewports.size());
				context->RSGetViewports(&viewportCount, viewports.data());
				context->OMGetRenderTargets(1, boundRtv.GetAddressOf(), nullptr);
				if (boundRtv) boundRtv->GetResource(boundResource.GetAddressOf());
				if (boundResource) boundResource.As(&targetIdentity);
				if (backBufferTexture) backBufferTexture.As(&backBufferIdentity);
				context->VSGetShader(boundVs.GetAddressOf(), nullptr, nullptr);
				context->PSGetShader(boundPs.GetAddressOf(), nullptr, nullptr);
				context->VSGetConstantBuffers(0, 1, boundVsCb.GetAddressOf());
				context->PSGetConstantBuffers(0, 1, boundPsCb.GetAddressOf());
				context->VSGetShaderResources(0, 1, boundSrv.GetAddressOf());
			}
			char line[1536] = {};
			const int length = std::snprintf(line, sizeof(line),
				"[Draw3Diag][cursor-gpu] tick=%llu stage=%s hr=0x%08lx removed=0x%08lx "
				"resources=(ctx:%u,rtv:%u,ink:%u,cb:%u,vs:%u,ps:%u,srv:%u) "
				"bindings=%u vpCount=%u vp=(%.1f,%.1f,%.1f,%.1f,%.2f,%.2f) constants=(%.1f,%.1f) "
				"xy=(%.1f,%.1f) size=(%.1f,%.1f) opacity=%.3f "
				"rtv=%p resource=%p backbuffer=%p targetMatch=%u "
				"bound=(vs:%u,ps:%u,vsCB:%u,psCB:%u,srv:%u) match=(vs:%u,ps:%u,vsCB:%u,psCB:%u,srv:%u)\n",
				static_cast<unsigned long long>(diagnosticTick), stage, static_cast<unsigned long>(result),
				static_cast<unsigned long>(device ? device->GetDeviceRemovedReason() : E_POINTER),
				context ? 1u : 0u, backBufferRTV ? 1u : 0u, inkDataBuffer ? 1u : 0u, globalCB ? 1u : 0u,
				vertexShader ? 1u : 0u, pixelShader ? 1u : 0u, inkDataSRV ? 1u : 0u,
				inspectBindings ? 1u : 0u, viewportCount, viewports[0].TopLeftX, viewports[0].TopLeftY,
				viewports[0].Width, viewports[0].Height, viewports[0].MinDepth, viewports[0].MaxDepth,
				viewportWidth, viewportHeight, visual.x, visual.y, visual.appearance.width,
				visual.appearance.height, visual.appearance.opacity,
				static_cast<void*>(boundRtv.Get()), static_cast<void*>(boundResource.Get()),
				static_cast<void*>(backBufferTexture.Get()),
				targetIdentity && backBufferIdentity && targetIdentity.Get() == backBufferIdentity.Get() ? 1u : 0u,
				boundVs ? 1u : 0u, boundPs ? 1u : 0u, boundVsCb ? 1u : 0u,
				boundPsCb ? 1u : 0u, boundSrv ? 1u : 0u,
				boundVs && boundVs.Get() == vertexShader.Get() ? 1u : 0u,
				boundPs && boundPs.Get() == pixelShader.Get() ? 1u : 0u,
				boundVsCb && boundVsCb.Get() == globalCB.Get() ? 1u : 0u,
				boundPsCb && boundPsCb.Get() == globalCB.Get() ? 1u : 0u,
				boundSrv && boundSrv.Get() == inkDataSRV.Get() ? 1u : 0u);
			// 仅 Draw3 调试开关开启时采样：写入日志 Draw3 通道。
			if (length > 0) DiagnosticOutput::Write(DiagnosticOutput::Target{ DiagnosticOutput::Stream::Output, Inkeys::Log::Channel::Draw3 }, line, static_cast<std::streamsize>(
				std::min(static_cast<size_t>(length), sizeof(line) - 1)));
		};
		if (!IsValidDrawingCursorAppearance(visual.appearance))
		{
			recordGpu("invalid-appearance", E_INVALIDARG, false);
			return false;
		}
		if (!backBufferRTV || !inkDataBuffer || !globalCB)
		{
			recordGpu("missing-resources", E_POINTER, false);
			return false;
		}
		const DrawingCursorAppearance& appearance = visual.appearance;
		const bool eraserSprite = appearance.shape == DrawingCursorShape::EraserSprite;
		const bool arrowSprite = appearance.shape == DrawingCursorShape::Arrow && appearance.systemArrow;
		EraserCursorSprite* sprite = eraserSprite ? EnsureEraserCursorSprite(appearance) : nullptr;
		ID3D11ShaderResourceView* spriteView = sprite ? sprite->srv.Get()
			: arrowSprite ? EnsureSystemArrowSprite(appearance.systemArrow) : nullptr;
		if ((eraserSprite || arrowSprite) && !spriteView) return false;
		const float shapeType = appearance.shape == DrawingCursorShape::Circle ? 4.0f
			: appearance.shape == DrawingCursorShape::Rectangle ? 5.0f
			: appearance.shape == DrawingCursorShape::PenIcon ? 21.0f
			: spriteView ? 24.0f
			: appearance.shape == DrawingCursorShape::Arrow ? 22.0f : 6.0f;
		const float spriteScale = eraserSprite
			? std::min(appearance.width, appearance.height) / sprite->recipe.shortSidePx : 1.0f;
		const float quadHalfWidth = eraserSprite ? sprite->width * 0.5f * spriteScale : appearance.width * 0.5f;
		const float quadHalfHeight = eraserSprite ? sprite->height * 0.5f * spriteScale : appearance.height * 0.5f;
		// 精灵包含透明 AA 留白，整张纹理随形状等比缩放；输入热点仍是原中心。
		const InkPoint cursorData[2] = {
			{ visual.x + appearance.centerOffsetX, visual.y + appearance.centerOffsetY,
				quadHalfWidth, quadHalfHeight },
			{ appearance.outlineWidth, appearance.fillAlpha, appearance.outlineOpacity + 1.0f, appearance.outerOutlineWidth }
		};

		const HRESULT inkUploadResult = UploadStructuredBuffer(inkDataBuffer.Get(), cursorData, sizeof(cursorData),
			0, D3D11_MAP_WRITE_DISCARD);
		if (FAILED(inkUploadResult))
		{
			recordGpu("upload-ink-data", inkUploadResult, false);
			return false;
		}

		D3D11_MAPPED_SUBRESOURCE mapped = {};

		const HRESULT constantsMapResult = context->Map(globalCB.Get(), 0,
			D3D11_MAP_WRITE_DISCARD, 0, &mapped);
		if (FAILED(constantsMapResult))
		{
			recordGpu("map-global-cb", constantsMapResult, false);
			return false;
		}
		auto* constants = static_cast<GlobalShaderConstants*>(mapped.pData);
		constants->width = viewportWidth;
		constants->height = viewportHeight;
		constants->shapeType = shapeType;
		constants->bufferOffset = 0;
		constants->color = DirectX::XMFLOAT4(
			appearance.red, appearance.green, appearance.blue, appearance.opacity);
		constants->operatorKind = static_cast<uint32_t>(InkOperatorKind::Draw);
		constants->padding[0] = appearance.outlineRed;
		constants->padding[1] = appearance.outlineGreen;
		constants->padding[2] = appearance.outlineBlue;
		context->Unmap(globalCB.Get(), 0);

		recordGpu("upload-success", S_OK, false);

		SetOMTarget(backBufferRTV.Get());
		context->IASetInputLayout(nullptr);
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		context->VSSetShader(vertexShader.Get(), nullptr, 0);
		ID3D11ShaderResourceView* shaderResources[] = { inkDataSRV.Get() };
		context->VSSetShaderResources(0, 1, shaderResources);
		ID3D11Buffer* constantBuffers[] = { globalCB.Get() };
		context->VSSetConstantBuffers(0, 1, constantBuffers);
		context->PSSetShader(pixelShader.Get(), nullptr, 0);
		context->PSSetConstantBuffers(0, 1, constantBuffers);
		if (spriteView)
		{
			ID3D11ShaderResourceView* spriteResources[] = { spriteView };
			ID3D11SamplerState* spriteSamplers[] = { eraserCursorSampler_.Get() };
			context->PSSetShaderResources(15, 1, spriteResources);
			context->PSSetSamplers(1, 1, spriteSamplers);
		}
		// Cursor PS 直接输出 premultiplied Add 和 Retain，复用 resolve blend 叠到 backbuffer。
		context->OMSetBlendState(operatorResolveBlendState.Get(), nullptr, 0xFFFFFFFF);
		context->RSSetState(rasterState.Get());
		recordGpu("before-draw", S_OK, true);
		context->Draw(6, 0);
		// Draw 无 HRESULT；这里只证明命令已发出，像素仍由读回诊断独立验证。
		recordGpu("after-draw-issued", S_OK, true);

		ID3D11ShaderResourceView* nullResource[] = { nullptr };
		context->VSSetShaderResources(0, 1, nullResource);
		if (spriteView) context->PSSetShaderResources(15, 1, nullResource);
		return true;
	}

}

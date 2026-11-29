module;

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <algorithm>
#include <cmath>
#include <d3d11_1.h>
#include <DirectXMath.h>
#include <span>
#include <windows.h>
#include "../../Log/Log.h"

module Inkeys.Drawing.Draw3.renderer;

namespace Inkeys::Drawing::Draw3
{
	using renderer_detail::GlobalShaderConstants;
	using renderer_detail::TextureRectShaderConstants;

	namespace
	{
		void ReportOverviewPlaceholderUnavailableOnce() noexcept
		{
			static const bool reported = Inkeys::Log::TryWrite(Inkeys::Log::Level::Warn,
				Inkeys::Log::Module::Draw3, std::nullopt, "概览占位不可用，缺失区域将显示为透明。");
			(void)reported;
		}
	}

	bool InkRenderer::CreateOverviewPlaceholderPipeline() noexcept
	{
		ReleaseOverviewPlaceholderPipeline();
		if (!device) return false;

		D3D11_BUFFER_DESC bufferDescription = {};
		bufferDescription.ByteWidth = sizeof(TextureRectShaderConstants);
		bufferDescription.Usage = D3D11_USAGE_DYNAMIC;
		bufferDescription.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		bufferDescription.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		if (FAILED(device->CreateBuffer(&bufferDescription, nullptr,
			overviewPlaceholderCB_.ReleaseAndGetAddressOf())))
		{
			ReleaseOverviewPlaceholderPipeline();
			ReportOverviewPlaceholderUnavailableOnce();
			return false;
		}

		// 第一遍 dest × f，第二遍 src × (1 − f)·opacity + dest。
		D3D11_BLEND_DESC overviewBlend = {};
		overviewBlend.RenderTarget[0].BlendEnable = TRUE;
		overviewBlend.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
		overviewBlend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
		overviewBlend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
		overviewBlend.RenderTarget[0].SrcBlend = D3D11_BLEND_ZERO;
		overviewBlend.RenderTarget[0].DestBlend = D3D11_BLEND_BLEND_FACTOR;
		overviewBlend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
		overviewBlend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_BLEND_FACTOR;
		if (FAILED(device->CreateBlendState(&overviewBlend, overviewScaleDestBlendState_.ReleaseAndGetAddressOf())))
		{
			ReleaseOverviewPlaceholderPipeline();
			ReportOverviewPlaceholderUnavailableOnce();
			return false;
		}
		overviewBlend.RenderTarget[0].SrcBlend = D3D11_BLEND_BLEND_FACTOR;
		overviewBlend.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
		overviewBlend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_BLEND_FACTOR;
		overviewBlend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
		if (FAILED(device->CreateBlendState(&overviewBlend, overviewAddSourceBlendState_.ReleaseAndGetAddressOf())))
		{
			ReportOverviewPlaceholderUnavailableOnce();
			return false;
		}
		D3D11_SAMPLER_DESC samplerDescription = {};
		samplerDescription.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		samplerDescription.AddressU = D3D11_TEXTURE_ADDRESS_BORDER;
		samplerDescription.AddressV = D3D11_TEXTURE_ADDRESS_BORDER;
		samplerDescription.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;
		samplerDescription.ComparisonFunc = D3D11_COMPARISON_NEVER;
		samplerDescription.MaxLOD = D3D11_FLOAT32_MAX;
		if (FAILED(device->CreateSamplerState(&samplerDescription,
			overviewPlaceholderSampler_.ReleaseAndGetAddressOf())))
		{
			ReportOverviewPlaceholderUnavailableOnce();
			return false;
		}
		return true;
	}

	void InkRenderer::ReleaseOverviewPlaceholderPipeline() noexcept
	{
		overviewScaleDestBlendState_.Reset();
		overviewAddSourceBlendState_.Reset();
		overviewPlaceholderSampler_.Reset();
		overviewPlaceholderCB_.Reset();
	}

	bool InkRenderer::ClearInvalidRects(ID3D11RenderTargetView* target, std::span<const RECT> invalidRects, RECT clip) noexcept
	{
		const float transparent[4] = {};
		for (const RECT& invalid : invalidRects)
		{
			RECT rect = {};
			if (!IntersectRect(&rect, &invalid, &clip)) continue;
			if (context1_) context1_->ClearView(target, transparent, &rect, 1);
			// Win7 旧驱动没有 ClearView，类型 12 同样在矩形内以零覆盖。
			else if (!DrawLaserRectPass(target, rect, 1.0f, 12.0f, nullptr, 0, nullptr)) return false;
		}
		return true;
	}

	bool InkRenderer::CompositeOverviewPlaceholder(const OverviewPlaceholderRequest& request, RECT clip) noexcept
	{
		if (request.invalidRects.empty() && (!request.overview || request.fading.empty())) return true;
		if (!context || !backBufferRTV || viewportWidth <= 0.0f || viewportHeight <= 0.0f) return false;
		clip.left = std::max(0L, clip.left);
		clip.top = std::max(0L, clip.top);
		clip.right = std::min(static_cast<LONG>(viewportWidth), clip.right);
		clip.bottom = std::min(static_cast<LONG>(viewportHeight), clip.bottom);
		if (clip.left >= clip.right || clip.top >= clip.bottom) return true;

		const bool pipelineReady = overviewPlaceholderCB_ && overviewScaleDestBlendState_ &&
			overviewPlaceholderSampler_ && overviewAddSourceBlendState_;
		if (!pipelineReady || !request.overview)
		{
			ReportOverviewPlaceholderUnavailableOnce();
			return ClearInvalidRects(backBufferRTV.Get(), request.invalidRects, clip);
		}

		if (!globalCB || !vertexShader || !pixelShader || !rasterState ||
			!std::isfinite(request.uvScaleX) || !std::isfinite(request.uvScaleY) ||
			!std::isfinite(request.uvOffsetX) || !std::isfinite(request.uvOffsetY) || !std::isfinite(request.opacity)) return false;
		D3D11_MAPPED_SUBRESOURCE mapped = {};
		if (FAILED(context->Map(globalCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
		auto* global = static_cast<GlobalShaderConstants*>(mapped.pData);
		*global = {};
		global->width = viewportWidth;
		global->height = viewportHeight;
		global->shapeType = 20.0f; // 与调试板共用单次线性采样。
		context->Unmap(globalCB.Get(), 0);

		SetOMTarget(backBufferRTV.Get());
		context->IASetInputLayout(nullptr);
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		context->VSSetShader(vertexShader.Get(), nullptr, 0);
		ID3D11Buffer* globalBuffers[] = { globalCB.Get() };
		ID3D11Buffer* overviewBuffers[] = { overviewPlaceholderCB_.Get() };
		context->VSSetConstantBuffers(0, 1, globalBuffers);
		context->VSSetConstantBuffers(3, 1, overviewBuffers);
		context->PSSetShader(pixelShader.Get(), nullptr, 0);
		context->PSSetConstantBuffers(0, 1, globalBuffers);
		context->PSSetConstantBuffers(3, 1, overviewBuffers);
		ID3D11ShaderResourceView* overviewResources[] = { request.overview };
		context->PSSetShaderResources(14, 1, overviewResources);
		ID3D11SamplerState* samplers[] = { overviewPlaceholderSampler_.Get() };
		context->PSSetSamplers(0, 1, samplers);
		context->RSSetState(rasterState.Get());
		const auto setRect = [&](const RECT& rect)
		{
			if (FAILED(context->Map(overviewPlaceholderCB_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
				return false;
			auto* constants = static_cast<TextureRectShaderConstants*>(mapped.pData);
			constants->targetRect = { static_cast<float>(rect.left), static_cast<float>(rect.top),
				static_cast<float>(rect.right), static_cast<float>(rect.bottom) };
			constants->sourceUvRect = {
				rect.left * request.uvScaleX + request.uvOffsetX, rect.top * request.uvScaleY + request.uvOffsetY,
				rect.right * request.uvScaleX + request.uvOffsetX, rect.bottom * request.uvScaleY + request.uvOffsetY };
			constants->padding = {};
			context->Unmap(overviewPlaceholderCB_.Get(), 0);
			return true;
		};
		const auto draw = [&](ID3D11BlendState* blend, float weight)
		{
			const float factors[4] = { weight, weight, weight, weight };
			context->OMSetBlendState(blend, factors, 0xFFFFFFFF);
			context->Draw(6, 0);
		};
		const float opacity = std::clamp(request.opacity, 0.0f, 1.0f);
		bool succeeded = true;
		for (const RECT& invalid : request.invalidRects)
		{
			RECT rect = {};
			if (!IntersectRect(&rect, &invalid, &clip)) continue;
			if (!(succeeded = setRect(rect))) break;
			// 补齐失败可能留下半成品，叠加概览前先清除整个无效域。
			draw(overviewScaleDestBlendState_.Get(), 0.0f);
			RECT covered = {};
			if (!IntersectRect(&covered, &rect, &request.coverage)) continue;
			if (!EqualRect(&covered, &rect) && !(succeeded = setRect(covered))) break;
			draw(overviewAddSourceBlendState_.Get(), opacity);
			if (request.drawnInvalidArea)
				*request.drawnInvalidArea += static_cast<uint64_t>(covered.right - covered.left) * (covered.bottom - covered.top);
		}
		if (succeeded)
		{
			for (const OverviewPlaceholderTile& tile : request.fading)
			{
				RECT rect = {};
				if (!IntersectRect(&rect, &tile.rect, &clip) ||
					!IntersectRect(&rect, &rect, &request.coverage)) continue;
				const float fade = std::clamp(tile.fade, 0.0f, 1.0f);
				if (fade >= 1.0f) continue;
				if (!(succeeded = setRect(rect))) break;
				draw(overviewScaleDestBlendState_.Get(), fade);
				draw(overviewAddSourceBlendState_.Get(), (1.0f - fade) * opacity);
			}
		}

		ID3D11ShaderResourceView* nullResources[] = { nullptr };
		ID3D11Buffer* nullBuffers[] = { nullptr };
		ID3D11SamplerState* nullSamplers[] = { nullptr };
		context->PSSetShaderResources(14, 1, nullResources);
		context->VSSetConstantBuffers(3, 1, nullBuffers);
		context->PSSetConstantBuffers(3, 1, nullBuffers);
		context->PSSetSamplers(0, 1, nullSamplers);
		context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
		return succeeded;
	}
}

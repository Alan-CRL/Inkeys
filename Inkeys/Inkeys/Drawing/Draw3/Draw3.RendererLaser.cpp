module;

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "Draw3.Performance.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <d3d11.h>
#include <DirectXMath.h>
#include <optional>
#include <span>
#include <utility>
#include <windows.h>

module Inkeys.Drawing.Draw3.renderer;

namespace Inkeys::Drawing::Draw3
{
	// 本实现单元集中维护激光 coverage、材质解析和粒子绘制路径。
	using renderer_detail::GlobalShaderConstants;

	namespace
	{
		float ResolveLaserColorChannel(float value, float fallback) noexcept
		{
			return std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : fallback;
		}

		float MixLaserColorWithWhite(float value, float whiteMix) noexcept
		{
			return value + (1.0f - value) * whiteMix;
		}
	}

	void InkRenderer::ConfigureLaserStyle(float dpiScale,
		DirectX::XMFLOAT4 shellColor) noexcept
	{
		const float scale = std::isfinite(dpiScale) ? std::max(dpiScale, 0.01f) : 1.0f;
		const float solidRadius = LaserSolidRadius(scale);
		const float coreRadius = LaserCoreRadius(solidRadius);
		const DirectX::XMFLOAT4 resolvedShellColor(
			ResolveLaserColorChannel(shellColor.x, 1.0f),
			ResolveLaserColorChannel(shellColor.y, 16.0f / 255.0f),
			ResolveLaserColorChannel(shellColor.z, 0.0f), 1.0f);
		LaserStyleConstants next = laserStyleConstants_;
		next.radii = DirectX::XMFLOAT4(
			coreRadius, solidRadius, LaserDiffuseExtent(scale),
			coreRadius * kLaserScatterHalfWidthToCoreRatio);
		next.coreColor = DirectX::XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f);
		// 内侧散射和外缘高光只向白色提亮，实体外框保留用户所选 RGB。
		next.scatterColor = DirectX::XMFLOAT4(
			MixLaserColorWithWhite(resolvedShellColor.x, 0.94f),
			MixLaserColorWithWhite(resolvedShellColor.y, 0.94f),
			MixLaserColorWithWhite(resolvedShellColor.z, 0.94f), 0.94f);
		next.borderColor = DirectX::XMFLOAT4(
			resolvedShellColor.x, resolvedShellColor.y, resolvedShellColor.z, 0.98f);
		next.edgeColor = DirectX::XMFLOAT4(
			MixLaserColorWithWhite(resolvedShellColor.x, 0.43f),
			MixLaserColorWithWhite(resolvedShellColor.y, 0.43f),
			MixLaserColorWithWhite(resolvedShellColor.z, 0.43f), 0.72f);
		// 漫反射在实体边界达到满 alpha；edgeColor.a 只控制提亮色的 RGB 混合强度。
		next.glowColor = DirectX::XMFLOAT4(
			resolvedShellColor.x, resolvedShellColor.y, resolvedShellColor.z, 1.0f);
		// x 由每次 resolve 写入；z/w 是实体外侧漫反射曲线的边缘高亮阈值。
		next.parameters = DirectX::XMFLOAT4(
			laserStyleConstants_.parameters.x, scale, 0.20f, 0.29f);
		if (std::memcmp(&next, &laserStyleConstants_, sizeof(next)) == 0) return;
		laserStyleConstants_ = next;
		++laserStyleGeneration_;
		if (laserStyleGeneration_ == 0) laserStyleGeneration_ = 1;
		laserStyleCacheValid_ = false;
	}

	void InkRenderer::ConfigureLaserParticles(
		const LaserParticleConfig& configuration) noexcept
	{
		laserParticleSystem_.Configure(configuration);
	}

	bool InkRenderer::VisitCanvasPixels(CanvasPixelVisitor visitor, void* visitorContext, std::span<const RECT> invalidRects,
		Microsoft::WRL::ComPtr<ID3D11Texture2D>* sampledCopy)
	{
		if (!visitor || !device || !context || !layerL2Texture) return false;
		NormalizeL2();
		D3D11_TEXTURE2D_DESC description = {};
		layerL2Texture->GetDesc(&description);
		description.Usage = D3D11_USAGE_STAGING;
		description.BindFlags = 0;
		description.CPUAccessFlags = D3D11_CPU_ACCESS_READ | (invalidRects.empty() ? 0 : D3D11_CPU_ACCESS_WRITE);
		description.MiscFlags = 0;
		// 读回纹理只在本次清空事务使用。
		Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
		if (FAILED(PerformanceGraphicsCall(performance_, PerformanceGraphicsOperation::Other, PerformanceGraphicsRole::StagingReadback,
			"visit_canvas_pixels_create_texture2_d_1", [&] { return TraceArguments(); },
			[&] { return device->CreateTexture2D(&description, nullptr, staging.GetAddressOf()); }))) return false;
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Copy, PerformanceGraphicsRole::StagingReadback,
			"visit_canvas_pixels_copy_resource_1", [&] { return TraceArguments(nullptr, 0, 0, layerL2Texture.Get()); },
			[&] { context->CopyResource(staging.Get(), layerL2Texture.Get()); });
		D3D11_MAPPED_SUBRESOURCE mapped = {};
		const auto access = invalidRects.empty() ? D3D11_MAP_READ : D3D11_MAP_READ_WRITE;
		if (FAILED(PerformanceGraphicsCall(performance_, PerformanceGraphicsOperation::Map, PerformanceGraphicsRole::StagingReadback,
			"visit_canvas_pixels_map_staging_readback", [&] {
				auto arguments = TraceArguments();
				arguments.mapType = access;
				return arguments;
			}, [&] { return context->Map(staging.Get(), 0, access, 0, &mapped); }))) return false;
		const RECT canvas = { 0, 0, static_cast<LONG>(description.Width), static_cast<LONG>(description.Height) };
		for (const RECT& invalid : invalidRects)
		{
			RECT rect = {};
			if (!IntersectRect(&rect, &invalid, &canvas)) continue;
			for (LONG y = rect.top; y < rect.bottom; ++y)
			{
				auto* row = static_cast<uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch;
				std::memset(row + rect.left * sizeof(uint32_t), 0, (rect.right - rect.left) * sizeof(uint32_t));
			}
		}
		try
		{
			visitor(visitorContext, static_cast<const uint32_t*>(mapped.pData), mapped.RowPitch,
				description.Width, description.Height);
		}
		catch (...)
		{
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Unmap, PerformanceGraphicsRole::StagingReadback,
				"visit_canvas_pixels_unmap_1", [&] { return TraceArguments(); },
				[&] { context->Unmap(staging.Get(), 0); });
			throw;
		}
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Unmap, PerformanceGraphicsRole::StagingReadback,
			"visit_canvas_pixels_unmap_2", [&] { return TraceArguments(); },
			[&] { context->Unmap(staging.Get(), 0); });
		if (sampledCopy) *sampledCopy = std::move(staging);
		return true;
	}

	void InkRenderer::ReleaseIdleLaserParticles() noexcept
	{
		laserParticleSystem_.ReleaseIdleResources();
	}

	void InkRenderer::ReleaseIdleLaserDriftPool() noexcept
	{
		laserParticleSystem_.ReleaseIdleDriftPool();
	}

	bool InkRenderer::CaptureCanvasClearSnapshot(std::span<const RECT> invalidRects, ID3D11Texture2D* sampledCopy)
	{
		if (!device || !context || !layerL2Texture) return false;
		if (!sampledCopy) NormalizeL2();
		ID3D11Texture2D* source = sampledCopy ? sampledCopy : layerL2Texture.Get();
		D3D11_TEXTURE2D_DESC description = {};
		source->GetDesc(&description);
		description.Usage = D3D11_USAGE_DEFAULT;
		description.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
		description.CPUAccessFlags = 0;
		description.MiscFlags = 0;
		D3D11_TEXTURE2D_DESC existing = {};
		if (canvasClearSnapshot_) canvasClearSnapshot_->GetDesc(&existing);
		// 上一次清空的过渡还没结束就再次清空：尺寸相同时直接复用那张纹理。
		if (!canvasClearSnapshotSRV_ || existing.Width != description.Width || existing.Height != description.Height)
		{
			ReleaseCanvasClearSnapshot();
			if (FAILED(TraceCreateResource(canvasClearSnapshot_, PerformanceGraphicsRole::SnapshotTexture, "capture_canvas_clear_snapshot_create_texture2_d_1",
				[&] { return device->CreateTexture2D(&description, nullptr, canvasClearSnapshot_.GetAddressOf()); })) ||
				FAILED(PerformanceGraphicsCall(performance_, PerformanceGraphicsOperation::Other, PerformanceGraphicsRole::Other,
					"capture_canvas_clear_snapshot_create_shader_resource_view_1", [&] { return TraceArguments(); },
					[&] { return device->CreateShaderResourceView(canvasClearSnapshot_.Get(), nullptr,
						canvasClearSnapshotSRV_.GetAddressOf()); })))
			{
				ReleaseCanvasClearSnapshot();
				return false;
			}
		}
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Copy, PerformanceGraphicsRole::SnapshotTexture,
			"capture_canvas_clear_snapshot_copy_resource_1", [&] { return TraceArguments(canvasClearSnapshot_.Get(), 0, 0, sampledCopy ? nullptr : source); },
			[&] { context->CopyResource(canvasClearSnapshot_.Get(), source); });
		if (!sampledCopy && !invalidRects.empty())
		{
			Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target;
			const RECT canvas = { 0, 0, static_cast<LONG>(description.Width), static_cast<LONG>(description.Height) };
			if (FAILED(PerformanceGraphicsCall(performance_, PerformanceGraphicsOperation::Other, PerformanceGraphicsRole::Other,
				"capture_canvas_clear_snapshot_create_render_target_view_1", [&] { return TraceArguments(); },
				[&] { return device->CreateRenderTargetView(canvasClearSnapshot_.Get(), nullptr, target.GetAddressOf()); })) ||
				!ClearInvalidRects(target.Get(), invalidRects, canvas))
			{
				ReleaseCanvasClearSnapshot();
				return false;
			}
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::LayerTexture,
				"capture_canvas_clear_snapshot_o_m_set_render_targets_1", [&] { return TraceArguments(); },
				[&] { context->OMSetRenderTargets(0, nullptr, nullptr); });
		}
		return true;
	}

	bool InkRenderer::ResolveCanvasClearSnapshot(ID3D11RenderTargetView* dstRTV, RECT rect,
		const LaserDissolveFront& front)
	{
		if (!canvasClearSnapshotSRV_) return false;
		// 画布层与已烘激光颜色一样是预乘颜色，类型 11 的“采样 × 碎裂遮罩”可以原样复用，不需要新的着色器分支。
		return DrawLaserRectPass(dstRTV, rect, 1.0f, 11.0f, canvasClearSnapshotSRV_.Get(), 6,
			operatorResolveBlendState.Get(), nullptr, 0, front);
	}

	void InkRenderer::ReleaseCanvasClearSnapshot() noexcept
	{
		if (performance_) performance_->RetireResource(canvasClearSnapshot_.Get());
		canvasClearSnapshotSRV_.Reset();
		canvasClearSnapshot_.Reset();
	}

	void InkRenderer::PrepareLaserParticles() noexcept
	{
		if (!context || !backBufferRTV || !laserParticleSystem_.Prepare()) return;
		// 与 WarmUpLaserShaders 相同的做法：零宽高视口下提交一次真实绘制，驱动现在就编译粒子着色器。
		D3D11_VIEWPORT savedViewport = {};
		UINT viewportCount = 1;
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Other, PerformanceGraphicsRole::Other,
			"prepare_laser_particles_r_s_get_viewports_1", [&] { return TraceArguments(); },
			[&] { context->RSGetViewports(&viewportCount, &savedViewport); });
		const D3D11_VIEWPORT emptyViewport = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f };
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
			"prepare_laser_particles_r_s_set_viewports_1", [&] { return TraceArguments(); },
			[&] { context->RSSetViewports(1, &emptyViewport); });
		SetOMTarget(backBufferRTV.Get());
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
			"prepare_laser_particles_o_m_set_blend_state_1", [&] { return TraceArguments(); },
			[&] { context->OMSetBlendState(operatorResolveBlendState.Get(), nullptr, 0xFFFFFFFF); });
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
			"prepare_laser_particles_r_s_set_state_1", [&] { return TraceArguments(); },
			[&] { context->RSSetState(rasterState.Get()); });
		laserParticleSystem_.WarmUp();
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
			"prepare_laser_particles_v_s_set_shader_1", [&] { return TraceArguments(); },
			[&] { context->VSSetShader(vertexShader.Get(), nullptr, 0); });
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
			"prepare_laser_particles_p_s_set_shader_1", [&] { return TraceArguments(); },
			[&] { context->PSSetShader(pixelShader.Get(), nullptr, 0); });
		ID3D11Buffer* constantBuffers[] = { globalCB.Get(), laserStyleCB.Get() };
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::GlobalConstants,
			"prepare_laser_particles_v_s_set_constant_buffers_1", [&] { return TraceArguments(constantBuffers[0], 0, 0, nullptr, 0, ARRAYSIZE(constantBuffers)); },
			[&] { context->VSSetConstantBuffers(0, ARRAYSIZE(constantBuffers), constantBuffers); });
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
			"prepare_laser_particles_r_s_set_viewports_2", [&] { return TraceArguments(); },
			[&] { context->RSSetViewports(1, &savedViewport); });
	}

	bool InkRenderer::LaserParticlesAvailable() const noexcept
	{
		return laserParticleSystem_.IsAvailable();
	}

	bool InkRenderer::HasActiveLaserParticles() const noexcept
	{
		return laserParticleSystem_.ActiveRange(LaserParticlePass::OverBody).count != 0 ||
			laserParticleSystem_.ActiveRange(LaserParticlePass::UnderBody).count != 0;
	}

	bool InkRenderer::SetLaserParticleLimit(LaserParticleLimit limit) noexcept
	{
		const auto previous = laserParticleSystem_.EffectiveLimit();
		laserParticleSystem_.SetLimit(limit);
		return laserParticleSystem_.EffectiveLimit() != previous;
	}

	uint32_t InkRenderer::LaserParticleMaximumSeeds() const noexcept
	{
		return laserParticleSystem_.MaximumSeeds();
	}

	uint32_t InkRenderer::PrepareLaserDriftPool() noexcept
	{
		return laserParticleSystem_.PrepareDriftPool();
	}

	LaserParticleStepResult InkRenderer::StepLaserParticles(int64_t nowQpc, int64_t qpcFrequency,
		std::span<const LaserParticleSeed> trailSeeds, std::span<const LaserDriftParticle> plainDrift,
		std::span<const LaserDriftParticle> dissolveDrift, float dipPerPixel,
		LaserDissolveParticleControl dissolve, const LaserClearSpawnRequest* clearSpawn) noexcept
	{
		if (!clearSpawn)
			return laserParticleSystem_.Step(nowQpc, qpcFrequency, trailSeeds, plainDrift, dissolveDrift, dipPerPixel, dissolve);

		auto request = *clearSpawn;
		request.snapshot = canvasClearSnapshotSRV_.Get();
		if (request.snapshot) UnbindLaserCoverageShaderResources(); // 快照由碎裂绘制使用 PS t6。
		return laserParticleSystem_.Step(nowQpc, qpcFrequency, trailSeeds, plainDrift, dissolveDrift,
			dipPerPixel, dissolve, &request);
	}

	bool InkRenderer::GpuClearSpawnAvailable() noexcept
	{
		return laserParticleSystem_.GpuClearSpawnAvailable();
	}

	std::optional<LaserClearSpawnReadback> InkRenderer::PollClearSpawn() noexcept
	{
		return laserParticleSystem_.PollClearSpawn();
	}

	void InkRenderer::RemoveLaserParticleGroup(uint32_t group, bool endDissolve) noexcept
	{
		laserParticleSystem_.RemoveGroup(group, endDissolve);
	}

	void InkRenderer::ResetLaserParticles() noexcept
	{
		laserParticleSystem_.Reset();
	}

	bool InkRenderer::UpdateLaserStyleConstants(float opacity, const LaserDissolveFront& front)
	{
		if (!laserStyleCB) return false;
		const float clampedOpacity = std::clamp(opacity, 0.0f, 1.0f);
		const LaserDissolveFront effectiveFront = front.progress > 0.0f ? front : LaserDissolveFront{};
		if (laserStyleCacheValid_ &&
			uploadedLaserStyleGeneration_ == laserStyleGeneration_ &&
			uploadedLaserStyleOpacity_ == clampedOpacity && uploadedLaserDissolveFront_ == effectiveFront)
			return true;
		laserStyleConstants_.parameters.x = clampedOpacity;
		laserStyleConstants_.dissolveProjection = DirectX::XMFLOAT4(effectiveFront.directionX,
			effectiveFront.directionY, effectiveFront.projectionMinimum, effectiveFront.inverseProjectionSpan);
		laserStyleConstants_.dissolveEdge = DirectX::XMFLOAT4(effectiveFront.progress,
			kLaserDissolveParameters.noiseAmplitude, kLaserDissolveParameters.edgeHalfWidth, 0.0f);
		D3D11_MAPPED_SUBRESOURCE mapped = {};
		if (FAILED(PerformanceMap(performance_, context.Get(), laserStyleCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped,
			0, PerformanceGraphicsRole::LaserData, "update_laser_style_constants_map_laser_data", performancePass_)))
		{
			laserStyleCacheValid_ = false;
			return false;
		}
		PerformanceScope performanceCopy(performance_, PerformanceStage::UploadCopy);
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::WriteCopy, PerformanceGraphicsRole::LaserData,
			"update_laser_style_constants_memcpy_laser_data", [&] { return TraceArguments(laserStyleCB.Get(), sizeof(laserStyleConstants_)); },
			[&] { std::memcpy(mapped.pData, &laserStyleConstants_, sizeof(laserStyleConstants_)); });
		performanceCopy.Finish();
		if (performance_) performance_->CopiedBytes(sizeof(laserStyleConstants_));
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Unmap, PerformanceGraphicsRole::LaserData,
			"update_laser_style_constants_unmap_1", [&] { return TraceArguments(laserStyleCB.Get()); },
			[&] { context->Unmap(laserStyleCB.Get(), 0); });
		uploadedLaserStyleGeneration_ = laserStyleGeneration_;
		uploadedLaserStyleOpacity_ = clampedOpacity;
		uploadedLaserDissolveFront_ = effectiveFront;
		laserStyleCacheValid_ = true;
		return true;
	}

	int InkRenderer::DrawLaserCoverage(
		std::span<const InkPoint> points, RECT scissorRect)
	{
		if (points.empty()) return 0;
		if (!UpdateLaserStyleConstants(1.0f)) return -1;
		scissorRect.left = std::max(0L, scissorRect.left);
		scissorRect.top = std::max(0L, scissorRect.top);
		scissorRect.right = std::min(
			static_cast<LONG>(viewportWidth), scissorRect.right);
		scissorRect.bottom = std::min(
			static_cast<LONG>(viewportHeight), scissorRect.bottom);
		const bool useScissor = scissorRect.left < scissorRect.right &&
			scissorRect.top < scissorRect.bottom && laserScissorRasterState;
		std::array<InkPoint, 2> dotPoints = {};
		std::span<const InkPoint> drawPoints = points;
		if (points.size() == 1)
		{
			dotPoints[0] = points.front();
			InkPoint dotEnd = points.front();
			dotEnd.x += 0.25f;
			dotPoints[1] = dotEnd;
			drawPoints = dotPoints;
		}

		size_t startIndex = 0;
		while (startIndex + 1 < drawPoints.size())
		{
			const size_t remaining = drawPoints.size() - startIndex;
			const size_t batchCount = std::min(remaining, kMaxBufferCapacity);
			if (FAILED(UploadStructuredBuffer(inkDataBuffer.Get(), drawPoints.data() + startIndex,
				static_cast<UINT>(batchCount * sizeof(InkPoint)), 0, D3D11_MAP_WRITE_DISCARD,
				PerformanceGraphicsRole::InkData, "draw_laser_coverage_map_ink_data", "draw_laser_coverage_memcpy_ink_data",
				"draw_laser_coverage_unmap_1", "draw_laser_coverage_update_ink_data"))) return -1;
			D3D11_MAPPED_SUBRESOURCE mapped = {};

			if (FAILED(PerformanceMap(performance_, context.Get(), globalCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped,
				0, PerformanceGraphicsRole::GlobalConstants, "draw_laser_coverage_map_global_constants", performancePass_))) return -1;
			auto* constants = static_cast<GlobalShaderConstants*>(mapped.pData);
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::WriteConstant, PerformanceGraphicsRole::GlobalConstants,
				"draw_laser_coverage_field_write_global_constants", [&] { return TraceArguments(globalCB.Get(), 36); }, [&] {
				constants->width = viewportWidth;
				constants->height = viewportHeight;
				constants->shapeType = 7.0f;
				constants->bufferOffset = 0;
				constants->color = {};
				constants->operatorKind = static_cast<uint32_t>(InkOperatorKind::Draw);
			});
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Unmap, PerformanceGraphicsRole::GlobalConstants,
				"draw_laser_coverage_unmap_2", [&] { return TraceArguments(globalCB.Get()); },
				[&] { context->Unmap(globalCB.Get(), 0); });

			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
				"draw_laser_coverage_i_a_set_input_layout_1", [&] { return TraceArguments(); },
				[&] { context->IASetInputLayout(nullptr); });
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
				"draw_laser_coverage_i_a_set_primitive_topology_1", [&] { return TraceArguments(); },
				[&] { context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); });
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
				"draw_laser_coverage_v_s_set_shader_1", [&] { return TraceArguments(); },
				[&] { context->VSSetShader(vertexShader.Get(), nullptr, 0); });
			ID3D11ShaderResourceView* inkResources[] = { inkDataSRV.Get() };
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::LayerTexture,
				"draw_laser_coverage_v_s_set_shader_resources_1", [&] { return TraceArguments(TraceViewResource(inkResources[0]), 0, 0, nullptr, 0, 1); },
				[&] { context->VSSetShaderResources(0, 1, inkResources); });
			ID3D11Buffer* constantBuffers[] = { globalCB.Get(), laserStyleCB.Get() };
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::GlobalConstants,
				"draw_laser_coverage_v_s_set_constant_buffers_1", [&] { return TraceArguments(constantBuffers[0], 0, 0, nullptr, 0, ARRAYSIZE(constantBuffers)); },
				[&] { context->VSSetConstantBuffers(0, ARRAYSIZE(constantBuffers), constantBuffers); });
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
				"draw_laser_coverage_p_s_set_shader_1", [&] { return TraceArguments(); },
				[&] { context->PSSetShader(pixelShader.Get(), nullptr, 0); });
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::GlobalConstants,
				"draw_laser_coverage_p_s_set_constant_buffers_1", [&] { return TraceArguments(constantBuffers[0], 0, 0, nullptr, 0, ARRAYSIZE(constantBuffers)); },
				[&] { context->PSSetConstantBuffers(0, ARRAYSIZE(constantBuffers), constantBuffers); });
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
				"draw_laser_coverage_o_m_set_blend_state_1", [&] { return TraceArguments(); },
				[&] { context->OMSetBlendState(laserCoverageBlendState.Get(), nullptr, 0xFFFFFFFF); });
			if (useScissor)
			{
				PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
					"draw_laser_coverage_r_s_set_scissor_rects_1", [&] { return TraceArguments(); },
					[&] { context->RSSetScissorRects(1, &scissorRect); });
				PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
					"draw_laser_coverage_r_s_set_state_1", [&] { return TraceArguments(); },
					[&] { context->RSSetState(laserScissorRasterState.Get()); });
			}
			else
			{
				PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
					"draw_laser_coverage_r_s_set_state_2", [&] { return TraceArguments(); },
					[&] { context->RSSetState(rasterState.Get()); });
			}
			PerformanceCall(performance_, PerformanceStage::DrawSubmit, [&] {
				PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Draw, PerformanceGraphicsRole::InkData,
					"draw_laser_coverage_draw_1", [&] { return TraceArguments(inkDataBuffer.Get(), 0, 0, nullptr, (static_cast<UINT>(batchCount) - 1) * 6, 1); },
					[&] { context->Draw((static_cast<UINT>(batchCount) - 1) * 6, 0); });
			});
			if (performance_) performance_->Draw();
			if (useScissor)
				PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
					"draw_laser_coverage_r_s_set_state_3", [&] { return TraceArguments(); },
					[&] { context->RSSetState(rasterState.Get()); });

			ID3D11ShaderResourceView* nullResource[] = { nullptr };
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::LayerTexture,
				"draw_laser_coverage_v_s_set_shader_resources_2", [&] { return TraceArguments(TraceViewResource(nullResource[0]), 0, 0, nullptr, 0, 1); },
				[&] { context->VSSetShaderResources(0, 1, nullResource); });
			startIndex += batchCount - 1;
		}
		return 0;
	}

	bool InkRenderer::DrawLaserRectPass(ID3D11RenderTargetView* dstRTV, RECT rect,
		float opacity, float shapeType, ID3D11ShaderResourceView* source,
		UINT sourceSlot, ID3D11BlendState* blendState,
		ID3D11ShaderResourceView* secondarySource, UINT secondarySourceSlot, const LaserDissolveFront& front)
	{
		if (!dstRTV) return false;
		rect.left = std::max(0L, rect.left);
		rect.top = std::max(0L, rect.top);
		rect.right = std::min(static_cast<LONG>(viewportWidth), rect.right);
		rect.bottom = std::min(static_cast<LONG>(viewportHeight), rect.bottom);
		if (rect.left >= rect.right || rect.top >= rect.bottom) return true;
		if (!UpdateLaserStyleConstants(opacity, front)) return false;

		D3D11_MAPPED_SUBRESOURCE mapped = {};
		if (FAILED(PerformanceMap(performance_, context.Get(), globalCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped,
			0, PerformanceGraphicsRole::GlobalConstants, "draw_laser_rect_pass_map_global_constants", performancePass_))) return false;
		auto* constants = static_cast<GlobalShaderConstants*>(mapped.pData);
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::WriteConstant, PerformanceGraphicsRole::GlobalConstants,
			"draw_laser_rect_pass_field_write_global_constants", [&] { return TraceArguments(globalCB.Get(), 36); }, [&] {
			constants->width = viewportWidth;
			constants->height = viewportHeight;
			constants->shapeType = shapeType;
			constants->bufferOffset = 0;
			constants->color = DirectX::XMFLOAT4(
				static_cast<float>(rect.left), static_cast<float>(rect.top),
				static_cast<float>(rect.right), static_cast<float>(rect.bottom));
			constants->operatorKind = static_cast<uint32_t>(InkOperatorKind::Draw);
		});
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Unmap, PerformanceGraphicsRole::GlobalConstants,
			"draw_laser_rect_pass_unmap_1", [&] { return TraceArguments(globalCB.Get()); },
			[&] { context->Unmap(globalCB.Get(), 0); });

		// 先解绑 t6-t9，再把其中任意一张 Laser 纹理安全地切换为 RTV。
		UnbindLaserCoverageShaderResources();
		SetOMTarget(dstRTV);
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
			"draw_laser_rect_pass_i_a_set_input_layout_1", [&] { return TraceArguments(); },
			[&] { context->IASetInputLayout(nullptr); });
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
			"draw_laser_rect_pass_i_a_set_primitive_topology_1", [&] { return TraceArguments(); },
			[&] { context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); });
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
			"draw_laser_rect_pass_v_s_set_shader_1", [&] { return TraceArguments(); },
			[&] { context->VSSetShader(vertexShader.Get(), nullptr, 0); });
		ID3D11Buffer* constantBuffers[] = { globalCB.Get(), laserStyleCB.Get() };
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::GlobalConstants,
			"draw_laser_rect_pass_v_s_set_constant_buffers_1", [&] { return TraceArguments(constantBuffers[0], 0, 0, nullptr, 0, ARRAYSIZE(constantBuffers)); },
			[&] { context->VSSetConstantBuffers(0, ARRAYSIZE(constantBuffers), constantBuffers); });
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
			"draw_laser_rect_pass_p_s_set_shader_1", [&] { return TraceArguments(); },
			[&] { context->PSSetShader(pixelShader.Get(), nullptr, 0); });
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::GlobalConstants,
			"draw_laser_rect_pass_p_s_set_constant_buffers_1", [&] { return TraceArguments(constantBuffers[0], 0, 0, nullptr, 0, ARRAYSIZE(constantBuffers)); },
			[&] { context->PSSetConstantBuffers(0, ARRAYSIZE(constantBuffers), constantBuffers); });
		if (source && sourceSlot >= 6 && sourceSlot <= 9)
		{
			ID3D11ShaderResourceView* sourceResources[] = { source };
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::LayerTexture,
				"draw_laser_rect_pass_p_s_set_shader_resources_1", [&] { return TraceArguments(TraceViewResource(sourceResources[0]), 0, 0, nullptr, sourceSlot, 1); },
				[&] { context->PSSetShaderResources(sourceSlot, 1, sourceResources); });
			ID3D11SamplerState* samplers[] = { operatorSampler.Get() };
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
				"draw_laser_rect_pass_p_s_set_samplers_1", [&] { return TraceArguments(); },
				[&] { context->PSSetSamplers(0, 1, samplers); });
		}
		if (secondarySource && secondarySourceSlot >= 6 && secondarySourceSlot <= 9)
		{
			ID3D11ShaderResourceView* sourceResources[] = { secondarySource };
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::LayerTexture,
				"draw_laser_rect_pass_p_s_set_shader_resources_2", [&] { return TraceArguments(TraceViewResource(sourceResources[0]), 0, 0, nullptr, secondarySourceSlot, 1); },
				[&] { context->PSSetShaderResources(secondarySourceSlot, 1, sourceResources); });
		}
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
			"draw_laser_rect_pass_o_m_set_blend_state_1", [&] { return TraceArguments(); },
			[&] { context->OMSetBlendState(blendState, nullptr, 0xFFFFFFFF); });
		if (laserScissorRasterState)
		{
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
				"draw_laser_rect_pass_r_s_set_scissor_rects_1", [&] { return TraceArguments(); },
				[&] { context->RSSetScissorRects(1, &rect); });
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
				"draw_laser_rect_pass_r_s_set_state_1", [&] { return TraceArguments(); },
				[&] { context->RSSetState(laserScissorRasterState.Get()); });
		}
		else
		{
			// scissor 是可选优化；矩形 quad 本身仍会把像素范围限制在 rect。
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
				"draw_laser_rect_pass_r_s_set_state_2", [&] { return TraceArguments(); },
				[&] { context->RSSetState(rasterState.Get()); });
		}
		PerformanceCall(performance_, PerformanceStage::DrawSubmit, [&] {
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Draw, PerformanceGraphicsRole::LayerTexture,
				"draw_laser_rect_pass_draw_1", [&] { return TraceArguments(TraceViewResource(source), 0, 0, nullptr, 6, 1); },
				[&] { context->Draw(6, 0); });
		});
		if (performance_) performance_->Draw();
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
			"draw_laser_rect_pass_r_s_set_state_3", [&] { return TraceArguments(); },
			[&] { context->RSSetState(rasterState.Get()); });

		ID3D11SamplerState* nullSampler[] = { nullptr };
		UnbindLaserCoverageShaderResources();
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
			"draw_laser_rect_pass_p_s_set_samplers_2", [&] { return TraceArguments(); },
			[&] { context->PSSetSamplers(0, 1, nullSampler); });
		return true;
	}

	bool InkRenderer::ResolveLaserStrokeCoverage(
		ID3D11RenderTargetView* dstRTV, RECT rect, float opacity)
	{
		if (!laserStrokeCoverage.srv) return false;
		return DrawLaserRectPass(dstRTV, rect, opacity, 8.0f,
			laserStrokeCoverage.srv.Get(), 7, operatorResolveBlendState.Get());
	}

	bool InkRenderer::ResolveLaserIncrementalCoverage(
		ID3D11RenderTargetView* dstRTV, RECT rect, float opacity)
	{
		if (!laserStrokeCoverage.srv || !laserLiveCoverage.srv) return false;
		return DrawLaserRectPass(dstRTV, rect, opacity, 13.0f,
			laserStrokeCoverage.srv.Get(), 7, operatorResolveBlendState.Get(),
			laserLiveCoverage.srv.Get(), 9);
	}

	bool InkRenderer::ResolveLaserCompositedColor(
		ID3D11RenderTargetView* dstRTV, RECT rect, float opacity, const LaserDissolveFront& front)
	{
		if (!laserCompositedColor.srv) return false;
		return DrawLaserRectPass(dstRTV, rect, opacity, 11.0f,
			laserCompositedColor.srv.Get(), 6, operatorResolveBlendState.Get(), nullptr, 0, front);
	}

	bool InkRenderer::ClearLaserRect(LaserCoverageResources& layer, RECT rect)
	{
		if (!layer.rtv) return false;
		const RECT canvas = { 0, 0, static_cast<LONG>(viewportWidth), static_cast<LONG>(viewportHeight) };
		RECT clipped = {};
		if (!IntersectRect(&clipped, &rect, &canvas)) return true;
		if (!DrawLaserRectPass(layer.rtv.Get(), clipped, 1.0f, 12.0f, nullptr, 0, nullptr))
			return false;

		++laserCounters_.rectClears;
		const RECT& written = layer.writtenBounds;
		// 局部擦除只有覆盖全部已知写域时才归空，实时尾段不会累积历帧写域。
		if (!layer.contentUnknown && clipped.left <= written.left && clipped.top <= written.top &&
			clipped.right >= written.right && clipped.bottom >= written.bottom)
			layer.writtenBounds = {};
		return true;
	}

	bool InkRenderer::BeginLaserUndo(RECT rect, bool preserveIncrementalCoverage)
	{
		LaserCoverageResources replayCoverage;
		if (preserveIncrementalCoverage &&
			!CreateLaserCoverageResources(static_cast<UINT>(viewportWidth),
				static_cast<UINT>(viewportHeight), replayCoverage)) return false;
		if (!BeginLaserBake(rect, true))
		{
			if (performance_) performance_->RetireResource(replayCoverage.texture.Get());
			return false;
		}
		if (preserveIncrementalCoverage)
		{
			// 活动笔的 t7 前缀需原样保留，临时纹理只用作撤回的逐笔 coverage。
			laserUndoSavedCoverage_ = std::move(laserStrokeCoverage);
			laserStrokeCoverage = std::move(replayCoverage);
		}
		// 至事务提交才更新已烘写域，回滚时保留原范围。
		if (!DrawLaserRectPass(LaserBakeTarget(), rect, 1.0f, 12.0f, nullptr, 0, nullptr))
		{
			FinishLaserUndo(false, {});
			return false;
		}
		++laserCounters_.rectClears;
		return true;
	}

	bool InkRenderer::ReplayLaserStroke(std::span<const InkPoint> points, RECT rect,
		int rasterWidth, int rasterHeight)
	{
		if (!ClearLaserCoverageRect(rect)) return false;
		const float width = viewportWidth, height = viewportHeight;
		SetLaserCoverageTarget(laserStrokeCoverage, laserScissorRasterState ? rect :
			RECT{ 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) });
		// Resize 只拷贝旧像素。胶囊使用原视口生成坐标和 AA，再在当前纹理中解析。
		const float originalWidth = static_cast<float>(rasterWidth);
		const float originalHeight = static_cast<float>(rasterHeight);
		const bool resized = originalWidth != width || originalHeight != height;
		if (resized) SetScreenSize(originalWidth, originalHeight);
		const bool drawn = DrawLaserCoverage(points, rect) == 0;
		if (resized) SetScreenSize(width, height);
		return drawn && ResolveLaserStrokeCoverage(LaserBakeTarget(), rect);
	}

	void InkRenderer::FinishLaserUndo(bool succeeded, RECT remainingBounds)
	{
		if (succeeded)
		{
			laserCompositedColor.writtenBounds = remainingBounds;
			CommitLaserBake({});
		}
		else AbortLaserBake();
		if (laserUndoSavedCoverage_.rtv)
		{
			if (performance_) performance_->RetireResource(laserStrokeCoverage.texture.Get());
			laserStrokeCoverage = std::exchange(laserUndoSavedCoverage_, {});
		}
		else
			ClearLaserIncrementalCoverage(); // 下一批不能继承重烘时的 scratch。
	}

	bool InkRenderer::ClearLaserCoverageRect(RECT rect)
	{
		return ClearLaserRect(laserStrokeCoverage, rect);
	}

	bool InkRenderer::ClearLaserLiveCoverageRect(RECT rect)
	{
		return ClearLaserRect(laserLiveCoverage, rect);
	}

	bool InkRenderer::EnsureLaserIncrementalCoverageResources()
	{
		if (!LaserResourcesAvailable()) return false;
		if (laserIncrementalCoverageEnabled_) return true;
		if (laserIncrementalCoverageUnavailable_ || viewportWidth <= 0.0f || viewportHeight <= 0.0f)
			return false;
		if (!CreateLaserCoverageResources(static_cast<UINT>(viewportWidth),
			static_cast<UINT>(viewportHeight), laserLiveCoverage))
		{
			laserLiveCoverage = {};
			laserIncrementalCoverageUnavailable_ = true;
			return false;
		}
		ClearLaserCoverage(laserLiveCoverage);
		laserIncrementalCoverageEnabled_ = true;
		// 资源在绘制线程创建后立刻走零像素 shape 13，避免首笔触发驱动 JIT。
		WarmUpLaserShaders();
		return true;
	}

	bool InkRenderer::LaserIncrementalCoverageAvailable() const noexcept
	{
		return laserIncrementalCoverageEnabled_ && laserLiveCoverage.rtv &&
			laserLiveCoverage.srv;
	}

	void InkRenderer::ClearLaserIncrementalCoverage()
	{
		ClearLaserCoverageContent(laserStrokeCoverage);
		ClearLaserCoverageContent(laserLiveCoverage);
	}

	bool InkRenderer::DrawLaserDots(std::span<const LaserDot> dots)
	{
		if (dots.empty()) return true;
		if (!backBufferRTV || !UpdateLaserStyleConstants(1.0f)) return false;
		size_t startIndex = 0;
		while (startIndex < dots.size())
		{
			const size_t batchCount = std::min(dots.size() - startIndex, kMaxBufferCapacity);
			if (FAILED(UploadStructuredBuffer(inkDataBuffer.Get(), dots.data() + startIndex,
				static_cast<UINT>(batchCount * sizeof(LaserDot)), 0, D3D11_MAP_WRITE_DISCARD,
				PerformanceGraphicsRole::InkData, "draw_laser_dots_map_ink_data", "draw_laser_dots_memcpy_ink_data",
				"draw_laser_dots_unmap_1", "draw_laser_dots_update_ink_data"))) return false;
			D3D11_MAPPED_SUBRESOURCE mapped = {};

			if (FAILED(PerformanceMap(performance_, context.Get(), globalCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped,
				0, PerformanceGraphicsRole::GlobalConstants, "draw_laser_dots_map_global_constants", performancePass_))) return false;
			auto* constants = static_cast<GlobalShaderConstants*>(mapped.pData);
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::WriteConstant, PerformanceGraphicsRole::GlobalConstants,
				"draw_laser_dots_field_write_global_constants", [&] { return TraceArguments(globalCB.Get(), 36); }, [&] {
				constants->width = viewportWidth;
				constants->height = viewportHeight;
				constants->shapeType = 9.0f;
				constants->bufferOffset = 0;
				constants->color = {};
				constants->operatorKind = static_cast<uint32_t>(InkOperatorKind::Draw);
			});
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Unmap, PerformanceGraphicsRole::GlobalConstants,
				"draw_laser_dots_unmap_2", [&] { return TraceArguments(globalCB.Get()); },
				[&] { context->Unmap(globalCB.Get(), 0); });

			SetOMTarget(backBufferRTV.Get());
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
				"draw_laser_dots_i_a_set_input_layout_1", [&] { return TraceArguments(); },
				[&] { context->IASetInputLayout(nullptr); });
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
				"draw_laser_dots_i_a_set_primitive_topology_1", [&] { return TraceArguments(); },
				[&] { context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); });
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
				"draw_laser_dots_v_s_set_shader_1", [&] { return TraceArguments(); },
				[&] { context->VSSetShader(vertexShader.Get(), nullptr, 0); });
			ID3D11ShaderResourceView* inkResources[] = { inkDataSRV.Get() };
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::LayerTexture,
				"draw_laser_dots_v_s_set_shader_resources_1", [&] { return TraceArguments(TraceViewResource(inkResources[0]), 0, 0, nullptr, 0, 1); },
				[&] { context->VSSetShaderResources(0, 1, inkResources); });
			ID3D11Buffer* constantBuffers[] = { globalCB.Get(), laserStyleCB.Get() };
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::GlobalConstants,
				"draw_laser_dots_v_s_set_constant_buffers_1", [&] { return TraceArguments(constantBuffers[0], 0, 0, nullptr, 0, ARRAYSIZE(constantBuffers)); },
				[&] { context->VSSetConstantBuffers(0, ARRAYSIZE(constantBuffers), constantBuffers); });
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
				"draw_laser_dots_p_s_set_shader_1", [&] { return TraceArguments(); },
				[&] { context->PSSetShader(pixelShader.Get(), nullptr, 0); });
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::GlobalConstants,
				"draw_laser_dots_p_s_set_constant_buffers_1", [&] { return TraceArguments(constantBuffers[0], 0, 0, nullptr, 0, ARRAYSIZE(constantBuffers)); },
				[&] { context->PSSetConstantBuffers(0, ARRAYSIZE(constantBuffers), constantBuffers); });
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
				"draw_laser_dots_o_m_set_blend_state_1", [&] { return TraceArguments(); },
				[&] { context->OMSetBlendState(operatorResolveBlendState.Get(), nullptr, 0xFFFFFFFF); });
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
				"draw_laser_dots_r_s_set_state_1", [&] { return TraceArguments(); },
				[&] { context->RSSetState(rasterState.Get()); });
			PerformanceCall(performance_, PerformanceStage::DrawSubmit, [&] {
				PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Draw, PerformanceGraphicsRole::InkData,
					"draw_laser_dots_draw_1", [&] { return TraceArguments(inkDataBuffer.Get(), 0, 0, nullptr, static_cast<UINT>(batchCount) * 6, 1); },
					[&] { context->Draw(static_cast<UINT>(batchCount) * 6, 0); });
			});
			if (performance_) performance_->Draw();
			ID3D11ShaderResourceView* nullResource[] = { nullptr };
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::LayerTexture,
				"draw_laser_dots_v_s_set_shader_resources_2", [&] { return TraceArguments(TraceViewResource(nullResource[0]), 0, 0, nullptr, 0, 1); },
				[&] { context->VSSetShaderResources(0, 1, nullResource); });
			startIndex += batchCount;
		}
		return true;
	}

	void InkRenderer::DrawLaserClickWaves(std::span<const LaserClickWaveVisual> waves)
	{
		if (waves.empty() || !backBufferRTV) return;
		size_t startIndex = 0;
		while (startIndex < waves.size())
		{
			// 每圈占 InkData 两个槽。
			const size_t batchCount = std::min(waves.size() - startIndex, kMaxBufferCapacity / 2);
			if (FAILED(UploadStructuredBuffer(inkDataBuffer.Get(), waves.data() + startIndex,
				static_cast<UINT>(batchCount * sizeof(LaserClickWaveVisual)), 0, D3D11_MAP_WRITE_DISCARD,
				PerformanceGraphicsRole::InkData, "draw_laser_click_waves_map_ink_data", "draw_laser_click_waves_memcpy_ink_data",
				"draw_laser_click_waves_unmap_1", "draw_laser_click_waves_update_ink_data"))) return;
			D3D11_MAPPED_SUBRESOURCE mapped = {};
			if (FAILED(PerformanceMap(performance_, context.Get(), globalCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped,
				0, PerformanceGraphicsRole::GlobalConstants, "draw_laser_click_waves_map_global_constants", performancePass_))) return;
			auto* constants = static_cast<GlobalShaderConstants*>(mapped.pData);
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::WriteConstant, PerformanceGraphicsRole::GlobalConstants,
				"draw_laser_click_waves_field_write_global_constants", [&] { return TraceArguments(globalCB.Get(), 36); }, [&] {
				constants->width = viewportWidth;
				constants->height = viewportHeight;
				constants->shapeType = 10.0f;
				constants->bufferOffset = 0;
				constants->color = {};
				constants->operatorKind = static_cast<uint32_t>(InkOperatorKind::Draw);
			});
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Unmap, PerformanceGraphicsRole::GlobalConstants,
				"draw_laser_click_waves_unmap_2", [&] { return TraceArguments(globalCB.Get()); },
				[&] { context->Unmap(globalCB.Get(), 0); });

			SetOMTarget(backBufferRTV.Get());
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
				"draw_laser_click_waves_i_a_set_input_layout_1", [&] { return TraceArguments(); },
				[&] { context->IASetInputLayout(nullptr); });
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
				"draw_laser_click_waves_i_a_set_primitive_topology_1", [&] { return TraceArguments(); },
				[&] { context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); });
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
				"draw_laser_click_waves_v_s_set_shader_1", [&] { return TraceArguments(); },
				[&] { context->VSSetShader(vertexShader.Get(), nullptr, 0); });
			ID3D11ShaderResourceView* inkResources[] = { inkDataSRV.Get() };
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::LayerTexture,
				"draw_laser_click_waves_v_s_set_shader_resources_1", [&] { return TraceArguments(TraceViewResource(inkResources[0]), 0, 0, nullptr, 0, 1); },
				[&] { context->VSSetShaderResources(0, 1, inkResources); });
			ID3D11Buffer* constantBuffers[] = { globalCB.Get(), laserStyleCB.Get() };
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::GlobalConstants,
				"draw_laser_click_waves_v_s_set_constant_buffers_1", [&] { return TraceArguments(constantBuffers[0], 0, 0, nullptr, 0, ARRAYSIZE(constantBuffers)); },
				[&] { context->VSSetConstantBuffers(0, ARRAYSIZE(constantBuffers), constantBuffers); });
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
				"draw_laser_click_waves_p_s_set_shader_1", [&] { return TraceArguments(); },
				[&] { context->PSSetShader(pixelShader.Get(), nullptr, 0); });
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::GlobalConstants,
				"draw_laser_click_waves_p_s_set_constant_buffers_1", [&] { return TraceArguments(constantBuffers[0], 0, 0, nullptr, 0, ARRAYSIZE(constantBuffers)); },
				[&] { context->PSSetConstantBuffers(0, ARRAYSIZE(constantBuffers), constantBuffers); });
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
				"draw_laser_click_waves_o_m_set_blend_state_1", [&] { return TraceArguments(); },
				[&] { context->OMSetBlendState(operatorResolveBlendState.Get(), nullptr, 0xFFFFFFFF); });
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
				"draw_laser_click_waves_r_s_set_state_1", [&] { return TraceArguments(); },
				[&] { context->RSSetState(rasterState.Get()); });
			PerformanceCall(performance_, PerformanceStage::DrawSubmit, [&] {
				PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Draw, PerformanceGraphicsRole::InkData,
					"draw_laser_click_waves_draw_1", [&] { return TraceArguments(inkDataBuffer.Get(), 0, 0, nullptr, static_cast<UINT>(batchCount) * 6, 1); },
					[&] { context->Draw(static_cast<UINT>(batchCount) * 6, 0); });
			});
			if (performance_) performance_->Draw();
			ID3D11ShaderResourceView* nullResource[] = { nullptr };
			PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::LayerTexture,
				"draw_laser_click_waves_v_s_set_shader_resources_2", [&] { return TraceArguments(TraceViewResource(nullResource[0]), 0, 0, nullptr, 0, 1); },
				[&] { context->VSSetShaderResources(0, 1, nullResource); });
			startIndex += batchCount;
		}
	}

	void InkRenderer::DrawLaserParticles(LaserParticlePass pass)
	{
		if (laserParticleSystem_.ActiveRange(pass).count == 0 || !backBufferRTV) return;
		SetOMTarget(backBufferRTV.Get());
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
			"draw_laser_particles_o_m_set_blend_state_1", [&] { return TraceArguments(); },
			[&] { context->OMSetBlendState(operatorResolveBlendState.Get(), nullptr, 0xFFFFFFFF); });
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
			"draw_laser_particles_r_s_set_state_1", [&] { return TraceArguments(); },
			[&] { context->RSSetState(rasterState.Get()); });
		if (!laserParticleSystem_.Draw(pass, viewportWidth, viewportHeight)) return;
		// 粒子用自己的着色器和 b0。画完把墨迹管线的默认绑定交还，后续绘制不必关心这里改过什么。
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
			"draw_laser_particles_v_s_set_shader_1", [&] { return TraceArguments(); },
			[&] { context->VSSetShader(vertexShader.Get(), nullptr, 0); });
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
			"draw_laser_particles_p_s_set_shader_1", [&] { return TraceArguments(); },
			[&] { context->PSSetShader(pixelShader.Get(), nullptr, 0); });
		ID3D11Buffer* constantBuffers[] = { globalCB.Get(), laserStyleCB.Get() };
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::GlobalConstants,
			"draw_laser_particles_v_s_set_constant_buffers_1", [&] { return TraceArguments(constantBuffers[0], 0, 0, nullptr, 0, ARRAYSIZE(constantBuffers)); },
			[&] { context->VSSetConstantBuffers(0, ARRAYSIZE(constantBuffers), constantBuffers); });
	}

	void InkRenderer::WarmUpLaserShaders() noexcept
	{
		// 在主循环开始前，用零宽高视口提交一次各激光 shape 的 draw call。
		// GPU 驱动（尤其 Qualcomm/Adreno 的延迟 JIT 模型）会在收到 draw call 时立即编译
		// 对应的着色器执行路径，而非等到第一次真实绘制。
		// 对已在 CreateShader 阶段完成编译的驱动（Nvidia/AMD/Intel/WARP），此函数
		// 只提交几个零像素 draw call，无可见副作用，开销可忽略。
		if (!context || !backBufferRTV) return;

		// 保存当前视口，替换为零宽高视口以抑制任何像素写入。
		D3D11_VIEWPORT savedVP = {};
		UINT vpCount = 1;
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Other, PerformanceGraphicsRole::Other,
			"warm_up_laser_shaders_r_s_get_viewports_1", [&] { return TraceArguments(); },
			[&] { context->RSGetViewports(&vpCount, &savedVP); });
		const D3D11_VIEWPORT emptyVP = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f };
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
			"warm_up_laser_shaders_r_s_set_viewports_1", [&] { return TraceArguments(); },
			[&] { context->RSSetViewports(1, &emptyVP); });

		// shape 9: 激光笔尖 LaserDot（需至少1条数据以通过 dots.empty() 检查）
		const std::array<LaserDot, 1> warmUpDots = {
			LaserDot{ 0.0f, 0.0f, 1.0f }
		};
		DrawLaserDots(warmUpDots);

		// shape 7/8/11/12: 笔画 coverage 生成与 resolve 路径
		if (laserStrokeCoverage.rtv && laserCompositedColor.rtv && laserCompositedColor.srv)
		{
			const RECT warmUpRect{ 0, 0, 1, 1 };
			const std::array<InkPoint, 2> warmUpPts = {
				InkPoint{ 0.0f, 0.0f, 1.0f, 0.0f },
				InkPoint{ 1.0f, 0.0f, 1.0f, 0.0f }
			};
			DrawLaserRectPass(laserStrokeCoverage.rtv.Get(), warmUpRect, 1.0f,
				12.0f, nullptr, 0, nullptr); // 零视口只预热，不登记清除或写域。
			SetLaserCoverageTarget(laserStrokeCoverage, RECT{});
			DrawLaserCoverage(warmUpPts);                                    // shape 7
			ResolveLaserStrokeCoverage(                                      // shape 8
				laserCompositedColor.rtv.Get(), warmUpRect);
			if (LaserIncrementalCoverageAvailable())
			{
				DrawLaserRectPass(laserLiveCoverage.rtv.Get(), warmUpRect, 1.0f,
					12.0f, nullptr, 0, nullptr);
				ResolveLaserIncrementalCoverage( // shape 13
					laserCompositedColor.rtv.Get(), warmUpRect);
			}
			ResolveLaserCompositedColor(                                     // shape 11
				backBufferRTV.Get(), warmUpRect, 1.0f);
		}

		// 恢复视口，不留任何可见副作用。
		PerformanceGraphicsVoid(performance_, PerformanceGraphicsOperation::Bind, PerformanceGraphicsRole::Other,
			"warm_up_laser_shaders_r_s_set_viewports_2", [&] { return TraceArguments(); },
			[&] { context->RSSetViewports(1, &savedVP); });
	}

}

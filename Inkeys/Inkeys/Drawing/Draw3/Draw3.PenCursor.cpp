module;

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "Draw3.DiagnosticOutput.h"
#include "Draw3.Bridge.h"
#include "Draw3.EraserCursor.h"
#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <mutex>

module Inkeys.Drawing.Draw3.pen_cursor;

namespace Inkeys::Drawing::Draw3
{
	namespace
	{
		constexpr float kCursorBoundsPaddingPx = 2.0f;
		constexpr float kMaximumCursorExtentPx = 4096.0f;
		std::atomic<bool> drawingCursorTraceEnabled = false;
		std::mutex drawingCursorTraceMutex;
		DrawingCursorDiagnosticVisualState drawingCursorDiagnosticVisual = {};

		SIZE SystemCursorSizeForDpi(UINT dpi) noexcept
		{
			using MetricsForDpi = int (WINAPI*)(int, UINT);
			static const auto metrics = reinterpret_cast<MetricsForDpi>(
				GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetSystemMetricsForDpi"));
			if (!metrics) return {};
			return { metrics(SM_CXCURSOR, dpi), metrics(SM_CYCURSOR, dpi) };
		}

		bool ReadArrowGeometry(HCURSOR cursor, SystemArrowRaster& raster) noexcept
		{
			ICONINFO info{};
			if (!GetIconInfo(cursor, &info)) return false;
			BITMAP bitmap{};
			const bool ok = GetObjectW(info.hbmColor ? info.hbmColor : info.hbmMask,
				sizeof(bitmap), &bitmap) == sizeof(bitmap);
			if (info.hbmColor) DeleteObject(info.hbmColor);
			if (info.hbmMask) DeleteObject(info.hbmMask);
			raster.size = { bitmap.bmWidth, info.hbmColor ? bitmap.bmHeight : bitmap.bmHeight / 2 };
			raster.hotspot = { static_cast<LONG>(info.xHotspot), static_cast<LONG>(info.yHotspot) };
			return ok && raster.size.cx > 0 && raster.size.cy > 0 &&
				raster.size.cx <= kMaximumCursorExtentPx && raster.size.cy <= kMaximumCursorExtentPx;
		}

		bool RasterizeArrow(HCURSOR cursor, SystemArrowRaster& raster)
		{
			if (!ReadArrowGeometry(cursor, raster)) return false;
			const auto [width, height] = raster.size;
			const size_t pixelCount = static_cast<size_t>(width) * height;
			try { raster.bgra.resize(pixelCount); }
			catch (...) { return false; }
			BITMAPINFO info{};
			info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
			info.bmiHeader.biWidth = width;
			info.bmiHeader.biHeight = -height;
			info.bmiHeader.biPlanes = 1;
			info.bmiHeader.biBitCount = 32;
			info.bmiHeader.biCompression = BI_RGB;
			HDC dc = CreateCompatibleDC(nullptr);
			if (!dc) return false;
			void* bits = nullptr;
			HBITMAP dib = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
			auto* pixels = static_cast<uint32_t*>(bits);
			HGDIOBJ previous = dib ? SelectObject(dc, dib) : nullptr;
			bool drawn = false;
			if (previous && previous != HGDI_ERROR)
			{
				std::fill_n(pixels, pixelCount, 0u);
				if (DrawIconEx(dc, 0, 0, cursor, width, height, 0, nullptr, DI_NORMAL))
				{
					GdiFlush();
					std::copy_n(pixels, pixelCount, raster.bgra.begin());
					std::fill_n(pixels, pixelCount, 0x00ffffffu);
					drawn = DrawIconEx(dc, 0, 0, cursor, width, height, 0, nullptr, DI_NORMAL) != FALSE;
					GdiFlush();
					if (drawn)
					{
						// 黑底得到预乘颜色，黑白底差值给出透明度，兼容带 AND 掩码的传统光标。
						for (size_t i = 0; i < pixelCount; ++i)
						{
							const uint32_t black = raster.bgra[i] & 0x00ffffffu;
							const int remaining = static_cast<int>(pixels[i] & 0xffu) - static_cast<int>(black & 0xffu);
							const auto alpha = static_cast<uint32_t>(255 - std::clamp(remaining, 0, 255));
							raster.bgra[i] = black | (alpha << 24);
						}
					}
				}
				SelectObject(dc, previous);
			}
			if (dib) DeleteObject(dib);
			DeleteDC(dc);
			return drawn;
		}

		std::shared_ptr<const SystemArrowRaster> CaptureSystemArrow(UINT dpi)
		{
			const HCURSOR sharedArrow = LoadCursorW(nullptr, IDC_ARROW);
			auto raster = std::make_shared<SystemArrowRaster>();
			if (!ReadArrowGeometry(sharedArrow, *raster)) return {};
			const SIZE metric = SystemCursorSizeForDpi(dpi);
			DWORD baseSize = 0;
			DWORD sizeBytes = sizeof(baseSize);
			RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Cursors", L"CursorBaseSize",
				RRF_RT_REG_DWORD, nullptr, &baseSize, &sizeBytes);
			if (metric.cx > 0 && metric.cy > 0)
			{
				// GetSystemMetricsForDpi 给出系统的离散 DPI 档，CursorBaseSize 是辅助功能的 96 DPI 基准。
				const int width = baseSize ? MulDiv(metric.cx, static_cast<int>(baseSize), 32) : metric.cx;
				const int height = baseSize ? MulDiv(metric.cy, static_cast<int>(baseSize), 32) : metric.cy;
				if (width > 0 && height > 0 && width <= kMaximumCursorExtentPx && height <= kMaximumCursorExtentPx &&
					(width != raster->size.cx || height != raster->size.cy))
				{
					if (auto copy = static_cast<HCURSOR>(CopyImage(sharedArrow, IMAGE_CURSOR, width, height, LR_COPYFROMRESOURCE)))
					{
						const auto result = RasterizeArrow(copy, *raster);
						DestroyCursor(copy);
						if (result) return raster;
					}
				}
			}
			return RasterizeArrow(sharedArrow, *raster) ? raster : nullptr;
		}

		std::shared_ptr<const SystemArrowRaster> SystemArrowAtScale(float scale) noexcept
		{
			struct CacheEntry
			{
				UINT dpi = 0;
				ULONGLONG nextCheck = 0;
				std::shared_ptr<const SystemArrowRaster> raster;
			};
			static thread_local std::array<CacheEntry, 4> cache;
			static thread_local size_t nextSlot = 0;
			const UINT dpi = static_cast<UINT>(std::lround(scale * USER_DEFAULT_SCREEN_DPI));
			auto entry = std::find_if(cache.begin(), cache.end(), [dpi](const CacheEntry& item) { return item.dpi == dpi; });
			if (entry == cache.end())
			{
				entry = cache.begin() + nextSlot;
				nextSlot = (nextSlot + 1) % cache.size();
				*entry = { dpi };
			}
			const ULONGLONG now = GetTickCount64();
			if (now >= entry->nextCheck)
			{
				// Windows 改指针设置时可能复用共享 HCURSOR。低频读回像素，只在图像变化时更新纹理。
				entry->nextCheck = now + 1000;
				try
				{
					auto next = CaptureSystemArrow(dpi);
					const auto& old = entry->raster;
					if (next && (!old || next->size.cx != old->size.cx || next->size.cy != old->size.cy ||
						next->hotspot.x != old->hotspot.x || next->hotspot.y != old->hotspot.y || next->bgra != old->bgra))
						entry->raster = std::move(next);
				}
				catch (...) {} // 读取失败时沿用上一张可用的系统箭头。
			}
			return entry->raster;
		}

		// 把设备样式应用到软/硬笔的光标外观：不改变热点，只改变几何与描边。
		// 笔设备的「鼠标」样式使用系统箭头的像素和热点。
		void ApplyCursorStyle(DrawingCursorAppearance& appearance, CursorStyle style, float scale,
			int opacityPercent) noexcept
		{
			if (style == CursorStyle::Arrow)
			{
				appearance.shape = DrawingCursorShape::Arrow;
				appearance.systemArrow = SystemArrowAtScale(scale);
				const auto* arrow = appearance.systemArrow.get();
				appearance.width = arrow ? static_cast<float>(arrow->size.cx) : kCursorArrowWidthDip;
				appearance.height = arrow ? static_cast<float>(arrow->size.cy) : kCursorArrowHeightDip;
				appearance.centerOffsetX = appearance.width * 0.5f - (arrow ? arrow->hotspot.x : 0);
				appearance.centerOffsetY = appearance.height * 0.5f - (arrow ? arrow->hotspot.y : 0);
				appearance.red = appearance.green = appearance.blue = 1.0f;
				appearance.opacity = 1.0f;
				appearance.fillAlpha = 1.0f;
				appearance.outlineWidth = CursorArrowOutlineWidthPx(1.0f);
				appearance.outerOutlineWidth = 0.0f;
				appearance.outlineOpacity = 1.0f;
				appearance.outlineRed = appearance.outlineGreen = appearance.outlineBlue = 0.0f;
				return;
			}
			if (IsPenCursorStyle(style))
			{
				appearance.shape = DrawingCursorShape::PenIcon;
				appearance.width = appearance.height = kCursorPenIconDip * scale;
				appearance.centerOffsetX = appearance.width * 0.5f;
				appearance.centerOffsetY = appearance.height * 0.5f;
			}
			const bool highlight = IsHighlightedCursorStyle(style);
			const float opacity = NormalizeCursorOpacityPercent(style, opacityPercent) / 100.0f;
			appearance.outlineWidth = style == CursorStyle::HighlightDot
				? CursorHighlightDotEdgeWidthPx(appearance.width, scale)
				: (highlight ? kCursorHighlightEdgeDip : kCursorPlainEdgeDip) * scale;
			appearance.outerOutlineWidth = highlight ? kCursorHighlightOuterEdgePx : 0.0f;
			appearance.opacity = highlight ? 1.0f : opacity;
			appearance.fillAlpha = highlight ? opacity : 1.0f;
			appearance.outlineOpacity = highlight ? 1.0f : opacity;
			appearance.outlineRed = appearance.outlineGreen = appearance.outlineBlue =
				highlight ? 0.96f : 184.0f / 255.0f;
		}

		bool FloatEqual(float left, float right) noexcept
		{
			return std::abs(left - right) <= 0.0001f;
		}

		bool AppearanceEqual(const DrawingCursorAppearance& left,
			const DrawingCursorAppearance& right) noexcept
		{
			return left.shape == right.shape && left.systemArrow == right.systemArrow &&
				FloatEqual(left.width, right.width) && FloatEqual(left.height, right.height) &&
				FloatEqual(left.red, right.red) && FloatEqual(left.green, right.green) &&
				FloatEqual(left.blue, right.blue) && FloatEqual(left.opacity, right.opacity) &&
				FloatEqual(left.fillAlpha, right.fillAlpha) &&
				FloatEqual(left.outlineWidth, right.outlineWidth) &&
				FloatEqual(left.outerOutlineWidth, right.outerOutlineWidth) &&
				FloatEqual(left.outlineRed, right.outlineRed) &&
				FloatEqual(left.outlineGreen, right.outlineGreen) &&
				FloatEqual(left.outlineBlue, right.outlineBlue) &&
				FloatEqual(left.outlineOpacity, right.outlineOpacity) &&
				FloatEqual(left.centerOffsetX, right.centerOffsetX) &&
				FloatEqual(left.centerOffsetY, right.centerOffsetY) &&
				(left.shape != DrawingCursorShape::EraserSprite ||
					(left.eraserCursor == right.eraserCursor &&
					FloatEqual(left.eraserBaseShortSide, right.eraserBaseShortSide) &&
					FloatEqual(left.eraserDpiScale, right.eraserDpiScale)));
		}

		const DrawingCursorSample* SelectPrimarySample(
			const DrawingCursorSample& penSample,
			const DrawingCursorSample& mouseSample,
			DrawingCursorPointerAuthority pointerAuthority) noexcept
		{
			switch (pointerAuthority)
			{
			case DrawingCursorPointerAuthority::Pen:
				return penSample.valid ? &penSample : nullptr;
			case DrawingCursorPointerAuthority::Mouse:
				return mouseSample.valid ? &mouseSample : nullptr;
			case DrawingCursorPointerAuthority::Touch:
				return nullptr;
			default:
				if (penSample.valid) return &penSample;
				return mouseSample.valid ? &mouseSample : nullptr;
			}
		}

		bool DiagnosticVisualStateEqual(
			const DrawingCursorDiagnosticVisualState& left,
			const DrawingCursorDiagnosticVisualState& right) noexcept
		{
			return left.known == right.known && left.visible == right.visible &&
				left.laser == right.laser &&
				left.penSampleValid == right.penSampleValid &&
				left.penSampleInContact == right.penSampleInContact &&
				left.penSampleInverted == right.penSampleInverted &&
				left.mouseSampleValid == right.mouseSampleValid &&
				left.mouseSampleInContact == right.mouseSampleInContact &&
				left.pointerAuthority == right.pointerAuthority &&
				left.reason == right.reason;
		}

		void TraceResolvedDrawingCursor(
			const DrawingCursorSample& penSample,
			const DrawingCursorSample& mouseSample,
			DrawingCursorPointerAuthority pointerAuthority,
			bool laser, bool visible,
			DrawingCursorDiagnosticVisualReason reason) noexcept
		{
			if (!drawingCursorTraceEnabled.load(std::memory_order_acquire)) return;
			DrawingCursorDiagnosticVisualState state;
			state.known = true;
			state.visible = visible;
			state.laser = laser;
			state.penSampleValid = penSample.valid;
			state.penSampleInContact = penSample.inContact;
			state.penSampleInverted = penSample.inverted;
			state.mouseSampleValid = mouseSample.valid;
			state.mouseSampleInContact = mouseSample.inContact;
			state.pointerAuthority = pointerAuthority;
			state.reason = reason;

			std::lock_guard<std::mutex> lock(drawingCursorTraceMutex);
			if (DiagnosticVisualStateEqual(drawingCursorDiagnosticVisual, state)) return;
			drawingCursorDiagnosticVisual = state;
			char line[512] = {};
			const int length = std::snprintf(line, sizeof(line),
				"[CURSOR_TRACE][app] cursorOwner=%u mode=%s "
				"penSample={valid=%u,contact=%u,inverted=%u} "
				"mouseSample={valid=%u,contact=%u} appCursor=%s reason=%s\r\n",
				static_cast<unsigned>(pointerAuthority), laser ? "laser" : "primary",
				penSample.valid ? 1u : 0u, penSample.inContact ? 1u : 0u,
				penSample.inverted ? 1u : 0u, mouseSample.valid ? 1u : 0u,
				mouseSample.inContact ? 1u : 0u, visible ? "visible" : "hidden",
				DrawingCursorDiagnosticVisualReasonName(reason));
			if (length > 0)
			{
				DiagnosticOutput::Write(DiagnosticOutput::Stream::Output, line, (std::min)(
					static_cast<size_t>(length), sizeof(line) - 1));
				DiagnosticOutput::Wake();
			}
		}
	}

	void ConfigureDrawingCursorTrace(bool enabled) noexcept
	{
		if (!enabled)
		{
			drawingCursorTraceEnabled.store(false, std::memory_order_release);
			return;
		}
		{
			std::lock_guard<std::mutex> lock(drawingCursorTraceMutex);
			drawingCursorDiagnosticVisual = {};
		}
		drawingCursorTraceEnabled.store(true, std::memory_order_release);
	}

	bool ReadDrawingCursorDiagnosticVisualState(
		DrawingCursorDiagnosticVisualState& state) noexcept
	{
		if (!drawingCursorTraceEnabled.load(std::memory_order_acquire)) return false;
		std::lock_guard<std::mutex> lock(drawingCursorTraceMutex);
		state = drawingCursorDiagnosticVisual;
		return state.known;
	}

	const char* DrawingCursorDiagnosticVisualReasonName(
		DrawingCursorDiagnosticVisualReason reason) noexcept
	{
		switch (reason)
		{
		case DrawingCursorDiagnosticVisualReason::NoSample: return "no-sample";
		case DrawingCursorDiagnosticVisualReason::TouchAuthority: return "touch-authority";
		case DrawingCursorDiagnosticVisualReason::MouseUsesSystemCursor:
			return "mouse-uses-system-cursor";
		case DrawingCursorDiagnosticVisualReason::PenContactDisabled:
			return "pen-contact-disabled";
		case DrawingCursorDiagnosticVisualReason::InvalidAppearance:
			return "invalid-appearance";
		case DrawingCursorDiagnosticVisualReason::LaserContact: return "laser-contact";
		case DrawingCursorDiagnosticVisualReason::VisiblePen: return "visible-pen";
		case DrawingCursorDiagnosticVisualReason::VisibleMouse: return "visible-mouse";
		case DrawingCursorDiagnosticVisualReason::VisibleEraser: return "visible-eraser";
		case DrawingCursorDiagnosticVisualReason::VisibleLaser: return "visible-laser";
		default: return "none";
		}
	}

	SpeedEraser::InputSource DrawingCursorSampleMailbox::LoadInputSource() const noexcept
	{
		SpeedEraser::InputSource source;
		source.kind = static_cast<SpeedEraser::SourceKind>(source_kind_.load(std::memory_order_relaxed));
		source.recognition = static_cast<SpeedEraser::SourceRecognition>(source_recognition_.load(std::memory_order_relaxed));
		source.contextId = source_contextId_.load(std::memory_order_relaxed);
		source.cursorId = source_cursorId_.load(std::memory_order_relaxed);
		source.generation = source_generation_.load(std::memory_order_relaxed);
		source.mappedMonitor = source_mappedMonitor_.load(std::memory_order_relaxed);
		source.mappedLeft = source_mappedLeft_.load(std::memory_order_relaxed);
		source.mappedTop = source_mappedTop_.load(std::memory_order_relaxed);
		source.mappedWidth = source_mappedWidth_.load(std::memory_order_relaxed);
		source.mappedHeight = source_mappedHeight_.load(std::memory_order_relaxed);
		return source;
	}
	void DrawingCursorSampleMailbox::StoreInputSource(const SpeedEraser::InputSource& source) noexcept
	{
		source_kind_.store(static_cast<uint32_t>(source.kind),std::memory_order_relaxed);
		source_recognition_.store(static_cast<uint32_t>(source.recognition),std::memory_order_relaxed);
		source_contextId_.store(source.contextId,std::memory_order_relaxed);
		source_cursorId_.store(source.cursorId,std::memory_order_relaxed);
		source_generation_.store(source.generation,std::memory_order_relaxed);
		source_mappedMonitor_.store(source.mappedMonitor,std::memory_order_relaxed);
		source_mappedLeft_.store(source.mappedLeft,std::memory_order_relaxed);
		source_mappedTop_.store(source.mappedTop,std::memory_order_relaxed);
		source_mappedWidth_.store(source.mappedWidth,std::memory_order_relaxed);
		source_mappedHeight_.store(source.mappedHeight,std::memory_order_relaxed);
	}

	bool DrawingCursorSampleMailbox::Publish(DrawingCursorSample sample) noexcept
	{
		if (!std::isfinite(sample.x) || !std::isfinite(sample.y)) sample.valid = false;
		while (writerLatch_.test_and_set(std::memory_order_acquire)) YieldProcessor();

		const bool changed = LoadInputSource() != sample.source || valid_.load(std::memory_order_relaxed) != (sample.valid ? 1u : 0u) ||
			inverted_.load(std::memory_order_relaxed) != (sample.inverted ? 1u : 0u) ||
			inContact_.load(std::memory_order_relaxed) != (sample.inContact ? 1u : 0u) ||
			!FloatEqual(x_.load(std::memory_order_relaxed), sample.x) ||
			!FloatEqual(y_.load(std::memory_order_relaxed), sample.y);
		uint64_t sequence = sequence_.load(std::memory_order_relaxed);
		if ((sequence & 1u) != 0) ++sequence;
		sequence_.store(sequence + 1, std::memory_order_release); // 奇数表示跨字段更新中。
		x_.store(sample.x, std::memory_order_relaxed);
		y_.store(sample.y, std::memory_order_relaxed);
		qpc_.store(sample.qpc, std::memory_order_relaxed);
		StoreInputSource(sample.source);
		valid_.store(sample.valid ? 1u : 0u, std::memory_order_relaxed);
		inverted_.store(sample.inverted ? 1u : 0u, std::memory_order_relaxed);
		inContact_.store(sample.inContact ? 1u : 0u, std::memory_order_relaxed);
		sequence_.store(sequence + 2, std::memory_order_release); // 偶数一次性发布一致样本。
		writerLatch_.clear(std::memory_order_release);
		return changed;
	}

	bool DrawingCursorSampleMailbox::Clear() noexcept
	{
		return Publish({});
	}

	bool DrawingCursorSampleMailbox::Read(DrawingCursorSample& sample) const noexcept
	{
		for (int attempt = 0; attempt < 32; ++attempt)
		{
			const uint64_t sequenceBefore = sequence_.load(std::memory_order_acquire);
			if ((sequenceBefore & 1u) != 0)
			{
				YieldProcessor();
				continue;
			}
			DrawingCursorSample candidate;
			candidate.x = x_.load(std::memory_order_relaxed);
			candidate.y = y_.load(std::memory_order_relaxed);
			candidate.qpc = qpc_.load(std::memory_order_relaxed);
			candidate.source = LoadInputSource();
			candidate.valid = valid_.load(std::memory_order_relaxed) != 0;
			candidate.inverted = inverted_.load(std::memory_order_relaxed) != 0;
			candidate.inContact = inContact_.load(std::memory_order_relaxed) != 0;
			const uint64_t sequenceAfter = sequence_.load(std::memory_order_acquire);
			if (sequenceBefore == sequenceAfter && (sequenceAfter & 1u) == 0)
			{
				candidate.sequence = sequenceAfter;
				sample = candidate;
				return true;
			}
		}
		return false;
	}

	bool IsValidDrawingCursorAppearance(const DrawingCursorAppearance& appearance) noexcept
	{
		return std::isfinite(appearance.width) && std::isfinite(appearance.height) &&
			std::isfinite(appearance.red) && std::isfinite(appearance.green) &&
			std::isfinite(appearance.blue) && std::isfinite(appearance.opacity) &&
			std::isfinite(appearance.fillAlpha) && std::isfinite(appearance.outlineWidth) &&
			std::isfinite(appearance.outerOutlineWidth) && appearance.outerOutlineWidth >= 0.0f &&
			appearance.outerOutlineWidth <= kMaximumCursorExtentPx &&
			std::isfinite(appearance.outlineRed) && std::isfinite(appearance.outlineGreen) &&
			std::isfinite(appearance.outlineBlue) &&
			std::isfinite(appearance.outlineOpacity) &&
			std::isfinite(appearance.centerOffsetX) && std::isfinite(appearance.centerOffsetY) &&
			(appearance.outlineOpacity == -1.0f || appearance.outlineOpacity >= 0.0f) &&
			appearance.outlineOpacity <= 1.0f &&
			std::abs(appearance.centerOffsetX) <= kMaximumCursorExtentPx &&
			std::abs(appearance.centerOffsetY) <= kMaximumCursorExtentPx &&
			appearance.width > 0.0f && appearance.height > 0.0f &&
			appearance.width <= kMaximumCursorExtentPx &&
			appearance.height <= kMaximumCursorExtentPx &&
			(appearance.shape != DrawingCursorShape::EraserSprite ||
				(std::isfinite(appearance.eraserBaseShortSide) && appearance.eraserBaseShortSide > 0.0f &&
				std::isfinite(appearance.eraserDpiScale) && appearance.eraserDpiScale > 0.0f));
	}

	CursorPresentation ResolveCursorPresentation(Bridge::Workspace workspace, bool selectionMode,
		DrawingCursorPointerAuthority owner, bool mouseDragging, bool pointerOnControls, bool hideSystemDrawingCursor) noexcept
	{
		// 主指针在控件登记范围内：交还 Windows 真实光标（鼠标箭头、笔指示器），绘制态与移动模式相同；触摸仍无光标。
		if (pointerOnControls && owner != DrawingCursorPointerAuthority::Touch) return CursorPresentation::SystemDefault;
		if (!selectionMode)
			return workspace == Bridge::Workspace::Whiteboard && !hideSystemDrawingCursor
				? CursorPresentation::SystemDefault : CursorPresentation::Canvas;
		if (workspace != Bridge::Workspace::Whiteboard) return CursorPresentation::None;
		if (owner == DrawingCursorPointerAuthority::Pen) return CursorPresentation::SystemDefault;
		if (owner == DrawingCursorPointerAuthority::Touch) return CursorPresentation::None;
		// 首次输入前按停驻鼠标显示张开手；只有已确认鼠标拖动才握拳。
		return owner == DrawingCursorPointerAuthority::Mouse && mouseDragging
			? CursorPresentation::SystemHandGrab : CursorPresentation::SystemHandOpen;
	}

	DrawingCursorVisual ResolvePrimaryDrawingCursorVisual(
		const DrawingCursorSample& penSample,
		const DrawingCursorSample& mouseSample,
		DrawingCursorPointerAuthority pointerAuthority,
		const DrawingCursorAppearance& selectedAppearance,
		const DrawingCursorAppearance& eraserAppearance,
		bool selectedToolIsEraser,
		bool drawingCursorDuringContactEnabled,
		bool translucentInkCursorEnabled,
		bool mouseUsesSystemCursor, const CursorSettings* productSettings,
		bool penIconAllowed, float dpiScale) noexcept
	{
		if (productSettings)
			mouseUsesSystemCursor = productSettings->mouse == CursorStyle::Arrow;
		DrawingCursorVisual visual;
		const DrawingCursorSample* sample = SelectPrimarySample(
			penSample, mouseSample, pointerAuthority);
		if (!sample)
		{
			TraceResolvedDrawingCursor(penSample, mouseSample, pointerAuthority,
				false, false, pointerAuthority == DrawingCursorPointerAuthority::Touch
				? DrawingCursorDiagnosticVisualReason::TouchAuthority
				: DrawingCursorDiagnosticVisualReason::NoSample);
			return visual;
		}
		const bool pen = sample == &penSample;
		// 非 Windows Ink 数位板以驱动注入的鼠标到达；窗口已按开关把它标记为 ExternalPen 来源。
		const bool tabletMouse = !pen && productSettings && productSettings->injectedMouseAsTablet &&
			sample->source.kind == SpeedEraser::SourceKind::ExternalPen;
		// Conflict/Unknown 只回退视觉场景，绝不改写样本身份或橡皮响应。
		const bool screenPen = pen &&
			sample->source.recognition != SpeedEraser::SourceRecognition::Conflict &&
			sample->source.kind == SpeedEraser::SourceKind::IntegratedPen;
		const CursorDevice device = !pen && !tabletMouse ? CursorDevice::Mouse
			: screenPen ? CursorDevice::ScreenPen : CursorDevice::Tablet;
		const CursorStyle style = !productSettings ? CursorStyle::None
			: device == CursorDevice::Mouse ? productSettings->mouse
			: screenPen ? productSettings->screenPen : productSettings->tablet;
		const bool eraser = selectedToolIsEraser || (pen && sample->inverted);
		if (!eraser)
		{
			if (!pen && !tabletMouse && mouseUsesSystemCursor)
			{
				TraceResolvedDrawingCursor(penSample, mouseSample, pointerAuthority,
					false, false,
					DrawingCursorDiagnosticVisualReason::MouseUsesSystemCursor);
				return visual;
			}
			// 产品仅按设备隐藏软/硬笔的小圆点；独立 API 保留旧 Contact 开关。
			const bool hideContact = productSettings
				? penIconAllowed && ShouldHideDotCursorOnContact(device, style, productSettings->dotHideOnContact)
				: !drawingCursorDuringContactEnabled;
			if ((pen || tabletMouse) && sample->inContact && hideContact)
			{
				TraceResolvedDrawingCursor(penSample, mouseSample, pointerAuthority,
					false, false,
					DrawingCursorDiagnosticVisualReason::PenContactDisabled);
				return visual;
			}
		}

		visual.visible = true;
		visual.x = sample->x;
		visual.y = sample->y;
		visual.appearance = eraser ? eraserAppearance : selectedAppearance;
		if (eraser && sample->inContact) visual.appearance.opacity = 1.0f;
		if (!eraser && productSettings)
		{
			const float scale = std::isfinite(dpiScale) && dpiScale > 0.0f
				? std::clamp(dpiScale, 0.25f, 8.0f) : 1.0f;
			if (penIconAllowed)
			{
				// 设备样式只作用于软/硬笔；荧光笔矩形、图形圆形和其它工具保持原几何与原高亮规则。
				ApplyCursorStyle(visual.appearance, style, scale,
					CursorOpacityPercent(*productSettings, style));
			}
			else
			{
				const bool highlight = !screenPen;
				visual.appearance.outlineWidth = (highlight ? kCursorHighlightEdgeDip : kCursorPlainEdgeDip) * scale;
				visual.appearance.outlineOpacity = highlight ? 1.0f :
					visual.appearance.opacity * visual.appearance.fillAlpha;
				visual.appearance.outlineRed = visual.appearance.outlineGreen =
					visual.appearance.outlineBlue = highlight ? 0.96f : 184.0f / 255.0f;
			}
		}
		else if (pen && !eraser && !translucentInkCursorEnabled &&
			visual.appearance.opacity >= 1.0f)
		{
			// 只把普通不透明 Pen 提升为实心；荧光笔和 Eraser Hover 保留工具 alpha。
			visual.appearance.opacity = 1.0f;
			visual.appearance.fillAlpha = 1.0f;
		}
		else if (!pen && !eraser && visual.appearance.opacity >= 1.0f)
		{
			// Mouse 的普通 Pen 应用光标保持正常 Alpha，部分透明工具仍使用真实 alpha。
			visual.appearance.opacity = 1.0f;
			visual.appearance.fillAlpha = 1.0f;
		}
		if (!IsValidDrawingCursorAppearance(visual.appearance)) visual.visible = false;
		TraceResolvedDrawingCursor(penSample, mouseSample, pointerAuthority,
			false, visual.visible, visual.visible
			? eraser ? DrawingCursorDiagnosticVisualReason::VisibleEraser
				: pen ? DrawingCursorDiagnosticVisualReason::VisiblePen
				: DrawingCursorDiagnosticVisualReason::VisibleMouse
			: DrawingCursorDiagnosticVisualReason::InvalidAppearance);
		return visual;
	}

	DrawingCursorVisual ResolveLaserDrawingCursorVisual(
		const DrawingCursorSample& penSample,
		const DrawingCursorSample& mouseSample,
		DrawingCursorPointerAuthority pointerAuthority,
		const DrawingCursorAppearance& laserAppearance) noexcept
	{
		DrawingCursorVisual visual;
		const DrawingCursorSample* sample = SelectPrimarySample(
			penSample, mouseSample, pointerAuthority);
		if (!sample)
		{
			TraceResolvedDrawingCursor(penSample, mouseSample, pointerAuthority,
				true, false, pointerAuthority == DrawingCursorPointerAuthority::Touch
				? DrawingCursorDiagnosticVisualReason::TouchAuthority
				: DrawingCursorDiagnosticVisualReason::NoSample);
			return visual;
		}
		if (sample->inContact)
		{
			TraceResolvedDrawingCursor(penSample, mouseSample, pointerAuthority,
				true, false, DrawingCursorDiagnosticVisualReason::LaserContact);
			return visual;
		}
		if (!IsValidDrawingCursorAppearance(laserAppearance))
		{
			TraceResolvedDrawingCursor(penSample, mouseSample, pointerAuthority,
				true, false, DrawingCursorDiagnosticVisualReason::InvalidAppearance);
			return visual;
		}
		visual.visible = true;
		visual.x = sample->x;
		visual.y = sample->y;
		visual.appearance = laserAppearance;
		TraceResolvedDrawingCursor(penSample, mouseSample, pointerAuthority,
			true, true, DrawingCursorDiagnosticVisualReason::VisibleLaser);
		return visual;
	}

	bool ShouldHideSystemDrawingCursor(DrawingCursorPointerAuthority pointerAuthority,
		bool selectedToolIsEraser, bool selectedToolIsLaser,
		bool penSampleValid, bool mouseSampleValid,
		bool mouseUsesSystemCursor, bool touchPanActive,
		bool realMouseTakeoverDuringTouchPan, bool mouseSampleIsTablet, bool canvasPanMode) noexcept
	{
		// 白板移动不画应用光标；仍保留 Touch 的隐藏与真实鼠标接管优先级。
		if (canvasPanMode && (!touchPanActive || realMouseTakeoverDuringTouchPan) &&
			(pointerAuthority != DrawingCursorPointerAuthority::Touch || realMouseTakeoverDuringTouchPan)) return false;
		// 开关开启时驱动注入的数位板鼠标按数位板行绘制应用光标，系统箭头必须隐藏。
		if (mouseSampleIsTablet) mouseUsesSystemCursor = false;
		// Eraser/Laser 始终由 Draw3 绘制专用光标，不依赖 event-only Touch owner 或 Hover sample。
		if (selectedToolIsEraser || selectedToolIsLaser) return true;
		if (touchPanActive)
		{
			if (!realMouseTakeoverDuringTouchPan) return true;
			pointerAuthority = DrawingCursorPointerAuthority::Mouse;
		}
		switch (pointerAuthority)
		{
		case DrawingCursorPointerAuthority::Pen:
			return true;
		case DrawingCursorPointerAuthority::Mouse:
			return !mouseUsesSystemCursor && mouseSampleValid;
		case DrawingCursorPointerAuthority::Touch:
			return true;
		default:
			return penSampleValid || (mouseSampleValid && !mouseUsesSystemCursor);
		}
	}

	DrawingCursorPointerAuthority ResolveDrawingCursorVisualAuthority(
		DrawingCursorPointerAuthority persistentOwner, bool touchCursorSuppressed,
		bool touchPanActive, bool realMouseTakeoverDuringTouchPan) noexcept
	{
		if (touchPanActive && realMouseTakeoverDuringTouchPan)
			return DrawingCursorPointerAuthority::Mouse;
		return touchCursorSuppressed ? DrawingCursorPointerAuthority::Touch : persistentOwner;
	}

	DrawingCursorPointerAuthority ResolveDrawingCursorOwnerForPointerEvent(
		DrawingCursorPointerAuthority currentOwner,
		DrawingCursorPointerAuthority pointerEventType,
		bool touchPanActive,
		bool realMouseTakeoverDuringTouchPan) noexcept
	{
		// 本轮真实 Mouse 已接管后，Touch/Pen 反馈不能再把系统箭头抢回隐藏状态。
		if (touchPanActive && realMouseTakeoverDuringTouchPan &&
			pointerEventType != DrawingCursorPointerAuthority::Mouse)
			return currentOwner;
		if (pointerEventType == DrawingCursorPointerAuthority::Pen ||
			pointerEventType == DrawingCursorPointerAuthority::Mouse)
			return pointerEventType;
		return currentOwner;
	}

	DrawingCursorPointerAuthority ResolveDrawingCursorOwnerAfterTouchPan(
		bool realMouseTakeoverDuringTouchPan,
		bool penSampleValid, bool mouseSampleValid) noexcept
	{
		if (realMouseTakeoverDuringTouchPan && mouseSampleValid)
			return DrawingCursorPointerAuthority::Mouse;
		if (penSampleValid) return DrawingCursorPointerAuthority::Pen;
		if (mouseSampleValid) return DrawingCursorPointerAuthority::Mouse;
		return DrawingCursorPointerAuthority::Unknown;
	}

	bool ShouldClearMouseCursorSampleForPointerEvent(
		DrawingCursorPointerAuthority pointerEventType,
		bool beginsContact) noexcept
	{
		return beginsContact &&
			pointerEventType == DrawingCursorPointerAuthority::Touch;
	}

	bool ShouldIgnoreMouseCursorMessage(bool promotedPointerMessage,
		bool pointerApiAvailable, bool penSampleValid,
		bool touchBarrierKnown, uint32_t mouseMessageTick,
		uint32_t touchBarrierTick,
		INPUT_MESSAGE_DEVICE_TYPE inputSource) noexcept
	{
		if (promotedPointerMessage) return true;
		// Windows 消息 tick 会回绕；有符号差值 <= 0 表示消息早于或等于 Touch barrier。
		if (touchBarrierKnown &&
			static_cast<LONG>(mouseMessageTick - touchBarrierTick) <= 0) return true;
		// 来源标记可捕获没有 promoted 签名的兼容 Mouse，Win7 缺失时沿用旧判断。
		if (inputSource == IMDT_TOUCH || inputSource == IMDT_PEN) return true;
		if (inputSource == IMDT_MOUSE || inputSource == IMDT_TOUCHPAD) return false;
		// Pointer API 能可靠过滤 Pen 提升消息；剩余 WM_MOUSE* 来自真实鼠标。
		return !pointerApiAvailable && penSampleValid;
	}

	bool ShouldIgnoreUnattributedTouchMouseMove(bool touchSuppressed,
		INPUT_MESSAGE_DEVICE_TYPE inputSource, bool touchPositionKnown,
		int touchX, int touchY, int mouseX, int mouseY) noexcept
	{
		return touchSuppressed && inputSource == IMDT_UNAVAILABLE &&
			touchPositionKnown && mouseX == touchX && mouseY == touchY;
	}

	MouseCursorMessageFilterResult FilterMouseCursorMessage(
		const MouseCursorMessageFilterInput& input) noexcept
	{
		MouseCursorMessageFilterResult result;
		result.sourceRejected = ShouldIgnoreMouseCursorMessage(input.promotedPointerMessage,
			input.pointerApiAvailable, input.penSampleValid, input.touchBarrierKnown,
			input.messageTick, input.touchBarrierTick, input.inputSource);
		if (result.sourceRejected)
		{
			const bool stale = input.touchBarrierKnown &&
				static_cast<LONG>(input.messageTick - input.touchBarrierTick) <= 0;
			result.rejectionReason = input.promotedPointerMessage ? "promoted-pointer" :
				stale ? "stale-touch-barrier" : input.inputSource == IMDT_TOUCH ? "source-touch" :
				input.inputSource == IMDT_PEN ? "source-pen" : "pen-compatibility-filter";
			return result;
		}
		// Pen 离开后仍保持归属；明确系统 Move 不是接管证据，不因按键位/坐标/间隔放行。
		const bool penOwnsCursor = input.pointerAuthority == DrawingCursorPointerAuthority::Pen;
		result.systemRejected = input.message == WM_MOUSEMOVE && (input.touchSuppressed || penOwnsCursor) &&
			input.sourceQuerySucceeded && input.inputSource == IMDT_UNAVAILABLE && input.origin == IMO_SYSTEM;
		if (result.systemRejected)
		{
			result.rejectionReason = input.touchSuppressed ? "system-touch-move" : "system-pen-move";
			return result;
		}
		// API 缺失/失败等仍沿用原位置回退；不能把所有未知来源或应用注入一并归为系统来源。
		const bool touchPositionMove = input.message == WM_MOUSEMOVE &&
			ShouldIgnoreUnattributedTouchMouseMove(input.touchSuppressed, input.inputSource,
				input.touchPositionKnown, input.touchX, input.touchY, input.mouseX, input.mouseY);
		result.buttonBypass = touchPositionMove && input.buttonDown;
		result.positionRejected = touchPositionMove && !input.buttonDown;
		if (result.positionRejected) result.rejectionReason = "unattributed-touch-position";
		return result;
	}

	bool ShouldTreatMouseContactAsPenCompatibilityMessage(bool touchPanActive,
		bool penSampleValid, bool mouseInContact, float positionDeltaX, float positionDeltaY,
		double sampleAgeSeconds) noexcept
	{
		if (!touchPanActive || !penSampleValid || !mouseInContact ||
			!std::isfinite(positionDeltaX) ||
			!std::isfinite(positionDeltaY) || !std::isfinite(sampleAgeSeconds) ||
			sampleAgeSeconds < 0.0 || sampleAgeSeconds > 0.1) return false;
		return std::hypot(positionDeltaX, positionDeltaY) <= 8.0f;
	}

	bool ShouldSuppressMouseButtonUpCursorSample(
		DrawingCursorPointerAuthority pointerAuthority) noexcept
	{
		return pointerAuthority == DrawingCursorPointerAuthority::Pen ||
			pointerAuthority == DrawingCursorPointerAuthority::Touch;
	}

	bool ShouldSuppressPenFeedbackForTouchPan(bool touchPanActive,
		bool suppressionLatched, bool penPointer, bool inContact) noexcept
	{
		return penPointer && (suppressionLatched || (touchPanActive && inContact));
	}

	DrawingCursorVisual MakeTouchEraserDrawingCursorVisual(float x, float y,
		const DrawingCursorAppearance& eraserAppearance) noexcept
	{
		DrawingCursorVisual visual;
		if (!std::isfinite(x) || !std::isfinite(y) ||
			!IsValidDrawingCursorAppearance(eraserAppearance)) return visual;
		visual.visible = true;
		visual.x = x;
		visual.y = y;
		visual.appearance = eraserAppearance;
		visual.appearance.opacity = 1.0f;
		return visual;
	}

	DrawingCursorVisual MakeTouchPenDrawingCursorVisual(float x, float y,
		const DrawingCursorAppearance& penAppearance, CursorStyle style,
		float dpiScale, const CursorSettings* productSettings) noexcept
	{
		DrawingCursorVisual visual;
		if (style == CursorStyle::None || !std::isfinite(x) || !std::isfinite(y) ||
			!IsValidDrawingCursorAppearance(penAppearance)) return visual;
		const float scale = std::isfinite(dpiScale) && dpiScale > 0.0f
			? std::clamp(dpiScale, 0.25f, 8.0f) : 1.0f;
		visual.visible = true;
		visual.x = x;
		visual.y = y;
		visual.appearance = penAppearance;
		ApplyCursorStyle(visual.appearance, style, scale,
			productSettings ? CursorOpacityPercent(*productSettings, style) : DefaultCursorOpacityPercent(style));
		if (!IsValidDrawingCursorAppearance(visual.appearance)) visual.visible = false;
		return visual;
	}

	RECT DrawingCursorVisualBounds(const DrawingCursorVisual& visual,
		int canvasWidth, int canvasHeight) noexcept
	{
		if (!visual.visible || !IsValidDrawingCursorAppearance(visual.appearance) ||
			!std::isfinite(visual.x) || !std::isfinite(visual.y) ||
			canvasWidth <= 0 || canvasHeight <= 0) return {};
		const double centerX = static_cast<double>(visual.x) + visual.appearance.centerOffsetX;
		const double centerY = static_cast<double>(visual.y) + visual.appearance.centerOffsetY;
		// 档内最多放大 1.25 倍；超过 1024 档时仍包含同比放大的透明 AA 边缘。
		const double padding = visual.appearance.shape == DrawingCursorShape::EraserSprite
			? std::max(2.5, 2.0 * std::min(visual.appearance.width, visual.appearance.height) / 1024.0)
			: static_cast<double>(kCursorBoundsPaddingPx);
		const double halfWidth = static_cast<double>(visual.appearance.width) * 0.5 + padding;
		const double halfHeight = static_cast<double>(visual.appearance.height) * 0.5 + padding;
		// 先在 double 域裁到画布，再转换为 LONG，避免极大有限坐标触发未定义行为。
		RECT bounds = {
			static_cast<LONG>(std::clamp(std::floor(centerX - halfWidth),
				0.0, static_cast<double>(canvasWidth))),
			static_cast<LONG>(std::clamp(std::floor(centerY - halfHeight),
				0.0, static_cast<double>(canvasHeight))),
			static_cast<LONG>(std::clamp(std::ceil(centerX + halfWidth),
				0.0, static_cast<double>(canvasWidth))),
			static_cast<LONG>(std::clamp(std::ceil(centerY + halfHeight),
				0.0, static_cast<double>(canvasHeight)))
		};
		return bounds.left < bounds.right && bounds.top < bounds.bottom ? bounds : RECT{};
	}

	bool AreDrawingCursorVisualsEquivalent(
		const DrawingCursorVisual& left, const DrawingCursorVisual& right) noexcept
	{
		if (left.visible != right.visible) return false;
		if (!left.visible) return true;
		return FloatEqual(left.x, right.x) && FloatEqual(left.y, right.y) &&
			AppearanceEqual(left.appearance, right.appearance);
	}
}

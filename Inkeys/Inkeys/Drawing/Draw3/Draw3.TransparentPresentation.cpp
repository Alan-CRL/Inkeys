module;

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "Draw3.Performance.h"
#include "Draw3.DiagnosticOutput.h"
#include "../../../../Tests/support/Record.h"
#include "../../../IdtStart.h"
#include "Draw3.CompositionClock.h"
#include "Draw3.FrameOverlay.h"
#include "Draw3.HiddenWindowTest.h"
#include "Draw3.EnvironmentTarget.h"
#include "Draw3.PresentationLayers.h"
#include "Draw3.WhiteboardControlsHost.h"
#include "Draw3.ShapeInteraction.h"
#include <memory>
#include <chrono>
#include "Draw3.Win7DwmPolicy.h"
#include "Draw3.FrameLatencyGate.h"
#include "Draw3.Presentation.h"
#include "Draw3.PresentationFallbackReport.h"
#include "Draw3.UlwReadbackPacing.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <atomic>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <dcomp.h>
#include <d3d11.h>
#include <d2d1_1.h>
#include <functional>
#include <future>
#include <DirectXMath.h>
#include <dwmapi.h>
#include <dxgi1_2.h>
#include <dxgi1_3.h>
#include <exception>
#include <initializer_list>
#include <iomanip>
#include <string>
#include <iostream>
#include <limits>
#include <new>
#include <optional>
#include <span>
#include <sstream>
#include <utility>
#include <vector>
#include <windows.h>
#include <wrl/client.h>

// ULW 逐行复制的单遍 SIMD 内核：ARM64 用 NEON，x86/x64 用 SSE2（v143 x86 默认 /arch:SSE2）。
#if defined(_M_ARM64)
#include <arm_neon.h>
#define INKEYS_ULW_COPY_NEON 1
#elif defined(_M_X64) || defined(_M_IX86)
#include <emmintrin.h>
#define INKEYS_ULW_COPY_SSE2 1
#endif

#include "../../Helper/FailedCleanupDeadline.h"

#pragma comment(lib, "dwmapi.lib")

module Inkeys.Drawing.Draw3.transparent_presentation;

import Inkeys.Drawing.Draw3.diagnostics;
import Inkeys.Drawing.Draw3.pen_cursor;
import Inkeys.UI.Bar;
import Inkeys.UI.UI3.DirtyRegion;
import Inkeys.UI.UI3.SurfaceCapacity;
import Inkeys.Drawing.Draw3.window_control;
import Inkeys.Drawing.Draw3.dirty_region;
import Inkeys.Drawing.Draw3.environments;
import Inkeys.Drawing.Draw3.drawing_controller;

namespace Inkeys::Drawing::Draw3
{
	const char* TransparentPresentModeName(TransparentPresentMode mode)
	{
		switch (mode)
		{
		case TransparentPresentMode::UlwDirtyRect: return "UlwDirtyRect";
		case TransparentPresentMode::DirectCompositionVisualTree: return "DirectCompositionVisualTree";
		case TransparentPresentMode::DwmBlurBehind: return "Win7Dwm";
		case TransparentPresentMode::OpaqueHwndFlip: return "OpaqueHwndFlip";
		case TransparentPresentMode::OpaqueWin7Sequential: return "OpaqueWin7Sequential";
		default: return "Unknown";
		}
	}

	namespace
	{
		// 连续“GPU 忙超时”不计入熔断的时长上限（R5）：实测压力下单包排队可达 2.3 s，留出余量。
		constexpr double kGpuBusyNeutralLimitMs = 5000.0;

		HMODULE LoadSystemLibrary(const wchar_t* fileName) noexcept
		{
			if (!fileName || fileName[0] == L'\0') return nullptr;
			wchar_t path[MAX_PATH] = {};
			UINT length = GetSystemDirectoryW(path, ARRAYSIZE(path));
			if (length == 0 || length >= ARRAYSIZE(path)) return nullptr;
			if (path[length - 1] != L'\\')
			{
				if (length + 1 >= ARRAYSIZE(path)) return nullptr;
				path[length++] = L'\\';
			}
			const size_t nameLength = std::wcslen(fileName);
			if (nameLength >= ARRAYSIZE(path) - length) return nullptr;
			std::wmemcpy(path + length, fileName, nameLength + 1);
			return LoadLibraryW(path); // 绝对系统路径避免 DLL 搜索顺序劫持。
		}

		bool IsUlwMode(TransparentPresentMode mode)
		{
			return mode == TransparentPresentMode::UlwDirtyRect;
		}

		bool IsDirectCompositionMode(TransparentPresentMode mode)
		{
			return mode == TransparentPresentMode::DirectCompositionVisualTree;
		}

		bool IsDwmBlurBehindMode(TransparentPresentMode mode)
		{
			return mode == TransparentPresentMode::DwmBlurBehind;
		}

		bool IsOpaqueHwndMode(TransparentPresentMode mode)
		{
			return mode == TransparentPresentMode::OpaqueHwndFlip || mode == TransparentPresentMode::OpaqueWin7Sequential;
		}

		bool IsGpuMode(TransparentPresentMode mode)
		{
			return IsDirectCompositionMode(mode) || IsDwmBlurBehindMode(mode);
		}

		constexpr TransparentPresentMode FirstProductMode(std::optional<TransparentPresentMode> preferred, bool allowDirectComposition) noexcept
		{
			if (preferred == TransparentPresentMode::DwmBlurBehind) return *preferred;
			if (preferred == TransparentPresentMode::UlwDirtyRect) return *preferred;
			return allowDirectComposition ? TransparentPresentMode::DirectCompositionVisualTree : TransparentPresentMode::UlwDirtyRect;
		}
		static_assert(FirstProductMode(std::nullopt, true) == TransparentPresentMode::DirectCompositionVisualTree);
		static_assert(FirstProductMode(std::nullopt, false) == TransparentPresentMode::UlwDirtyRect);
		static_assert(FirstProductMode(TransparentPresentMode::DwmBlurBehind, false) == TransparentPresentMode::DwmBlurBehind);
		static_assert(FirstProductMode(TransparentPresentMode::UlwDirtyRect, true) == TransparentPresentMode::UlwDirtyRect);
		static_assert(FirstProductMode(TransparentPresentMode::DirectCompositionVisualTree, false) == TransparentPresentMode::UlwDirtyRect);

		// 产品启动候选，ULW 恒为末项（terminal）。自动：DComp（可用时）→ Win7Dwm（仅 Win7 系统，SP1/Aero/着色
		// 先决条件由 TryInitialize 在改动窗口前检查）→ ULW；手选沿用“首选 → ULW”，手选 DComp 不经过 Win7Dwm。
		// Win7 没有 dcomp.dll，DComp 在改动窗口样式前即被拒绝，Win7Dwm 拿到的是未改动的窗口。
		struct ProductModeChain
		{
			TransparentPresentMode modes[3]{};
			size_t count = 0;
		};

		constexpr ProductModeChain BuildProductModeChain(std::optional<TransparentPresentMode> preferred,
			bool allowDirectComposition, bool belowWindows8) noexcept
		{
			ProductModeChain chain;
			const auto first = FirstProductMode(preferred, allowDirectComposition);
			if (first != TransparentPresentMode::UlwDirtyRect) chain.modes[chain.count++] = first;
			if (!preferred && belowWindows8 && first != TransparentPresentMode::DwmBlurBehind)
				chain.modes[chain.count++] = TransparentPresentMode::DwmBlurBehind;
			chain.modes[chain.count++] = TransparentPresentMode::UlwDirtyRect;
			return chain;
		}

		constexpr bool ChainIs(const ProductModeChain& chain, TransparentPresentMode a,
			std::optional<TransparentPresentMode> b = std::nullopt, std::optional<TransparentPresentMode> c = std::nullopt) noexcept
		{
			const size_t expected = 1 + (b ? 1 : 0) + (c ? 1 : 0);
			return chain.count == expected && chain.modes[0] == a && (!b || chain.modes[1] == *b) && (!c || chain.modes[2] == *c);
		}
		static_assert(ChainIs(BuildProductModeChain(std::nullopt, true, false),
			TransparentPresentMode::DirectCompositionVisualTree, TransparentPresentMode::UlwDirtyRect));
		static_assert(ChainIs(BuildProductModeChain(std::nullopt, true, true), TransparentPresentMode::DirectCompositionVisualTree,
			TransparentPresentMode::DwmBlurBehind, TransparentPresentMode::UlwDirtyRect));
		static_assert(ChainIs(BuildProductModeChain(std::nullopt, false, true),
			TransparentPresentMode::DwmBlurBehind, TransparentPresentMode::UlwDirtyRect));
		static_assert(ChainIs(BuildProductModeChain(std::nullopt, false, false), TransparentPresentMode::UlwDirtyRect));
		static_assert(ChainIs(BuildProductModeChain(TransparentPresentMode::DwmBlurBehind, false, true),
			TransparentPresentMode::DwmBlurBehind, TransparentPresentMode::UlwDirtyRect));
		static_assert(ChainIs(BuildProductModeChain(TransparentPresentMode::DwmBlurBehind, true, false),
			TransparentPresentMode::DwmBlurBehind, TransparentPresentMode::UlwDirtyRect));
		static_assert(ChainIs(BuildProductModeChain(TransparentPresentMode::DirectCompositionVisualTree, true, true),
			TransparentPresentMode::DirectCompositionVisualTree, TransparentPresentMode::UlwDirtyRect));
		static_assert(ChainIs(BuildProductModeChain(TransparentPresentMode::DirectCompositionVisualTree, false, true),
			TransparentPresentMode::UlwDirtyRect));
		static_assert(ChainIs(BuildProductModeChain(TransparentPresentMode::UlwDirtyRect, true, true), TransparentPresentMode::UlwDirtyRect));

		bool IsBelowWindows8() noexcept
		{
			const auto version = GetWindowsVersion();
			return version.majorVersion < 6 || (version.majorVersion == 6 && version.minorVersion < 2);
		}

		// 查询 API 返回值与玻璃是否可用是两个条件，保留具体失败步骤供设置页诊断。
		HRESULT CheckWin7Dwm(const char*& stage) noexcept
		{
			const auto version = GetWindowsVersion();
			return CheckWin7DwmEnvironment(version.majorVersion, version.minorVersion, version.buildNumber,
				stage, DwmIsCompositionEnabled, DwmGetColorizationColor);
		}

		const char* SwapChainCreationStepName(TransparentPresentMode mode, bool waitable)
		{
			if (IsDirectCompositionMode(mode))
				return waitable ? "CreateWaitableSwapChainForComposition" : "CreateSwapChainForComposition";
			return waitable ? "CreateWaitableSwapChainForHwnd" : "CreateSwapChainForHwnd";
		}

		double QpcMilliseconds() noexcept
		{
			static const double ticksToMilliseconds = []() noexcept
			{
				LARGE_INTEGER frequency = {};
				return QueryPerformanceFrequency(&frequency) && frequency.QuadPart > 0
					? 1000.0 / static_cast<double>(frequency.QuadPart) : 0.0;
			}();
			LARGE_INTEGER counter = {};
			QueryPerformanceCounter(&counter);
			return static_cast<double>(counter.QuadPart) * ticksToMilliseconds;
		}

		// DWM 合成刷新间隔，作为帧延迟等待超时的下界；取不到或不合理时按 60 Hz。
		double QueryCompositionRefreshMilliseconds() noexcept
		{
			DWM_TIMING_INFO timing = {};
			timing.cbSize = sizeof(timing);
			LARGE_INTEGER frequency = {};
			if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &timing)) &&
				QueryPerformanceFrequency(&frequency) && frequency.QuadPart > 0)
			{
				const double milliseconds = static_cast<double>(timing.qpcRefreshPeriod) * 1000.0 /
					static_cast<double>(frequency.QuadPart);
				if (milliseconds >= 1.0 && milliseconds <= 100.0) return milliseconds;
			}
			return kFrameLatencyDefaultRefreshMs;
		}

		double MonitorModeRefreshHz(const wchar_t* deviceName) noexcept
		{
			DEVMODEW mode = {};
			mode.dmSize = sizeof(mode);
			if (EnumDisplaySettingsW(deviceName, ENUM_CURRENT_SETTINGS, &mode) &&
				mode.dmDisplayFrequency > 1 && mode.dmDisplayFrequency < 1000)
				return static_cast<double>(mode.dmDisplayFrequency);
			return 0.0;
		}

		HRESULT CheckDirectCompositionApi(const char*& stage)
		{
			stage = "LoadLibrary(dcomp.dll)";
			const HMODULE module = LoadSystemLibrary(L"dcomp.dll");
			if (!module)
			{
				const DWORD error = GetLastError();
				return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
			}
			stage = "GetProcAddress(DCompositionCreateDevice)";
			const FARPROC createDevice = GetProcAddress(module, "DCompositionCreateDevice");
			const DWORD error = createDevice ? ERROR_SUCCESS : GetLastError();
			FreeLibrary(module);
			return createDevice ? S_OK : (error ? HRESULT_FROM_WIN32(error) : E_FAIL);
		}

		bool ApplyExternalWindowStyle(HWND window, const TransparentPresentationCallbacks& callbacks,
			bool noRedirectionBitmap, bool layered)
		{
			if (!window || !callbacks.setExtendedStyleFlags) return false;
			DWORD setMask = 0;
			DWORD clearMask = 0;
			if (noRedirectionBitmap) setMask |= WS_EX_NOREDIRECTIONBITMAP;
			else clearMask |= WS_EX_NOREDIRECTIONBITMAP;
			if (layered) setMask |= WS_EX_LAYERED;
			else clearMask |= WS_EX_LAYERED;
			return callbacks.setExtendedStyleFlags(callbacks.context, window, setMask, clearMask);
		}

		struct UlwDirtyCopyResult
		{
			bool allZeroAlpha = true;
			bool premultipliedAlphaValid = true;
			bool fullFrameAllZeroAlpha = false;
		};

		bool IsEmptyUlwRect(RECT rect) noexcept
		{
			return rect.left >= rect.right || rect.top >= rect.bottom;
		}

		RECT ClipUlwRect(RECT rect, RECT bounds) noexcept
		{
			return RECT{ std::max(bounds.left, rect.left), std::max(bounds.top, rect.top),
				std::min(bounds.right, rect.right), std::min(bounds.bottom, rect.bottom) };
		}

		RECT UnionUlwRect(RECT first, RECT second) noexcept
		{
			if (IsEmptyUlwRect(first)) return second;
			if (IsEmptyUlwRect(second)) return first;
			return RECT{ std::min(first.left, second.left), std::min(first.top, second.top),
				std::max(first.right, second.right), std::max(first.bottom, second.bottom) };
		}

		// 主画布异步读回每次调用时由 Impl 提供的帧时序与合成时钟。
		struct UlwFrameTiming
		{
			double nowMs = 0.0;
			double frameStartMs = 0.0;  // 0 = 帧循环外
			double frameIntervalMs = 1000.0 / 120.0;
			double refreshMs = kFrameLatencyDefaultRefreshMs;
			bool aligned = false;       // DWM 合成、对齐开启、即时模式且时钟有效
			const CompositionClock* clock = nullptr;
		};

		struct UlwPixelStatistics
		{
			size_t alphaNonzero = 0;
			size_t rgbNonzero = 0;
			BYTE maxBgra[4]{};
			RECT alphaBounds{}; // 非零 alpha 的半开区间；全零时保持空矩形。
			bool premultipliedAlphaValid = true;

			void Include(const BYTE* pixel, LONG x, LONG y)
			{
				if (pixel[3] != 0)
				{
					if (alphaNonzero++ == 0) alphaBounds = RECT{ x, y, x + 1, y + 1 };
					else
					{
						alphaBounds.left = std::min(alphaBounds.left, x);
						alphaBounds.top = std::min(alphaBounds.top, y);
						alphaBounds.right = std::max(alphaBounds.right, x + 1);
						alphaBounds.bottom = std::max(alphaBounds.bottom, y + 1);
					}
				}
				if (pixel[0] != 0 || pixel[1] != 0 || pixel[2] != 0) ++rgbNonzero;
				for (size_t channel = 0; channel < 4; ++channel)
					maxBgra[channel] = std::max(maxBgra[channel], pixel[channel]);
				premultipliedAlphaValid = premultipliedAlphaValid &&
					pixel[0] <= pixel[3] && pixel[1] <= pixel[3] && pixel[2] <= pixel[3];
			}
		};

		struct UlwPixelDiagnostic
		{
			size_t pixelCount = 0;
			UlwPixelStatistics source;
			UlwPixelStatistics finalDib;
			POINT samplePosition{};
			BYTE sampleSourceBgra[4]{};
			BYTE sampleFinalBgra[4]{};
		};

		constexpr BYTE ComposePrimaryHitUnderlayAlpha(BYTE sourceAlpha) noexcept
		{
			const unsigned int alpha = sourceAlpha;
			return static_cast<BYTE>(alpha + ((255u - alpha) + 127u) / 255u);
		}

#if defined(INKEYS_ULW_COPY_NEON) || defined(INKEYS_ULW_COPY_SSE2)
		constexpr bool kUlwSimdCopyAvailable = true;
#else
		constexpr bool kUlwSimdCopyAvailable = false;
#endif

		// 单遍处理一行：复制到 DIB 的同时累计源 alpha 是否全零、按需补命中底层 alpha、检查最终像素预乘合法性。
		// 命中底层公式等价于 α ≤ 127 ? α + 1 : α；结果与标量两遍版本逐字节一致。
		inline void CopyUlwRowSinglePass(const BYTE* source, BYTE* destination, size_t pixelCount,
			bool applyPrimaryHitUnderlay, bool& anySourceAlpha, bool& premultipliedAlphaValid) noexcept
		{
			size_t x = 0;
#if defined(INKEYS_ULW_COPY_NEON)
			// 每次 16 字节 = 4 个 BGRA 像素；脏区 left 与 RowPitch 都可能让地址不对齐，使用非对齐读写。
			static constexpr std::uint8_t alphaLanes[16] = { 3, 3, 3, 3, 7, 7, 7, 7, 11, 11, 11, 11, 15, 15, 15, 15 };
			const uint8x16_t broadcastAlpha = vld1q_u8(alphaLanes);
			const uint8x16_t alphaOnly = vreinterpretq_u8_u32(vdupq_n_u32(0xFF000000u));
			const uint8x16_t alphaOne = vreinterpretq_u8_u32(vdupq_n_u32(0x01000000u));
			const int8x16_t signedZero = vdupq_n_s8(0);
			uint8x16_t sourceAlphaBits = vdupq_n_u8(0);
			uint8x16_t invalidBits = vdupq_n_u8(0);
			for (; x + 4 <= pixelCount; x += 4)
			{
				uint8x16_t pixels = vld1q_u8(source + x * 4);
				sourceAlphaBits = vorrq_u8(sourceAlphaBits, vandq_u8(pixels, alphaOnly));
				if (applyPrimaryHitUnderlay)
				{
					// α ≤ 127 ⇔ 按有符号字节 ≥ 0；掩码只保留 α 通道的 +1，结果最大 128 不会溢出。
					const uint8x16_t lowAlpha = vcgeq_s8(vreinterpretq_s8_u8(pixels), signedZero);
					pixels = vaddq_u8(pixels, vandq_u8(lowAlpha, alphaOne));
				}
				// 把最终 α 复制到四个通道：max(像素, α) == α 当且仅当 B、G、R ≤ α。
				const uint8x16_t alpha = vqtbl1q_u8(pixels, broadcastAlpha);
				invalidBits = vorrq_u8(invalidBits, veorq_u8(vmaxq_u8(pixels, alpha), alpha));
				vst1q_u8(destination + x * 4, pixels);
			}
			anySourceAlpha = anySourceAlpha || vmaxvq_u8(sourceAlphaBits) != 0;
			premultipliedAlphaValid = premultipliedAlphaValid && vmaxvq_u8(invalidBits) == 0;
#elif defined(INKEYS_ULW_COPY_SSE2)
			const __m128i alphaOnly = _mm_set1_epi32(static_cast<int>(0xFF000000u));
			const __m128i alphaOne = _mm_set1_epi32(0x01000000);
			const __m128i minusOne = _mm_set1_epi32(-1);
			const __m128i zero = _mm_setzero_si128();
			__m128i sourceAlphaBits = zero;
			__m128i invalidBits = zero;
			for (; x + 4 <= pixelCount; x += 4)
			{
				__m128i pixels = _mm_loadu_si128(reinterpret_cast<const __m128i*>(source + x * 4));
				sourceAlphaBits = _mm_or_si128(sourceAlphaBits, _mm_and_si128(pixels, alphaOnly));
				if (applyPrimaryHitUnderlay)
				{
					// α ≤ 127 ⇔ 按有符号字节 > -1；掩码只保留 α 通道的 +1，结果最大 128 不会溢出。
					const __m128i lowAlpha = _mm_cmpgt_epi8(pixels, minusOne);
					pixels = _mm_add_epi8(pixels, _mm_and_si128(lowAlpha, alphaOne));
				}
				// SSE2 没有字节重排：用移位把 α 复制到四个通道，再用 max(像素, α) == α 判断预乘。
				__m128i alpha = _mm_srli_epi32(pixels, 24);
				alpha = _mm_or_si128(alpha, _mm_slli_epi32(alpha, 8));
				alpha = _mm_or_si128(alpha, _mm_slli_epi32(alpha, 16));
				invalidBits = _mm_or_si128(invalidBits, _mm_xor_si128(_mm_max_epu8(pixels, alpha), alpha));
				_mm_storeu_si128(reinterpret_cast<__m128i*>(destination + x * 4), pixels);
			}
			anySourceAlpha = anySourceAlpha || _mm_movemask_epi8(_mm_cmpeq_epi8(sourceAlphaBits, zero)) != 0xFFFF;
			premultipliedAlphaValid = premultipliedAlphaValid && _mm_movemask_epi8(_mm_cmpeq_epi8(invalidBits, zero)) == 0xFFFF;
#endif
			// 行尾不足 4 像素（或无 SIMD 的平台）走标量。
			for (; x < pixelCount; ++x)
			{
				const BYTE* sourcePixel = source + x * 4;
				BYTE* pixel = destination + x * 4;
				std::memcpy(pixel, sourcePixel, 4);
				anySourceAlpha = anySourceAlpha || sourcePixel[3] != 0;
				if (applyPrimaryHitUnderlay) pixel[3] = ComposePrimaryHitUnderlayAlpha(sourcePixel[3]);
				premultipliedAlphaValid = premultipliedAlphaValid &&
					pixel[0] <= pixel[3] && pixel[1] <= pixel[3] && pixel[2] <= pixel[3];
			}
		}

		// ScalarOnly=true 保留原两遍标量实现，供基准与逐字节对照；像素诊断采样帧也走标量。
		template <bool InspectPixels = false, bool ScalarOnly = false, typename AfterCopy>
		UlwDirtyCopyResult CopyAndInspectUlwDirtyRows(const BYTE* mapped, size_t rowPitch,
			BYTE* dib, int dibWidth, int dibHeight, RECT dirty, bool presentFull,
			bool applyPrimaryHitUnderlay, AfterCopy afterCopy, UlwPixelDiagnostic* diagnostic = nullptr)
		{
			const size_t pixelCount = static_cast<size_t>(dirty.right - dirty.left);
			const size_t copyBytes = pixelCount * 4;
			const BYTE* source = mapped + static_cast<size_t>(dirty.top) * rowPitch +
				static_cast<size_t>(dirty.left) * 4;
			BYTE* destination = dib + static_cast<size_t>(dirty.top) *
				static_cast<size_t>(dibWidth) * 4 + static_cast<size_t>(dirty.left) * 4;
			UlwDirtyCopyResult result;
			if constexpr (!InspectPixels && !ScalarOnly && kUlwSimdCopyAvailable)
			{
				bool anySourceAlpha = false;
				bool premultipliedAlphaValid = true;
				for (LONG y = dirty.top; y < dirty.bottom; ++y)
				{
					const size_t row = static_cast<size_t>(y - dirty.top);
					CopyUlwRowSinglePass(source + row * rowPitch,
						destination + row * static_cast<size_t>(dibWidth) * 4, pixelCount,
						applyPrimaryHitUnderlay, anySourceAlpha, premultipliedAlphaValid);
				}
				result.allZeroAlpha = !anySourceAlpha;
				result.premultipliedAlphaValid = premultipliedAlphaValid;
			}
			else // 诊断采样帧与标量基准：原两遍实现（memcpy 后逐像素检查）。
			for (LONG y = dirty.top; y < dirty.bottom; ++y)
			{
				const size_t row = static_cast<size_t>(y - dirty.top);
				const BYTE* sourceRow = source + row * rowPitch;
				BYTE* destinationRow = destination + row * static_cast<size_t>(dibWidth) * 4;
				std::memcpy(destinationRow, sourceRow, copyBytes); // 逐行处理 RowPitch 和 DIB stride 不同的情况。
				for (size_t x = 0; x < pixelCount; ++x)
				{
					BYTE* pixel = destinationRow + x * 4;
					const BYTE sourceAlpha = sourceRow[x * 4 + 3];
					result.allZeroAlpha = result.allZeroAlpha && sourceAlpha == 0;
					if (applyPrimaryHitUnderlay)
					{
						// 黑色底层不改 RGB；按预乘 alpha 的 OVER 公式计算最终 8-bit alpha。
						pixel[3] = ComposePrimaryHitUnderlayAlpha(sourceAlpha);
					}
					if constexpr (InspectPixels)
					{
						// 原始 BGRA 在命中底层合成前的 staging 中读取，不能拿 alpha=1 当成出墨证据。
						const BYTE* sourcePixel = sourceRow + x * 4;
						const LONG canvasX = dirty.left + static_cast<LONG>(x);
						diagnostic->source.Include(sourcePixel, canvasX, y);
						diagnostic->finalDib.Include(pixel, canvasX, y);
						if (diagnostic->pixelCount++ == 0 || sourceAlpha > diagnostic->sampleSourceBgra[3])
						{
							diagnostic->samplePosition = POINT{ canvasX, y };
							std::memcpy(diagnostic->sampleSourceBgra, sourcePixel, 4);
							std::memcpy(diagnostic->sampleFinalBgra, pixel, 4);
						}
					}
					const BYTE alpha = pixel[3];
					result.premultipliedAlphaValid = result.premultipliedAlphaValid &&
						pixel[0] <= alpha && pixel[1] <= alpha && pixel[2] <= alpha;
				}
			}
			afterCopy();
			result.fullFrameAllZeroAlpha = presentFull && result.allZeroAlpha &&
				dirty.left == 0 && dirty.top == 0 && dirty.right == dibWidth &&
				dirty.bottom == dibHeight;
			return result;
		}

		struct UlwBatchStats
		{
			UINT calls = 0;
			std::uint64_t committedArea = 0;
			std::uint64_t copiedArea = 0;
		};

		struct UlwDirtyRectPresenter
		{
			PerformanceSession* performanceSession = nullptr;
			const char* diagnosticRole = "Drawpad";
			bool applyPrimaryHitUnderlay = false;
			HWND window = nullptr;
			Microsoft::WRL::ComPtr<ID3D11Device> device;
			Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
			Microsoft::WRL::ComPtr<ID3D11Texture2D> stagingTexture;
			UINT stagingWidth = 0;
			UINT stagingHeight = 0;
			std::uint64_t stagingBytes = 0;
			HDC memoryDC = nullptr;
			HBITMAP dibBitmap = nullptr;
			HGDIOBJ oldBitmap = nullptr;
			void* dibBits = nullptr;
			int dibWidth = 0;
			int dibHeight = 0;
			UINT finalTextureWidth = 0;
			UINT finalTextureHeight = 0;
			TransparentPresentObservation lastObservation{};
			bool presentSuccessLogged = false;
			bool presentFailureLogged = false;
			bool pixelDiagnosticLogged = false;
			bool forceFullUlwUpdate = false;
			std::atomic<bool> multiStepCommitEnabled{ true };
			UINT lastCommittedRectCount = 0;
			DirtyRegion* testCommitRects = nullptr; // 仅流水线自测记录实际调用的区域。
			bool needsFullReadback = true;
			bool committedFullFrameClean = false;
			ULONGLONG lastPixelDiagnosticTick = 0;
			POINT lastDestination{};
			SIZE lastDestinationSize{};
			POINT lastSource{};
			BLENDFUNCTION lastBlend{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
			DWORD lastUpdateFlags = ULW_ALPHA;

			// ===== 异步读回（仅主画布，design §5）=====
			// 最终纹理只有一张：GPU 按命令顺序执行，“拷贝 N 到槽”先于“画第 N+1 帧”完成，后续改写不影响已入队的拷贝。
			// DIB 持久，各次提交按顺序只写自己的脏区，所以每个槽只需包含本次提交的脏区。
			enum class CompletionPoint : std::uint8_t { Sync, FrameStart, Backpressure, Present, FrameEnd, BeforeIdle };
			struct Commit
			{
				bool active = false;
				int slot = 0;
				DirtyRegion region;
				bool presentFull = false;
				bool multiStepCommit = false;
				double issuedMs = 0.0;   // 拷贝入队时刻
				double contentMs = 0.0;  // 本次提交包含的最早一帧写入纹理的时刻（节流合并时早于 issuedMs）
				double deadlineMs = 0.0; // 对齐时瞄准的截止，0 = 未对齐
			};
			struct Completion
			{
				bool ok = true;
				bool notReady = false;
				double mapWaitMs = 0.0;
				double rowsMs = 0.0;
				double ulwMs = 0.0;
			};
			struct IssueResult
			{
				bool ok = true;
				double waitedMs = 0.0;      // 本次调用中全部阻塞 Map 的时长（背压 + 立即完成）
				double currentWaitMs = 0.0; // 立即完成本次提交时的阻塞时长
			};
			struct PipelineSummary
			{
				double startMs = 0.0;
				std::uint32_t immediate = 0, deferred = 0, probeHit = 0, backpressure = 0, frameEnd = 0, beforeIdle = 0, skipped = 0, commits = 0;
				double mapWaitSumMs = 0.0, mapWaitMaxMs = 0.0, lagSumMs = 0.0, lagMaxMs = 0.0, rowsSumMs = 0.0, ulwSumMs = 0.0;
				std::uint64_t ulwCalls = 0, committedArea = 0, copiedArea = 0;
				std::uint32_t alignedCommits = 0, lateCount = 0;
				double leadSumMs = 0.0, leadMinMs = 0.0;
			};
			bool asyncFused = false; // 探测出现非“仍在绘制”的错误或第二个槽建不出来：改走同步，由 Impl 记为会话级熔断
			Microsoft::WRL::ComPtr<ID3D11Texture2D> stagingTextureAlt; // 第二个 Staging 槽，仅异步时创建
			Commit pending;
			DirtyRegion accumulatedDirty;
			bool hasAccumulated = false;
			double accumulatedSinceMs = 0.0;
			UlwReadbackPacing pacing;
			UlwCommitPlanner planner;
			PipelineSummary pipelineSummary;
			// 成功提交批次数与最近一次的完成时刻（单调递增，Reset 不清零），供设备性能统计按刷新周期计数。
			// 诊断占比跟随拷贝入队的像素，下一帧完成旧批次时使用旧值。
			double composedPlaceholderPct = -1.0, committedPlaceholderPct = 0.0;
			std::array<double, 2> slotPlaceholderPct{};

			void SetPanDiagnostics(const DCompPresentDiagnostics* diagnostics) noexcept
			{
				if (diagnostics)
				{
					if (composedPlaceholderPct < 0.0) slotPlaceholderPct = {};
					composedPlaceholderPct = diagnostics->placeholderPct;
				}
				else if (composedPlaceholderPct >= 0.0) composedPlaceholderPct = -1.0;
			}
			std::uint64_t completedUpdates = 0;
			double lastUpdateMs = 0.0;
			double* manualPresentMs = nullptr;

			ID3D11Texture2D* SlotTexture(int slot) const noexcept
			{
				return slot == 0 ? stagingTexture.Get() : stagingTextureAlt.Get();
			}

			void ClearAccumulated() noexcept
			{
				hasAccumulated = false;
				accumulatedDirty.Clear();
				accumulatedSinceMs = 0.0;
			}

			// 丢弃待完成提交与累计脏区（不 Map，设备可能已移除）：DIB 缺了这些内容，下一次必须整帧读回。
			void DiscardPipeline() noexcept
			{
				if (pending.active || hasAccumulated) needsFullReadback = true;
				pending = {};
				ClearAccumulated();
				planner.ForgetLastCommit();
			}

			void Fail(const char* stage, RECT dirty, bool presentFull, DWORD error = ERROR_SUCCESS,
				HRESULT hresult = S_OK, const UlwBatchStats& batch = {}, bool currentCommit = true)
			{
				if (performanceSession && currentCommit)
					performanceSession->PresentApiResult(hresult == S_OK ? E_FAIL : hresult, false);
				if (presentFailureLogged) return;
				DiagnosticOutput::Line(DiagnosticOutput::OutError) << "[Draw3Diag][ulw] stage=" << stage
					<< " result=failed hresult=0x" << std::hex
					<< static_cast<unsigned long>(hresult) << std::dec << std::endl;
				LogPresentEvent("failure", dirty, presentFull, error, hresult, batch);
				presentFailureLogged = true;
			}

			void LogPresentEvent(const char* eventName, RECT dirty, bool presentFull,
				DWORD error = ERROR_SUCCESS, HRESULT hresult = S_OK, const UlwBatchStats& batch = {})
			{
				if (!eventName) return;
				RECT windowRect = {};
				const BOOL rectOk = window && GetWindowRect(window, &windowRect);
				const BOOL valid = window && IsWindow(window);
				const BOOL visible = valid && IsWindowVisible(window);
				// 失败/恢复事件带错误码时记 Warn，首次成功等常规事件为 Debug。
				DiagnosticOutput::Line(error != ERROR_SUCCESS || FAILED(hresult)
					? DiagnosticOutput::OutWarn : DiagnosticOutput::Target{}) << "[Draw3Diag][ulw] event=" << eventName
					<< " role=" << diagnosticRole
					<< " hwnd=0x" << std::hex << reinterpret_cast<UINT_PTR>(window)
					<< " valid=" << std::dec << (valid ? 1 : 0)
					<< " visible=" << (visible ? 1 : 0)
					<< " style=0x" << std::hex
					<< static_cast<unsigned long>(valid ? GetWindowLongPtrW(window, GWL_STYLE) : 0)
					<< " exStyle=0x" << static_cast<unsigned long>(valid ? GetWindowLongPtrW(window, GWL_EXSTYLE) : 0)
					<< std::dec << " windowRectOk=" << (rectOk ? 1 : 0)
					<< " window=(" << windowRect.left << "," << windowRect.top << ","
					<< windowRect.right << "," << windowRect.bottom << ")"
					<< " dib=" << dibWidth << "x" << dibHeight
					<< " staging=" << stagingWidth << "x" << stagingHeight
					<< " texture=" << finalTextureWidth << "x" << finalTextureHeight
					<< " dirty=(" << dirty.left << "," << dirty.top << ","
					<< dirty.right << "," << dirty.bottom << ")"
					<< " full=" << (presentFull ? 1 : 0)
					<< " dirtyParameter=" << (presentFull || forceFullUlwUpdate ? "null" : "rect")
					<< " fullUpdateOverride=" << (forceFullUlwUpdate ? 1 : 0)
					<< " dst=(" << lastDestination.x << "," << lastDestination.y << ")"
					<< " dstSize=" << lastDestinationSize.cx << "x" << lastDestinationSize.cy
					<< " src=(" << lastSource.x << "," << lastSource.y << ")"
					<< " blend=" << static_cast<unsigned>(lastBlend.BlendOp) << ","
					<< static_cast<unsigned>(lastBlend.BlendFlags) << ","
					<< static_cast<unsigned>(lastBlend.SourceConstantAlpha) << ","
					<< static_cast<unsigned>(lastBlend.AlphaFormat)
					<< " hdcSrc=0x" << std::hex << reinterpret_cast<UINT_PTR>(memoryDC)
					<< " flags=0x" << std::hex << lastUpdateFlags << std::dec
					<< " ulwCalls=" << batch.calls << " committedArea=" << batch.committedArea
					<< " copiedArea=" << batch.copiedArea
					<< " hresult=0x" << std::hex << static_cast<unsigned long>(hresult)
					<< std::dec << " error=" << error << std::endl;
			}

			void LogPixelDiagnostic(const UlwPixelDiagnostic& pixels, ULONGLONG tick,
				RECT dirty, bool presentFull, BOOL updated, DWORD error,
				double copyMapMs, double mapWaitMs, const char* point, ULONGLONG rowsMs, ULONGLONG ulwMs,
				const UlwBatchStats& batch)
			{
				// 仅 Draw3 调试开关开启时采样：写入日志 Draw3 通道。
				DiagnosticOutput::Line line(DiagnosticOutput::Target{ DiagnosticOutput::Stream::Output, Inkeys::Log::Channel::Draw3 });
				line << "[Draw3Diag][ulw-pixels] role=" << diagnosticRole
					<< " hwnd=0x" << std::hex << reinterpret_cast<UINT_PTR>(window) << std::dec
					<< " tick=" << tick << " dirty=(" << dirty.left << "," << dirty.top << ","
					<< dirty.right << "," << dirty.bottom << ") full=" << (presentFull ? 1 : 0)
					<< " dirtyParameter=" << (presentFull || forceFullUlwUpdate ? "null" : "rect")
					<< " fullUpdateOverride=" << (forceFullUlwUpdate ? 1 : 0)
					<< " copy_map_ms=" << copyMapMs << " map_wait_ms=" << mapWaitMs << " point=" << point
					<< " rows_ms=" << rowsMs << " ulw_ms=" << ulwMs
					<< " ulwCalls=" << batch.calls << " committedArea=" << batch.committedArea
					<< " copiedArea=" << batch.copiedArea
					<< " api=" << (updated ? "success" : "failed") << " error=" << error
					<< " underlay=" << (applyPrimaryHitUnderlay ? 1 : 0) << " pixels=" << pixels.pixelCount;
				const auto writeStatistics = [&](const char* name, const UlwPixelStatistics& stats)
				{
					line << " " << name << "AlphaNonzero=" << stats.alphaNonzero
						<< " " << name << "RgbNonzero=" << stats.rgbNonzero
						<< " " << name << "MaxBgra=(" << static_cast<unsigned>(stats.maxBgra[0]) << ","
						<< static_cast<unsigned>(stats.maxBgra[1]) << ","
						<< static_cast<unsigned>(stats.maxBgra[2]) << ","
						<< static_cast<unsigned>(stats.maxBgra[3]) << ")"
						<< " " << name << "AlphaBounds=(" << stats.alphaBounds.left << ","
						<< stats.alphaBounds.top << "," << stats.alphaBounds.right << ","
						<< stats.alphaBounds.bottom << ") " << name << "Premul="
						<< (stats.premultipliedAlphaValid ? 1 : 0);
				};
				writeStatistics("source", pixels.source);
				writeStatistics("finalDib", pixels.finalDib);
				line << " samplePos=(" << pixels.samplePosition.x << "," << pixels.samplePosition.y << ")";
				const auto writeSample = [&](const char* name, const BYTE* bgra)
				{
					line << " " << name << "=(" << static_cast<unsigned>(bgra[0]) << ","
						<< static_cast<unsigned>(bgra[1]) << "," << static_cast<unsigned>(bgra[2]) << ","
						<< static_cast<unsigned>(bgra[3]) << ")";
				};
				writeSample("sampleSourceBgra", pixels.sampleSourceBgra);
				writeSample("sampleFinalBgra", pixels.sampleFinalBgra);
				line << std::endl; // 只输出提交证据，不等同于桌面实际可见。
			}

			void ReleaseDib()
			{
				if (memoryDC && oldBitmap) SelectObject(memoryDC, oldBitmap);
				oldBitmap = nullptr;
				if (dibBitmap) DeleteObject(dibBitmap);
				dibBitmap = nullptr;
				if (memoryDC) DeleteDC(memoryDC);
				memoryDC = nullptr;
				dibBits = nullptr;
				dibWidth = 0;
				dibHeight = 0;
			}

			std::uint64_t ReadbackPayloadBytes() const noexcept
			{
				// 第二槽克隆第一槽的纹理描述；呈现热路径只读分配时记录的载荷。
				return stagingBytes * (unsigned(bool(stagingTexture)) + unsigned(bool(stagingTextureAlt))) +
					(dibBits ? static_cast<std::uint64_t>(dibWidth) * dibHeight * 4 : 0);
			}

			void ResetStaging(Microsoft::WRL::ComPtr<ID3D11Texture2D>& texture) noexcept
			{
				if (performanceSession) performanceSession->RetireResource(texture.Get());
				texture.Reset();
			}

			HRESULT CreateStaging(const D3D11_TEXTURE2D_DESC& description, Microsoft::WRL::ComPtr<ID3D11Texture2D>& texture)
			{
				constexpr PerformanceGraphicsSite site("ulw_create_staging");
				const HRESULT result = PerformanceGraphicsCall(performanceSession, PerformanceGraphicsOperation::Other,
					PerformanceGraphicsRole::StagingReadback, site, [] {
						PerformanceGraphicsArguments arguments{};
						arguments.pass = PerformanceGraphicsPass::Initialization;
						return arguments;
					}, [&] { return device->CreateTexture2D(&description, nullptr, texture.ReleaseAndGetAddressOf()); });
				if (performanceSession) performanceSession->RegisterResource(texture.Get(), PerformanceGraphicsRole::StagingReadback, site, result);
				return result;
			}

			void ReleaseReadbackResources() noexcept
			{
				DiscardPipeline();
				ReleaseDib();
				ResetStaging(stagingTexture);
				ResetStaging(stagingTextureAlt);
				stagingWidth = stagingHeight = 0;
				// HWND 的已提交画面和真实观察仍有效；下一次读回必须完整填充新 DIB。
				needsFullReadback = true;
			}

			void Reset()
			{
				ReleaseReadbackResources();
				device.Reset();
				context.Reset();
				stagingWidth = 0;
				stagingHeight = 0;
				window = nullptr;
				committedFullFrameClean = false;
				lastObservation = {};
				lastCommittedRectCount = 0;
				presentSuccessLogged = false;
				presentFailureLogged = false;
				pixelDiagnosticLogged = false;
				forceFullUlwUpdate = false;
				lastPixelDiagnosticTick = 0;
				asyncFused = false;
				pacing.Reset();
				planner.Reset();
				pipelineSummary = {};
			}

			bool CreateStagingTexture(UINT width, UINT height)
			{
				if (!device || width == 0 || height == 0) return false;
				if (stagingTexture && stagingWidth == width && stagingHeight == height) return true;
				ResetStaging(stagingTexture);
				D3D11_TEXTURE2D_DESC description = {};
				description.Width = width;
				description.Height = height;
				description.MipLevels = 1;
				description.ArraySize = 1;
				description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
				description.SampleDesc.Count = 1;
				description.Usage = D3D11_USAGE_STAGING; // ULW 需要 CPU 读回像素。
				description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
				const HRESULT createResult = CreateStaging(description, stagingTexture);
				if (FAILED(createResult))
				{
					DiagnosticOutput::Line(DiagnosticOutput::OutError) << "[Draw3Diag][ulw-init] role=" << diagnosticRole
						<< " hwnd=0x" << std::hex << reinterpret_cast<UINT_PTR>(window)
						<< std::dec << " stage=CreateTexture2D size=" << width << "x" << height
						<< " hresult=0x" << std::hex
						<< static_cast<unsigned long>(createResult) << std::dec << std::endl;
					return false;
				}
				stagingWidth = width;
				stagingHeight = height;
				stagingBytes = TexturePayloadBytes(stagingTexture.Get());
				return true;
			}

			// 按最终纹理尺寸准备 Staging；尺寸变化时旧槽内容作废。dualSlot 时补建第二个槽，失败则熔断为同步读回。
			bool EnsureStagingSlots(UINT width, UINT height, bool dualSlot)
			{
				if (!stagingTexture || stagingWidth != width || stagingHeight != height)
				{
					DiscardPipeline();
					ResetStaging(stagingTextureAlt);
					needsFullReadback = true;
					committedFullFrameClean = false;
				}
				if (!CreateStagingTexture(width, height)) return false;
				if (!dualSlot || stagingTextureAlt) return true;
				D3D11_TEXTURE2D_DESC description = {};
				stagingTexture->GetDesc(&description);
				const HRESULT createResult = CreateStaging(description, stagingTextureAlt);
				if (FAILED(createResult))
				{
					ResetStaging(stagingTextureAlt);
					if (!asyncFused)
						DiagnosticOutput::Line(DiagnosticOutput::OutWarn) << "[Draw3Diag][ulw-pipeline] role=" << diagnosticRole
							<< " second staging slot unavailable size=" << width << "x" << height << " hresult=0x" << std::hex
							<< static_cast<unsigned long>(createResult) << std::dec << "; fall back to synchronous readback." << std::endl;
					asyncFused = true;
				}
				return true;
			}

			bool EnsureWindowDib()
			{
				RECT clientRect = {};
				if (!window || !GetClientRect(window, &clientRect)) return false;
				const int width = clientRect.right - clientRect.left;
				const int height = clientRect.bottom - clientRect.top;
				if (width <= 0 || height <= 0) return false;
				if (memoryDC && dibBitmap && dibBits && dibWidth == width && dibHeight == height) return true;

				DiscardPipeline(); // 待完成提交写的是旧 DIB，重建后整帧读回。
				ReleaseDib();
				needsFullReadback = true;
				committedFullFrameClean = false;
				memoryDC = CreateCompatibleDC(nullptr);
				if (!memoryDC) return false;
				BITMAPINFO bitmapInfo = {};
				bitmapInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
				bitmapInfo.bmiHeader.biWidth = width;
				bitmapInfo.bmiHeader.biHeight = -height; // 负高度表示 top-down DIB，坐标方向与 D3D 一致。
				bitmapInfo.bmiHeader.biPlanes = 1;
				bitmapInfo.bmiHeader.biBitCount = 32;
				bitmapInfo.bmiHeader.biCompression = BI_RGB;
				dibBitmap = CreateDIBSection(memoryDC, &bitmapInfo, DIB_RGB_COLORS, &dibBits, nullptr, 0);
				if (!dibBitmap || !dibBits)
				{
					ReleaseDib();
					return false;
				}
				oldBitmap = SelectObject(memoryDC, dibBitmap);
				if (!oldBitmap || oldBitmap == HGDI_ERROR)
				{
					ReleaseDib();
					return false;
				}
				dibWidth = width;
				dibHeight = height;
				// 仅 Primary 需要命中底层；Selection 初始仍全透明并保持穿透。
				std::fill_n(static_cast<DWORD*>(dibBits), static_cast<size_t>(width) * height,
					applyPrimaryHitUnderlay ? 0x01000000u : 0u);
				return true;
			}

			bool Initialize(HWND inputWindow, ID3D11Device* inputDevice, ID3D11DeviceContext* inputContext, UINT width, UINT height,
				bool prepareReadback = true)
			{
				Reset();
				window = inputWindow;
				device = inputDevice;
				context = inputContext;
				// 显式诊断对照只控制 USER32 的 dirty 参数；不扩大 GPU copy 或改变帧调度。
				wchar_t fullUpdateValue[2] = {};
				forceFullUlwUpdate = GetEnvironmentVariableW(L"INKEYS_DRAW3_ULW_FULL_UPDATE",
					fullUpdateValue, ARRAYSIZE(fullUpdateValue)) == 1 && fullUpdateValue[0] == L'1';
				if (forceFullUlwUpdate)
					DiagnosticOutput::Line() << "[Draw3Diag][ulw-control] role=" << diagnosticRole
						<< " INKEYS_DRAW3_ULW_FULL_UPDATE=1 dirtyParameter=null" << std::endl;
				return window && IsWindow(window) && device && context && width != 0 && height != 0 &&
					(!prepareReadback || Resize(width, height));
			}

			bool Resize(UINT width, UINT height)
			{
				// Resize 时丢弃待完成提交与累计脏区（不 Map），下一帧整帧读回。
				DiscardPipeline();
				if (stagingWidth != width || stagingHeight != height) ResetStaging(stagingTextureAlt);
				return CreateStagingTexture(width, height) && EnsureWindowDib();
			}

			enum class FramePrepare : std::uint8_t { Failed, Ready };

			// 校验资源、按需重建 Staging/DIB 并裁剪脏区。Resize 可与本帧交错：范围同时受最终纹理、Staging 和 DIB 限制。
			FramePrepare PrepareFrame(ID3D11Texture2D* finalTexture, DirtyRegion& region, bool& presentFull, bool dualSlot, RECT& copyBounds)
			{
				if (!context || !device || !finalTexture)
				{
					Fail("resource", region.Bounds(), presentFull);
					return FramePrepare::Failed;
				}
				D3D11_TEXTURE2D_DESC finalDescription = {};
				finalTexture->GetDesc(&finalDescription);
				if (!EnsureStagingSlots(finalDescription.Width, finalDescription.Height, dualSlot))
				{
					Fail("staging", region.Bounds(), presentFull);
					return FramePrepare::Failed;
				}
				if (!EnsureWindowDib())
				{
					const DWORD error = GetLastError();
					Fail("window-dib", region.Bounds(), presentFull, error,
						error != ERROR_SUCCESS ? HRESULT_FROM_WIN32(error) : E_FAIL);
					return FramePrepare::Failed;
				}
				// 回收/尺寸重建后不能局部填充一张新 DIB，也不能沿用旧空白证明。
				if (needsFullReadback) presentFull = true;
				finalTextureWidth = finalDescription.Width;
				finalTextureHeight = finalDescription.Height;
				const LONG copyWidth = (std::min)({ static_cast<LONG>(stagingWidth), static_cast<LONG>(dibWidth),
					static_cast<LONG>(finalDescription.Width) });
				const LONG copyHeight = (std::min)({ static_cast<LONG>(stagingHeight), static_cast<LONG>(dibHeight),
					static_cast<LONG>(finalDescription.Height) });
				if (copyWidth <= 0 || copyHeight <= 0)
				{
					Fail("empty-size", region.Bounds(), presentFull);
					return FramePrepare::Failed;
				}
				copyBounds = RECT{ 0, 0, copyWidth, copyHeight };
				if (presentFull)
				{
					region.Clear();
					region.Add(copyBounds);
				}
				else
				{
					region.ClipTo(copyWidth, copyHeight);
					region.Normalize(kReadbackDirtyCost);
				}
				return FramePrepare::Ready;
			}

			void LogEmptySuccess(RECT dirty, bool presentFull)
			{
				if (!presentSuccessLogged)
				{
					LogPresentEvent("success-empty", dirty, presentFull);
					presentSuccessLogged = true;
				}
				presentFailureLogged = false;
			}

			void IssueCopy(ID3D11Texture2D* finalTexture, const Commit& commit) noexcept
			{
				if (composedPlaceholderPct >= 0.0) slotPlaceholderPct[commit.slot] = composedPlaceholderPct;
				ID3D11Texture2D* staging = SlotTexture(commit.slot);
				PerformanceScope copyScope(performanceSession, PerformanceStage::UlwCopySubmit);
				if (performanceSession) performanceSession->GpuMarker(4);
				for (const RECT& dirty : commit.region.Rects())
				{
					const D3D11_BOX sourceRegion = {
						static_cast<UINT>(dirty.left), static_cast<UINT>(dirty.top), 0,
						static_cast<UINT>(dirty.right), static_cast<UINT>(dirty.bottom), 1
					};
					PerformanceGraphicsVoid(performanceSession, PerformanceGraphicsOperation::Copy,
						PerformanceGraphicsRole::StagingReadback, "ulw_copy_dirty_to_staging", [&] {
							PerformanceGraphicsArguments arguments{};
							arguments.resource = staging;
							arguments.relatedResource = finalTexture;
							arguments.bytes = static_cast<std::uint64_t>(dirty.right - dirty.left) * (dirty.bottom - dirty.top) * 4;
							arguments.argument0 = dirty.right - dirty.left;
							arguments.argument1 = dirty.bottom - dirty.top;
							arguments.pass = PerformanceGraphicsPass::Present;
							return arguments;
						}, [&] { context->CopySubresourceRegion(staging, 0, static_cast<UINT>(dirty.left),
							static_cast<UINT>(dirty.top), 0, finalTexture, 0, &sourceRegion); });
				}
				copyScope.Finish();
				if (performanceSession) performanceSession->GpuMarker(5);
			}

			static const char* CompletionPointName(CompletionPoint point) noexcept
			{
				switch (point)
				{
				case CompletionPoint::FrameStart: return "C1";
				case CompletionPoint::Backpressure: return "C2";
				case CompletionPoint::Present: return "present";
				case CompletionPoint::FrameEnd: return "frame-end";
				case CompletionPoint::BeforeIdle: return "C3";
				default: return "sync";
				}
			}

			// 读回 slot 中的脏区，逐行复制到 DIB 并调用 UpdateLayeredWindowIndirect。
			// wait=false 只探测一次（DO_NOT_WAIT）：GPU 未完成时返回 notReady，什么也不做；不轮询、不自旋。
			Completion CompleteCommit(const Commit& commit, bool wait, CompletionPoint point, ID3D11Texture2D* currentTexture)
			{
				Completion completion;
				const RECT dirty = commit.region.Bounds();
				const bool presentFull = commit.presentFull;
				ID3D11Texture2D* staging = SlotTexture(commit.slot);
				if (!staging)
				{
					completion.ok = false;
					Fail("staging-slot", dirty, presentFull, ERROR_SUCCESS, S_OK, {}, currentTexture != nullptr);
					return completion;
				}
				const bool diagnosticsEnabled = StartupEnvironmentDiagnosticsEnabled();
				D3D11_MAPPED_SUBRESOURCE mapped = {};
				const auto mapStaging = [&](UINT flags) {
					PerformanceScope mapScope(performanceSession, PerformanceStage::UlwMap);
					return PerformanceGraphicsCall(performanceSession, PerformanceGraphicsOperation::Map,
						PerformanceGraphicsRole::StagingReadback, "ulw_map_read", [&] {
							PerformanceGraphicsArguments arguments{};
							arguments.resource = staging;
							arguments.mapType = D3D11_MAP_READ;
							arguments.flags = flags;
							arguments.pass = PerformanceGraphicsPass::Present;
							return arguments;
						}, [&] { return context->Map(staging, 0, D3D11_MAP_READ, flags, &mapped); });
				};
				const double mapStartedMs = QpcMilliseconds();
				HRESULT mapResult = mapStaging(wait ? 0 : D3D11_MAP_FLAG_DO_NOT_WAIT);
				if (!wait && mapResult == DXGI_ERROR_WAS_STILL_DRAWING)
				{
					completion.notReady = true;
					return completion;
				}
				if (!wait && FAILED(mapResult) && SUCCEEDED(device->GetDeviceRemovedReason()))
				{
					// 探测出现“仍在绘制”以外的错误但设备未移除：本会话改走同步读回，这一次改用阻塞 Map 完成。
					if (!asyncFused)
						DiagnosticOutput::Line(DiagnosticOutput::OutWarn) << "[Draw3Diag][ulw-pipeline] role=" << diagnosticRole
							<< " Map(DO_NOT_WAIT) failed hresult=0x" << std::hex << static_cast<unsigned long>(mapResult)
							<< std::dec << "; fall back to synchronous readback for this session." << std::endl;
					asyncFused = true;
					mapResult = mapStaging(0);
				}
				const double mappedMs = QpcMilliseconds();
				completion.mapWaitMs = mappedMs - mapStartedMs;
				if (FAILED(mapResult))
				{
					completion.ok = false;
					Fail("map", dirty, presentFull, ERROR_SUCCESS, mapResult, {}, currentTexture != nullptr);
					return completion;
				}
				const ULONGLONG diagnosticTick = diagnosticsEnabled ? GetTickCount64() : 0;
				const bool inspectPixels = diagnosticsEnabled &&
					(!pixelDiagnosticLogged || diagnosticTick - lastPixelDiagnosticTick >= 1000);
				std::optional<UlwPixelDiagnostic> pixels;
				if (inspectPixels) pixels.emplace();
				const auto copyRows = [&]<bool InspectPixels>()
				{
					UlwDirtyCopyResult result;
					result.fullFrameAllZeroAlpha = presentFull;
					// 只能从本槽已拷出的区域读回；提交用的外接矩形可能含有旧的 staging 像素。
					for (const RECT& rect : commit.region.Rects())
					{
						const UlwDirtyCopyResult copied = CopyAndInspectUlwDirtyRows<InspectPixels>(
							static_cast<const BYTE*>(mapped.pData), mapped.RowPitch,
							static_cast<BYTE*>(dibBits), dibWidth, dibHeight, rect, presentFull,
							applyPrimaryHitUnderlay, [] {}, InspectPixels ? &*pixels : nullptr);
						result.allZeroAlpha = result.allZeroAlpha && copied.allZeroAlpha;
						result.premultipliedAlphaValid = result.premultipliedAlphaValid && copied.premultipliedAlphaValid;
						result.fullFrameAllZeroAlpha = result.fullFrameAllZeroAlpha && copied.fullFrameAllZeroAlpha;
					}
					return result;
				};
				// 非采样帧使用单遍 SIMD 实例，不执行任何诊断像素统计；采样帧走标量诊断实例。
				PerformanceScope rowsScope(performanceSession, PerformanceStage::UlwRows);
				const auto rowArguments = [&] {
					PerformanceGraphicsArguments arguments{};
					arguments.resource = staging;
					arguments.bytes = static_cast<std::uint64_t>(commit.region.Area()) * 4;
					arguments.argument0 = mapped.RowPitch;
					arguments.pass = PerformanceGraphicsPass::Present;
					return arguments;
				};
				UlwDirtyCopyResult copyResult;
				PerformanceGraphicsVoid(performanceSession, PerformanceGraphicsOperation::WriteCopy,
					PerformanceGraphicsRole::StagingReadback, "ulw_rows_copy_and_alpha_scan", rowArguments, [&] {
						copyResult = inspectPixels ? copyRows.operator()<true>() : copyRows.operator()<false>();
					});
				PerformanceGraphicsVoid(performanceSession, PerformanceGraphicsOperation::Unmap,
					PerformanceGraphicsRole::StagingReadback, "ulw_unmap_read", rowArguments, [&] { context->Unmap(staging, 0); });
				rowsScope.Finish();
				const double rowsFinishedMs = QpcMilliseconds();
				completion.rowsMs = rowsFinishedMs - mappedMs;
				const ULONGLONG rowsFinishedTick = inspectPixels ? GetTickCount64() : 0;
				if (inspectPixels)
				{
					pixelDiagnosticLogged = true;
					lastPixelDiagnosticTick = diagnosticTick;
				}
				// 一次 Present 内可能完成多次提交（背压 + 本帧）：预乘失败累计，其余取最近一次。
				lastObservation.usedDirtyRect = lastObservation.usedDirtyRect || (!presentFull && !forceFullUlwUpdate);
				lastObservation.premultipliedAlphaValid = lastObservation.premultipliedAlphaValid && copyResult.premultipliedAlphaValid;
				lastObservation.updatedRegionAllZeroAlpha = copyResult.allZeroAlpha;
				lastObservation.fullFrameAllZeroAlpha = copyResult.fullFrameAllZeroAlpha;

				UlwBatchStats batch;
				batch.copiedArea = static_cast<std::uint64_t>(commit.region.Area());
				pipelineSummary.copiedArea += batch.copiedArea;

				RECT windowRect = {};
				if (!GetWindowRect(window, &windowRect))
				{
					const DWORD error = GetLastError();
					completion.ok = false;
					Fail("window-rect", dirty, presentFull, error,
						error != ERROR_SUCCESS ? HRESULT_FROM_WIN32(error) : E_FAIL, batch, currentTexture != nullptr);
					return completion;
				}
				POINT destinationPoint = { windowRect.left, windowRect.top };
				SIZE destinationSize = { dibWidth, dibHeight };
				POINT sourcePoint = { 0, 0 };
				BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
				lastDestination = destinationPoint;
				lastDestinationSize = destinationSize;
				lastSource = sourcePoint;
				lastBlend = blend;
				lastUpdateFlags = ULW_ALPHA;
				UPDATELAYEREDWINDOWINFO update = {};
				update.cbSize = sizeof(update);
				update.pptDst = &destinationPoint;
				update.psize = &destinationSize;
				update.hdcSrc = memoryDC;
				update.pptSrc = &sourcePoint;
				update.pblend = &blend;
				update.dwFlags = ULW_ALPHA;
				const bool fullUpdate = presentFull || forceFullUlwUpdate;
				const RECT fullDib{ 0, 0, dibWidth, dibHeight };
				std::span<const RECT> commitRects(fullUpdate ? &fullDib : &dirty, 1);
				DirtyRegion commitRegion;
				if (!fullUpdate && commit.multiStepCommit && commit.region.Rects().size() > 1)
				{
					// USER32 只读取持久 DIB，可以为了减少调用而扩大提交区。
					commitRegion = commit.region;
					commitRegion.Normalize(kUlwCommitDirtyCost);
					commitRects = commitRegion.Rects();
				}

				if (testCommitRects) testCommitRects->Clear();
				BOOL updated = FALSE;
				DWORD error = ERROR_SUCCESS;
				const ULONGLONG ulwStartedTick = inspectPixels ? GetTickCount64() : 0;
				PerformanceScope updateScope(performanceSession, PerformanceStage::UlwUpdate);
				for (const RECT& rect : commitRects)
				{
					update.prcDirty = fullUpdate ? nullptr : &rect;
					if (testCommitRects) testCommitRects->Add(rect);
					++batch.calls;
					const double beginMs = manualPresentMs ? QpcMilliseconds() : 0.0;
					const HRESULT updateResult = PerformanceGraphicsCall(performanceSession, PerformanceGraphicsOperation::Present,
						PerformanceGraphicsRole::BackBuffer, "ulw_update_layered_window_indirect", [&] {
							PerformanceGraphicsArguments arguments{};
							arguments.resource = currentTexture;
							arguments.pass = PerformanceGraphicsPass::Present;
							return arguments;
						}, [&] {
							updated = UpdateLayeredWindowIndirect(window, &update);
							error = updated ? ERROR_SUCCESS : GetLastError(); // 在诊断取时前锁存本次 API 错误。
							return updated ? S_OK : error ? HRESULT_FROM_WIN32(error) : E_FAIL;
						});
					if (updated && manualPresentMs) *manualPresentMs += QpcMilliseconds() - beginMs;
					// 背压和延后完成也保留叶调用，但旧槽的成功不能证明本帧内容已提交。
					if (performanceSession && currentTexture) performanceSession->PresentApiResult(updateResult);
					if (!updated) break;
					batch.committedArea += static_cast<std::uint64_t>(rect.right - rect.left) *
						static_cast<std::uint64_t>(rect.bottom - rect.top);
				}
				updateScope.Finish();
				const double ulwFinishedMs = QpcMilliseconds();
				pipelineSummary.ulwCalls += batch.calls;
				pipelineSummary.committedArea += batch.committedArea;
				completion.ulwMs = ulwFinishedMs - rowsFinishedMs;
				if (inspectPixels) LogPixelDiagnostic(*pixels, diagnosticTick, dirty, presentFull, updated, error,
					mappedMs - commit.issuedMs, completion.mapWaitMs, CompletionPointName(point),
					rowsFinishedTick - diagnosticTick, GetTickCount64() - ulwStartedTick, batch);
				if (!updated)
				{
					completion.ok = false;
					Fail("UpdateLayeredWindowIndirect", dirty, presentFull, error,
						error != ERROR_SUCCESS ? HRESULT_FROM_WIN32(error) : E_FAIL, batch, currentTexture != nullptr);
					return completion;
				}
				if (composedPlaceholderPct >= 0.0) committedPlaceholderPct = slotPlaceholderPct[commit.slot];
				++completedUpdates;
				lastCommittedRectCount = batch.calls;
				lastUpdateMs = ulwFinishedMs;
				if (!presentSuccessLogged || presentFailureLogged)
				{
					LogPresentEvent(presentFailureLogged ? "recovery" : "success", dirty, presentFull, ERROR_SUCCESS, S_OK, batch);
					presentSuccessLogged = true;
				}
				needsFullReadback = false;
				if (presentFull) committedFullFrameClean = copyResult.fullFrameAllZeroAlpha;
				else if (!copyResult.allZeroAlpha) committedFullFrameClean = false;
				presentFailureLogged = false;
				return completion;
			}

			bool Present(ID3D11Texture2D* finalTexture, RECT dirty, bool presentFull)
			{
				DirtyRegion region;
				region.Add(dirty);
				return PresentSync(finalTexture, region, presentFull);
			}

			// 同步读回（辅助输出、异步关闭或熔断）：单 Staging，拷贝后阻塞 Map，每帧提交。
			bool PresentSync(ID3D11Texture2D* finalTexture, DirtyRegion region, bool presentFull, bool atomicLayers = false)
			{
				lastObservation = {};
				lastObservation.ulw = true;
				lastObservation.usedDirtyRect = !presentFull && !forceFullUlwUpdate;
				RECT copyBounds = {};
				const RECT required = region.Bounds();
				if (PrepareFrame(finalTexture, region, presentFull, false, copyBounds) == FramePrepare::Failed) return false;
				// Resize 夹在画层与提交之间时，不能只显示/发布同一块的一部分。
				if (atomicLayers && (required.right > copyBounds.right || required.bottom > copyBounds.bottom)) return false;
				lastObservation.usedDirtyRect = !presentFull && !forceFullUlwUpdate;
				if (region.Empty())
				{
					LogEmptySuccess(region.Bounds(), presentFull);
					return true;
				}
				const Commit issued{ true, 0, region, presentFull,
					!atomicLayers && multiStepCommitEnabled.load(std::memory_order_relaxed), QpcMilliseconds() };
				IssueCopy(finalTexture, issued);
				return CompleteCommit(issued, true, CompletionPoint::Sync, finalTexture).ok;
			}

			// 完成待完成提交；wait=false 只探测一次。完成（成功或失败）后清除 pending，失败时下一次整帧读回。
			// measureCommit：只有入队后当场完成的普通提交才计入提交耗时估计。整帧提交（Resize、清屏、输出交接）
			// 远慢于平时，延后完成的提交又跨了一帧，计入会把估计撑大，之后十余次提交的对齐时机都会偏离截止。
			Completion CompletePending(bool wait, CompletionPoint point, bool measureCommit = false,
				ID3D11Texture2D* currentTexture = nullptr)
			{
				if (!pending.active) return {};
				const Completion completion = CompleteCommit(pending, wait, point, currentTexture);
				if (completion.notReady) return completion;
				const Commit done = pending;
				pending = {};
				if (!completion.ok)
				{
					needsFullReadback = true;
					return completion;
				}
				const double finishedMs = QpcMilliseconds();
				if (measureCommit && !done.presentFull) planner.OnCommitCompleted(finishedMs - done.issuedMs);
				PipelineSummary& summary = pipelineSummary;
				switch (point)
				{
				case CompletionPoint::FrameStart: ++summary.probeHit; break;
				case CompletionPoint::Backpressure: ++summary.backpressure; break;
				case CompletionPoint::BeforeIdle: ++summary.beforeIdle; break;
				case CompletionPoint::FrameEnd: ++summary.frameEnd; break;
				default: ++summary.immediate; break;
				}
				++summary.commits;
				summary.mapWaitSumMs += completion.mapWaitMs;
				summary.mapWaitMaxMs = (std::max)(summary.mapWaitMaxMs, completion.mapWaitMs);
				// commitLag：本次提交包含的最早一帧写入纹理到 ULW 返回，即“Present 回执”之后实际上屏还晚多久。
				const double lagMs = finishedMs - done.contentMs;
				summary.lagSumMs += lagMs;
				summary.lagMaxMs = (std::max)(summary.lagMaxMs, lagMs);
				summary.rowsSumMs += completion.rowsMs;
				summary.ulwSumMs += completion.ulwMs;
				if (done.deadlineMs > 0.0)
				{
					// lead = 截止 − 实际提交结束，正为提前；ULW 拿不到“是否赶上合成”的系统回执，只能看预测。
					const double leadMs = done.deadlineMs - finishedMs;
					summary.leadMinMs = summary.alignedCommits == 0 ? leadMs : (std::min)(summary.leadMinMs, leadMs);
					++summary.alignedCommits;
					summary.leadSumMs += leadMs;
					if (leadMs < 0.0) ++summary.lateCount;
				}
				return completion;
			}

			// 拷出一次提交：入队拷贝并 Flush（否则命令可能留在缓冲区，帧开头探测永远不就绪）；
			// 上一次提交仍待完成时先阻塞完成它（C2 背压：DIB 按顺序写入，CPU 最多领先一帧）；completeNow 时立即完成本次。
			IssueResult IssueCommit(ID3D11Texture2D* finalTexture, const DirtyRegion& region, bool presentFull, double contentMs,
				double deadlineMs, bool completeNow, CompletionPoint completePoint, double nowMs, double refreshMs, bool forced)
			{
				IssueResult result;
				const int slot = pending.active ? (pending.slot ^ 1) : 0;
				const Commit issued{ true, slot, region, presentFull,
					multiStepCommitEnabled.load(std::memory_order_relaxed), nowMs, contentMs, deadlineMs };
				IssueCopy(finalTexture, issued);
				context->Flush();
				ClearAccumulated();
				planner.OnCommitIssued(nowMs, deadlineMs, refreshMs, forced);
				if (pending.active)
				{
					const Completion previous = CompletePending(true, CompletionPoint::Backpressure);
					result.waitedMs += previous.mapWaitMs;
					if (!previous.ok)
					{
						needsFullReadback = true; // 本次拷贝随之作废，下一次整帧读回。
						result.ok = false;
						return result;
					}
				}
				pending = issued;
				if (!completeNow)
				{
					++pipelineSummary.deferred;
					return result;
				}
				const Completion current = CompletePending(true, completePoint, true,
					completePoint == CompletionPoint::Present ? finalTexture : nullptr);
				result.waitedMs += current.mapWaitMs;
				result.currentWaitMs = current.mapWaitMs;
				result.ok = current.ok;
				return result;
			}

			// 异步读回的 Present（主画布）：本帧照常画进纹理后，先判定是否拷出（节流/对齐），再拷贝入队、背压、按模式完成。
			// 返回成功 = 本帧已进入提交流程且此前完成的提交都成功（与 DComp Present1 同口径：已提交，不等于已上屏）。
			bool PresentAsync(ID3D11Texture2D* finalTexture, DirtyRegion region, bool presentFull,
				const UlwFrameTiming& timing, double& waitedMs)
			{
				lastObservation = {};
				lastObservation.ulw = true;
				RECT copyBounds = {};
				if (PrepareFrame(finalTexture, region, presentFull, true, copyBounds) == FramePrepare::Failed) return false;
				double contentMs = timing.nowMs;
				if (hasAccumulated && !presentFull)
				{
					DirtyRegion clippedAccumulated = accumulatedDirty;
					clippedAccumulated.ClipTo(copyBounds.right, copyBounds.bottom);
					region.Add(clippedAccumulated);
					region.Normalize(kReadbackDirtyCost);
					contentMs = accumulatedSinceMs;
				}
				if (asyncFused)
				{
					// 熔断（第二个槽建不出来等）：先完成残留提交，再把累计脏区并入本帧走同步路径。
					const Completion previous = CompletePending(true, CompletionPoint::Present);
					waitedMs += previous.mapWaitMs;
					if (!previous.ok) return false;
					ClearAccumulated();
					ResetStaging(stagingTextureAlt); // 同步路径只用一个槽，释放第二个槽的显存
					return PresentSync(finalTexture, region, presentFull);
				}
				if (presentFull) ClearAccumulated();
				if (region.Empty())
				{
					LogEmptySuccess(region.Bounds(), presentFull);
					return true;
				}
				UlwCommitDecision decision = planner.Decide(timing.nowMs, timing.frameIntervalMs, timing.refreshMs,
					timing.aligned, *timing.clock);
				if (!presentFull && !decision.commit)
				{
					// 本帧照常画进纹理，只把脏区并入累计区域，留给本周期最后赶得上的一帧（或进入空闲前）一起读回。
					if (!hasAccumulated) accumulatedSinceMs = timing.nowMs;
					accumulatedDirty = region;
					hasAccumulated = true;
					++pipelineSummary.skipped;
					return true;
				}
				if (timing.frameStartMs > 0.0) planner.OnFrameWorkMeasured(timing.nowMs - timing.frameStartMs);
				// 整帧（Resize、恢复、输出交接、清屏等）不延后：调用方依赖它立即上屏。
				const bool completeNow = presentFull || pacing.ShouldCompleteAtFrameEnd(false, timing.nowMs);
				const IssueResult issued = IssueCommit(finalTexture, region, presentFull, contentMs,
					decision.deadlineMs, completeNow, CompletionPoint::Present, timing.nowMs, timing.refreshMs, presentFull);
				waitedMs += issued.waitedMs;
				if (!issued.ok) return false;
				if (completeNow && !presentFull && timing.frameStartMs > 0.0)
					LogPacingTransition(pacing.OnFrameMeasured(QpcMilliseconds() - timing.frameStartMs,
						timing.frameIntervalMs, issued.currentWaitMs, timing.nowMs));
				return true;
			}

			// C1 帧开头：有待完成提交时探测一次（不等待）。累计脏区不在这里拷出：此时纹理还是上一帧的内容，
			// 拷出会占用本周期，挤掉本帧更新的内容（见 ServiceFrameEnd）。熔断后残留的累计脏区直接同步收尾。
			bool ServiceFrameStart(ID3D11Texture2D* finalTexture, const UlwFrameTiming& timing, double& waitedMs)
			{
				if (pending.active)
				{
					const Completion probe = CompletePending(asyncFused, CompletionPoint::FrameStart);
					waitedMs += probe.mapWaitMs;
					if (!probe.ok) return false;
				}
				if (!asyncFused || !hasAccumulated || !finalTexture) return true;
				const IssueResult issued = IssueCommit(finalTexture, accumulatedDirty, false, accumulatedSinceMs,
					0.0, true, CompletionPoint::FrameStart, timing.nowMs, timing.refreshMs, true);
				waitedMs += issued.waitedMs;
				return issued.ok;
			}

			// 固定帧截止等待前（帧尾）：累计脏区到点就拷出。此时纹理已含本帧最新内容；
			// 笔停在原地不再产生脏区时，也能在一个刷新周期内把最后内容提交上屏。
			bool ServiceFrameEnd(ID3D11Texture2D* finalTexture, const UlwFrameTiming& timing, double& waitedMs)
			{
				if (!hasAccumulated || !finalTexture) return true;
				const UlwCommitDecision decision = planner.Decide(timing.nowMs, timing.frameIntervalMs, timing.refreshMs,
					timing.aligned, *timing.clock);
				if (!decision.commit && !asyncFused) return true;
				const bool completeNow = asyncFused || pacing.ShouldCompleteAtFrameEnd(false, timing.nowMs);
				const IssueResult issued = IssueCommit(finalTexture, accumulatedDirty, false, accumulatedSinceMs,
					decision.deadlineMs, completeNow, CompletionPoint::FrameEnd, timing.nowMs, timing.refreshMs, !decision.commit);
				waitedMs += issued.waitedMs;
				if (!issued.ok) return false;
				// 与 Present 同口径反馈本帧耗时：只经帧尾提交时，即时模式的慢帧仍计数、流水模式的试验帧仍被评估。
				if (completeNow && !asyncFused && timing.frameStartMs > 0.0)
					LogPacingTransition(pacing.OnFrameMeasured(QpcMilliseconds() - timing.frameStartMs,
						timing.frameIntervalMs, issued.currentWaitMs, timing.nowMs));
				return true;
			}

			// C3 进入空闲等待前：阻塞完成待完成提交并拷出累计脏区，保证停笔后最后一帧上屏。
			// textureValid=false（本帧光栅失败，最终纹理可能已被部分覆写）时只完成已冻结在槽里的提交，
			// 累计脏区留给重建后的整帧（整帧会清空累计脏区）。
			bool CompleteBeforeIdle(ID3D11Texture2D* finalTexture, double nowMs, double& waitedMs, bool textureValid = true)
			{
				if (textureValid && hasAccumulated && finalTexture)
				{
					const IssueResult issued = IssueCommit(finalTexture, accumulatedDirty, false, accumulatedSinceMs,
						0.0, true, CompletionPoint::BeforeIdle, nowMs, 0.0, true);
					waitedMs += issued.waitedMs;
					return issued.ok;
				}
				if (textureValid) ClearAccumulated();
				const Completion completion = CompletePending(true, CompletionPoint::BeforeIdle);
				waitedMs += completion.mapWaitMs;
				return completion.ok;
			}

			void LogPacingTransition(UlwReadbackTransition transition)
			{
				if (transition == UlwReadbackTransition::None) return;
				DiagnosticOutput::Line() << "[Draw3Diag][ulw-pipeline] role=" << diagnosticRole << " mode="
					<< (transition == UlwReadbackTransition::EnteredPipelined ? "pipelined reason=gpu-bound" : "immediate reason=trial-fast")
					<< std::endl;
			}

			// 约每秒汇总一次（Debug 级别，默认不输出），不逐帧记录。
			void MaybeLogPipelineSummary(double nowMs, double periodMs, bool aligned)
			{
				PipelineSummary& summary = pipelineSummary;
				if (summary.startMs <= 0.0)
				{
					summary.startMs = nowMs;
					return;
				}
				if (nowMs - summary.startMs < 1000.0) return;
				const std::uint32_t commits = summary.commits;
				DiagnosticOutput::Line() << "[Draw3Diag][ulw-pipeline] mode="
					<< (pacing.Mode() == UlwReadbackMode::Pipelined ? "pipelined" : "immediate")
					<< " immediate=" << summary.immediate << " deferred=" << summary.deferred
					<< " probeHit=" << summary.probeHit << " backpressure=" << summary.backpressure
					<< " frameEnd=" << summary.frameEnd << " beforeIdle=" << summary.beforeIdle << " skipped=" << summary.skipped
					<< " mapWaitAvgMs=" << (commits ? summary.mapWaitSumMs / commits : 0.0)
					<< " mapWaitMaxMs=" << summary.mapWaitMaxMs
					<< " commitLagAvgMs=" << (commits ? summary.lagSumMs / commits : 0.0)
					<< " commitLagMaxMs=" << summary.lagMaxMs
					<< " rowsAvgMs=" << (commits ? summary.rowsSumMs / commits : 0.0)
					<< " ulwAvgMs=" << (commits ? summary.ulwSumMs / commits : 0.0)
					<< " ulwCalls=" << summary.ulwCalls << " committedArea=" << summary.committedArea
					<< " copiedArea=" << summary.copiedArea << std::endl;
				if (aligned || summary.alignedCommits)
					DiagnosticOutput::Line() << "[Draw3Diag][ulw-align] aligned=" << summary.alignedCommits
						<< " periodMs=" << periodMs << " marginMs=" << kCompositionDeadlineMarginMs
						<< " leadAvgMs=" << (summary.alignedCommits ? summary.leadSumMs / summary.alignedCommits : 0.0)
						<< " leadMinMs=" << summary.leadMinMs << " lateCount=" << summary.lateCount << std::endl;
				summary = {};
				summary.startMs = nowMs;
			}
		};

		DXGI_PRESENT_PARAMETERS MakeSwapChainPresentParameters(std::span<const RECT> dirty, bool full, DCompScrollRect* scroll) noexcept
		{
			DXGI_PRESENT_PARAMETERS parameters{};
			if (!full)
			{
				parameters.DirtyRectsCount = static_cast<UINT>(dirty.size());
				// DXGI 的输入字段为旧式非常量指针；运行时仅在 Present1 调用期间读取。
				parameters.pDirtyRects = const_cast<RECT*>(dirty.data());
				if (scroll)
				{
					parameters.pScrollRect = &scroll->destination;
					parameters.pScrollOffset = &scroll->offset;
				}
			}
			return parameters;
		}

		HRESULT CompletedSwapChainSubmit(HRESULT present, HRESULT completed) noexcept
		{
			return present == S_OK ? completed : present;
		}

		void RecordDCompScrollReceipt(DCompScrollReceipt& receipt, TransparentPresentMode mode,
			TransparentOutputTarget target, UINT submittedRegions, HRESULT present, HRESULT completed) noexcept
		{
			if (mode != TransparentPresentMode::DirectCompositionVisualTree ||
				target != TransparentOutputTarget::PrimaryDrawpad || submittedRegions == 0) return;
			// 原始 Present 与交接屏障都通过后，才允许把画布快照绑定到这次提交。
			receipt.Presented(CompletedSwapChainSubmit(present, completed));
		}

		bool RejectScrollParameters(DCompScrollRect& scroll, bool& disabled, HRESULT error, HRESULT deviceStatus) noexcept
		{
			if (disabled || deviceStatus != S_OK || (error != E_INVALIDARG && error != DXGI_ERROR_INVALID_CALL)) return false;
			disabled = true;
			scroll.retryFull = true;
			return true;
		}

		HRESULT PaintLayerTile(ID2D1DeviceContext* dc, std::uint64_t generation, POINT offset, RECT request,
			SIZE extent, LayerKind kind, size_t index, const LayerPainter& paint)
		{
			D2D1_MATRIX_3X2_F transform;
			dc->GetTransform(&transform);
			const auto units = dc->GetUnitMode();
			dc->SetUnitMode(D2D1_UNIT_MODE_PIXELS);
			dc->SetTransform(D2D1::Matrix3x2F::Translation(float(offset.x), float(offset.y)));
			// DComp 可能返回图集内偏移，普通纹理的偏移为零。只清本次请求的矩形（块局部），
			// 绘制回调同样被裁到请求区：局部更新时请求区外保留纹理旧内容。
			dc->PushAxisAlignedClip(D2D1::RectF(float(request.left), float(request.top), float(request.right), float(request.bottom)),
				D2D1_ANTIALIAS_MODE_ALIASED);
			dc->Clear(D2D1::ColorF(0, 0, 0, 0));
			dc->PushAxisAlignedClip(D2D1::RectF(0, 0, float(extent.cx), float(extent.cy)), D2D1_ANTIALIAS_MODE_ALIASED);
			HRESULT painted;
			try { painted = paint(kind, index, dc, generation); }
			catch (...) { painted = E_FAIL; }
			dc->PopAxisAlignedClip();
			dc->PopAxisAlignedClip();
			dc->SetTransform(transform);
			dc->SetUnitMode(units);
			return painted;
		}

		HRESULT ResolveTileCapacities(Layers::LayerTable& table, LONG maxExtent)
		{
			namespace ui = Inkeys::UI::UI3;
			static_assert(int(Layers::CapacityPolicy::Dynamic) == int(ui::SurfaceCapacityPolicy::Dynamic) &&
				int(Layers::CapacityPolicy::Viewport) == int(ui::SurfaceCapacityPolicy::Viewport));
			for (auto& slot : table.layers)
			{
				if (!slot) continue;
				for (auto& tile : slot->tiles)
				{
					const auto width = std::int64_t(tile.bounds.right) - tile.bounds.left;
					const auto height = std::int64_t(tile.bounds.bottom) - tile.bounds.top;
					constexpr auto limit = (std::numeric_limits<LONG>::max)();
					if (width <= 0 || height <= 0 || width > limit || height > limit) return E_INVALIDARG;
					// 层休眠与 UI3 策略同源：固定光标贴合，动态内容 1.25 倍扩、休眠或减半收，主栏按视口。
					// 预绘和提交可跨越回收时刻。只读宿主锁定的下限，设备上限只裁余量，真实内容仍走超限失败路径。
					const auto floor = [maxExtent](LONG value) { return maxExtent > 0 ? (std::min)(value, maxExtent) : value; };
					const SIZE required{(std::max)(LONG(width), floor(tile.capacityFloor.cx)),
						(std::max)(LONG(height), floor(tile.capacityFloor.cy))};
					const bool idle = slot->sleep.sleeping || tile.debug.finalFrame;
					tile.capacity = ui::ResolveSurfaceCapacity({tile.capacity, required, tile.capacityReserve,
						static_cast<ui::SurfaceCapacityPolicy>(tile.capacityPolicy), idle, tile.capacityAnimating, maxExtent});
				}
			}
			return S_OK;
		}

		// 纹理内容：已绘到的层块修订、绘制时的块坐标与画进纹理的调试框（块局部）。
		struct SurfaceContent
		{
			std::uint64_t revision = 0;
			RECT bounds{}, frame{};
			bool debug = false;
			// 这张纹理对应的红框范围（局部块实际重画的范围）：DComp 已画进纹理，手动合成在合成时按它画框。
			RECT mark{};
		};
		// 每块的光栅历史：每次光栅一条，记录相对上一次光栅的损伤。受理前的损伤并入后续光栅（carry）：
		// 翻页按受理确认损伤，取消或拒收后再报告的损伤不含这一段；主栏按光栅确认，多并一段只会多画。
		struct TileRasterHistory
		{
			struct Entry
			{
				std::uint64_t revision = 0;
				RECT damage{}, bounds{};
				bool full = true, debug = false;
			};
			static constexpr std::uint64_t depth = 8;
			std::uint64_t revision = 0;
			std::array<Entry, depth> entries{};
			RECT carry{};
			bool carryFull = false;
		};
		using RasterHistories = std::array<std::vector<TileRasterHistory>, Layers::order.size()>;
		struct RasterPlan
		{
			std::uint64_t revision = 0;
			bool full = true;
			RECT request{}, frame{}, mark{};
		};
		// 仅实机采样时记录实际绘制请求。预绘可能被拒收或轮换同尺寸备用纹理，不能据此统计已提交的扩容。
		bool TraceBarRaster(LayerKind kind, size_t index, const LayerTile& tile) noexcept
		{
			if (kind != LayerKind::Controls || index || tile.capacityPolicy != Layers::CapacityPolicy::Viewport) return false;
			static const bool enabled = [] {
				wchar_t flag[2]{};
				return GetEnvironmentVariableW(L"INKEYS_WHITEBOARD_PACING", flag, 2) == 1 && flag[0] == L'1';
			}();
			return enabled;
		}

		struct DCompRasterTrace
		{
			std::uint64_t device = 0, surface = 0, prior = 0, spare = 0, bytes = 0;
			const char* use = nullptr;
			bool retry = false;
			double createMs = 0.0;
		};

		void ReportBarRaster(const LayerTile& tile, const RasterPlan& plan, const SurfaceContent* source,
			const char* path, bool created, RECT request, double start, HRESULT hr, const DCompRasterTrace& trace = {}) noexcept
		{
			const auto& b = tile.bounds;
			const char* reason = !plan.full ? "partial" : created ? "new" : trace.retry ? "retry" :
				!source ? (trace.device ? trace.use : "inPlace") :
				!source->revision ? "invalid" : !EqualRect(&source->bounds, &b) ? "bounds" :
				!tile.partial ? "fullDamage" : source->debug != tile.debug.showCapacity ? "debug" : "history";
			const double elapsed = QpcMilliseconds() - start;
			DiagnosticOutput::Line line(DiagnosticOutput::OutInfo);
			line << "[WhiteboardBarRaster] path=" << path << " raster=" << plan.revision << " hit=" << tile.mainBarHitVersion
				<< " created=" << created << " reason=" << reason << " full=" << plan.full
				<< " bounds=" << b.left << ',' << b.top << ',' << b.right << ',' << b.bottom
				<< " capacity=" << tile.capacity.cx << 'x' << tile.capacity.cy
				<< " requested=" << request.right-request.left << 'x' << request.bottom-request.top
				<< " damage=" << tile.damage.right-tile.damage.left << 'x' << tile.damage.bottom-tile.damage.top
				<< " cpuMs=" << elapsed << " hr=" << hr;
			if (trace.device)
				line << " device=" << trace.device << " surface=" << trace.surface << " use=" << trace.use
					<< " prior=" << trace.prior << " spare=" << trace.spare << " retry=" << trace.retry
					<< " sourceRaster=" << (source ? source->revision : 0) << " createMs=" << trace.createMs
					<< " barBytes=" << trace.bytes;
			line << std::endl;
		}

		// 局部块有未受理的光栅（取消或拒收）：UI 侧可能已按光栅确认损伤，屏上仍是旧内容，
		// 即使本批没有新损伤也必须重画（carry 只在光栅时读取）。整块块的生产者自己保留重画请求，隐藏块不光栅。
		inline bool RasterCarryPending(const std::vector<TileRasterHistory>& histories, size_t index, const LayerTile& tile) noexcept
		{
			return tile.partial && tile.visible && index < histories.size() &&
				(histories[index].carryFull || !IsRectEmpty(&histories[index].carry));
		}

		// 记一次光栅并给出请求区：纹理内容修订到当前之间的历史完整、坐标与调试框开关一致时，
		// 请求区 = 这段历史损伤之并（调试框开启时再并入纹理里的旧框与本次新框）；否则整块。
		RasterPlan PlanTileRaster(TileRasterHistory& history, const LayerTile& tile, const SurfaceContent* source)
		{
			namespace ui = Inkeys::UI::UI3;
			const RECT extent{0, 0, tile.bounds.right - tile.bounds.left, tile.bounds.bottom - tile.bounds.top};
			RasterPlan plan;
			plan.revision = ++history.revision;
			// 红框标实际重画范围：整块退化时整块，历史合并时并集；无新损伤（末帧重涂）时沿用报告的框。
			const auto markDrawn = [&](RECT drawn)
			{
				plan.mark = drawn;
				if (tile.debug.showCapacity)
					plan.frame = ui::ResolveDebugDamage(drawn, {}, {}, {}, true, tile.debug.finalFrame, extent).frame.bounds;
			};
			auto& entry = history.entries[plan.revision % TileRasterHistory::depth];
			entry = {plan.revision, {}, tile.bounds, !tile.partial || history.carryFull, tile.debug.showCapacity};
			if (!entry.full)
			{
				entry.damage = ui::IntersectDirtyRect(tile.damage, extent);
				ui::DirtyRegionTracker::UnionInPlace(entry.damage, ui::IntersectDirtyRect(history.carry, extent));
			}
			history.carry = entry.damage;
			history.carryFull = entry.full;
			bool full = !source || source->revision == 0 || source->revision >= plan.revision ||
				plan.revision - source->revision > TileRasterHistory::depth ||
				!EqualRect(&source->bounds, &tile.bounds) || source->debug != tile.debug.showCapacity;
			RECT request{};
			for (std::uint64_t r = full ? plan.revision + 1 : source->revision + 1; r <= plan.revision; ++r)
			{
				const auto& e = history.entries[r % TileRasterHistory::depth];
				if (e.revision != r || e.full || !EqualRect(&e.bounds, &tile.bounds) || e.debug != tile.debug.showCapacity)
				{
					full = true;
					break;
				}
				ui::DirtyRegionTracker::UnionInPlace(request, e.damage);
			}
			if (full)
			{
				markDrawn(extent);
				return plan;
			}
			request = ui::IntersectDirtyRect(request, extent);
			markDrawn(!ui::DirtyRegionTracker::IsEmpty(request) ? request : ui::IntersectDirtyRect(tile.debug.damage, extent));
			if (tile.debug.showCapacity)
			{
				ui::DirtyRegionTracker::UnionInPlace(request, source->frame);
				ui::DirtyRegionTracker::UnionInPlace(request, plan.frame);
			}
			plan.full = false;
			plan.request = ui::IntersectDirtyRect(request, tile.debug.showCapacity ? RECT{0, 0, tile.capacity.cx, tile.capacity.cy} : extent);
			return plan;
		}

		struct ManualTile
		{
			Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
			// 绘制目标与合成源共用一张位图（TARGET、可作源），光标块的 RTV 同样随纹理保存；
			// 两者随纹理（含备用纹理）一起移动与释放。块绘制与合成不在同一个 BeginDraw 区间内。
			D2DTargetBitmap target{{}, 0, D2D1_BITMAP_OPTIONS_TARGET};
			Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rtv;
			SurfaceContent content;
			bool partialOutput = false;

			HRESULT BindBitmap(InkRenderer& renderer, ID2D1DeviceContext* dc, std::uint64_t deviceGeneration)
			{
				if (target.bitmap && target.generation == deviceGeneration) return S_OK;
				Microsoft::WRL::ComPtr<IDXGISurface> surface;
				const HRESULT hr = texture.As(&surface);
				return FAILED(hr) ? hr : renderer.BindD2DTarget(dc, deviceGeneration, surface.Get(), target);
			}
		};
		using ManualTiles = std::array<std::vector<ManualTile>, Layers::order.size()>;
		inline bool SameManualTileSize(const ManualTile& left, const ManualTile& right) noexcept
		{
			D3D11_TEXTURE2D_DESC a{}, b{};
			left.texture->GetDesc(&a);
			right.texture->GetDesc(&b);
			return a.Width == b.Width && a.Height == b.Height;
		}

		// mark：局部块实际重画的范围（取自光栅计划或纹理内容）；为空时画业务报告的 damage。
		HRESULT DrawTileDebugFrames(InkRenderer& renderer, ID2D1DeviceContext* dc, std::uint64_t generation, const LayerTile& tile,
			POINT origin, RECT clip, const RECT* mark = nullptr)
		{
			if (!tile.debug.showCapacity) return S_OK;
			namespace ui = Inkeys::UI::UI3;
			const RECT extent{0, 0, tile.bounds.right - tile.bounds.left, tile.bounds.bottom - tile.bounds.top};
			const RECT capacity{0, 0, tile.capacity.cx, tile.capacity.cy};
			const auto damage = ui::ResolveDebugDamage(mark && tile.partial ? *mark : tile.debug.damage, {}, {}, {}, true,
				tile.debug.finalFrame, extent);
			const auto boundary = ui::ResolveDebugBoundaryRect(capacity);
			Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
			const HRESULT hr = renderer.DebugFrameBrush(dc, generation, brush.GetAddressOf());
			if (FAILED(hr)) return hr;
			D2D1_MATRIX_3X2_F transform;
			dc->GetTransform(&transform);
			const auto units = dc->GetUnitMode();
			const auto aa = dc->GetAntialiasMode();
			dc->SetUnitMode(D2D1_UNIT_MODE_PIXELS);
			dc->SetTransform(D2D1::Matrix3x2F::Identity());
			dc->PushAxisAlignedClip(D2D1::RectF(float(clip.left), float(clip.top), float(clip.right), float(clip.bottom)),
				D2D1_ANTIALIAS_MODE_ALIASED);
			dc->SetTransform(D2D1::Matrix3x2F::Translation(float(origin.x), float(origin.y)));
			dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
			const auto color = [&](COLORREF value)
			{
				brush->SetColor(D2D1::ColorF(float(GetRValue(value)) / 255, float(GetGValue(value)) / 255,
					float(GetBValue(value)) / 255));
			};
			// 单画刷按顺序换色：先损伤框，再表面边界。
			color(ui::ResolveDebugFrameColor(tile.debug.finalFrame));
			ui::StrokeDebugFrames(dc, brush.Get(), damage.frame, nullptr, {});
			color(ui::DebugTextureBoundaryColor);
			ui::StrokeDebugFrames(dc, nullptr, {}, brush.Get(), boundary);
			dc->PopAxisAlignedClip();
			dc->SetAntialiasMode(aa);
			dc->SetTransform(transform);
			dc->SetUnitMode(units);
			return S_OK;
		}

		HRESULT DrawManualTiles(InkRenderer& renderer, ID2D1DeviceContext* dc, std::uint64_t generation, const Layers::LayerTable& table,
			ManualTiles& tiles, std::span<const RECT> damage, std::span<const LayerKind> displayOrder, bool committedOnly)
		{
			const auto units = dc->GetUnitMode();
			const auto blend = dc->GetPrimitiveBlend();
			D2D1_MATRIX_3X2_F transform;
			dc->GetTransform(&transform);
			dc->SetUnitMode(D2D1_UNIT_MODE_PIXELS);
			dc->SetTransform(D2D1::Matrix3x2F::Identity());
			dc->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
			HRESULT drawn = S_OK;
			for (const RECT rect : damage)
				if (!table.DrawIntersecting(rect, displayOrder, [&](LayerKind kind, size_t j, const LayerTile& tile, RECT clip)
				{
					auto& gpu = tiles[static_cast<size_t>(kind)][j];
					drawn = gpu.BindBitmap(renderer, dc, generation);
					if (FAILED(drawn)) return false;
					const auto dest = D2D1::RectF(float(clip.left), float(clip.top), float(clip.right), float(clip.bottom));
					const auto source = D2D1::RectF(float(clip.left - tile.bounds.left), float(clip.top - tile.bounds.top),
						float(clip.right - tile.bounds.left), float(clip.bottom - tile.bounds.top));
					dc->DrawBitmap(gpu.target.bitmap.Get(), &dest, 1.0f,
						D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR, &source, nullptr);
					return true;
				}, committedOnly)) break;
			// 调试框最后绘制，严格裁到本次恢复的输出区，不污染干净底图。
			if (SUCCEEDED(drawn))
				for (const RECT rect : damage)
					if (!table.DrawIntersecting(rect, displayOrder, [&](LayerKind kind, size_t j, const LayerTile& tile, RECT clip)
					{
						const auto& content = tiles[static_cast<size_t>(kind)][j].content;
						drawn = DrawTileDebugFrames(renderer, dc, generation, tile, {tile.bounds.left, tile.bounds.top}, clip, &content.mark);
						return SUCCEEDED(drawn);
					}, committedOnly, true)) break;
			dc->SetPrimitiveBlend(blend);
			dc->SetTransform(transform);
			dc->SetUnitMode(units);
			return drawn;
		}

		HRESULT PaintManualTile(ManualTile& tile, const LayerTile& desired, LayerKind kind, size_t index,
			InkRenderer& renderer, GraphicsDeviceResources& graphics, const LayerPainter& paint,
			const CursorTilePainter& cursorPaint, ManualTile* spare, TileRasterHistory& history,
			Layers::LayerDiagnostics& diagnostics)
		{
			const bool nativeCursor = kind == LayerKind::Cursor && cursorPaint;
			if (!paint && !nativeCursor) return E_UNEXPECTED;
			const bool traceBar = TraceBarRaster(kind, index, desired);
			const double start = traceBar ? QpcMilliseconds() : 0;
			ManualTile next;
			HRESULT hr = S_OK;
			// 备用纹理从未上屏（受理后换下或取消归还）；容量相同才复用，并整块清除重画。
			D3D11_TEXTURE2D_DESC spareDesc{};
			if (spare && spare->texture) spare->texture->GetDesc(&spareDesc);
			const bool reuse = spare && spare->texture &&
				LONG(spareDesc.Width) == desired.capacity.cx && LONG(spareDesc.Height) == desired.capacity.cy;
			if (reuse) next = std::move(*spare);
			else
			{
				if (spare) *spare = {};
				D3D11_TEXTURE2D_DESC desc{};
				desc.Width = UINT(desired.capacity.cx);
				desc.Height = UINT(desired.capacity.cy);
				desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
				desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
				desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
				hr = graphics.device->CreateTexture2D(&desc, nullptr, next.texture.GetAddressOf());
			}
			const bool created = !reuse && SUCCEEDED(hr);
			if (diagnostics.enabled && SUCCEEDED(hr)) ++(reuse ? diagnostics.surfacesReused : diagnostics.surfacesCreated);
			const SIZE extent{desired.bounds.right - desired.bounds.left, desired.bounds.bottom - desired.bounds.top};
			// 复用的备用纹理按历史只重画请求区；新纹理或历史不完整时整块。调试框在合成时画，不进纹理。
			const auto source = next.content;
			// 本次预绘也会写入 carry，须在规划前区分上一批遗留的补画。
			const bool carry = history.carryFull || !IsRectEmpty(&history.carry);
			const auto plan = PlanTileRaster(history, desired, reuse ? &source : nullptr);
			// 编辑器的局部 carry 会在合成时并入输出，其余块仍按整块补画。
			next.partialOutput = !nativeCursor && !plan.full && (!carry || kind == LayerKind::ShapeEditor);
			next.content = {};
			const RECT request = plan.full ? RECT{0, 0, desired.capacity.cx, desired.capacity.cy} : plan.request;
			if (SUCCEEDED(hr) && nativeCursor)
				hr = renderer.DrawCursorTile(next.texture.Get(), 0, {}, desired.capacity, extent, [&] { return cursorPaint(index); }, std::addressof(next.rtv));
			else if (SUCCEEDED(hr) && !IsRectEmpty(&request)) hr = renderer.DrawD2DToTexture(graphics, next.texture.Get(),
				[&](ID2D1DeviceContext* dc, std::uint64_t generation)
				{
					return PaintLayerTile(dc, generation, {}, request, extent, kind, index, paint);
				}, &next.target);
			if (traceBar) ReportBarRaster(desired, plan, reuse ? &source : nullptr, "manual", created, request, start, hr);
			if (SUCCEEDED(hr))
			{
				next.content = {plan.revision, desired.bounds, {}, desired.debug.showCapacity, plan.mark};
				tile = std::move(next);
			}
			return hr;
		}

		struct DCompLayerTile
		{
			Microsoft::WRL::ComPtr<IDCompositionVisual> visual;
			Microsoft::WRL::ComPtr<IDCompositionSurface> surface;
			SIZE capacity{};
			// 预备批次的双缓冲：retired 是本轮换下、提交尚未受理的屏上旧 surface；受理后才转为 spare 供下一轮候选复用。
			Microsoft::WRL::ComPtr<IDCompositionSurface> retired, spare;
			SIZE retiredCapacity{}, spareCapacity{};
			// 三个 surface 各自已绘到的内容修订，随所有权一起移动。
			SurfaceContent content, retiredContent, spareContent;
			// 物理编号只在同一 DComp 设备内解释，不能用可能复用的 COM 地址或每次不同的图集更新对象。
			std::uint64_t surfaceId = 0, retiredId = 0, spareId = 0;
			bool keepForRetry = false;

			bool HasSpare(SIZE size) const noexcept
			{
				return spare && spareCapacity.cx == size.cx && spareCapacity.cy == size.cy;
			}

			void SwapSpare(DCompLayerTile& owner) noexcept
			{
				surface.Swap(owner.spare);
				std::swap(capacity, owner.spareCapacity);
				std::swap(content, owner.spareContent);
				std::swap(surfaceId, owner.spareId);
			}

			void SwapRetired() noexcept
			{
				surface.Swap(retired);
				std::swap(capacity, retiredCapacity);
				std::swap(content, retiredContent);
				std::swap(surfaceId, retiredId);
			}
		};
		struct PreparedLayer
		{
			std::vector<ManualTile> manual;
			std::vector<DCompLayerTile> dcomp;
			bool ready = false;
		};

		struct DCompLayer
		{
			Microsoft::WRL::ComPtr<IDCompositionVisual> container;
			std::vector<DCompLayerTile> tiles;
		};

		// 只由本翻译单元内的自检安装；读回发生在真实绘制之后、归还更新对象之前。
		struct LayerTestProbe
		{
			unsigned failCommits = 0;
			bool failAfterCommit = false;
			std::uint64_t commitsBeforeHandoffFlush = 0, presentsAtCommit = 0;
			std::shared_future<void> holdRetirement;
			std::vector<LayerKind> detached;
			struct Link
			{
				IDCompositionVisual* parent;
				IDCompositionVisual* child;
				BOOL above;
				IDCompositionVisual* relative;
			};
			std::vector<Link> links;
			std::vector<LayerKind> attached;
			std::vector<LayerKind> tileAttachments;
			std::vector<LayerKind> offsets;
			std::function<HRESULT(LayerKind, size_t, IDXGISurface*, POINT, SIZE, bool)> inspect;
			std::function<HRESULT(std::uint64_t, IDXGISurface*, POINT, RECT)> inspectUpdate;
			bool forceAlignedScratch = false; // 偶数图集偏移也走对齐临时纹理，验证复用与像素一致。
		};

		struct DirectCompositionPresenter
		{
			HWND window = nullptr;
			HMODULE dcompModule = nullptr;
			CompositionClock phaseClock;
			Microsoft::WRL::ComPtr<IDCompositionDevice> compositionDevice;
			Microsoft::WRL::ComPtr<IDCompositionTarget> compositionTarget;
			Microsoft::WRL::ComPtr<IDCompositionVisual> rootVisual;
			Microsoft::WRL::ComPtr<IDCompositionVisual> canvas;
			std::array<DCompLayer, Layers::order.size()> upper;
			std::uint64_t commitCount = 0;
			std::uint64_t deviceGeneration = 0, surfaceSequence = 0;
			std::uint64_t tracedBar = 0; // 仅记录已受理身份，失败时 visual 挂接的候选不能充当旧画面。
			bool updating = false, retiring = false;
			DWORD ownerThread = 0;
			LayerTestProbe* probe = nullptr;

			// 两个入口共用创建计数和编号，追踪关闭时不采样时钟。bytes 只计本块同时持有的 BGRA 表面。
			HRESULT CreateTileSurface(DCompLayerTile& gpu, SIZE size, Layers::LayerDiagnostics& diagnostics,
				DCompRasterTrace& trace) noexcept
			{
				const double start = trace.device ? QpcMilliseconds() : 0.0;
				const HRESULT hr = compositionDevice->CreateSurface(size.cx, size.cy, DXGI_FORMAT_B8G8R8A8_UNORM,
					DXGI_ALPHA_MODE_PREMULTIPLIED, gpu.surface.ReleaseAndGetAddressOf());
				if (trace.device) trace.createMs = QpcMilliseconds() - start;
				gpu.surfaceId = SUCCEEDED(hr) ? ++surfaceSequence : 0;
				if (FAILED(hr))
				{
					if (trace.device)
						DiagnosticOutput::Line(DiagnosticOutput::OutInfo)
							<< "[WhiteboardBarSurface] event=createFailed device=" << deviceGeneration << " use=" << trace.use
							<< " capacity=" << size.cx << 'x' << size.cy << " retry=" << trace.retry
							<< " accepted=" << tracedBar << " createMs=" << trace.createMs << " hr=" << hr << std::endl;
					return hr;
				}
				gpu.capacity = size;
				gpu.content = {};
				if (diagnostics.enabled) ++diagnostics.surfacesCreated;
				return hr;
			}

			DCompRasterTrace BarTrace(const DCompLayerTile* slot, SIZE size, bool prepared, bool retry, bool reuse) const noexcept
			{
				const bool same = slot && slot->surface && slot->capacity.cx == size.cx && slot->capacity.cy == size.cy;
				const auto bytes = [](SIZE s) { return std::uint64_t(s.cx) * s.cy * 4; };
				const char* use = reuse ? "spare" : retry ? "rebuild" : !slot || !slot->surface ? "cold" :
					!same ? "resize" : prepared ? "rotation" : "inPlace";
				auto payload = bytes(size);
				if (slot && slot->surface && (prepared || !same || retry)) payload += bytes(slot->capacity);
				if (!prepared && !reuse && slot && slot->spare) payload += bytes(slot->spareCapacity);
				return {deviceGeneration, 0, tracedBar, slot && slot->spare ? slot->spareId : 0, payload, use, retry};
			}

			void ReportBarSurface(const char* event, std::uint64_t candidate, std::uint64_t raster,
				std::uint64_t revision, bool submitted, HRESULT hr = S_OK) const noexcept
			{
				const auto& tiles = upper[size_t(LayerKind::Controls)].tiles;
				DiagnosticOutput::Line(DiagnosticOutput::OutInfo)
					<< "[WhiteboardBarSurface] event=" << event << " device=" << deviceGeneration
					<< " surface=" << candidate << " raster=" << raster << " submitted=" << submitted
					<< " accepted=" << tracedBar << " revision=" << revision << " hr=" << hr
					<< " spare=" << (!tiles.empty() && tiles.front().spare ? tiles.front().spareId : 0) << std::endl;
			}

			std::uint64_t LayerBytes() const noexcept
			{
				std::uint64_t bytes = 0;
				for (const auto& layer : upper)
					for (const auto& tile : layer.tiles)
					{
						if (tile.surface) bytes += std::uint64_t(tile.capacity.cx) * tile.capacity.cy * 4;
						if (tile.spare) bytes += std::uint64_t(tile.spareCapacity.cx) * tile.spareCapacity.cy * 4;
					}
				return bytes;
			}

			// 提交受理：换下的旧 surface 已离开屏幕，容量与新屏上块相同才留作备用，否则释放。
			void AcceptRetired() noexcept
			{
				for (auto& layer : upper)
					for (auto& tile : layer.tiles)
					{
						if (tile.retired && tile.retiredCapacity.cx == tile.capacity.cx && tile.retiredCapacity.cy == tile.capacity.cy)
						{
							tile.spare = std::move(tile.retired);
							tile.spareCapacity = tile.retiredCapacity;
							tile.spareContent = tile.retiredContent;
							tile.spareId = tile.retiredId;
						}
						else if (tile.spare && (tile.spareCapacity.cx != tile.capacity.cx || tile.spareCapacity.cy != tile.capacity.cy))
							tile.spare.Reset(); // 容量变化后旧备用不再可用，蓝框收小时不保留大纹理。
						tile.retired.Reset();
					}
			}
			// 提交未受理：换下的 surface 仍是屏上内容，不能写入；拒收后整树重建，这里只放弃暂存引用。
			void DropRetired() noexcept
			{
				for (auto& layer : upper)
					for (auto& tile : layer.tiles) tile.retired.Reset();
			}

			// 对齐临时纹理：同一设备上复用，不够大时按动态容量规则扩建；设备变化或光标层清空时释放。
			// RTV 随纹理保存，两者一起释放。
			Microsoft::WRL::ComPtr<ID3D11Texture2D> alignedScratch;
			Microsoft::WRL::ComPtr<ID3D11RenderTargetView> alignedScratchRTV;
			SIZE alignedScratchSize{};

			void ReleaseAlignedScratch() noexcept
			{
				alignedScratchRTV.Reset();
				alignedScratch.Reset();
				alignedScratchSize = {};
			}

			HRESULT EnsureAlignedScratch(GraphicsDeviceResources& graphics, SIZE request, Layers::LayerDiagnostics& diagnostics)
			{
				if (alignedScratch)
				{
					Microsoft::WRL::ComPtr<ID3D11Device> owner;
					alignedScratch->GetDevice(owner.GetAddressOf());
					if (owner.Get() != graphics.device.Get()) ReleaseAlignedScratch();
				}
				if (alignedScratch && alignedScratchSize.cx >= request.cx && alignedScratchSize.cy >= request.cy) return S_OK;
				const SIZE size = Inkeys::UI::UI3::ResolveSurfaceCapacity({alignedScratch ? alignedScratchSize : SIZE{}, request, {},
					Inkeys::UI::UI3::SurfaceCapacityPolicy::Dynamic});
				D3D11_TEXTURE2D_DESC desc{};
				desc.Width = UINT((std::max)(size.cx, alignedScratchSize.cx));
				desc.Height = UINT((std::max)(size.cy, alignedScratchSize.cy));
				desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
				desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
				desc.BindFlags = D3D11_BIND_RENDER_TARGET;
				alignedScratchRTV.Reset();
				alignedScratch.Reset();
				const HRESULT hr = graphics.device->CreateTexture2D(&desc, nullptr, alignedScratch.GetAddressOf());
				alignedScratchSize = SUCCEEDED(hr) ? SIZE{LONG(desc.Width), LONG(desc.Height)} : SIZE{};
				if (SUCCEEDED(hr) && diagnostics.enabled) ++diagnostics.scratchCreated;
				return hr;
			}

			HRESULT UpdateTile(DCompLayerTile& gpu, bool first, SIZE extent, const LayerTile& tile, const RasterPlan& plan,
				LayerKind kind, size_t index, InkRenderer& renderer, GraphicsDeviceResources& graphics,
				const LayerPainter& paint, const CursorTilePainter& cursorPaint, Layers::LayerDiagnostics& diagnostics)
			{
				assert(!updating && ownerThread == GetCurrentThreadId());
				assert(extent.cx > 0 && extent.cy > 0 && extent.cx <= gpu.capacity.cx && extent.cy <= gpu.capacity.cy);
				const bool nativeCursor = kind == LayerKind::Cursor && cursorPaint;
				if (updating || (!paint && !nativeCursor)) return E_UNEXPECTED;
				const SIZE request = first || tile.debug.showCapacity ? gpu.capacity : extent;
				// 局部更新：BeginDraw 只更新请求区，区外保留 surface 旧内容；光标块总是整块。
				const bool partial = !first && !plan.full && !nativeCursor;
				const RECT region = partial ? plan.request : RECT{0, 0, request.cx, request.cy};
				gpu.content = {};
				if (partial && IsRectEmpty(&region))
				{
					// 历史之并为空：旧内容即是本修订，无需 BeginDraw。
					gpu.content = {plan.revision, tile.bounds, plan.frame, tile.debug.showCapacity, plan.mark};
					return S_OK;
				}
				POINT offset{};
				Microsoft::WRL::ComPtr<IDXGISurface> surface;
				HRESULT hr = gpu.surface->BeginDraw(first ? nullptr : &region, IID_PPV_ARGS(surface.GetAddressOf()), &offset);
				if (FAILED(hr)) return hr;
				// offset 对应请求区左上角；绘制坐标系的原点（块局部 0,0）相应平移。
				const POINT origin{offset.x - region.left, offset.y - region.top};
				updating = true;
				try
				{
					if (nativeCursor)
					{
						Microsoft::WRL::ComPtr<IDXGISurface2> drawable;
						Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
						UINT subresource = 0;
						hr = surface.As(&drawable);
						if (SUCCEEDED(hr)) hr = drawable->GetResource(IID_PPV_ARGS(texture.GetAddressOf()), &subresource);
						if (SUCCEEDED(hr) && tile.alignPixelQuads && (((offset.x | offset.y) & 1) || (probe && probe->forceAlignedScratch)))
						{
							// fwidth 按 2×2 像素组求导。图集若以奇数像素起始，先在偶数原点绘制再原样拷入。
							// 临时纹理按设备复用：只用左上 request 区域，绘制只清除并写入该区域，拷贝也只取该区域。
							hr = EnsureAlignedScratch(graphics, request, diagnostics);
							if (SUCCEEDED(hr)) hr = renderer.DrawCursorTile(alignedScratch.Get(), 0, {}, request, extent,
								[&] { return cursorPaint(index); }, std::addressof(alignedScratchRTV));
							const D3D11_BOX box{0, 0, 0, UINT(request.cx), UINT(request.cy), 1};
							if (SUCCEEDED(hr)) graphics.context->CopySubresourceRegion(texture.Get(), subresource,
								UINT(offset.x), UINT(offset.y), 0, alignedScratch.Get(), 0, &box);
						}
						else if (SUCCEEDED(hr)) hr = renderer.DrawCursorTile(texture.Get(), subresource, offset, request, extent,
							[&] { return cursorPaint(index); });
					}
					if (SUCCEEDED(hr) && (!nativeCursor || tile.debug.showCapacity))
						hr = renderer.DrawD2DToSurface(graphics, surface.Get(), [&](ID2D1DeviceContext* dc, std::uint64_t generation)
						{
							if (!nativeCursor)
							{
								const HRESULT painted = PaintLayerTile(dc, generation, origin, region, extent, kind, index, paint);
								if (FAILED(painted)) return painted;
							}
							return DrawTileDebugFrames(renderer, dc, generation, tile, origin,
								{origin.x + region.left, origin.y + region.top, origin.x + region.right, origin.y + region.bottom}, &plan.mark);
						});
					// 读回探针按整块校验；局部更新时图集只保证请求区，区外像素不属于这块 surface，不读回。
					if (SUCCEEDED(hr) && !partial && probe && probe->inspect)
						hr = probe->inspect(kind, index, surface.Get(), offset, request, first);
					if (SUCCEEDED(hr) && probe && probe->inspectUpdate && kind == LayerKind::Controls && index == 0)
						hr = probe->inspectUpdate(gpu.surfaceId, surface.Get(), offset, region);
				}
				catch (...) { hr = E_FAIL; }
				surface.Reset();
				const HRESULT ended = gpu.surface->EndDraw();
				updating = false;
				if (SUCCEEDED(hr) && SUCCEEDED(ended))
					gpu.content = {plan.revision, tile.bounds, tile.debug.showCapacity ? plan.frame : RECT{}, tile.debug.showCapacity, plan.mark};
				return FAILED(ended) ? ended : hr;
			}

			HRESULT Attach(IDCompositionVisual* parent, IDCompositionVisual* child, BOOL above, IDCompositionVisual* relative)
			{
				const HRESULT hr = parent->AddVisual(child, above, relative);
				if (SUCCEEDED(hr) && probe) probe->links.push_back({parent, child, above, relative});
				return hr;
			}

			HRESULT SetLayerTree(bool populated, IDXGISwapChain1* chain, std::span<const LayerKind> displayOrder)
			{
				HRESULT hr = rootVisual->RemoveAllVisuals();
				if (FAILED(hr)) return hr;
				// 未发出 Commit 的主栏候选可以沿用。只带回表面，visual 仍按整树失败合同重新建立。
				auto& controls = upper[size_t(LayerKind::Controls)].tiles;
				if (populated && !controls.empty() && controls.front().keepForRetry)
				{
					controls.resize(1);
					controls.front().visual.Reset();
					controls.front().keepForRetry = false;
					auto retained = std::move(controls);
					upper = {};
					controls = std::move(retained);
				}
				else upper = {};
				canvas.Reset();
				if (!populated)
				{
					// 撤下全部上层块时不经过 ApplyLayer，对齐临时纹理在这里一并释放。
					ReleaseAlignedScratch();
					return rootVisual->SetContent(chain);
				}
				hr = rootVisual->SetContent(nullptr);
				if (SUCCEEDED(hr)) hr = compositionDevice->CreateVisual(canvas.GetAddressOf());
				if (SUCCEEDED(hr)) hr = canvas->SetContent(chain);
				if (SUCCEEDED(hr)) hr = Attach(rootVisual.Get(), canvas.Get(), FALSE, nullptr);
				auto* previous = canvas.Get();
				for (auto kind : displayOrder)
				{
					auto& group = upper[static_cast<size_t>(kind)].container;
					if (SUCCEEDED(hr)) hr = compositionDevice->CreateVisual(group.GetAddressOf());
					if (SUCCEEDED(hr)) hr = Attach(rootVisual.Get(), group.Get(), TRUE, previous);
					if (FAILED(hr)) break;
					if (probe) probe->attached.push_back(kind);
					previous = group.Get();
				}
				return hr;
			}

			HRESULT ApplyLayer(size_t index, Layers::LayerTable& table, bool full, bool hidden, const PreparedLayer& prepared,
				InkRenderer& renderer, GraphicsDeviceResources& graphics, const LayerPainter& paint,
				const CursorTilePainter& cursorPaint, std::vector<TileRasterHistory>& histories)
			{
				const auto kind = Layers::order[index];
				auto& slot = table.layers[index];
				auto& group = upper[index];
				const auto& old = table.Committed(kind).tiles;
				const size_t count = slot ? slot->tiles.size() : 0;
				// 光标层清空：对齐临时纹理随之释放，下次出现激光笔尖再建。
				if (kind == LayerKind::Cursor && !count)
					ReleaseAlignedScratch();
				bool attach = full || count != group.tiles.size();
				for (size_t i = 0; !attach && i < count; ++i)
					attach = (slot->tiles[i].visible && !hidden) != old[i].visible;
				if (attach)
				{
					const HRESULT hr = group.container->RemoveAllVisuals();
					if (FAILED(hr)) return hr;
					if (probe) probe->detached.push_back(kind);
					group.tiles.resize(count);
				}
				for (size_t i = 0; i < count; ++i)
				{
					auto& tile = slot->tiles[i];
					const RECT bounds = tile.bounds;
					const SIZE extent{bounds.right - bounds.left, bounds.bottom - bounds.top};
					auto& gpu = group.tiles[i];
					const bool first = full || !gpu.surface || tile.capacity.cx != gpu.capacity.cx || tile.capacity.cy != gpu.capacity.cy;
					const bool sizeChanged = full || i >= old.size() || tile.debug.showCapacity != old[i].debug.showCapacity ||
						extent.cx != old[i].bounds.right - old[i].bounds.left || extent.cy != old[i].bounds.bottom - old[i].bounds.top;
					HRESULT hr = S_OK;
					if (!gpu.visual) hr = compositionDevice->CreateVisual(gpu.visual.GetAddressOf());
					const bool prepainted = i < prepared.dcomp.size() && prepared.dcomp[i].surface;
					const bool traceBar = !prepainted && TraceBarRaster(kind, i, tile);
					const double start = traceBar ? QpcMilliseconds() : 0;
					const bool reuse = first && !prepainted && kind == LayerKind::Controls && !i &&
						tile.capacityPolicy == Layers::CapacityPolicy::Viewport && gpu.HasSpare(tile.capacity);
					auto trace = traceBar ? BarTrace(&gpu, tile.capacity, false, table.NeedsRebuild(), reuse) : DCompRasterTrace{};
					if (SUCCEEDED(hr) && prepainted)
					{
						// SetContent 先于 Commit：受理前旧 surface 仍在屏上，只暂存，受理后才转为备用。
						if (gpu.surface && gpu.surface.Get() != prepared.dcomp[i].surface.Get())
							gpu.SwapRetired();
						gpu.surface = prepared.dcomp[i].surface;
						gpu.capacity = prepared.dcomp[i].capacity;
						gpu.content = prepared.dcomp[i].content;
						gpu.surfaceId = prepared.dcomp[i].surfaceId;
						hr = gpu.visual->SetContent(gpu.surface.Get());
					}
					else if (SUCCEEDED(hr) && first)
					{
						// 取消预绘后可能直接提交同规格候选。只复用独立备用，按首次挂接的规则整张清画。
						if (reuse)
						{
							gpu.SwapRetired();
							gpu.SwapSpare(gpu);
							if (table.diagnostics.enabled) ++table.diagnostics.surfacesReused;
						}
						else hr = CreateTileSurface(gpu, tile.capacity, table.diagnostics, trace);
						if (SUCCEEDED(hr)) hr = gpu.visual->SetContent(gpu.surface.Get());
					}
					if (SUCCEEDED(hr) && !prepainted && (first || sizeChanged || Layers::TileNeedsRaster(tile, old[i]) ||
						RasterCarryPending(histories, i, tile) ||
						(tile.debug.showCapacity && (tile.debug.finalFrame != old[i].debug.finalFrame ||
							!EqualRect(&tile.debug.damage, &old[i].debug.damage)))))
						hr = table.MeasureTile(kind, i, [&] {
							// 屏上 surface 就地更新始终整块；仍记一次光栅，备用纹理的历史链随之延续。
							if (histories.size() <= i) histories.resize(i + 1);
							const auto plan = PlanTileRaster(histories[i], tile, nullptr);
							const HRESULT result = UpdateTile(gpu, first, extent, tile, plan, kind, i, renderer, graphics, paint, cursorPaint, table.diagnostics);
							if (traceBar)
							{
								const auto size = first || tile.debug.showCapacity ? gpu.capacity : extent;
								trace.surface = gpu.surfaceId;
								ReportBarRaster(tile, plan, nullptr, "dcomp", first && !reuse, {0,0,size.cx,size.cy}, start, result, trace);
							}
							return result;
						});
					if (SUCCEEDED(hr) && (first || sizeChanged))
					{
						const SIZE visible = tile.debug.showCapacity ? tile.capacity : extent;
						hr = gpu.visual->SetClip(D2D1::RectF(0, 0, float(visible.cx), float(visible.cy)));
					}
					if (SUCCEEDED(hr) && (full || i >= old.size() || bounds.left != old[i].bounds.left || bounds.top != old[i].bounds.top))
					{
						hr = gpu.visual->SetOffsetX(float(bounds.left));
						if (SUCCEEDED(hr)) hr = gpu.visual->SetOffsetY(float(bounds.top));
						if (SUCCEEDED(hr) && probe) probe->offsets.push_back(kind);
					}
					if (SUCCEEDED(hr) && attach && tile.visible && !hidden)
					{
						// NULL + FALSE 插在所有现有子节点之上，块内 Z 序与数组顺序一致。
						hr = Attach(group.container.Get(), gpu.visual.Get(), FALSE, nullptr);
						if (SUCCEEDED(hr) && probe) probe->tileAttachments.push_back(kind);
					}
					if (FAILED(hr)) return hr;
				}
				return S_OK;
			}

			using CreateDeviceFunction = HRESULT(WINAPI*)(IDXGIDevice*, REFIID, void**);

			~DirectCompositionPresenter()
			{
				if (Reset() && dcompModule) FreeLibrary(dcompModule);
			}

			bool Reset()
			{
				phaseClock = {};
				if (compositionTarget && !retiring)
					(void)compositionTarget->SetRoot(nullptr);
				if (compositionDevice)
				{
					// 先把 visual tree 从外部 HWND 解挂；退休等待有界，超时不得复用旧表面或启动第二退休 worker。
					const auto device = compositionDevice;
					retiring = true;
					const auto gate = probe ? probe->holdRetirement : std::shared_future<void>{};
					const auto retired = WaitForDCompRetirement([device, gate]
					{
						if (gate.valid()) gate.wait();
						return SUCCEEDED(device->Commit()) && SUCCEEDED(device->WaitForCommitCompletion());
					});
					if (retired != DCompRetirementResult::Completed) return false;
				}
				retiring = false;
				upper = {};
				tracedBar = 0;
				ReleaseAlignedScratch();
				canvas.Reset();
				rootVisual.Reset();
				compositionTarget.Reset();
				compositionDevice.Reset();
				window = nullptr;
				return true;
			}

			HRESULT CreateDevice(IDXGIDevice* dxgiDevice, const char*& stage)
			{
				stage = "LoadLibrary(dcomp.dll)";
				if (!dcompModule) dcompModule = LoadSystemLibrary(L"dcomp.dll");
				if (!dcompModule)
				{
					const DWORD error = GetLastError();
					return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
				}
				stage = "GetProcAddress(DCompositionCreateDevice)";
				auto createDevice = reinterpret_cast<CreateDeviceFunction>(GetProcAddress(dcompModule, "DCompositionCreateDevice"));
				if (!createDevice)
				{
					const DWORD error = GetLastError();
					return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
				}
				stage = "DCompositionCreateDevice";
				HRESULT hr = createDevice(dxgiDevice, __uuidof(IDCompositionDevice),
					reinterpret_cast<void**>(compositionDevice.ReleaseAndGetAddressOf()));
				if (FAILED(hr) || !compositionDevice) return FAILED(hr) ? hr : E_UNEXPECTED;
				static std::atomic<std::uint64_t> nextGeneration{};
				deviceGeneration = nextGeneration.fetch_add(1, std::memory_order_relaxed) + 1;
				return S_OK;
			}

			HRESULT Initialize(HWND inputWindow, IDXGIDevice* dxgiDevice, IDXGISwapChain1* swapChain, const char*& stage)
			{
				window = inputWindow;
				ownerThread = GetCurrentThreadId();
				stage = "DComp initialization";
				if (!window || !dxgiDevice || !swapChain) return E_INVALIDARG;
				HRESULT hr = CreateDevice(dxgiDevice, stage);
				if (FAILED(hr)) return hr;
				stage = "IDCompositionDevice::CreateTargetForHwnd";
				hr = compositionDevice->CreateTargetForHwnd(window, TRUE, compositionTarget.ReleaseAndGetAddressOf());
				if (FAILED(hr)) return hr;
				stage = "IDCompositionDevice::CreateVisual";
				hr = compositionDevice->CreateVisual(rootVisual.ReleaseAndGetAddressOf());
				if (FAILED(hr)) return hr;
				stage = "IDCompositionVisual::SetContent";
				hr = rootVisual->SetContent(swapChain);
				if (FAILED(hr)) return hr;
				stage = "IDCompositionTarget::SetRoot";
				hr = compositionTarget->SetRoot(rootVisual.Get());
				if (FAILED(hr)) return hr;
				stage = "IDCompositionDevice::Commit";
				return compositionDevice->Commit();
			}
		};

		struct DwmBlurBehindPresenter
		{
			HWND window = nullptr;
			// Win7 没有 DComp 帧统计：相位对齐用 DwmGetCompositionTimingInfo 的整桌面合成时序（与 ULW 对齐同源）。
			CompositionClock phaseClock;

			void Reset()
			{
				phaseClock = {};
				if (window && IsWindow(window))
				{
					DWM_BLURBEHIND blur = {};
					blur.dwFlags = DWM_BB_ENABLE;
					blur.fEnable = FALSE;
					(void)DwmEnableBlurBehindWindow(window, &blur);
				}
				window = nullptr;
			}

			HRESULT Update(const char*& stage)
			{
				if (!window) return E_HANDLE;
				const HRESULT available = CheckWin7Dwm(stage);
				if (FAILED(available)) return available;
				stage = "CreateRectRgn";
				HRGN region = CreateRectRgn(0, 0, -1, -1); // 小区域启用玻璃，其余客户区按 alpha 合成并保持清晰。
				if (!region) return E_OUTOFMEMORY;
				DWM_BLURBEHIND blur = {};
				blur.dwFlags = DWM_BB_ENABLE | DWM_BB_BLURREGION;
				blur.fEnable = TRUE;
				blur.hRgnBlur = region;
				stage = "DwmEnableBlurBehindWindow";
				const HRESULT result = DwmEnableBlurBehindWindow(window, &blur);
				DeleteObject(region);
				return result;
			}
		};

	}

	bool IsWin7DwmAvailable() noexcept
	{
		const char* stage = nullptr;
		return SUCCEEDED(CheckWin7Dwm(stage));
	}

	bool ShouldPreconfigureNoRedirectionBitmap()
	{
		const char* stage = nullptr;
		return IsDirectCompositionMode(kPreferredTransparentPresentMode) && SUCCEEDED(CheckDirectCompositionApi(stage)); // 只有首选 DComp 且 API 存在时才预置扩展样式。
	}

	Targets::WhiteboardRoute ProbeWhiteboardRoute(GraphicsDeviceResources& graphics)
	{
		const bool flipPlatform = !IsBelowWindows8();
		bool composition = false;
		if (flipPlatform && graphics.dxgiDevice)
		{
			const char* stage = nullptr;
			DirectCompositionPresenter probe;
			composition = SUCCEEDED(probe.CreateDevice(graphics.dxgiDevice.Get(), stage));
			// 尚未创建树或发出 Commit，探测设备可直接释放。
			probe.compositionDevice.Reset();
		}
		return Targets::SelectWhiteboardRoute(flipPlatform, composition);
	}

	struct TransparentPresentationController::Impl
	{
		EnvironmentTarget windowTarget;
		Targets::WhiteboardRoute boardRoute = Targets::WhiteboardRoute::Unavailable;
		PresentationTarget sceneTarget;
		ManualTiles manualTiles;
		// 手动合成的备用纹理：受理后换下、容量与新屏上块相同的旧纹理，供下一次候选复用。
		ManualTiles manualSpares;
		ManualTile* ManualSpare(size_t layer, size_t index) noexcept
		{
			return index < manualSpares[layer].size() ? &manualSpares[layer][index] : nullptr;
		}
		RasterHistories rasterHistories;
		TileRasterHistory& RasterHistory(size_t layer, size_t index)
		{
			auto& histories = rasterHistories[layer];
			if (histories.size() <= index) histories.resize(index + 1);
			return histories[index];
		}
		// 受理后：屏上内容已是该块最新光栅的块不再携带未受理损伤。
		void SettleRasterCarry(bool dcomp) noexcept
		{
			for (size_t i = 0; i < rasterHistories.size(); ++i)
				for (size_t j = 0; j < rasterHistories[i].size(); ++j)
				{
					auto& history = rasterHistories[i][j];
					const SurfaceContent* screen = nullptr;
					if (dcomp && j < directCompositionPresenter.upper[i].tiles.size())
						screen = &directCompositionPresenter.upper[i].tiles[j].content;
					else if (!dcomp && j < manualTiles[i].size()) screen = &manualTiles[i][j].content;
					if (screen && screen->revision == history.revision)
					{
						history.carry = {};
						history.carryFull = false;
					}
				}
		}
		std::array<PreparedLayer, Layers::order.size()> prepared;
		std::array<bool, Layers::order.size()> deferred{};
		struct WorkSubmission
		{
			Impl& p;
			std::array<std::uint64_t, Layers::order.size()> prior{};
			std::uint64_t priorRejections;
			const DCompScrollRect* scroll;
			explicit WorkSubmission(Impl& state, const DCompScrollRect* scrollRequest = nullptr) : p(state), scroll(scrollRequest)
			{
				auto& table = p.sceneTarget.upperLayers;
				p.DropInvalidFrozenTiles();
				priorRejections = table.RejectionCount();
				table.deferred = std::exchange(p.deferred, {});
				for (auto kind : Layers::order) prior[static_cast<size_t>(kind)] = table.Committed(kind).revision;
			}
			~WorkSubmission()
			{
				auto& table = p.sceneTarget.upperLayers;
				// 只退休本次提交真正拒收的候选；已经重画的重试批次可跨过纯画布提交。
				const bool rejected = table.RejectionCount() != priorRejections;
				auto& pacing = table.whiteboardPacing;
				if (rejected && pacing.enabled && pacing.pending.readyMs)
				{
					++pacing.window.rejected;
					pacing.pending = {};
				}
				if (rejected && p.controlsRejected) p.controlsRejected();
				for (auto kind : Layers::order)
				{
					const auto i = static_cast<size_t>(kind);
					if (p.prepared[i].ready && (prior[i] != table.Committed(kind).revision || rejected)) p.prepared[i] = {};
				}
				// 滚动被拒后同轮会重画整帧，重提不能意外带上预算外的候选。
				if (scroll && scroll->retryFull) p.deferred = table.deferred;
				table.deferred = {};
			}
		};
		Microsoft::WRL::ComPtr<ID3D11Texture2D> cleanCanvas;
		Microsoft::WRL::ComPtr<ID3D11RenderTargetView> cleanCanvasView;
		Layers::CleanCanvasLifetime cleanLifetime;
		double layerReportMs = 0.0;
		// 上次层诊断报告时的渲染器小对象计数；报告输出差值。
		DrawObjectCounters drawObjectsAtReport;

		void ReleaseCleanCanvas() noexcept
		{
			if (cleanCanvas && sceneTarget.upperLayers.diagnostics.enabled)
				++sceneTarget.upperLayers.diagnostics.cleanReleased;
			cleanCanvas.Reset();
			cleanCanvasView.Reset();
			flipDamage = {};
			flipBuffer = 0;
		}
		bool canvasNeedsFull = false, manualSelection = false;
		bool cleanInitialized = false;
		RECT manualRetryBounds{};
		double manualPresentMs = 0.0;
		std::array<Layers::ManualDamage, 2> flipDamage{};
		size_t flipBuffer = 0;
		LayerPainter layerPainter;
		LayerPainter controlsPainter;
		bool controlsDetached = false;
		void DropInvalidFrozenTiles() noexcept
		{
			if (!controlsDetached) return;
			auto& table = sceneTarget.upperLayers;
			constexpr auto index = static_cast<size_t>(LayerKind::Controls);
			// 树或设备失效后无法再沿用冻结像素。此时只撤块，不让通用绘制器重放旧宿主。
			auto& slot = table.layers[index];
			if (slot && table.LayerChanged(index, false)) slot->tiles.clear();
		}
		bool rejectControlsCommit = false;
		WhiteboardControlsTestProbe* captureProbe = nullptr;
		std::function<bool(PresentationLayer&)> beginControlsBatch;
		std::function<void(size_t, HRESULT)> controlsDrawEnded;
		std::function<void()> controlsRejected;
		bool IsWhiteboardTarget() const noexcept
		{
			return windowTarget.workspace == Bridge::Workspace::Whiteboard || windowTarget.kind == TargetPresentationKind::OpaqueWindow;
		}
		const LayerPainter& Painter(LayerKind kind) const noexcept
		{
			return kind == LayerKind::Controls && controlsPainter ? controlsPainter : layerPainter;
		}
		std::function<void(HRESULT)> shapeDrawEnded;
		CursorTilePainter cursorTilePainter;
		GraphicsDeviceResources* graphics = nullptr;
		PerformanceSession* performance = nullptr;
		InkRenderer* renderer = nullptr;
		// 层纹理的扩容余量不超过设备最大纹理边长；未绑定设备时不截断。
		LONG MaxLayerExtent() const noexcept
		{
			return graphics ? Inkeys::UI::UI3::SurfaceCapacityMaxExtent(graphics->featureLevel) : 0;
		}
		TransparentPresentationCallbacks callbacks = {};
		Microsoft::WRL::ComPtr<IDXGISwapChain1> swapChain;
		TransparentPresentMode activeMode = kPreferredTransparentPresentMode;
		UINT width = 0;
		UINT height = 0;
		bool presentFailureLogged = false;
		bool presentSuccessLogged = false;
		TransparentOutputTarget lastLoggedOutputTarget = TransparentOutputTarget::PrimaryDrawpad;
		bool recoveryPending = false;
		HRESULT lastFailure = S_OK;
		TransparentPresentationOptions options = {};
		TransparentOutputTarget requestedOutputTarget =
			TransparentOutputTarget::PrimaryDrawpad;
		std::uint64_t requestedOutputRevision = 0;
		HRESULT lastSwapChainPresent = E_FAIL;
		DCompScrollReceipt scrollReceipt{};
		// 进程启动前设置 INKEYS_DRAW3_DISABLE_SCROLL_PRESENT=1，可恢复 S3 的运动全帧路径。
		bool scrollDisabled = [] {
			wchar_t value[2]{};
			return GetEnvironmentVariableW(L"INKEYS_DRAW3_DISABLE_SCROLL_PRESENT", value, 2) == 1 && value[0] == L'1';
		}();
		DCompHandoffBarrierState dcompHandoffBarrier{};
		TransparentPresentObservation lastObservation{};
		// 只读诊断：上一次 Present 收到的本帧叠加物摘要。
		FrameOverlaySummary lastFrameOverlays{};
		std::string deviceInformation;
		const char* fallbackStage = nullptr;
		HRESULT fallbackResult = S_OK;
		PresentationFallbackReport fallbackReport;
		// 只对 Win7Dwm 降级生效（手选，或自动在本代启动时选中）：初始化成功但同一目标反复提交失败时终止无进展的恢复。
		std::optional<TransparentOutputTarget> recoveredUlwTarget;
		std::uint64_t recoveredUlwUpdates = 0;
		// 自动在本代启动时选中过 Win7Dwm：运行期恢复与手选一致，只降到 ULW，不再重进 Win7Dwm。
		bool automaticWin7DwmEntered = false;
		bool waitableSwapChain = false;
		// 帧延迟句柄属于当前交换链；gate 的熔断状态跨交换链重建保留到 Shutdown。
		HANDLE frameLatencyWaitHandle = nullptr;
		FrameLatencyGate frameLatencyGate;
		double compositionRefreshMs = kFrameLatencyDefaultRefreshMs;
		double frameLatencyTargetMs = 1000.0 / 120.0;
		FrameLatencyWaitReport presentLatencyWait;
		// 主窗交换链成功 Present1 次数/返回时刻。仅 DComp 用 GPU 完成查询估计等待，DWM 时序按需采样。
		std::uint64_t dcompPresents = 0;
		double lastDcompPresentMs = 0.0;
		Microsoft::WRL::ComPtr<ID3D11Query> gpuIdleQuery;
		bool gpuIdleQueryIssued = false;
		double displayTimingSampleMs = 0.0;
		CompositionTimingSample displayTiming;
		HWND diagnosticRefreshWindow = nullptr;
		double diagnosticRefreshSampleMs = 0.0;
		double diagnosticRefreshHz = 0.0;
		struct FrameLatencySummary
		{
			double startMs = 0.0, waitSumMs = 0.0, waitMaxMs = 0.0;
			std::uint32_t acquired = 0, timeouts = 0, repaid = 0, repayTimeouts = 0, gpuBusyTimeouts = 0;
		} frameLatencySummary;
		std::uint64_t frameLatencyGpuBusyTimeoutsTotal = 0; // 会话累计：超时时上一帧 GPU 仍未完成、不计入熔断的次数
		double frameLatencyGpuBusySinceMs = 0.0; // 本轮“GPU 忙超时”开始时刻；等到信号或判为空闲时清零
		// ULW 异步读回与 DWM 合成时钟（design §5.10/§5.11）。熔断只在本会话有效，Shutdown 清除。
		bool ulwAsyncFused = false;
		bool dwmComposing = false;
		double ulwRefreshMs = kFrameLatencyDefaultRefreshMs;
		const char* ulwRefreshSource = "default";
		CompositionClock compositionClock;
		double ulwFrameStartMs = 0.0;
		double ulwFrameIntervalMs = 1000.0 / 120.0;
		bool ulwTimingAligned = false;
		const char* ulwAlignReason = nullptr; // 上一次记录的对齐状态，变化时记一行

		bool UlwAsyncActive() const noexcept
		{
			return IsUlwMode(activeMode) && options.enableUlwAsyncReadback && !ulwAsyncFused &&
				requestedOutputTarget == TransparentOutputTarget::PrimaryDrawpad;
		}

		void SyncUlwFuse() noexcept
		{
			if (!primaryUlwPresenter.asyncFused || ulwAsyncFused) return;
			ulwAsyncFused = true;
			DiagnosticOutput::Line(DiagnosticOutput::OutWarn) << "[Draw3Diag][ulw-pipeline] async readback tripped; "
				"using synchronous readback for the rest of this session." << std::endl;
		}

		static CompositionTimingSample SampleCompositionTiming() noexcept
		{
			// Win8.1 起 hwnd 必须为空；空值在 Win7 上表示整个桌面合成的时序。
			CompositionTimingSample sample;
			DWM_TIMING_INFO timing = {};
			timing.cbSize = sizeof(timing);
			LARGE_INTEGER frequency = {};
			if (FAILED(DwmGetCompositionTimingInfo(nullptr, &timing)) ||
				!QueryPerformanceFrequency(&frequency) || frequency.QuadPart <= 0) return sample;
			const double ticksToMs = 1000.0 / static_cast<double>(frequency.QuadPart);
			sample.valid = true;
			sample.vblankMs = static_cast<double>(timing.qpcVBlank) * ticksToMs; // 与 QpcMilliseconds 同一时间基准
			sample.periodMs = static_cast<double>(timing.qpcRefreshPeriod) * ticksToMs;
			return sample;
		}

		// 启动、DWM 合成状态变化与 Resize 时检测 DWM 是否在合成，刷新间隔来源 DWM → 显示器 → 60 Hz。
		void RefreshUlwCompositionState(const char* reason) noexcept
		{
			if (!IsUlwMode(activeMode)) return;
			BOOL enabled = FALSE;
			dwmComposing = SUCCEEDED(DwmIsCompositionEnabled(&enabled)) && enabled;
			ulwRefreshMs = 0.0;
			ulwRefreshSource = "default";
			if (dwmComposing)
			{
				const CompositionTimingSample sample = SampleCompositionTiming();
				if (sample.valid && sample.periodMs >= kCompositionClockMinPeriodMs &&
					sample.periodMs <= kCompositionClockMaxPeriodMs)
				{
					ulwRefreshMs = sample.periodMs;
					ulwRefreshSource = "dwm";
				}
			}
			if (ulwRefreshMs <= 0.0 && windowTarget.primary)
			{
				// DWM 未合成（Win7 Basic/经典主题/DWM 未运行）时 GDI 直接画屏，用窗口所在显示器的刷新率节流。
				MONITORINFOEXW monitor = {};
				monitor.cbSize = sizeof(monitor);
				const HMONITOR handle = MonitorFromWindow(windowTarget.primary, MONITOR_DEFAULTTONEAREST);
				if (handle && GetMonitorInfoW(handle, &monitor))
				{
					const double refreshHz = MonitorModeRefreshHz(monitor.szDevice);
					if (refreshHz > 0.0)
					{
						ulwRefreshMs = 1000.0 / refreshHz;
						ulwRefreshSource = "display";
					}
				}
			}
			if (ulwRefreshMs <= 0.0) ulwRefreshMs = kFrameLatencyDefaultRefreshMs;
			compositionClock.Invalidate();
			DiagnosticOutput::Line() << "[Draw3Diag][ulw-dwm] reason=" << reason
				<< " composing=" << (dwmComposing ? 1 : 0)
				<< " refreshMs=" << ulwRefreshMs << " source=" << ulwRefreshSource
				<< " asyncReadback=" << (options.enableUlwAsyncReadback && !ulwAsyncFused ? 1 : 0)
				<< " align=" << (options.enableUlwCompositionAlign ? 1 : 0) << std::endl;
		}

		// 每次异步读回调用前组装帧时序；合成时钟约每 250 ms 重读一次，不逐帧调用 DWM。
		UlwFrameTiming MakeUlwTiming(double nowMs) noexcept
		{
			if (dwmComposing && compositionClock.NeedsRefresh(nowMs))
				compositionClock.Update(SampleCompositionTiming(), nowMs);
			UlwFrameTiming timing;
			timing.nowMs = nowMs;
			timing.frameStartMs = ulwFrameStartMs;
			timing.frameIntervalMs = ulwFrameIntervalMs;
			timing.refreshMs = compositionClock.Valid() ? compositionClock.PeriodMs() : ulwRefreshMs;
			timing.clock = &compositionClock;
			const char* reason = "aligned";
			if (!options.enableUlwCompositionAlign) reason = "disabled";
			else if (!dwmComposing) reason = "not-composing";
			else if (!compositionClock.Valid()) reason = "clock-invalid";
			else if (primaryUlwPresenter.pacing.Mode() == UlwReadbackMode::Pipelined) reason = "pipelined";
			else if (ClassifyCompositionCadence(timing.frameIntervalMs, timing.refreshMs) ==
				CompositionCadence::CommitEveryFrame) reason = "non-divisor";
			timing.aligned = std::strcmp(reason, "aligned") == 0;
			ulwTimingAligned = timing.aligned;
			if (!ulwAlignReason || std::strcmp(reason, ulwAlignReason) != 0)
			{
				// 对齐启停各记一行；非约数预设建议改为刷新率或其约数。
				ulwAlignReason = reason;
				DiagnosticOutput::Line() << "[Draw3Diag][ulw-align] aligned=" << (timing.aligned ? 1 : 0)
					<< " reason=" << reason << " frameIntervalMs=" << timing.frameIntervalMs
					<< " refreshMs=" << timing.refreshMs << std::endl;
			}
			return timing;
		}

		~Impl() { CloseFrameLatencyHandle(); }

		void CloseFrameLatencyHandle() noexcept
		{
			if (frameLatencyWaitHandle) CloseHandle(frameLatencyWaitHandle);
			frameLatencyWaitHandle = nullptr;
			frameLatencyGate.Reset();
			frameLatencySummary = {};
			frameLatencyGpuBusySinceMs = 0.0;
			presentLatencyWait = {};
		}

		// countable=false：补等或排除状态，沿用 Neutral/Exclude 原策略；
		// countable=true：超时那一刻上一帧 GPU 工作仍未完成，说明是 GPU 被其他程序占用（饥饿），信号迟到而非丢失，
		// 记为 GpuBusy（不计数也不打断连续计数，欠账按更高上限记账）；GPU 已空闲而信号仍不来才计入熔断。
		FrameLatencyWaitResult WaitFrameLatency(FrameLatencyTimeoutPolicy policy, bool countable = false) noexcept
		{
			const HANDLE handle = frameLatencyWaitHandle;
			bool gpuBusyTimeout = false;
			const FrameLatencyWaitResult result = frameLatencyGate.Acquire(
				frameLatencyTargetMs, compositionRefreshMs,
				[this, policy, countable, &gpuBusyTimeout]() noexcept
				{
					// 等待期间窗口可能转为隐藏/最小化或进入交接：超时后重新检查，按排除处理；非计数状态清零 5 秒忙计时。
					if (countable && (dcompHandoffBarrier.pendingOutputRevision != 0 || !IsWindowVisible(windowTarget.primary) ||
						IsIconic(windowTarget.primary)))
					{
						frameLatencyGpuBusySinceMs = 0.0;
						return FrameLatencyTimeoutPolicy::Exclude;
					}
					if (!countable)
					{
						frameLatencyGpuBusySinceMs = 0.0;
						return policy;
					}
					// 查询在 Present1 之后才插入，可能仍留在未提交的命令缓冲里：这里允许提交，否则可能永远读到“忙”。
					if (PreviousFrameGpuIdle(true))
					{
						frameLatencyGpuBusySinceMs = 0.0;
						return FrameLatencyTimeoutPolicy::Count;
					}
					// 上限：连续 GPU 忙超过 kGpuBusyNeutralLimitMs 仍等不到任何信号时照常计数，
					// 避免查询长期未就绪掩盖真正的信号丢失（届时熔断重建为普通链，行为与改动前一致）。
					const double nowMs = QpcMilliseconds();
					if (frameLatencyGpuBusySinceMs <= 0.0) frameLatencyGpuBusySinceMs = nowMs;
					if (nowMs - frameLatencyGpuBusySinceMs >= kGpuBusyNeutralLimitMs) return FrameLatencyTimeoutPolicy::Count;
					gpuBusyTimeout = true;
					return FrameLatencyTimeoutPolicy::GpuBusy;
				},
				[]() noexcept { return QpcMilliseconds(); },
				[handle](std::uint32_t timeoutMilliseconds) noexcept
				{
					// 内核等待，不自旋；超时由调用方按“本帧照常呈现”处理。
					switch (WaitForSingleObjectEx(handle, timeoutMilliseconds, FALSE))
					{
					case WAIT_OBJECT_0: return FrameLatencySignal::Signaled;
					case WAIT_TIMEOUT: return FrameLatencySignal::TimedOut;
					default: return FrameLatencySignal::Failed;
					}
				});
			if (result.outcome != FrameLatencyWaitOutcome::Signaled &&
				result.outcome != FrameLatencyWaitOutcome::TimedOut) return result;
			FrameLatencySummary& summary = frameLatencySummary;
			if (result.outcome == FrameLatencyWaitOutcome::Signaled)
			{
				++summary.acquired;
				frameLatencyGpuBusySinceMs = 0.0;
			}
			else ++summary.timeouts;
			if (gpuBusyTimeout)
			{
				++summary.gpuBusyTimeouts;
				++frameLatencyGpuBusyTimeoutsTotal;
			}
			if (result.debtRepaid) ++summary.repaid;
			if (result.debtRepayTimedOut) ++summary.repayTimeouts;
			summary.waitSumMs += result.waitedMs;
			summary.waitMaxMs = (std::max)(summary.waitMaxMs, result.waitedMs);
			const double nowMs = QpcMilliseconds();
			if (summary.startMs <= 0.0) summary.startMs = nowMs;
			else if (nowMs - summary.startMs >= 1000.0)
			{
				// 约每秒汇总一次（Debug 级别，默认不输出），不逐帧记录。
				const std::uint32_t waits = summary.acquired + summary.timeouts;
				DiagnosticOutput::Line() << "[Draw3Diag][latency] acquired=" << summary.acquired
					<< " timeouts=" << summary.timeouts
					<< " gpuBusyTimeouts=" << summary.gpuBusyTimeouts
					<< " repaid=" << summary.repaid << " repayTimeouts=" << summary.repayTimeouts
					<< " debt=" << frameLatencyGate.Debt()
					<< " debtOverflowTotal=" << frameLatencyGate.TotalDebtOverflows()
					<< " waitAvgMs=" << (waits ? summary.waitSumMs / waits : 0.0)
					<< " waitMaxMs=" << summary.waitMaxMs
					<< " timeoutMs=" << result.timeoutMs
					<< " signalIntervalMs=" << frameLatencyGate.SignalIntervalEmaMs()
					<< " refreshMs=" << compositionRefreshMs << std::endl;
				summary = {};
				summary.startMs = nowMs;
			}
			return result;
		}

		void TripFrameLatency() noexcept
		{
			const std::uint32_t consecutiveTimeouts = frameLatencyGate.ConsecutiveTimeouts();
			frameLatencyGate.Trip();
			DiagnosticOutput::Line() << "[Draw3Diag][latency] waitable wait tripped reason="
				<< (frameLatencyGate.TripReason() == FrameLatencyTripReason::WaitFailed ? "wait-failed" :
					frameLatencyGate.TripReason() == FrameLatencyTripReason::QueueOverflow ? "queue-overflow" : "signal-lost")
				<< " consecutiveTimeouts=" << consecutiveTimeouts
				<< " totalTimeouts=" << frameLatencyGate.TotalTimeouts()
				<< " gpuBusyTimeoutsTotal=" << frameLatencyGpuBusyTimeoutsTotal
				<< " totalAcquired=" << frameLatencyGate.TotalAcquired()
				<< "; rebuilding swapchain without waitable flag." << std::endl;
			// 不在帧中途换链：走现有恢复路径重建同模式交换链，并由 CPU 文档重放画布。
			SetFailure(DXGI_ERROR_WAIT_TIMEOUT);
		}

		void CaptureDeviceInformation()
		{
			std::ostringstream text;
			if (!graphics || !graphics->device)
			{
				deviceInformation = "图形设备：不可用\n";
				return;
			}
			text << "图形设备：" << (graphics->driverType == D3D_DRIVER_TYPE_WARP ? "WARP" : "Hardware")
				<< "\nD3D Feature Level：" << FormatDiagnosticFeatureLevel(graphics->featureLevel) << "\n";
			DXGI_ADAPTER_DESC adapter{};
			const HRESULT descriptionResult = graphics->adapter ? graphics->adapter->GetDesc(&adapter) : E_NOINTERFACE;
			if (SUCCEEDED(descriptionResult))
			{
				char name[512]{};
				if (WideCharToMultiByte(CP_UTF8, 0, adapter.Description, -1, name, sizeof(name), nullptr, nullptr))
					text << "适配器：" << name << "\n";
				else text << "适配器名称：不可用\n";
				text << std::hex << std::uppercase << "VendorId=0x" << adapter.VendorId
					<< "  DeviceId=0x" << adapter.DeviceId << "  SubSysId=0x" << adapter.SubSysId
					<< "  Revision=0x" << adapter.Revision << std::dec << "\n"
					<< std::fixed << std::setprecision(1)
					<< "专用显存：" << adapter.DedicatedVideoMemory / (1024.0 * 1024.0) << " MiB"
					<< "  专用系统内存：" << adapter.DedicatedSystemMemory / (1024.0 * 1024.0) << " MiB"
					<< "  共享内存：" << adapter.SharedSystemMemory / (1024.0 * 1024.0) << " MiB\n";
			}
			else text << "适配器信息：不可用（HRESULT：" << FormatDiagnosticHResult(descriptionResult) << "）\n";
			LARGE_INTEGER version{};
			const HRESULT versionResult = graphics->adapter
				? graphics->adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &version) : E_NOINTERFACE;
			if (SUCCEEDED(versionResult))
				text << "用户态图形驱动（UMD）版本：" << HIWORD(version.HighPart) << "." << LOWORD(version.HighPart)
					<< "." << HIWORD(version.LowPart) << "." << LOWORD(version.LowPart) << "\n";
			else text << "用户态图形驱动（UMD）版本：不可用（HRESULT：" << FormatDiagnosticHResult(versionResult) << "）\n";
			deviceInformation = text.str();
		}

		static std::string FailureDetail(const char* stage, HRESULT result)
		{
			std::string detail = stage ? stage : "Presenter initialization";
			if (FAILED(result)) detail += " " + FormatDiagnosticHResult(result);
			return detail;
		}

		void FinishAttempt(TransparentPresentMode mode, bool success)
		{
			if (!success)
			{
				// 后续 ULW 失败不能覆盖引发降级的原始首选错误。
				if (options.preferredMode == mode || fallbackReport.lastAttemptFailure.empty())
					fallbackReport.lastAttemptFailure = FailureDetail(fallbackStage, fallbackResult);
				return;
			}
			fallbackStage = nullptr;
			fallbackResult = S_OK;
			fallbackReport.presentationWarning.clear();
			if (options.preferredMode && *options.preferredMode != mode)
			{
				fallbackReport.presentationWarning = std::string(TransparentPresentModeName(*options.preferredMode)) +
					" → " + TransparentPresentModeName(mode) + " (" + fallbackReport.lastAttemptFailure + ")";
			}
			else fallbackReport.lastAttemptFailure.clear();
		}

		void PublishInformation(bool refreshDevice, const char* state) noexcept
		{
			if (callbacks.fallbackChanged) callbacks.fallbackChanged(callbacks.informationContext, fallbackReport);
			if (!callbacks.informationChanged) return;
			try
			{
				// 设备枚举只在初始化/恢复发生；Resize 仅刷新真实交换链描述。
				if (refreshDevice) CaptureDeviceInformation();
				std::ostringstream text;
				text << "图形状态：" << state << "\n" << deviceInformation;
				DXGI_SWAP_CHAIN_DESC1 description{};
				const HRESULT result = swapChain ? swapChain->GetDesc1(&description) : E_NOINTERFACE;
				CanvasPresentationInfo info{ windowTarget.kind == TargetPresentationKind::OpaqueWindow, "不可用", "不可用" };
				if (IsUlwMode(activeMode) && !swapChain && renderer && renderer->backBufferTexture)
				{
					// ULW 不建交换链：最终目标是独立纹理，经 Staging 读回到 DIB 交给 UpdateLayeredWindow。
					D3D11_TEXTURE2D_DESC finalDescription{};
					renderer->backBufferTexture->GetDesc(&finalDescription);
					info.primary = "UpdateLayeredWindow";
					info.auxiliary = "由桌面透明画布承担";
					text << "最终目标：独立纹理 "
						<< finalDescription.Width << "×" << finalDescription.Height << " BGRA8\n读回模式："
						<< (options.enableUlwAsyncReadback && !ulwAsyncFused ? "异步" : "同步")
						<< "\nDWM 合成：" << (dwmComposing ? "开启" : "关闭") << "  刷新间隔：" << std::fixed
						<< std::setprecision(2) << ulwRefreshMs << " ms（来源：" << ulwRefreshSource << "）\n";
				}
				else if (SUCCEEDED(result))
				{
					info.primary = IsDirectCompositionMode(activeMode) ? "DirectComposition" :
						IsDwmBlurBehindMode(activeMode) ? "DwmBlurBehind" : TransparentPresentModeName(activeMode);
					if (windowTarget.auxiliary) info.auxiliary = "UpdateLayeredWindow";
					text << "交换链类型：" << (IsDirectCompositionMode(activeMode) ? "Composition" : "HWND")
						<< "\n" << FormatDiagnosticSwapChain(description, waitableSwapChain);
				}
				else text << "窗口呈现与交换链：不可用（HRESULT：" << FormatDiagnosticHResult(result) << "）\n";
				if (recoveryPending && FAILED(lastFailure)) text << "当前图形错误：HRESULT：" << FormatDiagnosticHResult(lastFailure) << "\n";
				callbacks.informationChanged(callbacks.informationContext, text.str(), info);
			}
			catch (...) {} // 信息展示失败不能改变绘图和恢复结果。
		}
		UlwDirtyRectPresenter primaryUlwPresenter;
		UlwDirtyRectPresenter selectionUlwPresenter;
		DirectCompositionPresenter directCompositionPresenter;
		DwmBlurBehindPresenter dwmBlurPresenter;

		bool environmentHandoff = false, environmentFrameSubmitted = false, environmentFrameOccluded = false;
		bool whiteboardLayerFailureLogged = false;

		const char* WhiteboardLogPrefix() const noexcept
		{
			static constexpr auto prefix = Inkeys::UI::Bar::FormatBarLogPrefix(
				Inkeys::UI::Bar::BarWorkspaceTrim::Whiteboard, Bridge::Workspace::Whiteboard);
			return windowTarget.kind == TargetPresentationKind::OpaqueWindow ? prefix.data() : "";
		}

		void LogTargetFailure(const char* stage, HRESULT result) const noexcept
		{
			if (windowTarget.kind == TargetPresentationKind::OpaqueWindow)
			{
				const auto text = Inkeys::UI::Bar::FormatWhiteboardBarFault(stage, static_cast<std::uint32_t>(result));
				DiagnosticOutput::Text(DiagnosticOutput::OutWarn, text.data());
			}
			else LogHResult(stage, result);
		}

		void ObserveLayerFailure(const char* stage, Layers::SubmitResult result, HRESULT hr) noexcept
		{
			if (windowTarget.kind != TargetPresentationKind::OpaqueWindow) return;
			if (result == Layers::SubmitResult::Accepted) whiteboardLayerFailureLogged = false;
			else if (FAILED(hr) && !whiteboardLayerFailureLogged)
			{
				// 普通拒收可以直接重试；这里仅记录实际返回的 HRESULT。
				whiteboardLayerFailureLogged = true;
				LogTargetFailure(stage, hr);
			}
		}

		bool ResetPresenters()
		{
			primaryUlwPresenter.Reset();
			selectionUlwPresenter.Reset();
			const bool retired = directCompositionPresenter.Reset();
			dwmBlurPresenter.Reset();
			presentFailureLogged = false;
			whiteboardLayerFailureLogged = false;
			presentSuccessLogged = false;
			lastLoggedOutputTarget = TransparentOutputTarget::PrimaryDrawpad;
			return retired;
		}

		HRESULT DeviceFailureOr(HRESULT fallback) const noexcept
		{
			if (graphics && graphics->device)
			{
				const HRESULT removed = graphics->device->GetDeviceRemovedReason();
				if (IsGraphicsDeviceLostError(removed)) return removed;
			}
			return fallback;
		}

		void RecordFallback(const char* stage, HRESULT result)
		{
			fallbackStage = stage;
			fallbackResult = result;
			LogTargetFailure(stage, result);
		}

		void SetFailure(HRESULT result) noexcept
		{
			scrollReceipt.valid = false;
			const bool firstFailure = !recoveryPending;
			lastFailure = DeviceFailureOr(result);
			recoveryPending = true;
			if (firstFailure)
			{
				if (windowTarget.kind == TargetPresentationKind::OpaqueWindow && FAILED(lastFailure))
					LogTargetFailure("Draw3 presenter runtime", lastFailure);
				try
				{
					if (options.preferredMode == activeMode || fallbackReport.lastAttemptFailure.empty())
						fallbackReport.lastAttemptFailure = FailureDetail(fallbackStage ? fallbackStage : "Presenter runtime", lastFailure);
				}
				catch (...) {} // 诊断分配失败不能影响设备恢复。
				PublishInformation(false, "等待恢复");
			}
		}

		bool ReleaseAttempt(bool releaseRenderer = true, bool preserveDeviceResources = false)
		{
			scrollReceipt.RecreateSurface();
			gpuIdleQuery.Reset(); // 查询属于旧设备，换设备后重新创建
			gpuIdleQueryIssued = false;
			const bool retired = ResetPresenters();
			sceneTarget.upperLayers.Invalidate();
			manualTiles = {};
			manualSpares = {};
			prepared = {};
			deferred = {};
			sceneTarget.upperLayers.workBudget = {};
			manualRetryBounds = {};
			ReleaseCleanCanvas();
			cleanLifetime = {};
			canvasNeedsFull = false;
			const bool retireHwndChain = (IsDwmBlurBehindMode(activeMode) || IsOpaqueHwndMode(activeMode)) && swapChain;
			if (renderer && releaseRenderer)
			{
				if (preserveDeviceResources) renderer->ReleaseSizeDependentResources();
				else renderer->ReleaseResources();
			}
			CloseFrameLatencyHandle();
			swapChain.Reset();
			// D3D11 可延迟销毁交换链，切换 HWND 输出前先提交其退休。
			if (retireHwndChain && graphics && graphics->context) graphics->context->Flush();
			waitableSwapChain = false;
			return retired;
		}

		bool ConfigureWindow(TransparentPresentMode mode)
		{
			if (windowTarget.kind == TargetPresentationKind::OpaqueWindow) return true; // S4a 建窗时已确定样式。
			return ApplyExternalWindowStyle(windowTarget.primary, callbacks,
				IsDirectCompositionMode(mode), IsUlwMode(mode));
		}

		HRESULT CreateSwapChainForMode(TransparentPresentMode mode, DXGI_SWAP_CHAIN_DESC1 description)
		{
			swapChain.Reset();
			HRESULT result = S_OK;
			if (IsDirectCompositionMode(mode))
			{
				result = graphics->factory->CreateSwapChainForComposition(graphics->device.Get(), &description, nullptr,
					swapChain.ReleaseAndGetAddressOf()); // DComp 使用无 HWND 的 composition swapchain。
				if (performance) performance->Initialization("swapchain_composition", 0, result, SUCCEEDED(result),
					description.Width, description.Height, description.SwapEffect, description.Flags);
				return SUCCEEDED(result) && swapChain ? S_OK : (FAILED(result) ? result : E_FAIL);
			}

			// 白板 HWND 的不透明合同和桌面玻璃的 alpha 合同由调用方的描述指定。
			LogSwapChainDescription(TransparentPresentModeName(mode), "CreateSwapChainForHwnd", description);
			result = graphics->factory->CreateSwapChainForHwnd(graphics->device.Get(), windowTarget.primary, &description, nullptr, nullptr,
				swapChain.ReleaseAndGetAddressOf());
			if (performance) performance->Initialization("swapchain_hwnd", 0, result, SUCCEEDED(result),
				description.Width, description.Height, description.SwapEffect, description.Flags);
			return SUCCEEDED(result) && swapChain ? S_OK : (FAILED(result) ? result : E_FAIL);
		}

		bool TryCreateWaitableSwapChain(TransparentPresentMode mode, const DXGI_SWAP_CHAIN_DESC1& baseDescription)
		{
			DXGI_SWAP_CHAIN_DESC1 waitableDescription = baseDescription;
			waitableDescription.Flags |= DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
			DiagnosticOutput::Line() << "Trying waitable swapchain in mode " << TransparentPresentModeName(mode) << "." << std::endl;
			HRESULT result = CreateSwapChainForMode(mode, waitableDescription);
			if (FAILED(result) || !swapChain)
			{
				LogHResult(SwapChainCreationStepName(mode, true), result);
				DiagnosticOutput::Line(DiagnosticOutput::OutWarn) << "Waitable swapchain creation failed; fallback to ordinary swapchain." << std::endl;
				swapChain.Reset();
				return false;
			}

			Microsoft::WRL::ComPtr<IDXGISwapChain2> swapChain2;
			swapChain2.Reset();
			result = swapChain.As(&swapChain2);
			if (FAILED(result) || !swapChain2)
			{
				LogHResult("IDXGISwapChain1::QueryInterface(IDXGISwapChain2)", result);
				DiagnosticOutput::Line(DiagnosticOutput::OutWarn) << "Waitable swapchain is not usable; fallback to ordinary swapchain." << std::endl;
				swapChain.Reset();
				return false;
			}

			result = swapChain2->SetMaximumFrameLatency(1);
			if (FAILED(result))
			{
				LogHResult("IDXGISwapChain2::SetMaximumFrameLatency(1)", result);
				DiagnosticOutput::Line(DiagnosticOutput::OutWarn) << "Waitable frame latency setup failed; fallback to ordinary swapchain." << std::endl;
				swapChain.Reset();
				return false;
			}

			// 调用方保证只在 DComp 且已启用等待时进入：取不到句柄就无法执行上限，视为 waitable 不可用，回退普通交换链（设备级上限）。
			const HANDLE waitHandle = swapChain2->GetFrameLatencyWaitableObject();
			if (!waitHandle)
			{
				DiagnosticOutput::Line(DiagnosticOutput::OutWarn) << "Waitable frame latency handle is unavailable; fallback to ordinary swapchain." << std::endl;
				swapChain.Reset();
				return false;
			}
			frameLatencyWaitHandle = waitHandle;
			frameLatencyGate.Enable();
			compositionRefreshMs = QueryCompositionRefreshMilliseconds();
			DiagnosticOutput::Line() << "[Draw3Diag][latency] waitable wait enabled refreshMs=" << compositionRefreshMs
				<< " timeoutMs=" << frameLatencyGate.TimeoutMs(frameLatencyTargetMs, compositionRefreshMs) << std::endl;

			waitableSwapChain = true;
			DiagnosticOutput::Line(DiagnosticOutput::OutInfo) << "Waitable swapchain enabled in mode " << TransparentPresentModeName(mode) << "." << std::endl;
			return true;
		}

		bool CreateSwapChain(TransparentPresentMode mode)
		{
			DXGI_SWAP_CHAIN_DESC1 description = {};
			description.Width = width;
			description.Height = height;
			description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
			description.SampleDesc.Count = 1;
			description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
			description.Scaling = DXGI_SCALING_STRETCH;
			description.AlphaMode = IsDirectCompositionMode(mode) ? DXGI_ALPHA_MODE_PREMULTIPLIED : DXGI_ALPHA_MODE_UNSPECIFIED;
			// 交换链类型由呈现方式硬性决定，没有用户偏好：DComp 只支持 FLIP；Win7 Aero 下 FLIP 链能创建且 Present 成功，
			// 但 DWM 模糊合成读不到其内容而黑屏，Win7Dwm 一律使用 SEQUENTIAL 单缓冲。
			if (mode == TransparentPresentMode::OpaqueHwndFlip) description.Scaling = DXGI_SCALING_NONE;
			if (windowTarget.kind == TargetPresentationKind::OpaqueWindow && mode != TransparentPresentMode::OpaqueWin7Sequential)
				description.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
			const bool sequential = IsDwmBlurBehindMode(mode) || mode == TransparentPresentMode::OpaqueWin7Sequential;
			description.SwapEffect = sequential ? DXGI_SWAP_EFFECT_SEQUENTIAL : DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
			description.BufferCount = sequential ? 1 : 2;

			// 仅 DComp 且启用等待时尝试帧延迟句柄；失败时退回普通链。
			// 关闭等待时不能保留 waitable 标志：该标志下 Present 不再受设备级帧延迟上限约束，不等待句柄提交会无界堆积
			// （实测可见延迟 400→1840 ms 随笔画增长）；普通 FLIP 链由 SetMaximumFrameLatency(1) 在 Present 内限流。
			HRESULT result = S_OK;
			if (IsDirectCompositionMode(mode) && !frameLatencyGate.Tripped() && !options.enableWaitableWait)
				DiagnosticOutput::Line() << "[Draw3Diag][latency] waitable disabled by setting; using ordinary swapchain." << std::endl;
			if (!IsDirectCompositionMode(mode) || frameLatencyGate.Tripped() || !options.enableWaitableWait ||
				!TryCreateWaitableSwapChain(mode, description))
				result = CreateSwapChainForMode(mode, description);
			if (FAILED(result) || !swapChain)
			{
				RecordFallback(SwapChainCreationStepName(mode, false), result);
				return false;
			}
			DXGI_SWAP_CHAIN_DESC1 actual{};
			const HRESULT descResult = swapChain->GetDesc1(&actual);
			if (FAILED(descResult) || actual.SwapEffect != description.SwapEffect)
			{
				RecordFallback("GetDesc1", FAILED(descResult) ? descResult : E_UNEXPECTED);
				return false;
			}
			LogSwapChainDescription(TransparentPresentModeName(mode), "Created", actual);
			return true;
		}

		bool UpdateWin7Dwm()
		{
			const char* stage = "Win7Dwm HWND";
			const HRESULT result = dwmBlurPresenter.Update(stage);
			if (FAILED(result)) RecordFallback(stage, result);
			return SUCCEEDED(result);
		}

		bool InitializePresenter()
		{
			primaryUlwPresenter.diagnosticRole = "Drawpad";
			primaryUlwPresenter.applyPrimaryHitUnderlay = true;
			selectionUlwPresenter.diagnosticRole = "DrawpadPresentation";
			selectionUlwPresenter.applyPrimaryHitUnderlay = false;
			bool primaryInitialized = false;
			switch (activeMode)
			{
			case TransparentPresentMode::UlwDirtyRect:
				primaryInitialized = primaryUlwPresenter.Initialize(windowTarget.primary,
					graphics->device.Get(), graphics->context.Get(), width, height); break;
			case TransparentPresentMode::DirectCompositionVisualTree:
				fallbackResult = directCompositionPresenter.Initialize(windowTarget.primary,
					graphics->dxgiDevice.Get(), swapChain.Get(), fallbackStage);
				primaryInitialized = SUCCEEDED(fallbackResult);
				if (!primaryInitialized) LogTargetFailure(fallbackStage, fallbackResult);
				break;
			case TransparentPresentMode::OpaqueHwndFlip:
			case TransparentPresentMode::OpaqueWin7Sequential:
				return true; // DXGI 已直接绑定白板，不需要透明客户区或辅助 ULW。
			case TransparentPresentMode::DwmBlurBehind:
				dwmBlurPresenter.window = windowTarget.primary;
				primaryInitialized = UpdateWin7Dwm(); break;
			default:
				return false;
			}
			if (!primaryInitialized) return false;
			// ULW 主窗自身承担选择态，辅助前置窗不建 presenter（HWND 仍在窗口链中，保持隐藏）。
			if (!windowTarget.auxiliary || (!PresentModeUsesAuxiliarySelection(activeMode) && !options.initializeAuxiliaryForUlw)) return true;
			// 辅助窗保留固定样式/设备借用，像素在真正需要辅助 Present 时才建立。
			if (selectionUlwPresenter.Initialize(windowTarget.auxiliary,
				graphics->device.Get(), graphics->context.Get(), width, height, false)) return true;
			fallbackStage = "DrawpadPresentation ULW initialization";
			fallbackResult = DeviceFailureOr(S_OK); // 初始化只返回 bool；没有设备错误时只显示失败步骤。
			return false;
		}

		bool TryInitialize(TransparentPresentMode mode,
			Shutdown::FailedCleanupSignal releaseSignal = {},
			Shutdown::FailedCleanupSignal terminalOuterSignal = {}, bool preserveDeviceResources = false)
		{
			const auto start = performance ? performance->Clock() : 0;
			const bool succeeded = TryInitializeCore(mode, releaseSignal, terminalOuterSignal, preserveDeviceResources);
			if (performance)
			{
				performance->Initialization("presenter_attempt", start, succeeded ? S_OK : E_FAIL, succeeded,
					static_cast<uint32_t>(mode), width, height);
				if (succeeded) performance->CapturePresenter(static_cast<uint32_t>(activeMode), width, height);
			}
			return succeeded;
		}

		bool TryInitializeCore(TransparentPresentMode mode, Shutdown::FailedCleanupSignal releaseSignal,
			Shutdown::FailedCleanupSignal terminalOuterSignal, bool preserveDeviceResources)
		{
			fallbackStage = nullptr;
			fallbackResult = S_OK;
			const auto beginFailure = [&]() noexcept
			{
				const ULONGLONG deadline = releaseSignal.BeginKnownFailure();
				terminalOuterSignal.BeginKnownFailure(deadline);
			};
			if (!ReleaseAttempt(true, preserveDeviceResources))
			{
				beginFailure();
				return false; // 旧 DComp 未退休前禁止任何后续模式初始化。
			}
			// 能力检查在改动窗口样式之前完成，Basic 和不透明着色直接走 ULW。
			if (IsDwmBlurBehindMode(mode))
			{
				const char* stage = nullptr;
				const HRESULT hr = CheckWin7Dwm(stage);
				if (FAILED(hr))
				{
					beginFailure();
					RecordFallback(stage, hr);
					return false;
				}
			}
			else if (!IsDirectCompositionMode(mode) && !IsUlwMode(mode) && !IsOpaqueHwndMode(mode))
			{
				beginFailure();
				DiagnosticOutput::Line(DiagnosticOutput::OutWarn) << "Transparent present mode " << TransparentPresentModeName(mode)
					<< " is disabled." << std::endl;
				return false;
			}
			// Win7 无 DComp 时直接尝试 ULW，避免先改动主 HWND 的创建期样式合同。
			if (IsDirectCompositionMode(mode))
			{
				const char* stage = nullptr;
				const HRESULT hr = CheckDirectCompositionApi(stage);
				if (FAILED(hr))
				{
					beginFailure();
					RecordFallback(stage, hr);
					return false;
				}
			}
			activeMode = mode;
			DiagnosticOutput::Line() << "Trying transparent present mode: " << TransparentPresentModeName(mode) << std::endl;
			if (!ConfigureWindow(mode))
			{
				const DWORD initializeError = GetLastError();
				beginFailure();
				RecordFallback("ConfigureWindow", initializeError ? HRESULT_FROM_WIN32(initializeError) : E_FAIL);
				DiagnosticOutput::Line line(DiagnosticOutput::OutWarn);
				if (windowTarget.kind == TargetPresentationKind::OpaqueWindow) line << WhiteboardLogPrefix() << ' ';
				line << "ConfigureWindow failed in mode " << TransparentPresentModeName(mode)
					<< " exStyle=0x" << std::hex
					<< static_cast<unsigned long>(GetWindowLongPtrW(windowTarget.primary, GWL_EXSTYLE))
					<< std::dec << " lastError=" << initializeError << std::endl;
				return false;
			}
			// ULW 不建交换链（design §4）：Draw3 直接画到独立纹理，renderer 走离屏分支；ULW 从不 Present，交换链只会闲置一张缓冲。
			if (!IsUlwMode(mode) && !CreateSwapChain(mode))
			{
				const DWORD initializeError = GetLastError();
				beginFailure();
				DiagnosticOutput::Line line(DiagnosticOutput::OutWarn);
				if (windowTarget.kind == TargetPresentationKind::OpaqueWindow) line << WhiteboardLogPrefix() << ' ';
				line << "CreateSwapChain failed in mode " << TransparentPresentModeName(mode)
					<< " lastError=" << initializeError << std::endl;
				return false;
			}
			// DComp 输出实际 swapchain 描述，包含普通回退的 flags/effect/size。
			if (swapChain)
				LogSwapChainRuntimeDescription(TransparentPresentModeName(mode),
					swapChain.Get(), "Draw3 created");
			else
				DiagnosticOutput::Line() << "Draw3 created " << TransparentPresentModeName(mode)
					<< " without swapchain: final target is an offscreen texture " << width << "x" << height << "." << std::endl;

			// 传递实际创建后端，不用适配器名称或 vendor 猜测 WARP。
			// 换 HWND 仍用同一个 D3D 设备；只重建尺寸相关纹理，保留着色器与管线。
			const bool rendererReady = preserveDeviceResources
				? renderer->CreateSizeDependentResources(swapChain.Get(), width, height)
				: renderer->Init(graphics->device.Get(), graphics->context.Get(), swapChain.Get(), width, height,
					graphics->driverType, options.enableZhaoxinCompatibility, options.forceCompatibleUpload);
			if (!rendererReady)
			{
				const DWORD initializeError = GetLastError();
				beginFailure();
				fallbackStage = "InkRenderer initialization";
				fallbackResult = DeviceFailureOr(S_OK);
				DiagnosticOutput::Line line(DiagnosticOutput::OutWarn);
				if (windowTarget.kind == TargetPresentationKind::OpaqueWindow) line << WhiteboardLogPrefix() << ' ';
				line << "Renderer initialization failed in mode " << TransparentPresentModeName(mode)
					<< " lastError=" << initializeError << std::endl;
				return false;
			}
			if (!InitializePresenter())
			{
				const DWORD initializeError = GetLastError();
				beginFailure();
				DiagnosticOutput::Line line(DiagnosticOutput::OutWarn);
				if (windowTarget.kind == TargetPresentationKind::OpaqueWindow) line << WhiteboardLogPrefix() << ' ';
				line << "Presenter initialization failed in mode " << TransparentPresentModeName(mode)
					<< " lastError=" << initializeError << std::endl;
				return false;
			}
			DiagnosticOutput::Line(DiagnosticOutput::OutInfo) << "Active transparent present mode: " << TransparentPresentModeName(mode)
				<< " ulwAlignSetting=" << options.enableUlwCompositionAlign << " dcompAlignSetting=" << options.enableDcompCompositionAlign << " win7DwmAlignSetting=" << options.enableWin7DwmCompositionAlign << std::endl;
			RefreshUlwCompositionState("initialize");
			return true;
		}

		HRESULT PresentSwapChain(std::span<const RECT> dirtyRects, bool presentFull, UINT& dirtyRectCount,
			DCompScrollRect* scroll, DCompPresentDiagnostics* diagnostics, const std::function<void()>& commitLayers)
		{
			if (!swapChain) return E_FAIL;
			if (!presentFull && dirtyRects.empty())
			{
				if (commitLayers) commitLayers();
				return S_OK;
			}
			const auto parameters = MakeSwapChainPresentParameters(dirtyRects, presentFull, scroll);
			// 帧循环外的呈现（清屏、整帧等）没有令牌时先补等一次，不绕过排队上限；超时照常 Present。
			if (frameLatencyWaitHandle && frameLatencyGate.NeedsWaitBeforePresent())
			{
				const bool gpuIdle = PreviousFrameGpuIdle();
				const FrameLatencyWaitResult waited = WaitFrameLatency(FrameLatencyTimeoutPolicy::Neutral);
				presentLatencyWait.waitedMs += waited.waitedMs;
				if (gpuIdle) presentLatencyWait.pacingWaitMs += waited.waitedMs;
				if (waited.outcome == FrameLatencyWaitOutcome::Signaled)
					presentLatencyWait.state = FrameLatencyWaitState::Signaled;
				else if (waited.outcome == FrameLatencyWaitOutcome::TimedOut)
				{
					presentLatencyWait.state = FrameLatencyWaitState::TimedOut;
					presentLatencyWait.timedOut = true;
				}
			}
			dirtyRectCount = presentFull ? 1u : parameters.DirtyRectsCount;
			if (diagnostics)
			{
				diagnostics->scrolled = parameters.pScrollRect != nullptr;
				diagnostics->dirtyCount = parameters.DirtyRectsCount;
				diagnostics->dirtyArea = 0;
				for (const RECT& rect : dirtyRects)
					diagnostics->dirtyArea += static_cast<std::uint64_t>(rect.right - rect.left) * (rect.bottom - rect.top);
				if (presentFull) diagnostics->dirtyArea = static_cast<std::uint64_t>(width) * height;
			}
			if (sceneTarget.upperLayers.diagnostics.enabled) ++sceneTarget.upperLayers.diagnostics.presents;
			const bool traceManual = sceneTarget.upperLayers.whiteboardPacing.enabled && !IsDirectCompositionMode(activeMode);
			const double beginMs = traceManual ? QpcMilliseconds() : 0.0;
			const HRESULT result = PerformanceGraphicsCall(performance, PerformanceGraphicsOperation::Present,
				PerformanceGraphicsRole::BackBuffer, "dcomp_swapchain_present1", [&] {
					PerformanceGraphicsArguments arguments{};
					arguments.resource = renderer ? renderer->backBufferTexture.Get() : nullptr;
					arguments.pass = PerformanceGraphicsPass::Present;
					return arguments;
				}, [&] { return swapChain->Present1(0, 0, &parameters); });
			if (traceManual) manualPresentMs = QpcMilliseconds() - beginMs;
			// 同一批上层须紧跟 Present1，先于 GPU 查询及输出交接的 DwmFlush。
			if (SUCCEEDED(result) && commitLayers) commitLayers();
			if (performance) performance->PresentApiResult(result);
			// 只有实际调用且成功的 Present1 才消耗令牌；上面的空矩形早退不算。
			frameLatencyGate.OnPresentCalled(result == S_OK);
			if (result == S_OK && IsDirectCompositionMode(activeMode)) IssueGpuIdleQuery();
			return result;
		}

		// Present1 之后插入事件查询：下一次 waitable 等待前查询是否已完成，区分“等 GPU”与“等显示节拍”。
		// 创建失败时不插入，之后的等待按显示节拍处理（与引入查询前的口径一致）。
		void IssueGpuIdleQuery() noexcept
		{
			if (!graphics || !graphics->device || !graphics->context) return;
			if (!gpuIdleQuery)
			{
				const D3D11_QUERY_DESC description = { D3D11_QUERY_EVENT, 0 };
				if (FAILED(graphics->device->CreateQuery(&description, gpuIdleQuery.GetAddressOf()))) return;
			}
			graphics->context->End(gpuIdleQuery.Get());
			gpuIdleQueryIssued = true;
		}

		// 不等待、不 Flush：上一次 Present1 之前提交的 GPU 工作是否已全部完成。
		// 只有 S_FALSE（查询尚未完成）算“忙”；设备移除等错误按空闲处理，避免熔断判据被永久视为 GPU 忙而失效。
		// allowFlush 仅用于超时后的熔断判定（低频）：允许 GetData 提交仍在命令缓冲中的查询；每帧的节奏统计保持不提交。
		bool PreviousFrameGpuIdle(bool allowFlush = false) noexcept
		{
			if (!gpuIdleQueryIssued || !gpuIdleQuery || !graphics || !graphics->context) return true;
			return graphics->context->GetData(gpuIdleQuery.Get(), nullptr, 0,
				allowFlush ? 0u : static_cast<UINT>(D3D11_ASYNC_GETDATA_DONOTFLUSH)) != S_FALSE;
		}
	};

	TransparentPresentationController::TransparentPresentationController()
		: impl_(std::make_unique<Impl>())
	{
	}

	void TransparentPresentationController::SetPerformanceSession(PerformanceSession* session) noexcept
	{
		impl_->performance = session;
		impl_->primaryUlwPresenter.performanceSession = session;
		impl_->selectionUlwPresenter.performanceSession = session;
	}

	TransparentPresentationController::~TransparentPresentationController() = default;

	TransparentPresentationController::TransparentPresentationController(TransparentPresentationController&&) noexcept = default;
	TransparentPresentationController& TransparentPresentationController::operator=(TransparentPresentationController&&) noexcept = default;

	PresentationTarget& TransparentPresentationController::SceneTarget() noexcept
	{
		return impl_->sceneTarget;
	}

	const CommittedLayer& TransparentPresentationController::CommittedLayerTiles(LayerKind kind) const noexcept
	{
		return impl_->sceneTarget.upperLayers.Committed(kind);
	}

	void TransparentPresentationController::UpdateLayerDiagnostics(bool enabled, double nowMs)
	{
		auto& d = impl_->sceneTarget.upperLayers.diagnostics;
		// 渲染器计数单调累计；渲染器换绑后计数从零开始，基线随之归零。
		const DrawObjectCounters objects = impl_->renderer ? impl_->renderer->DrawObjects() : DrawObjectCounters{};
		auto& base = impl_->drawObjectsAtReport;
		if (objects.d2dTargetBitmaps < base.d2dTargetBitmaps || objects.renderTargetViews < base.renderTargetViews) base = {};
		if (d.enabled && (!enabled || nowMs - impl_->layerReportMs >= 1000.0))
		{
			DiagnosticOutput::Line() << "[Draw3Diag][layers] created=" << d.created << " grown=" << d.grown
				<< " released=" << d.released << " cleanCreated=" << d.cleanCreated << " cleanReleased=" << d.cleanReleased
				<< " surfacesCreated=" << d.surfacesCreated << " surfacesReused=" << d.surfacesReused << " scratchCreated=" << d.scratchCreated
				<< " present1=" << d.presents << " commit=" << d.commits << " sleepFrames=" << d.sleepFrames
				<< " upperMaxDelayMs=" << d.maxDelayMs << " activityWakes=" << d.activityWakes << " controlWakes[general,command,layer]="
				<< d.controlWakes[0] << ',' << d.controlWakes[1] << ',' << d.controlWakes[2] << " tileCostMs[<=1,<=2,<=4,<=8,>8]="
				<< d.unitCost[0] << ',' << d.unitCost[1] << ',' << d.unitCost[2] << ',' << d.unitCost[3] << ',' << d.unitCost[4]
				<< " wholeBatchMs[<=1,<=2,<=4,<=8,>8]=" << d.batchCost[0] << ',' << d.batchCost[1] << ','
				<< d.batchCost[2] << ',' << d.batchCost[3] << ',' << d.batchCost[4]
				<< " d2dTargets=" << objects.d2dTargetBitmaps - base.d2dTargetBitmaps << " rtvs=" << objects.renderTargetViews - base.renderTargetViews << std::endl;
			d = {};
			impl_->drawObjectsAtReport = objects;
		}
		if (!d.enabled)
		{
			impl_->layerReportMs = nowMs;
			impl_->drawObjectsAtReport = objects;
		}
		d.enabled = enabled;
	}

	void TransparentPresentationController::ReportWhiteboardPacing(double nowMs, bool flush) noexcept
	{
		auto& pacing = impl_->sceneTarget.upperLayers.whiteboardPacing;
		if (!pacing.enabled) return;
		if (!pacing.reportStartMs) pacing.reportStartMs = nowMs;
		if (!flush && nowMs - pacing.reportStartMs < 1000.0) return;
		const auto window = std::exchange(pacing.window, {});
		const double reportStartMs = pacing.reportStartMs;
		pacing.reportStartMs = nowMs;
		if (!(window.canvas || window.accepted || window.deferred || window.empty || window.rejected ||
			window.deadlineSamples || window.workAttempts || window.manualSubmits)) return;

		const auto& b = window.worstUi;
		const auto& ink = window.worstInkUi;
		DiagnosticOutput::Line(DiagnosticOutput::OutInfo)
			<< "[WhiteboardPacing] target=" << impl_->windowTarget.generation
			<< " mode=" << TransparentPresentModeName(impl_->activeMode)
			<< " uiFps=" << pacing.uiFps << " canvasFps=" << pacing.canvasFps
			<< " deferred=" << window.deferred << " normal=" << window.normal
			<< " guarantee=" << window.guarantee << " withdrawal=" << window.withdrawal
			<< " rejected=" << window.rejected << " empty=" << window.empty
			<< " ui=" << window.accepted << " mixed=" << window.withCanvas << " canvas=" << window.canvas
			<< " manualSubmits=" << window.manualSubmits << " manualCursorOnly=" << window.manualCursorOnly
			<< " manualWithControls=" << window.manualWithControls
			<< " totalManualDamagePx=" << window.totalManualDamagePx << " maxManualDamagePx=" << window.maxManualDamagePx
			<< " totalManualComposeMs=" << window.totalManualComposeMs << " maxManualComposeMs=" << window.maxManualComposeMs
			<< " totalManualPresentMs=" << window.totalManualPresentMs << " maxManualPresentMs=" << window.maxManualPresentMs
			<< " maxUiGapMs=" << b.gapMs << " maxAdmissionDelayMs=" << window.admissionMs
			<< " maxPrepareMs=" << window.prepareMs << " maxSubmitDelayMs=" << window.submitMs
			<< " maxCanvasGapMs=" << window.canvasGaps.MaxMs()
			<< " contactToFirstCanvasMs=" << window.firstCanvasLags.MaxMs()
			<< " deadlineWakeSamples=" << window.deadlineSamples << " maxDeadlineLateMs=" << window.deadlineLateMs
			<< " planSamples=" << window.planSamples << " totalPlanMs=" << window.planMs
			<< " maxPlanMs=" << window.maxPlanMs
			<< " workAttempts=" << window.workAttempts << " totalWorkMs=" << window.workMs
			<< " maxCandidateWorkMs=" << window.maxCandidateWorkMs
			<< " tileRasterSamples=" << window.tileRasterSamples << " totalRasterMs=" << window.rasterMs
			<< " maxCandidateRasterMs=" << window.maxCandidateRasterMs << " maxTileRasterMs=" << window.maxTileRasterMs
			<< " inkUiGapSamples=" << window.inkUiGaps.Count() << " maxInkUiGapMs=" << window.inkUiGaps.MaxMs()
			<< " inkUiGapP95Ms=" << window.inkUiGaps.PercentileMs(95) << " inkUiGapP99Ms=" << window.inkUiGaps.PercentileMs(99)
			<< " canvasGapSamples=" << window.canvasGaps.Count()
			<< " canvasGapP95Ms=" << window.canvasGaps.PercentileMs(95) << " canvasGapP99Ms=" << window.canvasGaps.PercentileMs(99)
			<< " firstCanvasLagSamples=" << window.firstCanvasLags.Count()
			<< " firstCanvasLagP95Ms=" << window.firstCanvasLags.PercentileMs(95)
			<< " firstCanvasLagP99Ms=" << window.firstCanvasLags.PercentileMs(99)
			<< " worstUiRevision=" << b.revision
			<< " dueOffsetMs=" << (b.revision ? b.dueMs - reportStartMs : 0.0)
			<< " startedOffsetMs=" << (b.revision ? b.startedMs - reportStartMs : 0.0)
			<< " readyOffsetMs=" << (b.revision ? b.readyMs - reportStartMs : 0.0)
			<< " acceptedOffsetMs=" << (b.revision ? b.presentedMs - reportStartMs : 0.0)
			<< " batchDeferred=" << b.deferred
			<< " batchGuarantee=" << b.guarantee << " batchWithdrawal=" << b.withdrawal
			<< " batchMixed=" << b.withCanvas << " estimatedTiles=" << b.estimated
			<< " paintedTiles=" << b.painted << " batchWorkAttempts=" << b.workAttempts
			<< " batchPlanMs=" << b.planMs << " batchWorkMs=" << b.workMs
			<< " batchRasterMs=" << b.rasterMs << " batchMaxTileRasterMs=" << b.maxTileRasterMs
			<< " worstInkUiRevision=" << ink.revision
			<< " inkBatchAdmissionMs=" << (ink.startedMs - ink.dueMs)
			<< " inkBatchPlanMs=" << ink.planMs << " inkBatchWorkMs=" << ink.workMs
			<< " inkBatchRasterMs=" << ink.rasterMs << " inkBatchMaxTileRasterMs=" << ink.maxTileRasterMs
			<< " inkBatchSubmitMs=" << (ink.presentedMs - ink.readyMs) << std::endl;
	}

	void TransparentPresentationController::SetLayerPainter(LayerPainter painter, std::function<void(HRESULT)> shapeDrawEnded)
	{
		CancelPreparedLayerWork(LayerKind::ShapeEditor);
		impl_->layerPainter = std::move(painter);
		impl_->shapeDrawEnded = std::move(shapeDrawEnded);
	}

	void TransparentPresentationController::SetControlsCaptureForTest(WhiteboardControlsTestProbe* probe) noexcept
	{
		impl_->captureProbe = probe;
	}

	void TransparentPresentationController::RejectNextControlsCommitForTest() noexcept
	{
		impl_->rejectControlsCommit = true;
	}

	void TransparentPresentationController::SetControlsPainter(LayerPainter painter, std::function<bool(PresentationLayer&)> beginBatch,
		std::function<void(size_t, HRESULT)> drawEnded, std::function<void()> rejectBatch)
	{
		CancelPreparedLayerWork(LayerKind::Controls);
		if (!painter && impl_->controlsPainter)
		{
			// T0 到 T5b 仅保留已受理像素。取消预绘本身不会撤回 layer.tiles 的候选损伤或末帧。
			auto& table = impl_->sceneTarget.upperLayers;
			auto& slot = table.layers[static_cast<size_t>(LayerKind::Controls)];
			if (slot)
			{
				const auto& displayed = table.Committed(LayerKind::Controls);
				slot->advanceRequested = slot->withdrawingHit = false;
				slot->clock = {};
				slot->sleep = {};
				slot->candidateRevision = slot->committedRevision = displayed.revision;
				if (displayed.tiles.size() <= slot->tiles.capacity()) slot->tiles = displayed.tiles;
				else slot->tiles.clear();
				for (auto& tile : slot->tiles) tile.capacityFloor = tile.capacity;
			}
			impl_->controlsDetached = true;
			impl_->captureProbe = nullptr;
			impl_->rejectControlsCommit = false;
		}
		if (painter && impl_->controlsDetached)
		{
			// 重新绑定从干净候选开始，尤其不要把冻结期临时设置的容量下限带给翻页块。
			auto& slot = impl_->sceneTarget.upperLayers.layers[static_cast<size_t>(LayerKind::Controls)];
			if (slot) slot->tiles.clear();
			impl_->controlsDetached = false;
		}
		impl_->controlsPainter = std::move(painter);
		impl_->beginControlsBatch = std::move(beginBatch);
		impl_->controlsDrawEnded = std::move(drawEnded);
		impl_->controlsRejected = std::move(rejectBatch);
	}

	void TransparentPresentationController::SetCursorTilePainter(CursorTilePainter painter)
	{
		CancelPreparedLayerWork(LayerKind::Cursor);
		impl_->cursorTilePainter = std::move(painter);
	}

	void TransparentPresentationController::UpdateLayerSleepFrames(bool debugEnabled, bool cursorDue, bool editorDue, bool controlsDue) noexcept
	{
		std::array<bool, Layers::order.size()> prepared{};
		for (size_t i = 0; i < prepared.size(); ++i) prepared[i] = impl_->prepared[i].ready;
		auto& table = impl_->sceneTarget.upperLayers;
		const bool hidden = impl_->requestedOutputTarget == TransparentOutputTarget::SelectionUlw;
		if (impl_->controlsDetached) prepared[static_cast<size_t>(LayerKind::Controls)] = true;
		table.UpdateSleepFrames(debugEnabled, hidden, cursorDue, editorDue, prepared, controlsDue);
		// 调用方随后才判定本轮上层是否变化：先按末帧解析容量（收缩本身是变化），
		// 没有块变化的末帧（关闭调试框时）不提交，在这里推进锁存，层随之停止唤醒。
		if (SUCCEEDED(ResolveTileCapacities(table, impl_->MaxLayerExtent()))) table.SettleUnchanged(hidden);
	}

	bool TransparentPresentationController::HasPendingLayerFinalFrame() const noexcept
	{
		return impl_->sceneTarget.upperLayers.HasPendingFinalFrame();
	}

	bool TransparentPresentationController::DCompLayerChanges() const noexcept
	{
		return IsDirectCompositionMode(impl_->activeMode) && impl_->sceneTarget.upperLayers.HasChanges(
			impl_->requestedOutputTarget == TransparentOutputTarget::SelectionUlw);
	}

	std::uint64_t TransparentPresentationController::LayerCommitCount() const noexcept
	{
		return impl_->directCompositionPresenter.commitCount;
	}

	bool TransparentPresentationController::PrepareManualCanvas(bool selection, bool& fullFrame)
	{
		auto& p = *impl_;
		if (IsDirectCompositionMode(p.activeMode)) return true;
		const bool board = p.IsWhiteboardTarget();
		p.manualSelection = !board && (selection || p.requestedOutputTarget == TransparentOutputTarget::SelectionUlw);
		if (!board && !p.cleanCanvas && !p.sceneTarget.upperLayers.HasTiles())
		{
			fullFrame |= p.canvasNeedsFull;
			return true;
		}
		const HRESULT capacity = ResolveTileCapacities(p.sceneTarget.upperLayers, p.MaxLayerExtent());
		if (FAILED(capacity)) { MarkRuntimeFailure(capacity); return false; }
		const bool needed = p.cleanLifetime.Needed(p.cleanCanvas.Get() != nullptr, board, p.manualSelection,
			p.sceneTarget.upperLayers.HasVisibleTiles({0, 0, LONG(p.width), LONG(p.height)}), GetTickCount64());
		if (!needed)
		{
			// 选择态首帧直接在输出重建，上层旧位置不能进入辅助窗读回。
			p.canvasNeedsFull |= p.cleanCanvas && (p.manualSelection || p.sceneTarget.upperLayers.HasChanges(false) ||
				!IsRectEmpty(&p.manualRetryBounds));
			fullFrame |= p.canvasNeedsFull;
			p.ReleaseCleanCanvas();
			p.cleanLifetime.hiddenSince.reset();
			return true;
		}
		if (!p.cleanCanvas)
		{
			D3D11_TEXTURE2D_DESC desc{};
			p.renderer->backBufferTexture->GetDesc(&desc);
			desc.BindFlags = D3D11_BIND_RENDER_TARGET;
			desc.MiscFlags = 0;
			HRESULT hr = p.graphics->device->CreateTexture2D(&desc, nullptr, p.cleanCanvas.GetAddressOf());
			if (SUCCEEDED(hr)) hr = p.graphics->device->CreateRenderTargetView(p.cleanCanvas.Get(), nullptr,
				p.cleanCanvasView.GetAddressOf());
			if (FAILED(hr))
			{
				p.cleanCanvas.Reset();
				MarkRuntimeFailure(hr);
				return false;
			}
			if (p.sceneTarget.upperLayers.diagnostics.enabled) ++p.sceneTarget.upperLayers.diagnostics.cleanCreated;
			p.cleanInitialized = false;
			p.canvasNeedsFull = true;
		}
		fullFrame |= p.canvasNeedsFull;
		return true;
	}

	std::optional<double> TransparentPresentationController::CleanCanvasReleaseWait(std::uint64_t now) const noexcept
	{
		const auto since = impl_->cleanLifetime.hiddenSince;
		if (!since) return std::nullopt;
		const auto elapsed = now - *since;
		constexpr auto grace = Layers::CleanCanvasLifetime::hiddenGraceMs;
		return double(elapsed > grace ? 0 : grace + 1 - elapsed);
	}

	bool TransparentPresentationController::ManualLayerChanges() const noexcept
	{
		if (IsDirectCompositionMode(impl_->activeMode)) return false;
		if (!IsRectEmpty(&impl_->manualRetryBounds)) return true;
		const auto& table = impl_->sceneTarget.upperLayers;
		if (!table.HasChanges(impl_->manualSelection)) return false;
		Layers::ManualDamage damage{{0, 0, LONG(impl_->width), LONG(impl_->height)}};
		// 调度预检时尚无本轮光栅结果，沿用整块可见性判定。
		table.AddChangedBounds(damage, impl_->manualSelection, [](size_t, size_t) { return false; });
		return damage.count != 0;
	}

	void TransparentPresentationController::RecordManualCanvasDraw(bool drawn) noexcept
	{
		impl_->cleanInitialized = drawn;
		if (!drawn) impl_->canvasNeedsFull = true;
	}

	bool TransparentPresentationController::SwapManualCanvasTarget() noexcept
	{
		auto& p = *impl_;
		if (!p.cleanCanvas) return false;
		// 现有墨迹、占位与瞬态绘制直接落到 cleanCanvas；调用作用域结束即归还真实输出。
		p.renderer->backBufferTexture.Swap(p.cleanCanvas);
		p.renderer->backBufferRTV.Swap(p.cleanCanvasView);
		return true;
	}

	bool TransparentPresentationController::HasPreparedLayerWork(LayerKind kind) const noexcept
	{
		return impl_->prepared[static_cast<size_t>(kind)].ready;
	}

	void TransparentPresentationController::CancelPreparedLayerWork(LayerKind kind) noexcept
	{
		const auto i = static_cast<size_t>(kind);
		// 未提交的候选从未上屏，取消（顺延、撤销）时还回备用槽，下一轮可继续复用。
		auto& prepared = impl_->prepared[i];
		if (kind == LayerKind::Controls) impl_->sceneTarget.upperLayers.whiteboardPacing.pending = {};
		auto& tree = impl_->directCompositionPresenter;
		auto& tiles = tree.upper[i].tiles;
		const auto& table = impl_->sceneTarget.upperLayers;
		for (size_t j = 0; j < prepared.dcomp.size(); ++j)
		{
			auto& candidate = prepared.dcomp[j];
			if (!candidate.surface) continue;
			const auto id = candidate.surfaceId, raster = candidate.content.revision;
			if (j < tiles.size() && !tiles[j].spare) candidate.SwapSpare(tiles[j]);
			if (table.layers[i] && j < table.layers[i]->tiles.size() && TraceBarRaster(kind, j, table.layers[i]->tiles[j]))
				tree.ReportBarSurface(candidate.surface ? "cancelDrop" : "cancelSpare", id, raster, table.Committed(kind).revision, false);
		}
		for (size_t j = 0; j < prepared.manual.size(); ++j)
			if (auto* spare = impl_->ManualSpare(i, j); spare && prepared.manual[j].texture && !spare->texture)
				*spare = std::move(prepared.manual[j]);
		impl_->prepared[i] = {};
		impl_->deferred[i] = false;
		impl_->sceneTarget.upperLayers.workBudget[i].CancelDeferral();
	}

	void TransparentPresentationController::PrepareLayerWork(double deadlineMs, double canvasReserveMs, bool canvasFrame, bool deferControls)
	{
		auto& p = *impl_;
		auto& table = p.sceneTarget.upperLayers;
		p.deferred = {};
		p.DropInvalidFrozenTiles();
		const HRESULT hr = ResolveTileCapacities(table, impl_->MaxLayerExtent());
		if (FAILED(hr)) { MarkRuntimeFailure(hr); return; }
		const bool hidden = p.requestedOutputTarget == TransparentOutputTarget::SelectionUlw ||
			(!IsDirectCompositionMode(p.activeMode) && p.manualSelection);
		for (auto kind : Layers::order)
		{
			const auto i = static_cast<size_t>(kind);
			if (!table.LayerChanged(i, hidden)) { CancelPreparedLayerWork(kind); continue; }
			if (hidden || (kind == LayerKind::Cursor && canvasFrame && !p.prepared[i].ready))
			{
				// 接触帧的最新光标在 Present 内光栅，耗时由画布预留承担。
				CancelPreparedLayerWork(kind);
				// 隐藏时不开批次：推进需求随之作废，否则层一直判定变化而不休眠。
				// 宿主登记批次后要等受理才结束登记（staged）并按自身期限重排；若只清信号，层已按隐藏态提交时
				// Submit 为 Unchanged、不回调受理，宿主一直登记、控件层时钟一直到期，等待时间为 0 空转。
				// 因此把作废的需求改为与原先预标 redraw 相同的整层提交：隐藏态照常受理一次，redraw 随受理清除。
				if (hidden && table.layers[i] && table.layers[i]->advanceRequested)
				{
					table.layers[i]->advanceRequested = false;
					for (auto& tile : table.layers[i]->tiles) tile.redraw = true;
				}
				continue;
			}
			// 整树重建须随画布整批受理（光标在 Present 内重画），只在普通轮次拆出控件。
			if (deferControls && kind == LayerKind::Controls && !table.NeedsRebuild())
			{
				p.deferred[i] = true;
				continue;
			}
			if (!p.prepared[i].ready) PrepareWorkUnit(kind, deadlineMs, canvasReserveMs, false);
			p.deferred[i] = !p.prepared[i].ready;
		}
	}

	SubmitResult TransparentPresentationController::SubmitWhiteboardControls()
	{
		auto& p = *impl_;
		auto& table = p.sceneTarget.upperLayers;
		const auto index = static_cast<size_t>(LayerKind::Controls);
		p.DropInvalidFrozenTiles();
		// 树重建交回下一轮画布提交整批受理（光标需随画布重画），这里不单独重试。
		if (!table.LayerChanged(index, false) || RecoveryPending() || table.NeedsRebuild()) return SubmitResult::Unchanged;
		if (!p.prepared[index].ready) PrepareWorkUnit(LayerKind::Controls, 0.0, 0.0, false);
		for (auto kind : Layers::order)
			p.deferred[static_cast<size_t>(kind)] = kind != LayerKind::Controls &&
				table.LayerChanged(static_cast<size_t>(kind), false);
		p.deferred[index] = !p.prepared[index].ready;
		return SubmitLayers();
	}

	void TransparentPresentationController::PrepareOverdueLayerWork()
	{
		auto& table = impl_->sceneTarget.upperLayers;
		for (auto kind : Layers::order)
		{
			const auto i = static_cast<size_t>(kind);
			if (kind == LayerKind::Controls && impl_->windowTarget.workspace == Bridge::Workspace::Whiteboard &&
				impl_->windowTarget.kind == TargetPresentationKind::OpaqueWindow) continue;
			if (!HasPreparedLayerWork(kind) && table.LayerChanged(i, false) &&
				table.workBudget[i].GuaranteeDue(QpcMilliseconds()))
				PrepareWorkUnit(kind, 0.0, 0.0, true);
		}
	}

	void TransparentPresentationController::PrepareWorkUnit(LayerKind kind, double deadlineMs, double reserveMs, bool guarantee)
	{
		auto& p = *impl_;
		auto& table = p.sceneTarget.upperLayers;
		const auto i = static_cast<size_t>(kind);
		auto& budget = table.workBudget[i];
		auto& slot = table.layers[i];
		const auto& old = table.Committed(kind).tiles;
		const bool dcomp = IsDirectCompositionMode(p.activeMode);
		const bool rebuild = table.NeedsRebuild();
		const auto dirtyTiles = [&] {
			const size_t count = slot ? slot->tiles.size() : 0;
			std::vector<size_t> dirty;
			for (size_t j = 0; j < count; ++j)
			{
				const auto& tile = slot->tiles[j];
				if (!tile.visible && !dcomp) continue;
				if (rebuild || j >= old.size() || (!dcomp && !old[j].visible) || Layers::TileNeedsRaster(tile, old[j]) ||
					RasterCarryPending(p.rasterHistories[i], j, tile) ||
					(dcomp && (tile.debug.showCapacity != old[j].debug.showCapacity || (tile.debug.showCapacity &&
						(tile.debug.finalFrame != old[j].debug.finalFrame || !EqualRect(&tile.debug.damage, &old[j].debug.damage))))))
					dirty.push_back(j);
			}
			return dirty;
		};
		auto dirty = dirtyTiles();
		const double now = QpcMilliseconds();
		const bool advance = slot && slot->advanceRequested;
		const bool controls = slot && kind == LayerKind::Controls && p.beginControlsBatch;
		const bool withdrawingHit = slot && slot->withdrawingHit;
		auto* sample = advance && controls && p.captureProbe && p.captureProbe->measure.load()
			? p.captureProbe : nullptr;
		auto& pacing = table.whiteboardPacing;
		const bool trace = advance && controls && pacing.enabled;
		const size_t estimatedTiles = advance && (trace || sample) ? std::count_if(slot->tiles.begin(), slot->tiles.end(),
			[dcomp](const auto& tile) { return tile.visible || dcomp; }) : 0;
		const bool whiteboardControls = kind == LayerKind::Controls && p.windowTarget.workspace == Bridge::Workspace::Whiteboard &&
			p.windowTarget.kind == TargetPresentationKind::OpaqueWindow;
		// 白板控件到期即准入，旧命中退出与形状编辑、光标仍按原规则。
		if (!whiteboardControls && !Layers::AdmitLayerBatch(budget, guarantee, withdrawingHit, now, deadlineMs, reserveMs, dirty)) return;
		if (table.diagnostics.enabled)
			table.diagnostics.maxDelayMs = (std::max)(table.diagnostics.maxDelayMs, budget.DelayMs(now));
		budget.Started(now);
		PreparedLayer next;
		const double attemptStartedMs = trace ? QpcMilliseconds() : 0.0;
		const auto recordAttempt = [&] {
			if (trace) pacing.RecordPreparationAttempt(QpcMilliseconds() - attemptStartedMs);
		};
		HRESULT hr = S_OK;
		try
		{
			if (controls && (advance || !dirty.empty()))
			{
				const double planStartedMs = trace ? QpcMilliseconds() : 0.0;
				if (!p.beginControlsBatch(*slot)) return;
				hr = ResolveTileCapacities(table, p.MaxLayerExtent());
				if (FAILED(hr))
				{
					if (trace)
					{
						pacing.RecordPlan(QpcMilliseconds() - planStartedMs);
						recordAttempt();
						++pacing.window.rejected;
						pacing.pending = {};
					}
					// 宿主已开帧：容量失败同样告知拒收，收尾打开的主栏计划（不留到设备恢复）。
					if (p.controlsRejected) p.controlsRejected();
					MarkRuntimeFailure(hr);
					return;
				}
				dirty = dirtyTiles();
				if (trace) pacing.RecordPlan(QpcMilliseconds() - planStartedMs);
			}
			const size_t count = slot ? slot->tiles.size() : 0;
			if (!dirty.empty())
			{
				if (dcomp) next.dcomp.resize(count);
				else next.manual.resize(count);
			}
			for (auto j : dirty)
			{
				auto& tile = slot->tiles[j];
				double tileRasterMs = 0.0;
				hr = table.MeasureTile(kind, j, [&]() -> HRESULT
				{
					if (!dcomp) return PaintManualTile(next.manual[j], tile, kind, j,
						*p.renderer, *p.graphics, p.Painter(kind), p.cursorTilePainter, p.ManualSpare(i, j),
						p.RasterHistory(i, j), table.diagnostics);
					// 独立候选 surface 尚未挂到 visual，提交后的保底光栅不会污染屏上旧版。
					// 候选优先取上次受理时换下的备用 surface（容量相同），否则新建并整块首绘。
					auto& tree = p.directCompositionPresenter;
					const bool traceBar = TraceBarRaster(kind, j, tile);
					const double start = traceBar ? QpcMilliseconds() : 0;
					auto& gpu = next.dcomp[j];
					auto* screen = j < tree.upper[i].tiles.size() ? &tree.upper[i].tiles[j] : nullptr;
					const bool reuse = screen && screen->HasSpare(tile.capacity);
					auto detail = traceBar ? tree.BarTrace(screen, tile.capacity, true, rebuild, reuse) : DCompRasterTrace{};
					SurfaceContent source{};
					if (reuse)
					{
						gpu.SwapSpare(*screen);
						source = gpu.content;
						if (table.diagnostics.enabled) ++table.diagnostics.surfacesReused;
					}
					else
					{
						if (screen) screen->spare.Reset();
						const HRESULT created = tree.CreateTileSurface(gpu, tile.capacity, table.diagnostics, detail);
						if (FAILED(created)) return created;
					}
					const SIZE extent{tile.bounds.right - tile.bounds.left, tile.bounds.bottom - tile.bounds.top};
					// 拒收后还回的候选只复用存储，整块重画。普通轮换仍按各自的光栅历史合并损伤。
					const bool first = !reuse || (rebuild && screen->keepForRetry);
					const auto plan = PlanTileRaster(p.RasterHistory(i, j), tile, first ? nullptr : &source);
					const HRESULT result = tree.UpdateTile(gpu, first, extent, tile, plan, kind, j,
						*p.renderer, *p.graphics, p.Painter(kind), p.cursorTilePainter, table.diagnostics);
					if (traceBar)
					{
						const auto size = first || tile.debug.showCapacity ? gpu.capacity : extent;
						detail.surface = gpu.surfaceId;
						ReportBarRaster(tile, plan, reuse ? &source : nullptr, "dcompPrepared", !reuse,
							plan.full ? RECT{0,0,size.cx,size.cy} : plan.request, start, result, detail);
					}
					return result;
				}, trace ? &tileRasterMs : nullptr);
				// 与预算共用逐块 CPU 计时，包含该块的 surface / 纹理准备。
				if (trace) pacing.RecordTileRaster(tileRasterMs);
				if (kind == LayerKind::Controls && p.controlsDrawEnded) p.controlsDrawEnded(j, hr);
				if (kind == LayerKind::ShapeEditor && p.shapeDrawEnded) p.shapeDrawEnded(hr);
				if (FAILED(hr)) break;
			}
			// 控件块可以在推进后判定无需光栅：告知宿主（S_FALSE），由它立即按空批次收尾。
			if (SUCCEEDED(hr) && kind == LayerKind::Controls && p.controlsDrawEnded)
				for (size_t j = 0; j < count; ++j)
					if (std::find(dirty.begin(), dirty.end(), j) == dirty.end()) p.controlsDrawEnded(j, S_FALSE);
		}
		catch (const std::bad_alloc&) { hr = E_OUTOFMEMORY; }
		recordAttempt();
		if (FAILED(hr))
		{
			if (trace) { ++pacing.window.rejected; pacing.pending = {}; }
			// 准备失败同样走 S3c 的整批重试；连续失败或设备丢失再进入设备恢复。
			if (kind == LayerKind::Controls && p.controlsRejected) p.controlsRejected();
			if (table.RejectCandidate() == SubmitResult::Recover || IsGraphicsDeviceLostError(hr))
				MarkRuntimeFailure(hr);
			return;
		}
		if (trace)
		{
			// 只移动或撤下可见块也会改变画面，仅更新命中版本的批次另计。
			bool pixels = false;
			for (size_t j = 0; j < (std::max)(old.size(), slot->tiles.size()) && !pixels; ++j)
			{
				const auto* before = j < old.size() && old[j].visible ? &old[j] : nullptr;
				const auto* after = j < slot->tiles.size() && slot->tiles[j].visible ? &slot->tiles[j] : nullptr;
				pixels = before && after ? after->redraw || !EqualRect(&before->bounds, &after->bounds) ||
					std::find(dirty.begin(), dirty.end(), j) != dirty.end() : before != after;
			}
			pacing.Prepared(now, QpcMilliseconds(),
				static_cast<unsigned>(estimatedTiles),
				static_cast<unsigned>(dirty.size()), guarantee, withdrawingHit, pixels);
		}
		// 只有做完候选的批次才算准入成功，避免把失败重试或空帧计成保底绘制。
		if (sample)
		{
			std::scoped_lock lock(sample->mutex);
			sample->estimatedTiles += estimatedTiles;
			sample->rasterTiles += dirty.size();
			if (dirty.empty()) ++sample->emptyBatches;
			else if (guarantee) ++sample->guaranteeBatches;
			else if (withdrawingHit) ++sample->withdrawalBatches;
			else ++sample->normalBatches;
		}
		if (table.diagnostics.enabled && !dirty.empty())
			++table.diagnostics.batchCost[Layers::LayerDiagnostics::CostBucket(QpcMilliseconds() - now)];
		next.ready = true;
		p.prepared[i] = std::move(next);
	}

	SubmitResult TransparentPresentationController::SubmitLayers()
	{
		const Impl::WorkSubmission submission(*impl_);
		auto& dcomp = impl_->directCompositionPresenter;
		assert(!dcomp.updating);
		if (RecoveryPending() || dcomp.retiring || dcomp.updating) return SubmitResult::Recover;
		if (!IsDirectCompositionMode(impl_->activeMode))
			return PresentManual({}, false, impl_->lastObservation.presentedContentRevision, nullptr, nullptr);
		return SubmitDCompLayers({});
	}

	SubmitResult TransparentPresentationController::SubmitDCompLayers(const CanvasLayerSubmit& presentCanvas)
	{
		auto& table = impl_->sceneTarget.upperLayers;
		auto& dcomp = impl_->directCompositionPresenter;
		if (RecoveryPending() || dcomp.retiring || dcomp.updating) return SubmitResult::Recover;
		if (!dcomp.compositionDevice) return table.HasTiles() ? SubmitResult::Recover : SubmitResult::Unchanged;
		assert(dcomp.ownerThread == GetCurrentThreadId());
		const bool hidden = impl_->requestedOutputTarget == TransparentOutputTarget::SelectionUlw;
		HRESULT hr = ResolveTileCapacities(table, impl_->MaxLayerExtent());
		constexpr auto controls = size_t(LayerKind::Controls);
		const auto& slot = table.layers[controls];
		auto& tiles = dcomp.upper[controls].tiles;
		const auto& prepared = impl_->prepared[controls].dcomp;
		const bool bar = slot && !slot->tiles.empty() && slot->tiles.front().capacityPolicy == Layers::CapacityPolicy::Viewport;
		const bool trace = bar && TraceBarRaster(LayerKind::Controls, 0, slot->tiles.front());
		const auto revision = table.Committed(LayerKind::Controls).revision;
		bool canvasRejected = false, submitted = false;
		const auto result = table.Submit([&](const auto& changed, bool rebuild)
		{
			if (FAILED(hr)) return false;
			const bool populated = table.HasTiles();
			const bool treeChange = rebuild || populated != (dcomp.canvas.Get() != nullptr);
			try
			{
				if (treeChange)
					hr = dcomp.SetLayerTree(populated, impl_->swapChain.Get(), Layers::DisplayOrder(impl_->IsWhiteboardTarget()));
				for (size_t i = 0; populated && SUCCEEDED(hr) && i < changed.size(); ++i)
					if (!table.deferred[i] && (treeChange || changed[i]))
					{
						hr = dcomp.ApplyLayer(i, table, treeChange, hidden, impl_->prepared[i],
							*impl_->renderer, *impl_->graphics, impl_->Painter(Layers::order[i]), impl_->cursorTilePainter,
							impl_->rasterHistories[i]);
						if (Layers::order[i] == LayerKind::ShapeEditor && impl_->shapeDrawEnded && !impl_->prepared[i].ready)
							impl_->shapeDrawEnded(hr);
					}
			}
			catch (const std::bad_alloc&) { hr = E_OUTOFMEMORY; } // 已暂存的树操作也须随失败批次重建。
			return SUCCEEDED(hr);
		}, [&]
		{
			assert(!dcomp.updating && dcomp.ownerThread == GetCurrentThreadId());
			bool attempted = false;
			const auto commit = [&]
			{
				attempted = true;
				++dcomp.commitCount;
				if (std::exchange(impl_->rejectControlsCommit, false)) hr = E_FAIL;
				else if (dcomp.probe && dcomp.probe->failCommits)
				{
					--dcomp.probe->failCommits;
					hr = E_FAIL;
				}
				else
				{
					if (table.diagnostics.enabled) ++table.diagnostics.commits;
					submitted = true;
					hr = dcomp.compositionDevice->Commit();
					if (dcomp.probe && SUCCEEDED(hr))
					{
						dcomp.probe->presentsAtCommit = table.diagnostics.presents;
						// 真实调用后模拟回执失败。合成器可能已经接管候选，不能走调用前拒收的回收路径。
						if (std::exchange(dcomp.probe->failAfterCommit, false)) hr = E_FAIL;
					}
				}
			};
			if (presentCanvas)
			{
				// 画布可能在上层已提交后才遇到交接屏障失败，两个回执按各自的真实结果推进。
				const bool presented = presentCanvas(commit);
				canvasRejected = !presented && !attempted;
			}
			else commit();
			return attempted && SUCCEEDED(hr);
		}, hidden);
		const auto acceptedRevision = table.Committed(LayerKind::Controls).revision;
		// 受理才准把旧画面转入备用。真正调用过 Commit 的失败仍按整树重建处理。
		if (result == SubmitResult::Accepted)
		{
			dcomp.AcceptRetired();
			impl_->SettleRasterCarry(true);
		}
		else
		{
			// 只有明确未发出 Commit、且已换挂独立预绘表面，才可还原旧画面并回收候选。
			if (result == SubmitResult::Retry && !submitted && !IsGraphicsDeviceLostError(hr) && bar && !prepared.empty() && prepared.front().surface &&
				!tiles.empty() && tiles.front().surface.Get() == prepared.front().surface.Get() && !tiles.front().spare)
			{
				auto& gpu = tiles.front();
				gpu.SwapSpare(gpu);
				gpu.SwapRetired();
				gpu.keepForRetry = true;
			}
			dcomp.DropRetired();
		}
		if (trace || dcomp.tracedBar)
		{
			const auto* candidate = !prepared.empty() && prepared.front().surface ? &prepared.front() :
				!tiles.empty() && tiles.front().surface ? &tiles.front() : nullptr;
			if (revision != acceptedRevision)
			{
				const auto old = dcomp.tracedBar;
				dcomp.tracedBar = trace && !tiles.empty() ? tiles.front().surfaceId : 0;
				dcomp.ReportBarSurface(dcomp.tracedBar ? "accept" : "release", dcomp.tracedBar ? dcomp.tracedBar : old,
					dcomp.tracedBar ? tiles.front().content.revision : 0, acceptedRevision, submitted, hr);
			}
			else if (result == SubmitResult::Retry || result == SubmitResult::Recover)
				dcomp.ReportBarSurface("reject", candidate ? candidate->surfaceId : 0, candidate ? candidate->content.revision : 0,
					revision, submitted, hr);
		}
		if (canvasRejected) return SubmitResult::Retry;
		impl_->ObserveLayerFailure("DirectComposition layer submission", result, hr);
		if (result == SubmitResult::Recover || IsGraphicsDeviceLostError(hr))
		{
			MarkRuntimeFailure(hr);
			return SubmitResult::Recover;
		}
		return result;
	}

	const EnvironmentTarget& TransparentPresentationController::Target() const noexcept
	{
		return impl_->windowTarget;
	}

	std::uint64_t TransparentPresentationController::SurfacePayloadBytes() const noexcept
	{
		auto bytes = impl_->directCompositionPresenter.LayerBytes() + impl_->primaryUlwPresenter.ReadbackPayloadBytes() +
			impl_->selectionUlwPresenter.ReadbackPayloadBytes();
		bytes += TexturePayloadBytes(impl_->cleanCanvas.Get());
		for (const auto& group : impl_->manualTiles)
			for (const auto& tile : group) bytes += TexturePayloadBytes(tile.texture.Get());
		for (const auto& group : impl_->manualSpares)
			for (const auto& tile : group) bytes += TexturePayloadBytes(tile.texture.Get());
		DXGI_SWAP_CHAIN_DESC1 desc{};
		if (impl_->swapChain && SUCCEEDED(impl_->swapChain->GetDesc1(&desc)))
		{
			// DXGI 轮换的缓冲使用同一真实纹理描述；只计一次每个缓冲。
			Microsoft::WRL::ComPtr<ID3D11Texture2D> buffer;
			if (SUCCEEDED(impl_->swapChain->GetBuffer(0, IID_PPV_ARGS(buffer.GetAddressOf()))))
				bytes += TexturePayloadBytes(buffer.Get()) * desc.BufferCount;
		}
		return bytes;
	}

	void TransparentPresentationController::Shutdown() noexcept
	{
		(void)ReleaseSession(true);
	}

	void TransparentPresentationController::SetEnvironmentHandoff(bool active) noexcept
	{
		impl_->environmentHandoff = active;
		if (active) impl_->dcompHandoffBarrier.Cancel();
	}

	bool TransparentPresentationController::LastEnvironmentFullFrameSubmitted() const noexcept
	{
		return impl_->environmentFrameSubmitted;
	}

	bool TransparentPresentationController::LastEnvironmentFrameOccluded() const noexcept
	{
		return impl_->environmentHandoff ? impl_->environmentFrameOccluded :
			!impl_->lastObservation.ulw && impl_->lastObservation.dirtyRectCount &&
			impl_->lastSwapChainPresent == DXGI_STATUS_OCCLUDED;
	}

	bool TransparentPresentationController::RebindRenderer(UINT width, UINT height)
	{
		if (!impl_->renderer->CreateSizeDependentResources(
			impl_->swapChain.Get(), impl_->width, impl_->height)) return false;
		if (width == impl_->width && height == impl_->height) return true;
		return impl_->renderer->Resize(impl_->swapChain.Get(), width, height) && Resize(width, height);
	}

	bool TransparentPresentationController::ReleaseSession(bool releaseRenderer, bool preserveDeviceResources) noexcept
	{
		if (!impl_) return false;
		const bool released = impl_->ReleaseAttempt(releaseRenderer, preserveDeviceResources);
		// 超时后旧呈现器可能跨 Host 留待下次退休，不能再借用本轮会话。
		SetPerformanceSession(nullptr);
		if (!released) return false;
		impl_->frameLatencyGate = {}; // 熔断只在本会话有效。
		impl_->frameLatencyGpuBusyTimeoutsTotal = 0;
		impl_->frameLatencyTargetMs = 1000.0 / 120.0;
		impl_->ulwAsyncFused = false;
		impl_->ulwAlignReason = nullptr;
		impl_->ulwTimingAligned = false;
		impl_->ulwFrameStartMs = 0.0;
		impl_->directCompositionPresenter.commitCount = 0;
		if (impl_->sceneTarget.upperLayers.diagnostics.enabled) UpdateLayerDiagnostics(false, 0.0);
		ReportWhiteboardPacing(0.0, true);
		impl_->sceneTarget.upperLayers = {};
		impl_->sceneTarget.canvasViews.resize(1);
		impl_->sceneTarget.canvasViews.front() = {};
		impl_->sceneTarget.transform = {};
		impl_->sceneTarget.window = {};
		impl_->layerPainter = {};
		impl_->controlsPainter = {};
		impl_->controlsDetached = false;
		impl_->beginControlsBatch = {};
		impl_->controlsDrawEnded = {};
		impl_->controlsRejected = {};
		impl_->shapeDrawEnded = {};
		impl_->cursorTilePainter = {};
		impl_->manualSelection = false;
		impl_->windowTarget = {};
		impl_->boardRoute = Targets::WhiteboardRoute::Unavailable;
		impl_->graphics = nullptr;
		impl_->renderer = nullptr;
		impl_->callbacks = {};
		impl_->width = 0;
		impl_->height = 0;
		impl_->options = {};
		impl_->deviceInformation.clear();
		impl_->fallbackStage = nullptr;
		impl_->fallbackResult = S_OK;
		impl_->fallbackReport = {};
		impl_->recoveredUlwTarget.reset();
		impl_->automaticWin7DwmEntered = false;
		impl_->requestedOutputTarget = TransparentOutputTarget::PrimaryDrawpad;
		impl_->requestedOutputRevision = 0;
		impl_->dcompHandoffBarrier = {};
		impl_->lastObservation = {};
		impl_->recoveryPending = false;
		impl_->lastFailure = S_OK;
		impl_->presentFailureLogged = false;
		impl_->presentSuccessLogged = false;
		impl_->lastLoggedOutputTarget = TransparentOutputTarget::PrimaryDrawpad;
		return true;
	}

	bool TransparentPresentationController::Initialize(const EnvironmentTarget& target,
		GraphicsDeviceResources& graphics,
		InkRenderer& renderer, UINT width, UINT height, TransparentPresentationCallbacks callbacks,
		TransparentPresentationOptions options, bool preserveDeviceResources)
	{
		SetPerformanceSession(renderer.PerformanceSessionForOwner());
		impl_->windowTarget = target;
		impl_->sceneTarget.window = target;
		impl_->graphics = &graphics;
		impl_->renderer = &renderer;
		// 诊断基线从绑定渲染器时起算。环境切换期间新旧会话共用同一渲染器，旧会话末次报告仍可能含候选首帧的创建（仅诊断口径）。
		impl_->drawObjectsAtReport = renderer.DrawObjects();
		impl_->callbacks = callbacks;
		impl_->width = width;
		impl_->height = height;
		// 透明桌面的偏好与失败记录只描述桌面候选，不能继承为白板的后端决定。
		if (target.kind == TargetPresentationKind::OpaqueWindow)
		{
			options.preferredMode.reset();
			if (options.preferWhiteboardComposition && !IsBelowWindows8())
				options.preferredMode = TransparentPresentMode::DirectCompositionVisualTree;
			options.requireMode = false;
			options.previousAttempt = {};
		}
		impl_->options = options;
		impl_->fallbackStage = nullptr;
		impl_->fallbackResult = S_OK;
		impl_->recoveredUlwTarget.reset();
		impl_->automaticWin7DwmEntered = false;
		impl_->fallbackReport = options.previousAttempt;
		if (impl_->fallbackReport.lastAttemptFailure.empty())
		{
			if (options.requireMode && IsUlwMode(options.requiredMode) && options.preferredMode && !IsUlwMode(*options.preferredMode))
				impl_->fallbackReport.lastAttemptFailure = "Host startup / HWND rebuild";
			else if (options.preferredMode == TransparentPresentMode::DirectCompositionVisualTree && !options.allowDirectComposition)
			{
				const char* stage = nullptr;
				const HRESULT hr = CheckDirectCompositionApi(stage);
				impl_->fallbackReport.lastAttemptFailure = FAILED(hr) ? Impl::FailureDetail(stage, hr) : "DComp disabled for this HWND";
			}
		}
		impl_->recoveryPending = false;
		impl_->lastFailure = S_OK;
		impl_->requestedOutputTarget = TransparentOutputTarget::PrimaryDrawpad;
		impl_->requestedOutputRevision = 0;
		impl_->dcompHandoffBarrier = {};
		impl_->lastObservation = {};
		impl_->presentFailureLogged = false;
		impl_->presentSuccessLogged = false;
		impl_->lastLoggedOutputTarget = TransparentOutputTarget::PrimaryDrawpad;
		if ((target.kind == TargetPresentationKind::OpaqueWindow && target.auxiliary) || !IsWindow(target.primary) ||
			(target.auxiliary && !IsWindow(target.auxiliary)))
		{
			options.failedCleanup.BeginKnownFailure();
			impl_->PublishInformation(true, "初始化失败（窗口不可用）");
			return false;
		}
		const auto tryStartupMode = [&](TransparentPresentMode mode, bool terminal, TransparentPresentMode next)
		{
			Shutdown::FailedCleanupDeadline releaseCleanup(options.failedCleanup.Publisher());
			if (options.failedCleanup.HasPublisher()) releaseCleanup.PrepareOrFatal();
			const auto releaseSignal = releaseCleanup.Signal();
			const auto outerSignal = terminal ? options.failedCleanup : Shutdown::FailedCleanupSignal{};
			bool initialized = false;
			try
			{
				initialized = impl_->TryInitialize(mode, releaseSignal, outerSignal, preserveDeviceResources);
				impl_->FinishAttempt(mode, initialized);
				if (!initialized)
				{
					outerSignal.BeginKnownFailure(releaseSignal.BeginKnownFailure());
					if (!impl_->ReleaseAttempt(true, preserveDeviceResources)) return false;
					if (!terminal)
					{
						DiagnosticOutput::Line(DiagnosticOutput::OutWarn) << "Transparent present mode " << TransparentPresentModeName(mode)
							<< " failed; fallback to " << TransparentPresentModeName(next) << "." << std::endl;
					}
				}
			}
			catch (...)
			{
				// 异常已终止整个 startup，Host 后续释放继承本次局部失败的原 tick。
				options.failedCleanup.BeginKnownFailure(releaseSignal.BeginKnownFailure());
				throw;
			}
			// 下一模式是新的普通初始化；前一失败释放必须完成并真正 join 后才继续。
			// 默认 empty Signal 不 Prepare，不增加 monitor 线程。
			releaseCleanup.CompleteOrFatal();
			if (initialized || terminal) impl_->PublishInformation(true, initialized ? "就绪" : "初始化失败");
			return initialized;
		};
		if (target.kind == TargetPresentationKind::OpaqueWindow)
		{
			using Targets::WhiteboardRoute;
			const bool styled = (GetWindowLongPtrW(target.primary, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP) != 0;
			const bool flipPlatform = !IsBelowWindows8();
			const auto initial = Targets::SelectWhiteboardRoute(flipPlatform && !options.forceWhiteboardSequential, styled);
			// 换普通窗口后是新的 presenter，未尝试 DComp 时仍给手选偏好保留回退原因。
			if (options.preferredMode && !styled && impl_->fallbackReport.lastAttemptFailure.empty())
				impl_->fallbackReport.lastAttemptFailure = "Whiteboard DirectComposition initialization / HWND fallback";
			impl_->boardRoute = Targets::CreateWhiteboardRoute(initial, styled, flipPlatform, [&](WhiteboardRoute route)
			{
				if ((route == WhiteboardRoute::Composition && options.failWhiteboardComposition) ||
					(route == WhiteboardRoute::HwndFlip && options.failWhiteboardHwndFlip)) return false;
				const auto mode = route == WhiteboardRoute::Composition ? TransparentPresentMode::DirectCompositionVisualTree :
					route == WhiteboardRoute::HwndFlip ? TransparentPresentMode::OpaqueHwndFlip : TransparentPresentMode::OpaqueWin7Sequential;
				const bool canRetryFlip = route == WhiteboardRoute::Win7Sequential && flipPlatform;
				return tryStartupMode(mode, !canRetryFlip, canRetryFlip ? TransparentPresentMode::OpaqueHwndFlip : mode);
			});
			return impl_->boardRoute != WhiteboardRoute::Unavailable && impl_->boardRoute != WhiteboardRoute::RecreateWithoutRedirectionStyle;
		}
		if (options.requireMode)
			return tryStartupMode(options.requiredMode, true, options.requiredMode);
		// 每个候选失败后都先由 tryStartupMode ReleaseAttempt，下一候选的 TryInitialize 开头再释放一次；
		// 释放未完成（DComp 退休超时）时后续候选被拒绝，失败截止沿用原有的 terminal 继承语义（与改动前一致）。
		const auto chain = BuildProductModeChain(options.preferredMode, options.allowDirectComposition, IsBelowWindows8());
		for (size_t index = 0; index < chain.count; ++index)
		{
			const bool terminal = index + 1 == chain.count;
			const auto mode = chain.modes[index];
			if (tryStartupMode(mode, terminal, terminal ? mode : chain.modes[index + 1]))
			{
				impl_->automaticWin7DwmEntered = !options.preferredMode && IsDwmBlurBehindMode(mode);
				return true;
			}
		}
		options.failedCleanup.BeginKnownFailure();
		DiagnosticOutput::Line(DiagnosticOutput::OutError) << "All transparent present modes failed." << std::endl;
		return false;
	}

	std::uint64_t TransparentPresentationController::SetOutputTarget(
		TransparentOutputTarget target) noexcept
	{
		if (target == TransparentOutputTarget::SelectionUlw && !impl_->windowTarget.auxiliary)
			target = TransparentOutputTarget::PrimaryDrawpad;
		if (impl_->requestedOutputTarget == target)
			return impl_->requestedOutputRevision;
		if (target != TransparentOutputTarget::PrimaryDrawpad && IsUlwMode(impl_->activeMode) &&
			!impl_->recoveryPending && impl_->renderer)
		{
			// 切到辅助输出前先完成主画布的待完成读回并拷出累计脏区，主窗隐藏前停在最新画面。
			// 失败时已安排恢复，帧循环随后在恢复检查中处理；待恢复时不 Map（设备可能已移除）。
			double waitedMs = 0.0;
			if (!impl_->primaryUlwPresenter.CompleteBeforeIdle(
				impl_->renderer->backBufferTexture.Get(), QpcMilliseconds(), waitedMs))
				impl_->SetFailure(E_FAIL);
			impl_->SyncUlwFuse();
		}
		for (auto kind : Layers::order) CancelPreparedLayerWork(kind);
		impl_->requestedOutputTarget = target;
		if (++impl_->requestedOutputRevision == 0)
			++impl_->requestedOutputRevision;
		if (target == TransparentOutputTarget::PrimaryDrawpad && !impl_->environmentHandoff)
			impl_->dcompHandoffBarrier.Arm(impl_->requestedOutputRevision);
		else
			impl_->dcompHandoffBarrier.Cancel();
		if (StartupEnvironmentDiagnosticsEnabled())
		{
			DiagnosticOutput::Line(DiagnosticOutput::Target{ DiagnosticOutput::Stream::Output, Inkeys::Log::Channel::Draw3 }) << "[Draw3Diag][target] requested="
				<< (target == TransparentOutputTarget::SelectionUlw
					? "DrawpadPresentation" : "Drawpad")
				<< " revision=" << impl_->requestedOutputRevision << std::endl;
		}
		return impl_->requestedOutputRevision;
	}

	TransparentOutputTarget TransparentPresentationController::RequestedOutputTarget() const noexcept
	{
		return impl_->requestedOutputTarget;
	}

	std::uint64_t TransparentPresentationController::RequestedOutputRevision() const noexcept
	{
		return impl_->requestedOutputRevision;
	}

	bool TransparentPresentationController::RecoverFromRuntimeFailure(const std::function<void()>& beforeRebuild)
	{
		if (!impl_ || !impl_->recoveryPending || !impl_->windowTarget.primary ||
			!impl_->graphics || !impl_->renderer) return false;
		const HRESULT failure = impl_->lastFailure;
		const bool deviceLost = IsGraphicsDeviceLostError(failure);
		const TransparentPresentMode failedMode = impl_->activeMode;
		const bool opaque = impl_->windowTarget.kind == TargetPresentationKind::OpaqueWindow;
		if (opaque && IsDirectCompositionMode(failedMode) && !deviceLost && failure != DXGI_ERROR_WAIT_TIMEOUT)
		{
			// 保留旧会话，由窗口线程以普通窗口创建下一代目标并交给切换事务。
			impl_->boardRoute = Targets::WhiteboardRoute::RecreateWithoutRedirectionStyle;
			return false;
		}
		if (beforeRebuild) beforeRebuild();
		// 手选 Win7Dwm，或自动在本代启动时选中 Win7Dwm：运行期一律只恢复到 ULW 并受无进展保护。
		const bool requestedWin7Dwm = impl_->options.preferredMode == TransparentPresentMode::DwmBlurBehind ||
			impl_->automaticWin7DwmEntered;
		auto& output = impl_->requestedOutputTarget == TransparentOutputTarget::SelectionUlw ?
			impl_->selectionUlwPresenter : impl_->primaryUlwPresenter;
		if (requestedWin7Dwm && IsUlwMode(failedMode) &&
			impl_->recoveredUlwTarget == impl_->requestedOutputTarget && impl_->recoveredUlwUpdates == output.completedUpdates)
		{
			impl_->PublishInformation(true, "ULW 恢复后仍未成功提交");
			return false;
		}
		const auto rebuildLayers = [&]()
		{
			// 生产光标与调试标签的纹理由绘制循环随恢复后的首个画布帧重建。
			if (impl_->cursorTilePainter || impl_->shapeDrawEnded || impl_->beginControlsBatch) return true;
			if (!IsDirectCompositionMode(impl_->activeMode) || !impl_->sceneTarget.upperLayers.HasTiles()) return true;
			const auto result = SubmitLayers();
			if (result == SubmitResult::Accepted) return true;
			MarkRuntimeFailure();
			return false;
		};
		auto observeUlwRecovery = [&]()
		{
			if (requestedWin7Dwm && IsUlwMode(impl_->activeMode))
			{
				impl_->recoveredUlwTarget = impl_->requestedOutputTarget;
				impl_->recoveredUlwUpdates = output.completedUpdates;
			}
		};
		impl_->recoveryPending = false;
		if (!impl_->ReleaseAttempt())
		{
			impl_->lastFailure = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
			return false;
		}
		RECT clientRect = {};
		if (GetClientRect(impl_->windowTarget.primary, &clientRect) &&
			clientRect.right > clientRect.left && clientRect.bottom > clientRect.top)
		{
			impl_->width = static_cast<UINT>(clientRect.right - clientRect.left);
			impl_->height = static_cast<UINT>(clientRect.bottom - clientRect.top);
		}

		if (deviceLost)
		{
			// 所有旧设备引用已由调用方 GPU cache 和 presenter 释放，随后在同一绘制线程重建。
			*impl_->graphics = {};
			if (!InitializeGraphicsDevice(*impl_->graphics, impl_->options.enableHardwareAcceleration,
				impl_->options.allowWarpFallback, impl_->options.adapterPreference, impl_->performance))
			{
				impl_->lastFailure = failure;
				impl_->PublishInformation(true, "设备恢复失败");
				return false;
			}
		}

		if (impl_->options.requireMode || opaque)
		{
			// 强制后端也先完整重建一次；辅助 ULW 运行期失败不能退回主窗穿透。
			const auto mode = opaque ? failedMode : impl_->options.requiredMode;
			const bool initialized = impl_->TryInitialize(mode);
			impl_->FinishAttempt(mode, initialized);
			if (!initialized && opaque)
				impl_->boardRoute = IsDirectCompositionMode(mode) ? Targets::WhiteboardRoute::RecreateWithoutRedirectionStyle :
					Targets::WhiteboardRoute::Unavailable;
			if (initialized)
			{
				if (!rebuildLayers()) return false;
				observeUlwRecovery();
				impl_->lastFailure = S_OK;
				impl_->PublishInformation(true, "恢复完成");
				return true;
			}
			impl_->ReleaseAttempt();
			impl_->lastFailure = failure;
			impl_->PublishInformation(true, "呈现恢复失败");
			return false;
		}

		// Win7Dwm（手选或自动选中）遇到运行期故障后，本代只恢复到外部 ULW 位图；防止设备重建后重复进入坏链。
		// 自动选路即使未进入过 Win7Dwm，FirstProductMode 也只会给出 DComp/ULW，运行期不会首次进入 Win7Dwm。
		auto first = deviceLost ? FirstProductMode(impl_->options.preferredMode, impl_->options.allowDirectComposition) : failedMode;
		if (requestedWin7Dwm)
		{
			first = TransparentPresentMode::UlwDirtyRect;
			if (IsDwmBlurBehindMode(failedMode) && impl_->fallbackResult != failure) impl_->RecordFallback("Win7Dwm runtime -> ULW", failure);
		}
		const TransparentPresentMode candidates[] = { first, TransparentPresentMode::UlwDirtyRect };
		const size_t count = IsUlwMode(first) ? 1 : ARRAYSIZE(candidates);
		for (size_t index = 0; index < count; ++index)
		{
			const bool initialized = impl_->TryInitialize(candidates[index]);
			impl_->FinishAttempt(candidates[index], initialized);
			if (initialized)
			{
				if (!rebuildLayers()) return false;
				observeUlwRecovery();
				impl_->lastFailure = S_OK;
				impl_->PublishInformation(true, "恢复完成");
				return true;
			}
			impl_->ReleaseAttempt();
		}
		impl_->lastFailure = failure;
		impl_->PublishInformation(true, "呈现恢复失败");
		return false;
	}

	bool TransparentPresentationController::Resize(UINT width, UINT height)
	{
		impl_->scrollReceipt.RecreateSurface(); // ResizeBuffers 可保留交换链指针。
		const bool sizeChanged = impl_->width != width || impl_->height != height;
		impl_->width = width;
		impl_->height = height;
		bool succeeded = false;
		switch (impl_->activeMode)
		{
		case TransparentPresentMode::UlwDirtyRect:
			succeeded = impl_->primaryUlwPresenter.Resize(width, height); break;
		case TransparentPresentMode::DirectCompositionVisualTree:
		case TransparentPresentMode::OpaqueHwndFlip:
		case TransparentPresentMode::OpaqueWin7Sequential:
			succeeded = true; break;
		case TransparentPresentMode::DwmBlurBehind:
			LogDwmModeDiagnostics("DwmBlurBehind", impl_->windowTarget.primary, "Resize");
			succeeded = impl_->UpdateWin7Dwm(); break;
		default: break;
		}
		if (succeeded && sizeChanged)
		{
			for (auto kind : Layers::order) CancelPreparedLayerWork(kind);
			impl_->ReleaseCleanCanvas();
			if (IsOpaqueHwndMode(impl_->activeMode))
			{
				// ResizeBuffers 已在绘制线程完成；新缓冲的第一帧不能复用旧尺寸的分层损伤。
				impl_->manualRetryBounds = {};
				impl_->canvasNeedsFull = true;
			}
			// 辅助完整帧会按真实纹理/窗口尺寸重建，Resize 不把闲置大缓冲建回来。
			impl_->selectionUlwPresenter.ReleaseReadbackResources();
			impl_->selectionUlwPresenter.committedFullFrameClean = false;
			// 窗口可能移到另一台显示器：重新检测刷新间隔，合成时钟下一次立即重读。
			impl_->directCompositionPresenter.phaseClock.Invalidate();
			impl_->RefreshUlwCompositionState("resize");
		}
		if (!succeeded) impl_->SetFailure(IsDwmBlurBehindMode(impl_->activeMode) ? impl_->fallbackResult : E_FAIL);
		else impl_->PublishInformation(false, "就绪");
		return succeeded;
	}

	bool TransparentPresentationController::Present(
		RECT dirty, bool presentFull, std::uint64_t contentRevision)
	{
		return Present(std::span<const RECT>(&dirty, 1), presentFull, contentRevision);
	}

	bool TransparentPresentationController::Present(
		std::span<const RECT> dirtyRects, bool presentFull, std::uint64_t contentRevision,
		DCompScrollRect* scroll, DCompPresentDiagnostics* diagnostics,
		const FrameOverlaySet* overlays, bool deferLayerRetry)
	{
		const Impl::WorkSubmission submission(*impl_, scroll);
		if (!IsDirectCompositionMode(impl_->activeMode) && (impl_->cleanCanvas || impl_->canvasNeedsFull || !IsRectEmpty(&impl_->manualRetryBounds) ||
			impl_->sceneTarget.upperLayers.HasChanges(impl_->manualSelection)))
		{
			const bool opaqueHandoff = impl_->windowTarget.kind == TargetPresentationKind::OpaqueWindow && impl_->environmentHandoff;
			if (opaqueHandoff) impl_->environmentFrameOccluded = false;
			const auto result = PresentManual(dirtyRects, presentFull, contentRevision, diagnostics, overlays,deferLayerRetry);
			// 隐藏准备时，遮挡不能受理上层候选，但须将本帧的 OCCLUDED 回执送回事务。
			return result == SubmitResult::Accepted || result == SubmitResult::Unchanged ||
				(opaqueHandoff && result == SubmitResult::Retry && impl_->environmentFrameOccluded);
		}
		const auto submitCanvas = [&](const std::function<void()>& commitLayers = {})
		{
			return PresentOutput(dirtyRects, presentFull, contentRevision, scroll, diagnostics, overlays, false, commitLayers);
		};
		if (!deferLayerRetry && (impl_->cursorTilePainter || impl_->shapeDrawEnded) && DCompLayerChanges())
		{
			bool attempted = false, presented = false;
			SubmitDCompLayers([&](const std::function<void()>& commitLayers)
			{
				attempted = true;
				presented = submitCanvas(commitLayers);
				return presented;
			});
			// 上层准备失败仍提交已经画好的画布。上层候选由下一轮单独重试。
			if (attempted) return presented;
		}
		return submitCanvas();
	}

	SubmitResult TransparentPresentationController::PresentManual(std::span<const RECT> dirty, bool full,
		std::uint64_t revision, DCompPresentDiagnostics* diagnostics, const FrameOverlaySet* overlays, bool committedOnly)
	{
		auto& p = *impl_;
		if (p.recoveryPending) return SubmitResult::Recover;
		auto& table = p.sceneTarget.upperLayers;
		const bool hidden = p.manualSelection || p.requestedOutputTarget == TransparentOutputTarget::SelectionUlw;
		// 书写中的编辑层上次提交失败时先展示墨迹，沿用上次成功的上层像素及其位置。
		if (table.NeedsRebuild() && std::any_of(table.deferred.begin(), table.deferred.end(), [](bool d) { return d; }))
			committedOnly = true;
		// 末帧按休眠收回的容量本身是变化，须在判定变化之前解析；失败时由下方提交路径整批拒收。
		if (!committedOnly) (void)ResolveTileCapacities(table, p.MaxLayerExtent());
		// 有未受理光栅的块按重画计入变化：补画后的纹理必须进入本次合成的输出损伤，不能只更新纹理。
		if (!committedOnly)
			for (size_t i = 0; i < table.layers.size(); ++i)
				if (auto& slot = table.layers[i])
					for (size_t j = 0; j < slot->tiles.size(); ++j)
						if (RasterCarryPending(p.rasterHistories[i], j, slot->tiles[j])) slot->tiles[j].redraw = true;
		const bool changed = !committedOnly && table.HasChanges(hidden);
		if (!changed && !committedOnly) table.SettleUnchanged(hidden);
		if (!changed && dirty.empty() && !full && IsRectEmpty(&p.manualRetryBounds)) return SubmitResult::Unchanged;
		const RECT surface{0, 0, LONG(p.width), LONG(p.height)};
		if ((p.canvasNeedsFull && !full) || (p.cleanCanvas && !p.cleanInitialized) ||
			(!hidden && !p.cleanCanvas && table.HasVisibleTiles(surface)))
			return SubmitResult::Retry; // 调用方需先把整帧画布画进新目标。

		Layers::ManualDamage damage{surface};
		const bool mixedFrame = changed || ((!dirty.empty() || full) &&
			std::any_of(table.deferred.begin(), table.deferred.end(), [](bool d) { return d; }));
		damage.single = mixedFrame && IsUlwMode(p.activeMode);
		if (!IsRectEmpty(&p.manualRetryBounds)) damage.Add(p.manualRetryBounds);
		if (full) damage.Add(damage.surface);
		else for (const RECT& rect : dirty) damage.Add(rect);
		auto& ulw = p.primaryUlwPresenter;
		if (damage.single)
		{
			if (ulw.pending.active) damage.Add(ulw.pending.region.Bounds());
			if (ulw.hasAccumulated) damage.Add(ulw.accumulatedDirty.Bounds());
		}
		if (changed)
		{
			const auto& editorHistory = p.rasterHistories[static_cast<size_t>(LayerKind::ShapeEditor)];
			std::optional<RECT> shapeCarry = RECT{};
			if (!editorHistory.empty())
			{
				const auto& history = editorHistory.front();
				if (history.carryFull) shapeCarry.reset();
				else shapeCarry = history.carry;
			}
			table.AddChangedBounds(damage, hidden, [&](size_t i, size_t j)
			{
				const auto& prepared = p.prepared[i].manual;
				if (j < prepared.size() && prepared[j].texture) return prepared[j].partialOutput;
				// 就地光栅尚未开始，只在历史副本上核对备用槽能否局部重画，不推进实际修订。
				const auto& tile = table.layers[i]->tiles[j];
				const auto* spare = p.ManualSpare(i, j);
				if (!spare || !spare->texture || j >= p.rasterHistories[i].size() ||
					(Layers::order[i] != LayerKind::ShapeEditor && RasterCarryPending(p.rasterHistories[i], j, tile)) ||
					(Layers::order[i] == LayerKind::Cursor && p.cursorTilePainter))
					return false;
				D3D11_TEXTURE2D_DESC desc{};
				spare->texture->GetDesc(&desc);
				if (LONG(desc.Width) != tile.capacity.cx || LONG(desc.Height) != tile.capacity.cy) return false;
				auto history = p.rasterHistories[i][j];
				return !PlanTileRaster(history, tile, &spare->content).full;
			}, shapeCarry);
		}
		if (!damage.count) return SubmitResult::Unchanged; // 完全在屏外的候选等待下一次实际提交。
		const bool flip = p.activeMode == TransparentPresentMode::OpaqueHwndFlip;
		if (flip)
		{
			// 两个缓冲各自欠本帧的修改。被遮挡或拒收时保留两份损伤，只有 S_OK 才推进缓冲。
			for (auto& pending : p.flipDamage)
			{
				pending.surface = surface;
				for (const RECT& rect : damage.Regions()) pending.Add(rect);
			}
			damage = p.flipDamage[p.flipBuffer];
		}
		ManualTiles candidate;
		HRESULT hr = S_OK;
		std::array<bool, Layers::order.size()> changedLayers{};
		const bool trace = table.whiteboardPacing.enabled;
		const auto submit = [&](ManualTiles& tiles)
		{
			const double composeStartMs = trace ? QpcMilliseconds() : 0.0;
			// 每次从干净底图恢复实际提交的整个区域；双缓冲 flip 的历史损伤应在此之前并入。
			if (p.cleanCanvas)
			{
				p.graphics->context->OMSetRenderTargets(0, nullptr, nullptr);
				for (RECT rect : damage.Regions())
					p.renderer->CopyResource(p.renderer->backBufferTexture.Get(), p.cleanCanvas.Get(), rect);
			}
			if (!hidden && (committedOnly || std::any_of(damage.Regions().begin(), damage.Regions().end(),
				[&](RECT rect) { return table.HasVisibleTiles(rect); })))
			{
				hr = DrawD2DToTexture(p.renderer->backBufferTexture.Get(), [&](ID2D1DeviceContext* dc, std::uint64_t generation)
				{
					return DrawManualTiles(*p.renderer, dc, generation, table, tiles, damage.Regions(),
						Layers::DisplayOrder(p.IsWhiteboardTarget()), committedOnly);
				});
				if (FAILED(hr)) return false;
			}
			const double composeMs = trace ? QpcMilliseconds() - composeStartMs : 0.0;
			if (changed && std::exchange(p.rejectControlsCommit, false)) return false;
			if (changed && p.directCompositionPresenter.probe && p.directCompositionPresenter.probe->failCommits)
			{
				--p.directCompositionPresenter.probe->failCommits;
				return false;
			}
			// flip 呈现会轮换后备缓冲。先复制本次完整画面，只在提交成功后交给外观自检。
			Microsoft::WRL::ComPtr<ID3D11Texture2D> capture;
			const auto& controlsLayer = table.layers[static_cast<size_t>(LayerKind::Controls)];
			const bool sample = changed && p.captureProbe && p.captureProbe->captureAppearance.load() &&
				controlsLayer && controlsLayer->candidateRevision != controlsLayer->committedRevision && !hidden;
			if (sample)
			{
				D3D11_TEXTURE2D_DESC desc{};
				p.renderer->backBufferTexture->GetDesc(&desc);
				desc.BindFlags = desc.MiscFlags = 0;
				desc.Usage = D3D11_USAGE_STAGING;
				desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
				if (SUCCEEDED(p.graphics->device->CreateTexture2D(&desc, nullptr, &capture)))
					p.graphics->context->CopyResource(capture.Get(), p.renderer->backBufferTexture.Get());
			}
			const auto before = CommittedPresentCount();
			auto& output = p.requestedOutputTarget == TransparentOutputTarget::SelectionUlw ? p.selectionUlwPresenter : ulw;
			if (trace)
			{
				p.manualPresentMs = 0.0;
				output.manualPresentMs = &p.manualPresentMs;
			}
			const bool presented = PresentOutput(damage.Regions(), full, revision, nullptr, diagnostics, overlays, mixedFrame, {},
				full || !dirty.empty());
			if (trace) output.manualPresentMs = nullptr;
			if (!presented) return false;
			if (trace && CommittedPresentCount() != before)
			{
				auto& w = table.whiteboardPacing.window;
				++w.manualSubmits;
				w.manualWithControls += changedLayers[size_t(LayerKind::Controls)];
				w.manualCursorOnly += changedLayers[size_t(LayerKind::Cursor)] && !changedLayers[size_t(LayerKind::Controls)] &&
					!changedLayers[size_t(LayerKind::ShapeEditor)];
				std::uint64_t area = 0;
				for (const RECT& rect : damage.Regions())
					area += std::uint64_t(rect.right - rect.left) * (rect.bottom - rect.top);
				w.totalManualDamagePx += area;
				w.maxManualDamagePx = (std::max)(w.maxManualDamagePx, area);
				w.totalManualComposeMs += composeMs;
				w.maxManualComposeMs = (std::max)(w.maxManualComposeMs, composeMs);
				w.totalManualPresentMs += p.manualPresentMs;
				w.maxManualPresentMs = (std::max)(w.maxManualPresentMs, p.manualPresentMs);
			}
			if (sample && CommittedPresentCount() != before)
			{
				auto& probe = *p.captureProbe;
				const auto& tiles = controlsLayer->tiles;
				D3D11_MAPPED_SUBRESOURCE mapped{};
				if (!tiles.empty() && capture && SUCCEEDED(p.graphics->context->Map(capture.Get(), 0, D3D11_MAP_READ, 0, &mapped)))
				{
					std::vector<std::uint32_t> pixels(size_t(p.width) * p.height);
					for (UINT row = 0; row < p.height; ++row)
						std::memcpy(pixels.data() + size_t(row) * p.width,
							static_cast<const BYTE*>(mapped.pData) + size_t(row) * mapped.RowPitch, p.width * 4);
					p.graphics->context->Unmap(capture.Get(), 0);
					std::scoped_lock lock(probe.mutex);
					if (probe.captureAppearance.load() && probe.capturedHitVersion != tiles.front().mainBarHitVersion)
					{
						probe.lastAppearance = std::move(pixels);
						probe.capturedHitVersion = tiles.front().mainBarHitVersion;
					}
				}
			}
			if (flip && CommittedPresentCount() != before)
			{
				p.flipDamage[p.flipBuffer] = {};
				p.flipBuffer ^= 1;
			}
			return !changed || CommittedPresentCount() != before;
		};

		auto result = SubmitResult::Accepted;
		if (!changed)
		{
			if (!submit(p.manualTiles)) result = SubmitResult::Retry;
		}
		else
		{
			hr = ResolveTileCapacities(table, p.MaxLayerExtent());
			result = table.Submit([&](const auto& changes, bool rebuild)
			{
				if (FAILED(hr)) return false;
				if (trace) changedLayers = changes;
				try
				{
					// 候选只借用未重画的纹理；绘制或提交失败时已提交版本仍完整可用。
					candidate = p.manualTiles;
					for (size_t i = 0; i < changes.size(); ++i) if (changes[i])
					{
						auto& slot = table.layers[i];
						const auto kind = Layers::order[i];
						const auto& old = table.Committed(kind).tiles;
						candidate[i].resize(slot ? slot->tiles.size() : 0);
						// 备用槽在提交前扩好：受理之后不能再有可能失败的分配。
						if (p.manualSpares[i].size() < candidate[i].size()) p.manualSpares[i].resize(candidate[i].size());
						for (size_t j = 0; j < candidate[i].size(); ++j)
						{
							auto& tile = slot->tiles[j];
							auto& gpu = candidate[i][j];
							if (hidden || !tile.visible) { gpu = {}; continue; }
							if (j < p.prepared[i].manual.size() && p.prepared[i].manual[j].texture)
							{
								gpu = p.prepared[i].manual[j];
								continue;
							}
							if (!rebuild && gpu.texture && j < old.size() && !Layers::TileNeedsRaster(tile, old[j]) &&
								!RasterCarryPending(p.rasterHistories[i], j, tile)) continue;
							hr = table.MeasureTile(kind, j, [&] {
								return PaintManualTile(gpu, tile, kind, j, *p.renderer, *p.graphics, p.Painter(kind), p.cursorTilePainter,
									p.ManualSpare(i, j), p.RasterHistory(i, j), table.diagnostics);
							});
							if (kind == LayerKind::Controls && p.controlsDrawEnded) p.controlsDrawEnded(j, hr);
							if (kind == LayerKind::ShapeEditor && p.shapeDrawEnded) p.shapeDrawEnded(hr);
							if (FAILED(hr)) return false;
						}
					}
				}
				catch (const std::bad_alloc&) { hr = E_OUTOFMEMORY; return false; }
				return true;
			}, [&] { return submit(candidate); }, hidden);
			for (size_t i = 0; i < candidate.size(); ++i)
			{
				auto& spares = p.manualSpares[i];
				const auto& prior = p.manualTiles[i];
				// 只在已有槽位内移动引用；收缩不分配。
				for (size_t j = 0; j < candidate[i].size() && j < spares.size(); ++j)
				{
					auto& spare = spares[j];
					const auto& next = candidate[i][j];
					const bool painted = next.texture && (j >= prior.size() || prior[j].texture != next.texture);
					if (result == SubmitResult::Accepted)
					{
						// 受理后换下的旧纹理已离开屏幕，留作备用；容量与新屏上块不同的备用随即释放。
						if (painted && j < prior.size() && prior[j].texture) spare = prior[j];
						if (spare.texture && (!next.texture || !SameManualTileSize(spare, next))) spare = {};
					}
					// 未受理：本轮新画的候选从未上屏，还回空着的备用槽。
					else if (painted && !spare.texture) spare = next;
				}
				if (result == SubmitResult::Accepted && spares.size() > candidate[i].size()) spares.resize(candidate[i].size());
			}
			if (result == SubmitResult::Accepted)
			{
				p.manualTiles = std::move(candidate);
				p.SettleRasterCarry(false);
			}
		}
		if (result == SubmitResult::Accepted)
		{
			p.manualRetryBounds = {};
			if (full) p.canvasNeedsFull = false;
		}
		else
		{
			// 拒收后的 backbuffer 可能已有候选像素。即使输入又移动了一次，也要从底图修复这片区域。
			for (RECT rect : damage.Regions()) UnionRect(&p.manualRetryBounds, &p.manualRetryBounds, &rect);
			DiscardUlwAccumulated();
		}
		if (changed || FAILED(hr)) p.ObserveLayerFailure("Manual layer submission", result, hr);
		// 同一原生块重画仍失败时，按既有恢复路径重新建立失效资源，避免纯光标帧空转。
		if (IsGraphicsDeviceLostError(hr) || (result == SubmitResult::Recover && FAILED(hr) && (p.cursorTilePainter || p.shapeDrawEnded)))
			MarkRuntimeFailure(hr);
		if (p.recoveryPending) return SubmitResult::Recover;
		return result == SubmitResult::Recover ? SubmitResult::Retry : result;
	}

	bool TransparentPresentationController::PresentOutput(
		std::span<const RECT> dirtyRects, bool presentFull, std::uint64_t contentRevision,
		DCompScrollRect* scroll, DCompPresentDiagnostics* diagnostics, const FrameOverlaySet* overlays, bool atomicLayers,
		const std::function<void()>& commitLayers, bool canvasFrame)
	{
		// backbuffer 已包含本次输出。保留旧画布叠加物摘要用于诊断。
		impl_->lastFrameOverlays = overlays ? SummarizeFrameOverlays(*overlays) : FrameOverlaySummary{};
		if (diagnostics)
		{
			diagnostics->scrolled = false;
			diagnostics->dirtyCount = 0;
			diagnostics->dirtyArea = 0;
		}
		if (scroll && (presentFull || !CanPresentScroll() || dirtyRects.size() > DirtyRegion::kCapacity))
		{
			scroll->retryFull = true;
			return false;
		}
		const RECT surfaceBounds{ 0, 0, static_cast<LONG>(impl_->width), static_cast<LONG>(impl_->height) };
		std::array<RECT, 16> clippedRects;
		size_t clippedCount = 0;
		RECT dirtyBounds = {};
		for (const RECT& rect : dirtyRects)
		{
			const RECT clipped = scroll ? rect : ClipUlwRect(rect, surfaceBounds);
			if (IsEmptyUlwRect(clipped)) continue;
			dirtyBounds = UnionUlwRect(dirtyBounds, clipped);
			if (!scroll && clippedCount < clippedRects.size()) clippedRects[clippedCount] = clipped;
			++clippedCount;
		}
		bool succeeded = false;
		auto previousCommits = impl_->environmentHandoff ? CommittedPresentCount() : 0;
		const TransparentOutputTarget target = impl_->requestedOutputTarget;
		if (impl_->performance) impl_->performance->PresentResult(true, false, S_FALSE, 0, dirtyBounds, presentFull,
			static_cast<uint32_t>(impl_->activeMode), static_cast<uint32_t>(target), impl_->requestedOutputRevision, contentRevision);
		PerformanceScope presentScope(impl_->performance, PerformanceStage::Present);
		if (target == TransparentOutputTarget::SelectionUlw)
		{
			impl_->selectionUlwPresenter.SetPanDiagnostics(diagnostics);
			DirtyRegion selectionRegion;
			selectionRegion.Add(dirtyBounds);
			succeeded = impl_->selectionUlwPresenter.PresentSync(
				impl_->renderer->backBufferTexture.Get(), selectionRegion, presentFull, atomicLayers);
			if (succeeded && commitLayers) commitLayers();
			impl_->lastObservation = impl_->selectionUlwPresenter.lastObservation;
			if (diagnostics) diagnostics->placeholderPct = impl_->selectionUlwPresenter.committedPlaceholderPct;
			if (!succeeded) impl_->SetFailure(E_FAIL);
		}
		else if (IsUlwMode(impl_->activeMode))
		{
			UlwDirtyRectPresenter& presenter = impl_->primaryUlwPresenter;
			presenter.SetPanDiagnostics(diagnostics);
			DirtyRegion region;
			if (clippedCount > clippedRects.size())
			{
				// 超过裁剪缓冲区容量时仍须覆盖全部输入。
				region.Add(dirtyBounds);
			}
			else
			{
				for (const RECT& rect : std::span<const RECT>(clippedRects.data(), clippedCount))
					region.Add(rect);
			}
			// 熔断后残留的待完成提交/累计脏区仍经异步入口收尾（内部改走同步），不能被同步路径跳过。
			if (atomicLayers)
			{
				// 待完成槽和未入槽的范围已用本轮最新像素重画。GPU 按序执行拷贝，直接覆盖旧槽，
				// 避免先把旧槽写入 USER32，导致本轮出现第二次提交。
				presenter.pending = {};
				presenter.ClearAccumulated();
				succeeded = presenter.PresentSync(impl_->renderer->backBufferTexture.Get(), region, presentFull, true);
			}
			else if (impl_->environmentHandoff && presentFull)
			{
				// 先结清流水中的旧批次，本帧同步 UpdateLayeredWindowIndirect 的结果才属于本身份。
				double waited = 0.0;
				succeeded = presenter.CompleteBeforeIdle(impl_->renderer->backBufferTexture.Get(), QpcMilliseconds(), waited);
				previousCommits = CommittedPresentCount();
				if (succeeded) succeeded = presenter.PresentSync(impl_->renderer->backBufferTexture.Get(), region, true);
				impl_->presentLatencyWait.waitedMs += waited;
			}
			else if (impl_->UlwAsyncActive() || presenter.pending.active || presenter.hasAccumulated)
			{
				// 异步读回：Present 内的背压与即时完成的阻塞 Map 经帧外补等通道计入等待（design §5.7）。
				const UlwFrameTiming timing = impl_->MakeUlwTiming(QpcMilliseconds());
				double waitedMs = 0.0;
				succeeded = presenter.PresentAsync(impl_->renderer->backBufferTexture.Get(), region, presentFull, timing, waitedMs);
				impl_->presentLatencyWait.waitedMs += waitedMs;
				impl_->SyncUlwFuse();
				presenter.MaybeLogPipelineSummary(timing.nowMs, timing.refreshMs, timing.aligned);
			}
			else succeeded = presenter.PresentSync(
				impl_->renderer->backBufferTexture.Get(), region, presentFull); // ULW 需要 CPU 读回并调用 UpdateLayeredWindow。
			impl_->lastObservation = presenter.lastObservation;
			if (diagnostics) diagnostics->placeholderPct = presenter.committedPlaceholderPct;
			if (succeeded) impl_->dcompHandoffBarrier.Cancel();
			else impl_->SetFailure(E_FAIL);
		}
		else
		{
			const char* submitStage = "IDXGISwapChain1::Present1";
			if (clippedCount > clippedRects.size())
			{
				// 帧循环已在合成前折叠超限区域；其他调用方也必须已合成外接矩形。
				clippedRects[0] = dirtyBounds;
				clippedCount = 1;
			}
			UINT dirtyRectCount = 0;
			const auto regions = scroll ? dirtyRects : std::span<const RECT>(clippedRects.data(), clippedCount);
			HRESULT result = impl_->PresentSwapChain(regions,
				presentFull, dirtyRectCount, scroll, diagnostics, commitLayers); // GPU 路径直接 Present1，DWM 读取 alpha。
			impl_->lastSwapChainPresent = result; // 隐藏准备仍接受 OCCLUDED，显示后须核对原始结果。
			if (scroll && !presentFull && FAILED(result) && RejectScrollParameters(*scroll, impl_->scrollDisabled, result,
				impl_->graphics->device->GetDeviceRemovedReason()))
			{
				// 失败未推进交换链，调用方先重画全帧再重提。
				impl_->scrollReceipt.valid = false;
				DiagnosticOutput::Line(DiagnosticOutput::OutWarn)
					<< "[Draw3Diag][pan] scroll Present1 rejected; retrying full frame hr=0x"
					<< std::hex << static_cast<unsigned long>(result) << std::dec << std::endl;
				return false;
			}
			if (!impl_->environmentHandoff && impl_->dcompHandoffBarrier.Consume(
				IsGpuMode(impl_->activeMode), presentFull,
				SUCCEEDED(result), impl_->requestedOutputRevision))
			{
				// 仅输出交接的全帧等待 DWM 上屏；普通帧和 ULW 不进入此屏障。
				submitStage = "DwmFlush";
				auto& tree = impl_->directCompositionPresenter;
				if (tree.probe) tree.probe->commitsBeforeHandoffFlush = tree.commitCount;
				result = DwmFlush();
				if (FAILED(result))
				{
					// 恢复后的同 revision 全帧仍须建立屏障，不能把失败帧当作已上屏。
					impl_->dcompHandoffBarrier.Arm(impl_->requestedOutputRevision);
					DiagnosticOutput::Line(DiagnosticOutput::OutWarn) << "[Draw3Diag][handoff] DwmFlush failed"
						<< " target=Drawpad"
						<< " revision=" << impl_->requestedOutputRevision
						<< " contentRevision=" << contentRevision
						<< " result=0x" << std::hex << static_cast<unsigned long>(result)
						<< std::dec << std::endl;
				}
			}
			RecordDCompScrollReceipt(impl_->scrollReceipt, impl_->activeMode, target, dirtyRectCount, impl_->lastSwapChainPresent, result);
			// 隐藏准备接受 OCCLUDED，但只有真实 Present1 和交接都返回 S_OK 才推进提交计数。
			if (dirtyRectCount && CompletedSwapChainSubmit(impl_->lastSwapChainPresent, result) == S_OK)
			{
				++impl_->dcompPresents;
				impl_->lastDcompPresentMs = QpcMilliseconds();
			}
			succeeded = SUCCEEDED(result);
			impl_->lastObservation = {};
			impl_->lastObservation.usedDirtyRect = !presentFull && dirtyRectCount != 0;
			impl_->lastObservation.dirtyRectCount = dirtyRectCount;
			if (!succeeded || impl_->presentFailureLogged || !impl_->presentSuccessLogged ||
				impl_->lastLoggedOutputTarget != target)
			{
				if (!succeeded || StartupEnvironmentDiagnosticsEnabled())
				{
					// 失败始终记录（Error）；成功只在 Draw3 调试开关开启时写入 Draw3 通道。
					DiagnosticOutput::Line(succeeded ? DiagnosticOutput::Target{ DiagnosticOutput::Stream::Output, Inkeys::Log::Channel::Draw3 }
						: DiagnosticOutput::OutError) << "[Draw3Diag][present] mode="
						<< TransparentPresentModeName(impl_->activeMode)
						<< " target="
						<< (target == TransparentOutputTarget::SelectionUlw
							? "DrawpadPresentation" : "Drawpad")
						<< " hwnd=0x" << std::hex << reinterpret_cast<UINT_PTR>(impl_->windowTarget.primary)
						<< " size=" << std::dec << impl_->width << "x" << impl_->height
						<< " dirty=(" << dirtyBounds.left << "," << dirtyBounds.top << ","
						<< dirtyBounds.right << "," << dirtyBounds.bottom << ")"
						<< " dirtyRectCount=" << dirtyRectCount
						<< " full=" << (presentFull ? 1 : 0)
						<< " result=0x" << std::hex << static_cast<unsigned long>(result)
						<< std::dec
						<< (!succeeded && impl_->windowTarget.kind == TargetPresentationKind::OpaqueWindow ? " " : "")
						<< (!succeeded ? impl_->WhiteboardLogPrefix() : "") << std::endl;
				}
				impl_->lastLoggedOutputTarget = target;
			}
			if (!succeeded)
			{
				impl_->RecordFallback(submitStage, result);
				impl_->SetFailure(result);
			}
		}
		// 纯上层更新仍保留本轮物理输出诊断，工作区交接只记最近的画布帧。
		if (impl_->environmentHandoff && canvasFrame)
		{
			impl_->environmentFrameSubmitted = succeeded && presentFull && clippedCount &&
				CommittedPresentCount() != previousCommits;
			impl_->environmentFrameOccluded = !impl_->lastObservation.ulw && impl_->lastObservation.dirtyRectCount &&
				impl_->lastSwapChainPresent == DXGI_STATUS_OCCLUDED;
		}
		if (target == TransparentOutputTarget::SelectionUlw) impl_->lastObservation.dirtyRectCount = 1;
		impl_->lastObservation.dirtyBounds = dirtyBounds;
		impl_->lastObservation.outputTarget = target;
		impl_->lastObservation.outputRevision = impl_->requestedOutputRevision;
		impl_->lastObservation.presentedContentRevision = contentRevision;
		if (!succeeded && !impl_->presentFailureLogged)
		{
			DiagnosticOutput::Line(DiagnosticOutput::OutError) << "Present failed in mode " << TransparentPresentModeName(impl_->activeMode)
				<< (impl_->windowTarget.kind == TargetPresentationKind::OpaqueWindow ? " " : "")
				<< impl_->WhiteboardLogPrefix() << std::endl;
			impl_->presentFailureLogged = true;
		}
		if (succeeded)
		{
			impl_->presentFailureLogged = false;
			impl_->presentSuccessLogged = true;
		}
		return succeeded;
	}

	bool TransparentPresentationController::CanPresentScroll() const noexcept
	{
		return !impl_->scrollDisabled && !impl_->recoveryPending && impl_->swapChain &&
			IsDirectCompositionMode(impl_->activeMode) &&
			impl_->requestedOutputTarget == TransparentOutputTarget::PrimaryDrawpad;
	}

	DCompScrollReceipt TransparentPresentationController::ScrollReceipt() const noexcept
	{
		return impl_->scrollReceipt;
	}

	bool TransparentPresentationController::LastPresentWasSwapChainSuccess() const noexcept
	{
		// 空脏区早退和 OCCLUDED 都可能被视为功能成功，但不计入平移提交间隔。
		return impl_ && !impl_->lastObservation.ulw && impl_->lastObservation.dirtyRectCount != 0 &&
			impl_->lastSwapChainPresent == S_OK && !impl_->presentFailureLogged;
	}

	bool TransparentPresentationController::ConfirmShownFrame(TransparentOutputTarget target,
		std::uint64_t outputRevision, std::uint64_t contentRevision) noexcept
	{
		const auto& frame = impl_->lastObservation;
		const bool primary = target == TransparentOutputTarget::PrimaryDrawpad;
		const HWND hwnd = primary ? impl_->windowTarget.primary : impl_->windowTarget.auxiliary;
		if (!IsGpuMode(impl_->activeMode) || impl_->recoveryPending || impl_->presentFailureLogged ||
			target != impl_->requestedOutputTarget || outputRevision != impl_->requestedOutputRevision ||
			frame.outputTarget != target || frame.outputRevision != outputRevision ||
			frame.presentedContentRevision != contentRevision || !IsWindowVisible(hwnd)) return false;
		if (primary && impl_->lastSwapChainPresent != S_OK) return false;
		// DComp 的交换链已绑定到提交过的静态 visual；像素复呈不改变 visual tree。
		const HRESULT flushed = DwmFlush();
		if (FAILED(flushed)) impl_->scrollReceipt.valid = false;
		return SUCCEEDED(flushed) && IsWindowVisible(hwnd);
	}

	std::uint64_t TransparentPresentationController::AuxiliaryReadbackPayloadBytes() const noexcept
	{
		return impl_->selectionUlwPresenter.ReadbackPayloadBytes();
	}

	bool TransparentPresentationController::AuxiliaryReadbackNeedsFullPresent() const noexcept
	{
		return impl_->requestedOutputTarget == TransparentOutputTarget::SelectionUlw &&
			impl_->selectionUlwPresenter.needsFullReadback;
	}

	bool TransparentPresentationController::ReleaseAuxiliaryReadbackResources(
		TransparentOutputTarget target, std::uint64_t outputRevision,
		std::uint64_t contentRevision) noexcept
	{
		// 调用者已经取得 Window Service 隐藏回执；这里仅验证 owner 上的真实呈现版本。
		if (impl_->recoveryPending || !impl_->presentSuccessLogged || impl_->presentFailureLogged ||
			impl_->requestedOutputTarget != target || impl_->requestedOutputRevision != outputRevision ||
			impl_->lastObservation.outputTarget != target ||
			impl_->lastObservation.outputRevision != outputRevision ||
			impl_->lastObservation.presentedContentRevision != contentRevision ||
			(target == TransparentOutputTarget::SelectionUlw &&
				!impl_->selectionUlwPresenter.committedFullFrameClean)) return false;
		impl_->selectionUlwPresenter.ReleaseReadbackResources();
		return true;
	}

	FrameLatencyWaitReport TransparentPresentationController::PrepareFrameLatency(
		double targetFrameMs, bool countsTowardTrip)
	{
		FrameLatencyWaitReport report;
		if (!impl_) return report;
		if (std::isfinite(targetFrameMs) && targetFrameMs > 0.0) impl_->frameLatencyTargetMs = targetFrameMs;
		// 仅 DComp waitable 交换链输出到主画布时等待；ULW、辅助输出和待恢复状态立即返回。
		if (!impl_->frameLatencyGate.Enabled() || !impl_->frameLatencyWaitHandle || impl_->recoveryPending ||
			impl_->requestedOutputTarget != TransparentOutputTarget::PrimaryDrawpad) return report;
		if (impl_->frameLatencyGate.TokenHeld())
		{
			report.state = FrameLatencyWaitState::AlreadyHeld;
			return report;
		}
		// 窗口隐藏/最小化或输出交接屏障未完成时句柄可能长期不发信号：超时只计统计，不参与熔断。
		const bool countable = countsTowardTrip && impl_->dcompHandoffBarrier.pendingOutputRevision == 0 &&
			IsWindowVisible(impl_->windowTarget.primary) && !IsIconic(impl_->windowTarget.primary);
		if (!countable) impl_->frameLatencyGpuBusySinceMs = 0.0; // 5 秒忙计时不跨越排除区间
		const bool gpuIdle = impl_->PreviousFrameGpuIdle();
		const FrameLatencyWaitResult result = impl_->WaitFrameLatency(
			countable ? FrameLatencyTimeoutPolicy::Count : FrameLatencyTimeoutPolicy::Exclude, countable);
		report.waitedMs = result.waitedMs;
		if (gpuIdle) report.pacingWaitMs = result.waitedMs;
		report.timedOut = result.outcome == FrameLatencyWaitOutcome::TimedOut;
		report.state = result.outcome == FrameLatencyWaitOutcome::Signaled
			? FrameLatencyWaitState::Signaled : FrameLatencyWaitState::TimedOut;
		if (impl_->frameLatencyGate.ShouldTrip())
		{
			impl_->TripFrameLatency();
			report.state = FrameLatencyWaitState::Tripped;
		}
		return report;
	}

	FrameLatencyWaitReport TransparentPresentationController::ConsumePresentLatencyWait() noexcept
	{
		if (!impl_) return {};
		const FrameLatencyWaitReport report = impl_->presentLatencyWait;
		impl_->presentLatencyWait = {};
		return report;
	}

	bool TransparentPresentationController::RefreshAfterCompositionChanged()
	{
		bool succeeded = true;
		if (IsDwmBlurBehindMode(impl_->activeMode)) succeeded = impl_->UpdateWin7Dwm();
		if (IsOpaqueHwndMode(impl_->activeMode))
		{
			impl_->displayTimingSampleMs = 0.0;
			impl_->dwmBlurPresenter.phaseClock.Invalidate();
		}
		impl_->directCompositionPresenter.phaseClock.Invalidate();
		impl_->RefreshUlwCompositionState("composition-changed"); // WM_DWMCOMPOSITIONCHANGED / DPI 变化
		if (!succeeded) impl_->SetFailure(IsDwmBlurBehindMode(impl_->activeMode) ? impl_->fallbackResult : E_FAIL);
		return succeeded;
	}

	void TransparentPresentationController::SetUlwMultiStepCommitEnabled(bool enabled) noexcept
	{
		impl_->primaryUlwPresenter.multiStepCommitEnabled.store(enabled, std::memory_order_relaxed);
	}

	UlwFrameReport TransparentPresentationController::BeginUlwFrame(double frameStartMs, double targetFrameMs)
	{
		UlwFrameReport report;
		if (!impl_) return report;
		if (std::isfinite(targetFrameMs) && targetFrameMs > 0.0) impl_->ulwFrameIntervalMs = targetFrameMs;
		impl_->ulwFrameStartMs = frameStartMs;
		UlwDirtyRectPresenter& presenter = impl_->primaryUlwPresenter;
		if (!IsUlwMode(impl_->activeMode) || impl_->recoveryPending || !impl_->renderer ||
			impl_->requestedOutputTarget != TransparentOutputTarget::PrimaryDrawpad ||
			(!presenter.pending.active && !presenter.hasAccumulated)) return report;
		if (ManualLayerChanges()) return report; // 本轮上层提交会合并待完成槽与累计脏区。
		const UlwFrameTiming timing = impl_->MakeUlwTiming(QpcMilliseconds());
		report.failed = !presenter.ServiceFrameStart(impl_->renderer->backBufferTexture.Get(), timing, report.waitedMs);
		report.committedPlaceholderPct = presenter.committedPlaceholderPct;
		impl_->SyncUlwFuse();
		if (report.failed) impl_->SetFailure(E_FAIL);
		presenter.MaybeLogPipelineSummary(timing.nowMs, timing.refreshMs, timing.aligned);
		return report;
	}

	void TransparentPresentationController::DiscardUlwAccumulated() noexcept
	{
		if (!impl_) return;
		UlwDirtyRectPresenter& presenter = impl_->primaryUlwPresenter;
		if (!presenter.hasAccumulated) return;
		// 不 Map、不拷贝：最终纹理可能已被失败帧部分覆写。已冻结在槽里的提交仍有效，照常完成。
		presenter.ClearAccumulated();
		presenter.needsFullReadback = true;
	}

	UlwFrameReport TransparentPresentationController::ServiceUlwBeforeFrameWait()
	{
		UlwFrameReport report;
		if (!impl_) return report;
		UlwDirtyRectPresenter& presenter = impl_->primaryUlwPresenter;
		if (!IsUlwMode(impl_->activeMode) || impl_->recoveryPending || !impl_->renderer ||
			impl_->requestedOutputTarget != TransparentOutputTarget::PrimaryDrawpad || !presenter.hasAccumulated) return report;
		const UlwFrameTiming timing = impl_->MakeUlwTiming(QpcMilliseconds());
		report.failed = !presenter.ServiceFrameEnd(impl_->renderer->backBufferTexture.Get(), timing, report.waitedMs);
		report.committedPlaceholderPct = presenter.committedPlaceholderPct;
		impl_->SyncUlwFuse();
		if (report.failed) impl_->SetFailure(E_FAIL);
		return report;
	}

	UlwFrameReport TransparentPresentationController::CompleteUlwBeforeIdle(bool textureValid)
	{
		UlwFrameReport report;
		if (!impl_) return report;
		impl_->ulwFrameStartMs = 0.0; // 空闲期间的帧外 Present 不计入帧工作耗时
		UlwDirtyRectPresenter& presenter = impl_->primaryUlwPresenter;
		if (!IsUlwMode(impl_->activeMode) || impl_->recoveryPending || !impl_->renderer ||
			(!presenter.pending.active && !presenter.hasAccumulated)) return report;
		report.failed = !presenter.CompleteBeforeIdle(impl_->renderer->backBufferTexture.Get(),
			QpcMilliseconds(), report.waitedMs, textureValid);
		report.committedPlaceholderPct = presenter.committedPlaceholderPct;
		impl_->SyncUlwFuse();
		if (report.failed) impl_->SetFailure(E_FAIL);
		return report;
	}

	std::uint64_t TransparentPresentationController::CommittedPresentCount() const noexcept
	{
		if (!impl_) return 0;
		return impl_->dcompPresents + impl_->primaryUlwPresenter.completedUpdates + impl_->selectionUlwPresenter.completedUpdates;
	}

	double TransparentPresentationController::LastCommittedPresentMs() const noexcept
	{
		if (!impl_) return 0.0;
		return (std::max)({ impl_->lastDcompPresentMs, impl_->primaryUlwPresenter.lastUpdateMs,
			impl_->selectionUlwPresenter.lastUpdateMs });
	}

	CompositionTimingSample TransparentPresentationController::SampleDisplayTiming(double nowMs) noexcept
	{
		if (!impl_) return {};
		Impl& impl = *impl_;
		// 约每 250 ms 读一次 DWM 合成时序（与 CompositionClock 同频），不逐帧调用 DWM。
		if (impl.displayTimingSampleMs > 0.0 && nowMs >= impl.displayTimingSampleMs &&
			nowMs - impl.displayTimingSampleMs < kCompositionClockRereadMs)
			return impl.displayTiming;
		impl.displayTimingSampleMs = nowMs;
		impl.displayTiming = {};
		BOOL composing = FALSE;
		if (FAILED(DwmIsCompositionEnabled(&composing)) || !composing) return impl.displayTiming;
		const CompositionTimingSample sample = Impl::SampleCompositionTiming();
		if (sample.valid && std::isfinite(sample.vblankMs) && sample.periodMs >= kCompositionClockMinPeriodMs &&
			sample.periodMs <= kCompositionClockMaxPeriodMs)
			impl.displayTiming = sample;
		return impl.displayTiming;
	}

	double TransparentPresentationController::DiagnosticDisplayRefreshHz(double nowMs) noexcept
	{
		if (!impl_) return 0.0;
		Impl& impl = *impl_;
		const HWND window = impl.requestedOutputTarget == TransparentOutputTarget::SelectionUlw
			? impl.windowTarget.auxiliary : impl.windowTarget.primary;
		if (!window) return 0.0;
		if (window == impl.diagnosticRefreshWindow && impl.diagnosticRefreshSampleMs > 0.0 &&
			nowMs >= impl.diagnosticRefreshSampleMs &&
			nowMs - impl.diagnosticRefreshSampleMs < kCompositionClockRereadMs)
			return impl.diagnosticRefreshHz;

		const DWORD previousError = GetLastError();
		MONITORINFOEXW monitor = {};
		monitor.cbSize = sizeof(monitor);
		const HMONITOR handle = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
		const bool hasMonitor = handle && GetMonitorInfoW(handle, &monitor);
		// 桌面 DWM 时序保留小数；副屏采用其当前模式，避免混用主屏节拍。
		const CompositionTimingSample timing = !hasMonitor || (monitor.dwFlags & MONITORINFOF_PRIMARY)
			? Impl::SampleCompositionTiming() : CompositionTimingSample{};
		const bool validTiming = timing.valid && timing.periodMs >= kCompositionClockMinPeriodMs &&
			timing.periodMs <= kCompositionClockMaxPeriodMs;
		impl.diagnosticRefreshHz = validTiming ? 1000.0 / timing.periodMs
			: hasMonitor ? MonitorModeRefreshHz(monitor.szDevice) : 0.0;
		impl.diagnosticRefreshWindow = window;
		impl.diagnosticRefreshSampleMs = nowMs;
		SetLastError(previousError);
		return impl.diagnosticRefreshHz;
	}

	std::optional<double> TransparentPresentationController::ManualLayerDeadlineMs(double startMs, double expectedMs) noexcept
	{
		auto& p = *impl_;
		if (IsUlwMode(p.activeMode) ? !p.options.enableUlwCompositionAlign :
			(!IsOpaqueHwndMode(p.activeMode) && (!IsDwmBlurBehindMode(p.activeMode) || !p.options.enableWin7DwmCompositionAlign))) return {};
		CompositionClock clock;
		clock.Update(SampleDisplayTiming(startMs), startMs);
		return clock.Valid() ? std::optional<double>{clock.DeadlineAtOrAfter(startMs + expectedMs)} : std::nullopt;
	}

	double TransparentPresentationController::FramePhaseAdjustMs(double frameStartMs, double intervalMs, double workMs)
	{
		// 只调整固定帧截止等待的目标；打断式唤醒（Down/Up 等）仍立即返回，不等对齐。
		if (!impl_ || impl_->recoveryPending) return 0.0;
		// DComp 与 Win7dwm 都是“Present 写入、下一次 DWM 合成上屏”，用同一相位算法把帧完成贴近合成截止；
		// 两者只差时钟来源：DComp 读 GetFrameStatistics，Win7dwm 读 DwmGetCompositionTimingInfo（Win7 无 DComp）。
		const bool dcomp = IsDirectCompositionMode(impl_->activeMode);
		const bool opaqueHwnd = IsOpaqueHwndMode(impl_->activeMode);
		const bool win7Dwm = IsDwmBlurBehindMode(impl_->activeMode) || opaqueHwnd;
		if (dcomp || win7Dwm)
		{
			auto& dcompPresenter = impl_->directCompositionPresenter;
			auto& dwmPresenter = impl_->dwmBlurPresenter;
			const bool enabled = dcomp
				? impl_->options.enableDcompCompositionAlign && dcompPresenter.compositionDevice
				: (opaqueHwnd || (impl_->options.enableWin7DwmCompositionAlign && dwmPresenter.window)) && impl_->swapChain;
			if (!enabled || impl_->requestedOutputTarget != TransparentOutputTarget::PrimaryDrawpad) return 0.0;
			auto& clock = dcomp ? dcompPresenter.phaseClock : dwmPresenter.phaseClock;
			if (clock.NeedsRefresh(frameStartMs))
			{
				CompositionTimingSample sample = {};
				HRESULT statsResult = S_OK;
				if (dcomp)
				{
					DCOMPOSITION_FRAME_STATISTICS stats = {};
					statsResult = dcompPresenter.compositionDevice->GetFrameStatistics(&stats);
					if (SUCCEEDED(statsResult))
						sample = DcompTimingSample(stats.nextEstimatedFrameTime.QuadPart, stats.currentTime.QuadPart,
							stats.timeFrequency.QuadPart, stats.currentCompositionRate.Numerator, stats.currentCompositionRate.Denominator);
				}
				else sample = opaqueHwnd ? SampleDisplayTiming(frameStartMs) : Impl::SampleCompositionTiming();
				// 失败仅让时钟本轮失效，下一采样周期再试，与 waitable 的超时/熔断分开。
				clock.Update(sample, frameStartMs);
				const double shiftMs = DcompPhaseAdjustMs(frameStartMs + intervalMs, intervalMs, workMs, clock);
				// 仅在重读时序时记录样本，便于对照开关状态和实际修正量。
				DiagnosticOutput::Line() << (dcomp ? "[Draw3Diag][dcomp-align] valid=" : "[Draw3Diag][win7dwm-align] valid=")
					<< clock.Valid() << " hr=" << statsResult
					<< " periodMs=" << clock.PeriodMs() << " frameIntervalMs=" << intervalMs << " shiftMs=" << shiftMs << std::endl;
				// 等待接口接收相对时长，采样占用的帧预算必须扣除，即使本次统计无效。
				const double elapsedAfterWorkMs = (std::max)(0.0, QpcMilliseconds() - (frameStartMs + workMs));
				return shiftMs - elapsedAfterWorkMs;
			}
			return DcompPhaseAdjustMs(frameStartMs + intervalMs, intervalMs, workMs, clock);
		}
		if (!impl_->UlwAsyncActive() || !impl_->ulwTimingAligned) return 0.0;
		return impl_->primaryUlwPresenter.planner.PhaseAdjustMs(frameStartMs + impl_->ulwFrameIntervalMs,
			impl_->ulwFrameIntervalMs, impl_->compositionClock);
	}

	bool TransparentPresentationController::D2DAvailable() const noexcept
	{
		return impl_ && impl_->graphics && impl_->graphics->d2dContext;
	}

	HRESULT TransparentPresentationController::DrawD2DToTexture(ID3D11Texture2D* target,
		const std::function<HRESULT(ID2D1DeviceContext*, std::uint64_t)>& draw)
	{
		if (!impl_->renderer || !impl_->graphics) return E_UNEXPECTED;
		const HRESULT hr = impl_->renderer->DrawD2DToTexture(*impl_->graphics, target, draw);
		if (IsGraphicsDeviceLostError(hr)) MarkRuntimeFailure(hr);
		return hr;
	}

	void TransparentPresentationController::MarkRuntimeFailure(HRESULT result) noexcept
	{
		if (impl_) impl_->SetFailure(result);
	}

	bool TransparentPresentationController::RecoveryPending() const noexcept
	{
		return impl_ && impl_->recoveryPending;
	}

	HRESULT TransparentPresentationController::LastFailure() const noexcept
	{
		return impl_ ? impl_->lastFailure : E_FAIL;
	}

	Targets::WhiteboardRoute TransparentPresentationController::WhiteboardRouteResult() const noexcept
	{
		return impl_->boardRoute;
	}

	TransparentPresentMode TransparentPresentationController::ActiveMode() const
	{
		return impl_->activeMode;
	}

	TransparentPresentationEffectiveState TransparentPresentationController::EffectiveState() const noexcept
	{
		TransparentPresentationEffectiveState state;
		if (!impl_) return state;
		const Impl& impl = *impl_;
		state.mode = impl.activeMode;
		state.warpDevice = impl.graphics && impl.graphics->driverType == D3D_DRIVER_TYPE_WARP;
		state.waitableWait = IsDirectCompositionMode(impl.activeMode) &&
			impl.frameLatencyWaitHandle && impl.frameLatencyGate.Enabled();
		// 不用 UlwAsyncActive()：它随选择模式输出目标翻转，签名只描述主画布。
		state.ulwAsyncReadback = IsUlwMode(impl.activeMode) && impl.options.enableUlwAsyncReadback && !impl.ulwAsyncFused;
		state.ulwCompositionAlign = state.ulwAsyncReadback && impl.options.enableUlwCompositionAlign && impl.dwmComposing;
		state.dcompCompositionAlign = IsDirectCompositionMode(impl.activeMode) && impl.options.enableDcompCompositionAlign;
		state.win7DwmCompositionAlign = IsDwmBlurBehindMode(impl.activeMode) && impl.options.enableWin7DwmCompositionAlign;
		return state;
	}

	FrameOverlaySummary TransparentPresentationController::LastFrameOverlaySummary() const noexcept
	{
		return impl_->lastFrameOverlays;
	}

	TransparentPresentObservation TransparentPresentationController::LastPresentObservation() const
	{
		TransparentPresentObservation observation = impl_->lastObservation;
		if (observation.ulw && observation.outputTarget == TransparentOutputTarget::PrimaryDrawpad)
			observation.dirtyRectCount = impl_->primaryUlwPresenter.lastCommittedRectCount;
		return observation;
	}

	bool TransparentPresentationController::IsGpuTransparentComposition() const
	{
		return impl_->windowTarget.kind == TargetPresentationKind::TransparentOverlay && IsGpuMode(impl_->activeMode);
	}

	IDXGISwapChain1* TransparentPresentationController::SwapChain() const
	{
		return impl_->swapChain.Get();
	}

	int RunUlwDirtyCopyBenchmark() noexcept
	{
		try
		{
			constexpr BYTE inputAlphas[] = { 0, 127, 128, 254, 255 };
			constexpr BYTE expectedAlphas[] = { 1, 128, 128, 254, 255 };
			for (size_t index = 0; index < ARRAYSIZE(inputAlphas); ++index)
			{
				if (ComposePrimaryHitUnderlayAlpha(inputAlphas[index]) != expectedAlphas[index])
				{
					std::fputs("UlwDirtyCopyBenchmark hit-underlay alpha formula mismatch\n", stderr);
					return 1;
				}
			}

			// 验证首帧、dirty 绘制/擦除/再落笔和 DIB 重建；选择输出不合成命中底层。
			std::vector<BYTE> sequenceSource(2 * 4, 0);
			std::vector<BYTE> sequenceDib(2 * 4, 0);
			const auto copySequence = [](const std::vector<BYTE>& source, std::vector<BYTE>& dib,
				int width, RECT dirty, bool presentFull, bool applyPrimaryHitUnderlay)
			{
				return CopyAndInspectUlwDirtyRows(source.data(), static_cast<size_t>(width) * 4,
					dib.data(), width, 1, dirty, presentFull, applyPrimaryHitUnderlay, [] {});
			};
			const UlwDirtyCopyResult initialClear = copySequence(sequenceSource, sequenceDib,
				2, RECT{ 0, 0, 2, 1 }, true, true);
			if (!initialClear.allZeroAlpha || !initialClear.fullFrameAllZeroAlpha ||
				sequenceDib[3] != 1 || sequenceDib[7] != 1)
			{
				std::fputs("UlwDirtyCopyBenchmark primary full clear mismatch\n", stderr);
				return 1;
			}

			sequenceSource[0] = 32;
			sequenceSource[3] = 64;
			const UlwDirtyCopyResult firstStroke = copySequence(sequenceSource, sequenceDib,
				2, RECT{ 0, 0, 1, 1 }, false, true);
			if (firstStroke.allZeroAlpha || sequenceDib[0] != 32 || sequenceDib[3] != 65 ||
				sequenceDib[7] != 1)
			{
				std::fputs("UlwDirtyCopyBenchmark primary dirty stroke mismatch\n", stderr);
				return 1;
			}

			sequenceSource[0] = 0;
			sequenceSource[3] = 0;
			const UlwDirtyCopyResult erasedStroke = copySequence(sequenceSource, sequenceDib,
				2, RECT{ 0, 0, 1, 1 }, false, true);
			if (!erasedStroke.allZeroAlpha || sequenceDib[3] != 1)
			{
				std::fputs("UlwDirtyCopyBenchmark primary dirty erase mismatch\n", stderr);
				return 1;
			}

			sequenceSource[0] = 24;
			sequenceSource[3] = 127;
			const UlwDirtyCopyResult redrawnAfterErase = copySequence(sequenceSource, sequenceDib,
				2, RECT{ 0, 0, 1, 1 }, false, true);
			if (redrawnAfterErase.allZeroAlpha || sequenceDib[0] != 24 ||
				sequenceDib[3] != 128 || sequenceDib[7] != 1 ||
				sequenceSource[3] != 127)
			{
				std::fputs("UlwDirtyCopyBenchmark primary redraw after erase mismatch\n", stderr);
				return 1;
			}

			sequenceSource.assign(3 * 4, 0);
			sequenceDib.assign(3 * 4, 0); // 模拟 resize 后重建的 DIB。
			const UlwDirtyCopyResult resizedClear = copySequence(sequenceSource, sequenceDib,
				3, RECT{ 0, 0, 3, 1 }, true, true);
			if (!resizedClear.fullFrameAllZeroAlpha || sequenceDib[3] != 1 ||
				sequenceDib[7] != 1 || sequenceDib[11] != 1)
			{
				std::fputs("UlwDirtyCopyBenchmark resized primary clear mismatch\n", stderr);
				return 1;
			}

			sequenceSource[8] = 255;
			sequenceSource[11] = 255;
			copySequence(sequenceSource, sequenceDib, 3, RECT{ 2, 0, 3, 1 }, false, true);
			if (sequenceDib[8] != 255 || sequenceDib[11] != 255)
			{
				std::fputs("UlwDirtyCopyBenchmark primary redraw after resize mismatch\n", stderr);
				return 1;
			}

			sequenceSource.assign(3 * 4, 0);
			sequenceDib.assign(3 * 4, 0);
			copySequence(sequenceSource, sequenceDib, 3, RECT{ 0, 0, 3, 1 }, true, false);
			if (sequenceDib[3] != 0 || sequenceDib[7] != 0 || sequenceDib[11] != 0)
			{
				std::fputs("UlwDirtyCopyBenchmark selection transparency mismatch\n", stderr);
				return 1;
			}

			// 诊断只统计非原点脏区，忽略 RowPitch padding 与区外像素；覆盖黑墨/白光标及底层 alpha。
			constexpr int diagnosticWidth = 5;
			constexpr int diagnosticHeight = 4;
			constexpr size_t diagnosticPitch = diagnosticWidth * 4 + 8;
			const RECT diagnosticDirty{ 1, 1, 3, 3 };
			const auto rectEquals = [](RECT actual, RECT expected)
			{
				return actual.left == expected.left && actual.top == expected.top &&
					actual.right == expected.right && actual.bottom == expected.bottom;
			};
			for (int pattern = 0; pattern < 4; ++pattern)
			{
				std::vector<BYTE> source(diagnosticPitch * diagnosticHeight, 0xC7);
				for (LONG y = diagnosticDirty.top; y < diagnosticDirty.bottom; ++y)
					std::memset(source.data() + static_cast<size_t>(y) * diagnosticPitch + 4, 0, 8);
				const auto setPixel = [&](LONG x, LONG y, BYTE color, BYTE alpha)
				{
					BYTE* pixel = source.data() + static_cast<size_t>(y) * diagnosticPitch + x * 4;
					pixel[0] = pixel[1] = pixel[2] = color;
					pixel[3] = alpha;
				};
				if (pattern == 1) setPixel(2, 1, 0, 127); // 黑色笔迹：RGB 全零不能代表没有笔迹。
				if (pattern == 2)
				{
					setPixel(1, 2, 127, 127);
					setPixel(2, 2, 255, 255); // 白色光标最高 alpha 样本。
				}
				if (pattern == 3) setPixel(1, 1, 1, 0); // 底层可能修正最终预乘合法性，原始异常仍需可见。
				const std::vector<BYTE> originalSource = source;
				for (bool underlay : { false, true })
				{
					std::vector<BYTE> dib(diagnosticWidth * diagnosticHeight * 4, 0xA5);
					std::vector<BYTE> withoutDiagnostic = dib;
					UlwPixelDiagnostic pixels;
					bool unmapped = false;
					const UlwDirtyCopyResult result = CopyAndInspectUlwDirtyRows<true>(source.data(),
						diagnosticPitch, dib.data(), diagnosticWidth, diagnosticHeight, diagnosticDirty,
						false, underlay, [&] { unmapped = true; }, &pixels);
					const UlwDirtyCopyResult plain = CopyAndInspectUlwDirtyRows(source.data(),
						diagnosticPitch, withoutDiagnostic.data(), diagnosticWidth, diagnosticHeight,
						diagnosticDirty, false, underlay, [] {});
					const size_t sourceNonzero = pattern == 1 ? 1 : (pattern == 2 ? 2 : 0);
					const size_t rgbNonzero = pattern == 2 ? 2 : (pattern == 3 ? 1 : 0);
					const BYTE sourceMaxAlpha = pattern == 1 ? 127 : (pattern == 2 ? 255 : 0);
					const BYTE maxColor = pattern == 2 ? 255 : (pattern == 3 ? 1 : 0);
					const RECT sourceBounds = pattern == 1 ? RECT{ 2, 1, 3, 2 } :
						(pattern == 2 ? RECT{ 1, 2, 3, 3 } : RECT{});
					const POINT sample = pattern == 1 ? POINT{ 2, 1 } :
						(pattern == 2 ? POINT{ 2, 2 } : POINT{ 1, 1 });
					const BYTE finalMaxAlpha = underlay ? ComposePrimaryHitUnderlayAlpha(sourceMaxAlpha) : sourceMaxAlpha;
					const size_t sourceOffset = static_cast<size_t>(sample.y) * diagnosticPitch + sample.x * 4;
					const size_t finalOffset = (static_cast<size_t>(sample.y) * diagnosticWidth + sample.x) * 4;
					if (!unmapped || pixels.pixelCount != 4 ||
						pixels.source.alphaNonzero != sourceNonzero ||
						pixels.finalDib.alphaNonzero != (underlay ? 4 : sourceNonzero) ||
						pixels.source.rgbNonzero != rgbNonzero || pixels.finalDib.rgbNonzero != rgbNonzero ||
						pixels.source.maxBgra[3] != sourceMaxAlpha || pixels.finalDib.maxBgra[3] != finalMaxAlpha ||
						!rectEquals(pixels.source.alphaBounds, sourceBounds) ||
						!rectEquals(pixels.finalDib.alphaBounds, underlay ? diagnosticDirty : sourceBounds) ||
						pixels.source.premultipliedAlphaValid != (pattern != 3) ||
						pixels.finalDib.premultipliedAlphaValid != (pattern != 3 || underlay) ||
						pixels.samplePosition.x != sample.x || pixels.samplePosition.y != sample.y ||
						std::memcmp(pixels.sampleSourceBgra, source.data() + sourceOffset, 4) != 0 ||
						std::memcmp(pixels.sampleFinalBgra, dib.data() + finalOffset, 4) != 0 ||
						source != originalSource || dib != withoutDiagnostic ||
						result.allZeroAlpha != (sourceNonzero == 0) || result.fullFrameAllZeroAlpha ||
						result.allZeroAlpha != plain.allZeroAlpha ||
						result.premultipliedAlphaValid != plain.premultipliedAlphaValid ||
						result.fullFrameAllZeroAlpha != plain.fullFrameAllZeroAlpha)
					{
						std::fprintf(stderr, "UlwDirtyCopyBenchmark pixel diagnostic mismatch pattern=%d underlay=%d\n",
							pattern, underlay ? 1 : 0);
						return 1;
					}
					for (size_t channel = 0; channel < 3; ++channel)
					{
						if (pixels.source.maxBgra[channel] != maxColor || pixels.finalDib.maxBgra[channel] != maxColor)
						{
							std::fputs("UlwDirtyCopyBenchmark diagnostic color maxima mismatch\n", stderr);
							return 1;
						}
					}
				}
			}
			std::fputs("UlwDirtyCopyBenchmark pixel_diagnostics=PASS cases=8\n", stdout);

			// 单遍 SIMD 与原两遍标量逐字节对照：随机像素（含 α=0/127/128/255 与非法预乘）、各种宽度/起点/行尾、主画布与辅助两种。
			{
				std::uint32_t seed = 0x13579BDFu;
				const auto nextRandom = [&seed]() noexcept
				{
					seed = seed * 1664525u + 1013904223u;
					return seed >> 8;
				};
				size_t cases = 0;
				for (int width = 1; width <= 37; ++width)
				{
					for (int left = 0; left <= 5; ++left)
					{
						for (bool underlay : { false, true })
						{
							for (int flavor = 0; flavor < 3; ++flavor)
							{
								const int dibWidth = left + width + 3;
								constexpr int rows = 3;
								const size_t rowPitch = static_cast<size_t>(dibWidth) * 4 + 4 * (flavor + 1);
								std::vector<BYTE> source(rowPitch * rows);
								for (size_t offset = 0; offset < source.size(); offset += 4)
								{
									static constexpr BYTE edgeAlphas[] = { 0, 1, 126, 127, 128, 129, 254, 255 };
									const std::uint32_t random = nextRandom();
									// flavor 0：全透明；1：合法预乘；2：随机（含非法预乘）。
									const BYTE alpha = flavor == 0 ? 0 : (random & 1) ? edgeAlphas[(random >> 1) & 7] : static_cast<BYTE>(random >> 4);
									source[offset + 3] = alpha;
									for (size_t channel = 0; channel < 3; ++channel)
									{
										const BYTE value = static_cast<BYTE>(nextRandom());
										source[offset + channel] = flavor == 2 ? value : (alpha ? static_cast<BYTE>(value % (alpha + 1)) : 0);
									}
								}
								std::vector<BYTE> simdDib(static_cast<size_t>(dibWidth) * rows * 4, 0x5A);
								std::vector<BYTE> scalarDib = simdDib;
								const RECT dirty{ left, 0, left + width, rows };
								const UlwDirtyCopyResult simd = CopyAndInspectUlwDirtyRows(source.data(), rowPitch,
									simdDib.data(), dibWidth, rows, dirty, false, underlay, [] {});
								const UlwDirtyCopyResult scalar = CopyAndInspectUlwDirtyRows<false, true>(source.data(), rowPitch,
									scalarDib.data(), dibWidth, rows, dirty, false, underlay, [] {});
								if (simdDib != scalarDib || simd.allZeroAlpha != scalar.allZeroAlpha ||
									simd.premultipliedAlphaValid != scalar.premultipliedAlphaValid ||
									simd.fullFrameAllZeroAlpha != scalar.fullFrameAllZeroAlpha)
								{
									std::fprintf(stderr, "UlwDirtyCopyBenchmark simd/scalar mismatch width=%d left=%d underlay=%d flavor=%d\n",
										width, left, underlay ? 1 : 0, flavor);
									return 1;
								}
								++cases;
							}
						}
					}
				}
				std::fprintf(stdout, "UlwDirtyCopyBenchmark simd_equivalence=PASS cases=%zu simd=%d\n",
					cases, kUlwSimdCopyAvailable ? 1 : 0);
			}

			enum class PixelPattern { Mixed, Transparent, Half, InvalidAlpha };
			struct Scenario
			{
				const char* name;
				int width;
				int height;
				RECT dirty;
				bool presentFull;
				PixelPattern pattern;
				bool applyPrimaryHitUnderlay;
				bool allZeroAlpha;
				bool premultipliedAlphaValid;
				bool fullFrameAllZeroAlpha;
			};
			constexpr Scenario scenarios[] = {
				{ "full_mixed", 1920, 1080, { 0, 0, 1920, 1080 }, true,
					PixelPattern::Mixed, true, false, true, false },
				{ "partial_256", 1920, 1080, { 480, 304, 736, 560 }, false,
					PixelPattern::Mixed, true, false, true, false },
				{ "narrow_long", 1920, 1080, { 951, 0, 959, 1080 }, false,
					PixelPattern::Mixed, false, false, true, false },
				{ "full_transparent", 1920, 1080, { 0, 0, 1920, 1080 }, true,
					PixelPattern::Transparent, true, true, true, true },
				{ "partial_transparent", 1920, 1080, { 480, 304, 736, 560 }, false,
					PixelPattern::Transparent, false, true, true, false },
				{ "partial_half", 1920, 1080, { 480, 304, 736, 560 }, false,
					PixelPattern::Half, true, false, true, false },
				{ "partial_invalid_alpha", 1920, 1080, { 480, 304, 736, 560 }, false,
					PixelPattern::InvalidAlpha, true, false, false, false },
			};
			constexpr int warmupBlocks = 16;
			constexpr int measuredBlocks = 128;
			LARGE_INTEGER frequency = {};
			if (!QueryPerformanceFrequency(&frequency) || frequency.QuadPart <= 0) return 1;
			std::fprintf(stdout,
				"UlwDirtyCopyBenchmark variants=simd_single_pass,scalar_two_pass metric=cpu_copy_plus_alpha_scan sample=single_call warmup_blocks=%d measured_blocks=%d qpc_frequency=%lld\n",
				warmupBlocks, measuredBlocks, static_cast<long long>(frequency.QuadPart));

			for (const Scenario& scenario : scenarios)
			{
				const size_t dibStride = static_cast<size_t>(scenario.width) * 4;
				const size_t rowPitch = dibStride + 64; // 固定 padding 覆盖 staging RowPitch 与 DIB stride 不同的情况。
				std::vector<BYTE> source(rowPitch * static_cast<size_t>(scenario.height), 0xC7);
				std::vector<BYTE> initial(dibStride * static_cast<size_t>(scenario.height));
				std::vector<BYTE> expected(initial.size());
				std::vector<BYTE> dib(initial.size());
				for (size_t offset = 0; offset < initial.size(); offset += 4)
				{
					initial[offset] = 0xA5;
					initial[offset + 1] = 0x5A;
					initial[offset + 2] = 0x3C;
					initial[offset + 3] = 0; // 脏区外故意留无效预乘色，发现误扫全 DIB。
				}
				for (int y = 0; y < scenario.height; ++y)
				{
					for (int x = 0; x < scenario.width; ++x)
					{
						BYTE* pixel = source.data() + static_cast<size_t>(y) * rowPitch +
							static_cast<size_t>(x) * 4;
						const BYTE alpha = scenario.pattern == PixelPattern::Transparent ? 0 :
							(scenario.pattern == PixelPattern::Mixed ? static_cast<BYTE>(64 + (x + y) % 192) : 128);
						pixel[3] = alpha;
						pixel[0] = static_cast<BYTE>((x * 13 + y * 7) % (alpha + 1));
						pixel[1] = static_cast<BYTE>((x * 5 + y * 11) % (alpha + 1));
						pixel[2] = static_cast<BYTE>((x * 3 + y * 17) % (alpha + 1));
						if (scenario.pattern == PixelPattern::InvalidAlpha &&
							x == (scenario.dirty.left + scenario.dirty.right) / 2 &&
							y == (scenario.dirty.top + scenario.dirty.bottom) / 2)
							pixel[0] = 129;
					}
				}
				expected = initial;
				const size_t copyBytes = static_cast<size_t>(scenario.dirty.right - scenario.dirty.left) * 4;
				for (LONG y = scenario.dirty.top; y < scenario.dirty.bottom; ++y)
				{
					const size_t sourceOffset = static_cast<size_t>(y) * rowPitch +
						static_cast<size_t>(scenario.dirty.left) * 4;
					const size_t destinationOffset = static_cast<size_t>(y) * dibStride +
						static_cast<size_t>(scenario.dirty.left) * 4;
					std::memcpy(expected.data() + destinationOffset, source.data() + sourceOffset, copyBytes);
					if (scenario.applyPrimaryHitUnderlay)
					{
						for (LONG x = scenario.dirty.left; x < scenario.dirty.right; ++x)
						{
							BYTE* pixel = expected.data() + destinationOffset +
								static_cast<size_t>(x - scenario.dirty.left) * 4;
							pixel[3] = ComposePrimaryHitUnderlayAlpha(pixel[3]);
						}
					}
				}

				// 两种实现各测一遍：simd_single_pass 为生产路径，scalar_two_pass 为原两遍标量（基准与回退）。
				for (const bool scalarVariant : { false, true })
				{
					const char* variantName = scalarVariant ? "scalar_two_pass" : "simd_single_pass";
					long long totalTicks = 0;
					long long minimumTicks = (std::numeric_limits<long long>::max)();
					for (int block = 0; block < warmupBlocks + measuredBlocks; ++block)
					{
						std::copy(initial.begin(), initial.end(), dib.begin());
						UlwDirtyCopyResult result;
						ULONG64 startCycles = 0;
						ULONG64 stopCycles = 0;
						bool cyclesAvailable = QueryThreadCycleTime(GetCurrentThread(), &startCycles) != FALSE;
						LARGE_INTEGER start = {};
						LARGE_INTEGER stop = {};
						if (!QueryPerformanceCounter(&start)) return 1;
						result = scalarVariant
							? CopyAndInspectUlwDirtyRows<false, true>(source.data(), rowPitch, dib.data(),
								scenario.width, scenario.height, scenario.dirty, scenario.presentFull,
								scenario.applyPrimaryHitUnderlay, [] {})
							: CopyAndInspectUlwDirtyRows(source.data(), rowPitch, dib.data(),
								scenario.width, scenario.height, scenario.dirty, scenario.presentFull,
								scenario.applyPrimaryHitUnderlay, [] {});
						if (!QueryPerformanceCounter(&stop)) return 1;
						cyclesAvailable = cyclesAvailable &&
							QueryThreadCycleTime(GetCurrentThread(), &stopCycles) != FALSE;
						if (result.allZeroAlpha != scenario.allZeroAlpha ||
							result.premultipliedAlphaValid != scenario.premultipliedAlphaValid ||
							result.fullFrameAllZeroAlpha != scenario.fullFrameAllZeroAlpha ||
							std::memcmp(dib.data(), expected.data(), dib.size()) != 0)
						{
							std::fprintf(stderr, "UlwDirtyCopyBenchmark mismatch scenario=%s variant=%s block=%d\n",
								scenario.name, variantName, block);
							return 1;
						}
						if (block < warmupBlocks) continue;
						const long long ticks = static_cast<long long>(stop.QuadPart - start.QuadPart);
						totalTicks += ticks;
						minimumTicks = (std::min)(minimumTicks, ticks);
						std::uint64_t hash = 14695981039346656037ull;
						for (BYTE value : dib) hash = (hash ^ value) * 1099511628211ull;
						for (BYTE flag : { static_cast<BYTE>(result.allZeroAlpha),
							static_cast<BYTE>(result.premultipliedAlphaValid),
							static_cast<BYTE>(result.fullFrameAllZeroAlpha) })
							hash = (hash ^ flag) * 1099511628211ull;
						std::fprintf(stdout,
							"UlwDirtyCopyBenchmark scenario=%s variant=%s block=%d iterations=1 qpc_ticks=%lld cycles_available=%d thread_cycles=%llu hash=%016llx all_zero=%d premul_valid=%d full_zero=%d\n",
							scenario.name, variantName, block - warmupBlocks + 1,
							ticks, cyclesAvailable ? 1 : 0,
							static_cast<unsigned long long>(cyclesAvailable ? stopCycles - startCycles : 0),
							static_cast<unsigned long long>(hash), result.allZeroAlpha ? 1 : 0,
							result.premultipliedAlphaValid ? 1 : 0, result.fullFrameAllZeroAlpha ? 1 : 0);
					}
					const double ticksToMicroseconds = 1000000.0 / static_cast<double>(frequency.QuadPart);
					std::fprintf(stdout, "UlwDirtyCopyBenchmark summary scenario=%s variant=%s avg_us=%.2f min_us=%.2f\n",
						scenario.name, variantName, static_cast<double>(totalTicks) / measuredBlocks * ticksToMicroseconds,
						static_cast<double>(minimumTicks) * ticksToMicroseconds);
				}
			}
			std::fflush(stdout);
			return 0;
		}
		catch (const std::exception& error)
		{
			std::fprintf(stderr, "UlwDirtyCopyBenchmark exception: %s\n", error.what());
			return 2;
		}
		catch (...)
		{
			std::fputs("UlwDirtyCopyBenchmark unknown exception\n", stderr);
			return 2;
		}
	}

	bool CheckDCompScrollReceiptRules(IDXGISwapChain1* chain) noexcept
	{
		constexpr auto primary = TransparentOutputTarget::PrimaryDrawpad;
		constexpr auto dcomp = TransparentPresentMode::DirectCompositionVisualTree;
		// 用内核事件走生产等待入口。真实链用例还会经过实际的空脏区早退。
		try
		{
			TransparentPresentationController presenter;
			auto& state = *presenter.impl_;
			state.scrollReceipt.Presented(S_OK);
			state.frameLatencyWaitHandle = CreateEventW(nullptr, FALSE, TRUE, nullptr);
			if (!state.frameLatencyWaitHandle) return false;
			state.frameLatencyGate.Enable();
			const auto signaled = presenter.PrepareFrameLatency(8.0, false).state;
			const auto held = presenter.PrepareFrameLatency(8.0, false).state;
			state.CloseFrameLatencyHandle();
			if (signaled != FrameLatencyWaitState::Signaled || held != FrameLatencyWaitState::AlreadyHeld) return false;
			if (chain)
			{
				state.swapChain = chain;
				if (!presenter.Present(std::span<const RECT>{}, false)) return false;
			}
			if (!state.scrollReceipt.valid || state.scrollReceipt.sequence != 1) return false;
			const auto originalSurface = state.scrollReceipt.surfaceGeneration;
			if (!presenter.Resize(state.width, state.height) || state.scrollReceipt.valid ||
				state.scrollReceipt.surfaceGeneration == originalSurface || presenter.SwapChain() != chain) return false;
			state.scrollReceipt.Presented(S_OK);
			presenter.MarkRuntimeFailure(DXGI_ERROR_DEVICE_REMOVED);
			if (state.scrollReceipt.valid || !presenter.RecoveryPending()) return false;
		}
		catch (...) { return false; }
		DCompScrollReceipt receipt{};
		RecordDCompScrollReceipt(receipt, dcomp, primary, 1, S_OK, S_OK);
		if (!receipt.valid || receipt.sequence != 1) return false;
		RecordDCompScrollReceipt(receipt, dcomp, primary, 0, S_OK, S_OK); // 空 dirty / 尚未提交的令牌。
		RecordDCompScrollReceipt(receipt, dcomp, TransparentOutputTarget::SelectionUlw, 1, S_OK, S_OK);
		RecordDCompScrollReceipt(receipt, TransparentPresentMode::UlwDirtyRect, primary, 1, S_OK, S_OK);
		RecordDCompScrollReceipt(receipt, TransparentPresentMode::DwmBlurBehind, primary, 1, S_OK, S_OK);
		if (!receipt.valid || receipt.sequence != 1) return false;
		for (HRESULT status : { E_FAIL, DXGI_STATUS_OCCLUDED, S_FALSE })
		{
			const auto before = receipt.sequence;
			RecordDCompScrollReceipt(receipt, dcomp, primary, 1, status, S_OK);
			if (receipt.valid || receipt.sequence != before) return false;
			RecordDCompScrollReceipt(receipt, dcomp, primary, 1, S_OK, status);
			if (receipt.valid || receipt.sequence != before) return false;
			RecordDCompScrollReceipt(receipt, dcomp, primary, 1, S_OK, S_OK);
		}
		const auto before = receipt.sequence;
		RecordDCompScrollReceipt(receipt, dcomp, primary, 1, S_OK, E_FAIL);
		if (receipt.valid || receipt.sequence != before) return false;
		RecordDCompScrollReceipt(receipt, dcomp, primary, 1, S_OK, S_OK);
		const auto generation = receipt.surfaceGeneration;
		receipt.RecreateSurface();
		if (receipt.valid || receipt.surfaceGeneration == generation) return false;
		for (HRESULT error : { E_INVALIDARG, DXGI_ERROR_INVALID_CALL })
		{
			DCompScrollRect scroll{};
			bool disabled = false, recomposed = false;
			if (RejectScrollParameters(scroll, disabled, error, DXGI_ERROR_DEVICE_REMOVED) || disabled || scroll.retryFull) return false;
			int calls = 0;
			const bool presented = SubmitWithScrollRetry(&scroll, [&](DCompScrollRect* parameters) {
				++calls;
				if (!parameters) return recomposed && calls == 2;
				RejectScrollParameters(*parameters, disabled, error, S_OK);
				return false;
			}, [&] { recomposed = true; return true; });
			if (!presented || !disabled || !scroll.retryFull || calls != 2) return false;
			scroll.retryFull = false;
			if (RejectScrollParameters(scroll, disabled, error, S_OK) || scroll.retryFull) return false;
		}
		return true;
	}

	// 局部更新的请求区：按纹理已绘修订合并损伤历史；历史不完整、坐标或调试框开关变化时整块。
	bool CheckTileRasterPlans() noexcept
	{
		TileRasterHistory history;
		LayerTile tile{{100, 50, 160, 70}};
		tile.capacity = {64, 32};
		tile.partial = true;
		const auto raster = [&](RECT damage, const SurfaceContent* source)
		{
			tile.damage = damage;
			return PlanTileRaster(history, tile, source);
		};
		const auto content = [&](const RasterPlan& plan) { return SurfaceContent{plan.revision, tile.bounds, plan.frame, tile.debug.showCapacity}; };
		const auto same = [](RECT a, RECT b) { return EqualRect(&a, &b) != FALSE; };
		// 新纹理整块；随后受理，清掉未受理损伤。
		const auto first = raster({0, 0, 10, 10}, nullptr);
		if (!first.full) return false;
		history.carry = {};
		history.carryFull = false;
		const auto a = content(first);
		const auto second = raster({10, 0, 20, 10}, &a);
		if (second.full || !same(second.request, {10, 0, 20, 10})) return false;
		history.carry = {};
		// 一级轮换：备用纹理停在上上次，请求区须并入中间那一次的损伤（不能只取本次）。
		const auto third = raster({30, 0, 40, 10}, &a);
		if (third.full || !same(third.request, {10, 0, 40, 10})) return false;
		history.carry = {};
		// 未受理的损伤并入后续光栅：取消后还回的候选与再次报告只含新损伤的表面都不漏画。
		const auto b = content(third);
		const auto fourth = raster({0, 10, 5, 15}, &b);
		const auto cancelled = content(fourth);
		const auto fifth = raster({50, 10, 55, 15}, &cancelled);
		if (fourth.full || fifth.full || !same(fifth.request, {0, 10, 55, 15})) return false;
		history.carry = {};
		// 坐标映射变化（块原点平移、内容随之平移）：即使只报告新露出的区域也须整块。
		const auto c = content(fifth);
		OffsetRect(&tile.bounds, -10, 0);
		if (!raster({0, 0, 10, 20}, &c).full) return false;
		history.carry = {};
		OffsetRect(&tile.bounds, 10, 0);
		// 历史溢出：纹理内容早于保留深度时整块。
		const auto old = content(raster({0, 0, 1, 1}, nullptr));
		history.carry = {};
		for (std::uint64_t k = 0; k <= TileRasterHistory::depth; ++k)
		{
			(void)raster({0, 0, 1, 1}, nullptr);
			history.carry = {};
		}
		if (!raster({0, 0, 1, 1}, &old).full) return false;
		history.carry = {};
		// 非局部块（整块）中断历史链。
		const auto d = content(raster({0, 0, 1, 1}, nullptr));
		history.carry = {};
		tile.partial = false;
		(void)raster({}, &d);
		history.carry = {};
		history.carryFull = false;
		tile.partial = true;
		if (!raster({0, 0, 1, 1}, &d).full) return false;
		history.carry = {};
		// 空损伤：请求区为空，旧内容即本修订。
		const auto e = content(raster({0, 0, 1, 1}, nullptr));
		history.carry = {};
		const auto empty = raster({}, &e);
		if (empty.full || !IsRectEmpty(&empty.request)) return false;
		history.carry = {};
		// 调试框开启：请求区并入纹理里的旧框与本次新框；开关变化整块。
		tile.debug.showCapacity = true;
		tile.debug.damage = {40, 10, 50, 20};
		const auto f = content(raster({40, 10, 50, 20}, nullptr));
		history.carry = {};
		const auto debugToggle = raster({}, &e);
		if (!debugToggle.full) return false;
		history.carry = {};
		tile.debug.damage = {2, 2, 12, 12};
		const auto framed = raster({2, 2, 12, 12}, &f);
		if (framed.full) return false;
		RECT expected = f.frame;
		UnionRect(&expected, &expected, &framed.frame);
		return IsRectEmpty(&f.frame) == FALSE && same(framed.request, expected);
	}

	int RunPresentationLayersTest()
	{
		if (RunCursorPresentationTakeoverProbe() != 0) return 1;
		using Microsoft::WRL::ComPtr;
		const auto fail = [](const char* text)
		{
			std::fprintf(stderr, "[Draw3Layers] FAIL %s\n", text);
			return 1;
		};
		if (!CheckTileRasterPlans()) return fail("tile raster plans merge damage history only when complete");
		{
			// 面积恰好两倍不收，节省恰好 1 MiB 可以收。下限取设备允许的范围，翻页仍独立贴合。
			Layers::LayerTable layers;
			auto& tiles = layers.Ensure(LayerKind::Controls).tiles;
			tiles.resize(2);
			auto& bar = tiles.front();
			auto& pager = tiles.back();
			bar.capacityPolicy = Layers::CapacityPolicy::Viewport;
			bar.bounds = {0,0,1024,256};
			bar.capacity = {1024,512};
			WhiteboardBarCapacity limit;
			limit.Accept(bar, 1);
			if (limit.deadline) return fail("whiteboard area threshold is strict");
			bar.bounds.bottom = 128;
			bar.capacity.cy = 383;
			limit.Accept(bar, 2);
			if (limit.deadline) return fail("whiteboard small savings keep the floor without waking");
			bar.capacity.cy = 384;
			limit.Accept(bar, 3);
			if (limit.deadline != 5003.0) return fail("whiteboard savings threshold is inclusive");
			bar.bounds.right = 256;
			bar.debug = {{}, true, true};
			pager.bounds = {20,0,40,20};
			pager.capacity = {100,100};
			pager.capacityPolicy = Layers::CapacityPolicy::Dynamic;
			pager.debug.finalFrame = true;
			limit.Prepare(5003);
			limit.Apply(bar);
			if (limit.deadline != 5003.0 || FAILED(ResolveTileCapacities(layers, 512)) || bar.capacity.cx != 512 ||
				bar.capacity.cy != 384 || pager.capacity.cx != 20 || pager.capacity.cy != 20 ||
				Layers::LayerDisplayBounds(bar).right != 512 || bar.bounds.right != 256)
				return fail("whiteboard layout invalidation, device cap, debug bounds and pager independence");
			limit.Accept(bar, 5003);
			if (limit.deadline) return fail("accepted capped capacity is below the savings threshold");
		}
		struct HiddenWindow
		{
			HWND handle;
			~HiddenWindow() { if (handle) DestroyWindow(handle); }
		};
		const auto window = [](DWORD style)
		{
			return HiddenWindow{CreateWindowExW(style | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"",
				WS_POPUP, 0, 0, 96, 96, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr)};
		};
		GraphicsDeviceResources graphics;
		if (!InitializeGraphicsDevice(graphics)) return fail("graphics initialization");
		TransparentPresentationCallbacks callbacks;
		callbacks.setExtendedStyleFlags = [](void*, HWND hwnd, DWORD set, DWORD clear)
		{
			SetLastError(ERROR_SUCCESS);
			const auto previous = SetWindowLongPtrW(hwnd, GWL_EXSTYLE, (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) | set) & ~LONG_PTR(clear));
			return previous != 0 || GetLastError() == ERROR_SUCCESS;
		};
		for (auto mode : {TransparentPresentMode::UlwDirtyRect, TransparentPresentMode::DwmBlurBehind,
			TransparentPresentMode::DirectCompositionVisualTree})
		{
			const bool dcomp = IsDirectCompositionMode(mode);
			const char* stage = nullptr;
			if (IsDwmBlurBehindMode(mode) && FAILED(CheckWin7Dwm(stage)))
			{
				std::fprintf(stderr, "[Draw3Layers] SKIP Win7Dwm %s (covered by ULW)\n", stage);
				continue;
			}
			if (dcomp && FAILED(CheckDirectCompositionApi(stage)))
			{
				std::fprintf(stderr, "[Draw3Layers] SKIP DComp %s\n", stage);
				continue;
			}
			auto primary = window(dcomp ? WS_EX_NOREDIRECTIONBITMAP : WS_EX_LAYERED);
			auto auxiliary = window(WS_EX_LAYERED);
			if (!primary.handle || !auxiliary.handle) return fail("hidden test windows");
			InkRenderer renderer;
			LayerTestProbe probe;
			TransparentPresentationController presenter;
			TransparentPresentationOptions options;
			options.requiredMode = mode;
			options.requireMode = true;
			options.enableWaitableWait = false;
			EnvironmentTarget target{Bridge::Workspace::Desktop, primary.handle, auxiliary.handle,
				TargetPresentationKind::TransparentOverlay, 1};
			if (!presenter.Initialize(target, graphics, renderer, 96, 96, callbacks, options))
			{
				const auto hr = presenter.impl_->fallbackResult;
				if (dcomp && (hr == DXGI_ERROR_UNSUPPORTED || hr == DXGI_ERROR_NOT_CURRENTLY_AVAILABLE || hr == DWM_E_COMPOSITIONDISABLED))
				{
					std::fprintf(stderr, "[Draw3Layers] SKIP DComp HRESULT=0x%08lx\n", static_cast<unsigned long>(hr));
					continue;
				}
				return fail("strict backend initialization");
			}
			if (mode == TransparentPresentMode::UlwDirtyRect && !ValidateEraserCursorPreparation(renderer))
				return fail("eraser cursor preparation");
			{
				// 旧路径只在此用作参照：同一设备、同一生产着色器在整幅透明画布上生成原始 BGRA。
				const RECT frame{0, 0, 96, 96};
				const auto readPixels = [&](ID3D11Texture2D* source, UINT subresource, RECT rect,
					std::vector<std::uint32_t>& output)
				{
					const UINT width = UINT(rect.right - rect.left), height = UINT(rect.bottom - rect.top);
					D3D11_TEXTURE2D_DESC desc{};
					desc.Width = width;
					desc.Height = height;
					desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
					desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
					desc.Usage = D3D11_USAGE_STAGING;
					desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
					ComPtr<ID3D11Texture2D> staging;
					if (FAILED(graphics.device->CreateTexture2D(&desc, nullptr, staging.GetAddressOf()))) return false;
					const D3D11_BOX box{UINT(rect.left), UINT(rect.top), 0, UINT(rect.right), UINT(rect.bottom), 1};
					graphics.context->OMSetRenderTargets(0, nullptr, nullptr);
					graphics.context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, source, subresource, &box);
					D3D11_MAPPED_SUBRESOURCE mapped{};
					output.resize(size_t(width) * height);
					if (FAILED(graphics.context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;
					for (UINT y = 0; y < height; ++y)
						std::memcpy(output.data() + size_t(y) * width,
							static_cast<const BYTE*>(mapped.pData) + size_t(y) * mapped.RowPitch, size_t(width) * 4);
					graphics.context->Unmap(staging.Get(), 0);
					return true;
				};

				DrawingCursorAppearance ink;
				ink.width = ink.height = 12;
				ink.red = 0.75f;
				DrawingCursorAppearance eraser;
				eraser.shape = DrawingCursorShape::EraserSprite;
				eraser.width = eraser.height = 24;
				eraser.eraserBaseShortSide = 32;
				std::array<DrawingCursorVisual, 2> visuals{DrawingCursorVisual{true, 17.5f, 25.5f, ink},
					MakeTouchEraserDrawingCursorVisual(69, 62, eraser)};
				constexpr std::array<std::uint32_t, 4> label{0xff3180c0u, 0x80603010u, 0u, 0xff315070u};
				if (!renderer.EnsureDebugOverlayResources(4, 4, 2, 2, 1) ||
					!renderer.UploadDebugLabel(0, label.data(), 2, 2, 2)) return fail("cursor marker label fixture");
				renderer.ConfigureLaserStyle(1.0f, {1.0f, 0.125f, 0.0f, 1.0f});
				const auto drawItem = [&](size_t i, POINT origin)
				{
					if (i < visuals.size())
					{
						auto local = visuals[i];
						local.x -= origin.x;
						local.y -= origin.y;
						return renderer.DrawTransientDrawingCursor(local);
					}
					else if (i == visuals.size())
					{
						const LaserDot dot{71.75f - origin.x, 20.25f - origin.y, LaserSolidRadius(), 1};
						return renderer.DrawLaserDots({&dot, 1});
					}
					else
					{
						// 边缘避开半像素：覆盖率恰为 0.5 时 127.5 的舍入会随渲染目标尺寸在 1 LSB 内摆动，不属于迁移差异。
						const ShapePrimitive box{{14.25f - origin.x, 66.25f - origin.y, 1, 0},
							{36.75f - origin.x, 79.25f - origin.y, 0, 0}};
						return renderer.DrawDebugMarkerShapes({&box, 1}, ShapePrimitiveKind::OutlineRectangle,
							{1, 0.25f, 0.25f, 1}, 0) == 0 && renderer.DrawDebugLabel(0, 29 - origin.x, 82 - origin.y, 2, 2);
					}
				};
				constexpr size_t itemCount = 4;
				renderer.ClearRTV(renderer.backBufferRTV.Get(), kTransparentLayerClearColor);
				for (size_t i = 0; i < itemCount; ++i)
					if (!drawItem(i, {})) return fail("baseline overlay draw");
				std::vector<std::uint32_t> reference;
				if (!readPixels(renderer.backBufferTexture.Get(), 0, frame, reference) ||
					!reference[25 * 96 + 17] || !reference[62 * 96 + 69] || !reference[20 * 96 + 71] ||
					!reference[66 * 96 + 22] || reference[82 * 96 + 29] != label[0]) return fail("visible original overlay pixels");
				auto& cursor = presenter.SceneTarget().upperLayers.Ensure(LayerKind::Cursor);
				for (const auto& visual : visuals)
				{
					const RECT bounds = DrawingCursorVisualBounds(visual, 96, 96);
					LayerTile tile{bounds};
					// 与产品光标层同策略：圆点与橡皮精灵按画出范围动态扩缩。
					tile.capacityPolicy = Layers::CapacityPolicy::Dynamic;
					cursor.tiles.push_back(tile);
				}
				for (const RECT bounds : {RECT{60, 8, 84, 32}, RECT{8, 60, 44, 88}})
				{
					LayerTile effect{bounds};
					effect.alignPixelQuads = true;
					cursor.tiles.push_back(effect);
				}
				unsigned paints = 0, inspections = 0;
				presenter.SetCursorTilePainter([&](size_t i)
				{
					++paints;
					return drawItem(i, {cursor.tiles[i].bounds.left, cursor.tiles[i].bounds.top});
				});
				auto& state = *presenter.impl_;
				auto& tree = state.directCompositionPresenter;
				tree.probe = &probe;
				presenter.UpdateLayerDiagnostics(true, 0);
				probe.inspect = [&](LayerKind kind, size_t i, IDXGISurface* surface, POINT offset, SIZE size, bool)
				{
					if (kind != LayerKind::Cursor || i >= itemCount) return E_FAIL;
					ComPtr<IDXGISurface2> drawable;
					ComPtr<ID3D11Texture2D> texture;
					UINT subresource = 0;
					if (FAILED(surface->QueryInterface(IID_PPV_ARGS(drawable.GetAddressOf()))) ||
						FAILED(drawable->GetResource(IID_PPV_ARGS(texture.GetAddressOf()), &subresource))) return E_FAIL;
					std::vector<std::uint32_t> pixels;
					if (!readPixels(texture.Get(), subresource,
						{offset.x, offset.y, offset.x + size.cx, offset.y + size.cy}, pixels)) return E_FAIL;
					const auto& bounds = cursor.tiles[i].bounds;
					for (LONG y = 0; y < size.cy; ++y)
						for (LONG x = 0; x < size.cx; ++x)
						{
							const auto sx = bounds.left + x, sy = bounds.top + y;
							const auto expected = sx < bounds.right && sy < bounds.bottom ? reference[sy * 96 + sx] : 0u;
							if (pixels[y * size.cx + x] != expected) return E_FAIL;
						}
					++inspections;
					return S_OK;
				};
				const auto manualMatches = [&](const std::vector<std::uint32_t>& expected)
				{
					if (IsUlwMode(mode))
					{
						const auto& output = state.primaryUlwPresenter;
						if (!output.dibBits || output.dibWidth != 96) return false;
						// 主 ULW 输出带命中底层 alpha（α ≤ 127 时 +1），参照按同一公式换算后再逐字节比较。
						const auto* dib = static_cast<const std::uint32_t*>(output.dibBits);
						for (size_t i = 0; i < expected.size(); ++i)
							if (dib[i] != ((expected[i] >> 24) <= 127 ? expected[i] + 0x01000000u : expected[i])) return false;
						return true;
					}
					std::vector<std::uint32_t> pixels;
					return readPixels(renderer.backBufferTexture.Get(), 0, frame, pixels) && pixels == expected;
				};
				if (dcomp)
				{
					presenter.SetOutputTarget(TransparentOutputTarget::SelectionUlw);
					presenter.SetOutputTarget(TransparentOutputTarget::PrimaryDrawpad);
				}
				if (IsUlwMode(mode)) presenter.SetEnvironmentHandoff(true);
				bool full = true;
				if (!presenter.PrepareManualCanvas(false, full) || !presenter.DrawCanvas(true, [&]
				{
					renderer.ClearRTV(renderer.backBufferRTV.Get(), kTransparentLayerClearColor);
					return true;
				}) || !presenter.Present(frame, true, 42) || paints != itemCount ||
					(dcomp ? inspections != itemCount : !manualMatches(reference))) return fail("native cursor pixel equivalence");
				if (dcomp && probe.commitsBeforeHandoffFlush != 1)
					return fail("commit prepared cursor batch before the output handoff flush");
				if (IsUlwMode(mode) && !presenter.LastEnvironmentFullFrameSubmitted())
					return fail("manual full canvas establishes handoff receipt");
				if (dcomp && (probe.presentsAtCommit != 1 || presenter.SceneTarget().upperLayers.diagnostics.commits != 1))
					return fail("canvas Present1 precedes same-round cursor Commit");
				const auto& committed = presenter.CommittedLayerTiles(LayerKind::Cursor);
				// 圆点与橡皮精灵按画出范围 1.25 倍取 16（与烘焙档无关），两块各自独立；调试标记贴合内容。
				const auto tileExtent = [&](size_t i)
				{
					const RECT b = committed.tiles[i].bounds;
					return SIZE{b.right - b.left, b.bottom - b.top};
				};
				const auto dynamicCapacity = [&](size_t i) { return Inkeys::UI::UI3::ResolveSurfaceCapacity(
					{{}, tileExtent(i), {}, Inkeys::UI::UI3::SurfaceCapacityPolicy::Dynamic}); };
				const bool independent = committed.tiles.size() == itemCount && [&]
				{
					for (size_t i = 0; i < itemCount; ++i)
					{
						const SIZE expected = i < visuals.size() ? dynamicCapacity(i) : tileExtent(i);
						if (committed.tiles[i].capacity.cx != expected.cx || committed.tiles[i].capacity.cy != expected.cy) return false;
					}
					return dynamicCapacity(1).cx < 64;
				}();
				if (!independent)
					return fail("independent cursor capacities");
				// 暂借走真实绘制必需的光标顶点缓冲，拒收已清空但未能绘制的候选，再用原资源重试。
				const auto priorRevision = cursor.committedRevision;
				cursor.tiles[0].redraw = true;
				auto vertices = std::move(renderer.inkDataBuffer);
				const auto rejected = presenter.SubmitLayers();
				renderer.inkDataBuffer = std::move(vertices);
				if (rejected != SubmitResult::Retry || cursor.committedRevision != priorRevision ||
					presenter.SubmitLayers() != SubmitResult::Accepted || cursor.committedRevision <= priorRevision)
					return fail("failed native cursor paint preserves committed revision and retries");
				if (dcomp)
				{
					// 对齐临时纹理：偶数图集偏移下也强制走拷贝路径。inspect 逐像素对照参照图；
					// 连续更新只在首轮按需建（两块尺寸不同时至多扩一次），之后不再新建。
					auto& diagnostics = presenter.SceneTarget().upperLayers.diagnostics;
					const auto before = diagnostics.scratchCreated;
					const auto update = [&]
					{
						for (auto& t : cursor.tiles) if (t.alignPixelQuads) t.redraw = true;
						return presenter.SubmitLayers() == SubmitResult::Accepted;
					};
					probe.forceAlignedScratch = true;
					const bool warmed = update();
					const auto warmCount = diagnostics.scratchCreated;
					// 临时纹理的 RTV 随纹理保存：预热之后连续更新始终是同一个对象（持有引用，地址不会被复用）。
					// 同批其他光标块走 DComp 图集分支时每次新建 RTV，属预期，故不比较总数。
					const ComPtr<ID3D11RenderTargetView> warmView = tree.alignedScratchRTV;
					const auto warmViews = renderer.DrawObjects().renderTargetViews;
					bool steady = warmed;
					for (int k = 0; k < 4 && steady; ++k) steady = update();
					probe.forceAlignedScratch = false;
					if (!steady || !tree.alignedScratch || warmCount - before > 2 || diagnostics.scratchCreated != warmCount ||
						!warmView || tree.alignedScratchRTV.Get() != warmView.Get())
					{
						std::fprintf(stderr, "[Draw3Layers] scratch steady=%d views=%llu->%llu cached=%d\n", int(steady),
							static_cast<unsigned long long>(warmViews), static_cast<unsigned long long>(renderer.DrawObjects().renderTargetViews),
							int(warmView && tree.alignedScratchRTV.Get() == warmView.Get()));
						return fail("aligned scratch texture is reused across updates with identical pixels");
					}
				}

				if (dcomp)
				{
					// 已上屏的画布拥有独立回执；一次层 Commit 拒收只重试上层候选。
					const auto revision = cursor.committedRevision;
					cursor.tiles.front().redraw = true;
					probe.failCommits = 1;
					if (!presenter.Present(frame, true, 43) || cursor.committedRevision != revision ||
						presenter.LastPresentObservation().presentedContentRevision != 43 || !presenter.DCompLayerChanges() ||
						presenter.SubmitLayers() != SubmitResult::Accepted || presenter.DCompLayerChanges() ||
						cursor.committedRevision <= revision)
						return fail("rejected upper batch preserves canvas receipt and retries without another present");
				}
				const auto beforeMovePaints = paints;
				const auto old = cursor.tiles.front().bounds;
				const auto canvasSubmissions = presenter.CommittedPresentCount();
				// 使用永不发信号的真实句柄，即使机器没有 waitable 链，也能检查仅上层提交是否误等画布。
				if (dcomp)
				{
					state.frameLatencyWaitHandle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
					if (!state.frameLatencyWaitHandle || !state.frameLatencyGate.Enable()) return fail("arm held canvas waitable");
				}
				const auto waitTimeouts = state.frameLatencyGate.TotalTimeouts();
				OffsetRect(&cursor.tiles.front().bounds, 12, 0);
				visuals.front().x += 12;
				if (presenter.SubmitLayers() != SubmitResult::Accepted || paints != beforeMovePaints ||
					presenter.CommittedLayerTiles(LayerKind::Cursor).tiles.front().bounds.left != old.left + 12 ||
					(dcomp && presenter.CommittedPresentCount() != canvasSubmissions))
					return fail("cursor movement uses only offsets and leaves DComp canvas unsubmitted");
				if (dcomp)
				{
					if (state.frameLatencyGate.TotalTimeouts() != waitTimeouts) return fail("upper Commit waited on canvas handle");
					state.CloseFrameLatencyHandle();
				}
				if (!dcomp)
				{
					auto moved = reference;
					for (LONG y = old.top; y < old.bottom; ++y)
					{
						std::fill(moved.begin() + y * 96 + old.left, moved.begin() + y * 96 + old.right, 0u);
						std::copy(reference.begin() + y * 96 + old.left, reference.begin() + y * 96 + old.right,
							moved.begin() + y * 96 + old.left + 12);
					}
					if (!manualMatches(moved)) return fail("manual cursor restores old bounds and displays new position");
					if (IsUlwMode(mode))
					{
						if (!presenter.LastEnvironmentFullFrameSubmitted())
							return fail("upper-only manual presentation preserves the full canvas handoff receipt");
						presenter.SetEnvironmentHandoff(false);
					}
				}
				cursor.tiles.clear();
				if (presenter.SubmitLayers() != SubmitResult::Accepted || !presenter.CommittedLayerTiles(LayerKind::Cursor).tiles.empty() ||
					(dcomp ? tree.LayerBytes() != 0 || tree.alignedScratch : !state.manualTiles[size_t(LayerKind::Cursor)].empty()))
					return fail("hidden cursor releases tile resources");
				// 构造点使用真实编辑器的绘制和命中；只取其中一个控制点所在的块，空白像素应透至画布。
				using namespace draw3::shapes;
				ConstructionSession construction;
				ObjectId shapeId{};
				shapeId[0] = 1;
				if (!construction.Begin({PresetKind::Polygon, CreationMode::Points}, {}, shapeId))
					return fail("begin shape editor layer fixture");
				for (Vec2 point : {Vec2{24,24}, Vec2{72,72}, Vec2{72,24}})
					if (!construction.ConfirmDrag(point, point)) return fail("confirm editor fixture point");
				auto shape = std::make_shared<ShapeUiSnapshot>();
				shape->object = construction.Candidate();
				shape->construction = construction.Status();
				shape->identity.session = 1;
				shape->identity.objectId = shapeId;
				GeometryResult geometry;
				if (!shape->object || !BuildGeometry(*shape->object, geometry, {1.f})) return fail("editor geometry");
				shape->bounds = geometry.bounds;
				for (size_t i = 0; i < construction.Points().size(); ++i)
					shape->handles.push_back({static_cast<std::uint32_t>(1000+i), EditHandleKind::Vertex, construction.Points()[i]});
				Inkeys::UI::Bar::ShapeEditorSurface editor;
				editor.Configure(shape, {0,0,1024,768}, {});
				auto now = std::chrono::steady_clock::now();
				for (int i = 0; i < 60; ++i) editor.Advance(now += std::chrono::milliseconds(17));
				const RECT editorTile{8,8,40,40};
				auto& editorLayer = presenter.SceneTarget().upperLayers.Ensure(LayerKind::ShapeEditor);
				editorLayer.tiles.push_back({editorTile});
				unsigned editorPaints = 0;
				presenter.SetLayerPainter([&](LayerKind kind, size_t, ID2D1DeviceContext* dc, std::uint64_t generation) {
					++editorPaints;
					return kind == LayerKind::ShapeEditor ? editor.DrawLayerTile(dc, generation, editorTile) : E_UNEXPECTED;
				}, [&](HRESULT end) { editor.NotifyLayerDrawEnded(end); });
				const auto matchesEditor = [](std::uint32_t vertex, std::uint32_t blank, bool hitFloor) {
					return (vertex >> 24) > 1 && blank == (hitFloor ? 0x01000000u : 0u);
				};
				bool inspected = false;
				probe.inspect = [&](LayerKind kind, size_t, IDXGISurface* surface, POINT offset, SIZE size, bool) {
					ComPtr<IDXGISurface2> drawable;
					ComPtr<ID3D11Texture2D> texture;
					UINT subresource = 0;
					std::vector<std::uint32_t> pixels;
					if (kind != LayerKind::ShapeEditor || size.cx < 32 || size.cy < 32 ||
						FAILED(surface->QueryInterface(IID_PPV_ARGS(&drawable))) ||
						FAILED(drawable->GetResource(IID_PPV_ARGS(&texture), &subresource)) ||
						!readPixels(texture.Get(), subresource, {offset.x,offset.y,offset.x+32,offset.y+32}, pixels))
						return E_FAIL;
					inspected = matchesEditor(pixels[16*32+16], pixels[0], false);
					return inspected ? S_OK : E_FAIL;
				};
				if (IsUlwMode(mode))
				{
					auto& budget = state.sceneTarget.upperLayers.workBudget[size_t(LayerKind::ShapeEditor)];
					const double overdue = QpcMilliseconds() - 51.0;
					if (budget.Admit(overdue, overdue, 0.0, 1.0)) return fail("seed editor deferral");
					// 只注入顺延起点。后续调用真实画布、候选纹理、ULW 读回与编辑器命中合同。
					const auto before = presenter.CommittedPresentCount();
					if (!presenter.DrawCanvas(true,[&] {
						renderer.ClearRTV(renderer.backBufferRTV.Get(), kTransparentLayerClearColor);
						return true;
					})) return fail("draw guaranteed round canvas");
					presenter.PrepareLayerWork(overdue, 1.0, true);
					if (presenter.HasPreparedLayerWork(LayerKind::ShapeEditor) || editorPaints ||
						!presenter.Present(frame, true, 43) || presenter.CommittedPresentCount() != before + 1)
						return fail("deferred editor leaves canvas submission on time");
					presenter.PrepareOverdueLayerWork();
					const auto* bits = static_cast<const std::uint32_t*>(state.primaryUlwPresenter.dibBits);
					if (!presenter.HasPreparedLayerWork(LayerKind::ShapeEditor) || !editorPaints ||
						presenter.CommittedPresentCount() != before + 1 || editor.CommittedHitTest({}) ||
						editorLayer.committedRevision || !bits || bits[24*96+24] != 0x01000000u ||
						budget.MaxDelayMs() <= 50.0)
						return fail("post-submit raster keeps editor pixels and hit unpublished");
					presenter.PrepareLayerWork(overdue, 1.0, false);
				}
				const auto paintsBeforeAccept = editorPaints;
				if (editor.CommittedHitTest({}) || presenter.SubmitLayers() != SubmitResult::Accepted ||
					!editorLayer.committedRevision) return fail("editor pixels precede hit publication");
				if (IsUlwMode(mode) && editorPaints != paintsBeforeAccept) return fail("accept guaranteed editor without repaint");
				editor.CommitPresented();
				const auto hit = editor.CommittedHitTest({});
				if (!hit || !hit({24,24}) || hit({8,8})) return fail("committed shape handle and blank hit");
				if (dcomp) { if (!inspected) return fail("shape editor visual pixels"); }
				else if (IsUlwMode(mode))
				{
					const auto* bits = static_cast<const std::uint32_t*>(state.primaryUlwPresenter.dibBits);
					if (!bits || !matchesEditor(bits[24*96+24],bits[8*96+8],true)) return fail("ULW shape editor pixels");
				}
				else
				{
					std::vector<std::uint32_t> pixels;
					if (!readPixels(renderer.backBufferTexture.Get(), 0, editorTile, pixels) ||
						!matchesEditor(pixels[16*32+16],pixels[0],false)) return fail("Win7Dwm shape editor pixels");
				}
				const auto oldRevision = editorLayer.committedRevision;
				editorLayer.tiles.front().redraw = true;
				probe.failCommits = 1;
				if (presenter.SubmitLayers() != SubmitResult::Retry) return fail("reject editor candidate before ink");
				const auto paintsBeforeInk = editorPaints;
				if (!presenter.DrawCanvas(true,[&] {
					renderer.ClearRTV(renderer.backBufferRTV.Get(),kTransparentLayerClearColor);
					return true;
				}) || !presenter.Present(std::span<const RECT>(&frame,1),true,44,nullptr,nullptr,nullptr,true) ||
					editorPaints != paintsBeforeInk || editorLayer.committedRevision != oldRevision)
					return fail("ink frame uses committed editor pixels without retrying the candidate");
				if (presenter.SubmitLayers() != SubmitResult::Accepted || editorPaints <= paintsBeforeInk ||
					editorLayer.committedRevision == oldRevision) return fail("retry editor after ink submission");
				if (IsUlwMode(mode))
				{
					const auto before = presenter.CommittedPresentCount();
					const auto revision = editorLayer.committedRevision;
					const auto callsBefore = state.primaryUlwPresenter.pipelineSummary.ulwCalls;
					editorLayer.tiles.front().redraw = true;
					if (!presenter.DrawCanvas(true,[&] {
						renderer.ClearRTV(renderer.backBufferRTV.Get(),kTransparentLayerClearColor);
						return true;
					})) return fail("prepare ULW mixed canvas");
					presenter.PrepareLayerWork(QpcMilliseconds() + 1000.0, 0.0, true);
					if (!presenter.HasPreparedLayerWork(LayerKind::ShapeEditor) ||
						presenter.CommittedPresentCount() != before || editorLayer.committedRevision != revision ||
						!presenter.Present(frame, true, 45) || presenter.CommittedPresentCount() != before + 1 ||
						state.primaryUlwPresenter.pipelineSummary.ulwCalls != callsBefore + 1 ||
						editorLayer.committedRevision == revision || presenter.SubmitLayers() != SubmitResult::Unchanged ||
						presenter.CommittedPresentCount() != before + 1)
						return fail("ULW mixed canvas and prepared editor accepted in exactly one submission");
				}
				editorLayer.tiles.clear();
				if (presenter.SubmitLayers() != SubmitResult::Accepted) return fail("hide shape editor tile");
				editor.CommitPresented(false);
				if (editor.CommittedHitTest({}) || !presenter.CommittedLayerTiles(LayerKind::ShapeEditor).tiles.empty())
					return fail("hidden shape editor has no committed hit");
				// 同一块保留 64×64 的容量，实际重画区域只有 32×32，可分别核对两条框的右边。
				constexpr LONG debugSide = 64;
				const RECT debugRect{editorTile.left, editorTile.top, editorTile.left + debugSide, editorTile.top + debugSide};
				for (const auto kind : {LayerKind::ShapeEditor, LayerKind::Cursor})
				{
					auto& layer = presenter.SceneTarget().upperLayers.Ensure(kind);
					// 视口策略在动画中按包络保留容量，末帧也不收，便于分别核对红／绿框与蓝框。
					LayerTile debugTile{editorTile, {debugSide, debugSide}};
					debugTile.capacityPolicy = Layers::CapacityPolicy::Viewport;
					debugTile.capacityReserve = {debugSide, debugSide};
					debugTile.capacityAnimating = true;
					layer.tiles.push_back(debugTile);
					std::vector<std::uint32_t> pixels;
					probe.inspect = [&](LayerKind inspectedKind, size_t, IDXGISurface* surface, POINT offset, SIZE size, bool)
					{
						ComPtr<IDXGISurface2> drawable;
						ComPtr<ID3D11Texture2D> texture;
						UINT subresource = 0;
						if (inspectedKind != kind || size.cx != debugSide || size.cy != debugSide ||
							FAILED(surface->QueryInterface(IID_PPV_ARGS(&drawable))) ||
							FAILED(drawable->GetResource(IID_PPV_ARGS(&texture), &subresource))) return E_FAIL;
						return readPixels(texture.Get(), subresource,
							{offset.x, offset.y, offset.x + debugSide, offset.y + debugSide}, pixels) ? S_OK : E_FAIL;
					};
					for (bool finalFrame : {false, true})
					{
						pixels.clear();
						presenter.UpdateLayerSleepFrames(true);
						if (presenter.SubmitLayers() != SubmitResult::Accepted ||
							presenter.HasPendingLayerFinalFrame() == finalFrame) return fail("active and final debug submissions");
						if (IsUlwMode(mode))
						{
							const auto& output = state.primaryUlwPresenter;
							if (!output.dibBits || output.dibWidth != 96) return fail("manual debug frame DIB");
							const auto* dib = static_cast<const std::uint32_t*>(output.dibBits);
							for (LONG y = debugRect.top; y < debugRect.bottom; ++y)
								pixels.insert(pixels.end(), dib + y * 96 + debugRect.left, dib + y * 96 + debugRect.right);
						}
						else if (!dcomp && !readPixels(renderer.backBufferTexture.Get(), 0, debugRect, pixels))
							return fail("Win7Dwm debug frame readback");
						const auto dirtyColor = finalFrame ? 0xff00ff00u : 0xffff0000u;
						if (pixels.size() != debugSide * debugSide || pixels[16 * debugSide + 29] != dirtyColor ||
							pixels[16 * debugSide + 63] != 0xff0078ffu) return fail("red/green redraw and blue allocation pixels");
						if (!dcomp)
						{
							std::vector<std::uint32_t> clean;
							if (!state.cleanCanvas || !readPixels(state.cleanCanvas.Get(), 0, debugRect, clean) ||
								clean[16 * debugSide + 29] || clean[16 * debugSide + 63])
								return fail("debug frames excluded from cleanCanvas");
						}
					}
					presenter.UpdateLayerSleepFrames(true);
					if (presenter.SubmitLayers() != SubmitResult::Unchanged) return fail("sleeping debug layer stops submissions");
					layer.tiles.clear();
					presenter.UpdateLayerSleepFrames(true);
					if (presenter.SubmitLayers() != SubmitResult::Accepted) return fail("release debug layer");
					probe.inspect = {};
				}
				// 在同一个已建立底图的夹具跑两种后端。只放主栏块，物理创建数不会混入翻页或光标。
				{
					auto& layers = presenter.SceneTarget().upperLayers;
					auto& controls = layers.Ensure(LayerKind::Controls);
					auto& stats = layers.diagnostics;
					constexpr auto index = size_t(LayerKind::Controls);
					controls.tiles.resize(1);
					auto& bar = controls.tiles.front();
					bar.capacityPolicy = Layers::CapacityPolicy::Viewport;
					bar.bounds = {8, 8, 72, 40};
					bar.mainBarHitVersion = 7;
					WhiteboardBarCapacity retention;
					unsigned rasters = 0;
					presenter.SetLayerPainter([&](LayerKind kind, size_t j, ID2D1DeviceContext* dc, std::uint64_t) {
						if (kind != LayerKind::Controls || j) return E_FAIL;
						++rasters;
						dc->Clear(D2D1::ColorF(D2D1::ColorF::Red));
						return S_OK;
					});
					const auto paint = [&](double now, bool moving, LONG height, bool prepaint = false) {
						bar.bounds.bottom = bar.bounds.top + height;
						bar.capacityAnimating = moving;
						bar.capacityReserve = moving ? SIZE{640,512} : SIZE{};
						bar.redraw = true;
						retention.Prepare(now);
						retention.Apply(bar);
						if (prepaint)
						{
							presenter.PrepareLayerWork(QpcMilliseconds() + 1000.0, 0.0, false);
							if (!presenter.HasPreparedLayerWork(LayerKind::Controls)) return false;
							if (dcomp)
							{
								const auto& pending = state.prepared[index].dcomp;
								const auto& screen = tree.upper[index].tiles.front();
								if (pending.empty() || !pending.front().surface || !pending.front().surfaceId ||
									pending.front().surface.Get() == screen.surface.Get() || pending.front().surfaceId == screen.surfaceId)
									return false;
							}
						}
						if (presenter.SubmitLayers() != SubmitResult::Accepted) return false;
						retention.Accept(bar, now);
						return true;
					};
					const auto large = [&] { return bar.capacity.cx == 640 && bar.capacity.cy == 512; };
					const auto cold = stats.surfacesCreated;
					if (!paint(0, false, 32) || bar.capacity.cx != 64 || bar.capacity.cy != 32 || retention.deadline)
						return fail("whiteboard compact toolbar allocation");
					if (dcomp && (!tree.deviceGeneration || stats.surfacesCreated != cold + 1 || tree.LayerBytes() != 64*32*4))
						return fail("whiteboard cold compact surface");
					const auto created = stats.surfacesCreated;
					const auto growths = stats.grown;
					for (int cycle = 0; cycle < 10; ++cycle)
					{
						const double t = 100.0 + cycle * 300;
						if (!paint(t, true, 32) || !large() || retention.deadline ||
							!paint(t+50, true, 60) || !large() || !paint(t+100, false, 64) || !large() ||
							!paint(t+150, true, 48) || !large() || !paint(t+200, false, 32) || !large() ||
							retention.deadline != t+5200 || stats.grown != growths+1 ||
							stats.surfacesCreated != created + (dcomp ? 1 : 2))
							return fail("whiteboard ten toolbar cycles reuse a single growth on both backends");
					}
					// 同尺寸刷新不延期。预绘与提交之间跨过到期点，重复解析仍保持本批下限。
					const auto due = *retention.deadline;
					if (!paint(due-100, false, 32, true) || !paint(due-1, false, 32, true) ||
						!large() || retention.deadline != due || stats.surfacesCreated != created+2)
						return fail("whiteboard spare warm-up and 4999ms hold");
					// 同刻候选更换布局后未受理，既有回收期限仍须有效。
					retention.Prepare(due);
					retention.Apply(bar, true);
					if (retention.deadline != due || bar.capacityFloor.cy != 512)
						return fail("whiteboard cancelled layout preserves accepted deadline");
					if (!paint(due, true, 32) || !large() || retention.deadline ||
						!paint(due+100, false, 32) || retention.deadline != due+5100)
						return fail("whiteboard reopen wins at deadline");
					const double expiry = *retention.deadline;
					retention.Prepare(expiry-1);
					retention.Apply(bar);
					bar.redraw = true;
					presenter.PrepareLayerWork(QpcMilliseconds() + 1000.0, 0.0, false);
					if (!presenter.HasPreparedLayerWork(LayerKind::Controls) || !large() ||
						presenter.SubmitLayers() != SubmitResult::Accepted || !large())
						return fail("whiteboard prepaint keeps its capacity through commit");
					retention.Accept(bar, expiry);
					// 无业务损伤、无命中变化，只有容量差触发整块光栅。拒收不能消费期限或发布新规格。
					bar.partial = true;
					bar.damage = {};
					bar.redraw = false;
					const auto revision = controls.committedRevision;
					const auto before = rasters;
					retention.Prepare(expiry);
					retention.Apply(bar);
					presenter.PrepareLayerWork(QpcMilliseconds() + 1000.0, 0.0, false);
					if (!presenter.HasPreparedLayerWork(LayerKind::Controls) || rasters != before+1 ||
						bar.capacity.cx != 64 || bar.capacity.cy != 32) return fail("whiteboard no-damage maintenance raster");
					const auto trimCreated = stats.surfacesCreated;
					const auto oldBar = dcomp ? tree.upper[index].tiles.front().surfaceId : 0;
					const auto trimId = dcomp && !state.prepared[index].dcomp.empty() ? state.prepared[index].dcomp.front().surfaceId : 0;
					probe.failCommits = 1;
					if (presenter.SubmitLayers() != SubmitResult::Retry || controls.committedRevision != revision ||
						layers.Committed(LayerKind::Controls).tiles.front().capacity.cy != 512 ||
						retention.deadline != expiry || retention.accepted.cy != 512)
						return fail("whiteboard rejected trim preserves accepted capacity");
					if (dcomp)
					{
						const auto& gpu = tree.upper[index].tiles.front();
						if (!trimId || trimId == oldBar || gpu.surfaceId != oldBar || !gpu.spare || gpu.spareId != trimId ||
							gpu.spare.Get() == gpu.surface.Get() || gpu.retired || !layers.NeedsRebuild())
							return fail("whiteboard rejected trim separates accepted and unsubmitted surfaces");
					}
					retention.Apply(bar);
					if (presenter.SubmitLayers() != SubmitResult::Accepted || controls.committedRevision <= revision ||
						bar.capacity.cx != 64 || bar.capacity.cy != 32 || bar.mainBarHitVersion != 7)
						return fail("whiteboard capacity retry");
					if (dcomp && (tree.upper[index].tiles.front().surfaceId != trimId || stats.surfacesCreated != trimCreated ||
						tree.LayerBytes() != 64*32*4)) return fail("whiteboard direct retry reuses rejected trim and releases old surface");
					retention.Accept(bar, expiry);
					retention.Prepare(expiry+1);
					if (retention.deadline || retention.due || presenter.SubmitLayers() != SubmitResult::Unchanged ||
						(dcomp ? tree.upper[index].tiles.front().spare.Get() != nullptr :
							!state.manualSpares[index].empty() && state.manualSpares[index].front().texture))
						return fail("whiteboard 5001ms idle and retired texture release");
					// 在正常回收路径读回像素，确认无业务计划时也执行整块回调，释放旧大资源后不多交一帧。
					const auto openCreated = stats.surfacesCreated;
					const auto started = QpcMilliseconds();
					if (!paint(expiry+2, true, 32, true) || !paint(expiry+3, false, 32, true) ||
						retention.deadline != expiry+5003 || !large()) return fail("whiteboard second retention period");
					if (dcomp)
					{
						const auto screen = [&]() -> const DCompLayerTile& { return tree.upper[index].tiles.front(); };
						const auto first = screen().spareId, second = screen().surfaceId;
						const auto warm = stats.surfacesCreated, reused = stats.surfacesReused;
						const auto peak = tree.LayerBytes();
						const double openMs = QpcMilliseconds() - started;
						if (!first || !second || first == second || !screen().spare || screen().surface.Get() == screen().spare.Get() ||
							warm != openCreated+2 || peak != 2*640*512*4)
							return fail("whiteboard prepaint reserves exactly one separate surface per side");
						const auto warmRasters = rasters;
						bar.damage = {2,2,10,10}; // 每次都实际光栅，不能靠空损伤早退满足创建上限。
						const double warmStart = QpcMilliseconds();
						for (int k = 0; k < 6; ++k)
							if (!paint(expiry+4+k, false, 32, true) || screen().surfaceId != (k%2 ? second : first) ||
								screen().spareId != (k%2 ? first : second) || screen().retired || tree.LayerBytes() != peak)
								return fail("whiteboard alternates the same two physical surfaces");
						const double warmMs = QpcMilliseconds() - warmStart;
						bar.redraw = true;
						const auto accepted = controls.committedRevision;
						presenter.PrepareLayerWork(QpcMilliseconds()+1000.0, 0.0, false);
						probe.failCommits = 1;
						if (!presenter.HasPreparedLayerWork(LayerKind::Controls) || presenter.SubmitLayers() != SubmitResult::Retry ||
							controls.committedRevision != accepted || screen().surfaceId != second || screen().spareId != first ||
							!paint(expiry+10, false, 32, true) || controls.committedRevision <= accepted ||
							screen().surfaceId != first || screen().spareId != second || !paint(expiry+11, false, 32, true) ||
							rasters != warmRasters+9 || stats.surfacesCreated != warm || stats.surfacesReused != reused+9 || tree.LayerBytes() != peak)
							return fail("whiteboard rejected prepaint retries without a third allocation or loss of the front");
						const auto committedBefore = controls.committedRevision;
						const auto calls = stats.commits;
						bar.redraw = true;
						presenter.PrepareLayerWork(QpcMilliseconds()+1000.0, 0.0, false);
						probe.failAfterCommit = true;
						if (!presenter.HasPreparedLayerWork(LayerKind::Controls) || presenter.SubmitLayers() != SubmitResult::Retry ||
							probe.failAfterCommit || stats.commits != calls+1 || controls.committedRevision != committedBefore ||
							!layers.NeedsRebuild() || screen().keepForRetry || screen().spare || screen().retired)
							return fail("post-Commit failure keeps both uncertain surfaces out of the spare pool");
						if (!paint(expiry+12, false, 32, true) || layers.NeedsRebuild() || controls.committedRevision <= committedBefore ||
							screen().surfaceId == first || screen().surfaceId == second || screen().spare ||
							stats.surfacesCreated != warm+1 || tree.LayerBytes() != 640*512*4)
							return fail("post-Commit retry rebuilds the visual tree on a fresh surface");
						bar.damage = {};
						std::fprintf(stderr, "[Draw3Layers] whiteboard DComp openCreated=2 openMs=%.3f warmFrames=6 warmMs=%.3f "
							"warmCreated=0 retryCreated=0 postCommitRebuilt=1 peakBarBytes=%llu\n", openMs, warmMs, static_cast<unsigned long long>(peak));
					}
					const auto trims = stats.surfacesCreated;
					const auto drawn = rasters;
					bool inspectedBar = false;
					probe.inspect = [&](LayerKind kind, size_t j, IDXGISurface* surface, POINT offset, SIZE size, bool) {
						ComPtr<IDXGISurface2> drawable;
						ComPtr<ID3D11Texture2D> texture;
						UINT subresource = 0;
						if (kind != LayerKind::Controls || j || size.cx != 64 || size.cy != 32 ||
							FAILED(surface->QueryInterface(IID_PPV_ARGS(&drawable))) ||
							FAILED(drawable->GetResource(IID_PPV_ARGS(&texture), &subresource))) return E_FAIL;
						std::vector<std::uint32_t> pixels;
						inspectedBar = readPixels(texture.Get(), subresource,
							{offset.x, offset.y, offset.x+64, offset.y+32}, pixels) &&
							std::all_of(pixels.begin(), pixels.end(), [](auto pixel) { return pixel == 0xffff0000u; });
						return inspectedBar ? S_OK : E_FAIL;
					};
					retention.Prepare(expiry+5003);
					retention.Apply(bar);
					presenter.PrepareLayerWork(QpcMilliseconds()+1000.0, 0.0, false);
					if (!presenter.HasPreparedLayerWork(LayerKind::Controls) || presenter.SubmitLayers() != SubmitResult::Accepted ||
						stats.surfacesCreated != trims+1 || rasters != drawn+1) return fail("whiteboard single idle trim");
					probe.inspect = {};
					if (!dcomp)
					{
						std::vector<std::uint32_t> pixels;
						inspectedBar = readPixels(state.manualTiles[index].front().texture.Get(), 0, {0,0,64,32}, pixels) &&
							std::all_of(pixels.begin(), pixels.end(), [](auto pixel) { return pixel == 0xffff0000u; });
					}
					retention.Accept(bar, expiry+5003);
					if (!inspectedBar || retention.deadline || presenter.SubmitLayers() != SubmitResult::Unchanged ||
						(dcomp ? tree.LayerBytes() != 64*32*4 : state.manualSpares[index].front().texture.Get() != nullptr))
						return fail("whiteboard compact pixels and released spare after idle maintenance");
					std::fprintf(stderr, "[Draw3Layers] whiteboard %s cycles=10 growth=1 surfaces=%llu retry=1 compact=%ldx%ld\n",
						TransparentPresentModeName(mode), static_cast<unsigned long long>(stats.surfacesCreated-created),
						bar.capacity.cx, bar.capacity.cy);
					// 固定块中移动并消失。手动后缓冲可能停在 N−2，DComp 图集只可读本次请求区。
					RECT marker{};
					presenter.SetLayerPainter([&](LayerKind kind, size_t j, ID2D1DeviceContext* dc, std::uint64_t) {
						if (kind != LayerKind::Controls || j) return E_FAIL;
						if (!IsRectEmpty(&marker))
						{
							dc->PushAxisAlignedClip(D2D1::RectF(float(marker.left), float(marker.top),
								float(marker.right), float(marker.bottom)), D2D1_ANTIALIAS_MODE_ALIASED);
							dc->Clear(D2D1::ColorF(D2D1::ColorF::Red));
							dc->PopAxisAlignedClip();
						}
						return S_OK;
					});
					std::vector<std::uint32_t> observed(64*32, 0xffff0000u);
					// 按物理表面分别拼读回区。所有补丁若共用一张图，N−1 的清除会掩盖 N−2 的残影。
					const auto compactId = dcomp ? tree.upper[index].tiles.front().surfaceId : 0;
					std::uint64_t otherId = 0, updatedId = 0;
					std::vector<std::uint32_t> compactPixels = observed, otherPixels(64*32, 0xdeadbeefu);
					unsigned updates = 0;
					probe.inspectUpdate = [&](std::uint64_t id, IDXGISurface* surface, POINT offset, RECT region) {
						ComPtr<IDXGISurface2> drawable;
						ComPtr<ID3D11Texture2D> texture;
						UINT subresource = 0;
						const LONG w = region.right - region.left, h = region.bottom - region.top;
						std::vector<std::uint32_t> patch;
						if (region.left < 0 || region.top < 0 || region.right > 64 || region.bottom > 32 ||
							FAILED(surface->QueryInterface(IID_PPV_ARGS(&drawable))) ||
							FAILED(drawable->GetResource(IID_PPV_ARGS(&texture), &subresource)) ||
							!readPixels(texture.Get(), subresource, {offset.x, offset.y, offset.x+w, offset.y+h}, patch)) return E_FAIL;
						if (!otherId && id != compactId) otherId = id;
						if (!id || (id != compactId && id != otherId)) return E_FAIL;
						const RECT thirdDamage{1,1,32,16};
						if (updates == 2 && !EqualRect(&region, &thirdDamage)) return E_FAIL;
						updatedId = id;
						auto& pixels = id == compactId ? compactPixels : otherPixels;
						for (LONG y = 0; y < h; ++y)
							std::copy_n(patch.data()+y*w,w,pixels.data()+(region.top+y)*64+region.left);
						++updates;
						return S_OK;
					};
					const auto moveMarker = [&](RECT next, bool cancel = false) {
						UnionRect(&bar.damage, &marker, &next);
						if (!updates) bar.damage = {0,0,64,32};
						marker = next;
						bar.redraw = bar.partial = true;
						const auto prior = updates;
						const auto front = dcomp ? tree.upper[index].tiles.front().surfaceId : 0;
						const auto version = controls.committedRevision;
						presenter.PrepareLayerWork(QpcMilliseconds()+1000.0, 0.0, false);
						if (!presenter.HasPreparedLayerWork(LayerKind::Controls)) return false;
						if (dcomp && (updatedId == front || tree.upper[index].tiles.front().surfaceId != front)) return false;
						if (cancel)
						{
							presenter.CancelPreparedLayerWork(LayerKind::Controls);
							if (dcomp && (tree.upper[index].tiles.front().surfaceId != front ||
								tree.upper[index].tiles.front().spareId != updatedId || controls.committedRevision != version)) return false;
							return true;
						}
						if (presenter.SubmitLayers() != SubmitResult::Accepted) return false;
						if (dcomp)
						{
							if (updates != prior+1) return false;
							if (tree.upper[index].tiles.front().surfaceId != updatedId ||
								tree.upper[index].tiles.front().spareId != front) return false;
							observed = updatedId == compactId ? compactPixels : otherPixels;
						}
						else
						{
							if (!readPixels(state.manualTiles[index].front().texture.Get(),0,{0,0,64,32},observed)) return false;
							++updates;
						}
						for (LONG y = 0; y < 32; ++y)
							for (LONG x = 0; x < 64; ++x)
								if (observed[y*64+x] != (PtInRect(&marker, {x,y}) ? 0xffff0000u : 0u)) return false;
						return true;
					};
					if (!moveMarker({1,1,9,9}) || !moveMarker({12,4,20,12})) return fail("whiteboard marker warmup");
					const auto warm = stats.surfacesCreated;
					if (!moveMarker({24,8,32,16}) || !moveMarker({44,12,52,20},true) ||
						!moveMarker({54,16,62,24}) || !moveMarker({}) || stats.surfacesCreated != warm)
						return fail("whiteboard moving pixels, cancelled prepaint reuse and removal");
					probe.inspectUpdate = {};
					std::fprintf(stderr, "[Draw3Layers] whiteboard moving pixels %s accepted=5 cancelled=1 newAfterWarmup=0\n",
						TransparentPresentModeName(mode));
					if (dcomp)
					{
						// 换规格后取消预绘，同规格直接提交原先会绕过已经归还的备用槽再创建一次。
						const auto front = tree.upper[index].tiles.front().surfaceId;
						bar.capacityReserve = {640,512};
						bar.capacityAnimating = bar.redraw = true;
						presenter.PrepareLayerWork(QpcMilliseconds()+1000.0, 0.0, false);
						if (!presenter.HasPreparedLayerWork(LayerKind::Controls) || state.prepared[index].dcomp.empty() ||
							stats.surfacesCreated != warm+1) return fail("whiteboard resized candidate before cancellation");
						const auto id = state.prepared[index].dcomp.front().surfaceId;
						presenter.CancelPreparedLayerWork(LayerKind::Controls);
						if (tree.upper[index].tiles.front().surfaceId != front || !id || id == front ||
							presenter.SubmitLayers() != SubmitResult::Accepted || tree.upper[index].tiles.front().surfaceId != id ||
							tree.LayerBytes() != 640*512*4 || stats.surfacesCreated != warm+1)
							return fail("whiteboard direct apply reuses cancelled resize without retaining smaller surface");
					}
					controls.tiles.clear();
					if (presenter.SubmitLayers() != SubmitResult::Accepted) return fail("release whiteboard capacity fixture");
					if (dcomp && tree.LayerBytes()) return fail("whiteboard release drops both physical surfaces");
				}
				presenter.SetLayerPainter({});
				tree.probe = nullptr;
				probe = {};
				if (IsUlwMode(mode) && !RunSleepingShapeEditorWithdrawalTest(presenter, shape))
					return fail("sleeping editor withdrawal submits immediately and returns the contact to canvas");
				{
					// 大图形：控制点跨出 512，验证编辑层单块。
					ConstructionSession large;
					if (!large.Begin({PresetKind::Polygon, CreationMode::Points}, {}, shapeId))
						return fail("begin large shape editor fixture");
					for (Vec2 point : {Vec2{24,24}, Vec2{1400,1000}, Vec2{1400,24}})
						if (!large.ConfirmDrag(point, point)) return fail("confirm large editor fixture point");
					auto big = std::make_shared<ShapeUiSnapshot>(*shape);
					big->identity.generation = shape->identity.generation + 100; // 新代次，不被上一用例的层时钟挡住。
					big->object = large.Candidate();
					big->construction = large.Status();
					GeometryResult bigGeometry;
					if (!big->object || !BuildGeometry(*big->object, bigGeometry, {1.f})) return fail("large editor geometry");
					big->bounds = bigGeometry.bounds;
					big->handles.clear();
					for (size_t i = 0; i < large.Points().size(); ++i)
						big->handles.push_back({static_cast<std::uint32_t>(1000+i), EditHandleKind::Vertex, large.Points()[i]});
					if (!RunShapeEditorSingleTileTest(presenter, big))
						return fail("large shape editor uses one tile and rasterizes it once per update");
				}
				if (!presenter.ReleaseSession(true) || !presenter.Initialize(target, graphics, renderer, 96, 96, callbacks, options))
					return fail("reset native cursor fixture");
			}
			auto& table = presenter.SceneTarget().upperLayers;
			const auto submit = [&] { return presenter.SubmitLayers(); };
			const auto baseBytes = presenter.SurfacePayloadBytes();
			if (submit() != SubmitResult::Unchanged || presenter.LayerCommitCount()) return fail("empty target");
			const auto colors = std::array{D2D1::ColorF(D2D1::ColorF::Red), D2D1::ColorF(D2D1::ColorF::Green),
				D2D1::ColorF(D2D1::ColorF::Blue)};
			const std::array<std::uint32_t, 3> bgra{0xffff0000u, 0xff008000u, 0xff0000ffu};
			const auto prepareBoardOverlap = [&] {
				presenter.SetLayerPainter([&](LayerKind kind, size_t, ID2D1DeviceContext* dc, std::uint64_t) {
					dc->Clear(colors[static_cast<size_t>(kind)]);
					return S_OK;
				});
				for (auto kind : Layers::order) table.Ensure(kind).tiles.push_back({{4, 7, 17, 16}});
			};
			unsigned paints = 0;
			// 局部重画读回：控件块按屏幕列画 10 像素宽的色格，颜色取 screenCells（屏幕 x = 50 + 10k）。
			bool cellMode = false;
			std::array<size_t, 5> screenCells{};
			const RECT* cellTile = nullptr;
			presenter.SetLayerPainter([&](LayerKind kind, size_t, ID2D1DeviceContext* dc, std::uint64_t)
			{
				if (cellMode && kind == LayerKind::Controls && cellTile)
				{
					ComPtr<ID2D1SolidColorBrush> brush;
					const HRESULT created = dc->CreateSolidColorBrush(colors[0], brush.GetAddressOf());
					if (FAILED(created)) return created;
					for (LONG x = 0; x < cellTile->right - cellTile->left; x += 10)
					{
						const auto k = size_t((cellTile->left + x - 50) / 10);
						brush->SetColor(colors[k < screenCells.size() ? screenCells[k] : 0]);
						dc->FillRectangle(D2D1::RectF(float(x), 0, float(x + 10), float(cellTile->bottom - cellTile->top)), brush.Get());
					}
					return S_OK;
				}
				++paints;
				// 三种不透明颜色，左上角另外留一格白色，以便读回核对相对于更新偏移的坐标。
				dc->Clear(colors[static_cast<size_t>(kind)]);
				ComPtr<ID2D1SolidColorBrush> white;
				const HRESULT hr = dc->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), white.GetAddressOf());
				if (SUCCEEDED(hr)) dc->FillRectangle(D2D1::RectF(0, 0, 2, 2), white.Get());
				return hr;
			});
			if (!dcomp)
			{
				auto& state = *presenter.impl_;
				const auto initialReadback = state.primaryUlwPresenter.ReadbackPayloadBytes();
				DirtyRegion user32Rects;
				state.primaryUlwPresenter.testCommitRects = &user32Rects;
				const bool ulw = IsUlwMode(mode);
				bool full = false;
				if (!presenter.PrepareManualCanvas(false, full) || full || state.cleanCanvas)
					return fail("empty desktop allocated clean canvas");
				auto& controls = table.Ensure(LayerKind::Controls);
				controls.tiles.push_back({{34, 7, 47, 16}});
				auto& cursor = table.Ensure(LayerKind::Cursor);
				cursor.tiles.push_back({{4, 7, 17, 16}});
				auto& tile = cursor.tiles.front();
				const RECT surface{0, 0, 96, 96};
				constexpr auto canvasBytes = 96 * 96 * 4;
				const auto drawBase = [&] {
					return presenter.DrawCanvas(true, [&] {
						renderer.ClearRTV(renderer.backBufferRTV.Get(), {1, 0, 0, 1});
						return true;
					});
				};
				const auto pixel = [&](LONG x, LONG y) -> std::optional<DWORD>
				{
					if (ulw)
					{
						const auto& output = state.primaryUlwPresenter;
						if (!output.dibBits) return std::nullopt;
						return static_cast<const DWORD*>(output.dibBits)[size_t(y) * output.dibWidth + x];
					}
					ComPtr<ID3D11Texture2D> staging;
					D3D11_TEXTURE2D_DESC desc{};
					desc.Width = desc.Height = desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
					desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
					desc.Usage = D3D11_USAGE_STAGING;
					desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
					if (FAILED(graphics.device->CreateTexture2D(&desc, nullptr, staging.GetAddressOf()))) return std::nullopt;
					const D3D11_BOX box{UINT(x), UINT(y), 0, UINT(x + 1), UINT(y + 1), 1};
					graphics.context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, renderer.backBufferTexture.Get(), 0, &box);
					D3D11_MAPPED_SUBRESOURCE mapped{};
					if (FAILED(graphics.context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return std::nullopt;
					const auto value = *static_cast<const DWORD*>(mapped.pData);
					graphics.context->Unmap(staging.Get(), 0);
					return value;
				};
				if (!presenter.PrepareManualCanvas(false, full) || !full ||
					presenter.SurfacePayloadBytes() != baseBytes + canvasBytes ||
					submit() != SubmitResult::Retry || presenter.Present(surface, true) ||
					!drawBase() || !presenter.Present(surface, true) ||
					!cursor.committedRevision || presenter.SurfacePayloadBytes() != baseBytes + canvasBytes + 2 * 13 * 9 * 4 ||
					paints != 2 || pixel(38, 11) != bgra[1] || pixel(8, 11) != bgra[2]) return fail("first full clean canvas and tile payload");

				full = false;
				if (!presenter.PrepareManualCanvas(false, full) || full || submit() != SubmitResult::Unchanged)
					return fail("static visible tile keeps clean canvas without submitting");
				const DWORD green = 0xff00ff00;
				if (ulw)
				{
					// 已入槽的上一轮画布像素不能丢，也不能在本轮另行提交一次。
					DirtyRegion deferred;
					deferred.Add({75, 25, 76, 26});
					const D3D11_BOX previous{75, 25, 0, 76, 26, 1};
					graphics.context->UpdateSubresource(state.cleanCanvas.Get(), 0, &previous, &green, sizeof(green), 0);
					auto& output = state.primaryUlwPresenter;
					if (!output.IssueCommit(state.cleanCanvas.Get(), deferred, false, 0.0, 0.0, false,
						UlwDirtyRectPresenter::CompletionPoint::Present, QpcMilliseconds(), 16.0, false).ok ||
						!output.pending.active || pixel(75, 25) != bgra[0]) return fail("deferred canvas fixture");
				}
				const auto before = presenter.CommittedPresentCount();
				const auto revision = cursor.committedRevision;
				OffsetRect(&tile.bounds, 30, 0);
				const RECT dot{65, 20, 66, 21};
				const D3D11_BOX box{65, 20, 0, 66, 21, 1};
				if (!presenter.DrawCanvas(false, [&] {
					graphics.context->UpdateSubresource(renderer.backBufferTexture.Get(), 0, &box, &green, sizeof(green), 0);
					return true;
				}) || !presenter.Present(dot, false) || presenter.CommittedPresentCount() != before + 1 ||
					cursor.committedRevision <= revision || paints != 2 || pixel(8, 11) != bgra[0] || pixel(38, 11) != bgra[2] ||
					pixel(65, 20) != green || (ulw && pixel(75, 25) != green)) return fail("move restores clean pixels and combines canvas in one submit");
				const RECT bounds{4, 7, ulw ? 76L : 66L, ulw ? 26L : 21L};
				const auto observation = presenter.LastPresentObservation();
				if (!EqualRect(&observation.dirtyBounds, &bounds) ||
					(ulw ? state.primaryUlwPresenter.lastCommittedRectCount != 1 || user32Rects.Rects().size() != 1 ||
						!EqualRect(&user32Rects.Rects().front(), &bounds) : observation.dirtyRectCount != 3))
					return fail("atomic ULW bounds or Win7 multi-rect submit");

				std::array<RECT, 17> islands{};
				for (LONG i = 0; i < 17; ++i) islands[i] = {2 * i, 56, 2 * i + 1, 57};
				const D3D11_BOX gap{1, 56, 0, 2, 57, 1};
				graphics.context->UpdateSubresource(renderer.backBufferTexture.Get(), 0, &gap, &green, sizeof(green), 0);
				if (ulw) static_cast<DWORD*>(state.primaryUlwPresenter.dibBits)[56 * state.primaryUlwPresenter.dibWidth + 1] = green;
				if (!presenter.Present(islands, false) || presenter.CompleteUlwBeforeIdle().failed ||
					presenter.LastPresentObservation().dirtyRectCount != 1 ||
					pixel(1, 56) != bgra[0]) return fail("17 rect fallback repaints gap inside bounds");

				state.directCompositionPresenter.probe = &probe;
				probe.failCommits = 1;
				const auto prior = cursor.committedRevision;
				OffsetRect(&tile.bounds, 20, 0);
				if (submit() != SubmitResult::Retry || cursor.committedRevision != prior ||
					table.Committed(cursor.kind).tiles.front().bounds.left != 34 ||
					submit() != SubmitResult::Accepted || pixel(38, 11) != bgra[1] || pixel(58, 11) != bgra[2])
					return fail("manual failure preserves hit until whole tile retries");
				{
					// 手动合成双缓冲：受理后换下的旧纹理留作备用，重画时复用；拒收时本轮候选还回备用，重试不新建。
					controls.tiles.front().visible = false;
					if (submit() != SubmitResult::Accepted) return fail("hide controls before manual spare checks");
					presenter.UpdateLayerDiagnostics(true, 0);
					auto& diagnostics = table.diagnostics;
					const auto repaint = [&] { tile.redraw = true; return submit() == SubmitResult::Accepted; };
					const auto createdBefore = diagnostics.surfacesCreated;
					const auto objectsBefore = renderer.DrawObjects();
					bool ok = repaint() && repaint();
					const auto created = diagnostics.surfacesCreated, reused = diagnostics.surfacesReused;
					// 单位图：预热中每张新建的块纹理只建一张位图（绘制目标与合成源共用）。
					const auto warmBitmaps = renderer.DrawObjects().d2dTargetBitmaps - objectsBefore.d2dTargetBitmaps;
					if (!ok || warmBitmaps != created - createdBefore)
					{
						std::fprintf(stderr, "[Draw3Layers] manual warm bitmaps=%llu textures=%llu\n",
							static_cast<unsigned long long>(warmBitmaps), static_cast<unsigned long long>(created - createdBefore));
						return fail("manual tile texture owns a single target bitmap");
					}
					// 块纹理的单位图与 RTV、后备缓冲位图都随所有者保存：轮换两张纹理的连续重画不再新建。
					const auto objects = renderer.DrawObjects();
					for (int k = 0; k < 4 && ok; ++k) ok = repaint();
					if (!ok || diagnostics.surfacesCreated != created || diagnostics.surfacesReused != reused + 4 ||
						pixel(58, 11) != bgra[2] || renderer.DrawObjects().d2dTargetBitmaps != objects.d2dTargetBitmaps ||
						renderer.DrawObjects().renderTargetViews != objects.renderTargetViews)
						return fail("manual repaint reuses the spare texture");
					tile.redraw = true;
					probe.failCommits = 1;
					const size_t cursorIndex = size_t(cursor.kind);
					const auto* onScreen = state.manualTiles[cursorIndex].front().texture.Get();
					// 拒收当刻：屏上纹理不变，归还备用槽的是本轮另一张候选纹理（候选从未写入屏上纹理）。
					if (submit() != SubmitResult::Retry || state.manualTiles[cursorIndex].front().texture.Get() != onScreen ||
						state.manualSpares[cursorIndex].empty() || !state.manualSpares[cursorIndex].front().texture ||
						state.manualSpares[cursorIndex].front().texture.Get() == onScreen ||
						submit() != SubmitResult::Accepted || diagnostics.surfacesCreated != created || pixel(58, 11) != bgra[2])
						return fail("manual rejected candidate returns to the spare slot");
				}
				{
					// 原生光标块：RTV 随块纹理（含备用纹理）保存，轮换两张纹理的连续重画不再新建。
					presenter.SetCursorTilePainter([&](size_t)
					{
						renderer.ClearRTV(renderer.backBufferRTV.Get(), {0, 0, 1, 1});
						return true;
					});
					const auto repaint = [&] { tile.redraw = true; return submit() == SubmitResult::Accepted; };
					const auto viewsBefore = renderer.DrawObjects().renderTargetViews;
					bool ok = repaint() && repaint();
					const auto views = renderer.DrawObjects().renderTargetViews;
					for (int k = 0; k < 4 && ok; ++k) ok = repaint();
					const size_t cursorIndex = size_t(cursor.kind);
					const bool cached = !state.manualTiles[cursorIndex].empty() && state.manualTiles[cursorIndex].front().rtv;
					presenter.SetCursorTilePainter({});
					// 恢复 D2D 绘制的块内容，后续用例按原像素断言。
					ok = ok && cached && views - viewsBefore <= 2 && renderer.DrawObjects().renderTargetViews == views && repaint();
					if (!ok) return fail("manual native cursor repaint reuses tile render target views");
				}
				{
					// 局部重画：复用备用纹理时按纹理已绘修订合并损伤历史；拒收、坐标平移后读回与整块结果一致。
					auto& cells = controls.tiles.front();
					cells = {{60, 30, 90, 40}};
					cells.capacityPolicy = Layers::CapacityPolicy::Dynamic;
					cellMode = true;
					cellTile = &cells.bounds;
					screenCells = {0, 0, 0, 0, 0};
					const auto matches = [&]
					{
						for (LONG x = cells.bounds.left; x < cells.bounds.right; x += 10)
							if (pixel(x + 5, 35) != bgra[screenCells[size_t((x - 50) / 10)]]) return false;
						return true;
					};
					const auto change = [&](size_t k, size_t color)
					{
						screenCells[k] = color;
						cells.partial = true;
						cells.redraw = true;
						cells.damage = {LONG(50 + 10 * k) - cells.bounds.left, 0, LONG(60 + 10 * k) - cells.bounds.left, 10};
						return submit() == SubmitResult::Accepted && matches();
					};
					bool ok = submit() == SubmitResult::Accepted && matches();
					// ULW 记录实际提交区域：就地光栅首次局部更新没有可复用的备用纹理，按整块提交；
					// 之后备用纹理历史完整，只提交本格（第 3 格）。
					const auto committed = [&](RECT expected)
					{
						return !ulw || (user32Rects.Rects().size() == 1 && EqualRect(&user32Rects.Rects().front(), &expected));
					};
					// 连续三次局部更新：第三次复用的备用纹理停在第一次之后，须补画第二次的损伤。
					ok = ok && change(1, 1) && committed({60, 30, 90, 40}) && change(3, 2) && committed({80, 30, 90, 40}) &&
						change(2, 1) && change(1, 2);
					if (!ok) return fail("manual partial redraw merges the spare texture's damage history");
					// 已预绘的本批损伤不能误判成上批补画。逐像素对照同一状态的整块重画。
					if (ulw)
					{
						cells.damage = {10, 0, 20, 10};
						cells.redraw = true;
						screenCells[2] = 2;
						presenter.PrepareLayerWork(QpcMilliseconds() + 1000.0, 0.0, false);
						const RECT local{70, 30, 80, 40};
						if (!presenter.HasPreparedLayerWork(LayerKind::Controls) || submit() != SubmitResult::Accepted ||
							user32Rects.Rects().size() != 1 || !EqualRect(&user32Rects.Rects().front(), &local) || !matches())
							return fail("prepared manual tile submits only its local damage");
						const auto* dib = static_cast<const DWORD*>(state.primaryUlwPresenter.dibBits);
						const std::vector<DWORD> partial(dib, dib + 96 * 96);
						cells.partial = false;
						cells.redraw = true;
						if (submit() != SubmitResult::Accepted ||
							!std::equal(partial.begin(), partial.end(), static_cast<const DWORD*>(state.primaryUlwPresenter.dibBits)))
							return fail("partial and full manual composition match pixel for pixel");
					}
					screenCells[2] = 0;
					cells.partial = true;
					cells.redraw = true;
					cells.damage = {10, 0, 20, 10};
					probe.failCommits = 1;
					if (submit() != SubmitResult::Retry || submit() != SubmitResult::Accepted || !matches())
						return fail("manual partial redraw survives a rejected commit");
					// 拒收后 UI 侧已按光栅确认：下一批没有新损伤、只换命中版本，未上屏的损伤仍须画出。
					screenCells[1] = 0;
					cells.partial = true;
					cells.redraw = true;
					cells.damage = {0, 0, 10, 10};
					probe.failCommits = 1;
					if (submit() != SubmitResult::Retry) return fail("reject the partial raster before a damage-free batch");
					cells.redraw = false;
					cells.damage = {};
					++cells.mainBarHitVersion;
					const auto noDamageResult = submit();
					if (noDamageResult != SubmitResult::Accepted)
					{
						std::fprintf(stderr, "[Draw3Layers] damage-free batch result=%d\n", int(noDamageResult));
						return fail("manual damage-free batch after a rejected raster is accepted");
					}
					if (!matches())
					{
						for (LONG x = cells.bounds.left; x < cells.bounds.right; x += 10)
							std::fprintf(stderr, "[Draw3Layers] cell x=%ld pixel=%08lx expected=%08x\n", x,
								static_cast<unsigned long>(pixel(x + 5, 35).value_or(0)), bgra[screenCells[size_t((x - 50) / 10)]]);
						return fail("manual partial redraw repaints a rejected raster's damage without new damage");
					}
					// 块原点平移、内容随之平移：只报告新露出的一格，仍须整块重画。
					screenCells[0] = 2;
					OffsetRect(&cells.bounds, -10, 0);
					cells.partial = true;
					cells.redraw = true;
					cells.damage = {0, 0, 10, 10};
					if (submit() != SubmitResult::Accepted || !matches())
						return fail("manual partial redraw repaints the whole tile when the mapping moves");
					cellMode = false;
					cellTile = nullptr;
					cells = {{34, 7, 47, 16}};
					cells.visible = false;
					if (submit() != SubmitResult::Accepted) return fail("hide controls after partial redraw checks");
				}

				controls.tiles.front().visible = false;
				tile.visible = false;
				if (!presenter.PrepareManualCanvas(false, full) || !state.cleanCanvas || submit() != SubmitResult::Accepted)
					return fail("last hidden tile restores clean pixels");
				if (!state.cleanLifetime.hiddenSince) return fail("missing hidden deadline");
				// 推进生产回收期限，不让 GPU 用例实等三秒；边界由 headless 用例精确覆盖。
				state.cleanLifetime.hiddenSince = GetTickCount64() - Layers::CleanCanvasLifetime::hiddenGraceMs - 1;
				if (!presenter.PrepareManualCanvas(false, full) || state.cleanCanvas ||
					presenter.SurfacePayloadBytes() != baseBytes + state.primaryUlwPresenter.ReadbackPayloadBytes() - initialReadback)
					return fail("idle release and byte count");
				tile.visible = true;
				if (!presenter.PrepareManualCanvas(false, full) || !full || !drawBase() || !presenter.Present(surface, true))
					return fail("show after release requires a full rebuild");
				if (!ulw) presenter.SetOutputTarget(TransparentOutputTarget::SelectionUlw);
				full = false;
				if (!presenter.PrepareManualCanvas(true, full) || !full || state.cleanCanvas ||
					!drawBase() || !presenter.Present(surface, true) || table.Committed(cursor.kind).tiles.front().visible)
					return fail("selection releases clean canvas and hides layers");
				const auto& selected = ulw ? state.primaryUlwPresenter : state.selectionUlwPresenter;
				if (!selected.dibBits || static_cast<const DWORD*>(selected.dibBits)[11 * selected.dibWidth + 58] != bgra[0])
					return fail("selection readback contains only canvas");
				state.primaryUlwPresenter.testCommitRects = nullptr;
				if (!presenter.ReleaseSession(true) || presenter.SurfacePayloadBytes()) return fail("desktop leave");

				if (ulw && RunHiddenCursorLayerFrameTest(target, true) != 0) return fail("ULW production mixed frame");
				target.workspace = Bridge::Workspace::Whiteboard;
				if (!presenter.Initialize(target, graphics, renderer, 96, 96, callbacks, options)) return fail("whiteboard test target");
				full = false;
				const auto boardBase = presenter.SurfacePayloadBytes();
				const auto boardReadback = state.primaryUlwPresenter.ReadbackPayloadBytes();
				if (!presenter.PrepareManualCanvas(true, full) || !full || !drawBase() ||
					!presenter.Present(surface, true) || presenter.CompleteUlwBeforeIdle().failed ||
					presenter.SurfacePayloadBytes() != boardBase + canvasBytes + state.primaryUlwPresenter.ReadbackPayloadBytes() - boardReadback)
					return fail("whiteboard move mode resident without upper tiles");
				const auto generation = graphics.d2dGeneration;
				presenter.MarkRuntimeFailure(DXGI_ERROR_DEVICE_REMOVED);
				full = false;
				if (!presenter.RecoverFromRuntimeFailure() || graphics.d2dGeneration == generation ||
					!presenter.PrepareManualCanvas(true, full) || !full || !drawBase() || !presenter.Present(surface, true) ||
					presenter.CompleteUlwBeforeIdle().failed || pixel(8, 11) != bgra[0])
					return fail("whiteboard device rebuild");
				prepareBoardOverlap();
				if (submit() != SubmitResult::Accepted || pixel(8, 11) != bgra[1]) return fail("whiteboard controls over cursor");
				OffsetRect(&table.Ensure(LayerKind::Cursor).tiles.front().bounds, 6, 0);
				if (submit() != SubmitResult::Accepted || pixel(12, 11) != bgra[1] || pixel(20, 11) != bgra[2])
					return fail("whiteboard cursor moves under static controls");
				table.Ensure(LayerKind::Controls).tiles.front().visible = false;
				if (submit() != SubmitResult::Accepted || pixel(8, 11) != bgra[0] || pixel(12, 11) != bgra[2] ||
					!presenter.ReleaseSession(true) || presenter.SurfacePayloadBytes()) return fail("whiteboard uncover and leave");
				std::fprintf(stderr, "[Draw3Layers] PASS %s manual composition\n", TransparentPresentModeName(mode));
				continue;
			}
			for (auto kind : Layers::order) table.Ensure(kind).tiles.push_back({{4, 7, 17, 16}});
			auto& tree = presenter.impl_->directCompositionPresenter;
			if (tree.canvas || tree.LayerBytes()) return fail("empty canvas tree");
			tree.probe = &probe;
			unsigned updates = 0, firstUpdates = 0;
			probe.inspect = [&](LayerKind kind, size_t index, IDXGISurface* surface, POINT offset, SIZE size, bool first)
			{
				const auto& tile = table.Ensure(kind).tiles[index];
				const LONG width = tile.bounds.right - tile.bounds.left, height = tile.bounds.bottom - tile.bounds.top;
				if (size.cx != (first ? tile.capacity.cx : width) || size.cy != (first ? tile.capacity.cy : height)) return E_FAIL;
				ComPtr<IDXGISurface2> subSurface;
				ComPtr<ID3D11Texture2D> source, staging;
				UINT subresource = 0;
				HRESULT hr = surface->QueryInterface(IID_PPV_ARGS(subSurface.GetAddressOf()));
				if (SUCCEEDED(hr)) hr = subSurface->GetResource(IID_PPV_ARGS(source.GetAddressOf()), &subresource);
				if (FAILED(hr)) return hr;
				D3D11_TEXTURE2D_DESC desc{};
				desc.Width = UINT(size.cx);
				desc.Height = UINT(size.cy);
				desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
				desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
				desc.Usage = D3D11_USAGE_STAGING;
				desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
				hr = graphics.device->CreateTexture2D(&desc, nullptr, staging.GetAddressOf());
				if (FAILED(hr)) return hr;
				const D3D11_BOX box{UINT(offset.x), UINT(offset.y), 0, UINT(offset.x + size.cx), UINT(offset.y + size.cy), 1};
				graphics.context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, source.Get(), subresource, &box);
				D3D11_MAPPED_SUBRESOURCE mapped{};
				hr = graphics.context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
				if (FAILED(hr)) return hr;
				for (LONG y = 0; y < size.cy; ++y)
				{
					const auto* row = reinterpret_cast<const std::uint32_t*>(static_cast<const BYTE*>(mapped.pData) + size_t(y) * mapped.RowPitch);
					for (LONG x = 0; x < size.cx; ++x)
					{
						const auto expected = x >= width || y >= height ? 0u : x < 2 && y < 2 ? 0xffffffffu : bgra[static_cast<size_t>(kind)];
						if (row[x] != expected) hr = E_FAIL;
					}
				}
				graphics.context->Unmap(staging.Get(), 0);
				++updates;
				if (first) ++firstUpdates;
				return hr;
			};
			const std::vector<LayerKind> order(Layers::order.begin(), Layers::order.end());
			if (submit() != SubmitResult::Accepted || probe.attached != order || probe.tileAttachments != order ||
				probe.offsets != order || firstUpdates != 3 || presenter.SurfacePayloadBytes() != baseBytes + 3 * 13 * 9 * 4)
				return fail("ordered children, first full surfaces, pixel readback or target payload");
			if (probe.links.size() != 7 || probe.links[0].parent != tree.rootVisual.Get() ||
				probe.links[0].child != tree.canvas.Get()) return fail("canvas root child");
			for (size_t i = 0; i < order.size(); ++i)
			{
				const auto& group = probe.links[1 + i];
				const auto& block = probe.links[4 + i];
				if (group.parent != tree.rootVisual.Get() || group.child != tree.upper[i].container.Get() ||
					!group.above || group.relative != probe.links[i].child || block.parent != group.child ||
					block.child != tree.upper[i].tiles.front().visual.Get()) return fail("sibling Z order and block parent");
			}
			auto& cursor = table.Ensure(LayerKind::Cursor);
			auto& tile = cursor.tiles.front();
			const auto revision = cursor.committedRevision;
			OffsetRect(&tile.bounds, 12, -3);
			renderer.ClearRTV(renderer.backBufferRTV.Get(), {0, 0, 0, 0});
			if (!presenter.Present({0, 0, 96, 96}, true) || cursor.committedRevision != revision)
				return fail("canvas present published upper layer");
			if (submit() != SubmitResult::Accepted || cursor.committedRevision <= revision || updates != 3 ||
				probe.offsets.size() != 4 || submit() != SubmitResult::Unchanged || presenter.LayerCommitCount() != 2)
				return fail("offset only or unchanged batch");
			tile.redraw = true;
			if (submit() != SubmitResult::Accepted || updates != 4 || firstUpdates != 3) return fail("partial surface update");
			tile.bounds.right += 16;
			if (submit() != SubmitResult::Accepted || tile.capacity.cx != 29 || updates != 5 || firstUpdates != 4)
				return fail("surface growth");
			if (!renderer.Resize(presenter.SwapChain(), 80, 80) || !presenter.Resize(80, 80) || submit() != SubmitResult::Unchanged)
				return fail("canvas resize");
			probe.detached.clear();
			probe.tileAttachments.clear();
			tile.visible = false;
			if (submit() != SubmitResult::Accepted || probe.detached != std::vector{cursor.kind} || !probe.tileAttachments.empty() ||
				table.Committed(cursor.kind).tiles.front().visible) return fail("detach cursor");
			presenter.SetOutputTarget(TransparentOutputTarget::SelectionUlw);
			if (submit() != SubmitResult::Accepted || table.Committed(LayerKind::Controls).tiles.front().visible)
				return fail("hide upper layers for selection");
			presenter.SetOutputTarget(TransparentOutputTarget::PrimaryDrawpad);
			tile.visible = true;
			if (submit() != SubmitResult::Accepted || !table.Committed(cursor.kind).tiles.front().visible || updates != 5)
				return fail("reattach without repaint");
			table.Ensure(LayerKind::Controls).tiles.front().visible = false;
			const auto beforeFailure = cursor.committedRevision;
			OffsetRect(&tile.bounds, -2, 3);
			probe.failCommits = 1;
			if (submit() != SubmitResult::Retry || cursor.candidateRevision != beforeFailure ||
				presenter.CommittedLayerTiles(cursor.kind).tiles.front().bounds.left == tile.bounds.left) return fail("discard rejected candidate");
			probe.attached.clear();
			probe.tileAttachments.clear();
			probe.offsets.clear();
			if (submit() != SubmitResult::Accepted || probe.attached != order ||
				probe.tileAttachments != std::vector{LayerKind::ShapeEditor, LayerKind::Cursor} ||
				table.Committed(LayerKind::Controls).tiles.front().visible || probe.offsets != order || updates != 8 || firstUpdates != 7) return fail("complete retry batch");
			tile.redraw = true;
			probe.failCommits = 2;
			if (submit() != SubmitResult::Retry || submit() != SubmitResult::Recover || !presenter.RecoveryPending() ||
				!presenter.RecoverFromRuntimeFailure() || submit() != SubmitResult::Unchanged) return fail("retire after consecutive failures");
			const auto generation = graphics.d2dGeneration;
			const auto oldDevice = tree.deviceGeneration;
			const auto beforeLoss = firstUpdates;
			presenter.MarkRuntimeFailure(DXGI_ERROR_DEVICE_REMOVED);
			if (!presenter.RecoverFromRuntimeFailure() || graphics.d2dGeneration == generation ||
				firstUpdates != beforeLoss + 3 || table.Committed(cursor.kind).tiles.front().bounds.left != tile.bounds.left)
				return fail("device replacement and reconstruction");
			if (!tree.deviceGeneration || tree.deviceGeneration == oldDevice) return fail("DComp surface IDs use a fresh device generation");
			auto desired = std::move(table.layers);
			table.layers = {};
			if (submit() != SubmitResult::Accepted || tree.canvas || tree.LayerBytes() ||
				!presenter.CommittedLayerTiles(LayerKind::Cursor).tiles.empty() || submit() != SubmitResult::Unchanged)
				return fail("remove last upper tile and restore canvas-only tree");
			table.layers = std::move(desired);
			if (submit() != SubmitResult::Accepted) return fail("recreate upper layers on the same target");
			{
				// 预备批次双缓冲：受理后换下的 surface 留作备用，容量不变的批次不再新建（inspect 逐像素核对复用后的内容）。
				presenter.UpdateLayerDiagnostics(true, 0);
				auto& diagnostics = table.diagnostics;
				auto& editor = table.Ensure(LayerKind::ShapeEditor);
				auto& editorTile = editor.tiles.front();
				const auto screen = [&]() -> auto& { return tree.upper[size_t(LayerKind::ShapeEditor)].tiles.front(); };
				const auto prepared = [&]
				{
					editorTile.redraw = true;
					presenter.PrepareLayerWork(QpcMilliseconds() + 1000.0, 0.0, false);
					return presenter.HasPreparedLayerWork(LayerKind::ShapeEditor) && submit() == SubmitResult::Accepted;
				};
				const auto created = diagnostics.surfacesCreated, reused = diagnostics.surfacesReused;
				bool ok = true;
				for (int k = 0; k < 6 && ok; ++k) ok = prepared();
				if (!ok || diagnostics.surfacesCreated != created + 1 || diagnostics.surfacesReused != reused + 5 || !screen().spare)
					return fail("prepared batches reuse the spare surface after warm-up");
				{
					// 局部块的预绘候选被取消：UI 侧可能已按光栅确认损伤，屏上仍是旧内容。下一批没有新损伤、
					// 只换命中版本，也必须重画并覆盖被取消的那段损伤（carry 只在光栅时读取）。
					editorTile.partial = true;
					editorTile.damage = {0, 0, 4, 4};
					editorTile.redraw = true;
					presenter.PrepareLayerWork(QpcMilliseconds() + 1000.0, 0.0, false);
					const bool cancelledReady = presenter.HasPreparedLayerWork(LayerKind::ShapeEditor);
					presenter.CancelPreparedLayerWork(LayerKind::ShapeEditor);
					editorTile.redraw = false;
					editorTile.damage = {};
					++editorTile.mainBarHitVersion;
					// 预绘路径：取消后的块必须进入脏块（预算可以顺延它，但不能准入一个不光栅它的批次）。
					auto paintsBefore = paints;
					presenter.PrepareLayerWork(QpcMilliseconds() + 1000.0, 0.0, false);
					if (presenter.HasPreparedLayerWork(LayerKind::ShapeEditor) && paints == paintsBefore)
						return fail("prepared batch after a cancelled partial raster still rasterizes the tile");
					presenter.CancelPreparedLayerWork(LayerKind::ShapeEditor);
					paintsBefore = paints;
					// 直接提交（不预绘）：屏上 surface 就地更新，同样须因未受理损伤而重画。
					const auto cancelSubmit = submit();
					const bool repainted = paints > paintsBefore;
					editorTile.partial = false;
					if (!cancelledReady || !repainted || cancelSubmit != SubmitResult::Accepted)
					{
						std::fprintf(stderr, "[Draw3Layers] cancel ready=%d repainted=%d paints=%u/%u submit=%d\n", int(cancelledReady),
							int(repainted), paints, paintsBefore, int(cancelSubmit));
						return fail("cancelled partial raster is repainted by a damage-free batch");
					}
				}
				editorTile.redraw = true;
				presenter.PrepareLayerWork(QpcMilliseconds() + 1000.0, 0.0, false);
				presenter.CancelPreparedLayerWork(LayerKind::ShapeEditor);
				if (!screen().spare || !prepared() || diagnostics.surfacesCreated != created + 1)
					return fail("cancelled candidate returns to the spare slot");
				editorTile.redraw = true;
				presenter.PrepareLayerWork(QpcMilliseconds() + 1000.0, 0.0, false);
				const auto* onScreen = screen().surface.Get();
				probe.failCommits = 1;
				// 拒收当刻：被换下的屏上 surface 仍在屏上，不能出现在备用槽里。
				if (submit() != SubmitResult::Retry || screen().spare.Get() == onScreen ||
					submit() != SubmitResult::Accepted || !prepared() || !prepared())
					return fail("rejected prepared batch rebuilds and resumes reuse");
				// 容量变化：不同容量的备用立即释放，蓝框变小后不再驻留旧纹理。
				editorTile.bounds.right += 20;
				if (!prepared() || screen().spare || !prepared() || !screen().spare ||
					screen().spareCapacity.cx != editorTile.capacity.cx)
					return fail("capacity change releases the old spare");
				// 关闭调试框：动态容量在末帧收回贴合尺寸并随末帧一起提交；之后不再提交。
				editorTile.capacityPolicy = Layers::CapacityPolicy::Dynamic;
				editorTile.bounds.right += 9;
				editorTile.redraw = true;
				const LONG width = editorTile.bounds.right - editorTile.bounds.left;
				if (submit() != SubmitResult::Accepted || editorTile.capacity.cx <= width || !editor.sleep.finalFramePending)
					return fail("dynamic tile grows with headroom");
				presenter.UpdateLayerSleepFrames(false);
				auto commits = presenter.LayerCommitCount();
				if (submit() != SubmitResult::Accepted || editorTile.capacity.cx != width || !editor.sleep.sleeping ||
					presenter.LayerCommitCount() != commits + 1)
					return fail("final frame shrinks dynamic capacity in the same commit");
				presenter.UpdateLayerSleepFrames(false);
				if (submit() != SubmitResult::Unchanged) return fail("sleeping layer stays unchanged");
				// 固定容量：末帧没有像素变化，不提交，锁存直接推进为休眠。
				editorTile.capacityPolicy = Layers::CapacityPolicy::Fit;
				editorTile.redraw = true;
				presenter.UpdateLayerSleepFrames(false); // 与主循环一致：提交前按本轮活动更新末帧标记。
				if (submit() != SubmitResult::Accepted || editor.sleep.sleeping || !editor.sleep.finalFramePending)
					return fail("redraw wakes the layer");
				presenter.UpdateLayerSleepFrames(false);
				commits = presenter.LayerCommitCount();
				// 主循环只在有变化时才提交：休眠须在判定变化之前就已推进，不能依赖之后的 Submit。
				if (!editor.sleep.sleeping || editor.sleep.finalFramePending || presenter.HasPendingLayerFinalFrame() ||
					table.HasChanges(false) || submit() != SubmitResult::Unchanged || presenter.LayerCommitCount() != commits)
					return fail("final frame without debug frames advances sleep without a commit");
			}
			{
				// 控件层独立准入信号：只有推进需求、块无 redraw 时也开批次；宿主给空损伤时不光栅，
				// 主栏块以 S_FALSE 立即收尾一次，批次仍因命中版本提交受理，信号已消耗，层随末帧休眠。
				auto& controls = table.Ensure(LayerKind::Controls);
				auto& barTile = controls.tiles.front();
				barTile.visible = barTile.redraw = barTile.partial = true;
				barTile.damage = {};
				// 基线用公共绘制器提交（inspect 按层色核对像素），之后才挂控件桩。
				if (submit() != SubmitResult::Accepted) return fail("controls advance baseline");
				unsigned begins = 0, controlPaints = 0, skipped = 0, otherEnds = 0;
				presenter.SetControlsPainter([&](LayerKind, size_t, ID2D1DeviceContext*, std::uint64_t) {
					++controlPaints;
					return E_FAIL;
				}, [&](PresentationLayer& candidate) {
					// 与生产宿主同一合同：开批次首行消耗推进需求。
					candidate.advanceRequested = false;
					++begins;
					auto& bar = candidate.tiles.front();
					bar.partial = true;
					bar.damage = {};
					bar.redraw = false;
					++bar.mainBarHitVersion;
					bar.debug.finalFrame = true;
					return true;
				}, [&](size_t index, HRESULT hr) { ++(index == 0 && hr == S_FALSE ? skipped : otherEnds); }, [] {});
				controls.advanceRequested = true;
				presenter.PrepareLayerWork(QpcMilliseconds() + 1000.0, 0.0, false);
				const auto hitVersion = barTile.mainBarHitVersion;
				if (begins != 1 || controlPaints || skipped != 1 || otherEnds || controls.advanceRequested ||
					!presenter.HasPreparedLayerWork(LayerKind::Controls) || submit() != SubmitResult::Accepted ||
					table.Committed(LayerKind::Controls).tiles.front().mainBarHitVersion != hitVersion || !controls.sleep.sleeping)
				{
					std::fprintf(stderr, "[Draw3Layers] advance begins=%u paints=%u skipped=%u other=%u requested=%d sleeping=%d\n",
						begins, controlPaints, skipped, otherEnds, int(controls.advanceRequested), int(controls.sleep.sleeping));
					return fail("controls advance request without raster completes an empty batch");
				}
				// 模拟退出恰好落在预绘完成、提交之前。解绑后原候选和调试末帧都不能触发旧绘制。
				controls.advanceRequested = true;
				controls.clock.active = controls.sleep.finalFramePending = true;
				presenter.PrepareLayerWork(QpcMilliseconds() + 1000.0, 0.0, false);
				if (!presenter.HasPreparedLayerWork(LayerKind::Controls) || begins != 2 || skipped != 2 ||
					barTile.mainBarHitVersion == hitVersion) return fail("controls retirement has an uncommitted candidate");
				presenter.SetControlsPainter({});
				presenter.UpdateLayerSleepFrames(true);
				if (presenter.HasPreparedLayerWork(LayerKind::Controls) || controls.advanceRequested ||
					controls.clock.active || controls.sleep.finalFramePending || controls.tiles.empty() ||
					controls.tiles.front().mainBarHitVersion != hitVersion || begins != 2 || skipped != 2 ||
					controlPaints || otherEnds || table.LayerChanged(static_cast<size_t>(LayerKind::Controls), false))
					return fail("detached controls retain only committed pixels without repainting");
			}

			// 阻塞真实退休 worker，验证超时后该目标仍持有旧表面，不能再向旧树提交。
			std::promise<void> release;
			probe.holdRetirement = release.get_future().share();
			const auto pending = tree.LayerBytes();
			const bool isolated = !presenter.ReleaseSession(true) && pending > 0 &&
				presenter.SurfacePayloadBytes() == pending && submit() == SubmitResult::Recover && table.HasTiles();
			release.set_value();
			auto& retirement = GetDCompRetirementSlot();
			{
				std::unique_lock lock(retirement.mutex);
				if (!retirement.wake.wait_for(lock, std::chrono::seconds(5), [&] { return !retirement.active; }))
					return fail("release retirement worker");
			}
			if (!isolated || !presenter.ReleaseSession(true) || presenter.SurfacePayloadBytes() ||
				presenter.LayerCommitCount() || tree.LayerBytes() || table.HasTiles())
				return fail("retired target resources");
			if (RunHiddenCursorLayerFrameTest(target) != 0) return fail("DComp production cursor frames");
			target.workspace = Bridge::Workspace::Whiteboard;
			if (!presenter.Initialize(target, graphics, renderer, 96, 96, callbacks, options)) return fail("whiteboard DComp target");
			prepareBoardOverlap();
			probe.inspect = {};
			probe.links.clear();
			tree.probe = &probe;
			// 容器按显示顺序挂接，块仍按原槽位提交。逐层检查相邻关系及块的父容器。
			const std::array boardOrder{LayerKind::ShapeEditor, LayerKind::Cursor, LayerKind::Controls};
			if (submit() != SubmitResult::Accepted || probe.links.size() != 7) return fail("whiteboard visual count");
			for (size_t i = 0; i < boardOrder.size(); ++i)
			{
				const auto slot = static_cast<size_t>(boardOrder[i]);
				const auto& group = probe.links[1 + i];
				const auto& block = probe.links[4 + slot];
				if (group.child != tree.upper[slot].container.Get() || group.parent != tree.rootVisual.Get() ||
					!group.above || group.relative != probe.links[i].child || block.parent != group.child ||
					block.child != tree.upper[slot].tiles.front().visual.Get()) return fail("whiteboard visual order and ownership");
			}
			if (!presenter.ReleaseSession(true)) return fail("whiteboard DComp leave");
			std::fputs("[Draw3Layers] PASS DComp\n", stderr);
		}
		return 0;
	}

	bool RunDCompScrollComparison(ID3D11Device* device, ID3D11DeviceContext* context,
		UINT width, UINT height, std::span<const ScrollComparisonFrame> frames)
	{
		using Microsoft::WRL::ComPtr;
		if (!device || !context || width == 0 || height == 0 || frames.empty() ||
			!frames.front().full || frames.size() >= 0xff00) return false;
		const auto check = [](HRESULT hr, const char* stage)
		{
			if (hr == S_OK) return true;
			std::fprintf(stderr, "[PanScroll] hidden DComp %s hr=0x%08lx\n", stage, static_cast<unsigned long>(hr));
			return false;
		};
		ComPtr<IDXGIDevice> dxgi;
		ComPtr<IDXGIAdapter> adapter;
		ComPtr<IDXGIFactory2> factory;
		if (!check(device->QueryInterface(IID_PPV_ARGS(dxgi.GetAddressOf())), "IDXGIDevice") ||
			!check(dxgi->GetAdapter(adapter.GetAddressOf()), "GetAdapter") ||
			!check(adapter->GetParent(IID_PPV_ARGS(factory.GetAddressOf())), "IDXGIFactory2")) return false;

		DXGI_SWAP_CHAIN_DESC1 description{};
		description.Width = width + 1; // 末列记录帧号，不参与画布滚动，以免人为引入标记残影。
		description.Height = height;
		description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
		description.SampleDesc.Count = 1;
		description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
		description.BufferCount = 2;
		description.Scaling = DXGI_SCALING_STRETCH;
		description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
		description.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
		struct HiddenWindow
		{
			HWND handle = nullptr;
			~HiddenWindow() { if (handle) DestroyWindow(handle); }
		};
		struct ComparisonChain
		{
			HiddenWindow window;
			ComPtr<IDXGISwapChain1> chain;
			ComPtr<ID3D11Texture2D> back;
			DirectCompositionPresenter visual;
			std::vector<ComPtr<ID3D11Texture2D>> captures;
			HANDLE waitable = nullptr;
			~ComparisonChain() { if (waitable) CloseHandle(waitable); }
		};
		std::array<ComparisonChain, 2> chains;
		for (auto& item : chains)
		{
			item.window.handle = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP,
				L"STATIC", L"", WS_POPUP, 0, 0, static_cast<int>(description.Width), static_cast<int>(height),
				nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
			if (!item.window.handle)
			{
				const DWORD error = GetLastError();
				return check(error ? HRESULT_FROM_WIN32(error) : E_FAIL, "CreateWindowExW");
			}
			// 候选链优先尝试帧延迟句柄；旧运行时不支持时仍验证普通 FLIP 链的像素。
			if (&item == &chains.front())
			{
				auto waitableDescription = description;
				waitableDescription.Flags |= DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
				HRESULT hr = factory->CreateSwapChainForComposition(device, &waitableDescription, nullptr, item.chain.GetAddressOf());
				ComPtr<IDXGISwapChain2> latency;
				if (SUCCEEDED(hr)) hr = item.chain.As(&latency);
				if (SUCCEEDED(hr)) hr = latency->SetMaximumFrameLatency(1);
				if (SUCCEEDED(hr))
				{
					item.waitable = latency->GetFrameLatencyWaitableObject();
					if (!item.waitable) hr = E_FAIL;
				}
				if (FAILED(hr))
				{
					std::fprintf(stderr, "[PanScroll] waitable probe unavailable hr=0x%08lx; using ordinary chain\n",
						static_cast<unsigned long>(hr));
					item.chain.Reset();
				}
			}
			if (!item.chain && !check(factory->CreateSwapChainForComposition(device, &description, nullptr, item.chain.GetAddressOf()),
				"CreateSwapChainForComposition")) return false;
			if (!check(item.chain->GetBuffer(0, IID_PPV_ARGS(item.back.GetAddressOf())), "GetBuffer")) return false;
			const char* stage = nullptr;
			const HRESULT attached = item.visual.Initialize(item.window.handle, dxgi.Get(), item.chain.Get(), stage);
			if (!check(attached, stage)) return false;
		}

		if (!CheckDCompScrollReceiptRules(chains.front().chain.Get())) return false;
		D3D11_TEXTURE2D_DESC staging{};
		chains.front().back->GetDesc(&staging);
		staging.Usage = D3D11_USAGE_STAGING;
		staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		staging.BindFlags = 0;
		staging.MiscFlags = 0;
		const RECT canvas{ 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) };
		const RECT tagArea{ canvas.right, 0, canvas.right + 1, canvas.bottom };
		const auto upload = [&](ID3D11Texture2D* target, RECT r, const std::uint32_t* source, UINT pitch)
		{
			const D3D11_BOX box{ static_cast<UINT>(r.left), static_cast<UINT>(r.top), 0,
				static_cast<UINT>(r.right), static_cast<UINT>(r.bottom), 1 };
			context->UpdateSubresource(target, 0, &box, source, pitch, 0);
		};
		constexpr std::uint32_t tagPrefix = 0xffbd0000u;
		std::vector<std::uint32_t> tags(height, tagPrefix | 0xffffu);
		const std::vector<std::uint32_t> blank(static_cast<size_t>(width) * height);
		const UINT rowPitch = width * sizeof(std::uint32_t);
		DXGI_PRESENT_PARAMETERS whole{};
		context->OMSetRenderTargets(0, nullptr, nullptr);
		// 先填充轮换槽，读回时不使用首轮的未定义内容。
		for (UINT seed = 0; seed <= description.BufferCount; ++seed)
		{
			for (auto& item : chains)
			{
				upload(item.back.Get(), canvas, blank.data(), rowPitch);
				upload(item.back.Get(), tagArea, tags.data(), sizeof(tags[0]));
				if (!check(item.chain->Present1(0, 0, &whole), "seed Present1")) return false;
			}
		}

		bool fullRequired = true;
		bool waitableTimedOut = false;
		bool previousRejected = false;
		// 尾部探针只推进链，使最后一张真实提交的表面也轮回到可读的逻辑 buffer 0。
		for (size_t index = 0; index < frames.size() + description.BufferCount + 1; ++index)
		{
			const auto* frame = index < frames.size() ? &frames[index] : nullptr;
			if (frame && (frame->pixels.size() != blank.size() || (fullRequired && !frame->full))) return false;
			fullRequired = false;
			std::fill(tags.begin(), tags.end(), tagPrefix | static_cast<std::uint32_t>(index));
			for (auto& item : chains)
			{
				if (item.waitable)
				{
					const DWORD waited = WaitForSingleObject(item.waitable, 0);
					if (waited == WAIT_TIMEOUT) waitableTimedOut = true;
					else if (waited != WAIT_OBJECT_0)
					{
						const DWORD error = GetLastError();
						return check(error ? HRESULT_FROM_WIN32(error) : E_FAIL, "waitable poll");
					}
				}
				// 失败的提交没有轮换，当前可写表面此时还保留着失败帧的部分绘制。
				if (!previousRejected)
				{
					ComPtr<ID3D11Texture2D> capture;
					if (!check(device->CreateTexture2D(&staging, nullptr, capture.GetAddressOf()), "create readback")) return false;
					// D3D11 的 buffer 0 会轮换。在覆写前排队拷贝，全组 (0, 0) 提交完成后才 Map。
					context->CopyResource(capture.Get(), item.back.Get());
					item.captures.push_back(std::move(capture));
				}
				const bool reference = &item == &chains.back();
				DXGI_PRESENT_PARAMETERS parameters{};
				std::vector<RECT> dirty;
				DCompScrollRect scroll{};
				const auto& pixels = frame ? frame->pixels : blank;
				if (!frame || frame->full || reference)
					upload(item.back.Get(), canvas, pixels.data(), rowPitch);
				else
				{
					dirty = frame->dirty;
					for (const auto& r : dirty)
					{
						if (r.left < 0 || r.top < 0 || r.right > canvas.right || r.bottom > canvas.bottom ||
							r.left >= r.right || r.top >= r.bottom) return false;
						upload(item.back.Get(), r, pixels.data() + static_cast<size_t>(r.top) * width + r.left, rowPitch);
					}
					dirty.push_back(tagArea);
					scroll.destination = frame->scrollRect;
					scroll.offset = frame->offset;
					parameters = MakeSwapChainPresentParameters(dirty, false,
						IsRectEmpty(&scroll.destination) ? nullptr : &scroll);
				}
				upload(item.back.Get(), tagArea, tags.data(), sizeof(tags[0]));
				// 在已写入脏区后传递非法同步间隔，验证失败表面也由下一次全帧完整覆盖。
				const HRESULT result = item.chain->Present1(frame && frame->fail ? 5u : 0u, 0, &parameters);
				if (frame && frame->fail)
				{
					if ((result != E_INVALIDARG && result != DXGI_ERROR_INVALID_CALL) ||
						!check(device->GetDeviceRemovedReason(), "device after rejected Present1")) return false;
				}
				else if (!check(result, reference ? "reference Present1" : "candidate Present1")) return false;
			}
			previousRejected = frame && frame->fail;
			fullRequired = previousRejected;
		}

		if (chains.front().waitable)
			std::fprintf(stdout, "[PanScroll] real waitable zero-timeout observed=%u\n", waitableTimedOut ? 1u : 0u);
		for (auto& item : chains)
		{
			std::vector<bool> seen(frames.size());
			for (const auto& capture : item.captures)
			{
				D3D11_MAPPED_SUBRESOURCE mapped{};
				if (!check(context->Map(capture.Get(), 0, D3D11_MAP_READ, 0, &mapped), "map returned buffer")) return false;
				const auto* row = static_cast<const BYTE*>(mapped.pData);
				std::uint32_t tag{};
				std::memcpy(&tag, row + rowPitch, sizeof(tag));
				const size_t index = tag & 0xffffu;
				bool same = (tag & 0xffff0000u) == tagPrefix;
				if (same && index < frames.size())
				{
					same = !frames[index].fail;
					for (UINT y = 0; same && y < height; ++y)
					{
						same = std::memcmp(row, frames[index].pixels.data() + static_cast<size_t>(y) * width, rowPitch) == 0;
						row += mapped.RowPitch;
					}
					seen[index] = same;
				}
				context->Unmap(capture.Get(), 0);
				if (!same)
				{
					std::fprintf(stderr, "[PanScroll] %s returned buffer mismatch tag=0x%08x\n",
						&item == &chains.back() ? "reference" : "candidate", static_cast<unsigned>(tag));
					return false;
				}
			}
			for (size_t index = 0; index < frames.size(); ++index)
				if (!frames[index].fail && !seen[index])
				{
					std::fprintf(stderr, "[PanScroll] hidden DComp did not return frame %zu for readback\n", index);
					return false;
				}
		}
		return true;
	}

	int RunUlwPipelineSelfTest() noexcept
	{
		// 双槽异步读回的 DIB 逐字节对照：同一张最终纹理，异步 presenter 与同步 presenter 各自读回，
		// 全部完成后两张 DIB 必须相同。窗口是从不显示的分层弹出窗，测试结束即销毁，不需要人工操作。
		HWND window = nullptr;
		const wchar_t* className = L"InkeysUlwPipelineSelfTest";
		const HINSTANCE instance = GetModuleHandleW(nullptr);
		int failures = 0;
		const auto check = [&](bool condition, const char* name, std::source_location where = std::source_location::current())
		{
			(void)Inkeys::Testing::Record(condition, name, where);
			if (!condition) { ++failures; std::fprintf(stderr, "[UlwPipeline] FAIL %s\n", name); }
			return condition;
		};
		try
		{
			Microsoft::WRL::ComPtr<ID3D11Device> device;
			Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
			constexpr D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
			D3D_FEATURE_LEVEL level = {};
			if (!check(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
				levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, device.GetAddressOf(), &level, context.GetAddressOf())), "WARP device"))
				return 1;
			WNDCLASSEXW windowClass = { sizeof(windowClass) };
			windowClass.lpfnWndProc = DefWindowProcW;
			windowClass.hInstance = instance;
			windowClass.lpszClassName = className;
			RegisterClassExW(&windowClass);
			constexpr int width = 64;
			constexpr int height = 48;
			window = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, className, L"", WS_POPUP,
				-32000, -32000, width, height, nullptr, nullptr, instance, nullptr);
			if (!check(window != nullptr, "hidden layered window")) return 1;

			D3D11_TEXTURE2D_DESC finalDescription = {};
			finalDescription.Width = width;
			finalDescription.Height = height;
			finalDescription.MipLevels = 1;
			finalDescription.ArraySize = 1;
			finalDescription.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
			finalDescription.SampleDesc.Count = 1;
			finalDescription.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
			Microsoft::WRL::ComPtr<ID3D11Texture2D> finalTexture;
			if (!check(SUCCEEDED(device->CreateTexture2D(&finalDescription, nullptr, finalTexture.GetAddressOf())), "final texture"))
				return 1;

			std::uint32_t seed = 0x2468ACE1u;
			const auto nextRandom = [&seed]() noexcept { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
			// 往最终纹理的 rect 写入随机预乘像素，模拟一帧合成。
			const auto drawFrame = [&](RECT rect)
			{
				const size_t rowPitch = static_cast<size_t>(rect.right - rect.left) * 4;
				std::vector<BYTE> pixels(rowPitch * static_cast<size_t>(rect.bottom - rect.top));
				for (size_t offset = 0; offset < pixels.size(); offset += 4)
				{
					const BYTE alpha = static_cast<BYTE>(nextRandom());
					pixels[offset + 3] = alpha;
					for (size_t channel = 0; channel < 3; ++channel)
						pixels[offset + channel] = static_cast<BYTE>(nextRandom() % (static_cast<std::uint32_t>(alpha) + 1));
				}
				const D3D11_BOX box = { static_cast<UINT>(rect.left), static_cast<UINT>(rect.top), 0,
					static_cast<UINT>(rect.right), static_cast<UINT>(rect.bottom), 1 };
				context->UpdateSubresource(finalTexture.Get(), 0, &box, pixels.data(), static_cast<UINT>(rowPitch), 0);
			};
			const auto randomRect = [&]()
			{
				const LONG left = static_cast<LONG>(nextRandom() % (width - 1));
				const LONG top = static_cast<LONG>(nextRandom() % (height - 1));
				const LONG right = left + 1 + static_cast<LONG>(nextRandom() % (width - left));
				const LONG bottom = top + 1 + static_cast<LONG>(nextRandom() % (height - top));
				return RECT{ left, top, (std::min)(right, static_cast<LONG>(width)), (std::min)(bottom, static_cast<LONG>(height)) };
			};

			CompositionClock invalidClock;
			const auto runScenario = [&](const char* name, double frameIntervalMs, bool forcePipelined, int frames,
				bool resizeMidway, bool expectSkips)
			{
				UlwDirtyRectPresenter asyncPresenter;
				UlwDirtyRectPresenter syncPresenter;
				asyncPresenter.diagnosticRole = syncPresenter.diagnosticRole = "SelfTest";
				asyncPresenter.applyPrimaryHitUnderlay = syncPresenter.applyPrimaryHitUnderlay = true;
				if (!check(asyncPresenter.Initialize(window, device.Get(), context.Get(), width, height) &&
					syncPresenter.Initialize(window, device.Get(), context.Get(), width, height), name)) return;
				if (forcePipelined)
					for (int sample = 0; sample < 3; ++sample)
						asyncPresenter.pacing.OnFrameMeasured(frameIntervalMs * 3.0, frameIntervalMs, frameIntervalMs, 0.0);
				check(!forcePipelined || asyncPresenter.pacing.Mode() == UlwReadbackMode::Pipelined, "scenario entered pipelined");
				drawFrame(RECT{ 0, 0, width, height });
				double nowMs = 1000.0;
				std::uint32_t skippedBefore = 0;
				bool ok = true;
				for (int frame = 0; frame < frames && ok; ++frame)
				{
					// 第一帧整帧；之后随机脏区（相邻帧常重叠，验证双槽按顺序写 DIB）。
					const bool full = frame == 0;
					const RECT dirty = full ? RECT{ 0, 0, width, height } : randomRect();
					UlwFrameTiming timing;
					timing.nowMs = nowMs;
					timing.frameStartMs = nowMs - 0.5;
					timing.frameIntervalMs = frameIntervalMs;
					timing.refreshMs = 1000.0 / 60.0;
					timing.clock = &invalidClock;
					double waitedMs = 0.0;
					// C1 在本帧绘制之前：探测上一帧、到点拷出累计脏区。
					if (frame % 5 == 4) ok = asyncPresenter.ServiceFrameStart(finalTexture.Get(), timing, waitedMs);
					if (!full) drawFrame(dirty);
					DirtyRegion region;
					region.Add(dirty);
					ok = ok && asyncPresenter.PresentAsync(finalTexture.Get(), region, full, timing, waitedMs);
					ok = ok && syncPresenter.Present(finalTexture.Get(), dirty, full);
					// 帧尾（固定帧截止等待前，晚于 Present 约 0.6 帧）：累计脏区到点拷出。
					if (frame % 3 == 2)
					{
						UlwFrameTiming frameEnd = timing;
						frameEnd.nowMs += frameIntervalMs * 0.6;
						ok = ok && asyncPresenter.ServiceFrameEnd(finalTexture.Get(), frameEnd, waitedMs);
					}
					skippedBefore += asyncPresenter.pipelineSummary.skipped;
					asyncPresenter.pipelineSummary.skipped = 0;
					if (resizeMidway && frame == frames / 2)
					{
						// Resize 丢弃待完成提交与累计脏区，下一次 Present 必须整帧读回。
						ok = ok && asyncPresenter.Resize(width, height);
						check(!asyncPresenter.pending.active && !asyncPresenter.hasAccumulated && asyncPresenter.needsFullReadback,
							"resize discards pipeline and requests full readback");
					}
					nowMs += frameIntervalMs;
				}
				check(ok, name);
				double waitedMs = 0.0;
				check(asyncPresenter.CompleteBeforeIdle(finalTexture.Get(), nowMs, waitedMs), "complete before idle");
				check(!asyncPresenter.pending.active && !asyncPresenter.hasAccumulated, "idle leaves nothing pending");
				check(!expectSkips || skippedBefore > 0, "throttle skipped frames");
				// 节流场景必须真的经帧尾拷出过累计脏区，否则帧尾路径没有被 DIB 对照覆盖。
				// 流水模式下帧尾拷出会延后，由 C1/C2 完成并计入那两处，这里只对即时模式断言。
				check(!expectSkips || forcePipelined || asyncPresenter.pipelineSummary.frameEnd > 0,
					"throttle scenario exercised frame-end flush");
				// 路径断言：流水场景必须真的走到延后与背压，否则这次 DIB 对照没有覆盖异步顺序。
				check(!forcePipelined || (asyncPresenter.pipelineSummary.deferred > 0 &&
					asyncPresenter.pipelineSummary.backpressure > 0), "pipelined scenario exercised deferred and backpressure");
				const size_t dibBytes = static_cast<size_t>(width) * height * 4;
				const bool same = asyncPresenter.dibBits && syncPresenter.dibBits &&
					std::memcmp(asyncPresenter.dibBits, syncPresenter.dibBits, dibBytes) == 0;
				if (!check(same, "async DIB equals synchronous DIB"))
					std::fprintf(stderr, "[UlwPipeline] scenario=%s DIB mismatch\n", name);
				std::fprintf(stdout, "UlwPipeline scenario=%s frames=%d skipped=%u deferred=%u backpressure=%u probeHit=%u immediate=%u frameEnd=%u beforeIdle=%u pass=%d\n",
					name, frames, skippedBefore, asyncPresenter.pipelineSummary.deferred, asyncPresenter.pipelineSummary.backpressure,
					asyncPresenter.pipelineSummary.probeHit, asyncPresenter.pipelineSummary.immediate,
					asyncPresenter.pipelineSummary.frameEnd, asyncPresenter.pipelineSummary.beforeIdle, same ? 1 : 0);
				asyncPresenter.Reset();
				syncPresenter.Reset();
			};
			runScenario("immediate_60", 1000.0 / 60.0, false, 40, false, false);
			runScenario("pipelined_60", 1000.0 / 60.0, true, 60, false, false);
			runScenario("throttle_240", 1000.0 / 240.0, false, 80, false, true);
			runScenario("pipelined_throttle_240", 1000.0 / 240.0, true, 80, false, true);
			runScenario("pipelined_resize", 1000.0 / 60.0, true, 40, true, false);

			// 小尺寸流水用例保留原样；扩大窗口后才能构造超过 ULW 合并阈值的间隔。
			constexpr int regionWidth = 1024;
			constexpr int regionHeight = 512;
			constexpr UINT regionRowPitch = regionWidth * 4;
			finalDescription.Width = regionWidth;
			finalDescription.Height = regionHeight;
			if (check(SetWindowPos(window, nullptr, 0, 0, regionWidth, regionHeight,
				SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) != FALSE, "multi-region window size") &&
				check(SUCCEEDED(device->CreateTexture2D(&finalDescription, nullptr,
					finalTexture.ReleaseAndGetAddressOf())), "multi-region final texture"))
			{
				constexpr RECT fullRect{ 0, 0, regionWidth, regionHeight };
				constexpr std::array<RECT, 2> farRects{ RECT{ 8, 8, 24, 24 }, RECT{ 1000, 488, 1016, 504 } };
				constexpr std::array<RECT, 1> farBounds{ RECT{ 8, 8, 1016, 504 } };
				constexpr std::array<RECT, 2> overlapRects{ farRects[0], RECT{ 16, 8, 32, 24 } };
				constexpr std::array<RECT, 1> overlapBounds{ RECT{ 8, 8, 32, 24 } };
				constexpr std::array<RECT, 2> adjacentRects{ farRects[0], RECT{ 24, 8, 40, 24 } };
				constexpr std::array<RECT, 1> adjacentBounds{ RECT{ 8, 8, 40, 24 } };
				constexpr std::array<RECT, 2> commitMergeRects{ farRects[0], RECT{ 300, 200, 316, 216 } };
				constexpr std::array<RECT, 1> commitMergeBounds{ RECT{ 8, 8, 316, 216 } };
				constexpr std::array<RECT, 1> fullRects{ fullRect };
				constexpr D3D11_BOX sentinelBox{ 128, 128, 0, 129, 129, 1 };
				constexpr size_t sentinelOffset = sentinelBox.top * regionRowPitch + sentinelBox.left * 4;
				constexpr DWORD initialPixel = 0xFF000000u;
				constexpr DWORD retainedPixel = 0xFF00FF00u;
				constexpr DWORD sentinelPixel = 0xFFFFFFFFu;
				const std::vector<DWORD> initialPixels(static_cast<size_t>(regionWidth) * regionHeight, initialPixel);
				const auto writeSentinel = [&](DWORD pixel)
				{
					context->UpdateSubresource(finalTexture.Get(), 0, &sentinelBox, &pixel, sizeof(pixel), 0);
				};

				for (const bool async : { false, true })
				{
					DirtyRegion actualCommits;
					UlwDirtyRectPresenter presenter;
					UlwDirtyRectPresenter reference;
					presenter.diagnosticRole = reference.diagnosticRole = "SelfTest";
					presenter.applyPrimaryHitUnderlay = reference.applyPrimaryHitUnderlay = true;
					if (check(presenter.Initialize(window, device.Get(), context.Get(), regionWidth, regionHeight) &&
						reference.Initialize(window, device.Get(), context.Get(), regionWidth, regionHeight) &&
						presenter.dibWidth == regionWidth && presenter.dibHeight == regionHeight &&
						reference.dibWidth == regionWidth && reference.dibHeight == regionHeight, "multi-region presenters"))
					{
						// 保证多步用例不受启动环境的整窗提交覆盖项影响。
						presenter.forceFullUlwUpdate = false;
						presenter.testCommitRects = &actualCommits;
						const auto runCase = [&](const char* name, const std::array<RECT, 2>& dirtyRects,
							std::span<const RECT> expectedCommits, std::uint64_t expectedCopiedArea,
							bool multiStep, bool presentFull = false, bool skipFirst = false)
						{
							UlwFrameTiming timing;
							timing.nowMs = 1000.0;
							timing.frameIntervalMs = 4.0;
							timing.refreshMs = 16.0;
							timing.clock = &invalidClock;
							double waitedMs = 0.0;
							presenter.pacing.Reset();
							for (int sample = 0; async && sample < 3; ++sample)
								presenter.pacing.OnFrameMeasured(12.0, timing.frameIntervalMs, 4.0, timing.nowMs);
							const auto submit = [&](const DirtyRegion& region, bool full)
							{
								return async ? presenter.PresentAsync(finalTexture.Get(), region, full, timing, waitedMs)
									: presenter.PresentSync(finalTexture.Get(), region, full);
							};
							presenter.multiStepCommitEnabled.store(multiStep, std::memory_order_relaxed);
							context->UpdateSubresource(finalTexture.Get(), 0, nullptr, initialPixels.data(), regionRowPitch, 0);
							if (!check(submit({}, true), name)) return;
							auto* const dib = static_cast<BYTE*>(presenter.dibBits);
							// 让 DIB 哨兵区别于槽里的旧像素和纹理里的新像素，两种误读都能检出。
							if (!presentFull) std::memcpy(dib + sentinelOffset, &retainedPixel, sizeof(retainedPixel));
							const auto callsBefore = presenter.pipelineSummary.ulwCalls;
							const auto copyAreaBefore = presenter.pipelineSummary.copiedArea;
							const auto committedAreaBefore = presenter.pipelineSummary.committedArea;
							const auto batchesBefore = presenter.completedUpdates;

							// 开、关两组写入相同的像素；标记之外另外写入一个哨兵像素。
							seed = 0x2468ACE1u;
							drawFrame(dirtyRects[0]);
							DirtyRegion region;
							if (skipFirst)
							{
								DirtyRegion first;
								first.Add(dirtyRects[0]);
								timing.nowMs += 1.0;
								if (!check(submit(first, false) && presenter.hasAccumulated && !presenter.pending.active &&
									presenter.pipelineSummary.ulwCalls == callsBefore, "planner skipped first region")) return;
							}
							else region.Add(dirtyRects[0]);
							drawFrame(dirtyRects[1]);
							region.Add(dirtyRects[1]);
							writeSentinel(sentinelPixel);
							timing.nowMs = 1000.0 + 2.0 * timing.refreshMs;
							presenter.composedPlaceholderPct = 25.0;
							if (!check(submit(region, presentFull), name)) return;
							if (async && !presentFull)
							{
								check(presenter.pending.active && presenter.pipelineSummary.ulwCalls == callsBefore,
									"multi-region batch deferred before changing flag");
								presenter.composedPlaceholderPct = 0.0;
								presenter.multiStepCommitEnabled.store(!multiStep, std::memory_order_relaxed);
								if (!check(presenter.CompleteBeforeIdle(finalTexture.Get(), timing.nowMs, waitedMs), name)) return;
							}

							check(presenter.pipelineSummary.ulwCalls - callsBefore == expectedCommits.size() &&
								presenter.lastCommittedRectCount == expectedCommits.size() &&
								presenter.completedUpdates - batchesBefore == 1 && presenter.committedPlaceholderPct == 25.0, name);
							check(actualCommits.Rects().size() == expectedCommits.size() &&
								std::equal(actualCommits.Rects().begin(), actualCommits.Rects().end(), expectedCommits.begin(),
									[](const RECT& actual, const RECT& expected) { return EqualRect(&actual, &expected) != FALSE; }),
								"ULW committed expected rectangles in order");
							std::uint64_t expectedCommittedArea = 0;
							for (const RECT& rect : expectedCommits)
								expectedCommittedArea += static_cast<std::uint64_t>(rect.right - rect.left) * (rect.bottom - rect.top);
							check(presenter.pipelineSummary.copiedArea - copyAreaBefore == expectedCopiedArea &&
								presenter.pipelineSummary.committedArea - committedAreaBefore == expectedCommittedArea,
								"ULW copied and committed expected areas");

							const DWORD expectedSentinel = presentFull ? sentinelPixel : retainedPixel;
							check(std::memcmp(dib + sentinelOffset, &expectedSentinel, sizeof(expectedSentinel)) == 0,
								"ULW DIB retained pixels outside partial copy");
							// 局部呈现后复原未声明的哨兵，再与同一纹理的整帧读回逐字节比较。
							if (!presentFull) writeSentinel(retainedPixel);
							if (check(reference.Present(finalTexture.Get(), fullRect, true), "multi-region full reference"))
								check(std::memcmp(dib, reference.dibBits, initialPixels.size() * sizeof(DWORD)) == 0,
									"ULW multi-region DIB equals full reference");
						};

						runCase("far rects with multi-step enabled", farRects, farRects, 512, true);
						runCase("far rects with multi-step disabled", farRects, farBounds, 512, false);
						runCase("overlapping rects", overlapRects, overlapBounds, 24 * 16, true);
						runCase("adjacent rects", adjacentRects, adjacentBounds, 32 * 16, true);
						runCase("readback split and commit merged", commitMergeRects, commitMergeBounds, 512, true);
						runCase("multi-region full present", farRects, fullRects, regionWidth * regionHeight, true, true);
						if (async)
						{
							const std::array<RECT, 2> accumulatedCommits{ farRects[1], farRects[0] };
							runCase("multi-region planner accumulation", farRects, accumulatedCommits, 512, true, false, true);
						}
					}
					presenter.Reset();
					reference.Reset();
				}
			}
		}
		catch (const std::exception& error)
		{
			std::fprintf(stderr, "[UlwPipeline] exception: %s\n", error.what());
			failures += 1;
		}
		catch (...)
		{
			std::fputs("[UlwPipeline] unknown exception\n", stderr);
			failures += 1;
		}
		if (window) DestroyWindow(window);
		UnregisterClassW(className, instance);
		std::fprintf(stdout, "UlwPipeline failures=%d\n", failures);
		std::fflush(stdout);
		return failures == 0 ? 0 : 1;
	}
}

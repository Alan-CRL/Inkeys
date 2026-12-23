module;

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <algorithm>
#include "../../../../Tests/support/Record.h"
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <ink_stroke_modeler/stroke_modeler.h>
#include <ink_stroke_modeler/terminal_tail_reconstructor.h>
#include <limits>
#include <optional>
#include <span>
#include <utility>
#include <vector>
#include <windows.h>
#include "../../Log/Log.h"

#include "Draw3.HighlighterNib.h"
#include "Draw3.SpeedEraser.h"
#include "../../../../inkStrokeModelerTest/draw3/shape_core.h"

module Inkeys.Drawing.Draw3.ink_prediction;

import Inkeys.Drawing.Draw3.environments;

namespace Inkeys::Drawing::Draw3
{
	// 本实现单元集中维护笔宽估算、荧光笔几何和 ActiveStroke 热路径。
	namespace
	{
		// 开发诊断需显式开启；产品默认使用正常颜色且不落盘尾部轨迹，不影响求解。
		constexpr bool kDebugCompletedTailVisibility = false;
		// 轨迹记录与反色独立；仅显式环境变量启用，进程首次查询后锁存，默认无同步 I/O。
		bool IsTailTraceEnabled() noexcept
		{
			static const bool enabled = [] {
				wchar_t value[2]{};
				return GetEnvironmentVariableW(L"INKEYS_DRAW3_TAIL_TRACE",value,2) == 1 && value[0] == L'1';
			}();
			return enabled;
		}
		// 无窗口计时作用域可以临时禁止已启用的诊断，不能改变几何或正常颜色。
		thread_local bool gTailDiagnosticIoEnabled = true;
		struct TailFinalizeTrace
		{
			const char* decision = "not_pen";
			int status = -1, reason = -1;
			size_t windowStart = 0, changedStart = std::numeric_limits<size_t>::max();
			double visibility = 0, sampling = 0;
			ink::stroke_model::TerminalTailDiagnostics diagnostics;
		};
		// 临时诊断只在完成时落盘；每进程最多 128 笔、2 MiB，不记录窗口外原始轨迹。
		void WriteTailDebugRecord(const ActiveStroke& stroke, const TailFinalizeTrace& trace,
			std::span<const InkPoint> completed, std::span<const StoredInkPoint> stored,
			StoredInkStyle style, double taper, float offsetX, float offsetY, bool valid) noexcept
		{
			if (!IsTailTraceEnabled() || !gTailDiagnosticIoEnabled) return;
			static SRWLOCK lock = SRWLOCK_INIT;
			AcquireSRWLockExclusive(&lock);
			struct Unlock { ~Unlock() { ReleaseSRWLockExclusive(&lock); } } unlock;
			static unsigned records = 0;
			if (records >= 128) return;
			++records;
			static wchar_t path[MAX_PATH]{};
			wchar_t exe[MAX_PATH]{};
			HANDLE file = INVALID_HANDLE_VALUE;
			if (!path[0])
			{
				wchar_t temp[MAX_PATH]{}, candidate[MAX_PATH]{};
				const DWORD length = GetTempPathW(MAX_PATH, temp);
				if (!length || length >= MAX_PATH) return;
				if (swprintf_s(candidate, L"%sInkeys-Draw3-tail-%lu.log", temp, GetCurrentProcessId()) < 0) return;
				file = CreateFileW(candidate, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
				if (file == INVALID_HANDLE_VALUE &&
					(GetLastError() == ERROR_FILE_EXISTS || GetLastError() == ERROR_ALREADY_EXISTS))
				{
					// PID 会复用；旧现场证据原样保留，新进程用有界 create-new 后缀避免混入旧头。
					FILETIME created{}; GetSystemTimeAsFileTime(&created);
					for (unsigned attempt = 0; attempt < 8; ++attempt)
					{
						if (swprintf_s(candidate, L"%sInkeys-Draw3-tail-%lu-%08lx%08lx-%u.log", temp,
							GetCurrentProcessId(), created.dwHighDateTime, created.dwLowDateTime, attempt) < 0) return;
						file = CreateFileW(candidate, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
						if (file != INVALID_HANDLE_VALUE ||
							(GetLastError() != ERROR_FILE_EXISTS && GetLastError() != ERROR_ALREADY_EXISTS)) break;
					}
				}
				if (file == INVALID_HANDLE_VALUE) return;
				wcscpy_s(path, candidate);
			}
			else file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (file == INVALID_HANDLE_VALUE) return;
			LARGE_INTEGER size{};
			if (!GetFileSizeEx(file, &size) || size.QuadPart > 2 * 1024 * 1024 - 262144) { CloseHandle(file); return; }
			LARGE_INTEGER offset{};
			if (!SetFilePointerEx(file, offset, nullptr, FILE_END)) { CloseHandle(file); return; }
			bool writeOk = true;
			auto write = [&](const char* text) {
				if (!writeOk) return;
				const DWORD bytes = static_cast<DWORD>(strlen(text));
				DWORD written = 0;
				// 失败、短写或总字节预算耗尽后停止，不把残缺记录标成完整的 end。
				if (bytes > 2 * 1024 * 1024 - size.QuadPart) { writeOk = false; return; }
				writeOk = WriteFile(file, text, bytes, &written, nullptr) && written == bytes;
				size.QuadPart += written;
			};
			char line[1536];
#if defined(_M_ARM64)
			constexpr const char* architecture = "ARM64";
#elif defined(_M_X64)
			constexpr const char* architecture = "x64";
#else
			constexpr const char* architecture = "Win32";
#endif
#if defined(NDEBUG)
			constexpr int ndebug = 1;
#else
			constexpr int ndebug = 0;
#endif
			if (size.QuadPart == 0) {
				GetModuleFileNameW(nullptr, exe, MAX_PATH);
				char executable[3 * MAX_PATH]{};
				WideCharToMultiByte(CP_UTF8, 0, exe, -1, executable, sizeof(executable), nullptr, nullptr);
				std::snprintf(line, sizeof(line), "tail-diag-v3 build=%s %s pid=%lu arch=%s ndebug=%d inverse=%d trace_env=1 exe=%s\n",
					__DATE__, __TIME__, GetCurrentProcessId(), architecture,ndebug,kDebugCompletedTailVisibility,executable);
				write(line);
			}
			SYSTEMTIME utc{}; GetSystemTime(&utc);
			std::snprintf(line,sizeof(line),"record=%u utc=%04u-%02u-%02uT%02u:%02u:%02u.%03uZ pid=%lu thread=%lu valid=%d ink=%u color=%u alpha=%.9g texture=%u taper=%.17g offset=%.9g,%.9g inverse=%d\n",
				records,unsigned(utc.wYear),unsigned(utc.wMonth),unsigned(utc.wDay),unsigned(utc.wHour),unsigned(utc.wMinute),unsigned(utc.wSecond),unsigned(utc.wMilliseconds),GetCurrentProcessId(),GetCurrentThreadId(),valid,
				unsigned(style.inkType),style.fallbackRgb,style.opacity,unsigned(style.texture),taper,offsetX,offsetY,kDebugCompletedTailVisibility);
			write(line);
			const char* reasons[] = {"applied","unchanged","no_improvement","invalid_input","budget","insufficient_window","ambiguous_match","sharp_corner","excessive_displacement","length_change","new_intersection","excessive_turn"};
			const auto& d = trace.diagnostics;
			std::snprintf(line,sizeof(line),"[Draw3 tail] decision=%s status=%d reason=%d(%s) points=%zu raw=%zu window=%zu changed=%zu candidate_metrics=%s displacement=%.6f turn=%.3f->%.3f attempts=%zu repair=%.6f raw_hint=%.6f output=%zu sampling_error=%.6f curve_turn=%.6f visibility=%.6f sampling=%.6f\n",
				trace.decision,trace.status,trace.reason,trace.reason >= 0 && trace.reason < 12 ? reasons[trace.reason] : "not_called",completed.size(),stroke.tailRawCount,
				trace.windowStart,trace.changedStart,d.output_points ? "computed" : "not_computed",d.max_displacement,d.reference_terminal_turn,d.candidate_terminal_turn,
				d.window_attempts,d.repair_length,d.raw_hint_length,d.output_points,d.sampling_error,d.max_curve_turn,trace.visibility,trace.sampling);
			{
				// INKEYS_DRAW3_TAIL_TRACE 门控保留：调试器镜像改为非阻塞 Debug 日志，独立 tail 文件不变。
				std::size_t size = strnlen_s(line, sizeof(line));
				while (size && (line[size - 1] == '\n' || line[size - 1] == '\r')) --size;
				(void)Inkeys::Log::TryWrite(Inkeys::Log::Level::Debug, Inkeys::Log::Module::Draw3,
					std::nullopt, std::string_view(line, size));
			}
			write(line);
			std::snprintf(line, sizeof(line), "endpoint=%.9g,%.9g terminal=%d time=%.17g committed=%zu terminalFirst=%zu limits=model512,raw64,completed512,stored512,output2048\n",
				stroke.terminalRawUp.x, stroke.terminalRawUp.y, stroke.terminalDisplayTime.has_value(), stroke.terminalDisplayTime.value_or(-1), stroke.committedIndex, stroke.terminalFirstPoint);
			write(line);
			// C2.4：抬笔续写的判定参数，供实机后离线对照。
			std::snprintf(line, sizeof(line), "continuation first=%lld speed=%.6f turn_rate=%.6f frames=%u end_gap=%.6f\n",
				stroke.terminalContinuationFirstPoint ? static_cast<long long>(*stroke.terminalContinuationFirstPoint) : -1ll,
				stroke.terminalContinuationSpeed, stroke.terminalContinuationTurnRate, stroke.terminalContinuationFrames, stroke.terminalContinuationEndGap);
			write(line);
			const auto& gate = stroke.endpointAdmission;
			std::snprintf(line,sizeof(line),"gate active=%d pinned=%d recovering=%d direction=%d endpoint=%.9g,%.9g approach=%.9g,%.9g distance=%.9g origin=%.9g,%.9g terminalMove=%.9g,%.9g lastRaw=%ld,%ld hasRaw=%d logical=%.17g movement=%.17g useDisplay=%d widthMode=%u modelOffset=%.17g modelStopped=%d hasCommitted=%d\n",
				gate.active,gate.visualPinned,gate.recovering,gate.hasApproachDirection,gate.endpoint.x,gate.endpoint.y,gate.approachDirection.x,gate.approachDirection.y,gate.previousDistance,
				gate.recoveryOrigin.x,gate.recoveryOrigin.y,stroke.terminalRawMove.x,stroke.terminalRawMove.y,stroke.lastRawPosition.x,stroke.lastRawPosition.y,stroke.hasLastRawPosition,
				stroke.logicalInputTime,stroke.lastMovementInputTime,stroke.useDisplayTime,unsigned(stroke.widthMode),stroke.modelTimeOffset,stroke.modelClockStopped,stroke.hasCommittedGeometry);
			write(line);
			const auto& input = stroke.tailInputDiagnostic;
			std::snprintf(line,sizeof(line),"input_trace enabled=%d snapshots=%llu moves=%llu max_skipped=%llu reconnects=%llu handle=%llu generation=%llu tcid=%u cid=%u device=%u source=%u tool=%u rgb=%u qpc_origin=%lld current_sequence=%llu width_dip=%.9g canvas_offset=%.9g,%.9g recognition=%u source_context=%u source_cursor=%u source_generation=%llu\n",
				input.enabled,input.snapshots,input.moves,input.maxSkippedSnapshots,input.reconnects,input.handleValue,input.generation,input.tcid,input.cid,input.device,input.source,input.tool,input.rgb,
				input.qpcOrigin,input.currentSequence,input.styleWidthDip,input.canvasOffsetX,input.canvasOffsetY,input.sourceRecognition,input.sourceContext,input.sourceCursor,input.sourceGeneration); write(line);
			std::snprintf(line,sizeof(line),"input_initial_identity handle=%llu generation=%llu tcid=%u cid=%u device=%u source=%u down_scope=initial current_scope=contact_down,last_nonterminal,terminal_prior,physical_terminal,model_up\n",
				input.initialHandleValue,input.initialGeneration,input.initialTcid,input.initialCid,input.initialDevice,input.initialSource); write(line);
			auto inputPoint = [&](const char* kind, uint64_t sequence, int64_t qpc, DirectX::XMFLOAT2 position) {
				std::snprintf(line,sizeof(line),"input_%s sequence=%llu qpc=%lld position=%.9g,%.9g\n",kind,sequence,qpc,position.x,position.y); write(line);
			};
			inputPoint("down",input.downSequence,input.downQpc,input.downPosition);
			inputPoint("contact_down",input.contactDownSequence,input.contactDownQpc,input.contactDownPosition);
			inputPoint("last_nonterminal",input.lastNonterminalSequence,input.lastNonterminalQpc,input.lastNonterminalPosition);
			inputPoint("terminal_prior",input.terminalPriorSequence,input.terminalPriorQpc,input.terminalPriorPosition);
			inputPoint("physical_terminal",input.terminalSequence,input.terminalQpc,input.terminalPosition);
			inputPoint("model_up",input.upSequence,input.upQpc,input.upPosition);
			std::snprintf(line,sizeof(line),"input_up model_time=%.17g status=%d produced=%llu accepted=%llu geometry_added=%llu fallback=%d pinned=%d\n",
				input.upModelTime,input.upStatus,input.upProduced,input.upAccepted,input.upGeometryAdded,input.upFallback,input.upEndpointPinned); write(line);
			// 全局首尾、包围盒和弧长不受尾窗裁剪影响；长斜线也可能由很多短边组成。
			auto describe = [&](const char* kind, const auto& points) {
				if (points.empty()) { std::snprintf(line,sizeof(line),"extent %s count=0\n",kind); write(line); return; }
				size_t edge = 0, nonfinite = 0; double largest = 0, arcLength = 0;
				double left = std::numeric_limits<double>::infinity(), top = left, right = -left, bottom = -left;
				uint64_t hash = 14695981039346656037ULL;
				for (size_t i = 0; i < points.size(); ++i) {
					for (float value : {points[i].x,points[i].y}) {
						uint32_t bits = 0; std::memcpy(&bits,&value,sizeof(bits));
						for (unsigned shift = 0; shift < 32; shift += 8) { hash ^= (bits >> shift) & 0xff; hash *= 1099511628211ULL; }
					}
					if (!std::isfinite(points[i].x) || !std::isfinite(points[i].y)) { ++nonfinite; continue; }
					left = std::min(left,double(points[i].x)); top = std::min(top,double(points[i].y));
					right = std::max(right,double(points[i].x)); bottom = std::max(bottom,double(points[i].y));
					if (!i || !std::isfinite(points[i-1].x) || !std::isfinite(points[i-1].y)) continue;
					const double length = std::hypot(double(points[i].x)-points[i-1].x,double(points[i].y)-points[i-1].y);
					arcLength += length;
					if (length > largest) { largest = length; edge = i; }
				}
				const auto& a = points[edge ? edge-1 : 0]; const auto& b = points[edge];
				std::snprintf(line,sizeof(line),"extent %s count=%zu first=%.9g,%.9g last=%.9g,%.9g max_edge=%zu length=%.17g edge_a=%.9g,%.9g edge_b=%.9g,%.9g nonfinite=%zu arc_length=%.17g bbox=%.9g,%.9g,%.9g,%.9g position_hash=%016llx\n",
					kind,points.size(),points.front().x,points.front().y,points.back().x,points.back().y,edge,largest,a.x,a.y,b.x,b.y,nonfinite,arcLength,left,top,right,bottom,hash); write(line);
			};
			describe("model",stroke.realPoints); describe("completed",completed); describe("stored",stored);
			if (!stroke.realPoints.empty()) {
				const auto& first = stroke.realPoints.front(); const auto& last = stroke.realPoints.back();
				std::snprintf(line,sizeof(line),"model_global_attrs first_r=%.9g first_time=%.17g last_r=%.9g last_time=%.17g base_diameter=%.9g expected_speed=%.9g live_length=%.17g\n",
					first.r,double(first.time),last.r,double(last.time),stroke.widthEstimator.baseDiameter,stroke.widthEstimator.expectedSpeed,stroke.liveTipLength.value_or(-1)); write(line);
			}
			const size_t start = std::max(trace.windowStart, stroke.realPoints.size() > 512 ? stroke.realPoints.size()-512 : 0);
			for (size_t i = start; i < stroke.realPoints.size(); ++i) {
				const auto& p = stroke.realPoints[i];
				std::snprintf(line, sizeof(line), "model %zu %.9g %.9g %.9g %.17g\n", i,p.x,p.y,p.r,double(p.time)); write(line);
			}
			for (size_t i = 0; i < std::min(stroke.tailRawCount, stroke.tailRawSamples.size()); ++i) {
				const auto& p = stroke.tailRawSamples[i];
				std::snprintf(line, sizeof(line), "raw %zu %.9g %.9g %.17g %zu\n", i,p.position.x,p.position.y,p.physicalTime,p.firstPoint); write(line);
			}
			for (size_t i = 0; i < std::min(stroke.tailModelBoundaryCount,stroke.tailModelBoundaries.size()); ++i) {
				const auto& p = stroke.tailModelBoundaries[i];
				std::snprintf(line,sizeof(line),"boundary %zu %.17g %zu\n",i,p.physicalTime,p.firstPoint); write(line);
			}
			// 记录发布前 taper/公切线后的副本与发布坐标；各最多最后512点，不复制整条长笔划。
			for (size_t i = completed.size() > 512 ? completed.size()-512 : 0; i < completed.size(); ++i) {
				const auto& p = completed[i];
				std::snprintf(line,sizeof(line),"completed %zu %.9g %.9g %.9g %.17g\n",i,p.x,p.y,p.r,double(p.time)); write(line);
			}
			for (size_t i = stored.size() > 512 ? stored.size()-512 : 0; i < stored.size(); ++i) {
				const auto& p = stored[i];
				std::snprintf(line,sizeof(line),"stored %zu %.9g %.9g %.9g\n",i,p.x,p.y,p.width); write(line);
			}
			write("end\n");
			CloseHandle(file);
		}
		DirectX::XMFLOAT4 TailDebugColor(DirectX::XMFLOAT4 color, bool inverted) noexcept
		{
			return inverted ? DirectX::XMFLOAT4{1-color.x, 1-color.y, 1-color.z, color.w} : color;
		}
		std::vector<StoredStrokePointRange> SplitTailDebugRanges(
			const std::vector<StoredStrokePointRange>& planned, std::optional<size_t> start)
		{
			std::vector<StoredStrokePointRange> ranges;
			for (auto range : planned)
			{
				if (start && range.begin < *start && *start + 1 < range.end)
				{
					// 共享一个连接点；线段不重复，也不拆成新的历史 Stroke。
					ranges.push_back({range.begin, *start + 1});
					ranges.push_back({*start, range.end});
				}
				else ranges.push_back(range);
			}
			return ranges;
		}
		constexpr float kIdleMoveThresholdPx = 0.25f;
		constexpr float kVisualStablePositionEpsilonPx = 0.05f;
		constexpr float kEndpointDirectionEpsilonPx = 0.000001f;
		constexpr float kVisualStableRadiusEpsilonPx = 0.02f;
		constexpr int kVisualStableRequiredFrames = 3;
		// 停笔判定：空帧超过“近期真实移动间隔中位数 × 系数”才算停笔，并限制在 [目标帧, 40ms]。
		constexpr double kSettlingHoldIntervalFactor = 2.5;
		constexpr double kSettlingMaximumHoldSeconds = 0.040;
		constexpr double kSettlingIntervalSampleLimitSeconds = 0.050;
		constexpr size_t kSettlingMinimumIntervalSamples = 4;
		constexpr float kMaxDiameterChangePerBaseDiameterPerSecond = 3.0f;
		constexpr float kMaxRadiusChangePerPixel = 0.35f;
		constexpr float kHardwarePressureTaperStrength = 0.50f;
		// L0 笔锋只做公切线安全投影，允许比稳定笔宽更快收细，但仍严格小于 1。
		constexpr float kCapsuleRadiusSlope = 0.95f;
		using HighlighterNib::kHighlighterDuplicateDistancePx;
		constexpr float kHighlighterBoundsPaddingPx = 3.0f;
		constexpr float kShapeBoundsPaddingPx = 3.0f;

		constexpr float RoundDotExtension(float radius) noexcept
		{
			return (std::max)(0.25f, radius * 0.05f);
		}
		static_assert(kMaxRadiusChangePerPixel > 0.0f && kMaxRadiusChangePerPixel < 1.0f,
			"半径空间变化率必须严格小于胶囊切线退化阈值");
		static_assert(kCapsuleRadiusSlope > 0.0f && kCapsuleRadiusSlope < 1.0f,
			"笔锋公切线斜率必须严格小于胶囊切线退化阈值");
		float LerpFloat(float from, float to, float ratio)
		{
			return from + (to - from) * ratio;
		}

		float SmoothStep01(float value)
		{
			value = std::clamp(value, 0.0f, 1.0f);
			return value * value * (3.0f - 2.0f * value); // 比线性插值更平滑，避免笔宽突变。
		}

		LONG SaturatingFloorToLong(double value) noexcept
		{
			value = std::floor(value);
			if (value <= static_cast<double>((std::numeric_limits<LONG>::min)()))
				return (std::numeric_limits<LONG>::min)();
			if (value >= static_cast<double>((std::numeric_limits<LONG>::max)()))
				return (std::numeric_limits<LONG>::max)();
			return static_cast<LONG>(value);
		}

		LONG SaturatingCeilToLong(double value) noexcept
		{
			value = std::ceil(value);
			if (value <= static_cast<double>((std::numeric_limits<LONG>::min)()))
				return (std::numeric_limits<LONG>::min)();
			if (value >= static_cast<double>((std::numeric_limits<LONG>::max)()))
				return (std::numeric_limits<LONG>::max)();
			return static_cast<LONG>(value);
		}

		void IncludeHighlighterBounds(RECT& bounds, float minX, float minY, float maxX, float maxY)
		{
			if (!std::isfinite(minX) || !std::isfinite(minY) ||
				!std::isfinite(maxX) || !std::isfinite(maxY)) return;
			const RECT addition = {
				SaturatingFloorToLong(static_cast<double>(minX) - kHighlighterBoundsPaddingPx),
				SaturatingFloorToLong(static_cast<double>(minY) - kHighlighterBoundsPaddingPx),
				SaturatingCeilToLong(static_cast<double>(maxX) + kHighlighterBoundsPaddingPx),
				SaturatingCeilToLong(static_cast<double>(maxY) + kHighlighterBoundsPaddingPx)
			};
			if (bounds.left >= bounds.right || bounds.top >= bounds.bottom)
				bounds = addition;
			else
			{
				bounds.left = std::min(bounds.left, addition.left);
				bounds.top = std::min(bounds.top, addition.top);
				bounds.right = std::max(bounds.right, addition.right);
				bounds.bottom = std::max(bounds.bottom, addition.bottom);
			}
		}

		void IncludeHighlighterSweepBounds(RECT& bounds, const InkPoint& p1, const InkPoint& p2,
			DirectX::XMFLOAT2 halfSize)
		{
			IncludeHighlighterBounds(bounds,
				std::min(p1.x, p2.x) - halfSize.x,
				std::min(p1.y, p2.y) - halfSize.y,
				std::max(p1.x, p2.x) + halfSize.x,
				std::max(p1.y, p2.y) + halfSize.y);
		}

		std::optional<ShapePrimitiveKind> ShapeKindForStoredType(
			StoredInkType type) noexcept
		{
			switch (type)
			{
			case StoredInkType::SolidLine: return ShapePrimitiveKind::SolidLine;
			case StoredInkType::DashedLine: return ShapePrimitiveKind::DashedLine;
			case StoredInkType::OutlineRectangle: return ShapePrimitiveKind::OutlineRectangle;
			case StoredInkType::FilledRectangle: return ShapePrimitiveKind::FilledRectangle;
			default: return std::nullopt;
			}
		}

		float ClampRadiusTransition(float previousRadius, float desiredRadius, float baseDiameter,
			float pointDistance, double deltaTime)
		{
			// 时间限速跟随基准笔宽；空间限速确保两端圆仍能形成有效公切线。
			const float maxRadiusDeltaByTime = 0.5f * std::max(0.0f, baseDiameter) *
				kMaxDiameterChangePerBaseDiameterPerSecond * static_cast<float>(std::max(0.0, deltaTime));
			const float maxRadiusDeltaByDistance = kMaxRadiusChangePerPixel * std::max(0.0f, pointDistance);
			const float maxRadiusDelta = std::min(maxRadiusDeltaByTime, maxRadiusDeltaByDistance);
			return previousRadius + std::clamp(desiredRadius - previousRadius, -maxRadiusDelta, maxRadiusDelta);
		}

		float ClampRadiusByDistance(float previousRadius, float desiredRadius, float pointDistance) noexcept
		{
			if (pointDistance <= 0.000001f) return previousRadius; // 零长度段不能形成公切线，保持前一半径。
			const float maxRadiusDelta = kCapsuleRadiusSlope * pointDistance;
			return previousRadius + std::clamp(desiredRadius - previousRadius, -maxRadiusDelta, maxRadiusDelta);
		}

		// 笔锋叠加后只做空间公切线投影，不再套用稳定笔宽的时间限速。
		void EnforceCapsuleTangency(std::vector<InkPoint>& points)
		{
			if (points.size() < 2) return;
			for (size_t index = 1; index < points.size(); ++index)
			{
				const float pointDistance = std::hypot(
					points[index].x - points[index - 1].x, points[index].y - points[index - 1].y);
				points[index].r = ClampRadiusByDistance(
					points[index - 1].r, points[index].r, pointDistance);
			}
			for (size_t index = points.size() - 1; index > 0; --index)
			{
				const float pointDistance = std::hypot(
					points[index].x - points[index - 1].x, points[index].y - points[index - 1].y);
				points[index - 1].r = ClampRadiusByDistance(
					points[index].r, points[index - 1].r, pointDistance);
			}
		}

		bool AreL0VisualsClose(const std::vector<InkPoint>& current, const std::vector<InkPoint>& previous)
		{
			if (current.size() != previous.size()) return false;
			const float positionEpsilonSquared = kVisualStablePositionEpsilonPx * kVisualStablePositionEpsilonPx;
			for (size_t index = 0; index < current.size(); ++index)
			{
				const float deltaX = current[index].x - previous[index].x;
				const float deltaY = current[index].y - previous[index].y;
				if (deltaX * deltaX + deltaY * deltaY > positionEpsilonSquared) return false; // 位置仍变化时不能冻结。
				if (std::abs(current[index].r - previous[index].r) > kVisualStableRadiusEpsilonPx) return false; // 半径还在收敛时也继续刷新。
			}
			return true;
		}

		double ApplyLiveTipTaper(std::vector<InkPoint>& points,
			double liveTipDurationSeconds, const ActiveStroke& stroke,
			bool includePrediction, std::optional<size_t>* changedSegment = nullptr)
		{
			// 本笔落笔时关闭实时笔锋：尾部倍率恒为 1，笔身宽度照常。
			if (!stroke.liveTaperEnabled || points.empty() || liveTipDurationSeconds <= 0.0) return 0.0;
			const double endTime = points.back().time;
			const double tipStartTime = endTime - liveTipDurationSeconds;
			size_t firstTipIndex = points.size() - 1;
			while (firstTipIndex > 0 && static_cast<double>(points[firstTipIndex - 1].time) >= tipStartTime) --firstTipIndex; // 沿用包含预测参考的原起点，不能扩展到整个 L0。

			double sourceLength = 0.0;
			float referenceRadius = points[firstTipIndex].r;
			for (size_t index = firstTipIndex + 1; index < points.size(); ++index)
			{
				sourceLength += std::hypot(static_cast<double>(points[index].x) - points[index - 1].x,
					static_cast<double>(points[index].y) - points[index - 1].y);
				referenceRadius = std::max(referenceRadius, points[index].r);
			}
			if (sourceLength <= 0.0 || referenceRadius <= 0.0) return 0.0;

			const double displayTime = ResolvePenDisplayTime(stroke);
			// 运动预测保留原未来参考；追赶和 Up 的合成点不能重置真实运动年龄。
			// 停住阶段（门禁开启且尚未恢复）固定使用进入时锁存的参考，收敛期预测是否为空都不影响年龄。
			const bool stoppedSettling = includePrediction && stroke.endpointAdmission.active &&
				!stroke.endpointAdmission.recovering && !stroke.terminalDisplayTime;
			const double referenceTime = stoppedSettling
				? std::max(stroke.lastMovementInputTime, stroke.settlingTaperReferenceTime)
				: includePrediction && !stroke.predictedPoints.empty()
				? std::max(stroke.lastMovementInputTime, static_cast<double>(stroke.predictedPoints.back().time))
				: stroke.lastMovementInputTime;
			const double age = std::max(0.0, displayTime - referenceTime);
			double effectiveLength = sourceLength * (1.0 - SmoothStep01(
				static_cast<float>(age / liveTipDurationSeconds)));
			// 停住阶段参考时间可能仍在未来（年龄为 0），收敛期预测长度变化也不能让笔锋变长。
			if ((age > 0.0 || stoppedSettling) && stroke.liveTipLength &&
				stroke.liveTipMovementTime == stroke.lastMovementInputTime &&
				stroke.liveTipDisplayTime <= displayTime)
				effectiveLength = std::min(effectiveLength, *stroke.liveTipLength);
			// 延迟处理的物理 Up 不能使用其后显示帧的缓存；新真实 Move 自然解除封顶。
			if (effectiveLength <= 0.0) return 0.0;

			const float tipScale = 1.0f - 0.7f * SmoothStep01(
				static_cast<float>(effectiveLength / (4.0 * referenceRadius)));
			const double taperStart = sourceLength - effectiveLength;
			double arcLength = 0.0;
			for (size_t index = firstTipIndex + 1; index < points.size(); ++index)
			{
				const InkPoint previous = points[index - 1];
				const InkPoint current = points[index];
				const double distance = std::hypot(static_cast<double>(current.x) - previous.x,
					static_cast<double>(current.y) - previous.y);
				const double nextArcLength = arcLength + distance;
				if (arcLength < taperStart && nextArcLength > taperStart && distance > 0.0)
				{
					// 只在派生几何插入 100% 连接点，稀疏采样也不能跨过压缩边界。
					const float ratio = static_cast<float>((taperStart - arcLength) / distance);
					points.insert(points.begin() + index, InkPoint{
						LerpFloat(previous.x, current.x, ratio), LerpFloat(previous.y, current.y, ratio),
						LerpFloat(previous.r, current.r, ratio), LerpFloat(previous.time, current.time, ratio) });
					// 插入点落在颜色边界前时，边界索引必须同步后移。
					if (changedSegment && *changedSegment && index <= **changedSegment) ++**changedSegment;
					++index;
				}
				const float progress = static_cast<float>((nextArcLength - taperStart) / effectiveLength);
				const float scale = LerpFloat(1.0f, tipScale, SmoothStep01(progress));
				// 仅在派生尾段对限幅后的局部压感半径叠加半强度笔锋。
				points[index].r *= stroke.widthMode == StrokeWidthMode::HardwarePressure
					? 1.0f - kHardwarePressureTaperStrength * (1.0f - scale) : scale;
				arcLength = nextArcLength;
			}
			return effectiveLength;
		}

	}

	namespace ink_prediction_detail
	{
		StrokeTimingProfile GetStrokeTimingProfile(StrokeTimingProfileId id)
		{
			switch (id)
			{
			case StrokeTimingProfileId::Fps30:
				return { 30.0, 180.0, 0.055, 1.0 / 30.0, 4, 5, 2.5 / 30.0, 0.015f, 0.08f, 2000 };
			case StrokeTimingProfileId::Fps60:
				return { 60.0, 240.0, 0.055, 1.0 / 45.0, 5, 10, 2.5 / 60.0, 0.015f, 0.08f, 2000 };
			case StrokeTimingProfileId::Fps120:
				return { 120.0, 360.0, 0.055, 1.0 / 60.0, 10, 20, 2.5 / 120.0, 0.015f, 0.08f, 2000 };
			case StrokeTimingProfileId::Fps240:
				return { 240.0, 480.0, 0.055, 1.0 / 120.0, 20, 40, 2.5 / 240.0, 0.015f, 0.08f, 2000 };
			default:
				return GetStrokeTimingProfile(StrokeTimingProfileId::Fps60);
			}
		}

		double GetLiveTipDurationSeconds(const StrokeTimingProfile& profile)
		{
			switch (kActiveLiveTipLengthMode)
			{
			case LiveTipLengthMode::Short: return profile.live_tail_duration_seconds * 0.65;
			case LiveTipLengthMode::Long: return profile.live_tail_duration_seconds * 1.6;
			default: return profile.live_tail_duration_seconds;
			}
		}

		size_t FindProtectedStartIndex(
			std::span<const InkPoint> points, double protectedDurationSeconds)
		{
			if (points.size() < 2) return 0;
			const double startTime = static_cast<double>(points.back().time) - std::max(0.0, protectedDurationSeconds);
			size_t startIndex = 0;
			// 多保留一个连接点，避免 L1 与 L0 的交界断开。
			while (startIndex + 1 < points.size() && points[startIndex + 1].time < startTime) ++startIndex;
			return startIndex;
		}

	}

	bool IsPenTailTraceEnabled() noexcept
	{
		return IsTailTraceEnabled();
	}

	StrokeWidthEstimator::StrokeWidthEstimator(float baseDiameterValue, float expectedSpeedValue)
		: baseDiameter(baseDiameterValue), minDiameter(baseDiameterValue * 0.8f),
		maxDiameter(baseDiameterValue * 1.4f), expectedSpeed(std::max(1.0f, expectedSpeedValue)),
		currentDiameter(baseDiameterValue)
	{
	}

	InkPoint StrokeWidthEstimator::Append(const ink::stroke_model::Result& result, float inputSpeed)
	{
		const double pointTime = result.time.Value();
		if (!hasSample)
		{
			currentDiameter = baseDiameter;
			hasSample = true;
		}
		if (inputSpeed >= 0.0f)
		{
			const float targetDiameter = LerpFloat(maxDiameter, minDiameter,
				SmoothStep01(inputSpeed / expectedSpeed)); // 使用原始输入速度，避免弹簧速度的起步坡度和过冲污染笔宽。
			if (!hasInputSpeed)
			{
				// 起笔先保持基准宽度，再按时间/距离渐进追随，避免第一份 Move 让整段突然变粗。
				hasInputSpeed = true;
			}
			const double deltaTime = std::max(0.0, pointTime - lastTime);
			const float alpha = std::clamp(static_cast<float>(1.0 - std::exp(-deltaTime / 0.060)), 0.02f, 0.35f); // RTS 覆盖采样下放慢追随，避免单批输出放大宽度变化。
			const float desiredDiameter = LerpFloat(currentDiameter, targetDiameter, alpha);
			const float pointDistance = std::hypot(result.position.x - lastPositionX, result.position.y - lastPositionY);
			currentDiameter = 2.0f * ClampRadiusTransition(currentDiameter * 0.5f, desiredDiameter * 0.5f,
				baseDiameter, pointDistance, deltaTime); // 时间和空间双重限速，保持胶囊公切线稳定。
		}
		lastTime = pointTime;
		lastPositionX = result.position.x;
		lastPositionY = result.position.y;
		return { result.position.x, result.position.y, currentDiameter * 0.5f, static_cast<float>(pointTime) };
	}

	InkPoint StrokeWidthEstimator::AppendHardwarePressure(const ink::stroke_model::Result& result)
	{
		const double pointTime = result.time.Value();
		const bool hasPressure = std::isfinite(result.pressure) && result.pressure >= 0.0f;
		const float targetDiameter = hasPressure
			? HardwarePressureDiameter(baseDiameter, result.pressure) : currentDiameter;
		if (!hasSample)
		{
			currentDiameter = hasPressure ? targetDiameter : baseDiameter;
			hasSample = true;
		}
		else if (hasPressure)
		{
			const double deltaTime = std::max(0.0, pointTime - lastTime);
			const float pointDistance = std::hypot(
				result.position.x - lastPositionX, result.position.y - lastPositionY);
			currentDiameter = 2.0f * ClampRadiusTransition(currentDiameter * 0.5f,
				targetDiameter * 0.5f, baseDiameter, pointDistance, deltaTime);
		}
		lastTime = pointTime;
		lastPositionX = result.position.x;
		lastPositionY = result.position.y;
		return { result.position.x, result.position.y, currentDiameter * 0.5f, static_cast<float>(pointTime) };
	}

	InkPoint StrokeWidthEstimator::AppendLaserPressure(const ink::stroke_model::Result& result)
	{
		const double pointTime = result.time.Value();
		const bool hasPressure = std::isfinite(result.pressure) && result.pressure >= 0.0f;
		const float targetDiameter = hasPressure
			? LaserPressureDiameter(baseDiameter, result.pressure) : currentDiameter;
		if (!hasSample)
		{
			currentDiameter = hasPressure ? targetDiameter : baseDiameter;
			hasSample = true;
		}
		else if (hasPressure)
		{
			const double deltaTime = std::max(0.0, pointTime - lastTime);
			const float pointDistance = std::hypot(
				result.position.x - lastPositionX, result.position.y - lastPositionY);
			currentDiameter = 2.0f * ClampRadiusTransition(currentDiameter * 0.5f,
				targetDiameter * 0.5f, baseDiameter, pointDistance, deltaTime);
		}
		lastTime = pointTime;
		lastPositionX = result.position.x;
		lastPositionY = result.position.y;
		return { result.position.x, result.position.y,
			currentDiameter * 0.5f, static_cast<float>(pointTime) };
	}

	void RebuildHighlighterGeometry(
		std::span<const InkPoint> inputPoints, HighlighterGeometry& geometry)
	{
		geometry.primitives.clear();
		geometry.bounds = {};
		if (inputPoints.empty()) return;
		geometry.primitives.reserve(inputPoints.size());
		size_t previousIndex = 0;
		for (size_t index = 1; index < inputPoints.size(); ++index)
		{
			const InkPoint& previous = inputPoints[previousIndex];
			const InkPoint& current = inputPoints[index];
			// 去重一律按局部坐标：书写时画进 L1 的前缀与日后的整笔重放必须保留同一组点。
			if (HighlighterNib::IsDuplicate(current.x - previous.x, current.y - previous.y)) continue;
			HighlighterPrimitive primitive;
			primitive.p1 = { previous.x, previous.y };
			primitive.p2 = { current.x, current.y };
			const auto previousHalfSize = HighlighterNib::ResolveHalfSize(previous.r);
			const auto currentHalfSize = HighlighterNib::ResolveHalfSize(current.r);
			primitive.halfSize = {
				(previousHalfSize.x + currentHalfSize.x) * 0.5f,
				(previousHalfSize.y + currentHalfSize.y) * 0.5f };
			geometry.primitives.push_back(primitive);
			IncludeHighlighterSweepBounds(geometry.bounds, previous, current,
				primitive.halfSize);
			previousIndex = index;
		}
		if (geometry.primitives.empty())
		{
			const InkPoint& previous = inputPoints.front();
			HighlighterPrimitive primitive;
			primitive.p1 = { previous.x, previous.y };
			primitive.p2 = primitive.p1;
			const auto half = HighlighterNib::ResolveHalfSize(previous.r);
			primitive.halfSize = { half.x, half.y };
			geometry.primitives.push_back(primitive);
			IncludeHighlighterSweepBounds(geometry.bounds, previous, previous,
				primitive.halfSize);
		}
	}

	HighlighterGeometry BuildHighlighterGeometry(const std::vector<InkPoint>& inputPoints)
	{
		HighlighterGeometry geometry;
		RebuildHighlighterGeometry(inputPoints, geometry);
		return geometry;
	}

	void LockPenTerminalState(ActiveStroke& stroke, double physicalUpTime,
		DirectX::XMFLOAT2 lastRawMove, DirectX::XMFLOAT2 rawUp) noexcept
	{
		if (stroke.terminalDisplayTime || !std::isfinite(physicalUpTime)) return;
		stroke.terminalDisplayTime = physicalUpTime;
		stroke.terminalFirstPoint = stroke.realPoints.size();
		stroke.terminalRawMove = lastRawMove;
		stroke.terminalRawUp = rawUp;
		stroke.predictedResults.clear();
		stroke.predictedPoints.clear();
	}

	void ClearPenTerminalState(ActiveStroke& stroke) noexcept
	{
		stroke.terminalDisplayTime.reset();
		stroke.liveTipLength.reset(); // 成功续接可能沿用相同真实时间戳，也必须解除旧停笔封顶。
		stroke.terminalFirstPoint = 0;
		stroke.terminalRawMove = {};
		stroke.terminalRawUp = {};
		// 接续或重置都丢弃未并入的续写缓冲；续写前后 modeler 已还原，不需要另行处理。
		stroke.terminalContinuation.clear();
		stroke.terminalDecision = PenTerminalDecision::None;
		stroke.terminalContinuationFirstPoint.reset();
		stroke.terminalContinuationSpeed = stroke.terminalContinuationTurnRate = stroke.terminalContinuationEndGap = 0.0f;
		stroke.terminalContinuationFrames = 0;
		stroke.terminalModelCount = 0;
		stroke.terminalAcceptedCount = 0;
		stroke.terminalModelTrace = {};
		stroke.terminalAcceptedTrace = {};
	}

	double ResolvePenDisplayTime(const ActiveStroke& stroke) noexcept
	{
		return stroke.terminalDisplayTime.value_or(stroke.logicalInputTime);
	}

	void AppendTerminalFallbackPoint(ActiveStroke& stroke, const InkPoint& finalPoint)
	{
		if (stroke.realPoints.empty())
		{
			stroke.realPoints.push_back(finalPoint);
			return;
		}
		const float dx = finalPoint.x - stroke.realPoints.back().x;
		const float dy = finalPoint.y - stroke.realPoints.back().y;
		const bool protectedTail = stroke.terminalDisplayTime &&
			stroke.realPoints.size() <= stroke.terminalFirstPoint;
		if (dx * dx + dy * dy > 0.0001f || (protectedTail && (dx != 0.0f || dy != 0.0f)))
			stroke.realPoints.push_back(finalPoint);
		else if (!protectedTail)
			stroke.realPoints.back() = finalPoint;
	}

	void CapturePenTerminalTrace(ActiveStroke& stroke) noexcept
	{
		// 仅诊断开启有界采样；不修改终态几何，末端拐动留待模型轨迹研究。
		if (!stroke.terminalDisplayTime || !stroke.captureTerminalTrace) return;
		stroke.terminalModelCount = stroke.modelScratch.size();
		const size_t start = std::min(stroke.terminalFirstPoint > 0
			? stroke.terminalFirstPoint - 1 : 0, stroke.realPoints.size());
		stroke.terminalAcceptedCount = stroke.realPoints.size() - start;
		stroke.terminalModelTrace = {};
		stroke.terminalAcceptedTrace = {};
		for (size_t i = 0; i < std::min(size_t{8}, stroke.terminalModelCount); ++i)
		{
			const size_t at = stroke.terminalModelCount > 8 ? i * (stroke.terminalModelCount - 1) / 7 : i;
			const auto& p = stroke.modelScratch[at].position;
			stroke.terminalModelTrace[i] = { p.x, p.y };
		}
		for (size_t i = 0; i < std::min(size_t{8}, stroke.terminalAcceptedCount); ++i)
		{
			const size_t at = stroke.terminalAcceptedCount > 8 ? i * (stroke.terminalAcceptedCount - 1) / 7 : i;
			const auto& p = stroke.realPoints[start + at];
			stroke.terminalAcceptedTrace[i] = { p.x, p.y };
		}
	}


	void RecordPenTailModelBoundary(ActiveStroke& stroke, double physicalTime) noexcept
	{
		if (!std::isfinite(physicalTime) || (stroke.tailModelBoundaryCount &&
			physicalTime < stroke.tailModelBoundaries[stroke.tailModelBoundaryCount-1].physicalTime)) return;
		// 记录输入即将追加的模型区间；raw 淘汰/缺失不会抹掉模型时间边界。
		size_t expired = 0;
		while (expired < stroke.tailModelBoundaryCount &&
			stroke.tailModelBoundaries[expired].physicalTime < physicalTime - 0.160) ++expired;
		if (!expired && stroke.tailModelBoundaryCount == stroke.tailModelBoundaries.size()) expired = 1;
		for (size_t i = expired; i < stroke.tailModelBoundaryCount; ++i)
			stroke.tailModelBoundaries[i-expired] = stroke.tailModelBoundaries[i];
		stroke.tailModelBoundaryCount -= expired;
		stroke.tailModelBoundaries[stroke.tailModelBoundaryCount++] = { physicalTime,
			stroke.realPoints.empty() ? 0 : stroke.realPoints.size()-1 };
	}

	void RecordPenTailRawInput(ActiveStroke& stroke,
		DirectX::XMFLOAT2 position, double physicalTime) noexcept
	{
		if (!std::isfinite(physicalTime) || !std::isfinite(position.x) ||
			!std::isfinite(position.y)) return;
		if ((stroke.tailRawCount && physicalTime < stroke.tailRawSamples[stroke.tailRawCount - 1].physicalTime) ||
			(stroke.tailModelBoundaryCount && physicalTime < stroke.tailModelBoundaries[stroke.tailModelBoundaryCount - 1].physicalTime))
			return; // 不把时间倒退样本塞进有序物理窗口。
		RecordPenTailModelBoundary(stroke, physicalTime);
		size_t remove = 0;
		while (remove < stroke.tailRawCount &&
			stroke.tailRawSamples[remove].physicalTime < physicalTime - 0.160) ++remove;
		if (!remove && stroke.tailRawCount == stroke.tailRawSamples.size()) remove = 1;
		for (size_t i = remove; i < stroke.tailRawCount; ++i)
			stroke.tailRawSamples[i - remove] = stroke.tailRawSamples[i];
		stroke.tailRawCount -= remove;
		stroke.tailRawSamples[stroke.tailRawCount++] = { position, physicalTime,
			stroke.realPoints.empty() ? 0 : stroke.realPoints.size() - 1 };
	}

	namespace
	{
		InkPoint InterpolateCompletedPoint(const InkPoint& a, const InkPoint& b,
			ink::stroke_model::Vec2 position, double fraction)
		{
			const float weight = static_cast<float>(fraction);
			return {position.x,position.y,LerpFloat(a.r,b.r,weight),LerpFloat(a.time,b.time,weight)};
		}

		// C2.4 起产品不再调用（定稿不重算尾段）；源码与对应求解器保留，待实机验收稳定后另行清理。
		[[maybe_unused]] std::optional<size_t> FitCompletedPenGeometry(const ActiveStroke& stroke, std::vector<InkPoint>& output,
			size_t& completedBoundary, TailFinalizeTrace& trace)
		{
			using namespace ink::stroke_model;
			trace.decision = "missing_terminal_or_short";
			auto& decision = trace.decision; auto& status = trace.status; auto& reason = trace.reason;
			auto& windowStart = trace.windowStart; auto& changedStart = trace.changedStart;
			auto& diagnostics = trace.diagnostics;
			// 仅确认完成时调用；断触等待和实时 L1/realPoints 不受影响。
			if (!stroke.terminalDisplayTime || output.size() < 4) return std::nullopt;
			const size_t count = output.size();
			size_t start = count > 512 ? count - 512 : 0;
			// 没有近期模型边界时不可猜测物理时间，更不能退回整笔最后 512 点。
			size_t firstBoundary = 0;
			while (firstBoundary < stroke.tailModelBoundaryCount &&
				stroke.tailModelBoundaries[firstBoundary].physicalTime < *stroke.terminalDisplayTime - .160) ++firstBoundary;
			if (firstBoundary == stroke.tailModelBoundaryCount) { decision = "missing_model_window"; return std::nullopt; }
			start = std::max(start, std::min(stroke.tailModelBoundaries[firstBoundary].firstPoint, count-1));
			windowStart = start;
			decision = "short_window";
			if (count - start < 4) return std::nullopt;
			std::vector<TerminalTailReferencePoint> reference;
			reference.reserve(count - start);
			for (size_t i = start; i < count; ++i)
				reference.push_back({ { output[i].x, output[i].y }, { i, i, 0 }, i + 1 == count });
			std::vector<TerminalTailRawPoint> raw;
			for (size_t i = 0; i < stroke.tailRawCount; ++i)
				if (stroke.tailRawSamples[i].physicalTime >= *stroke.terminalDisplayTime - 0.080)
					raw.push_back({ { stroke.tailRawSamples[i].position.x, stroke.tailRawSamples[i].position.y }, i });
			TerminalTailRequest request;
			request.reference = reference; request.raw = raw;
			request.endpoint = { stroke.terminalRawUp.x, stroke.terminalRawUp.y };
			request.replacement_range = { start, count }; request.baseline_token = count;
			request.config.max_raw_points = 64;
			// 可见折线触发有限扩窗；位移只诊断，不设正常修正的位移硬门。
			TerminalTailScratch fitScratch;
			// 坐标与笔宽均为画布像素，不额外乘 DPI；细笔保持亚像素误差，粗笔也有可见性上限。
			double diameter = 0;
			for (size_t i = start; i < count; ++i) diameter = std::max(diameter, 2.0*output[i].r);
			AdaptiveTerminalTailConfig adaptiveConfig;
			adaptiveConfig.visibility_distance = std::clamp(diameter*.10, .5, 1.0);
			adaptiveConfig.sampling_tolerance = std::clamp(diameter*.03, .10, .20);
			trace.visibility = adaptiveConfig.visibility_distance; trace.sampling = adaptiveConfig.sampling_tolerance;
			const auto result = ReconstructAdaptiveTerminalTail(request, fitScratch, adaptiveConfig);
			status = static_cast<int>(result.status); reason = static_cast<int>(result.reason);
			diagnostics = result.diagnostics; decision = "solver_or_patch_rejected";
			if (result.status != TerminalTailStatus::kApply || result.patch.baseline_token != count ||
				result.patch.replacement_range.begin != start || result.patch.replacement_range.end != count ||
				result.patch.points.empty() || result.patch.points.size() > 2048) return std::nullopt;
			decision = "source_rejected";
			std::vector<InkPoint> candidate;
			candidate.reserve(result.patch.points.size());
			double previousSource = -1;
			size_t mappedBoundary = completedBoundary;
			bool foundBoundary = completedBoundary < start;
			for (const auto& point : result.patch.points)
			{
				const auto& source = point.source;
				if (source.first < start || source.second >= count || source.first > source.second ||
					source.second-source.first > 1 || !std::isfinite(source.fraction) || source.fraction < 0 || source.fraction > 1)
					return std::nullopt;
				const double parameter = source.first + (source.second-source.first)*double(source.fraction);
				if (parameter < previousSource) return std::nullopt;
				previousSource = parameter;
				const auto& a = output[source.first]; const auto& b = output[source.second];
				const InkPoint sample = InterpolateCompletedPoint(a,b,point.position,source.fraction);
				if (!std::isfinite(sample.x) || !std::isfinite(sample.y) || !std::isfinite(sample.r) || !std::isfinite(sample.time)) return std::nullopt;
				if (parameter == completedBoundary) { mappedBoundary = start+candidate.size(); foundBoundary = true; }
				if (point.position.x != LerpFloat(a.x,b.x,static_cast<float>(source.fraction)) || point.position.y != LerpFloat(a.y,b.y,static_cast<float>(source.fraction)))
					changedStart = std::min(changedStart, start+candidate.size());
				candidate.push_back(sample);
			}
			// 边界原顶点必须保留，避免把 L1 笔宽保护区误交给 taper。
			if (!foundBoundary || result.patch.points.front().source.first != start ||
				result.patch.points.front().source.fraction != 0 ||
				result.patch.points.back().source.first != count-1 || result.patch.points.back().source.second != count-1 ||
				result.patch.points.back().source.fraction != 0 ||
				candidate.front().x != output[start].x || candidate.front().y != output[start].y ||
				candidate.back().x != request.endpoint.x || candidate.back().y != request.endpoint.y) return std::nullopt;
			// 求解器只看尾窗；发布前有界检查新尾段与未传入的稳定前缀。
			auto cross = [](Vec2 a, Vec2 b, Vec2 c) {
				return (double(b.x) - a.x) * (double(c.y) - a.y) -
					(double(b.y) - a.y) * (double(c.x) - a.x); };
			auto intersects = [&](Vec2 a, Vec2 b, Vec2 c, Vec2 d) {
				const auto ab1 = cross(a,b,c), ab2 = cross(a,b,d);
				const auto cd1 = cross(c,d,a), cd2 = cross(c,d,b);
				if (ab1 * ab2 < 0 && cd1 * cd2 < 0) return true;
				const auto on = [](Vec2 p, Vec2 q, Vec2 r, double area) {
					return std::abs(area) <= 1e-6 && r.x >= std::min(p.x,q.x) - 1e-6 &&
						r.x <= std::max(p.x,q.x) + 1e-6 && r.y >= std::min(p.y,q.y) - 1e-6 &&
						r.y <= std::max(p.y,q.y) + 1e-6; };
				return on(a,b,c,ab1) || on(a,b,d,ab2) || on(c,d,a,cd1) || on(c,d,b,cd2); };
			size_t work = 0;
			for (size_t i = 1; i < result.patch.points.size(); ++i)
			{
				const auto a = result.patch.points[i - 1].position, b = result.patch.points[i].position;
				// L1 内笔宽沿用原属性，位置变化后仍必须满足圆胶囊公切线条件。
				if (start + i <= mappedBoundary && stroke.hasCommittedGeometry &&
					std::abs(candidate[i].r - candidate[i-1].r) >
					0.95 * std::hypot(double(b.x) - a.x, double(b.y) - a.y)) { decision = "width_rejected"; return std::nullopt; }
				if (start+i < changedStart) continue;
				for (size_t j = 1; j <= start; ++j)
				{
					if (++work > request.config.max_validation_work) { decision = "caller_budget_rejected"; return std::nullopt; }
					if (start + i == j + 1) continue;
					if (intersects(a, b, {output[j-1].x,output[j-1].y}, {output[j].x,output[j].y})) { decision = "prefix_intersection_rejected"; return std::nullopt; }
				}
			}
			const bool changed = changedStart < start+candidate.size();
			output.resize(start);
			output.insert(output.end(),candidate.begin(),candidate.end());
			completedBoundary = mappedBoundary;
			decision = changed ? "applied" : "applied_without_position_change";
			return changed ? std::optional<size_t>(changedStart ? changedStart-1 : 0) : std::nullopt;
		}
	}

	void BuildCompletedPenTail(const ActiveStroke& stroke,
		double liveTipTaperSeconds, std::vector<InkPoint>& output)
	{
		output.clear();
		// 完成态只从真实点生成；prediction 永远不进入持久 Stroke。
		if (!stroke.realPoints.empty())
		{
			const size_t tailStart = stroke.hasCommittedGeometry
				? std::min(stroke.committedIndex, stroke.realPoints.size() - 1) : 0;
			output.assign(stroke.realPoints.begin() + tailStart, stroke.realPoints.end());
			ApplyLiveTipTaper(output, liveTipTaperSeconds, stroke, false);
			EnforceCapsuleTangency(output); // 与 L0 实时笔锋同一套公切线安全，不再套稳定笔宽时间限速。
		}
		if (output.empty() && stroke.hasInputStartPoint)
			output.push_back(stroke.inputStartPoint); // Down 后立即 Up 尚无建模点时仍生成点击。
	}

	std::optional<InkStroke> FinalizeStoredStroke(const ActiveStroke& stroke,
		StoredInkStyle style, double liveTipTaperSeconds,
		std::vector<InkPoint>& scratch, float canvasOffsetX, float canvasOffsetY)
	{
		if (!std::isfinite(canvasOffsetX) || !std::isfinite(canvasOffsetY))
			return std::nullopt;
		if (style.inkType == StoredInkType::Eraser) style.eraserShape = stroke.eraserShape;
		std::vector<StoredInkPoint> points;
		TailFinalizeTrace trace;
		std::optional<size_t> changedSegment;
		auto appendPoint = [&](const InkPoint& point)
		{
			const auto world = TargetPointToContent(InkViewport{ canvasOffsetX, canvasOffsetY }, { point.x, point.y });
			points.push_back({ world.x, world.y, point.r * 2.0f });
		};

		if (style.inkType == StoredInkType::Pen)
		{
			scratch = stroke.realPoints;
			size_t completedBoundary = stroke.hasCommittedGeometry && !scratch.empty() ? std::min(stroke.committedIndex,scratch.size()-1) : 0;
			// C2.4：抬笔折线已在源头消除（见 AppendPenTerminalMovePoints），定稿不再重算尾段。
			// 旧的尾段重算以“接回真实抬笔点”为目标，而笔迹现在不在抬笔点结束，继续调用会把尾段拉回去。
			switch (stroke.terminalDecision)
			{
			case PenTerminalDecision::Continued: trace.decision = "continued"; break;
			case PenTerminalDecision::Settled: trace.decision = "settled_pinned"; break;
			default: trace.decision = "no_terminal"; break;
			}
			// 调试反色标出续写生成的那一段（从续写第一点的前一个线段起）。
			if (stroke.terminalContinuationFirstPoint && *stroke.terminalContinuationFirstPoint > 0 &&
				*stroke.terminalContinuationFirstPoint < scratch.size())
				changedSegment = *stroke.terminalContinuationFirstPoint - 1;
			if (!scratch.empty())
			{
				const size_t tailStart = stroke.hasCommittedGeometry
					? completedBoundary : 0;
				std::vector<InkPoint> tail(scratch.begin() + tailStart, scratch.end());
				std::optional<size_t> localChanged;
				if (changedSegment && *changedSegment >= tailStart) localChanged = *changedSegment - tailStart;
				ApplyLiveTipTaper(tail, liveTipTaperSeconds, stroke, false, &localChanged);
				if (localChanged) changedSegment = tailStart + *localChanged;
				EnforceCapsuleTangency(tail);
				// taper 可以插入派生连接点，不能复制到原点数的缓冲区。
				scratch.resize(tailStart);
				scratch.insert(scratch.end(), tail.begin(), tail.end());
			}
			else if (stroke.hasInputStartPoint) scratch.push_back(stroke.inputStartPoint);
			points.reserve(scratch.size());
			for (const InkPoint& point : scratch) appendPoint(point);
		}
		else if (style.inkType == StoredInkType::Highlighter ||
			style.inkType == StoredInkType::Eraser)
		{
			if (!stroke.realPoints.empty())
			{
				points.reserve(stroke.realPoints.size());
				for (const InkPoint& point : stroke.realPoints) appendPoint(point);
			}
			else if (stroke.hasInputStartPoint)
			{
				points.reserve(1);
				appendPoint(stroke.inputStartPoint);
			}
		}
		else
		{
			return std::nullopt;
		}

		InkStroke storedStroke(style, std::move(points),
			kDebugCompletedTailVisibility ? changedSegment : std::nullopt);
		const bool valid = storedStroke.IsValid();
		if (IsTailTraceEnabled() && gTailDiagnosticIoEnabled)
			WriteTailDebugRecord(stroke,trace,style.inkType == StoredInkType::Pen ? std::span<const InkPoint>(scratch) : std::span<const InkPoint>(stroke.realPoints),
				storedStroke.Points(),style,liveTipTaperSeconds,canvasOffsetX,canvasOffsetY,valid);
		if (!valid) return std::nullopt;
		return storedStroke;
	}

	std::optional<InkStroke> FinalizeStoredShape(
		const ShapePrimitive& primitive, StoredInkStyle style,
		float canvasOffsetX, float canvasOffsetY)
	{
		if (!IsStoredShapeType(style.inkType) ||
			!std::isfinite(canvasOffsetX) || !std::isfinite(canvasOffsetY) ||
			!std::isfinite(primitive.start.x) || !std::isfinite(primitive.start.y) ||
			!std::isfinite(primitive.end.x) || !std::isfinite(primitive.end.y) ||
			!std::isfinite(primitive.start.r) || primitive.start.r <= 0.0f)
			return std::nullopt;
		const float width = primitive.start.r * 2.0f;
		const InkViewport viewport{ canvasOffsetX, canvasOffsetY };
		const auto start = TargetPointToContent(viewport, { primitive.start.x, primitive.start.y });
		const auto end = TargetPointToContent(viewport, { primitive.end.x, primitive.end.y });
		InkStroke storedStroke(style, { { start.x, start.y, width }, { end.x, end.y, width } });
		if (!storedStroke.IsValid()) return std::nullopt;
		return storedStroke;
	}

	DirectX::XMFLOAT2 ResolveShapeLiveEndpoint(
		std::span<const ink::stroke_model::Result> predictedResults,
		DirectX::XMFLOAT2 modeledEndpoint, bool hasModeledEndpoint,
		DirectX::XMFLOAT2 rawEndpoint, bool forceRawEndpoint) noexcept
	{
		if (forceRawEndpoint) return rawEndpoint;
		if (!predictedResults.empty())
		{
			const auto& predicted = predictedResults.back().position;
			if (std::isfinite(predicted.x) && std::isfinite(predicted.y))
				return { predicted.x, predicted.y };
		}
		if (hasModeledEndpoint && std::isfinite(modeledEndpoint.x) &&
			std::isfinite(modeledEndpoint.y)) return modeledEndpoint;
		return rawEndpoint;
	}

	std::vector<StoredStrokePointRange> PlanStoredStrokeRasterRanges(
		const InkStroke& stroke, const StoredStrokeRasterTarget& target)
	{
		std::vector<StoredStrokePointRange> ranges;
		if (!stroke.IsValid() || IsStoredShapeType(stroke.Style().inkType) ||
			target.width <= 0 || target.height <= 0 ||
			!std::isfinite(target.originX) || !std::isfinite(target.originY) ||
			!std::isfinite(target.scale) || target.scale <= 0.0f) return ranges;
		const std::span<const StoredInkPoint> points = stroke.Points();
		if (points.empty()) return ranges;
		// 目标像素按 scale 换算回画布范围；scale 为 1 时与原计算完全相同。
		const double targetLeft = target.originX;
		const double targetTop = target.originY;
		const double targetRight = targetLeft + target.width / static_cast<double>(target.scale);
		const double targetBottom = targetTop + target.height / static_cast<double>(target.scale);
		const bool highlighter = stroke.Style().inkType == StoredInkType::Highlighter;
		const bool rectangularEraser = stroke.Style().inkType == StoredInkType::Eraser &&
			stroke.Style().eraserShape != EraserShape::Circle;
		const auto pointPadding = [&](const StoredInkPoint& point) noexcept
		{
			if (highlighter)
			{
				const auto half = HighlighterNib::ResolveHalfSize(point.width * 0.5f);
				return std::pair<double, double>{
					double(half.x) + kHighlighterBoundsPaddingPx, double(half.y) + kHighlighterBoundsPaddingPx };
			}
			if (rectangularEraser)
			{
				const auto half = ResolveEraserHalfSize(stroke.Style().eraserShape, point.width * 0.5f);
				return std::pair<double, double>{ double(half.x) + 3.0, double(half.y) + 3.0 };
			}
			const double radiusWithPadding = static_cast<double>(point.width) * 0.5 + 3.0;
			return std::pair<double, double>{ radiusWithPadding, radiusWithPadding };
		};
		const auto pointTouches = [&](const StoredInkPoint& point) noexcept
		{
			const auto [paddingX, paddingY] = pointPadding(point);
			// 单点胶囊的右端可能单独进入重放瓦片。
			const float extension = highlighter || rectangularEraser ? 0.0f : RoundDotExtension(point.width * 0.5f);
			return static_cast<double>(point.x) - paddingX < targetRight &&
				static_cast<double>(point.x) + paddingX + extension > targetLeft &&
				static_cast<double>(point.y) - paddingY < targetBottom &&
				static_cast<double>(point.y) + paddingY > targetTop;
		};
		if (points.size() == 1)
		{
			if (pointTouches(points.front())) ranges.push_back({ 0, 1 });
			return ranges;
		}
		size_t highlighterPrevious = 0;
		for (size_t index = 1; index < points.size(); ++index)
		{
			const size_t firstIndex = highlighter ? highlighterPrevious : index - 1;
			const StoredInkPoint& first = points[firstIndex];
			const StoredInkPoint& second = points[index];
			if (highlighter)
			{
				// 与 DrawStoredStroke 重放时的去重一致：先换到目标的局部坐标再比较。
				if (HighlighterNib::IsDuplicate(
					(second.x - target.originX) - (first.x - target.originX),
					(second.y - target.originY) - (first.y - target.originY))) continue;
				highlighterPrevious = index;
			}
			auto [firstPaddingX, firstPaddingY] = pointPadding(first);
			auto [secondPaddingX, secondPaddingY] = pointPadding(second);
			if (highlighter)
			{
				// 整段绘制使用同一笔尖尺寸，窄端也须覆盖平均后的笔尖。
				firstPaddingX = secondPaddingX = (std::max)(firstPaddingX, secondPaddingX);
				firstPaddingY = secondPaddingY = (std::max)(firstPaddingY, secondPaddingY);
			}
			const double left = (std::min)(
				static_cast<double>(first.x) - firstPaddingX,
				static_cast<double>(second.x) - secondPaddingX);
			const double top = (std::min)(
				static_cast<double>(first.y) - firstPaddingY,
				static_cast<double>(second.y) - secondPaddingY);
			const double right = (std::max)(
				static_cast<double>(first.x) + firstPaddingX,
				static_cast<double>(second.x) + secondPaddingX);
			const double bottom = (std::max)(
				static_cast<double>(first.y) + firstPaddingY,
				static_cast<double>(second.y) + secondPaddingY);
			if (!(left < targetRight && right > targetLeft &&
				top < targetBottom && bottom > targetTop)) continue;
			const StoredStrokePointRange next{ firstIndex, index + 1 };
			if (!ranges.empty() && ranges.back().end >= next.begin)
				ranges.back().end = next.end;
			else ranges.push_back(next);
		}
		if (highlighter && highlighterPrevious == 0 && pointTouches(points.front()))
			ranges.push_back({ 0, 1 });
		return ranges;
	}

	namespace
	{
		StoredStrokeRasterResult DrawStoredStrokeUndeclared(const InkStroke& stroke, InkRenderer& renderer,
			const StoredStrokeRasterTarget& target, std::vector<InkPoint>& pointScratch,
			HighlighterGeometry& highlighterScratch, RECT& extraWriteBounds);
	}

	StoredStrokeRasterResult DrawStoredStroke(const InkStroke& stroke, InkRenderer& renderer,
		const StoredStrokeRasterTarget& target, std::vector<InkPoint>& pointScratch,
		HighlighterGeometry& highlighterScratch)
	{
		RECT extraWriteBounds = {};
		const StoredStrokeRasterResult result = DrawStoredStrokeUndeclared(
			stroke, renderer, target, pointScratch, highlighterScratch, extraWriteBounds);
		// 写域在绘制后才知道：成功时按“返回的脏区 ∪ 额外写域”补登记（图形合成矩形多出的 1 像素由清除外扩覆盖）；
		// 失败时可能已写入一部分，按未知写入处理。目标不是 L0/L1 时为空操作。
		if (target.operatorLayer)
		{
			if (result.succeeded)
			{
				RECT writeBounds = result.dirty;
				UnionRectInPlace(writeBounds, extraWriteBounds);
				renderer.NoteOperatorWrite(*target.operatorLayer, writeBounds);
			}
			else renderer.MarkOperatorLayerUntracked(*target.operatorLayer);
		}
		return result;
	}

	namespace
	{
	StoredStrokeRasterResult DrawStoredStrokeUndeclared(const InkStroke& stroke, InkRenderer& renderer,
		const StoredStrokeRasterTarget& target, std::vector<InkPoint>& pointScratch,
		HighlighterGeometry& highlighterScratch, RECT& extraWriteBounds)
	{
		if (!target.operatorLayer || !target.operatorLayer->addRTV ||
			(!target.singleTarget && !target.operatorLayer->retainRTV) || target.width <= 0 || target.height <= 0 ||
			!std::isfinite(target.originX) || !std::isfinite(target.originY) ||
			!std::isfinite(target.scale) || target.scale <= 0.0f) return {};
		if (target.singleTarget && stroke.Style().inkType == StoredInkType::Shape) return {};

		if (!stroke.IsValid()) return {};
		// 按比例光栅化（C2a 概览近似路径）：坐标与半径乘 scale；缩小时半径下限 0.5 目标像素，避免细线消失。
		// scale 为 1 时乘法与原值逐位相同，精绘路径不受影响。
		const float scale = target.scale;
		const auto scaledRadius = [scale](float radius) noexcept
		{
			const float scaled = radius * scale;
			return scale < 1.0f ? (std::max)(scaled, 0.5f) : scaled;
		};
		const StoredInkStyle& style = stroke.Style();
		constexpr float kByteToFloat = 1.0f / 255.0f;
		const DirectX::XMFLOAT4 color = {
			static_cast<float>((style.fallbackRgb >> 16) & 0xFFu) * kByteToFloat,
			static_cast<float>((style.fallbackRgb >> 8) & 0xFFu) * kByteToFloat,
			static_cast<float>(style.fallbackRgb & 0xFFu) * kByteToFloat,
			style.opacity
		};

		// tile 目标只改变坐标原点和 viewport，笔刷颜色/几何仍走正式 renderer。
		renderer.SetScreenSize(static_cast<float>(target.width),
			static_cast<float>(target.height));
		if (target.singleTarget) renderer.SetOMTarget(target.operatorLayer->addRTV.Get());
		else renderer.BindOperatorTarget(*target.operatorLayer); // 记账由 DrawStoredStroke 在绘制后完成。
		if (style.inkType == StoredInkType::Shape)
		{
			const auto* geometry = stroke.ShapeGeometry();
			if (!stroke.Shape() || !geometry) return {};
			if (scale != 1.0f)
			{
				// 组合均匀缩放变换：几何与线宽（按 sqrt|det|）一起缩放；一次性对象不进入图形渲染缓存。
				auto scaled = *stroke.Shape();
				scaled.transform = ::draw3::shapes::ComposeTransforms({ scale, 0, 0, scale, 0, 0 }, scaled.transform);
				if (!renderer.DrawTransientShapeObject(scaled, target.originX * scale, target.originY * scale)) return {};
				const auto& b = geometry->bounds;
				const double s = scale;
				extraWriteBounds = ClampRectToCanvas({SaturatingFloorToLong((double(b.left)-target.originX)*s-1.0),
					SaturatingFloorToLong((double(b.top)-target.originY)*s-1.0),
					SaturatingCeilToLong((double(b.right)-target.originX)*s+1.0),
					SaturatingCeilToLong((double(b.bottom)-target.originY)*s+1.0)}, target.width, target.height);
				return { true, extraWriteBounds };
			}
			if (!renderer.DrawShapeObject(*stroke.Shape(), target.originX, target.originY)) return {};
			const auto& b = geometry->bounds;
			// 图形合成矩形比外框各边多 1 像素：外框恰好贴在画布边外时脏区为空，但那 1 像素列仍可能写入，
			// 写域按合成矩形登记，避免工作区留下未登记的残余。
			extraWriteBounds = ClampRectToCanvas({SaturatingFloorToLong(double(b.left)-target.originX-1.0),
				SaturatingFloorToLong(double(b.top)-target.originY-1.0),
				SaturatingCeilToLong(double(b.right)-target.originX+1.0),
				SaturatingCeilToLong(double(b.bottom)-target.originY+1.0)}, target.width, target.height);
			return { true, ClampRectToCanvas({SaturatingFloorToLong(double(b.left)-target.originX),
				SaturatingFloorToLong(double(b.top)-target.originY),
				SaturatingCeilToLong(double(b.right)-target.originX),
				SaturatingCeilToLong(double(b.bottom)-target.originY)}, target.width, target.height) };
		}
		if (const std::optional<ShapePrimitiveKind> shapeKind =
			ShapeKindForStoredType(style.inkType))
		{
			const std::span<const StoredInkPoint> points = stroke.Points();
			ShapePrimitive primitive;
			primitive.start = { (points[0].x - target.originX) * scale,
				(points[0].y - target.originY) * scale, scaledRadius(points[0].width * 0.5f), 0.0f };
			primitive.end = { (points[1].x - target.originX) * scale,
				(points[1].y - target.originY) * scale, 0.0f, 0.0f };
			if (renderer.DrawShapePrimitives(
				std::span<const ShapePrimitive>(&primitive, 1), *shapeKind, color) < 0) return {};
			return { true, RectFromShapePrimitive(
				primitive, *shapeKind, target.width, target.height) };
		}

		const std::vector<StoredStrokePointRange> plannedRanges =
			PlanStoredStrokeRasterRanges(stroke, target);
		const auto debugStart = kDebugCompletedTailVisibility ? stroke.DebugTailSegmentStart() : std::nullopt;
		const auto ranges = SplitTailDebugRanges(plannedRanges, debugStart);
		RECT dirty = {};
		for (StoredStrokePointRange range : ranges)
		{
			pointScratch.clear();
			pointScratch.reserve(range.end - range.begin);
			const auto storedPoints = stroke.Points().subspan(range.begin, range.end - range.begin);
			for (const StoredInkPoint& point : storedPoints)
			{
				pointScratch.push_back({ (point.x - target.originX) * scale,
					(point.y - target.originY) * scale, scaledRadius(point.width * 0.5f), 0.0f });
			}
			if (style.inkType == StoredInkType::Highlighter)
			{
				RebuildHighlighterGeometry(pointScratch, highlighterScratch);
				if (renderer.DrawHighlighterPrimitives(
					highlighterScratch.primitives, color) < 0) return {};
				UnionRectInPlace(dirty, ClampRectToCanvas(
					highlighterScratch.bounds, target.width, target.height));
				continue;
			}

			if (style.inkType == StoredInkType::Eraser && style.eraserShape != EraserShape::Circle)
			{
				if (DrawEraserStrokeOrDot(renderer, pointScratch, style.eraserShape, color) < 0) return {};
				UnionRectInPlace(dirty, RectFromEraserPoints(pointScratch, style.eraserShape,
					target.width, target.height));
				continue;
			}
			const InkOperatorKind operatorKind = style.inkType == StoredInkType::Eraser
				? InkOperatorKind::Erase : InkOperatorKind::Draw;
			if (renderer.DrawStrokeOrDot(pointScratch,
				TailDebugColor(color, debugStart && range.begin >= *debugStart),
				StrokeShape::RoundCapsule, operatorKind) < 0) return {};
			UnionRectInPlace(dirty, RectFromStrokeOrDotPoints(
				pointScratch, target.width, target.height));
		}
		return { true, dirty };
	}
	}

	StoredStrokeRasterResult DrawFocusLayerItem(const InkStroke& stroke,
		const ::draw3::shapes::ShapeObject* transientShape, InkRenderer& renderer,
		const StoredStrokeRasterTarget& target, std::vector<InkPoint>& pointScratch,
		HighlighterGeometry& highlighterScratch)
	{
		if (!transientShape)
			return DrawStoredStroke(stroke, renderer, target, pointScratch, highlighterScratch);
		if (!target.operatorLayer || !target.operatorLayer->addRTV || !target.operatorLayer->retainRTV ||
			target.width <= 0 || target.height <= 0 || !std::isfinite(target.originX) || !std::isfinite(target.originY)) return {};
		// 拖动候选的修订只存在一帧：几何只求外框，绘制走无缓存入口。
		::draw3::shapes::GeometryResult geometry;
		if (!::draw3::shapes::BuildGeometry(*transientShape, geometry, { 1.0f, 0.25f }) || !geometry.bounds.valid) return {};
		renderer.SetScreenSize(static_cast<float>(target.width), static_cast<float>(target.height));
		renderer.SetOperatorTarget(*target.operatorLayer);
		if (!renderer.DrawTransientShapeObject(*transientShape, target.originX, target.originY)) return {};
		const auto& b = geometry.bounds;
		return { true, ClampRectToCanvas({SaturatingFloorToLong(double(b.left)-target.originX),
			SaturatingFloorToLong(double(b.top)-target.originY),
			SaturatingCeilToLong(double(b.right)-target.originX),
			SaturatingCeilToLong(double(b.bottom)-target.originY)}, target.width, target.height) };
	}

	bool ResolveFocusLayerToL2(InkRenderer& renderer, const OperatorLayerResources& focusLayer, RECT dirty)
	{
		if (IsEmptyRect(dirty)) return true;
		// 只读焦点层：多步构造存在时 L0 留有预览，双层合成会把预览一并烘进 L2。
		return renderer.ApplyOperatorLayer(renderer.layerL2RTV.Get(), focusLayer, dirty);
	}

	ActiveStroke::ActiveStroke(float baseDiameter, float expectedSpeed,
		StrokeWidthMode widthModeValue, bool highlighterValue)
	{
		Reset(baseDiameter, expectedSpeed, widthModeValue, highlighterValue);
	}

	int RunPenTaperProductionProbe() noexcept
	{
		std::fprintf(stderr,"[Draw3TailTrace] enabled=%d inverse=%d\n",IsTailTraceEnabled(),kDebugCompletedTailVisibility);
		int failures = 0;
		int assertions = 0;
		const auto check = [&](bool condition, const char* name, std::source_location where = std::source_location::current())
		{
			(void)Inkeys::Testing::Record(condition, name, where);
			++assertions;
			if (condition) return;
			++failures;
			if (failures <= 40) std::fprintf(stderr, "[Draw3PenTaper] FAIL: %s\n", name);
		};
		const auto close = [](double actual, double expected, double tolerance = 0.0001)
		{
			return std::isfinite(actual) && std::abs(actual - expected) <= tolerance;
		};
		const auto samePoints = [&](std::span<const InkPoint> a, std::span<const InkPoint> b)
		{
			if (a.size() != b.size()) return false;
			for (size_t i = 0; i < a.size(); ++i)
				if (a[i].x != b[i].x || a[i].y != b[i].y || a[i].r != b[i].r || a[i].time != b[i].time)
					return false;
			return true;
		};
		// 与未拟合、但使用相同 taper 的完成态基线比较位置；不能用反色标记证明修正生效。
		const auto geometryChanged = [](std::span<const InkPoint> actual, std::span<const InkPoint> baseline)
		{
			if (actual.empty() || baseline.size() < 2) return false;
			for (const auto& point : actual)
			{
				double closest = std::numeric_limits<double>::infinity();
				for (size_t i = 1; i < baseline.size(); ++i)
				{
					const auto& a = baseline[i-1]; const auto& b = baseline[i];
					const double dx = double(b.x)-a.x, dy = double(b.y)-a.y;
					const double length2 = dx*dx+dy*dy;
					const double t = length2 ? std::clamp(((double(point.x)-a.x)*dx+(double(point.y)-a.y)*dy)/length2,0.0,1.0) : 0;
					closest = std::min(closest, std::hypot(double(point.x)-a.x-t*dx,double(point.y)-a.y-t*dy));
					if (closest <= .0001) break;
				}
				if (closest > .0001) return true;
			}
			return false;
		};
		const auto finalizeBaseline = [](ActiveStroke& stroke, StoredInkStyle style, double taper, std::vector<InkPoint>& output)
		{
			struct RestoreHistory {
				ActiveStroke& stroke; size_t count;
				~RestoreHistory() { stroke.tailModelBoundaryCount = count; }
			} restore{stroke,stroke.tailModelBoundaryCount};
			stroke.tailModelBoundaryCount = 0; // 仅对照调用暂时屏蔽拟合历史，保留同一终点和笔锋流程。
			return FinalizeStoredStroke(stroke,style,taper,output);
		};
		const auto storedMatches = [](const InkStroke& stored, StoredInkStyle style, std::span<const InkPoint> points)
		{
			if (stored.Style().inkType != style.inkType || stored.Style().fallbackRgb != style.fallbackRgb ||
				stored.Style().opacity != style.opacity || stored.Style().texture != style.texture || stored.Points().size() != points.size()) return false;
			for (size_t i = 0; i < points.size(); ++i)
				if (stored.Points()[i].x != points[i].x || stored.Points()[i].y != points[i].y || stored.Points()[i].width != 2*points[i].r) return false;
			return true;
		};
		const auto rebuild = [](ActiveStroke& stroke, double duration = 0.055)
		{
			RebuildL0DrawPoints(stroke, duration, StrokeShape::RoundCapsule, 4096, 4096);
		};
		const auto safeContour = [&](std::span<const InkPoint> points, bool monotone)
		{
			bool safe = true;
			for (size_t i = 0; i < points.size(); ++i)
			{
				safe &= std::isfinite(points[i].r) && points[i].r > 0.0f;
				if (!i) continue;
				const double distance = std::hypot(static_cast<double>(points[i].x) - points[i - 1].x,
					static_cast<double>(points[i].y) - points[i - 1].y);
				safe &= std::abs(points[i].r - points[i - 1].r) <= 0.95 * distance + 0.0001;
				if (monotone) safe &= points[i].r <= points[i - 1].r + 0.0001f;
			}
			return safe;
		};
		try
		{
			{
				ActiveStroke cache(5, 100, StrokeWidthMode::Fixed);
				for (int i = 0; i < 200; ++i)
					RecordPenTailRawInput(cache, {float(i), 0}, i * 0.0001);
				check( cache.tailRawCount == 64 && cache.tailModelBoundaryCount == 128, "separate history capacities");
				check( cache.tailRawSamples[0].position.x == 136, "local finalization contract");
				RecordPenTailRawInput(cache, {200, 0}, 1.0);
				check( cache.tailRawCount == 1, "local finalization contract");
				RecordPenTailRawInput(cache, {201, 0}, 0.9);
				RecordPenTailRawInput(cache, {NAN, 0}, 1.1);
				check( cache.tailRawCount == 1, "local finalization contract");
				cache.useDisplayTime = true;
				LockPenTerminalState(cache, 1.0, {200,0}, {200,0});
				ClearPenTerminalState(cache);
				check( cache.tailRawCount == 1, "local finalization contract"); // 断触续接不丢历史，但新输入淘汰过期物理窗口。
				RecordPenTailRawInput(cache, {202,0}, 1.2);
				check( cache.tailRawCount == 1 && cache.tailRawSamples[0].position.x == 202, "local finalization contract");
				cache.predictionMode = InkPredictionMode::Disabled;
				cache.liveTaperEnabled = false;
				cache.tailInputDiagnostic.enabled = true;
				cache.tailInputDiagnostic.snapshots = 5; cache.tailInputDiagnostic.generation = 7;
				cache.tailInputDiagnostic.upStatus = 0;
				cache.Reset(5, 100, StrokeWidthMode::Fixed);
				check( cache.tailRawCount == 0 && cache.tailModelBoundaryCount == 0, "reset clears bounded model/raw history");
				check(cache.predictionMode == kActivePredictionMode && cache.liveTaperEnabled,
					"pooled Reset clears prior drawing options");
				check(!cache.tailInputDiagnostic.enabled && !cache.tailInputDiagnostic.snapshots &&
					!cache.tailInputDiagnostic.generation && cache.tailInputDiagnostic.upStatus == -1, "reset clears diagnostic provenance");
				for (bool assisted : {false, true})
				{
					ActiveStroke stroke(5,100,StrokeWidthMode::Fixed);
					stroke.useDisplayTime = true;
					for (int i = 0; i < 80; ++i)
						stroke.realPoints.push_back({float(i),0,2.5f,i*.001f});
					stroke.realPoints.push_back({79.f,3.f,2.5f,.080f});
					stroke.committedIndex = 78; stroke.hasCommittedGeometry = true;
					stroke.logicalInputTime = stroke.lastMovementInputTime = .080;
					if (assisted)
					{
						stroke.tailRawCount = 2;
						stroke.tailRawSamples[0] = {{75.f,1.f},.070,0};
						stroke.tailRawSamples[1] = {{79.f,3.f},.080,0};
					}
					stroke.tailModelBoundaryCount = 1;
					stroke.tailModelBoundaries[0] = {.020,20};
					const auto original = stroke.realPoints;
					std::vector<InkPoint> scratch;
					// 等待接续时只重绘实时尾段，不调用完成态拟合。
					LockPenTerminalState(stroke,.080,{79.f,0},{79.f,3.f});
					BuildCompletedPenTail(stroke,0,scratch);
					check( stroke.realPoints[79].y == 0 && stroke.committedIndex == 78, "local finalization contract");
					StoredInkStyle style;
					style.inkType = StoredInkType::Pen;
					style.fallbackRgb = 0x123456; style.opacity = .4f; style.texture = 7;
					std::vector<InkPoint> baseline;
					const auto baselineStored = finalizeBaseline(stroke,style,0,baseline);
					check(baselineStored && samePoints(original,baseline), "unfitted completion baseline preserves input");
					std::vector<InkPoint> taperedBaseline, completedTaper;
					const auto normalTaper = finalizeBaseline(stroke,style,.055,taperedBaseline);
					const auto finalTaper = FinalizeStoredStroke(stroke,style,.055,completedTaper);
					check(normalTaper && finalTaper && samePoints(taperedBaseline,completedTaper),
						"completion keeps normal taper and tangency without refitting");

					const auto stored = FinalizeStoredStroke(stroke,style,0,scratch);
					check(stored && samePoints(scratch,baseline), "finalization no longer refits the tail (C2.4)");
					check(stored && storedMatches(*stored,style,scratch), "normal stored style and geometry are exact");
					check( stored && stored->Points().size() == scratch.size(), "local finalization contract");
					check( scratch.size() >= original.size(), "local finalization contract");
					bool changedCommitted = false;
					for (size_t i = 0; i < original.size(); ++i)
						check(stroke.realPoints[i].x == original[i].x && stroke.realPoints[i].y == original[i].y, "active geometry stays unchanged");
					for (size_t i = 0; i < scratch.size(); ++i)
					{
						check(scratch[i].r == 2.5f && scratch[i].time >= original.front().time && scratch[i].time <= original.back().time, "mapped width/time range");
						if (i) check(scratch[i].time >= scratch[i-1].time, "fractional time remains ordered");
						if (i < stroke.tailModelBoundaries[0].firstPoint)
							check(scratch[i].x == original[i].x && scratch[i].y == original[i].y && scratch[i].r == original[i].r && scratch[i].time == original[i].time, "physical model window prefix stays exact");
						if (scratch[i].time < original[78].time && scratch[i].y != 0) changedCommitted = true;
					}
					check( !changedCommitted, "committed tail is never rewritten at completion (C2.4)");
					check(stored && !stored->DebugTailSegmentStart(), "no continuation means no debug marker");
					{
						// 调试反色只标续写段：标记从续写第一点的前一个线段起，且只在显式开关打开时存在。
						stroke.terminalContinuationFirstPoint = 70;
						std::vector<InkPoint> marked;
						const auto markedStored = FinalizeStoredStroke(stroke,style,0,marked);
						check(markedStored && samePoints(marked,baseline) &&
							markedStored->DebugTailSegmentStart().has_value() == kDebugCompletedTailVisibility,
							"continuation debug marker follows explicit switch and keeps geometry");
						if (markedStored && markedStored->DebugTailSegmentStart())
							check(*markedStored->DebugTailSegmentStart() == 69, "debug marker starts at the segment entering the continuation");
						stroke.terminalContinuationFirstPoint.reset();
					}
					if (stored && stored->DebugTailSegmentStart())
					{
						const size_t first = *stored->DebugTailSegmentStart();
						check(first+1 < scratch.size() && first < 78, "inverted range includes changed L1 tail");
						for (size_t i=0; i<=first; ++i)
							check(scratch[i].x == original[i].x && scratch[i].y == original[i].y, "debug prefix stays original");
					}
					if (stored)
					{
						InkStroke restored(stored->Style(), std::vector<StoredInkPoint>(stored->Points().begin(),stored->Points().end()));
						check(!restored.DebugTailSegmentStart() && storedMatches(restored,style,scratch), "restored document keeps geometry/style without debug color");
					}
					check(stored && stored->Style().fallbackRgb == style.fallbackRgb && stored->Style().opacity == style.opacity,
						"diagnostic does not change persisted style");
					check( scratch.back().x == 79.f && scratch.back().y == 3.f, "local finalization contract");
					check( stored && stored->Points()[78].y == scratch[78].y, "local finalization contract");
					const auto fractionProbe = InterpolateCompletedPoint({0,0,2,.1f},{1,1,6,.5f},{9,8},.25);
					check(fractionProbe.x == 9 && fractionProbe.y == 8 && fractionProbe.r == 3 &&
						std::abs(fractionProbe.time-.2f) < 1e-6f, "new sample attributes interpolate original model sources");
					stroke.tailRawCount = 0;
					const auto withoutRaw = FinalizeStoredStroke(stroke,style,0,scratch);
					check(withoutRaw && samePoints(scratch,baseline) && storedMatches(*withoutRaw,style,scratch),
						"raw absence keeps the unfitted completion geometry");
					check(withoutRaw && !withoutRaw->DebugTailSegmentStart(),
						"raw-free completion has no debug marker");
					stroke.tailRawCount = 1;
					stroke.tailRawSamples[0] = {{79.f,3.f},.080,80};
					const auto onlyUp = FinalizeStoredStroke(stroke,style,0,scratch);
					check(onlyUp && samePoints(scratch,baseline) && storedMatches(*onlyUp,style,scratch),
						"one Up raw sample keeps the unfitted completion geometry");
					check(onlyUp && !onlyUp->DebugTailSegmentStart(),
						"single-Up completion has no debug marker");
					stroke.tailModelBoundaries[0].physicalTime = -.2;
					const auto stale = FinalizeStoredStroke(stroke,style,0,scratch);
					check(stale && !stale->DebugTailSegmentStart() && scratch.size() == original.size() && scratch[78].y == original[78].y, "expired model window keeps baseline");
					stroke.tailModelBoundaries[0].physicalTime = .020;
					stroke.realPoints[78].r = 100;
					const auto widthFallback = FinalizeStoredStroke(stroke,style,0,scratch);
					check(widthFallback && !widthFallback->DebugTailSegmentStart() && scratch[78].y == original[78].y,
						"caller width rejection has no diagnostic color");
					stroke.realPoints[78].r = original[78].r;
					// 非普通笔完全保留旧中心线；形状使用独立 FinalizeStoredShape。
					style.inkType = StoredInkType::Highlighter;
					const auto highlighter = FinalizeStoredStroke(stroke,style,0,scratch);
					check( highlighter && highlighter->Points()[78].y == original[78].y, "local finalization contract");
					style.inkType = StoredInkType::Pen;
					stroke.terminalRawUp.x = NAN;
					const auto fallback = FinalizeStoredStroke(stroke,style,0,scratch);
					check( fallback && scratch[78].y == original[78].y, "local finalization contract");
					check(fallback && !fallback->DebugTailSegmentStart(), "rejected fit has no inverted color");
					check(highlighter && !highlighter->DebugTailSegmentStart(), "highlighter has no debug tail");
				}
			}

			{
				// 实际笔锋压缩在 104→125 边插入 x=120，覆盖颜色边界两侧的索引映射。
				ActiveStroke taperProbe(10,500,StrokeWidthMode::Fixed);
				taperProbe.logicalInputTime = .0675;
				taperProbe.lastMovementInputTime = .04;
				const std::vector<InkPoint> original = {
					{100,100,5,.04f},{104,100,5,.04f},{125,100,5,.04f},{140,100,5,.04f}};
				auto baseline = original;
				ApplyLiveTipTaper(baseline,.055,taperProbe,false);
				for (size_t marker : {size_t{2},size_t{1}})
				{
					auto points = original;
					std::optional<size_t> changedSegment = marker;
					ApplyLiveTipTaper(points,.055,taperProbe,false,&changedSegment);
					check(points.size()==original.size()+1 && close(points[2].x,120),
						"debug remap probe actually inserts taper connector");
					check(samePoints(points,baseline),"debug boundary tracking leaves tapered geometry unchanged");
					if (marker == 2)
						check(changedSegment == 3 && points[3].x == original[2].x,
							"insertion before diagnostic boundary shifts index to original segment start");
					else
					{
						check(changedSegment == 1,"insertion within changed edge preserves diagnostic start");
						const auto ranges = SplitTailDebugRanges({{0,points.size()}},changedSegment);
						check(ranges.size()==2 && ranges[1].begin==1 && ranges[1].end==points.size(),
							"both derived segments inside changed edge remain inverted");
					}
				}
			}
			const auto split = SplitTailDebugRanges({{0,10},{12,15}},size_t{5});
			check(split.size()==3 && split[0].begin==0 && split[0].end==6 &&
				split[1].begin==5 && split[1].end==10 && split[2].begin==12,
				"clipped raster range splits only at diagnostic segment");
			const auto unchangedRanges = SplitTailDebugRanges({{0,10}},std::nullopt);
			check(unchangedRanges.size()==1 && unchangedRanges[0].end==10, "no diagnostic leaves raster range intact");
			InkStroke invalidDebug({},{{0,0,1},{1,0,1}},size_t{1});
			check(!invalidDebug.DebugTailSegmentStart(),"out of range debug marker ignored");
			const auto inverted = TailDebugColor({.2f,.3f,.4f,.35f},true);
			check(close(inverted.x,.8f) && close(inverted.y,.7f) && close(inverted.z,.6f) && inverted.w == .35f,
				"tail debug inverts RGB but preserves alpha");
			const auto regular = TailDebugColor({.2f,.3f,.4f,.35f},false);
			check(regular.x == .2f && regular.y == .3f && regular.z == .4f && regular.w == .35f, "normal range color unchanged");
			// 测试实际 Rebuild/完成/Stored 入口；比例表独立列出，不能只复制算法自证。
			struct Ratio { float length; float scale; };
			constexpr Ratio ratios[] = { { 0, 1 }, { 0.25f, 0.969921875f },
				{ 0.5f, 0.890625f }, { 1, 0.65f }, { 1.5f, 0.409375f }, { 2, 0.3f }, { 4, 0.3f } };
			for (const float diameter : { 0.125f, 1.0f, 3.0f, 5.3333335f, 8.0f, 24.0f })
			{
				for (const auto test : ratios)
				{
					ActiveStroke stroke(diameter, 500, StrokeWidthMode::Fixed);
					stroke.lastMovementInputTime = stroke.logicalInputTime = 0.04;
					for (int i = 0; i <= 32; ++i)
						stroke.realPoints.push_back({ 100 + diameter * test.length * i / 32, 100,
							diameter * 0.5f, 0.04f * i / 32 });
					const auto original = stroke.realPoints;
					rebuild(stroke);
					check(close(stroke.l0DrawPoints.back().r / (diameter * 0.5), test.scale, 0.0002), "length/diameter table including fractional widths");
					check(stroke.l0DrawPoints.front().r == diameter * 0.5f && samePoints(stroke.realPoints, original), "100 percent start and untapered real points");
					check(safeContour(stroke.l0DrawPoints, true), "length contour has no coarse head or capsule degeneration");
					rebuild(stroke);
					check(close(stroke.l0DrawPoints.back().r / (diameter * 0.5), test.scale, 0.0002), "rebuild never compounds taper factors");
				}
				float previous = 1.0f;
				for (int i = 0; i <= 201; ++i)
				{
					ActiveStroke stroke(diameter, 500, StrokeWidthMode::Fixed);
					stroke.lastMovementInputTime = stroke.logicalInputTime = 0.04;
					stroke.realPoints = { { 100, 100, diameter * 0.5f, 0 },
						{ 100 + diameter * i / 100, 100, diameter * 0.5f, 0.04f } };
					rebuild(stroke);
					const float scale = stroke.l0DrawPoints.back().r / (diameter * 0.5f);
					check(scale <= previous + 0.0002f && std::abs(scale - previous) <= 0.006f,
						"continuous tip at zero and both sides of 2D threshold");
					previous = scale;
				}
			}
			{
				ActiveStroke curve(10, 500, StrokeWidthMode::Fixed);
				curve.lastMovementInputTime = curve.logicalInputTime = 0.04;
				for (int i = 0; i <= 32; ++i)
				{
					const double angle = i * 6.283185307179586 / 32;
					curve.realPoints.push_back({ 100 + 5 * static_cast<float>(std::cos(angle)),
						100 + 5 * static_cast<float>(std::sin(angle)), 5, 0.04f * i / 32 });
				}
				rebuild(curve);
				check(close(curve.l0DrawPoints.back().r, 1.5), "closed circle uses arc length instead of endpoint chord");
				check(safeContour(curve.l0DrawPoints, true), "curved tail remains monotone and tangent safe");
				ActiveStroke irregular(10, 500, StrokeWidthMode::Fixed);
				irregular.lastMovementInputTime = irregular.logicalInputTime = 0.04;
				irregular.realPoints = { {100,100,5,0.04f}, {100,100,5,0.04f},
					{103,100,5,0.04f}, {103,100,5,0.04f}, {107,100,5,0.04f}, {120,100,5,0.04f} };
				rebuild(irregular);
				check(close(irregular.l0DrawPoints.back().r, 1.5) && safeContour(irregular.l0DrawPoints, true),
					"duplicate and equal-time samples cannot erase the taper front");
				irregular.logicalInputTime += 0.0275;
				rebuild(irregular);
				check(irregular.l0DrawPoints.size() == irregular.realPoints.size() + 1 &&
					close(irregular.l0DrawPoints[5].x, 110) && close(irregular.l0DrawPoints[5].r, 5),
					"sparse compression frontier inserts only a derived 100 percent connector");
				check(close(irregular.l0DrawPoints.back().r, 3.25) && safeContour(irregular.l0DrawPoints, true),
					"equal-time catchup re-smooths the entire remaining 1D tail");
				ActiveStroke variable(10, 500, StrokeWidthMode::Fixed);
				variable.lastMovementInputTime = variable.logicalInputTime = 0.04;
				variable.realPoints = { {100,100,10,0}, {110,100,7.5f,0.02f}, {120,100,5,0.04f} };
				rebuild(variable);
				check(close(variable.l0DrawPoints.back().r, 3.25), "reference diameter uses largest original body radius");
			}
			{
				ActiveStroke stroke(10, 500, StrokeWidthMode::Fixed);
				for (int i = 0; i <= 20; ++i)
					stroke.realPoints.push_back({ 100 + 10.0f * i, 100, 5, 0.01f * i });
				stroke.committedIndex = 10; stroke.hasCommittedGeometry = true;
				stroke.lastMovementInputTime = stroke.logicalInputTime = 0.20;
				stroke.predictedPoints = { {310,100,5,0.21f}, {330,100,5,0.23f} };
				const auto original = stroke.realPoints;
				rebuild(stroke);
				check(stroke.l0DrawPoints.front().x == 200 && stroke.l0DrawPoints.front().r == 5 &&
					stroke.l0DrawPoints[8].r == 5 && stroke.l0DrawPoints[9].r < 5,
					"original prediction cutoff starts at real time .18 rather than L0 .10");
				check(close(*stroke.liveTipLength, 50), "prediction arc belongs to original taper candidate");
				const auto protectedIndex = ink_prediction_detail::FindProtectedStartIndex(stroke.realPoints, 0.055 + GetPredictionDurationSeconds(stroke));
				check(protectedIndex < 18 && stroke.committedIndex == 10 && samePoints(stroke.realPoints, original),
					"L1 protection and stable prefix remain independent from taper shape");
				const RECT oldBounds = stroke.currentL0Rect;
				stroke.predictedPoints.clear(); stroke.logicalInputTime += 0.0275;
				rebuild(stroke);
				RECT dirty = oldBounds; UnionRectInPlace(dirty, stroke.currentL0Rect);
				check(dirty.left <= oldBounds.left && dirty.right >= oldBounds.right &&
					dirty.top <= stroke.currentL0Rect.top && dirty.bottom >= stroke.currentL0Rect.bottom,
					"old prediction and newly wider L0 both belong to dirty union");
				check(stroke.l0DrawPoints.front().r == original[10].r && samePoints(stroke.realPoints, original), "compressed frontier never rewrites shared L1 anchor");
			}
			{
				ActiveStroke stopped(10, 500, StrokeWidthMode::Fixed);
				stopped.realPoints = { {100,100,5,0}, {140,100,5,0.04f} };
				stopped.lastMovementInputTime = stopped.logicalInputTime = 0.04;
				rebuild(stopped);
				stopped.logicalInputTime += 0.0275; rebuild(stopped);
				const double before = *stopped.liveTipLength;
				stopped.realPoints.push_back({180,100,5,0.04f});
				stopped.logicalInputTime += 0.001; rebuild(stopped);
				check(*stopped.liveTipLength <= before && safeContour(stopped.l0DrawPoints, true), "synthetic catchup cannot lengthen a retiring taper");
				stopped.logicalInputTime = 0.095; rebuild(stopped);
				check(*stopped.liveTipLength == 0 && stopped.l0DrawPoints.back().r == 5, "dwell finishes at normal body width");
				ActiveStroke other(10, 500, StrokeWidthMode::Fixed);
				other.realPoints = { {100,100,5,0}, {140,100,5,0.04f} };
				other.lastMovementInputTime = other.logicalInputTime = 0.04; rebuild(other);
				check(close(other.l0DrawPoints.back().r, 1.5) && *stopped.liveTipLength == 0, "simultaneous strokes keep independent taper caches");
				stopped.lastMovementInputTime = stopped.logicalInputTime = 0.12;
				stopped.realPoints.push_back({220,100,5,0.10f});
				stopped.realPoints.push_back({260,100,5,0.12f}); rebuild(stopped);
				check(*stopped.liveTipLength > 0 && close(stopped.l0DrawPoints.back().r, 1.5), "new real movement releases the old zero-length cap");
				stopped.Reset(10, 500, StrokeWidthMode::Fixed);
				check(!stopped.liveTipLength && stopped.liveTipDisplayTime == 0 && stopped.liveTipMovementTime == 0, "pooled Reset clears transient taper state");
			}
			// 物理 Up、延迟处理与 Stored 共用配方，不能被更晚的帧继续养粗。
			for (const double upAge : { 0.0, 0.015, 0.055, 1.0 })
			{
				ActiveStroke stroke(10, 500, StrokeWidthMode::Fixed);
				stroke.realPoints = { {100,100,5,0}, {110,100,5,0.01f}, {120,100,5,0.02f}, {140,100,5,0.04f} };
				stroke.lastMovementInputTime = stroke.logicalInputTime = 0.04;
				const double upTime = 0.04 + upAge;
				stroke.logicalInputTime = upTime + 2; rebuild(stroke); // 故意先计算晚于物理 Up 的 live cache。
				LockPenTerminalState(stroke, upTime, {140,100}, {140,100});
				std::vector<InkPoint> completed;
				BuildCompletedPenTail(stroke, 0.055, completed);
				check(upAge >= 0.055 ? completed.back().r == 5 : completed.back().r < 5,
					"late live cache cannot contaminate earlier physical Up");
				rebuild(stroke);
				check(samePoints(completed, stroke.l0DrawPoints), "locked active and completed share identical recipe");
				stroke.logicalInputTime += 100;
				std::vector<InkPoint> later; BuildCompletedPenTail(stroke, 0.055, later);
				check(samePoints(completed, later), "delayed completion does not age physical Up");
				const auto stored = FinalizeStoredStroke(stroke, {}, 0.055, later);
				bool sameStored = stored && stored->Points().size() == completed.size();
				if (sameStored) for (size_t i = 0; i < completed.size(); ++i)
					sameStored &= close(stored->Points()[i].width, completed[i].r * 2);
				check(sameStored, "Stored stroke persists exactly completed widths without prediction");
				ClearPenTerminalState(stroke);
				stroke.lastMovementInputTime = stroke.logicalInputTime;
				rebuild(stroke);
				check(stroke.l0DrawPoints.back().r < 5, "successful reconnect restores live aging epoch");
			}
			{
				ActiveStroke sameTime(10, 500, StrokeWidthMode::Fixed);
				sameTime.lastMovementInputTime = 0.04; sameTime.logicalInputTime = 0.0675;
				sameTime.realPoints = { {100,100,5,0}, {120,100,5,0.04f} };
				rebuild(sameTime);
				const double oldLength = *sameTime.liveTipLength;
				LockPenTerminalState(sameTime, 0.0675, {120,100}, {120,100});
				ClearPenTerminalState(sameTime);
				check(!sameTime.liveTipLength, "successful reconnect clears cap even with identical real timestamp");
				sameTime.realPoints.push_back({160,100,5,0.04f}); rebuild(sameTime);
				check(*sameTime.liveTipLength > oldLength && close(sameTime.l0DrawPoints.back().r, 1.5),
					"same-time resumed geometry can develop a new length-constrained tip");
			}
			for (const auto mode : { StrokeWidthMode::HardwarePressure, StrokeWidthMode::Fixed })
			{
				ActiveStroke stroke(10, 500, mode);
				stroke.realPoints = { {100,100,5,0}, {140,100,5,0.04f} };
				stroke.lastMovementInputTime = stroke.logicalInputTime = 0.04;
				rebuild(stroke, 0);
				check(samePoints(stroke.realPoints, stroke.l0DrawPoints), "zero-duration taper keeps the original widths");
				std::vector<InkPoint> tail; BuildCompletedPenTail(stroke, 0, tail);
				check(samePoints(stroke.realPoints, tail), "disabled completed geometry stays unchanged");
			}
			// 同一匀速直角轨迹重放四种笔身；末尾 55ms 内含六段等长线段，足以完全展开笔锋。
			struct WidthCase { StrokeWidthMode mode; float pressure; bool varied; };
			const WidthCase widthCases[] = {
				{ StrokeWidthMode::HardwarePressure, 0.10f, false },
				{ StrokeWidthMode::HardwarePressure, 0.80f, false },
				{ StrokeWidthMode::HardwarePressure, 0.10f, true },
				{ StrokeWidthMode::SimulatedPressure, 0.10f, false }
			};
			for (const auto test : widthCases)
			{
				ActiveStroke stroke(10, 500, test.mode);
				for (int i = 0; i <= 68; ++i)
				{
					auto& result = stroke.modeledResults.emplace_back();
					result.position = ink::stroke_model::Vec2(100.f + 8 * (std::min)(i, 64),
						100.f + 8 * (std::max)(0, i - 64));
					result.time = ink::stroke_model::Time(i * 0.008);
					result.pressure = test.varied && i >= 48 && i <= 64 ? 0.80f : test.pressure;
					stroke.logicalInputTime = stroke.lastMovementInputTime = result.time.Value();
					AppendNewModeledPoints(stroke, 1000.f);
					if (i == 0)
					{
						rebuild(stroke);
						check(samePoints(stroke.l0DrawPoints, stroke.realPoints), "a single pressure dot keeps its local width");
					}
				}
				const auto body = stroke.realPoints;
				if (test.varied)
					check(body[64].r > body.front().r && body.back().r < body[64].r,
						"limited pressure width follows light-heavy-light at constant speed");
				const bool hardware = test.mode == StrokeWidthMode::HardwarePressure;
				rebuild(stroke);
				const auto moving = stroke.l0DrawPoints;
				bool matchesCurve = moving.size() == body.size();
				for (size_t i = 0; matchesCurve && i < body.size(); ++i)
				{
					const double u = i <= 62 ? 0.0 : double(i - 62) / 6.0;
					const double scale = 1.0 - (hardware ? 0.35 : 0.7) * u * u * (3.0 - 2.0 * u);
					matchesCurve = close(moving[i].r, body[i].r * scale) &&
						moving[i].x == body[i].x && moving[i].y == body[i].y;
				}
				check(matchesCurve && safeContour(moving, false), "each local radius follows its width-mode taper through the corner");
				if (hardware && !test.varied)
				{
					const bool light = test.pressure == 0.10f;
					check(close(body.back().r * 2, light ? 3.2 : 11.6) &&
						close(moving.back().r * 2, light ? 2.08 : 7.54),
						"fully extended hardware tip retains 65 percent of settled pressure width");
				}
				rebuild(stroke);
				check(samePoints(stroke.l0DrawPoints, moving) && samePoints(stroke.realPoints, body),
					"repeated L0 rebuild neither compounds taper nor overwrites pressure or speed widths");
				for (const double age : {0.0, 0.080})
				{
					LockPenTerminalState(stroke, stroke.lastMovementInputTime + age,
						{body.back().x, body.back().y}, {body.back().x, body.back().y});
					rebuild(stroke);
					check(samePoints(stroke.l0DrawPoints, age == 0.0 ? moving : body),
						"fast lift keeps moving geometry and settled lift restores every local width");
					std::vector<InkPoint> completed;
					const auto stored = FinalizeStoredStroke(stroke, {}, 0.055, completed);
					check(stored && samePoints(completed, stroke.l0DrawPoints) && storedMatches(*stored, {}, completed),
						"physical lift stores exactly the final live positions and widths");
					ClearPenTerminalState(stroke);
				}
				stroke.liveTaperEnabled = false;
				rebuild(stroke);
				std::vector<InkPoint> completed;
				BuildCompletedPenTail(stroke, 0.055, completed);
				check(samePoints(body, stroke.l0DrawPoints) && samePoints(body, completed),
					"device taper disabled keeps pressure-only or speed-only geometry through completion");
			}
			{
				ActiveStroke marker(50, 500, StrokeWidthMode::Fixed, true);
				marker.realPoints = { {100,100,25,0}, {140,100,25,0.04f} };
				rebuild(marker);
				check(samePoints(marker.realPoints, marker.l0DrawPoints) && !marker.l0HighlighterGeometry.primitives.empty(), "highlighter retains its rectangle path");
			}
			{
				// C2.4 抬笔收尾：真实 modeler 回放“运动中抬笔”。抬笔点只发 Move，续写到抬笔点处截断，不钉到抬笔点。
				using namespace ink::stroke_model;
				const auto config = CreateStrokeModelConfiguration(96);
				const double frame = 1.0 / config.timingProfile.target_fps;
				struct TerminalRun
				{
					ActiveStroke stroke{ 3.0f, 100.0f, StrokeWidthMode::Fixed };
					DirectX::XMFLOAT2 up = {};
					PenTerminalResult result;
					size_t beforeTerminal = 0, afterMove = 0;
					double lastModelTime = 0;
				};
				// radius<=0 画直线；dwell>0 时先在终点停住再抬笔。
				const auto run = [&](TerminalRun& out, float radius, float speed, bool terminalHelper, double dwell,
					InkPredictionMode prediction = InkPredictionMode::Disabled)
				{
					ActiveStroke& stroke = out.stroke;
					stroke.Reset(3, config.expectedSpeed, StrokeWidthMode::Fixed, false);
					stroke.useDisplayTime = true;
					stroke.predictionMode = prediction;
					check(stroke.modeler.Reset(config.modelParams).ok(), "terminal model reset");
					const double length = radius > 0 ? 2.0 * radius : 400.0;
					const int steps = std::max(8, int(length / speed * 120));
					double lastModelTime = -0.001, time = 0;
					DirectX::XMFLOAT2 position{};
					for (int i = 0; i <= steps; ++i)
					{
						time = i / 120.0;
						const double travelled = speed * time;
						position = radius > 0
							? DirectX::XMFLOAT2{ float(1200 + radius * std::sin(travelled / radius)), float(1200 - radius * std::cos(travelled / radius)) }
							: DirectX::XMFLOAT2{ float(1000 + travelled), 1200.0f };
						stroke.logicalInputTime = stroke.lastMovementInputTime = time;
						RecordPenTailRawInput(stroke, position, time);
						const double modelTime = i ? ResolvePenModelInputTime(stroke, time, lastModelTime, config.timingProfile) : time;
						lastModelTime = modelTime;
						check(stroke.modeler.Update(Input{ .event_type = i ? Input::EventType::kMove : Input::EventType::kDown,
							.position = { position.x, position.y }, .time = Time(modelTime), .pressure = 1, .tilt = 1.5707963f, .orientation = 0 },
							stroke.modeledResults).ok(), "terminal fixture move");
						AppendNewModeledPoints(stroke, speed);
					}
					for (int i = 1; i <= int(dwell * 120); ++i)
					{
						stroke.logicalInputTime = time + i / 120.0;
						BeginEndpointAdmission(stroke, position);
						lastModelTime = ResolvePenModelInputTime(stroke, stroke.logicalInputTime, lastModelTime, config.timingProfile);
						stroke.modelScratch.clear();
						check(stroke.modeler.Update(Input{ .event_type = Input::EventType::kMove, .position = { position.x, position.y },
							.time = Time(lastModelTime), .pressure = 1, .tilt = 1.5707963f, .orientation = 0 }, stroke.modelScratch).ok(), "terminal fixture dwell");
						AppendEndpointBoundedModeledPoints(stroke, stroke.modelScratch, -1, time, false);
					}
					out.up = position;
					out.beforeTerminal = stroke.realPoints.size();
					stroke.logicalInputTime = time + dwell + 0.004;
					LockPenTerminalState(stroke, stroke.logicalInputTime, position, position);
					RecordPenTailRawInput(stroke, position, stroke.logicalInputTime);
					lastModelTime = ResolvePenModelInputTime(stroke, stroke.logicalInputTime, lastModelTime, config.timingProfile);
					const Input upMove{ .event_type = Input::EventType::kMove, .position = { position.x, position.y },
						.time = Time(lastModelTime), .pressure = 1, .tilt = 1.5707963f, .orientation = 0 };
					stroke.modelScratch.clear();
					check(stroke.modeler.Update(upMove, stroke.modelScratch).ok(), "terminal fixture up-position move");
					// terminalHelper=false 只喂抬笔点的 Move、不做收尾，作为“modeler 状态未被收尾改动”的对照。
					if (terminalHelper)
						out.result = AppendPenTerminalMovePoints(stroke, stroke.modelScratch, position, upMove, -1.0f, frame, 1.0f);
					out.afterMove = stroke.realPoints.size();
					out.lastModelTime = lastModelTime;
				};
				const auto endGap = [](const TerminalRun& value)
				{
					const auto& last = value.stroke.realPoints.back();
					return std::hypot(last.x - value.up.x, last.y - value.up.y);
				};
				// 末段相邻线段的最大转角（弧度）：硬接折线会在这里出现接近 90 度的角。
				const auto maxTailTurn = [](const TerminalRun& value)
				{
					const auto& points = value.stroke.realPoints;
					double worst = 0;
					for (size_t i = std::max<size_t>(value.beforeTerminal, 2); i < points.size(); ++i)
					{
						const double ax = points[i - 1].x - points[i - 2].x, ay = points[i - 1].y - points[i - 2].y;
						const double bx = points[i].x - points[i - 1].x, by = points[i].y - points[i - 1].y;
						if (std::hypot(ax, ay) < 0.02 || std::hypot(bx, by) < 0.02) continue;
						worst = std::max(worst, std::abs(std::atan2(ax * by - ay * bx, ax * bx + ay * by)));
					}
					return worst;
				};
				for (const InkPredictionMode prediction : { InkPredictionMode::Disabled, InkPredictionMode::Kalman })
				for (const auto [radius, speed] : { std::pair{150.0f, 1000.0f}, std::pair{80.0f, 1500.0f}, std::pair{40.0f, 600.0f}, std::pair{300.0f, 3000.0f} })
				{
					TerminalRun arc;
					run(arc, radius, speed, true, 0, prediction);
					check(arc.result.decision == PenTerminalDecision::Continued && !arc.result.endpointPinned, "moving lift continues instead of pinning");
					check(arc.stroke.terminalDecision == PenTerminalDecision::Continued && !arc.stroke.terminalContinuation.empty(),
						"continuation is buffered");
					check(arc.afterMove == arc.stroke.realPoints.size() && !arc.stroke.terminalContinuationFirstPoint,
						"continuation stays out of realPoints until the stroke is known to end");
					const float laggingGap = endGap(arc);
					CommitPenTerminalContinuation(arc.stroke);
					check(arc.stroke.terminalContinuation.empty() && arc.stroke.terminalContinuationFirstPoint &&
						*arc.stroke.terminalContinuationFirstPoint == arc.afterMove && arc.stroke.realPoints.size() > arc.afterMove,
						"commit appends the continuation exactly once");
					const size_t committed = arc.stroke.realPoints.size();
					CommitPenTerminalContinuation(arc.stroke);
					check(arc.stroke.realPoints.size() == committed, "second commit is a no-op");
					const float gap = endGap(arc);
					// 追赶曲线精确到达抬笔点；预测给出的追赶段允许差一两像素。
					check(laggingGap > 5.0f && gap < (prediction == InkPredictionMode::Disabled ? 0.01f : 2.0f),
						"continuation reaches the lift point from the lagging tip");
					check(std::abs(gap - arc.stroke.terminalContinuationEndGap) < 0.01f, "diagnostic end gap matches geometry");
					check(maxTailTurn(arc) < 0.35, "continued tail has no pinned fold");
					bool ordered = true;
					for (size_t i = arc.beforeTerminal; i < arc.stroke.realPoints.size(); ++i)
						ordered &= std::isfinite(arc.stroke.realPoints[i].x) && arc.stroke.realPoints[i].r == arc.stroke.realPoints[arc.beforeTerminal - 1].r &&
							arc.stroke.realPoints[i].time <= float(arc.stroke.lastMovementInputTime) + 1e-6f;
					check(ordered, "continued points keep width and stay inside the last movement time");
					std::fprintf(stderr, "[Draw3PenTerminal] prediction=%d radius=%.0f speed=%.0f lag=%.2f end_gap=%.3f from_prediction=%u est_speed=%.1f max_turn=%.3f points=%zu\n",
						int(prediction), radius, speed, laggingGap, gap, arc.stroke.terminalContinuationFrames, arc.stroke.terminalContinuationSpeed,
						maxTailTurn(arc), arc.stroke.realPoints.size() - arc.afterMove);
				}
				for (const auto [prediction, dwell] : { std::pair{InkPredictionMode::Kalman, 0.0}, std::pair{InkPredictionMode::Disabled, 0.0},
					std::pair{InkPredictionMode::Disabled, 0.05} })
				{
					// 收尾前后 modeler 状态必须相同（采用预测、追赶曲线、停住后原地收敛三条路）：
					// 之后喂同一个真实 Move（即断触接续），输出与“只喂了抬笔点 Move”的对照逐点一致。
					TerminalRun finished, reference;
					run(finished, 80, 1500, true, dwell, prediction);
					run(reference, 80, 1500, false, dwell, prediction);
					check(finished.result.decision == (dwell > 0 ? PenTerminalDecision::Settled : PenTerminalDecision::Continued),
						"terminal fixture takes the intended path");
					std::vector<Result> a, b;
					const Input next{ .event_type = Input::EventType::kMove, .position = { finished.up.x + 9, finished.up.y + 4 },
						.time = Time(finished.lastModelTime + 0.02), .pressure = 1, .tilt = 1.5707963f, .orientation = 0 };
					const bool both = finished.stroke.modeler.Update(next, a).ok() && reference.stroke.modeler.Update(next, b).ok();
					bool identical = both && a.size() == b.size() && !a.empty();
					for (size_t i = 0; identical && i < a.size(); ++i)
						identical = a[i].position.x == b[i].position.x && a[i].position.y == b[i].position.y && a[i].time.Value() == b[i].time.Value() &&
							a[i].velocity.x == b[i].velocity.x && a[i].velocity.y == b[i].velocity.y;
					check(identical, "terminal handling leaves the modeler exactly as the up-position move left it");
					if (dwell > 0) continue;
					// 被接续：清终态即丢弃缓冲，续写段不残留。
					check(!finished.stroke.terminalContinuation.empty(), "moving lift buffers a continuation before reconnect");
					ClearPenTerminalState(finished.stroke);
					check(finished.stroke.terminalContinuation.empty() && finished.stroke.terminalDecision == PenTerminalDecision::None &&
						finished.stroke.realPoints.size() == finished.afterMove, "reconnect discards the buffered continuation");
				}
				{
					TerminalRun line;
					run(line, 0, 1200, true, 0);
					CommitPenTerminalContinuation(line.stroke);
					bool straight = true;
					for (size_t i = line.beforeTerminal; i < line.stroke.realPoints.size(); ++i)
						straight &= std::abs(line.stroke.realPoints[i].y - 1200.0f) < 0.01f && line.stroke.realPoints[i].x <= line.up.x + 0.01f;
					check(line.result.decision == PenTerminalDecision::Continued && straight && endGap(line) < 0.01f,
						"straight lift ends on the lift point without overshoot");
				}
				{
					// 停住后抬笔沿用门禁，末点精确等于真实抬笔点；慢速抬笔走追赶曲线，同样落在抬笔点。
					TerminalRun settled, slow, gap;
					run(settled, 150, 1000, true, 0.3);
					CommitPenTerminalContinuation(settled.stroke);
					check(settled.result.decision == PenTerminalDecision::Settled && settled.stroke.terminalContinuation.empty() &&
						settled.stroke.realPoints.back().x == settled.up.x && settled.stroke.realPoints.back().y == settled.up.y,
						"lift after a stop keeps the pinned endpoint");
					run(slow, 40, 30, true, 0);
					CommitPenTerminalContinuation(slow.stroke);
					check(slow.result.decision == PenTerminalDecision::Continued && endGap(slow) < 0.01f && maxTailTurn(slow) < 0.35,
						"slow lift reaches the lift point smoothly");
					for (const InkPredictionMode prediction : { InkPredictionMode::Disabled, InkPredictionMode::Kalman })
					{
						// 抬笔前最后一段只是一两像素的反向抖动：方向按更长的时间窗取，笔迹仍要走到抬笔点附近，不能停在半路。
						TerminalRun jitter;
						run(jitter, 0, 900, true, 0, prediction);
						ActiveStroke& stroke = jitter.stroke;
						ClearPenTerminalState(stroke);
						stroke.realPoints.resize(jitter.afterMove);
						const DirectX::XMFLOAT2 bounced{ jitter.up.x - 1.2f, jitter.up.y - 1.4f };
						const double time = stroke.logicalInputTime + 0.004;
						stroke.logicalInputTime = stroke.lastMovementInputTime = time;
						LockPenTerminalState(stroke, time, jitter.up, bounced);
						RecordPenTailRawInput(stroke, bounced, time);
						const Input upMove{ .event_type = Input::EventType::kMove, .position = { bounced.x, bounced.y },
							.time = Time(jitter.lastModelTime + 0.004), .pressure = 1, .tilt = 1.5707963f, .orientation = 0 };
						stroke.modelScratch.clear();
						check(stroke.modeler.Update(upMove, stroke.modelScratch).ok(), "terminal fixture jitter up-position move");
						const float before = std::hypot(stroke.realPoints.back().x - bounced.x, stroke.realPoints.back().y - bounced.y);
						(void)AppendPenTerminalMovePoints(stroke, stroke.modelScratch, bounced, upMove, -1.0f, frame, 1.0f);
						CommitPenTerminalContinuation(stroke);
						jitter.up = bounced;
						check(before > 5.0f && endGap(jitter) < 2.0f, "a jittery last segment does not leave the stroke short of the lift point");
					}
					{
						// 抬笔回跳：笔尖已基本到位，抬笔点在身后一两像素处，不掉头去追。
						TerminalRun bounce;
						run(bounce, 0, 30, true, 0);
						ActiveStroke& stroke = bounce.stroke;
						ClearPenTerminalState(stroke);
						stroke.realPoints.resize(bounce.afterMove);
						const size_t count = stroke.realPoints.size();
						const DirectX::XMFLOAT2 behind{ stroke.realPoints.back().x - 2.0f, stroke.realPoints.back().y };
						const double time = stroke.logicalInputTime + 0.004;
						LockPenTerminalState(stroke, time, bounce.up, behind);
						RecordPenTailRawInput(stroke, behind, time);
						const Input upMove{ .event_type = Input::EventType::kMove, .position = { behind.x, behind.y },
							.time = Time(bounce.lastModelTime + 0.004), .pressure = 1, .tilt = 1.5707963f, .orientation = 0 };
						const auto result = AppendPenTerminalMovePoints(stroke, {}, behind, upMove, -1.0f, frame, 1.0f);
						CommitPenTerminalContinuation(stroke);
						check(result.decision == PenTerminalDecision::Continued && stroke.realPoints.size() == count,
							"a small backward lift bounce is not chased");
					}
					{
						// 报点间隙触发了停笔判定，随后抬笔点在远处：按运动中抬笔处理，不能钉出一条长直线。
						run(gap, 150, 3000, true, 0);
						TerminalRun& value = gap;
						ActiveStroke& stroke = value.stroke;
						ClearPenTerminalState(stroke);
						stroke.realPoints.resize(value.afterMove);
						BeginEndpointAdmission(stroke, value.up);
						const DirectX::XMFLOAT2 farUp{ value.up.x + 120.0f, value.up.y + 90.0f };
						const double time = stroke.logicalInputTime + 0.025;
						stroke.logicalInputTime = stroke.lastMovementInputTime = time;
						LockPenTerminalState(stroke, time, value.up, farUp);
						RecordPenTailRawInput(stroke, farUp, time);
						const Input upMove{ .event_type = Input::EventType::kMove, .position = { farUp.x, farUp.y },
							.time = Time(value.lastModelTime + 0.025), .pressure = 1, .tilt = 1.5707963f, .orientation = 0 };
						stroke.modelScratch.clear();
						check(stroke.modeler.Update(upMove, stroke.modelScratch).ok(), "terminal fixture far up-position move");
						value.beforeTerminal = stroke.realPoints.size();
						const auto result = AppendPenTerminalMovePoints(stroke, stroke.modelScratch, farUp, upMove, -1.0f, frame, 1.0f);
						CommitPenTerminalContinuation(stroke);
						value.up = farUp;
						check(result.decision == PenTerminalDecision::Continued && !stroke.endpointAdmission.active &&
							endGap(value) < 0.01f && maxTailTurn(value) < 0.6,
							"lift far from a stale stop point is treated as a moving lift");
					}
				}
			}
			// 实际像素尺度弧线：覆盖立即 Up 和停顿 Up，观察拒绝原因，不把回退当成视觉通过。
			for (float radius : {30.0f, 300.0f, 1000.0f})
				for (double duration : {0.15, 0.6, 2.0})
					for (double dwell : {0.0, 0.2})
					{
						using namespace ink::stroke_model;
						const auto config = CreateStrokeModelConfiguration(96);
						ActiveStroke stroke(3, config.expectedSpeed, StrokeWidthMode::Fixed);
						stroke.useDisplayTime = true;
						check(stroke.modeler.Reset(config.modelParams).ok(), "arc model reset");
						const int steps = std::max(2, int(duration * 120));
						DirectX::XMFLOAT2 endpoint{};
						double lastModelTime = -0.001;
						for (int i = 0; i <= steps; ++i) {
							const double time = duration * i / steps;
							const double angle = 2.0 * i / steps;
							endpoint = {float(1200+radius*std::sin(angle)), float(1200-radius*std::cos(angle))};
							stroke.logicalInputTime = stroke.lastMovementInputTime = time;
							RecordPenTailRawInput(stroke, endpoint, time);
							const double modelTime = i ? ResolvePenModelInputTime(stroke,time,lastModelTime,config.timingProfile) : time;
							lastModelTime = modelTime;
							check(stroke.modeler.Update(Input{.event_type=i ? Input::EventType::kMove : Input::EventType::kDown,
								.position={endpoint.x,endpoint.y},.time=Time(modelTime),.pressure=1,.tilt=1.5707963f,.orientation=0},stroke.modeledResults).ok(), "arc actual move");
							AppendNewModeledPoints(stroke, float(2*radius/duration));
						}
						// 停顿走相同 endpoint admission，合成静止点不进入 raw 缓存。
						for (int i = 1; i <= int(dwell * 120); ++i) {
							stroke.logicalInputTime = duration + i/120.0;
							BeginEndpointAdmission(stroke,endpoint);
							lastModelTime = ResolvePenModelInputTime(stroke,stroke.logicalInputTime,lastModelTime,config.timingProfile);
							stroke.modelScratch.clear();
							check(stroke.modeler.Update(Input{.event_type=Input::EventType::kMove,.position={endpoint.x,endpoint.y},
								.time=Time(lastModelTime),.pressure=1,.tilt=1.5707963f,.orientation=0},stroke.modelScratch).ok(),"arc actual dwell");
							AppendEndpointBoundedModeledPoints(stroke,stroke.modelScratch,-1,duration,false);
						}
						stroke.logicalInputTime = duration+dwell+0.0001;
						LockPenTerminalState(stroke,stroke.logicalInputTime,endpoint,endpoint);
						RecordPenTailRawInput(stroke,endpoint,stroke.logicalInputTime);
						lastModelTime = ResolvePenModelInputTime(stroke,stroke.logicalInputTime,lastModelTime,config.timingProfile);
						stroke.modelScratch.clear();
						check(stroke.modeler.Update(Input{.event_type=Input::EventType::kUp,.position={endpoint.x,endpoint.y},
							.time=Time(lastModelTime),.pressure=1,.tilt=1.5707963f,.orientation=0},stroke.modelScratch).ok(),"arc actual up");
						BeginEndpointAdmission(stroke,endpoint);
						AppendEndpointBoundedModeledPoints(stroke,stroke.modelScratch,-1,duration,true);
						const auto original = stroke.realPoints;
						std::vector<InkPoint> completed, arcBaseline;
						const auto unfittedArc = finalizeBaseline(stroke,{},0,arcBaseline);
						const auto stored = FinalizeStoredStroke(stroke,{},0,completed);
						check(unfittedArc && stored && storedMatches(*stored,{},completed), "arc publishes exact normal stored geometry/style");
						check(stored && (kDebugCompletedTailVisibility || !stored->DebugTailSegmentStart()), "normal arc has no debug metadata");
						const bool arcRepaired = geometryChanged(completed,arcBaseline);
						check(stored && samePoints(original,stroke.realPoints), "arc finalization preserves active geometry");
						check(!completed.empty() && completed.back().x==endpoint.x && completed.back().y==endpoint.y, "arc true endpoint retained");
						if (radius == 300 && duration == .15 && dwell == 0)
						{
							struct QuietDiagnostics {
								bool previous = gTailDiagnosticIoEnabled;
								QuietDiagnostics() { gTailDiagnosticIoEnabled = false; }
								~QuietDiagnostics() { gTailDiagnosticIoEnabled = previous; }
							} quiet;
							LARGE_INTEGER frequency{}; QueryPerformanceFrequency(&frequency);
							for (size_t prefix : {size_t(0),size_t(1000)})
							{
								// 同一真实 Modeler 弧线追加稳定长前缀，计入完成复制及前缀相交检查。
								if (prefix) {
									std::vector<InkPoint> prefixed; prefixed.reserve(prefix+original.size());
									for (size_t i=0;i<prefix;++i) prefixed.push_back({original.front().x-float(prefix-i),original.front().y,
										original.front().r,original.front().time});
									prefixed.insert(prefixed.end(),original.begin(),original.end());
									stroke.realPoints.swap(prefixed);
									for (size_t i=0;i<stroke.tailModelBoundaryCount;++i) stroke.tailModelBoundaries[i].firstPoint += prefix;
									for (size_t i=0;i<stroke.tailRawCount;++i) stroke.tailRawSamples[i].firstPoint += prefix;
								}
								stroke.hasCommittedGeometry = true;
								stroke.committedIndex = prefix+original.size()/2;
								StoredInkStyle benchmarkStyle;
								benchmarkStyle.fallbackRgb = 0x2468ac; benchmarkStyle.opacity = .6f;
								std::vector<InkPoint> baseline, expected;
								const auto baselineStored = finalizeBaseline(stroke,benchmarkStyle,.055,baseline);
								const auto expectedStored = FinalizeStoredStroke(stroke,benchmarkStyle,.055,expected);
								check(baselineStored && expectedStored && samePoints(expected,baseline),
									"completion leaves the modeled arc unchanged (C2.4)");
								check(expectedStored && storedMatches(*expectedStored,benchmarkStyle,expected) &&
									expected.back().x == endpoint.x && expected.back().y == endpoint.y,
									"benchmark keeps true Up and exact normal stored style");
								const size_t protectedCount = stroke.tailModelBoundaries[0].firstPoint;
								check(expected.size() >= protectedCount && samePoints(
									std::span<const InkPoint>(expected).first(protectedCount),std::span<const InkPoint>(stroke.realPoints).first(protectedCount)),
									"benchmark protected prefix remains exact");
								check(safeContour(expected,false), "benchmark repaired taper is capsule safe");
								std::array<double,30> milliseconds{};
								for (int round=-3;round<30;++round) {
									LARGE_INTEGER before{},after{}; QueryPerformanceCounter(&before);
									const auto measured = FinalizeStoredStroke(stroke,benchmarkStyle,.055,completed);
									QueryPerformanceCounter(&after);
									// 比较在计时外：确保每轮发布的是已证实修正的结果，而非只检查关闭的反色标记。
									check(measured && samePoints(completed,expected) && storedMatches(*measured,benchmarkStyle,expected),
										"complete benchmark publishes exact repaired geometry/style");
									check(measured && !measured->DebugTailSegmentStart(),
										"benchmark completion has no debug marker");
									if (round>=0) milliseconds[round]=1000.0*double(after.QuadPart-before.QuadPart)/frequency.QuadPart;
								}
								std::sort(milliseconds.begin(),milliseconds.end());
								std::fprintf(stderr,"[Draw3TailCompleteBenchmark] prefix=%zu rounds=30 median_ms=%.6f p95_ms=%.6f input=%zu output=%zu diagnostics_io=off\n",
									prefix,(milliseconds[14]+milliseconds[15])*.5,milliseconds[28],stroke.realPoints.size(),completed.size());
							}
						}
						std::fprintf(stderr,"[Draw3TailArc] radius=%.0f duration=%.2f dwell=%.1f points=%zu raw=%zu repaired=%d\n",
							radius,duration,dwell,original.size(),stroke.tailRawCount,arcRepaired);
					}
			int modelCases = 0;
			int baselineCases = 0;
			int resumeCases = 0;
			double maximumSettleAge = 0;
			size_t maximumOutputs = 0;
			for (const auto profileId : { StrokeTimingProfileId::Fps30, StrokeTimingProfileId::Fps60,
				StrokeTimingProfileId::Fps120, StrokeTimingProfileId::Fps240 })
				for (const auto prediction : { InkPredictionMode::Disabled, InkPredictionMode::StrokeEnd, InkPredictionMode::Kalman })
					for (const float speed : { 25.0f, 500.0f, 1500.0f })
						for (const auto mode : { StrokeWidthMode::Fixed, StrokeWidthMode::SimulatedPressure,
							StrokeWidthMode::HardwarePressure })
						{
							++modelCases;
							if (mode != StrokeWidthMode::HardwarePressure) ++baselineCases;
							auto config = CreateStrokeModelConfiguration(96, profileId);
							const auto& profile = config.timingProfile;
							const double frame = 1.0 / profile.target_fps;
							ApplyPredictionMode(config.modelParams, config.kalmanPredictorParams, prediction);
							const float diameter = speed < 100 ? 3.25f : speed < 1000 ? 6.0f : 16.0f;
							ActiveStroke stroke(diameter, config.expectedSpeed, mode);
							stroke.useDisplayTime = true;
							check(stroke.modeler.Reset(config.modelParams).ok(), "real model Reset");
							double modelTime = 0;
							DirectX::XMFLOAT2 endpoint{100,100};
							const auto update = [&](ink::stroke_model::Input::EventType event, double time,
								std::vector<ink::stroke_model::Result>& output)
							{
								const ink::stroke_model::Input input{ .event_type = event,
									.position = ink::stroke_model::Vec2(endpoint.x,endpoint.y), .time = ink::stroke_model::Time(time),
									.pressure = 1, .tilt = 1.57079632679f, .orientation = 0 };
								const size_t before = output.size();
								const bool ok = stroke.modeler.Update(input, output).ok();
								maximumOutputs = std::max(maximumOutputs, output.size() - before);
								check(ok && output.size() - before <= static_cast<size_t>(profile.max_outputs_per_call), "real model bounded output budget");
								return ok;
							};
							update(ink::stroke_model::Input::EventType::kDown, 0, stroke.modeledResults);
							AppendNewModeledPoints(stroke);
							for (int i = 1; i <= 24; ++i)
							{
								modelTime = i / 120.0;
								endpoint.x = 100 + speed * static_cast<float>(modelTime);
								RecordPenMovementInterval(stroke, modelTime - stroke.lastMovementInputTime); // 与生产真实移动分支一致。
								stroke.logicalInputTime = stroke.lastMovementInputTime = modelTime;
								update(ink::stroke_model::Input::EventType::kMove, modelTime, stroke.modeledResults);
								AppendNewModeledPoints(stroke, speed);
								stroke.predictedResults.clear();
								if (prediction != InkPredictionMode::Disabled) check(stroke.modeler.Predict(stroke.predictedResults).ok(), "real moving prediction");
								RebuildPredictedPoints(stroke); rebuild(stroke); UpdateIdleFreezeState(stroke, true, false, 0.055);
							}
							const double stopTime = stroke.lastMovementInputTime;
							double settleAge = -1;
							double previousLength = *stroke.liveTipLength;
							float previousScale = 0;
							float previousDistance = std::hypot(stroke.realPoints.back().x - endpoint.x, stroke.realPoints.back().y - endpoint.y);
							size_t frozenPoints = 0;
							for (int i = 1; i <= static_cast<int>(10 * profile.target_fps); ++i)
							{
								stroke.logicalInputTime = stopTime + i * frame;
								if (!stroke.idleFrozen && ShouldStartEndpointSettling(stroke.logicalInputTime - stopTime, frame,
									ResolveEndpointSettlingHoldSeconds(stroke, frame)))
								{
									BeginPenSettlingPreview(stroke, endpoint, modelTime, frame);
									bool settled = IsModeledTipSettled(LatestModeledTip(stroke), endpoint, frame);
									stroke.modelScratch.clear();
									if (!settled)
									{
										stroke.settlingPreview.modelTime = stroke.logicalInputTime;
										update(ink::stroke_model::Input::EventType::kMove, stroke.settlingPreview.modelTime, stroke.modelScratch);
									}
									AppendEndpointBoundedModeledPoints(stroke, stroke.modelScratch, -1, stopTime, settled);
									settled = IsModeledTipSettled(LatestModeledTip(stroke), endpoint, frame);
									if (settled && settleAge < 0) settleAge = i * frame;
									const auto& tip = stroke.settlingPreview.points.empty() ? stroke.realPoints.back() : stroke.settlingPreview.points.back();
									const float distance = std::hypot(tip.x - endpoint.x, tip.y - endpoint.y);
									check(distance <= previousDistance + 0.0001f && tip.x <= endpoint.x + 0.05f, "catchup endpoint is monotone and never crosses raw plane");
									previousDistance = distance;
								}
								stroke.predictedResults.clear();
								// 与生产一致：保持期与收敛期都保留预测，钉住后才不预测；收敛期预测经门禁过滤。
								if (prediction != InkPredictionMode::Disabled &&
									(!stroke.endpointAdmission.active || !stroke.endpointAdmission.visualPinned))
								{
									check(stroke.modeler.Predict(stroke.predictedResults).ok(), "tracking and settling keep prediction until the endpoint is pinned");
									if (stroke.endpointAdmission.active) FilterSettlingPredictedResults(stroke, endpoint);
								}
								RebuildPredictedPoints(stroke);
								const auto raw = stroke.realPoints;
								rebuild(stroke);
								if (stroke.endpointAdmission.active)
								{
									check(stroke.l0DrawPoints.back().x <= endpoint.x + 0.05f,
										"settling prediction keeps the visible tail behind the raw stop plane");
									check(*stroke.liveTipLength <= previousLength + 0.0001, "frame-driven dwell length never rebounds");
									const float radius = stroke.settlingPreview.points.empty() ? stroke.realPoints.back().r : stroke.settlingPreview.points.back().r;
									const float scale = stroke.l0DrawPoints.back().r / radius;
									check(scale + 0.0001f >= previousScale, "frame-driven tip thickens continuously to body");
									previousScale = scale;
								}
								previousLength = *stroke.liveTipLength;
								check(samePoints(raw, stroke.realPoints) && safeContour(stroke.l0DrawPoints, mode == StrokeWidthMode::Fixed), "production frame geometry preserves raw radii and contour safety");
								UpdateIdleFreezeState(stroke, false, IsModeledTipSettled(LatestModeledTip(stroke), endpoint, frame), 0.055);
								if (stroke.idleFrozen && !frozenPoints) frozenPoints = stroke.realPoints.size();
								if (frozenPoints) check(stroke.realPoints.size() == frozenPoints, "ten-second frame loop retains bounded frozen points");
							}
							maximumSettleAge = std::max(maximumSettleAge, settleAge);
							check(settleAge >= 0 && settleAge <= 0.2 + 0.000001 && stroke.idleFrozen && *stroke.liveTipLength == 0,
								"real model settles by 200ms then normal-width visuals freeze");
							// 一半用真实模型续画，覆盖同向、直角、反向；其余保留停稳后真实 kUp。
							// 新增硬件压感复用同组模拟笔的场景，保留原有各档的续画/停稳 Up 覆盖。
							const bool resumed = (baselineCases / 2) % 2 != 0;
							check(stroke.settlingPreview.active && stroke.settlingPreview.settled &&
								!ResolvePenSettlingPreview(stroke, resumed ? DirectX::XMFLOAT2{ endpoint.x + 1, endpoint.y } : endpoint,
									stroke.logicalInputTime, !resumed, modelTime) && stroke.modelClockStopped &&
								close(stroke.realPoints.back().x, endpoint.x), "long stop accepts a single bounded endpoint and compresses idle time");
							if (resumed)
							{
								++resumeCases;
								const size_t beforeResume = stroke.realPoints.size();
								const DirectX::XMFLOAT2 origin = endpoint;
								const double resumeTime = stroke.logicalInputTime;
								const DirectX::XMFLOAT2 resumeDirection = prediction == InkPredictionMode::Disabled
									? DirectX::XMFLOAT2{-1, 0} : prediction == InkPredictionMode::StrokeEnd
									? DirectX::XMFLOAT2{0, 1} : DirectX::XMFLOAT2{1, 0};
								float previousResumeAlong = 0.0f;
								for (int i = 1; i <= 24; ++i)
								{
									const float distance = speed * static_cast<float>(i * frame);
									endpoint = prediction == InkPredictionMode::Disabled
										? DirectX::XMFLOAT2{origin.x - distance, origin.y}
										: prediction == InkPredictionMode::StrokeEnd
										? DirectX::XMFLOAT2{origin.x, origin.y + distance}
										: DirectX::XMFLOAT2{origin.x + distance, origin.y};
									stroke.lastMovementInputTime = stroke.logicalInputTime = resumeTime + i * frame;
									stroke.liveTipLength.reset(); stroke.idleFrozen = false; // 与生产真实位置变化分支一致。
									modelTime = ResolvePenModelInputTime(stroke, stroke.logicalInputTime, modelTime, config.timingProfile);
									if (stroke.endpointAdmission.active)
									{
										stroke.modelScratch.clear();
										update(ink::stroke_model::Input::EventType::kMove, modelTime, stroke.modelScratch);
										AppendRecoveryModeledPoints(stroke, stroke.modelScratch, endpoint, speed);
									}
									else
									{
										update(ink::stroke_model::Input::EventType::kMove, modelTime, stroke.modeledResults);
										AppendNewModeledPoints(stroke, speed);
									}
									stroke.predictedResults.clear();
									const bool recovering = stroke.endpointAdmission.active;
									if (prediction != InkPredictionMode::Disabled &&
										(!stroke.endpointAdmission.active || stroke.endpointAdmission.recovering))
									{
										check(stroke.modeler.Predict(stroke.predictedResults).ok(), "real resumed prediction during recovery and after unlock");
										if (stroke.endpointAdmission.active) FilterSettlingPredictedResults(stroke, endpoint);
									}
									RebuildPredictedPoints(stroke); rebuild(stroke);
									if (recovering)
									{
										// 恢复期可见尾端只沿新方向前进；直角/反向时不越过旧停点甩向旧方向。
										const auto& tail = stroke.l0DrawPoints.back();
										const float along = (tail.x - origin.x) * resumeDirection.x + (tail.y - origin.y) * resumeDirection.y;
										check(along + 0.05f >= previousResumeAlong, "recovery visible tail never moves backward along the new direction");
										if (resumeDirection.x <= 0.0f)
											check(tail.x <= origin.x + 0.05f, "recovery visible tail never flings past the old stop");
										previousResumeAlong = std::max(previousResumeAlong, along);
									}
									UpdateIdleFreezeState(stroke, true, false, 0.055);
								}
								check(!stroke.endpointAdmission.active && stroke.realPoints.size() > beforeResume && *stroke.liveTipLength > 0,
									"real long-stop resume unlocks model geometry and taper without hard raw pinning");
							}
							LockPenTerminalState(stroke, stroke.logicalInputTime, endpoint, endpoint);
							stroke.modelScratch.clear(); modelTime = ResolvePenModelInputTime(stroke, stroke.logicalInputTime, modelTime, config.timingProfile);
							update(ink::stroke_model::Input::EventType::kUp, modelTime, stroke.modelScratch);
							BeginEndpointAdmission(stroke, endpoint); // 与实际终态分支相同，恢复后也重新建立 Up 接纳边界。
							const auto terminal = AppendEndpointBoundedModeledPoints(stroke, stroke.modelScratch, -1, stroke.lastMovementInputTime, true);
							check(!stroke.modelScratch.empty() && terminal.endpointPinned && stroke.endpointAdmission.visualPinned &&
								close(stroke.realPoints.back().x, endpoint.x) && close(stroke.realPoints.back().y, endpoint.y),
								"actual kUp output is admitted and pinned to the true terminal endpoint");
							std::vector<InkPoint> tail; BuildCompletedPenTail(stroke, 0.055, tail);
							check(resumed ? safeContour(tail, false) : close(tail.back().r, stroke.realPoints.back().r),
								"real model stationary/resumed Up preserves its physical-time recipe");
							const auto completed = tail;
							stroke.logicalInputTime += 100;
							const auto stored = FinalizeStoredStroke(stroke, {}, 0.055, tail);
							bool storedMatches = stored && samePoints(completed, tail) && stored->Points().size() == tail.size();
							if (storedMatches) for (size_t i = 0; i < tail.size(); ++i)
								storedMatches &= close(stored->Points()[i].width, tail[i].r * 2);
							check(storedMatches, "actual-model Up completed and Stored stay identical after processing delay");
						}
			std::fprintf(stderr, "[Draw3PenTaper] modelCases=%d resumeCases=%d maxSettleMs=%.3f maxOutputs=%zu\n", modelCases, resumeCases, maximumSettleAge * 1000, maximumOutputs);
			{
				// C2.3：停笔保持门槛跟随本笔近期报点节奏，限制在 [目标帧, 40ms]。
				ActiveStroke holdStroke(6.0f, 500.0f);
				const double frame120 = 1.0 / 120.0;
				check(close(ResolveEndpointSettlingHoldSeconds(holdStroke, frame120), 2.5 * frame120, 1e-9),
					"settling hold falls back to 2.5 frames before enough samples");
				check(close(ResolveEndpointSettlingHoldSeconds(holdStroke, 1.0 / 30.0), 0.040, 1e-9),
					"settling hold fallback is capped at 40ms");
				for (const double interval : { 0.008, 0.009, 0.0085, 0.0082, 0.2, 0.05, 0.0, -0.001 })
					RecordPenMovementInterval(holdStroke, interval);
				check(holdStroke.movementIntervalCount == 4, "pauses, freezes and non-positive intervals are not sampled");
				check(close(ResolveEndpointSettlingHoldSeconds(holdStroke, frame120), 2.5 * 0.00835, 1e-9),
					"settling hold follows 2.5x the median movement interval");
				for (int i = 0; i < 16; ++i) RecordPenMovementInterval(holdStroke, 0.030);
				check(holdStroke.movementIntervalCount == 16 && close(ResolveEndpointSettlingHoldSeconds(holdStroke, frame120), 0.040, 1e-9),
					"settling hold is capped at 40ms and the sample ring stays bounded");
				for (int i = 0; i < 16; ++i) RecordPenMovementInterval(holdStroke, 0.001);
				check(close(ResolveEndpointSettlingHoldSeconds(holdStroke, frame120), frame120, 1e-9),
					"settling hold never drops below one frame");
				holdStroke.Reset(6.0f, 500.0f);
				check(holdStroke.movementIntervalCount == 0 && !holdStroke.settleEpisode.active, "Reset clears settling samples and diagnostics");
			}
			{
				// C2.3：120Hz 报点在急弯中途缺一包（重复一包在生产中同样不产生移动），
				// 旧的一帧门槛会误判停笔；新门槛必须保持 Tracking、不钉点、预测不中断。
				auto config = CreateStrokeModelConfiguration(96, StrokeTimingProfileId::Fps120);
				const double frame = 1.0 / config.timingProfile.target_fps;
				ApplyPredictionMode(config.modelParams, config.kalmanPredictorParams, InkPredictionMode::Kalman);
				for (const int missingIndex : { 12, 20, 31 })
				{
					ActiveStroke stroke(6.0f, config.expectedSpeed, StrokeWidthMode::SimulatedPressure);
					stroke.useDisplayTime = true;
					check(stroke.modeler.Reset(config.modelParams).ok(), "jitter model Reset");
					// 半径 60px、约 1200px/s 的急弯；报点比帧早 4ms 到达，与实测相位相近。
					const auto at = [](double time)
					{
						return DirectX::XMFLOAT2{ static_cast<float>(300.0 + 60.0 * std::cos(20.0 * time)),
							static_cast<float>(300.0 + 60.0 * std::sin(20.0 * time)) };
					};
					const auto modelInput = [](ink::stroke_model::Input::EventType event, DirectX::XMFLOAT2 position, double time)
					{
						return ink::stroke_model::Input{ .event_type = event, .position = ink::stroke_model::Vec2(position.x, position.y),
							.time = ink::stroke_model::Time(time), .pressure = 1, .tilt = 1.57079632679f, .orientation = 0 };
					};
					DirectX::XMFLOAT2 last = at(0.0);
					check(stroke.modeler.Update(modelInput(ink::stroke_model::Input::EventType::kDown, last, 0.0), stroke.modeledResults).ok(), "jitter Down");
					AppendNewModeledPoints(stroke);
					double modelTime = 0.0;
					bool settlingStarted = false, oldGateWouldSettle = false;
					size_t predictionGaps = 0;
					for (int i = 1; i <= 40; ++i)
					{
						const double frameTime = i * frame;
						const double packetTime = frameTime - 0.004;
						stroke.logicalInputTime = frameTime;
						if (i != missingIndex)
						{
							const DirectX::XMFLOAT2 position = at(packetTime);
							RecordPenMovementInterval(stroke, packetTime - stroke.lastMovementInputTime);
							stroke.lastMovementInputTime = packetTime;
							stroke.liveTipLength.reset();
							modelTime = ResolvePenModelInputTime(stroke, packetTime, modelTime, config.timingProfile);
							check(stroke.modeler.Update(modelInput(ink::stroke_model::Input::EventType::kMove, position, modelTime),
								stroke.modeledResults).ok(), "jitter Move");
							AppendNewModeledPoints(stroke, 1200.0f);
							last = position;
						}
						else
						{
							const double age = frameTime - stroke.lastMovementInputTime;
							oldGateWouldSettle = ShouldStartEndpointSettling(age, frame);
							if (ShouldStartEndpointSettling(age, frame, ResolveEndpointSettlingHoldSeconds(stroke, frame)))
							{
								settlingStarted = true;
								BeginEndpointAdmission(stroke, last);
							}
						}
						stroke.predictedResults.clear();
						if (!stroke.endpointAdmission.active || !stroke.endpointAdmission.visualPinned)
						{
							check(stroke.modeler.Predict(stroke.predictedResults).ok(), "jitter prediction");
							if (stroke.endpointAdmission.active) FilterSettlingPredictedResults(stroke, last);
						}
						if (i > 6 && stroke.predictedResults.empty()) ++predictionGaps;
						RebuildPredictedPoints(stroke);
					}
					check(oldGateWouldSettle, "the old one-frame gate would treat the missing packet as a stop");
					check(!settlingStarted && !stroke.endpointAdmission.active,
						"a single missing or repeated 120Hz packet in a tight curve stays Tracking without pinning");
					check(predictionGaps == 0, "prediction stays continuous across a single missing packet");
				}
			}
			{
				// 同一串被画布消费的真实包，一路正常经历空帧，另一路只推进真实输入。
				// 两路比较到最终入库，避免只检查“进入过收敛”却漏掉留在弯道上的尖角。
				using namespace ink::stroke_model;
				int cases = 0, restored = 0, afterFreeze = 0, pinned = 0;
				for (auto profile : { StrokeTimingProfileId::Fps30, StrokeTimingProfileId::Fps60,
					StrokeTimingProfileId::Fps120, StrokeTimingProfileId::Fps240 })
				for (auto prediction : { InkPredictionMode::Disabled, InkPredictionMode::StrokeEnd, InkPredictionMode::Kalman })
				for (auto width : { StrokeWidthMode::Fixed, StrokeWidthMode::HardwarePressure, StrokeWidthMode::SimulatedPressure })
				for (int intervalMs : { 1, 8, 16, 33, 50, 80, 120, 200 })
				{
					auto config = CreateStrokeModelConfiguration(96, profile);
					ApplyPredictionMode(config.modelParams, config.kalmanPredictorParams, prediction);
					const double frame = 1.0 / config.timingProfile.target_fps;
					ActiveStroke live(6, config.expectedSpeed, width), reference(6, config.expectedSpeed, width);
					double modelTime = 0, lastTime = 0;
					const double taper = width == StrokeWidthMode::Fixed ? 0.0 : 0.055;
					auto position = [&](double time) {
						return DirectX::XMFLOAT2{ static_cast<float>(500 + 60 * std::cos(time * 20)),
							static_cast<float>(500 + (intervalMs % 2 ? -60 : 60) * std::sin(time * 20)) };
					};
					auto input = [](double time, DirectX::XMFLOAT2 point, float pressure) {
						return Input{ .event_type = time == 0 ? Input::EventType::kDown : Input::EventType::kMove,
							.position = Vec2(point.x, point.y), .time = Time(time), .pressure = pressure, .tilt = 1.2f, .orientation = 0.1f };
					};
					auto predict = [&](ActiveStroke& stroke) {
						stroke.predictedResults.clear();
						if (prediction != InkPredictionMode::Disabled && !stroke.endpointAdmission.visualPinned)
						{
							check(stroke.modeler.Predict(stroke.predictedResults).ok(), "preview prediction");
							FilterSettlingPredictedResults(stroke, position(lastTime));
						}
						RebuildPredictedPoints(stroke);
					};
					auto real = [&](double time, bool terminal) {
						const auto point = position(time);
						if (live.settlingPreview.active)
						{
							++restored;
							afterFreeze += live.idleFrozen;
							pinned += live.endpointAdmission.visualPinned;
							check(ResolvePenSettlingPreview(live, point, time, terminal, modelTime),
								"moving packet restores the model even after visual freeze");
							check(modelTime == lastTime && !live.modelClockStopped && !live.endpointAdmission.active,
								"preview preserves the physical model clock");
						}
						const Input sample = input(time, point, static_cast<float>(.5 + .3 * std::cos(time * 7)));
						for (auto* stroke : { &live, &reference })
						{
							if (time == 0)
							{
								stroke->useDisplayTime = true;
								stroke->predictionMode = prediction;
								check(stroke->modeler.Reset(config.modelParams).ok(), "preview real model reset");
								BeginMotionCapture(*stroke, true);
							}
							if (terminal) LockPenTerminalState(*stroke, time, position(lastTime), point);
							else RecordPenMovementInterval(*stroke, time - lastTime);
							stroke->lastMovementInputTime = stroke->logicalInputTime = time;
							stroke->liveTipLength.reset();
							RecordPenTailRawInput(*stroke, point, time);
							auto& results = terminal ? stroke->modelScratch : stroke->modeledResults;
							if (terminal) results.clear();
							const size_t before = results.size();
							check(stroke->modeler.Update(sample, results).ok(), "preview real input");
							CaptureModelOutputs(*stroke, std::span(results).subspan(before), terminal ?
								MotionCapturePhase::Terminal : MotionCapturePhase::Move);
							if (terminal)
							{
								AppendPenTerminalMovePoints(*stroke, results, point, sample, 1200, frame, 1.0f);
								CommitPenTerminalContinuation(*stroke);
							}
							else AppendNewModeledPoints(*stroke, 1200);
						}
						modelTime = lastTime = time;
						if (!terminal)
						{
							predict(live);
							predict(reference);
							check(live.predictedResults == reference.predictedResults, "restored prediction matches real inputs");
							rebuild(live, taper);
							UpdateIdleFreezeState(live, true, false, taper);
						}
						check(samePoints(live.realPoints, reference.realPoints) && live.modeledResults == reference.modeledResults &&
							live.motionCapture.size() == reference.motionCapture.size() && live.tailModelBoundaryCount == reference.tailModelBoundaryCount,
							"real centerline, radii, times and captures survive empty frames");
					};
					real(0, false);
					int packet = 0;
					const auto next = [&]() {
						constexpr int jitter[] = { 0, 7, -3, 0, 12, -2 };
						return (intervalMs + (intervalMs >= 16 ? jitter[packet++ % 6] : 0)) * .001;
					};
					double arrival = next();
					for (int i = 1; i <= static_cast<int>(config.timingProfile.target_fps * 1.5); ++i)
					{
						const double now = i * frame;
						double newest = lastTime;
						while (arrival <= now) { newest = arrival; arrival += next(); }
						if (newest > lastTime) { real(newest, false); continue; }
						if (live.idleFrozen) continue;
						const auto point = position(lastTime);
						live.logicalInputTime = now;
						if (!ShouldStartEndpointSettling(now - lastTime, frame, ResolveEndpointSettlingHoldSeconds(live, frame))) continue;
						BeginPenSettlingPreview(live, point, modelTime, frame);
						auto& preview = live.settlingPreview;
						const auto previous = preview.visibleTail.empty() ? std::optional<InkPoint>{} :
							std::optional<InkPoint>{ preview.visibleTail.back() };
						const bool settled = IsModeledTipSettled(LatestModeledTip(live), point, frame);
						live.modelScratch.clear();
						if (!settled)
						{
							preview.modelTime = now;
							check(live.modeler.Update(input(now, point, static_cast<float>(.5 + .3 * std::cos(lastTime * 7))),
								live.modelScratch).ok(), "preview stationary input");
						}
						AppendEndpointBoundedModeledPoints(live, live.modelScratch, -1, lastTime, settled);
						predict(live);
						rebuild(live, taper);
						const auto& visible = live.l0DrawPoints.back();
						const auto axis = live.endpointAdmission.approachDirection;
						const auto distance = [&](const InkPoint& p) { return std::hypot(p.x - point.x, p.y - point.y); };
						check((visible.x - point.x) * axis.x + (visible.y - point.y) * axis.y <= .05f &&
							(!previous || (distance(visible) <= distance(*previous) + .0001f &&
							(visible.x - previous->x) * axis.x + (visible.y - previous->y) * axis.y >= -.05f)),
							"visible preview never overshoots or recedes between frames");
						check(samePoints(live.realPoints, reference.realPoints) && live.motionCapture.size() == reference.motionCapture.size() &&
							live.widthEstimator.lastTime == reference.widthEstimator.lastTime, "preview is isolated from permanent data");
						UpdateIdleFreezeState(live, false, IsModeledTipSettled(LatestModeledTip(live), point, frame), taper);
					}
					real(lastTime + .018, true);
					std::vector<InkPoint> a, b;
					const auto actual = FinalizeStoredStroke(live, {}, taper, a);
					const auto expected = FinalizeStoredStroke(reference, {}, taper, b);
					check(actual && expected && samePoints(a, b) && storedMatches(*actual, {}, b),
						"stored arc matches the no-empty-frame control including moving Up");
					++cases;
				}
				check(restored > 0 && pinned > 0 && afterFreeze > 0, "replay exercised pinning and frozen restarts");
				std::fprintf(stderr, "[Draw3PenTaper] arcCases=%d restores=%d pinned=%d afterFreeze=%d\n",
					cases, restored, pinned, afterFreeze);
			}
			{
				using namespace ink::stroke_model;
				// 预测变短/消失时，上一帧已显示的弧线不能被一条折返直线替代。
				ActiveStroke visual(6, 500, StrokeWidthMode::Fixed);
				visual.realPoints = { { 100, 100, 3, 0 } };
				auto config = CreateStrokeModelConfiguration(96, StrokeTimingProfileId::Fps120);
				ApplyPredictionMode(config.modelParams, config.kalmanPredictorParams, InkPredictionMode::Kalman);
				const double frame = 1.0 / 120;
				check(visual.modeler.Reset(config.modelParams).ok(), "tracking handoff fixture reset");
				visual.predictedPoints = { {104, 101, 3, .01f}, {108, 101, 3, .02f} };
				rebuild(visual, 0);
				const auto previous = visual.l0DrawPoints;
				BeginPenSettlingPreview(visual, { 110, 100 }, 0, frame);
				visual.settlingPreview.points = { {103, 100, 3, .01f} };
				rebuild(visual, 0);
				check(samePoints(previous, visual.l0DrawPoints), "a missing prediction preserves the entire visible settling tail");
				// 带横向误差的预测也不能略过停点平面，否则下一帧钉点会倒走。
				Result beyond = {};
				beyond.position = Vec2(110.04f, 100.2f);
				visual.predictedResults = { beyond };
				FilterSettlingPredictedResults(visual, { 110, 100 });
				check(visual.predictedResults.empty(), "even a subpixel overshoot is rejected before pinning");
				AppendEndpointBoundedModeledPoints(visual, { &beyond, 1 }, -1, .02, true);
				rebuild(visual, 0);
				check(visual.l0DrawPoints.back().x == 110 && visual.l0DrawPoints.back().y == 100 &&
					std::ranges::all_of(visual.l0DrawPoints, [](const InkPoint& p) { return p.x <= 110; }),
					"the pinning frame stops at the target without crossing and returning");

				ActiveStroke ahead(6, 500, StrokeWidthMode::Fixed);
				check(ahead.modeler.Reset(config.modelParams).ok(), "overshoot handoff fixture reset");
				ahead.realPoints = visual.realPoints;
				ahead.predictedPoints = { {108, 100, 3, .01f}, {112, 100, 3, .02f} };
				rebuild(ahead, 0);
				BeginPenSettlingPreview(ahead, { 110, 100 }, 0, frame);
				for (const float x : { 104.f, 106.f, 109.f })
				{
					ahead.settlingPreview.points.push_back({ x, 100, 3, .02f });
					rebuild(ahead, 0);
					check(ahead.l0DrawPoints.back().x == 110 && ahead.realPoints.size() == 1,
						"tracking overshoot corrects to the endpoint once without bouncing");
				}
				const DirectX::XMFLOAT2 stop{ 300, 200 };
				const auto packet = [&](double time, float x, float pressure) {
					return Input{ .event_type = time == 0 ? Input::EventType::kDown : Input::EventType::kMove,
						.position = Vec2(x, stop.y), .time = Time(time), .pressure = pressure, .tilt = 1.2f, .orientation = .1f };
				};
				const auto prepare = [&](ActiveStroke& stroke) {
					check(stroke.modeler.Reset(config.modelParams).ok(), "restart fixture reset");
					stroke.useDisplayTime = true;
					BeginMotionCapture(stroke, true);
					for (int i = 0; i <= 24; ++i)
					{
						const double t = i * frame;
						stroke.lastMovementInputTime = t;
						check(stroke.modeler.Update(packet(t, static_cast<float>(100 + 1000 * t), .6f), stroke.modeledResults).ok(),
							"restart fixture motion");
						AppendNewModeledPoints(stroke, 1000);
					}
				};
				const auto advance = [&](ActiveStroke& stroke, double age) {
					auto& preview = stroke.settlingPreview;
					preview.modelTime = stroke.lastMovementInputTime + age;
					stroke.modelScratch.clear();
					check(stroke.modeler.Update(packet(preview.modelTime, stop.x, .6f), stroke.modelScratch).ok(), "restart fixture settling");
					AppendEndpointBoundedModeledPoints(stroke, stroke.modelScratch, -1, stroke.lastMovementInputTime);
					rebuild(stroke);
				};
				// 整个画布暂停时没有中间帧可用于收敛。恢复时必须仍能接收真实包和紧随的下一包。
				for (const auto id : { StrokeTimingProfileId::Fps30, StrokeTimingProfileId::Fps60,
					StrokeTimingProfileId::Fps120, StrokeTimingProfileId::Fps240 })
				{
					const auto suspended = CreateStrokeModelConfiguration(96, id);
					const auto& profile = suspended.timingProfile;
					ActiveStroke stroke(6, suspended.expectedSpeed);
					check(stroke.modeler.Reset(suspended.modelParams).ok() &&
						stroke.modeler.Update(packet(0, 100, .6f), stroke.modeledResults).ok() &&
						stroke.modeler.Update(packet(.01, 110, .6f), stroke.modeledResults).ok(), "suspended frame fixture");
					AppendNewModeledPoints(stroke, 1000);
					double clock = .01;
					BeginPenSettlingPreview(stroke, { 110, 200 }, clock, 1.0 / profile.target_fps);
					const double late = BoundPenModelTime(15, clock, profile);
					check(stroke.modeler.Update(packet(late, 110, .6f), stroke.modelScratch).ok() &&
						stroke.modelScratch.size() <= static_cast<size_t>(profile.max_outputs_per_call), "late empty frame fits model budget");
					// 同一快照也覆盖没有任何空帧、直接恢复移动的路径。
					check(ResolvePenSettlingPreview(stroke, { 122, 200 }, 15, false, clock), "elapsed time alone cannot commit an unsettled preview");
					const double resumed = ResolvePenModelInputTime(stroke, 15, clock, profile);
					const double second = ResolvePenModelInputTime(stroke, 15.01, resumed, profile);
					check(stroke.modeler.Update(packet(resumed, 122, .7f), stroke.modeledResults).ok() &&
						stroke.modeler.Update(packet(second, 124, .7f), stroke.modeledResults).ok() &&
						std::abs(second - resumed - .01) < 1e-9 && std::abs(second + stroke.modelTimeOffset - 15.01) < 1e-9,
						"long frame stall preserves real input and the next real interval");
				}
				// 同批消费和隔一帧消费真实压感与续画，停顿归类必须相同。
				for (const bool extraFrame : { false, true })
				{
					ActiveStroke stroke(6, 500, StrokeWidthMode::HardwarePressure);
					prepare(stroke);
					double clock = stroke.lastMovementInputTime;
					BeginPenSettlingPreview(stroke, stop, clock, frame);
					for (int i = 3; i <= 28 && !stroke.settlingPreview.settled; ++i) advance(stroke, i * frame);
					const auto pressure = packet(clock + .249, stop.x, .8f);
					check(UpdatePenSettlingStylus(stroke, pressure) &&
						IsModeledTipSettled(LatestModeledTip(stroke), stop, frame), "late pressure sample keeps the model at rest");
					if (extraFrame) AppendEndpointBoundedModeledPoints(stroke, {}, -1, clock, true);
					check(!ResolvePenSettlingPreview(stroke, { 320, 220 }, clock + .251, false, clock) &&
						stroke.modelClockStopped && stroke.realPoints.back().x == stop.x, "long stop survives a late pressure sample");
					check(stroke.tailRawCount == 1 && stroke.tailRawSamples[0].physicalTime == pressure.time.Value(),
						"long stop remembers the real pressure input once");
				}
				for (const double gap : { .249, .250, .251 })
				{
					ActiveStroke stroke(6, 500);
					prepare(stroke);
					double clock = stroke.lastMovementInputTime;
					const size_t count = stroke.realPoints.size();
					BeginPenSettlingPreview(stroke, stop, clock, frame);
					for (int i = 3; i <= 28 && !stroke.settlingPreview.settled; ++i) advance(stroke, i * frame);
					check(stroke.settlingPreview.settled && stroke.realPoints.size() == count, "a settled preview still owns its geometry");
					const bool restored = ResolvePenSettlingPreview(stroke, { 320, 220 }, clock + gap, false, clock);
					check(restored == (gap < kPenLongStopSeconds) && (restored ? stroke.realPoints.size() == count :
						stroke.modelClockStopped && stroke.realPoints.back().x == stop.x), "long stop boundary requires elapsed time and settled state");
				}
				for (const bool sameUp : { false, true })
				{
					ActiveStroke stroke(6, 500, StrokeWidthMode::HardwarePressure);
					prepare(stroke);
					double clock = stroke.lastMovementInputTime;
					BeginPenSettlingPreview(stroke, stop, clock, frame);
					advance(stroke, .025);
					const auto stylus = packet(.237, stop.x, .9f);
					check(UpdatePenSettlingStylus(stroke, stylus), "still pen receives a pressure sample");
					// 先显示到 255 ms，再收到物理时间为 250 ms 的 Up。
					stroke.modelScratch.clear();
					stroke.settlingPreview.modelTime = .255;
					check(stroke.modeler.Update(packet(.255, stop.x, .9f), stroke.modelScratch).ok(), "preview ahead of delayed release");
					AppendEndpointBoundedModeledPoints(stroke, stroke.modelScratch, -1, stroke.lastMovementInputTime);
					const DirectX::XMFLOAT2 up{ sameUp ? stop.x : 332.0f, stop.y };
					const bool restored = ResolvePenSettlingPreview(stroke, up, .250, true, clock);
					check(restored != sameUp && !stroke.settlingPreview.active, "resolve before terminal Save or reconnect");
					check(stroke.tailRawCount == 1 && stroke.tailRawSamples[0].physicalTime == stylus.time.Value() &&
						stroke.tailRawSamples[0].position.x == stop.x, "release remembers the real pressure input once");
					if (restored)
					{
						ActiveStroke base(6, 500, StrokeWidthMode::HardwarePressure);
						prepare(base);
						check(base.modeler.Update(stylus, base.modeledResults).ok(), "reference pressure input");
						AppendNewModeledPoints(base, -1);
						check(stroke.modeledResults == base.modeledResults && samePoints(stroke.realPoints, base.realPoints) &&
							clock == stylus.time.Value(), "restoring a gap replays actual pressure once and discards fake samples");
					}
					LockPenTerminalState(stroke, .250, stop, up);
					const double upTime = ResolvePenModelInputTime(stroke, .250, clock, config.timingProfile);
					RecordPenTailRawInput(stroke, up, .250);
					check(stroke.tailRawCount == 2 && stroke.tailRawSamples[1].physicalTime == .250 && upTime > clock,
						"late release keeps physical time while model time advances");
					const auto upInput = packet(upTime, up.x, .9f);
					stroke.modelScratch.clear();
					check(stroke.modeler.Update(upInput, stroke.modelScratch).ok(), "terminal Move after preview");
					const auto end = AppendPenTerminalMovePoints(stroke, stroke.modelScratch, up, upInput, -1, frame, 1);
					check(end.decision == (sameUp ? PenTerminalDecision::Settled : PenTerminalDecision::Continued),
						"same-point release stays pinned and moving release continues");
					ClearPenTerminalState(stroke);
					stroke.modelScratch.clear();
					check(stroke.modeler.Update(packet(.266, up.x + 3, .7f), stroke.modelScratch).ok() &&
						!stroke.modelScratch.empty() && stroke.terminalContinuation.empty(), "reconnect can advance after terminal preview");
					stroke.Reset(6, 500, StrokeWidthMode::Fixed);
					check(!stroke.settlingPreview.active && stroke.settlingPreview.points.empty() && stroke.settlingPreview.motion.empty() &&
						stroke.settlingPreview.visibleTail.empty() && stroke.settlingPreview.stylusInputs.empty(), "contact reuse clears the preview");
				}
			}
		}
		catch (...)
		{
			check(false, "unexpected exception");
		}
		std::fprintf(stderr, "[Draw3PenTaper] assertions=%d failures=%d\n", assertions, failures);
		return failures == 0 ? 0 : 1;
	}

	void ActiveStroke::Reset(float baseDiameter, float expectedSpeed,
		StrokeWidthMode widthModeValue, bool highlighterValue)
	{
		predictionMode = kActivePredictionMode;
		liveTaperEnabled = true;
		tailInputDiagnostic = {}; // 运行时复用不得保留上一接触的输入归属或计数。
		modeledResults.clear();
		modelScratch.clear();
		predictedResults.clear();
		realPoints.clear();
		// 运动采集由控制器在落笔时重新打开；复用对象时不得带着上一笔的样本。
		motionCaptureEnabled = false;
		motionCaptureTruncated = false;
		motionCaptureSegment = 0;
		motionCapture.clear();
		inputCapture.clear();
		tailRawCount = 0;
		tailModelBoundaryCount = 0;
		predictedPoints.clear();
		l0DrawPoints.clear();
		previousL0DrawPoints.clear();
		l0HighlighterGeometry.primitives.clear();
		l0HighlighterGeometry.bounds = {};
		committedHighlighterGeometry.primitives.clear();
		committedHighlighterGeometry.bounds = {};
		convertedResultCount = 0;
		committedIndex = 0;
		lastL0Rect = {};
		currentL0Rect = {};
		widthEstimator = StrokeWidthEstimator(baseDiameter, expectedSpeed);
		widthMode = widthModeValue;
		highlighter = highlighterValue;
		hasCommittedGeometry = false;
		l1PrefixHash = 0;
		l1PrefixPointCount = 0;
		l1PrefixLast = {};
		l1PrefixExact = false;
		l1PrefixEpoch = 0;
		l1WriteRegion.Clear();
		l1WriteRegionKnown = true;
		l1PrefixSharedStart = false;
		inputStartPoint = {};
		hasInputStartPoint = false;
		lastRawPosition = {};
		hasLastRawPosition = false;
		idleFrozen = false;
		visualStableFrameCount = 0;
		lastMovementInputTime = 0.0;
		liveTipLength.reset();
		liveTipMovementTime = 0.0;
		liveTipDisplayTime = 0.0;
		lastFrameWallTime = 0.0;
		logicalInputTime = 0.0;
		ClearPenTerminalState(*this);
		captureTerminalTrace = false;
		modelTimeOffset = 0.0;
		modelClockStopped = false;
		useDisplayTime = false;
		latestModeledResult = {};
		endpointAdmission = {};
		hasLatestModeledResult = false;
		movementIntervalCount = 0;
		movementIntervalNext = 0;
		settlingTaperReferenceTime = 0.0;
		settlingPreview.active = false;
		settlingPreview.points.clear();
		settlingPreview.motion.clear();
		settlingPreview.visibleTail.clear();
		settlingPreview.stylusInputs.clear();
		settlingPreview.motionTruncated = false;
		settlingPreview.settled = false;
		settleEpisode = {};
	}

	void UnionRectInPlace(RECT& target, const RECT& addition)
	{
		if (IsEmptyRect(addition)) return;
		if (IsEmptyRect(target))
		{
			target = addition;
			return;
		}
		target.left = std::min(target.left, addition.left);
		target.top = std::min(target.top, addition.top);
		target.right = std::max(target.right, addition.right);
		target.bottom = std::max(target.bottom, addition.bottom);
	}

	bool IsEmptyRect(const RECT& rect)
	{
		return rect.left >= rect.right || rect.top >= rect.bottom;
	}

	RECT ClampRectToCanvas(RECT rect, int width, int height)
	{
		rect.left = std::max(0L, rect.left);
		rect.top = std::max(0L, rect.top);
		rect.right = std::min(static_cast<LONG>(width), rect.right);
		rect.bottom = std::min(static_cast<LONG>(height), rect.bottom);
		return IsEmptyRect(rect) ? RECT{ 0, 0, 0, 0 } : rect;
	}

	RECT GetFullCanvasRect(int width, int height)
	{
		return RECT{ 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) };
	}

	RECT RectFromStrokePoints(std::span<const InkPoint> points, int width, int height,
		StrokeShape shape)
	{
		if (points.empty()) return {};
		RECT rect = {};
		for (const InkPoint& point : points)
		{
			if (!std::isfinite(point.x) || !std::isfinite(point.y) ||
				!std::isfinite(point.r)) continue;
			const double padding = static_cast<double>(point.r) + 3.0; // 额外 3px 覆盖抗锯齿和胶囊端点。
			UnionRectInPlace(rect, RECT{
				SaturatingFloorToLong(static_cast<double>(point.x) - padding),
				SaturatingFloorToLong(static_cast<double>(point.y) - padding),
				SaturatingCeilToLong(static_cast<double>(point.x) + padding),
				SaturatingCeilToLong(static_cast<double>(point.y) + padding) });
		}
		return ClampRectToCanvas(rect, width, height);
	}

	RECT RectFromStrokeOrDotPoints(std::span<const InkPoint> points, int width, int height, StrokeShape shape)
	{
		if (points.size() != 1) return RectFromStrokePoints(points, width, height, shape);
		// 与 InkRenderer::DrawStrokeOrDot 的单点处理一致：第二端点右移后再求包围盒并裁剪。
		// 不能先裁剪再补右伸量：画布左侧外的大半径单点裁剪后为空，右伸的胶囊却会进入画布。
		std::array<InkPoint, 2> dotPoints = { points.front(), points.front() };
		if (shape != StrokeShape::EraseRectSweep && std::isfinite(dotPoints[1].r))
			dotPoints[1].x += RoundDotExtension(dotPoints[1].r);
		return RectFromStrokePoints(dotPoints, width, height, shape);
	}

	RECT RectFromEraserPoints(std::span<const InkPoint> points, EraserShape shape, int width, int height)
	{
		if (shape == EraserShape::Circle) return RectFromStrokePoints(points, width, height);
		RECT rect = {};
		for (const auto& point : points)
		{
			if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.r)) continue;
			const auto half = ResolveEraserHalfSize(shape, point.r);
			UnionRectInPlace(rect, RECT{
				SaturatingFloorToLong(double(point.x) - half.x - 3.0),
				SaturatingFloorToLong(double(point.y) - half.y - 3.0),
				SaturatingCeilToLong(double(point.x) + half.x + 3.0),
				SaturatingCeilToLong(double(point.y) + half.y + 3.0) });
		}
		return ClampRectToCanvas(rect, width, height);
	}

	int DrawEraserStrokeOrDot(InkRenderer& renderer, std::span<const InkPoint> points,
		EraserShape shape, DirectX::XMFLOAT4 color)
	{
		if (shape == EraserShape::Circle)
			return renderer.DrawStrokeOrDot(points, color, StrokeShape::RoundCapsule, InkOperatorKind::Erase);
		// 只转换上传副本；真实点的标量半径和时间线保持原样。
		std::vector<InkPoint> rectangles;
		rectangles.reserve(points.size());
		for (const auto& point : points)
		{
			const auto half = ResolveEraserHalfSize(shape, point.r);
			rectangles.push_back({ point.x, point.y, half.x, half.y });
		}
		return renderer.DrawStrokeOrDot(rectangles, color, StrokeShape::EraseRectSweep, InkOperatorKind::Erase);
	}

	RECT RectFromShapePrimitive(const ShapePrimitive& primitive,
		ShapePrimitiveKind kind, int width, int height)
	{
		if ((!IsLineShapePrimitive(kind) && !IsRectangleShapePrimitive(kind)) ||
			!std::isfinite(primitive.start.x) || !std::isfinite(primitive.start.y) ||
			!std::isfinite(primitive.end.x) || !std::isfinite(primitive.end.y) ||
			!std::isfinite(primitive.start.r)) return {};
		const double linePadding = static_cast<double>(
			std::max(primitive.start.r, 0.0f)) + kShapeBoundsPaddingPx;
		const double padding = kind == ShapePrimitiveKind::FilledRectangle
			? kShapeBoundsPaddingPx : linePadding;
		const double left = static_cast<double>(
			std::min(primitive.start.x, primitive.end.x)) - padding;
		const double top = static_cast<double>(
			std::min(primitive.start.y, primitive.end.y)) - padding;
		const double right = static_cast<double>(
			std::max(primitive.start.x, primitive.end.x)) + padding;
		const double bottom = static_cast<double>(
			std::max(primitive.start.y, primitive.end.y)) + padding;
		return ClampRectToCanvas({
			SaturatingFloorToLong(left), SaturatingFloorToLong(top),
			SaturatingCeilToLong(right), SaturatingCeilToLong(bottom) }, width, height);
	}

	RECT RectFromLaserPoints(std::span<const InkPoint> points,
		float dpiScale, int width, int height)
	{
		if (points.empty()) return {};
		const float scale = std::isfinite(dpiScale) ? std::max(dpiScale, 0.01f) : 1.0f;
		const float fallbackSolidRadius = LaserSolidRadius(scale);
		RECT rect = {};
		for (const InkPoint& point : points)
		{
			if (!std::isfinite(point.x) || !std::isfinite(point.y)) continue;
			const float solidRadius = std::isfinite(point.r) && point.r > 0.0f
				? point.r : fallbackSolidRadius;
			const double padding = static_cast<double>(LaserVisualRadius(solidRadius, scale)) + 3.0;
			if (!std::isfinite(padding)) continue;
			UnionRectInPlace(rect, RECT{
				SaturatingFloorToLong(static_cast<double>(point.x) - padding),
				SaturatingFloorToLong(static_cast<double>(point.y) - padding),
				SaturatingCeilToLong(static_cast<double>(point.x) + padding),
				SaturatingCeilToLong(static_cast<double>(point.y) + padding) });
		}
		return ClampRectToCanvas(rect, width, height);
	}

	LaserLayerDirtyPlan PlanLaserLayerDirty(
		std::span<const InkPoint> realPoints,
		std::span<const InkPoint> visiblePoints,
		const LaserIncrementalStrokeState& state,
		RECT stableBounds, RECT previousLiveBounds,
		double protectedDurationSeconds, float dpiScale,
		int width, int height) noexcept
	{
		LaserLayerDirtyPlan plan;
		plan.ranges = PlanLaserIncrementalRanges(
			realPoints, state, protectedDurationSeconds);
		plan.stableBounds = stableBounds;
		plan.previousLiveBounds = previousLiveBounds;

		if (plan.ranges.stablePointCount > 0 &&
			plan.ranges.stableFirstIndex < realPoints.size())
		{
			const size_t stableCount = std::min(
				plan.ranges.stablePointCount,
				realPoints.size() - plan.ranges.stableFirstIndex);
			const std::span<const InkPoint> stableDelta = realPoints.subspan(
				plan.ranges.stableFirstIndex, stableCount);
			plan.stableDeltaBounds = RectFromLaserPoints(
				stableDelta, dpiScale, width, height);
			UnionRectInPlace(plan.stableBounds, plan.stableDeltaBounds);
		}

		const size_t liveFirstIndex = std::min(
			plan.ranges.liveFirstIndex, visiblePoints.size());
		plan.liveBounds = RectFromLaserPoints(
			visiblePoints.subspan(liveFirstIndex), dpiScale, width, height);
		plan.layerBounds = plan.stableBounds;
		UnionRectInPlace(plan.layerBounds, plan.liveBounds);
		plan.dirtyBounds = plan.previousLiveBounds;
		UnionRectInPlace(plan.dirtyBounds, plan.stableDeltaBounds);
		UnionRectInPlace(plan.dirtyBounds, plan.liveBounds);
		return plan;
	}

	bool UpdateRawPositionAndDetectMovement(ActiveStroke& stroke, const POINT& rawPosition)
	{
		if (!stroke.hasLastRawPosition)
		{
			stroke.lastRawPosition = rawPosition;
			stroke.hasLastRawPosition = true;
			return false;
		}
		const float deltaX = static_cast<float>(rawPosition.x - stroke.lastRawPosition.x);
		const float deltaY = static_cast<float>(rawPosition.y - stroke.lastRawPosition.y);
		if (deltaX * deltaX + deltaY * deltaY <= kIdleMoveThresholdPx * kIdleMoveThresholdPx) return false; // 忽略小于阈值的鼠标抖动。
		stroke.lastRawPosition = rawPosition;
		return true;
	}

	bool IsModeledTipSettled(
		std::span<const ink::stroke_model::Result> modeledResults,
		DirectX::XMFLOAT2 rawEndpoint, double frameIntervalSeconds) noexcept
	{
		if (modeledResults.empty() || !std::isfinite(rawEndpoint.x) ||
			!std::isfinite(rawEndpoint.y) || !std::isfinite(frameIntervalSeconds) ||
			frameIntervalSeconds <= 0.0) return false;
		const ink::stroke_model::Result& tip = modeledResults.back();
		if (!std::isfinite(tip.position.x) || !std::isfinite(tip.position.y) ||
			!std::isfinite(tip.velocity.x) || !std::isfinite(tip.velocity.y)) return false;
		const double endpointError = std::hypot(
			static_cast<double>(tip.position.x) - rawEndpoint.x,
			static_cast<double>(tip.position.y) - rawEndpoint.y);
		const double nextFrameTravel = std::hypot(
			static_cast<double>(tip.velocity.x),
			static_cast<double>(tip.velocity.y)) * frameIntervalSeconds;
		return std::isfinite(endpointError) && std::isfinite(nextFrameTravel) &&
			endpointError <= kVisualStablePositionEpsilonPx &&
			nextFrameTravel <= kVisualStablePositionEpsilonPx;
	}

	bool ShouldStartEndpointSettling(
		double sampleAgeSeconds, double frameIntervalSeconds, double holdSeconds) noexcept
	{
		return std::isfinite(sampleAgeSeconds) &&
			std::isfinite(frameIntervalSeconds) && frameIntervalSeconds > 0.0 &&
			sampleAgeSeconds > (std::isfinite(holdSeconds)
				? std::max(frameIntervalSeconds, holdSeconds) : frameIntervalSeconds);
	}

	void RecordPenMovementInterval(ActiveStroke& stroke, double intervalSeconds) noexcept
	{
		// 停顿、数字化仪冻结和断档不代表设备的正常报点节奏，不能抬高门槛。
		if (!std::isfinite(intervalSeconds) || intervalSeconds <= 0.0 ||
			intervalSeconds >= kSettlingIntervalSampleLimitSeconds) return;
		stroke.movementIntervals[stroke.movementIntervalNext] = intervalSeconds;
		stroke.movementIntervalNext = (stroke.movementIntervalNext + 1) % stroke.movementIntervals.size();
		stroke.movementIntervalCount = std::min(stroke.movementIntervalCount + 1, stroke.movementIntervals.size());
	}

	double ResolveEndpointSettlingHoldSeconds(
		const ActiveStroke& stroke, double frameIntervalSeconds) noexcept
	{
		if (!std::isfinite(frameIntervalSeconds) || frameIntervalSeconds <= 0.0) return 0.0;
		if (stroke.movementIntervalCount < kSettlingMinimumIntervalSamples)
			return std::min(kSettlingHoldIntervalFactor * frameIntervalSeconds, kSettlingMaximumHoldSeconds);
		decltype(stroke.movementIntervals) samples = {};
		std::copy_n(stroke.movementIntervals.begin(), stroke.movementIntervalCount, samples.begin());
		const auto middle = samples.begin() + stroke.movementIntervalCount / 2;
		std::nth_element(samples.begin(), middle, samples.begin() + stroke.movementIntervalCount);
		double median = *middle;
		if (stroke.movementIntervalCount % 2 == 0)
			median = 0.5 * (median + *std::max_element(samples.begin(), middle));
		// 120 Hz 触摸约 21ms，可覆盖正常的报点间隔抖动；上限保证慢速鼠标/60Hz 设备的真停笔不会拖太久。
		return std::clamp(kSettlingHoldIntervalFactor * median, frameIntervalSeconds,
			std::max(frameIntervalSeconds, kSettlingMaximumHoldSeconds));
	}

	// 上一帧预测、本帧预测和试算几何共用同一停止平面。只有正式终态保留原有的亚像素容差。
	static bool AdvanceTowardEndpoint(const EndpointAdmissionState& gate, float x, float y,
		float& previousDistance, bool preview) noexcept
	{
		const float dx = x - gate.endpoint.x, dy = y - gate.endpoint.y;
		const float distance = std::hypot(dx, dy);
		if (!std::isfinite(distance) || distance <= kVisualStablePositionEpsilonPx ||
			distance + kEndpointDirectionEpsilonPx >= previousDistance) return false;
		if (gate.hasApproachDirection && dx * gate.approachDirection.x + dy * gate.approachDirection.y >
			(preview ? 0.0f : kVisualStablePositionEpsilonPx)) return false;
		previousDistance = distance;
		return true;
	}

	void FilterSettlingPredictedResults(ActiveStroke& stroke, DirectX::XMFLOAT2 rawEndpoint) noexcept
	{
		const EndpointAdmissionState& admission = stroke.endpointAdmission;
		auto& predicted = stroke.predictedResults;
		if (!admission.active || predicted.empty()) return;
		size_t keep = 0;
		if (admission.recovering)
		{
			// 恢复期：只保留沿“旧停点 -> 新原始点”方向逐点前进的预测，不向旧方向甩出、不回跳。
			const float dx = rawEndpoint.x - admission.recoveryOrigin.x;
			const float dy = rawEndpoint.y - admission.recoveryOrigin.y;
			const float length = std::hypot(dx, dy);
			if (std::isfinite(length) && length > kEndpointDirectionEpsilonPx && !stroke.realPoints.empty())
			{
				const float ux = dx / length, uy = dy / length;
				float previousX = stroke.realPoints.back().x, previousY = stroke.realPoints.back().y;
				for (const auto& result : predicted)
				{
					const float x = result.position.x, y = result.position.y;
					if (!std::isfinite(x) || !std::isfinite(y)) break;
					const float along = (x - admission.recoveryOrigin.x) * ux + (y - admission.recoveryOrigin.y) * uy;
					const float step = (x - previousX) * ux + (y - previousY) * uy;
					if (along <= 0.0f || step <= kEndpointDirectionEpsilonPx) break;
					previousX = x; previousY = y;
					++keep;
				}
			}
		}
		else if (!admission.visualPinned)
		{
			// 收敛中：与终点门禁同一判据（只读副本），预测只能单调接近停点且不越过停止平面。
			float previousDistance = admission.previousDistance;
			for (const auto& result : predicted)
			{
				if (!AdvanceTowardEndpoint(admission, result.position.x, result.position.y,
					previousDistance, stroke.settlingPreview.active)) break;
				++keep;
			}
		}
		// 已钉住且未恢复：尾端就是精确停点，不再显示预测。
		predicted.resize(keep);
	}

	void CaptureLatestModeledResult(ActiveStroke& stroke,
		std::span<const ink::stroke_model::Result> modeledResults) noexcept
	{
		if (modeledResults.empty()) return;
		stroke.latestModeledResult = modeledResults.back();
		stroke.hasLatestModeledResult = true;
	}

	std::span<const ink::stroke_model::Result> LatestModeledTip(
		const ActiveStroke& stroke) noexcept
	{
		if (stroke.settlingPreview.active) return { &stroke.settlingPreview.latest, 1 };
		return stroke.hasLatestModeledResult
			? std::span<const ink::stroke_model::Result>(
				&stroke.latestModeledResult, 1)
			: std::span<const ink::stroke_model::Result>{};
	}

	void UpdateIdleFreezeState(ActiveStroke& stroke, bool rawMoved,
		bool modelSettled, double liveTipDurationSeconds)
	{
		if (rawMoved)
		{
			stroke.visualStableFrameCount = 0;
			stroke.previousL0DrawPoints = stroke.l0DrawPoints;
			return;
		}
		const bool stoppedLongEnough = stroke.logicalInputTime - stroke.lastMovementInputTime >= liveTipDurationSeconds;
		const bool endpointReady = !stroke.endpointAdmission.active ||
			(stroke.endpointAdmission.visualPinned && !stroke.endpointAdmission.recovering);
		if (stoppedLongEnough && modelSettled && endpointReady &&
			AreL0VisualsClose(stroke.l0DrawPoints, stroke.previousL0DrawPoints))
			++stroke.visualStableFrameCount; // 连续多帧几乎不变才认为视觉已经稳定。
		else
			stroke.visualStableFrameCount = 0;
		stroke.previousL0DrawPoints = stroke.l0DrawPoints;
		if (stroke.visualStableFrameCount >= kVisualStableRequiredFrames) stroke.idleFrozen = true; // 冻结后不再持续喂入相同坐标。
	}

	float InterpolateSpeedEraserDiameter(
		const SpeedEraserWidthInterval& interval, double pointTimeSeconds) noexcept
	{
		return SpeedEraser::InterpolateDiameter(interval, pointTimeSeconds);
	}


	bool AppendEraserSizeAnchor(ActiveStroke& stroke, const SpeedEraserWidthInterval& interval)
	{
		if(!interval.reanchor || stroke.realPoints.empty())return false;
		InkPoint anchor=stroke.realPoints.back();
		anchor.r=interval.startDiameter*0.5f;
		if(std::abs(anchor.r-stroke.realPoints.back().r)<=0.001f)return false;
		stroke.realPoints.push_back(anchor); // 保留旧大圆，新增同位小圆后再连接恢复段。
		return true;
	}

	namespace
	{
		InkPoint ConvertModeledResultToInkPoint(ActiveStroke& stroke,
			const ink::stroke_model::Result& result, float inputSpeed,
			const SpeedEraserWidthInterval* speedEraserWidth,
			StrokeWidthEstimator* previewWidth = nullptr)
		{
			auto& width = previewWidth ? *previewWidth : stroke.widthEstimator;
			switch (stroke.widthMode)
			{
			case StrokeWidthMode::Fixed:
				return { result.position.x, result.position.y,
					width.baseDiameter * 0.5f,
					static_cast<float>(result.time.Value()) };
			case StrokeWidthMode::HardwarePressure:
				return width.AppendHardwarePressure(result);
			case StrokeWidthMode::LaserPressure:
				return width.AppendLaserPressure(result);
			case StrokeWidthMode::SpeedEraser:
			{
				const float diameter = speedEraserWidth
					? InterpolateSpeedEraserDiameter(
						*speedEraserWidth, result.time.Value())
					: width.baseDiameter;
				return { result.position.x, result.position.y, diameter * 0.5f,
					static_cast<float>(result.time.Value()) };
			}
			case StrokeWidthMode::SimulatedPressure:
			default:
				return width.Append(result, inputSpeed);
			}
		}

		void PinEndpointGeometry(ActiveStroke& stroke, double endpointTime,
			EndpointAdmissionResult& result)
		{
			EndpointAdmissionState& admission = stroke.endpointAdmission;
			if (admission.visualPinned) return;
			auto& preview = stroke.settlingPreview;
			auto& points = preview.active ? preview.points : stroke.realPoints;
			auto& width = preview.active ? preview.width : stroke.widthEstimator;
			const auto& tail = points.empty() ? stroke.realPoints : points;
			const float radius = !tail.empty()
				? tail.back().r
				: stroke.hasInputStartPoint
					? stroke.inputStartPoint.r
					: width.baseDiameter * 0.5f;
			const float previousPointTime = !tail.empty()
				? tail.back().time : 0.0f;
			const float pointTime = std::isfinite(endpointTime)
				? std::max(static_cast<float>(endpointTime), previousPointTime)
				: previousPointTime;
			const InkPoint endpointPoint{
				admission.endpoint.x, admission.endpoint.y, radius, pointTime };
			const float tailDistance = tail.empty()
				? (std::numeric_limits<float>::infinity)()
				: std::hypot(tail.back().x - admission.endpoint.x,
					tail.back().y - admission.endpoint.y);
			const bool tailMayChange = preview.active || !stroke.hasCommittedGeometry ||
				stroke.committedIndex + 1 < points.size();
			const bool canReplaceTail = !points.empty() &&
				(!stroke.terminalDisplayTime || points.size() > stroke.terminalFirstPoint) &&
				tailDistance <= kVisualStablePositionEpsilonPx && tailMayChange;
			if (canReplaceTail)
				points.back() = endpointPoint;
			else if (tailDistance > kEndpointDirectionEpsilonPx)
				points.push_back(endpointPoint);
			if (stroke.settleEpisode.active && std::isfinite(tailDistance))
			{
				stroke.settleEpisode.pinned = true;
				stroke.settleEpisode.pinJumpPx = std::max(stroke.settleEpisode.pinJumpPx, tailDistance);
			}
			// 已提交尾点若已精确命中 raw endpoint，不再追加第二个同位中心点。
			width.currentDiameter = radius * 2.0f;
			width.lastTime = preview.active ? preview.modelTime : stroke.hasLatestModeledResult
				? stroke.latestModeledResult.time.Value() : pointTime - stroke.modelTimeOffset;
			width.lastPositionX = admission.endpoint.x;
			width.lastPositionY = admission.endpoint.y;
			width.hasSample = true;
			admission.previousDistance = 0.0f;
			admission.visualPinned = true;
			stroke.predictedResults.clear();
			stroke.predictedPoints.clear();
			result.endpointPinned = true;
			result.geometryChanged = canReplaceTail ||
				tailDistance > kEndpointDirectionEpsilonPx;
		}
	}

	void BeginEndpointAdmission(ActiveStroke& stroke,
		DirectX::XMFLOAT2 endpoint) noexcept
	{
		// 新片段在清空 Tracking prediction 前锁存笔锋参考时间；同一片段内重建门禁不前移它。
		if (!stroke.endpointAdmission.active)
			stroke.settlingTaperReferenceTime = std::max(stroke.lastMovementInputTime,
				stroke.predictedPoints.empty() ? stroke.lastMovementInputTime
					: static_cast<double>(stroke.predictedPoints.back().time));
		stroke.predictedResults.clear();
		stroke.predictedPoints.clear();
		if (!std::isfinite(endpoint.x) || !std::isfinite(endpoint.y))
		{
			stroke.endpointAdmission = {};
			return;
		}
		if (stroke.endpointAdmission.active && !stroke.endpointAdmission.recovering &&
			std::hypot(stroke.endpointAdmission.endpoint.x - endpoint.x,
				stroke.endpointAdmission.endpoint.y - endpoint.y) <=
				kEndpointDirectionEpsilonPx)
			return; // 同一停笔/Up 终点重复进入时保留 pinned，避免补出重复中心点。
		stroke.endpointAdmission = {};
		EndpointAdmissionState& admission = stroke.endpointAdmission;
		admission.endpoint = endpoint;
		admission.active = true;
		DirectX::XMFLOAT2 visibleStart = endpoint;
		if (!stroke.realPoints.empty())
			visibleStart = { stroke.realPoints.back().x, stroke.realPoints.back().y };
		else if (stroke.hasInputStartPoint)
			visibleStart = { stroke.inputStartPoint.x, stroke.inputStartPoint.y };
		const float axisX = endpoint.x - visibleStart.x;
		const float axisY = endpoint.y - visibleStart.y;
		admission.previousDistance = std::hypot(axisX, axisY);
		if (admission.previousDistance > kEndpointDirectionEpsilonPx)
		{
			admission.approachDirection = {
				axisX / admission.previousDistance, axisY / admission.previousDistance };
			admission.hasApproachDirection = true;
			return;
		}
		for (size_t index = stroke.realPoints.size(); index > 1; --index)
		{
			const InkPoint& current = stroke.realPoints[index - 1];
			const InkPoint& previous = stroke.realPoints[index - 2];
			const float directionX = current.x - previous.x;
			const float directionY = current.y - previous.y;
			const float directionLength = std::hypot(directionX, directionY);
			if (directionLength <= kEndpointDirectionEpsilonPx) continue;
			admission.approachDirection = {
				directionX / directionLength, directionY / directionLength };
			admission.hasApproachDirection = true;
			break;
		}
	}

	EndpointAdmissionResult AppendEndpointBoundedModeledPoints(
		ActiveStroke& stroke,
		std::span<const ink::stroke_model::Result> modeledResults,
		float inputSpeed, double endpointTime, bool pinEndpointAtEnd)
	{
		EndpointAdmissionResult admissionResult;
		auto& preview = stroke.settlingPreview;
		if (preview.active)
		{
			if (!modeledResults.empty()) preview.latest = modeledResults.back();
			// 同一帧可能接着收到续画包，不能等下一空帧才确认本次变压或推进是否仍停稳。
			preview.settled = IsModeledTipSettled(LatestModeledTip(stroke),
				stroke.endpointAdmission.endpoint, preview.frameIntervalSeconds);
			if (stroke.settleEpisode.active) stroke.settleEpisode.settled = preview.settled;
			pinEndpointAtEnd |= preview.settled;
			if (stroke.motionCaptureEnabled && !stroke.motionCaptureTruncated && !preview.motionTruncated)
			{
				try
				{
					if (preview.motion.size() + stroke.motionCapture.size() + modeledResults.size() > kMotionCaptureLimit)
						preview.motionTruncated = true;
					else preview.motion.insert(preview.motion.end(), modeledResults.begin(), modeledResults.end());
				}
				catch (...) { preview.motionTruncated = true; }
			}
		}
		else CaptureLatestModeledResult(stroke, modeledResults);
		EndpointAdmissionState& admission = stroke.endpointAdmission;
		if (!admission.active) return admissionResult;
		if (admission.visualPinned)
		{
			admissionResult.endpointPinned = true;
			return admissionResult;
		}

		bool shouldPinEndpoint =
			admission.previousDistance <= kVisualStablePositionEpsilonPx;
		for (const ink::stroke_model::Result& modeledResult : modeledResults)
		{
			if (shouldPinEndpoint) break;
			if (!AdvanceTowardEndpoint(admission, modeledResult.position.x, modeledResult.position.y,
				admission.previousDistance, preview.active))
			{
				shouldPinEndpoint = true;
				break;
			}
			++admissionResult.acceptedResultCount;
		}

		for (size_t index = 0; index < admissionResult.acceptedResultCount; ++index)
		{
			InkPoint point = ConvertModeledResultToInkPoint(
				stroke, modeledResults[index], inputSpeed, nullptr, preview.active ? &preview.width : nullptr);
			if (stroke.useDisplayTime)
				point.time = static_cast<float>(std::min(
					modeledResults[index].time.Value() + stroke.modelTimeOffset, endpointTime));
			(preview.active ? preview.points : stroke.realPoints).push_back(point);
		}
		admissionResult.geometryChanged = admissionResult.acceptedResultCount > 0;
		if (shouldPinEndpoint || pinEndpointAtEnd)
			PinEndpointGeometry(stroke, endpointTime, admissionResult);
		return admissionResult;
	}

	void ClearEndpointAdmission(ActiveStroke& stroke) noexcept
	{
		stroke.endpointAdmission = {};
	}

	namespace
	{
		// 停住后抬笔时最多再原地收敛这么多帧。
		constexpr int kPenTerminalMaxFrames = 12;
		// 追赶曲线的采样间距（px）与点数上限。
		constexpr float kPenTerminalCurveSpacingPx = 2.0f;
		constexpr int kPenTerminalCurveMaxPoints = 96;
		// 估计运动时两个输入点至少相隔这么远才算不同位置。
		constexpr float kPenTerminalDistinctPx = 0.5f;
		// 估速至少回看这么长时间：抬笔包与前一个包的时间差可能不到 1 ms，只用最后两点会把速度高估一个量级。
		constexpr double kPenTerminalSpeedWindowSeconds = 0.012;

		struct PenTerminalMotion
		{
			bool valid = false;
			float speed = 0.0f;     // px/s
			float direction = 0.0f; // 抬笔点处的运动方向（弧度）
		};

		// 用抬笔前最后几个位置不同的真实输入点（含抬笔点）估计速度和方向。
		PenTerminalMotion EstimatePenTerminalMotion(const ActiveStroke& stroke) noexcept
		{
			PenTerminalMotion motion;
			TailRawSample picked[6] = {};
			size_t count = 0;
			for (size_t index = stroke.tailRawCount; index > 0 && count < 6; --index)
			{
				const auto& sample = stroke.tailRawSamples[index - 1];
				if (count)
				{
					auto& newer = picked[count - 1];
					if (!(sample.physicalTime < newer.physicalTime)) continue;
					if (std::hypot(sample.position.x - newer.position.x, sample.position.y - newer.position.y) <= kPenTerminalDistinctPx)
					{
						// 同一位置的连续报点（抬笔点常与最后一个 Move 同位置）取最早的那个时间，否则速度会被低估。
						newer.physicalTime = sample.physicalTime;
						continue;
					}
				}
				picked[count++] = sample;
			}
			if (count < 2) return motion;
			const auto& c = picked[0];
			const auto& b = picked[1];
			const float lastX = c.position.x - b.position.x, lastY = c.position.y - b.position.y;
			// 沿折线向前累计，直到时间跨度够长再求平均速度。
			double path = 0.0, span = 0.0;
			size_t windowIndex = 1;
			for (size_t index = 1; index < count; ++index)
			{
				path += std::hypot(picked[index - 1].position.x - picked[index].position.x,
					picked[index - 1].position.y - picked[index].position.y);
				span = c.physicalTime - picked[index].physicalTime;
				windowIndex = index;
				if (span >= kPenTerminalSpeedWindowSeconds) break;
			}
			motion.speed = span > 0.0 ? static_cast<float>(path / span) : 0.0f;
			// 方向也按同一时间窗取：最后一段常常只有一两像素，是抬笔时的抖动，方向不可信。
			const float windowX = c.position.x - picked[windowIndex].position.x, windowY = c.position.y - picked[windowIndex].position.y;
			motion.direction = std::hypot(windowX, windowY) > kPenTerminalDistinctPx
				? std::atan2(windowY, windowX) : std::atan2(lastY, lastX);
			if (!std::isfinite(motion.speed) || !std::isfinite(motion.direction)) return motion;
			motion.valid = true;
			return motion;
		}

		// 逐点并入续写缓冲，直到越过“过抬笔点、垂直于运动方向”的终点线；越线处线性插值出最后一点。
		struct PenTerminalCut
		{
			DirectX::XMFLOAT2 rawUp = {};
			float tangentX = 1.0f, tangentY = 0.0f;
			float previousX = 0.0f, previousY = 0.0f, previousAlong = 0.0f;
			double previousTime = 0.0;
			float Along(float x, float y) const noexcept { return (x - rawUp.x) * tangentX + (y - rawUp.y) * tangentY; }
			// 返回 true 表示已经到达终点线（或遇到非法点），之后的输出全部丢弃。
			bool Append(std::span<const ink::stroke_model::Result> results, std::vector<ink::stroke_model::Result>& output)
			{
				using namespace ink::stroke_model;
				for (const Result& result : results)
				{
					if (!std::isfinite(result.position.x) || !std::isfinite(result.position.y)) return true;
					const float currentAlong = Along(result.position.x, result.position.y);
					if (currentAlong >= 0.0f)
					{
						const float fraction = std::clamp(-previousAlong / (currentAlong - previousAlong), 0.0f, 1.0f);
						Result last = result;
						last.position = Vec2(previousX + (result.position.x - previousX) * fraction,
							previousY + (result.position.y - previousY) * fraction);
						last.time = Time(previousTime + (result.time.Value() - previousTime) * fraction);
						if (fraction > 0.0f) output.push_back(last);
						return true;
					}
					output.push_back(result);
					previousX = result.position.x; previousY = result.position.y;
					previousTime = result.time.Value(); previousAlong = currentAlong;
				}
				return false;
			}
		};

		// 没有到达终点线时只保留一直在接近抬笔点的那一段，避免方向不准时把笔迹带偏。
		void KeepApproachingPrefix(const ActiveStroke& stroke, DirectX::XMFLOAT2 rawUp,
			std::vector<ink::stroke_model::Result>& output)
		{
			float bestDistance = std::hypot(stroke.realPoints.back().x - rawUp.x, stroke.realPoints.back().y - rawUp.y);
			size_t keep = 0;
			for (; keep < output.size(); ++keep)
			{
				const float distance = std::hypot(output[keep].position.x - rawUp.x, output[keep].position.y - rawUp.y);
				if (!(distance < bestDistance)) break;
				bestDistance = distance;
			}
			output.resize(keep);
		}

		// 没有预测可用时自己生成追赶段：一条三次曲线，从模型笔尖出发并沿用它当前的运动方向，
		// 到真实抬笔点结束并对齐抬笔时的运动方向。只补“笔尖到抬笔点”这段还没画出来的路程，不改已经画出的笔迹。
		// 不再让 modeler 去追静止的抬笔点（会甩到弯道外侧），也不向前喂虚拟输入（遇到小勾会向外鼓出一截）。
		void BuildCurvePenTerminalContinuation(ActiveStroke& stroke, const PenTerminalCut& cut)
		{
			using namespace ink::stroke_model;
			auto& output = stroke.terminalContinuation;
			const float startX = cut.previousX, startY = cut.previousY;
			const float chord = std::hypot(cut.rawUp.x - startX, cut.rawUp.y - startY);
			if (!(chord > 0.05f)) return;
			// 起点方向：模型笔尖的速度；速度为零时退回最近一段笔迹的方向，再不行就指向抬笔点。
			float startDirectionX = 0.0f, startDirectionY = 0.0f;
			if (stroke.hasLatestModeledResult)
			{
				startDirectionX = stroke.latestModeledResult.velocity.x;
				startDirectionY = stroke.latestModeledResult.velocity.y;
			}
			for (size_t index = stroke.realPoints.size(); index > 1 &&
				!(std::hypot(startDirectionX, startDirectionY) > 1e-3f); --index)
			{
				startDirectionX = stroke.realPoints[index - 1].x - stroke.realPoints[index - 2].x;
				startDirectionY = stroke.realPoints[index - 1].y - stroke.realPoints[index - 2].y;
			}
			float startLength = std::hypot(startDirectionX, startDirectionY);
			if (!(startLength > 1e-3f) || !std::isfinite(startLength))
			{
				startDirectionX = cut.rawUp.x - startX; startDirectionY = cut.rawUp.y - startY; startLength = chord;
			}
			// 两端切向量的长度都取弦长：曲线贴近弦又保持两端方向，不会绕圈。
			const float startTangentX = startDirectionX / startLength * chord, startTangentY = startDirectionY / startLength * chord;
			const float endTangentX = cut.tangentX * chord, endTangentY = cut.tangentY * chord;
			const int count = std::clamp(static_cast<int>(std::ceil(chord / kPenTerminalCurveSpacingPx)), 4, kPenTerminalCurveMaxPoints);
			Result sample = stroke.hasLatestModeledResult ? stroke.latestModeledResult : Result{};
			output.reserve(static_cast<size_t>(count));
			for (int index = 1; index <= count; ++index)
			{
				const float t = static_cast<float>(index) / count, t2 = t * t, t3 = t2 * t;
				const float h00 = 2 * t3 - 3 * t2 + 1, h10 = t3 - 2 * t2 + t, h01 = -2 * t3 + 3 * t2, h11 = t3 - t2;
				const float x = h00 * startX + h10 * startTangentX + h01 * cut.rawUp.x + h11 * endTangentX;
				const float y = h00 * startY + h10 * startTangentY + h01 * cut.rawUp.y + h11 * endTangentY;
				// 末点直接取真实抬笔点，避免浮点舍入留下亚像素差。
				sample.position = index == count ? Vec2(cut.rawUp.x, cut.rawUp.y) : Vec2(x, y);
				sample.time = Time(cut.previousTime + 1e-4 * index);
				output.push_back(sample);
			}
		}

		// 直接采用预测器给出的追赶段：它从模型笔尖按当前速度方向出发、平滑接到估计的真实笔尖位置，
		// 也是书写时屏幕上已经显示的那一段，抬笔后笔迹不会跳动。Predict 不改变 modeler 状态。
		bool BuildPredictedPenTerminalContinuation(ActiveStroke& stroke, PenTerminalCut cut)
		{
			std::vector<ink::stroke_model::Result> predicted;
			if (!stroke.modeler.Predict(predicted).ok() || predicted.empty()) return false;
			auto& output = stroke.terminalContinuation;
			if (!cut.Append(predicted, output)) KeepApproachingPrefix(stroke, cut.rawUp, output);
			return !output.empty();
		}

		// 停住或慢速抬笔：让笔尖在抬笔点原地继续收敛（等同把停笔收敛一次做完），经门禁过滤后钉到真实抬笔点。
		EndpointAdmissionResult SettlePenTerminalAtEndpoint(ActiveStroke& stroke,
			std::span<const ink::stroke_model::Result> results, DirectX::XMFLOAT2 rawUp,
			const ink::stroke_model::Input& upMoveInput, float inputSpeed, double frameIntervalSeconds)
		{
			using namespace ink::stroke_model;
			BeginEndpointAdmission(stroke, rawUp);
			EndpointAdmissionResult total = AppendEndpointBoundedModeledPoints(stroke, results,
				inputSpeed, stroke.lastMovementInputTime, false);
			if (!stroke.endpointAdmission.visualPinned && stroke.endpointAdmission.active &&
				std::isfinite(rawUp.x) && std::isfinite(rawUp.y) && frameIntervalSeconds > 0.0)
			{
				std::vector<Result> step;
				stroke.modeler.Save();
				for (int frame = 1; frame <= kPenTerminalMaxFrames && !stroke.endpointAdmission.visualPinned; ++frame)
				{
					Input next = upMoveInput;
					next.event_type = Input::EventType::kMove;
					next.position = Vec2(rawUp.x, rawUp.y);
					next.time = Time(upMoveInput.time.Value() + frame * frameIntervalSeconds);
					step.clear();
					if (!stroke.modeler.Update(next, step).ok() || step.empty()) break;
					const auto accepted = AppendEndpointBoundedModeledPoints(stroke, step,
						-1.0f, stroke.lastMovementInputTime, false);
					total.acceptedResultCount += accepted.acceptedResultCount;
					if (!accepted.acceptedResultCount) break; // 门禁已不再接纳：再喂也只是原地打转。
				}
				stroke.modeler.Restore();
			}
			const auto pinned = AppendEndpointBoundedModeledPoints(stroke, {}, -1.0f, stroke.lastMovementInputTime, true);
			total.endpointPinned = pinned.endpointPinned;
			return total;
		}
	}

	void BeginPenSettlingPreview(ActiveStroke& stroke, DirectX::XMFLOAT2 endpoint,
		double lastModelTime, double frameIntervalSeconds)
	{
		auto& preview = stroke.settlingPreview;
		if (stroke.endpointAdmission.active || !std::isfinite(endpoint.x) || !std::isfinite(endpoint.y)) return;
		// 进入试算的第一帧也可能丢失预测。保留上一帧可安全显示的连续部分，不把已越线的末点带入。
		preview.visibleTail = stroke.predictedPoints;
		BeginEndpointAdmission(stroke, endpoint);
		const auto& gate = stroke.endpointAdmission;
		float distance = gate.previousDistance;
		for (size_t i = 0; i < preview.visibleTail.size(); ++i)
		{
			auto& point = preview.visibleTail[i];
			if (AdvanceTowardEndpoint(gate, point.x, point.y, distance, true)) continue;
			const float dx = point.x - endpoint.x, dy = point.y - endpoint.y;
			if (std::hypot(dx, dy) <= kVisualStablePositionEpsilonPx || (gate.hasApproachDirection &&
				dx * gate.approachDirection.x + dy * gate.approachDirection.y > 0.0f))
			{
				// 运动预测已越线时直接回到停点，避免先缩到后方再弹回来。
				point.x = endpoint.x;
				point.y = endpoint.y;
				++i;
			}
			preview.visibleTail.resize(i);
			break;
		}
		stroke.modeler.Save();
		preview.active = true;
		preview.settled = false;
		preview.modelTime = lastModelTime;
		preview.frameIntervalSeconds = frameIntervalSeconds;
		preview.width = stroke.widthEstimator;
		preview.latest = stroke.latestModeledResult;
		preview.motionTruncated = false;
	}

	bool UpdatePenSettlingStylus(ActiveStroke& stroke, ink::stroke_model::Input input)
	{
		auto& preview = stroke.settlingPreview;
		// 间隔过长时交回长停分支压缩时钟。原地连续变压不会无限累积试算输入。
		if (!preview.active || input.time.Value() >= stroke.lastMovementInputTime + kPenLongStopSeconds)
			return false;
		const auto sample = input;
		input.time = ink::stroke_model::Time(std::max(input.time.Value() - stroke.modelTimeOffset,
			preview.modelTime + .000001));
		stroke.modelScratch.clear();
		if (!stroke.modeler.Update(input, stroke.modelScratch).ok()) return false;
		preview.stylusInputs.push_back(sample);
		preview.modelTime = input.time.Value();
		AppendEndpointBoundedModeledPoints(stroke, stroke.modelScratch, -1.0f, stroke.lastMovementInputTime);
		stroke.idleFrozen = false;
		stroke.visualStableFrameCount = 0;
		return true;
	}

	bool ResolvePenSettlingPreview(ActiveStroke& stroke, DirectX::XMFLOAT2 position,
		double realTime, bool terminal, double& lastModelTime)
	{
		auto& preview = stroke.settlingPreview;
		if (!preview.active) return false;
		const auto endpoint = stroke.endpointAdmission.endpoint;
		const bool stoppedAtUp = terminal &&
			std::hypot(position.x - endpoint.x, position.y - endpoint.y) <= kPenTerminalDistinctPx;
		const bool longStop = preview.settled && realTime >= stroke.lastMovementInputTime + kPenLongStopSeconds;
		const bool restore = !stoppedAtUp && !longStop;
		// 必须先结束试算：抬笔收尾也会用到模型唯一的 Save 槽。
		if (restore)
		{
			stroke.modeler.Restore();
			stroke.settleEpisode.restored = true;
			ClearEndpointAdmission(stroke);
			// 试算用过的同点包中只重放真实笔状态，合成的静止输入一律丢弃。
			for (auto sample : preview.stylusInputs)
			{
				const double physical = sample.time.Value();
				sample.time = ink::stroke_model::Time(std::max(physical - stroke.modelTimeOffset, lastModelTime + .000001));
				const size_t first = stroke.modeledResults.size();
				if (!stroke.modeler.Update(sample, stroke.modeledResults).ok())
				{
					if (stroke.motionCaptureEnabled) stroke.motionCaptureTruncated = true;
					continue;
				}
				RecordPenTailRawInput(stroke, { sample.position.x, sample.position.y }, physical);
				CaptureModelOutputs(stroke, std::span(stroke.modeledResults).subspan(first), MotionCapturePhase::Move);
				AppendNewModeledPoints(stroke, -1.0f);
				lastModelTime = sample.time.Value();
			}
			stroke.idleFrozen = false;
			stroke.visualStableFrameCount = 0;
		}
		else
		{
			// 确认停顿才把受限尾段交给正式几何；所有时间仍沿用该段对应的模型轴。
			// 原地变压已进模型，只补记原始位置与物理时间，必须早于试算末端边界。
			for (const auto& sample : preview.stylusInputs)
				RecordPenTailRawInput(stroke, { sample.position.x, sample.position.y }, sample.time.Value());
			// 迟到的抬笔包可能早于上一试算帧，边界不得把真实 Up 当成倒序样本挡掉。
			RecordPenTailModelBoundary(stroke, std::min(realTime, preview.modelTime + stroke.modelTimeOffset));
			stroke.realPoints.insert(stroke.realPoints.end(), preview.points.begin(), preview.points.end());
			stroke.widthEstimator = preview.width;
			stroke.latestModeledResult = preview.latest;
			stroke.hasLatestModeledResult = true;
			CaptureModelOutputs(stroke, preview.motion, MotionCapturePhase::Settle);
			stroke.motionCaptureTruncated |= preview.motionTruncated;
			lastModelTime = preview.modelTime;
			stroke.modelClockStopped = preview.settled;
		}
		preview.active = false;
		preview.motionTruncated = false;
		preview.points.clear();
		preview.motion.clear();
		preview.visibleTail.clear();
		preview.stylusInputs.clear();
		stroke.predictedResults.clear();
		stroke.predictedPoints.clear();
		return restore;
	}

	PenTerminalResult AppendPenTerminalMovePoints(ActiveStroke& stroke,
		std::span<const ink::stroke_model::Result> results, DirectX::XMFLOAT2 rawUp,
		const ink::stroke_model::Input& upMoveInput, float inputSpeed,
		double frameIntervalSeconds, float dpiScale)
	{
		PenTerminalResult terminal;
		stroke.terminalContinuation.clear();
		stroke.terminalContinuationFirstPoint.reset();
		stroke.terminalContinuationFrames = 0;
		stroke.terminalContinuationEndGap = 0.0f;
		(void)dpiScale;
		const PenTerminalMotion motion = EstimatePenTerminalMotion(stroke);
		stroke.terminalContinuationSpeed = motion.speed;
		stroke.terminalContinuationTurnRate = 0.0f;
		const bool finiteUp = std::isfinite(rawUp.x) && std::isfinite(rawUp.y);
		// 只有真的停在抬笔点才算“已停住”。报点间隙也会触发停笔判定，随后抬笔点却在远处：
		// 那是运动中抬笔，不能从落后的笔尖直接钉一条长直线过去。
		const bool stoppedAtUp = stroke.endpointAdmission.active && finiteUp &&
			std::hypot(stroke.endpointAdmission.endpoint.x - rawUp.x,
				stroke.endpointAdmission.endpoint.y - rawUp.y) <= kPenTerminalDistinctPx;
		if (stoppedAtUp || !finiteUp)
		{
			const auto accepted = SettlePenTerminalAtEndpoint(stroke, results, rawUp, upMoveInput,
				inputSpeed, frameIntervalSeconds);
			terminal.decision = stroke.terminalDecision = PenTerminalDecision::Settled;
			terminal.acceptedResultCount = accepted.acceptedResultCount;
			terminal.endpointPinned = accepted.endpointPinned;
			return terminal;
		}
		if (stroke.endpointAdmission.active) ClearEndpointAdmission(stroke);
		// 运动中抬笔：抬笔点 Move 的输出按普通移动并入，不过门禁、不钉到抬笔点。
		CaptureLatestModeledResult(stroke, results);
		stroke.predictedResults.clear();
		stroke.predictedPoints.clear();
		for (const auto& result : results)
		{
			if (!std::isfinite(result.position.x) || !std::isfinite(result.position.y)) break;
			InkPoint point = ConvertModeledResultToInkPoint(stroke, result, inputSpeed, nullptr);
			if (stroke.useDisplayTime)
				point.time = static_cast<float>(std::min(result.time.Value() +
					stroke.modelTimeOffset, stroke.lastMovementInputTime));
			stroke.realPoints.push_back(point);
			++terminal.acceptedResultCount;
		}
		bool continued = false;
		if (!stroke.realPoints.empty() && frameIntervalSeconds > 0.0)
		{
			PenTerminalCut cut;
			cut.rawUp = rawUp;
			cut.previousX = stroke.realPoints.back().x; cut.previousY = stroke.realPoints.back().y;
			cut.previousTime = stroke.hasLatestModeledResult ? stroke.latestModeledResult.time.Value() : upMoveInput.time.Value();
			// 终点线的法向取抬笔时的运动方向；估不出来时取“笔尖指向抬笔点”的方向。
			float tangentX = motion.valid ? std::cos(motion.direction) : rawUp.x - cut.previousX;
			float tangentY = motion.valid ? std::sin(motion.direction) : rawUp.y - cut.previousY;
			const float tangentLength = std::hypot(tangentX, tangentY);
			if (tangentLength > 0.0f)
			{
				cut.tangentX = tangentX / tangentLength; cut.tangentY = tangentY / tangentLength;
				cut.previousAlong = cut.Along(cut.previousX, cut.previousY);
				const float gapX = rawUp.x - cut.previousX, gapY = rawUp.y - cut.previousY;
				const float gap = std::hypot(gapX, gapY);
				// 模型笔尖的运动方向与“指向抬笔点”的夹角余弦：小于 -0.5 说明要掉头才能到抬笔点。
				float reverseCosine = 1.0f;
				if (stroke.hasLatestModeledResult && gap > 0.0f)
				{
					const float velocityX = stroke.latestModeledResult.velocity.x, velocityY = stroke.latestModeledResult.velocity.y;
					const float tipSpeed = std::hypot(velocityX, velocityY);
					if (tipSpeed > 1e-3f) reverseCosine = (velocityX * gapX + velocityY * gapY) / (tipSpeed * gap);
				}
				if (!(gap > kPenTerminalDistinctPx)) continued = true; // 笔尖已经在抬笔点上，没有要补的路程。
				// 抬笔瞬间笔尖常会回跳一两像素：需要掉头且距离不超过笔宽时不去追它，否则末端会多出一个小回钩。
				else if (reverseCosine < -0.5f && gap <= stroke.widthEstimator.baseDiameter) continued = true;
				else if (!(cut.previousAlong < 0.0f))
				{
					// 按估计方向笔尖已越过终点线，可离抬笔点还有距离：估计方向不可靠，改为直接朝抬笔点收尾。
					cut.tangentX = gapX / gap; cut.tangentY = gapY / gap;
					cut.previousAlong = cut.Along(cut.previousX, cut.previousY);
					BuildCurvePenTerminalContinuation(stroke, cut);
					continued = true;
				}
				// 有预测就按预测走（与书写时屏幕上显示的一致）；关闭预测或预测器给不出结果时用自己的追赶曲线。
				else if (stroke.predictionMode == InkPredictionMode::Kalman &&
					BuildPredictedPenTerminalContinuation(stroke, cut))
				{
					continued = true;
					stroke.terminalContinuationFrames = 1; // 诊断：1=采用预测，0=追赶曲线。
				}
				else
				{
					stroke.terminalContinuation.clear();
					BuildCurvePenTerminalContinuation(stroke, cut);
					continued = true;
				}
			}
		}
		if (continued)
		{
			const float endX = stroke.terminalContinuation.empty() ? stroke.realPoints.back().x : stroke.terminalContinuation.back().position.x;
			const float endY = stroke.terminalContinuation.empty() ? stroke.realPoints.back().y : stroke.terminalContinuation.back().position.y;
			stroke.terminalContinuationEndGap = std::hypot(endX - rawUp.x, endY - rawUp.y);
			terminal.decision = stroke.terminalDecision = PenTerminalDecision::Continued;
			return terminal;
		}
		// 笔尖与抬笔点重合到无法定方向：直接钉到真实抬笔点。
		stroke.terminalContinuation.clear();
		const auto accepted = SettlePenTerminalAtEndpoint(stroke, {}, rawUp, upMoveInput, -1.0f, frameIntervalSeconds);
		terminal.acceptedResultCount += accepted.acceptedResultCount;
		terminal.endpointPinned = accepted.endpointPinned;
		terminal.decision = stroke.terminalDecision = PenTerminalDecision::Settled;
		return terminal;
	}

	void CommitPenTerminalContinuation(ActiveStroke& stroke)
	{
		if (stroke.terminalContinuation.empty()) return;
		const size_t first = stroke.realPoints.size();
		for (const auto& result : stroke.terminalContinuation)
		{
			// 与抬笔追加点同一套换算：不更新速度估计，时间夹到最后一次真实移动，笔锋长度不因续写而变化。
			InkPoint point = ConvertModeledResultToInkPoint(stroke, result, -1.0f, nullptr);
			if (stroke.useDisplayTime)
				point.time = static_cast<float>(std::min(result.time.Value() +
					stroke.modelTimeOffset, stroke.lastMovementInputTime));
			stroke.realPoints.push_back(point);
		}
		stroke.terminalContinuation.clear();
		if (stroke.realPoints.size() > first) stroke.terminalContinuationFirstPoint = first;
	}

	double ResolvePenModelInputTime(ActiveStroke& stroke, double realTime,
		double lastModelTime, const StrokeTimingProfile& profile) noexcept
	{
		const double requested = realTime - stroke.modelTimeOffset;
		const double next = stroke.modelClockStopped
			? std::min(requested, lastModelTime + 1.0 / profile.target_fps)
			: BoundPenModelTime(requested, lastModelTime, profile);
		// 只压缩模型时间。真实报点的 QPC 仍用于笔锋、速度和停顿判断。
		if (next < requested) stroke.modelTimeOffset = realTime - next;
		stroke.modelClockStopped = false;
		return std::max(next, lastModelTime + 0.000001);
	}

	void AppendRecoveryModeledPoints(ActiveStroke& stroke,
		std::span<const ink::stroke_model::Result> results,
		DirectX::XMFLOAT2 rawEndpoint, float inputSpeed)
	{
		CaptureLatestModeledResult(stroke, results);
		if (stroke.realPoints.empty()) return;
		auto& gate = stroke.endpointAdmission;
		if (!gate.recovering)
		{
			gate.recovering = true;
			gate.recoveryOrigin = stroke.realPoints.empty() ? gate.endpoint :
				DirectX::XMFLOAT2{ stroke.realPoints.back().x, stroke.realPoints.back().y };
		}
		const float dx = rawEndpoint.x - gate.recoveryOrigin.x;
		const float dy = rawEndpoint.y - gate.recoveryOrigin.y;
		const float length = std::hypot(dx, dy);
		if (length <= kEndpointDirectionEpsilonPx) return;
		const float ux = dx / length, uy = dy / length;
		bool accepted = false;
		bool safeTail = false;
		for (const auto& result : results)
		{
			const float x = result.position.x - gate.recoveryOrigin.x;
			const float y = result.position.y - gate.recoveryOrigin.y;
			const float along = x * ux + y * uy;
			const float distance = std::hypot(x, y);
			const auto& previous = stroke.realPoints.back();
			const float step = (result.position.x - previous.x) * ux +
				(result.position.y - previous.y) * uy;
			safeTail = std::isfinite(along) && std::isfinite(distance) &&
				along > 0.0f && along <= length + kVisualStablePositionEpsilonPx &&
				distance <= length + kVisualStablePositionEpsilonPx &&
				step > kEndpointDirectionEpsilonPx &&
				result.velocity.x * ux + result.velocity.y * uy >= 0.0f;
			if (!safeTail)
			{
				if (stroke.settleEpisode.active) ++stroke.settleEpisode.recoveryDropped;
				continue; // 旧惯性前缀可以丢弃；安全后缀仍能解除门禁。
			}
			InkPoint point = ConvertModeledResultToInkPoint(stroke, result, inputSpeed, nullptr);
			if (stroke.useDisplayTime)
				point.time = static_cast<float>(std::min(result.time.Value() +
					stroke.modelTimeOffset, stroke.lastMovementInputTime));
			stroke.realPoints.push_back(point);
			accepted = true;
		}
		if (accepted && safeTail) ClearEndpointAdmission(stroke);
	}

	void AppendNewModeledPoints(ActiveStroke& stroke, float inputSpeed,
		const SpeedEraserWidthInterval* speedEraserWidth)
	{
		CaptureLatestModeledResult(stroke, stroke.modeledResults);
		if(stroke.widthMode==StrokeWidthMode::SpeedEraser && speedEraserWidth &&
			stroke.convertedResultCount<stroke.modeledResults.size())
			AppendEraserSizeAnchor(stroke,*speedEraserWidth);
		for (size_t index = stroke.convertedResultCount; index < stroke.modeledResults.size(); ++index)
		{
			const auto& result = stroke.modeledResults[index];
			InkPoint point = ConvertModeledResultToInkPoint(
				stroke, result, inputSpeed, speedEraserWidth);
			if (stroke.useDisplayTime)
				point.time = static_cast<float>(std::min(result.time.Value() +
					stroke.modelTimeOffset, stroke.lastMovementInputTime));
			if (stroke.highlighter && stroke.realPoints.empty() && stroke.hasInputStartPoint)
			{
				point.x = stroke.inputStartPoint.x;
				point.y = stroke.inputStartPoint.y; // 长笔画和最终短划共用完全相同的按下起点。
			}
			if (stroke.highlighter && !stroke.realPoints.empty())
			{
				const float deltaX = point.x - stroke.realPoints.back().x;
				const float deltaY = point.y - stroke.realPoints.back().y;
				const float pointDistance = std::hypot(deltaX, deltaY);
				if (pointDistance <= kHighlighterDuplicateDistancePx) continue; // 亚像素抖动累计到 0.25px 后再生成 sweep。
			}
			stroke.realPoints.push_back(point);
		}
		stroke.convertedResultCount = stroke.modeledResults.size(); // 记录已转换位置，下一帧只处理增量。
	}

	void RebuildPredictedPoints(ActiveStroke& stroke)
	{
		stroke.predictedPoints.clear();
		const auto& preview = stroke.settlingPreview;
		const float predictedRadius = !preview.points.empty() ? preview.points.back().r : !stroke.realPoints.empty()
			? stroke.realPoints.back().r : stroke.widthEstimator.baseDiameter * 0.5f;
		// 停住阶段的预测只提供位置：时间夹到锁存的参考时间，笔锋回看窗口与年龄不随它前移。
		// 恢复期已有真实移动，按正常 Tracking 时间处理。
		const bool settlingPrediction = stroke.endpointAdmission.active &&
			!stroke.endpointAdmission.recovering && !stroke.terminalDisplayTime;
		// 预测器只预测几何位置，笔宽继承最后真实输入，避免预测速度变化造成尾部回粗。
		for (const auto& result : stroke.predictedResults)
		{
			const double predictedTime = result.time.Value() + stroke.modelTimeOffset;
			InkPoint point{ result.position.x, result.position.y, predictedRadius,
				static_cast<float>(settlingPrediction
					? std::min(predictedTime, stroke.settlingTaperReferenceTime) : predictedTime) };
			if (stroke.highlighter)
			{
				const InkPoint* previous = !stroke.predictedPoints.empty() ? &stroke.predictedPoints.back()
					: !stroke.realPoints.empty() ? &stroke.realPoints.back() : nullptr;
				if (previous && std::hypot(point.x - previous->x, point.y - previous->y) <=
					kHighlighterDuplicateDistancePx) continue;
			}
			stroke.predictedPoints.push_back(point);
		}
	}

	double GetPredictionDurationSeconds(const ActiveStroke& stroke)
	{
		if (stroke.realPoints.empty() || stroke.predictedPoints.empty()) return 0.0;
		return std::max(0.0, static_cast<double>(stroke.predictedPoints.back().time - stroke.realPoints.back().time));
	}

	void RebuildL0DrawPoints(ActiveStroke& stroke, double liveTipDurationSeconds,
		StrokeShape shape, int width, int height)
	{
		stroke.l0DrawPoints.clear();
		stroke.l0HighlighterGeometry.primitives.clear();
		stroke.l0HighlighterGeometry.bounds = {};
		if (!stroke.realPoints.empty())
		{
			const size_t startIndex = std::min(stroke.committedIndex, stroke.realPoints.size() - 1);
			stroke.l0DrawPoints.insert(stroke.l0DrawPoints.end(), stroke.realPoints.begin() + startIndex, stroke.realPoints.end());
		}
		if (stroke.highlighter)
		{
			if (stroke.l0DrawPoints.empty() && stroke.hasInputStartPoint)
				stroke.l0DrawPoints.push_back(stroke.inputStartPoint); // Down 当帧直接显示居中的竖直点击矩形。
			stroke.l0DrawPoints.insert(stroke.l0DrawPoints.end(),
				stroke.predictedPoints.begin(), stroke.predictedPoints.end());
			RebuildHighlighterGeometry(stroke.l0DrawPoints, stroke.l0HighlighterGeometry);
			stroke.currentL0Rect = ClampRectToCanvas(stroke.l0HighlighterGeometry.bounds, width, height);
			return;
		}
		auto& preview = stroke.settlingPreview;
		const size_t start = stroke.l0DrawPoints.size();
		if (preview.active)
			stroke.l0DrawPoints.insert(stroke.l0DrawPoints.end(), preview.points.begin(), preview.points.end());
		stroke.l0DrawPoints.insert(stroke.l0DrawPoints.end(), stroke.predictedPoints.begin(), stroke.predictedPoints.end()); // 预测点只放在 L0，便于下一帧擦除重画。
		if (preview.active && !stroke.l0DrawPoints.empty())
		{
			// 试算与预测均不越过停点平面，钉到目标时不会后退。此前若预测缩短，复用整段未收尖的显示路径。
			const auto& gate = stroke.endpointAdmission;
			bool keepPrevious = false;
			if (!preview.visibleTail.empty() && !gate.visualPinned)
			{
				const InkPoint& last = preview.visibleTail.back();
				const InkPoint& tip = stroke.l0DrawPoints.back();
				const float forward = (tip.x - last.x) * gate.approachDirection.x +
					(tip.y - last.y) * gate.approachDirection.y;
				keepPrevious = forward < 0.0f || std::hypot(tip.x - gate.endpoint.x, tip.y - gate.endpoint.y) >
					std::hypot(last.x - gate.endpoint.x, last.y - gate.endpoint.y);
			}
			if (keepPrevious)
			{
				stroke.l0DrawPoints.resize(start);
				stroke.l0DrawPoints.insert(stroke.l0DrawPoints.end(), preview.visibleTail.begin(), preview.visibleTail.end());
			}
			else preview.visibleTail.assign(stroke.l0DrawPoints.begin() + start, stroke.l0DrawPoints.end());
		}
		stroke.liveTipLength = ApplyLiveTipTaper(stroke.l0DrawPoints, liveTipDurationSeconds, stroke, true);
		stroke.liveTipMovementTime = stroke.lastMovementInputTime;
		stroke.liveTipDisplayTime = ResolvePenDisplayTime(stroke);
		EnforceCapsuleTangency(stroke.l0DrawPoints); // 笔锋只做公切线安全投影，不再套用稳定笔宽时间限速。
		stroke.currentL0Rect = RectFromStrokeOrDotPoints(stroke.l0DrawPoints, width, height, shape); // 单点含右伸短胶囊
	}

	namespace
	{
		void RestartL1WriteRegion(ActiveStroke& stroke, bool layerWasEmpty) noexcept
		{
			// 首批上传失败也可能留下部分像素，重试时只有确定层已清空才能丢掉这次记录。
			if (!layerWasEmpty && !stroke.l1WriteRegionKnown) return;
			stroke.l1WriteRegion.Clear();
			stroke.l1WriteRegionKnown = true;
		}
	}

	LiveRasterSubmission CommitStablePrefixToL1(ActiveStroke& stroke, double liveTipDurationSeconds,
		double predictionDurationSeconds, DirectX::XMFLOAT4 color, StrokeShape shape,
		InkRenderer& renderer, int width, int height)
	{
		if (stroke.realPoints.size() < 2) return {};
		size_t protectedStartIndex = ink_prediction_detail::FindProtectedStartIndex(
			stroke.realPoints, liveTipDurationSeconds + predictionDurationSeconds); // 尾部和预测窗口内的点暂不落到 L1。
		if (protectedStartIndex <= stroke.committedIndex) return {};

		const size_t stableStartIndex = stroke.committedIndex;
		const std::span<const InkPoint> stablePoints(
			stroke.realPoints.data() + stableStartIndex,
			protectedStartIndex - stableStartIndex + 1);
		// 绑定前先算出写域并声明，L1 的局部清除与“空层”判断才有依据；范围为空时不写任何画布内像素。
		const uint64_t stableLayerEpoch = renderer.StableLayerEpoch();
		const bool stableLayerWasEmpty = renderer.OperatorLayerEmpty(renderer.layerL1);
		const bool stableLayerContactOwned = renderer.StableLayerContactOwned();
		const bool restart = !stroke.hasCommittedGeometry;
		if (restart) RestartL1WriteRegion(stroke, stableLayerWasEmpty);
		RECT dirty = {};
		if (stroke.highlighter)
		{
			RebuildHighlighterGeometry(stablePoints, stroke.l0HighlighterGeometry);
			dirty = ClampRectToCanvas(stroke.l0HighlighterGeometry.bounds, width, height);
			stroke.l1WriteRegion.Add(dirty);
			renderer.SetOperatorTarget(renderer.layerL1, dirty);
			if (renderer.DrawHighlighterPrimitives(
				stroke.l0HighlighterGeometry.primitives, color) < 0)
			{
				stroke.l1PrefixExact = false; // L1 可能已写入一部分而缓存未追加，抬笔时不能沿用前缀。
				stroke.l1WriteRegionKnown = false;
				return { {}, false };
			}
			if (!stroke.l0HighlighterGeometry.primitives.empty())
			{
				// 只缓存已经提交到 L1 的稳定前缀，Up 时直接重放。
				stroke.committedHighlighterGeometry.primitives.insert(
					stroke.committedHighlighterGeometry.primitives.end(),
					stroke.l0HighlighterGeometry.primitives.begin(),
					stroke.l0HighlighterGeometry.primitives.end());
				if (stroke.committedHighlighterGeometry.primitives.size() ==
					stroke.l0HighlighterGeometry.primitives.size())
					stroke.committedHighlighterGeometry.bounds =
						stroke.l0HighlighterGeometry.bounds;
				else
					UnionRectInPlace(stroke.committedHighlighterGeometry.bounds,
						stroke.l0HighlighterGeometry.bounds);
			}
		}
		else
		{
			dirty = RectFromStrokePoints(stablePoints, width, height, shape);
			stroke.l1WriteRegion.Add(dirty);
			renderer.SetOperatorTarget(renderer.layerL1, dirty);
			if (renderer.DrawStrokeOrDot(stablePoints, color, shape) < 0)
			{
				stroke.l1PrefixExact = false; // 可能已写入一部分，指纹不再可信。
				stroke.l1WriteRegionKnown = false;
				return { {}, false };
			}
		}
		// 笔按点列指纹、荧光笔按图元缓存比对；两者都用 l1PrefixExact 表示“L1 里的前缀可沿用”。
		NoteL1PrefixDrawn(stroke, stablePoints, restart, true,
			stableLayerEpoch, stableLayerWasEmpty, stableLayerContactOwned);
		stroke.committedIndex = protectedStartIndex; // 推进提交游标，后续帧不重复提交稳定前缀。
		stroke.hasCommittedGeometry = true;
		return { dirty, true };
	}

	namespace
	{
		// 只取 x、y、r 的位模式：time 不参与栅格。
		bool SameRasterPoint(const InkPoint& first, const InkPoint& second) noexcept
		{
			return std::memcmp(&first, &second, sizeof(float) * 3) == 0;
		}
	}

	LiveRasterSubmission DrawProvisionalRoundEraserCircleToL1(ActiveStroke& stroke, const InkPoint& point,
		InkRenderer& renderer, int width, int height)
	{
		const std::array<InkPoint, 2> circle = { point, point };
		const RECT dirty = RectFromStrokePoints(circle, width, height);
		const uint64_t stableLayerEpoch = renderer.StableLayerEpoch();
		const bool stableLayerWasEmpty = renderer.OperatorLayerEmpty(renderer.layerL1);
		const bool stableLayerContactOwned = renderer.StableLayerContactOwned();
		RestartL1WriteRegion(stroke, stableLayerWasEmpty);
		stroke.l1WriteRegion.Add(dirty);
		renderer.SetOperatorTarget(renderer.layerL1, dirty);
		if (renderer.DrawStroke(circle, kTransparentLayerClearColor, StrokeShape::RoundCapsule, InkOperatorKind::Erase) < 0)
		{
			stroke.l1PrefixExact = false;
			stroke.l1WriteRegionKnown = false;
			return { {}, false };
		}
		// 零长段只对应一个真实点；单击仍交给路径 B 重放原有的右伸印记。
		NoteL1PrefixDrawn(stroke, std::span(circle).first(1), true, true,
			stableLayerEpoch, stableLayerWasEmpty, stableLayerContactOwned);
		return { dirty, true };
	}

	LiveRasterSubmission CommitEraserRealPointsToL1(ActiveStroke& stroke, StrokeShape shape,
		InkRenderer& renderer, int width, int height, bool ownsStableLayer)
	{
		std::array<InkPoint, 1> fallbackPoint = {};
		std::span<const InkPoint> newPoints;
		size_t latestIndex = stroke.committedIndex;
		if (stroke.realPoints.empty())
		{
			if (stroke.hasCommittedGeometry || !stroke.hasInputStartPoint) return {};
			fallbackPoint[0] = stroke.inputStartPoint;
			newPoints = fallbackPoint; // 建模器尚未给点时也要保证单击橡皮可见。
			(void)Inkeys::Log::TryWrite(Inkeys::Log::Level::Debug, Inkeys::Log::Module::Draw3, std::nullopt,
				std::string_view("[Draw3Diag][l1-prefix] inexact reason=start-point-fallback"));
			stroke.l1PrefixExact = false; // 落点兜底不属于真实点列。
		}
		else
		{
			latestIndex = stroke.realPoints.size() - 1;
			if (stroke.hasCommittedGeometry && latestIndex <= stroke.committedIndex) return {};
			const size_t startIndex = stroke.hasCommittedGeometry ? stroke.committedIndex : 0;
			newPoints = std::span<const InkPoint>(stroke.realPoints).subspan(startIndex);
		}

		const bool round = stroke.eraserShape == EraserShape::Circle && shape == StrokeShape::RoundCapsule;
		if (round && !stroke.realPoints.empty() && newPoints.size() == 1 && !stroke.hasCommittedGeometry)
		{
			const auto circle = DrawProvisionalRoundEraserCircleToL1(stroke, newPoints.front(), renderer, width, height);
			if (circle.succeeded)
			{
				stroke.committedIndex = latestIndex;
				stroke.hasCommittedGeometry = true;
			}
			return circle;
		}

		bool restart = !stroke.hasCommittedGeometry;
		const bool followsProvisionalCircle = round && !restart && stroke.l1PrefixPointCount == 1 && newPoints.size() >= 2;
		bool exactGeometry = newPoints.size() >= 2;
		if (followsProvisionalCircle)
		{
			const InkPoint& first = newPoints.front();
			const InkPoint& second = newPoints[1];
			// 半径骤减时，原四边形的前沿可能截掉起点圆。其余情况也要清掉暂存圆，
			// 因为圆与首段的 fwidth 不同，直接叠加可能在抗锯齿边缘多擦数级。
			const double length = std::hypot(double(second.x) - first.x, double(second.y) - first.y);
			const bool coversFirstCircle = std::isfinite(length) && std::isfinite(first.r) &&
				std::isfinite(second.r) && first.r >= 0.0f && second.r >= 0.0f && length + second.r >= first.r;
			exactGeometry = coversFirstCircle && ownsStableLayer && stroke.l1PrefixExact &&
				renderer.StableLayerEpoch() == stroke.l1PrefixEpoch && SameRasterPoint(first, stroke.l1PrefixLast);
			if (exactGeometry)
			{
				renderer.ClearOperatorLayerContent(renderer.layerL1);
				restart = true;
			}
		}

		// 绑定前声明写域（同 CommitStablePrefixToL1）。
		const uint64_t stableLayerEpoch = renderer.StableLayerEpoch();
		const bool stableLayerWasEmpty = renderer.OperatorLayerEmpty(renderer.layerL1);
		const bool stableLayerContactOwned = renderer.StableLayerContactOwned();
		if (restart) RestartL1WriteRegion(stroke, stableLayerWasEmpty);
		if (stroke.eraserShape != EraserShape::Circle)
		{
			const RECT dirty = RectFromEraserPoints(newPoints, stroke.eraserShape, width, height);
			stroke.l1WriteRegion.Add(dirty);
			renderer.SetOperatorTarget(renderer.layerL1, dirty);
			if (DrawEraserStrokeOrDot(renderer, newPoints, stroke.eraserShape, kTransparentLayerClearColor) < 0)
			{
				stroke.l1PrefixExact = false;
				stroke.l1WriteRegionKnown = false;
				return { {}, false };
			}
			if (!stroke.realPoints.empty())
			{
				// 单点画的是落点印记，不是线段；两点以上才与整笔重放的线段集合一致。
				NoteL1PrefixDrawn(stroke, newPoints, restart, newPoints.size() >= 2,
					stableLayerEpoch, stableLayerWasEmpty, stableLayerContactOwned);
				stroke.committedIndex = latestIndex;
			}
			stroke.hasCommittedGeometry = true;
			return { dirty, true };
		}
		// 单点会画成向右延伸的短胶囊，写域与脏区都按实际绘制端点计算。
		const RECT dirty = RectFromStrokeOrDotPoints(newPoints, width, height, shape);
		stroke.l1WriteRegion.Add(dirty);
		renderer.SetOperatorTarget(renderer.layerL1, dirty);
		if (renderer.DrawStrokeOrDot(newPoints, kTransparentLayerClearColor,
			shape, InkOperatorKind::Erase) < 0)
		{
			stroke.l1PrefixExact = false;
			stroke.l1WriteRegionKnown = false;
			return { {}, false };
		}
		if (!stroke.realPoints.empty())
		{
			NoteL1PrefixDrawn(stroke, newPoints, restart, exactGeometry,
				stableLayerEpoch, stableLayerWasEmpty, stableLayerContactOwned);
			stroke.committedIndex = latestIndex;
		}
		stroke.hasCommittedGeometry = true;
		return { dirty, true };
	}

	uint64_t HashL1PrefixPoints(std::span<const InkPoint> points) noexcept
	{
		uint64_t hash = 0;
		for (const InkPoint& point : points)
		{
			unsigned char bytes[sizeof(float) * 3];
			std::memcpy(bytes, &point, sizeof(bytes));
			// FNV-1a 逐点链接：顺序与点数都进入结果。
			uint64_t pointHash = 1469598103934665603ull;
			for (const unsigned char byte : bytes) pointHash = (pointHash ^ byte) * 1099511628211ull;
			hash = (hash ^ pointHash) * 1099511628211ull + 0x9E3779B97F4A7C15ull;
		}
		return hash;
	}

	namespace
	{
		// 诊断（阶段 C1）：记录 L1 前缀为什么不能在抬笔时沿用。Debug 级别，每笔至多几行。
		void LogL1PrefixInexact(const char* reason, const ActiveStroke& stroke, size_t batchSize, bool restart) noexcept
		{
			char line[160];
			const int length = std::snprintf(line, sizeof(line),
				"[Draw3Diag][l1-prefix] inexact reason=%s restart=%d batch=%zu prefixCount=%zu realPoints=%zu",
				reason, restart ? 1 : 0, batchSize, stroke.l1PrefixPointCount, stroke.realPoints.size());
			if (length > 0)
				(void)Inkeys::Log::TryWrite(Inkeys::Log::Level::Debug, Inkeys::Log::Module::Draw3,
					std::nullopt, std::string_view(line, (std::min)(static_cast<size_t>(length), sizeof(line) - 1)));
		}
	}

	void NoteL1PrefixDrawn(ActiveStroke& stroke, std::span<const InkPoint> batch,
		bool restart, bool exactGeometry, uint64_t layerEpoch, bool layerWasEmpty, bool layerContactOwned) noexcept
	{
		if (batch.empty())
		{
			stroke.l1PrefixExact = false;
			return;
		}
		const bool wasExact = !restart && stroke.l1PrefixExact;
		size_t first = 0;
		if (restart)
		{
			stroke.l1PrefixHash = 0;
			stroke.l1PrefixPointCount = 0;
			stroke.l1PrefixSharedStart = !layerWasEmpty;
			stroke.l1PrefixExact = stroke.l1WriteRegionKnown && (layerWasEmpty || layerContactOwned);
			stroke.l1PrefixEpoch = layerEpoch;
			if (!layerWasEmpty && !layerContactOwned) LogL1PrefixInexact("layer-not-empty", stroke, batch.size(), restart);
		}
		else
		{
			// 追加必须从上一批的末点接续；该点若在两次提交之间被回改，L1 里已有的线段就不再对应当前点列。
			if (stroke.l1PrefixPointCount == 0 || !SameRasterPoint(batch.front(), stroke.l1PrefixLast))
			{
				if (wasExact) LogL1PrefixInexact("junction-changed", stroke, batch.size(), restart);
				stroke.l1PrefixExact = false;
			}
			// 两次追加之间 L1 被清过或被别的内容写过：已记录的前缀不再代表 L1 的实际内容。
			if (layerEpoch != stroke.l1PrefixEpoch)
			{
				if (wasExact) LogL1PrefixInexact("layer-epoch-changed", stroke, batch.size(), restart);
				stroke.l1PrefixExact = false;
			}
			first = 1;
		}
		if (!exactGeometry)
		{
			if (restart ? layerWasEmpty : wasExact) LogL1PrefixInexact("single-point-mark", stroke, batch.size(), restart);
			stroke.l1PrefixExact = false;
		}
		// 与 HashL1PrefixPoints 对整段点列的结果保持一致：逐点续接同一递推。
		for (size_t index = first; index < batch.size(); ++index)
		{
			unsigned char bytes[sizeof(float) * 3];
			std::memcpy(bytes, &batch[index], sizeof(bytes));
			uint64_t pointHash = 1469598103934665603ull;
			for (const unsigned char byte : bytes) pointHash = (pointHash ^ byte) * 1099511628211ull;
			stroke.l1PrefixHash = (stroke.l1PrefixHash ^ pointHash) * 1099511628211ull + 0x9E3779B97F4A7C15ull;
			++stroke.l1PrefixPointCount;
		}
		stroke.l1PrefixLast = batch.back();
	}

	CompletedTailRasterResult DrawCompletedStrokeTail(const ActiveStroke& stroke, const StoredInkStyle& style,
		std::span<const InkPoint> finalPoints, InkRenderer& renderer, const OperatorLayerResources& liveLayer,
		float originX, float originY, int width, int height, HighlighterGeometry& highlighterScratch, bool regionalOk)
	{
		if (!stroke.hasCommittedGeometry || finalPoints.empty() || width <= 0 || height <= 0 ||
			&liveLayer == &renderer.layerL1 || !liveLayer.addRTV || !liveLayer.retainRTV ||
			!std::isfinite(originX) || !std::isfinite(originY)) return {};
		// L1 自起笔以来没有整层清除或非接触写入，共享起笔还需要调用方确认区域安全。
		if (!stroke.l1PrefixExact || renderer.StableLayerEpoch() != stroke.l1PrefixEpoch ||
			(stroke.l1PrefixSharedStart && !regionalOk)) return {};
		// 入库坐标往返必须逐点还原：FinalizeStoredStroke 存 局部 + 偏移，DrawStoredStroke 重放 入库 − 偏移。
		// 偏移为 0 时恒成立；偏移较大或带小数时往返会丢低位，L1 里按局部坐标画的前缀与日后的整笔重放
		// 在抗锯齿边缘可差十几级，荧光笔的去重划分也可能不同，此时不沿用前缀。
		for (const InkPoint& point : finalPoints)
			if (((point.x + originX) - originX) != point.x || ((point.y + originY) - originY) != point.y) return {};
		// 颜色与 DrawStoredStroke 相同，尾段与日后的整笔重放一致。
		constexpr float kByteToFloat = 1.0f / 255.0f;
		const DirectX::XMFLOAT4 color = {
			static_cast<float>((style.fallbackRgb >> 16) & 0xFFu) * kByteToFloat,
			static_cast<float>((style.fallbackRgb >> 8) & 0xFFu) * kByteToFloat,
			static_cast<float>(style.fallbackRgb & 0xFFu) * kByteToFloat,
			style.opacity
		};
		if (style.inkType == StoredInkType::Highlighter)
		{
			// 荧光笔按 0.25 像素去重，分批生成与整笔生成的图元划分可能不同；只有 L1 里实际画过的图元
			// 恰好是整笔图元的前缀时才沿用，尾段取其余图元。
			const std::vector<HighlighterPrimitive>& committed = stroke.committedHighlighterGeometry.primitives;
			RebuildHighlighterGeometry(finalPoints, highlighterScratch);
			const std::vector<HighlighterPrimitive>& all = highlighterScratch.primitives;
			if (!stroke.l1PrefixExact || committed.empty() || committed.size() > all.size() ||
				std::memcmp(committed.data(), all.data(), committed.size() * sizeof(HighlighterPrimitive)) != 0) return {};
			const std::span<const HighlighterPrimitive> tail =
				std::span<const HighlighterPrimitive>(all).subspan(committed.size());
			RECT tailBounds = {};
			if (!tail.empty())
			{
				for (const HighlighterPrimitive& primitive : tail)
					IncludeHighlighterBounds(tailBounds,
						(std::min)(primitive.p1.x, primitive.p2.x) - primitive.halfSize.x,
						(std::min)(primitive.p1.y, primitive.p2.y) - primitive.halfSize.y,
						(std::max)(primitive.p1.x, primitive.p2.x) + primitive.halfSize.x,
						(std::max)(primitive.p1.y, primitive.p2.y) + primitive.halfSize.y);
				renderer.SetScreenSize(static_cast<float>(width), static_cast<float>(height));
				tailBounds = ClampRectToCanvas(tailBounds, width, height);
				renderer.SetOperatorTarget(liveLayer, tailBounds);
				if (renderer.DrawHighlighterPrimitives(tail, color) < 0) return { true, false, {} };
			}
			return { true, true, ClampRectToCanvas(highlighterScratch.bounds, width, height), tailBounds };
		}
		if (style.inkType != StoredInkType::Pen && style.inkType != StoredInkType::Eraser) return {};
		const size_t boundary = stroke.committedIndex;
		if (!stroke.l1PrefixExact || stroke.l1PrefixPointCount != boundary + 1 || finalPoints.size() <= boundary ||
			HashL1PrefixPoints(finalPoints.first(boundary + 1)) != stroke.l1PrefixHash) return {};
		const bool eraser = style.inkType == StoredInkType::Eraser;
		// 仅有一个已提交点时 L1 仍是暂存圆，单击及尚未补交真实线段的橡皮均走隔离重放。
		if (eraser && stroke.eraserShape == EraserShape::Circle && boundary == 0) return {};
		const std::span<const InkPoint> tail = finalPoints.subspan(boundary);
		const RECT wholeDirty = eraser
			? RectFromEraserPoints(finalPoints, stroke.eraserShape, width, height)
			: RectFromStrokePoints(finalPoints, width, height);
		RECT tailBounds = {};
		if (tail.size() >= 2)
		{
			tailBounds = eraser
				? RectFromEraserPoints(tail, stroke.eraserShape, width, height)
				: RectFromStrokePoints(tail, width, height);
			renderer.SetScreenSize(static_cast<float>(width), static_cast<float>(height));
			renderer.SetOperatorTarget(liveLayer, tailBounds);
			const int drawn = eraser
				? DrawEraserStrokeOrDot(renderer, tail, stroke.eraserShape, color)
				: renderer.DrawStrokeOrDot(tail, color, StrokeShape::RoundCapsule, InkOperatorKind::Draw);
			if (drawn < 0) return { true, false, {} };
		}
		return { true, true, wholeDirty, tailBounds };
	}

	bool DrawL0LiveComposite(ActiveStroke& stroke, DirectX::XMFLOAT4 color,
		StrokeShape shape, InkRenderer& renderer, bool clearLayer)
	{
		if (clearLayer) renderer.ClearOperatorLayer(renderer.layerL0); // 多 contact 帧由调用方只清一次共享 L0。
		// 声明写入范围供 L0 局部清除：荧光笔取几何包络（逐扫掠段端点 ±半宽+3）；普通笔取 currentL0Rect
		// （与 l0DrawPoints 同时重建，含预测段、笔尖锥形与 SDF 抗锯齿余量）。范围缺失时按未知写入处理。
		const auto bindL0 = [&renderer](const RECT& bounds)
		{
			if (bounds.left < bounds.right && bounds.top < bounds.bottom) renderer.SetOperatorTarget(renderer.layerL0, bounds);
			else renderer.SetOperatorTarget(renderer.layerL0);
		};
		if (stroke.highlighter)
		{
			if (stroke.l0HighlighterGeometry.primitives.empty()) return true;
			bindL0(stroke.l0HighlighterGeometry.bounds);
			return renderer.DrawHighlighterPrimitives(
				stroke.l0HighlighterGeometry.primitives, color) >= 0;
		}
		if (stroke.l0DrawPoints.empty()) return true;
		RECT strokeBounds = stroke.currentL0Rect;
		// 单点按实际绘制端点求写域（画布左侧外的单点裁剪后为空，右伸的胶囊仍可能进入画布）。
		if (stroke.l0DrawPoints.size() == 1)
			UnionRectInPlace(strokeBounds, RectFromStrokeOrDotPoints(stroke.l0DrawPoints,
				static_cast<int>(renderer.viewportWidth), static_cast<int>(renderer.viewportHeight), shape));
		bindL0(strokeBounds);
		return renderer.DrawStrokeOrDot(stroke.l0DrawPoints, color, shape) >= 0;
	}
}

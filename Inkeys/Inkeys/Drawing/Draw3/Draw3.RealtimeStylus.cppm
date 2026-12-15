module;

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "Draw3.SpeedEraser.h"
#include "../../Helper/FailedCleanupDeadline.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <windows.h>

export module Inkeys.Drawing.Draw3.realtime_stylus;

import Inkeys.Drawing.Draw3.contact_input;
import Inkeys.Drawing.Draw3.pen_cursor;

namespace Inkeys::Drawing::Draw3
{
	struct RealTimeStylusInputImpl;
}

export namespace Inkeys::Drawing::Draw3
{
	// 以同步 RTS 插件把 Touch/Pen/Mouse contact 发布给绘制线程。
	class RealTimeStylusInput
	{
	public:
		RealTimeStylusInput();
		~RealTimeStylusInput();
		RealTimeStylusInput(const RealTimeStylusInput&) = delete;
		RealTimeStylusInput& operator=(const RealTimeStylusInput&) = delete;

#if defined(DRAW3_RTS_DIAGNOSTICS)
		// Debug 下启用有界 RTS diagnostics；Release 不导出该入口。
		void SetRtsTraceEnabled(bool enabled) noexcept;
#endif
		// 按完整属性、基础 X/Y 各至多一次尝试；失败实例安全清理后才返回 false。
		// 多屏 5：target 为该实例所绑画布窗口的序号（0 = 主窗口，附属窗口从 1 起）。同一进程可为每个画布窗口
		// 各建一个实例，共用一个协调器：每个快照带 target，协调器按 (target, tcid, cid) 路由；本实例的复位与
		// Shutdown 只取消自己 target 的生产者 contact，不影响其他窗口的笔画。附属实例的 sink 传
		// WindowController::SecondaryRtsCursorSink()。
		bool Initialize(HWND window, ContactInputCoordinator& coordinator,
			DrawingCursorEventSink* drawingCursorSink = nullptr,
			Shutdown::FailedCleanupSignal failedCleanup = {}, uint32_t target = 0);
		// 先停止回调、移除插件，再取消生产者持有的 contact 并释放 COM。
		void Shutdown() noexcept;
		void Shutdown(Shutdown::FailedCleanupSignal failedCleanup) noexcept;
		bool IsInitialized() const noexcept;
		bool UsesBasicPacketDescription() const noexcept;
		// 生命周期 owner 在 Initialize 返回后复制至 Host，不暴露 COM 或逐点诊断。
		std::string StartupInformation() const;
		// Host 选定后端并放行输入前开启；候选期的 Down 不会跨越此门。
		void EnableContactPublication() noexcept;
		// 空来源补打已缓存的 Touch context；指定来源严格匹配 context/generation/cursor。
		bool TraceTouchAreaDiagnostics(const SpeedEraser::InputSource& source) const noexcept;

	private:
		bool InitializeAttempt(HWND window, ContactInputCoordinator& coordinator,
			DrawingCursorEventSink* drawingCursorSink, Shutdown::FailedCleanupSignal failedCleanup,
			bool basicPacketDescription, uint32_t target);
		std::unique_ptr<RealTimeStylusInputImpl> impl_;
	};

	// 窗口线程收到 WM_DISPLAYCHANGE 时调用：旋转后 RTS 不及时发 UpdateMapping，
	// 由 RTS 插件在下一次无活动接触的落下时重建 context decoder（S、C、宽高属性与屏幕方向）。
	void NotifyRtsDisplayChanged() noexcept;

#if defined(DRAW3_TESTING)
	bool RtsSourceRoutingForTesting() noexcept;
	enum class RtsAngleUnitForTesting : uint32_t { Unsupported, Degrees, Radians };
	struct RtsStylusAnglesForTesting
	{
		float tilt = -1.0f;
		float orientation = -1.0f;
	};
	enum class RtsPacketPropertyForTesting : uint32_t
	{
		Unknown,
		X,
		Y,
		Pressure,
		XTilt,
		YTilt,
		Azimuth,
		Altitude,
		Width,
		Height
	};
	struct RtsDecoderResultForTesting
	{
		bool parsed = false;
		bool decoded = false;
		ContactSnapshot snapshot;
	};
	float NormalizeRtsPressureForTesting(int32_t rawValue,
		int32_t logicalMin, int32_t logicalMax) noexcept;
	float DecodeRtsAngleForTesting(int32_t rawValue, RtsAngleUnitForTesting unit,
		float resolution) noexcept;
	RtsStylusAnglesForTesting DecodeRtsStylusAnglesForTesting(bool hasAzimuthAltitude,
		float azimuth, float altitude, float xTilt, float yTilt) noexcept;
	SizeF DecodeRtsContactSizeForTesting(InputDeviceType deviceType,
		int32_t rawWidth, int32_t rawHeight, float packetScaleX, float packetScaleY) noexcept;
	bool RtsContactSizePropertiesRequestedForTesting() noexcept;
	bool RtsPenCursorDataInterestEnabledForTesting() noexcept;
	bool RtsProductionDataInterestIsExactForTesting() noexcept;
	void NotifyRtsStylusDownCursorForTesting(InputDeviceType deviceType,
		DrawingCursorEventSink* drawingCursorSink) noexcept;
	void NotifyRtsTouchContactEndForTesting(InputDeviceType deviceType,
		DrawingCursorEventSink* drawingCursorSink) noexcept;
	RtsDecoderResultForTesting DecodeRtsContextForTesting(
		const RtsPacketPropertyForTesting* properties, size_t propertyCount,
		const int32_t* packet, size_t decodedPropertyCount, InputDeviceType deviceType,
		float positionScaleX, float positionScaleY,
		float contactScaleX, float contactScaleY) noexcept;
	size_t ComputeRtsActiveBindingCapacityForTesting(int maximumTouches) noexcept;
	bool RtsBindingBasicInvariantsForTesting() noexcept;
	bool RtsBindingNonPowerOfTwoCapacityForTesting(size_t logicalCapacity) noexcept;
	bool RtsBindingRepeatedLifecycleForTesting() noexcept;
	bool RtsBindingCollisionDeletionForTesting() noexcept;
	bool RtsBindingCollisionChurnForTesting() noexcept;
	bool RtsBindingCapacityExhaustionForTesting() noexcept;
	bool RtsBindingDuplicateRebindForTesting() noexcept;
	bool RtsBindingGenerationMismatchForTesting() noexcept;
	bool RtsLifecycleEnabledDisabledForTesting() noexcept;
	bool RtsLifecycleUpdateMappingForTesting() noexcept;
	bool RtsLifecycleTabletRemovedForTesting() noexcept;
	bool RtsLifecycleTabletAddedForTesting() noexcept;
	bool RtsLifecycleTabletAddedFallbackForTesting() noexcept;
	bool RtsSharedScaleCompatibilityForTesting() noexcept;
	bool RtsErrorPreservesDecoderLifecycleForTesting() noexcept;
	bool RtsInAirCacheHitMissForTesting() noexcept;
	bool RtsStateGateForTesting() noexcept;
#endif
}

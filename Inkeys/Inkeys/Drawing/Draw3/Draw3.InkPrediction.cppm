module;

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <vector>
#include <windows.h>
#include <DirectXMath.h>
#include <ink_stroke_modeler/stroke_modeler.h>

#include "Draw3.HighlighterNib.h"
#include "Draw3.SpeedEraser.h"
#include "../../../../inkStrokeModelerTest/draw3/shape_core.h"

export module Inkeys.Drawing.Draw3.ink_prediction;

import Inkeys.Drawing.Draw3.contact_input;
import Inkeys.Drawing.Draw3.dirty_region;
import Inkeys.Drawing.Draw3.ink_document;
import Inkeys.Drawing.Draw3.renderer;

export namespace Inkeys::Drawing::Draw3
{
	// 选择模型预测方式。
	enum class InkPredictionMode { Disabled, StrokeEnd, Kalman };
	// 选择实时笔锋尾部长度。
	enum class LiveTipLengthMode { Short, Normal, Long };
	// 选择 L0 调试着色方式。
	enum class DebugLayerColorMode { NormalInkColor, ColorizeLiveLayer };
	// 选择帧率相关的建模参数组。
	enum class StrokeTimingProfileId { Fps30, Fps60, Fps120, Fps240 };
	// Mouse 与 Touch 可选择固定宽度或速度模拟压感。
	enum class InputWidthMode : uint32_t { Fixed, SimulatedPressure };
	// Pen 额外支持 RTS 硬件压力。
	enum class PenInputWidthMode : uint32_t { Fixed, SimulatedPressure, HardwarePressure };

	struct InputWidthModeSettings
	{
		InputWidthMode mouse = InputWidthMode::SimulatedPressure;
		InputWidthMode touch = InputWidthMode::SimulatedPressure;
		PenInputWidthMode pen = PenInputWidthMode::HardwarePressure;

		friend bool operator==(const InputWidthModeSettings&, const InputWidthModeSettings&) = default;
	};

	// 以单个 32 位原子快照发布三类设备设置，供外部设置线程安全更新。
	class InputWidthModeSettingsState
	{
	public:
		explicit InputWidthModeSettingsState(InputWidthModeSettings settings = {}) noexcept;
		bool Set(InputWidthModeSettings settings) noexcept;
		InputWidthModeSettings Get() const noexcept;

	private:
		std::atomic<uint32_t> encoded_ = 0;
	};

	// 选择当前工具的宽度来源；LaserPressure 与 SpeedEraser 使用各自独立策略。
	enum class StrokeWidthMode { SimulatedPressure, HardwarePressure, LaserPressure, Fixed, SpeedEraser };

	// 产品与无窗口测试共用同一套尺度、历史动态和宽度边界。
	using SpeedEraserStartKind = SpeedEraser::StartKind;
	using SpeedEraserOcController = SpeedEraser::Controller;
	using SpeedEraserWidthInterval = SpeedEraser::WidthInterval;

	// 按模型点时间在相邻两次真实输入的 OC 直径间插值。
	float InterpolateSpeedEraserDiameter(
		const SpeedEraserWidthInterval& interval, double pointTimeSeconds) noexcept;

	inline constexpr InkPredictionMode kActivePredictionMode = InkPredictionMode::Kalman;
	inline constexpr LiveTipLengthMode kActiveLiveTipLengthMode = LiveTipLengthMode::Normal;
	inline constexpr DebugLayerColorMode kActiveDebugLayerColorMode = DebugLayerColorMode::NormalInkColor;
	inline constexpr StrokeTimingProfileId kActiveStrokeTimingProfileId = StrokeTimingProfileId::Fps120;
	// 人工验证临时开关：开启时禁用笔尾橡皮，并用测试色标出断触续接桥接段。
	inline constexpr bool kInterruptedStrokeReconnectManualTestModeEnabled = false;
	// 断触注入临时开关：开启时 RTS 会随机合成 Up、丢弃一段 Move，再从真实采样恢复 Down。
	inline constexpr bool kInterruptedStrokeReconnectSimulationEnabled = false;
	inline constexpr uint32_t kInterruptedStrokeReconnectSimulationMinimumIntervalMs = 180;
	inline constexpr uint32_t kInterruptedStrokeReconnectSimulationMaximumIntervalMs = 520;
	inline constexpr uint32_t kInterruptedStrokeReconnectSimulationMinimumDropMs = 20;
	inline constexpr uint32_t kInterruptedStrokeReconnectSimulationMaximumDropMs = 70;
	using HighlighterNib::kHighlighterNibAspectRatio;
	inline constexpr double kInterruptedStrokeReconnectWindowSeconds = 0.080;
	inline constexpr float kInterruptedStrokeReconnectDirectionLookbackPx = 12.0f;
	inline constexpr float kInterruptedStrokeReconnectMinimumDirectionPx = 4.0f;
	inline constexpr float kInterruptedStrokeReconnectMaximumAngleDegrees = 35.0f;
	inline constexpr float kInterruptedStrokeReconnectFallbackMaximumDistancePx = 32.0f;
	inline constexpr float kInterruptedStrokeReconnectPredictedMaximumDistancePx = 64.0f;
	inline constexpr float kInterruptedStrokeReconnectAdaptiveMaximumDistancePx = 256.0f;
	inline constexpr float kInterruptedStrokeReconnectAdaptiveDistanceSpeedRatio = 1.75f;
	inline constexpr float kInterruptedStrokeReconnectDistanceSlackPx = 4.0f;
	inline constexpr float kInterruptedStrokeReconnectEndpointRelativeTolerance = 0.35f;
	inline constexpr float kInterruptedStrokeReconnectAdaptiveRelativeTolerance = 0.50f;
	inline constexpr float kInterruptedStrokeReconnectBeyondHorizonUncertaintyRatio = 0.75f;
	inline constexpr float kInterruptedStrokeReconnectExtrapolationMaximumAngleDegrees = 35.0f;
	inline constexpr double kInterruptedStrokeReconnectInHorizonTerminalMaximumGapSeconds = 0.035;
	inline constexpr float kInterruptedStrokeReconnectInHorizonTerminalMaximumAngleDegrees = 15.0f;
	inline constexpr float kInterruptedStrokeReconnectInHorizonTerminalMinimumSpeedRatio = 0.50f;
	inline constexpr float kInterruptedStrokeReconnectInHorizonTerminalMaximumSpeedRatio = 2.0f;
	inline constexpr float kInterruptedStrokeReconnectComparisonEpsilonPx = 0.5f;
	inline constexpr float kInterruptedStrokeReconnectMinimumSpeedRatio = 0.35f;
	inline constexpr float kInterruptedStrokeReconnectMaximumSpeedRatio = 2.75f;
	inline constexpr size_t kMaximumInterruptedStrokeReconnectCandidates = 8;
	inline constexpr double kLaserFadeDurationSeconds = 0.8;

	enum class LaserTrailPhase : uint32_t
	{
		Inactive,
		Active,
		Hold,
		Fade,
		Dissolve
	};

	// 保存整组激光轨迹的 contact 计数和最后一次全部抬笔时刻。
	struct LaserTrailLifecycle
	{
		LaserTrailPhase phase = LaserTrailPhase::Inactive;
		uint32_t activeContactCount = 0;
		int64_t lastAllUpQpc = 0;
		int64_t latestTerminalQpc = 0;
		int64_t metricLastAllUpQpc = 0; // 沿用按消费顺序结束整批的真实终态。
		double minimumHoldDurationSeconds = 0.0;
		int64_t dissolveStartQpc = 0;
		int64_t fallbackFadeStartQpc = 0;
		float fallbackFadeOpacity = 1.0f;
	};

	constexpr bool LaserTrailVisible(LaserTrailPhase phase, bool hasActiveParticles) noexcept
	{
		return phase != LaserTrailPhase::Inactive || hasActiveParticles;
	}

	// 激光主体还在（书写、留存、渐隐）时主栏保持完整；只剩随风飘散的粒子时主栏可以先收起，窗口等粒子飘完再隐藏。
	constexpr bool LaserTrailHoldsBar(LaserTrailPhase phase) noexcept
	{
		return phase != LaserTrailPhase::Inactive && phase != LaserTrailPhase::Dissolve;
	}

	constexpr bool KeepLaserResources(bool laserSelected, bool laserVisible) noexcept
	{
		return laserSelected || laserVisible;
	}

	// 同一帧可多次求值；只在帧首到最终生命周期结果的边沿退休瞬态资源。
	constexpr bool LaserTrailExpiredThisFrame(
		LaserTrailPhase previous, LaserTrailPhase final) noexcept
	{
		return previous != LaserTrailPhase::Inactive && final == LaserTrailPhase::Inactive;
	}

	// 单 contact coverage 的批次模式；多 contact 一旦出现便锁定完整重绘。
	enum class LaserCoverageMode : uint32_t
	{
		Inactive,
		Incremental,
		FullRedraw
	};

	struct LaserIncrementalStrokeState
	{
		size_t stableCommittedIndex = 0;
		bool rebuildRequired = true;
	};

	struct LaserIncrementalRanges
	{
		size_t stableFirstIndex = 0;
		size_t stablePointCount = 0;
		size_t liveFirstIndex = 0;
		size_t livePointCount = 0;
		size_t nextStableCommittedIndex = 0;
	};

	// 按现有 live-tip/prediction 时间保护边界计算稳定 delta 与实时尾部范围。
	LaserIncrementalRanges PlanLaserIncrementalRanges(
		std::span<const InkPoint> realPoints,
		const LaserIncrementalStrokeState& state,
		double protectedDurationSeconds) noexcept;

	struct LaserLayerDirtyPlan
	{
		LaserIncrementalRanges ranges = {};
		RECT stableDeltaBounds = {};
		RECT stableBounds = {};
		RECT previousLiveBounds = {};
		RECT liveBounds = {};
		RECT layerBounds = {};
		RECT dirtyBounds = {};
	};

	// 多 contact fallback 只脏化新增稳定区域和旧/新 live，完整几何仍按原顺序绘制。
	LaserLayerDirtyPlan PlanLaserLayerDirty(
		std::span<const InkPoint> realPoints,
		std::span<const InkPoint> visiblePoints,
		const LaserIncrementalStrokeState& state,
		RECT stableBounds, RECT previousLiveBounds,
		double protectedDurationSeconds, float dpiScale,
		int width, int height) noexcept;
	// 资源可用时首个 contact 进入快路，第二个 contact 将当前批次锁定回退。
	LaserCoverageMode SelectLaserCoverageMode(
		LaserCoverageMode current, size_t layerCount,
		bool resourcesAvailable) noexcept;

	// 新 contact 在完全消失前会恢复整组满亮并重新进入 Active。
	void BeginLaserContact(LaserTrailLifecycle& lifecycle) noexcept;
	// 只有最后一根 Laser 抬起时才开始 Hold 计时。
	void EndLaserContact(LaserTrailLifecycle& lifecycle, int64_t upQpc, bool syntheticTerminal = false) noexcept;
	// 当前批次实际发射粒子后，主体 Hold 不得早于粒子寿命结束。
	void RequireLaserMinimumHold(
		LaserTrailLifecycle& lifecycle, double minimumSeconds) noexcept;
	double EffectiveLaserHoldDurationSeconds(
		const LaserTrailLifecycle& lifecycle, double configuredSeconds) noexcept;
	// 根据当前设置即时重算 Hold/Fade，并返回平滑后的整组 opacity。
	float EvaluateLaserTrailOpacity(LaserTrailLifecycle& lifecycle,
		int64_t nowQpc, int64_t qpcFrequency, double holdDurationSeconds,
		bool dissolveEnabled = false, bool deferDissolve = false) noexcept;
	void StartLaserDissolveFallback(LaserTrailLifecycle& lifecycle, int64_t nowQpc, float opacity) noexcept;
	float LaserDissolveProgress(int64_t startQpc, int64_t nowQpc, int64_t qpcFrequency) noexcept;
	float LaserDissolveGatherProgress(int64_t startQpc, int64_t nowQpc, int64_t qpcFrequency) noexcept;
	constexpr LaserTrailPhase LaserDissolvePhaseAt(float progress) noexcept
	{
		return progress < 1.0f ? LaserTrailPhase::Dissolve : LaserTrailPhase::Inactive;
	}
	// 最后一个 contact 结束且仍有未烘干层时，才允许进入批次烘干。
	bool ShouldBakeLaserBatch(
		const LaserTrailLifecycle& lifecycle, size_t pendingLayerCount) noexcept;
	// Cancelled 或空几何层不能参与活动合成和稳定烘干。
	bool ShouldCompositeLaserLayer(bool cancelled, size_t pointCount) noexcept;
	// 保存与目标帧率联动的建模和预测参数。
	struct StrokeTimingProfile
	{
		double target_fps;
		double min_output_rate;
		double live_tail_duration_seconds;
		double prediction_interval_seconds;
		int kalman_desired_number_of_samples;
		int kalman_max_time_samples;
		double wobble_timeout_seconds;
		float wobble_speed_floor_ratio;
		float wobble_speed_ceiling_ratio;
		int max_outputs_per_call;
	};

	// 汇总启动时生成的墨迹模型配置。
	struct StrokeModelConfiguration
	{
		StrokeTimingProfile timingProfile;
		float expectedSpeed;
		float dpiScale = 1.0f;
		double liveTipDurationSeconds;
		ink::stroke_model::KalmanPredictorParams kalmanPredictorParams;
		ink::stroke_model::StrokeModelParams modelParams;
		bool invertedPenEraserEnabled = true; // 默认允许倒转 Pen 在画笔/荧光笔下临时覆盖为橡皮。
		bool interruptedStrokeReconnectEnabled = true; // 默认允许 Touch 短暂断触继续同一模型；Pen/Mouse 始终正常收尾。
		bool hapticFeedbackEnabled = true; // 当前原型默认启用触觉；后续由 Inkeys3 设置替换。
		bool drawingCursorDuringContactEnabled = false; // 默认落笔时隐藏应用光标；外部可显式开启。
		bool translucentInkCursorEnabled = false; // 默认使用不透明 Ink 光标；开启后恢复半透明外观。
		bool mouseUsesSystemCursor = true; // 普通绘制工具默认使用系统箭头；Eraser/Laser 始终保留专用光标。
		uint32_t laserParticleOptions = LaserParticleOptions::Defaults;
		bool laserMultiTouchDrawingEnabled = false; // 默认只接受第一根 Touch，外部可显式启用激光笔多指绘图。
		LaserParticleConfig laserParticleConfig = {};
		double laserHoldDurationSeconds = 1.0; // 最后一根激光笔抬起后的满亮留存时间。
		InputWidthModeSettings inputWidthModes = {};
	};

	enum class InterruptedStrokeReconnectMotionSource
	{
		None,
		PredictionPosition,
		RealTail
	};

	enum class InterruptedStrokeReconnectRejectReason
	{
		None,
		IdentityMismatch,
		InvalidTime,
		WindowExpired,
		InvalidSpeed,
		InvalidDirection,
		Distance,
		ForecastError,
		Angle
	};

	// 保存按新 Down 时刻解析出的预测位移、平均速度和终点速度诊断。
	struct InterruptedStrokeReconnectMotion
	{
		bool valid = false;
		InterruptedStrokeReconnectMotionSource source =
			InterruptedStrokeReconnectMotionSource::None;
		DirectX::XMFLOAT2 direction = {};
		DirectX::XMFLOAT2 predictedDisplacement = {};
		DirectX::XMFLOAT2 terminalDirection = {};
		bool directionReliable = false;
		bool terminalDirectionValid = false;
		float speed = -1.0f;
		float recentInputSpeed = -1.0f;
		float terminalSpeed = -1.0f;
		float predictedDistance = 0.0f;
		double forecastDurationMilliseconds = 0.0;
		double predictionHorizonMilliseconds = 0.0;
		double beyondPredictionHorizonMilliseconds = 0.0;
	};

	// 描述一次物理 Up 到新 Down 的运动学续接候选。
	struct InterruptedStrokeReconnectInput
	{
		PointF previousPosition = {};
		int64_t previousUpQpc = 0;
		PointF newPosition = {};
		int64_t newDownQpc = 0;
		int64_t qpcFrequency = 0;
		float dpiScale = 1.0f;
		InterruptedStrokeReconnectMotion motion;
	};

	// 返回续接判定和成功日志所需的量化指标。
	struct InterruptedStrokeReconnectResult
	{
		bool matched = false;
		InterruptedStrokeReconnectRejectReason rejectReason =
			InterruptedStrokeReconnectRejectReason::None;
		InterruptedStrokeReconnectMotionSource motionSource =
			InterruptedStrokeReconnectMotionSource::None;
		double gapMilliseconds = 0.0;
		double forecastDurationMilliseconds = 0.0;
		double predictionHorizonMilliseconds = 0.0;
		double beyondPredictionHorizonMilliseconds = 0.0;
		float distance = 0.0f;
		float minimumDistance = 0.0f;
		float maximumDistance = 0.0f;
		float expectedDistance = 0.0f;
		float endpointError = 0.0f;
		float maximumEndpointError = 0.0f;
		float referenceSpeed = 0.0f;
		float recentInputSpeed = -1.0f;
		float longitudinalDistance = 0.0f;
		float longitudinalError = 0.0f;
		float maximumLongitudinalError = 0.0f;
		float lateralError = 0.0f;
		float maximumLateralError = 0.0f;
		float terminalSpeed = -1.0f;
		float angleDegrees = 180.0f;
		float terminalVelocityAngleDegrees = 180.0f;
		float selectedDirectionAngleDegrees = 180.0f;
		float bridgeSpeed = 0.0f;
		float speedRatio = 0.0f;
		float matchScore = (std::numeric_limits<float>::infinity)();
		bool directionReliable = false;
		bool predictionExtrapolated = false;
		bool selectedTerminalDirectionCorridor = false;
		bool selectedInHorizonTerminalDirectionCorridor = false;
	};

	// 汇总必须保持一致的设备、工具和笔宽策略；工具值由 DrawingTool 转为固定整数。
	struct InterruptedStrokeReconnectIdentity
	{
		InputDeviceType deviceType = InputDeviceType::Touch;
		uint32_t selectedTool = 0;
		uint32_t tool = 0;
		StrokeWidthMode widthMode = StrokeWidthMode::SimulatedPressure;
		bool invertedCursor = false;
		bool suppressPressure = false;
	};

	// 根据 DPI 和当前帧率预设创建模型配置。
	StrokeModelConfiguration CreateStrokeModelConfiguration(int dpiX,
		StrokeTimingProfileId profileId = kActiveStrokeTimingProfileId);
	// 将当前预测模式写入模型参数。
	void ApplyPredictionMode(ink::stroke_model::StrokeModelParams& params,
		const ink::stroke_model::KalmanPredictorParams& kalmanPredictorParams,
		InkPredictionMode mode = kActivePredictionMode);
	// 为普通笔 contact 按设备设置解析本笔固定的宽度来源。
	StrokeWidthMode ResolveStrokeWidthMode(InputDeviceType deviceType,
		InputWidthModeSettings settings, float downPressure) noexcept;
	// 判断倒转 Pen 是否请求把当前可绘制工具覆盖为橡皮。
	bool ShouldUseInvertedPenEraser(InputDeviceType deviceType,
		bool isInvertedCursor, bool enabled, bool selectedToolSupportsOverride) noexcept;
	// 倒转 Pen 的压力不稳定，进入模型前统一标记为未知。
	float ResolveStylusPressureForModel(InputDeviceType deviceType,
		bool isInvertedCursor, float pressure) noexcept;
	// 将归一化硬件压力线性映射为基准直径的 0.2–1.4 倍。
	float HardwarePressureDiameter(float baseDiameter, float pressure) noexcept;
	// Laser 使用较温和的 0.65–1.4 倍整组材质缩放；无效压力保持基准直径。
	float LaserPressureDiameter(float baseDiameter, float pressure) noexcept;
	// 从末端真实点的有限回看窗口计算稳定延伸方向。
	bool TryGetInterruptedStrokeTailDirection(const std::vector<InkPoint>& realPoints,
		float dpiScale, DirectX::XMFLOAT2& direction) noexcept;
	// 按 Down 间隔选择预测位置并生成模型位移；prediction 无效时回退真实尾方向与滤波输入速度。
	InterruptedStrokeReconnectMotion ResolveInterruptedStrokeReconnectMotion(
		const std::vector<ink::stroke_model::Result>& predictedResults,
		const std::vector<InkPoint>& realPoints,
		DirectX::XMFLOAT2 fallbackDirection, float fallbackSpeed,
		double upInputTime, double gapSeconds, float dpiScale) noexcept;
	// 以时间、预测落点走廊或保守回退策略判断新 Down 是否属于同一笔。
	InterruptedStrokeReconnectResult EvaluateInterruptedStrokeReconnect(
		const InterruptedStrokeReconnectInput& input) noexcept;
	// 续接前要求设备、工具和本笔固定策略完全一致。
	bool AreInterruptedStrokeReconnectIdentitiesCompatible(
		const InterruptedStrokeReconnectIdentity& previous,
		const InterruptedStrokeReconnectIdentity& current) noexcept;
	// 资格保留全部 Touch，并额外放行倒转且实际工具为 Eraser 的 Pen。
	bool IsInterruptedStrokeReconnectIdentitySupported(
		const InterruptedStrokeReconnectIdentity& identity) noexcept;
	// 保留设备级 Touch 查询，调用方不得据此放行任意 Pen。
	bool IsInterruptedStrokeReconnectDeviceSupported(InputDeviceType deviceType) noexcept;
	// 多候选命中时按归一化落点误差、角度、距离和较新的 Up 确定唯一候选。
	bool IsBetterInterruptedStrokeReconnectMatch(
		const InterruptedStrokeReconnectResult& candidate, int64_t candidateUpQpc,
		const InterruptedStrokeReconnectResult& current, int64_t currentUpQpc) noexcept;
	// 返回超过固定候选上限后必须立即完成的数量。
	size_t GetInterruptedStrokeReconnectEvictionCount(size_t candidateCount) noexcept;
	// deadline 到点即应完成候选，避免仅候选等待错过清理。
	bool IsInterruptedStrokeReconnectExpired(int64_t deadlineQpc, int64_t nowQpc) noexcept;

	// 根据原始输入速度平滑估算墨迹半径。
	struct StrokeWidthEstimator
	{
		float baseDiameter = 5.0f;
		float minDiameter = 4.0f;
		float maxDiameter = 7.0f;
		float expectedSpeed = 500.0f;
		float currentDiameter = 5.0f;
		double lastTime = 0.0;
		// 记录上一个建模点，用于限制相邻点的空间半径变化。
		float lastPositionX = 0.0f;
		float lastPositionY = 0.0f;
		bool hasSample = false;
		bool hasInputSpeed = false;

		StrokeWidthEstimator() = default;
		StrokeWidthEstimator(float baseDiameterValue, float expectedSpeedValue);
		// 追加建模结果；inputSpeed 为负时只推进几何状态并保持当前笔宽。
		InkPoint Append(const ink::stroke_model::Result& result, float inputSpeed = -1.0f);
		// 使用模型插值后的硬件压力追加建模结果；无效压力保持上一真实宽度。
		InkPoint AppendHardwarePressure(const ink::stroke_model::Result& result);
		// 使用 Laser 独立压力比例，并复用相邻点半径变化限速。
		InkPoint AppendLaserPressure(const ink::stroke_model::Result& result);
	};

	// 记录停笔/抬笔阶段的 raw 终点边界，只允许可见尾端单调接近该点。
	struct EndpointAdmissionState
	{
		DirectX::XMFLOAT2 endpoint = {};
		DirectX::XMFLOAT2 approachDirection = {};
		float previousDistance = 0.0f;
		bool active = false;
		bool hasApproachDirection = false;
		bool visualPinned = false;
		bool recovering = false;
		DirectX::XMFLOAT2 recoveryOrigin = {};
	};

	struct EndpointAdmissionResult
	{
		size_t acceptedResultCount = 0;
		bool endpointPinned = false;
		bool geometryChanged = false;
	};

	// 普通笔抬笔时的收尾方式（C2.4）。抬笔不向 modeler 发 Up：惯性收尾会把笔尖甩到弯道外侧。
	enum class PenTerminalDecision : uint8_t
	{
		None,      // 尚未处理抬笔
		Continued, // 补上“模型笔尖到抬笔点”的追赶段（有预测用预测，否则用追赶曲线）
		Settled    // 抬笔前已停在抬笔点：原地收敛后钉到真实抬笔点
	};

	struct PenTerminalResult
	{
		PenTerminalDecision decision = PenTerminalDecision::None;
		size_t acceptedResultCount = 0;
		bool endpointPinned = false;
	};

	// 标记当前几何切片是否包含整笔的真实起点或可见终点。
	// 保存一个 contact 的模型结果、预测结果和三层提交状态。
	struct TailRawSample
	{
		DirectX::XMFLOAT2 position;
		double physicalTime = 0;
		size_t firstPoint = 0;
	};

	// 仅显式诊断启用时由消费者写入；固定数值状态不延长 contact 生命周期。
	// 直线识别用的运动采集。建模流记录真正交给 Modeler 的那次更新产生的输出；物理事件流记录每帧消费到的真实快照。
	// 抬笔补帧（Save/Restore 之间）与预测结果不采集；合成的终态快照只做标记，不当作真实抬起。
	enum class MotionCapturePhase : uint8_t
	{
		Down = 0,
		Move,
		// 抬起（普通笔发 Move）或终点门禁下的更新。
		Terminal,
		// 断触续接：这次更新的输出含 Modeler 对空档的插值，不是人手运动。
		ReconnectBridge,
		// 停笔推进：以停住的位置重复喂入，模型在收敛。
		Settle
	};

	struct MotionCaptureSample
	{
		float x = 0.0f, y = 0.0f;
		float velocityX = 0.0f, velocityY = 0.0f;
		float accelerationX = 0.0f, accelerationY = 0.0f;
		// 模型时间（秒）与生成时的 modelTimeOffset；段内真实相对时间 = modelTime + timeOffset。
		double modelTime = 0.0;
		float timeOffset = 0.0f;
		MotionCapturePhase phase = MotionCapturePhase::Move;
		// 物理接触段：断触续接后加一，禁止跨段积分或差分。
		uint8_t segment = 0;
	};

	enum class InputCapturePhase : uint8_t
	{
		Down = 0,
		Move,
		Up,
		Cancelled,
		// 断触续接后新接触的落下。
		Reconnect
	};

	struct InputCaptureSample
	{
		float x = 0.0f, y = 0.0f; // 客户区 px
		int64_t qpc = 0;
		InputCapturePhase phase = InputCapturePhase::Move;
		// 切工具等合成的终态：只闭合模型，不是真实抬起。
		bool synthetic = false;
		uint8_t segment = 0;
	};

	inline constexpr size_t kMotionCaptureLimit = 16384;

	struct TailInputDiagnostic
	{
		bool enabled = false;
		uint64_t snapshots = 0, moves = 0, maxSkippedSnapshots = 0, reconnects = 0;
		uint64_t handleValue = 0, generation = 0;
		uint32_t tcid = 0, cid = 0, device = 0, source = 0, tool = 0, rgb = 0;
		// 整笔初始 Down 与接续后的当前 contact 分开归属，不能跨代次比较 sequence。
		uint64_t initialHandleValue = 0, initialGeneration = 0;
		uint32_t initialTcid = 0, initialCid = 0, initialDevice = 0, initialSource = 0;
		uint64_t contactDownSequence = 0;
		int64_t contactDownQpc = 0;
		DirectX::XMFLOAT2 contactDownPosition = {};
		uint32_t sourceRecognition = 0, sourceContext = 0, sourceCursor = 0;
		uint64_t sourceGeneration = 0;
		double styleWidthDip = 0;
		float canvasOffsetX = 0, canvasOffsetY = 0;
		int64_t qpcOrigin = 0;
		uint64_t downSequence = 0, lastNonterminalSequence = 0;
		uint64_t terminalPriorSequence = 0, terminalSequence = 0, currentSequence = 0;
		int64_t downQpc = 0, lastNonterminalQpc = 0, terminalPriorQpc = 0, terminalQpc = 0;
		DirectX::XMFLOAT2 downPosition = {}, lastNonterminalPosition = {};
		DirectX::XMFLOAT2 terminalPriorPosition = {}, terminalPosition = {};
		uint64_t upSequence = 0;
		int64_t upQpc = 0;
		DirectX::XMFLOAT2 upPosition = {};
		double upModelTime = 0;
		int32_t upStatus = -1;
		uint64_t upProduced = 0, upAccepted = 0, upGeometryAdded = 0;
		bool upFallback = false, upEndpointPinned = false;
	};

	// 空帧追赶只影响 L0，下一份真实输入决定丢弃还是接纳这段尾迹。
	struct PenSettlingPreview
	{
		bool active = false;
		bool settled = false;
		bool motionTruncated = false;
		double modelTime = 0.0;
		double frameIntervalSeconds = 0.0;
		StrokeWidthEstimator width;
		ink::stroke_model::Result latest = {};
		std::vector<InkPoint> points;
		std::vector<ink::stroke_model::Result> motion;
		std::vector<InkPoint> visibleTail;
		// 同位变压等真实样本也要进入试算，撤回时按原输入时间重放。
		std::vector<ink::stroke_model::Input> stylusInputs;
	};

	struct ActiveStroke
	{
		ink::stroke_model::StrokeModeler modeler;
		// 落笔时锁存；设置切换与断触续接均不能改写本笔的预测方式。
		InkPredictionMode predictionMode = kActivePredictionMode;
		bool liveTaperEnabled = true; // 落笔时按设备锁存，实时显示和最终保存共用。
		EraserShape eraserShape = EraserShape::Circle;
		TailInputDiagnostic tailInputDiagnostic;
		std::vector<ink::stroke_model::Result> modeledResults;
		// stationary/terminal Update 复用该 scratch，避免累计 modeledResults 无界增长。
		std::vector<ink::stroke_model::Result> modelScratch;
		std::vector<ink::stroke_model::Result> predictedResults;
		std::vector<InkPoint> realPoints;
		// 仅保存真实模型输入的物理尾窗；固定容量避免长笔划累计 raw。
		std::array<TailRawSample, 64> tailRawSamples = {};
		size_t tailRawCount = 0;
		// 模型边界独立于可选 raw；固定容量且只访问最近 160ms。
		struct TailModelBoundary { double physicalTime = 0; size_t firstPoint = 0; };
		std::array<TailModelBoundary, 128> tailModelBoundaries = {};
		size_t tailModelBoundaryCount = 0;
		std::vector<InkPoint> predictedPoints;
		std::vector<InkPoint> l0DrawPoints;
		std::vector<InkPoint> previousL0DrawPoints;
		HighlighterGeometry l0HighlighterGeometry;
		// 荧光笔稳定前缀的 CPU 重放缓存，Up 和 resize 都直接重放这里。
		HighlighterGeometry committedHighlighterGeometry;
		size_t convertedResultCount = 0;
		size_t committedIndex = 0;
		// L1 前缀指纹（阶段 B 路径 A）：记录实际画进 L1 的点。抬笔时定稿点列的前缀与它逐点相同，
		// 才能直接沿用 L1 里的前缀像素；不能拿定稿结果与抬笔时的 realPoints 比（末点可能被回改、整笔可能被替换）。
		uint64_t l1PrefixHash = 0;        // 已画进 L1 的点（x、y、r 位模式）的累计哈希
		size_t l1PrefixPointCount = 0;    // 计入哈希的点数；与 committedIndex + 1 不符即视为不匹配
		InkPoint l1PrefixLast = {};       // 最后一个计入的点：下一批追加必须从它接续
		bool l1PrefixExact = false;       // 一点圆橡皮是待替换的例外，其余前缀须与线段栅格一致。
		uint64_t l1PrefixEpoch = 0;       // 起笔（或整段重画）时的 L1 内容世代；之后世代变化说明 L1 被清过或被别的内容写过
		DirtyRegion l1WriteRegion;
		bool l1WriteRegionKnown = true;
		bool l1PrefixSharedStart = false;
		RECT lastL0Rect = { 0, 0, 0, 0 };
		RECT currentL0Rect = { 0, 0, 0, 0 };
		StrokeWidthEstimator widthEstimator;
		StrokeWidthMode widthMode = StrokeWidthMode::SimulatedPressure;
		bool highlighter = false;
		bool hasCommittedGeometry = false;
		InkPoint inputStartPoint = {};
		bool hasInputStartPoint = false;
		POINT lastRawPosition = { 0, 0 };
		bool hasLastRawPosition = false;
		bool idleFrozen = false;
		int visualStableFrameCount = 0;
		double lastMovementInputTime = 0.0;
		// 停笔有效弧长只允许缩短；运动/显示时间保证续画和延迟 Up 不继承错误封顶。
		std::optional<double> liveTipLength;
		double liveTipMovementTime = 0.0;
		double liveTipDisplayTime = 0.0;
		double lastFrameWallTime = 0.0;
		double logicalInputTime = 0.0;
		// 物理 Up 锁住显示年龄与修改边界，断触等待不能继续养粗或重写 Move。
		std::optional<double> terminalDisplayTime;
		size_t terminalFirstPoint = 0;
		DirectX::XMFLOAT2 terminalRawMove = {};
		DirectX::XMFLOAT2 terminalRawUp = {};
		// 抬笔续写结果先放在这里：断触等待期只作临时尾段显示，确认不被接续后才并入 realPoints。
		std::vector<ink::stroke_model::Result> terminalContinuation;
		PenTerminalDecision terminalDecision = PenTerminalDecision::None;
		// 续写段并入后在 realPoints 中的起点；仅供调试反色和诊断记录使用。
		std::optional<size_t> terminalContinuationFirstPoint;
		// 续写诊断：估计速度（px/s）、转弯速率（rad/s）、喂入帧数、续写末点到真实抬笔点的距离。
		float terminalContinuationSpeed = 0.0f;
		float terminalContinuationTurnRate = 0.0f;
		uint32_t terminalContinuationFrames = 0;
		float terminalContinuationEndGap = 0.0f;
		bool captureTerminalTrace = false;
		size_t terminalModelCount = 0;
		size_t terminalAcceptedCount = 0;
		std::array<DirectX::XMFLOAT2, 8> terminalModelTrace = {};
		std::array<DirectX::XMFLOAT2, 8> terminalAcceptedTrace = {};
		// 模型可以跳过已经收敛的静止时间；显示/真实测速仍使用原始时间轴。
		double modelTimeOffset = 0.0;
		bool modelClockStopped = false;
		bool useDisplayTime = false;
		ink::stroke_model::Result latestModeledResult = {};
		EndpointAdmissionState endpointAdmission = {};
		PenSettlingPreview settlingPreview;
		bool hasLatestModeledResult = false;
		// 本笔近期真实移动间隔（秒）：空帧超过其中位数的若干倍才算停笔，避免报点抖动误触发收敛。
		std::array<double, 16> movementIntervals = {};
		size_t movementIntervalCount = 0;
		size_t movementIntervalNext = 0;
		// 进入停笔收敛前最后一次 Tracking 预测的笔锋参考时间；收敛期预测只给位置，不能刷新笔锋年龄。
		double settlingTaperReferenceTime = 0.0;
		// 停笔片段诊断计数；片段结束时由控制器按 InputTrace 通道输出一行。
		struct SettleEpisodeDiagnostic
		{
			bool active = false;
			bool settled = false;
			bool pinned = false;
			bool restored = false;
			double ageSeconds = 0.0;
			double holdSeconds = 0.0;
			size_t samples = 0;
			float pinJumpPx = 0.0f;
			uint32_t recoveryDropped = 0;
			uint32_t frames = 0;
		} settleEpisode;
		// 直线识别的运动采集：落笔时按“直线拉直开启且是普通笔/硬笔”打开；关闭时两个向量保持为空。
		bool motionCaptureEnabled = false;
		bool motionCaptureTruncated = false;
		uint8_t motionCaptureSegment = 0;
		std::vector<MotionCaptureSample> motionCapture;
		std::vector<InputCaptureSample> inputCapture;

		ActiveStroke(float baseDiameter, float expectedSpeed,
			StrokeWidthMode widthModeValue = StrokeWidthMode::SimulatedPressure,
			bool highlighterValue = false);
		// 清空长度并保留已分配容量，供绘制线程复用模型对象。
		void Reset(float baseDiameter, float expectedSpeed,
			StrokeWidthMode widthModeValue = StrokeWidthMode::SimulatedPressure,
			bool highlighterValue = false);
	};

	// 落笔时打开运动采集并预留容量，避免短笔反复扩容；预留失败只是不预留。
	inline void BeginMotionCapture(ActiveStroke& stroke, bool enabled) noexcept
	{
		stroke.motionCaptureEnabled = enabled;
		stroke.motionCaptureTruncated = false;
		stroke.motionCaptureSegment = 0;
		stroke.motionCapture.clear();
		stroke.inputCapture.clear();
		if (!enabled) return;
		try
		{
			stroke.motionCapture.reserve(512);
			stroke.inputCapture.reserve(256);
		}
		catch (...) {}
	}

	// 一次成功的 Modeler 更新之后调用：outputs 是这次更新新产生的输出。超限或分配失败时停止追加并标记截断。
	inline void CaptureModelOutputs(ActiveStroke& stroke,
		std::span<const ink::stroke_model::Result> outputs, MotionCapturePhase phase) noexcept
	{
		if (!stroke.motionCaptureEnabled || stroke.motionCaptureTruncated) return;
		try
		{
			for (const auto& result : outputs)
			{
				if (stroke.motionCapture.size() >= kMotionCaptureLimit)
				{
					stroke.motionCaptureTruncated = true;
					return;
				}
				stroke.motionCapture.push_back({ result.position.x, result.position.y,
					result.velocity.x, result.velocity.y, result.acceleration.x, result.acceleration.y,
					result.time.Value(), static_cast<float>(stroke.modelTimeOffset), phase, stroke.motionCaptureSegment });
			}
		}
		catch (...) { stroke.motionCaptureTruncated = true; }
	}

	inline void CaptureInputSample(ActiveStroke& stroke, float x, float y, int64_t qpc,
		InputCapturePhase phase, bool synthetic) noexcept
	{
		if (!stroke.motionCaptureEnabled || stroke.motionCaptureTruncated) return;
		if (stroke.inputCapture.size() >= kMotionCaptureLimit)
		{
			stroke.motionCaptureTruncated = true;
			return;
		}
		try { stroke.inputCapture.push_back({ x, y, qpc, phase, synthetic, stroke.motionCaptureSegment }); }
		catch (...) { stroke.motionCaptureTruncated = true; }
	}

	// 将中心线转换为固定竖直矩形沿路径扫掠的几何；单点生成一个点击矩形。
	HighlighterGeometry BuildHighlighterGeometry(const std::vector<InkPoint>& points);
	// 原地重建荧光笔几何并复用 primitive 容量，供每帧 L0 热路径使用。
	void RebuildHighlighterGeometry(
		std::span<const InkPoint> points, HighlighterGeometry& output);
	// 首次物理 Up 锁定显示时间和可修改尾段边界。
	void LockPenTerminalState(ActiveStroke& stroke, double physicalUpTime,
		DirectX::XMFLOAT2 lastRawMove, DirectX::XMFLOAT2 rawUp) noexcept;
	// 成功续接后恢复实时显示年龄，下一次 Up 重新捕获边界。
	void ClearPenTerminalState(ActiveStroke& stroke) noexcept;
	double ResolvePenDisplayTime(const ActiveStroke& stroke) noexcept;
	// 模型失败时保留真实 Up，且不能回写物理 Up 前的确认点。
	void AppendTerminalFallbackPoint(ActiveStroke& stroke, const InkPoint& finalPoint);
	// 有界记录模型与接纳尾段供诊断，不修改笔迹几何。
	void CapturePenTerminalTrace(ActiveStroke& stroke) noexcept;
	// 无 HWND：直接验证生产笔锋几何、真实模型停笔和完成/Stored 时间边界。
	int RunPenTaperProductionProbe() noexcept;
	// 用已确认真实点生成普通笔完成态尾段，并烘入最终笔锋宽度。
	// 进程显式环境开关，默认关闭；Move 热路径只读取 Down 锁存的 enabled。
	bool IsPenTailTraceEnabled() noexcept;
	void RecordPenTailModelBoundary(ActiveStroke& stroke, double physicalTime) noexcept;
	void RecordPenTailRawInput(ActiveStroke& stroke,
		DirectX::XMFLOAT2 position, double physicalTime) noexcept;
	void BuildCompletedPenTail(const ActiveStroke& stroke,
		double liveTipTaperSeconds, std::vector<InkPoint>& output);
	// 把完成态真实点转换为不含 time/prediction 的持久 Stroke；scratch 由绘制线程复用。
	std::optional<InkStroke> FinalizeStoredStroke(const ActiveStroke& stroke,
		StoredInkStyle style, double liveTipTaperSeconds,
		std::vector<InkPoint>& scratch, float canvasOffsetX = 0.0f,
		float canvasOffsetY = 0.0f);
	// Shape 完成态只保存固定 Down 与最终 Up 两个端点。
	std::optional<InkStroke> FinalizeStoredShape(
		const ShapePrimitive& primitive, StoredInkStyle style,
		float canvasOffsetX = 0.0f, float canvasOffsetY = 0.0f);
	// 活动终点优先取最后一个有效 prediction，再回退建模末点和原始输入。
	DirectX::XMFLOAT2 ResolveShapeLiveEndpoint(
		std::span<const ink::stroke_model::Result> predictedResults,
		DirectX::XMFLOAT2 modeledEndpoint, bool hasModeledEndpoint,
		DirectX::XMFLOAT2 rawEndpoint, bool forceRawEndpoint = false) noexcept;
	// Shape 与普通实时几何共用 L0；任一一方变化都必须重放完整共享层。
	constexpr bool ShouldRebuildSharedL0(bool hasActiveShape,
		bool shapeGeometryChanged, bool otherLiveGeometryChanged) noexcept
	{
		return !hasActiveShape || shapeGeometryChanged || otherLiveGeometryChanged;
	}

	// 描述 Stored Stroke 栅格化目标；origin 是目标左上角对应的 Canvas 坐标。
	// scale 为目标像素/画布像素（C2a 缩放就绪约束 4）：精绘恒为 1，低分辨率概览使用 1/8 等比例的近似路径。
	struct StoredStrokeRasterTarget
	{
		const OperatorLayerResources* operatorLayer = nullptr;
		float originX = 0.0f;
		float originY = 0.0f;
		int width = 0;
		int height = 0;
		float scale = 1.0f;
		// 只绑定 Add 目标（概览直接应用路径，C2a S9）：此时 operatorLayer 可以没有 Retain 目标，
		// 由调用方设置的双源混合把每个图元的 Retain 乘到目标上；参数图形不支持此模式。
		bool singleTarget = false;
	};

	struct StoredStrokeRasterResult
	{
		bool succeeded = false;
		RECT dirty = {};
	};

	struct StoredStrokePointRange
	{
		size_t begin = 0;
		size_t end = 0;

		friend bool operator==(const StoredStrokePointRange&,
			const StoredStrokePointRange&) noexcept = default;
	};

	// 返回与目标 Canvas 区域相交的连续笔段；每段保留两侧连接点。
	std::vector<StoredStrokePointRange> PlanStoredStrokeRasterRanges(
		const InkStroke& stroke, const StoredStrokeRasterTarget& target);

	// 从持久对象重建最终 operator；全屏首次提交与 tile cache 共用此入口。
	StoredStrokeRasterResult DrawStoredStroke(const InkStroke& stroke, InkRenderer& renderer,
		const StoredStrokeRasterTarget& target, std::vector<InkPoint>& pointScratch,
		HighlighterGeometry& highlighterScratch);

	// 编辑焦点层：把一项画进调用方操作层（L2 不含该项）。普通墨迹与图形都可；transientShape 非空时
	// 以一次性候选图形代替其显示，不进入长期图形缓存。调用方负责先清空目标层。
	StoredStrokeRasterResult DrawFocusLayerItem(const InkStroke& stroke,
		const ::draw3::shapes::ShapeObject* transientShape, InkRenderer& renderer,
		const StoredStrokeRasterTarget& target, std::vector<InkPoint>& pointScratch,
		HighlighterGeometry& highlighterScratch);
	// 落定：焦点层与单位 L0 按完成笔画首次提交的同一仿射算子解析到 L2。
	bool ResolveFocusLayerToL2(InkRenderer& renderer, const OperatorLayerResources& focusLayer, RECT dirty);

	// 将矩形并入已有脏区。
	void UnionRectInPlace(RECT& target, const RECT& addition);
	// 判断矩形是否为空。
	bool IsEmptyRect(const RECT& rect);
	// 将矩形裁剪到当前画布。
	RECT ClampRectToCanvas(RECT rect, int width, int height);
	// 返回完整画布矩形。
	RECT GetFullCanvasRect(int width, int height);
	// 计算一段墨迹点覆盖的脏矩形。
	RECT RectFromStrokePoints(std::span<const InkPoint> points, int width, int height,
		StrokeShape shape = StrokeShape::RoundCapsule);
	// 同 RectFromStrokePoints，但单点按 DrawStrokeOrDot 实际绘制的右伸短胶囊求包围盒。
	RECT RectFromStrokeOrDotPoints(std::span<const InkPoint> points, int width, int height,
		StrokeShape shape = StrokeShape::RoundCapsule);
	RECT RectFromEraserPoints(std::span<const InkPoint> points, EraserShape shape, int width, int height);
	int DrawEraserStrokeOrDot(InkRenderer& renderer, std::span<const InkPoint> points,
		EraserShape shape, DirectX::XMFLOAT4 color);
	// Shape dirty bounds 覆盖线宽、AA、反向拖动和填充内部。
	RECT RectFromShapePrimitive(const ShapePrimitive& primitive,
		ShapePrimitiveKind kind, int width, int height);
	// 激光脏区按每点实体半径覆盖固定 5px 漫反射和抗锯齿 padding。
	RECT RectFromLaserPoints(std::span<const InkPoint> points,
		float dpiScale, int width, int height);
	// 更新原始坐标并判断是否发生有效移动。
	bool UpdateRawPositionAndDetectMovement(ActiveStroke& stroke, const POINT& rawPosition);
	// 建模笔尖到达原始终点且单帧剩余位移足够小时才视为收敛。
	bool IsModeledTipSettled(
		std::span<const ink::stroke_model::Result> modeledResults,
		DirectX::XMFLOAT2 rawEndpoint, double frameIntervalSeconds) noexcept;
	// 空帧样本年龄不超过 max(目标帧, 保持门槛) 时仍是 Tracking 并保留运动期 prediction，超过才进入停笔收敛。
	bool ShouldStartEndpointSettling(
		double sampleAgeSeconds, double frameIntervalSeconds, double holdSeconds = 0.0) noexcept;
	// 记录一次真实位置变化相对上次真实移动的间隔；停顿/冻结/断档（>=50ms）不入样本。
	void RecordPenMovementInterval(ActiveStroke& stroke, double intervalSeconds) noexcept;
	// 保持门槛 = clamp(2.5 × 近期移动间隔中位数, 目标帧, 40ms)；样本不足 4 个时取 min(2.5 × 目标帧, 40ms)。
	double ResolveEndpointSettlingHoldSeconds(
		const ActiveStroke& stroke, double frameIntervalSeconds) noexcept;
	// 首次补送同点 Move 时保存模型。下一次移动或终态入模前决定是否撤回。
	void BeginPenSettlingPreview(ActiveStroke& stroke, DirectX::XMFLOAT2 endpoint,
		double lastModelTime, double frameIntervalSeconds);
	bool UpdatePenSettlingStylus(ActiveStroke& stroke, ink::stroke_model::Input input);
	bool ResolvePenSettlingPreview(ActiveStroke& stroke, DirectX::XMFLOAT2 position,
		double realTime, bool terminal, double& lastModelTime);
	// 收敛/恢复期过滤 prediction：收敛中按终点门禁只读副本截断，钉住后不预测，恢复中只留沿新方向前进的部分。
	void FilterSettlingPredictedResults(ActiveStroke& stroke, DirectX::XMFLOAT2 rawEndpoint) noexcept;
	// 保存最近一次成功 Update 的末端状态，scratch 清空后仍可判断内部收敛。
	void CaptureLatestModeledResult(ActiveStroke& stroke,
		std::span<const ink::stroke_model::Result> modeledResults) noexcept;
	// 返回固定大小的最新建模末端视图。
	std::span<const ink::stroke_model::Result> LatestModeledTip(
		const ActiveStroke& stroke) noexcept;
	// 以当前可见尾点为起点，建立 raw endpoint 的单调接纳边界。
	void BeginEndpointAdmission(ActiveStroke& stroke,
		DirectX::XMFLOAT2 endpoint) noexcept;
	// 只转换 scratch 中的安全前缀；触边/折返时钉住一个精确 raw endpoint。
	EndpointAdmissionResult AppendEndpointBoundedModeledPoints(
		ActiveStroke& stroke,
		std::span<const ink::stroke_model::Result> modeledResults,
		float inputSpeed, double endpointTime, bool pinEndpointAtEnd = false);
	// 抬笔点的 Move 已喂给 modeler，results 是它的输出。按抬笔时的运动状态决定收尾方式：
	// 运动中抬笔把输出照常并入并生成续写缓冲；已停在抬笔点时沿用门禁。调用前后 modeler 状态相同。
	PenTerminalResult AppendPenTerminalMovePoints(ActiveStroke& stroke,
		std::span<const ink::stroke_model::Result> results, DirectX::XMFLOAT2 rawUp,
		const ink::stroke_model::Input& upMoveInput, float inputSpeed,
		double frameIntervalSeconds, float dpiScale);
	// 笔画确定结束（不会再被接续）时把续写缓冲并入 realPoints；每次抬笔至多生效一次。
	void CommitPenTerminalContinuation(ActiveStroke& stroke);
	// 恢复正常 Tracking 后解除终点门禁，但保留 scratch 容量和最新内部状态。
	void ClearEndpointAdmission(ActiveStroke& stroke) noexcept;
	// 固定旧可见停点，过滤恢复运动中的残余回摆前缀，不补新的 raw 直线。
	void AppendRecoveryModeledPoints(ActiveStroke& stroke,
		std::span<const ink::stroke_model::Result> results,
		DirectX::XMFLOAT2 rawEndpoint, float inputSpeed);
	// 给低频远控留出跨多个报点的余量。只有届时模型也已停稳，才按长停衔接。
	inline constexpr double kPenLongStopSeconds = 0.250;
	// 画布长时间没有出帧时，单次 Update 仍须在当前采样预算内。试算不改正式时间轴。
	inline double BoundPenModelTime(double requested, double previous, const StrokeTimingProfile& profile) noexcept
	{
		return (requested - previous) * profile.min_output_rate > profile.max_outputs_per_call
			? previous + kPenLongStopSeconds : requested;
	}
	double ResolvePenModelInputTime(ActiveStroke& stroke, double realTime,
		double lastModelTime, const StrokeTimingProfile& profile) noexcept;
	// 模型与视觉均稳定后冻结停笔输入。
	void UpdateIdleFreezeState(ActiveStroke& stroke, bool rawMoved,
		bool modelSettled, double liveTipDurationSeconds);
	// 转换尚未处理的真实建模结果；SpeedEraser 必须显式提供本次原始输入宽度区间。
	bool AppendEraserSizeAnchor(ActiveStroke& stroke, const SpeedEraserWidthInterval& interval);
	void AppendNewModeledPoints(ActiveStroke& stroke, float inputSpeed = -1.0f,
		const SpeedEraserWidthInterval* speedEraserWidth = nullptr);
	// 使用笔宽估算器副本重建预测绘制点。
	void RebuildPredictedPoints(ActiveStroke& stroke);
	// 返回预测末端相对真实末端的时长。
	double GetPredictionDurationSeconds(const ActiveStroke& stroke);
	// 重建当前 L0 的真实尾部和预测点。
	void RebuildL0DrawPoints(ActiveStroke& stroke, double liveTipDurationSeconds,
		StrokeShape shape, int width, int height);
	struct LiveRasterSubmission
	{
		RECT dirty = {};
		bool succeeded = true; // 空几何是合法 no-op，提交失败必须与空 dirty 区分。
	};
	// 将保护窗口之前的稳定前缀提交到 L1。
	LiveRasterSubmission CommitStablePrefixToL1(ActiveStroke& stroke, double liveTipDurationSeconds,
		double predictionDurationSeconds, DirectX::XMFLOAT4 color, StrokeShape shape,
		InkRenderer& renderer, int width, int height);
	LiveRasterSubmission DrawProvisionalRoundEraserCircleToL1(ActiveStroke& stroke, const InkPoint& point,
		InkRenderer& renderer, int width, int height);
	// 橡皮不保留 L0，直接把新增真实点提交到 L1。只有调用方确认独占 L1 时才可替换暂存圆。
	LiveRasterSubmission CommitEraserRealPointsToL1(ActiveStroke& stroke, StrokeShape shape,
		InkRenderer& renderer, int width, int height, bool ownsStableLayer = false);
	// 维护 L1 前缀指纹。batch 是本次画进 L1 的逻辑点列：restart 为真表示从笔画起点整段（重）画；
	// 否则 batch[0] 必须是上一批的最后一点。exactGeometry 为假表示画出的不是这些点的线段。
	// 世代、空层和来源状态在绑定 L1 之前取得；已知来源的共享前缀仍要在抬笔时验证区域。
	void NoteL1PrefixDrawn(ActiveStroke& stroke, std::span<const InkPoint> batch,
		bool restart, bool exactGeometry, uint64_t layerEpoch, bool layerWasEmpty, bool layerContactOwned) noexcept;
	uint64_t HashL1PrefixPoints(std::span<const InkPoint> points) noexcept;
	// 路径 A 的尾段绘制结果。eligible 为假表示条件不满足且没有绘制，调用方改走整笔重画（路径 B）。
	struct CompletedTailRasterResult
	{
		bool eligible = false;
		bool succeeded = false;
		RECT dirty = {}; // 整笔（含已在 L1 的前缀）的外包矩形
		RECT tailDirty = {};
	};
	// 抬笔路径 A：L1 已含这一笔的前缀且与定稿点列的前缀逐点相同时，只把最终尾段画进 liveLayer。
	// finalPoints 是定稿后的画布局部坐标点列（笔为拟合、收尖后的结果；荧光笔和橡皮为真实点）。
	// originX/originY 是入库时使用的画布偏移：入库坐标 = 局部坐标 + 偏移，重放时再减回。往返不能逐点还原时
	// （偏移较大或带小数），L1 里按局部坐标画的前缀与日后的整笔重放会有可见差异，此时不走路径 A。
	// liveLayer 必须已清空。regionalOk 允许试画共享起笔的尾段，调用方须在合成前完成区域检查。
	CompletedTailRasterResult DrawCompletedStrokeTail(const ActiveStroke& stroke, const StoredInkStyle& style,
		std::span<const InkPoint> finalPoints, InkRenderer& renderer, const OperatorLayerResources& liveLayer,
		float originX, float originY, int width, int height, HighlighterGeometry& highlighterScratch,
		bool regionalOk = false);
	// 清空并重绘当前 L0 实时内容。
	bool DrawL0LiveComposite(ActiveStroke& stroke, DirectX::XMFLOAT4 color,
		StrokeShape shape, InkRenderer& renderer, bool clearLayer = true);
}

// 多个实现单元共享的内部策略，不导出到模块使用方。
namespace Inkeys::Drawing::Draw3::ink_prediction_detail
{
	StrokeTimingProfile GetStrokeTimingProfile(StrokeTimingProfileId id);
	double GetLiveTipDurationSeconds(const StrokeTimingProfile& profile);
	size_t FindProtectedStartIndex(
		std::span<const InkPoint> points, double protectedDurationSeconds);
}

module;

#include <cstddef>
#include <cstdint>
#include <span>

export module Inkeys.CV.LineRecognition;

export import Inkeys.CV.ShapeRecognition;

// 直线意图判定：只读入参的纯函数，可在任意线程调用。不暴露 OpenCV 类型。
// 端点默认是真实落笔点与真实抬起点；运动证据（速度、加速度、转向、速度谷）只用于有上限地放宽容差或确认否决，
// 不推翻往复、波浪、折角、出锋与圆弧的否决。运动数据不完整时不拉直。
export namespace Inkeys::CV
{
	// 建模流样本：画布 px，速度 px/s，加速度 px/s²；time 是段内真实相对时间（秒）。
	// phase：0 落笔、1 移动、2 终态、3 续接插值、4 停笔推进（与 Draw3 的采集阶段一致）。
	struct LineModelSample
	{
		float x = 0.0f, y = 0.0f;
		float velocityX = 0.0f, velocityY = 0.0f;
		float accelerationX = 0.0f, accelerationY = 0.0f;
		double time = 0.0;
		std::uint8_t phase = 1;
		std::uint8_t segment = 0;
	};

	// 物理事件流样本：画布 px；time 是相对落笔的真实时间（秒）。
	// phase：0 落笔、1 移动、2 抬起、3 取消、4 续接落下。
	struct LineInputSample
	{
		float x = 0.0f, y = 0.0f;
		double time = 0.0;
		std::uint8_t phase = 1;
		bool synthetic = false;
		std::uint8_t segment = 0;
	};

	// 书写语境用的前一笔：画布 px 包围盒、代表笔宽，以及落笔与抬起时刻（与本笔同一时间轴，秒）。
	struct LineContextStroke
	{
		float left = 0.0f, top = 0.0f, right = 0.0f, bottom = 0.0f;
		float width = 0.0f;
		double startTime = 0.0;
		double endTime = 0.0;
	};

	struct LineRecognitionInput
	{
		std::span<const InkPoint> points;
		std::span<const LineModelSample> modeled;
		std::span<const LineInputSample> input;
		// 采集过且没有截断。
		bool motionComplete = false;
		ShapeRecognitionContext context;
		// 本笔落笔时刻（与前一笔同一时间轴，秒）。
		double startTime = 0.0;
		// 窗口里本笔之前的笔画，最旧在前（只用最近 8 笔）。
		std::span<const LineContextStroke> previous;
		const ShapeRecognitionCancellation* cancellation = nullptr;
		// 停留纠正：笔仍按着、停在 holdPoint。终点取停留点；不看速度与加速度趋势（出锋、速度剖面、
		// 弧线与拐角的速度证据、目标修正证据），偏离容差放宽；几何判定照常。
		bool dwell = false;
		InkPoint holdPoint = {};
	};

	enum class LineRejectReason : std::uint8_t
	{
		None = 0,
		InvalidInput,
		MotionIncomplete,
		MissingEndpoint,
		TooShort,
		Writing,
		Flick,
		Backtrack,
		Wave,
		Corner,
		Arc,
		Closed,
		Deviation,
		// 速度剖面不像奔向终点（接近匀速、没有加速-减速的单峰）。
		SpeedProfile,
		Cancelled
	};
	const char* LineRejectReasonName(LineRejectReason reason) noexcept;

	// 参数档：0 桌面·间接与屏幕笔（间接输入在大屏模式下也归这一档），1 桌面·手指，2 大屏（屏幕笔与手指）。
	enum class LineTier : std::uint8_t
	{
		DesktopPen = 0,
		DesktopTouch = 1,
		LargeScreen = 2
	};
	const char* LineTierName(LineTier tier) noexcept;

	// 全部特征（判定单位：桌面档 DIP，大屏档毫米或虚拟毫米）；诊断与离线标定用。
	struct LineRecognitionFeatures
	{
		LineTier tier = LineTier::DesktopPen;
		// 判定单位 / 画布 px（按 x、y 分别）。
		float unitPerPixelX = 1.0f, unitPerPixelY = 1.0f;
		bool physicalUnit = false;
		float chord = 0.0f, pathLength = 0.0f;
		float minimumLength = 0.0f;
		// 书写语境：连写笔数、周围字迹尺寸中位数。
		std::uint32_t writingChain = 0;
		float writingSize = 0.0f;
		float maxDeviation = 0.0f, meanDeviation = 0.0f;
		float backtrackRatio = 0.0f, backtrackMax = 0.0f;
		std::uint32_t waveExtrema = 0;
		float cornerAngleDegrees = 0.0f, cornerPosition = 0.0f, cornerConcentration = 0.0f;
		bool cornerSpeedValley = false;
		float bowCoverage = 0.0f, bowPeakPosition = 0.0f;
		bool bowOneSided = false;
		// 速度（判定单位 / 秒）。
		float peakSpeed = 0.0f, liftSpeed = 0.0f, liftSpeedRatio = 0.0f;
		bool liftLowConfidence = false;
		float bell = 0.0f, bellThreshold = 0.0f;
		std::uint32_t speedPeaks = 0;
		float curvatureSpread = 0.0f;
		float totalTurnDegrees = 0.0f, netTurnDegrees = 0.0f;
		// 目标修正证据。
		float correction = 0.0f, correctionPosition = 0.0f, missBefore = 0.0f, missAfter = 0.0f;
		float tolerance = 0.0f, relaxedTolerance = 0.0f;
		// 端点修正量（判定单位）。
		float startShift = 0.0f, endShift = 0.0f;
	};

	struct LineRecognitionResult
	{
		bool accepted = false;
		// 直线两端（画布 px）：默认是真实落笔点与真实抬起点。
		InkPoint start = {}, end = {};
		float quality = 0.0f;
		LineRejectReason reason = LineRejectReason::InvalidInput;
		LineRecognitionFeatures features;
	};

	LineRecognitionResult RecognizeLine(const LineRecognitionInput& input) noexcept;
}

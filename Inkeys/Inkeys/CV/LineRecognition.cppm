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
		// 多笔直线的逐笔运动判定：只做出锋、单笔往复与速度剖面（含单峰度、修正证据等特征），
		// 不看最短长度、书写语境与几何偏离（这些在整体上判定）。
		bool motionPiece = false;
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
		// 平滑后横向偏离的峰转折数（圆弧为 1）与前进方向的显著反转数（圆弧为 0）：多峰或有反转都不按圆弧否决。
		std::uint32_t bowHumps = 0, bowReversals = 0;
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

	// 多笔线形（虚线、多笔直线、延伸）的一笔：点列与运动数据（画布 px），落笔与抬笔时刻（与 previous 同一时间轴，秒）。
	struct LinePiece
	{
		std::span<const InkPoint> points;
		std::span<const LineModelSample> modeled;
		std::span<const LineInputSample> input;
		bool motionComplete = false;
		double startTime = 0.0;
		double endTime = 0.0;
	};

	enum class LineGroupRejectReason : std::uint8_t
	{
		None = 0,
		InvalidInput,
		TooFewPieces,
		// 节太短（点虚线）。
		Dot,
		SegmentTooLong,
		SegmentNotStraight,
		Direction,
		NotCollinear,
		Polyline,
		Order,
		GapTooSmall,
		GapTooLarge,
		GapIrregular,
		TimeGap,
		TooShort,
		Writing,
		Backtrack,
		Motion,
		MotionUnmeasured,
		Arc,
		Deviation,
		Disconnected,
		NoExtension,
		// 多笔直线：某一笔几乎是在重描其余的笔（没有贡献新的长度）。
		Retrace,
		// 多笔直线：短节之间隔着虚线间隔，留给虚线判定。
		DashLike,
		Cancelled
	};
	const char* LineGroupRejectReasonName(LineGroupRejectReason reason) noexcept;

	// 判定单位下的特征（诊断用）。
	struct LineGroupFeatures
	{
		LineTier tier = LineTier::DesktopPen;
		float unitPerPixelX = 1.0f, unitPerPixelY = 1.0f;
		std::uint32_t pieceCount = 0;
		float length = 0.0f, tolerance = 0.0f;
		float maxDeviation = 0.0f, meanDeviation = 0.0f;
		float maxAngleDegrees = 0.0f, polylineDegrees = 0.0f;
		float medianPiece = 0.0f, maxPiece = 0.0f, minPiece = 0.0f;
		float minGap = 0.0f, maxGap = 0.0f, medianGap = 0.0f;
		float maxTimeGap = 0.0f;
		float width = 0.0f;
		// 多笔直线：可测笔数；第一笔没通过运动判定的笔（序号）与原因。
		std::uint32_t measured = 0;
		std::int32_t failedPiece = -1;
		LineRejectReason pieceReason = LineRejectReason::None;
		float extension = 0.0f;
	};

	struct LineGroupResult
	{
		bool accepted = false;
		// 两端与线宽（画布 px）。
		InkPoint start = {}, end = {};
		float width = 0.0f;
		float quality = 0.0f;
		// 虚线：各节中心线的平均长度与平均间隔（画布 px，沿拟合线投影）。其他种类为 0。
		float dashLength = 0.0f, dashGap = 0.0f;
		LineGroupRejectReason reason = LineGroupRejectReason::InvalidInput;
		LineGroupFeatures features;
	};

	// 直线虚线：三节以上，按入库顺序。只看几何，不看速度与加速度。
	struct DashedLineInput
	{
		std::span<const LinePiece> pieces;
		// 前几节属于一条已落地的虚线（延长）：它们之间以及与下一节之间不检查节间时间。
		std::size_t leadingGroupCount = 0;
		ShapeRecognitionContext context;
		const ShapeRecognitionCancellation* cancellation = nullptr;
	};
	LineGroupResult RecognizeDashedLine(const DashedLineInput& input) noexcept;

	// 多笔直线：几笔原始手绘合成一条直线（逐笔运动判定 + 整体几何）；或者延伸一条已纠正的直线（hasAnchor，
	// 新笔不做运动判定，方向固定为原线方向）。衔接处允许重合，不限长度。
	struct MultiStrokeLineInput
	{
		std::span<const LinePiece> pieces;
		bool hasAnchor = false;
		InkPoint anchorStart = {}, anchorEnd = {};
		float anchorWidth = 0.0f;
		ShapeRecognitionContext context;
		// 后缀之前的笔画（书写语境，最旧在前）。
		std::span<const LineContextStroke> previous;
		const ShapeRecognitionCancellation* cancellation = nullptr;
	};
	LineGroupResult RecognizeMultiStrokeLine(const MultiStrokeLineInput& input) noexcept;

	// 判定单位与分档：与直线拉直同一规则。
	struct LineUnits
	{
		LineTier tier = LineTier::DesktopPen;
		float unitPerPixelX = 1.0f, unitPerPixelY = 1.0f;
	};
	LineUnits ResolveLineUnits(const ShapeRecognitionContext& context) noexcept;

	// 相邻拼接：新线的一端靠近前一条直线的一端、方向相近、另一端偏离前一条延长线不超过容差时，
	// 把新线放到延长线上，近端与前一条的端点重合。不满足时 snapped 为假，端点不变。
	struct LineSnapResult
	{
		bool snapped = false;
		// 新线哪一端被拼到前一条上：0 起点、1 终点。
		std::uint8_t nearEnd = 0;
		InkPoint start = {}, end = {};
	};
	LineSnapResult SnapLineToNeighbor(InkPoint start, InkPoint end, InkPoint previousStart, InkPoint previousEnd,
		const LineUnits& units) noexcept;

	// 虚线落地的节长拟合：输入线长、平均节长、平均间隔、线宽（画布 px，中心线口径），
	// 按平均密度取整节数（至少 2），节长与间隔同比例伸缩，使首节从起点开始、末节结束在终点。
	// 输出以线宽为单位，供 ShapeStyle::dashLength/dashGap 使用；输入无效时 valid 为假。
	struct DashFitResult
	{
		bool valid = false;
		int count = 0;
		float dashUnits = 0.0f, gapUnits = 0.0f;
	};
	DashFitResult FitDashPattern(double length, double dash, double gap, double width) noexcept;

	// 箭头头部：杆（一条已有的直线或虚线）一端补画的“>”。只看几何，不看速度。
	enum class ArrowRejectReason : std::uint8_t
	{
		None = 0,
		InvalidInput,
		TooManyPieces,
		// 头部顶点离杆端太远。
		ApexFar,
		// 只有一侧有翼（多笔头部只画了一翼）。
		OneWing,
		WingShort,
		WingLong,
		WingNotStraight,
		// 单翼与杆反方向的夹角不在范围内（沿杆描回去、横着或开口朝外）。
		WingAngle,
		OpeningWide,
		WingUnbalanced,
		// 混入不属于头部的笔。
		StrayStroke,
		Cancelled
	};
	const char* ArrowRejectReasonName(ArrowRejectReason reason) noexcept;

	struct ArrowHeadFeatures
	{
		LineTier tier = LineTier::DesktopPen;
		float unitPerPixelX = 1.0f, unitPerPixelY = 1.0f;
		std::uint32_t pieceCount = 0;
		// 判定单位：杆长、杆宽、顶点到杆端的距离、翼长上限、两翼长度与夹角（度）、总张角（度）。
		float shaftLength = 0.0f, shaftWidth = 0.0f;
		float apexDistance = 0.0f, wingLimit = 0.0f;
		float wingLength[2] = {}, wingAngle[2] = {};
		float opening = 0.0f;
	};

	struct ArrowHeadInput
	{
		InkPoint shaftStart = {}, shaftEnd = {};
		// 杆线宽（画布 px）。
		float shaftWidth = 0.0f;
		// 头部各笔，按入库顺序（1–4 笔）。
		std::span<const LinePiece> pieces;
		ShapeRecognitionContext context;
		const ShapeRecognitionCancellation* cancellation = nullptr;
	};

	struct ArrowHeadResult
	{
		bool accepted = false;
		// 箭尖在 shaftEnd 一端为真，在 shaftStart 一端为假。
		bool tipAtEnd = true;
		// 头长与总宽（以杆线宽为单位），取手绘两翼的平均；供 ShapeStyle::arrowHeadLength/arrowHeadWidth 使用。
		float headLength = 0.0f, headWidth = 0.0f;
		float quality = 0.0f;
		ArrowRejectReason reason = ArrowRejectReason::InvalidInput;
		ArrowHeadFeatures features;
	};
	ArrowHeadResult RecognizeArrowHead(const ArrowHeadInput& input) noexcept;
}

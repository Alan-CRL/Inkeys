module;

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

export module Inkeys.CV.ShapeRecognition;

export namespace Inkeys::CV
{
	enum class ShapeType : std::uint8_t
	{
		Unknown = 0,
		// 摆正后的矩形；兼容旧名称，几何同时写入 ShapeResult::rectangle。
		AxisAlignedRectangle = 1,
		// 保留倾斜角的矩形。
		RotatedRectangle = 2,
		Ellipse = 3,
		Triangle = 4,
		RegularPolygon = 5,
		// 凸四边形：菱形、平行四边形、梯形与一般四边形，子类见 ShapeGeometry::variant。
		Quadrilateral = 6,
		// 直线拉直的输出（由 Inkeys.CV.LineRecognition 判定，不参与闭合图形的模型竞争）。
		Line = 7
	};

	// 三角形与四边形的子类。规整从约束最多的一档开始试，改动超过变形限度就退到下一档。
	enum class ShapeVariant : std::uint8_t
	{
		None = 0, // 一般三角形、一般四边形，或不分子类的图形
		EquilateralTriangle, IsoscelesTriangle, RightTriangle, IsoscelesRightTriangle,
		Rhombus, Parallelogram, IsoscelesTrapezoid, RightTrapezoid, Trapezoid
	};

	// 输入方式决定手部噪声与书写尺寸的量级，参数按此分档。
	enum class ShapeInputClass : std::uint8_t
	{
		Indirect = 0,   // 鼠标、触摸板、数位板
		ScreenPen = 1,  // 屏幕笔
		DirectTouch = 2 // 手指直接触摸
	};

	// 设备模式：桌面绘制按 DIP 定尺寸门槛，大屏触摸按物理尺寸。
	enum class ShapeDeviceMode : std::uint8_t
	{
		Desktop = 0,
		LargeTouch = 1
	};

	// 识别的取消：在后缀、模型与拟合初值之间轮询；为空表示不可取消。
	struct ShapeRecognitionCancellation
	{
		bool (*poll)(const void* state) noexcept = nullptr;
		const void* state = nullptr;
		bool Requested() const noexcept { return poll && poll(state); }
	};

	struct InkPoint
	{
		float x = 0.0f;
		float y = 0.0f;
		float width = 0.0f;
	};

	struct InkStrokeView
	{
		std::span<const InkPoint> points;
	};

	struct AxisAlignedRectangle
	{
		float left = 0.0f;
		float top = 0.0f;
		float right = 0.0f;
		float bottom = 0.0f;
	};

	// 分类模型与可输出的 ShapeType 分离，未接入渲染的形状也能参与竞争。
	enum class ShapeModelKind : std::uint8_t
	{
		Rectangle, Line, Ellipse, Triangle, Quadrilateral, RegularPolygon
	};
	inline constexpr std::size_t kShapeModelKindCount = 6;
	// 单次识别最多接收的笔画数，与 Draw3 回找上限一致。
	inline constexpr std::size_t kMaximumShapeStrokeCount = 20;
	// 跨后缀仲裁最多接收的假设数：每个后缀笔数一组，每组每个模型一个。
	inline constexpr std::size_t kMaximumShapeHypothesisCount = kMaximumShapeStrokeCount * kShapeModelKindCount;

	// 修正图形的几何，全部为画布 px；角度为弧度，y 轴向下。
	struct ShapeGeometry
	{
		InkPoint center = {};
		// 矩形为两条边长；椭圆为两条完整轴长。
		float width = 0.0f;
		float height = 0.0f;
		// 矩形与椭圆的倾斜角；正多边形为第一个顶点的方位角。
		float rotation = 0.0f;
		// 正多边形的边数与外接圆半径。
		std::uint32_t sides = 0;
		float radius = 0.0f;
		// 等腰（含等腰直角）三角形的 triangle[0] 是顶角，直角三角形的 triangle[0] 是直角顶点。
		std::array<InkPoint, 3> triangle = {};
		// 四边形的顶点，按轮廓顺序；梯形的两底是 quad[0]→quad[1] 与 quad[3]→quad[2]。
		std::array<InkPoint, 4> quad = {};
		ShapeVariant variant = ShapeVariant::None;
		bool square = false;
		bool circle = false;
	};

	enum class ShapeScaleFallbackReason : std::uint8_t
	{
		None, PhysicalUnavailable, IndirectInput, UnrecognizedSource, MappingMismatch,
		MissingProvenance, DisplayChanged, SourceChanged, InvalidPhysicalScale
	};

	struct ShapeRecognitionContext
	{
		float dipPerPixelX = 1.0f;
		float dipPerPixelY = 1.0f;
		bool physicalScaleTrusted = false;
		float millimetersPerDipX = 0.0f;
		float millimetersPerDipY = 0.0f;
		ShapeScaleFallbackReason scaleFallbackReason = ShapeScaleFallbackReason::PhysicalUnavailable;
		ShapeInputClass inputClass = ShapeInputClass::Indirect;
		// 触摸面板的物理长边；未知时为 0，按笔记本尺寸处理。
		float surfaceLongEdgeMillimeters = 0.0f;
		// 设置里的“大屏触摸 / 普通设备”；尺寸门槛先按它分档。
		ShapeDeviceMode deviceMode = ShapeDeviceMode::Desktop;
		// 屏幕短边（DIP）；大屏模式下没有可信 EDID 时据此定门槛，未知为 0。
		float screenShortSideDip = 0.0f;
		// 停留纠正：误差门槛（轮廓带容差、最低置信度）比抬笔放宽，其余门槛不变。
		bool dwell = false;
	};

	struct ShapeResult
	{
		ShapeType type = ShapeType::Unknown;
		float confidence = 0.0f;
		// 仅 AxisAlignedRectangle 有效。
		AxisAlignedRectangle rectangle = {};
		ShapeGeometry geometry = {};
	};

	enum class ShapeRecognitionRejectReason : std::uint8_t
	{
		None = 0,
		InvalidStrokeCount,
		InvalidDpiScale,
		SourcePointLimit,
		StrokeResamplingFailed,
		InvalidSampleSet,
		InvalidMedianWidth,
		HullTooSmall,
		InvalidHullGeometry,
		HullIsNotQuadrilateral,
		InvalidBounds,
		ShapeTooSmall,
		AspectRatioTooLarge,
		RectangularityTooLow,
		PathLengthRatioOutOfRange,
		StrokeEdgeRatioTooLow,
		OffEdgeRatioTooHigh,
		EdgeCoverageTooLow,
		InvalidLineFit,
		AxisDeviationTooLarge,
		TotalCoverageTooLow,
		ConfidenceTooLow,
		OpenCvException,
		UnexpectedException,
		NoViableModel,
		AmbiguousModels,
		UnsupportedShape,
		CornerSupportTooLow,
		EdgeGapTooLarge,
		SnapAngleTooLarge,
		SnapDisplacementTooLarge,
		EquivalentModel,
		// 以下为保护“随意圈画”与规整变形的否决原因。
		TailTooLong,
		GapTooLarge,
		TotalGapTooLarge,
		LoopedStroke,
		DeformationTooLarge,
		IrregularPolygon,
		// 笔迹在中途离开轮廓带过长：轮廓上另有结构（例如房子形的屋顶），不是这个图形。
		DetourTooLong,
		// 笔迹的角点结构已确认为另一种图形：确实有五、六个角，或是明显不带直角的四边形。
		StructureMismatch,
		// 识别被取消（有更新的笔画到达）。
		Cancelled
	};

	// 一档参数。绝对量已按输入方式与物理标尺解析为 DIP；数值为凭经验的初值。
	struct ShapeRecognitionThresholds
	{
		ShapeInputClass inputClass = ShapeInputClass::Indirect;
		bool physicalScaleApplied = false;
		std::size_t maximumStrokeCount = kMaximumShapeStrokeCount;
		std::size_t maximumPointsPerStroke = 1024;
		std::size_t maximumTotalSampledPoints = 4096;
		float resampleSpacingDip = 2.0f;
		// 书写大小保护：短边低于此值不纠正。
		float minimumShortSideDip = 56.0f;
		float minimumShortSideWidthMultiple = 8.0f;
		float maximumAspectRatio = 6.0f;
		std::array<float, 4> approximationEpsilonRatios = {
			0.02f, 0.03f, 0.04f, 0.05f
		};
		// 容差 = clamp(max(下限, 短边×相对量, 笔宽×倍数), 下限, 上限)。
		float minimumEdgeBandDip = 6.0f;
		float maximumEdgeBandDip = 20.0f;
		float edgeBandShortSideRatio = 0.06f;
		// 大于 0 时上限改为 max(下限, 短边×该值)，用于物理尺度的输入方式。
		float maximumEdgeBandShortSideRatio = 0.0f;
		float edgeBandWidthMultiple = 0.75f;
		// 缺边保护：每条直边实测覆盖的最低比例。
		float minimumEdgeCoverage = 0.50f;
		// 每一笔去尾后至少这一比例落在轮廓带内，否则它不属于这个图形。
		float minimumStrokeOnEdgeRatio = 0.50f;
		// 笔迹中途连续离开轮廓带的最长一段占周长的上限，另以 2×容差为下限。
		float maximumDetourPerimeterRatio = 0.05f;
		float minimumPathPerimeterRatio = 0.70f;
		float maximumPathPerimeterRatio = 2.50f;
		// 单笔路径超过周长的该倍数视为绕圈涂画。
		float maximumSingleStrokePathRatio = 1.50f;
		float minimumConfidence = 0.70f;
		float minimumModelMargin = 0.06f;
		// 闭合：缺口与尾巴的限度，均为拟合周长的比例，另以 2×容差为下限。
		float maximumGapPerimeterRatio = 0.08f;
		float maximumTotalGapPerimeterRatio = 0.15f;
		float maximumTailPerimeterRatio = 0.06f;
		// 角区长度占相邻较短边的比例；角区内尖角与内切圆弧之间的笔迹不计残差。
		float cornerZoneEdgeRatio = 0.30f;
		// 规整。
		float maximumSnapAngleDegrees = 10.0f;
		float maximumSnapDisplacementRatio = 0.20f;
		float squareAspectTolerance = 0.10f;
		float circleAspectTolerance = 0.12f;
		float maximumDeformationToleranceMultiple = 1.5f;
		float maximumPolygonVertexDeviationRatio = 0.18f;
		// 角点结构已确认（确实画了这么多个角）时放宽到此值：手绘的五、六边形很少规整。
		float maximumConfirmedPolygonVertexDeviationRatio = 0.35f;
		// 子类判定。边长为相对差，角度为度。
		float equilateralSideTolerance = 0.12f;
		float isoscelesSideTolerance = 0.10f;
		float rightAngleToleranceDegrees = 8.0f;
		float parallelToleranceDegrees = 8.0f;
		float rhombusSideTolerance = 0.10f;
		float trapezoidBaseAngleToleranceDegrees = 8.0f;
		// 边中段净转向（圆弧证据）对多边形与椭圆的质量修正幅度。
		float curvatureEvidenceWeight = 0.12f;
		std::size_t maximumFitIterations = 6;
	};

	// 按输入方式与物理标尺解析当次生效的参数。
	ShapeRecognitionThresholds ResolveShapeRecognitionThresholds(
		const ShapeRecognitionContext& context) noexcept;

	struct ShapeHypothesis
	{
		ShapeModelKind model = ShapeModelKind::Rectangle;
		bool closed = true;
		bool eligible = false;
		bool canCorrect = false;
		float quality = 0.0f;
		float residual = 1.0f;
		float coverage = 0.0f;
		float inlierRatio = 0.0f;
		float toleranceDip = 0.0f;
		float toleranceDipX = 0.0f;
		float toleranceDipY = 0.0f;
		float fittedAngleDegrees = 0.0f;
		float snapDisplacementDip = 0.0f;
		std::size_t group = 0;
		std::size_t strokeCount = 0;
		ShapeRecognitionRejectReason rejectionReason = ShapeRecognitionRejectReason::NoViableModel;
		// 拟合角点及修正矩形均为画布 px；角度、残差和容差在 DIP 中计算。
		std::array<InkPoint, 4> fittedCorners = {};
		AxisAlignedRectangle correction = {};
		// 规整后的输出；canCorrect 为真时有效。
		ShapeType outputType = ShapeType::Unknown;
		ShapeGeometry geometry = {};
		std::uint32_t sides = 0;
		// 质量分的构成：quality = baseQuality - curvaturePenalty。
		float baseQuality = 0.0f;
		float curvaturePenalty = 0.0f;
		// 边中段净转向占整圈的比例：圆弧接近 1，直边多边形接近 0；无法测量时为负。
		float curvatureEvidence = -1.0f;
		// 闭合测量，单位 DIP。
		float perimeterDip = 0.0f;
		float pathPerimeterRatio = 0.0f;
		float largestGapDip = 0.0f;
		float totalGapDip = 0.0f;
		float gapLimitDip = 0.0f;
		float totalGapLimitDip = 0.0f;
		float longestTailDip = 0.0f;
		float tailLimitDip = 0.0f;
		std::size_t tailCount = 0;
		std::size_t trimmedPointCount = 0;
		// 原迹到规整后轮廓的 P90 距离及其限度。
		float deformationDip = 0.0f;
		float deformationLimitDip = 0.0f;
		float minimumEdgeCoverage = 1.0f;
		float minimumStrokeOnEdgeRatio = 1.0f;
		// 笔迹中途连续离开轮廓带的最长一段及其限度。
		float longestDetourDip = 0.0f;
		float detourLimitDip = 0.0f;
		// 各边中段转向的最大绝对值，度；仅供诊断。
		float largestEdgeBendDegrees = 0.0f;
		// 正多边形各顶点偏离自由拟合顶点的最大值与外接圆半径之比；其它模型为 0。
		float vertexDeviationRatio = 0.0f;
		// 按收紧的容差计算的残差：区分“都在宽容差内”的不同图形。
		float strictResidual = 1.0f;
		// 正多边形的角点结构：各边自由拟合出的多边形的严格残差、内角范围（度）、最短边与平均边长之比。
		float structureResidual = 1.0f;
		float structureMinimumAngleDegrees = 0.0f;
		float structureMaximumAngleDegrees = 0.0f;
		float structureMinimumEdgeRatio = 0.0f;
		// 自由多边形贴合、每个角都是真实的角，且明显比矩形与椭圆贴得更紧。
		bool structureConfirmed = false;
		bool rotationSnapped = false;
		bool aspectSnapped = false;
		std::array<ShapeRecognitionRejectReason, 8> failures = {};
		std::size_t failureCount = 0;
	};

	struct ShapeSelection
	{
		std::size_t index = (std::numeric_limits<std::size_t>::max)();
		float margin = 0.0f;
		ShapeRecognitionRejectReason rejectionReason = ShapeRecognitionRejectReason::NoViableModel;
	};

	struct ShapeEvaluation
	{
		std::array<ShapeHypothesis, kShapeModelKindCount> hypotheses = {};
		std::size_t count = 0;
		ShapeSelection selection = {};
		ShapeResult result = {};
		// 整组否决：贴合最好的闭合模型只因太小、或椭圆只因闭合检查被否决，或角点结构的边是圆弧。
		// 此时全部假设只留作诊断，不得进入跨后缀的仲裁；否决原因见 selection.rejectionReason。
		bool vetoed = false;
	};

	struct ShapeRecognitionStrokeDiagnostics
	{
		std::size_t sourcePointCount = 0;
		std::size_t sampledPointCount = 0;
		// 诊断模式保留识别器实际使用的重采样点，便于离线精确复现。
		std::vector<InkPoint> sampledPoints;
		float pathLength = std::numeric_limits<float>::quiet_NaN();
		float onEdgeRatio = std::numeric_limits<float>::quiet_NaN();
		std::array<float, 4> edgeContributionLength = {};
		std::array<std::size_t, 4> edgePointCount = {};
	};

	struct ShapeRecognitionDiagnostics
	{
		ShapeRecognitionThresholds thresholds = {};
		ShapeRecognitionRejectReason rejectionReason =
			ShapeRecognitionRejectReason::None;
		std::array<ShapeRecognitionRejectReason, 24> failedConditions = {};
		std::size_t failedConditionCount = 0;
		std::size_t inputStrokeCount = 0;
		std::size_t sourcePointCount = 0;
		std::size_t sampledPointCount = 0;
		std::size_t hullPointCount = 0;
		std::size_t approximatedCornerCount = 0;
		std::array<std::size_t, 4> approximationCornerCounts = {};
		float selectedApproximationEpsilonRatio =
			std::numeric_limits<float>::quiet_NaN();
		float maximumQuadCornerDistance = std::numeric_limits<float>::quiet_NaN();
		float maximumQuadCornerDistanceRatio =
			std::numeric_limits<float>::quiet_NaN();
		AxisAlignedRectangle bounds = {};
		float dpiScale = std::numeric_limits<float>::quiet_NaN();
		float medianWidth = std::numeric_limits<float>::quiet_NaN();
		float minimumShortSide = std::numeric_limits<float>::quiet_NaN();
		float shortSide = std::numeric_limits<float>::quiet_NaN();
		float longSide = std::numeric_limits<float>::quiet_NaN();
		float aspectRatio = std::numeric_limits<float>::quiet_NaN();
		float hullArea = std::numeric_limits<float>::quiet_NaN();
		float hullPerimeter = std::numeric_limits<float>::quiet_NaN();
		float rectangularity = std::numeric_limits<float>::quiet_NaN();
		float sourcePathLength = std::numeric_limits<float>::quiet_NaN();
		float rectanglePerimeter = std::numeric_limits<float>::quiet_NaN();
		float pathPerimeterRatio = std::numeric_limits<float>::quiet_NaN();
		float edgeBand = std::numeric_limits<float>::quiet_NaN();
		float edgeBandDip = std::numeric_limits<float>::quiet_NaN();
		std::array<InkPoint, 4> selectedQuad = {};
		std::size_t selectedQuadCornerCount = 0;
		std::array<float, 4> edgeCoverage = {
			std::numeric_limits<float>::quiet_NaN(),
			std::numeric_limits<float>::quiet_NaN(),
			std::numeric_limits<float>::quiet_NaN(),
			std::numeric_limits<float>::quiet_NaN()
		};
		std::array<float, 4> edgeCoveredLength = {
			std::numeric_limits<float>::quiet_NaN(),
			std::numeric_limits<float>::quiet_NaN(),
			std::numeric_limits<float>::quiet_NaN(),
			std::numeric_limits<float>::quiet_NaN()
		};
		std::array<float, 4> edgeLargestGap = edgeCoveredLength;
		std::array<float, 4> edgeDistanceP50 = edgeCoveredLength;
		std::array<float, 4> edgeDistanceP90 = edgeCoveredLength;
		std::array<float, 4> edgeDistanceP95 = edgeCoveredLength;
		std::array<ShapeRecognitionStrokeDiagnostics, kMaximumShapeStrokeCount> strokes = {};
		float minimumStrokeOnEdgeRatio = std::numeric_limits<float>::quiet_NaN();
		float totalCoverage = std::numeric_limits<float>::quiet_NaN();
		float offEdgeRatio = std::numeric_limits<float>::quiet_NaN();
		// 前置过滤：凸包最小外接矩形的短边（DIP），以及离凸包边界过远的笔迹长度占比。
		float hullShortSideDip = std::numeric_limits<float>::quiet_NaN();
		float hullOffEdgeRatio = std::numeric_limits<float>::quiet_NaN();
		float confidence = std::numeric_limits<float>::quiet_NaN();
		bool accepted = false;
		ShapeRecognitionContext context = {};
		std::array<ShapeHypothesis, kShapeModelKindCount> hypotheses = {};
		std::size_t hypothesisCount = 0;
		float modelMargin = 0.0f;
		float fittedAngleDegrees = 0.0f;
		float snapDisplacementDip = 0.0f;
	};

	const char* ShapeRecognitionRejectReasonName(
		ShapeRecognitionRejectReason reason) noexcept;

	const char* ShapeScaleFallbackReasonName(ShapeScaleFallbackReason reason) noexcept;
	const char* ShapeModelKindName(ShapeModelKind model) noexcept;
	const char* ShapeTypeName(ShapeType type) noexcept;
	const char* ShapeVariantName(ShapeVariant variant) noexcept;
	const char* ShapeInputClassName(ShapeInputClass inputClass) noexcept;
	ShapeSelection SelectShapeHypothesis(std::span<const ShapeHypothesis> hypotheses,
		const ShapeRecognitionContext& context) noexcept;
	ShapeEvaluation EvaluateInkShapes(std::span<const InkStrokeView> strokes,
		const ShapeRecognitionContext& context,
		ShapeRecognitionDiagnostics* diagnostics = nullptr,
		const ShapeRecognitionCancellation* cancellation = nullptr) noexcept;
	ShapeResult RecognizeInkShape(std::span<const InkStrokeView> strokes,
		const ShapeRecognitionContext& context,
		ShapeRecognitionDiagnostics* diagnostics = nullptr) noexcept;

	// 识别边界不暴露 OpenCV 类型；任何异常都按 Unknown 关闭失败。
	ShapeResult RecognizeInkShape(
		std::span<const InkStrokeView> strokes, float dpiScale,
		ShapeRecognitionDiagnostics* diagnostics = nullptr) noexcept;
}

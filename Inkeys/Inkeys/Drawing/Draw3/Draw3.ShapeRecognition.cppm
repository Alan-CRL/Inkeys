module;

#include "Draw3.SpeedEraser.h"

#include <array>
#include <span>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

export module Inkeys.Drawing.Draw3.shape_recognition;

export import Inkeys.CV.ShapeRecognition;
export import Inkeys.CV.LineRecognition;

import Inkeys.Drawing.Draw3.ink_document;
import Inkeys.Drawing.Draw3.ink_history;

export namespace Inkeys::Drawing::Draw3
{
	struct ShapeRecognitionScaleSnapshot
	{
		CV::ShapeRecognitionContext context;
		std::uint64_t displayGeneration = 0;
		std::uintptr_t monitor = 0;
		std::uint64_t sourceGeneration = 0;
		std::uint32_t sourceContext = 0, sourceCursor = 0, sourceKind = 0;
		bool physicalAvailable = false;
	};

	struct ShapeStrokeProvenance
	{
		RenderItemId item;
		ShapeRecognitionScaleSnapshot scale;
	};

	// 只读取显示和来源事实，不继承速度橡皮的响应/调测策略。
	ShapeRecognitionScaleSnapshot CaptureShapeRecognitionScale(
		const SpeedEraser::DisplayScale& display, const SpeedEraser::InputSource& source) noexcept;
	CV::ShapeRecognitionContext ResolveShapeRecognitionContext(
		const ShapeRecognitionScaleSnapshot& current,
		std::span<const ShapeStrokeProvenance> provenance,
		std::span<const RenderItemId> items) noexcept;

	// 一笔是怎么结束的；在决定结束的分支上写下，本任务只写进诊断，留给直线识别区分行为。
	enum class RecognitionStrokeEndReason : std::uint8_t
	{
		Unknown = 0,
		PenUp,
		ReconnectExpired,
		Evicted,
		AdmissionSeal,
		PalmInterrupt
	};
	const char* RecognitionStrokeEndReasonName(RecognitionStrokeEndReason reason) noexcept;

	// 建模流的一个样本：真正交给 Modeler 的那次更新产生的输出。画布 px（已加落笔时锁存的视口），
	// 速度 px/s、加速度 px/s²；modelTime + timeOffset 是段内的真实相对时间（秒）。
	// phase 与 Draw3 的 MotionCapturePhase 取值一致：0 落笔、1 移动、2 终态、3 续接插值、4 停笔推进。
	struct RecognitionMotionSample
	{
		float x = 0.0f, y = 0.0f;
		float velocityX = 0.0f, velocityY = 0.0f;
		float accelerationX = 0.0f, accelerationY = 0.0f;
		double modelTime = 0.0;
		float timeOffset = 0.0f;
		std::uint8_t phase = 1;
		std::uint8_t segment = 0;
	};

	// 物理事件流的一个样本：每帧消费到的真实快照。画布 px，QPC 原值。
	// phase 与 Draw3 的 InputCapturePhase 取值一致：0 落笔、1 移动、2 抬起、3 取消、4 续接落下。
	struct RecognitionInputSample
	{
		float x = 0.0f, y = 0.0f;
		std::int64_t qpc = 0;
		std::uint8_t phase = 1;
		// 切工具等合成的终态，不是真实抬起。
		bool synthetic = false;
		std::uint8_t segment = 0;
	};

	// 运动数据块（格式 2）：只在直线拉直开启、工具是普通笔或硬笔时采集；否则 captured 为假、两个序列为空。
	struct RecognitionMotionBlock
	{
		static constexpr std::uint32_t kFormatVersion = 2;
		std::uint32_t formatVersion = kFormatVersion;
		bool captured = false;
		// 超过上限或分配失败时停止追加；直线识别遇到截断一律不拉直。
		bool truncated = false;
		std::int64_t qpcOrigin = 0;
		std::int64_t qpcFrequency = 0;
		// 落笔时锁存的视口；样本已经加过它，这里只供诊断。
		float viewportX = 0.0f, viewportY = 0.0f;
		std::vector<RecognitionMotionSample> modeled;
		std::vector<RecognitionInputSample> input;
	};

	// 箭头纠正的杆锚点：提交记录时，前一个可见历史项若是形状直线（形状工具画的，或窗口之外的纠正直线），
	// 由绘制线程把它的身份、两端、线宽与颜色拷进记录。识别线程只在这条记录是窗口首条时使用。
	struct RecognitionLineAnchor
	{
		bool valid = false;
		RenderItemId item = {};
		CV::InkPoint start = {}, end = {};
		// 描边线宽（画布 px，已含图形变换）与颜色。
		float width = 0.0f;
		std::uint32_t rgb = 0;
		float opacity = 1.0f;
	};

	// 识别用的笔画记录：入库时从画布复制一份，之后不可变；识别线程只读它，不读画布与历史。
	struct RecognitionStroke
	{
		static constexpr std::uint32_t kFormatVersion = 1;
		std::uint32_t formatVersion = kFormatVersion;
		// 原稿身份：进程内递增，不随历史改写变化。
		std::uint64_t originId = 0;
		RenderItemId item = {};
		// 以下两项只用于诊断。
		std::size_t strokeIndex = 0;
		InkPixelBounds itemBounds = {};
		// 场景键与内容戳：连续性与有效性都靠它们判断。
		InkGuid pageGuid = {};
		std::uint64_t sceneGeneration = 0;
		std::uint64_t interactionGeneration = 0;
		std::uint64_t contentStampBefore = 0;
		std::uint64_t contentStampAfter = 0;
		StoredInkStyle style = {};
		// 由点列计算的包围盒（画布 px）。
		InkPixelBounds bounds = {};
		std::vector<StoredInkPoint> points;
		// 笔的设定宽度（画布 px，即笔宽估计器的基准直径）：线形纠正的线宽下限。0 表示未知（旧日志回放）。
		float nominalWidth = 0.0f;
		// 来源与标尺；hasProvenance 为假时只有显示快照可用，输入方式按间接输入处理。
		bool hasProvenance = false;
		ShapeRecognitionScaleSnapshot scale = {};
		CV::ShapeDeviceMode deviceMode = CV::ShapeDeviceMode::Desktop;
		float screenShortSideDip = 0.0f;
		// 入库时“形状纠正”开关快照的版本；提案落地前与当前版本比对。
		std::uint64_t correctionVersion = 0;
		RecognitionMotionBlock motion;
		RecognitionStrokeEndReason endReason = RecognitionStrokeEndReason::Unknown;
		std::int64_t commitQpc = 0;
		// 用户真实抬起的时刻，只用于性能统计；由切页、切工具、手掌等收尾而没有真实抬起时为 0。
		std::int64_t liftQpc = 0;
		// 纠正落地时的笔震动：这一笔由笔绘制、笔身份可确认时为它的 tablet cursor id，否则为 0（不震）。
		std::uint32_t hapticCursorId = 0;
		RecognitionLineAnchor lineAnchor;
	};
	using RecognitionStrokeRef = std::shared_ptr<const RecognitionStroke>;

	// 由点列补齐包围盒；点列为空时返回假。
	bool FinalizeRecognitionStrokeBounds(RecognitionStroke& stroke) noexcept;

	// 一组笔画的识别上下文：显示与设备模式取最新一笔；输入方式全组一致才采用；
	// 物理标尺要求每一笔自身可信，且显示器、显示代次、标尺数值与最新一笔一致。
	CV::ShapeRecognitionContext ResolveRecognitionGroupContext(
		std::span<const RecognitionStroke* const> group) noexcept;

	struct ShapeCorrectionPlan
	{
		std::vector<RenderItemId> sourceItems;
		InkStroke replacement;
		StrokeTileFootprint footprint;
		float confidence = 0.0f;
		// 箭头纠正的锚点杆：第一项是窗口之外的形状直线，与头部各笔一起原地标为条件原稿（其余来源仍须是普通笔迹）。
		bool firstIsShapeAnchor = false;

		ShapeCorrectionPlan(std::vector<RenderItemId> sources,
			InkStroke stroke, StrokeTileFootprint replacementFootprint,
			float score) noexcept;
	};

	enum class ShapeCandidateCollectionStopReason : std::uint8_t
	{
		None = 0,
		InvalidDpiScale,
		NoActiveItem,
		MissingHistoryItem,
		InactiveItem,
		EffectivelyHiddenItem,
		ConditionalItem,
		StrokeIndexOutOfRange,
		NonPenStroke,
		InvalidWidth,
		StyleMismatch,
		HiddenBranch,
		HistoryStart,
		MaximumCandidateCount,
		UnexpectedException,
		// 与已并入的笔画在几何上明确无关，回找到此结束。
		UnrelatedStroke
	};

	enum class ShapeRecognitionAttemptOutcome : std::uint8_t
	{
		VisionRejected = 0,
		Accepted,
		NotSelected,
		MissingReplacementWidth,
		InvalidReplacement,
		FootprintFailed,
		UnexpectedException
	};

	struct ShapeRecognitionAttemptDiagnostics
	{
		std::size_t strokeCount = 0;
		std::size_t sourcePointCount = 0;
		std::vector<RenderItemId> sourceItems;
		InkPixelBounds bounds = {};
		StoredInkStyle style = {};
		float representativeWidth = 0.0f;
		CV::ShapeRecognitionDiagnostics vision = {};
		ShapeRecognitionAttemptOutcome outcome =
			ShapeRecognitionAttemptOutcome::VisionRejected;
	};

	struct ShapeRecognitionStrokePathDiagnostics
	{
		RenderItemId itemId = {};
		std::size_t strokeIndex = 0;
		std::size_t sourcePointCount = 0;
		bool pathTruncated = false;
		std::vector<CV::InkPoint> pointsDip;
	};

	struct ShapeRecognitionDatasetDiagnostics
	{
		ShapeCandidateCollectionStopReason collectionStopReason =
			ShapeCandidateCollectionStopReason::None;
		std::size_t collectedStrokeCount = 0;
		std::size_t collectedPointCount = 0;
		float dpiScale = 0.0f;
		std::vector<ShapeRecognitionStrokePathDiagnostics> strokes;
		std::vector<ShapeRecognitionAttemptDiagnostics> attempts;
		std::size_t acceptedStrokeCount = 0;
		bool accepted = false;
		CV::ShapeRecognitionContext context;
		CV::ShapeRecognitionRejectReason selectionReason = CV::ShapeRecognitionRejectReason::NoViableModel;
		float selectionMargin = 0.0f;
		// 回找：判断相关性的连接距离、各后缀（最近 1 笔、2 笔……）是否有闭合迹象、实际完整评估的后缀笔数。
		float linkDistancePx = 0.0f;
		std::vector<std::uint8_t> suffixLooksClosed;
		std::vector<std::size_t> evaluatedSuffixes;
		// 完整评估次数的上限；0 表示不限。
		std::size_t maximumFullEvaluations = 0;
		CV::ShapeType acceptedType = CV::ShapeType::Unknown;
		std::int64_t elapsedMicroseconds = 0;
		// 后台识别：提案编号（0 表示没有提案）与排队、计算两段时间。
		std::uint64_t proposalId = 0;
		std::int64_t queueMicroseconds = -1;
		std::int64_t computeMicroseconds = -1;
		// 计算期间因画布接触暂停的时间（计在 elapsed 与 compute 之内；纯计算 = compute − pause）。
		std::int64_t pausedMicroseconds = 0;
		// 末尾那笔的记录：带运动块时数据集写出 motion_* 行（格式 7），供直线识别回放与标定。
		RecognitionStrokeRef motionRecord;
		// 末尾那笔的直线判定（闭合图形未胜出且直线拉直开启时才有）。
		std::optional<CV::LineRecognitionResult> line;
		// 直线判定实际用到的上下文与书写语境（前几笔的包围盒、笔宽与起止时刻）：回放据此精确重跑。
		struct LineTrace
		{
			CV::ShapeRecognitionContext context;
			double startTime = 0.0;
			std::vector<CV::LineContextStroke> previous;
		};
		std::optional<LineTrace> lineTrace;
		// 多笔线形的判定（虚线、多笔直线、延伸）：每种取被接受的那一次，否则取最长后缀的那一次。
		struct LineGroupTrace
		{
			const char* kind = "";
			std::size_t pieces = 0;
			CV::LineGroupResult result;
		};
		std::vector<LineGroupTrace> lineGroups;
		// 箭头判定：杆来源（group / anchor）、头部笔数与结果。
		struct ArrowTrace
		{
			const char* source = "";
			std::size_t pieces = 0;
			CV::ArrowHeadResult result;
		};
		std::optional<ArrowTrace> arrowTrace;
	};

	void SetShapeRecognitionDiagnosticsEnabled(bool enabled) noexcept;
	bool ShapeRecognitionDiagnosticsEnabled() noexcept;
	const char* ShapeCandidateCollectionStopReasonName(
		ShapeCandidateCollectionStopReason reason) noexcept;
	// 数据集文本：每行一条记录；点列已分段，单行不超过日志的单条上限。
	std::string FormatShapeRecognitionDatasetDiagnostics(
		const ShapeRecognitionDatasetDiagnostics& diagnostics);
	// 格式化并写入日志的 ShapeRecognition 调试通道（不写标准输出、不创建控制台）。
	void WriteShapeRecognitionDatasetDiagnostics(
		const ShapeRecognitionDatasetDiagnostics& diagnostics) noexcept;

	struct ShapeGroupRecognitionOptions
	{
		// 单次最多完整评估的后缀数；0 表示不限（后台识别不受绘制线程的耗时约束）。
		std::size_t maximumFullEvaluations = 4;
		// 窗口更早一端的链条为什么结束；适配入口用它还原回找的停止原因。
		ShapeCandidateCollectionStopReason chainStop = ShapeCandidateCollectionStopReason::None;
		// 与窗口等长时，只有非零位置可以作为后缀的起点（被代表的组整体进出）；为空表示任意。
		std::span<const std::uint8_t> suffixStartAllowed;
		const CV::ShapeRecognitionCancellation* cancellation = nullptr;
		// 停留纠正：评估时的判定语境带上停留标志（误差门槛放宽）。
		bool dwell = false;
	};

	// 纯识别的结果：胜出的是窗口末尾的 strokeCount 笔；替换图形与它自身的瓦片足迹已构造好，
	// 来源项的足迹由持有历史的一方并入。
	struct ShapeGroupRecognition
	{
		std::size_t strokeCount = 0;
		CV::ShapeType type = CV::ShapeType::Unknown;
		CV::ShapeVariant variant = CV::ShapeVariant::None;
		float quality = 0.0f;
		InkStroke replacement;
		StrokeTileFootprint replacementFootprint;

		ShapeGroupRecognition(std::size_t count, const CV::ShapeHypothesis& winner,
			InkStroke stroke, StrokeTileFootprint footprint) noexcept;
	};

	// 回找、分组、评估与仲裁，只读入参；窗口按入库顺序（最旧在前）。可在任意线程调用。
	std::optional<ShapeGroupRecognition> RecognizeShapeGroup(
		std::span<const RecognitionStroke* const> window,
		const ShapeGroupRecognitionOptions& options,
		ShapeRecognitionDatasetDiagnostics* diagnostics = nullptr) noexcept;

	// 从画布与历史的可见末尾构造识别记录（测试、回放与同步入口使用）。
	// 链条在历史条件（不可见、条件项、非普通笔迹等）处结束，原因写进 chainStop。
	std::vector<RecognitionStroke> CollectRecognitionStrokes(
		const InkCanvas& canvas, const CanvasRuntimeHistory& history,
		const ShapeRecognitionScaleSnapshot& current,
		std::span<const ShapeStrokeProvenance> provenance,
		ShapeCandidateCollectionStopReason& chainStop);

	std::optional<ShapeCorrectionPlan> BuildShapeCorrectionPlan(
		const InkCanvas& canvas, const CanvasRuntimeHistory& history,
		const ShapeRecognitionScaleSnapshot& current,
		std::span<const ShapeStrokeProvenance> provenance,
		ShapeRecognitionDatasetDiagnostics* diagnostics = nullptr) noexcept;

	std::optional<ShapeCorrectionPlan> BuildShapeCorrectionPlan(
		const InkCanvas& canvas, const CanvasRuntimeHistory& history,
		float dpiScale,
		ShapeRecognitionDatasetDiagnostics* diagnostics = nullptr) noexcept;

	// 提案里参与识别的一段（入库顺序）：普通笔画（items 只有一项）或被代表的组（representative 是已落地的纠正图形，
	// items 是它代表的原稿）。基于原始笔迹的再识别可以含多个组，与普通笔画交错。
	struct RecognitionProposalSegment
	{
		bool group = false;
		RenderItemId representative = {};
		std::vector<RenderItemId> items;
		std::vector<std::uint64_t> origins;
	};

	enum class RecognitionProposalKind : std::uint8_t
	{
		Shape = 0,
		// 线形纠正：直线（单笔、多笔、延伸）、虚线与箭头；都受“线形纠正”（直线拉直位）控制。
		Line,
		DashedLine,
		Arrow
	};

	// 落地后窗口里“被代表的组”的种类：直线组可被延伸，虚线组可被续画延长；虚线组不参与图形与直线的后缀。
	// 箭头组既不参与图形后缀，也不作为延伸、延长或箭头的杆。
	enum class RecognitionGroupKind : std::uint8_t
	{
		Shape = 0,
		Line,
		DashedLine,
		Arrow
	};

	// 识别线程交给绘制线程的结果。绘制线程只做比较与布尔检查，全部相符才落地。
	struct RecognitionProposal
	{
		std::uint64_t id = 0;
		// 产生它的识别任务与任务发出时的改写版本：绘制线程只接受当前在途任务、当前版本的结果。
		std::uint64_t jobId = 0;
		std::uint64_t rewriteVersion = 0;
		RecognitionProposalKind kind = RecognitionProposalKind::Shape;
		// 依据的最后一条记录上的场景键、内容戳、交互代次与开关快照。
		InkGuid pageGuid = {};
		std::uint64_t sceneGeneration = 0;
		std::uint64_t interactionGeneration = 0;
		std::uint64_t contentStamp = 0;
		std::uint64_t correctionVersion = 0;
		// 参与识别的原稿身份，与落地时预期在可见末尾看到的历史项（都按入库顺序）。
		std::vector<std::uint64_t> sourceOrigins;
		std::vector<RenderItemId> expectedVisibleItems;
		// 参与识别的各段；含组时落地走候选事务（再识别），否则是普通纠正。
		std::vector<RecognitionProposalSegment> segments;
		std::optional<ShapeGroupRecognition> result;
		bool HasGroups() const noexcept
		{
			for (const RecognitionProposalSegment& segment : segments) if (segment.group) return true;
			return false;
		}
		std::int64_t enqueueQpc = 0, startQpc = 0, completeQpc = 0;
		// 计算期间因画布接触暂停的时间（计在 start 到 complete 之内）。
		std::int64_t pausedMicroseconds = 0;
		// 性能统计：实际计算时间，不含排队与上面的暂停；-1 表示未知。
		std::int64_t computeMicroseconds = -1;
		// 末尾那条记录的笔震动身份（见 RecognitionStroke::hapticCursorId）。
		std::uint32_t hapticCursorId = 0;
		// 线形提案：识别给出的两端与线宽（画布 px）。落地前相邻拼接从这两端重新计算，替换图形随之重建。
		bool hasLineGeometry = false;
		CV::InkPoint lineStart = {}, lineEnd = {};
		float lineWidth = 0.0f;
		CV::LineUnits lineUnits = {};
		// 替换图形当前的两端：初始等于识别结果，相邻拼接后改写；落地时写进窗口里的组。
		CV::InkPoint lineFinalStart = {}, lineFinalEnd = {};
		// 末尾那条记录最后一次真实抬起的时刻（没有时取提交时刻）：虚线提案从这里起算暂扣时长。
		std::int64_t tailLiftQpc = 0;
		// 性能统计：末尾那条记录的真实抬起时刻（见 RecognitionStroke::liftQpc），与落地是否因用户的其他操作等待过。
		std::int64_t liftQpc = 0;
		bool waitedForUser = false;
		// 箭头提案：lineStart/lineEnd/lineWidth 是识别时的杆；箭尖在哪一端与头部尺寸（线宽单位）。
		// 杆来自窗口之外的形状直线时 anchorItem 是它的历史项，并排在预期可见末尾的最前面（落地时原地标为条件原稿）。
		bool arrowTipAtEnd = true;
		float arrowHeadLength = 0.0f, arrowHeadWidth = 0.0f;
		std::optional<RenderItemId> anchorItem;
		bool IsLineKind() const noexcept
		{
			return kind == RecognitionProposalKind::Line || kind == RecognitionProposalKind::DashedLine ||
				kind == RecognitionProposalKind::Arrow;
		}
	};

	// 落地成功的提案是否计入“抬笔到纠正完成”的延迟。只计用户抬笔后没有别的操作、由设备决定快慢的那些：
	// 虚线按设计暂扣约 1 秒；抬笔后又落笔、平移或执行命令时，等待时间取决于用户而不是设备。
	bool CountsAsLiftLatency(const RecognitionProposal& proposal, std::uint64_t currentInteraction,
		bool hasFollowers) noexcept;

	// 识别窗口里的一条：不可变的记录，加上会被纠正落地改写的历史元数据。
	struct RecognitionWindowEntry
	{
		RecognitionStrokeRef record;
		RenderItemId item = {};
		std::uint64_t contentStampBefore = 0;
		std::uint64_t contentStampAfter = 0;
		// 0 表示普通笔画；否则是所属“被代表的组”的编号。
		std::uint32_t group = 0;
		std::int64_t enqueueQpc = 0;
	};

	struct RecognitionWindowGroup
	{
		std::uint32_t id = 0;
		RenderItemId representative = {};
		RecognitionGroupKind kind = RecognitionGroupKind::Shape;
		// 直线组与虚线组：落地时的两端与线宽（画布 px，已含相邻拼接）。
		CV::InkPoint lineStart = {}, lineEnd = {};
		float lineWidth = 0.0f;
	};

	// 识别任务：绘制线程发出、识别线程只读。窗口快照按入库顺序，末尾就是要作为“末尾”识别的那一笔。
	// 后台识别优先级（设置“后台识别优先级”，配置 Drawing.RecognitionPriority 的值）。
	// 低：识别线程 BELOW_NORMAL，画布有接触或平移时不发新任务、在途计算在检查点暂停；标准：普通优先级、照常计算。
	enum class RecognitionPriority : std::uint8_t
	{
		Low = 0,
		Standard = 1
	};

	struct RecognitionJob
	{
		std::uint64_t id = 0;
		RecognitionPriority priority = RecognitionPriority::Low;
		std::uint64_t rewriteVersion = 0;
		std::uint64_t switches = 0;
		// 纠正落地后保留原稿并记下代表关系（再识别）；关闭时组不参与后缀。
		bool reRecognition = true;
		std::vector<RecognitionWindowEntry> entries;
		std::vector<RecognitionWindowGroup> groups;
		std::int64_t issueQpc = 0;
		// 停留纠正：窗口只有笔仍按着的这一笔，终点取停留点；形状与直线都按停留模式放宽，不要求真实抬笔。
		bool dwell = false;
		CV::InkPoint holdPoint = {};
	};

	enum class RecognitionJobOutcome : std::uint8_t
	{
		Proposal = 0,
		NoProposal,
		Cancelled,
		Failed
	};

	// 每个任务恰好交回一个终态。
	struct RecognitionJobResult
	{
		std::uint64_t jobId = 0;
		RecognitionJobOutcome outcome = RecognitionJobOutcome::NoProposal;
		std::optional<RecognitionProposal> proposal;
	};

	// 对任务窗口的末尾识别一次：被代表的组整体进出，闭合图形优先。纯函数，可在任意线程调用。
	// 被取消时 cancelled 为真并返回空。
	std::optional<RecognitionProposal> RecognizeJob(const RecognitionJob& job,
		const CV::ShapeRecognitionCancellation* cancellation, bool& cancelled,
		ShapeRecognitionDatasetDiagnostics* diagnostics) noexcept;

	// 相邻拼接后重建线形替换：保留原对象的身份与样式（含线型），换成新的两端，并重算瓦片足迹。
	bool RebuildLineReplacement(ShapeGroupRecognition& result, CV::InkPoint start, CV::InkPoint end) noexcept;
	// 存储笔画是否是一条直线图形（直线预设或旧直线，不含箭头），是则给出两端（画布 px）。
	bool ReadLineShapeEndpoints(const InkStroke& stroke, CV::InkPoint& start, CV::InkPoint& end) noexcept;
	// 箭头替换：以杆的直线图形为底（样式含线型与自定义虚线、变换、身份以外的一切照抄），换成箭头预设，
	// 箭尖在 tipAtEnd 指定的一端，头部取自定义尺寸（线宽单位），并重算瓦片足迹。杆不是直线图形时返回假。
	bool RebuildArrowReplacement(ShapeGroupRecognition& result, const InkStroke& shaft, bool tipAtEnd,
		float headLength, float headWidth) noexcept;

	// 一次纠正落地（含再识别）对窗口的改写：按原稿身份匹配，不要求来源贴着窗口末尾。
	struct RecognitionLanding
	{
		std::uint64_t jobId = 0;
		// 落地前，历史末尾（含后来各笔）的内容戳；与窗口末尾不符时窗口从头开始。
		std::uint64_t baseContentStamp = 0;
		std::uint64_t contentStampAfter = 0;
		// 参与识别的原稿（入库顺序），落地后由代表项代表。
		std::vector<std::uint64_t> origins;
		RenderItemId representative = {};
		// 新组的种类与线形几何（见 RecognitionWindowGroup）。
		RecognitionGroupKind kind = RecognitionGroupKind::Shape;
		CV::InkPoint lineStart = {}, lineEnd = {};
		float lineWidth = 0.0f;
		// 换了历史项的原稿（再识别时重新追加的副本）。
		std::vector<std::pair<std::uint64_t, RenderItemId>> reappended;
		// 原样恢复为普通笔画的后来各笔（延后落地）：新的历史项与前后内容戳。
		struct Restored
		{
			std::uint64_t origin = 0;
			RenderItemId item = {};
			std::uint64_t contentStampBefore = 0;
			std::uint64_t contentStampAfter = 0;
		};
		std::vector<Restored> restored;
	};

	// 延后落地时，提案末尾之后入库的笔画（入库顺序）。
	struct RecognitionFollower
	{
		std::uint64_t origin = 0;
		RenderItemId item = {};
	};

	// 绘制线程独占的识别调度：窗口、组、处理游标与在途任务。不加锁、不读画布与历史。
	// 同一时刻最多一个在途任务；每个任务都要结算（Settle 或 ApplyLanding）之后才发下一个。
	class RecognitionScheduler
	{
	public:
		static constexpr std::size_t kMaximumRecordBytes = 32u * 1024u * 1024u;

		// 清空窗口与在途任务；游标指向之后入库的记录。
		void Reset() noexcept;
		// 追加一条刚入库的记录：追加前内容戳接不上或换了场景时窗口从头开始；分配失败时 Reset。
		void AcceptRecord(RecognitionStrokeRef record, std::int64_t enqueueQpc) noexcept;
		// 没有在途任务、游标处有记录时构造下一个任务并记为在途；构造失败时跳过这一笔。
		std::optional<RecognitionJob> NextJob(std::uint64_t switches, bool reRecognition, std::int64_t nowQpc) noexcept;
		std::uint64_t InFlightJob() const noexcept;
		// 游标处有还没识别的记录（NextJob 会发出任务）。
		bool HasPendingRecord() const noexcept;
		// 没有在途任务时把游标退回到 origin（原稿身份不小于它的普通笔画会再作为末尾识别）。
		// 暂扣的虚线被下一笔放行时用：那一笔的任务已结算，虚线落地会把游标移回它，作废或落地失败时靠这里保证它仍被识别。
		void RewindCursor(std::uint64_t origin) noexcept;
		// 结算在途任务（没有提案、提案作废、取消或失败）：游标移到这次任务末尾之后的那一笔。
		void Settle(std::uint64_t jobId) noexcept;
		// 纠正落地：改写窗口并推进改写版本；同时结算在途任务。游标移到第一笔被恢复的笔，没有则移到任务末尾之后。
		// 落地的任务可以已经结算（暂扣的虚线）：这时只改写窗口，游标同样回到第一笔被恢复的笔。
		void ApplyLanding(const RecognitionLanding& landing) noexcept;
		std::uint64_t RewriteVersion() const noexcept;
		// 延后落地：窗口里提案末尾之后的笔画。要求提案的全部来源仍在窗口里、窗口的内容戳一直接到 currentStamp
		// （其间只有带记录的普通笔画提交），且这些笔画都是普通笔画；否则返回假。
		bool CollectFollowers(std::span<const std::uint64_t> sourceOrigins, std::uint64_t currentStamp,
			std::vector<RecognitionFollower>& followers) const noexcept;

		// 测试观察。
		std::size_t EntryCount() const noexcept;
		std::size_t GroupCount() const noexcept;
		std::uint64_t CursorOrigin() const noexcept;

	private:
		void Restart(const InkGuid& page, std::uint64_t scene) noexcept;
		void Evict() noexcept;
		InkGuid pageGuid_ = {};
		std::uint64_t sceneGeneration_ = 0;
		std::uint64_t lastStamp_ = 0;
		bool valid_ = false;
		std::vector<RecognitionWindowEntry> entries_;
		std::vector<RecognitionWindowGroup> groups_;
		std::uint32_t nextGroup_ = 1;
		std::size_t recordBytes_ = 0;
		// 下一笔要作为末尾识别的记录的原稿身份（原稿身份按入库顺序递增）。
		std::uint64_t cursorOrigin_ = 0;
		std::uint64_t inFlightJob_ = 0;
		std::uint64_t inFlightTailOrigin_ = 0;
		std::uint64_t nextJob_ = 1;
		std::uint64_t rewriteVersion_ = 1;
	};

	// 识别线程：无状态的计算服务。一次只接一个任务，每个任务都交回终态并唤醒绘制线程；
	// 数据集的格式化与写日志也在这个线程上，排在终态交付之后。
	class ShapeRecognitionWorker
	{
	public:
		using WakeCallback = void (*)(void* context) noexcept;
		struct Options
		{
			WakeCallback wake = nullptr;
			void* wakeContext = nullptr;
			std::size_t maximumPendingLogBytes = 16u * 1024u * 1024u;
			// 测试用：不启动线程。
			bool startThread = true;
		};

		explicit ShapeRecognitionWorker(Options options);
		~ShapeRecognitionWorker();
		ShapeRecognitionWorker(const ShapeRecognitionWorker&) = delete;
		ShapeRecognitionWorker& operator=(const ShapeRecognitionWorker&) = delete;

		// 线程已启动且未停用、未故障。
		bool Running() const noexcept;
		// 接收返回真；已有任务未交回、线程已停止或故障、分配失败时拒收（调用方当场结算）。
		bool SubmitJob(RecognitionJob job) noexcept;
		// 取消指定任务：计算在下一次轮询时退出，仍交回 Cancelled 终态（暂停中也会被唤醒）。
		void CancelJob(std::uint64_t jobId) noexcept;
		// 暂停或恢复计算：暂停时在途计算停在下一个取消检查点，恢复、取消或停止时继续；只由绘制线程调用。
		// 计算是对任务快照的纯函数，暂停不改变结果。
		void SetPaused(bool paused) noexcept;
		// 置停止标志、提升线程优先级并唤醒；汇合只在析构时做。与创建、SubmitJob、析构在同一线程调用。
		void RequestStop() noexcept;
#if INKEYS_TESTING
		int ThreadPriorityForTesting() const noexcept;
#endif
		std::optional<RecognitionJobResult> TakeResult() noexcept;

	private:
		struct State;
		std::unique_ptr<State> state_;
	};
}

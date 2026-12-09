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

	// 建模器的一个输出；画布 px，时间为建模时间（秒）。
	struct RecognitionMotionSample
	{
		float x = 0.0f, y = 0.0f;
		float velocityX = 0.0f, velocityY = 0.0f;
		float accelerationX = 0.0f, accelerationY = 0.0f;
		float pressure = -1.0f;
		double time = 0.0;
	};

	// 运动数据块：本任务只负责带过去，不解释、不使用。
	// 提交时能取到的建模结果已经缺段（终点更新、停笔恢复与部分续接走临时区，会被清空），因此标记为“部分、未分段”。
	struct RecognitionMotionBlock
	{
		static constexpr std::uint32_t kFormatVersion = 1;
		std::uint32_t formatVersion = kFormatVersion;
		bool partial = true;
		bool segmented = false;
		std::vector<RecognitionMotionSample> modeled;
		bool hasStartPoint = false;
		float startX = 0.0f, startY = 0.0f, startTime = 0.0f;
		bool hasEndPoint = false;
		float endX = 0.0f, endY = 0.0f;
		std::int64_t endQpc = 0;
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

	// 基于原始笔迹的再识别（阶段 C）：提案里含一个已纠正的组时附带的信息。
	struct RecognitionRepresentedGroupProposal
	{
		// 组的代表项（已落地的纠正图形）与它所代表的原稿（入库顺序）。
		RenderItemId representative = {};
		std::vector<RenderItemId> originals;
		// 代表项之后、参与这次识别的后来各笔（入库顺序）。
		std::vector<RenderItemId> followers;
	};

	// 识别线程交给绘制线程的结果。绘制线程只做比较与布尔检查，全部相符才落地。
	struct RecognitionProposal
	{
		std::uint64_t id = 0;
		// 依据的最后一条记录上的场景键、内容戳、交互代次与开关版本。
		InkGuid pageGuid = {};
		std::uint64_t sceneGeneration = 0;
		std::uint64_t interactionGeneration = 0;
		std::uint64_t contentStamp = 0;
		std::uint64_t correctionVersion = 0;
		// 参与识别的原稿身份，与落地时预期在可见末尾看到的历史项（都按入库顺序）。
		std::vector<std::uint64_t> sourceOrigins;
		std::vector<RenderItemId> expectedVisibleItems;
		std::optional<RecognitionRepresentedGroupProposal> represented;
		std::optional<ShapeGroupRecognition> result;
		std::int64_t enqueueQpc = 0, startQpc = 0, completeQpc = 0;
	};

	// 纠正落地后的回执：线程据此接上内容戳，并记下“这几条原稿由代表项代表”（阶段 C）。
	struct RecognitionAppliedNotice
	{
		std::uint64_t proposalId = 0;
		InkGuid pageGuid = {};
		std::uint64_t sceneGeneration = 0;
		// 提案依据的内容戳（落地前）与落地后的内容戳。
		std::uint64_t baseContentStamp = 0;
		std::uint64_t contentStampAfter = 0;
		RenderItemId representative = {};
		std::vector<std::uint64_t> origins;
		// 再识别落地时重新追加的各笔：原稿身份与新的历史项。
		std::vector<std::pair<std::uint64_t, RenderItemId>> reappended;
	};

	// 专用识别线程：输入队列（互斥量 + 条件变量）、按场景的最近 20 条记录窗口、最新提案信箱。
	// 控制信号（重置代次、任务代次、停止）在队列的同一把互斥量下修改；取消按任务代次轮询。
	class ShapeRecognitionWorker
	{
	public:
		using WakeCallback = void (*)(void* context) noexcept;
		struct Options
		{
			WakeCallback wake = nullptr;
			void* wakeContext = nullptr;
			std::size_t maximumQueuedMessages = 64;
			std::size_t maximumQueuedBytes = 8u * 1024u * 1024u;
			std::size_t maximumPendingLogBytes = 16u * 1024u * 1024u;
			// 基于原始笔迹的再识别：纠正落地后保留原稿并记下代表关系。关闭时落地后窗口从头开始。
			bool reRecognition = true;
			// 测试用：不启动线程，只观察入队与控制信号。
			bool startThread = true;
		};

		explicit ShapeRecognitionWorker(Options options);
		~ShapeRecognitionWorker();
		ShapeRecognitionWorker(const ShapeRecognitionWorker&) = delete;
		ShapeRecognitionWorker& operator=(const ShapeRecognitionWorker&) = delete;

		// 线程已启动且未停用。
		bool Running() const noexcept;
		// 放不下（队列满、超出字节上限、分配失败、已停止）时丢弃并推进重置代次；不影响调用方。
		void Submit(RecognitionStrokeRef record) noexcept;
		void SubmitApplied(RecognitionAppliedNotice notice) noexcept;
		// 清空全部窗口、作废在途任务与信箱里的提案。
		void Reset() noexcept;
		// 置停止标志并唤醒；汇合只在析构时做。
		void RequestStop() noexcept;
		std::optional<RecognitionProposal> TakeProposal() noexcept;

		// 测试观察。
		std::uint64_t ResetGeneration() const noexcept;
		std::size_t QueuedMessageCount() const noexcept;

	private:
		struct State;
		std::unique_ptr<State> state_;
	};
}

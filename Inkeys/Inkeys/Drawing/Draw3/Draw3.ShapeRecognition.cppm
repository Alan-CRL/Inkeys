module;

#include "Draw3.SpeedEraser.h"

#include <array>
#include <span>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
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

	struct ShapeRecognitionIdleState
	{
		bool hasDrawingContact = false;
		bool hasGestureContact = false;
		bool hasReconnectCandidate = false;
		bool navigationActive = false;
		bool inputPending = false;
	};

	bool CanAttemptShapeRecognition(ShapeRecognitionIdleState state) noexcept;

	class ShapeRecognitionTriggerLatch
	{
	public:
		void Arm(InkGuid pageGuid, std::uint64_t historyRevision) noexcept;
		void Invalidate() noexcept;
		bool Pending() const noexcept;
		// 条件满足即消费，保证同一轮全抬起最多尝试一次。
		bool ConsumeIfReady(InkGuid pageGuid, std::uint64_t historyRevision,
			ShapeRecognitionIdleState state) noexcept;

	private:
		InkGuid pageGuid_ = {};
		std::uint64_t historyRevision_ = 0;
		bool pending_ = false;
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
		CV::ShapeType acceptedType = CV::ShapeType::Unknown;
		std::int64_t elapsedMicroseconds = 0;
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

	std::optional<ShapeCorrectionPlan> BuildShapeCorrectionPlan(
		const InkCanvas& canvas, const CanvasRuntimeHistory& history,
		const ShapeRecognitionScaleSnapshot& current,
		std::span<const ShapeStrokeProvenance> provenance,
		ShapeRecognitionDatasetDiagnostics* diagnostics = nullptr) noexcept;

	std::optional<ShapeCorrectionPlan> BuildShapeCorrectionPlan(
		const InkCanvas& canvas, const CanvasRuntimeHistory& history,
		float dpiScale,
		ShapeRecognitionDatasetDiagnostics* diagnostics = nullptr) noexcept;
}

#pragma once

#include "Draw3.SpeedEraser.h"
#include "Draw3.WhiteboardModel.h"
#include "Draw3.ShapeInteraction.h"
#include "../../../../inkStrokeModelerTest/draw3/shape_core.h"
#include "Draw3.CursorSettings.h"
#include "../../Business/PenWidthPolicy.hpp"

#include <array>
#include <compare>
#include <cstdint>
#include <cstddef>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace Inkeys::Drawing::Draw3::Shortcuts { struct Request; }

namespace Inkeys::Drawing::Draw3::Bridge
{
	// 产品 UI 与 Draw3 光标/笔迹共同使用的最终荧光笔透明度。
	inline constexpr float kHighlighterCompositeOpacity = 0.35f;
	inline constexpr std::uint32_t kMaximumPresentationPages = 10000;

	// 产品层固定工具编号；不要把旧 Draw2 的模式值直接暴露给 Draw3。
	enum class Tool : std::uint8_t
	{
		Pen,
		HardPen,
		Highlighter,
		FixedEraser,
		SpeedEraser,
		Laser,
		SolidLine,
		DashedLine,
		OutlineRectangle,
		FilledRectangle,
		ConfiguredEraser, // 普通橡皮按输入入口配置；FixedEraser/SpeedEraser仍是显式工具。
		Shape // 通用参数图形；既有工具编号不变。
	};

	// 鼠标类型只作用于软/硬笔；荧光笔预览独立开启，其余工具保留专用或系统策略。
	constexpr CursorStyle ResolveMouseCursorStyleForTool(
		Tool tool, CursorStyle selected) noexcept
	{
		switch (tool)
		{
		case Tool::Pen:
		case Tool::HardPen: return selected;
		case Tool::Highlighter: return CursorStyle::Pen; // 任一非 Arrow 值：荧光笔预览独立开启，形状仍为矩形。
		default: return CursorStyle::Arrow;
		}
	}

	// 仅生成当前实际工具的有效快照，原始鼠标/笔选择不因临时投影丢失。
	constexpr CursorSettings ResolveCursorSettingsForTool(Tool actualTool, CursorSettings selected) noexcept
	{
		selected.mouse = ResolveMouseCursorStyleForTool(actualTool, selected.mouse);
		return selected;
	}

	// 绘制线程记录最近一次正常结束的实际笔类，供产品 UI 恢复临时切换前的模式。
	enum class CompletedStrokeKind : std::uint8_t
	{
		None,
		Drawing,
		Shape,
		Eraser,
	};

	enum class Workspace : std::uint8_t
	{
		Desktop,
		Whiteboard,
		Presentation,
	};

	struct PresentationKey
	{
		std::array<std::uint8_t, 16> bytes = {};

		[[nodiscard]] constexpr bool IsZero() const noexcept
		{
			for (std::uint8_t value : bytes) if (value != 0) return false;
			return true;
		}
		friend auto operator<=>(const PresentationKey&,
			const PresentationKey&) noexcept = default;
	};

	enum class SlideBindingMode : std::uint8_t
	{
		StableSlideId,
		PageIndexFallback,
	};

	enum class PresentationPageKind : std::uint8_t
	{
		Slide,
		EndScreen,
	};

	// COM 事实在一个锁内发布；页码不能脱离文稿身份单独成为 ready。
	struct PresentationTarget
	{
		PresentationKey key;
		SlideBindingMode bindingMode = SlideBindingMode::PageIndexFallback;
		std::string sourceIdentity;
		std::string presentationName;
		std::string provider;
		std::string bindingToken;
		std::vector<std::int32_t> slideIds;
		std::optional<std::int32_t> slideId;
		PresentationPageKind pageKind = PresentationPageKind::Slide;
		std::uint32_t pageIndex = 0;
		std::uint32_t totalPages = 0;
		std::uint64_t bindingRevision = 0;
		std::uint64_t targetRevision = 0;
		std::uint64_t sessionRevision = 0;
		bool processLocalIdentity = false;

		friend bool operator==(const PresentationTarget&,
			const PresentationTarget&) noexcept = default;
	};

	// 高频 runtime 快照只发布 ready 身份，不复制路径、名称或完整 SlideID 拓扑。
	struct PresentationReadyIdentity
	{
		PresentationKey key;
		SlideBindingMode bindingMode = SlideBindingMode::PageIndexFallback;
		std::optional<std::int32_t> slideId;
		PresentationPageKind pageKind = PresentationPageKind::Slide;
		std::uint32_t pageIndex = 0;
		std::uint64_t bindingRevision = 0;
		std::uint64_t targetRevision = 0;
		std::uint64_t sessionRevision = 0;

		friend bool operator==(const PresentationReadyIdentity&,
			const PresentationReadyIdentity&) noexcept = default;
	};

	constexpr PresentationReadyIdentity ReadyIdentityFor(
		const PresentationTarget& target) noexcept
	{
		return { target.key, target.bindingMode, target.slideId, target.pageKind,
			target.pageIndex,
			target.bindingRevision, target.targetRevision, target.sessionRevision };
	}


	enum class SceneEnvironment : std::uint8_t { Desktop, Whiteboard };

	constexpr SceneEnvironment SceneEnvironmentFor(Workspace workspace) noexcept
	{
		return workspace == Workspace::Whiteboard ? SceneEnvironment::Whiteboard : SceneEnvironment::Desktop;
	}

	struct EnvironmentSceneFacts
	{
		Workspace workspace = Workspace::Desktop;
		std::array<std::uint8_t, 16> pageGuid{};
		std::size_t pageIndex = 0, pageCount = 0;
		std::optional<PresentationReadyIdentity> presentation;
		std::uint64_t pageEpoch = 0, contentRevision = 0;
		bool hasContent = false, laserVisible = false, laserHoldsBar = false;
		bool canUndo = false, canRedo = false;
		std::uint64_t whiteboardGeneration = 0;
		bool whiteboardLoadPending = false, whiteboardUnsaved = false;

		friend bool operator==(const EnvironmentSceneFacts&, const EnvironmentSceneFacts&) noexcept = default;
	};

	struct EnvironmentSceneSnapshot
	{
		EnvironmentSceneFacts facts;
		std::uint64_t revision = 0;
		std::uint64_t activationRevision = 0;
		bool active = false;

		friend bool operator==(const EnvironmentSceneSnapshot&, const EnvironmentSceneSnapshot&) noexcept = default;
	};

	struct SceneControlFacts
	{
		bool hasContent = false, laserHoldsBar = false, canUndo = false, canRedo = false;
		friend bool operator==(const SceneControlFacts&, const SceneControlFacts&) noexcept = default;
	};

	constexpr SceneControlFacts ControlFactsFor(const EnvironmentSceneSnapshot& scene) noexcept
	{
		const auto& facts = scene.facts;
		return {facts.hasContent,
			facts.laserHoldsBar, facts.canUndo, facts.canRedo};
	}

	enum class SceneActionScope { Environment, Page, Revision };

	constexpr bool SceneActionMatches(const EnvironmentSceneSnapshot& expected,
		const EnvironmentSceneSnapshot& actual, SceneActionScope scope) noexcept
	{
		if (!expected.active || !actual.active || expected.facts.workspace != actual.facts.workspace ||
			expected.activationRevision != actual.activationRevision) return false;
		switch (scope)
		{
		case SceneActionScope::Revision: return expected.revision == actual.revision;
		case SceneActionScope::Page:
			return expected.facts.pageEpoch == actual.facts.pageEpoch &&
				expected.facts.pageGuid == actual.facts.pageGuid &&
				expected.facts.pageIndex == actual.facts.pageIndex &&
				expected.facts.presentation == actual.facts.presentation;
		default: return true;
		}
	}

	// 两个槽在同一短锁内交接；读者复制完整值，锁不跨回调或渲染。
	class EnvironmentSceneChannel
	{
	public:
		bool Publish(const EnvironmentSceneFacts& facts) noexcept;
		void Deactivate() noexcept;
		EnvironmentSceneSnapshot Read(SceneEnvironment environment) const noexcept;

	private:
		mutable std::mutex mutex_;
		std::array<EnvironmentSceneSnapshot, 2> scenes_{
			EnvironmentSceneSnapshot{}, EnvironmentSceneSnapshot{EnvironmentSceneFacts{Workspace::Whiteboard}}
		};
	};

	// 已通过实际工具覆写及初始化的起笔；完成/尾迹不会退休该场景身份。
	struct AcceptedStrokeBegin
	{
		CompletedStrokeKind kind = CompletedStrokeKind::None;
		Workspace workspace = Workspace::Desktop;
		std::size_t pageIndex = 0;
		std::optional<PresentationReadyIdentity> presentation;
		std::uint64_t sceneGeneration = 0;
		std::uint64_t hostGeneration = 0;
		bool shapeConstruction = false; // 绘制线程锁存，首笔通知不依赖稍后发布的构造快照。
	};

	// PPT 的总页数只含真实幻灯片；结束页固定占用同文稿的附加内部页槽。
	constexpr std::uint32_t PresentationDocumentPageCount(
		const PresentationTarget& target) noexcept
	{
		return target.totalPages + 1;
	}

	inline bool ValidPresentationPage(const PresentationTarget& target) noexcept
	{
		if (target.totalPages == 0 || target.totalPages > kMaximumPresentationPages)
			return false;
		if (target.pageKind == PresentationPageKind::EndScreen)
		{
			if (target.pageIndex != target.totalPages || target.slideId) return false;
		}
		else if (target.pageIndex >= target.totalPages) return false;
		if (target.bindingMode == SlideBindingMode::StableSlideId)
		{
			if (target.slideIds.size() != target.totalPages) return false;
			return target.pageKind == PresentationPageKind::EndScreen ||
				(target.slideId && target.slideIds[target.pageIndex] == *target.slideId);
		}
		return !target.slideId && target.slideIds.empty();
	}

	// auxiliaryAvailable：主呈现实际为 ULW 时为 false，选择态由 Drawpad 自身切换穿透承担，不用辅助前置窗。
	constexpr bool SelectionUsesAuxiliaryOutput(
		bool selectionMode, Workspace workspace, bool auxiliaryAvailable) noexcept
	{
		return selectionMode && workspace != Workspace::Whiteboard && auxiliaryAvailable;
	}

	// 白板的“移动”（Selection）模式才平移画布；桌面/PPT 的 Selection 仍是穿透的电脑操作。
	constexpr bool MoveModePansCanvas(
		bool selectionMode, Workspace workspace) noexcept
	{
		return selectionMode && workspace == Workspace::Whiteboard;
	}

	constexpr bool PresentationInputSuppressed(
		Workspace workspace, bool loadPending) noexcept
	{
		return workspace == Workspace::Presentation && loadPending;
	}

	constexpr bool PresentationCanvasCommandSuppressed(
		Workspace workspace, bool loadPending, bool finalExitBarrier) noexcept
	{
		return PresentationInputSuppressed(workspace, loadPending) &&
			!finalExitBarrier;
	}

	enum class CommandType : std::uint8_t
	{
		Clear,
		Undo,
		Redo,
		NextPage,
		PreviousPage,
		Save,
		SuperRecovery,
		AutoStraighten,
		InputTest,
		PrepareExitAutoSave,
		SetWhiteboardTheme,
		ShapeInteraction,
		ShortcutFence,
	};

	enum class CommandResult : std::uint8_t
	{
		Accepted,
		Unsupported,
		QueueFull,
		NotRunning
	};

	struct WhiteboardStyleToken
	{
		std::uint64_t hostGeneration = 0;
		std::uint64_t generation = 0;
		std::size_t page = 0;
		std::uint32_t backgroundRgb = 0;
		std::uint64_t serial = 0; // 同页 A→B→A 仍须拒绝第一份 A 的回执。
		bool operator==(const WhiteboardStyleToken&) const = default;
	};

	struct CacheBudget
	{
		std::uint64_t undoBytes = 64ull << 20;
		std::uint32_t undoMaxEntries = 20;
		std::uint64_t compositionBytes = 192ull << 20;
		bool operator==(const CacheBudget&) const = default;
	};
	struct AppliedCacheBudget
	{
		CacheBudget budget;
		std::uint64_t generation = 0;
	};

	// 软笔与硬笔共用主画笔样式；最近笔型不受选择激光笔影响。
	struct PenStyle
	{
		std::uint32_t colorRgba = 0x000000FFu;
		double widthDip = 2.0;
		bool operator==(const PenStyle&) const = default;
	};
	struct TemporaryPenStyles
	{
		Tool recent = Tool::Pen;
		PenStyle brush, highlighter, laser;
		bool operator==(const TemporaryPenStyles&) const = default;
	};

	struct ProductState
	{
		WhiteboardStyleToken whiteboardStyle;
		Tool tool = Tool::Pen;
		TemporaryPenStyles temporaryPens;
		std::uint32_t colorRgba = 0x000000FFu;
		double widthDip = 2.0;
		draw3::shapes::ToolSpec shapeTool;
		draw3::shapes::ShapeStyle shapeStyle; // width 是 DIP，在 Down 时转换一次。
		Inkeys::Business::PenWidth::Context penWidthContext;
		int paintDevice = 1; // 0 大屏，1 笔电；沿用已有绘图设备选项。
		SpeedEraser::InputSettings eraserInputs;
		CursorSettings cursorSettings;
		bool selectionMode = true;
		bool autoSaveEnabled = false;
		// 崩溃重启后自动恢复墨迹（C1.6b）：开启时三场景逐笔追加写入。
		bool crashRecoverInk = false;
		// 形状纠正用户开关：缺省开启，未发布该字段的测试与夹具保持原有识别行为。
		bool shapeCorrection = true;
		// 直线拉直用户开关：缺省开启；与形状纠正互相独立。
		bool lineStraightening = true;
		// 停留纠正用户开关：缺省开启；与形状纠正、直线拉直完全独立。
		bool dwellCorrection = true;
		// 后台识别优先级：0 低（缺省）、1 标准；越界按低处理。
		int recognitionPriority = 0;
		std::uint32_t page = 0;
		bool hasPage = false;
		Workspace workspace = Workspace::Desktop;
		std::shared_ptr<const PresentationTarget> presentationTarget;
		std::uint64_t revision = 0;
		std::uint64_t shortcutIntentEpoch = 1; // 页/工作区意图独立于工具和内容修订。
		std::uint64_t annotationEpoch = 1; // 每次离开批注推进，等待中的撤销和重做据此作废。
		CacheBudget cacheBudget;
	};

	struct Command
	{
		CommandType type = CommandType::Clear;
		std::uint64_t sequence = 0;
		Workspace workspace = Workspace::Desktop;
		std::shared_ptr<const PresentationTarget> presentationTarget;
		WhiteboardTheme whiteboardTheme;
		std::uint64_t whiteboardGeneration = 0;
		std::size_t whiteboardPage = 0;
		std::shared_ptr<const ShapeUiAction> shapeAction;
		std::shared_ptr<const Shortcuts::Request> shortcut;
	};

	constexpr int NormalizeLegacyEraserMode(int value) noexcept
	{
		// 旧配置 0 是压感模式，迁移时归一化为速度橡皮；未知值统一固定橡皮。
		return value == 0 ? 1 : value == 1 ? 1 : 2;
	}

	constexpr int EncodeEraserMode(Tool tool) noexcept
	{
		return tool == Tool::SpeedEraser ? 1 : 2;
	}

	class StateBridge
	{
	public:
		explicit StateBridge(std::size_t capacity = 256) noexcept;
		bool PublishCacheBudget(CacheBudget budget) noexcept;
		void PublishState(ProductState state) noexcept;
		// workspace 使用独立事务发布，使 Desktop/Whiteboard 能明确清除旧 PPT 页状态。
		bool PublishWorkspace(Workspace workspace) noexcept;
		std::optional<std::uint64_t> PublishPresentationTarget(
			const PresentationTarget& target, bool* changed = nullptr) noexcept;
		// 暂停后的同页恢复也必须产生新呈现身份，不能复用一次性的 UI 回执。
		bool RequirePresentationTargetRefresh(const PresentationReadyIdentity& expected) noexcept;
		bool ClearPresentationTarget() noexcept;
		ProductState Snapshot() const noexcept;
		CommandResult Publish(CommandType type) noexcept;
		// PreviewEdit 对同一手势 latest-wins；coalesced=true 表示覆盖了未消费预览，调用方不得再登记新唤醒。
		CommandResult PublishShapeAction(const ShapeUiAction&, bool* coalesced = nullptr) noexcept;
		CommandResult PublishWhiteboardTheme(WhiteboardTheme theme, std::uint64_t generation, std::size_t page) noexcept;
		CommandResult PublishShortcut(CommandType type,
			std::shared_ptr<const Shortcuts::Request> request) noexcept;
		bool TryConsume(Command& command) noexcept;
		// 每次 Host 启动前清空旧命令并重新开放桥接。
		void Reset() noexcept;
		void Stop() noexcept;
		// 正常退出保留已接受命令，并在 FIFO 尾部加入最终自动保存屏障。
		bool StopWithFinalCommand(CommandType finalCommand) noexcept;
		bool Running() const noexcept;

	private:
		mutable std::mutex mutex_;
		ProductState state_{};
		std::deque<Command> commands_;
		std::optional<Command> finalCommand_;
		std::size_t capacity_ = 256;
		std::uint64_t nextSequence_ = 1;
		std::uint64_t nextTargetRevision_ = 1;
		std::optional<PresentationReadyIdentity> targetRefreshRequired_;
		bool running_ = true;
	};
}

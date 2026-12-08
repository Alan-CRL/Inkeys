module;

#include <cstdint>
#include <memory>
#include <optional>
#include "Draw3.Bridge.h"

export module Inkeys.Drawing.Draw3.canvas_command;

import Inkeys.Drawing.Draw3.desktop_ink_snapshots;
import Inkeys.Drawing.Draw3.paged_ink_store;

export namespace Inkeys::Drawing::Draw3
{
	enum class CanvasCommandType : uint8_t
	{
		Clear,
		Undo,
		NextPage,
		PreviousPage,
		Redo = 5, // 场景诊断沿用原编号。
		SetPage,
		SetWorkspace,
		SetPresentationTarget,
		DesktopPersistenceCompleted,
		PresentationPersistenceCompleted,
		PrepareExitAutoSave,
		SetWhiteboardTheme,
		ShapeInteraction = 14, // 保留场景诊断中的命令编号。
		ShortcutFence,
		RePresentWhiteboardPage, // 冷页失败只补原白板页呈现，不执行绝对切页。
		FollowBegin,
		FollowEnd,
	};

	struct PresentationPagedCompletion
	{
		Bridge::PresentationKey key;
		PagedInkCompletion completion;
	};

	struct CanvasCommand
	{
		CanvasCommandType type = CanvasCommandType::Undo;
		std::shared_ptr<const ShapeUiAction> shapeAction;
		std::size_t pageIndex = 0;
		std::uint8_t workspace = 0;
		WhiteboardTheme whiteboardTheme;
		std::uint64_t whiteboardGeneration = 0;
		std::shared_ptr<const Bridge::PresentationTarget> presentationTarget;
		std::shared_ptr<const Shortcuts::Request> shortcut;
		std::uint64_t followSession = 0;
		std::optional<DesktopInkCompletion> desktopPersistenceCompletion;
		std::optional<PresentationPagedCompletion> presentationPersistenceCompletion;
		// 为真时，CPU 已在目标场景也要补发 ready。普通同场景命令保持假，避免每次撤销都补发。
		bool sceneClosedAdmission = false;
		// 普通业务绑定已接受时的场景；前缀准备失败时不得改动其他文稿。
		bool requireSceneMatch = false;
		bool explicitRecoveryRetry = false;
		std::uint64_t recoveryRevision = 0;
	};
}

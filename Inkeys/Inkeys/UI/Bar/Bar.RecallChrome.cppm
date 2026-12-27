module;

export module Inkeys.UI.Bar.RecallChrome;

export namespace Inkeys::UI::Bar
{
	// 点击后 3 秒内保持位置与命令身份；没有点击时，从待调整目标变化开始等待。
	inline constexpr double RecallChromeIdleSeconds = 3.0;

	struct RecallHistoryAvailability
	{
		bool canUndo = false;
		bool canRedo = false;
	};

	enum class RecallChromeHold : unsigned char
	{
		None,
		Undo,
		Redo,
	};

	enum class RecallChromeLayout : unsigned char
	{
		Undo,
		Compact,
		Redo,
	};

	enum class RecallChromeEvent : unsigned char
	{
		UndoClick,
		RedoClick,
		IdleElapsed,
		Availability,
		Dismiss,
		ReturnToDesktop,
		SuppressPopup,
		YieldToPanel,
	};

	struct RecallChromeState
	{
		RecallChromeHold hold = RecallChromeHold::None;
		bool popupSuppressed = false;
		bool drawingStarted = false;
		RecallHistoryAvailability availability{};
		// 几何独立锁存，实时可用性只改变颜色和动作门禁。
		RecallChromeLayout layout = RecallChromeLayout::Undo;
		RecallChromeLayout pendingLayout = RecallChromeLayout::Undo;
		bool settlePending = false;
		unsigned long long idleResetSerial = 0;
		bool yieldPending = false;
	};

	struct RecallChromeView
	{
		bool popupOpen = false;
		bool popupShowsRedo = true;
		bool mainUndoVisible = true;
		bool mainRedoVisible = false;
		bool undoExpanded = true;
		bool redoExpanded = false;
		bool undoEnabled = false;
		bool redoEnabled = false;
	};

	inline RecallChromeLayout RecallChromeRestingLayout(RecallHistoryAvailability availability) noexcept
	{
		if (availability.canUndo && availability.canRedo) return RecallChromeLayout::Compact;
		return availability.canRedo ? RecallChromeLayout::Redo : RecallChromeLayout::Undo;
	}

	inline RecallChromeState ApplyRecallChromeEvent(
		RecallChromeState state, RecallChromeEvent event,
		RecallHistoryAvailability availability = {}) noexcept
	{
		switch (event)
		{
		case RecallChromeEvent::UndoClick:
		case RecallChromeEvent::RedoClick:
			// 事件由已接受的命令产生；弹窗连点不能把主栏与弹窗身份互换。
			if (state.hold == RecallChromeHold::None)
			{
				state.hold = event == RecallChromeEvent::RedoClick
					? RecallChromeHold::Redo : RecallChromeHold::Undo;
				state.layout = event == RecallChromeEvent::RedoClick
					? RecallChromeLayout::Redo : RecallChromeLayout::Undo;
			}
			state.popupSuppressed = false;
			state.drawingStarted = false;
			state.yieldPending = false;
			state.settlePending = true;
			++state.idleResetSerial;
			break;
		case RecallChromeEvent::YieldToPanel:
			// 新面板接替弹窗，立即解除单键保护。普通关闭和落笔仍走各自的保护规则。
			if (state.hold == RecallChromeHold::None || state.popupSuppressed) break;
			state.hold = RecallChromeHold::None;
			state.popupSuppressed = false;
			state.drawingStarted = false;
			state.availability = availability;
			state.layout = RecallChromeLayout::Compact;
			state.pendingLayout = RecallChromeRestingLayout(availability);
			state.settlePending = state.layout != state.pendingLayout;
			state.yieldPending = state.settlePending;
			++state.idleResetSerial;
			break;
		case RecallChromeEvent::IdleElapsed:
			state.layout = RecallChromeRestingLayout(state.availability);
			state.pendingLayout = state.layout;
			state.hold = RecallChromeHold::None;
			state.popupSuppressed = false;
			state.settlePending = false;
			state.yieldPending = false;
			break;
		case RecallChromeEvent::Dismiss:
		case RecallChromeEvent::ReturnToDesktop:
			if (event == RecallChromeEvent::ReturnToDesktop) state.drawingStarted = false;
			state.popupSuppressed = true;
			break;
		case RecallChromeEvent::SuppressPopup:
			// 落笔只关闭浮窗，等新内容真正取代重做历史再解除连点保护。
			if (state.yieldPending) ++state.idleResetSerial;
			state.drawingStarted = true;
			state.popupSuppressed = true;
			break;
		case RecallChromeEvent::Availability:
			// 清空末步后仍可能以 Undo 为静止布局，不能沿用清空前的期限。
			if (state.yieldPending && (state.availability.canUndo != availability.canUndo
				|| state.availability.canRedo != availability.canRedo)) ++state.idleResetSerial;
			state.availability = availability;
			state.pendingLayout = RecallChromeRestingLayout(availability);
			if (state.drawingStarted && availability.canUndo && !availability.canRedo)
			{
				state.drawingStarted = false;
				return ApplyRecallChromeEvent(state, RecallChromeEvent::IdleElapsed);
			}
			state.settlePending = state.hold != RecallChromeHold::None
				|| state.layout != state.pendingLayout;
			if (!state.settlePending) state.yieldPending = false;
			break;
		}
		return state;
	}

	inline bool RecallChromeCommandEnabled(RecallHistoryAvailability availability, bool redo) noexcept
	{
		return redo ? availability.canRedo : availability.canUndo;
	}

	inline RecallChromeState ApplyRecallChromeCommandResult(RecallChromeState state,
		bool redo, RecallHistoryAvailability clickAvailability, bool accepted) noexcept
	{
		// Draw3 可在 Publish 后立即耗尽末步，只用点击前快照认可本次展开。
		if (!accepted || !RecallChromeCommandEnabled(clickAvailability, redo))
		{
			// 末步后仍在原位置连点时，只延长已有保护，不开新面板或发命令。
			if (state.settlePending) ++state.idleResetSerial;
			return state;
		}
		return ApplyRecallChromeEvent(state, redo ? RecallChromeEvent::RedoClick : RecallChromeEvent::UndoClick);
	}

	inline bool RecallChromeNeedsIdleRestart(RecallChromeState before, RecallChromeState after) noexcept
	{
		return after.settlePending && (!before.settlePending
			|| before.idleResetSerial != after.idleResetSerial
			|| (after.hold == RecallChromeHold::None && before.pendingLayout != after.pendingLayout));
	}

	inline RecallChromeView ResolveRecallChrome(RecallChromeState state, bool compactSelection = false,
		bool compactSize = false) noexcept
	{
		RecallChromeView view;
		view.undoEnabled = state.availability.canUndo;
		view.redoEnabled = state.availability.canRedo;
		if (compactSize)
		{
			// 小尺寸没有撤回属性弹窗：撤回与重做同时显示在主栏，不可用时由主栏绘制为灰色；
			// 精简选择态（选择且无墨迹）与大尺寸一致，两者都隐藏。
			view.popupOpen = false;
			view.popupShowsRedo = state.hold != RecallChromeHold::Redo;
			view.mainUndoVisible = view.mainRedoVisible = !compactSelection;
			view.undoExpanded = view.redoExpanded = false;
			return view;
		}
		// 精简选择态只覆盖显隐，不丢弃历史布局和 3 秒保护。
		view.popupOpen = !compactSelection && state.hold != RecallChromeHold::None && !state.popupSuppressed;
		view.popupShowsRedo = state.hold != RecallChromeHold::Redo;
		view.mainUndoVisible = !compactSelection && state.layout != RecallChromeLayout::Redo;
		view.mainRedoVisible = !compactSelection && state.layout != RecallChromeLayout::Undo;
		view.undoExpanded = state.layout == RecallChromeLayout::Undo;
		view.redoExpanded = state.layout == RecallChromeLayout::Redo;
		return view;
	}

	inline bool RecallChromeIdleElapsed(RecallChromeState state, double idleSeconds) noexcept
	{
		return state.settlePending && idleSeconds >= RecallChromeIdleSeconds;
	}
}

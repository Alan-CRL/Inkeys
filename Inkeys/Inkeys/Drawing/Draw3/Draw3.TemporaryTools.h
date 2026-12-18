#pragma once

#include "Draw3.Bridge.h"
#include "../../Input/ShortcutBindings.h"

namespace Inkeys::Drawing::Draw3::TemporaryTools
{
	namespace Keys = Inkeys::Input::Bindings;

	struct Batch
	{
		Bridge::Tool tool = Bridge::Tool::Pen;
		Bridge::PenStyle style;
		bool active = false;

		bool Laser() const noexcept { return active && tool == Bridge::Tool::Laser; }
		bool Eraser() const noexcept { return active && tool == Bridge::Tool::ConfiguredEraser; }
	};

	// 只有首个接触可以选择临时工具。普通书写也占据批次，期间按下的键不补触发。
	inline Batch Resolve(const Batch* previous, Keys::Held held,
		const Bridge::TemporaryPenStyles& pens) noexcept
	{
		if (previous) return *previous;
		if (!held.active) return {};
		if (held.action == Keys::Action::HoldEraser)
			return { Bridge::Tool::ConfiguredEraser, {}, true };
		if (held.action == Keys::Action::HoldLaser)
			return { Bridge::Tool::Laser, pens.laser, true };
		if (held.action != Keys::Action::HoldPen) return {};
		const auto pen = held.pen == Keys::PenKind::Recent ? pens.recent :
			held.pen == Keys::PenKind::Highlighter ? Bridge::Tool::Highlighter :
			held.pen == Keys::PenKind::Hard ? Bridge::Tool::HardPen : Bridge::Tool::Pen;
		return { pen, pen == Bridge::Tool::Highlighter ? pens.highlighter : pens.brush, true };
	}

	// 擦除只覆盖本次接触，松键后其他接触可以用原工具继续书写。
	inline bool EraseContact(const Batch& batch, Keys::Held held) noexcept
	{
		return batch.Eraser() && held.active && held.action == Keys::Action::HoldEraser;
	}
}

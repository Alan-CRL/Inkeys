module;

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "Draw3.SpeedEraser.h"
#include "Draw3.RtsStartup.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>
#include <windows.h>

module Inkeys.Drawing.Draw3.contact_measurement;

import Inkeys.Drawing.Draw3.contact_input;

namespace Inkeys::Drawing::Draw3
{
	namespace
	{
		bool TerminalPhase(ContactPhase phase) noexcept
		{
			return phase == ContactPhase::Up || phase == ContactPhase::Cancelled;
		}

		ContactMeasurementSample MakeSample(std::uint32_t tabletContextId, std::uint32_t contactId,
			std::uint64_t generation, InputDeviceType deviceType, const ContactSnapshot& snapshot)
		{
			ContactMeasurementSample sample;
			sample.tabletContextId = tabletContextId;
			sample.contactId = contactId;
			sample.generation = generation;
			sample.phase = snapshot.phase;
			sample.deviceType = deviceType;
			sample.isInvertedCursor = snapshot.isInvertedCursor;
			sample.sourceKind = snapshot.source.kind;
			sample.position = snapshot.position;
			sample.contactAreaUnits = snapshot.contactAreaUnits;
			sample.contactAreaPath = snapshot.contactAreaPath;
			sample.rawContactSize = snapshot.rawContactSize;
			// 换算失败时生产者可能仍写了中间值；只有可解释为画布像素时才交出尺寸，未知不能当作零。
			if (snapshot.contactAreaUnits == SpeedEraser::ContactAreaUnits::CanvasPixels &&
				std::isfinite(snapshot.contactSize.width) && std::isfinite(snapshot.contactSize.height))
				sample.contactSize = snapshot.contactSize;
			if (std::isfinite(snapshot.pressure) && snapshot.pressure >= 0.0f)
				sample.pressure = snapshot.pressure;
			sample.qpc = snapshot.qpc;
			sample.sequence = snapshot.sequence;
			return sample;
		}

		bool InsideRegion(const std::optional<RECT>& region, PointF position) noexcept
		{
			if (!region) return true;
			if (!std::isfinite(position.x) || !std::isfinite(position.y)) return false;
			return position.x >= static_cast<float>(region->left) && position.x < static_cast<float>(region->right) &&
				position.y >= static_cast<float>(region->top) && position.y < static_cast<float>(region->bottom);
		}
	}

	ContactMeasurementReader::ContactMeasurementReader(ContactInputCoordinator& input) noexcept : input_(input) {}

	void ContactMeasurementReader::SetRegion(std::optional<RECT> region) noexcept
	{
		region_ = region;
	}

	std::size_t ContactMeasurementReader::Drain(std::vector<ContactMeasurementSample>& out)
	{
		const std::size_t before = out.size();
		ContactRecord* record = nullptr;
		while (input_.TryDequeue(record))
		{
			// 空记录是合并的控制唤醒；测量没有命令队列，确认后继续。
			if (!record)
			{
				input_.AcknowledgeControlWake();
				continue;
			}
			const ContactHandle handle{ record, record->Generation() };
			// 停止过程中关闭准入后到达的 Down 不再测量，交给协调器丢弃到终态。
			if (!input_.ContactAdmitted(handle))
			{
				++rejectedByAdmission_;
				input_.DiscardUntilTerminal(handle);
				continue;
			}
			const ContactSnapshot& down = record->DownSnapshot();
			const InputDeviceType type = record->DeviceType();
			const bool mouse = type == InputDeviceType::MouseLeft || type == InputDeviceType::MouseRight;
			const bool inside = InsideRegion(region_, down.position);
			if (!inside || (mouse && !includeMouse_))
			{
				if (!inside) ++rejectedOutsideRegion_;
				input_.DiscardUntilTerminal(handle);
				continue;
			}
			// 先登记为活动接触：登记失败时交回协调器，句柄不会丢；样本追加失败时仍会在之后给出终态。
			try { active_.push_back({ handle, record->TabletContextId(), record->ContactId(), type, down.sequence }); }
			catch (...)
			{
				input_.DiscardUntilTerminal(handle);
				throw;
			}
			// 样本追加失败时撤回登记，保证每个接触都先给出 Down 再给出后续阶段。
			try { out.push_back(MakeSample(record->TabletContextId(), record->ContactId(), handle.generation, type, down)); }
			catch (...)
			{
				active_.pop_back();
				input_.DiscardUntilTerminal(handle);
				throw;
			}
		}
		for (auto it = active_.begin(); it != active_.end();)
		{
			ContactSnapshot snapshot;
			// 读失败表示生产者正在写；下一次 Drain 再读，不丢终态。
			if (!input_.TryReadSnapshot(it->handle, snapshot))
			{
				++it;
				continue;
			}
			if (snapshot.sequence != it->lastSequence && snapshot.phase != ContactPhase::Down)
			{
				out.push_back(MakeSample(it->tabletContextId, it->contactId, it->handle.generation, it->deviceType, snapshot));
				it->lastSequence = snapshot.sequence;
			}
			if (TerminalPhase(snapshot.phase))
			{
				input_.Recycle(it->handle);
				it = active_.erase(it);
			}
			else ++it;
		}
		return out.size() - before;
	}

	std::size_t ContactMeasurementReader::DiscardAll() noexcept
	{
		std::size_t count = 0;
		ContactRecord* record = nullptr;
		while (input_.TryDequeue(record))
		{
			if (!record)
			{
				input_.AcknowledgeControlWake();
				continue;
			}
			input_.DiscardUntilTerminal({ record, record->Generation() });
			++count;
		}
		return count + DiscardActive();
	}

	std::size_t ContactMeasurementReader::DiscardActive() noexcept
	{
		const std::size_t count = active_.size();
		for (const Active& active : active_) input_.DiscardUntilTerminal(active.handle);
		active_.clear();
		return count;
	}
}

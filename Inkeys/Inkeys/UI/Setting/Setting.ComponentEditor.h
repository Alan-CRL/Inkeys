#pragma once

#include "Setting.Motion.h"
#include "imgui/imgui_impl_dx11.h"
// 全局模块片段已引入 SDK 类型时，避免在命名模块内重复包含。
#ifndef _D2DBASETYPES_INCLUDED
#include <d2dbasetypes.h>
#endif
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

import Inkeys.Other.Config;
import Inkeys.UI.Bar.LayoutModel;
import Inkeys.UI.Bar.PanelLayoutModel;
import Inkeys.UI.UI3.DragSession;

extern "C++" {
struct ImVec2;
struct ImGuiWindow;

namespace Inkeys::UI::Setting::ComponentEditor
{
	// 预览块固定在页面底部：bottom 为块底的屏幕坐标；须在组件列表之后调用，预览与越界面板绘制在列表之上。
	void Draw(ImGuiWindow* scrollWindow, void (*queueWrite)(), float pageOpacity, bool inputBlocked, float bottom);
	// 组件列表提交前、在列表与预览共同的页面窗口内调用：指针落在浮于列表之上的主栏本体、帮助、面板或 More 上时，
	// 本帧悬停归该页面窗口（预览按它判定悬停），列表控件不悬停也不受理按下。
	void ClaimOverlayHover();
	// 设置帧首、拖动滚动（含惯性接住）之前调用：上一帧画过组件页时，按同一规则提前认领，
	// 列表惯性滚动中触按主栏不会被惯性接住，按下仍交给预览。
	void ClaimOverlayHoverBeforeScrolling();
	// 上一帧已确认的预览主栏本体顶到预览块底的高度（无帧时为 0）；组件列表据此留出底部留白。
	float ReservedHeight();
	// 预览块底的屏幕坐标：使垃圾桶胶囊下沿到 edge（正文底边）留一个行距，与列表到主栏的间隙一致。
	float BlockBottom(float edge);
	void BeginLibraryDrag(const char* componentId, ImVec2 screenPoint, bool touch);
	// 组件卡片“+”把组件加入 More 后调用：本帧预览同步布局后展开 More（已展开或没有可见 More 项时不变）。
	void RevealMore();
	bool DragActive();
	// 预览与拖放浮层纹理像素的修订号：每次实际光栅前递增。纹理内容可在绘制数据不变时改变，
	// 设置帧把它写进提交缓存的比较键，静止时可跳过重复提交，纹理一变就照常提交。
	std::uint64_t Revision();
	bool TestPanelLayoutWatcher(const Bar::BarLayoutModel& fixture, bool geometry = false, bool changeSize = false);

	using PreviewPressIdentity = std::variant<Bar::Position, Bar::PanelItemRef>;

	// 裁剪区和已呈现预览均换算到纹理坐标，与命中测试共用同一个指针位置。
	struct PreviewPointerLocation
	{
		D2D1_POINT_2F point;
		D2D1_RECT_F preview, clip;

		bool Inside(D2D1_RECT_F rect) const
		{
			return point.x >= rect.left && point.x < rect.right && point.y >= rect.top && point.y < rect.bottom;
		}
		bool ClippedIn() const { return Inside(clip); }
		bool InsidePreview() const { return Inside(preview); }
	};

	// 设置宿主的预览按压与拖动交接，使用同一个 DragSession 持有指针。
	template<class Instance, class Hit>
	struct PreviewPressInput
	{
		UI3::DragSession drag;
		Hit pressed;
		std::optional<PreviewPressIdentity> pressedIdentity;
		double moreSince = -1;
		bool moreHoverConsumed = false;

		static std::optional<PreviewPressIdentity> Identity(const Hit& hit)
		{
			if (hit.panelItem) return PreviewPressIdentity{*hit.panelItem};
			if (hit.position) return PreviewPressIdentity{*hit.position};
			return std::nullopt;
		}

		bool SameIdentity(const Hit& hit) const
		{
			const auto identity = Identity(hit);
			if (!identity || !pressedIdentity)
				return !identity && !pressedIdentity && hit.panelControl == pressed.panelControl;
			if (const auto* pos = std::get_if<Bar::Position>(&*identity))
			{
				const auto* prior = std::get_if<Bar::Position>(&*pressedIdentity);
				return prior && pos->segment == prior->segment && pos->index == prior->index;
			}
			const auto* prior = std::get_if<Bar::PanelItemRef>(&*pressedIdentity);
			return prior && std::get<Bar::PanelItemRef>(*identity) == *prior;
		}

		bool CloseHeld() const
		{
			return drag.Phase() == UI3::DragPhase::Pressed && pressed.kind == decltype(pressed.kind)::Close;
		}

		bool Begin(Instance& instance, const Hit& hit, std::uint32_t pointer, UI3::DragPointerKind kind,
			D2D1_POINT_2F point, std::uint64_t revision, float pixelsPerDip)
		{
			pressed = hit;
			pressedIdentity = Identity(hit);
			drag.Press(pointer, kind, point, {revision}, pixelsPerDip);
			return instance.Press(hit);
		}

		bool Update(Instance& instance, std::uint32_t pointer, D2D1_POINT_2F point, const Hit& hit,
			bool over, bool down, bool& dirty)
		{
			// X 移出只松开视觉，保留捕获供移回恢复；其他按钮越过阈值才尝试抓起。
			if (CloseHeld())
			{
				dirty |= instance.SetClosePressed(over && hit.kind == decltype(hit.kind)::Close && down);
				return true;
			}
			if (!drag.Move(pointer, point)) return true;
			if (!pressedIdentity) return false;
			if (const auto* pos = std::get_if<Bar::Position>(&*pressedIdentity))
				return instance.Lift(*pos, drag.Payload().token);
			return instance.LiftPanelItem(std::get<Bar::PanelItemRef>(*pressedIdentity), drag.Payload().token);
		}

		bool Release(Instance& instance, std::uint32_t pointer, D2D1_POINT_2F point, const Hit& hit,
			const Hit& presentedHit, bool over, std::uint64_t revision, bool& dirty)
		{
			if (drag.Phase() != UI3::DragPhase::Pressed || pointer != drag.PointerId()) return false;
			const auto pressRevision = drag.Payload().token;
			if (CloseHeld())
			{
				// X 的抬起使用接收输入时的已呈现命中，避免本轮绘制推进改变判定。
				if (over && presentedHit.kind == decltype(presentedHit.kind)::Close && pressRevision == revision)
					dirty |= instance.Activate(pressed);
			}
			else
			{
				if (drag.Release(pointer, point) != UI3::DragSession::ReleaseResult::Click) return false;
				// 普通点击只激活按下时同版本的同一项，拖放由宿主单独提交。
				if (over && hit.kind == pressed.kind && SameIdentity(hit) && pressRevision == revision)
					dirty |= instance.Activate(hit);
			}
			Cancel(instance);
			// 清空等沙盒空操作也要重画松手后的视觉。
			dirty = true;
			return true;
		}

		// 自动展开只看已呈现的 More 命中，分割线和固定项也能触发。
		bool UpdateMoreHover(Instance& instance, const Hit& hit, bool clipped, double now)
		{
			if (!clipped || hit.kind != decltype(hit.kind)::More)
			{
				moreSince = -1;
				moreHoverConsumed = false;
			}
			else if (moreSince < 0)
				moreSince = now;
			else if (!moreHoverConsumed && now - moreSince >= 0.5)
			{
				// 即使 More 没有可见项，本次停留也已消费，只有实际展开才需要重绘。
				moreHoverConsumed = true;
				if (instance.MoreExpanded()) return false;
				instance.SetMoreExpanded(true);
				return instance.MoreExpanded();
			}
			return false;
		}

		bool DismissPanelOnPress(Instance& instance, bool inputBlocked, bool leftPressed, bool rightPressed,
			bool windowHovered, const PreviewPointerLocation& pointer, bool pressInsideHost = false)
		{
			if (inputBlocked || (!leftPressed && !rightPressed)) return false;
			const bool overPreview = windowHovered && pointer.ClippedIn() && pointer.InsidePreview();
			// 预览内按下按命中判定（面板与锚点工具不收起）；宿主内预览以外的按下（组件列表、空白、标题等）一律收起。
			if (overPreview ? !instance.ShouldDismissPanelOnPress(true, pointer.point)
				: !pressInsideHost || instance.OpenPanel() == decltype(instance.OpenPanel()){}) return false;
			instance.ClosePanel();
			if (drag.Phase() != UI3::DragPhase::Idle
				&& (pressed.kind == decltype(pressed.kind)::PanelItem || pressed.kind == decltype(pressed.kind)::PanelControl))
				Cancel(instance);
			return true;
		}

		const Bar::PanelItemRef* PanelSource() const
		{
			return pressedIdentity ? std::get_if<Bar::PanelItemRef>(&*pressedIdentity) : nullptr;
		}
		bool PanelDragging() const { return drag.Phase() == UI3::DragPhase::Dragging && PanelSource(); }
		bool HitsTrash(const PreviewPointerLocation& pointer, D2D1_RECT_F capsule) const
		{
			return drag.Phase() == UI3::DragPhase::Dragging && !PanelDragging()
				&& pointer.ClippedIn() && pointer.Inside(capsule);
		}

		void Cancel(Instance& instance)
		{
			drag.Cancel();
			pressedIdentity.reset();
			moreSince = -1;
			moreHoverConsumed = false;
			instance.ReleasePress();
			instance.CancelLift();
		}
	};

	enum class DropAction { Invalid, Insert, Store, Delete, CancelAdd, NotAllowed, Swap };
	// Swap 时 gap 为交换对象的位置。
	struct DropTarget { DropAction action = DropAction::Invalid; std::optional<Bar::Position> gap; };
	// over：指针下的预览条目（已呈现命中）；nearGaps：该条目所在段、按距离排序的全部插入缝。
	inline DropTarget ResolveDrop(const Bar::BarLayoutModel& model, const Bar::ItemSource& source,
		const Bar::BarLayoutCatalog& catalog, bool trash, bool outsidePreview, bool more,
		const std::vector<Bar::Position>& gaps, std::optional<Bar::Position> over = std::nullopt,
		const std::vector<Bar::Position>& nearGaps = {})
	{
		const auto* from = std::get_if<Bar::Position>(&source);
		if (!trash && !outsidePreview)
		{
			bool divider = false;
			if (more)
			{
				const Bar::Position end{Bar::Segment::More, model[Bar::Segment::More].size()};
				if (Bar::CanPlace(model, source, end, catalog) == Bar::PlaceDecision::Allowed)
					return {DropAction::Store, end};
				// 空 B1 的插入缝锚在 More 边缘，只有用户分割线可在该重叠处插入 B1。
				divider = from
					? static_cast<std::size_t>(from->segment) < model.segments.size()
						&& from->index < model[from->segment].size()
						&& model[from->segment][from->index].Id == BarButtonId::UserDivider
					: std::get<std::string_view>(source) == BarButtonId::UserDivider;
			}
			for (auto gap : gaps)
				if ((!more || (divider && gap.segment == Bar::Segment::B1))
					&& Bar::CanPlace(model, source, gap, catalog) == Bar::PlaceDecision::Allowed)
					return {DropAction::Insert, gap};
			// 指针压在条目上（不在插入缝内）：预览项与库项都按偏向就近插入到该条目所在段的合法缝，不再互换。
			if (!more && over)
				for (auto gap : nearGaps)
					if (Bar::CanPlace(model, source, gap, catalog) == Bar::PlaceDecision::Allowed)
						return {DropAction::Insert, gap};
		}

		if (!from) return {DropAction::CancelAdd, {}};
		if (!Bar::Remove(model, *from, catalog)) return {DropAction::NotAllowed, {}};
		return {trash || outsidePreview ? DropAction::Delete : DropAction::Invalid, {}};
	}

	struct PanelDropTarget
	{
		DropAction action = DropAction::NotAllowed;
		std::optional<Bar::PanelItemRef> gap;
	};

	// gaps 已按指针到插入线的距离排序；面板内只有插入，没有互换。
	inline PanelDropTarget ResolvePanelDrop(const Bar::PanelLayoutValues& values, Bar::PanelItemRef source,
		bool trash, bool outsidePreview, const std::vector<Bar::PanelItemRef>& gaps)
	{
		if (trash || outsidePreview || static_cast<std::size_t>(source.list) >= values.lists.size()) return {};
		const auto size = values[source.list].size();
		if (source.index >= size) return {};
		// 缝隙使用移除前的模型下标，取同列表中最近的一条。
		for (auto gap : gaps)
			if (gap.list == source.list && gap.index <= size) return {DropAction::Insert, gap};
		return {};
	}

	// 面板拖动的几何门禁和插入线都由设置宿主统一解析。
	template<class Instance, class Hit>
	PanelDropTarget ResolvePanelFrameDrop(const Instance& instance, const Bar::PanelLayoutValues& values,
		Bar::PanelItemRef source, const PreviewPointerLocation& pointer, const Hit& hit,
		std::optional<std::pair<D2D1_POINT_2F, D2D1_POINT_2F>>& insertLine)
	{
		// 面板控件（如橡皮自动档的展开箭头）也在列表候选带内，是否可放由插入线决定。
		if (!pointer.ClippedIn() || !pointer.InsidePreview() || hit.panelOverlay
			|| (hit.kind != decltype(hit.kind)::PanelItem && hit.kind != decltype(hit.kind)::PanelSurface
				&& hit.kind != decltype(hit.kind)::PanelControl)) return {};
		const auto gaps = instance.PanelGaps(pointer.point);
		std::vector<Bar::PanelItemRef> positions;
		for (const auto& gap : gaps) positions.push_back(gap.position);
		const auto drop = ResolvePanelDrop(values, source, false, false, positions);
		if (drop.action == DropAction::Insert)
			for (const auto& gap : gaps)
				if (drop.gap == gap.position)
				{
					insertLine.emplace(gap.start, gap.end);
					break;
				}
		return drop;
	}

	inline bool ApplyPanelDropOrder(Bar::PanelList& items, Bar::PanelItemRef source, Bar::PanelItemRef target,
		DropAction action, bool compact)
	{
		if (source.list != target.list) return false;
		if (action == DropAction::Swap) return Bar::Swap(items, source.index, target.index);
		if (action != DropAction::Insert) return false;
		const auto to = target.index > source.index ? target.index - 1 : target.index;
		if (!compact || source.list != Bar::PanelListId::EraserActions) return Bar::Move(items, source.index, to);
		if (source.index >= items.size() || target.index > items.size()) return false;

		// 小尺寸隐藏的清空保留原下标，只排列可见动作。
		const auto visible = [&](std::size_t index) { return items[index] != "Clear"; };
		if (!visible(source.index)) return false;

		Bar::PanelList ordered;
		std::vector<std::size_t> slots;
		std::size_t fromVisible = 0, toVisible = 0;
		for (std::size_t i = 0; i < items.size(); ++i)
		{
			if (!visible(i)) continue;
			if (i < source.index) ++fromVisible;
			if (i < target.index && i != source.index) ++toVisible;
			ordered.push_back(items[i]);
			slots.push_back(i);
		}
		if (!Bar::Move(ordered, fromVisible, toVisible)) return false;
		for (std::size_t i = 0; i < slots.size(); ++i) items[slots[i]] = ordered[i];
		return true;
	}

	// 按下时的快照仍生效才提交；过期、原位或非法放下都回位。
	template<class Instance, class Hit, class Buttons, class QueueWrite>
	bool CommitPanelDrop(PreviewPressInput<Instance, Hit>& input, Instance& instance, Buttons& buttons,
		const std::optional<Bar::PanelLayoutValues>& expected, Bar::PanelItemRef source,
		const PanelDropTarget& drop, bool compact, std::uint32_t pointer, D2D1_POINT_2F point, QueueWrite queueWrite)
	{
		const auto revision = input.drag.Payload().token;
		if (input.drag.Release(pointer, point) != UI3::DragSession::ReleaseResult::Drop) return false;
		bool applied = false;
		if (expected && drop.gap && static_cast<std::size_t>(source.list) < expected->lists.size())
		{
			auto next = *expected;
			if (ApplyPanelDropOrder(next[source.list], source, *drop.gap, drop.action, compact))
			{
				const auto result = buttons.ApplyPanelLayout(*expected, next);
				if (result == decltype(result)::Applied)
				{
					queueWrite();
					instance.PlacePanelItem(next, *drop.gap, drop.action == DropAction::Swap, revision);
					applied = true;
				}
			}
		}
		input.Cancel(instance);
		return applied;
	}

	// 设置宿主在拖动帧中用同一个已呈现命中决定落点和 More 停留。
	template<class Instance, class Hit>
	DropTarget ResolveDragFrameDrop(PreviewPressInput<Instance, Hit>& input, Instance& instance,
		const Hit& hit, bool clipped, double now, bool& dirty, const Bar::BarLayoutModel& model,
		const Bar::ItemSource& source, const Bar::BarLayoutCatalog& catalog, bool trash, bool outsidePreview,
		const std::vector<Bar::Position>& gaps, std::optional<Bar::Position> over = std::nullopt,
		const std::vector<Bar::Position>& nearGaps = {})
	{
		const bool more = clipped && hit.kind == decltype(hit.kind)::More;
		const auto drop = ResolveDrop(model, source, catalog, trash, outsidePreview, more, gaps, over, nearGaps);
		dirty |= input.UpdateMoreHover(instance, hit, clipped, now);
		return drop;
	}

	inline void FinishPreviewBlock(Design::PageBlockScope& block, ImDrawList& list, int first, int end, float pageOpacity)
	{
		block.Finish();
		// DX11 通常用离屏组统一乘 RGBA；逐顶点退路只改 alpha，需要补齐图片的 RGB。
		// 旧页退路会在正文末尾乘 alpha，这里先为那一步补齐 RGB，避免重复乘 alpha。
		const bool pageVertexFade = pageOpacity <= 0 || list._Splitter._Count > 1
			|| !ImGui_ImplDX11_SupportsOpacityGroups() || !(ImGui::GetIO().BackendFlags & ImGuiBackendFlags_RendererHasVtxOffset);
		for (int i = first; i < end; ++i)
		{
			auto& color = list.VtxBuffer[i].col;
			const auto alpha = color >> IM_COL32_A_SHIFT;
			const auto rgb = pageVertexFade ? ImU32(std::round(alpha * pageOpacity)) : alpha;
			color = IM_COL32(rgb, rgb, rgb, alpha);
		}
	}

	// 触摸抬起后指针会移出窗口，只有点击固定的说明可以跨越这次移出。
	struct EditHelpState
	{
		enum class Mode { Closed, Hover, Pinned, WaitForLeave };
		Mode mode = Mode::Closed;

		bool Open() const { return mode == Mode::Hover || mode == Mode::Pinned; }
		bool Pinned() const { return mode == Mode::Pinned; }
		void Dismiss(bool anchor) { mode = anchor ? Mode::WaitForLeave : Mode::Closed; }
		void Update(bool anchor, bool activate, bool dismiss)
		{
			if (dismiss) Dismiss(anchor);
			else if (activate) mode = Mode::Pinned;
			else if (mode == Mode::WaitForLeave && !anchor) mode = Mode::Closed;
			else if (mode == Mode::Closed && anchor) mode = Mode::Hover;
			// 与主栏“?”提示一致：悬停预览只跟随胶囊，移出胶囊即退场；点击固定后才显示关闭按钮。
			else if (mode == Mode::Hover && !anchor) mode = Mode::Closed;
		}
	};

	inline D2D1_RECT_F TrashBounds(D2D1_RECT_F preview, float bodyBottom, float width, float height)
	{
		// 窄窗口缩小预览时，下方预留可能不足 36 DIP，胶囊仍应留在块内。
		bodyBottom = (std::min)((std::max)(bodyBottom, preview.top), preview.bottom);
		width = (std::min)(width, preview.right - preview.left);
		height = (std::min)(height, preview.bottom - bodyBottom);
		const float left = (preview.left + preview.right - width) / 2;
		const float top = (bodyBottom + preview.bottom - height) / 2;
		return {left, top, left + width, top + height};
	}
}
}

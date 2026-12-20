#pragma once

#include "Setting.Layout.h"
#include "Setting.Navigation.h"
#include <array>
#include <vector>
#include <utility>

namespace Inkeys::UI::Setting::Design
{
	inline constexpr float OpenPaneWidth = 248.0F;
	// 长标签语言按实测文字加宽展开侧栏与折叠浮层，上限与 ImFluent 默认展开宽度一致。
	inline constexpr float MaximumOpenPaneWidth = 320.0F;
	inline constexpr float CompactPaneWidth = 48.0F;
	inline constexpr float NavigationBreakpoint = 900.0F;
	inline constexpr float PageMaximumWidth = 1040.0F;
	inline constexpr float RowGap = 4.0F;
	inline constexpr float SectionGap = 28.0F;
	inline constexpr float NavigationGlyphSize = 16.0F;
	inline constexpr float RowGlyphSize = 20.0F;
	inline constexpr float ControlHeight = 32.0F;
	inline constexpr float ControlSpacing = 8.0F;
	inline constexpr float ButtonGroupMaximumWidth = 320.0F;
	inline constexpr float ScrollbarTrackSize = 8.0F;
	inline constexpr float ScrollbarPadding = 2.0F;

	struct ButtonGroupGeometry
	{
		float width = 0.0F;
		float height = 0.0F;
		std::vector<LayoutRect> items;
	};

	// 先按自然宽度换行，再把每行尾部对齐；测量不提交 ImGui item。
	[[nodiscard]] inline ButtonGroupGeometry ResolveButtonGroup(
		const std::vector<float>& widths, float maximumWidth)
	{
		ButtonGroupGeometry result;
		maximumWidth = std::isfinite(maximumWidth) ? (std::max)(1.0F, maximumWidth) : 1.0F;
		std::vector<std::pair<size_t, float>> lines;
		size_t first = 0;
		float x = 0.0F;
		float y = 0.0F;
		for (const float requestedWidth : widths)
		{
			const float width = std::isfinite(requestedWidth)
				? std::clamp(requestedWidth, 1.0F, maximumWidth) : 1.0F;
			if (x > 0.0F && x + ControlSpacing + width > maximumWidth)
			{
				lines.emplace_back(first, x);
				result.width = (std::max)(result.width, x);
				first = result.items.size();
				x = 0.0F;
				y += ControlHeight + ControlSpacing;
			}
			if (x > 0.0F) x += ControlSpacing;
			result.items.push_back({ x, y, x + width, y + ControlHeight });
			x += width;
		}
		if (result.items.empty()) return result;
		lines.emplace_back(first, x);
		result.width = (std::max)(result.width, x);
		result.height = y + ControlHeight;
		for (size_t line = 0; line < lines.size(); ++line)
		{
			const size_t end = line + 1 < lines.size() ? lines[line + 1].first : result.items.size();
			const float offset = result.width - lines[line].second;
			for (size_t index = lines[line].first; index < end; ++index)
			{
				result.items[index].left += offset;
				result.items[index].right += offset;
			}
		}
		return result;
	}

	struct NavigationTween
	{
		float value = 0.0F;
		float target = 0.0F;
		float start = 0.0F;
		float elapsed = 0.0F;
		float progress = 0.0F;

		NavigationTween() noexcept = default; // 非 explicit，允许聚合成员和 `= {}` 重置。
		explicit NavigationTween(float initial) noexcept
			: value(initial), target(initial), start(initial) {}
		void Reset(float next) noexcept { value = target = start = next; elapsed = progress = 0.0F; }
		void Target(float next) noexcept
		{
			if (target == next) return;
			// 快速反向从当前可见值起步，不重播已经走过的区间。
			start = value; target = next; elapsed = progress = 0.0F;
		}
		void Advance(float delta, float duration, bool enabled) noexcept
		{
			if (!enabled || duration <= 0.0F) { Reset(target); return; }
			// 使用归一化进度，中途调整速率只改变后续速度，不会倒退已显示的画面。
			progress = (std::min)(1.0F, progress + delta / duration);
			elapsed = progress * duration;
			const float remaining = 1.0F - progress;
			value = start + (target - start) * (1.0F - remaining * remaining * remaining);
		}
		[[nodiscard]] bool Active() const noexcept { return std::abs(value - target) > 0.0001F; }
	};

	// 带子页的页面（通用、绘制、窗口与显示器、日志与配置）各自一份展开状态与命中框。
	struct NavigationGroupState
	{
		bool expanded = false;
		Section lastSection = Section::None; // None 表示尚未选过，回落到首个子页
		NavigationTween reveal;
		// 真实控件提交后的屏幕像素框，同时供连续帧测试观测，不另写一套命中公式。
		LayoutRect parentBounds, chevronBounds;
		std::array<LayoutRect, NavigationMaxChildren> childBounds{}, flyoutChildBounds{};
		std::uint32_t parentItemId = 0;
	};

	struct NavigationState
	{
		bool desktopCompact = false;
		bool narrow = false;
		bool overlayOpen = false;
		std::array<NavigationGroupState, NavigationGroupCount> groups{};
		// 当前持有焦点/浮层的分组下标；浮层、子项焦点和父项回焦都围绕它。
		int activeGroup = 0;
		bool flyoutOpen = false;
		bool restoreParentFocus = false;
		bool mouseReleaseBarrier = false;
		bool scrollSelectedGroup = false;
		bool animationsInitialized = false;
		bool animationsEnabled = true;
		float animationRate = 1.0F;
		// 当前语言所需的展开宽度（DIP），由 UpdateNavigationOpenWidth 每帧按实际标签测量。
		float openPaneWidth = OpenPaneWidth;
		NavigationTween paneWidth{ OpenPaneWidth };
		NavigationTween flyoutReveal;
		NavigationTween contentReveal{ 1.0F };
		NavigationTween indicatorX;
		NavigationTween indicatorY;
		bool indicatorInitialized = false;
		std::uint32_t indicatorItemId = 0, indicatorWindowId = 0;
		float indicatorAnchorX = 0.0F, indicatorAnchorY = 0.0F;
		float indicatorWindowX = 0.0F, indicatorWindowY = 0.0F;
		int contentPage = 0;
		Section contentSection = Section::None;
		LayoutRect flyoutBounds;
		std::array<LayoutRect, 4> footerBounds{};
		std::array<LayoutRect, NavigationMiddleItemCount> middleBounds{};
		std::uint32_t childFocusId = 0;
		std::uint32_t childWindowItemId = 0;
		bool inlineChildFocused = false;
		// 本帧滚动/浮层宿主身份供旧拖动调用仲裁，不跨 ImGui session 保存指针。
		std::uint32_t navigationScrollWindowId = 0, flyoutWindowId = 0;

		// 页面无子页时返回 nullptr；调用方据此跳过分组逻辑。
		[[nodiscard]] NavigationGroupState* TryGroup(PageId page) noexcept
		{
			const int index = NavigationGroupIndex(page);
			return index < 0 ? nullptr : &groups[static_cast<size_t>(index)];
		}
		[[nodiscard]] const NavigationGroupState* TryGroup(PageId page) const noexcept
		{
			const int index = NavigationGroupIndex(page);
			return index < 0 ? nullptr : &groups[static_cast<size_t>(index)];
		}
		// 仅用于确定拥有子页的页面（通用、绘制等）；传入无子页页面属于调用错误。
		[[nodiscard]] NavigationGroupState& Group(PageId page) noexcept { return *TryGroup(page); }
		[[nodiscard]] const NavigationGroupState& Group(PageId page) const noexcept { return *TryGroup(page); }
		[[nodiscard]] Section LastSection(PageId page) const noexcept
		{
			const auto* group = TryGroup(page);
			return group && NavigationChildIndex(page, group->lastSection) >= 0 ? group->lastSection : DefaultSection(page);
		}
		void ClearIndicator() noexcept
		{
			// 调试入口不属于侧栏；返回普通页时重新绑定锚点并直接归位。
			indicatorInitialized = false;
			indicatorItemId = indicatorWindowId = 0;
			indicatorAnchorX = indicatorAnchorY = indicatorWindowX = indicatorWindowY = 0.0F;
			indicatorX.Reset(0.0F); indicatorY.Reset(0.0F);
		}
		void CloseFlyout() noexcept
		{
			if (IsFlyoutOpen()) restoreParentFocus = true;
			flyoutOpen = false;
		}
		void Resize(float widthDip) noexcept
		{
			const bool nextNarrow = widthDip < NavigationBreakpoint;
			if (nextNarrow != narrow) { overlayOpen = false; CloseFlyout(); scrollSelectedGroup = true; }
			narrow = nextNarrow;
		}
		void Toggle() noexcept
		{
			CloseFlyout();
			scrollSelectedGroup = true;
			if (narrow) overlayOpen = !overlayOpen;
			else desktopCompact = !desktopCompact;
		}
		void DismissOverlay() noexcept { overlayOpen = false; }
		[[nodiscard]] bool Expanded() const noexcept
		{
			return narrow ? overlayOpen : !desktopCompact;
		}
		[[nodiscard]] bool IsFlyoutOpen() const noexcept
		{
			return flyoutOpen || flyoutReveal.value > 0.001F;
		}
		[[nodiscard]] bool BlockContentInput() const noexcept
		{
			return overlayOpen || (narrow && animationsInitialized && paneWidth.value > CompactPaneWidth + 0.01F)
				|| IsFlyoutOpen() || mouseReleaseBarrier;
		}
	};

	// 帧开始投递已抓取位移，控件提交后只仲裁新抓取；不引入额外一帧延迟。
	void BeginDragScrolling(const NavigationState& state);
	void AllowContentDrag();
	void ApplyDragScrolling(const NavigationState& state);

	// 产品与无窗口测试共用推进入口；渲染线程每帧调用一次，不跨线程保存 UI 指针。
	inline void AdvanceNavigationAnimations(NavigationState& state, float delta,
		bool enabled, float rate) noexcept
	{
		// 慢帧仍推进有限时长；隐藏恢复是否跳过首帧由真实会话显隐信号决定。
		delta = std::isfinite(delta) ? std::clamp(delta, 0.0F, 0.25F) : 0.0F;
		state.animationsEnabled = enabled;
		state.animationRate = std::isfinite(rate) ? std::clamp(rate, 0.1F, 5.0F) : 1.0F;
		const float paneTarget = state.Expanded() ? state.openPaneWidth : CompactPaneWidth;
		const bool expandedPane = state.Expanded();
		if (!state.animationsInitialized)
		{
			state.paneWidth.Reset(paneTarget);
			for (auto& group : state.groups) group.reveal.Reset(expandedPane && group.expanded ? 1.0F : 0.0F);
			state.animationsInitialized = true;
		}
		state.paneWidth.Target(paneTarget);
		for (auto& group : state.groups) group.reveal.Target(expandedPane && group.expanded ? 1.0F : 0.0F);
		state.flyoutReveal.Target(state.flyoutOpen ? 1.0F : 0.0F);
		state.paneWidth.Advance(delta, 0.200F / state.animationRate, enabled);
		for (auto& group : state.groups) group.reveal.Advance(delta, 0.160F / state.animationRate, enabled);
		state.flyoutReveal.Advance(delta, 0.140F / state.animationRate, enabled);
		state.contentReveal.Advance(delta, 0.120F / state.animationRate, enabled);
		state.indicatorX.Advance(delta, 0.160F / state.animationRate, enabled);
		state.indicatorY.Advance(delta, 0.160F / state.animationRate, enabled);
	}

	inline void SnapNavigationAnimations(NavigationState& state) noexcept
	{
		state.animationsEnabled = false;
		state.paneWidth.Reset(state.Expanded() ? state.openPaneWidth : CompactPaneWidth);
		for (auto& group : state.groups) group.reveal.Reset(state.Expanded() && group.expanded ? 1.0F : 0.0F);
		state.flyoutReveal.Reset(state.flyoutOpen ? 1.0F : 0.0F);
		state.contentReveal.Reset(1.0F);
		state.indicatorX.Reset(state.indicatorX.target);
		state.indicatorY.Reset(state.indicatorY.target);
	}

	[[nodiscard]] inline float ContentAlpha(const NavigationState& state) noexcept
	{
		return state.animationsEnabled ? state.contentReveal.value : 1.0F;
	}

	struct ShellGeometry
	{
		LayoutRect pane;
		LayoutRect content;
		float gutter = 24.0F;
		float pageWidth = 0.0F;
		float pageOffset = 0.0F;
	};

	// 输入和输出均为 DIP；只有最终绘制与命中坐标转换到物理像素。
	[[nodiscard]] inline ShellGeometry ResolveShellGeometry(
		float widthDip, float heightDip, const NavigationState& state) noexcept
	{
		const float width = std::isfinite(widthDip) ? (std::max)(0.0F, widthDip) : 0.0F;
		const float height = std::isfinite(heightDip) ? (std::max)(0.0F, heightDip) : 0.0F;
		const float visualWidth = state.animationsInitialized ? state.paneWidth.value
			: (state.Expanded() ? state.openPaneWidth : CompactPaneWidth);
		const float reserved = (std::min)(width, state.narrow ? CompactPaneWidth : visualWidth);
		ShellGeometry result;
		result.pane = { 0.0F, (std::min)(height, TitleBarHeightDip),
			(std::min)(width, visualWidth), height };
		result.content = { reserved, (std::min)(height, TitleBarHeightDip), width, height };
		result.gutter = (std::min)(width >= 1100.0F ? 40.0F : 24.0F,
			result.content.Width() * 0.1F);
		result.pageWidth = (std::min)(PageMaximumWidth,
			(std::max)(0.0F, result.content.Width() - result.gutter * 2.0F));
		result.pageOffset = (result.content.Width() - result.pageWidth) * 0.5F;
		return result;
	}

	inline constexpr float NavigationRowHeight = 36.0F;
	inline constexpr float NavigationSeparatorBand = 12.0F;

	struct NavigationPaneGeometry
	{
		LayoutRect menu;
		LayoutRect top;
		LayoutRect middle;
		LayoutRect footer;
		std::array<LayoutRect, 2> topItems;
		std::array<LayoutRect, 4> footerItems; // 社区、赞助、重启、关闭。
		std::array<LayoutRect, 3> separators;
		float middleContentHeight = 0.0F;
		float minimumHeight = 0.0F;
		bool fits = false;
	};

	// 先测固定行和分割线，再给中段剩余高度；所有坐标相对 pane，单位为 DIP。
	[[nodiscard]] inline NavigationPaneGeometry ResolveNavigationPaneGeometry(
		float widthDip, float heightDip, float rowHeightDip = NavigationRowHeight) noexcept
	{
		const float width = std::isfinite(widthDip) ? (std::max)(0.0F, widthDip) : 0.0F;
		const float height = std::isfinite(heightDip) ? (std::max)(0.0F, heightDip) : 0.0F;
		const float rowHeight = std::isfinite(rowHeightDip) && rowHeightDip > 0.0F
			? rowHeightDip : NavigationRowHeight;
		const float inset = (std::min)(4.0F, width * 0.1F);
		const float right = width - inset;
		constexpr float headerHeight = 8.0F + NavigationRowHeight + 12.0F;
		const float pairHeight = rowHeight * 2.0F + RowGap;
		const float topHeight = headerHeight + pairHeight + NavigationSeparatorBand;
		const float footerHeight = pairHeight * 2.0F + NavigationSeparatorBand * 2.0F + 8.0F;

		NavigationPaneGeometry result;
		result.minimumHeight = topHeight + footerHeight;
		result.fits = height >= result.minimumHeight;
		// 不够高的既有窗口由 HWND 最小尺寸合同扩展；此处仍保持固定区互不覆盖。
		const float footerTop = (std::max)(topHeight, height - footerHeight);
		result.menu = { inset, 8.0F, (std::min)(right, inset + 40.0F),
			8.0F + NavigationRowHeight };
		result.top = { 0.0F, 0.0F, width, topHeight };
		result.middle = { 0.0F, topHeight, width, footerTop };
		result.footer = { 0.0F, footerTop, width, footerTop + footerHeight };
		result.topItems[0] = { inset, headerHeight, right, headerHeight + rowHeight };
		result.topItems[1] = { inset, headerHeight + rowHeight + RowGap, right,
			headerHeight + pairHeight };
		const float dividerInset = (std::min)(16.0F, width * 0.4F);
		auto separator = [&](float bandTop) {
			const float y = bandTop + (NavigationSeparatorBand - 1.0F) * 0.5F;
			return LayoutRect{ dividerInset, y, width - dividerInset, y + 1.0F };
		};
		result.separators[0] = separator(headerHeight + pairHeight);
		result.separators[1] = separator(footerTop);
		const float supportTop = footerTop + NavigationSeparatorBand;
		result.footerItems[0] = { inset, supportTop, right, supportTop + rowHeight };
		result.footerItems[1] = { inset, supportTop + rowHeight + RowGap, right,
			supportTop + pairHeight };
		result.separators[2] = separator(supportTop + pairHeight);
		const float actionsTop = supportTop + pairHeight + NavigationSeparatorBand;
		result.footerItems[2] = { inset, actionsTop, right, actionsTop + rowHeight };
		result.footerItems[3] = { inset, actionsTop + rowHeight + RowGap, right,
			actionsTop + pairHeight };
		result.middleContentHeight = rowHeight * static_cast<float>(NavigationMiddleItemCount)
			+ RowGap * static_cast<float>(NavigationMiddleItemCount - 1);
		return result;
	}

	// 浮层优先下方，空间不足时翻到上方；极短客户区限制高度并交给真实窗口滚动。
	[[nodiscard]] inline LayoutRect ResolveNavigationFlyoutGeometry(const LayoutRect& anchor,
		const LayoutRect& client, float scale = 1.0F, size_t childCount = NavigationMaxChildren,
		float openWidthDip = OpenPaneWidth) noexcept
	{
		scale = std::isfinite(scale) && scale > 0.0F ? scale : 1.0F;
		const float margin = 8.0F * scale;
		const float width = (std::min)(openWidthDip * scale, (std::max)(1.0F, client.Width() - margin * 2.0F));
		const float count = static_cast<float>((std::max)(childCount, size_t{ 1 }));
		const float height = (std::min)((NavigationRowHeight * count + RowGap * (count - 1.0F) + 16.0F) * scale,
			(std::max)(1.0F, client.Height() - margin * 2.0F));
		const float left = std::clamp(anchor.left, client.left + margin,
			(std::max)(client.left + margin, client.right - margin - width));
		float top = anchor.bottom + margin;
		if (top + height > client.bottom - margin) top = anchor.top - margin - height;
		top = std::clamp(top, client.top + margin,
			(std::max)(client.top + margin, client.bottom - margin - height));
		return { left, top, left + width, top + height };
	}

	struct RowMeasure
	{
		float width = 0.0F;
		float padding = 16.0F;
		float textLeft = 0.0F;
		float textWidth = 0.0F;
		float actionWidth = 0.0F;
		float actionHeight = 0.0F;
		bool hasIcon = true;
		bool stacked = false;
	};

	[[nodiscard]] inline RowMeasure MeasureRow(float width, float actionWidth,
		float actionHeight, bool hasIcon = true) noexcept
	{
		RowMeasure result;
		result.width = std::isfinite(width) ? (std::max)(0.0F, width) : 0.0F;
		result.padding = (std::min)(16.0F, result.width * 0.1F);
		result.hasIcon = hasIcon && result.width >= 112.0F;
		result.textLeft = result.padding + (result.hasIcon ? 40.0F : 0.0F);
		const float available = (std::max)(0.0F, result.width - result.padding - result.textLeft);
		result.actionWidth = std::isfinite(actionWidth)
			? std::clamp(actionWidth, 0.0F, available) : 0.0F;
		result.actionHeight = std::isfinite(actionHeight) ? (std::max)(0.0F, actionHeight) : 0.0F;
		result.stacked = result.actionWidth > 0.0F && available - result.actionWidth - 16.0F < 160.0F;
		result.textWidth = result.stacked || result.actionWidth == 0.0F
			? available : (std::max)(0.0F, available - result.actionWidth - 16.0F);
		return result;
	}

	struct RowGeometry
	{
		LayoutRect text;
		LayoutRect icon;
		LayoutRect action;
		float height = 72.0F;
		bool stacked = false;
	};

	// 先测文案，再排列；绘制控件不会参与测量，也不会重复触发业务。
	[[nodiscard]] inline RowGeometry ResolveRowLayout(const RowMeasure& measure,
		float textHeight) noexcept
	{
		textHeight = std::isfinite(textHeight) ? (std::max)(0.0F, textHeight) : 0.0F;
		RowGeometry result;
		result.stacked = measure.stacked;
		const float actionGap = measure.actionWidth > 0.0F ? 12.0F : 0.0F;
		const float bodyHeight = measure.stacked
			? textHeight + actionGap + measure.actionHeight
			: (std::max)(textHeight, measure.actionHeight);
		result.height = (std::max)(72.0F, bodyHeight + measure.padding * 2.0F);
		const float textY = measure.stacked ? measure.padding : (result.height - textHeight) * 0.5F;
		result.text = { measure.textLeft, textY, measure.textLeft + measure.textWidth, textY + textHeight };
		if (measure.hasIcon)
		{
			const float iconY = measure.stacked ? textY + (textHeight - 24.0F) * 0.5F
				: (result.height - 24.0F) * 0.5F;
			result.icon = { measure.padding, iconY, measure.padding + 24.0F, iconY + 24.0F };
		}
		const float actionY = measure.stacked ? result.text.bottom + actionGap
			: (result.height - measure.actionHeight) * 0.5F;
		const float actionRight = measure.width - measure.padding;
		result.action = { actionRight - measure.actionWidth, actionY,
			actionRight, actionY + measure.actionHeight };
		return result;
	}
	// 说明保留约24个全角字的可读预算；回程留白避免临界宽度反复切换。
	inline constexpr float DescriptionMinimumWidth = 280.0F;
	inline constexpr float DescriptionWidthHysteresis = 16.0F;

	struct MultilineRowGeometry
	{
		LayoutRect title, description, icon, action, note;
		float height = 72.0F;
	};

	[[nodiscard]] inline float DescriptionWidth(const RowMeasure& measure, float reveal) noexcept
	{
		const float fullWidth = measure.width - measure.padding - measure.textLeft;
		const float expansion = std::clamp(reveal * 2.0F - 1.0F, 0.0F, 1.0F);
		return measure.textWidth + (fullWidth - measure.textWidth) * expansion;
	}

	// 先下移说明，再扩展宽度；反向先收窄，保证过渡中的文字始终避开操作区。
	[[nodiscard]] inline MultilineRowGeometry ResolveMultilineRowLayout(const RowMeasure& measure,
		float titleHeight, float descriptionHeight, float inlineDescriptionHeight, float reveal) noexcept
	{
		const auto inlineRow = ResolveRowLayout(measure, titleHeight + inlineDescriptionHeight);
		MultilineRowGeometry result;
		result.icon = inlineRow.icon;
		result.action = inlineRow.action;
		result.title = { inlineRow.text.left, inlineRow.text.top, inlineRow.text.right,
			inlineRow.text.top + titleHeight };
		result.description = { inlineRow.text.left, result.title.bottom,
			inlineRow.text.left + DescriptionWidth(measure, reveal), result.title.bottom + descriptionHeight };
		result.height = inlineRow.height;
		if (measure.stacked || descriptionHeight == 0.0F) return result;
		const float movement = std::clamp(reveal * 2.0F, 0.0F, 1.0F);
		const float headerHeight = (std::max)(titleHeight, measure.actionHeight);
		auto move = [movement](float from, float to) { return from + (to - from) * movement; };
		result.title.top = move(result.title.top, measure.padding + (headerHeight - titleHeight) * 0.5F);
		result.title.bottom = result.title.top + titleHeight;
		result.action.top = move(result.action.top, measure.padding + (headerHeight - measure.actionHeight) * 0.5F);
		result.action.bottom = result.action.top + measure.actionHeight;
		result.description.top = move(inlineRow.text.top + titleHeight, measure.padding + headerHeight + 8.0F);
		result.description.bottom = result.description.top + descriptionHeight;
		if (measure.hasIcon)
		{
			result.icon.top = move(result.icon.top, measure.padding + (headerHeight - 24.0F) * 0.5F);
			result.icon.bottom = result.icon.top + 24.0F;
		}
		// 卡片和后续行使用当前排版的实际高度，换行期间不裁掉仍然可见的文字。
		result.height = (std::max)(72.0F, (std::max)({ result.description.bottom,
			result.title.bottom, result.action.bottom, result.icon.bottom }) + measure.padding);
		return result;
	}

	// 注意事项随说明一起退让；无提示直接返回旧算法，避免改变既有行的任何几何。
	[[nodiscard]] inline MultilineRowGeometry ResolveRowWithNote(const RowMeasure& measure,
		float titleHeight, float descriptionHeight, float inlineDescriptionHeight,
		float noteHeight, float inlineNoteHeight, float reveal) noexcept
	{
		if (!(noteHeight > 0.0F))
			return ResolveMultilineRowLayout(measure, titleHeight, descriptionHeight, inlineDescriptionHeight, reveal);
		const float gap = descriptionHeight > 0.0F ? 4.0F : 0.0F;
		const float inlineGap = inlineDescriptionHeight > 0.0F ? 4.0F : 0.0F;
		auto row = ResolveMultilineRowLayout(measure, titleHeight, descriptionHeight + gap + noteHeight,
			inlineDescriptionHeight + inlineGap + inlineNoteHeight, reveal);
		row.note = { row.description.left, row.description.bottom - noteHeight,
			row.description.right, row.description.bottom };
		row.description.bottom = row.description.top + descriptionHeight;
		return row;
	}

}

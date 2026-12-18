#include "Setting.Pages.h"
#include "imfluent/imfluent_internal.h"
#include "imgui/imgui_internal.h"
#include "../../../IdtI18n.h"
#include "../../../IdtI18nKeys.g.h"
#include <array>

namespace Inkeys::UI::Setting::Design
{
	void BindTextFonts(ImFont* regular, ImFont* strong)
	{
		SetStateLabels(IA(I18nKey.SettingsUI.Design.Enabled).c_str(), IA(I18nKey.SettingsUI.Design.Disabled).c_str());
		SetCopyLabels(IA(I18nKey.SettingsUI.Design.ClickToCopy).c_str(), IA(I18nKey.SettingsUI.Design.Copied).c_str());
		ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_Caption, regular, 12.0F);
		ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_Body, regular, 14.0F);
		ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_BodyStrong, strong, 14.0F);
		ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_Subtitle, strong, 20.0F);
		ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_Title, strong, 28.0F);
		ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_TitleLarge, strong, 40.0F);
		ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_Display, strong, 68.0F);
	}

	namespace
	{
		LayoutRect ItemBounds()
		{
			const ImVec2 minimum = ImGui::GetItemRectMin(), maximum = ImGui::GetItemRectMax();
			return { minimum.x, minimum.y, maximum.x, maximum.y };
		}

		void FocusParent(ImGuiWindow* window, const NavigationGroupState& group)
		{
			if (!window || !group.parentItemId) return;
			ImGui::FocusWindow(window);
			ImGui::SetNavID(group.parentItemId, ImGuiNavLayer_Main, window->NavRootFocusScopeId,
				ImRect(ImVec2(group.parentBounds.left - window->Pos.x, group.parentBounds.top - window->Pos.y),
					ImVec2(group.parentBounds.right - window->Pos.x, group.parentBounds.bottom - window->Pos.y)));
		}

		void FadeVertices(ImDrawList* drawList, int first, float alpha)
		{
			alpha = std::clamp(alpha, 0.0F, 1.0F);
			for (int index = first; index < drawList->VtxBuffer.Size; ++index)
			{
				auto& color = drawList->VtxBuffer[index].col;
				const auto opacity = static_cast<ImU32>(static_cast<float>(color >> IM_COL32_A_SHIFT) * alpha + 0.5F);
				color = (color & ~IM_COL32_A_MASK) | (opacity << IM_COL32_A_SHIFT);
			}
		}

		// 页内入口共享键鼠与浮层关闭逻辑，反馈和调试不会产生两套交互状态。
		bool RenderCaptionRouteButton(const LayoutRect& bounds, bool selected, NavigationState& state,
			float foregroundAlpha, const char* id, const char* glyph, const char* tooltip)
		{
			const ImVec2 origin = ImGui::GetWindowPos();
			const ImVec2 minimum{ origin.x + bounds.left, origin.y + bounds.top };
			const ImVec2 maximum{ origin.x + bounds.right, origin.y + bounds.bottom };
			ImGui::SetCursorScreenPos(minimum);
			auto& context = *GImGui;
			ImGuiWindow* previousHovered = context.HoveredWindow;
			const bool flyout = state.IsFlyoutOpen();
			// 导航模态浮层仍隔离正文，但标题栏入口可以结束该浮层。
			if (flyout && ImRect(minimum, maximum).Contains(ImGui::GetIO().MousePos))
				context.HoveredWindow = ImGui::GetCurrentWindow();
			ImGui::PushItemFlag(ImGuiItemFlags_NoWindowHoverableCheck, flyout);
			const bool pressed = ImGui::InvisibleButton(id, { bounds.Width(), bounds.Height() },
				ImGuiButtonFlags_EnableNav | (flyout ? ImGuiButtonFlags_NoFocus : 0));
			ImGui::PopItemFlag();
			const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup);
			context.HoveredWindow = previousHovered;
			if (selected || pressed || hovered)
			{
				const float inset = Pixels(4.0F);
				ImGui::GetWindowDrawList()->AddRectFilled({ minimum.x, minimum.y + inset },
					{ maximum.x, maximum.y - inset }, ImFluent::GetColorU32(ImGui::IsItemActive()
						? ImFluentCol_SubtleFillTertiary : ImFluentCol_SubtleFillSecondary), inset);
			}
			ImVec4 foreground = ImGui::ColorConvertU32ToFloat4(ImFluent::GetColorU32(ImFluentCol_TextPrimary));
			foreground.w *= foregroundAlpha;
			ImFluent::DrawIcon(glyph, minimum, maximum, NavigationGlyphSize, ImGui::GetColorU32(foreground));
			if (pressed)
			{
				state.CloseFlyout(); state.DismissOverlay(); state.flyoutReveal.Reset(0.0F);
				state.ClearIndicator();
			}
			if (hovered && tooltip) ImFluent::SetItemTooltip("%s", tooltip);
			return pressed;
		}
	}

	bool RenderDebugButton(const LayoutRect& bounds, bool selected, NavigationState& state, float foregroundAlpha)
	{
		return RenderCaptionRouteButton(bounds, selected, state, foregroundAlpha,
			"##setting-debug", NavigationDebug.glyph, nullptr);
	}

	bool RenderFeedbackButton(const LayoutRect& bounds, bool selected, NavigationState& state, float foregroundAlpha)
	{
		return RenderCaptionRouteButton(bounds, selected, state, foregroundAlpha,
			"##setting-feedback", NavigationFeedback.glyph, nullptr);
	}

	void UpdateNavigationOpenWidth(NavigationState& state, ImFont* regular, ImFont* strong)
	{
		if (!regular) return;
		// \u4e0e RenderNavigationPane \u7684\u5b9e\u9645\u7248\u5f0f\u5bf9\u5e94\uff08DIP\uff09\uff1a\u884c\u5de6\u53f3\u7559\u767d 4\u3001\u6587\u5b57\u8d77\u70b9 44\u3001\u6587\u5b57\u53f3\u7559\u767d 8\uff1b
		// \u4e2d\u6bb5\u53ef\u80fd\u51fa\u73b0\u6eda\u52a8\u6761\u518d\u5360 6\uff0c\u5206\u7ec4\u7236\u9879\u53f3\u4fa7\u7bad\u5934\u5360\u4e00\u884c\u9ad8\uff0c\u5185\u8054\u5b50\u9879\u7f29\u8fdb 24\uff0c\u6d6e\u5c42\u4e24\u4fa7\u5185\u8fb9\u8ddd\u5404 8\u3002
		auto text = [](ImFont* font, const char* key) {
			return font->CalcTextSizeA(BodyText.size, FLT_MAX, 0.0F, IA(key).c_str()).x;
		};
		float required = text(strong ? strong : regular, I18nKey.SettingsUI.Design.NavigationTitle) + 56.0F;
		for (const char* key : { I18nKey.SettingsUI.Home.N, I18nKey.SettingsUI.Language.N, I18nKey.SettingsUI.Community.N,
			I18nKey.SettingsUI.Sponsor.N, I18nKey.SettingsUI.RestartSoftware.N, I18nKey.SettingsUI.ExitSoftware.N })
			required = (std::max)(required, text(regular, key) + 60.0F);
		for (const auto& entry : NavigationMiddleEntries)
		{
			required = (std::max)(required, text(regular, entry.labelKey) + 66.0F
				+ (entry.children.empty() ? 0.0F : NavigationRowHeight));
			for (const auto& child : entry.children)
				required = (std::max)(required, text(regular, child.labelKey) + 90.0F);
		}
		// \u5b57\u5f62\u53d6\u6574\u4e0e\u63d0\u793a\u5b57\u53f7\u7f29\u653e\u7559 2 DIP \u4f59\u91cf\uff1b\u8d85\u8fc7\u4e0a\u9650\u7684\u6781\u957f\u6807\u7b7e\u4ecd\u6309\u539f\u89c4\u5219\u88c1\u5207\u3002
		const float width = std::clamp(std::ceil(required + 2.0F), OpenPaneWidth, MaximumOpenPaneWidth);
		if (width == state.openPaneWidth) return;
		const bool settled = std::abs(state.paneWidth.value - state.openPaneWidth) < 0.01F;
		state.openPaneWidth = width;
		// \u5207\u6362\u8bed\u8a00\u65f6\u5df2\u5c55\u5f00\u7684\u4fa7\u680f\u76f4\u63a5\u6362\u5230\u65b0\u5bbd\u5ea6\uff0c\u4e0d\u64ad\u653e\u4e00\u6b21\u5f00\u5408\u52a8\u753b\u3002
		if (state.animationsInitialized && state.Expanded() && settled) state.paneWidth.Reset(width);
	}

	NavigationAction RenderNavigationPane(const ShellGeometry& geometry,
		NavigationState& state, NavigationDestination selected, bool translucentBackdrop, bool detailPage,
		const HomeMotionState* entry)
	{
		selected = NormalizeDestination(selected);
		const bool opening = entry && entry->EntryActive();
		const bool actionsOnly = opening && entry->preparation.skipBackground;
		const auto& pane = geometry.pane;
		const float scale = Pixels(1.0F);
		const bool expanded = pane.Width() > CompactPaneWidth + 0.01F;
		// 动画未初始化前直接按目标状态取展开进度。
		const auto groupReveal = [&](const NavigationGroupState& group) {
			return state.animationsInitialized ? group.reveal.value
				: (state.Expanded() && group.expanded ? 1.0F : 0.0F);
		};
		if (detailPage || selected.page == PageId::Debug || selected.page == PageId::Feedback) state.ClearIndicator();
		const auto sections = ResolveNavigationPaneGeometry(pane.Width(), pane.Height(),
			ImFluent::GetStyle().NavItemHeight);
		NavigationAction result;
		const bool wasInlineChildFocused = state.inlineChildFocused;
		state.inlineChildFocused = false;
		ImGui::PushID("##settings-navigation-flyout-owner");
		const bool popupExists = ImGui::IsPopupOpen("##settings-group-flyout");
		ImGui::PopID();
		if (state.overlayOpen && !popupExists && !state.IsFlyoutOpen() && ImGui::IsKeyPressed(ImGuiKey_Escape, false))
			state.DismissOverlay();
		if (!state.Expanded() && state.childFocusId
			&& (GImGui->NavId == state.childFocusId || (wasInlineChildFocused
				&& (GImGui->NavId == 0 || GImGui->NavId == state.childWindowItemId))))
		{
			// NewFrame 可能已按 Esc 清除焦点；只恢复上一帧实际持焦的子项，不接管正文焦点。
			state.restoreParentFocus = true; state.scrollSelectedGroup = true;
		}
		bool toggled = false;
		bool keepOverlayForGroup = false;
		ImGuiWindow* parentWindow = nullptr;
		ImDrawList* indicatorList = nullptr;
		ImGuiWindow* indicatorWindow = nullptr;
		ImGuiID indicatorItemId = 0;
		ImRect indicatorClip;
		LayoutRect indicatorBounds;
		bool indicatorVisible = false;
		for (auto& group : state.groups)
		{
			group.parentBounds = group.chevronBounds = {};
			group.childBounds = {}; group.flyoutChildBounds = {};
		}
		state.middleBounds = {}; state.footerBounds = {};
		state.navigationScrollWindowId = state.flyoutWindowId = 0;
		if (state.mouseReleaseBarrier && !ImGui::IsMouseDown(ImGuiMouseButton_Left)
			&& !ImGui::IsMouseClicked(ImGuiMouseButton_Left)) state.mouseReleaseBarrier = false;
		auto navigate = [&](NavigationDestination destination, bool dismissOverlay = true) {
			destination = NormalizeDestination(destination);
			// 详情沿用上一级路由排布，但再次点该项仍需导航回上一级。
			if (detailPage || destination != selected) result = { NavigationActionKind::Navigate, destination };
			if (auto* group = state.TryGroup(destination.page)) group->lastSection = destination.section;
			state.CloseFlyout();
			if (dismissOverlay) state.DismissOverlay();
			else keepOverlayForGroup = true;
		};
		auto markSelected = [&](bool isSelected) {
			if (detailPage || !isSelected) return;
			auto* window = ImGui::GetCurrentWindow();
			const auto bounds = ItemBounds();
			indicatorBounds = bounds;
			indicatorClip = window->ClipRect;
			indicatorList = window->DrawList;
			indicatorWindow = window; indicatorItemId = ImGui::GetItemID();
			indicatorVisible = bounds.bottom > window->ClipRect.Min.y && bounds.top < window->ClipRect.Max.y;
		};
		auto navItem = [&](const char* id, const char* label, bool isSelected, const char* glyph, bool compact) {
			// 保留 ImFluent 的共享颜色动画；选中条单独移动，避免新旧位置出现两条蓝线。
			ImFluent::PushStyleColor(ImFluentCol_AccentFillDefault, IM_COL32(0, 0, 0, 0));
			const bool pressed = ImFluent::NavItemEx(id, label, isSelected && !detailPage, glyph, compact);
			ImFluent::PopStyleColor();
			AllowContentDrag();
			return pressed;
		};
		auto renderEntry = [&](PageId page, const char* labelKey, const char* glyph) {
			ImGui::PushID(static_cast<int>(page));
			const bool isSelected = selected.page == page
				|| (page == PageId::Version && selected.page == PageId::Build);
			if (navItem("##page", IA(labelKey).c_str(), isSelected, glyph, !expanded))
				navigate({ page });
			markSelected(isSelected);
			ImGui::PopID();
		};
		auto setPosition = [](const LayoutRect& bounds, float sectionTop = 0.0F) {
			ImGui::SetCursorPos({ Pixels(bounds.left), Pixels(bounds.top - sectionTop) });
		};
		auto divider = [](const LayoutRect& bounds, float sectionTop = 0.0F) {
			const ImVec2 origin = ImGui::GetWindowPos();
			ImGui::GetWindowDrawList()->AddRectFilled(
				{ origin.x + Pixels(bounds.left), origin.y + Pixels(bounds.top - sectionTop) },
				{ origin.x + Pixels(bounds.right), origin.y + Pixels(bounds.bottom - sectionTop) },
				ImFluent::GetColorU32(ImFluentCol_DividerStrokeDefault));
		};
		const auto fixedFlags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
		const auto childFlags = ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened;
		ImGui::SetCursorPos({ Pixels(pane.left), Pixels(pane.top) });
		// 侧栏只在 pane 外层铺一次直角底色，嵌套 child 不再叠色。半透明材质下平铺时由根窗口统一铺底；
		// 窄窗覆盖正文时改用不透明主题底色，避免正文文字透出。
		const bool overlaysContent = geometry.pane.right > geometry.content.left + 0.5F;
		ImGui::PushStyleColor(ImGuiCol_ChildBg, !translucentBackdrop ? AppBase
			: overlaysContent ? PaletteForTheme(IsDarkMode()).appBase : IM_COL32(0, 0, 0, 0));
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 0.0F, 0.0F });
		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, { 0.0F, Pixels(RowGap) });
		ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0F);
		ImGui::BeginChild("##settings-pane", { Pixels(pane.Width()), Pixels(pane.Height()) },
			ImGuiChildFlags_NavFlattened, fixedFlags);
		ImGui::PopStyleVar(); ImGui::PopStyleColor();
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { Pixels(4.0F), 0.0F });

		// 顶部固定区与底部固定区先测量，中段承担全部树形列表滚动。
		ImGui::SetCursorPos({ 0.0F, 0.0F });
		if (!actionsOnly && ImGui::BeginChild("##settings-nav-top", { 0.0F, Pixels(sections.top.Height()) }, childFlags, fixedFlags))
		{
			setPosition(sections.menu);
			const ImVec2 menuOrigin = ImGui::GetCursorScreenPos();
			ImFluent::PushStyleColor(ImFluentCol_ControlFillDefault, IM_COL32(0, 0, 0, 0));
			// 汉堡使用侧栏的浅深反馈色，避免普通按钮近白填色与侧栏底色混淆。
			ImFluent::PushStyleColor(ImFluentCol_ControlFillSecondary, GetPalette().subtleHover);
			ImFluent::PushStyleColor(ImFluentCol_ControlFillTertiary, GetPalette().subtlePressed);
			ImFluent::PushStyleColor(ImFluentCol_ControlStrokeDefault, IM_COL32(0, 0, 0, 0));
			ImFluent::PushStyleColor(ImFluentCol_ControlStrokeSecondary, IM_COL32(0, 0, 0, 0));
			ImFluent::PushStyleColor(ImFluentCol_ElevationControlTop, IM_COL32(0, 0, 0, 0));
			ImFluent::PushStyleColor(ImFluentCol_ElevationControlBottom, IM_COL32(0, 0, 0, 0));
			toggled = Button("##pane-toggle", { Pixels(sections.menu.Width()), Pixels(sections.menu.Height()) });
			ImFluent::PopStyleColor(7);
			ImFluent::DrawIcon("\uf560", menuOrigin,
				{ menuOrigin.x + Pixels(sections.menu.Width()), menuOrigin.y + Pixels(sections.menu.Height()) },
				NavigationGlyphSize, TextPrimary);
			if (expanded)
				TextAt(IA(I18nKey.SettingsUI.Design.NavigationTitle).c_str(),
					{ menuOrigin.x + Pixels(44.0F), menuOrigin.y + Pixels(8.0F) },
					Pixels(pane.Width() - 56.0F), ImFluentTextStyle_BodyStrong);
			for (size_t index = 0; index < NavigationTopEntries.size(); ++index)
			{
				setPosition(sections.topItems[index]); renderEntry(NavigationTopEntries[index].page, NavigationTopEntries[index].labelKey, NavigationTopEntries[index].glyph);
			}
			divider(sections.separators[0]);
		}
		if (!actionsOnly) ImGui::EndChild();

		if (!actionsOnly && sections.middle.Height() > 0.0F)
		{
			setPosition(sections.middle);
			if (BeginScrollChild("##settings-nav-list", { 0.0F, Pixels(sections.middle.Height()) },
				childFlags, ImGuiWindowFlags_None))
			{
				parentWindow = ImGui::GetCurrentWindow();
				state.navigationScrollWindowId = parentWindow->ID;
				if (parentWindow->ScrollbarSizes.x > 0.0F)
				{
					// 滚动条只占滑块本身：行右缘距滑块与左侧距窗口边一样留 4 DIP，不再空出整条轨道加内边距。
					const float track = parentWindow->ScrollbarSizes.x;
					const float thumbLeft = parentWindow->Pos.x + parentWindow->Size.x - track
						+ ImTrunc(Pixels(ScrollbarPadding) * (std::min)(1.0F, track / Pixels(ScrollbarTrackSize)));
					const float itemRight = (std::min)(parentWindow->Pos.x + parentWindow->Size.x - parentWindow->WindowPadding.x,
						thumbLeft - Pixels(4.0F));
					if (itemRight > parentWindow->WorkRect.Max.x)
						parentWindow->WorkRect.Max.x = parentWindow->ContentRegionRect.Max.x = itemRight;
				}
				// native WindowPadding 已提供统一 4 DIP 间距，不再额外扣除一次。
				// 带子页的页面（通用/绘制/窗口与显示器/日志与配置）共用同一套分组渲染，状态各自保存在 state.groups。
				const auto renderGroup = [&](size_t entryIndex) {
					const auto& entry = NavigationMiddleEntries[entryIndex];
					const PageId page = entry.page;
					const int groupIndex = NavigationGroupIndex(page);
					auto& group = state.Group(page);
					const float childReveal = groupReveal(group);
					ImGui::PushID(static_cast<int>(page));
					const ImVec2 origin = ImGui::GetCursorScreenPos();
					const float right = parentWindow->WorkRect.Max.x;
					const float contentRight = parentWindow->ContentRegionRect.Max.x;
					// 开合动画中行宽不足以把箭头放在图标区（40 DIP）右侧时不显示箭头，也不为它缩窄父项，
					// 否则收起末段箭头会压住并裁掉父项图标；其后 40 DIP 内淡入。
					const float chevronAlpha = expanded ? std::clamp(((contentRight - origin.x) / scale
						- 40.0F - NavigationRowHeight) / 40.0F, 0.0F, 1.0F) : 0.0F;
					const bool chevronVisible = chevronAlpha > 0.0F;
					if (chevronVisible)
					{
						// 真实 NavItem 宽度在普通 child 中来自 ContentRegionRect；箭头必须单独命中。
						parentWindow->WorkRect.Max.x = contentRight - Pixels(NavigationRowHeight);
						parentWindow->ContentRegionRect.Max.x = parentWindow->WorkRect.Max.x;
					}
					const bool groupSelected = selected.page == page;
					const bool parentSelected = groupSelected && (!state.Expanded() || !group.expanded || childReveal < 0.001F);
					const bool suppressTip = !expanded && state.IsFlyoutOpen();
					const bool parentPressed = navItem("##group-parent",
						suppressTip ? "" : IA(entry.labelKey).c_str(), parentSelected,
						entry.glyph, !expanded && !suppressTip);
					parentWindow->WorkRect.Max.x = right;
					parentWindow->ContentRegionRect.Max.x = contentRight;
					group.parentBounds = ItemBounds(); state.middleBounds[entryIndex] = group.parentBounds;
					group.parentItemId = ImGui::GetItemID();
					markSelected(parentSelected);
					const bool parentFocused = ImGui::IsItemFocused();
					if (state.restoreParentFocus && state.activeGroup == groupIndex && !state.IsFlyoutOpen()
						&& group.parentBounds.top < parentWindow->ClipRect.Max.y
						&& group.parentBounds.bottom > parentWindow->ClipRect.Min.y)
					{
						FocusParent(parentWindow, group); state.restoreParentFocus = false;
					}
					if (parentPressed)
					{
						state.activeGroup = groupIndex;
						if (detailPage && groupSelected) navigate(selected);
						else if (state.Expanded())
						{
							group.expanded = !group.expanded;
							// 纯收起不导航，不重置当前子页及正文淡入；覆盖导航留给父行继续开合。
							if (group.expanded)
							{
								state.scrollSelectedGroup = true;
								navigate({ page, state.LastSection(page) }, false);
							}
							else markSelected(groupSelected);
						}
						else if (groupSelected) state.flyoutOpen = !state.flyoutOpen;
						else navigate({ page, state.LastSection(page) });
					}
					if (parentFocused && ImGui::IsKeyPressed(ImGuiKey_RightArrow, false))
					{
						ImGui::NavMoveRequestCancel(); state.activeGroup = groupIndex;
						if (state.Expanded()) { group.expanded = true; if (groupSelected) state.scrollSelectedGroup = true; }
						else state.flyoutOpen = true;
					}
					if (parentFocused && ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false))
					{
						ImGui::NavMoveRequestCancel(); group.expanded = false;
					}
					if (chevronVisible)
					{
						ImGui::SetCursorScreenPos({ contentRight - Pixels(NavigationRowHeight), origin.y });
						ImFluent::PushStyleColor(ImFluentCol_ControlFillDefault, IM_COL32(0, 0, 0, 0));
						// 与导航项、汉堡按钮共用侧栏浅深反馈色，避免普通按钮近白填色。
						ImFluent::PushStyleColor(ImFluentCol_ControlFillSecondary, GetPalette().subtleHover);
						ImFluent::PushStyleColor(ImFluentCol_ControlFillTertiary, GetPalette().subtlePressed);
						ImFluent::PushStyleColor(ImFluentCol_ControlStrokeDefault, IM_COL32(0, 0, 0, 0));
						ImFluent::PushStyleColor(ImFluentCol_ControlStrokeSecondary, IM_COL32(0, 0, 0, 0));
						ImFluent::PushStyleColor(ImFluentCol_ElevationControlTop, IM_COL32(0, 0, 0, 0));
						ImFluent::PushStyleColor(ImFluentCol_ElevationControlBottom, IM_COL32(0, 0, 0, 0));
						const bool arrowPressed = Button("##group-chevron", { Pixels(NavigationRowHeight), Pixels(NavigationRowHeight) });
						ImFluent::PopStyleColor(7);
						group.chevronBounds = ItemBounds();
						ImDrawList* dl = ImGui::GetWindowDrawList();
						const int firstVertex = dl->VtxBuffer.Size;
						const ImVec2 min(group.chevronBounds.left, group.chevronBounds.top), max(group.chevronBounds.right, group.chevronBounds.bottom);
						ImFluent::DrawIcon("\uf2a3", min, max, NavigationGlyphSize, ImGui::GetColorU32(TextSecondary, chevronAlpha));
						const float angle = (childReveal - 1.0F) * 1.5707963F;
						const float cosine = std::cos(angle), sine = std::sin(angle);
						const ImVec2 center((min.x + max.x) * 0.5F, (min.y + max.y) * 0.5F);
						for (int vertex = firstVertex; vertex < dl->VtxBuffer.Size; ++vertex)
						{
							const ImVec2 relative(dl->VtxBuffer[vertex].pos.x - center.x, dl->VtxBuffer[vertex].pos.y - center.y);
							dl->VtxBuffer[vertex].pos = { center.x + relative.x * cosine - relative.y * sine,
								center.y + relative.x * sine + relative.y * cosine };
						}
						if (arrowPressed)
						{
							state.activeGroup = groupIndex;
							group.expanded = !group.expanded;
							if (!group.expanded) FocusParent(parentWindow, group);
							// 只有展开当前选中分组才滚入选中子项；展开其他分组不能把侧栏拉回选中项。
							if (group.expanded && groupSelected) state.scrollSelectedGroup = true;
						}
					}
					ImGui::SetCursorScreenPos({ origin.x, origin.y + Pixels(NavigationRowHeight + RowGap) });
					if (childReveal > 0.001F && expanded)
					{
						const float childCount = static_cast<float>(entry.children.size());
						const float fullHeight = NavigationRowHeight * childCount + RowGap * (childCount - 1.0F);
						ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 0.0F, 0.0F });
						if (ImGui::BeginChild("##settings-group-children", { 0.0F, Pixels(fullHeight * childReveal) },
							ImGuiChildFlags_NavFlattened, fixedFlags))
						{
							ImGui::BeginDisabled(!group.expanded || !state.Expanded());
							for (size_t index = 0; index < entry.children.size(); ++index)
							{
								const auto& child = entry.children[index];
								ImGui::SetCursorPos({ Pixels(24.0F), Pixels(static_cast<float>(index) * (NavigationRowHeight + RowGap)) });
								ImGui::PushID(static_cast<int>(index));
								const bool complete = (index * (NavigationRowHeight + RowGap) + NavigationRowHeight) <= fullHeight * childReveal + 0.01F;
								ImGui::PushItemFlag(ImGuiItemFlags_NoNav, !complete);
								const bool isSelected = groupSelected && group.expanded && state.Expanded()
									&& selected.section == child.section;
								const bool pressed = navItem("##group-child", IA(child.labelKey).c_str(), isSelected, child.glyph, false);
								ImGui::PopItemFlag();
								group.childBounds[index] = ItemBounds();
								markSelected(isSelected);
								if (ImGui::IsItemFocused())
								{
									state.childFocusId = ImGui::GetItemID();
									state.childWindowItemId = ImGui::GetCurrentWindow()->ChildId;
									state.inlineChildFocused = true;
									state.activeGroup = groupIndex;
									if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false))
									{
										ImGui::NavMoveRequestCancel(); group.expanded = false;
										FocusParent(parentWindow, group);
									}
								}
								if (pressed) navigate({ page, child.section });
								ImGui::PopID();
							}
							ImGui::EndDisabled();
						}
						ImGui::EndChild(); ImGui::PopStyleVar();
						// 完成展开后才滚入选中项，避免展开过程中反复改变用户滚动位置。
						const int selectedChild = NavigationChildIndex(page, selected.section);
						if (state.scrollSelectedGroup && groupSelected && selectedChild >= 0 && childReveal >= 0.999F)
						{
							const auto& child = group.childBounds[static_cast<size_t>(selectedChild)];
							const float childBottom = child.bottom - parentWindow->Pos.y + parentWindow->Scroll.y;
							if (child.bottom > parentWindow->ClipRect.Max.y) ImGui::SetScrollY(childBottom - parentWindow->InnerRect.GetHeight());
							else if (child.top < parentWindow->ClipRect.Min.y) ImGui::SetScrollY(child.top - parentWindow->Pos.y + parentWindow->Scroll.y);
							state.scrollSelectedGroup = false;
						}
					}
					if (state.scrollSelectedGroup && groupSelected && !state.Expanded() && childReveal <= 0.001F)
					{
						// 收起树后让选中的根图标可见，避免沿用子页滚动位置把菜单锚点藏到顶部之外。
						if (group.parentBounds.top < parentWindow->ClipRect.Min.y || group.parentBounds.bottom > parentWindow->ClipRect.Max.y)
							ImGui::SetScrollY(group.parentBounds.top - parentWindow->Pos.y + parentWindow->Scroll.y);
						state.scrollSelectedGroup = false;
					}
					ImGui::PopID();
				};
				for (size_t index = 0; index < NavigationMiddleEntries.size(); ++index)
				{
					const auto& entry = NavigationMiddleEntries[index];
					if (!entry.children.empty()) renderGroup(index);
					else
					{
						renderEntry(entry.page, entry.labelKey, entry.glyph);
						state.middleBounds[index] = ItemBounds();
					}
				}
				// 分数 DPI 下 ScrollMax 会取整，登记一像素尾部空间，保证最后一行完整进入裁剪区。
				ImGui::SetCursorScreenPos({ state.middleBounds.back().left, std::ceil(state.middleBounds.back().bottom) + 1.0F });
				ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, { 0.0F, 0.0F });
				ImGui::Dummy({ 0.0F, 0.0F });
				ImGui::PopStyleVar();
			}
			ImGui::EndChild();
		}

		setPosition(sections.footer);
		if (ImGui::BeginChild("##settings-nav-footer", { 0.0F, Pixels(sections.footer.Height()) }, childFlags, fixedFlags))
		{
			const float footerTop = sections.footer.top;
			if (!actionsOnly)
			{
				divider(sections.separators[1], footerTop);
				setPosition(sections.footerItems[0], footerTop);
				if (navItem("##community", IA(I18nKey.SettingsUI.Community.N).c_str(), false, "\uf5a8", !expanded))
					result.kind = NavigationActionKind::Community;
				state.footerBounds[0] = ItemBounds();
				LocateRow("##community", ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
				setPosition(sections.footerItems[1], footerTop);
				ImGui::PushID(static_cast<int>(PageId::Support));
				const bool sponsorSelected = selected.page == PageId::Support;
				const ImU32 sponsorBlue = ImFluent::GetColorU32(ImFluentCol_AccentFillDefault);
				ImFluent::PushStyleColor(ImFluentCol_TextPrimary, sponsorBlue);
				const bool sponsorPressed = navItem("##page", IA(NavigationSupport.labelKey).c_str(), sponsorSelected, nullptr, !expanded);
				ImFluent::PopStyleColor();
				state.footerBounds[1] = ItemBounds();
				// 保留普通导航背景，赞助图标与文字共用选中条的亮蓝主题色。
				const auto& sponsorBounds = state.footerBounds[1];
				ImFluent::DrawIcon(NavigationSupport.glyph, { sponsorBounds.left + Pixels(8.0F), sponsorBounds.top },
					{ sponsorBounds.left + Pixels(32.0F), sponsorBounds.bottom }, NavigationGlyphSize, sponsorBlue);
				if (sponsorPressed) navigate({ PageId::Support });
				markSelected(sponsorSelected); ImGui::PopID();
				divider(sections.separators[2], footerTop);
			}

			// 两个按钮始终属于同一 footer。开屏时只把绘制送到遮罩上层，避免悬停色写进背景快照。
			auto* footer = ImGui::GetCurrentWindow();
			auto* background = footer->DrawList;
			if (opening)
			{
				footer->DrawList = ImGui::GetForegroundDrawList();
				footer->DrawList->PushClipRect(footer->ClipRect.Min, footer->ClipRect.Max, true);
			}
			setPosition(sections.footerItems[2], footerTop);
			if (navItem("##restart", IA(I18nKey.SettingsUI.RestartSoftware.N).c_str(), false, "\uf13d", !expanded))
				result.kind = NavigationActionKind::Restart;
			state.footerBounds[2] = ItemBounds();
			LocateRow("##restart", ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
			setPosition(sections.footerItems[3], footerTop);
			ImFluent::PushStyleColor(ImFluentCol_TextPrimary, GetPalette().criticalText);
			if (navItem("##exit", IA(I18nKey.SettingsUI.ExitSoftware.N).c_str(), false, "\uf369", !expanded))
				result.kind = NavigationActionKind::Exit;
			state.footerBounds[3] = ItemBounds();
			LocateRow("##exit", ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
			ImFluent::PopStyleColor();
			if (opening)
			{
				footer->DrawList->PopClipRect();
				footer->DrawList = background;
			}
		}
		ImGui::EndChild();
		ImGui::PopStyleVar(); ImGui::EndChild();
		ImGui::PopStyleVar(2);
		if (toggled) state.Toggle();
		if (result.kind != NavigationActionKind::None)
		{
			state.CloseFlyout();
			if (!keepOverlayForGroup || result.kind != NavigationActionKind::Navigate) state.DismissOverlay();
		}

		if (indicatorWindow)
		{
			const ImVec2 origin = ImGui::GetWindowPos();
			const float nextX = (indicatorBounds.left - origin.x) / scale;
			const float nextY = ((indicatorBounds.top + indicatorBounds.bottom) * 0.5F - origin.y) / scale;
			const bool sameAnchor = state.indicatorItemId == indicatorItemId && state.indicatorWindowId == indicatorWindow->ID;
			if (!state.indicatorInitialized)
			{
				state.indicatorX.Reset(nextX); state.indicatorY.Reset(nextY); state.indicatorInitialized = true;
			}
			else
			{
				float dx = 0.0F, dy = 0.0F;
				if (sameAnchor) { dx = nextX - state.indicatorAnchorX; dy = nextY - state.indicatorAnchorY; }
				else if (auto* previous = ImGui::FindWindowByID(state.indicatorWindowId); previous && previous->Active)
				{
					dx = (previous->Pos.x - previous->Scroll.x - origin.x) / scale - state.indicatorWindowX;
					dy = (previous->Pos.y - previous->Scroll.y - origin.y) / scale - state.indicatorWindowY;
				}
				// 同一锚点的滚动/布局位移整体平移补间，真实切项才重设160ms目标。
				state.indicatorX.value += dx; state.indicatorX.start += dx; state.indicatorX.target += dx;
				state.indicatorY.value += dy; state.indicatorY.start += dy; state.indicatorY.target += dy;
				if (sameAnchor) { state.indicatorX.target = nextX; state.indicatorY.target = nextY; }
				else { state.indicatorX.Target(nextX); state.indicatorY.Target(nextY); }
			}
			state.indicatorItemId = indicatorItemId; state.indicatorWindowId = indicatorWindow->ID;
			state.indicatorAnchorX = nextX; state.indicatorAnchorY = nextY;
			state.indicatorWindowX = (indicatorWindow->Pos.x - indicatorWindow->Scroll.x - origin.x) / scale;
			state.indicatorWindowY = (indicatorWindow->Pos.y - indicatorWindow->Scroll.y - origin.y) / scale;
			if (!state.animationsEnabled) { state.indicatorX.Reset(nextX); state.indicatorY.Reset(nextY); }
			// 被裁掉时仍保留锚点与进度，再次进入可见区域不重新起步。
			if (indicatorVisible)
			{
				indicatorList->PushClipRect(indicatorClip.Min, indicatorClip.Max, true);
				const float x = origin.x + Pixels(state.indicatorX.value), y = origin.y + Pixels(state.indicatorY.value);
				const float radius = Pixels(1.5F);
				// PathRect会把窄条圆角减一像素，直接用半宽圆弧保留完整圆头。
				indicatorList->PathArcTo({ x + radius, y - Pixels(8.0F) + radius }, radius, IM_PI, IM_PI * 2.0F, 8);
				indicatorList->PathArcTo({ x + radius, y + Pixels(8.0F) - radius }, radius, 0.0F, IM_PI, 8);
				indicatorList->PathFillConvex(ImFluent::GetColorU32(ImFluentCol_AccentFillDefault));
				indicatorList->PopClipRect();
			}
		}

		// 浮层与回焦都围绕当前活动分组；无子页页面不会成为活动分组。
		const PageId activePage = NavigationGroupPage(state.activeGroup);
		auto& activeGroup = state.groups[static_cast<size_t>(state.activeGroup)];
		const auto activeChildren = NavigationChildren(activePage);
		const bool anchorVisible = parentWindow && activeGroup.parentBounds.bottom > parentWindow->ClipRect.Min.y
			&& activeGroup.parentBounds.top < parentWindow->ClipRect.Max.y;
		if (!anchorVisible || state.Expanded()) state.CloseFlyout();
		// 模态浮层只用于输入屏障，透明遮罩不改变正文颜色；淡出完成后释放屏障并回焦父项。
		ImGui::PushID("##settings-navigation-flyout-owner");
		const char* popupId = "##settings-group-flyout";
		if (state.flyoutOpen && !ImGui::IsPopupOpen(popupId)) ImGui::OpenPopup(popupId);
		if (ImGui::IsPopupOpen(popupId))
		{
			const ImVec2 origin = ImGui::GetWindowPos();
			const LayoutRect client{ origin.x, origin.y + Pixels(TitleBarHeightDip),
				origin.x + Pixels(geometry.content.right), origin.y + Pixels(geometry.content.bottom) };
			const auto bounds = ResolveNavigationFlyoutGeometry(activeGroup.parentBounds, client, scale, activeChildren.size(),
				state.openPaneWidth);
			const float phase = state.animationsInitialized ? state.flyoutReveal.value : 1.0F;
			const float shift = Pixels(8.0F) * (1.0F - phase);
			const float y = std::clamp(bounds.top + (bounds.top >= activeGroup.parentBounds.bottom ? shift : -shift),
				client.top + Pixels(8.0F), (std::max)(client.top + Pixels(8.0F), client.bottom - Pixels(8.0F) - bounds.Height()));
			ImGui::SetNextWindowPos({ bounds.left, y });
			ImGui::SetNextWindowSize({ bounds.Width(), bounds.Height() });
			ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { Pixels(8.0F), Pixels(8.0F) });
			ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, Pixels(8.0F));
			ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, Pixels(1.0F));
			ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, { 0.0F, Pixels(RowGap) });
			ImGui::PushStyleColor(ImGuiCol_PopupBg, PaletteForTheme(IsDarkMode()).cardSecondary);
			ImGui::PushStyleColor(ImGuiCol_Border, Stroke);
			ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, IM_COL32(0, 0, 0, 0));
			const auto popupFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings;
			if (BeginScrollPopupModal(popupId, popupFlags))
			{
				auto* popupWindow = ImGui::GetCurrentWindow();
				state.flyoutWindowId = popupWindow->ID;
				state.flyoutBounds = { popupWindow->Pos.x, popupWindow->Pos.y,
					popupWindow->Pos.x + popupWindow->Size.x, popupWindow->Pos.y + popupWindow->Size.y };
				const ImVec2 mouse = ImGui::GetIO().MousePos;
				if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !state.flyoutBounds.Contains(mouse.x, mouse.y))
				{
					if (!state.flyoutOpen && activeGroup.parentBounds.Contains(mouse.x, mouse.y))
					{ state.flyoutOpen = true; state.restoreParentFocus = false; }
					else state.CloseFlyout();
					state.mouseReleaseBarrier = true;
				}
				if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false))
				{
					ImGui::NavMoveRequestCancel(); state.CloseFlyout();
				}
				ImGui::BeginDisabled(!state.flyoutOpen);
				for (size_t index = 0; index < activeChildren.size(); ++index)
				{
					ImGui::PushID(static_cast<int>(index));
					const bool isSelected = !detailPage && selected.page == activePage && selected.section == activeChildren[index].section;
					if (ImFluent::NavItemEx("##group-child", IA(activeChildren[index].labelKey).c_str(), isSelected, activeChildren[index].glyph, false))
						navigate({ activePage, activeChildren[index].section });
					AllowContentDrag();
					activeGroup.flyoutChildBounds[index] = ItemBounds();
					if (isSelected) ImGui::SetItemDefaultFocus();
					ImGui::PopID();
				}
				ImGui::EndDisabled();
				FadeVertices(popupWindow->DrawList, 0, phase);
				if (!state.flyoutOpen && (!state.animationsEnabled || state.flyoutReveal.value <= 0.001F))
				{
					ImGui::CloseCurrentPopup(); state.flyoutReveal.Reset(0.0F);
					FocusParent(parentWindow, activeGroup); state.restoreParentFocus = false;
				}
				ImGui::EndPopup();
			}
			ImGui::PopStyleColor(3); ImGui::PopStyleVar(4);
		}
		else state.flyoutBounds = {};
		ImGui::PopID();
		return result;
	}

	int RenderNavigationPane(const ShellGeometry& geometry, NavigationState& state, int selectedPage)
	{
		const auto action = RenderNavigationPane(geometry, state, DestinationForPage(selectedPage));
		switch (action.kind)
		{
		case NavigationActionKind::Navigate:
			return static_cast<int>(action.destination.page);
		case NavigationActionKind::Community: return -2;
		case NavigationActionKind::Restart: return -3;
		case NavigationActionKind::Exit: return -4;
		default: return -1;
		}
	}
}

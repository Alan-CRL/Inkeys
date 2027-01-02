module;

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../../../IdtMain.h"
#include "../../../IdtState.h"
#include "../../../IdtI18n.h"
#include "../../../IdtI18nKeys.g.h"
#include "../../Drawing/Draw3/Draw3.Product.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>

module Inkeys.UI.Bar;
import :Main;
import :Layout;
import :Theme;
import Inkeys.Other.Config;
import Inkeys.Plugin.Policy;
import Inkeys.UI.Bar.PanelLayoutModel;
import Inkeys.UI.PageControl;
import Inkeys.UI.UI3.Animation;

using namespace Inkeys::UI::UI3;
using namespace Inkeys::UI::Bar;

// 插件界面服务（inkeys.ui、inkeys.state）的界面一侧：列出按钮、采样状态并发布到状态中心。
// 执行点击在交互会话里（Bar.Interaction.cpp 的 RunPluginActions），移动主栏在渲染循环里（Bar.RenderLoop.cpp）。
// 全部在交互线程上运行，只读界面状态，不触发重画。
namespace Inkeys::UI::Bar
{
	namespace Plugin = Inkeys::Plugin;

	void AddPluginElement(Plugin::UiElementSet& set, std::string_view list, std::string_view key, std::wstring name,
		bool visible, bool enabled, bool selected, std::uint32_t extra)
	{
		Plugin::UiElement element;
		element.list = std::string(list);
		element.id = element.list + "/" + std::string(key);
		element.name = std::move(name);
		element.flags = extra | (visible ? Plugin::UiElementVisible : 0) | (enabled ? Plugin::UiElementEnabled : 0)
			| (selected ? Plugin::UiElementSelected : 0);
		set.elements.push_back(std::move(element));
	}

	bool PluginUiUsable(bool whiteboard) noexcept
	{
		const auto scene = GetWorkspaceSceneSnapshot();
		if (scene.pending || ::WhiteboardSwitching()) return false;
		// 白板最小化时使用的是桌面主栏。
		return whiteboard == (scene.committed == WorkspaceScene::Whiteboard && !scene.committedMinimized);
	}

	namespace
	{
		// 布局里的按钮用组件 ID；运行时才插入的几个按钮没有组件 ID，这里给固定的。
		std::string PluginButtonId(const BarButtonClass& button)
		{
			switch (button.preset.load())
			{
			case BarButtonPresetEnum::More: return Inkeys::Plugin::BarElementMore;
			case BarButtonPresetEnum::Pierce: return Inkeys::Plugin::BarElementClickThrough;
			case BarButtonPresetEnum::CanvasDebug: return Inkeys::Plugin::BarElementCanvasDebug;
			default: return button.id;
			}
		}

		// 按钮文字为了排版可能含换行，给插件的名称合成一行。
		std::wstring SingleLine(std::wstring text)
		{
			std::replace(text.begin(), text.end(), L'\n', L' ');
			return text;
		}

		void AppendDrawElements(BarUISetClass& owner, const StateModeClass& state, bool usable, Plugin::UiElementSet& set)
		{
			const auto& bar = owner.barState;
			const auto& attribute = bar.drawAttributeBar;
			const auto& t = I18nKey.UI.Bar.DrawAttributes;
			const bool pen = state.StateModeSelect == StateModeSelectEnum::IdtPen && !IsCanvasDebugVisualActive();
			const bool open = bar.drawAttribute && pen && !bar.fold;
			const bool enabled = usable && pen;
			if (open) set.openPanels |= Plugin::UiPanelDraw;
			const auto committed = owner.barButtonSet.ReadPanelLayout();
			const auto& layout = committed ? *committed : Inkeys::config.GetPanelLayout();

			const COLORREF color = GetPenColor(state) & 0x00FFFFFF;
			const bool drawPicker = attribute.colorPickerOpen && !attribute.colorPickerForGeometry;
			const auto& keys = DrawColorKeys();
			for (const auto& key : layout[PanelListId::DrawColors])
			{
				const auto index = static_cast<std::size_t>(std::find(keys.begin(), keys.end(), key) - keys.begin());
				if (index + 1 < keys.size())
					AddPluginElement(set, "draw.colors", key, {}, open, enabled,
						color == (GetPresetColor(static_cast<BarThemePresetColorEnum>(index)) & 0x00FFFFFF));
				// 自定义颜色只用来展开取色器，要求面板已经展开。
				else AddPluginElement(set, "draw.colors", key, {}, open, enabled && open, !IsBarPresetColor(color) || (open && drawPicker));
			}

			const auto mode = state.Pen.ModeSelect;
			for (const auto& key : layout[PanelListId::DrawPenTypes])
			{
				if (key == "Brush") AddPluginElement(set, "draw.pens", key, IW(t.BrushLabel), open, false); // 还没有实现
				else if (key == "Laser") AddPluginElement(set, "draw.pens", key, IW(t.LaserLabel), open, enabled, pen && state.laserActive);
				else if (key == "Highlighter") AddPluginElement(set, "draw.pens", key, IW(t.HighlighterLabel), open, enabled,
					pen && !state.laserActive && mode == PenModeSelectEnum::IdtPenHighlighter1);
				else if (key == "HardPen") AddPluginElement(set, "draw.pens", key, IW(t.HardPenLabel), open, enabled,
					pen && !state.laserActive && mode == PenModeSelectEnum::IdtPenHardPen);
				else if (key == "SoftPen") AddPluginElement(set, "draw.pens", key, IW(t.SoftPenLabel), open, enabled,
					pen && !state.laserActive && mode == PenModeSelectEnum::IdtPenSoftPen);
			}
			const bool penMenu = open && !state.laserActive && PenModeSupportsAnnotationLine(mode);
			const bool penMenuOpen = penMenu && attribute.penTypeMenuOpen;
			AddPluginElement(set, "draw.penMenu", "Open", {}, penMenu, enabled && penMenu, penMenuOpen);
			AddPluginElement(set, "draw.penMenu", "FreeLine", IW(t.FreeLineLabel), penMenuOpen, enabled && penMenuOpen, penMenuOpen);

			const bool laser = IsLaserThicknessPresetMode(state);
			const bool presets = laser || PenModeUsesThicknessPresets(mode, state);
			const auto list = laser ? PanelListId::DrawThicknessLaser
				: mode == PenModeSelectEnum::IdtPenHighlighter1 ? PanelListId::DrawThicknessHighlighter : PanelListId::DrawThicknessBrush;
			for (const auto& key : layout[list])
			{
				const int index = key == "Fine" ? 0 : key == "Medium" ? 1 : key == "Coarse" ? 2 : -1;
				if (index >= 0) AddPluginElement(set, "draw.thickness", key, {}, open && presets, enabled && presets,
					presets && IsBarThicknessPresetSelected(mode, static_cast<std::size_t>(index), owner.barStyle.dpiZoom, state));
				// 调节入口只用来展开滑块，要求面板已经展开。
				else AddPluginElement(set, "draw.thickness", key, {}, open && presets, enabled && open && presets,
					attribute.thicknessViewMode != ThicknessViewMode::Preview);
			}
		}

		void AppendColorPickerElements(BarUISetClass& owner, const StateModeClass& state, bool usable, Plugin::UiElementSet& set)
		{
			const auto& bar = owner.barState;
			const bool available = !bar.fold && (bar.drawAttributeBar.colorPickerForGeometry
				? state.StateModeSelect == StateModeSelectEnum::IdtShape && bar.geometryAttribute
				: state.StateModeSelect == StateModeSelectEnum::IdtPen && bar.drawAttribute);
			const bool open = available && bar.drawAttributeBar.colorPickerOpen;
			if (open) set.openPanels |= Plugin::UiPanelColorPicker;
			AddPluginElement(set, "picker", "Tone", {}, open, usable && open);
			AddPluginElement(set, "picker", "Close", {}, open, usable && open);
		}

		// 放映翻页。四个翻页窗口是同一组按钮，只列一次；归在桌面环境。
		void AppendPresentationPager(bool usable, Plugin::UiElementSet& set)
		{
			const auto buttons = Inkeys::UI::PageControl::ReadPresentationButtons();
			AddPluginElement(set, "pager.presentation", "Previous", {}, buttons.visible, usable && buttons.previous);
			AddPluginElement(set, "pager.presentation", "Page", {}, buttons.visible, usable && buttons.page);
			AddPluginElement(set, "pager.presentation", "Next", {}, buttons.visible, usable && buttons.next);
		}
	}
}

Inkeys::Plugin::UiElementSet BarUISetClass::PluginElements()
{
	namespace Plugin = Inkeys::Plugin;
	Plugin::UiElementSet set;
	const bool whiteboard = policy.TrimForWhiteboard();
	const bool usable = policy.actionsLive && PluginUiUsable(whiteboard);
	const auto state = GetBarWorkspaceStateModeSnapshot(whiteboard);
	const bool fold = barState.fold;

	if (policy.showMainButton)
	{
		Plugin::UiElement main;
		main.id = Plugin::BarElementMain;
		main.list = "bar";
		main.flags = Plugin::UiElementVisible | Plugin::UiElementFixed | (usable ? Plugin::UiElementEnabled : 0);
		set.elements.push_back(std::move(main));
	}

	// 主栏与“更多”。同一组件可以放多份，行为相同，只列第一份。
	std::unordered_set<std::string> listed;
	const auto addButton = [&](const std::shared_ptr<BarButtonClass>& button, const char* list, bool listVisible)
	{
		if (!button || button->preset.load() == BarButtonPresetEnum::Divider) return;
		Plugin::UiElement element;
		element.id = PluginButtonId(*button);
		if (element.id.empty() || element.id == Inkeys::BarButtonId::UserDivider || !listed.insert(element.id).second) return;
		element.list = list;
		element.name = SingleLine(button->name.content.GetTar());
		if (element.name.empty()) element.name = barButtonSet.PluginComponentTitle(element.id);
		const bool visible = button->IsVisible();
		const auto widget = button->state ? button->state->state.load() : WidgetState::Disable;
		if (visible && listVisible) element.flags |= Plugin::UiElementVisible;
		// 因场景或设置而隐藏的按钮不能点；主栏收起、“更多”没展开不算隐藏。
		if (usable && visible && widget != WidgetState::Disable) element.flags |= Plugin::UiElementEnabled;
		if (widget == WidgetState::Selected) element.flags |= Plugin::UiElementSelected;
		BarButtonRegistrationClass registration;
		if (!barButtonSet.TryGetRegistration(element.id, registration) || registration.zone != BarButtonLayoutZoneEnum::Extension)
			element.flags |= Plugin::UiElementFixed;
		set.elements.push_back(std::move(element));
	};
	const bool moreOpen = barState.moreExpanded && !fold;
	if (moreOpen) set.openPanels |= Plugin::UiPanelMore;
	for (const auto& button : barButtonSet.buttonList.Snapshot()) addButton(button, "bar", !fold);
	const auto more = barButtonSet.GetMoreButtonSnapshot();
	for (const auto& button : more.explicitMore) addButton(button, "more", moreOpen);
	for (const auto& button : more.forcedOverflow) addButton(button, "more", moreOpen);
	AddPluginElement(set, "more", "Close", {}, moreOpen, usable && moreOpen);

	AppendDrawElements(*this, state, usable, set);
	const bool tools = !IsCanvasDebugVisualActive();
	geometryAttribute.AppendPluginElements(*this, state, tools && state.StateModeSelect == StateModeSelectEnum::IdtShape, usable, set);
	AppendColorPickerElements(*this, state, usable, set);
	eraserAttribute.AppendPluginElements(*this, tools && state.StateModeSelect == StateModeSelectEnum::IdtEraser, usable, set);

	// 撤回浮窗只有一个按钮，按下时是撤回还是重做随当前状态而定。
	{
		const auto view = RecallChromeView();
		const bool open = view.popupOpen && !fold;
		if (open) set.openPanels |= Plugin::UiPanelRecall;
		const auto& t = I18nKey.UI.Bar.MainButtons;
		AddPluginElement(set, "recall", "Undo", IW(t.UndoLabel), open && !view.popupShowsRedo, usable && open && !view.popupShowsRedo && view.undoEnabled);
		AddPluginElement(set, "recall", "Redo", IW(t.RedoLabel), open && view.popupShowsRedo, usable && open && view.popupShowsRedo && view.redoEnabled);
	}
	if (!whiteboard) AppendPresentationPager(usable, set);
	return set;
}

namespace Inkeys::UI::Bar
{
	namespace
	{
		std::uint32_t ToArgb(COLORREF color) noexcept
		{
			return 0xFF000000u | static_cast<std::uint32_t>(GetRValue(color)) << 16 | static_cast<std::uint32_t>(GetGValue(color)) << 8
				| static_cast<std::uint32_t>(GetBValue(color));
		}

		Plugin::UiToolState SampleTool(const StateModeClass& state)
		{
			Plugin::UiToolState tool;
			bool width = false, color = false;
			switch (state.StateModeSelect)
			{
			case StateModeSelectEnum::IdtPen:
				width = color = true;
				tool.tool = state.laserActive ? Plugin::UiTool::Laser
					: state.Pen.ModeSelect == PenModeSelectEnum::IdtPenHighlighter1 ? Plugin::UiTool::Highlighter
					: state.Pen.ModeSelect == PenModeSelectEnum::IdtPenHardPen ? Plugin::UiTool::HardPen : Plugin::UiTool::SoftPen;
				break;
			case StateModeSelectEnum::IdtShape: width = color = true; tool.tool = Plugin::UiTool::Shape; break;
			case StateModeSelectEnum::IdtEraser: tool.tool = Plugin::UiTool::Eraser; break;
			case StateModeSelectEnum::IdtClickThrough: tool.tool = Plugin::UiTool::ClickThrough; break;
			default: tool.tool = Plugin::UiTool::Selection; break;
			}
			if (color) tool.color = ToArgb(GetPenColor(state));
			if (width) tool.widthDip = GetPenWidthMetrics(state).resolvedWidthDip;
			return tool;
		}

		Plugin::UiRect ToRect(const RECT& rect) noexcept { return { rect.left, rect.top, rect.right, rect.bottom }; }

		// 采样状态，只由交互线程使用。
		struct Sampler
		{
			using Time = std::chrono::steady_clock::time_point;
			static constexpr auto Interval = std::chrono::milliseconds(40);   // 连续变化时的采样间隔
			static constexpr auto SettleCheck = std::chrono::milliseconds(120); // 主栏位置两次相同才算停稳
			static constexpr auto Reconcile = std::chrono::milliseconds(1000); // 没有变化标记时的兜底核对
			std::uint64_t observed = 0;
			Time last{}, next{};
			std::optional<Plugin::UiBarState> moving; // 上一次看到、还没停稳的位置
			Time movingSince{};
		};
		Sampler sampler;

		// 主栏位置：按已经显示出来的画面取。拖动、动画期间返回空，停稳后才给出。
		std::optional<Plugin::UiBarState> SampleBar(BarUISetClass& desktop, Sampler::Time now, bool& settling)
		{
			const auto presented = desktop.BottomDockPresentedSnapshot();
			settling = false;
			if (!presented.serial) return std::nullopt; // 还没有显示过
			Plugin::UiBarState bar;
			bar.folded = desktop.barState.fold;
			bar.placement = presented.mode != BarBottomDockMode::BottomDocked ? Plugin::UiBarPlacement::Floating
				: presented.centerMode == BarBottomDockCenterMode::Centered ? Plugin::UiBarPlacement::BottomCentered : Plugin::UiBarPlacement::BottomDocked;
			bar.x = static_cast<std::int32_t>(std::lround(presented.mainCenterScreenX));
			bar.y = static_cast<std::int32_t>(std::lround(presented.mainCenterScreenY));
			bar.monitor = ToRect(presented.monitorBounds);
			const bool busy = presented.dragActive || presented.phase != BarBottomDockPhase::Stable || presented.centerPhase != BarBottomDockPhase::Stable;
			if (busy || sampler.moving != bar)
			{
				sampler.moving = bar;
				sampler.movingSince = now;
				settling = true;
				return std::nullopt;
			}
			if (now - sampler.movingSince < Sampler::SettleCheck) { settling = true; return std::nullopt; }
			return bar;
		}
	}

	// 白板最小化后，已提交的工作区就是桌面或放映，白板只留一个最小化标记。
	Plugin::UiSceneState ResolvePluginScene(const WorkspaceSceneSnapshot& scene, bool presentation, bool switching) noexcept
	{
		const bool whiteboard = scene.committed == WorkspaceScene::Whiteboard && !scene.committedMinimized;
		return { whiteboard ? Plugin::UiScene::Whiteboard : presentation ? Plugin::UiScene::Presentation : Plugin::UiScene::Desktop,
			scene.pending || switching, scene.committedMinimized };
	}

	std::chrono::steady_clock::time_point SamplePluginUi(BarUISetClass& desktop, BarUISetClass* whiteboard,
		std::chrono::steady_clock::time_point now)
	{
		auto& center = Plugin::GlobalUiCenter();
		if (!center.Active()) return std::chrono::steady_clock::time_point::max();
		const auto dirty = center.DirtyRevision();
		const auto due = dirty != sampler.observed ? sampler.last + Sampler::Interval : sampler.next;
		if (now < due) return due;
		sampler.observed = dirty;
		sampler.last = now;

		Plugin::UiSample sample;
		sample.scene = ResolvePluginScene(GetWorkspaceSceneSnapshot(), PptPresentationActive(), ::WhiteboardSwitching());
		const bool boardActive = sample.scene.scene == Plugin::UiScene::Whiteboard;
		sample.tool = SampleTool(GetBarWorkspaceStateModeSnapshot(boardActive));
		const auto pages = Inkeys::UI::PageControl::ReadPresentationButtons();
		sample.presentation = { pages.active, pages.endPage, pages.currentPage, pages.totalPage };
		bool settling = false;
		sample.bar = SampleBar(desktop, now, settling);
		auto& style = boardActive && whiteboard ? whiteboard->barStyle : desktop.barStyle;
		sample.appearance.dark = desktop.barStyle.requestedDarkStyle.load(std::memory_order_acquire);
		sample.appearance.animations = static_cast<bool>(UiAnimationEnabled);
		sample.appearance.scale = static_cast<double>(style.zoom);
		sample.appearance.language = I18n::locale().code;
		sample.desktop = desktop.PluginElements();
		if (whiteboard) sample.whiteboard = whiteboard->PluginElements();
		(void)center.Publish(std::move(sample));
		return sampler.next = now + (settling ? Sampler::SettleCheck : Sampler::Reconcile);
	}
}

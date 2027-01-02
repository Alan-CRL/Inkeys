#pragma once

#include "Setting.Design.h"
#include "Setting.Motion.h"
#include "Setting.Theme.h"
#include "Setting.Typography.h"
#include "imfluent/imfluent.h"
#include <functional>
#include <initializer_list>
#include <span>
#include <string>
#include <vector>

struct ImGuiWindow;

namespace Inkeys::UI::Setting::Design
{
	// 入场完整准备帧可固定到 native 终态条宽；当前帧嵌套 child 同步，普通页面仍保留出现/消失动效。
	bool BeginScrollChild(const char* id, const ImVec2& size, ImGuiChildFlags childFlags = 0, ImGuiWindowFlags flags = 0, bool resetToTop = false, bool settleScrollbarLayout = false, bool stableBodyLayout = false, float visualAlpha = 1.0F, PageMotionState* motion = nullptr);
	bool BeginScrollPopupModal(const char* id, ImGuiWindowFlags flags);

	// 主题语义色集中在同一张表；页面只选择角色，不自行判断明暗。
	struct Palette
	{
		ImU32 appBase, pageSurface, card, cardSecondary, stroke;
		ImU32 textPrimary, textSecondary, textDisabled, accent, criticalText;
		ImU32 subtleHover, subtlePressed, rowHover, rowPressed, selection;
		ImU32 scrollbar, scrollbarHovered, scrollbarActive;
		ImU32 notice[ImFluentInfoSeverity_Critical + 1];
		ImU32 heroFill, heroStroke, heroEyebrow, heroDescription, heroMint, heroLavender;
		ImU32 artCool, artWarm, artStroke, artRule, artAxis, artWarmInk;
		ImU32 artPenSelection, artOrange, artGreen;
		ImU32 featureTint[3], featureInk[3], avatarFill;
		// 性能看板档位：[0] 无数据（底色运行时用 card）、[1] 充裕、[2] 适中、[3] 偏紧、[4] 超载。
		ImU32 performanceFill[5], performanceAccent[5];
	};

	[[nodiscard]] const Palette& PaletteForTheme(bool darkMode) noexcept;
	[[nodiscard]] const Palette& GetPalette() noexcept;
	[[nodiscard]] bool IsDarkMode() noexcept;

	// 别名绑定同一份稳定存储，既有行 API 的默认参数也会读取当前主题。
	extern const ImU32& AppBase;
	extern const ImU32& PageSurface;
	extern const ImU32& Card;
	extern const ImU32& Stroke;
	extern const ImU32& TextPrimary;
	extern const ImU32& TextSecondary;
	extern const ImU32& Accent;

	float Pixels(float dip);
	float TextHeight(const char* text, float widthPixels,
		ImFluentTextStyle style = ImFluentTextStyle_Body);
	float TextWidth(const char* text, ImFluentTextStyle style = ImFluentTextStyle_Body);
	void TextAt(const char* text, ImVec2 position, float widthPixels,
		ImFluentTextStyle style = ImFluentTextStyle_Body, ImU32 color = TextPrimary);
	void Text(const char* text, ImFluentTextStyle style = ImFluentTextStyle_Body,
		ImU32 color = TextPrimary);
	// 轻量注意事项，与说明同字号；蓝色信息图标及正常前景色文字自动换行。
	void InfoText(const char* text, ImFluentTextStyle style = ImFluentTextStyle_Caption);
	void PageHeader(const char* title, const char* description = nullptr);
	// 说明文字后同一行跟一个超链接（间隔 8 DIP）；说明为空时链接单独占一行。返回链接是否被点击。
	bool PageHeaderWithLink(const char* title, const char* description, const char* linkLabel);
	void SectionHeader(const char* title);
	void PageContentStart();
	float ControlTextWidth(const char* text);
	float ButtonWidth(const char* label);
	// 由现有会话在帧边界提供时钟和软件动画偏好，不新增计时器或持久化状态。
	void ConfigureRowAnimations(float delta, bool enabled, float rate);

	// 只在目标页实际绘制的这一帧收集布局，避免跨帧保存 ImGui 窗口指针。
	struct RowLocator
	{
		const char* id = nullptr;
		ImGuiWindow* scroll = nullptr;
		bool reveal = false;
		bool found = false;
		// 按布局顺序提供整组 ID，单行仍用 id。范围和计数只在本帧有效。
		std::span<const char* const> group{};
		size_t matched = 0;
		float top = 0.0F, bottom = 0.0F;
		double highlightUntil = 0.0;
	};
	void SetRowLocator(RowLocator* locator);
	void LocateRow(const char* id, const ImVec2& topLeft, const ImVec2& bottomRight);
	struct InlineRowContent
	{
		std::function<float(float)> height; // 可用宽度和返回高度均为物理像素。
		std::function<void(const LayoutRect&)> render;
		const char* visibilityId = nullptr; // 可选：只让内联区复用现有条件显隐，父行保持常驻。
		bool visible = true;
	};
	void SettingRow(const char* id, const char* title, const char* description,
		const char* glyph, float actionWidthDip, float actionHeightDip,
		const std::function<void(const LayoutRect&)>& action,
		ImU32 fill = Card, ImU32 border = Stroke, ImTextureID iconTexture = 0,
		ImU32 iconTint = IM_COL32_WHITE, bool keepDescriptionInline = false, const char* note = nullptr, bool showNoteIcon = true, const InlineRowContent* inlineContent = nullptr,
		bool keepNoteAsInfo = false); // keepNoteAsInfo：无说明时 note 仍以 i 提示显示，不提升为说明文字。
	bool ToggleAction(const LayoutRect& bounds, bool& value);
	bool SliderAction(const LayoutRect& bounds, float& value, float minimum,
		float maximum, bool& active);
	// 数值 + 滑块 + 末尾“重置默认”图标按钮；format 为空时按百分比显示。
	// 返回滑块是否改变；点击重置只置位 reset，由调用方写回默认值。行宽需比普通滑块多留 44 DIP。
	inline constexpr float SliderResetExtraWidthDip = 44.0F;
	bool SliderResetAction(const LayoutRect& bounds, float& value, float minimum,
		float maximum, bool& active, bool& reset, const char* resetTooltip,
		const char* format = nullptr);

	// 控件字体和自然宽度集中在此；size 是物理像素，行测量参数是 DIP。
	bool Button(const char* label, const ImVec2& size = ImVec2(0, 0));
	// 信息块下方的标准复制按钮；复制完整文本，下一项回到原左边缘。
	bool CopyButton(const char* id, const char* label, const char* text);
	bool AccentButton(const char* label, const ImVec2& size = ImVec2(0, 0));
	bool AccentNavigationItem(const char* id, const char* label, bool selected,
		const char* glyph, bool compact);
	bool CaptionNavigationButton(const char* id, const char* label, bool selected,
		const ImVec2& size);
	bool HyperlinkButton(const char* label);
	bool CopyHyperlink(const char* id, const char* label, const char* value);
	bool IconButton(const char* id, const char* glyph, const ImVec2& size = ImVec2(0, 0));
	bool ToggleButton(const char* label, bool* value, const ImVec2& size = ImVec2(0, 0));
	bool Checkbox(const char* label, bool* value);
	bool RadioButton(const char* label, int* value, int selectedValue);
	bool RadioButton(const char* label, bool selected);
	bool ToggleSwitch(const char* label, bool* value, const char* onText = "", const char* offText = "");
	// 仅显式传入的动画弹层使用此状态；上下避让共用布局，不保存窗口、绘制列表或字体指针。
	struct BelowComboMotion
	{
		NavigationTween reveal;
		std::uintptr_t context = 0;
		std::uint64_t revision = 0, atlas = 0;
		ImGuiID popup = 0;
		int frame = -1, selected = 0;
		float scale = 0.0F, scroll = 0.0F;
		ImVec2 position{}, size{};
		std::vector<std::string> items;
	};
	bool ComboBox(const char* label, int* value, const std::vector<std::string>& items,
		BelowComboMotion* motion = nullptr, std::uint64_t revision = 0, int disabledItem = -1);
	bool ComboBox(const char* label, int* value, const char* const items[], int count, ImGuiComboFlags flags = 0,
		BelowComboMotion* motion = nullptr, std::uint64_t revision = 0, int disabledItem = -1);
	bool Slider(const char* label, float* value, float minimum, float maximum,
		const char* format = "%.2f", ImGuiSliderFlags flags = 0);
	bool SliderInt(const char* label, int* value, int minimum, int maximum,
		const char* format = "%d", ImGuiSliderFlags flags = 0);
	bool NumberBox(const char* label, double* value, double step = 1.0,
		double fastStep = 10.0, const char* format = "%.3f", ImGuiInputTextFlags flags = 0);
	bool TextBox(const char* label, std::string& value, const char* hint = nullptr,
		ImGuiInputTextFlags flags = 0);
	bool TextBox(const char* label, char* value, size_t capacity, const char* hint = nullptr,
		ImGuiInputTextFlags flags = 0);
	bool BeginCard(const char* id, const ImVec2& size = ImVec2(0, 0),
		ImFluentCardStyle style = ImFluentCardStyle_Filled);
	void EndCard();
	// 占满内容区宽度的 Filled 卡片，卡片内一段正文自动换行（不带图标）。text 为空时什么也不画。插件详情页的介绍用它。
	void TextCard(const char* id, const char* text);
	struct CheckboxSpec
	{
		std::string label;
		bool* value;
		bool* changed;
	};
	void CheckboxGroup(const char* id, const char* title, const char* glyph,
		std::span<const CheckboxSpec> items);
	inline void CheckboxGroup(const char* id, const char* title, const char* glyph, std::initializer_list<CheckboxSpec> items)
	{
		CheckboxGroup(id, title, glyph, std::span<const CheckboxSpec>(items.begin(), items.size()));
	}
	void Details(const char* id, const char* title, const char* description);
	void Details(const char* id, const char* title, const std::function<void()>& content);
	void SetStateLabels(const char* onText, const char* offText);
	void SetCopyLabels(const char* prompt, const char* copied);
	bool ToggleRow(const char* id, const char* title, const char* description,
		const char* glyph, bool& value, const char* note = nullptr, const InlineRowContent* inlineContent = nullptr, bool keepNoteAsInfo = false);
	// 父行下方“标签 + 右对齐下拉框”内联区；visibilityId 非空时按 visible 复用条件动画收起/展开，
	// 收起期间禁交互、保留选择且不产生事件。返回值引用的参数须存活到对应行提交结束。
	InlineRowContent InlineCombo(const char* id, const char* label, int& value,
		const std::vector<std::string>& items, bool& changed, const char* visibilityId = nullptr, bool visible = true);
	// 两个下拉行纵向排在同一个内联块里，只保留控件间距。
	InlineRowContent InlineCombos(InlineRowContent upper, InlineRowContent lower);
	// 父行下方的一组复选框内联区（宽度足够时两列）；visibilityId 非空时随 visible 用条件动画展开/收起。
	// 每项的 value/changed 指针须存活到对应行提交结束；收起期间不产生事件。
	InlineRowContent InlineCheckboxes(const char* id, std::vector<CheckboxSpec> items,
		const char* visibilityId = nullptr, bool visible = true);
	// 把两块内联区上下叠放，中间画一条分割线；显隐动画由这里的 visibilityId 统一控制，
	// 收起期间整块禁交互。upper 不要再传 visibilityId；整块无 visibilityId 时，lower 可传
	// visibilityId/visible 让“分割线 + 下半块”单独收起，上半块常驻；该 visibilityId 在当前页内须唯一（动画进度按它索引）。
	InlineRowContent InlineStack(InlineRowContent upper, InlineRowContent lower,
		const char* visibilityId = nullptr, bool visible = true);
	// 父行下方“标题 + 说明 + i 提示 + 右侧开关”内联项，开关与状态文字同 ToggleRow；
	// visibilityId 非空时随 visible 条件收起。返回值引用的参数须存活到对应行提交结束。
	InlineRowContent InlineToggle(const char* id, const char* title, const char* description, const char* note,
		bool& value, bool& changed, const char* visibilityId = nullptr, bool visible = true);
	// 内联区里的一段蓝色 i 提示（与 InfoText 同样式），常驻显示。返回值引用的文字须存活到对应行提交结束。
	InlineRowContent InlineInfo(const char* text);
	// 并联卡片：count 行完整设置行（SettingRow 及 ComboRow/ToggleRow 等）上下叠放在同一张卡片里，
	// 行间 1 物理像素横向分割线，组内不留行间距，整组作为一个页面入场块。须成对调用且恰好提交 count 行，不嵌套。
	void BeginRowGroup(const char* id, int count);
	void EndRowGroup();
	struct PreviewSelectorItem
	{
		std::string label;
		std::function<void(const LayoutRect&)> preview; // 物理像素区域；调用方提供并缓存预览。
	};
	struct PreviewSelectorGroup
	{
		std::vector<PreviewSelectorItem> items;
		int* selectedIndex = nullptr;
		bool* changed = nullptr;
		bool separatorBefore = false;
	};
	// 每组独立选中索引；72 DIP 按钮与真实标签测高共同换行，可复用“跟随默认”等自定义项。
	InlineRowContent InlinePreviewSelector(const char* id, std::vector<PreviewSelectorGroup> groups);
	bool ComboRow(const char* id, const char* title, const char* description,
		const char* glyph, int& value, const std::vector<std::string>& items, const char* note = nullptr, bool showNoteIcon = true,
		bool keepNoteAsInfo = false, int disabledItem = -1, const InlineRowContent* inlineContent = nullptr);
	// 与 ComboRow 相同，但在下拉框左侧预留一块预览区；preview 收到该区域的物理像素矩形。
	bool ComboPreviewRow(const char* id, const char* title, const char* description,
		const char* glyph, int& value, const std::vector<std::string>& items,
		const std::function<void(const LayoutRect&)>& preview, const char* note = nullptr);
	bool SliderRow(const char* id, const char* title, const char* description,
		const char* glyph, float& value, float minimum, float maximum,
		bool& active, const char* format = "%.2f", const char* note = nullptr);
	bool SliderIntRow(const char* id, const char* title, const char* description,
		const char* glyph, int& value, int minimum, int maximum,
		bool& active, const char* format = "%d", const char* note = nullptr);
	// 整行输入控件：右侧是输入框，布局与其他行一致。编辑中的内容由输入框自己持有，回车或失去焦点时才提交：
	// 合法且与原值不同才写回 value 并返回 true，否则 value 保持不变（编辑途中离开页面则放弃这次输入）。
	// 文本：maxLength 是最多可输入的字符数，0 表示不限；粘贴可能超出，调用方拿到提交的内容后自行截断。
	bool TextInputRow(const char* id, const char* title, const char* description,
		const char* glyph, std::string& value, int maxLength = 0, const char* hint = nullptr, const char* note = nullptr);
	// 整数：只接受整串都是整数的输入，提交时收进 [minimum, maximum]。
	bool IntegerInputRow(const char* id, const char* title, const char* description,
		const char* glyph, long long& value, long long minimum, long long maximum, const char* note = nullptr);
	// 数字：输入框带加减按钮（每次 step），提交时收进 [minimum, maximum]；不在编辑时点加减按钮立即提交。
	bool NumberInputRow(const char* id, const char* title, const char* description,
		const char* glyph, double& value, double minimum, double maximum, double step = 1.0,
		const char* format = "%.3f", const char* note = nullptr);
	bool ButtonRow(const char* id, const char* title, const char* description,
		const char* glyph, const char* label, bool accent = false, const char* note = nullptr);
	struct ButtonSpec
	{
		const char* id;
		std::string label;
		bool accent = false;
		bool disabled = false;
	};
	// fill / border 默认是普通卡片；传信息块的底色即可画成“蓝色信息块 + 按钮组”。
	int ButtonGroupRow(const char* id, const char* title, const char* description,
		const char* glyph, std::initializer_list<ButtonSpec> buttons, const char* note = nullptr,
		ImU32 fill = Card, ImU32 border = Stroke);
	bool NavigationRow(const char* id, const char* title, const char* description,
		const char* glyph, ImTextureID iconTexture = 0, ImU32 iconTint = IM_COL32_WHITE, const char* note = nullptr);
	// 一行文字标签，选中项下方画强调色短下划线；一行放不下时换行。返回是否切换。
	bool TabStrip(const char* id, const std::vector<std::string>& labels, int& selected);
	struct ComponentCardSpec
	{
		const char* title = nullptr;
		const char* description = nullptr;
		const char* glyph = nullptr;
		ImTextureID iconTexture = 0;       // 非空时代替 glyph 画在图标位（32 DIP 见方，纹理按原色绘制）。
		const char* actionGlyph = nullptr; // 为空时不显示右上角操作键。
		const char* actionTooltip = nullptr;
		bool actionEnabled = true;
	};
	// 组件库卡片网格的尺寸（DIP）：最小宽度、固定高度、间距。标题最多两行，说明按剩余高度显示一到两行。
	inline constexpr float ComponentCardMinimumWidth = 260.0F;
	inline constexpr float ComponentCardHeight = 96.0F;
	inline constexpr float ComponentCardGap = 8.0F;
	// 给定卡片物理宽度时，标题与说明可用的文字宽度（物理像素）；页面与多语言排版测试共用。
	float ComponentCardTextWidth(float cardWidth);
	// 组件库“全部”页的矩形卡片；size 为物理像素。返回右上角操作键是否被点击；
	// dragStarted 非空时，按住卡片其他区域开始拖动的那一帧置为 true；holdForTouch / holding 含义同 DragSourceOverlay。
	bool ComponentCard(const char* id, const ComponentCardSpec& spec, const ImVec2& size, bool* dragStarted = nullptr,
		bool holdForTouch = false, bool* holding = nullptr);
	// 触摸/笔按住拖动源等待抓起的时长（秒）。
	inline constexpr float DragSourceTouchHoldSeconds = 0.45F;
	// 在已绘制的卡片/行区域上覆盖一个无形按钮作为拖动源，开始拖动的那一帧返回 true。
	// 默认越过阈值（鼠标 4、触摸/笔 10 DIP）即开始，成为活动项后页面拖动滚动不会接管。
	// holdForTouch：触摸/笔改为按住静止满 DragSourceTouchHoldSeconds 才开始；此前位移越过原生拖动阈值则交给页面拖动滚动。
	// 鼠标不受影响。holding 非空时，等待抓起期间置为 true（手指静止不产生输入，调用方需请求下一帧推进计时）。
	// skip 为 true（操作键正被悬停）时不提交覆盖层，保证操作键可点击。
	bool DragSourceOverlay(const char* id, const ImVec2& min, const ImVec2& max, bool skip,
		bool holdForTouch = false, bool* holding = nullptr);
	bool Notice(const char* id, const char* title, const char* description,
		ImFluentInfoSeverity severity = ImFluentInfoSeverity_Informational,
		const char* actionLabel = nullptr);

	// ---- 状态胶囊（与性能看板同一画法：浅色底、同色文字）----
	enum class ChipTone { Neutral, Accent, Success, Caution, Critical };
	[[nodiscard]] ImU32 ChipColor(ChipTone tone);
	[[nodiscard]] float StatusChipWidth(const char* text);
	// 在 position 处画一个胶囊，返回宽度（物理像素）。
	float DrawStatusChip(ImDrawList* draw, const char* text, ImVec2 position, float height, ChipTone tone);
	// 下一次 SettingRow（及基于它的各种行）在标题同一行的后面画一个状态胶囊，只作用一次。text 为空时不画。
	void SetNextRowTitleChip(const char* text, ChipTone tone);
	// 页头：大标题后同一行跟一个状态胶囊，下面是说明（版本号）。
	void PageHeaderWithChip(const char* title, const char* description, const char* chipText, ChipTone tone);
	// 列表行：标题后可带状态胶囊，右侧是开关（toggle 为空时不画）与跳转箭头。点开关只改开关，点行的其余部分跳转。
	struct ToggleNavigationResult
	{
		bool navigate = false;
		bool toggled = false;
	};
	ToggleNavigationResult ToggleNavigationRow(const char* id, const char* title, const char* description,
		const char* glyph, bool* toggle, const char* chipText = nullptr, ChipTone tone = ChipTone::Neutral,
		ImTextureID iconTexture = 0, ImU32 iconTint = IM_COL32_WHITE);
	// 分割线（1 DIP，DividerStrokeDefault，与侧栏分割线同色）：与上一块的下缘、下一块的上缘各隔 DividerGap。
	// 上一块须按设置行的惯例在底部留 RowGap（各种行、卡片、信息块都是）。gapBelow 为假时下方不留空隙，
	// 用于下面紧接滚动区域的情形（组件页）。
	inline constexpr float DividerGap = 5.0F;
	void Divider(bool gapBelow = true);
	// 水平居中、固定宽度（物理像素，超过可用宽度时取可用宽度）的 Filled 正文卡片与信息块（不带按钮）。
	void CenteredTextCard(const char* id, const char* text, float widthPixels);
	void CenteredNotice(const char* id, const char* title, const char* text, ImFluentInfoSeverity severity, float widthPixels);
	// 水平居中的大图标（size 为 DIP）。
	void CenteredGlyph(const char* glyph, float sizeDip, ImU32 color);
	void ApplyScrollbars();
	// 在渲染线程帧边界调用，不触碰字体、纹理、设备或持久化。
	// highTransparency 只在半透明材质下生效：false 为“透明度标准”，true 为“透明度高”。
	void ApplyPalette(bool darkMode = false, BackdropMode backdrop = BackdropMode::Solid, bool highTransparency = false);
}

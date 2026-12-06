module;

#include "../../../IdtMain.h"
#include "../../../IdtState.h"

#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

export module Inkeys.UI.Bar:Button;

import :UI;
import :State;
import Inkeys.Other.Config;

enum class BarButtonSizeEnum : int
{
	twoTwo, // 2*2 -> 70 * 70（= 两枚 2*1 + 间隙 5，或四枚 1*1）
	twoOne, // 2*1 -> 70 * 32.5（= 两枚 1*1 + 间隙 5）
	oneTwo, // 1*2 -> 10 * 70 仅限分割线（偏窄）
	oneOne // 1*1 -> 32.5 * 32.5（正方形）
};
enum class BarButtonPresetEnum : int
{
	None,
	Divider,

	Select,
	Draw,
	Eraser,
	Geometry,

	Recall,
	Redo,
	Clean,

	Whiteboard,
	Freeze,
	EndShow,

	More,
	Setting,
	Timer,
	Pierce,
	CanvasDebug
};

class BarButtonStateClass
{
public:
	BarButtonStateClass() {}
public:
	IdtAtomic<BarWidgetState> state = BarWidgetState::None;
	IdtAtomic<BarWidgetEmphasize> emph = BarWidgetEmphasize::None;
};

enum class BarButtonHoverStageEnum : int
{
	None,
	Showing,
	Fading,
};

enum class BarButtonIconKindEnum : int
{
	Svg,
	Png,
};

// 按钮角标：相对按钮外框固定，独立显隐动画；默认不挂载，其他按钮不受影响。
class BarButtonBadgeClass
{
public:
	BarUiSVGClass svg;
	// 可见度驱动以角标中心为原点的缩放与旋转；below 为 0 右上、1 右下的换边过渡。
	BarUiValueClass progress = BarUiValueClass(0.0);
	BarUiValueClass below = BarUiValueClass(0.0);
	// 独立旋转角：进场 -45→0，离场 →+45；中途反向从当前角度继续，避免按目标重算产生跳变。
	BarUiValueClass angle = BarUiValueClass(45.0);
	IdtAtomic<bool> shown = false;
	IdtAtomic<bool> belowTarget = false;
	// 所在面板的姿态缩放；主栏为 1。
	IdtAtomic<double> scale = 1.0;
};

class BarButtonClass
{
public:
	BarButtonClass()
		: state(&localState)
	{
		// 按钮背景只承载选中、按下和悬停效果，首次显示前必须保持完全透明。
		button.pct.Initialization(0.0);
	}
	// 拷贝构造函数，深拷贝所有数据成员，mutex新建
	BarButtonClass(const BarButtonClass& other)
		: size(other.size),
		baseSize(other.baseSize),
		baseUserVisible(other.baseUserVisible),
		preset(other.preset),
		id(other.id),
		userVisible(other.userVisible),
		hide(other.hide),
		only(other.only),
		compactMultilineLabel(other.compactMultilineLabel),
		button(other.button),
		hoverStage(other.hoverStage),
		pressScale(other.pressScale),
		name(other.name),
		icon(other.icon),
		pngIcon(other.pngIcon),
		iconKind(other.iconKind),
		clickFunc(other.clickFunc),
		closeMoreAfterAction(other.closeMoreAfterAction),
		badge(other.badge),
		localState(other.localState),
		state(other.state == &other.localState ? &localState : other.state)
	{}

	bool IsVisible() const
	{
		return userVisible.load() && !hide.load();
	}
	// 新增英文长标签使用两行，局部缩小字号，不改变现有按钮网格。
	double LabelFontSize(double standardFontSize) const
	{
		return (preset == BarButtonPresetEnum::Select || preset == BarButtonPresetEnum::Pierce)
			&& (compactMultilineLabel || name.content.GetVal().find(L'\n') != wstring::npos)
			? 9.0 : standardFontSize;
	}
	// 图标和文字只在内容实际变化时启动同一套缩放、淡出与回弹过程。
	bool TransitionContent(const wstring& iconResourceName, const wstring& label, bool immediateLabel = false);

public:
	// 基准元数据由注册/Load更新；运行时有效值只由统一主栏投影提交。
	IdtAtomic<BarButtonSizeEnum> baseSize = BarButtonSizeEnum::twoTwo;
	IdtAtomic<bool> baseUserVisible = true;
	IdtAtomic<BarButtonSizeEnum> size;
	IdtAtomic<BarButtonPresetEnum> preset = BarButtonPresetEnum::None;
	std::string id;
	// 配置显隐与运行时上下文 hide 分离，所有消费方统一读取 IsVisible()。
	IdtAtomic<bool> userVisible = true;
	IdtAtomic<bool> hide = true;
	IdtAtomic<bool> only = true;
	IdtAtomic<bool> compactMultilineLabel = false;

	// 绘制记录
	IdtAtomic<double> lastDrawX = 0.0;
	IdtAtomic<double> lastDrawY = 0.0;

	// 按钮控件
	BarUiShapeClass button;
	// 悬停、按下和选中共用按钮原背景层，避免多层透明色叠加时发生闪变。
	IdtAtomic<BarButtonHoverStageEnum> hoverStage = BarButtonHoverStageEnum::None;
	// 背景、图标和文字共用的绘制倍率，不参与布局及命中区域计算。
	BarUiValueClass pressScale = BarUiValueClass(1.0);
	BarUiWordClass name;
	// SVG 继续承载统一的布局、透明度和动画状态；PNG 仅替换最终绘制载荷。
	BarUiSVGClass icon;
	BarUiPNGClass pngIcon;
	IdtAtomic<BarButtonIconKindEnum> iconKind = BarButtonIconKindEnum::Svg;

	function<void()> clickFunc;
	// 默认动作完成后关闭更多浮层；需要连续操作的按钮可显式保留浮层。
	bool closeMoreAfterAction = true;
	// 可选角标须在按钮发布给渲染线程前挂载，运行期只改其目标值。
	std::optional<BarButtonBadgeClass> badge;

	BarButtonStateClass localState;
	BarButtonStateClass* state = nullptr;
};

enum class BarButtonLayoutZoneEnum : int
	{
		FixedA1,
		Extension,
		FixedA2
	};

	enum class BarButtonRegistrationKindEnum : int
	{
		EntityButton,
		LayoutMarker,
	};

	struct BarButtonRegistrationClass
	{
		std::string id;
		shared_ptr<BarButtonClass> button;
		BarButtonRegistrationKindEnum kind = BarButtonRegistrationKindEnum::EntityButton;
		bool allowMultiple = false;
		BarButtonLayoutZoneEnum zone = BarButtonLayoutZoneEnum::Extension;
		// 注册时写死的默认尺寸/用户显隐；A 区配置不可改 Visible，Size 本轮也纠正回这里。
		BarButtonSizeEnum defaultSize = BarButtonSizeEnum::twoTwo;
		bool defaultUserVisible = true;
		std::string legacyField;
		function<bool()> legacyEnabled;
		wstring categoryName;
		wstring settingsName;
		bool closeMoreAfterAction = true;
	};

	struct BarMoreButtonSnapshotClass
	{
		vector<shared_ptr<BarButtonClass>> forcedOverflow;
		vector<shared_ptr<BarButtonClass>> explicitMore;

		bool HasButtons() const
		{
			return !forcedOverflow.empty() || !explicitMore.empty();
		}
	};

class BarButtonListClass
{
public:
	BarButtonClass* Get(int x)
	{
		shared_lock lock(mt);
		if (x >= 0 && x < list.size()) return list.at(x).get();
		return nullptr;
	}
	// 一次持锁取得强引用快照，帧内不逐按钮重锁，也不暴露替换后的悬空指针。
	[[nodiscard]] vector<shared_ptr<BarButtonClass>> Snapshot() const
	{
		shared_lock lock(mt);
		return list;
	}
	void Replace(vector<shared_ptr<BarButtonClass>> next)
	{
		unique_lock lock(mt);
		list = move(next);
	}

	bool Swap(int x, int y)
	{
		unique_lock lock(mt);
		if (!(x >= 0 && x < list.size())) return false;
		if (!(y >= 0 && y < list.size())) return false;
		if (x == y) return false;

		swap(list[x], list[y]);
		return true;
	}

protected:
	mutable shared_mutex mt;
	vector<shared_ptr<BarButtonClass>> list;
};

struct BarMainButtonLayoutEntry
{
	const BarButtonClass* identity = nullptr;
	BarButtonSizeEnum size = BarButtonSizeEnum::twoTwo;
	bool visible = false;
	bool operator==(const BarMainButtonLayoutEntry&) const = default;
};

class BarButtonSetClass
{
public:
	// 只保护基准、列表和有效投影/目标扫描；不跨窗口等待、面板Close或呈现。
	mutable recursive_mutex presentationMutex;
	BarButtonListClass buttonList;
	IdtAtomic<int> tot = 0; // 顺序列顶，开

	// 按钮状态
	unordered_map<int, BarButtonStateClass> barButtonState;

	// 预设按钮模态
	BarButtonClass* preset[40]{};

public:
bool RegisterButton(
			const std::string& id,
			BarButtonClass* button,
			bool allowMultiple,
			BarButtonLayoutZoneEnum zone,
			bool defaultUserVisible = true,
			const std::string& legacyField = {},
		function<bool()> legacyEnabled = {},
		const wstring& categoryName = {},
		const wstring& settingsName = {},
		bool closeMoreAfterAction = true);
		bool RegisterLayoutMarker(const std::string& id);
		bool TryGetRegistration(const std::string& id, BarButtonRegistrationClass& outRegistration) const;
		vector<BarButtonRegistrationClass> GetExtensionRegistrations() const;
		BarMoreButtonSnapshotClass GetMoreButtonSnapshot() const;
		BarButtonClass* GetMoreButton() const { return moreButton.get(); }
		void PresetInitialization();
		void RefreshLocalizedText();
		void RegisterBuiltInComponents();
		void StateUpdate();
		void StateUpdate(const StateModeClass& stateMode);
		void PrepareMainPanels(const StateModeClass& stateMode);
		void UpdateMainPresentation(const StateModeClass& stateMode);
		vector<BarMainButtonLayoutEntry> MainLayoutSnapshot();
		void ExecuteClearClick(bool doubleClickContinuation);

		void Load();
		void SyncLegacyExtensionButtons();
		void ResetIconCaches();

	protected:
		void UpdateDrawButtonStyle(const StateModeClass& stateMode, bool immediateLabel = false);
		void UpdateWhiteboardButtonStyle(bool active, bool minimized, bool immediateLabel = false);
		void ApplyMainPresentationLocked(const StateModeClass& stateMode, bool immediateLabel = false);
		void UpdateEraserButtonStyle(const StateModeClass& stateMode, bool immediateLabel = false);
		void UpdateGeometryButtonStyle(const StateModeClass& stateMode, bool immediateLabel = false);
		void PresetHoming(const StateModeClass& stateMode);
		static Inkeys::BarButtonSizeKind ToConfigSize(BarButtonSizeEnum size);
		static BarButtonSizeEnum ToRuntimeSize(Inkeys::BarButtonSizeKind size);
		static bool IsExactFixedZonePermutation(
			const std::vector<Inkeys::BarFixedButtonLayoutEntry>& configured,
			const std::vector<Inkeys::BarFixedButtonLayoutEntry>& defaults);
		std::vector<Inkeys::BarFixedButtonLayoutEntry> NormalizeFixedZone(
			const std::vector<Inkeys::BarFixedButtonLayoutEntry>& configured,
			const std::vector<Inkeys::BarFixedButtonLayoutEntry>& defaults,
			BarButtonLayoutZoneEnum zone);
std::vector<Inkeys::BarExtensionButtonLayoutEntry> NormalizeExtensionZone(
				const std::vector<Inkeys::BarExtensionButtonLayoutEntry>& configured);
			void AppendFixedButtons(
				const std::vector<Inkeys::BarFixedButtonLayoutEntry>& entries,
				vector<shared_ptr<BarButtonClass>>& activeButtons);
		vector<shared_ptr<BarButtonClass>> GetLegacyExtensionButtons();
			// 交界分割线仅进运行时列表，不写回配置。
			void AppendBoundaryDivider(
				vector<shared_ptr<BarButtonClass>>& activeButtons,
				size_t boundaryIndex);

		mutable shared_mutex registrationMutex;
		IdtAtomic<int> drawButtonStyleKey = -1;
		IdtAtomic<int> eraserButtonStyleKey = -1;
		IdtAtomic<int> geometryButtonStyleKey = -1;
		unordered_map<std::string, BarButtonRegistrationClass> registrations;
		vector<std::string> registrationOrder;
		shared_ptr<BarButtonClass> boundaryDividers[2];
		shared_ptr<BarButtonClass> moreButton;
		// 运行时插在 Recall 前，不进入 FixedButtonsA1。
		shared_ptr<BarButtonClass> mainRedoButton;
		// 运行时依附定格，不注册旧 Pierce 持久化 ID。
		shared_ptr<BarButtonClass> mainPierceButton;
		// 画布调试可视化入口：运行时插在 A1 工具之后，仅画布调试开启时可见，不进入 FixedButtonsA1。
		shared_ptr<BarButtonClass> mainCanvasDebugButton;
		mutable mutex moreSnapshotMutex;
		BarMoreButtonSnapshotClass moreSnapshot;
		mutex legacyOrderMutex;
		vector<std::string> legacyActiveOrder;
		bool legacyOrderInitialized = false;
		bool clearAttemptedForDoubleClick = false;
		bool clearAcceptedForDoubleClick = false;
	};

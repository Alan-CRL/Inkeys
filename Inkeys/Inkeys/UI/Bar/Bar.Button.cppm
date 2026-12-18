module;

#include "../../../IdtMain.h"
#include "../../../IdtState.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

export module Inkeys.UI.Bar:Button;

export import Inkeys.UI.UI3;
import :State;
import Inkeys.Other.Config;
import Inkeys.UI.Bar.LayoutModel;
import Inkeys.UI.Bar.Metrics;
import Inkeys.UI.Bar.PanelLayoutModel;

using namespace Inkeys::UI::UI3;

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
	Pierce,
	CanvasDebug
};

class BarButtonClass : public ButtonClass
{
public:
	BarButtonClass() = default;
	// 产品元数据留在主栏；通用视觉与共享状态指针由基类保持原拷贝语义。
	BarButtonClass(const BarButtonClass& other)
		: ButtonClass(other),
		clickFunc(other.clickFunc),
		baseSize(other.baseSize),
		baseUserVisible(other.baseUserVisible),
		preset(other.preset),
		id(other.id),
		userVisible(other.userVisible),
		hide(other.hide),
		only(other.only),
		compactMultilineLabel(other.compactMultilineLabel),
		closeMoreAfterAction(other.closeMoreAfterAction)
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
	std::function<void(BarUISetClass&)> clickFunc;

	// 基准元数据由注册/Load更新；运行时有效值只由统一主栏投影提交。
	IdtAtomic<ButtonSizeEnum> baseSize = ButtonSizeEnum::twoTwo;
	IdtAtomic<bool> baseUserVisible = true;
	IdtAtomic<BarButtonPresetEnum> preset = BarButtonPresetEnum::None;
	std::string id;
	// 配置显隐与运行时上下文 hide 分离，所有消费方统一读取 IsVisible()。
	IdtAtomic<bool> userVisible = true;
	IdtAtomic<bool> hide = true;
	IdtAtomic<bool> only = true;
	IdtAtomic<bool> compactMultilineLabel = false;

	// 默认动作完成后关闭更多浮层；需要连续操作的按钮可显式保留浮层。
	bool closeMoreAfterAction = true;

	// 悬停/按压：交互线程只写请求，渲染当前树的线程在帧首对账派生视觉。
	// 拷贝构造不复制这两项，副本从“无请求”开始。
	Inkeys::UI::UI3::HoverPressRequest hoverPressRequest;
	Inkeys::UI::UI3::HoverPressReconciler hoverPressApplied;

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
		ButtonSizeEnum defaultSize = ButtonSizeEnum::twoTwo;
		bool defaultUserVisible = true;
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

using BarButtonListClass = ButtonListOf<BarButtonClass>;

struct BarMainButtonLayoutEntry
{
	const BarButtonClass* identity = nullptr;
	ButtonSizeEnum size = ButtonSizeEnum::twoTwo;
	bool visible = false;
	bool operator==(const BarMainButtonLayoutEntry&) const = default;
};

namespace Inkeys::UI::Bar
{
	using PanelLayoutRevisions = std::array<std::uint64_t, static_cast<std::size_t>(PanelListId::Count)>;
}

struct BarPresentationEnvironment
{
	bool whiteboard, presentation, hasContent, featureEnabled, separate, laserVisible;
	bool freezeAvailable, freezeActive, freezeSupported, canvasDebugEnabled, canvasDebugVisual, settingsVisible;
	bool whiteboardMinimized;
	bool sceneHistoryKnown = false, canUndo = false, canRedo = false;
};

// 一次“与插件组件目录同步”的结果。
struct BarPluginSyncResult
{
	bool structure = false; // 本实例的注册项有增删
	bool state = false;     // 启用、选中或栏内文字有变化：调用方须重画
	// 本次新注册的组件 ID（含同一 ID 注销后重新注册的）。自己管理按钮副本的实例（组件页预览）据此换新副本。
	std::vector<std::string> registered;
	// 本次注销的组件 ID（重新注册的 ID 两边都有）。
	std::vector<std::string> removed;
	// 增删是否涉及这份布局：布局里有其中某个 ID 的条目时才需要重载；没有时注册项已经更新，
	// 不重载，也就不打断用户正在进行的点击。
	[[nodiscard]] bool AffectsLayout(const Inkeys::UI::Bar::BarLayoutModel& layout) const
	{
		return structure && (Inkeys::UI::Bar::UsesAny(layout, registered) || Inkeys::UI::Bar::UsesAny(layout, removed));
	}
};

class BarButtonSetClass
{
	BarUISetClass& owner_;
	std::optional<BarPresentationEnvironment> externalPresentation_;
	// 新建按钮集（白板窗口每次进入都新建白板栏）的第一次投影直接落定内容，不从初始化内容过渡。
	bool contentProjected_ = false;
	std::mutex drawStyleMutex, eraserStyleMutex, geometryStyleMutex;
	friend class BarUISetClass;
	friend class BarGeometryAttributePanel;
	friend class BarRenderLoopCoordinator;
public:
	explicit BarButtonSetClass(BarUISetClass& owner) : owner_(owner) {}
	// 只保护基准、列表和有效投影/目标扫描；不跨窗口等待、面板Close或呈现。
	mutable recursive_mutex presentationMutex;
	BarButtonListClass buttonList;
	IdtAtomic<int> tot = 0; // 顺序列顶，开

	// 按钮状态
	unordered_map<int, ButtonStateClass> barButtonState;

	// 预设按钮模态
	BarButtonClass* preset[40]{};

public:
bool RegisterButton(
			const std::string& id,
			BarButtonClass* button,
			bool allowMultiple,
			BarButtonLayoutZoneEnum zone,
			bool defaultUserVisible = true,
		const wstring& categoryName = {},
		const wstring& settingsName = {},
		bool closeMoreAfterAction = true);
		bool RegisterLayoutMarker(const std::string& id);
		// 注销一个扩展组件（现在只有插件组件会被注销）。固定区按钮、分割线与设置按钮不能注销。
		// 只改注册表：布局里的副本留到下一次重载，经退休列表在新帧成功呈现后释放；调用方随后须重载布局。
		bool UnregisterExtensionButton(const std::string& id);
		// 请求在本实例的下一帧重载布局（与 ApplyBarLayout 置位的是同一个标志，由 ConsumeLayoutReload 消费）。
		// 只置位不唤醒：不在渲染帧里调用时，由调用方另行请求一帧。
		void RequestLayoutReload() noexcept { reloadPending.store(true, std::memory_order_release); }
		// 与进程级的插件组件目录同步：增删本实例的注册项，并把启用、选中、栏内文字写到原型与全部副本。
		// 只在本实例自己的线程上调用（创建时一次，之后每帧或每次轮询）；目录没有变化时只比较两个修订号。
		BarPluginSyncResult SyncPluginComponents();
		// 插件组件按目录取状态：禁用优先，其次选中。不是插件组件时返回空。
		std::optional<WidgetState> PluginComponentState(const std::string& id) const;
		// 插件组件在组件库里的名称；不是插件组件时为空。栏内文字留空的插件组件用它作悬停提示。
		std::wstring PluginComponentTitle(const std::string& id) const;
		// 本实例当前使用的布局（与 Load 取的是同一份）是否受这次同步的增删影响。
		[[nodiscard]] bool PluginSyncAffectsLayout(const BarPluginSyncResult& sync) const;
		bool TryGetRegistration(const std::string& id, BarButtonRegistrationClass& outRegistration) const;
		// 只问有没有这个注册项，不复制它。
		[[nodiscard]] bool IsRegistered(const std::string& id) const;
		vector<BarButtonRegistrationClass> GetExtensionRegistrations() const;
		BarMoreButtonSnapshotClass GetMoreButtonSnapshot() const;
		// 布局可复用的按钮对象：注册表单实例对象、各段多份项实例（含当前隐藏、下次重载按位置复用的）与运行时 More/依附/调试按钮。
		// 这些对象移出当前列表期间也须对账其悬停/按压请求（重新显示复用同一对象）。
		vector<shared_ptr<BarButtonClass>> GetReusableButtons() const;
		BarButtonClass* GetMoreButton() const { return moreButton.get(); }
		void PresetInitialization();
		void RefreshLocalizedText();
		void RegisterBuiltInComponents();
		BarPresentationEnvironment ReadPresentationEnvironment() const;
	void StateUpdate();
		void StateUpdate(const StateModeClass& stateMode);
		void PrepareMainPanels(const StateModeClass& stateMode);
		void UpdateMainPresentation(const StateModeClass& stateMode);
		vector<BarMainButtonLayoutEntry> MainLayoutSnapshot();
		void ExecuteClearClick(bool doubleClickContinuation);

		static ButtonSizeEnum ToRuntimeSize(Inkeys::BarButtonSizeKind size);
	void Load();
		// Applied 只表示内存配置与主栏已更新；写盘由调用方经设置业务队列完成（渲染线程不得同步写盘）。
		enum class ApplyResult { Applied, Unchanged, Stale };
		Inkeys::UI::Bar::BarLayoutCatalog GetLayoutCatalog() const;
		std::optional<Inkeys::UI::Bar::BarLayoutModel> ReadBarLayout() const;
		ApplyResult ApplyBarLayout(const Inkeys::UI::Bar::BarLayoutModel& expected,
			const Inkeys::UI::Bar::BarLayoutModel& next, bool resetLegacy = false);
		std::optional<Inkeys::UI::Bar::PanelLayoutValues> ReadPanelLayout() const;
		ApplyResult ApplyPanelLayout(const Inkeys::UI::Bar::PanelLayoutValues& expected,
			const Inkeys::UI::Bar::PanelLayoutValues& next);
		// 外部快照发布用：返回本实例的面板顺序代次。未持有已提交面板布局（白板交互对象直读配置）时，
		// 先按上次发布的列表逐项递增；previous 为空表示尚未发布过。
		Inkeys::UI::Bar::PanelLayoutRevisions PublishedPanelRevisions(
			const std::optional<Inkeys::UI::Bar::PanelLayoutValues>* previous,
			const std::optional<Inkeys::UI::Bar::PanelLayoutValues>& next);
		void InitializeBarLayout();
		bool ConsumeLayoutReload(std::optional<BarSizeMode> nextSize = std::nullopt);
		void ReleaseRetiredLayoutInstances(std::optional<std::uint64_t> expectedGeneration = std::nullopt);
		bool IsActiveLayoutButton(const shared_ptr<BarButtonClass>& button, bool inMore) const;
		// 每次实际重载布局递增；按下时记录命中冻结时刻的值，抬起时不一致则不执行动作。
		[[nodiscard]] std::uint64_t LayoutGeneration() const noexcept { return layoutGeneration.load(std::memory_order_acquire); }
		// 重载后到新命中表成功发布前，旧帧矩形可能指向已移动或已替换的按钮，期间拒绝按钮命中。
		[[nodiscard]] bool LayoutHitSuspended() const noexcept { return layoutHitSuspended.load(std::memory_order_acquire); }
		void ResetIconCaches();

	protected:
		void UpdateDrawButtonStyle(const StateModeClass& stateMode, bool immediateLabel = false);
		void UpdateWhiteboardButtonStyle(bool active, bool minimized, bool immediateLabel = false);
		void LoadLayoutLocked(const Inkeys::UI::Bar::BarLayoutModel& model);
		void ApplyMainPresentationLocked(const StateModeClass& stateMode, bool immediateLabel = false);
		void UpdateEraserButtonStyle(const StateModeClass& stateMode, bool immediateLabel = false);
		void UpdateGeometryButtonStyle(const StateModeClass& stateMode, bool immediateLabel = false);
		void PresetHoming(const StateModeClass& stateMode);
		static Inkeys::BarButtonSizeKind ToConfigSize(ButtonSizeEnum size);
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
		// 运行时依附定格，不注册旧 Pierce 持久化 ID。
		shared_ptr<BarButtonClass> mainPierceButton;
		// 画布调试可视化入口：运行时插在 A1 工具之后，仅画布调试开启时可见，不进入 FixedButtonsA1。
		shared_ptr<BarButtonClass> mainCanvasDebugButton;
		mutable mutex moreSnapshotMutex;
		BarMoreButtonSnapshotClass moreSnapshot;
		mutable mutex layoutCommitMutex;
		// 同时发布完整配置与按尺寸解析的模型，渲染和设置预览只复制当前模型。
		std::optional<Inkeys::BarLayoutConfigValues> committedLayout;
		std::array<Inkeys::UI::Bar::BarLayoutModel, 2> committedSizeLayouts;
		std::optional<Inkeys::UI::Bar::PanelLayoutValues> committedPanelLayout;
	Inkeys::UI::Bar::PanelLayoutRevisions panelLayoutRevisions{};
		std::optional<Inkeys::UI::Bar::BarLayoutModel> ReadBarLayout(BarSizeMode size) const;
		// 串行化启动导入与编辑提交（校验 expected → 替换 → 发布）；不覆盖磁盘写入。
		mutex layoutApplyMutex;
		std::atomic<bool> reloadPending{ false };
		std::atomic<std::uint64_t> layoutGeneration{ 0 };
		std::atomic<bool> layoutHitSuspended{ false };
		struct Instance
		{
			size_t index;
			bool visible;
			shared_ptr<BarButtonClass> button;
		};
		using InstanceGroups = unordered_map<std::string, vector<Instance>>;
		std::array<InstanceGroups, 4> instances;
		vector<shared_ptr<BarButtonClass>> retiredInstances;
		// 本实例已同步进注册表的插件组件，受 presentationMutex 保护。
		struct PluginComponent
		{
			std::uint64_t token = 0; // 目录里那一次注册的编号；不同即同一 ID 已重新注册
			bool enabled = true;
			bool selected = false;
			std::wstring title;      // 组件库里的名称
		};
		unordered_map<std::string, PluginComponent> pluginComponents_;
		// 注销之后、下一次装载布局之前，这些 ID 的旧副本不得复用（同一 ID 可能已经重新注册成另一个组件）。
		std::unordered_set<std::string> pluginStaleIds_;
		// 上一次同步时目录的两个修订号。
		std::atomic<std::uint64_t> pluginStructureRevision_{ 0 };
		std::atomic<std::uint64_t> pluginStateRevision_{ 0 };
		bool clearAttemptedForDoubleClick = false;
		bool clearAcceptedForDoubleClick = false;
	};

namespace Inkeys::UI::Bar
{
	shared_ptr<BarButtonClass> HitPresentedLayoutButtonForTest(POINT point);
	// 离屏回归驱动真实 More 按下/抬起协程，允许在两条消息之间提交布局。
	bool ReplayMoreLayoutPress(const shared_ptr<BarButtonClass>& button, const std::function<void()>& duringPress);
	// 补上主栏默认值后转调 UI3 入口。
	bool StartButtonHoverVisual(BarButtonClass& button) noexcept;
	bool StopButtonHoverVisual(BarButtonClass& button, bool immediate,
		bool preserveVisual = false) noexcept;
	void ConfigureButtonVisualTargets(UIRendering& renderer, BarButtonClass& button,
		ButtonVisualLayoutKind layoutKind, double duration, double scale = 1.0, bool direct = false,
		std::optional<double> iconHeightOverride = std::nullopt, std::optional<double> fontTargetScale = std::nullopt);
	[[nodiscard]] ButtonAnimationResult AdvanceButtonVisual(
		BarButtonClass& button, const ButtonAnimationContext& frame,
		UiWordClass* secondary = nullptr);
	[[nodiscard]] ButtonHitSnapshot ResolveButtonHitSnapshot(
		BarButtonClass& button, const UiInheritClass& inherit) noexcept;
	bool DrawButtonVisual(UIRendering& renderer,
		ID2D1DeviceContext* deviceContext, BarButtonClass& button,
		const UiInheritClass& inherit,
		const ButtonDrawOptions& options = {});
}

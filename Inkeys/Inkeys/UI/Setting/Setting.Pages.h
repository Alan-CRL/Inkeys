#pragma once

#include "Setting.Controls.h"
#include "../../Input/ShortcutBindings.h"
#include <optional>
#include "Setting.HomeBrand.h"
#include "Setting.SessionState.h"
#include "Setting.EraserDemo.h"
#include "../../Drawing/Draw3/Draw3.EraserCursor.h"
#include "../../Business/DesktopShortcut.h"
#include "../../Drawing/Draw3/Draw3.CanvasPanSettings.h"

struct ImGuiWindow;

namespace Inkeys::UI::Setting::Design
{
	enum class NavigationActionKind { None, Navigate, Community, Restart, Exit };
	struct NavigationAction
	{
		NavigationActionKind kind = NavigationActionKind::None;
		NavigationDestination destination;
	};

	inline void NotifyNavigationDestination(NavigationState& state, NavigationDestination destination) noexcept
	{
		destination = NormalizeDestination(destination);
		if (auto* group = state.TryGroup(destination.page)) group->lastSection = destination.section;
		if (state.contentPage == static_cast<int>(destination.page) && state.contentSection == destination.section) return;
		if (destination.page == PageId::Debug || destination.page == PageId::Feedback) state.ClearIndicator();
		state.contentPage = static_cast<int>(destination.page);
		state.contentSection = destination.section;
		state.contentReveal.Reset(state.animationsEnabled ? 0.0F : 1.0F);
		state.contentReveal.Target(1.0F);
		state.scrollSelectedGroup = state.TryGroup(destination.page) != nullptr;
	}

	enum class HomeAction
	{
		None, Draw, Plugins, General, Language, Support, Website,
		GitHub, Community, Bilibili, Feedback, Contact, Version, License, GitCode,
		Appearance, Shortcuts, TermsOfUse,
	};

	struct HomeContent
	{
		ImTextureID tutorialTexture = 0;
		float tutorialAspect = 1.0F;
		const char* version = "";
		ImTextureID avatarTexture = 0;
		ImTextureID feedbackTexture = 0;
		float feedbackAspect = 1.0F;
	};

	// 入场时间只在这一处定义；准备字体/首帧提交的等待不占用书写时长。
	struct HomeEntryTiming
	{
		static constexpr float Wait = .14F, Writing = .90F, Hold = .32F, Dock = .44F, Settle = .18F;
		static constexpr float WritingEnd = Wait + Writing, DockStart = WritingEnd + Hold;
		static constexpr float SettleStart = DockStart + Dock, Total = SettleStart + Settle;
	};
	struct HomeEntryFrameKey
	{
		std::array<float,10> geometry{};
		std::array<float,5> material{1,0,0,0,1};
		std::array<std::uintptr_t,4> fonts{};
		std::uint64_t epoch = 0, fontSerial = 0;
		int language = 0, texture = 0, atlasWidth = 0, atlasHeight = 0;
		bool dark = false;
		int backdrop = 0;
		bool operator==(const HomeEntryFrameKey&) const = default;
	};

	struct HomeMotionState
	{
		HomeBrand::DrawCache cache;
		struct ButtonMotion { bool hovered = false; float elapsed = .32F; };
		std::array<ButtonMotion, 2> buttons;
		std::array<ImVec4, 2> buttonBounds;
		std::uint64_t showSerial = 0, entries = 0;
		enum class Entry { Idle, Pending, Playing, Finished, Skipped };
		Entry entry = Entry::Idle;
		bool home = false, enabled = true, pointerAllowed = true, brandVisible = false, heroVisible = false;
		bool viewportReady = false;
		bool fadeOnly = false; // 详情入口只原地渐隐，不向主页横幅归位。
		[[nodiscard]] float EntryTotal() const noexcept { return fadeOnly ? HomeEntryTiming::WritingEnd + HomeEntryTiming::Dock : HomeEntryTiming::Total; }
		bool entryLayoutValidated = false;
		std::array<float,17> entryLayoutKey{};
		float delta = 0, x = 0, y = 0, entryElapsed = 0;
		ImVec2 brandOrigin, heroOrigin, heroSize;
		ImVec4 clientContent{}, contentClip{};
		ImVec2 entryStart;
		// 只保存值键和有限计数，不跨帧保存 DrawList/SRV/ImFontBaked 指针。
		struct Preparation
		{
			HomeEntryFrameKey key;
			bool managed = false, keyValid = false, ready = false, revealPending = false, revealReady = false;
			bool fullFrame = true, skipBackground = false, restorePending = false, restoreReady = false, layoutReady = false;
			unsigned warmFrames = 0, revealFrames = 0, restoreFrames = 0, attempts = 0;
			float previousElapsed = 0;
			std::uint64_t frame = 0, submitted = 0, skippedFrames = 0;
		} preparation;
		float brandWidth = 0, entryStartWidth = 0;
		[[nodiscard]] bool EntryActive() const noexcept { return entry==Entry::Playing; }
	};

	// 遮盖层完全淡去后才恢复可选标题栏操作，准备帧也不能提前泄露入口。
	[[nodiscard]] inline bool HomeEntryChromeVisible(const HomeMotionState& state) noexcept
	{
		return state.entry != HomeMotionState::Entry::Pending
			&& (!state.EntryActive() || state.entryElapsed >= (state.fadeOnly
				? HomeEntryTiming::WritingEnd + HomeEntryTiming::Dock : HomeEntryTiming::SettleStart));
	}

	inline void FinishHomeEntry(HomeMotionState& state) noexcept
	{
		state.entry=HomeMotionState::Entry::Finished; state.x=state.y=0;
	}
	// 仅真实 Hide→Show 序号触发；内部返回主页和普通激活不能重播。
	inline void ConfigureHomeMotion(HomeMotionState& state, bool home, std::uint64_t showSerial,
		float delta, bool enabled, float rate, bool pointerAllowed = true, bool entryAllowed = true, bool fadeOnly = false) noexcept
	{
		const bool enter=state.showSerial!=showSerial;
		state.fadeOnly=fadeOnly;
		home |= fadeOnly;
		state.home=home; state.showSerial=showSerial; state.enabled=enabled; state.pointerAllowed=pointerAllowed;
		state.delta=enabled && std::isfinite(delta) && std::isfinite(rate)
			? std::clamp(delta,0.0F,.05F)*std::clamp(rate,.1F,5.0F) : 0;
		if (enter)
		{
			// 开屏策略只控制本次入场，不关闭主页原有的悬停与视差动效。
			state.entry=home && enabled && entryAllowed ? HomeMotionState::Entry::Pending : HomeMotionState::Entry::Skipped;
			state.entryElapsed=0; state.x=state.y=0;
			state.entryLayoutValidated=false;
			state.preparation={};
			state.buttons={};
		}
		if (!home || !enabled)
		{
			FinishHomeEntry(state);
			for (auto& button : state.buttons) button.elapsed=.32F;
		}
	}

	struct HomeEntryPose { ImVec2 origin; float width = 0, writing = 1, opacity = 0; };
	HomeEntryPose ResolveHomeEntryPose(const HomeMotionState& state);
	void ConfigureHomeEntryViewport(HomeMotionState& state, ImVec4 clientContent, ImVec4 contentClip);
	void RenderHomeEntryOverlay(const HomeMotionState& state);
	// 开屏遮罩当前颜色（主题 AppBase RGB，alpha 为遮罩不透明度）；未播放时 alpha 为 0。
	[[nodiscard]] ImU32 HomeEntryMaskColor(const HomeMotionState& state);
	bool CanOmitHomeEntryRootBackground(const HomeMotionState& state, bool solidBackdrop,
		float styleAlpha, ImVec4 windowBackground) noexcept;
	HomeEntryFrameKey MakeHomeEntryFrameKey(ImVec4 contentBounds, float gutter, std::uint64_t epoch,
		std::uint64_t fontSerial, int language, ImFont* regular, ImFont* strong, ImFont* icons, int backdrop = 0);
	// 在输入取消之后、正文 Begin 之前调用；不透明遮挡或截图就绪时才暂停页/导航生成。
	bool BeginHomeEntryFrame(HomeMotionState& state, const HomeEntryFrameKey& key, bool allowFreeze = true);
	// 完整正文提交后、outer EndChild 前验证本帧尺寸已被 native 布局消费，不把旧 thumb/高度截入缓存。
	void CompleteHomeEntryLayout(HomeMotionState& state);
	void CompleteHomeEntryFrame(HomeMotionState& state, bool submitted, bool texturesReady, bool captured = false);
	bool HomeEntryTexturesReady(const ImDrawData* data);
	// 仅修改当前帧的提交列表；GPU 页面像素由同设备缓存复原，纹理队列仍交生产后端。
	void FilterHomeEntryDrawData(const HomeMotionState& state, ImDrawData* data,
		ImDrawList* root, ImDrawList* titleBar, ImDrawList* foreground);

	bool CancelHomeEntryOnInput(HomeMotionState& state);
	// Hide 的重置由唯一渲染线程在排布前消费；同帧 Hide→Show 也不会漏掉。
	bool ConsumeSettingHomeReset(std::uint64_t resetSerial, std::uint64_t& consumed,
		NavigationDestination& destination, NavigationState& navigation, HomeMotionState& motion);

	struct SettingOpenNavigation
	{
		enum class Action { None, Home, SpeedEraser, SoftwareVersion };
		std::uint64_t consumed = 0, showSerial = 0, hideSerial = 0;
		bool fadeOnly = false;
		// 最近一次直达的目标；开屏覆盖只在仍停留于该目标页时保留。
		SettingOpenTarget target = SettingOpenTarget::Current;

		Action Consume(const SettingOpenRequest& request, bool visible,
			std::uint64_t currentShow, std::uint64_t currentHide, bool entryAllowed) noexcept
		{
			if (!visible || showSerial != currentShow || hideSerial != currentHide) fadeOnly = false;
			if (request.serial == consumed) return Action::None;
			consumed = request.serial; fadeOnly = false;
			if (!visible || request.showSerial != currentShow || request.hideSerial != currentHide
				|| request.target == SettingOpenTarget::Current) return Action::None;
			showSerial = currentShow; hideSerial = currentHide; target = request.target;
			// 首帧就选中目标页，开屏只覆盖其上，不再等待主页动画后跳转。
			fadeOnly = request.opening && entryAllowed;
			return request.target == SettingOpenTarget::SoftwareVersion ? Action::SoftwareVersion : Action::SpeedEraser;
		}
	};

	enum class DrawingSubpage : int { Overview, SpeedEraser, PalmEraser, Cursor, EraserShape, SmartDrawing };

	struct SmartDrawingDraft
	{
		bool line, shape, dwell;
		int priority;
	};
	struct SmartDrawingEvents
	{
		bool back, line, shape, dwell, priority;
	};
	// 轮播进度只属于设置窗口，不随绘图偏好写入配置。
	struct SmartDrawingDemo
	{
		int scene = 0;
		float elapsed = 0;
	};
	SmartDrawingEvents RenderSmartDrawing(SmartDrawingDraft& draft, SmartDrawingDemo& demo, float delta);

	DrawingSubpage RenderDrawingEraserEntries(DrawingSubpage current);

	inline void NavigateDrawingSubpage(NavigationState& navigation, DrawingSubpage& current,
		DrawingSubpage requested) noexcept
	{
		if (current == requested) return;
		current = requested;
		// 子页仍属于绘制；独立 child ID 保留滚动，只重播现有正文过渡。
		navigation.contentReveal.Reset(navigation.animationsEnabled ? 0.0F : 1.0F);
		navigation.contentReveal.Target(1.0F);
	}

	struct CanvasPanInertiaEvents
	{
		bool enabledChanged = false;
		std::array<bool, 5> devicesChanged{};
		bool Changed() const noexcept
		{
			return enabledChanged || devicesChanged[0] || devicesChanged[1] || devicesChanged[2]
				|| devicesChanged[3] || devicesChanged[4];
		}
	};
	CanvasPanInertiaEvents RenderCanvasPanInertia(Inkeys::Drawing::Draw3::CanvasPanInertiaOptions& options);

	struct SpeedEraserDraft
	{
		bool automaticEnabled = true;
		int sensitivity = 1;
		std::array<bool, 5> enabled{};
		std::array<int, 2> penResponses{};
		bool automaticPenSupported = true;
		bool touchArea = false;
		bool physicalSizeWarning = false;
	};

	struct SpeedEraserEvents
	{
		bool back = false, automaticChanged = false, sensitivityChanged = false;
		std::array<bool, 5> enabledChanged{};
		std::array<bool, 2> penResponseChanged{};
		bool touchAreaChanged = false;
	};
	SpeedEraserEvents RenderSpeedEraser(SpeedEraserDraft& draft, const EraserDemoPresenter& presenter = {});

	using EraserCursorPreviewPresenter = std::function<void(const LayoutRect&, Drawing::Draw3::EraserCursorAppearance)>;
	enum class PalmEraserTestInputKind : std::uint8_t
	{
		Unknown, MouseLeft, MouseRight, Touch, PenTip, PenTail
	};
	enum class PalmEraserTestResult : std::uint8_t
	{
		Unmeasured, NotActivated, Activated
	};
	struct PalmEraserTestContact
	{
		PalmEraserTestInputKind input = PalmEraserTestInputKind::Unknown;
		// 接触位置沿用设置窗口客户区物理像素，不随预览滚动。
		float centerX = 0, centerY = 0, width = 0, height = 0;
		float areaPixels = 0, areaCm2 = 0, widthCm = 0, heightCm = 0;
		bool hasArea = false, hasPhysicalArea = false;
	};
	struct PalmEraserTestFeedback
	{
		std::vector<PalmEraserTestContact> contacts;
		bool measured = false;
		float finalAreaPixels = 0;
		bool finalVisible = false, finalTouch = false;
		PalmEraserTestResult Result(double threshold) const noexcept
		{
			if (!measured) return PalmEraserTestResult::Unmeasured;
			return finalTouch && finalVisible && threshold > 0 && finalAreaPixels >= threshold
				? PalmEraserTestResult::Activated : PalmEraserTestResult::NotActivated;
		}
	};
	struct PalmEraserDraft
	{
		bool enabled = false;
		int recognitionWindowMs = 150, thresholdPercent = 100;
		bool parallelWriting = true;
		// 每帧只读的多指偏好，只控制说明提示，不写回手掌设置。
		bool multiTouchEnabled = true, laserMultiTouchEnabled = true;
		std::array<bool, 7> tools{ true, true, true, true, true, true, true };
		// 手掌独立形状：-1 跟随默认，0..2 为 EraserShape；明暗/纹样/默认形状只读，仅用于预览。
		int shape = -1, eraserShape = 0, eraserPattern = 0, eraserTheme = 0;
		int sizeMode = 0, sizeMultiplierPercent = 100;
		std::array<int, 3> sizeMethods{};
		// 来自绘制输出已应用标尺的 100% 面积；页面本帧调倍率即可同步预览。
		double referenceAreaPixels = 0, referenceAreaCm2 = 0;
		bool previewEstimated = false, physicalSizeWarning = false;
		// 输入层只填充此视图；页面不会把测试接触发布到生产 Draw3。
		PalmEraserTestFeedback testFeedback;
		LayoutRect testRegion{};
		ImDrawList* testDrawList = nullptr;
		ImU32 testBackground = 0;
	};
	struct PalmEraserEvents
	{
		bool back = false, enabledChanged = false, recognitionWindowChanged = false;
		bool thresholdActive = false, thresholdChanged = false, thresholdReset = false, parallelWritingChanged = false, shapeChanged = false;
		bool sizeModeChanged = false, sizeMultiplierChanged = false, sizeMultiplierReset = false, sizeMultiplierActive = false;
		std::array<bool, 3> sizeMethodsChanged{};
		std::array<bool, 7> toolsChanged{};
	};
	PalmEraserEvents RenderPalmEraser(PalmEraserDraft& draft, const EraserCursorPreviewPresenter& preview = {});
	// 光标专页草稿：四个设备各自的下拉项索引（触摸首项为“无光标”，其余设备首项为“鼠标”）。
	struct CursorPageDraft
	{
		int mouse = 0, touch = 0, screenPen = 0, tablet = 0;
		int dotHideOnContact = 1;
		bool injectedMouse = false;
		bool injectedAvailable = true;
		// Pen、HighlightPen、Dot、HighlightDot 的独立不透明度。
		std::array<float, 4> opacity{ 0.50F, 0.50F, 0.25F, 0.50F };
	};
	struct CursorPageEvents
	{
		bool back = false;
		bool mouse = false, touch = false, screenPen = false, tablet = false;
		bool injectedMouse = false, dotHideOnContact = false;
		bool eraserShapeEntry = false; // “橡皮光标”分类下的“橡皮形状”入口。
		std::array<bool, 4> opacityChanged{}, opacityActive{}, opacityReset{};
	};
	CursorPageEvents RenderCursorPage(CursorPageDraft& draft);
	// 橡皮形状专页：形状同时决定擦除区域，纹样与明暗只影响光标外观。
	struct EraserShapeDraft
	{
		int eraserShape = 0, eraserPattern = 0, eraserTheme = 0;
	};
	struct EraserShapeEvents
	{
		bool back = false;
		bool eraserShape = false, eraserPattern = false, eraserTheme = false;
	};
	EraserShapeEvents RenderEraserShapePage(EraserShapeDraft& draft, const EraserCursorPreviewPresenter& preview = {});

	struct PptIdleFadeDraft
	{
		bool bottomPair = true, middlePair = true, mainBar = false;
		int timeoutIndex = 2;
	};
	struct PptIdleFadeEvents
	{
		bool bottomPair = false, middlePair = false, mainBar = false, timeout = false;
	};
	PptIdleFadeEvents RenderPptIdleFadeRow(PptIdleFadeDraft& draft, const std::vector<std::string>& items);

	struct DesktopShortcutDraft
	{
		Business::DesktopShortcut::NameOptions names;
		int preset = Business::DesktopShortcut::Default;
		std::string customName;
		std::wstring lastValidName;
		std::size_t directoryLength = 0;
		bool desktopAvailable = true;
		bool correct = true, create = false;
		BelowComboMotion namePopup;
		DesktopShortcutDraft() = default;
		explicit DesktopShortcutDraft(Business::DesktopShortcut::Kind kind) : names(kind) {}
	};
	std::wstring ResolveDesktopShortcutDraftName(const DesktopShortcutDraft& draft);
	bool DesktopShortcutDraftNamesCollide(const DesktopShortcutDraft& draft, const DesktopShortcutDraft& other);
	bool IsDesktopShortcutDraftValid(const DesktopShortcutDraft& draft, const DesktopShortcutDraft& other);

	// 日志清理时长/大小上限：value 是已保存值（0=永不清理/无限制）。custom 与 text 由调用方跨帧保留，
	// 使“选中自定义但尚未提交”的状态不会被仍匹配预设的已保存值覆盖。
	struct CanvasCacheDraft
	{
		int tier;
		int customUndoMB;
		int customCompositionMB;
		// 非“自定义”档位显示的实际容量（MB），由调用方按当前档位解析。
		int displayUndoMB = 0;
		int displayCompositionMB = 0;
	};
	// 绘制·保存页的“缓存”节；返回本帧是否有提交的修改。
	bool RenderCanvasCache(CanvasCacheDraft& draft);

	struct LogLimitDraft
	{
		int value = 0;
		bool custom = false;
		std::string text;
	};

	namespace Keys = Inkeys::Input::Bindings;
	struct ShortcutDraft
	{
		Keys::Config config;
		std::vector<Keys::Component> components;
		std::vector<std::pair<std::uint64_t, std::string>> errors;
		std::string service;
		int tab = 0;
		bool saveFailed = false;
		// 弹窗独占一份副本。取消、保存失败都不改变列表中的原始记录。
		struct Editor
		{
			Keys::Binding item;
			bool open = false, capturing = false;
		} editor;

		void Edit(Keys::Binding item, bool capture)
		{
			editor = { std::move(item), true, capture };
			saveFailed = false;
		}
		void Capture(Keys::Trigger trigger)
		{
			if (!editor.capturing) return;
			editor.item.trigger = trigger;
			if (editor.item.action == Keys::Action::HoldEraser && trigger.source == Keys::Source::Mouse && trigger.key == 2)
				editor.item.devices = Keys::Mouse;
			editor.capturing = false;
		}
		bool NavigationConflict(const Keys::Binding& b) const
		{
			// 已停用或注销的组件不占键。保留用户选择，待重新注册时由输入服务判断是否与导航冲突。
			return b.enabled && Keys::Reserved(b.trigger) && (b.action != Keys::Action::Component ||
				std::any_of(components.begin(), components.end(), [&](const auto& entry) { return entry.id == b.target && entry.enabled; }));
		}
		// 导航确认仅停用冲突项，保留每条绑定供关闭导航后重新启用。
		Keys::Config WithNavigation(bool enabled) const
		{
			auto next = config;
			next.navigation = enabled;
			if (enabled)
				for (auto& binding : next.bindings)
					if (NavigationConflict(binding)) binding.enabled = false;
			return next;
		}
	};

	struct GeneralDraft
	{
		bool startup;
		float barZoom;
		bool edgeLighting;
		int topInterval;
		bool rightClickClose;
		int safetyMode;
		bool startupPreview = true;
		bool animation = true;
		float animationRate = 1.0F;
		bool dynamicEdgeLighting = false;
		bool desktopCanvasNonFullscreen = false;
		int startupPlacement = 0;
		int taskbarScaleBase = 0;
		int selectMode = 0, iconOrder = 0, expansionDirection = 1;
		// 交互模式：0 大屏触控模式，1 桌面交互模式（沿用原绘图设备选项）。
		int paintDevice = 1;
		std::array<int, 4> autoCollapse{ 0, 0, 0, 0 };
		ShortcutDraft* shortcuts = nullptr;
		int settingEntryAnimation = 1;
		bool allowMultipleInstances = false;
		int themeMode = 0; // 0=深色，1=浅色；配置值映射在 Setting.cpp 完成。
		int sizeMode = 0; // 界面尺寸：0=大尺寸，1=小尺寸，与配置值一致。
		int settingThemeMode = 1; // 设置窗口自身配色，选项顺序与主栏主题一致：0=深色，1=浅色。
		// 常驻透明度为绝对值（0.30~1.00）；背景默认值随主栏主题变化，供显示与重置。
		float backgroundOpacity = 0.80F, backgroundOpacityDefault = 0.80F;
		float contentOpacity = 1.0F;
		int settingBackdropBlur = 1; // 设置窗口背景动态模糊：0=关闭、1=透明度标准、2=透明度高。
		DesktopShortcutDraft desktopShortcut;
		DesktopShortcutDraft whiteboardShortcut{ Business::DesktopShortcut::Kind::Whiteboard };
		int startupEffect = 0;
		// 状态指示器：总开关 + 放映模式/超级置顶/新版本；总开关关闭时隐藏勾选但保留值。
		bool statusIndicator = true;
		std::array<bool, 3> statusIndicatorTypes{ true, true, true };
		// 场景进入策略：掩码 bit0 底栏、bit1 底栏折叠、bit2 悬浮窗、bit3 悬浮窗折叠；方向 0 不改变、1 向右、2 向左。
		int pptDockMask = 1, pptDockDirection = 0;
		// 日志与配置·日志：输出等级 0 调试..4 关闭；清理时长单位天，大小上限单位 MB。
		int logThreshold = 1;
		LogLimitDraft logRetention, logMaxSize;
		// 教学安全模式：崩溃重启后自动恢复墨迹。放在末尾，避免打乱上方字段的位置初始化。
		bool crashRecoverInk = true;
	};

	struct GeneralEvents
	{
		bool startupChanged = false;
		bool createShortcut = false;
		bool desktopNamePresetChanged = false, desktopNameCommitted = false;
		bool desktopCorrectChanged = false, desktopCreateChanged = false;
		bool createWhiteboardShortcut = false;
		bool whiteboardNamePresetChanged = false, whiteboardNameCommitted = false;
		bool whiteboardCorrectChanged = false, whiteboardCreateChanged = false;
		bool barZoomChanged = false;
		bool barZoomActive = false;
		bool edgeLightingChanged = false;
		bool topIntervalChanged = false;
		bool rightClickCloseChanged = false;
		bool desktopCanvasNonFullscreenChanged = false;
		bool safetyModeChanged = false;
		bool crashRecoverInkChanged = false;
		bool allowMultipleInstancesChanged = false;
		bool startupPreviewChanged = false;
		bool startupEffectChanged = false;
		bool settingEntryAnimationChanged = false;
		bool animationChanged = false;
		bool dynamicEdgeLightingChanged = false;
		bool startupPlacementChanged = false;
		bool pptDockMaskChanged = false, pptDockDirectionChanged = false;
		bool taskbarScaleBaseChanged = false;
		bool themeModeChanged = false;
		bool sizeModeChanged = false;
		bool settingThemeModeChanged = false;
		bool backgroundOpacityChanged = false, backgroundOpacityActive = false, backgroundOpacityReset = false;
		bool contentOpacityChanged = false, contentOpacityActive = false;
		bool settingBackdropBlurChanged = false;
		bool selectModeChanged = false, iconOrderChanged = false, expansionDirectionChanged = false;
		bool paintDeviceChanged = false;
		std::array<bool, 4> autoCollapseChanged{};
		std::optional<Keys::Config> shortcutsChanged;
		bool statusIndicatorChanged = false;
		std::array<bool, 3> statusIndicatorTypesChanged{};
		bool logThresholdChanged = false, logRetentionChanged = false, logMaxSizeChanged = false;
		bool openLogFolder = false;
	};

	enum class VersionAction { None, Changes, Download, BuildDetails };
	enum class VersionStatus { Unknown, Latest, Available, Ahead };
	struct VersionContent
	{
		std::string version, date, channel, architectures, buildTime;
		bool release, automated;
		VersionStatus status;
	};
	struct VersionParts { std::string main, suffix, date; };
	VersionParts FormatVersion(const std::string& version, const std::string& date);
	VersionAction RenderVersionOverview(const VersionContent& content);
	bool RenderVersionDownload(const char* status, const char* check, unsigned long long downloaded, unsigned long long total);

	struct CicdContent
	{
		std::string url, repoUrl, branch, submitter, buildTime;
		std::string buildOS, buildOSVersion, buildRunnerImageOS, buildRunnerImageVersion, msBuildVersion;
	};
	enum class CicdAction { None, Run, Repository };
	CicdAction RenderCicdDetails(const CicdContent& content);
	[[nodiscard]] const char* LanguageGreeting(int localeIndex) noexcept;
	void RenderLanguagePoster(int localeIndex);
	void RenderSponsorThanks(const char* text, float widthPixels);
	enum class FeedbackAction { None, Issues, Questionnaire, Community, Contact };
	FeedbackAction RenderFeedback(ImTextureID qrTexture, float qrAspect, ImTextureID githubTexture = 0);

	void ApplyContentAlpha(ImGuiWindow* window, float alpha);
	HomeAction RenderHome(const HomeContent& content, HomeMotionState* motion = nullptr);
	GeneralEvents RenderGeneral(GeneralDraft& draft, NavigationDestination destination);
	// 带子页的页面可只给子页，页面由导航表推断。
	inline GeneralEvents RenderGeneral(GeneralDraft& draft, Section section = Section::Basic)
	{
		return RenderGeneral(draft, NavigationDestination{ PageForSection(section), section });
	}
	// translucentBackdrop 取调用方本帧 backdrop 快照，与根清屏/标题栏/正文同源。
	// 按当前语言的实际标签宽度更新展开侧栏与折叠浮层宽度；须在推进导航动画和解析外壳几何之前调用。
	void UpdateNavigationOpenWidth(NavigationState& state, ImFont* regular, ImFont* strong);
	NavigationAction RenderNavigationPane(const ShellGeometry& geometry,
		NavigationState& state, NavigationDestination selected, bool translucentBackdrop = false, bool detailPage = false);
	// >=0 是 PageId；-1 无事件，-2 社区，-3 重启，-4 退出。
	int RenderNavigationPane(const ShellGeometry& geometry,
		NavigationState& state, int selectedPage);
	bool RenderDebugButton(const LayoutRect& bounds, bool selected, NavigationState& state, float foregroundAlpha = 1.0F);
	bool RenderFeedbackButton(const LayoutRect& bounds, bool selected, NavigationState& state, float foregroundAlpha = 1.0F);
	void RenderEdidCard(const char* text);
	void BindTextFonts(ImFont* regular, ImFont* strong);
}

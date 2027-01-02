module;

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <vector>

export module Inkeys.Plugin.UiCenter;

// 界面状态中心：插件读取界面状态、请求点击按钮与移动主栏的中转站（inkeys.ui、inkeys.state 服务的宿主一侧）。
// 纯数据加锁：不持有任何界面对象，不在锁内调用回调。界面一侧把采样到的状态发布进来，插件一侧只读快照；
// 插件提交的动作按执行者分队列，由执行者在自己的线程上取出执行并回报结果。
// 只依赖标准库，供宿主与无界面测试共用。
export namespace Inkeys::Plugin
{
	// 变化类别，数值与接口头文件里的 INKEYS_STATE_* 一致（运行时里有静态断言）。
	inline constexpr std::uint32_t UiChangeScene = 0x01;
	inline constexpr std::uint32_t UiChangeTool = 0x02;
	inline constexpr std::uint32_t UiChangePresentation = 0x04;
	inline constexpr std::uint32_t UiChangeBar = 0x08;
	inline constexpr std::uint32_t UiChangeElements = 0x10;
	inline constexpr std::uint32_t UiChangeAppearance = 0x20;
	inline constexpr std::uint32_t UiChangeAll = 0x3F;

	// 按钮的状态与性质，数值与 INKEYS_UI_* 一致。
	inline constexpr std::uint32_t UiElementVisible = 0x01;   // 正显示在界面上
	inline constexpr std::uint32_t UiElementEnabled = 0x02;   // 现在点击会生效
	inline constexpr std::uint32_t UiElementSelected = 0x04;
	inline constexpr std::uint32_t UiElementLongPress = 0x08; // 支持长按
	inline constexpr std::uint32_t UiElementFixed = 0x10;     // 用户不能在界面上删除

	// 展开着的面板，数值与 INKEYS_PANEL_* 一致。
	inline constexpr std::uint32_t UiPanelMore = 0x01;
	inline constexpr std::uint32_t UiPanelDraw = 0x02;
	inline constexpr std::uint32_t UiPanelGeometry = 0x04;
	inline constexpr std::uint32_t UiPanelEraser = 0x08;
	inline constexpr std::uint32_t UiPanelRecall = 0x10;
	inline constexpr std::uint32_t UiPanelColorPicker = 0x20;
	inline constexpr std::uint32_t UiPanelWhiteboardMenu = 0x40;

	// 所在环境，数值与 INKEYS_BAR_ENVIRONMENT_* 一致。
	inline constexpr std::uint32_t UiEnvironmentDesktop = 1;
	inline constexpr std::uint32_t UiEnvironmentWhiteboard = 2;

	// 主栏上没有组件 ID 的几个按钮。只用于查询与点击，不写进布局配置，也不是 bar.button: 功能点。
	inline constexpr char BarElementMain[] = "Inkeys.Bar.Main";
	inline constexpr char BarElementMore[] = "Inkeys.Bar.More";
	inline constexpr char BarElementClickThrough[] = "Inkeys.Bar.ClickThrough";
	inline constexpr char BarElementCanvasDebug[] = "Inkeys.Bar.CanvasDebug";

	inline constexpr std::size_t MaxUiActionsPerPlugin = 32;              // 每个插件排队中的动作数上限
	inline constexpr std::chrono::milliseconds UiActionTimeout{ 2000 };   // 等用户松手的上限

	struct UiElement
	{
		std::string id;
		std::string list;   // 所属列表
		std::wstring name;  // 给用户看的名称
		std::uint32_t flags = 0;
		bool operator==(const UiElement&) const = default;
	};

	enum class UiScene : std::uint32_t { Desktop = 1, Presentation = 2, Whiteboard = 3 };
	struct UiSceneState
	{
		UiScene scene = UiScene::Desktop;
		bool switching = false;
		bool whiteboardMinimized = false;
		bool operator==(const UiSceneState&) const = default;
	};

	enum class UiTool : std::uint32_t
	{
		Selection = 1, ClickThrough = 2, HardPen = 3, SoftPen = 4, Highlighter = 5, Laser = 6, Shape = 7, Eraser = 8,
	};
	struct UiToolState
	{
		UiTool tool = UiTool::Selection;
		std::uint32_t color = 0; // 0xAARRGGBB；没有颜色的工具为 0
		double widthDip = 0.0;   // 没有粗细的工具为 0
		bool operator==(const UiToolState&) const = default;
	};

	struct UiPresentationState
	{
		bool active = false;
		bool endPage = false;
		std::int32_t currentPage = -1; // 未知时为 -1
		std::int32_t totalPage = -1;
		bool operator==(const UiPresentationState&) const = default;
	};

	enum class UiBarPlacement : std::uint32_t { Floating = 1, BottomDocked = 2, BottomCentered = 3 };
	struct UiRect
	{
		std::int32_t left = 0, top = 0, right = 0, bottom = 0;
		bool operator==(const UiRect&) const = default;
	};
	// 桌面主栏。白板主栏固定在底部居中，不在这里描述。
	struct UiBarState
	{
		bool folded = false;
		UiBarPlacement placement = UiBarPlacement::BottomCentered;
		std::int32_t x = 0, y = 0; // 主按钮中心，屏幕像素
		UiRect monitor;
		bool operator==(const UiBarState&) const = default;
	};

	struct UiAppearanceState
	{
		bool dark = false;
		bool animations = true;
		double scale = 1.0;    // 界面的实际倍率（DIP 到像素）
		std::wstring language;
		bool operator==(const UiAppearanceState&) const = default;
	};

	struct UiElementSet
	{
		std::vector<UiElement> elements;
		std::uint32_t openPanels = 0;
		bool operator==(const UiElementSet&) const = default;
	};

	// 交互线程一次采样的结果。没有采到的部分留空，沿用上一次的值。
	struct UiSample
	{
		UiSceneState scene;
		UiToolState tool;
		UiPresentationState presentation;
		std::optional<UiBarState> bar;
		UiAppearanceState appearance;
		UiElementSet desktop;
		UiElementSet whiteboard; // 白板主栏；没有打开白板时为空
	};

	struct UiSnapshot
	{
		bool ready = false;    // 已经采样过至少一次
		bool barReady = false; // 主栏已经停稳过，bar 有效
		UiSceneState scene;
		UiToolState tool;
		UiPresentationState presentation;
		UiBarState bar;
		UiAppearanceState appearance;
		std::shared_ptr<const UiElementSet> desktop;
		std::shared_ptr<const UiElementSet> whiteboard; // 白板主栏与白板翻页合在一起
	};

	enum class UiActionKind : std::uint32_t { Click, LongPress, PlaceBar };
	enum class UiActionResult : std::uint32_t
	{
		Ok,
		NotFound,      // 没有这个按钮
		NotSupported,  // 按钮不支持长按，或当前场景不能移动主栏
		Unavailable,   // 灰显、被禁用、工具不符、场景正在切换等
		Busy,          // 用户正在操作
		OutOfScreen,   // 坐标超出屏幕，且没有允许自动移回
		LimitReached,  // 排队中的动作太多
		Ended,         // 执行者已经退出（例如白板关闭）
	};
	enum class UiActionOwner : std::uint8_t { Desktop, Whiteboard, WhiteboardPager, BarPlacement, Count };

	struct UiAction
	{
		std::string pluginId;
		UiActionKind kind = UiActionKind::Click;
		std::string element;                       // Click、LongPress
		UiBarPlacement placement = UiBarPlacement::Floating; // PlaceBar
		std::int32_t x = 0, y = 0;
		bool moveInside = false;                   // 超出屏幕时自动移回
		// 结果回调：在执行者的线程上、中心的锁之外调用一次，必须尽快返回。可空。
		std::function<void(UiActionResult)> complete;
		// 提交者已经停止。置位之后这个动作不再入队，也不再被取出。可空；指向的标志必须一直有效。
		const std::atomic<bool>* revoked = nullptr;
		std::chrono::steady_clock::time_point submitted{};
	};
	void CompleteUiAction(UiAction& action, UiActionResult result) noexcept;

	// 按钮属于哪个执行者。environment 不合法时返回空。
	[[nodiscard]] std::optional<UiActionOwner> ResolveUiActionOwner(std::uint32_t environment, std::string_view element) noexcept;

	class UiCenter
	{
	public:
		UiCenter() = default;
		UiCenter(const UiCenter&) = delete;
		UiCenter& operator=(const UiCenter&) = delete;

		// 有插件取得相关服务时打开，之后一直开着。没有打开时界面一侧只做一次原子读，不采样也不发布。
		void Activate();
		[[nodiscard]] bool Active() const noexcept { return active_.load(std::memory_order_acquire); }

		// 界面状态可能变了：请求重新采样。没有打开时什么也不做。可在任意线程、持任意界面锁时调用。
		void MarkDirty() noexcept;
		[[nodiscard]] std::uint64_t DirtyRevision() const noexcept { return dirty_.load(std::memory_order_acquire); }

		// 发布一次采样；与上一份比较，返回变化的类别并通知监听者。
		std::uint32_t Publish(UiSample sample);
		// 白板翻页由绘制线程单独发布。传空列表表示白板已关闭。
		std::uint32_t PublishWhiteboardPager(UiElementSet pager);
		[[nodiscard]] UiSnapshot Snapshot() const;
		// 某个环境里的一个按钮；没有时返回空。
		[[nodiscard]] std::optional<UiElement> Find(std::uint32_t environment, std::string_view id) const;

		// 提交动作。返回 Ok 表示已入队，结果稍后经 complete 送达；其他返回值表示没有入队，complete 不会被调用。
		UiActionResult Submit(UiActionOwner owner, UiAction action);
		[[nodiscard]] bool HasActions(UiActionOwner owner) const noexcept;
		// 取出下一个可以执行的动作。已经等过头的在这里以 Busy 结束：松手与到期同时来到时，不能执行过期的点击。
		[[nodiscard]] std::optional<UiAction> Take(UiActionOwner owner, std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());
		// 等待过久的动作以 Busy 结束。返回仍在队列里的最早一个到期时刻；队列为空时返回 max。
		std::chrono::steady_clock::time_point Expire(UiActionOwner owner, std::chrono::steady_clock::time_point now);
		// 执行者此前因为别的原因没有取，现在可以继续：队列里还有动作时唤醒它。
		void WakeOwner(UiActionOwner owner) noexcept;
		// 用户正在拖动主栏：由交互线程置位，插件的移动请求据此当场失败，不排队。
		void SetBarDragging(bool dragging) noexcept { barDragging_.store(dragging, std::memory_order_release); }
		[[nodiscard]] bool BarDragging() const noexcept { return barDragging_.load(std::memory_order_acquire); }
		// 执行者上线与退出。退出时队列里的动作以 Ended 结束，此后提交直接返回 Ended。
		// 退出返回后 wake 不会再被调用，也不在调用途中，它引用的对象可以销毁。不得在 wake 里调用退出。
		// wake 在提交者的线程上、中心的锁之外调用，只做唤醒。
		void OpenOwner(UiActionOwner owner, std::function<void()> wake);
		void CloseOwner(UiActionOwner owner);
		// 丢弃某个插件排队中的动作，不回报结果（插件已停止，不能再调用它）。返回丢弃的个数。
		std::size_t RemovePlugin(std::string_view pluginId);

		// 变化通知：在发布者的线程上、中心的锁之外调用。只有一个位置，后设的顶替先设的。
		void SetChangeListener(std::function<void(std::uint32_t changes)> listener);
		// 需要重新采样时的唤醒。
		void SetSampleWake(std::function<void()> wake);

	private:
		struct Owner
		{
			bool open = false;
			std::deque<UiAction> queue;
			std::shared_ptr<const std::function<void()>> wake;
		};
		void Notify(std::uint32_t changes) const;
		void RebuildWhiteboardLocked(std::uint32_t& changes);

		mutable std::mutex mutex_;
		UiSnapshot snapshot_;
		UiElementSet whiteboardBar_, whiteboardPager_;
		std::shared_ptr<const std::function<void(std::uint32_t)>> listener_;
		std::shared_ptr<const std::function<void()>> sampleWake_;
		mutable std::mutex actionMutex_;
		std::shared_mutex wakeMutex_; // 唤醒执行者期间共享持有，先于 actionMutex_ 取；退出时独占一次，等在途的唤醒结束
		std::array<Owner, static_cast<std::size_t>(UiActionOwner::Count)> owners_;
		std::array<std::atomic<std::uint32_t>, static_cast<std::size_t>(UiActionOwner::Count)> counts_{};
		std::atomic<bool> active_{ false }, barDragging_{ false };
		std::atomic<std::uint64_t> dirty_{ 1 };
	};

	// 进程级的那一份。故意不析构：退出时可能仍有被放弃的插件线程在访问它。
	[[nodiscard]] UiCenter& GlobalUiCenter() noexcept;
}

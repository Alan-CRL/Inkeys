module;

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

export module Inkeys.Display;

export namespace Inkeys::Display
{
	enum class ChangeReason : std::uint8_t
	{
		Startup,
		Display,
		Device,
		Settings,
		Manual,
		Taskbar,
		TaskbarVisibility,
	};

	enum class DisplayTopology : std::uint8_t
	{
		Unknown,
		Single,
		Extended,
		CloneOrMixed,
	};

	enum class EdidStatus : std::uint8_t
	{
		Unavailable,
		ReadFailed,
		ParseFailed,
		Parsed,
	};

	enum class PhysicalSizeUnavailableReason : std::uint8_t
	{
		None,
		SnapshotFallback,
		TopologyUnknown,
		CloneOrMixed,
		DisplayTargetAmbiguous,
		EdidUnavailable,
		EdidReadFailed,
		EdidParseFailed,
		MissingDimensions,
		DimensionsBelowMinimum,
	};

	struct EdidInfo
	{
		// valid 只表示原始 EDID 已解析成功，不代表物理尺寸可用于业务。
		bool valid = false;
		EdidStatus status = EdidStatus::Unavailable;
		std::uint8_t majorVersion = 0;
		std::uint8_t minorVersion = 0;
		std::wstring devicePath;
		std::wstring deviceId;
		std::vector<std::uint8_t> rawBytes;
		int rawPhysicalWidthCm = 0;
		int rawPhysicalHeightCm = 0;
		// 硬件身份字段，仅在 valid 时可信：制造商三字母、产品码、数字序列号与 0xFF 描述符文本序列号。
		std::wstring manufacturerId;
		std::uint16_t productCode = 0;
		std::uint32_t serialNumber = 0;
		std::wstring serialText;

		[[nodiscard]] std::wstring VersionText() const;
	};

	struct ActiveDisplayTargetInfo
	{
		LUID sourceAdapterId{};
		UINT32 sourceId = 0;
		LUID targetAdapterId{};
		UINT32 targetId = 0;
		std::wstring sourceDeviceName;
		std::wstring monitorDevicePath;
		std::wstring monitorFriendlyName;
		EdidInfo edid;
	};

	struct PhysicalSizeInfo
	{
		bool available = false;
		int widthCm = 0;
		int heightCm = 0;
		PhysicalSizeUnavailableReason unavailableReason =
			PhysicalSizeUnavailableReason::TopologyUnknown;
	};

	enum class TaskbarEdge : std::uint8_t
	{
		Unknown, Left, Top, Right, Bottom,
	};

	enum class TaskbarExposure : std::uint8_t
	{
		Unknown, Hidden, Raised,
	};

	struct TaskbarInfo
	{
		TaskbarEdge edge = TaskbarEdge::Unknown;
		bool autoHide = false;
		TaskbarExposure exposure = TaskbarExposure::Unknown;
		// 查询失败只保留同屏同几何的最后可信状态，不把 Unknown 当作已收起。
		TaskbarExposure lastKnownExposure = TaskbarExposure::Unknown;
		int dockTopPx = 0;
	};

	struct TaskbarOwnerInfo
	{
		HMONITOR monitor = nullptr;
		UINT edge = 0;
	};

	// owner 消息批次的纯状态机；旧 epoch/重复事件不能重启合并期限。
	class TaskbarEventBatch
	{
	public:
		void Reset(ULONG_PTR epoch = 0) noexcept;
		[[nodiscard]] bool Queue(ULONG_PTR epoch, bool structure) noexcept;
		void QueueFailed(ULONG_PTR epoch) noexcept;
		[[nodiscard]] bool BeginCoalescing(ULONG_PTR epoch) noexcept;
		[[nodiscard]] std::optional<bool> Consume(ULONG_PTR epoch) noexcept;
	private:
		ULONG_PTR epoch_ = 0;
		bool messageQueued_ = false;
		bool timerArmed_ = false;
		bool structurePending_ = false;
	};

	struct MonitorInfo
	{
		HMONITOR handle = nullptr;
		std::wstring deviceName;
		RECT bounds{};
		RECT workArea{};
		int pixelWidth = 0;
		int pixelHeight = 0;
		UINT effectiveDpiX = USER_DEFAULT_SCREEN_DPI;
		UINT effectiveDpiY = USER_DEFAULT_SCREEN_DPI;
		// 完整任务栏厚度（物理像素），0 表示本屏暂无可靠任务栏数据。
		int taskbarThicknessPx = 0;
		TaskbarInfo taskbar;
		DWORD orientation = DMDO_DEFAULT;
		bool primary = false;
		bool fallback = false;
		std::optional<std::size_t> targetIndex;
		EdidInfo edid;
		PhysicalSizeInfo physicalSize;
		// 跨运行稳定的显示器身份：EDID 型号/序列号优先，其次设备路径，最后设备名（弱身份）。
		// 同身份多块屏按虚拟桌面位置（先上后左）追加 "|2"、"|3"……
		std::wstring identity;
		bool identityWeak = false;
	};

	struct Snapshot
	{
		std::uint64_t generation = 0;
		std::vector<MonitorInfo> monitors;
		std::vector<ActiveDisplayTargetInfo> activeTargets;
		std::size_t primaryIndex = 0;
		RECT virtualBounds{};
		DisplayTopology topology = DisplayTopology::Unknown;
		bool fallback = false;

		[[nodiscard]] const MonitorInfo* Primary() const noexcept;
		[[nodiscard]] const MonitorInfo* Find(HMONITOR monitor) const noexcept;
		[[nodiscard]] const MonitorInfo* FindByIdentity(std::wstring_view identity) const noexcept;
		[[nodiscard]] bool SemanticallyEquals(const Snapshot& other) const;
	};

	// 显示器身份的纯计算输入；edid 为空或无效时依次退到设备路径、设备名。
	struct MonitorIdentityInput
	{
		const EdidInfo* edid = nullptr;
		std::wstring_view devicePath;
		std::wstring_view deviceName;
		RECT bounds{};
	};

	struct MonitorIdentity
	{
		std::wstring value;
		bool weak = false;
	};

	// 轻量拓扑采样：只含几何、有效 DPI 与主屏标记，供 5 秒兜底校验比较。
	struct TopologySample
	{
		RECT bounds{};
		UINT dpiX = 0;
		bool primary = false;
		// 设备名非空时逐屏对应比较，可察觉同尺寸同 DPI 的两块屏互换位置。
		std::wstring deviceName;
	};

	using SnapshotPtr = std::shared_ptr<const Snapshot>;
	using ChangeCallback = std::function<void(SnapshotPtr)>;

	class Subscription
	{
	public:
		Subscription() noexcept = default;
		~Subscription();
		Subscription(const Subscription&) = delete;
		Subscription& operator=(const Subscription&) = delete;
		Subscription(Subscription&& other) noexcept;
		Subscription& operator=(Subscription&& other) noexcept;

		void Reset() noexcept;
		[[nodiscard]] explicit operator bool() const noexcept { return state_ != nullptr; }

	private:
		explicit Subscription(std::shared_ptr<void> state) noexcept
			: state_(std::move(state)) {}
		std::shared_ptr<void> state_;
		friend Subscription Subscribe(ChangeCallback callback);
	};

	// 纯策略入口供无窗口测试与业务复用，不执行硬件查询。
	[[nodiscard]] EdidInfo ParseEdid(
		std::span<const std::uint8_t> bytes,
		std::wstring_view deviceId = {});
	[[nodiscard]] DisplayTopology ClassifyTopology(
		std::span<const ActiveDisplayTargetInfo> targets) noexcept;
	// 输出与输入一一对应；同身份的多块屏按 bounds 先 top 后 left 排序追加 "|2"、"|3"……
	// （'|' 不会出现在设备路径中，EDID 文本序列号里的 '%'、'|' 先可逆转义为 %25、%7C，保证序号不与原值混淆）。
	[[nodiscard]] std::vector<MonitorIdentity> ResolveMonitorIdentities(
		std::span<const MonitorIdentityInput> inputs);
	// 个数、每块屏的 bounds/DPI/主屏标记都能一一对应时返回 true（与枚举顺序无关）。
	[[nodiscard]] bool TopologyMatches(std::span<const TopologySample> live,
		const Snapshot& snapshot) noexcept;
	[[nodiscard]] PhysicalSizeInfo ResolvePhysicalSize(
		const EdidInfo& edid, DWORD orientation, DisplayTopology topology,
		bool uniqueTarget, bool fallback = false) noexcept;
	[[nodiscard]] std::wstring_view DisplayTopologyText(DisplayTopology topology) noexcept;
	[[nodiscard]] std::wstring_view EdidStatusText(EdidStatus status) noexcept;
	[[nodiscard]] std::wstring_view PhysicalSizeUnavailableReasonText(
		PhysicalSizeUnavailableReason reason) noexcept;

	// 共用任务栏纯计算；baseHeightDip 为主栏主体高度，不含阴影/透明余量。
	[[nodiscard]] int ResolveTaskbarThickness(const RECT& monitor,
		const RECT& taskbar, UINT edge) noexcept;
	[[nodiscard]] HMONITOR ResolveTaskbarOwner(const Snapshot& snapshot,
		const RECT& taskbar, UINT edge) noexcept;
	// 未知方向与已知方向共用候选规则；真实歧义无可信历史时返回空 owner。
	[[nodiscard]] TaskbarOwnerInfo ResolveTaskbarOwnerCandidate(const Snapshot& snapshot,
		const RECT& taskbar, std::optional<UINT> edge, bool autoHide,
		TaskbarOwnerInfo previous = {}) noexcept;
	[[nodiscard]] bool ApplyTaskbarSample(Snapshot& snapshot, HMONITOR owner,
		const RECT& taskbar, UINT edge) noexcept;
	[[nodiscard]] int ResolveTaskbarFullThickness(int sampleThicknessPx,
		int previousThicknessPx, bool autoHide, bool completeSample) noexcept;
	[[nodiscard]] TaskbarExposure ResolveTaskbarExposure(const RECT& monitor,
		const RECT& taskbar, int fullThicknessPx, UINT dpi,
		TaskbarExposure previous = TaskbarExposure::Unknown, bool visible = true) noexcept;
	[[nodiscard]] double ResolveDesktopBottomDockLine(const MonitorInfo& monitor) noexcept;
	[[nodiscard]] bool ShouldProtectTaskbarBottomEdge(const MonitorInfo& monitor) noexcept;
	// 启动预览仅查询几何、DPI 和任务栏；不创建 observer、不枚举 EDID。
	[[nodiscard]] std::optional<MonitorInfo> QueryTaskbarMonitorInfo(HMONITOR monitor) noexcept;
	enum class UiScaleBaseMode : int
	{
		Dpi = 0,
		TaskbarBasic = 1,
		TaskbarActual = 2,
	};
	[[nodiscard]] double ResolveUiScaleBase(UINT dpi, int taskbarThicknessPx,
		UINT primaryDpi, int primaryTaskbarThicknessPx,
		UiScaleBaseMode mode, double baseHeightDip = 80.0,
		double basicQuantityDip = 48.0) noexcept;
	[[nodiscard]] double ResolveUiScaleBase(const Snapshot& snapshot,
		const MonitorInfo& monitor, UiScaleBaseMode mode,
		double baseHeightDip = 80.0, double basicQuantityDip = 48.0) noexcept;
	// Mini 仅采样 DPI/任务栏；不枚举 EDID，也不发布正式快照。
	[[nodiscard]] double QueryUiScaleBase(HMONITOR monitor, UiScaleBaseMode mode,
		double baseHeightDip = 80.0, double basicQuantityDip = 48.0) noexcept;
	// 启动 Mini 阶段只查询目标屏的有效 DPI，不枚举拓扑/EDID，也不发布显示快照。
	[[nodiscard]] UINT QueryEffectiveDpi(HMONITOR monitor) noexcept;
	[[nodiscard]] bool Initialize();
	// 同线程消息重入只登记延后请求并返回 false；普通调用同步完成采样/发布。
	[[nodiscard]] bool Refresh(ChangeReason reason = ChangeReason::Manual);
	// 异步请求：只登记并投递给 observer 线程补采，不在调用线程枚举（供窗口过程中的 WM_DPICHANGED 等使用）。
	void RequestRefresh(ChangeReason reason) noexcept;
#ifdef INKEYS_DISPLAY_TESTING
	namespace Testing
	{
		struct RefreshHooks
		{
			std::function<std::optional<Snapshot>()> enumerate;
			std::function<void(Snapshot&, bool visibilityOnly)> sampleTaskbars;
		};
		// 仅替代硬件采样；测试仍经过生产 Refresh 的加锁、合并与发布路径。
		void SetRefreshHooks(const RefreshHooks* hooks) noexcept;
		[[nodiscard]] bool DrainDeferredRefresh();
		[[nodiscard]] bool HasDeferredRefresh() noexcept;
	}
#endif
	void Shutdown() noexcept;
	[[nodiscard]] SnapshotPtr GetSnapshot() noexcept;
	[[nodiscard]] Subscription Subscribe(ChangeCallback callback);
	[[nodiscard]] WNDPROC WindowProc() noexcept;
}

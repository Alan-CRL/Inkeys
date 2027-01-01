module;

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

export module Inkeys.Plugin.Host;

import Inkeys.Plugin.Manifest;
import Inkeys.Plugin.Catalog;
import Inkeys.Plugin.Guard;
import Inkeys.Plugin.Runtime;
import Inkeys.Plugin.Settings;
import Inkeys.Plugin.BarCatalog;

// 插件宿主胶合层：把清单、目录表、故障守卫、运行时接到 Inkeys 的配置、日志、多语言与启动序列上，
// 并给设置页提供只读快照。启动序列与设置页只和这一层打交道。
export namespace Inkeys::Plugin::Host
{
	// 与插件有关的命令行参数（都是两段式：参数名 + 值）。
	//   --plugin-dev-dir <目录>    开发加载：本次运行从该目录加载一个插件
	//   --plugin-safe-mode         安全模式：本次运行不加载任何插件
	struct Arguments
	{
		std::wstring developerDirectory;
		bool safeMode = false;
	};
	inline constexpr wchar_t DeveloperDirectoryArgument[] = L"--plugin-dev-dir";
	inline constexpr wchar_t SafeModeArgument[] = L"--plugin-safe-mode";
	[[nodiscard]] Arguments ReadCommandLine();

	// 启动阶段：处理上次会话留下的故障记录；组装内置插件（不看总开关）；总开关开着时再应用暂存更新、扫描第三方插件；
	// 按顺序加载并执行启动回调。crashRestart：本次启动是崩溃后的重启。suppress：启动序列要求本次不加载任何插件（含内置）。
	void Initialize(bool crashRestart, bool suppress);
	// 宿主启动完成。
	void NotifyReady() noexcept;
	// 宿主退出：限时通知各插件。
	void Shutdown() noexcept;
	// 插件窗口层级服务（inkeys.windows）接到窗口服务的那一组函数。
	[[nodiscard]] HostWindowFunctions WindowFunctions() noexcept;

	// ---- 给设置页的只读视图 ----
	enum class ItemState : std::uint8_t
	{
		Disabled,       // 未启用
		PendingRestart, // 已启用，重启后加载
		Loaded,         // 已加载
		Blocked,        // 不能加载，原因见 blocker
		AutoDisabled,   // 已被自动禁用，原因见 disableReason
		RuntimeFailed,  // 本次加载失败，原因见 runState
		Quarantined,    // 本次运行中出错，已停用（开发加载的插件不会被自动禁用，只显示这个状态）
		NotInstalled,   // 内置第三方插件还没有安装：视图里的占位条目，信息取自宿主自带的清单
	};

	struct ViewItem
	{
		std::string id;
		std::string name;         // 已按界面语言取好
		std::string description;
		std::string author;       // 各作者的名字，以英文逗号加空格连接；邮箱不进入视图
		std::string url;
		std::string version;      // 清单不可读时为空
		std::string sdk;
		std::string minHostVersion;
		std::vector<std::string> capabilities;
		std::optional<BarIcon> icon; // 清单 icon 指向的图标（SVG 或 PNG，校验规则同主栏组件图标）；没写或读不出时为空
		std::wstring directory;
		bool enabled = false;     // 配置里是否启用（内置插件恒为真）
		bool developer = false;   // 本次以开发方式加载
		bool builtin = false;     // 内置插件：编进宿主，始终运行，没有启用开关，总开关关闭时也在视图里
		bool updateSkipped = false;      // 本次启动时它的暂存更新被拒绝或已回滚：仍在用旧版本（只作说明，不改变状态）
		std::string updateSkippedDetail; // 没有应用的原因（文件名或系统错误）
		bool builtinIdTaken = false; // 第三方或开发目录的 ID 被内置插件占用（不区分大小写，与 blocker 无关）：设置归内置插件，详情页不给编辑
		// ---- 内置第三方插件（宿主自带安装版，见 Inkeys.Plugin.Builtin 的 BundledPlugins）----
		bool bundled = false;          // 这个 ID 有宿主自带的安装版（开发加载的条目不算）
		bool installed = true;         // 已装到插件目录；占位条目（ItemState::NotInstalled）为假
		std::string bundledVersion;    // 自带版本
		int bundledComparison = 0;     // 自带版本与本地版本相比：>0 自带更新（可升级），<0 自带更旧（可降级），0 相同或无法比较
		bool pendingUpdate = false;    // 插件目录里有暂存更新（.staged），下次启动时应用
		bool pendingUninstall = false; // 已请求卸载（插件正在运行，文件被占用），下次启动时删除
		bool packageBusy = false;      // 安装、卸载、升级或降级正在进行
		ItemState state = ItemState::Disabled;
		Blocker blocker = Blocker::None;
		ManifestError manifestError = ManifestError::None;
		RunState runState = RunState::Starting;
		std::uint32_t code = 0;
		std::string detail;       // blocker / runState 的补充信息
		std::optional<DisableReason> disableReason;
		std::string disableDetail;
	};

	struct View
	{
		bool moduleEnabled = false;         // 配置里的总开关
		SkipReason skip = SkipReason::None; // 本次启动整体跳过插件的原因
		bool scanned = false;               // 是否已经扫描过插件目录
		std::wstring root;                  // 插件根目录（Inkeys\Plugin），供“打开插件目录”使用
		std::vector<ViewItem> items;        // 内置插件在最前（按内置表顺序），其次开发加载的，其余按 ID 排序
		std::uint64_t revision = 0;
	};

	// 取当前视图。只做一次指针拷贝，可在渲染线程调用。
	[[nodiscard]] std::shared_ptr<const View> Snapshot();
	// 在后台重新扫描插件目录并刷新视图（进入插件页时调用）。
	void RequestRescan();

	// 以下两个函数只改内存里的配置并刷新视图，返回是否有变化；调用方负责把配置写盘。
	bool SetModuleEnabled(bool enabled);
	// 启用时会清掉该插件的自动禁用记录。
	bool SetPluginEnabled(const std::string& id, bool enabled);

	// ---- 插件的声明式设置项（设置页用）----
	// 声明与取值在 Inkeys.Plugin.Settings 的取值表里：扫描时读入，界面直接从那里取视图。
	// 前两个入口可在渲染线程调用，不读写磁盘，也不在调用线程上运行插件代码。
	// 用户改了某一项的值：写进取值表并通知插件（插件没在运行时只改值，它下次加载时读到）。
	// 返回值是否真的变了；变了的话调用方要排队调用 FlushPluginSettings 把取值写盘。
	bool SetPluginSetting(const std::string& pluginId, const std::string& itemId, const SettingValue& value);
	// 用户点了某个按钮项：通知插件。
	void ClickPluginSettingButton(const std::string& pluginId, const std::string& itemId);
	// 把某个插件的取值写盘。要写磁盘，只能在后台线程调用；失败时写一条日志并返回假。
	bool FlushPluginSettings(const std::string& pluginId) noexcept;

	// 插件属性页的“打开日志文件夹”：确认 <插件目录>\Logs 可以安全使用，不存在就建立，返回它的路径（末尾不带反斜杠）。
	// 做不到时写一条警告并返回空串。只碰一级目录，点击时在渲染线程上调用。
	[[nodiscard]] std::wstring PreparePluginLogDirectory(const ViewItem& item) noexcept;

	// ---- 内置第三方插件的安装、升级/降级与卸载（设置页用）----
	// 点击时先在渲染线程上调用 BeginPackageOperation 把条目标为“进行中”（不读写磁盘）；已在进行或不是内置第三方插件时返回假。
	// 随后由设置页的后台队列调用下面三个函数之一（要读写磁盘，不得在渲染线程调用），它们完成后重新扫描并清掉“进行中”。
	// 用户在确认框里取消时调用 CancelPackageOperation。
	bool BeginPackageOperation(const std::string& id);
	void CancelPackageOperation(const std::string& id);

	struct PackageResult
	{
		bool ok = false;
		bool deferred = false; // 插件本次运行中加载过、文件被占用：已安排在下次启动时生效
		std::string detail;    // 失败原因
	};
	// 安装：把自带安装版释放到 Inkeys\Plugin\<ID>\（保留已有的 Data\），并在内存里的配置中启用它；调用方负责写盘。
	PackageResult InstallBundled(const std::string& id);
	// 升级或降级：用自带安装版替换本地版本（Data\ 保留）。插件本次运行中加载过时留作暂存更新，下次启动时应用。
	PackageResult ReplaceWithBundled(const std::string& id);
	// 卸载：先在内存里的配置中关闭它（调用方负责写盘），再删除插件目录；keepData 为真时保留 Data\。
	// 插件本次运行中加载过时写下卸载标记，下次启动时（不论总开关是否开启）在加载之前删除。
	PackageResult UninstallBundled(const std::string& id, bool keepData);
}

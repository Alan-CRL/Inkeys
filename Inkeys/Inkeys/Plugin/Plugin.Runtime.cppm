module;

#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

export module Inkeys.Plugin.Runtime;

import Inkeys.Plugin.Manifest;
import Inkeys.Plugin.Guard;
import Inkeys.Plugin.Builtin;

// 插件运行时：加载插件 DLL、握手、给每个插件一条工作线程、分发生命周期回调与定时器、
// 在回调入口做故障隔离、退出时限时等待。
// 不依赖宿主的全局状态；需要的宿主能力由 RuntimeOptions 里的函数指针注入。
export namespace Inkeys::Plugin
{
	enum class LogLevel : std::uint8_t { Debug, Info, Warn, Error };

	struct LogRetention
	{
		int days = 0;         // 保留天数，0 为不限
		int maxMegabytes = 0; // 每个插件的日志总量上限，0 为不限
	};

	// 窗口层级（inkeys.windows）要用的宿主能力，由胶合层接到窗口服务；list 为空时宿主没有这项服务。
	// 除 list 外都不抛异常，并且都不等待插件窗口所在的线程。
	enum class HostWindowAnchor : std::uint8_t { Bar, Canvas, Drawing };
	struct HostWindow
	{
		std::wstring id;
		std::wstring title;
		HWND hwnd = nullptr;
		HWND owner = nullptr;
		RECT bounds{};
		std::uint32_t flags = 0;  // 取 abi.h 的 INKEYS_WINDOW_*
	};
	struct HostWindowFunctions
	{
		std::vector<HostWindow> (*list)() = nullptr; // 由上到下排列
		// 返回值直接交给插件；凭据号只在成功时有效。
		HRESULT (*attach)(std::string_view pluginId, HWND window, HostWindowAnchor anchor, std::uint64_t* token) noexcept = nullptr;
		HRESULT (*setAnchor)(std::uint64_t token, HostWindowAnchor anchor) noexcept = nullptr;
		std::uint32_t (*state)(std::uint64_t token) noexcept = nullptr; // 取 abi.h 的 INKEYS_ATTACH_*
		void (*detach)(std::uint64_t token) noexcept = nullptr;
		void (*detachPlugin)(std::string_view pluginId) noexcept = nullptr;
		HRESULT (*setFreezeExcluded)(std::string_view pluginId, HWND window, bool excluded) noexcept = nullptr;
		void (*removeFreezeExcluded)(std::string_view pluginId) noexcept = nullptr;
	};

	struct RuntimeOptions
	{
		std::filesystem::path root;       // 插件根目录（Inkeys\Plugin\）；会话记录文件也放在这里
		Version hostVersion;              // 宿主版本的数字部分
		std::wstring hostVersionString;   // 宿主完整版本串
		Architecture architecture = Architecture::X64;
		std::uint32_t osMajor = 0;
		std::uint32_t osMinor = 0;
		std::uint32_t osBuild = 0;
		std::wstring (*languageTag)() = nullptr;                          // 当前界面语言
		void (*log)(LogLevel, std::wstring_view) noexcept = nullptr;      // 写宿主日志（只有宿主自己产生的记录，插件写的不经过这里）
		// 插件自己的日志文件（inkeys.log）用的等级过滤与清理规则。为空时分别表示全部写入、不清理旧文件。
		bool (*logEnabled)(LogLevel) noexcept = nullptr;
		LogRetention (*logRetention)() noexcept = nullptr;
		void (*autoDisable)(const DisableRecord&) noexcept = nullptr;     // 运行期隔离后禁用该插件（改配置）
		// 插件不再运行时的清理，每个插件只调用一次：已停止、已隔离、加载、创建或启动失败时在该插件的工作线程上调用；
		// 到宿主退出时还没轮到的（例如退出回调超时的），由退出流程在主线程上补调。调用时运行时不持有任何锁。
		void (*pluginStopped)(std::string_view pluginId) noexcept = nullptr;
		HostWindowFunctions windows;                                      // 窗口层级；插件停止时由运行时收回
		std::uint32_t startupTimeoutMs = 5000;                            // 等待单个插件完成加载与启动回调的上限
	};

	struct LoadRequest
	{
		std::string id;
		std::filesystem::path directory;  // 插件目录
		std::filesystem::path entryPath;  // 原生入口 DLL 的绝对路径；托管插件为程序集的绝对路径
		bool developer = false;           // 以开发方式加载：不自动禁用；调试器附加时不施加时限
		// 托管插件（.NET 10）：entryPath 是程序集。按需启动运行时（Inkeys.Plugin.Managed），从生成的入口类取两个入口函数，
		// 其余流程与原生插件相同。
		bool managed = false;
		// 内置插件（编进宿主 exe）：与 entryPath 二选一。不调用 LoadLibraryExW，入口取自内置表；图标从资源读；
		// 出错照常隔离但不自动禁用；插件目录（directory）只在要用时才创建。
		const BuiltinPlugin* builtin = nullptr;
		std::string version;              // 清单里的插件版本，写进插件日志的文件头
	};

	enum class RunState : std::uint8_t
	{
		Starting,        // 工作线程已启动，尚未完成加载
		Loaded,          // 已加载，启动回调成功
		LoadFailed,      // LoadLibrary 失败或缺少导出函数，code 为系统错误码
		AbiMismatch,     // DLL 报告的接口版本不兼容
		CreateFailed,    // 创建插件对象失败，code 为 HRESULT
		StartupFailed,   // 启动回调返回失败，code 为 HRESULT
		StartupTimedOut, // 加载与启动回调超时（工作线程仍在继续）
		Quarantined,     // 回调里出错，已被隔离
		Stopped,         // 已完成退出回调
		RuntimeMissing,  // 托管插件：本架构没有 .NET 10 运行时，detail 为架构名
		RuntimeFailed,   // 托管插件：运行时启动失败，code 为错误码，detail 为出错的步骤
		BootstrapFailed, // 托管插件：宿主自带的引导程序集无法释放或初始化，code 为错误码，detail 为出错的步骤
		RuntimeTimedOut, // 托管插件：别的托管插件正在启动运行时，等结果超过了启动时限（只是本插件这次失败）
	};

	struct RunStatus
	{
		std::string id;
		RunState state = RunState::Starting;
		std::uint32_t code = 0;
		std::string detail;
		bool developer = false;
		bool builtin = false;
	};

	// 宿主实现的接口版本（取自 SDK 的接口头文件）。
	[[nodiscard]] Version HostAbiVersion() noexcept;

	// 按给定顺序逐个加载插件并执行启动回调。在主线程的启动序列里调用一次。
	void StartRuntime(const RuntimeOptions& options, const std::vector<LoadRequest>& requests);
	// 宿主启动完成：向已加载的插件投递就绪回调，不等待。
	void NotifyReady() noexcept;
	// 宿主退出：向已加载的插件投递退出回调，总共最多等待 timeoutMs。超时的插件线程直接放弃。
	void ShutdownRuntime(std::uint32_t timeoutMs) noexcept;
	[[nodiscard]] std::vector<RunStatus> RuntimeSnapshot();

	// 宿主内部入口：把一件事放进指定插件的工作队列，在它的工作线程上执行，出错时与其他回调一样隔离该插件。
	// event 里可以调用该插件的代码，但不要做可能抛出宿主异常的事（例如分配内存）——
	// 从里面抛出的 C++ 异常一律算作插件出错。可从任意线程调用。
	// 插件不在“已加载”状态（未加载完、加载失败、已隔离、已停止）或宿主已开始退出时返回假，event 不会执行。
	bool PostEvent(std::string_view pluginId, std::function<void()> event) noexcept;

	// 设置项事件（由设置页经宿主胶合层调用，可在任意线程）：投递到插件工作线程，调用它订阅的接收对象。
	// 取值由调用方先写进 Inkeys.Plugin.Settings 的取值表，这里只负责通知。
	// 插件不在运行时返回假；插件没有订阅时事件照常入队，轮到时什么也不做。
	bool NotifySettingChanged(std::string_view pluginId, std::string_view itemId) noexcept;
	bool NotifySettingButton(std::string_view pluginId, std::string_view itemId) noexcept;

	// ---- 会话记录 ----
	// 运行时在插件根目录为每个进程维护一份内存映射的会话记录（.session-<进程号>）：每次调用插件代码之前置位、之后清除。
	// 进程无论以何种方式结束（包括不经过崩溃处理器的快速失败），下次启动都能读到“当时正在执行哪个插件的代码”。
	// 文件名带进程号：重启时新旧进程会短暂并存，多开时也各用各的，互不抢占。
	inline constexpr wchar_t SessionFilePrefix[] = L".session-";

	struct PreviousSession
	{
		bool abnormal = false;                    // 上次会话没有正常退出
		std::vector<std::string> interruptedIds;  // 异常结束时正在执行回调的插件（开发加载的不计）
		std::optional<std::string> faultPluginId; // 崩溃处理器归因到的插件
		std::string faultDetail;                  // 归因详情：异常代码与地址
	};
	// 读出并删除已经结束的进程留下的全部会话记录，结果合并返回。仍被某个运行中的 Inkeys 进程占用的记录原样跳过。
	// 必须在 StartRuntime 之前调用。
	[[nodiscard]] PreviousSession TakePreviousSession(const std::filesystem::path& root);

	// ---- 供崩溃处理器在崩溃现场调用：不分配内存、不加锁、不做文件操作 ----
	// 出错线程是某个插件的工作线程，或出错地址落在某个插件 DLL 内时，把归因写进会话记录并返回真；
	// 否则记下“这是宿主自己的崩溃”，避免下次启动把恰好在执行回调的插件误判为责任方。
	// throwInfo：C++ 异常（0xE06D7363）时传异常记录的第三个参数（抛出信息的地址，位于抛出方的模块内），
	// 用来归因插件自建线程里未捕获的 C++ 异常——这类异常的出错地址总在系统库里；其余情况传空。
	bool RecordFaultFromCrash(std::uint32_t threadId, const void* address, std::uint32_t exceptionCode,
		const void* throwInfo = nullptr) noexcept;

	// 产品自检：从给定目录加载一个插件（连同内置插件，按第三方总开关关闭规划），走完加载、阶段回调、定时器、
	// 主栏组件的注册与点击、设置项的读写与事件、限时退出。返回失败项数。
	[[nodiscard]] int RunRuntimeSelfTest(const std::filesystem::path& pluginDirectory);
}

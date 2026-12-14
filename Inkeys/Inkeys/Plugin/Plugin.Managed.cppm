module;

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

export module Inkeys.Plugin.Managed;

// 托管插件（.NET 10）的运行时承载：按需启动运行时、释放并初始化宿主自带的引导程序集、从插件程序集取入口函数。
// 只进主工程。不依赖宿主的全局状态；日志由调用方（Inkeys.Plugin.Runtime）根据返回结果写。
// 一个进程只有一份运行时：第一次 EnsureRuntime 真正执行，结果（成功或失败）缓存到进程结束，之后不再重试。
export namespace Inkeys::Plugin::Managed
{
	enum class Status : std::uint8_t
	{
		Ready,
		RuntimeMissing,  // 本架构没有安装 .NET，或装了但没有 .NET 10；detail 为架构名
		RuntimeFailed,   // hostfxr 无法加载、缺导出，或运行时初始化、取委托失败；detail 为出错的步骤，code 为错误码
		BootstrapFailed, // 宿主自带的引导程序集无法释放或初始化；detail 为出错的步骤，code 为错误码
		TimedOut,        // 别的托管插件正在启动运行时，等结果超过了时限（只是本次调用的结果，不缓存）
	};

	struct StartResult
	{
		Status status = Status::RuntimeFailed;
		std::uint32_t code = 0;
		std::string detail;
		std::wstring message; // hostfxr 输出的英文说明（已截断），用于日志；可能为空
		bool fresh = false;   // 本次调用真正执行了启动（只有这一次需要写日志）
	};

	// 宿主的故障回调：引导程序集在插件自建线程或线程池上出现未处理异常时调用，参数是该插件加载上下文里某个程序集的完整路径
	// 与异常说明。宿主认出这是哪个插件并把它隔离时返回非 0（进程继续运行），否则返回 0（进程按 .NET 默认行为结束）。
	// 在出错的那条线程上调用，不是插件的工作线程；不得抛出异常。
	using FaultReporter = int(__stdcall*)(const wchar_t* assemblyPath, const wchar_t* description);

	// 启动运行时并初始化引导程序集。引导程序集释放到 root\.runtime\<hostVersion>\（内容相同不重写）。
	// 第一个调用者独占执行启动（不受时限，阻塞到启动结束）；其余调用者最多等 waitMs 毫秒（INFINITE 表示一直等），
	// 拿到同一结果，超时返回 TimedOut。可在任意线程调用。
	[[nodiscard]] StartResult EnsureRuntime(const std::filesystem::path& root, std::wstring_view hostVersion, FaultReporter reporter,
		std::uint32_t waitMs);

	// 运行时是否已在本进程里启动成功。
	[[nodiscard]] bool RuntimeStarted() noexcept;

	// 生成的入口类（C# SDK 的生成目标按 InkeysPluginClass 生成，作用等同 C++ 的 INKEYS_PLUGIN_ENTRY）。
	inline constexpr wchar_t EntryTypeName[] = L"Inkeys.Plugin.Generated.PluginEntry";
	inline constexpr wchar_t EntryGetAbiVersion[] = L"GetAbiVersion";
	inline constexpr wchar_t EntryCreate[] = L"Create";

	// 从托管程序集取一个 [UnmanagedCallersOnly] 静态方法的函数指针。typeName 是程序集限定的类型名（“类型, 程序集简单名”）。
	// 必须在 EnsureRuntime 成功之后调用；运行时没有启动时返回 E_UNEXPECTED。第一次调用会加载插件程序集
	// （执行它的模块初始化代码），调用方要把它放在故障隔离之内。返回 hostfxr / 运行时的 HRESULT。
	[[nodiscard]] int GetFunction(const wchar_t* assemblyPath, const wchar_t* typeName, const wchar_t* methodName, void** function) noexcept;
}

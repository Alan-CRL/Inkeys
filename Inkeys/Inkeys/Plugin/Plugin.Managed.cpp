module;

#include <windows.h>

// nethost 以静态库链接（Inkeys/additional/nethost/<架构>/libnethost.lib，与宿主同为 /MT）。
#define NETHOST_USE_AS_STATIC
#include "nethost/nethost.h"
#include "nethost/hostfxr.h"
#include "nethost/coreclr_delegates.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

module Inkeys.Plugin.Managed;

import Inkeys.Plugin.Catalog;

namespace Inkeys::Plugin::Managed
{
	namespace
	{
		namespace fs = std::filesystem;

		// hostfxr 的错误码（host_error_codes.h）。
		constexpr int FrameworkMissingFailure = static_cast<int>(0x80008096);
		constexpr int HostApiBufferTooSmall = static_cast<int>(0x80008098);

		constexpr wchar_t RuntimeDirectoryName[] = L".runtime";
		constexpr wchar_t BootstrapAssemblyFile[] = L"Inkeys.PluginBootstrap.dll";
		constexpr wchar_t BootstrapConfigFile[] = L"Inkeys.PluginBootstrap.runtimeconfig.json";
		constexpr wchar_t BootstrapAssemblyResource[] = L"PLUGIN_BOOTSTRAP_ASSEMBLY";
		constexpr wchar_t BootstrapConfigResource[] = L"PLUGIN_BOOTSTRAP_CONFIG";
		constexpr wchar_t BootstrapType[] = L"Inkeys.PluginBootstrap.Bootstrap, Inkeys.PluginBootstrap";
		constexpr wchar_t BootstrapInitialize[] = L"Initialize";
		constexpr std::size_t MaxMessageCharacters = 2000;

		// 引导程序集的入口：int __stdcall Initialize(void* reportFault)。
		using BootstrapInitializeFn = int(CORECLR_DELEGATE_CALLTYPE*)(void* reportFault);

		// ---- 进程级状态：故意不析构（被放弃的插件线程可能在进程结束前仍在用运行时）----
		// 首个调用者在锁外独占执行启动；其余调用者在条件变量上限时等待结果。
		enum class Phase : std::uint8_t { Idle, Running, Done };
		std::mutex startMutex;     // 保护 phase、cached
		std::condition_variable startDone;
		Phase phase = Phase::Idle;
		StartResult cached;
		std::wstring messages;     // 启动期间 hostfxr 的错误输出：只有执行启动的那一个线程读写（错误回调在它上面同步调用）
		std::atomic<load_assembly_and_get_function_pointer_fn> loadAssembly{ nullptr };
		std::vector<HANDLE>* pins = nullptr; // 释放出来的引导程序集文件的只读句柄，持有到进程结束，防止被替换

		const char* ArchitectureName() noexcept
		{
#if defined(_M_ARM64)
			return "arm64";
#elif defined(_M_X64)
			return "x64";
#else
			return "x86";
#endif
		}

		void HOSTFXR_CALLTYPE CollectError(const char_t* message)
		{
			// hostfxr 没有控制台可写（Inkeys 没有 stdout）：收集起来，由调用方写进日志。不得抛出异常。
			try
			{
				if (!message || messages.size() >= MaxMessageCharacters) return;
				messages.append(message, wcsnlen(message, MaxMessageCharacters - messages.size()));
				messages.push_back(L' ');
			}
			catch (...) {}
		}

		std::string StepDetail(const char* step, std::uint32_t code)
		{
			char text[64]{};
			std::snprintf(text, sizeof(text), "%s 0x%08X", step, code);
			return text;
		}

		StartResult Failure(Status status, std::uint32_t code, std::string detail)
		{
			StartResult result;
			result.status = status;
			result.code = code;
			result.detail = std::move(detail);
			return result;
		}

		// 目录名只留字母数字与 . - _，其余换成 _；末尾不能是点。宿主版本串形如 3.0.0-20261109a。
		std::wstring SafeVersionName(std::wstring_view version)
		{
			std::wstring name;
			for (const wchar_t c : version.substr(0, 64))
			{
				const bool keep = (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z')
					|| c == L'.' || c == L'-' || c == L'_';
				name.push_back(keep ? c : L'_');
			}
			while (!name.empty() && name.back() == L'.') name.pop_back();
			return name.empty() ? std::wstring(L"unknown") : name;
		}

		// 打开内容与 bytes 完全相同的普通文件，返回只读句柄（不允许别人写入或删除）；不存在或不同返回无效句柄。
		HANDLE OpenMatching(const fs::path& file, const unsigned char* bytes, DWORD size) noexcept
		{
			const HANDLE handle = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
				FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
			if (handle == INVALID_HANDLE_VALUE) return handle;
			BY_HANDLE_FILE_INFORMATION info{};
			LARGE_INTEGER actual{};
			bool same = GetFileInformationByHandle(handle, &info) != FALSE
				&& (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == 0
				&& GetFileSizeEx(handle, &actual) != FALSE && actual.QuadPart == size;
			unsigned char buffer[16 * 1024];
			for (DWORD offset = 0; same && offset < size;)
			{
				const DWORD count = (std::min)(static_cast<DWORD>(sizeof(buffer)), size - offset);
				DWORD read = 0;
				same = ReadFile(handle, buffer, count, &read, nullptr) != FALSE && read == count
					&& std::memcmp(buffer, bytes + offset, count) == 0;
				offset += count;
			}
			if (same) return handle;
			CloseHandle(handle);
			return INVALID_HANDLE_VALUE;
		}

		// 把 exe 里的一份 RCDATA 资源释放成 directory\fileName：内容已相同就不重写；否则写到同目录的临时文件再替换，
		// 失败时不截断原文件。成功后保留一个只读句柄到进程结束。返回系统错误码。
		DWORD PublishResource(const fs::path& directory, const wchar_t* resourceName, const wchar_t* fileName) noexcept
		{
			const HRSRC resource = FindResourceW(nullptr, resourceName, RT_RCDATA);
			if (!resource) return ERROR_RESOURCE_NAME_NOT_FOUND;
			const DWORD size = SizeofResource(nullptr, resource);
			const HGLOBAL loaded = LoadResource(nullptr, resource);
			const auto* bytes = loaded ? static_cast<const unsigned char*>(LockResource(loaded)) : nullptr;
			if (!bytes || size == 0) return ERROR_RESOURCE_DATA_NOT_FOUND;
			try
			{
				const fs::path target = directory / fileName;
				HANDLE pin = OpenMatching(target, bytes, size);
				if (pin == INVALID_HANDLE_VALUE)
				{
					const fs::path temporary = directory / (std::wstring(fileName) + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp");
					// 同名的残留（可能是链接）先删掉它本身，再独占新建，不顺着它写到别处。
					(void)DeleteFileW(temporary.c_str());
					const HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
					if (file == INVALID_HANDLE_VALUE) return GetLastError();
					DWORD written = 0;
					const bool wrote = WriteFile(file, bytes, size, &written, nullptr) != FALSE && written == size
						&& FlushFileBuffers(file) != FALSE;
					const DWORD writeError = wrote ? ERROR_SUCCESS : GetLastError();
					CloseHandle(file);
					if (!wrote)
					{
						(void)DeleteFileW(temporary.c_str());
						return writeError != ERROR_SUCCESS ? writeError : ERROR_WRITE_FAULT;
					}
					if (!MoveFileExW(temporary.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
					{
						const DWORD moveError = GetLastError();
						(void)DeleteFileW(temporary.c_str());
						// 同一版本的另一个 Inkeys 进程可能刚刚抢先写好并固定了同一个文件（它的只读句柄让这里替换失败）：
						// 内容与资源相同就照常固定并使用。
						pin = OpenMatching(target, bytes, size);
						if (pin == INVALID_HANDLE_VALUE) return moveError;
					}
					else pin = OpenMatching(target, bytes, size);
					if (pin == INVALID_HANDLE_VALUE) return ERROR_INVALID_DATA;
				}
				if (!pins) pins = new std::vector<HANDLE>();
				pins->push_back(pin);
				return ERROR_SUCCESS;
			}
			catch (...) { return ERROR_NOT_ENOUGH_MEMORY; }
		}

		// 释放引导程序集与它的 runtimeconfig.json。目录与文件都不得经过符号链接或目录联接。
		DWORD PublishBootstrap(const fs::path& root, std::wstring_view hostVersion, fs::path& directory)
		{
			const fs::path relative = fs::path(RuntimeDirectoryName) / SafeVersionName(hostVersion);
			directory = root / relative;
			for (const wchar_t* file : { BootstrapAssemblyFile, BootstrapConfigFile })
				if (CheckContainedPath(root, relative / file, fs::file_type::regular, true) != ContainedPath::Ok) return ERROR_CANT_ACCESS_FILE;
			std::error_code error;
			fs::create_directories(directory, error);
			if (error) return static_cast<DWORD>(error.value());
			// 目录刚建好（或本来就有）：再确认它的每一级都是真正的目录。
			if (CheckContainedPath(root, relative, fs::file_type::directory) != ContainedPath::Ok) return ERROR_CANT_ACCESS_FILE;
			if (const DWORD result = PublishResource(directory, BootstrapAssemblyResource, BootstrapAssemblyFile)) return result;
			return PublishResource(directory, BootstrapConfigResource, BootstrapConfigFile);
		}

		// 真正的启动过程。只由一个线程执行（phase 为 Running 期间），不持有 startMutex。
		StartResult Start(const fs::path& root, std::wstring_view hostVersion, FaultReporter reporter)
		{
			// 1. 引导程序集先释放：失败就不必碰 .NET。
			// 插件根目录本身是符号链接或目录联接时不在其中写文件（CheckContainedPath 只查它下面的各级），
			// 与内置插件基准目录的处理一致：失败并说明原因。
			{
				std::error_code rootError;
				const fs::file_type rootType = fs::symlink_status(root, rootError).type();
				if (rootType == fs::file_type::symlink || rootType == fs::file_type::junction)
				{
					messages = L"插件根目录是符号链接或目录联接，不在其中释放引导程序集：" + root.wstring();
					return Failure(Status::BootstrapFailed, ERROR_CANT_ACCESS_FILE, StepDetail("root-reparse", ERROR_CANT_ACCESS_FILE));
				}
			}
			fs::path directory;
			if (const DWORD error = PublishBootstrap(root, hostVersion, directory))
				return Failure(Status::BootstrapFailed, error, StepDetail("extract", error));

			// 2. 找 hostfxr：DOTNET_ROOT、注册表登记的位置、默认位置（ARM64 上的 x64 进程是 dotnet\x64）。找不到即本架构没装 .NET。
			std::vector<char_t> buffer(MAX_PATH);
			size_t size = buffer.size();
			int rc = get_hostfxr_path(buffer.data(), &size, nullptr);
			if (rc == HostApiBufferTooSmall)
			{
				buffer.resize(size);
				rc = get_hostfxr_path(buffer.data(), &size, nullptr);
			}
			if (rc != 0) return Failure(Status::RuntimeMissing, static_cast<std::uint32_t>(rc), ArchitectureName());

			const HMODULE hostfxr = LoadLibraryExW(buffer.data(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
			if (!hostfxr)
			{
				const DWORD error = GetLastError();
				return Failure(Status::RuntimeFailed, error, StepDetail("hostfxr", error));
			}
			// .NET 的原生库不支持卸载，hostfxr 加载后不再 FreeLibrary。
			const auto setErrorWriter = reinterpret_cast<hostfxr_set_error_writer_fn>(GetProcAddress(hostfxr, "hostfxr_set_error_writer"));
			const auto initialize = reinterpret_cast<hostfxr_initialize_for_runtime_config_fn>(
				GetProcAddress(hostfxr, "hostfxr_initialize_for_runtime_config"));
			const auto getDelegate = reinterpret_cast<hostfxr_get_runtime_delegate_fn>(GetProcAddress(hostfxr, "hostfxr_get_runtime_delegate"));
			const auto close = reinterpret_cast<hostfxr_close_fn>(GetProcAddress(hostfxr, "hostfxr_close"));
			if (!setErrorWriter || !initialize || !getDelegate || !close)
				return Failure(Status::RuntimeFailed, ERROR_PROC_NOT_FOUND, StepDetail("exports", ERROR_PROC_NOT_FOUND));

			// 3. 按引导程序集的 runtimeconfig（net10.0、Microsoft.NETCore.App、rollForward LatestPatch）初始化。
			//    错误回调按线程登记，只在这条线程上、启动期间有效。
			(void)setErrorWriter(CollectError);
			const fs::path config = directory / BootstrapConfigFile;
			hostfxr_handle context = nullptr;
			rc = initialize(config.c_str(), nullptr, &context);
			if (rc < 0 || !context)
			{
				// 初始化过的上下文必须关闭，否则以后的 initialize 会永久阻塞。
				if (context) (void)close(context);
				(void)setErrorWriter(nullptr);
				// 缺少 .NET 10（有别的版本、或连框架都没有）。
				if (rc == FrameworkMissingFailure)
					return Failure(Status::RuntimeMissing, static_cast<std::uint32_t>(rc), ArchitectureName());
				return Failure(Status::RuntimeFailed, static_cast<std::uint32_t>(rc), StepDetail("initialize", static_cast<std::uint32_t>(rc)));
			}
			void* function = nullptr;
			rc = getDelegate(context, hdt_load_assembly_and_get_function_pointer, &function);
			// 取到委托后运行时已经启动，上下文随即关闭（官方示例的做法）。
			(void)close(context);
			(void)setErrorWriter(nullptr);
			if (rc < 0 || !function)
				return Failure(Status::RuntimeFailed, static_cast<std::uint32_t>(rc), StepDetail("delegate", static_cast<std::uint32_t>(rc)));
			const auto load = reinterpret_cast<load_assembly_and_get_function_pointer_fn>(function);

			// 4. 初始化引导程序集：设置全进程的未处理异常处理器。
			void* entry = nullptr;
			const fs::path assembly = directory / BootstrapAssemblyFile;
			rc = load(assembly.c_str(), BootstrapType, BootstrapInitialize, UNMANAGEDCALLERSONLY_METHOD, nullptr, &entry);
			if (rc < 0 || !entry)
				return Failure(Status::BootstrapFailed, static_cast<std::uint32_t>(rc), StepDetail("load", static_cast<std::uint32_t>(rc)));
			const int initialized = reinterpret_cast<BootstrapInitializeFn>(entry)(reinterpret_cast<void*>(reporter));
			if (initialized < 0)
				return Failure(Status::BootstrapFailed, static_cast<std::uint32_t>(initialized), StepDetail("initialize", static_cast<std::uint32_t>(initialized)));

			loadAssembly.store(load, std::memory_order_release);
			StartResult result;
			result.status = Status::Ready;
			return result;
		}
	}

	StartResult EnsureRuntime(const fs::path& root, std::wstring_view hostVersion, FaultReporter reporter, std::uint32_t waitMs)
	{
		{
			std::unique_lock lock(startMutex);
			if (phase == Phase::Done) return cached;
			if (phase == Phase::Running)
			{
				// 别的托管插件正在启动运行时：限时等它的结果。超时只让本插件这次失败，不缓存为全局结果（首个线程仍在继续）。
				const auto finished = [] { return phase == Phase::Done; };
				if (waitMs == INFINITE) startDone.wait(lock, finished);
				else if (!startDone.wait_for(lock, std::chrono::milliseconds(waitMs), finished))
					return Failure(Status::TimedOut, WAIT_TIMEOUT, StepDetail("wait", WAIT_TIMEOUT));
				return cached;
			}
			phase = Phase::Running;
		}
		// 首个调用者在锁外独占执行启动：卡住时只卡住它自己，其余调用者按自己的时限放弃。
		StartResult result;
		messages.clear();
		try { result = Start(root, hostVersion, reporter); }
		catch (...) { result = Failure(Status::RuntimeFailed, ERROR_NOT_ENOUGH_MEMORY, StepDetail("host", ERROR_NOT_ENOUGH_MEMORY)); }
		try { result.message = messages; }
		catch (...) {}
		messages.clear();
		{
			std::scoped_lock lock(startMutex);
			cached = result;
			phase = Phase::Done;
		}
		startDone.notify_all();
		result.fresh = true;
		return result;
	}

	bool RuntimeStarted() noexcept
	{
		return loadAssembly.load(std::memory_order_acquire) != nullptr;
	}

	int GetFunction(const wchar_t* assemblyPath, const wchar_t* typeName, const wchar_t* methodName, void** function) noexcept
	{
		if (!function) return E_POINTER;
		*function = nullptr;
		if (!assemblyPath || !typeName || !methodName) return E_POINTER;
		const load_assembly_and_get_function_pointer_fn load = loadAssembly.load(std::memory_order_acquire);
		if (!load) return E_UNEXPECTED;
		// 每个程序集由运行时放进它自己的、不可卸载的加载上下文，按它的 .deps.json 解析依赖；同一程序集只加载一次。
		return load(assemblyPath, typeName, methodName, UNMANAGEDCALLERSONLY_METHOD, nullptr, function);
	}
}

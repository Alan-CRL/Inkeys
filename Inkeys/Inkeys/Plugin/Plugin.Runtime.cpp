module;

#include <windows.h>
#include <malloc.h>

#include "InkeysPluginSDK/include/inkeys/plugin/abi.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

module Inkeys.Plugin.Runtime;

import Inkeys.Plugin.Manifest;
import Inkeys.Plugin.Catalog;
import Inkeys.Plugin.Guard;

namespace Inkeys::Plugin
{
	namespace
	{
		namespace fs = std::filesystem;
		using Clock = std::chrono::steady_clock;

		constexpr DWORD CppExceptionCode = 0xE06D7363;  // MSVC 的 C++ 异常
		constexpr std::size_t MaxLogCharacters = 4000;
		constexpr std::uint32_t MinTimerIntervalMs = 10;
		constexpr std::size_t MaxPlugins = 64;          // 归因表容量；超出的插件仍可运行，只是崩溃时无法按线程归因
		constexpr std::size_t MaxIdBytes = 129;

		struct Instance;

		// ---- 全局状态：进程存活期间一直有效，故意不析构（退出时可能仍有被放弃的插件线程在跑）----
		struct RuntimeState
		{
			RuntimeOptions options;
			std::mutex mutex;                               // 保护 instances
			std::vector<std::unique_ptr<Instance>> instances;
			std::uintptr_t hostBase = 0;                    // 宿主 exe 模块的地址范围
			std::uintptr_t hostEnd = 0;
		};
		RuntimeState* state = nullptr;

		// 崩溃归因表：崩溃现场只能做无锁的只读访问，所以用定长数组加原子计数。下标与会话记录的槽位一致。
		struct FaultSlot
		{
			std::atomic<std::uint32_t> threadId{ 0 };
			std::atomic<std::uintptr_t> moduleBase{ 0 };
			std::atomic<std::uintptr_t> moduleEnd{ 0 };
		};
		FaultSlot faultSlots[MaxPlugins];
		std::atomic<std::size_t> faultSlotCount{ 0 };

		// ---- 会话记录：内存映射文件的固定布局，只能追加字段，不能改动已有字段 ----
		constexpr std::uint32_t SessionMagic = 0x53504B49; // "IKPS"
		constexpr std::uint32_t SessionVersion = 1;
		constexpr LONG VerdictNone = 0;      // 崩溃处理器没有运行过
		constexpr LONG VerdictHostCrash = 1; // 崩溃处理器运行过，且不是任何插件的责任
		constexpr LONG VerdictPlugin = 2;    // 崩溃处理器已归因到 faultSlot 指向的插件
		struct SessionSlot
		{
			char id[132];              // 插件 ID，以 0 结尾（长度上限 128，补齐到 4 的倍数）
			volatile LONG inCallback;  // 非 0：正在执行该插件的代码
			LONG developer;            // 非 0：以开发方式加载，不参与自动禁用
		};
		struct SessionFile
		{
			std::uint32_t magic;
			std::uint32_t version;
			volatile LONG cleanExit;   // 非 0：宿主正常走完了退出流程
			volatile LONG verdict;
			volatile LONG faultSlot;
			volatile LONG faultCode;
			volatile LONGLONG faultAddress;
			std::uint32_t slotCount;
			std::uint32_t reserved;
			SessionSlot slots[MaxPlugins];
		};
		SessionFile* session = nullptr; // 映射视图；建立失败时为空，此时不做会话跟踪

		// 进程级的阶段标志。启动超时的插件可能在这些时刻之后才完成加载，靠它们补上该有的通知。
		std::atomic<bool> readyNotified{ false }; // 宿主已经发过“就绪”
		std::atomic<bool> shuttingDown{ false };  // 宿主已经开始退出
		std::atomic<bool> closed{ false };        // 退出等待已结束：此后被放弃的插件线程不得再进入宿主

		void Log(LogLevel level, const std::wstring& text) noexcept
		{
			// 退出等待结束后宿主的日志等设施随时可能被收尾，被放弃的线程不再写日志。
			if (closed.load(std::memory_order_acquire)) return;
			if (state && state->options.log) state->options.log(level, text);
		}

		// UTF-8 转 UTF-16，用于把 ID、文件名、详情拼进日志行。
		std::wstring Widen(std::string_view text)
		{
			if (text.empty()) return {};
			const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
			if (length <= 0) return {};
			std::wstring wide(static_cast<std::size_t>(length), L'\0');
			MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), length);
			return wide;
		}

		// 文件名的 UTF-8 形式。path::string() 用的是本地代码页，遇到无法表示的字符会抛异常。
		std::string Utf8FileName(const fs::path& file)
		{
			const std::u8string name = file.filename().u8string();
			return std::string(name.begin(), name.end());
		}

		// 模块在内存里的地址范围：直接读 PE 头，不依赖 psapi。
		bool ModuleRange(HMODULE module, std::uintptr_t& base, std::uintptr_t& end) noexcept
		{
			if (!module) return false;
			const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(module);
			if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
			const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const BYTE*>(module) + dos->e_lfanew);
			if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
			base = reinterpret_cast<std::uintptr_t>(module);
			end = base + nt->OptionalHeader.SizeOfImage;
			return true;
		}

		// ---- 宿主提供给插件的接口对象 ----
		class StringObject final : public IInkeysString
		{
		public:
			explicit StringObject(std::wstring text) : text_(std::move(text)) {}
			HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override
			{
				if (!object) return E_POINTER;
				if (IsEqualIID(iid, __uuidof(IUnknown)) || IsEqualIID(iid, __uuidof(IInkeysString)))
				{
					*object = static_cast<IInkeysString*>(this);
					AddRef();
					return S_OK;
				}
				*object = nullptr;
				return E_NOINTERFACE;
			}
			ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
			ULONG STDMETHODCALLTYPE Release() override
			{
				const ULONG remaining = --references_;
				if (remaining == 0) delete this;
				return remaining;
			}
			const wchar_t* STDMETHODCALLTYPE Data() override { return text_.c_str(); }
			std::uint32_t STDMETHODCALLTYPE Length() override { return static_cast<std::uint32_t>(text_.size()); }

		private:
			std::atomic<ULONG> references_{ 1 };
			const std::wstring text_;
		};

		HRESULT ReturnString(IInkeysString** out, std::wstring text) noexcept
		{
			if (!out) return E_POINTER;
			*out = nullptr;
			try { *out = new StringObject(std::move(text)); }
			catch (...) { return E_OUTOFMEMORY; }
			return S_OK;
		}

		// 服务对象随插件实例一起存活到进程结束，引用计数不起实际作用。
		template <typename Interface>
		class ServiceBase : public Interface
		{
		public:
			HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override
			{
				if (!object) return E_POINTER;
				if (IsEqualIID(iid, __uuidof(IUnknown)) || IsEqualIID(iid, __uuidof(Interface)))
				{
					*object = static_cast<Interface*>(this);
					return S_OK;
				}
				*object = nullptr;
				return E_NOINTERFACE;
			}
			ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
			ULONG STDMETHODCALLTYPE Release() override { return 1; }
			Instance* owner = nullptr;
		};

		class LogService final : public ServiceBase<IInkeysLog>
		{
		public:
			HRESULT STDMETHODCALLTYPE Write(std::uint32_t level, const wchar_t* message) override;
		};
		class PathsService final : public ServiceBase<IInkeysPaths>
		{
		public:
			HRESULT STDMETHODCALLTYPE GetPluginDirectory(IInkeysString** path) override;
			HRESULT STDMETHODCALLTYPE GetDataDirectory(IInkeysString** path) override;
		};
		class TasksService final : public ServiceBase<IInkeysTasks>
		{
		public:
			HRESULT STDMETHODCALLTYPE Post(IInkeysCallback* callback) override;
			HRESULT STDMETHODCALLTYPE SetTimer(std::uint32_t intervalMs, std::uint32_t flags,
				IInkeysCallback* callback, std::uint64_t* timerId) override;
			HRESULT STDMETHODCALLTYPE CancelTimer(std::uint64_t timerId) override;
		};
		class HostInfoService final : public ServiceBase<IInkeysHostInfo>
		{
		public:
			HRESULT STDMETHODCALLTYPE GetHostVersion(std::uint32_t* major, std::uint32_t* minor, std::uint32_t* patch) override;
			HRESULT STDMETHODCALLTYPE GetHostVersionString(IInkeysString** version) override;
			HRESULT STDMETHODCALLTYPE GetArchitecture(std::uint32_t* architecture) override;
			HRESULT STDMETHODCALLTYPE GetSystemVersion(std::uint32_t* major, std::uint32_t* minor, std::uint32_t* build) override;
			HRESULT STDMETHODCALLTYPE GetLanguage(IInkeysString** languageTag) override;
		};
		class HostObject final : public ServiceBase<IInkeysHost>
		{
		public:
			HRESULT STDMETHODCALLTYPE QueryService(const wchar_t* name, std::uint32_t version, REFIID iid, void** service) override;
			HRESULT STDMETHODCALLTYPE GetPluginId(IInkeysString** id) override;
			HRESULT STDMETHODCALLTYPE GetAbiVersion(InkeysPluginAbiVersion* version) override;
		};

		// ---- 工作线程上的待办 ----
		enum class ItemKind : std::uint8_t { Callback, Stage, Shutdown };
		struct Item
		{
			ItemKind kind = ItemKind::Callback;
			IInkeysCallback* callback = nullptr; // Callback：已 AddRef，执行后释放
			std::uint32_t value = 0;             // Stage：阶段编号；Shutdown：留给回调的毫秒数
		};
		struct Timer
		{
			std::uint64_t id = 0;
			Clock::time_point due;
			std::chrono::milliseconds interval{ 0 };
			bool repeat = false;
			IInkeysCallback* callback = nullptr; // 已 AddRef
		};

		struct Instance
		{
			std::string id;
			std::wstring wideId;
			fs::path directory;
			fs::path dataDirectory;
			fs::path entryPath;
			bool developer = false;

			std::mutex mutex;                    // 保护 queue、timers、releases、状态说明
			std::condition_variable wake;
			std::deque<Item> queue;
			std::vector<Timer> timers;
			std::vector<IInkeysCallback*> releases; // 等待在工作线程上释放的回调对象
			std::uint64_t nextTimerId = 1;
			bool acceptWork = false;             // 插件对象创建成功之后才接受投递
			bool shutdownPosted = false;         // 退出回调已经入队（只入队一次）
			std::atomic<bool> readyQueued{ false }; // 就绪回调已经入队（只入队一次）

			std::atomic<RunState> runState{ RunState::Starting };
			std::atomic<std::uint32_t> code{ 0 };
			std::string detail;

			HMODULE module = nullptr;
			std::uintptr_t moduleBase = 0;
			std::uintptr_t moduleEnd = 0;
			IInkeysPlugin* plugin = nullptr;
			FaultSlot* slot = nullptr;
			SessionSlot* sessionSlot = nullptr;
			HANDLE startupDone = nullptr;        // 加载与启动回调结束（无论成败）
			HANDLE shutdownDone = nullptr;       // 退出回调结束，或线程已不再运行

			HostObject host;
			LogService log;
			PathsService paths;
			TasksService tasks;
			HostInfoService hostInfo;
		};

		void SetOutcome(Instance& instance, RunState runState, std::uint32_t code, std::string detail = {})
		{
			{
				std::scoped_lock lock(instance.mutex);
				instance.detail = std::move(detail);
			}
			instance.code.store(code, std::memory_order_release);
			instance.runState.store(runState, std::memory_order_release);
		}

		// ---- 故障隔离：调用插件代码的唯一入口 ----
		struct FaultInfo
		{
			DWORD code = 0;
			const void* address = nullptr;
		};

		int FaultFilter(const EXCEPTION_POINTERS* pointers, FaultInfo* info) noexcept
		{
			const DWORD code = pointers->ExceptionRecord->ExceptionCode;
			// 断点与单步是给调试器的，不能吞。
			if (code == EXCEPTION_BREAKPOINT || code == EXCEPTION_SINGLE_STEP) return EXCEPTION_CONTINUE_SEARCH;
			const auto address = reinterpret_cast<std::uintptr_t>(pointers->ExceptionRecord->ExceptionAddress);
			// 出错点在宿主自己的代码里（插件给宿主服务传了坏参数等）：不拦，照常走宿主的崩溃流程。
			// 此时宿主可能正持有自己的锁，硬吞下去会留下死锁或半截状态。
			// C++ 异常的抛出点总在系统库里，按地址判断没有意义，一律视为插件抛出的。
			if (code != CppExceptionCode && state && address >= state->hostBase && address < state->hostEnd)
				return EXCEPTION_CONTINUE_SEARCH;
			info->code = code;
			info->address = pointers->ExceptionRecord->ExceptionAddress;
			return EXCEPTION_EXECUTE_HANDLER;
		}

		// 带结构化异常处理的函数里不能有需要析构的局部对象，所以单独成函数，参数只用指针。
		bool InvokeGuarded(void (*thunk)(void*), void* context, FaultInfo* info) noexcept
		{
			__try
			{
				thunk(context);
				return true;
			}
			__except (FaultFilter(GetExceptionInformation(), info))
			{
				return false;
			}
		}

		// 调用插件代码的统一入口：在会话记录里标出“正在执行这个插件的代码”，再做故障隔离。
		// 两次原子写的开销可以忽略；标志留在映射文件里，进程被直接结束时也不会丢。
		bool Guarded(Instance& instance, void (*thunk)(void*), void* context, FaultInfo* info) noexcept
		{
			if (instance.sessionSlot) InterlockedExchange(&instance.sessionSlot->inCallback, 1);
			const bool completed = InvokeGuarded(thunk, context, info);
			// 被隔离的插件也清掉标志：它已经在本次会话里处理过了，不需要下次启动再处理一遍。
			if (instance.sessionSlot) InterlockedExchange(&instance.sessionSlot->inCallback, 0);
			return completed;
		}

		std::string DescribeFault(const Instance& instance, const FaultInfo& info)
		{
			char text[160]{};
			const auto address = reinterpret_cast<std::uintptr_t>(info.address);
			if (address >= instance.moduleBase && address < instance.moduleEnd)
				std::snprintf(text, sizeof(text), "0x%08lX @ %s+0x%llX", static_cast<unsigned long>(info.code),
					Utf8FileName(instance.entryPath).c_str(), static_cast<unsigned long long>(address - instance.moduleBase));
			else
				std::snprintf(text, sizeof(text), "0x%08lX @ 0x%llX", static_cast<unsigned long>(info.code),
					static_cast<unsigned long long>(address));
			return text;
		}

		// 隔离：停止向该插件派发任何回调，并把它禁用。此后不再调用它的任何代码（包括 Release）。
		void Quarantine(Instance& instance, const FaultInfo& info)
		{
			// 栈溢出被接住之后保护页已经用掉，先恢复它，这条线程收尾时才有正常的栈可用。
			if (info.code == EXCEPTION_STACK_OVERFLOW) (void)_resetstkoflw();
			// 宿主已经结束退出等待：这条线程本就是被放弃的，不再碰宿主的任何设施。
			if (closed.load(std::memory_order_acquire))
			{
				instance.runState.store(RunState::Quarantined, std::memory_order_release);
				return;
			}
			const std::string detail = DescribeFault(instance, info);
			{
				std::scoped_lock lock(instance.mutex);
				instance.acceptWork = false;
				instance.queue.clear();
				instance.timers.clear();
				instance.releases.clear();
			}
			SetOutcome(instance, RunState::Quarantined, info.code, detail);
			Log(LogLevel::Error, L"插件 " + instance.wideId + L" 在回调中出错，已停用：" + Widen(detail));
			// 以开发方式加载的插件不自动禁用，方便反复调试。
			if (!instance.developer && state->options.autoDisable)
				state->options.autoDisable({ instance.id, DisableReason::FaultIsolated, detail });
		}

		// 各个调用点的参数包。thunk 里不做任何可能抛出宿主异常的事。
		struct LoadCall { const wchar_t* path; HMODULE module; DWORD error; };
		void LoadThunk(void* context)
		{
			auto* call = static_cast<LoadCall*>(context);
			// 依赖 DLL 从插件自己的目录解析；这个标志在 Windows 7 上可用。
			call->module = LoadLibraryExW(call->path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
			call->error = call->module ? ERROR_SUCCESS : GetLastError();
		}
		struct AbiCall { InkeysPluginGetAbiVersionFn function; InkeysPluginAbiVersion version; };
		void AbiThunk(void* context)
		{
			auto* call = static_cast<AbiCall*>(context);
			call->function(&call->version);
		}
		struct CreateCall { InkeysPluginCreateFn function; IInkeysHost* host; IInkeysPlugin* plugin; HRESULT result; };
		void CreateThunk(void* context)
		{
			auto* call = static_cast<CreateCall*>(context);
			call->result = call->function(call->host, &call->plugin);
		}
		struct StageCall { IInkeysPlugin* plugin; std::uint32_t value; HRESULT result; };
		void StageThunk(void* context)
		{
			auto* call = static_cast<StageCall*>(context);
			call->result = call->plugin->OnStage(call->value);
		}
		void ShutdownThunk(void* context)
		{
			auto* call = static_cast<StageCall*>(context);
			call->result = call->plugin->OnShutdown(call->value);
		}
		struct CallbackCall { IInkeysCallback* callback; bool invoke; bool release; };
		void CallbackThunk(void* context)
		{
			auto* call = static_cast<CallbackCall*>(context);
			if (call->invoke) (void)call->callback->Invoke();
			if (call->release) call->callback->Release();
		}

		// 加载 DLL、握手、创建插件对象、执行启动回调。返回是否进入正常运行。
		bool Bootstrap(Instance& instance)
		{
			FaultInfo fault;

			LoadCall load{ instance.entryPath.c_str(), nullptr, ERROR_SUCCESS };
			if (!Guarded(instance, LoadThunk, &load, &fault)) { Quarantine(instance, fault); return false; }
			if (!load.module)
			{
				SetOutcome(instance, RunState::LoadFailed, load.error);
				Log(LogLevel::Error, L"插件 " + instance.wideId + L" 加载失败，系统错误码 " + std::to_wstring(load.error));
				return false;
			}
			instance.module = load.module;
			if (ModuleRange(load.module, instance.moduleBase, instance.moduleEnd) && instance.slot)
			{
				instance.slot->moduleEnd.store(instance.moduleEnd, std::memory_order_release);
				instance.slot->moduleBase.store(instance.moduleBase, std::memory_order_release);
			}

			const auto getAbi = reinterpret_cast<InkeysPluginGetAbiVersionFn>(
				GetProcAddress(load.module, INKEYS_PLUGIN_EXPORT_GET_ABI_VERSION));
			const auto create = reinterpret_cast<InkeysPluginCreateFn>(
				GetProcAddress(load.module, INKEYS_PLUGIN_EXPORT_CREATE));
			if (!getAbi || !create)
			{
				SetOutcome(instance, RunState::LoadFailed, ERROR_PROC_NOT_FOUND, "export");
				Log(LogLevel::Error, L"插件 " + instance.wideId + L" 缺少入口导出函数");
				return false;
			}

			// 调用任何业务函数之前先核对 DLL 自己报告的接口版本。
			AbiCall abi{ getAbi, {} };
			abi.version.size = sizeof(InkeysPluginAbiVersion);
			if (!Guarded(instance, AbiThunk, &abi, &fault)) { Quarantine(instance, fault); return false; }
			const Version pluginAbi{ abi.version.major, abi.version.minor, abi.version.patch };
			if (CheckAbi(pluginAbi, HostAbiVersion()) != AbiCompatibility::Compatible)
			{
				SetOutcome(instance, RunState::AbiMismatch, 0, FormatVersion(pluginAbi));
				Log(LogLevel::Error, L"插件 " + instance.wideId + L" 的接口版本 " + Widen(FormatVersion(pluginAbi)) + L" 与宿主不兼容");
				return false;
			}

			CreateCall created{ create, &instance.host, nullptr, E_FAIL };
			if (!Guarded(instance, CreateThunk, &created, &fault)) { Quarantine(instance, fault); return false; }
			if (FAILED(created.result) || !created.plugin)
			{
				SetOutcome(instance, RunState::CreateFailed, static_cast<std::uint32_t>(created.result));
				Log(LogLevel::Error, L"插件 " + instance.wideId + L" 创建失败");
				return false;
			}
			instance.plugin = created.plugin;
			{
				std::scoped_lock lock(instance.mutex);
				instance.acceptWork = true; // 启动回调里就可以投递任务与设定时器
			}

			StageCall startup{ instance.plugin, INKEYS_STAGE_STARTUP, E_FAIL };
			if (!Guarded(instance, StageThunk, &startup, &fault)) { Quarantine(instance, fault); return false; }
			if (FAILED(startup.result))
			{
				{
					std::scoped_lock lock(instance.mutex);
					instance.acceptWork = false;
				}
				SetOutcome(instance, RunState::StartupFailed, static_cast<std::uint32_t>(startup.result));
				Log(LogLevel::Error, L"插件 " + instance.wideId + L" 的启动回调返回失败");
				return false;
			}
			SetOutcome(instance, RunState::Loaded, 0);
			Log(LogLevel::Info, L"插件 " + instance.wideId + L" 已加载");
			return true;
		}

		// 工作线程主循环：依次处理待释放的回调、排队的待办、到期的定时器。
		void RunLoop(Instance& instance)
		{
			FaultInfo fault;
			std::unique_lock lock(instance.mutex);
			while (true)
			{
				if (!instance.releases.empty())
				{
					CallbackCall call{ instance.releases.back(), false, true };
					instance.releases.pop_back();
					lock.unlock();
					if (!Guarded(instance, CallbackThunk, &call, &fault)) { Quarantine(instance, fault); return; }
					lock.lock();
					continue;
				}
				if (!instance.queue.empty())
				{
					const Item item = instance.queue.front();
					instance.queue.pop_front();
					lock.unlock();
					if (item.kind == ItemKind::Callback)
					{
						CallbackCall call{ item.callback, true, true };
						if (!Guarded(instance, CallbackThunk, &call, &fault)) { Quarantine(instance, fault); return; }
					}
					else if (item.kind == ItemKind::Stage)
					{
						StageCall call{ instance.plugin, item.value, E_FAIL };
						if (!Guarded(instance, StageThunk, &call, &fault)) { Quarantine(instance, fault); return; }
						if (FAILED(call.result))
						{
							// 接口约定：阶段回调返回失败表示插件无法继续工作，停止向它派发后续回调并标为出错。
							{
								std::scoped_lock relock(instance.mutex);
								instance.acceptWork = false;
							}
							SetOutcome(instance, RunState::StartupFailed, static_cast<std::uint32_t>(call.result));
							Log(LogLevel::Error, L"插件 " + instance.wideId + L" 的阶段回调返回失败，已停止向它派发回调");
							return;
						}
					}
					else
					{
						StageCall call{ instance.plugin, item.value, E_FAIL };
						const bool completed = Guarded(instance, ShutdownThunk, &call, &fault);
						if (!completed) { Quarantine(instance, fault); return; }
						{
							std::scoped_lock relock(instance.mutex);
							instance.acceptWork = false;
						}
						SetOutcome(instance, RunState::Stopped, 0);
						return; // 退出回调之后不再派发任何东西
					}
					lock.lock();
					continue;
				}

				// 找最早到期的定时器。
				const auto now = Clock::now();
				auto earliest = instance.timers.end();
				for (auto timer = instance.timers.begin(); timer != instance.timers.end(); ++timer)
					if (earliest == instance.timers.end() || timer->due < earliest->due) earliest = timer;
				if (earliest != instance.timers.end() && earliest->due <= now)
				{
					CallbackCall call{ earliest->callback, true, false };
					if (earliest->repeat)
					{
						// 落后太多时不补发，从现在起重新计时。
						earliest->due += earliest->interval;
						if (earliest->due <= now) earliest->due = now + earliest->interval;
					}
					else
					{
						call.release = true; // 一次性定时器：触发后释放回调对象
						instance.timers.erase(earliest);
					}
					lock.unlock();
					if (!Guarded(instance, CallbackThunk, &call, &fault)) { Quarantine(instance, fault); return; }
					lock.lock();
					continue;
				}
				if (earliest != instance.timers.end()) instance.wake.wait_until(lock, earliest->due);
				else instance.wake.wait(lock);
			}
		}

		// 给插件排入“就绪”回调，整个生命周期只排一次。
		void QueueReady(Instance& instance) noexcept
		{
			if (instance.readyQueued.exchange(true, std::memory_order_acq_rel)) return;
			try
			{
				std::scoped_lock lock(instance.mutex);
				instance.queue.push_back({ ItemKind::Stage, nullptr, INKEYS_STAGE_READY });
			}
			catch (...) { return; }
			instance.wake.notify_one();
		}

		// 给插件排入退出回调，只排一次。返回这次调用是否真的排入了。
		bool QueueShutdown(Instance& instance, std::uint32_t deadlineMs) noexcept
		{
			try
			{
				std::scoped_lock lock(instance.mutex);
				if (instance.shutdownPosted) return false;
				instance.shutdownPosted = true;
				instance.queue.push_back({ ItemKind::Shutdown, nullptr, deadlineMs });
			}
			catch (...) { return false; }
			instance.wake.notify_one();
			return true;
		}

		std::uint32_t shutdownDeadlineMs = 0; // ShutdownRuntime 定下的、留给退出回调的毫秒数

		void ThreadMain(Instance* instance)
		{
			if (instance->slot) instance->slot->threadId.store(GetCurrentThreadId(), std::memory_order_release);
			const bool running = Bootstrap(*instance);
			SetEvent(instance->startupDone);
			if (running)
			{
				// 启动超时的插件到这里才算加载完：宿主若已发过就绪或已开始退出，在这里补上。
				if (readyNotified.load(std::memory_order_acquire)) QueueReady(*instance);
				if (shuttingDown.load(std::memory_order_acquire)) (void)QueueShutdown(*instance, shutdownDeadlineMs);
				RunLoop(*instance);
			}
			// 线程号可能被系统复用：线程结束前从归因表里抹掉，免得以后宿主线程的崩溃被算到这个插件头上。
			if (instance->slot) instance->slot->threadId.store(0, std::memory_order_release);
			// 线程到此结束：无论是正常停止、初始化失败还是被隔离，都让等待退出的一方不必再等。
			SetEvent(instance->shutdownDone);
		}

		// 建立本进程的会话记录文件并映射进内存。独占打开，句柄一直持有到进程结束：
		// 别的进程打不开它，就知道它的主人还活着。
		// 文件句柄与映射故意不关闭——被放弃的插件线程可能在进程结束前仍在写标志。
		void OpenSession(const fs::path& root)
		{
			const std::wstring path = (root / (std::wstring(SessionFilePrefix) + std::to_wstring(GetCurrentProcessId()))).wstring();
			const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
				FILE_ATTRIBUTE_NORMAL, nullptr);
			SessionFile* view = nullptr;
			if (file != INVALID_HANDLE_VALUE)
			{
				const HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READWRITE, 0, sizeof(SessionFile), nullptr);
				if (mapping) view = static_cast<SessionFile*>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, sizeof(SessionFile)));
				if (!view)
				{
					if (mapping) CloseHandle(mapping);
					CloseHandle(file);
				}
			}
			if (!view)
			{
				// 没有会话记录，插件仍可运行，只是这次运行里快速失败这类崩溃无法在下次启动时归因。
				Log(LogLevel::Warn, L"无法建立插件会话记录，本次运行不做会话跟踪，系统错误码 " + std::to_wstring(GetLastError()));
				return;
			}
			std::memset(view, 0, sizeof(SessionFile));
			view->magic = SessionMagic;
			view->version = SessionVersion;
			session = view;
		}

		// 把一份已结束进程的会话记录并入结果。
		void MergeSession(const SessionFile& content, PreviousSession& previous)
		{
			if (content.magic != SessionMagic || content.version != SessionVersion) return;
			if (content.cleanExit != 0) return;
			previous.abnormal = true;
			const std::uint32_t count = (std::min)(content.slotCount, static_cast<std::uint32_t>(MaxPlugins));
			const auto idOf = [&content](std::uint32_t index)
			{
				const SessionSlot& slot = content.slots[index];
				return std::string(slot.id, strnlen(slot.id, sizeof(slot.id)));
			};
			if (content.verdict == VerdictPlugin)
			{
				const auto index = static_cast<std::uint32_t>(content.faultSlot);
				if (index < count && content.slots[index].developer == 0 && !previous.faultPluginId)
				{
					char detail[64]{};
					std::snprintf(detail, sizeof(detail), "0x%08lX @ 0x%llX", static_cast<unsigned long>(content.faultCode),
						static_cast<unsigned long long>(content.faultAddress));
					previous.faultPluginId = idOf(index);
					previous.faultDetail = detail;
				}
				return;
			}
			// 崩溃处理器已判定是宿主自己的崩溃：当时恰好在执行回调的插件不背这个责任。
			if (content.verdict == VerdictHostCrash) return;
			for (std::uint32_t index = 0; index < count; ++index)
				if (content.slots[index].inCallback != 0 && content.slots[index].developer == 0)
					previous.interruptedIds.push_back(idOf(index));
		}

		DWORD WaitLimit(const Instance& instance, std::uint32_t timeoutMs) noexcept
		{
			// 开发方式加载且调试器已附加：停在断点上不应被判超时。
			return instance.developer && IsDebuggerPresent() ? INFINITE : timeoutMs;
		}

		// ---- 服务实现 ----
		HRESULT STDMETHODCALLTYPE LogService::Write(std::uint32_t level, const wchar_t* message)
		{
			if (!message) return E_POINTER;
			if (level > INKEYS_LOG_ERROR) return E_INVALIDARG;
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			try
			{
				const std::size_t length = wcsnlen(message, MaxLogCharacters);
				const std::wstring line = L"[" + owner->wideId + L"] " + std::wstring(message, length);
				Log(static_cast<LogLevel>(level), line);
				// 开发加载的插件：日志同时送到调试器，开发者在 Visual Studio 的输出窗口里就能看到。
				if (owner->developer) OutputDebugStringW((line + L"\n").c_str());
			}
			catch (...) { return E_OUTOFMEMORY; }
			return S_OK;
		}

		HRESULT STDMETHODCALLTYPE PathsService::GetPluginDirectory(IInkeysString** path)
		{
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			try { return ReturnString(path, owner->directory.wstring() + L"\\"); }
			catch (...) { return E_OUTOFMEMORY; }
		}
		HRESULT STDMETHODCALLTYPE PathsService::GetDataDirectory(IInkeysString** path)
		{
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			try { return ReturnString(path, owner->dataDirectory.wstring() + L"\\"); }
			catch (...) { return E_OUTOFMEMORY; }
		}

		HRESULT STDMETHODCALLTYPE TasksService::Post(IInkeysCallback* callback)
		{
			if (!callback) return E_POINTER;
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			// 必须先 AddRef 再入队：一旦入队，工作线程随时可能执行并释放它。
			// AddRef / Release 是插件的代码，都放在宿主的锁之外调用。
			callback->AddRef();
			bool queued = false;
			try
			{
				std::scoped_lock lock(owner->mutex);
				if (owner->acceptWork)
				{
					owner->queue.push_back({ ItemKind::Callback, callback, 0 });
					queued = true;
				}
			}
			catch (...) {}
			if (!queued)
			{
				callback->Release();
				return E_ABORT;
			}
			owner->wake.notify_one();
			return S_OK;
		}

		HRESULT STDMETHODCALLTYPE TasksService::SetTimer(std::uint32_t intervalMs, std::uint32_t flags,
			IInkeysCallback* callback, std::uint64_t* timerId)
		{
			if (!callback || !timerId) return E_POINTER;
			if (intervalMs < MinTimerIntervalMs || flags > INKEYS_TIMER_REPEAT) return E_INVALIDARG;
			*timerId = 0;
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			callback->AddRef(); // 同上：先持有引用，再让工作线程看到它
			std::uint64_t created = 0;
			try
			{
				std::scoped_lock lock(owner->mutex);
				if (owner->acceptWork)
				{
					Timer timer;
					timer.id = owner->nextTimerId++;
					timer.interval = std::chrono::milliseconds(intervalMs);
					timer.due = Clock::now() + timer.interval;
					timer.repeat = flags == INKEYS_TIMER_REPEAT;
					timer.callback = callback;
					owner->timers.push_back(timer);
					created = timer.id;
				}
			}
			catch (...) {}
			if (created == 0)
			{
				callback->Release();
				return E_ABORT;
			}
			*timerId = created;
			owner->wake.notify_one();
			return S_OK;
		}

		HRESULT STDMETHODCALLTYPE TasksService::CancelTimer(std::uint64_t timerId)
		{
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			try
			{
				std::scoped_lock lock(owner->mutex);
				const auto found = std::find_if(owner->timers.begin(), owner->timers.end(),
					[timerId](const Timer& timer) { return timer.id == timerId; });
				if (found == owner->timers.end()) return S_FALSE;
				// 回调对象交给工作线程释放：它可能正在执行这个回调。
				owner->releases.push_back(found->callback);
				owner->timers.erase(found);
			}
			catch (...) { return E_OUTOFMEMORY; }
			owner->wake.notify_one();
			return S_OK;
		}

		HRESULT STDMETHODCALLTYPE HostInfoService::GetHostVersion(std::uint32_t* major, std::uint32_t* minor, std::uint32_t* patch)
		{
			if (!major || !minor || !patch) return E_POINTER;
			*major = state->options.hostVersion.major;
			*minor = state->options.hostVersion.minor;
			*patch = state->options.hostVersion.patch;
			return S_OK;
		}
		HRESULT STDMETHODCALLTYPE HostInfoService::GetHostVersionString(IInkeysString** version)
		{
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			try { return ReturnString(version, state->options.hostVersionString); }
			catch (...) { return E_OUTOFMEMORY; }
		}
		HRESULT STDMETHODCALLTYPE HostInfoService::GetArchitecture(std::uint32_t* architecture)
		{
			if (!architecture) return E_POINTER;
			switch (state->options.architecture)
			{
			case Architecture::X86: *architecture = INKEYS_ARCH_X86; break;
			case Architecture::X64: *architecture = INKEYS_ARCH_X64; break;
			default: *architecture = INKEYS_ARCH_ARM64; break;
			}
			return S_OK;
		}
		HRESULT STDMETHODCALLTYPE HostInfoService::GetSystemVersion(std::uint32_t* major, std::uint32_t* minor, std::uint32_t* build)
		{
			if (!major || !minor || !build) return E_POINTER;
			*major = state->options.osMajor;
			*minor = state->options.osMinor;
			*build = state->options.osBuild;
			return S_OK;
		}
		HRESULT STDMETHODCALLTYPE HostInfoService::GetLanguage(IInkeysString** languageTag)
		{
			// 取语言要进宿主的多语言模块，退出等待结束后不再进入。
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			try { return ReturnString(languageTag, state->options.languageTag ? state->options.languageTag() : std::wstring()); }
			catch (...) { return E_OUTOFMEMORY; }
		}

		HRESULT STDMETHODCALLTYPE HostObject::QueryService(const wchar_t* name, std::uint32_t version, REFIID iid, void** service)
		{
			if (!name || !service) return E_POINTER;
			*service = nullptr;
			// 目前每个服务只有版本 1；以后新增版本时在这里按版本分支，旧版本继续保留。
			if (version != 1) return E_NOINTERFACE;
			if (wcscmp(name, INKEYS_SERVICE_LOG) == 0) return owner->log.QueryInterface(iid, service);
			if (wcscmp(name, INKEYS_SERVICE_PATHS) == 0) return owner->paths.QueryInterface(iid, service);
			if (wcscmp(name, INKEYS_SERVICE_TASKS) == 0) return owner->tasks.QueryInterface(iid, service);
			if (wcscmp(name, INKEYS_SERVICE_HOST_INFO) == 0) return owner->hostInfo.QueryInterface(iid, service);
			return E_NOINTERFACE;
		}
		HRESULT STDMETHODCALLTYPE HostObject::GetPluginId(IInkeysString** id)
		{
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			try { return ReturnString(id, owner->wideId); }
			catch (...) { return E_OUTOFMEMORY; }
		}
		HRESULT STDMETHODCALLTYPE HostObject::GetAbiVersion(InkeysPluginAbiVersion* version)
		{
			if (!version) return E_POINTER;
			if (version->size < sizeof(InkeysPluginAbiVersion)) return E_INVALIDARG;
			version->major = INKEYS_PLUGIN_ABI_MAJOR;
			version->minor = INKEYS_PLUGIN_ABI_MINOR;
			version->patch = INKEYS_PLUGIN_ABI_PATCH;
			version->reserved = 0;
			return S_OK;
		}

		std::vector<Instance*> AllInstances()
		{
			std::vector<Instance*> all;
			if (!state) return all;
			std::scoped_lock lock(state->mutex);
			for (const auto& instance : state->instances) all.push_back(instance.get());
			return all;
		}
	}

	Version HostAbiVersion() noexcept
	{
		return { INKEYS_PLUGIN_ABI_MAJOR, INKEYS_PLUGIN_ABI_MINOR, INKEYS_PLUGIN_ABI_PATCH };
	}

	void StartRuntime(const RuntimeOptions& options, const std::vector<LoadRequest>& requests)
	{
		if (state) return; // 只启动一次
		state = new RuntimeState();
		state->options = options;
		(void)ModuleRange(GetModuleHandleW(nullptr), state->hostBase, state->hostEnd);

		// 没有要加载的插件时不建立会话记录，启动路径上不产生任何文件操作。
		if (!requests.empty()) OpenSession(options.root);

		for (const LoadRequest& request : requests)
		{
			auto instance = std::make_unique<Instance>();
			instance->id = request.id;
			instance->wideId = Widen(request.id);
			instance->directory = request.directory;
			instance->dataDirectory = request.directory / DataDirectoryName;
			instance->entryPath = request.entryPath;
			instance->developer = request.developer;
			instance->host.owner = instance.get();
			instance->log.owner = instance.get();
			instance->paths.owner = instance.get();
			instance->tasks.owner = instance.get();
			instance->hostInfo.owner = instance.get();
			instance->startupDone = CreateEventW(nullptr, TRUE, FALSE, nullptr);
			instance->shutdownDone = CreateEventW(nullptr, TRUE, FALSE, nullptr);

			// 数据目录由宿主保证存在。
			std::error_code error;
			fs::create_directories(instance->dataDirectory, error);

			// 登记到崩溃归因表与会话记录：ID 先写好，线程号与模块范围由工作线程自己填。
			const std::size_t slotIndex = faultSlotCount.load(std::memory_order_acquire);
			if (slotIndex < MaxPlugins && request.id.size() < MaxIdBytes)
			{
				instance->slot = &faultSlots[slotIndex];
				if (session)
				{
					SessionSlot& sessionSlot = session->slots[slotIndex];
					std::memcpy(sessionSlot.id, request.id.data(), request.id.size());
					sessionSlot.developer = request.developer ? 1 : 0;
					session->slotCount = static_cast<std::uint32_t>(slotIndex + 1);
					instance->sessionSlot = &sessionSlot;
				}
				faultSlotCount.store(slotIndex + 1, std::memory_order_release);
			}

			Instance* raw = instance.get();
			{
				std::scoped_lock lock(state->mutex);
				state->instances.push_back(std::move(instance));
			}

			try { std::thread(ThreadMain, raw).detach(); }
			catch (...)
			{
				SetOutcome(*raw, RunState::LoadFailed, ERROR_NOT_ENOUGH_MEMORY, "thread");
				SetEvent(raw->startupDone);
				SetEvent(raw->shutdownDone);
			}
			const DWORD waited = WaitForSingleObject(raw->startupDone, WaitLimit(*raw, options.startupTimeoutMs));
			if (waited != WAIT_OBJECT_0 && raw->runState.load(std::memory_order_acquire) == RunState::Starting)
			{
				// 不阻塞宿主继续启动；工作线程仍在继续，之后若完成会自行进入 Loaded。
				Log(LogLevel::Warn, L"插件 " + raw->wideId + L" 的加载与启动回调超时");
			}
		}
	}

	void NotifyReady() noexcept
	{
		// 先立标志再逐个投递：此刻还没加载完的插件会在加载完成时看到标志，自己补排就绪回调。
		readyNotified.store(true, std::memory_order_release);
		try
		{
			for (Instance* instance : AllInstances())
				if (instance->runState.load(std::memory_order_acquire) == RunState::Loaded) QueueReady(*instance);
		}
		catch (...) {}
	}

	void ShutdownRuntime(std::uint32_t timeoutMs) noexcept
	{
		if (!state) return;
		// 留给插件回调的时间略短于宿主等待的时间，给线程收尾留余量。
		shutdownDeadlineMs = timeoutMs > 500 ? timeoutMs - 500 : timeoutMs;
		shuttingDown.store(true, std::memory_order_release);

		// 只等这里亲手排入了退出回调的插件。此刻还没加载完的插件之后会自己补排，但宿主不等它。
		std::vector<Instance*> waiting;
		try
		{
			for (Instance* instance : AllInstances())
				if (instance->runState.load(std::memory_order_acquire) == RunState::Loaded
					&& QueueShutdown(*instance, shutdownDeadlineMs)) waiting.push_back(instance);
		}
		catch (...) {}

		const ULONGLONG deadline = GetTickCount64() + timeoutMs;
		for (Instance* instance : waiting)
		{
			const ULONGLONG now = GetTickCount64();
			DWORD remaining = now >= deadline ? 0 : static_cast<DWORD>(deadline - now);
			if (instance->developer && IsDebuggerPresent()) remaining = INFINITE;
			if (WaitForSingleObject(instance->shutdownDone, remaining) != WAIT_OBJECT_0)
				Log(LogLevel::Warn, L"插件 " + instance->wideId + L" 的退出回调超时，不再等待");
		}
		// 宿主正常走完了退出流程。此后进程即使被强行结束，也不算任何插件的责任。
		if (session)
		{
			InterlockedExchange(&session->cleanExit, 1);
			(void)FlushViewOfFile(session, sizeof(SessionFile));
		}
		// 从这里起宿主开始拆自己的设施：被放弃的插件线程再调宿主服务一律拒绝。
		closed.store(true, std::memory_order_release);
	}

	std::vector<RunStatus> RuntimeSnapshot()
	{
		std::vector<RunStatus> result;
		if (!state) return result;
		std::scoped_lock lock(state->mutex);
		for (const auto& instance : state->instances)
		{
			RunStatus status;
			status.id = instance->id;
			status.developer = instance->developer;
			status.code = instance->code.load(std::memory_order_acquire);
			RunState runState = instance->runState.load(std::memory_order_acquire);
			// 启动等待已经结束但线程还没走完加载：对外呈现为超时。
			if (runState == RunState::Starting && WaitForSingleObject(instance->startupDone, 0) != WAIT_OBJECT_0)
				runState = RunState::StartupTimedOut;
			status.state = runState;
			{
				std::scoped_lock instanceLock(instance->mutex);
				status.detail = instance->detail;
			}
			result.push_back(std::move(status));
		}
		return result;
	}

	PreviousSession TakePreviousSession(const fs::path& root)
	{
		PreviousSession previous;
		std::error_code error;
		fs::directory_iterator iterator(root, fs::directory_options::skip_permission_denied, error);
		if (error) return previous;
		std::vector<fs::path> files;
		for (const fs::directory_iterator end; iterator != end; iterator.increment(error))
		{
			if (error) break;
			// 文件名以 .session 开头的都算（含早期不带进程号的 .session）。
			if (iterator->path().filename().wstring().rfind(L".session", 0) == 0) files.push_back(iterator->path());
		}
		const auto content = std::make_unique<SessionFile>();
		for (const fs::path& file : files)
		{
			// 独占打开：打不开说明它的主人还在运行（另一个实例，或重启时尚未退出的旧进程），不是“上次会话”。
			const HANDLE handle = CreateFileW(file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (handle == INVALID_HANDLE_VALUE) continue;
			DWORD read = 0;
			const bool complete = ReadFile(handle, content.get(), sizeof(SessionFile), &read, nullptr) && read == sizeof(SessionFile);
			CloseHandle(handle);
			(void)DeleteFileW(file.c_str());
			if (complete) MergeSession(*content, previous);
		}
		return previous;
	}

	bool RecordFaultFromCrash(std::uint32_t threadId, const void* address, std::uint32_t exceptionCode,
		const void* throwInfo) noexcept
	{
		// 运行在崩溃现场：只读原子量与定长数组，只写映射内存，不分配、不加锁、不做文件操作。
		if (!session) return false;
		const std::size_t count = faultSlotCount.load(std::memory_order_acquire);
		const auto value = reinterpret_cast<std::uintptr_t>(address);
		const auto thrower = reinterpret_cast<std::uintptr_t>(throwInfo);
		for (std::size_t index = 0; index < count && index < MaxPlugins; ++index)
		{
			const FaultSlot& slot = faultSlots[index];
			const std::uintptr_t base = slot.moduleBase.load(std::memory_order_acquire);
			const std::uintptr_t end = slot.moduleEnd.load(std::memory_order_acquire);
			const bool onWorkerThread = threadId != 0 && slot.threadId.load(std::memory_order_acquire) == threadId;
			const bool insideModule = base != 0 && value >= base && value < end;
			// C++ 异常的出错地址在系统库里，改看抛出信息落在哪个模块。
			const bool thrownByModule = base != 0 && thrower >= base && thrower < end;
			if (!onWorkerThread && !insideModule && !thrownByModule) continue;
			InterlockedExchange(&session->faultSlot, static_cast<LONG>(index));
			InterlockedExchange(&session->faultCode, static_cast<LONG>(exceptionCode));
			InterlockedExchange64(&session->faultAddress, static_cast<LONGLONG>(value));
			InterlockedExchange(&session->verdict, VerdictPlugin); // 最后写结论，前面的字段才算有效
			return true;
		}
		InterlockedExchange(&session->verdict, VerdictHostCrash);
		return false;
	}

	// ---- 产品自检 ----
	namespace
	{
		std::mutex selfTestLogMutex;
		std::vector<std::wstring>* selfTestLog = nullptr;
		void SelfTestLog(LogLevel, std::wstring_view text) noexcept
		{
			try
			{
				std::scoped_lock lock(selfTestLogMutex);
				if (selfTestLog) selfTestLog->emplace_back(text);
			}
			catch (...) {}
		}
		std::wstring SelfTestLanguage() { return L"zh-CN"; }
	}

	int RunRuntimeSelfTest(const fs::path& pluginDirectory)
	{
		int failures = 0;
		const auto check = [&failures](bool ok, const char* message)
		{
			std::printf("[PluginHost] %s %s\n", ok ? "PASS" : "FAIL", message);
			if (!ok) ++failures;
		};

		HostEnvironment environment;
		environment.hostVersion = { 999, 0, 0 }; // 自检不关心最低宿主版本
		environment.abiVersion = HostAbiVersion();
#if defined(_M_ARM64)
		environment.architecture = Architecture::Arm64;
#elif defined(_M_X64)
		environment.architecture = Architecture::X64;
#else
		environment.architecture = Architecture::X86;
#endif
		const auto entry = InspectPluginDirectory(pluginDirectory, environment);
		check(entry.has_value(), "directory name is a valid plugin id");
		if (!entry) return failures;
		check(entry->blocker == Blocker::None && entry->hasCode && !entry->entryPath.empty(), "plugin passes the catalog checks");
		if (entry->blocker != Blocker::None || entry->entryPath.empty())
		{
			std::printf("[PluginHost] blocker=%d detail=%s\n", static_cast<int>(entry->blocker), entry->detail.c_str());
			return failures;
		}

		std::vector<std::wstring> lines;
		{
			std::scoped_lock lock(selfTestLogMutex);
			selfTestLog = &lines;
		}
		RuntimeOptions options;
		options.root = pluginDirectory.parent_path();
		// 清掉以前的自检留在这个目录里的会话记录。
		(void)TakePreviousSession(options.root);
		options.hostVersion = environment.hostVersion;
		options.hostVersionString = L"999.0.0-selftest";
		options.architecture = environment.architecture;
		options.languageTag = SelfTestLanguage;
		options.log = SelfTestLog;

		StartRuntime(options, { { entry->id, entry->directory, entry->entryPath, true } });
		auto snapshot = RuntimeSnapshot();
		check(snapshot.size() == 1 && snapshot[0].state == RunState::Loaded, "plugin loads and the startup callback succeeds");
		NotifyReady();
		// 留出时间让就绪回调与至少一次定时器触发执行。
		Sleep(3000);
		std::size_t pluginLines = 0;
		{
			std::scoped_lock lock(selfTestLogMutex);
			const std::wstring prefix = L"[" + Widen(entry->id) + L"] ";
			for (const auto& line : lines) if (line.rfind(prefix, 0) == 0) ++pluginLines;
		}
		check(pluginLines >= 3, "plugin writes log lines from startup, ready and timer callbacks");
		ShutdownRuntime(3000);
		snapshot = RuntimeSnapshot();
		check(snapshot.size() == 1 && snapshot[0].state == RunState::Stopped, "shutdown callback completes within the limit");

		{
			std::scoped_lock lock(selfTestLogMutex);
			selfTestLog = nullptr;
			for (const auto& line : lines)
			{
				// 控制台代码页不确定，日志行转成 UTF-8 输出，便于重定向到文件后查看。
				char utf8[1024]{};
				WideCharToMultiByte(CP_UTF8, 0, line.c_str(), -1, utf8, static_cast<int>(sizeof(utf8)) - 1, nullptr, nullptr);
				std::printf("[PluginHost] log: %s\n", utf8);
			}
		}
		std::printf("[PluginHost] failures=%d\n", failures);
		return failures;
	}
}

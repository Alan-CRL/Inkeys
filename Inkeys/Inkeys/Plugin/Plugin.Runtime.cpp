module;

#include <windows.h>
#include <malloc.h>

#include "abi.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <new>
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
import Inkeys.Plugin.BarCatalog;
import Inkeys.Plugin.Settings;
import Inkeys.Plugin.Policy;
import Inkeys.Plugin.Builtin;
import Inkeys.Plugin.Managed;
import Inkeys.Plugin.LogFile;
import Inkeys.Plugin.UiCenter;
import Inkeys.Plugin.Indicators;

namespace Inkeys::Plugin
{
	namespace
	{
		namespace fs = std::filesystem;

		// 组件目录不引用接口头文件，环境编号各写了一份，这里保证两边一致。
		static_assert(BarEnvironmentDesktop == INKEYS_BAR_ENVIRONMENT_DESKTOP
			&& BarEnvironmentWhiteboard == INKEYS_BAR_ENVIRONMENT_WHITEBOARD);
		// 日志文件模块同样不引用接口头文件，状态编号各写了一份。
		static_assert(static_cast<std::uint32_t>(PluginLogState::Idle) == INKEYS_LOG_STATE_IDLE
			&& static_cast<std::uint32_t>(PluginLogState::Writing) == INKEYS_LOG_STATE_WRITING
			&& static_cast<std::uint32_t>(PluginLogState::Unavailable) == INKEYS_LOG_STATE_UNAVAILABLE
			&& static_cast<std::uint32_t>(PluginLogState::Full) == INKEYS_LOG_STATE_FULL);
		// 界面状态中心与指示器登记表同样不引用接口头文件，编号各写了一份。
		static_assert(UiChangeScene == INKEYS_STATE_SCENE && UiChangeTool == INKEYS_STATE_TOOL && UiChangePresentation == INKEYS_STATE_PRESENTATION
			&& UiChangeBar == INKEYS_STATE_BAR && UiChangeElements == INKEYS_STATE_UI && UiChangeAppearance == INKEYS_STATE_APPEARANCE
			&& UiChangeAll == INKEYS_STATE_ALL);
		static_assert(UiElementVisible == INKEYS_UI_VISIBLE && UiElementEnabled == INKEYS_UI_ENABLED && UiElementSelected == INKEYS_UI_SELECTED
			&& UiElementLongPress == INKEYS_UI_LONG_PRESS && UiElementFixed == INKEYS_UI_FIXED);
		static_assert(UiPanelMore == INKEYS_PANEL_MORE && UiPanelDraw == INKEYS_PANEL_DRAW && UiPanelGeometry == INKEYS_PANEL_GEOMETRY
			&& UiPanelEraser == INKEYS_PANEL_ERASER && UiPanelRecall == INKEYS_PANEL_RECALL && UiPanelColorPicker == INKEYS_PANEL_COLOR_PICKER
			&& UiPanelWhiteboardMenu == INKEYS_PANEL_WHITEBOARD_MENU);
		static_assert(UiEnvironmentDesktop == INKEYS_BAR_ENVIRONMENT_DESKTOP && UiEnvironmentWhiteboard == INKEYS_BAR_ENVIRONMENT_WHITEBOARD);
		static_assert(static_cast<std::uint32_t>(UiScene::Desktop) == INKEYS_SCENE_DESKTOP && static_cast<std::uint32_t>(UiScene::Presentation) == INKEYS_SCENE_PRESENTATION
			&& static_cast<std::uint32_t>(UiScene::Whiteboard) == INKEYS_SCENE_WHITEBOARD);
		static_assert(static_cast<std::uint32_t>(UiTool::Selection) == INKEYS_TOOL_SELECTION && static_cast<std::uint32_t>(UiTool::ClickThrough) == INKEYS_TOOL_CLICK_THROUGH
			&& static_cast<std::uint32_t>(UiTool::HardPen) == INKEYS_TOOL_HARD_PEN && static_cast<std::uint32_t>(UiTool::SoftPen) == INKEYS_TOOL_SOFT_PEN
			&& static_cast<std::uint32_t>(UiTool::Highlighter) == INKEYS_TOOL_HIGHLIGHTER && static_cast<std::uint32_t>(UiTool::Laser) == INKEYS_TOOL_LASER
			&& static_cast<std::uint32_t>(UiTool::Shape) == INKEYS_TOOL_SHAPE && static_cast<std::uint32_t>(UiTool::Eraser) == INKEYS_TOOL_ERASER);
		static_assert(static_cast<std::uint32_t>(UiBarPlacement::Floating) == INKEYS_BAR_FLOATING
			&& static_cast<std::uint32_t>(UiBarPlacement::BottomDocked) == INKEYS_BAR_BOTTOM_DOCKED
			&& static_cast<std::uint32_t>(UiBarPlacement::BottomCentered) == INKEYS_BAR_BOTTOM_CENTERED);
		static_assert(IndicatorIconCount == INKEYS_INDICATOR_ICON_BOLT + 1);
		// 版本结构已冻结（abi.h 里同样有断言）：宿主一侧也钉住尺寸与各字段偏移，接口头文件被误改时这里编译不过。
		static_assert(sizeof(InkeysPluginAbiVersion) == 12 && offsetof(InkeysPluginAbiVersion, size) == 0
			&& offsetof(InkeysPluginAbiVersion, major) == 4 && offsetof(InkeysPluginAbiVersion, minor) == 6
			&& offsetof(InkeysPluginAbiVersion, patch) == 8 && offsetof(InkeysPluginAbiVersion, reserved) == 10,
			"InkeysPluginAbiVersion layout is frozen");
		using Clock = std::chrono::steady_clock;

		constexpr DWORD CppExceptionCode = 0xE06D7363;  // MSVC 的 C++ 异常
		constexpr std::size_t MaxLogCharacters = 16000; // 插件一次写入的上限；托管异常的堆栈常有几千个字符
		constexpr auto FailureReportInterval = std::chrono::seconds(60); // 同一插件的回调失败最多隔这么久记一条
		constexpr std::uint32_t MinTimerIntervalMs = 10;
		constexpr std::size_t MaxPlugins = 64;          // 归因表容量；超出的插件仍可运行，只是崩溃时无法按线程归因
		constexpr std::size_t MaxIdBytes = 129;
		constexpr std::size_t MaxIconPathCharacters = 240; // 图标相对路径的字符数上限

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
		std::atomic<bool> shutdownOpen{ false };  // 窗口挂接已全部解除，可以投递退出回调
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

		// UTF-16 转 UTF-8。
		std::string Narrow(std::wstring_view text)
		{
			if (text.empty()) return {};
			const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
			if (length <= 0) return {};
			std::string narrow(static_cast<std::size_t>(length), '\0');
			WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), narrow.data(), length, nullptr, nullptr);
			return narrow;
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

		// v1 与 v2 是同一个对象：IInkeysLog2 派生自 IInkeysLog。
		class LogService final : public ServiceBase<IInkeysLog2>
		{
		public:
			HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override
			{
				if (object && IsEqualIID(iid, __uuidof(IInkeysLog)))
				{
					*object = static_cast<IInkeysLog*>(this);
					return S_OK;
				}
				return ServiceBase<IInkeysLog2>::QueryInterface(iid, object);
			}
			HRESULT STDMETHODCALLTYPE Write(std::uint32_t level, const wchar_t* message) override;
			HRESULT STDMETHODCALLTYPE Open() override;
			HRESULT STDMETHODCALLTYPE GetState(std::uint32_t* state) override;
			HRESULT STDMETHODCALLTYPE GetFilePath(IInkeysString** path) override;
			HRESULT STDMETHODCALLTYPE GetDirectory(IInkeysString** path) override;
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
		class BarService final : public ServiceBase<IInkeysBar>
		{
		public:
			HRESULT STDMETHODCALLTYPE RegisterComponent(const InkeysBarComponentDesc* desc, IInkeysBarComponentSink* sink,
				IInkeysBarComponent** component) override;
		};
		class SettingsService final : public ServiceBase<IInkeysSettings>
		{
		public:
			HRESULT STDMETHODCALLTYPE GetBool(const wchar_t* itemId, BOOL* value) override;
			HRESULT STDMETHODCALLTYPE GetInt(const wchar_t* itemId, std::int64_t* value) override;
			HRESULT STDMETHODCALLTYPE GetNumber(const wchar_t* itemId, double* value) override;
			HRESULT STDMETHODCALLTYPE GetString(const wchar_t* itemId, IInkeysString** value) override;
			HRESULT STDMETHODCALLTYPE SetBool(const wchar_t* itemId, BOOL value) override;
			HRESULT STDMETHODCALLTYPE SetInt(const wchar_t* itemId, std::int64_t value) override;
			HRESULT STDMETHODCALLTYPE SetNumber(const wchar_t* itemId, double value) override;
			HRESULT STDMETHODCALLTYPE SetString(const wchar_t* itemId, const wchar_t* value) override;
			HRESULT STDMETHODCALLTYPE SetItemEnabled(const wchar_t* itemId, BOOL enabled) override;
			HRESULT STDMETHODCALLTYPE SetItemDescription(const wchar_t* itemId, const wchar_t* description) override;
			HRESULT STDMETHODCALLTYPE Subscribe(IInkeysSettingsSink* sink) override;
		};
		class PolicyService final : public ServiceBase<IInkeysPolicy>
		{
		public:
			HRESULT STDMETHODCALLTYPE Deny(const wchar_t* featureId, const wchar_t* reason, IInkeysPolicyToken** token) override;
		};
		class WindowsService final : public ServiceBase<IInkeysWindows>
		{
		public:
			HRESULT STDMETHODCALLTYPE GetWindows(IInkeysWindowList** list) override;
			HRESULT STDMETHODCALLTYPE Attach(HWND window, const wchar_t* anchor, IInkeysWindowAttachment** attachment) override;
			HRESULT STDMETHODCALLTYPE SetFreezeExcluded(HWND window, BOOL excluded) override;
		};
		class UiService final : public ServiceBase<IInkeysUi>
		{
		public:
			HRESULT STDMETHODCALLTYPE GetElements(std::uint32_t environment, IInkeysUiElementList** list) override;
			HRESULT STDMETHODCALLTYPE GetOpenPanels(std::uint32_t environment, std::uint32_t* panels) override;
			HRESULT STDMETHODCALLTYPE Invoke(std::uint32_t environment, const wchar_t* id, std::uint32_t action, IInkeysUiResultSink* sink) override;
			HRESULT STDMETHODCALLTYPE PlaceBar(const InkeysBarPlacement* placement, IInkeysUiResultSink* sink) override;
		};
		class StateService final : public ServiceBase<IInkeysState>
		{
		public:
			HRESULT STDMETHODCALLTYPE GetScene(InkeysSceneState* value) override;
			HRESULT STDMETHODCALLTYPE GetTool(InkeysToolState* value) override;
			HRESULT STDMETHODCALLTYPE GetPresentation(InkeysPresentationState* value) override;
			HRESULT STDMETHODCALLTYPE GetBar(InkeysBarState* value) override;
			HRESULT STDMETHODCALLTYPE GetAppearance(InkeysAppearanceState* value) override;
			HRESULT STDMETHODCALLTYPE Subscribe(std::uint32_t categories, IInkeysStateSink* sink) override;
		};
		class IndicatorsService final : public ServiceBase<IInkeysIndicators>
		{
		public:
			HRESULT STDMETHODCALLTYPE Register(const InkeysIndicatorDesc* desc, IInkeysIndicator** indicator) override;
		};
		class HostObject final : public ServiceBase<IInkeysHost>
		{
		public:
			HRESULT STDMETHODCALLTYPE QueryService(const wchar_t* name, std::uint32_t version, REFIID iid, void** service) override;
			HRESULT STDMETHODCALLTYPE GetPluginId(IInkeysString** id) override;
			HRESULT STDMETHODCALLTYPE GetAbiVersion(InkeysPluginAbiVersion* version) override;
		};

		// ---- 工作线程上的待办 ----
		enum class ItemKind : std::uint8_t { Callback, Stage, Shutdown, Event };
		struct Item
		{
			ItemKind kind = ItemKind::Callback;
			IInkeysCallback* callback = nullptr; // Callback：已 AddRef，执行后释放
			std::uint32_t value = 0;             // Stage：阶段编号；Shutdown：留给回调的毫秒数
			std::function<void()> event;         // Event：宿主投递的事件（PostEvent），里面会调用插件的代码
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
			const BuiltinPlugin* builtin = nullptr; // 内置插件：入口与资源取自内置表，不自动禁用
			bool managed = false;                   // 托管插件：entryPath 是程序集，入口取自运行时
			// 托管插件在别的线程（自建线程、线程池）上出现未处理异常，已由引导程序集的处理器报告并隔离。
			// 置位之后不再改写运行状态，工作线程看到它就退出。
			std::atomic<bool> externalFault{ false };

			std::mutex mutex;                    // 保护 queue、timers、releases、状态说明
			std::condition_variable wake;
			std::deque<Item> queue;
			std::vector<Timer> timers;
			std::vector<IUnknown*> releases;     // 等待在工作线程上释放的插件对象（回调对象、事件接收对象）
			std::uint64_t nextTimerId = 1;
			bool acceptWork = false;             // 插件对象创建成功之后才接受投递；停止受理一律经 StopAccepting
			std::atomic<bool> actionsRevoked{ false }; // 停止受理的同时置位：它排队中的界面操作从此不再执行
			// 调用方持有 mutex。
			void StopAccepting() noexcept
			{
				acceptWork = false;
				actionsRevoked.store(true, std::memory_order_release);
			}
			bool shutdownPosted = false;         // 退出回调已经入队（只入队一次）
			std::atomic<bool> readyQueued{ false }; // 就绪回调已经入队（只入队一次）
			std::atomic<bool> stopNotified{ false }; // “已停止”的通知已经发过（只发一次）

			std::atomic<RunState> runState{ RunState::Starting };
			std::atomic<std::uint32_t> code{ 0 };
			std::string detail;

			HMODULE module = nullptr;
			std::uintptr_t moduleBase = 0;
			std::uintptr_t moduleEnd = 0;
			IInkeysPlugin* plugin = nullptr;
			// 设置项事件的接收对象：已 AddRef，受 mutex 保护；只在工作线程上调用与释放（经 releases）。
			IInkeysSettingsSink* settingsSink = nullptr;
			// 状态变化的接收对象，规则同上。categories 是它订阅的类别，受 mutex 保护；
			// pending 是还没告诉当前接收对象的类别，同样受 mutex 保护；替换订阅时清零。
			IInkeysStateSink* stateSink = nullptr;
			std::uint32_t stateCategories = 0;
			std::uint32_t statePending = 0;
			// 还没有回报的界面操作的结果对象：已 AddRef，受 mutex 保护，同一个对象可以有多份。
			// 回报时取走；正常停止时在工作线程上释放，出错或被放弃时不再碰（接口规则 9、12）。
			std::vector<IInkeysUiResultSink*> uiResults;
			FaultSlot* slot = nullptr;
			SessionSlot* sessionSlot = nullptr;
			HANDLE startupDone = nullptr;        // 加载与启动回调结束（无论成败）
			HANDLE shutdownDone = nullptr;       // 退出回调结束，或线程已不再运行
			PluginLogFile logFile;               // 插件自己的日志文件，自带锁

			// 回调返回失败的结果，只在工作线程上读写。宿主投递的事件在隔离之内执行，先把结果放在这里，出来后再记录。
			HRESULT eventResult = S_OK;
			const wchar_t* eventKind = L"";
			std::optional<Clock::time_point> failureReported; // 上一次记录的时间
			std::uint64_t failuresSkipped = 0;                // 那之后没有记录的次数

			HostObject host;
			LogService log;
			PathsService paths;
			TasksService tasks;
			HostInfoService hostInfo;
			BarService bar;
			SettingsService settings;
			PolicyService policy;
			WindowsService windows;
			UiService ui;
			StateService uiState;
			IndicatorsService indicators;
			std::atomic<DWORD> workerThread{ 0 }; // 工作线程号，线程结束后清零
		};

		void SetOutcome(Instance& instance, RunState runState, std::uint32_t code, std::string detail = {})
		{
			// 已因托管线程的未处理异常被隔离：工作线程上稍后返回的结果（加载完成、已停止等）不能把“已隔离”盖掉。
			// 检查与发布在同一把实例锁内完成：ReportManagedFault 先置 externalFault、再在这把锁内发布“已隔离”，
			// 所以工作线程要么在它之前发布（随后被覆盖），要么看到标志放弃，不会在它之后写回别的状态。
			std::scoped_lock lock(instance.mutex);
			if (runState != RunState::Quarantined && instance.externalFault.load(std::memory_order_acquire)) return;
			instance.detail = std::move(detail);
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
				instance.StopAccepting();
				instance.queue.clear();
				instance.timers.clear();
				instance.releases.clear();
				instance.uiResults.clear();
				instance.settingsSink = nullptr; // 不释放：此后不再调用它的任何代码
			}
			SetOutcome(instance, RunState::Quarantined, info.code, detail);
			Log(LogLevel::Error, L"插件 " + instance.wideId + L" 在回调中出错，已停用：" + Widen(detail));
			// 托管异常（0xE0434352）越过了原生边界：本插件照常隔离，但官方不保证运行时此后仍完全可用。
			if (instance.managed && info.code == 0xE0434352)
				Log(LogLevel::Error, L"插件 " + instance.wideId + L" 的托管异常越过了原生边界，托管运行时此后可能不再可靠");
			// 以开发方式加载的插件不自动禁用，方便反复调试；内置插件没有启用开关，同样不自动禁用（本次会话内照常停用）。
			if (!instance.developer && !instance.builtin && state->options.autoDisable)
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
		// 从托管插件的程序集取入口函数：第一次会加载程序集并执行它的模块初始化代码，所以与其他插件代码一样放在隔离之内。
		struct ManagedEntryCall { const wchar_t* assembly; const wchar_t* type; const wchar_t* method; void* function; int result; };
		void ManagedEntryThunk(void* context)
		{
			auto* call = static_cast<ManagedEntryCall*>(context);
			call->result = Managed::GetFunction(call->assembly, call->type, call->method, &call->function);
		}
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
		struct CallbackCall { IInkeysCallback* callback; bool invoke; bool release; HRESULT result = S_OK; };
		void CallbackThunk(void* context)
		{
			auto* call = static_cast<CallbackCall*>(context);
			if (call->invoke) call->result = call->callback->Invoke();
			// Invoke 可能拖到宿主结束退出等待之后才返回：此时这条线程已被放弃，不再调用插件的 Release（接口规则 9）。
			if (call->release && !closed.load(std::memory_order_acquire)) call->callback->Release();
		}

		// 只释放、不调用：context 就是待释放的对象。
		void ReleaseThunk(void* context)
		{
			static_cast<IUnknown*>(context)->Release();
		}
		// 宿主投递的事件：函数体是宿主的代码，但里面会调用插件的代码，所以同样放在隔离之内执行。
		void EventThunk(void* context)
		{
			(*static_cast<const std::function<void()>*>(context))();
		}

		// 正常停止（退出回调返回、阶段回调返回失败）之后调用，此时 acceptWork 已为假、不再受理新的工作。
		// 把宿主手里仍持有的插件对象在这条工作线程上释放掉：待释放队列、还没执行的回调、定时器的回调对象、没有回报的结果对象
		// （只 Release，不 Invoke）。出错隔离与退出超时不走这里，按接口规则 9 放弃。退出等待结束后不再继续。
		void ReleasePendingAfterStop(Instance& instance) noexcept
		{
			FaultInfo fault;
			while (!closed.load(std::memory_order_acquire) && !instance.externalFault.load(std::memory_order_acquire))
			{
				IUnknown* released = nullptr;
				std::optional<Item> discarded; // 宿主自己的待办（事件、阶段），在锁外丢弃
				try
				{
					std::scoped_lock lock(instance.mutex);
					if (!instance.releases.empty())
					{
						released = instance.releases.back();
						instance.releases.pop_back();
					}
					else if (!instance.queue.empty())
					{
						discarded = std::move(instance.queue.front());
						instance.queue.pop_front();
						if (discarded->kind == ItemKind::Callback) released = discarded->callback;
					}
					else if (!instance.timers.empty())
					{
						released = instance.timers.back().callback;
						instance.timers.pop_back();
					}
					else if (!instance.uiResults.empty())
					{
						released = instance.uiResults.back();
						instance.uiResults.pop_back();
					}
					else return;
				}
				catch (...) { return; }
				discarded.reset();
				if (released && !Guarded(instance, ReleaseThunk, released, &fault)) { Quarantine(instance, fault); return; }
			}
		}

		int __stdcall ReportManagedFault(const wchar_t* assemblyPath, const wchar_t* description);

		// 托管插件：按需启动 .NET 10 运行时（进程内只做一次，其余托管插件的工作线程在里面等结果），
		// 再从生成的入口类 Inkeys.Plugin.Generated.PluginEntry 取两个入口函数。入口与 abi.h 的两个原生导出签名相同（cdecl）。
		// 运行时的启动不算插件代码，不放在隔离之内；取入口要加载插件程序集，放在隔离之内。
		bool BootstrapManagedEntry(Instance& instance, InkeysPluginGetAbiVersionFn& getAbi, InkeysPluginCreateFn& create)
		{
			// 别的托管插件正在启动运行时时，最多等一个插件启动时限（开发加载且调试器已附加时不限，与 WaitLimit 相同）。
			const std::uint32_t waitMs = instance.developer && IsDebuggerPresent() ? INFINITE : state->options.startupTimeoutMs;
			const Managed::StartResult runtime = Managed::EnsureRuntime(state->options.root, state->options.hostVersionString,
				ReportManagedFault, waitMs);
			if (runtime.fresh)
			{
				if (runtime.status == Managed::Status::Ready) Log(LogLevel::Info, L"托管插件运行时（.NET 10）已启动");
				else Log(LogLevel::Error, L"托管插件运行时（.NET 10）启动失败（" + Widen(runtime.detail) + L"）"
					+ (runtime.message.empty() ? std::wstring() : L"：" + runtime.message));
			}
			if (runtime.status != Managed::Status::Ready)
			{
				const RunState failed = runtime.status == Managed::Status::RuntimeMissing ? RunState::RuntimeMissing
					: runtime.status == Managed::Status::BootstrapFailed ? RunState::BootstrapFailed
					: runtime.status == Managed::Status::TimedOut ? RunState::RuntimeTimedOut : RunState::RuntimeFailed;
				SetOutcome(instance, failed, runtime.code, runtime.detail);
				Log(LogLevel::Error, L"托管插件 " + instance.wideId + L" 没有加载：运行时不可用");
				return false;
			}

			// 程序集限定的类型名：“类型, 程序集简单名”，简单名就是文件名去掉 .dll（生成目标保证一致）。
			const std::wstring assembly = instance.entryPath.wstring();
			const std::wstring type = std::wstring(Managed::EntryTypeName) + L", " + instance.entryPath.stem().wstring();
			FaultInfo fault;
			ManagedEntryCall abiEntry{ assembly.c_str(), type.c_str(), Managed::EntryGetAbiVersion, nullptr, E_FAIL };
			if (!Guarded(instance, ManagedEntryThunk, &abiEntry, &fault)) { Quarantine(instance, fault); return false; }
			ManagedEntryCall createEntry{ assembly.c_str(), type.c_str(), Managed::EntryCreate, nullptr, E_FAIL };
			if (abiEntry.result >= 0 && abiEntry.function
				&& !Guarded(instance, ManagedEntryThunk, &createEntry, &fault)) { Quarantine(instance, fault); return false; }
			const int result = abiEntry.result < 0 || !abiEntry.function ? abiEntry.result : createEntry.result;
			if (result < 0 || !abiEntry.function || !createEntry.function)
			{
				const auto code = static_cast<std::uint32_t>(result < 0 ? result : E_FAIL);
				SetOutcome(instance, RunState::LoadFailed, code, "assembly");
				wchar_t hex[16]{};
				std::swprintf(hex, std::size(hex), L"0x%08X", code);
				Log(LogLevel::Error, L"托管插件 " + instance.wideId + L" 的程序集或入口类无法加载，错误码 " + hex);
				return false;
			}
			getAbi = reinterpret_cast<InkeysPluginGetAbiVersionFn>(abiEntry.function);
			create = reinterpret_cast<InkeysPluginCreateFn>(createEntry.function);
			return true;
		}

		// 加载 DLL、握手、创建插件对象、执行启动回调。返回是否进入正常运行。
		bool Bootstrap(Instance& instance)
		{
			FaultInfo fault;

			InkeysPluginGetAbiVersionFn getAbi = nullptr;
			InkeysPluginCreateFn create = nullptr;
			if (instance.builtin)
			{
				// 内置插件编在宿主 exe 里：没有 DLL 可加载，入口直接取自内置表；其余流程与第三方插件相同。
				getAbi = instance.builtin->getAbiVersion;
				create = instance.builtin->create;
			}
			else if (instance.managed)
			{
				if (!BootstrapManagedEntry(instance, getAbi, create)) return false;
			}
			else
			{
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

				getAbi = reinterpret_cast<InkeysPluginGetAbiVersionFn>(
					GetProcAddress(load.module, INKEYS_PLUGIN_EXPORT_GET_ABI_VERSION));
				create = reinterpret_cast<InkeysPluginCreateFn>(
					GetProcAddress(load.module, INKEYS_PLUGIN_EXPORT_CREATE));
			}
			if (!getAbi || !create)
			{
				SetOutcome(instance, RunState::LoadFailed, ERROR_PROC_NOT_FOUND, "export");
				Log(LogLevel::Error, L"插件 " + instance.wideId + L" 缺少入口导出函数");
				return false;
			}

			// 调用任何业务函数之前先核对 DLL 自己报告的接口版本。
			// 托管插件的程序集加载期间（模块初始化代码的自建线程）可能已被隔离：此后不再调用它的任何代码。
			if (instance.externalFault.load(std::memory_order_acquire)) return false;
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

			// 启动超时的线程可能在宿主结束退出等待之后才走到这里：此后不再调用插件的业务代码。
			if (closed.load(std::memory_order_acquire)) return false;
			if (instance.externalFault.load(std::memory_order_acquire)) return false;
			CreateCall created{ create, &instance.host, nullptr, E_FAIL };
			if (!Guarded(instance, CreateThunk, &created, &fault)) { Quarantine(instance, fault); return false; }
			if (FAILED(created.result) || !created.plugin)
			{
				SetOutcome(instance, RunState::CreateFailed, static_cast<std::uint32_t>(created.result));
				Log(LogLevel::Error, L"插件 " + instance.wideId + L" 创建失败");
				return false;
			}
			instance.plugin = created.plugin;
			if (closed.load(std::memory_order_acquire)) return false;
			{
				std::scoped_lock lock(instance.mutex);
				// 插件构造期间（托管插件的自建线程）已出未处理异常并被隔离：不再恢复受理，也不调用启动回调。
				// 与 ReportManagedFault 停止受理用同一把锁，标志与 acceptWork 不会交错。
				if (instance.externalFault.load(std::memory_order_acquire)) return false;
				instance.acceptWork = true; // 启动回调里就可以投递任务与设定时器
			}

			StageCall startup{ instance.plugin, INKEYS_STAGE_STARTUP, E_FAIL };
			if (!Guarded(instance, StageThunk, &startup, &fault)) { Quarantine(instance, fault); return false; }
			if (FAILED(startup.result))
			{
				{
					std::scoped_lock lock(instance.mutex);
					instance.StopAccepting();
				}
				SetOutcome(instance, RunState::StartupFailed, static_cast<std::uint32_t>(startup.result));
				Log(LogLevel::Error, L"插件 " + instance.wideId + L" 的启动回调返回失败");
				// 启动回调里可能已经投递了任务、设了定时器：正常停止，交还的对象在这条线程上释放。
				ReleasePendingAfterStop(instance);
				return false;
			}
			// 启动回调期间插件自建的线程出了未处理异常，已被隔离（见 ReportManagedFault）。
			if (instance.externalFault.load(std::memory_order_acquire)) return false;
			SetOutcome(instance, RunState::Loaded, 0);
			Log(LogLevel::Info, L"插件 " + instance.wideId + L" 已加载");
			return true;
		}

		// 回调返回失败：插件照常运行，只在宿主日志里留一条。插件自己的日志里通常有更详细的说明（SDK 封装会写），
		// 但插件可以不写日志，宿主这一条不依赖它。高频定时器可能每次都失败，所以限制频率。只在工作线程上调用。
		void ReportCallbackResult(Instance& instance, const wchar_t* kind, HRESULT result) noexcept
		{
			if (SUCCEEDED(result)) return;
			try
			{
				const auto now = Clock::now();
				if (instance.failureReported && now - *instance.failureReported < FailureReportInterval)
				{
					++instance.failuresSkipped;
					return;
				}
				wchar_t hex[16]{};
				swprintf_s(hex, L"0x%08X", static_cast<unsigned>(result));
				std::wstring line = L"插件 " + instance.wideId + L" 的" + kind + L"回调返回失败，错误码 " + hex;
				if (instance.failuresSkipped) line += L"；此前另有 " + std::to_wstring(instance.failuresSkipped) + L" 次回调失败没有逐条记录";
				instance.failureReported = now;
				instance.failuresSkipped = 0;
				Log(LogLevel::Warn, line);
			}
			catch (...) {}
		}

		// 工作线程主循环：依次处理待释放的回调、排队的待办、到期的定时器。
		void RunLoop(Instance& instance)
		{
			FaultInfo fault;
			std::unique_lock lock(instance.mutex);
			while (true)
			{
				// 宿主已结束退出等待：这条线程是被放弃的，不再派发任何东西（包括 Release）。
				if (closed.load(std::memory_order_acquire)) return;
				// 已因托管线程的未处理异常被隔离（ReportManagedFault 已清空队列）：不再调用它的任何代码。
				if (instance.externalFault.load(std::memory_order_acquire)) return;
				if (!instance.releases.empty())
				{
					IUnknown* const released = instance.releases.back();
					instance.releases.pop_back();
					lock.unlock();
					if (!Guarded(instance, ReleaseThunk, released, &fault)) { Quarantine(instance, fault); return; }
					lock.lock();
					continue;
				}
				if (!instance.queue.empty())
				{
					Item item = std::move(instance.queue.front());
					instance.queue.pop_front();
					lock.unlock();
					if (item.kind == ItemKind::Callback)
					{
						CallbackCall call{ item.callback, true, true };
						if (!Guarded(instance, CallbackThunk, &call, &fault)) { Quarantine(instance, fault); return; }
						ReportCallbackResult(instance, L"投递任务", call.result);
					}
					else if (item.kind == ItemKind::Event)
					{
						instance.eventResult = S_OK;
						if (!Guarded(instance, EventThunk, &item.event, &fault)) { Quarantine(instance, fault); return; }
						ReportCallbackResult(instance, instance.eventKind, instance.eventResult);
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
								instance.StopAccepting();
							}
							SetOutcome(instance, RunState::StartupFailed, static_cast<std::uint32_t>(call.result));
							Log(LogLevel::Error, L"插件 " + instance.wideId + L" 的阶段回调返回失败，已停止向它派发回调");
							// 正常停止：交还的回调对象在这条线程上释放（释放时出错会改为隔离）。
							ReleasePendingAfterStop(instance);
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
							instance.StopAccepting();
						}
						SetOutcome(instance, RunState::Stopped, 0);
						// 退出回调之后不再派发任何回调；此前交还给宿主待释放的对象（退出回调里取消的定时器、注销的组件等）
						// 以及没来得及执行的回调对象在这里释放，正常退出不留引用（接口规则 9）。
						ReleasePendingAfterStop(instance);
						return;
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
					ReportCallbackResult(instance, L"定时器", call.result);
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

		// 撤掉插件在宿主一侧登记的东西（设置项事件的订阅、主栏组件、设置项的运行期状态、策略凭据、窗口挂接与定格排除）。
		// 幂等：重复调用无害，退出流程靠这一点在主线程上无条件再做一次。调用时不持有运行时的任何锁。
		void RevokeHostRegistrations(Instance& instance) noexcept
		{
			// 接收对象不释放：插件停止之后不再调用它的任何代码（接口规则 9、12）。
			try
			{
				std::scoped_lock lock(instance.mutex);
				instance.settingsSink = nullptr;
				instance.stateSink = nullptr;
				instance.stateCategories = 0;
			}
			catch (...) {}
			// 排队中的点击直接丢弃；已经改了的主栏位置保留，与用户拖动一样。
			try { (void)GlobalUiCenter().RemovePlugin(instance.id); (void)GlobalIndicators().RemovePlugin(instance.id); }
			catch (...) {}
			if (state && state->options.windows.detachPlugin) state->options.windows.detachPlugin(instance.id);
			if (state && state->options.windows.removeFreezeExcluded) state->options.windows.removeFreezeExcluded(instance.id);
			if (state && state->options.pluginStopped) state->options.pluginStopped(instance.id);
		}

		// 插件不再运行：通知宿主清掉它登记的东西（主栏组件等）。每个插件只通知一次。
		// stopNotified 只表示“已认领”，撤销可能还在进行；退出流程不以它判断撤销已经完成（见 ShutdownRuntime）。
		void NotifyStopped(Instance& instance) noexcept
		{
			if (instance.stopNotified.exchange(true, std::memory_order_acq_rel)) return;
			RevokeHostRegistrations(instance);
		}

		// 托管插件在自建线程或线程池上出现未处理异常：由引导程序集的处理器在出错线程上调用（不是插件的工作线程）。
		// assemblyPath 是出错代码所在加载上下文里的一个程序集；与某个托管插件的主程序集相同即归因到它。
		// 归因成功就按“出错隔离”处理并返回 1（处理器随即返回 true，进程继续运行），否则返回 0。
		// 这条线程上不持有宿主的任何锁；不得让 C++ 异常越过这里回到托管代码。
		int __stdcall ReportManagedFault(const wchar_t* assemblyPath, const wchar_t* description)
		{
			try
			{
				if (!state || !assemblyPath) return 0;
				Instance* target = nullptr;
				{
					// 实例表只增不减，取到的指针在进程存活期间一直有效。
					std::scoped_lock lock(state->mutex);
					for (const auto& instance : state->instances)
						if (instance->managed && CompareStringOrdinal(instance->entryPath.c_str(), -1, assemblyPath, -1, TRUE) == CSTR_EQUAL)
						{
							target = instance.get();
							break;
						}
				}
				if (!target) return 0;
				// 只处理一次；同一插件的后续异常照样认领（返回 1），不再重复隔离与禁用。
				if (target->externalFault.exchange(true, std::memory_order_acq_rel)) return 1;
				std::string detail = "0xE0434352";
				if (description && *description) detail += " " + Narrow(std::wstring_view(description).substr(0, 200));
				{
					// 与工作线程上的隔离相同：停止受理，丢掉待办与定时器（不调用、不释放插件的对象）。
					// “已隔离”与停止受理在同一把实例锁内发布，与工作线程的 SetOutcome、恢复受理互斥（见 SetOutcome）。
					// 这一段只动运行时自己的内存，宿主已结束退出等待时也照做（实例永不析构）。
					std::scoped_lock lock(target->mutex);
					target->StopAccepting();
					target->queue.clear();
					target->timers.clear();
					target->releases.clear();
					target->uiResults.clear();
					target->settingsSink = nullptr;
					target->stateSink = nullptr;
					target->stateCategories = 0;
					target->detail = detail;
					target->code.store(0xE0434352, std::memory_order_release);
					target->runState.store(RunState::Quarantined, std::memory_order_release);
				}
				// 唤醒工作线程让它退出。
				target->wake.notify_all();
				// 以下每一步都会进入宿主的设施并可能等待（写日志、自动禁用写盘、撤销登记时唤醒界面）。退出流程可能在任一步之间
				// 结束退出等待并开始拆设施，所以每一步之前各查一次 closed：关闭之后只留上面的内存标记，认领异常让进程按原计划结束
				// （退出流程本来就会在主线程上无条件撤销所有插件的登记）。
				if (closed.load(std::memory_order_acquire)) return 1;
				Log(LogLevel::Error, L"托管插件 " + target->wideId + L" 在自建线程或线程池上出现未处理的异常，已停用：" + Widen(detail));
				if (closed.load(std::memory_order_acquire)) return 1;
				if (!target->developer && !target->builtin && state->options.autoDisable)
					state->options.autoDisable({ target->id, DisableReason::FaultIsolated, detail });
				if (closed.load(std::memory_order_acquire)) return 1;
				// 登记的主栏组件、策略凭据等当场撤掉，不等工作线程（它可能正卡在插件代码里）。
				NotifyStopped(*target);
				return 1;
			}
			catch (...) { return 0; }
		}

		// 把宿主的事件放进插件的工作队列。只有正常运行中的插件才接受；whileStarting 表示启动回调还没返回时也接受，
		// 排在启动回调之后执行，用于插件在启动回调里就可能发起或订阅的事。
		bool PostEventTo(Instance& instance, std::function<void()>&& event, bool whileStarting = false) noexcept
		{
			if (!event) return false;
			if (closed.load(std::memory_order_acquire) || shuttingDown.load(std::memory_order_acquire)) return false;
			const auto running = instance.runState.load(std::memory_order_acquire);
			if (running != RunState::Loaded && !(whileStarting && running == RunState::Starting)) return false;
			try
			{
				std::scoped_lock lock(instance.mutex);
				if (!instance.acceptWork) return false;
				Item item;
				item.kind = ItemKind::Event;
				item.event = std::move(event);
				instance.queue.push_back(std::move(item));
			}
			catch (...) { return false; }
			instance.wake.notify_one();
			return true;
		}

		void ThreadMain(Instance* instance)
		{
			instance->workerThread.store(GetCurrentThreadId(), std::memory_order_release);
			if (instance->slot) instance->slot->threadId.store(GetCurrentThreadId(), std::memory_order_release);
			const bool running = Bootstrap(*instance);
			SetEvent(instance->startupDone);
			// 清理旧的插件日志要遍历目录，放在放行宿主之后，不占启动等待的时间。
			if (!closed.load(std::memory_order_acquire) && state->options.logRetention)
			{
				const LogRetention retention = state->options.logRetention();
				try { instance->logFile.Clean(retention.days, retention.maxMegabytes); }
				catch (...) {}
			}
			// 宿主已结束退出等待（启动超时的线程到这时才加载完）：不再补排就绪、退出，也不进入工作循环。
			if (running && !closed.load(std::memory_order_acquire))
			{
				// 启动超时的插件到这里才算加载完：宿主若已发过就绪或已开始退出，在这里补上。
				if (readyNotified.load(std::memory_order_acquire)) QueueReady(*instance);
				// 退出回调要等全部窗口解除挂接之后（见 ShutdownRuntime），所以这里不看 shuttingDown。
				// 两边各自“先写自己的、再读对方的”，中间隔一道全序栅栏，保证至少有一边排入。
				std::atomic_thread_fence(std::memory_order_seq_cst);
				if (shutdownOpen.load(std::memory_order_acquire)) (void)QueueShutdown(*instance, shutdownDeadlineMs);
				RunLoop(*instance);
			}
			// 线程号可能被系统复用：线程结束前从归因表里抹掉，免得以后宿主线程的崩溃被算到这个插件头上。
			if (instance->slot) instance->slot->threadId.store(0, std::memory_order_release);
			instance->workerThread.store(0, std::memory_order_release);
			// 走到这里插件已不再运行（正常停止、初始化失败或被隔离）。先通知清理、再放行等待退出的一方，
			// 这样退出等待一结束，该插件登记的东西就已经撤掉。
			// 宿主已经结束退出等待时不在这条被放弃的线程上通知：退出流程会在主线程上补。
			if (!closed.load(std::memory_order_acquire)) NotifyStopped(*instance);
			// 线程到此结束：无论是正常停止、初始化失败还是被隔离，都让等待退出的一方不必再等。
			SetEvent(instance->shutdownDone);
		}

		// 建立本进程的会话记录文件并映射进内存。独占打开，句柄一直持有到进程结束：
		// 别的进程打不开它，就知道它的主人还活着。
		// 文件句柄与映射故意不关闭——被放弃的插件线程可能在进程结束前仍在写标志。
		void OpenSession(const fs::path& root)
		{
			// 内置插件总会加载，而插件根目录在新装且没开其他插件功能时还不存在：先建根目录（只建它，不建各插件目录）。
			{ std::error_code ignored; fs::create_directories(root, ignored); }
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

		// 把插件日志文件的变化记进宿主日志，并转成接口的返回值。
		HRESULT ReportLogFile(Instance& instance, const PluginLogResult& result)
		{
			switch (result.event)
			{
			case PluginLogEvent::Opened:
				Log(LogLevel::Info, L"插件 " + instance.wideId + L" 的日志写入 " + instance.logFile.FilePath());
				break;
			case PluginLogEvent::Failed:
				Log(LogLevel::Warn, L"插件 " + instance.wideId + L" 的日志文件无法建立或写入，本次运行不再记录它的日志："
					+ (result.error == ERROR_STOPPED_ON_SYMLINK ? std::wstring(L"Logs 目录是符号链接或目录联接")
						: L"系统错误码 " + std::to_wstring(result.error)));
				break;
			case PluginLogEvent::Full:
				Log(LogLevel::Warn, L"插件 " + instance.wideId + L" 的日志文件已达到大小上限，本次运行不再记录它的日志");
				break;
			default: break;
			}
			return result.error ? HRESULT_FROM_WIN32(result.error) : S_OK;
		}

		// 写在插件日志开头的说明。
		std::string LogFileHeader(const LoadRequest& request)
		{
			const char* architecture = state->options.architecture == Architecture::Arm64 ? "arm64"
				: state->options.architecture == Architecture::X86 ? "x86" : "x64";
			return "plugin=" + request.id + " version=" + (request.version.empty() ? std::string("unknown") : request.version)
				+ "\r\nhost=" + Narrow(state->options.hostVersionString) + " arch=" + architecture
				+ " pid=" + std::to_string(GetCurrentProcessId());
		}

		// ---- 服务实现 ----
		HRESULT STDMETHODCALLTYPE LogService::Write(std::uint32_t level, const wchar_t* message)
		{
			if (!message) return E_POINTER;
			if (level > INKEYS_LOG_ERROR) return E_INVALIDARG;
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			try
			{
				std::size_t length = wcsnlen(message, MaxLogCharacters + 1);
				const bool truncated = length > MaxLogCharacters;
				if (truncated)
				{
					length = MaxLogCharacters;
					if (IS_HIGH_SURROGATE(message[length - 1])) --length; // 不从一个字符中间截断
				}
				const std::wstring_view text(message, length);
				// 开发加载的插件：日志同时送到调试器，开发者在 Visual Studio 的输出窗口里就能看到。不受日志等级影响。
				if (owner->developer) OutputDebugStringW((L"[" + owner->wideId + L"] " + std::wstring(text) + L"\n").c_str());
				if (state->options.logEnabled && !state->options.logEnabled(static_cast<LogLevel>(level))) return S_OK;
				return ReportLogFile(*owner, owner->logFile.Write(level, text, truncated));
			}
			catch (...) { return E_OUTOFMEMORY; }
		}

		HRESULT STDMETHODCALLTYPE LogService::Open()
		{
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			try { return ReportLogFile(*owner, owner->logFile.Open()); }
			catch (...) { return E_OUTOFMEMORY; }
		}

		HRESULT STDMETHODCALLTYPE LogService::GetState(std::uint32_t* state)
		{
			if (!state) return E_POINTER;
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			try { *state = static_cast<std::uint32_t>(owner->logFile.State()); }
			catch (...) { return E_FAIL; }
			return S_OK;
		}

		HRESULT STDMETHODCALLTYPE LogService::GetFilePath(IInkeysString** path)
		{
			if (!path) return E_POINTER;
			*path = nullptr;
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			try
			{
				std::wstring file = owner->logFile.FilePath();
				return file.empty() ? S_FALSE : ReturnString(path, std::move(file));
			}
			catch (...) { return E_OUTOFMEMORY; }
		}

		HRESULT STDMETHODCALLTYPE LogService::GetDirectory(IInkeysString** path)
		{
			if (!path) return E_POINTER;
			*path = nullptr;
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			try { return ReturnString(path, owner->logFile.Directory()); }
			catch (...) { return E_OUTOFMEMORY; }
		}

		HRESULT STDMETHODCALLTYPE PathsService::GetPluginDirectory(IInkeysString** path)
		{
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			try
			{
				// 内置插件的目录不在启动时创建，插件要用时才建。
				if (owner->builtin) { std::error_code error; fs::create_directories(owner->directory, error); }
				return ReturnString(path, owner->directory.wstring() + L"\\");
			}
			catch (...) { return E_OUTOFMEMORY; }
		}
		HRESULT STDMETHODCALLTYPE PathsService::GetDataDirectory(IInkeysString** path)
		{
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			try
			{
				if (owner->builtin) { std::error_code error; fs::create_directories(owner->dataDirectory, error); }
				return ReturnString(path, owner->dataDirectory.wstring() + L"\\");
			}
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

		// ---- 主栏组件（inkeys.bar）----
		// 一次注册在宿主一侧的状态。句柄对象、目录里的点击处理函数、排队中的点击事件共同持有它。
		// 它的析构不碰插件的代码：接收对象只经工作线程的 releases 释放，插件停止后就不再释放（接口规则 9、12）。
		struct BarComponentState
		{
			Instance* owner = nullptr;
			std::string id;                          // 完整 ID
			std::uint64_t token = 0;                 // 目录里的注册编号
			IInkeysBarComponentSink* sink = nullptr; // 已 AddRef
			std::atomic<bool> removed{ false };      // 已注销：之后才轮到的点击不再派发
		};

		// 目录里登记的点击处理函数：在触发点击的线程（界面交互线程）上执行，只做一次入队。
		bool PostBarClick(const std::shared_ptr<BarComponentState>& component, std::uint32_t environment) noexcept
		{
			try
			{
				// 插件已停止或正在退出时投递失败：用户的点击静默丢弃，其他插件发起的点击得到“忙”。
				return PostEventTo(*component->owner, [component, environment]
				{
					// 这里已在插件工作线程上。注销之后才轮到的点击不派发：接收对象可能已经在这条线程上释放了。
					if (component->removed.load(std::memory_order_acquire)) return;
					const InkeysBarClick click{ sizeof(InkeysBarClick), environment };
					component->owner->eventKind = L"主栏点击";
					component->owner->eventResult = component->sink->OnClick(&click);
				});
			}
			catch (...) { return false; }
		}

		// 交给插件的组件句柄。最后一次 Release 等同 Remove（接口规则 13）。
		class BarComponentHandle final : public IInkeysBarComponent
		{
		public:
			explicit BarComponentHandle(std::shared_ptr<BarComponentState> component) : component_(std::move(component)) {}
			HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override
			{
				if (!object) return E_POINTER;
				if (IsEqualIID(iid, __uuidof(IUnknown)) || IsEqualIID(iid, __uuidof(IInkeysBarComponent)))
				{
					*object = static_cast<IInkeysBarComponent*>(this);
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
				if (remaining == 0)
				{
					(void)Detach();
					delete this;
				}
				return remaining;
			}
			HRESULT STDMETHODCALLTYPE SetEnabled(BOOL enabled) override
			{
				return Apply([&](BarComponentCatalog& catalog)
					{ return catalog.SetEnabled(component_->id, enabled != FALSE, component_->token); });
			}
			HRESULT STDMETHODCALLTYPE SetSelected(BOOL selected) override
			{
				return Apply([&](BarComponentCatalog& catalog)
					{ return catalog.SetSelected(component_->id, selected != FALSE, component_->token); });
			}
			HRESULT STDMETHODCALLTYPE SetLabel(const wchar_t* label) override
			{
				return Apply([&](BarComponentCatalog& catalog)
				{
					if (!label) return catalog.SetLabel(component_->id, nullptr, component_->token);
					// 多取一个字符，让目录按上限截断时能认出代理项。
					const std::wstring text(label, wcsnlen(label, MaxBarLabelLength + 1));
					return catalog.SetLabel(component_->id, &text, component_->token);
				});
			}
			HRESULT STDMETHODCALLTYPE Remove() override { return Detach(); }

		private:
			// 改状态的公共部分：先看句柄是否还有效，再改目录。
			template <typename Change>
			HRESULT Apply(Change&& change) noexcept
			{
				if (closed.load(std::memory_order_acquire)) return E_ABORT;
				try
				{
					{
						std::scoped_lock lock(component_->owner->mutex);
						if (!component_->owner->acceptWork) return HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
					}
					if (component_->removed.load(std::memory_order_acquire)) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
					if (change(GlobalBarCatalog()) == BarCatalogResult::Ok) return S_OK;
					// 目录里已经没有这一项：要么刚被别的线程注销，要么插件刚停止、组件已被撤掉。
					return HRESULT_FROM_WIN32(component_->removed.load(std::memory_order_acquire) ? ERROR_NOT_FOUND : ERROR_INVALID_STATE);
				}
				catch (...) { return E_OUTOFMEMORY; }
			}

			// 注销：从目录里撤掉，并把接收对象交给工作线程释放。重复调用无害。
			HRESULT Detach() noexcept
			{
				if (closed.load(std::memory_order_acquire)) return E_ABORT;
				Instance& owner = *component_->owner;
				bool first = false;
				try
				{
					std::scoped_lock lock(owner.mutex);
					// 插件已停止：组件已由宿主撤掉；接收对象不再释放（此后不调用插件的任何代码）。
					if (!owner.acceptWork) return HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
					if (!component_->removed.load(std::memory_order_acquire))
					{
						// 先排进释放队列再立标志：排队失败（内存不足）时保持未注销，调用方可以重试。
						// 工作线程可能正在执行这个接收对象的 OnClick，所以释放交给它在两次回调之间做。
						owner.releases.push_back(component_->sink);
						component_->removed.store(true, std::memory_order_release);
						first = true;
					}
				}
				catch (...) { return E_OUTOFMEMORY; }
				if (!first) return S_FALSE;
				(void)GlobalBarCatalog().Remove(component_->id, component_->token);
				owner.wake.notify_one();
				return S_OK;
			}

			std::atomic<ULONG> references_{ 1 };
			const std::shared_ptr<BarComponentState> component_;
		};

		// 把调用方给的字符串按上限复制出来；空指针视为空串。多取一个字符，让目录截断时能认出代理项。
		std::wstring BoundedCopy(const wchar_t* text, std::size_t maxLength)
		{
			return text ? std::wstring(text, wcsnlen(text, maxLength + 1)) : std::wstring();
		}

		HRESULT STDMETHODCALLTYPE BarService::RegisterComponent(const InkeysBarComponentDesc* desc, IInkeysBarComponentSink* sink,
			IInkeysBarComponent** component)
		{
			if (!desc || !sink || !component) return E_POINTER;
			*component = nullptr;
			if (desc->size < sizeof(InkeysBarComponentDesc) || !desc->localId || !desc->title || !desc->iconPath) return E_INVALIDARG;
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			try
			{
				// 传入的字符串只在本次调用期间有效，先按上限复制。
				const std::size_t idLength = wcsnlen(desc->localId, MaxBarLocalIdLength + 1);
				const std::size_t pathLength = wcsnlen(desc->iconPath, MaxIconPathCharacters + 1);
				if (idLength == 0 || idLength > MaxBarLocalIdLength || pathLength == 0 || pathLength > MaxIconPathCharacters)
					return E_INVALIDARG;
				BarRegistration registration;
				registration.pluginId = owner->id;
				for (std::size_t index = 0; index < idLength; ++index)
				{
					// 本地 ID 只含 ASCII 字符；其余的直接判为不合法。
					if (desc->localId[index] > 0x7F) return E_INVALIDARG;
					registration.localId.push_back(static_cast<char>(desc->localId[index]));
				}
				registration.title = BoundedCopy(desc->title, MaxBarTitleLength);
				registration.label = BoundedCopy(desc->label, MaxBarLabelLength);
				registration.description = BoundedCopy(desc->description, MaxBarDescriptionLength);
				if (!IsValidBarLocalId(registration.localId) || registration.title.empty()) return E_INVALIDARG;
				const std::wstring wideLocalId(desc->localId, idLength);

				// 图标在这里读入（发生在插件自己的调用线程上），之后界面一侧不再碰磁盘。
				// 内置插件的图标来自宿主资源，校验与 SVG / PNG 的判定和读文件相同。
				const std::wstring_view iconPath(desc->iconPath, pathLength);
				BarIconResult icon;
				if (owner->builtin)
				{
					const std::string relative = Narrow(iconPath);
					if (auto bytes = ReadBuiltinFile(*owner->builtin, relative)) icon = ParseBarIconData(relative, std::move(*bytes));
					else icon.error = BarIconError::NotFound;
				}
				else icon = ReadBarIconFile(owner->directory, Narrow(iconPath));
				if (!icon.icon)
				{
					Log(LogLevel::Warn, L"插件 " + owner->wideId + L" 注册主栏组件 " + wideLocalId + L" 失败：图标 "
						+ std::wstring(iconPath) + L" 不可用（原因 " + std::to_wstring(static_cast<int>(icon.error)) + L"）");
					if (icon.error == BarIconError::NotFound) return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
					return icon.error == BarIconError::ReadFailed ? E_FAIL : E_INVALIDARG;
				}
				registration.icon = std::move(*icon.icon);

				auto record = std::make_shared<BarComponentState>();
				record->owner = owner;
				record->id = MakeBarComponentId(owner->id, registration.localId);
				record->sink = sink;
				registration.click = [record](std::uint32_t environment) { return PostBarClick(record, environment); };
				auto handle = std::make_unique<BarComponentHandle>(record);

				// 先持有接收对象的引用，再让目录看到这个组件：一旦登记，点击随时可能到来。
				// AddRef / Release 是插件的代码，放在宿主的锁之外；受理失败时当场释放（接口规则 9）。
				sink->AddRef();
				BarCatalogResult result = BarCatalogResult::NotFound;
				bool running = false;
				bool failed = false;
				try
				{
					// 在插件的锁内登记：与“插件停止后撤掉它的全部组件”互斥，停止之后不会再有组件漏进目录。
					std::scoped_lock lock(owner->mutex);
					running = owner->acceptWork && !closed.load(std::memory_order_acquire);
					if (running) result = GlobalBarCatalog().Register(std::move(registration), &record->token);
				}
				catch (...) { failed = true; }
				if (failed || !running || result != BarCatalogResult::Ok)
				{
					sink->Release();
					if (failed) return E_OUTOFMEMORY;
					if (!running) return HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
					try
					{
						Log(LogLevel::Warn, L"插件 " + owner->wideId + L" 注册主栏组件 " + wideLocalId + L" 失败（原因 "
							+ std::to_wstring(static_cast<int>(result)) + L"）");
					}
					catch (...) {}
					if (result == BarCatalogResult::AlreadyExists) return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
					// 每个插件的组件数有上限。
					if (result == BarCatalogResult::LimitReached) return HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
					return E_INVALIDARG;
				}
				*component = handle.release();
				try { Log(LogLevel::Info, L"插件 " + owner->wideId + L" 注册了主栏组件 " + wideLocalId); }
				catch (...) {}
				return S_OK;
			}
			catch (...) { return E_OUTOFMEMORY; }
		}

		// ---- 设置项（inkeys.settings）----
		// 声明与取值都在 Inkeys.Plugin.Settings 的取值表里（扫描时读入），这里只做接口边界上的转换。

		// 条目 ID 只含 ASCII 字母、数字、'-'、'_'。不合规的 ID 不可能出现在声明里，直接按“找不到”处理。
		bool NarrowSettingItemId(const wchar_t* itemId, std::string& narrow)
		{
			const std::size_t length = wcsnlen(itemId, MaxSettingIdLength + 1);
			if (length == 0 || length > MaxSettingIdLength) return false;
			narrow.clear();
			for (std::size_t index = 0; index < length; ++index)
			{
				if (itemId[index] > 0x7F) return false;
				narrow.push_back(static_cast<char>(itemId[index]));
			}
			return true;
		}

		HRESULT SettingsHresult(SettingsResult result) noexcept
		{
			switch (result)
			{
			case SettingsResult::Ok: return S_OK;
			case SettingsResult::NotFound: return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
			case SettingsResult::TypeMismatch: return HRESULT_FROM_WIN32(ERROR_DATATYPE_MISMATCH);
			default: return E_INVALIDARG; // 越界、不是声明里的选项、超过文本长度上限
			}
		}

		// 服务入口的公共检查：退出等待结束后一律拒绝；插件对象创建之前、插件停止之后不可用。
		HRESULT SettingsUsable(Instance& owner)
		{
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			std::scoped_lock lock(owner.mutex);
			return owner.acceptWork ? S_OK : HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
		}

		HRESULT ReadSetting(Instance& owner, const wchar_t* itemId, SettingValueKind kind, SettingValue& value) noexcept
		{
			try
			{
				if (const HRESULT usable = SettingsUsable(owner); FAILED(usable)) return usable;
				std::string id;
				if (!NarrowSettingItemId(itemId, id)) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
				return SettingsHresult(GlobalSettingsStore().Get(owner.id, id, kind, value));
			}
			catch (...) { return E_OUTOFMEMORY; }
		}

		HRESULT WriteSetting(Instance& owner, const wchar_t* itemId, const SettingValue& value) noexcept
		{
			try
			{
				if (const HRESULT usable = SettingsUsable(owner); FAILED(usable)) return usable;
				std::string id;
				if (!NarrowSettingItemId(itemId, id)) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
				const SettingsResult result = GlobalSettingsStore().Set(owner.id, id, value);
				// 插件自己写的值当场落盘（发生在它自己的调用线程上），不产生 OnChanged。
				// 不论值是否变了都调 Flush：上次写盘失败、取值表还是脏的时候，同值再写一次也要再试（Flush 在不脏时直接返回成功）。
				// 没写成时内存里的值已经更新、本次运行里有效，下次保存时再试；仍然返回成功（已发布的语义），只记警告。
				if (result == SettingsResult::Ok && !GlobalSettingsStore().Flush(owner.id))
					Log(LogLevel::Warn, L"插件 " + owner.wideId + L" 的设置项取值没能写盘（" + Widen(id) + L"），下次保存时再试");
				return SettingsHresult(result);
			}
			catch (...) { return E_OUTOFMEMORY; }
		}

		HRESULT STDMETHODCALLTYPE SettingsService::GetBool(const wchar_t* itemId, BOOL* value)
		{
			if (!itemId || !value) return E_POINTER;
			SettingValue stored;
			const HRESULT result = ReadSetting(*owner, itemId, SettingValueKind::Bool, stored);
			if (SUCCEEDED(result)) *value = stored.boolean ? TRUE : FALSE;
			return result;
		}
		HRESULT STDMETHODCALLTYPE SettingsService::GetInt(const wchar_t* itemId, std::int64_t* value)
		{
			if (!itemId || !value) return E_POINTER;
			SettingValue stored;
			const HRESULT result = ReadSetting(*owner, itemId, SettingValueKind::Int, stored);
			if (SUCCEEDED(result)) *value = stored.integer;
			return result;
		}
		HRESULT STDMETHODCALLTYPE SettingsService::GetNumber(const wchar_t* itemId, double* value)
		{
			if (!itemId || !value) return E_POINTER;
			SettingValue stored;
			const HRESULT result = ReadSetting(*owner, itemId, SettingValueKind::Number, stored);
			if (SUCCEEDED(result)) *value = stored.number;
			return result;
		}
		HRESULT STDMETHODCALLTYPE SettingsService::GetString(const wchar_t* itemId, IInkeysString** value)
		{
			if (!itemId || !value) return E_POINTER;
			*value = nullptr;
			SettingValue stored;
			const HRESULT result = ReadSetting(*owner, itemId, SettingValueKind::String, stored);
			if (FAILED(result)) return result;
			try { return ReturnString(value, Widen(stored.text)); }
			catch (...) { return E_OUTOFMEMORY; }
		}

		HRESULT STDMETHODCALLTYPE SettingsService::SetBool(const wchar_t* itemId, BOOL value)
		{
			if (!itemId) return E_POINTER;
			return WriteSetting(*owner, itemId, SettingValue::Bool(value != FALSE));
		}
		HRESULT STDMETHODCALLTYPE SettingsService::SetInt(const wchar_t* itemId, std::int64_t value)
		{
			if (!itemId) return E_POINTER;
			return WriteSetting(*owner, itemId, SettingValue::Int(value));
		}
		HRESULT STDMETHODCALLTYPE SettingsService::SetNumber(const wchar_t* itemId, double value)
		{
			if (!itemId) return E_POINTER;
			return WriteSetting(*owner, itemId, SettingValue::Number(value));
		}
		HRESULT STDMETHODCALLTYPE SettingsService::SetString(const wchar_t* itemId, const wchar_t* value)
		{
			if (!itemId || !value) return E_POINTER;
			// 传入的字符串只在本次调用期间有效，按上限复制；超过任何文本条目都可能有的长度上限时直接拒绝。
			const std::size_t length = wcsnlen(value, MaxSettingTextLength + 1);
			if (length > MaxSettingTextLength) return E_INVALIDARG;
			try { return WriteSetting(*owner, itemId, SettingValue::String(Narrow(std::wstring_view(value, length)))); }
			catch (...) { return E_OUTOFMEMORY; }
		}

		// 改运行期状态的公共部分。在插件的锁内改：与“插件停止后清掉运行期状态”互斥，停止之后不会再有状态漏进去。
		template <typename Change>
		HRESULT ChangeSettingState(Instance& owner, const wchar_t* itemId, Change&& change) noexcept
		{
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			try
			{
				std::string id;
				if (!NarrowSettingItemId(itemId, id)) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
				std::scoped_lock lock(owner.mutex);
				if (!owner.acceptWork || closed.load(std::memory_order_acquire)) return HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
				return SettingsHresult(change(GlobalSettingsStore(), id));
			}
			catch (...) { return E_OUTOFMEMORY; }
		}

		HRESULT STDMETHODCALLTYPE SettingsService::SetItemEnabled(const wchar_t* itemId, BOOL enabled)
		{
			if (!itemId) return E_POINTER;
			return ChangeSettingState(*owner, itemId, [&](SettingsStore& store, const std::string& id)
				{ return store.SetItemEnabled(owner->id, id, enabled != FALSE); });
		}
		HRESULT STDMETHODCALLTYPE SettingsService::SetItemDescription(const wchar_t* itemId, const wchar_t* description)
		{
			if (!itemId) return E_POINTER;
			return ChangeSettingState(*owner, itemId, [&](SettingsStore& store, const std::string& id)
			{
				if (!description) return store.SetItemDescription(owner->id, id, nullptr);
				// 多取一个字符，让取值表按上限截断时能认出代理项。
				const std::string text = Narrow(BoundedCopy(description, MaxSettingDescriptionLength));
				return store.SetItemDescription(owner->id, id, &text);
			});
		}

		HRESULT STDMETHODCALLTYPE SettingsService::Subscribe(IInkeysSettingsSink* sink)
		{
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			// 先持有新接收对象的引用，再让工作线程看到它。AddRef / Release 是插件的代码，放在宿主的锁之外；
			// 受理失败时当场释放（接口规则 9、12）。
			if (sink) sink->AddRef();
			bool accepted = false;
			bool failed = false;
			try
			{
				std::scoped_lock lock(owner->mutex);
				if (owner->acceptWork && !closed.load(std::memory_order_acquire))
				{
					// 换下来的那一个交给工作线程释放：它可能正在执行这个接收对象的回调。
					// 先排进释放队列再换指针：排队失败（内存不足）时保持原样。
					if (owner->settingsSink) owner->releases.push_back(owner->settingsSink);
					owner->settingsSink = sink;
					accepted = true;
				}
			}
			catch (...) { failed = true; }
			if (!accepted)
			{
				if (sink) sink->Release();
				return failed ? E_OUTOFMEMORY : HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
			}
			owner->wake.notify_one();
			return S_OK;
		}

		// ---- 策略开关（inkeys.policy）----
		// 登记表在 Inkeys.Plugin.Policy 的策略中心里。这里的每次读写都在插件实例的锁之外调用策略中心：
		// 中心的变化通知会唤醒主栏，不能夹在插件实例的锁里。与“插件停止后收回全部凭据”的互斥见 Deny。
		struct PolicyTokenState
		{
			Instance* owner = nullptr;
			std::uint64_t token = 0;
			std::wstring feature;               // 只用于日志
			std::atomic<bool> revoked{ false };
		};

		// 插件停止后（已停止、已隔离、退出等待已结束）它登记的东西（策略凭据、窗口挂接）随之被收回，句柄方法一律失败。
		bool RegistrationsClosed(Instance& owner)
		{
			if (closed.load(std::memory_order_acquire)) return true;
			std::scoped_lock lock(owner.mutex);
			return !owner.acceptWork || owner.stopNotified.load(std::memory_order_acquire);
		}

		// 交给插件的凭据。最后一次 Release 等同 Revoke（接口规则 13）。
		class PolicyTokenHandle final : public IInkeysPolicyToken
		{
		public:
			explicit PolicyTokenHandle(std::shared_ptr<PolicyTokenState> state) : state_(std::move(state)) {}
			HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override
			{
				if (!object) return E_POINTER;
				if (IsEqualIID(iid, __uuidof(IUnknown)) || IsEqualIID(iid, __uuidof(IInkeysPolicyToken)))
				{
					*object = static_cast<IInkeysPolicyToken*>(this);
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
				if (remaining == 0)
				{
					(void)Revoke();
					delete this;
				}
				return remaining;
			}
			HRESULT STDMETHODCALLTYPE Revoke() override
			{
				if (closed.load(std::memory_order_acquire)) return E_ABORT;
				try
				{
					if (RegistrationsClosed(*state_->owner)) return HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
					// 重复调用无害。
					if (state_->revoked.exchange(true, std::memory_order_acq_rel)) return S_FALSE;
					if (GlobalPolicyCenter().Revoke(state_->token))
						Log(LogLevel::Info, L"插件 " + state_->owner->wideId + L" 解除了功能点 " + state_->feature + L" 的禁用");
					return S_OK;
				}
				catch (...) { return E_OUTOFMEMORY; }
			}

		private:
			std::atomic<ULONG> references_{ 1 };
			const std::shared_ptr<PolicyTokenState> state_;
		};

		HRESULT STDMETHODCALLTYPE PolicyService::Deny(const wchar_t* featureId, const wchar_t* reason, IInkeysPolicyToken** token)
		{
			if (!featureId || !reason || !token) return E_POINTER;
			*token = nullptr;
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			try
			{
				// 功能点名只含 ASCII；其余字符或超长都按“不认识的功能点”处理。
				const std::size_t featureLength = wcsnlen(featureId, MaxPolicyFeatureLength + 1);
				if (featureLength == 0 || featureLength > MaxPolicyFeatureLength) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
				std::string feature;
				for (std::size_t index = 0; index < featureLength; ++index)
				{
					if (featureId[index] > 0x7F) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
					feature.push_back(static_cast<char>(featureId[index]));
				}
				if (!IsKnownPolicyFeature(feature)) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
				// 原因必填：传入的字符串只在本次调用期间有效，按上限复制；策略中心再清理控制字符。
				std::wstring text = BoundedCopy(reason, MaxPolicyReasonLength);
				// 只有空白（含控制字符与全角空格）也算空。
				if (std::all_of(text.begin(), text.end(), [](wchar_t c) { return c <= 0x20 || c == 0x7F || c == 0x3000 || iswspace(c); }))
					return E_INVALIDARG;

				if (RegistrationsClosed(*owner)) return HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
				auto state = std::make_shared<PolicyTokenState>();
				state->owner = owner;
				state->feature = Widen(feature);
				// 句柄先建好（分配失败时还没登记，不留残余）；凭据号随后写进共享的状态。
				auto handle = std::make_unique<PolicyTokenHandle>(state);
				const std::wstring logReason = text;
				const PolicyResult result = GlobalPolicyCenter().Deny(owner->id, feature, std::move(text), &state->token);
				if (result == PolicyResult::LimitReached) return HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
				if (result == PolicyResult::UnknownFeature) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
				if (result != PolicyResult::Ok) return E_INVALIDARG;
				// 与停止通知的互斥：登记之后在插件的锁内再看一次。停止通知先置标志、再取这把锁、最后才收回凭据——
				// 这里若还没看到标志，收回一定发生在这次登记之后，会把它一起收回；看到了就自己撤掉，不留残余。
				if (RegistrationsClosed(*owner))
				{
					(void)GlobalPolicyCenter().Revoke(state->token);
					return HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
				}
				*token = handle.release();
				// 原因只记进日志，本任务不在界面显示（以后由消息气泡显示）。
				try { Log(LogLevel::Info, L"插件 " + owner->wideId + L" 禁用了功能点 " + Widen(feature) + L"，原因：" + logReason); }
				catch (...) {}
				return S_OK;
			}
			catch (...) { return E_OUTOFMEMORY; }
		}

		// ---- 窗口层级（inkeys.windows）----
		// 登记表在窗口服务里，这里只做参数检查、线程检查与插件生命周期的互斥。
		class WindowListObject final : public IInkeysWindowList
		{
		public:
			explicit WindowListObject(std::vector<HostWindow> windows) : windows_(std::move(windows)) {}
			HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override
			{
				if (!object) return E_POINTER;
				if (IsEqualIID(iid, __uuidof(IUnknown)) || IsEqualIID(iid, __uuidof(IInkeysWindowList)))
				{
					*object = static_cast<IInkeysWindowList*>(this);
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
			HRESULT STDMETHODCALLTYPE GetCount(std::uint32_t* count) override
			{
				if (!count) return E_POINTER;
				*count = static_cast<std::uint32_t>(windows_.size());
				return S_OK;
			}
			HRESULT STDMETHODCALLTYPE GetAt(std::uint32_t index, InkeysWindowInfo* info) override
			{
				if (!info) return E_POINTER;
				if (info->size < sizeof(InkeysWindowInfo) || index >= windows_.size()) return E_INVALIDARG;
				const HostWindow& window = windows_[index];
				info->flags = window.flags;
				info->hwnd = window.hwnd;
				info->owner = window.owner;
				info->bounds = window.bounds;
				info->zOrder = index;
				info->reserved = 0;
				info->id = window.id.c_str();
				info->title = window.title.c_str();
				return S_OK;
			}

		private:
			std::atomic<ULONG> references_{ 1 };
			const std::vector<HostWindow> windows_;
		};

		struct WindowAttachmentState
		{
			Instance* owner = nullptr;
			std::uint64_t token = 0;
			std::atomic<bool> detached{ false };
		};

		[[nodiscard]] bool ParseWindowAnchor(const wchar_t* text, HostWindowAnchor& anchor) noexcept
		{
			if (wcscmp(text, INKEYS_WINDOW_ANCHOR_BAR) == 0) anchor = HostWindowAnchor::Bar;
			else if (wcscmp(text, INKEYS_WINDOW_ANCHOR_CANVAS) == 0) anchor = HostWindowAnchor::Canvas;
			else if (wcscmp(text, INKEYS_WINDOW_ANCHOR_DRAWING) == 0) anchor = HostWindowAnchor::Drawing;
			else return false;
			return true;
		}

		// 交给插件的挂接句柄。最后一次 Release 等同 Detach（接口规则 13）。
		class WindowAttachmentHandle final : public IInkeysWindowAttachment
		{
		public:
			explicit WindowAttachmentHandle(std::shared_ptr<WindowAttachmentState> state) : state_(std::move(state)) {}
			HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override
			{
				if (!object) return E_POINTER;
				if (IsEqualIID(iid, __uuidof(IUnknown)) || IsEqualIID(iid, __uuidof(IInkeysWindowAttachment)))
				{
					*object = static_cast<IInkeysWindowAttachment*>(this);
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
				if (remaining == 0)
				{
					(void)Detach();
					delete this;
				}
				return remaining;
			}
			HRESULT STDMETHODCALLTYPE SetAnchor(const wchar_t* anchor) override
			{
				if (!anchor) return E_POINTER;
				if (closed.load(std::memory_order_acquire)) return E_ABORT;
				HostWindowAnchor parsed{};
				if (!ParseWindowAnchor(anchor, parsed)) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
				if (RegistrationsClosed(*state_->owner) || state_->detached.load(std::memory_order_acquire))
					return HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
				return state->options.windows.setAnchor(state_->token, parsed);
			}
			HRESULT STDMETHODCALLTYPE GetState(std::uint32_t* value) override
			{
				if (!value) return E_POINTER;
				if (closed.load(std::memory_order_acquire)) return E_ABORT;
				if (RegistrationsClosed(*state_->owner)) return HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
				*value = state_->detached.load(std::memory_order_acquire) ? INKEYS_ATTACH_ENDED : state->options.windows.state(state_->token);
				return S_OK;
			}
			HRESULT STDMETHODCALLTYPE Detach() override
			{
				if (closed.load(std::memory_order_acquire)) return E_ABORT;
				if (RegistrationsClosed(*state_->owner)) return HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
				// 重复调用无害。
				if (state_->detached.exchange(true, std::memory_order_acq_rel)) return S_FALSE;
				state->options.windows.detach(state_->token);
				return S_OK;
			}

		private:
			std::atomic<ULONG> references_{ 1 };
			const std::shared_ptr<WindowAttachmentState> state_;
		};

		// 插件的工作线程不处理窗口消息，在上面创建的窗口一旦挂接就会拖住窗口线程。任何一个插件的工作线程都算。
		[[nodiscard]] bool CreatedOnPluginWorker(HWND window)
		{
			const DWORD thread = GetWindowThreadProcessId(window, nullptr);
			if (!thread) return false;
			std::scoped_lock lock(state->mutex);
			return std::any_of(state->instances.begin(), state->instances.end(), [thread](const auto& instance)
				{ return instance->workerThread.load(std::memory_order_acquire) == thread; });
		}

		HRESULT STDMETHODCALLTYPE WindowsService::GetWindows(IInkeysWindowList** list)
		{
			if (!list) return E_POINTER;
			*list = nullptr;
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			try { *list = new WindowListObject(state->options.windows.list()); }
			catch (...) { return E_OUTOFMEMORY; }
			return S_OK;
		}

		HRESULT STDMETHODCALLTYPE WindowsService::Attach(HWND window, const wchar_t* anchor, IInkeysWindowAttachment** attachment)
		{
			if (!anchor || !attachment) return E_POINTER;
			*attachment = nullptr;
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			try
			{
				HostWindowAnchor parsed{};
				if (!ParseWindowAnchor(anchor, parsed)) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
				// 宿主已开始退出时不再受理：插件在退出回调里往往不再处理窗口消息，此时已统一解除（见 ShutdownRuntime）。
				const auto refused = [this] { return shuttingDown.load(std::memory_order_acquire) || RegistrationsClosed(*owner); };
				if (refused()) return HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
				if (CreatedOnPluginWorker(window)) return HRESULT_FROM_WIN32(ERROR_INVALID_THREAD_ID);
				// 句柄先建好（分配失败时还没登记，不留残余）；凭据号随后写进共享的状态。
				auto shared = std::make_shared<WindowAttachmentState>();
				shared->owner = owner;
				shared->detached.store(true, std::memory_order_release);
				auto handle = std::make_unique<WindowAttachmentHandle>(shared);
				const HRESULT result = state->options.windows.attach(owner->id, window, parsed, &shared->token);
				if (FAILED(result)) return result;
				// 与停止通知、退出流程的互斥同 PolicyService::Deny：它们先置标志再收回，这里登记之后再看一次标志。
				if (refused())
				{
					state->options.windows.detach(shared->token);
					return HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
				}
				shared->detached.store(false, std::memory_order_release);
				*attachment = handle.release();
				return S_OK;
			}
			catch (...) { return E_OUTOFMEMORY; }
		}

		HRESULT STDMETHODCALLTYPE WindowsService::SetFreezeExcluded(HWND window, BOOL excluded)
		{
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			try
			{
				if (RegistrationsClosed(*owner)) return HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
				const HRESULT result = state->options.windows.setFreezeExcluded(owner->id, window, excluded != FALSE);
				if (SUCCEEDED(result) && excluded && RegistrationsClosed(*owner))
				{
					// 停止通知已经收回过一次，这次登记晚于它，自己撤掉。插件已停止，整体收回即可。
					state->options.windows.removeFreezeExcluded(owner->id);
					return HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
				}
				return result;
			}
			catch (...) { return E_OUTOFMEMORY; }
		}

		// ---- 界面按钮与主栏位置（inkeys.ui）----
		// 状态与动作队列都在 Inkeys.Plugin.UiCenter，这里只做参数检查、结果换算与回报。
		HRESULT ToHresult(UiActionResult result) noexcept
		{
			switch (result)
			{
			case UiActionResult::Ok: return S_OK;
			case UiActionResult::NotFound: return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
			case UiActionResult::NotSupported: return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
			case UiActionResult::Unavailable: return HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
			case UiActionResult::Busy: return HRESULT_FROM_WIN32(ERROR_BUSY);
			case UiActionResult::OutOfScreen: return E_BOUNDS;
			case UiActionResult::LimitReached: return HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
			case UiActionResult::Ended: return HRESULT_FROM_WIN32(ERROR_OPERATION_ABORTED);
			}
			return E_FAIL;
		}

		class UiElementListObject final : public IInkeysUiElementList
		{
		public:
			explicit UiElementListObject(std::shared_ptr<const UiElementSet> set)
			{
				if (!set) return;
				entries_.reserve(set->elements.size());
				for (const UiElement& element : set->elements)
					entries_.push_back({ Widen(element.id), Widen(element.list), element.name, element.flags });
			}
			HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override
			{
				if (!object) return E_POINTER;
				if (IsEqualIID(iid, __uuidof(IUnknown)) || IsEqualIID(iid, __uuidof(IInkeysUiElementList)))
				{
					*object = static_cast<IInkeysUiElementList*>(this);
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
			HRESULT STDMETHODCALLTYPE GetCount(std::uint32_t* count) override
			{
				if (!count) return E_POINTER;
				*count = static_cast<std::uint32_t>(entries_.size());
				return S_OK;
			}
			HRESULT STDMETHODCALLTYPE GetAt(std::uint32_t index, InkeysUiElementInfo* info) override
			{
				if (!info) return E_POINTER;
				if (info->size < sizeof(InkeysUiElementInfo) || index >= entries_.size()) return E_INVALIDARG;
				const Entry& entry = entries_[index];
				info->flags = entry.flags;
				info->id = entry.id.c_str();
				info->list = entry.list.c_str();
				info->name = entry.name.c_str();
				return S_OK;
			}
			HRESULT STDMETHODCALLTYPE Find(const wchar_t* id, InkeysUiElementInfo* info) override
			{
				if (!id || !info) return E_POINTER;
				if (info->size < sizeof(InkeysUiElementInfo)) return E_INVALIDARG;
				for (std::uint32_t index = 0; index < entries_.size(); ++index)
					if (entries_[index].id == id) return GetAt(index, info);
				return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
			}

		private:
			struct Entry { std::wstring id, list, name; std::uint32_t flags; };
			std::atomic<ULONG> references_{ 1 };
			std::vector<Entry> entries_;
		};

		[[nodiscard]] std::shared_ptr<const UiElementSet> ElementsOf(const UiSnapshot& snapshot, std::uint32_t environment) noexcept
		{
			return environment == INKEYS_BAR_ENVIRONMENT_DESKTOP ? snapshot.desktop : snapshot.whiteboard;
		}
		[[nodiscard]] bool IsUiEnvironment(std::uint32_t environment) noexcept
		{
			return environment == INKEYS_BAR_ENVIRONMENT_DESKTOP || environment == INKEYS_BAR_ENVIRONMENT_WHITEBOARD;
		}

		HRESULT STDMETHODCALLTYPE UiService::GetElements(std::uint32_t environment, IInkeysUiElementList** list)
		{
			if (!list) return E_POINTER;
			*list = nullptr;
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			if (!IsUiEnvironment(environment)) return E_INVALIDARG;
			try { *list = new UiElementListObject(ElementsOf(GlobalUiCenter().Snapshot(), environment)); }
			catch (...) { return E_OUTOFMEMORY; }
			return S_OK;
		}

		HRESULT STDMETHODCALLTYPE UiService::GetOpenPanels(std::uint32_t environment, std::uint32_t* panels)
		{
			if (!panels) return E_POINTER;
			*panels = 0;
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			if (!IsUiEnvironment(environment)) return E_INVALIDARG;
			try { if (const auto set = ElementsOf(GlobalUiCenter().Snapshot(), environment)) *panels = set->openPanels; }
			catch (...) { return E_OUTOFMEMORY; }
			return S_OK;
		}

		// 取走一份结果对象的引用。取不到表示插件停止时已经收走，不能再碰它。
		bool TakeUiResult(Instance& owner, IInkeysUiResultSink* sink) noexcept
		{
			std::scoped_lock lock(owner.mutex);
			const auto found = std::find(owner.uiResults.begin(), owner.uiResults.end(), sink);
			if (found == owner.uiResults.end()) return false;
			owner.uiResults.erase(found);
			return true;
		}

		// 在插件工作线程上、隔离之内执行。
		void DeliverUiResult(Instance& owner, IInkeysUiResultSink* sink, HRESULT code)
		{
			if (!TakeUiResult(owner, sink)) return;
			owner.eventKind = L"界面操作结果";
			owner.eventResult = sink->OnResult(code);
			// OnResult 可能拖到宿主结束退出等待之后，或期间插件的别的线程出错被隔离：此后不再调用它的 Release（接口规则 9）。
			if (!closed.load(std::memory_order_acquire) && !owner.externalFault.load(std::memory_order_acquire)) sink->Release();
		}

		// 提交一个动作。结果对象先记在 uiResults 里：受理失败当场释放；受理后在插件工作线程上调用一次并释放；
		// 没来得及回报就停止时，由停止流程按接口规则 9、12 处理。
		HRESULT SubmitUiAction(Instance& owner, UiActionOwner target, UiAction action, IInkeysUiResultSink* sink)
		{
			if (RegistrationsClosed(owner)) return HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
			action.pluginId = owner.id;
			action.revoked = &owner.actionsRevoked; // 实例不析构，标志一直有效
			if (sink)
			{
				action.complete = [instance = &owner, sink](UiActionResult result)
				{
					(void)PostEventTo(*instance, [instance, sink, code = ToHresult(result)] { DeliverUiResult(*instance, sink, code); }, true);
				};
				sink->AddRef();
				HRESULT held = HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
				try
				{
					std::scoped_lock lock(owner.mutex);
					if (owner.acceptWork) { owner.uiResults.push_back(sink); held = S_OK; }
				}
				catch (...) { held = E_OUTOFMEMORY; }
				if (FAILED(held)) { sink->Release(); return held; }
			}
			UiActionResult result = UiActionResult::LimitReached;
			bool failed = false;
			try { result = GlobalUiCenter().Submit(target, std::move(action)); }
			catch (...) { failed = true; }
			if (failed || result != UiActionResult::Ok)
			{
				if (sink && TakeUiResult(owner, sink)) sink->Release();
				return failed ? E_OUTOFMEMORY : ToHresult(result);
			}
			return S_OK;
		}

		HRESULT STDMETHODCALLTYPE UiService::Invoke(std::uint32_t environment, const wchar_t* id, std::uint32_t action, IInkeysUiResultSink* sink)
		{
			if (!id) return E_POINTER;
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			if (!IsUiEnvironment(environment) || (action != INKEYS_UI_ACTION_CLICK && action != INKEYS_UI_ACTION_LONG_PRESS)) return E_INVALIDARG;
			try
			{
				const std::size_t length = wcsnlen(id, MaxPolicyFeatureLength + 1);
				if (length == 0 || length > MaxPolicyFeatureLength) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
				UiAction request;
				request.element = Narrow(std::wstring_view(id, length));
				request.kind = action == INKEYS_UI_ACTION_CLICK ? UiActionKind::Click : UiActionKind::LongPress;
				// 按最近一次采样先判一遍，能当场知道的失败不排队；真正执行前还会用当时的状态再判。
				// 灰显不在这里拒绝：采样可能比界面晚几十毫秒，刚变为可用的按钮不该因此失败。
				const auto element = GlobalUiCenter().Find(environment, request.element);
				if (!element) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
				if (request.kind == UiActionKind::LongPress && !(element->flags & UiElementLongPress)) return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
				const auto target = ResolveUiActionOwner(environment, request.element);
				return target ? SubmitUiAction(*owner, *target, std::move(request), sink) : E_INVALIDARG;
			}
			catch (...) { return E_OUTOFMEMORY; }
		}

		HRESULT STDMETHODCALLTYPE UiService::PlaceBar(const InkeysBarPlacement* placement, IInkeysUiResultSink* sink)
		{
			if (!placement) return E_POINTER;
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			if (placement->size < sizeof(InkeysBarPlacement) || placement->placement < INKEYS_BAR_FLOATING
				|| placement->placement > INKEYS_BAR_BOTTOM_CENTERED) return E_INVALIDARG;
			try
			{
				if (GlobalUiCenter().BarDragging()) return HRESULT_FROM_WIN32(ERROR_BUSY);
				const auto snapshot = GlobalUiCenter().Snapshot();
				if (snapshot.ready && snapshot.scene.scene == UiScene::Whiteboard) return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
				UiAction request;
				request.kind = UiActionKind::PlaceBar;
				request.placement = static_cast<UiBarPlacement>(placement->placement);
				request.x = placement->x;
				request.y = placement->y;
				request.moveInside = placement->moveInside != FALSE;
				return SubmitUiAction(*owner, UiActionOwner::BarPlacement, std::move(request), sink);
			}
			catch (...) { return E_OUTOFMEMORY; }
		}

		// ---- 状态与变化通知（inkeys.state）----
		// 读取一份快照填进调用方的结构。还没有有效的值时给出默认值并返回 S_FALSE。
		template <typename Value, typename Fill>
		HRESULT ReadUiState(Value* value, Fill&& fill, bool UiSnapshot::* ready = &UiSnapshot::ready) noexcept
		{
			if (!value) return E_POINTER;
			if (value->size < sizeof(Value)) return E_INVALIDARG;
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			try
			{
				const auto snapshot = GlobalUiCenter().Snapshot();
				fill(snapshot);
				return snapshot.*ready ? S_OK : S_FALSE;
			}
			catch (...) { return E_OUTOFMEMORY; }
		}

		HRESULT STDMETHODCALLTYPE StateService::GetScene(InkeysSceneState* value)
		{
			return ReadUiState(value, [&](const UiSnapshot& snapshot)
			{
				value->scene = static_cast<std::uint32_t>(snapshot.scene.scene);
				value->switching = snapshot.scene.switching;
				value->whiteboardMinimized = snapshot.scene.whiteboardMinimized;
			});
		}
		HRESULT STDMETHODCALLTYPE StateService::GetTool(InkeysToolState* value)
		{
			return ReadUiState(value, [&](const UiSnapshot& snapshot)
			{
				value->tool = static_cast<std::uint32_t>(snapshot.tool.tool);
				value->color = snapshot.tool.color;
				value->reserved = 0;
				value->width = snapshot.tool.widthDip;
			});
		}
		HRESULT STDMETHODCALLTYPE StateService::GetPresentation(InkeysPresentationState* value)
		{
			return ReadUiState(value, [&](const UiSnapshot& snapshot)
			{
				value->active = snapshot.presentation.active;
				value->endPage = snapshot.presentation.endPage;
				value->currentPage = snapshot.presentation.currentPage;
				value->totalPage = snapshot.presentation.totalPage;
			});
		}
		HRESULT STDMETHODCALLTYPE StateService::GetBar(InkeysBarState* value)
		{
			return ReadUiState(value, [&](const UiSnapshot& snapshot)
			{
				value->placement = static_cast<std::uint32_t>(snapshot.bar.placement);
				value->folded = snapshot.bar.folded;
				value->x = snapshot.bar.x;
				value->y = snapshot.bar.y;
				value->monitor = { snapshot.bar.monitor.left, snapshot.bar.monitor.top, snapshot.bar.monitor.right, snapshot.bar.monitor.bottom };
			}, &UiSnapshot::barReady);
		}
		HRESULT STDMETHODCALLTYPE StateService::GetAppearance(InkeysAppearanceState* value)
		{
			return ReadUiState(value, [&](const UiSnapshot& snapshot)
			{
				value->dark = snapshot.appearance.dark;
				value->animations = snapshot.appearance.animations;
				value->reserved = 0;
				value->scale = snapshot.appearance.scale;
			});
		}

		HRESULT STDMETHODCALLTYPE StateService::Subscribe(std::uint32_t categories, IInkeysStateSink* sink)
		{
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			if (categories & ~INKEYS_STATE_ALL) return E_INVALIDARG;
			if (!categories) sink = nullptr;
			// 替换接收对象的规则与设置项事件相同，见 SettingsService::Subscribe。
			if (sink) sink->AddRef();
			bool accepted = false;
			bool failed = false;
			try
			{
				std::scoped_lock lock(owner->mutex);
				if (owner->acceptWork && !closed.load(std::memory_order_acquire))
				{
					if (owner->stateSink) owner->releases.push_back(owner->stateSink);
					owner->stateSink = sink;
					owner->stateCategories = sink ? categories : 0;
					owner->statePending = 0; // 订阅之前的变化不补发：还在排队的那次通知到时取不到类别，自然作废
					accepted = true;
				}
			}
			catch (...) { failed = true; }
			if (!accepted)
			{
				if (sink) sink->Release();
				return failed ? E_OUTOFMEMORY : HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
			}
			owner->wake.notify_one();
			return S_OK;
		}

		// 状态中心报告变化：在发布状态的界面线程上执行，只置位并投递，不调用插件代码。
		void NotifyStateChanged(std::uint32_t changes) noexcept
		{
			if (!state || closed.load(std::memory_order_acquire)) return;
			try
			{
				std::scoped_lock lock(state->mutex);
				for (const auto& entry : state->instances)
				{
					Instance* const instance = entry.get();
					{
						// 已经有一次没送达的通知时只合并类别，所以每个订阅最多排一条。
						std::scoped_lock instanceLock(instance->mutex);
						const std::uint32_t wanted = changes & instance->stateCategories;
						if (!wanted || std::exchange(instance->statePending, instance->statePending | wanted)) continue;
					}
					const bool posted = PostEventTo(*instance, [instance]
					{
						IInkeysStateSink* sink = nullptr;
						std::uint32_t categories = 0;
						{
							std::scoped_lock instanceLock(instance->mutex);
							sink = instance->stateSink;
							categories = std::exchange(instance->statePending, 0) & instance->stateCategories;
						}
						if (!sink || !categories) return; // 期间取消或改了订阅
						instance->eventKind = L"状态变化";
						instance->eventResult = sink->OnChanged(categories);
					}, true);
					if (!posted)
					{
						std::scoped_lock instanceLock(instance->mutex);
						instance->statePending = 0;
					}
				}
			}
			catch (...) {}
		}

		// ---- 状态指示器（inkeys.indicators）----
		class IndicatorHandle final : public IInkeysIndicator
		{
		public:
			IndicatorHandle(Instance* owner, std::uint64_t key) : owner_(owner), key_(key) {}
			HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override
			{
				if (!object) return E_POINTER;
				if (IsEqualIID(iid, __uuidof(IUnknown)) || IsEqualIID(iid, __uuidof(IInkeysIndicator)))
				{
					*object = static_cast<IInkeysIndicator*>(this);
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
				if (remaining == 0)
				{
					(void)Remove();
					delete this;
				}
				return remaining;
			}
			HRESULT STDMETHODCALLTYPE Show(const wchar_t* text, std::uint32_t color) override
			{
				if (!text) return E_POINTER;
				return Apply([&] { return GlobalIndicators().Show(key_, BoundedCopy(text, MaxIndicatorTextLength), color); });
			}
			HRESULT STDMETHODCALLTYPE SetProgress(double progress) override
			{
				return Apply([&] { return GlobalIndicators().SetProgress(key_, progress); });
			}
			HRESULT STDMETHODCALLTYPE Hide() override
			{
				const HRESULT result = Apply([&] { return GlobalIndicators().Hide(key_); }, true);
				return result;
			}
			HRESULT STDMETHODCALLTYPE GetAllowed(BOOL* allowed) override
			{
				if (!allowed) return E_POINTER;
				*allowed = FALSE;
				return Apply([&] { *allowed = GlobalIndicators().Allowed(key_); return IndicatorResult::Ok; });
			}
			HRESULT STDMETHODCALLTYPE Remove() override
			{
				if (removed_.exchange(true, std::memory_order_acq_rel)) return S_FALSE;
				return Apply([&] { return GlobalIndicators().Remove(key_); });
			}

		private:
			template <typename Action>
			HRESULT Apply(Action&& action, bool hide = false) noexcept
			{
				if (closed.load(std::memory_order_acquire)) return E_ABORT;
				try
				{
					// 插件停止时登记表已经收回这一项，之后的调用会得到“没有”，不会重新显示出来。
					if (RegistrationsClosed(*owner_)) return HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
					switch (action())
					{
					case IndicatorResult::Ok: return S_OK;
					case IndicatorResult::Blocked: return S_FALSE;
					case IndicatorResult::NotShown: return hide ? S_FALSE : HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
					case IndicatorResult::LimitReached: return HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
					case IndicatorResult::NotFound: return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
					default: return E_INVALIDARG;
					}
				}
				catch (...) { return E_OUTOFMEMORY; }
			}
			std::atomic<ULONG> references_{ 1 };
			std::atomic<bool> removed_{ false };
			Instance* const owner_;
			const std::uint64_t key_;
		};

		HRESULT STDMETHODCALLTYPE IndicatorsService::Register(const InkeysIndicatorDesc* desc, IInkeysIndicator** indicator)
		{
			if (!desc || !indicator) return E_POINTER;
			*indicator = nullptr;
			if (desc->size < sizeof(InkeysIndicatorDesc) || !desc->localId || !desc->title) return E_INVALIDARG;
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			try
			{
				const std::size_t length = wcsnlen(desc->localId, MaxBarLocalIdLength + 1);
				std::string localId;
				for (std::size_t index = 0; index < length; ++index)
				{
					if (desc->localId[index] > 0x7F) return E_INVALIDARG;
					localId.push_back(static_cast<char>(desc->localId[index]));
				}
				if (!IsValidBarLocalId(localId)) return E_INVALIDARG; // 与主栏组件的本地 ID 同一套规则
				if (RegistrationsClosed(*owner)) return HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
				std::uint64_t key = 0;
				const auto result = GlobalIndicators().Register(owner->id, localId, BoundedCopy(desc->title, MaxIndicatorTextLength), desc->icon, &key);
				if (result == IndicatorResult::AlreadyExists) return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
				if (result == IndicatorResult::LimitReached) return HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
				if (result != IndicatorResult::Ok) return E_INVALIDARG;
				// 与停止通知的互斥同 PolicyService::Deny：登记之后再看一次标志。
				if (RegistrationsClosed(*owner))
				{
					(void)GlobalIndicators().Remove(key);
					return HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
				}
				auto* handle = new (std::nothrow) IndicatorHandle(owner, key);
				if (!handle)
				{
					(void)GlobalIndicators().Remove(key);
					return E_OUTOFMEMORY;
				}
				*indicator = handle;
				try { Log(LogLevel::Info, L"插件 " + owner->wideId + L" 注册了状态指示器 " + Widen(localId)); }
				catch (...) {}
				return S_OK;
			}
			catch (...) { return E_OUTOFMEMORY; }
		}

		HRESULT STDMETHODCALLTYPE HostInfoService::GetHostVersion(std::uint32_t* major, std::uint32_t* minor, std::uint32_t* patch)
		{
			if (!major || !minor || !patch) return E_POINTER;
			// 宿主服务的入口在退出等待结束后一律返回 E_ABORT（只读的入口也一样，语义统一）。
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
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
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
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
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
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
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
			// 新增版本时在这里按版本分支，旧版本继续保留。除日志服务外目前都只有版本 1。
			if (version == INKEYS_SERVICE_LOG_VERSION_2 && wcscmp(name, INKEYS_SERVICE_LOG) == 0) return owner->log.QueryInterface(iid, service);
			if (version != 1) return E_NOINTERFACE;
			if (wcscmp(name, INKEYS_SERVICE_LOG) == 0) return owner->log.QueryInterface(iid, service);
			if (wcscmp(name, INKEYS_SERVICE_PATHS) == 0) return owner->paths.QueryInterface(iid, service);
			if (wcscmp(name, INKEYS_SERVICE_TASKS) == 0) return owner->tasks.QueryInterface(iid, service);
			if (wcscmp(name, INKEYS_SERVICE_HOST_INFO) == 0) return owner->hostInfo.QueryInterface(iid, service);
			if (wcscmp(name, INKEYS_SERVICE_BAR) == 0) return owner->bar.QueryInterface(iid, service);
			if (wcscmp(name, INKEYS_SERVICE_SETTINGS) == 0) return owner->settings.QueryInterface(iid, service);
			if (wcscmp(name, INKEYS_SERVICE_POLICY) == 0) return owner->policy.QueryInterface(iid, service);
			if (wcscmp(name, INKEYS_SERVICE_WINDOWS) == 0 && state->options.windows.list) return owner->windows.QueryInterface(iid, service);
			if (wcscmp(name, INKEYS_SERVICE_INDICATORS) == 0) return owner->indicators.QueryInterface(iid, service);
			// 有插件真正取得这两项服务，界面一侧才开始采样。
			const bool ui = wcscmp(name, INKEYS_SERVICE_UI) == 0;
			if (ui || wcscmp(name, INKEYS_SERVICE_STATE) == 0)
			{
				const HRESULT result = ui ? owner->ui.QueryInterface(iid, service) : owner->uiState.QueryInterface(iid, service);
				if (SUCCEEDED(result)) try { GlobalUiCenter().Activate(); } catch (...) {}
				return result;
			}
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
			if (closed.load(std::memory_order_acquire)) return E_ABORT;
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

		// 把设置项事件投递给插件：在它的工作线程上调用订阅的接收对象。
		bool PostSettingsEvent(std::string_view pluginId, std::string_view itemId, bool button) noexcept
		{
			if (!state) return false;
			try
			{
				Instance* target = nullptr;
				{
					// 实例表只增不减，取到的指针在进程存活期间一直有效。
					std::scoped_lock lock(state->mutex);
					for (const auto& instance : state->instances)
						if (instance->id == pluginId) { target = instance.get(); break; }
				}
				if (!target) return false;
				// 条目 ID 在入队之前转好，事件体里不再分配内存。
				return PostEventTo(*target, [target, wideId = Widen(itemId), button]
				{
					// 这里已在插件工作线程上。接收对象只在这条线程上释放（两次回调之间），
					// 所以取出指针之后到调用结束之间它一直有效。
					IInkeysSettingsSink* sink = nullptr;
					{
						std::scoped_lock lock(target->mutex);
						sink = target->settingsSink;
					}
					if (!sink) return; // 插件没有订阅，或已经取消
					target->eventKind = button ? L"设置项按钮" : L"设置项改动";
					target->eventResult = button ? sink->OnButton(wideId.c_str()) : sink->OnChanged(wideId.c_str());
				});
			}
			catch (...) { return false; }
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
		GlobalUiCenter().SetChangeListener(NotifyStateChanged);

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
			instance->builtin = request.builtin;
			instance->managed = request.managed && !request.builtin;
			instance->logFile.Configure({ request.directory, request.builtin != nullptr, LogFileHeader(request) });
			instance->host.owner = instance.get();
			instance->log.owner = instance.get();
			instance->paths.owner = instance.get();
			instance->tasks.owner = instance.get();
			instance->hostInfo.owner = instance.get();
			instance->bar.owner = instance.get();
			instance->settings.owner = instance.get();
			instance->policy.owner = instance.get();
			instance->windows.owner = instance.get();
			instance->ui.owner = instance.get();
			instance->uiState.owner = instance.get();
			instance->indicators.owner = instance.get();
			instance->startupDone = CreateEventW(nullptr, TRUE, FALSE, nullptr);
			instance->shutdownDone = CreateEventW(nullptr, TRUE, FALSE, nullptr);

			// 数据目录由宿主保证存在。内置插件例外：它对每个用户都运行，目录等插件要用时（路径服务、设置写盘）才建。
			std::error_code error;
			if (!request.builtin) fs::create_directories(instance->dataDirectory, error);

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
				NotifyStopped(*raw);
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
		// 先解除全部窗口挂接，再通知退出：插件在退出回调里往往不再处理窗口消息，仍挂着会拖住窗口线程。
		if (state->options.windows.detachPlugin)
			try { for (Instance* instance : AllInstances()) state->options.windows.detachPlugin(instance->id); }
			catch (...) {}
		shutdownOpen.store(true, std::memory_order_release);
		std::atomic_thread_fence(std::memory_order_seq_cst);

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
		// 到这里还没通知过“已停止”的插件（退出回调超时的、启动超时后仍在加载的）在主线程上补通知。
		// 先在各插件的锁上过一遍：正在登记途中的服务调用要么已经登记完（随即被下面的清理撤掉），
		// 要么之后看到 closed 而放弃，不会在清理之后再漏进来。
		// 工作线程可能刚认领了停止通知、撤销还没做完，所以不看 stopNotified，撤销（幂等）对每个插件无条件再做一次，
		// 保证这里返回时它们登记的东西都已撤掉。
		try
		{
			for (Instance* instance : AllInstances())
			{
				{ std::scoped_lock lock(instance->mutex); instance->StopAccepting(); }
				instance->stopNotified.store(true, std::memory_order_release);
				RevokeHostRegistrations(*instance);
			}
		}
		catch (...) {}
	}

	bool PostEvent(std::string_view pluginId, std::function<void()> event) noexcept
	{
		if (!state) return false;
		Instance* target = nullptr;
		try
		{
			// 实例表只增不减，取到的指针在进程存活期间一直有效。
			std::scoped_lock lock(state->mutex);
			for (const auto& instance : state->instances)
				if (instance->id == pluginId) { target = instance.get(); break; }
		}
		catch (...) { return false; }
		return target && PostEventTo(*target, std::move(event));
	}

	bool NotifySettingChanged(std::string_view pluginId, std::string_view itemId) noexcept
	{
		return PostSettingsEvent(pluginId, itemId, false);
	}

	bool NotifySettingButton(std::string_view pluginId, std::string_view itemId) noexcept
	{
		return PostSettingsEvent(pluginId, itemId, true);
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
			status.builtin = instance->builtin != nullptr;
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
		// 自检不经过宿主胶合层，这里自己登记“插件已停止”的清理。
		void SelfTestStopped(std::string_view pluginId) noexcept
		{
			try
			{
				(void)GlobalBarCatalog().RemovePlugin(pluginId);
				GlobalSettingsStore().ResetRuntimeState(pluginId);
				(void)GlobalPolicyCenter().RemovePlugin(pluginId);
			}
			catch (...) {}
		}
		// 窗口层级自检：不启动真实的窗口服务，只记下示例插件调用了什么。
		struct SelfTestWindows
		{
			std::mutex mutex;
			HWND window = nullptr;
			HostWindowAnchor anchor = HostWindowAnchor::Drawing;
			bool attached = false, excluded = false, detachedPlugin = false;
		};
		SelfTestWindows selfTestWindows;
		HostWindowFunctions SelfTestWindowFunctions()
		{
			HostWindowFunctions functions;
			functions.list = []
			{
				return std::vector<HostWindow>{
					{ L"selftest.top", L"Top", reinterpret_cast<HWND>(static_cast<std::uintptr_t>(1)), nullptr, { 1, 2, 3, 4 }, INKEYS_WINDOW_VISIBLE | INKEYS_WINDOW_TOPMOST },
					{ L"selftest.bottom", L"Bottom", reinterpret_cast<HWND>(static_cast<std::uintptr_t>(2)), nullptr, { 5, 6, 7, 8 }, 0 } };
			};
			functions.attach = [](std::string_view, HWND window, HostWindowAnchor anchor, std::uint64_t* token) noexcept -> HRESULT
			{
				std::scoped_lock lock(selfTestWindows.mutex);
				selfTestWindows.window = window;
				selfTestWindows.anchor = anchor;
				selfTestWindows.attached = true;
				*token = 1;
				return S_OK;
			};
			functions.setAnchor = [](std::uint64_t, HostWindowAnchor anchor) noexcept -> HRESULT
			{
				std::scoped_lock lock(selfTestWindows.mutex);
				selfTestWindows.anchor = anchor;
				return S_OK;
			};
			functions.state = [](std::uint64_t) noexcept -> std::uint32_t
			{
				std::scoped_lock lock(selfTestWindows.mutex);
				return selfTestWindows.attached ? INKEYS_ATTACH_ACTIVE : INKEYS_ATTACH_ENDED;
			};
			functions.detach = [](std::uint64_t) noexcept { std::scoped_lock lock(selfTestWindows.mutex); selfTestWindows.attached = false; };
			functions.detachPlugin = [](std::string_view) noexcept
			{
				std::scoped_lock lock(selfTestWindows.mutex);
				selfTestWindows.attached = false;
				selfTestWindows.detachedPlugin = true;
			};
			functions.setFreezeExcluded = [](std::string_view, HWND, bool excluded) noexcept -> HRESULT
			{
				std::scoped_lock lock(selfTestWindows.mutex);
				selfTestWindows.excluded = excluded;
				return S_OK;
			};
			functions.removeFreezeExcluded = [](std::string_view) noexcept { std::scoped_lock lock(selfTestWindows.mutex); selfTestWindows.excluded = false; };
			return functions;
		}
		std::atomic<bool> selfTestEventRan{ false };
		// 托管故障自检：记下运行期隔离触发的自动禁用（真实宿主里由胶合层改配置）。
		std::mutex selfTestDisableMutex;
		std::vector<DisableRecord>* selfTestDisabled = nullptr;
		void SelfTestAutoDisable(const DisableRecord& record) noexcept
		{
			try
			{
				std::scoped_lock lock(selfTestDisableMutex);
				if (selfTestDisabled) selfTestDisabled->push_back(record);
			}
			catch (...) {}
		}

		std::optional<std::string> SelfTestReadFile(const fs::path& file)
		{
			std::ifstream stream(file, std::ios::binary);
			if (!stream) return std::nullopt;
			return std::string(std::istreambuf_iterator<char>(stream), {});
		}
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
		environment.hostVersion = { 999, 0, 0 };
		environment.abiVersion = HostAbiVersion();
#if defined(_M_ARM64)
		environment.architecture = Architecture::Arm64;
#elif defined(_M_X64)
		environment.architecture = Architecture::X64;
#else
		environment.architecture = Architecture::X86;
#endif
		// 托管插件只看系统版本（Windows 10 及以上）；自检在开发机上跑，直接放行，运行时是否可用由加载结果说明。
		environment.managedSupported = true;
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
		// 清掉以前的自检留在这个目录里的会话记录。读出来的内容按真实宿主的规则判定一遍并打印：
		// 托管插件的 fault-crash 会让 .NET 运行时直接结束进程，下一次自检据此验证“下次启动时该插件被归因并禁用”。
		{
			const PreviousSession previous = TakePreviousSession(options.root);
			GuardInputs inputs;
			inputs.interruptedIds = previous.interruptedIds;
			inputs.faultPluginId = previous.faultPluginId;
			inputs.faultDetail = previous.faultDetail;
			std::string disabled;
			for (const DisableRecord& record : EvaluateGuard(inputs).disable)
				disabled += (disabled.empty() ? "" : ",") + record.id + "(reason " + std::to_string(static_cast<int>(record.reason)) + ")";
			std::printf("[PluginHost] previous session: abnormal=%d disable=%s\n", previous.abnormal ? 1 : 0,
				disabled.empty() ? "-" : disabled.c_str());
		}
		const bool managed = entry->manifest && entry->manifest->entryType == EntryType::Dotnet;
		options.hostVersion = environment.hostVersion;
		options.hostVersionString = L"999.0.0-selftest";
		options.architecture = environment.architecture;
		options.languageTag = SelfTestLanguage;
		options.log = SelfTestLog;
		options.pluginStopped = SelfTestStopped;
		options.windows = SelfTestWindowFunctions();

		// 设置项：自检要从默认值开始。目录里已有的取值文件先收起来，结束时原样放回，不污染下一次运行。
		SettingsStore& settings = GlobalSettingsStore();
		const std::string settingsPath = entry->manifest ? entry->manifest->settings : std::string();
		const fs::path valuesFile = entry->directory / DataDirectoryName / SettingsValuesFileName;
		const std::optional<std::string> savedValues = SelfTestReadFile(valuesFile);
		(void)DeleteFileW(valuesFile.c_str());
		// 与宿主胶合层一样：加载之前读入声明与取值，并固定下来。
		(void)settings.LoadFromDisk(entry->id, entry->directory, settingsPath, true);

		const auto printLog = [&lines]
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
		};
		// 插件写的日志在它自己的文件里，不经过宿主日志。
		const auto instanceOf = [&entry]() -> Instance*
		{
			for (Instance* instance : AllInstances())
				if (instance->id == entry->id && !instance->builtin) return instance;
			return nullptr;
		};
		const auto pluginLog = [&instanceOf]() -> std::wstring
		{
			const Instance* instance = instanceOf();
			const std::wstring file = instance ? instance->logFile.FilePath() : std::wstring();
			const auto text = file.empty() ? std::nullopt : SelfTestReadFile(file);
			return text ? Widen(*text) : std::wstring();
		};
		// 打印插件自己的日志，再把这次自检产生的文件删掉；目录里原有的东西不动。
		const auto finishPluginLog = [&]
		{
			const std::wstring text = pluginLog();
			for (std::size_t begin = 0; begin < text.size();)
			{
				const std::size_t end = (std::min)(text.find(L'\n', begin), text.size());
				std::wstring line = text.substr(begin, end - begin);
				if (!line.empty() && line.back() == L'\r') line.pop_back();
				std::printf("[PluginHost] plugin log: %s\n", Narrow(line).c_str());
				begin = end + 1;
			}
			Instance* const instance = instanceOf();
			if (!instance) return;
			const std::wstring file = instance->logFile.FilePath();
			if (file.empty()) return;
			instance->logFile.Close();
			(void)DeleteFileW(file.c_str());
			(void)RemoveDirectoryW((instance->directory / LogDirectoryName).c_str()); // 只有空目录才删得掉
		};
		const auto restoreValues = [&]
		{
			// 把取值文件恢复成自检之前的样子。
			if (savedValues)
			{
				std::ofstream stream(valuesFile, std::ios::binary | std::ios::trunc);
				stream.write(savedValues->data(), static_cast<std::streamsize>(savedValues->size()));
			}
			else (void)DeleteFileW(valuesFile.c_str());
		};

		// 托管插件的故障自检：示例的 Data 目录里有 fault-thread-throw.flag 或 fault-crash.flag 时只做这一项。
		// 按普通安装（不是开发加载）只加载这一个插件，让隔离、自动禁用与会话记录都按真实规则走。
		{
			std::error_code faultError;
			const fs::path faultData = entry->directory / DataDirectoryName;
			const bool threadThrow = managed && fs::exists(faultData / L"fault-thread-throw.flag", faultError);
			const bool crash = managed && fs::exists(faultData / L"fault-crash.flag", faultError);
			if (threadThrow || crash)
			{
				std::vector<DisableRecord> disabled;
				{
					std::scoped_lock lock(selfTestDisableMutex);
					selfTestDisabled = &disabled;
				}
				options.autoDisable = SelfTestAutoDisable;
				LoadRequest request{ entry->id, entry->directory, entry->entryPath, false };
				request.managed = true;
				request.version = entry->manifest ? FormatVersion(entry->manifest->version) : std::string();
				StartRuntime(options, { request });
				NotifyReady(); // 示例的定时器在就绪回调里设定，fault-crash 在定时器回调里触发
				if (crash)
				{
					// 示例在定时器回调里经原生代码写坏地址：.NET 运行时把它当作致命错误直接结束进程，宿主的隔离与崩溃处理器都不运行。
					// 会话记录里留下“正在执行该插件的回调”，下一次自检（或下次启动）据此把它禁用。
					std::printf("[PluginHost] fault-crash: waiting for the .NET runtime to end this process\n");
					std::fflush(stdout);
					Sleep(15000);
					check(false, "the access violation in managed code ends the process");
				}
				else
				{
					bool quarantined = false;
					for (int attempt = 0; attempt < 250 && !quarantined; ++attempt)
					{
						for (const RunStatus& status : RuntimeSnapshot())
							if (status.id == entry->id && status.state == RunState::Quarantined) quarantined = true;
						if (!quarantined) Sleep(20);
					}
					check(Managed::RuntimeStarted() && quarantined,
						"an unhandled exception on a thread created by the managed plugin quarantines it and the host keeps running");
					bool recorded = false;
					{
						std::scoped_lock lock(selfTestDisableMutex);
						recorded = std::any_of(disabled.begin(), disabled.end(), [&](const DisableRecord& record)
							{ return record.id == entry->id && record.reason == DisableReason::FaultIsolated; });
					}
					check(recorded, "the quarantined plugin is handed to automatic disabling for the next start");
					const auto components = GlobalBarCatalog().Snapshot();
					check(std::none_of(components.begin(), components.end(), [&](const BarComponent& component) { return component.pluginId == entry->id; })
						&& !PostEvent(entry->id, [] {}), "its bar components are removed and host events are refused");
					ShutdownRuntime(3000);
				}
				{
					std::scoped_lock lock(selfTestDisableMutex);
					selfTestDisabled = nullptr;
				}
				restoreValues();
				printLog();
				finishPluginLog();
				std::printf("[PluginHost] failures=%d\n", failures);
				return failures;
			}
		}

		// 内置插件表现在为空：IslandCaller 已改为内置第三方插件。
		check(BuiltinPlugins().empty() && InspectBuiltinPlugins(options.root, environment).empty(), "the built-in plugin table is empty");
		// 内置第三方插件：把嵌入的安装版释放到临时目录里一个只有 Data 的插件目录（模拟内置时期留下的数据），
		// 走与“安装”相同的暂存合入；合入后清单与入口（原生为本架构的 DLL）都要能通过检查，Data 原样保留。
		for (const BundledPlugin& bundled : BundledPlugins())
		{
			std::error_code tempError;
			const fs::path tempRoot = fs::temp_directory_path(tempError) / (L"inkeys-bundled-selftest-" + std::to_wstring(GetCurrentProcessId()));
			const fs::path directory = tempRoot / bundled.id;
			fs::remove_all(tempRoot, tempError);
			fs::create_directories(directory / DataDirectoryName, tempError);
			const fs::path keep = directory / DataDirectoryName / L"keep.txt";
			{ std::ofstream(keep, std::ios::binary) << "keep"; }
			std::string detail;
			const bool written = WriteBundledPackage(bundled, directory / StagedDirectoryName, detail);
			const StagedResult applied = written ? ApplyStagedUpdate(directory, detail) : StagedResult::Rejected;
			const auto inspected = InspectPluginDirectory(directory, environment);
			// 原生入口还要核对机器类型；托管入口是 AnyCPU 程序集，不读机器类型。
			const bool nativeEntry = inspected && inspected->manifest && inspected->manifest->entryType == EntryType::Native;
			const bool entryOk = inspected && inspected->blocker == Blocker::None && inspected->hasCode && !inspected->entryPath.empty()
				&& (!nativeEntry || ReadPeArchitecture(inspected->entryPath) == environment.architecture);
			bool settingsOk = true;
			if (inspected && inspected->manifest && !inspected->manifest->settings.empty())
			{
				const auto declaration = SelfTestReadFile(directory / fs::path(inspected->manifest->settings).make_preferred());
				settingsOk = declaration && ParseSettingsDeclaration(*declaration).declaration.has_value();
			}
			// 清单图标（插件页显示）要能通过与主栏组件图标相同的校验。
			const bool iconOk = !inspected || !inspected->manifest || inspected->manifest->icon.empty()
				|| ReadBarIconFile(directory, inspected->manifest->icon).icon.has_value();
			const std::string message = "the bundled package " + std::string(bundled.id) + " installs into a Data-only directory and passes the directory checks"
				" with its entry" + (detail.empty() ? std::string() : " (" + detail + ")");
			check(written && applied == StagedResult::Applied && entryOk && settingsOk && iconOk && fs::exists(keep, tempError)
				&& !fs::exists(directory / StagedDirectoryName, tempError), message.c_str());
			fs::remove_all(tempRoot, tempError);
		}
		std::vector<LoadRequest> requests;
		{
			LoadRequest request{ entry->id, entry->directory, entry->entryPath, true };
			request.managed = managed;
			request.version = entry->manifest ? FormatVersion(entry->manifest->version) : std::string();
			requests.push_back(std::move(request));
		}

		StartRuntime(options, requests);
		auto snapshot = RuntimeSnapshot();
		const auto statusOf = [&snapshot](std::string_view id, bool builtin) -> std::optional<RunStatus>
		{
			for (const RunStatus& status : snapshot)
				if (status.id == id && status.builtin == builtin) return status;
			return std::nullopt;
		};
		check(statusOf(entry->id, false) && statusOf(entry->id, false)->state == RunState::Loaded,
			"plugin loads and the startup callback succeeds");
		// 运行时按需启动：只有托管插件才让进程加载 hostfxr 与 coreclr。
		check((GetModuleHandleW(L"coreclr.dll") != nullptr) == managed && (GetModuleHandleW(L"hostfxr.dll") != nullptr) == managed
			&& Managed::RuntimeStarted() == managed,
			managed ? "the .NET runtime is started for the managed plugin" : "no .NET runtime (hostfxr / coreclr) is loaded without a managed plugin");

		// 主栏组件：示例插件在启动回调里注册两个组件，一个 SVG 图标、一个 PNG 图标。
		BarComponentCatalog& catalog = GlobalBarCatalog();
		const auto ownedComponents = [&]
		{
			std::vector<BarComponent> owned;
			for (BarComponent& component : catalog.Snapshot())
				if (component.pluginId == entry->id) owned.push_back(std::move(component));
			return owned;
		};
		const std::vector<BarComponent> components = ownedComponents();
		const auto withIcon = [&components](BarIconKind kind)
		{
			return std::find_if(components.begin(), components.end(),
				[kind](const BarComponent& component) { return component.icon.kind == kind; });
		};
		const auto svgComponent = withIcon(BarIconKind::Svg);
		const auto pngComponent = withIcon(BarIconKind::Png);
		check(components.size() == 2 && svgComponent != components.end() && pngComponent != components.end(),
			"plugin registers two bar components, one with an svg icon and one with a png icon");
		// 等某个条件成立，最多 2 秒：点击与事件都要排队送到插件工作线程。
		const auto waitFor = [](const auto& condition)
		{
			for (int attempt = 0; attempt < 100; ++attempt)
			{
				if (condition()) return true;
				Sleep(20);
			}
			return condition();
		};

		NotifyReady();
		selfTestEventRan.store(false, std::memory_order_release);
		const bool posted = PostEvent(entry->id, [] { selfTestEventRan.store(true, std::memory_order_release); });
		check(posted && waitFor([] { return selfTestEventRan.load(std::memory_order_acquire); })
			&& !PostEvent("example.not-loaded", [] {}), "host events run on the plugin queue and unknown plugins are refused");
		if (svgComponent != components.end())
		{
			// 示例的约定：SVG 按钮每点一次切换选中，并把栏内文字改成点击次数。
			const bool clicked = catalog.Click(svgComponent->id, BarEnvironmentDesktop);
			const bool reacted = waitFor([&]
			{
				const auto current = catalog.Find(svgComponent->id);
				return current && current->selected != svgComponent->selected && current->label != svgComponent->label;
			});
			check(clicked && reacted, "a click delivered through the catalog reaches the plugin, which updates its component");
		}
		if (pngComponent != components.end())
		{
			// 示例的约定：PNG 按钮被点后把自己禁用 5 秒。禁用期间目录不再产生点击。
			const bool clicked = catalog.Click(pngComponent->id, BarEnvironmentWhiteboard);
			const bool disabled = waitFor([&]
			{
				const auto current = catalog.Find(pngComponent->id);
				return current && !current->enabled;
			});
			check(clicked && disabled && !catalog.Click(pngComponent->id, BarEnvironmentWhiteboard),
				"a component disabled by the plugin produces no further clicks");
		}
		// 策略开关（inkeys.policy）。先在自检线程上直接调用示例插件的服务对象，走一遍接口边界上的往返；
		// 再用示例的开关文件让插件自己禁用与解除。
		PolicyCenter& policy = GlobalPolicyCenter();
		const auto ownedPolicy = [&](std::string_view feature)
		{
			const auto entries = policy.Snapshot();
			return std::count_if(entries.begin(), entries.end(),
				[&](const PolicyEntry& item) { return item.pluginId == entry->id && item.feature == feature; });
		};
		Instance* helloInstance = nullptr;
		for (Instance* instance : AllInstances())
			if (instance->id == entry->id && !instance->builtin) helloInstance = instance;
		IInkeysPolicyToken* survivingToken = nullptr; // 留到插件停止之后，验证自动收回与句柄失效
		IInkeysPolicy* policyService = nullptr;
		if (helloInstance)
			(void)helloInstance->host.QueryService(INKEYS_SERVICE_POLICY, INKEYS_SERVICE_POLICY_VERSION,
				__uuidof(IInkeysPolicy), reinterpret_cast<void**>(&policyService));
		check(policyService != nullptr, "the inkeys.policy service is available");
		if (policyService)
		{
			IInkeysPolicyToken* first = nullptr;
			IInkeysPolicyToken* second = nullptr;
			IInkeysPolicyToken* button = nullptr;
			IInkeysPolicyToken* rejected = nullptr;
			const bool denied = SUCCEEDED(policyService->Deny(INKEYS_FEATURE_ANNOTATION_ENTER, L"自检", &first)) && first
				&& SUCCEEDED(policyService->Deny(INKEYS_FEATURE_ANNOTATION_ENTER, L"自检第二次", &second)) && second
				&& SUCCEEDED(policyService->Deny(L"bar.button:Inkeys.Bar.Eraser", L"自检", &button)) && button;
			check(denied && policy.AnnotationEntryDenied() && ownedPolicy(PolicyFeatureAnnotationEnter) == 2
				&& policy.DeniedBarButtons()->contains("Inkeys.Bar.Eraser"),
				"Deny registers annotation.enter twice and a bar button, and the flag and button set follow");
			check(policyService->Deny(L"no.such.feature", L"自检", &rejected) == HRESULT_FROM_WIN32(ERROR_NOT_FOUND) && !rejected
				&& policyService->Deny(L"bar.button:", L"自检", &rejected) == HRESULT_FROM_WIN32(ERROR_NOT_FOUND) && !rejected
				&& policyService->Deny(INKEYS_FEATURE_ANNOTATION_ENTER, L"  ", &rejected) == E_INVALIDARG && !rejected
				&& policyService->Deny(nullptr, L"自检", &rejected) == E_POINTER,
				"unknown features, an empty component id and an empty reason are refused without a token");
			bool revoked = false;
			if (first && second)
			{
				// 一个凭据解除后另一个仍然有效；重复解除无害；第二个凭据只 Release 不 Revoke，等同解除。
				const bool once = first->Revoke() == S_OK && policy.AnnotationEntryDenied();
				const bool twice = first->Revoke() == S_FALSE;
				first->Release();
				first = nullptr;
				second->Release();
				second = nullptr;
				revoked = once && twice && !policy.AnnotationEntryDenied() && ownedPolicy(PolicyFeatureAnnotationEnter) == 0;
			}
			check(revoked, "Revoke releases one token, a repeated Revoke is harmless, and the last Release revokes the other");
			if (button)
			{
				// 这个凭据留到插件停止之后。
				survivingToken = button;
				button = nullptr;
			}
			if (first) first->Release();
			if (second) second->Release();
		}
		// 示例的开关文件：deny-annotation.flag 禁用进入批注，deny-button.flag 按内容禁用一个按钮；删除即解除。
		const fs::path dataDirectory = entry->directory / DataDirectoryName;
		const fs::path annotationFlag = dataDirectory / L"deny-annotation.flag";
		const fs::path buttonFlag = dataDirectory / L"deny-button.flag";
		std::error_code flagError;
		const bool flagsPreexisted = fs::exists(annotationFlag, flagError) || fs::exists(buttonFlag, flagError);
		if (!flagsPreexisted)
		{
			fs::create_directories(dataDirectory, flagError);
			{ std::ofstream stream(annotationFlag, std::ios::binary); }
			{ std::ofstream stream(buttonFlag, std::ios::binary); stream << "Inkeys.Bar.Geometry\r\n"; }
			const bool applied = waitFor([&]
			{
				return ownedPolicy(PolicyFeatureAnnotationEnter) == 1 && ownedPolicy("bar.button:Inkeys.Bar.Geometry") == 1;
			});
			check(applied && policy.AnnotationEntryDenied() && policy.DeniedBarButtons()->contains("Inkeys.Bar.Geometry"),
				"the sample denies annotation.enter and the bar button named in its flag files");
			fs::remove(buttonFlag, flagError);
			check(waitFor([&] { return ownedPolicy("bar.button:Inkeys.Bar.Geometry") == 0; })
				&& ownedPolicy(PolicyFeatureAnnotationEnter) == 1,
				"deleting a flag file makes the sample revoke only that token");
			// deny-annotation.flag 留着：插件停止时宿主应当自动收回它。
		}
		else std::printf("[PluginHost] note: deny-*.flag already in the sample's Data directory, flag checks skipped\n");
		// 设置项。示例的约定：开关 greeting-enabled 控制文本项 greeting 是否可用；按钮项 test 被点后
		// 把文本项 last-test 写成当前时间并改自己的说明文字；启动时把各项当前值写进日志。
		const auto settingRow = [&](std::string_view itemId) -> std::optional<SettingViewItem>
		{
			for (SettingViewItem& row : settings.View(entry->id, "zh-CN").items)
				if (row.id == itemId) return std::move(row);
			return std::nullopt;
		};
		const auto settingValue = [&](std::string_view itemId)
		{
			SettingValue value;
			(void)settings.Get(entry->id, itemId, SettingValueKind::None, value);
			return value;
		};
		const auto logged = [&](std::wstring_view fragment)
		{
			const std::wstring text = pluginLog();
			std::ptrdiff_t count = 0;
			for (std::size_t at = text.find(fragment); at != std::wstring::npos; at = text.find(fragment, at + fragment.size())) ++count;
			return count;
		};
		const bool declared = settings.View(entry->id, "zh-CN").Valid();
		check(declared && settingValue("greeting-enabled") == SettingValue::Bool(true) && settingValue("count") == SettingValue::Int(3)
			&& settingValue("mode") == SettingValue::String("normal") && settingValue("ratio") == SettingValue::Number(0.5)
			&& logged(L"count = 3") == 1 && logged(L"mode = normal") == 1,
			"the settings declaration loads and the plugin reads the default values in its startup callback");
		const std::string originalDescription = settingRow("test") ? settingRow("test")->description : std::string();
		if (declared)
		{
			// 模拟用户在设置页改值：先写取值表，再通知插件。
			bool changed = false;
			const bool stored = settings.Set(entry->id, "greeting-enabled", SettingValue::Bool(false), &changed) == SettingsResult::Ok && changed;
			const bool notified = NotifySettingChanged(entry->id, "greeting-enabled");
			const bool reacted = waitFor([&]
			{
				const auto row = settingRow("greeting");
				return row && !row->enabled;
			});
			check(stored && notified && reacted,
				"a value changed from the settings page reaches the plugin, which disables the dependent item");

			// 模拟按钮项被点。
			const bool clicked = NotifySettingButton(entry->id, "test");
			const bool written = waitFor([&]
			{
				const auto row = settingRow("test");
				return !settingValue("last-test").text.empty() && row && row->description != originalDescription;
			});
			check(clicked && written, "a settings button click reaches the plugin, which writes a text item and changes its own description");

			// 界面改的值由设置页的后台队列写盘，这里直接调同一个入口；插件自己写的值当场已经落盘。
			const bool flushed = settings.Flush(entry->id);
			const auto declarationText = SelfTestReadFile(entry->directory / fs::path(std::u8string(settingsPath.begin(), settingsPath.end())));
			const auto valuesText = SelfTestReadFile(valuesFile);
			SettingValues reread;
			if (declarationText && valuesText)
				if (const auto parsed = ParseSettingsDeclaration(*declarationText); parsed.declaration)
					reread = ParseSettingValues(*parsed.declaration, *valuesText);
			const auto rereadEnabled = reread.find("greeting-enabled");
			const auto rereadTest = reread.find("last-test");
			check(flushed && rereadEnabled != reread.end() && rereadEnabled->second == SettingValue::Bool(false)
				&& rereadTest != reread.end() && rereadTest->second == settingValue("last-test") && reread.size() == 2,
				"changed values are written to Data\\settings.json, non-default items only, and can be read back");
		}
		// 窗口层级（inkeys.windows）。示例的约定：按钮项 window-demo 打开一个建在自己界面线程上的小窗口，
		// 把窗口列表写进日志，挂到主栏并登记定格排除；点窗口上的按钮换点位、解除。
		HWND demoWindow = nullptr;
		if (declared)
		{
			const bool clicked = NotifySettingButton(entry->id, "window-demo");
			const bool opened = waitFor([&]
			{
				std::scoped_lock lock(selfTestWindows.mutex);
				demoWindow = selfTestWindows.window;
				return selfTestWindows.attached && selfTestWindows.excluded && selfTestWindows.anchor == HostWindowAnchor::Bar;
			});
			check(clicked && opened && IsWindow(demoWindow) && !CreatedOnPluginWorker(demoWindow)
				&& logged(L"selftest.top，可见，置顶") == 1 && logged(L"selftest.bottom，隐藏") == 1,
				"the window demo opens on its own thread, lists the host windows, attaches to the bar and excludes itself from freeze");
			const auto press = [&](int command) { return PostMessageW(demoWindow, WM_COMMAND, MAKEWPARAM(command, BN_CLICKED), 0) != FALSE; };
			const auto anchored = [&](HostWindowAnchor anchor)
			{
				return waitFor([&] { std::scoped_lock lock(selfTestWindows.mutex); return selfTestWindows.attached && selfTestWindows.anchor == anchor; });
			};
			const bool moved = press(2) && anchored(HostWindowAnchor::Canvas) && press(3) && anchored(HostWindowAnchor::Drawing);
			const bool detached = press(4) && waitFor([] { std::scoped_lock lock(selfTestWindows.mutex); return !selfTestWindows.attached; });
			const bool again = press(1) && anchored(HostWindowAnchor::Bar);
			check(moved && detached && again, "the demo switches anchors, detaches and attaches again through the window attachment handle");
		}
		// 界面操控（inkeys.ui、inkeys.state、inkeys.indicators）。示例的约定：ui-watch 订阅并记录状态变化；
		// ui-click 点击设置项 ui-target 里写的按钮；indicator 显示带倒计时的指示器。自检在这里充当界面一侧。
		if (declared)
		{
			UiCenter& center = GlobalUiCenter();
			const auto change = [&](const char* item, SettingValue value)
			{
				return GlobalSettingsStore().Set(entry->id, item, value) == SettingsResult::Ok && NotifySettingChanged(entry->id, item);
			};
			center.OpenOwner(UiActionOwner::Desktop, {});
			UiSample sample;
			sample.desktop.elements.push_back({ "draw.colors/Color6", "draw.colors", L"", UiElementEnabled });
			sample.presentation = { true, false, 3, 12 };
			const bool watching = change("ui-watch", SettingValue::Bool(true)) && waitFor([&] { return center.Active(); });
			(void)center.Publish(sample);
			const bool noticed = waitFor([&] { return logged(L"放映第 3 / 12 页") == 1; });
			sample.presentation.currentPage = 4;
			(void)center.Publish(sample);
			check(watching && noticed && waitFor([&] { return logged(L"放映第 4 / 12 页") == 1; }),
				"the interface demo subscribes to state changes and reads the new values");
			const bool pressed = NotifySettingButton(entry->id, "ui-click");
			std::optional<UiAction> action;
			const bool requested = waitFor([&] { return (action = center.Take(UiActionOwner::Desktop)).has_value(); });
			if (action)
			{
				check(action->element == "draw.colors/Color6" && action->kind == UiActionKind::Click && action->pluginId == entry->id, "the click request names the button");
				CompleteUiAction(*action, UiActionResult::Ok);
				action.reset();
			}
			check(pressed && requested && waitFor([&] { return logged(L"点击 draw.colors/Color6：已执行") == 1; }), "the click result reaches the plugin");
			const auto shown = [&]
			{
				for (const IndicatorInfo& item : GlobalIndicators().Snapshot()) if (item.pluginId == entry->id) return true;
				return false;
			};
			// 用一份只记录的显示端代替主栏，核对真正要求显示的内容。
			struct Display { std::mutex mutex; std::wstring text; double progress = -1.0; int retired = 0; };
			static Display display;
			GlobalIndicators().SetDisplay({
				[](std::uint64_t, std::uint32_t, std::uint32_t, const std::wstring& text) { std::scoped_lock lock(display.mutex); display.text = text; },
				[](std::uint64_t) { std::scoped_lock lock(display.mutex); ++display.retired; },
				[](std::uint64_t, double progress) { std::scoped_lock lock(display.mutex); display.progress = progress; } });
			check(change("indicator", SettingValue::Bool(true)) && waitFor(shown), "the demo registers a status indicator");
			check(waitFor([&] { std::scoped_lock lock(display.mutex); return display.text.starts_with(L"还剩 ") && display.progress > 0.0; }),
				"the status indicator shows its text and the countdown advances the progress ring");
			check(change("indicator", SettingValue::Bool(false)) && waitFor([&] { std::scoped_lock lock(display.mutex); return !shown() && display.retired == 1; }),
				"the demo removes its status indicator");
			(void)change("indicator", SettingValue::Bool(true));
			(void)change("ui-watch", SettingValue::Bool(false));
		}
		// 留出时间让就绪回调与至少一次定时器触发执行。
		Sleep(3000);
		{
			const Instance* instance = instanceOf();
			const std::wstring text = pluginLog();
			const auto pluginLines = std::count(text.begin(), text.end(), L'\n');
			check(instance && instance->logFile.State() == PluginLogState::Writing && pluginLines >= 4 + 3
				&& logged(L"日志文件 = " + instance->logFile.FilePath()) == 1,
				"plugin writes its own log file from startup, ready and timer callbacks and can query its path");
			std::scoped_lock lock(selfTestLogMutex);
			check(std::none_of(lines.begin(), lines.end(), [&](const std::wstring& line)
				{ return line.find(L"设置项已改动") != std::wstring::npos || line.find(L"count = 3") != std::wstring::npos; }),
				"lines written by the plugin do not reach the host log");
		}
		if (declared)
			check(logged(L"设置项已改动：greeting-enabled") == 1 && logged(L"设置项已改动：last-test") == 0,
				"the plugin is notified once per user change and not for values it writes itself");
		ShutdownRuntime(3000);
		snapshot = RuntimeSnapshot();
		check(statusOf(entry->id, false) && statusOf(entry->id, false)->state == RunState::Stopped,
			"shutdown callback completes within the limit");
		if (demoWindow)
		{
			std::scoped_lock lock(selfTestWindows.mutex);
			check(selfTestWindows.detachedPlugin && !selfTestWindows.attached && !selfTestWindows.excluded && !IsWindow(demoWindow),
				"window attachments and freeze exclusions are released on shutdown and the demo closes its own window");
		}
		check(ownedComponents().empty() && !PostEvent(entry->id, [] {}),
			"bar components are removed when the plugin stops and events are refused afterwards");
		check(GlobalIndicators().Snapshot().empty(), "status indicators are removed when the plugin stops");
		GlobalIndicators().SetDisplay({});
		{
			const auto entries = policy.Snapshot();
			const bool none = std::none_of(entries.begin(), entries.end(),
				[&](const PolicyEntry& item) { return item.pluginId == entry->id; });
			// 停止之后句柄的方法一律失败（退出等待已结束时为 E_ABORT），最后一次 Release 也不会出错。
			const bool handleFails = !survivingToken || FAILED(survivingToken->Revoke());
			if (survivingToken) survivingToken->Release();
			check(none && !policy.AnnotationEntryDenied() && !policy.DeniedBarButtons()->contains("Inkeys.Bar.Eraser") && handleFails,
				"policy tokens are revoked automatically when the plugin stops and the token handle fails afterwards");
		}
		if (!flagsPreexisted) fs::remove(annotationFlag, flagError);
		if (declared)
		{
			const auto greeting = settingRow("greeting");
			const auto test = settingRow("test");
			check(greeting && greeting->enabled && test && test->description == originalDescription
				&& settingValue("greeting-enabled") == SettingValue::Bool(false) && !NotifySettingChanged(entry->id, "greeting-enabled"),
				"runtime item states are cleared when the plugin stops, values are kept and events are refused");
		}
		restoreValues();
		printLog();
		finishPluginLog();
		std::printf("[PluginHost] failures=%d\n", failures);
		return failures;
	}
}

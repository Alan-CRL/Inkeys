#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include "KeyboardShortcuts.h"
#include "KeyboardShortcuts.Transport.h"

#include <atomic>
#include <cwchar>
#include <future>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <thread>

namespace
{
	namespace Shortcuts = Inkeys::Input::KeyboardShortcuts;
	std::mutex operationMutex;
	// 整个模块复用一个自动复位事件。先结束服务线程再析构，笔回调与停机并发也无需锁住句柄。
	std::unique_ptr<void, decltype(&CloseHandle)> serviceEvent(nullptr, &CloseHandle);
	std::atomic<HANDLE> wakeEvent = nullptr;
	HHOOK hookHandle = nullptr;
	std::atomic_bool running = false, hookInstalled = false, hotkeyRegistered = false;
	std::atomic_uint32_t hookError = 0, hotkeyError = 0;
	std::atomic_uint64_t lifecycle = 0;
	// mask 与代次在同一个原子值中发布，回调不会看到“新开关+旧代次”。
	std::atomic_uint64_t enabledState = (1ULL << 8) | Shortcuts::AllEnabled;
	Shortcuts::Transport::Bridge bridge;
	namespace B = Inkeys::Input::Bindings;
	namespace T = Shortcuts::Transport;
	HHOOK mouseHook = nullptr;
	std::atomic_bool mouseInstalled = false, penAvailable = false;
	std::atomic_uint64_t captureEnded = 0;
	std::atomic_uint64_t callbacks = 0, injectedCount = 0, hotkeys = 0, acceptedHotkeys = 0, retiredCount = 0;
	std::atomic_uint32_t lastCallback = 0, longestCallback = 0;
	std::atomic_bool notifyRequested = false;
	std::array<DWORD, 256> injectedDown{};

	bool AfterBoundary(DWORD time, ULONGLONG boundary) noexcept
	{
		return GetTickCount64() - boundary >= 0x80000000ULL ||
			T::HotkeyAfterConfiguration(time, static_cast<DWORD>(boundary));
	}
	std::mutex configMutex;

	struct Settings
	{
		B::Config config;
		T::Table table;
		std::uint64_t version;
		Settings(const B::Config& value, std::uint64_t generation)
			: config(value), table(value), version(generation) {}
	};

	// 低级钩子和 RTS 只借用不可变表。发布方延迟回收，最后一个读者不在回调内析构表。
	auto current = std::make_unique<Settings>(B::Defaults(), 1);
	std::vector<std::unique_ptr<Settings>> retiredSettings;
	std::atomic<const Settings*> published = current.get();
	std::atomic_uint32_t readers = 0;
	struct ReadSettings
	{
		const Settings* value;
		ReadSettings() noexcept { ++readers; value = published.load(); }
		~ReadSettings() { --readers; }
	};
	std::unordered_map<std::uint64_t, DWORD> registrationErrors;
	std::uint64_t appliedVersion = 0;
	std::jthread serviceThread;

	std::uint64_t Foreground() noexcept
	{
		return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(GetForegroundWindow()));
	}

	void WakeService() noexcept
	{
		if (const auto event = wakeEvent.load()) (void)SetEvent(event);
	}

	bool HandleEvent(const T::KeyEvent& event) noexcept
	{
		const ReadSettings snapshot;
		const auto now = GetTickCount();
		const bool alt = bridge.AltVisible(now);
		const bool modifier = bridge.ModifierDown();
		const bool consumed = bridge.HandleKey(event, Foreground(), now, Shortcuts::AllEnabled,
			snapshot.value->version, lifecycle.load(), &snapshot.value->table);
		if ((consumed || alt != bridge.AltVisible(now)) && !notifyRequested.exchange(true)) WakeService();
		// 服务线程平时无限等待，有修饰键按下时须转为定时核对。
		else if (!modifier && bridge.ModifierDown()) WakeService();
		return consumed;
	}

	LRESULT CALLBACK KeyboardProc(int code, WPARAM message, LPARAM lParam)
	{
		if (code < 0 || !running.load(std::memory_order_acquire) || !lParam
			|| (message != WM_KEYDOWN && message != WM_KEYUP && message != WM_SYSKEYDOWN && message != WM_SYSKEYUP))
			return CallNextHookEx(hookHandle, code, message, lParam);
		const auto& source = *reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
		Shortcuts::Transport::KeyEvent event;
		event.virtualKey = source.vkCode;
		event.scanCode = source.scanCode;
		event.flags = source.flags;
		event.time = source.time;
		event.extraInfo = source.dwExtraInfo;
		event.down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
		event.injected = (source.flags & (LLKHF_INJECTED | LLKHF_LOWER_IL_INJECTED)) != 0;
		event.extended = (source.flags & LLKHF_EXTENDED) != 0;
		++callbacks;
		lastCallback.store(event.time);
		if (event.injected) ++injectedCount;
		// WM_HOTKEY 自身没有注入标志，拒绝与已观察到的模拟按下同键同时间的消息。
		if (event.down && event.virtualKey < injectedDown.size())
			injectedDown[event.virtualKey] = event.injected ? event.time : event.time - 1;
		LARGE_INTEGER started{}, ended{};
		(void)QueryPerformanceCounter(&started);
		const bool consumed = HandleEvent(event);
		(void)QueryPerformanceCounter(&ended);
		static const auto frequency = [] { LARGE_INTEGER value{}; (void)QueryPerformanceFrequency(&value); return value.QuadPart; }();
		if (frequency > 0)
			if (const auto elapsed = static_cast<std::uint32_t>((ended.QuadPart - started.QuadPart) * 1000000 / frequency);
				elapsed > longestCallback.load()) longestCallback.store(elapsed);
		if (consumed) return 1;
		return CallNextHookEx(hookHandle, code, message, lParam);
	}

	LRESULT CALLBACK MouseProc(int code, WPARAM message, LPARAM lParam)
	{
		if (code < 0 || !running.load() || !lParam ||
			(message != WM_XBUTTONDOWN && message != WM_XBUTTONUP && message != WM_RBUTTONDOWN && message != WM_RBUTTONUP))
			return CallNextHookEx(mouseHook, code, message, lParam);
		const auto& source = *reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam);
		// 屏幕笔和触摸的兼容鼠标消息不能重复触发笔按钮。
		if (!(source.flags & LLMHF_INJECTED) && (source.dwExtraInfo & 0xffffff00U) != 0xff515700U)
		{
			T::KeyEvent event;
			event.source = B::Source::Mouse;
			event.down = message == WM_XBUTTONDOWN || message == WM_RBUTTONDOWN;
			event.virtualKey = message == WM_RBUTTONDOWN || message == WM_RBUTTONUP ? VK_RBUTTON :
				HIWORD(source.mouseData) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2;
			event.time = source.time;
			if (HandleEvent(event)) return 1;
		}
		return CallNextHookEx(mouseHook, code, message, lParam);
	}

	struct Registration
	{
		T::Entry entry;
		bool active = false;
	};
	using Registrations = std::unordered_map<int, Registration>;

	int SystemId(const B::Trigger& trigger) noexcept
	{
		return static_cast<int>((trigger.modifiers << 8) | trigger.key);
	}

	const T::Entry* RegisteredMessage(const MSG& message, const Registrations& registered,
		std::uint64_t applied, ULONGLONG acceptAfter) noexcept
	{
		const auto it = registered.find(static_cast<int>(message.wParam));
		if (it == registered.end() || !it->second.active || applied != enabledState.load() >> 8 ||
			!AfterBoundary(message.time, acceptAfter) || !AfterBoundary(message.time, captureEnded.load())) return nullptr;
		const auto& entry = it->second.entry;
		if (HIWORD(message.lParam) != entry.trigger.key || injectedDown[entry.trigger.key] == message.time ||
			(LOWORD(message.lParam) & 15u) != entry.trigger.modifiers) return nullptr;
		return &entry;
	}

	void ConfigureGlobalHotkeys(Registrations& registered, std::uint64_t& version, ULONGLONG& acceptAfter)
	{
		if (version == enabledState.load() >> 8) return;
		const ReadSettings snapshot;
		version = snapshot.value->version;
		const auto& table = snapshot.value->table;
		std::unordered_map<std::uint64_t, DWORD> errors;
		// 相同组合可以继续使用原注册。撤销失败时仍保留系统所有权记录，但禁止交付旧行动。
		for (auto it = registered.begin(); it != registered.end();)
		{
			auto& record = it->second;
			const auto* next = table.Find(record.entry.trigger);
			if (next && next->RegisteredKey() && next->Repeatable() == record.entry.Repeatable())
			{
				record = { *next, true };
				++it;
				continue;
			}
			if (UnregisterHotKey(nullptr, it->first)) it = registered.erase(it);
			else
			{
				const auto error = GetLastError();
				record.active = false;
				errors[record.entry.id] = error;
				if (next) errors[next->id] = error;
				++it;
			}
		}
		for (const auto& entry : table.entries)
		{
			if (!entry.RegisteredKey()) continue;
			const int id = SystemId(entry.trigger);
			if (registered.contains(id)) continue;
			const auto modifiers = entry.trigger.modifiers | (entry.Repeatable() ? 0u : MOD_NOREPEAT);
			if (RegisterHotKey(nullptr, id, modifiers, entry.trigger.key)) registered.emplace(id, Registration{ entry, true });
			else errors[entry.id] = GetLastError();
		}
		acceptAfter = GetTickCount64();
		hotkeyRegistered.store(!registered.empty());
		hotkeyError.store(errors.empty() ? 0 : errors.begin()->second);
		std::scoped_lock lock(configMutex);
		appliedVersion = version;
		registrationErrors.swap(errors);
	}

	bool ReadIntegrity(HANDLE process, DWORD& level) noexcept
	{
		HANDLE token = nullptr;
		if (!OpenProcessToken(process, TOKEN_QUERY, &token)) return false;
		alignas(TOKEN_MANDATORY_LABEL) unsigned char storage[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE]{};
		DWORD required = 0;
		const bool read = GetTokenInformation(token, TokenIntegrityLevel, storage, sizeof(storage), &required) != FALSE;
		CloseHandle(token);
		if (!read) return false;
		const auto sid = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(storage)->Label.Sid;
		if (!IsValidSid(sid) || !*GetSidSubAuthorityCount(sid)) return false;
		level = *GetSidSubAuthority(sid, *GetSidSubAuthorityCount(sid) - 1);
		return true;
	}

	bool SameInputDesktop() noexcept
	{
		const HDESK input = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS | DESKTOP_HOOKCONTROL);
		if (!input) return false;
		wchar_t inputName[256]{}, threadName[256]{};
		DWORD needed = 0;
		const bool same = GetUserObjectInformationW(input, UOI_NAME, inputName, sizeof(inputName), &needed) &&
			GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME,
				threadName, sizeof(threadName), &needed) && std::wcscmp(inputName, threadName) == 0;
		CloseDesktop(input);
		return same;
	}

	bool SampleKeys(std::array<bool, 256>& held) noexcept
	{
		// GetAsyncKeyState 只在回调外使用；活跃桌面/访问权/前台完整性任一不可证实时，不把零当 Up。
		if (!SameInputDesktop()) return false;
		const HWND foreground = GetForegroundWindow();
		DWORD processId = 0;
		if (!foreground || !GetWindowThreadProcessId(foreground, &processId) || !processId) return false;
		DWORD ownIntegrity = 0, foregroundIntegrity = 0;
		if (!ReadIntegrity(GetCurrentProcess(), ownIntegrity)) return false;
		const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
		if (!process) return false;
		const bool allowed = ReadIntegrity(process, foregroundIntegrity) && foregroundIntegrity <= ownIntegrity;
		CloseHandle(process);
		if (!allowed) return false;
		for (const auto key : Shortcuts::Transport::BootstrapKeys) held[key] = GetAsyncKeyState(key) < 0;
		DWORD afterProcessId = 0;
		if (GetForegroundWindow() != foreground ||
			!GetWindowThreadProcessId(foreground, &afterProcessId) || afterProcessId != processId ||
			!SameInputDesktop()) return false;
		return true;
	}

	bool BootstrapKeys() noexcept
	{
		std::array<bool, 256> held{};
		if (!SampleKeys(held)) return false;
		bridge.SeedInitialState(held);
		return true;
	}

	void Run(std::stop_token stop, std::promise<void> startup, void (*notify)() noexcept)
	{
		MSG message{};
		(void)PeekMessageW(&message, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
		if (!serviceEvent) serviceEvent.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
		HANDLE localWake = serviceEvent.get();
		if (!localWake)
		{
			const auto error = GetLastError();
			hookError.store(error, std::memory_order_relaxed);
			hotkeyError.store(error, std::memory_order_relaxed);
			startup.set_value();
			return;
		}
		wakeEvent.store(localWake);
		std::stop_callback onStop(stop, [] { WakeService(); });
		// 未取得可信启动快照前，未知按压整次 Forward；不从失败零值猜测 Up。
		bridge.ResetProducer();
		notifyRequested.store(false);
		injectedDown.fill(GetTickCount());
		running.store(true, std::memory_order_release);
		hookHandle = SetWindowsHookExW(WH_KEYBOARD_LL, KeyboardProc, GetModuleHandleW(nullptr), 0);
		hookInstalled.store(hookHandle != nullptr, std::memory_order_release);
		hookError.store(hookHandle ? 0 : GetLastError(), std::memory_order_relaxed);
		mouseHook = SetWindowsHookExW(WH_MOUSE_LL, MouseProc, GetModuleHandleW(nullptr), 0);
		mouseInstalled.store(mouseHook != nullptr);
		bool baselineCaptured = BootstrapKeys();
		DWORD lastBootstrapAttempt = GetTickCount();
		Registrations registered;
		captureEnded.store(GetTickCount64());
		std::uint64_t appliedConfiguration = 0;
		ULONGLONG acceptAfter = 0;
		ConfigureGlobalHotkeys(registered, appliedConfiguration, acceptAfter);
		startup.set_value(); // 各输入来源独立初始化，按能力降级。
		bool quit = false;
		ULONGLONG modifierCheck = 0;
		while (!stop.stop_requested() && !quit)
		{
			if (notifyRequested.exchange(false) && notify) notify();
			ConfigureGlobalHotkeys(registered, appliedConfiguration, acceptAfter);
			const auto now = GetTickCount();
			if (!baselineCaptured && !bridge.Synchronized() && now - lastBootstrapAttempt >= 500)
			{
				lastBootstrapAttempt = now;
				baselineCaptured = BootstrapKeys();
			}
			const bool modifier = bridge.ModifierDown();
			if (!modifier) modifierCheck = 0;
			else if (const auto tick = GetTickCount64(); !modifierCheck) modifierCheck = tick + 500;
			else if (tick >= modifierCheck)
			{
				std::array<bool, 256> held{};
				if (SampleKeys(held)) bridge.ReconcileModifiers(held);
				modifierCheck = tick + 500;
			}
			const auto wait = MsgWaitForMultipleObjectsEx(1, &localWake,
				!modifier && (baselineCaptured || bridge.Synchronized()) ? INFINITE : 500, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
			if (wait == WAIT_OBJECT_0 || wait == WAIT_TIMEOUT) continue;
			if (wait != WAIT_OBJECT_0 + 1) break;
			while (!stop.stop_requested() && PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
			{
				if (message.message == WM_QUIT) { quit = true; break; }
				if (message.message == WM_HOTKEY)
				{
					++hotkeys;
					if (const auto* entry = RegisteredMessage(message, registered, appliedConfiguration, acceptAfter))
					{
						++acceptedHotkeys;
						bridge.HandleHotkey(Foreground(), GetTickCount(), Shortcuts::AllEnabled,
							appliedConfiguration, lifecycle.load(), entry);
						notifyRequested.store(true);
					}
					continue;
				}
				TranslateMessage(&message);
				DispatchMessageW(&message);
			}
		}
		running.store(false, std::memory_order_release);
		for (const auto& item : registered) (void)UnregisterHotKey(nullptr, item.first);
		if (mouseHook) (void)UnhookWindowsHookEx(mouseHook);
		mouseHook = nullptr;
		mouseInstalled.store(false);
		bridge.DisconnectPen();
		bridge.EndCapture();
		hotkeyRegistered.store(false, std::memory_order_release);
		if (hookHandle) (void)UnhookWindowsHookEx(hookHandle);
		hookHandle = nullptr;
		hookInstalled.store(false, std::memory_order_release);
		wakeEvent.store(nullptr);
	}

	void StopLocked() noexcept
	{
		running.store(false, std::memory_order_release);
		lifecycle.fetch_add(1, std::memory_order_acq_rel);
		if (!serviceThread.joinable()) return;
		serviceThread.request_stop();
		WakeService();
		serviceThread.join();
	}
}

namespace Inkeys::Input::KeyboardShortcuts
{
	Status Start(void (*notify)() noexcept)
	{
		std::scoped_lock lock(operationMutex);
		StopLocked();
		hookError.store(0, std::memory_order_relaxed);
		hotkeyError.store(0, std::memory_order_relaxed);
		std::promise<void> startup;
		auto completed = startup.get_future();
		try
		{
			serviceThread = std::jthread(Run, std::move(startup), notify);
			completed.get();
		}
		catch (...)
		{
			StopLocked();
			hookError.store(ERROR_NOT_ENOUGH_MEMORY, std::memory_order_relaxed);
			hotkeyError.store(ERROR_NOT_ENOUGH_MEMORY, std::memory_order_relaxed);
		}
		return GetStatus();
	}
	void Stop() noexcept
	{
		std::scoped_lock lock(operationMutex);
		StopLocked();
	}
	void SetEnabled(std::uint32_t requested) noexcept
	{
		try { Bindings::Configure(Bindings::Defaults(requested & AllEnabled)); }
		catch (...) { hookError.store(ERROR_NOT_ENOUGH_MEMORY); }
	}
	std::uint32_t GetEnabled() noexcept
	{
		return static_cast<std::uint32_t>(enabledState.load(std::memory_order_acquire) & AllEnabled);
	}
	Status GetStatus() noexcept
	{
		Status status;
		status.running = running.load(std::memory_order_acquire);
		status.hookInstalled = hookInstalled.load(std::memory_order_acquire);
		status.synchronizationPending = !bridge.Synchronized();
		status.hotkeyRegistered = hotkeyRegistered.load(std::memory_order_acquire);
		status.hookError = hookError.load(std::memory_order_relaxed);
		status.hotkeyError = hotkeyError.load(std::memory_order_relaxed);
		const auto enabled = enabledState.load(std::memory_order_acquire);
		status.enabledMask = static_cast<std::uint32_t>(enabled & AllEnabled);
		status.configGeneration = enabled >> 8;
		status.lifecycleGeneration = lifecycle.load(std::memory_order_acquire);
		status.callbacks = callbacks.load();
		status.lastCallback = lastCallback.load();
		status.longestCallback = longestCallback.load();
		status.injected = injectedCount.load();
		status.hotkeys = hotkeys.load();
		status.acceptedHotkeys = acceptedHotkeys.load();
		status.retired = retiredCount.load();
		bridge.ReadCounters(status);
		return status;
	}
	void PublishRoute(const RouteSnapshot& route) noexcept { bridge.PublishRoute(route); }
	bool TryPop(Intent& intent) noexcept
	{
		const auto currentService = lifecycle.load(std::memory_order_acquire);
		for (unsigned retired = 0; retired < 16 && bridge.TryPop(intent); ++retired)
		{
			if (running.load(std::memory_order_acquire) && intent.serviceGeneration == currentService &&
				intent.configGeneration == enabledState.load() >> 8 && !bridge.Capturing()) return true;
			++retiredCount;
		}
		return false;
	}
	GestureState GetGestureState() noexcept { return bridge.GetGestureState(); }

	bool RunInputProbe(bool (*exercise)(bool (*send)(unsigned, bool), void*), void* context)
	{
		std::scoped_lock lock(operationMutex);
		if (serviceThread.joinable() || running.load()) return false;
		// 无窗口自检在正式服务启动前使用同一模块状态，不注册系统热键或安装钩子。
		// 复用消息循环的校验，覆盖已注销、旧配置和同一时刻的迟到消息。
		const T::Entry global{ { B::Source::Keyboard, 'X', 3 }, 1, B::Action::ToggleAnnotation, true };
		const int id = SystemId(global.trigger);
		Registrations records{ { id, Registration{ global, true } } };
		const auto version = enabledState.load() >> 8;
		const auto now = GetTickCount64();
		MSG sample{ nullptr, WM_HOTKEY, static_cast<WPARAM>(id), MAKELPARAM(3, 'X'), static_cast<DWORD>(now) };
		if (!RegisteredMessage(sample, records, version, now - 1) ||
			RegisteredMessage(sample, records, version + 1, now - 1) ||
			RegisteredMessage(sample, records, version, now)) return false;
		records.at(id).active = false;
		if (RegisteredMessage(sample, records, version, now - 1)) return false;
		bridge.ResetProducer();
		bridge.SeedInitialState({});
		++lifecycle;
		running.store(true);
		struct Finish
		{
			~Finish() { running.store(false); ++lifecycle; bridge.ResetProducer(); }
		} finish;
		return exercise([](unsigned key, bool down)
		{
			T::KeyEvent event;
			event.virtualKey = key;
			event.down = down;
			const ReadSettings snapshot;
			return bridge.HandleKey(event, 1, GetTickCount(), AllEnabled, snapshot.value->version,
				lifecycle.load(), &snapshot.value->table);
		}, context);
	}
}

namespace Inkeys::Input::Bindings
{
	void Configure(const Config& config)
	{
		{
			std::scoped_lock lock(configMutex);
			auto next = std::make_unique<Settings>(config, current->version + 1);
			UpdateRightEraser(config);
			if (config == current->config && next->table == current->table && registrationErrors.empty()) return;
			unsigned mask = 0;
			for (const auto& e : next->table.entries)
				if (e.GetCommand() <= Shortcuts::Command::Freeze) mask |= Shortcuts::Flag(e.GetCommand());
			retiredSettings.push_back(std::move(current));
			current = std::move(next);
			published.store(current.get());
			enabledState.store((current->version << 8) | mask);
			bridge.Changed(config.navigation, current->version);
			if (!readers.load()) retiredSettings.clear();
		}
		WakeService();
	}

	Binding Lookup(std::uint64_t id)
	{
		std::scoped_lock lock(configMutex);
		for (const auto& b : current->config.bindings)
			if (b.id == id) return b;
		return {};
	}

	std::string Error(std::uint64_t id)
	{
		std::scoped_lock lock(configMutex);
		const auto& table = current->table;
		const auto contains = [id](const auto& ids) { return std::find(ids.begin(), ids.end(), id) != ids.end(); };
		if (contains(table.unavailable)) return "component";
		if (contains(table.conflicts)) return "conflict";
		if (appliedVersion == current->version)
			if (const auto it = registrationErrors.find(id); it != registrationErrors.end())
				return std::to_string(it->second);
		for (const auto& e : table.entries)
		{
			if (e.id != id) continue;
			if (e.trigger.source == Source::Pen && e.global) return "pen-global";
			if (e.trigger.source == Source::Pen && !penAvailable.load()) return "pen";
			if (e.trigger.source == Source::Mouse && !mouseInstalled.load()) return "mouse";
			if (e.RegisteredKey()) return running.load() && appliedVersion == current->version ? "" : "pending";
			if ((e.trigger.source == Source::Keyboard || e.trigger.modifiers) && !hookInstalled.load()) return "keyboard";
			if (!running.load()) return "pending";
			break;
		}
		return {};
	}

	void BeginCapture() { bridge.BeginCapture(); }
	void EndCapture()
	{
		if (!bridge.Capturing()) return;
		captureEnded.store(GetTickCount64());
		bridge.EndCapture();
	}
	bool TakeCapture(Trigger& trigger) { return bridge.TakeCapture(trigger); }
	Held CurrentHold(std::uint8_t device) noexcept
	{
		return running.load() ? bridge.CurrentHold(device, GetTickCount()) : Held{};
	}
	void PenButton(std::uint32_t key, bool down) noexcept
	{
		if (!running.load() || !penAvailable.load()) return;
		const ReadSettings snapshot;
		bridge.HandlePen(key, down, Foreground(), GetTickCount(), snapshot.value->version,
			lifecycle.load(), snapshot.value->table);
		if (down && !notifyRequested.exchange(true)) WakeService();
	}
	void NotifyShortcutCompletion() noexcept
	{
		if (running.load() && !notifyRequested.exchange(true)) WakeService();
	}
	void PenAvailable(bool available) noexcept
	{
		penAvailable.store(available);
		if (!available) bridge.DisconnectPen();
	}
	bool AltVisible() noexcept { return running.load() && bridge.AltVisible(GetTickCount()); }
}

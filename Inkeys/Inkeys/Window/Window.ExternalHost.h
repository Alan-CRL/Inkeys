#pragma once

#include "Window.External.h"
#include "../Log/Log.h"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

// 插件窗口的全部运行期逻辑：登记、探测、排位置、维护线程与日志。窗口服务只负责：
//   1. 目标窗口建好、销毁前、设置窗口改挂后各通知一次（Publish*、Retire、PublishSettingOwner）；
//   2. 在窗口线程上动 owner 组之前建一个 Scope。
// 分工：插件窗口的位置只由窗口线程调整（Scope 结束时）；维护线程只探测、判断、提出请求。
// 依据见任务 01-01-plugin2-a-windows 的 research/cross-thread-owner.md。
namespace Inkeys::Window::Detail
{
	// 登记表所需的窗口操作。实测跨线程改 owner、拆开输入队列都不等待对方线程，所以可以在登记表的锁内执行。
	struct ExternalWindowOps
	{
		static constexpr wchar_t Property[] = L"Inkeys.ExternalWindow";

		[[nodiscard]] static std::uintptr_t Tag(HWND hwnd) noexcept
		{
			return IsWindow(hwnd) ? reinterpret_cast<std::uintptr_t>(GetPropW(hwnd, Property)) : 0;
		}
		[[nodiscard]] static std::uintptr_t EnsureTag(HWND hwnd) noexcept
		{
			if (const auto tag = Tag(hwnd)) return tag;
			DWORD process = 0;
			if (!GetWindowThreadProcessId(hwnd, &process) || process != GetCurrentProcessId()) return 0; // 不改别的进程的窗口
			static std::atomic<std::uintptr_t> next{ 0 };
			return SetPropW(hwnd, Property, reinterpret_cast<HANDLE>(++next)) ? Tag(hwnd) : 0;
		}
		[[nodiscard]] static DWORD Thread(HWND hwnd) noexcept { return GetWindowThreadProcessId(hwnd, nullptr); }
		[[nodiscard]] static HWND Owner(HWND hwnd) noexcept { return GetWindow(hwnd, GW_OWNER); }
		[[nodiscard]] static bool Topmost(HWND hwnd) noexcept { return (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0; }
		[[nodiscard]] static DWORD SetOwner(HWND hwnd, HWND owner) noexcept
		{
			SetLastError(ERROR_SUCCESS);
			(void)SetWindowLongPtrW(hwnd, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(owner));
			const DWORD error = GetLastError();
			return Owner(hwnd) == owner ? ERROR_SUCCESS : error ? error : ERROR_GEN_FAILURE;
		}
		// 归属、层级与焦点都不受影响。主栏与画布在同一条线程上，在它们之间换归属不会重新连上，
		// 此时调用会以“没有连着”（ERROR_INVALID_PARAMETER）失败，属于正常情况。
		// 插件自己主动连过时拆一次仍会连着，那是它自己的选择，不多拆。
		[[nodiscard]] static DWORD SplitInput(HWND hwnd, HWND owner) noexcept
		{
			const DWORD thread = Thread(hwnd), ownerThread = Thread(owner);
			if (!thread || !ownerThread || thread == ownerThread || AttachThreadInput(thread, ownerThread, FALSE)) return ERROR_SUCCESS;
			const DWORD error = GetLastError();
			return error == ERROR_INVALID_PARAMETER ? ERROR_SUCCESS : error;
		}
	};

	class ExternalWindowHost
	{
	public:
		// 窗口服务提供的能力，可能在任意线程上调用。
		struct Hooks
		{
			std::function<bool()> suspended;      // 崩溃提示期间不再调整任何窗口
			std::function<bool()> overlayTopmost;
			std::function<HWND()> bar;
			std::function<void()> requestRaise;   // 请窗口线程尽快抬根一次，不等待
		};

		// 动 owner 组的范围。开始时探测：挂着的插件窗口若已停住，抬根、显示、销毁都会等到它恢复，中途解除也救不回来。
		// 最外层结束时排好待整理的窗口，必须在抬根之后：抬根先记下次序再等插件窗口响应，期间别处做的调整会被盖回去。
		// place 只在覆盖层窗口线程上为真；设置线程只探测。
		class Scope
		{
		public:
			Scope(ExternalWindowHost& host, bool place) noexcept : host_(host), place_(place)
			{
				if (place_) ++host_.depth_;
				if (!host_.hooks_.suspended()) host_.Probe();
			}
			~Scope()
			{
				if (place_ && --host_.depth_ == 0 && !host_.hooks_.suspended()) host_.Place();
			}
			Scope(const Scope&) = delete;
			Scope& operator=(const Scope&) = delete;

		private:
			ExternalWindowHost& host_;
			const bool place_;
		};

		explicit ExternalWindowHost(Hooks hooks) : hooks_(std::move(hooks)) {}
		~ExternalWindowHost() { Stop(); Finish(); }
		ExternalWindowHost(const ExternalWindowHost&) = delete;
		ExternalWindowHost& operator=(const ExternalWindowHost&) = delete;

		// ---- 目标窗口 ----

		void PublishBar(HWND hwnd) { registry_.PublishBar(hwnd); Wake(); }
		void PublishCanvas(HWND hwnd) { registry_.PublishCanvas(hwnd); Wake(); }
		void PublishSettingOwner(HWND owner) { registry_.PublishSettingOwner(owner); Wake(); }
		// Inkeys 窗口销毁之前调用：否则两条线程的输入队列会一直连着，对方停住时销毁还会被卡住。
		void Retire(HWND target) { registry_.Retire(target); }

		// 有窗口刚挂上或换过归属，抬根时要对根补一次。
		[[nodiscard]] bool TakeRelinked() noexcept { return relinked_.exchange(false, std::memory_order_acq_rel); }

		// ---- 供插件服务调用：任意线程，不等待任何窗口线程 ----

		[[nodiscard]] ExternalResult Attach(std::string_view plugin, HWND hwnd, ExternalAnchor anchor, std::uint64_t& token)
		{
			if (!IsLocalTopLevel(hwnd)) return ExternalResult::InvalidWindow;
			{
				std::scoped_lock lock(threadMutex_);
				if (stopping_) return ExternalResult::Stopped;
				if (!thread_.joinable()) thread_ = std::jthread([this](std::stop_token stop) { Run(stop); });
				const auto result = registry_.Attach(plugin, hwnd, anchor, token);
				if (result != ExternalResult::Ok) return result;
			}
			Log::TryFormat(Log::Level::Info, Log::Module::Window, "[ExternalWindow] plugin={} hwnd=0x{:X} attached anchor={}",
				plugin, reinterpret_cast<UINT_PTR>(hwnd), Name(anchor));
			Wake();
			return ExternalResult::Ok;
		}
		[[nodiscard]] ExternalResult SetAnchor(std::uint64_t token, ExternalAnchor anchor)
		{
			const auto result = registry_.SetAnchor(token, anchor);
			if (result == ExternalResult::Ok) Wake();
			return result;
		}
		[[nodiscard]] ExternalState State(std::uint64_t token) { return registry_.State(token); }
		void Detach(std::uint64_t token) noexcept
		{
			try { if (registry_.Detach(token)) Log::TryFormat(Log::Level::Info, Log::Module::Window, "[ExternalWindow] token={} detached", token); }
			catch (...) {}
			Wake();
		}
		void DetachPlugin(std::string_view plugin) noexcept
		{
			try { registry_.DetachPlugin(plugin); }
			catch (...) {}
			Wake();
		}
		[[nodiscard]] ExternalResult SetFreezeExcluded(std::string_view plugin, HWND hwnd, bool excluded)
		{
			return IsLocalTopLevel(hwnd) ? registry_.SetFreezeExcluded(plugin, hwnd, excluded) : ExternalResult::InvalidWindow;
		}
		void RemoveFreezeExcluded(std::string_view plugin) noexcept { registry_.RemoveFreezePlugin(plugin); }
		[[nodiscard]] std::vector<HWND> FreezeExcluded() { return registry_.FreezeWindows(); }

		// 停止分两步。先解除全部挂接并收住维护线程：窗口线程随后销毁自己的窗口，那时不能再有插件窗口挂在上面。
		void Stop() noexcept
		{
			try { registry_.Close(); }
			catch (...) {}
			{
				std::scoped_lock lock(threadMutex_);
				stopping_ = true;
				if (thread_.joinable())
				{
					thread_.request_stop();
					thread_.join();
				}
				thread_ = {};
			}
			registry_.PublishSettingOwner(nullptr);
		}
		// 窗口线程都结束之后调用：此时不会再有排位落下，把窗口恢复原状。插件停住时只保证提交过，最多等 200 毫秒。
		void Finish() noexcept
		{
			try
			{
				const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
				for (;;)
				{
					(void)registry_.Refresh();
					Submit(registry_.TakeLayerRequests());
					if (!registry_.Restoring() || std::chrono::steady_clock::now() >= deadline) break;
					std::this_thread::sleep_for(std::chrono::milliseconds(5));
				}
			}
			catch (...) {}
			registry_.Reset();
			std::scoped_lock lock(threadMutex_);
			stopping_ = false;
		}

	private:
		[[nodiscard]] static const char* Name(ExternalAnchor anchor) noexcept
		{
			constexpr std::array names{ "bar", "canvas", "drawing" };
			return names[static_cast<std::size_t>(anchor)];
		}
		// 只有本进程的顶层窗口能挂接或登记定格排除；子窗口与只收消息的窗口不行。
		[[nodiscard]] static bool IsLocalTopLevel(HWND hwnd) noexcept
		{
			DWORD process = 0;
			return hwnd && IsWindow(hwnd) && GetWindowThreadProcessId(hwnd, &process) && process == GetCurrentProcessId()
				&& GetAncestor(hwnd, GA_PARENT) == GetDesktopWindow();
		}
		// 只动这一个窗口，不带动 owner 组。
		static bool Move(HWND hwnd, HWND after, UINT extra = 0) noexcept
		{
			return SetWindowPos(hwnd, after, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | extra) != FALSE;
		}
		// 异步提交换层，对方停住时不等待；只动这一个窗口，不带动 owner 组。
		// 只由维护线程调用，或在窗口线程与维护线程都结束之后由 Finish 调用：都不是插件窗口所在的线程，也不持有登记表的锁。
		static void Submit(const std::vector<ExternalLayerRequest>& requests) noexcept
		{
			for (const auto& request : requests)
				if (ExternalWindowOps::Tag(request.hwnd) == request.tag)
					(void)Move(request.hwnd, request.topmost ? HWND_TOPMOST : HWND_NOTOPMOST, SWP_ASYNCWINDOWPOS);
		}

		// 每条线程只探测一次；budget 用完后余下的按没有响应处理，由维护线程稍后挂回。
		void Check(const std::vector<ExternalEntryView>& entries, std::chrono::milliseconds each,
			std::optional<std::chrono::milliseconds> budget, const std::stop_token& stop = {})
		{
			const auto started = std::chrono::steady_clock::now();
			std::vector<std::pair<DWORD, bool>> threads;
			for (const auto& entry : entries)
			{
				if (stop.stop_requested()) return;
				auto known = std::find_if(threads.begin(), threads.end(), [&](const auto& item) { return item.first == entry.thread; });
				if (known == threads.end())
				{
					auto limit = each;
					if (budget) limit = (std::min)(limit, *budget - std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started));
					DWORD_PTR result = 0;
					const bool responds = limit.count() > 0
						&& SendMessageTimeoutW(entry.hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, static_cast<UINT>(limit.count()), &result) != 0;
					known = threads.insert(threads.end(), { entry.thread, responds });
				}
				if (!registry_.SetResponsive(entry.token, known->second)) continue;
				if (known->second) Log::TryFormat(Log::Level::Info, Log::Module::Window,
					"[ExternalWindow] plugin={} hwnd=0x{:X} responding again, reattached", entry.plugin, reinterpret_cast<UINT_PTR>(entry.hwnd));
				else Log::TryFormat(Log::Level::Warn, Log::Module::Window,
					"[ExternalWindow] plugin={} hwnd=0x{:X} not responding, detached until it recovers", entry.plugin, reinterpret_cast<UINT_PTR>(entry.hwnd));
			}
		}

		// 在窗口线程上调用，总计不超过约 100 毫秒。没有插件窗口时直接返回。
		void Probe() noexcept
		{
			if (registry_.Empty()) return;
			try
			{
				auto entries = registry_.Refresh();
				// 已经解除的由维护线程负责挂回，不在这里再等它。
				std::erase_if(entries, [](const ExternalEntryView& entry) { return entry.unresponsive; });
				Check(entries, std::chrono::milliseconds(50), std::chrono::milliseconds(80));
			}
			catch (...) {}
		}

		// 把刚挂上、换了点位、场景变了或掉出置顶层的窗口排到该在的位置。只在覆盖层窗口线程上、抬根之后调用。
		// 只抬根不够：它保留同级窗口原来的先后，已经置顶的窗口从主栏换到画布时会留在主栏之上。
		void Place() noexcept
		{
			if (registry_.Empty()) return;
			try
			{
				const bool overlayTopmost = hooks_.overlayTopmost();
				const HWND bar = hooks_.bar();
				for (const auto& entry : registry_.Refresh())
				{
					if (!NeedsPlacing(entry)) continue;
					const auto placing = registry_.BeginPlace(entry);
					if (!placing) continue;
					const bool topmost = entry.inOverlay && overlayTopmost;
					// “画布”点位与主栏同级，排在主栏之下；“绘制”点位与设置窗口一样：绘制时排到最上，
					// 挂在白板上时不置顶并排到白板之上，选择状态是普通窗口。
					const bool belowBar = entry.anchor == ExternalAnchor::Canvas && bar && ExternalWindowOps::Topmost(bar) == overlayTopmost;
					bool placed = true;
					if (entry.inOverlay) placed = Move(entry.hwnd, belowBar ? bar : topmost ? HWND_TOPMOST : HWND_NOTOPMOST);
					else
					{
						if (ExternalWindowOps::Topmost(entry.hwnd)) placed = Move(entry.hwnd, HWND_NOTOPMOST);
						if (entry.owner) placed = Move(entry.hwnd, HWND_TOP) && placed;
					}
					// 没排成，或期间又有了新的要求，下一轮再来。
					if (!registry_.EndPlace(placing, entry, placed && ExternalWindowOps::Topmost(entry.hwnd) == topmost)) continue;
					Log::TryFormat(Log::Level::Info, Log::Module::Window, "[ExternalWindow] plugin={} hwnd=0x{:X} placed anchor={} owner=0x{:X}",
						entry.plugin, reinterpret_cast<UINT_PTR>(entry.hwnd), Name(entry.anchor), reinterpret_cast<UINT_PTR>(entry.owner));
				}
			}
			catch (...) {}
		}
		// 固定点位在目标不存在时保持原样，不去动它；有目标但还没挂上的，等挂上再排。
		[[nodiscard]] static bool NeedsPlacing(const ExternalEntryView& entry) noexcept
		{
			return !entry.unresponsive && !entry.waiting && !entry.settled && (entry.inOverlay || entry.anchor == ExternalAnchor::Drawing);
		}

		void Wake() noexcept
		{
			if (registry_.Empty()) return;
			{ std::scoped_lock lock(wakeMutex_); wake_ = true; }
			condition_.notify_one();
		}

		// 没有插件窗口时一直睡着；有的时候每 500 毫秒检查一次，挂接或场景变化时立即检查，等待换层时每 15 毫秒看一次。
		void Run(std::stop_token stop) noexcept
		{
			while (!stop.stop_requested())
			{
				{
					std::unique_lock lock(wakeMutex_);
					const auto woken = [this] { return wake_; };
					if (registry_.Empty()) condition_.wait(lock, stop, woken);
					else condition_.wait_for(lock, stop, std::chrono::milliseconds(registry_.Pending() ? 15 : 500), woken);
					wake_ = false;
				}
				if (stop.stop_requested()) return;
				try { Maintain(stop); }
				catch (...) {}
			}
		}
		void Maintain(const std::stop_token& stop)
		{
			const auto entries = registry_.Refresh();
			Submit(registry_.TakeLayerRequests());
			Check(entries, std::chrono::milliseconds(200), std::nullopt, stop);
			if (const DWORD error = registry_.TakeSplitError())
				Log::TryFormat(Log::Level::Warn, Log::Module::Window, "[ExternalWindow] input queue not split error={}, dragging may stutter", error);
			for (const auto& report : registry_.TakeLinkReports())
				Log::TryFormat(report.error ? Log::Level::Warn : Log::Level::Info, Log::Module::Window, "[ExternalWindow] plugin={} hwnd=0x{:X} anchor={} owner change {} error={}",
					report.plugin, reinterpret_cast<UINT_PTR>(report.hwnd), Name(report.anchor), report.error ? "keeps failing" : "recovered", report.error);
			if (stop.stop_requested() || hooks_.suspended()) return;
			const bool overlayTopmost = hooks_.overlayTopmost();
			bool raise = false;
			for (auto entry : registry_.Refresh())
			{
				if ((entry.inOverlay || entry.mayDrift) && entry.settled && ExternalWindowOps::Topmost(entry.hwnd) != (entry.inOverlay && overlayTopmost))
				{
					registry_.MarkUnsettled(entry.token);
					entry.settled = false;
				}
				raise = raise || NeedsPlacing(entry);
			}
			Submit(registry_.TakeLayerRequests());
			if (!raise) return;
			relinked_.store(true, std::memory_order_release);
			hooks_.requestRaise();
		}

		const Hooks hooks_;
		ExternalWindowRegistry<ExternalWindowOps> registry_;
		int depth_ = 0;                          // 只在覆盖层窗口线程上访问
		std::atomic_bool relinked_ = false;
		std::mutex wakeMutex_;                   // 只保护 wake_
		std::condition_variable_any condition_;
		bool wake_ = false;
		std::mutex threadMutex_;                 // 维护线程的启动与停止
		std::jthread thread_;                    // 第一次挂接时才启动
		bool stopping_ = false;
	};
}

// IslandCaller 插件：在 Inkeys 主栏上放一个点名按钮，通过 IslandCaller 的 IpcLite 管道随机点名。
//
// 内置插件：编进 Inkeys.exe，始终运行，不受第三方插件总开关与启用列表影响（插件框架 design.md 第 12 节）。
// 源自独立仓库 PlugIn\IslandCaller 的同名文件，此后在这里维护。与第三方插件的区别只有入口：
// 不写 INKEYS_PLUGIN_ENTRY（exe 不导出入口函数），由内置插件表经 CreateIslandCallerPlugin 创建；
// 清单、设置声明与图标以 RCDATA 资源嵌在 exe 里，见 Inkeys.rc 与 Plugin.Builtin.cpp。
//
// 协议（取自 Inkeys 原内置实现 Helper.IslandCaller.cppm，与 IslandCaller 的 docs/IpcLiteDocs 一致）：
//   连接 \\.\pipe\IslandCaller.Lite，写入一条 UTF-8 JSON 请求，然后读到服务端关闭连接为止，响应内容不使用。
//   服务端一次只接一个客户端，每个请求完成后断开连接。
//
// 线程：
//   插件的回调（启动、点击、设置改动、定时器、退出）都在宿主给的插件工作线程上依次执行。
//   点名请求最多要等 5 秒，而宿主退出时只给插件 3 秒，所以请求放在插件自己的后台线程上，
//   同一时间最多一个；退出时经 stop_token 取消阻塞中的管道 I/O 并等线程结束。
//
// 设置项（声明在 settings.json）：
//   count                 点名人数，1–10
//   disable-when-offline  开着时每 3 秒探测一次管道是否存在，据此启用或禁用按钮
#include "InkeysPluginSDK/include/inkeys/plugin/plugin.hpp"

#include "../BuiltinEntries.h"
#include "NamedPipe.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cwchar>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>

// 整个插件类放在匿名命名空间里：它与宿主同在一个 exe，避免与宿主的符号相撞。
namespace
{
	constexpr std::wstring_view kPipeName = L"IslandCaller.Lite";
	constexpr wchar_t kPipePath[] = LR"(\\.\pipe\IslandCaller.Lite)";

	constexpr auto kConnectBudget = std::chrono::milliseconds(100);
	constexpr auto kResponseBudget = std::chrono::seconds(5);
	constexpr uint32_t kProbeIntervalMs = 3000;

	constexpr wchar_t kSettingCount[] = L"count";
	constexpr wchar_t kSettingDisableWhenOffline[] = L"disable-when-offline";
	constexpr int64_t kCountMin = 1;
	constexpr int64_t kCountMax = 10;

	// 与原内置实现的请求相同，只有 count 取自设置项。
	std::string BuildRequest(int64_t count)
	{
		return std::string(R"({"jsonrpc":"2.0","version":"1.0","method":"getRandomStudent","params":{"clientName":"AlanCRL.Inkeys3","count":)")
			+ std::to_string(count) + R"(,"gender":"all","notify":true},"id":1})";
	}

	std::wstring DescribeError(DWORD error)
	{
		switch (error)
		{
		case ERROR_FILE_NOT_FOUND: return L"管道不存在（IslandCaller 未运行或未开启 IpcLite）";
		case ERROR_PIPE_BUSY: return L"管道忙，连接预算内没有空闲实例";
		case ERROR_TIMEOUT:
		case ERROR_SEM_TIMEOUT: return L"超时";
		case ERROR_OPERATION_ABORTED: return L"已取消";
		case ERROR_BROKEN_PIPE:
		case ERROR_NO_DATA:
		case ERROR_PIPE_NOT_CONNECTED: return L"对方已断开连接";
		case ERROR_BUSY: return L"上一次请求的管道 I/O 仍未结束";
		case ERROR_NOT_ENOUGH_MEMORY: return L"内存或系统资源不足";
		default: break;
		}
		return L"Win32 错误 " + std::to_wstring(error);
	}

	// 只查管道名是否存在，不建立连接。
	// WaitNamedPipeW：有空闲实例时立即成功；实例都被占用时等满 1 毫秒后以 ERROR_SEM_TIMEOUT 失败，这也说明管道存在；
	// 管道不存在时以 ERROR_FILE_NOT_FOUND 失败。
	bool PipePresent() noexcept
	{
		if (WaitNamedPipeW(kPipePath, 1)) return true;
		return GetLastError() == ERROR_SEM_TIMEOUT;
	}

class IslandCallerPlugin final : public inkeys::plugin::PluginBase
{
	void OnStartup() override
	{
		const std::wstring language = Language();
		const bool chinese = _wcsnicmp(language.c_str(), L"zh", 2) == 0;

		HRESULT error = S_OK;
		call_ = RegisterBarComponent(L"call",
			chinese ? L"IslandCaller 点名" : L"IslandCaller roll call",
			chinese ? L"点名" : L"Roll call",
			chinese ? L"调用 IslandCaller 随机抽取学生。" : L"Calls IslandCaller to pick students at random.",
			L"icons/call.svg",
			[this](const inkeys::plugin::BarClick&) { OnClick(); }, &error);
		if (!call_)
		{
			wchar_t code[16]{};
			swprintf_s(code, L"0x%08lX", static_cast<unsigned long>(error));
			Log().Warn(std::wstring(L"注册主栏组件 call 失败，HRESULT = ") + code);
			return;
		}

		ApplyProbeSetting();
	}

	void OnSettingChanged(const std::wstring& itemId) override
	{
		// count 在每次点击时现读，不需要处理。
		if (itemId == kSettingDisableWhenOffline) ApplyProbeSetting();
	}

	void OnShutdown(const ShutdownContext&) override
	{
		CancelTimer(probeTimerId_);
		probeTimerId_ = 0;
		// 取消进行中的请求：PipeCancellation 收到停止请求后立即结束阻塞中的连接与读写，
		// 取消后最多再等 250 毫秒让系统完成 I/O，远小于宿主留给退出回调的时间。
		if (worker_.joinable())
		{
			worker_.request_stop();
			worker_.join();
		}
	}

	void OnClick()
	{
		if (busy_.load(std::memory_order_acquire))
		{
			Log().Info(L"上一次点名请求尚未结束，本次点击已忽略");
			return;
		}
		// 上一个线程已经做完（busy_ 是它最后一步才清的），这里的 join 不会等待。
		if (worker_.joinable()) worker_.join();

		const int64_t count = std::clamp(GetSettingInt(kSettingCount, kCountMin), kCountMin, kCountMax);
		busy_.store(true, std::memory_order_release);
		try
		{
			worker_ = std::jthread([this, count](std::stop_token token)
			{
				Call(token, count);
				busy_.store(false, std::memory_order_release);
			});
		}
		catch (...)
		{
			busy_.store(false, std::memory_order_release);
			Log().Warn(L"创建点名线程失败");
		}
	}

	// 在后台线程上执行一次点名。日志服务可以从任意线程调用。
	void Call(std::stop_token token, int64_t count) const noexcept
	{
		namespace pipe = Inkeys::NamedPipe;
		try
		{
			const pipe::PipeCancellation cancellation(token);
			if (!cancellation.Valid())
			{
				Log().Warn(L"点名失败：" + DescribeError(ERROR_NOT_ENOUGH_MEMORY));
				return;
			}

			pipe::UniqueHandle connection;
			DWORD error = pipe::Connect(kPipeName, std::chrono::steady_clock::now() + kConnectBudget, connection, cancellation);
			if (error != ERROR_SUCCESS)
			{
				LogFailure(L"连接 IslandCaller 失败：", error);
				return;
			}

			// 5 秒是写入与读取共用的期限，从连接成功时算起。
			const auto deadline = std::chrono::steady_clock::now() + kResponseBudget;
			const std::string request = BuildRequest(count);
			// 协议要求一条完整的管道消息：短写不能拆成第二次写入补发，只能当作失败。
			const auto sent = pipe::TransferPipe(connection.Get(), request.data(), request.size(), deadline, cancellation);
			if (sent.error != ERROR_SUCCESS)
			{
				LogFailure(L"写入点名请求失败：", sent.error);
				return;
			}
			if (sent.transferred != request.size())
			{
				Log().Warn(L"写入点名请求失败：只写入了 " + std::to_wstring(sent.transferred) + L" / " +
					std::to_wstring(request.size()) + L" 字节");
				return;
			}

			error = pipe::DiscardUntilEof(connection.Get(), deadline, cancellation);
			// IslandCaller 回复后用 DisconnectNamedPipe 结束连接（IpcLiteService.cs 的 finally 里 server.Disconnect()），
			// 客户端读到的是 ERROR_PIPE_NOT_CONNECTED 而不是 DiscardUntilEof 认作结束的 ERROR_BROKEN_PIPE。
			// 按协议“读到服务端断开为止”，两者都是正常结束。
			if (error == ERROR_PIPE_NOT_CONNECTED) error = ERROR_SUCCESS;
			if (error == ERROR_TIMEOUT)
			{
				Log().Warn(L"点名请求已发出，但 5 秒内 IslandCaller 没有结束响应（超时）");
				return;
			}
			if (error != ERROR_SUCCESS)
			{
				LogFailure(L"读取 IslandCaller 的响应失败：", error);
				return;
			}
			// 协议没有可靠的成功标志（服务端未处理请求就断开时客户端看到的也一样），只记录“已发出、已断开”。
			Log().Info(L"点名请求已发出，IslandCaller 已结束连接，人数 = " + std::to_wstring(count));
		}
		catch (...)
		{
			Log().Warn(L"点名失败：发生了未预期的异常");
		}
	}

	void LogFailure(const wchar_t* what, DWORD error) const
	{
		// 退出时的取消不是故障，只记一条信息。
		if (error == ERROR_OPERATION_ABORTED) Log().Info(L"Inkeys 正在退出，已取消进行中的点名请求");
		else Log().Warn(what + DescribeError(error));
	}

	// 按“未运行时禁用按钮”的当前值开关探测定时器。
	void ApplyProbeSetting()
	{
		if (!call_) return;
		if (GetSettingBool(kSettingDisableWhenOffline, true))
		{
			if (probeTimerId_ != 0) return;
			Probe();
			probeTimerId_ = SetTimer(kProbeIntervalMs, true, [this] { Probe(); });
			if (probeTimerId_ == 0) Log().Warn(L"创建探测定时器失败，按钮状态不会随 IslandCaller 是否运行而变化");
		}
		else
		{
			CancelTimer(probeTimerId_);
			probeTimerId_ = 0;
			SetButtonEnabled(true);
		}
	}

	void Probe()
	{
		// 请求进行中时管道正被本插件占用，探测结果没有意义，保持原状。
		if (busy_.load(std::memory_order_acquire)) return;
		SetButtonEnabled(PipePresent());
	}

	// 只在状态变化时通知宿主，避免每 3 秒重复设置。
	void SetButtonEnabled(bool enabled)
	{
		if (enabled == buttonEnabled_) return;
		if (!call_.SetEnabled(enabled)) return;
		buttonEnabled_ = enabled;
		Log().Info(enabled ? L"检测到 IslandCaller 管道，按钮已启用" : L"未检测到 IslandCaller 管道，按钮已禁用");
	}

	inkeys::plugin::BarComponent call_;
	// 以下两个只在插件工作线程上读写。
	uint64_t probeTimerId_ = 0;
	bool buttonEnabled_ = true; // 宿主注册组件时默认可点

	// 后台线程与工作线程共用。
	std::atomic<bool> busy_{ false };
	// 放在最后：析构时最先请求停止并等待后台线程，此时上面的成员都还有效。
	std::jthread worker_;
};
}

HRESULT __cdecl Inkeys::Plugin::Builtin::CreateIslandCallerPlugin(IInkeysHost* host, IInkeysPlugin** plugin)
{
	return ::inkeys::plugin::CreatePlugin<IslandCallerPlugin>(host, plugin);
}

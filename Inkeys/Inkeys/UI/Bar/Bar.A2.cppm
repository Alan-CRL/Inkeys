module;

#include <functional>
#include <cstdint>
#include <mutex>
#include <string_view>
#include <utility>

export module Inkeys.UI.Bar.A2;

export namespace Inkeys::UI::Bar
{
	enum class BarWhiteboardButtonAction { Open, Close, Restore, None };
	[[nodiscard]] constexpr BarWhiteboardButtonAction ResolveBarWhiteboardButtonAction(
		bool requested, bool minimized) noexcept
	{
		return minimized ? BarWhiteboardButtonAction::Restore
			: requested ? BarWhiteboardButtonAction::Close : BarWhiteboardButtonAction::Open;
	}
	// 按实例固定语义：桌面栏的白板按钮只进入/恢复，白板栏的白板按钮只退出。
	// 已处在目标状态（含进入/退出进行中）时不做反向动作，双击的第二击不会撤销第一击。
	[[nodiscard]] constexpr BarWhiteboardButtonAction ResolveBarWhiteboardButtonActionFor(
		bool whiteboardInstance, bool requested, bool minimized) noexcept
	{
		const auto action = ResolveBarWhiteboardButtonAction(requested, minimized);
		if (whiteboardInstance) return action == BarWhiteboardButtonAction::Close ? action : BarWhiteboardButtonAction::None;
		return action == BarWhiteboardButtonAction::Close ? BarWhiteboardButtonAction::None : action;
	}
	template<class Restore, class Request, class CancelFailure>
	void DispatchBarWhiteboardButtonAction(bool whiteboardInstance, bool requested, bool minimized, std::uint64_t failureRevision,
		Restore&& restore, Request&& request, CancelFailure&& cancel)
	{
		// 失败恢复仍可能实际最小化；此时按钮优先取消捕获的故障，不再重复无效 Resume。
		if (requested && failureRevision) { std::forward<CancelFailure>(cancel)(failureRevision); return; }
		const auto action = ResolveBarWhiteboardButtonActionFor(whiteboardInstance, requested, minimized);
		if (action == BarWhiteboardButtonAction::Restore)
			// 恢复失败也保持原白板，不回落成退出或重新进入事务。
			std::forward<Restore>(restore)();
		else if (action != BarWhiteboardButtonAction::None)
			std::forward<Request>(request)(action == BarWhiteboardButtonAction::Open);
	}
	struct BarA2Projection
	{
		bool whiteboardTwoTwo = false;
		bool freezeVisible = true;
		bool endShowVisible = false;
		bool freezeTwoTwo = true;
		bool pierceVisible = false;
		bool pierceTwoTwo = false;
	};

	[[nodiscard]] constexpr BarA2Projection ResolveBarA2Projection(
		bool presentationActive, bool whiteboardActive,
		bool whiteboardFeatureEnabled = true, bool separateMode = false,
		bool selectionEmpty = false, bool freezeAvailable = true) noexcept
	{
		if (whiteboardActive) return { whiteboardFeatureEnabled, false, false };
		BarA2Projection result;
		result.whiteboardTwoTwo = whiteboardFeatureEnabled;
		result.freezeVisible = freezeAvailable && !presentationActive;
		result.endShowVisible = presentationActive;
		// 穿透依附定格的位置；空页选择不需要穿透，PPT 禁用定格时让穿透独占一格。
		result.pierceVisible = separateMode && !selectionEmpty;
		result.freezeTwoTwo = !result.pierceVisible;
		result.pierceTwoTwo = !result.freezeVisible;
		return result;
	}

	[[nodiscard]] constexpr bool IsLegacyBarA2Pair(
		std::string_view first, std::string_view second) noexcept
	{
		return (first == "Inkeys.Bar.Whiteboard" && second == "Inkeys.Bar.Freeze")
			|| (first == "Inkeys.Bar.Freeze" && second == "Inkeys.Bar.Whiteboard");
	}

	class BarA2CallbackDispatcher
	{
	public:
		void Set(std::function<void()> callback)
		{
			SetStamped(callback ? std::function<void(std::uint64_t)>(
				[callback = std::move(callback)](std::uint64_t) { callback(); }) : nullptr);
		}
		void SetStamped(std::function<void(std::uint64_t)> callback)
		{
			std::scoped_lock lock(mutex_);
			callback_ = std::move(callback);
			if (!callback_) outstanding_ = 0;
		}
		[[nodiscard]] bool Dispatch()
		{
			std::function<void(std::uint64_t)> callback;
			std::uint64_t request = 0;
			{
				std::scoped_lock lock(mutex_);
				if (!callback_ || outstanding_ != 0) return false;
				callback = callback_;
				request = outstanding_ = ++sequence_;
			}
			// 锁外投递；异常也结束本次请求，旧完成不能解除新请求的 single-flight。
			try { callback(request); }
			catch (...) { Complete(request); return false; }
			return true;
		}
		void Complete(std::uint64_t request = 0) noexcept
		{
			std::scoped_lock lock(mutex_);
			if (request == 0 || request == outstanding_) outstanding_ = 0;
		}
	private:
		std::mutex mutex_;
		std::function<void(std::uint64_t)> callback_;
		std::uint64_t sequence_ = 0;
		std::uint64_t outstanding_ = 0;
	};
}

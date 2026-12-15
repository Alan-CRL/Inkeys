#pragma once

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <new>
#include <numbers>
#include <vector>
#include <windows.h>

#include "Draw3.SpeedEraser.h"

namespace Inkeys::Drawing::Draw3::Detail
{
	inline constexpr unsigned kMouseInputOwnerMessage = 0x8000u + 0x3D4u;
	inline constexpr std::uintptr_t kMouseInputStop = 0;
	inline constexpr std::uintptr_t kMouseInputStart = 1;
	inline constexpr std::uintptr_t kMouseInputDrain = 2;

	// 失焦/失捕获可能发生在 Down 和绘制线程取包之间，统一推进路由取消代次。
	template<class Coordinator>
	void CancelRoutedOnWindowMessage(Coordinator& input, HWND window, UINT message, LPARAM parameter, bool whiteboard = false)
	{
		if (message == WM_KILLFOCUS || message == WM_CANCELMODE ||
			(message == WM_CAPTURECHANGED && reinterpret_cast<HWND>(parameter) != window))
			input.RequestRoutedCancel(whiteboard && message == WM_CAPTURECHANGED);
	}

	// 新 Host 代才初始化命令队列；同一代换窗必须先取得旧输入的停产证明。
	template<class Commands, class BeginHost, class RetireWindow, class ResetCompletions>
	bool PrepareExternalAttachment(bool retarget, bool attached, std::mutex& commandMutex, Commands& commands,
		BeginHost beginHost, RetireWindow retireWindow, ResetCompletions resetCompletions)
	{
		if (retarget != attached) return false;
		if (retarget) return retireWindow();
		if (!beginHost()) return false;
		const std::scoped_lock lock(commandMutex);
		commands.clear();
		resetCompletions();
		return true;
	}

	// 兜底鼠标的“选择隔离”：白板移动模式下鼠标左键是平移触点，必须送达控制器；
	// 桌面/PPT 的 Selection 仍隔离。
	constexpr bool MouseSelectionIsolates(bool selectionMode, bool canvasPanMode) noexcept
	{
		return selectionMode && !canvasPanMode;
	}

	// 选择位与已确认工作区直接派生平移模式，避免两个独立模式发布之间丢失首个 Down。
	class MouseSelectionModeState
	{
	public:
		bool Selection() const noexcept { return selection_.load(std::memory_order_acquire); }
		bool SetSelection(bool enabled) noexcept
		{ return selection_.exchange(enabled, std::memory_order_acq_rel) != enabled; }
		bool Whiteboard() const noexcept { return whiteboard_.load(std::memory_order_acquire); }
		void SetWhiteboard(bool enabled) noexcept { whiteboard_.store(enabled, std::memory_order_release); }
		// 新窗口/Host 代次必须重新确认工作区，默认 Desktop 不会另发就绪回调。
		void ResetWorkspace() noexcept { SetWhiteboard(false); }
		bool CanvasPan() const noexcept { return Selection() && whiteboard_.load(std::memory_order_acquire); }
		bool Isolates() const noexcept { return Selection() && !whiteboard_.load(std::memory_order_acquire); }
	private:
		std::atomic<bool> selection_ = true;
		std::atomic<bool> whiteboard_ = false;
	};

	// 只有窗口 owner 读写 contact；跨线程 Stop 先关准入，再由 owner 串行取消并确认。
	// 模板让普通头和模块共用真实 Coordinator，不在无窗口测试中复制输入决策。
	template<class Coordinator, class Snapshot, class Device, class Phase>
	class MouseInputState
	{
	public:
		static constexpr std::uint32_t Left = 1, Right = 2;
		void Start(std::uint32_t heldButtons = 0) noexcept
		{
			physicalButtons_ = 0;
			// 启动时按住的键单独记录（多屏 5）：与其他隔离位同样拒收 Down、由该键 Up 解除，
			// 另可由 ReleaseStartupButtons 单独解除，不影响选择/页边界隔离。
			startupButtons_ = heldButtons;
			quarantinedButtons_ = 0;
			admissionHeldButtons_ = 0;
			activeButton_ = 0;
			closed_.store(false, std::memory_order_release);
		}
		void CloseAdmission() noexcept { closed_.store(true, std::memory_order_release); }
		bool Active() const noexcept { return activeButton_ != 0; }
		// 光标接触态：被准入拒收但仍按住的键也算接触，光标按画布帧率跟随（不出墨）；选择隔离不算。
		bool CursorHeld() const noexcept
		{ return Active() || (admissionHeldButtons_ & physicalButtons_) != 0; }
		bool Open() const noexcept { return !closed_.load(std::memory_order_acquire); }
		// 多屏 5：附属窗口无法保证启动时按住的键其 Up 送回本窗口（可能移出后在别处抬起）。
		// 调用方确认已有新的按下或该键已抬起时解除对应的启动隔离，避免吞掉下一次真实点击。
		void ReleaseStartupButtons(std::uint32_t buttons) noexcept { startupButtons_ &= ~buttons; }
		// 多屏 5：本生产者所属画布窗口的序号（0 = 主目标）。写入每个快照的 target，
		// 协调器按 (target, context, contact) 区分各窗口的鼠标流；只在附着、尚无活动流时设置。
		void SetTarget(std::uint32_t target) noexcept { target_ = target; }
		std::uint32_t Target() const noexcept { return target_; }

		bool Down(Coordinator& input, std::uint32_t button, float x, float y,
			std::int64_t qpc, bool selectionMode)
		{
			if (((physicalButtons_ | quarantinedButtons_ | startupButtons_) & button) != 0) return false;
			physicalButtons_ |= button;
			if (!Open()) return false;
			// 左右键只保留一条流；旧键稍后 Up 只清物理位，不能结束新键。
			if (Active()) End(input, x, y, qpc, false);
			if (selectionMode || input.AdmissionBlocked())
			{
				quarantinedButtons_ |= button;
				if (!selectionMode) admissionHeldButtons_ |= button;
				return false;
			}
			Snapshot snapshot = MakeSnapshot(x, y, qpc, Phase::Down);
			if (++contactId_ == 0) ++contactId_;
			snapshot.source.generation = contactId_;
			if (!input.PublishDown(kContext, contactId_,
				button == Left ? Device::MouseLeft : Device::MouseRight, snapshot)) return false;
			activeButton_ = button;
			last_ = snapshot;
			return true;
		}
		void Up(Coordinator& input, std::uint32_t button, float x, float y,
			std::int64_t qpc) noexcept
		{
			physicalButtons_ &= ~button;
			quarantinedButtons_ &= ~button;
			startupButtons_ &= ~button;
			admissionHeldButtons_ &= ~button;
			if (activeButton_ == button) End(input, x, y, qpc, !Open());
		}
		void Move(Coordinator& input, std::uint32_t heldButtons, float x, float y,
			std::int64_t qpc, bool selectionMode) noexcept
		{
			if (!Active())
			{
				// 缺少可靠 Up 时以消息里的按键状态收回准入拒收的光标接触态。
				admissionHeldButtons_ &= heldButtons;
				return;
			}
			// 缺按键、页边界或选择切换不是可靠 Up，收为 Cancelled。
			if (!Open() || selectionMode || input.AdmissionBlocked() ||
				(heldButtons & activeButton_) == 0)
			{
				if (selectionMode || input.AdmissionBlocked()) quarantinedButtons_ |= activeButton_;
				if (!selectionMode && input.AdmissionBlocked() && (heldButtons & activeButton_) != 0)
					admissionHeldButtons_ |= activeButton_;
				Cancel(input, qpc);
				return;
			}
			last_.position = { x, y };
			last_.qpc = qpc;
			last_.phase = Phase::Move;
			input.PublishMove(kContext, contactId_, last_);
		}
		void Cancel(Coordinator& input, std::int64_t qpc) noexcept
		{
			if (Active()) End(input, last_.position.x, last_.position.y, qpc, true);
		}
		void CaptureLost(Coordinator& input, std::int64_t qpc) noexcept
		{
			Cancel(input, qpc);
			// 失捕获后 Up 可在别窗消费；下一次真实 Down 必须重新建立物理跟踪。
			// 启动/选择/页边界隔离独立保留，不能借失捕获重新接纳仍按住的旧键。
			physicalButtons_ = 0;
		}
		void Stop(Coordinator& input, std::int64_t qpc) noexcept
		{
			CloseAdmission();
			Cancel(input, qpc);
		}

	private:
		static constexpr std::uint32_t kContext = 0xFFFFFFFEu;
		Snapshot MakeSnapshot(float x, float y, std::int64_t qpc, Phase phase) const noexcept
		{
			Snapshot snapshot{};
			snapshot.position = { x, y };
			snapshot.qpc = qpc;
			snapshot.phase = phase;
			snapshot.source.kind = decltype(snapshot.source.kind)::Mouse;
			snapshot.source.contextId = kContext;
			snapshot.target = target_; // Move/终态由 last_ 复制，沿用同一窗口序号。
			return snapshot; // 压力、面积及识别方式保留未知，不冒称 RTS 能力。
		}
		void End(Coordinator& input, float x, float y, std::int64_t qpc, bool cancelled) noexcept
		{
			activeButton_ = 0; // 先清本地状态，终态/捕获丢失重入保持幂等。
			last_.position = { x, y };
			last_.qpc = qpc;
			last_.phase = cancelled ? Phase::Cancelled : Phase::Up;
			if (cancelled) input.PublishCancelled(kContext, contactId_, last_);
			else input.PublishUp(kContext, contactId_, last_);
		}
		std::atomic_bool closed_ = true;
		std::uint32_t physicalButtons_ = 0, quarantinedButtons_ = 0, activeButton_ = 0, contactId_ = 0;
		std::uint32_t admissionHeldButtons_ = 0, startupButtons_ = 0;
		std::uint32_t target_ = 0;
		Snapshot last_{};
	};

	// 多屏 5：附属窗口 owner 握手的等待。回执为 (序号 << 1 | 成功)，只认序号不小于本请求的回执；
	// 窗口正在或已经销毁时，发往它的消息会被丢弃，等待方在窗口消失时立即返回，不等到超时。
	enum class OwnerAckResult { Confirmed, Rejected, WindowGone, TimedOut };
	inline constexpr std::uint64_t kOwnerAckSliceMs = 20;
	// loadAck() 读回执；windowAlive() 判窗口仍存在；waitSlice(ms) 等待回执事件（被置位时负责复位），失败返回 false；
	// nowMs() 为单调毫秒时钟。
	template<class LoadAck, class WindowAlive, class WaitSlice, class NowMs>
	OwnerAckResult WaitOwnerAck(std::uint64_t sequence, std::uint64_t timeoutMs,
		LoadAck&& loadAck, WindowAlive&& windowAlive, WaitSlice&& waitSlice, NowMs&& nowMs)
	{
		const auto acknowledged = [&](OwnerAckResult& result)
		{
			const std::uint64_t ack = loadAck();
			if ((ack >> 1) < sequence) return false;
			result = (ack & 1u) != 0 ? OwnerAckResult::Confirmed : OwnerAckResult::Rejected;
			return true;
		};
		const std::uint64_t deadline = nowMs() + timeoutMs;
		for (;;)
		{
			OwnerAckResult result{};
			if (acknowledged(result)) return result;
			// 回执在窗口失效之前发布（WM_DESTROY 收尾），失效后再查一次，避免错过最后的确认。
			if (!windowAlive()) return acknowledged(result) ? result : OwnerAckResult::WindowGone;
			const std::uint64_t now = nowMs();
			if (now >= deadline) return OwnerAckResult::TimedOut;
			const std::uint64_t remaining = deadline - now;
			if (!waitSlice(remaining < kOwnerAckSliceMs ? remaining : kOwnerAckSliceMs)) return OwnerAckResult::TimedOut;
		}
	}

	// 多屏 5：附属画布窗口的输入路由表（HWND -> 生产者状态）。主窗口（序号 0）不登记；
	// 每个 HWND、每个序号至多一项。消息线程按 HWND 取出共享状态后即释放锁再处理（处理中可能重入本表）；
	// 空表时只读一个原子计数，单屏主路径不加锁。
	template<class State>
	class WindowTargetRegistry
	{
	public:
		// 失败：句柄或状态为空、序号为 0（主目标保留）、句柄或序号已登记、分配失败。
		bool Add(HWND window, std::uint32_t target, std::shared_ptr<State> state) noexcept
		{
			if (!window || target == 0 || !state) return false;
			std::scoped_lock lock(mutex_);
			for (const auto& entry : entries_)
				if (entry.window == window || entry.target == target) return false;
			try { entries_.push_back({ window, target, std::move(state) }); }
			catch (const std::bad_alloc&) { return false; }
			count_.store(entries_.size(), std::memory_order_release);
			return true;
		}
		std::shared_ptr<State> Find(HWND window) const noexcept
		{
			if (!window || count_.load(std::memory_order_acquire) == 0) return nullptr;
			std::scoped_lock lock(mutex_);
			for (const auto& entry : entries_)
				if (entry.window == window) return entry.state;
			return nullptr;
		}
		// 只移除仍指向同一状态对象的项：迟到的清理不能删掉同一 HWND 重新附着后的新状态。
		bool Remove(HWND window, const State* state) noexcept
		{
			std::scoped_lock lock(mutex_);
			for (auto it = entries_.begin(); it != entries_.end(); ++it)
			{
				if (it->window != window || (state && it->state.get() != state)) continue;
				entries_.erase(it);
				count_.store(entries_.size(), std::memory_order_release);
				return true;
			}
			return false;
		}
		// 复制全部状态后在锁外逐个处理；分配失败返回 false（调用方按未完成处理）。
		bool Snapshot(std::vector<std::shared_ptr<State>>& states) const noexcept
		{
			states.clear();
			std::scoped_lock lock(mutex_);
			try
			{
				states.reserve(entries_.size());
				for (const auto& entry : entries_) states.push_back(entry.state);
			}
			catch (const std::bad_alloc&) { states.clear(); return false; }
			return true;
		}
		// f 在锁内调用，只能做不重入本表的原子操作（例如关闭准入）。
		template<class F>
		void ForEachLocked(F&& f) const noexcept
		{
			std::scoped_lock lock(mutex_);
			for (const auto& entry : entries_) f(*entry.state);
		}
		std::size_t Size() const noexcept { return count_.load(std::memory_order_acquire); }

	private:
		struct Entry
		{
			HWND window = nullptr;
			std::uint32_t target = 0;
			std::shared_ptr<State> state;
		};
		mutable std::mutex mutex_;
		std::vector<Entry> entries_;
		std::atomic<std::size_t> count_ = 0;
	};
}

namespace Inkeys::Drawing::Draw3::PointerInput
{
	inline float Pressure(bool valid, uint32_t pressure) noexcept
	{
		return valid && pressure <= 1024 ? pressure / 1024.0f : -1.0f;
	}

	struct Angles { float tilt = -1.0f, orientation = -1.0f; };

	inline Angles Tilt(bool validX, bool validY, int tiltX, int tiltY) noexcept
	{
		if (!validX || !validY || tiltX < -90 || tiltX > 90 || tiltY < -90 || tiltY > 90)
			return {};
		// 直立笔投影无方向；与 RTS 一致给 0，避免首包 −1 使 Modeler 整笔方位未知。
		if (!tiltX && !tiltY) return { 0.0f, 0.0f };
		constexpr double radians = std::numbers::pi / 180.0;
		const double x = std::tan(tiltX * radians);
		const double y = std::tan(tiltY * radians);
		// Pointer 的正 Y 指向使用者；模型方位角从 +X 逆时针计。
		double orientation = std::atan2(-y, x);
		if (orientation < 0.0) orientation += 2.0 * std::numbers::pi;
		// double 转 float 可能恰好舍入为 2π，超出模型的 [0, 2π) 约定。
		float bearing = static_cast<float>(orientation);
		if (bearing >= static_cast<float>(2.0 * std::numbers::pi)) bearing = 0.0f;
		return { static_cast<float>(std::atan(std::hypot(x, y))), bearing };
	}

	inline SpeedEraser::ContactAreaSample ContactArea(bool valid, const RECT& rect,
		float scaleX = 1.0f, float scaleY = 1.0f) noexcept
	{
		if (!valid || rect.right <= rect.left || rect.bottom <= rect.top ||
			!(scaleX > 0.0f) || !(scaleY > 0.0f)) return {};
		const float w = static_cast<float>(static_cast<double>(rect.right) - rect.left);
		const float h = static_cast<float>(static_cast<double>(rect.bottom) - rect.top);
		if (!std::isfinite(w * scaleX) || !std::isfinite(h * scaleY)) return {};
		return { w, h, w * scaleX, h * scaleY, SpeedEraser::ContactAreaUnits::CanvasPixels };
	}

	// 公式 E（11-26 调查定稿）：HID 宽高逻辑满量程对应整块显示矩形。rcContactRaw 按位置轴量程折算，
	// 宽高量程与位置量程不同的设备（红外屏）会失真，所以改用 HID 原值。显示宽高为当前（屏幕方向）像素。
	struct ContactAreaScale { double w = 0, h = 0; bool portrait = false; };
	inline ContactAreaScale ResolveContactAreaScale(double widthSpan, double heightSpan,
		double displayWidth, double displayHeight, bool portrait) noexcept
	{
		if (!(widthSpan > 0) || !(heightSpan > 0) || !(displayWidth > 0) || !(displayHeight > 0)) return {};
		// 竖屏时 HID 宽高保持设备原生方向：原生宽对应屏幕竖直、原生高对应屏幕水平。
		return { (portrait ? displayHeight : displayWidth) / widthSpan,
			(portrait ? displayWidth : displayHeight) / heightSpan, portrait };
	}
	// 返回屏幕水平×竖直的像素宽高；原始值记 HID 原值（原生方向）。
	inline SpeedEraser::ContactAreaSample ContactAreaE(const ContactAreaScale& scale, LONG hidWidth, LONG hidHeight) noexcept
	{
		if (!(scale.w > 0) || !(scale.h > 0) || hidWidth <= 0 || hidHeight <= 0) return {};
		const double w = hidWidth * scale.w, h = hidHeight * scale.h;
		if (!std::isfinite(w) || !std::isfinite(h)) return {};
		const float screenW = static_cast<float>(scale.portrait ? h : w), screenH = static_cast<float>(scale.portrait ? w : h);
		return { static_cast<float>(hidWidth), static_cast<float>(hidHeight), screenW, screenH,
			SpeedEraser::ContactAreaUnits::CanvasPixels };
	}

	struct Position { float x, y; };

	inline Position MapPosition(POINT rawPixel, POINT rawHimetric, POINT clientOrigin,
		const RECT* device, const RECT* display) noexcept
	{
		double x = rawPixel.x, y = rawPixel.y;
		if (device && display && device->right > device->left && device->bottom > device->top &&
			display->right > display->left && display->bottom > display->top &&
			rawHimetric.x >= device->left && rawHimetric.x <= device->right &&
			rawHimetric.y >= device->top && rawHimetric.y <= device->bottom &&
			rawPixel.x >= display->left && rawPixel.x < display->right &&
			rawPixel.y >= display->top && rawPixel.y < display->bottom)
		{
			const auto mapAxis = [](LONG value, LONG from, LONG to, LONG start, LONG end)
			{
				return start + (static_cast<double>(value) - from) *
					(static_cast<double>(end) - start) / (static_cast<double>(to) - from);
			};
			const double mx = mapAxis(rawHimetric.x, device->left, device->right, display->left, display->right);
			const double my = mapAxis(rawHimetric.y, device->top, device->bottom, display->top, display->bottom);
			// 转屏、驱动映射或显示拓扑不一致时，以同包的带符号原始像素为准。
			if (mx < display->right && my < display->bottom &&
				std::abs(mx - x) <= 1.0 && std::abs(my - y) <= 1.0)
			{
				x = mx;
				y = my;
			}
		}
		return { static_cast<float>(x - clientOrigin.x), static_cast<float>(y - clientOrigin.y) };
	}

	inline uint64_t PerformanceCount(uint64_t current, uint64_t previous, int64_t arrivalQpc) noexcept
	{
		// 相等、倒退及晚于到达时刻的样本无法用来测量采样延迟。
		return arrivalQpc > 0 && current > previous && current <= static_cast<uint64_t>(arrivalQpc)
			? current : 0;
	}
}

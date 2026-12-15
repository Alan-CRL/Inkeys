module;

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "Draw3.SpeedEraser.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <type_traits>
#include <vector>

export module Inkeys.Drawing.Draw3.contact_input;

namespace Inkeys::Drawing::Draw3
{
	struct ContactInputCoordinatorImpl;
	struct ContactRecordAccess;
}

export namespace Inkeys::Drawing::Draw3
{
	// 标识 RTS 输入设备；数值是跨输入层的固定契约。
	enum class InputDeviceType : uint32_t
	{
		Touch = 0,
		Pen = 1,
		MouseLeft = 2,
		MouseRight = 3
	};

	struct LiveTaperOptions
	{
		bool enabled = true;
		bool mouse = true;
		bool touch = true;
		bool pen = true;

		bool operator==(const LiveTaperOptions&) const noexcept = default;
		bool Allows(InputDeviceType device) const noexcept;
	};

	// 标识 contact 最新的一致生命周期快照。
	enum class ContactPhase : uint32_t
	{
		Down,
		Move,
		Up,
		Cancelled
	};

	struct PointF
	{
		float x = 0.0f;
		float y = 0.0f;
	};

	struct SizeF
	{
		float width = -1.0f;
		float height = -1.0f;
	};

	// 绘制线程一次读取到的完整 contact 状态。
	struct ContactSnapshot
	{
		PointF position = {};
		float pressure = -1.0f;
		float tilt = -1.0f;
		float orientation = -1.0f;
		bool isInvertedCursor = false;
		SizeF contactSize = {}; // 仅元数据可解释时为画布像素；失败保留未知值。
		SizeF rawContactSize = {};
		SpeedEraser::ContactAreaUnits contactAreaUnits = SpeedEraser::ContactAreaUnits::Missing;
		// C3d：尺寸的采集路径，决定 rawContactSize 的单位；现有消费者不读取。
		SpeedEraser::ContactAreaPath contactAreaPath = SpeedEraser::ContactAreaPath::Unknown;
		int64_t qpc = 0;
		ContactPhase phase = ContactPhase::Down;
		uint64_t sequence = 0;
		uint64_t routedCancelEpoch = 0;
		uint64_t admissionRevision = 0; // Down 在入口锁存页边界代次，Move 不改变归属。
		SpeedEraser::InputSource source;
		// 取消终态来自窗口级清理（Pointer 后端在取消模式 / 销毁 / 关闭时整体取消），路由器据此只撤销未激活凭据（E3）。
		bool windowCancel = false;
		// 多屏 5：产生这一接触的画布窗口：0 = 主目标（主画布窗口对），附属目标（其他屏的画布窗口对）从 1 起。
		// position 始终是该窗口的客户区物理像素；Down 锁存，同一接触的后续样本不变。
		uint32_t target = 0;
	};

	// 仅允许使用所有目标架构上始终无锁的平凡标量。
	template<typename T>
	class IdtAtomic
	{
		static_assert(std::is_trivially_copyable_v<T>, "IdtAtomic 仅支持平凡可复制类型");
		static_assert(std::atomic<T>::is_always_lock_free, "IdtAtomic 要求目标类型始终无锁");

	public:
		constexpr IdtAtomic() noexcept = default;
		constexpr explicit IdtAtomic(T value) noexcept : value_(value) {}
		IdtAtomic(const IdtAtomic&) = delete;
		IdtAtomic& operator=(const IdtAtomic&) = delete;

		T Load(std::memory_order order = std::memory_order_seq_cst) const noexcept
		{
			return value_.load(order);
		}

		void Store(T value, std::memory_order order = std::memory_order_seq_cst) noexcept
		{
			value_.store(value, order);
		}

		bool CompareExchangeStrong(T& expected, T desired,
			std::memory_order success = std::memory_order_seq_cst,
			std::memory_order failure = std::memory_order_seq_cst) noexcept
		{
			return value_.compare_exchange_strong(expected, desired, success, failure);
		}

	private:
		std::atomic<T> value_ = {};
	};

	// 地址在协调器生命周期内稳定；普通终态由消费者回收，已交出的 Closing 由 producer 发布终态后回收。
	struct alignas(64) ContactRecord
	{
		ContactRecord() = default;
		ContactRecord(const ContactRecord&) = delete;
		ContactRecord& operator=(const ContactRecord&) = delete;
		ContactRecord(ContactRecord&&) = delete;
		ContactRecord& operator=(ContactRecord&&) = delete;

		uint32_t TabletContextId() const noexcept;
		uint32_t ContactId() const noexcept;
		InputDeviceType DeviceType() const noexcept;
		const ContactSnapshot& DownSnapshot() const noexcept;
		uint64_t Generation() const noexcept;
		uint64_t NavigationEpoch() const noexcept;
		uint64_t NavigationSequence() const noexcept;

	private:
		friend struct ContactRecordAccess;

		IdtAtomic<uint32_t> tabletContextId_;
		IdtAtomic<uint32_t> contactId_;
		IdtAtomic<uint32_t> deviceType_;
		// 多屏 5：生产者路由键的窗口序号（Down 锁存）；producer 查找与 Close 用原子读，避免与槽位复用竞争。
		IdtAtomic<uint32_t> target_;
		ContactSnapshot downSnapshot_ = {};
		uint64_t terminalRoutedCancelEpoch_ = 0;
		ContactSnapshot moveBeforeTerminal_ = {}; // Close 独占写，ConsumerOwned 后才允许读取。
		IdtAtomic<uint64_t> routedGeneration_, routedTrajectoryGeneration_;
		uint64_t navigationEpoch_ = 0, navigationSequence_ = 0; // Down 发布前锁存，生命周期内不变。
		IdtAtomic<float> x_;
		IdtAtomic<float> y_;
		IdtAtomic<float> pressure_;
		IdtAtomic<float> tilt_;
		IdtAtomic<float> orientation_;
		IdtAtomic<uint32_t> isInvertedCursor_;
		IdtAtomic<float> rawContactWidth_;
		IdtAtomic<float> rawContactHeight_;
		IdtAtomic<uint32_t> contactAreaUnits_;
		IdtAtomic<uint32_t> contactAreaPath_;
		IdtAtomic<uint32_t> windowCancel_; // 取消终态来自窗口级清理（E3）
		IdtAtomic<float> width_;
		IdtAtomic<float> height_;
		IdtAtomic<int64_t> qpc_;
		IdtAtomic<uint32_t> phase_;
		IdtAtomic<uint64_t> sequence_;
		IdtAtomic<uint64_t> producerRoute_;
		// 被拒收但需显示光标的接触：记录观察的 generation，带代次避免旧 handle 误标复用后的记录。
		IdtAtomic<uint64_t> cursorObservedGeneration_;
		std::atomic_flag writerLatch_ = ATOMIC_FLAG_INIT;
		void* ownerBlock_ = nullptr;
		uint32_t ownerBit_ = 0;
	};

	struct ContactHandle
	{
		ContactRecord* record = nullptr;
		uint64_t generation = 0;

		explicit operator bool() const noexcept { return record != nullptr; }
	};

	// 导航独立历史保留回调级真样本，绘制仍消费原 latest mailbox。
	inline constexpr size_t kContactNavigationHistoryCapacity = 2048;
	struct ContactNavigationEvent
	{
		ContactHandle handle;
		ContactSnapshot snapshot;
		uint64_t ordinal = 0, downWatermark = 0;
	};
	struct ContactNavigationHistoryStatus
	{
		uint64_t epoch = 1, published = 0, dropped = 0;
		size_t pending = 0;
	};

	// 仅供无窗口测试：在 route 真正进入 Closing 后由测试线程显式放行。
	struct ContactClosePauseForTesting
	{
		std::atomic<bool> entered = false;
		std::atomic<bool> resume = false;
	};

#if defined(DRAW3_CONTACT_TESTING)
	// 测试拥有 callback/context；启用前准备，消费者 join 后才可销毁。
	struct CommandFallbackMissHookForTesting
	{
		void* context = nullptr;
		void (*callback)(void* context) noexcept = nullptr;
	};
#endif

	// 只读输入诊断；仅在显式启用后累计热路径计数。
	struct ContactInputDiagnosticsSnapshot
	{
		uint64_t downPublished = 0;
		uint64_t downRejected = 0;
		uint64_t movePublished = 0;
		uint64_t moveContended = 0;
		uint64_t terminalPublished = 0;
		uint64_t recycled = 0;
		uint64_t controlWakes = 0;
		uint64_t controlWakeEnqueueFailures = 0;
		uint64_t controlWakeInlineRecoveries = 0;
		uint64_t activeWaits = 0;
		size_t slotCapacity = 0;
		size_t occupiedSlots = 0;
	};

	enum class ControlWakeKind : uint8_t
	{
		General,
		Command,
		Layer,
	};

	// 读取被拒收接触的光标位置：Live 已读到最新位置；Retry 本次写入争用；Ended 已终态或记录已复用。
	enum class ObservedContactRead : uint8_t
	{
		Live,
		Retry,
		Ended,
	};

	// 协调 RTS 生产者与唯一绘制消费者，并在完全空闲时提供内核等待。
	class ContactInputCoordinator
	{
	public:
		ContactInputCoordinator();
#if defined(DRAW3_TESTING)
		// 测试构建可精确注入 slot 数；正式运行始终使用系统容量策略。
		explicit ContactInputCoordinator(size_t slotCapacityForTesting);
#endif
		~ContactInputCoordinator();
		ContactInputCoordinator(const ContactInputCoordinator&) = delete;
		ContactInputCoordinator& operator=(const ContactInputCoordinator&) = delete;

		// 可靠发布不可变 Down，并把 handle 放入阻塞队列。
		bool PublishDown(uint32_t tabletContextId, uint32_t contactId,
			InputDeviceType deviceType, const ContactSnapshot& snapshot);
		// 覆盖最新 Move；写门闩争用时允许丢弃。
		bool PublishMove(uint32_t tabletContextId, uint32_t contactId,
			const ContactSnapshot& snapshot) noexcept;
		// 关闭生产路由并可靠发布不可逆 Up。
		bool PublishUp(uint32_t tabletContextId, uint32_t contactId,
			const ContactSnapshot& snapshot) noexcept;
		// 关闭生产路由并可靠发布不可逆 Cancelled。
		bool PublishCancelled(uint32_t tabletContextId, uint32_t contactId,
			const ContactSnapshot& snapshot) noexcept;

		// 读取 generation 匹配的跨字段一致快照。
		bool TryReadSnapshot(ContactHandle handle, ContactSnapshot& snapshot) const noexcept;
		// Down 已出队后由绘制线程认领；Closing/ConsumerOwned 仍保留不可变 Down 与终态。
		void MarkRouted(ContactHandle handle, bool preserveTrajectory) noexcept;
		// 只读导航环的独立游标，不消费平移记录；缺口由控件取消手势。
		bool ReadRoutedTrajectory(ContactHandle handle, uint64_t& ordinal, std::vector<ContactNavigationEvent>& events,
			uint64_t beforeOrdinal) const;
		bool ReadMoveBeforeTerminal(ContactHandle handle, ContactSnapshot& snapshot) const noexcept;
		bool RoutedCancelPrecedesTerminal(ContactHandle handle) const noexcept;
		// 多屏 5：只推进 target 窗口（ContactSnapshot::target）的取消代次；主窗口消息用默认 0。
		void RequestRoutedCancel(bool mouseOnly = false, uint32_t target = 0) noexcept;
		// 主窗口（序号 0）的非鼠标取消代次。
		uint64_t RoutedCancelEpoch() const noexcept;
		// 仅取 Down 已被唯一消费者出队的连续前缀，不能越过尚未登记的拓扑。
		ContactNavigationHistoryStatus DrainNavigationHistory(std::vector<ContactNavigationEvent>& events);
		ContactNavigationHistoryStatus NavigationHistoryStatus() const noexcept;
		// 绘制线程归还已完成 slot；若 producer 仍在 Closing，则交出 handle 由其终态回收。
		void Recycle(ContactHandle handle) noexcept;
		// 被拒收或收尾的 contact 保留物理 route 到终态；Closing 竞态由 producer 延后回收。
		void DiscardUntilTerminal(ContactHandle handle) noexcept;
		// 在 DiscardUntilTerminal 之后调用：该接触的后续 Move 仍更新位置（不进入墨迹）并发节拍唤醒，
		// 供绘制线程按画布帧率显示拒收光标。旧 handle 调用是安全的空操作。
		void ObserveDiscardedContactCursor(ContactHandle handle) noexcept;
		ObservedContactRead TryReadObservedContact(ContactHandle handle, ContactSnapshot& snapshot) const noexcept;
		void SetAdmissionBlocked(bool blocked) noexcept;
		// 换窗独立关闸；仅此门直接拒绝新 Down，旧接触继续按原路到终态。
		void SetTargetAdmissionBlocked(bool blocked) noexcept;
		bool TargetAdmissionBlocked() const noexcept;
		bool DrainRetiringTargetContacts(int64_t qpc) noexcept;
		// 快捷键租约独立拥有一位门禁，释放不能打开 PPT/load/fatal 的基础门禁。
		void SetShortcutAdmissionBlocked(bool blocked) noexcept;
		// 绘制消费者致命停止后只能在真实停止的下一生命周期重置。
		void SetConsumerFatal() noexcept;
		bool ConsumerFatal() const noexcept;
		// 仅用于检测基础门变化；快捷键租约仍通过合并门阻止新输入。
		bool BaseAdmissionBlocked() const noexcept;
		bool AdmissionBlocked() const noexcept;
		uint64_t AdmissionRevision() const noexcept;
		bool ContactAdmitted(ContactHandle handle) const noexcept;
		bool HasQuarantinedContacts() const noexcept;
		// RTS 停止回调后取消仍由生产者持有的全部 contact。
		void CloseAllProducerContacts(int64_t qpc) noexcept;
		// 多屏 5：只取消指定窗口序号（ContactSnapshot::target）的生产者 contact；多个 RTS 实例各自停止时使用。
		void CloseProducerContactsForTarget(uint32_t target, int64_t qpc) noexcept;

		// 非空指针表示 Down，空指针表示合并的 ControlWake。
		bool TryDequeue(ContactRecord*& record) noexcept;
		void WaitDequeue(ContactRecord*& record) noexcept;
		// 仅供低优先级恢复任务让出预算；不消费也不承诺精确队列长度。
		bool HasPendingWork() const noexcept;
		// 窗口请求已经原子发布后，合并投递一次控制唤醒。
		bool PublishControlWake() noexcept;
		// 同 PublishControlWake，但不打断帧尾 WaitForFrameDeadline；接触中只需跟随帧率的光标刷新使用。
		bool PublishPacedWake() noexcept;
		bool PublishLayerWake(bool interruptFrame = true) noexcept;
		bool HasPendingDown() const noexcept;
		// Bridge 业务命令须先预约，再接受命令，最后发布独立的输入顺序屏障。
		bool TryReserveCommandWake() noexcept;
		void CancelReservedCommandWake() noexcept;
		void PublishReservedCommandWake() noexcept;
		// 单消费绘制线程在取出空记录后读取本次控制事件类别。
		ControlWakeKind LastDequeuedControlWakeKind() const noexcept;
		// 无窗口故障测试：只让下一次 control token 入队失败，默认关闭。
		void FailNextControlWakeEnqueueForTesting() noexcept;
		void FailNextCommandWakeEnqueueForTesting() noexcept;
#if defined(DRAW3_CONTACT_TESTING)
		// 仅测试构建：下一次 Command fallback 判空后、实体出队前调用一次。
		void SetNextCommandFallbackMissHookForTesting(
			CommandFallbackMissHookForTesting* hook) noexcept;
#endif
		void PauseNextCloseAfterRouteClosedForTesting(
			ContactClosePauseForTesting* pause) noexcept;
		// 消费 ControlWake 后先清 pending，再复查全部窗口请求。
		void AcknowledgeControlWake() noexcept;
		// 仅在上一代生产者和绘制线程均停止后调用，清除旧代际排队事件。
		void ResetForNextRun() noexcept;
		// 唯一消费者在休眠前订阅一次成功 Move；arm 后必须复查已消费 sequence。
		void ArmIdleMoveWake() noexcept;
		void DisarmIdleMoveWake() noexcept;
		// 捕获活动等待使用的单调 wake generation。
		uint64_t CaptureWakeGeneration() const noexcept;
		// 等待 generation 变化或帧预算到期；返回 true 表示被输入/控制请求打断。
		bool WaitForWake(uint64_t observedGeneration, double timeoutMilliseconds) noexcept;
		// 普通 Move 保持锁帧；Down/终态/控制请求提前返回，供消费者及时停止/切换导航。
		// 到期返回 true，输入或控制事件打断时返回 false。
		bool WaitForFrameDeadline(double timeoutMilliseconds) noexcept;
		// 指标会话显式启用/关闭输入计数。
		void EnableDiagnostics(bool enabled) noexcept;
		ContactInputDiagnosticsSnapshot DiagnosticsSnapshot() const noexcept;

	private:
		std::unique_ptr<ContactInputCoordinatorImpl> impl_;
	};
}

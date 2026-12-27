module;

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "Draw3.HiddenWindowTest.h"
#include "Draw3.Performance.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <limits>
#include <memory>
#include <mutex>
#include <vector>
#include <windows.h>
#include <concurrentqueue/moodycamel/blockingconcurrentqueue.h>

module Inkeys.Drawing.Draw3.contact_input;

namespace Inkeys::Drawing::Draw3
{
	bool LiveTaperOptions::Allows(InputDeviceType device) const noexcept
	{
		if (!enabled) return false;
		switch (device)
		{
		case InputDeviceType::MouseLeft:
		case InputDeviceType::MouseRight: return mouse;
		case InputDeviceType::Touch: return touch;
		case InputDeviceType::Pen: return pen; // 倒置笔沿用同一个设备项。
		default: return false;
		}
	}

	namespace
	{
		constexpr size_t kContactSlotsPerBlock = 32;
		constexpr size_t kMaximumContactSlotCapacity = 4096;
		constexpr size_t kMinimumIngressQueueCapacity = 256;
		constexpr size_t kExplicitProducerCount = 1;
		constexpr uint32_t kCommandWakeCapacity = 258;
		constexpr uint64_t kMaxProducerGeneration = (~uint64_t{ 0 }) >> 3;
		constexpr uint32_t kAllSlotsFree = 0xFFFFFFFFu;

		static_assert(sizeof(ContactRecord*) == sizeof(uintptr_t),
			"ingress payload 必须保持原生指针宽度");
		static_assert(std::atomic<uint32_t>::is_always_lock_free,
			"contact 位图要求 32 位原子始终无锁");

		enum class ProducerState : uint32_t
		{
			Free,
			Initializing,
			Producing,
			Closing,
			ConsumerOwned,
			Quarantined,
			ClosingDiscarded,
			Routed
		};

		constexpr uint64_t kProducerStateMask = 0x7;

		uint64_t MakeProducerRoute(uint64_t generation, ProducerState state) noexcept
		{
			return (generation << 3) | static_cast<uint64_t>(state);
		}

		uint64_t RouteGeneration(uint64_t route) noexcept
		{
			return route >> 3;
		}

		ProducerState RouteState(uint64_t route) noexcept
		{
			return static_cast<ProducerState>(route & kProducerStateMask);
		}

		size_t RoundUpSlotCapacity(size_t requested) noexcept
		{
			// 外部测试参数和异常系统数据都不能触发 size_t 回绕或巨额预分配。
			requested = std::clamp(requested,
				kContactSlotsPerBlock, kMaximumContactSlotCapacity);
			return (requested + kContactSlotsPerBlock - 1) /
				kContactSlotsPerBlock * kContactSlotsPerBlock;
		}

		bool IsNavigationDevice(InputDeviceType device) noexcept
		{
			// Pen/倒置笔共用真实有序历史；是否漫游仍由唯一消费者的 Selection 准入决定。
			return device == InputDeviceType::Touch || device == InputDeviceType::MouseLeft || device == InputDeviceType::Pen;
		}

		bool HasFinitePosition(const ContactSnapshot& snapshot) noexcept
		{
			const double x = snapshot.position.x;
			const double y = snapshot.position.y;
			return std::isfinite(x) && std::isfinite(y) &&
				x >= static_cast<double>((std::numeric_limits<LONG>::min)()) &&
				x <= static_cast<double>((std::numeric_limits<LONG>::max)()) &&
				y >= static_cast<double>((std::numeric_limits<LONG>::min)()) &&
				y <= static_cast<double>((std::numeric_limits<LONG>::max)());
		}

		bool TryComputeQpcDeadline(int64_t nowQpc, int64_t qpcFrequency,
			double timeoutMilliseconds, int64_t& deadlineQpc) noexcept
		{
			if (nowQpc < 0 || qpcFrequency <= 0 ||
				!std::isfinite(timeoutMilliseconds) || timeoutMilliseconds <= 0.0)
				return false;
			const double timeoutTicks = timeoutMilliseconds *
				static_cast<double>(qpcFrequency) / 1000.0;
			const int64_t maximumDelta = (std::numeric_limits<int64_t>::max)() - nowQpc;
			if (!std::isfinite(timeoutTicks) || timeoutTicks <= 0.0 ||
				timeoutTicks >= static_cast<double>(maximumDelta)) return false;
			deadlineQpc = nowQpc + static_cast<int64_t>(timeoutTicks);
			return deadlineQpc > nowQpc;
		}

		DWORD SafeCoarseWaitMilliseconds(double milliseconds) noexcept
		{
			constexpr double kMaximumFiniteWait = static_cast<double>(INFINITE - 1u);
			return static_cast<DWORD>(std::min(milliseconds, kMaximumFiniteWait));
		}

		size_t ComputeDefaultSlotCapacity() noexcept
		{
			const int maximumTouches = std::max(0, GetSystemMetrics(SM_MAXIMUMTOUCHES));
			return RoundUpSlotCapacity(2u * (static_cast<size_t>(maximumTouches) + 2u));
		}

		struct LowPowerQueueTraits : moodycamel::ConcurrentQueueDefaultTraits
		{
			static constexpr int MAX_SEMA_SPINS = 0;
			static constexpr size_t INITIAL_IMPLICIT_PRODUCER_HASH_SIZE = 0;
		};

		using IngressQueue =
			moodycamel::BlockingConcurrentQueue<ContactRecord*, LowPowerQueueTraits>;
		using IngressProducerToken = IngressQueue::producer_token_t;
		ContactRecord* CommandWakeMarker() noexcept
		{
			return reinterpret_cast<ContactRecord*>(uintptr_t{ 1 });
		}

		struct CommandFallbackWake
		{
			uint64_t downTarget = 0;
			uint64_t ordinal = 0;
		};

		struct ContactBlock
		{
			std::array<ContactRecord, kContactSlotsPerBlock> records;
			std::atomic<uint32_t> freeMask = kAllSlotsFree;
			std::atomic<ContactBlock*> next = nullptr;
		};

		struct LocatedContact
		{
			ContactRecord* record = nullptr;
			uint64_t generation = 0;

			explicit operator bool() const noexcept { return record != nullptr; }
		};
	}

	struct ContactRecordAccess
	{
		static void MarkRouted(ContactRecord& record, uint64_t generation, bool preserveTrajectory) noexcept
		{
			if (preserveTrajectory) record.routedTrajectoryGeneration_.Store(generation);
			record.routedGeneration_.Store(generation);
		}
		static bool PreservesTrajectory(const ContactRecord& record, uint64_t generation) noexcept
		{ return record.routedTrajectoryGeneration_.Load() == generation; }
		static bool WasRouted(const ContactRecord& record, uint64_t generation) noexcept
		{ return record.routedGeneration_.Load() == generation; }
		static void PrepareTerminal(ContactRecord& record, uint64_t cancelEpoch) noexcept
		{
			ReadSnapshot(record, record.moveBeforeTerminal_);
			record.terminalRoutedCancelEpoch_ = cancelEpoch;
		}
		static uint64_t TerminalCancelEpoch(const ContactRecord& record) noexcept
		{ return record.terminalRoutedCancelEpoch_; }
		static const ContactSnapshot& LastMove(const ContactRecord& record) noexcept
		{ return record.moveBeforeTerminal_; }

		static uint64_t Route(const ContactRecord& record) noexcept
		{
			return record.producerRoute_.Load();
		}

		static ProducerState State(const ContactRecord& record) noexcept
		{
			return RouteState(record.producerRoute_.Load());
		}

		static bool TrySetExactState(ContactRecord& record, uint64_t generation,
			ProducerState expected, ProducerState desired) noexcept
		{
			uint64_t expectedRoute = MakeProducerRoute(generation, expected);
			return record.producerRoute_.CompareExchangeStrong(
				expectedRoute, MakeProducerRoute(generation, desired));
		}

		static void SetState(ContactRecord& record, ProducerState state) noexcept
		{
			const uint64_t route = record.producerRoute_.Load();
			record.producerRoute_.Store(MakeProducerRoute(RouteGeneration(route), state));
		}

		static void ResetStoppedRecord(ContactRecord& record) noexcept
		{
			// Host 已停止所有 producer/consumer；旧 generation 的排队指针不可进入下一次 Start。
			record.writerLatch_.clear(std::memory_order_relaxed);
			SetState(record, ProducerState::Free);
		}

		static void SetRoute(ContactRecord& record, uint64_t generation, ProducerState state) noexcept
		{
			record.producerRoute_.Store(MakeProducerRoute(generation, state));
		}

		static bool HasRoute(const ContactRecord& record, uint64_t generation,
			ProducerState state) noexcept
		{
			return record.producerRoute_.Load() == MakeProducerRoute(generation, state);
		}

		static void SetOwner(ContactRecord& record, ContactBlock* block, uint32_t bit) noexcept
		{
			record.ownerBlock_ = block;
			record.ownerBit_ = bit;
		}

		static ContactBlock* OwnerBlock(const ContactRecord& record) noexcept
		{
			return static_cast<ContactBlock*>(record.ownerBlock_);
		}

		static uint32_t OwnerBit(const ContactRecord& record) noexcept
		{
			return record.ownerBit_;
		}

		static void Initialize(ContactRecord& record, uint32_t tabletContextId, uint32_t contactId,
			InputDeviceType deviceType, ContactSnapshot snapshot, uint64_t generation) noexcept
		{
			record.tabletContextId_.Store(tabletContextId);
			record.contactId_.Store(contactId);
			record.deviceType_.Store(static_cast<uint32_t>(deviceType));
			snapshot.phase = ContactPhase::Down;
			snapshot.sequence = 2;
			record.downSnapshot_ = snapshot;
			// writerLatch_ 只能由实际持锁者释放，槽位跨 generation 复用时不能重置 ownership。
			record.x_.Store(snapshot.position.x);
			record.y_.Store(snapshot.position.y);
			record.pressure_.Store(snapshot.pressure);
			record.tilt_.Store(snapshot.tilt);
			record.orientation_.Store(snapshot.orientation);
			record.isInvertedCursor_.Store(snapshot.isInvertedCursor ? 1u : 0u);
			record.rawContactWidth_.Store(snapshot.rawContactSize.width);
			record.rawContactHeight_.Store(snapshot.rawContactSize.height);
			record.contactAreaUnits_.Store(static_cast<uint32_t>(snapshot.contactAreaUnits));
			record.contactAreaPath_.Store(static_cast<uint32_t>(snapshot.contactAreaPath));
			record.windowCancel_.Store(snapshot.windowCancel ? 1u : 0u);
			record.width_.Store(snapshot.contactSize.width);
			record.height_.Store(snapshot.contactSize.height);
			record.qpc_.Store(snapshot.qpc);
			record.phase_.Store(static_cast<uint32_t>(ContactPhase::Down));
			record.sequence_.Store(snapshot.sequence);
			SetRoute(record, generation, ProducerState::Initializing);
		}

		static void SetNavigationIdentity(ContactRecord& record, uint64_t epoch, uint64_t ordinal) noexcept
		{
			record.navigationEpoch_ = epoch;
			record.navigationSequence_ = ordinal;
		}

		static bool Matches(const ContactRecord& record, uint32_t tabletContextId, uint32_t contactId) noexcept
		{
			return record.tabletContextId_.Load() == tabletContextId &&
				record.contactId_.Load() == contactId;
		}

		static uint64_t CursorObservedGeneration(const ContactRecord& record) noexcept
		{
			return record.cursorObservedGeneration_.Load(std::memory_order_acquire);
		}

		static void SetCursorObservedGeneration(ContactRecord& record, uint64_t generation) noexcept
		{
			// 只前进不后退：迟到的旧 handle 不能覆盖已被观察的新一代记录。
			uint64_t current = record.cursorObservedGeneration_.Load(std::memory_order_acquire);
			while (current < generation &&
				!record.cursorObservedGeneration_.CompareExchangeStrong(current, generation,
					std::memory_order_acq_rel, std::memory_order_acquire)) {}
		}

		static uint64_t Generation(const ContactRecord& record) noexcept
		{
			return RouteGeneration(record.producerRoute_.Load());
		}

		static bool TryLockWriter(ContactRecord& record) noexcept
		{
			return !record.writerLatch_.test_and_set(std::memory_order_acquire);
		}

		static void LockWriter(ContactRecord& record) noexcept
		{
			while (record.writerLatch_.test_and_set(std::memory_order_acquire))
				YieldProcessor();
		}

		static void UnlockWriter(ContactRecord& record) noexcept
		{
			record.writerLatch_.clear(std::memory_order_release);
		}

		static void PublishSnapshot(ContactRecord& record, ContactSnapshot snapshot,
			PerformanceInputTrace* performanceTrace = nullptr, uint64_t generation = 0) noexcept
		{
			uint64_t sequence = record.sequence_.Load();
			if ((sequence & 1u) != 0) ++sequence;
			record.sequence_.Store(sequence + 1); // 奇数表示多字段正在更新。
			record.x_.Store(snapshot.position.x);
			record.y_.Store(snapshot.position.y);
			record.pressure_.Store(snapshot.pressure);
			record.tilt_.Store(snapshot.tilt);
			record.orientation_.Store(snapshot.orientation);
			record.isInvertedCursor_.Store(snapshot.isInvertedCursor ? 1u : 0u);
			record.rawContactWidth_.Store(snapshot.rawContactSize.width);
			record.rawContactHeight_.Store(snapshot.rawContactSize.height);
			record.contactAreaUnits_.Store(static_cast<uint32_t>(snapshot.contactAreaUnits));
			record.contactAreaPath_.Store(static_cast<uint32_t>(snapshot.contactAreaPath));
			record.windowCancel_.Store(snapshot.windowCancel ? 1u : 0u);
			record.width_.Store(snapshot.contactSize.width);
			record.height_.Store(snapshot.contactSize.height);
			record.qpc_.Store(snapshot.qpc);
			record.phase_.Store(static_cast<uint32_t>(snapshot.phase));
			// 持writer时锁存本次真实序号；消费者无需等待诊断，旁挂不回读可能被覆盖的快照。
			if (performanceTrace && performanceTrace->publication) performanceTrace->publication(performanceTrace,
				{ reinterpret_cast<uintptr_t>(&record), generation, sequence + 2 }, snapshot.qpc,
				record.downSnapshot_.admissionRevision, static_cast<uint32_t>(snapshot.phase), record.deviceType_.Load());
			record.sequence_.Store(sequence + 2); // 偶数一次性发布一致终态。
		}

		static bool ReadSnapshot(const ContactRecord& record, ContactSnapshot& snapshot) noexcept
		{
			for (int attempt = 0; attempt < 32; ++attempt)
			{
				const uint64_t sequenceBefore = record.sequence_.Load();
				if ((sequenceBefore & 1u) != 0)
				{
					YieldProcessor();
					continue;
				}

				ContactSnapshot candidate;
				// 来源在 Down 锁存；RTS 映射换代会关闭旧 contact，不在 Move 中拼接另一设备。
				candidate.source = record.downSnapshot_.source;
				candidate.admissionRevision = record.downSnapshot_.admissionRevision;
				candidate.routedCancelEpoch = record.downSnapshot_.routedCancelEpoch;
				candidate.position.x = record.x_.Load();
				candidate.position.y = record.y_.Load();
				candidate.pressure = record.pressure_.Load();
				candidate.tilt = record.tilt_.Load();
				candidate.orientation = record.orientation_.Load();
				candidate.isInvertedCursor = record.isInvertedCursor_.Load() != 0;
				candidate.rawContactSize={record.rawContactWidth_.Load(),record.rawContactHeight_.Load()};
				candidate.contactAreaUnits=static_cast<SpeedEraser::ContactAreaUnits>(record.contactAreaUnits_.Load());
				candidate.contactAreaPath = static_cast<SpeedEraser::ContactAreaPath>(record.contactAreaPath_.Load());
				candidate.windowCancel = record.windowCancel_.Load() != 0;
				candidate.contactSize.width = record.width_.Load();
				candidate.contactSize.height = record.height_.Load();
				candidate.qpc = record.qpc_.Load();
				candidate.phase = static_cast<ContactPhase>(record.phase_.Load());
				const uint64_t sequenceAfter = record.sequence_.Load();
				if (sequenceBefore == sequenceAfter && (sequenceAfter & 1u) == 0)
				{
					candidate.sequence = sequenceAfter;
					snapshot = candidate;
					return true;
				}
			}
			return false;
		}
	};

	struct ContactInputCoordinatorImpl
	{
		explicit ContactInputCoordinatorImpl(size_t requestedSlotCapacity)
			: slotCapacity(RoundUpSlotCapacity(requestedSlotCapacity)),
			queueCapacity(std::max(kMinimumIngressQueueCapacity, slotCapacity + 1)),
			queue(queueCapacity, kExplicitProducerCount, 0),
			ingressProducerToken(queue)
		{
			const size_t blockCount = slotCapacity / kContactSlotsPerBlock;
			blocks.reserve(blockCount);
			ContactBlock* previousBlock = nullptr;
			for (size_t blockIndex = 0; blockIndex < blockCount; ++blockIndex)
			{
				auto block = std::make_unique<ContactBlock>();
				ContactBlock* blockAddress = block.get();
				for (size_t slotIndex = 0; slotIndex < kContactSlotsPerBlock; ++slotIndex)
				{
					ContactRecordAccess::SetOwner(blockAddress->records[slotIndex], blockAddress,
						uint32_t{ 1 } << static_cast<uint32_t>(slotIndex));
				}
				if (previousBlock)
					previousBlock->next.store(blockAddress, std::memory_order_relaxed);
				else
					blockHead.store(blockAddress, std::memory_order_relaxed);
				previousBlock = blockAddress;
				blocks.push_back(std::move(block));
			}
			wakeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
			LARGE_INTEGER frequency = {};
			if (QueryPerformanceFrequency(&frequency)) qpcFrequency = frequency.QuadPart;
		}

		~ContactInputCoordinatorImpl()
		{
			if (wakeEvent) CloseHandle(wakeEvent);
		}

		void Count(std::atomic<uint64_t>& counter) noexcept
		{
			if (diagnosticsEnabled.load(std::memory_order_relaxed))
				counter.fetch_add(1, std::memory_order_relaxed);
		}

		// interruptFrame=false 只唤醒空闲等待（队列标记 + wakeGeneration），不让进行中的帧尾等待提前返回。
		bool PublishControlWake(bool interruptFrame = true) noexcept
		{
			bool expected = false;
			if (!controlWakePending.compare_exchange_strong(expected, true,
				std::memory_order_acq_rel, std::memory_order_acquire))
			{
				SignalWake(interruptFrame);
				return true;
			}
			LockIngressEnqueue();
			const bool enqueued =
				!failNextControlWakeEnqueueForTesting.exchange(false, std::memory_order_acq_rel) &&
				queue.try_enqueue(ingressProducerToken, nullptr);
			if (enqueued)
			{
				UnlockIngressEnqueue();
				Count(controlWakes);
				SignalWake(interruptFrame); // 入队完成后通知，避免空闲线程先醒后再次无限等待。
				return true;
			}
			// 失败时用已成功入队的 Down 水位做逻辑 marker，不能让后续新笔迹抢在 Clear 前。
			controlWakeDrainTarget.store(downEnqueuedCount.load(std::memory_order_relaxed),
				std::memory_order_relaxed);
			controlWakeFallbackPending.store(true, std::memory_order_release);
			UnlockIngressEnqueue();
			controlWakeEnqueueFailures.fetch_add(1, std::memory_order_relaxed);
			SignalWake(interruptFrame);
			return false;
		}

		bool TryReserveCommandWake() noexcept
		{
			uint32_t count = commandWakeReservations.load(std::memory_order_acquire);
			while (count < kCommandWakeCapacity)
			{
				if (commandWakeReservations.compare_exchange_weak(count, count + 1,
					std::memory_order_acq_rel, std::memory_order_acquire)) return true;
			}
			return false;
		}

		void PublishReservedCommandWake() noexcept
		{
			LockIngressEnqueue();
			const uint64_t ordinal = ++commandWakePublishedOrdinal;
			const bool enqueued =
				!failNextCommandWakeEnqueueForTesting.exchange(false, std::memory_order_acq_rel) &&
				queue.try_enqueue(ingressProducerToken, CommandWakeMarker());
			if (!enqueued)
			{
				const uint64_t write = commandFallbackWrite.load(std::memory_order_relaxed);
				const uint64_t read = commandFallbackRead.load(std::memory_order_acquire);
				// 每个 Bridge 命令先占预约；256 个普通槽加 final 小于固定 ring 容量。
				if (write - read >= kCommandWakeCapacity) std::terminate();
				commandFallbacks[write % kCommandWakeCapacity] = {
					downEnqueuedCount.load(std::memory_order_relaxed), ordinal };
				commandFallbackWrite.store(write + 1, std::memory_order_release);
			}
			UnlockIngressEnqueue();
			if (enqueued) Count(controlWakes);
			SignalWake();
		}

		bool TryTakeCommandWakeFallback(ContactRecord*& record) noexcept
		{
			const uint64_t read = commandFallbackRead.load(std::memory_order_relaxed);
			if (read == commandFallbackWrite.load(std::memory_order_acquire)) return false;
			const CommandFallbackWake& wake = commandFallbacks[read % kCommandWakeCapacity];
			if (wake.ordinal != commandWakeConsumedOrdinal + 1 ||
				downDequeuedCount.load(std::memory_order_acquire) < wake.downTarget) return false;
			commandFallbackRead.store(read + 1, std::memory_order_release);
			++commandWakeConsumedOrdinal;
			commandWakeReservations.fetch_sub(1, std::memory_order_acq_rel);
			lastDequeuedControlWakeKind = ControlWakeKind::Command;
			record = nullptr;
			return true;
		}

		bool TryTakeUnqueuedControlWake(ContactRecord*& record) noexcept
		{
			if (!controlWakeFallbackPending.exchange(false, std::memory_order_acq_rel)) return false;
			record = nullptr;
			lastDequeuedControlWakeKind = ControlWakeKind::General;
			controlWakeInlineRecoveries.fetch_add(1, std::memory_order_relaxed);
			return true;
		}

		bool PublishLayerWake(bool interruptFrame) noexcept
		{
			if (!layerWakePending.exchange(true, std::memory_order_acq_rel)) Count(controlWakes);
			SignalWake(interruptFrame);
			return true;
		}

		void SignalWake(bool interruptFrame = true) noexcept
		{
			if (interruptFrame) frameWakeGeneration.fetch_add(1, std::memory_order_release);
			wakeGeneration.fetch_add(1, std::memory_order_release);
			if (wakeEvent) SetEvent(wakeEvent);
		}

		void LockIngressEnqueue() noexcept
		{
			// 仅串行两个 try_enqueue；不在锁内处理样本、模型或业务回调。
			while (ingressEnqueueLatch.test_and_set(std::memory_order_acquire))
				YieldProcessor();
		}

		void UnlockIngressEnqueue() noexcept
		{
			ingressEnqueueLatch.clear(std::memory_order_release);
		}

		LocatedContact FindProducing(uint32_t tabletContextId, uint32_t contactId) const noexcept
		{
			for (ContactBlock* block = blockHead.load(std::memory_order_acquire); block;
				block = block->next.load(std::memory_order_acquire))
			{
				uint32_t occupied = ~block->freeMask.load(std::memory_order_acquire);
				while (occupied != 0)
				{
					const uint32_t slotIndex = static_cast<uint32_t>(std::countr_zero(occupied));
					occupied &= occupied - 1;
					ContactRecord& record = block->records[slotIndex];
					const uint64_t generation = ContactRecordAccess::Generation(record);
					if ((ContactRecordAccess::HasRoute(record, generation, ProducerState::Producing) ||
						ContactRecordAccess::HasRoute(record, generation, ProducerState::Routed) ||
						ContactRecordAccess::HasRoute(record, generation, ProducerState::Quarantined)) &&
						ContactRecordAccess::Matches(record, tabletContextId, contactId))
						return LocatedContact{ &record, generation };
				}
			}
			return {};
		}

		ContactRecord* AcquireFreeSlot() noexcept
		{
			for (ContactBlock* block = blockHead.load(std::memory_order_acquire); block;
				block = block->next.load(std::memory_order_acquire))
			{
				uint32_t available = block->freeMask.load(std::memory_order_acquire);
				while (available != 0)
				{
					const uint32_t slotIndex = static_cast<uint32_t>(std::countr_zero(available));
					const uint32_t bit = uint32_t{ 1 } << slotIndex;
					const uint32_t desired = available & ~bit;
					if (block->freeMask.compare_exchange_strong(available, desired,
						std::memory_order_acq_rel, std::memory_order_acquire))
					{
						ContactRecord& record = block->records[slotIndex];
						if (ContactRecordAccess::State(record) == ProducerState::Free)
							return &record;
						block->freeMask.fetch_or(bit, std::memory_order_release);
						break; // 位图与 route 不一致时拒绝该块，不能覆盖尚未清理的 record。
					}
				}
			}
			return nullptr;
		}

		void ReleaseSlot(ContactRecord& record) noexcept
		{
			ContactBlock* owner = ContactRecordAccess::OwnerBlock(record);
			const uint32_t bit = ContactRecordAccess::OwnerBit(record);
			if (owner && bit != 0) owner->freeMask.fetch_or(bit, std::memory_order_release);
		}

		// 调用方持 navigationMutex；固定环不在 producer 上分配内存或输出日志。
		void AppendNavigation(ContactRecord& record, uint64_t generation, ContactSnapshot snapshot) noexcept
		{
			if (!IsNavigationDevice(record.DeviceType())) return;
			if (navigationCount == navigationEvents.size())
			{
				navigationDropped += navigationCount;
				navigationBegin = navigationCount = 0;
				++navigationEpoch; // 缺口使整个旧手势失效，不能以残存点启动高速惯性。
			}
			ContactSnapshot latest;
			if (ContactRecordAccess::ReadSnapshot(record, latest)) snapshot.sequence = latest.sequence;
			navigationEvents[(navigationBegin + navigationCount++) % navigationEvents.size()] =
				{ { &record, generation }, snapshot, ++navigationPublished,
					downEnqueuedCount.load(std::memory_order_acquire) };
		}

		bool EnqueueDown(ContactRecord* record) noexcept
		{
			LockIngressEnqueue();
			const bool enqueued = queue.try_enqueue(ingressProducerToken, record);
			if (enqueued)
				downEnqueuedCount.fetch_add(1, std::memory_order_release);
			UnlockIngressEnqueue();
			return enqueued;
		}

		void AbortUnqueuedDown(ContactRecord& record, uint64_t generation) noexcept
		{
			for (;;)
			{
				if (ContactRecordAccess::TrySetExactState(record, generation,
					ProducerState::Producing, ProducerState::Closing))
				{
					// 先关 route 并等已进入的 Move 退出，最后才 release 归还位图。
					ContactRecordAccess::LockWriter(record);
					ContactRecordAccess::UnlockWriter(record);
					if (ContactRecordAccess::TrySetExactState(record, generation,
						ProducerState::Closing, ProducerState::Free))
						ReleaseSlot(record);
					return;
				}
				if (ContactRecordAccess::TrySetExactState(record, generation,
					ProducerState::ConsumerOwned, ProducerState::Free))
				{
					ReleaseSlot(record);
					return;
				}

				if (ContactRecordAccess::Generation(record) != generation ||
					ContactRecordAccess::State(record) == ProducerState::Free) return;
				YieldProcessor(); // 并发 Up/Disabled 已抢先关闭时，等待其发布不可逆终态。
			}
		}

		bool Close(ContactRecord& record, uint64_t expectedGeneration,
			uint32_t tabletContextId, uint32_t contactId,
			ContactSnapshot snapshot, ContactPhase phase, PerformanceInputTrace* performanceTrace = nullptr) noexcept
		{
			if (!ContactRecordAccess::Matches(record, tabletContextId, contactId)) return false;
			const auto terminalCancelEpoch = RoutedCancelEpoch(record.DeviceType());
			bool quarantined = false;
			if (!ContactRecordAccess::TrySetExactState(record, expectedGeneration,
				ProducerState::Producing, ProducerState::Closing) &&
				!ContactRecordAccess::TrySetExactState(record, expectedGeneration, ProducerState::Routed, ProducerState::Closing))
			{
				quarantined = ContactRecordAccess::TrySetExactState(record, expectedGeneration,
					ProducerState::Quarantined, ProducerState::Closing);
				if (!quarantined) return false;
			}
			// 测试 hook 仅在 Closing CAS 成功后暂停；默认空指针不改变生产终态。
			ContactClosePauseForTesting* pause = closePauseForTesting.load(
				std::memory_order_acquire);
			if (pause && closePauseForTesting.compare_exchange_strong(pause, nullptr,
				std::memory_order_acq_rel, std::memory_order_acquire))
			{
				pause->entered.store(true, std::memory_order_release);
				while (!pause->resume.load(std::memory_order_acquire)) YieldProcessor();
			}
			ContactRecordAccess::LockWriter(record); // Up 先关路由，再等待正在发布的 Move 退出。
			const uint64_t routeAfterWriter = ContactRecordAccess::Route(record);
			const ProducerState stateAfterWriter = RouteState(routeAfterWriter);
			if (RouteGeneration(routeAfterWriter) != expectedGeneration ||
				(stateAfterWriter != ProducerState::Closing &&
					stateAfterWriter != ProducerState::ClosingDiscarded) ||
				!ContactRecordAccess::Matches(record, tabletContextId, contactId))
			{
				ContactRecordAccess::UnlockWriter(record);
				return false;
			}
			if (!HasFinitePosition(snapshot))
			{
				ContactSnapshot latest;
				if (!ContactRecordAccess::ReadSnapshot(record, latest) || !HasFinitePosition(latest))
				{
					// Down 已通过有限位置校验且在本 generation 内不可变；坏终态仍须闭合路由。
					latest = record.DownSnapshot();
					if (!HasFinitePosition(latest))
					{
						ContactRecordAccess::UnlockWriter(record);
						return false; // 内存本身损坏时不能把仍在写的槽伪装为空闲。
					}
				}
				const int64_t terminalQpc = snapshot.qpc;
				snapshot = latest; // 终态坏包仍要可靠闭合，并沿用最后一个有效位置。
				if (terminalQpc > 0) snapshot.qpc = terminalQpc;
			}
			ContactRecordAccess::PrepareTerminal(record, terminalCancelEpoch); // 即使 Up 先于消费 Down，仍可交付最后一个真实 Move。
			snapshot.phase = phase;
			ContactRecordAccess::PublishSnapshot(record, snapshot, performanceTrace, expectedGeneration);
			if (IsNavigationDevice(record.DeviceType()))
			{
				std::scoped_lock lock(navigationMutex);
				AppendNavigation(record, expectedGeneration, snapshot);
			}
			ContactRecordAccess::UnlockWriter(record);
			bool closed = ContactRecordAccess::TrySetExactState(record, expectedGeneration,
				ProducerState::Closing, quarantined ? ProducerState::Free : ProducerState::ConsumerOwned);
			bool producerRecycles = closed && quarantined;
			if (!closed)
			{
				// 消费者在 writer 完成前交出 handle；唯一 Close producer 承担最终释放。
				closed = ContactRecordAccess::TrySetExactState(record, expectedGeneration,
					ProducerState::ClosingDiscarded, ProducerState::Free);
				producerRecycles = closed;
			}
			if (closed)
			{
				if (producerRecycles)
				{
					if (quarantined)
						quarantinedContacts.fetch_sub(1, std::memory_order_acq_rel);
					ReleaseSlot(record);
					Count(recycled);
					(void)PublishControlWake(); // 无绘制帧时也需退休聚合 physical-contact 状态。
				}
				Count(terminalPublished);
				if (ContactRecordAccess::WasRouted(record, expectedGeneration)) (void)PublishLayerWake(true);
				SignalWake(); // 终态必须打断活动帧等待，不能多滞留一个 120 FPS 周期。
			}
			return closed;
		}

		size_t OccupiedSlotCount() const noexcept
		{
			size_t count = 0;
			for (ContactBlock* block = blockHead.load(std::memory_order_acquire); block;
				block = block->next.load(std::memory_order_acquire))
				count += static_cast<size_t>(std::popcount(
					~block->freeMask.load(std::memory_order_acquire)));
			return count;
		}

		mutable std::mutex navigationMutex;
		std::array<ContactNavigationEvent, kContactNavigationHistoryCapacity> navigationEvents{};
		size_t navigationBegin = 0, navigationCount = 0;
		uint64_t navigationEpoch = 1, navigationPublished = 0, navigationDropped = 0;
		std::atomic<uint64_t> frameWakeGeneration = 0;
		uint64_t frameWaitObservedGeneration = 0; // 只由绘制消费者访问。
		const size_t slotCapacity;
		const size_t queueCapacity;
		IngressQueue queue;
		IngressProducerToken ingressProducerToken;
		std::atomic_flag ingressEnqueueLatch = ATOMIC_FLAG_INIT;
		std::atomic<uint64_t> downEnqueuedCount = 0;
		std::atomic<uint64_t> downDequeuedCount = 0;
		std::atomic<uint32_t> commandWakeReservations = 0;
		uint64_t commandWakePublishedOrdinal = 0; // 单一 ingress enqueue 锁保护。
		uint64_t commandWakeConsumedOrdinal = 0; // 唯一绘制消费者拥有。
		ContactRecord* deferredIngressRecord = nullptr; // 唯一消费者保留，停止后才能重置。
		std::atomic<bool> deferredIngressPending = false;
		std::array<CommandFallbackWake, kCommandWakeCapacity> commandFallbacks{};
		std::atomic<uint64_t> commandFallbackWrite = 0;
		std::atomic<uint64_t> commandFallbackRead = 0;
		ControlWakeKind lastDequeuedControlWakeKind = ControlWakeKind::General;
		std::atomic<bool> controlWakePending = false;
		std::atomic<bool> layerWakePending = false;
		std::atomic<bool> controlWakeFallbackPending = false;
		std::atomic<uint64_t> controlWakeDrainTarget = 0;
		std::atomic<bool> failNextControlWakeEnqueueForTesting = false;
		std::atomic<bool> failNextCommandWakeEnqueueForTesting = false;
		std::atomic<ContactClosePauseForTesting*> closePauseForTesting = nullptr;
#if INKEYS_TESTING
		std::atomic<CommandFallbackMissHookForTesting*> commandFallbackMissHookForTesting = nullptr;
#endif
		std::atomic<ContactBlock*> blockHead = nullptr;
		std::vector<std::unique_ptr<ContactBlock>> blocks;
		HANDLE wakeEvent = nullptr;
		int64_t qpcFrequency = 0;
		std::atomic<uint64_t> wakeGeneration = 0;
		std::atomic<bool> idleMoveWakeArmed = false;
		std::atomic<uint64_t> admissionRevision = 0;
		// 白板根窗口失去鼠标捕获时，其余同时按住的笔和触摸仍有各自的 owner。
		std::atomic<uint64_t> routedCancelEpoch = 0, mouseCancelEpoch = 0;
		uint64_t RoutedCancelEpoch(InputDeviceType device) const noexcept
		{
			return (device == InputDeviceType::MouseLeft || device == InputDeviceType::MouseRight
				? mouseCancelEpoch : routedCancelEpoch).load(std::memory_order_acquire);
		}
		uint64_t nextContactGeneration = 0; // navigationMutex 内递增，使跨槽复用的物理 ID 也有唯一代次。
		std::atomic_bool targetAdmissionBlocked = false;
		void* admissionDiagnosticContext = nullptr;
		ContactInputCoordinator::AdmissionDiagnosticSink admissionDiagnosticSink = nullptr;
		std::mutex admissionGateMutex; // 仅基础门查询和低频 setter 使用；输入 producer 仍只读原子 revision。
		bool baseAdmissionBlocked = false, shortcutAdmissionBlocked = false, consumerFatal = false;
		// 只在 admissionGateMutex 内调用，来源改变但合并门仍关闭时也要留证。
		void RecordAdmission(uint32_t source, bool requested, uint64_t previous) noexcept
		{
			if (admissionDiagnosticSink) admissionDiagnosticSink(admissionDiagnosticContext, source, requested,
				previous, admissionRevision.load(std::memory_order_acquire), baseAdmissionBlocked, shortcutAdmissionBlocked, consumerFatal);
		}
		std::atomic<size_t> quarantinedContacts = 0;
		std::atomic<bool> diagnosticsEnabled = false;
		std::atomic<uint64_t> downPublished = 0;
		std::atomic<uint64_t> downRejected = 0;
		std::atomic<uint64_t> movePublished = 0;
		std::atomic<uint64_t> moveContended = 0;
		std::atomic<uint64_t> terminalPublished = 0;
		std::atomic<uint64_t> recycled = 0;
		std::atomic<uint64_t> controlWakes = 0;
		std::atomic<uint64_t> controlWakeEnqueueFailures = 0;
		std::atomic<uint64_t> controlWakeInlineRecoveries = 0;
		std::atomic<uint64_t> activeWaits = 0;
	};

	uint32_t ContactRecord::TabletContextId() const noexcept
	{
		return tabletContextId_.Load();
	}

	uint32_t ContactRecord::ContactId() const noexcept
	{
		return contactId_.Load();
	}

	InputDeviceType ContactRecord::DeviceType() const noexcept
	{
		return static_cast<InputDeviceType>(deviceType_.Load());
	}

	const ContactSnapshot& ContactRecord::DownSnapshot() const noexcept
	{
		return downSnapshot_;
	}

	uint64_t ContactRecord::Generation() const noexcept
	{
		return ContactRecordAccess::Generation(*this);
	}

	uint64_t ContactRecord::NavigationEpoch() const noexcept { return navigationEpoch_; }
	uint64_t ContactRecord::NavigationSequence() const noexcept { return navigationSequence_; }

	ContactInputCoordinator::ContactInputCoordinator()
		: impl_(std::make_unique<ContactInputCoordinatorImpl>(ComputeDefaultSlotCapacity()))
	{
	}

#if defined(DRAW3_TESTING)
	ContactInputCoordinator::ContactInputCoordinator(size_t slotCapacityForTesting)
		: impl_(std::make_unique<ContactInputCoordinatorImpl>(slotCapacityForTesting))
	{
	}
#endif

	ContactInputCoordinator::~ContactInputCoordinator() = default;

	bool ContactInputCoordinator::PublishDown(uint32_t tabletContextId, uint32_t contactId,
		InputDeviceType deviceType, const ContactSnapshot& snapshot, PerformanceInputTrace* performanceTrace)
	{
		if (TargetAdmissionBlocked() || !HasFinitePosition(snapshot))
		{
			if (auto* injection = whiteboardContactInjection) injection->Note("down-target-blocked-or-invalid-position");
			impl_->Count(impl_->downRejected);
			return false;
		}
		ContactRecord* record = impl_->AcquireFreeSlot();
		if (!record)
		{
			if (auto* injection = whiteboardContactInjection) injection->Note("down-no-free-slot");
			impl_->Count(impl_->downRejected);
			return false;
		}

		uint64_t generation;
		ContactSnapshot admitted = snapshot;
		admitted.routedCancelEpoch = impl_->RoutedCancelEpoch(deviceType);
		admitted.admissionRevision = impl_->admissionRevision.load(std::memory_order_acquire);
		{
			// Down 从公开 Producing 到导航事件发布共用一个截面；Move/Up 不能抢在 Down 前面。
			// 此处不持 record writer；锁序为 navigation -> ingress，Move/Up 为 writer -> navigation。
			std::scoped_lock lock(impl_->navigationMutex);
			if (impl_->targetAdmissionBlocked.load(std::memory_order_acquire))
			{
				if (auto* injection = whiteboardContactInjection) injection->Note("down-target-blocked");
				impl_->ReleaseSlot(*record);
				impl_->Count(impl_->downRejected);
				return false;
			}
			generation = impl_->nextContactGeneration = impl_->nextContactGeneration >= kMaxProducerGeneration
				? 1 : impl_->nextContactGeneration + 1;
			ContactRecordAccess::Initialize(
				*record, tabletContextId, contactId, deviceType, admitted, generation);
			// 满环先切 epoch，让这个新 Down 可以属于完整的新手势。
			if (IsNavigationDevice(deviceType) && impl_->navigationCount == impl_->navigationEvents.size())
			{
				impl_->navigationDropped += impl_->navigationCount;
				impl_->navigationBegin = impl_->navigationCount = 0;
				++impl_->navigationEpoch;
			}
			ContactRecordAccess::SetNavigationIdentity(*record, impl_->navigationEpoch, impl_->navigationPublished + 1);
			// 在导航锁内、公开 Producing 前锁存本次 Down 的身份，不能在入队后重读复用槽。
			if (performanceTrace && performanceTrace->publication) performanceTrace->publication(performanceTrace,
				{ reinterpret_cast<uintptr_t>(record), generation, record->DownSnapshot().sequence }, admitted.qpc,
				admitted.admissionRevision, static_cast<uint32_t>(ContactPhase::Down), static_cast<uint32_t>(deviceType));
			ContactRecordAccess::SetState(*record, ProducerState::Producing);
			if (auto* injection = whiteboardContactInjection)
			{
				std::scoped_lock traceLock(injection->probe->contactMutex);
				auto& trace = injection->probe->contacts[injection->source];
				trace.context = tabletContextId;
				trace.id = contactId;
				trace.generation = generation;
				trace.decision = "pending-routing";
			}
			if (impl_->EnqueueDown(record))
			{
				admitted.phase = ContactPhase::Down;
				impl_->AppendNavigation(*record, generation, admitted);
				impl_->Count(impl_->downPublished);
				impl_->SignalWake();
				return true;
			}
		}
		if (auto* injection = whiteboardContactInjection) injection->Note("down-enqueue-failed");
		impl_->AbortUnqueuedDown(*record, generation); // 入队失败也不能与已经进入的 Move/Up 争用复用。
		impl_->Count(impl_->downRejected);
		return false;
	}

	bool ContactInputCoordinator::PublishMove(uint32_t tabletContextId, uint32_t contactId,
		const ContactSnapshot& snapshot, PerformanceInputTrace* performanceTrace) noexcept
	{
		if (!HasFinitePosition(snapshot))
		{
			if (auto* injection = whiteboardContactInjection) injection->Note("move-invalid-position");
			return false;
		}
		const LocatedContact located = impl_->FindProducing(tabletContextId, contactId);
		if (!located || !ContactRecordAccess::TryLockWriter(*located.record))
		{
			impl_->Count(impl_->moveContended);
			if (auto* injection = whiteboardContactInjection)
				injection->Note(located ? "move-writer-busy" : "move-no-producer-route");
			if (located && IsNavigationDevice(located.record->DeviceType()))
			{
				std::scoped_lock lock(impl_->navigationMutex);
				if (ContactRecordAccess::HasRoute(*located.record, located.generation, ProducerState::Producing) ||
					ContactRecordAccess::PreservesTrajectory(*located.record, located.generation))
				{
					// 可检测的 producer 丢点不能继续使用缺口两侧估速；绘制仍保留旧的非阻塞丢 Move 合同。
					impl_->navigationDropped += impl_->navigationCount + 1;
					impl_->navigationBegin = impl_->navigationCount = 0;
					++impl_->navigationEpoch;
				}
			}
			return false;
		}
		const bool producing = ContactRecordAccess::HasRoute(
			*located.record, located.generation, ProducerState::Producing);
		const bool routed = ContactRecordAccess::HasRoute(*located.record, located.generation, ProducerState::Routed);
		// 拒收光标观察：Quarantined 且被同一 generation 标记时只更新位置，不进入导航历史和墨迹。
		const bool observedQuarantine = !producing &&
			ContactRecordAccess::HasRoute(*located.record, located.generation, ProducerState::Quarantined) &&
			ContactRecordAccess::CursorObservedGeneration(*located.record) == located.generation;
		if ((!producing && !routed && !observedQuarantine) ||
			!ContactRecordAccess::Matches(*located.record, tabletContextId, contactId))
		{
			ContactRecordAccess::UnlockWriter(*located.record);
			impl_->Count(impl_->moveContended);
			if (auto* injection = whiteboardContactInjection) injection->Note("move-route-closed-or-quarantined");
			return false;
		}
		ContactSnapshot moveSnapshot = snapshot;
		moveSnapshot.phase = ContactPhase::Move;
		ContactRecordAccess::PublishSnapshot(*located.record, moveSnapshot, performanceTrace, located.generation);
		if (routed)
		{
			if (ContactRecordAccess::PreservesTrajectory(*located.record, located.generation))
			{
				std::scoped_lock lock(impl_->navigationMutex);
				impl_->AppendNavigation(*located.record, located.generation, moveSnapshot);
			}
			ContactRecordAccess::UnlockWriter(*located.record);
			(void)PublishLayerWake(false);
			return true;
		}
		if (observedQuarantine)
		{
			ContactRecordAccess::UnlockWriter(*located.record);
			(void)PublishLayerWake(false); // 合并的节拍唤醒：空闲时刷新光标，不打断帧节拍。
			if (auto* injection = whiteboardContactInjection) injection->Note("move-quarantined-cursor-only");
			return false; // 对墨迹而言仍是被拒收的 Move。
		}
		if (IsNavigationDevice(located.record->DeviceType()))
		{
			std::scoped_lock lock(impl_->navigationMutex);
			impl_->AppendNavigation(*located.record, located.generation, moveSnapshot);
		}
		const auto finalRoute = ContactRecordAccess::Route(*located.record);
		ContactRecordAccess::UnlockWriter(*located.record);
		// 写入期间绘制线程可能已认领同一代接触。样本已发布，按已路由 Move 唤醒并回执成功。
		if (finalRoute == MakeProducerRoute(located.generation, ProducerState::Routed))
		{
			(void)PublishLayerWake(false);
			return true;
		}
		if (finalRoute != MakeProducerRoute(located.generation, ProducerState::Producing))
		{
			if (auto* injection = whiteboardContactInjection) injection->Note("move-route-retired-during-write");
			// 若认领后又遇到终态，仍唤醒消费者收尾，但不能按活动接触回执。
			if (ContactRecordAccess::WasRouted(*located.record, located.generation)) (void)PublishLayerWake(false);
			impl_->Count(impl_->moveContended);
			return false;
		}
		impl_->Count(impl_->movePublished);
		// 活动帧仍合并 Move；只有即将休眠的唯一消费者订阅一次通知。
		if (impl_->idleMoveWakeArmed.exchange(false, std::memory_order_acq_rel))
			impl_->SignalWake(false);
		return true;
	}

	bool ContactInputCoordinator::PublishUp(uint32_t tabletContextId, uint32_t contactId,
		const ContactSnapshot& snapshot, PerformanceInputTrace* performanceTrace) noexcept
	{
		const LocatedContact located = impl_->FindProducing(tabletContextId, contactId);
		const bool closed = located && impl_->Close(*located.record, located.generation,
			tabletContextId, contactId, snapshot, ContactPhase::Up, performanceTrace);
		if (!closed && whiteboardContactInjection)
			whiteboardContactInjection->Note(located ? "terminal-route-already-closing" : "terminal-no-producer-route");
		return closed;
	}

	bool ContactInputCoordinator::PublishCancelled(uint32_t tabletContextId, uint32_t contactId,
		const ContactSnapshot& snapshot, PerformanceInputTrace* performanceTrace) noexcept
	{
		const LocatedContact located = impl_->FindProducing(tabletContextId, contactId);
		const bool closed = located && impl_->Close(*located.record, located.generation,
			tabletContextId, contactId, snapshot, ContactPhase::Cancelled, performanceTrace);
		if (!closed && whiteboardContactInjection)
			whiteboardContactInjection->Note(located ? "terminal-route-already-closing" : "terminal-no-producer-route");
		return closed;
	}

	bool ContactInputCoordinator::TryReadSnapshot(ContactHandle handle, ContactSnapshot& snapshot) const noexcept
	{
		if (!handle.record) return false;
		const auto readable = [&](uint64_t route) noexcept
		{
			const ProducerState state = RouteState(route);
			return RouteGeneration(route) == handle.generation &&
				(state == ProducerState::Producing || state == ProducerState::Routed || state == ProducerState::Closing ||
					state == ProducerState::ConsumerOwned);
		};
		if (!readable(ContactRecordAccess::Route(*handle.record))) return false;
		ContactSnapshot candidate;
		if (!ContactRecordAccess::ReadSnapshot(*handle.record, candidate)) return false;
		// 单次 route 读取同时核代次和所有权，拒绝已交出 handle 的 ClosingDiscarded。
		const uint64_t routeAfter = ContactRecordAccess::Route(*handle.record);
		if (!readable(routeAfter)) return false;
		if ((candidate.phase == ContactPhase::Up || candidate.phase == ContactPhase::Cancelled) &&
			RouteState(routeAfter) != ProducerState::ConsumerOwned) return false;
		snapshot = candidate;
		return true;
	}

	void ContactInputCoordinator::MarkRouted(ContactHandle handle, bool preserveTrajectory) noexcept
	{
		ContactRecordAccess::MarkRouted(*handle.record, handle.generation, preserveTrajectory);
		ContactRecordAccess::TrySetExactState(*handle.record, handle.generation, ProducerState::Producing, ProducerState::Routed);
	}

	bool ContactInputCoordinator::ReadRoutedTrajectory(ContactHandle handle, uint64_t& ordinal,
		std::vector<ContactNavigationEvent>& events, uint64_t beforeOrdinal) const
	{
		// 普通墨迹与静态控件都不走此路径。容量预留在锁外，锁内只复制环内的真样本。
		events.reserve(events.size() + kContactNavigationHistoryCapacity);
		std::scoped_lock lock(impl_->navigationMutex);
		const auto published = impl_->navigationPublished;
		const auto capacity = impl_->navigationEvents.size();
		if (published - ordinal > capacity || handle.record->NavigationEpoch() != impl_->navigationEpoch) return false;
		const auto tail = (impl_->navigationBegin + impl_->navigationCount) % capacity;
		const auto downCount = impl_->downDequeuedCount.load(std::memory_order_acquire);
		for (auto next = ordinal + 1; next <= published && next < beforeOrdinal; ++next)
		{
			const auto distance = static_cast<size_t>(published - next + 1);
			const auto& event = impl_->navigationEvents[(tail + capacity - distance) % capacity];
			if (event.ordinal != next) return false;
			if (event.downWatermark > downCount) break; // 不越过仍排在入口队列中的下一次 Down。
			if (event.handle.record == handle.record && event.handle.generation == handle.generation)
			{
				const auto phase = event.snapshot.phase;
				if ((phase == ContactPhase::Up || phase == ContactPhase::Cancelled) &&
					!ContactRecordAccess::HasRoute(*handle.record, handle.generation, ProducerState::ConsumerOwned)) break;
				events.push_back(event);
			}
			ordinal = next;
		}
		return true;
	}

	bool ContactInputCoordinator::ReadMoveBeforeTerminal(ContactHandle handle, ContactSnapshot& snapshot) const noexcept
	{
		if (!ContactRecordAccess::HasRoute(*handle.record, handle.generation, ProducerState::ConsumerOwned)) return false;
		snapshot = ContactRecordAccess::LastMove(*handle.record);
		return snapshot.phase == ContactPhase::Move;
	}

	bool ContactInputCoordinator::RoutedCancelPrecedesTerminal(ContactHandle handle) const noexcept
	{
		const auto epoch = handle.record->DownSnapshot().routedCancelEpoch;
		if (epoch == impl_->RoutedCancelEpoch(handle.record->DeviceType())) return false;
		const auto route = ContactRecordAccess::Route(*handle.record);
		if (RouteState(route) == ProducerState::Closing) return false; // 待 writer 发布终态代次后裁决。
		if (RouteState(route) == ProducerState::ConsumerOwned)
			return epoch != ContactRecordAccess::TerminalCancelEpoch(*handle.record);
		return true;
	}

	void ContactInputCoordinator::RequestRoutedCancel(bool mouseOnly) noexcept
	{
		impl_->mouseCancelEpoch.fetch_add(1, std::memory_order_acq_rel);
		if (!mouseOnly) impl_->routedCancelEpoch.fetch_add(1, std::memory_order_acq_rel);
		(void)PublishControlWake();
	}


	uint64_t ContactInputCoordinator::RoutedCancelEpoch() const noexcept
	{ return impl_->routedCancelEpoch.load(std::memory_order_acquire); }

	ContactNavigationHistoryStatus ContactInputCoordinator::NavigationHistoryStatus() const noexcept
	{
		std::scoped_lock lock(impl_->navigationMutex);
		return { impl_->navigationEpoch, impl_->navigationPublished, impl_->navigationDropped, impl_->navigationCount };
	}

	ContactNavigationHistoryStatus ContactInputCoordinator::DrainNavigationHistory(std::vector<ContactNavigationEvent>& events)
	{
		events.clear();
		// 预留发生在锁外；producer 只等待有界复制，不等待分配或业务消费。
		events.reserve(kContactNavigationHistoryCapacity);
		std::scoped_lock lock(impl_->navigationMutex);
		const uint64_t downConsumed = impl_->downDequeuedCount.load(std::memory_order_acquire);
		while (impl_->navigationCount)
		{
			const auto& event = impl_->navigationEvents[impl_->navigationBegin];
			if (event.downWatermark > downConsumed) break;
			events.push_back(event);
			impl_->navigationBegin = (impl_->navigationBegin + 1) % impl_->navigationEvents.size();
			--impl_->navigationCount;
		}
		return { impl_->navigationEpoch, impl_->navigationPublished, impl_->navigationDropped, impl_->navigationCount };
	}

	void ContactInputCoordinator::Recycle(ContactHandle handle) noexcept
	{
		if (!handle.record) return;
		for (;;)
		{
			if (ContactRecordAccess::TrySetExactState(
				*handle.record, handle.generation, ProducerState::ConsumerOwned, ProducerState::Free))
			{
				impl_->ReleaseSlot(*handle.record); // route 先 Free，位图再以 release 允许下一代取得。
				impl_->Count(impl_->recycled);
				return;
			}
			const uint64_t route = ContactRecordAccess::Route(*handle.record);
			if (RouteGeneration(route) != handle.generation) return;
			if (RouteState(route) != ProducerState::Closing) return;
			// 终态正由唯一 producer 写入；消费者先交出 handle，不占住绘制线程。
			if (ContactRecordAccess::TrySetExactState(*handle.record, handle.generation,
				ProducerState::Closing, ProducerState::ClosingDiscarded)) return;
		}
	}

	void ContactInputCoordinator::DiscardUntilTerminal(ContactHandle handle) noexcept
	{
		if (!handle.record) return;
		for (;;)
		{
			// 先计数再交出 Producing 路由，保证抢先 Up 不会使计数下溢。
			impl_->quarantinedContacts.fetch_add(1, std::memory_order_acq_rel);
			if (ContactRecordAccess::TrySetExactState(*handle.record, handle.generation,
				ProducerState::Producing, ProducerState::Quarantined) || ContactRecordAccess::TrySetExactState(
				*handle.record, handle.generation, ProducerState::Routed, ProducerState::Quarantined)) return;
			impl_->quarantinedContacts.fetch_sub(1, std::memory_order_acq_rel);
			const uint64_t route = ContactRecordAccess::Route(*handle.record);
			if (RouteGeneration(route) != handle.generation) return;
			const ProducerState state = RouteState(route);
			if (state == ProducerState::Closing)
			{
				if (ContactRecordAccess::TrySetExactState(*handle.record, handle.generation,
					ProducerState::Closing, ProducerState::ClosingDiscarded)) return;
				continue; // 输给 Close 的终态 CAS 时改走 ConsumerOwned 回收。
			}
			if (state == ProducerState::ClosingDiscarded || state == ProducerState::Quarantined)
				return; // 重复 Discard 不重复计数或释放。
			if (state == ProducerState::ConsumerOwned) Recycle(handle);
			if (state != ProducerState::Producing && state != ProducerState::Routed) return;
		}
	}

	void ContactInputCoordinator::ObserveDiscardedContactCursor(ContactHandle handle) noexcept
	{
		if (!handle.record) return;
		// 只写入 handle 自身的 generation：记录若已终态并被新 Down 复用，代次不匹配，不影响新接触。
		ContactRecordAccess::SetCursorObservedGeneration(*handle.record, handle.generation);
	}

	ObservedContactRead ContactInputCoordinator::TryReadObservedContact(
		ContactHandle handle, ContactSnapshot& snapshot) const noexcept
	{
		if (!handle.record) return ObservedContactRead::Ended;
		const uint64_t route = ContactRecordAccess::Route(*handle.record);
		// 只有仍处于 Quarantined 的同代记录才是存活的拒收接触；Closing/Free/复用均视为结束。
		if (route != MakeProducerRoute(handle.generation, ProducerState::Quarantined))
			return ObservedContactRead::Ended;
		ContactSnapshot candidate;
		if (!ContactRecordAccess::ReadSnapshot(*handle.record, candidate) ||
			ContactRecordAccess::Route(*handle.record) != route) return ObservedContactRead::Retry;
		snapshot = candidate;
		return ObservedContactRead::Live;
	}

	void ContactInputCoordinator::SetAdmissionDiagnosticSink(void* context, AdmissionDiagnosticSink sink) noexcept
	{
		std::scoped_lock lock(impl_->admissionGateMutex);
		impl_->admissionDiagnosticContext = context;
		impl_->admissionDiagnosticSink = sink;
		if (sink)
		{
			const auto revision = AdmissionRevision();
			impl_->RecordAdmission(0, revision % 2 != 0, revision);
		}
	}

	void ContactInputCoordinator::SetAdmissionBlocked(bool blocked) noexcept
	{
		std::scoped_lock lock(impl_->admissionGateMutex);
		const bool changed = impl_->baseAdmissionBlocked != blocked;
		impl_->baseAdmissionBlocked = blocked;
		const uint64_t revision = impl_->admissionRevision.load(std::memory_order_acquire);
		if ((revision % 2 != 0) != (blocked || TargetAdmissionBlocked() || impl_->shortcutAdmissionBlocked || impl_->consumerFatal))
		{
			impl_->admissionRevision.store(revision + 1, std::memory_order_release);
			(void)PublishControlWake();
		}
		if (changed) impl_->RecordAdmission(1, blocked, revision);
	}

	void ContactInputCoordinator::SetTargetAdmissionBlocked(bool blocked) noexcept
	{
		// 与发布 Down 的截面互斥；返回后，排空不会漏掉已取槽但尚未入队的旧 Down。
		std::scoped_lock lock(impl_->admissionGateMutex, impl_->navigationMutex);
		const bool changed = impl_->admissionDiagnosticSink && TargetAdmissionBlocked() != blocked;
		impl_->targetAdmissionBlocked.store(blocked, std::memory_order_release);
		const auto revision = AdmissionRevision();
		if ((revision % 2 != 0) != (blocked || impl_->baseAdmissionBlocked ||
			impl_->shortcutAdmissionBlocked || impl_->consumerFatal))
		{
			impl_->admissionRevision.store(revision + 1, std::memory_order_release);
			(void)PublishControlWake();
		}
		if (changed) impl_->RecordAdmission(4, blocked, revision);
	}

	bool ContactInputCoordinator::TargetAdmissionBlocked() const noexcept
	{
		return impl_->targetAdmissionBlocked.load(std::memory_order_acquire);
	}

	bool ContactInputCoordinator::DrainRetiringTargetContacts(int64_t qpc) noexcept
	{
		if (!TargetAdmissionBlocked()) return false;
		CloseAllProducerContacts(qpc);
		// Closing 及尚未由绘制线程消费/回收的终态都算旧代，不能提前报告排空。
		return impl_->OccupiedSlotCount() == 0;
	}

	void ContactInputCoordinator::SetShortcutAdmissionBlocked(bool blocked) noexcept
	{
		std::scoped_lock lock(impl_->admissionGateMutex);
		const bool changed = impl_->shortcutAdmissionBlocked != blocked;
		impl_->shortcutAdmissionBlocked = blocked;
		const uint64_t revision = impl_->admissionRevision.load(std::memory_order_acquire);
		if ((revision % 2 != 0) != (blocked || TargetAdmissionBlocked() || impl_->baseAdmissionBlocked || impl_->consumerFatal))
		{
			impl_->admissionRevision.store(revision + 1, std::memory_order_release);
			(void)PublishControlWake();
		}
		if (changed) impl_->RecordAdmission(2, blocked, revision);
	}

	void ContactInputCoordinator::SetConsumerFatal() noexcept
	{
		std::scoped_lock lock(impl_->admissionGateMutex);
		const bool changed = !impl_->consumerFatal;
		impl_->consumerFatal = true;
		const auto revision = impl_->admissionRevision.load(std::memory_order_acquire);
		if ((revision & 1U) == 0)
		{
			impl_->admissionRevision.store(revision + 1, std::memory_order_release);
			(void)PublishControlWake();
		}
		if (changed) impl_->RecordAdmission(3, true, revision);
	}

	bool ContactInputCoordinator::ConsumerFatal() const noexcept
	{
		std::scoped_lock lock(impl_->admissionGateMutex);
		return impl_->consumerFatal;
	}

	bool ContactInputCoordinator::BaseAdmissionBlocked() const noexcept
	{
		std::scoped_lock lock(impl_->admissionGateMutex);
		return impl_->baseAdmissionBlocked;
	}

	bool ContactInputCoordinator::AdmissionBlocked() const noexcept
	{
		return AdmissionRevision() % 2 != 0;
	}

	uint64_t ContactInputCoordinator::AdmissionRevision() const noexcept
	{
		return impl_->admissionRevision.load(std::memory_order_acquire);
	}

	bool ContactInputCoordinator::ContactAdmitted(ContactHandle handle, uint64_t* observedRevision) const noexcept
	{
		const uint64_t revision = AdmissionRevision();
		if (observedRevision) *observedRevision = revision;
		return revision % 2 == 0 && handle.record &&
			!ContactRecordAccess::WasRouted(*handle.record, handle.generation) &&
			handle.record->Generation() == handle.generation &&
			handle.record->DownSnapshot().admissionRevision == revision;
	}

	bool ContactInputCoordinator::HasQuarantinedContacts() const noexcept
	{
		return impl_->quarantinedContacts.load(std::memory_order_acquire) != 0;
	}

	void ContactInputCoordinator::CloseAllProducerContacts(int64_t qpc) noexcept
	{
		for (ContactBlock* block = impl_->blockHead.load(std::memory_order_acquire); block;
			block = block->next.load(std::memory_order_acquire))
		{
			uint32_t occupied = ~block->freeMask.load(std::memory_order_acquire);
			while (occupied != 0)
			{
				const uint32_t slotIndex = static_cast<uint32_t>(std::countr_zero(occupied));
				occupied &= occupied - 1;
				ContactRecord& record = block->records[slotIndex];
				const uint64_t generation = ContactRecordAccess::Generation(record);
				while (ContactRecordAccess::HasRoute(record, generation, ProducerState::Producing) ||
					ContactRecordAccess::HasRoute(record, generation, ProducerState::Routed) ||
					ContactRecordAccess::HasRoute(record, generation, ProducerState::Quarantined))
				{
					ContactSnapshot snapshot;
					if (!ContactRecordAccess::ReadSnapshot(record, snapshot))
					{
						YieldProcessor();
						continue;
					}
					snapshot.qpc = qpc;
					impl_->Close(record, generation, record.TabletContextId(), record.ContactId(),
						snapshot, ContactPhase::Cancelled);
					break;
				}
			}
		}
	}

	bool ContactInputCoordinator::TryDequeue(ContactRecord*& record) noexcept
	{
		// Command 失败退路按自身发布序号及旧 Down 水位补齐，不会越过前一实体命令。
		if (impl_->TryTakeCommandWakeFallback(record)) return true;
#if INKEYS_TESTING
		// 原消费窗口的单次测试接缝，不改变 fallback 判定或实体 marker 行为。
		if (auto* hook = impl_->commandFallbackMissHookForTesting.exchange(
			nullptr, std::memory_order_acq_rel))
		{
			if (hook->callback) hook->callback(hook->context);
		}
#endif
		// 实体 marker 与 Down 共用 producer FIFO；General 失败退路等旧 Down 出队。
		auto fallbackReady = [this]() noexcept
			{
				return impl_->controlWakeFallbackPending.load(std::memory_order_acquire) &&
					impl_->downDequeuedCount.load(std::memory_order_acquire) >=
					impl_->controlWakeDrainTarget.load(std::memory_order_relaxed);
			};
		if (fallbackReady() && impl_->TryTakeUnqueuedControlWake(record)) return true;
		const bool deferred = impl_->deferredIngressPending.load(std::memory_order_relaxed);
		if (deferred || impl_->queue.try_dequeue(record))
		{
			if (deferred) record = impl_->deferredIngressRecord;
			ContactRecord* fallback = nullptr;
			// 实体出队的 acquire 已涵盖更早的 fallback 发布；复查后保留原事件，不能偷用其命令序号。
			if (impl_->TryTakeCommandWakeFallback(fallback))
			{
				impl_->deferredIngressRecord = record;
				impl_->deferredIngressPending.store(true, std::memory_order_release);
				record = fallback;
				return true;
			}
			if (deferred)
			{
				impl_->deferredIngressRecord = nullptr;
				impl_->deferredIngressPending.store(false, std::memory_order_release);
			}
			if (record == CommandWakeMarker())
			{
				record = nullptr;
				impl_->lastDequeuedControlWakeKind = ControlWakeKind::Command;
				++impl_->commandWakeConsumedOrdinal;
				impl_->commandWakeReservations.fetch_sub(1, std::memory_order_acq_rel);
			}
			else if (record)
				impl_->downDequeuedCount.fetch_add(1, std::memory_order_release);
			else impl_->lastDequeuedControlWakeKind = ControlWakeKind::General;
			return true;
		}
		if (fallbackReady() && impl_->TryTakeUnqueuedControlWake(record)) return true;
		// 层通知只表示最新外观待取，实体命令与 Down 仍按原队列顺序消费。
		if (!impl_->layerWakePending.exchange(false, std::memory_order_acq_rel)) return false;
		impl_->lastDequeuedControlWakeKind = ControlWakeKind::Layer;
		record = nullptr;
		return true;
	}

	void ContactInputCoordinator::WaitDequeue(ContactRecord*& record) noexcept
	{
		for (;;)
		{
			const uint64_t observedGeneration = CaptureWakeGeneration();
			if (TryDequeue(record)) return;
			if (impl_->wakeGeneration.load(std::memory_order_acquire) != observedGeneration)
				continue;
			// 控制 token 失败只发 event，不能再阻塞于 queue 自身的 semaphore。
			if (impl_->wakeEvent)
			{
				if (WaitForSingleObject(impl_->wakeEvent, INFINITE) != WAIT_FAILED)
					continue;
			}
			Sleep(10); // event 创建/等待失败时保留有限退路，避免无界自旋。
		}
	}

	bool ContactInputCoordinator::HasPendingWork() const noexcept
	{
		return impl_->layerWakePending.load(std::memory_order_acquire) ||
			impl_->deferredIngressPending.load(std::memory_order_acquire) ||
			impl_->commandFallbackRead.load(std::memory_order_acquire) !=
			impl_->commandFallbackWrite.load(std::memory_order_acquire) ||
			impl_->controlWakeFallbackPending.load(std::memory_order_acquire) ||
			impl_->queue.size_approx() != 0;
	}

	bool ContactInputCoordinator::PublishControlWake() noexcept
	{
		return impl_->PublishControlWake();
	}

	bool ContactInputCoordinator::PublishPacedWake() noexcept
	{
		return impl_->PublishControlWake(false);
	}

	bool ContactInputCoordinator::PublishLayerWake(bool interruptFrame) noexcept
	{
		return impl_->PublishLayerWake(interruptFrame);
	}

	bool ContactInputCoordinator::HasPendingDown() const noexcept
	{
		return impl_->downEnqueuedCount.load(std::memory_order_acquire) !=
			impl_->downDequeuedCount.load(std::memory_order_acquire);
	}

	bool ContactInputCoordinator::TryReserveCommandWake() noexcept
	{
		return impl_->TryReserveCommandWake();
	}

	void ContactInputCoordinator::CancelReservedCommandWake() noexcept
	{
		impl_->commandWakeReservations.fetch_sub(1, std::memory_order_acq_rel);
	}

	void ContactInputCoordinator::PublishReservedCommandWake() noexcept
	{
		impl_->PublishReservedCommandWake();
	}

	ControlWakeKind ContactInputCoordinator::LastDequeuedControlWakeKind() const noexcept
	{
		return impl_->lastDequeuedControlWakeKind;
	}

	void ContactInputCoordinator::FailNextControlWakeEnqueueForTesting() noexcept
	{
		impl_->failNextControlWakeEnqueueForTesting.store(true, std::memory_order_release);
	}

	void ContactInputCoordinator::FailNextCommandWakeEnqueueForTesting() noexcept
	{
		impl_->failNextCommandWakeEnqueueForTesting.store(true, std::memory_order_release);
	}

#if INKEYS_TESTING
	void ContactInputCoordinator::SetNextCommandFallbackMissHookForTesting(
		CommandFallbackMissHookForTesting* hook) noexcept
	{
		impl_->commandFallbackMissHookForTesting.store(hook, std::memory_order_release);
	}
#endif

	void ContactInputCoordinator::PauseNextCloseAfterRouteClosedForTesting(
		ContactClosePauseForTesting* pause) noexcept
	{
		impl_->closePauseForTesting.store(pause, std::memory_order_release);
	}

	void ContactInputCoordinator::AcknowledgeControlWake() noexcept
	{
		if (impl_->lastDequeuedControlWakeKind == ControlWakeKind::General)
			impl_->controlWakePending.store(false, std::memory_order_release);
	}

	void ContactInputCoordinator::ResetForNextRun() noexcept
	{
		// 仅由所有 producer 已静止且绘制线程已 join 后的 Host::Start 调用；不与 Closing writer 并发。
		{
			std::scoped_lock lock(impl_->admissionGateMutex);
			impl_->consumerFatal = false;
			impl_->targetAdmissionBlocked.store(false, std::memory_order_release);
			const auto revision = impl_->admissionRevision.load(std::memory_order_acquire);
			if ((revision & 1U) != 0 && !impl_->baseAdmissionBlocked && !impl_->shortcutAdmissionBlocked)
				impl_->admissionRevision.store(revision + 1, std::memory_order_release);
		}
		impl_->closePauseForTesting.store(nullptr, std::memory_order_relaxed);
		impl_->idleMoveWakeArmed.store(false, std::memory_order_relaxed);
#if INKEYS_TESTING
		impl_->commandFallbackMissHookForTesting.store(nullptr, std::memory_order_relaxed);
#endif
		impl_->navigationBegin = impl_->navigationCount = 0;
		++impl_->navigationEpoch;
		impl_->frameWaitObservedGeneration = impl_->frameWakeGeneration.load(std::memory_order_relaxed);
		impl_->deferredIngressRecord = nullptr;
		impl_->deferredIngressPending.store(false, std::memory_order_relaxed);
		ContactRecord* discarded = nullptr;
		while (impl_->queue.try_dequeue(discarded)) {}
		for (const auto& block : impl_->blocks)
		{
			for (ContactRecord& record : block->records)
				ContactRecordAccess::ResetStoppedRecord(record);
			block->freeMask.store(kAllSlotsFree, std::memory_order_release);
		}
		impl_->downEnqueuedCount.store(0, std::memory_order_relaxed);
		impl_->downDequeuedCount.store(0, std::memory_order_relaxed);
		impl_->commandWakeReservations.store(0, std::memory_order_relaxed);
		impl_->commandWakePublishedOrdinal = 0;
		impl_->commandWakeConsumedOrdinal = 0;
		impl_->commandFallbackWrite.store(0, std::memory_order_relaxed);
		impl_->commandFallbackRead.store(0, std::memory_order_relaxed);
		impl_->controlWakePending.store(false, std::memory_order_relaxed);
		impl_->controlWakeFallbackPending.store(false, std::memory_order_relaxed);
		impl_->layerWakePending.store(false, std::memory_order_relaxed);
		impl_->controlWakeDrainTarget.store(0, std::memory_order_relaxed);
		impl_->failNextControlWakeEnqueueForTesting.store(false, std::memory_order_relaxed);
		impl_->failNextCommandWakeEnqueueForTesting.store(false, std::memory_order_relaxed);
		impl_->quarantinedContacts.store(0, std::memory_order_relaxed);
		impl_->lastDequeuedControlWakeKind = ControlWakeKind::General;
		if (impl_->wakeEvent) ResetEvent(impl_->wakeEvent);
	}

	void ContactInputCoordinator::ArmIdleMoveWake() noexcept
	{
		(void)impl_->idleMoveWakeArmed.exchange(true, std::memory_order_acq_rel);
	}

	void ContactInputCoordinator::DisarmIdleMoveWake() noexcept
	{
		(void)impl_->idleMoveWakeArmed.exchange(false, std::memory_order_acq_rel);
	}

	uint64_t ContactInputCoordinator::CaptureWakeGeneration() const noexcept
	{
		return impl_->wakeGeneration.load(std::memory_order_acquire);
	}

	bool ContactInputCoordinator::WaitForWake(
		uint64_t observedGeneration, double timeoutMilliseconds) noexcept
	{
		impl_->Count(impl_->activeWaits);
		if (impl_->wakeGeneration.load(std::memory_order_acquire) != observedGeneration) return true;
		if (timeoutMilliseconds <= 0.0 || impl_->qpcFrequency <= 0) return false;

		LARGE_INTEGER now = {};
		QueryPerformanceCounter(&now);
		int64_t deadline = 0;
		if (!TryComputeQpcDeadline(
			now.QuadPart, impl_->qpcFrequency, timeoutMilliseconds, deadline)) return false;
		for (;;)
		{
			if (impl_->wakeGeneration.load(std::memory_order_acquire) != observedGeneration) return true;
			QueryPerformanceCounter(&now);
			const int64_t remainingTicks = deadline - now.QuadPart;
			if (remainingTicks <= 0) return false;
			const double remainingMilliseconds =
				static_cast<double>(remainingTicks) * 1000.0 / static_cast<double>(impl_->qpcFrequency);
			const double coarseWaitMilliseconds = std::floor(remainingMilliseconds - 1.25);
			if (impl_->wakeEvent && coarseWaitMilliseconds >= 1.0)
			{
				const DWORD coarseWait = SafeCoarseWaitMilliseconds(coarseWaitMilliseconds);
				const DWORD result = WaitForSingleObject(impl_->wakeEvent, coarseWait);
				if (result == WAIT_FAILED) return false;
			}
			else
			{
				YieldProcessor(); // 不再追加最短 1ms 内核等待，活动末段自旋吸收调度抖动；空闲仍完全阻塞。
			}
		}
	}

	bool ContactInputCoordinator::WaitForFrameDeadline(
		double timeoutMilliseconds) noexcept
	{
		impl_->Count(impl_->activeWaits);
		const uint64_t observed = impl_->frameWakeGeneration.load(std::memory_order_acquire);
		if (observed != impl_->frameWaitObservedGeneration)
		{
			impl_->frameWaitObservedGeneration = observed;
			return false; // 包含工作阶段到达的 Down/Up，不能只观察开始等待之后的唤醒。
		}
		if (timeoutMilliseconds <= 0.0) return true;
		if (impl_->qpcFrequency <= 0) return false;

		LARGE_INTEGER now = {};
		QueryPerformanceCounter(&now);
		int64_t deadline = 0;
		if (!TryComputeQpcDeadline(
			now.QuadPart, impl_->qpcFrequency, timeoutMilliseconds, deadline)) return false;
		for (;;)
		{
			const auto current = impl_->frameWakeGeneration.load(std::memory_order_acquire);
			if (current != observed)
			{
				impl_->frameWaitObservedGeneration = current;
				return false;
			}
			QueryPerformanceCounter(&now);
			const int64_t remainingTicks = deadline - now.QuadPart;
			if (remainingTicks <= 0) return true;
			const double remainingMilliseconds =
				static_cast<double>(remainingTicks) * 1000.0 / static_cast<double>(impl_->qpcFrequency);
			const double coarseWaitMilliseconds = std::floor(remainingMilliseconds - 1.25);
			if (impl_->wakeEvent && coarseWaitMilliseconds >= 1.0)
			{
				const DWORD coarseWait = SafeCoarseWaitMilliseconds(coarseWaitMilliseconds);
				if (WaitForSingleObject(impl_->wakeEvent, coarseWait) == WAIT_FAILED) return false;
			}
			else
			{
				YieldProcessor(); // 最后约 1.25ms 继续使用现有高精度等待策略。
			}
		}
	}

	void ContactInputCoordinator::EnableDiagnostics(bool enabled) noexcept
	{
		impl_->diagnosticsEnabled.store(enabled, std::memory_order_release);
	}

	ContactInputDiagnosticsSnapshot ContactInputCoordinator::DiagnosticsSnapshot() const noexcept
	{
		ContactInputDiagnosticsSnapshot snapshot;
		snapshot.downPublished = impl_->downPublished.load(std::memory_order_relaxed);
		snapshot.downRejected = impl_->downRejected.load(std::memory_order_relaxed);
		snapshot.movePublished = impl_->movePublished.load(std::memory_order_relaxed);
		snapshot.moveContended = impl_->moveContended.load(std::memory_order_relaxed);
		snapshot.terminalPublished = impl_->terminalPublished.load(std::memory_order_relaxed);
		snapshot.recycled = impl_->recycled.load(std::memory_order_relaxed);
		snapshot.controlWakes = impl_->controlWakes.load(std::memory_order_relaxed);
		snapshot.controlWakeEnqueueFailures =
			impl_->controlWakeEnqueueFailures.load(std::memory_order_relaxed);
		snapshot.controlWakeInlineRecoveries =
			impl_->controlWakeInlineRecoveries.load(std::memory_order_relaxed);
		snapshot.activeWaits = impl_->activeWaits.load(std::memory_order_relaxed);
		snapshot.slotCapacity = impl_->slotCapacity;
		snapshot.occupiedSlots = impl_->OccupiedSlotCount();
		return snapshot;
	}
}

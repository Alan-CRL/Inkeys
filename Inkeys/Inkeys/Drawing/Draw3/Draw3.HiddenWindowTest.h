#pragma once

#include <array>
#include <atomic>
#include <chrono>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <map>
#include <functional>
#include <vector>
#include <string>
#include <utility>

namespace Inkeys::Drawing::Draw3
{
	// 仅隐藏夹具借用；在绘制线程采样，等待方读取同一轮的层与路由状态。
	struct WhiteboardControlsTestProbe
	{
		struct ContactTrace
		{
			std::uint32_t context = 0, id = 0;
			std::uint64_t generation = 0;
			const char* decision = "awaiting-down";
			const char* owner = "none";
			const char* terminal = "none";
			const char* publishedTerminal = "none";
			const char* publication = "not-dispatched";
		};
		// 每个注入源仅保留最近一指；同号复用后，迟到的旧代次不能覆盖新记录。
		std::mutex contactMutex;
		std::map<WPARAM, ContactTrace> contacts;
		void ObserveContact(std::uint32_t context, std::uint32_t id, std::uint64_t generation,
			const char* decision, const char* owner = nullptr, const char* terminal = nullptr)
		{
			std::scoped_lock lock(contactMutex);
			for (auto& entry : contacts)
			{
				auto& contact = entry.second;
				if (contact.context != context || contact.id != id || contact.generation != generation) continue;
				contact.decision = decision;
				if (owner) contact.owner = owner;
				if (terminal) contact.terminal = terminal;
				break;
			}
		}
		std::atomic_bool captureAppearance{false};
		std::vector<std::uint32_t> firstAppearance, lastAppearance;
		bool captureStyleChange = false;
		std::uint64_t capturedHitVersion = 0, labelHitVersion = 0;
		std::vector<std::pair<std::wstring, RECT>> appearanceLabels;
		unsigned hoverSamples = 0, hoverTimerStarts = 0, hoverDeadlineWakes = 0, hoverSnapshots = 0;
		unsigned hoverIngress = 0, hoverFadeSnapshots = 0;
		std::uint64_t pointHitVersion = 0;
		POINT secondHoverPoint{-1,-1};
		bool secondHoverTagged = false;
		int lastHintTarget = 0;
		const char* hintLoss = "none";
		bool appearanceHintShown = false, appearanceDark = false, appearanceCompact = false;
		int appearanceBg = 0, appearanceFg = 0, appearanceTool = -1, appearanceMenu = 0;
		std::uint32_t appearancePanels = 0;
		SIZE appearanceClient{};
		double appearanceDpi = 1.0, appearanceUiScale = 1.0;
		std::array<RECT,2> appearancePageBodies{};
		// 调用方持有 mutex。实例或呈现目标撤下后，旧读回不能再和新命中配对。
		void ClearAppearanceSamples()
		{
			capturedHitVersion = labelHitVersion = pointHitVersion = 0;
			firstAppearance.clear();
			lastAppearance.clear();
			appearanceLabels.clear();
			if (appearanceHintShown) hintLoss = "other-withdrawn";
			appearanceHintShown = false;
		}

		std::mutex mutex;
		std::uint64_t registration = 0, target = 0, device = 0, hits = 0;
		std::atomic_int panelRequest{-1}, pageRequest{0};
		std::atomic_bool primeBarCapacity{false};
		SIZE barCapacity{};
		double barDeadline = 0, barAcceptedMs = 0;
		std::uint64_t barDamageRevision = 0;
		unsigned barRasters = 0;
		bool barClockActive = false;
		std::atomic_uint pageCalls{0};
		std::atomic_bool measure{false}, rejectNext{false}, loseDevice{false};
		std::uint64_t beforeReject = 0, afterReject = 0;
		unsigned batches = 0, rejectedBatch = 0;
		std::atomic_int retryOrderRequest{0};
		int retryOrder = 0;
		bool retrySurvivedSync = false;
		unsigned acceptedRetryBatch = 0;
		POINT consumedPosition{};
		std::uint64_t consumedSequence = 0;
		unsigned sliderState = 0;
		// 只在白板并发自检的测量窗口采样，读写沿用探针的互斥量。
		unsigned deferredAttempts = 0, normalBatches = 0, guaranteeBatches = 0, withdrawalBatches = 0;
		unsigned emptyBatches = 0, acceptedControls = 0, acceptedWithCanvas = 0;
		std::size_t estimatedTiles = 0, rasterTiles = 0;
		double longestDeferralMs = 0, previousControlsMs = 0, longestControlsMs = 0;
		unsigned canvasFrames = 0;
		double previousCanvasMs = 0, longestCanvasMs = 0, batchStartMs = 0;
		std::size_t batchSize = 0;
		std::array<unsigned, 5> rasterCosts{};
		unsigned freezes = 0, resumes = 0, retirements = 0, withdrawals = 0;
		std::uint64_t frozenContent = 0, retiredSurfaceBytes = 0;
		unsigned parkedCompositions = 0, visibleParkedCompositions = 0, staleVisibleCompositions = 0;
		std::size_t lastParkedTiles = 0;
		unsigned batchesAtResume = 0, firstResumedBatch = 0;
		RECT firstResumedPager{};
		bool firstResumedSleeping = false;
		bool frozen = false, sleeping = false, rightVisible = false, leftPagerSettled = false;
		std::size_t tileCount = 0, cursorTiles = 0;
		POINT testBarPoint{-1,-1}, testPagerPoint{-1,-1};
		std::array<POINT,15> barButtons{};
		std::array<POINT,10> pageButtons{};
		std::uint32_t displayedHitMask = 0, beforeWithdrawMask = 0, afterWithdrawMask = ~0u, beforeResumeMask = ~0u;
		SIZE client{};
		RECT body{}, barBounds{}, leftPager{}, obstacle{}, cursorBounds{};
	};
	// 仅自检白板窗口处理消息期间绑定，真实 Move／Leave 不能覆盖用于验证的唯一悬停样本。
	inline thread_local WhiteboardControlsTestProbe* isolatedHoverProbe = nullptr;
	// 仅在白板自检窗口同步处理注入消息期间绑定，生产者在实际判定分支写回结果。
	struct WhiteboardContactInjection
	{
		WhiteboardControlsTestProbe* probe;
		WPARAM source;
		void Note(const char* result) const
		{
			std::scoped_lock lock(probe->contactMutex);
			probe->contacts[source].publication = result;
		}
	};
	inline thread_local WhiteboardContactInjection* whiteboardContactInjection = nullptr;
	struct ShapeFocusTestProbe
	{
		std::mutex mutex;
		std::uint64_t candidate = 0, committed = 0, hitGeneration = 0;
		std::size_t candidateTiles = 0, committedTiles = 0, claimed = 0;
		bool sleeping = false, pending = false, deferred = false, idleAfterUlwFlush = false;
		double delayMs = 0.0;
		std::chrono::steady_clock::time_point sampledAt{};
		const char* route = "None";
		const char* provider = "None";
	};

	namespace Targets { struct EnvironmentTarget; }
	// 在已验证的后端窗口上驱动真实绘制循环。
	int RunHiddenCursorLayerFrameTest(const Targets::EnvironmentTarget& target, bool manual = false);
	// 独立白板目标隐藏首帧失败，产品 Host 执行回滚 A。
	bool ConsumeHostedWindowRequestForTest(const std::function<bool()>& invoke,
		bool& minimize, bool& presentation);
	int RunWhiteboardWindowRollbackATest() noexcept;
	// 两个真实呈现窗口：隐藏准备、可见交接及三种回滚。
	int RunEnvironmentRetargetTest() noexcept;
	// 隔离的无窗口双进程自检：子进程只在父自检创建的临时目录工作。
	inline constexpr unsigned long kDisabledRecoveryCrashTestExit = 77;
	bool RunStorageTestChild(const wchar_t* directory, const wchar_t* argument, DWORD expected);
	int RunWhiteboardReopenChildTest() noexcept;
	int RunDisabledRecoveryCrashTest() noexcept;
	int RunDisabledRecoveryCrashChildTest(bool crash) noexcept;
	// 仅创建不可见 Window Service HWND，返回值可直接作为进程退出码。
	int RunHiddenWindowIntegrationTest(bool eraserOnly = false) noexcept;
	// caller 先创建新私有绝对 root；仅真实不可见 ULW Host 生命周期小 smoke，不作性能结论。
	int RunHiddenWindowRuntimeMetricsSmoke(const wchar_t* privateOutputRoot) noexcept;
	// 不可见 ULW Host：图形编辑焦点层（L1 待落定）的生产接线与全部可注入失焦触发。
	int RunShapeFocusHiddenTest(bool routedInputOnly = false) noexcept;
	// 隐藏窗口：快捷键的撤销、重做在图形构造中必须回执；已作废的请求不改动图形编辑。
	int RunShortcutReceiptHiddenTest() noexcept;
	// 隐藏窗口：真实绘制线程上长按超过模型预算后续画、断触并接续，仍是同一笔。
	int RunIdleHoldReconnectHiddenTest() noexcept;
	// 仅不可见 HWND，比较真实 WARP 清屏、正式 Cursor 与关闭混合的像素读回。
	int RunRendererPixelTest() noexcept;
	// 同一不可见像素矩阵仅请求 Hardware FL11；明确不可用返回3，禁止WARP回退。
	int RunRendererHardwarePixelTest() noexcept;
	// 不创建 HWND，使用真实 WARP context 验证动态 SRV 上传的兼容映射。
	int RunRendererMapCompatibilityTest() noexcept;
	// 无 HWND WARP 故障注入，验证 L1 游标与重试资格。
	int RunRendererFailureCommitTest() noexcept;
	// 无 HWND WARP 故障注入，验证 Laser 双层烘干的失败事务与像素重试。
	int RunLaserRasterFailureTest() noexcept;
	// 真实隐藏 ULW/Host：辅助读回按需、owner 隐藏回执回收及重入完整帧。
	int RunAuxiliaryPresentationResourceLifecycleTest() noexcept;
	// 隐藏 ULW 夹具 + 录制后端：在真实绘制循环下录制 / 比对触觉命令轨迹（E0 基线）。
	// 环境变量 INKEYS_HAPTIC_TRACE_UPDATE=1 重写基线，INKEYS_HAPTIC_TRACE_ONLY=<ID> 只跑一个场景。
	int RunHapticTraceTest() noexcept;
}

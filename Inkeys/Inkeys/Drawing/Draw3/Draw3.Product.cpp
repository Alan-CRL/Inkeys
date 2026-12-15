#include "Draw3.DiagnosticOutput.h"
#include "Draw3.Product.h"
#include "Draw3.TouchpadNavigation.h"
#include "Draw3.HapticDiagnostics.h"

#include <dxgi.h>
#include <atomic>
#include <cstdio>
#include <exception>
#include <mutex>

import Inkeys.Other.Config;

namespace
{
	Inkeys::Drawing::Draw3::Host productHost;
	Inkeys::CanvasCacheDeviceInfo cacheDeviceInfo;
	std::once_flag cacheDeviceOnce;
	Inkeys::Drawing::Draw3::Bridge::CacheBudget ConfiguredCacheBudget()
	{
		const auto& cache = Inkeys::config.Storage.CanvasCache;
		const auto value = Inkeys::ResolveCanvasCacheBudget(static_cast<Inkeys::CanvasCacheTier>(cache.Tier.load()),
			{cache.CustomUndoMB.load(), cache.CustomCompositionMB.load()}, cacheDeviceInfo);
		return {value.undoBytes, value.undoMaxEntries, value.compositionBytes};
	}
	std::mutex productMutex;
	// SetWindowPos 会同步重入 Drawpad WndProc，调用闸门必须允许同一 owner 线程嵌套。
	std::recursive_mutex productCallMutex;
	std::atomic_bool productStopping = false;
	std::atomic<std::shared_ptr<const Inkeys::Drawing::Draw3::ShapeUiSnapshot>> shapeUiSnapshot;
	std::mutex shapeUiRefreshMutex;
	Inkeys::Drawing::Draw3::ShapeUiRefresh shapeUiRefresh = nullptr;
	void* shapeUiRefreshContext = nullptr;
}

namespace Inkeys::Drawing::Draw3
{
	std::shared_ptr<const ShapeUiSnapshot> ProductShapeUiSnapshot() noexcept
	{ return shapeUiSnapshot.load(std::memory_order_acquire); }
	void PublishShapeUiSnapshot(std::shared_ptr<const ShapeUiSnapshot> snapshot) noexcept
	{
		shapeUiSnapshot.store(std::move(snapshot), std::memory_order_release);
		std::scoped_lock lock(shapeUiRefreshMutex);
		if (shapeUiRefresh) shapeUiRefresh(shapeUiRefreshContext);
	}
	void SetShapeUiRefreshCallback(ShapeUiRefresh callback, void* context) noexcept
	{
		std::scoped_lock lock(shapeUiRefreshMutex);
		shapeUiRefresh = callback; shapeUiRefreshContext = context;
	}
	Bridge::CommandResult PublishShapeUiAction(const ShapeUiAction& action) noexcept
	{
		std::scoped_lock lock(productCallMutex);
		if (productStopping.load(std::memory_order_acquire) || !productHost.Running())
			return Bridge::CommandResult::NotRunning;
		return productHost.PublishShapeAction(action);
	}
	void RequestShapeEditorRefresh() noexcept
	{
		const auto snapshot = ProductShapeUiSnapshot();
		if (snapshot && (snapshot->object || snapshot->construction.active)) productHost.WakeShapeEditor();
	}

	void NotifyLayerDebugDisplayChanged() noexcept
	{
		productHost.WakeShapeEditor();
	}

	void RequestShapeEditorFocusLoss() noexcept
	{
		// 只发布当前快照身份的 CloseEditor；绘制线程按普通 Close 语义先关闭编辑框再落定。
		const auto snapshot = ProductShapeUiSnapshot();
		if (!snapshot || !snapshot->object) return;
		ShapeUiAction action;
		action.kind = ShapeUiActionKind::CloseEditor;
		action.identity = snapshot->identity;
		(void)PublishShapeUiAction(action);
	}

	Bridge::CommandResult RequestWhiteboardTheme(const WhiteboardTheme& theme,
		std::uint64_t generation, std::size_t page) noexcept
	{
		std::scoped_lock callLock(productCallMutex);
		if (productStopping.load(std::memory_order_acquire) || !productHost.Running())
			return Bridge::CommandResult::NotRunning;
		return productHost.PublishWhiteboardTheme(theme, generation, page);
	}

	CursorPresentation QueryProductCursorPresentation(bool mouseDragging) noexcept
	{
		return productHost.QueryCursorPresentation(mouseDragging);
	}

	const Bridge::EnvironmentSceneChannel& ProductSceneFacts() noexcept
	{
		return productHost.SceneFacts();
	}

	Host& ProductHost() noexcept { return productHost; }

	bool BeginEnvironmentSwitch(EnvironmentSwitchRequest request)
	{
		std::scoped_lock lock(productCallMutex);
		return !productStopping.load() && productHost.BeginEnvironmentSwitch(std::move(request));
	}
	bool ReplyEnvironmentSwitch(const EnvironmentSwitchStatus& expected, bool succeeded)
	{
		return productHost.ReplyEnvironmentSwitch(expected, succeeded);
	}
	bool UpdateEnvironmentPresentation(std::uint64_t id, std::shared_ptr<const Bridge::PresentationTarget> page)
	{
		return productHost.UpdateEnvironmentPresentation(id, std::move(page));
	}
	std::optional<EnvironmentTarget> TakeWhiteboardRecreationRequest() noexcept { return productHost.TakeWhiteboardRecreationRequest(); }
	EnvironmentSwitchStatus QueryEnvironmentSwitch() { return productHost.QueryEnvironmentSwitch(); }

	void ServiceInputOwnerRequests(std::chrono::milliseconds timeout, bool (*closing)())
	{
		// 停启内部会往窗口线程派消息，不跨 productCallMutex 等待。
		productHost.ServiceInputOwnerRequests(timeout, closing);
	}

	bool RegisterEnvironmentTarget(const EnvironmentTarget& target) noexcept
	{
		std::scoped_lock callLock(productCallMutex);
		return !productStopping.load(std::memory_order_acquire) && productHost.RegisterEnvironmentTarget(target);
	}

	bool SetSecondaryCanvasTargets(std::vector<SecondaryCanvasTarget> targets) noexcept
	{
		std::scoped_lock callLock(productCallMutex);
		return !productStopping.load(std::memory_order_acquire) && productHost.SetSecondaryCanvasTargets(std::move(targets));
	}

	std::uint64_t SecondaryCanvasTargetsPublishedRevision() noexcept
	{
		return productHost.SecondaryCanvasTargetsPublishedRevision();
	}

	std::uint64_t SecondaryCanvasTargetsAppliedRevision() noexcept
	{
		return productHost.SecondaryCanvasTargetsAppliedRevision();
	}

	void SetSecondaryCanvasPresentedCallback(std::function<void(HWND, std::uint64_t, bool)> callback) noexcept
	{
		// 不取 productCallMutex：清空可能发生在停止流程中，Host 内部锁已保证返回后无在途回调。
		productHost.SetSecondaryCanvasPresentedCallback(std::move(callback));
	}

	bool UnregisterEnvironmentTarget(const EnvironmentTarget& target) noexcept
	{
		std::scoped_lock callLock(productCallMutex);
		return !productStopping.load(std::memory_order_acquire) && productHost.UnregisterEnvironmentTarget(target);
	}

	bool StartProduct(const EnvironmentTarget& desktopTarget,
		HostStyleCallbacks callbacks, HostStartOptions options,
		HostRuntimeCallbacks runtimeCallbacks)
	{
		std::scoped_lock lock(productMutex);
		if (productStopping.load(std::memory_order_acquire)) return false;
		options.startupCacheBudget = [](IDXGIAdapter* adapter, bool warp, bool win7) {
			std::call_once(cacheDeviceOnce, [&] {
				cacheDeviceInfo.win7 = win7;
				MEMORYSTATUSEX memory{sizeof(memory)};
				if (GlobalMemoryStatusEx(&memory)) cacheDeviceInfo.physicalBytes = memory.ullTotalPhys;
				DXGI_ADAPTER_DESC desc{};
				if (adapter && SUCCEEDED(adapter->GetDesc(&desc)))
					cacheDeviceInfo.adapterBytes = static_cast<std::uint64_t>(desc.DedicatedVideoMemory) + desc.SharedSystemMemory;
				DEVMODEW mode{};
				mode.dmSize = sizeof(mode);
				if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode) && mode.dmPelsWidth && mode.dmPelsHeight)
					cacheDeviceInfo.primaryPixels = static_cast<std::uint64_t>(mode.dmPelsWidth) * mode.dmPelsHeight;
			});
			cacheDeviceInfo.warp = warp; // Host 重启时仍以本次实际使用的驱动为准。
			return ConfiguredCacheBudget();
		};
		options.requirePresentationUiReady = true;
		return productHost.Start(desktopTarget, callbacks, options,
			runtimeCallbacks);
	}

	void ApplyProductCacheBudget() noexcept
	{
		// 设置线程在三项草稿全部写回后发布，与启动时的设备采集互斥。
		std::scoped_lock lock(productMutex);
		if (!productStopping.load() && productHost.Running())
			productHost.PublishCacheBudget(ConfiguredCacheBudget());
	}

	std::pair<int, int> ResolveProductCacheBudgetMB(int tier) noexcept
	{
		// 设置线程每帧查询；Host 持锁时不等待，沿用上一次取到的设备信息，避免自动档在锁竞争的帧里回落到中档显示。
		// 只由设置渲染线程调用，静态缓存无需额外同步。
		static Inkeys::CanvasCacheDeviceInfo lastInfo;
		if (std::unique_lock lock(productMutex, std::try_to_lock); lock.owns_lock()) lastInfo = cacheDeviceInfo;
		const auto& info = lastInfo;
		const auto& cache = Inkeys::config.Storage.CanvasCache;
		const auto value = Inkeys::ResolveCanvasCacheBudget(static_cast<Inkeys::CanvasCacheTier>(tier),
			{cache.CustomUndoMB.load(), cache.CustomCompositionMB.load()}, info);
		constexpr std::uint64_t mib = 1024 * 1024;
		return {static_cast<int>(value.undoBytes / mib), static_cast<int>(value.compositionBytes / mib)};
	}

	void StopProduct() noexcept
	{
		{
			std::scoped_lock lock(productMutex);
			if (productStopping.exchange(true, std::memory_order_acq_rel)) return;
		}
		// 先阻止新调用并 drain 已进入 WndProc/bridge 的调用；锁不能跨越 Host::Stop，
		// 否则绘制线程在退出时回调 Window Service 可能与 owner thread 形成等待环。
		{
			std::scoped_lock callLock(productCallMutex);
		}
		productHost.Stop();
		PublishShapeUiSnapshot({});
		productStopping.store(false, std::memory_order_release);
	}

	void CancelInkRecoveryPrompts() noexcept
	{
		// 进程级 Host 始终存在，取消期间不等待产品启停锁。
		productHost.CancelInkRecoveryPrompts();
	}

	bool ProductRunning() noexcept
	{
		return !productStopping.load(std::memory_order_acquire) && productHost.Running();
	}

	bool RetryProductCanvasRecovery(const CanvasRecoveryState& expected,
		const std::function<bool()>& stillDesired) noexcept
	{
		if (productStopping.load(std::memory_order_acquire)) return false;
		std::scoped_lock callLock(productCallMutex);
		return !productStopping.load(std::memory_order_acquire) && (!stillDesired || stillDesired()) &&
			productHost.RetryCanvasRecovery(expected, stillDesired);
	}

	void InjectProductDebugFatal() noexcept
	{
		if (productStopping.load(std::memory_order_acquire)) return;
		productHost.InjectDebugFatalForTest();
	}

	Haptics::Context ProductHapticContext() noexcept
	{
		if (productStopping.load(std::memory_order_acquire)) return {};
		std::scoped_lock callLock(productCallMutex);
		return productStopping.load(std::memory_order_acquire) ? Haptics::Context{} : productHost.HapticContext();
	}

	bool PublishProductHapticClick(const Haptics::Click& source) noexcept
	{
		if (productStopping.load(std::memory_order_acquire)) { HapticDiagnostics::Log("product", "click=drop reason=stopping"); return false; }
		bool accepted = false;
		const bool diagnostic = HapticDiagnostics::Enabled();
		HostHapticClickDiagnostics diagnostics;
		{
			std::scoped_lock callLock(productCallMutex);
			accepted = !productStopping.load(std::memory_order_acquire) &&
				productHost.PublishHapticClick(source, diagnostic ? &diagnostics : nullptr);
		}
		// Host/Click mailbox 和产品生命周期锁均已退出，日志不能阻塞停止闸门。
		if (diagnostic && !accepted && diagnostics.rejection)
			HapticDiagnostics::Log("host_click", "reason=%s pointer=%u source_run=%llu source_revision=%llu host_run=%llu host_revision=%llu",
				diagnostics.rejection, source ? source->pointerId : 0,
				static_cast<unsigned long long>(source ? source->context.run : 0),
				static_cast<unsigned long long>(source ? source->context.canvas : 0),
				static_cast<unsigned long long>(diagnostics.context.run),
				static_cast<unsigned long long>(diagnostics.context.canvas));
		HapticDiagnostics::Log("product", "click=%s pointer=%u", accepted ? "published" : "dropped", source ? source->pointerId : 0);
		return accepted;
	}

	bool ProductFirstFrameReady() noexcept
	{
		return !productStopping.load(std::memory_order_acquire) &&
			productHost.FirstFrameReady();
	}

	HostRuntimeSnapshot ProductRuntimeSnapshot() noexcept
	{
		return productHost.RuntimeSnapshot();
	}

	bool WaitForProductContentRevision(std::uint64_t revision,
		std::uint32_t timeoutMilliseconds) noexcept
	{
		return productHost.WaitForContentRevision(revision, timeoutMilliseconds);
	}

	bool WaitForProductRuntimeRevision(std::uint64_t revision,
		std::uint32_t timeoutMilliseconds, bool waitWhileStopped) noexcept
	{
		return productHost.WaitForRuntimeRevision(revision, timeoutMilliseconds, waitWhileStopped);
	}

	void NotifyProductWorkspaceProgress() noexcept
	{
		// 固定 Host 生命周期内只唤醒观察者，不进入 productCallMutex 或改变准入事实。
		productHost.NotifyWorkspaceProgress();
	}

	LRESULT ForwardProductMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
	{
		// 内部 stop 只取消/释放捕获；不可被 productStopping 或 Running 闸门丢弃。
		// 不持 productCallMutex 跨 owner 完成等待，Stop 的外层已 drain 普通调用。
		if ((message == Detail::kMouseInputOwnerMessage && wParam == Detail::kMouseInputStop) ||
			Detail::IsTouchpadNavigationStopMessage(message,wParam))
			return productHost.ForwardMessage(window, message, wParam, lParam);
		if (productStopping.load(std::memory_order_acquire))
			return DefWindowProcW(window, message, wParam, lParam);
		// 先声明日志 scope：正常返回/异常时都先释放生命周期锁，再输出诊断。
		HapticDiagnostics::ProductMessageOutputScope diagnosticOutput;
		std::scoped_lock callLock(productCallMutex);
		if (productStopping.load(std::memory_order_acquire))
			return DefWindowProcW(window, message, wParam, lParam);
		return productHost.ForwardMessage(window, message, wParam, lParam);
	}

	void PublishProductState(const Bridge::ProductState& state) noexcept
	{
		if (productStopping.load(std::memory_order_acquire)) return;
		std::scoped_lock callLock(productCallMutex);
		if (productStopping.load(std::memory_order_acquire)) return;
		// 工具栏只覆盖绘制属性，页码和工作区由各自事务入口维护。
		Bridge::ProductState merged = productHost.ProductBridge().Snapshot();
		merged.tool = state.tool;
		merged.widthDip = state.widthDip;
		merged.penWidthContext = state.penWidthContext;
		merged.penWidthSelection = state.penWidthSelection;
		merged.penWidthFamily = state.penWidthFamily;
		merged.penWidthSelectionKnown = state.penWidthSelectionKnown;
		merged.colorRgba = state.colorRgba;
		// 图形构造与样式必须随绘制属性同代发布，不能遗留桥接中的旧工具参数。
		merged.shapeTool = state.shapeTool;
		merged.shapeStyle = state.shapeStyle;
		merged.whiteboardStyle = state.whiteboardStyle;
		merged.paintDevice = state.paintDevice;
		merged.eraserInputs = state.eraserInputs;
		merged.cursorSettings = state.cursorSettings;
		merged.selectionMode = state.selectionMode;
		merged.autoSaveEnabled = state.autoSaveEnabled;
		merged.crashRecoverInk = state.crashRecoverInk;
		merged.shapeCorrection = state.shapeCorrection;
		merged.lineStraightening = state.lineStraightening;
		merged.dwellCorrection = state.dwellCorrection;
		merged.recognitionPriority = state.recognitionPriority;
		productHost.PublishState(merged);
	}

	bool SetProductWorkspaceTransitionPending(std::uint64_t epoch, bool pending,
		std::uint64_t expectedHostGeneration) noexcept
	{
		if (productStopping.load(std::memory_order_acquire)) return false;
		std::scoped_lock callLock(productCallMutex);
		return !productStopping.load(std::memory_order_acquire) &&
			productHost.SetWorkspaceTransitionPending(epoch, pending, expectedHostGeneration);
	}

	void PublishProductWorkspace(Bridge::Workspace workspace,
		const std::function<bool()>& stillDesired) noexcept
	{
		if (productStopping.load(std::memory_order_acquire)) return;
		std::scoped_lock callLock(productCallMutex);
		// 与白板权威发布共用提交锁；旧采样不能在进入/离开后覆盖当前工作区。
		if (productStopping.load(std::memory_order_acquire) ||
			(stillDesired && !stillDesired())) return;
		if (productHost.ProductBridge().PublishWorkspace(workspace))
			productHost.PublishState(productHost.ProductBridge().Snapshot());
	}

	std::optional<std::uint64_t> PublishProductPresentationTarget(
		const Bridge::PresentationTarget& target,
		const std::function<bool()>& stillDesired) noexcept
	{
		if (productStopping.load(std::memory_order_acquire)) return std::nullopt;
		std::scoped_lock callLock(productCallMutex);
		if (productStopping.load(std::memory_order_acquire) ||
			!productHost.Running() || (stillDesired && !stillDesired())) return std::nullopt;
		bool changed = false;
		const auto revision = productHost.ProductBridge().PublishPresentationTarget(
			target, &changed);
		if (changed) productHost.PublishState(productHost.ProductBridge().Snapshot());
		return revision;
	}

	bool PublishProductPresentationUiReady(
		const Bridge::PresentationReadyIdentity& identity) noexcept
	{
		if (productStopping.load(std::memory_order_acquire)) return false;
		std::scoped_lock callLock(productCallMutex);
		return !productStopping.load(std::memory_order_acquire) &&
			productHost.PublishPresentationUiReady(identity);
	}

	bool SetProductPresentationInputSuspended(
		const Bridge::PresentationReadyIdentity& expected, bool suspended) noexcept
	{
		if (productStopping.load(std::memory_order_acquire)) return false;
		std::scoped_lock callLock(productCallMutex);
		return !productStopping.load(std::memory_order_acquire) &&
			productHost.SetPresentationInputSuspended(expected, suspended);
	}

	void ClearProductPresentationTarget(
		const std::function<bool()>& stillDesired) noexcept
	{
		if (productStopping.load(std::memory_order_acquire)) return;
		std::scoped_lock callLock(productCallMutex);
		if (productStopping.load(std::memory_order_acquire) ||
			(stillDesired && !stillDesired())) return;
		if (productHost.ProductBridge().ClearPresentationTarget())
			productHost.PublishState(productHost.ProductBridge().Snapshot());
	}

	bool PublishProductPage(std::uint32_t page) noexcept
	{
		if (productStopping.load(std::memory_order_acquire)) return false;
		std::scoped_lock callLock(productCallMutex);
		if (productStopping.load(std::memory_order_acquire)
			|| !productHost.Running()) return false;
		// 兼容入口也必须同步文稿目标，不能制造只有页码变化的半状态。
		Bridge::ProductState state = productHost.ProductBridge().Snapshot();
		if (state.hasPage && state.page == page) return true;
		if (state.presentationTarget)
		{
			Bridge::PresentationTarget target = *state.presentationTarget;
			if (page >= target.totalPages) return false;
			target.pageIndex = page;
			target.slideId = target.bindingMode == Bridge::SlideBindingMode::StableSlideId
				? std::optional<std::int32_t>(target.slideIds[page]) : std::nullopt;
			const bool published = productHost.ProductBridge().PublishPresentationTarget(
				target).has_value();
			if (published)
				productHost.PublishState(productHost.ProductBridge().Snapshot());
			return published;
		}
		state.page = page;
		state.hasPage = true;
		productHost.PublishState(state);
		return true;
	}

	Bridge::CommandResult PublishProductCommand(Bridge::CommandType command) noexcept
	{
		if (productStopping.load(std::memory_order_acquire))
			return Bridge::CommandResult::NotRunning;
		std::scoped_lock callLock(productCallMutex);
		if (productStopping.load(std::memory_order_acquire) ||
			!productHost.Running())
			return Bridge::CommandResult::NotRunning;
		return productHost.PublishCommand(command);
	}

	Shortcuts::Context CaptureProductShortcutContext() noexcept
	{
		if (productStopping.load(std::memory_order_acquire)) return {};
		std::scoped_lock lock(productCallMutex);
		return productStopping.load(std::memory_order_acquire)
			? Shortcuts::Context{} : productHost.ShortcutContext();
	}

	std::uint64_t PublishProductShortcutCommand(Bridge::CommandType type,
		const Shortcuts::Scope& expected, std::uint64_t leaseId) noexcept
	{
		if (productStopping.load(std::memory_order_acquire)) return 0;
		std::scoped_lock lock(productCallMutex);
		return productStopping.load(std::memory_order_acquire) ? 0 :
			productHost.PublishShortcutCommand(type, expected, leaseId);
	}

	std::uint64_t PublishProductShortcutFence(const Shortcuts::Context& expected,
		std::uint64_t leaseId) noexcept
	{
		if (!leaseId || productStopping.load(std::memory_order_acquire)) return 0;
		std::scoped_lock lock(productCallMutex);
		return productStopping.load(std::memory_order_acquire) ? 0 :
			productHost.PublishShortcutCommand(Bridge::CommandType::ShortcutFence,
				expected.scope, leaseId, expected.contentRevision);
	}

	bool TryTakeProductShortcutCompletion(std::uint64_t id,
		Shortcuts::Completion& completion) noexcept
	{
		return productHost.TakeShortcutCompletion(id, completion);
	}
	void RetireProductShortcutRequest(std::uint64_t id) noexcept
	{
		productHost.RetireShortcutRequest(id);
	}
	std::uint64_t AcquireProductShortcutLease(const Shortcuts::Context& expected,
		bool requireContentRevision) noexcept
	{
		if (productStopping.load(std::memory_order_acquire)) return 0;
		std::scoped_lock lock(productCallMutex);
		return productStopping.load(std::memory_order_acquire) ? 0 :
			productHost.AcquireShortcutLease(expected, requireContentRevision);
	}
	void ReleaseProductShortcutLease(std::uint64_t id) noexcept
	{
		std::scoped_lock lock(productCallMutex);
		productHost.ReleaseShortcutLease(id);
	}

	void SetProductActivationAllowed(bool enabled) noexcept
	{
		if (productStopping.load(std::memory_order_acquire)) return;
		std::scoped_lock callLock(productCallMutex);
		if (productStopping.load(std::memory_order_acquire)) return;
		productHost.SetActivationAllowed(enabled);
	}
}

LRESULT CALLBACK Inkeys::Drawing::Draw3::EnvironmentTargetMsgCallback(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	namespace DiagnosticOutput = Inkeys::Drawing::Draw3::DiagnosticOutput;
	try
	{
		if ((msg == Inkeys::Drawing::Draw3::Detail::kMouseInputOwnerMessage &&
			wParam == Inkeys::Drawing::Draw3::Detail::kMouseInputStop) ||
			Inkeys::Drawing::Draw3::Detail::IsTouchpadNavigationStopMessage(msg,wParam) ||
			Inkeys::Drawing::Draw3::ProductRunning())
			return Inkeys::Drawing::Draw3::ForwardProductMessage(hWnd, msg, wParam, lParam);
	}
	catch (const std::exception& exception)
	{
		// WndProc 不能让 C++ 异常穿过 USER32，否则 CRT 会直接 abort。
		DiagnosticOutput::Printf(DiagnosticOutput::ErrError, "[Draw3] drawpad message stopped: %s\n", exception.what());
	}
	catch (...)
	{
		DiagnosticOutput::Text(DiagnosticOutput::ErrError, "[Draw3] drawpad message stopped: unknown exception\n");
	}

	// Host 启动前仍由默认 WndProc 接管，避免向尚未附着的控制器发送消息。
	// SDK 的 tablet 常量在部分 ARM64 SDK 组合中未导出，使用文档固定值保持兼容。
	if (msg == 0x02CCu)
		return 0x00000001u | 0x00000008u | 0x00000100u |
			0x00000200u | 0x00010000u;
	return DefWindowProcW(hWnd, msg, wParam, lParam);
}

LRESULT CALLBACK DrawpadMsgCallback(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	return Inkeys::Drawing::Draw3::EnvironmentTargetMsgCallback(hWnd, msg, wParam, lParam);
}

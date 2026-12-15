#pragma once

#include "Draw3.Bridge.h"
#include "Draw3.Host.h"

#include <windows.h>

#include <functional>
#include <memory>
#include <utility>

namespace Inkeys::Drawing::Draw3
{
	// 产品只允许这一份 Host；Window Service 仍拥有 Drawpad HWND。
	// 创建 HWND 前由透明呈现模块探测是否应预置不可变的 DComp 样式。
	bool ShouldPreconfigureNoRedirectionBitmap();
	Host& ProductHost() noexcept;
	// 状态/窗口线程发布，绘制线程推进；回复必须原样携带查询或通知取得的阶段与序号。
	bool BeginEnvironmentSwitch(EnvironmentSwitchRequest request);
	// true 表示回执已入队，提交以绘制线程发布的 Committed 为准。
	bool ReplyEnvironmentSwitch(const EnvironmentSwitchStatus& expected, bool succeeded);
	bool UpdateEnvironmentPresentation(std::uint64_t id, std::shared_ptr<const Bridge::PresentationTarget> page);
	EnvironmentSwitchStatus QueryEnvironmentSwitch();
	std::optional<EnvironmentTarget> TakeWhiteboardRecreationRequest() noexcept;
	// 状态线程单独持有，Tick 只消费已完成的窗口回执。
	class WhiteboardEnvironmentSwitch
	{
	public:
		enum class Result { Pending, Committed, Failed };
		// 重建成功后仍在白板；回滚得到的旧窗只能保留最后一帧，必须继续离开。
		static std::optional<Bridge::Workspace> AfterRecreation(Result result, Bridge::Workspace primary) noexcept
		{
			if (result == Result::Failed) return primary;
			return std::nullopt;
		}
		WhiteboardEnvironmentSwitch();
		~WhiteboardEnvironmentSwitch();
		bool Begin(EnvironmentSwitchRequest request, bool minimize = false,
			std::function<bool(EnvironmentSwitchRequest)> start = BeginEnvironmentSwitch,
			std::function<bool(const EnvironmentSwitchStatus&, bool)> sendReply = ReplyEnvironmentSwitch);
		bool BeginRecreationIfRequested(EnvironmentSwitchRequest request = {});
		Result Tick();
	private:
		struct Impl;
		std::unique_ptr<Impl> impl_;
	};
	// 仅 Host::Start 所在线程服务输入请求；产品主循环与自检 owner 共用。
	void ServiceInputOwnerRequests(std::chrono::milliseconds timeout, bool (*closing)() = nullptr);
	bool RegisterEnvironmentTarget(const EnvironmentTarget& target) noexcept;
	bool UnregisterEnvironmentTarget(const EnvironmentTarget& target) noexcept;
	// 多屏 5：附属画布目标（主画布窗口对以外，每块在场屏一对窗口）。产品在副屏窗口对创建、销毁或移屏后整体发布当前集合，
	// 白板期间发布的是副屏白板窗口（多屏 6）。空集合表示只有主目标（单屏、开关关闭、PPT 期间）。绘制线程在空闲边界接管。
	bool SetSecondaryCanvasTargets(std::vector<SecondaryCanvasTarget> targets) noexcept;
	// 发布版本与已生效版本（见 Host::SecondaryCanvasTargetsAppliedRevision）：销毁撤下的附属窗口前等已生效版本追上。
	std::uint64_t SecondaryCanvasTargetsPublishedRevision() noexcept;
	std::uint64_t SecondaryCanvasTargetsAppliedRevision() noexcept;
	// 多屏 5：附属画布首帧呈现（true）/会话退休（false）通知，在绘制线程调用；传空清除，返回后不再有在途调用。
	// generation 为该副屏 Drawpad 发布时的窗口代次，产品据此排除句柄复用后的迟到通知。
	void SetSecondaryCanvasPresentedCallback(std::function<void(HWND drawpad, std::uint64_t generation, bool presented)> callback) noexcept;
	bool StartProduct(const EnvironmentTarget& desktopTarget,
		HostStyleCallbacks callbacks = {},
		HostStartOptions options = {},
		HostRuntimeCallbacks runtimeCallbacks = {});
	void ApplyProductCacheBudget() noexcept;
	// 设置页显示用：按给定档位与已保存的自定义值解析实际容量（MB），自动档使用 Host 启动时采集的设备信息。
	std::pair<int, int> ResolveProductCacheBudgetMB(int tier) noexcept;
	void StopProduct() noexcept;
	void CancelInkRecoveryPrompts() noexcept;
	bool ProductRunning() noexcept;
	bool RetryProductCanvasRecovery(const CanvasRecoveryState& expected,
		const std::function<bool()>& stillDesired = {}) noexcept;
	// 调试页“模拟绘制致命错误”：让绘制循环抛出异常并停止，交给教学安全模式处理。
	void InjectProductDebugFatal() noexcept;
	void NotifyLayerDebugDisplayChanged() noexcept;
	Haptics::Context ProductHapticContext() noexcept;
	bool PublishProductHapticClick(const Haptics::Click& source) noexcept;
	bool ProductFirstFrameReady() noexcept;
	// 窗口在光标刷新消息或 WM_SETCURSOR 中查询；拖动取自鼠标捕获，来源取自 Draw3。
	CursorPresentation QueryProductCursorPresentation(bool mouseDragging) noexcept;
	const Bridge::EnvironmentSceneChannel& ProductSceneFacts() noexcept;
	HostRuntimeSnapshot ProductRuntimeSnapshot() noexcept;
	bool WaitForProductContentRevision(std::uint64_t revision,
		std::uint32_t timeoutMilliseconds) noexcept;
	bool WaitForProductRuntimeRevision(std::uint64_t revision,
		std::uint32_t timeoutMilliseconds, bool waitWhileStopped = false) noexcept;
	void NotifyProductWorkspaceProgress() noexcept;
	LRESULT CALLBACK EnvironmentTargetMsgCallback(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
	LRESULT ForwardProductMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
	void PublishProductState(const Bridge::ProductState& state) noexcept;
	// 协调者先关新 Down 再发布目标；只有同一 Host 代际和交接版本能够撤销自己的原因。
	bool SetProductWorkspaceTransitionPending(std::uint64_t epoch, bool pending,
		std::uint64_t expectedHostGeneration) noexcept;
	void PublishProductWorkspace(Bridge::Workspace workspace,
		const std::function<bool()>& stillDesired = {}) noexcept;
	std::optional<std::uint64_t> PublishProductPresentationTarget(
		const Bridge::PresentationTarget& target,
		const std::function<bool()>& stillDesired = {}) noexcept;
	void ClearProductPresentationTarget(
		const std::function<bool()>& stillDesired = {}) noexcept;
	bool PublishProductPresentationUiReady(
		const Bridge::PresentationReadyIdentity& identity) noexcept;
	bool SetProductPresentationInputSuspended(
		const Bridge::PresentationReadyIdentity& expected, bool suspended) noexcept;
	// 仅运行中的 Host 接受页请求；相同绝对页幂等成功，调用方可安全周期复核。
	bool PublishProductPage(std::uint32_t page) noexcept;
	Bridge::CommandResult PublishProductCommand(Bridge::CommandType command) noexcept;
	Bridge::CommandResult RequestWhiteboardTheme(const WhiteboardTheme& theme,
		std::uint64_t generation, std::size_t page) noexcept;
	void SetProductActivationAllowed(bool enabled) noexcept;
}

// Window Service 的 Drawpad WndProc 入口；不创建或销毁 HWND。
LRESULT CALLBACK DrawpadMsgCallback(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

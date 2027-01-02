module;

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../../Helper/Ui3PresentationFixtureAuth.h"
#include "../../../../Tests/support/Record.h"
#include "../../../IdtMain.h"

#include "../../../IdtConfiguration.h"
#include "../../../IdtDraw.h"
#include "../../../IdtI18n.h"
#include "../../../IdtI18nKeys.g.h"
#include "../../Business/LegacyDrawState.hpp"
#include "../../../IdtState.h"
#include "../../Drawing/Draw3/Draw3.Product.h"
#include "../../Drawing/Draw3/Draw3.ShapeInteraction.h"
#include "../../Drawing/Draw3/Draw3.Shortcut.h"
#include "../../Input/KeyboardShortcuts.h"
#include <deque>
#include <vector>
#include <cstdio>
#include <d2d1helper.h>
#include "../../Window/Window.Legacy.hpp"
#include <limits>
#include <mutex>
#include "../../Input/UiPointerInput.h"
#include "Bar.RoutedInput.h"
#include "../../Input/UiTouchRouting.h"
#include "../../Input/UiPointerDiagnostics.h"
#include "../../Window/Window.MessageDispatch.h"
#include <optional>
#include <condition_variable>
#include <coroutine>
#include <exception>
#include <functional>
#include <memory>
#include <utility>
#include <type_traits>
#include <thread>
#include <cstring>
#include <future>
#include <stop_token>
#include <string>
#include <string_view>
#include <set>
#include "../../Drawing/Draw3/Draw3.HapticDiagnostics.h"

#ifdef MessageBox
#undef MessageBox
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <array>
#include <cstddef>

module Inkeys.UI.Bar;
import :Main;
import :Layout;
import :Theme;

import Inkeys.Conv.Color;
import Inkeys.Message;
import Inkeys.Other.Inputs;
import Inkeys.Other.Config;
import Inkeys.Input.MouseHook;
import Inkeys.UI.Setting;
import Inkeys.UI.PageControl;
import Inkeys.UI.RenderPipeline;
import Inkeys.Window;
import Inkeys.Display;
import Inkeys.UI.MessageBox;
import Inkeys.UI.Freeze;
import Inkeys.Startup.Progress;
import Inkeys.Drawing.Draw3.diagnostics;
import Inkeys.UI.UI3.PresentationProbe;
import Inkeys.UI.UI3.LoadingIndicator;
import Inkeys.UI.Bar.BottomDock;
import Inkeys.UI.Bar.AutoCollapse;
import Inkeys.UI.Bar.WindowGeometry;
import Inkeys.UI.Bar.I18nFormat;
import Inkeys.UI.Bar.Haptics;
import Inkeys.UI.Bar.PresentationSource;
import :KeyboardShortcuts;
import Inkeys.UI.UI3.Interaction;
import Inkeys.UI.UI3.Progress;
import Inkeys.Plugin.Policy;
import Inkeys.Plugin.UiCenter;
import Inkeys.UI.Bar.PanelLayoutModel;

using namespace Inkeys::UI::UI3;

namespace UiDiag = Inkeys::Input::UiPointer::Diagnostics;
using Inkeys::UI::Bar::BarToggleChannel;

namespace
{
	constexpr std::array<Inkeys::Window::WindowRole, 4>
		BorderCursorSurfaceRoles{
			Inkeys::Window::WindowRole::PptBottomLeft,
			Inkeys::Window::WindowRole::PptBottomRight,
			Inkeys::Window::WindowRole::PptMiddleLeft,
			Inkeys::Window::WindowRole::PptMiddleRight,
		};
	struct BorderCursorSurfaceRegionSnapshot
	{
		std::array<RECT, BorderCursorSurfaceRoles.size()> bounds{};
		std::array<bool, BorderCursorSurfaceRoles.size()> visible{};
	};
	namespace BarHaptics = Inkeys::UI::Bar::Haptics;
	struct BarTouchScreenSample
	{
		POINT point{};
		bool ready = false;
	};
	namespace Pointer = Inkeys::Input::UiPointer;
	using Inkeys::UI::Bar::BarPointerInput;
	namespace Scene = Inkeys::Drawing::Draw3::Bridge;
	struct BarSceneIdentity
	{
		Scene::EnvironmentSceneSnapshot snapshot;
		WorkspaceScene fixtureWorkspace = WorkspaceScene::Desktop;
		bool fixture = false;
		std::uint64_t fixtureRevision = 0;
	};

	BarSceneIdentity ReadBarSceneIdentity(const BarUISetClass& owner)
	{
		const auto snapshot = owner.ReadSceneFacts();
		if (snapshot.revision || Inkeys::Drawing::Draw3::ProductRunning()) return {snapshot};
		// 无 Draw3 的离屏测试仍用既有 WorkspaceSceneScope 模拟切换。
		const auto workspace = GetWorkspaceSceneSnapshot();
		return {snapshot, workspace.committed, true, workspace.revision};
	}
	std::optional<Scene::Workspace> BarActionLogWorkspace(
		Inkeys::UI::Bar::BarWorkspaceTrim instance, const BarSceneIdentity& scene) noexcept
	{
		if (instance == Inkeys::UI::Bar::BarWorkspaceTrim::Page) return std::nullopt;
		if (!scene.fixture) return scene.snapshot.facts.workspace;
		// 离屏夹具没有 Draw3 快照，日志沿用身份校验已采用的工作区。
		switch (scene.fixtureWorkspace)
		{
		case WorkspaceScene::Whiteboard: return Scene::Workspace::Whiteboard;
		case WorkspaceScene::Presentation: return Scene::Workspace::Presentation;
		case WorkspaceScene::Desktop: return Scene::Workspace::Desktop;
		}
		return std::nullopt;
	}
	std::uint64_t BarActionLogRevision(const BarSceneIdentity& scene) noexcept
	{
		return scene.fixture ? scene.fixtureRevision : scene.snapshot.revision;
	}

	struct BarActionIdentity
	{
		MainContentKey host;
		BarSceneIdentity scene;
		Pointer::Sample contact;
		std::uint64_t epoch;
		std::shared_ptr<const std::atomic_bool> cancelled;
	};

	using Inkeys::UI::Bar::Input::IBarCapture;
	using Inkeys::UI::Bar::Input::SameBarContact;
	struct DesktopBarCapture final : IBarCapture
	{
		DesktopBarCapture(BarUISetClass& owner, HWND target, Pointer::Touch::Identity lease = {})
			: barOwner(owner), window(target), route(lease) {}
		BarUISetClass& barOwner;
		HWND window;
		Pointer::Touch::Identity route;
		std::uint64_t Acquire(std::uint64_t) override;
		void Release(std::uint64_t) override;
		static bool ReadOwnerInfo(GUITHREADINFO& info)
		{
			return GetGUIThreadInfo(GetWindowThreadProcessId(floating_window, nullptr), &info) != FALSE;
		}
	};
	struct BarQueuedPointerSample : BarPointerInput
	{
		std::uint64_t cancelSerial = 0;
		Pointer::MouseGesture mouseAdmission;
		BarHaptics::Click haptic;
	};
	struct BarTouchProducerState
	{
		HANDLE source = nullptr;
		DWORD id = 0;
		bool active = false;
		bool primary = false;
		POINT point{};
		std::uint64_t generation = 0;
		unsigned hapticToken = 0;
		BarHaptics::Click haptic;
	};
	struct BarPointerDragDiagnostics
	{
		bool active = false;
		std::uint64_t nativeConsumed = 0, rawConsumed = 0;
		std::uint64_t nativeAccepted = 0, rawAccepted = 0;
		Pointer::Sample nativeLatest{}, rawLatest{};
		bool rawBound = false, rawDisabled = false;
		DWORD rawActivityTime = 0;
	};
	// 票据仅由原生窗口线程推进；延迟释放必须核对同一接触，不能释放后来建立的捕获。
	struct MainNativeCaptureOwnership
	{
		HWND window = nullptr;
		std::uint64_t serial = 0, ticket = 0;
		std::uint64_t Begin(HWND target) noexcept
		{
			window = target;
			if (++serial == 0) ++serial;
			return ticket = serial;
		}
		bool Owns(HWND target, std::uint64_t expected) const noexcept
		{ return expected != 0 && window == target && ticket == expected; }
		bool Retire(HWND target, std::uint64_t expected) noexcept
		{
			if (!Owns(target, expected)) return false;
			ticket = 0; return true;
		}
		std::uint64_t Current(HWND target) const noexcept
		{ return window == target ? ticket : 0; }
	};
	using AcceptedStrokeBegin = Inkeys::Drawing::Draw3::Bridge::AcceptedStrokeBegin;
	struct BarAutoCollapseContext
	{
		std::uint64_t modeRevision = 0, sceneRevision = 0, inputSerial = 0;
		int outsidePolicy = 0;
		Inkeys::UI::Bar::BarBottomDockMode dock{};
		bool blocked = true, folded = true;
		bool operator==(const BarAutoCollapseContext&) const = default;
	};
	using Inkeys::UI::UI3::InteractionTask;
	using Inkeys::UI::UI3::SurfaceInputEvent;
	using InteractionClock = std::chrono::steady_clock;
	// 主栏消息在共享输入邮箱里的载荷：UI3 只把它当不透明对象保序搬运，字段全部由主栏解释。
	struct SharedInputEnvelope
	{
		BarUISetClass* owner = nullptr;
		std::optional<BarActionIdentity> action;
		SurfaceInputEvent surface{};
		ExMessage main{};
		std::optional<BarQueuedPointerSample> pointer;
		bool sourceObserved = false;
		std::shared_ptr<BarButtonClass> mainButtonHit;
		// 命中冻结时刻的布局代次；按下手势以它为准，避免冻结后、处理前发生的重载被漏判。
		std::uint64_t mainLayoutGeneration = 0;
		bool mainHitFrozen = false, mainIdleHit = false;
		bool fixtureSource = false;
		bool forMain = false;
	};
	struct RoutedBarMailbox : Inkeys::UI::Bar::Input::RoutedInputMailbox<BarActionIdentity,512,Inkeys::UI::Bar::BarExternalInputFrame>
	{
		RoutedBarMailbox(MainContentKey key, std::function<void()> wake) : key(key), wakeHost(std::move(wake)) {}
		const MainContentKey key;
		const std::function<void()> wakeHost;
	};
	struct MainInteractionTestHooks
	{
		void (*releaseCapture)(HWND, std::uint64_t, void*) = nullptr;
		void* releaseContext = nullptr;
#if INKEYS_TESTING
		std::function<BOOL(HWND, int, int)> directMove;
#endif
	};
	struct MainInteractionAwaitContext
	{
		BarUISetClass* owner = nullptr;
		BarHaptics::Click currentHapticMessage;
		MainInteractionTestHooks testHooks;
		std::coroutine_handle<> continuation{};
		ExMessage* output = nullptr;
		BYTE filter = 0;
		bool* received = nullptr;
		bool preserveScreenCoordinates = false;
		BarTouchScreenSample* screenSample = nullptr;
		InteractionClock::time_point deadline = InteractionClock::time_point::max();
		bool cancelled = false;
		std::optional<BarActionIdentity> action;
		std::shared_ptr<BarButtonClass> currentButtonHit;
		bool currentHitFrozen = false;
		std::uint64_t currentLayoutGeneration = 0;
		std::uint64_t currentCaptureTicket = 0, gestureCaptureTicket = 0;
		Pointer::Touch::Identity currentTouchRoute, gestureTouchRoute;
		std::atomic_uint64_t* menuSequence = nullptr;
		// 正停在顶层等待下一条消息，没有进行中的手势：此时可以执行插件请求的点击。
		bool idle = false;

		void ResetWait()
		{
			// 重建协程只复位等待状态，本线程的触觉凭据仍由下一次出队替换。
			*this = { owner, std::move(currentHapticMessage), std::move(testHooks) };
		}
	};
	// TLS 只绑定本线程正在执行的上下文，其他线程及其他实例均不借用它的手势票据。
	thread_local MainInteractionAwaitContext* boundWorkerContext = nullptr;
	MainInteractionAwaitContext* CurrentWorkerContext(const BarUISetClass& owner) noexcept
	{
		return boundWorkerContext && boundWorkerContext->owner == &owner ? boundWorkerContext : nullptr;
	}

	enum class InteractionBusinessKind { Persistence, Dialog, Component };
	struct InteractionBusinessJob
	{
		std::function<void()> action;
		InteractionBusinessKind kind = InteractionBusinessKind::Persistence;
		std::optional<BarActionIdentity> identity;
	};
}

// 窗口生产者、交互 worker 与渲染反馈沿用各自的锁和原子，只改变状态的归属。
struct BarInteractionState
{
	std::atomic<std::shared_ptr<RoutedBarMailbox>> routed;
	std::atomic_uint64_t actionEpoch{1};
	std::atomic_uint64_t discardedActions{0};
	// 白板主栏：已登记为插件点击的执行者。桌面主栏固定是，不看这一位。
	std::atomic_bool pluginOwner{false};
	std::mutex actionMutex;
	std::optional<BarActionIdentity> consumedAction;
	std::mutex pptIdleInputMutex;
	Inkeys::UI::Bar::PptIdleInputSnapshot pptIdleInput;
	Inkeys::UI::UI3::UiDeadline pptIdleDeadline;
	Inkeys::UI::UI3::UiDeadline hoverHintDeadline;
	Inkeys::UI::UI3::UiDeadline capacityDeadline;
	std::atomic_uint BarCanvasDrawingActivityCount = 0;
	// 每次 0→1 落笔递增；窗口线程按序号消费，短笔画在消息到达前结束也不会被丢弃。
	std::atomic_uint64_t BarCanvasDrawingStartSerial{ 0 };
	// 仅 Bar 窗口线程读写。
	std::uint64_t BarCanvasDrawingHandledStartSerial = 0;
	std::atomic_uint64_t BarAutoCollapseNativeDownSerial{ 0 };
	// 消息线程拥有入口按压态，渲染线程只通过只读接口取得缩放目标。
	IdtAtomic<bool> BarColorPickerEntryPressed = false;
	std::mutex borderCursorSurfaceRegionMutex;
	std::array<RECT, BorderCursorSurfaceRoles.size()>
		borderCursorSurfaceRegions{};
	std::array<bool, BorderCursorSurfaceRoles.size()>
		borderCursorSurfaceRegionVisible{};
	std::mutex barHapticMutex;
	BarHaptics::ContactTokens barHapticTokens;
	Pointer::MouseChannel barPointerMouse;
	Pointer::Touch::Context barTouchContext;
	Pointer::Touch::Identity barProducerRoute;
	std::atomic_uint64_t barPointerCancelSerial{ 0 };
	std::uint64_t barPointerNextOrdinal = 0;
	std::uint64_t barTouchGeneration = 0;
	// 原生鼠标代次由窗口线程生成，迟到的 Up 不能结束下一次按下。
	std::uint64_t barNativeMouseGeneration = 0;
	std::uint64_t barNativeMouseActiveGeneration = 0;
	BarTouchProducerState barTouchProducer;
	// 下列会话字段只由交互线程写；窗口线程仅发布 metadata / cancel serial。
	// 只由交互线程记录已消费样本；不跨线程读取 producer 的可变状态。
	BarPointerDragDiagnostics barPointerDragDiagnostics;
	Pointer::Session barPointerSession;
	BarHaptics::Click barPointerHapticSession;
	Pointer::MouseGesture barMouseGesture;
	Pointer::Sample barPointerLatest{};
	bool barPointerSampleReady = false;
	bool barMouseArmed = false;
	std::uint64_t barPointerModeRevision = 0;
	std::uint64_t barFixtureTouchGeneration = 0;
	bool barPointerFoldAtDown = false;
	std::uint64_t barPointerObservedCancel = 0;
	MainNativeCaptureOwnership mainNativeCaptureOwnership;
	std::atomic_uint64_t mainSliderCaptureTicket = 0, mainColorPickerCaptureTicket = 0;
	std::atomic_uint64_t activeMainGestureCaptureTicket = 0;
	std::mutex mainAttributeCaptureMutex;
	std::uint64_t retiredMainSliderCaptureTicket = 0, retiredMainColorPickerCaptureTicket = 0;
	std::uint64_t mainGestureCaptureOrdinal = 0;
	std::mutex acceptedMainCaptureMutex;
	HWND acceptedMainCaptureWindow = nullptr;
	std::uint64_t acceptedMainCaptureTicket = 0;
	Pointer::Touch::Identity acceptedMainTouchRoute;
	std::atomic_uint64_t pendingMainNativeReleaseTicket = 0;
	std::mutex barAcceptedStrokeMutex;
	std::array<AcceptedStrokeBegin, 32> barAcceptedStrokes{};
	std::size_t barAcceptedStrokeRead = 0, barAcceptedStrokeCount = 0;
	Inkeys::UI::Bar::OutsideCollapsePending barOutsideCollapse;
	BarAutoCollapseContext barAutoCollapseContext;
	std::uint64_t barAutoCollapseContextRevision = 1;
	// 仅由交互 worker 使用；非当前 filter 的键盘消息保持有界，手势结束后继续消费。
	std::deque<SharedInputEnvelope> pendingMainInput;
	std::mutex interactionBusinessMutex;
	std::condition_variable interactionBusinessDrained;
	std::deque<InteractionBusinessJob> interactionBusinessQueue;
	unsigned interactionBusinessInFlight = 0;
	bool interactionBusinessDrainScheduled = false;
	std::stop_source interactionBusinessStop;
	std::atomic_bool interactionMemorySaveRequested = false;
	std::atomic_bool interactionMemorySaveScheduled = false;
	std::mutex mainInteractionHandlerMutex;
	unsigned mainInteractionHandlerUsers = 0;
	bool voluntaryBarCaptureRelease = false;
	MainInteractionAwaitContext workerContext;
};

BarUISetClass::BarUISetClass(Inkeys::UI::Bar::BarInstancePolicy instancePolicy)
	: BarUISetClass(instancePolicy, instancePolicy.workspaceTrim == Inkeys::UI::Bar::BarWorkspaceTrim::Workspace
		? FrameTargetKind::GdiCompatibleBitmap : FrameTargetKind::ExternalContext)
{}

BarUISetClass::BarUISetClass(Inkeys::UI::Bar::BarInstancePolicy instancePolicy, FrameTargetKind kind)
	: BarUISetClass(instancePolicy, MakeMainBarRenderingServices(this), kind)
{}

BarUISetClass::BarUISetClass(Inkeys::UI::Bar::BarInstancePolicy instancePolicy, UIRenderingServices services, FrameTargetKind kind)
	: policy(instancePolicy), interaction(std::make_unique<BarInteractionState>()), spec(std::move(services)),
	specTarget(spec, kind), penPreviewRendering(this)
{
	mainLightingInput = [this] { return ReadMainBarLightingInput(this); };
	colorPicker.SetCloseRequest([this] { CloseColorPicker(false); });
}

BarUISetClass::~BarUISetClass() = default;

namespace
{
	MainContentKey BarInputKey(const BarUISetClass& owner)
	{
		const auto routed = owner.interaction->routed.load();
		return routed ? routed->key : MainContentKey{reinterpret_cast<std::uintptr_t>(&owner), 0};
	}
	BarActionIdentity CaptureBarAction(const BarUISetClass& owner, Pointer::Sample contact)
	{
		return {BarInputKey(owner), ReadBarSceneIdentity(owner), contact, owner.interaction->actionEpoch.load()};
	}
	void FormatBarActionDiscard(Inkeys::UI::Bar::BarWorkspaceTrim instance, std::string_view actionKind,
		const BarActionIdentity& action, MainContentKey currentHost, const BarSceneIdentity& current, auto&& write)
	{
		using namespace Inkeys::UI::Bar;
		const auto environment = BarActionLogWorkspace(instance, current);
		write("{} 丢弃过期主栏动作 host={} contentInstance={} environment={} revision={} contactGeneration={} "
			"action={} targetEnv={} scene={} currentHost={} currentContentInstance={} currentEnv={} currentScene={} currentActive={}",
			FormatBarLogPrefix(instance, environment).data(), action.host.hostId, action.host.contentInstance,
			static_cast<unsigned>(action.scene.snapshot.facts.workspace), action.scene.snapshot.revision, action.contact.generation,
			actionKind, BarLogEnvironmentName(BarActionLogWorkspace(instance, action.scene)), BarActionLogRevision(action.scene),
			currentHost.hostId, currentHost.contentInstance, BarLogEnvironmentName(environment),
			BarActionLogRevision(current), current.fixture || current.snapshot.active);
	}
	bool BarActionCurrent(BarUISetClass& owner, const BarActionIdentity& action, std::string_view actionKind,
		Scene::SceneActionScope scope = Scene::SceneActionScope::Environment)
	{
		const auto current = ReadBarSceneIdentity(owner);
		const auto& expected = action.scene;
		const bool sameScene = !current.fixture || !expected.fixture
			? Scene::SceneActionMatches(expected.snapshot, current.snapshot, scope)
			: expected.fixtureWorkspace == current.fixtureWorkspace && expected.fixtureRevision == current.fixtureRevision
				&& (owner.policy.workspaceTrim != Inkeys::UI::Bar::BarWorkspaceTrim::Whiteboard
					|| current.fixtureWorkspace == WorkspaceScene::Whiteboard);
		const auto routed = owner.interaction->routed.load();
		bool valid = (!action.cancelled || !action.cancelled->load(std::memory_order_acquire))
			&& (!routed || !routed->Frozen()) && action.host == BarInputKey(owner) && sameScene
			&& action.epoch == owner.interaction->actionEpoch.load();
		if (valid && action.contact.generation)
		{
			std::lock_guard lock(owner.interaction->actionMutex);
			const auto& latest = owner.interaction->consumedAction;
			valid = Inkeys::UI::Bar::Input::BarActionContactCurrent(action.contact, latest ? &latest->contact : nullptr);
		}
		if (!valid)
		{
			owner.interaction->discardedActions.fetch_add(1, std::memory_order_relaxed);
			if (Inkeys::Log::Enabled(Inkeys::Log::Level::Debug))
				FormatBarActionDiscard(owner.policy.workspaceTrim, actionKind, action, BarInputKey(owner), current,
					[]<class... Args>(fmt::format_string<Args...> format, Args&&... args) noexcept
					{
						Inkeys::Log::TryFormat(Inkeys::Log::Level::Debug, Inkeys::Log::Module::Bar,
							format, std::forward<Args>(args)...);
					});
		}
		return valid;
	}
	void BindBarAction(BarUISetClass& owner, MainInteractionAwaitContext& context, const BarActionIdentity& identity)
	{
		context.action = identity;
		std::lock_guard lock(owner.interaction->actionMutex);
		owner.interaction->consumedAction = identity;
	}
}

bool BarUISetClass::CanExecuteInputAction(std::string_view actionKind, Scene::SceneActionScope scope)
{
	const auto* context = CurrentWorkerContext(*this);
	if (!policy.actionsLive) return false;
	if (context && context->action) return BarActionCurrent(*this, *context->action, actionKind, scope);
	const auto routed = interaction->routed.load();
	return (!routed && !Inkeys::Drawing::Draw3::ProductRunning())
		|| BarActionCurrent(*this, CaptureBarAction(*this, {}), actionKind, scope);
}

std::function<bool(BarUISetClass&)> BarUISetClass::CaptureInputActionCheck(std::string_view actionKind)
{
	const auto* context = CurrentWorkerContext(*this);
	const auto identity = context && context->action ? *context->action : CaptureBarAction(*this, {});
	return [identity, actionKind](BarUISetClass& target)
	{ return target.policy.actionsLive && BarActionCurrent(target, identity, actionKind); };
}

bool BarUISetClass::DispatchButtonAction(const BarButtonClass& button)
{
	if (!button.clickFunc || !CanExecuteInputAction(button.id.empty() ? std::string_view{"button"} : std::string_view{button.id})) return false;
	// 插件策略开关 bar.button:<组件ID>：被禁用的按钮不执行。按钮已显示为禁用、命中时就被跳过，
	// 这里再查一次，挡住“禁用刚生效、按下发生在之前”的点击。没有组件 ID 的按钮（穿透、画布调试）不属于功能点。
	if (!button.id.empty() && Inkeys::Plugin::GlobalPolicyCenter().DeniedBarButtons()->contains(button.id)) return false;
	clickRefused = false;
	button.clickFunc(*this);
	return true;
}

void ClearBarInteractionMessages(BarUISetClass& barOwner, BYTE filter, HWND window);

int Inkeys::UI::Bar::RunKeyboardShortcutBusinessProductionTest() noexcept
{
	return BarKeyboardShortcutOwner<BarShortcutTestBackend>::ProductionTest();
}

int Inkeys::UI::Bar::RunKeyboardShortcutWhiteboardProductionTest() noexcept
{
	return BarKeyboardShortcutOwner<BarShortcutTestBackend>::WhiteboardProductionTest();
}
constexpr ULONGLONG BarBorderCursorGraceDurationMs = 5000;
constexpr UINT_PTR BarBorderCursorGraceTimerId = 0x494B4301;
constexpr UINT BarThicknessTooltipHoverGraceMs = 100;
constexpr UINT_PTR BarThicknessAnnotationTooltipGraceTimerId = 0x494B4302;
constexpr UINT_PTR BarThicknessOverflowTooltipGraceTimerId = 0x494B4303;
constexpr UINT_PTR BarRecallChromeIdleTimerId = 0x494B4304;
namespace
{

	void UpdatePptIdleInput(BarUISetClass& barOwner, bool hovered, bool pressed, bool activity = false) noexcept
	{
		{
			std::scoped_lock lock(barOwner.interaction->pptIdleInputMutex);
			if (!activity && barOwner.interaction->pptIdleInput.hovered == hovered && barOwner.interaction->pptIdleInput.pressed == pressed) return;
			barOwner.interaction->pptIdleInput = {std::chrono::steady_clock::now(), hovered, pressed};
		}
		// 渲染可能刚读过旧活动时间；每次有效边沿都请求重新决策。
		if (const auto mailbox = barOwner.interaction->routed.load()) { mailbox->wakeHost(); return; }
		Inkeys::UI::RenderPipeline::Request(Inkeys::UI::RenderPipeline::Client::Bar);
	}
}
Inkeys::UI::Bar::PptIdleInputSnapshot Inkeys::UI::Bar::SnapshotPptIdleInput(BarUISetClass& barOwner) noexcept
{
	std::scoped_lock lock(barOwner.interaction->pptIdleInputMutex); return barOwner.interaction->pptIdleInput;
}
void Inkeys::UI::Bar::ResetPptIdleInput(BarUISetClass& barOwner) noexcept { UpdatePptIdleInput(barOwner, false, false); }
void Inkeys::UI::Bar::PublishPptIdleDeadline(BarUISetClass& barOwner, std::chrono::steady_clock::time_point time) noexcept
{
	if (barOwner.interaction->pptIdleDeadline.Publish(time)) WakeInteractionWorker();
}
void Inkeys::UI::Bar::PublishBarCapacityDeadline(BarUISetClass& barOwner, std::chrono::steady_clock::time_point time) noexcept
{
	if (barOwner.interaction->capacityDeadline.Publish(time)) WakeInteractionWorker();
}
void Inkeys::UI::Bar::PublishBarHoverHintDeadline(BarUISetClass& barOwner, std::chrono::steady_clock::time_point time) noexcept
{
	if (barOwner.interaction->hoverHintDeadline.Publish(time)) WakeInteractionWorker();
}
constexpr UINT BarBorderCursorSuspendMessage = WM_APP + 0x31;
constexpr UINT BarCanvasDrawingActivityMessage = WM_APP + 0x32;
constexpr UINT BarThicknessSliderCaptureMessage = WM_APP + 0x33;
constexpr UINT BarColorPickerCaptureMessage = WM_APP + 0x34;
constexpr UINT BarLightingPointerWakeMessage = WM_APP + 0x35;
constexpr UINT BarInputReleaseCaptureMessage = WM_APP + 0x36;
constexpr UINT BarPointerInputWakeMessage = WM_APP + 0x37;
constexpr short BarTouchPointerMessageMarker = SHRT_MIN;
constexpr short BarTouchCancelMessageMarker = SHRT_MIN + 1;
constexpr short BarTouchDirectDragScreenMessageMarker = SHRT_MIN + 2;
constexpr short BarTouchCancelScreenMessageMarker = SHRT_MIN + 3;
constexpr short BarPointerCancelMessageMarker = SHRT_MIN + 4;
constexpr WPARAM BarThicknessSliderCaptureStop = 0;
constexpr WPARAM BarThicknessSliderCaptureStart = 1;
constexpr WPARAM BarThicknessSliderCaptureCancel = 2;
constexpr WPARAM BarColorPickerCaptureStop = 0;
constexpr WPARAM BarColorPickerCaptureStart = 1;
constexpr WPARAM BarColorPickerCaptureCancel = 2;
constexpr double BarThicknessPreviewTouchSlopDip = 5.0;
constexpr ULONGLONG BarThicknessFineDialActivationDwellMs = 1000;
constexpr auto BarThicknessFineDialPhysicsPollInterval =
	chrono::milliseconds(8);
constexpr double BarThicknessFineDialMaxDtSeconds = 0.032;
constexpr size_t BarThicknessFineDialVelocitySampleCount = 6;
constexpr ULONGLONG BarThicknessFineDialVelocityWindowMs = 96;
constexpr double BarThicknessFineDialReleaseVelocityDipPerSecond = 80.0;
constexpr double BarThicknessFineDialMaxVelocityDipPerSecond = 900.0;
constexpr double BarThicknessFineDialFrictionPerSecond = 10.0;
constexpr double BarThicknessFineDialResidualWeight = 0.35;
constexpr double BarThicknessFineDialResidualDecayPerSecond = 6.0;
constexpr double BarThicknessFineDialRubberBandLimitDip = 24.0;
constexpr double BarThicknessFineDialSpringOmega = 18.0;
constexpr double BarThicknessFineDialSpringDampingRatio = 1.05;
constexpr double BarThicknessFineDialSettleDistanceDip = 0.15;
constexpr double BarThicknessFineDialSettleVelocityDipPerSecond = 4.0;
// 拖动静止后先显示提示，再到达锁定时限。
constexpr double BarThicknessHoldStillnessPx = 5.0;
constexpr ULONGLONG BarThicknessHoldHintDelayMs = 500;
constexpr ULONGLONG BarThicknessHoldLockDelayMs = 1500;

namespace
{
	[[nodiscard]] BorderCursorSurfaceRegionSnapshot
		SnapshotBorderCursorSurfaceRegions(BarUISetClass& barOwner) noexcept
	{
		std::lock_guard lock(barOwner.interaction->borderCursorSurfaceRegionMutex);
		return { barOwner.interaction->borderCursorSurfaceRegions,
			barOwner.interaction->borderCursorSurfaceRegionVisible };
	}

	[[nodiscard]] bool IsBorderCursorAcceptingWindow(
		HWND barWindow, HWND candidate) noexcept
	{
		if (!candidate) return false;
		if (candidate == barWindow) return true;
		auto& service = Inkeys::Window::GetService();
		for (const auto role : BorderCursorSurfaceRoles)
			if (candidate == service.Handle(role)) return true;
		return false;
	}
}

bool ReadColorPickerEntryPressed(BarUISetClass& barOwner)
{
	return barOwner.interaction->BarColorPickerEntryPressed;
}

void RequestBarBorderCursorSuspend()
{
	if (floating_window)
		PostMessage(floating_window, BarBorderCursorSuspendMessage, 0, 0);
}
enum class BarThicknessFineDialHitZone : int
{
	None,
	Consumed,
	Drag,
};

template<class Shape> bool IsPresentedBarVisualHit(BarUISetClass& owner,
	const std::shared_ptr<Shape>& shape, double clientX, double clientY)
{
	if (!shape) return false;
	for (;;)
	{
		const auto before = owner.BottomDockPresentedSnapshot();
		const double zoom = (std::max)(0.000001, before.zoom);
		const bool hit = owner.HitTestPresentedShape(*shape, clientX / zoom, clientY / zoom);
		if (owner.BottomDockPresentedSnapshot().serial == before.serial) return hit;
	}
}

bool IsBarThicknessPreviewPopupHit(
	BarUISetClass& barUISet, int clientX, int clientY)
{
	auto viewMode = barUISet.barState.drawAttributeBar.thicknessViewMode;
	if (viewMode != ThicknessViewMode::Slider
		&& viewMode != ThicknessViewMode::FineDial)
		return false;
	auto popupSurface = barUISet.shapeMap[
		BarUISetShapeEnum::DrawAttributeBar_ThicknessPreviewPopupSurface];
	if (const auto hits = barUISet.PresentedExternalHits()) return hits->popupVisible
		&& IsPresentedBarVisualHit(barUISet,popupSurface,clientX,clientY);
	return popupSurface && popupSurface->pct.val > 0.000001
		&& popupSurface->w.val > 0.0 && popupSurface->h.val > 0.0
		&& IsPresentedBarVisualHit(barUISet, popupSurface, clientX, clientY);
}

bool TryGetBarThicknessFineDialActivationGeometry(
	BarUISetClass& barUISet, BarThicknessFineDialGeometry& geometry)
{
	auto& drawAttribute = barUISet.barState.drawAttributeBar;
	if (drawAttribute.thicknessViewMode != ThicknessViewMode::Slider)
		return false;
	if (const auto hits = barUISet.PresentedExternalHits())
	{
		geometry = hits->dial;
		return geometry.valid;
	}
	auto panel = barUISet.shapeMap[BarUISetShapeEnum::DrawAttributeBar];
	auto region = barUISet.shapeMap[
		BarUISetShapeEnum::DrawAttributeBar_ThicknessSelect];
	auto adjust = barUISet.shapeMap[
		BarUISetShapeEnum::DrawAttributeBar_ThicknessAdjust];
	auto sliderThumb = barUISet.shapeMap[
		BarUISetShapeEnum::DrawAttributeBar_ThicknessSliderThumb];
	if (!panel || !region || !adjust)
		return false;

	auto previewGeometry = CalculateBarThicknessPreviewGeometry(
		*panel, *region, UiInheritClass(region->inhX, region->inhY),
		*adjust, UiInheritClass(adjust->inhX, adjust->inhY));
	double sliderCenterY = previewGeometry.sliderCenterY;
	if (sliderThumb && sliderThumb->w.val > 0.0
		&& sliderThumb->h.val > 0.0)
		sliderCenterY = sliderThumb->inhY + sliderThumb->h.val / 2.0;
	geometry = CalculateBarThicknessFineDialGeometry(
		previewGeometry, sliderCenterY, panel->inhY,
		panel->inhY + panel->h.val);
	return geometry.valid;
}

BarThicknessFineDialHitZone HitTestBarThicknessFineDialFreshActivation(
	BarUISetClass& barUISet, int clientX, int clientY)
{
	BarThicknessFineDialGeometry geometry;
	if (!TryGetBarThicknessFineDialActivationGeometry(barUISet, geometry))
		return BarThicknessFineDialHitZone::None;
	// Popup 拥有独立点击/拖动语义，优先于下方 FineDial corridor。
	if (IsBarThicknessPreviewPopupHit(barUISet, clientX, clientY))
		return BarThicknessFineDialHitZone::None;
	double zoom = static_cast<double>(barUISet.barStyle.zoom);
	if (!IsBarClientPointInLogicalRect(
		clientX, clientY, zoom, geometry.ownershipCorridor))
		return BarThicknessFineDialHitZone::None;

	// 动画未完成时 corridor 仍归 FineDial 专用，但暂不允许激活。
	auto sliderThumb = barUISet.shapeMap[
		BarUISetShapeEnum::DrawAttributeBar_ThicknessSliderThumb];
	const auto hits = barUISet.PresentedExternalHits();
	if (hits ? !hits->thumbReady : (!sliderThumb || sliderThumb->w.val <= 0.0
		|| sliderThumb->h.val <= 0.0 || static_cast<double>(sliderThumb->pct.val) < 0.999999))
		return BarThicknessFineDialHitZone::Consumed;

	if (IsBarClientPointInLogicalRect(
		clientX, clientY, zoom, geometry.dragZone))
		return BarThicknessFineDialHitZone::Drag;
	if (IsBarClientPointInLogicalRect(
		clientX, clientY, zoom, geometry.clickZone))
		return BarThicknessFineDialHitZone::Consumed;
	return BarThicknessFineDialHitZone::Consumed;
}

bool IsBarThicknessFineDialDwellZone(
	BarUISetClass& barUISet, int clientX, int clientY)
{
	BarThicknessFineDialGeometry geometry;
	if (!TryGetBarThicknessFineDialActivationGeometry(barUISet, geometry))
		return false;
	return IsBarClientPointInLogicalRect(
		clientX, clientY, static_cast<double>(barUISet.barStyle.zoom),
		geometry.clickZone);
}

bool IsBarThicknessPrecisionDragHit(
	BarUISetClass& barUISet, int mx, int my)
{
	return HitTestBarThicknessFineDialFreshActivation(barUISet, mx, my)
		== BarThicknessFineDialHitZone::Drag;
}

namespace
{

	// 旁观实现已抽到 Bar.Haptics 与 PPT 翻页共用；主栏仍用自己的锁与 token 表，诊断事件名保持 bar_*。
	void ObserveBarHapticPointer(BarUISetClass& barOwner, UINT message, WPARAM wParam) noexcept
	{
		BarHaptics::ObservePenHapticPointer(barOwner.interaction->barHapticMutex,
			barOwner.interaction->barHapticTokens, message, wParam, "bar");
	}
}

void MarkBarTouchPointerMessage(ExMessage& message, bool cancelled = false,
	bool directDragScreenSample = false)
{
	// wheel 仅保留 dev 的输入来源标记；触觉凭据随 metadata 传递。
	message.wheel = BarHaptics::Marker(0, cancelled, directDragScreenSample);
}

bool IsBarTouchPointerMessage(const ExMessage& message)
{
	if (message.message != WM_MOUSEMOVE && message.message != WM_LBUTTONDOWN
		&& message.message != WM_LBUTTONUP && message.message != WM_LBUTTONDBLCLK)
		return false;
	const auto marker = static_cast<unsigned short>(message.wheel);
	if (message.message != WM_MOUSEWHEEL && message.message != WM_MOUSEHWHEEL
		&& (marker & 0x8000u) && (marker & 0x3fffu) >= 16) return true;
	return message.message != WM_MOUSEWHEEL
		&& (message.wheel == BarTouchPointerMessageMarker
			|| message.wheel == BarTouchCancelMessageMarker
			|| message.wheel == BarTouchDirectDragScreenMessageMarker
			|| message.wheel == BarTouchCancelScreenMessageMarker);
}

bool IsBarTouchCancelMessage(const ExMessage& message)
{
	if (message.message != WM_MOUSEMOVE && message.message != WM_LBUTTONDOWN
		&& message.message != WM_LBUTTONUP && message.message != WM_LBUTTONDBLCLK)
		return false;
	const auto marker = static_cast<unsigned short>(message.wheel);
	if (message.message != WM_MOUSEWHEEL && message.message != WM_MOUSEHWHEEL
		&& (marker & 0xc000u) == 0xc000u
		&& (marker & 0x3fffu) >= 16) return true;
	return message.message != WM_MOUSEWHEEL
		&& (message.wheel == BarTouchCancelMessageMarker
			|| message.wheel == BarTouchCancelScreenMessageMarker);
}

bool IsBarPointerCancelMessage(const ExMessage& message)
{
	return IsBarTouchCancelMessage(message)
		|| (message.message == WM_CANCELMODE
			&& message.wheel == BarPointerCancelMessageMarker);
}

bool IsBarTouchScreenMessage(const ExMessage& message)
{
	return message.message != WM_MOUSEWHEEL
		&& (message.wheel == BarTouchDirectDragScreenMessageMarker
			|| message.wheel == BarTouchCancelScreenMessageMarker);
}


bool IsBarCoordinateMessage(UINT message)
{
	switch (message)
	{
	case WM_MOUSEMOVE:
	case WM_MOUSEWHEEL:
	case WM_MOUSEHWHEEL:
	case WM_LBUTTONDOWN:
	case WM_LBUTTONUP:
	case WM_LBUTTONDBLCLK:
	case WM_MBUTTONDOWN:
	case WM_MBUTTONUP:
	case WM_MBUTTONDBLCLK:
	case WM_RBUTTONDOWN:
	case WM_RBUTTONUP:
	case WM_RBUTTONDBLCLK:
	case WM_XBUTTONDOWN:
	case WM_XBUTTONUP:
	case WM_XBUTTONDBLCLK:
		return true;
	default:
		return false;
	}
}

void ApplyBarBottomDockRigidHitTest(BarUISetClass& barOwner, ExMessage& message)
{
	if (!IsBarCoordinateMessage(message.message)
		|| IsBarTouchScreenMessage(message))
		return;
	const POINT logicalPoint = barOwner.BottomDockRigidHitTestPoint(
		POINT{ message.x, message.y });
	message.y = static_cast<short>(clamp(
		static_cast<int>(logicalPoint.y),
		static_cast<int>(SHRT_MIN), static_cast<int>(SHRT_MAX)));
	message.x = static_cast<short>(clamp(
		static_cast<int>(logicalPoint.x),
		static_cast<int>(SHRT_MIN), static_cast<int>(SHRT_MAX)));
}

void ApplyBarBottomDockBodyHitTestFromRigid(BarUISetClass& barOwner,
	ExMessage& message, int* visualY = nullptr, int* visualX = nullptr)
{
	if (!IsBarCoordinateMessage(message.message)
		|| IsBarTouchScreenMessage(message))
	{
		if (visualY) *visualY = message.y;
		if (visualX) *visualX = message.x;
		return;
	}
	POINT visualPoint{};
	const POINT logicalPoint = barOwner.BottomDockBodyHitTestPointFromRigid(
		POINT{ message.x, message.y }, &visualPoint);
	if (visualY) *visualY = visualPoint.y;
	if (visualX) *visualX = visualPoint.x;
	message.y = static_cast<short>(clamp(
		static_cast<int>(logicalPoint.y),
		static_cast<int>(SHRT_MIN), static_cast<int>(SHRT_MAX)));
	message.x = static_cast<short>(clamp(
		static_cast<int>(logicalPoint.x),
		static_cast<int>(SHRT_MIN), static_cast<int>(SHRT_MAX)));
}

bool BarScreenToLayout(BarUISetClass& barOwner,
	POINT& point, bool preserveScreenDuringDirectDrag = false)
{
	const auto presented = barOwner.BottomDockPresentedSnapshot();
	POINT presentedTranslation = presented.directTranslation;
	// WM_TOUCH 拖动采样保留物理屏幕坐标；其他命中和光源始终跟随实际 HWND。
	if (preserveScreenDuringDirectDrag)
		presentedTranslation =
			barOwner.DirectWindowPresentedTranslation(true);
	presentedTranslation.x += presented.hostedLayoutOffset.x;
	presentedTranslation.y += presented.hostedLayoutOffset.y;
	point = Inkeys::UI::Bar::BarScreenToLayoutPoint(
		point, presented.monitorOrigin,
		presentedTranslation);
	return true;
}

bool BarLayoutToScreen(BarUISetClass& barOwner, POINT& point)
{
	const auto presented = barOwner.BottomDockPresentedSnapshot();
	point = Inkeys::UI::Bar::BarLayoutToScreenPoint(
		point, presented.monitorOrigin, {presented.directTranslation.x + presented.hostedLayoutOffset.x,
		presented.directTranslation.y + presented.hostedLayoutOffset.y});
	return true;
}

namespace
{
	void RecordBarDragPointerArrival(BarUISetClass& barOwner, bool raw, const Pointer::Sample& sample)
	{
		auto& trace = barOwner.interaction->barPointerDragDiagnostics;
		if (!trace.active) return;
		if (raw) { ++trace.rawConsumed; trace.rawLatest = sample; }
		else { ++trace.nativeConsumed; trace.nativeLatest = sample; }
	}

	void RecordBarDragPointerDecision(BarUISetClass& barOwner, bool raw, bool accepted)
	{
		auto& trace = barOwner.interaction->barPointerDragDiagnostics;
		if (!trace.active) return;
		if (accepted) ++(raw ? trace.rawAccepted : trace.nativeAccepted);
		trace.rawBound = barOwner.interaction->barMouseGesture.RawBound();
		trace.rawDisabled = barOwner.interaction->barMouseGesture.RawDisabled();
		trace.rawActivityTime = barOwner.interaction->barMouseGesture.RawActivityTime();
	}

	void PublishBarPointerCancellation(BarUISetClass& barOwner)
	{
		// 整窗取消是窗口级批量清理：只撤销未激活凭据，已激活（动作已执行）的反馈保留（E3，design §10.6）。
		{ std::lock_guard lock(barOwner.interaction->barHapticMutex); barOwner.interaction->barHapticTokens.InvalidatePending(); }
		barOwner.interaction->barPointerCancelSerial.fetch_add(1, std::memory_order_release);
		barOwner.interaction->barPointerMouse.Cancel();
	}

	void RequestBarPointerCancellation(BarUISetClass& barOwner)
	{
		const auto ordinal = barOwner.pointerCancellation.activeOrdinal.load(std::memory_order_acquire);
		if (ordinal) barOwner.pointerCancellation.requestedOrdinal.store(ordinal, std::memory_order_release);
	}

	bool EnqueueBarPointerSample(BarUISetClass& barOwner, HWND window, ExMessage message,
		const Pointer::Sample& sample, std::uint64_t captureTicket, const BarHaptics::Click& haptic = {}, bool hapticPendingOnly = false);

	void RequestCurrentBarTouchCancellation(BarUISetClass& owner) noexcept;

	void FinishBarPointerSession(BarUISetClass& barOwner)
	{
		auto& inputState = *barOwner.interaction;
		const auto idle = Inkeys::UI::Bar::SnapshotPptIdleInput(barOwner);
		UpdatePptIdleInput(barOwner, idle.hovered, false);
		RecordBarDragPointerDecision(barOwner, false, false);
		if (inputState.barMouseArmed) inputState.barPointerMouse.FinishMouse();
		inputState.barMouseArmed = false;
		barOwner.pointerCancellation.activeOrdinal.store(0, std::memory_order_release);
		inputState.barPointerHapticSession.reset();
		inputState.barPointerSession.Reset();
		inputState.barMouseGesture.Reset();
	}

	bool BarPointerSessionActive(BarUISetClass& barOwner)
	{
		return barOwner.interaction->barPointerSession.Active() || barOwner.interaction->barMouseGesture.Active();
	}

	// UI3 激活反馈接收者：按钮在动作开始执行的瞬间通知；只对本接触的笔凭据发布，业务结果不影响。
	// 按下激活（色块改色、长按成功）与抬起激活都可，按下与抬起消息均携带同一凭据。
	void BarActivated(void* opaque) noexcept
	{
		const auto* context = static_cast<const MainInteractionAwaitContext*>(opaque);
		if (!context || !context->owner) return;
		auto& inputState = *context->owner->interaction;
		UiDiag::Log("bar",floating_window,"action","activated",0,&inputState.barPointerLatest,"haptic_is_separate=1");
		const auto& session = inputState.barPointerHapticSession;
		const auto& message = context->currentHapticMessage;
		const bool sameContact = session && message && session == message;
		const bool accepted = sameContact && BarHaptics::Activate(session, GetTickCount64())
			&& Inkeys::Drawing::Draw3::PublishProductHapticClick(session);
		Inkeys::Drawing::Draw3::HapticDiagnostics::Log("bar_click", "accepted=%d pointer=%u reason=%s", accepted,
			sameContact ? session->pointerId : 0, sameContact ? (accepted ? "queued" : "host_rejected")
			: !session ? "no_pen_session" : !message ? "no_pen_message" : "contact_mismatch");
	}
	// 主栏 worker 续接协程或推进长按期限时绑定本接收者；routed owner 未写凭据时自然无反馈。
	Inkeys::UI::UI3::ActivationFeedbackSink BarActivationSink(MainInteractionAwaitContext* context) noexcept
	{
		return { context, context ? &BarActivated : nullptr };
	}
	void PrepareBarMouseDragTracking(BarUISetClass& barOwner)
	{
		if (!barOwner.interaction->barMouseGesture.Active() || barOwner.interaction->barMouseArmed) return;
		// 只有连续交互候选准备私有补充；注册或配对失败不影响原生点击。
		const auto& down = barOwner.interaction->barMouseGesture.Latest();
		barOwner.interaction->barMouseArmed = barOwner.interaction->barPointerMouse.BeginMouse(down.screen, down.messageTime);
	}

	void BeginBarMouseDrag(BarUISetClass& barOwner)
	{
		(void)barOwner.interaction->barMouseGesture.BeginDrag();
	}

	// pendingOnly：窗口级取消（窗口取消序号）只撤销未激活的会话凭据；其余为接触级 Hard（E3，design §10.6）。
	void MakeBarPointerCancel(BarUISetClass& barOwner, ExMessage& message, bool pendingOnly = false)
	{
		RequestCurrentBarTouchCancellation(barOwner);
		UiDiag::Log("bar",floating_window,"session_cancel","cancel_requested",message.message,&barOwner.interaction->barPointerLatest,"tool_revision=%llu current_revision=%llu ordinal=%llu",static_cast<unsigned long long>(barOwner.interaction->barPointerModeRevision),static_cast<unsigned long long>(StateModeTransitionRevision()),static_cast<unsigned long long>(barOwner.pointerCancellation.activeOrdinal.load(std::memory_order_relaxed)));
		if (auto& session = barOwner.interaction->barPointerHapticSession) { if (pendingOnly) session->RevokePending(); else session->RevokeHard(); }
		if (auto* context = CurrentWorkerContext(barOwner)) context->currentHapticMessage.reset();
		FinishBarPointerSession(barOwner);
		Inkeys::UI::Bar::ResetPptIdleInput(barOwner);
		barOwner.interaction->barPointerLatest.kind = Pointer::Kind::Cancel;
		message = {};
		message.category = EM_MOUSE;
		message.message = WM_CANCELMODE;
		message.wheel = BarPointerCancelMessageMarker;
		message.x = SHRT_MIN;
		message.y = SHRT_MIN;
	}

	ULONGLONG BarPointerSampleTick(BarUISetClass& barOwner)
	{
		return barOwner.interaction->barPointerSampleReady ? barOwner.interaction->barPointerLatest.tick : GetTickCount64();
	}

	POINT BarPointerScreenPoint(BarUISetClass& barOwner, const ExMessage& message)
	{
		if (barOwner.interaction->barPointerSampleReady) return barOwner.interaction->barPointerLatest.screen;
		POINT point{ message.x, message.y };
		if (!IsBarTouchScreenMessage(message)) BarLayoutToScreen(barOwner, point);
		return point;
	}
}

void PrepareBarInteractionMessage(BarUISetClass& barOwner, ExMessage& message,
	bool preserveTouchScreenCoordinates,
	BarTouchScreenSample* touchScreenSample = nullptr,
	const Pointer::Sample* pointerSample = nullptr)
{
	if (touchScreenSample) touchScreenSample->ready = false;
	if (IsBarTouchScreenMessage(message))
	{
		const POINT screenPoint = pointerSample
			? pointerSample->screen : POINT{ message.x, message.y };
		if (touchScreenSample)
		{
			touchScreenSample->point = screenPoint;
			touchScreenSample->ready = true;
		}
		if (preserveTouchScreenCoordinates) return;

		const bool cancelled = IsBarTouchCancelMessage(message);
		POINT layoutPoint = screenPoint;
		BarScreenToLayout(barOwner, layoutPoint);
		message.x = static_cast<short>(clamp<LONG>(
			layoutPoint.x, SHRT_MIN, SHRT_MAX));
		message.y = static_cast<short>(clamp<LONG>(
			layoutPoint.y, SHRT_MIN, SHRT_MAX));
		MarkBarTouchPointerMessage(message, cancelled, false);
	}
	ApplyBarBottomDockRigidHitTest(barOwner, message);
}

namespace
{
	void ObservePptIdlePointer(BarUISetClass& barOwner, const ExMessage& incoming, const Pointer::Sample* sample,
		std::optional<bool> frozenHit = std::nullopt)
	{
		const bool down = incoming.message == WM_LBUTTONDOWN || incoming.message == WM_LBUTTONDBLCLK;
		if (!down && incoming.message != WM_MOUSEMOVE && incoming.message != WM_LBUTTONUP) return;
		bool inside = false;
		if (frozenHit) inside = *frozenHit;
		else for (;;)
		{
			const auto before = barOwner.BottomDockPresentedSnapshot();
			ExMessage rigid = incoming;
			PrepareBarInteractionMessage(barOwner, rigid, false, nullptr, sample);
			ExMessage body = rigid; ApplyBarBottomDockBodyHitTestFromRigid(barOwner, body);
			const POINT grip=barOwner.BottomDockGripHitTestPointFromRigid({rigid.x,rigid.y});
			const double zoom = (std::max)(0.000001, before.zoom);
			const auto main = barOwner.superellipseMap.find(BarUISetSuperellipseEnum::MainButton);
			const auto bar = barOwner.shapeMap.find(BarUISetShapeEnum::MainBar);
			inside = (main != barOwner.superellipseMap.end() && main->second
				&& barOwner.HitTestPresentedShape(*main->second, grip.x / zoom, grip.y / zoom))
				|| (bar != barOwner.shapeMap.end() && bar->second
					&& barOwner.HitTestPresentedShape(*bar->second, body.x / zoom, body.y / zoom));
			if (barOwner.BottomDockPresentedSnapshot().serial == before.serial) break;
		}
		const bool mouse = !IsBarTouchPointerMessage(incoming)
			&& (!sample || sample->source == Pointer::Source::Mouse);
		const auto previous = Inkeys::UI::Bar::SnapshotPptIdleInput(barOwner);
		const bool pressed = down ? inside : incoming.message == WM_LBUTTONUP ? false : previous.pressed;
		UpdatePptIdleInput(barOwner, mouse && inside, pressed, inside && down);
	}
	Inkeys::UI::Bar::Ui3FixtureWireValue FixtureWireFromMessage(const ExMessage& message) noexcept
	{
		return { reinterpret_cast<std::uintptr_t>(message.hwnd), message.message,
			(message.lbutton ? 1u : 0u) | (message.mbutton ? 2u : 0u) | (message.rbutton ? 4u : 0u),
			(message.ctrl ? 1u : 0u) | (message.shift ? 2u : 0u), message.category,
			message.x, message.y, message.wheel };
	}
	bool ReadBarPointerPosition(POINT* point) noexcept
	{
		if (!point) return false;
		bool leftDown = false;
		const auto result = Inkeys::UI::Bar::ReadFixturePointerForCurrentOwner(*point, leftDown);
		if (result == Inkeys::UI::Bar::Ui3FixturePointResult::NotInstalled)
		{
			if (boundWorkerContext && boundWorkerContext->owner->interaction->routed.load())
			{
				*point = boundWorkerContext->owner->interaction->barPointerLatest.screen;
				return boundWorkerContext->owner->interaction->barPointerSampleReady;
			}
			return GetCursorPos(point) != FALSE;
		}
		return result == Inkeys::UI::Bar::Ui3FixturePointResult::Available;
	}
}

namespace
{
	LRESULT ApplyMainAttributeCapture(BarUISetClass& barOwner, HWND window, UINT message, WPARAM action, LPARAM value) noexcept;
	bool UpdateMainAttributeCapture(BarUISetClass& barOwner, std::atomic_uint64_t& attribute, std::uint64_t ticket, bool start) noexcept
	{
		if (!ticket) return false;
		if (start)
		{
			// 逻辑接触来自 worker 已消费的 Down；即使 native Up/新 Down 先到也不丢 FIFO 编辑。
			if (barOwner.interaction->activeMainGestureCaptureTicket.load(std::memory_order_acquire) != ticket) return false;
			attribute.store(ticket, std::memory_order_release); return true;
		}
		return attribute.compare_exchange_strong(ticket, 0);
	}
	void RetainMainCaptureRelease(std::atomic_uint64_t& pending, std::uint64_t ticket) noexcept
	{
		auto current = pending.load(std::memory_order_acquire);
		while (current < ticket && !pending.compare_exchange_weak(current, ticket,
			std::memory_order_release, std::memory_order_acquire)) {}
	}
	void RequestMainCaptureRelease(BarUISetClass& barOwner, HWND window, std::uint64_t ticket) noexcept
	{
		if (!window || !ticket || barOwner.interaction->routed.load()) return;
		if (const auto* context = CurrentWorkerContext(barOwner); context && context->testHooks.releaseCapture)
			context->testHooks.releaseCapture(window, ticket, context->testHooks.releaseContext);
		else
		{
			// 队列满导致唤醒投递失败时，后续任一原生消息仍会消费保留票据；旧释放不能覆盖新释放。
			RetainMainCaptureRelease(barOwner.interaction->pendingMainNativeReleaseTicket, ticket);
			PostMessage(window, BarInputReleaseCaptureMessage, static_cast<WPARAM>(ticket), 0);
		}
	}
	void CancelAcceptedMainCapture(BarUISetClass& barOwner) noexcept
	{
		auto& inputState = *barOwner.interaction;
		HWND window; std::uint64_t ticket;Pointer::Touch::Identity route;
		{
			std::lock_guard lock(inputState.acceptedMainCaptureMutex);
			window = std::exchange(inputState.acceptedMainCaptureWindow, nullptr);
			ticket = std::exchange(inputState.acceptedMainCaptureTicket, 0);
			route=std::exchange(inputState.acceptedMainTouchRoute,{});
		}
		Pointer::Touch::RequestCancel(route);
		RequestMainCaptureRelease(barOwner, window, ticket);
	}
	std::uint64_t AcquireBarNativeCapture(BarUISetClass& barOwner, HWND window,Pointer::Touch::Identity route={});
	void ReleaseBarNativeCapture(BarUISetClass& barOwner, HWND window, std::uint64_t ticket);
	bool EnqueueMainInteractionMessage(BarUISetClass& barOwner, HWND window, ExMessage message, std::uint64_t captureTicket = 0,
		const BarQueuedPointerSample* pointer = nullptr);
}

namespace Inkeys::UI::Bar
{
	void RequestBarDragCancellation(BarUISetClass& barOwner, unsigned long long expectedSession,
		const std::atomic<unsigned long long>& serial,
		const std::atomic<unsigned long long>& activeSession,
		const std::atomic<bool>& active) noexcept
	{
		if (barOwner.pointerCancellation.RequestForDrag(expectedSession, serial, activeSession, active))
			WakeInteractionWorker();
	}

	Message::Reply DispatchAuthorizedFixtureIndex(HWND window, UINT message, WPARAM index, LPARAM extra) noexcept
	{
		auto& barOwner = DesktopBarInstance();
		if (message == Ui3FixtureIndexMessage)
		{
			Ui3FixtureWireValue wire;
			if (ReceiveAuthorizedFixtureIndex(window, index, extra, wire))
			{
				ExMessage input{};
				input.message = static_cast<USHORT>(wire.message);
				input.hwnd = window; input.category = EM_MOUSE;
				input.x = wire.x; input.y = wire.y; input.lbutton = wire.buttons == 1;
				MarkBarTouchPointerMessage(input, wire.wheel == BarTouchCancelScreenMessageMarker, true);
				bool enqueued = false;
				try
				{
					Inkeys::Inputs::SetKeyBoardDown(VK_LBUTTON, input.lbutton);
					enqueued = EnqueueMainInteractionMessage(barOwner, window, input);
				}
				catch (...) { RejectAuthorizedFixtureSource(Ui3FixtureSourceFailure::Enqueue); }
				FinishAuthorizedFixtureEnqueue(static_cast<std::uint32_t>(index), enqueued);
				if (!enqueued)
				{
					try { Inkeys::Inputs::SetKeyBoardDown(VK_LBUTTON, false); }
					catch (...) { RejectAuthorizedFixtureSource(Ui3FixtureSourceFailure::Enqueue); }
				}
			}
			// Discard 仍会调用原 WndProc，私有输入与被拒 OS 输入必须 Handled。
			return { Message::Action::Handled, 0 };
		}
		LRESULT result = 0;
		if (AuthorizedFixtureWindowMessageMustBeHandled(window, message, index, extra, result))
			return { Message::Action::Handled, result };
		return {};
	}
}

namespace
{

	bool FoldBarAutomatically(BarUISetClass& barOwner, bool preserveCurrentDrag = false)
	{
		if (barOwner.barState.fold) return false;
		barOwner.barState.fold = true;
		if (preserveCurrentDrag)
			barOwner.interaction->barPointerFoldAtDown = true; // 仅本手势发起的收起可以更新其基线。
		barOwner.CollapseAuxiliaryPanels(!preserveCurrentDrag);
		barOwner.ClearBottomDockCenterForFold();
		barOwner.UpdateRendering(false);
		return true;
	}

	bool HasAuxiliaryPanelsToClose(const BarUISetClass& owner)
	{
		// 读取交互目标；退场动画由已经请求的帧继续推进。
		const auto& barState = owner.barState;
		const auto& draw = barState.drawAttributeBar;
		return barState.drawAttribute || barState.geometryAttribute
			|| barState.eraserAttribute || barState.eraserSensitivityOpen || barState.recallAttribute
			|| barState.moreExpanded || draw.penTypeMenuOpen || draw.penTypeExtensionPress
			|| draw.penTypeFreeLinePress || draw.colorPickerOpen || draw.colorPickerPointerCapture
			|| owner.colorPicker.colorPickerPointerPressed || draw.thicknessViewMode != ThicknessViewMode::Preview
			|| draw.thicknessSliderHover || draw.thicknessSliderPinned || draw.thicknessSliderCapture
			|| draw.thicknessSliderPressed || draw.thicknessSliderDragging || draw.thicknessPreviewDragging
			|| draw.thicknessFineDialDragging || draw.thicknessFineDialPhysicsActive
			|| draw.thicknessFineDialActivationPreviewActive || draw.thicknessFineDialActivationDwellActive
			|| draw.thicknessSliderHoldHintActive || draw.thicknessSliderHoldLocked
			|| draw.thicknessAnnotationHover || draw.thicknessAnnotationHoverGrace
			|| draw.thicknessAnnotationPinned || draw.thicknessAnnotationClosePress
			|| draw.thicknessOverflowHover || draw.thicknessOverflowHoverGrace
			|| draw.thicknessOverflowPinned || draw.thicknessOverflowClosePress;
	}

	// 接受起笔后的唯一策略入口；通知锁存首笔构造资格，快照补充已发布的会话状态。
	void ApplyAcceptedStrokeAutoCollapsePolicy(BarUISetClass& barOwner, const AcceptedStrokeBegin& notice, Inkeys::UI::Bar::BarBottomDockMode dockMode)
	{
		using namespace Inkeys::UI::Bar;
		const auto shapeUi = Inkeys::Drawing::Draw3::ProductShapeUiSnapshot();
		const bool erasing = notice.kind == Inkeys::Drawing::Draw3::Bridge::CompletedStrokeKind::Eraser;
		if (ShouldPauseDrawingAutoCollapse(notice.shapeConstruction || (shapeUi && shapeUi->construction.active),erasing)) return;
		const int policy = erasing ? static_cast<int>(Inkeys::config.UI.Bar.AutoCollapse.Erasing)
			: static_cast<int>(Inkeys::config.UI.Bar.AutoCollapse.Drawing);
		if (ShouldAutoCollapse(policy,dockMode)) FoldBarAutomatically(barOwner);
	}

}

int Inkeys::UI::Bar::RunConstructionAutoCollapseProductionTest() noexcept
{
	auto& desktop = DesktopBarInstance();
	try
	{
		using namespace Inkeys::Drawing::Draw3;
		const auto saved = ProductShapeUiSnapshot();
		const bool folded = desktop.barState.fold;
		const int drawing = Inkeys::config.UI.Bar.AutoCollapse.Drawing, erasing = Inkeys::config.UI.Bar.AutoCollapse.Erasing;
		struct Restore
		{
			std::shared_ptr<const ShapeUiSnapshot> snapshot; bool fold; int drawing, erasing;
			~Restore(){ PublishShapeUiSnapshot(snapshot);DesktopBarInstance().barState.fold=fold;Inkeys::config.UI.Bar.AutoCollapse.Drawing=drawing;Inkeys::config.UI.Bar.AutoCollapse.Erasing=erasing; }
		} restore{saved,folded,drawing,erasing};
		int failures=0;
		const auto check=[&](bool ok,const char* label, std::source_location where = std::source_location::current()){ (void)Inkeys::Testing::Record(ok, label, where); if(!ok){++failures;std::fprintf(stderr,"[Construction.AutoCollapse] FAIL %s\n",label);}};
		AcceptedStrokeBegin notice{};notice.kind=Bridge::CompletedStrokeKind::Shape;
		for(const auto mode:{BarBottomDockMode::Floating,BarBottomDockMode::BottomDocked})for(const int policy:{1,2})
		{
			Inkeys::config.UI.Bar.AutoCollapse.Drawing=policy;desktop.barState.fold=false;
			auto snapshot=std::make_shared<ShapeUiSnapshot>();snapshot->construction.active=true;PublishShapeUiSnapshot(snapshot);
			ApplyAcceptedStrokeAutoCollapsePolicy(desktop, notice,mode);check(!desktop.barState.fold,"active construction pauses Drawing policy in both modes");
			// 首笔通知可先于空快照/未激活快照到达，仍须保护构造提示。
			notice.shapeConstruction=true;PublishShapeUiSnapshot({});ApplyAcceptedStrokeAutoCollapsePolicy(desktop, notice,mode);
			check(!desktop.barState.fold,"construction notice pauses Drawing before the first snapshot");
			PublishShapeUiSnapshot(std::make_shared<ShapeUiSnapshot>());ApplyAcceptedStrokeAutoCollapsePolicy(desktop, notice,mode);
			check(!desktop.barState.fold,"construction notice pauses Drawing with an inactive snapshot");
			notice.shapeConstruction=false;
			for(const auto kind:{Bridge::CompletedStrokeKind::Shape,Bridge::CompletedStrokeKind::Drawing})
			{
				desktop.barState.fold=false;notice.kind=kind;ApplyAcceptedStrokeAutoCollapsePolicy(desktop, notice,mode);
				check(static_cast<bool>(desktop.barState.fold)==ShouldAutoCollapse(policy,mode),"normal shapes and strokes retain the existing collapse policy");
			}
		}
		desktop.barState.fold=false;Inkeys::config.UI.Bar.AutoCollapse.Erasing=2;
		auto snapshot=std::make_shared<ShapeUiSnapshot>();snapshot->construction.active=true;PublishShapeUiSnapshot(snapshot);
		notice.kind=Bridge::CompletedStrokeKind::Eraser;notice.shapeConstruction=true;ApplyAcceptedStrokeAutoCollapsePolicy(desktop, notice,BarBottomDockMode::BottomDocked);
		check(desktop.barState.fold,"Eraser policy stays independent of construction");
		return failures?1:0;
	}
	catch(...){return 1;}
}

bool BarUISetClass::IsAutoCollapsePointerHit(POINT point)
{
	const HWND hit = WindowFromPoint(point);
	if (hit && (hit == floating_window || IsChild(floating_window, hit))) return true;
	// 使用成功上屏的区域，不能把整个透明 HWND 包络当成可点击主栏。
	std::lock_guard lock(borderCursorLightMutex);
	for (std::size_t i = 0; i < borderCursorVisibleRegionCount; ++i)
		if (PtInRect(&borderCursorVisibleRegions[i], point)) return true;
	return false;
}

struct BarUISetClass::DesktopInputHost
{
	static void PollGlobalMouseInput(BarUISetClass& owner);
	static LRESULT CancelMode(BarUISetClass& owner, HWND window);
	static LRESULT CaptureChanged(BarUISetClass& owner, HWND window);
};

void BarUISetClass::DesktopInputHost::PollGlobalMouseInput(BarUISetClass& owner)
{
	const auto& interaction = owner.interaction;
	using namespace Inkeys::UI::Bar;
	namespace Hook = Inkeys::Input::MouseHook;
	const auto mode = GetStateModeVersionedSnapshot();
	const auto dock = owner.bottomDockMode.load(std::memory_order_acquire);
	const bool blocked = offSignal || !floating_window || !IsWindowVisible(floating_window)
		|| Inkeys::UI::Setting::IsVisible() || Inkeys::UI::MessageBox::IsShowing();
	const int outsidePolicy = Inkeys::config.UI.Bar.AutoCollapse.OutsideClick;
	const BarAutoCollapseContext context{ mode.revision, AutoCollapseSceneRevision(),
		interaction->BarAutoCollapseNativeDownSerial.load(std::memory_order_acquire),
		outsidePolicy, dock, blocked, static_cast<bool>(owner.barState.fold) };
	if (!(context == interaction->barAutoCollapseContext))
	{
		interaction->barAutoCollapseContext = context;
		++interaction->barAutoCollapseContextRevision;
		interaction->barOutsideCollapse.Cancel();
	}
	const bool outsideEnabled = !blocked && !context.folded
		&& IsComputerInteractionMode(mode.state.StateModeSelect)
		&& ShouldAutoCollapse(outsidePolicy, dock);
	Hook::PublishRoute({ !blocked && !IsComputerInteractionMode(mode.state.StateModeSelect),
		outsideEnabled, interaction->barAutoCollapseContextRevision });
	Hook::Event event;
	// 顶层及颜色/粗细/Seek 嵌套等待共用此入口，有限批量不会饿死原生输入。
	for (unsigned int i = 0; i < 16 && Hook::TryPop(event); ++i)
	{
		if (event.kind == Hook::Kind::Wheel) { Hook::DispatchWheel(event); continue; }
		if (outsideEnabled && event.contextRevision == interaction->barAutoCollapseContextRevision)
		{
			if (owner.IsAutoCollapsePointerHit(POINT{ event.screen.x, event.screen.y })) interaction->barOutsideCollapse.Cancel();
			else interaction->barOutsideCollapse.Arm(
				Inkeys::Window::MessageDispatch::PostedTick(event.time),
				interaction->barAutoCollapseContextRevision);
		}
	}
	Hook::PollPptWheel();
	if (interaction->BarAutoCollapseNativeDownSerial.load(std::memory_order_acquire) != context.inputSerial)
		interaction->barOutsideCollapse.Cancel();
	if (interaction->barOutsideCollapse.Take(GetTickCount64(), interaction->barAutoCollapseContextRevision, outsideEnabled))
		FoldBarAutomatically(owner);

	std::array<AcceptedStrokeBegin, 16> notices{};
	std::size_t count = 0;
	{
		std::lock_guard lock(interaction->barAcceptedStrokeMutex);
		while (count < notices.size() && interaction->barAcceptedStrokeCount != 0)
		{
			notices[count++] = interaction->barAcceptedStrokes[interaction->barAcceptedStrokeRead];
			interaction->barAcceptedStrokeRead = (interaction->barAcceptedStrokeRead + 1) % interaction->barAcceptedStrokes.size();
			--interaction->barAcceptedStrokeCount;
		}
	}
	for (std::size_t i = 0; i < count; ++i)
	{
		const auto& notice = notices[i];
		if (offSignal || !Inkeys::Drawing::Draw3::ProductHost().IsAcceptedStrokeCurrent(notice)) continue;
		// 已完成的短笔迹仍是有效起笔；只检查场景身份，不检查聚合活动计数。
		// 停靠模式由友元调用方读取后传入，策略函数本身不访问受保护成员。
		ApplyAcceptedStrokeAutoCollapsePolicy(owner, notice, owner.bottomDockMode.load(std::memory_order_acquire));
	}
}

namespace
{
	bool InteractionCancelled(BarUISetClass& owner) noexcept
	{
		const auto* context = CurrentWorkerContext(owner);
		return context && context->cancelled;
	}
	std::uint64_t MainGestureCaptureTicket(BarUISetClass& owner) noexcept
	{
		const auto* context = CurrentWorkerContext(owner);
		return context ? context->gestureCaptureTicket : 0;
	}
	void RequestCurrentBarTouchCancellation(BarUISetClass& owner) noexcept
	{
		if (const auto* context = CurrentWorkerContext(owner))
			Pointer::Touch::RequestCancel(context->gestureTouchRoute);
	}
	void BeginMainGestureCapture(BarUISetClass& barOwner) noexcept
	{
		if (auto* context = CurrentWorkerContext(barOwner))
		{
			context->gestureCaptureTicket = context->currentCaptureTicket;
			context->gestureTouchRoute=context->currentTouchRoute;
			std::lock_guard lock(barOwner.interaction->mainAttributeCaptureMutex);
			barOwner.interaction->activeMainGestureCaptureTicket.store(context->gestureCaptureTicket, std::memory_order_release);
			barOwner.interaction->mainGestureCaptureOrdinal = barOwner.pointerCancellation.activeOrdinal.load(std::memory_order_acquire);
		}
	}

	void FreezeMainPresentedButtonHit(BarUISetClass& barOwner, SharedInputEnvelope& event)
	{
		if (!IsBarCoordinateMessage(event.main.message)) return;
		event.mainHitFrozen = true;
		for (;;)
		{
			// 先读代次、最后查暂停：两者之间发生的重载会让本次命中作废或在抬起时被代次拒绝。
			const auto layoutGeneration = barOwner.barButtonSet.LayoutGeneration();
			// mapping 与命中 maps 在同一奇偶发布边界内提交；读者不拼接跨帧的缩放和按钮。
			const auto before = barOwner.BottomDockPresentedSnapshot();
			event.mainButtonHit.reset();
			ExMessage rigid = event.main;
			PrepareBarInteractionMessage(barOwner, rigid, false, nullptr,
				event.pointer ? &event.pointer->sample : nullptr);
			ExMessage body = rigid; ApplyBarBottomDockBodyHitTestFromRigid(barOwner, body);
			const POINT grip=barOwner.BottomDockGripHitTestPointFromRigid({rigid.x,rigid.y});
			const double zoom = (std::max)(0.000001, before.zoom);
			const auto more = barOwner.barButtonSet.GetMoreButtonSnapshot();
			auto hitMore = [&](const auto& buttons)
			{
				for (const auto& button : buttons)
					if (button && barOwner.HitTestPresentedButton(*button, rigid.x / zoom, rigid.y / zoom))
					{ event.mainButtonHit = button; return true; }
				return false;
			};
			const bool moreHit = barOwner.barState.moreExpanded
				&& (hitMore(more.explicitMore) || hitMore(more.forcedOverflow));
			if (!moreHit)
				for (const auto& button : barOwner.barButtonSet.buttonList.Snapshot())
					if (button && barOwner.HitTestPresentedButton(*button, body.x / zoom, body.y / zoom))
					{ event.mainButtonHit = button; break; }
			// 布局已重载但新命中表尚未发布：旧矩形可能对应已移动或已替换的按钮，不给按钮命中。
			if (barOwner.barButtonSet.LayoutHitSuspended()
				|| barOwner.barButtonSet.LayoutGeneration() != layoutGeneration)
				event.mainButtonHit.reset();
			event.mainLayoutGeneration = layoutGeneration;
			bool diagnosticBackground=false;
			const auto shape=barOwner.shapeMap.find(BarUISetShapeEnum::MainBar);
			if(shape!=barOwner.shapeMap.end()&&shape->second)
				diagnosticBackground=barOwner.HitTestPresentedShape(*shape->second,body.x/zoom,body.y/zoom);
			const auto main=barOwner.superellipseMap.find(BarUISetSuperellipseEnum::MainButton);
			event.mainIdleHit=diagnosticBackground||(!moreHit&&event.mainButtonHit!=nullptr)||(main!=barOwner.superellipseMap.end()&&main->second
				&&barOwner.HitTestPresentedShape(*main->second,grip.x/zoom,grip.y/zoom));
			if (barOwner.BottomDockPresentedSnapshot().serial != before.serial) continue;
			event.surface.presentedRevision = before.serial;
			UiDiag::Log("bar",event.surface.window,"presented_hit",event.mainButtonHit?"button":"no_main_button",event.main.message,event.pointer?&event.pointer->sample:nullptr,"button=%p preset=%d presented=%llu rigid=%d,%d body=%d,%d zoom=%.4f background=%d ticket=%llu",event.mainButtonHit.get(),event.mainButtonHit?static_cast<int>(event.mainButtonHit->preset.load()):-1,static_cast<unsigned long long>(before.serial),rigid.x,rigid.y,body.x,body.y,zoom,diagnosticBackground,static_cast<unsigned long long>(event.surface.captureTicket));
			return;
		}
	}

	bool CanCoalesceMainInput(const SharedInputEnvelope& previous, const SharedInputEnvelope& next) noexcept
	{
		if (previous.pointer.has_value() != next.pointer.has_value()) return false;
		if (previous.pointer && (previous.pointer->cancelSerial != next.pointer->cancelSerial
			|| !SameBarContact(previous.pointer->sample, next.pointer->sample))) return false;
		return previous.forMain && next.forMain && !previous.fixtureSource && !next.fixtureSource
			&& previous.surface.window == next.surface.window
			&& previous.main.message == WM_MOUSEMOVE && next.main.message == WM_MOUSEMOVE
			&& previous.main.lbutton == next.main.lbutton && previous.main.rbutton == next.main.rbutton
			&& previous.main.mbutton == next.main.mbutton && previous.main.shift == next.main.shift
			&& previous.main.ctrl == next.main.ctrl && previous.main.wheel == next.main.wheel
			&& previous.surface.captureTicket == next.surface.captureTicket
				&& previous.surface.touchRegistration == next.surface.touchRegistration
				&& previous.surface.touchRouteGeneration == next.surface.touchRouteGeneration
			&& previous.surface.presentedRevision == next.surface.presentedRevision;
	}

	bool EnqueueMainInteractionMessage(BarUISetClass& barOwner, HWND window, ExMessage message, std::uint64_t captureTicket,
		const BarQueuedPointerSample* pointer)
	{
		message.hwnd = window;
		if (message.category == 0)
			message.category = EM_MOUSE;
		SharedInputEnvelope event;
		event.owner = &barOwner;
		event.forMain = true; event.main = message;
		if (message.message == WM_LBUTTONDOWN || message.message == WM_LBUTTONDBLCLK || message.message == WM_RBUTTONDOWN)
			event.action = CaptureBarAction(barOwner, pointer ? pointer->sample : Pointer::Sample{});
		if (pointer) event.pointer = *pointer;
		event.fixtureSource = Inkeys::UI::Bar::AuthorizedUi3FixtureSourceInstalled();
		event.surface.window = window;
		event.surface.message = message.message;
		event.surface.touch = IsBarTouchPointerMessage(message);
		event.surface.captureTicket = pointer ? pointer->captureToken : captureTicket;
		if(pointer&&pointer->sample.source==Pointer::Source::Touch){event.surface.touchRegistration=barOwner.interaction->barProducerRoute.registration;event.surface.touchRouteGeneration=barOwner.interaction->barProducerRoute.generation;}
		if (pointer)
		{
			event.surface.logicalPoint = pointer->layoutPoint;
			event.surface.logicalPointValid = true;
			event.surface.screenPoint = pointer->sample.screen;
			event.surface.messageTime = pointer->sample.messageTime;
			event.surface.tick = pointer->sample.tick;
		}
		FreezeMainPresentedButtonHit(barOwner, event);
		// 载荷整体交给共享邮箱；合并与准入回调仍在邮箱锁内执行，规则不变。
		const bool queued=SubmitMainContentInput(std::make_shared<SharedInputEnvelope>(std::move(event)),
			[](const void* previous, const void* next)
			{
				return CanCoalesceMainInput(*static_cast<const SharedInputEnvelope*>(previous),
					*static_cast<const SharedInputEnvelope*>(next));
			},
			[](const void* payload)
		{
			const auto& admitted = *static_cast<const SharedInputEnvelope*>(payload);
			if (admitted.main.message == WM_LBUTTONDOWN || admitted.main.message == WM_LBUTTONDBLCLK)
			{
				// 与 mailbox 准入同锁发布；溢出时连尚未被协程消费的 Down 也有准确释放票据。
				std::lock_guard lock(admitted.owner->interaction->acceptedMainCaptureMutex);
				admitted.owner->interaction->acceptedMainCaptureWindow = admitted.surface.window;
				admitted.owner->interaction->acceptedMainCaptureTicket = admitted.surface.captureTicket;
				admitted.owner->interaction->acceptedMainTouchRoute={admitted.surface.window,admitted.surface.touchRegistration,admitted.surface.touchRouteGeneration};
			}
			return true;
		});
		UiDiag::Log("bar",window,"queue",queued?"accepted":"mailbox_rejected",message.message,pointer?&pointer->sample:nullptr,"ticket=%llu",static_cast<unsigned long long>(captureTicket));
		return queued;
	}

	bool EnqueueBarPointerSample(BarUISetClass& barOwner, HWND window, ExMessage message,
		const Pointer::Sample& sample, std::uint64_t captureTicket, const BarHaptics::Click& haptic, bool hapticPendingOnly)
	{
		auto& inputState = *barOwner.interaction;
		if (sample.kind == Pointer::Kind::Down && sample.source == Pointer::Source::Touch)
			inputState.BarAutoCollapseNativeDownSerial.fetch_add(1, std::memory_order_acq_rel);
		BarQueuedPointerSample queued;
		queued.sample = sample;
		queued.hapticPendingOnly = hapticPendingOnly;
		queued.captureToken = captureTicket;
		queued.layoutPoint = {message.x, message.y};
		if (sample.source == Pointer::Source::Touch)
		{
			queued.layoutPoint = sample.screen;
			BarScreenToLayout(barOwner, queued.layoutPoint);
		}
		queued.cancelSerial = inputState.barPointerCancelSerial.load(std::memory_order_acquire);
		// 凭据与原生样本共用 FIFO 所有权，不恢复旧可回绕的 HiMsg metadata 索引。
		queued.haptic = haptic;
		// 原生来源准入和完整屏幕点按值固化，不能借可回绕索引或新光标解释排队的 Down。
		if (sample.source == Pointer::Source::Mouse && sample.kind == Pointer::Kind::Down)
			(void)queued.mouseAdmission.Begin(sample);
		if (sample.source == Pointer::Source::Touch)
			MarkBarTouchPointerMessage(message, sample.kind == Pointer::Kind::Cancel, true);
		message.category = EM_MOUSE;
		if (EnqueueMainInteractionMessage(barOwner, window, message, captureTicket, &queued)) return true;
		// 入队失败：动作未执行的凭据 Hard 撤销；窗口级取消样本只撤销未激活凭据（已激活即动作已执行，E3）。
		if (haptic) { if (hapticPendingOnly) haptic->RevokePending(); else haptic->RevokeHard(); }
		PublishBarPointerCancellation(barOwner);
		return false;
	}

	bool TryReadQueuedMainInput(BarUISetClass& barOwner, BYTE filter, SharedInputEnvelope& event)
	{
		auto& inputState = *barOwner.interaction;
		for (auto it = inputState.pendingMainInput.begin(); it != inputState.pendingMainInput.end(); ++it)
		{
			if ((it->main.category & filter) == 0) continue;
			event = std::move(*it);
			inputState.pendingMainInput.erase(it);
			if (!event.sourceObserved)
			{
				if (!Inkeys::UI::Bar::ObserveAuthorizedFixtureDequeue(FixtureWireFromMessage(event.main))) return false;
				event.sourceObserved = true;
			}
			auto& context = *CurrentWorkerContext(barOwner);
			context.currentButtonHit = event.mainButtonHit; context.currentHitFrozen = event.mainHitFrozen;
			context.currentLayoutGeneration = event.mainLayoutGeneration;
			context.currentCaptureTicket = event.pointer ? event.pointer->captureToken : event.surface.captureTicket;
			context.currentTouchRoute={event.surface.window,event.surface.touchRegistration,event.surface.touchRouteGeneration};
			return true;
		}
		return false;
	}

	struct MainInteractionMessageAwaiter
	{
		MainInteractionAwaitContext* bound;
		ExMessage* output;
		BYTE filter;
		bool preserveTouchScreenCoordinates;
		BarTouchScreenSample* screenSample;
		InteractionClock::time_point deadline;
		bool received = false;
		bool await_ready() const noexcept
		{
			return offSignal || !bound || bound->cancelled;
		}
		void await_suspend(std::coroutine_handle<> continuation) noexcept
		{
			auto& context = *bound;
			context.continuation = continuation; context.output = output;
			context.filter = filter; context.received = &received; context.deadline = deadline;
			context.preserveScreenCoordinates = preserveTouchScreenCoordinates;
			context.screenSample = screenSample;
		}
		bool await_resume() const noexcept { return received; }
	};

	MainInteractionMessageAwaiter NextBarInteractionMessage(BarUISetClass& owner, ExMessage& message, BYTE filter, HWND,
		bool preserveTouchScreenCoordinates = false, BarTouchScreenSample* screenSample = nullptr,
		InteractionClock::time_point deadline = InteractionClock::time_point::max())
	{
		return { CurrentWorkerContext(owner), &message, filter, preserveTouchScreenCoordinates, screenSample, deadline };
	}
bool TryReadBarPointerMessage(BarUISetClass& barOwner, ExMessage& message, BYTE filter, HWND window,
	bool preserveScreenCoordinates, BarTouchScreenSample* screenSample)
{
	auto& inputState = *barOwner.interaction;
	// 每次消费重新绑定，Raw/鼠标/键盘和无 metadata 消息不能继承上次笔凭据。
	if (auto* context = CurrentWorkerContext(barOwner)) context->currentHapticMessage.reset();
	if (screenSample) screenSample->ready = false;
	inputState.barPointerSampleReady = false;
	if (const auto routed = inputState.routed.load())
	{
		RoutedBarMailbox::Entry next;
		if (!(filter & EM_MOUSE) || !routed->Pop(next)) return false;
		// 入队时的映射和各面板成员属于同一已提交帧；worker 排队期间的动画不能改派 Down。
		if (next.frame.hits) barOwner.BindInputFrame(next.frame);
		const auto& input = next.input;
		const auto& sample = input.sample;
		auto& context = *CurrentWorkerContext(barOwner);
		context.currentCaptureTicket = input.captureToken;
		context.currentTouchRoute = {};
		context.currentHitFrozen = false;
		message = {};
		message.category = EM_MOUSE;
		const bool down = sample.kind == Pointer::Kind::Down;
		message.message = down ? WM_LBUTTONDOWN : sample.kind == Pointer::Kind::Up ? WM_LBUTTONUP : WM_MOUSEMOVE;
		message.lbutton = down || sample.kind == Pointer::Kind::Move;
		message.x = static_cast<short>(std::clamp<LONG>(input.layoutPoint.x, SHRT_MIN, SHRT_MAX));
		message.y = static_cast<short>(std::clamp<LONG>(input.layoutPoint.y, SHRT_MIN, SHRT_MAX));
		if (UiDiag::Enabled() && sample.kind != Pointer::Kind::Move)
		{
			const auto& hits = next.frame.hits;
			UiDiag::Log("bar", window, "routed_consume", "dequeued", message.message, &sample,
				"ticket=%llu hit=%llu layout=%ld,%ld frame_layout=%llu worker_layout=%llu",
				static_cast<unsigned long long>(input.captureToken), static_cast<unsigned long long>(hits ? hits->version : 0),
				input.layoutPoint.x, input.layoutPoint.y, static_cast<unsigned long long>(hits ? hits->layoutGeneration : 0),
				static_cast<unsigned long long>(barOwner.barButtonSet.LayoutGeneration()));
			if (down && hits)
			{
				const auto* redo = barOwner.barButtonSet.preset[static_cast<int>(BarButtonPresetEnum::Redo)];
				if (redo)
				{
					const auto it = hits->buttonById.find(redo->id);
					if (it != hits->buttonById.end())
					{
						const auto& hit = it->second;
						const auto& r = hit.boundsDip;
						UiDiag::Log("bar", window, "routed_redo", "bound", message.message, &sample,
							"rect_dip=%.2f,%.2f,%.2f,%.2f zoom=%.4f visible=%d enabled=%d worker_visible=%d",
							r.left, r.top, r.right, r.bottom, hits->zoom, hit.visible, hit.enabled, redo->IsVisible());
					}
				}
			}
		}
		if (!input.captureToken)
		{
			message.lbutton = false;
			inputState.barPointerLatest = sample;
			inputState.barPointerSampleReady = true;
			// 悬停没有动作身份；上一笔已排队的业务仍可在下一次 Down 前完成。
			context.action.reset();
			if (screenSample) *screenSample = {sample.screen, true};
			ApplyBarBottomDockRigidHitTest(barOwner,message);
			return true;
		}
		if (down)
		{
			next.action->cancelled = std::move(next.cancelled);
			BindBarAction(barOwner, context, *next.action);
			(void)inputState.barPointerSession.Begin(sample);
			// 白板宿主凭据与桌面路径同一写法：Down 建会话，每条消息绑定本接触凭据，B 的接收者据此核对。
			inputState.barPointerHapticSession = input.haptic;
			barOwner.pointerCancellation.activeOrdinal.store(++inputState.barPointerNextOrdinal);
			inputState.barPointerModeRevision = GetStateModeVersionedSnapshot().revision;
			inputState.barPointerFoldAtDown = barOwner.barState.fold;
		}
		else if (!inputState.barPointerSession.Accept(sample) || sample.kind == Pointer::Kind::Cancel)
		{
			{ std::lock_guard lock(inputState.actionMutex); inputState.consumedAction.reset(); }
			UiDiag::Log("bar", window, "routed_consume", sample.kind == Pointer::Kind::Cancel ? "cancel" : "session_rejected",
				WM_CANCELMODE, &sample, "ticket=%llu", static_cast<unsigned long long>(input.captureToken));
			MakeBarPointerCancel(barOwner, message, sample.kind == Pointer::Kind::Cancel && input.hapticPendingOnly);
			// 单个接触的取消交给当前手势收尾；冻结和失效会话仍须退出整个协程。
			if (barOwner.colorPicker.colorPickerPointerPressed && sample.kind == Pointer::Kind::Cancel && !routed->Frozen() &&
				sample.cancelReason == Pointer::CancelReason::Requested) context.action.reset();
			else context.cancelled = true;
			return true;
		}
		if (sample.kind == Pointer::Kind::Up) barOwner.pointerCancellation.activeOrdinal.store(0);
		context.currentHapticMessage = input.haptic;
		inputState.barPointerLatest = sample;
		inputState.barPointerSampleReady = true;
		if (sample.source != Pointer::Source::Mouse)
		{
			MarkBarTouchPointerMessage(message, false, preserveScreenCoordinates);
			if (preserveScreenCoordinates)
			{
				message.x = static_cast<short>(std::clamp<LONG>(sample.screen.x, SHRT_MIN, SHRT_MAX));
				message.y = static_cast<short>(std::clamp<LONG>(sample.screen.y, SHRT_MIN, SHRT_MAX));
			}
		}
		if (screenSample) *screenSample = {sample.screen, true};
		ApplyBarBottomDockRigidHitTest(barOwner, message);
		return true;
	}
	const bool productionOwner = InteractionWorkerRunning() && !OffscreenInteractionWorkerActive();
	if (productionOwner && barKeyboardShortcuts.Poll(false))
	{
		// 不在嵌套手势中执行命令，先走已有 cancel 路径退出控件引用栈。
		MakeBarPointerCancel(barOwner, message);
		return true;
	}
	for (;;)
	{
		const auto ordinal = barOwner.pointerCancellation.activeOrdinal.load(std::memory_order_acquire);
		if (ordinal && barOwner.pointerCancellation.requestedOrdinal.load(std::memory_order_acquire) == ordinal)
		{
			MakeBarPointerCancel(barOwner, message);
			return true;
		}
		const bool desktopAvailable = !productionOwner || !BarPointerSessionActive(barOwner)
			|| Pointer::CheckInputDesktop();
		if (BarPointerSessionActive(barOwner)
			&& (inputState.barMouseGesture.SourceReplaced()
				|| !desktopAvailable
				|| GetStateModeVersionedSnapshot().revision != inputState.barPointerModeRevision
				|| static_cast<bool>(barOwner.barState.fold) != inputState.barPointerFoldAtDown))
		{
			if(UiDiag::Enabled()) { UiDiag::ErrorScope diagnosticError; UiDiag::Log("bar",window,"consumer_cancel",!desktopAvailable?"input_desktop_unavailable":inputState.barMouseGesture.SourceReplaced()?"source_replaced":GetStateModeVersionedSnapshot().revision!=inputState.barPointerModeRevision?"tool_revision_changed":"fold_changed",WM_CANCELMODE,&inputState.barPointerLatest,"down_revision=%llu fold_at_down=%d",static_cast<unsigned long long>(inputState.barPointerModeRevision),inputState.barPointerFoldAtDown); }
			// 系统桌面失效在 owner 上撤销触摸租约；工具/折叠切换只取消当前交互。
			// 桌面失效是凭据级失效：先 Hard 撤销全部凭据（含已激活），随后的窗口取消只是收尾（E3，design §10.6）。
			if (!desktopAvailable)
			{
				{ std::lock_guard lock(inputState.barHapticMutex); inputState.barHapticTokens.Invalidate(); }
				PostMessageW(window, WM_CANCELMODE, 0, 0);
			}
			MakeBarPointerCancel(barOwner, message);
			return true;
		}
		const auto cancelSerial = inputState.barPointerCancelSerial.load(std::memory_order_acquire);
		if (inputState.barPointerObservedCancel != cancelSerial)
		{
			inputState.barPointerObservedCancel = cancelSerial;
			if (BarPointerSessionActive(barOwner))
			{
				MakeBarPointerCancel(barOwner, message, true); // 取消序号来自窗口级 PublishBarPointerCancellation
				return true;
			}
		}
		Pointer::Sample sample;
		if ((filter & EM_MOUSE) && inputState.barMouseArmed && inputState.barPointerMouse.TryPop(sample))
		{
			RecordBarDragPointerArrival(barOwner, true, sample);
			const bool cancelled = sample.kind == Pointer::Kind::Cancel;
			const bool accepted = inputState.barMouseGesture.AcceptRaw(sample);
			RecordBarDragPointerDecision(barOwner, true, accepted);
			if (cancelled)
			{
				inputState.barPointerMouse.FinishMouse();
				inputState.barMouseArmed = false;
				// 共享策略区分未绑定补充与拖动传输失效；不以业务已拖动扩大取消。
				if (accepted)
				{
					MakeBarPointerCancel(barOwner, message);
					return true;
				}
			}
			if (!accepted) continue;
			CurrentWorkerContext(barOwner)->currentHitFrozen = false;
			sample = inputState.barMouseGesture.Latest();
			inputState.barPointerLatest = sample;
			inputState.barPointerSampleReady = true;
			message = {};
			message.category = EM_MOUSE;
			message.message = sample.kind == Pointer::Kind::Up ? WM_LBUTTONUP : WM_MOUSEMOVE;
			message.lbutton = sample.kind != Pointer::Kind::Up;
			POINT point = sample.screen;
			BarScreenToLayout(barOwner, point);
			message.x = static_cast<short>(clamp<LONG>(point.x, SHRT_MIN, SHRT_MAX));
			message.y = static_cast<short>(clamp<LONG>(point.y, SHRT_MIN, SHRT_MAX));
			ObservePptIdlePointer(barOwner, message, &sample);
			ApplyBarBottomDockRigidHitTest(barOwner, message);
			if (screenSample) *screenSample = { sample.screen, true };
			if (sample.kind == Pointer::Kind::Up)
			{
				inputState.barMouseArmed = false;
				barOwner.pointerCancellation.activeOrdinal.store(0, std::memory_order_release);
				inputState.barPointerMouse.FinishMouse();
			}
			return true;
		}
		SharedInputEnvelope event;
		if (!TryReadQueuedMainInput(barOwner, filter, event)) return false;
		message = event.main;
		if (event.action && !event.pointer) BindBarAction(barOwner, *CurrentWorkerContext(barOwner), *event.action);
		BarQueuedPointerSample queued;
		const bool hasMetadata = event.pointer.has_value();
		if (hasMetadata) queued = *event.pointer;
		UiDiag::Log("bar",window,"consume","dequeued",message.message,hasMetadata?&queued.sample:nullptr,"cancel_serial=%llu observed_cancel=%llu button=%p hit_frozen=%d presented=%llu ticket=%llu",static_cast<unsigned long long>(queued.cancelSerial),static_cast<unsigned long long>(inputState.barPointerObservedCancel),event.mainButtonHit.get(),event.mainHitFrozen,static_cast<unsigned long long>(event.surface.presentedRevision),static_cast<unsigned long long>(event.surface.captureTicket));
		if (hasMetadata) RecordBarDragPointerArrival(barOwner, false, queued.sample);
		if (hasMetadata && queued.cancelSerial < inputState.barPointerObservedCancel) { UiDiag::Log("bar",window,"session","stale_cancel_serial",message.message,&queued.sample,""); continue; }
		if (IsBarPointerCancelMessage(message))
		{
			if (hasMetadata && queued.sample.kind == Pointer::Kind::Cancel
				&& queued.sample.source == Pointer::Source::Touch
				&& !inputState.barPointerSession.Accept(queued.sample)) continue;
			MakeBarPointerCancel(barOwner, message, hasMetadata && queued.hapticPendingOnly);
			return true;
		}
		const bool touch = IsBarTouchPointerMessage(message);
		const bool down = message.message == WM_LBUTTONDOWN || message.message == WM_LBUTTONDBLCLK;
		const bool pointer = down || message.message == WM_MOUSEMOVE || message.message == WM_LBUTTONUP;
		if (!pointer)
		{
			if (BarPointerSessionActive(barOwner) && IsBarCoordinateMessage(message.message)) continue;
			PrepareBarInteractionMessage(barOwner, message, preserveScreenCoordinates, screenSample);
			return true;
		}
		// 内部键盘/测试消息没有原生样本；真实 Mouse/Touch 均携带 owner 已固化的值。
		if (!hasMetadata && !touch)
		{
			ObservePptIdlePointer(barOwner, message, nullptr, down&&event.mainHitFrozen
				? std::optional<bool>(event.mainIdleHit) : std::nullopt);
			PrepareBarInteractionMessage(barOwner, message, preserveScreenCoordinates, screenSample);
			return true;
		}
		if (!hasMetadata)
		{
			queued.sample.source = touch ? Pointer::Source::Touch : Pointer::Source::Mouse;
			queued.sample.kind = down ? Pointer::Kind::Down
				: message.message == WM_LBUTTONUP ? Pointer::Kind::Up : Pointer::Kind::Move;
			queued.sample.screen = POINT{ message.x, message.y };
			if (!IsBarTouchScreenMessage(message)) BarLayoutToScreen(barOwner, queued.sample.screen);
			queued.sample.tick = GetTickCount64();
			queued.sample.generation = touch
				? (down ? ++inputState.barFixtureTouchGeneration
					: inputState.barPointerSession.Latest().generation) : 0;
			queued.cancelSerial = inputState.barPointerObservedCancel;
		}
		sample = queued.sample;
		if (!hasMetadata) RecordBarDragPointerArrival(barOwner, false, sample);
		if (down)
		{
			if (BarPointerSessionActive(barOwner))
			{
				if (!touch && inputState.barPointerSession.Active()) { UiDiag::Log("bar",window,"session","nonmouse_active",message.message,&sample,""); continue; }
				// 取消旧手势后原样重放下一接触，连同 frozen hit、来源证明和 capture 票据一起保留。
				inputState.pendingMainInput.push_front(std::move(event));
				MakeBarPointerCancel(barOwner, message);
				return true;
			}
			inputState.barPointerHapticSession = queued.haptic;
			if (touch) (void)inputState.barPointerSession.Begin(sample);
			else if (hasMetadata)
			{
				inputState.barMouseGesture = queued.mouseAdmission;
				if (!inputState.barMouseGesture.Active() || inputState.barMouseGesture.SourceReplaced())
				{
					inputState.barMouseGesture.Reset();
					UiDiag::Log("bar",window,"session","mouse_admission_inactive_or_replaced",message.message,&sample,"");
					continue;
				}
			}
			else if (!inputState.barMouseGesture.Begin(sample)) continue;
			if (event.action) BindBarAction(barOwner, *CurrentWorkerContext(barOwner), *event.action);
			barOwner.pointerCancellation.activeOrdinal.store(++inputState.barPointerNextOrdinal, std::memory_order_release);
			inputState.barPointerModeRevision = GetStateModeVersionedSnapshot().revision;
			inputState.barPointerFoldAtDown = barOwner.barState.fold;
		}
		else if (touch)
		{
			const bool accepted = inputState.barPointerSession.Accept(sample);
			RecordBarDragPointerDecision(barOwner, false, accepted);
			UiDiag::Log("bar",window,"session",accepted?"accepted":"source_or_generation_rejected",message.message,&sample,"session=%p active=%d",&inputState.barPointerSession,inputState.barPointerSession.Active());
			if (!accepted) continue;
		}
		else if (inputState.barMouseGesture.Active())
		{
			const bool accepted = inputState.barMouseGesture.AcceptNative(sample);
			RecordBarDragPointerDecision(barOwner, false, accepted);
			UiDiag::Log("bar",window,"session",accepted?"accepted":"source_or_generation_rejected",message.message,&sample,"session=%p active=%d",&inputState.barPointerSession,inputState.barPointerSession.Active());
			if (!accepted) continue;
			sample = inputState.barMouseGesture.Latest();
			if (sample.screen.x != queued.sample.screen.x || sample.screen.y != queued.sample.screen.y)
			{
				CurrentWorkerContext(barOwner)->currentHitFrozen = false;
				POINT layoutPoint = sample.screen;
				BarScreenToLayout(barOwner, layoutPoint);
				message.x = static_cast<short>(clamp<LONG>(layoutPoint.x, SHRT_MIN, SHRT_MAX));
				message.y = static_cast<short>(clamp<LONG>(layoutPoint.y, SHRT_MIN, SHRT_MAX));
			}
			if (sample.kind == Pointer::Kind::Cancel)
			{
				MakeBarPointerCancel(barOwner, message, hasMetadata && queued.hapticPendingOnly);
				return true;
			}
		}
		else if (inputState.barPointerSession.Active() || sample.kind == Pointer::Kind::Up
			|| message.lbutton) continue;
		if (sample.kind == Pointer::Kind::Up)
		{
			if (inputState.barMouseArmed) inputState.barPointerMouse.FinishMouse();
			inputState.barMouseArmed = false;
			barOwner.pointerCancellation.activeOrdinal.store(0, std::memory_order_release);
		}
		CurrentWorkerContext(barOwner)->currentHapticMessage = queued.haptic;
		inputState.barPointerLatest = sample;
		inputState.barPointerSampleReady = true;
		ObservePptIdlePointer(barOwner, message, &sample, down&&event.mainHitFrozen
			? std::optional<bool>(event.mainIdleHit) : std::nullopt);
		PrepareBarInteractionMessage(barOwner, message, preserveScreenCoordinates, screenSample, &sample);
		return true;
	}
}

	struct MainInteractionDelayAwaiter
	{
		MainInteractionAwaitContext* bound;
		InteractionClock::time_point deadline;
		bool received = false;
		bool await_ready() const noexcept
		{
			return offSignal || !bound || bound->cancelled;
		}
		void await_suspend(std::coroutine_handle<> continuation) noexcept
		{
			auto& context = *bound;
			context.continuation = continuation; context.output = nullptr;
			context.filter = 0; context.received = &received; context.deadline = deadline;
		}
		void await_resume() const noexcept {}
	};
	template<class Rep, class Period> MainInteractionDelayAwaiter InteractionDelay(BarUISetClass& owner,
		std::chrono::duration<Rep, Period> delay) noexcept
	{
		return { CurrentWorkerContext(owner), InteractionClock::now() + delay };
	}

	// 插件请求的点击由哪个执行者队列交给这个主栏实例。预览与测试实例没有。
	std::optional<Inkeys::Plugin::UiActionOwner> PluginActionOwner(const BarUISetClass& barOwner) noexcept
	{
		if (&barOwner == &DesktopBarInstance()) return Inkeys::Plugin::UiActionOwner::Desktop;
		if (barOwner.interaction->pluginOwner.load(std::memory_order_acquire)) return Inkeys::Plugin::UiActionOwner::Whiteboard;
		return std::nullopt;
	}
	bool PluginActionsPending(const BarUISetClass& barOwner) noexcept
	{
		const auto owner = PluginActionOwner(barOwner);
		// 图形、橡皮、撤回、指示器等面板的手势逐条消息处理，按住期间协程也会回到顶层等待，
		// 所以另看接触是否还在；松手的那条消息处理完后自然轮到排队的点击。
		return owner && !BarPointerSessionActive(const_cast<BarUISetClass&>(barOwner)) && Inkeys::Plugin::GlobalUiCenter().HasActions(*owner);
	}

	bool ResumeMainInteraction(BarUISetClass& barOwner, MainInteractionAwaitContext& context, InteractionClock::time_point now,
		bool* consumedInput = nullptr)
	{
		if (!context.continuation) return false;
		const bool interrupted = context.action && context.action->cancelled && context.action->cancelled->load();
		// 插件的点击在顶层循环里执行（与快捷键同一处），这里只负责把停在顶层的协程叫醒。
		const bool pluginWork = context.idle && PluginActionsPending(barOwner);
		bool ready = offSignal || context.cancelled || interrupted || pluginWork || now >= context.deadline;
		bool received = false;
		if (!offSignal && !context.cancelled && context.output)
		{
			// 读取会先清空凭据；本轮没有新消息（长按期限续接）时恢复，按住期间的长按成功仍能核对同一接触。
			auto retainedHaptic = context.currentHapticMessage;
			received = TryReadBarPointerMessage(barOwner, *context.output, context.filter, floating_window,
				context.preserveScreenCoordinates, context.screenSample);
			if (!received && !context.currentHapticMessage) context.currentHapticMessage = std::move(retainedHaptic);
			if (received && consumedInput) *consumedInput = true;
			ready = ready || received;
		}
		if (!ready) return false;
		// 覆盖消息、长按截止时间与异步业务返回这三种续接入口。
		if (!context.cancelled && context.action && !BarActionCurrent(barOwner, *context.action, "interaction-continuation"))
		{
			context.cancelled = true;
			received = false;
		}
		if (context.received) *context.received = received;
		auto continuation = std::exchange(context.continuation, {});
		context.deadline = InteractionClock::time_point::max();
		// 续接期间按钮原语或控件在动作执行瞬间通知激活，由本接收者核对同一接触的笔凭据。
		Inkeys::UI::UI3::ActivationFeedbackScope activationFeedback(BarActivationSink(&context));
		continuation.resume();
		return true;
	}


	std::shared_ptr<BarUISetClass> HostedWhiteboardBar();
	void ProcessBarTooltipTimer(BarUISetClass& barOwner, HWND hWnd, WPARAM wParam);
	void ProcessBarPointerLeave(BarUISetClass& barOwner);
	void PublishBarHoverHintSource(BarUISetClass& barOwner, bool mouse, POINT screen, std::shared_ptr<BarButtonClass> main, bool more = false);

	// —— 主内容处理器回调：共享 worker 泵（Inkeys.UI.UI3:HostInput）对主栏消息做的每件事各对应一个。
	// opaque 始终是泵调用方传入的 MainInteractionAwaitContext。
	// 泵取出一条主栏消息：计时器/离开直接处理，取消清空暂存，其余进入有界暂存等待协程消费。
	void DispatchMainInteractionInput(std::shared_ptr<void> payload, void* opaque)
	{
		auto& context = *static_cast<MainInteractionAwaitContext*>(opaque);
		auto& event = *static_cast<SharedInputEnvelope*>(payload.get());
		auto& inputState = *context.owner->interaction;
		if (event.main.message == WM_TIMER) ProcessBarTooltipTimer(*context.owner, event.main.hwnd, event.main.wParam);
		else if (event.main.message == WM_MOUSELEAVE) ProcessBarPointerLeave(*context.owner);
		else if (!event.pointer && (event.main.message == WM_CANCELMODE || event.main.message == WM_CAPTURECHANGED
			|| event.main.message == WM_DESTROY))
		{
			inputState.pendingMainInput.clear(); context.cancelled = true;
			FinishBarPointerSession(*context.owner);
			Inkeys::UI::Bar::ResetPptIdleInput(*context.owner);
			// 取消/捕获丢失/销毁同样收起小尺寸悬停提示。
			PublishBarHoverHintSource(*context.owner, false, POINT{}, nullptr);
		}
		else if (!inputState.pendingMainInput.empty() && CanCoalesceMainInput(inputState.pendingMainInput.back(), event))
			inputState.pendingMainInput.back() = std::move(event);
		else if (inputState.pendingMainInput.size() < 512) inputState.pendingMainInput.push_back(std::move(event));
		else { inputState.pendingMainInput.clear(); context.cancelled = true; FinishBarPointerSession(*context.owner); Inkeys::UI::Bar::ResetPptIdleInput(*context.owner); CancelAcceptedMainCapture(*context.owner); }
	}
	bool ResumeMainInteractionInput(void* opaque, InteractionClock::time_point now)
	{
		auto& context = *static_cast<MainInteractionAwaitContext*>(opaque);
		return ResumeMainInteraction(*context.owner, context, now);
	}
	bool MainInteractionInputCancelled(void* opaque)
	{
		return static_cast<MainInteractionAwaitContext*>(opaque)->cancelled;
	}
	// 邮箱溢出：丢掉整个在途接触并显式取消；宁可取消点击，也不能丢 Up 后留下捕获。
	void CancelMainInteractionInputOnOverflow(void* opaque)
	{
		auto& context = *static_cast<MainInteractionAwaitContext*>(opaque);
		context.owner->interaction->pendingMainInput.clear(); context.cancelled = true;
		FinishBarPointerSession(*context.owner);
		Inkeys::UI::Bar::ResetPptIdleInput(*context.owner);
		CancelAcceptedMainCapture(*context.owner);
	}
	// 主栏的时间事件与表面 tick 共用同一 owner，长按重复不依赖绘制帧率。
	InteractionClock::time_point TickMainInteractionInput(BarUISetClass& barOwner, InteractionClock::time_point now)
	{
		auto deadline = Inkeys::UI::UI3::UiNoDeadline;
		// 插件界面服务：手势进行中也要让等待过久的点击到期；采样只由桌面主栏的这一处负责。
		if (const auto owner = PluginActionOwner(barOwner))
		{
			auto& center = Inkeys::Plugin::GlobalUiCenter();
			if (center.Active())
			{
				deadline = center.Expire(*owner, now);
				if (*owner == Inkeys::Plugin::UiActionOwner::Desktop && InteractionWorkerRunning())
				{
					deadline = (std::min)(deadline, center.Expire(Inkeys::Plugin::UiActionOwner::BarPlacement, now));
					// 白板翻页由绘制线程执行；用户按着不放时那边可能没有新的一轮，到期统一在这里处理。
					deadline = (std::min)(deadline, center.Expire(Inkeys::Plugin::UiActionOwner::WhiteboardPager, now));
					const auto whiteboard = HostedWhiteboardBar();
					// 白板翻页由绘制线程发布。白板可能早已静止休眠，对每个白板实例第一次采样时叫醒它一次。
					static const void* wokenWhiteboard = nullptr;
					if (std::exchange(wokenWhiteboard, whiteboard.get()) != whiteboard.get() && whiteboard)
						if (const auto mailbox = whiteboard->interaction->routed.load()) mailbox->wakeHost();
					deadline = (std::min)(deadline, Inkeys::UI::Bar::SamplePluginUi(barOwner, whiteboard.get(), now));
				}
			}
		}
		const auto wake = [&] {
			if (const auto mailbox = barOwner.interaction->routed.load()) mailbox->wakeHost();
			else Inkeys::UI::RenderPipeline::Request(Inkeys::UI::RenderPipeline::Client::Bar);
		};
		using Inkeys::UI::UI3::UiEarliest;
		bool idleDue = false;
		deadline = UiEarliest(deadline, barOwner.interaction->pptIdleDeadline.Consume(now, idleDue));
		if (idleDue) wake();
		bool hoverHintDue = false;
		deadline = UiEarliest(deadline, barOwner.interaction->hoverHintDeadline.Consume(now, hoverHintDue));
		if (hoverHintDue) wake();
		// 只唤醒，位图是否仍可缩小由渲染线程按本帧布局复核。
		bool capacityDue = false;
		deadline = UiEarliest(deadline, barOwner.interaction->capacityDeadline.Consume(now, capacityDue));
		if (capacityDue) wake();
		bool carouselDue = false;
		deadline = UiEarliest(deadline, barOwner.geometryAttribute.ConsumeCarouselWake(now,carouselDue));
		if (carouselDue) wake();
		{
			// 图形类别长按固定由期限推进提交，不经协程续接，需同样绑定激活接收者。
			Inkeys::UI::UI3::ActivationFeedbackScope activationFeedback(BarActivationSink(CurrentWorkerContext(barOwner)));
			deadline = UiEarliest(deadline, barOwner.geometryAttribute.ConsumeHoldWake(barOwner, now));
		}
		return deadline;
	}
	InteractionClock::time_point MainInteractionInputDeadline(void* opaque)
	{
		return static_cast<MainInteractionAwaitContext*>(opaque)->deadline;
	}

	// 生产循环与无窗口回归都经这里驱动共享泵；主栏部分由上面的回调完成。
	InteractionClock::time_point PumpSharedInteraction(MainInteractionAwaitContext& context,
		InteractionClock::time_point now)
	{
		return PumpInteractionWorker(&context, now);
	}


	std::stop_token InteractionBusinessCancellation(BarUISetClass& barOwner)
	{
		std::lock_guard lock(barOwner.interaction->interactionBusinessMutex);
		return barOwner.interaction->interactionBusinessStop.get_token();
	}
	void CancelInteractionBusiness(BarUISetClass& barOwner) noexcept
	{
		std::stop_source cancellation;
		{
			std::lock_guard lock(barOwner.interaction->interactionBusinessMutex);
			cancellation = barOwner.interaction->interactionBusinessStop;
		}
		cancellation.request_stop();
	}
	void DrainInteractionBusiness(BarUISetClass& barOwner)
	{
		std::unique_lock lock(barOwner.interaction->interactionBusinessMutex);
		barOwner.interaction->interactionBusinessDrained.wait(lock, [&barOwner]
		{
			return barOwner.interaction->interactionBusinessInFlight == 0 && !barOwner.interaction->interactionBusinessDrainScheduled;
		});
	}
	bool ResetInteractionBusiness(BarUISetClass& barOwner)
	{
		std::lock_guard lock(barOwner.interaction->interactionBusinessMutex);
		if (barOwner.interaction->interactionBusinessInFlight != 0 || barOwner.interaction->interactionBusinessDrainScheduled) return false;
		barOwner.interaction->interactionBusinessStop = std::stop_source{};
		return true;
	}
	void CALLBACK DrainInteractionBusinessQueue(PTP_CALLBACK_INSTANCE instance, void* opaque)
	{
		auto& barOwner = *static_cast<BarUISetClass*>(opaque);
		auto& inputState = *barOwner.interaction;
		(void)CallbackMayRunLong(instance);
		for (;;)
		{
			// 一个有界 FIFO 由一个 STA drain 执行，Shell/COM 不进入交互或渲染线程。
			const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
			for (;;)
			{
				InteractionBusinessJob job;
				bool cancelled = false;
				{
					std::lock_guard lock(inputState.interactionBusinessMutex);
					if (inputState.interactionBusinessQueue.empty()) break;
					job = std::move(inputState.interactionBusinessQueue.front()); inputState.interactionBusinessQueue.pop_front();
					cancelled = inputState.interactionBusinessStop.stop_requested();
				}
				// 退出后不再启动排队的外部组件；保存仍排空，dialog 自己消费 stop_token。
				if ((!cancelled || job.kind != InteractionBusinessKind::Component)
					&& (!job.identity || BarActionCurrent(barOwner, *job.identity, "component")))
					try { job.action(); } catch (...) {}
				{
					std::lock_guard lock(inputState.interactionBusinessMutex);
					--inputState.interactionBusinessInFlight;
				}
				WakeInteractionWorker();
			}
			if (SUCCEEDED(apartment)) CoUninitialize();
			const auto routed = inputState.routed.load();
			{
				std::lock_guard lock(inputState.interactionBusinessMutex);
				// apartment 清理期间收到的任务仍由当前 drain 接手，不遗漏通知。
				if (!inputState.interactionBusinessQueue.empty()) continue;
				inputState.interactionBusinessDrainScheduled = false;
				inputState.interactionBusinessDrained.notify_all();
			}
			// T5 可能正在等最后一个 STA 动作退出；释放队列锁后通知原宿主。
			if (routed) routed->wakeHost();
			return;
		}
	}
	bool SubmitInteractionBusiness(BarUISetClass& barOwner, std::function<void()> action,
		InteractionBusinessKind kind = InteractionBusinessKind::Persistence)
	{
		auto& inputState = *barOwner.interaction;
		std::optional<BarActionIdentity> identity;
		if (kind == InteractionBusinessKind::Component)
		{
			if (!barOwner.policy.actionsLive) return false;
			const auto* context = CurrentWorkerContext(barOwner);
			identity = context && context->action ? context->action : std::optional{CaptureBarAction(barOwner, {})};
		}
		std::lock_guard lock(inputState.interactionBusinessMutex);
		if (inputState.interactionBusinessQueue.size() >= 128
			|| (kind == InteractionBusinessKind::Component && inputState.interactionBusinessStop.stop_requested())) return false;
		inputState.interactionBusinessQueue.push_back({ std::move(action), kind, std::move(identity) }); ++inputState.interactionBusinessInFlight;
		if (inputState.interactionBusinessDrainScheduled) return true;
		inputState.interactionBusinessDrainScheduled = true;
		if (!TrySubmitThreadpoolCallback(DrainInteractionBusinessQueue, &barOwner, nullptr))
		{
			inputState.interactionBusinessQueue.pop_back(); --inputState.interactionBusinessInFlight;
			inputState.interactionBusinessDrainScheduled = false;
			inputState.interactionBusinessDrained.notify_all();
			return false;
		}
		return true;
	}

	void RequestInteractionMemorySave(BarUISetClass& barOwner)
	{
		barOwner.interaction->interactionMemorySaveRequested.store(true, std::memory_order_release);
		if (barOwner.interaction->interactionMemorySaveScheduled.exchange(true, std::memory_order_acq_rel)) return;
		if (!SubmitInteractionBusiness(barOwner, [&barOwner]
		{
			auto& inputState = *barOwner.interaction;
			for (;;)
			{
				inputState.interactionMemorySaveRequested.store(false, std::memory_order_release);
				(void)SetMemory();
				inputState.interactionMemorySaveScheduled.store(false, std::memory_order_release);
				if (!inputState.interactionMemorySaveRequested.load(std::memory_order_acquire)
					|| inputState.interactionMemorySaveScheduled.exchange(true, std::memory_order_acq_rel)) break;
			}
		})) barOwner.interaction->interactionMemorySaveScheduled.store(false, std::memory_order_release);
	}
	void PublishBarHoverHintSource(BarUISetClass& barOwner, bool mouse, POINT screen, std::shared_ptr<BarButtonClass> main, bool more)
	{
		// 只写请求槽（同一槽只保留最后一次）：桌面在渲染帧首应用，白板工作树在发布快照时应用。
		barOwner.RequestHoverHintSource(mouse, screen, std::move(main), more);
		if (!barOwner.interaction->routed.load()) Inkeys::UI::RenderPipeline::Request(Inkeys::UI::RenderPipeline::Client::Bar);
	}

	bool SetInteractionPenColor(BarUISetClass& barOwner, COLORREF color, bool save = true, std::uint64_t revision = 0)
	{
		if (!barOwner.CanExecuteInputAction("pen-color")) return false;
		const bool accepted = SetPenColorIfRevision(color, revision ? revision : barOwner.interaction->barPointerModeRevision, false);
		if (accepted && save) RequestInteractionMemorySave(barOwner);
		return accepted;
	}
	bool SetInteractionPenWidthIfRevision(BarUISetClass& barOwner, double width, std::uint64_t revision, bool save = true)
	{
		if (!barOwner.CanExecuteInputAction("pen-width")) return false;
		const bool accepted = SetPenWidthIfRevision(width, revision, false);
		if (accepted && save) RequestInteractionMemorySave(barOwner);
		return accepted;
	}
	bool SetInteractionPenWidthPresetIfRevision(BarUISetClass& barOwner, int preset, std::uint64_t revision, bool save = true)
	{
		if (!barOwner.CanExecuteInputAction("pen-width-preset")) return false;
		const bool accepted = SetPenWidthPresetIfRevision(preset, revision, false);
		if (accepted && save) RequestInteractionMemorySave(barOwner);
		return accepted;
	}

	template<class AskConfirmation, class CloseApplication>
	bool RunMainCloseConfirmation(std::stop_token cancellation,
		AskConfirmation&& ask, CloseApplication&& close)
	{
		if (offSignal || cancellation.stop_requested()) return false;
		const auto result = ask();
		if (result != Inkeys::UI::MessageBox::Result::Ok || offSignal || cancellation.stop_requested()) return false;
		close();
		return true;
	}

	template<class Action> InteractionTask<std::invoke_result_t<Action>> RunInteractionBusiness(BarUISetClass& barOwner, Action action)
	{
		using Result = std::invoke_result_t<Action>;
		struct Completion { std::optional<Result> value; std::atomic_bool ready = false; };
		auto completion = std::make_shared<Completion>();
		const auto* context = CurrentWorkerContext(barOwner);
		const auto identity = context && context->action ? *context->action : CaptureBarAction(barOwner, {});
		if (!SubmitInteractionBusiness(barOwner, [completion, &barOwner, identity, action = std::move(action)]() mutable
		{
			try { completion->value.emplace(barOwner.policy.actionsLive && BarActionCurrent(barOwner, identity, "dialog") ? action() : Result{}); }
			catch (...) { completion->value.emplace(); }
			completion->ready.store(true, std::memory_order_release);
		}, InteractionBusinessKind::Dialog)) co_return Result{};
		while (!completion->ready.load(std::memory_order_acquire) && !offSignal && !InteractionCancelled(barOwner))
			co_await InteractionDelay(barOwner, std::chrono::milliseconds(8));
		if (!completion->ready.load(std::memory_order_acquire)) co_return Result{};
		co_return std::move(*completion->value);
	}

	// 离屏 worker 在线程内绑定桌面实例的续接上下文，退出前排空暂存输入。
	void* BeginMainInteractionWorkerContext()
	{
		auto& owner = DesktopBarInstance();
		auto& context = owner.interaction->workerContext;
		context = { &owner };
		boundWorkerContext = &context;
		return &context;
	}
	void EndMainInteractionWorkerContext(void* opaque)
	{
		auto& context = *static_cast<MainInteractionAwaitContext*>(opaque);
		context.owner->interaction->pendingMainInput.clear();
		boundWorkerContext = nullptr;
		context = {};
	}
	void ResetPendingMainInteractionInput() { DesktopBarInstance().interaction->pendingMainInput.clear(); }
	// 无 Window Service/Draw3 Host 且进程未在退出时，才允许建立无窗口输入 owner。
	bool MainInteractionOffscreenWorkerAllowed()
	{
		return !(Inkeys::Window::GetService().Running() || Inkeys::Drawing::Draw3::ProductRunning() || offSignal);
	}
	bool QueueMainInteractionComponentAction(std::function<void()> action)
	{
		return SubmitInteractionBusiness(boundWorkerContext ? *boundWorkerContext->owner : DesktopBarInstance(), std::move(action), InteractionBusinessKind::Component);
	}

	// UI3 的表面输入拒绝诊断经这里转回产品的指针诊断通道，输出文本与迁移前相同。
	void ForwardSurfaceInputDiagnostic(HWND window, const char* stage, const char* reason,
		UINT message, const char* detail) noexcept
	{
		UiDiag::Log("surface", window, stage, reason, message, nullptr, "%s", detail);
	}
	bool PointerDiagnosticsEnabled() noexcept { return UiDiag::Enabled(); }
	// 静态登记：出口是原子函数指针（常量初始化），不依赖跨模块的静态初始化顺序；
	// 表面事件可能早于主内容处理器的登记到达，所以不放进 MainInteractionHandlerScope。
	const bool surfaceInputDiagnosticSinkInstalled =
		(SetSurfaceInputDiagnosticSink(&ForwardSurfaceInputDiagnostic, &PointerDiagnosticsEnabled), true);

}

bool BarUISetClass::QueueComponentAction(std::function<void()> action)
{
	if (!policy.actionsLive || !action || OffscreenInteractionWorkerActive()) return false;
	if (!interaction->routed.load()) return QueueInteractionComponentAction(std::move(action));
	return SubmitInteractionBusiness(*this, std::move(action), InteractionBusinessKind::Component);
}

void BarUISetClass::CancelRoutedInput(Pointer::CancelReason reason)
{
	if (const auto mailbox = interaction->routed.load())
	{
		if (mailbox->CancelContacts(false, reason)) interaction->actionEpoch.fetch_add(1);
		WakeInteractionWorker();
	}
}

namespace Inkeys::UI::Bar
{
	shared_ptr<BarButtonClass> HitPresentedLayoutButtonForTest(POINT point)
	{
		SharedInputEnvelope event;
		event.main.message = WM_LBUTTONDOWN;
		event.main.x = static_cast<short>(point.x);
		event.main.y = static_cast<short>(point.y);
		FreezeMainPresentedButtonHit(DesktopBarInstance(), event);
		return event.mainButtonHit;
	}

	MainInteractionHandlerScope::MainInteractionHandlerScope(BarUISetClass& owner) : state_(owner.interaction.get())
	{
		std::lock_guard lock(state_->mainInteractionHandlerMutex);
		if (state_->mainInteractionHandlerUsers != 0)
		{
			++state_->mainInteractionHandlerUsers;
			return;
		}
		MainContentHandler handler;
		handler.dispatch = DispatchMainInteractionInput;
		handler.resume = ResumeMainInteractionInput;
		handler.cancelled = MainInteractionInputCancelled;
		handler.overflow = CancelMainInteractionInputOnOverflow;
		handler.tick = [](InteractionClock::time_point now, void* opaque)
		{
			return TickMainInteractionInput(*static_cast<MainInteractionAwaitContext*>(opaque)->owner, now);
		};
		handler.deadline = MainInteractionInputDeadline;
		handler.beginWorker = BeginMainInteractionWorkerContext;
		handler.endWorker = EndMainInteractionWorkerContext;
		handler.resetPending = ResetPendingMainInteractionInput;
		handler.offscreenWorkerAllowed = MainInteractionOffscreenWorkerAllowed;
		handler.queueComponentAction = QueueMainInteractionComponentAction;
		// 窗口与原有离屏回放保留默认键，使 PageControl 表面消息与桌面主栏继续保序。
		if (RegisterMainContentHandler(handler)) ++state_->mainInteractionHandlerUsers;
		else state_ = nullptr;
	}
	MainInteractionHandlerScope::~MainInteractionHandlerScope()
	{
		if (!state_) return;
		std::lock_guard lock(state_->mainInteractionHandlerMutex);
		if (--state_->mainInteractionHandlerUsers == 0) UnregisterMainContentHandler();
	}

	bool ApplyBarThicknessPresetIfRevision(BarUISetClass& barOwner, int preset, std::uint64_t revision, bool save)
	{
		// 与既有画笔按钮共用异步保存，图形面板不能在输入 worker 同步写盘。
		return SetInteractionPenWidthPresetIfRevision(barOwner, preset, revision, save);
	}
	bool ApplyBarPenColorIfRevision(BarUISetClass& barOwner, COLORREF color, std::uint64_t revision, bool save)
	{
		// 与绘制属性色块共用异步保存；按下时 revision 守卫，旧帧点击不改色。
		return SetInteractionPenColor(barOwner, color, save, revision);
	}

#if INKEYS_TESTING
	bool PumpBarCapacityDeadlineForTest(BarUISetClass& owner, InteractionClock::time_point now)
	{
		if (InteractionWorkerRunning()) return false;
		MainInteractionHandlerScope mainInput(owner);
		MainInteractionAwaitContext context{ &owner };
		auto& deadline = owner.interaction->capacityDeadline;
		if (!deadline.ticks.load()) return false;
		(void)PumpSharedInteraction(context, now);
		return deadline.ticks.load() == 0;
	}

	bool RunUi3BottomDockInteractionSequence(BarUISetClass& owner,
		const std::function<bool(const char*, POINT)>& render,
		double downNormalizedY,
		const std::function<BOOL(HWND, int, int)>& directMove,
		const std::function<void(const char*)>& beforeMove,
		const std::function<bool(unsigned, const char*, POINT)>& repeatRelease,
		bool expandAfterClick)
	{
		if (InteractionWorkerRunning() || floating_window || offSignal
			|| !directMove || !std::isfinite(downNormalizedY)
			|| downNormalizedY < 0.0 || downNormalizedY > 1.0) return false;
		// 直接驱动共享泵之前登记主内容处理器。
		MainInteractionHandlerScope mainInput(owner);
		// 与生产 worker 共用 mailbox、续接泵和真实 Seek；仅替换最终 SetWindowPos，不复制拖动算法。
		struct Access : BarUISetClass
		{
			static auto SeekEntry() { return &Access::Seek; }
		};
		MainInteractionAwaitContext context{ &owner };
		auto* previousContext = boundWorkerContext;
		boundWorkerContext = &context;
		InteractionTask<BarSeekResult> routine;
		struct Restore
		{
			MainInteractionAwaitContext& context;
			MainInteractionAwaitContext* previous;
			InteractionTask<BarSeekResult>& routine;
			~Restore()
			{
				context.cancelled = true;
				if (!routine.Done()) (void)ResumeMainInteraction(*context.owner, context, InteractionClock::now());
				FinishBarPointerSession(*context.owner); context.owner->interaction->pendingMainInput.clear();
				boundWorkerContext = previous;
			}
		} restore{ context, previousContext, routine };
		context.testHooks.directMove = directMove;
		const auto start = owner.BottomDockPresentedSnapshot();
		const auto mainButton = owner.superellipseMap[BarUISetSuperellipseEnum::MainButton];
		if (!start.serial || !mainButton) return false;
		const double stroke = mainButton->ft.has_value()
			? (std::max)(0.0, static_cast<double>(mainButton->ft->val)) : 0.0;
		const double actualHeight = (std::max)(0.000001,
			static_cast<double>(mainButton->h.val) + stroke);
		const double rootY = (start.mapping.baseTopDip + start.mapping.baseBottomDip) / 2.0;
		const double logicalGrab = rootY + (downNormalizedY - 0.5) * actualHeight;
		POINT pointer{ static_cast<LONG>(std::lround(start.mainCenterScreenX)),
			static_cast<LONG>(std::lround(start.monitorOrigin.y
				+ start.mapping.MapY(logicalGrab) * start.zoom + start.directTranslation.y)) };
		const auto enqueue = [&](UINT message)
		{
			ExMessage input{}; input.category = EM_MOUSE; input.message = message;
			input.lbutton = message != WM_LBUTTONUP;
			input.x = static_cast<short>(pointer.x); input.y = static_cast<short>(pointer.y);
			MarkBarTouchPointerMessage(input, false, true);
			if (!EnqueueMainInteractionMessage(owner, nullptr, input)) return false;
			(void)PumpSharedInteraction(context, InteractionClock::now());
			return true;
		};
		if (!enqueue(WM_LBUTTONDOWN)) return false;
		ExMessage down{};
		if (!TryReadBarPointerMessage(owner, down, EM_MOUSE, nullptr, true, nullptr)) return false;
		routine = (owner.*Access::SeekEntry())(down);
		routine.Start();
		if (routine.Done() || !render("Begin", pointer)) return false;
		if (expandAfterClick)
		{
			// 微移与 Up 之间不渲染，复用真实 Seek 的点击判定，再执行调用方的展开业务。
			if (!owner.barState.fold) return false;
			++pointer.x;
			if (!enqueue(WM_LBUTTONUP) || !routine.Done()) return false;
			const auto click = routine.operator co_await().await_resume();
			if (!click.allowClick) return false;
			owner.barState.fold = false;
			owner.RequestBottomDockCenterAfterExpand();
			owner.UpdateRendering(false);
			if (!render("ClickExpandRelease", pointer)) return false;
			for (unsigned frame = 0; frame < 125; ++frame)
				if (!render("ClickExpandRecovery", pointer)) return false;
			return render("ClickExpandDone", pointer);
		}
		// 按下取在途成功位置；后续捕获采样相对真实场景 dock 线，不能沿用桌面 Y。
		const double dockLine = ResolveBarBottomDockLine(start.monitorBounds, start.workArea,
			SceneBottomDockInsetDip(owner.barState.fold), static_cast<double>(start.dpi) / USER_DEFAULT_SCREEN_DPI,
			start.desktopDockLine);
		const double dockCenter = ResolveBarBottomDockCenterScreenY(dockLine,
			start.mapping.baseBottomDip - start.mapping.baseTopDip, 0.0, start.zoom);
		const double grabOffset = (downNormalizedY - 0.5) * actualHeight * start.zoom;
		const POINT origin{ pointer.x, static_cast<LONG>(std::lround(dockCenter + grabOffset)) };
		const auto move = [&](double x, double y, const char* phase, unsigned frames)
		{
			if (beforeMove) beforeMove(phase);
			pointer = { origin.x + static_cast<LONG>(std::lround(x * start.zoom)),
				origin.y + static_cast<LONG>(std::lround(y * start.zoom)) };
			if (!enqueue(WM_MOUSEMOVE) || routine.Done()) return false;
			for (unsigned frame = 0; frame < frames; ++frame)
				if (!render(phase, pointer)) return false;
			return true;
		};
		// 脱离和手动重捕获的首张失败候选都不换输入：重试仍从同一成功形状播种。
		if (!move(0, -12, "DockStretch", 3)
			|| !move(0, -35, "DetachFailure", 1)
			|| !render("DetachRetry", pointer)
			|| !render("Detached", pointer)
			|| !move(4, -35, "DirectMoveProbe", 1)
			|| !move(8, -35, "DirectMoveGlobalBarrier", 2)
			|| !move(12, -35, "DirectMoveAfterBarrier", 1)
			|| !move(0, -8, "RecaptureFailure", 1)
			|| !render("RecaptureRetry", pointer)
			|| !move(0, -8, "Recapture", 3)
			|| !move(60, -8, "CenterDetachRight", 3)
			|| !move(35, -8, "CenterCaptureRight", 3)
			|| !move(-60, -8, "CenterDetachLeft", 3)
			|| !move(-35, -8, "CenterCaptureLeft", 3)
			|| !move(60, -45, "BothDetach", 3)
			|| !move(0, -8, "BothCapture", 3)) return false;
		if (!move(65, -48, "ReleaseFloatingOffset", 2)
			|| !enqueue(WM_LBUTTONUP) || !routine.Done()) return false;
		routine.Rethrow();
		if (!render("ReleaseAbsorbFailure", pointer)) return false;
		// 吸收后立刻再按下，仍由同一生产 Seek 从成功快照建立下一手势。
		context.ResetWait();
		if (!enqueue(WM_LBUTTONDOWN)) return false;
		if (!TryReadBarPointerMessage(owner, down, EM_MOUSE, nullptr, true, nullptr)) return false;
		routine = (owner.*Access::SeekEntry())(down); routine.Start();
		if (routine.Done() || !render("ReleaseRetry", pointer)
			|| !move(0, 0, "ImmediateCapture", 2)
			|| !move(0, -50, "ImmediateDetach", 3)
			|| !enqueue(WM_LBUTTONUP) || !routine.Done()) return false;
		routine.Rethrow();
		if (!render("FinalRelease", pointer)) return false;
		if (!repeatRelease) return true;
		// 继续复用同一 owner/成功表面；每轮都从真实 Seek 按下，不能重建 fixture 隐藏累计扩窗。
		// 首轮三个目标作真实手势预热，后两轮从相同稳定状态比较，不混入legacy极端抓点。
		for (unsigned trial = 0; trial < 9; ++trial)
		{
			if (trial == 0)
				for (unsigned frame = 0; frame < 125; ++frame)
					if (!repeatRelease(trial, "RepeatSettle", pointer)) return false;
			const auto settled = owner.BottomDockPresentedSnapshot();
			const double settledRootY = (settled.mapping.baseTopDip + settled.mapping.baseBottomDip) / 2.0;
			pointer = { static_cast<LONG>(std::lround(settled.mainCenterScreenX)),
				static_cast<LONG>(std::lround(settled.monitorOrigin.y
					+ settled.mapping.MapY(settledRootY) * settled.zoom + settled.directTranslation.y)) };
			context.ResetWait();
			if (!enqueue(WM_LBUTTONDOWN)
				|| !TryReadBarPointerMessage(owner, down, EM_MOUSE, nullptr, true, nullptr)) return false;
			routine = (owner.*Access::SeekEntry())(down); routine.Start();
			if (routine.Done() || !repeatRelease(trial, "RepeatDown", pointer)) return false;
			const double centeredGripX = settled.mainCenterScreenX
				+ (static_cast<double>(settled.monitorBounds.left) + settled.monitorBounds.right) / 2.0
				- settled.rawBodyCenterScreenX;
			const double repeatDockLine = ResolveBarBottomDockLine(settled.monitorBounds, settled.workArea,
				SceneBottomDockInsetDip(owner.barState.fold), static_cast<double>(settled.dpi) / USER_DEFAULT_SCREEN_DPI,
				settled.desktopDockLine);
			const double repeatDockCenter = ResolveBarBottomDockCenterScreenY(repeatDockLine,
				settled.mapping.baseBottomDip - settled.mapping.baseTopDip, 0.0, settled.zoom);
			pointer = { static_cast<LONG>(std::lround(centeredGripX - 80.0 * settled.zoom)),
				static_cast<LONG>(std::lround(repeatDockCenter - 60.0 * settled.zoom)) };
			if (!enqueue(WM_MOUSEMOVE) || routine.Done()) return false;
			for (unsigned frame = 0; frame < 3; ++frame)
				if (!repeatRelease(trial, "RepeatOutside", pointer)) return false;
			const unsigned target = trial % 3;
			pointer = { static_cast<LONG>(std::lround(centeredGripX + (target == 1 ? 65.0 : 0.0) * settled.zoom)),
				static_cast<LONG>(std::lround(repeatDockCenter + (target == 2 ? -50.0 : 12.0) * settled.zoom)) };
			if (!enqueue(WM_MOUSEMOVE) || routine.Done()) return false;
			// 偶数轮终点和 Up 之间不运行 render；奇数轮先呈现并静止，覆盖两种交接时序。
			if (trial % 2)
				for (unsigned frame = 0; frame < 60; ++frame)
					if (!repeatRelease(trial, "RepeatHold", pointer)) return false;
			if (!enqueue(WM_LBUTTONUP) || !routine.Done()) return false;
			routine.Rethrow();
			if (!repeatRelease(trial, "RepeatRelease", pointer)) return false;
			// 立即Up可先提交一张末笔held，再真正交接Up；最多这两个明确阶段，不循环掩盖停滞。
			if (owner.BottomDockPresentedSnapshot().dragActive
				&& !repeatRelease(trial, "RepeatReleased", pointer)) return false;
			if (owner.BottomDockPresentedSnapshot().dragActive) return false;
			for (unsigned frame = 0; frame < 125; ++frame)
				if (!repeatRelease(trial, "RepeatTail", pointer)) return false;
		}
		// 远处浮动 → 居中底栏（实机「松手瞬间蓝框巨大」的路径）：先拖到远离底边处松手浮动，
		// 再从浮动位置一路拖回居中吸附区松手；逐帧经同一回调记录 ULW，供调用方断言窗口不越出手势表面。
		for (unsigned pass = 0; pass < 2; ++pass)
		{
			const unsigned trial = 9 + pass;
			const auto settled = owner.BottomDockPresentedSnapshot();
			const double settledRootY = (settled.mapping.baseTopDip + settled.mapping.baseBottomDip) / 2.0;
			pointer = { static_cast<LONG>(std::lround(settled.mainCenterScreenX)),
				static_cast<LONG>(std::lround(settled.monitorOrigin.y
					+ settled.mapping.MapY(settledRootY) * settled.zoom + settled.directTranslation.y)) };
			context.ResetWait();
			if (!enqueue(WM_LBUTTONDOWN)
				|| !TryReadBarPointerMessage(owner, down, EM_MOUSE, nullptr, true, nullptr)) return false;
			routine = (owner.*Access::SeekEntry())(down); routine.Start();
			if (routine.Done() || !repeatRelease(trial, pass ? "FarCenterDown" : "FarFloatDown", pointer)) return false;
			const POINT from = pointer;
			if (!pass)
			{
				// 同一次按住跨越左右两侧并立即反向，再接回原来的远距离松手轨迹。
				const LONG span = settled.monitorBounds.right - settled.monitorBounds.left;
				for (const LONG x : { settled.monitorBounds.left + span / 5, settled.monitorBounds.right - span / 5,
					settled.monitorBounds.left + span / 5 })
				{
					pointer = { x, from.y - static_cast<LONG>(std::lround(80.0 * settled.zoom)) };
					if (!enqueue(WM_MOUSEMOVE) || routine.Done() || !repeatRelease(trial, "FarReverse", pointer)) return false;
				}
			}
			// 浮动段同时横向偏离中线，回拖时斜向进入居中吸附区（横向位移远大于居中阈值）。
			POINT to = { static_cast<LONG>(std::lround(from.x - 100.0 * settled.zoom)),
				static_cast<LONG>(std::lround(from.y - 360.0 * settled.zoom)) };
			if (pass)
			{
				const double centeredGripX = settled.mainCenterScreenX
					+ (static_cast<double>(settled.monitorBounds.left) + settled.monitorBounds.right) / 2.0
					- settled.rawBodyCenterScreenX;
				const double farDockLine = ResolveBarBottomDockLine(settled.monitorBounds, settled.workArea,
					SceneBottomDockInsetDip(owner.barState.fold), static_cast<double>(settled.dpi) / USER_DEFAULT_SCREEN_DPI,
					settled.desktopDockLine);
				const double farDockCenter = ResolveBarBottomDockCenterScreenY(farDockLine,
					settled.mapping.baseBottomDip - settled.mapping.baseTopDip, 0.0, settled.zoom);
				to = { static_cast<LONG>(std::lround(centeredGripX)),
					static_cast<LONG>(std::lround(farDockCenter + 12.0 * settled.zoom)) };
			}
			constexpr unsigned steps = 8;
			for (unsigned step = 1; step <= steps; ++step)
			{
				pointer = { from.x + static_cast<LONG>(std::lround((to.x - from.x) * static_cast<double>(step) / steps)),
					from.y + static_cast<LONG>(std::lround((to.y - from.y) * static_cast<double>(step) / steps)) };
				if (!enqueue(WM_MOUSEMOVE) || routine.Done()) return false;
				for (unsigned frame = 0; frame < 2; ++frame)
					if (!repeatRelease(trial, pass ? "FarCenterMove" : "FarFloatMove", pointer)) return false;
			}
			if (!enqueue(WM_LBUTTONUP) || !routine.Done()) return false;
			routine.Rethrow();
			if (!repeatRelease(trial, pass ? "FarCenterRelease" : "FarFloatRelease", pointer)) return false;
			if (owner.BottomDockPresentedSnapshot().dragActive
				&& !repeatRelease(trial, pass ? "FarCenterReleased" : "FarFloatReleased", pointer)) return false;
			if (owner.BottomDockPresentedSnapshot().dragActive) return false;
			for (unsigned frame = 0; frame < 125; ++frame)
				if (!repeatRelease(trial, pass ? "FarCenterTail" : "FarFloatTail", pointer)) return false;
		}
		return true;
	}
#endif

	bool RunConstructionPromptTouchRouteTest(POINT screen)
	{
		if (InteractionWorkerRunning()) return false;
		auto& desktop = DesktopBarInstance();
		MainInteractionHandlerScope mainInput(desktop);
		// 使用普通 Bar 按钮的真实邮箱、来源会话和屏幕→Rigid 映射，不创建 HWND。
		MainInteractionAwaitContext context{ &desktop };
		auto* previous = boundWorkerContext;
		boundWorkerContext = &context;
		struct Restore
		{
			MainInteractionAwaitContext* previous;
			~Restore() { FinishBarPointerSession(DesktopBarInstance()); boundWorkerContext = previous; }
		} restore{previous};
		FinishBarPointerSession(desktop);
		unsigned consumed = 0, activations = 0;
		// 计数接收者代替主栏接收者：按钮须在 Up 认定点击时恰好激活一次，Down 不激活。
		Inkeys::UI::UI3::ActivationFeedbackScope feedback({&activations,
			[](void* count) noexcept { ++*static_cast<unsigned*>(count); }});
		for (unsigned phase = 0; phase < 3; ++phase)
		{
			Pointer::Sample sample;
			sample.source = Pointer::Source::Touch;
			sample.kind = phase == 0 ? Pointer::Kind::Down : Pointer::Kind::Up;
			sample.screen = screen; sample.tick = sample.messageTime = 4000 + phase;
			sample.generation = 901; sample.device = 9; sample.contact = 39;
			ExMessage translated{};
			translated.message = phase == 0 ? WM_LBUTTONDOWN : WM_LBUTTONUP;
			translated.lbutton = phase == 0;
			if (!EnqueueBarPointerSample(desktop, nullptr, translated, sample, 0)) return false;
			(void)PumpSharedInteraction(context, InteractionClock::now());
			ExMessage message{};
			if (!TryReadBarPointerMessage(desktop, message, EM_MOUSE, nullptr, false, nullptr))
			{
				if (phase < 2) return false;
				continue; // 同一触摸的迟到 Up 必须在来源会话层丢弃。
			}
			bool accepted = false;
			const unsigned activationsBefore = activations;
			if (!IsBarTouchPointerMessage(message) || IsBarPointerCancelMessage(message)
				|| !desktop.constructionPrompt.Pointer(desktop, message, false, &accepted)) return false;
			++consumed;
			const bool activated = activations != activationsBefore;
			if ((phase == 0 && (accepted || activated)) || (phase == 1 && (!accepted || !activated))) return false;
		}
		return consumed == 2 && activations == 1;
	}

	int RunSharedInteractionWorkerTests() noexcept
	{
		auto& desktop = DesktopBarInstance();
		if (InteractionWorkerRunning()) return 2;
		auto& inputState = *desktop.interaction;
		// 本回归直接驱动共享泵，并在内部建立离屏 worker；全程登记主内容处理器。
		MainInteractionHandlerScope mainInput(desktop);
		int failures = 0;
		const auto check = [&](bool value, const char* name, std::source_location where = std::source_location::current())
		{
			(void)Inkeys::Testing::Record(value, name, where);
			if (!value) { ++failures; std::fprintf(stderr, "[UI3Input] FAIL %s\n", name); }
		};
		{
			Inkeys::Testing::WorkspaceSceneScope scene(WorkspaceScene::Desktop);
			check(static_cast<bool>(scene), "drawing-refresh-workspace");
			const auto window = reinterpret_cast<HWND>(0x100);
			auto fixture = std::make_unique<BarUISetClass>(BarInstancePolicy::Desktop(), FrameTargetKind::ExternalContext);
			auto& owner = *fixture;
			const auto wake = [&] { return owner.frameSignals.wait.CurrentGeneration(); };
			const auto down = [&] {
				++owner.interaction->BarCanvasDrawingStartSerial;
				owner.HandleCanvasDrawingActivity(window, true);
			};
			const auto initialWake = wake();
			down();
			down();
			check(wake() == initialWake, "idle-desktop-strokes-do-not-request-a-frame");
			owner.barState.drawAttribute = true;
			down();
			check(!owner.barState.drawAttribute && wake() == initialWake + 1, "desktop-stroke-closes-open-panel-and-requests-a-frame");
			{
				std::lock_guard lock(owner.borderCursorLightMutex);
				owner.borderCursorInputAvailable = true;
				owner.borderCursorRawInputRegistered = true;
				owner.borderCursorLightReady = true;
				owner.borderCursorLightNearVisibleRegion = true;
			}
			down();
			check(!owner.borderCursorInputAvailable && wake() == initialWake + 2, "desktop-stroke-turns-off-third-light-and-requests-a-frame");
			down();
			check(wake() == initialWake + 2, "closed-third-light-does-not-wake-on-the-next-stroke");

			check(scene.Set(WorkspaceScene::Whiteboard), "drawing-refresh-switches-to-whiteboard");
			SetWhiteboardActive(true);
			const auto revision = hostedBarInputsRevision.load();
			down();
			down();
			check(hostedBarInputsRevision.load() == revision, "idle-parked-desktop-does-not-invalidate-whiteboard-inputs");
			if (BeginInteractionWorker())
			{
				struct WorkerScope { ~WorkerScope() { EndInteractionWorker(); } } worker;
				auto board = std::make_shared<BarUISetClass>(BarInstancePolicy::Whiteboard(), FrameTargetKind::ExternalContext);
				InitializeUI(*board);
				board->barState.drawAttribute = true;
				unsigned wakes = 0;
				const auto routed = BarUISetClass::RegisterRoutedInput(board, {74, 1}, [&] { ++wakes; }, true);
				const auto pump = [] { (void)PumpInteractionWorker(nullptr, InteractionClock::now()); };
				pump();
				check(routed && routed->InitialSnapshotPublished(), "whiteboard-publishes-initial-panel-snapshot");
				if (routed)
				{
					const auto opened = wakes;
					routed->NotifyCanvasContactStarted();
					pump();
					check(!board->barState.drawAttribute && wakes == opened + 1, "whiteboard-stroke-closes-open-panel-and-wakes-host");
					routed->NotifyCanvasContactStarted();
					pump();
					check(wakes == opened + 1, "idle-whiteboard-stroke-does-not-wake-host");
					Scene::EnvironmentSceneChannel history;
					Scene::EnvironmentSceneFacts facts;
					facts.workspace = Scene::Workspace::Whiteboard;
					facts.canUndo = true;
					history.Publish(facts);
					board->testSceneFactsSource = &history;
					// 两个所有者错峰打开，确认仅属于原请求。直接驱动共享泵，不依赖线程时序。
					// 旧计时器已到期但未投影，先让位，再复核本次新期限。
					board->barStyle.appliedSizeMode.store(static_cast<int>(BarSizeMode::Large));
					board->recallChrome = ApplyRecallChromeCommandResult({}, true, {true,true}, true);
					board->ArmRecallChromeIdleDeadline();
					board->recallChromeIdleDeadline = InteractionClock::now() - std::chrono::seconds(1);
					const auto initialRequest = routed->RequestPageMenu();
					pump();
					check(routed->PageMenuReady(initialRequest) && board->recallChrome.hold == RecallChromeHold::None
						&& board->recallChrome.layout == RecallChromeLayout::Compact && !board->AdvanceRecallChromeIdle(0.0),
						"page-yield-invalidates-expired-recall-deadline");
					// 清空后静止布局仍为撤回，换页后可用性也可相同。两者都要淘汰旧期限。
					for (int change = 0; change < 2; ++change)
					{
						if (change) ++facts.pageEpoch;
						else facts.canUndo = false;
						history.Publish(facts);
						board->recallChromeIdleDeadline = InteractionClock::now() - std::chrono::seconds(1);
						pump();
						check(board->recallChromeIdleArmed && board->recallChromeIdleDeadline > InteractionClock::now()
							&& board->recallChrome.layout == RecallChromeLayout::Compact
							&& !ResolveRecallChrome(board->recallChrome).popupOpen, "history-change-replaces-yield-deadline");
					}
					board->recallChromeIdleDeadline = InteractionClock::now() - std::chrono::seconds(1);
					pump();
					check(!board->recallChromeIdleArmed && board->recallChrome.layout == RecallChromeLayout::Undo
						&& !ResolveRecallChrome(board->recallChrome).undoEnabled, "empty-history-settles-to-disabled-undo");
					board->testSceneFactsSource = nullptr;
					const auto first = routed->RequestPageMenu();
					check(first && !routed->PageMenuReady(first), "page-menu-awaits-worker");
					routed->RequestDrawPanel(true);
					pump();
					check(!routed->PageMenuReady(first) && routed->LatestMenuRequest() > first
						&& board->barState.drawAttribute, "newer-draw-wins-over-page-confirmation");
					const auto cancelled = routed->RequestPageMenu();
					routed->CancelPageMenu(cancelled);
					pump();
					check(!routed->PageMenuReady(cancelled) && board->barState.drawAttribute,
						"cancelled-page-does-not-close-draw");
					const auto current = routed->RequestPageMenu();
					routed->CancelPageMenu(cancelled);
					pump();
					check(routed->PageMenuReady(current) && !board->barState.drawAttribute
						&& !BarUISetClass::HasExternalMenu(board->ExternalPanelMask()),
						"page-confirmation-follows-closed-bar-snapshot");
					routed->RequestDrawPanel(true);
					pump();
					check(!routed->PageMenuReady(current) && board->barState.drawAttribute,
						"draw-after-confirm-before-presentation-supersedes-page");
					board->barState.drawAttributeBar.penTypeMenuOpen = true;
					board->barState.eraserSensitivityOpen = true;
					const auto newer = routed->RequestPageMenu();
					pump();
					check(routed->PageMenuReady(newer) && !board->barState.drawAttributeBar.penTypeMenuOpen
						&& !board->barState.eraserSensitivityOpen, "page-menu-closes-bar-submenus");

					routed->Freeze();
					pump();
					check(routed->Unregister(), "retire-drawing-refresh-whiteboard-input");
					check(!routed->PageMenuReady(newer) && !routed->RequestPageMenu(),
						"frozen-registration-rejects-old-and-new-page-intents");
				}
			}
			else check(false, "drawing-refresh-starts-whiteboard-interaction-owner");
			scene.Set(WorkspaceScene::Desktop);
			SetWhiteboardActive(false);
		}
		{
			struct Probe
			{
				std::vector<int> received;
				InteractionClock::time_point due = InteractionClock::time_point::max();
			};
			MainContentHandler handler{};
			handler.dispatch = [](std::shared_ptr<void> event, void* ctx)
				{ static_cast<Probe*>(ctx)->received.push_back(*static_cast<int*>(event.get())); };
			handler.resume = [](void*, InteractionClock::time_point) { return false; };
			handler.cancelled = [](void*) { return false; };
			handler.overflow = [](void* ctx) { static_cast<Probe*>(ctx)->received.clear(); };
			handler.tick = [](InteractionClock::time_point, void* ctx) { return static_cast<Probe*>(ctx)->due; };
			handler.deadline = [](void* ctx) { return static_cast<Probe*>(ctx)->due; };
			const MainContentKey a{41, 2}, b{41, 3}, c{42, 2};
			auto first = std::make_shared<Probe>(), second = std::make_shared<Probe>(), third = std::make_shared<Probe>();
			check(RegisterMainContentHandler(handler, a, first) && RegisterMainContentHandler(handler, b, second)
				&& RegisterMainContentHandler(handler, c, third) && !RegisterMainContentHandler(handler, a, third),
				"main-content-key-includes-host-and-instance");
			const auto submit = [&](MainContentKey key, int n)
				{ return SubmitMainContentInput(std::make_shared<int>(n), nullptr, nullptr, key); };
			check(submit(a, 1) && submit(b, 2) && submit(c, 3), "keyed-main-content-submit");
			UnregisterMainContentHandler(b);
			const auto now = InteractionClock::now();
			first->due = now + std::chrono::milliseconds(500); third->due = now + std::chrono::milliseconds(10);
			check(PumpInteractionWorker(nullptr, now) == third->due && first->received == std::vector<int>{1}
				&& second->received.empty() && third->received == std::vector<int>{3} && !submit(b, 4),
				"unregister-removes-only-its-mailbox-and-deadline");
			UnregisterMainContentHandler(a);
			UnregisterMainContentHandler(c);
		}
		{
			Scene::EnvironmentSceneChannel scenes;
			// Debug 下整个 worker 自检共用一个大栈帧，完整主栏实例放到堆上，给输入协程留出栈空间。
			const auto desktopInstance = std::make_unique<BarUISetClass>(BarInstancePolicy::Desktop());
			const auto boardInstance = std::make_unique<BarUISetClass>(BarInstancePolicy::Whiteboard());
			const auto previewInstance = std::make_unique<BarUISetClass>(BarInstancePolicy::Preview());
			auto& desktop = *desktopInstance;
			auto& board = *boardInstance;
			auto& preview = *previewInstance;
			desktop.testSceneFactsSource = board.testSceneFactsSource = preview.testSceneFactsSource = &scenes;
			Scene::EnvironmentSceneFacts desktopFacts;
			desktopFacts.hasContent = true;
			scenes.Publish(desktopFacts);
			const auto desktopAction = desktop.CaptureInputActionCheck("button");
			Scene::EnvironmentSceneFacts boardFacts;
			boardFacts.workspace = Scene::Workspace::Whiteboard;
			boardFacts.canUndo = true;
			scenes.Publish(boardFacts);
			const auto boardAction = board.CaptureInputActionCheck("button");
			check(!desktop.ReadSceneFacts().active && desktop.ReadSceneFacts().facts.hasContent &&
				board.ReadSceneFacts().active && !board.ReadSceneFacts().facts.hasContent &&
				!preview.ReadSceneFacts().revision && !desktopAction(desktop) && boardAction(board),
				"bar-instances-read-their-own-scene-and-reject-late-action");
		}
		{
			Scene::EnvironmentSceneChannel scenes;
			const auto instance = std::make_unique<BarUISetClass>(BarInstancePolicy::Desktop());
			auto& owner = *instance;
			owner.testSceneFactsSource = &scenes;
			Scene::EnvironmentSceneFacts facts;
			scenes.Publish(facts);
			const auto action = CaptureBarAction(owner, {});
			const auto before = owner.interaction->discardedActions.load(std::memory_order_relaxed);
			check(BarActionCurrent(owner, action, "undo")
				&& owner.interaction->discardedActions.load(std::memory_order_relaxed) == before,
				"current-action-does-not-increment-discard-count");
			facts.workspace = Scene::Workspace::Presentation;
			scenes.Publish(facts);
			check(!BarActionCurrent(owner, action, "undo")
				&& owner.interaction->discardedActions.load(std::memory_order_relaxed) == before + 1,
				"stale-action-increments-discard-count-once");
			std::string message;
			FormatBarActionDiscard(owner.policy.workspaceTrim, "undo", action, BarInputKey(owner), ReadBarSceneIdentity(owner),
				[&message]<class... Args>(fmt::format_string<Args...> format, Args&&... args)
				{ message = fmt::format(format, std::forward<Args>(args)...); });
			check(message == fmt::format("instance=desktop env=ppt 丢弃过期主栏动作 host={} "
				"contentInstance=0 environment=0 revision=1 contactGeneration=0 action=undo targetEnv=desktop scene=1 "
				"currentHost={} currentContentInstance=0 currentEnv=ppt currentScene=2 currentActive=true",
				action.host.hostId, action.host.hostId), "stale-action-diagnostic-matches-both-identities");
		}
		{
			Inkeys::Testing::WorkspaceSceneScope scene(WorkspaceScene::Whiteboard);
			check(static_cast<bool>(scene), "routed-bar-test-workspace");
			std::array<std::shared_ptr<BarUISetClass>, 3> owners;
			std::array<std::shared_ptr<BarButtonClass>, 3> buttons;
			std::array<std::shared_ptr<BarInputRegistration>, 3> inputs;
			std::array<unsigned, 3> clicks{};
			std::function<bool(BarUISetClass&)> firstWhiteboardAction;
			auto wakes = std::make_shared<std::array<std::atomic_uint, 3>>();
			const std::array policies{BarInstancePolicy::Desktop(), BarInstancePolicy::Whiteboard(), BarInstancePolicy::Preview()};
			for (unsigned i = 0; i < owners.size(); ++i)
			{
				auto& owner = owners[i] = std::make_shared<BarUISetClass>(policies[i], FrameTargetKind::ExternalContext);
				InitializeUI(*owner);
				owner->barState.fold = false;
				auto& button = buttons[i] = std::make_shared<BarButtonClass>();
				button->hide = false;
				button->button.Initialization(0., 0., 60., 40., 4., 4., std::nullopt, RGB(30,30,30), std::nullopt);
				button->button.enable.Initialization(true);
				button->button.inhX = 3000; button->button.inhY = 2000;
				button->clickFunc = [&, i](BarUISetClass& receiver)
				{
					if (&receiver == owners[i].get()) ++clicks[i];
					if (i == 1) firstWhiteboardAction = receiver.CaptureInputActionCheck("button");
				};
				owner->barButtonSet.buttonList.Replace({button});
				owner->PreparePresentedButtonHits(GetStateModeSnapshot(), 1);
				owner->PublishPresentedButtonHits();
				inputs[i] = BarUISetClass::RegisterRoutedInput(owner, {71, i + 1}, [wakes, i] { ++(*wakes)[i]; });
			}
			const auto pump = [] { (void)PumpInteractionWorker(nullptr, InteractionClock::now()); };
			BarPointerInput event{};
			event.layoutPoint = {3030,2020};
			event.sample = {Pointer::Kind::Down, Pointer::Source::Touch, event.layoutPoint};
			event.sample.generation = 3; event.sample.contact = 7; event.sample.device = 9; event.captureToken = 12;
			const auto send = [&](unsigned i, Pointer::Kind kind)
			{
				event.sample.kind = kind;
				return inputs[i] && inputs[i]->Deliver(event);
			};
			// 交互侧只写请求，渲染树另行对账；断言读请求按下位。
			const auto pressed = [&](unsigned i) { return buttons[i]->hoverPressRequest.Read().pressed; };
			check(send(0, Pointer::Kind::Down) && send(1, Pointer::Kind::Down) && send(2, Pointer::Kind::Down), "three-routed-bars-admit-same-contact");
			pump();
			check(pressed(0) && pressed(1) && pressed(2), "three-independent-running-presses");
			check(send(1, Pointer::Kind::Up) && send(2, Pointer::Kind::Up), "interleaved-terminals");
			pump();
			check(pressed(0) && !pressed(1) && !pressed(2) && clicks == std::array<unsigned,3>{0,1,0},
				"suspended-peer-and-preview-action-isolation");
			check(firstWhiteboardAction && firstWhiteboardAction(*owners[1]) && !firstWhiteboardAction(*owners[0]),
				"action-bound-to-original-host");
			check(send(0, Pointer::Kind::Cancel), "routed-capture-loss-delivers-cancel");
			pump();
			check(!pressed(0) && !clicks[0], "capture-loss-clears-press");
			++event.sample.generation; ++event.captureToken;
			check(send(1, Pointer::Kind::Down), "admit-before-focus-loss");
			pump();
			check(pressed(1), "focus-loss-starts-pressed");
			check(firstWhiteboardAction && !firstWhiteboardAction(*owners[1]), "old-action-generation-rejected-on-same-host");
			owners[1]->CancelRoutedInput(Pointer::CancelReason::InputUnavailable);
			pump();
			check(!pressed(1) && clicks[1] == 1, "focus-loss-clears-press");
			++event.sample.generation; ++event.captureToken;
			check(send(1, Pointer::Kind::Down), "admit-before-device-loss");
			pump();
			check(pressed(1), "device-loss-starts-pressed");
			(void)owners[1]->CompleteExternalFrame(D2DERR_RECREATE_TARGET);
			pump();
			check(!pressed(1) && clicks[1] == 1, "device-loss-clears-press");
			++event.sample.generation; ++event.captureToken;
			check(send(1, Pointer::Kind::Down), "press-before-scene-change");
			pump();
			check(scene.Set(WorkspaceScene::Presentation) && send(1, Pointer::Kind::Up), "change-scene-before-release");
			pump();
			check(!pressed(1) && clicks[1] == 1, "late-action-rejected-on-execution");

			// 用占住 FIFO 的首项确定性地把组件动作留在队列内，冻结后才放行业务线程。
			std::promise<void> entered, release;
			auto gate = release.get_future().share();
			std::atomic_uint oldActions{0};
			const bool scheduled = SubmitInteractionBusiness(*owners[0], [&] { entered.set_value(); gate.wait(); });
			check(scheduled && entered.get_future().wait_for(std::chrono::seconds(2)) == std::future_status::ready,
				"routed-business-drain-started");
			check(owners[0]->QueueComponentAction([&] { ++oldActions; }), "component-queued-before-retire");
			check(send(0, Pointer::Kind::Down), "press-before-freeze");
			pump();
			check(pressed(0), "freeze-starts-pressed");
			if (inputs[0])
			{
				inputs[0]->Freeze();
				check(!send(0, Pointer::Kind::Down) && !inputs[0]->Unregister(), "freeze-awaits-worker-cancel");
			}
			pump();
			check(!pressed(0) && inputs[0] && !inputs[0]->Unregister(), "retire-awaits-business-drain");
			release.set_value();
			DrainInteractionBusiness(*owners[0]);
			check(send(2, Pointer::Kind::Down), "preview-down-before-unregister");
			pump();
			check(pressed(2) && inputs[2] && !inputs[2]->Unregister(), "unregister-live-press-awaits-cancel");
			for (const auto& input : inputs) if (input) input->Freeze();
			pump();
			for (const auto& input : inputs) check(input && input->Unregister(), "retire-acknowledged-instance");
			check(!pressed(2) && !oldActions && (*wakes)[0] && (*wakes)[1] && (*wakes)[2], "retire-discards-queued-action-and-wakes-owners");
		}
		{
			// 生产交互入口写出的悬停/按压请求字（真实投递 → 交互会话 → 请求，不经测试写入）：
			// 悬停进入、换按钮时旧按钮淡出离开且新按钮进入、悬停按钮上按下续接、松开、结束交互立即离开。
			using Inkeys::UI::UI3::HoverLeave;
			Inkeys::Testing::WorkspaceSceneScope scene(WorkspaceScene::Whiteboard);
			check(static_cast<bool>(scene), "hover-request-workspace");
			auto owner = std::make_shared<BarUISetClass>(BarInstancePolicy::Whiteboard(), FrameTargetKind::ExternalContext);
			InitializeUI(*owner);
			owner->barState.fold = false;
			std::array<std::shared_ptr<BarButtonClass>, 2> buttons;
			for (unsigned i = 0; i < buttons.size(); ++i)
			{
				auto& button = buttons[i] = std::make_shared<BarButtonClass>();
				button->hide = false;
				button->button.Initialization(0., 0., 60., 40., 4., 4., std::nullopt, RGB(30,30,30), std::nullopt);
				button->button.enable.Initialization(true);
				button->button.inhX = 3000 + 100 * static_cast<int>(i); button->button.inhY = 2000;
				button->clickFunc = [](BarUISetClass&) {};
			}
			owner->barButtonSet.buttonList.Replace({buttons[0], buttons[1]});
			owner->PreparePresentedButtonHits(GetStateModeSnapshot(), 1);
			owner->PublishPresentedButtonHits();
			auto input = BarUISetClass::RegisterRoutedInput(owner, {72, 1}, [] {});
			check(static_cast<bool>(input), "hover-request-registers");
			const auto pump = [] { for (int i = 0; i < 4; ++i) (void)PumpInteractionWorker(nullptr, InteractionClock::now()); };
			BarPointerInput event{};
			event.sample.source = Pointer::Source::Mouse;
			event.sample.generation = 5;
			const auto send = [&](POINT point, Pointer::Kind kind, std::uint64_t captureToken)
			{
				event.layoutPoint = point; event.sample.screen = point;
				event.sample.kind = kind; event.captureToken = captureToken;
				const bool delivered = input && input->Deliver(event);
				pump();
				return delivered;
			};
			const auto request = [&](unsigned i) { return buttons[i]->hoverPressRequest.Read(); };
			const POINT overA{3030, 2020}, overB{3130, 2020};
			check(send(overA, Pointer::Kind::Move, 0), "hover-request-move-a");
			const auto a1 = request(0);
			check(a1.hovered && a1.serial != 0 && !request(1).hovered, "hover-request-enter");
			check(send(overB, Pointer::Kind::Move, 0), "hover-request-move-b");
			const auto a2 = request(0), b2 = request(1);
			check(!a2.hovered && a2.leave == HoverLeave::Fade && a2.serial > a1.serial && b2.hovered && b2.serial > a2.serial,
				"hover-request-switch-fades-old-then-enters-new");
			check(send(overB, Pointer::Kind::Down, 0x61), "hover-request-down");
			const auto b3 = request(1);
			check(!b3.hovered && b3.leave == HoverLeave::PressContinue && b3.pressed && b3.serial > b2.serial,
				"hover-request-press-continues-hover");
			check(send(overB, Pointer::Kind::Up, 0x61), "hover-request-up");
			check(!request(1).pressed, "hover-request-release-clears-press");
			check(send(overA, Pointer::Kind::Move, 0) && request(0).hovered, "hover-request-rehover-before-finish");
			// 结束交互（冻结 → 会话收尾 FinishInteraction）：悬停按钮立即离开。
			bool unregistered = !input;
			if (input)
			{
				input->Freeze();
				for (int i = 0; i < 50 && !(unregistered = input->Unregister()); ++i) pump();
			}
			const auto a4 = request(0);
			check(unregistered && !a4.hovered && a4.leave == HoverLeave::Immediate, "hover-request-finish-leaves-immediately");
		}
		{
			// 让位前交互树仍隐藏重做，只有受理后的外部命中表出现了它。经真实邮箱检查按下和抬起。
			Inkeys::Testing::WorkspaceSceneScope scene(WorkspaceScene::Whiteboard);
			auto owner = std::make_shared<BarUISetClass>(BarInstancePolicy::Whiteboard(), FrameTargetKind::ExternalContext);
			InitializeUI(*owner);
			owner->barState.fold = false;
			owner->barStyle.appliedSizeMode.store(static_cast<int>(BarSizeMode::Large));
			owner->barButtonSet.PresetInitialization();
			auto* redo = owner->barButtonSet.preset[static_cast<int>(BarButtonPresetEnum::Redo)];
			BarButtonRegistrationClass registration;
			check(redo && owner->barButtonSet.TryGetRegistration(redo->id, registration)
				&& registration.button.get() == redo, "page-yield-redo-singleton");
			owner->barButtonSet.buttonList.Replace({registration.button});
			unsigned clicks = 0;
			redo->clickFunc = [&](BarUISetClass&) { ++clicks; };
			const auto input = BarUISetClass::RegisterRoutedInput(owner, {75, 1}, [] {});
			const auto pump = [] { for (int i = 0; i < 4; ++i) (void)PumpInteractionWorker(nullptr, InteractionClock::now()); };
			const auto present = [&](unsigned version, bool visible) {
				auto frame = std::make_shared<BarExternalHitSnapshot>();
				frame->version = version;
				frame->layoutGeneration = owner->barButtonSet.LayoutGeneration();
				frame->clip = {0,0,4000,3000};
				auto& hit = frame->buttonById.emplace(redo->id, ButtonHitSnapshot{})->second;
				hit.boundsDip = {3000,2000,3070,2032};
				hit.enabled = true;
				hit.visible = visible;
				owner->AcceptExternalHits(frame);
			};
			const auto send = [&](Pointer::Kind kind, unsigned ticket) {
				BarPointerInput event{};
				event.sample.source = Pointer::Source::Touch;
				event.sample.kind = kind;
				event.sample.contact = 7;
				event.sample.device = 9;
				event.sample.generation = event.captureToken = ticket;
				event.layoutPoint = event.sample.screen = POINT{3014,2016};
				const bool queued = input && input->Deliver(event);
				pump();
				return queued;
			};
			present(1, true);
			check(send(Pointer::Kind::Down, 1) && redo->hoverPressRequest.Read().pressed && !clicks,
				"page-yield-redo-press-uses-accepted-visibility");
			// 不发布新帧。业务仍是撤回单键，重新投影会隐藏重做，Up 必须重新绑定相同指针。
			const auto accepted = owner->CaptureInputFrame().hits;
			owner->UpdateRendering(true);
			check(!redo->IsVisible() && owner->CaptureInputFrame().hits == accepted,
				"state-update-hides-redo-without-new-hit-frame");
			check(send(Pointer::Kind::Up, 1) && clicks == 1, "page-yield-redo-same-frame-click-once");
			check(send(Pointer::Kind::Down, 2), "page-yield-redo-press-before-withdrawal");
			present(2, false);
			check(send(Pointer::Kind::Up, 2) && !redo->IsVisible() && clicks == 1,
				"withdrawn-redo-rejects-late-up");
			bool unregistered = false;
			if (input)
			{
				input->Freeze();
				for (int i = 0; i < 50 && !(unregistered = input->Unregister()); ++i) pump();
			}
			check(unregistered, "page-yield-redo-unregister");
		}
		{
			// 两个完整主栏均不绑定窗口。用生产按压发布与唤醒入口检查实例边界。
			auto first = std::make_unique<BarUISetClass>();
			auto second = std::make_unique<BarUISetClass>();
			UpdatePptIdleInput(*first, true, true);
			first->UpdateRendering(false);
			check(SnapshotPptIdleInput(*first).pressed && !SnapshotPptIdleInput(*second).pressed
				&& first->frameSignals.wait.CurrentGeneration() == 1
				&& second->frameSignals.wait.CurrentGeneration() == 0, "bar-instance-press-and-wake-isolation");
		}
		{
			const auto savedInput=SnapshotPptIdleInput(desktop);const auto savedDeadline=inputState.pptIdleDeadline.ticks.load();
			// 真正冻结→mailbox→成功几何变化→消费：同一次 Down 的恢复命中必须与业务冻结来源一致。
			const auto original=desktop.shapeMap.find(BarUISetShapeEnum::MainBar);
			const bool hadBody=original!=desktop.shapeMap.end();
			const auto savedBody=hadBody?original->second:nullptr;
			auto body=std::make_shared<UiShapeClass>(0,0,100,60,0,0,std::nullopt,RGB(30,30,30),std::nullopt);
			body->enable.Initialization(true);body->pct.SetDirect(.8);body->inhX=0;body->inhY=0;
			desktop.shapeMap[BarUISetShapeEnum::MainBar]=body;
			const auto state=GetStateModeSnapshot();desktop.PreparePresentedButtonHits(state);desktop.PublishPresentedButtonHits();
			ExMessage down{};down.category=EM_MOUSE;down.message=WM_LBUTTONDOWN;down.x=30;down.y=30;down.lbutton=true;
			check(EnqueueMainInteractionMessage(desktop, nullptr,down),"main idle Down is captured in the actual mailbox");
			body->inhX=500;desktop.PreparePresentedButtonHits(state);desktop.PublishPresentedButtonHits();
			check(!desktop.HitTestPresentedShape(*body,30,30),"queued Down is outside the newly committed body geometry");
			MainInteractionAwaitContext frozenContext{ &desktop };auto* previousContext=boundWorkerContext;
			boundWorkerContext=&frozenContext;(void)PumpSharedInteraction(frozenContext,InteractionClock::now());
			ExMessage consumed{};check(TryReadBarPointerMessage(desktop, consumed,EM_MOUSE,nullptr,false,nullptr)
				&&frozenContext.currentHitFrozen&&SnapshotPptIdleInput(desktop).pressed,
				"accepted frozen Down restores main idle even after the committed geometry moves");
			boundWorkerContext=previousContext;
			if(hadBody)desktop.shapeMap[BarUISetShapeEnum::MainBar]=savedBody;else desktop.shapeMap.erase(BarUISetShapeEnum::MainBar);
			desktop.PreparePresentedButtonHits(state);desktop.PublishPresentedButtonHits();
			UpdatePptIdleInput(desktop, true,false);
			check(SnapshotPptIdleInput(desktop).hovered,"main idle consumes actual hover state");
			UpdatePptIdleInput(desktop, true,true);ProcessBarPointerLeave(desktop);
			check(!SnapshotPptIdleInput(desktop).hovered&&SnapshotPptIdleInput(desktop).pressed,
				"mouse leave preserves the admitted press while dragging outside");
			FinishBarPointerSession(desktop);
			check(!SnapshotPptIdleInput(desktop).pressed,"main idle press is retired with its real input session");
			const auto now=InteractionClock::now(),due=now+std::chrono::seconds(10);
			PublishPptIdleDeadline(desktop, due);MainInteractionAwaitContext idleContext{ &desktop };
			check(PumpSharedInteraction(idleContext,now)==due,"main idle deadline participates in the real worker wait");
			check(PumpSharedInteraction(idleContext,due)==InteractionClock::time_point::max()
				&&inputState.pptIdleDeadline.ticks.load()==0,"main idle expiry is consumed once without a busy wake loop");
			{std::scoped_lock lock(inputState.pptIdleInputMutex);inputState.pptIdleInput=savedInput;}
			PublishBarCapacityDeadline(desktop, due);
			check(PumpSharedInteraction(idleContext,now)==due, "capacity deadline participates in worker wait");
			PublishBarCapacityDeadline(desktop, due + std::chrono::seconds(1));
			check(PumpSharedInteraction(idleContext,due)==due + std::chrono::seconds(1),
				"old capacity deadline cannot consume a new reservation");
			check(PumpSharedInteraction(idleContext,due + std::chrono::seconds(1))==UiNoDeadline
				&& inputState.capacityDeadline.ticks.load()==0, "capacity wakes only once");
			PublishBarCapacityDeadline(desktop, due);
			PublishBarCapacityDeadline(desktop, UiNoDeadline);
			check(PumpSharedInteraction(idleContext,now)==UiNoDeadline, "cancelled capacity cannot wake");
			inputState.pptIdleDeadline.ticks.store(savedDeadline);
		}
		struct Probe
		{
			unsigned down = 0, up = 0, cancelled = 0, logicalCancelled = 0, repeat = 0;
			unsigned moves = 0; POINT lastPoint{};
			std::uint64_t cancelledCaptureTicket=0,cancelledTouchRegistration=0,cancelledTouchRouteGeneration=0;
			bool throwOnCancel=false;
			bool held = false;
			InteractionClock::time_point next = InteractionClock::time_point::max();
		};
		std::array<Probe, 4> probes{};
		const auto handler = +[](const SurfaceInputEvent& input, void* opaque)
		{
			auto& probe = *static_cast<Probe*>(opaque);
			if (input.message == WM_MOUSEMOVE) { ++probe.moves; probe.lastPoint=input.screenPoint; }
			if (input.message == WM_LBUTTONDOWN)
			{
				++probe.down; probe.held = true;
				probe.next = InteractionClock::now() + std::chrono::milliseconds(10);
			}
			if (input.message == WM_LBUTTONUP) { ++probe.up; probe.held = false; }
			if (input.message == WM_CANCELMODE || input.message == WM_CAPTURECHANGED)
			{ ++probe.logicalCancelled; probe.held = false; }
		};
		const auto tick = +[](InteractionClock::time_point now, void* opaque)
		{
			auto& probe = *static_cast<Probe*>(opaque);
			if (probe.held && now >= probe.next)
			{
				++probe.repeat; probe.next = now + std::chrono::milliseconds(10);
			}
			return probe.held ? probe.next : InteractionClock::time_point::max();
		};
		const auto cancel = +[](const SurfaceInputEvent& input, void* opaque)
		{
			auto& probe = *static_cast<Probe*>(opaque);
			++probe.cancelled; probe.held = false;
			probe.cancelledCaptureTicket=input.captureTicket;probe.cancelledTouchRegistration=input.touchRegistration;probe.cancelledTouchRouteGeneration=input.touchRouteGeneration;if(probe.throwOnCancel)throw 1;
		};
		MainInteractionAwaitContext context{ &desktop };
		auto* previousContext = boundWorkerContext;
		boundWorkerContext = &context;
		try
		{
			if (InteractionSurfaceRegistrationCount() != 0)
			{ boundWorkerContext = previousContext; return 2; }
			{
				// 调用真实取消入口，测试后恢复现有原子，不能污染后续手势回归。
				struct RestoreCancellation
				{
					BarPointerCancellation& cancellation;
					std::uint64_t active = cancellation.activeOrdinal.load();
					std::uint64_t requested = cancellation.requestedOrdinal.load();
					~RestoreCancellation()
					{
						cancellation.activeOrdinal.store(active);
						cancellation.requestedOrdinal.store(requested);
					}
				} restoreCancellation{ desktop.pointerCancellation };
				std::atomic<unsigned long long> serial{ 2 }, session{ 7 };
				std::atomic<bool> active{ true };
				desktop.pointerCancellation.activeOrdinal.store(101); desktop.pointerCancellation.requestedOrdinal.store(0);
				RequestBarDragCancellation(desktop, 7, serial, session, active);
				check(desktop.pointerCancellation.requestedOrdinal.load() == 101, "drag-cancel-targets-matching-pointer-session");
				active.store(false); desktop.pointerCancellation.activeOrdinal.store(102);
				RequestBarDragCancellation(desktop, 7, serial, session, active);
				check(desktop.pointerCancellation.requestedOrdinal.load() == 101, "drag-cancel-ignores-released-session");
				active.store(true); serial.store(3);
				RequestBarDragCancellation(desktop, 7, serial, session, active);
				check(desktop.pointerCancellation.requestedOrdinal.load() == 101, "drag-cancel-ignores-publishing-tuple");
				serial.store(4); session.store(8); desktop.pointerCancellation.activeOrdinal.store(103);
				RequestBarDragCancellation(desktop, 7, serial, session, active);
				check(desktop.pointerCancellation.requestedOrdinal.load() == 101, "old-drag-cancel-does-not-retire-new-down");
				RequestBarDragCancellation(desktop, 8, serial, session, active);
				check(desktop.pointerCancellation.requestedOrdinal.load() == 103, "new-drag-can-request-its-own-cancellation");
				desktop.pointerCancellation.requestedOrdinal.store(105);
				RequestBarDragCancellation(desktop, 8, serial, session, active);
				check(desktop.pointerCancellation.requestedOrdinal.load() == 105, "late-drag-cancel-cannot-overwrite-newer-request");
				desktop.pointerCancellation.activeOrdinal.store(0);
				RequestBarDragCancellation(desktop, 8, serial, session, active);
				check(desktop.pointerCancellation.requestedOrdinal.load() == 105, "drag-cancel-ignores-missing-pointer-session");
			}
			for (std::size_t index = 0; index != probes.size(); ++index)
				check(RegisterInteractionSurface(reinterpret_cast<HWND>(index + 1), 7,
					handler, tick, cancel, &probes[index]), "register-production-surface");
			SharedInputEnvelope moveA, moveB;
			moveA.forMain = moveB.forMain = true;
			moveA.main.message = moveB.main.message = WM_MOUSEMOVE;
			check(CanCoalesceMainInput(moveA, moveB), "production-ordinary-moves-coalesce");
			moveB.fixtureSource = true;
			check(!CanCoalesceMainInput(moveA, moveB), "authorized-fixture-wire-provenance-retained");
			moveB.fixtureSource = false; moveB.main.ctrl = true;
			check(!CanCoalesceMainInput(moveA, moveB), "modifier-change-is-an-input-boundary");
			bool receivedMain = false;
			auto waitForMain = [&]() -> InteractionTask<bool>
			{
				ExMessage message{};
				receivedMain = co_await NextBarInteractionMessage(desktop, message, EM_MOUSE, nullptr);
				co_return receivedMain;
			};
			auto mainTask = waitForMain(); mainTask.Start();
			for (std::size_t index = 0; index != probes.size(); ++index)
			{
				SurfaceInputEvent event; event.window = reinterpret_cast<HWND>(index + 1);
				event.generation = 7; event.message = WM_LBUTTONDOWN;
				check(SubmitSurfaceInput(event), "enqueue-production-surface");
			}
			(void)PumpSharedInteraction(context, InteractionClock::now());
			check(!mainTask.Done() && !receivedMain, "main-wait-genuinely-suspends");
			for (const auto& probe : probes) check(probe.down == 1, "all-targets-progress-during-main-wait");
			(void)PumpSharedInteraction(context, InteractionClock::now() + std::chrono::seconds(1));
			for (const auto& probe : probes) check(probe.repeat == 1, "late-deadline-emits-once-without-render");
			{
				// 三维位置柄允许积压 Move 合并，但 Down/Up 和来源边界必须保留。
				const auto saved=probes[3]; probes[3]={};
				SurfaceInputEvent e; e.window=reinterpret_cast<HWND>(4); e.generation=7;
				e.captureTicket=77; e.captureOwned=true; e.contactSource=55; e.contactId=3; e.touch=true;
				e.message=WM_LBUTTONDOWN; check(SubmitSurfaceInput(e),"position-burst-down-admitted");
				e.message=WM_MOUSEMOVE;
				for(LONG x=1;x<=80;++x) { e.screenPoint={x,120}; check(SubmitSurfaceInput(e),"position-burst-move-admitted"); }
				e.message=WM_LBUTTONUP; check(SubmitSurfaceInput(e),"position-burst-up-admitted");
				(void)PumpSharedInteraction(context,InteractionClock::now());
				check(probes[3].down==1&&probes[3].up==1&&!probes[3].held&&probes[3].moves==1&&probes[3].lastPoint.x==80,
					"position-burst-coalesces-to-last-move-with-one-terminal");
				e.message=WM_MOUSEMOVE; e.contactSource=56; (void)SubmitSurfaceInput(e);
				e.contactSource=57; (void)SubmitSurfaceInput(e); e.pen=true; (void)SubmitSurfaceInput(e);
				(void)PumpSharedInteraction(context,InteractionClock::now());
				check(probes[3].moves==4,"surface-coalescing-keeps-source-device-and-pen-boundaries");
				probes[3]=saved;
			}
			SurfaceInputEvent oldNativeCancel;oldNativeCancel.window=reinterpret_cast<HWND>(1);
			oldNativeCancel.generation=7;oldNativeCancel.message=WM_CANCELMODE;oldNativeCancel.captureTicket=11;oldNativeCancel.nativeCaptureReleased=true;
			SurfaceInputEvent nextContact=oldNativeCancel;nextContact.message=WM_LBUTTONDOWN;
			nextContact.captureTicket=12;nextContact.nativeCaptureReleased=false;
			(void)SubmitSurfaceInput(oldNativeCancel);(void)SubmitSurfaceInput(nextContact);
			(void)PumpSharedInteraction(context,InteractionClock::now());
			check(probes[0].logicalCancelled==1&&probes[0].cancelled==0&&probes[0].held,
				"native-cancel-before-new-contact-does-not-repeat-capture-release");
			SurfaceInputEvent stale; stale.window = reinterpret_cast<HWND>(1);
			stale.generation = 6; stale.message = WM_LBUTTONUP;
			(void)SubmitSurfaceInput(stale);
			(void)PumpSharedInteraction(context, InteractionClock::now());
			check(probes[0].up == 0, "old-surface-generation-rejected");
			ExMessage pointer{}; pointer.category = EM_MOUSE; pointer.message = WM_LBUTTONUP;
			check(EnqueueMainInteractionMessage(desktop, nullptr, pointer), "enqueue-main-same-mailbox");
			(void)PumpSharedInteraction(context, InteractionClock::now());
			check(mainTask.Done() && receivedMain, "main-resumes-after-other-targets");
			mainTask.Rethrow();
			context.ResetWait(); receivedMain = false;
			auto cancelledTask = waitForMain(); cancelledTask.Start();
			std::array<unsigned,4> downBeforeOverflow{};std::array<std::uint64_t,4> droppedCaptureTickets{};
			for(std::size_t i=0;i<probes.size();++i)downBeforeOverflow[i]=probes[i].down;
			for (unsigned index = 0; index != 512; ++index)
			{
				SurfaceInputEvent event; event.window = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(index % 4 + 1));
				event.generation = 7; event.message = WM_LBUTTONDOWN;
				event.captureTicket=index%4==0?0:1000+index;droppedCaptureTickets[index%4]=event.captureTicket;
				event.touch=true;event.touchRegistration=0x100000000ULL+index%4;event.touchRouteGeneration=0x200000000ULL+index;
				check(SubmitSurfaceInput(event), "production-capacity-admitted");
			}
			SurfaceInputEvent overflow; overflow.window = reinterpret_cast<HWND>(1);
			overflow.generation = 7; overflow.message = WM_LBUTTONUP;
			overflow.captureTicket=9000;
			check(!SubmitSurfaceInput(overflow), "production-overflow-detected");
			SurfaceInputEvent rejectedDown=overflow;rejectedDown.message=WM_LBUTTONDOWN;rejectedDown.captureTicket=9001;
			check(!SubmitSurfaceInput(rejectedDown)&&InteractionInputOverflowPending(),"overflow-barrier-rejects-new-contact-before-cancellation");
			probes[3].throwOnCancel=true;
			(void)PumpSharedInteraction(context, InteractionClock::now());
			probes[3].throwOnCancel=false;
			check(cancelledTask.Done() && !receivedMain, "overflow-cancels-suspended-main");
			for (const auto& probe : probes)
				check(probe.cancelled == 1 && !probe.held, "overflow-cancels-all-affected-targets");
			for(std::size_t i=0;i<probes.size();++i)
				check(probes[i].down==downBeforeOverflow[i]&&probes[i].cancelledCaptureTicket==droppedCaptureTickets[i],
					"unseen-dropped-down-retains-bounded-exact-capture-ticket");
			check(probes[0].cancelledCaptureTicket==0&&probes[0].cancelledTouchRegistration==0x100000000ULL
				&&probes[0].cancelledTouchRouteGeneration==0x200000000ULL+508,"zero-capture-overflow-preserves-full-64-bit-native-touch-identity");
			check(!InteractionInputOverflowPending(),"overflow-barrier-completes-even-after-cancel-callback-throws");
			rejectedDown.captureTicket=9002;check(SubmitSurfaceInput(rejectedDown),"new-contact-admitted-after-overflow-cancellation");
			(void)PumpSharedInteraction(context,InteractionClock::now());
			check(probes[0].held&&probes[0].down==downBeforeOverflow[0]+1,"post-barrier-contact-progresses-through-real-pump");
			rejectedDown.message=WM_LBUTTONUP;(void)SubmitSurfaceInput(rejectedDown);(void)PumpSharedInteraction(context,InteractionClock::now());
			SurfaceInputEvent unseenDown=rejectedDown;unseenDown.window=reinterpret_cast<HWND>(2);unseenDown.message=WM_LBUTTONDOWN;unseenDown.captureTicket=10001;
			const auto beforeRetire=probes[1].down;check(SubmitSurfaceInput(unseenDown),"unseen-contact-admitted-before-retirement");
			UnregisterInteractionSurface(unseenDown.window);(void)PumpSharedInteraction(context,InteractionClock::now());
			check(probes[1].down==beforeRetire&&probes[1].cancelledCaptureTicket==10001,
				"retirement-retains-capture-ticket-of-unconsumed-down");
			for (std::size_t index = 0; index != probes.size(); ++index)
				UnregisterInteractionSurface(reinterpret_cast<HWND>(index + 1));
			(void)PumpSharedInteraction(context, InteractionClock::now());
			check(InteractionSurfaceRegistrationCount() == 0, "retired-surface-descriptors-reclaimed");
			{
				struct CaptureProbe
				{
					MainNativeCaptureOwnership owner;
					std::vector<std::uint64_t> requests, observedDowns;
					unsigned retired = 0;
					bool completed = false;
				} capture;
				const auto target = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(0x500));
				struct RestoreCaptureSink
				{
					MainInteractionTestHooks& hooks;
					MainInteractionTestHooks saved;
					~RestoreCaptureSink() { hooks = std::move(saved); }
				} restore{ context.testHooks, context.testHooks };
				context.testHooks.releaseContext = &capture;
				context.testHooks.releaseCapture = +[](HWND window, std::uint64_t ticket, void* opaque)
				{
					auto& probe = *static_cast<CaptureProbe*>(opaque);
					probe.requests.push_back(ticket);
					if (probe.owner.Retire(window, ticket)) ++probe.retired;
				};
				// 运行真实 mailbox/Pump：旧协程的取消完成晚于下一接触的原生捕获建立。
				auto gesture = [&]() -> InteractionTask<bool>
				{
					ExMessage input{};
					if (!(co_await NextBarInteractionMessage(desktop, input, EM_MOUSE, target))) co_return false;
					BeginMainGestureCapture(desktop);
					capture.observedDowns.push_back(MainGestureCaptureTicket(desktop));
					const bool started = ApplyMainAttributeCapture(desktop, target, BarThicknessSliderCaptureMessage,
						BarThicknessSliderCaptureStart, static_cast<LPARAM>(MainGestureCaptureTicket(desktop))) != 0;
					const bool up = co_await NextBarInteractionMessage(desktop, input, EM_MOUSE, target);
					const bool stopped = inputState.mainSliderCaptureTicket.load(std::memory_order_acquire) == MainGestureCaptureTicket(desktop);
					ApplyMainAttributeCapture(desktop, target, BarThicknessSliderCaptureMessage,
						BarThicknessSliderCaptureStop, static_cast<LPARAM>(MainGestureCaptureTicket(desktop)));
					capture.completed = started && stopped && up && input.message == WM_LBUTTONUP;
					co_return capture.completed;
				};
				context.ResetWait();
				auto oldGesture = gesture(); oldGesture.Start();
				ExMessage down{}; down.message = WM_LBUTTONDOWN; down.lbutton = true;
				const auto oldTicket = capture.owner.Begin(target);
				check(EnqueueMainInteractionMessage(desktop, target, down, oldTicket), "main-native-down-retains-capture-ticket");
				(void)PumpSharedInteraction(context, InteractionClock::now());
				check(!oldGesture.Done() && MainGestureCaptureTicket(desktop) == oldTicket, "main-gesture-freezes-its-starting-ticket");
				(void)capture.owner.Retire(target, oldTicket);
				ExMessage cancelled{}; cancelled.message = WM_CANCELMODE;
				check(EnqueueMainInteractionMessage(desktop, target, cancelled, oldTicket), "enqueue-old-main-cancel");
				const auto nextTicket = capture.owner.Begin(target);
				check(EnqueueMainInteractionMessage(desktop, target, down, nextTicket), "enqueue-next-main-down-before-old-coroutine-finishes");
				ExMessage up{}; up.message = WM_LBUTTONUP;
				check(EnqueueMainInteractionMessage(desktop, target, up, nextTicket), "enqueue-next-main-up-in-same-pump-batch");
				(void)PumpSharedInteraction(context, InteractionClock::now());
				check(oldGesture.Done() && !capture.completed && capture.owner.Owns(target, nextTicket)
					&& capture.requests == std::vector<std::uint64_t>{ oldTicket }, "old-main-cleanup-cannot-release-new-capture");
				context.ResetWait();
				auto nextGesture = gesture(); nextGesture.Start();
				(void)PumpSharedInteraction(context, InteractionClock::now());
				check(nextGesture.Done() && capture.completed
					&& capture.observedDowns == std::vector<std::uint64_t>{ oldTicket, nextTicket }
					&& capture.retired == 1, "cancel-boundary-preserves-following-main-down-up");
				CancelAcceptedMainCapture(desktop);
				context.ResetWait();
				const auto fastTicket = capture.owner.Begin(target);
				check(EnqueueMainInteractionMessage(desktop, target, down, fastTicket)
					&& EnqueueMainInteractionMessage(desktop, target, up, fastTicket), "native-fast-tap-queued-before-property-start");
				(void)capture.owner.Retire(target, fastTicket);
				const auto replacementTicket = capture.owner.Begin(target);
				check(EnqueueMainInteractionMessage(desktop, target, down, replacementTicket), "native-next-down-precedes-first-property-start");
				auto fastGesture = gesture(); fastGesture.Start();
				(void)PumpSharedInteraction(context, InteractionClock::now());
				check(fastGesture.Done() && capture.completed && capture.owner.Owns(target, replacementTicket),
					"queued-fast-edit-commits-without-reacquiring-or-releasing-next-native-capture");
				context.ResetWait();
				auto replacementGesture = gesture(); replacementGesture.Start();
				(void)PumpSharedInteraction(context, InteractionClock::now());
				check(!replacementGesture.Done() && inputState.mainSliderCaptureTicket.load() == replacementTicket,
					"queued-second-down-survives-first-gesture-completion");
				check(!UpdateMainAttributeCapture(desktop, inputState.mainSliderCaptureTicket, fastTicket, false)
					&& inputState.mainSliderCaptureTicket.load() == replacementTicket, "old-attribute-stop-cannot-clear-replacement-state");
				(void)capture.owner.Retire(target, replacementTicket);
				check(EnqueueMainInteractionMessage(desktop, target, up, replacementTicket), "enqueue-replacement-up");
				(void)PumpSharedInteraction(context, InteractionClock::now());
				check(replacementGesture.Done() && capture.completed && capture.observedDowns.size() == 4,
					"native-queued-taps-preserve-both-logical-property-edits");
				check(!ApplyMainAttributeCapture(desktop, target, BarThicknessSliderCaptureMessage,
					BarThicknessSliderCaptureStart, static_cast<LPARAM>(replacementTicket)),
					"stopped-main-ticket-cannot-be-revived-by-delayed-start");
				const auto colorTicket = capture.owner.Begin(target);
				inputState.activeMainGestureCaptureTicket.store(colorTicket, std::memory_order_release);
				check(ApplyMainAttributeCapture(desktop, target, BarColorPickerCaptureMessage,
					BarColorPickerCaptureStart, static_cast<LPARAM>(colorTicket)) != 0,
					"color-start-acknowledges-owner-ticket-without-synchronous-window-call");
				ApplyMainAttributeCapture(desktop, target, BarColorPickerCaptureMessage,
					BarColorPickerCaptureCancel, static_cast<LPARAM>(replacementTicket));
				check(inputState.mainColorPickerCaptureTicket.load() == colorTicket
					&& desktop.barState.drawAttributeBar.colorPickerPointerCapture
					&& capture.owner.Owns(target, colorTicket), "stale-cancel-preserves-new-logical-and-native-capture");
				ApplyMainAttributeCapture(desktop, target, BarColorPickerCaptureMessage,
					BarColorPickerCaptureCancel, static_cast<LPARAM>(colorTicket));
				check(!desktop.barState.drawAttributeBar.colorPickerPointerCapture
					&& !ApplyMainAttributeCapture(desktop, target, BarColorPickerCaptureMessage,
						BarColorPickerCaptureStart, static_cast<LPARAM>(colorTicket)),
					"cancelled-color-ticket-releases-exact-owner-and-rejects-late-start");
				const auto beforeStartTicket = capture.owner.Begin(target);
				inputState.activeMainGestureCaptureTicket.store(beforeStartTicket, std::memory_order_release);
				ApplyMainAttributeCapture(desktop, target, BarThicknessSliderCaptureMessage,
					BarThicknessSliderCaptureCancel, static_cast<LPARAM>(beforeStartTicket));
				check(!ApplyMainAttributeCapture(desktop, target, BarThicknessSliderCaptureMessage,
					BarThicknessSliderCaptureStart, static_cast<LPARAM>(beforeStartTicket))
					&& !desktop.barState.drawAttributeBar.thicknessSliderCapture,
					"cancel-before-start-retires-ticket-before-owner-acknowledgement");
				std::atomic_uint64_t retainedRelease = 0;
				RetainMainCaptureRelease(retainedRelease, replacementTicket);
				RetainMainCaptureRelease(retainedRelease, beforeStartTicket);
				RetainMainCaptureRelease(retainedRelease, replacementTicket);
				check(retainedRelease.exchange(0) == beforeStartTicket,
					"lost-wake-release-slot-keeps-newest-ticket-over-delayed-old-release");
				CancelAcceptedMainCapture(desktop);
				context.ResetWait(); receivedMain = false;
				auto unseenMain = waitForMain(); unseenMain.Start();
				const auto admittedTicket = capture.owner.Begin(target);
				for (unsigned i = 0; i != 512; ++i)
					check(EnqueueMainInteractionMessage(desktop, target, down, admittedTicket), "main-overflow-fill-admitted");
				const auto rejectedTicket = capture.owner.Begin(target);
				check(!EnqueueMainInteractionMessage(desktop, target, down, rejectedTicket), "main-overflow-rejects-next-native-down");
				// 原生拒绝路径立即按被拒票据释放，不能覆盖 mailbox 已准入的票据。
				check(capture.owner.Retire(target, rejectedTicket), "rejected-main-down-releases-only-its-own-ticket");
				(void)PumpSharedInteraction(context, InteractionClock::now());
				check(unseenMain.Done() && !receivedMain && !capture.requests.empty()
					&& capture.requests.back() == admittedTicket && capture.observedDowns.size() == 4,
					"main-overflow-releases-exact-ticket-of-unconsumed-down");
				check(!InteractionInputOverflowPending(), "main-overflow-barrier-completes-after-release-request");
				inputState.activeMainGestureCaptureTicket.store(0, std::memory_order_release);
				inputState.mainSliderCaptureTicket.store(0); inputState.mainColorPickerCaptureTicket.store(0);
				inputState.retiredMainSliderCaptureTicket = inputState.retiredMainColorPickerCaptureTicket = inputState.mainGestureCaptureOrdinal = 0;
				desktop.barState.drawAttributeBar.thicknessSliderCapture = false;
				desktop.barState.drawAttributeBar.colorPickerPointerCapture = false;
				context.ResetWait();
			}
			{
				// 合并回归运行真实 mailbox/续接/MouseGesture；不创建窗口或依赖全局按键状态。
				struct ResetPointerTest
				{
					~ResetPointerTest() { FinishBarPointerSession(DesktopBarInstance()); Pointer::Testing::ResetProvider(false); }
				} resetPointer;
				const auto packet = [](Pointer::Kind kind, DWORD time, std::uint64_t generation, POINT point)
				{
					Pointer::Sample sample;
					sample.kind = kind; sample.messageTime = time; sample.tick = time;
					sample.generation = generation; sample.screen = point;
					return sample;
				};
				const auto enqueue = [&](Pointer::Sample sample, std::uint64_t ticket, const BarHaptics::Click& haptic = {})
				{
					ExMessage input{};
					input.message = sample.kind == Pointer::Kind::Down ? WM_LBUTTONDOWN
						: sample.kind == Pointer::Kind::Up ? WM_LBUTTONUP : WM_MOUSEMOVE;
					input.lbutton = sample.kind != Pointer::Kind::Up;
					return EnqueueBarPointerSample(desktop, nullptr, input, sample, ticket, haptic);
				};
				std::vector<Pointer::Sample> samples;
				std::vector<std::uint64_t> tickets;
				const auto readGesture = [&](bool prepareRaw, bool dragging) -> InteractionTask<bool>
				{
					ExMessage input{};
					for (;;)
					{
						if (!(co_await NextBarInteractionMessage(desktop, input, EM_MOUSE, nullptr))) co_return false;
						if (IsBarPointerCancelMessage(input)) co_return false;
						samples.push_back(inputState.barPointerLatest);
						if (input.message == WM_LBUTTONDOWN)
						{
							BeginMainGestureCapture(desktop); tickets.push_back(MainGestureCaptureTicket(desktop));
							if (prepareRaw) PrepareBarMouseDragTracking(desktop);
							if (dragging) BeginBarMouseDrag(desktop);
						}
						if (input.message == WM_LBUTTONUP) co_return true;
					}
				};
				Pointer::Testing::ResetProvider(false);
				context.ResetWait();
				auto click = readGesture(false, false); click.Start();
				check(enqueue(packet(Pointer::Kind::Down, 100, 501, { -90000, 80000 }), 71)
					&& enqueue(packet(Pointer::Kind::Up, 101, 501, { -90000, 80000 }), 71),
					"pointer-native-click-enqueued-without-raw");
				(void)PumpSharedInteraction(context, InteractionClock::now());
				check(click.Done() && samples.size() == 2 && samples[0].screen.x == -90000
					&& samples[1].screen.y == 80000 && samples[1].messageTime == 101
					&& tickets == std::vector<std::uint64_t>{ 71 }, "pointer-mailbox-preserves-full-sample-and-capture");
				{
					// 实际 FIFO/续接保留同一笔 Down/Up 凭据；不创建窗口或调用触觉后端。
					FinishBarPointerSession(desktop); samples.clear(); tickets.clear(); context.ResetWait();
					Inkeys::Drawing::Draw3::Haptics::ClickMailbox feedback;
					feedback.Start();
					const auto feedbackContext = Inkeys::Drawing::Draw3::Haptics::ButtonContext(feedback.Run());
					BarHaptics::ContactTokens tokens;
					const POINT point{ 10, 20 };
					const auto device = reinterpret_cast<HANDLE>(9);
					// 生产接收者以 GetTickCount64 记录激活时刻，凭据时间与之同一时钟才能核对有效期。
					const std::uint64_t base = GetTickCount64();
					tokens.Observe(WM_POINTERDOWN, { 19, 29, device, point, 3000 }, feedbackContext, base);
					TOUCHINPUT pen{}; pen.dwID = 39; pen.hSource = device; pen.dwTime = 3000;
					pen.dwFlags = TOUCHEVENTF_DOWN | TOUCHEVENTF_PEN; pen.dwMask = 0x4;
					const auto token = tokens.BindDown(pen, point, base);
					const auto credential = tokens.Hold(token);
					tokens.Observe(WM_POINTERUP, { 19, 29, device, point, 3001 }, {}, base + 1);
					pen.dwFlags = TOUCHEVENTF_UP | TOUCHEVENTF_PEN; pen.dwTime = 3001;
					check(token && tokens.Touch(token, pen, point, true) == token,
						"pen-feedback-retains-exact-pointer-touch-terminal");
					check(tokens.Invalidate(19, true) == 0 && credential && credential->Valid(),
						"pen-feedback-completed-pointer-leave-keeps-queued-click");
					auto down = packet(Pointer::Kind::Down, 3000, 507, point);
					down.source = Pointer::Source::Touch; down.device = 9; down.contact = pen.dwID;
					auto up = down; up.kind = Pointer::Kind::Up; up.messageTime = 3001; up.tick = 3001;
					// 真实按钮原语：同命中 Up 激活，经 ResumeMainInteraction 绑定的主栏接收者核对同一接触凭据。
					std::uint64_t buttonHit = 1;
					const auto pressButton = [&]() -> InteractionTask<bool>
					{
						ExMessage input{};
						ButtonPointerState button;
						for (;;)
						{
							if (!(co_await NextBarInteractionMessage(desktop, input, EM_MOUSE, nullptr))) co_return false;
							if (IsBarPointerCancelMessage(input)) co_return false;
							if (input.message == WM_LBUTTONDOWN) BeginMainGestureCapture(desktop);
							const auto kind = input.message == WM_LBUTTONDOWN ? ButtonPointerEvent::Down
								: input.message == WM_LBUTTONUP ? ButtonPointerEvent::Up : ButtonPointerEvent::Move;
							(void)button.Update(kind, buttonHit);
							if (kind == ButtonPointerEvent::Up) co_return true;
						}
					};
					auto penClick = pressButton(); penClick.Start();
					check(enqueue(down, 77, credential) && enqueue(up, 77, credential),
						"pen-feedback-input-enqueues-value-and-capture-together");
					(void)PumpSharedInteraction(context, InteractionClock::now());
					const auto activatedAt = credential ? credential->ActivatedAt() : 0;
					check(penClick.Done() && inputState.barPointerHapticSession == credential
						&& context.currentHapticMessage == credential && activatedAt >= base
						&& feedback.Publish(credential, feedbackContext, activatedAt),
						"pen-feedback-worker-activates-same-down-up-credential-at-click");
					ClearBarInteractionMessages(desktop, EM_MOUSE, nullptr);
					check(feedback.Take(feedbackContext, activatedAt) == credential
						&& !feedback.Publish(credential, feedbackContext, activatedAt),
						"pen-feedback-normal-up-cleanup-keeps-activated-click-and-deduplicates");
					// 拖出后在按钮外抬起：原语不激活，凭据保持未激活。
					FinishBarPointerSession(desktop); context.ResetWait();
					auto dragOutSource = std::make_shared<Inkeys::Drawing::Draw3::Haptics::ClickSource>();
					dragOutSource->context = feedbackContext; dragOutSource->pointerId = 19; dragOutSource->downAt = base;
					auto dragOut = pressButton(); dragOut.Start(); ++down.generation; up.generation = down.generation;
					buttonHit = 1;
					check(enqueue(down, 80, dragOutSource), "pen-drag-out-down-enqueues");
					(void)PumpSharedInteraction(context, InteractionClock::now());
					buttonHit = 0;
					check(enqueue(up, 80, dragOutSource), "pen-drag-out-up-enqueues");
					(void)PumpSharedInteraction(context, InteractionClock::now());
					check(dragOut.Done() && dragOutSource->ActivatedAt() == 0 && !dragOutSource->submitted,
						"pen-drag-out-release-does-not-activate");
					FinishBarPointerSession(desktop);
					context.ResetWait(); samples.clear(); tickets.clear();
					auto ordinary = readGesture(false, false); ordinary.Start();
					++down.generation; up.generation = down.generation;
					check(enqueue(down, 78) && enqueue(up, 78), "touch-without-pen-credential-still-enqueues");
					(void)PumpSharedInteraction(context, InteractionClock::now());
					check(ordinary.Done() && !inputState.barPointerHapticSession && !context.currentHapticMessage,
						"touch-without-pen-credential-cannot-inherit-previous-feedback");
					FinishBarPointerSession(desktop); context.ResetWait(); samples.clear(); tickets.clear();
					auto cancelledSource = std::make_shared<Inkeys::Drawing::Draw3::Haptics::ClickSource>();
					auto cancelled = readGesture(false, false); cancelled.Start(); ++down.generation;
					check(enqueue(down, 79, cancelledSource), "pen-feedback-cancellable-down-enqueues");
					(void)PumpSharedInteraction(context, InteractionClock::now());
					ExMessage cancellation{}; MakeBarPointerCancel(desktop, cancellation);
					check(!cancelledSource->Valid() && !inputState.barPointerHapticSession && !context.currentHapticMessage,
						"pen-feedback-worker-cancel-invalidates-in-flight-credential");
				}
				FinishBarPointerSession(desktop); samples.clear(); tickets.clear(); context.ResetWait();
				auto source = readGesture(false, false); source.Start();
				check(enqueue(packet(Pointer::Kind::Down, 200, 502, { 10, 20 }), 72), "pointer-queued-source-admission");
				check(inputState.barPointerMouse.BeginTouch(90), "pointer-touch-replaces-before-queued-mouse-consumption");
				inputState.barPointerMouse.EndTouch(90);
				check(enqueue(packet(Pointer::Kind::Up, 201, 502, { 10, 20 }), 72), "pointer-stale-up-enqueued");
				(void)PumpSharedInteraction(context, InteractionClock::now());
				check(!source.Done() && samples.empty(), "pointer-retired-source-does-not-revive-from-mailbox");
				check(enqueue(packet(Pointer::Kind::Down, 202, 503, { 10, 20 }), 73)
					&& enqueue(packet(Pointer::Kind::Up, 203, 503, { 10, 20 }), 73), "pointer-next-source-enqueued");
				(void)PumpSharedInteraction(context, InteractionClock::now());
				check(source.Done() && samples.size() == 2 && tickets == std::vector<std::uint64_t>{ 73 },
					"pointer-replacement-keeps-next-down-up-and-ticket");

				FinishBarPointerSession(desktop); samples.clear(); tickets.clear(); context.ResetWait();
				Pointer::Testing::ResetProvider(true); Pointer::Testing::SetClock(1000);
				auto rawDown = packet(Pointer::Kind::Down, 1000, 0, { 40, 50 });
				rawDown.device = 7; Pointer::Testing::PublishMouse(rawDown);
				auto candidate = readGesture(true, false); candidate.Start();
				check(enqueue(packet(Pointer::Kind::Down, 1000, 504, { 40, 50 }), 74), "pointer-raw-candidate-native-down");
				(void)PumpSharedInteraction(context, InteractionClock::now());
				auto rawUp = rawDown; rawUp.kind = Pointer::Kind::Up; rawUp.messageTime = 1001; rawUp.tick = 1001;
				Pointer::Testing::PublishMouse(rawUp);
				(void)PumpSharedInteraction(context, InteractionClock::now());
				check(!candidate.Done() && samples.size() == 1, "pointer-candidate-raw-up-cannot-submit-click");
				check(enqueue(packet(Pointer::Kind::Up, 1002, 504, { 40, 50 }), 74), "pointer-candidate-native-up");
				(void)PumpSharedInteraction(context, InteractionClock::now());
				check(candidate.Done() && samples.size() == 2, "pointer-candidate-native-up-still-completes");

				FinishBarPointerSession(desktop); samples.clear(); tickets.clear(); context.ResetWait();
				Pointer::Testing::ResetProvider(true); Pointer::Testing::SetClock(2000);
				rawDown = packet(Pointer::Kind::Down, 2000, 0, { 60, 70 }); rawDown.device = 7;
				Pointer::Testing::PublishMouse(rawDown);
				auto drag = readGesture(true, true); drag.Start();
				check(enqueue(packet(Pointer::Kind::Down, 2000, 505, { 60, 70 }), 75), "pointer-raw-drag-native-down");
				(void)PumpSharedInteraction(context, InteractionClock::now());
				rawUp = rawDown; rawUp.kind = Pointer::Kind::Up; rawUp.messageTime = 2001; rawUp.tick = 2001;
				rawUp.screen = { 90000, -80000 }; Pointer::Testing::PublishMouse(rawUp);
				(void)PumpSharedInteraction(context, InteractionClock::now());
				check(drag.Done() && samples.size() == 2 && samples[1].kind == Pointer::Kind::Up
					&& samples[1].generation == 505 && samples[1].screen.x == 90000,
					"pointer-raw-drag-up-preserves-native-identity-and-full-point");
				context.ResetWait(); samples.clear(); tickets.clear();
				auto next = readGesture(false, false); next.Start();
				check(enqueue(packet(Pointer::Kind::Up, 2002, 505, { 60, 70 }), 75)
					&& enqueue(packet(Pointer::Kind::Down, 2003, 506, { 60, 70 }), 76)
					&& enqueue(packet(Pointer::Kind::Up, 2004, 506, { 60, 70 }), 76), "pointer-next-contact-after-raw-release");
				(void)PumpSharedInteraction(context, InteractionClock::now());
				check(next.Done() && samples.size() == 2 && tickets == std::vector<std::uint64_t>{ 76 },
					"pointer-late-native-up-does-not-complete-next-contact");
				inputState.activeMainGestureCaptureTicket.store(0, std::memory_order_release);
				CancelAcceptedMainCapture(desktop); context.ResetWait();
			}
			check(ResetInteractionBusiness(desktop), "business-service-starts-empty");
			std::vector<unsigned> businessOrder;
			std::promise<void> entered; auto enteredResult = entered.get_future();
			const auto token = InteractionBusinessCancellation(desktop);
			check(SubmitInteractionBusiness(desktop, [&]
			{
				businessOrder.push_back(1); entered.set_value();
				std::mutex mutex; std::condition_variable_any wake; std::unique_lock lock(mutex);
				(void)wake.wait(lock, token, [] { return false; });
				businessOrder.push_back(2);
			}, InteractionBusinessKind::Dialog), "cooperative-business-request-accepted");
			check(enteredResult.wait_for(std::chrono::seconds(2)) == std::future_status::ready,
				"business-drain-started");
			check(SubmitInteractionBusiness(desktop, [&] { businessOrder.push_back(3); }), "accepted-save-queued-after-modal-request");
			check(QueueInteractionComponentAction([&] { businessOrder.push_back(4); }), "external-action-queued-in-order");
			CancelInteractionBusiness(desktop); DrainInteractionBusiness(desktop);
			check(businessOrder == std::vector<unsigned>{ 1, 2, 3 }, "shutdown-cancels-dialog-drains-save-skips-pending-launch");
			check(!QueueInteractionComponentAction([] {}), "shutdown-rejects-new-external-action");
			check(ResetInteractionBusiness(desktop), "business-context-fully-joined-before-reuse");
			for (const auto [result, stopDuringDialog] : {
				std::pair{ Inkeys::UI::MessageBox::Result::Ok, false },
				std::pair{ Inkeys::UI::MessageBox::Result::Cancel, false },
				std::pair{ Inkeys::UI::MessageBox::Result::Dismissed, false },
				std::pair{ Inkeys::UI::MessageBox::Result::Failed, false },
				std::pair{ Inkeys::UI::MessageBox::Result::Ok, true } })
			{
				struct ModalProbe
				{
					std::promise<void> entered, released;
					std::shared_future<void> release = released.get_future().share();
					std::atomic_uint closes = 0;
				};
				auto probe = std::make_shared<ModalProbe>(); auto started = probe->entered.get_future();
				const auto cancellation = InteractionBusinessCancellation(desktop); context.ResetWait();
				auto confirm = [probe, result, cancellation]() -> InteractionTask<bool>
				{
					co_return co_await RunInteractionBusiness(DesktopBarInstance(), [probe, result, cancellation]
					{
						return RunMainCloseConfirmation(cancellation, [probe, result]
						{
							probe->entered.set_value();
							return probe->release.wait_for(std::chrono::seconds(2)) == std::future_status::ready
								? result : Inkeys::UI::MessageBox::Result::Failed;
						}, [probe] { ++probe->closes; });
					});
				};
				{
					auto pending = confirm(); pending.Start();
					check(started.wait_for(std::chrono::seconds(2)) == std::future_status::ready, "close-confirmation-business-enters");
					ExMessage cancel{}; cancel.message = WM_CANCELMODE;
					check(EnqueueMainInteractionMessage(desktop, nullptr, cancel), "modal-disable-enqueues-native-cancel");
					(void)PumpSharedInteraction(context, InteractionClock::now());
					check(context.cancelled && pending.Done() && probe->closes == 0, "modal-disable-retires-waiting-gesture-before-confirmation");
					pending.Rethrow();
				}
				// 等待协程已销毁；业务仍持有确认请求，取消/X/失败及生命周期停止不得退出。
				if (stopDuringDialog) CancelInteractionBusiness(desktop);
				probe->released.set_value(); DrainInteractionBusiness(desktop);
				check(probe->closes == (result == Inkeys::UI::MessageBox::Result::Ok && !stopDuringDialog ? 1u : 0u),
					"close-confirmation-commits-once-after-gesture-cancel-and-honors-lifecycle-stop");
				context.ResetWait(); check(ResetInteractionBusiness(desktop), "close-confirmation-business-resets-after-drain");
			}
			{
				auto scope = CreateOffscreenInteractionWorker();
				check(scope != nullptr, "offscreen-factory-starts-production-pump");
				if (scope)
				{
					check(!CreateOffscreenInteractionWorker(), "second-interaction-owner-rejected");
                    {
                        // 没有Pointer Down也必须沿生产worker的deadline等待唤醒。
                        struct DeadlineProbe { UiDeadline deadline;std::mutex mutex;std::condition_variable wake;unsigned calls=0; } probe;
                        const auto deadlineTick=+[](InteractionClock::time_point now,void* opaque){
                            auto& p=*static_cast<DeadlineProbe*>(opaque);bool due=false;const auto next=p.deadline.Consume(now,due);
                            if(due){std::lock_guard lock(p.mutex);++p.calls;p.wake.notify_all();}return next;
                        };
                        const auto noInput=+[](const SurfaceInputEvent&,void*){};
                        const auto window=reinterpret_cast<HWND>(0x101);
                        check(RegisterInteractionSurface(window,11,noInput,deadlineTick,nullptr,&probe,false),"loading-deadline-registers-without-a-pointer");
                        probe.deadline.Publish(InteractionClock::now()+std::chrono::milliseconds(40));WakeInteractionWorker();
                        {std::unique_lock lock(probe.mutex);check(probe.wake.wait_for(lock,std::chrono::seconds(1),[&]{return probe.calls==1;}),"worker-wakes-loading-deadline-without-gesture");}
                        probe.deadline.Publish(InteractionClock::now()+std::chrono::seconds(10));
                        probe.deadline.Publish(InteractionClock::time_point::max());WakeInteractionWorker();
                        {std::unique_lock lock(probe.mutex);check(!probe.wake.wait_for(lock,std::chrono::milliseconds(60),[&]{return probe.calls!=1;}),"cancelled-loading-deadline-does-not-fire");}
                        probe.deadline.Publish(InteractionClock::now()+std::chrono::milliseconds(100));WakeInteractionWorker();
                        UnregisterInteractionSurface(window);check(DrainInteractionSurfaceCallbacks(),"loading-deadline-callbacks-drain-before-context-destruction");
                        {std::unique_lock lock(probe.mutex);check(!probe.wake.wait_for(lock,std::chrono::milliseconds(140),[&]{return probe.calls!=1;}),"unregistered-loading-deadline-cannot-wake-old-generation");}
                    }

					struct WakeProbe { std::mutex mutex; std::condition_variable wake; unsigned calls = 0; } wakeProbe;
					const auto input = +[](const SurfaceInputEvent&, void* value)
					{
						auto& probe = *static_cast<WakeProbe*>(value);
						std::lock_guard lock(probe.mutex); ++probe.calls; probe.wake.notify_all();
					};
					const auto opaque = reinterpret_cast<HWND>(0x100);
					check(RegisterInteractionSurface(opaque, 9, input, nullptr, nullptr, &wakeProbe, false), "opaque-target-registers-without-native-owner");
					SurfaceInputEvent event; event.window = opaque; event.generation = 9; event.message = WM_LBUTTONDOWN;
					check(SubmitSurfaceInput(event), "opaque-target-uses-production-mailbox");
					{
						std::unique_lock lock(wakeProbe.mutex);
						check(wakeProbe.wake.wait_for(lock, std::chrono::seconds(1), [&] { return wakeProbe.calls == 1; }), "production-worker-dispatches-opaque-input");
					}
					UnregisterInteractionSurface(opaque);
					check(DrainInteractionSurfaceCallbacks(), "opaque-callbacks-drain-before-context-destruction");
				}
			}
			check(!InteractionWorkerRunning(), "scope-stop-wakes-and-joins-worker");


		}
		catch (...) { ++failures; std::fputs("[UI3Input] FAIL exception\n", stderr); }
		ResetInteractionInputForTesting();
		inputState.pendingMainInput.clear(); boundWorkerContext = previousContext;
		std::fprintf(stderr, "[UI3Input] %s: production mailbox/dispatcher/continuation/deadline/cancel\n",
			failures ? "FAIL" : "PASS");
		return failures ? 1 : 0;
	}

}

void ClearBarInteractionMessages(BarUISetClass& barOwner, BYTE filter, HWND)
{
	Inkeys::UI::Bar::ObserveAuthorizedFixtureClear(filter, 0);
	// 正常 Up 后的清理不撤销已接受、等待 owner 消费的反馈；其余清理是批量清理，只撤销未激活凭据（E3）。
	if (barOwner.interaction->barPointerLatest.kind != Pointer::Kind::Up && barOwner.interaction->barPointerHapticSession)
		barOwner.interaction->barPointerHapticSession->RevokePending();
	if (auto* context = CurrentWorkerContext(barOwner)) context->currentHapticMessage.reset();
	// 只退休本次会话；不能清掉 mailbox 中下一次 Down 或另一来源的输入。
	FinishBarPointerSession(barOwner);
}

void QueueBarThicknessSliderEnd(BarUISetClass& barOwner, HWND, std::uint64_t ticket)
{
	std::lock_guard lock(barOwner.interaction->mainAttributeCaptureMutex);
	if (ticket && barOwner.interaction->activeMainGestureCaptureTicket.load(std::memory_order_acquire) == ticket
		&& barOwner.interaction->mainGestureCaptureOrdinal)
		barOwner.pointerCancellation.requestedOrdinal.store(barOwner.interaction->mainGestureCaptureOrdinal, std::memory_order_release);
}

void QueueBarColorPickerEnd(BarUISetClass& barOwner, HWND window, std::uint64_t ticket)
{
	QueueBarThicknessSliderEnd(barOwner, window, ticket);
}

namespace
{
	LRESULT ApplyMainAttributeCapture(BarUISetClass& barOwner, HWND window, UINT message, WPARAM action, LPARAM value) noexcept
	{
		auto& inputState = *barOwner.interaction;
		const auto ticket = static_cast<std::uint64_t>(value);
		if (!ticket) return 0;
		const bool slider = message == BarThicknessSliderCaptureMessage;
		if (!slider && message != BarColorPickerCaptureMessage) return 0;
		{
			std::lock_guard lock(inputState.mainAttributeCaptureMutex);
			auto& attribute = slider ? inputState.mainSliderCaptureTicket : inputState.mainColorPickerCaptureTicket;
			auto& retired = slider ? inputState.retiredMainSliderCaptureTicket : inputState.retiredMainColorPickerCaptureTicket;
			auto& captured = slider ? barOwner.barState.drawAttributeBar.thicknessSliderCapture
				: barOwner.barState.drawAttributeBar.colorPickerPointerCapture;
			if (action == BarThicknessSliderCaptureStart)
			{
				// Down 已在原生 owner 建立捕获并签发票据；这里只确认 FIFO 的逻辑接触，绝不跨线程发同步消息。
				if (retired == ticket || !UpdateMainAttributeCapture(barOwner, attribute, ticket, true)) return 0;
				captured = true;
				return 1;
			}
			const bool changed = UpdateMainAttributeCapture(barOwner, attribute, ticket, false);
			if (!changed && inputState.activeMainGestureCaptureTicket.load(std::memory_order_acquire) != ticket) return 0;
			retired = ticket; // 即使取消先于 Start，也不能让延迟的 Start 复活该票据。
			if (changed) captured = false;
		}
		// 原生释放继续回到窗口 owner，精确票据保证旧 Stop 不会释放下一次 Down。
		RequestMainCaptureRelease(barOwner, window, ticket);
		if (action == BarThicknessSliderCaptureCancel) QueueBarThicknessSliderEnd(barOwner, window, ticket);
		return 0;
	}
}

// ====================
// 窗口

namespace
{
	void ProcessBarTooltipTimer(BarUISetClass& barOwner, HWND hWnd, WPARAM wParam)
	{
		bool annotation =
			wParam == BarThicknessAnnotationTooltipGraceTimerId;
		UINT_PTR timerId = annotation
			? BarThicknessAnnotationTooltipGraceTimerId
			: BarThicknessOverflowTooltipGraceTimerId;
		KillTimer(hWnd, timerId);

		auto& drawAttribute = barOwner.barState.drawAttributeBar;
		IdtAtomic<bool>& grace = annotation
			? drawAttribute.thicknessAnnotationHoverGrace
			: drawAttribute.thicknessOverflowHoverGrace;
		IdtAtomic<bool>& hover = annotation
			? drawAttribute.thicknessAnnotationHover
			: drawAttribute.thicknessOverflowHover;
		IdtAtomic<bool>& pinned = annotation
			? drawAttribute.thicknessAnnotationPinned
			: drawAttribute.thicknessOverflowPinned;
		if (!static_cast<bool>(grace))
			return;

		bool popupInteractive = static_cast<bool>(hover)
			|| static_cast<bool>(pinned) || static_cast<bool>(grace);
		grace = false;

		POINT point{};
		bool pointAvailable = ReadBarPointerPosition(&point)
			&& BarScreenToLayout(barOwner, point);
		if (pointAvailable)
			point.y = barOwner.BottomDockRigidHitTestY(point.y);
		auto infoHit = barOwner.shapeMap[annotation
			? BarUISetShapeEnum::DrawAttributeBar_ThicknessAnnotationInfoHit
			: BarUISetShapeEnum::DrawAttributeBar_ThicknessOverflowInfoHit];
		auto popup = barOwner.shapeMap[annotation
			? BarUISetShapeEnum::DrawAttributeBar_ThicknessAnnotationPopup
			: BarUISetShapeEnum::DrawAttributeBar_ThicknessOverflowPopup];
		const auto stateMode = GetStateModeSnapshot();
			bool available = barOwner.barState.drawAttribute
				&& !barOwner.barState.fold
				&& (annotation
					? static_cast<bool>(drawAttribute.penTypeMenuOpen)
						&& !stateMode.laserActive
						&& PenModeSupportsAnnotationLine(
							stateMode.Pen.ModeSelect)
					: static_cast<bool>(
						drawAttribute.thicknessOverflowHintPresent));
			// 颜色选择器盖住下方控件时，宽限期计时器也不得再把悬停还给滑块/提示。
			auto colorPickerPanel = barOwner.colorPicker.Shape(ColorPickerPart::Panel);
			bool colorPickerOccludes = pointAvailable
				&& barOwner.barState.drawAttributeBar.colorPickerOpen
				&& colorPickerPanel
				&& IsPresentedBarVisualHit(barOwner, colorPickerPanel, point.x, point.y);
			bool pointerInside = pointAvailable && available
				&& !colorPickerOccludes
				&& ((infoHit && IsPresentedBarVisualHit(barOwner, infoHit, point.x, point.y))
					|| (popupInteractive && popup && IsPresentedBarVisualHit(barOwner, popup, point.x, point.y)));
			bool changed = static_cast<bool>(hover) != pointerInside;
			hover = pointerInside;

			auto sliderHit = barOwner.shapeMap[
				BarUISetShapeEnum::DrawAttributeBar_ThicknessSliderHit];
			bool sliderAvailable = stateMode.StateModeSelect
				== StateModeSelectEnum::IdtPen
				&& barOwner.barState.drawAttribute && !barOwner.barState.fold
				&& GetBarThicknessSliderRange(
					stateMode.Pen.ModeSelect,
					barOwner.barStyle.dpiZoom, stateMode).supported;
			bool sliderHover = sliderAvailable
				&& drawAttribute.thicknessViewMode
					!= ThicknessViewMode::FineDial
				&& !drawAttribute.thicknessSliderCapture
				&& !colorPickerOccludes
				&& !pointerInside
				&& pointAvailable
				&& ((sliderHit && IsPresentedBarVisualHit(barOwner, sliderHit, point.x, point.y))
					|| IsBarThicknessPreviewPopupHit(
						barOwner, point.x, point.y)
					|| IsBarThicknessPrecisionDragHit(
						barOwner, point.x, point.y));
		if (static_cast<bool>(drawAttribute.thicknessSliderHover)
			!= sliderHover)
		{
			drawAttribute.thicknessSliderHover = sliderHover;
			if (sliderHover
				&& drawAttribute.thicknessViewMode
					== ThicknessViewMode::Preview)
				drawAttribute.thicknessViewMode = ThicknessViewMode::Slider;
			else if (!sliderHover
				&& drawAttribute.thicknessViewMode
					== ThicknessViewMode::Slider
				&& !drawAttribute.thicknessSliderPinned
				&& !drawAttribute.thicknessSliderPressed
				&& !drawAttribute.thicknessSliderDragging)
				drawAttribute.thicknessViewMode = ThicknessViewMode::Preview;
			changed = true;
		}
		if (changed) barOwner.UpdateRendering(false);
		return;
	}
	void ProcessBarPointerLeave(BarUISetClass& barOwner)
	{
		// 离开窗口即收起小尺寸悬停提示。
		PublishBarHoverHintSource(barOwner, false, POINT{}, nullptr);
		if (barOwner.geometryAttribute.ResetPointerFeedback()) barOwner.UpdateRendering(false);
		barOwner.statusIndicator.ResetPointerFeedback();
		const auto idle = Inkeys::UI::Bar::SnapshotPptIdleInput(barOwner);
		UpdatePptIdleInput(barOwner, false, idle.pressed);
		if (barOwner.eraserAttribute.ResetPointerFeedback()) barOwner.UpdateRendering(false);
		if (barOwner.recallAttribute.ResetPointerFeedback()) barOwner.UpdateRendering(false);
		// 原生窗口线程统一处理离开反馈，解除边缘光效的重新激活限制。
		Inkeys::UI::Bar::NotifyBorderCursorSurfacePointerLeft();
		if (barOwner.barState.drawAttributeBar.thicknessSliderHover
			&& !barOwner.barState.drawAttributeBar.thicknessSliderPinned
			&& !barOwner.barState.drawAttributeBar.thicknessSliderPressed
			&& !barOwner.barState.drawAttributeBar.thicknessSliderDragging)
		{
			barOwner.barState.drawAttributeBar.thicknessSliderHover = false;
			if (barOwner.barState.drawAttributeBar.thicknessViewMode
				== ThicknessViewMode::Slider)
				barOwner.barState.drawAttributeBar.thicknessViewMode =
					ThicknessViewMode::Preview;
			barOwner.UpdateRendering(false);
		}
		return;

	}

}

namespace
{
	std::uint64_t DesktopBarCapture::Acquire(std::uint64_t)
	{
		auto& inputState = *barOwner.interaction;
		const auto captureBefore=route?GetCapture():nullptr;
		const auto ticketBefore=route?inputState.mainNativeCaptureOwnership.Current(window):0;
		SetCapture(window);
		if(route&&!inputState.barTouchContext.Current(route)){
			if(Pointer::Touch::ShouldRollbackPreparingCapture(inputState.barTouchContext,route,captureBefore,GetCapture(),ticketBefore,inputState.mainNativeCaptureOwnership.Current(window))){
				inputState.voluntaryBarCaptureRelease=true;ReleaseCapture();inputState.voluntaryBarCaptureRelease=false;
			}
			return 0;
		}
		const auto captured=GetCapture();
		const auto ticket=captured == window ? inputState.mainNativeCaptureOwnership.Begin(window) : 0;
		UiDiag::Log("bar",window,"capture_acquire",ticket?"acquired":"not_captured",WM_LBUTTONDOWN,nullptr,"capture=%p ticket=%llu channel=0x%llx",captured,static_cast<unsigned long long>(ticket),static_cast<unsigned long long>(inputState.barPointerMouse.DiagnosticId()));
		return ticket;
	}
	void DesktopBarCapture::Release(std::uint64_t ticket)
	{
		if (!barOwner.interaction->mainNativeCaptureOwnership.Retire(window, ticket) || GetCapture() != window) { UiDiag::Log("bar",window,"capture_release","ticket_or_owner_mismatch",WM_LBUTTONUP,nullptr,"ticket=%llu",static_cast<unsigned long long>(ticket)); return; }
		barOwner.interaction->voluntaryBarCaptureRelease = true;
		ReleaseCapture();
		UiDiag::Log("bar",window,"capture_release","released",WM_LBUTTONUP,nullptr,"ticket=%llu",static_cast<unsigned long long>(ticket));
		barOwner.interaction->voluntaryBarCaptureRelease = false;
	}
	std::uint64_t AcquireBarNativeCapture(BarUISetClass& owner, HWND window, Pointer::Touch::Identity route)
	{
		return DesktopBarCapture(owner, window, route).Acquire(0);
	}
	void ReleaseBarNativeCapture(BarUISetClass& owner, HWND window, std::uint64_t ticket)
	{
		DesktopBarCapture(owner, window).Release(ticket);
	}
	Pointer::Touch::Probe ProbeBarTouch(void* opaque,const Pointer::Touch::Packet&)
	{
		auto& barOwner = *static_cast<BarUISetClass*>(opaque);
		if(!IsWindowVisible(barOwner.interaction->barTouchContext.window)||!IsWindowEnabled(barOwner.interaction->barTouchContext.window)
			||Inkeys::UI::Bar::CommittedPresentationAlpha()==0)return {};
		// 触摸与鼠标同准入：系统已按分层窗口像素把这一指投给主栏，具体命中交给 worker 的同一套鼠标逻辑。
		return {offSignal||Inkeys::UI::MessageBox::IsShowing()?Pointer::Touch::Hit::Blocked:Pointer::Touch::Hit::Accept,1};
	}
	void RetireBarTouchProducer(BarUISetClass& barOwner, Pointer::Touch::Identity route)
	{
		if(barOwner.interaction->barProducerRoute!=route)return;
		barOwner.interaction->barPointerMouse.EndTouch(barOwner.interaction->barTouchProducer.generation);
		barOwner.interaction->barTouchProducer={};barOwner.interaction->barProducerRoute={};Inkeys::Inputs::SetKeyBoardDown(VK_LBUTTON,false);
	}
	bool DeliverBarTouch(void* opaque,const Pointer::Touch::Packet& packet,Pointer::Touch::Identity route)
	{
		auto& barOwner = *static_cast<BarUISetClass*>(opaque);
		auto& inputState = *barOwner.interaction;
		const HWND hwnd=route.window;
		const POINT hapticPoint{static_cast<LONG>(std::lround(packet.input.x/100.0)),static_cast<LONG>(std::lround(packet.input.y/100.0))};
		const bool diagnostic=Inkeys::Drawing::Draw3::HapticDiagnostics::Enabled();
		if(packet.kind==Pointer::Kind::Down){
			const auto generation=++inputState.barTouchGeneration;
			if(!inputState.barPointerMouse.BeginTouch(generation))return false;
			inputState.barProducerRoute=route;
			inputState.barTouchProducer={packet.input.hSource,packet.input.dwID,true,
				(packet.input.dwFlags&TOUCHEVENTF_PRIMARY)!=0,packet.screen,generation};
			const char* reason="none";BarHaptics::ContactTokens::MatchDiagnostics matches{};
			{
				std::lock_guard lock(inputState.barHapticMutex);
				inputState.barTouchProducer.hapticToken=inputState.barHapticTokens.BindDown(packet.input,hapticPoint,GetTickCount64(),diagnostic?&reason:nullptr,diagnostic?&matches:nullptr);
				inputState.barTouchProducer.haptic=inputState.barHapticTokens.Hold(inputState.barTouchProducer.hapticToken);
			}
			if(diagnostic)Inkeys::Drawing::Draw3::HapticDiagnostics::Log("bar_touch","phase=down touch=%u flags=0x%lx mask=0x%lx source=%p time=%lu point=%ld,%ld token=%u match=%s candidates=%u/%u/%u/%u",packet.input.dwID,packet.input.dwFlags,packet.input.dwMask,packet.input.hSource,packet.input.dwTime,hapticPoint.x,hapticPoint.y,inputState.barTouchProducer.hapticToken,reason,matches.recent,matches.source,matches.time,matches.point);
			Inkeys::Inputs::SetKeyBoardDown(VK_LBUTTON,true);
		}else if(inputState.barProducerRoute!=route||!inputState.barTouchProducer.active)return false;
		const auto ticket=packet.kind==Pointer::Kind::Down?AcquireBarNativeCapture(barOwner, hwnd,route):inputState.mainNativeCaptureOwnership.Current(hwnd);
		// SetCapture 可同步取消旧 HWND；回到此处须复核本地代次和已呈现语义。
		if(!inputState.barTouchContext.Current(route)||inputState.barProducerRoute!=route){ReleaseBarNativeCapture(barOwner, hwnd,ticket);return false;}
		if(packet.kind==Pointer::Kind::Down){
			const auto probe=ProbeBarTouch(opaque,packet);
			if(probe.hit!=Pointer::Touch::Hit::Accept||probe.semantic!=inputState.barTouchContext.semantic){ReleaseBarNativeCapture(barOwner, hwnd,ticket);return false;}
		}else{
			const auto before=inputState.barTouchProducer.hapticToken;const char* reason="none";
			{
				std::lock_guard lock(inputState.barHapticMutex);
				inputState.barTouchProducer.hapticToken=inputState.barHapticTokens.Touch(before,packet.input,hapticPoint,packet.kind==Pointer::Kind::Up,diagnostic?&reason:nullptr);
			}
			if(diagnostic&&(packet.kind==Pointer::Kind::Up||(before&&!inputState.barTouchProducer.hapticToken)))Inkeys::Drawing::Draw3::HapticDiagnostics::Log("bar_touch","phase=%s touch=%u flags=0x%lx mask=0x%lx source=%p time=%lu point=%ld,%ld token_before=%u token=%u match=%s",packet.kind==Pointer::Kind::Up?"up":"move",packet.input.dwID,packet.input.dwFlags,packet.input.dwMask,packet.input.hSource,packet.input.dwTime,hapticPoint.x,hapticPoint.y,before,inputState.barTouchProducer.hapticToken,reason);
		}
		inputState.barTouchProducer.point=packet.screen;
		Pointer::Sample sample;sample.source=Pointer::Source::Touch;sample.kind=packet.kind;
		sample.screen=packet.screen;sample.messageTime=packet.messageTime;sample.tick=packet.tick;
		sample.generation=inputState.barTouchProducer.generation;sample.device=reinterpret_cast<std::uintptr_t>(packet.input.hSource);sample.contact=packet.input.dwID;
		ExMessage translated{};translated.message=packet.kind==Pointer::Kind::Down?WM_LBUTTONDOWN:packet.kind==Pointer::Kind::Up?WM_LBUTTONUP:WM_MOUSEMOVE;
		translated.x=static_cast<short>(clamp<LONG>(sample.screen.x,SHRT_MIN,SHRT_MAX));translated.y=static_cast<short>(clamp<LONG>(sample.screen.y,SHRT_MIN,SHRT_MAX));translated.lbutton=packet.kind!=Pointer::Kind::Up;
		// 只有关联仍成立（token 非零：Down 已精确绑定、Move/Up 逐包匹配）的样本才携带凭据；失配的 Up/Move 传空，
		// 抬起激活不会借失配的 Up 发布。生产侧保留原引用，后续取消仍可使其失效。
		const auto sampleHaptic=inputState.barTouchProducer.hapticToken?inputState.barTouchProducer.haptic:decltype(inputState.barTouchProducer.haptic){};
		const bool accepted=EnqueueBarPointerSample(barOwner, hwnd,translated,sample,ticket,sampleHaptic);
		UiDiag::Log("bar",hwnd,"touch_enqueue",accepted?"accepted":"queue_rejected",translated.message,&sample,"origin=%p registration=%llu route_generation=%llu ticket=%llu haptic_token=%u",packet.origin,static_cast<unsigned long long>(route.registration),static_cast<unsigned long long>(route.generation),static_cast<unsigned long long>(ticket),inputState.barTouchProducer.hapticToken);
		if(packet.kind==Pointer::Kind::Up){RetireBarTouchProducer(barOwner, route);ReleaseBarNativeCapture(barOwner, hwnd,ticket);}
		return accepted;
	}
	void CancelBarTouch(void* opaque,Pointer::Touch::Identity route,bool windowCleanup)
	{
		auto& barOwner = *static_cast<BarUISetClass*>(opaque);
		auto& inputState = *barOwner.interaction;
		if(inputState.barProducerRoute!=route)return;
		Pointer::Sample sample;sample.source=Pointer::Source::Touch;sample.kind=Pointer::Kind::Cancel;
		sample.screen=inputState.barTouchProducer.point;sample.messageTime=inputState.barTouchContext.latest.messageTime;
		sample.tick=Inkeys::Window::MessageDispatch::PostedTick(sample.messageTime);sample.generation=inputState.barTouchProducer.generation;
		sample.device=reinterpret_cast<std::uintptr_t>(inputState.barTouchProducer.source);sample.contact=inputState.barTouchProducer.id;
		// 整窗清理只撤销未激活凭据，排队的取消也标记为窗口级；其余触摸路由取消为接触级 Hard（E3，design §10.6）。
		if(inputState.barTouchProducer.haptic){if(windowCleanup)inputState.barTouchProducer.haptic->RevokePending();else inputState.barTouchProducer.haptic->RevokeHard();}
		ExMessage cancel{};cancel.message=WM_LBUTTONUP;cancel.x=static_cast<short>(clamp<LONG>(sample.screen.x,SHRT_MIN,SHRT_MAX));cancel.y=static_cast<short>(clamp<LONG>(sample.screen.y,SHRT_MIN,SHRT_MAX));
		const auto ticket=inputState.mainNativeCaptureOwnership.Current(route.window);
		(void)EnqueueBarPointerSample(barOwner, route.window,cancel,sample,ticket,inputState.barTouchProducer.haptic,windowCleanup);
		RetireBarTouchProducer(barOwner, route);ReleaseBarNativeCapture(barOwner, route.window,ticket);
	}

}

namespace Inkeys::UI::Bar
{
	void RegisterNativeTouchInput(HWND hwnd)
	{
		auto& barOwner = DesktopBarInstance();
		(void)Pointer::Touch::RegisterTarget(0, hwnd, barOwner.interaction->barTouchContext,
			{ ProbeBarTouch, DeliverBarTouch, CancelBarTouch }, &barOwner);
	}
}

LRESULT BarUISetClass::DesktopInputHost::CancelMode(BarUISetClass& barOwner, HWND hWnd)
{
	auto& inputState = *barOwner.interaction;
	ExMessage cancel{}; cancel.message = WM_CANCELMODE; (void)EnqueueMainInteractionMessage(barOwner, hWnd, cancel, inputState.mainNativeCaptureOwnership.Current(hWnd));
	// Whiteboard Exit 会通过 Window Service 广播取消消息，清掉 Bar 的捕获和浮层输入。
	barOwner.ShutdownWindowInput(hWnd);
	barOwner.UpdateRendering(false);
	return 0;
}
LRESULT BarUISetClass::DesktopInputHost::CaptureChanged(BarUISetClass& barOwner, HWND hWnd)
{
	auto& inputState = *barOwner.interaction;
	if (!inputState.voluntaryBarCaptureRelease)
	{
		// 原生捕获仅作兼容；失去捕获不能替 Raw/Touch 伪造成功抬手。
		const auto ticket = inputState.mainNativeCaptureOwnership.Current(hWnd);
		(void)inputState.mainNativeCaptureOwnership.Retire(hWnd, ticket);
		std::lock_guard lock(inputState.mainAttributeCaptureMutex);
		if (const auto attribute = inputState.mainColorPickerCaptureTicket.exchange(0)) inputState.retiredMainColorPickerCaptureTicket = attribute;
		if (const auto attribute = inputState.mainSliderCaptureTicket.exchange(0)) inputState.retiredMainSliderCaptureTicket = attribute;
		barOwner.barState.drawAttributeBar.colorPickerPointerCapture = false;
		barOwner.barState.drawAttributeBar.thicknessSliderCapture = false;
	}
	return 0;
}

LRESULT CALLBACK barWindowMsgCallback(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	auto& barOwner = DesktopBarInstance();
	auto& inputState = *barOwner.interaction;
	UiDiag::Raw("bar", hWnd, msg, wParam, lParam, inputState.barPointerMouse.DiagnosticId());
	Pointer::Touch::DrainCancels();
	if(msg==Pointer::Touch::CancelWakeMessage)return 0;
	if(msg==WM_CANCELMODE||msg==WM_DESTROY||(msg==WM_SHOWWINDOW&&!wParam)
		||msg==WM_DPICHANGED||msg==WM_DISPLAYCHANGE)Pointer::Touch::CancelWindow(hWnd);
	if(msg==WM_CAPTURECHANGED&&!inputState.voluntaryBarCaptureRelease)Pointer::Touch::CancelTargetWindow(hWnd);
	if(msg==WM_DESTROY)Pointer::Touch::RetireTarget(hWnd);
	if (const auto ticket = inputState.pendingMainNativeReleaseTicket.exchange(0, std::memory_order_acq_rel))
		ReleaseBarNativeCapture(barOwner, hWnd, ticket);
	if (msg == BarInputReleaseCaptureMessage)
	{
		ReleaseBarNativeCapture(barOwner, hWnd, static_cast<std::uint64_t>(wParam));
		return 0;
	}
	// 被动旁观 Pointer，仍沿原路径交给 DefWindowProc；不改变 capture 或光标。
	ObserveBarHapticPointer(barOwner, msg, wParam);
	// 阶段1探针（INKEYS_POINTER_PROBE=1）：触觉旁观后，接触阶段 Pointer 不交 DefWindowProc；默认关闭。
	if (UiDiag::Probe::Swallow("bar", hWnd, msg, wParam)) return 0;
	// 手指/笔接触直接由 Pointer 进入业务（PointerMode）；返回 0 使系统不再派生 WM_TOUCH/兼容 Mouse。
	if (Pointer::Touch::HandlePointer(hWnd, msg, wParam)) return 0;
	if (msg == WM_CREATE)
	{
		(void)Pointer::AttachRawMouse(hWnd);
		inputState.barPointerMouse.SetWakeWindow(hWnd, BarPointerInputWakeMessage);
		// 只有现有窗口宿主选择消息队列；UI3 的通知与推进方不持有 HWND。
		SetLightingPublisherWake([hWnd](std::uint64_t serial){
			if(!PostMessage(hWnd,BarLightingPointerWakeMessage,static_cast<WPARAM>(serial),0)){
				LightingPointerNotification discarded;(void)ReadLightingPointerNotification(serial,discarded);
			}
		});
		return DefWindowProcW(hWnd, msg, wParam, lParam);
	}
	if (msg == BarPointerInputWakeMessage)
	{
		Inkeys::UI::UI3::WakeInteractionWorker();
		return 0;
	}
	if (msg == WM_DESTROY)
	{
		ExMessage cancel{}; cancel.message = WM_DESTROY; (void)EnqueueMainInteractionMessage(barOwner, hWnd, cancel, inputState.mainNativeCaptureOwnership.Current(hWnd));
		SetLightingPublisherWake({});
		barOwner.ShutdownWindowInput(hWnd);
		Pointer::DetachRawMouse(hWnd);
		return DefWindowProcW(hWnd, msg, wParam, lParam);
	}
	if (msg == WM_CANCELMODE) return BarUISetClass::DesktopInputHost::CancelMode(barOwner, hWnd);
	// 关闭后不允许迟到的计时器或 Raw Input 重新建立交互/追踪状态。
	if (offSignal) return DefWindowProcW(hWnd, msg, wParam, lParam);
	// 显式主题配置优先，WM_THEMECHANGED 继续走默认窗口处理但不改写 Bar 目标。
	if (msg == WM_DPICHANGED || msg == WM_DISPLAYCHANGE || msg == WM_SETTINGCHANGE)
	{
		if (msg == WM_DPICHANGED)
			barOwner.PublishWindowDpi(LOWORD(wParam));
		else
			(void)Inkeys::Display::Refresh(msg == WM_DISPLAYCHANGE
				? Inkeys::Display::ChangeReason::Display
				: Inkeys::Display::ChangeReason::Settings);
		return 0;
	}

	if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN)
		inputState.BarAutoCollapseNativeDownSerial.fetch_add(1, std::memory_order_acq_rel);

	switch (msg)
	{
	case WM_MOUSEACTIVATE:
		// Bar 从创建起不激活；返回该值仍会继续投递本次鼠标点击。
		return MA_NOACTIVATE;

	case WM_INPUT:
	{
		if (Pointer::HandleRawMouse(lParam))
		{
			Inkeys::Drawing::Draw3::RecordCursorRawInput(lParam);
			barOwner.RegisterBorderCursorLight(hWnd);
		}
		// 私有有序通道供交互线程消费，默认过程仍负责 HRAWINPUT 清理。
		return DefWindowProcW(hWnd, msg, wParam, lParam);
	}

	case WM_TIMER:
	{
		if (wParam == BarBorderCursorGraceTimerId)
		{
			barOwner.HandleBorderCursorGraceTimeout(hWnd);
			return 0;
		}

		if (wParam == BarRecallChromeIdleTimerId)
		{
			// 浮窗静止时渲染线程在休眠。到期只唤醒一帧；提前触发则按剩余时间重装。
			unsigned retryMs = 0;
			if (barOwner.PollRecallChromeIdleTimer(retryMs))
				barOwner.UpdateRendering(false);
			else if (retryMs != 0)
				SetTimer(hWnd, BarRecallChromeIdleTimerId, retryMs, nullptr);
			else
				KillTimer(hWnd, BarRecallChromeIdleTimerId);
			return 0;
		}
		if (wParam == BarThicknessAnnotationTooltipGraceTimerId
			|| wParam == BarThicknessOverflowTooltipGraceTimerId)
		{
			ExMessage timer{}; timer.message = WM_TIMER; timer.category = EM_WINDOW; timer.wParam = wParam;
			(void)EnqueueMainInteractionMessage(barOwner, hWnd, timer);
			return 0;
		}
		return DefWindowProcW(hWnd, msg, wParam, lParam);
	}

	case BarBorderCursorSuspendMessage:
	{
		barOwner.SuspendBorderCursorTracking(hWnd, wParam != 0);
		return 0;
	}

	case BarCanvasDrawingActivityMessage:
	{
		barOwner.HandleCanvasDrawingActivity(hWnd, wParam != 0);
		return 0;
	}

	case BarLightingPointerWakeMessage:
	{
		LightingPointerNotification notification;
		if(!ReadLightingPointerNotification(static_cast<std::uint64_t>(wParam),notification))return 0;
		if (notification.kind == LightingPointerEventKind::Entered)
			barOwner.ActivateBorderCursorTracking(hWnd);
		else if(notification.kind == LightingPointerEventKind::Left)
		{
			// PageControl 的真实离开与 Bar 自身 WM_MOUSELEAVE 使用同一解锁语义。
			{
				lock_guard lock(barOwner.borderCursorLightMutex);
				barOwner.borderCursorActivationBlockedUntilLeave = false;
			}
			barOwner.RegisterBorderCursorLight(hWnd);
		}
		else barOwner.RegisterBorderCursorLight(hWnd);
		return 0;
	}

	case BarThicknessSliderCaptureMessage:
	case BarColorPickerCaptureMessage:
		return ApplyMainAttributeCapture(barOwner, hWnd, msg, wParam, lParam);

	case WM_CAPTURECHANGED:
		return BarUISetClass::DesktopInputHost::CaptureChanged(barOwner, hWnd);

	case WM_MOUSELEAVE:
	{
		ExMessage leave{}; leave.message = WM_MOUSELEAVE; leave.category = EM_WINDOW;
		(void)EnqueueMainInteractionMessage(barOwner, hWnd, leave);
		return 0;
	}

	case WM_TABLET_QUERYSYSTEMGESTURESTATUS:
	{
		DWORD flags = 0;
		flags |= (0x00000001);
		flags |= (0x00000008);
		flags |= (0x00000100);
		flags |= (0x00000200);
		flags |= (0x00010000);
		return (LRESULT)flags;
	}

	case WM_TOUCH:
		return Pointer::Touch::HandleMessage(hWnd,wParam,lParam);

	case WM_LBUTTONDOWN:
	case WM_LBUTTONUP:
	case WM_LBUTTONDBLCLK:
	case WM_RBUTTONDOWN:
	case WM_RBUTTONUP:
	case WM_RBUTTONDBLCLK:
	case WM_MOUSEMOVE:
	case WM_MOUSEWHEEL:
	case WM_MOUSEHWHEEL:
	case WM_MBUTTONDOWN:
	case WM_MBUTTONUP:
	case WM_MBUTTONDBLCLK:
	case WM_XBUTTONDOWN:
	case WM_XBUTTONUP:
	case WM_XBUTTONDBLCLK:
	{
		// Pen 与 Touch 均由 WM_TOUCH 合成；系统兼容鼠标副本不能再次进入 Bar。
		if (Inkeys::Message::IsPointerGeneratedMouseMessage(
			msg, static_cast<ULONG_PTR>(GetMessageExtraInfo())))
		{ if(UiDiag::Enabled()) { UiDiag::ErrorScope diagnosticError; UiDiag::Log("bar",hWnd,"filter","pointer_promoted_mouse",msg,nullptr,"extra=0x%llx",static_cast<unsigned long long>(GetMessageExtraInfo())); } return 0; }
		if (msg == WM_MOUSEMOVE) barOwner.ActivateBorderCursorTracking(hWnd);
		// 只在未按键的移动时注册，避免为持键手势新增离开语义。
		if (msg == WM_MOUSEMOVE && barOwner.AppliedSizeMode() == BarSizeMode::Compact
			&& !(wParam & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON)))
		{
			// 小尺寸悬停提示依赖离开事件收起；边缘光效关闭时原路径不注册 TME_LEAVE。
			TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE, hWnd, 0 };
			(void)TrackMouseEvent(&track);
		}
		if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK)
		{
			Inkeys::Inputs::SetKeyBoardDown(VK_LBUTTON, true);
		}
		if (msg == WM_LBUTTONUP)
		{
			Inkeys::Inputs::SetKeyBoardDown(VK_LBUTTON, false);
		}

		// 否则当成真正的鼠标消息处理

		break;
	}

	default:
		return DefWindowProcW(hWnd, msg, wParam, lParam);
	}

	return DefWindowProcW(hWnd, msg, wParam, lParam);
}

// UI 总集
void BarUISetClass::CloseAnnotationTooltip()
{
	if (!interaction->routed.load() && floating_window && IsWindow(floating_window))
		KillTimer(floating_window, BarThicknessAnnotationTooltipGraceTimerId);
	barState.drawAttributeBar.thicknessAnnotationHover = false;
	barState.drawAttributeBar.thicknessAnnotationHoverGrace = false;
	barState.drawAttributeBar.thicknessAnnotationPinned = false;
	barState.drawAttributeBar.thicknessAnnotationClosePress = false;
}

void BarUISetClass::CloseThicknessOverflowTooltip()
{
	if (!interaction->routed.load() && floating_window && IsWindow(floating_window))
		KillTimer(floating_window, BarThicknessOverflowTooltipGraceTimerId);
	barState.drawAttributeBar.thicknessOverflowHover = false;
	barState.drawAttributeBar.thicknessOverflowHoverGrace = false;
	barState.drawAttributeBar.thicknessOverflowPinned = false;
	barState.drawAttributeBar.thicknessOverflowClosePress = false;
}

void BarUISetClass::CloseDrawAttributeTooltips()
{
	CloseAnnotationTooltip();
	CloseThicknessOverflowTooltip();
}

void BarUISetClass::ClosePenTypeMenu()
{
	ClosePenTypeMenuState();
	// 悬停阶段不在调用线程直接置 None：写阶段清理请求（进程级新序号），由帧首对账施加，白板渲染树经快照同样收到。
	WriteHoverPressRequest([this] { penTypeMenuStageClearSerial = Inkeys::UI::UI3::HoverPressRequest::NextSerial(); });
}

void BarUISetClass::ClosePenTypeMenuState()
{
	barState.drawAttributeBar.penTypeMenuOpen = false;
	barState.drawAttributeBar.penTypeExtensionPress = false;
	barState.drawAttributeBar.penTypeFreeLinePress = false;
	// 菜单退场时同步清除问号的宽限期、固定态和命中区域状态。
	CloseAnnotationTooltip();
}

void BarUISetClass::CollapseAuxiliaryPanelsForSizeSwitch(bool renderThreadOwnsTree)
{
	barState.drawAttribute = false;
	barState.eraserSensitivityOpen = false;
	barState.eraserAttribute = false;
	barState.geometryAttribute = false;
	barState.moreExpanded = false;
	if (renderThreadOwnsTree)
	{
		ClosePenTypeMenuState();
		ClearPenTypeMenuHoverStages();
	}
	else ClosePenTypeMenu();
	// 撤回弹窗由历史状态投影，需在源状态上收起，否则下一次投影会重新打开。
	SettleRecallChromeForWorkspace();
	if (!renderThreadOwnsTree)
	{
		// 桌面换档后同一帧的 SubmitTargetsAndLayout 会因属性栏已收起而关闭取色器、结束粗细滑块手势；
		// worker 换档后立即发布快照，不经那段渲染图清理，这里按相同条件在内容状态上逐项收尾。
		auto& attribute = barState.drawAttributeBar;
		if (attribute.colorPickerOpen || colorPicker.colorPickerPointerPressed || attribute.colorPickerPointerCapture)
			CloseColorPicker(true);
		if (attribute.thicknessSliderHover || attribute.thicknessSliderPinned || attribute.thicknessSliderPressed
			|| attribute.thicknessSliderDragging || attribute.thicknessPreviewDragging || attribute.thicknessFineDialDragging
			|| attribute.thicknessFineDialPhysicsActive || attribute.thicknessFineDialActivationPreviewActive
			|| attribute.thicknessFineDialActivationDwellActive
			|| static_cast<float>(attribute.thicknessFineDialActivationPreviewProgress) > 0.0f
			|| attribute.thicknessViewMode != ThicknessViewMode::Preview || attribute.thicknessSliderCapture)
			CloseThicknessSlider(true);
	}
}

void BarUISetClass::CloseThicknessSlider(bool cancelCapture)
{
	bool gestureActive =
		barState.drawAttributeBar.thicknessSliderPressed
		|| barState.drawAttributeBar.thicknessSliderDragging
		|| barState.drawAttributeBar.thicknessPreviewDragging
		|| barState.drawAttributeBar.thicknessFineDialDragging
		|| barState.drawAttributeBar.thicknessFineDialPhysicsActive
		|| barState.drawAttributeBar.thicknessSliderCapture;
	barState.drawAttributeBar.thicknessViewMode = ThicknessViewMode::Preview;
	barState.drawAttributeBar.thicknessSliderHover = false;
		barState.drawAttributeBar.thicknessSliderPinned = false;
		barState.drawAttributeBar.thicknessSliderDragging = false;
		barState.drawAttributeBar.thicknessPreviewDragging = false;
		barState.drawAttributeBar.thicknessSliderPressed = false;
		barState.drawAttributeBar.thicknessSliderCandidateWidth = 0.0f;
		barState.drawAttributeBar.thicknessFineDialVisualWidth = 0.0f;
		barState.drawAttributeBar.thicknessFineDialCandidateActive = false;
		barState.drawAttributeBar.thicknessFineDialDragging = false;
		barState.drawAttributeBar.thicknessFineDialPhysicsActive = false;
		barState.drawAttributeBar.thicknessFineDialRangeTransitionActive = false;
		barState.drawAttributeBar.thicknessFineDialActivationPreviewActive = false;
		barState.drawAttributeBar.thicknessFineDialActivationDwellActive = false;
		barState.drawAttributeBar.thicknessFineDialActivationPreviewProgress = 0.0f;
		barState.drawAttributeBar.thicknessFineDialActivationPreviewVisualWidth = 0.0f;
		barState.drawAttributeBar.thicknessFineDialPopupExitLatchRequested = false;
		barState.drawAttributeBar.thicknessSliderHoldHintActive = false;
		barState.drawAttributeBar.thicknessSliderHoldLocked = false;
		barState.drawAttributeBar.thicknessSliderHoldProgress = 0.0f;

		if ((interaction->routed.load() || (specTarget.Kind() == FrameTargetKind::GdiCompatibleBitmap
			&& floating_window && IsWindow(floating_window)))
			&& (barState.drawAttributeBar.thicknessSliderCapture
				|| (cancelCapture && gestureActive)))
		{
			ApplyMainAttributeCapture(*this, floating_window, BarThicknessSliderCaptureMessage,
				cancelCapture
					? BarThicknessSliderCaptureCancel
					: BarThicknessSliderCaptureStop,
			static_cast<LPARAM>(CurrentWorkerContext(*this) ? MainGestureCaptureTicket(*this)
				: interaction->mainSliderCaptureTicket.load(std::memory_order_acquire)));
	}
	else barState.drawAttributeBar.thicknessSliderCapture = false;
}

void BarUISetClass::CloseColorPicker(bool cancelCapture)
{
	auto& picker = barState.drawAttributeBar;
	bool gestureActive = colorPicker.colorPickerPointerPressed
		|| picker.colorPickerPointerCapture;
	picker.colorPickerOpen = false;
	colorPicker.Cancel();
	colorPicker.colorPickerPointerPressed = false;
	colorPicker.colorPickerHoldHintActive = false;
	colorPicker.colorPickerHoldLocked = false;
	colorPicker.colorPickerHoldProgress = 0.0f;
	colorPicker.colorPickerTonePress = false;
	colorPicker.colorPickerClosePress = false;
	if (interaction->routed.load() || (specTarget.Kind() == FrameTargetKind::GdiCompatibleBitmap
		&& floating_window && IsWindow(floating_window)))
	{
		if (picker.colorPickerPointerCapture || (cancelCapture && gestureActive))
		{
			ApplyMainAttributeCapture(*this, floating_window, BarColorPickerCaptureMessage,
				cancelCapture
					? BarColorPickerCaptureCancel
					: BarColorPickerCaptureStop,
				static_cast<LPARAM>(CurrentWorkerContext(*this) ? MainGestureCaptureTicket(*this)
					: interaction->mainColorPickerCaptureTicket.load(std::memory_order_acquire)));
			return;
		}
	}
	picker.colorPickerPointerCapture = false;
}

void BarUISetClass::ToggleGeometryColorPicker(bool below)
{
	auto& picker = barState.drawAttributeBar;
	if (picker.colorPickerOpen && picker.colorPickerForGeometry) { CloseColorPicker(false); return; }
	if (picker.colorPickerOpen) CloseColorPicker(false);
	// 先写来源再打开：渲染线程按来源取可用条件与锚点，不会把形状入口当成绘制属性入口。
	picker.colorPickerForGeometry = true;
	picker.colorPickerOpen = true;
	const COLORREF color = GetPenColor() & 0x00FFFFFF;
	colorPicker.ProjectColor(color, IsBarPresetColor(color), below, true);
}

void BarUISetClass::PanelOpening(bool recall)
{
	// 仅成功打开的主栏目标参与排序。桌面没有翻页宿主，只处理主栏内部让位。
	if (auto* context = CurrentWorkerContext(*this); context && context->menuSequence)
		++*context->menuSequence;
	if (!recall) YieldRecallToPanel();
	CollapseAuxiliaryPanels(true);
}

void BarUISetClass::CollapseAuxiliaryPanels(bool cancelCapture)
{
	geometryAttribute.Close(*this);
	eraserAttribute.Close(*this);
	recallAttribute.Close(*this);
	barState.drawAttribute = false;
	barState.geometryAttribute = false;
	barState.moreExpanded = false;
	ClosePenTypeMenu();
	CloseDrawAttributeTooltips();
	CloseThicknessSlider(cancelCapture);
	CloseColorPicker(cancelCapture);
}

void BarUISetClass::ArmRecallChromeIdleTimer() noexcept
{
	if (interaction->routed.load() || !floating_window || !IsWindow(floating_window)) return;
	SetTimer(floating_window, BarRecallChromeIdleTimerId,
		static_cast<UINT>(Inkeys::UI::Bar::RecallChromeIdleSeconds * 1000.0), nullptr);
}

void BarUISetClass::DisarmRecallChromeIdleTimer() noexcept
{
	if (interaction->routed.load() || !floating_window || !IsWindow(floating_window)) return;
	KillTimer(floating_window, BarRecallChromeIdleTimerId);
}

void BarUISetClass::ShutdownWindowInput(HWND hWnd)
{
	Inkeys::UI::Bar::ResetPptIdleInput(*this);
	Inkeys::UI::Bar::PublishPptIdleDeadline(*this, std::chrono::steady_clock::time_point::max());
	Pointer::Touch::CancelWindow(hWnd);
	PublishBarPointerCancellation(*this);
	interaction->barPointerMouse.EndTouch(interaction->barTouchProducer.generation);
	interaction->barTouchProducer = {};
	if (!hWnd) return;

	// 先撤销输入源，避免 ReleaseCapture 重入时继续向交互队列投递手势。
	KillTimer(hWnd, BarBorderCursorGraceTimerId);
	KillTimer(hWnd, BarThicknessAnnotationTooltipGraceTimerId);
	KillTimer(hWnd, BarThicknessOverflowTooltipGraceTimerId);
	KillTimer(hWnd, BarRecallChromeIdleTimerId);
	geometryAttribute.StopCarousel();
	barState.drawAttributeBar.thicknessSliderCapture = false;
	barState.drawAttributeBar.colorPickerPointerCapture = false;
	ReleaseBarNativeCapture(*this, hWnd, interaction->mainNativeCaptureOwnership.Current(hWnd));
	SuspendBorderCursorTracking(hWnd);
}

namespace
{
struct BarInteractionMemberAccess
{
	InteractionTask<BarSeekResult> (BarUISetClass::*seek)(const ExMessage&) = nullptr;
	void (BarUISetClass::*closeThicknessOverflowTooltip)() = nullptr;
	void (BarUISetClass::*closeDrawAttributeTooltips)() = nullptr;
	void (BarUISetClass::*closePenTypeMenu)() = nullptr;
	void (BarUISetClass::*closeThicknessSlider)(bool) = nullptr;
	void (BarUISetClass::*closeColorPicker)(bool) = nullptr;
};

enum class BarInteractionStageResult : int
{
	PassThrough,
	Consumed,
	Shutdown,
};

// 单次交互线程会话持有临时状态，BarUISetClass 只保留稳定产品状态。
class BarInteractionSession final
{
private:
	// 枚举移到 Bar.Main.cppm，渲染侧按同一目标对账；会话内保留原名以免改动调用点。
	using IndependentHoverTargetEnum = BarIndependentHoverTarget;

	enum class ThicknessFineDialPhase : int
	{
		Idle,
		Dragging,
		Inertia,
		Settling,
	};

	struct ThicknessFineDialVelocitySample
	{
		double screenX = 0.0;
		ULONGLONG tick = 0;
	};

public:
	BarInteractionSession(BarUISetClass& owner,
		std::atomic<unsigned long long>& clickPulseSerial,
		BarInteractionMemberAccess access)
		: barUISet(owner),
		barButtonSet(owner.barButtonSet),
		barState(owner.barState),
		barStyle(owner.barStyle),
		shapeMap(owner.shapeMap),
		superellipseMap(owner.superellipseMap),
		mainButtonClickPulseSerial(clickPulseSerial),
		memberAccess(access)
	{
	}

	static bool ReplayMoreLayoutPress(const shared_ptr<BarButtonClass>& button, const std::function<void()>& duringPress)
	{
		auto& desktop = DesktopBarInstance();
		if (boundWorkerContext || !desktop.interaction->pendingMainInput.empty() || InteractionWorkerRunning()) return false;
		Inkeys::UI::Bar::MainInteractionHandlerScope mainInput(desktop);
		std::atomic<unsigned long long> pulse{ 0 };
		BarInteractionSession session(desktop, pulse, {});
		MainInteractionAwaitContext context{ &desktop };
		struct Restore
		{
			~Restore() { boundWorkerContext = nullptr; DesktopBarInstance().interaction->pendingMainInput.clear(); }
		} restore;
		boundWorkerContext = &context;
		context.currentButtonHit = button;
		context.currentHitFrozen = true;
		context.currentLayoutGeneration = desktop.barButtonSet.LayoutGeneration();
		session.barState.moreExpanded = true;
		session.msg.category = EM_MOUSE;
		session.msg.message = WM_LBUTTONDOWN;
		session.msg.lbutton = true;
		session.msg.x = session.msg.y = -30000;
		session.hoveredMainBarButton = button;
		auto press = session.HandleMorePointerStage();
		press.Start();
		if (press.Done() || !context.continuation) return false;
		duringPress();
		// 抬起保留旧帧的命中，必须由当前活动组的身份校验拒绝退休对象。
		SharedInputEnvelope up;
		up.main = session.msg;
		up.main.message = WM_LBUTTONUP;
		up.main.lbutton = false;
		up.mainButtonHit = button;
		up.mainHitFrozen = true;
		desktop.interaction->pendingMainInput.push_back(std::move(up));
		(void)PumpSharedInteraction(context, InteractionClock::now());
		return press.Done();
	}

	// 插件请求的点击：从提交到执行走生产路径，只省去交互线程本身。
	static int RunPluginUiTest(BarUISetClass& owner, BarInteractionMemberAccess access)
	{
		namespace Plugin = Inkeys::Plugin;
		using Result = Plugin::UiActionResult;
		using Kind = Plugin::UiActionKind;
		if (boundWorkerContext || InteractionWorkerRunning()) return 1;
		int failures = 0;
		const auto check = [&](bool passed, const char* name, std::source_location where = std::source_location::current())
		{
			(void)Inkeys::Testing::Record(passed, name, where);
			if (!passed) { ++failures; std::fprintf(stderr, "[PluginUi] failed: %s\n", name); }
		};
		Inkeys::UI::Bar::MainInteractionHandlerScope mainInput(owner);
		std::atomic<unsigned long long> pulse{0};
		BarInteractionSession session(owner, pulse, access);
		MainInteractionAwaitContext context{&owner};
		boundWorkerContext = &context;
		auto& center = Plugin::GlobalUiCenter();
		center.Activate();
		center.OpenOwner(Plugin::UiActionOwner::Desktop, {});
		struct Restore
		{
			~Restore()
			{
				boundWorkerContext = nullptr;
				Inkeys::Plugin::GlobalUiCenter().CloseOwner(Inkeys::Plugin::UiActionOwner::Desktop);
				ChangeStateModeToSelection();
			}
		} restore;
		const auto act = [&](const char* id, Kind kind = Kind::Click)
		{
			std::optional<Result> result;
			Plugin::UiAction action;
			action.pluginId = "test";
			action.element = id;
			action.kind = kind;
			action.complete = [&](Result value) { result = value; };
			if (center.Submit(Plugin::UiActionOwner::Desktop, std::move(action)) != Result::Ok) return Result::Ended;
			session.RunPluginActions();
			return result.value_or(Result::Ended);
		};
		const auto flags = [&](const char* id) -> std::uint32_t
		{
			for (const auto& element : owner.PluginElements().elements) if (element.id == id) return element.flags;
			return 0;
		};
		const auto enabled = [&](const char* id) { return (flags(id) & Plugin::UiElementEnabled) != 0; };
		const auto visible = [&](const char* id) { return (flags(id) & Plugin::UiElementVisible) != 0; };
		const auto selected = [&](const char* id) { return (flags(id) & Plugin::UiElementSelected) != 0; };
		// 开合类按钮受双击保护，两次之间隔开合并窗口。
		const auto settle = [] { std::this_thread::sleep_for(Inkeys::UI::Bar::BarToggleMergeWindow + std::chrono::milliseconds(20)); };
		auto& bar = owner.barState;
		bar.fold = false;
		owner.CollapseAuxiliaryPanels(true);
		ChangeStateModeToSelection();
		owner.UpdateRendering();

		// 清单：ID 不重复，不含分割线，每个都属于某个列表。
		{
			const auto set = owner.PluginElements();
			std::set<std::string> ids;
			bool valid = true;
			unsigned longPress = 0;
			for (const auto& element : set.elements)
			{
				valid &= ids.insert(element.id).second && !element.list.empty() && element.id.find("Divider") == std::string::npos;
				if (!(element.flags & Plugin::UiElementLongPress)) continue;
				++longPress;
				valid &= element.list == "geometry.regular" || element.list == "geometry.solid" || element.list == "geometry.coordinateFunction";
			}
			check(valid, "element-ids-are-unique-and-classified");
			check(longPress > 0 && !(flags("geometry.regular/line") & Plugin::UiElementLongPress)
				&& (flags("geometry.regular/circle") & Plugin::UiElementLongPress), "only-pinnable-shapes-support-long-press");
			for (const char* id : { "Inkeys.Bar.Main", "Inkeys.Bar.Select", "Inkeys.Bar.Draw", "Inkeys.Bar.Eraser", "Inkeys.Bar.Geometry", "Inkeys.Bar.Clean",
				"more/Close", "draw.colors/Color1", "draw.colors/Custom", "draw.pens/HardPen", "draw.thickness/Fine", "picker/Close", "geometry/Close",
				"geometry.pages/Solid", "geometry.options/Sides3", "geometry.styles/Fill", "geometry.patterns/Dashed", "geometry.thickness/Medium",
				"geometry.palette/Color11", "eraser.sizes/Small", "eraser.actions/Palm", "eraser.sensitivity/High", "recall/Redo", "pager.presentation/Next" })
				check(ids.contains(id), id);
			check((flags("Inkeys.Bar.Draw") & Plugin::UiElementFixed) && (flags("draw.pens/Laser") & Plugin::UiElementFixed), "fixed-buttons-are-marked");
		}

		check(act("nothing/Here") == Result::NotFound, "unknown-button");
		check(act("Inkeys.Bar.Draw", Kind::LongPress) == Result::NotSupported, "main-button-has-no-long-press");
		check(act("pager.presentation/Next", Kind::LongPress) == Result::NotSupported, "pager-has-no-long-press");
		check(act("pager.presentation/Next") == Result::Unavailable, "pager-needs-a-presentation");

		// 工具不符：什么都不变。
		const COLORREF before = GetPenColor();
		check(!enabled("draw.colors/Color3") && act("draw.colors/Color3") == Result::Unavailable && GetPenColor() == before, "wrong-tool-is-refused");
		// 切到笔，不展开面板也能选颜色、笔型与粗细。
		check(act("Inkeys.Bar.Draw") == Result::Ok && GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtPen && !bar.drawAttribute, "draw-selects-the-pen");
		check(selected("Inkeys.Bar.Draw") && enabled("draw.colors/Color3") && !visible("draw.colors/Color3"), "closed-panel-buttons-are-usable");
		check(act("draw.pens/HardPen") == Result::Ok && selected("draw.pens/HardPen") && !selected("draw.pens/SoftPen"), "pen-type");
		check(act("draw.colors/Color3") == Result::Ok
			&& (GetPenColor() & 0xFFFFFF) == (GetPresetColor(BarThemePresetColorEnum::ColorSelect3) & 0xFFFFFF) && selected("draw.colors/Color3"), "pen-color");
		check(act("draw.thickness/Coarse") == Result::Ok && selected("draw.thickness/Coarse") && !selected("draw.thickness/Fine"), "pen-thickness");
		check(act("draw.thickness/Fine") == Result::Ok && selected("draw.thickness/Fine"), "pen-thickness-again");
		check(!bar.drawAttribute && !bar.drawAttributeBar.colorPickerOpen, "panel-stays-closed");
		check(act("draw.colors/Custom") == Result::Unavailable && act("draw.thickness/Adjust") == Result::Unavailable
			&& act("draw.penMenu/Open") == Result::Unavailable && act("draw.pens/Brush") == Result::Unavailable, "sub-panel-entries-need-the-panel");
		// 再点一次当前工具即展开面板，紧接着的一次落在双击保护内。
		settle();
		check(act("Inkeys.Bar.Draw") == Result::Ok && bar.drawAttribute && visible("draw.colors/Color3"), "draw-opens-its-panel");
		check(act("Inkeys.Bar.Draw") == Result::Busy && bar.drawAttribute, "merged-toggle-is-reported-as-busy");
		check(act("draw.colors/Custom") == Result::Ok && bar.drawAttributeBar.colorPickerOpen && visible("picker/Close"), "custom-color-opens-the-picker");
		check(act("picker/Close") == Result::Ok && !bar.drawAttributeBar.colorPickerOpen, "picker-close");
		check(act("draw.penMenu/Open") == Result::Ok && bar.drawAttributeBar.penTypeMenuOpen && act("draw.penMenu/FreeLine") == Result::Ok
			&& !bar.drawAttributeBar.penTypeMenuOpen, "pen-menu");
		check(act("draw.thickness/Adjust") == Result::Ok && bar.drawAttributeBar.thicknessViewMode == ThicknessViewMode::Slider, "thickness-adjust");
		check(act("draw.pens/Laser") == Result::Ok && GetStateModeSnapshot().laserActive && selected("draw.pens/Laser")
			&& bar.drawAttributeBar.thicknessViewMode == ThicknessViewMode::Preview, "laser-pen");
		check(act("draw.pens/Highlighter") == Result::Ok && selected("draw.pens/Highlighter") && !GetStateModeSnapshot().laserActive, "highlighter");
		check(act("draw.pens/SoftPen") == Result::Ok, "soft-pen");

		// 图形。
		check(act("Inkeys.Bar.Geometry") == Result::Ok && GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtShape && !bar.geometryAttribute, "geometry-tool");
		check(act("geometry.solid/cube") == Result::Ok && selected("geometry.solid/cube"), "shape-on-another-page");
		check(act("geometry.regular/circle") == Result::Ok && selected("geometry.regular/circle") && !IsShapeToolPinned(GetStateModeSnapshot()), "shape");
		check(act("geometry.regular/circle", Kind::LongPress) == Result::Ok && IsShapeToolPinned(GetStateModeSnapshot()), "long-press-pins");
		check(act("geometry.regular/circle", Kind::LongPress) == Result::Ok && !IsShapeToolPinned(GetStateModeSnapshot()), "second-long-press-unpins");
		check(act("geometry.regular/line", Kind::LongPress) == Result::NotSupported, "line-has-no-long-press");
		check(act("geometry.regular/angle") == Result::Unavailable, "unimplemented-shape");
		check(act("geometry.options/Sides5") == Result::Unavailable && act("geometry.options/CircleBounds") == Result::Ok
			&& selected("geometry.options/CircleBounds") && act("geometry.options/CircleCenter") == Result::Ok, "options-follow-the-shape");
		check(act("geometry.regular/regularPolygon") == Result::Ok && act("geometry.options/Sides5") == Result::Ok && selected("geometry.options/Sides5"), "polygon-sides");
		check(act("geometry.patterns/Dashed") == Result::Ok && selected("geometry.patterns/Dashed") && act("geometry.patterns/Solid") == Result::Ok, "line-pattern");
		check(act("geometry.thickness/Medium") == Result::Ok && selected("geometry.thickness/Medium"), "shape-thickness");
		check(act("geometry.palette/Color6") == Result::Ok
			&& (GetPenColor() & 0xFFFFFF) == (GetPresetColor(BarThemePresetColorEnum::ColorSelect6) & 0xFFFFFF), "shape-color");
		check(act("geometry/Close") == Result::Unavailable && act("geometry.palette/Open") == Result::Unavailable, "shape-panel-entries-need-the-panel");
		settle();
		check(act("Inkeys.Bar.Geometry") == Result::Ok && bar.geometryAttribute, "geometry-panel");
		check(act("geometry.pages/Solid") == Result::Ok && selected("geometry.pages/Solid") && act("geometry.pages/Regular") == Result::Ok, "geometry-pages");
		check(act("geometry.palette/Open") == Result::Ok && visible("geometry.palette/Color1") && act("geometry.palette/Close") == Result::Ok
			&& !visible("geometry.palette/Color1"), "geometry-palette");
		check(act("geometry/Close") == Result::Ok && !bar.geometryAttribute, "geometry-close");

		// 橡皮。
		check(act("Inkeys.Bar.Eraser") == Result::Ok && GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtEraser && !bar.eraserAttribute, "eraser-tool");
		check(act("eraser.sizes/Large") == Result::Ok && selected("eraser.sizes/Large") && act("eraser.sizes/Small") == Result::Ok
			&& selected("eraser.sizes/Small") && !selected("eraser.sizes/Large"), "eraser-size");
		const bool automatic = selected("eraser.actions/Automatic");
		check(act("eraser.actions/Automatic") == Result::Ok && selected("eraser.actions/Automatic") != automatic, "eraser-automatic");
		const bool palm = selected("eraser.actions/Palm");
		check(act("eraser.actions/Palm") == Result::Ok && selected("eraser.actions/Palm") != palm && act("eraser.actions/Palm") == Result::Ok, "eraser-palm");
		check(act("eraser.sensitivity/High") == Result::Ok && selected("eraser.sensitivity/High") && act("eraser.sensitivity/Medium") == Result::Ok, "eraser-sensitivity");
		check(act("eraser.actions/SensitivityMenu") == Result::Unavailable, "sensitivity-menu-needs-the-panel");
		settle();
		check(act("Inkeys.Bar.Eraser") == Result::Ok && bar.eraserAttribute && act("eraser.actions/SensitivityMenu") == Result::Ok
			&& bar.eraserSensitivityOpen && visible("eraser.sensitivity/High"), "eraser-panel");

		// 收起主栏：按钮不显示，但仍可以点；因场景隐藏的按钮不行。
		check(act("Inkeys.Bar.Main") == Result::Ok && bar.fold && act("Inkeys.Bar.Main") == Result::Busy, "main-button-folds");
		check(!visible("Inkeys.Bar.Draw") && act("Inkeys.Bar.Draw") == Result::Ok && GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtPen && bar.fold, "folded-bar-buttons-work");
		check(!enabled("Inkeys.Bar.EndShow"), "hidden-button-is-not-usable");
		settle();
		check(act("Inkeys.Bar.Main") == Result::Ok && !bar.fold, "main-button-unfolds");

		// 插件的策略禁用对插件自己的点击同样有效。
		{
			auto& policy = Plugin::GlobalPolicyCenter();
			std::uint64_t token = 0;
			(void)policy.Deny("other", "bar.button:Inkeys.Bar.Geometry", L"test", &token);
			owner.UpdateRendering();
			check(act("Inkeys.Bar.Geometry") == Result::Unavailable, "denied-button");
			(void)policy.Revoke(token);
			ChangeStateModeToSelection();
			(void)policy.Deny("other", "annotation.enter", L"test", &token);
			owner.UpdateRendering();
			check(act("Inkeys.Bar.Draw") == Result::Unavailable && act("Inkeys.Bar.Eraser") == Result::Unavailable
				&& GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtSelection, "annotation-denied");
			(void)policy.Revoke(token);
			owner.UpdateRendering();
			check(act("Inkeys.Bar.Draw") == Result::Ok, "denial-revoked");
		}

		// 真实的顶层循环：接触还在时，即使协程已经回到顶层等待，点击也不执行；松手后才执行，一直不松则到期。
		{
			std::optional<Result> result;
			const auto submit = [&](const char* id)
			{
				result.reset();
				Plugin::UiAction action;
				action.pluginId = "test";
				action.element = id;
				action.complete = [&](Result value) { result = value; };
				return center.Submit(Plugin::UiActionOwner::Desktop, std::move(action)) == Result::Ok;
			};
			const auto hold = [&]
			{
				POINT cursor{ -30000, -30000 };
				Pointer::Sample down{ Pointer::Kind::Down, Pointer::Source::Touch, cursor, GetTickCount64(), GetTickCount(), 1, 1, 1 };
				(void)owner.interaction->barPointerSession.Begin(down);
				// 与真实按下一样记住当时的工具与开合，否则会被当成按住期间换了工具而取消。
				owner.interaction->barPointerModeRevision = GetStateModeVersionedSnapshot().revision;
				owner.interaction->barPointerFoldAtDown = owner.barState.fold;
				return BarPointerSessionActive(owner);
			};
			ChangeStateModeToSelection();
			owner.UpdateRendering();
			auto loop = session.Run();
			loop.Start();
			check(!loop.Done() && context.idle && context.continuation, "loop-waits-for-input");
			check(hold() && submit("Inkeys.Bar.Draw"), "contact-held");
			(void)PumpSharedInteraction(context, InteractionClock::now());
			check(!result && context.idle && center.HasActions(Plugin::UiActionOwner::Desktop)
				&& GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtSelection, "click-waits-while-the-bar-is-held");
			FinishBarPointerSession(owner);
			(void)PumpSharedInteraction(context, InteractionClock::now());
			check(result == Result::Ok && GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtPen, "click-runs-after-release");
			check(hold() && submit("Inkeys.Bar.Select"), "contact-held-again");
			(void)PumpSharedInteraction(context, InteractionClock::now() + Plugin::UiActionTimeout * 2);
			check(result == Result::Busy && GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtPen, "click-expires-while-held");
			// 到期与松手在同一轮里处理：消息泵先续接协程、后处理到期，过期的点击仍不能执行。
			check(submit("Inkeys.Bar.Select"), "contact-still-held");
			std::this_thread::sleep_for(Plugin::UiActionTimeout + std::chrono::milliseconds(50));
			FinishBarPointerSession(owner);
			check(ResumeMainInteraction(owner, context, InteractionClock::now()), "release-resumes-before-expiry"); // 不经过消息泵，到期处理还没机会运行
			check(result == Result::Busy && GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtPen, "late-release-does-not-run-an-expired-click");
			context.cancelled = true;
			(void)PumpSharedInteraction(context, InteractionClock::now());
			check(loop.Done(), "loop-ends");
			context.ResetWait();
			ChangeStateModeToSelection();
			owner.UpdateRendering();
		}

		// 业务不受理时如实回报：绘制一侧没有运行，清空命令送不出去。
		{
			owner.SetTestSceneContent(true, false);
			owner.UpdateRendering();
			check(enabled("Inkeys.Bar.Clean") && act("Inkeys.Bar.Clean") == Result::Busy, "refused-clear-is-not-success");
			owner.SetTestSceneContent(false, true); // 只剩激光轨迹：没有墨迹可清
			owner.UpdateRendering();
			check(act("Inkeys.Bar.Clean") != Result::Ok, "clear-without-ink-is-not-success");
			owner.SetTestSceneContent(false, false);
			owner.UpdateRendering();
		}

		// 场景：白板最小化后已提交的工作区是桌面或放映。
		{
			using Inkeys::UI::Bar::ResolvePluginScene;
			const auto scene = [](WorkspaceScene committed, bool minimized) { return WorkspaceSceneSnapshot{ committed, committed, 2, false, minimized, minimized }; };
			check(ResolvePluginScene(scene(WorkspaceScene::Whiteboard, false), false, false) == Plugin::UiSceneState{ Plugin::UiScene::Whiteboard, false, false }, "scene-whiteboard");
			check(ResolvePluginScene(scene(WorkspaceScene::Desktop, true), false, false) == Plugin::UiSceneState{ Plugin::UiScene::Desktop, false, true }, "scene-minimized-to-desktop");
			check(ResolvePluginScene(scene(WorkspaceScene::Presentation, true), true, false) == Plugin::UiSceneState{ Plugin::UiScene::Presentation, false, true }, "scene-minimized-to-presentation");
			check(ResolvePluginScene(scene(WorkspaceScene::Desktop, false), false, true) == Plugin::UiSceneState{ Plugin::UiScene::Desktop, true, false }, "scene-closed");
		}

		// 列一次全部按钮的耗时：有插件使用时最快每 40 毫秒一次，必须远小于一帧。
		{
			const auto begin = InteractionClock::now();
			constexpr int rounds = 200;
			for (int i = 0; i < rounds; ++i) (void)owner.PluginElements();
			const double ms = std::chrono::duration<double, std::milli>(InteractionClock::now() - begin).count() / rounds;
			std::fprintf(stderr, "[PluginUi] listing %zu buttons takes %.3f ms\n", owner.PluginElements().elements.size(), ms);
			check(ms < 4.0, "listing-buttons-is-cheap");
		}

		// 采样：变化只报告对应的类别。
		{
			std::uint32_t seen = 0;
			center.SetChangeListener([&](std::uint32_t changes) { seen |= changes; });
			auto now = InteractionClock::now();
			const auto sample = [&] { seen = 0; for (int i = 0; i < 6; ++i) (void)Inkeys::UI::Bar::SamplePluginUi(owner, nullptr, now += std::chrono::milliseconds(300)); return seen; };
			(void)sample();
			check(center.Snapshot().ready && center.Snapshot().tool.tool == Plugin::UiTool::Selection, "sampled-state");
			check(sample() == 0, "quiet-state-reports-nothing");
			// 选择且没有笔迹时主栏只留少数按钮，橡皮此时隐藏、不能点。
			check(act("Inkeys.Bar.Eraser") == Result::Unavailable && sample() == 0, "button-hidden-by-the-scene");
			check(act("Inkeys.Bar.Draw") == Result::Ok && sample() == (Plugin::UiChangeTool | Plugin::UiChangeElements)
				&& center.Snapshot().tool.tool == Plugin::UiTool::SoftPen && center.Snapshot().tool.widthDip > 0, "tool-change");
			settle();
			(void)act("Inkeys.Bar.Main");
			const auto fold = sample();
			check((fold & Plugin::UiChangeBar) && (fold & Plugin::UiChangeElements) && !(fold & Plugin::UiChangeTool) && center.Snapshot().bar.folded, "fold-change");
			settle();
			(void)act("Inkeys.Bar.Main");
			center.SetChangeListener({});
		}
		// 白板正在使用时，桌面主栏的按钮都不能点。
		{
			Inkeys::Testing::WorkspaceSceneScope scene(WorkspaceScene::Whiteboard);
			check(!scene || (act("Inkeys.Bar.Select") == Result::Unavailable && !enabled("Inkeys.Bar.Main")), "desktop-is-inactive-in-whiteboard");
		}
		return failures;
	}

	// 离屏夹具复用真实 Down/Up 协程与命中快照，不启动窗口或交互线程。
	static bool ReplayDrawAttributeClick(BarUISetClass& owner, short x, short y, BarInteractionMemberAccess access)
	{
		if (boundWorkerContext || !owner.interaction->pendingMainInput.empty() || InteractionWorkerRunning()) return false;
		Inkeys::UI::Bar::MainInteractionHandlerScope mainInput(owner);
		std::atomic<unsigned long long> pulse{0};
		BarInteractionSession session(owner, pulse, access);
		MainInteractionAwaitContext context{ &owner };
		struct Restore
		{
			BarUISetClass& owner;
			std::uint64_t revision = owner.interaction->barPointerModeRevision;
			~Restore()
			{
				boundWorkerContext = nullptr;
				owner.interaction->pendingMainInput.clear();
				owner.interaction->barPointerModeRevision = revision;
				DrainInteractionBusiness(owner); // 保存结束后夹具才可恢复原路径。
			}
		} restore{ owner };
		boundWorkerContext = &context;
		const auto state = GetStateModeVersionedSnapshot();
		owner.interaction->barPointerModeRevision = state.revision;
		session.stateMode = state.state;
		session.msg.category = EM_MOUSE;
		session.msg.message = WM_LBUTTONDOWN;
		session.msg.lbutton = true;
		session.msg.x = x; session.msg.y = y;
		for (const auto stage : {&BarInteractionSession::HandleColorPickerPointerStage,
			&BarInteractionSession::HandleDrawAttributePointerStage})
		{
			auto press = (session.*stage)();
			press.Start();
			if (press.Done())
			{
				if (press.operator co_await().await_resume() == BarInteractionStageResult::PassThrough) continue;
				return false;
			}
			if (!context.continuation) return false;
			SharedInputEnvelope up;
			up.main = session.msg;
			up.main.message = WM_LBUTTONUP;
			up.main.lbutton = false;
			owner.interaction->pendingMainInput.push_back(std::move(up));
			(void)PumpSharedInteraction(context, InteractionClock::now());
			return press.Done() && press.operator co_await().await_resume() == BarInteractionStageResult::Consumed;
		}
		return false;
	}

	static int RunThicknessFineDialProductionTest() noexcept
	{
		const char* stage = "fine-dial-startup-isolation";
		try
		{
			using namespace Inkeys::Drawing::Draw3;
			if (ProductRunning() || Inkeys::Window::GetService().Running()) return 2;
			std::atomic<unsigned long long> clickPulse = 0;
			BarInteractionSession session(::DesktopBarInstance(), clickPulse, {});
			auto& shared = session.barState.drawAttributeBar;
			session.barStyle.dpiZoom = 1.0;
			session.barState.fold = false;
			session.barState.drawAttribute = true;
			shared.thicknessViewMode = ThicknessViewMode::FineDial;
			const auto require = [](bool passed, const char* check, std::source_location where = std::source_location::current())
			{
				(void)Inkeys::Testing::Record(passed, check, where);
				if (!passed) throw check;
			};
			const auto bridgeRevision = [&]
			{
				return ProductHost().ProductBridge().Snapshot().revision;
			};
			ChangeStateModeToPenTool(PenToolSelectionEnum::SoftPen);
			require(SetPenWidth(7.0f, false), "fine-dial-seed-width");
			const auto range = GetBarThicknessSliderRange(PenModeSelectEnum::IdtPenSoftPen, 1.0);
			require(range.supported && range.min <= 7 && range.max >= 14, "fine-dial-real-range");
			const auto begin = [&](double candidate)
			{
				session.BeginThicknessFineDialDrag(candidate, 100.0, 4.0, range,
					StateModeTransitionRevision());
				require(shared.thicknessFineDialCandidateActive &&
					shared.thicknessSliderCandidateWidth == candidate, "fine-dial-candidate-published");
			};
			const auto cleared = [&]
			{
				return session.thicknessFineDialModeRevision == 0 &&
					session.thicknessFineDialPhase == ThicknessFineDialPhase::Idle &&
					!shared.thicknessFineDialCandidateActive &&
					!shared.thicknessFineDialDragging && !shared.thicknessFineDialPhysicsActive &&
					shared.thicknessSliderCandidateWidth == 0.0f;
			};

			stage = "width-dip-ui-contract";
			using namespace Inkeys::Business::PenWidth;
			auto widthSnapshot = GetStateModeSnapshot();
			widthSnapshot.penWidthContext = { 42, 0, 264.0, 2560, 1440 };
			widthSnapshot.Pen.Brush1.widthSelection = { Source::Preset, Preset::Medium, 3.0 };
			const auto metrics = GetPenWidthMetrics(widthSnapshot);
			require(abs(metrics.idealCanvasWidthPx - 1.9 * 2.75) < 0.000001,
				"bar-production-1440p-quantized-to-tenth-dip");
			require(abs(GetBarCurrentPenThicknessVisualWidth(1.0, widthSnapshot)
				- GetBarCurrentPenThicknessVisualWidth(3.0, widthSnapshot)) < 0.000001,
				"bar-custom-layout-zoom-does-not-affect-ink");
			require(IsBarThicknessPresetSelected(PenModeSelectEnum::IdtPenSoftPen, 1, 3.0,
				widthSnapshot) && !IsBarThicknessPresetSelected(PenModeSelectEnum::IdtPenSoftPen,
				0, 3.0, widthSnapshot), "bar-preset-identity");
			auto overflowSnapshot = widthSnapshot;
			overflowSnapshot.penWidthContext = { 43, 1, 192.0, 1920, 1080 };
			overflowSnapshot.Pen.Brush1.widthSelection = { Source::ExplicitDip, Preset::Medium, 30.0 };
			require(GetBarCurrentPenThicknessVisualWidth(1.0, overflowSnapshot) == 60.0
				&& GetBarCurrentPenThicknessVisualWidth(3.0, overflowSnapshot) > 50.0,
				"bar-preview-overflow-compares-canvas-pixels");
			widthSnapshot.penWidthContext.pixelWidth = 320;
			widthSnapshot.penWidthContext.pixelHeight = 180;
			require(RoundPositiveCanvasPx(GetBarThicknessPresetPx(PenModeSelectEnum::IdtPenSoftPen,
				0, 1.0, widthSnapshot)) == RoundPositiveCanvasPx(GetBarThicknessPresetPx(
				PenModeSelectEnum::IdtPenSoftPen, 1, 1.0, widthSnapshot)), "bar-identity-collision-fixture");
			require(IsBarThicknessPresetSelected(PenModeSelectEnum::IdtPenSoftPen, 1, 1.0,
				widthSnapshot) && !IsBarThicknessPresetSelected(PenModeSelectEnum::IdtPenSoftPen,
				0, 1.0, widthSnapshot), "bar-identity-survives-pixel-collision");
			widthSnapshot.Pen.Brush1.widthSelection = { Source::ExplicitDip, Preset::Medium, 0.2 };
			const auto expandedRange = GetBarThicknessSliderRange(PenModeSelectEnum::IdtPenSoftPen,
				3.0, widthSnapshot);
			require(expandedRange.min <= 0.2 && expandedRange.max >= 30.0,
				"bar-slider-preserves-valid-sub-dip");
			widthSnapshot.Pen.Highlighter1.widthSelection = { Source::ExplicitDip, Preset::Medium, 200.0 };
			widthSnapshot.Pen.ModeSelect = PenModeSelectEnum::IdtPenHighlighter1;
			const auto highlighterRange = GetBarThicknessSliderRange(PenModeSelectEnum::IdtPenHighlighter1,
				1.0, widthSnapshot);
			require(highlighterRange.min <= 16.0 && highlighterRange.max >= 200.0,
				"bar-slider-new-thin-and-old-custom-available");
			require(SetPenWidthPresetIfRevision(1, StateModeTransitionRevision(), false),
				"bar-select-preset-through-production-setter");
			const auto beforeNoOp = bridgeRevision();
			const auto beforeNoOpSelection = GetPenWidthSelection(GetStateModeSnapshot());
			session.BeginThicknessFineDialDrag(GetPenWidthMetrics(GetStateModeSnapshot()).resolvedWidthDip,
				100.0, 4.0, range, StateModeTransitionRevision());
			session.CommitThicknessFineDialSelection();
			require(bridgeRevision() == beforeNoOp && GetPenWidthSelection(GetStateModeSnapshot()).source
				== beforeNoOpSelection.source, "fine-dial-open-commit-preserves-preset");
			require(SetPenWidth(1.939393939393939, false), "fine-dial-fractional-origin");
			const auto fractionalWidth = GetPenWidthMetrics(GetStateModeSnapshot()).resolvedWidthDip;
			session.BeginThicknessFineDialDrag(fractionalWidth, 100.0, 4.0, range,
				StateModeTransitionRevision());
			require(abs(static_cast<double>(shared.thicknessSliderCandidateWidth) - fractionalWidth)
				< 0.000001, "fine-dial-entry-keeps-origin-fraction");
			session.thicknessFineDialRawValue = fractionalWidth + 0.06;
			require(abs(session.PublishThicknessFineDialCandidate() - (fractionalWidth + 0.1))
				< 0.000001, "fine-dial-positive-half-step");
			session.thicknessFineDialRawValue = fractionalWidth - 0.06;
			// 该真实量程下限为 1 DIP；负向半步不得越过端点。
			require(abs(session.PublishThicknessFineDialCandidate() - (std::max)(range.min, fractionalWidth - 0.1))
				< 0.000001, "fine-dial-negative-half-step-boundary-clamp");
			session.CancelThicknessFineDialSelection();
			const double interiorOrigin = fractionalWidth + 2.0;
			session.BeginThicknessFineDialDrag(interiorOrigin, 100.0, 4.0, range,
				StateModeTransitionRevision());
			session.thicknessFineDialRawValue = interiorOrigin - 0.06;
			require(abs(session.PublishThicknessFineDialCandidate() - (interiorOrigin - 0.1))
				< 0.000001, "fine-dial-negative-half-step-preserves-interior-fraction");
			session.thicknessFineDialRawValue = interiorOrigin + 0.06;
			require(abs(session.PublishThicknessFineDialCandidate() - (interiorOrigin + 0.1))
				< 0.000001, "fine-dial-interior-half-step-symmetry");
			session.CancelThicknessFineDialSelection();
			session.CommitThicknessFineDialSelection();
			require(abs(GetPenWidthMetrics(GetStateModeSnapshot()).resolvedWidthDip - fractionalWidth)
				< 0.000001, "fine-dial-cancel-preserves-fractional-origin");
			session.BeginThicknessFineDialDrag(fractionalWidth, 100.0, 4.0, range,
				StateModeTransitionRevision());
			session.thicknessFineDialRawValue = fractionalWidth + 1.0;
			session.PublishThicknessFineDialCandidate();
			const auto committedRevision = session.CommitThicknessFineDialSelection(false);
			require(committedRevision == StateModeTransitionRevision()
				&& GetPenWidthSelection(GetStateModeSnapshot()).source == Source::ExplicitDip
				&& abs(GetPenWidthMetrics(GetStateModeSnapshot()).resolvedWidthDip
					- (fractionalWidth + 1.0)) < 0.000001,
				"fine-dial-real-commit-keeps-fractional-origin");
			const double sliderAdjustedWidth = fractionalWidth + 2.2;
			session.BeginThicknessFineDialDrag(sliderAdjustedWidth, 100.0, 4.0, range,
				StateModeTransitionRevision(), true);
			session.CommitThicknessFineDialSelection(false);
			require(abs(GetPenWidthMetrics(GetStateModeSnapshot()).resolvedWidthDip - sliderAdjustedWidth)
				< 0.000001, "slider-to-fine-dial-retains-real-slider-adjustment");
			widthSnapshot.StateModeSelect = StateModeSelectEnum::IdtShape;
			widthSnapshot.Shape.ModeSelect = ShapeModeSelectEnum::IdtShapeRectangle1;
			widthSnapshot.Pen.Brush1.widthSelection = { Source::Preset, Preset::Thick, 3.0 };
			require(IsBarThicknessPresetSelected(PenModeSelectEnum::IdtPenSoftPen, 2, 1.0,
				widthSnapshot) && !IsBarThicknessPresetSelected(PenModeSelectEnum::IdtPenSoftPen,
				1, 1.0, widthSnapshot), "bar-shape-selected-uses-shape-slot");
			require(SetPenWidth(7.0f, false), "fine-dial-restore-existing-fixture");

			stage = "explicit-width-matches-preset-highlight";
			const auto originalContext = GetPenWidthContext();
			const int originalPaintDevice = Inkeys::config.Drawing.PaintDevice;
			const auto selectedOnly = [&](const StateModeClass& snapshot, int expected)
			{
				for (size_t index = 0; index < 3; ++index)
					require(IsBarThicknessPresetSelected(PenModeSelectEnum::IdtPenSoftPen,
						index, 4.0, snapshot) == (static_cast<int>(index) == expected),
						"bar-only-matching-preset-highlighted");
			};
			const Context highlightContexts[] = {
				{ 50, 1, 96.0, 1920, 1080 }, { 51, 1, 264.0, 2560, 1440 },
				{ 52, 0, 96.0, 1920, 1080 }, { 53, 0, 264.0, 2560, 1440 },
				{ 54, 0, 264.0, 320, 180 }
			};
			for (const auto& context : highlightContexts)
			{
				Inkeys::config.Drawing.PaintDevice = context.paintDevice;
				ApplyPenWidthContext(context);
				for (const auto tool : { PenToolSelectionEnum::SoftPen, PenToolSelectionEnum::HardPen,
					PenToolSelectionEnum::Highlighter, PenToolSelectionEnum::Laser })
				{
					ChangeStateModeToPenTool(tool);
					for (size_t index = 0; index < 3; ++index)
					{
						const auto snapshot = GetStateModeSnapshot();
						const double targetDip = tool == PenToolSelectionEnum::Laser
							? GetBarLaserThicknessPresetDip(index, snapshot)
							: GetBarThicknessPresetMetrics(snapshot.Pen.ModeSelect, index, snapshot).resolvedWidthDip;
						// 偏移 1.3 DIP：量化到 0.1 后不会恰好落在相邻预设上（如大屏 1.9 + 1.0 = 2.9 即粗档）。
						require(SetPenWidth(targetDip + 1.3, false), "bar-seed-nonpreset-width");
						selectedOnly(GetStateModeSnapshot(), -1);
						if (tool == PenToolSelectionEnum::Laser)
							require(SetPenWidthIfRevision(targetDip, StateModeTransitionRevision(), false),
								"bar-laser-explicit-width-commit");
						else
						{
							const auto dialRange = GetBarThicknessSliderRange(snapshot.Pen.ModeSelect, 1.0, snapshot);
							session.BeginThicknessFineDialDrag(targetDip + 1.3, 100.0, 4.0,
								dialRange, StateModeTransitionRevision());
							session.thicknessFineDialRawValue = targetDip;
							session.PublishThicknessFineDialCandidate();
							require(session.CommitThicknessFineDialSelection(false) == StateModeTransitionRevision(),
								"bar-real-fine-dial-release-matches-preset");
						}
						const auto committed = GetStateModeVersionedSnapshot();
						const auto committedBridge = bridgeRevision();
						selectedOnly(committed.state, static_cast<int>(index));
						require(GetPenWidthSelection(committed.state).source == Source::ExplicitDip
							&& StateModeTransitionRevision() == committed.revision && bridgeRevision() == committedBridge,
							"bar-highlight-does-not-rewrite-explicit-source-or-state");
					}
				}

				stage = "shape-presets-use-shared-brush-policy";
				ChangeStateModeToPenTool(PenToolSelectionEnum::SoftPen);
				require(SetPenWidth(9.25, false), "bar-shape-independent-brush-seed");
				const auto brushSnapshot = GetStateModeSnapshot();
				ChangeStateModeToShape();
				for (const auto shape : { ShapeModeSelectEnum::IdtShapeStraightLine1,
					ShapeModeSelectEnum::IdtShapeDashedLine1, ShapeModeSelectEnum::IdtShapeRectangle1 })
				{
					SetShapeModeSelect(shape);
					const auto beforeShape = GetStateModeSnapshot();
					const auto otherSelection = shape == ShapeModeSelectEnum::IdtShapeRectangle1
						? beforeShape.Shape.StraightLine1.widthSelection : beforeShape.Shape.Rectangle1.widthSelection;
					for (size_t index = 0; index < 3; ++index)
					{
						const auto brushPreset = GetBarThicknessPresetMetrics(PenModeSelectEnum::IdtPenSoftPen,
							index, brushSnapshot);
						require(SetPenWidthPresetIfRevision(static_cast<int>(index), StateModeTransitionRevision(), false),
							"bar-shape-real-preset-button-setter");
						const auto presetSnapshot = GetStateModeSnapshot();
						const auto shapeMetrics = GetPenWidthMetrics(presetSnapshot);
						require(shapeMetrics.resolvedWidthDip == brushPreset.resolvedWidthDip
							&& shapeMetrics.appliedCanvasWidthPx == brushPreset.appliedCanvasWidthPx
							&& GetBarThicknessPresetMetrics(PenModeSelectEnum::IdtPenSoftPen,
								index, presetSnapshot).resolvedWidthDip == brushPreset.resolvedWidthDip,
							"bar-shape-click-readout-and-ink-use-brush-preset");
						selectedOnly(presetSnapshot, static_cast<int>(index));
						require(SetPenWidth(brushPreset.resolvedWidthDip + 0.375, false)
							&& SetPenWidthIfRevision(brushPreset.resolvedWidthDip, StateModeTransitionRevision(), false),
							"bar-shape-explicit-release-commit");
						const auto explicitSnapshot = GetStateModeSnapshot();
						selectedOnly(explicitSnapshot, static_cast<int>(index));
						const auto untouched = shape == ShapeModeSelectEnum::IdtShapeRectangle1
							? explicitSnapshot.Shape.StraightLine1.widthSelection : explicitSnapshot.Shape.Rectangle1.widthSelection;
						require(GetPenWidthSelection(explicitSnapshot).source == Source::ExplicitDip
							&& explicitSnapshot.Pen.Brush1.widthSelection.explicitDip == brushPreset.resolvedWidthDip
							&& untouched.source == Source::ExplicitDip && untouched.explicitDip == brushPreset.resolvedWidthDip,
							"bar-shape-highlight-shares-brush-and-all-shapes");
					}
				}
			}

			stage = "preset-highlight-precision-and-invalid-inputs";
			ChangeStateModeToPenTool(PenToolSelectionEnum::SoftPen);
			auto matching = GetStateModeSnapshot();
			matching.penWidthContext = highlightContexts[0];
			matching.Pen.Brush1.widthSelection = { Source::ExplicitDip, Preset::Medium, 3.0 };
			selectedOnly(matching, 1);
			matching.Pen.Brush1.widthSelection.explicitDip = std::nextafter(3.0, 4.0);
			selectedOnly(matching, 1);
			for (int step = 0; step < 16; ++step)
				matching.Pen.Brush1.widthSelection.explicitDip = std::nextafter(
					matching.Pen.Brush1.widthSelection.explicitDip, 4.0);
			selectedOnly(matching, -1);
			matching.Pen.Brush1.widthSelection.explicitDip = static_cast<double>(std::nextafter(3.0f, 4.0f));
			selectedOnly(matching, -1);
			matching.Pen.Brush1.widthSelection.explicitDip = 3.1;
			require(Inkeys::UI::Bar::Detail::FormatWidthDipNumber(3.1)
				== Inkeys::UI::Bar::Detail::FormatWidthDipNumber(3.0),
				"bar-same-rounded-text-fixture");
			selectedOnly(matching, -1);
			matching.penWidthContext = highlightContexts[4];
			matching.Pen.Brush1.widthSelection.explicitDip = GetBarThicknessPresetMetrics(
				PenModeSelectEnum::IdtPenSoftPen, 1, matching).resolvedWidthDip;
			selectedOnly(matching, 1);
			matching.Pen.Brush1.widthSelection = { Source::Preset, Preset::Thick,
				matching.Pen.Brush1.widthSelection.explicitDip };
			selectedOnly(matching, 2);
			// 用真实策略触发异常全幅尺寸的同值回退，显式值只选首档，身份仍优先。
			matching.penWidthContext = { 56, 0, 96.0,
				(std::numeric_limits<int>::max)(), (std::numeric_limits<int>::max)() };
			for (const auto mode : { PenModeSelectEnum::IdtPenSoftPen, PenModeSelectEnum::IdtPenHighlighter1 })
			{
				matching.Pen.ModeSelect = mode;
				const double fallbackDip = GetBarThicknessPresetMetrics(mode, 0, matching).resolvedWidthDip;
				require(GetBarThicknessPresetMetrics(mode, 1, matching).resolvedWidthDip == fallbackDip
					&& GetBarThicknessPresetMetrics(mode, 2, matching).resolvedWidthDip == fallbackDip,
					"bar-duplicate-fallback-dip-fixture");
				auto& selection = mode == PenModeSelectEnum::IdtPenHighlighter1
					? matching.Pen.Highlighter1.widthSelection : matching.Pen.Brush1.widthSelection;
				selection = { Source::ExplicitDip, Preset::Thick, fallbackDip };
				selectedOnly(matching, 0);
				require(selection.source == Source::ExplicitDip && selection.explicitDip == fallbackDip,
					"bar-fallback-highlight-preserves-explicit-dip");
				selection = { Source::Preset, Preset::Thick, fallbackDip };
				selectedOnly(matching, 2);
			}
			matching.Pen.ModeSelect = PenModeSelectEnum::IdtPenSoftPen;
			matching.penWidthContext = { 55, 0, 1536.0, 1, 1 };
			matching.Pen.Brush1.widthSelection = { Source::ExplicitDip, Preset::Thin,
				GetBarThicknessPresetMetrics(PenModeSelectEnum::IdtPenSoftPen, 0, matching).resolvedWidthDip };
			selectedOnly(matching, 0);
			for (int step = 0; step < 64; ++step)
				matching.Pen.Brush1.widthSelection.explicitDip = std::nextafter(
					matching.Pen.Brush1.widthSelection.explicitDip, 1.0);
			selectedOnly(matching, -1); // 小于 1 DIP 时也不能添加绝对容差吸附。
			for (const double invalid : { 0.0, -1.0, MaximumDip + 1.0,
				std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity() })
			{
				matching.Pen.Brush1.widthSelection.explicitDip = invalid;
				selectedOnly(matching, -1);
			}
			matching.Pen.Brush1.widthSelection = { static_cast<Source>(99), Preset::Medium, 3.0 };
			selectedOnly(matching, -1);
			matching.Pen.Brush1.widthSelection = { Source::Preset, static_cast<Preset>(99), 3.0 };
			selectedOnly(matching, -1);
			require(!IsBarThicknessPresetSelected(PenModeSelectEnum::IdtPenSoftPen, 3, 1.0, matching),
				"bar-invalid-preset-index-not-selected");

			stage = "explicit-highlight-cancel-stale-and-display-change";
			Inkeys::config.Drawing.PaintDevice = 1;
			ApplyPenWidthContext(highlightContexts[0]);
			require(SetPenWidth(7.0, false), "bar-cancel-nonpreset-seed");
			begin(7.0);
			session.thicknessFineDialRawValue = 6.0;
			session.PublishThicknessFineDialCandidate();
			session.CancelThicknessFineDialSelection();
			session.CommitThicknessFineDialSelection(false);
			require(GetPenWidthMetrics(GetStateModeSnapshot()).resolvedWidthDip == 7.0,
				"bar-cancel-does-not-commit-matching-candidate");
			selectedOnly(GetStateModeSnapshot(), -1);
			begin(7.0);
			session.thicknessFineDialRawValue = 6.0;
			session.PublishThicknessFineDialCandidate();
			ChangeStateModeToPenTool(PenToolSelectionEnum::HardPen);
			session.CommitThicknessFineDialSelection(false);
			selectedOnly(GetStateModeSnapshot(), -1);
			require(SetPenWidth(3.0, false), "bar-display-explicit-matching-seed");
			selectedOnly(GetStateModeSnapshot(), 1);
			Inkeys::config.Drawing.PaintDevice = 0;
			ApplyPenWidthContext(highlightContexts[3]);
			const auto afterDisplay = GetStateModeSnapshot();
			require(GetPenWidthSelection(afterDisplay).source == Source::ExplicitDip
				&& GetPenWidthMetrics(afterDisplay).resolvedWidthDip == 3.0,
				"bar-display-change-keeps-explicit-dip");
			selectedOnly(afterDisplay, -1);
			Inkeys::config.Drawing.PaintDevice = originalPaintDevice;
			ApplyPenWidthContext(originalContext);
			ChangeStateModeToPenTool(PenToolSelectionEnum::SoftPen);
			require(SetPenWidth(7.0, false), "bar-highlight-restore-existing-fixture");

			stage = "touch-preview-candidate-same-frame";
			for (const auto tool : { PenToolSelectionEnum::SoftPen, PenToolSelectionEnum::HardPen,
				PenToolSelectionEnum::Highlighter, PenToolSelectionEnum::Laser })
			{
				ChangeStateModeToPenTool(tool);
				require(SetPenWidth(7.0, false), "touch-preview-seed-width");
				const auto beforeTouch = GetStateModeVersionedSnapshot();
				const auto beforeTouchBridge = bridgeRevision();
				const auto touchRange = GetBarThicknessSliderRange(
					beforeTouch.state.Pen.ModeSelect, 1.0, beforeTouch.state);
				// 激光不开放滑轨；仍验证其已有候选预览共用同一单次转换与芯宽规则。
				const BarThicknessSliderRange candidateRange = touchRange.supported
					? touchRange : BarThicknessSliderRange{ 1.0, 30.0, true };
				shared.thicknessSliderCandidateWidth = 7.0;
				shared.thicknessPreviewDragging = true;
				require(session.PublishThicknessSliderCandidate(12.26, candidateRange, true)
					&& shared.thicknessSliderCandidateWidth == 12.3,
					"touch-preview-real-session-publishes-candidate");
				auto previewSnapshot = beforeTouch.state;
				previewSnapshot.penWidthContext = { 44, 1, 144.0, 1920, 1080 };
				UiValueClass core{ 7.0 }, outer{ 7.0 };
				for (const double candidate : { 12.3, 11.7 })
				{
					// 传入非网格值，验证滑块候选本身已吸附到 0.1 DIP。
					session.PublishThicknessSliderCandidate(candidate + 0.04, candidateRange, true);
					require(shared.thicknessSliderCandidateWidth == candidate,
						"touch-preview-candidate-snaps-to-tenth-dip");
					const auto live = GetBarThicknessPreviewMetrics(previewSnapshot,
						shared.thicknessPreviewDragging, shared.thicknessSliderCandidateWidth);
					const double expectedPx = candidate * 1.5; // 候选已在 0.1 DIP 网格上，144 DPI 只乘一次缩放。
					UpdateBarThicknessPreviewWidth(core,
						previewSnapshot.laserActive ? live.appliedCanvasWidthPx / 3.0
							: live.appliedCanvasWidthPx, shared.thicknessPreviewDragging, 0.2);
					UpdateBarThicknessPreviewWidth(outer, live.appliedCanvasWidthPx,
						shared.thicknessPreviewDragging, 0.2);
					require(live.resolvedWidthDip == candidate && outer.val == expectedPx
						&& core.val == (previewSnapshot.laserActive ? expectedPx / 3.0 : expectedPx)
						&& core.IsSame() && outer.IsSame(),
						"touch-preview-pixels-use-current-candidate-without-animation-tick");
					require(GetPenWidthMetrics(GetStateModeSnapshot()).resolvedWidthDip == 7.0
						&& StateModeTransitionRevision() == beforeTouch.revision
						&& bridgeRevision() == beforeTouchBridge,
						"touch-preview-candidate-does-not-write-business-or-bridge");
				}
				shared.thicknessSliderHoldLocked = true;
				require(!session.PublishThicknessSliderCandidate(20.0, candidateRange, true)
					&& shared.thicknessSliderCandidateWidth == 11.7,
					"touch-preview-hold-lock-preserves-candidate");
				session.barUISet.CollapseAuxiliaryPanels(true);
				session.barState.drawAttribute = true;
				require(!shared.thicknessPreviewDragging && shared.thicknessSliderCandidateWidth == 0.0
					&& GetPenWidthMetrics(GetStateModeSnapshot()).resolvedWidthDip == 7.0
					&& bridgeRevision() == beforeTouchBridge,
					"touch-preview-public-panel-close-cancels-without-commit");
				const auto cancelled = GetBarThicknessPreviewMetrics(beforeTouch.state,
					shared.thicknessPreviewDragging, shared.thicknessSliderCandidateWidth);
				require(cancelled.resolvedWidthDip == 7.0,
					"touch-preview-cancel-restores-authoritative-width");
				UpdateBarThicknessPreviewWidth(outer, cancelled.appliedCanvasWidthPx, false, 0.2);
				require(outer.tar == cancelled.appliedCanvasWidthPx && !outer.IsSame(),
					"touch-preview-non-interaction-keeps-transition-animation");
				require(SetPenWidthIfRevision(11.7, beforeTouch.revision, false),
					"touch-preview-release-uses-existing-revision-commit");
				require(GetPenWidthMetrics(GetStateModeSnapshot()).resolvedWidthDip == 11.7
					&& !SetPenWidthIfRevision(12.3, beforeTouch.revision, false),
					"touch-preview-commit-keeps-fraction-and-rejects-stale-revision");
			}
			ChangeStateModeToPenTool(PenToolSelectionEnum::SoftPen);
			require(SetPenWidth(7.0, false), "touch-preview-restore-existing-fixture");
			shared.thicknessViewMode = ThicknessViewMode::FineDial;

			stage = "fine-dial-stale-physics";
			begin(9.0);
			session.EndThicknessFineDialDrag(false);
			require(shared.thicknessFineDialPhysicsActive, "fine-dial-physics-started");
			ChangeStateModeToPenTool(PenToolSelectionEnum::HardPen);
			const auto afterSwitch = bridgeRevision();
			session.AdvanceThicknessFineDialPhysics();
			require(cleared() && GetPenWidth() == 7.0f && bridgeRevision() == afterSwitch,
				"fine-dial-old-physics-cancelled-without-write");

			stage = "fine-dial-cross-generation-begin";
			begin(14.0);
			// 用真实采样环进入惯性，固定输入时间戳避免为交错验证增加等待。
			session.ResetThicknessFineDialSamples();
			session.AddThicknessFineDialSample(100.0, session.thicknessFineDialGrabTick);
			session.AddThicknessFineDialSample(84.0, session.thicknessFineDialGrabTick + 16);
			session.EndThicknessFineDialDrag(false);
			require(session.thicknessFineDialPhase == ThicknessFineDialPhase::Inertia &&
				session.thicknessFineDialVelocity != 0.0, "fine-dial-old-inertia-established");
			ChangeStateModeToPenTool(PenToolSelectionEnum::SoftPen);
			const auto newRevision = StateModeTransitionRevision();
			begin(7.0);
			require(session.thicknessFineDialModeRevision == newRevision &&
				session.thicknessFineDialResidualVelocity == 0.0 &&
				session.thicknessFineDialRawValue == 7.0 &&
				shared.thicknessFineDialVisualWidth == 7.0f,
				"fine-dial-new-generation-does-not-inherit-old-candidate");

			stage = "fine-dial-cancel-then-commit";
			session.CancelThicknessFineDialSelection();
			begin(11.0);
			session.CancelThicknessFineDialSelection();
			require(cleared(), "fine-dial-cancel-clears-before-no-save-commit");
			const auto beforeCancelledCommit = bridgeRevision();
			// 只走取消/失效提交，不能在未初始化配置路径执行成功提交的 SetMemory。
			session.CommitThicknessFineDialSelection();
			require(cleared() && GetPenWidth() == 7.0f && bridgeRevision() == beforeCancelledCommit,
				"fine-dial-cancelled-commit-no-write");

			stage = "fine-dial-stale-commit";
			begin(12.0);
			ChangeStateModeToPenTool(PenToolSelectionEnum::Highlighter);
			const auto highlighterWidth = GetPenWidth();
			const auto beforeStaleCommit = bridgeRevision();
			session.CommitThicknessFineDialSelection();
			require(cleared() && GetPenWidth() == highlighterWidth && bridgeRevision() == beforeStaleCommit,
				"fine-dial-stale-commit-no-write");
			require(!ProductRunning() && !Inkeys::Window::GetService().Running(), "fine-dial-stays-isolated");
			std::fputs("[StateModeProduction] PASS: FineDial stale physics, cross-generation inertia, cancel and stale commit\n", stderr);
			return 0;
		}
		catch (const char* check)
		{
			std::fprintf(stderr, "[StateModeProduction] FAIL: stage=%s check=%s\n", stage, check);
		}
		catch (...)
		{
			std::fprintf(stderr, "[StateModeProduction] FAIL: stage=%s exception\n", stage);
		}
		return 1;
	}

private:
	std::shared_ptr<BarButtonClass> RetainButton(BarButtonClass* button)
	{
		if (!button) return {};
		for (const auto& candidate : barButtonSet.buttonList.Snapshot())
			if (candidate.get() == button) return candidate;
		const auto more = barButtonSet.GetMoreButtonSnapshot();
		for (const auto& candidate : more.explicitMore) if (candidate.get() == button) return candidate;
		for (const auto& candidate : more.forcedOverflow) if (candidate.get() == button) return candidate;
		return {};
	}
	bool HitPresentedButton(const BarButtonClass& button, const ExMessage& message)
	{
		if (const auto* context = CurrentWorkerContext(barUISet); context && context->currentHitFrozen)
			return context->currentButtonHit.get() == &button;
		if (barUISet.barButtonSet.LayoutHitSuspended()) return false;
		const double zoom = (std::max)(0.000001, barUISet.BottomDockPresentedSnapshot().zoom);
		return barUISet.HitTestPresentedButton(button, message.x / zoom, message.y / zoom);
	}
	// 按下时的布局代次：冻结命中取入队时的值，未冻结路径取当前值。
	std::uint64_t PressLayoutGeneration() const
	{
		if (const auto* context = CurrentWorkerContext(barUISet); context && context->currentHitFrozen)
			return context->currentLayoutGeneration;
		return barUISet.barButtonSet.LayoutGeneration();
	}
	// 悬停/按压只写请求，渲染当前树的线程在帧首对账；桌面写后唤醒（等价于原反馈 drain 后的 Request）。
	// 每次写都经 WriteHoverPressRequest 在请求锁内完成，渲染侧一次读出的请求是写入序列的前缀。
	void RequestFeedbackFrame()
	{
		if (!barUISet.interaction->routed.load()) Inkeys::UI::RenderPipeline::Request(Inkeys::UI::RenderPipeline::Client::Bar);
	}
	void SetButtonPressed(const shared_ptr<BarButtonClass>& retained, bool pressed)
	{
		if (!retained) return;
		barUISet.WriteHoverPressRequest([&] { retained->hoverPressRequest.Press(pressed); });
		RequestFeedbackFrame();
	}
	void StartMainBarButtonHover(BarButtonClass* button)
	{
		auto retained = RetainButton(button);
		if (!retained) return;
		barUISet.WriteHoverPressRequest([&] { retained->hoverPressRequest.Enter(); });
		RequestFeedbackFrame();
	}
	void StopMainBarButtonHover(BarButtonClass* button, bool immediate, bool preserveVisual = false)
	{
		auto retained = button == hoveredMainBarButton.get() ? hoveredMainBarButton : RetainButton(button);
		if (!retained) return;
		barUISet.WriteHoverPressRequest([&] { retained->hoverPressRequest.Leave(ToHoverLeave(immediate, preserveVisual)); });
		RequestFeedbackFrame();
	}
	// 原 SetButtonPressed(true) + StopMainBarButtonHover(悬停, 立即, 保留视觉)。
	// 按下的就是当前悬停按钮时一次写入离开与按下，渲染侧不会读到“已离开未按下”的中间态。
	void PressMainBarButtonContinuingHover(const shared_ptr<BarButtonClass>& retained)
	{
		if (retained && retained == hoveredMainBarButton)
		{
			barUISet.WriteHoverPressRequest([&]
				{ retained->hoverPressRequest.LeaveAndPress(Inkeys::UI::UI3::HoverLeave::PressContinue, true); });
			RequestFeedbackFrame();
			return;
		}
		SetButtonPressed(retained, true);
		StopMainBarButtonHover(hoveredMainBarButton.get(), true, true);
	}
	static Inkeys::UI::UI3::HoverLeave ToHoverLeave(bool immediate, bool preserveVisual) noexcept
	{
		using Inkeys::UI::UI3::HoverLeave;
		return !immediate ? HoverLeave::Fade : preserveVisual ? HoverLeave::PressContinue : HoverLeave::Immediate;
	}

	void StartIndependentHover(IndependentHoverTargetEnum target)
		{
			if (target == IndependentHoverTargetEnum::None) return;
			auto& request = barUISet.independentHoverRequests[static_cast<size_t>(target)];
			barUISet.WriteHoverPressRequest([&] { request.Enter(); });
			RequestFeedbackFrame();
		}

	void StopIndependentHover(IndependentHoverTargetEnum target, bool immediate,
		bool preserveVisual = false)
		{
			if (target == IndependentHoverTargetEnum::None) return;
			// 与主栏一致：移出快速退出，按下时从当前悬停视觉连续衔接。
			auto& request = barUISet.independentHoverRequests[static_cast<size_t>(target)];
			barUISet.WriteHoverPressRequest([&] { request.Leave(ToHoverLeave(immediate, preserveVisual)); });
			RequestFeedbackFrame();
		}

	void SuppressHoverUntilPointerMove()
		{
			POINT point{};
			if (ReadBarPointerPosition(&point))
			{
				hoverSuppressionScreenPoint = point;
				suppressHoverUntilPointerMove = true;
			}
		}

	bool ThicknessSliderAvailable()
		{
			return stateMode.StateModeSelect
				== StateModeSelectEnum::IdtPen
				&& !stateMode.laserActive
				&& barState.drawAttribute && !barState.fold
				&& GetBarThicknessSliderRange(
					stateMode.Pen.ModeSelect,
					barStyle.dpiZoom, stateMode).supported;
		};
	void ResetThicknessFineDialSamples()
		{
			thicknessFineDialSampleCount = 0;
			thicknessFineDialSamples = {};
		}

	void AddThicknessFineDialSample(double screenX, ULONGLONG tick)
		{
			if (thicknessFineDialSampleCount
				< thicknessFineDialSamples.size())
			{
				thicknessFineDialSamples[thicknessFineDialSampleCount++] =
					{ screenX, tick };
				return;
			}
			for (size_t index = 1;
				index < thicknessFineDialSamples.size(); ++index)
				thicknessFineDialSamples[index - 1] =
					thicknessFineDialSamples[index];
			thicknessFineDialSamples.back() = { screenX, tick };
		}

	double EstimateThicknessFineDialScreenVelocity()
		{
			if (thicknessFineDialSampleCount < 2) return 0.0;
			ULONGLONG newestTick = thicknessFineDialSamples[
				thicknessFineDialSampleCount - 1].tick;
			double weightedVelocity = 0.0;
			double totalWeight = 0.0;
			for (size_t index = 1;
				index < thicknessFineDialSampleCount; ++index)
			{
				const auto& previous = thicknessFineDialSamples[index - 1];
				const auto& current = thicknessFineDialSamples[index];
				if (newestTick - previous.tick
					> BarThicknessFineDialVelocityWindowMs
					|| current.tick <= previous.tick)
					continue;
				double segmentSeconds = static_cast<double>(
					current.tick - previous.tick) / 1000.0;
				double weight = static_cast<double>(index);
				weightedVelocity += (current.screenX - previous.screenX)
					/ segmentSeconds * weight;
				totalWeight += weight;
			}
			return totalWeight > 0.0
				? weightedVelocity / totalWeight : 0.0;
		}

	double ProjectThicknessFineDialRubberBand(double rawValue)
		{
			double dpiScale = max(1.0,
				static_cast<double>(barStyle.dpiZoom));
			double limitValue = BarThicknessFineDialRubberBandLimitDip
				* dpiScale / max(0.000001,
					thicknessFineDialUnitTravelScreen);
			if (rawValue < thicknessFineDialRangeMin)
			{
				double overshoot = thicknessFineDialRangeMin - rawValue;
				return thicknessFineDialRangeMin
					- limitValue * (1.0 - exp(-overshoot / limitValue));
			}
			if (rawValue > thicknessFineDialRangeMax)
			{
				double overshoot = rawValue - thicknessFineDialRangeMax;
				return thicknessFineDialRangeMax
					+ limitValue * (1.0 - exp(-overshoot / limitValue));
			}
			return rawValue;
		}

	bool PublishThicknessSliderCandidate(double targetWidth,
		const BarThicknessSliderRange& range, bool candidateAllowed)
	{
		if (!candidateAllowed || barState.drawAttributeBar.thicknessSliderHoldLocked
			|| !Inkeys::Business::PenWidth::IsValidDip(targetWidth)) return false;
		// 滑块按 0.1 DIP 吸附；量程端点已在同一网格上，clamp 后仍是 0.1 的整数倍。
		const double candidate = clamp(Inkeys::Business::PenWidth::QuantizeDip(targetWidth), range.min, range.max);
		if (abs(candidate - static_cast<double>(barState.drawAttributeBar
			.thicknessSliderCandidateWidth)) <= 0.000001) return false;
		barState.drawAttributeBar.thicknessSliderCandidateWidth = candidate;
		return true;
	}

	double PublishThicknessFineDialCandidate()
		{
			thicknessFineDialVisualValue =
				ProjectThicknessFineDialRubberBand(
					thicknessFineDialRawValue);
			double candidate = Inkeys::UI::Bar::Detail::StepFineDialDip(
				thicknessFineDialOriginDip, thicknessFineDialVisualValue,
				thicknessFineDialRangeMin, thicknessFineDialRangeMax);
			barState.drawAttributeBar.thicknessFineDialVisualWidth =
				thicknessFineDialVisualValue;
			barState.drawAttributeBar.thicknessSliderCandidateWidth =
				candidate;
			barState.drawAttributeBar.thicknessFineDialCandidateActive = true;
			thicknessFineDialDirty = thicknessFineDialDirty
				|| abs(candidate - thicknessFineDialOriginDip) > 0.000001;
			return candidate;
		}

	void CancelThicknessFineDialSelection()
		{
			thicknessFineDialModeRevision = 0;
			thicknessFineDialPhase = ThicknessFineDialPhase::Idle;
			thicknessFineDialVelocity = 0.0;
			thicknessFineDialResidualVelocity = 0.0;
			thicknessFineDialSettleTarget = 0.0;
			thicknessFineDialCommitIssued = false;
			thicknessFineDialDirty = false;
			ResetThicknessFineDialSamples();
			barState.drawAttributeBar.thicknessFineDialDragging = false;
			barState.drawAttributeBar.thicknessFineDialPhysicsActive = false;
			barState.drawAttributeBar.thicknessFineDialCandidateActive = false;
			barState.drawAttributeBar.thicknessSliderCandidateWidth = 0.0f;
			barState.drawAttributeBar.thicknessSliderHoldHintActive = false;
			barState.drawAttributeBar.thicknessSliderHoldLocked = false;
			barState.drawAttributeBar.thicknessSliderHoldProgress = 0.0f;
		}

	std::uint64_t CommitThicknessFineDialSelection(bool setMemory = true)
		{
			bool candidateActive = barState.drawAttributeBar
				.thicknessFineDialCandidateActive;
			double candidate = Inkeys::UI::Bar::Detail::StepFineDialDip(
				thicknessFineDialOriginDip, thicknessFineDialRawValue,
				thicknessFineDialRangeMin, thicknessFineDialRangeMax);
			bool shouldCommit = candidateActive
				&& thicknessFineDialDirty
				&& !thicknessFineDialCommitIssued
				&& thicknessFineDialModeRevision == StateModeTransitionRevision()
				&& abs(GetPenWidthMetrics(GetStateModeSnapshot()).resolvedWidthDip - candidate)
					> 0.000001;
			thicknessFineDialCommitIssued = true;
			thicknessFineDialPhase = ThicknessFineDialPhase::Idle;
			thicknessFineDialVelocity = 0.0;
			thicknessFineDialResidualVelocity = 0.0;
			ResetThicknessFineDialSamples();
			barState.drawAttributeBar.thicknessFineDialDragging = false;
			barState.drawAttributeBar.thicknessFineDialPhysicsActive = false;
			std::uint64_t committedRevision = thicknessFineDialModeRevision;
			if (shouldCommit)
			{
				if (SetInteractionPenWidthIfRevision(barUISet, candidate, thicknessFineDialModeRevision, setMemory))
					++committedRevision;
				else committedRevision = 0;
			}
			if (StateModeTransitionRevision() != committedRevision) committedRevision = 0;
			barState.drawAttributeBar.thicknessFineDialCandidateActive = false;
			barState.drawAttributeBar.thicknessSliderCandidateWidth = 0.0f;
			thicknessFineDialModeRevision = 0;
			thicknessFineDialCommitIssued = false;
			return committedRevision;
		}

	void BeginThicknessFineDialDrag(double startValue,
		double screenX, double unitTravelScreen,
		const BarThicknessSliderRange& range, std::uint64_t modeRevision,
		bool inheritedAdjustment = false)
		{
			bool continuingMotion = thicknessFineDialPhase
				== ThicknessFineDialPhase::Inertia
				|| thicknessFineDialPhase
					== ThicknessFineDialPhase::Settling;
			const bool sameModeRevision =
				thicknessFineDialModeRevision == modeRevision;
			if (continuingMotion && !sameModeRevision)
				CancelThicknessFineDialSelection();
			thicknessFineDialResidualVelocity =
				sameModeRevision && thicknessFineDialPhase == ThicknessFineDialPhase::Inertia
					? thicknessFineDialVelocity : 0.0;
			if (continuingMotion && sameModeRevision
				&& barState.drawAttributeBar.thicknessFineDialCandidateActive)
				startValue = static_cast<double>(barState.drawAttributeBar
					.thicknessFineDialVisualWidth);
			thicknessFineDialModeRevision = modeRevision;
			thicknessFineDialRangeMin = range.min;
			thicknessFineDialRangeMax = range.max;
			thicknessFineDialUnitTravelScreen = max(0.000001,
				unitTravelScreen);
			if (!continuingMotion || !sameModeRevision)
			{
				thicknessFineDialOriginDip = startValue;
				thicknessFineDialDirty = inheritedAdjustment;
			}
			else thicknessFineDialDirty = thicknessFineDialDirty || inheritedAdjustment;
			thicknessFineDialRawValue = startValue;
			thicknessFineDialVelocity = 0.0;
			thicknessFineDialGrabTick = BarPointerSampleTick(barUISet);
			thicknessFineDialCommitIssued = false;
			thicknessFineDialPhase = ThicknessFineDialPhase::Dragging;
			barState.drawAttributeBar.thicknessFineDialDragging = true;
			barState.drawAttributeBar.thicknessFineDialPhysicsActive = false;
			ResetThicknessFineDialSamples();
			AddThicknessFineDialSample(
				screenX, thicknessFineDialGrabTick);
			PublishThicknessFineDialCandidate();
		}

	void EndThicknessFineDialDrag(bool holdLocked)
		{
			barState.drawAttributeBar.thicknessFineDialDragging = false;
			if (holdLocked)
			{
				CommitThicknessFineDialSelection();
				return;
			}
			double sampledScreenVelocity =
				EstimateThicknessFineDialScreenVelocity();
			double heldSeconds = static_cast<double>(
				GetTickCount64() - thicknessFineDialGrabTick) / 1000.0;
			double residualVelocity = thicknessFineDialResidualVelocity
				* exp(-BarThicknessFineDialResidualDecayPerSecond
					* max(0.0, heldSeconds));
			// Pointer 向右时 value 递减，确保刻度内容与手指同向移动。
			double sampledValueVelocity = -sampledScreenVelocity
				/ max(0.000001, thicknessFineDialUnitTravelScreen);
			thicknessFineDialVelocity = sampledValueVelocity
				+ BarThicknessFineDialResidualWeight * residualVelocity;
			double dpiScale = max(1.0,
				static_cast<double>(barStyle.dpiZoom));
			double maximumValueVelocity =
				BarThicknessFineDialMaxVelocityDipPerSecond * dpiScale
				/ max(0.000001, thicknessFineDialUnitTravelScreen);
			thicknessFineDialVelocity = clamp(
				thicknessFineDialVelocity,
				-maximumValueVelocity, maximumValueVelocity);
			double releaseThresholdValue =
				BarThicknessFineDialReleaseVelocityDipPerSecond * dpiScale
				/ max(0.000001, thicknessFineDialUnitTravelScreen);
			if (thicknessFineDialRawValue < thicknessFineDialRangeMin
				|| thicknessFineDialRawValue > thicknessFineDialRangeMax)
			{
				thicknessFineDialSettleTarget = clamp(
					thicknessFineDialRawValue,
					static_cast<double>(thicknessFineDialRangeMin),
					static_cast<double>(thicknessFineDialRangeMax));
				thicknessFineDialPhase = ThicknessFineDialPhase::Settling;
			}
			else if (abs(thicknessFineDialVelocity)
				>= releaseThresholdValue)
				thicknessFineDialPhase = ThicknessFineDialPhase::Inertia;
			else
			{
				thicknessFineDialSettleTarget = clamp(
					Inkeys::UI::Bar::Detail::StepFineDialDip(
						thicknessFineDialOriginDip, thicknessFineDialRawValue,
						thicknessFineDialRangeMin, thicknessFineDialRangeMax),
					static_cast<double>(thicknessFineDialRangeMin),
					static_cast<double>(thicknessFineDialRangeMax));
				thicknessFineDialPhase = ThicknessFineDialPhase::Settling;
			}
			barState.drawAttributeBar.thicknessFineDialPhysicsActive = true;
			thicknessFineDialLastPhysicsTime = chrono::steady_clock::now();
			thicknessFineDialPhysicsClockNeedsReset = true;
		}

	void AdvanceThicknessFineDialPhysics()
		{
			stateMode = GetStateModeSnapshot();
			if (thicknessFineDialModeRevision != StateModeTransitionRevision())
			{
				// 旧工具的惯性不得落到 PPT 或用户刚选中的新笔型。
				CancelThicknessFineDialSelection();
				UpdateRendering(false);
				return;
			}
			if (!barState.drawAttributeBar.thicknessFineDialPhysicsActive
				|| barState.drawAttributeBar.thicknessViewMode
					!= ThicknessViewMode::FineDial
				|| !ThicknessSliderAvailable())
			{
				CancelThicknessFineDialSelection();
				return;
			}
			auto range = GetBarThicknessSliderRange(
				stateMode.Pen.ModeSelect, barStyle.dpiZoom, stateMode);
			if (!range.supported || range.min != thicknessFineDialRangeMin
				|| range.max != thicknessFineDialRangeMax)
			{
				// 支持笔型或 DPI 量程变化时旧候选失效，由现有粗细动画接管。
				CancelThicknessFineDialSelection();
				UpdateRendering(false);
				return;
			}
			auto now = chrono::steady_clock::now();
			if (thicknessFineDialPhysicsClockNeedsReset)
			{
				thicknessFineDialLastPhysicsTime = now;
				thicknessFineDialPhysicsClockNeedsReset = false;
				return;
			}
			double dt = chrono::duration<double>(
				now - thicknessFineDialLastPhysicsTime).count();
			thicknessFineDialLastPhysicsTime = now;
			if (!isfinite(dt) || dt <= 0.0) return;
			dt = min(dt, BarThicknessFineDialMaxDtSeconds);
			double dpiScale = max(1.0,
				static_cast<double>(barStyle.dpiZoom));
			double releaseThresholdValue =
				BarThicknessFineDialReleaseVelocityDipPerSecond * dpiScale
				/ max(0.000001, thicknessFineDialUnitTravelScreen);
			if (thicknessFineDialPhase == ThicknessFineDialPhase::Inertia)
			{
				thicknessFineDialRawValue +=
					thicknessFineDialVelocity * dt;
				thicknessFineDialVelocity *= exp(
					-BarThicknessFineDialFrictionPerSecond * dt);
				PublishThicknessFineDialCandidate();
				if (thicknessFineDialRawValue < thicknessFineDialRangeMin
					|| thicknessFineDialRawValue > thicknessFineDialRangeMax)
				{
					thicknessFineDialSettleTarget = clamp(
						thicknessFineDialRawValue,
						static_cast<double>(thicknessFineDialRangeMin),
						static_cast<double>(thicknessFineDialRangeMax));
					thicknessFineDialPhase =
						ThicknessFineDialPhase::Settling;
				}
				else if (abs(thicknessFineDialVelocity)
					< releaseThresholdValue)
				{
					thicknessFineDialSettleTarget = clamp(
						Inkeys::UI::Bar::Detail::StepFineDialDip(
						thicknessFineDialOriginDip, thicknessFineDialRawValue,
						thicknessFineDialRangeMin, thicknessFineDialRangeMax),
						static_cast<double>(thicknessFineDialRangeMin),
						static_cast<double>(thicknessFineDialRangeMax));
					thicknessFineDialPhase =
						ThicknessFineDialPhase::Settling;
				}
			}
			else if (thicknessFineDialPhase
				== ThicknessFineDialPhase::Settling)
			{
				double error = thicknessFineDialRawValue
					- thicknessFineDialSettleTarget;
				double acceleration =
					-BarThicknessFineDialSpringOmega
						* BarThicknessFineDialSpringOmega * error
					- 2.0 * BarThicknessFineDialSpringDampingRatio
						* BarThicknessFineDialSpringOmega
						* thicknessFineDialVelocity;
				thicknessFineDialVelocity += acceleration * dt;
				thicknessFineDialRawValue +=
					thicknessFineDialVelocity * dt;
				PublishThicknessFineDialCandidate();
				double positionDip = abs(thicknessFineDialRawValue
					- thicknessFineDialSettleTarget)
					* thicknessFineDialUnitTravelScreen / dpiScale;
				double velocityDip = abs(thicknessFineDialVelocity)
					* thicknessFineDialUnitTravelScreen / dpiScale;
				if (positionDip <= BarThicknessFineDialSettleDistanceDip
					&& velocityDip
						<= BarThicknessFineDialSettleVelocityDipPerSecond)
				{
					thicknessFineDialRawValue =
						thicknessFineDialSettleTarget;
					PublishThicknessFineDialCandidate();
					CommitThicknessFineDialSelection();
				}
			}
			UpdateRendering(false);
		}

	bool IsIndependentHoverAllowed(IndependentHoverTargetEnum target)
		{
			if (target == IndependentHoverTargetEnum::MoreClose)
				return barState.moreExpanded && !barState.fold
					&& !barState.moreClosePress;
			if (!barState.drawAttribute) return false;
			if (target >= IndependentHoverTargetEnum::DrawAttributeColorSelect1
				&& target <= IndependentHoverTargetEnum::DrawAttributeColorSelect11)
			{
				const size_t index = static_cast<size_t>(target)
					- static_cast<size_t>(IndependentHoverTargetEnum::DrawAttributeColorSelect1);
				return !barState.fold && !barUISet.drawAttributeSwatchFeedback[index].pressed;
			}
			switch (target)
			{
			case IndependentHoverTargetEnum::DrawAttributeBrush:
				return stateMode.laserActive
					|| stateMode.Pen.ModeSelect != PenModeSelectEnum::IdtPenHardPen;
			case IndependentHoverTargetEnum::DrawAttributeSoftPen:
				return stateMode.laserActive
					|| stateMode.Pen.ModeSelect != PenModeSelectEnum::IdtPenSoftPen;
			case IndependentHoverTargetEnum::DrawAttributeLaser:
				// 和其他笔型按钮一致：未选中时显示悬停层，选中时由选中态背景接管。
				return !stateMode.laserActive;
			case IndependentHoverTargetEnum::DrawAttributeHighlight:
				return stateMode.laserActive
					|| stateMode.Pen.ModeSelect != PenModeSelectEnum::IdtPenHighlighter1;
			case IndependentHoverTargetEnum::DrawAttributePenTypeExtension:
				return !barState.fold
					&& !stateMode.laserActive
					&& PenModeSupportsAnnotationLine(
						stateMode.Pen.ModeSelect)
					&& !barState.drawAttributeBar.penTypeExtensionPress;
			case IndependentHoverTargetEnum::DrawAttributePenTypeFreeLine:
				return !barState.fold
					&& !stateMode.laserActive
					&& barState.drawAttributeBar.penTypeMenuOpen
					&& PenModeSupportsAnnotationLine(
						stateMode.Pen.ModeSelect)
					&& !barState.drawAttributeBar.penTypeFreeLinePress;
case IndependentHoverTargetEnum::DrawAttributeThicknessFine:
				case IndependentHoverTargetEnum::DrawAttributeThicknessMedium:
				case IndependentHoverTargetEnum::DrawAttributeThicknessCoarse:
				{
					bool laserPresetMode = IsLaserThicknessPresetMode(stateMode);
					if (!laserPresetMode
						&& !PenModeUsesThicknessPresets(stateMode.Pen.ModeSelect, stateMode))
						return false;
					size_t index = static_cast<size_t>(target)
						- static_cast<size_t>(
							IndependentHoverTargetEnum::DrawAttributeThicknessFine);
					return !IsBarThicknessPresetSelected(
						stateMode.Pen.ModeSelect, index, barStyle.dpiZoom, stateMode);
				}
			case IndependentHoverTargetEnum::DrawAttributeThicknessAdjust:
				return ThicknessSliderAvailable()
					&& barState.drawAttributeBar.thicknessViewMode
						== ThicknessViewMode::Preview;
			case IndependentHoverTargetEnum::DrawAttributeColorPickerEntry:
				return ColorPickerAvailable() && !ReadColorPickerEntryPressed(barUISet);
			case IndependentHoverTargetEnum::DrawAttributeAnnotationInfo:
				return AnnotationTooltipAvailable() && !barUISet.drawAttributeInfoFeedback[0].pressed;
			case IndependentHoverTargetEnum::DrawAttributeOverflowInfo:
				return OverflowTooltipAvailable() && !barUISet.drawAttributeInfoFeedback[1].pressed;
			case IndependentHoverTargetEnum::DrawAttributeAnnotationClose:
				return !barState.fold
					&& barState.drawAttributeBar.penTypeMenuOpen
					&& !stateMode.laserActive
					&& barState.drawAttributeBar.thicknessAnnotationPinned
					&& PenModeSupportsAnnotationLine(
						stateMode.Pen.ModeSelect);
			case IndependentHoverTargetEnum::DrawAttributeOverflowClose:
				return !barState.fold
					&& barState.drawAttributeBar.thicknessOverflowPinned
					&& barState.drawAttributeBar.thicknessOverflowHintPresent;
			case IndependentHoverTargetEnum::DrawAttributeColorPickerTone:
				return ColorPickerAvailable()
					&& barState.drawAttributeBar.colorPickerOpen
					&& !barUISet.colorPicker.colorPickerTonePress;
			case IndependentHoverTargetEnum::DrawAttributeColorPickerClose:
				return ColorPickerAvailable()
					&& barState.drawAttributeBar.colorPickerOpen
					&& !barUISet.colorPicker.colorPickerClosePress;
			default:
				return false;
			}
		}

	static bool SetTooltipFlag(IdtAtomic<bool>& flag, bool value)
		{
			if (static_cast<bool>(flag) == value) return false;
			flag = value;
			return true;
		}

	// 非静态：外部路由实例没有桌面窗口计时器，需要读本会话所属实例。
	void CancelTooltipHoverGrace(IdtAtomic<bool>& grace,
		UINT_PTR timerId)
		{
			if (!static_cast<bool>(grace)) return;
			grace = false;
			if (!barUISet.interaction->routed.load() && floating_window && IsWindow(floating_window))
				KillTimer(floating_window, timerId);
		}

	bool UpdateTooltipHover(bool available, bool pointerInside,
		IdtAtomic<bool>& hover, IdtAtomic<bool>& pinned,
		IdtAtomic<bool>& grace, UINT_PTR timerId)
		{
			if (!available)
			{
				CancelTooltipHoverGrace(grace, timerId);
				return SetTooltipFlag(hover, false);
			}
			if (pointerInside)
			{
				CancelTooltipHoverGrace(grace, timerId);
				return SetTooltipFlag(hover, true);
			}
			if (static_cast<bool>(pinned))
			{
				CancelTooltipHoverGrace(grace, timerId);
				return SetTooltipFlag(hover, false);
			}
			if (!static_cast<bool>(hover)
				|| static_cast<bool>(grace))
				return false;

			if (!barUISet.interaction->routed.load() && floating_window && IsWindow(floating_window)
				&& SetTimer(floating_window, timerId,
					BarThicknessTooltipHoverGraceMs, nullptr))
			{
				grace = true;
				return false;
			}
			return SetTooltipFlag(hover, false);
		}

	bool AnnotationTooltipAvailable()
	{
		return barState.drawAttribute && !barState.fold
			&& !stateMode.laserActive
			&& barState.drawAttributeBar.penTypeMenuOpen
				&& PenModeSupportsAnnotationLine(stateMode.Pen.ModeSelect);
		}

	bool OverflowTooltipAvailable()
		{
			return barState.drawAttribute && !barState.fold
				&& barState.drawAttributeBar.thicknessViewMode
					!= ThicknessViewMode::FineDial
				&& barState.drawAttributeBar.thicknessOverflowHintPresent;
		}

	bool ColorPickerAvailable()
	{
		// 取色器按打开来源归属：绘制属性（画笔）或形状面板“自定义”（形状）。
		if (barState.fold) return false;
		return barState.drawAttributeBar.colorPickerForGeometry
			? stateMode.StateModeSelect == StateModeSelectEnum::IdtShape && barState.geometryAttribute
			: stateMode.StateModeSelect == StateModeSelectEnum::IdtPen && barState.drawAttribute;
	}

	bool IsColorPickerOccludingPoint(int clientX, int clientY)
	{
		if (!ColorPickerAvailable()
			|| !barState.drawAttributeBar.colorPickerOpen)
			return false;
		return barUISet.IsPresentedPanelAt(BarPanelId::ColorPicker, clientX, clientY);
	}

	bool IsPenTypeMenuOccludingPoint(int clientX, int clientY)
	{
		if (!barState.drawAttributeBar.penTypeMenuOpen)
			return false;
		auto menu = shapeMap[
			BarUISetShapeEnum::DrawAttributeBar_PenTypeMenu];
		return menu && IsPresentedBarVisualHit(barUISet, menu, clientX, clientY);
	}

	// 色板纵向语义随展开方向翻转；形状面板来源按形状面板实际呈现的展开侧（空间不足时会反向）。
	bool ColorPickerOpensBelow()
	{
		return barState.drawAttributeBar.colorPickerForGeometry
			? barUISet.geometryAttribute.PresentationSnapshot().below : static_cast<bool>(barState.widgetPosition.primaryBar);
	}

	void ProjectCurrentColorPickerPoint()
	{
		const COLORREF color = GetPenColor() & 0x00FFFFFF;
		barUISet.colorPicker.ProjectColor(color, IsBarPresetColor(color), ColorPickerOpensBelow(), true);
	}

	static bool HasButtonGesture(const GestureUpdate& update, GestureKind kind, std::uint64_t target)
	{
		for (std::size_t i = 0; i < update.count; ++i)
			if (update.events[i].kind == kind && update.events[i].target == target) return true;
		return false;
	}

	InteractionTask<bool> RunColorPickerPointerGesture(ExMessage& gestureMessage)
 {
  if (gestureMessage.message != WM_LBUTTONDOWN || !ColorPickerAvailable() || !barState.drawAttributeBar.colorPickerOpen) co_return false;
  auto& component = barUISet.colorPicker;
  const auto palette = component.Shape(ColorPickerPart::Palette);
  const auto externalFrame = barUISet.PresentedExternalHits();
  if (externalFrame ? !externalFrame->picker : (!palette || palette->w.val <= 0 || palette->h.val <= 0)) co_return false;
  PrepareBarMouseDragTracking(barUISet); BeginBarMouseDrag(barUISet);
  BarHaptics::ButtonMotionGate paletteTap;
  paletteTap.Begin(BarPointerScreenPoint(barUISet, gestureMessage), GetSystemMetrics(SM_CXDRAG), GetSystemMetrics(SM_CYDRAG));
  POINT activeScreenPoint = BarPointerScreenPoint(barUISet, gestureMessage);
  const auto HoldNow = [] { return HoldProgressState::Time{std::chrono::milliseconds(GetTickCount64())}; };
  auto input = [&] {
   const double zoom = (std::max)(.000001, static_cast<double>(barStyle.zoom));
   ColorPickerPointer point; point.frame = externalFrame ? component.Presented() : component.Snapshot();
   point.frame.below = ColorPickerOpensBelow();
   const auto& bounds = point.frame.palette.boundsDip;
   const double left = externalFrame ? bounds.left : static_cast<double>(palette->inhX);
   const double top = externalFrame ? bounds.top : static_cast<double>(palette->inhY);
   const double width = externalFrame ? (std::max)(0.000001,static_cast<double>(bounds.right-bounds.left)) : static_cast<double>(palette->w.val);
   const double height = externalFrame ? (std::max)(0.000001,static_cast<double>(bounds.bottom-bounds.top)) : static_cast<double>(palette->h.val);
   point.x = (std::clamp)((gestureMessage.x/zoom-left)/width, 0., 1.);
   point.y = (std::clamp)((gestureMessage.y/zoom-top)/height, 0., 1.);
   point.frame.palette.boundsDip = {0, 0, 1, 1};
   point.screen = BarPointerScreenPoint(barUISet, gestureMessage); point.now = HoldNow();
   point.thresholdScale = static_cast<double>(barStyle.dpiZoom); point.quantizeMarker = true; point.holdCurve = HoldProgressCurve::EaseInOutCubic;
   return point;
  };
  ColorPickerCallbacks callbacks;
  callbacks.preview = [&](COLORREF color) { SetInteractionPenColor(barUISet, Inkeys::Color::SetAlphaR(color, 255), false); return GetPenColor(); };
  callbacks.commit = [&](COLORREF color) { (void)SetInteractionPenColor(barUISet, Inkeys::Color::SetAlphaR(color, 255), true); };
  component.PointerDown(input(), std::move(callbacks));
  component.colorPickerPointerY = static_cast<float>(gestureMessage.y/(std::max)(.000001, static_cast<double>(barStyle.zoom)));
  ApplyMainAttributeCapture(barUISet, floating_window, BarColorPickerCaptureMessage, BarColorPickerCaptureStart, static_cast<LPARAM>(MainGestureCaptureTicket(barUISet)));
  UpdateRendering();
  while (!offSignal && !InteractionCancelled(barUISet))
  {
   const bool hasInput = co_await NextBarInteractionMessage(barUISet, gestureMessage, EM_MOUSE, floating_window, false, nullptr, InteractionClock::now()+std::chrono::milliseconds(8));
   stateMode = GetStateModeSnapshot();
   if (!hasInput) {
    if (!ColorPickerAvailable() || !barState.drawAttributeBar.colorPickerOpen) break;
    if (component.TickHold(activeScreenPoint, HoldNow(), static_cast<double>(barStyle.dpiZoom))) UpdateRendering(false);
    continue;
   }
   paletteTap.Observe(BarPointerScreenPoint(barUISet, gestureMessage));
   if (IsBarPointerCancelMessage(gestureMessage) || !ColorPickerAvailable() || !barState.drawAttributeBar.colorPickerOpen) break;
   if (gestureMessage.message == WM_MOUSEMOVE && gestureMessage.lbutton) {
    activeScreenPoint = BarPointerScreenPoint(barUISet, gestureMessage);
    component.PointerMove(input());
    component.colorPickerPointerY = static_cast<float>(gestureMessage.y/(std::max)(.000001, static_cast<double>(barStyle.zoom)));
    component.TickHold(activeScreenPoint, HoldNow(), static_cast<double>(barStyle.dpiZoom));
    UpdateRendering(false); continue;
   }
   if (gestureMessage.message == WM_LBUTTONUP || !gestureMessage.lbutton) break;
  }
  const bool captured = barState.drawAttributeBar.colorPickerPointerCapture;
  if (captured) ApplyMainAttributeCapture(barUISet, floating_window, BarColorPickerCaptureMessage, BarColorPickerCaptureStop, static_cast<LPARAM>(MainGestureCaptureTicket(barUISet)));
  const bool completed = captured && !offSignal && !IsBarPointerCancelMessage(gestureMessage)
   && gestureMessage.message == WM_LBUTTONUP && !gestureMessage.lbutton && ColorPickerAvailable() && barState.drawAttributeBar.colorPickerOpen;
  // 主栏不在 Up 再应用选点；完整抬起且未移动才认定为轻点并激活反馈，移动或取消不激活。
  component.PointerUp(completed);
  if (completed && paletteTap.IsClick()) Inkeys::UI::UI3::NotifyActivation();
  UpdateRendering(); SuppressHoverUntilPointerMove(); ClearBarInteractionMessages(barUISet, EM_MOUSE, floating_window);
  co_return true;
 }

	// 小尺寸悬停提示：每条消息发布一次「真实鼠标位置 + 主栏/More 命中按钮」；触摸、按下与其他消息一律收起。
	// 命中包含选中/禁用按钮（提示只显示名称，不改悬停视觉），颜色块与分割线除外；延时与绘制由渲染线程负责。
	void PublishHoverHintPointer()
	{
		// 按住任一鼠标键（含面板按压后的移动）不算悬停；坐标取真实光标屏幕采样，由渲染线程按当帧原点换算。
		POINT screen{};
		const bool mouse = barUISet.AppliedSizeMode() == BarSizeMode::Compact
			&& msg.message == WM_MOUSEMOVE && !IsBarTouchPointerMessage(msg)
			&& !msg.lbutton && !msg.rbutton && !msg.mbutton
			&& (barUISet.interaction->routed.load() || !Inkeys::Inputs::IsKeyBoardDown(VK_LBUTTON))
			&& ReadBarPointerPosition(&screen);
		// 外部渲染图以布局像素定位提示；保留本体变换前的视觉点供后续帧复核。
		if (mouse && barUISet.interaction->routed.load()) BarScreenToLayout(barUISet, screen);
		if (!mouse && !hoverHintPublished) return;
		hoverHintPublished = mouse;
		std::shared_ptr<BarButtonClass> target;
		bool fromMore = false;
		if (mouse && !barState.fold && !IsColorPickerOccludingPoint(msg.x, msg.y)
			&& !IsPenTypeMenuOccludingPoint(msg.x, msg.y))
		{
			ExMessage body = msg;
			// 入队点已经逆算了刚性平移，主栏按钮还需逆算本体映射；More 保留刚性坐标。
			if (barUISet.interaction->routed.load()) ApplyBarBottomDockBodyHitTestFromRigid(barUISet, body);
			auto Hit = [&](const std::shared_ptr<BarButtonClass>& button, const ExMessage& point)
				{
					return button && button->IsVisible() && button->preset != BarButtonPresetEnum::Divider
						&& !button->name.content.GetTar().starts_with(L"__color") && HitPresentedButton(*button, point);
				};
			for (const auto& button : barButtonSet.buttonList.Snapshot())
				if (Hit(button, body)) { target = button; break; }
			if (!target && barState.moreExpanded)
			{
				const BarMoreButtonSnapshotClass snapshot = barButtonSet.GetMoreButtonSnapshot();
				for (const auto* list : { &snapshot.explicitMore, &snapshot.forcedOverflow })
				{
					for (const auto& button : *list) if (Hit(button, msg)) { target = button; fromMore = true; break; }
					if (target) break;
				}
			}
		}
		PublishBarHoverHintSource(barUISet, mouse, screen, std::move(target), fromMore);
	}

	BarInteractionStageResult FinishInteraction()
	{
		FinishBarPointerSession(barUISet);
		if (hoveredMainBarButton) StopMainBarButtonHover(hoveredMainBarButton.get(), true);
		if (hoveredIndependentButton != IndependentHoverTargetEnum::None)
			StopIndependentHover(hoveredIndependentButton, true);
		for (const auto& button : barButtonSet.buttonList.Snapshot())
			if (button) SetButtonPressed(button, false);
		const auto more = barButtonSet.GetMoreButtonSnapshot();
		for (const auto& button : more.explicitMore) if (button) SetButtonPressed(button, false);
		for (const auto& button : more.forcedOverflow) if (button) SetButtonPressed(button, false);
		auto& draw = barState.drawAttributeBar;
		draw.brush1Press = draw.softPenPress = draw.laserPress = draw.highlight1Press = false;
		draw.penTypeExtensionPress = draw.penTypeFreeLinePress = false;
		draw.thicknessFinePress = draw.thicknessMediumPress = draw.thicknessCoarsePress = draw.thicknessAdjustPress = false;
		draw.thicknessAnnotationClosePress = draw.thicknessOverflowClosePress = false;
		barUISet.colorPicker.colorPickerTonePress = barUISet.colorPicker.colorPickerClosePress = false;
		auto& geometry = barState.geometryAttributeBar;
		geometry.straightLinePress = geometry.rectanglePress = geometry.closePress = false;
		geometry.thicknessFinePress = geometry.thicknessMediumPress = geometry.thicknessCoarsePress = false;
		barState.moreClosePress = false; barUISet.interaction->BarColorPickerEntryPressed = false;
		for (auto& visual : barUISet.drawAttributeSwatchFeedback) visual.pressed = false;
		for (auto& visual : barUISet.drawAttributeInfoFeedback) visual.pressed = false;
		barUISet.geometryAttribute.ResetPointerFeedback();
		if (barUISet.interaction->routed.load()) barUISet.constructionPrompt.ResetPointerFeedback();
		else barUISet.statusIndicator.ResetPointerFeedback();
		barUISet.eraserAttribute.ResetPointerFeedback(); barUISet.recallAttribute.ResetPointerFeedback();
		CancelThicknessFineDialSelection();
		CloseThicknessSlider(true); CloseColorPicker(true); ClosePenTypeMenu();
		RequestCurrentBarTouchCancellation(barUISet);
		RequestMainCaptureRelease(barUISet, floating_window, MainGestureCaptureTicket(barUISet));
		auto ticket = MainGestureCaptureTicket(barUISet);
		(void)barUISet.interaction->activeMainGestureCaptureTicket.compare_exchange_strong(ticket, 0);
		UpdateRendering(false);
		return BarInteractionStageResult::Shutdown;
	}

	InteractionTask<BarInteractionStageResult> PollInteractionMessage()
	{
		currentTouchScreenSample.ready = false;
		if ((thicknessFineDialPhase == ThicknessFineDialPhase::Inertia
			|| thicknessFineDialPhase == ThicknessFineDialPhase::Settling)
			&& !barState.drawAttributeBar.thicknessFineDialPhysicsActive)
		{
			thicknessFineDialPhase = ThicknessFineDialPhase::Idle;
			thicknessFineDialVelocity = thicknessFineDialResidualVelocity = 0.0;
			ResetThicknessFineDialSamples();
		}
		const bool physics = barState.drawAttributeBar.thicknessFineDialPhysicsActive
			&& (thicknessFineDialPhase == ThicknessFineDialPhase::Inertia
				|| thicknessFineDialPhase == ThicknessFineDialPhase::Settling);
		const auto deadline = physics ? InteractionClock::now() + BarThicknessFineDialPhysicsPollInterval
			: InteractionClock::time_point::max();
		auto* const waiting = CurrentWorkerContext(barUISet);
		if (waiting) waiting->idle = !physics;
		const bool received = co_await NextBarInteractionMessage(barUISet, msg, EM_MOUSE,
			floating_window, false, &currentTouchScreenSample, deadline);
		if (waiting) waiting->idle = false;
		if (offSignal || InteractionCancelled(barUISet)) co_return BarInteractionStageResult::Shutdown;
		if (!received)
		{
			// 也可能是插件的点击把协程叫醒，那时没有惯性要推进。
			if (physics) AdvanceThicknessFineDialPhysics();
			co_return BarInteractionStageResult::Consumed;
		}
		if (msg.message == WM_LBUTTONDOWN || msg.message == WM_LBUTTONDBLCLK) BeginMainGestureCapture(barUISet);
		if (physics) thicknessFineDialPhysicsClockNeedsReset = true;
		co_return BarInteractionStageResult::PassThrough;
	}

	BarInteractionStageResult HandleBottomDockIndicatorOcclusion()
	{
		if (!IsBarCoordinateMessage(msg.message))
			return BarInteractionStageResult::PassThrough;
		LONG visualX = msg.x;
		LONG visualY = msg.y;
		if (!IsBarTouchScreenMessage(msg))
		{
			visualX = barUISet.BottomDockRigidVisualX(msg.x);
			visualY = barUISet.BottomDockRigidVisualY(msg.y);
		}
		if (!barUISet.IsBottomDockIndicatorPresentedAt(visualX, visualY))
			return BarInteractionStageResult::PassThrough;
		if (Inkeys::UI::Bar::AuthorizedUi3FixtureSourceInstalled())
		{
			Inkeys::UI::Bar::RejectAuthorizedFixtureSource(Inkeys::UI::Bar::Ui3FixtureSourceFailure::Action);
			return BarInteractionStageResult::Shutdown;
		}

		// 只消费成功呈现的指示器像素，并同步撤销下层控件候选状态。
		if (hoveredMainBarButton)
		{
			StopMainBarButtonHover(hoveredMainBarButton.get(), true);
			hoveredMainBarButton = nullptr;
		}
		if (hoveredIndependentButton != IndependentHoverTargetEnum::None)
		{
			StopIndependentHover(hoveredIndependentButton, true);
			hoveredIndependentButton = IndependentHoverTargetEnum::None;
		}
		for (const auto& retainedButton : barButtonSet.buttonList.Snapshot())
		{
			auto button = retainedButton.get();
			// 读交互侧请求的按下位：渲染视觉 emph 可能尚未对账。
			if (button && button->hoverPressRequest.Read().pressed)
				SetButtonPressed(retainedButton, false);
		}
		lastClickedMainBarButton.reset();
		mainButtonGesture.Reset();
		auto& draw = barState.drawAttributeBar;
		draw.brush1Press = false;
		draw.softPenPress = false;
		draw.laserPress = false;
		draw.highlight1Press = false;
		draw.penTypeExtensionPress = false;
		draw.penTypeFreeLinePress = false;
		draw.thicknessFinePress = false;
		draw.thicknessMediumPress = false;
		draw.thicknessCoarsePress = false;
		draw.thicknessAdjustPress = false;
		draw.thicknessSliderHover = false;
		draw.thicknessSliderPressed = false;
		draw.thicknessSliderDragging = false;
		draw.thicknessPreviewDragging = false;
		draw.thicknessSliderCapture = false;
		draw.thicknessFineDialDragging = false;
		draw.thicknessAnnotationHover = false;
		draw.thicknessAnnotationHoverGrace = false;
		draw.thicknessAnnotationClosePress = false;
		draw.thicknessOverflowHover = false;
		draw.thicknessOverflowHoverGrace = false;
		draw.thicknessOverflowClosePress = false;
		barUISet.colorPicker.colorPickerTonePress = false;
		barUISet.colorPicker.colorPickerClosePress = false;
		barUISet.colorPicker.Cancel();
		draw.colorPickerPointerCapture = false;
		barState.moreClosePress = false;
		barState.geometryAttributeBar.straightLinePress = false;
		barState.geometryAttributeBar.rectanglePress = false;
		barState.geometryAttributeBar.thicknessFinePress = false;
		barState.geometryAttributeBar.thicknessMediumPress = false;
		barState.geometryAttributeBar.thicknessCoarsePress = false;
		barState.geometryAttributeBar.closePress = false;
		RequestCurrentBarTouchCancellation(barUISet);
		RequestMainCaptureRelease(barUISet, floating_window, MainGestureCaptureTicket(barUISet));
		UpdateRendering(false);
		return BarInteractionStageResult::Consumed;
	}

	BarInteractionStageResult HandleCommonHoverAndOcclusion()
	{
		if (!ColorPickerAvailable()
			&& (barState.drawAttributeBar.colorPickerOpen
				|| barUISet.colorPicker.colorPickerPointerPressed
				|| barState.drawAttributeBar.colorPickerPointerCapture))
		{
			CloseColorPicker(true);
			UpdateRendering(false);
		}
		if (!ThicknessSliderAvailable()
			&& (barState.drawAttributeBar.thicknessSliderHover
				|| barState.drawAttributeBar.thicknessSliderPinned
				|| barState.drawAttributeBar.thicknessSliderPressed
				|| barState.drawAttributeBar.thicknessSliderDragging
				|| barState.drawAttributeBar.thicknessFineDialDragging
				|| barState.drawAttributeBar.thicknessFineDialPhysicsActive
				|| barState.drawAttributeBar.thicknessViewMode
					!= ThicknessViewMode::Preview
				|| barState.drawAttributeBar.thicknessSliderCapture))
		{
			CloseThicknessSlider(true);
			UpdateRendering(false);
		}
		if (const auto retainedHover = RetainButton(hoveredMainBarButton.get()); hoveredMainBarButton
			&& (barState.fold || !retainedHover || !retainedHover->IsVisible()))
		{
			StopMainBarButtonHover(hoveredMainBarButton.get(), true);
			hoveredMainBarButton = nullptr;
		}
		if (hoveredIndependentButton != IndependentHoverTargetEnum::None)
		{
			if (!IsIndependentHoverAllowed(hoveredIndependentButton))
			{
				StopIndependentHover(hoveredIndependentButton, true);
				hoveredIndependentButton = IndependentHoverTargetEnum::None;
			}
		}
		if (msg.message == WM_MOUSEMOVE)
		{
			if (suppressHoverUntilPointerMove)
			{
				POINT currentPoint{};
				if (ReadBarPointerPosition(&currentPoint)
					&& currentPoint.x == hoverSuppressionScreenPoint.x
					&& currentPoint.y == hoverSuppressionScreenPoint.y)
				{
					// 窗口伸缩会产生相对坐标变化，但屏幕坐标未变时不算重新进入按钮。
					return BarInteractionStageResult::Consumed;
				}
				suppressHoverUntilPointerMove = false;
			}

// 颜色选择器盖住绘制属性时，下方滑块/提示/按钮都不得再被悬停激活。
				bool colorPickerOccludes =
					IsColorPickerOccludingPoint(msg.x, msg.y);
				bool penTypeMenuOccludes =
					IsPenTypeMenuOccludingPoint(msg.x, msg.y);
				auto annotationInfoHit = shapeMap[
					BarUISetShapeEnum::DrawAttributeBar_ThicknessAnnotationInfoHit];
				auto overflowInfoHit = shapeMap[
					BarUISetShapeEnum::DrawAttributeBar_ThicknessOverflowInfoHit];
				bool annotationBadgeHover = !colorPickerOccludes
					&& AnnotationTooltipAvailable()
					&& annotationInfoHit
					&& IsPresentedBarVisualHit(barUISet, annotationInfoHit, msg.x, msg.y);
				bool overflowBadgeHover = !colorPickerOccludes
					&& !penTypeMenuOccludes
					&& OverflowTooltipAvailable()
					&& overflowInfoHit
					&& IsPresentedBarVisualHit(barUISet, overflowInfoHit, msg.x, msg.y);
				bool annotationPopupInteractive =
					barState.drawAttributeBar.thicknessAnnotationHover
					|| barState.drawAttributeBar.thicknessAnnotationHoverGrace
					|| barState.drawAttributeBar.thicknessAnnotationPinned;
				bool overflowPopupInteractive =
					barState.drawAttributeBar.thicknessOverflowHover
					|| barState.drawAttributeBar.thicknessOverflowHoverGrace
					|| barState.drawAttributeBar.thicknessOverflowPinned;
				std::uint32_t tooltipHoverMask = 0;
				if (!colorPickerOccludes && AnnotationTooltipAvailable() && annotationPopupInteractive)
					tooltipHoverMask |= BarPanelMask(BarPanelId::AnnotationTooltip);
				if (!colorPickerOccludes && !penTypeMenuOccludes && OverflowTooltipAvailable() && overflowPopupInteractive)
					tooltipHoverMask |= BarPanelMask(BarPanelId::OverflowTooltip);
				const auto tooltipHoverPanel = barUISet.FrontPresentedPanel(msg.x, msg.y, tooltipHoverMask);
				const bool annotationPopupHover = tooltipHoverPanel == static_cast<PanelId>(BarPanelId::AnnotationTooltip);
				const bool overflowPopupHover = tooltipHoverPanel == static_cast<PanelId>(BarPanelId::OverflowTooltip);
				bool tooltipHoverChanged = false;
				tooltipHoverChanged |= UpdateTooltipHover(
					AnnotationTooltipAvailable(),
					annotationBadgeHover || annotationPopupHover,
					barState.drawAttributeBar.thicknessAnnotationHover,
					barState.drawAttributeBar.thicknessAnnotationPinned,
					barState.drawAttributeBar.thicknessAnnotationHoverGrace,
					BarThicknessAnnotationTooltipGraceTimerId);
				tooltipHoverChanged |= UpdateTooltipHover(
					OverflowTooltipAvailable(),
					overflowBadgeHover || overflowPopupHover,
					barState.drawAttributeBar.thicknessOverflowHover,
					barState.drawAttributeBar.thicknessOverflowPinned,
					barState.drawAttributeBar.thicknessOverflowHoverGrace,
					BarThicknessOverflowTooltipGraceTimerId);

				auto sliderHit = shapeMap[
					BarUISetShapeEnum::DrawAttributeBar_ThicknessSliderHit];
				// Overflow 属于 Preview；停在其按钮/浮窗时不能反向触发 Slider。
				bool overflowUiActive = overflowBadgeHover
					|| overflowPopupHover
					|| barState.drawAttributeBar.thicknessOverflowHover
					|| barState.drawAttributeBar.thicknessOverflowHoverGrace
					|| barState.drawAttributeBar.thicknessOverflowPinned;
				bool sliderHover = !colorPickerOccludes
					&& !penTypeMenuOccludes
					&& ThicknessSliderAvailable()
					&& barState.drawAttributeBar.thicknessViewMode
						!= ThicknessViewMode::FineDial
					&& !overflowUiActive
					&& ((sliderHit && IsPresentedBarVisualHit(barUISet, sliderHit, msg.x, msg.y))
						|| IsBarThicknessPreviewPopupHit(
							barUISet, msg.x, msg.y)
						|| IsBarThicknessPrecisionDragHit(
							barUISet, msg.x, msg.y));
				bool sliderHoverChanged = static_cast<bool>(
					barState.drawAttributeBar.thicknessSliderHover)
					!= sliderHover;
				if (sliderHoverChanged)
				{
					barState.drawAttributeBar.thicknessSliderHover = sliderHover;
					if (sliderHover
						&& barState.drawAttributeBar.thicknessViewMode
							== ThicknessViewMode::Preview)
						barState.drawAttributeBar.thicknessViewMode =
							ThicknessViewMode::Slider;
					else if (!sliderHover
						&& barState.drawAttributeBar.thicknessViewMode
							== ThicknessViewMode::Slider
						&& !barState.drawAttributeBar.thicknessSliderPinned
						&& !barState.drawAttributeBar.thicknessSliderPressed
						&& !barState.drawAttributeBar.thicknessSliderDragging)
						barState.drawAttributeBar.thicknessViewMode =
							ThicknessViewMode::Preview;
				}
				if (tooltipHoverChanged || sliderHoverChanged)
					UpdateRendering(false);

				shared_ptr<BarButtonClass> currentHoveredButton;
				// 普通按钮与 More 共用入队时锁存的成功呈现命中。
				if (!barState.fold && !colorPickerOccludes
					&& !penTypeMenuOccludes)
				{
					for (const auto& retainedButton : barButtonSet.buttonList.Snapshot())
					{
						BarButtonClass* temp = retainedButton.get();
						if (!temp || !temp->IsVisible()
							|| temp->preset == BarButtonPresetEnum::Divider
							|| temp->state->state == WidgetState::Disable
							|| temp->state->state == WidgetState::Selected) continue;
						bool isColorSelector = temp->name.enable.tar
							&& temp->name.content.GetTar().substr(0, 7) == L"__color";
						if (isColorSelector) continue; // 颜色块自身就是内容，不把其填充色改成悬停灰色。
						if (HitPresentedButton(*temp, msg))
						{
							currentHoveredButton = retainedButton;
							break;
						}
					}
					if (!currentHoveredButton && barState.moreExpanded)
					{
						BarMoreButtonSnapshotClass hoverSnapshot =
							barButtonSet.GetMoreButtonSnapshot();
						auto FindHoveredMoreButton =
							[&](const vector<shared_ptr<BarButtonClass>>& buttons)
							{
								for (const shared_ptr<BarButtonClass>& button : buttons)
								{
									if (!button || !button->IsVisible()
										|| button->state->state == WidgetState::Disable
										|| button->state->state == WidgetState::Selected)
										continue;
									if (HitPresentedButton(*button, msg))
									{
										currentHoveredButton = button;
										break;
									}
								}
							};
						FindHoveredMoreButton(hoverSnapshot.explicitMore);
						if (!currentHoveredButton)
							FindHoveredMoreButton(hoverSnapshot.forcedOverflow);
					}
				}
				if (currentHoveredButton != hoveredMainBarButton)
				{
					StopMainBarButtonHover(hoveredMainBarButton.get(), false);
					hoveredMainBarButton = currentHoveredButton;
					StartMainBarButtonHover(hoveredMainBarButton.get());
				}

				IndependentHoverTargetEnum currentIndependentButton = IndependentHoverTargetEnum::None;
				if (annotationBadgeHover && IsIndependentHoverAllowed(IndependentHoverTargetEnum::DrawAttributeAnnotationInfo))
					currentIndependentButton = IndependentHoverTargetEnum::DrawAttributeAnnotationInfo;
				else if (overflowBadgeHover && IsIndependentHoverAllowed(IndependentHoverTargetEnum::DrawAttributeOverflowInfo))
					currentIndependentButton = IndependentHoverTargetEnum::DrawAttributeOverflowInfo;
				if (currentIndependentButton == IndependentHoverTargetEnum::None
					&& !colorPickerOccludes && !penTypeMenuOccludes && barState.drawAttribute && !barState.fold)
				{
					for (size_t i = 0; i < barUISet.drawAttributeSwatchFeedback.size(); ++i)
					{
						auto swatch = shapeMap[static_cast<BarUISetShapeEnum>(
							static_cast<int>(BarUISetShapeEnum::DrawAttributeBar_ColorSelect1) + i)];
						if (swatch && IsPresentedBarVisualHit(barUISet, swatch, msg.x, msg.y))
						{
							currentIndependentButton = static_cast<IndependentHoverTargetEnum>(
								static_cast<int>(IndependentHoverTargetEnum::DrawAttributeColorSelect1) + i);
							break;
						}
					}
					if (currentIndependentButton == IndependentHoverTargetEnum::None
						&& IsIndependentHoverAllowed(IndependentHoverTargetEnum::DrawAttributeColorPickerEntry))
					{
						auto swatch = shapeMap[BarUISetShapeEnum::DrawAttributeBar_ColorSelect12];
						if (swatch && IsPresentedBarVisualHit(barUISet, swatch, msg.x, msg.y))
							currentIndependentButton = IndependentHoverTargetEnum::DrawAttributeColorPickerEntry;
					}
				}
				if (currentIndependentButton == IndependentHoverTargetEnum::None
					&& !colorPickerOccludes && IsIndependentHoverAllowed(
					IndependentHoverTargetEnum::DrawAttributePenTypeFreeLine))
				{
					auto freeLine = shapeMap[
						BarUISetShapeEnum::DrawAttributeBar_PenTypeMenuFreeLine];
					if (freeLine && IsPresentedBarVisualHit(barUISet, freeLine, msg.x, msg.y))
						currentIndependentButton = IndependentHoverTargetEnum::
							DrawAttributePenTypeFreeLine;
				}
				if (currentIndependentButton == IndependentHoverTargetEnum::None
					&& !colorPickerOccludes && !penTypeMenuOccludes
					&& IsIndependentHoverAllowed(
						IndependentHoverTargetEnum::DrawAttributePenTypeExtension))
				{
					auto extension = shapeMap[
						BarUISetShapeEnum::DrawAttributeBar_PenTypeExtensionHit];
					if (extension && IsPresentedBarVisualHit(barUISet, extension, msg.x, msg.y))
						currentIndependentButton = IndependentHoverTargetEnum::
							DrawAttributePenTypeExtension;
				}
				if (currentIndependentButton == IndependentHoverTargetEnum::None
					&& !penTypeMenuOccludes
					&& IsIndependentHoverAllowed(IndependentHoverTargetEnum::MoreClose))
				{
					auto moreClose = shapeMap[BarUISetShapeEnum::MorePanelCloseHit];
					if (moreClose && IsPresentedBarVisualHit(barUISet, moreClose, msg.x, msg.y))
						currentIndependentButton = IndependentHoverTargetEnum::MoreClose;
				}
				if (currentIndependentButton == IndependentHoverTargetEnum::None
					&& ColorPickerAvailable() && barState.drawAttributeBar.colorPickerOpen)
				{
					auto colorPickerCloseHit = barUISet.colorPicker.Shape(ColorPickerPart::Close);
					auto colorPickerToneHit = barUISet.colorPicker.Shape(ColorPickerPart::Tone);
					if (IsIndependentHoverAllowed(
						IndependentHoverTargetEnum::DrawAttributeColorPickerClose)
						&& colorPickerCloseHit
						&& IsPresentedBarVisualHit(barUISet, colorPickerCloseHit, msg.x, msg.y))
					{
						currentIndependentButton =
							IndependentHoverTargetEnum::DrawAttributeColorPickerClose;
					}
					else if (IsIndependentHoverAllowed(
						IndependentHoverTargetEnum::DrawAttributeColorPickerTone)
						&& colorPickerToneHit
						&& IsPresentedBarVisualHit(barUISet, colorPickerToneHit, msg.x, msg.y))
					{
						currentIndependentButton =
							IndependentHoverTargetEnum::DrawAttributeColorPickerTone;
					}
				}
				if (currentIndependentButton == IndependentHoverTargetEnum::None
					&& barState.drawAttribute && !colorPickerOccludes
					&& !penTypeMenuOccludes)
				{
				// 两个浮窗允许覆盖，按绘制顺序优先命中上层的标注帮助浮窗。
				auto overflowClose = shapeMap[
					BarUISetShapeEnum::DrawAttributeBar_ThicknessOverflowPopupCloseHit];
				auto annotationClose = shapeMap[
					BarUISetShapeEnum::DrawAttributeBar_ThicknessAnnotationPopupCloseHit];
				if (IsIndependentHoverAllowed(
					IndependentHoverTargetEnum::DrawAttributeAnnotationClose)
					&& annotationClose
					&& IsPresentedBarVisualHit(barUISet, annotationClose, msg.x, msg.y))
				{
					currentIndependentButton =
						IndependentHoverTargetEnum::DrawAttributeAnnotationClose;
				}
				else if (IsIndependentHoverAllowed(
					IndependentHoverTargetEnum::DrawAttributeOverflowClose)
					&& overflowClose
					&& IsPresentedBarVisualHit(barUISet, overflowClose, msg.x, msg.y))
				{
					currentIndependentButton =
						IndependentHoverTargetEnum::DrawAttributeOverflowClose;
				}

				const BarUISetShapeEnum presetShapes[] =
				{
					BarUISetShapeEnum::DrawAttributeBar_ThicknessFine,
					BarUISetShapeEnum::DrawAttributeBar_ThicknessMedium,
					BarUISetShapeEnum::DrawAttributeBar_ThicknessCoarse,
				};
				for (size_t i = 0;
					currentIndependentButton == IndependentHoverTargetEnum::None
						&& i < 3;
					++i)
				{
					auto target = static_cast<IndependentHoverTargetEnum>(
						static_cast<int>(
							IndependentHoverTargetEnum::DrawAttributeThicknessFine)
						+ static_cast<int>(i));
					auto obj = shapeMap[presetShapes[i]];
					if (IsIndependentHoverAllowed(target)
						&& obj && IsPresentedBarVisualHit(barUISet, obj, msg.x, msg.y))
					{
						currentIndependentButton = target;
						break;
					}
				}
				if (currentIndependentButton == IndependentHoverTargetEnum::None)
				{
					auto obj =
						shapeMap[BarUISetShapeEnum::DrawAttributeBar_ThicknessAdjust];
					if (IsIndependentHoverAllowed(
						IndependentHoverTargetEnum::DrawAttributeThicknessAdjust)
						&& obj && IsPresentedBarVisualHit(barUISet, obj, msg.x, msg.y))
						currentIndependentButton =
							IndependentHoverTargetEnum::DrawAttributeThicknessAdjust;
				}
				if (currentIndependentButton == IndependentHoverTargetEnum::None)
				{
					if (auto obj = shapeMap[BarUISetShapeEnum::DrawAttributeBar_Laser];
						obj && IsPresentedBarVisualHit(barUISet, obj, msg.x, msg.y))
					{
						currentIndependentButton =
							IndependentHoverTargetEnum::DrawAttributeLaser;
					}
					else if (auto obj = shapeMap[BarUISetShapeEnum::DrawAttributeBar_Brush1];
					stateMode.Pen.ModeSelect != PenModeSelectEnum::IdtPenHardPen
					&& obj && IsPresentedBarVisualHit(barUISet, obj, msg.x, msg.y))
					{
						currentIndependentButton =
							IndependentHoverTargetEnum::DrawAttributeBrush;
					}
					else if (auto obj = shapeMap[BarUISetShapeEnum::DrawAttributeBar_SoftPen];
						stateMode.Pen.ModeSelect != PenModeSelectEnum::IdtPenSoftPen
						&& obj && IsPresentedBarVisualHit(barUISet, obj, msg.x, msg.y))
					{
						currentIndependentButton =
							IndependentHoverTargetEnum::DrawAttributeSoftPen;
					}
					else if (auto obj =
						shapeMap[BarUISetShapeEnum::DrawAttributeBar_Highlight1];
						stateMode.Pen.ModeSelect != PenModeSelectEnum::IdtPenHighlighter1
						&& obj && IsPresentedBarVisualHit(barUISet, obj, msg.x, msg.y))
					{
						currentIndependentButton =
							IndependentHoverTargetEnum::DrawAttributeHighlight;
					}
				}
			}
			if (currentIndependentButton != hoveredIndependentButton)
			{
				StopIndependentHover(hoveredIndependentButton, false);
				hoveredIndependentButton = currentIndependentButton;
				StartIndependentHover(hoveredIndependentButton);
			}
		}
		return BarInteractionStageResult::PassThrough;
	}

	void ToggleDrawColorPicker()
	{
		if (barState.drawAttributeBar.colorPickerOpen)
			CloseColorPicker(false);
		else
		{
			ClosePenTypeMenu();
			CloseDrawAttributeTooltips();
			CloseThicknessSlider(true);
			barState.drawAttributeBar.colorPickerForGeometry = false;
			barState.drawAttributeBar.colorPickerOpen = true;
			ProjectCurrentColorPickerPoint();
		}
	}

	InteractionTask<BarInteractionStageResult> HandleColorPickerPointerStage()
	{
			bool continueFlag = true;

			// 面板外按下先收起，再把同一次点击继续交给绘制属性或主栏控件。
			if (continueFlag && msg.message == WM_LBUTTONDOWN
				&& ColorPickerAvailable()
				&& barState.drawAttributeBar.colorPickerOpen)
			{
				auto customSwatch = shapeMap[
					BarUISetShapeEnum::DrawAttributeBar_ColorSelect12];
				bool insidePicker = barUISet.IsPresentedPanelAt(BarPanelId::ColorPicker, msg.x, msg.y);
				bool insideEntry = customSwatch && IsPresentedBarVisualHit(barUISet, customSwatch, msg.x, msg.y);
				if (!insidePicker && !insideEntry)
				{
					CloseColorPicker(false);
					UpdateRendering(false);
				}
			}

			// 颜色面板位于最上层；面板内部阻止点击穿透，入口和 X 可主动关闭。
			if (continueFlag && ColorPickerAvailable()
				&& barState.drawAttributeBar.colorPickerOpen)
			{
				auto pickerPalette = barUISet.colorPicker.Shape(ColorPickerPart::Palette);
				auto pickerTone = barUISet.colorPicker.Shape(ColorPickerPart::Tone);
				auto pickerClose = barUISet.colorPicker.Shape(ColorPickerPart::Close);

    if ((pickerClose && IsPresentedBarVisualHit(barUISet, pickerClose, msg.x, msg.y)) || (pickerTone && IsPresentedBarVisualHit(barUISet, pickerTone, msg.x, msg.y)))
    {
     continueFlag = false;
     if (msg.message == WM_LBUTTONDOWN)
     {
      StopIndependentHover(hoveredIndependentButton, true, true); hoveredIndependentButton = IndependentHoverTargetEnum::None;
      const auto part = IsPresentedBarVisualHit(barUISet, pickerClose, msg.x, msg.y) ? ColorPickerPart::Close : ColorPickerPart::Tone;
      const auto visual = part == ColorPickerPart::Close ? pickerClose : pickerTone;
      barUISet.colorPicker.ButtonInput(ButtonPointerEvent::Down, part); UpdateRendering(false);
      while (true)
      {
       if (!(co_await AwaitNextBarInteractionMessage(msg, EM_MOUSE, floating_window))) { barUISet.colorPicker.Cancel(); co_return BarInteractionStageResult::Shutdown; }
       if (IsBarPointerCancelMessage(msg)) { barUISet.colorPicker.ButtonInput(ButtonPointerEvent::Cancel, ColorPickerPart::Outside); break; }
       const bool inside = IsPresentedBarVisualHit(barUISet, visual, msg.x, msg.y);
       const auto result = barUISet.colorPicker.ButtonInput(!msg.lbutton ? ButtonPointerEvent::Up : ButtonPointerEvent::Move, inside ? part : ColorPickerPart::Outside);
       if (result.activate) {
        barUISet.colorPicker.Activate(part);
        if (part == ColorPickerPart::Tone) ProjectCurrentColorPickerPoint();
       }
       if (!inside || !msg.lbutton) break;
      }
      barUISet.colorPicker.ButtonInput(ButtonPointerEvent::Cancel, ColorPickerPart::Outside);
      UpdateRendering(false); SuppressHoverUntilPointerMove(); ClearBarInteractionMessages(barUISet, EM_MOUSE, floating_window);
     }
    }
				else if (pickerPalette && IsPresentedBarVisualHit(barUISet, pickerPalette, msg.x, msg.y))
				{
					continueFlag = false;
					(void)co_await RunColorPickerPointerGesture(msg);
				}
				else if (barUISet.IsPresentedPanelAt(BarPanelId::ColorPicker, msg.x, msg.y))
				{
					// 面板正文阻止点击穿透；面板外则维持既有主栏交互。
					continueFlag = false;
				}
			}

			if (continueFlag && ColorPickerAvailable())
			{
				auto customSwatch = shapeMap[
					BarUISetShapeEnum::DrawAttributeBar_ColorSelect12];
				if (customSwatch && IsPresentedBarVisualHit(barUISet, customSwatch, msg.x, msg.y))
				{
					continueFlag = false;
					if (msg.message == WM_LBUTTONDOWN)
					{
						ButtonPointerState pointer;
						barUISet.interaction->BarColorPickerEntryPressed = pointer.Update(ButtonPointerEvent::Down, 1).pressed != 0;
						StopIndependentHover(hoveredIndependentButton, true, true);
						hoveredIndependentButton = IndependentHoverTargetEnum::None;
						UpdateRendering(false);
						while (true)
						{
							if (!(co_await AwaitNextBarInteractionMessage(
								msg, EM_MOUSE, floating_window)))
							{
								co_return BarInteractionStageResult::Shutdown;
							}
							const auto result = pointer.Update(IsBarPointerCancelMessage(msg)
								? ButtonPointerEvent::Cancel
								: (!msg.lbutton ? ButtonPointerEvent::Up : ButtonPointerEvent::Move),
								IsPresentedBarVisualHit(barUISet, customSwatch, msg.x, msg.y) ? 1 : 0);
							barUISet.interaction->BarColorPickerEntryPressed = result.pressed != 0;
							if (!result.pressed && !result.activate) break;
							if (result.activate)
							{
								ToggleDrawColorPicker();
								UpdateRendering(false);
								break;
							}
						}
						barUISet.interaction->BarColorPickerEntryPressed = false;
						UpdateRendering(false);
						SuppressHoverUntilPointerMove();
						ClearBarInteractionMessages(barUISet,
							EM_MOUSE, floating_window);
					}
				}
			}
			co_return continueFlag
				? BarInteractionStageResult::PassThrough
				: BarInteractionStageResult::Consumed;
	}

	InteractionTask<BarInteractionStageResult> HandleOverlayPointerStage()
	{
			bool continueFlag = true;

			// 提示控件位于顶层，固定浮窗必须先于下方主栏和属性栏消费点击。
			struct ThicknessTooltipInteraction
			{
				BarUISetShapeEnum infoHit;
				BarPanelId panel;
				BarUISetShapeEnum closeHit;
				IdtAtomic<bool>* hover;
				IdtAtomic<bool>* hoverGrace;
				IdtAtomic<bool>* pinned;
				IdtAtomic<bool>* pressed;
				UINT_PTR hoverGraceTimerId;
				bool available;
			};
			ThicknessTooltipInteraction tooltipInteractions[] =
			{
				{
					BarUISetShapeEnum::DrawAttributeBar_ThicknessAnnotationInfoHit,
					BarPanelId::AnnotationTooltip,
					BarUISetShapeEnum::DrawAttributeBar_ThicknessAnnotationPopupCloseHit,
					&barState.drawAttributeBar.thicknessAnnotationHover,
					&barState.drawAttributeBar.thicknessAnnotationHoverGrace,
					&barState.drawAttributeBar.thicknessAnnotationPinned,
					&barState.drawAttributeBar.thicknessAnnotationClosePress,
					BarThicknessAnnotationTooltipGraceTimerId,
					AnnotationTooltipAvailable(),
				},
				{
					BarUISetShapeEnum::DrawAttributeBar_ThicknessOverflowInfoHit,
					BarPanelId::OverflowTooltip,
					BarUISetShapeEnum::DrawAttributeBar_ThicknessOverflowPopupCloseHit,
					&barState.drawAttributeBar.thicknessOverflowHover,
					&barState.drawAttributeBar.thicknessOverflowHoverGrace,
					&barState.drawAttributeBar.thicknessOverflowPinned,
					&barState.drawAttributeBar.thicknessOverflowClosePress,
					BarThicknessOverflowTooltipGraceTimerId,
					OverflowTooltipAvailable(),
				},
			};

			for (auto& tooltip : tooltipInteractions)
			{
				auto closeHit = shapeMap[tooltip.closeHit];
				if (!continueFlag || !tooltip.available
					|| !static_cast<bool>(*tooltip.pinned) || !closeHit
					|| !IsPresentedBarVisualHit(barUISet, closeHit, msg.x, msg.y))
					continue;

				continueFlag = false;
				if (msg.message == WM_LBUTTONDOWN)
				{
					CancelTooltipHoverGrace(
						*tooltip.hoverGrace, tooltip.hoverGraceTimerId);
					ButtonPointerState pointer;
					*tooltip.pressed = pointer.Update(ButtonPointerEvent::Down, 1).pressed != 0;
					StopIndependentHover(
						hoveredIndependentButton, true, true);
					hoveredIndependentButton =
						IndependentHoverTargetEnum::None;
					UpdateRendering(false);
					while (true)
					{
						if (!(co_await AwaitNextBarInteractionMessage(
							msg, EM_MOUSE, floating_window)))
						{
							co_return BarInteractionStageResult::Shutdown;
						}
						const auto result = pointer.Update(IsBarPointerCancelMessage(msg)
							? ButtonPointerEvent::Cancel
							: (!msg.lbutton ? ButtonPointerEvent::Up : ButtonPointerEvent::Move),
							IsPresentedBarVisualHit(barUISet, closeHit, msg.x, msg.y) ? 1 : 0);
						*tooltip.pressed = result.pressed != 0;
						if (result.activate)
						{
							*tooltip.pinned = false;
							*tooltip.hover = false;
							break;
						}
						if (!result.pressed) break;
					}
					*tooltip.pressed = false;
					UpdateRendering(false);
					SuppressHoverUntilPointerMove();
					ClearBarInteractionMessages(barUISet, EM_MOUSE, floating_window);
				}
			}

			for (auto& tooltip : tooltipInteractions)
			{
				auto infoHit = shapeMap[tooltip.infoHit];
				if (!continueFlag || !tooltip.available || !infoHit
					|| !IsPresentedBarVisualHit(barUISet, infoHit, msg.x, msg.y))
					continue;

				continueFlag = false;
				if (msg.message == WM_LBUTTONDOWN)
				{
					CancelTooltipHoverGrace(
						*tooltip.hoverGrace, tooltip.hoverGraceTimerId);
					auto& feedback = barUISet.drawAttributeInfoFeedback[&tooltip - tooltipInteractions];
					ButtonPointerState pointer;
					feedback.pressed = pointer.Update(ButtonPointerEvent::Down, 1).pressed != 0;
					StopIndependentHover(hoveredIndependentButton, true, true);
					hoveredIndependentButton = IndependentHoverTargetEnum::None;
					UpdateRendering(false);
					while (true)
					{
						if (!(co_await AwaitNextBarInteractionMessage(
							msg, EM_MOUSE, floating_window)))
						{
							co_return BarInteractionStageResult::Shutdown;
						}
						const auto result = pointer.Update(IsBarPointerCancelMessage(msg)
							? ButtonPointerEvent::Cancel
							: (!msg.lbutton ? ButtonPointerEvent::Up : ButtonPointerEvent::Move),
							IsPresentedBarVisualHit(barUISet, infoHit, msg.x, msg.y) ? 1 : 0);
						feedback.pressed = result.pressed != 0;
						if (result.pressed || result.activate)
						{
							if (result.activate)
							{
								*tooltip.pinned = true;
								// 悬停浮窗已经稳定时没有进度动画，固定后强制补一帧显示关闭按钮。
								barUISet.frameSignals.renderOnceFlag = true;
								break;
							}
						}
						else break;
					}
					feedback.pressed = false;
					// 固定态接管可见性；拖出取消时也清掉本次 hover。
					*tooltip.hover = false;
					UpdateRendering(false);
					SuppressHoverUntilPointerMove();
					ClearBarInteractionMessages(barUISet, EM_MOUSE, floating_window);
				}
			}

			std::uint32_t tooltipMask = 0;
			for (const auto& tooltip : tooltipInteractions)
				if (tooltip.available && (static_cast<bool>(*tooltip.pinned) || static_cast<bool>(*tooltip.hover)))
					tooltipMask |= BarPanelMask(tooltip.panel);
			// 成员命中已经处理；可用浮窗内的留白统一由叠层消费。
			if (continueFlag && barUISet.FrontPresentedPanel(msg.x, msg.y, tooltipMask)) continueFlag = false;

			// 菜单外点击先退场，但不吞掉同一条消息，让下层控件继续处理。
			if (continueFlag && msg.message == WM_LBUTTONDOWN
				&& barState.drawAttributeBar.penTypeMenuOpen)
			{
				auto menu = shapeMap[
					BarUISetShapeEnum::DrawAttributeBar_PenTypeMenu];
				auto entry = shapeMap[
					BarUISetShapeEnum::DrawAttributeBar_PenTypeExtensionHit];
				bool insideMenu = menu && IsPresentedBarVisualHit(barUISet, menu, msg.x, msg.y);
				bool insideEntry = entry && IsPresentedBarVisualHit(barUISet, entry, msg.x, msg.y);
				if (!insideMenu && !insideEntry)
				{
					ClosePenTypeMenu();
					UpdateRendering(false);
				}
			}

			if (continueFlag && barState.drawAttributeBar.penTypeMenuOpen)
			{
				auto menu = shapeMap[
					BarUISetShapeEnum::DrawAttributeBar_PenTypeMenu];
				auto freeLine = shapeMap[
					BarUISetShapeEnum::DrawAttributeBar_PenTypeMenuFreeLine];
				auto annotationLine = shapeMap[
					BarUISetShapeEnum::DrawAttributeBar_PenTypeMenuAnnotationLine];
				bool insideFreeLine = freeLine && IsPresentedBarVisualHit(barUISet, freeLine, msg.x, msg.y);
				bool insideAnnotationLine = annotationLine && IsPresentedBarVisualHit(barUISet, annotationLine, msg.x, msg.y);
				bool insideMenu = menu && IsPresentedBarVisualHit(barUISet, menu, msg.x, msg.y);
				if (insideFreeLine)
				{
					continueFlag = false;
					if (msg.message == WM_LBUTTONDOWN)
					{
						ButtonPointerState pointer;
						barState.drawAttributeBar.penTypeFreeLinePress =
							pointer.Update(ButtonPointerEvent::Down, 1).pressed != 0;
						StopIndependentHover(
							hoveredIndependentButton, true, true);
						hoveredIndependentButton =
							IndependentHoverTargetEnum::None;
						UpdateRendering(false);
						bool clickCompleted = false;
						while (true)
						{
							if (!(co_await AwaitNextBarInteractionMessage(
								msg, EM_MOUSE, floating_window)))
							{
								co_return BarInteractionStageResult::Shutdown;
							}
							const auto result = pointer.Update(IsBarPointerCancelMessage(msg)
								? ButtonPointerEvent::Cancel
								: (!msg.lbutton ? ButtonPointerEvent::Up : ButtonPointerEvent::Move),
								IsPresentedBarVisualHit(barUISet, freeLine, msg.x, msg.y) ? 1 : 0);
							barState.drawAttributeBar.penTypeFreeLinePress = result.pressed != 0;
							if (result.activate)
							{
								clickCompleted = true;
								ClosePenTypeMenu();
								break;
							}
							if (!result.pressed) break;
						}
						barState.drawAttributeBar.penTypeFreeLinePress = false;
						UpdateRendering(false);
						if (clickCompleted) SuppressHoverUntilPointerMove();
						ClearBarInteractionMessages(barUISet,
							EM_MOUSE, floating_window);
					}
				}
				else if (insideAnnotationLine || insideMenu)
				{
					// 标注线当前禁用；菜单正文和空白区域均阻止穿透。
					continueFlag = false;
				}
			}
			co_return continueFlag
				? BarInteractionStageResult::PassThrough
				: BarInteractionStageResult::Consumed;
	}

	InteractionTask<BarInteractionStageResult> HandleMorePointerStage()
	{
			bool continueFlag = true;

			// 更多浮层视觉位于主栏下层，但展开后命中优先于主栏；外部点击关闭后继续处理原点击。
			if (continueFlag && barState.moreExpanded)
			{
				auto moreClose = shapeMap[BarUISetShapeEnum::MorePanelCloseHit];
				BarButtonClass* moreButton = barButtonSet.GetMoreButton();
				BarMoreButtonSnapshotClass moreSnapshot =
					barButtonSet.GetMoreButtonSnapshot();
				bool pointerInPanel = barUISet.FrontPresentedPanel(msg.x, msg.y,
					BarPanelMask(BarPanelId::More) | BarPanelMask(BarPanelId::Main)) == static_cast<PanelId>(BarPanelId::More);
				bool pointerInMoreButton = moreButton
					&& HitPresentedButton(*moreButton, msg);

				if (moreClose && IsPresentedBarVisualHit(barUISet, moreClose, msg.x, msg.y))
				{
					continueFlag = false;
					if (msg.message == WM_LBUTTONDOWN)
					{
						ButtonPointerState pointer;
						barState.moreClosePress = pointer.Update(ButtonPointerEvent::Down, 1).pressed != 0;
						StopIndependentHover(hoveredIndependentButton, true, true);
						hoveredIndependentButton = IndependentHoverTargetEnum::None;
						UpdateRendering(false);
						while (true)
						{
							if (!(co_await AwaitNextBarInteractionMessage(
								msg, EM_MOUSE, floating_window)))
							{
								co_return BarInteractionStageResult::Shutdown;
							}
							const auto result = pointer.Update(IsBarPointerCancelMessage(msg)
								? ButtonPointerEvent::Cancel
								: (!msg.lbutton ? ButtonPointerEvent::Up : ButtonPointerEvent::Move),
								IsPresentedBarVisualHit(barUISet, moreClose, msg.x, msg.y) ? 1 : 0);
							barState.moreClosePress = result.pressed != 0;
							if (result.activate)
							{
								barState.moreExpanded = false;
								break;
							}
							if (!result.pressed) break;
						}
						barState.moreClosePress = false;
						UpdateRendering(false);
						SuppressHoverUntilPointerMove();
						ClearBarInteractionMessages(barUISet, EM_MOUSE, floating_window);
					}
				}
				else
				{
					vector<shared_ptr<BarButtonClass>> moreButtons;
					moreButtons.reserve(moreSnapshot.explicitMore.size()
						+ moreSnapshot.forcedOverflow.size());
					moreButtons.insert(moreButtons.end(),
						moreSnapshot.explicitMore.begin(), moreSnapshot.explicitMore.end());
					moreButtons.insert(moreButtons.end(),
						moreSnapshot.forcedOverflow.begin(), moreSnapshot.forcedOverflow.end());
					for (const shared_ptr<BarButtonClass>& button : moreButtons)
					{
						if (!button || !button->IsVisible()
							|| button->state->state == WidgetState::Disable
							|| !HitPresentedButton(*button, msg)) continue;
						continueFlag = false;
						if (msg.message == WM_LBUTTONDOWN)
						{
							const auto pressGeneration = PressLayoutGeneration();
							PointerGestureRecognizer pointerGesture;
							const auto pointerIdentity = reinterpret_cast<std::uintptr_t>(button.get());
							(void)pointerGesture.Update({ButtonPointerEvent::Down, InteractionClock::now(), 0, 0, pointerIdentity});
							PressMainBarButtonContinuingHover(button);
							hoveredMainBarButton = nullptr;
							UpdateRendering(false);
							while (true)
							{
								if (!(co_await AwaitNextBarInteractionMessage(
									msg, EM_MOUSE, floating_window)))
								{
									SetButtonPressed(button, false);
									co_return BarInteractionStageResult::Shutdown;
								}
								if (IsBarPointerCancelMessage(msg)) break;
								const auto pointer = pointerGesture.Update({msg.message == WM_LBUTTONUP
									? ButtonPointerEvent::Up : ButtonPointerEvent::Move, InteractionClock::now(), 0, 0,
									HitPresentedButton(*button, msg) ? pointerIdentity : 0});
								if (HasButtonGesture(pointer, GestureKind::Cancelled, pointerIdentity)) break;
								if (msg.message == WM_LBUTTONUP && HasButtonGesture(pointer, GestureKind::Click, pointerIdentity))
								{
									// 按住期间布局已重载（即使实例被复用）或实例已被删除，都不执行动作。
									if (!barButtonSet.IsActiveLayoutButton(button, true)
										|| barButtonSet.LayoutGeneration() != pressGeneration) break;
									// 默认先收起再执行，避免动作打开新窗口时浮层残留。
									if (button->closeMoreAfterAction)
										barState.moreExpanded = false;
									if (button->clickFunc)
										(void)barUISet.DispatchButtonAction(*button);
									break;
								}
							}
							SetButtonPressed(button, false);
							UpdateRendering(false);
							SuppressHoverUntilPointerMove();
							ClearBarInteractionMessages(barUISet, EM_MOUSE, floating_window);
						}
						break;
					}
				}

				if (continueFlag && pointerInPanel)
					continueFlag = false;
				else if (continueFlag && !pointerInMoreButton
					&& (msg.message == WM_LBUTTONDOWN
						|| msg.message == WM_RBUTTONDOWN))
				{
					barState.moreExpanded = false;
					UpdateRendering(false);
				}
			}
			co_return continueFlag
				? BarInteractionStageResult::PassThrough
				: BarInteractionStageResult::Consumed;
	}

	// 展开/收起主栏。双击保护由调用方先占用。
	void ToggleMainFold()
	{
		if (barState.fold)
		{
			barState.fold = false;
			// 展开完成后由渲染线程按最终联合外框无提示判定自动居中。
			barUISet.RequestBottomDockCenterAfterExpand();
		}
		else
		{
			barState.fold = true;
			barUISet.ClearBottomDockCenterForFold();
			barState.moreExpanded = false;
			CloseThicknessSlider(true);
			CloseColorPicker(true);
		}
		UpdateRendering();
	}

	// 开合“更多”，双击保护内返回假。
	bool ToggleMore()
	{
		if (!barUISet.TryBeginToggle(BarToggleChannel::More)) return false;
		const bool opening = !static_cast<bool>(barState.moreExpanded);
		if (opening) barUISet.PanelOpening();
		barState.moreExpanded = opening;
		return true;
	}

	InteractionTask<BarInteractionStageResult> HandleMainButtonAndBarPointerStage()
	{
			bool continueFlag = true;
			const short rigidMessageX = msg.x;
			const short rigidMessageY = msg.y;
			int visualMessageX = rigidMessageX;
			int visualMessageY = rigidMessageY;
			ExMessage gripMessage = msg;
			POINT gripVisualPoint{};
			const POINT gripLogicalPoint =
				barUISet.BottomDockGripHitTestPointFromRigid(
					POINT{ rigidMessageX, rigidMessageY }, &gripVisualPoint);
			gripMessage.x = static_cast<short>(clamp(
				static_cast<int>(gripLogicalPoint.x),
				static_cast<int>(SHRT_MIN), static_cast<int>(SHRT_MAX)));
			gripMessage.y = static_cast<short>(clamp(
				static_cast<int>(gripLogicalPoint.y),
				static_cast<int>(SHRT_MIN), static_cast<int>(SHRT_MAX)));
			visualMessageX = gripVisualPoint.x;
			visualMessageY = gripVisualPoint.y;

			// 普通主栏控件继续使用主体逆映射，主按钮单独使用刚性抓手逆映射。
			ApplyBarBottomDockBodyHitTestFromRigid(barUISet,
				msg, nullptr, nullptr);

			// 主按钮
			if (auto obj = superellipseMap[BarUISetSuperellipseEnum::MainButton]; continueFlag && barUISet.policy.showMainButton && IsPresentedBarVisualHit(barUISet, obj, gripMessage.x, gripMessage.y))
			{
				continueFlag = false;
				if (msg.message == WM_LBUTTONDOWN)
				{
					if (!Inkeys::UI::Bar::PermitAuthorizedFixtureAction(Inkeys::UI::UI3::Ui3FiniteScene::MainFold,
						Inkeys::UI::Bar::Ui3FixtureActionPoint::Down)) co_return BarInteractionStageResult::Shutdown;
					// Seek 需要按下时的真实视觉坐标，不能把主体逆形变坐标当作抓取点。
					ExMessage seekMessage = msg;
					seekMessage.x = static_cast<short>(clamp(
						visualMessageX, static_cast<int>(SHRT_MIN),
						static_cast<int>(SHRT_MAX)));
					seekMessage.y = static_cast<short>(clamp(
						visualMessageY, static_cast<int>(SHRT_MIN),
						static_cast<int>(SHRT_MAX)));
					const BarSeekResult seekResult = co_await Seek(seekMessage);
					// 不可拖布局下 Seek 于按下即返回，点击按下即激活；可拖布局在抬笔时激活，点击与拖动都震，取消不震。
					if (seekResult.allowClick || seekResult.released) Inkeys::UI::UI3::NotifyActivation();
					// 小尺寸状态文字展示中：点击变宽的主按钮即收起该状态，不折叠主栏；拖动不受影响。
					if (seekResult.allowClick && !barUISet.interaction->routed.load()
						&& barUISet.statusIndicator.ConsumeCompactMainClick(barUISet))
					{
					}
					else if (seekResult.allowClick)
					{
						if (!Inkeys::UI::Bar::PermitAuthorizedFixtureAction(Inkeys::UI::UI3::Ui3FiniteScene::MainFold,
							Inkeys::UI::Bar::Ui3FixtureActionPoint::Commit)) co_return BarInteractionStageResult::Shutdown;
						// 奇数publication必须先于coalescer及第一业务写，默认无probe不工作。
						Inkeys::UI::UI3::Ui3FiniteMutationScope finiteMutation(Inkeys::UI::UI3::Ui3FiniteScene::MainFold);
						if (barUISet.TryBeginToggle(BarToggleChannel::Main))
						{
							finiteMutation.MarkBusinessAccepted();
							mainButtonClickPulseSerial.fetch_add(
								1, std::memory_order_relaxed);
							finiteMutation.ObserveBusinessWrite();
							ToggleMainFold();
						}
						else finiteMutation.FinishRejected(Inkeys::UI::UI3::Ui3FiniteStatus::RejectedByBusiness,
							Inkeys::UI::UI3::Ui3BusinessWriteWitness::NoBusinessWrite);
					}
					SuppressHoverUntilPointerMove();

					ClearBarInteractionMessages(barUISet, EM_MOUSE, floating_window);
				}
				PointerGestureRecognizer secondaryGesture;
				const auto secondary = secondaryGesture.Update({msg.message == WM_RBUTTONDOWN
					? ButtonPointerEvent::Down : ButtonPointerEvent::Move, InteractionClock::now(), 0, 0, 1, GestureButton::Secondary});
				if (HasButtonGesture(secondary, GestureKind::SecondaryClick, 1) && Inkeys::config.UI.Bar.RightClickClose)
				{
					const auto identity = CurrentWorkerContext(barUISet)->action.value_or(CaptureBarAction(barUISet, {}));
					co_await RunInteractionBusiness(barUISet, [owner = &barUISet, identity, cancellation = InteractionBusinessCancellation(barUISet)]() -> bool
					{
					I18n::TextSnapshot localized;
					if (!I18n::capture({ I18nKey.Dialogs.Common.TipsTitle, I18nKey.Dialogs.CloseInkeys.Body,
						I18nKey.Dialogs.Common.OK, I18nKey.Dialogs.Common.Cancel }, localized))
						localized.text = { L"Inkeys Tips", L"Close Inkeys?", L"OK", L"Cancel" };
					const auto& title = localized.text[0]; const auto& body = localized.text[1];
					const auto& okLabel = localized.text[2]; const auto& cancelLabel = localized.text[3];
					auto request = Inkeys::UI::MessageBox::MakeOkCancelRequest(
						title.c_str(), body.c_str());
					request.language = localized.language;
					request.cancellation = cancellation;
					request.labels.ok = okLabel.c_str();
					request.labels.cancel = cancelLabel.c_str();
					request.owner = floating_window;
					request.requireOwner = true;
					request.fallback.owner = floating_window;
					request.fallback.modality =
						Inkeys::UI::MessageBox::SystemModality::System;
					// 模态禁用会取消指针协程；明确确认后的退出由本次业务请求负责提交。
					return RunMainCloseConfirmation(cancellation,
						[&] { return Inkeys::UI::MessageBox::Show(request); }, [&] { if (BarActionCurrent(*owner, identity, "close-program")) CloseProgram(); });
					});

					ClearBarInteractionMessages(barUISet, EM_MOUSE, floating_window);
				}
			}

			// 按钮
			if (continueFlag)
			{
				// 特殊体质：按钮
				const auto mainButtons = barButtonSet.buttonList.Snapshot();
				for (const auto& retainedButton : mainButtons)
				{
					BarButtonClass* temp = retainedButton.get();
					if (temp == nullptr || !temp->IsVisible()
						|| temp->preset == BarButtonPresetEnum::Divider
						|| temp->state->state == WidgetState::Disable) continue;

					// 双击第二击仍归属于第一击按钮，避免动画中按钮位移导致命中丢失。
					// 首击之后布局已重载（含暂停期间）时不续接：旧位置可能已不是这个按钮。
					bool doubleClickContinuation = msg.message == WM_LBUTTONDBLCLK
						&& retainedButton == lastClickedMainBarButton.lock()
						&& !barButtonSet.LayoutHitSuspended()
						&& barButtonSet.LayoutGeneration() == lastClickedLayoutGeneration;
					if (HitPresentedButton(*temp, msg) || doubleClickContinuation)
					{
						continueFlag = false;
						// 跨实例双击保护：对面主栏刚发出白板进入/退出时，双击间隔内落在那一击附近的按下只吞掉，不触发任何按钮。
						// 容差取系统双击矩形与 4 倍拖动阈值的较大者（触摸双击的落点偏差大于鼠标）。
						if (msg.message == WM_LBUTTONDOWN || msg.message == WM_LBUTTONDBLCLK)
						{
							const POINT screen = BarPointerScreenPoint(barUISet, msg);
							if (Inkeys::UI::Bar::WhiteboardRequestGuard().SuppressesOtherInstance(barUISet.policy.TrimForWhiteboard(), screen.x, screen.y,
								(std::max)(GetSystemMetrics(SM_CXDOUBLECLK), GetSystemMetrics(SM_CXDRAG) * 4),
								(std::max)(GetSystemMetrics(SM_CYDOUBLECLK), GetSystemMetrics(SM_CYDRAG) * 4),
								Inkeys::UI::Bar::WhiteboardDoubleClickWindow(GetDoubleClickTime())))
								break;
						}
						if (msg.message == WM_LBUTTONDOWN || msg.message == WM_LBUTTONDBLCLK)
						{
							const auto fixtureAction = temp->preset == BarButtonPresetEnum::Draw
								? Inkeys::UI::UI3::Ui3FiniteScene::DrawAttribute : static_cast<Inkeys::UI::UI3::Ui3FiniteScene>(0);
							if (!Inkeys::UI::Bar::PermitAuthorizedFixtureAction(fixtureAction,
								Inkeys::UI::Bar::Ui3FixtureActionPoint::Down)) co_return BarInteractionStageResult::Shutdown;
							bool clickCompleted = false;
							const auto pressGeneration = PressLayoutGeneration();
							// 同一背景层先切换到按下状态；抬起后必须收到新的鼠标移动才能再次悬停。
							const auto pointerIdentity = reinterpret_cast<std::uintptr_t>(temp);
							(void)mainButtonGesture.Update({ButtonPointerEvent::Down, InteractionClock::now(), 0, 0,
								pointerIdentity, GestureButton::Primary, doubleClickContinuation});
							PressMainBarButtonContinuingHover(retainedButton);
							hoveredMainBarButton = nullptr;
							UpdateRendering(false);
							while (true)
							{
								if (!(co_await AwaitNextBarInteractionMessage(
									msg, EM_MOUSE, floating_window)))
								{
									SetButtonPressed(retainedButton, false);
									co_return BarInteractionStageResult::Shutdown;
								}
								if (IsBarPointerCancelMessage(msg)) break;
								ApplyBarBottomDockBodyHitTestFromRigid(barUISet, msg);
								if (doubleClickContinuation || HitPresentedButton(*temp, msg))
								{
									// 次键消息仍按旧协程的 Move 处理，不得替换正在等待抬起的主键接触。
									const auto pointer = mainButtonGesture.Update({msg.message == WM_LBUTTONUP && !msg.lbutton
										? ButtonPointerEvent::Up : ButtonPointerEvent::Move, InteractionClock::now(), 0, 0, pointerIdentity});
									const bool doubleClick = HasButtonGesture(pointer, GestureKind::DoubleClick, pointerIdentity);
									// Move 缺少 MK_LBUTTON 不能代表抬起，点击只在明确 Up 后执行。
									if (msg.message == WM_LBUTTONUP && !msg.lbutton
										&& (doubleClick || HasButtonGesture(pointer, GestureKind::Click, pointerIdentity)))
									{
										// 协程等待抬起期间，布局可能已删除按下时持有的实例。
										if (!barButtonSet.IsActiveLayoutButton(retainedButton, false)
											|| barButtonSet.LayoutGeneration() != pressGeneration) break;
										if (!Inkeys::UI::Bar::PermitAuthorizedFixtureAction(fixtureAction,
											Inkeys::UI::Bar::Ui3FixtureActionPoint::Commit)) co_return BarInteractionStageResult::Shutdown;
										Inkeys::UI::UI3::Ui3FiniteMutationScope finiteMutation(
											Inkeys::UI::UI3::Ui3FiniteScene::DrawAttribute, temp->preset == BarButtonPresetEnum::Draw);
										ClosePenTypeMenu();
										// ClosePenTypeMenu确有写入，后续拒绝不能假称NoBusinessWrite。
										finiteMutation.ObserveBusinessWrite();
										if (temp->preset == BarButtonPresetEnum::More)
											(void)ToggleMore();
										else if (temp->preset == BarButtonPresetEnum::Clean)
											barButtonSet.ExecuteClearClick(doubleClick);
										else if (temp->clickFunc)
										{
											const bool dispatched = barUISet.DispatchButtonAction(*temp);
											UiDiag::Log("bar",floating_window,"action",dispatched?"callback_dispatched":"callback_not_dispatched",msg.message,&barUISet.interaction->barPointerLatest,"button=%p preset=%d",temp,static_cast<int>(temp->preset.load()));
										}
										if (!barUISet.policy.actionsLive) break;
										// 仅业务动作交还焦点；打开设置/颜色等编辑入口不抢走输入。
										switch (temp->preset.load())
										{
										case BarButtonPresetEnum::Select:
										case BarButtonPresetEnum::Draw:
										case BarButtonPresetEnum::Eraser:
										case BarButtonPresetEnum::Geometry:
										case BarButtonPresetEnum::Clean:
										case BarButtonPresetEnum::Recall:
										case BarButtonPresetEnum::Redo:
										case BarButtonPresetEnum::Pierce:
										case BarButtonPresetEnum::CanvasDebug:
											if (!barUISet.interaction->routed.load()) Inkeys::UI::Bar::NotifyPptBusinessAction();
											break;
										default: break;
										}
										lastClickedMainBarButton = retainedButton;
										lastClickedLayoutGeneration = pressGeneration;
										clickCompleted = true;
										UpdateRendering();

										break;
									}
								}
								else break;
							}
							if (!clickCompleted) (void)mainButtonGesture.Update({ButtonPointerEvent::Cancel, InteractionClock::now()});
							SetButtonPressed(retainedButton, false); UpdateRendering(false);
							SuppressHoverUntilPointerMove();

							// 成功点击后保留队列中的下一击；拖出取消时仍清理本轮残留消息。
							UiDiag::Log("bar",floating_window,"button_gesture",clickCompleted?"completed":"cancel_or_release_outside",msg.message,&barUISet.interaction->barPointerLatest,"button=%p preset=%d",temp,static_cast<int>(temp->preset.load()));
							if (!clickCompleted) ClearBarInteractionMessages(barUISet, EM_MOUSE, floating_window);
						}
						break;
					}
				}
			}
			msg.y = rigidMessageY;
			co_return continueFlag
				? BarInteractionStageResult::PassThrough
				: BarInteractionStageResult::Consumed;
	}

	InteractionTask<BarInteractionStageResult> HandleGeometryPointerStage()
	{
		// 图形按钮在公共指针分发前消费成功呈现快照，避免与旧属性命中重复。
		co_return BarInteractionStageResult::PassThrough;
	}

	InteractionTask<BarInteractionStageResult> HandleThicknessAndFineDialPointerStage()
	{
			bool continueFlag = true;

			// 绘制属性
				{
					// 鼠标沿用 Slider；未悬停的直接触摸先判定点击或 Preview 拖动。
					if (continueFlag && ThicknessSliderAvailable())
					{
						auto sliderHit = shapeMap[
							BarUISetShapeEnum::
								DrawAttributeBar_ThicknessSliderHit];
						bool previewPopupHit =
							IsBarThicknessPreviewPopupHit(
								barUISet, msg.x, msg.y);
						BarThicknessFineDialHitZone fineActivationHit =
							HitTestBarThicknessFineDialFreshActivation(
								barUISet, msg.x, msg.y);
						bool precisionDragHit = fineActivationHit
							== BarThicknessFineDialHitZone::Drag;
						bool fineActivationCorridorConsumed = !previewPopupHit
							&& fineActivationHit
								== BarThicknessFineDialHitZone::Consumed;
						bool rangeTransitionConsumesPress =
							barState.drawAttributeBar.thicknessViewMode
								== ThicknessViewMode::FineDial
							&& barState.drawAttributeBar
								.thicknessFineDialRangeTransitionActive;
						if ((sliderHit && IsPresentedBarVisualHit(barUISet, sliderHit, msg.x, msg.y))
							|| previewPopupHit
							|| fineActivationHit
								!= BarThicknessFineDialHitZone::None)
						{
							continueFlag = false;
							if (msg.message == WM_LBUTTONDOWN
								&& !fineActivationCorridorConsumed
								&& !rangeTransitionConsumesPress)
							{
				PrepareBarMouseDragTracking(barUISet);
				const auto gestureState = GetStateModeVersionedSnapshot();
				PenModeSelectEnum gesturePenMode =
					gestureState.state.Pen.ModeSelect;
				auto gestureRevision = gestureState.revision;
								auto range = GetBarThicknessSliderRange(
									gesturePenMode, barStyle.dpiZoom, gestureState.state);
				double initialWidth = GetPenWidthMetrics(gestureState.state).resolvedWidthDip;
								double finalWidth = initialWidth;
								double lastCandidateWidth = initialWidth;
								bool candidateChanged = false;
								bool gestureDragged = false;
								bool hoverAtPress = barState.drawAttributeBar
									.thicknessSliderHover;
								bool pinnedAtPress = barState.drawAttributeBar
									.thicknessSliderPinned;
								ThicknessViewMode viewModeAtPress =
									barState.drawAttributeBar.thicknessViewMode;
								bool previewPopupGesture = previewPopupHit;
								bool sliderPopupGesture = previewPopupGesture
									&& viewModeAtPress == ThicknessViewMode::Slider;
								bool fineDialPopupReturnGesture = previewPopupGesture
									&& viewModeAtPress == ThicknessViewMode::FineDial;
								bool pointerUsesTouchCoordinates =
									IsBarTouchPointerMessage(msg);
								// 悬停/固定只表示进入滑块态；改值还要等圆点完全出现。
								bool sliderAlreadyShown =
									viewModeAtPress != ThicknessViewMode::Preview;
								bool directTouchPreviewGesture =
									pointerUsesTouchCoordinates
									&& viewModeAtPress == ThicknessViewMode::Preview;
								bool fineDragActivationArmed = precisionDragHit;
								bool fineDialGesture =
									viewModeAtPress == ThicknessViewMode::FineDial
									&& !fineDialPopupReturnGesture;
								bool precisionRelativeGesture = false;
								bool touchGestureCancelled = false;
								bool penModeChanged = false;
								if (fineDialPopupReturnGesture
									&& barState.drawAttributeBar
										.thicknessFineDialCandidateActive
									&& thicknessFineDialModeRevision == gestureRevision)
								{
									double visualWidth = static_cast<double>(
										barState.drawAttributeBar
											.thicknessFineDialVisualWidth);
									if (isfinite(visualWidth))
									{
										initialWidth = clamp(
											visualWidth,
											static_cast<double>(range.min),
											static_cast<double>(range.max));
										finalWidth = initialWidth;
										lastCandidateWidth = initialWidth;
									}
								}

								POINT startScreenPoint = BarPointerScreenPoint(barUISet, msg);
								double pressScreenX =
									static_cast<double>(
										startScreenPoint.x);
								double pressScreenY =
									static_cast<double>(
										startScreenPoint.y);
								double touchDragThresholdPx =
									BarThicknessPreviewTouchSlopDip
									* max(1.0, static_cast<double>(
										barStyle.dpiZoom));
								double touchDragThresholdSquared =
									touchDragThresholdPx * touchDragThresholdPx;

								auto panel = shapeMap[
									BarUISetShapeEnum::DrawAttributeBar];
								auto region = shapeMap[
									BarUISetShapeEnum::
										DrawAttributeBar_ThicknessSelect];
								auto adjust = shapeMap[
									BarUISetShapeEnum::
										DrawAttributeBar_ThicknessAdjust];
								auto sliderThumb = shapeMap[
									BarUISetShapeEnum::
										DrawAttributeBar_ThicknessSliderThumb];
								const auto externalHits = barUISet.PresentedExternalHits();
								auto previewGeometry = externalHits ? externalHits->slider :
									CalculateBarThicknessPreviewGeometry(
										*panel, *region,
										UiInheritClass(
											region->inhX, region->inhY),
										*adjust,
										UiInheritClass(
											adjust->inhX, adjust->inhY));
								double halfThumb =
									BarThicknessSliderThumbDiameter
									* previewGeometry.panelScale / 2.0;
								POINT trackStartPoint{
									static_cast<LONG>(lround(
										(previewGeometry.trackLeft + halfThumb)
										* static_cast<double>(barStyle.zoom))), 0 };
								POINT trackEndPoint{
									static_cast<LONG>(lround(
										(previewGeometry.trackRight - halfThumb)
										* static_cast<double>(barStyle.zoom))), 0 };
								BarLayoutToScreen(barUISet, trackStartPoint);
								BarLayoutToScreen(barUISet, trackEndPoint);
								double trackStartScreenX =
									static_cast<double>(trackStartPoint.x);
								double trackTravelScreenX = max(1.0,
									static_cast<double>(trackEndPoint.x)
										- trackStartScreenX);
								double rangeSpan =
									static_cast<double>(
										range.max - range.min);
								double unitTravelScreen = max(0.000001,
									ResolveThicknessFineDialUnitTravel(
										trackTravelScreenX, barStyle.dpiZoom, gestureState.state));
								double initialNormalized =
									range.max > range.min
										? clamp(
											(static_cast<double>(initialWidth)
												- range.min) / rangeSpan,
											0.0, 1.0)
										: 0.0;
								double thumbCenterScreenX =
									trackStartScreenX
									+ initialNormalized * trackTravelScreenX;
								// 以渲染后的圆点透明度为准：未完全出现时忽略一切改值手势。
								bool thumbFullyVisible = externalHits ? externalHits->thumbReady : sliderThumb
									&& sliderThumb->w.val > 0.0
									&& sliderThumb->h.val > 0.0
									&& static_cast<double>(sliderThumb->pct.val)
										>= 0.999999;
								bool valueAdjustAllowed =
									fineDialGesture
									|| sliderPopupGesture
									|| (sliderAlreadyShown && thumbFullyVisible);
								// 点在圆点内：保持相对偏移；点在外侧：中心对齐到触点 X。
								bool pressOnThumb = !fineDialGesture
									&& valueAdjustAllowed
									&& IsPresentedBarVisualHit(barUISet, sliderThumb, msg.x, msg.y);
								bool pressTracksSliderThumb = pressOnThumb
									|| sliderPopupGesture;
								double grabOffsetScreenX = pressTracksSliderThumb
									? (pressScreenX - thumbCenterScreenX)
									: 0.0;
								auto ProjectWidthFromScreenX =
									[&](double screenX) -> double
									{
										// screenX 表示目标圆点中心的屏幕横坐标。
										double rawWidth = range.min
											+ (screenX - trackStartScreenX)
												/ trackTravelScreenX * rangeSpan;
										double clampedWidth = clamp(
											rawWidth,
											static_cast<double>(range.min),
											static_cast<double>(range.max));
										return clampedWidth;
									};
								auto ProjectRelativePreviewWidth =
									[&](double screenX) -> double
									{
										double rawWidth = static_cast<double>(
											initialWidth)
											+ (screenX - pressScreenX)
												/ (trackTravelScreenX
													* BarThicknessPreviewTouchDragTravelScale)
												* rangeSpan;
										double clampedWidth = clamp(rawWidth,
											static_cast<double>(range.min),
											static_cast<double>(range.max));
										return clampedWidth;
									};
								auto ApplyCandidateWidth =
									[&](double targetWidth,
										bool candidateAllowed) -> bool
									{
										if (!PublishThicknessSliderCandidate(
											targetWidth, range, candidateAllowed)) return false;
										lastCandidateWidth = static_cast<double>(barState.drawAttributeBar
											.thicknessSliderCandidateWidth);
										finalWidth = lastCandidateWidth;
										candidateChanged = abs(finalWidth - initialWidth) > 0.000001;
										return true;
									};
							double fineDialAnchorScreenX = pressScreenX;
							double fineDialAnchorValue =
								static_cast<double>(initialWidth);
							double fineDialPressStartValue =
								static_cast<double>(initialWidth);
							if (viewModeAtPress == ThicknessViewMode::FineDial
								&& thicknessFineDialModeRevision == gestureRevision)
							{
								double visualSnapshot = static_cast<double>(
									barState.drawAttributeBar
										.thicknessFineDialVisualWidth);
								if (isfinite(visualSnapshot) && visualSnapshot > 0.0)
									fineDialPressStartValue = visualSnapshot;
							}
							auto ApplyFineDialScreenX = [&](double screenX)
									{
										if (!fineDialGesture
											|| barState.drawAttributeBar
												.thicknessSliderHoldLocked)
											return false;
										double nextRawValue = fineDialAnchorValue
											- (screenX - fineDialAnchorScreenX)
												/ max(0.000001, unitTravelScreen);
										bool visualChanged = abs(nextRawValue
											- thicknessFineDialRawValue) > 0.000001;
										thicknessFineDialRawValue = nextRawValue;
										double candidate =
											PublishThicknessFineDialCandidate();
										lastCandidateWidth = candidate;
										finalWidth = candidate;
										candidateChanged = abs(
											static_cast<double>(finalWidth - initialWidth))
											> 0.000001;
										AddThicknessFineDialSample(
											screenX, BarPointerSampleTick(barUISet));
										return visualChanged;
									};

									// 拖动改值后静止保持：0.5s 出提示，再 1.5s（合计 2.0s）锁定。
									double stillThresholdPx =
										BarThicknessHoldStillnessPx
										* max(1.0, static_cast<double>(
											barStyle.dpiZoom));
									double lastMoveScreenX = pressScreenX;
									double lastMoveScreenY =
										static_cast<double>(startScreenPoint.y);
									// 触摸静止帧没有新消息，保留最后触点推进 Hold，不能读取鼠标光标。
									double lastTouchScreenX = pressScreenX;
									double lastTouchScreenY = pressScreenY;
									bool holdStillTracking = false;
									ULONGLONG holdStillStartTick = 0;
									// 仅在“尚未锁定”时允许取消提示；锁定后必须等松手。
									auto ResetHoldLockState = [&]()
										{
											if (barState.drawAttributeBar
												.thicknessSliderHoldLocked)
												return;

											holdStillTracking = false;
											holdStillStartTick = 0;
											if (barState.drawAttributeBar
												.thicknessSliderHoldHintActive
												|| static_cast<float>(
													barState.drawAttributeBar
														.thicknessSliderHoldProgress)
													> 0.0f)
											{
												barState.drawAttributeBar
													.thicknessSliderHoldHintActive =
													false;
												barState.drawAttributeBar
													.thicknessSliderHoldProgress =
													0.0f;
												UpdateRendering(false);
											}
										};
									auto UpdateHoldLockState = [&](double screenX,
										double screenY)
										{
											// 已锁定：忽略一切位移，直到抬起才解锁。
											if (barState.drawAttributeBar
												.thicknessSliderHoldLocked)
												return;

											bool holdLockEligible = valueAdjustAllowed
												|| (directTouchPreviewGesture
													&& gestureDragged);
											if (!candidateChanged
												|| !holdLockEligible
												|| !msg.lbutton)
											{
												ResetHoldLockState();
												return;
											}

											double moveDx = screenX - lastMoveScreenX;
											double moveDy = screenY - lastMoveScreenY;
											double moveDist = sqrt(
												moveDx * moveDx + moveDy * moveDy);
											if (moveDist > stillThresholdPx)
											{
												lastMoveScreenX = screenX;
												lastMoveScreenY = screenY;
												ResetHoldLockState();
												return;
											}

											ULONGLONG nowTick = GetTickCount64();
											if (!holdStillTracking)
											{
												holdStillTracking = true;
												holdStillStartTick = nowTick;
											}
											ULONGLONG stillMs =
												nowTick - holdStillStartTick;
											bool needRender = false;
											if (stillMs >= BarThicknessHoldHintDelayMs)
											{
												if (!barState.drawAttributeBar
													.thicknessSliderHoldHintActive)
												{
													barState.drawAttributeBar
														.thicknessSliderHoldHintActive =
														true;
													needRender = true;
												}
												double lockProgress = clamp(
													static_cast<double>(
														stillMs
															- BarThicknessHoldHintDelayMs)
													/ static_cast<double>(
														BarThicknessHoldLockDelayMs),
													0.0, 1.0);
												float progressValue =
													static_cast<float>(lockProgress);
												if (abs(static_cast<double>(
													barState.drawAttributeBar
														.thicknessSliderHoldProgress)
													- lockProgress) > 0.001)
												{
													barState.drawAttributeBar
														.thicknessSliderHoldProgress =
														progressValue;
													needRender = true;
												}
												if (lockProgress >= 1.0
													&& !barState.drawAttributeBar
														.thicknessSliderHoldLocked)
												{
												// 锁定：冻结候选；Slider 视觉或直接触摸 Preview 保持到真实抬手。
													barState.drawAttributeBar
														.thicknessSliderHoldLocked =
														true;
													barState.drawAttributeBar
														.thicknessSliderHoldProgress =
														1.0f;
													// 锁定后不再跟踪静止位移，避免误清锁。
													holdStillTracking = false;
													needRender = true;
													// 长按锁定成功即动作执行，激活一次反馈。
													Inkeys::UI::UI3::NotifyActivation();
												}
											}
											else if (barState.drawAttributeBar
												.thicknessSliderHoldHintActive
												|| static_cast<float>(
													barState.drawAttributeBar
														.thicknessSliderHoldProgress)
													> 0.0f)
											{
												barState.drawAttributeBar
													.thicknessSliderHoldHintActive =
													false;
												barState.drawAttributeBar
													.thicknessSliderHoldProgress =
													0.0f;
												needRender = true;
											}
											if (needRender) UpdateRendering(false);
										};
									bool fineActivationDwellTracking = false;
									bool fineActivationDwellAnchorValid = false;
									int fineActivationDwellAnchorClientX = 0;
									int fineActivationDwellAnchorClientY = 0;
									bool fineActivationRecognitionActive = false;
									ULONGLONG fineActivationDwellStartTick = 0;
									auto PublishFineActivationPreview = [&](bool recognitionActive,
										bool dwellActive, float progress)
										{
											progress = clamp(progress, 0.0f, 1.0f);
											bool changed = static_cast<bool>(barState.drawAttributeBar
												.thicknessFineDialActivationPreviewActive) != recognitionActive
												|| static_cast<bool>(barState.drawAttributeBar
													.thicknessFineDialActivationDwellActive) != dwellActive
												|| abs(static_cast<double>(barState.drawAttributeBar
													.thicknessFineDialActivationPreviewProgress)
													- progress) > 0.001;
											barState.drawAttributeBar
												.thicknessFineDialActivationPreviewActive = recognitionActive;
											barState.drawAttributeBar
												.thicknessFineDialActivationDwellActive = dwellActive;
											barState.drawAttributeBar
												.thicknessFineDialActivationPreviewProgress = progress;
											if (changed) UpdateRendering(false);
										};
									auto ResetFineActivationDwell = [&]()
										{
											fineActivationDwellTracking = false;
											fineActivationDwellAnchorValid = false;
											fineActivationDwellStartTick = 0;
											PublishFineActivationPreview(
												fineActivationRecognitionActive, false, 0.0f);
										};
									auto EndFineActivationRecognition = [&]()
										{
											fineActivationRecognitionActive = false;
											fineActivationDwellTracking = false;
											fineActivationDwellAnchorValid = false;
											fineActivationDwellStartTick = 0;
											PublishFineActivationPreview(false, false, 0.0f);
										};
									auto BeginFineActivationRecognition = [&]()
										{
											if (fineActivationRecognitionActive) return;
											fineActivationRecognitionActive = true;
											// Slider 捕获建立即锁存刻度锚点，按住期间基础预览保持可见。
											barState.drawAttributeBar
												.thicknessFineDialActivationPreviewVisualWidth =
												finalWidth;
											PublishFineActivationPreview(true, false, 0.0f);
										};
									auto ActivateFineDialDrag = [&](double screenX,
										double startValue,
										bool preserveActivationPreview)
										{
											// 从 Slider / Preview 切换进入 FineDial 的瞬间激活一次反馈；已在 FineDial 中拖动拨盘不激活。
											const bool enteringFineDial = barState.drawAttributeBar.thicknessViewMode
												!= ThicknessViewMode::FineDial;
											ResetHoldLockState();
											if (!fineDialPopupReturnGesture
												&& barState.drawAttributeBar.thicknessViewMode
													!= ThicknessViewMode::FineDial)
											{
												// FineDial 暂时隐藏 Slider 固定态，返回时恢复进入前的生命周期。
												thicknessFineDialReturnPinned = pinnedAtPress;
											}
										if (preserveActivationPreview)
										{
											// 完整 dwell 作为一次性交接值，直到 renderer 的 FineDial 帧消费。
											fineActivationRecognitionActive = false;
											fineActivationDwellTracking = false;
											fineActivationDwellAnchorValid = false;
											fineActivationDwellStartTick = 0;
											barState.drawAttributeBar
												.thicknessFineDialActivationPreviewActive = false;
											barState.drawAttributeBar
												.thicknessFineDialActivationDwellActive = false;
											barState.drawAttributeBar
												.thicknessFineDialActivationPreviewProgress = 1.0f;
										}
										else EndFineActivationRecognition();
											fineDragActivationArmed = false;
											fineDialGesture = true;
											precisionRelativeGesture = false;
											gestureDragged = true;
											BeginBarMouseDrag(barUISet);
											barState.drawAttributeBar.thicknessViewMode =
												ThicknessViewMode::FineDial;
											barState.drawAttributeBar.thicknessSliderHover = false;
											barState.drawAttributeBar.thicknessSliderPinned = false;
											barState.drawAttributeBar.thicknessSliderDragging = false;
											barState.drawAttributeBar.thicknessSliderPressed = false;
											CloseThicknessOverflowTooltip();
							BeginThicknessFineDialDrag(startValue,
								screenX, unitTravelScreen, range, gestureRevision, candidateChanged);
											fineDialAnchorScreenX = screenX;
											fineDialAnchorValue = static_cast<double>(
												barState.drawAttributeBar
													.thicknessFineDialVisualWidth);
											lastCandidateWidth = static_cast<double>(barState.drawAttributeBar
												.thicknessSliderCandidateWidth);
											finalWidth = lastCandidateWidth;
											candidateChanged = abs(static_cast<double>(
												finalWidth - initialWidth)) > 0.000001;
											UpdateRendering(false);
											if (enteringFineDial) Inkeys::UI::UI3::NotifyActivation();
										};
									auto PopupDragThresholdExceeded = [&](double screenX,
										double screenY)
										{
											double moveDx = screenX - pressScreenX;
											double moveDy = screenY - pressScreenY;
											return moveDx * moveDx + moveDy * moveDy
												> touchDragThresholdSquared;
										};
									auto BeginSliderFromFineDialPopup = [&](double screenX)
										{
											// 先提交 FineDial 当前候选，再以切换当帧重新锚定，避免粗细跳变。
											const bool hadCandidate = barState.drawAttributeBar.thicknessFineDialCandidateActive;
											const auto fineDialCommitRevision = CommitThicknessFineDialSelection();
											const auto committedRevision = hadCandidate ? fineDialCommitRevision : gestureRevision;
											const auto committedState = GetStateModeVersionedSnapshot();
											if (committedRevision == 0 || committedState.revision != committedRevision)
											{
												touchGestureCancelled = true;
												return;
											}
											// 仅接续本控件自己的提交版本，不接管期间到达的新工具/显示状态。
											gestureRevision = committedRevision;
											barUISet.interaction->barPointerModeRevision = committedRevision;
											initialWidth = GetPenWidthMetrics(committedState.state).resolvedWidthDip;
											finalWidth = initialWidth;
											lastCandidateWidth = initialWidth;
											candidateChanged = false;
											double committedNormalized = range.max > range.min
												? clamp((static_cast<double>(initialWidth) - range.min)
													/ rangeSpan, 0.0, 1.0)
												: 0.0;
											double committedThumbCenter = trackStartScreenX
												+ committedNormalized * trackTravelScreenX;
											grabOffsetScreenX = screenX - committedThumbCenter;
											valueAdjustAllowed = true;
											gestureDragged = true;
											BeginBarMouseDrag(barUISet);
											barState.drawAttributeBar.thicknessViewMode =
												ThicknessViewMode::Slider;
											barState.drawAttributeBar.thicknessSliderHover = false;
											barState.drawAttributeBar.thicknessSliderPinned = false;
											barState.drawAttributeBar.thicknessSliderPressed = true;
											barState.drawAttributeBar.thicknessSliderDragging = true;
											barState.drawAttributeBar.thicknessPreviewDragging = false;
											BeginFineActivationRecognition();
											UpdateRendering(false);
										};
									auto UpdateFineActivationDwell = [&](double screenX,
										int clientX, int clientY)
										{
										if (fineDialGesture || fineDragActivationArmed
											|| directTouchPreviewGesture
											|| !fineActivationRecognitionActive)
										{
											ResetFineActivationDwell();
											return false;
										}
										// 仅 Popup 起手时由 Surface 保留 Hold；普通 Slider 拖动仍让识别区优先。
										bool popupOwnsPoint = previewPopupGesture
											&& IsBarThicknessPreviewPopupHit(
												barUISet, clientX, clientY);
										bool inActivationZone = !popupOwnsPoint
											&& IsBarThicknessFineDialDwellZone(
												barUISet, clientX, clientY);
										if (!inActivationZone)
										{
											ResetFineActivationDwell();
											return false;
										}
										// 激活等待优先于 Hold，进入外区即隐藏并重置锁定提示。
										ResetHoldLockState();
										ULONGLONG nowTick = GetTickCount64();
										if (!fineActivationDwellTracking)
										{
											fineActivationDwellTracking = true;
											fineActivationDwellAnchorValid = true;
											fineActivationDwellAnchorClientX = clientX;
											fineActivationDwellAnchorClientY = clientY;
											fineActivationDwellStartTick = nowTick;
											PublishFineActivationPreview(true, true, 0.0f);
											return false;
										}
										// 任一轴累计超过 5 DIP 都从当前位置重新开始静止计时。
										if (!fineActivationDwellAnchorValid
											|| abs(static_cast<double>(clientX
												- fineActivationDwellAnchorClientX))
												> touchDragThresholdPx
											|| abs(static_cast<double>(clientY
												- fineActivationDwellAnchorClientY))
												> touchDragThresholdPx)
										{
											fineActivationDwellAnchorValid = true;
											fineActivationDwellAnchorClientX = clientX;
											fineActivationDwellAnchorClientY = clientY;
											fineActivationDwellStartTick = nowTick;
											PublishFineActivationPreview(true, true, 0.0f);
											return false;
										}
										ULONGLONG dwellMs = nowTick
											- fineActivationDwellStartTick;
										PublishFineActivationPreview(true, true, static_cast<float>(
											clamp(static_cast<double>(dwellMs)
												/ static_cast<double>(
													BarThicknessFineDialActivationDwellMs),
												0.0, 1.0)));
										if (dwellMs < BarThicknessFineDialActivationDwellMs)
											return false;
										// 切换当帧先吃掉当前 X，避免 handoff 使用上一条 move 的候选。
										ApplyCandidateWidth(
											precisionRelativeGesture
												? ProjectRelativePreviewWidth(screenX)
												: ProjectWidthFromScreenX(
													screenX - grabOffsetScreenX),
											valueAdjustAllowed);
										ActivateFineDialDrag(screenX,
											static_cast<double>(finalWidth), true);
										return true;
										};

									if (!fineDialGesture)
										barState.drawAttributeBar
											.thicknessSliderCandidateWidth = initialWidth;
									barState.drawAttributeBar
										.thicknessPreviewDragging = false;
									if (!directTouchPreviewGesture
										&& !fineDialGesture
										&& !fineDialPopupReturnGesture)
										barState.drawAttributeBar.thicknessViewMode =
											ThicknessViewMode::Slider;
									barState.drawAttributeBar.thicknessSliderPressed =
										!directTouchPreviewGesture
										&& !fineDragActivationArmed
										&& !fineDialPopupReturnGesture;
									if (!directTouchPreviewGesture && pressTracksSliderThumb)
									{
										// Thumb 按下即结束固定态；Pressed 继续维持本次 Slider 交互。
										barState.drawAttributeBar.thicknessSliderPinned = false;
									}
									barState.drawAttributeBar
										.thicknessSliderHoldHintActive = false;
									barState.drawAttributeBar
										.thicknessSliderHoldLocked = false;
									barState.drawAttributeBar
										.thicknessSliderHoldProgress = 0.0f;
									if (fineDialPopupReturnGesture)
									{
										// 抓住 FineDial 浮窗时暂停候选/惯性，保持画面等待点击或拖动分类。
						BeginThicknessFineDialDrag(initialWidth,
							pressScreenX, unitTravelScreen, range, gestureRevision);
										fineDialAnchorScreenX = pressScreenX;
										fineDialAnchorValue = static_cast<double>(
											barState.drawAttributeBar
												.thicknessFineDialVisualWidth);
										lastCandidateWidth = static_cast<double>(barState.drawAttributeBar
												.thicknessSliderCandidateWidth);
										finalWidth = lastCandidateWidth;
										candidateChanged = abs(static_cast<double>(
											finalWidth - initialWidth)) > 0.000001;
									}
									else if (fineDialGesture)
										ActivateFineDialDrag(
											pressScreenX, fineDialPressStartValue, false);
									// 圆点完全出现且点在外侧时，按下即跳到点击位置；点在圆点内只开始抓取。
									if (!directTouchPreviewGesture
										&& !fineDialGesture
										&& !fineDragActivationArmed
										&& !precisionRelativeGesture
										&& valueAdjustAllowed && !pressTracksSliderThumb)
									{
										ApplyCandidateWidth(
											ProjectWidthFromScreenX(pressScreenX),
											true);
										barState.drawAttributeBar
											.thicknessSliderDragging = true;
									}
									if (!directTouchPreviewGesture
										&& !fineDialGesture
										&& !fineDragActivationArmed
										&& !previewPopupGesture)
										BeginFineActivationRecognition();
									StopIndependentHover(
										hoveredIndependentButton, true, true);
									hoveredIndependentButton =
										IndependentHoverTargetEnum::None;
									ApplyMainAttributeCapture(barUISet, floating_window,
										BarThicknessSliderCaptureMessage,
										BarThicknessSliderCaptureStart, static_cast<LPARAM>(MainGestureCaptureTicket(barUISet)));
									UpdateRendering(false);

									while (!offSignal && !InteractionCancelled(barUISet))
									{
										// 等待输入或最近的计时期限；挂起期间其他窗口仍由同一 worker 处理。
										const bool hasInput = co_await NextBarInteractionMessage(barUISet, msg, EM_MOUSE, floating_window, false,
											nullptr, InteractionClock::now() + std::chrono::milliseconds(8));
										stateMode = GetStateModeSnapshot();
										if (!hasInput)
										{
											bool samePenMode =
												stateMode.StateModeSelect
													== StateModeSelectEnum::IdtPen
												&& stateMode.Pen.ModeSelect
													== gesturePenMode;
											if (!samePenMode
												|| !barState.drawAttribute
												|| barState.fold)
											{
												penModeChanged = !samePenMode;
												break;
											}

											if (pointerUsesTouchCoordinates)
											{
												// 合成触摸不保证系统光标同步，Hold 只使用最后一条触点坐标。
												if (!fineDialPopupReturnGesture
													|| gestureDragged)
												{
													POINT clientPoint{
														static_cast<LONG>(lastTouchScreenX),
														static_cast<LONG>(lastTouchScreenY) };
													bool fineActivated = BarScreenToLayout(barUISet,
														clientPoint) && UpdateFineActivationDwell(
															lastTouchScreenX,
															clientPoint.x, clientPoint.y);
													if (!fineActivated
														&& !fineActivationDwellTracking
														&& !fineDragActivationArmed)
													{
														UpdateHoldLockState(
															lastTouchScreenX,
															lastTouchScreenY);
													}
												}
											}
											else if (!fineDialPopupReturnGesture
												|| gestureDragged)
											{
											POINT cursorPoint = BarPointerScreenPoint(barUISet, msg);
											if (barUISet.interaction->barPointerSampleReady)
											{
												POINT clientPoint = cursorPoint;
														BarScreenToLayout(barUISet, clientPoint);
												bool fineActivated = UpdateFineActivationDwell(
													static_cast<double>(cursorPoint.x),
													clientPoint.x, clientPoint.y);
												if (!fineActivated
													&& !fineActivationDwellTracking
													&& !fineDragActivationArmed)
													UpdateHoldLockState(
														static_cast<double>(cursorPoint.x),
														static_cast<double>(cursorPoint.y));
												}
											}
											continue;
										}

										if (IsBarPointerCancelMessage(msg))
										{
											touchGestureCancelled = true;
											break;
										}

										bool samePenMode =
											stateMode.StateModeSelect
												== StateModeSelectEnum::IdtPen
											&& stateMode.Pen.ModeSelect
												== gesturePenMode;
										if (!samePenMode
											|| !barState.drawAttribute
											|| barState.fold)
										{
											penModeChanged = !samePenMode;
											break;
										}

										if (msg.message == WM_MOUSEMOVE
											&& msg.lbutton)
										{
											POINT screenPoint = BarPointerScreenPoint(barUISet, msg);
											double screenX =
												static_cast<double>(
													screenPoint.x);
											double screenY =
												static_cast<double>(
													screenPoint.y);
											if (pointerUsesTouchCoordinates)
											{
												lastTouchScreenX = screenX;
												lastTouchScreenY = screenY;
											}
											if (fineDragActivationArmed)
											{
												if (abs(screenX - pressScreenX)
													> touchDragThresholdPx)
												{
													// 过水平 slop 的当帧重新锚定，累计位移不参与改值。
													ActivateFineDialDrag(screenX,
														static_cast<double>(finalWidth), false);
												}
												ResetHoldLockState();
												continue;
											}
											if (fineDialGesture)
											{
												if (screenX != fineDialAnchorScreenX)
												{
													gestureDragged = true;
													BeginBarMouseDrag(barUISet);
												}
												if (ApplyFineDialScreenX(screenX))
												{
													lastMoveScreenX = screenX;
													lastMoveScreenY = screenY;
													ResetHoldLockState();
													UpdateRendering(false);
												}
												else UpdateHoldLockState(screenX, screenY);
												continue;
											}
											if (fineDialPopupReturnGesture)
											{
												lastTouchScreenX = screenX;
												lastTouchScreenY = screenY;
												if (!gestureDragged
													&& PopupDragThresholdExceeded(
														screenX, screenY))
												{
													// 越过二维 slop 后永久切为 Slider；本帧只锚定，不改值。
													BeginSliderFromFineDialPopup(screenX);
													ResetHoldLockState();
													continue;
												}
												if (gestureDragged
													&& ApplyCandidateWidth(
														ProjectWidthFromScreenX(
															screenX - grabOffsetScreenX),
														true))
												{
													lastMoveScreenX = screenX;
													lastMoveScreenY = screenY;
													ResetHoldLockState();
													UpdateRendering(false);
												}
												else if (gestureDragged)
													UpdateHoldLockState(screenX, screenY);
												continue;
											}
											if (sliderPopupGesture)
											{
												lastTouchScreenX = screenX;
												lastTouchScreenY = screenY;
												if (!gestureDragged
													&& PopupDragThresholdExceeded(
														screenX, screenY))
												{
													// 浮窗与 Thumb 共用绝对投影，并保留按下时的 X 抓取偏移。
													gestureDragged = true;
													BeginBarMouseDrag(barUISet);
													barState.drawAttributeBar
														.thicknessSliderDragging = true;
													BeginFineActivationRecognition();
													UpdateRendering(false);
												}
												bool fineActivated = UpdateFineActivationDwell(
													screenX, msg.x, msg.y);
												if (fineActivated)
													continue;
												if (gestureDragged
													&& ApplyCandidateWidth(
														ProjectWidthFromScreenX(
															screenX - grabOffsetScreenX),
														true))
												{
													lastMoveScreenX = screenX;
													lastMoveScreenY = screenY;
													ResetHoldLockState();
													UpdateRendering(false);
												}
												else if (gestureDragged)
													UpdateHoldLockState(screenX, screenY);
												continue;
											}
											if (directTouchPreviewGesture)
											{
												lastTouchScreenX = screenX;
												lastTouchScreenY = screenY;
												double moveDx =
													screenX - pressScreenX;
												double moveDy =
													screenY - pressScreenY;
												if (!gestureDragged
													&& moveDx * moveDx + moveDy * moveDy
														> touchDragThresholdSquared)
												{
													// 超过 5 DIP 后永久归类为 Preview 拖动，回到原点也不再触发点击。
													gestureDragged = true;
													BeginBarMouseDrag(barUISet);
													barState.drawAttributeBar
														.thicknessPreviewDragging = true;
													UpdateRendering(false);
												}
												if (gestureDragged)
												{
													if (ApplyCandidateWidth(
														ProjectRelativePreviewWidth(screenX),
														true))
													{
														// 有效改值后重新起算静止会话；未改值则继续累计。
														lastMoveScreenX = screenX;
														lastMoveScreenY = screenY;
														ResetHoldLockState();
														UpdateRendering(false);
													}
													else UpdateHoldLockState(screenX, screenY);
												}
												continue;
											}
										if (precisionRelativeGesture)
										{
											if (!gestureDragged
												&& screenX != pressScreenX)
											{
												gestureDragged = true;
												BeginBarMouseDrag(barUISet);
												barState.drawAttributeBar
													.thicknessSliderDragging = true;
												UpdateRendering(false);
											}
											bool fineActivated = UpdateFineActivationDwell(
												screenX, msg.x, msg.y);
											if (fineActivated)
												continue;
											if (gestureDragged
												&& !barState.drawAttributeBar
													.thicknessSliderHoldLocked
												&& ApplyCandidateWidth(
													ProjectRelativePreviewWidth(screenX),
													valueAdjustAllowed))
											{
												lastMoveScreenX = screenX;
												lastMoveScreenY = screenY;
												ResetHoldLockState();
												UpdateRendering(false);
											}
											else if (!fineActivationDwellTracking)
												UpdateHoldLockState(screenX, screenY);
											continue;
										}
										if (!gestureDragged
											&& screenX != pressScreenX)
										{
											// 仅水平位移会把按下手势切换为真实的滑轨拖动。
											gestureDragged = true;
											BeginBarMouseDrag(barUISet);
											// 圆点未完全出现时，滑动只用于区分点击/拖动，不进入候选拖动态。
											if (valueAdjustAllowed
												&& !barState.drawAttributeBar
													.thicknessSliderDragging)
											{
												barState.drawAttributeBar
													.thicknessSliderDragging = true;
												UpdateRendering(false);
											}
										}
										bool fineActivated = UpdateFineActivationDwell(
											screenX, msg.x, msg.y);
										if (fineActivated)
											continue;

											if (gestureDragged
												&& !barState.drawAttributeBar
													.thicknessSliderHoldLocked
												&& ApplyCandidateWidth(
													ProjectWidthFromScreenX(
														screenX - grabOffsetScreenX),
													valueAdjustAllowed))
											{
												// 改值后重置静止保持计时。
												lastMoveScreenX = screenX;
												lastMoveScreenY = screenY;
												holdStillTracking = false;
												holdStillStartTick = 0;
												if (barState.drawAttributeBar
													.thicknessSliderHoldHintActive
													|| barState.drawAttributeBar
														.thicknessSliderHoldLocked
													|| static_cast<float>(
														barState.drawAttributeBar
															.thicknessSliderHoldProgress)
														> 0.0f)
												{
													barState.drawAttributeBar
														.thicknessSliderHoldHintActive =
														false;
													barState.drawAttributeBar
														.thicknessSliderHoldLocked =
														false;
													barState.drawAttributeBar
														.thicknessSliderHoldProgress =
														0.0f;
												}
												UpdateRendering(false);
											}
											else if (!fineActivationDwellTracking)
											{
												UpdateHoldLockState(
													screenX, screenY);
											}
											continue;
										}
										if (msg.message == WM_LBUTTONUP
											|| !msg.lbutton)
										{
											if (fineDialGesture)
											{
												POINT screenPoint = BarPointerScreenPoint(barUISet, msg);
												ApplyFineDialScreenX(
													static_cast<double>(screenPoint.x));
											}
											else if (fineDialPopupReturnGesture)
											{
												POINT screenPoint = BarPointerScreenPoint(barUISet, msg);
												double screenX = static_cast<double>(screenPoint.x);
												double screenY = static_cast<double>(screenPoint.y);
												lastTouchScreenX = screenX;
												lastTouchScreenY = screenY;
												bool sliderDragAlreadyStarted = gestureDragged;
												if (!gestureDragged
													&& PopupDragThresholdExceeded(
														screenX, screenY))
												{
													BeginSliderFromFineDialPopup(screenX);
												}
												else if (sliderDragAlreadyStarted)
												{
													ApplyCandidateWidth(
														ProjectWidthFromScreenX(
															screenX - grabOffsetScreenX),
														true);
												}
											}
											else if (sliderPopupGesture)
											{
												POINT screenPoint = BarPointerScreenPoint(barUISet, msg);
												double screenX = static_cast<double>(screenPoint.x);
												double screenY = static_cast<double>(screenPoint.y);
												lastTouchScreenX = screenX;
												lastTouchScreenY = screenY;
												if (!gestureDragged
													&& PopupDragThresholdExceeded(
														screenX, screenY))
												{
													gestureDragged = true;
													BeginBarMouseDrag(barUISet);
													barState.drawAttributeBar
														.thicknessSliderDragging = true;
												}
												if (gestureDragged)
												{
													ApplyCandidateWidth(
														ProjectWidthFromScreenX(
															screenX - grabOffsetScreenX),
														true);
												}
											}
											else if (directTouchPreviewGesture)
											{
												POINT screenPoint = BarPointerScreenPoint(barUISet, msg);
												double moveDx = static_cast<double>(
													screenPoint.x) - pressScreenX;
												double moveDy = static_cast<double>(
													screenPoint.y) - pressScreenY;
												if (!gestureDragged
													&& moveDx * moveDx + moveDy * moveDy
														> touchDragThresholdSquared)
												{
													gestureDragged = true;
													BeginBarMouseDrag(barUISet);
													barState.drawAttributeBar
														.thicknessPreviewDragging = true;
												}
												if (gestureDragged)
													ApplyCandidateWidth(
														ProjectRelativePreviewWidth(
															static_cast<double>(screenPoint.x)),
														true);
											}
											else if (precisionRelativeGesture)
											{
												POINT screenPoint = BarPointerScreenPoint(barUISet, msg);
												if (!gestureDragged
													&& static_cast<double>(screenPoint.x)
														!= pressScreenX)
												{
													gestureDragged = true;
													BeginBarMouseDrag(barUISet);
												}
												if (gestureDragged)
													ApplyCandidateWidth(
														ProjectRelativePreviewWidth(
															static_cast<double>(screenPoint.x)),
														valueAdjustAllowed);
											}
											break;
										}

										// 其他鼠标消息仍更新静止计时。
										if (pointerUsesTouchCoordinates)
										{
											if (!fineDialPopupReturnGesture
												|| gestureDragged)
											{
												POINT clientPoint{
													static_cast<LONG>(lastTouchScreenX),
													static_cast<LONG>(lastTouchScreenY) };
														bool fineActivated = BarScreenToLayout(barUISet,
															clientPoint) && UpdateFineActivationDwell(
														lastTouchScreenX,
														clientPoint.x, clientPoint.y);
												if (!fineActivated
													&& !fineActivationDwellTracking
													&& !fineDragActivationArmed)
												{
													UpdateHoldLockState(
														lastTouchScreenX,
														lastTouchScreenY);
												}
											}
										}
										else if ((!fineDialPopupReturnGesture
												|| gestureDragged)
											&& !fineDragActivationArmed
											&& !fineActivationDwellTracking)
										{
											POINT cursorPoint = BarPointerScreenPoint(barUISet, msg);
											if (barUISet.interaction->barPointerSampleReady)
											{
												UpdateHoldLockState(
													static_cast<double>(cursorPoint.x),
													static_cast<double>(cursorPoint.y));
											}
										}
									}

									bool gestureCaptured = barState.drawAttributeBar
										.thicknessSliderCapture;
									if (gestureCaptured)
										ApplyMainAttributeCapture(barUISet, floating_window,
											BarThicknessSliderCaptureMessage,
											BarThicknessSliderCaptureStop, static_cast<LPARAM>(MainGestureCaptureTicket(barUISet)));
									bool holdLockedAtRelease =
										barState.drawAttributeBar
											.thicknessSliderHoldLocked;
									barState.drawAttributeBar
										.thicknessSliderPressed = false;
									// 真实松手后统一结束提示与锁定会话。
									barState.drawAttributeBar
										.thicknessSliderHoldHintActive = false;
									barState.drawAttributeBar
										.thicknessSliderHoldLocked = false;
									barState.drawAttributeBar
										.thicknessSliderHoldProgress = 0.0f;
									bool gestureCompleted = msg.message == WM_LBUTTONUP
										&& !touchGestureCancelled
										&& !offSignal && !msg.lbutton
										&& barState.drawAttribute && !barState.fold
										&& stateMode.StateModeSelect
											== StateModeSelectEnum::IdtPen
										&& stateMode.Pen.ModeSelect
											== gesturePenMode;
									// 抬笔反馈按松手前的手势类型判定：Slider 浮窗轻点随后会进入 FineDial（改写 fineDialGesture），不能因此漏震。
									const bool releaseActivation = gestureCompleted
										&& !fineDialGesture && !fineDragActivationArmed;
									bool activationPreviewHandoffPending = fineDialGesture
										&& barState.drawAttributeBar.thicknessViewMode
											== ThicknessViewMode::FineDial
										&& !barState.drawAttributeBar
											.thicknessFineDialActivationPreviewActive
										&& static_cast<float>(barState.drawAttributeBar
											.thicknessFineDialActivationPreviewProgress) > 0.0f;
									// 正常完成保留 renderer 尚未消费的 handoff；取消路径必须清零。
									if (!gestureCompleted || !activationPreviewHandoffPending)
										EndFineActivationRecognition();
									bool keepFineDialAfterModeChange = fineDialGesture
										&& penModeChanged && !offSignal
										&& ThicknessSliderAvailable();
									if (fineDragActivationArmed)
									{
										barState.drawAttributeBar.thicknessSliderDragging = false;
										barState.drawAttributeBar.thicknessPreviewDragging = false;
										barState.drawAttributeBar.thicknessSliderCandidateWidth = 0.0f;
										if (gestureCompleted)
										{
											// 未过 slop 的 Drag Zone 手势完整恢复按下前状态。
											barState.drawAttributeBar.thicknessViewMode =
												viewModeAtPress;
											barState.drawAttributeBar.thicknessSliderHover =
												hoverAtPress;
											barState.drawAttributeBar.thicknessSliderPinned =
												pinnedAtPress;
										}
										else
											CloseThicknessSlider(false);
									}
									else if (fineDialGesture)
									{
										barState.drawAttributeBar.thicknessSliderDragging = false;
										barState.drawAttributeBar.thicknessPreviewDragging = false;
										barState.drawAttributeBar.thicknessSliderHover = false;
										barState.drawAttributeBar.thicknessSliderPinned = false;
										if (gestureCompleted)
										{
											barState.drawAttributeBar.thicknessViewMode =
												ThicknessViewMode::FineDial;
											EndThicknessFineDialDrag(holdLockedAtRelease);
										}
										else
										{
											CancelThicknessFineDialSelection();
											if (keepFineDialAfterModeChange)
												barState.drawAttributeBar.thicknessViewMode =
													ThicknessViewMode::FineDial;
											else CloseThicknessSlider(false);
										}
									}
									else if (fineDialPopupReturnGesture)
									{
										barState.drawAttributeBar.thicknessSliderDragging = false;
										barState.drawAttributeBar.thicknessPreviewDragging = false;
										barState.drawAttributeBar.thicknessSliderHover = false;
										if (gestureCompleted)
										{
											if (!gestureDragged)
											{
												// FineDial 浮窗轻点在真实抬起时提交，并回到 Slider。
												CommitThicknessFineDialSelection();
											}
											else if (candidateChanged)
												SetInteractionPenWidthIfRevision(barUISet, finalWidth, gestureRevision, true);
											barState.drawAttributeBar
												.thicknessSliderCandidateWidth = 0.0f;
											barState.drawAttributeBar.thicknessViewMode =
												ThicknessViewMode::Slider;
											barState.drawAttributeBar.thicknessSliderPinned =
												thicknessFineDialReturnPinned;
										}
										else
										{
											CancelThicknessFineDialSelection();
											CloseThicknessSlider(false);
										}
									}
									else if (sliderPopupGesture
										&& gestureCompleted && !gestureDragged)
									{
										barState.drawAttributeBar.thicknessSliderDragging = false;
										barState.drawAttributeBar.thicknessPreviewDragging = false;
										barState.drawAttributeBar
											.thicknessSliderCandidateWidth = 0.0f;
										// Slider 浮窗轻点只在抬起后进入 FineDial，避免按下即切换。
										ActivateFineDialDrag(
											pressScreenX, static_cast<double>(initialWidth), false);
										EndThicknessFineDialDrag(false);
									}
									else
									{
										bool canCommit = gestureCompleted
											&& candidateChanged;
										if (canCommit)
											SetInteractionPenWidthIfRevision(barUISet, finalWidth, gestureRevision, true);
										barState.drawAttributeBar.thicknessSliderDragging = false;
										barState.drawAttributeBar.thicknessPreviewDragging = false;
										barState.drawAttributeBar.thicknessSliderCandidateWidth = 0.0f;
										if (directTouchPreviewGesture)
										{
											// 点击在抬手时才展开；拖动结束后继续保留 Preview。
											barState.drawAttributeBar.thicknessSliderHover = false;
											barState.drawAttributeBar.thicknessSliderPinned =
												gestureCompleted && !gestureDragged;
										}
										else if (gestureCompleted && gestureDragged)
											barState.drawAttributeBar.thicknessSliderPinned =
												pinnedAtPress || !hoverAtPress;
										else if (gestureCompleted && !pressTracksSliderThumb)
											barState.drawAttributeBar.thicknessSliderPinned = true;
										barState.drawAttributeBar.thicknessViewMode =
											gestureCompleted
												&& (barState.drawAttributeBar.thicknessSliderPinned
													|| barState.drawAttributeBar.thicknessSliderHover)
												? ThicknessViewMode::Slider
												: ThicknessViewMode::Preview;
									}
								// 滑块 / 预览 / FineDial 浮窗在真实抬笔时激活反馈，轻点与拖动都震；取消不震（长按锁定已震的由同接触去重吸收）。
								if (releaseActivation)
									Inkeys::UI::UI3::NotifyActivation();
								if (gestureCompleted
									&& !fineDialGesture && !fineDragActivationArmed)
								{
									auto annotationInfoHit = shapeMap[
										BarUISetShapeEnum::
											DrawAttributeBar_ThicknessAnnotationInfoHit];
									auto overflowInfoHit = shapeMap[
										BarUISetShapeEnum::
											DrawAttributeBar_ThicknessOverflowInfoHit];
									bool annotationPopupInteractive =
										barState.drawAttributeBar.thicknessAnnotationHover
										|| barState.drawAttributeBar.thicknessAnnotationHoverGrace
										|| barState.drawAttributeBar.thicknessAnnotationPinned;
									bool overflowPopupInteractive =
										barState.drawAttributeBar.thicknessOverflowHover
										|| barState.drawAttributeBar.thicknessOverflowHoverGrace
										|| barState.drawAttributeBar.thicknessOverflowPinned;
									const bool annotationInside =
										(annotationInfoHit && IsPresentedBarVisualHit(barUISet, annotationInfoHit, msg.x, msg.y))
										|| (annotationPopupInteractive && barUISet.IsPresentedPanelAt(BarPanelId::AnnotationTooltip, msg.x, msg.y));
									const bool overflowInside =
										(overflowInfoHit && IsPresentedBarVisualHit(barUISet, overflowInfoHit, msg.x, msg.y))
										|| (overflowPopupInteractive && barUISet.IsPresentedPanelAt(BarPanelId::OverflowTooltip, msg.x, msg.y));
									const auto tooltipFront = barUISet.panelStack.FrontPanelIf([&](const PanelStackEntry& entry) {
										return (entry.id == static_cast<PanelId>(BarPanelId::AnnotationTooltip) && annotationInside)
											|| (entry.id == static_cast<PanelId>(BarPanelId::OverflowTooltip) && overflowInside);
									});
									const bool annotationPointerInside = tooltipFront == static_cast<PanelId>(BarPanelId::AnnotationTooltip);
									const bool overflowPointerInside = tooltipFront == static_cast<PanelId>(BarPanelId::OverflowTooltip);
									// 内层捕获循环不会处理普通 hover，抬起后统一重算提示和宽限期。
									UpdateTooltipHover(
										AnnotationTooltipAvailable(),
										annotationPointerInside,
										barState.drawAttributeBar.thicknessAnnotationHover,
										barState.drawAttributeBar.thicknessAnnotationPinned,
										barState.drawAttributeBar.thicknessAnnotationHoverGrace,
										BarThicknessAnnotationTooltipGraceTimerId);
									UpdateTooltipHover(
										OverflowTooltipAvailable(),
										overflowPointerInside,
										barState.drawAttributeBar.thicknessOverflowHover,
										barState.drawAttributeBar.thicknessOverflowPinned,
										barState.drawAttributeBar.thicknessOverflowHoverGrace,
										BarThicknessOverflowTooltipGraceTimerId);
					bool overflowUiActive =
						barState.drawAttributeBar.thicknessOverflowHover
						|| barState.drawAttributeBar.thicknessOverflowHoverGrace
						|| barState.drawAttributeBar.thicknessOverflowPinned;
									if (directTouchPreviewGesture)
										barState.drawAttributeBar.thicknessSliderHover = false;
									else
										barState.drawAttributeBar.thicknessSliderHover =
											!overflowUiActive
											&& ((sliderHit && IsPresentedBarVisualHit(barUISet, sliderHit, msg.x, msg.y))
												|| IsBarThicknessPreviewPopupHit(
													barUISet, msg.x, msg.y)
												|| IsBarThicknessPrecisionDragHit(
													barUISet, msg.x, msg.y));
									barState.drawAttributeBar.thicknessViewMode =
										barState.drawAttributeBar.thicknessSliderPinned
											|| barState.drawAttributeBar.thicknessSliderHover
											? ThicknessViewMode::Slider
											: ThicknessViewMode::Preview;
								}
								else if (!gestureCompleted
									&& !fineDialGesture && !fineDragActivationArmed)
									CloseThicknessSlider(false);
								if (!ThicknessSliderAvailable()
									|| (penModeChanged && !fineDialGesture))
									CloseThicknessSlider(false);
								UpdateRendering();
								SuppressHoverUntilPointerMove();
									ClearBarInteractionMessages(barUISet,
									EM_MOUSE, floating_window);
							}
						}
					}
				}
			co_return continueFlag
				? BarInteractionStageResult::PassThrough
				: BarInteractionStageResult::Consumed;
	}

	// 下面几个是绘制面板按钮的动作本身，鼠标、触摸与插件共用；判定点击与按压外观在各自的调用方。
	void ApplyPenTool(PenToolSelectionEnum tool)
	{
		if (!barUISet.CanExecuteInputAction("pen-tool")) return;
		const bool expectedChange = PenToolSelectionWouldChange(tool);
		if (expectedChange)
		{
			// 先撤销 Fine Dial 候选，再发布新笔型，避免渲染线程吞掉量程过渡。
			ClosePenTypeMenu();
			if (barState.drawAttributeBar.thicknessViewMode == ThicknessViewMode::FineDial)
				CancelThicknessFineDialSelection();
		}
		const bool changed = ChangeStateModeToPenTool(tool);
		if (changed && !expectedChange)
		{
			// PPT 在预检与提交间接管时，仍收尾旧面板；最终工具由锁内事务决定。
			ClosePenTypeMenu();
			if (barState.drawAttributeBar.thicknessViewMode == ThicknessViewMode::FineDial)
				CancelThicknessFineDialSelection();
		}
		if (changed || expectedChange)
		{
			// 工具样式由统一状态刷新投影，避免在此前单独读取另一代状态。
			UpdateRendering();
		}
	}

	bool SelectLaserPen()
	{
		ClosePenTypeMenu();
		CloseThicknessSlider(true);
		if (!barUISet.CanExecuteInputAction("laser")) return false;
		ChangeStateModeToPenTool(PenToolSelectionEnum::Laser);
		UpdateRendering();
		return true;
	}

	// 开合笔型菜单。双击保护内，或旧菜单还没收完而方向已变时返回假。
	bool TogglePenTypeMenu()
	{
		auto& attribute = barState.drawAttributeBar;
		if (attribute.penTypeMenuOpen)
		{
			if (!barUISet.TryBeginToggle(BarToggleChannel::PenTypeMenu)) return false;
			ClosePenTypeMenu();
			return true;
		}
		const bool directionLocked = attribute.penTypeMenuDirectionLocked;
		const bool canResumeClosingMenu = directionLocked
			&& static_cast<bool>(attribute.penTypeMenuOpenBelow) == static_cast<bool>(barState.widgetPosition.primaryBar)
			&& attribute.penTypeMenuAnchorMode == static_cast<int>(stateMode.Pen.ModeSelect);
		if ((directionLocked && !canResumeClosingMenu) || !barUISet.TryBeginToggle(BarToggleChannel::PenTypeMenu)) return false;
		// FineDial 在笔型菜单期间保持；实际切换时再取消旧候选。
		if (attribute.thicknessViewMode != ThicknessViewMode::FineDial) CloseThicknessSlider(true);
		CloseThicknessOverflowTooltip();
		if (!directionLocked)
		{
			attribute.penTypeMenuOpenBelow = barState.widgetPosition.primaryBar;
			attribute.penTypeMenuAnchorMode = static_cast<int>(stateMode.Pen.ModeSelect);
			attribute.penTypeMenuDirectionLocked = true;
		}
		// 同方向快速反向时从当前进度续接。
		attribute.penTypeMenuOpen = true;
		return true;
	}

	// 粗细“调节”按钮：精调时确认当前值，否则固定或收起滑块。
	bool ActivateThicknessAdjust(bool fineDialAtPress, bool sliderPinnedAtPress, const StateModeClass& pressState)
	{
		auto& attribute = barState.drawAttributeBar;
		if (fineDialAtPress)
		{
			const bool confirm = stateMode.StateModeSelect == StateModeSelectEnum::IdtPen
				&& GetBarThicknessSliderRange(pressState.Pen.ModeSelect, barStyle.dpiZoom, pressState).supported
				&& barState.drawAttribute && !barState.fold && attribute.thicknessViewMode == ThicknessViewMode::FineDial;
			if (confirm)
			{
				// 抬手时仍是有效 FineDial，才提交并允许 Popup 原地收尾。
				CommitThicknessFineDialSelection();
				CloseThicknessSlider(false);
			}
			// 生命周期收起可能先于合成抬手，避免请求残留到后续会话。
			attribute.thicknessFineDialPopupExitLatchRequested = confirm;
			return confirm;
		}
		if (!barUISet.TryBeginToggle(BarToggleChannel::ThicknessAdjust)) return false;
		attribute.thicknessSliderPinned = !sliderPinnedAtPress;
		attribute.thicknessViewMode = sliderPinnedAtPress ? ThicknessViewMode::Preview : ThicknessViewMode::Slider;
		attribute.thicknessSliderHover = false;
		return true;
	}

	// ---- 插件请求的点击（inkeys.ui）----
	// 在 Run 的顶层执行；用户仍按着主栏时不取，留在队列里等松手或到期。是否可点只看 PluginElements 现算的结果，与插件读到的是同一套判断。
	void RunPluginActions()
	{
		const auto owner = PluginActionOwner(barUISet);
		if (!owner) return;
		auto& center = Inkeys::Plugin::GlobalUiCenter();
		for (unsigned budget = 0; budget != 16 && !InteractionCancelled(barUISet) && PluginActionsPending(barUISet); ++budget)
		{
			auto action = center.Take(*owner);
			if (!action) return;
			auto result = Inkeys::Plugin::UiActionResult::Unavailable;
			try { result = ExecutePluginAction(*action); }
			catch (...) {}
			Inkeys::Plugin::CompleteUiAction(*action, result);
			center.MarkDirty();
		}
	}

	Inkeys::Plugin::UiActionResult ExecutePluginAction(const Inkeys::Plugin::UiAction& action)
	{
		using Result = Inkeys::Plugin::UiActionResult;
		namespace Plugin = Inkeys::Plugin;
		const auto set = barUISet.PluginElements();
		const auto found = std::find_if(set.elements.begin(), set.elements.end(), [&](const auto& element) { return element.id == action.element; });
		if (found == set.elements.end()) return Result::NotFound;
		const bool longPress = action.kind == Plugin::UiActionKind::LongPress;
		if (longPress && !(found->flags & Plugin::UiElementLongPress)) return Result::NotSupported;
		if (!(found->flags & Plugin::UiElementEnabled)) return Result::Unavailable;

		auto* const context = CurrentWorkerContext(barUISet);
		if (!context) return Result::Unavailable;
		stateMode = GetStateModeSnapshot();
		// 把这次操作钉在当前场景上，执行时仍走与指针相同的场景核对；没有指针接触，也不触发笔的震动。
		struct Identity
		{
			MainInteractionAwaitContext& context;
			std::optional<BarActionIdentity> previous;
			~Identity() { context.action = std::move(previous); }
		} identity{ *context, std::exchange(context->action, CaptureBarAction(barUISet, {})) };
		Inkeys::UI::UI3::ActivationFeedbackScope silent({});
		const bool performed = PerformPluginAction(found->id, found->list, longPress);
		UpdateRendering();
		if (performed) return Result::Ok;
		// 没有执行：如实报告，不当作成功。状态恰好变了、现在不能点的算“不可用”；
		// 其余是开合合并窗口内的重复点击，或业务暂时不受理，可以稍后再试。
		const auto now = barUISet.PluginElements();
		const auto still = std::find_if(now.elements.begin(), now.elements.end(), [&](const auto& element) { return element.id == action.element; });
		return still != now.elements.end() && (still->flags & Plugin::UiElementEnabled) ? Result::Busy : Result::Unavailable;
	}

	bool PerformPluginAction(const std::string& id, const std::string& list, bool longPress)
	{
		if (list.starts_with("geometry")) return barUISet.geometryAttribute.ExecutePlugin(barUISet, id, longPress);
		if (list.starts_with("eraser.")) return barUISet.eraserAttribute.ExecutePlugin(barUISet, id);
		if (list == "recall") return barUISet.ActivateRecallPopupCommand();
		if (list == "bar" || list == "more") return PerformPluginBarAction(id, list == "more");
		if (list == "picker")
		{
			const auto part = id == "picker/Close" ? ColorPickerPart::Close : ColorPickerPart::Tone;
			barUISet.colorPicker.Activate(part);
			if (part == ColorPickerPart::Tone) ProjectCurrentColorPickerPoint();
			return true;
		}
		if (list == "pager.presentation")
		{
			using Inkeys::UI::PageControl::PresentationButton;
			return Inkeys::UI::PageControl::PressPresentationButton(id.ends_with("/Next") ? PresentationButton::Next
				: id.ends_with("/Previous") ? PresentationButton::Previous : PresentationButton::Page);
		}
		const auto key = std::string_view(id).substr(list.size() + 1);
		auto& attribute = barState.drawAttributeBar;
		if (list == "draw.colors")
		{
			const auto& keys = Inkeys::UI::Bar::DrawColorKeys();
			const auto index = static_cast<std::size_t>(std::find(keys.begin(), keys.end(), key) - keys.begin());
			if (index + 1 >= keys.size()) { ToggleDrawColorPicker(); return true; }
			const auto color = GetPresetColor(static_cast<BarThemePresetColorEnum>(index));
			if (!SetInteractionPenColor(barUISet, Inkeys::Color::SetAlphaR(color, 255), true, StateModeTransitionRevision())) return false;
			if (attribute.colorPickerOpen) ProjectCurrentColorPickerPoint();
			return true;
		}
		if (list == "draw.pens")
		{
			if (key == "Laser") return SelectLaserPen();
			const auto tool = key == "Highlighter" ? PenToolSelectionEnum::Highlighter
				: key == "HardPen" ? PenToolSelectionEnum::HardPen : PenToolSelectionEnum::SoftPen;
			if (!barUISet.CanExecuteInputAction("pen-tool")) return false;
			ApplyPenTool(tool);
			return true;
		}
		if (list == "draw.penMenu")
		{
			if (key == "Open") return TogglePenTypeMenu();
			ClosePenTypeMenu();
			return true;
		}
		if (list == "draw.thickness")
		{
			const bool fineDial = attribute.thicknessViewMode == ThicknessViewMode::FineDial;
			const int index = key == "Fine" ? 0 : key == "Medium" ? 1 : key == "Coarse" ? 2 : -1;
			if (index < 0) return ActivateThicknessAdjust(fineDial, attribute.thicknessSliderPinned, stateMode);
			if (fineDial) CancelThicknessFineDialSelection();
			return SetInteractionPenWidthPresetIfRevision(barUISet, index, StateModeTransitionRevision());
		}
		return false;
	}

	bool PerformPluginBarAction(const std::string& id, bool inMore)
	{
		if (id == Inkeys::Plugin::BarElementMain)
		{
			if (!barUISet.TryBeginToggle(BarToggleChannel::Main)) return false;
			ToggleMainFold();
			return true;
		}
		if (id == Inkeys::Plugin::BarElementMore) { ClosePenTypeMenu(); return ToggleMore(); }
		if (id == "more/Close") { barState.moreExpanded = false; return true; }
		if (id == Inkeys::BarButtonId::Clean)
		{
			ClosePenTypeMenu();
			return barButtonSet.ExecuteClearClick(false);
		}
		const auto preset = id == Inkeys::Plugin::BarElementClickThrough ? BarButtonPresetEnum::Pierce
			: id == Inkeys::Plugin::BarElementCanvasDebug ? BarButtonPresetEnum::CanvasDebug : BarButtonPresetEnum::None;
		vector<shared_ptr<BarButtonClass>> buttons;
		if (inMore)
		{
			auto more = barButtonSet.GetMoreButtonSnapshot();
			buttons = std::move(more.explicitMore);
			buttons.insert(buttons.end(), more.forcedOverflow.begin(), more.forcedOverflow.end());
		}
		else buttons = barButtonSet.buttonList.Snapshot();
		for (const auto& button : buttons)
		{
			if (!button || !button->IsVisible()) continue;
			if (preset != BarButtonPresetEnum::None ? button->preset.load() != preset : button->id != id) continue;
			// 当前工具的按钮再点一次是开合面板，双击保护内会被静默合并；先问一声，不把它报告成成功。
			const auto channel = button->preset.load() == BarButtonPresetEnum::Draw ? std::optional(BarToggleChannel::DrawAttribute)
				: button->preset.load() == BarButtonPresetEnum::Geometry ? std::optional(BarToggleChannel::GeometryAttribute)
				: button->preset.load() == BarButtonPresetEnum::Eraser ? std::optional(BarToggleChannel::EraserAttribute) : std::nullopt;
			if (channel && button->state->state == WidgetState::Selected && !barUISet.CanBeginToggle(*channel)) return false;
			ClosePenTypeMenu();
			if (inMore && button->closeMoreAfterAction) barState.moreExpanded = false;
			return barUISet.DispatchButtonAction(*button) && !barUISet.ClickRefused();
		}
		return false;
	}

	InteractionTask<BarInteractionStageResult> HandleDrawAttributePointerStage()
	{
		auto SelectPenTool = [&](PenToolSelectionEnum tool)
			{
				// 硬笔 / 软笔 / 荧光笔按钮自行判定抬起点击后进入此处，认定即激活反馈。
				Inkeys::UI::UI3::NotifyActivation();
				ApplyPenTool(tool);
			};
			bool continueFlag = true;
			{

				// 颜色选择：OnPress 保留最后激活项，穿过留白/自定义入口时不新增业务动作。
				if (continueFlag && msg.message == WM_LBUTTONDOWN)
				{
					auto HitSwatch = [&](std::uint64_t active = 0) -> std::uint64_t
					{
						for (size_t i = 0; i < barUISet.drawAttributeSwatchFeedback.size(); ++i)
						{
							if (i + 1 == active) continue;
							auto swatch = shapeMap[static_cast<BarUISetShapeEnum>(
								static_cast<int>(BarUISetShapeEnum::DrawAttributeBar_ColorSelect1) + i)];
							if (swatch && IsPresentedBarVisualHit(barUISet, swatch, msg.x, msg.y)) return i + 1;
						}
						if (active)
						{
							auto swatch = shapeMap[static_cast<BarUISetShapeEnum>(
								static_cast<int>(BarUISetShapeEnum::DrawAttributeBar_ColorSelect1) + active - 1)];
							if (swatch && IsPresentedBarVisualHit(barUISet, swatch, msg.x, msg.y)) return active;
						}
						return 0;
					};
					const auto initialHit = HitSwatch();
					if (initialHit)
					{
						continueFlag = false;
						GestureConfig config;
						config.activation = GestureActivation::OnPress;
						PointerGestureRecognizer gesture(config);
						ButtonPointerState pointer;
						std::uint64_t pressedSwatch = 0, activeSwatch = initialHit;
						auto ApplySwatch = [&](std::uint64_t hit)
						{
							auto swatch = shapeMap[static_cast<BarUISetShapeEnum>(
								static_cast<int>(BarUISetShapeEnum::DrawAttributeBar_ColorSelect1) + hit - 1)];
							SetInteractionPenColor(barUISet, Inkeys::Color::SetAlphaR(swatch->fill.value().tar, 255));
							if (barState.drawAttributeBar.colorPickerOpen) ProjectCurrentColorPickerPoint();
							UpdateRendering();
						};
						auto UpdateSwatch = [&](ButtonPointerEvent event, std::uint64_t hit)
						{
							// 视觉只压当前命中项，业务识别器则跨留白保留最后选择。
							const auto feedback = pointer.Update(event == ButtonPointerEvent::Move && hit && hit != pressedSwatch
								? ButtonPointerEvent::Down : event, hit);
							pressedSwatch = feedback.pressed;
							for (size_t i = 0; i < barUISet.drawAttributeSwatchFeedback.size(); ++i)
								barUISet.drawAttributeSwatchFeedback[i].pressed = pressedSwatch == i + 1;
							const auto update = gesture.Update({event, InteractionClock::now(),
								static_cast<double>(msg.x), static_cast<double>(msg.y), hit});
							bool activated = false;
							// 识别器 OnPress 发出的 Click 即按下改色，由原语自动激活；跨块拖选的后续 Click 由同接触去重吸收。
							for (size_t i = 0; i < update.count; ++i)
								if (update.events[i].kind == GestureKind::Click)
								{
									activeSwatch = update.events[i].target;
									ApplySwatch(activeSwatch);
									activated = true;
								}
							if (!activated && feedback.previousPressed != feedback.pressed) UpdateRendering(false);
						};
						StopIndependentHover(hoveredIndependentButton, true, true);
						hoveredIndependentButton = IndependentHoverTargetEnum::None;
						UpdateSwatch(ButtonPointerEvent::Down, initialHit);
						PrepareBarMouseDragTracking(barUISet);
						BeginBarMouseDrag(barUISet); // 按下即改色，结束仅退休连续会话。
						while (true)
						{
							if (!(co_await AwaitNextBarInteractionMessage(msg, EM_MOUSE, floating_window)))
							{
								co_return BarInteractionStageResult::Shutdown;
							}
							const auto event = IsBarPointerCancelMessage(msg) ? ButtonPointerEvent::Cancel
								: (!msg.lbutton ? ButtonPointerEvent::Up : ButtonPointerEvent::Move);
							UpdateSwatch(event, HitSwatch(activeSwatch));
							if (event == ButtonPointerEvent::Cancel || event == ButtonPointerEvent::Up) break;
						}
						SuppressHoverUntilPointerMove();
						ClearBarInteractionMessages(barUISet, EM_MOUSE, floating_window);
					}
				}

				// 粗细预设和滑块固定入口
				if (continueFlag && barState.drawAttribute)
				{
					struct ThicknessButtonInteraction
					{
						BarUISetShapeEnum shape;
						IdtAtomic<bool>* pressed;
						int presetIndex;
					};
					const ThicknessButtonInteraction thicknessButtons[] =
					{
						{ BarUISetShapeEnum::DrawAttributeBar_ThicknessFine,
							&barState.drawAttributeBar.thicknessFinePress, 0 },
						{ BarUISetShapeEnum::DrawAttributeBar_ThicknessMedium,
							&barState.drawAttributeBar.thicknessMediumPress, 1 },
						{ BarUISetShapeEnum::DrawAttributeBar_ThicknessCoarse,
							&barState.drawAttributeBar.thicknessCoarsePress, 2 },
						{ BarUISetShapeEnum::DrawAttributeBar_ThicknessAdjust,
							&barState.drawAttributeBar.thicknessAdjustPress, -1 },
					};
					bool laserThicknessPresetMode = IsLaserThicknessPresetMode(stateMode);
					bool thicknessPresetMode = laserThicknessPresetMode
						|| PenModeUsesThicknessPresets(stateMode.Pen.ModeSelect, stateMode);
						for (const auto& button : thicknessButtons)
						{
							bool visible = thicknessPresetMode
								&& (!laserThicknessPresetMode || button.presetIndex >= 0);
							auto obj = shapeMap[button.shape];
							if (!visible || !obj
								|| !IsPresentedBarVisualHit(barUISet, obj, msg.x, msg.y))
								continue;

							continueFlag = false;
							if (msg.message == WM_LBUTTONDOWN)
							{
								bool clickCompleted = false;
								const auto pressState = GetStateModeVersionedSnapshot();
								const auto toolRevisionAtPress = pressState.revision;
								const bool laserPresetAtPress =
									IsLaserThicknessPresetMode(pressState.state);
								if (pressState.state.StateModeSelect != StateModeSelectEnum::IdtPen ||
									(!laserPresetAtPress && !PenModeUsesThicknessPresets(
										pressState.state.Pen.ModeSelect, pressState.state)) ||
									(laserPresetAtPress && button.presetIndex < 0))
									continue;
								bool fineDialAtPress =
									barState.drawAttributeBar.thicknessViewMode
										== ThicknessViewMode::FineDial;
								bool sliderPinnedAtPress = button.presetIndex < 0
									&& barState.drawAttributeBar
										.thicknessSliderPinned;
								if (button.presetIndex < 0)
								{
									// 按下阶段只显示缩放/按压色，展开状态留到有效抬手再切换。
									barState.drawAttributeBar
										.thicknessSliderHover = false;
								}
								ButtonPointerState pointer;
								*button.pressed = pointer.Update(ButtonPointerEvent::Down, 1).pressed != 0;
								StopIndependentHover(hoveredIndependentButton, true, true);
								hoveredIndependentButton =
									IndependentHoverTargetEnum::None;
								UpdateRendering(false);
								while (true)
								{
									if (!(co_await AwaitNextBarInteractionMessage(
										msg, EM_MOUSE, floating_window)))
									{
										co_return BarInteractionStageResult::Shutdown;
									}
									const auto result = pointer.Update(IsBarPointerCancelMessage(msg)
										? ButtonPointerEvent::Cancel
										: (!msg.lbutton ? ButtonPointerEvent::Up : ButtonPointerEvent::Move),
										IsPresentedBarVisualHit(barUISet, obj, msg.x, msg.y) ? 1 : 0);
									*button.pressed = result.pressed != 0;
									if (result.pressed || result.activate)
									{
										if (result.activate)
										{
											if (StateModeTransitionRevision() != toolRevisionAtPress)
											{
												if (fineDialAtPress) CancelThicknessFineDialSelection();
												break;
											}
											if (button.presetIndex >= 0)
											{
												if (fineDialAtPress)
													CancelThicknessFineDialSelection();
												(void)SetInteractionPenWidthPresetIfRevision(barUISet, button.presetIndex, toolRevisionAtPress);
											}
											else (void)ActivateThicknessAdjust(fineDialAtPress, sliderPinnedAtPress, pressState.state);
											clickCompleted = true;
											break;
										}
									}
									else break;
								}
								// 先合并抬手态与展开目标，再只唤醒一次，避免旋转早于缩放/颜色恢复。
								*button.pressed = false;
								UpdateRendering(clickCompleted && button.presetIndex >= 0);
								SuppressHoverUntilPointerMove();
									ClearBarInteractionMessages(barUISet,
									EM_MOUSE, floating_window);
							}
						break;
					}
				}

				// 当前选中且支持标注线的笔型才拥有扩展菜单入口。
				if (continueFlag && barState.drawAttribute
					&& !barState.fold
					&& !stateMode.laserActive
					&& PenModeSupportsAnnotationLine(
						stateMode.Pen.ModeSelect))
				{
					auto extension = shapeMap[
						BarUISetShapeEnum::DrawAttributeBar_PenTypeExtensionHit];
					if (extension && IsPresentedBarVisualHit(barUISet, extension, msg.x, msg.y))
					{
						continueFlag = false;
						if (msg.message == WM_LBUTTONDOWN)
						{
							ButtonPointerState pointer;
							barState.drawAttributeBar.penTypeExtensionPress =
								pointer.Update(ButtonPointerEvent::Down, 1).pressed != 0;
							StopIndependentHover(
								hoveredIndependentButton, true, true);
							hoveredIndependentButton =
								IndependentHoverTargetEnum::None;
							UpdateRendering(false);
							bool clickCompleted = false;
							while (true)
							{
								if (!(co_await AwaitNextBarInteractionMessage(
									msg, EM_MOUSE, floating_window)))
								{
									co_return BarInteractionStageResult::Shutdown;
								}
								const auto result = pointer.Update(IsBarPointerCancelMessage(msg)
									? ButtonPointerEvent::Cancel
									: (!msg.lbutton ? ButtonPointerEvent::Up : ButtonPointerEvent::Move),
									IsPresentedBarVisualHit(barUISet, extension, msg.x, msg.y) ? 1 : 0);
								barState.drawAttributeBar.penTypeExtensionPress = result.pressed != 0;
								if (!result.pressed && !result.activate) break;
								if (result.activate)
								{
									clickCompleted = true;
									(void)TogglePenTypeMenu();
									break;
								}
							}
							barState.drawAttributeBar.penTypeExtensionPress = false;
							UpdateRendering(false);
							if (clickCompleted) SuppressHoverUntilPointerMove();
							ClearBarInteractionMessages(barUISet,
								EM_MOUSE, floating_window);
						}
					}
				}

				// 激光笔
				if (auto obj = shapeMap[BarUISetShapeEnum::DrawAttributeBar_Laser]; continueFlag && IsPresentedBarVisualHit(barUISet, obj, msg.x, msg.y))
				{
					continueFlag = false;
					if (msg.message == WM_LBUTTONDOWN)
					{
						barState.drawAttributeBar.laserPress = true;
						StopIndependentHover(hoveredIndependentButton, true, true);
						hoveredIndependentButton = IndependentHoverTargetEnum::None;
						UpdateRendering(false);
						bool clickCompleted = false;
						while (true)
						{
							if (!(co_await AwaitNextBarInteractionMessage(msg, EM_MOUSE, floating_window)))
								co_return BarInteractionStageResult::Shutdown;
							if (IsBarPointerCancelMessage(msg)) break;
							if (IsPresentedBarVisualHit(barUISet, obj, msg.x, msg.y) && !msg.lbutton)
							{
								clickCompleted = true;
								// 激光按钮自行判定抬起点击，认定即激活反馈，不因随后动作被拒取消。
								Inkeys::UI::UI3::NotifyActivation();
								(void)SelectLaserPen();
								break;
							}
							if (!IsPresentedBarVisualHit(barUISet, obj, msg.x, msg.y)) break;
						}
						barState.drawAttributeBar.laserPress = false;
						UpdateRendering(false);
						if (clickCompleted) SuppressHoverUntilPointerMove();
						ClearBarInteractionMessages(barUISet, EM_MOUSE, floating_window);
					}
				}

				// 画笔
				if (auto obj = shapeMap[BarUISetShapeEnum::DrawAttributeBar_Brush1]; continueFlag && IsPresentedBarVisualHit(barUISet, obj, msg.x, msg.y))
				{
					continueFlag = false;
					if (msg.message == WM_LBUTTONDOWN)
					{
						barState.drawAttributeBar.brush1Press = true;
						StopIndependentHover(hoveredIndependentButton, true, true);
						hoveredIndependentButton = IndependentHoverTargetEnum::None;
						UpdateRendering(false);
						while (true)
						{
							if (!(co_await AwaitNextBarInteractionMessage(
								msg, EM_MOUSE, floating_window)))
							{
								co_return BarInteractionStageResult::Shutdown;
							}
							if (IsBarPointerCancelMessage(msg)) break;
							if (IsPresentedBarVisualHit(barUISet, obj, msg.x, msg.y))
							{
							if (!msg.lbutton)
							{
								SelectPenTool(PenToolSelectionEnum::HardPen);

								break;
								}
							}
							else break;
						}
						barState.drawAttributeBar.brush1Press = false; UpdateRendering(false);
						SuppressHoverUntilPointerMove();

						ClearBarInteractionMessages(barUISet, EM_MOUSE, floating_window);
					}
				}

				// 软笔：默认画笔，和硬笔共用粗细/颜色但保持独立按钮状态。
				if (auto obj = shapeMap[BarUISetShapeEnum::DrawAttributeBar_SoftPen];
					continueFlag && IsPresentedBarVisualHit(barUISet, obj, msg.x, msg.y))
				{
					continueFlag = false;
					if (msg.message == WM_LBUTTONDOWN)
					{
						barState.drawAttributeBar.softPenPress = true;
						StopIndependentHover(hoveredIndependentButton, true, true);
						hoveredIndependentButton = IndependentHoverTargetEnum::None;
						UpdateRendering(false);
						while (true)
						{
							if (!(co_await AwaitNextBarInteractionMessage(
								msg, EM_MOUSE, floating_window)))
								co_return BarInteractionStageResult::Shutdown;
							if (IsBarPointerCancelMessage(msg)) break;
							if (IsPresentedBarVisualHit(barUISet, obj, msg.x, msg.y))
							{
								if (!msg.lbutton)
								{
									SelectPenTool(PenToolSelectionEnum::SoftPen);
									break;
								}
							}
							else break;
						}
						barState.drawAttributeBar.softPenPress = false;
						UpdateRendering(false);
						SuppressHoverUntilPointerMove();
						ClearBarInteractionMessages(barUISet, EM_MOUSE, floating_window);
					}
				}
				// 荧光笔
				if (auto obj = shapeMap[BarUISetShapeEnum::DrawAttributeBar_Highlight1]; continueFlag && IsPresentedBarVisualHit(barUISet, obj, msg.x, msg.y))
				{
					continueFlag = false;
					if (msg.message == WM_LBUTTONDOWN)
					{
						barState.drawAttributeBar.highlight1Press = true;
						StopIndependentHover(hoveredIndependentButton, true, true);
						hoveredIndependentButton = IndependentHoverTargetEnum::None;
						UpdateRendering(false);
						while (true)
						{
							if (!(co_await AwaitNextBarInteractionMessage(
								msg, EM_MOUSE, floating_window)))
							{
								co_return BarInteractionStageResult::Shutdown;
							}
							if (IsBarPointerCancelMessage(msg)) break;
							if (IsPresentedBarVisualHit(barUISet, obj, msg.x, msg.y))
							{
							if (!msg.lbutton)
							{
								SelectPenTool(PenToolSelectionEnum::Highlighter);

								break;
								}
							}
							else break;
						}
						barState.drawAttributeBar.highlight1Press = false; UpdateRendering(false);
						SuppressHoverUntilPointerMove();

						ClearBarInteractionMessages(barUISet, EM_MOUSE, floating_window);
					}
				}
			}
		co_return continueFlag
			? BarInteractionStageResult::PassThrough
			: BarInteractionStageResult::Consumed;
	}

	InteractionTask<BarInteractionStageResult> DispatchPointerStages()
	{
		// 浮层外点击关闭后仍按原顺序向下传递同一条消息。
		const auto stages = {
			&BarInteractionSession::HandleColorPickerPointerStage,
			&BarInteractionSession::HandleOverlayPointerStage,
			&BarInteractionSession::HandleMorePointerStage,
			&BarInteractionSession::HandleMainButtonAndBarPointerStage,
			&BarInteractionSession::HandleGeometryPointerStage,
			&BarInteractionSession::HandleThicknessAndFineDialPointerStage,
			&BarInteractionSession::HandleDrawAttributePointerStage,
		};
		for (const auto stage : stages)
		{
			const auto result = co_await (this->*stage)();
			if (stage == &BarInteractionSession::HandleMainButtonAndBarPointerStage
				&& result == BarInteractionStageResult::PassThrough && Inkeys::UI::Bar::AuthorizedUi3FixtureSourceInstalled())
			{
				Inkeys::UI::Bar::RejectAuthorizedFixtureSource(Inkeys::UI::Bar::Ui3FixtureSourceFailure::Action);
				co_return BarInteractionStageResult::Shutdown;
			}
			if (result != BarInteractionStageResult::PassThrough)
				co_return result;
		}
		co_return BarInteractionStageResult::PassThrough;
	}

public:
	InteractionTask<bool> Run()
	{
		const bool desktop = !barUISet.interaction->routed.load();
		if (desktop) Inkeys::UI::Bar::EnterAuthorizedFixtureInteraction();
		struct FixtureInteractionExit { bool desktop; ~FixtureInteractionExit() { if (desktop) Inkeys::UI::Bar::LeaveAuthorizedFixtureInteraction(); } } fixtureExit{desktop};
		// 私有pure latch独立于Startup tracker；默认observer不存在时不工作。
		if (desktop) Inkeys::UI::UI3::NotifyFixtureInteractionReady();
		// Session 构造、mailbox 与交互状态全部可用后再报告 ready。
		if (desktop) (void)Inkeys::Startup::Report(Inkeys::Startup::Milestone::BarInteractionReady);
		while (!offSignal && !InteractionCancelled(barUISet))
		{
			// 旧控件手势已退栈后，才分发快捷键的工具/画布事务。
			if (desktop && barKeyboardShortcuts.Poll(true))
				co_await InteractionDelay(barUISet, std::chrono::milliseconds(1));
			RunPluginActions();
			const auto pollResult = co_await PollInteractionMessage();
			stateMode = GetStateModeSnapshot();
			if (pollResult == BarInteractionStageResult::Shutdown) break;
			if (pollResult == BarInteractionStageResult::Consumed) continue;
			if (Inkeys::UI::Bar::AuthorizedUi3FixtureSourceInstalled())
			{
				if (IsBarPointerCancelMessage(msg)) continue;
				// 所有辅助面板/工具写入前核同一 frozen Pen 与 closed aux 前提。
				if (!Inkeys::UI::Bar::PermitAuthorizedFixturePointerStages(
					barUISet.ReadFiniteSignature(GetStateModeVersionedSnapshot()))) break;
			}


			PublishHoverHintPointer();
			const auto dockIndicatorResult =
				HandleBottomDockIndicatorOcclusion();
			if (dockIndicatorResult == BarInteractionStageResult::Shutdown) break;
			if (dockIndicatorResult == BarInteractionStageResult::Consumed) continue;

			// 各面板在自身点击/长按认定处激活反馈（原语自动或显式通知），这里不再按业务结果补发。
			if (barUISet.constructionPrompt.Pointer(barUISet, msg, IsBarPointerCancelMessage(msg)))
			{
				if (hoveredMainBarButton) { StopMainBarButtonHover(hoveredMainBarButton.get(), true); hoveredMainBarButton = nullptr; }
				if (hoveredIndependentButton != IndependentHoverTargetEnum::None)
				{ StopIndependentHover(hoveredIndependentButton, true); hoveredIndependentButton = IndependentHoverTargetEnum::None; }
				continue;
			}
			bool statusAccepted=false;
			if(desktop && barUISet.statusIndicator.Pointer(barUISet,msg,IsBarPointerCancelMessage(msg),IsBarTouchPointerMessage(msg),&statusAccepted))
			{
				if(statusAccepted)SuppressHoverUntilPointerMove();
				if(hoveredMainBarButton){StopMainBarButtonHover(hoveredMainBarButton.get(),true);hoveredMainBarButton=nullptr;}
				if(hoveredIndependentButton!=IndependentHoverTargetEnum::None)
				{StopIndependentHover(hoveredIndependentButton,true);hoveredIndependentButton=IndependentHoverTargetEnum::None;}
				continue;
			}
			if (barUISet.geometryAttribute.Pointer(barUISet, msg, IsBarPointerCancelMessage(msg), IsBarTouchPointerMessage(msg)))
			{
				if (hoveredMainBarButton) { StopMainBarButtonHover(hoveredMainBarButton.get(), true); hoveredMainBarButton = nullptr; }
				if (hoveredIndependentButton != IndependentHoverTargetEnum::None)
				{ StopIndependentHover(hoveredIndependentButton, true); hoveredIndependentButton = IndependentHoverTargetEnum::None; }
				continue;
			}

			if (barUISet.eraserAttribute.Pointer(barUISet, msg, IsBarPointerCancelMessage(msg), IsBarTouchPointerMessage(msg)))
			{
				if (hoveredMainBarButton) { StopMainBarButtonHover(hoveredMainBarButton.get(), true); hoveredMainBarButton = nullptr; }
				if (hoveredIndependentButton != IndependentHoverTargetEnum::None)
				{ StopIndependentHover(hoveredIndependentButton, true); hoveredIndependentButton = IndependentHoverTargetEnum::None; }
				continue;
			}
			// 撤回属性与橡皮同级早处理；二者互斥，同时最多一个展开。
			if (barUISet.recallAttribute.Pointer(barUISet, msg, IsBarPointerCancelMessage(msg), IsBarTouchPointerMessage(msg)))
			{
				if (hoveredMainBarButton) { StopMainBarButtonHover(hoveredMainBarButton.get(), true); hoveredMainBarButton = nullptr; }
				if (hoveredIndependentButton != IndependentHoverTargetEnum::None)
				{ StopIndependentHover(hoveredIndependentButton, true); hoveredIndependentButton = IndependentHoverTargetEnum::None; }
				continue;
			}
			const auto hoverResult = HandleCommonHoverAndOcclusion();
			if (hoverResult == BarInteractionStageResult::Shutdown) break;
			if (hoverResult == BarInteractionStageResult::Consumed) continue;

			const auto pointerResult = co_await DispatchPointerStages();
			if (pointerResult == BarInteractionStageResult::Shutdown) break;
			if (pointerResult == BarInteractionStageResult::Consumed) continue;
		}
		if (desktop) barKeyboardShortcuts.Stop();
		(void)FinishInteraction();
		co_return true;
	}

private:
	InteractionTask<bool> AwaitNextBarInteractionMessage(ExMessage& message, BYTE filter, HWND hWnd,
		bool preserveTouchScreenCoordinates = false,
		BarTouchScreenSample* touchScreenSample = nullptr)
	{
		const bool received = co_await NextBarInteractionMessage(barUISet, message, filter, hWnd,
			preserveTouchScreenCoordinates, touchScreenSample);
		if (received) stateMode = GetStateModeSnapshot();
		co_return received;
	}

	void UpdateRendering(bool updateState = true)
	{
		barUISet.UpdateRendering(updateState);
	}

	InteractionTask<BarSeekResult> Seek(const ExMessage& message)
	{
		ExMessage seekMessage = message;
		if (currentTouchScreenSample.ready
			&& IsBarTouchPointerMessage(message))
		{
			seekMessage.x = static_cast<short>(clamp<LONG>(
				currentTouchScreenSample.point.x, SHRT_MIN, SHRT_MAX));
			seekMessage.y = static_cast<short>(clamp<LONG>(
				currentTouchScreenSample.point.y, SHRT_MIN, SHRT_MAX));
			MarkBarTouchPointerMessage(seekMessage,
				IsBarPointerCancelMessage(message), true);
		}
		currentTouchScreenSample.ready = false;
		co_return co_await (barUISet.*memberAccess.seek)(seekMessage);
	}

	void CloseThicknessOverflowTooltip()
	{
		(barUISet.*memberAccess.closeThicknessOverflowTooltip)();
	}

	void CloseDrawAttributeTooltips()
	{
		(barUISet.*memberAccess.closeDrawAttributeTooltips)();
	}

	void ClosePenTypeMenu()
	{
		(barUISet.*memberAccess.closePenTypeMenu)();
	}

	void CloseThicknessSlider(bool cancelCapture)
	{
		(barUISet.*memberAccess.closeThicknessSlider)(cancelCapture);
	}

	void CloseColorPicker(bool cancelCapture)
	{
		(barUISet.*memberAccess.closeColorPicker)(cancelCapture);
	}

	BarUISetClass& barUISet;
	BarButtonSetClass& barButtonSet;
	BarStateClass& barState;
	BarStyleClass& barStyle;
	ankerl::unordered_dense::map<BarUISetShapeEnum,
		shared_ptr<UiShapeClass>>& shapeMap;
	ankerl::unordered_dense::map<BarUISetSuperellipseEnum,
		shared_ptr<UiSuperellipseClass>>& superellipseMap;
	std::atomic<unsigned long long>& mainButtonClickPulseSerial;
	BarInteractionMemberAccess memberAccess;
	BarTouchScreenSample currentTouchScreenSample{};
	StateModeClass stateMode = GetStateModeSnapshot();
	std::uint64_t thicknessFineDialModeRevision = 0;

	ExMessage msg{};
	std::weak_ptr<BarButtonClass> lastClickedMainBarButton;
	std::uint64_t lastClickedLayoutGeneration = 0;
	// 原生双击历史与最后成功按钮同寿命；取消本次接触不清掉上一击归属。
	PointerGestureRecognizer mainButtonGesture{[] { GestureConfig config; config.doubleClick = GestureDoubleClick::Native; return config; }()};
	shared_ptr<BarButtonClass> hoveredMainBarButton;
	// 上一次发布的悬停提示来源是否为真实鼠标（为假时非鼠标消息不再重复投递）。
	bool hoverHintPublished = false;
	bool suppressHoverUntilPointerMove = false;
	POINT hoverSuppressionScreenPoint{};
	IndependentHoverTargetEnum hoveredIndependentButton =
		IndependentHoverTargetEnum::None;
	ThicknessFineDialPhase thicknessFineDialPhase =
		ThicknessFineDialPhase::Idle;
	array<ThicknessFineDialVelocitySample,
		BarThicknessFineDialVelocitySampleCount> thicknessFineDialSamples{};
	size_t thicknessFineDialSampleCount = 0;
	double thicknessFineDialRawValue = 0.0;
	double thicknessFineDialOriginDip = 0.0;
	double thicknessFineDialVisualValue = 0.0;
	double thicknessFineDialVelocity = 0.0;
	double thicknessFineDialResidualVelocity = 0.0;
	double thicknessFineDialSettleTarget = 0.0;
	double thicknessFineDialUnitTravelScreen = 1.0;
	double thicknessFineDialRangeMin = 0.0;
	double thicknessFineDialRangeMax = 0.0;
	ULONGLONG thicknessFineDialGrabTick = 0;
	chrono::steady_clock::time_point thicknessFineDialLastPhysicsTime =
		chrono::steady_clock::now();
	bool thicknessFineDialPhysicsClockNeedsReset = true;
	bool thicknessFineDialCommitIssued = false;
	bool thicknessFineDialDirty = false;
	// FineDial 隐藏 Slider 固定态，Popup 返回时恢复进入前的生命周期。
	bool thicknessFineDialReturnPinned = false;
};
}

namespace Inkeys::UI::Bar
{
	bool ReplayMoreLayoutPress(const shared_ptr<BarButtonClass>& button, const std::function<void()>& duringPress)
	{
		return BarInteractionSession::ReplayMoreLayoutPress(button, duringPress);
	}

	int RunThicknessFineDialProductionTest() noexcept
	{
		return BarInteractionSession::RunThicknessFineDialProductionTest();
	}
}

int BarUISetClass::RunPluginUiForTest()
{
	return BarInteractionSession::RunPluginUiTest(*this, {
		&BarUISetClass::Seek,
		&BarUISetClass::CloseThicknessOverflowTooltip,
		&BarUISetClass::CloseDrawAttributeTooltips,
		&BarUISetClass::ClosePenTypeMenu,
		&BarUISetClass::CloseThicknessSlider,
		&BarUISetClass::CloseColorPicker,
	});
}

bool BarUISetClass::ReplayDrawAttributeClickForTest(short x, short y)
{
	return BarInteractionSession::ReplayDrawAttributeClick(*this, x, y, {
		&BarUISetClass::Seek,
		&BarUISetClass::CloseThicknessOverflowTooltip,
		&BarUISetClass::CloseDrawAttributeTooltips,
		&BarUISetClass::ClosePenTypeMenu,
		&BarUISetClass::CloseThicknessSlider,
		&BarUISetClass::CloseColorPicker,
	});
}

namespace
{
	class RoutedBarRegistration final : public Inkeys::UI::Bar::BarInputRegistration
	{
	public:
		RoutedBarRegistration(std::shared_ptr<BarUISetClass> owner, std::shared_ptr<RoutedBarMailbox> mailbox,
			std::atomic<unsigned long long>& pulse, BarInteractionMemberAccess access, bool publishFrames)
			: owner_(std::move(owner)), mailbox_(std::move(mailbox)), pulse_(pulse), access_(access), context_{owner_.get()}, publishFrames_(publishFrames) {}

		void FreezeBeforeWorkerExit()
		{
			Freeze();
			while (!acknowledged_.load(std::memory_order_acquire)) (void)Poll(InteractionClock::now());
		}

		bool AwaitCancels(std::chrono::milliseconds timeout) override { return mailbox_->AwaitCancels(timeout); }
		bool Deliver(const BarPointerInput& input) override
		{
			std::optional<BarActionIdentity> action;
			if (input.sample.kind == Pointer::Kind::Down) action = CaptureBarAction(*owner_, input.sample);
			if (!mailbox_->Push(input, std::move(action), owner_->CaptureInputFrame())) return false;
			WakeInteractionWorker();
			return true;
		}
		void Freeze() override
		{
			if (publishFrames_ && owner_->interaction->pluginOwner.exchange(false))
				Inkeys::Plugin::GlobalUiCenter().CloseOwner(Inkeys::Plugin::UiActionOwner::Whiteboard);
			if (mailbox_->CancelContacts(true))
			{
				owner_->interaction->actionEpoch.fetch_add(1);
				WakeInteractionWorker();
			}
		}
		// 已登记、没有开始注销的白板主栏；供状态采样使用。
		std::shared_ptr<BarUISetClass> PluginBar() const
		{
			return owner_->interaction->pluginOwner.load(std::memory_order_acquire) ? owner_ : nullptr;
		}
		bool Unregister() override
		{
			if (retired_.load()) return true;
			Freeze();
			if (!acknowledged_.load(std::memory_order_acquire)) return false;
			{
				auto& state = *owner_->interaction;
				std::lock_guard lock(state.interactionBusinessMutex);
				if (state.interactionBusinessDrainScheduled || state.interactionBusinessInFlight) return false;
			}
			// T5 调用方串行注销；旧句柄的重复调用不能注销复用同一键的新注册。
			if (!retired_.exchange(true))
			{
				UnregisterMainContentHandler(mailbox_->key);
				owner_->interaction->routed.store(nullptr);
				mailbox_->wakeHost();
			}
			return true;
		}
		void WaitForUnregister() override
		{
			Freeze();
			{
				std::unique_lock lock(retirementMutex_);
				retirementConfirmed_.wait(lock, [this] { return acknowledged_.load(std::memory_order_acquire); });
			}
			DrainInteractionBusiness(*owner_);
			(void)Unregister();
		}
		InteractionClock::time_point Poll(InteractionClock::time_point now)
		{
			if (acknowledged_.load()) return InteractionClock::time_point::max();
			struct ConfirmTurn
			{
				RoutedBarMailbox& mailbox;
				const InteractionTask<bool>& routine;
				const MainInteractionAwaitContext& context;
				~ConfirmTurn() { if (!context.cancelled || routine.Done()) mailbox.ConfirmWorkerTurn(); }
			} confirm{*mailbox_,routine_,context_};
			auto* previous = std::exchange(boundWorkerContext, &context_);
			struct Restore { MainInteractionAwaitContext* previous; ~Restore() { boundWorkerContext = previous; } } restore{previous};
			if (mailbox_->Frozen())
			{
				CancelInteractionBusiness(*owner_);
				context_.cancelled = true;
				if (!routine_.Done()) (void)ResumeMainInteraction(*owner_, context_, now);
				// 在 owner 上交付冻结前仍排队的 Down/终态，只推进来源会话，不再执行业务。
				ExMessage message{};
				for (unsigned n = 0; n < 32 && TryReadBarPointerMessage(*owner_, message, EM_MOUSE, nullptr, false, nullptr); ++n) {}
				if (!routine_.Done() || !mailbox_->FrozenAndEmpty()) return now;
				FinishBarPointerSession(*owner_);
				{
					// 新注册可从相同票号重新计数；旧注册的延迟 Stop 已在冻结屏障之前退休。
					auto& state = *owner_->interaction;
					std::lock_guard lock(state.mainAttributeCaptureMutex);
					state.mainSliderCaptureTicket = 0;
					state.mainColorPickerCaptureTicket = 0;
					state.retiredMainSliderCaptureTicket = state.retiredMainColorPickerCaptureTicket = 0;
					state.activeMainGestureCaptureTicket = 0;
					state.mainGestureCaptureOrdinal = 0;
				}
				routine_.Reset();
				session_.reset();
				// 冻结回执也覆盖协程退出时复位的按压/捕获；此快照不会打开控件层。
				if (publishFrames_) owner_->PublishExternalRenderSnapshot();
				{
					std::lock_guard lock(retirementMutex_);
					acknowledged_.store(true, std::memory_order_release);
				}
				retirementConfirmed_.notify_all();
				mailbox_->wakeHost();
				return InteractionClock::time_point::max();
			}
			if (routine_.Done())
			{
				try { routine_.Rethrow(); }
				catch (...) { Freeze(); return now; }
				routine_.Reset();
				context_.ResetWait();
				if (publishFrames_) context_.menuSequence = &menuSequence_;
				session_ = std::make_unique<BarInteractionSession>(*owner_, pulse_, access_);
				routine_ = session_->Run();
				routine_.Start();
			}
			// 长按每次截止都会续接。没有新输入、也没有视觉变化时，不能作废正在提交的控件帧。
			const bool trackingHold = owner_->colorPicker.colorPickerPointerPressed || owner_->barState.drawAttributeBar.thicknessSliderCapture;
			const auto demandBefore = owner_->frameSignals.wait.CurrentGeneration();
			bool consumedInput = false;
			unsigned n = 0;
			for (; n < 32 && !routine_.Done() && ResumeMainInteraction(*owner_, context_, now, &consumedInput); ++n) {}
			const bool inputChanged = n && (!trackingHold || consumedInput || routine_.Done() ||
				owner_->frameSignals.wait.CurrentGeneration() != demandBefore);
			const bool canvasContactStarted = canvasContactStarted_.exchange(false);
			const auto& state = owner_->barState;
			// 另一指落笔时允许已捕获的控件手势完成，避免把画布接触变成滑块的取消。
			const bool closePanels = canvasContactStarted && !trackingHold &&
				!state.drawAttributeBar.thicknessSliderCapture && !state.drawAttributeBar.colorPickerPointerCapture &&
				!owner_->colorPicker.colorPickerPointerPressed && HasAuxiliaryPanelsToClose(*owner_);
			const auto revision = hostedBarInputsRevision.load(std::memory_order_acquire);
			// 白板没有独立窗口计时器，交互线程到期后按最新历史状态收起并发布。
			const bool drawingChanged = canvasContactStarted && owner_->ClearRecallForDrawing();
			bool historyChanged = false;
			if (publishFrames_ && (historyChanged_.exchange(false) || firstFrame_))
			{
				const auto scene = owner_->ReadSceneFacts();
				if (scene.revision)
				{
					owner_->NoteRecallHistoryAvailability(scene.facts.canUndo, scene.facts.canRedo);
					historyChanged = true;
				}
			}
			// 先消费本轮主栏输入，再校验翻页请求。较新的主栏开合不受迟到请求影响。
			const auto request = pendingPageMenu_.exchange(0);
			const bool yieldToPage = request && request == menuSequence_.load() && !mailbox_->Frozen();
			if (yieldToPage)
			{
				owner_->YieldRecallToPanel();
				owner_->CollapseAuxiliaryPanels(true);
			}
			const bool recallSettled = publishFrames_ && owner_->AdvanceRecallChromeIdle(0.0);
			if (publishFrames_ && (yieldToPage || historyChanged || drawingChanged || recallSettled || inputChanged || closePanels || firstFrame_ || revision != sharedRevision_ || panelRequest_.load() >= 0))
			{
				if (revision != sharedRevision_)
				{
					// 共享配置取目标档位，桌面渲染图在白板期间可以一直停放。
					const auto sizeBefore = owner_->AppliedSizeMode();
					owner_->SyncHostedStyle();
					// 换档时收起附属面板（与桌面换档同一入口）：白板内容状态归本 worker，随后发布的快照带出收起结果。
					if (owner_->AppliedSizeMode() != sizeBefore) owner_->CollapseAuxiliaryPanelsForSizeSwitch(false);
					// 插件组件目录变化时也经共享修订号唤醒到这里：先增删注册项，随后的装载与状态投影把它们带进快照。
					(void)owner_->barButtonSet.SyncPluginComponents();
					owner_->barButtonSet.Load();
					owner_->barButtonSet.StateUpdate(GetBarWorkspaceStateModeSnapshot(owner_->policy.TrimForWhiteboard()));
					sharedRevision_ = revision;
				}
				const int panel = panelRequest_.exchange(-1);
				if (panel > 0 && !owner_->barState.drawAttribute) owner_->PanelOpening();
				if (panel >= 0) owner_->barState.drawAttribute = panel != 0;
				if (closePanels) owner_->CollapseAuxiliaryPanels(true);
				owner_->PublishExternalRenderSnapshot();
				// 发布后的确认只对应刚才处理的请求，不能代替期间到达的更新序号。
				if (yieldToPage && request == menuSequence_.load()) publishedPageMenu_.store(request);
				firstFrame_.store(false, std::memory_order_release);
				mailbox_->wakeHost();
			}
			else if (!publishFrames_ && n) mailbox_->wakeHost();
			if (offSignal) Freeze();
			if (n == 32 || routine_.Done()) return now;
			const auto demandBeforeTick = owner_->frameSignals.wait.CurrentGeneration();
			const auto tickDeadline = TickMainInteractionInput(*owner_, now);
			// 期限推进的结果（图形类别长按到期固定、进度环出现）没有对应输入，上面的发布不会覆盖；
			// 渲染对象只读快照，必须在这里补发，否则要等抬起才呈现（桌面直接读实时状态，无此问题）。
			if (publishFrames_ && !mailbox_->Frozen() && owner_->frameSignals.wait.CurrentGeneration() != demandBeforeTick)
			{
				owner_->PublishExternalRenderSnapshot();
				mailbox_->wakeHost();
			}
			auto deadline = (std::min)(context_.deadline, tickDeadline);
			if (publishFrames_)
			{
				std::scoped_lock lock(owner_->recallChromeMutex);
				if (owner_->recallChromeIdleArmed && owner_->recallChrome.settlePending)
					deadline = (std::min)(deadline, owner_->recallChromeIdleDeadline);
			}
			return deadline;
		}
	private:
		std::shared_ptr<BarUISetClass> owner_;
		std::shared_ptr<RoutedBarMailbox> mailbox_;
		std::atomic<unsigned long long>& pulse_;
		BarInteractionMemberAccess access_;
		MainInteractionAwaitContext context_;
		std::unique_ptr<BarInteractionSession> session_;
		InteractionTask<bool> routine_;
		std::atomic_bool acknowledged_{false}, retired_{false};
		std::mutex retirementMutex_;
		std::condition_variable retirementConfirmed_;
		bool publishFrames_;
		std::atomic_bool firstFrame_{true};
		bool InitialSnapshotPublished() const override { return !firstFrame_.load(std::memory_order_acquire); }
		std::uint64_t sharedRevision_ = 0;
		std::atomic_bool canvasContactStarted_{false};
		std::atomic_bool historyChanged_{false};
		void NotifyHistoryChanged() noexcept override
		{
			if (publishFrames_ && !historyChanged_.exchange(true)) WakeInteractionWorker();
		}
		void NotifyCanvasContactStarted() noexcept override
		{
			if (publishFrames_ && !canvasContactStarted_.exchange(true)) WakeInteractionWorker();
		}
		// 注册随宿主冻结而退休，序号、未处理意图和确认均不跨注册复用。
		std::atomic_uint64_t menuSequence_{0}, pendingPageMenu_{0}, publishedPageMenu_{0};
		std::uint64_t RequestPageMenu() override
		{
			if (!publishFrames_ || mailbox_->Frozen()) return 0;
			const auto request = ++menuSequence_;
			pendingPageMenu_.store(request);
			WakeInteractionWorker();
			return request;
		}
		void CancelPageMenu(std::uint64_t request) override
		{
			if (!request) return;
			// worker 可能已取走意图但尚未校验。仅使本次序号失效，不能撤销随后打开的主栏。
			auto current = request;
			menuSequence_.compare_exchange_strong(current, request + 1);
			pendingPageMenu_.compare_exchange_strong(request, 0);
		}
		std::uint64_t LatestMenuRequest() const override { return menuSequence_.load(); }
		bool PageMenuReady(std::uint64_t request) const override
		{
			return request && publishedPageMenu_.load() == request
				&& menuSequence_.load() == request && !mailbox_->Frozen();
		}
		std::atomic_int panelRequest_{-1};
		void RequestDrawPanel(bool open) override { panelRequest_.store(open ? 1 : 0); WakeInteractionWorker(); }
	};
	std::mutex hostedRegistrationMutex;
	std::vector<std::weak_ptr<RoutedBarRegistration>> hostedRegistrations;

	std::shared_ptr<BarUISetClass> HostedWhiteboardBar()
	{
		std::lock_guard lock(hostedRegistrationMutex);
		for (const auto& item : hostedRegistrations)
			if (const auto registration = item.lock())
				if (auto bar = registration->PluginBar()) return bar;
		return nullptr;
	}
}

std::shared_ptr<Inkeys::UI::Bar::BarInputRegistration> BarUISetClass::RegisterRoutedInput(
	std::shared_ptr<BarUISetClass> owner, MainContentKey key, std::function<void()> wakeHost, bool publishFrames)
{
	if (!owner || key == MainContentKey{} || !wakeHost || owner.get() == &DesktopBarInstance()
		|| owner->specTarget.Kind() != FrameTargetKind::ExternalContext) return {};
	std::unique_lock publication(hostedRegistrationMutex, std::defer_lock);
	if (publishFrames)
	{
		publication.lock();
		if (offSignal || !InteractionWorkerRunning()) return {};
	}
	auto mailbox = std::make_shared<RoutedBarMailbox>(key, std::move(wakeHost));
	std::shared_ptr<RoutedBarMailbox> empty;
	if (!owner->interaction->routed.compare_exchange_strong(empty, mailbox)) return {};
	const BarInteractionMemberAccess access{&BarUISetClass::Seek, &BarUISetClass::CloseThicknessOverflowTooltip,
		&BarUISetClass::CloseDrawAttributeTooltips, &BarUISetClass::ClosePenTypeMenu,
		&BarUISetClass::CloseThicknessSlider, &BarUISetClass::CloseColorPicker};
	auto input = std::make_shared<RoutedBarRegistration>(owner, mailbox, owner->mainButtonClickPulseSerial, access, publishFrames);
	MainContentHandler handler;
	handler.pollInstance = [](void* context, InteractionClock::time_point now)
		{ return static_cast<RoutedBarRegistration*>(context)->Poll(now); };
	if (!ResetInteractionBusiness(*owner) || !RegisterMainContentHandler(handler, key, input))
	{
		owner->interaction->routed.store(nullptr);
		return {};
	}
	if (publishFrames)
	{
		std::erase_if(hostedRegistrations, [](const auto& registration) { return registration.expired(); });
		hostedRegistrations.emplace_back(input);
		if (owner->policy.TrimForWhiteboard() && !owner->interaction->pluginOwner.exchange(true))
			Inkeys::Plugin::GlobalUiCenter().OpenOwner(Inkeys::Plugin::UiActionOwner::Whiteboard, [] { WakeInteractionWorker(); });
	}
	return input;
}

// 鼠标交互
void BarUISetClass::Interact()
{
	const BarInteractionMemberAccess memberAccess
	{
		&BarUISetClass::Seek,
		&BarUISetClass::CloseThicknessOverflowTooltip,
		&BarUISetClass::CloseDrawAttributeTooltips,
		&BarUISetClass::ClosePenTypeMenu,
		&BarUISetClass::CloseThicknessSlider,
		&BarUISetClass::CloseColorPicker,
	};
	// 输入 owner 的所有权、邮箱等待与泵在 Inkeys.UI.UI3:HostInput；循环、协程与业务留在主栏。
	if (!BeginInteractionWorker()) return;
	// 主栏消息经主内容处理器派发；登记覆盖整个 worker 生命周期。
	Inkeys::UI::Bar::MainInteractionHandlerScope mainInput(*this);
	(void)ResetInteractionBusiness(*this);
	auto& context = interaction->workerContext;
	context = { this };
	boundWorkerContext = &context;
	auto& pluginUi = Inkeys::Plugin::GlobalUiCenter();
	pluginUi.SetSampleWake([] { WakeInteractionWorker(); });
	pluginUi.OpenOwner(Inkeys::Plugin::UiActionOwner::Desktop, [] { WakeInteractionWorker(); });
	// 移动主栏由渲染线程在帧首执行，只请求一帧。
	pluginUi.OpenOwner(Inkeys::Plugin::UiActionOwner::BarPlacement, [this]
	{
		frameSignals.wait.Notify();
		Inkeys::UI::RenderPipeline::Request(Inkeys::UI::RenderPipeline::Client::Bar);
	});
	{
		std::unique_ptr<BarInteractionSession> session;
		InteractionTask<bool> routine;
		while (!offSignal)
		{
			if (routine.Done())
			{
				try { routine.Rethrow(); }
				catch (...)
				{
					const auto target = context.action ? context.action->scene : ReadBarSceneIdentity(*this);
					Inkeys::Log::TryFormat(Inkeys::Log::Level::Error, Inkeys::Log::Module::UI3,
						"{} targetEnv={} scene={} 交互续接失败，取消当前手势", LogPrefix().data(),
						Inkeys::UI::Bar::BarLogEnvironmentName(BarActionLogWorkspace(policy.workspaceTrim, target)),
						BarActionLogRevision(target));
				}
				// Cancel 已清理旧接触；保留边界后已入队的新接触，交给新协程。
				context.ResetWait();
				session = std::make_unique<BarInteractionSession>(*this, mainButtonClickPulseSerial, memberAccess);
				routine = session->Run(); routine.Start();
			}
			const auto observed = InteractionInputRevision();
			DesktopInputHost::PollGlobalMouseInput(*this);
			auto deadline = PumpSharedInteraction(context, InteractionClock::now());
			deadline=(std::min)(deadline,statusIndicator.PollDeadline(*this, InteractionClock::now()));
			if (routine.Done()) continue;
			// Hook 保留 250ms 安全租约，100ms 仅续租/收包，不请求渲染；Raw/桌面检查仅活动手势轮询。
			deadline = (std::min)(deadline, InteractionClock::now() + std::chrono::milliseconds(
				BarPointerSessionActive(*this) ? 8 : 100));
			WaitInteractionInput(deadline, observed);
		}
		CancelInteractionBusiness(*this);
		pluginUi.SetSampleWake({});
		pluginUi.CloseOwner(Inkeys::Plugin::UiActionOwner::BarPlacement);
		pluginUi.CloseOwner(Inkeys::Plugin::UiActionOwner::Desktop);
		context.cancelled = true;
		for (unsigned budget = 0; budget != 64 && !routine.Done(); ++budget)
			if (!ResumeMainInteraction(*this, context, InteractionClock::now())) break;
		CancelAcceptedMainCapture(*this);
		CancelInteractionSurfaces();
	}
	// Draw3 可能晚于输入线程退出。最后一个 worker 时点先交付各实例的 Cancel 和确认。
	std::vector<std::weak_ptr<RoutedBarRegistration>> closing;
	{
		std::lock_guard lock(hostedRegistrationMutex);
		closing.swap(hostedRegistrations);
	}
	for (const auto& item : closing)
		if (const auto registration = item.lock()) registration->FreezeBeforeWorkerExit();
	// 清运行标志、唤醒等待取消回执的 drain、清 owner 线程号（顺序与迁移前一致）。
	EndInteractionWorker();
	boundWorkerContext = nullptr;
	interaction->pendingMainInput.clear();
	// 停止时排空已经接受的保存/确认任务，不让其越过业务服务的生命周期。
	DrainInteractionBusiness(*this);
	context = {};
}

bool BarUISetClass::SetBorderCursorRawInputEnabled(HWND hWnd, bool enabled)
{
	if (!hWnd) return false;
	// 光效休眠只关闭观察状态，不能注销拖动与 PageControl 共用的鼠标输入。
	const bool available = enabled && (Pointer::RawMouseAvailable()
		|| Pointer::AttachRawMouse(hWnd));
	{
		lock_guard lock(borderCursorLightMutex);
		borderCursorRawInputRegistered = available;
		borderCursorInputAvailable = available;
	}
	return !enabled || available;
}

void BarUISetClass::ActivateBorderCursorTracking(HWND hWnd)
{
	if (!hWnd || !UiAnimationEnabled
		|| !BarUiEdgeLightingEnabled || !BarUiDynamicEdgeLightingEnabled) return;
	{
		lock_guard lock(borderCursorLightMutex);
		if (borderCursorActivationBlockedUntilLeave) return;
	}

	POINT screenPoint{};
	bool cursorReady = GetCursorPos(&screenPoint);
	if (!cursorReady) return;

	bool cancelGraceTimer = false;
	bool needRegistration = false;
	bool inputStateChanged = false;
	{
		lock_guard lock(borderCursorLightMutex);
		cancelGraceTimer =
			borderCursorTrackingState == BarBorderCursorTrackingStateEnum::Grace;
		inputStateChanged = !borderCursorInputAvailable;
		borderCursorTrackingState = BarBorderCursorTrackingStateEnum::Inside;
		borderCursorGraceDeadlineTick = 0;
		needRegistration = !borderCursorRawInputRegistered;
	}
	if (cancelGraceTimer) KillTimer(hWnd, BarBorderCursorGraceTimerId);
	if (needRegistration && !SetBorderCursorRawInputEnabled(hWnd, true)) return;

	// 接受区只控制生命周期；240px 邻近判断仅用于裁剪无效渲染唤醒。
	bool cursorNearVisibleRegion = IsBorderCursorLightNearVisibleRegion(screenPoint);
	POINT clientPoint = screenPoint;
	if (!BarScreenToLayout(*this, clientPoint)) return;
	bool needRendering = false;
	{
		lock_guard lock(borderCursorLightMutex);
		if (!borderCursorRawInputRegistered) return;
		bool proximityChanged =
			borderCursorLightNearVisibleRegion != cursorNearVisibleRegion;
		borderCursorLightNearVisibleRegion = cursorNearVisibleRegion;
		D2D1_POINT_2F nextPoint = D2D1::Point2F(
			static_cast<FLOAT>(clientPoint.x), static_cast<FLOAT>(clientPoint.y));
		const D2D1_POINT_2F nextScreenPoint = D2D1::Point2F(
			static_cast<FLOAT>(screenPoint.x), static_cast<FLOAT>(screenPoint.y));
		// Inside 始终发布真实光标点，不能依赖首帧可见区域缓存已经完成。
		bool cursorChanged = !borderCursorLightReady
			|| nextPoint.x != borderCursorLightPoint.x
			|| nextPoint.y != borderCursorLightPoint.y
			|| nextScreenPoint.x != borderCursorLightScreenPoint.x
			|| nextScreenPoint.y != borderCursorLightScreenPoint.y;
		borderCursorLightReady = true;
		if (cursorChanged)
		{
			borderCursorLightPoint = nextPoint;
			borderCursorLightScreenPoint = nextScreenPoint;
			++borderCursorLightSerial;
		}
		else if (proximityChanged) ++borderCursorLightSerial;
		needRendering = inputStateChanged || cursorChanged || proximityChanged;
	}
	if (needRendering) UpdateRendering(false);
}

void BarUISetClass::RegisterBorderCursorLight(HWND hWnd)
{
	if (!hWnd || !BarUiEdgeLightingEnabled || !BarUiDynamicEdgeLightingEnabled) return;
	{
		lock_guard lock(borderCursorLightMutex);
		if (!borderCursorRawInputRegistered
			|| borderCursorTrackingState == BarBorderCursorTrackingStateEnum::Dormant)
			return;
	}

	POINT screenPoint{};
	if (!GetCursorPos(&screenPoint)) return;
	if (IsBorderCursorAcceptingWindow(
		hWnd, WindowFromPoint(screenPoint)))
	{
		ActivateBorderCursorTracking(hWnd);
		return;
	}

	ULONGLONG now = GetTickCount64();
	bool startGraceTimer = false;
	bool graceExpired = false;
	{
		lock_guard lock(borderCursorLightMutex);
		if (!borderCursorRawInputRegistered) return;
		if (borderCursorTrackingState == BarBorderCursorTrackingStateEnum::Inside)
		{
			// 截止时间只在首次离开时确定，区域外连续移动不能延长宽限期。
			borderCursorTrackingState = BarBorderCursorTrackingStateEnum::Grace;
			borderCursorGraceDeadlineTick = now + BarBorderCursorGraceDurationMs;
			startGraceTimer = true;
		}
		else if (borderCursorTrackingState == BarBorderCursorTrackingStateEnum::Grace)
			graceExpired = now >= borderCursorGraceDeadlineTick;
	}
	if (graceExpired)
	{
		SuspendBorderCursorTracking(hWnd);
		return;
	}
	if (startGraceTimer && !ScheduleBorderCursorGraceTimer(
		hWnd, static_cast<UINT>(BarBorderCursorGraceDurationMs)))
	{
		SuspendBorderCursorTracking(hWnd);
		return;
	}

	// 区域外仍更新同一光源点；邻近判断不参与任何亮度公式。
	bool cursorNearVisibleRegion = IsBorderCursorLightNearVisibleRegion(screenPoint);
	POINT clientPoint = screenPoint;
	if (!BarScreenToLayout(*this, clientPoint)) return;
	bool needRendering = false;
	{
		lock_guard lock(borderCursorLightMutex);
		if (!borderCursorRawInputRegistered
			|| borderCursorTrackingState != BarBorderCursorTrackingStateEnum::Grace)
			return;

		bool proximityChanged =
			borderCursorLightNearVisibleRegion != cursorNearVisibleRegion;
		borderCursorLightNearVisibleRegion = cursorNearVisibleRegion;
		bool cursorChanged = false;
		if (cursorNearVisibleRegion || proximityChanged)
		{
			D2D1_POINT_2F nextPoint = D2D1::Point2F(
				static_cast<FLOAT>(clientPoint.x), static_cast<FLOAT>(clientPoint.y));
			const D2D1_POINT_2F nextScreenPoint = D2D1::Point2F(
				static_cast<FLOAT>(screenPoint.x), static_cast<FLOAT>(screenPoint.y));
			// 跨出 240px 时发布最后一个位置，让 240px 径向渐变自然落到 0。
			cursorChanged = !borderCursorLightReady
				|| nextPoint.x != borderCursorLightPoint.x
				|| nextPoint.y != borderCursorLightPoint.y
				|| nextScreenPoint.x != borderCursorLightScreenPoint.x
				|| nextScreenPoint.y != borderCursorLightScreenPoint.y;
			if (cursorChanged)
			{
				borderCursorLightPoint = nextPoint;
				borderCursorLightScreenPoint = nextScreenPoint;
				borderCursorLightReady = true;
				++borderCursorLightSerial;
			}
		}
		else if (proximityChanged) ++borderCursorLightSerial;
		needRendering = proximityChanged || cursorChanged;
	}
	if (needRendering && UiAnimationEnabled) UpdateRendering(false);
}

void BarUISetClass::HandleBorderCursorGraceTimeout(HWND hWnd)
{
	ULONGLONG now = GetTickCount64();
	ULONGLONG remaining = 0;
	bool shouldSuspend = false;
	{
		lock_guard lock(borderCursorLightMutex);
		if (borderCursorTrackingState != BarBorderCursorTrackingStateEnum::Grace)
		{
			KillTimer(hWnd, BarBorderCursorGraceTimerId);
			return;
		}
		if (now >= borderCursorGraceDeadlineTick) shouldSuspend = true;
		else remaining = borderCursorGraceDeadlineTick - now;
	}
	if (shouldSuspend)
	{
		SuspendBorderCursorTracking(hWnd);
		return;
	}
	if (!ScheduleBorderCursorGraceTimer(
		hWnd, static_cast<UINT>(max<ULONGLONG>(1, remaining))))
		SuspendBorderCursorTracking(hWnd);
}

void BarUISetClass::HandleCanvasDrawingActivity(HWND hWnd, bool started)
{
	if (!hWnd || !started) return;
	// 不以当前 count 复核：Draw3 同帧即可回落到 0，点按/短划的 Started 会被误当作过期。
	const auto startSerial = interaction->BarCanvasDrawingStartSerial.load(std::memory_order_acquire);
	if (startSerial == interaction->BarCanvasDrawingHandledStartSerial) return;
	interaction->BarCanvasDrawingHandledStartSerial = startSerial;

	const bool panelsNeedClosing = HasAuxiliaryPanelsToClose(*this);
	// 先抑制撤回浮窗，再清理次级面板和捕获。
	const bool recallChanged = ClearRecallForDrawing();
	if (panelsNeedClosing)
		CollapseAuxiliaryPanels(true);
	if (panelsNeedClosing || recallChanged)
		UpdateRendering(false);

	// 即使光标仍在 Bar/PageControl 内也先休眠，并等待真实离开后再允许激活。
	SuspendBorderCursorTracking(hWnd, true);
}

void BarUISetClass::SuspendBorderCursorTracking(HWND hWnd, bool waitForMouseLeave)
{
	if (hWnd) KillTimer(hWnd, BarBorderCursorGraceTimerId);
	bool blockActivationUntilLeave = false;
	if (waitForMouseLeave && hWnd)
	{
		POINT screenPoint{};
		const HWND receivingWindow = GetCursorPos(&screenPoint)
			? WindowFromPoint(screenPoint) : nullptr;
		if (IsBorderCursorAcceptingWindow(hWnd, receivingWindow))
		{
			TRACKMOUSEEVENT trackMouseEvent{
				sizeof(TRACKMOUSEEVENT), TME_LEAVE, receivingWindow, 0 };
			blockActivationUntilLeave = TrackMouseEvent(&trackMouseEvent) != FALSE;
		}
	}
	bool needRendering = false;
	{
		lock_guard lock(borderCursorLightMutex);
		needRendering = borderCursorInputAvailable
			|| borderCursorRawInputRegistered
			|| borderCursorLightNearVisibleRegion;
		borderCursorTrackingState = BarBorderCursorTrackingStateEnum::Dormant;
		borderCursorGraceDeadlineTick = 0;
		// 邻近状态也随休眠清掉，后续落笔不会再为同一个已熄灭光源请求刷新。
		borderCursorLightNearVisibleRegion = false;
		borderCursorActivationBlockedUntilLeave = blockActivationUntilLeave;
	}
	SetBorderCursorRawInputEnabled(hWnd, false);
	if (needRendering) UpdateRendering(false);
}

bool BarUISetClass::ScheduleBorderCursorGraceTimer(HWND hWnd, UINT delayMs)
{
	if (hWnd && SetTimer(hWnd, BarBorderCursorGraceTimerId, max<UINT>(1, delayMs), nullptr))
		return true;

	DWORD timerError = GetLastError();
	bool needLog = false;
	{
		lock_guard lock(borderCursorLightMutex);
		if (!borderCursorTimerFailureLogged)
		{
			borderCursorTimerFailureLogged = true;
			needLog = true;
		}
	}
	if (needLog) Inkeys::Log::TryFormat(Inkeys::Log::Level::Error, Inkeys::Log::Module::Bar,
		"{} 创建第三光源休眠定时器失败, error={}", LogPrefix().data(), timerError);
	return false;
}

void BarUISetClass::RefreshBorderCursorVisibleRegions()
{
	array<RECT, 10> nextRegions{};
	size_t nextCount = 0;
	const auto bottomDockSnapshot = BottomDockPresentedSnapshot();
	const double frameZoom = bottomDockSnapshot.zoom;
	auto AddShape = [&](const shared_ptr<UiShapeClass>& shape, bool body)
		{
			if (!shape || !shape->enable.val || shape->pct.val <= 0.000001
				|| nextCount >= nextRegions.size())
				return;
			RECT bounds = RenderingAttribute::GetWeigetRect(*shape, frameZoom);
			nextRegions[nextCount++] = body
				? TransformBarBottomDockBodyRect(
					bounds, bottomDockSnapshot.horizontalMapping,
					bottomDockSnapshot.mapping, frameZoom)
				: Inkeys::UI::Bar::TranslateBarBottomDockRigidRect(bounds,
					bottomDockSnapshot.horizontalMapping
						.rigidOverlayTranslationXDip,
					bottomDockSnapshot.rigidTranslationDip, frameZoom);
		};
	auto AddSuperellipse = [&](const shared_ptr<UiSuperellipseClass>& superellipse)
		{
			if (!superellipse || !superellipse->enable.val
				|| superellipse->pct.val <= 0.000001 || nextCount >= nextRegions.size())
				return;
			RECT bounds = RenderingAttribute::GetWeigetRect(
				*superellipse, frameZoom);
			nextRegions[nextCount++] = Inkeys::UI::Bar::TransformBarBottomDockGripRect(
				bounds, bottomDockSnapshot.horizontalMapping,
				bottomDockSnapshot.mapping, frameZoom);
		};

	AddSuperellipse(superellipseMap[BarUISetSuperellipseEnum::MainButton]);
	AddShape(shapeMap[BarUISetShapeEnum::MainBar], true);
	AddShape(shapeMap[BarUISetShapeEnum::DrawAttributeBar], false);
	AddShape(shapeMap[BarUISetShapeEnum::GeometryAttributeBar], false);
	for (const RECT& bounds : constructionPrompt.PresentedRegions())
		if (bounds.right > bounds.left && bounds.bottom > bounds.top && nextCount < nextRegions.size())
			nextRegions[nextCount++] = Inkeys::UI::Bar::TranslateBarBottomDockRigidRect(bounds,
				bottomDockSnapshot.horizontalMapping.rigidOverlayTranslationXDip, bottomDockSnapshot.rigidTranslationDip, frameZoom);
	for (const RECT& bounds : geometryAttribute.PresentedRegions())
		if (bounds.right > bounds.left && bounds.bottom > bounds.top && nextCount < nextRegions.size())
			nextRegions[nextCount++] = Inkeys::UI::Bar::TranslateBarBottomDockRigidRect(bounds,
				bottomDockSnapshot.horizontalMapping.rigidOverlayTranslationXDip,
				bottomDockSnapshot.rigidTranslationDip, frameZoom);

	for (const RECT& bounds : eraserAttribute.PresentedRegions())
		if (bounds.right > bounds.left && bounds.bottom > bounds.top && nextCount < nextRegions.size())
			nextRegions[nextCount++] = Inkeys::UI::Bar::TranslateBarBottomDockRigidRect(bounds,
				bottomDockSnapshot.horizontalMapping.rigidOverlayTranslationXDip,
				bottomDockSnapshot.rigidTranslationDip, frameZoom);
	for (const RECT& bounds : recallAttribute.PresentedRegions())
		if (bounds.right > bounds.left && bounds.bottom > bounds.top && nextCount < nextRegions.size())
			nextRegions[nextCount++] = Inkeys::UI::Bar::TranslateBarBottomDockRigidRect(bounds,
				bottomDockSnapshot.horizontalMapping.rigidOverlayTranslationXDip,
				bottomDockSnapshot.rigidTranslationDip, frameZoom);
	AddShape(colorPicker.Shape(ColorPickerPart::Panel), false);
	AddShape(colorPicker.Shape(ColorPickerPart::Preview), false);
	if (bottomDockSnapshot.indicatorVisible
		&& bottomDockSnapshot.indicatorBounds.right
			> bottomDockSnapshot.indicatorBounds.left
		&& bottomDockSnapshot.indicatorBounds.bottom
			> bottomDockSnapshot.indicatorBounds.top
		&& nextCount < nextRegions.size())
	{
		// 指示器只使用成功呈现边界，第三光源邻域不能领先于屏幕像素。
		nextRegions[nextCount++] = bottomDockSnapshot.indicatorBounds;
	}

	// 距离判断统一在屏幕坐标完成，避免接受区内外分别换算客户区坐标。
	POINT clientOrigin = bottomDockSnapshot.monitorOrigin;
	const POINT directTranslation = bottomDockSnapshot.directTranslation;
	clientOrigin.x += directTranslation.x;
	clientOrigin.y += directTranslation.y;
	if (!floating_window)
	{
		nextCount = 0;
	}
	for (size_t i = 0; i < nextCount; ++i)
	{
		nextRegions[i].left += clientOrigin.x;
		nextRegions[i].right += clientOrigin.x;
		nextRegions[i].top += clientOrigin.y;
		nextRegions[i].bottom += clientOrigin.y;
	}

	lock_guard lock(borderCursorLightMutex);
	borderCursorVisibleRegions = nextRegions;
	borderCursorVisibleRegionCount = nextCount;
}

bool BarUISetClass::IsBorderCursorLightNearVisibleRegion(POINT screenPoint)
{
	array<RECT, 10> visibleRegions{};
	size_t visibleRegionCount = 0;
	{
		lock_guard lock(borderCursorLightMutex);
		visibleRegions = borderCursorVisibleRegions;
		visibleRegionCount = borderCursorVisibleRegionCount;
	}

	const double zoom = BottomDockPresentedSnapshot().zoom;
	double distanceLimit = BorderCursorLightRadius * zoom;
	if (distanceLimit <= 0.0) return false;
	double distanceLimitSquared = distanceLimit * distanceLimit;
	auto IsNear = [&](const RECT& region)
		{
			if (region.right <= region.left || region.bottom <= region.top)
				return false;
		double dx = 0.0;
		double dy = 0.0;
		if (screenPoint.x < region.left) dx = static_cast<double>(region.left - screenPoint.x);
		else if (screenPoint.x > region.right) dx = static_cast<double>(screenPoint.x - region.right);
		if (screenPoint.y < region.top) dy = static_cast<double>(region.top - screenPoint.y);
		else if (screenPoint.y > region.bottom) dy = static_cast<double>(screenPoint.y - region.bottom);
		double distanceSquared = dx * dx + dy * dy;
		return distanceSquared <= distanceLimitSquared;
		};
	for (size_t i = 0; i < visibleRegionCount; i++)
		if (IsNear(visibleRegions[i])) return true;

	const auto surfaceRegions = SnapshotBorderCursorSurfaceRegions(*this);
	auto& service = Inkeys::Window::GetService();
	for (std::size_t index = 0; index < surfaceRegions.bounds.size(); ++index)
	{
		if (!surfaceRegions.visible[index]
			|| !IsNear(surfaceRegions.bounds[index])) continue;
		const HWND surface = service.Handle(BorderCursorSurfaceRoles[index]);
		if (surface && IsWindowVisible(surface)) return true;
	}
	return false;
}

bool BarUISetClass::RequestNativeDirectWindowMoveLocked(POINT translation,
	unsigned long long transitionSerial, std::uint64_t leasedPresentationRevision) noexcept
{
	using namespace Inkeys::Window;
	auto& service = GetService();
	const auto serialBefore=bottomDockTransitionSerial.load(memory_order_acquire);
	const auto deferred=bottomDockDeferredTransitionSerial.load(memory_order_relaxed);
	const auto presentedSerial=bottomDockPresentedTransitionSerial.load(memory_order_relaxed);
	std::atomic_thread_fence(memory_order_acquire);
	if(Inkeys::UI::Bar::ShouldDeferBarDirectWindowMove(0,transitionSerial,serialBefore,
		bottomDockTransitionSerial.load(memory_order_acquire),deferred,presentedSerial)) return false;
	auto lease = !leasedPresentationRevision ? service.TryAcquirePresentationLease(WindowRole::Bar) : SurfacePresentationLease{};
	const auto nativeRevision = leasedPresentationRevision ? leasedPresentationRevision : (lease ? lease.Revision(WindowRole::Bar) : 0);
	if (!leasedPresentationRevision && !lease) return false;
	if (nativeRevision && !ConsumeNativeDirectWindowMoveLocked(nativeRevision))
	{
		// 仍有效的在途移动让其自然完成；取消正在执行的候选会触发原生回滚，造成拖动抖动。
		// 本采样回退到渲染路径，完成后由 Poll/末帧发布最新绝对目标。
		if (service.CandidateCurrent(WindowRole::Bar, nativeDirectMoveRevision.load(memory_order_acquire))) return false;
		CancelNativeDirectWindowMove(true);
		if (nativeDirectMoveRevision.load(memory_order_acquire)) return false;
	}
	const auto native = service.SurfaceSnapshot(WindowRole::Bar);
	const auto presentedFrame=BottomDockPresentedSnapshot();
	if (!presentedFrame.dragActive || presentedFrame.dragSession!=bottomDockDragSession.load(memory_order_acquire)) return false;
	if (!native || !native->known || !native->hwnd || !committedWindowScreenBoundsReady
		|| native->hwnd != committedWindowHandle || native->generation != committedWindowGeneration
		|| native->presentationRevision > committedWindowPresentationRevision
		|| (nativeRevision && nativeRevision != committedWindowPresentationRevision)) return false;
	const POINT presented{directWindowPresentedTranslationX.load(memory_order_acquire), directWindowPresentedTranslationY.load(memory_order_acquire)};
	const auto delta = Inkeys::UI::Bar::ResolveBarDirectWindowMoveDelta(translation, presented);
	if (!delta.x && !delta.y) return true;
	WindowCandidate candidate;
	candidate.frameSerial = ++nativeDirectMoveSerial;
	candidate.workspaceRevision = bottomDockDragSession.load(memory_order_acquire);
	auto& target = candidate.targets[0];
	target.role = WindowRole::Bar; target.hwnd = native->hwnd; target.generation = native->generation;
	target.bounds = Inkeys::UI::Bar::TranslateBarWindowRect(committedWindowScreenBounds, delta);
	target.applyBounds = target.verifyBounds = target.requirePresentationMatch = true;
	target.presentationRevision = committedWindowPresentationRevision;
	CancelNativeDirectWindowMove();
	const auto revision = service.PublishCandidate(candidate);
	if (!revision) return false;
	// 目标仍来自成功表面+绝对累计位移；入队不推进窗口/命中/光源缓存。
	nativeDirectMove = {native->hwnd,native->generation,candidate.frameSerial,candidate.workspaceRevision,
		transitionSerial,target.presentationRevision,target.bounds,translation};
	nativeDirectMoveRevision.store(revision,memory_order_release);
	const auto after=bottomDockTransitionSerial.load(memory_order_acquire);
	if(after!=transitionSerial || (after&1ULL) || bottomDockDragSession.load(memory_order_acquire)!=candidate.workspaceRevision
		|| bottomDockDeferredTransitionSerial.load(memory_order_acquire)>bottomDockPresentedTransitionSerial.load(memory_order_acquire))
	{ CancelNativeDirectWindowMove(true); return false; }
	return true;
}

void BarUISetClass::CancelNativeDirectWindowMove(bool preserveCompleted) noexcept
{
	const auto revision = nativeDirectMoveRevision.load(memory_order_acquire);
	if (!revision) return;
	auto& service=Inkeys::Window::GetService();
	if (preserveCompleted)
	{
		// 取消也要等 owner 的真实退休回执；已完成位移仍需交接，不猜测 try_read 空值。
		service.RequestCancelCandidatePreservingReceipt(Inkeys::Window::WindowRole::Bar,revision);
		return;
	}
	service.CancelCandidate(Inkeys::Window::WindowRole::Bar,revision);
	auto expected=revision;
	(void)nativeDirectMoveRevision.compare_exchange_strong(expected,0,memory_order_acq_rel);
}

bool BarUISetClass::ConsumeNativeDirectWindowMoveLocked(std::uint64_t presentationRevision) noexcept
{
	using namespace Inkeys::Window;
	const auto revision = nativeDirectMoveRevision.load(memory_order_acquire);
	if (!revision) return true;
	auto& service = GetService();
	const auto receipt = service.TryReadCandidateRetirement(WindowRole::Bar,revision);
	if (!receipt) return false; // cancelled/executing 仍可能在回滚，绝不能把失效当作退休。
	const auto serialBefore=bottomDockTransitionSerial.load(memory_order_acquire);
	std::atomic_thread_fence(memory_order_acquire);
	const auto serialAfter=bottomDockTransitionSerial.load(memory_order_acquire);
	if((serialBefore&1ULL)||serialBefore!=serialAfter)return false;
	const auto& actual = receipt->actual[0];
	const auto native = service.SurfaceSnapshot(WindowRole::Bar);
	if(!native||!native->known)return false;
	const bool current = receipt->phase==CommandPhase::Committed && receipt->count==1 && receipt->completedMask==1
		&& receipt->revision==revision && receipt->frameSerial==nativeDirectMove.frameSerial
		&& receipt->workspaceRevision==nativeDirectMove.session && nativeDirectMove.transitionSerial<=serialAfter
		&& nativeDirectMove.session==bottomDockDragSession.load(memory_order_acquire)
		&& native && native->known && actual.known
		&& actual.hwnd==nativeDirectMove.hwnd && actual.generation==nativeDirectMove.generation
		&& native->hwnd==actual.hwnd && native->generation==actual.generation
		&& EqualRect(&actual.bounds,&nativeDirectMove.bounds) && EqualRect(&native->bounds,&nativeDirectMove.bounds)
		&& actual.presentationRevision==presentationRevision;
	if (current)
	{
		const POINT previous{directWindowPresentedTranslationX.load(memory_order_acquire),directWindowPresentedTranslationY.load(memory_order_acquire)};
		const auto delta=Inkeys::UI::Bar::ResolveBarDirectWindowMoveDelta(nativeDirectMove.translation,previous);
		committedWindowScreenBounds=actual.bounds; committedWindowScreenBoundsReady=true;
		committedWindowPresentationRevision=actual.presentationRevision;
		// 这里只反映已真实完成的位移；不推进 presentedTransitionSerial，新的吸附/显示屏障仍等新像素。
		RebaseBottomDockPresentedWindow(nativeDirectMove.translation,delta);
		lock_guard lightLock(borderCursorLightMutex);
		for(size_t i=0;i<borderCursorVisibleRegionCount;++i) OffsetRect(&borderCursorVisibleRegions[i],delta.x,delta.y);
	}
	CancelNativeDirectWindowMove();
	return true;
}

void BarUISetClass::PollNativeDirectWindowMove() noexcept
{
	if (!nativeDirectMoveRevision.load(memory_order_acquire)) return;
	bool retry=false;
	{
		unique_lock lock(directWindowDragMutex,try_to_lock);
		if (!lock.owns_lock()) return;
		auto lease=Inkeys::Window::GetService().TryAcquirePresentationLease(Inkeys::Window::WindowRole::Bar);
		if (!lease) return;
		const auto before=nativeDirectMoveRevision.load(memory_order_acquire);
		(void)ConsumeNativeDirectWindowMoveLocked(lease.Revision(Inkeys::Window::WindowRole::Bar));
		retry=before && !nativeDirectMoveRevision.load(memory_order_acquire)
			&&(directWindowDragTranslationX.load(memory_order_acquire)!=directWindowPresentedTranslationX.load(memory_order_acquire)
				||directWindowDragTranslationY.load(memory_order_acquire)!=directWindowPresentedTranslationY.load(memory_order_acquire));
	}
	if (retry) UpdateRendering(false); // 拒绝/取消保留最新位移，由已有释放/像素事务接管。
}

int Inkeys::UI::Bar::RunBarNativeDirectMoveTests(
	const std::function<bool()>& gateOwner, const std::function<void()>& releaseOwner)
{
#if INKEYS_TESTING
	using namespace Inkeys::Window;
	using namespace std::chrono_literals;
	int failures=0;
	const auto Check=[&](bool value,const char* why, std::source_location where = std::source_location::current()){ (void)Inkeys::Testing::Record(value, why, where); if(!value){++failures;std::fprintf(stderr,"[BarNativeMove] FAIL %s\n",why);}};
	auto& service=GetService();
	const auto initial=service.SurfaceSnapshot(WindowRole::Bar);
	if(!initial||!initial->known||!initial->hwnd)return 1;
	struct TestOwner : BarUISetClass
	{
		using BarUISetClass::BeginBottomDockTransition;
		using BarUISetClass::CancelNativeDirectWindowMove;
		using BarUISetClass::FinishBottomDockTransition;
		using BarUISetClass::PollNativeDirectWindowMove;
		using BarUISetClass::RequestNativeDirectWindowMoveLocked;
		using BarUISetClass::bottomDockDeferredTransitionSerial;
		using BarUISetClass::bottomDockDragActive;
		using BarUISetClass::bottomDockDragSession;
		using BarUISetClass::bottomDockPresentedDragActive;
		using BarUISetClass::bottomDockPresentedDragSession;
		using BarUISetClass::bottomDockPresentedTransitionSerial;
		using BarUISetClass::bottomDockTransitionSerial;
		using BarUISetClass::committedWindowGeneration;
		using BarUISetClass::committedWindowHandle;
		using BarUISetClass::committedWindowPresentationRevision;
		using BarUISetClass::committedWindowScreenBounds;
		using BarUISetClass::committedWindowScreenBoundsReady;
		using BarUISetClass::directWindowDragMutex;
		using BarUISetClass::directWindowDragPhase;
		using BarUISetClass::directWindowDragTranslationX;
		using BarUISetClass::directWindowDragTranslationY;
		using BarUISetClass::directWindowPresentedTranslationX;
		using BarUISetClass::directWindowPresentedTranslationY;
		using BarUISetClass::nativeDirectMoveRevision;
	} owner;
	owner.committedWindowScreenBounds=initial->bounds;owner.committedWindowScreenBoundsReady=true;
	owner.committedWindowPresentationRevision=initial->presentationRevision;
	owner.committedWindowHandle=initial->hwnd;owner.committedWindowGeneration=initial->generation;
	owner.bottomDockDragSession.store(77);owner.bottomDockDragActive.store(true);
	owner.bottomDockPresentedDragActive.store(true);owner.bottomDockPresentedDragSession.store(77);
	owner.directWindowDragPhase.store(BarDirectWindowDragPhase::Dragging);
	const auto request=[&](POINT value,unsigned long long serial){
		owner.bottomDockTransitionSerial.store(serial);
		owner.directWindowDragTranslationX.store(value.x);owner.directWindowDragTranslationY.store(value.y);
		std::scoped_lock lock(owner.directWindowDragMutex);
		return owner.RequestNativeDirectWindowMoveLocked(value,serial);
	};
	const bool gated=gateOwner&&gateOwner();Check(gated,"bar move pauses real native owner");
	Check(request({10,12},2)&&request({30,25},4),"bar input publishes latest absolute request while owner is delayed");
	owner.bottomDockDragActive.store(false);owner.directWindowDragPhase.store(BarDirectWindowDragPhase::Idle);
	owner.PollNativeDirectWindowMove();
	Check(owner.directWindowPresentedTranslationX.load()==0 && owner.directWindowPresentedTranslationY.load()==0,
		"accepted bar requests do not advance successful translation before native ACK");
	if(releaseOwner)releaseOwner();
	const auto deadline=std::chrono::steady_clock::now()+5s;
	while(owner.nativeDirectMoveRevision.load()&&std::chrono::steady_clock::now()<deadline){owner.PollNativeDirectWindowMove();std::this_thread::sleep_for(1ms);}
	RECT expected=TranslateBarWindowRect(initial->bounds,{30,25});RECT actual{};
	Check(!owner.nativeDirectMoveRevision.load()&&GetWindowRect(initial->hwnd,&actual)&&EqualRect(&actual,&expected)
		&&owner.directWindowPresentedTranslationX.load()==30&&owner.directWindowPresentedTranslationY.load()==25,
		"one final Up converges latest bar bounds and translation without another input packet");

	Check(request({34,27},6),"bar queues a move whose receipt will precede a new barrier");
	const auto completedRevision=owner.nativeDirectMoveRevision.load();
	std::optional<WindowCandidateReceipt> completedReceipt;
	const auto completeDeadline=std::chrono::steady_clock::now()+5s;
	while(!completedReceipt&&std::chrono::steady_clock::now()<completeDeadline){completedReceipt=service.TryReadCandidateReceipt(WindowRole::Bar,completedRevision);std::this_thread::sleep_for(1ms);}
	Check(completedReceipt&&completedReceipt->phase==CommandPhase::Committed,"native move really completes before barrier publication");
	owner.BeginBottomDockTransition();(void)owner.FinishBottomDockTransition(true);
	const auto previousPresentedSerial=owner.bottomDockPresentedTransitionSerial.load();
	owner.PollNativeDirectWindowMove();
	expected=TranslateBarWindowRect(initial->bounds,{34,27});
	Check(owner.directWindowPresentedTranslationX.load()==34&&owner.directWindowPresentedTranslationY.load()==27
		&&owner.bottomDockPresentedTransitionSerial.load()==previousPresentedSerial,
		"completed unread move reconciles actual geometry without confirming the newer dock barrier");
	owner.bottomDockDeferredTransitionSerial.store(0);
	const bool barrierGate=gateOwner&&gateOwner();Check(barrierGate,"bar barrier fixture pauses owner before queued move");
	Check(request({45,38},10),"ordinary floating move queued before dock barrier");
	const auto cancelledRevision=owner.nativeDirectMoveRevision.load();
	owner.BeginBottomDockTransition();(void)owner.FinishBottomDockTransition(true);
	Check(!request({55,48},12)&&owner.nativeDirectMoveRevision.load()
		&&!service.CandidateCurrent(WindowRole::Bar,cancelledRevision),"new dock barrier cancels queued old pixels and rejects new direct move before matching rendered shape");
	if(releaseOwner)releaseOwner();
	const auto retirementDeadline=std::chrono::steady_clock::now()+5s;
	while(owner.nativeDirectMoveRevision.load()&&std::chrono::steady_clock::now()<retirementDeadline){owner.PollNativeDirectWindowMove();std::this_thread::sleep_for(1ms);}
	Check(!owner.nativeDirectMoveRevision.load()&&GetWindowRect(initial->hwnd,&actual)&&EqualRect(&actual,&expected),"cancelled pre-barrier move retires without changing native bounds");
	owner.PollNativeDirectWindowMove();
	owner.bottomDockDeferredTransitionSerial.store(0);owner.bottomDockPresentedTransitionSerial.store(12);
	--owner.committedWindowGeneration;
	Check(!request({56,49},14),"successful bitmap generation cannot be upgraded by reading a newer HWND identity");
	++owner.committedWindowGeneration;
	// 真实 ULW 替换像素后，旧位图版本的 queued move 必须在首次原生写入前拒绝。
	auto lease=service.TryAcquirePresentationLease(WindowRole::Bar);
	Check(static_cast<bool>(lease),"bar native presentation lease acquired");
	owner.bottomDockTransitionSerial.store(16);
	owner.directWindowDragTranslationX.store(60);owner.directWindowDragTranslationY.store(50);
	bool queued=false;
	{std::scoped_lock lock(owner.directWindowDragMutex);queued=lease&&owner.RequestNativeDirectWindowMoveLocked({60,50},16,lease.Revision(WindowRole::Bar));}Check(queued,"old-pixel bar move is queued behind the lease");
	const auto staleRevision=owner.nativeDirectMoveRevision.load();
	HDC source=CreateCompatibleDC(nullptr);void* pixels=nullptr;
	BITMAPINFO bitmap{};bitmap.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);bitmap.bmiHeader.biWidth=64;
	bitmap.bmiHeader.biHeight=-64;bitmap.bmiHeader.biPlanes=1;bitmap.bmiHeader.biBitCount=32;bitmap.bmiHeader.biCompression=BI_RGB;
	HBITMAP dib=source?CreateDIBSection(source,&bitmap,DIB_RGB_COLORS,&pixels,nullptr,0):nullptr;
	const auto previous=source&&dib?SelectObject(source,dib):nullptr;
	if(pixels)std::memset(pixels,0,64*64*4);
	POINT destination{expected.left,expected.top},origin{};SIZE size{64,64};BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
	UPDATELAYEREDWINDOWINFO info{};info.cbSize=sizeof(info);info.pptDst=&destination;info.psize=&size;info.pptSrc=&origin;info.hdcSrc=source;info.pblend=&blend;info.dwFlags=ULW_ALPHA;
	const bool pixelsChanged=lease&&source&&dib&&UpdateLayeredWindowIndirect(initial->hwnd,&info);
	Check(pixelsChanged,"real offscreen bar ULW succeeds while geometry owner is excluded");
	if(pixelsChanged)(void)lease.PixelsChanged(WindowRole::Bar);
	lease.Reset();
	std::optional<WindowCandidateReceipt> stale;
	const auto staleDeadline=std::chrono::steady_clock::now()+5s;
	while(!stale&&std::chrono::steady_clock::now()<staleDeadline){stale=service.TryReadCandidateReceipt(WindowRole::Bar,staleRevision);std::this_thread::sleep_for(1ms);}
	Check(stale&&stale->phase!=CommandPhase::Committed&&GetWindowRect(initial->hwnd,&actual)&&EqualRect(&actual,&expected),
		"new ULW pixel revision rejects stale bar move without pulling pixels to old geometry");
	owner.CancelNativeDirectWindowMove();owner.committedWindowScreenBoundsReady=false;
	Check(!request({80,70},8),"ULW without complete successful frame leaves direct-move eligibility closed");
	if(previous)SelectObject(source,previous);if(dib)DeleteObject(dib);if(source)DeleteDC(source);
	// 生产路径的 presentationRevision 非零：仍有效的在途移动不能被后续采样取消，否则 owner 会回滚已执行的位移。
	{
		auto pixelLease=service.TryAcquirePresentationLease(WindowRole::Bar);
		Check(static_cast<bool>(pixelLease),"bar lease acquired to establish a non-zero presentation revision");
		const auto liveRevision=pixelLease?pixelLease.PixelsChanged(WindowRole::Bar):0;
		pixelLease.Reset();
		RECT liveBounds{};
		Check(liveRevision&&GetWindowRect(initial->hwnd,&liveBounds),"bar live bounds readable with a non-zero revision");
		owner.CancelNativeDirectWindowMove();
		owner.committedWindowScreenBounds=liveBounds;owner.committedWindowScreenBoundsReady=true;
		owner.committedWindowPresentationRevision=liveRevision;
		owner.bottomDockTransitionSerial.store(20);owner.bottomDockDeferredTransitionSerial.store(0);owner.bottomDockPresentedTransitionSerial.store(12);
		owner.directWindowPresentedTranslationX.store(0);owner.directWindowPresentedTranslationY.store(0);
		const bool inFlightGate=gateOwner&&gateOwner();Check(inFlightGate,"bar in-flight fixture pauses owner");
		bool first=false,second=true;std::uint64_t firstRevision=0;
		{
			std::scoped_lock lock(owner.directWindowDragMutex);
			first=owner.RequestNativeDirectWindowMoveLocked({7,9},20,liveRevision);
			firstRevision=owner.nativeDirectMoveRevision.load();
			second=owner.RequestNativeDirectWindowMoveLocked({14,18},20,liveRevision);
		}
		Check(first&&firstRevision&&!second&&owner.nativeDirectMoveRevision.load()==firstRevision
			&&service.CandidateCurrent(WindowRole::Bar,firstRevision),
			"later sample leaves a still-valid in-flight bar move running instead of cancelling it");
		if(releaseOwner)releaseOwner();
		const RECT settled=TranslateBarWindowRect(liveBounds,{7,9});
		const auto settleDeadline=std::chrono::steady_clock::now()+5s;
		while(owner.nativeDirectMoveRevision.load()&&std::chrono::steady_clock::now()<settleDeadline){owner.PollNativeDirectWindowMove();std::this_thread::sleep_for(1ms);}
		Check(!owner.nativeDirectMoveRevision.load()&&GetWindowRect(initial->hwnd,&actual)&&EqualRect(&actual,&settled)
			&&owner.directWindowPresentedTranslationX.load()==7&&owner.directWindowPresentedTranslationY.load()==9,
			"in-flight bar move completes at its own target without a rollback");
	}
	Check(service.SetBounds(WindowRole::Bar,initial->bounds),"bar fixture restores original native rectangle");
	std::fprintf(stderr,"[BarNativeMove] failures=%d\n",failures);return failures;
#else
	(void)gateOwner;(void)releaseOwner;return 1;
#endif
}

// 拖动交互
InteractionTask<BarSeekResult> BarUISetClass::Seek(const ExMessage& msg)
{
	using namespace Inkeys::UI::Bar;
	BarSeekResult result;
	if (!policy.draggable || policy.layoutMode != BarLayoutMode::Free) co_return result;
	if (IsBottomDockIndicatorPresentedAt(msg.x, msg.y))
	{
		result.allowClick = false;
		co_return result;
	}
	if (!msg.lbutton || IsBarPointerCancelMessage(msg))
	{
		result.allowClick = false;
		co_return result;
	}

	auto mainButton = superellipseMap[BarUISetSuperellipseEnum::MainButton];
	if (!mainButton) co_return result;
	PrepareBarMouseDragTracking(*this);

	const BarPendingDisplaySnapshot initialDisplaySnapshot =
		PendingDisplaySnapshot();
	auto ResolveInteractionZoom = [&](const BarPendingDisplaySnapshot& snapshot)
		{
			return ResolveBarBottomDockInteractionZoom(snapshot.dpi,
				static_cast<double>(barStyle.configZoom), snapshot.uiBaseScale);
		};
	// 几何交接或末笔呈现时等待所有权，异步让出 worker，不阻塞窗口线程。
	for (;;)
	{
		PollNativeDirectWindowMove();
		if(nativeDirectMoveRevision.load(memory_order_acquire))
		{
			co_await InteractionDelay(*this, std::chrono::milliseconds(1));
			if(offSignal||InteractionCancelled(*this)) co_return result;
			continue;
		}
		BarDirectWindowDragPhase expected = BarDirectWindowDragPhase::Idle;
		if (directWindowDragPhase.compare_exchange_weak(
			expected, BarDirectWindowDragPhase::Dragging,
			memory_order_acq_rel, memory_order_acquire)) break;
		if (expected == BarDirectWindowDragPhase::Dragging) co_return result;
		co_await InteractionDelay(*this, std::chrono::milliseconds(1));
		if (offSignal || InteractionCancelled(*this)) co_return result;
	}
	Inkeys::Plugin::GlobalUiCenter().SetBarDragging(true);
	auto FinishDirectWindowDrag = [&]()
		{
			Inkeys::Plugin::GlobalUiCenter().SetBarDragging(false);
			directWindowDragPhase.store(
				BarDirectWindowDragPhase::Idle, memory_order_release);
		};

	const BarBottomDockPresentedSnapshot initialPresentedSnapshot =
		BottomDockPresentedSnapshot();
	const double presentedZoom = initialPresentedSnapshot.zoom;
	double interactionZoom = presentedZoom;
	double maximumInteractionZoom = interactionZoom;
	const double initialTargetZoom =
		ResolveInteractionZoom(initialDisplaySnapshot);
	const bool initialDisplayTransitionPending =
		initialDisplaySnapshot.serial
			!= initialPresentedSnapshot.displaySerial
		|| abs(initialTargetZoom - presentedZoom) > 0.000001;
	const POINT initialPresentedTranslation =
		initialPresentedSnapshot.directTranslation;
	const BarBottomDockMode initialMode = initialPresentedSnapshot.mode;
	const BarBottomDockCenterMode initialCenterMode =
		initialPresentedSnapshot.centerMode;
	const BarBottomDockPhase initialPhase = initialPresentedSnapshot.phase;
	const BarBottomDockPhase initialCenterPhase =
		initialPresentedSnapshot.centerPhase;
	const bool initialRecoveryActive =
		initialPresentedSnapshot.recoveryActive;
	const double initialPresentedElasticDip =
		initialPresentedSnapshot.elasticOffsetDip;
	const double initialPresentedCenterElasticDip =
		initialPresentedSnapshot.centerElasticOffsetDip;
	const auto deferredTransitionBeforeGesture =
		bottomDockDeferredTransitionSerial.load(memory_order_acquire);
	const bool presentedStateRebaseRequired =
		initialDisplayTransitionPending
		|| deferredTransitionBeforeGesture
			> initialPresentedSnapshot.transitionSerial
		|| bottomDockMode.load(memory_order_acquire) != initialMode
		|| bottomDockPhase.load(memory_order_acquire) != initialPhase
		|| bottomDockRecoveryActive.load(memory_order_acquire)
			!= initialRecoveryActive
		|| abs(bottomDockElasticOffsetDip.load(memory_order_acquire)
			- initialPresentedElasticDip) > 0.000001
		|| bottomDockCenterMode.load(memory_order_acquire) != initialCenterMode
		|| bottomDockCenterPhase.load(memory_order_acquire) != initialCenterPhase
		|| abs(bottomDockCenterElasticOffsetDip.load(memory_order_acquire)
			- initialPresentedCenterElasticDip) > 0.000001
		|| directWindowDragTranslationX.load(memory_order_acquire) != initialPresentedTranslation.x
		|| directWindowDragTranslationY.load(memory_order_acquire) != initialPresentedTranslation.y;
	if (presentedStateRebaseRequired)
	{
		// 上一手势可能尚未提交 ULW；新手势先撤回到同一份已呈现 tuple。
		BeginBottomDockTransition();
		bottomDockMode.store(initialMode, memory_order_relaxed);
		bottomDockPhase.store(initialPhase, memory_order_relaxed);
		bottomDockRecoveryActive.store(
			initialRecoveryActive, memory_order_relaxed);
		bottomDockElasticOffsetDip.store(
			initialPresentedElasticDip, memory_order_relaxed);
		bottomDockCenterMode.store(initialCenterMode, memory_order_relaxed);
		bottomDockCenterPhase.store(initialCenterPhase, memory_order_relaxed);
		bottomDockCenterElasticOffsetDip.store(
			initialPresentedCenterElasticDip, memory_order_relaxed);
		directWindowDragTranslationX.store(
			initialPresentedTranslation.x, memory_order_relaxed);
		directWindowDragTranslationY.store(
			initialPresentedTranslation.y, memory_order_relaxed);
		(void)FinishBottomDockTransition(true);
	}
	double bodyToMainCenterScreenX =
		initialPresentedSnapshot.rawBodyCenterScreenX
			- initialPresentedSnapshot.rawMainCenterScreenX;
	LONG appliedDeltaX = directWindowDragTranslationX.load(memory_order_acquire);
	LONG appliedDeltaY = directWindowDragTranslationY.load(memory_order_acquire);
	bool directMoveFailed = false;

		auto ResolveDockInsetDip = [this]() noexcept
			{
				return Inkeys::UI::Bar::SceneBottomDockInsetDip(barState.fold);
			};
		auto ResolveDockDpiScale = [](UINT dpi) noexcept
			{
				return clamp(
					static_cast<double>(dpi ? dpi : USER_DEFAULT_SCREEN_DPI) /
					static_cast<double>(USER_DEFAULT_SCREEN_DPI), 0.5, 4.0);
			};
		BarBottomDockEnvironment environment{
			initialPresentedSnapshot.monitorBounds,
			initialPresentedSnapshot.workArea,
			interactionZoom,
			ResolveDockInsetDip(),
			ResolveDockDpiScale(initialPresentedSnapshot.dpi),
			initialPresentedSnapshot.desktopDockLine };
	unsigned long long observedDisplaySerial =
		initialPresentedSnapshot.displaySerial;
	bool displayEnvironmentAwaited = initialDisplayTransitionPending;
	unsigned long long requestedDisplaySerial = initialDisplaySnapshot.serial;
	double requestedDisplayZoom = initialTargetZoom;
	const double strokeWidthDip = mainButton->ft.has_value()
		? max(0.0, static_cast<double>(mainButton->ft.value().tar)) : 0.0;
	// 吸附阈值与上下夹边按已落地档位的主按钮边长（大 80 / 小 35）；
	// 尺寸过渡中途起拖时渲染线程会在起拖帧把几何对齐到同一终值。
	const double bodyHeightDip = ResolveBarSizeMetrics(NormalizeBarSizeMode(
		barStyle.appliedSizeMode.load(memory_order_acquire))).mainButtonSide;
	const double visibleHalfWidthDip = mainButton->GetW() / 2.0
		+ strokeWidthDip / 2.0;
	auto VisibleHalfHeightScreen = [&]()
		{
			return (bodyHeightDip + strokeWidthDip)
				* interactionZoom / 2.0;
		};

	const POINT startPointer = BarPointerScreenPoint(*this, msg);
	POINT previousPointer = startPointer;
	const double actualMainCenterScreenX =
		initialPresentedSnapshot.mainCenterScreenX;
	const double actualMainCenterScreenY =
		initialPresentedSnapshot.mainCenterScreenY;
	double grabOffsetScreenX = startPointer.x - actualMainCenterScreenX;
	const double initialRootY = (initialPresentedSnapshot.mapping.baseTopDip
		+ initialPresentedSnapshot.mapping.baseBottomDip) / 2.0;
	const double initialVisibleHeight = initialPresentedSnapshot.mainButtonVisibleHeightDip > 0.0
		&& std::isfinite(initialPresentedSnapshot.mainButtonVisibleHeightDip)
		? initialPresentedSnapshot.mainButtonVisibleHeightDip
		: initialPresentedSnapshot.mapping.baseBottomDip - initialPresentedSnapshot.mapping.baseTopDip;
	const auto grabAnchor = ResolveBarBottomDockGrabAnchor(initialPresentedSnapshot.mapping,
		initialRootY, initialVisibleHeight, startPointer.y,
		initialPresentedSnapshot.monitorOrigin.y,
		initialPresentedSnapshot.directTranslation.y, presentedZoom);
	if (!grabAnchor.valid)
	{
		result.allowClick = false;
		FinishDirectWindowDrag();
		co_return result;
	}
	// 阈值继续使用未形变主体；实际顶边从同一成功快照开始，只随有效输入平移。
	double grabOffsetScreenY = (grabAnchor.normalizedY - 0.5)
		* (bodyHeightDip + strokeWidthDip) * interactionZoom;
	const double initialFloatingVisibleBottomScreenY =
		startPointer.y - grabOffsetScreenY + VisibleHalfHeightScreen();
		// 任务栏动画中按下时，抓取已显示的中间位置，不能按终点制造脱离位移。
		const double initialDockCenterScreenY = initialMode == BarBottomDockMode::BottomDocked
			&& environment.insetDip <= 0.0
			? actualMainCenterScreenY : ResolveBarBottomDockCenterScreenY(
			ResolveBarBottomDockLine(
				environment.monitorBounds, environment.workArea,
				environment.insetDip, environment.dpiScale, environment.desktopDockLine),
			bodyHeightDip, strokeWidthDip, interactionZoom);
	const double minimumCenterY = environment.monitorBounds.top + VisibleHalfHeightScreen();
	const double maximumCenterY = max(minimumCenterY,
		static_cast<double>(environment.monitorBounds.bottom) - VisibleHalfHeightScreen());
	const double initialNormalCenterY = clamp(startPointer.y - grabOffsetScreenY,
		minimumCenterY, maximumCenterY);
	double effectivePointerScreenY = initialNormalCenterY + grabOffsetScreenY;
	double effectiveGripScreenX = ClampBarBottomDockMainCenterScreenX(
		actualMainCenterScreenX, environment.monitorBounds,
		visibleHalfWidthDip, interactionZoom);
	double dragGripScreenX = actualMainCenterScreenX;
	double dragTopScreenY = initialPresentedSnapshot.monitorOrigin.y
		+ initialPresentedSnapshot.mapping.visualTopDip * presentedZoom
		+ initialPresentedSnapshot.directTranslation.y;
	// 两轴只累计同一有效输入差；吸附/脱离不能重设 HWND 位移基准。
	double nativeGripBaselineScreenX = dragGripScreenX - initialPresentedTranslation.x;
	double nativeTopBaselineScreenY = dragTopScreenY - initialPresentedTranslation.y;
	BarBottomDockDragTracker dockTracker;
	dockTracker.Begin(initialMode, startPointer.y,
		initialFloatingVisibleBottomScreenY,
		initialDockCenterScreenY + grabOffsetScreenY, environment);
	BarBottomDockCenterDragTracker centerTracker;
	centerTracker.Begin(initialCenterMode,
		initialPresentedSnapshot.rawBodyCenterScreenX,
		initialMode == BarBottomDockMode::BottomDocked,
		!barState.fold, environment);
	bool dockIndicatorGestureActive = false;
	BeginBottomDockTransition();
	bottomDockDragRigidGripScreenX.store(
		startPointer.x - grabOffsetScreenX, memory_order_relaxed);
	bottomDockDragRigidGripScreenY.store(
		startPointer.y - grabOffsetScreenY, memory_order_relaxed);
	bottomDockDragTopScreenY.store(dragTopScreenY, memory_order_relaxed);
	bottomDockDragTopAnchorValid.store(true, memory_order_relaxed);
	bottomDockDragSession.fetch_add(1, memory_order_acq_rel);
	bottomDockIndicatorGestureEligible.store(false, memory_order_relaxed);
	bottomDockDragActive.store(true, memory_order_relaxed);
	bottomDockPhase.store(initialMode == BarBottomDockMode::BottomDocked
		? BarBottomDockPhase::Dragging : initialPhase, memory_order_relaxed);
	bottomDockCenterPhase.store(initialCenterMode
		== BarBottomDockCenterMode::Centered
		? BarBottomDockPhase::Dragging : initialCenterPhase,
		memory_order_relaxed);
	if (initialMode == BarBottomDockMode::BottomDocked
		|| presentedStateRebaseRequired)
		bottomDockElasticOffsetDip.store(
			initialPresentedElasticDip, memory_order_relaxed);
	const auto grabTransitionSerial = FinishBottomDockTransition(true);
	UpdateRendering(false);

	double maximumElasticTravelScreen = 0.0;
	double lastPublishedElasticDip = initialPresentedElasticDip;
	double lastPublishedCenterElasticDip = initialPresentedCenterElasticDip;
	bool downwardDetachSeen = false;
	bool downwardDetachBlockedAtRelease = false;
	bool gestureCancelled = false;
	DragCollapseGate dragCollapseGate;
	unsigned long long awaitedTransitionSerial = grabTransitionSerial;
	auto PublishPresentationBarrier = [&]()
		{
			// 缩放或显示参数改变时，先让 ULW 提交新尺寸，再允许直移旧位图。
			BeginBottomDockTransition();
			// 此处只标记屏障；抓手、顶边和位移由当前输入样本在下方整组发布。
			const auto barrierSerial = FinishBottomDockTransition(true);
			awaitedTransitionSerial = barrierSerial;
			UpdateRendering(false);
		};
	struct DockPublication
	{
		bool visualChanged = false;
		unsigned long long transitionSerial = 0;
	};
	auto PublishDockUpdate = [&](const BarBottomDockDragUpdate& update,
		const BarBottomDockCenterDragUpdate& centerUpdate, bool foldedDuringDrag)
		{
			DockPublication publication;
			publication.visualChanged = foldedDuringDrag || update.modeChanged || centerUpdate.modeChanged
				|| abs(update.elasticOffsetDip - lastPublishedElasticDip) > 0.000001
				|| abs(centerUpdate.elasticOffsetDip
					- lastPublishedCenterElasticDip) > 0.000001;
			bottomDockMode.store(update.mode, memory_order_release);
			bottomDockPhase.store(update.phase, memory_order_release);
			bottomDockElasticOffsetDip.store(
				update.elasticOffsetDip, memory_order_release);
			bottomDockCenterMode.store(centerUpdate.mode, memory_order_release);
			bottomDockCenterPhase.store(centerUpdate.phase, memory_order_release);
			bottomDockCenterElasticOffsetDip.store(
				centerUpdate.elasticOffsetDip, memory_order_release);
			const auto indicatorEligibility = Inkeys::UI::Bar::
				ResolveBarBottomDockIndicatorGestureEligibility(
					dockIndicatorGestureActive,
					update.captured
						&& update.mode == BarBottomDockMode::BottomDocked,
					centerUpdate.modeChanged,
					update.mode == BarBottomDockMode::BottomDocked,
					!barState.fold);
			dockIndicatorGestureActive = indicatorEligibility.gestureActive;
			const bool nextIndicatorGestureEligible = indicatorEligibility.eligible;
			publication.visualChanged = publication.visualChanged
				|| bottomDockIndicatorGestureEligible.load(memory_order_relaxed)
					!= nextIndicatorGestureEligible;
			// 竖向进入底栏或水平模式切换后锁存；仅离开底栏、折叠或结束手势清除。
			bottomDockIndicatorGestureEligible.store(
				nextIndicatorGestureEligible, memory_order_release);
			if (update.detached)
			{
				bottomDockRecoveryActive.store(true, memory_order_release);
				downwardDetachSeen = update.elasticOffsetDip > 0.0;
			}
			else if (update.captured)
			{
				bottomDockRecoveryActive.store(false, memory_order_release);
				downwardDetachSeen = false;
			}
			if (update.modeChanged || centerUpdate.modeChanged)
			{
				result.captured = result.captured || update.captured;
				result.detached = result.detached || update.detached;
				result.modeChanged = true;
				result.allowClick = false;
			}
			// 偶数 serial 发布在两轴模式、阶段、形变量和位移之后。
			publication.transitionSerial = FinishBottomDockTransition(
				update.modeChanged || centerUpdate.modeChanged || foldedDuringDrag);
			maximumElasticTravelScreen = max(maximumElasticTravelScreen,
				abs(update.elasticOffsetDip - initialPresentedElasticDip)
					* interactionZoom);
			maximumElasticTravelScreen = max(maximumElasticTravelScreen,
				abs(centerUpdate.elasticOffsetDip
					- initialPresentedCenterElasticDip) * interactionZoom);
			lastPublishedElasticDip = update.elasticOffsetDip;
			lastPublishedCenterElasticDip = centerUpdate.elasticOffsetDip;
			return publication;
		};

	double diagnosticDesiredCenterX = actualMainCenterScreenX;
	double diagnosticDesiredCenterY = actualMainCenterScreenY;
	ULONGLONG diagnosticLastTick = 0;
	bool diagnosticEnvironmentChanged = false;
	interaction->barPointerDragDiagnostics = {};
	interaction->barPointerDragDiagnostics.active = true;
	RecordBarDragPointerArrival(*this, false, interaction->barPointerLatest);
	RecordBarDragPointerDecision(*this, false, true);
	std::optional<BarSceneIdentity> diagnosticTarget;
	auto LogDragDiagnostics = [&](const char* event, bool force = false)
		{
			const auto now = GetTickCount64();
			if (!force && now - diagnosticLastTick < 500) return;
			diagnosticLastTick = now;
			if (!Inkeys::Log::Enabled(Inkeys::Log::Level::Info)) return;
			if (!diagnosticTarget)
			{
				// 拖动跨场景时，后续采样仍标出手势绑定的环境与修订。
				const auto* context = CurrentWorkerContext(*this);
				diagnosticTarget = context && context->action ? context->action->scene : ReadBarSceneIdentity(*this);
			}
			const auto presented = BottomDockPresentedSnapshot();
			const auto pending = PendingDisplaySnapshot();
			POINT cursor{};
			const bool cursorValid = GetCursorPos(&cursor) != FALSE;
			GUITHREADINFO ownerInfo{ sizeof(GUITHREADINFO) };
			const bool ownerInfoValid = DesktopBarCapture::ReadOwnerInfo(ownerInfo);
			const auto& trace = interaction->barPointerDragDiagnostics;
			// 光标只用于对比样本/呈现，不生成移动，也不据此推断按键状态。
			Inkeys::Log::TryFormat(Inkeys::Log::Level::Info, Inkeys::Log::Module::Input,
				"{} targetEnv={} scene={} [UiPointerDrag] event={} tick={} session={} source={} active={} dragging={} "
				"native={}/{} last=({},{},t{},k{},g{}) raw={}/{} last=({},{},t{},k{},g{},c{}) "
				"armed={} bound={} disabled={} rawActivity={} accepted=({},{},t{},k{}) "
				"cursor=({},{},valid{}) grab=({},{}) desired=({},{}) "
				"presented=({},{},rawX{},rigidY{}) applied=({},{}) presentedTranslation=({},{}) "
				"display={}/{} zoom={}/{} "
				"monitor=({},{},{},{}) transition={}/{} envChanged={} "
				"foreground={} capture={} ownerInfo={} cancelled={} moveFailed={}",
				LogPrefix().data(), Inkeys::UI::Bar::BarLogEnvironmentName(BarActionLogWorkspace(policy.workspaceTrim, *diagnosticTarget)),
				BarActionLogRevision(*diagnosticTarget),
				event, now, interaction->barPointerLatest.generation, static_cast<int>(interaction->barPointerLatest.source),
				BarPointerSessionActive(*this), interaction->barMouseGesture.Dragging(),
				trace.nativeConsumed, trace.nativeAccepted,
				trace.nativeLatest.screen.x, trace.nativeLatest.screen.y,
				trace.nativeLatest.messageTime, static_cast<int>(trace.nativeLatest.kind),
				trace.nativeLatest.generation, trace.rawConsumed, trace.rawAccepted,
				trace.rawLatest.screen.x, trace.rawLatest.screen.y,
				trace.rawLatest.messageTime, static_cast<int>(trace.rawLatest.kind),
				trace.rawLatest.generation, static_cast<int>(trace.rawLatest.cancelReason),
				interaction->barMouseArmed, trace.rawBound, trace.rawDisabled, trace.rawActivityTime,
				interaction->barPointerLatest.screen.x, interaction->barPointerLatest.screen.y,
				interaction->barPointerLatest.messageTime, static_cast<int>(interaction->barPointerLatest.kind),
				cursor.x, cursor.y, cursorValid, grabOffsetScreenX, grabOffsetScreenY,
				diagnosticDesiredCenterX, diagnosticDesiredCenterY,
				presented.mainCenterScreenX, presented.mainCenterScreenY,
				presented.rawMainCenterScreenX, presented.rigidTranslationDip * presented.zoom,
				appliedDeltaX, appliedDeltaY, presented.directTranslation.x, presented.directTranslation.y,
				presented.displaySerial, pending.serial, presented.zoom, ResolveInteractionZoom(pending),
				presented.monitorBounds.left, presented.monitorBounds.top,
				presented.monitorBounds.right, presented.monitorBounds.bottom,
				presented.transitionSerial, awaitedTransitionSerial, diagnosticEnvironmentChanged,
				reinterpret_cast<std::uintptr_t>(GetForegroundWindow()),
				reinterpret_cast<std::uintptr_t>(ownerInfo.hwndCapture), ownerInfoValid,
				gestureCancelled, directMoveFailed);
			diagnosticEnvironmentChanged = false;
		};
	LogDragDiagnostics("begin", true);

	auto ApplyAbsolutePointer = [&](POINT pointer)
		{
			const double stepX = static_cast<double>(pointer.x - previousPointer.x);
			const double stepY = static_cast<double>(pointer.y - previousPointer.y);
			const double stepLength = hypot(stepX, stepY);
			result.rawPathLength += stepLength;
			result.moved = result.moved || stepLength > 0.0;
			previousPointer = pointer;
			auto RebasePointerForPresentedEnvironment = [&](const auto& presented)
				{
					// 环境交接只从同一成功图像开启新的连续输入基准。
					dragGripScreenX = presented.mainCenterScreenX;
					effectiveGripScreenX = ClampBarBottomDockMainCenterScreenX(
						pointer.x - grabOffsetScreenX,
						environment.monitorBounds, visibleHalfWidthDip, interactionZoom);
					nativeGripBaselineScreenX = dragGripScreenX - presented.directTranslation.x;
					dragTopScreenY = presented.monitorOrigin.y
						+ presented.mapping.visualTopDip * presented.zoom + presented.directTranslation.y;
					nativeTopBaselineScreenY = dragTopScreenY - presented.directTranslation.y;
					const double minimumY = environment.monitorBounds.top + VisibleHalfHeightScreen();
					const double maximumY = max(minimumY,
						static_cast<double>(environment.monitorBounds.bottom) - VisibleHalfHeightScreen());
					effectivePointerScreenY = clamp(pointer.y - grabOffsetScreenY,
						minimumY, maximumY) + grabOffsetScreenY;
					bodyToMainCenterScreenX = presented.rawBodyCenterScreenX
						- presented.rawMainCenterScreenX;
					const double floatingBottom = pointer.y - grabOffsetScreenY
						+ VisibleHalfHeightScreen();
						// 已吸附手势保留成功呈现的基线，新的任务栏终点由松手后的动画消费。
						const double dockCenter = dockTracker.Mode() == BarBottomDockMode::BottomDocked
							&& environment.insetDip <= 0.0
							? presented.mainCenterScreenY : ResolveBarBottomDockCenterScreenY(
							ResolveBarBottomDockLine(
								environment.monitorBounds, environment.workArea,
								environment.insetDip, environment.dpiScale, environment.desktopDockLine),
							bodyHeightDip, strokeWidthDip, interactionZoom);
					dockTracker.RebaseDockGrip(
						dockCenter + grabOffsetScreenY, floatingBottom);
					centerTracker.Rebase(
						presented.rawBodyCenterScreenX,
						presented.monitorBounds);
					appliedDeltaX = directWindowDragTranslationX.load(
						memory_order_acquire);
					appliedDeltaY = directWindowDragTranslationY.load(
						memory_order_acquire);
				};
			auto AdoptPresentedEnvironment = [&](const auto& presented)
				{
					if (abs(presented.zoom - interactionZoom) > 0.000001)
						grabOffsetScreenX = ScaleBarDragGrabOffsetForZoom(
							grabOffsetScreenX, interactionZoom, presented.zoom);
					interactionZoom = presented.zoom;
					grabOffsetScreenY = (grabAnchor.normalizedY - 0.5)
						* (bodyHeightDip + strokeWidthDip) * interactionZoom;
					maximumInteractionZoom = max(
						maximumInteractionZoom, interactionZoom);
						environment = BarBottomDockEnvironment{
							presented.monitorBounds,
							presented.workArea,
							interactionZoom,
							ResolveDockInsetDip(),
							ResolveDockDpiScale(presented.dpi),
							presented.desktopDockLine };
					observedDisplaySerial = presented.displaySerial;
					requestedDisplaySerial = presented.displaySerial;
					requestedDisplayZoom = interactionZoom;
				};

			const auto presented = BottomDockPresentedSnapshot();
			const bool presentedEnvironmentChanged =
				presented.displaySerial != observedDisplaySerial
				|| abs(presented.zoom - interactionZoom) > 0.000001;
			if (presentedEnvironmentChanged)
			{
				// 真实上屏的环境立即接管阈值；形态 barrier 可继续等待自己的 serial。
				AdoptPresentedEnvironment(presented);
				RebasePointerForPresentedEnvironment(presented);
				displayEnvironmentAwaited = false;
				diagnosticEnvironmentChanged = true;
			}
			if (awaitedTransitionSerial != 0
				&& presented.transitionSerial >= awaitedTransitionSerial)
			{
				if (displayEnvironmentAwaited)
					AdoptPresentedEnvironment(presented);
				// 形态 barrier 只确认 HWND 位移已上屏，禁止用形变结果重设抓取基准。
				appliedDeltaX = directWindowDragTranslationX.load(
					memory_order_acquire);
				appliedDeltaY = directWindowDragTranslationY.load(
					memory_order_acquire);
				awaitedTransitionSerial = 0;
				displayEnvironmentAwaited = false;
			}
			const BarPendingDisplaySnapshot latestDisplaySnapshot =
				PendingDisplaySnapshot();
			const double latestZoom = ResolveInteractionZoom(
				latestDisplaySnapshot);
			const unsigned long long comparisonSerial = displayEnvironmentAwaited
				? requestedDisplaySerial : observedDisplaySerial;
			const double comparisonZoom = displayEnvironmentAwaited
				? requestedDisplayZoom : interactionZoom;
			if (latestDisplaySnapshot.serial != comparisonSerial
				|| abs(latestZoom - comparisonZoom) > 0.000001)
			{
				// 等待期间只为真正的新目标建立屏障，连续采样不会重复推进 serial。
				requestedDisplaySerial = latestDisplaySnapshot.serial;
				requestedDisplayZoom = latestZoom;
				displayEnvironmentAwaited = true;
				PublishPresentationBarrier();
			}

			const double floatingVisibleBottomScreenY =
				pointer.y - grabOffsetScreenY + VisibleHalfHeightScreen();
			const BarBottomDockDragUpdate dockUpdate = policy.dockable
				? dockTracker.Update(pointer.y, floatingVisibleBottomScreenY, environment) : BarBottomDockDragUpdate{};
			const bool realDrag = !ShouldAllowBarBottomDockClick(false, false,
				result.modeChanged || dockUpdate.modeChanged, result.rawPathLength,
				maximumElasticTravelScreen, maximumInteractionZoom);
			const bool foldedDuringDrag = !barState.fold && dragCollapseGate.Take(
				Inkeys::config.UI.Bar.AutoCollapse.Dragging, dockUpdate.mode, realDrag)
				&& FoldBarAutomatically(*this, true);
			const double rawMainCenterScreenX = pointer.x - grabOffsetScreenX;
			const double rawBodyCenterScreenX = rawMainCenterScreenX
				+ bodyToMainCenterScreenX;
			const BarBottomDockCenterDragUpdate centerUpdate = centerTracker.Update(
				rawBodyCenterScreenX,
				dockUpdate.mode == BarBottomDockMode::BottomDocked,
				!barState.fold, environment);
			const double nextEffectiveGripScreenX = ClampBarBottomDockMainCenterScreenX(
					pointer.x - grabOffsetScreenX, environment.monitorBounds,
					visibleHalfWidthDip, interactionZoom);
			dragGripScreenX += nextEffectiveGripScreenX - effectiveGripScreenX;
			effectiveGripScreenX = nextEffectiveGripScreenX;
			const double desiredMainCenterScreenX = dragGripScreenX;
			double desiredMainCenterScreenY = 0.0;
			if (dockUpdate.mode == BarBottomDockMode::BottomDocked)
				desiredMainCenterScreenY =
					dockUpdate.constrainedGripScreenY - grabOffsetScreenY;
			else
			{
				const double rawMainCenterScreenY =
					pointer.y - grabOffsetScreenY;
				desiredMainCenterScreenY = rawMainCenterScreenY;
				const double minimumY = environment.monitorBounds.top
					+ VisibleHalfHeightScreen();
				const double maximumY = max(minimumY,
					static_cast<double>(environment.monitorBounds.bottom)
						- VisibleHalfHeightScreen());
				desiredMainCenterScreenY = clamp(
					desiredMainCenterScreenY, minimumY, maximumY);
					const double dockCenterScreenY = ResolveBarBottomDockCenterScreenY(
						ResolveBarBottomDockLine(environment.monitorBounds,
							environment.workArea, environment.insetDip,
							environment.dpiScale, environment.desktopDockLine), bodyHeightDip,
						strokeWidthDip, interactionZoom);
				downwardDetachBlockedAtRelease =
					ShouldKeepBarBottomDockedAfterBlockedDownwardRelease(
						downwardDetachSeen, rawMainCenterScreenY,
						maximumY, dockCenterScreenY);
			}
			if (dockUpdate.mode == BarBottomDockMode::BottomDocked)
				downwardDetachBlockedAtRelease = false;
			const double minimumEffectiveY = environment.monitorBounds.top + VisibleHalfHeightScreen();
			const double maximumEffectiveY = max(minimumEffectiveY,
				static_cast<double>(environment.monitorBounds.bottom) - VisibleHalfHeightScreen());
			const double nextEffectivePointerScreenY = clamp(pointer.y - grabOffsetScreenY,
				minimumEffectiveY, maximumEffectiveY) + grabOffsetScreenY;
			// 不从形变后的 MapY(grab) 回算输入，避免底边恢复带动顶边漂移。
			dragTopScreenY += nextEffectivePointerScreenY - effectivePointerScreenY;
			effectivePointerScreenY = nextEffectivePointerScreenY;

			diagnosticDesiredCenterX = desiredMainCenterScreenX;
			diagnosticDesiredCenterY = desiredMainCenterScreenY;
			const LONG pixelDeltaX = static_cast<LONG>(lround(
				dragGripScreenX - nativeGripBaselineScreenX));
			const LONG pixelDeltaY = static_cast<LONG>(lround(
				dragTopScreenY - nativeTopBaselineScreenY));
			const bool translationChanged = pixelDeltaX != appliedDeltaX
				|| pixelDeltaY != appliedDeltaY;
			const bool anyModeChanged = dockUpdate.modeChanged
				|| centerUpdate.modeChanged;
			// 新形态屏障发布前退休未完成直移；已完成回执只保留真实位置基准，不替代新形态帧。
			if (anyModeChanged || foldedDuringDrag) CancelNativeDirectWindowMove(true);
			// 每个采样都用同一个 seqlock tuple 发布抓手、两轴映射和窗口位移。
			BeginBottomDockTransition();
			bottomDockDragRigidGripScreenX.store(
				dragGripScreenX, memory_order_relaxed);
			bottomDockDragRigidGripScreenY.store(
				pointer.y - grabOffsetScreenY, memory_order_relaxed);
			bottomDockDragTopScreenY.store(
				dragTopScreenY, memory_order_relaxed);
			if (translationChanged)
			{
				directWindowDragTranslationX.store(
					pixelDeltaX, memory_order_release);
				directWindowDragTranslationY.store(
					pixelDeltaY, memory_order_release);
			}
			const DockPublication publication = PublishDockUpdate(
				dockUpdate, centerUpdate, foldedDuringDrag);
			if (anyModeChanged || foldedDuringDrag)
			{
				// 捕获/脱离必须先由 ULW 同帧提交新位图和新位置，
				// 在此之前禁止当前或后续采样用 SetWindowPos 移动上一帧位图。
				awaitedTransitionSerial = publication.transitionSerial;
			}
			// 固定表面内的 dock/center 端点要抵消连续 HWND 位移，不能按纯平移漏掉重绘。
			if (awaitedTransitionSerial || dockUpdate.mode == BarBottomDockMode::BottomDocked
				|| centerUpdate.mode == BarBottomDockCenterMode::Centered) CancelNativeDirectWindowMove(true);
			bool requestRendering = publication.visualChanged || (translationChanged
				&& (dockUpdate.mode == BarBottomDockMode::BottomDocked
					|| centerUpdate.mode == BarBottomDockCenterMode::Centered));
			if (translationChanged)
			{
				// 吸附端点固定在世界坐标，必须由 ULW 同帧提交位置和抵消后的新像素。
				bool deferDirectMove = awaitedTransitionSerial != 0
					|| dockUpdate.mode == BarBottomDockMode::BottomDocked
					|| centerUpdate.mode == BarBottomDockCenterMode::Centered;
				if (!deferDirectMove)
				{
					unique_lock lock(directWindowDragMutex, try_to_lock);
					if (lock.owns_lock())
					{
						const auto serialBefore = bottomDockTransitionSerial.load(memory_order_acquire);
						const auto deferred = bottomDockDeferredTransitionSerial.load(memory_order_relaxed);
						const auto presented = bottomDockPresentedTransitionSerial.load(memory_order_relaxed);
						std::atomic_thread_fence(memory_order_acquire);
						const auto serialAfter = bottomDockTransitionSerial.load(memory_order_acquire);
						deferDirectMove = ShouldDeferBarDirectWindowMove(awaitedTransitionSerial,
							publication.transitionSerial, serialBefore, serialAfter, deferred, presented);
					}
					if (!deferDirectMove && lock.owns_lock() && committedWindowScreenBoundsReady)
					{
						// ULW 后续阶段失败时缓存不可直移，交给完整呈现重试接管。
						const RECT currentWindowRect = committedWindowScreenBounds;
						const POINT desiredTranslation{ pixelDeltaX, pixelDeltaY };
						const POINT presentedTranslation{
							directWindowPresentedTranslationX.load(memory_order_acquire),
							directWindowPresentedTranslationY.load(memory_order_acquire) };
						const POINT moveDelta = ResolveBarDirectWindowMoveDelta(
							desiredTranslation, presentedTranslation);
						// 离屏轨迹保留最终 sink；产品只发布绝对目标，真实完成在回执中确认。
						bool movedSynchronously = false;
#if INKEYS_TESTING
						if (const auto* context = CurrentWorkerContext(*this); context && context->testHooks.directMove)
						{
							if ((moveDelta.x || moveDelta.y) && !context->testHooks.directMove(floating_window,
								currentWindowRect.left + moveDelta.x, currentWindowRect.top + moveDelta.y))
							{ directMoveFailed = true; return false; }
							movedSynchronously = true;
						}
						else
#endif
						if (!RequestNativeDirectWindowMoveLocked(desiredTranslation,publication.transitionSerial)) requestRendering = true;
						if (movedSynchronously && (moveDelta.x || moveDelta.y))
						{
							committedWindowScreenBounds=TranslateBarWindowRect(currentWindowRect,moveDelta);
							RebaseBottomDockPresentedWindow(desiredTranslation,moveDelta);
							lock_guard lightLock(borderCursorLightMutex);
							for(size_t i=0;i<borderCursorVisibleRegionCount;++i) OffsetRect(&borderCursorVisibleRegions[i],moveDelta.x,moveDelta.y);
						}
					}
					else requestRendering = true;
				}
				else { CancelNativeDirectWindowMove(true); requestRendering = true; }
				appliedDeltaX = pixelDeltaX;
				appliedDeltaY = pixelDeltaY;
			}
			if (requestRendering) UpdateRendering(false);
			return translationChanged || publication.visualChanged;
		};

	ExMessage pointerMessage = msg;
	while (!offSignal && !directMoveFailed)
	{
		PollNativeDirectWindowMove();
		// 无输入时也输出限频摘要，才能区分流中断与已到达样本被仲裁拒绝。
		LogDragDiagnostics("tracking");
		if (!(co_await NextBarInteractionMessage(*this, pointerMessage, EM_MOUSE, floating_window, true, nullptr,
			InteractionClock::now() + std::chrono::milliseconds(8))))
		{
			if (offSignal || InteractionCancelled(*this)) { gestureCancelled = true; break; }
			continue;
		}
		if (IsBarPointerCancelMessage(pointerMessage))
		{
			gestureCancelled = true;
			break;
		}
		(void)ApplyAbsolutePointer(BarPointerScreenPoint(*this, pointerMessage));
		if (!ShouldAllowBarBottomDockClick(false, false, result.modeChanged,
			result.rawPathLength, maximumElasticTravelScreen, maximumInteractionZoom))
			BeginBarMouseDrag(*this); // 沿用原点击阈值；阈值内 Raw Up 不能触发折叠。
		if (pointerMessage.message == WM_LBUTTONUP) break;
	}

	if (offSignal) gestureCancelled = true;
	LogDragDiagnostics("end", true);
	interaction->barPointerDragDiagnostics.active = false;

	if (InteractionCancelled(*this)) gestureCancelled = true;
	if (directMoveFailed)
	{
		// 直接移动失败时以最后一次真实上屏 tuple 为准，不能回到手势开始时的旧快照。
		const auto rollbackSnapshot = BottomDockPresentedSnapshot();
		BeginBottomDockTransition();
		bottomDockMode.store(rollbackSnapshot.mode, memory_order_relaxed);
		bottomDockPhase.store(rollbackSnapshot.phase, memory_order_relaxed);
		bottomDockElasticOffsetDip.store(
			rollbackSnapshot.elasticOffsetDip, memory_order_relaxed);
		bottomDockRecoveryActive.store(
			rollbackSnapshot.recoveryActive, memory_order_relaxed);
		bottomDockCenterMode.store(
			rollbackSnapshot.centerMode, memory_order_relaxed);
		bottomDockCenterPhase.store(
			rollbackSnapshot.centerPhase, memory_order_relaxed);
		bottomDockCenterElasticOffsetDip.store(
			rollbackSnapshot.centerElasticOffsetDip, memory_order_relaxed);
		directWindowDragTranslationX.store(
			rollbackSnapshot.directTranslation.x, memory_order_relaxed);
		directWindowDragTranslationY.store(
			rollbackSnapshot.directTranslation.y, memory_order_relaxed);
		bottomDockDragActive.store(false, memory_order_relaxed);
		bottomDockIndicatorGestureEligible.store(false, memory_order_relaxed);
		(void)FinishBottomDockTransition(true);
	}
	else
	{
		dockTracker.End();
		centerTracker.End();
		const BarBottomDockMode finalMode = downwardDetachBlockedAtRelease
			? BarBottomDockMode::BottomDocked : dockTracker.Mode();
		const auto releasePresented = BottomDockPresentedSnapshot();
		const double currentVisualOffset = releasePresented.elasticOffsetDip;
		const double currentShapeOffset = releasePresented.mode == BarBottomDockMode::BottomDocked
			? releasePresented.mapping.visualBottomDip - releasePresented.mapping.baseBottomDip
			: (releasePresented.mapping.visualBottomDip - releasePresented.mapping.visualTopDip)
				- (releasePresented.mapping.baseBottomDip - releasePresented.mapping.baseTopDip);
		const bool needsRecovery = abs(currentVisualOffset) > BarBottomDockSettleDistanceDip
			|| abs(currentShapeOffset) > BarBottomDockSettleDistanceDip;
		const BarBottomDockCenterMode finalCenterMode =
			finalMode == BarBottomDockMode::BottomDocked && !barState.fold
				? centerTracker.Mode() : BarBottomDockCenterMode::Free;
		const auto& releaseHorizontal = releasePresented.horizontalMapping;
		const double currentCenterOffset = releaseHorizontal.rigidGripTranslationXDip;
		const bool centerNeedsRecovery = abs(currentCenterOffset) > BarBottomDockSettleDistanceDip
			|| abs(releaseHorizontal.visualLeftDip - releaseHorizontal.baseLeftDip) > BarBottomDockSettleDistanceDip
			|| abs(releaseHorizontal.visualRightDip - releaseHorizontal.baseRightDip) > BarBottomDockSettleDistanceDip;
		const bool releaseModeChanged = bottomDockMode.load(
			memory_order_acquire) != finalMode
			|| bottomDockCenterMode.load(memory_order_acquire)
				!= finalCenterMode;
		BeginBottomDockTransition();
		bottomDockMode.store(finalMode, memory_order_release);
		bottomDockPhase.store(needsRecovery
			? BarBottomDockPhase::Recovering
			: BarBottomDockPhase::Stable, memory_order_release);
		// 松手只发布成功形状的偏移；渲染端归位 root 后从同一成功端点接续。
		bottomDockElasticOffsetDip.store(needsRecovery
			? currentVisualOffset : 0.0, memory_order_release);
		bottomDockRecoveryActive.store(
			finalMode == BarBottomDockMode::Floating && needsRecovery,
			memory_order_release);
		bottomDockCenterMode.store(finalCenterMode, memory_order_release);
		bottomDockCenterPhase.store(centerNeedsRecovery
			? BarBottomDockPhase::Recovering : BarBottomDockPhase::Stable,
			memory_order_release);
		bottomDockCenterElasticOffsetDip.store(centerNeedsRecovery
			? currentCenterOffset : 0.0, memory_order_release);
		bottomDockDragActive.store(false, memory_order_relaxed);
		bottomDockIndicatorGestureEligible.store(false, memory_order_relaxed);
		(void)FinishBottomDockTransition(releaseModeChanged);
	}
	FinishDirectWindowDrag();
	// 松手只发布接管请求；布局值由渲染线程吸收，避免和动画线程并发写对象。
	if (!offSignal) UpdateRendering(false);
	result.allowClick = ShouldAllowBarBottomDockClick(
		directMoveFailed, gestureCancelled, result.modeChanged,
		result.rawPathLength, maximumElasticTravelScreen,
		maximumInteractionZoom);
	result.released = !gestureCancelled && !directMoveFailed
		&& pointerMessage.message == WM_LBUTTONUP;
	POINT releasePoint = BarPointerScreenPoint(*this, pointerMessage);
	if (result.allowClick && BarScreenToLayout(*this, releasePoint)
		&& IsBottomDockIndicatorPresentedAt(releasePoint.x, releasePoint.y))
		result.allowClick = false;
	co_return result;
}

namespace Inkeys::UI::Bar
{
	void NotifyBorderCursorSurfacePointerEntered() noexcept
	{
		if (!offSignal) NotifyLightingPointer({LightingPointerEventKind::Entered});
	}

	void NotifyBorderCursorSurfacePointerLeft() noexcept
	{
		if (!offSignal) NotifyLightingPointer({LightingPointerEventKind::Left});
	}

	void PublishBorderCursorSurfaceBounds(
		unsigned int index, const RECT& bounds, bool visible) noexcept
	{
		auto& inputState = *DesktopBarInstance().interaction;
		if (index >= inputState.borderCursorSurfaceRegions.size()) return;
		const bool valid = visible && bounds.right > bounds.left
			&& bounds.bottom > bounds.top;
		bool leftVisibleSurface = false;
		{
			std::lock_guard lock(inputState.borderCursorSurfaceRegionMutex);
			leftVisibleSurface = inputState.borderCursorSurfaceRegionVisible[index]
				&& !valid;
			inputState.borderCursorSurfaceRegions[index] = valid ? bounds : RECT{};
			inputState.borderCursorSurfaceRegionVisible[index] = valid;
		}
		if (leftVisibleSurface && !offSignal) NotifyLightingPointer(
			{LightingPointerEventKind::Left,static_cast<std::uintptr_t>(index)+1});
	}

	Inkeys::Message::Reply QueueWindowMessageInLayoutSpace(
		HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
	{
		auto& desktop = DesktopBarInstance();
		const auto extraInfo = static_cast<ULONG_PTR>(GetMessageExtraInfo());
		UiDiag::Raw("bar_queue", hwnd, message, wParam, lParam, desktop.interaction->barPointerMouse.DiagnosticId(), "channel_callback");
		if (Inkeys::Message::IsPointerGeneratedMouseMessage(
			message, extraInfo))
		{ UiDiag::Log("bar_queue",hwnd,"filter","pointer_promoted_mouse",message,nullptr,"extra=0x%llx",static_cast<unsigned long long>(extraInfo)); return { Inkeys::Message::Action::Discard, 0 }; }
		if (message == WM_KEYDOWN || message == WM_KEYUP || message == WM_SYSKEYDOWN || message == WM_SYSKEYUP)
			return {}; // Bar 不接管键盘，交由窗口默认处理。
		if (!IsBarCoordinateMessage(message)) return {};
		// 原生 Down/Move/Up 按值进入唯一交互 worker；Raw 只补充当前连续手势。

		// 在窗口线程入队时就固化屏幕坐标，避免 resize 后用新原点解释旧 client 消息。
		Inkeys::Window::MessageDispatch::Sample posted;
		const bool hasPosted = Inkeys::Window::MessageDispatch::TryGet(
			hwnd, message, wParam, lParam, posted);
		POINT point{};
		if (hasPosted) point = posted.screen;
		else if (message == WM_MOUSEWHEEL || message == WM_MOUSEHWHEEL)
		{
			point.x = GET_X_LPARAM(lParam);
			point.y = GET_Y_LPARAM(lParam);
		}
		else
		{
			const LPARAM messagePosition = static_cast<LPARAM>(GetMessagePos());
			point.x = GET_X_LPARAM(messagePosition);
			point.y = GET_Y_LPARAM(messagePosition);
		}
		const POINT screenPoint = point;
		BarScreenToLayout(desktop, point);

		ExMessage queued{};
		queued.message = static_cast<USHORT>(message);
		queued.x = static_cast<short>(clamp<LONG>(point.x, SHRT_MIN, SHRT_MAX));
		queued.y = static_cast<short>(clamp<LONG>(point.y, SHRT_MIN, SHRT_MAX));
		queued.wheel = message == WM_MOUSEWHEEL || message == WM_MOUSEHWHEEL
			? GET_WHEEL_DELTA_WPARAM(wParam) : 0;
		const WORD keyState = GET_KEYSTATE_WPARAM(wParam);
		queued.shift = (keyState & MK_SHIFT) != 0;
		queued.ctrl = (keyState & MK_CONTROL) != 0;
		queued.lbutton = (keyState & MK_LBUTTON) != 0;
		queued.mbutton = (keyState & MK_MBUTTON) != 0;
		queued.rbutton = (keyState & MK_RBUTTON) != 0;
		const bool down = message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK;
		const auto ticket = down ? AcquireBarNativeCapture(desktop, hwnd) : desktop.interaction->mainNativeCaptureOwnership.Current(hwnd);
		bool accepted = false;
		if (down || message == WM_LBUTTONUP || message == WM_MOUSEMOVE)
		{
			Pointer::Sample sample;
			sample.source = Pointer::Source::Mouse;
			sample.kind = down ? Pointer::Kind::Down : message == WM_LBUTTONUP
				? Pointer::Kind::Up : Pointer::Kind::Move;
			if (down) desktop.interaction->barNativeMouseActiveGeneration = ++desktop.interaction->barNativeMouseGeneration;
			sample.generation = desktop.interaction->barNativeMouseActiveGeneration;
			if (sample.kind == Pointer::Kind::Up) desktop.interaction->barNativeMouseActiveGeneration = 0;
			sample.screen = screenPoint;
			sample.messageTime = hasPosted ? posted.time : static_cast<DWORD>(GetMessageTime());
			sample.tick = Inkeys::Window::MessageDispatch::PostedTick(sample.messageTime);
			accepted = EnqueueBarPointerSample(desktop, hwnd, queued, sample, ticket);
		}
		else accepted = EnqueueMainInteractionMessage(desktop, hwnd, queued, ticket);
		if (message == WM_LBUTTONUP || (down && !accepted)) ReleaseBarNativeCapture(desktop, hwnd, ticket);
		return { accepted ? Inkeys::Message::Action::Discard : Inkeys::Message::Action::Handled, 0 };
	}

	void NotifyCanvasStrokeAccepted(const AcceptedStrokeBegin& notice) noexcept
	{
		auto& inputState = *DesktopBarInstance().interaction;
		if (offSignal) return;
		{
			std::lock_guard lock(inputState.barAcceptedStrokeMutex);
			if (inputState.barAcceptedStrokeCount == inputState.barAcceptedStrokes.size())
			{
				// 候选有界；突发时保留较新的场景，不为每个笔迹分配消息。
				inputState.barAcceptedStrokeRead = (inputState.barAcceptedStrokeRead + 1) % inputState.barAcceptedStrokes.size();
				--inputState.barAcceptedStrokeCount;
			}
			inputState.barAcceptedStrokes[(inputState.barAcceptedStrokeRead + inputState.barAcceptedStrokeCount)
				% inputState.barAcceptedStrokes.size()] = notice;
			++inputState.barAcceptedStrokeCount;
		}
		WakeInteractionWorker();
	}

	void NotifyCanvasDrawingStarted()
	{
		auto& inputState = *DesktopBarInstance().interaction;
		// 只在首个并发笔迹进入时通知窗口线程，避免每个采样或多指笔迹重复切换状态。
		if (inputState.BarCanvasDrawingActivityCount.fetch_add(1, std::memory_order_acq_rel) == 0)
		{
			inputState.BarCanvasDrawingStartSerial.fetch_add(1, std::memory_order_acq_rel);
			if (!offSignal && floating_window)
				PostMessage(floating_window, BarCanvasDrawingActivityMessage, 1, 0);
		}
	}

	void NotifyCanvasDrawingEnded()
	{
		auto& inputState = *DesktopBarInstance().interaction;
		unsigned int activityCount =
			inputState.BarCanvasDrawingActivityCount.load(std::memory_order_acquire);
		while (activityCount != 0
			&& !inputState.BarCanvasDrawingActivityCount.compare_exchange_weak(
				activityCount, activityCount - 1,
				std::memory_order_acq_rel, std::memory_order_acquire))
		{
		}
	}
}

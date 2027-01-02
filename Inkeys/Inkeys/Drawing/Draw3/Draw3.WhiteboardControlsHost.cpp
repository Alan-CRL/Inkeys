#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "Draw3.WhiteboardControlsHost.h"
#include "Draw3.DiagnosticOutput.h"
#include "Draw3.HapticDiagnostics.h"
#include "Draw3.HapticRequest.h"
#include "Draw3.HiddenWindowTest.h"
#include "../../../IdtConfiguration.h"
#include "../../../IdtState.h"
#include <chrono>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include "../../Input/UiPointerInput.h"
#include "../../Input/UiPointerDiagnostics.h"
#include <tuple>
#include <utility>

import Inkeys.Drawing.Draw3.environments;
import Inkeys.Drawing.Draw3.contact_input;
import Inkeys.Drawing.Draw3.diagnostics;
import Inkeys.Other.Config;
import Inkeys.Display;
import Inkeys.UI.Bar;
import Inkeys.UI.Bar.Haptics;
import Inkeys.UI.Bar.SurfaceLayout;
import Inkeys.UI.PageControl;
import Inkeys.UI.RenderPipeline;
import Inkeys.UI.UI3;

namespace Inkeys::Drawing::Draw3
{
	namespace Bar = Inkeys::UI::Bar;
	namespace Page = Inkeys::UI::PageControl;
	namespace Pipeline = Inkeys::UI::RenderPipeline;
	using Clock = std::chrono::steady_clock;
	constexpr double NoControlsDeadline = std::numeric_limits<double>::infinity();

	static SIZE BarTileSize(const Layers::LayerTile& bar) noexcept
	{
		return {bar.bounds.right - bar.bounds.left, bar.bounds.bottom - bar.bounds.top};
	}

	static bool CanTrimBarTile(SIZE capacity, SIZE required) noexcept
	{
		if (required.cx <= 0 || required.cy <= 0 || capacity.cx < required.cx || capacity.cy < required.cy) return false;
		const auto pixels = std::int64_t(capacity.cx) * capacity.cy;
		const auto used = std::int64_t(required.cx) * required.cy;
		return pixels > 2 * used && pixels - used >= 1024 * 1024 / 4;
	}

	void WhiteboardBarCapacity::Prepare(double nowMs) noexcept
	{
		due = deadline && nowMs >= *deadline;
	}

	void WhiteboardBarCapacity::Apply(Layers::LayerTile& bar, bool layoutChanged, bool scaleChanged) noexcept
	{
		// 准入后才能看到本帧真实几何。到期同帧重开、切换布局时仍复用旧容量。
		const auto size = BarTileSize(bar);
		// 候选批次可能被拒收，已受理的期限只能在 Accept 中撤销。
		candidateChanged = layoutChanged || scaleChanged || bar.capacityAnimating || size.cx != required.cx || size.cy != required.cy;
		// 缩放变化只让本批重新定规格。拒收后切回原缩放，仍从已受理的容量和期限重试。
		bar.capacity = scaleChanged ? SIZE{} : accepted;
		bar.capacityFloor = due && !candidateChanged && deadline && CanTrimBarTile(accepted, size) ? SIZE{} : bar.capacity;
	}

	void WhiteboardBarCapacity::Accept(const Layers::LayerTile& bar, double nowMs) noexcept
	{
		accepted = bar.capacity;
		required = BarTileSize(bar);
		due = false;
		if (bar.capacityAnimating || !CanTrimBarTile(accepted, required)) deadline.reset();
		else if (candidateChanged || !deadline) deadline = nowMs + 5000.0;
	}

	static double WhiteboardUiScale(double dpi, BarSizeMode sizeMode)
	{
		const auto mode = static_cast<Inkeys::Display::UiScaleBaseMode>(Inkeys::config.UI.Bar.UseTaskbarHeightAsScaleBase.load());
		const double zoom = (std::clamp)(static_cast<double>(Inkeys::config.UI.Bar.Zoom2), 0.5, 2.0);
		if (mode != Inkeys::Display::UiScaleBaseMode::Dpi)
		{
			const auto display = Inkeys::Display::GetSnapshot();
			if (const auto* monitor = display ? display->Primary() : nullptr)
			{
				const auto& metrics = ResolveBarSizeMetrics(sizeMode);
				return Inkeys::Display::ResolveUiScaleBase(*display,*monitor,mode,metrics.barHeight,metrics.taskbarBasicQuantity) * zoom;
			}
		}
		return dpi * zoom;
	}

	struct WhiteboardControlsHost::State final : IInputHitProvider
	{
		std::shared_ptr<BarUISetClass> owner = std::make_shared<BarUISetClass>(Bar::BarInstancePolicy::Whiteboard());
		std::shared_ptr<Bar::BarInputRegistration> input;
		Page::WhiteboardPages pages;
		Page::WhiteboardCallbacks callbacks;
		std::function<bool(const Haptics::Click&)> publishClick;
		// 白板翻页激活反馈接收者（绘制线程）：只对本接触的笔凭据激活后发布；鼠标/手指无凭据，业务结果不影响。
		struct PageFeedback
		{
			const Haptics::Click* click;
			const std::function<bool(const Haptics::Click&)>* publish;
		};
		static void PageActivated(void* opaque) noexcept
		{
			const auto& feedback = *static_cast<const PageFeedback*>(opaque);
			const auto& source = *feedback.click;
			const bool valid = source && Bar::Haptics::Activate(source, GetTickCount64());
			const bool accepted = valid && *feedback.publish && (*feedback.publish)(source);
			HapticDiagnostics::Log("whiteboard_page_click", "accepted=%d pointer=%u reason=%s", accepted,
				source ? source->pointerId : 0, !source ? "no_pen_session" : !valid ? "invalid_source" : accepted ? "queued" : "host_rejected");
		}
		Bar::HostedBarFrame frame;
		// 测试探针：主栏文字（布局坐标）。每次主栏光栅都记入 pendingLabels，光栅成功才替换 appearanceLabels；
		// 主栏本批不光栅时沿用上一次（像素未变）。captureBatch 为本批是否处于外观采集。
		std::vector<std::pair<std::wstring, RECT>> appearanceLabels, pendingLabels;
		bool captureBatch = false, hintPainted = false; // hintPainted：最近一次主栏光栅是否画出悬停提示
		std::function<void()> wake;
		Bar::BarRouteLogState hitSnapshotLog, readinessLog, mailboxLog;
		bool rasterFailureLogged = false;
		std::shared_ptr<const Bar::BarExternalHitSnapshot> hits;
		std::uint64_t accepted = 0, acceptedLayer = 0, pageRevision = 0;
		SIZE client{};
		POINT clientOrigin{};
		double dpi = 1, zoom = 1, nowMs = 0;
		int current = 0, total = 0, pattern = 0;
		bool switching = false, unsaved = false, frozen = true, dirty = true, staged = false;
		bool settleAnimations = false;
		bool canUndo = false, canRedo = false;
		bool showRight = false, acceptedRight = false, debug = false;
		SIZE committedBody{}, committedClient{};
		double committedDpi = 0, committedZoom = 0;
		int acceptedMenu = 0, acceptedPage = 0;
		std::uint64_t menuRequest = 0;
		int candidateMenu = 0;
		void CancelMenuRequest()
		{
			if (input && menuRequest) input->CancelPageMenu(menuRequest);
			menuRequest = 0;
		}
		void DismissMenu()
		{
			CancelMenuRequest();
			pages.DismissMenu();
		}
		bool MenuSuperseded() const
		{
			return menuRequest && (!InputReady() || menuRequest != input->LatestMenuRequest());
		}
		bool MenuChanged() const
		{
			return MenuSuperseded() || (menuRequest && !pages.State().menu && input->PageMenuReady(menuRequest));
		}
		void ResolveMenu(std::uint32_t panels)
		{
			if (!menuRequest) return;
			if (MenuSuperseded()) DismissMenu();
			else if (input->PageMenuReady(menuRequest) && !BarUISetClass::HasExternalMenu(panels))
				pages.OpenMenu();
		}
		bool pluginOwner = false; // 已登记为白板翻页的动作执行者
		std::optional<std::pair<std::uint64_t, bool>> pluginPublished;
		void ClosePluginOwner()
		{
			pluginOwner = false;
			pluginPublished.reset();
			auto& center = Inkeys::Plugin::GlobalUiCenter();
			center.CloseOwner(Inkeys::Plugin::UiActionOwner::WhiteboardPager);
			(void)center.PublishWhiteboardPager({});
		}
		~State() { if (pluginOwner) ClosePluginOwner(); }
		std::uint64_t acceptedPageGeneration = 0;
		std::uint32_t rgb = 0, acceptedPanels = 0, candidatePanels = 0;
		std::uint64_t generation = 0;
		Clock::time_point time{};
		double intervalMs = 1000.0 / 60.0;
		double animationDueMs = NoControlsDeadline, businessDueMs = NoControlsDeadline;

		WhiteboardBarCapacity barCapacity;
		std::uint64_t barLayout = 0;

		void UpdateInterval()
		{
			const double interval = 1000.0 / (Inkeys::config.UI.FrameRate.load() == 30 ? 30 : 60);
			// 从上一拍的名义期限重算，悬停、加载等业务期限不随档位偏移。
			animationDueMs += interval - intervalMs;
			intervalMs = interval;
		}

		void ResetDeadlines()
		{
			animationDueMs = businessDueMs = NoControlsDeadline;
			lightPending = false;
			barCapacity = {};
			committedTile = {};
		}
		PresentationTarget* target = nullptr;
		std::function<bool(POINT)> lastHit;
		POINT committedOrigin{}, committedTranslation{};
		bool suspended = true, retiringInput = false;
		struct Press
		{
			RoutedContactEvent down;
			std::uint64_t pageGeneration;
			int page;
			bool barAuxiliary;
		};
		std::array<std::optional<Press>,3> presses;
		unsigned hoverClaim = 0;
		std::optional<POINT> lightClient;
		RECT committedBarBounds{}, committedTile{};
		std::uint64_t lightSerial = 0;
		// 主栏外部帧是否已收尾（三块的调试框与末帧由各自管线与已提交块给出，宿主不再自记）。
		bool barCompleted = true;
		Inkeys::UI::UI3::PointLightContactGate lightGate;
		bool lightOver = false, lightPending = false;
		struct ScheduleCounts
		{
			unsigned checks = 0, staged = 0, lights = 0, merged = 0, immediate = 0;
			unsigned animation = 0, business = 0, maintenance = 0, changed = 0;
			unsigned accepted = 0, rejected = 0, restaged = 0, growths = 0;
		} schedule;
		double scheduleStartMs = 0;
		POINT cursorTranslation{}; // 本批点光样本换算到布局坐标时用的平移（上一批已受理的平移）

		// 白板光照域：主栏光源（布局坐标）换算到屏幕（布局 → 客户区 → 屏幕）后发布，翻页与编辑器只订阅这一域。
		void PublishLighting() const
		{
			const auto& l = frame.lighting;
			const double x = double(clientOrigin.x) + frame.translation.x, y = double(clientOrigin.y) + frame.translation.y;
			Inkeys::UI::UI3::SurfaceSharedLighting shared;
			shared.primaryScreenX = x + l.primaryLight.x;
			shared.primaryScreenY = y + l.primaryLight.y;
			shared.primaryRadiusPixels = l.primaryRadius;
			// 点光样本按换算时的平移还原到屏幕；平移变化的批次不能用新平移偏移鼠标点光。
			shared.cursorScreenX = double(clientOrigin.x) + cursorTranslation.x + l.cursorScreenLight.x;
			shared.cursorScreenY = double(clientOrigin.y) + cursorTranslation.y + l.cursorScreenLight.y;
			shared.cursorRadiusPixels = l.cursorRadius;
			shared.cursorIntensity = l.cursorIntensity;
			shared.drawingPenColor = l.drawingPenColor;
			shared.drawingPenColorBlend = l.drawingPenColorBlend;
			shared.drawingLightOpacity = l.drawingLightOpacity;
			shared.primaryVisible = l.primaryLightVisible;
			shared.cursorVisible = l.cursorLightVisible;
			shared.edgeLightingEnabled = l.edgeLightingEnabled;
			Inkeys::UI::UI3::PublishSharedLighting(shared, Inkeys::UI::UI3::LightingDomain::Whiteboard);
		}

		void ObserveRouteFault(Bar::BarRouteLogState& state, bool failed, const char* reason, std::uint64_t tx = 0) const noexcept
		{
			const auto edge = state.Observe(failed);
			if (edge == Bar::BarRouteLogEdge::None) return;
			const bool failure = edge == Bar::BarRouteLogEdge::Failed;
			DiagnosticOutput::Printf(failure ? DiagnosticOutput::OutWarn : DiagnosticOutput::OutInfo,
				"[WhiteboardControls][route] %s tx=%llu scene=%llu reason=%s result=%s\n",
				owner->LogPrefix().data(), static_cast<unsigned long long>(tx),
				static_cast<unsigned long long>(owner->ReadSceneFacts().revision), reason,
				failure ? "failed" : "recovered");
		}
		bool InputReady() const { return input && !retiringInput && input->InitialSnapshotPublished(); }

		static POINT Pixel(PointF p) { return {static_cast<LONG>(std::lround(p.x)), static_cast<LONG>(std::lround(p.y))}; }
		POINT Screen(POINT p) const { return {p.x + committedOrigin.x, p.y + committedOrigin.y}; }
		int InstanceHit(POINT p) const
		{
			if (owner->HitTestInstance(p) != Bar::BarHit::None) return 1;
			if (pages.HitTest(0,Screen(p))) return 2;
			if (pages.HitTest(1,Screen(p))) return 3;
			return 0;
		}
		bool Visible() const
		{
			if (frozen || suspended || !target || !accepted) return false;
			const auto& layer = target->upperLayers.Committed(Layers::LayerKind::Controls);
			return layer.revision == acceptedLayer && !layer.tiles.empty() && layer.tiles.front().visible
				&& layer.tiles.front().mainBarHitVersion == accepted;
		}
		std::optional<std::uint64_t> HitTest(PointF p, InputDeviceType, std::uint64_t revision) const override
		{
			if (!Visible() || revision != acceptedLayer) return {};
			const auto hit = InstanceHit(Pixel(p));
			return hit ? std::optional<std::uint64_t>{static_cast<std::uint64_t>(hit)} : std::nullopt;
		}
		bool RejectWithdrawn(PointF p) const override { return !Visible() && lastHit && lastHit(Pixel(p)); }
		// 触觉悬停层去重（E2b）：可见性、撤下命中是否存在、已受理代际与翻页代际。
		std::uint64_t HitStateKey() const override
		{
			return ((acceptedLayer * 1099511628211ull) ^ (accepted << 3) ^ (pageRevision << 17)) | (Visible() ? 1u : 0u) | (lastHit ? 2u : 0u);
		}
		std::function<bool(POINT)> NavigationHitTest(std::uint64_t) const override { return lastHit; }

		Bar::BarPointerInput BarEvent(const RoutedContactEvent& e, Inkeys::Input::UiPointer::Kind kind) const
		{
			namespace P = Inkeys::Input::UiPointer;
			const auto clientPoint = Pixel(e.client);
			const auto source = e.source == InputDeviceType::Touch ? P::Source::Touch
				: e.source == InputDeviceType::Pen ? P::Source::Pen : P::Source::Mouse;
			Bar::BarPointerInput result{};
			result.layoutPoint = {clientPoint.x - committedTranslation.x, clientPoint.y - committedTranslation.y};
			result.captureToken = e.ticket;
			result.sample = {kind,source,Screen(clientPoint),GetTickCount64(),GetTickCount(),e.id.generation,e.id.contextId,e.id.contactId};
			if (kind == P::Kind::Cancel) result.sample.cancelReason = P::CancelReason::Requested;
			result.haptic = e.click; // 同接触 Down/Move/Up/Cancel 共用凭据，worker 按桌面路径写入会话与消息。
			return result;
		}
		bool TryReserve(const RoutedContactEvent& event) override
		{
			namespace Diag = Inkeys::Input::UiPointer::Diagnostics;
			bool barAuxiliary = false;
			auto hit = Bar::BarHit::None;
			const auto trace = [&](const char* reason) {
				if (!Diag::Enabled()) return;
				const auto down = BarEvent(event, Inkeys::Input::UiPointer::Kind::Down);
				const auto clientPoint = Pixel(event.client);
				Diag::Log("bar", nullptr, "whiteboard_reserve", reason, WM_LBUTTONDOWN, &down.sample,
					"ticket=%llu claim=%llu hit=%llu layer=%llu client=%ld,%ld layout=%ld,%ld kind=%d auxiliary=%d menu=%d request=%llu undo=%d redo=%d",
					static_cast<unsigned long long>(event.ticket), static_cast<unsigned long long>(event.claim),
					static_cast<unsigned long long>(accepted), static_cast<unsigned long long>(acceptedLayer),
					clientPoint.x, clientPoint.y, down.layoutPoint.x, down.layoutPoint.y, static_cast<int>(hit),
					barAuxiliary, acceptedMenu, static_cast<unsigned long long>(menuRequest), canUndo, canRedo);
			};
			if (event.source == InputDeviceType::MouseRight) { trace("right_button"); return false; }
			if (presses[event.claim-1]) { trace("already_pressed"); return false; }
			if (event.claim == 1)
			{
				if (!input) { trace("no_input"); return false; }
				// 按下时锁存归属，收起时不能用动画移动后的命中反推。
				hit = owner->HitTestInstance(Pixel(event.client), &barAuxiliary);
				barAuxiliary |= hit == Bar::BarHit::Panel;
				if (barAuxiliary && menuRequest && !MenuSuperseded()) { trace("page_owns_menu"); return false; }
				const bool reserved = input->Deliver(BarEvent(event,Inkeys::Input::UiPointer::Kind::Down));
				// 只观察真实的 Down 和终态预留结果；右键、已有按压和移动包不参与。
				if (!retiringInput) ObserveRouteFault(mailboxLog, !reserved, "mailbox-reservation");
				if (!reserved) { trace("mailbox_rejected"); return false; }
			}
			trace(event.claim == 1 ? "bar_queued" : "page_reserved");
			presses[event.claim-1] = Press{event,acceptedPageGeneration,acceptedPage,barAuxiliary};
			return true;
		}
		void Deliver(const RoutedContactEvent& event) override
		{
			namespace P = Inkeys::Input::UiPointer;
			auto& press = presses[event.claim-1];
			if (!press) return;
			const bool up = event.phase == ContactPhase::Up;
			if (event.claim == 1)
			{
				// Down 已随票据预留原子入队。后续包不再猜测接触归属。
				if (event.phase != ContactPhase::Down && input)
					input->Deliver(BarEvent(event,up ? P::Kind::Up : P::Kind::Move));
			}
			else
			{
				const unsigned side = static_cast<unsigned>(event.claim - 2);
				const auto p = Screen(Pixel(event.client));
				// 翻页在绘制线程分派：绑定 Press 保存的本接触凭据，场景同命中 Up 由 ButtonPointerState 自动通知激活。
				PageFeedback feedback{&press->down.click, &publishClick};
				Inkeys::UI::UI3::ActivationFeedbackScope feedbackScope({&feedback, &PageActivated});
				// 主栏可能在翻页按下与抬起之间打开，旧子页不能执行命令。
				if (MenuSuperseded()) DismissMenu();
				if (event.phase == ContactPhase::Down) pages.PointerDown(side,p);
				else if (up) pages.PointerUp(side,p,callbacks,press->pageGeneration,press->page);
				else pages.PointerMove(side,p);
			}
			if (up) press.reset();
		}
		void Cancel(const RoutedContactId& id) override { CancelPress(id, false); }
		// 窗口级取消：主栏 worker 只撤销未激活的会话凭据（E3，design §10.6）。
		void CancelWindowCleanup(const RoutedContactId& id) override { CancelPress(id, true); }
		void CancelPress(const RoutedContactId& id, bool windowCleanup)
		{
			for (auto& press : presses)
			{
				if (!press) continue;
				const auto& e = press->down;
				if (e.id.contextId != id.contextId || e.id.contactId != id.contactId || e.id.generation != id.generation) continue;
				if (e.claim == 1 && input)
				{
					auto cancel = BarEvent(e,Inkeys::Input::UiPointer::Kind::Cancel);
					cancel.hapticPendingOnly = windowCleanup;
					input->Deliver(cancel);
				}
				else if (e.claim >= 2) pages.PointerCancel(static_cast<unsigned>(e.claim-2));
				press.reset();
				return;
			}
		}
		bool AwaitCancellations(std::chrono::milliseconds timeout) override { return !input || input->AwaitCancels(timeout); }
		void ReclaimCancelled() override
		{
			// 迟到 worker 已失去执行权限。保留其邮箱直到确认，再发布后继注册。
			if (input) { DismissMenu(); input->Freeze(); retiringInput = true; }
		}
		void Hover(std::optional<PointF> clientPoint, std::uint64_t claim) override
		{
			if (hoverClaim >= 2 && hoverClaim != claim && !presses[hoverClaim-1]) pages.PointerLeave(hoverClaim-2);
			if ((claim == 1 || hoverClaim == 1) && input)
			{
				RoutedContactEvent e{};
				e.source = InputDeviceType::MouseLeft;
				e.client = claim == 1 && clientPoint ? *clientPoint : PointF{-30000,-30000};
				input->Deliver(BarEvent(e,Inkeys::Input::UiPointer::Kind::Move));
			}
			if (clientPoint && claim >= 2 && !presses[claim-1])
				pages.PointerMove(static_cast<unsigned>(claim-2), Screen(Pixel(*clientPoint)));
			hoverClaim = static_cast<unsigned>(claim);
		}
	};

	WhiteboardControlsHost::WhiteboardControlsHost(std::function<void()> wake) : state_(std::make_unique<State>())
	{
		auto& s = *state_;
		s.wake = std::move(wake);
		s.pages.SetWake(s.wake);
		s.callbacks.previousPage = RequestWhiteboardPreviousPage;
		s.callbacks.nextPage = RequestWhiteboardNextPage;
		s.callbacks.cancelMenu = [&s] { s.CancelMenuRequest(); };
		s.callbacks.requestMenu = [&s]
		{
			if (s.MenuSuperseded()) s.DismissMenu();
			if (s.menuRequest) { s.DismissMenu(); return; } // 等待确认时再次点击，撤销待开意图。
			if (!s.InputReady()) return;
			// 另一指正在操作主栏属性时，通过原邮箱交付 Cancel，释放捕获并阻止迟到的 Up。
			if (s.presses[0] && s.presses[0]->barAuxiliary)
			{
				const auto id = s.presses[0]->down.id;
				s.CancelPress(id, false);
			}
			s.menuRequest = s.input->RequestPageMenu();
			if (s.menuRequest) s.dirty = true;
		};
		s.owner->SyncHostedStyle();
		s.owner->ConfigureLocalizedTypography();
		Bar::InitializeUI(*s.owner);
		s.owner->barButtonSet.PresetInitialization();
		s.owner->barButtonSet.RegisterBuiltInComponents();
		// 进入白板时插件可能早已注册了组件：首版快照之前先从目录取一次。
		(void)s.owner->barButtonSet.SyncPluginComponents();
		s.owner->barButtonSet.Load();
		s.owner->barState.fold = false;
		s.owner->barState.widgetPosition.mainBar = true;
		// 首版在交给 worker 前发布，此后只有交互 owner 可生成 CPU 快照。
		s.owner->PublishExternalRenderSnapshot();
		Resume();
	}

	WhiteboardControlsHost::~WhiteboardControlsHost()
	{
		if (!Unregister()) state_->input->WaitForUnregister();
	}

	void WhiteboardControlsHost::UpdateMouseLighting(std::optional<POINT> client)
	{
		auto& s = *state_;
		// 落笔后熄灭的点光只有指针进入主栏或翻页才恢复跟随（与桌面主栏同一规则）。
		const bool wasOver = s.lightOver;
		s.lightOver = client && s.InstanceHit(*client) != 0;
		if (client && !s.lightGate.Sample(s.lightOver)) client.reset();
		// 第 0 块含动画预约留白。主栏只取已受理的实际内容，再合并可见翻页块。
		RECT area = s.committedBarBounds;
		if (s.target)
		{
			const auto& tiles = s.target->upperLayers.Committed(Layers::LayerKind::Controls).tiles;
			for (size_t i = 1; i < tiles.size(); ++i)
				if (tiles[i].visible) UnionRect(&area, &area, &tiles[i].bounds);
		}
		const int radius = static_cast<int>(std::ceil(Inkeys::UI::UI3::BorderCursorLightRadius * s.zoom));
		InflateRect(&area, radius, radius);
		if (!s.Visible() || !Bar::GetBarCursorLightingEnabled() || (client && !PtInRect(&area,*client))) client.reset();
		if (client.has_value() == s.lightClient.has_value() && (!client ||
			(client->x == s.lightClient->x && client->y == s.lightClient->y))) return;
		// 唯一调用点就在绘制线程 Prepare 之前，原地登记即可。命中内的子控件与捕获归属不能由层号推断，
		// 只合并连续未命中、未捕获的纯追光。进入、离开、启灭与已有候选仍立即刷新，Hover 照常逐次路由。
		const bool coalesce = client && s.lightClient && !wasOver && !s.lightOver &&
			!s.staged && !s.dirty && !s.target->inputRouter.ActiveClaimedCount();
		if (s.target && s.target->upperLayers.whiteboardPacing.enabled)
		{
			++s.schedule.lights;
			if (coalesce && s.lightPending) ++s.schedule.merged;
			if (!coalesce) ++s.schedule.immediate;
		}
		s.lightPending = coalesce;
		s.lightClient = client;
		++s.lightSerial;
		if (!coalesce) s.dirty = true;
	}

	void WhiteboardControlsHost::CanvasContactStarted()
	{
		auto& s = *state_;
		// 画布起笔在绘制线程到达，主栏状态交给当前注册的交互 worker 更新。
		if (s.input && !s.retiringInput) s.input->NotifyCanvasContactStarted();
		DismissPageMenu();
		s.lightGate.ContactStarted(s.lightOver);
		if (!s.lightClient) return;
		s.lightClient.reset();
		s.lightPending = false;
		++s.lightSerial;
		s.dirty = true;
		s.wake();
	}

	void WhiteboardControlsHost::RegisterInput(void* presentationTarget)
	{
		auto& s = *state_;
		s.target = static_cast<PresentationTarget*>(presentationTarget);
		s.target->inputRouter.Register(Layers::LayerKind::Controls,s);
		if (s.hitSnapshotLog.Failed() && s.Visible()) s.ObserveRouteFault(s.hitSnapshotLog, false, "hit-snapshot-missing");
	}
	bool WhiteboardControlsHost::UnregisterInput(void* presentationTarget, void* contactCoordinator)
	{
		auto& s = *state_;
		s.target = nullptr;
		s.suspended = true;
		return static_cast<PresentationTarget*>(presentationTarget)->inputRouter.Unregister(s,
			*static_cast<ContactInputCoordinator*>(contactCoordinator), s.owner->LogPrefix().data());
	}

	void WhiteboardControlsHost::ObserveRouteAvailability()
	{
		auto& s = *state_;
		if (!s.target || s.frozen) return;
		// 观察实际 Down 所见的已受理版本，候选绘制和悬停查询不产生日志。
		s.ObserveRouteFault(s.hitSnapshotLog, !s.Visible(), "hit-snapshot-missing");
		s.ObserveRouteFault(s.readinessLog, !s.InputReady(), "instance-not-ready");
	}

	int WhiteboardControlsHost::InstanceHit(POINT client) const { return state_->InstanceHit(client); }
	bool WhiteboardControlsHost::TestPagePoint(unsigned button, POINT& client) const
	{
		if (!state_->pages.ButtonPoint(0, button, client)) return false;
		client.x -= state_->committedOrigin.x;
		client.y -= state_->committedOrigin.y;
		return true;
	}

	bool WhiteboardControlsHost::Resume(std::uint64_t tx)
	{
		auto& s = *state_;
		// 解冻首批使用新 worker 发布的快照，其中已经包含 T0 取消后的状态。
		const auto observeReady = [&](bool ready) {
			// 解冻时 worker 尚未发布首份快照是正常过渡，不记失败；失败只由实际 Down 或注册失败观察。
			if (ready && s.InputReady() && s.readinessLog.Failed())
				s.ObserveRouteFault(s.readinessLog, false, "instance-not-ready", tx);
			return ready;
		};
		if (!s.frozen && s.input) return observeReady(!s.settleAnimations || s.input->InitialSnapshotPublished());
		if (s.frozen && s.input && !Freeze()) return false;
		s.input = BarUISetClass::RegisterRoutedInput(s.owner, {reinterpret_cast<std::uintptr_t>(this), 1}, s.wake, true);
		s.frozen = false;
		s.dirty = true;
		s.wake();
		return observeReady(s.input && (!s.settleAnimations || s.input->InitialSnapshotPublished()));
	}

	bool WhiteboardControlsHost::Freeze()
	{
		// 冻结或注销（Unregister → Freeze）同样清空白板光照域。
		Inkeys::UI::UI3::PublishSharedLighting({}, Inkeys::UI::UI3::LightingDomain::Whiteboard);
		auto& s = *state_;
		if (!s.frozen)
		{
			s.frozen = true;
			s.ResetDeadlines();
			Discard();
			s.DismissMenu();
			if (s.pluginOwner) s.ClosePluginOwner();
			s.settleAnimations = true;
			s.lightClient.reset();
			s.dirty = true;
		}
		if (!s.input) return true;
		s.input->Freeze();
		if (!s.input->Unregister()) return false;
		s.input.reset();
		s.retiringInput = false;
		return true;
	}

	bool WhiteboardControlsHost::Unregister() { return Freeze(); }

	void WhiteboardControlsHost::Discard(bool restage)
	{
		auto& s = *state_;
		if (s.staged && !s.frozen && s.target && s.target->upperLayers.whiteboardPacing.enabled)
		{
			if (restage) ++s.schedule.restaged;
			else ++s.schedule.rejected;
		}
		// 光栅前取消、层表拒收或准备失败：打开的主栏计划按失败收尾（拒收；已收尾或过期修订不再生效）。
		// RenderExternalFrame 可能已开计划但尚未来得及写入 paint。先标记收尾，避免重复拒收。
		if (!std::exchange(s.barCompleted, true)) s.owner->CompleteExternalFrame(E_FAIL, false);
		s.frame.paint = {};
		s.hits.reset();
		for (unsigned side = 0; side < 2; ++side) s.pages.Discard(side);
		// 层表拒收时已保留整批重画请求，保底光栅可以直接开始，不再置脏。
		if (restage)
		{
			s.dirty = true;
			s.staged = false;
		}
	}

	void WhiteboardControlsHost::Invalidate()
	{
		Discard();
		state_->ResetDeadlines();
		state_->owner->DiscardHostedDevice();
		state_->pages.ReleaseDeviceResources();
	}

	void WhiteboardControlsHost::Withdraw()
	{
		auto& s = *state_;
		s.ResetDeadlines();
		s.owner->WithdrawExternalHits();
		s.pages.Withdraw(0);
		s.pages.Withdraw(1);
		// 白板控件撤下：清空白板光照域，编辑器与翻页不再沿用旧光源。
		Inkeys::UI::UI3::PublishSharedLighting({}, Inkeys::UI::UI3::LightingDomain::Whiteboard);
		s.accepted = s.acceptedLayer = s.acceptedPanels = s.acceptedMenu = 0;
		s.showRight = s.acceptedRight = false;
	}

	bool WhiteboardControlsHost::Changed(SIZE client, double dpi, int current, int total, bool switching,
		std::uint32_t rgb, int pattern, bool unsaved, std::uint64_t generation) const
	{
		const auto& s = *state_;
		if (s.frozen) return s.dirty;
		return s.dirty || client.cx != s.client.cx || client.cy != s.client.cy || dpi != s.dpi
			|| s.zoom != WhiteboardUiScale(dpi, s.frame.sizeMode) || s.debug != Bar::DebugModeEnabled()
			|| std::tie(current,total,switching,rgb,pattern,unsaved,generation)
				!= std::tie(s.current,s.total,s.switching,s.rgb,s.pattern,s.unsaved,s.generation)
			|| s.MenuChanged() || s.pageRevision != s.pages.Revision() || s.owner->ExternalNextDue() == Clock::time_point::min();
	}

	std::optional<double> WhiteboardControlsHost::CapacityDeadline() const noexcept
	{
		// 已登记的批次由现有预绘、提交和重试调度接管，不能反复发布已过期的等待。
		return state_->frozen || state_->staged ? std::nullopt : state_->barCapacity.deadline;
	}

	void WhiteboardControlsHost::Prepare(Layers::PresentationLayer& layer, SIZE client, double dpi,
		int current, int total, bool switching, std::uint32_t rgb, int pattern, bool unsaved,
		std::uint64_t generation, double nowMs, POINT clientOrigin)
	{
		auto& s = *state_;
		if (!s.frozen && s.retiringInput && s.input && s.input->Unregister())
		{
			s.input.reset();
			s.retiringInput = false;
		}
		if (!s.frozen && !s.input && Inkeys::UI::UI3::InteractionWorkerRunning())
		{
			s.input = BarUISetClass::RegisterRoutedInput(s.owner, {reinterpret_cast<std::uintptr_t>(this),1}, s.wake, true);
			if (!s.input) s.ObserveRouteFault(s.readinessLog, true, "instance-not-ready");
		}
		// 渲染图只投影历史，计时和布局锁存由交互线程统一维护。
		if (!s.frozen && s.input && !s.retiringInput)
		{
			const auto scene = s.owner->ReadSceneFacts();
			if (scene.revision && (s.canUndo != scene.facts.canUndo || s.canRedo != scene.facts.canRedo))
			{
				s.canUndo = scene.facts.canUndo;
				s.canRedo = scene.facts.canRedo;
				s.input->NotifyHistoryChanged();
			}
		}
		if (!s.frozen && s.readinessLog.Failed() && s.InputReady())
			s.ObserveRouteFault(s.readinessLog, false, "instance-not-ready");
		const bool changed = Changed(client,dpi,current,total,switching,rgb,pattern,unsaved,generation)
			|| s.clientOrigin.x != clientOrigin.x || s.clientOrigin.y != clientOrigin.y;
		s.clientOrigin = clientOrigin;
		if (!s.frozen && !s.staged && (layer.clock.active || s.lightPending))
		{
			s.UpdateInterval();
			layer.clock.nextDue = (std::min)(s.animationDueMs, s.businessDueMs);
			// 锚定上次实际开帧，不随新样本延期。提前到达的业务、动画或回收批次也会带走最新光标。
			if (s.lightPending) layer.clock.nextDue = (std::min)(layer.clock.nextDue, s.nowMs + s.intervalMs);
			layer.clock.active = layer.clock.nextDue != NoControlsDeadline;
		}
		const auto deadline = CapacityDeadline();
		const bool maintenance = deadline && nowMs >= *deadline;
		const bool stage = changed || maintenance || (!s.staged && layer.clock.active && layer.clock.Due(nowMs));
		if (s.target && s.target->upperLayers.whiteboardPacing.enabled)
		{
			auto& counts = s.schedule;
			++counts.checks;
			if (stage)
			{
				++counts.staged;
				counts.changed += changed;
				counts.animation += nowMs >= s.animationDueMs;
				counts.business += nowMs >= s.businessDueMs;
				counts.maintenance += maintenance;
			}
			if (!s.scheduleStartMs) s.scheduleStartMs = nowMs;
			if (nowMs - s.scheduleStartMs >= 1000.0)
			{
				// 同一批可有多个到期原因。与呈现侧 WhiteboardPacing 的光栅、受理分别统计。
				DiagnosticOutput::Line(DiagnosticOutput::OutInfo)
					<< "[WhiteboardControlsSchedule] layer=" << s.acceptedLayer << " hit=" << s.accepted
					<< " checks=" << counts.checks << " staged=" << counts.staged << " changed=" << counts.changed
					<< " animationDue=" << counts.animation << " businessDue=" << counts.business
					<< " maintenanceDue=" << counts.maintenance << " lights=" << counts.lights
					<< " immediateLights=" << counts.immediate << " mergedLights=" << counts.merged
					<< " accepted=" << counts.accepted << " rejected=" << counts.rejected
					<< " restaged=" << counts.restaged << " barGrowths=" << counts.growths << std::endl;
				counts = {};
				s.scheduleStartMs = nowMs;
			}
		}
		if (!stage) return;
		// 未绘制的中间样本没有上屏像素。光照管线按上次绘制和最新光斑合并损伤，备用纹理另补历史。
		s.lightPending = false;
		const double zoom = WhiteboardUiScale(dpi, s.frame.sizeMode);
		s.barCapacity.Prepare(nowMs);
		auto* pacing = s.target ? &s.target->upperLayers.whiteboardPacing : nullptr;
		if (pacing && pacing->enabled && !s.frozen && !pacing->pending.dueMs)
		{
			if (!layer.clock.active) pacing->previousUiMs = 0;
			pacing->pending = {};
			pacing->pending.dueMs = !changed && maintenance ? (std::min)(*deadline, layer.clock.nextDue) :
				!changed && layer.clock.active ? layer.clock.nextDue : nowMs;
		}
		s.client = client;
		s.dpi = dpi;
		s.zoom = zoom;
		s.debug = Bar::DebugModeEnabled();
		std::tie(s.current,s.total,s.switching,s.rgb,s.pattern,s.unsaved,s.generation)
			= std::tie(current,total,switching,rgb,pattern,unsaved,generation);
		if (s.menuRequest && (switching || current != s.pages.State().currentPage || generation != s.pages.State().generation))
			s.DismissMenu();
		s.pages.Update(current,total,switching,rgb,pattern,unsaved,generation);
		s.staged = true;
		s.dirty = false;
		if (changed || maintenance || !layer.clock.active) layer.clock.nextDue = nowMs;
		layer.clock.active = true;
		if (s.frozen)
		{
			layer.advanceRequested = false;
			layer.withdrawingHit = !layer.tiles.empty();
			layer.tiles.clear();
			return;
		}
		// 旧布局可能有命中退出。先保留足够的预算索引，到准入后再推进并决定实际可见块。
		s.candidatePanels = s.owner->ExternalPanelMask();
		s.ResolveMenu(s.candidatePanels);
		s.pageRevision = s.pages.Revision();
		const bool hidesPager = s.acceptedRight && !Bar::ResolveWhiteboardControlsLayout(
			client, s.committedBody, s.frame.sizeMode, dpi, s.zoom).showRightPager;
		// 恢复首批是状态变化，沿用撤下命中批次的无预算延后准入。
		layer.withdrawingHit = s.settleAnimations || s.owner->ExternalStyleChanged(s.frame) || (s.acceptedPanels & ~s.candidatePanels) != 0 || hidesPager
			|| (s.acceptedMenu && s.acceptedMenu != s.pages.State().menu);
		layer.tiles.resize(3);
		for (auto& tile : layer.tiles)
			if (IsRectEmpty(&tile.bounds)) tile.bounds = {0,0,1,1};
		// 独立准入信号：准入后由 BeginBatch 推进，各块是否光栅由本批计划决定，不预标 redraw。
		layer.advanceRequested = true;
	}

	void WhiteboardControlsHost::CopyAppearanceForTest(WhiteboardControlsTestProbe& probe) const
	{
		const auto& frame = state_->frame;
		// 样式由 worker 异步发布。只把首次消费新样式的已提交画面作为首帧，避免取到已在途的旧批。
		const bool changedStyle = frame.style.darkStyle.load() != probe.appearanceDark ||
			(frame.sizeMode == BarSizeMode::Compact) != probe.appearanceCompact ||
			frame.style.backgroundOpacity.load() != probe.appearanceBg || frame.style.contentOpacity.load() != probe.appearanceFg;
		if (probe.captureAppearance.load() && probe.firstAppearance.empty() && probe.capturedHitVersion == state_->accepted &&
			(!probe.captureStyleChange || changedStyle)) probe.firstAppearance = probe.lastAppearance;
		probe.appearanceClient = state_->client;
		probe.pointHitVersion = state_->accepted;
		probe.appearanceDpi = frame.dpiScale;
		probe.appearanceDark = frame.style.darkStyle.load();
		probe.appearanceCompact = frame.sizeMode == BarSizeMode::Compact;
		probe.appearanceBg = frame.style.backgroundOpacity.load();
		probe.appearanceFg = frame.style.contentOpacity.load();
		probe.appearanceTool = static_cast<int>(frame.tool);
		probe.appearanceMenu = state_->acceptedMenu;
		probe.leftPagerSettled = state_->pages.NextDue(0, state_->time) == Clock::time_point::max();
		probe.appearancePanels = frame.panelMask;
		probe.appearanceUiScale = frame.uiScale;
		probe.labelHitVersion = state_->captureBatch ? state_->accepted : 0;
		if (probe.labelHitVersion && state_->hintPainted)
		{
			++probe.hoverSnapshots;
			if (frame.hoverButtonFading) ++probe.hoverFadeSnapshots;
		}
		if (probe.appearanceHintShown && (!state_->hintPainted || probe.lastHintTarget != frame.hoverTarget))
			probe.hintLoss = !probe.labelHitVersion ? "other-unobserved" : !frame.hoverTarget ? "target-cleared" :
				probe.lastHintTarget != frame.hoverTarget ? "target-changed" : "other";
		probe.lastHintTarget = frame.hoverTarget;
		if (!probe.labelHitVersion)
		{
			probe.appearanceLabels.clear();
			probe.appearanceHintShown = false;
			return;
		}
		probe.appearanceLabels.clear();
		for (auto [text, local] : state_->appearanceLabels)
		{
			OffsetRect(&local, frame.translation.x, frame.translation.y);
			probe.appearanceLabels.emplace_back(std::move(text), local);
		}
		probe.appearanceHintShown = state_->hintPainted;
		// 翻页块按本块计划决定是否光栅（无变化的批次不重画），文字与位置在受理后直接读场景，不依赖本批是否光栅。
		probe.appearancePageBodies = {};
		for (unsigned side = 0; side < 2; ++side)
		{
			if (side && !state_->acceptedRight) continue;
			RECT body = state_->pages.VisitLabelsForTest(side, [&](const std::wstring& text, RECT screen) {
				OffsetRect(&screen, -state_->clientOrigin.x, -state_->clientOrigin.y);
				probe.appearanceLabels.emplace_back(text, screen);
			});
			OffsetRect(&body, -state_->clientOrigin.x, -state_->clientOrigin.y);
			probe.appearancePageBodies[side] = body;
		}
	}

	bool WhiteboardControlsHost::BeginBatch(Layers::PresentationLayer& layer, WhiteboardControlsTestProbe* probe,
		Clock::time_point frameTime)
	{
		auto& s = *state_;
		// 准入信号在开批次时消耗；冻结时同样清除，避免层一直判定变化而不休眠。
		layer.advanceRequested = false;
		if (s.frozen) return true;
		// 准入可能晚于名义期限，动画按实际经过的时间推进，期限仍沿原节拍递增。
		s.time = frameTime;
		s.nowMs = GetQpcTimeMilliseconds();
		s.UpdateInterval();
		s.staged = true;
		const RECT client{0,0,s.client.cx,s.client.cy};
		s.frame = {};
		s.captureBatch = probe && probe->captureAppearance.load();
		if (probe)
		{
			// 主栏块无变化的批次不光栅：文字在每次光栅时都记，不只在采集期间，否则只改翻页的终帧读不到主栏文字。
			s.pendingLabels.clear();
			s.frame.observeLabel = [&s](const std::wstring& text, RECT local) { s.pendingLabels.emplace_back(text, local); };
		}
		s.frame.stableTile = true;
		// Prepare 可能连续替换候选，只有受理后才能更新客户区、原点和缩放基准。
		const bool resized = s.client.cx != s.committedClient.cx || s.client.cy != s.committedClient.cy;
		if (!resized && s.dpi == s.committedDpi && s.zoom == s.committedZoom)
			s.frame.previousTile = s.committedTile;
		s.frame.previousContent = s.committedBarBounds;
		s.frame.previousTranslation = s.committedTranslation;
		s.frame.dpiScale = s.dpi;
		s.frame.cursorSerial = s.lightSerial;
		s.cursorTranslation = s.committedTranslation;
		if (s.lightClient) s.frame.cursorLayout = POINT{s.lightClient->x - s.committedTranslation.x,
			s.lightClient->y - s.committedTranslation.y};
		s.frame.uiScale = s.zoom;
		s.frame.resolveUiScale = WhiteboardUiScale;
		s.frame.settleAnimations = s.settleAnimations;
		s.frame.useActualAnimationElapsed = true;
		Pipeline::FrameContext context{};
		context.frameTime = s.time;
		// 调用前就把主栏计划记为未收尾：协调器在置在途之后仍可能抛异常（如命中候选分配失败），
		// Draw3 捕获后经 Discard 拒收，才能收尾已打开的计划；否则之后每次开帧都返回 Retry。
		// 没有打开计划时（未成批、在开计划前抛出）协调器的收尾无副作用。
		s.barCompleted = false;
		const auto interval = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double, std::milli>(s.intervalMs));
		if (s.owner->RenderExternalFrame(context, client, interval, &s.frame) != Pipeline::FrameResult::Continue)
		{
			s.barCompleted = true;
			// 未成批：推进需求保留到真正开批次（与原先预标 redraw 未被改写时相同，下一轮重试）。
			layer.advanceRequested = true;
			return false;
		}
		if (s.captureBatch && (s.frame.hoverTimerStarted || s.frame.hoverDeadlineReached))
		{
			std::scoped_lock lock(probe->mutex);
			probe->hoverTimerStarts += s.frame.hoverTimerStarted;
			probe->hoverDeadlineWakes += s.frame.hoverDeadlineReached;
		}
		s.zoom = s.frame.uiScale;
		Inkeys::UI::UI3::ScopedThemeStyle batchStyle(s.frame.style);
		s.hits = s.owner->PendingExternalFrameHits();
		// 准入可能晚于 Prepare。用本批实际读取的主栏快照再核对，之后才生成翻页候选。
		// 开启已在 Prepare 确认。这里仅淘汰旧意图，不能把取帧后的确认用到旧帧上。
		if (s.MenuSuperseded()) s.DismissMenu();
		s.candidateMenu = s.pages.State().menu;
		s.pageRevision = s.pages.Revision();
		layer.withdrawingHit |= (s.acceptedPanels & ~s.frame.panelMask) != 0
			|| (s.acceptedMenu && s.acceptedMenu != s.candidateMenu);
		const RECT body = s.frame.body;
		const auto layout = Bar::ResolveWhiteboardControlsLayout(s.client, {body.right-body.left, body.bottom-body.top},
			s.frame.sizeMode, s.dpi, s.zoom);
		s.frame.translation = {layout.mainBar.left-body.left, layout.mainBar.top-body.top};
		OffsetRect(&s.frame.bounds, s.frame.translation.x, s.frame.translation.y);
		// 控件局部状态未变时，宿主的平移也会移动像素。旧内容必须按上次受理位置清除。
		if (!s.frame.damage.full && !IsRectEmpty(&s.frame.previousTile) &&
			(s.frame.translation.x != s.frame.previousTranslation.x || s.frame.translation.y != s.frame.previousTranslation.y))
		{
			RECT moved{};
			UnionRect(&moved, &s.frame.previousContent, &s.frame.content);
			OffsetRect(&moved, -s.frame.bounds.left, -s.frame.bounds.top);
			UnionRect(&s.frame.damage.local, &s.frame.damage.local, &moved);
		}
		// 极窄窗口中本体可完全越出客户区，保留非空包络，目标窗口负责裁剪。
		s.showRight = layout.showRightPager;
		layer.tiles.resize(s.showRight ? 3 : 2);
		layer.tiles[0].bounds = s.frame.bounds;
		layer.tiles[0].mainBarHitVersion = s.hits ? s.hits->version : 0;
		IntersectRect(&layer.tiles[0].mainBarBody, &layout.mainBar, &client);
		for (unsigned side = 0; side < 2; ++side)
		{
			if (side && !s.showRight && !s.frame.settleAnimations) break;
			const RECT bounds = s.pages.Prepare(side, side ? layout.rightPager : layout.leftPager,
				static_cast<float>(s.zoom), s.frame.sizeMode, s.time, s.clientOrigin, s.frame.settleAnimations);
			if (!side || s.showRight) layer.tiles[side+1].bounds = bounds;
		}
		// 三块的末帧各自取自己管线的锁存（Q-D3 A）：主栏块取主栏管线结果，翻页块由本块计划给出。
		// 块已提交的框：本批无光栅时沿用，避免调试开启时只为换框多光栅一次。
		std::array<RECT, 3> committedFrames{};
		if (s.target)
		{
			const auto& committed = s.target->upperLayers.Committed(Layers::LayerKind::Controls).tiles;
			for (size_t index = 0; index < committed.size() && index < committedFrames.size(); ++index)
				committedFrames[index] = committed[index].debug.damage;
		}
		for (size_t index = 0; index < layer.tiles.size(); ++index)
		{
			auto& tile = layer.tiles[index];
			tile.visible = true;
			// 翻页内容随加载与按压动画变化：不够才扩，休眠贴合。
			tile.capacityPolicy = Layers::CapacityPolicy::Dynamic;
			// 三块各自判断：主栏取宿主解析的损伤；翻页取本块管线计划（定格帧整块，其余由管线分类，不再自写整块规则）。
			Inkeys::UI::UI3::SurfaceDamage damage = s.frame.damage;
			bool final = s.frame.finalFrame;
			if (index)
				damage = s.pages.Plan(static_cast<unsigned>(index - 1), s.frame.settleAnimations, s.debug, &final);
			const RECT extent{0,0,tile.bounds.right-tile.bounds.left,tile.bounds.bottom-tile.bounds.top};
			tile.partial = !damage.full;
			tile.damage = tile.partial ? Inkeys::UI::UI3::IntersectDirtyRect(damage.local, extent) : extent;
			tile.redraw = !tile.partial || !IsRectEmpty(&tile.damage);
			// 框由 Draw3 按实际重画范围画，这里只报告本批损伤；没有新损伤的块沿用已提交的框，末帧把它重涂为绿框。
			tile.debug = {tile.redraw ? tile.damage : Inkeys::UI::UI3::IntersectDirtyRect(committedFrames[index], extent),
				final, s.debug};
		}
		// 只取宿主局部包络的尺寸。静止时独立保留容量，不改变块位置、损伤和动画状态。
		auto& bar = layer.tiles[0];
		bar.capacityPolicy = Layers::CapacityPolicy::Viewport;
		bar.capacityReserve = {s.frame.reserve.right-s.frame.reserve.left, s.frame.reserve.bottom-s.frame.reserve.top};
		bar.capacityAnimating = s.frame.animating;
		s.barCapacity.Apply(bar, resized || (s.hits && s.hits->layoutGeneration != s.barLayout),
			s.dpi != s.committedDpi || s.zoom != s.committedZoom);
		if (probe)
		{
			std::scoped_lock lock(probe->mutex);
			probe->barDamageRevision = s.frame.damage.revision;
			// 小 DPI 下绘图面板可能达不到回收门槛。只在指定测试批次模拟已有大纹理，仍走真实光栅和提交。
			if (probe->primeBarCapacity.exchange(false))
			{
				bar.capacityFloor.cx = (std::max)(bar.capacityFloor.cx, 1024L);
				bar.capacityFloor.cy = (std::max)(bar.capacityFloor.cy, 1024L);
			}
		}
		if (s.candidateMenu && (s.MenuSuperseded() || BarUISetClass::HasExternalMenu(s.frame.panelMask)))
		{
			// 生成翻页候选期间主栏再次打开，拒收整批并沿原通道重试。
			s.DismissMenu();
			Discard();
			layer.advanceRequested = true;
			return false;
		}
		return true;
	}

	HRESULT WhiteboardControlsHost::Paint(std::size_t index, ID2D1DeviceContext* dc, std::uint64_t generation)
	{
		auto& s = *state_;
		if (index == 0) return s.frame.paint ? s.frame.paint(dc,generation) : E_UNEXPECTED;
		Inkeys::UI::UI3::ScopedThemeStyle batchStyle(s.frame.style);
		return s.pages.Draw(static_cast<unsigned>(index-1),dc,generation,s.time,s.frame.settleAnimations);
	}

	void WhiteboardControlsHost::DrawEnded(std::size_t index, HRESULT hr)
	{
		if (FAILED(hr) && !state_->rasterFailureLogged)
		{
			state_->rasterFailureLogged = true;
			const auto text = Bar::FormatWhiteboardBarFault("Whiteboard controls raster", static_cast<std::uint32_t>(hr));
			DiagnosticOutput::Text(DiagnosticOutput::OutWarn, text.data());
		}
		if (index == 0)
		{
			// 主栏块按光栅确认：成功受理、失败拒收；S_FALSE（本批判定无需光栅）立即按空批次收尾，推进登记表与休眠。
			// 没有打开的计划（就地重画、重复回调）时协调器不产生副作用。
			if (hr != S_FALSE && SUCCEEDED(hr) && state_->frame.observeLabel)
			{
				state_->appearanceLabels = std::move(state_->pendingLabels);
				state_->hintPainted = state_->frame.paintedHoverHint;
			}
			if (hr == S_FALSE) state_->owner->CompleteExternalFrame(S_OK, false, false);
			else state_->owner->CompleteExternalFrame(hr, false);
			state_->barCompleted = true;
		}
		else
		{
			auto& s = *state_;
			const unsigned side = static_cast<unsigned>(index - 1);
			s.pages.DrawEnded(side, hr);
		}
	}

	void WhiteboardControlsHost::Accept(Layers::PresentationLayer& layer)
	{
		auto& s = *state_;
		s.staged = false;
		s.acceptedLayer = layer.committedRevision;
		layer.clock.active = false;
		if (s.frozen)
		{
			// T0 后的空批次仅撤下可路由的像素版本。T5b 负责退休实例表，回滚也要等新批次。
			s.accepted = 0;
			return;
		}
		if (layer.tiles.empty())
		{
			Withdraw();
			s.acceptedLayer = layer.committedRevision;
			return;
		}
		if (s.hits)
		{
			s.accepted = s.hits->version;
			s.barLayout = s.hits->layoutGeneration;
			s.acceptedPanels = s.frame.panelMask;
			s.acceptedMenu = s.candidateMenu;
			s.acceptedRight = s.showRight;
			s.committedBody = {s.frame.body.right-s.frame.body.left,s.frame.body.bottom-s.frame.body.top};
			s.owner->AcceptExternalHits(std::move(s.hits), s.frame.translation, s.clientOrigin, s.dpi);
		}
		s.frame.paint = {};
		s.pages.Accept(0);
		if (s.showRight) s.pages.Accept(1);
		else s.pages.Withdraw(1);
		// 翻页动作绑定屏幕这一批的页身份，准备中的下一页不能接管旧按钮。
		s.acceptedPageGeneration = s.pages.State().generation;
		s.acceptedPage = s.pages.State().currentPage;
		s.committedOrigin = s.clientOrigin;
		s.committedTranslation = s.frame.translation;
		s.committedBarBounds = s.frame.content;
		s.committedTile = s.frame.bounds;
		s.committedClient = s.client;
		s.committedDpi = s.dpi;
		s.committedZoom = s.zoom;
		// 只发布已受理批次的光照：拒收或取消的候选不会被翻页与编辑器读到。
		s.PublishLighting();
		s.suspended = false;
		s.rasterFailureLogged = false;
		if (s.target) s.ObserveRouteFault(s.hitSnapshotLog, !s.Visible(), "hit-snapshot-missing");
		// 撤下时只保留这份拒收范围；实例自身的命中表由 T5b 清空。
		s.lastHit = [bar = s.owner->ExternalNavigationHit(), left = s.pages.NavigationHit(0),
			right = s.pages.NavigationHit(1), origin = s.committedOrigin](POINT p) {
			const POINT screen{p.x + origin.x, p.y + origin.y};
			return (bar && bar(p)) || (left && left(screen)) || (right && right(screen));
		};
		Bar::HostedBarWake barWake;
		const auto barDue = s.owner->ExternalNextDue(&barWake);
		auto businessDue = barDue == Clock::time_point::min() ? barDue : barWake.businessDeadline;
		bool continuous = barWake.continuous;
		const auto collectPageWake = [&](unsigned side) {
			continuous |= s.pages.NextDue(side, s.time, s.frame.settleAnimations) == s.time;
			businessDue = (std::min)(businessDue, s.pages.BusinessDeadline(side));
		};
		collectPageWake(0);
		if (s.showRight) collectPageWake(1);
		s.settleAnimations = false;

		const double acceptedMs = GetQpcTimeMilliseconds();
		const auto previous = s.barCapacity.accepted;
		s.barCapacity.Accept(layer.tiles.front(), acceptedMs);
		const auto& barTile = layer.tiles.front();
		const auto capacity = barTile.capacity;
		const bool grew = capacity.cx > previous.cx || capacity.cy > previous.cy;
		if (s.target && s.target->upperLayers.whiteboardPacing.enabled)
		{
			++s.schedule.accepted;
			s.schedule.growths += previous.cx > 0 && grew;
		}
		// 以受理为准，避免同批多次解析和拒收重试被误判为反复扩容。
		if (previous.cx != capacity.cx || previous.cy != capacity.cy)
		{
			const char* event = !previous.cx ? "initial" : grew ? "grow" : "shrink";
			DiagnosticOutput::Line(DiagnosticOutput::OutInfo)
				<< "[WhiteboardBarCapacity] event=" << event << " revision=" << s.acceptedLayer
				<< " hit=" << barTile.mainBarHitVersion << " panelMask=" << s.frame.panelMask
				<< " old=" << previous.cx << 'x' << previous.cy << " new=" << capacity.cx << 'x' << capacity.cy
				<< " required=" << s.barCapacity.required.cx << 'x' << s.barCapacity.required.cy
				<< " content=" << s.frame.content.left << ',' << s.frame.content.top << ',' << s.frame.content.right << ',' << s.frame.content.bottom
				<< " reserve=" << barTile.capacityReserve.cx << 'x' << barTile.capacityReserve.cy
				<< " floor=" << barTile.capacityFloor.cx << 'x' << barTile.capacityFloor.cy
				<< " animating=" << barTile.capacityAnimating << " final=" << s.frame.finalFrame
				<< " origin=" << barTile.bounds.left << ',' << barTile.bounds.top
				<< " translation=" << s.frame.translation.x << ',' << s.frame.translation.y
				<< " zoom=" << s.zoom << " dpi=" << s.dpi << std::endl;
		}
		s.UpdateInterval();
		if (!continuous) s.animationDueMs = NoControlsDeadline;
		else
		{
			if (s.animationDueMs == NoControlsDeadline)
				s.animationDueMs = s.nowMs + s.intervalMs;
			// 只取下一拍，越过受理时已经错过的期限，避免迟到后补交旧帧。
			if (s.animationDueMs <= acceptedMs)
			{
				const double skipped = std::floor((acceptedMs - s.animationDueMs) / s.intervalMs) + 1;
				s.animationDueMs += skipped * s.intervalMs;
				if (s.animationDueMs <= acceptedMs) s.animationDueMs += s.intervalMs;
			}
		}
		s.businessDueMs = NoControlsDeadline;
		if (businessDue != Clock::time_point::max())
			s.businessDueMs = businessDue <= s.time ? s.nowMs :
				s.nowMs + std::chrono::duration<double, std::milli>(businessDue - s.time).count();
		layer.clock.nextDue = (std::min)(s.animationDueMs, s.businessDueMs);
		layer.clock.active = layer.clock.nextDue != NoControlsDeadline;
	}

	void WhiteboardControlsHost::RequestDrawPanel(bool open)
	{
		if (state_->input) state_->input->RequestDrawPanel(open);
	}
	std::uint32_t WhiteboardControlsHost::PublishedPanelMask() const { return state_->owner->ExternalPanelMask(); }
	std::uint64_t WhiteboardControlsHost::AcceptedHitVersion() const { return state_->accepted; }
	std::uint64_t WhiteboardControlsHost::AcceptedLayerRevision() const { return state_->acceptedLayer; }

	std::uint64_t WhiteboardControlsHost::VisibleHitVersion(const Layers::CommittedLayer& displayed) const
	{
		if (displayed.tiles.empty() || !displayed.tiles.front().visible) return 0;
		return displayed.tiles.front().mainBarHitVersion == state_->accepted ? state_->accepted : 0;
	}

	void WhiteboardControlsHost::SetThemeAction(std::function<void(std::uint32_t,int,std::uint64_t,int)> theme)
	{
		state_->callbacks.changeTheme = std::move(theme);
	}

	void WhiteboardControlsHost::SetHapticClickPublisher(std::function<bool(const std::shared_ptr<Haptics::ClickSource>&)> publish)
	{
		state_->publishClick = std::move(publish);
	}

	bool WhiteboardControlsHost::MenuVisible() const { return state_->menuRequest != 0 || state_->pages.State().menu != 0; }

	void WhiteboardControlsHost::DismissPageMenu()
	{
		state_->DismissMenu();
	}

	void WhiteboardControlsHost::SetPageActionsForTest(std::function<void()> previous, std::function<void()> next)
	{
		state_->callbacks.previousPage = std::move(previous);
		state_->callbacks.nextPage = std::move(next);
	}

	unsigned WhiteboardControlsHost::TestSliderState() const
	{
		return state_->owner->TestExternalSliderState();
	}

	bool WhiteboardControlsHost::TestBarPoint(unsigned id, POINT& client) const
	{
		return state_->owner->TestExternalButtonPoint(id, client);
	}

	void WhiteboardControlsHost::RunPluginActions()
	{
		namespace Plugin = Inkeys::Plugin;
		auto& center = Plugin::GlobalUiCenter();
		if (!center.Active()) return;
		auto& s = *state_;
		const bool open = !s.frozen && s.InputReady(); // 首帧就绪前、旧输入注销期间都不执行
		if (open != s.pluginOwner)
		{
			s.pluginOwner = open;
			if (open) center.OpenOwner(Plugin::UiActionOwner::WhiteboardPager, s.wake);
			else s.ClosePluginOwner();
		}
		if (!open) return;
		(void)center.Expire(Plugin::UiActionOwner::WhiteboardPager, Clock::now());
		const bool usable = Bar::PluginUiUsable(true);
		// 用户正按着主栏或翻页时留在队列里，等松手或到期。一轮只执行一个；上一次翻页还没完成时也等，
		// 翻页请求是一个标志，连着置两次只会翻一页。完成后由工作区线程唤醒（WakeOwner）。
		const bool held = std::any_of(s.presses.begin(), s.presses.end(), [](const auto& press) { return press.has_value(); })
			|| (usable && WhiteboardPageTurnPending());
		if (auto action = held ? std::nullopt : center.Take(Plugin::UiActionOwner::WhiteboardPager))
		{
			using Result = Plugin::UiActionResult;
			const auto set = s.pages.PluginElements(usable);
			const auto found = std::find_if(set.elements.begin(), set.elements.end(), [&](const auto& element) { return element.id == action->element; });
			auto result = Result::NotFound;
			if (found != set.elements.end())
			{
				if (action->kind != Plugin::UiActionKind::Click) result = Result::NotSupported;
				else if (!(found->flags & Plugin::UiElementEnabled)) result = Result::Unavailable;
				else
				{
					if (s.MenuSuperseded()) s.DismissMenu();
					result = s.pages.InvokePlugin(action->element, s.callbacks) ? Result::Ok : Result::Unavailable;
					s.wake();
				}
			}
			Plugin::CompleteUiAction(*action, result);
			center.WakeOwner(Plugin::UiActionOwner::WhiteboardPager);
		}
		// 绘制线程每轮都会来，只在翻页状态有变化时重新列出。
		const std::pair published{ s.pages.Revision(), usable };
		if (s.pluginPublished == published) return;
		s.pluginPublished = published;
		(void)center.PublishWhiteboardPager(s.pages.PluginElements(usable));
	}

	void WhiteboardControlsHost::InvokePage(unsigned side, std::uint32_t button)
	{
		if (state_->frozen) return;
		if (state_->MenuSuperseded()) state_->DismissMenu();
		state_->pages.Invoke(side,button,state_->callbacks);
		state_->wake();
	}
}

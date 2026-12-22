module;
#include "../../../IdtMain.h"
#include <d2d1_1helper.h>
#include "../../../IdtState.h"
#include <algorithm>
#include <cmath>
#include <mutex>

// 主栏收纳凸起：外形并入主栏轮廓（UiShapeClass::topTab），本文件只负责箭头、命中与点击。
module Inkeys.UI.Bar;
import :Main;
import :Theme;

using namespace Inkeys::UI::UI3;
using namespace Inkeys::UI::Bar;

void BarStowTab::Initialize()
{
	if (initialized_) return;
	auto& b = button_;
	b.hide = false; b.size = ButtonSizeEnum::oneOne; b.preset = BarButtonPresetEnum::None;
	b.button.Initialization(0, 0, 0, 0, 0, 0, ButtonFrameThicknessDip,
		GetThemeColor(ThemeColorEnum::PressedFill), GetThemeColor(ThemeColorEnum::SurfaceFrame));
	b.button.enable.Initialization(true); b.button.pct.SetDirect(0);
	// 凸起自身的边框就是主栏轮廓，按钮底板不再画边框，也不受光。
	b.button.framePct.emplace(0); b.button.frameLightPct.emplace(0);
	b.name.Initialization(0, 0, 0, 0, L"", 13, GetThemeColor(ThemeColorEnum::TextPrimary));
	b.name.enable.Initialization(false);
	b.icon.Initialization(0, 0, GetThemeColor(ThemeColorEnum::IconPrimary), std::nullopt);
	b.icon.enable.Initialization(true); b.icon.pct.SetDirect(0);
	b.icon.InitializationFromResource(L"UI", L"barStowChevron");
	initialized_ = true;
}

bool BarStowTab::Advance(BarUISetClass& owner, UiShapeClass& body, const BarStowTabGeometry& geometry,
	const Frame& frame)
{
	Initialize();
	auto& tab = body.topTab;
	const UiTopTab before = tab;
	tab = {};
	if (geometry.valid)
	{
		tab.center = geometry.centerDip - body.inhX;
		tab.width = geometry.widthDip;
		tab.height = geometry.heightDip;
		tab.capRadius = geometry.capRadiusDip;
		tab.footRadius = geometry.footRadiusDip;
	}
	geometry_ = geometry;
	zoom_ = frame.zoom; growth_ = geometry.valid ? geometry.growth : 0.0;
	stowed_ = frame.stowed;
	// 生长过半才接受点击；收纳时凸起是唯一入口，始终可点。
	interactive_ = geometry.valid && (frame.stowed || (frame.available && geometry.growth > 0.5));
	blocksBar_ = frame.blocksBar;
	clipBottomDip_ = frame.clipBottomDip;
	bool changed = before.center != tab.center || before.width != tab.width || before.height != tab.height;

	auto& b = button_;
	struct HoverOps
	{
		BarButtonClass& button;
		void Enter(int) const { StartButtonHoverVisual(button); }
		void Leave(int) const { StopButtonHoverVisual(button, false); }
	};
	if (hoverVisual_.Reconcile(hovered_.load(), HoverOps{ b })) changed = true;
	b.state->state = WidgetState::None;
	SetButtonPressedVisual(b, pressed_ == 0);
	RetargetButtonInteractionVisual(owner.barStyle.darkStyle, b, geometry.valid, true, false, ButtonHoverTransitionDuration,
		std::nullopt, true, std::nullopt, GetThemeColor(ThemeColorEnum::SurfaceFrame));
	// 底板落在凸起可见部分内；收起后沉到收起线以下的那段不参与居中。
	const double inset = 2.0 * frame.unit;
	const double visible = BarStowTabHeightDip * frame.unit
		+ (BarStowTabVisibleDip - BarStowTabHeightDip) * frame.unit * frame.stow;
	const double height = (std::max)(0.0, (std::min)(geometry.heightDip, visible) - inset * 2.0);
	const double width = (std::max)(0.0, geometry.widthDip - inset * 2.0);
	const double left = geometry.centerDip - width / 2.0, top = geometry.topDip + inset;
	b.button.x.SetDirect(left); b.button.y.SetDirect(top); b.button.w.SetDirect(width); b.button.h.SetDirect(height);
	b.button.UpInh(UiInheritClass(left, top));
	const double radius = (std::max)(0.0, geometry.capRadiusDip - inset);
	b.button.rw->SetDirect((std::min)(radius, height / 2.0)); b.button.rh->SetDirect((std::min)(radius, height / 2.0));
	const double icon = BarStowTabIconDip * frame.unit;
	b.icon.x.SetDirect(0); b.icon.y.SetDirect(0);
	b.icon.w.SetDirect(icon); b.icon.h.SetDirect(icon);
	b.icon.angle.SetDirect(180.0 * frame.stow);
	ButtonAnimationContext context;
	context.dtSeconds = frame.dtSeconds; context.speedRate = frame.speedRate;
	context.animationEnabled = frame.animationEnabled;
	context.visible = geometry.valid; context.hoverAllowed = geometry.valid;
	const auto advanced = AdvanceButtonVisual(b, context);
	// 箭头随凸起一起显现，不另起时间线。
	b.icon.contentPct = (std::clamp)((geometry.growth - 0.35) / 0.65, 0.0, 1.0);
	return changed || advanced.changed || advanced.active;
}

void BarStowTab::Draw(UIRendering& renderer, ID2D1DeviceContext* context)
{
	if (!initialized_ || !geometry_.valid) return;
	if (deviceGeneration_ != renderer.GetDeviceGeneration())
	{
		button_.icon.ResetCache(); deviceGeneration_ = renderer.GetDeviceGeneration();
	}
	DrawButtonVisual(renderer, context, button_, UiInheritClass(button_.button.inhX, button_.button.inhY));
}

void BarStowTab::PrepareVisuals()
{
	if (!initialized_ || !geometry_.valid) return;
	(void)PrepareButtonVisualInheritance(button_, UiInheritClass(button_.button.inhX, button_.button.inhY));
}

void BarStowTab::RegisterVisuals(VisualDirtyRegistry& registry, VisualGroupId group, VisualSamplerContext context)
{
	Initialize();
	(void)registry.Add(group, [this, inner = MakeButtonVisualSampler(button_, std::move(context))](VisualSample& out)
		{
			if (geometry_.valid) inner(out);
		}, "main.stow-tab");
}

BarStowHit BarStowTab::CandidateHit() const noexcept
{
	BarStowHit hit;
	hit.blocksBar = blocksBar_;
	hit.stowed = stowed_;
	if (!interactive_) return hit;
	const double half = geometry_.widthDip / 2.0;
	double bottom = geometry_.topDip + geometry_.heightDip + geometry_.hitExtensionDip;
	// 按住后指针已被捕获，窗口裁剪不再起作用：滑到收起线以下抬起不算点中。
	if (clipBottomDip_) bottom = (std::max)(geometry_.topDip, (std::min)(bottom, *clipBottomDip_));
	hit.tab.boundsDip = D2D1::RectF(static_cast<FLOAT>(geometry_.centerDip - half), static_cast<FLOAT>(geometry_.topDip),
		static_cast<FLOAT>(geometry_.centerDip + half), static_cast<FLOAT>(bottom));
	hit.tab.visible = hit.tab.enabled = true;
	return hit;
}

bool BarStowTab::ResetPointerFeedback()
{
	const bool changed = hovered_ >= 0 || pressed_ >= 0;
	hovered_ = -1; pressed_ = -1;
	return changed;
}

bool BarStowTab::Pointer(BarUISetClass& owner, const ExMessage& body, bool cancelled, bool contactPointer)
{
	if (cancelled)
	{
		const bool owned = ResetPointerFeedback();
		if (owned) owner.UpdateRendering(false);
		return owned;
	}
	const auto presented = owner.PresentedStowHit();
	const double zoom = (std::max)(0.000001, owner.BottomDockPresentedSnapshot().zoom);
	const bool inside = HitTestButton(presented.tab, body.x / zoom, body.y / zoom);
	// 收展期间主栏其余部分不接受输入，被截断或移动中的按钮不能被误点。
	const bool consume = inside || presented.blocksBar;
	const int hit = inside ? 0 : -1;
	if (body.message == WM_MOUSEMOVE)
	{
		if (hovered_ != hit && !(contactPointer && pressed_ < 0))
		{
			hovered_ = hit;
			owner.UpdateRendering(false);
		}
		return consume || pressed_ >= 0;
	}
	if (body.message == WM_LBUTTONDOWN || body.message == WM_LBUTTONDBLCLK)
	{
		pressed_ = hit;
		if (inside) owner.UpdateRendering(false);
		return consume;
	}
	if (body.message == WM_LBUTTONUP)
	{
		const bool pressed = pressed_ == 0;
		pressed_ = -1;
		if (contactPointer) hovered_ = -1;
		if (pressed && inside)
		{
			NotifyActivation();
			if (owner.TryBeginToggle(BarToggleChannel::Stow)) owner.ToggleStow();
		}
		if (pressed || contactPointer) owner.UpdateRendering(false);
		return consume || pressed;
	}
	return consume;
}

BarStowHit BarUISetClass::PresentedStowHit() const
{
	std::lock_guard lock(presentedButtonHitsMutex_);
	const auto& hosted = workerInputFrame_.hits ? workerInputFrame_.hits : presentedExternalHits_;
	BarStowHit hit = hosted ? hosted->stow : presentedInstanceHits_.stow;
	// 点击已改变目标、画面尚未跟上时同样拦住主栏输入。
	hit.blocksBar = hit.blocksBar || barState.stowed || hit.stowed != barState.stowed;
	return hit;
}

void BarUISetClass::ToggleStow()
{
	const bool next = !barState.stowed;
	if (next) CollapseAuxiliaryPanels(true);
	barState.stowed = next;
}

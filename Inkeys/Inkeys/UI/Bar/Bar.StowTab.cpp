module;
#include "../../../IdtMain.h"
#include <d2d1_1helper.h>
#include "../../../IdtState.h"
#include "../../../IdtConfiguration.h"
#include <algorithm>
#include <cmath>
#include <mutex>
#include <utility>

// 主栏收纳凸起：外形并入主栏轮廓（UiShapeClass::topTab），本文件只负责箭头、命中与点击。
module Inkeys.UI.Bar;
import :Main;
import :Theme;
import Inkeys.UI.Bar.AutoCollapse;
import Inkeys.Other.Config;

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
		tab.footLift = geometry.footLiftDip;
		tab.dome = frame.stow > 0.0;
	}
	geometry_ = geometry;
	hitRadius_ = (std::max)(0.0, geometry.capRadiusDip - BarStowTabButtonInsetDip * frame.unit * (1.0 - frame.stow));
	zoom_ = frame.zoom; growth_ = geometry.valid ? geometry.growth : 0.0;
	stowed_ = frame.stowed;
	// 生长过半才接受点击；收纳时凸起是唯一入口，始终可点。
	interactive_ = geometry.valid && (frame.stowed || (frame.available && geometry.growth > 0.5));
	blocksBar_ = frame.blocksBar;
	clipBottomDip_ = frame.clipBottomDip;
	bool changed = before.center != tab.center || before.width != tab.width || before.height != tab.height
		|| before.capRadius != tab.capRadius || before.footLift != tab.footLift || before.dome != tab.dome;

	auto& b = button_;
	struct HoverOps
	{
		BarButtonClass& button;
		bool pressed;
		void Enter(int) const { StartButtonHoverVisual(button); }
		// 按下时与主栏按钮一样立即结束悬停并保留当前透明度，由按压态接续，两套动画不争用同一底板。
		void Leave(int) const { StopButtonHoverVisual(button, pressed, pressed); }
	};
	// 按住滑出可点范围后不再显示按下，滑回时恢复。
	const bool pressed = pressed_ == 0 && hovered_ == 0;
	if (hoverVisual_.Reconcile(pressed_ >= 0 ? -1 : hovered_.load(), HoverOps{ b, pressed })) changed = true;
	b.state->state = WidgetState::None;
	SetButtonPressedVisual(b, pressed);
	RetargetButtonInteractionVisual(owner.barStyle.darkStyle, b, geometry.valid, true, false, ButtonHoverTransitionDuration,
		std::nullopt, true, std::nullopt, GetThemeColor(ThemeColorEnum::SurfaceFrame));
	// 底板覆盖实际可点的范围：上、左、右让出凸起轮廓，展开时下沿到扩展区底边；
	// 收起后底板与凸起同心，圆心在收起线上，下半圆由窗口底边截掉。
	const double inset = BarStowTabButtonInsetDip * frame.unit;
	const double radius = (std::max)(0.0, geometry.capRadiusDip - inset);
	const double expanded = (std::min)(geometry.heightDip, BarStowTabHeightDip * frame.unit) + geometry.hitExtensionDip - inset;
	const double height = (std::max)(0.0, std::lerp(expanded, radius * 2.0, frame.stow));
	const double width = (std::max)(0.0, geometry.widthDip - inset * 2.0);
	const double left = geometry.centerDip - width / 2.0, top = geometry.topDip + inset;
	b.button.x.SetDirect(left); b.button.y.SetDirect(top); b.button.w.SetDirect(width); b.button.h.SetDirect(height);
	b.button.UpInh(UiInheritClass(left, top));
	b.button.rw->SetDirect((std::min)(radius, height / 2.0)); b.button.rh->SetDirect((std::min)(radius, height / 2.0));
	const double icon = BarStowTabIconDip * frame.unit;
	// 展开时在底板正中；收起后底板中心就是收起线，箭头升到半圆的视觉中心。
	b.icon.x.SetDirect(0); b.icon.y.SetDirect(-BarStowTabStowedIconRiseDip * frame.unit * frame.stow);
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
	hit.clipBottomDip = clipBottomDip_;
	if (!interactive_) return hit;
	const double half = geometry_.widthDip / 2.0;
	// 半圆按完整圆角矩形判定，收起线以下由 clipBottomDip 截掉；高度须容得下两端圆角。
	const double bottom = geometry_.topDip + (std::max)(geometry_.heightDip + geometry_.hitExtensionDip, hitRadius_ * 2.0);
	hit.tab.boundsDip = D2D1::RectF(static_cast<FLOAT>(geometry_.centerDip - half), static_cast<FLOAT>(geometry_.topDip),
		static_cast<FLOAT>(geometry_.centerDip + half), static_cast<FLOAT>(bottom));
	// 可点范围与底板同为圆角矩形。
	hit.tab.radiusX = hit.tab.radiusY = hitRadius_;
	hit.tab.visible = hit.tab.enabled = true;
	return hit;
}

bool BarStowTab::ResetPointerFeedback()
{
	const bool changed = hovered_ >= 0 || pressed_ >= 0;
	hovered_ = -1; pressed_ = -1;
	return changed;
}

bool BarStowTab::Pointer(BarUISetClass& owner, const ExMessage& body, bool cancelled, bool contactPointer,
	bool suppressHover, bool* accepted)
{
	if (accepted) *accepted = false;
	if (cancelled)
	{
		confirming_ = false;
		const bool owned = ResetPointerFeedback();
		if (owned) owner.UpdateRendering(false);
		return owned;
	}
	const auto presented = owner.PresentedStowHit();
	const double zoom = (std::max)(0.000001, owner.BottomDockPresentedSnapshot().zoom);
	// 关闭功能后旧画面仍留有凸起命中，不能再提交收起。
	const bool inside = Inkeys::config.UI.Bar.Stow.Enable && HitTestStowTab(presented, body.x / zoom, body.y / zoom);
	// 收展期间主栏其余部分不接受输入，被截断或移动中的按钮不能被误点。
	const bool consume = inside || presented.blocksBar;
	const int hit = inside ? 0 : -1;
	if (body.message == WM_MOUSEMOVE)
	{
		// 点击后凸起会移到静止的光标下，系统随之补发移动消息；屏幕坐标没变不算重新进入。
		const int target = suppressHover && pressed_ < 0 ? -1 : hit;
		if (hovered_ != target && !(contactPointer && pressed_ < 0))
		{
			hovered_ = target;
			owner.UpdateRendering(false);
		}
		return consume || pressed_ >= 0;
	}
	if (body.message == WM_LBUTTONDOWN || body.message == WM_LBUTTONDBLCLK)
	{
		if (consume && automation.ConfirmByPress(GetTickCount64()))
		{
			confirming_ = true;
			pressed_ = -1;
			return true;
		}
		confirming_ = false;
		pressed_ = hovered_ = hit;
		if (inside) owner.UpdateRendering(false);
		return consume;
	}
	if (body.message == WM_LBUTTONUP)
	{
		const bool pressed = pressed_ == 0;
		// 占用同一合并窗口，与普通切换一样从抬起计时：双击的第二下不能把刚展开的主栏收回去。
		if (std::exchange(confirming_, false)) owner.RestartToggle(BarToggleChannel::Stow);
		// 抬起后不立即重播悬停，等下一次移动。
		pressed_ = hovered_ = -1;
		if (pressed && inside)
		{
			NotifyActivation();
			if (accepted) *accepted = true;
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

void BarUISetClass::ToggleStow(bool byHover)
{
	const bool next = !barState.stowed;
	if (next) CollapseAuxiliaryPanels(true);
	barState.stowed = next;
	stowTab.automation.Toggled(next, byHover, GetTickCount64());
}

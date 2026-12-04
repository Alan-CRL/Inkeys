module;
#include "../../../IdtMain.h"
#include <d2d1_1helper.h>
#include "../../../IdtState.h"
#include "../../../IdtI18n.h"
#include "../../../IdtI18nKeys.g.h"
#include "../../Drawing/Draw3/Draw3.Product.h"
#include "../../Drawing/Draw3/Assets/EraserGripVisual.h"
#include "../../Drawing/Draw3/Draw3.EraserCursor.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

module Inkeys.UI.Bar;
import :Main;
import :Theme;
import Inkeys.UI.Bar.EraserAttributeLayout;
import Inkeys.UI.Bar.PanelLayoutModel;
import Inkeys.UI.Setting;

using namespace Inkeys::UI::UI3;

using namespace Inkeys::UI::Bar;
using namespace Inkeys::Drawing::Draw3::SpeedEraser;
extern const double BarUiDividerRadius;
extern const double BarUiDividerCursorLightIntensity;
extern const double BarDrawAttributeSurfaceOpacity;
extern const double BarDrawAttributeCompactWidth;

namespace
{
	constexpr double EraserSizeSelectionGapDip=3.0;
	constexpr double EraserSizeSelectionThicknessDip=1.0;
	constexpr double EraserAutomaticArrowSizeDip=18.0;
	struct EraserSideSwitchDurations
	{
		double collapse=0,expand=0;
	};
	EraserSideSwitchDurations ResolveEraserSideSwitchDurations(
		double duration,const UiTimelineClass* parent,double dt,double speed) noexcept
	{
		duration=std::isfinite(duration) && duration>0?duration:0;
		if(parent)
		{
			const double observedProgress=parent->GetProgress();
			const double remaining=parent->GetRemainingDuration();
			const double full=observedProgress<1?remaining/(1-observedProgress):duration;
			double progress=observedProgress;
			// RenderLoop在调用子面板前已推进父时间线一帧；回退该帧后再加入，避免子面板抢跑。
			if(full>0 && std::isfinite(dt) && dt>0 && std::isfinite(speed) && speed>0)
				progress=(std::max)(0.0,progress-dt*speed/full);
			if(full>0 && progress<=0.5)
			{
				// 与绘制属性的0.5关键帧一致：只补父批次尚未走完的前半程，后半程保持完整。
				return {(std::max)(0.0,(0.5-progress)*full),full/2};
			}
		}
		return {duration/2,duration/2};
	}
	D2D1_RECT_F PixelRect(EraserAttributeRect r,double zoom)
	{ return D2D1::RectF(static_cast<float>(r.left*zoom),static_cast<float>(r.top*zoom),static_cast<float>(r.right*zoom),static_cast<float>(r.bottom*zoom)); }
	RECT IntegerRect(EraserAttributeRect r,double zoom,int outset=0)
	{
		if(r.Width()<=0 || r.Height()<=0)return {};
		return {static_cast<LONG>(floor(r.left*zoom))-outset,static_cast<LONG>(floor(r.top*zoom))-outset,
			static_cast<LONG>(ceil(r.right*zoom))+outset,static_cast<LONG>(ceil(r.bottom*zoom))+outset};
	}
	void Place(UiShapeClass& shape,EraserAttributeRect r)
	{
		shape.x.SetDirect(r.left);shape.y.SetDirect(r.top);shape.w.SetDirect(r.Width());shape.h.SetDirect(r.Height());
		shape.UpInh(UiInheritClass(r.left,r.top));
	}
	COLORREF EraserOutlineColor() noexcept
	{ const auto c=static_cast<BYTE>(std::lround(ERASER_GRIP_OUTLINE_CHANNEL*255));return RGB(c,c,c); }

	bool IsSize(int item) noexcept { return item>=1 && item<=3; }
	bool IsPanelButton(int item) noexcept { return item<6 || item==10; }
	int ButtonVisual(int item) noexcept { return item==5?4:IsSize(item)?-1:item; }
	constexpr std::array<int,7> buttonVisuals{0,4,6,7,8,9,10};
	wstring ButtonLabel(int item)
	{
		const auto& t=I18nKey.UI.Bar.EraserAttributes;
		switch(item)
		{
		case 0:return I18n::getWOr(t.ClearCanvasLabel,L"清空");
		case 4:return I18n::getWOr(t.AutomaticLabel,L"自动粗细");
		case 6:return I18n::getWOr(t.LowLabel,L"低");
		case 7:return I18n::getWOr(t.MediumLabel,L"中");
		case 8:return I18n::getWOr(t.HighLabel,L"高");
		case 10:return I18n::getWOr(I18nKey.SettingsUI.Draw.Eraser.PalmEraser.N,L"手掌橡皮");
		default:return {};
		}
	}
}

EraserVisualStyle Inkeys::UI::Bar::ReadEraserVisualStyle(bool dark)
{
	EraserVisualStyle style{GetThemeColor(ThemeColorEnum::Surface),GetThemeColor(ThemeColorEnum::SurfaceFrame),
		GetThemeColor(ThemeColorEnum::Accent),GetThemeColor(ThemeColorEnum::PressedFill),
		GetThemeColor(ThemeColorEnum::TextPrimary),GetThemeSurfaceFrameOpacity(BarMainBarFrameOpacity),dark};
	for(int item:buttonVisuals)style.labels[item]=ButtonLabel(item);
	style.title=I18n::getWOr(I18nKey.UI.Bar.EraserAttributes.SensitivityLabel,L"灵敏度");
	return style;
}

void Inkeys::UI::Bar::SetEraserLayoutOrder(EraserAttributeLayoutInput& input,const PanelLayoutValues& values)
{
	const auto& sizes=values[PanelListId::EraserSizes];
	const auto& actions=values[PanelListId::EraserActions];
	if(sizes.size()==input.sizes.size())
		for(size_t i=0;i<sizes.size();++i)input.sizes[i]=static_cast<size_t>(EraserSizeItem(sizes[i]))-1;
	if(actions.size()==input.actions.size())
		for(size_t i=0;i<actions.size();++i)input.actions[i]=EraserActionItem(actions[i]);
}

void Inkeys::UI::Bar::ConfigureEraserVisuals(EraserVisualParts& parts,const EraserVisualStyle& style)
{
	if(parts.initialized_)return;
	parts.panel_.BindFrame(parts.surface_);parts.menuPanel_.BindFrame(parts.menu_);
	for(auto* shape:{&parts.surface_,&parts.menu_})
	{
		shape->Initialization(0,0,0,0,BarMainBarCornerRadiusDip,BarMainBarCornerRadiusDip,ButtonFrameThicknessDip,
			style.surface,style.frame);
		shape->enable.Initialization(true);shape->pct.SetDirect(BarDrawAttributeSurfaceOpacity);
		shape->framePct.emplace(style.frameOpacity);shape->frameLightPct.emplace(BarMainBarFrameOpacity);
		shape->frameRendering=UiFrameRenderingEnum::PointLight;shape->frameLightColor=UiFrameLightColorEnum::PenWhenDrawing;
	}
	const auto metrics=ResolveButtonVisualMetrics(ButtonVisualLayoutKind::StandardTwoTwo);
	for(int i:buttonVisuals)
	{
		auto& b=parts.buttons_[i];b.hide=false;b.size=ButtonSizeEnum::twoTwo;
		b.button.Initialization(0,0,0,0,ButtonCornerRadiusDip,ButtonCornerRadiusDip,ButtonFrameThicknessDip,
			style.pressedFill,style.frame);
		b.button.enable.Initialization(true);b.button.pct.SetDirect(0);
		b.button.framePct.emplace(0);b.button.frameLightPct.emplace(0);
		b.button.frameRendering=UiFrameRenderingEnum::PointLight;b.button.frameLightColor=UiFrameLightColorEnum::Frame;
		b.button.framePrimaryLightEnabled=false;b.button.frameCursorLightIntensityScale=ButtonCursorLightIntensity;
		const bool large=i==0 || i==4 || i==10;const auto label=style.labels[i];
		b.name.Initialization(0,0,metrics.primarySlotWidthDip,metrics.primarySlotHeightDip,label,metrics.primaryFontSizeDip,
			style.text);
		b.name.enable.Initialization(!label.empty());b.name.pct.SetDirect(1);
		b.icon.Initialization(0,0,style.text,std::nullopt);
		b.icon.enable.Initialization(large || i==9);b.icon.pct.SetDirect(1);
		// 面板图标显式映射：清空画布沿用主栏垃圾桶，自动粗细、手掌橡皮、笔速橡皮设置用专属资源。
		const wchar_t* iconResource=i==0?L"barClean":i==4?L"barAutoEraser":i==10?L"barPalmEraser":i==9?L"barEraserSpeedSetting":nullptr;
		if(iconResource)b.icon.InitializationFromResource(L"UI",iconResource);
		b.icon.SetWH(large?metrics.iconSizeDip:20,large?metrics.iconSizeDip:20);
		b.icon.w.SetDirect(b.icon.w.tar);b.icon.h.SetDirect(b.icon.h.tar);
	}
	for(size_t i=0;i<parts.circles_.size();++i)
	{
		auto& circle=parts.circles_[i];
		circle.Initialization(0,0,1,1,0.5,0.5,1,std::nullopt,EraserOutlineColor());
		circle.enable.Initialization(true);circle.pct.SetDirect(0);circle.framePct.emplace(0);circle.frameLightPct.emplace(0);
		circle.frameRendering=UiFrameRenderingEnum::PointLight;circle.frameLightColor=UiFrameLightColorEnum::Frame;
		circle.frameCursorLightIntensityScale=ButtonCursorLightIntensity;
		auto& ring=parts.circleSelectionRings_[i];
		ring.Initialization(0,0,1,1,0.5,0.5,EraserSizeSelectionThicknessDip,std::nullopt,
			style.accent);
		ring.enable.Initialization(true);ring.pct.SetDirect(0);ring.framePct.emplace(0);ring.frameLightPct.emplace(0);
		ring.frameRendering=UiFrameRenderingEnum::PointLight;ring.frameLightColor=UiFrameLightColorEnum::Frame;
		ring.framePrimaryLightEnabled=false;ring.frameCursorLightIntensityScale=ButtonCursorLightIntensity;
		parts.circleSelection_[i].Initialization(0);parts.circleHover_[i].Initialization(0);parts.circlePress_[i].Initialization(1);
	}
	for(auto& d:parts.dividers_)
	{
		d.Initialization(0,0,1,1,BarUiDividerRadius,BarUiDividerRadius,ButtonFrameThicknessDip,
			style.frame,style.frame);
		d.enable.Initialization(true);d.pct.SetDirect(0.30);d.framePct.emplace(0);d.frameLightPct.emplace(1);
		d.frameRendering=UiFrameRenderingEnum::PointLight;d.framePrimaryLightEnabled=false;d.frameCursorLightIntensityScale=BarUiDividerCursorLightIntensity;
	}
	parts.automaticDivider_.Initialization(0,0,1,1,BarUiDividerRadius,BarUiDividerRadius,ButtonFrameThicknessDip,
		style.frame,style.frame);
	parts.automaticDivider_.enable.Initialization(true);parts.automaticDivider_.pct.SetDirect(0.30);
	parts.automaticDivider_.framePct.emplace(0);parts.automaticDivider_.frameLightPct.emplace(0);
	parts.automaticDivider_.frameRendering=UiFrameRenderingEnum::PointLight;
	parts.automaticDivider_.frameLightColor=UiFrameLightColorEnum::Frame;
	parts.automaticDivider_.framePrimaryLightEnabled=false;
	parts.automaticDivider_.frameCursorLightIntensityScale=BarUiDividerCursorLightIntensity;
	parts.automaticArrow_.Initialization(0,0,style.text,std::nullopt);
	parts.automaticArrow_.InitializationFromResource(L"UI",L"barThicknessAdjust");
	parts.automaticArrow_.SetWH(EraserAutomaticArrowSizeDip,EraserAutomaticArrowSizeDip);
	parts.automaticArrow_.enable.Initialization(true);parts.automaticArrow_.pct.SetDirect(1);
	parts.title_.Initialization(0,0,0,ButtonOneSideDip,L"灵敏度",ButtonTwoTwoLabelFontSizeDip,style.text);
	parts.title_.enable.Initialization(true);parts.title_.pct.SetDirect(1);
	parts.initialized_=true;
}

static void ConfigureSurface(UiShapeClass& surface,EraserAttributeRect rect,double scale,const EraserVisualStyle& style)
{
	Place(surface,rect);surface.rw->SetDirect(BarMainBarCornerRadiusDip*scale);surface.rh->SetDirect(BarMainBarCornerRadiusDip*scale);
	surface.ft->SetDirect(ButtonFrameThicknessDip*scale);
	surface.fill->SetDirect(style.surface);surface.frame->SetDirect(style.frame);
	surface.framePct->SetDirect(style.frameOpacity);
}

void Inkeys::UI::Bar::BeginEraserReorder(EraserVisualMotion& motion)
{
	// 再次排序从当前动画位置接续；面板和灵敏度菜单维持展开。
	motion.reorderStart_=motion.layout_;
	motion.reorderProgress_.SetDirect(0);
	const auto curve=UiCurveEnum::EaseOutBack;
	motion.reorderProgress_.SetTar(1,UiDefaultOperationDur,std::nullopt,false,{curve,curve,0,false});
}
bool Inkeys::UI::Bar::AdvanceEraserMotion(EraserVisualMotion& motion,bool open,bool menuOpen,bool targetBelow,bool targetReversed,
	const UiAnimationAdvanceContextClass& context,const UiTimelineClass* parentTimeline,bool& changed,bool& active)
{
	const double dt=context.dtSeconds,speed=context.speedRate;
	bool switching=targetBelow!=motion.previousBelow_ || targetReversed!=motion.previousReversed_;
	if(!open && !motion.panelMotion_.Visible())motion.reorderProgress_.SetDirect(1);
	const bool beginSideSwitch=switching && !motion.sideSwitchActive_;
	double panelDuration=static_cast<double>(UiDefaultOperationDur);
	if(beginSideSwitch)
	{
		const auto durations=ResolveEraserSideSwitchDurations(UiDefaultOperationDur,parentTimeline,dt,speed);
		panelDuration=durations.collapse;motion.sideSwitchExpandDuration_=durations.expand;
		motion.sideSwitchActive_=true;
	}
	else if(!switching)motion.sideSwitchActive_=false;
	const UiTimelineClass* panelParent=switching?nullptr:parentTimeline;
	changed|=motion.panelMotion_.Retarget(open && !switching,panelDuration,panelParent);
	changed|=motion.menuMotion_.Retarget(menuOpen && !switching,panelDuration,&motion.panelMotion_.Timeline());
	double sideSwitchCarryDt=0;
	if(switching && context.animationEnabled && std::isfinite(dt) && dt>0 && std::isfinite(speed) && speed>0)
	{
		const double collapseSeconds=motion.panelMotion_.Active()?motion.panelMotion_.Timeline().GetRemainingDuration()/speed:0;
		sideSwitchCarryDt=(std::max)(0.0,dt-collapseSeconds);
	}
	changed|=motion.panelMotion_.Advance(context);changed|=motion.menuMotion_.Advance(context);
	// 与绘制属性一致，在一个默认时长的前后半段完成收拢与展开。
	if(switching && !motion.panelMotion_.Visible())
	{
		motion.reorderProgress_.SetDirect(1);
		motion.previousBelow_=targetBelow;motion.previousReversed_=targetReversed;motion.menuSide_=-1;
		motion.sideSwitchActive_=false;
		changed|=motion.panelMotion_.Retarget(open,motion.sideSwitchExpandDuration_);
		changed|=motion.menuMotion_.Retarget(menuOpen,motion.sideSwitchExpandDuration_,&motion.panelMotion_.Timeline());
		if(!context.animationEnabled){changed|=motion.panelMotion_.Advance(context);changed|=motion.menuMotion_.Advance(context);}
		else if(sideSwitchCarryDt>0)
		{
			// 帧步跨过透明中点时把余量交给展开段，避免相较绘制属性慢一帧。
			auto carryContext=context;carryContext.dtSeconds=sideSwitchCarryDt;
			changed|=motion.panelMotion_.Advance(carryContext);changed|=motion.menuMotion_.Advance(carryContext);
		}
		switching=false;
	}
	active|=motion.panelMotion_.Active() || motion.menuMotion_.Active();if(!menuOpen && !motion.menuMotion_.Visible())motion.menuSide_=-1;
	return switching;
}
static void CloseEraserLiftGap(EraserAttributeLayout& layout,EraserAttributeItem item)
{
	using Item=EraserAttributeItem;
	const auto index=static_cast<int>(item);
	const bool size=IsSize(index);
	const auto flexible=1-layout.fixedDividerIndex;
	const auto source=size?layout.items[index]:item==Item::None?layout.dividers[flexible]:
		item==Item::Automatic?layout.automatic:layout.items[index];
	const double center=EraserRectCenterX(source);
	// 抓起项腾出空间，同列表的邻项向空位收拢；固定线和另一行保持原位。
	const double reach=source.Width()/2;
	const auto shiftFor=[&](EraserAttributeRect rect)
	{
		return rect.Width()<=0?0.0:EraserRectCenterX(rect)<center?reach:-reach;
	};
	const auto shift=[](EraserAttributeRect& rect,double x){rect=OffsetEraserRect(rect,x,0);};
	if(size)
	{
		for(int i=1;i<=3;++i)
		{
			if(i==index)continue;
			const auto offset=shiftFor(layout.previews[i-1]);
			shift(layout.items[i],offset);shift(layout.previews[i-1],offset);shift(layout.previewClips[i-1],offset);
		}
		return;
	}
	for(const int i:{0,10})
		if(i!=index && !(layout.compact && i==0))shift(layout.items[i],shiftFor(layout.items[i]));
	layout.palm=layout.items[10];
	if(item!=Item::None && layout.dividers[flexible].Width()>0)
		shift(layout.dividers[flexible],shiftFor(layout.dividers[flexible]));
	if(item!=Item::Automatic)
	{
		const auto x=shiftFor(layout.automatic);
		shift(layout.automatic,x);shift(layout.automaticDivider,x);
		shift(layout.items[4],x);shift(layout.items[5],x);
		const double left=(std::clamp)(EraserRectCenterX(layout.automatic)-layout.menu.Width()/2,layout.work.left,
			(std::max)(layout.work.left,layout.work.right-layout.menu.Width()));
		const double menuShift=left-layout.menu.left;
		shift(layout.menu,menuShift);shift(layout.menuTitle,menuShift);
		for(int i=6;i<=9;++i)shift(layout.items[i],menuShift);
	}
}

void Inkeys::UI::Bar::AdvanceEraserOrder(EraserVisualMotion& motion,EraserAttributeLayoutInput& input,bool switching,
	const UiAnimationAdvanceContextClass& context,bool& changed,bool& active,std::optional<EraserAttributeItem> lifted)
{
	if(switching && !motion.reorderProgress_.IsSame())
	{
		// 换边前保留已插值的几何和姿态中心，透明中点过后再按最终顺序布局。
		input.anchor=motion.layout_.anchor;input.work=motion.layout_.work;
	}
	else
	{
		motion.layout_=ResolveEraserAttributeLayout(input);
		if(lifted)CloseEraserLiftGap(motion.layout_,*lifted);
		if(!motion.reorderProgress_.IsSame())
		{
			// 零时间采样保留当前位置，禁用动画时直接应用新布局。
			if(!context.animationEnabled || context.dtSeconds>0){
				const auto result=UiAdvanceAnimation(motion.reorderProgress_,context);
				changed|=result.changed;active|=result.active;
			}
			active|=!motion.reorderProgress_.IsSame();
			if(!motion.reorderProgress_.IsSame())
			{
				const double progress=motion.reorderProgress_.val;
				if(motion.interpolateReorderWork_)
				{
					// 工作区也从当前几何过渡，避免夹取在第一个非零时间帧再次跳变。
					const auto& from=motion.reorderStart_.work;
					auto& work=motion.layout_.work;
					work={std::lerp(from.left,work.left,progress),std::lerp(from.top,work.top,progress),
						std::lerp(from.right,work.right,progress),std::lerp(from.bottom,work.bottom,progress)};
				}
				InterpolateEraserOrder(motion.reorderStart_,motion.layout_,progress);
				if(motion.interpolateReorderWork_)input.work=motion.layout_.work;
			}
		}
	}
	if(motion.reorderProgress_.IsSame())motion.interpolateReorderWork_=false;
}

void Inkeys::UI::Bar::AdvanceEraserVisuals(EraserVisualParts& parts,const EraserVisualMotion& motion,
	const EraserAttributeLayoutInput& input,double zoom,bool open,bool menuOpen,const EraserVisualSelection& selection,
	const EraserVisualStyle& style,const UiAnimationAdvanceContextClass& context,bool& changed,bool& active)
{
	auto advance=[&](auto& value){const auto result=UiAdvanceAnimation(value,context);changed|=result.changed;active|=result.active;};
	EraserAttributePresentation next;next.zoom=zoom;
	auto panelFrame=ResolveBarAttributePanelFrame(motion.panelMotion_,motion.layout_.panel,input.anchor,BarDrawAttributeCompactWidth);
	panelFrame.pose=FitEraserSurfacePose(panelFrame.pose,motion.layout_.panel,input.work);
	auto menuFrame=ResolveBarAttributePanelFrame(motion.menuMotion_,motion.layout_.menu,motion.layout_.automatic,
		BarDrawAttributeCompactWidth,&panelFrame);
	menuFrame.pose=FitEraserSurfacePose(menuFrame.pose,motion.layout_.menu,input.work);
	next.panelPose=panelFrame.pose;next.menuPose=menuFrame.pose;
	next.geometry=TransformEraserAttributeLayout(motion.layout_,next.panelPose,next.menuPose);
	next.panelOpacity=panelFrame.opacity;next.menuOpacity=menuFrame.opacity;
	next.panelVisible=panelFrame.visible;next.menuVisible=menuFrame.visible;
	changed|=parts.frame_.geometry!=next.geometry || parts.frame_.zoom!=next.zoom || parts.frame_.panelOpacity!=next.panelOpacity ||
		parts.frame_.menuOpacity!=next.menuOpacity || parts.frame_.panelVisible!=next.panelVisible || parts.frame_.menuVisible!=next.menuVisible ||
		parts.frame_.panelPose.scale!=next.panelPose.scale || parts.frame_.menuPose.scale!=next.menuPose.scale;
	parts.frame_=next;parts.zoom_=zoom;
	const auto& g=parts.frame_.geometry;
	std::array<float,3> diametersPx{};
	for(size_t i=0;i<3;++i)diametersPx[i]=input.diametersDip[i]*static_cast<float>(input.dpiScale);
	if(parts.previewShape_!=input.shape || parts.previewPattern_!=selection.pattern || parts.previewTheme_!=selection.theme ||
		parts.previewDiametersPx_!=diametersPx || parts.previewDpiScale_!=static_cast<float>(input.dpiScale))
	{
		changed=true;for(auto& bitmap:parts.previewBitmaps_)bitmap.Reset();parts.previewBitmapAttempted_.fill(false);
		parts.previewShape_=input.shape;parts.previewPattern_=selection.pattern;parts.previewTheme_=selection.theme;
		parts.previewDiametersPx_=diametersPx;parts.previewDpiScale_=static_cast<float>(input.dpiScale);
	}
	const bool palmEnabled=selection.palm;
	changed|=palmEnabled!=parts.palmEnabled_;parts.palmEnabled_=palmEnabled;
	changed|=selection.automatic!=parts.automatic_ || parts.selectedSize_!=selection.size || parts.sensitivity_!=selection.sensitivity;
	parts.automatic_=selection.automatic;parts.selectedSize_=selection.size;parts.sensitivity_=selection.sensitivity;
	changed|=parts.surface_.fill->val!=style.surface;
	ConfigureSurface(parts.surface_,g.panel,parts.frame_.panelPose.scale,style);ConfigureSurface(parts.menu_,g.menu,parts.frame_.menuPose.scale,style);
	const auto metrics=ResolveButtonVisualMetrics(ButtonVisualLayoutKind::StandardTwoTwo);
	const int requestedHover=ButtonVisual(selection.hovered);
	if(parts.appliedHover_!=requestedHover){
		if(parts.appliedHover_>=0)StopButtonHoverVisual(parts.buttons_[parts.appliedHover_],false);
		if(requestedHover>=0)StartButtonHoverVisual(parts.buttons_[requestedHover]);
		parts.appliedHover_=requestedHover;changed=true;
	}
	for(int i:buttonVisuals)
	{
		auto& b=parts.buttons_[i];changed|=b.name.SetStringImmediate(style.labels[i]);
		// 小尺寸自动粗细与手掌橡皮只显示图标：关闭文字而不改写透明度（透明度由共享交互视觉统一驱动）；
		// 清空按钮在小尺寸下按不可见处理，图标与文字由共享交互视觉淡出。
		b.name.enable.Initialization(!style.labels[i].empty() && !(g.compact && (i==4 || i==10)));
		const bool selected=(i==4 && parts.automatic_) || (i==10 && parts.palmEnabled_) || (i>=6 && i<=8 && parts.sensitivity_==i-6);
		// 小尺寸没有清空按钮；自动粗细与手掌橡皮改用 1×1 仅图标视觉。
		const bool compactPanel=g.compact;
		const bool presented=(IsPanelButton(i)?parts.frame_.panelVisible:parts.frame_.menuVisible) && !(compactPanel && i==0);
		const double scale=IsPanelButton(i)?parts.frame_.panelPose.scale:parts.frame_.menuPose.scale;
		b.state->state=selected?WidgetState::Selected:WidgetState::None;
		SetButtonPressedVisual(b,ButtonVisual(selection.pressed)==i);

		UI3::RetargetButtonInteractionVisual(style.dark,b,presented,true,selected,ButtonHoverTransitionDuration,
			std::nullopt,true,std::nullopt,selected?style.accent:style.frame);
		Place(b.button,i==4?g.automatic:g.items[i]);
		b.button.rw->SetDirect(ButtonCornerRadiusDip*scale);b.button.rh->SetDirect(ButtonCornerRadiusDip*scale);b.button.ft->SetDirect(ButtonFrameThicknessDip*scale);
		const bool large=(i==0 || i==4 || i==10) && !compactPanel;
		if(i==4 || i==10)
		{
			// 图标尺寸随档位双向切换：小尺寸 1×1 为 20，大尺寸恢复 2×2 的 28。
			const double iconSide=compactPanel?20.0:metrics.iconSizeDip;
			b.icon.SetWH(iconSide,iconSide);b.icon.w.SetDirect(b.icon.w.tar);b.icon.h.SetDirect(b.icon.h.tar);
		}
		const double offset=i==4?-EraserAttributeAutomaticArrowWidthDip/2:0;
		b.icon.x.SetDirect(offset*scale);b.icon.y.SetDirect(large?metrics.iconOffsetYDip*scale:0);b.icon.contentScale=scale;
		b.name.x.SetDirect(offset*scale);b.name.y.SetDirect(large?metrics.primaryOffsetYDip*scale:0);
		b.name.w.SetDirect(large?metrics.primarySlotWidthDip*scale:static_cast<double>(b.button.w.val));b.name.h.SetDirect(metrics.primarySlotHeightDip*scale);b.name.size.SetDirect(metrics.primaryFontSizeDip*scale);
		b.name.fontTargetSize=metrics.primaryFontSizeDip*(IsPanelButton(i)?panelFrame.expandedPose.scale:menuFrame.expandedPose.scale);
		ButtonAnimationContext buttonFrame;
		buttonFrame.dtSeconds=context.dtSeconds;buttonFrame.speedRate=context.speedRate;buttonFrame.animationEnabled=context.animationEnabled;
		buttonFrame.visible=presented;buttonFrame.hoverAllowed=!selected;
		const auto advanced=AdvanceButtonVisual(b,buttonFrame);
		changed|=advanced.changed;active|=advanced.active;
	}
	for(size_t i=0;i<3;++i)
	{
		const bool selected=parts.selectedSize_==static_cast<int>(BaseSizePresets[i]);
		parts.circleSelection_[i].SetTar(selected?1:0,ButtonHoverTransitionDuration);
		parts.circleHover_[i].SetTar(selection.hovered==static_cast<int>(i+1)?1:0,ButtonHoverTransitionDuration);
		const bool pressed=selection.pressed==static_cast<int>(i+1);
		parts.circlePress_[i].SetTar(pressed?ButtonPressScale:1.0,UiDefaultOperationDur,
			std::nullopt,false,pressed?ButtonPressCurve():ButtonReleaseCurve());
		advance(parts.circleSelection_[i]);advance(parts.circleHover_[i]);advance(parts.circlePress_[i]);
		auto& circle=parts.circles_[i];const auto rect=g.previews[i];
		const double thickness=rect.Width()*ERASER_GRIP_OUTLINE_RATIO;
		// 橡皮本体保持原直径；选中态由外侧独立圆环承载。
		Place(circle,{rect.left+thickness/2,rect.top+thickness/2,rect.right-thickness/2,rect.bottom-thickness/2});
		const double corner=g.shape==Inkeys::Drawing::Draw3::EraserShape::Circle
			?(std::min)(rect.Width(),rect.Height())/2:(std::min)(g.previewCornerRadius,(std::min)(rect.Width(),rect.Height())/2);
		circle.rw->SetDirect((std::max)(0.0,corner-thickness/2));circle.rh->SetDirect((std::max)(0.0,corner-thickness/2));circle.ft->SetDirect(thickness);
		circle.frame->SetDirect(parts.previewTheme_==Inkeys::Drawing::Draw3::EraserCursorTheme::Dark?RGB(110,110,110):EraserOutlineColor());
		circle.frameLightPct->SetDirect(parts.circleHover_[i].val*0.5);
		auto& ring=parts.circleSelectionRings_[i];const double ringInset=EraserSizeSelectionGapDip*parts.frame_.panelPose.scale+
			EraserSizeSelectionThicknessDip*parts.frame_.panelPose.scale/2;
		Place(ring,EraserAttributeSelectionOutline(rect,parts.frame_.panelPose.scale));
		const double ringCorner=g.shape==Inkeys::Drawing::Draw3::EraserShape::Circle?ring.w.val/2:corner+ringInset;
		ring.rw->SetDirect(ringCorner);ring.rh->SetDirect(ringCorner);
		ring.ft->SetDirect(EraserSizeSelectionThicknessDip*parts.frame_.panelPose.scale);
		ring.frame->SetDirect(style.accent);
		ring.pct.SetDirect(parts.circleSelection_[i].val);ring.framePct->SetDirect(parts.circleSelection_[i].val);
		ring.frameLightPct->SetDirect(parts.circleSelection_[i].val);
	}
	const auto& reorder=motion.reorderProgress_;
	const bool reorderSettled=reorder.val==reorder.tar && !reorder.hasMiddleV;
	for(size_t i=0;i<parts.dividers_.size();++i)
	{
		auto& d=parts.dividers_[i];Place(d,g.dividers[i]);d.ft->SetDirect(ButtonFrameThicknessDip*parts.frame_.panelPose.scale);
		const double opacity=reorderSettled?(g.dividers[i].Width()>0?1.0:0.0)
			:(std::clamp)(g.dividers[i].Width()/(ButtonFrameThicknessDip*parts.frame_.panelPose.scale),0.0,1.0);
		d.pct.SetDirect(0.30*opacity);d.frameLightPct->SetDirect(opacity);
		d.rw->SetDirect(BarUiDividerRadius*parts.frame_.panelPose.scale);d.rh->SetDirect(BarUiDividerRadius*parts.frame_.panelPose.scale);
		d.fill->SetDirect(style.frame);d.frame->SetDirect(style.frame);
	}
	Place(parts.automaticDivider_,g.automaticDivider);
	parts.automaticDivider_.ft->SetDirect(ButtonFrameThicknessDip*parts.frame_.panelPose.scale);
	parts.automaticDivider_.rw->SetDirect(BarUiDividerRadius*parts.frame_.panelPose.scale);
	parts.automaticDivider_.rh->SetDirect(BarUiDividerRadius*parts.frame_.panelPose.scale);
	const auto automaticFrame=static_cast<COLORREF>(parts.buttons_[4].button.frame->val);
	parts.automaticDivider_.fill->SetDirect(automaticFrame);parts.automaticDivider_.frame->SetDirect(automaticFrame);
	parts.automaticDivider_.frameLightPct->SetDirect(parts.buttons_[4].button.frameLightPct->val);
	const auto arrowRect=g.items[5];const double arrowSize=EraserAutomaticArrowSizeDip*parts.frame_.panelPose.scale;
	parts.automaticArrow_.x.SetDirect(EraserRectCenterX(arrowRect)-arrowSize/2);
	parts.automaticArrow_.y.SetDirect(EraserRectCenterY(arrowRect)-arrowSize/2);
	parts.automaticArrow_.w.SetDirect(arrowSize);parts.automaticArrow_.h.SetDirect(arrowSize);
	parts.automaticArrow_.color1->SetTar(parts.automatic_?style.accent:style.text);
	const double collapsedAngle=g.menuBelow?180.0:0.0;
	parts.automaticArrow_.angle.SetTar(menuOpen?180.0-collapsedAngle:collapsedAngle,UiDefaultOperationDur);
	parts.automaticArrow_.pct.SetTar(parts.frame_.panelVisible?1.0:0.0,ButtonHoverTransitionDuration);
	advance(*parts.automaticArrow_.color1);advance(parts.automaticArrow_.angle);advance(parts.automaticArrow_.pct);
	changed|=parts.title_.SetStringImmediate(style.title);
	parts.title_.w.SetDirect(g.menuTitle.Width());parts.title_.h.SetDirect(g.menuTitle.Height());parts.title_.size.SetDirect(ButtonTwoTwoLabelFontSizeDip*parts.frame_.menuPose.scale);
	parts.title_.fontTargetSize=ButtonTwoTwoLabelFontSizeDip*menuFrame.expandedPose.scale;
	parts.title_.color.SetDirect(style.text);
	parts.panel_.SetExternalState(open,motion.panelMotion_.Geometry(),parts.frame_.panelOpacity);
	parts.menuPanel_.SetExternalState(menuOpen,motion.menuMotion_.Geometry(),parts.frame_.menuOpacity);
}
bool BarEraserAttributePanel::Advance(BarUISetClass& owner,double dt,double speed,double zoom,UINT dpi,
	RECT workArea,POINT origin,double rigidX,double rigidY,const UiTimelineClass* parentTimeline,
	bool dragPlacementLocked,std::optional<bool> eraserSelected,
	const Inkeys::Drawing::Draw3::SpeedEraser::InputSettings* framePreferences, std::optional<bool> framePalm, bool settleAnimations)
{
	const auto style=ReadEraserVisualStyle(owner.barStyle.darkStyle.load());
	ConfigureEraserVisuals(parts_,style);changed_=false;active_=false;
	const bool selected = eraserSelected.has_value() ? *eraserSelected
		: GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtEraser;
	const bool shouldClose=owner.barState.fold || !selected ||
		owner.barState.drawAttribute || owner.barState.geometryAttribute || owner.barState.moreExpanded ||
		owner.barState.recallAttribute;
	if(shouldClose)Close(owner);
	const bool open=owner.barState.eraserAttribute;if(!open)owner.barState.eraserSensitivityOpen=false;
	const bool menuOpen=owner.barState.eraserSensitivityOpen;
	parts_.panel_.SetExternalState(open,motion_.panelMotion_.Geometry(),motion_.panelMotion_.Opacity());
	parts_.menuPanel_.SetExternalState(menuOpen,motion_.menuMotion_.Geometry(),motion_.menuMotion_.Opacity());
	const UiAnimationAdvanceContextClass context{dt,speed,!settleAnimations && UiAnimationEnabled,false};
	auto root=owner.superellipseMap[BarUISetSuperellipseEnum::MainButton];
	root->UpInh(UiInheritClass(root->x.val-root->w.val/2,root->y.val-root->h.val/2));
	auto main=owner.shapeMap[BarUISetShapeEnum::MainBar];main->Inherit(UiInheritEnum::Center,*root);
	auto anchor=owner.barButtonSet.preset[static_cast<int>(BarButtonPresetEnum::Eraser)];anchor->button.Inherit(UiInheritEnum::CenterFromTopLeft,*main);
	const auto preferences=framePreferences ? *framePreferences : EraserPreferencesSnapshot();
	EraserAttributeLayoutInput currentInput;currentInput.shape=preferences.shape;
	// 收起时保留上一帧顺序；展开时仅使用已规范化的提交快照。
	if(open)
	{
		if(const auto snapshot=owner.barButtonSet.ReadPanelLayout())SetEraserLayoutOrder(currentInput,*snapshot);
	}
	else
	{
		currentInput.sizes=stableLayoutInput_.sizes;
		currentInput.actions=stableLayoutInput_.actions;
	}
	currentInput.main={main->inhX,main->inhY,main->inhX+main->w.val,main->inhY+main->h.val};
	currentInput.anchor={anchor->button.inhX,anchor->button.inhY,anchor->button.inhX+anchor->button.w.val,anchor->button.inhY+anchor->button.h.val};
	currentInput.zoom=zoom;currentInput.dpiScale=dpi/96.0;
	currentInput.sizeMode=NormalizeBarSizeMode(owner.barStyle.appliedSizeMode.load(std::memory_order_acquire));
	{
		// 小尺寸非居中底栏按主按钮静止外侧边限位，避免按压脉冲带动面板。
		const double mainHalf=ResolveBarSizeMetrics(currentInput.sizeMode).mainButtonSide/2;
		currentInput.mainButton={root->x.val-mainHalf,root->y.val-mainHalf,root->x.val+mainHalf,root->y.val+mainHalf};
		currentInput.limitToMainButton=!owner.IsCenteredBottomDock();
	}
	currentInput.work={(workArea.left-origin.x)/zoom-rigidX,(workArea.top-origin.y)/zoom-rigidY,(workArea.right-origin.x)/zoom-rigidX,(workArea.bottom-origin.y)/zoom-rigidY};
	const bool holdDragPlacement=dragPlacementLocked && open;
	const bool releasedDragPlacement=!holdDragPlacement && dragPlacementLocked_;
	const bool layoutOrderChanged=currentInput.sizes!=stableLayoutInput_.sizes || currentInput.actions!=stableLayoutInput_.actions;
	const bool orderChanged=open && parts_.frame_.panelVisible && layoutOrderChanged;
	const auto rebaseDragPlacement=[&]{
		const auto oldAnchor=dragLayoutInput_.anchor;
		dragLayoutInput_=RebaseEraserAttributeLayoutInput(dragLayoutInput_,currentInput.anchor);
		const double x=EraserRectCenterX(dragLayoutInput_.anchor)-EraserRectCenterX(oldAnchor);
		const double y=EraserRectCenterY(dragLayoutInput_.anchor)-EraserRectCenterY(oldAnchor);
		// 目标由吸收位移后的输入重算，动画起点和当前插值也必须移到同一坐标系。
		if(!motion_.reorderProgress_.IsSame())OffsetEraserOrderLayout(motion_.reorderStart_,x,y);
		if(!motion_.reorderProgress_.IsSame() || orderChanged)OffsetEraserOrderLayout(motion_.layout_,x,y);
	};
	if(holdDragPlacement && !dragPlacementLocked_)
	{
		// HWND 直移期间沿用上一帧的局部几何；松手吸收后再由现有换边动画接管。
		dragLayoutInput_=hasStableLayoutInput_?stableLayoutInput_:currentInput;
		dragLayoutInput_.below=motion_.layout_.below;dragLayoutInput_.reversed=motion_.layout_.reversed;
		dragLayoutInput_.lockedMenuSide=motion_.menuSide_;dragLayoutInput_.lockPanelSide=true;
		dragPlacementLocked_=true;releaseSwitchLayoutLocked_=false;releaseOrderLayoutLocked_=false;
	}
	else if(releasedDragPlacement)
	{
		// 松手吸收HWND位移时同步平移旧工作区，避免真实工作区夹取先把面板闪回屏内。
		rebaseDragPlacement();
		dragLayoutInput_.lockedMenuSide=motion_.menuSide_;dragLayoutInput_.lockPanelSide=true;
		dragPlacementLocked_=false;
	}
	const bool targetBelow=holdDragPlacement?motion_.previousBelow_:static_cast<bool>(owner.barState.widgetPosition.primaryBar);
	const bool targetReversed=holdDragPlacement?motion_.previousReversed_:!static_cast<bool>(owner.barState.widgetPosition.mainBar);
	const bool changingSide=targetBelow!=motion_.previousBelow_ || targetReversed!=motion_.previousReversed_;
	const auto invalidateOrderTickets=[&]{
		// 换序与业务派发共用锁；已被抬起线程取出的旧代次也失效。
		std::scoped_lock lock(presentationMutex_);
		++reorderGeneration_;
		reorderBlocksItems_=true;
		changed_|=ResetPointerFeedback();
	};
	const bool beginOrderTransition=!changingSide && orderChanged;
	if(beginOrderTransition)
	{
		invalidateOrderTickets();
		BeginEraserReorder(motion_);
	}
	if(releasedDragPlacement)
	{
		releaseSwitchLayoutLocked_=changingSide;
		releaseOrderLayoutLocked_=!changingSide && !motion_.reorderProgress_.IsSame();
	}
	const bool switching=AdvanceEraserMotion(motion_,open,menuOpen,targetBelow,targetReversed,context,parentTimeline,changed_,active_);
	// 透明中点或未呈现面板直接安装新顺序，也必须在写入前作废旧票据。
	if(!switching && layoutOrderChanged && !beginOrderTransition)invalidateOrderTickets();
	if(!switching)releaseSwitchLayoutLocked_=false;
	if(changingSide && !switching)releaseOrderLayoutLocked_=false;
	const bool holdReleaseSwitchPlacement=switching && releaseSwitchLayoutLocked_;
	// 同侧松手后沿用重基准的工作区直到换序完成，避免零时间帧因夹取范围变化而跳动。
	const bool holdReleaseOrderPlacement=!switching && releaseOrderLayoutLocked_ && !motion_.reorderProgress_.IsSame();
	if(holdReleaseSwitchPlacement && !releasedDragPlacement)rebaseDragPlacement();
	EraserAttributeLayoutInput input=(holdDragPlacement || holdReleaseSwitchPlacement || holdReleaseOrderPlacement)
		?dragLayoutInput_:currentInput;
	input.shape=preferences.shape; // 直拖只锁定摆放，形状仍使用本帧完整偏好。
	input.sizes=switching?stableLayoutInput_.sizes:currentInput.sizes;
	input.actions=switching?stableLayoutInput_.actions:currentInput.actions;
	stableLayoutInput_.sizes=input.sizes;
	stableLayoutInput_.actions=input.actions;
	if(!holdDragPlacement && !holdReleaseSwitchPlacement)
	{
		if(!holdReleaseOrderPlacement)
		{
			input.below=motion_.previousBelow_;input.reversed=motion_.previousReversed_;input.lockedMenuSide=motion_.menuSide_;
			// 收拢到紧凑态之前继续显示原侧，避免 release 首帧被工作区避让直接闪到另一边。
			input.lockPanelSide=switching;
			if(releaseOrderLayoutLocked_ && !switching)
			{
				releaseOrderLayoutLocked_=false;
				if(open && context.animationEnabled)
				{
					auto live=ResolveEraserAttributeLayout(input);
					if(!motion_.panelMotion_.Active() && !motion_.menuMotion_.Active())live.work=motion_.layout_.work;
					if(live!=motion_.layout_)
					{
						// 顺序落定后从当前几何接回实时工作区，不影响零时间交接帧。
						BeginEraserReorder(motion_);
						motion_.interpolateReorderWork_=true;
					}
				}
			}
		}
		stableLayoutInput_=input;hasStableLayoutInput_=true;
	}
	AdvanceEraserOrder(motion_,input,switching,context,changed_,active_);
	active_|=holdReleaseOrderPlacement;
	if(menuOpen && motion_.menuSide_<0)motion_.menuSide_=motion_.layout_.menuBelow?1:0;
	const EraserVisualSelection selection{preferences.cursorPattern,preferences.cursorTheme,
		GetAutomaticState(preferences)==AutomaticState::On,framePalm ? *framePalm : PalmEraserPreferencesSnapshot().enabled,
		static_cast<int>(preferences.baseSize),static_cast<int>(preferences.sensitivity),hovered_.load(),pressed_.load()};
	AdvanceEraserVisuals(parts_,motion_,input,zoom,open,menuOpen,selection,style,context,changed_,active_);
	UpdatePanelFrame();
	return changed_ || active_;
}

static void DrawEraserPreview(EraserVisualParts& parts,UIRendering& renderer,ID2D1DeviceContext* context,size_t index)
{
	using namespace Inkeys::Drawing::Draw3;
	const auto& g=parts.frame_.geometry;const auto rect=g.previews[index];
	context->PushAxisAlignedClip(PixelRect(g.previewClips[index],parts.zoom_),D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
	const auto center=D2D1::Point2F(static_cast<float>(EraserRectCenterX(rect)*parts.zoom_),static_cast<float>(EraserRectCenterY(rect)*parts.zoom_));
	D2D1_MATRIX_3X2_F originalTransform{};context->GetTransform(&originalTransform);
	const float press=static_cast<float>(parts.circlePress_[index].val);
	if(std::abs(press-1.0f)>0.000001f)
		context->SetTransform(D2D1::Matrix3x2F::Scale(press,press,center)*originalTransform);
	auto& ring=parts.circleSelectionRings_[index];renderer.Shape(context,ring,UiInheritClass(ring.inhX,ring.inhY));
	const auto half=ResolveEraserHalfSize(g.shape,parts.previewDiametersPx_[index]/2);
	if(!parts.previewBitmapAttempted_[index])
	{
		parts.previewBitmapAttempted_[index]=true;
		// 位图使用实际画布尺寸；开合和按压仅变换 quad，不逐帧重烘焙。
		const float intendedShortSide=(std::min)(half.x,half.y)*2;
		const auto bakedSide=static_cast<uint32_t>((std::max)(1.0f,std::round(intendedShortSide)));
		const float bakeScale=bakedSide/intendedShortSide;
		const auto raster=RasterizeEraserCursor({g.shape,parts.previewPattern_,parts.previewTheme_},bakedSide,6*parts.previewDpiScale_*bakeScale);
		parts.previewRasterHalfWidths_[index]=raster.halfWidthPx;
		if(!raster.levels.empty())
		{
			const auto& level=raster.levels.front();
			const auto properties=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
				D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
			context->CreateBitmap(D2D1::SizeU(level.width,level.height),level.bgra.data(),level.width*4,&properties,parts.previewBitmaps_[index].GetAddressOf());
		}
	}
	if(parts.previewBitmaps_[index] && half.x>0)
	{
		const auto size=parts.previewBitmaps_[index]->GetPixelSize();
		const float scale=static_cast<float>(rect.Width()*parts.zoom_)/(parts.previewRasterHalfWidths_[index]*2);
		const float width=size.width*scale,height=size.height*scale;
		const auto destination=D2D1::RectF(center.x-width/2,center.y-height/2,center.x+width/2,center.y+height/2);
		context->DrawBitmap(parts.previewBitmaps_[index].Get(),destination,1,D2D1_INTERPOLATION_MODE_LINEAR);
	}
	// 仅叠加原有 PointLight 轮廓，填充和静态描边由缓存位图负责。
	auto& hover=parts.circles_[index];renderer.Shape(context,hover,UiInheritClass(hover.inhX,hover.inhY));
	if(std::abs(press-1.0f)>0.000001f)context->SetTransform(originalTransform);
	context->PopAxisAlignedClip();
}

static void DrawEraserAutomaticDecoration(EraserVisualParts& parts,UIRendering& renderer,ID2D1DeviceContext* context)
{
	const auto& g=parts.frame_.geometry;
	// 内部分割线和箭头跟随整个90×70按钮围绕同一中心缩放。
	const auto whole=PixelRect(g.automatic,parts.zoom_);
	const float press=static_cast<float>(parts.buttons_[4].pressScale.val);
	const float ax=(whole.left+whole.right)/2,ay=(whole.top+whole.bottom)/2;
	D2D1_MATRIX_3X2_F originalTransform{};context->GetTransform(&originalTransform);
	if(std::abs(press-1.0f)>0.000001f)
		context->SetTransform(D2D1::Matrix3x2F::Scale(press,press,D2D1::Point2F(ax,ay))*originalTransform);
	renderer.Shape(context,parts.automaticDivider_,UiInheritClass(parts.automaticDivider_.inhX,parts.automaticDivider_.inhY));
	renderer.Svg(context,parts.automaticArrow_,UiInheritClass(parts.automaticArrow_.x.val,parts.automaticArrow_.y.val));
	if(std::abs(press-1.0f)>0.000001f)context->SetTransform(originalTransform);
}

void Inkeys::UI::Bar::ResetEraserVisualDeviceCaches(EraserVisualParts& parts)
{
	for(auto& bitmap:parts.previewBitmaps_)bitmap.Reset();
	parts.previewBitmapAttempted_.fill(false);
	parts.automaticArrow_.ResetCache();
	for(int i:buttonVisuals)parts.buttons_[i].icon.ResetCache();
}

void Inkeys::UI::Bar::DrawEraserVisuals(EraserVisualParts& parts,UIRendering& renderer,ID2D1DeviceContext* context,
	std::optional<EraserAttributeItem> lifted)
{
	if(!parts.initialized_ || !parts.frame_.panelVisible)return;
	if(parts.deviceGeneration_!=renderer.GetDeviceGeneration())
	{
		ResetEraserVisualDeviceCaches(parts);
		parts.deviceGeneration_=renderer.GetDeviceGeneration();
	}
	const auto& g=parts.frame_.geometry;
	auto drawButton=[&](int i){auto& b=parts.buttons_[i];DrawButtonVisual(renderer,context,b,UiInheritClass(b.button.inhX,b.button.inhY));};
	renderer.PushPanelOpacity(context,PixelRect(parts.frame_.geometry.panel,parts.zoom_),parts.panel_.Opacity());renderer.SetFrameDiffuseMaskGeometryScale(1/parts.frame_.panelPose.scale);
	parts.panel_.DrawFrame(renderer,context,{parts.surface_.inhX,parts.surface_.inhY},nullptr,false,PixelRect(g.panel,parts.zoom_));
	if(!g.compact && lifted!=EraserAttributeItem::Clear)drawButton(0);
	if(lifted!=EraserAttributeItem::Automatic)drawButton(4);
	if(lifted!=EraserAttributeItem::Palm)drawButton(10);
	for(size_t i=0;i<3;++i)
		if(lifted!=static_cast<EraserAttributeItem>(i+1))DrawEraserPreview(parts,renderer,context,i);
	for(size_t i=0;i<parts.dividers_.size();++i)
	{
		if(lifted==EraserAttributeItem::None && i!=g.fixedDividerIndex)continue;
		auto& d=parts.dividers_[i];renderer.Shape(context,d,UiInheritClass(d.inhX,d.inhY));
	}
	if(lifted!=EraserAttributeItem::Automatic)DrawEraserAutomaticDecoration(parts,renderer,context);
	context->PopAxisAlignedClip();context->PopLayer();renderer.SetFrameDiffuseMaskGeometryScale(1);
	if(parts.frame_.menuVisible)
	{
		renderer.PushPanelOpacity(context,PixelRect(parts.frame_.geometry.menu,parts.zoom_),parts.menuPanel_.Opacity());renderer.SetFrameDiffuseMaskGeometryScale(1/parts.frame_.menuPose.scale);
		parts.menuPanel_.DrawFrame(renderer,context,{parts.menu_.inhX,parts.menu_.inhY},nullptr,false,PixelRect(g.menu,parts.zoom_));
		renderer.Word(context,parts.title_,UiInheritClass(g.menuTitle.left,g.menuTitle.top),DWRITE_FONT_WEIGHT_BOLD,DWRITE_TEXT_ALIGNMENT_LEADING);
		for(int i:{6,7,8,9})drawButton(i);
		context->PopAxisAlignedClip();context->PopLayer();renderer.SetFrameDiffuseMaskGeometryScale(1);
	}
}

void Inkeys::UI::Bar::DrawEraserItem(EraserVisualParts& parts,UIRendering& renderer,ID2D1DeviceContext* context,EraserAttributeItem item)
{
	const int i=static_cast<int>(item);
	if(IsSize(i))DrawEraserPreview(parts,renderer,context,i-1);
	else if(item==EraserAttributeItem::None)
	{
		auto& divider=parts.dividers_[1-parts.frame_.geometry.fixedDividerIndex];
		renderer.Shape(context,divider,UiInheritClass(divider.inhX,divider.inhY));
	}
	else
	{
		auto& button=parts.buttons_[i];
		DrawButtonVisual(renderer,context,button,UiInheritClass(button.button.inhX,button.button.inhY));
		if(item==EraserAttributeItem::Automatic)DrawEraserAutomaticDecoration(parts,renderer,context);
	}
}

void Inkeys::UI::Bar::PrepareEraserVisuals(EraserVisualParts& parts)
{
	if(!parts.initialized_ || !parts.frame_.panelVisible)return;
	for(int i:{0,4,10,6,7,8,9}){auto& b=parts.buttons_[i];(void)PrepareButtonVisualInheritance(b,UiInheritClass(b.button.inhX,b.button.inhY));}
	const auto& g=parts.frame_.geometry;
	parts.title_.UpInh(UiInheritClass(g.menuTitle.left,g.menuTitle.top));
	parts.automaticArrow_.UpInh(UiInheritClass(parts.automaticArrow_.x.val,parts.automaticArrow_.y.val));
}

void BarEraserAttributePanel::Draw(UIRendering& renderer,ID2D1DeviceContext* context)
{
	DrawEraserVisuals(parts_,renderer,context);
}
void BarEraserAttributePanel::PrepareVisuals()
{
	PrepareEraserVisuals(parts_);
}

bool BarEraserAttributePanel::RegisterVisuals(VisualDirtyRegistry& registry,const BarPanelVisualContext& context)
{
	if(!parts_.initialized_)return false;
	const VisualSamplerContext sampler{context.zoom,context.map,{}};
	const auto writeRect=[](VisualStateWriter& out,const EraserAttributeRect& r){out.Real(r.left);out.Real(r.top);out.Real(r.right);out.Real(r.bottom);};
	// 主面板与灵敏度菜单各自整体合成（透明度层 + 裁剪），作为两个组；Draw 在主面板不可见时整体跳过。
	const auto panel=registry.AddGroup([this,writeRect,context](VisualGroupSample& out)
		{
			out.visible=parts_.initialized_&&parts_.frame_.panelVisible;if(!out.visible)return;
			if(context.mappingState)context.mappingState(out.state);
			out.state.Real(parts_.panel_.Opacity());writeRect(out.state,parts_.frame_.geometry.panel);out.state.Real(parts_.frame_.panelPose.scale);
		});
	const auto menu=registry.AddGroup([this,writeRect,context](VisualGroupSample& out)
		{
			out.visible=parts_.initialized_&&parts_.frame_.panelVisible&&parts_.frame_.menuVisible;if(!out.visible)return;
			if(context.mappingState)context.mappingState(out.state);
			out.state.Real(parts_.menuPanel_.Opacity());writeRect(out.state,parts_.frame_.geometry.menu);out.state.Real(parts_.frame_.menuPose.scale);
		});
	(void)registry.Add(panel,MakeVisualSampler(parts_.surface_,sampler),"eraser.surface");
	for(int i:{0,4,10})(void)registry.Add(panel,MakeButtonVisualSampler(parts_.buttons_[i],sampler),"eraser.button"+std::to_string(i));
	for(auto& d:parts_.dividers_)(void)registry.Add(panel,MakeVisualSampler(d,sampler),"eraser.divider");
	// 尺寸预览：像素全部裁剪在 previewClips 内，包络直接取裁剪矩形；位图在绘制时懒创建，身份写入易变段。
	for(size_t i=0;i<3;++i)
		(void)registry.Add(panel,[this,i,context,writeRect](VisualSample& out)
			{
				const auto& g=parts_.frame_.geometry;const double zoom=context.zoom?context.zoom():1.0;
				const RECT clip=IntegerRect(g.previewClips[i],zoom,1);
				out.visible=clip.right>clip.left&&clip.bottom>clip.top;if(!out.visible)return;
				out.bounds=context.map?context.map(clip):clip;
				auto& state=out.state;state.Real(zoom);writeRect(state,g.previewClips[i]);writeRect(state,g.previews[i]);
				state.Real(parts_.circlePress_[i].val);state.Int(static_cast<int>(g.shape));
				state.Int(static_cast<int>(parts_.previewPattern_));state.Int(static_cast<int>(parts_.previewTheme_));
				state.Real(parts_.previewDiametersPx_[i]);state.Real(parts_.previewDpiScale_);
				WriteVisualState(state,parts_.circleSelectionRings_[i]);WriteVisualState(state,parts_.circles_[i]);
				state.BeginVolatile();
				state.UInt(reinterpret_cast<std::uintptr_t>(parts_.previewBitmaps_[i].Get()));state.Real(parts_.previewRasterHalfWidths_[i]);
				state.EndVolatile();
			},"eraser.preview"+std::to_string(i));
	// 自动粗细按钮内部的分割线与箭头：随按钮 4 的按压缩放绕整个按钮中心缩放（回弹峰值约 1.005，被外扩覆盖）。
	(void)registry.Add(panel,[this,context](VisualSample& out)
		{
			const double zoom=context.zoom?context.zoom():1.0;
			RECT bounds{};bool visible=false;
			if(IsVisuallyDrawn(parts_.automaticDivider_)){visible=true;RenderingAttribute::UnionRectInPlace(bounds,RenderingAttribute::GetWeigetRect(parts_.automaticDivider_,zoom));}
			if(IsVisuallyDrawn(parts_.automaticArrow_)){visible=true;RenderingAttribute::UnionRectInPlace(bounds,RenderingAttribute::GetWeigetRect(parts_.automaticArrow_,zoom));}
			out.visible=visible;if(!visible)return;
			Inkeys::UI::UI3::Detail::GrowForPress(bounds,parts_.buttons_[4].pressScale.val);
			out.bounds=context.map?context.map(bounds):bounds;
			out.state.Real(zoom);out.state.Real(parts_.buttons_[4].pressScale.val);
			WriteVisualState(out.state,parts_.automaticDivider_);WriteVisualState(out.state,parts_.automaticArrow_);
		},"eraser.automatic-decoration");
	(void)registry.Add(menu,MakeVisualSampler(parts_.menu_,sampler),"eraser.menu");
	(void)registry.Add(menu,MakeVisualSampler(parts_.title_,sampler),"eraser.menu-title");
	for(int i:{6,7,8,9})(void)registry.Add(menu,MakeButtonVisualSampler(parts_.buttons_[i],sampler),"eraser.button"+std::to_string(i));
	return true;
}

void BarEraserAttributePanel::UpdatePanelFrame()
{
	auto bounds=[&](EraserAttributeRect rect,double scale)
	{
		const int padding=static_cast<int>(ceil((ButtonFrameThicknessDip*scale+RenderingAttribute::pointLightDiffuseExtraWidth)*parts_.zoom_))+RenderingAttribute::dirtyAntialiasPadding;
		return IntegerRect(rect,parts_.zoom_,padding);
	};
	const auto set=[&](Panel& panel,EraserAttributeRect r,double scale,bool visible){
		const double radius=BarMainBarCornerRadiusDip*scale;
		panel.SetCandidate(bounds(r,scale),{{r.left,r.top,r.right,r.bottom},radius,radius,PanelHitGeometry::RoundedWithPixelTolerance,parts_.zoom_},visible);
	};
	set(parts_.panel_,parts_.frame_.geometry.panel,parts_.frame_.panelPose.scale,parts_.frame_.panelVisible);
	set(parts_.menuPanel_,parts_.frame_.geometry.menu,parts_.frame_.menuPose.scale,parts_.frame_.menuVisible);
}
RECT BarEraserAttributePanel::Bounds() const
{
	RECT result=parts_.panel_.CandidateBounds();if(!parts_.frame_.panelVisible)return result;
	if(parts_.frame_.menuVisible)RenderingAttribute::UnionRectInPlace(result,parts_.menuPanel_.CandidateBounds());
	return result;
}
void BarEraserAttributePanel::CommitPresented()
{
	std::scoped_lock lock(presentationMutex_);presented_=parts_.frame_;parts_.panel_.CommitPresented();parts_.menuPanel_.CommitPresented();
	reorderBlocksItems_=!motion_.reorderProgress_.IsSame();
}
EraserAttributePresentation BarEraserAttributePanel::PresentationSnapshot() const
{
	std::scoped_lock lock(presentationMutex_);return presented_;
}
std::array<RECT,3> BarEraserAttributePanel::PresentedRegions() const
{
	std::scoped_lock lock(presentationMutex_);
	return {parts_.panel_.PresentedInteractionBounds(),parts_.menuPanel_.PresentedInteractionBounds(),RECT{}};
}
void BarEraserAttributePanel::Close(BarUISetClass& owner)
{
	owner.barState.eraserAttribute=false;owner.barState.eraserSensitivityOpen=false;pressed_=-1;hovered_=-1;
}
bool BarEraserAttributePanel::Execute(BarUISetClass& owner,int item,std::uint64_t generation)
{
	if (!owner.CanExecuteInputAction("eraser-attribute")) return false;
	std::unique_lock lock(presentationMutex_);
	if(reorderBlocksItems_ || generation!=reorderGeneration_ || !owner.barState.eraserAttribute)return false;
	bool performed=item>=1 && item<=10;
	if(item==0)
	{
		const auto snapshot=Inkeys::Drawing::Draw3::ProductRuntimeSnapshot();
		const auto returnMode=ResolveEraserClearReturnMode(snapshot.completedStrokeKind,returnToSelectionOnClear_);
		const auto publish=clearCommandForTest_?clearCommandForTest_:Inkeys::Drawing::Draw3::PublishProductCommand;
		const auto accepted=publish(Inkeys::Drawing::Draw3::Bridge::CommandType::Clear);
		lock.unlock();
		if(accepted==Inkeys::Drawing::Draw3::Bridge::CommandResult::Accepted)
		{
			// 从有内容的选择进入橡皮时，清空后优先恢复选择，不受期间橡皮笔迹影响。
			if(returnMode==BarEraserClearReturnMode::Selection)ChangeStateModeToSelection();
			else if(returnMode==BarEraserClearReturnMode::Drawing)ChangeStateModeToPen();
			else if(returnMode==BarEraserClearReturnMode::Shape)ChangeStateModeToShape();
			// 最近一次是橡皮时保持当前橡皮模式；只在命令被接受后收起面板。
			Close(owner);
			owner.UpdateRendering();return true;
		}
	}
	else if(IsSize(item))SetGlobalEraserPreference(static_cast<int>(BaseSizePresets[item-1]));
	else if(item==4)SetGlobalEraserPreference(-1,-1,GetAutomaticState(EraserPreferencesSnapshot())!=AutomaticState::On);
	else if(item==5){performed=owner.TryBeginToggle(BarToggleChannel::EraserSensitivity);if(performed)owner.barState.eraserSensitivityOpen=!owner.barState.eraserSensitivityOpen;}
	else if(item>=6 && item<=8)SetGlobalEraserPreference(-1,item-6);
	else if(item==9)Inkeys::UI::Setting::ShowSpeedEraser();
	else if(item==10)
	{
		// 与设置页的手掌橡皮总开关是同一份偏好；其余识别参数保持不变。
		auto palm=PalmEraserPreferencesSnapshot();palm.enabled=!palm.enabled;
		SetPalmEraserPreference(palm);
	}
	if(lock.owns_lock())lock.unlock();
	owner.UpdateRendering(false);
	return performed;
}
bool BarEraserAttributePanel::ResetPointerFeedback()
{
	const bool changed=hovered_>=0 || pressed_>=0;
	hovered_=-1;pressed_=-1;
	return changed;
}
bool BarEraserAttributePanel::Pointer(BarUISetClass& owner,const ExMessage& message,bool cancelled,bool contactPointer,bool* accepted)
{
	if(accepted)*accepted=false;
	std::unique_lock lock(presentationMutex_);
	const auto& f=presented_;
	const auto panelFrame=parts_.panel_.Presented(),menuFrame=parts_.menuPanel_.Presented();
	if(cancelled)
	{
		const bool owned=ResetPointerFeedback();
		lock.unlock();
		if(owned)owner.UpdateRendering(false);
		return owned;
	}
	if(!f.panelVisible && pressed_<0)return false;
	const auto& geometry=f.geometry;const double x=message.x/f.zoom,y=message.y/f.zoom;
	const auto front=owner.panelStack.FrontPanelIf([&](const PanelStackEntry& entry){
		if(entry.id==static_cast<PanelId>(BarPanelId::EraserMenu))return menuFrame.OwnsPoint(message.x,message.y);
		return entry.id==static_cast<PanelId>(BarPanelId::EraserAttribute)&&panelFrame.OwnsPoint(message.x,message.y);
	});
	const bool overMenu=front==static_cast<PanelId>(BarPanelId::EraserMenu);
	const bool inside=front.has_value();
	int hit=-1;
	if(inside && !reorderBlocksItems_)
	{
		const auto clip=overMenu?geometry.menu:geometry.panel;
		for(int step=0;step<(overMenu?4:7);++step)
		{
			const int i=overMenu?6+step:(step<6?step:10);
			if(!IntersectEraserRect(geometry.items[i],clip).Contains(x,y))continue;
			if(IsSize(i))
			{
				const auto circle=geometry.previews[i-1];
				if(!EraserAttributePreviewContains(circle,geometry.shape,geometry.previewCornerRadius,ButtonGapDip*f.panelPose.scale,x,y))continue;
			}
			hit=i;break;
		}
	}
	if(message.message==WM_MOUSEMOVE)
	{
		// 输入只发布目标，悬停/按压动画统一由 Advance 在渲染线程消费。
		const bool hoverChanged=hovered_!=hit;
		hovered_=hit;
		lock.unlock();
		if(hoverChanged)owner.UpdateRendering(false);
		return inside;
	}
	const bool down=message.message==WM_LBUTTONDOWN || message.message==WM_LBUTTONDBLCLK;
	if(down)
	{
		if(owner.barState.eraserSensitivityOpen && !overMenu && hit!=5 && (!reorderBlocksItems_ || !inside))
			owner.barState.eraserSensitivityOpen=false;
		// 必须是面板收到的新Down才能建立动作票据；主栏开栏的那次Up不能落到中央Clear。
		pressed_=inside && owner.barState.eraserAttribute && !cancelled?hit:-1;
		pressGeneration_=reorderGeneration_;
		lock.unlock();
		owner.UpdateRendering(false);return inside;
	}
	if(message.message==WM_LBUTTONUP)
	{
		const int pressed=pressed_;
		const auto generation=pressGeneration_;
		pressed_=-1;
		// 同一整体按钮内跨区释放，仍执行Down时的动作，不改成另一命令。
		const int action=ResolveEraserAttributeRelease(pressed,hit,inside,cancelled);
		lock.unlock();
		if(action>=0)
		{
			if(beforeDispatchForTest_)beforeDispatchForTest_();
			const bool performed=Execute(owner,action,generation);if(accepted)*accepted=performed;
		}
		if(contactPointer)ResetPointerFeedback();
		if(pressed>=0 || contactPointer)owner.UpdateRendering(false);return inside || pressed>=0;
	}
	return inside;
}
// 小尺寸悬停提示：自动粗细（含其展开箭头）与手掌橡皮显示名称；尺寸圆与菜单项（自带文字）不提示。
std::wstring BarEraserAttributePanel::HoverHintText() const
{
	// 面板开合动画期间不提示。
	if(!motion_.panelMotion_.Visible() || motion_.panelMotion_.Active())return {};
	const int item=hovered_.load();
	return item==4||item==5?ButtonLabel(4):item==10?ButtonLabel(10):std::wstring{};
}

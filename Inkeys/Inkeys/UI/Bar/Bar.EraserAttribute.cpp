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
import Inkeys.UI.UI3.AnimationRange;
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
	const double panelDuration=motion.sideSwitch_.Update(switching,static_cast<double>(UiDefaultOperationDur),parentTimeline,dt,speed);
	const UiTimelineClass* panelParent=switching?nullptr:parentTimeline;
	changed|=motion.panelMotion_.Retarget(open && !switching,panelDuration,panelParent);
	changed|=motion.menuMotion_.Retarget(menuOpen && !switching,panelDuration,&motion.panelMotion_.Timeline());
	const double sideSwitchCarryDt=UiSideSwitchPlan::CarryDt(switching,context,motion.panelMotion_);
	changed|=motion.panelMotion_.Advance(context);changed|=motion.menuMotion_.Advance(context);
	// 与绘制属性一致，在一个默认时长的前后半段完成收拢与展开。
	if(switching && !motion.panelMotion_.Visible())
	{
		motion.reorderProgress_.SetDirect(1);
		motion.previousBelow_=targetBelow;motion.previousReversed_=targetReversed;motion.menuSide_=-1;
		motion.sideSwitch_.active=false;
		changed|=motion.panelMotion_.Retarget(open,motion.sideSwitch_.expandDuration);
		changed|=motion.menuMotion_.Retarget(menuOpen,motion.sideSwitch_.expandDuration,&motion.panelMotion_.Timeline());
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
	auto panelFrame=UiResolvePanelFrame(motion.panelMotion_,motion.layout_.panel,input.anchor,BarDrawAttributeCompactWidth);
	panelFrame.pose=UiFitSurfacePose(panelFrame.pose,motion.layout_.panel,input.work);
	auto menuFrame=UiResolvePanelFrame(motion.menuMotion_,motion.layout_.menu,motion.layout_.automatic,
		BarDrawAttributeCompactWidth,&panelFrame);
	menuFrame.pose=UiFitSurfacePose(menuFrame.pose,motion.layout_.menu,input.work);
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
	struct HoverOps
	{
		EraserVisualParts& parts;
		void Enter(int i) const {StartButtonHoverVisual(parts.buttons_[i]);}
		void Leave(int i) const {StopButtonHoverVisual(parts.buttons_[i],false);}
	};
	if(parts.hoverVisual_.Reconcile(requestedHover,HoverOps{parts}))changed=true;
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

static RECT EraserSurfaceBounds(UiRectD rect,double zoom,double scale)
{
	const int padding=static_cast<int>(ceil((ButtonFrameThicknessDip*scale+RenderingAttribute::pointLightDiffuseExtraWidth)*zoom))+RenderingAttribute::dirtyAntialiasPadding;
	return IntegerRect(rect,zoom,padding);
}

static UiRectD EraserHull(UiRectD a,UiRectD b)
{
	return {(std::min)(a.left,b.left),(std::min)(a.top,b.top),(std::max)(a.right,b.right),(std::max)(a.bottom,b.bottom)};
}

// 换序时外壳可能裁窄，菜单横向重新锚定，不能只合并两个已夹取的布局。
static void IncludeEraserOrder(EraserAttributeLayout& target,const EraserAttributeLayout& from,bool interpolateWork)
{
	const double peak=UiPanelOpenProgressRange().maximum;
	const auto sweep=[&](UiRectD a,UiRectD b){
		return EraserHull(a,{std::lerp(a.left,b.left,peak),std::lerp(a.top,b.top,peak),
			std::lerp(a.right,b.right,peak),std::lerp(a.bottom,b.bottom,peak)});
	};
	if(interpolateWork)
	{
		// 工作区的内交集给出最靠内的四条夹取边，起点和回弹端分别可能限制菜单。
		const auto& a=from.work;auto& w=target.work;
		w={(std::max)(a.left,std::lerp(a.left,w.left,peak)),(std::max)(a.top,std::lerp(a.top,w.top,peak)),
			(std::min)(a.right,std::lerp(a.right,w.right,peak)),(std::min)(a.bottom,std::lerp(a.bottom,w.bottom,peak))};
	}
	target.panel=sweep(from.panel,target.panel);
	target.automatic=sweep(from.automatic,target.automatic);
	const double width=(std::max)(from.menu.Width(),std::lerp(from.menu.Width(),target.menu.Width(),peak));
	auto menu=sweep(from.menu,target.menu);
	menu.left=(std::min)(menu.left,target.automatic.left-width/2);
	menu.right=(std::max)(menu.right,target.automatic.right+width/2);
	target.menu=UiFitSurfaceEnvelope(menu,target.work,width,0);
}

static RECT EraserCapacityBounds(const EraserAttributeLayout& layout,double zoom,UiScalarRange parent,
	bool hasMenu,UiScalarRange child,bool reordering=false)
{
	const auto& panel=layout.panel;const auto& work=layout.work;
	const double compact=BarDrawAttributeCompactWidth;
	const auto pose=[&](double p){return UiResolveSurfacePose(panel,layout.anchor,p,compact);};
	const double parentScale=reordering?(std::max)(1.0,parent.maximum):pose(parent.maximum).scale;
	// 换序时外壳中心和紧凑倍率都可能移动。任意点 X 变换后为 A(1-p)+P(p-s)+Xs，
	// A 为锚点、P 为外壳中心；倍率 s 始终在 p 与 1 之间，故取两端可保守覆盖夹取折点。
	const auto orderSweep=[](UiRectD shell,UiRectD anchor,UiRectD points,UiScalarRange progress){
		const auto at=[&](double p,double scale){
			const double dx=(std::abs(1-p)*anchor.Width()+std::abs(p-scale)*shell.Width()+std::abs(scale)*points.Width())/2;
			const double dy=(std::abs(1-p)*anchor.Height()+std::abs(p-scale)*shell.Height()+std::abs(scale)*points.Height())/2;
			const double x=(1-p)*EraserRectCenterX(anchor)+(p-scale)*EraserRectCenterX(shell)+scale*EraserRectCenterX(points);
			const double y=(1-p)*EraserRectCenterY(anchor)+(p-scale)*EraserRectCenterY(shell)+scale*EraserRectCenterY(points);
			return UiRectD{x-dx,y-dy,x+dx,y+dy};
		};
		const auto edge=[&](double p){return EraserHull(at(p,p),at(p,1));};
		return EraserHull(edge(progress.minimum),edge(progress.maximum));
	};
	auto raw=reordering?orderSweep(panel,layout.anchor,panel,parent):
		UiSurfaceEnvelope(panel,layout.anchor,compact,parent);
	const auto start=pose(parent.minimum);
	if(!reordering && start.scale==0.001)raw=EraserHull(raw,start.Apply(panel));
	const auto fitted=UiFitSurfaceEnvelope(raw,work,panel.Width()*parentScale,panel.Height()*parentScale);
	RECT result=EraserSurfaceBounds(fitted,zoom,parentScale);
	if(!hasMenu)return result;

	// 先取子菜单本地包络，再组合父级两端；父子进度独立，不能只取同步开合的对角线。
	const auto& menu=layout.menu;
	const double childScale=reordering?(std::max)(1.0,child.maximum):
		UiResolveSurfacePose(menu,layout.automatic,child.maximum,compact).scale;
	const auto local=reordering?orderSweep(menu,layout.automatic,menu,child):
		UiSurfaceEnvelope(menu,layout.automatic,compact,child);
	auto world=reordering?orderSweep(panel,layout.anchor,local,parent):
		EraserHull(start.Apply(local),pose(parent.maximum).Apply(local));
	if(!reordering && start.scale==0.001)
	{
		// 极宽面板的最小倍率在区间内产生折点。
		const double c=pose(0).scale;
		if(c<1)world=EraserHull(world,pose((0.001-c)/(1-c)).Apply(local));
	}
	// 父级贴边时菜单随之平移，之后还要按自身最大尺寸做第二次适配。
	world.left-=(std::max)(0.0,raw.right-work.right);world.top-=(std::max)(0.0,raw.bottom-work.bottom);
	world.right+=(std::max)(0.0,work.left-raw.left);world.bottom+=(std::max)(0.0,work.top-raw.top);
	const double menuScale=parentScale*childScale;
	const auto bounds=UiFitSurfaceEnvelope(world,work,menu.Width()*menuScale,menu.Height()*menuScale);
	RenderingAttribute::UnionRectInPlace(result,EraserSurfaceBounds(bounds,zoom,menuScale));
	return result;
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
	const auto context=UiAnimationAdvanceContextClass::ForFrame(dt,speed,settleAnimations);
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
	const auto orderTargetWork=input.work;
	AdvanceEraserOrder(motion_,input,switching,context,changed_,active_);
	// 只在实际几何运动期间预约，悬停、选中环和已关闭的子菜单不保留历史峰值。
	capacityBounds_={};motionBounds_={};
	const bool reordering=!switching && !motion_.reorderProgress_.IsSame();
	if(motion_.panelMotion_.Visible() && (motion_.panelMotion_.Active() || motion_.menuMotion_.Active() || reordering))
	{
		auto layout=motion_.layout_;
		layout.anchor=input.anchor;layout.work=input.work;
		const auto parentMotion=motion_.panelMotion_.MotionRange();
		const auto childMotion=motion_.menuMotion_.MotionRange();
		const bool hasMenu=motion_.menuMotion_.Visible();
		motionBounds_=EraserCapacityBounds(layout,zoom,parentMotion,hasMenu,childMotion);
		if(reordering)
		{
			auto orderTarget=input;orderTarget.work=orderTargetWork;
			layout=ResolveEraserAttributeLayout(orderTarget);
			// 换序以真实起点、目标和回弹端重新夹取菜单。资源另留跨槽位和倍率变化的余量。
			const auto& from=motion_.reorderStart_;
			auto peak=layout;
			const double t=UiPanelOpenProgressRange().maximum;
			if(motion_.interpolateReorderWork_)
			{
				const auto& a=from.work;auto& b=peak.work;
				b={std::lerp(a.left,b.left,t),std::lerp(a.top,b.top,t),std::lerp(a.right,b.right,t),std::lerp(a.bottom,b.bottom,t)};
			}
			InterpolateEraserOrder(from,peak,t);
			for(const auto& sample:{from,layout,peak})
				RenderingAttribute::UnionRectInPlace(motionBounds_,EraserCapacityBounds(sample,zoom,parentMotion,hasMenu,childMotion));
			IncludeEraserOrder(layout,from,motion_.interpolateReorderWork_);
		}
		// 子菜单展开时父级可能已静止，但下一次关闭会同时收起两级，须提前计入父级回弹。
		auto parentRange=motion_.panelMotion_.ReservationRange();
		if(motion_.menuMotion_.Visible())
		{
			parentRange.minimum=(std::min)(parentRange.minimum,UiPanelBounceProgressRange().minimum);
			parentRange.maximum=(std::max)(parentRange.maximum,UiPanelReversalPeak());
		}
		capacityBounds_=EraserCapacityBounds(layout,zoom,parentRange,
			motion_.menuMotion_.Visible(),motion_.menuMotion_.ReservationRange(),reordering);
		if(switching && open)
		{
			// 新侧以实时工作区和新顺序重新选菜单侧，旧侧继续沿用锁定的布局。
			currentInput.below=targetBelow;currentInput.reversed=targetReversed;
			// 左右换向时入口仍沿主栏关键帧移动。按最终按钮姿态同时预测新侧，覆盖夹取、取整后的菜单边缘。
			const auto& button=anchor->button;
			const double left=root->x.val+main->x.tar-main->w.tar/2;
			const double top=root->y.val+main->y.tar-main->h.tar/2;
			const double x=left+button.x.tar,y=top+button.y.tar;
			currentInput.main={left,top,left+main->w.tar,top+main->h.tar};
			currentInput.anchor={x-button.w.tar/2,y-button.h.tar/2,x+button.w.tar/2,y+button.h.tar/2};
			const auto target=ResolveEraserAttributeLayout(currentInput);
			const auto opening=UiPanelOpenProgressRange();
			auto destination=EraserCapacityBounds(target,zoom,opening,menuOpen,opening);
			if(targetReversed!=motion_.previousReversed_ && menuOpen)InflateRect(&destination,0,1);
			RenderingAttribute::UnionRectInPlace(motionBounds_,destination);
			const UiScalarRange range{UiPanelBounceProgressRange().minimum,UiPanelReversalPeak()};
			RenderingAttribute::UnionRectInPlace(capacityBounds_,EraserCapacityBounds(target,zoom,range,menuOpen,range));
		}
	}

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
	return RegisterEraserVisuals(parts_,registry,context);
}

// 实栏与组件页预览共用的成员登记；lifted 为预览拖放抓起项（实栏不传），跳过条件与 DrawEraserVisuals 一致。
bool Inkeys::UI::Bar::RegisterEraserVisuals(EraserVisualParts& parts,VisualDirtyRegistry& registry,const BarPanelVisualContext& context,
	std::function<std::optional<EraserAttributeItem>()> lifted)
{
	if(!parts.initialized_)return false;
	const auto isLifted=[lifted](EraserAttributeItem item){return lifted&&lifted()==item;};
	const VisualSamplerContext sampler{context.zoom,context.map,{}};
	const auto writeRect=[](VisualStateWriter& out,const EraserAttributeRect& r){out.Real(r.left);out.Real(r.top);out.Real(r.right);out.Real(r.bottom);};
	// 主面板与灵敏度菜单各自整体合成（透明度层 + 裁剪），作为两个组；Draw 在主面板不可见时整体跳过。
	const auto panel=registry.AddGroup([&parts,writeRect,context](VisualGroupSample& out)
		{
			out.visible=parts.initialized_&&parts.frame_.panelVisible;if(!out.visible)return;
			if(context.mappingState)context.mappingState(out.state);
			out.state.Real(parts.panel_.Opacity());writeRect(out.state,parts.frame_.geometry.panel);out.state.Real(parts.frame_.panelPose.scale);
		});
	const auto menu=registry.AddGroup([&parts,writeRect,context](VisualGroupSample& out)
		{
			out.visible=parts.initialized_&&parts.frame_.panelVisible&&parts.frame_.menuVisible;if(!out.visible)return;
			if(context.mappingState)context.mappingState(out.state);
			out.state.Real(parts.menuPanel_.Opacity());writeRect(out.state,parts.frame_.geometry.menu);out.state.Real(parts.frame_.menuPose.scale);
		});
	(void)registry.Add(panel,MakeVisualSampler(parts.surface_,sampler),"eraser.surface");
	for(int i:{0,4,10})
		(void)registry.Add(panel,[isLifted,i,inner=MakeButtonVisualSampler(parts.buttons_[i],sampler)](VisualSample& out)
			{if(!isLifted(static_cast<EraserAttributeItem>(i)))inner(out);},"eraser.button"+std::to_string(i));
	// 抓起固定分割线槽（None）时只画固定分割线。
	for(size_t i=0;i<parts.dividers_.size();++i)
		(void)registry.Add(panel,[&parts,isLifted,i,inner=MakeVisualSampler(parts.dividers_[i],sampler)](VisualSample& out)
			{if(!isLifted(EraserAttributeItem::None)||i==parts.frame_.geometry.fixedDividerIndex)inner(out);},"eraser.divider");
	// 尺寸预览：像素全部裁剪在 previewClips 内，包络直接取裁剪矩形；位图在绘制时懒创建，身份写入易变段。
	for(size_t i=0;i<3;++i)
		(void)registry.Add(panel,[&parts,i,context,writeRect,isLifted](VisualSample& out)
			{
				if(isLifted(static_cast<EraserAttributeItem>(i+1)))return;
				const auto& g=parts.frame_.geometry;const double zoom=context.zoom?context.zoom():1.0;
				const RECT clip=IntegerRect(g.previewClips[i],zoom,1);
				out.visible=clip.right>clip.left&&clip.bottom>clip.top;if(!out.visible)return;
				out.bounds=context.map?context.map(clip):clip;
				auto& state=out.state;state.Real(zoom);writeRect(state,g.previewClips[i]);writeRect(state,g.previews[i]);
				state.Real(parts.circlePress_[i].val);state.Int(static_cast<int>(g.shape));
				state.Int(static_cast<int>(parts.previewPattern_));state.Int(static_cast<int>(parts.previewTheme_));
				state.Real(parts.previewDiametersPx_[i]);state.Real(parts.previewDpiScale_);
				WriteVisualState(state,parts.circleSelectionRings_[i]);WriteVisualState(state,parts.circles_[i]);
				state.BeginVolatile();
				state.UInt(reinterpret_cast<std::uintptr_t>(parts.previewBitmaps_[i].Get()));state.Real(parts.previewRasterHalfWidths_[i]);
				state.EndVolatile();
			},"eraser.preview"+std::to_string(i));
	// 自动粗细按钮内部的分割线与箭头：随按钮 4 的按压缩放绕整个按钮中心缩放（回弹峰值约 1.005，被外扩覆盖）。
	(void)registry.Add(panel,[&parts,context,isLifted](VisualSample& out)
		{
			if(isLifted(EraserAttributeItem::Automatic))return;
			const double zoom=context.zoom?context.zoom():1.0;
			RECT bounds{};bool visible=false;
			if(IsVisuallyDrawn(parts.automaticDivider_)){visible=true;RenderingAttribute::UnionRectInPlace(bounds,RenderingAttribute::GetWeigetRect(parts.automaticDivider_,zoom));}
			if(IsVisuallyDrawn(parts.automaticArrow_)){visible=true;RenderingAttribute::UnionRectInPlace(bounds,RenderingAttribute::GetWeigetRect(parts.automaticArrow_,zoom));}
			out.visible=visible;if(!visible)return;
			Inkeys::UI::UI3::Detail::GrowForPress(bounds,parts.buttons_[4].pressScale.val);
			out.bounds=context.map?context.map(bounds):bounds;
			out.state.Real(zoom);out.state.Real(parts.buttons_[4].pressScale.val);
			WriteVisualState(out.state,parts.automaticDivider_);WriteVisualState(out.state,parts.automaticArrow_);
		},"eraser.automatic-decoration");
	(void)registry.Add(menu,MakeVisualSampler(parts.menu_,sampler),"eraser.menu");
	(void)registry.Add(menu,MakeVisualSampler(parts.title_,sampler),"eraser.menu-title");
	for(int i:{6,7,8,9})(void)registry.Add(menu,MakeButtonVisualSampler(parts.buttons_[i],sampler),"eraser.button"+std::to_string(i));
	return true;
}

void BarEraserAttributePanel::UpdatePanelFrame()
{
	const auto set=[&](Panel& panel,EraserAttributeRect r,double scale,bool visible){
		const double radius=BarMainBarCornerRadiusDip*scale;
		panel.SetCandidate(EraserSurfaceBounds(r,parts_.zoom_,scale),{{r.left,r.top,r.right,r.bottom},radius,radius,PanelHitGeometry::RoundedWithPixelTolerance,parts_.zoom_},visible);
	};
	set(parts_.panel_,parts_.frame_.geometry.panel,parts_.frame_.panelPose.scale,parts_.frame_.panelVisible);
	set(parts_.menuPanel_,parts_.frame_.geometry.menu,parts_.frame_.menuPose.scale,parts_.frame_.menuVisible);
}
RECT BarEraserAttributePanel::MotionBounds() const noexcept { return motionBounds_; }
RECT BarEraserAttributePanel::CapacityBounds() const { return capacityBounds_; }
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
bool BarEraserAttributePanel::Execute(BarUISetClass& owner,int item,std::uint64_t generation,bool direct)
{
	if (!owner.CanExecuteInputAction("eraser-attribute")) return false;
	std::unique_lock lock(presentationMutex_);
	if(!direct && (reorderBlocksItems_ || generation!=reorderGeneration_ || !owner.barState.eraserAttribute))return false;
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
namespace
{
	// 插件看到的按钮：列表、键与面板内的按钮编号。
	struct EraserPluginItem { const char* list; const char* key; int item; };
	constexpr std::array<EraserPluginItem,11> EraserPluginItems{{
		{"eraser.sizes","Small",1},{"eraser.sizes","Medium",2},{"eraser.sizes","Large",3},
		{"eraser.actions","Clear",0},{"eraser.actions","Automatic",4},{"eraser.actions","Palm",10},{"eraser.actions","SensitivityMenu",5},
		{"eraser.sensitivity","Low",6},{"eraser.sensitivity","Medium",7},{"eraser.sensitivity","High",8},{"eraser.sensitivity","Settings",9},
	}};
}
void BarEraserAttributePanel::AppendPluginElements(BarUISetClass& owner,bool eraserTool,bool usable,Inkeys::Plugin::UiElementSet& set) const
{
	const bool open=owner.barState.eraserAttribute && eraserTool && !owner.barState.fold;
	const bool menuOpen=open && owner.barState.eraserSensitivityOpen;
	if(open)set.openPanels|=Inkeys::Plugin::UiPanelEraser;
	const auto preferences=EraserPreferencesSnapshot();
	const bool automatic=GetAutomaticState(preferences)==AutomaticState::On;
	for(const auto& entry:EraserPluginItems)
	{
		const int item=entry.item;
		const bool menu=item>=6 && item<=9;
		bool selected=false;
		if(IsSize(item))selected=preferences.baseSize==BaseSizePresets[item-1];
		else if(item==4)selected=automatic;
		else if(item==5)selected=menuOpen;
		else if(item==10)selected=PalmEraserPreferencesSnapshot().enabled;
		else if(item>=6 && item<=8)selected=static_cast<int>(preferences.sensitivity)==item-6;
		// 灵敏度菜单的入口只用来展开下一层，要求面板已经展开。
		AddPluginElement(set,entry.list,entry.key,ButtonLabel(item),menu?menuOpen:open,usable && eraserTool && (item!=5 || open),selected);
	}
}
bool BarEraserAttributePanel::ExecutePlugin(BarUISetClass& owner,std::string_view id)
{
	for(const auto& entry:EraserPluginItems)
		if(id==std::string(entry.list)+"/"+entry.key)
		{
			if(entry.item==5 && !owner.CanBeginToggle(BarToggleChannel::EraserSensitivity))return false;
			return Execute(owner,entry.item,0,true);
		}
	return false;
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
			// 认定点击即激活反馈；Execute 是否执行成功不影响反馈。
			Inkeys::UI::UI3::NotifyActivation();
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

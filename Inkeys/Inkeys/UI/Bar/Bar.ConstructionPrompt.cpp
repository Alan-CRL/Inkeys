module;
#include "../../../IdtMain.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <cstdint>
#include <optional>
#include "../../../IdtState.h"
#include "../../../IdtI18n.h"
#include "../../../IdtI18nKeys.g.h"
#include "../../Drawing/Draw3/Draw3.Bridge.h"
#include "../../Drawing/Draw3/Draw3.ShapeInteraction.h"
#include <d2d1_1helper.h>
#include <algorithm>
#include <cmath>
module Inkeys.UI.Bar;
import :Main;
import :Scene;
import :Layout;
import :Theme;
import Inkeys.UI.UI3;
import Inkeys.UI.UI3.Material;
import Inkeys.UI.UI3.AnimationRange;
import Inkeys.UI.Bar.BottomDock;

using namespace Inkeys::UI::UI3;
using namespace Inkeys::UI::Bar;
using namespace Inkeys::Drawing::Draw3;
using namespace draw3::shapes;
extern const double BarUiDividerRadius;
extern const double BarUiDividerCursorLightIntensity;
namespace
{
	// 只调整视觉顺序，动作索引继续保持稳定。
	constexpr int PromptCount=4; // 按钮数量
	constexpr std::array<int,PromptCount> PromptOrder{0,1,3,2};
	constexpr std::array<ShapeUiActionKind,PromptCount> PromptActions{ShapeUiActionKind::ConstructionBack,
		ShapeUiActionKind::ConstructionForward,ShapeUiActionKind::ConstructionComplete,ShapeUiActionKind::ConstructionCancel};
	std::wstring PromptStepDescription(const ConstructionStatus& status)
	{
		const auto& keys=I18nKey.UI.Bar.ShapeConstruction;
		if(GetToolCapabilities(status.preset).points)return I18n::getWOr(keys.NextVertex,L"落笔确定下一顶点");
		const bool first=status.confirmedSteps==0;
		if(status.preset==PresetKind::Arc||status.preset==PresetKind::Sector)
			return first?I18n::getWOr(keys.RadiusStep,L"确定圆心与半径"):I18n::getWOr(keys.SweepStep,L"确定圆弧范围");
		return first?I18n::getWOr(keys.BaseStep,L"确定底面"):I18n::getWOr(keys.HeightStep,L"确定高度");
	}
	std::wstring PromptFormat(std::wstring format,uint32_t count,const std::wstring& description)
	{
		for(const auto& replacement:std::array<std::pair<std::wstring,std::wstring>,2>{{{L"{0}",std::to_wstring(count)},{L"{1}",description}}})
		{
			size_t at=0;
			while((at=format.find(replacement.first,at))!=std::wstring::npos)
			{format.replace(at,replacement.first.size(),replacement.second);at+=replacement.second.size();}
		}
		return format;
	}
	std::wstring PromptLabel(const ConstructionStatus& status)
	{
		const auto& keys=I18nKey.UI.Bar.ShapeConstruction;const auto description=PromptStepDescription(status);
		if(status.totalSteps)return PromptFormat(I18n::getWOr(keys.StepFormat,L"第 {0} 步 · {1}"),status.step,description);
		if(!status.confirmedSteps)return description;
		return PromptFormat(I18n::getWOr(keys.PointCountFormat,L"已确定 {0} 个点 · {1}"),status.confirmedSteps,description);
	}
	int PromptOutset(double zoom,double scale)
	{return static_cast<int>(std::ceil(ThemeMaterial::SurfaceShadowOutsetDip*zoom*scale))+RenderingAttribute::dirtyAntialiasPadding;}
	RECT PromptPixels(EraserAttributeRect r,double z,int pad=0)
	{return {static_cast<LONG>(std::floor(r.left*z))-pad,static_cast<LONG>(std::floor(r.top*z))-pad,static_cast<LONG>(std::ceil(r.right*z))+pad,static_cast<LONG>(std::ceil(r.bottom*z))+pad};}
}
void BarConstructionPrompt::Initialize(UIRendering& renderer)
{
	if(initialized_)return;
	panel_.BindFrame(surface_);
	surface_.Initialization(0,0,1,1,6,6,ButtonFrameThicknessDip,GetThemeColor(ThemeModeEnum::Dark,ThemeColorEnum::Surface),GetThemeColor(ThemeModeEnum::Dark,ThemeColorEnum::SurfaceFrame));
	surface_.enable.Initialization(true);surface_.pct.SetDirect(BarMainBarFillOpacity);surface_.framePct.emplace(BarMainBarFrameOpacity);surface_.frameLightPct.emplace(BarMainBarFrameOpacity);
	surface_.themeSurface=surface_.residentSurface=true;surface_.lightFillOpacityScale=ThemeMaterial::LightResidentSurfaceOpacityScale;
	surface_.frameRendering=UiFrameRenderingEnum::PointLight;surface_.frameLightColor=UiFrameLightColorEnum::PenWhenDrawing;
	surface_.framePrimaryLightEnabled=true;surface_.frameCursorLightIntensityScale=1.0;
	label_.Initialization(0,0,200,ButtonOneSideDip,L"",13,GetThemeColor(ThemeColorEnum::TextPrimary));label_.enable.Initialization(true);
	ringLabel_.Initialization(0,0,24,24,L"",9.5,GetThemeColor(ThemeColorEnum::TextPrimary));ringLabel_.enable.Initialization(true);
	divider_=std::make_shared<BarButtonClass>();divider_->preset=BarButtonPresetEnum::Divider;divider_->size=ButtonSizeEnum::oneTwo;divider_->hide=false;
	divider_->button.Initialization(0,0,1,ButtonOneSideDip-4,BarUiDividerRadius,BarUiDividerRadius,ButtonFrameThicknessDip,GetThemeColor(ThemeColorEnum::Divider),GetThemeColor(ThemeColorEnum::Divider));
	divider_->button.enable.Initialization(true);divider_->button.pct.SetDirect(.30);divider_->button.framePct.emplace(0);divider_->button.frameLightPct.emplace(1);
	divider_->button.frameRendering=UiFrameRenderingEnum::PointLight;divider_->button.framePrimaryLightEnabled=false;divider_->button.frameCursorLightIntensityScale=BarUiDividerCursorLightIntensity;
	divider_->icon.enable.Initialization(false);divider_->name.enable.Initialization(false);
	std::vector<std::shared_ptr<BarButtonClass>> list{divider_};
	const std::array<const wchar_t*,4> resources{L"BARSTEPBACK",L"BARSTEPFORWARD",L"FLUENTCHECKMARK12FILLED",L"BARCLOSESMALL"};
	for(size_t i=0;i<buttons_.size();++i)
	{
		auto& p=buttons_[i];p=std::make_shared<BarButtonClass>();p->hide=false;p->size=ButtonSizeEnum::oneOne;
		p->button.Initialization(0,0,ButtonOneSideDip,ButtonOneSideDip,4,4,1,GetThemeColor(ThemeColorEnum::PressedFill),GetThemeColor(ThemeColorEnum::SurfaceFrame));
		p->button.enable.Initialization(true);p->button.pct.SetDirect(0);p->button.framePct.emplace(0);p->button.frameLightPct.emplace(0);
		p->icon.Initialization(0,0,GetThemeColor(ThemeColorEnum::TextPrimary),GetThemeColor(ThemeColorEnum::TextPrimary));p->icon.enable.Initialization(true);p->icon.InitializationFromResource(L"UI",resources[i]);
		p->name.Initialization(0,0,0,0,L"",13,GetThemeColor(ThemeColorEnum::TextPrimary));p->name.enable.Initialization(false);
		// SVG载荷准备后再解析OneOne槽，避免首次图标宽高为零。
		ConfigureButtonVisualTargets(renderer, *p,ButtonVisualLayoutKind::StandardOneOne,0,1,true);
	}
	for(const auto i:PromptOrder)list.push_back(buttons_[i]);
	list_.Replace(std::move(list));initialized_=true;
}
bool BarConstructionPrompt::Advance(BarUISetClass& owner,std::shared_ptr<const ShapeUiSnapshot> snapshot,double dt,double speed,double zoom,RECT workArea,POINT origin,double rigidX,double rigidY,const UiTimelineClass* parentTimeline,bool settleAnimations)
{
	Initialize(owner.spec);changed_=false;motionBounds_={};
	const bool open=snapshot&&snapshot->construction.active&&snapshot->construction.totalSteps!=1;
	panel_.SetExternalState(open,opacity_.val,(std::clamp)(static_cast<double>(opacity_.val),0.,1.));
	const bool hidden=opacity_.val<=.000001;const bool opening=open&&opacity_.tar==0;
	const auto curve=open?UiCurveEnum::EaseOutBack:UiCurveEnum::EaseInBack;
	const UiCurveSpecClass visibilityCurve{curve,curve,0,false};
	opacity_.SetTar(open?1:0,.4,std::nullopt,false,visibilityCurve);
	const auto anim=UiAnimationAdvanceContextClass::ForFrame(dt,speed,settleAnimations);
	bool active=false;const auto advance=[&](auto& v){const auto r=UiAdvanceAnimation(v,anim);changed_|=r.changed;active|=r.active;};
	if(!open&&hidden&&opacity_.IsSame())
	{
		changed_|=frame_.visible;frame_.visible=frame_.input=false;visible_=false;hovered_=pressed_=-1;UpdatePanelFrame(open);return changed_;
	}
	const auto root=owner.superellipseMap[BarUISetSuperellipseEnum::MainButton];const auto main=owner.shapeMap[BarUISetShapeEnum::MainBar];
	if(!root||!main)return false;
	root->UpInh({root->x.val-root->w.val/2,root->y.val-root->h.val/2});main->Inherit(UiInheritEnum::Center,*root);
	if(open)
	{
		if(frame_.identity.session!=snapshot->identity.session){hovered_=pressed_=-1;}
		status_=snapshot->construction;
	}
	// 完成后快照会切到编辑会话；先按原构造身份接收完成沿，再锁存到退场结束。
	if(!open&&snapshot&&snapshot->construction.finished
		&&snapshot->completedConstructionSession==frame_.identity.session)status_.finished=true;
	const auto status=status_;
	const bool points=GetToolCapabilities(status.preset).points;
	if(open){desiredLabel_=PromptLabel(status);desiredRingLabel_=status.totalSteps?std::to_wstring(status.step)+L"/"+std::to_wstring(status.totalSteps):L"";}
	const double workLeft=(workArea.left-origin.x)/zoom-rigidX,workRight=(workArea.right-origin.x)/zoom-rigidX;
	const double available=(std::max)(80.,workRight-workLeft-10);
	const double textLeft=status.totalSteps?41.:12.;
	const double measured=owner.spec.MeasureText(desiredLabel_,13,DWRITE_FONT_WEIGHT_BOLD).width;
	const std::array<bool,4> wanted{true,true,points,true};
	const bool contact=snapshot&&snapshot->constructionContactActive;
	const std::array<bool,4> enabled{!contact&&status.canBack,!contact&&status.canForward,!contact&&status.canComplete,!contact};
	unsigned state=points?1u:0u;for(size_t i=0;i<4;++i){buttons_[i]->hide=!wanted[i];if(enabled[i])state|=2u<<i;}
	const auto layout=ResolveBarButtonListLayout(list_.Snapshot(),BarButtonListLayoutKind::SingleRow);
	const bool stacked=textLeft+measured+5+layout.width>available;
	const int capacity=(std::max)(1,(std::min)(4,static_cast<int>((available-5)/(ButtonOneSideDip+5))));
	// 两个终结按钮作为一对换行，窄窗口也不能把勾移到叉的下一行。
	const int columns=points?(capacity>=4?4:2):capacity;
	const double desiredTextWidth=(std::min)(measured,(std::max)(0.,available-textLeft-(stacked?5.:5+layout.width)));
	const double targetChrome=stacked?available-desiredTextWidth:textLeft+5+layout.width;
	const double targetHeight=stacked?42.5+std::ceil((points?4.:3.)/columns)*37.5:42.5;
	if(hidden || settleAnimations)
	{
		label_.SetStringImmediate(desiredLabel_);ringLabel_.SetStringImmediate(desiredRingLabel_);textWidth_.SetDirect(desiredTextWidth);
		textTransition_=false;contentPhase_=BarBottomDockIndicatorContentPhase::Stable;
	}
	else
	{
		if(textTransition_&&label_.content.GetVal()==desiredLabel_&&label_.contentPct==1.&&label_.contentScale==1.)textTransition_=false;
		const auto startWidth=[&](double target,BarBottomDockIndicatorContentPhase phase){textWidth_.SetTar(target,.4);contentPhase_=phase;};
		const auto swap=[&]()
		{
			if(label_.content.GetVal()==desiredLabel_&&!textTransition_)return;
			if(!anim.animationEnabled){label_.SetStringImmediate(desiredLabel_);ringLabel_.SetStringImmediate(desiredRingLabel_);textWidth_.SetDirect(desiredTextWidth);textTransition_=false;contentPhase_=BarBottomDockIndicatorContentPhase::Stable;return;}
			textTransition_=label_.TransitionToString(desiredLabel_,.4,.5,.8)||textTransition_;
			ringLabel_.TransitionToString(desiredRingLabel_,.4,.5,.8);contentPhase_=BarBottomDockIndicatorContentPhase::SwappingText;
		};
		AdvanceBarIndicatorContent(contentPhase_,textWidth_,static_cast<double>(textWidth_.val),desiredTextWidth,
			label_.content.GetVal()==desiredLabel_&&!textTransition_,[&]{return label_.content.GetVal()==desiredLabel_;},startWidth,swap);
	}
	advance(textWidth_);
	// 显隐、禁用与面板留白加入同一0.4秒批次，中途变化可接续剩余时间。
	const bool layoutChanged=state!=buttonState_||width_.tar!=targetChrome||height_.tar!=targetHeight;
	if(layoutChanged&&!hidden)
	{
		if(parentTimeline&&parentTimeline->CanJoin())layoutTimeline_=*parentTimeline;
		else if(!layoutTimeline_.CanJoin())layoutTimeline_.Restart(.4);
	}
	const double duration=layoutTimeline_.IsActive()?layoutTimeline_.GetRemainingDuration():.4;
	const double phase=layoutTimeline_.IsActive()?layoutTimeline_.GetProgress():0.;
	const UiCurveSpecClass layoutCurve{UiCurveEnum::EaseInOutCubic,UiCurveEnum::EaseInOutCubic,phase,phase>0};
	if(hidden){width_.SetDirect(targetChrome);height_.SetDirect(targetHeight);}
	else{width_.SetTar(targetChrome,duration,std::nullopt,layoutChanged,layoutCurve);height_.SetTar(targetHeight,duration,std::nullopt,layoutChanged,layoutCurve);}
	advance(width_);advance(height_);advance(opacity_);
	const double panelWidth=width_.val+textWidth_.val,panelHeight=height_.val;
	// 手动收起只改变锚点，不能结束构造提示；展开时以主按钮和主栏可见并集定位。
	const double rootLeft=root->inhX,rootRight=rootLeft+root->w.val,rootTop=root->inhY,rootBottom=rootTop+root->h.val;
	// 折叠时主栏逐帧收拢到主按钮内，始终取可见并集即可连续过渡，不能按折叠状态切换锚点。
	const double anchorLeft=(std::min)(rootLeft,static_cast<double>(main->inhX));
	const double anchorRight=(std::max)(rootRight,main->inhX+main->w.val);
	const double anchorTop=(std::min)(rootTop,static_cast<double>(main->inhY));
	const double anchorBottom=(std::max)(rootBottom,main->inhY+main->h.val);
	const double targetWidth=targetChrome+desiredTextWidth;
	const double workTop=(workArea.top-origin.y)/zoom-rigidY;double workBottom=(workArea.bottom-origin.y)/zoom-rigidY;
	// 与居中底栏提示相同的嵌入深度：提示条半高压入主栏边缘；空间不足翻到主栏下方时同样向上压入。
	// 小尺寸不再嵌入：embed 取负的属性窗间隙，上方 = 主栏上沿 - 间隙 - 高度，翻到下方 = 主栏下沿 + 间隙。
	const bool compactSize=NormalizeBarSizeMode(owner.barStyle.appliedSizeMode.load(std::memory_order_acquire))==BarSizeMode::Compact;
	const double embed=compactSize?-ResolveBarSizeMetrics(BarSizeMode::Compact).attachedGap:BarBottomDockIndicatorHeightDip/2;
	// 位置继承主栏：锚点直接取本帧主栏与凸起的实际位置，left_/top_ 只保存相对锚点的偏移。
	// 收起、展开与凸起长出时偏移不变，提示条与主栏逐帧同步，不会形成滞后的第二条曲线。
	const double growth=owner.stowTab.Growth();
	const double anchorX=(anchorLeft+anchorRight)/2;
	const double anchorY=std::lerp(anchorTop+embed,anchorTop-main->topTab.height-BarStowPromptGapDip,growth);
	const double targetLeft=(std::clamp)(anchorX-targetWidth/2,workLeft+5,(std::max)(workLeft+5,workRight-targetWidth-5));
	const double above=anchorY-targetHeight;
	// 依附凸起时允许随收起线靠近屏幕底边，不能被工作区下沿夹高而拉开间距。
	if(growth>0)workBottom=(std::max)(workBottom,anchorY+5);
	const double targetTop=(std::clamp)(above>=workTop+5?above:anchorBottom-embed,workTop+5,(std::max)(workTop+5,workBottom-targetHeight-5));
	if(opening&&hidden){left_.SetDirect(targetLeft-anchorX);top_.SetDirect(targetTop-anchorY);}
	else{left_.SetTar(targetLeft-anchorX,.4);top_.SetTar(targetTop-anchorY,.4);}advance(left_);advance(top_);
	// 偏移追上目标前锚点可能先移动：出图与命中位置同样留在工作区内。
	const double left=(std::clamp)(anchorX+left_.val,workLeft+5,(std::max)(workLeft+5,workRight-panelWidth-5));
	const double top=(std::clamp)(anchorY+top_.val,workTop+5,(std::max)(workTop+5,workBottom-panelHeight-5));
	changed_|=frame_.visible&&(frame_.panel.left!=left||frame_.panel.top!=top);
	Frame next;next.identity=snapshot?snapshot->identity:frame_.identity;next.zoom=zoom;
	next.scale=(std::max)(0.,static_cast<double>(opacity_.val));next.opacity=(std::clamp)(next.scale,0.,1.);next.visible=next.opacity>.000001;
	next.ring=open?status.totalSteps>1:frame_.ring;
	next.panel={left,top,left+panelWidth,top+panelHeight};
	const double cx=(next.panel.left+next.panel.right)/2,cy=(next.panel.top+next.panel.bottom)/2;
	next.visualPanel={cx-panelWidth*next.scale/2,cy-panelHeight*next.scale/2,cx+panelWidth*next.scale/2,cy+panelHeight*next.scale/2};
	// 文字换入与外壳动画可错峰。入场首帧同时覆盖目标文字、位置和缩放回弹。
	if(!opacity_.IsSame()||!left_.IsSame()||!top_.IsSame()||!width_.IsSame()||!height_.IsSame()
		||!textWidth_.IsSame()||textTransition_)
	{
		auto x=UiPredictRange(left_),y=UiPredictRange(top_);
		// 锚点自身也可能在动（折叠、换边）：同时覆盖当前与目标锚点。
		const double rootX=root->x.tar,mainLeft=rootX+main->x.tar-main->w.tar/2;
		const double finalX=((std::min)(rootX-root->w.tar/2,mainLeft)+(std::max)(rootX+root->w.tar/2,mainLeft+main->w.tar))/2;
		x.minimum+=(std::min)(anchorX,finalX);x.maximum+=(std::max)(anchorX,finalX);y.minimum+=anchorY;y.maximum+=anchorY;
		const double w=UiPredictRange(width_).maximum+(std::max)(UiPredictRange(textWidth_).maximum,desiredTextWidth);
		const double h=UiPredictRange(height_).maximum;
		const double peak=(std::max)(1.,UiPredictRange(opacity_).maximum);
		const double dx=w*(peak-1)/2,dy=h*(peak-1)/2;
		motionBounds_=PromptPixels({x.minimum-dx,y.minimum-dy,x.maximum+w+dx,y.maximum+h+dy},zoom,PromptOutset(zoom,peak));
	}
	next.input=open&&opacity_.IsSame()&&left_.IsSame()&&top_.IsSame()&&width_.IsSame()&&height_.IsSame()&&textWidth_.IsSame();
	surface_.x.SetDirect(left);surface_.y.SetDirect(top);surface_.w.SetDirect(panelWidth);surface_.h.SetDirect(panelHeight);surface_.UpInh({left,top});surface_.lightMaterial=main->lightMaterial;
	const auto join=[&](const auto& r){changed_|=r.changed;active|=r.active;};
	join(AdvanceShapeVisual(surface_,{dt,speed,anim.animationEnabled}));
	label_.x.SetDirect(textLeft+textWidth_.val/2);label_.y.SetDirect(21.25);label_.w.SetDirect(textWidth_.val);label_.color.SetTar(GetThemeColor(ThemeColorEnum::TextPrimary));
	ringLabel_.x.SetDirect(21);ringLabel_.y.SetDirect(21.25);ringLabel_.color.SetTar(GetThemeColor(ThemeColorEnum::TextPrimary));
	join(AdvanceWordVisual(label_,{dt,speed,anim.animationEnabled}));join(AdvanceWordVisual(ringLabel_,{dt,speed,anim.animationEnabled}));
	const double progress=status.totalSteps?static_cast<double>(status.step?status.step-1:0)/status.totalSteps:0.;
	const double ringTarget=!open&&status.finished?1.:progress;
	if(open||ringTarget!=ringProgress_.tar)
	{
		if(hidden&&open)ringProgress_.SetDirect(ringTarget);
		else ringProgress_.SetTar(ringTarget,!open&&status.finished?.24:.4,std::nullopt,false,{UiCurveEnum::EaseOutCubic,UiCurveEnum::EaseOutCubic,0,false});
	}
	advance(ringProgress_);
	const auto& keys=I18nKey.UI.Bar.ShapeConstruction;
	next.accessibleNames={IW(keys.BackName),IW(keys.ForwardName),IW(keys.CompleteName),IW(keys.CancelName)};
	next.tooltips={IW(keys.BackTooltip),IW(keys.ForwardTooltip),IW(keys.CompleteTooltip),IW(keys.CancelTooltip)};
	int visibleIndex=0;const int hoverTarget=static_cast<int>(hovered_);
	// 已施加目标只认已启用按钮（不看 wanted）；不可见按钮作为已施加目标时每帧离开、恢复后不补进入。
	// 计划在各按钮 Retarget 之后执行，循环后提交，保持原顺序。
	const int requestedHover=hoverTarget>=0&&enabled[hoverTarget]?hoverTarget:-1;
	const auto hoverPlan=hoverVisual_.Prepare(requestedHover,[&](int i){return static_cast<bool>(wanted[i]);});
	for(int order=0;order<4;++order)
	{
		const int i=PromptOrder[order];
		auto& b=*buttons_[i];b.name.SetStringImmediate(next.accessibleNames[i]);b.state->state=enabled[i]?WidgetState::None:WidgetState::Disable;
		const auto& placement=layout.placements[order+1];
		const double targetX=stacked?5+ButtonOneSideDip/2+(visibleIndex%columns)*37.5:placement.x;
		const double targetY=stacked?42.5+ButtonOneSideDip/2+(visibleIndex/columns)*37.5:21.25;
		if(wanted[i])++visibleIndex;
		if(hidden){x_[i].SetDirect(targetX);y_[i].SetDirect(targetY);}
		else{x_[i].SetTar(targetX,duration);y_[i].SetTar(targetY,duration);}advance(x_[i]);advance(y_[i]);
		const COLORREF contentColor=GetThemeColor(ThemeColorEnum::TextPrimary);
		const bool retarget=layoutChanged||!b.icon.color1||b.icon.color1->tar!=contentColor;
		if(retarget)Inkeys::UI::UI3::RetargetButtonInteractionVisual(owner.barStyle.darkStyle, b,wanted[i],enabled[i],false,duration,contentColor);
		// 本提示的设计合同固定禁用内容为0.30；用同一批次推进，不继承浅色端的0.45。
		const double targetOpacity=wanted[i]?(enabled[i]?1.:.30):0.;
		if(retarget)
		{
			if(hidden)b.icon.pct.SetDirect(targetOpacity);
			else b.icon.pct.SetTar(targetOpacity,duration,std::nullopt,layoutChanged,layoutCurve);
		}
		b.button.lightMaterial=surface_.lightMaterial;
		if(hidden)StopButtonHoverVisual(b,true);
		if(hoverPlan.Enters(i))StartButtonHoverVisual(b);
		if(hoverPlan.Leaves(i))StopButtonHoverVisual(b,!enabled[i]);
		SetButtonPressedVisual(b,enabled[i]&&pressed_==i);
		join(AdvanceButtonVisual(b,{dt,speed,anim.animationEnabled,false,wanted[i]||b.icon.pct.val>.000001,enabled[i]}));
		b.hide=!wanted[i]&&b.icon.pct.val<=.000001;b.button.x.SetDirect(left+x_[i].val+(stacked?0.:textLeft+textWidth_.val+5));b.button.y.SetDirect(top+y_[i].val);
		b.button.UpInh({b.button.x.val-ButtonOneSideDip/2,b.button.y.val-ButtonOneSideDip/2});
		next.buttons[i]=ResolveButtonHitSnapshot(b,{b.button.inhX,b.button.inhY});
		next.buttons[i].enabled&=next.input&&enabled[i]&&wanted[i]&&x_[i].IsSame()&&y_[i].IsSame()&&b.icon.pct.IsSame();next.buttons[i].visible=next.visible&&!b.hide.load();
	}
	divider_->hide=stacked;divider_->button.fill->SetTar(GetThemeColor(ThemeColorEnum::Divider));divider_->button.frame->SetTar(GetThemeColor(ThemeColorEnum::Divider));divider_->button.lightMaterial=surface_.lightMaterial;
	divider_->button.UpInh({left+textLeft+textWidth_.val+10,top+(42.5-(ButtonOneSideDip-4))/2});
	join(AdvanceButtonVisual(*divider_,{dt,speed,anim.animationEnabled,false,!stacked,false}));
	hoverVisual_.Commit(requestedHover);
	buttonState_=state;if(!anim.animationEnabled)layoutTimeline_.Restart(0);else layoutTimeline_.Advance(dt,speed);
	changed_|=frame_.panel!=next.panel||frame_.scale!=next.scale||frame_.identity!=next.identity;frame_=next;visible_=next.visible;UpdatePanelFrame(open);return changed_||active||textTransition_;
}
void BarConstructionPrompt::Draw(UIRendering& renderer,ID2D1DeviceContext* dc)
{
	if(!frame_.visible)return;
	const auto pixels=PromptPixels(frame_.visualPanel,frame_.zoom,PromptOutset(frame_.zoom,frame_.scale));
	renderer.PushPanelOpacity(dc,D2D1::RectF(static_cast<float>(pixels.left),static_cast<float>(pixels.top),static_cast<float>(pixels.right),static_cast<float>(pixels.bottom)),panel_.Opacity());
	D2D1_MATRIX_3X2_F original;dc->GetTransform(&original);
	const auto center=D2D1::Point2F(static_cast<float>((frame_.panel.left+frame_.panel.right)*frame_.zoom/2),static_cast<float>((frame_.panel.top+frame_.panel.bottom)*frame_.zoom/2));
	dc->SetTransform(D2D1::Matrix3x2F::Scale(static_cast<float>(frame_.scale),static_cast<float>(frame_.scale),center)*original);
	panel_.DrawFrame(renderer,dc,{surface_.inhX,surface_.inhY},nullptr,false,D2D1::RectF(static_cast<float>(frame_.panel.left*frame_.zoom),static_cast<float>(frame_.panel.top*frame_.zoom),static_cast<float>(frame_.panel.right*frame_.zoom),static_cast<float>(frame_.panel.bottom*frame_.zoom)));
	renderer.SetResidentContentOpacity(renderer.ResidentContentOpacity());
	renderer.Word(dc,label_,label_.Inherit(UiInheritEnum::CenterFromTopLeft,surface_),DWRITE_FONT_WEIGHT_BOLD,DWRITE_TEXT_ALIGNMENT_LEADING);
	if(frame_.ring)
	{
		const auto ringCenter=D2D1::Point2F(static_cast<float>((frame_.panel.left+21)*frame_.zoom),static_cast<float>((frame_.panel.top+21.25)*frame_.zoom));
		const float contentOpacity=static_cast<float>(renderer.ResidentContentOpacity());
		renderer.DrawProgressRing(dc,ringCenter,static_cast<float>(10.75*frame_.zoom),static_cast<float>(2.5*frame_.zoom),static_cast<float>(ringProgress_.val),renderer.FrameThemeColor(ThemeColorEnum::SubtleFill),renderer.FrameThemeColor(ThemeColorEnum::Accent),contentOpacity,contentOpacity,true);
		renderer.Word(dc,ringLabel_,ringLabel_.Inherit(UiInheritEnum::CenterFromTopLeft,surface_),DWRITE_FONT_WEIGHT_BOLD);
	}
	for(auto& b:buttons_)if(!b->hide)DrawButtonVisual(renderer,dc,*b,{b->button.inhX,b->button.inhY});
	if(!divider_->hide)
	{
		const double opacity=divider_->button.pct.val,light=divider_->button.frameLightPct->val;
		divider_->button.pct.SetDirect(opacity*renderer.ResidentContentOpacity());divider_->button.frameLightPct->SetDirect(light*renderer.ResidentContentOpacity());
		DrawButtonVisual(renderer,dc,*divider_,{divider_->button.inhX,divider_->button.inhY});
		divider_->button.pct.SetDirect(opacity);divider_->button.frameLightPct->SetDirect(light);
	}
	renderer.SetResidentContentOpacity(1);dc->PopAxisAlignedClip();dc->SetTransform(original);dc->PopLayer();
}
void BarConstructionPrompt::UpdatePanelFrame(bool open)
{
	panel_.SetExternalState(open,opacity_.val,frame_.opacity);
	const auto& r=frame_.visualPanel;
	// 提示原本用矩形留白命中，视觉圆角不缩小交互范围。
	panel_.SetCandidate(PromptPixels(r,frame_.zoom,PromptOutset(frame_.zoom,frame_.scale)),
		{{r.left,r.top,r.right,r.bottom},0,0,PanelHitGeometry::Rectangle,frame_.zoom},frame_.visible);
}
void BarConstructionPrompt::CommitPresented(){std::scoped_lock lock(mutex_);presented_=frame_;panel_.CommitPresented();}
RECT BarConstructionPrompt::Bounds()const{return panel_.CandidateBounds();}
std::array<RECT,1> BarConstructionPrompt::PresentedRegions()const{std::scoped_lock lock(mutex_);return {panel_.PresentedInteractionBounds()};}
bool BarConstructionPrompt::Pointer(BarUISetClass& owner,const ExMessage& message,bool cancelled,bool* accepted)
{
	if(accepted)*accepted=false;
	Frame f;PanelFrame panelFrame;{std::scoped_lock lock(mutex_);f=presented_;panelFrame=panel_.Presented();}if(!f.visible)return false;
	const int previousHover=hovered_,previousPress=pressed_;
	if(cancelled){hovered_=pressed_=-1;if(previousHover>=0||previousPress>=0)owner.UpdateRendering(false);return previousHover>=0||previousPress>=0;}
	const double px=message.x/f.zoom,py=message.y/f.zoom;
	const bool inside=owner.PanelOwnsPoint(BarPanelId::ConstructionPrompt,panelFrame,px,py);
	int hit=-1;for(int i=0;i<PromptCount;++i)if(f.input&&HitTestButton(f.buttons[i],px,py)){hit=i;break;}
	if(message.message==WM_LBUTTONDOWN){if(!inside)return false;pressed_=hit;pressedIdentity_=f.identity;hovered_=-1;}
	else if(message.message==WM_MOUSEMOVE){if(pressed_>=0&&pressed_!=hit)pressed_=-1;hovered_=hit;}
	else if(message.message==WM_LBUTTONUP)
	{
		const int pressed=pressed_;pressed_=hovered_=-1;
		if(pressed>=0&&pressed==hit&&pressedIdentity_==f.identity)
		{
			// 认定点击即激活反馈；随后动作是否被接受不影响反馈。
			Inkeys::UI::UI3::NotifyActivation();
			ShapeUiAction action;action.identity=pressedIdentity_;action.kind=PromptActions[hit];
			const bool submitted=owner.CanExecuteInputAction("construction-prompt", Inkeys::Drawing::Draw3::Bridge::SceneActionScope::Revision) && Submit(action);
			// 消费留白、禁用或取消与真正接受动作分开。
			if(accepted)*accepted=submitted;
		}
	}
	if(inside||previousHover!=hovered_||previousPress!=pressed_)owner.UpdateRendering(false);
	return inside||previousPress>=0;
}
bool BarConstructionPrompt::Submit(const ShapeUiAction& action)const{return submit_?submit_(action):SubmitShapeUiIntent(action);}

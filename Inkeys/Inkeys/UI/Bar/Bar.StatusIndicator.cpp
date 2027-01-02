module;
#include "../../../IdtMain.h"
#include "../../../IdtI18n.h"
#include "../../../IdtI18nKeys.g.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <atomic>
#include <optional>
#include <cstdio>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <deque>
#include <functional>
#include <random>

#include <cstdint>
#include <d2d1_1.h>
#include <d2d1helper.h>
#include <wrl/client.h>
#include <vector>

module Inkeys.UI.Bar;
import :Main;
import :Theme;
import Inkeys.UI.RenderPipeline;
import Inkeys.UI.Setting;
import Inkeys.Net.Update;
import Inkeys.UI.UI3.Material;
import Inkeys.UI.UI3.Superellipse;
import Inkeys.UI.Bar.BottomDock;
import Inkeys.UI.Bar.StatusIndicatorModel;
import Inkeys.Plugin.Indicators;
import Inkeys.UI.UI3.Interaction;

using namespace Inkeys::UI::UI3;

using namespace Inkeys::UI::Bar;
using Microsoft::WRL::ComPtr;
namespace
{
	enum class CommandKind { Publish,Retire,Progress,Options,Add,Remove,Click,Outside,Feedback };
	struct Command
	{
		CommandKind kind=CommandKind::Publish;
		StatusIndicatorSpec spec;
		StatusIndicatorOptions options;
		std::uint64_t key=0,hover=0,pressed=0;
		double progress=-1;
		bool complete=false;
		StatusIndicatorRole role=StatusIndicatorRole::None;
		std::function<bool(BarUISetClass&)> actionCurrent;
	};
	std::mutex commandsMutex;
	std::deque<Command> commands;
	std::atomic_size_t countSnapshot{0},debugCountSnapshot{0};
#if INKEYS_TESTING
	thread_local const std::chrono::steady_clock::time_point* indicatorTestTime = nullptr;
#endif
	double Now() noexcept
	{
#if INKEYS_TESTING
		if (indicatorTestTime) return std::chrono::duration<double>(indicatorTestTime->time_since_epoch()).count();
#endif
		return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
	}
	void Queue(Command command)
	{
		{ std::lock_guard lock(commandsMutex);commands.push_back(std::move(command)); }
		DesktopBarInstance().UpdateRendering(false);
	}
	COLORREF Accent(std::uint32_t argb) noexcept
	{ return RGB((argb>>16)&255,(argb>>8)&255,argb&255); }
	D2D1_RECT_F Pixels(StatusIndicatorRect r,double zoom)
	{ return D2D1::RectF(static_cast<FLOAT>(r.left*zoom),static_cast<FLOAT>(r.top*zoom),static_cast<FLOAT>(r.right*zoom),static_cast<FLOAT>(r.bottom*zoom)); }
	RECT BoundsPixels(StatusIndicatorRect r,double zoom,double outset=2)
	{
		if(r.Empty())return {};
		return {static_cast<LONG>(floor(r.left*zoom-outset)),static_cast<LONG>(floor(r.top*zoom-outset)),
			static_cast<LONG>(ceil(r.right*zoom+outset)),static_cast<LONG>(ceil(r.bottom*zoom+outset))};
	}
	void Union(RECT& target,RECT add)
	{
		if(IsRectEmpty(&add))return;
		if(IsRectEmpty(&target)){target=add;return;}
		target.left=(std::min)(target.left,add.left);target.top=(std::min)(target.top,add.top);
		target.right=(std::max)(target.right,add.right);target.bottom=(std::max)(target.bottom,add.bottom);
	}
	// 正式状态的文案在绘制时按当前语言取，切换语言后无需重新发布。
	std::wstring DisplayText(const StatusIndicatorSpec& spec)
	{
		switch(spec.kind)
		{
		case StatusIndicatorKind::PptSlideshow:
		case StatusIndicatorKind::WpsSlideshow: return IW(I18nKey.UI.Bar.StatusIndicator.Slideshow);
		case StatusIndicatorKind::SuperTop: return IW(I18nKey.UI.Bar.StatusIndicator.SuperTop);
		case StatusIndicatorKind::NewVersion: return IW(I18nKey.UI.Bar.StatusIndicator.NewVersion);
		default: return spec.text;
		}
	}
	// 光晕、点光漫反射与描边抗锯齿的外扩（DIP）。
	double GlowOutsetDip() noexcept { return RenderingAttribute::pointLightDiffuseExtraWidth+2; }
	bool HitRoundedRect(const StatusIndicatorRect& r,double radius,double x,double y,double pad) noexcept
	{
		const StatusIndicatorRect hit=OutsetStatusIndicatorRect(r,pad);
		if(x<hit.left||x>hit.right||y<hit.top||y>hit.bottom)return false;
		radius=(std::min)({radius+pad,hit.Width()/2,hit.Height()/2});
		const double cx=std::clamp(x,hit.left+radius,hit.right-radius),cy=std::clamp(y,hit.top+radius,hit.bottom-radius);
		return (x-cx)*(x-cx)+(y-cy)*(y-cy)<=radius*radius;
	}
}
namespace Inkeys::UI::Bar
{
#if INKEYS_TESTING
	void SetStatusIndicatorTestTime(const std::chrono::steady_clock::time_point* time) { indicatorTestTime = time; }
	// 离屏复用生产队列与模型，只跳过鼠标命中，避免跨帧猜测扇形坐标。
	// 用同一几何精确推进到选中 10% 和 100%，比较收回首帧的预约面积。
	bool CheckEarlyStatusIndicatorClose()
	{
		const auto area=[](double selection)
		{
			StatusIndicatorModel model;
			StatusIndicatorSpec item;
			for(std::uint64_t key:{1ULL,2ULL})
			{
				item.key=key;
				model.Publish(item,0);
				model.SetTextWidth(key,120);
				model.ClickExpanded(key,0);
				model.Advance(0,1,1,false);
			}
			model.ClickDocked(2,0);
			model.Advance(0,1,1,false);
			model.ClickDocked(2,0);
			const double dt=selection*StatusIndicatorStyle::Select;
			model.Advance(dt,dt,1,true);
			if(!model.FanOpen()||model.Selected()!=2||std::abs(model.Find(2)->select-selection)>1e-6)return 0.0;
			model.ClickOutside(dt);
			StatusIndicatorLayoutInput input;
			input.compact=true;input.mainWidth=input.mainHeight=input.compactBaseWidth;
			const auto bounds=ResolveStatusIndicatorMotionBounds(model,input,false);
			return bounds.Width()*bounds.Height();
		};
		const double early=area(.1),full=area(1);
		return early>0&&early<full;
	}
	void QueueStatusIndicatorTestAction(std::uint64_t key)
	{
		Command c;c.kind=key?CommandKind::Click:CommandKind::Outside;
		c.role=StatusIndicatorRole::Dock;c.key=key;Queue(std::move(c));
	}
	thread_local std::uint64_t indicatorTestFront=0,indicatorTestSelection=0;
	thread_local std::size_t indicatorTestDocked=0;
	thread_local bool indicatorTestFan=false;
	void ReadStatusIndicatorTestState(std::uint64_t& front,std::uint64_t& selected,std::size_t& docked,bool& fan)
	{
		front=indicatorTestFront;selected=indicatorTestSelection;docked=indicatorTestDocked;fan=indicatorTestFan;
	}
#endif
	void PublishStatusIndicator(const StatusIndicatorSpec& spec) { Command c;c.spec=spec;Queue(std::move(c)); }
	void RetireStatusIndicator(std::uint64_t key) { Command c;c.kind=CommandKind::Retire;c.key=key;Queue(std::move(c)); }
	void PublishStatusIndicatorProgress(std::uint64_t key,float progress,bool complete)
	{ Command c;c.kind=CommandKind::Progress;c.key=key;c.progress=progress;c.complete=complete;Queue(std::move(c)); }
	void SetStatusIndicatorOptions(bool enable,bool ppt,bool superTop,bool newVersion)
	{
		// 插件据此知道自己的指示器现在能不能显示。
		Inkeys::Plugin::GlobalIndicators().SetMasterEnabled(enable);
		Command c;c.kind=CommandKind::Options;c.options={enable,ppt,superTop,newVersion};Queue(std::move(c));
	}
	void PublishSuperTopStatusIndicator()
	{
		StatusIndicatorSpec spec;spec.key=StatusIndicatorSources::SuperTopKey;spec.kind=StatusIndicatorKind::SuperTop;
		spec.accentArgb=StatusIndicatorSources::SuperTopArgb;spec.icon=StatusIndicatorIcon::Pin;
		PublishStatusIndicator(spec);
	}
	void PublishPptStatusIndicator(std::uint64_t session,bool wps)
	{
		StatusIndicatorSpec spec;spec.key=StatusIndicatorSources::PptKey(session);
		spec.kind=wps?StatusIndicatorKind::WpsSlideshow:StatusIndicatorKind::PptSlideshow;
		spec.accentArgb=wps?StatusIndicatorSources::WpsArgb:StatusIndicatorSources::PowerPointArgb;spec.icon=StatusIndicatorIcon::Slideshow;
		PublishStatusIndicator(spec);
	}
	void RetirePptStatusIndicator(std::uint64_t session) { RetireStatusIndicator(StatusIndicatorSources::PptKey(session)); }
	void PublishPluginStatusIndicator(std::uint64_t key,std::uint32_t icon,std::uint32_t accentArgb,const std::wstring& text)
	{
		// 图标编号与接口头文件一致，顺序就是枚举顺序（超出范围的已由登记表拒绝）。
		static_assert(static_cast<unsigned>(StatusIndicatorIcon::Slideshow)==0&&static_cast<unsigned>(StatusIndicatorIcon::Pin)==1
			&&static_cast<unsigned>(StatusIndicatorIcon::NewVersion)==2&&static_cast<unsigned>(StatusIndicatorIcon::Star)==3
			&&static_cast<unsigned>(StatusIndicatorIcon::Bell)==4&&static_cast<unsigned>(StatusIndicatorIcon::Info)==5
			&&static_cast<unsigned>(StatusIndicatorIcon::Bolt)==6);
		StatusIndicatorSpec spec;spec.key=key;spec.kind=StatusIndicatorKind::Plugin;
		spec.icon=static_cast<StatusIndicatorIcon>(icon);spec.accentArgb=accentArgb;spec.text=text;
		PublishStatusIndicator(spec);
	}
	void DebugAddRandomStatusIndicator() { Command c;c.kind=CommandKind::Add;Queue(std::move(c)); }
	void DebugRemoveStatusIndicator() { Command c;c.kind=CommandKind::Remove;Queue(std::move(c)); }
	std::size_t StatusIndicatorCount() noexcept { return countSnapshot.load(std::memory_order_acquire); }
	std::size_t DebugStatusIndicatorCount() noexcept { return debugCountSnapshot.load(std::memory_order_acquire); }
}

bool BarStatusIndicatorPanel::Advance(BarUISetClass& owner,double dt,double speed,double zoom,bool drawing,bool dragLocked)
{
	const double now=Now();zoom_=zoom;changed_=false;
	std::deque<Command> pending;
	{ std::lock_guard lock(commandsMutex);pending.swap(commands); }
	for(auto& c:pending)
	{
		changed_=true;
		switch(c.kind)
		{
		case CommandKind::Publish:model_.Publish(c.spec,now);break;
		case CommandKind::Retire:model_.Retire(c.key,now);break;
		case CommandKind::Progress:model_.SetProgress(c.key,c.progress,c.complete,now);break;
		case CommandKind::Options:model_.SetOptions(c.options,now);break;
		case CommandKind::Feedback:hovered_=c.hover;pressed_=c.pressed;break;
		case CommandKind::Outside:model_.ClickOutside(now);break;
		case CommandKind::Click:
			if (c.actionCurrent && !c.actionCurrent(owner)) break;
			if(c.role==StatusIndicatorRole::Capsule)model_.ClickExpanded(c.key,now);
			else if(model_.ClickDocked(c.key,now)==StatusIndicatorAction::OpenSoftwareVersion)
				Inkeys::UI::Setting::ShowSoftwareVersion(); // 同橡皮自动粗细齿轮：走设置 Show FIFO 与开屏策略。
			break;
		case CommandKind::Add:
			{
				if(model_.Count()>=StatusIndicatorStyle::Capacity)break;
				static std::mt19937 random{std::random_device{}()};static std::uint64_t serial=0;
				const auto bits=random();StatusIndicatorSpec spec;spec.key=0xDB00000000000000ULL|++serial;
				spec.kind=StatusIndicatorKind::Debug;spec.lifetime=bits%4?StatusIndicatorLifetime::Persistent:StatusIndicatorLifetime::Notification;
				spec.icon=static_cast<StatusIndicatorIcon>((bits>>4)%7);
				static constexpr std::array<std::uint32_t,8> colors{0xFFC43E1C,0xFFE8352B,0xFF1F4FB8,0xFF2EA043,0xFF9B59B6,0xFFE09D12,0xFF008FAD,0xFFCC4780};
				spec.accentArgb=colors[(bits>>8)%colors.size()];
				static constexpr std::array<const wchar_t*,6> texts{L"OK",L"放映模式",L"超级置顶",L"Download",L"这是一条用于检查三秒内完整滚动的超长状态提示",L"A very long status message to exercise scrolling"};
				spec.text=texts[(bits>>12)%texts.size()];
				if(model_.Publish(spec,now)==StatusIndicatorPublishResult::Added
					&&spec.lifetime==StatusIndicatorLifetime::Persistent&&(bits>>16)%3==0)
					simulated_.emplace_back(spec.key,now);
			}
			break;
		case CommandKind::Remove:
			if(const auto key=model_.NewestKey(StatusIndicatorKind::Debug,StatusIndicatorLifetime::Persistent))model_.Retire(*key,now);
			break;
		}
	}
	// 测量与正式绘制共用同一字体、粗体和DIP；模型无需依赖DWrite。
	for(const auto& entry:model_.Entries())
		model_.SetTextWidth(entry.spec.key,owner.spec.MeasureText(DisplayText(entry.spec),StatusIndicatorStyle::TextSize,DWRITE_FONT_WEIGHT_BOLD).width);
	if(!simulated_.empty()&&now>=simulatedSampleAt_)
	{
		simulatedSampleAt_=now+.1;
		for(const auto& [key,start]:simulated_)
		{
			const double progress=std::clamp((now-start)/6.0,0.0,1.0);
			changed_|=model_.SetProgress(key,progress,progress>=1,now);
		}
		std::erase_if(simulated_,[&](const auto& p){return now>=p.second+6;});
	}
	std::erase_if(simulated_,[&](const auto& p){return !model_.Find(p.first);});
	changed_|=model_.SetDrawingActive(drawing);
	changed_|=model_.Advance(now,dt,speed,UiAnimationEnabled);
#if INKEYS_TESTING
	if(indicatorTestTime)
	{
		const auto* front=model_.Front();
		indicatorTestFront=front?front->spec.key:0;indicatorTestSelection=model_.Selected();
		indicatorTestDocked=model_.DockedCount();indicatorTestFan=model_.FanOpen();
	}
#endif
	// 倒转跟随主栏所在半屏；拖动中锁存，松手后锚点以弹簧换边。
	if(!dragLocked)belowTarget_=static_cast<bool>(owner.barState.widgetPosition.primaryBar);
	if(!orientationInitialized_){orientation_.Snap(belowTarget_?1.0:0.0);orientationInitialized_=true;changed_=true;}
	const bool orientationChanged=orientation_.Advance(belowTarget_?1.0:0.0,dt*speed,UiAnimationEnabled,StatusIndicatorSprings::Orientation);
	changed_|=orientationChanged;
	feedbackActive_=orientationChanged;
	// 悬停目标按条目键对账：已施加键的条目已消失时（其悬停状态随后擦除）不调用操作直接复位；
	// 请求键没有对应条目时不施加。计划在各条目循环内执行（保持原顺序），循环后提交。
	if(hoverVisual_.Applied()!=hoverVisual_.None()&&!model_.Find(hoverVisual_.Applied()))hoverVisual_.Reset();
	const std::uint64_t requestedHover=hovered_&&model_.Find(hovered_)?hovered_:hoverVisual_.None();
	const auto hoverPlan=hoverVisual_.Prepare(requestedHover);
	for(const auto& entry:model_.Entries())
	{
		auto [h,inserted]=hover_.try_emplace(entry.spec.key);
		auto [p,insertedPress]=press_.try_emplace(entry.spec.key,1.0);
		auto& hover=h->second;
		const bool pressed=pressed_==entry.spec.key;
		if(hoverPlan.Enters(entry.spec.key)){Inkeys::UI::UI3::StartButtonHoverVisual(&hover.pct,&hover.fill,&hover.stage);changed_=true;}
		// 离开方式：按下中的条目立即清零（immediate=pressed），否则淡出。
		if(hoverPlan.Leaves(entry.spec.key)){Inkeys::UI::UI3::StopButtonHoverVisual(&hover.pct,&hover.fill,&hover.stage,pressed,false);changed_=true;}
		if(hover.stage!=ButtonHoverStageEnum::None)changed_|=UpdateButtonHoverVisual(hover.pct,&hover.fill,hover.stage,true,!pressed,ButtonHoverFadeDurationSeconds);
		p->second.SetTar(pressed?ButtonPressScale:1,UiDefaultOperationDur,std::nullopt,false,pressed?ButtonPressCurve():ButtonReleaseCurve());
		const auto context=UiAnimationAdvanceContextClass::ForFrame(dt,speed);
		const auto hAdvance=UiAdvanceAnimation(hover.pct,context),pAdvance=UiAdvanceAnimation(p->second,context);
		const auto fillAdvance=UiAdvanceAnimation(hover.fill,context);
		changed_|=hAdvance.changed||pAdvance.changed||fillAdvance.changed;
		feedbackActive_|=hAdvance.active||pAdvance.active||fillAdvance.active;
	}
	hoverVisual_.Commit(requestedHover);
	std::erase_if(hover_,[&](const auto& p){return !model_.Find(p.first);});
	std::erase_if(press_,[&](const auto& p){return !model_.Find(p.first);});
	std::erase_if(words_,[&](const auto& p){return !model_.Find(p.first);});
	countSnapshot.store(model_.Count(),std::memory_order_release);
	std::size_t debug=0;
	for(const auto& e:model_.Entries())if(e.spec.kind==StatusIndicatorKind::Debug&&e.spec.lifetime==StatusIndicatorLifetime::Persistent&&!e.Leaving())++debug;
	debugCountSnapshot.store(debug,std::memory_order_release);
	double deadline=model_.WakeDeadline();
	if(!simulated_.empty())deadline=(std::min)(deadline,simulatedSampleAt_);
	const auto next=std::isfinite(deadline)?std::chrono::steady_clock::time_point{
		std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(deadline))}.time_since_epoch().count():0;
	if(deadlineTicks_.exchange(next,std::memory_order_acq_rel)!=next)WakeInteractionWorker();
	return changed_||Active();
}

void BarStatusIndicatorPanel::Layout(StatusIndicatorLayoutInput input,double zoom)
{
	input.below=orientation_.position;
	const auto sameRect=[](const StatusIndicatorRect& a,const StatusIndicatorRect& b)
	{return a.left==b.left&&a.top==b.top&&a.right==b.right&&a.bottom==b.bottom;};
	changed_|=input_.mainCenterX!=input.mainCenterX||input_.mainCenterY!=input.mainCenterY
		||input_.mainWidth!=input.mainWidth||input_.mainHeight!=input.mainHeight||input_.mainN!=input.mainN
		||input_.below!=input.below||zoom_!=zoom
		||!sameRect(input_.baseBounds,input.baseBounds)||!sameRect(input_.work,input.work);
	input_=input;zoom_=zoom;layout_=ResolveStatusIndicatorLayout(model_,input);
	const bool switchingSide=orientation_.position!=(belowTarget_?1.0:0.0)||orientation_.velocity!=0;
	const auto motion=ResolveStatusIndicatorMotionBounds(model_,input_,switchingSide);
	motionBounds_=BoundsPixels(motion,zoom_,GlowOutsetDip()*zoom_);
}
RECT BarStatusIndicatorPanel::Bounds() const
{
	const double outset=GlowOutsetDip()*zoom_;
	RECT result=BoundsPixels(UnionStatusIndicatorRect(layout_.normalBounds,layout_.overflowBounds),zoom_,outset);
	if(std::any_of(layout_.rings.begin(),layout_.rings.end(),[](const auto& ring){return ring.opacity>0;}))
		Union(result,BoundsPixels({input_.mainCenterX-input_.mainWidth/2,input_.mainCenterY-input_.mainHeight/2,
			input_.mainCenterX+input_.mainWidth/2,input_.mainCenterY+input_.mainHeight/2},zoom_,outset));
	return result;
}
RECT BarStatusIndicatorPanel::OverflowBounds() const
{
	return BoundsPixels(layout_.overflowBounds,zoom_,GlowOutsetDip()*zoom_);
}
RECT BarStatusIndicatorPanel::MotionBounds() const noexcept { return motionBounds_; }
RECT BarStatusIndicatorPanel::CompactHandoffBounds() const noexcept
{
	if(!input_.compact||!model_.Front())return {};
	return BoundsPixels(ResolveStatusIndicatorMotionBounds(model_,input_,false,true),zoom_,GlowOutsetDip()*zoom_);
}
RECT BarStatusIndicatorPanel::CapacityBounds() const
{
	if(IsRectEmpty(&motionBounds_))return {};
	const bool switchingSide=orientation_.position!=(belowTarget_?1.0:0.0)||orientation_.velocity!=0;
	const auto extra=ResolveStatusIndicatorCapacityBounds(model_,input_,layout_,switchingSide);
	auto result=motionBounds_;
	Union(result,BoundsPixels(UnionStatusIndicatorRect(layout_.reserveBounds,extra),zoom_,GlowOutsetDip()*zoom_));
	return result;
}
void BarStatusIndicatorPanel::CommitPresented()
{
	Presented next;next.zoom=zoom_;next.main=input_;next.entries.reserve(layout_.entries.size());
	for(const auto& item:layout_.entries)
		if(item.role!=StatusIndicatorRole::None)next.entries.push_back(item);
	std::lock_guard lock(presentedMutex_);presented_=std::move(next);
}
std::chrono::steady_clock::time_point BarStatusIndicatorPanel::PollUpdateSource(std::chrono::steady_clock::time_point now)
{
	if(now<nextUpdatePoll_)return nextUpdatePoll_;
	// 更新模块无变化通知：只读其状态与字节进度（仅用于展示，异常值被忽略）。
	const int state=static_cast<int>(AutomaticUpdateState.load(std::memory_order_relaxed));
	const auto action=updateTracker_.Step(state,downloadNewProgramState.downloadedSize.load(std::memory_order_relaxed),
		downloadNewProgramState.fileSize.load(std::memory_order_relaxed));
	if(action.publish)
	{
		StatusIndicatorSpec spec;spec.key=StatusIndicatorSources::NewVersionKey;spec.kind=StatusIndicatorKind::NewVersion;
		spec.action=StatusIndicatorAction::OpenSoftwareVersion;spec.accentArgb=StatusIndicatorSources::NewVersionArgb;
		spec.icon=StatusIndicatorIcon::NewVersion;PublishStatusIndicator(spec);
	}
	if(action.progress)PublishStatusIndicatorProgress(StatusIndicatorSources::NewVersionKey,static_cast<float>(action.value),action.complete);
	if(action.retire)RetireStatusIndicator(StatusIndicatorSources::NewVersionKey);
	nextUpdatePoll_=now+(updateTracker_.IsDownloading()?std::chrono::milliseconds(100):std::chrono::milliseconds(1000));
	return nextUpdatePoll_;
}
std::chrono::steady_clock::time_point BarStatusIndicatorPanel::PollDeadline(BarUISetClass& owner, std::chrono::steady_clock::time_point now)
{
	const auto updatePoll=PollUpdateSource(now);
	auto ticks=deadlineTicks_.load(std::memory_order_acquire);
	if(!ticks)return updatePoll;
	const std::chrono::steady_clock::time_point deadline{std::chrono::steady_clock::duration(ticks)};
	if(now<deadline)return (std::min)(deadline,updatePoll);
	if(deadlineTicks_.compare_exchange_strong(ticks,0,std::memory_order_acq_rel))owner.UpdateRendering(false);
	return updatePoll;
}
bool BarStatusIndicatorPanel::ResetPointerFeedback()
{
	{std::lock_guard lock(presentedMutex_);pointer_.Reset();}Command command;command.kind=CommandKind::Feedback;Queue(std::move(command));return false;
}
bool BarStatusIndicatorPanel::Pointer(BarUISetClass& owner,const ExMessage& message,bool cancelled,bool contactPointer,bool* accepted)
{
	if(accepted)*accepted=false;
	std::uint64_t hit=0;StatusIndicatorRole role=StatusIndicatorRole::None;
	for(;;)
	{
		// 与主栏的成功呈现事务共用serial，避免将旧条目几何与新抓手映射拼成命中。
		const auto before=owner.BottomDockPresentedSnapshot();
		Presented presented;{std::lock_guard lock(presentedMutex_);presented=presented_;}
		const auto point=ResolveBarBottomDockGripHitTestPointFromRigid(message.x,message.y,
			before.horizontalMapping,before.mapping,before.zoom);
		const double x=point.logicalX/presented.zoom,y=point.logicalY/presented.zoom;
		hit=0;role=StatusIndicatorRole::None;
		for(auto it=presented.entries.rbegin();it!=presented.entries.rend();++it)
		{
			if(it->opacity<.05)continue;
			if(it->shape==StatusIndicatorShape::Text)
			{
				// 小尺寸：只接收加宽多出的部分；原主按钮区域交给主按钮手势（保留拖动），点击再分流为收起。
				// 与绘制同一门槛：文字可见且文字区有宽度，贴边截断为零时不吞点击。
				if(it->textOpacity<.05||it->textClip.Width()<=.5)continue;
				const auto& m=presented.main;
				if(!StatusIndicatorInsideMainButton(m,x,y,0))continue;
				StatusIndicatorLayoutInput baseMain=m;baseMain.mainCenterX=m.compactBaseCenterX;baseMain.mainWidth=m.compactBaseWidth;
				if(StatusIndicatorInsideMainButton(baseMain,x,y,0))continue;
				hit=it->key;role=it->role;break;
			}
			// 停靠方块很小，命中区外扩到 DockHitMin，但只在方块自身周围。
			const bool compact=presented.main.compact;
			const double hitMin=compact?StatusIndicatorStyle::CompactDockHitMin:StatusIndicatorStyle::DockHitMin;
			const double pad=it->role==StatusIndicatorRole::Dock
				?(std::max)(0.0,(hitMin-it->bounds.Width())/2):0.0;
			// 停靠方块压在主按钮边框上：伸进主按钮内部超过 MainButtonYield 的部分让给主按钮，避免误展开。
			// 小尺寸方块本就位于主按钮右上角内侧，不做让位。
			if(!compact&&it->role==StatusIndicatorRole::Dock&&StatusIndicatorInsideMainButton(presented.main,x,y,StatusIndicatorStyle::MainButtonYield))continue;
			if(HitRoundedRect(it->bounds,it->radius,x,y,pad)){hit=it->key;role=it->role;break;}
		}
		if(owner.BottomDockPresentedSnapshot().serial==before.serial)break;
	}
	ButtonPointerEvent event;
	if(cancelled)event=ButtonPointerEvent::Cancel;
	else if(message.message==WM_MOUSEMOVE)event=ButtonPointerEvent::Move;
	else if(message.message==WM_LBUTTONDOWN||message.message==WM_LBUTTONDBLCLK)event=ButtonPointerEvent::Down;
	else if(message.message==WM_LBUTTONUP)event=ButtonPointerEvent::Up;
	else return false;
	ButtonPointerResult result;
	{Inkeys::UI::UI3::DeferredActivation deferred; // 激活反馈在 presentedMutex_ 释放后才发布。
		std::lock_guard lock(presentedMutex_);result=pointer_.Update(event,hit,POINT{message.x,message.y});}
	// 悬停/按压只用于方块；胶囊没有按钮式反馈。
	const auto feedback=[&](std::uint64_t key){ return key&&key==hit&&role==StatusIndicatorRole::Capsule?0:key; };
	if(result.previousHover!=result.hover||result.previousPressed!=result.pressed)
	{ Command c;c.kind=CommandKind::Feedback;c.hover=feedback(result.hover);c.pressed=feedback(result.pressed);Queue(std::move(c)); }
	// 小尺寸文字展示中，在加宽主按钮范围内按下属于主按钮手势（随后点击会分流为收起），不能当作点到外部。
	bool insideCompactMain=false;
	if(event==ButtonPointerEvent::Down&&!hit)
	{
		Presented presented;{std::lock_guard lock(presentedMutex_);presented=presented_;}
		const bool textShown=presented.main.compact&&std::any_of(presented.entries.begin(),presented.entries.end(),[](const auto& item)
			{return item.shape==StatusIndicatorShape::Text&&item.textOpacity>=.05&&item.textClip.Width()>.5;});
		if(textShown)
		{
			const auto before=owner.BottomDockPresentedSnapshot();
			const auto point=ResolveBarBottomDockGripHitTestPointFromRigid(message.x,message.y,before.horizontalMapping,before.mapping,before.zoom);
			insideCompactMain=StatusIndicatorInsideMainButton(presented.main,point.logicalX/presented.zoom,point.logicalY/presented.zoom,0);
		}
	}
	if(event==ButtonPointerEvent::Down&&!hit&&!insideCompactMain)
	{ Command c;c.kind=CommandKind::Outside;Queue(std::move(c)); }
	if(result.activate)
	{
		Command c;c.kind=CommandKind::Click;c.key=result.activate;c.role=result.activate==hit?role:StatusIndicatorRole::Dock;
		c.actionCurrent=owner.CaptureInputActionCheck("status-indicator");Queue(std::move(c));
		if(accepted)*accepted=true;
	}
	if(contactPointer&&event==ButtonPointerEvent::Up)ResetPointerFeedback();
	return hit||result.previousPressed||result.pressed;
}

bool BarStatusIndicatorPanel::HitTestPresented(POINT gripPoint) const
{
	std::lock_guard lock(presentedMutex_);
	return HitTestEntries(presented_.entries, gripPoint, presented_.zoom);
}

bool BarStatusIndicatorPanel::HitTestEntries(const std::vector<StatusIndicatorEntryLayout>& entries,
	POINT gripPoint, double zoom)
{
	const double x = gripPoint.x / zoom, y = gripPoint.y / zoom;
	for (const auto& entry : entries)
	{
		if (entry.opacity < .05) continue;
		if (entry.shape == StatusIndicatorShape::Text)
		{
			if (entry.textOpacity >= .05 && entry.textClip.Width() > .5
				&& HitRoundedRect(entry.textClip, 0, x, y, 0)) return true;
		}
		else if (HitRoundedRect(entry.bounds, entry.radius, x, y, 0)) return true;
	}
	return false;
}

bool BarStatusIndicatorPanel::ConsumeCompactMainClick(BarUISetClass& owner)
{
	// 主按钮手势已判定为点击：若小尺寸状态文字正在展示（可收起），改为收起该状态而不折叠主栏。
	std::uint64_t key=0;
	{
		std::lock_guard lock(presentedMutex_);
		if(!presented_.main.compact)return false;
		for(const auto& item:presented_.entries)
			if(item.shape==StatusIndicatorShape::Text&&item.role==StatusIndicatorRole::Capsule&&item.textOpacity>=.05
				&&item.textClip.Width()>.5){key=item.key;break;}
	}
	if(!key)return false;
	Command c;c.kind=CommandKind::Click;c.key=key;c.role=StatusIndicatorRole::Capsule;c.actionCurrent=owner.CaptureInputActionCheck("status-indicator-collapse");Queue(std::move(c));
	return true;
}

void BarStatusIndicatorPanel::DrawStroke(UIRendering& renderer,ID2D1DeviceContext* context,ID2D1Geometry* geometry,
	COLORREF color,double opacity,double material,int variant)
{
	if(!geometry||opacity<=0)return;
	const FLOAT width=static_cast<FLOAT>(StatusIndicatorStyle::RingWidth*zoom_);
	// 光晕只在开启光影时出现：整圈预模糊遮罩用强调色实色画刷填充，再叠细线与点光。
	if(BarUiEdgeLightingEnabled)
	{
		D2D1_RECT_F bounds{};
		if(auto* mask=renderer.GetGeometryDiffuseMask(context,geometry,width,variant);mask&&mask->bitmap&&SUCCEEDED(geometry->GetBounds(nullptr,&bounds)))
		{
			const auto destination=D2D1::RectF(bounds.left-mask->padding,bounds.top-mask->padding,bounds.right+mask->padding,bounds.bottom+mask->padding);
			const auto source=D2D1::RectF(0,0,mask->size.width,mask->size.height);
			const double glow=StatusIndicatorCurve::Lerp(.65,.35,material)*opacity;
			brush_->SetColor(D2D1::ColorF(GetRValue(color)/255.f,GetGValue(color)/255.f,GetBValue(color)/255.f,static_cast<FLOAT>(std::clamp(glow,0.0,1.0))));
			const auto antialias=context->GetAntialiasMode();
			context->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
			context->FillOpacityMask(mask->bitmap.Get(),brush_.Get(),&destination,&source);
			context->SetAntialiasMode(antialias);
		}
	}
	const auto theme=ThemeMaterial::Resolve(material,color,color);
	if(!renderer.DrawPointLightFrame(context,color,theme,UiFrameLightColorEnum::Frame,true,1,-1,opacity,opacity,width,nullptr,geometry,variant))
	{
		brush_->SetColor(D2D1::ColorF(GetRValue(color)/255.f,GetGValue(color)/255.f,GetBValue(color)/255.f,static_cast<FLOAT>(std::clamp(opacity,0.0,1.0))));
		context->DrawGeometry(geometry,brush_.Get(),width,renderer.GetRoundStrokeStyle(context));
	}
}

void BarStatusIndicatorPanel::DrawRing(UIRendering& renderer,ID2D1DeviceContext* context,const UiSuperellipseClass& main,double material,double content)
{
	if(std::none_of(layout_.rings.begin(),layout_.rings.end(),[](const auto& ring){return ring.opacity>0;}))return;
	const double width=main.w.val*zoom_,height=main.h.val*zoom_,n=main.n->val;
	const std::array<double,3> key{width,height,n};
	auto* factory=ringFactory_.Get();
	if(!ringGeometry_||ringKey_!=key)
	{
		ringGeometry_.Reset();ringPositioned_.Reset();progressCache_.clear();
		if(FAILED(Inkeys::UI::UI3::CreateSuperellipsePath(factory,static_cast<FLOAT>(width),static_cast<FLOAT>(height),static_cast<FLOAT>(n),128,&ringGeometry_)))ringGeometry_.Reset();
		else ++drawObjectsCreated_;
		ringKey_=key;
	}
	if(!ringGeometry_)return;
	const FLOAT left=static_cast<FLOAT>((main.x.val-main.w.val/2)*zoom_),top=static_cast<FLOAT>((main.y.val-main.h.val/2)*zoom_);
	// 平移后的环与进度段按位置缓存：主栏静止时连续帧不再新建。
	if(!ringPositioned_||ringOrigin_.x!=left||ringOrigin_.y!=top)
	{
		ringPositioned_.Reset();ringOrigin_={left,top};
		if(SUCCEEDED(factory->CreateTransformedGeometry(ringGeometry_.Get(),D2D1::Matrix3x2F::Translation(left,top),&ringPositioned_)))++drawObjectsCreated_;
	}
	auto* positioned=ringPositioned_.Get();
	const int shapeVariant=static_cast<int>(lround(n*4))&255;
	progressCache_.resize(layout_.rings.size());
	// 按淡出层、当前层顺序绘制；颜色与段长由各层持有，不再用进度硬切普通环。
	for(std::size_t r=0;r<layout_.rings.size();++r)
	{
		const auto& ring=layout_.rings[r];
		if(ring.opacity<=0)continue;
		const auto accent=Accent(StatusIndicatorColor::Display(ring.argb,material));
		if(!ring.progress)
		{
			if(positioned)DrawStroke(renderer,context,positioned,accent,ring.opacity*content,material,0x20000000|shapeVariant);
			continue;
		}
		if(ring.value<=0)continue;
		auto& cached=progressCache_[r];
		if(!cached.geometry||cached.value!=ring.value||cached.origin.x!=left||cached.origin.y!=top)
		{
			cached={};
			// 进度段从顶部中点顺时针按路径长度截取，下方原边框为轨道。
			FLOAT length=0;
			if(FAILED(ringGeometry_->ComputeLength(nullptr,&length)))continue;
			ComPtr<ID2D1PathGeometry> progress;ComPtr<ID2D1GeometrySink> sink;
			if(FAILED(factory->CreatePathGeometry(&progress))||FAILED(progress->Open(&sink)))continue;
			++drawObjectsCreated_;
			const int segments=(std::max)(1,static_cast<int>(ceil(192*ring.value)));
			for(int i=0;i<=segments;++i)
			{
				D2D1_POINT_2F point{};ringGeometry_->ComputePointAtLength(static_cast<FLOAT>(length*ring.value*i/segments),nullptr,&point,nullptr);
				point.x+=left;point.y+=top;if(i==0)sink->BeginFigure(point,D2D1_FIGURE_BEGIN_HOLLOW);else sink->AddLine(point);
			}
			sink->EndFigure(D2D1_FIGURE_END_OPEN);
			if(FAILED(sink->Close()))continue;
			cached={ring.value,{left,top},progress};
		}
		// 模式与段长共同区分遮罩，不能复用完整边框或另一层进度的遮罩。
		const int variant=0x40000000|shapeVariant|(static_cast<int>(lround(ring.value*1024))<<8);
		DrawStroke(renderer,context,cached.geometry.Get(),accent,ring.opacity*content,material,variant);
	}
}

void BarStatusIndicatorPanel::ResetDrawCaches()
{
	shapeCache_.clear();maskCache_.clear();innerCache_.clear();fadeCache_.clear();
	ringPositioned_.Reset();progressCache_.clear();
}

void BarStatusIndicatorPanel::Draw(UIRendering& renderer,ID2D1DeviceContext* context,const UiSuperellipseClass& main,double lightMaterial)
{
	if(!context)return;
	if(!initialized_)
	{
		constexpr std::array<const wchar_t*,7> resources{L"BarStatusSlideshow",L"BarStatusPin",L"BarStatusNewVersion",L"BarStatusStar",L"BarStatusBell",L"BarStatusInfo",L"BarStatusBolt"};
		for(std::size_t i=0;i<icons_.size();++i)
		{
			auto& icon=icons_[i];icon.Initialization(0,0,RGB(255,255,255),std::nullopt);
			icon.InitializationFromResource(L"UI",resources[i]);icon.enable.Initialization(true);icon.pct.SetDirect(1);
		}
		initialized_=true;
	}
	auto* factory=renderer.ContextFactory(context);
	if(ringFactory_.Get()!=factory||deviceGeneration_!=renderer.GetDeviceGeneration())
	{
		ringFactory_=factory;
		brush_.Reset();ringGeometry_.Reset();ResetDrawCaches();for(auto& icon:icons_)icon.ResetCache();deviceGeneration_=renderer.GetDeviceGeneration();
	}
	if(!brush_&&FAILED(context->CreateSolidColorBrush(D2D1::ColorF(1,1,1,1),&brush_)))return;
	// 按项缓存的渐隐画刷与内侧外形只保留当前仍在布局中的项。
	const auto retired=[&](const auto& cached){return std::none_of(layout_.entries.begin(),layout_.entries.end(),[&](const auto& item){return item.key==cached.first;});};
	std::erase_if(fadeCache_,retired);std::erase_if(innerCache_,retired);
	const double material=ThemeMaterial::ClampWeight(lightMaterial);
	// 强调色边框/图标/文字均属常驻内容：跟随用户内容透明度与 PPT 闲置淡化。
	const double residentContent=renderer.ResidentContentOpacity();
	const double content=ThemeMaterial::ResolveIdleOpacity(residentContent,ThemeMaterial::IdleContentOpacity,renderer.GetResidentIdleFade());
	DrawRing(renderer,context,main,material,content);
	if(layout_.entries.empty())return;

	const auto rounded=[&](const StatusIndicatorEntryLayout& item)
	{
		const auto r=Pixels(item.bounds,zoom_);const FLOAT radius=static_cast<FLOAT>(item.radius*zoom_);
		return D2D1::RoundedRect(r,radius,radius);
	};
	// 上层外形逐个遮挡下层：下层只在外露部分完整绘制（含图标/文字），不靠半透明叠加或省略绘制。
	const auto sameRounded=[](const D2D1_ROUNDED_RECT& a,const D2D1_ROUNDED_RECT& b)
	{
		return a.rect.left==b.rect.left&&a.rect.top==b.rect.top&&a.rect.right==b.rect.right&&a.rect.bottom==b.rect.bottom
			&&a.radiusX==b.radiusX&&a.radiusY==b.radiusY;
	};
	shapeCache_.resize(layout_.entries.size());
	for(std::size_t i=0;i<layout_.entries.size();++i)
	{
		const auto rect=rounded(layout_.entries[i]);auto& cached=shapeCache_[i];
		if(cached.geometry&&sameRounded(cached.rect,rect))continue;
		cached={rect,nullptr};
		if(SUCCEEDED(factory->CreateRoundedRectangleGeometry(rect,&cached.geometry)))++drawObjectsCreated_;
	}
	// 渐隐画刷：停止点（两端是否渐隐、边缘比例）不变即复用，每帧只按文字裁剪区改起止点。
	const auto fadeBrush=[&](std::uint64_t key,bool left,bool right,FLOAT edge,const D2D1_RECT_F& clip)->ID2D1LinearGradientBrush*
	{
		if(!left&&!right)return nullptr;
		auto& cached=fadeCache_[key];
		if(!cached.brush||cached.left!=left||cached.right!=right||cached.edge!=edge)
		{
			cached={left,right,edge,nullptr};
			const std::array<D2D1_GRADIENT_STOP,4> stops{{{0,D2D1::ColorF(0,0,0,left?0.f:1.f)},{edge,D2D1::ColorF(0,0,0,1)},
				{1-edge,D2D1::ColorF(0,0,0,1)},{1,D2D1::ColorF(0,0,0,right?0.f:1.f)}}};
			ComPtr<ID2D1GradientStopCollection> collection;
			if(SUCCEEDED(context->CreateGradientStopCollection(stops.data(),static_cast<UINT32>(stops.size()),&collection)))
			{
				++drawObjectsCreated_;
				if(SUCCEEDED(context->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(clip.left,0),D2D1::Point2F(clip.right,0)),collection.Get(),&cached.brush)))
					++drawObjectsCreated_;
			}
		}
		if(!cached.brush)return nullptr;
		cached.brush->SetStartPoint(D2D1::Point2F(clip.left,0));cached.brush->SetEndPoint(D2D1::Point2F(clip.right,0));
		return cached.brush.Get();
	};
	const FLOAT glow=static_cast<FLOAT>(GlowOutsetDip()*zoom_);
	const COLORREF surface=GetThemeColor(ThemeModeEnum::Dark,ThemeColorEnum::Surface);
	maskCache_.resize(layout_.entries.size());
	std::vector<std::size_t> covers;
	for(std::size_t i=0;i<layout_.entries.size();++i)
	{
		const auto& item=layout_.entries[i];
		const auto* entry=model_.Find(item.key);if(!entry)continue;
		const auto rr=rounded(item);
		const auto area=D2D1::RectF(rr.rect.left-glow,rr.rect.top-glow,rr.rect.right+glow,rr.rect.bottom+glow);
		covers.clear();
		for(std::size_t j=i+1;j<layout_.entries.size();++j)
		{
			if(!shapeCache_[j].geometry||layout_.entries[j].opacity<.02||layout_.entries[j].shape==StatusIndicatorShape::Text
				||!OutsetStatusIndicatorRect(item.bounds,GlowOutsetDip()).Intersects(layout_.entries[j].bounds))continue;
			covers.push_back(j);
		}
		// 遮罩按（区域，依次排除的上层外形）缓存；任一步失败时照常使用部分结果但不缓存。
		ComPtr<ID2D1Geometry> mask;
		auto& cachedMask=maskCache_[i];
		const bool hit=!covers.empty()&&cachedMask.geometry&&cachedMask.excluded.size()==covers.size()
			&&cachedMask.area.left==area.left&&cachedMask.area.top==area.top&&cachedMask.area.right==area.right&&cachedMask.area.bottom==area.bottom
			&&std::equal(covers.begin(),covers.end(),cachedMask.excluded.begin(),[&](std::size_t j,const D2D1_ROUNDED_RECT& r){return sameRounded(shapeCache_[j].rect,r);});
		if(hit)mask=cachedMask.geometry;
		else if(!covers.empty())
		{
			cachedMask={};
			bool complete=true;
			ComPtr<ID2D1RectangleGeometry> full;
			if(SUCCEEDED(factory->CreateRectangleGeometry(area,&full))){++drawObjectsCreated_;mask=full;}else complete=false;
			for(const auto j:covers)
			{
				if(!mask)break;
				ComPtr<ID2D1PathGeometry> next;ComPtr<ID2D1GeometrySink> sink;
				if(FAILED(factory->CreatePathGeometry(&next))||FAILED(next->Open(&sink))){complete=false;continue;}
				++drawObjectsCreated_;
				if(SUCCEEDED(mask->CombineWithGeometry(shapeCache_[j].geometry.Get(),D2D1_COMBINE_MODE_EXCLUDE,nullptr,sink.Get()))&&SUCCEEDED(sink->Close()))mask=next;
				else complete=false;
			}
			if(complete)
			{
				cachedMask.area=area;cachedMask.geometry=mask;
				for(const auto j:covers)cachedMask.excluded.push_back(shapeCache_[j].rect);
			}
		}
		const bool layered=mask||item.opacity<.999;
		// 整项透明度单次合成：停靠组 50%、出现/退场渐隐不会让边框、图标、文字分别叠加。
		if(layered)context->PushLayer(D2D1::LayerParameters1(area,mask.Get(),D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
			D2D1::IdentityMatrix(),static_cast<FLOAT>(std::clamp(item.opacity,0.0,1.0)),nullptr,D2D1_LAYER_OPTIONS1_NONE),nullptr);
		D2D1_MATRIX_3X2_F original{};context->GetTransform(&original);
		const auto press=press_.find(item.key);const double scale=press==press_.end()?1.0:static_cast<double>(press->second.val);
		const D2D1_POINT_2F center{(rr.rect.left+rr.rect.right)/2,(rr.rect.top+rr.rect.bottom)/2};
		if(scale!=1)context->SetTransform(D2D1::Matrix3x2F::Scale(static_cast<FLOAT>(scale),static_cast<FLOAT>(scale),center)*original);

		if(item.shape==StatusIndicatorShape::Text)
		{
			// 小尺寸：文字画在变宽的主按钮内（表面、边框与进度环由主按钮与环负责），裁入文字区并在滚动时两端渐隐。
			if(item.textOpacity>.002&&item.textClip.Width()>.5)
			{
				const auto accent=Accent(StatusIndicatorColor::Display(item.accentArgb,material));
				const auto clip=Pixels(item.textClip,zoom_);
				const FLOAT span=(std::max)(1.0F,clip.right-clip.left),edge=(std::min)(.45F,static_cast<FLOAT>(StatusIndicatorStyle::TextFade*zoom_)/span);
				context->PushLayer(D2D1::LayerParameters1(clip,nullptr,D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,D2D1::IdentityMatrix(),
					1.0F,fadeBrush(item.key,item.fadeLeft,item.fadeRight,edge,clip),D2D1_LAYER_OPTIONS1_NONE),nullptr);
				auto [wordIt,created]=words_.try_emplace(item.key);auto& word=wordIt->second;
				if(created){word.Initialization(0,0,1,StatusIndicatorStyle::CapsuleHeight,DisplayText(entry->spec),StatusIndicatorStyle::TextSize,accent);word.enable.Initialization(true);}
				word.SetStringImmediate(DisplayText(entry->spec));word.color.SetDirect(accent);word.pct.SetDirect(item.textOpacity);
				word.w.SetDirect((std::max)(entry->textWidth+4.0,item.textClip.Width()));word.h.SetDirect(item.bounds.Height());
				word.size.SetDirect(StatusIndicatorStyle::TextSize);word.fontTargetSize=StatusIndicatorStyle::TextSize;
				renderer.SetResidentContentOpacity(residentContent);
				renderer.Word(context,word,UiInheritClass(item.textX,item.bounds.top),DWRITE_FONT_WEIGHT_BOLD,DWRITE_TEXT_ALIGNMENT_LEADING);
				renderer.SetResidentContentOpacity(1);
				context->PopLayer();
			}
			context->SetTransform(original);
			if(layered)context->PopLayer();
			continue;
		}
		// 表面：主栏同源材质（背景透明度、闲置淡化、浅色缩放由常驻表面规则统一处理）。
		UiShapeClass shape(0,0,item.bounds.Width(),item.bounds.Height(),item.radius,item.radius,std::nullopt,surface,std::nullopt);
		shape.enable.Initialization(true);shape.pct.Initialization(BarMainBarFillOpacity);
		shape.themeSurface=true;shape.residentSurface=true;shape.lightMaterial=material;
		shape.lightFillOpacityScale=ThemeMaterial::LightResidentSurfaceOpacityScale;
		renderer.Shape(context,shape,UiInheritClass(item.bounds.left,item.bounds.top),nullptr,false);
		// 悬停/按压同主栏按钮：表面内高亮填充，不用描边或光影。
		if(const auto hover=hover_.find(item.key);hover!=hover_.end()&&hover->second.pct.val>0)
		{
			const COLORREF fill=static_cast<COLORREF>(hover->second.fill.val);
			brush_->SetColor(D2D1::ColorF(GetRValue(fill)/255.f,GetGValue(fill)/255.f,GetBValue(fill)/255.f,static_cast<FLOAT>(std::clamp(static_cast<double>(hover->second.pct.val),0.0,1.0))));
			context->FillRoundedRectangle(rr,brush_.Get());
		}
		const auto accent=Accent(StatusIndicatorColor::Display(item.accentArgb,material));
		// 1 DIP 强调色边框，与主栏边框同粗细，点光规则同主栏。
		const auto frameMaterial=ThemeMaterial::Resolve(material,surface,accent);
		const double frameOpacity=.9*content;
		if(!renderer.DrawPointLightFrame(context,accent,frameMaterial,UiFrameLightColorEnum::Frame,true,1,-1,
			frameOpacity,frameOpacity,static_cast<FLOAT>(StatusIndicatorStyle::FrameWidth*zoom_),&rr,nullptr))
		{
			brush_->SetColor(D2D1::ColorF(GetRValue(accent)/255.f,GetGValue(accent)/255.f,GetBValue(accent)/255.f,static_cast<FLOAT>(frameOpacity)));
			context->DrawRoundedRectangle(rr,brush_.Get(),static_cast<FLOAT>(StatusIndicatorStyle::FrameWidth*zoom_));
		}
		auto& icon=icons_[static_cast<std::size_t>(item.icon)];
		icon.w.SetDirect(item.iconSize);icon.h.SetDirect(item.iconSize);icon.color1->SetDirect(accent);icon.pct.SetDirect(1);
		UIRendering::FontTargetScope fontTarget(renderer,press==press_.end()?1.0:static_cast<double>(press->second.tar));
		renderer.SetResidentContentOpacity(residentContent);
		renderer.Svg(context,icon,UiInheritClass(item.iconCenterX-item.iconSize/2,item.iconCenterY-item.iconSize/2));
		if(item.shape==StatusIndicatorShape::Capsule&&item.textOpacity>.002&&item.textClip.Width()>.5)
		{
			// 文字裁入胶囊内侧圆角，滚动时两端线性渐隐，不留矩形切口。
			const auto clip=Pixels(item.textClip,zoom_);
			const FLOAT inset=static_cast<FLOAT>(zoom_);
			const auto innerRect=D2D1::RoundedRect(D2D1::RectF(rr.rect.left+inset,rr.rect.top+inset,rr.rect.right-inset,rr.rect.bottom-inset),
				(std::max)(0.0F,rr.radiusX-inset),(std::max)(0.0F,rr.radiusY-inset));
			auto& inner=innerCache_[item.key];
			if(!inner.geometry||!sameRounded(inner.rect,innerRect))
			{
				inner={innerRect,nullptr};
				if(SUCCEEDED(factory->CreateRoundedRectangleGeometry(innerRect,&inner.geometry)))++drawObjectsCreated_;
			}
			const FLOAT span=(std::max)(1.0F,clip.right-clip.left),edge=(std::min)(.45F,static_cast<FLOAT>(StatusIndicatorStyle::TextFade*item.textScale*zoom_)/span);
			context->PushLayer(D2D1::LayerParameters1(clip,inner.geometry.Get(),D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,D2D1::IdentityMatrix(),
				1.0F,fadeBrush(item.key,item.fadeLeft,item.fadeRight,edge,clip),D2D1_LAYER_OPTIONS1_NONE),nullptr);
			auto [wordIt,created]=words_.try_emplace(item.key);auto& word=wordIt->second;
			if(created){word.Initialization(0,0,1,StatusIndicatorStyle::CapsuleHeight,DisplayText(entry->spec),StatusIndicatorStyle::TextSize,accent);word.enable.Initialization(true);}
			const auto text=DisplayText(entry->spec);
			word.SetStringImmediate(text);word.color.SetDirect(accent);word.pct.SetDirect(item.textOpacity);
			word.w.SetDirect((std::max)(entry->textWidth*item.textScale+4.0,item.textClip.Width()));word.h.SetDirect(item.bounds.Height());
			word.size.SetDirect(StatusIndicatorStyle::TextSize*item.textScale);word.fontTargetSize=StatusIndicatorStyle::TextSize;
			renderer.Word(context,word,UiInheritClass(item.textX,item.bounds.top),DWRITE_FONT_WEIGHT_BOLD,DWRITE_TEXT_ALIGNMENT_LEADING);
			context->PopLayer();
		}
		renderer.SetResidentContentOpacity(1);
		context->SetTransform(original);
		if(layered)context->PopLayer();
	}
}


int BarStatusIndicatorPanel::RunOffscreenTest(BarUISetClass& owner)
{
	// 使用真实命令队列、DWrite/D2D与呈现后命中；只替代窗口提交，不创建HWND。
	int failures=0;
	int assertion=0;
	const auto check=[&](bool condition){++assertion;if(!condition){++failures;std::fprintf(stderr,"[StatusIndicator] FAIL assertion %d\n",assertion);}};
	const bool previousAnimation=UiAnimationEnabled;UiAnimationEnabled=false;
	const auto root=owner.superellipseMap[BarUISetSuperellipseEnum::MainButton];
	StatusIndicatorSpec first;first.key=0xDA00000000000001ULL;first.text=L"放映模式";first.accentArgb=0xFFC43E1C;first.icon=StatusIndicatorIcon::Slideshow;
	auto second=first;second.key++;second.text=L"A very long status message to exercise scrolling";second.accentArgb=0xFF2EA043;second.icon=StatusIndicatorIcon::NewVersion;
	PublishStatusIndicator(first);PublishStatusIndicator(second);
	Advance(owner,1,1,1,false,false);
	StatusIndicatorLayoutInput input;input.mainCenterX=root->x.val;input.mainCenterY=root->y.val;
	input.mainWidth=root->w.val;input.mainHeight=root->h.val;input.mainN=root->n->val;input.baseBounds={0,0,800,800};input.work=input.baseBounds;
	const auto layout=[&](){Layout(input,1);};layout();
	check(model_.Count()==2&&model_.FrontKey()==first.key);
	check(model_.Find(first.key)&&model_.Find(first.key)->textWidth>0);
	check(StatusIndicatorTextOverflow(model_.Find(first.key)->textWidth)==0);
	auto front=layout_.entries.back();
	check(front.key==first.key&&front.shape==StatusIndicatorShape::Capsule
		&&std::abs((front.bounds.top+front.bounds.bottom)/2-StatusIndicatorEdgeY(input_))<1e-6);
	ExMessage message{};message.x=static_cast<short>((front.bounds.left+front.bounds.right)/2);message.y=static_cast<short>((front.bounds.top+front.bounds.bottom)/2);
	message.message=WM_LBUTTONDOWN;
	check(!Pointer(owner,message,false,false,nullptr)); // 未提交的候选几何不能命中。
	CommitPresented();
	const auto click=[&](const StatusIndicatorEntryLayout& item,bool cancel=false)
	{
		ExMessage event{};event.x=static_cast<short>(item.iconCenterX);event.y=static_cast<short>(item.iconCenterY);
		event.message=WM_LBUTTONDOWN;event.lbutton=true;bool accepted=false;
		check(Pointer(owner,event,false,false,&accepted)&&!accepted);
		event.message=WM_LBUTTONUP;event.lbutton=false;Pointer(owner,event,cancel,false,&accepted);
		return accepted;
	};
	const auto settle=[&](){Advance(owner,1,1,1,false,false);layout();CommitPresented();};
	check(!click(front,true));settle();
	check(model_.Find(first.key)->phase==StatusIndicatorPhase::Expanded);
	check(click(layout_.entries.back()));settle();
	check(model_.DockedCount()==1&&model_.FrontKey()==second.key);
	// 单个方块点击就地重新展开，再点胶囊收回。
	const auto findLayout=[&](std::uint64_t key)->const StatusIndicatorEntryLayout*
	{ for(const auto& item:layout_.entries)if(item.key==key)return &item;return nullptr; };
	{
		model_.ClickDocked(first.key,Now());settle();
		const auto* reopened=findLayout(first.key);
		check(model_.Reexpanded()&&reopened&&reopened->shape==StatusIndicatorShape::Capsule&&reopened->role==StatusIndicatorRole::Capsule);
		if(reopened)check(click(*reopened));settle();
		check(!model_.Reexpanded()&&model_.Find(first.key)->phase==StatusIndicatorPhase::Docked);
	}
	if(const auto* capsule=findLayout(second.key))check(click(*capsule));
	settle();
	check(model_.DockedCount()==2&&!model_.FanOpen());
	check(click(layout_.entries.back()));settle();
	check(model_.FanOpen()&&model_.FanProgress()==1&&!layout_.entries.empty());
	const auto overflow=OverflowBounds();check(!IsRectEmpty(&overflow));
	check(click(layout_.entries.back()));settle();
	check(model_.Selected()!=0);
	{std::lock_guard lock(presentedMutex_);check(!presented_.entries.empty()&&presented_.entries.back().role==StatusIndicatorRole::Fan);}

	PublishStatusIndicatorProgress(first.key,.6f,false);Advance(owner,1,1,1,false,false);layout();
	check(std::abs(model_.Find(first.key)->progress.display-.6)<.001&&layout_.rings[1].progress&&layout_.rings[1].opacity>0);
	Advance(owner,1,1,1,true,false);layout();check(std::none_of(layout_.rings.begin(),layout_.rings.end(),[](const auto& ring){return ring.opacity>0;}));
	Advance(owner,1,1,1,false,false);layout();CommitPresented();
	auto& renderer=owner.spec;renderer.SetFrameZoom(1);
	const auto ready=owner.specTarget.Ensure(Inkeys::UI::RenderPipeline::GetDeviceEpoch(),800,800);
	check(SUCCEEDED(ready));
	if(SUCCEEDED(ready))
	{
		auto* context=owner.specTarget.DeviceContext();
		const auto draw=[&]()
		{
			context->BeginDraw();context->SetTransform(D2D1::Matrix3x2F::Identity());context->Clear(D2D1::ColorF(0,0,0,0));
			renderer.Superellipse(context,*root,UiInheritClass(root->x.val-root->w.val/2,root->y.val-root->h.val/2));
			Draw(renderer,context,*root,0);
			const auto result=context->EndDraw();check(SUCCEEDED(result));renderer.HandleFrameEndDrawResult(result);
		};
		model_.ClickOutside(Now());model_.Advance(Now(),1,1,false);layout();draw();
		check(std::all_of(icons_.begin(),icons_.begin()+3,[](auto& icon){return !icon.svg.GetVal().empty();}));
		check(icons_[static_cast<std::size_t>(StatusIndicatorIcon::Slideshow)].cacheBitmap!=nullptr);
		check(icons_[static_cast<std::size_t>(StatusIndicatorIcon::NewVersion)].cacheBitmap!=nullptr);
		model_.ClickDocked(second.key,Now());model_.Advance(Now(),1,1,false);
		model_.ClickDocked(second.key,Now());model_.Advance(Now(),1,1,false);layout();draw();
		check(model_.Selected()==second.key&&words_.count(second.key)==1);
		// 真正绘制同时可见的进度淡出层与普通淡入层，覆盖两种遮罩身份。
		auto third=second;third.key++;third.accentArgb=0xFF1F4FB8;
		const double ringNow=Now();model_.Publish(third,ringNow);model_.Advance(ringNow,0,1,true);
		model_.Advance(ringNow+.15,.15,1,true);layout();
		check(layout_.rings[0].progress&&!layout_.rings[1].progress&&layout_.rings[0].opacity>0&&layout_.rings[1].opacity>0);
		draw();
		// 布局不变的连续帧：外形、遮罩、环位置、进度段与渐隐画刷全部命中缓存，不再新建。
		const auto created=drawObjectsCreated_;
		draw();
		check(created>0&&drawObjectsCreated_==created);
		// 缓存键失效：主按钮平移后，沿用缓存的绘制须与清空缓存后重画逐像素一致（外形、遮罩、环位置、进度段都按新位置重建）。
		check(std::any_of(maskCache_.begin(),maskCache_.end(),[](const auto& cached){return cached.geometry!=nullptr;}));
		const auto readPixels=[&]
		{
			std::vector<std::uint32_t> pixels;
			auto* target=owner.specTarget.TargetBitmap();if(!target)return pixels;
			ComPtr<ID2D1Bitmap1> readable;D2D1_MAPPED_RECT map{};
			const auto props=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ|D2D1_BITMAP_OPTIONS_CANNOT_DRAW,target->GetPixelFormat());
			const auto size=target->GetPixelSize();
			if(FAILED(context->CreateBitmap(size,nullptr,0,&props,&readable))||FAILED(readable->CopyFromBitmap(nullptr,target,nullptr))
				||FAILED(readable->Map(D2D1_MAP_OPTIONS_READ,&map)))return pixels;
			pixels.resize(static_cast<std::size_t>(size.width)*size.height);
			for(UINT32 y=0;y<size.height;++y)
			{
				const auto* row=reinterpret_cast<const std::uint32_t*>(map.bits+static_cast<std::size_t>(y)*map.pitch);
				std::copy(row,row+size.width,pixels.begin()+static_cast<std::ptrdiff_t>(static_cast<std::size_t>(y)*size.width));
			}
			readable->Unmap();return pixels;
		};
		const double originalX=root->x.val;
		root->x.SetDirect(originalX+9);input.mainCenterX=root->x.val;layout();draw();
		const auto cachedPixels=readPixels();
		ResetDrawCaches();draw();
		check(!cachedPixels.empty()&&cachedPixels==readPixels());
		root->x.SetDirect(originalX);input.mainCenterX=root->x.val;layout();
	}
	model_.Retire(first.key,model_.Now());layout();CommitPresented();
	{std::lock_guard lock(presentedMutex_);check(std::none_of(presented_.entries.begin(),presented_.entries.end(),[&](const auto& hit){return hit.key==first.key&&hit.role!=StatusIndicatorRole::None;}));}
	// 清理测试发布，后续离屏用例沿用原始主栏状态和动画偏好。
	model_=StatusIndicatorModel{};layout_={};simulated_.clear();hover_.clear();hoverVisual_.Reset();press_.clear();words_.clear();pointer_.Reset();
	{std::lock_guard lock(presentedMutex_);presented_={};}
	{std::lock_guard lock(commandsMutex);commands.clear();}
	countSnapshot.store(0);debugCountSnapshot.store(0);deadlineTicks_.store(0);
	UiAnimationEnabled=previousAnimation;
	return failures;
}

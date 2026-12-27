module;
#include <algorithm>
#include <cmath>
#include <optional>

export module Inkeys.UI.UI3.PanelMotion;

import Inkeys.UI.UI3.Animation;
import Inkeys.UI.UI3.AnimationRange;

// 面板开合动效：从触发按钮（锚点）展开到面板矩形的姿态、父子姿态组合、贴边适配与开合时间线。
// 橡皮、撤回、图形属性、白板菜单、形状编辑器与组件页预览共用；几何用 double 精度矩形，避免浮点截断改变像素。
export namespace Inkeys::UI::UI3
{
	struct UiRectD
	{
		double left = 0, top = 0, right = 0, bottom = 0;
		double Width() const noexcept { return right - left; }
		double Height() const noexcept { return bottom - top; }
		bool Contains(double x, double y) const noexcept
		{ return x >= left && x < right && y >= top && y < bottom; }
		friend bool operator==(const UiRectD&, const UiRectD&) = default;
	};
	struct UiSurfacePose
	{
		double scale=1,x=0,y=0;
		UiRectD Apply(UiRectD r) const noexcept
		{ return {r.left*scale+x,r.top*scale+y,r.right*scale+x,r.bottom*scale+y}; }
		friend bool operator==(const UiSurfacePose&,const UiSurfacePose&)=default;
	};
	inline UiSurfacePose UiComposeSurfacePose(UiSurfacePose parent,UiSurfacePose child) noexcept
	{ return {parent.scale*child.scale,parent.x+child.x*parent.scale,parent.y+child.y*parent.scale}; }
	inline UiSurfacePose UiResolveSurfacePose(UiRectD panel,UiRectD anchor,
		double geometry,double compactWidth) noexcept
	{
		const auto centerX=[](UiRectD r){ return (r.left+r.right)/2; };
		const auto centerY=[](UiRectD r){ return (r.top+r.bottom)/2; };
		const double compact=(std::clamp)(compactWidth/(std::max)(1.0,panel.Width()),0.01,1.0);
		// Back几何不裁到0..1；只防非正缩放，alpha在独立时间线上有界。
		const double scale=(std::max)(0.001,compact+(1-compact)*geometry);
		const double cx=centerX(anchor)+(centerX(panel)-centerX(anchor))*geometry;
		const double cy=centerY(anchor)+(centerY(panel)-centerY(anchor))*geometry;
		return {scale,cx-centerX(panel)*scale,cy-centerY(panel)*scale};
	}
	inline UiSurfacePose UiFitSurfacePose(UiSurfacePose pose,UiRectD shell,UiRectD work) noexcept
	{
		const auto actual=pose.Apply(shell);
		// 贴边缩放的浮点尾差不能使整轴跳过夹紧；容差内保证clamp上下界有序。
		constexpr double epsilon=1e-6;
		if(actual.Width()<=work.Width()+epsilon)pose.x+=(std::clamp)(actual.left,work.left,(std::max)(work.left,work.right-actual.Width()))-actual.left;
		if(actual.Height()<=work.Height()+epsilon)pose.y+=(std::clamp)(actual.top,work.top,(std::max)(work.top,work.bottom-actual.Height()))-actual.top;
		return pose;
	}
	// 打开段（EaseOutBack）完整段的进度区间 [0, 峰值]。
	[[nodiscard]] inline UiScalarRange UiPanelOpenProgressRange() noexcept
	{
		return { 0.0, UiGetCurveExtrema(UiCurveEnum::EaseOutBack).maximum };
	}
	// 保守区间 [1−峰值, 峰值]：在打开回弹之外再含对称的下冲，与迁移前的相位网格 {0,1,峰值,1−峰值} 逐值相同。
	// 下冲一侧不能省：按钮靠栏端、面板被横向限位时，紧凑态越过锚点的那一边会决定预览相机的横向边界。
	[[nodiscard]] inline UiScalarRange UiPanelBounceProgressRange() noexcept
	{
		const double peak = UiGetCurveExtrema(UiCurveEnum::EaseOutBack).maximum;
		return { 1.0 - peak, peak };
	}
	// 在打开峰值处反向一次：关闭段（EaseInBack）从当前值续接，进度最高到 峰值·(1−InBack 最小值)（= 峰值²）。
	// 多次在峰值处反向可继续叠加，任何静态包络都覆盖不了；调用方按需要的语义选择区间。
	[[nodiscard]] inline double UiPanelReversalPeak() noexcept
	{
		return UiGetCurveExtrema(UiCurveEnum::EaseOutBack).maximum
			* (1.0 - UiGetCurveExtrema(UiCurveEnum::EaseInBack).minimum);
	}
	// 窗口只跟随已开始的这一段。反向后 startV 已是改向时的实际位置。
	[[nodiscard]] inline UiScalarRange UiPanelMotionRange(const UiValueClass& value) noexcept
	{
		auto range=UiPredictRange(value);
		if(value.val==value.tar && !value.hasMiddleV && value.dur>0)
		{
			// Back 曲线中途可能经过目标，此时 UiPredictRange 的稳定单点不足以覆盖余段。
			const auto curve=UiGetCurveExtrema(value.activeCurve);
			range=UiResolveSegmentRange(value.startV,value.tar,curve.minimum,curve.maximum);
		}
		return range;
	}
	// 首次开合预留一次峰值反向；连续反向时还要从真实段起点求极值，不能逐帧放大当前值。
	[[nodiscard]] inline UiScalarRange UiPanelReservationRange(const UiValueClass& value) noexcept
	{
		const auto range=UiPanelMotionRange(value);
		return {(std::min)(range.minimum,UiPanelBounceProgressRange().minimum),
			(std::max)(range.maximum,UiPanelReversalPeak())};
	}
	// 面板从锚点展开的静态包络：宽、高各自从紧凑尺寸线性插值到面板尺寸，中心从锚点中心线性移到面板中心。
	// 各边都是进度的仿射函数，只需取进度区间两端；区间由调用方按语义给出（完整开段、单次反向等）。
	[[nodiscard]] inline UiRectD UiPanelEnvelope(UiRectD panel, double anchorX, double anchorY,
		double compactWidth, double compactHeight, UiScalarRange progress) noexcept
	{
		const double panelX=(panel.left+panel.right)/2,panelY=(panel.top+panel.bottom)/2;
		const auto at=[&](double p)
		{
			const double width=compactWidth+(panel.Width()-compactWidth)*p;
			const double height=compactHeight+(panel.Height()-compactHeight)*p;
			const double x=anchorX+(panelX-anchorX)*p,y=anchorY+(panelY-anchorY)*p;
			return UiRectD{x-width/2,y-height/2,x+width/2,y+height/2};
		};
		const auto a=at(progress.minimum),b=at(progress.maximum);
		return {(std::min)(a.left,b.left),(std::min)(a.top,b.top),(std::max)(a.right,b.right),(std::max)(a.bottom,b.bottom)};
	}
	// 等比开合（UiResolveSurfacePose）的包络：紧凑倍率同样作用于宽和高。
	[[nodiscard]] inline UiRectD UiSurfaceEnvelope(UiRectD panel,UiRectD anchor,double compactWidth,UiScalarRange progress) noexcept
	{
		const double compact=(std::clamp)(compactWidth/(std::max)(1.0,panel.Width()),0.01,1.0);
		return UiPanelEnvelope(panel,(anchor.left+anchor.right)/2,(anchor.top+anchor.bottom)/2,
			panel.Width()*compact,panel.Height()*compact,progress);
	}
	// UiFitSurfacePose 可能在段内才触边。保留原包络（超宽或超高时不夹取），再覆盖两端贴边的最大尺寸。
	[[nodiscard]] inline UiRectD UiFitSurfaceEnvelope(UiRectD bounds,UiRectD work,double width,double height) noexcept
	{
		return {(std::min)(bounds.left,work.right-width),(std::min)(bounds.top,work.bottom-height),
			(std::max)(bounds.right,work.left+width),(std::max)(bounds.bottom,work.top+height)};
	}
	class UiPanelMotion
	{
	public:
		bool Retarget(bool open,double duration,const UiTimelineClass* parent=nullptr)
		{
			if(open==requested_)return false;
			requested_=open;double phase=0;
			if(parent && parent->CanJoin()){duration=parent->GetRemainingDuration();phase=parent->GetProgress();}
			const auto geometry=open?UiCurveEnum::EaseOutBack:UiCurveEnum::EaseInBack;
			const auto opacity=open?UiCurveEnum::EaseOutSine:UiCurveEnum::EaseInSine;
			geometry_.SetTar(open?1:0,duration,std::nullopt,false,{geometry,geometry,phase,phase>0});
			opacity_.SetTar(open?1:0,duration,std::nullopt,false,{opacity,opacity,phase,phase>0});
			timeline_.Restart(duration);return true;
		}
		bool Advance(const UiAnimationAdvanceContextClass& context)
		{
			// 同一帧内反向只改目标；底层把dt<=0当作立即完成，此处保留当前姿态。
			if(timeline_.IsActive() && UiHoldOnZeroDt(context))return true;
			const auto g=UiAdvanceAnimation(geometry_,context),a=UiAdvanceAnimation(opacity_,context);
			if(!context.animationEnabled)timeline_.Restart(0);else timeline_.Advance(context.dtSeconds,context.speedRate);
			// 默认时长恰好落在整帧边界时消除浮点尾差，确保换边中点和绘制属性落在同一帧。
			if(timeline_.IsActive() && timeline_.GetRemainingDuration()<=0.000000001)
			{
				timeline_.Restart(0);geometry_.SetDirect(requested_?1:0);opacity_.SetDirect(requested_?1:0);
				return true;
			}
			return g.changed || g.active || a.changed || a.active || timeline_.IsActive();
		}
		bool Active() const noexcept { return timeline_.IsActive(); }
		bool Visible() const noexcept { return requested_ || timeline_.IsActive() || static_cast<double>(opacity_.val)>0; }
		double Geometry() const noexcept { return geometry_.val; }
		UiScalarRange MotionRange() const noexcept
		{ return Active()?UiPanelMotionRange(geometry_):UiScalarRange{Geometry(),Geometry()}; }
		UiScalarRange ReservationRange() const noexcept
		{ return Active()?UiPanelReservationRange(geometry_):UiScalarRange{Geometry(),Geometry()}; }
		double TargetGeometry() const noexcept { return geometry_.tar; }
		double Opacity() const noexcept { return (std::clamp)(static_cast<double>(opacity_.val),0.0,1.0); }
		const UiTimelineClass& Timeline() const noexcept { return timeline_; }
	private:
		bool requested_=false;
		UiValueClass geometry_{0.0};
		UiPctClass opacity_{0.0};
		UiTimelineClass timeline_;
	};
	// 换边：先在前半程收拢、透明后在新的一侧展开，与绘制属性的 0.5 关键帧一致。
	struct UiSideSwitchDurations
	{
		double collapse=0,expand=0;
	};
	inline UiSideSwitchDurations UiResolveSideSwitchDurations(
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
	// 换边状态：收拢段时长在换边开始时确定一次，展开段时长保留到透明中点。
	struct UiSideSwitchPlan
	{
		bool active=false;
		double expandDuration=0;
		// 返回本帧开合使用的时长：刚开始换边时为收拢段时长，否则为 duration。
		double Update(bool switching,double duration,const UiTimelineClass* parent,double dt,double speed) noexcept
		{
			if(switching && !active)
			{
				const auto durations=UiResolveSideSwitchDurations(duration,parent,dt,speed);
				expandDuration=durations.expand;active=true;
				return durations.collapse;
			}
			if(!switching)active=false;
			return duration;
		}
		// 推进前计算：帧步跨过透明中点时交给展开段的余量，避免相较绘制属性慢一帧。
		static double CarryDt(bool switching,const UiAnimationAdvanceContextClass& context,const UiPanelMotion& lead) noexcept
		{
			const double dt=context.dtSeconds,speed=context.speedRate;
			if(!switching || !context.animationEnabled || !std::isfinite(dt) || dt<=0 || !std::isfinite(speed) || speed<=0)return 0;
			const double collapseSeconds=lead.Active()?lead.Timeline().GetRemainingDuration()/speed:0;
			return (std::max)(0.0,dt-collapseSeconds);
		}
	};
	struct UiPanelFrame
	{
		// expandedPose 为展开态姿态（几何进度 1，含父级），只供字号取整目标使用；
		// 收起端紧凑倍率不参与取整，开合全程修正系数恒定，文字与面板等比。后续用户展开倍率须乘在此姿态上。
		UiSurfacePose pose, expandedPose;
		double opacity = 0.0;
		bool visible = false;
	};
	// 固定属性与白板面板统一从触发按钮解析几何、父级姿态及透明度，不各自编排递归图。
	inline UiPanelFrame UiResolvePanelFrame(
		const UiPanelMotion& motion, UiRectD panel,
		UiRectD anchor, double compactWidth,
		const UiPanelFrame* parent = nullptr) noexcept
	{
		UiPanelFrame frame;
		frame.pose = UiResolveSurfacePose(panel, anchor, motion.Geometry(), compactWidth);
		frame.expandedPose = UiResolveSurfacePose(panel, anchor, 1.0, compactWidth);
		frame.opacity = motion.Opacity();
		frame.visible = motion.Visible() && frame.opacity > 0.000001;
		if (parent)
		{
			frame.pose = UiComposeSurfacePose(parent->pose, frame.pose);
			frame.expandedPose = UiComposeSurfacePose(parent->expandedPose, frame.expandedPose);
			frame.opacity *= parent->opacity;
			frame.visible = frame.visible && parent->visible && frame.opacity > 0.000001;
		}
		return frame;
	}
}

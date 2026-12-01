module;
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <string_view>
#include "../../Drawing/Draw3/Draw3.SpeedEraser.h"

export module Inkeys.UI.Bar.EraserAttributeLayout;
export import Inkeys.UI.Bar.Metrics;

using namespace Inkeys::UI::UI3;

export namespace Inkeys::UI::Bar
{
	struct EraserAttributeRect
	{
		double left = 0, top = 0, right = 0, bottom = 0;
		double Width() const noexcept { return right - left; }
		double Height() const noexcept { return bottom - top; }
		bool Contains(double x, double y) const noexcept
		{ return x >= left && x < right && y >= top && y < bottom; }
		friend bool operator==(const EraserAttributeRect&, const EraserAttributeRect&) = default;
	};
	enum class EraserAttributeItem : int
	{
		Clear, Small, Medium, Large, Automatic, Extension, Low, Normal, High, Settings, Palm,
		Count, None = -1
	};
	// None 在动作列表中表示灵活分割线；items 仍按按钮语义索引。
	inline constexpr std::array<EraserAttributeItem,4> DefaultEraserAttributeActions{
		EraserAttributeItem::Clear,EraserAttributeItem::None,EraserAttributeItem::Automatic,EraserAttributeItem::Palm};
	struct EraserAttributeLayout
	{
		EraserAttributeRect panel, menu, previewRegion, automatic, automaticDivider, palm, menuTitle, anchor, work;
		std::array<EraserAttributeRect,3> previews{}, previewClips{};
		std::array<EraserAttributeRect, 11> items{};
		std::array<EraserAttributeRect, 2> dividers{};
		std::size_t fixedDividerIndex = 0;
		std::array<double, 3> previewDiameters{};
		Inkeys::Drawing::Draw3::EraserShape shape = Inkeys::Drawing::Draw3::EraserShape::Circle;
		double previewCornerRadius = 6;
		bool below = false, reversed = false, menuBelow = false, horizontalOverflow = false;
		// 小尺寸不含清空；省略的分割线为空矩形。
		bool compact = false;
		friend bool operator==(const EraserAttributeLayout&, const EraserAttributeLayout&) = default;
	};
	struct EraserAttributeLayoutInput
	{
		EraserAttributeRect main, anchor, work;
		// 非居中底栏的小尺寸面板受主按钮外侧边限制。
		EraserAttributeRect mainButton;
		bool limitToMainButton = false;
		double dpiScale = 1, zoom = 1;
		Inkeys::Drawing::Draw3::EraserShape shape = Inkeys::Drawing::Draw3::EraserShape::Circle;
		bool below = false, reversed = false;
		int lockedMenuSide = -1;
		// 直拖或方向过渡沿用已呈现侧，不能因临时工作区坐标立即翻边。
		bool lockPanelSide = false;
		// 界面尺寸：小尺寸面板高 42.5，按钮 1×1，去掉清空按钮。
		BarSizeMode sizeMode = BarSizeMode::Large;
		// 由已规范化列表提供排列；尺寸值为三档预览的语义索引。
		std::array<std::size_t,3> sizes{0,1,2};
		std::array<EraserAttributeItem,4> actions=DefaultEraserAttributeActions;
		// 测试可以注入大于面板高度的直径，生产始终传三档基础尺寸。
		std::array<float, 3> diametersDip{
			static_cast<float>(Inkeys::Drawing::Draw3::SpeedEraser::BaseSizePresets[0]),
			static_cast<float>(Inkeys::Drawing::Draw3::SpeedEraser::BaseSizePresets[1]),
			static_cast<float>(Inkeys::Drawing::Draw3::SpeedEraser::BaseSizePresets[2])};
	};
	inline EraserAttributeRect OffsetEraserRect(EraserAttributeRect r, double x, double y) noexcept
	{ return {r.left+x, r.top+y, r.right+x, r.bottom+y}; }
	inline EraserAttributeRect IntersectEraserRect(EraserAttributeRect a, EraserAttributeRect b) noexcept
	{
		return { (std::max)(a.left,b.left), (std::max)(a.top,b.top),
			(std::max)((std::max)(a.left,b.left),(std::min)(a.right,b.right)),
			(std::max)((std::max)(a.top,b.top),(std::min)(a.bottom,b.bottom)) };
	}
	inline int ResolveEraserAttributeRelease(int pressed,int hit,bool inside,bool cancelled) noexcept
	{
		if(cancelled || !inside || pressed<0)return -1;
		const bool automatic=(pressed==4 || pressed==5) && (hit==4 || hit==5);
		return hit==pressed || automatic?pressed:-1;
	}
	inline double EraserRectCenterX(EraserAttributeRect r) noexcept { return (r.left+r.right)/2; }
	inline double EraserRectCenterY(EraserAttributeRect r) noexcept { return (r.top+r.bottom)/2; }
	inline EraserAttributeLayoutInput RebaseEraserAttributeLayoutInput(
		EraserAttributeLayoutInput input,EraserAttributeRect anchor) noexcept
	{
		const double x=EraserRectCenterX(anchor)-EraserRectCenterX(input.anchor);
		const double y=EraserRectCenterY(anchor)-EraserRectCenterY(input.anchor);
		input.main=OffsetEraserRect(input.main,x,y);
		input.mainButton=OffsetEraserRect(input.mainButton,x,y);
		input.anchor=OffsetEraserRect(input.anchor,x,y);
		input.work=OffsetEraserRect(input.work,x,y);
		return input;
	}
	inline bool EraserAttributeCircleContains(EraserAttributeRect circle,double expansion,double x,double y) noexcept
	{
		const double radius=(std::max)(0.0,circle.Width()/2+expansion);
		const double dx=x-EraserRectCenterX(circle),dy=y-EraserRectCenterY(circle);
		return dx*dx+dy*dy<=radius*radius;
	}
	inline bool EraserAttributePreviewContains(EraserAttributeRect rect,
		Inkeys::Drawing::Draw3::EraserShape shape, double cornerRadius, double expansion, double x, double y) noexcept
	{
		if (shape == Inkeys::Drawing::Draw3::EraserShape::Circle)
			return EraserAttributeCircleContains(rect, expansion, x, y);
		const double hx = (std::max)(0.0, rect.Width() / 2 + expansion);
		const double hy = (std::max)(0.0, rect.Height() / 2 + expansion);
		const double radius = (std::clamp)(cornerRadius + expansion, 0.0, (std::min)(hx, hy));
		const double qx = std::abs(x - EraserRectCenterX(rect)) - hx + radius;
		const double qy = std::abs(y - EraserRectCenterY(rect)) - hy + radius;
		return std::hypot((std::max)(qx, 0.0), (std::max)(qy, 0.0)) + (std::min)((std::max)(qx, qy), 0.0) <= radius;
	}
	inline EraserAttributeRect EraserAttributeSelectionOutline(EraserAttributeRect rect, double scale) noexcept
	{
		const double outset = 3.5 * scale; // 外缘留 3 DIP，1 DIP 描边取中心线。
		return { rect.left - outset, rect.top - outset, rect.right + outset, rect.bottom + outset };
	}
	inline constexpr double EraserAttributeCircleGapDip=16.0;
	inline constexpr double EraserAttributeStandardGapDip=5.0;
	inline constexpr double EraserAttributeAutomaticArrowWidthDip=20.0;
	// 与主栏一致：分割线位于相邻按钮5 DIP间隙正中，线两侧各留 (5-1)/2 DIP。
	inline constexpr double EraserAttributeDividerGapDip=(EraserAttributeStandardGapDip-1.0)/2;
	inline EraserAttributeLayout ResolveEraserAttributeLayout(const EraserAttributeLayoutInput& input) noexcept
	{
		using namespace Inkeys::Drawing::Draw3::SpeedEraser;
		EraserAttributeLayout r;r.anchor=input.anchor;r.work=input.work;
		const double zoom=std::isfinite(input.zoom) && input.zoom>0?input.zoom:1;
		const double dpi=std::isfinite(input.dpiScale) && input.dpiScale>0?input.dpiScale:1;
		r.shape=input.shape;r.previewCornerRadius=6*dpi/zoom;
		const bool compact=input.sizeMode==BarSizeMode::Compact;r.compact=compact;
		const auto& sizeMetrics=ResolveBarSizeMetrics(input.sizeMode);
		const double height=input.main.Height()>0?input.main.Height():sizeMetrics.barHeight;
		const double button=compact?sizeMetrics.one:ButtonTwoSideDip,arrow=EraserAttributeAutomaticArrowWidthDip;
		const double autoWidth=button+arrow,available=(std::max)(1.0,input.work.Width());
		DisplayScale display;display.dipPerPixelX=display.dipPerPixelY=static_cast<float>(1/dpi);
		double diameters=0;
		for(size_t i=0;i<3;++i)
		{
			// 工具DIP先到画布像素，再除UI父倍率；稳定展开恢复为同一个实际直径。
			r.previewDiameters[i]=DiameterToCanvasPx(input.diametersDip[i],display)/zoom;
			diameters+=Inkeys::Drawing::Draw3::ResolveEraserHalfSize(input.shape,static_cast<float>(r.previewDiameters[i]/2)).x*2;
		}
		const double stroke=ButtonFrameThicknessDip;
		// 所有工作区均使用正常留白；极窄时只裁剪面板，不进入紧凑布局。
		const double gap=EraserAttributeStandardGapDip,circleGap=EraserAttributeCircleGapDip;
		const double circleSide=diameters+circleGap*4;
		using Item=EraserAttributeItem;
		// Small 代表整段预览；固定与灵活分割线等宽，输出按从左到右编号。
		std::array<Item,6> slots{Item::Small,Item::None};
		std::size_t count=2;
		auto actions=input.actions;
		auto actionEnd=actions.end();
		if(compact)actionEnd=std::remove(actions.begin(),actionEnd,Item::Clear);
		for(auto it=actions.begin();it!=actionEnd;++it)
		{
			// 隐藏清空后，紧邻固定分割线或位于右组末尾的灵活分割线一并省略。
			if(compact && *it==Item::None && (it==actions.begin() || it+1==actionEnd))continue;
			slots[count++]=*it;
		}
		if(input.reversed)
		{
			// 先倒转整列，再恢复每个分割线之间的段内顺序。
			const auto end=slots.begin()+count;
			std::reverse(slots.begin(),end);
			for(auto begin=slots.begin();begin!=end;)
			{
				const auto divider=std::find(begin,end,Item::None);
				std::reverse(begin,divider);
				begin=divider==end?end:divider+1;
			}
		}
		const double dgap=EraserAttributeDividerGapDip;
		const bool defaultActions=input.actions==DefaultEraserAttributeActions;
		const double automaticSide=gap+dgap+autoWidth+gap+button;
		const double leftSide=input.reversed?automaticSide:circleSide;
		const double rightSide=input.reversed?circleSide:automaticSide;
		const double compactGap=sizeMetrics.gap,compactGroupSide=autoWidth+compactGap+button;
		std::array<double,6> positions{};
		double naturalWidth=0,clearOffset=0;
		if(defaultActions)
		{
			// 保留默认动作顺序的浮点运算顺序，避免贴边时产生像素舍入差异。
			naturalWidth=compact?circleSide+compactGap+compactGroupSide+compactGap
				:leftSide+stroke+dgap+button+dgap+stroke+rightSide;
			clearOffset=leftSide+stroke+dgap+button/2;
		}
		else
		{
			const auto edgeGap=[&](Item item){return item==Item::Small?0:item==Item::None?dgap:gap;};
			naturalWidth=edgeGap(slots.front());
			for(std::size_t i=0;i<count;++i)
			{
				const auto item=slots[i];
				if(i>0)
				{
					const auto previous=slots[i-1];
					// 大尺寸预览已含边缘留白；小尺寸在预览组外仍留完整的 5 DIP 分割线间隙。
					if(compact || (previous!=Item::Small && item!=Item::Small))
						naturalWidth+=previous==Item::None || item==Item::None?dgap:gap;
				}
				positions[i]=naturalWidth;
				if(item==Item::Clear)clearOffset=naturalWidth+button/2;
				naturalWidth+=item==Item::Small?circleSide:item==Item::None?stroke:item==Item::Automatic?autoWidth:button;
			}
			naturalWidth+=edgeGap(slots[count-1]);
		}
		const double anchorCenter=EraserRectCenterX(input.anchor);
		const double centeredX=anchorCenter-(compact?naturalWidth/2:clearOffset);
		// 大尺寸优先对准清空，面板外壳仍在下方按工作区裁剪。
		const bool limit=input.limitToMainButton && compact;
		const double idealX=limit
			?Inkeys::UI::Bar::ClampBarAttributePanelLeft(centeredX,naturalWidth,input.mainButton.left,input.mainButton.right,!input.reversed)
			:centeredX;
		if(defaultActions && compact)
		{
			const double gapLeft=input.reversed?idealX+compactGap+compactGroupSide:idealX+circleSide;
			const double dividerLeft=gapLeft+(compactGap-stroke)/2;
			const double ax=input.reversed?idealX+compactGap:gapLeft+compactGap;
			const double palmLeft=ax+autoWidth+compactGap;
			positions=input.reversed?std::array<double,6>{ax,palmLeft,dividerLeft,gapLeft+compactGap}
				:std::array<double,6>{idealX,dividerLeft,ax,palmLeft};
		}
		else if(defaultActions)
		{
			const double clearLeft=idealX+leftSide+stroke+dgap;
			const double firstDivider=idealX+leftSide,secondDivider=clearLeft+button+dgap;
			const double rightStart=secondDivider+stroke;
			const double ax=input.reversed?idealX+gap:rightStart+dgap;
			const double palmLeft=ax+autoWidth+gap;
			positions=input.reversed?std::array<double,6>{ax,palmLeft,firstDivider,clearLeft,secondDivider,rightStart}
				:std::array<double,6>{idealX,firstDivider,clearLeft,secondDivider,ax,palmLeft};
		}
		else
		{
			for(std::size_t i=0;i<count;++i)positions[i]+=idealX;
		}
		r.horizontalOverflow=naturalWidth>available || idealX<input.work.left || idealX+naturalWidth>input.work.right;
		const double panelGap=sizeMetrics.attachedGap;
		const double down=input.work.bottom-input.main.bottom-panelGap,up=input.main.top-input.work.top-panelGap;
		r.below=input.below;r.reversed=input.reversed;
		if(!input.lockPanelSide && (r.below?down:up)<height && (r.below?up:down)>(r.below?down:up))r.below=!r.below;
		const double y=(std::clamp)(r.below?input.main.bottom+panelGap:input.main.top-panelGap-height,
			input.work.top,(std::max)(input.work.top,input.work.bottom-height));
		r.panel={(std::clamp)(idealX,input.work.left,input.work.right),y,
			(std::clamp)(idealX+naturalWidth,input.work.left,input.work.right),y+height};
		const double cy=y+height/2,bh=button;
		const double dh=compact?sizeMetrics.dividerHeight:button-ButtonGapDip*4;
		double circleStart=0;
		std::size_t dividerIndex=0;
		for(std::size_t i=0;i<count;++i)
		{
			const double x=positions[i];
			switch(slots[i])
			{
			case Item::Small:
				circleStart=x;
				break;
			case Item::None:
				r.dividers[dividerIndex++]={x,cy-dh/2,x+stroke,cy+dh/2};
				break;
			case Item::Automatic:
				r.automatic={x,cy-bh/2,x+autoWidth,cy+bh/2};
				r.items[4]={x,cy-bh/2,x+button,cy+bh/2};
				r.items[5]={x+button,cy-bh/2,x+autoWidth,cy+bh/2};
				r.automaticDivider={x+button-stroke/2,cy-dh/2,x+button+stroke/2,cy+dh/2};
				break;
			case Item::Palm:
				r.palm=r.items[10]={x,cy-bh/2,x+button,cy+bh/2};
				break;
			case Item::Clear:
				r.items[0]={x,cy-bh/2,x+button,cy+bh/2};
				break;
			default:
				break;
			}
		}
		// 对外仍按从左到右排列；重排动画按固定/灵活的身份续接。
		if(input.reversed && dividerIndex==2)r.fixedDividerIndex=1;
		const double circleEnd=circleStart+circleSide;
		r.previewRegion=IntersectEraserRect({circleStart,y,circleEnd,y+height},r.panel);
		double cursor=circleStart+circleGap;
		for(const auto i:input.sizes)
		{
			const auto half=Inkeys::Drawing::Draw3::ResolveEraserHalfSize(input.shape,static_cast<float>(r.previewDiameters[i]/2));
			const double center=cursor+half.x;
			r.previews[i]={center-half.x,cy-half.y,center+half.x,cy+half.y};cursor+=half.x*2+circleGap;
		}
		// 用相邻槽位确定裁剪中线，写回对应的尺寸索引以保留命中语义。
		for(std::size_t slot=0;slot<input.sizes.size();++slot)
		{
			const auto i=input.sizes[slot];
			const auto circle=r.previews[i];
			const double lower=slot==0?circleStart:(r.previews[input.sizes[slot-1]].right+circle.left)/2;
			const double upper=slot+1==input.sizes.size()?circleEnd:(circle.right+r.previews[input.sizes[slot+1]].left)/2;
			r.previewClips[i]=IntersectEraserRect({lower,y,upper,y+height},r.panel);
			r.items[i+1]=IntersectEraserRect({circle.left-ButtonGapDip,circle.top-ButtonGapDip,
				circle.right+ButtonGapDip,circle.bottom+ButtonGapDip},r.previewClips[i]);
		}
		// 灵敏度菜单尺寸与面板档位无关，始终按 2×2 基准，保证标题与三档按钮宽度。
		const double menuWidth=(std::min)(available,ButtonTwoSideDip*2+ButtonOneSideDip+ButtonGapDip*2);
		const double row=ButtonOneSideDip,padding=ButtonGapDip*2,mg=ButtonGapDip;
		const double menuHeight=row*2+padding*2+mg;
		r.menuBelow=input.lockedMenuSide<0?r.below:input.lockedMenuSide!=0;
		if(input.lockedMenuSide<0)
		{
			const double lower=input.work.bottom-r.panel.bottom-mg,upper=r.panel.top-input.work.top-mg;
			if((r.menuBelow?lower:upper)<menuHeight && (r.menuBelow?upper:lower)>(r.menuBelow?lower:upper))r.menuBelow=!r.menuBelow;
		}
		const double mx=(std::clamp)(EraserRectCenterX(r.automatic)-menuWidth/2,input.work.left,(std::max)(input.work.left,input.work.right-menuWidth));
		const double my=(std::clamp)(r.menuBelow?r.panel.bottom+mg:r.panel.top-mg-menuHeight,
			input.work.top,(std::max)(input.work.top,input.work.bottom-menuHeight));
		r.menu={mx,my,mx+menuWidth,my+menuHeight};
		r.items[9]={r.menu.right-padding-row,my+padding,r.menu.right-padding,my+padding+row};
		// 标题行在浮窗顶端与灵敏度按钮上沿之间等距，水平范围保持原有左对齐。
		const double sensitivityButtonTop=my+padding+row+mg;
		const double titleTop=my+(sensitivityButtonTop-my-row)/2;
		r.menuTitle={mx+padding,titleTop,r.items[9].left-mg,titleTop+row};
		const double segment=(menuWidth-padding*2-mg*2)/3;
		for(size_t i=0;i<3;++i)r.items[6+i]={mx+padding+i*(segment+mg),sensitivityButtonTop,
			mx+padding+i*(segment+mg)+segment,my+padding+row*2+mg};
		return r;
	}
	inline EraserAttributeItem EraserSizeItem(std::string_view key) noexcept
	{
		if(key=="Small")return EraserAttributeItem::Small;
		if(key=="Medium")return EraserAttributeItem::Medium;
		if(key=="Large")return EraserAttributeItem::Large;
		return EraserAttributeItem::None;
	}
	inline EraserAttributeItem EraserActionItem(std::string_view key) noexcept
	{
		if(key=="Clear")return EraserAttributeItem::Clear;
		if(key=="Automatic")return EraserAttributeItem::Automatic;
		if(key=="Palm")return EraserAttributeItem::Palm;
		return EraserAttributeItem::None; // 灵活分割线
	}
	// 按语义插值，按钮、预览裁剪及菜单的绘制和命中共享同一帧几何。
	inline void InterpolateEraserOrder(const EraserAttributeLayout& from,EraserAttributeLayout& to,double t)
	{
		if(t==0){to=from;return;}
		const auto blend=[](EraserAttributeRect a,EraserAttributeRect b,double progress){
			return EraserAttributeRect{std::lerp(a.left,b.left,progress),std::lerp(a.top,b.top,progress),
				std::lerp(a.right,b.right,progress),std::lerp(a.bottom,b.bottom,progress)};
		};
		const auto move=[&](EraserAttributeRect a,EraserAttributeRect& b){b=blend(a,b,t);};
		move(from.panel,to.panel);to.panel=IntersectEraserRect(to.panel,to.work);
		move(from.automatic,to.automatic);move(from.automaticDivider,to.automaticDivider);move(from.palm,to.palm);
		move(from.previewRegion,to.previewRegion);
		move(from.menu,to.menu);move(from.menuTitle,to.menuTitle);
		for(size_t i=0;i<to.items.size();++i)
			if(i!=0 || !to.compact)move(from.items[i],to.items[i]);
		// 锚定到当前自动粗细中心，到工作区边缘时保持菜单原有夹取。
		const double menuLeft=(std::clamp)(EraserRectCenterX(to.automatic)-to.menu.Width()/2,to.work.left,
			(std::max)(to.work.left,to.work.right-to.menu.Width()));
		const double menuShift=menuLeft-to.menu.left;
		to.menu=OffsetEraserRect(to.menu,menuShift,0);
		to.menuTitle=OffsetEraserRect(to.menuTitle,menuShift,0);
		for(size_t i=6;i<=9;++i)to.items[i]=OffsetEraserRect(to.items[i],menuShift,0);
		for(size_t i=0;i<to.previews.size();++i)
		{
			move(from.previews[i],to.previews[i]);move(from.previewClips[i],to.previewClips[i]);
		}
		for(size_t i=0;i<to.dividers.size();++i)
		{
			const auto sourceIndex=i==to.fixedDividerIndex?from.fixedDividerIndex:1-from.fixedDividerIndex;
			auto a=from.dividers[sourceIndex],b=to.dividers[i];
			if(a.Width()>0 && b.Width()>0)move(a,b);
			else
			{
				// 灵活分割线出现或省略时，在其所在位置渐显或渐隐。
				if(a.Width()<=0)a={EraserRectCenterX(b),b.top,EraserRectCenterX(b),b.bottom};
				if(b.Width()<=0)b={EraserRectCenterX(a),a.top,EraserRectCenterX(a),a.bottom};
				b=blend(a,b,(std::clamp)(t,0.0,1.0));
			}
			to.dividers[i]=b;
		}
	}
	inline void OffsetEraserOrderLayout(EraserAttributeLayout& layout,double x,double y)
	{
		const auto move=[&](EraserAttributeRect& rect){
			if(rect!=EraserAttributeRect{})rect=OffsetEraserRect(rect,x,y);
		};
		move(layout.panel);move(layout.menu);move(layout.previewRegion);move(layout.automatic);
		move(layout.automaticDivider);move(layout.palm);move(layout.menuTitle);move(layout.anchor);move(layout.work);
		for(auto& rect:layout.items)move(rect);
		for(auto& rect:layout.dividers)move(rect);
		for(auto& rect:layout.previews)move(rect);
		for(auto& rect:layout.previewClips)move(rect);
	}
}

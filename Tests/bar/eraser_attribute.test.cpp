#include "../../Inkeys/Inkeys/Drawing/Draw3/Draw3.SpeedEraser.h"
#include "../support/Record.h"
#include "../../Inkeys/Inkeys/Drawing/Draw3/Draw3.Bridge.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <optional>
#include <utility>

import Inkeys.UI.Bar.EraserAttributeMotion;
import Inkeys.UI.UI3.Animation;
import Inkeys.UI.UI3.WakeSignal;

using namespace Inkeys::UI::UI3;

int RunEraserAttributeTests()
{
	using namespace Inkeys::Drawing::Draw3::SpeedEraser;
	using namespace Inkeys::UI::Bar;
	int failures=0;
	auto expect=[&](bool value,const char* message, std::source_location where = std::source_location::current()){ (void)Inkeys::Testing::Record(value, message, where);if(!value){++failures;std::cerr<<"[EraserAttribute] "<<message<<'\n';}};
	// 比可用尺寸大一个浮点尾差时仍须钳制位置，覆盖缩放后贴边和负屏坐标。
	for(const EraserAttributeRect work: {EraserAttributeRect{0,0,100,50},EraserAttributeRect{-1200,-300,-1100,-250}})
	{
		const EraserAttributeRect shell{0,0,200,100};
		const auto fitted=UiFitSurfacePose({std::nextafter(.5,1.),80,120},shell,work);
		const auto actual=fitted.Apply(shell);
		expect(std::abs(actual.left-work.left)<1e-6&&std::abs(actual.top-work.top)<1e-6
			&&actual.right<=work.right+1e-6&&actual.bottom<=work.bottom+1e-6,"fitted edge rounding cannot skip translation clamping");
		const EraserSurfacePose oversized{.6,80,120};
		expect(UiFitSurfacePose(oversized,shell,work)==oversized,"translation-only fit preserves genuinely oversized poses");
	}
	// 方案B已确认：以下断言先在af22b4a6实现上运行，定位旧预设/锚点/菜单差异。
	expect(static_cast<int>(BaseSize::Small)==24 && static_cast<int>(BaseSize::Large)==40,"B presets are24/32/40");
	for(const auto pair:{std::pair{16,24},std::pair{24,24},std::pair{32,32},std::pair{64,40},std::pair{40,40}})
	{
		const auto migrated=RestoreBaseSize(pair.first);
		expect(static_cast<int>(migrated)==pair.second && RestoreBaseSize(static_cast<int>(migrated))==migrated,"legacy preset migration is ordinal and idempotent");
	}
	{
		// 小尺寸：面板高 42.5，无清空按钮；预览组 | 分割线 | 自动粗细 + 手掌橡皮，间距 5，分割线落在组间间隙正中，距主栏 5。
		for(const bool reversed:{false,true})
		{
			EraserAttributeLayoutInput input;input.work={0,0,1400,900};input.main={500,420,700,462.5};
			input.anchor={600,425,632.5,457.5};input.sizeMode=BarSizeMode::Compact;input.reversed=reversed;
			const auto l=ResolveEraserAttributeLayout(input);
			expect(l.compact && std::abs(l.panel.Height()-42.5)<0.001,"compact eraser panel follows the 42.5 DIP main bar");
			expect(l.items[0].Width()==0 && l.dividers[1].Width()==0 && !l.items[0].Contains(l.items[0].left,l.items[0].top),
				"compact eraser panel has no clear button or second divider");
			expect(std::abs(l.items[4].Width()-32.5)<0.001 && std::abs(l.items[4].Height()-32.5)<0.001
				&& std::abs(l.items[5].Width()-20.0)<0.001 && std::abs(l.palm.Width()-32.5)<0.001,
				"compact automatic is 52.5x32.5 and palm is 1x1");
			expect(std::abs(l.palm.left-l.automatic.right-5.0)<0.001,"compact palm keeps the 5 DIP gap");
			expect(std::abs(l.dividers[0].Height()-28.5)<0.001,"compact divider fits the 42.5 DIP panel");
			expect(reversed ? l.palm.right<l.dividers[0].left && l.dividers[0].right<l.previews[0].left
				: l.previews[2].right<l.dividers[0].left && l.dividers[0].right<l.automatic.left,
				"compact order is presets / divider / automatic + palm (mirrored when reversed)");
			expect(std::abs(l.panel.top-(input.main.top-5.0-42.5))<0.001 || std::abs(l.panel.top-(input.main.bottom+5.0))<0.001,
				"compact eraser panel keeps the 5 DIP attached gap");
			for(size_t i=0;i<3;++i)
				expect(l.previewClips[i].top>=l.panel.top-1e-6 && l.previewClips[i].bottom<=l.panel.bottom+1e-6
					&& l.items[i+1].top>=l.panel.top-1e-6 && l.items[i+1].bottom<=l.panel.bottom+1e-6,
					"compact previews stay clipped to the panel without enlarging hit areas");
			// 40 DIP 档保持原直径，42.5 DIP 面板可完整容纳。
			expect(std::abs(l.previews[2].Height()-l.previewDiameters[2])<0.001 && l.previewDiameters[2]<=l.panel.Height()
				&& l.previews[2].top>=l.panel.top-1e-6 && l.previews[2].bottom<=l.panel.bottom+1e-6,
				"compact largest preview keeps its diameter inside the panel");
			expect(ResolveEraserAttributeRelease(5,4,true,false)==5 && ResolveEraserAttributeRelease(4,5,true,false)==4,
				"compact automatic body and arrow keep their release actions");
			expect(std::abs(l.menu.Width()-182.5)<0.001,"compact sensitivity menu keeps its standard width");
			expect(std::abs((l.panel.left+l.panel.right)/2-(input.anchor.left+input.anchor.right)/2)<0.001,
				"compact panel centers on the main eraser entry");
		}
	}
	{
		using Item=EraserAttributeItem;
		EraserAttributeLayoutInput input;
		input.work={0,0,1400,900};input.main={500,420,800,505};input.anchor={615,425,685,495};
		input.sizes={2,0,1};input.actions={Item::Palm,Item::Automatic,Item::Clear};
		for(const bool reversed:{false,true})
		{
			input.reversed=reversed;
			input.limitToMainButton=true;input.mainButton=input.anchor;
			const auto l=ResolveEraserAttributeLayout(input);
			expect(std::abs(EraserRectCenterX(l.items[0])-EraserRectCenterX(input.anchor))<0.001,
				"large clear stays centered on the eraser entry when it moves to the end of the action list");
			expect(l.dividers[1]==EraserAttributeRect{} && (reversed
				?l.automatic.right<l.items[0].left && l.items[0].right<l.dividers[0].left && l.dividers[0].right<l.previews[2].left
				:l.previews[1].right<l.dividers[0].left && l.dividers[0].right<l.palm.left && l.automatic.right<l.items[0].left),
				"reversal mirrors the two groups around the only (fixed) divider and keeps the action order");
			expect(l.palm.right<l.automatic.left && l.items[4].right==l.items[5].left
				&& l.items[4].left==l.automatic.left && l.items[5].right==l.automatic.right
				&& std::abs(EraserRectCenterX(l.menu)-EraserRectCenterX(l.automatic))<0.001,
				"palm keeps its order within the segment and the arrow and menu follow automatic");
			expect(l.previews[2].right<l.previews[0].left && l.previews[0].right<l.previews[1].left
				&& l.previewClips[2].right==l.previewClips[0].left && l.previewClips[0].right==l.previewClips[1].left,
				"reordered previews keep their segment order and neighboring clips");
			for(size_t i=0;i<input.sizes.size();++i)
				expect(l.items[i+1].Contains(EraserRectCenterX(l.previews[i]),EraserRectCenterY(l.previews[i])),
					"reordered preview hit rect stays indexed by size");
		}
		input.main.bottom=462.5;input.anchor={630,425,662.5,457.5};
		input.sizeMode=BarSizeMode::Compact;input.limitToMainButton=false;
		for(const bool reversed:{false,true})
		{
			input.reversed=reversed;
			for(const auto actions:{
				std::array{Item::Clear,Item::Palm,Item::Automatic},
				std::array{Item::Palm,Item::Automatic,Item::Clear}})
			{
				input.actions=actions;
				const auto l=ResolveEraserAttributeLayout(input);
				expect(l.items[0]==EraserAttributeRect{} && l.dividers[1]==EraserAttributeRect{}
					&& l.dividers[0].Width()>0 && l.palm.right<l.automatic.left,
					"compact hides clear and keeps only the fixed divider");
				expect(std::abs(EraserRectCenterX(l.panel)-EraserRectCenterX(input.anchor))<0.001,
					"compact stays centered with a custom action order");
			}
		}
	}
	{
		// 非居中底栏：面板不越过主按钮外侧边（向右展开限左边、向左展开限右边）；未越过时与不限制一致。
		for(const bool reversed:{false,true})
		{
			EraserAttributeLayoutInput input;input.work={0,0,1400,900};input.sizeMode=BarSizeMode::Compact;input.reversed=reversed;
			input.main={500,420,800,462.5};
			input.mainButton=reversed?EraserAttributeRect{805,420,847.5,462.5}:EraserAttributeRect{452.5,420,495,462.5};
			input.anchor=reversed?EraserAttributeRect{767.5,425,800,457.5}:EraserAttributeRect{505,425,537.5,457.5};
			const auto free=ResolveEraserAttributeLayout(input);
			input.limitToMainButton=true;
			const auto limited=ResolveEraserAttributeLayout(input);
			expect(reversed ? free.panel.right>input.mainButton.right && std::abs(limited.panel.right-input.mainButton.right)<0.001
				: free.panel.left<input.mainButton.left && std::abs(limited.panel.left-input.mainButton.left)<0.001,
				"eraser panel stops at the main button outer edge outside the centered dock");
			expect(std::abs(limited.panel.Width()-free.panel.Width())<0.001,"main-button limit shifts without resizing the panel");
			input.anchor=reversed?EraserAttributeRect{550,425,582.5,457.5}:EraserAttributeRect{720,425,752.5,457.5};
			input.limitToMainButton=false;const auto farFree=ResolveEraserAttributeLayout(input);
			input.limitToMainButton=true;const auto farLimited=ResolveEraserAttributeLayout(input);
			expect(farFree.panel==farLimited.panel,"panels that do not cross the main button stay centered");
		}
	}
	{
		// 默认列表，悬浮主栏中的橡皮移到紧靠主按钮的第一个 A1 槽。
		for(const bool reversed:{false,true})
		{
			EraserAttributeLayoutInput input;input.work={0,0,1400,900};input.main={500,420,880,500};
			input.reversed=reversed;input.limitToMainButton=true;
			input.mainButton=reversed?EraserAttributeRect{885,420,965,500}:EraserAttributeRect{415,420,495,500};
			input.anchor=reversed?EraserAttributeRect{805,425,875,495}:EraserAttributeRect{505,425,575,495};
			const auto layout=ResolveEraserAttributeLayout(input);
			expect(std::abs(EraserRectCenterX(layout.items[0])-EraserRectCenterX(input.anchor))<0.001,
				"large default Clear stays centered when Eraser is first in A1");
			expect(reversed?layout.panel.right>input.mainButton.right:layout.panel.left<input.mainButton.left,
				"large Clear alignment takes priority over the floating main-button edge");
			input.work=reversed?EraserAttributeRect{0,0,850,900}:EraserAttributeRect{530,0,1400,900};
			const auto clipped=ResolveEraserAttributeLayout(input);
			expect(std::abs(EraserRectCenterX(clipped.items[0])-EraserRectCenterX(input.anchor))<0.001
				&& clipped.panel.left>=input.work.left && clipped.panel.right<=input.work.right,
				"work-area clipping retains the Clear center near the edge");
		}
	}
	{
		EraserAttributeLayoutInput input;input.work={0,0,1400,900};input.main={500,420,880,500};input.anchor={650,425,720,495};
		const auto l=ResolveEraserAttributeLayout(input);
		auto cx=[](EraserAttributeRect r){return (r.left+r.right)/2;};
		auto cy=[](EraserAttributeRect r){return (r.top+r.bottom)/2;};
		expect(std::abs(cx(l.items[0])-cx(input.anchor))<0.001,"clear remains anchored to the main eraser entry");
		expect(std::abs(l.panel.Width()-408.0)<0.001,"asymmetric stable panel is408 DIP wide");
		expect(l.items[3].right<l.items[0].left && l.items[0].right<l.items[4].left,"B order is circular presets / clear / automatic");
		const EraserAttributeRect automatic{l.items[4].left,l.items[4].top,l.items[5].right,l.items[4].bottom};
		expect(std::abs(automatic.Width()-90.0)<0.001 && std::abs(automatic.Height()-70.0)<0.001 &&
			std::abs(l.items[4].Width()-70.0)<0.001 && std::abs(l.items[5].Width()-20.0)<0.001,
			"automatic composite is90x70 with70/20 action regions");
		expect(std::abs(l.automaticDivider.Width()-1.0)<0.001 &&
			std::abs(l.automaticDivider.top-l.dividers[0].top)<0.001 &&
			std::abs(l.automaticDivider.bottom-l.dividers[0].bottom)<0.001,
			"internal divider matches the centered main divider height");
		expect(std::abs(cx(l.menu)-cx(automatic))<0.001,"menu centers on entire automatic control");
		expect(l.menu.Width()>=180 && l.menu.Width()<=200 && l.menu.Height()<=100,"sensitivity menu has two compact rows");
		expect(l.items[9].bottom<=l.items[6].top,"settings gear lives in header row");
		expect(std::abs(cy(l.menuTitle)-(l.menu.top+l.items[6].top)/2)<0.001,
			"sensitivity title is vertically centered between popup top and button row");
		const double firstGap=cx(l.items[2])-cx(l.items[1])-(l.previewDiameters[0]+l.previewDiameters[1])/2;
		const double secondGap=cx(l.items[3])-cx(l.items[2])-(l.previewDiameters[1]+l.previewDiameters[2])/2;
		expect(std::abs(firstGap-16.0)<0.001 && std::abs(secondGap-16.0)<0.001 &&
			std::abs(l.previews[0].left-l.panel.left-16.0)<0.001 &&
			std::abs(l.dividers[0].left-l.previews[2].right-16.0)<0.001,
			"circle group has four16 DIP edge gaps");
		expect(std::abs(l.items[0].left-l.dividers[0].right-2.0)<0.001 &&
			l.dividers[1]==EraserAttributeRect{} &&
			std::abs(l.automatic.left-l.items[0].right-5.0)<0.001 &&
			std::abs(l.palm.left-l.automatic.right-5.0)<0.001 &&
			std::abs(l.panel.right-l.palm.right-5.0)<0.001,
			"divider side follows the main bar (2 DIP); clear, automatic, palm and the panel edge keep5 DIP");
		expect(std::abs(l.palm.Width()-70.0)<0.001 && std::abs(l.palm.Height()-70.0)<0.001 && l.palm==l.items[10],
			"palm eraser toggle is a standard70x70 button directly adjacent to automatic with no divider or expansion arrow");
		expect(std::abs(l.items[1].Width()-(l.previews[0].Width()+ButtonGapDip*2))<0.001,
			"small circle hit bounds follow the visible circle instead of the old70DIP slot");
		const auto small=l.previews[0];const double hitRadius=small.Width()/2+ButtonGapDip;
		expect(EraserAttributeCircleContains(small,ButtonGapDip,EraserRectCenterX(small),EraserRectCenterY(small)+hitRadius-0.01) &&
			!EraserAttributeCircleContains(small,ButtonGapDip,EraserRectCenterX(small)+hitRadius-0.01,EraserRectCenterY(small)+hitRadius-0.01),
			"size preset hit testing is a true circle rather than its bounding rectangle");
	}
	for (auto shape : { Inkeys::Drawing::Draw3::EraserShape::Circle, Inkeys::Drawing::Draw3::EraserShape::Rectangle,
		Inkeys::Drawing::Draw3::EraserShape::Square })
	for (double dpi : { 1.0, 1.875, 4.0 }) for (double ui : { 0.5, 1.0, 2.0 })
	{
		EraserAttributeLayoutInput input; input.shape=shape; input.dpiScale=dpi; input.zoom=dpi*ui;
		input.main={500,420,880,500}; input.anchor={650,425,720,495}; input.work={0,0,1800,1000};
		const auto layout=ResolveEraserAttributeLayout(input);
		expect(layout.shape==shape && std::abs(layout.previewCornerRadius*input.zoom-6*dpi)<0.001,
			"presented shape and 6 DIP corner radius retain the actual output DPI");
		for(size_t index=0;index<3;++index)
		{
			const auto rect=layout.previews[index];
			const auto half=Inkeys::Drawing::Draw3::ResolveEraserHalfSize(shape,input.diametersDip[index]/2);
			expect(std::abs(rect.Width()*input.zoom-half.x*2*dpi)<0.001 &&
				std::abs(rect.Height()*input.zoom-half.y*2*dpi)<0.001,"shape preview uses independent half width and height");
			const double x=EraserRectCenterX(rect), y=EraserRectCenterY(rect);
			expect(EraserAttributePreviewContains(rect,layout.shape,layout.previewCornerRadius,0,x,rect.top+0.01) &&
				!EraserAttributePreviewContains(rect,layout.shape,layout.previewCornerRadius,0,rect.right+0.01,y) &&
				!EraserAttributePreviewContains(rect,layout.shape,layout.previewCornerRadius,0,rect.right-0.01,rect.bottom-0.01),
				"preview center edges hit while the outside and rounded bounding corners do not");
			const auto outline=EraserAttributeSelectionOutline(rect,1);
			expect(std::abs(outline.Width()-rect.Width()-7)<0.001 && std::abs(outline.Height()-rect.Height()-7)<0.001,
				"selection ring expands both shape axes by the independent gap and half stroke");
		}
		const auto pose=EraserSurfacePose{ 0.75,0,0 };
		const auto transformed=TransformEraserAttributeLayout(layout,pose,pose);
		expect(transformed.shape==shape && std::abs(transformed.previewCornerRadius-layout.previewCornerRadius*0.75)<0.001,
			"shape and corner radius survive the presented pose transform");
	}
	InputSettings settings;
	expect(settings.automaticEnabled && settings.baseSize==BaseSize::Medium && settings.sensitivity==Sensitivity::Medium,"new global defaults are automatic on and32/medium");
	for(int invalid:{-1,0,15,33,160,999})expect(RestoreBaseSize(invalid)==BaseSize::Medium,"invalid size restores to32");
	for(int invalid:{-1,3,160,999})expect(RestoreSensitivity(invalid)==Sensitivity::Medium,"invalid sensitivity restores to medium");
	settings.entries[0].kind=EraserKind::Fixed;settings.entries[3].penResponse=PenResponseChoice::ScreenPen;settings.entries[4].penResponse=PenResponseChoice::Tablet;
	const auto entries=settings.entries;
	expect(GetAutomaticState(settings)==AutomaticState::On,"master switch is independent of mixed entry preferences");
	expect(!SetGlobalAutomatic(settings,true),"no-op operation is observable");
	expect(SetGlobalAutomatic(settings,false),"master switch reports a real state change");
	expect(GetAutomaticState(settings)==AutomaticState::Off && settings.entries==entries && settings.entries[3].penResponse==PenResponseChoice::ScreenPen && settings.entries[4].penResponse==PenResponseChoice::Tablet,
		"global command preserves entry kinds and pen responses");
	expect(SetGlobalAutomatic(settings,true) && settings.entries==entries,"reenabling restores saved mixed entry preferences");
	for(auto size:{BaseSize::Small,BaseSize::Medium,BaseSize::Large})for(float dpi:{1.0f,1.5f,2.0f})
	for(auto sourceKind:{SourceKind::Mouse,SourceKind::ExternalPen,SourceKind::IntegratedPen,SourceKind::Touch,SourceKind::TouchPad,SourceKind::Unknown})
	for(int route=0;route<3;++route)
	{
		InputSettings p;p.baseSize=size;
		DisplayScale d;d.dipPerPixelX=d.dipPerPixelY=1/dpi;d.monitor=1;d.pixelWidth=1920;d.pixelHeight=1080;d.logicalOutputKnown=true;
		d.physicalAvailable=route==0;d.cmPerPixelX=30.0f/1920;d.cmPerPixelY=20.0f/1080;
		InputSource source;source.kind=sourceKind;source.mappedMonitor=1;source.mappedWidth=1920;source.mappedHeight=1080;
		const auto mode=route==2?DeviceMode::LargeScreen:DeviceMode::Laptop;
		const auto entry=sourceKind==SourceKind::Touch?InputEntry::Touch:sourceKind==SourceKind::Mouse?InputEntry::MouseLeft:InputEntry::PenTip;
		const auto config=ResolveInput(d,mode,source,entry,p).config;
		const float b=static_cast<float>(size);
		expect(config.sizes.minimumDiameterDip==b/2 && config.sizes.standardDiameterDip==b && config.sizes.maximumDiameterDip==b*5 && config.sizes.touchStartDiameterDip==b/2,"ordered size ranges derive only from B");
		expect(std::abs(FixedDiameterPx(config.sizes.fixedDiameterDip,d)-b*dpi)<0.001f,"fixed and preview share true DIP units");
		const auto baseline=ResolveConfig(d,mode,source);
		if(size==BaseSize::Medium)expect(config==baseline,"medium/medium is exactly the reference resolver");
		for(auto sensitivity:{Sensitivity::Low,Sensitivity::Medium,Sensitivity::High})
		{
			p.sensitivity=sensitivity;const auto c=ResolveInput(d,mode,source,entry,p).config;
			expect(c.sizes==config.sizes && c.fineHoldSpeed==config.fineHoldSpeed && c.contactArea==config.contactArea && c.evidenceStartSeconds==config.evidenceStartSeconds,"sensitivity preserves size, fine-band, area and time gates");
			expect(ReferenceTargetDiameterDip(c,c.fineHoldSpeed/2)==b/2,"fine plateau is unchanged at every sensitivity");
			Controller tap;tap.Reset(0,0,0,StartKind::Touch,c);tap.UpdatePosition(0,0,0.02);tap.Advance(1);
			expect(tap.DiameterDip()<=b,"stationary touch never becomes a sweep");
		}
	}
	for(auto kind:{SourceKind::Mouse,SourceKind::IntegratedPen,SourceKind::Touch})
	{
		InputSource source;source.kind=kind;
		InputSettings p;
		const auto reference=ResolveInput({},DeviceMode::Laptop,source,InputEntry::MouseLeft,p).config;
		const double speed=(reference.sweepEnterSpeed+reference.largeTargetSpeed)/2;
		float values[3]{};
		for(int level=0;level<3;++level)
		{
			p.sensitivity=static_cast<Sensitivity>(level);const auto c=ResolveInput({},DeviceMode::Laptop,source,InputEntry::MouseLeft,p).config;
			Controller controller;controller.Reset(0,0,0,kind==SourceKind::Touch?StartKind::Touch:StartKind::Hover,c);
			for(int t=1;t<=2000;++t)controller.UpdatePosition(static_cast<float>(speed*t/1000),0,t/1000.0);
			values[level]=controller.DiameterDip();
			expect(std::isfinite(values[level]) && values[level]<=160,"bounded sensitivity replay");
		}
		expect(values[0]<values[1] && values[1]<values[2],"low/medium/high have ordered actual controller effects");
		std::cout<<"[EraserSensitivity] source="<<static_cast<int>(kind)<<" low/medium/high="<<values[0]<<'/'<<values[1]<<'/'<<values[2]<<'\n';
	}
	int layouts=0;
	for(double dpi:{1.0,1.5,2.0})for(double ui:{0.5,0.65,0.75,1.0,1.5,2.0})
	for(bool below:{false,true})for(bool reversed:{false,true})for(double x:{0.0,600.0,1250.0})
	{
		EraserAttributeLayoutInput input;input.dpiScale=dpi;input.zoom=dpi*ui;
		input.work={0,0,1400,900};input.main={x,below?30.0:790.0,x+380,below?110.0:870.0};
		input.anchor={x+150,input.main.top,x+220,input.main.bottom};input.below=below;input.reversed=reversed;
		const auto l=ResolveEraserAttributeLayout(input);++layouts;
		expect(l.panel.Height()==input.main.Height() && l.panel.left>=input.work.left && l.panel.right<=input.work.right+0.001,"panel follows actual height and stays in workspace");
		expect(l.menu.left>=0 && l.menu.right<=1400 && l.menu.top>=0 && l.menu.bottom<=900,"popup stays in work area");
		for(size_t i=0;i<3;++i)
		{
			expect(std::abs(l.previewDiameters[i]*input.zoom-input.diametersDip[i]*dpi)<0.001,"preview pixels are independent of custom UI scale");
			expect(l.items[i+1].Width()>=0 && l.items[i+1].Width()<=(std::max)(ButtonOneSideDip,l.previewDiameters[i]+ButtonGapDip*2)+0.001,"circle hit expansion is bounded without70DIP slots");
			expect(std::abs((l.items[i+1].top+l.items[i+1].bottom)-(l.panel.top+l.panel.bottom))<0.001,"all circle centers vertically centered");
		}
		expect(l.items[1].right<=l.items[2].left+0.001 && l.items[2].right<=l.items[3].left+0.001,"circle hit regions remain disjoint after clipping");
		// 倒转时两组以固定分割线为界互换位置，动作组内保持 Clear/Automatic/Palm 顺序。
		if(reversed)expect(l.items[0].right<l.items[4].left && l.automatic.right<l.palm.left && l.palm.right<l.previews[0].left,"B reversal exchanges complete side groups");
		else expect(l.previews[2].right<l.items[0].left && l.items[0].right<l.items[4].left && l.items[5].right<l.palm.left,"B standard circles/clear/automatic/palm order");
		const double expectedClear=EraserRectCenterX(input.anchor);
		expect(std::abs(EraserRectCenterX(l.items[0])-expectedClear)<0.001,"clear stays anchored while asymmetric sides extend independently");
		const double gap1=l.previews[1].left-l.previews[0].right,gap2=l.previews[2].left-l.previews[1].right;
		expect(std::abs(gap1-16.0)<0.001 && std::abs(gap2-16.0)<0.001,"normal circle edge gaps remain 16 DIP");
		input.diametersDip[2]=240;const auto huge=ResolveEraserAttributeLayout(input);
		expect(huge.previewDiameters[2]*input.zoom==240*dpi && huge.panel.Height()==input.main.Height(),"oversized test circle remains round at real diameter and does not expand panel");
		input.work.right=300;const auto narrow=ResolveEraserAttributeLayout(input);
		const double narrowCircleEndGap=input.reversed
			?narrow.previews[0].left-narrow.dividers[0].right
			:narrow.dividers[0].left-narrow.previews[2].right;
		const double narrowDividerGap=input.reversed
			?narrow.dividers[0].left-narrow.palm.right
			:narrow.items[0].left-narrow.dividers[0].right;
		expect(narrow.horizontalOverflow && narrow.panel.Width()<=300.001 && narrow.previewDiameters==huge.previewDiameters &&
			narrow.items[0].Width()==ButtonTwoSideDip && narrow.automatic.Width()==ButtonTwoSideDip+EraserAttributeAutomaticArrowWidthDip &&
			narrow.items[4].Width()==ButtonTwoSideDip && narrow.items[5].Width()==EraserAttributeAutomaticArrowWidthDip &&
			std::abs((narrow.previews[1].left-narrow.previews[0].right)-EraserAttributeCircleGapDip)<0.001 &&
			std::abs((narrow.previews[2].left-narrow.previews[1].right)-EraserAttributeCircleGapDip)<0.001 &&
			std::abs(narrowCircleEndGap-EraserAttributeCircleGapDip)<0.001 &&
			std::abs(narrowDividerGap-EraserAttributeDividerGapDip)<0.001 &&
			std::abs(narrow.automatic.left-narrow.items[0].right-EraserAttributeStandardGapDip)<0.001,
			"narrow workspace clips normal-layout overflow without compacting normal gaps or controls");
		input.lockedMenuSide=1;const auto locked=ResolveEraserAttributeLayout(input);expect(locked.menuBelow,"popup direction lock is independent of pointer");
	}
	{
		EraserAttributeLayoutInput beforeDrag;
		beforeDrag.work={0,0,1000,1000};beforeDrag.main={300,600,680,680};beforeDrag.anchor={450,605,520,675};
		beforeDrag.below=false;
		const auto presented=ResolveEraserAttributeLayout(beforeDrag);
		auto moving=beforeDrag;moving.work={0,550,1000,1550};
		const auto snapped=ResolveEraserAttributeLayout(moving);
		moving.lockPanelSide=true;
		const auto held=ResolveEraserAttributeLayout(moving);
		expect(!presented.below && snapped.below && !held.below,
			"drag placement lock preserves the presented panel direction until release");
		const EraserAttributeRect absorbedAnchor=OffsetEraserRect(beforeDrag.anchor,0,-570);
		const auto rebasedInput=RebaseEraserAttributeLayoutInput(beforeDrag,absorbedAnchor);
		const auto rebased=ResolveEraserAttributeLayout(rebasedInput);
		expect(std::abs(rebased.panel.top-(presented.panel.top-570))<0.001 &&
			std::abs(rebased.work.top-(beforeDrag.work.top-570))<0.001,
			"release rebases the locked panel and work area together without a clamp flash");
	}
	expect(ResolveEraserAttributeRelease(-1,0,true,false)==-1,"opening Up without a new panel Down can never clear");
	expect(ResolveEraserAttributeRelease(4,5,true,false)==4 && ResolveEraserAttributeRelease(5,4,true,false)==5,"split action remains owned by Down region");
	expect(ResolveEraserAttributeRelease(1,2,true,false)==-1 && ResolveEraserAttributeRelease(2,2,true,false)==2,
		"size preset release must stay inside the same circular action");
	expect(ResolveEraserAttributeRelease(4,5,true,true)==-1 && ResolveEraserAttributeRelease(4,-1,false,false)==-1,"cancel and external release produce no action");
	// 直接推进生产surface motion：Back过冲、关闭可见性、反向连续、父子锚点与禁用动画。
	{
		// 每次都在改向当帧记录预约；峰值反向一次沿用首段，连续改向则按新起点补足。
		EraserSurfaceMotion reversing;
		reversing.Retarget(true,1);
		const auto first=reversing.ReservationRange();
		const auto openingMotion=reversing.MotionRange();
		expect(openingMotion.minimum==0 && openingMotion.maximum>1 && openingMotion.maximum<first.maximum,
			"transparent first frame covers opening bounce without a future reversal");
		for(int segment=0;segment<6;++segment)
		{
			const bool opening=(segment%2)==0;
			reversing.Retarget(opening,1);
			const auto range=reversing.ReservationRange();
			const auto motionRange=reversing.MotionRange();
			if(segment==1)expect(motionRange.maximum>openingMotion.maximum,"actual reversal extends window motion");
			if(segment==1)expect(range.maximum<=first.maximum+1e-9,"first reservation includes peak reversal");
			if(segment==3)expect(range.maximum>first.maximum,"repeated reversal includes the new peak");
			// 在关闭峰值处同帧先打开再关闭，让下一段从超过 1 的当前位置继续回弹。
			constexpr std::array<int,6> sampleCounts{65,35,0,35,0,100};
			const int ticks=sampleCounts[segment];
			for(int f=0;f<ticks;++f)
			{
				reversing.Advance({0.01,1,true,false});
				expect(reversing.Geometry()>=range.minimum-1e-9 && reversing.Geometry()<=range.maximum+1e-9,
					"segment reservation covers every sample after reversal");
				expect(reversing.Geometry()>=motionRange.minimum-1e-9 && reversing.Geometry()<=motionRange.maximum+1e-9,
					"window motion covers the actual reversal segment");
			}
		}
		expect(!reversing.Active() && reversing.ReservationRange().maximum==0,"settled motion drops its peak");
		const auto centered = UiFitSurfaceEnvelope({400,400,500,500},{0,0,1000,1000},150,150);
		expect(centered.left==400 && centered.right==500 && centered.top==400 && centered.bottom==500,
			"an unclipped center trajectory stays local");
		UiValueClass crossing{1.3};
		crossing.SetTar(0,1,std::nullopt,false,{UiCurveEnum::EaseInBack,UiCurveEnum::EaseInBack,0,false});
		crossing.val=0;
		expect(UiPanelReservationRange(crossing).maximum>1.3,"a target-valued sample keeps the active segment");
		expect(UiPanelMotionRange(crossing).maximum>1.3,"target crossing retains the current bounce");
		EraserSurfaceMotion motion;
		UiAnimationAdvanceContextClass context{1.0/60,1,true,false};
		motion.Retarget(true,0.4);double openingPeak=0,closingPeak=0;
		for(int f=0;f<30;++f){motion.Advance(context);openingPeak=(std::max)(openingPeak,motion.Geometry());expect(motion.Opacity()>=0 && motion.Opacity()<=1,"alpha remains bounded during overshoot");}
		expect(openingPeak>1.01 && motion.Geometry()==1 && !motion.Active(),"opening has real geometric overshoot and returns exactly to1");
		motion.Retarget(false,0.4);
		for(int f=0;f<30;++f){motion.Advance(context);closingPeak=(std::max)(closingPeak,motion.Geometry());if(f<20)expect(motion.Visible(),"EaseInBack close does not disappear during early negative curve phase");}
		expect(closingPeak>1.01 && !motion.Visible() && !motion.Active(),"closing expands briefly then fully retires");
		motion.Retarget(true,0.4);for(int f=0;f<7;++f)motion.Advance(context);
		const double before=motion.Geometry();motion.Retarget(false,0.4);motion.Advance({0,1,true,false});
		expect(motion.Geometry()==before,"mid-animation reversal starts from current value");
		motion.Retarget(true,0.4);motion.Advance({0,1,false,false});
		expect(motion.Geometry()==1 && motion.Opacity()==1 && !motion.Active(),"disabled animation settles immediately");
		motion.Retarget(false,0.4);motion.Advance({0,1,false,false});expect(!motion.Visible(),"disabled close has no hidden hit surface");
		UiTimelineClass parent;parent.Restart(0.4);parent.Advance(0.1,1);
		motion.Retarget(true,0.4,&parent);expect(std::abs(motion.Timeline().GetRemainingDuration()-0.3)<0.001,"child joins parent's existing first-half timeline");
		for(int f=0;f<10;++f)motion.Advance({1.0/60,2,true,false});expect(!motion.Active(),"global speed changes the same frame clock");
		const EraserAttributeRect panel{200,300,558,380},anchor{344,390,414,460},automatic{430,305,532.5,375},menu{390,200,572.5,290};
		for(double g:{0.0,0.2,0.8,1.04,1.0})
		{
			const auto p=UiResolveSurfacePose(panel,anchor,g,60);
			const auto c=UiComposeSurfacePose(p,UiResolveSurfacePose(menu,automatic,0,60));
			expect(std::abs(EraserRectCenterX(c.Apply(menu))-EraserRectCenterX(p.Apply(automatic)))<0.001 && std::abs(EraserRectCenterY(c.Apply(menu))-EraserRectCenterY(p.Apply(automatic)))<0.001,"closed child follows actual moving parent anchor");
			if(g>1)expect(p.Apply(panel).Width()>panel.Width(),"bounds must include actual overshoot, not final shell");
		}
		// 字号取整目标只取展开态：开合任意阶段 expandedPose 都等于几何进度 1 的姿态（父子同样组合），
		// 收起端紧凑倍率不参与取整，避免修正系数在两端之间追赶造成文字与面板不等比。
		{
			EraserSurfaceMotion parentMotion,childMotion;
			const auto expectedParent=UiResolveSurfacePose(panel,anchor,1.0,60);
			const auto expectedChild=UiComposeSurfacePose(expectedParent,UiResolveSurfacePose(menu,automatic,1.0,60));
			const auto same=[](EraserSurfacePose a,EraserSurfacePose b){
				return std::abs(a.scale-b.scale)<1e-12 && std::abs(a.x-b.x)<1e-9 && std::abs(a.y-b.y)<1e-9;};
			const auto check=[&](const char* message){
				const auto parentFrame=UiResolvePanelFrame(parentMotion,panel,anchor,60);
				const auto childFrame=UiResolvePanelFrame(childMotion,menu,automatic,60,&parentFrame);
				expect(same(parentFrame.expandedPose,expectedParent) && same(childFrame.expandedPose,expectedChild) && parentFrame.expandedPose.scale==1,message);
			};
			check("never-opened panel already uses the expanded font target pose");
			parentMotion.Retarget(true,0.4);childMotion.Retarget(true,0.4);
			for(int f=0;f<30;++f){parentMotion.Advance(context);childMotion.Advance(context);check("opening keeps the expanded font target pose");}
			parentMotion.Retarget(false,0.4);childMotion.Retarget(false,0.4);
			for(int f=0;f<30;++f){parentMotion.Advance(context);childMotion.Advance(context);check("closing never retargets fonts to the compact pose");}
			expect(!parentMotion.Visible() && parentMotion.TargetGeometry()==0,"closed fixture really targets the compact pose");
		}
		std::cout<<"[EraserMotion] openingPeak="<<openingPeak<<" closingPeak="<<closingPeak<<'\n';
	}
	{
		// UI3 面板动效、换边、到期与包络工具：逐项对照迁移前的写法（纹理尺寸 D）。
		const double d=0.4;
		const auto none=UiResolveSideSwitchDurations(d,nullptr,1.0/60,1);
		expect(none.collapse==d/2&&none.expand==d/2,"side switch without a parent splits the duration in half");
		UiTimelineClass quarter;quarter.Restart(d);quarter.Advance(d/4,1);
		const auto joined=UiResolveSideSwitchDurations(d,&quarter,0,1);
		expect(std::abs(joined.collapse-d/4)<1e-12&&std::abs(joined.expand-d/2)<1e-12,
			"side switch joining a parent at 1/4 collapses for the rest of the first half and expands for a full half");
		const auto rolled=UiResolveSideSwitchDurations(d,&quarter,d/8,1);
		expect(std::abs(rolled.collapse-(d/4+d/8))<1e-12,"side switch rolls back the parent frame already advanced this frame");
		UiTimelineClass late;late.Restart(d);late.Advance(d*0.75,1);
		const auto independent=UiResolveSideSwitchDurations(d,&late,0,1);
		expect(independent.collapse==d/2&&independent.expand==d/2,"side switch after the parent midpoint runs an independent batch");
		UiSideSwitchPlan plan;
		const double collapse=plan.Update(true,d,&quarter,0,1);
		expect(std::abs(collapse-d/4)<1e-12&&plan.active&&std::abs(plan.expandDuration-d/2)<1e-12,
			"starting a side switch returns the collapse duration and keeps the expand duration");
		expect(plan.Update(true,d,&quarter,0,1)==d&&plan.active&&std::abs(plan.expandDuration-d/2)<1e-12,
			"continuing a side switch keeps the planned expand duration");
		expect(plan.Update(false,d,nullptr,0,1)==d&&!plan.active,"leaving the side switch clears the plan");
		UiPanelMotion lead;(void)lead.Retarget(true,d);(void)lead.Advance({d-0.01,1,true,false});
		const UiAnimationAdvanceContextClass step{1.0/60,1,true,false};
		expect(std::abs(UiSideSwitchPlan::CarryDt(true,step,lead)-(1.0/60-0.01))<1e-9,
			"a frame step crossing the transparent midpoint carries the remainder into the expand half");
		expect(UiSideSwitchPlan::CarryDt(false,step,lead)==0&&UiSideSwitchPlan::CarryDt(true,{1.0/60,1,false,false},lead)==0,
			"no carry without a side switch or with animations disabled");
		expect(UiHoldOnZeroDt({0,1,true,false})&&UiHoldOnZeroDt({-1,1,true,false})&&UiHoldOnZeroDt({std::nan(""),1,true,false}),
			"zero, negative and non-finite dt hold the current pose");
		expect(!UiHoldOnZeroDt({1.0/60,1,true,false})&&!UiHoldOnZeroDt({0,1,false,false})&&!UiHoldOnZeroDt({0,1,true,true}),
			"positive dt, disabled animations and forced replacement do not hold");
		const auto settled=UiAnimationAdvanceContextClass::ForFrame(.02,1.5,true);
		expect(!settled.animationEnabled&&settled.dtSeconds==.02&&settled.speedRate==1.5&&!settled.forceReplace,
			"settled frames advance without animation");
		using namespace std::chrono_literals;
		const auto t0=std::chrono::steady_clock::time_point{}+5s;
		expect(UiEarliest(UiNoDeadline,t0)==t0&&UiEarliest(t0,UiNoDeadline)==t0&&UiEarliest(t0+1s,t0)==t0&&UiEarliest(t0,t0+1s)==t0,
			"earliest deadline ignores none and keeps the smaller time");
		UiDeadline deadline;bool due=true;
		expect(deadline.Consume(t0,due)==UiNoDeadline&&!due,"an empty deadline reports none");
		(void)deadline.Publish(t0+1s);
		expect(deadline.Consume(t0,due)==t0+1s&&!due,"an early consume keeps the deadline");
		expect(deadline.Consume(t0+1s,due)==UiNoDeadline&&due,"a reached deadline fires");
		expect(deadline.Consume(t0+2s,due)==UiNoDeadline&&!due,"a fired deadline is consumed once");
		const double peak=UiGetCurveExtrema(UiCurveEnum::EaseOutBack).maximum;
		expect(UiPanelReversalPeak()==peak*peak,"the reversal peak equals the opening peak squared");
		// 旧相位网格 {0,1,峰值,1−峰值}（无父级）：保守区间包络须四边逐值相同。第二组为按钮靠栏端、
		// 面板被横向限位到同一栏边（锚点中心距栏边 21.25），紧凑态越过锚点的一侧决定左边界。
		for(const auto& [gridPanel,gridAnchor]:{std::pair{EraserAttributeRect{200,300,558,380},EraserAttributeRect{344,390,414,460}},
			std::pair{EraserAttributeRect{-250,-120,108,-40},EraserAttributeRect{-246.25,-17.5,-211.25,17.5}}})
		{
			EraserAttributeRect grid=gridPanel;
			for(const double g:{0.0,1.0,peak,1.0-peak})
			{
				const auto r=UiResolveSurfacePose(gridPanel,gridAnchor,g,60).Apply(gridPanel);
				grid.left=(std::min)(grid.left,r.left);grid.top=(std::min)(grid.top,r.top);
				grid.right=(std::max)(grid.right,r.right);grid.bottom=(std::max)(grid.bottom,r.bottom);
			}
			const auto bounce=UiSurfaceEnvelope(gridPanel,gridAnchor,60,UiPanelBounceProgressRange());
			expect(std::abs(bounce.left-grid.left)<1e-9&&std::abs(bounce.top-grid.top)<1e-9
				&&std::abs(bounce.right-grid.right)<1e-9&&std::abs(bounce.bottom-grid.bottom)<1e-9,
				"the bounce envelope matches the old phase grid on all four edges");
		}
		// 旧绘制面板：展开目标与 peak² 两端，宽高从紧凑 60×30 分别插值、中心从锚点移到面板。
		const double w=370,h=185,cx=-75,ay=40,dx=70,py=-142.5;
		const auto panelAt=[&](double p)
		{
			const double pw=60+(w-60)*p,ph=30+(h-30)*p,x=cx+dx*p,y=ay+py*p;
			return EraserAttributeRect{x-pw/2,y-ph/2,x+pw/2,y+ph/2};
		};
		const auto target=panelAt(1),expanded=panelAt(peak*peak);
		const auto drawn=UiPanelEnvelope({cx+dx-w/2,ay+py-h/2,cx+dx+w/2,ay+py+h/2},cx,ay,60,30,{1.0,UiPanelReversalPeak()});
		expect(std::abs(drawn.left-(std::min)(target.left,expanded.left))<1e-9&&std::abs(drawn.top-(std::min)(target.top,expanded.top))<1e-9
			&&std::abs(drawn.right-(std::max)(target.right,expanded.right))<1e-9&&std::abs(drawn.bottom-(std::max)(target.bottom,expanded.bottom))<1e-9,
			"the drawing panel envelope matches the old target and single-reversal peak");
		// 旧 More 预留：中心离锚点 (anchorHalf+H/2)·峰值，高度由紧凑 30 插值；宽度取目标与峰值宽的较大者。
		for(const double moreHeight:{42.5,80.0,117.5})
		{
			const double anchorHalf=47,moreWidth=200;
			const double oldTop=(anchorHalf+moreHeight/2)*peak+(30+(moreHeight-30)*peak)/2;
			const double y=-(anchorHalf+moreHeight/2);
			const auto more=UiPanelEnvelope({-moreWidth/2,y-moreHeight/2,moreWidth/2,y+moreHeight/2},0,0,60,30,{1.0,peak});
			expect(std::abs(-more.top-oldTop)<1e-9&&std::abs(more.Width()-(std::max)(moreWidth,60+(moreWidth-60)*peak))<1e-9,
				"the More envelope matches the old reserve and width formulas");
		}
	}
	std::cout<<"[EraserAttribute] layouts="<<layouts<<" failures="<<failures<<'\n';
	return failures;
}

INKEYS_SUITE("eraser-attribute", "[pure][bar][eraser]", RunEraserAttributeTests);

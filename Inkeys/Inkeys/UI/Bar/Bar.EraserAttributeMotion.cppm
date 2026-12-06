module;
#include <algorithm>
#include <cmath>
#include <optional>

export module Inkeys.UI.Bar.EraserAttributeMotion;
export import Inkeys.UI.Bar.EraserAttributeLayout;
import Inkeys.UI.UI3.Animation;

using namespace Inkeys::UI::UI3;

export namespace Inkeys::UI::Bar
{
	// 面板姿态与开合动效已移到 UI3.PanelMotion；Bar 保留原类型名作过渡别名。
	using EraserSurfacePose = UiSurfacePose;
	using BarAttributePanelMotion = UiPanelMotion;
	using EraserSurfaceMotion = UiPanelMotion;
	using BarAttributePanelFrame = UiPanelFrame;
	struct EraserAttributePresentation
	{
		EraserAttributeLayout geometry;
		EraserSurfacePose panelPose,menuPose;
		double zoom=1,panelOpacity=0,menuOpacity=0;
		bool panelVisible=false,menuVisible=false;
	};
	inline EraserAttributeLayout TransformEraserAttributeLayout(EraserAttributeLayout layout,EraserSurfacePose panel,EraserSurfacePose menu) noexcept
	{
		layout.panel=panel.Apply(layout.panel);layout.menu=menu.Apply(layout.menu);layout.automatic=panel.Apply(layout.automatic);
		layout.automaticDivider=panel.Apply(layout.automaticDivider);layout.palm=panel.Apply(layout.palm);
		layout.previewRegion=panel.Apply(layout.previewRegion);layout.menuTitle=menu.Apply(layout.menuTitle);
		for(size_t i=0;i<layout.items.size();++i)layout.items[i]=(i<6 || i==10?panel:menu).Apply(layout.items[i]);
		for(auto& r:layout.dividers)r=panel.Apply(r);
		for(size_t i=0;i<3;++i){layout.previews[i]=panel.Apply(layout.previews[i]);layout.previewClips[i]=panel.Apply(layout.previewClips[i]);layout.previewDiameters[i]*=panel.scale;}
		layout.previewCornerRadius*=panel.scale;
		return layout;
	}
}

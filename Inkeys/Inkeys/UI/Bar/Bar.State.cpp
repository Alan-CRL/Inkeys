module;

#include "../../../IdtMain.h"

#include "../../../IdtI18n.h"
#include "../../../IdtI18nKeys.g.h"
#include "../../../IdtState.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <cmath>

module Inkeys.UI.Bar;
import :State;

import :Main;
import Inkeys.Other.Config;
import Inkeys.UI.Bar.BottomDock;
import Inkeys.UI.Bar.MainLayoutPolicy;
import Inkeys.UI.Bar.I18nFormat;

using namespace Inkeys::UI::UI3;

void BarStateClass::PositionUpdate(double tarZoom)
{
	if (owner_.IsBottomDockLayoutLocked())
	{
		// 底栏及脱离回弹阶段仍强制次级面板向上，避免纵向翻边。
		widgetPosition.primaryBar = false;
		const auto presented = owner_.BottomDockPresentedSnapshot();
		const double x = owner_.superellipseMap[
			BarUISetSuperellipseEnum::MainButton]->GetX() * tarZoom;
		const double windowWidth = static_cast<double>(owner_.barWindow.w);
		if (Inkeys::UI::Bar::NormalizeBarExpandDirectionAdjustment(
			Inkeys::config.UI.Bar.ExpandDirectionAdjustment.load())
			== Inkeys::UI::Bar::BarExpandDirectionAdjustment::Centerline)
			widgetPosition.mainBar =
				Inkeys::UI::Bar::ResolveBarBottomDockPositionMainBarSide(
					presented.centerMode, x, windowWidth,
					widgetPosition.mainBar);
		return;
	}

	// 获取主按钮中心位置
	double x = owner_.superellipseMap[BarUISetSuperellipseEnum::MainButton]->GetX() * tarZoom;
	double y = owner_.superellipseMap[BarUISetSuperellipseEnum::MainButton]->GetY() * tarZoom;
	double monW = static_cast<double>(owner_.barWindow.w);
	double monH = static_cast<double>(owner_.barWindow.h);

	// 判断主栏所有位置
	// 空间模式由渲染线程拿到完整稳定目标宽度后判定，此处不能按中轴覆盖已选侧。
	if (Inkeys::UI::Bar::NormalizeBarExpandDirectionAdjustment(
		Inkeys::config.UI.Bar.ExpandDirectionAdjustment.load())
		== Inkeys::UI::Bar::BarExpandDirectionAdjustment::Centerline
		&& isfinite(monW) && monW > 0.0)
		widgetPosition.mainBar = Inkeys::UI::Bar::ResolveBarMainBarRightSide(x, monW);

	// 判断菜单上下位置
	if (y <= monH * 2.0 / 5.0) widgetPosition.primaryBar = true;
	else widgetPosition.primaryBar = false;

	//Testa(to_string(x) + " " + to_string(monW / 2.0));
}
void BarStateClass::ThicknessDisplayUpdate()
{
	ThicknessDisplayUpdate(GetPenWidthMetrics(GetStateModeSnapshot()).resolvedWidthDip);
}
void BarStateClass::ThicknessDisplayUpdate(double penWidth)
{
	wstring tar = Inkeys::UI::Bar::Detail::FormatWidthDipDecimalText(
		IW(I18nKey.UI.Bar.DrawAttributes.ThicknessFormat), penWidth);

	owner_.wordMap[BarUISetWordEnum::DrawAttributeBar_ThicknessDisplay]->content.SetTar(tar);
}

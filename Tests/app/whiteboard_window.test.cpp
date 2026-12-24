#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../../Inkeys/IdtMain.h"
#include "../../Inkeys/IdtConfiguration.h"
#include "../../Inkeys/IdtI18n.h"
#include "../../Inkeys/resource.h"
#include "../../Inkeys/Inkeys/Drawing/Draw3/Draw3.HiddenWindowTest.h"
#include "../support/Record.h"
#include "Draw3SelfTest.h"

#include <array>

import Inkeys.Drawing.Draw3.drawing_controller;
import Inkeys.Other.Config;
import Inkeys.Text.Font;
import Inkeys.UI.Bar;
import Inkeys.UI.RenderPipeline;

namespace
{
	int RunWhiteboardWindow()
	{
		using Inkeys::Testing::Record;
		// 白板控件复用 UI3 字体，自检在产品启动之前进入，需显式建立同一组共享资产。
		if (!Record(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)), "initialize COM")) return 1;
		struct ComScope { ~ComScope() { CoUninitialize(); } } com;
		if (!Record(SUCCEEDED(Inkeys::UI::RenderPipeline::Initialize()), "initialize RenderPipeline")) return 1;
		struct PipelineScope { ~PipelineScope() { Inkeys::UI::RenderPipeline::Shutdown(); } } pipeline;
		IdtFontFileLoader::IsLoaderInitialized();
		IdtFontCollectionLoader::IsLoaderInitialized();
		const std::array<UINT, 4> fonts{ IDR_TTF1, IDR_TTF7, IDR_TTF3, IDR_TTF8 };
		if (!Record(SUCCEEDED(Inkeys::UI::RenderPipeline::InitializeFontCollection(IdtFontFileLoader::GetLoader(),
			IdtFontCollectionLoader::GetLoader(), fonts)), "initialize font collection")) return 1;
		// 自检同样早于产品的语言包加载；不加载时控件上的翻译文字全部为空。
		if (!Record(I18n::load(1, L"JSON", L"zh-CN"), "load zh-CN")) return 1;
		const auto& ui = Inkeys::config.Experimental.Inkeys3.UI3;
		Inkeys::UI::Bar::SetThemeMode(Inkeys::NormalizeThemeMode(ui.ThemeMode));
		Inkeys::UI::Bar::SetSizeMode(static_cast<int>(NormalizeBarSizeMode(ui.SizeMode)));
		Inkeys::UI::Bar::SetResidentOpacity(Inkeys::NormalizeResidentBackgroundOpacity(ui.BackgroundOpacity),
			Inkeys::NormalizeResidentContentOpacity(ui.ContentOpacity));
		Inkeys::UI::Bar::InitializeBarStyle(DesktopBarInstance());
		return Inkeys::Drawing::Draw3::RunWhiteboardWindowTest();
	}
}

// 约一分半钟：在真实窗口里逐项点按控件，并等待动画结束与休眠。运行期间用户操作键鼠会使它失败。
INKEYS_SUITE("draw3-whiteboard-window", "[desktop][draw3][whiteboard][alone]", [] { return Inkeys::Testing::Draw3SelfTest(RunWhiteboardWindow); });

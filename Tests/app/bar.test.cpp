#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../../Inkeys/IdtMain.h"
#include "../../Inkeys/IdtConfiguration.h"
#include "../../Inkeys/IdtState.h"
#include "../support/Artifacts.h"
#include "../support/Record.h"

import Inkeys.UI.Bar;
import Inkeys.UI.PageControl;

using namespace Inkeys::UI::Bar;

// 主栏与属性面板的产品场景自检。各项共用进程级的主栏实例与渲染管线，所以各占一个进程（alone）。
INKEYS_SHARDED_SUITE("bar-eraser-offscreen", "[warp][bar][eraser][alone]", 3, [] { return RunEraserAttributeOffscreenTest(); });
INKEYS_SHARDED_SUITE("bar-workspace-centering", "[warp][bar][alone]", 3, [] { return RunUi3WorkspaceCenteringTest(); });
INKEYS_SHARDED_SUITE("bar-bottom-dock-transition", "[warp][bar][alone]", 4, [] { return RunUi3BottomDockTransitionTest(); });
INKEYS_SUITE("bar-input-worker", "[window][bar][alone]", [] { return RunSharedInteractionWorkerTests(); });
INKEYS_SHARDED_SUITE("bar-idle-capacity", "[warp][bar][alone]", 5, [] { return RunIdleBackingResourceLifecycleTest(); });
INKEYS_SHARDED_SUITE("bar-shape-editor", "[warp][bar][shape][alone]", 8, [] { return RunShapeEditorOffscreenTest(); });
INKEYS_SHARDED_SUITE("bar-geometry-attribute", "[warp][bar][shape][alone]", 5, [] { return RunGeometryAttributeOffscreenTest(); });
INKEYS_SHARDED_SUITE("bar-host-offscreen", "[warp][bar][alone]", 5, [] { return RunUi3HostOffscreenTest(); });
// 第 2 份约半分钟：悬停对照依赖自然帧阶段留下的状态，不能再拆。
INKEYS_SHARDED_SUITE("bar-attribute-dirty", "[warp][bar][alone]", 2, [] { return RunUi3AttributeDirtyTest(); });
INKEYS_SUITE("bar-multitarget-benchmark", "[warp][bar][bench][alone]", [] { return RunUi3MultiTargetOffscreenBenchmark(); });
INKEYS_SUITE("bar-state-mode", "[pure][bar][alone]", [] { return RunConstructionAutoCollapseProductionTest() + RunStateModeProductionTest() + RunThicknessFineDialProductionTest(); });
INKEYS_SUITE("bar-pen-width", "[pure][bar][alone]", [] { return RunPenWidthPreferencesProductionTest() + RunPenWidthStateProductionTest(); });
INKEYS_SUITE("bar-shape-tool-state", "[pure][bar][shape][alone]", [] { return RunShapeToolStateProductionTest(); });
INKEYS_SUITE("page-control-hidden", "[window][bar][page][alone]", [] { return Inkeys::UI::PageControl::RunHiddenWindowTests(); });
INKEYS_SHARDED_SUITE("page-control-canvas-interference", "[window][bar][page][ppt][alone]", 2, [] { return Inkeys::UI::PageControl::RunHiddenPagerCanvasInterferenceTests(); });

// 定义在 IdtState.cpp；只供本用例使用，不进公共头文件。
int RunSettingOwnerRetryTest();
INKEYS_SUITE("setting-owner-retry", "[window][ppt][alone]", RunSettingOwnerRetryTest);

// 导出主栏各场景的像素与逐帧轨迹，供人工比对：app.exe --tool ui3-golden <目录>。
INKEYS_TOOL("ui3-golden", [](int argc, char** argv) { return argc < 1 ? 2 : RunUi3GoldenDump(std::filesystem::path(argv[0]).c_str()); });
INKEYS_TOOL("ui3-trace", [](int argc, char** argv) { return argc < 1 ? 2 : RunUi3TraceDump(std::filesystem::path(argv[0]).c_str()); });

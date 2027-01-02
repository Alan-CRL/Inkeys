#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../../Inkeys/IdtMain.h"
#include "../../Inkeys/Inkeys/Drawing/Draw3/Draw3.HiddenWindowTest.h"
#include "../../Inkeys/Inkeys/Drawing/Draw3/Draw3.Host.h"
#include "../../Inkeys/Inkeys/Drawing/Draw3/Draw3.PptTiming.h"
#include "../../Inkeys/Inkeys/Drawing/Draw3/Draw3.ShapeRendererTests.h"
#include "../../Inkeys/Inkeys/Drawing/Draw3/Draw3.PerformanceProbe.h"
#include "../../Inkeys/Inkeys/Drawing/Draw3/Draw3.HistoryProbe.h"
#include "../support/Record.h"
#include "Draw3SelfTest.h"

import Inkeys.Drawing.Draw3.contact_measurement;
import Inkeys.Drawing.Draw3.diagnostics;
import Inkeys.Drawing.Draw3.drawing_controller;
import Inkeys.Drawing.Draw3.graphics_initialization;
import Inkeys.Drawing.Draw3.ink_prediction;
import Inkeys.Drawing.Draw3.renderer;
import Inkeys.Drawing.Draw3.transparent_presentation;

int RunShapeCoreTests();
namespace Inkeys::Drawing::Draw3 { int RunCacheBudgetBenchmark() noexcept; }

using namespace Inkeys::Drawing::Draw3;
using Inkeys::Testing::Draw3SelfTest;

// 画布的产品场景自检。每项都会启动自己的绘制线程或进程级服务，所以各占一个进程（alone）。
INKEYS_SUITE("draw3-laser-resources", "[warp][draw3][alone]", [] { return Draw3SelfTest([] { return RunLaserResourceLifecycleValidation(); }); });
INKEYS_SUITE("draw3-layers", "[present][draw3][alone]", [] { return Draw3SelfTest([] { return RunPresentationLayersTest(); }); });
INKEYS_SUITE("draw3-environment-retarget", "[present][draw3][alone]", [] { return Draw3SelfTest([] { return RunEnvironmentRetargetTest(); }); });
INKEYS_SUITE("draw3-auxiliary-resource-lifecycle", "[warp][draw3][alone]", [] { return Draw3SelfTest([] { return RunAuxiliaryPresentationResourceLifecycleTest(); }); });
INKEYS_SUITE("draw3-ppt-completion-delivery", "[window][draw3][ppt][alone]", [] { return Draw3SelfTest([] { return RunPresentationCompletionDeliveryTest(); }); });
INKEYS_SUITE("draw3-device-policy", "[pure][draw3][alone]", [] { return Draw3SelfTest([] { return RunGraphicsDeviceSelectionTest(); }); });
INKEYS_SUITE("draw3-renderer-upload", "[warp][draw3][alone]", [] { return Draw3SelfTest([] { return RunRendererUploadValidation(); }); });
INKEYS_SUITE("draw3-canvas-debug", "[warp][draw3][alone]", [] { return Draw3SelfTest([] { return RunCanvasDebugOverlayValidation(); }); });
INKEYS_SUITE("draw3-whiteboard-pattern", "[warp][draw3][whiteboard][alone]", [] { return Draw3SelfTest([] { return RunWhiteboardPatternValidation(); }); });
INKEYS_SUITE("draw3-shape-renderer", "[warp][draw3][shape][alone]", [] { return RunShapeRendererTests(); });
INKEYS_SUITE("draw3-shape-core", "[pure][draw3][shape][alone]", [] { return RunShapeCoreTests() + RunShapeDocumentProductionTest(); });
INKEYS_SUITE("draw3-history-raster", "[warp][draw3][alone]", [] { return Draw3SelfTest([] { return RunHistoryRasterEquivalenceTest(); }); });
INKEYS_SUITE("draw3-page-overview", "[warp][draw3][alone]", [] { return Draw3SelfTest([] { return RunPageOverviewValidationTest(); }); });
INKEYS_SUITE("draw3-tile-readiness", "[warp][draw3][alone]", [] { return Draw3SelfTest([] { return RunTileReadinessCombinationTest(); }); });
INKEYS_SUITE("draw3-pan-shift", "[warp][draw3][pan][alone]", [] { return Draw3SelfTest([] { return RunPanShiftTest(); }); });
INKEYS_SUITE("draw3-pan-scroll", "[warp][draw3][pan][alone]", [] { return Draw3SelfTest([] { return RunPanScrollTest(false); }); });
INKEYS_SUITE("draw3-pan-scroll-swapchain", "[present][draw3][pan][alone]", [] { return Draw3SelfTest([] { return RunPanScrollTest(true); }); });
INKEYS_SUITE("draw3-renderer-pixel", "[warp][draw3][alone]", [] { return Draw3SelfTest([] { return RunRendererPixelTest(); }); });
INKEYS_SUITE("draw3-renderer-pixel-hardware", "[gpu][draw3][alone]", [] { return Draw3SelfTest([] { return RunRendererHardwarePixelTest(); }); });
INKEYS_SUITE("draw3-shape-editor-native-input", "[window][draw3][shape][alone]", [] { return RunShapeEditorNativeInputTests(); });
INKEYS_SUITE("draw3-pen-taper", "[pure][draw3][alone]", [] { return Draw3SelfTest([] { return RunPenTaperProductionProbe(); }); });
INKEYS_SUITE("draw3-idle-model-gap", "[pure][draw3][alone]", [] { return Draw3SelfTest([] { return RunIdleModelGapProductionProbe(); }); });
INKEYS_SUITE("draw3-palm-eraser", "[pure][draw3][eraser][alone]", [] { return Draw3SelfTest([] { return RunPalmEraserProductionProbe(); }); });
INKEYS_SUITE("draw3-pen-width", "[pure][draw3][alone]", [] { return Draw3SelfTest([] { return RunPenWidthProductionProbe(); }); });
INKEYS_SUITE("draw3-disabled-recovery-crash", "[window][draw3][nohook][alone]", [] { return RunDisabledRecoveryCrashTest(); });
INKEYS_SUITE("draw3-renderer-map", "[warp][draw3][alone]", [] { return Draw3SelfTest([] { return RunRendererMapCompatibilityTest(); }); });
INKEYS_SUITE("draw3-renderer-commit-failure", "[warp][draw3][alone]", [] { return Draw3SelfTest([] { return RunRendererFailureCommitTest(); }); });
INKEYS_SUITE("draw3-laser-raster-failure", "[warp][draw3][alone]", [] { return Draw3SelfTest([] { return RunLaserRasterFailureTest(); }); });
INKEYS_SUITE("draw3-contact-measurement", "[pure][draw3][alone]", [] { return Draw3SelfTest([] { return RunContactMeasurementSelfTest(); }); });
INKEYS_SUITE("draw3-whiteboard-storage", "[window][draw3][whiteboard][alone]", [] { return RunWhiteboardStorageProductionTest(); });
INKEYS_SUITE("draw3-parked-desktop-exit", "[window][draw3][alone]", [] { return Draw3SelfTest([] { return RunParkedDesktopExitAutoSaveTest(); }); });
INKEYS_SUITE("draw3-parked-ppt-retained", "[window][draw3][ppt][alone]", [] { return Draw3SelfTest([] { return RunParkedPresentationRetainedSaveTest(); }); });
INKEYS_SUITE("draw3-loaded-retained-install", "[window][draw3][ppt][alone]", [] { return Draw3SelfTest([] { return RunPresentationLoadedRetainedInstallTest(); }); });
INKEYS_SUITE("draw3-pending-topology-load", "[window][draw3][ppt][alone]", [] { return Draw3SelfTest([] { return RunPendingPresentationTopologyLoadTest(); }); });
INKEYS_SUITE("draw3-canvas-pan-feel", "[pure][draw3][pan][alone]", [] { return Draw3SelfTest([] { return RunCanvasPanFeelProductionProbe(); }); });
INKEYS_SUITE("draw3-control-fence", "[pure][draw3][alone]", [] { return Draw3SelfTest([] { return RunDraw3ControlFenceProductionProbe(); }); });
INKEYS_SUITE("draw3-fallback-stable-controller", "[pure][draw3][alone]", [] { return Draw3SelfTest([] { return RunFallbackStableControllerIsolationProbe(); }); });
INKEYS_SUITE("draw3-fallback-stable-lane", "[pure][draw3][alone]", [] { return Draw3SelfTest([] { return RunFallbackStableControllerLaneProbe(); }); });
INKEYS_SUITE("draw3-ppt-current-load-retry", "[window][draw3][ppt][alone]", [] { return Draw3SelfTest([] { return RunPresentationCurrentLoadRetryProbe(); }); });
INKEYS_SUITE("draw3-ulw-pipeline", "[window][draw3][alone]", [] { return Draw3SelfTest([] { return RunUlwPipelineSelfTest(); }); });
// 每份约一分钟：按真实节奏移动橡皮，并包含两次 7 秒停顿来验证长时间按住不动；缩短会改变被测条件。
INKEYS_SHARDED_SUITE("draw3-eraser-hidden", "[window][draw3][eraser][alone]", 2, [] { return Draw3SelfTest([] { return RunHiddenWindowIntegrationTest(true); }); });
INKEYS_SUITE("draw3-idle-hold-hidden", "[window][draw3][alone]", [] { return Draw3SelfTest([] { return RunIdleHoldReconnectHiddenTest(); }); });
INKEYS_SUITE("draw3-shape-focus-hidden", "[window][draw3][shape][alone]", [] { return Draw3SelfTest([] { return RunShapeFocusHiddenTest(); }); });
INKEYS_SUITE("draw3-shortcut-receipt-hidden", "[window][draw3][shape][alone]", [] { return Draw3SelfTest([] { return RunShortcutReceiptHiddenTest(); }); });
INKEYS_SUITE("draw3-hidden", "[window][draw3][alone]", [] { return Draw3SelfTest([] { return RunHiddenWindowIntegrationTest(); }); });
INKEYS_SUITE("draw3-haptic-trace", "[present][draw3][alone]", [] { return Draw3SelfTest([] { return RunHapticTraceTest(); }); });
INKEYS_SUITE("draw3-geometry-benchmark", "[pure][draw3][bench][alone]", [] { return Draw3SelfTest([] { return RunDraw3GeometryBenchmark(); }); });
INKEYS_SUITE("draw3-history-benchmark", "[warp][draw3][bench][alone]", [] { return Draw3SelfTest([] { return RunDraw3HistoryBenchmark(); }); });
INKEYS_SUITE("draw3-ulw-copy-benchmark", "[pure][draw3][bench][alone]", [] { return Draw3SelfTest([] { return RunUlwDirtyCopyBenchmark(); }); });
INKEYS_SUITE("draw3-cache-budget-benchmark", "[gpu][draw3][bench][alone]", [] { return Draw3SelfTest([] { return RunCacheBudgetBenchmark(); }); });
INKEYS_SUITE("draw3-cold-flip-benchmark", "[gpu][draw3][bench][alone]", [] { return Draw3SelfTest([] { return RunColdFlipGpuBenchmark(10); }); });
INKEYS_SUITE("draw3-whiteboard-load-benchmark", "[window][draw3][whiteboard][bench][alone]", [] { return Draw3SelfTest([] { return RunWhiteboardLoadBenchmark(20); }); });

INKEYS_SUITE("draw3-diagnostic-output", "[pure][draw3][alone]", []
	{
		return DiagnosticOutput::RunProductionTest([]() noexcept
			{
				SetCanvasPanDiagnosticsEnabled(true);
				SetLastError(ERROR_INVALID_DATA);
				LogCanvasPan("helper=canvas-pan-production value=%d", 42);
				LogCanvasPan("helper=canvas-pan-last-error preserved=%u", GetLastError() == ERROR_INVALID_DATA ? 1u : 0u);
				SetCanvasPanDiagnosticsEnabled(false);
				LogCanvasPan("helper=canvas-pan-disabled");
				SetCursorDiagnosticsEnabled(true);
				RecordCursorDiagnostic("helper=production message=中文 value=%d", 42);
				FlushCursorDiagnostics();
				LogFrameTiming(1, 2, 3, 4, 1.25, 16.0, false);
				LogHResult("[diagnostic-helper]", E_FAIL);
				LogWin32Error("[diagnostic-helper]", ERROR_INVALID_HANDLE);
				SetEnvironmentVariableW(L"INKEYS_PPT_TIMING", L"1");
				TracePptTiming("diagnostic-helper", 1, 2);
				SetCursorDiagnosticsEnabled(false);
			});
	});

// 采集隐藏窗口下的运行时性能指标，结果写到指定目录：app.exe --tool host-metrics <目录>。
INKEYS_TOOL("host-metrics", [](int argc, char** argv)
{
	if (argc < 1) return 2;
	const auto root = std::filesystem::path(argv[0]).wstring();
	return Draw3SelfTest([&] { return RunHiddenWindowRuntimeMetricsSmoke(root.c_str()); });
});

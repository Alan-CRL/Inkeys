#include "../../../IdtMain.h"
#include "../../../../Tests/support/Record.h"
#include "../../../../Tests/support/Shard.h"
#include "../../../IdtState.h"
#include "../../../resource.h"
#include "../../Drawing/Draw3/Draw3.ShapeInteraction.h"

#include <windows.h>
#include <crtdbg.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <initializer_list>
#include <sstream>
#include <string>
#include <utility>
#include <vector>
#include <wincodec.h>

// UI3 自动脏区离屏验证（--ui3-attribute-dirty-test）。
// 在完整主栏场景里逐项改变视觉状态，每帧核对「实际变化像素 ⊆ 影子登记表脏区」，并记录影子与生产脏区面积。
// 夹具每帧强制整幅提交，生产读回即为正确整幅画面，相邻两帧之差就是真实变化。
// V3（影子模式）只诊断：报告越界帧与未覆盖区域，基础设施失败才返回非 0；
// 面板与自绘对象接入后（V4 起）把对应场景改为硬断言。

module Inkeys.UI.Bar;
import :Main;
import :Layout;
import :State;
import Inkeys.UI.Bar.PanelLayoutModel;
import Inkeys.UI.Bar.LayoutModel;
import :Theme;
import Inkeys.UI.RenderPipeline;
import Inkeys.Text.Font;

using namespace Inkeys::UI::UI3;
using namespace Inkeys::UI::Bar;
namespace Pipeline = Inkeys::UI::RenderPipeline;

namespace
{
	struct Capture
	{
		SIZE size{};
		std::vector<BYTE> bytes;
		unsigned serial = 0;
	};

	struct StepStats
	{
		std::string name;
		unsigned frames = 0, compared = 0, violations = 0, skippedMapping = 0, purity = 0;
		// 只用生产脏区（登记表 ∪ 光影）判定的越界：不含影子登记表，检验主栏迁移后的覆盖完整性。
		unsigned productionViolations = 0;
		unsigned changedFrames = 0, purityLogged = 0;
		// 未分类整窗帧数（原因位 1）、各帧原因位并集，以及只有已登记字号修正动画在进行的帧数。
		unsigned fullFrames = 0, fullReasons = 0, fontRegistryFrames = 0;
		double shadowArea = 0, presentArea = 0;
		RECT worstUncovered{};
	};

	LONG Area(const RECT& rect) noexcept
	{
		return rect.right > rect.left && rect.bottom > rect.top ? (rect.right - rect.left) * (rect.bottom - rect.top) : 0;
	}

	// 两帧之间变化像素的外接矩形（客户区坐标）；无变化时为空。
	RECT DifferenceBounds(const Capture& before, const Capture& after)
	{
		RECT bounds{ LONG_MAX, LONG_MAX, LONG_MIN, LONG_MIN };
		bool any = false;
		const LONG width = after.size.cx, height = after.size.cy;
		for (LONG y = 0; y < height; ++y)
		{
			const BYTE* a = before.bytes.data() + static_cast<size_t>(y) * width * 4;
			const BYTE* b = after.bytes.data() + static_cast<size_t>(y) * width * 4;
			if (std::memcmp(a, b, static_cast<size_t>(width) * 4) == 0) continue;
			for (LONG x = 0; x < width; ++x)
				if (std::memcmp(a + x * 4, b + x * 4, 4) != 0)
				{
					any = true;
					bounds.left = (std::min)(bounds.left, x); bounds.right = (std::max)(bounds.right, x + 1);
					bounds.top = (std::min)(bounds.top, y); bounds.bottom = (std::max)(bounds.bottom, y + 1);
				}
		}
		return any ? bounds : RECT{};
	}

	bool Contains(const RECT& outer, const RECT& inner) noexcept
	{
		if (Area(inner) == 0) return true;
		return inner.left >= outer.left && inner.top >= outer.top && inner.right <= outer.right && inner.bottom <= outer.bottom;
	}

	std::string Text(const RECT& rect)
	{
		std::ostringstream text;
		text << '[' << rect.left << ',' << rect.top << ',' << rect.right << ',' << rect.bottom << ']';
		return text.str();
	}

	// 读回字节另存 PNG（32bpp 预乘 BGRA，行距 = 宽×4），仅供逐帧差异排查。
	void SaveCapturePng(SIZE size, const std::vector<BYTE>& bytes, const std::filesystem::path& path)
	{
		if (size.cx <= 0 || size.cy <= 0 || bytes.size() < static_cast<size_t>(size.cx) * size.cy * 4) return;
		IWICImagingFactory* factory = nullptr; IWICStream* stream = nullptr; IWICBitmapEncoder* encoder = nullptr;
		IWICBitmapFrameEncode* frame = nullptr; IPropertyBag2* options = nullptr;
		HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
		if (SUCCEEDED(hr)) hr = factory->CreateStream(&stream);
		if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
		if (SUCCEEDED(hr)) hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
		if (SUCCEEDED(hr)) hr = encoder->Initialize(stream, WICBitmapEncoderNoCache);
		if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&frame, &options);
		if (SUCCEEDED(hr)) hr = frame->Initialize(options);
		if (SUCCEEDED(hr)) hr = frame->SetSize(static_cast<UINT>(size.cx), static_cast<UINT>(size.cy));
		WICPixelFormatGUID format = GUID_WICPixelFormat32bppPBGRA;
		if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&format);
		const UINT stride = static_cast<UINT>(size.cx) * 4;
		if (SUCCEEDED(hr)) hr = frame->WritePixels(static_cast<UINT>(size.cy), stride, stride * static_cast<UINT>(size.cy), const_cast<BYTE*>(bytes.data()));
		if (SUCCEEDED(hr)) hr = frame->Commit();
		if (SUCCEEDED(hr)) hr = encoder->Commit();
		if (options) options->Release();
		if (frame) frame->Release();
		if (encoder) encoder->Release();
		if (stream) stream->Release();
		if (factory) factory->Release();
	}
}

namespace Inkeys::UI::Bar
{
	int RunUi3AttributeDirtyTest()
	{
		SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
		_CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE); _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
		struct RuntimeScope
		{
			std::wstring originalPath = globalPath;
			bool com = false, pipeline = false;
			~RuntimeScope()
			{
				SetBarVisualShadowTestHook(DesktopBarInstance(), {});
				SetThemeStyleSource(nullptr);
				Inkeys::Drawing::Draw3::PublishShapeUiSnapshot({});
				DesktopBarInstance().specTarget.Discard();
				if (pipeline) Pipeline::Shutdown();
				if (com) CoUninitialize();
				globalPath = originalPath;
			}
		} runtime;

		const auto directory = std::filesystem::absolute(L"Build/ui3-attribute-dirty");
		std::filesystem::create_directories(directory / L"runtime-config/Inkeys/Config");
		globalPath = (directory / L"runtime-config").wstring() + L"\\";
		std::ofstream report(directory / L"results.log", std::ios::binary | std::ios::trunc);
		if (!report) return 4;

		runtime.com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
		if (!runtime.com) return 2;
		runtime.pipeline = SUCCEEDED(Pipeline::Initialize());
		if (!runtime.pipeline) return 3;
		IdtFontFileLoader::IsLoaderInitialized(); IdtFontCollectionLoader::IsLoaderInitialized();
		const std::array<UINT, 4> fonts{ IDR_TTF1, IDR_TTF7, IDR_TTF3, IDR_TTF8 };
		if (FAILED(Pipeline::InitializeFontCollection(IdtFontFileLoader::GetLoader(), IdtFontCollectionLoader::GetLoader(), fonts)))
			return 5;

		auto& owner = DesktopBarInstance();
		// 分片运行时每个进程只核对一部分阶段：动画阶段，或自然帧与悬停对照阶段。负责后者的进程仍按原顺序执行
		// 前一阶段的全部动作，但关闭动画、只画几帧、不核对。悬停对照依赖自然帧阶段留下的状态，两者不能再拆开。
		const bool checkAnimated = Inkeys::Testing::TakeShard(), checkNatural = Inkeys::Testing::TakeShard();
		Capture current, previous;
		BarVisualShadowFrame shadow{};
		unsigned shadowFrames = 0, captures = 0;
		std::vector<StepStats> steps;
		StepStats* step = nullptr;

		BarGoldenMainSceneHost host;
		host.visualShadowObserver = [&](const BarVisualShadowFrame& frame) { shadow = frame; ++shadowFrames; };
		host.captured = [&](const UPDATELAYEREDWINDOWINFO& info, const std::vector<BYTE>& bytes)
			{
				current.size = *info.psize;
				current.bytes = bytes;
				current.serial = ++captures;
			};
		// 自然帧对照（动画关闭）：每个交互先跑自然帧（生产局部提交，读回保留画面 R），再强制整幅（参考 F），
		// 状态不变时 R 必须逐字节等于 F；自然帧未呈现而前后参考不同，说明变化未触发呈现。两类都是硬失败。
		unsigned naturalChecks = 0, naturalMismatches = 0, naturalMissed = 0, naturalPartial = 0, naturalUnsettled = 0, naturalTransient = 0;
		// hover.equivalence（B3）：完成的遍数、逐帧比较帧数、O 路径呈现帧数与不等帧数。
		unsigned hoverEqPasses = 0, hoverEqFrames = 0, hoverEqPresented = 0, hoverEqDiffs = 0;
		// 开动画按压步骤中带「未分类」整窗位的自然帧数（按钮标签字号修正已由登记表采样，不得再整窗）。
		unsigned naturalAnimFrames = 0, naturalAnimUnclassified = 0, naturalAnimUnsettled = 0;
		double naturalDirtyArea = 0, naturalWindowArea = 0;
		std::function<bool()> naturalFrameRef;
		host.settledNatural = [&](const std::function<bool()>& renderFrame, const std::function<bool()>& naturalFrame) -> bool
			{
				naturalFrameRef = naturalFrame;
				return host.settled(renderFrame);
			};
		host.settled = [&](const std::function<bool()>& renderFrame)
			{
				// 渲染一帧并核对；返回基础设施是否正常。
				auto frame = [&]() -> bool
					{
						const unsigned shadowBefore = shadowFrames;
						previous = current;
						if (!renderFrame()) return false;
						if (!step) return true;
						++step->frames;
						if (shadowFrames == shadowBefore) return true; // 本帧影子未提交（未进入呈现分支）
						step->purity += static_cast<unsigned>(shadow.purityMismatches + shadow.purityGroupMismatches);
						if (!shadow.purityNames.empty() && step->purityLogged < 3)
						{
							++step->purityLogged;
							report << "IMPURE " << step->name << " frame=" << step->frames;
							for (const auto& name : shadow.purityNames) report << ' ' << name;
							report << '\n';
						}
						if (previous.bytes.empty() || previous.size.cx != current.size.cx || previous.size.cy != current.size.cy
							|| previous.bytes.size() != current.bytes.size())
						{
							++step->skippedMapping;
							return true;
						}
						++step->compared;
						const RECT changed = DifferenceBounds(previous, current);
						if (Area(changed) > 0) ++step->changedFrames;
						if (shadow.fullReason & 1u) ++step->fullFrames;
						step->fullReasons |= shadow.fullReason;
						if (shadow.fontRegistryOnly) ++step->fontRegistryFrames;
						// 允许范围 = 影子登记表 ∪ 面板登记表 ∪ 生产光影脏区（光影不在登记表比较范围）。
						RECT allowed = shadow.shadowDamage;
						for (const RECT& extra : { shadow.panelDamage, shadow.lightDamage })
						{
							if (Area(extra) == 0) continue;
							if (Area(allowed) == 0) { allowed = extra; continue; }
							allowed.left = (std::min)(allowed.left, extra.left); allowed.top = (std::min)(allowed.top, extra.top);
							allowed.right = (std::max)(allowed.right, extra.right); allowed.bottom = (std::max)(allowed.bottom, extra.bottom);
						}
						RECT production = shadow.panelDamage;
						if (Area(shadow.lightDamage) > 0)
						{
							if (Area(production) == 0) production = shadow.lightDamage;
							else
							{
								production.left = (std::min)(production.left, shadow.lightDamage.left); production.top = (std::min)(production.top, shadow.lightDamage.top);
								production.right = (std::max)(production.right, shadow.lightDamage.right); production.bottom = (std::max)(production.bottom, shadow.lightDamage.bottom);
							}
						}
						if (!Contains(production, changed))
						{
							++step->productionViolations;
							report << "PROD-UNCOVERED " << step->name << " frame=" << step->frames << " changed=" << Text(changed)
								<< " panel=" << Text(shadow.panelDamage) << " light=" << Text(shadow.lightDamage) << " changedNames=";
							for (const auto& n : shadow.panelChangedNames) report << n << ' ';
							report << '\n';
						}
						step->shadowArea += Area(allowed);
						step->presentArea += Area(shadow.presentDirty);
						if (!Contains(allowed, changed))
						{
							++step->violations;
							if (Area(changed) > Area(step->worstUncovered)) step->worstUncovered = changed;
							report << "UNCOVERED " << step->name << " frame=" << step->frames << " changed=" << Text(changed)
								<< " shadow=" << Text(shadow.shadowDamage) << " panel=" << Text(shadow.panelDamage)
								<< " present=" << Text(shadow.presentDirty) << '\n';
						}
						return true;
					};
				auto passThrough = [&](const std::function<void()>& action) -> bool
					{
						const bool animation = std::exchange(UiAnimationEnabled, false);
						action();
						owner.UpdateRendering(false);
						bool drawn = true;
						for (int i = 0; i < 4 && drawn; ++i) drawn = renderFrame();
						UiAnimationEnabled = animation;
						return drawn;
					};
				auto run = [&](const char* name, const std::function<void()>& action, int frames = 40,
					const std::function<void()>& afterFrame = {}) -> bool
					{
						if (!checkAnimated) return passThrough(action);
						steps.push_back({});
						step = &steps.back();
						step->name = name;
						action();
						owner.UpdateRendering(false);
						for (int i = 0; i < frames; ++i) { if (!frame()) return false; if (afterFrame) afterFrame(); }
						step = nullptr;
						return true;
					};
				// 悬停握手与产品交互端一致：交互端只写请求（进入/淡出离开），渲染帧首对账启动淡入或淡出。
				auto hoverStage = [&](BarIndependentHoverTarget target, BarUISetShapeEnum key, const char* name) -> bool
					{
						const auto shape = owner.shapeMap[key];
						if (!shape || !shape->fill) return true;
						const std::string enter = std::string(name) + ".hover";
						const std::string leave = std::string(name) + ".leave";
						auto& request = owner.independentHoverRequests[static_cast<size_t>(target)];
						return run(enter.c_str(), [&] { request.Enter(); })
							&& run(leave.c_str(), [&] { request.Leave(HoverLeave::Fade); });
					};
				// 基线两帧不计入统计，建立影子已提交快照与上一帧读回。
				if (!frame() || !frame()) return false;
				bool ok = run("static", [] {});
				ok = ok && hoverStage(BarIndependentHoverTarget::DrawAttributeBrush, BarUISetShapeEnum::DrawAttributeBar_Brush1, "draw.brush");
				ok = ok && hoverStage(BarIndependentHoverTarget::DrawAttributeHighlight, BarUISetShapeEnum::DrawAttributeBar_Highlight1, "draw.highlighter");
				ok = ok && hoverStage(BarIndependentHoverTarget::DrawAttributeLaser, BarUISetShapeEnum::DrawAttributeBar_Laser, "draw.laser");
				ok = ok && hoverStage(BarIndependentHoverTarget::DrawAttributeColorPickerEntry,
					BarUISetShapeEnum::DrawAttributeBar_ColorSelect12Feedback, "draw.picker-entry");
				// 粗细区按组合登记，三档预设与三角按钮的悬停底板必须进入组合采样（V10 实机回归）。
				ok = ok && hoverStage(BarIndependentHoverTarget::DrawAttributeThicknessFine, BarUISetShapeEnum::DrawAttributeBar_ThicknessFine, "draw.thickness-fine");
				ok = ok && hoverStage(BarIndependentHoverTarget::DrawAttributeThicknessCoarse, BarUISetShapeEnum::DrawAttributeBar_ThicknessCoarse, "draw.thickness-coarse");
				ok = ok && hoverStage(BarIndependentHoverTarget::DrawAttributeThicknessAdjust, BarUISetShapeEnum::DrawAttributeBar_ThicknessAdjust, "draw.thickness-adjust");
				for (size_t i = 0; i < owner.drawAttributeSwatchFeedback.size() && i < 2; ++i)
				{
					const auto key = static_cast<BarUISetShapeEnum>(static_cast<int>(BarUISetShapeEnum::DrawAttributeBar_ColorSelect1Feedback) + i);
					const std::string name = "draw.swatch" + std::to_string(i + 1);
					ok = ok && hoverStage(static_cast<BarIndependentHoverTarget>(
						static_cast<int>(BarIndependentHoverTarget::DrawAttributeColorSelect1) + static_cast<int>(i)), key, name.c_str());
				}
				if (auto* select = owner.barButtonSet.preset[static_cast<int>(BarButtonPresetEnum::Select)])
				{
					ok = ok && run("main.select.hover", [&] { select->hoverPressRequest.Enter(); });
					ok = ok && run("main.select.leave", [&] { select->hoverPressRequest.Leave(HoverLeave::Fade); });
					ok = ok && run("main.select.press", [&] { select->hoverPressRequest.Press(true); });
					ok = ok && run("main.select.release", [&] { select->hoverPressRequest.Press(false); });
				}
				ok = ok && run("picker.open", [&] { owner.barState.drawAttributeBar.colorPickerOpen = true; }, 60);
				ok = ok && run("picker.tone", [&] { owner.colorPicker.colorPickerDarkTone = !owner.colorPicker.colorPickerDarkTone; }, 40);
				ok = ok && run("picker.close", [&] { owner.barState.drawAttributeBar.colorPickerOpen = false; }, 60);
				// More 开合不重启主栏批次：More 进度必须计入外框活动，收集可见外框与预测包络都依赖它。
				bool moreOuterFrame = false;
				ok = ok && run("more.expand", [&] { owner.barState.moreExpanded = true; }, 60, [&] {
					moreOuterFrame |= (owner.AnimationActivityMask() & static_cast<std::uint32_t>(UiActivityTag::OuterFrame)) != 0; });
				if (ok && checkAnimated && !moreOuterFrame) { report << "MORE-ACTIVITY more.expand never marked the outer frame\n"; ok = false; }
				ok = ok && run("more.collapse", [&] { owner.barState.moreExpanded = false; }, 60);

				// —— 属性面板：经面板自己的 Pointer 入口注入真实悬停/按下/抬起（布局坐标 = 呈现快照矩形中心 × zoom）。
				auto message = [](UINT kind, double x, double y, bool left)
					{
						ExMessage m{}; m.message = kind; m.x = static_cast<short>(x); m.y = static_cast<short>(y); m.lbutton = left;
						return m;
					};
				ok = ok && run("eraser.open", [&]
					{
						owner.barState.drawAttribute = false; (void)ChangeStateModeToEraser();
						owner.barState.eraserAttribute = true; owner.barButtonSet.StateUpdate();
					}, 90);
				auto eraserCenter = [&](int item)
					{
						const auto snapshot = owner.eraserAttribute.PresentationSnapshot();
						const auto r = snapshot.geometry.items[item];
						return std::pair<double, double>{ (r.left + r.right) / 2 * snapshot.zoom, (r.top + r.bottom) / 2 * snapshot.zoom };
					};
				// 0=清空、9=设置只悬停（点击会切模式或打开设置窗口）；1–3 尺寸、4 自动粗细、5 菜单箭头、10 手掌。
				for (int item : { 0, 1, 2, 3, 4, 10 })
				{
					const std::string base = "eraser.item" + std::to_string(item);
					const auto [x, y] = eraserCenter(item);
					ok = ok && run((base + ".hover").c_str(), [&] { (void)owner.eraserAttribute.Pointer(owner, message(WM_MOUSEMOVE, x, y, false)); });
					if (item != 0)
					{
						ok = ok && run((base + ".press").c_str(), [&] { (void)owner.eraserAttribute.Pointer(owner, message(WM_LBUTTONDOWN, x, y, true)); });
						ok = ok && run((base + ".release").c_str(), [&] { (void)owner.eraserAttribute.Pointer(owner, message(WM_LBUTTONUP, x, y, false)); }, 60);
					}
					ok = ok && run((base + ".leave").c_str(), [&] { (void)owner.eraserAttribute.ResetPointerFeedback(); });
				}
				{
					const auto [x, y] = eraserCenter(5);
					ok = ok && run("eraser.menu.open", [&]
						{
							(void)owner.eraserAttribute.Pointer(owner, message(WM_LBUTTONDOWN, x, y, true));
							(void)owner.eraserAttribute.Pointer(owner, message(WM_LBUTTONUP, x, y, false));
						}, 90);
				}
				for (int item : { 6, 7, 8, 9 })
				{
					const std::string base = "eraser.menu.item" + std::to_string(item);
					const auto [x, y] = eraserCenter(item);
					ok = ok && run((base + ".hover").c_str(), [&] { (void)owner.eraserAttribute.Pointer(owner, message(WM_MOUSEMOVE, x, y, false)); });
					if (item != 9)
					{
						ok = ok && run((base + ".press").c_str(), [&] { (void)owner.eraserAttribute.Pointer(owner, message(WM_LBUTTONDOWN, x, y, true)); });
						ok = ok && run((base + ".release").c_str(), [&] { (void)owner.eraserAttribute.Pointer(owner, message(WM_LBUTTONUP, x, y, false)); }, 60);
					}
					ok = ok && run((base + ".leave").c_str(), [&] { (void)owner.eraserAttribute.ResetPointerFeedback(); });
				}
				ok = ok && run("eraser.close", [&] { owner.barState.eraserSensitivityOpen = false; owner.barState.eraserAttribute = false; }, 90);

				ok = ok && run("geometry.open", [&]
					{
						(void)ChangeStateModeToShape(); owner.barState.geometryAttribute = true; owner.barButtonSet.StateUpdate();
					}, 120);
				auto geometryCenter = [&](int item)
					{
						const auto snapshot = owner.geometryAttribute.PresentationSnapshot();
						const auto r = snapshot.items[item];
						return std::pair<double, double>{ (r.left + r.right) / 2 * snapshot.zoom, (r.top + r.bottom) / 2 * snapshot.zoom };
					};
				// 类别前两项悬停；线型与粗细档悬停并点击（选中转移）。
				for (int item : { 0, 1, GeometryStyleBegin + 1, GeometryPatternBegin + 1, GeometryThicknessBegin + 1, GeometryThicknessBegin + 2 })
				{
					const std::string base = "geometry.item" + std::to_string(item);
					const auto [x, y] = geometryCenter(item);
					ok = ok && run((base + ".hover").c_str(), [&] { (void)owner.geometryAttribute.Pointer(owner, message(WM_MOUSEMOVE, x, y, false)); });
					if (item >= GeometryStyleBegin)
					{
						ok = ok && run((base + ".press").c_str(), [&] { (void)owner.geometryAttribute.Pointer(owner, message(WM_LBUTTONDOWN, x, y, true)); });
						ok = ok && run((base + ".release").c_str(), [&] { (void)owner.geometryAttribute.Pointer(owner, message(WM_LBUTTONUP, x, y, false)); }, 60);
					}
					ok = ok && run((base + ".leave").c_str(), [&] { (void)owner.geometryAttribute.ResetPointerFeedback(); });
				}
				ok = ok && run("geometry.close", [&] { owner.barState.geometryAttribute = false; }, 120);
				if (!ok || !naturalFrameRef || !checkNatural) return ok;

				// —— 自然帧对照阶段：关闭动画，每个交互一帧到位。
				const bool savedAnimation = UiAnimationEnabled;
				UiAnimationEnabled = false;
				Capture reference;
				if (!renderFrame()) return false;
				reference = current;
				auto natural = [&](const std::string& name, const std::function<void()>& action, int maxFrames = 8) -> bool
					{
						action();
						const BarVisualShadowFrame before = shadow;
						// 动画关闭时部分交互仍分两帧完成（悬停握手先显示后淡出），连续跑自然帧直到不再呈现，
						// 取最后一次局部提交的保留画面；状态稳定后才与整幅参考比较。
						bool presented = false;
						Capture retained;
						BarVisualShadowFrame naturalShadow{};
						RECT dirtyUnion{};
						std::vector<RECT> iterations;
						std::vector<std::vector<std::string>> changedLog;
						bool settled = false, replaced = false, alphaReplaced = false;
						unsigned anyFullReason = 0;
						for (int i = 0; i < maxFrames; ++i)
						{
							if (!naturalFrameRef()) { settled = true; break; }
							presented = true; retained = current; naturalShadow = shadow; iterations.push_back(shadow.presentDirty);
							if (naturalChecks < 6 || name.find("n.draw.swatch2") != std::string::npos || name.find("n.more") != std::string::npos || name.find("n.main.preset2") != std::string::npos || name.find("n.main.open") != std::string::npos || name.find("n.main.panel") != std::string::npos || name.find("n.anim") != std::string::npos)
							{
								report << "NATURAL-FRAME " << name << " i=" << i << " viewport=" << shadow.viewport.cx << 'x' << shadow.viewport.cy
									<< " present=" << Text(shadow.presentDirty) << " shadow=" << Text(shadow.shadowDamage)
									<< " panel=" << Text(shadow.panelDamage) << " light=" << Text(shadow.lightDamage) << " reason=" << shadow.fullReason << " changed=";
								for (const auto& n : shadow.panelChangedNames) report << n << ' ';
								report << '\n';
							}
							changedLog.push_back(shadow.panelChangedNames);
							// 只统计开动画的按下/抬起步骤（打开/关闭面板本身另有整窗原因）。
							const bool animPress = name.rfind("n.anim", 0) == 0
								&& (name.find(".press") != std::string::npos || name.find(".release") != std::string::npos);
							if (animPress)
							{
								++naturalAnimFrames;
								if (shadow.fullReason & 1u) ++naturalAnimUnclassified;
							}
							if (shadow.fullReason & 4u) replaced = true;
							if (shadow.fullReason & 8u) alphaReplaced = true;
							anyFullReason |= shadow.fullReason;
							// 1 像素保活不计入并集（它固定在窗口左上角，会把并集拉成大矩形）。
							if (Area(shadow.presentDirty) <= 1) {}
							else if (Area(dirtyUnion) == 0) dirtyUnion = shadow.presentDirty;
							else
							{
								dirtyUnion.left = (std::min)(dirtyUnion.left, shadow.presentDirty.left); dirtyUnion.top = (std::min)(dirtyUnion.top, shadow.presentDirty.top);
								dirtyUnion.right = (std::max)(dirtyUnion.right, shadow.presentDirty.right); dirtyUnion.bottom = (std::max)(dirtyUnion.bottom, shadow.presentDirty.bottom);
							}
						}
						naturalShadow.presentDirty = dirtyUnion;
						// 开动画按压步骤逐项把关：必须真的局部呈现过（非空脏区、非整窗替换），否则视为未通过。
						if (name.rfind("n.anim", 0) == 0
							&& (name.find(".press") != std::string::npos || name.find(".release") != std::string::npos)
							&& (!presented || replaced || alphaReplaced || anyFullReason != 0 || Area(dirtyUnion) == 0))
						{
							++naturalAnimUnsettled;
							report << "NATURAL-ANIM-FAIL " << name << " presented=" << presented << " replaced=" << replaced << " alpha=" << alphaReplaced << " reasons=" << anyFullReason
								<< " dirty=" << Text(dirtyUnion) << '\n';
						}
						if (!renderFrame()) return false;
						const Capture full = current;
						++naturalChecks;
						const bool sameSize = full.size.cx == reference.size.cx && full.size.cy == reference.size.cy;
						if (presented && replaced)
						{
							// 窗口尺寸变化引起整窗替换（容量收放的过渡）：比较的不是局部脏区，单独计数。
							++naturalTransient;
						}
						else if (presented && !settled)
						{
							// 状态持续变化（例如动画关闭时选中按钮上的悬停与选中目标互相改写）：无法与整幅参考逐字节比较。
							++naturalUnsettled;
							if (name.rfind("n.anim", 0) == 0 && (name.find(".press") != std::string::npos || name.find(".release") != std::string::npos))
								++naturalAnimUnsettled;
							report << "NATURAL-UNSETTLED " << name << '\n';
						}
						else if (presented)
						{
							if (retained.size.cx == full.size.cx && retained.size.cy == full.size.cy && retained.bytes != full.bytes)
							{
								++naturalMismatches;
								report << "NATURAL-MISMATCH " << name << " retained!=full diff=" << Text(DifferenceBounds(retained, full))
									<< " dirty=" << Text(naturalShadow.presentDirty) << " frames=";
								for (const auto& r : iterations) report << Text(r);
								report << " changed=";
								for (const auto& names : changedLog)
								{
									report << '{';
									for (const auto& n : names) report << n << ' ';
									report << '}';
								}
								report << '\n';
							}
							const LONG window = full.size.cx * full.size.cy;
							naturalWindowArea += window; naturalDirtyArea += Area(naturalShadow.presentDirty);
							if (Area(naturalShadow.presentDirty) < window) ++naturalPartial;
							report << "NATURAL " << name << " reason=" << naturalShadow.fullReason << " dirty=" << Text(naturalShadow.presentDirty)
								<< " area=" << (window > 0 ? static_cast<double>(Area(naturalShadow.presentDirty)) / window : 0.0) << '\n';
						}
						else if (sameSize && reference.bytes != full.bytes)
						{
							++naturalMissed;
							report << "NATURAL-MISSED " << name << " changed=" << Text(DifferenceBounds(reference, full)) << '\n';
						}
						(void)before;
						reference = full;
						return true;
					};
				// 准备步骤：切换工具模式、开合面板会改变窗口尺寸（整窗替换）并牵动旧路径，强制整幅推进到稳定，不做断言。
				auto setup = [&](const std::function<void()>& action) -> bool
					{
						action();
						for (int i = 0; i < 4; ++i) if (!renderFrame()) return false;
						reference = current;
						return true;
					};
				bool nat = setup([&]
					{
						owner.barState.drawAttribute = false; (void)ChangeStateModeToEraser();
						owner.barState.eraserAttribute = true; owner.barButtonSet.StateUpdate();
					});
				for (int item : { 0, 1, 2, 3, 4, 10 })
				{
					const std::string base = "n.eraser.item" + std::to_string(item);
					const auto [x, y] = eraserCenter(item);
					nat = nat && natural(base + ".hover", [&] { (void)owner.eraserAttribute.Pointer(owner, message(WM_MOUSEMOVE, x, y, false)); });
					if (item != 0)
					{
						nat = nat && natural(base + ".press", [&] { (void)owner.eraserAttribute.Pointer(owner, message(WM_LBUTTONDOWN, x, y, true)); });
						nat = nat && natural(base + ".release", [&] { (void)owner.eraserAttribute.Pointer(owner, message(WM_LBUTTONUP, x, y, false)); });
					}
					nat = nat && natural(base + ".leave", [&] { (void)owner.eraserAttribute.ResetPointerFeedback(); });
				}
				{
					const auto [x, y] = eraserCenter(5);
					nat = nat && setup([&]
						{
							(void)owner.eraserAttribute.Pointer(owner, message(WM_LBUTTONDOWN, x, y, true));
							(void)owner.eraserAttribute.Pointer(owner, message(WM_LBUTTONUP, x, y, false));
						});
				}
				for (int item : { 6, 7, 8 })
				{
					const std::string base = "n.eraser.menu.item" + std::to_string(item);
					const auto [x, y] = eraserCenter(item);
					nat = nat && natural(base + ".hover", [&] { (void)owner.eraserAttribute.Pointer(owner, message(WM_MOUSEMOVE, x, y, false)); });
					nat = nat && natural(base + ".press", [&] { (void)owner.eraserAttribute.Pointer(owner, message(WM_LBUTTONDOWN, x, y, true)); });
					nat = nat && natural(base + ".release", [&] { (void)owner.eraserAttribute.Pointer(owner, message(WM_LBUTTONUP, x, y, false)); });
					nat = nat && natural(base + ".leave", [&] { (void)owner.eraserAttribute.ResetPointerFeedback(); });
				}
				nat = nat && setup([&] { owner.barState.eraserSensitivityOpen = false; owner.barState.eraserAttribute = false; });
				nat = nat && setup([&]
					{
						(void)ChangeStateModeToShape(); owner.barState.geometryAttribute = true; owner.barButtonSet.StateUpdate();
					});
				for (int item : { 0, 1, GeometryStyleBegin, GeometryStyleBegin + 1, GeometryPatternBegin, GeometryPatternBegin + 1,
					GeometryThicknessBegin, GeometryThicknessBegin + 1, GeometryThicknessBegin + 2 })
				{
					const std::string base = "n.geometry.item" + std::to_string(item);
					const auto [x, y] = geometryCenter(item);
					nat = nat && natural(base + ".hover", [&] { (void)owner.geometryAttribute.Pointer(owner, message(WM_MOUSEMOVE, x, y, false)); });
					if (item >= GeometryStyleBegin)
					{
						nat = nat && natural(base + ".press", [&] { (void)owner.geometryAttribute.Pointer(owner, message(WM_LBUTTONDOWN, x, y, true)); });
						nat = nat && natural(base + ".release", [&] { (void)owner.geometryAttribute.Pointer(owner, message(WM_LBUTTONUP, x, y, false)); });
					}
					nat = nat && natural(base + ".leave", [&] { (void)owner.geometryAttribute.ResetPointerFeedback(); });
				}
				nat = nat && setup([&] { owner.barState.geometryAttribute = false; });
				// 绘制属性：悬停握手、色块按压、取色器开合与深浅切换。
				nat = nat && setup([&]
					{
						(void)ChangeStateModeToPen(); owner.barState.drawAttribute = true; owner.barButtonSet.StateUpdate();
					});
				auto drawHover = [&](BarIndependentHoverTarget target, BarUISetShapeEnum key, const std::string& name) -> bool
					{
						const auto shape = owner.shapeMap[key];
						if (!shape || !shape->fill) return true;
						auto& request = owner.independentHoverRequests[static_cast<size_t>(target)];
						return natural(name + ".hover", [&] { request.Enter(); })
							&& natural(name + ".leave", [&] { request.Leave(HoverLeave::Fade); });
					};
				nat = nat && drawHover(BarIndependentHoverTarget::DrawAttributeHighlight, BarUISetShapeEnum::DrawAttributeBar_Highlight1, "n.draw.highlighter");
				// 激光按钮独立绘制，须单独登记（Codex 终审 #1）。
				nat = nat && drawHover(BarIndependentHoverTarget::DrawAttributeLaser, BarUISetShapeEnum::DrawAttributeBar_Laser, "n.draw.laser");
				nat = nat && drawHover(BarIndependentHoverTarget::DrawAttributeColorPickerEntry, BarUISetShapeEnum::DrawAttributeBar_ColorSelect12Feedback, "n.draw.picker-entry");
				// 粗细区悬停：动画关闭时悬停淡入/淡出仍按真实时长推进，放宽帧数推进到稳定后再与整幅参考逐字节比较；
				// 选中档的悬停会被渲染端清除，这里只测未选中的中、粗两档与三角按钮。
				auto thicknessHover = [&](BarIndependentHoverTarget target, BarUISetShapeEnum key, const std::string& name) -> bool
					{
						const auto shape = owner.shapeMap[key];
						if (!shape || !shape->fill) return true;
						auto& request = owner.independentHoverRequests[static_cast<size_t>(target)];
						return natural(name + ".hover", [&] { request.Enter(); }, 400)
							&& natural(name + ".leave", [&] { request.Leave(HoverLeave::Fade); }, 400);
					};
				nat = nat && thicknessHover(BarIndependentHoverTarget::DrawAttributeThicknessMedium, BarUISetShapeEnum::DrawAttributeBar_ThicknessMedium, "n.draw.thickness-medium");
				nat = nat && thicknessHover(BarIndependentHoverTarget::DrawAttributeThicknessCoarse, BarUISetShapeEnum::DrawAttributeBar_ThicknessCoarse, "n.draw.thickness-coarse");
				nat = nat && thicknessHover(BarIndependentHoverTarget::DrawAttributeThicknessAdjust, BarUISetShapeEnum::DrawAttributeBar_ThicknessAdjust, "n.draw.thickness-adjust");
				for (size_t i = 0; i < 3 && i < owner.drawAttributeSwatchFeedback.size(); ++i)
				{
					const auto key = static_cast<BarUISetShapeEnum>(static_cast<int>(BarUISetShapeEnum::DrawAttributeBar_ColorSelect1Feedback) + i);
					const std::string name = "n.draw.swatch" + std::to_string(i + 1);
					nat = nat && drawHover(static_cast<BarIndependentHoverTarget>(
						static_cast<int>(BarIndependentHoverTarget::DrawAttributeColorSelect1) + static_cast<int>(i)), key, name);
					nat = nat && natural(name + ".press", [&] { owner.drawAttributeSwatchFeedback[i].pressScale.SetTar(ButtonPressScale); });
					nat = nat && natural(name + ".release", [&] { owner.drawAttributeSwatchFeedback[i].pressScale.SetTar(1.0); });
				}
				nat = nat && natural("n.draw.picker.open", [&] { owner.barState.drawAttributeBar.colorPickerOpen = true; });
				nat = nat && natural("n.draw.picker.tone", [&] { owner.colorPicker.colorPickerDarkTone = !owner.colorPicker.colorPickerDarkTone; });
				nat = nat && natural("n.draw.picker.close", [&] { owner.barState.drawAttributeBar.colorPickerOpen = false; });
				nat = nat && setup([&] { owner.barState.drawAttribute = false; });
				// 主栏与 More（V6）：主栏按钮悬停/按下/抬起、More 展开后浮层按钮与关闭键按压、收起。
				for (const auto preset : { BarButtonPresetEnum::Select, BarButtonPresetEnum::Recall, BarButtonPresetEnum::Clean })
				{
					auto* button = owner.barButtonSet.preset[static_cast<int>(preset)];
					if (!button) continue;
					const std::string base = "n.main.preset" + std::to_string(static_cast<int>(preset));
					nat = nat && natural(base + ".hover", [&] { button->hoverPressRequest.Enter(); });
					nat = nat && natural(base + ".press", [&] { button->hoverPressRequest.Press(true); });
					nat = nat && natural(base + ".release", [&] { button->hoverPressRequest.Press(false); });
					nat = nat && natural(base + ".leave", [&] { button->hoverPressRequest.Leave(HoverLeave::Fade); });
				}
				// 打开属性面板的主栏按钮（V10 实机：按下瞬间整窗刷新）：按真实 Down 的视觉写入顺序模拟——
				// 结束悬停、置按压态、唤醒渲染；分别在面板关闭与已打开时测，记录整窗原因与刷新面积。
				auto pressMain = [&](BarButtonPresetEnum preset, const std::string& base) -> bool
					{
						// More 按钮不在 preset[] 里，单独取。
						auto* button = preset == BarButtonPresetEnum::More ? owner.barButtonSet.GetMoreButton()
							: owner.barButtonSet.preset[static_cast<int>(preset)];
						if (!button) return true;
						return natural(base + ".hover", [&] { button->hoverPressRequest.Enter(); })
							&& natural(base + ".press", [&] { button->hoverPressRequest.LeaveAndPress(HoverLeave::Immediate, true); })
							&& natural(base + ".release", [&] { button->hoverPressRequest.Press(false); });
					};
				for (const auto preset : { BarButtonPresetEnum::Draw, BarButtonPresetEnum::Eraser, BarButtonPresetEnum::Geometry, BarButtonPresetEnum::More })
					nat = nat && pressMain(preset, "n.main.open" + std::to_string(static_cast<int>(preset)));
				nat = nat && setup([&] { owner.barState.drawAttribute = true; });
				for (const auto preset : { BarButtonPresetEnum::Draw, BarButtonPresetEnum::Eraser, BarButtonPresetEnum::Geometry, BarButtonPresetEnum::More })
					nat = nat && pressMain(preset, "n.main.panel" + std::to_string(static_cast<int>(preset)));
				// 绘制属性窗字号取整目标只取展开态：收起后笔型、粗细显示与档位数字仍以展开字号为名义目标，
				// 不能落到紧凑倍率（否则修正系数会在两端之间追赶，文字与面板不等比）。
				{
					const auto expandedFontTargets = [&](const char* phase) -> bool
						{
							const std::pair<BarUISetWordEnum, double> words[] = {
								{ BarUISetWordEnum::DrawAttributeBar_Brush1, 12.0 },
								{ BarUISetWordEnum::DrawAttributeBar_ThicknessDisplay, 13.0 },
								{ BarUISetWordEnum::DrawAttributeBar_ThicknessFineNumber, 10.0 } };
							bool ok = true;
							for (const auto& [id, expected] : words)
							{
								const auto word = owner.wordMap[id];
								const double actual = word ? static_cast<double>(word->fontTargetSize) : -2.0;
								if (actual != expected)
								{
									report << "FONT-TARGET-COMPACT " << phase << " word=" << static_cast<int>(id) << " target=" << actual << " expected=" << expected << '\n';
									ok = false;
								}
							}
							return ok;
						};
					nat = nat && expandedFontTargets("open");
					nat = nat && setup([&] { owner.barState.drawAttribute = false; });
					nat = nat && expandedFontTargets("closed");
				}
				nat = nat && natural("n.more.expand", [&] { owner.barState.moreExpanded = true; });
				// 生产 PositionContentMore：More 字号取整目标只取展开态，收起请求后各按钮名义目标必须保持展开值，
				// 不能跟随进度目标落到紧凑倍率（真实主栏与组件页预览共用该函数）。
				std::vector<std::pair<BarButtonClass*, double>> moreFontTargets;
				{
					const auto more = owner.barButtonSet.GetMoreButtonSnapshot();
					for (const auto* list : { &more.explicitMore, &more.forcedOverflow })
						for (const auto& button : *list)
							if (button && button->name.fontTargetSize >= 0.0)
								moreFontTargets.emplace_back(button.get(), static_cast<double>(button->name.fontTargetSize));
				}
				{
					const auto more = owner.barButtonSet.GetMoreButtonSnapshot();
					BarButtonClass* item = !more.explicitMore.empty() ? more.explicitMore.front().get()
						: (!more.forcedOverflow.empty() ? more.forcedOverflow.front().get() : nullptr);
					if (item)
					{
						nat = nat && natural("n.more.item.hover", [&] { item->hoverPressRequest.Enter(); });
						nat = nat && natural("n.more.item.press", [&] { item->hoverPressRequest.Press(true); });
						nat = nat && natural("n.more.item.release", [&] { item->hoverPressRequest.Press(false); });
						nat = nat && natural("n.more.item.leave", [&] { item->hoverPressRequest.Leave(HoverLeave::Fade); });
					}
				}
				nat = nat && natural("n.more.close.press", [&] { owner.barState.moreClosePress = true; });
				nat = nat && natural("n.more.close.release", [&] { owner.barState.moreClosePress = false; });
				nat = nat && natural("n.more.collapse", [&] { owner.barState.moreExpanded = false; });
				if (moreFontTargets.empty()) { report << "FONT-TARGET-MORE no expanded More labels sampled\n"; nat = false; }
				for (const auto& [button, expected] : moreFontTargets)
					if (static_cast<double>(button->name.fontTargetSize) != expected)
					{
						report << "FONT-TARGET-MORE collapsed target=" << static_cast<double>(button->name.fontTargetSize) << " expected=" << expected << '\n';
						nat = false;
					}
				// 开动画按压（V10 实机：按下瞬间整窗）：按钮标签的字号修正随按压目标播放，
				// 修正值已入登记表采样，只唤醒不整窗；跑到稳定后仍与整幅参考逐字节比较。
				UiAnimationEnabled = true;
				for (const auto preset : { BarButtonPresetEnum::Draw, BarButtonPresetEnum::Select })
				{
					auto* button = owner.barButtonSet.preset[static_cast<int>(preset)];
					if (!button) continue;
					const std::string base = "n.anim.main" + std::to_string(static_cast<int>(preset));
					nat = nat && natural(base + ".press", [&] { button->hoverPressRequest.LeaveAndPress(HoverLeave::Immediate, true); }, 120);
					nat = nat && natural(base + ".release", [&] { button->hoverPressRequest.Press(false); }, 120);
				}
				// 面板内按钮（实机日志的 geometry.button*）：按真实指针 Down/Up 驱动。
				nat = nat && natural("n.anim.geometry.open", [&]
					{
						(void)ChangeStateModeToShape(); owner.barState.geometryAttribute = true; owner.barButtonSet.StateUpdate();
					}, 240);
				// 按压当前已选中的图形类别与填充方式：短按不换图形、不改面板尺寸，按下与抬起都只应局部重绘。
				// 若按未选中的类别，结果取决于 120 帧的真实耗时是否超过长按环的 200 ms（长按环出现后抬起不算点击）。
				int selectedCategory = -1;
				for (int item = 0; item < GeometryCategoryCount; ++item)
					if (ShapeCategoryCatalog()[item].preset == GetShapeToolSpec(GetStateModeVersionedSnapshot().state).preset) selectedCategory = item;
				if (selectedCategory < 0) { report << "GEOMETRY-CATEGORY no selected category\n"; return false; }
				for (int item : { selectedCategory, GeometryStyleBegin + 1 })
				{
					const std::string base = "n.anim.geometry.item" + std::to_string(item);
					const auto [x, y] = geometryCenter(item);
					nat = nat && natural(base + ".press", [&] { (void)owner.geometryAttribute.Pointer(owner, message(WM_LBUTTONDOWN, x, y, true)); }, 120);
					nat = nat && natural(base + ".release", [&] { (void)owner.geometryAttribute.Pointer(owner, message(WM_LBUTTONUP, x, y, false)); }, 120);
					nat = nat && natural(base + ".leave", [&] { (void)owner.geometryAttribute.ResetPointerFeedback(); }, 120);
				}
				nat = nat && natural("n.anim.geometry.close", [&] { owner.barState.geometryAttribute = false; }, 240);
				auto reorderedDraw = [&]() -> bool
				{
					using Shape = BarUISetShapeEnum;
					auto check = [&](bool ok, const char* what, std::source_location where = std::source_location::current())
					{
						(void)Inkeys::Testing::Record(ok, what, where);
						if (!ok) report << "DRAW-LAYOUT-FAIL " << what << '\n';
						return ok;
					};
					auto advance = [&](int count)
					{
						for (int i = 0; i < count; ++i) if (!renderFrame()) return false;
						return true;
					};
					owner.barButtonSet.InitializeBarLayout();
					const auto defaults = owner.barButtonSet.ReadPanelLayout();
					if (!check(defaults.has_value(), "committed snapshot")) return false;
					auto ordered = *defaults;
					std::reverse(ordered[PanelListId::DrawColors].begin(), ordered[PanelListId::DrawColors].end());
					ordered[PanelListId::DrawPenTypes] = {"Highlighter", "SoftPen", "HardPen", "Brush", "Laser"};
					ordered[PanelListId::DrawThicknessBrush] = {"Adjust", "Coarse", "Fine", "Medium"};
					ordered[PanelListId::DrawThicknessHighlighter] = {"Medium", "Adjust", "Coarse", "Fine"};
					ordered[PanelListId::DrawThicknessLaser] = {"Coarse", "Fine", "Medium"};

					(void)ChangeStateModeToPenTool(PenToolSelectionEnum::HardPen);
					owner.barState.drawAttribute = true;
					owner.barButtonSet.StateUpdate();
					if (!advance(60)) return false;
					// 颜色改行优先后默认外观不变：默认顺序下第 i 个色块仍在原列优先公式的位置（上下成对）。
					{
						const double defaultTop = owner.barState.widgetPosition.primaryBar ? 5.0 : 115.0;
						bool defaultLook = true;
						for (int i = 0; i < 12; ++i)
						{
							const auto& swatch = owner.shapeMap[static_cast<Shape>(static_cast<int>(Shape::DrawAttributeBar_ColorSelect1) + i)];
							defaultLook &= swatch && std::abs(swatch->x.tar - (5.0 + 35.0 * (i / 2))) < .001
								&& std::abs(swatch->y.tar - (defaultTop + 35.0 * (i % 2))) < .001;
						}
						if (!check(defaultLook, "default colors keep the original look")) return false;
					}
					const auto first = owner.shapeMap[Shape::DrawAttributeBar_ColorSelect1];
					if (!check(owner.barButtonSet.ApplyPanelLayout(*defaults, ordered) == BarButtonSetClass::ApplyResult::Applied,
						"apply while open")) return false;
					bool result = advance(1) && check(first->x.val < 180.0 && first->x.tar == 180.0,
						"existing swatch animates toward the new slot") && advance(60);
					UiAnimationEnabled = false;
					const bool below = owner.barState.widgetPosition.primaryBar;
					auto slot = [&](Shape key, double x, double y, double width = 30.0, bool hit = true)
					{
						const auto& shape = owner.shapeMap[key];
						return shape && std::abs(shape->x.val - x) < .001 && std::abs(shape->y.val - y) < .001
							&& std::abs(shape->w.val - width) < .001 && std::abs(shape->h.val - 30.0) < .001
							&& (!hit || owner.HitTestPresentedShape(*shape,
								shape->inhX + width / 2.0, shape->inhY + 15.0));
					};
					auto click = [&](Shape key)
					{
						const auto& shape = owner.shapeMap[key];
						const double zoom = owner.BottomDockPresentedSnapshot().zoom;
						return owner.ReplayDrawAttributeClickForTest(
							static_cast<short>(std::lround((shape->inhX + shape->w.val / 2.0) * zoom)),
							static_cast<short>(std::lround((shape->inhY + shape->h.val / 2.0) * zoom)));
					};
					// 行优先：第 k 槽在第 k / 6 行、第 k % 6 列；按身份表找到占该槽的色块。
					const auto& colorOrder = ordered[PanelListId::DrawColors];
					const auto& colorKeys = DrawColorKeys();
					for (int k = 0; k < 12; ++k)
					{
						const auto identity = std::find(colorKeys.begin(), colorKeys.end(), colorOrder[k]) - colorKeys.begin();
						const auto key = static_cast<Shape>(static_cast<int>(Shape::DrawAttributeBar_ColorSelect1) + static_cast<int>(identity));
						result &= check(slot(key, 5.0 + 35.0 * (k % 6), (below ? 5.0 : 115.0) + 35.0 * (k / 6)),
							"color slot and presented ID");
					}
					const Shape penTypes[] = {Shape::DrawAttributeBar_Highlight1, Shape::DrawAttributeBar_SoftPen,
						Shape::DrawAttributeBar_Brush1, Shape::DrawAttributeBar_Brush2, Shape::DrawAttributeBar_Laser};
					for (int k = 0; k < 5; ++k)
						result &= check(slot(penTypes[k], 250.0, 5.0 + 35.0 * k, 115.0, k != 3), "pen type slot");
					const auto& extension = owner.shapeMap[Shape::DrawAttributeBar_PenTypeExtensionHit];
					result &= check(std::abs(extension->inhY - owner.shapeMap[penTypes[2]]->inhY) < .001,
						"extension follows the selected hard pen");
					const double thicknessY = below ? 81.0 : 74.0;
					auto thickness = [&](double start, std::initializer_list<Shape> keys)
					{
						bool ok = true;
						for (const auto key : keys) { ok &= slot(key, start, thicknessY); start += 35.0; }
						return ok;
					};
					const auto adjust = Shape::DrawAttributeBar_ThicknessAdjust;
					const auto fine = Shape::DrawAttributeBar_ThicknessFine;
					const auto medium = Shape::DrawAttributeBar_ThicknessMedium;
					const auto coarse = Shape::DrawAttributeBar_ThicknessCoarse;
					auto triangle = owner.svgMap[BarUISetSvgEnum::DrawAttributeBar_ThicknessAdjust];
					const auto& adjustShape = owner.shapeMap[adjust];
					result &= check(thickness(110, {adjust, coarse, fine, medium}), "brush thickness slots");
					result &= check(triangle->pct.val > .99
						&& std::abs(triangle->inhX + triangle->w.val / 2.0 - adjustShape->inhX - 15.0) < .001
						&& std::abs(triangle->inhY + triangle->h.val / 2.0 - adjustShape->inhY - 15.0) < .001,
						"triangle is centered in the reordered Adjust button");
					result &= check(click(Shape::DrawAttributeBar_ColorSelect1)
						&& (GetPenColor() & 0x00FFFFFF) == (static_cast<COLORREF>(first->fill->tar) & 0x00FFFFFF),
						"reordered swatch click applies its own color");
					result &= check(click(Shape::DrawAttributeBar_ColorSelect12)
						&& owner.barState.drawAttributeBar.colorPickerOpen, "reordered custom swatch opens the picker");
					owner.barState.drawAttributeBar.colorPickerOpen = false;
					result &= check(advance(4) && click(adjust)
						&& owner.barState.drawAttributeBar.thicknessSliderPinned
						&& owner.barState.drawAttributeBar.thicknessViewMode == ThicknessViewMode::Slider,
						"reordered Adjust click pins and opens the slider");
					result &= check(click(penTypes[0]) && GetStateModeSnapshot().Pen.ModeSelect == PenModeSelectEnum::IdtPenHighlighter1
						&& advance(8) && thickness(110, {medium, adjust, coarse, fine}), "reordered highlighter click selects its thickness list");
					result &= check(click(penTypes[4]) && GetStateModeSnapshot().laserActive && advance(8)
						&& thickness(145, {coarse, fine, medium}) && triangle->pct.val <= .000001,
						"reordered laser click uses three right-shifted slots");
					result &= check(click(medium) && IsBarThicknessPresetSelected(
						GetStateModeSnapshot().Pen.ModeSelect, 1, owner.barStyle.dpiZoom),
						"laser click at the former Adjust slot selects Medium");
					result &= check(owner.barButtonSet.ApplyPanelLayout(ordered, *defaults) == BarButtonSetClass::ApplyResult::Applied,
						"restore default draw order");
					return result;
				};
				nat = nat && reorderedDraw();
				// —— hover.equivalence（B3）：同一次运行比较旧交互反馈队列与生产请求入口的逐帧输出。
				// O：测试内模拟旧队列——按 (身份,槽) 合并、只留最后一条，在帧前按入队顺序执行，闭包体与旧代码逐字相同；
				// N：生产请求入口（交互侧只写请求，RenderFrame 顶部对账）。两遍起点像素相同，逐帧比较读回字节与 presentDirty。
				auto hoverEquivalence = [&](bool animation, const char* pass, bool reload) -> bool
					{
						struct OldQueue
						{
							struct Item { const void* identity; unsigned slot; std::function<void()> apply; };
							std::vector<Item> items;
							void Put(const void* identity, unsigned slot, std::function<void()> apply)
							{
								for (auto& item : items)
									if (item.identity == identity && item.slot == slot) { item.apply = std::move(apply); return; }
								items.push_back({ identity, slot, std::move(apply) });
							}
							void Drain()
							{
								auto pending = std::move(items);
								items.clear();
								for (auto& item : pending) item.apply();
							}
						};
						struct Op { std::function<void(OldQueue&)> old; std::function<void()> request; };
						struct Step { std::string name; std::vector<Op> ops; int frames; };
						// 旧 Stop 参数：Fade=(false,false)、Immediate=(true,false)、PressContinue=(true,true)。
						const auto immediateOf = [](HoverLeave mode) { return mode != HoverLeave::Fade; };
						const auto preserveOf = [](HoverLeave mode) { return mode == HoverLeave::PressContinue; };
						// 主栏按钮：旧 StartMainBarButtonHover/StopMainBarButtonHover/SetButtonPressed 闭包体（身份 = 按钮，槽 0/1）。
						const auto enter = [](BarButtonClass* b) -> Op
							{
								return { [b](OldQueue& q) { q.Put(b, 0, [b] { (void)StartButtonHoverVisual(*b); }); },
									[b] { b->hoverPressRequest.Enter(); } };
							};
						const auto leave = [&](BarButtonClass* b, HoverLeave mode) -> Op
							{
								const bool immediate = immediateOf(mode), preserve = preserveOf(mode);
								return { [=](OldQueue& q) { q.Put(b, 0, [=] { (void)StopButtonHoverVisual(*b, immediate, preserve); }); },
									[=] { b->hoverPressRequest.Leave(mode); } };
							};
						const auto press = [](BarButtonClass* b, bool pressed) -> Op
							{
								return { [=](OldQueue& q) { q.Put(b, 1, [=] { SetButtonPressedVisual(*b, pressed); }); },
									[=] { b->hoverPressRequest.Press(pressed); } };
							};
						// 旧按下续接：SetButtonPressed(true) 后 StopMainBarButtonHover(立即, 保留视觉)；新入口一次写入。
						const auto pressContinue = [](BarButtonClass* b) -> Op
							{
								return { [b](OldQueue& q)
									{
										q.Put(b, 1, [b] { SetButtonPressedVisual(*b, true); });
										q.Put(b, 0, [b] { (void)StopButtonHoverVisual(*b, true, true); });
									},
									[b] { b->hoverPressRequest.LeaveAndPress(HoverLeave::PressContinue, true); } };
							};
						// 独立目标：旧 StartHover/StopHover 闭包体（身份 = pct，槽 0）。
						const auto targetEnter = [&](BarIndependentHoverTarget t) -> Op
							{
								return { [&owner, t](OldQueue& q)
									{
										const auto p = owner.IndependentHoverVisual(t);
										q.Put(p.pct, 0, [p] { (void)StartButtonHoverVisual(p.pct, p.fill, p.stage); });
									},
									[&owner, t] { owner.independentHoverRequests[static_cast<size_t>(t)].Enter(); } };
							};
						const auto targetLeave = [&](BarIndependentHoverTarget t, HoverLeave mode) -> Op
							{
								const bool immediate = immediateOf(mode), preserve = preserveOf(mode);
								return { [&owner, t, immediate, preserve](OldQueue& q)
									{
										const auto p = owner.IndependentHoverVisual(t);
										q.Put(p.pct, 0, [p, immediate, preserve] { (void)StopButtonHoverVisual(p.pct, p.fill, p.stage, immediate, preserve); });
									},
									[&owner, t, mode] { owner.independentHoverRequests[static_cast<size_t>(t)].Leave(mode); } };
							};
						// 两条路径相同的状态变化（开合面板、改布局）。
						const auto state = [](std::function<void()> action) -> Op
							{
								return { [action](OldQueue&) { action(); }, action };
							};
						// 取色器内部通道：O 为旧 SetHover 闭包体（交互线程即时执行、不经队列：同目标早退、Start 新、Stop(淡出) 旧），
						// N 为生产 SetHover（只写部位+序号请求，帧首对账）。
						auto oldPickerPart = std::make_shared<ColorPickerPart>(ColorPickerPart::Outside);
						const auto pickerHover = [&owner, oldPickerPart](ColorPickerPart part) -> Op
							{
								return { [&owner, oldPickerPart, part](OldQueue&)
									{
										if (part == *oldPickerPart) return;
										for (const auto key : { ColorPickerPart::Tone, ColorPickerPart::Close })
											if (key == part) (void)Inkeys::UI::UI3::StartButtonHoverVisual(owner.colorPicker.Button(key));
											else if (key == *oldPickerPart) (void)Inkeys::UI::UI3::StopButtonHoverVisual(owner.colorPicker.Button(key), false);
										*oldPickerPart = part;
									},
									[&owner, part] { owner.colorPicker.SetHover(part); } };
							};
						// 布局中只有一个实例的组件经真实布局重载路径隐藏/重显（ApplyBarLayout → 帧首对账 → ConsumeLayoutReload，重显帧先对账后重载）。
						// 扩展组件是多份项（默认都在 More）：放到 B1 后各组只有一份，隐藏/重显时 LoadLayoutLocked 复用同一实例对象。
						// 用两个同尺寸组件 A/B 互换显隐，重载不改变主栏宽度（宽度变化的重载会留下与历史有关的亚像素状态，
						// 实测使两遍起点或后续步骤相差 1 个色阶/1 像素）。两遍起点前先切到 passLayout（A 隐、B 显），调用结束恢复原布局。
						auto layoutApplyFailures = std::make_shared<unsigned>(0);
						const auto applyLayout = [&owner, layoutApplyFailures](BarLayoutModel next) -> Op
							{
								const auto apply = [&owner, layoutApplyFailures, next]
									{
										const auto current = owner.barButtonSet.ReadBarLayout();
										if (!current || owner.barButtonSet.ApplyBarLayout(*current, next) != BarButtonSetClass::ApplyResult::Applied)
											++*layoutApplyFailures;
									};
								return { [apply](OldQueue&) { apply(); }, apply };
							};
						std::string extensionId;
						std::vector<std::string> extensionIds;
						const auto baseLayout = owner.barButtonSet.ReadBarLayout();
						std::optional<BarLayoutModel> passLayout, showLayout;
						if (baseLayout && !(*baseLayout)[Segment::A1].empty())
						{
							const auto catalog = owner.barButtonSet.GetLayoutCatalog();
							const auto inMainBar = [&](const std::string& id)
								{
									for (const auto& entry : (*baseLayout)[Segment::B1]) if (entry.Id == id) return true;
									return false;
								};
							for (const auto& registration : owner.barButtonSet.GetExtensionRegistrations())
							{
								const auto descriptor = catalog.find(registration.id);
								// 只取多份项组件（Setting 等单例强制可见，不能隐藏；用户分割线没有悬停）；两者尺寸相同。
								if (!registration.button || !registration.allowMultiple || registration.button->preset == BarButtonPresetEnum::Divider
									|| registration.kind != BarButtonRegistrationKindEnum::EntityButton
									|| descriptor == catalog.end() || descriptor->second.zone != Segment::B1 || inMainBar(registration.id)) continue;
								if (!extensionIds.empty() && catalog.at(extensionIds.front()).size != descriptor->second.size) continue;
								extensionIds.push_back(registration.id);
								if (extensionIds.size() == 2) break;
							}
							if (extensionIds.size() == 2)
							{
								extensionId = extensionIds[0];
								const auto make = [&](bool showA)
									{
										auto model = *baseLayout;
										auto& b1 = model[Segment::B1];
										for (size_t i = 0; i < 2; ++i)
										{
											std::erase_if(model[Segment::More], [&](const auto& e) { return e.Id == extensionIds[i]; });
											auto entry = (*baseLayout)[Segment::A1].front(); // 复制现有条目只为取类型；Id/可见性改写，尺寸由提交归一
											entry.Id = extensionIds[i];
											entry.Visible = (i == 0) == showA;
											b1.insert(b1.begin() + static_cast<std::ptrdiff_t>(i), entry);
										}
										return model;
									};
								passLayout = make(false);
								showLayout = make(true);
							}
						}
						if (extensionId.empty())
						{
							report << "HOVER-EQ " << pass << " no extension component pair available layout=" << baseLayout.has_value()
								<< " b1=" << (baseLayout ? (*baseLayout)[Segment::B1].size() : 0)
								<< " registrations=" << owner.barButtonSet.GetExtensionRegistrations().size() << '\n';
							return false;
						}
						auto extension = std::make_shared<std::shared_ptr<BarButtonClass>>();
						const auto resolveExtension = [&owner, extension, extensionId]
							{
								extension->reset();
								for (const auto& button : owner.barButtonSet.buttonList.Snapshot())
									if (button && button->id == extensionId) { *extension = button; break; }
							};
						// 操作作用于本遍取得的实例（两遍的实例对象不同）。
						const auto onExtension = [extension](std::function<Op(BarButtonClass*)> make) -> Op
							{
								return { [extension, make](OldQueue& q) { if (*extension) make(extension->get()).old(q); },
									[extension, make] { if (*extension) make(extension->get()).request(); } };
							};
						auto* select = owner.barButtonSet.preset[static_cast<int>(BarButtonPresetEnum::Select)];
						if (!select) { report << "HOVER-EQ " << pass << " missing Select preset\n"; return false; }
						auto removed = std::make_shared<std::vector<std::shared_ptr<BarButtonClass>>>();
						using T = BarIndependentHoverTarget;
						std::vector<Step> script{
							{ "main.enter", { enter(select) }, 24 },
							{ "main.leave", { leave(select, HoverLeave::Fade) }, 30 },
							{ "main.enter2", { enter(select) }, 20 },
							{ "main.press-continue", { pressContinue(select) }, 20 },
							{ "main.release", { press(select, false) }, 30 },
							{ "main.enter3", { enter(select) }, 20 },
							{ "main.leave-enter-same-frame", { leave(select, HoverLeave::Fade), enter(select) }, 20 },
							{ "main.fade", { leave(select, HoverLeave::Fade) }, 3 },
							{ "main.immediate-after-fade", { leave(select, HoverLeave::Immediate) }, 20 },
							{ "main.enter4", { enter(select) }, 20 },
							// 当前悬停按钮被移出布局后收到立即离开（旧路径仍作用于该对象），稍后加回。
							{ "main.remove-and-leave", { state([&owner, removed, select]
								{
									*removed = owner.barButtonSet.buttonList.Snapshot();
									auto next = *removed;
									std::erase_if(next, [select](const auto& b) { return b.get() == select; });
									owner.barButtonSet.buttonList.Replace(std::move(next));
								}), leave(select, HoverLeave::Immediate) }, 12 },
							{ "main.readd", { state([&owner, removed] { owner.barButtonSet.buttonList.Replace(*removed); }) }, 60 },
							{ "draw.open", { state([&owner]
								{
									(void)ChangeStateModeToPen(); owner.barState.drawAttribute = true; owner.barButtonSet.StateUpdate();
								}) }, 90 },
						};
						for (const auto target : { T::DrawAttributeColorSelect1, T::DrawAttributeSoftPen, T::DrawAttributeThicknessMedium,
							T::DrawAttributeThicknessAdjust, T::DrawAttributeColorPickerEntry })
						{
							const std::string base = "target" + std::to_string(static_cast<int>(target));
							script.push_back({ base + ".enter", { targetEnter(target) }, 20 });
							script.push_back({ base + ".leave", { targetLeave(target, HoverLeave::Fade) }, 30 });
						}
						script.push_back({ "swatch1.enter", { targetEnter(T::DrawAttributeColorSelect1) }, 20 });
						script.push_back({ "swatch1.leave-enter-same-frame",
							{ targetLeave(T::DrawAttributeColorSelect1, HoverLeave::Fade), targetEnter(T::DrawAttributeColorSelect1) }, 20 });
						script.push_back({ "swatch1.fade", { targetLeave(T::DrawAttributeColorSelect1, HoverLeave::Fade) }, 3 });
						script.push_back({ "swatch1.immediate-after-fade", { targetLeave(T::DrawAttributeColorSelect1, HoverLeave::Immediate) }, 20 });
						script.push_back({ "softpen.enter", { targetEnter(T::DrawAttributeSoftPen) }, 20 });
						script.push_back({ "softpen.press-continue", { targetLeave(T::DrawAttributeSoftPen, HoverLeave::PressContinue) }, 30 });
						script.push_back({ "picker.open", { state([&owner] { owner.barState.drawAttributeBar.colorPickerOpen = true; }) }, 60 });
						// 取色器内部通道：色调 → 关闭 → 外部，再验证同帧离开又回到色调（序号重放进入）。
						script.push_back({ "picker.internal.tone", { pickerHover(ColorPickerPart::Tone) }, 20 });
						script.push_back({ "picker.internal.close", { pickerHover(ColorPickerPart::Close) }, 20 });
						script.push_back({ "picker.internal.outside", { pickerHover(ColorPickerPart::Outside) }, 30 });
						script.push_back({ "picker.internal.tone2", { pickerHover(ColorPickerPart::Tone) }, 20 });
						script.push_back({ "picker.internal.leave-return-same-frame",
							{ pickerHover(ColorPickerPart::Outside), pickerHover(ColorPickerPart::Tone) }, 20 });
						script.push_back({ "picker.internal.outside2", { pickerHover(ColorPickerPart::Outside) }, 30 });
						script.push_back({ "picker.tone.enter", { targetEnter(T::DrawAttributeColorPickerTone) }, 20 });
						script.push_back({ "picker.tone.leave", { targetLeave(T::DrawAttributeColorPickerTone, HoverLeave::Fade) }, 30 });
						script.push_back({ "picker.close", { state([&owner] { owner.barState.drawAttributeBar.colorPickerOpen = false; }) }, 60 });
						script.push_back({ "draw.close", { state([&owner] { owner.barState.drawAttribute = false; }) }, 90 });
						script.push_back({ "more.expand", { state([&owner] { owner.barState.moreExpanded = true; }) }, 60 });
						script.push_back({ "more.close.enter", { targetEnter(T::MoreClose) }, 20 });
						script.push_back({ "more.close.leave", { targetLeave(T::MoreClose, HoverLeave::Fade) }, 30 });
						script.push_back({ "more.collapse", { state([&owner] { owner.barState.moreExpanded = false; }) }, 60 });
						// 按住布局中只有一个实例的组件 → 布局重载隐藏 → 松开 → 重新显示：重显首帧不得沿用旧按下（见 ext.reshow 首帧断言）。
						// A/B 互换显隐，主栏宽度不变。布局重载会留下与历史有关的亚像素/损伤登记差异（实测与悬停无关），
						// 所以单独成一组 O/N（reload=true）：两遍前各从原布局重载到 passLayout，脚本只含本序列，最后回到 passLayout。
						if (reload)
						{
							script.clear();
							script.push_back({ "ext.show", { applyLayout(*showLayout) }, 60 });
							script.push_back({ "ext.enter", { state(resolveExtension), onExtension([&](BarButtonClass* b) { return enter(b); }) }, 20 });
							script.push_back({ "ext.press-continue", { onExtension([&](BarButtonClass* b) { return pressContinue(b); }) }, 20 });
							script.push_back({ "ext.hide", { applyLayout(*passLayout) }, 30 });
							script.push_back({ "ext.release", { onExtension([&](BarButtonClass* b) { return press(b, false); }) }, 20 });
							script.push_back({ "ext.reshow", { applyLayout(*showLayout) }, 60 });
							script.push_back({ "ext.restore", { applyLayout(*passLayout) }, 60 });
						}
						script.push_back({ "settle", {}, 120 });
						// 夹具帧时钟为 frame/60 s 截断到 100ns，时间期限（毫秒级）落在哪一帧按 3 帧循环；两遍起点相差的帧数
						// （本遍脚本帧 + 起点准备的自然帧 + settle 的 8 个强制帧）不是 3 的倍数时，同一期限会在两遍错开一帧
						// （实测：把取色器步骤换成等长空步骤也出现同样的损伤登记差异）。补齐末步帧数使两遍相位一致。
						{
							int total = 0;
							for (const auto& step : script) total += step.frames;
							const int between = (reload ? 900 : 300) + 8;
							script.back().frames += (60 - (total + between) % 60) % 60;
						}

						// O 遍只存相对上一呈现帧变化的行（整幅首帧或尺寸变化时存整幅），N 遍边重放边比较。
						struct Record
						{
							bool presented = false;
							SIZE size{};
							RECT dirty{};
							std::vector<BYTE> full;
							std::vector<std::pair<LONG, std::vector<BYTE>>> rows;
							size_t step = 0;
						};
						const auto settle = [&](Capture& start) -> bool
							{
								for (int i = 0; i < 8; ++i) if (!renderFrame()) return false;
								start = current;
								return true;
							};
						// 每遍（O=0、N=1）：扩展组件在 ext.enter 首帧确实可见于主栏；ext.reshow 首帧（先对账、后重载）没有按下视觉。
						std::array<unsigned, 2> extensionHidden{}, reshowPressed{};
						const auto play = [&](bool old, const std::function<void(size_t, bool)>& onFrame) -> bool
							{
								OldQueue queue;
								for (size_t s = 0; s < script.size(); ++s)
								{
									for (auto& op : script[s].ops) old ? op.old(queue) : op.request();
									for (int i = 0; i < script[s].frames; ++i)
									{
										if (old) queue.Drain(); // 旧时序：控制任务在本批 RenderFrame 之前执行
										onFrame(s, naturalFrameRef());
										if (i != 0) continue;
										if (script[s].name == "ext.enter")
										{
											const auto list = owner.barButtonSet.buttonList.Snapshot();
											if (!*extension || !(*extension)->IsVisible() || std::find(list.begin(), list.end(), *extension) == list.end())
												++extensionHidden[old ? 0 : 1];
										}
										// 重显帧复用的必须是同一实例对象（否则不是本用例要测的复用路径）。
										if (script[s].name == "ext.reshow")
										{
											const auto list = owner.barButtonSet.buttonList.Snapshot();
											if (!*extension || std::find(list.begin(), list.end(), *extension) == list.end()
												|| (*extension)->state->emph == WidgetEmphasize::Pressed)
												++reshowPressed[old ? 0 : 1];
										}
									}
								}
								return true;
							};
						const bool savedAnimationEq = UiAnimationEnabled;
						const bool savedEdge = BarUiEdgeLightingEnabled, savedDynamic = BarUiDynamicEdgeLightingEnabled;
						UiAnimationEnabled = animation;
						BarUiEdgeLightingEnabled = false;
						BarUiDynamicEdgeLightingEnabled = false;
						bool result = true;
						Capture startOld, startNew;
						std::vector<Record> records;
						std::vector<BYTE> base;
						SIZE baseSize{};
						// 起点：S0 = 主栏、无面板、无 More；动画/光照切换后整帧静置。
						owner.barState.drawAttribute = false; owner.barState.moreExpanded = false;
						owner.barState.drawAttributeBar.colorPickerOpen = false;
						owner.colorPicker.SetHover(ColorPickerPart::Outside); // 取色器内部请求起点为外部，两遍的 SetHover 序列从同一状态开始
						(void)ChangeStateModeToPen(); owner.barButtonSet.StateUpdate();
						// 起点准备（两遍相同）：重载组在关动画下重载到 passLayout（A 隐、B 显）——开动画时改变宽度的重载会留下与历史有关的
						// 亚像素位置残差；取色器两键的悬停视觉立即归零——上一遍淡出可能留下 1e-9 级残差，实测会改变后续一帧的损伤登记。
						// 两者都只是夹具状态，与悬停/按压路径无关。
						const auto prepare = [&](bool fromBase)
							{
								if (reload)
								{
									const bool savedAnimationPrep = UiAnimationEnabled;
									UiAnimationEnabled = false;
									if (fromBase)
									{
										applyLayout(*baseLayout).request();
										for (int i = 0; i < 300; ++i) (void)naturalFrameRef();
									}
									applyLayout(*passLayout).request();
									for (int i = 0; i < 300; ++i) (void)naturalFrameRef();
									UiAnimationEnabled = savedAnimationPrep;
								}
								for (const auto key : { ColorPickerPart::Tone, ColorPickerPart::Close })
									(void)Inkeys::UI::UI3::StopButtonHoverVisual(owner.colorPicker.Button(key), true, false);
								// 实测：前序场景遗留的窗口尺寸收回在强制整帧下不发生、要到自然帧才完成，故先跑 300 个自然帧静置，两遍起点一致。
								for (int i = 0; i < 300; ++i) (void)naturalFrameRef();
							};
						// 预跑：O 遍之前先按 N 方式完整跑一遍同一脚本（不记录、不计数），使 O 遍与 N 遍的起点都紧跟“同一脚本跑完一遍”。
						// 否则脚本自身留下的动画残差（如面板开合、按钮淡出的 1e-9 级终值）只出现在 N 遍起点，实测会改变某一帧的损伤登记。
						prepare(false);
						(void)play(false, [](size_t, bool) {});
						extensionHidden = {}; reshowPressed = {};
						prepare(true);
						result = result && settle(startOld) && play(true, [&](size_t s, bool presented)
							{
								Record record{ presented };
								record.step = s;
								if (presented)
								{
									record.size = current.size; record.dirty = shadow.presentDirty;
									const size_t pitch = static_cast<size_t>(current.size.cx) * 4;
									if (base.empty() || baseSize.cx != current.size.cx || baseSize.cy != current.size.cy || base.size() != current.bytes.size())
										record.full = current.bytes;
									else
										for (LONG y = 0; y < current.size.cy; ++y)
											if (std::memcmp(base.data() + y * pitch, current.bytes.data() + y * pitch, pitch) != 0)
												record.rows.emplace_back(y, std::vector<BYTE>(current.bytes.begin() + y * pitch, current.bytes.begin() + (y + 1) * pitch));
									base = current.bytes; baseSize = current.size;
								}
								records.push_back(std::move(record));
							});
						prepare(true);
						result = result && settle(startNew);
						if (result && (startOld.size.cx != startNew.size.cx || startOld.size.cy != startNew.size.cy || startOld.bytes != startNew.bytes))
						{
							report << "HOVER-EQ " << pass << " start pixels differ diff=" << Text(DifferenceBounds(startOld, startNew)) << '\n';
							SaveCapturePng(startOld.size, startOld.bytes, directory / (std::string("hover-eq-") + pass + "-start-O.png"));
							SaveCapturePng(startNew.size, startNew.bytes, directory / (std::string("hover-eq-") + pass + "-start-N.png"));
							++hoverEqDiffs;
						}
						size_t index = 0;
						unsigned passDiffs = 0, passPresented = 0;
						Capture replay;
						result = result && play(false, [&](size_t s, bool presented)
							{
								if (index >= records.size()) { ++passDiffs; ++index; return; }
								const Record& record = records[index];
								if (record.presented)
								{
									++passPresented;
									if (!record.full.empty()) { replay.size = record.size; replay.bytes = record.full; }
									else
									{
										const size_t pitch = static_cast<size_t>(replay.size.cx) * 4;
										for (const auto& [y, row] : record.rows) std::memcpy(replay.bytes.data() + y * pitch, row.data(), pitch);
									}
								}
								bool same = record.presented == presented && record.step == s;
								if (same && presented)
									same = replay.size.cx == current.size.cx && replay.size.cy == current.size.cy && replay.bytes == current.bytes
										&& EqualRect(&record.dirty, &shadow.presentDirty);
								if (!same)
								{
									++passDiffs;
									report << "HOVER-EQ-DIFF " << pass << " frame=" << index << " step=" << script[s].name
										<< " presentedO=" << record.presented << " presentedN=" << presented;
									if (record.presented && presented)
									{
										report << " dirtyO=" << Text(record.dirty) << " dirtyN=" << Text(shadow.presentDirty);
										if (replay.size.cx == current.size.cx && replay.size.cy == current.size.cy && replay.bytes.size() == current.bytes.size())
											report << " diff=" << Text(DifferenceBounds(replay, current));
									}
									report << '\n';
									if (passDiffs <= 4 && record.presented && presented)
									{
										const std::string stem = std::string("hover-eq-") + pass + "-" + std::to_string(index);
										SaveCapturePng(replay.size, replay.bytes, directory / (stem + "-O.png"));
										SaveCapturePng(current.size, current.bytes, directory / (stem + "-N.png"));
									}
								}
								++index;
							});
						if (result && index != records.size()) { report << "HOVER-EQ " << pass << " frame count differs\n"; ++passDiffs; }
						// 恢复原布局（下一次调用从原布局重新取起点）。
						if (reload)
						{
							applyLayout(*baseLayout).request();
							for (int i = 0; i < 300; ++i) (void)naturalFrameRef();
						}
						report << "HOVER-EQ " << pass << " extension=" << extensionId << " layoutApplyFailures=" << *layoutApplyFailures
							<< " extensionHidden=" << extensionHidden[0] << "/" << extensionHidden[1]
							<< " reshowPressed=" << reshowPressed[0] << "/" << reshowPressed[1] << '\n';
						if (*layoutApplyFailures || extensionHidden[0] || extensionHidden[1] || reshowPressed[0] || reshowPressed[1]) ++passDiffs;
						report << "HOVER-EQ " << pass << " frames=" << records.size() << " presented=" << passPresented << " diffs=" << passDiffs << '\n';
						hoverEqFrames += static_cast<unsigned>(records.size());
						hoverEqPresented += passPresented;
						hoverEqDiffs += passDiffs;
						if (result) ++hoverEqPasses;
						UiAnimationEnabled = savedAnimationEq;
						BarUiEdgeLightingEnabled = savedEdge;
						BarUiDynamicEdgeLightingEnabled = savedDynamic;
						return result;
					};
				// 动画开、光照关；再跑一遍动画关。布局重载序列单独一组（见 reload 说明）。
				nat = nat && hoverEquivalence(true, "anim-on", false) && hoverEquivalence(false, "anim-off", false)
					&& hoverEquivalence(true, "reload-anim-on", true) && hoverEquivalence(false, "reload-anim-off", true);
				UiAnimationEnabled = savedAnimation;
				return nat;
			};

		const HRESULT hr = RunGoldenMainSceneForHost(true, true, 1.0, host);
		unsigned totalFrames = 0, totalCompared = 0, totalViolations = 0, totalPurity = 0, totalProduction = 0;
		for (const auto& item : steps)
		{
			totalFrames += item.frames; totalCompared += item.compared;
			totalViolations += item.violations; totalPurity += item.purity; totalProduction += item.productionViolations;
			const double ratio = item.presentArea > 0 ? item.shadowArea / item.presentArea : 0.0;
			report << "STEP " << item.name << " frames=" << item.frames << " compared=" << item.compared
				<< " changedFrames=" << item.changedFrames << " violations=" << item.violations << " prodViolations=" << item.productionViolations
				<< " skippedMapping=" << item.skippedMapping << " purity=" << item.purity
				<< " shadow/present=" << ratio << " worst=" << Text(item.worstUncovered)
				<< " unclassified=" << item.fullFrames << " reasons=" << item.fullReasons << " fontRegistry=" << item.fontRegistryFrames << '\n';
		}
		report << "NATURAL-SUMMARY checks=" << naturalChecks << " mismatches=" << naturalMismatches << " missed=" << naturalMissed
			<< " unsettled=" << naturalUnsettled << " transient=" << naturalTransient
			<< " partial=" << naturalPartial << " meanArea=" << (naturalWindowArea > 0 ? naturalDirtyArea / naturalWindowArea : 0.0)
			<< " animFrames=" << naturalAnimFrames << " animUnclassified=" << naturalAnimUnclassified
			<< " animUnsettled=" << naturalAnimUnsettled << '\n';
		report << "HOVER-EQ-SUMMARY passes=" << hoverEqPasses << " frames=" << hoverEqFrames << " presented=" << hoverEqPresented
			<< " diffs=" << hoverEqDiffs << '\n';
		report << "SUMMARY hr=0x" << std::hex << static_cast<unsigned>(hr) << std::dec << " steps=" << steps.size()
			<< " frames=" << totalFrames << " compared=" << totalCompared << " violations=" << totalViolations
			<< " prodViolations=" << totalProduction << " purity=" << totalPurity << " shadowFrames=" << shadowFrames << '\n';
		std::cout << "[AttributeDirty] hr=0x" << std::hex << static_cast<unsigned>(hr) << std::dec << " steps=" << steps.size()
			<< " frames=" << totalFrames << " compared=" << totalCompared << " violations=" << totalViolations
			<< " prodViolations=" << totalProduction << " purity=" << totalPurity << " shadowFrames=" << shadowFrames
			<< " natural=" << naturalChecks << " naturalMismatches=" << naturalMismatches << " naturalMissed=" << naturalMissed
			<< " hoverEqPasses=" << hoverEqPasses << " hoverEqFrames=" << hoverEqFrames << " hoverEqPresented=" << hoverEqPresented
			<< " hoverEqDiffs=" << hoverEqDiffs << std::endl;
		// 失败项写到 stderr：只返回退出码时，运行者无从得知是哪一项。
		const auto verdict = [&](int code, const char* why)
			{
				(void)Inkeys::Testing::Record(false, why);
				std::cerr << "[AttributeDirty] FAIL " << why << "; detail=" << (directory / L"results.log").string() << std::endl;
				return code;
			};
		// V3 影子模式只诊断：基础设施失败（场景未搭起、没有影子帧）才返回非 0。
		if (hr != S_OK || shadowFrames == 0 || (checkAnimated && totalCompared == 0)) return verdict(1, "scene did not start or produced no comparable frame");
		// 自然帧对照是生产路径的硬断言：局部保留画面必须等于整幅重画，变化必须触发呈现。
		if ((checkNatural && naturalChecks == 0) || naturalMismatches != 0 || naturalMissed != 0) return verdict(6, "natural frame differs from full redraw or a change was never presented (NATURAL-MISMATCH / NATURAL-MISSED)");
		// V6 起主栏、More、绘制属性、属性面板全部由生产登记表负责：像素变化必须落在生产脏区（登记表 ∪ 光影）内，
		// 且生产登记表在绘制后重新采样与准备时一致（绘制阶段不得再写入已采样字段）。
		if (totalProduction != 0) return verdict(7, "changed pixels fall outside the production dirty region (PROD-UNCOVERED)");
		if (totalPurity != 0) return verdict(8, "drawing modified fields that were already sampled (IMPURE)");
		// 开动画按压：按钮标签字号修正交给登记表，不得出现未分类整窗帧，且必须在预算内收敛后逐字节对照。
		if ((checkNatural && naturalAnimFrames == 0) || naturalAnimUnclassified != 0 || naturalAnimUnsettled != 0) return verdict(9, "animated press replaced the whole window, presented nothing or never settled (NATURAL-ANIM-FAIL / NATURAL-UNSETTLED)");
		// B3：旧反馈队列与请求对账两条路径（动画开/关各一遍）逐帧读回与呈现脏区必须相同。
		if ((checkNatural && (hoverEqPasses != 4 || hoverEqPresented == 0)) || hoverEqDiffs != 0) return verdict(10, "hover feedback queue and request reconciliation differ");
		return 0;
	}
}

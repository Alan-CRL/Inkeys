module;

#include "../../../IdtMain.h"
#include "../../../../Tests/support/Shard.h"
#include "../../../IdtConfiguration.h"
#include "../../../IdtState.h"
#include "../../Drawing/Draw3/Draw3.ShapeInteraction.h"
#include "../../../IdtI18n.h"
#include "../../../IdtI18nKeys.g.h"
#include "../../../resource.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d2d1_1.h>
#include <memory>
#include <mutex>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <crtdbg.h>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <cstddef>
#include <cstdint>

module Inkeys.UI.Bar;
import :Main;
import Inkeys.Display;
import Inkeys.UI.PageControl;
import Inkeys.UI.RenderPipeline;
import Inkeys.Text.Font;
import Inkeys.UI.UI3.PresentationProbe;
import Inkeys.UI.StartupPlacement;
import Inkeys.UI.Bar.BottomDock;
import Inkeys.UI.Bar.EraserAttributeLayout;
import Inkeys.UI.Bar.EraserAttributeMotion;
import Inkeys.UI.Bar.RecallAttributeMotion;
import Inkeys.UI.Bar.WindowGeometry;
import Inkeys.UI.UI3.Interaction;

using namespace Inkeys::UI::UI3;

namespace Inkeys::UI::Bar
{
#if INKEYS_TESTING
	void SetStatusIndicatorTestTime(const std::chrono::steady_clock::time_point* time);
	bool CheckEarlyStatusIndicatorClose();
	void QueueStatusIndicatorTestAction(std::uint64_t key);
	void ReadStatusIndicatorTestState(std::uint64_t& front, std::uint64_t& selected, std::size_t& docked, bool& fan);
	void ReadBarIndicatorTestFrame(bool& widthChanged, bool& rootMoved, bool& partialRoot);
	void SetBarCapacityTestDiagnostics(Inkeys::UI::RenderPipeline::FrameDiagnostics* sample);
#endif
	const BarUISetClass* ExternalBarGraphForBenchmark(const BarUISetClass&) noexcept;

	namespace
	{
		using Clock = std::chrono::steady_clock;
		namespace Pipeline = Inkeys::UI::RenderPipeline;
		namespace Pages = Inkeys::UI::PageControl;
		constexpr unsigned WarmFrames = 120, ActiveFrames = 600;
		constexpr unsigned TotalFrames = WarmFrames + ActiveFrames;
		constexpr std::array PageClients{ Pipeline::Client::PptBottomLeft,
			Pipeline::Client::PptBottomRight, Pipeline::Client::PptMiddleLeft,
			Pipeline::Client::PptMiddleRight };
		enum class Workload { Main, Ppt, Whiteboard };
		const char* Name(Workload workload)
		{
			return workload == Workload::Main ? "main" :
				workload == Workload::Ppt ? "ppt" : "whiteboard";
		}
		struct MainInputFeedback
		{
			ButtonPointerState pointer;
			std::atomic<std::uint64_t> desired = 0;
			std::atomic<unsigned> received = 0;
			static void Cancel(const SurfaceInputEvent& event, void* context)
			{
				Handle(event,context);
			}
			static void Handle(const SurfaceInputEvent& event, void* context)
			{
				auto& self = *static_cast<MainInputFeedback*>(context);
				const auto kind = event.message == WM_LBUTTONDOWN ? ButtonPointerEvent::Down
					: event.message == WM_LBUTTONUP ? ButtonPointerEvent::Up
					: event.message == WM_MOUSEMOVE ? ButtonPointerEvent::Move
					: event.message == WM_MOUSELEAVE ? ButtonPointerEvent::Leave : ButtonPointerEvent::Cancel;
				const auto result = self.pointer.Update(kind, event.hitButtonId);
				self.desired.store(result.hover | (result.pressed << 32), std::memory_order_release);
				self.received.fetch_add(1, std::memory_order_release);
			}
		};
		struct InputRegistration
		{
			HWND identity = nullptr;
			~InputRegistration()
			{
				if (identity) { UnregisterInteractionSurface(identity); (void)DrainInteractionSurfaceCallbacks(); }
			}
		};
		double Quantile(std::vector<double> values, double fraction)
		{
			if (values.empty()) return 0;
			std::sort(values.begin(), values.end());
			return values[static_cast<size_t>(std::ceil(fraction * values.size())) - 1];
		}
		double Milliseconds(const Pipeline::RawCaptureReport& report, std::int64_t ticks)
		{
			return static_cast<double>(ticks) * 1000.0 * report.clockPeriodNum
				/ report.clockPeriodDen;
		}
		double ComputeMilliseconds(const Pipeline::FrameDiagnostics& frame)
		{
			double result = 0;
			for (const auto stage : { Pipeline::FrameStage::WakeAndSnapshot,
				Pipeline::FrameStage::DisplayTransition, Pipeline::FrameStage::SubmitTargetsAndLayout,
				Pipeline::FrameStage::AdvanceAnimationsAndDeriveLayout,
				Pipeline::FrameStage::PrepareLightingAndDemand, Pipeline::FrameStage::DirtyAndPrepare })
				result += frame.stageMs[static_cast<size_t>(stage)];
			return result;
		}
		// 只读源 HDC，不运行任何 USER32 提交；GetDC/ReleaseDC/EndDraw 仍由生产事务执行。
		BOOL ReceivePresentation(const UPDATELAYEREDWINDOWINFO& info)
		{
			return info.hdcSrc && info.psize && info.psize->cx > 0
				&& info.psize->cy > 0 && info.pptSrc && info.pblend
				&& info.pblend->AlphaFormat == AC_SRC_ALPHA;
		}

		// 显式几何回归才读回源DC；不进入性能模式或产品呈现路径。
		bool SaveTransitionPixels(const std::filesystem::path& path, const UPDATELAYEREDWINDOWINFO& info,
			std::vector<std::uint32_t>* capture = nullptr)
		{
			BITMAPINFO bitmap{};
			bitmap.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
			bitmap.bmiHeader.biWidth = info.psize->cx; bitmap.bmiHeader.biHeight = -info.psize->cy;
			bitmap.bmiHeader.biPlanes = 1; bitmap.bmiHeader.biBitCount = 32;
			void* pixels = nullptr;
			HBITMAP dib = CreateDIBSection(nullptr, &bitmap, DIB_RGB_COLORS, &pixels, nullptr, 0);
			HDC copy = CreateCompatibleDC(nullptr);
			bool saved = false;
			if (dib && copy && pixels)
			{
				const auto previous = SelectObject(copy, dib);
				if (BitBlt(copy, 0, 0, info.psize->cx, info.psize->cy, info.hdcSrc, info.pptSrc->x, info.pptSrc->y, SRCCOPY))
				{
					GdiFlush();
					if (capture)
					{
						const auto* data = static_cast<const std::uint32_t*>(pixels);
						capture->assign(data, data + static_cast<size_t>(info.psize->cx) * info.psize->cy);
						saved = true;
					}
					else
					{
						std::ofstream file(path, std::ios::binary);
						file.write(reinterpret_cast<const char*>(info.psize), sizeof(SIZE));
						file.write(static_cast<const char*>(pixels), static_cast<std::streamsize>(info.psize->cx) * info.psize->cy * 4);
						saved = file.good();
					}
				}
				SelectObject(copy, previous);
			}
			if (copy) DeleteDC(copy);
			if (dib) DeleteObject(dib);
			return saved;
		}
		Pages::OffscreenSnapshot PageSnapshot(Workload workload, unsigned frame)
		{
			Pages::OffscreenSnapshot snapshot;
			snapshot.ppt.layout.session = 1;
			snapshot.ppt.layout.epoch = 1;
			snapshot.ppt.layout.showBottomPair = true;
			snapshot.ppt.layout.showMiddlePair = true;
			snapshot.ppt.targetRevision = frame + 1;
			snapshot.ppt.currentPage = static_cast<int>(frame % 10) + 1;
			snapshot.ppt.totalPage = 100;
			snapshot.ppt.presentationActive = workload == Workload::Ppt;
			snapshot.ppt.presentationVisible = workload == Workload::Ppt;
			auto& whiteboard = snapshot.whiteboard;
			whiteboard.expandedLayoutTarget = whiteboard.active = workload == Workload::Whiteboard;
			whiteboard.currentPage = snapshot.ppt.currentPage;
			whiteboard.totalPage = 100;
			whiteboard.previousEnabled = whiteboard.previousInteractive = whiteboard.currentPage > 1;
			whiteboard.generation = snapshot.ppt.targetRevision;
			const unsigned phase = frame % 120;
			whiteboard.menu = phase < 25 || phase >= 100 ? 0 : phase < 50 ? 1 : 2;
			constexpr std::array<std::uint32_t, 6> colors{
				0x123B32, 0xFFFFFF, 0xF5F1E6, 0xE5E7EB, 0x25282D, 0x172A46 };
			whiteboard.backgroundRgb = colors[frame / 20 % colors.size()];
			whiteboard.pattern = static_cast<int>(frame / 15 % 3);
			return snapshot;
		}
		struct ExternalCommit
		{
			std::int64_t frameTicks, commitTicks;
			std::uint64_t epoch;
		};
		const ExternalCommit* FindExternalCommit(const std::vector<ExternalCommit>& receipts, const Pipeline::RawCallbackSample& row)
		{
			if (row.client != Pipeline::Client::Bar) return nullptr;
			const auto it = std::lower_bound(receipts.begin(),receipts.end(),row.frameTimeTicks,
				[](const ExternalCommit& receipt, auto ticks) { return receipt.frameTicks < ticks; });
			return it != receipts.end() && it->frameTicks == row.frameTimeTicks ? &*it : nullptr;
		}
		void WriteRaw(const std::filesystem::path& prefix, const Pipeline::RawCaptureReport& report,
			const std::vector<ExternalCommit>& receipts)
		{
			std::ofstream metadata(prefix.string() + "-metadata.json");
			metadata << "{\"schemaVersion\":" << report.schemaVersion
				<< ",\"clockPeriodNum\":" << report.clockPeriodNum
				<< ",\"clockPeriodDen\":" << report.clockPeriodDen
				<< ",\"runSerial\":" << report.runSerial
				<< ",\"callbackSeen\":" << report.callbackSeen
				<< ",\"callbackDropped\":" << report.callbackDropped
				<< ",\"batchSeen\":" << report.batchSeen
				<< ",\"batchDropped\":" << report.batchDropped
				<< ",\"backend\":\"WARP\",\"nativeUlw\":false,\"warmFrames\":120,\"activeFrames\":600,\"activity\":\"continuous-standard-press-and-page-content\"}\n";
			std::ofstream batches(prefix.string() + "-batches.csv");
			batches << "batch,frame_ticks,begin_ticks,end_ticks,work,executed,requested,continued,retried,valid\n";
			for (const auto& row : report.batches)
				batches << row.batchSerial << ',' << row.frameTimeTicks << ',' << row.beginTicks
					<< ',' << row.endTicks << ',' << row.work << ',' << row.executed << ','
					<< row.requested << ',' << row.continued << ',' << row.retried << ',' << row.validTime << '\n';
			std::ofstream callbacks(prefix.string() + "-callbacks.csv");
			callbacks << "batch,client,frame_ticks,start_ticks,end_ticks,epoch,result,committed,bar_commit_ticks,compute_ms,draw_ms,getdc_ms,ulw_ms,release_ms,end_ms,target_w,target_h,capacity_w,capacity_h,mask_create,mask_hit,mask_slices,zoom,whiteboard_commit_ticks\n";
			for (const auto& row : report.callbacks)
			{
				const auto& frame = row.frame;
				callbacks << row.batchSerial << ',' << static_cast<unsigned>(row.client) << ','
					<< row.frameTimeTicks << ',' << row.startTicks << ',' << row.endTicks << ','
					<< row.contextEpoch << ',' << static_cast<unsigned>(row.result) << ','
					<< frame.presentCommitted << ',' << frame.barCommitTicks << ',' << ComputeMilliseconds(frame);
				for (const auto stage : { Pipeline::FrameStage::Draw, Pipeline::FrameStage::GetDC,
					Pipeline::FrameStage::ULW, Pipeline::FrameStage::ReleaseDC, Pipeline::FrameStage::EndDraw })
					callbacks << ',' << frame.stageMs[static_cast<size_t>(stage)];
				callbacks << ',' << frame.targetSize.cx << ',' << frame.targetSize.cy << ','
					<< frame.capacitySize.cx << ',' << frame.capacitySize.cy << ','
					<< frame.light.roundedParentCreate << ',' << frame.light.roundedParentHit
					<< ',' << frame.light.slices << ',' << frame.zoom << ',';
				const auto* external = FindExternalCommit(receipts,row);
				callbacks << (external ? external->commitTicks : 0) << '\n';
			}
		}
		Pipeline::FrameResult PaintWhiteboardBenchmarkFrame(BarUISetClass& owner, FrameTarget& externalStorage,
			const Pipeline::FrameContext& context, SIZE size, double scale, std::vector<ExternalCommit>& receipts)
		{
			HostedBarFrame hosted;
			hosted.uiScale = scale;
			const RECT client{0,0,size.cx,size.cy};
			const auto issued = owner.RenderExternalFrame(context, client, std::chrono::milliseconds(16), &hosted);
			if (issued != Pipeline::FrameResult::Continue) return issued;
			IntersectRect(&hosted.bounds, &hosted.bounds, &client);
			const LONG width = hosted.bounds.right - hosted.bounds.left, height = hosted.bounds.bottom - hosted.bounds.top;
			const auto capacity = externalStorage.PixelSize();
			HRESULT hr = width > 0 && height > 0 && hosted.paint
				? externalStorage.Ensure(context.epoch,(std::max)(static_cast<UINT>(width),capacity.width),
					(std::max)(static_cast<UINT>(height),capacity.height)) : E_FAIL;
			if (SUCCEEDED(hr))
			{
				auto* dc = externalStorage.DeviceContext();
				dc->SetTransform(D2D1::IdentityMatrix());
				dc->BeginDraw();
				dc->Clear(D2D1::ColorF(0,0.f));
				{
					Pipeline::FrameStageTimer timer(Pipeline::CurrentFrameDiagnostics(),Pipeline::FrameStage::Draw);
					hr = hosted.paint(dc, context.epoch.generation);
				}
				const HRESULT ended = dc->EndDraw();
				if (SUCCEEDED(hr)) hr = ended;
			}
			auto hits = owner.PendingExternalFrameHits();
			const auto result = owner.CompleteExternalFrame(hr, false);
			if (SUCCEEDED(hr))
			{
				owner.AcceptExternalHits(std::move(hits));
				// 离屏 D2D 受理没有 ULW 事务，独立记录真实完成时刻；原生戳仍由原生路径采集。
				receipts.push_back({context.frameTime.time_since_epoch().count(), Clock::now().time_since_epoch().count(),
					context.epoch.generation});
			}
			if (auto* diag = Pipeline::CurrentFrameDiagnostics())
			{
				diag->zoom = hosted.uiScale;
				diag->epoch = context.epoch.generation;
				const auto target = externalStorage.PixelSize();
				diag->targetSize = {static_cast<LONG>(target.width),static_cast<LONG>(target.height)};
				diag->presentFailed = FAILED(hr);
			}
			return result;
		}

		int MeasureRun(Workload workload, double scale, unsigned run,
			std::ofstream& summary, const std::filesystem::path& directory, bool& presetsInitialized)
		{
			auto board = workload == Workload::Whiteboard
				? std::make_unique<BarUISetClass>(BarInstancePolicy::Whiteboard()) : nullptr;
			auto& owner = board ? *board : DesktopBarInstance();
			Inkeys::Testing::WorkspaceSceneScope workspaceScope(workload == Workload::Whiteboard ? WorkspaceScene::Whiteboard :
				workload == Workload::Ppt ? WorkspaceScene::Presentation : WorkspaceScene::Desktop);
			if (!workspaceScope) return 1;
			// 三个负载保留原工具/面板变化，白板那组由独立实例生成外部绘制批次。
			owner.barState.fold = false;
			owner.barState.drawAttribute = owner.barState.moreExpanded = false;
			owner.barWindow.x = owner.barWindow.y = 0;
			owner.barWindow.w = static_cast<unsigned>(1920 * scale);
			owner.barWindow.h = static_cast<unsigned>(1080 * scale);
			(void)owner.InitializeStartupPlacement(Inkeys::UI::StartupPlacement::BottomLeftFloating);
			InitializeUI(owner);
			owner.barStyle.dpiZoom = 1;
			owner.barStyle.configZoom = scale;
			owner.barStyle.zoom = scale;
			if(board || !presetsInitialized)
			{
				owner.barButtonSet.PresetInitialization();
				owner.barButtonSet.RegisterBuiltInComponents();
				if (!board) presetsInitialized=true;
			}
			owner.barButtonSet.Load();
			owner.barButtonSet.StateUpdate();
			owner.barState.fold = false;
			ChangeStateModeToPen();
			owner.barMedia.LoadFormat();
			owner.ConfigureLocalizedTypography();
			SetPptPresentationActive(workload == Workload::Ppt);
			SetWhiteboardActive(workload == Workload::Whiteboard);
			owner.UpdateRendering(false);
			const auto buttons=owner.barButtonSet.buttonList.Snapshot();
			const auto* drawPreset=owner.barButtonSet.preset[static_cast<int>(BarButtonPresetEnum::Draw)];
			auto* activityButton=owner.barButtonSet.preset[static_cast<int>(BarButtonPresetEnum::Geometry)];
			if(!activityButton
				||std::none_of(buttons.begin(),buttons.end(),[&](const auto& button){return button.get()==drawPreset;})
				||std::none_of(buttons.begin(),buttons.end(),[&](const auto& button){return button.get()==activityButton;}))
			{
				std::fputs("[UI3MultiTarget] Input/activity identity is not the rendered registration\n",stderr);return 1;
			}
			auto main = owner.superellipseMap[BarUISetSuperellipseEnum::MainButton];
			main->x.SetDirect(160); main->y.SetDirect(800);
			unsigned parkedAttempts = 0;
			const auto nativeFrame = CreateBarOffscreenRenderCallback(DesktopBarInstance(),
				[&](const UPDATELAYEREDWINDOWINFO& info)
				{
					if (board) ++parkedAttempts;
					return ReceivePresentation(info);
				});
			const auto parkedSerial = DesktopBarInstance().BottomDockPresentedSnapshot().serial;
			FrameTarget externalStorage(FrameTargetKind::PlainBitmap);
			unsigned externalAttempt = 0;
			std::vector<ExternalCommit> receipts;
			if (board) receipts.reserve(TotalFrames + 120);
			const auto mainFrame = [&](const Pipeline::FrameContext& context)
			{
				const auto native = nativeFrame(context);
				if (!board) return native;
				if (native != Pipeline::FrameResult::Idle || parkedAttempts
					|| DesktopBarInstance().BottomDockPresentedSnapshot().serial != parkedSerial)
					return Pipeline::FrameResult::DeviceLost;
				if (++externalAttempt <= TotalFrames + 1) owner.PublishExternalRenderSnapshot();
				else if (owner.ExternalNextDue() == UiNoDeadline) return Pipeline::FrameResult::Idle;
				return PaintWhiteboardBenchmarkFrame(owner, externalStorage, context,
					{static_cast<LONG>(owner.barWindow.w),static_cast<LONG>(owner.barWindow.h)},scale,receipts);
			};
			// 首个负载验证真实帧入口消费语言版本；不在性能采样区更换语言。
			static bool liveLocaleVerified = false;
			if (!liveLocaleVerified && GetEnvironmentVariableW(L"INKEYS_UI3_SKIP_LOCALE_PROBE", nullptr, 0) == 0)
			{
				const std::wstring originalLocale = I18n::locale().code;
				auto* stableMore = owner.barButtonSet.GetMoreButton();
				Pipeline::FrameContext localeFrame;
				localeFrame.epoch = Pipeline::GetDeviceEpoch();
				localeFrame.assets = Pipeline::GetSharedAssets();
				localeFrame.frameTime = std::chrono::steady_clock::now();
				for (const auto& locale : Inkeys::Localization::Locales)
				{
					if (!I18n::load(1,L"JSON",locale.code)) return 1;
					localeFrame.frameTime += std::chrono::milliseconds(20);
					(void)mainFrame(localeFrame);
					if (owner.spec.GetFontFamily() != locale.fontFamily
						|| owner.barButtonSet.GetMoreButton()!=stableMore
						|| stableMore->name.content.GetTar()!=IW(I18nKey.UI.Bar.MainButtons.MoreLabel)
						|| owner.colorPicker.HoldLabel()
							!=IW(I18nKey.UI.Bar.ColorPicker.HoldColorLabel))
					{
						std::fputs("[UI3MultiTarget] live locale frame did not update font/labels in place\n",stderr);return 1;
					}
				}
				if (!I18n::load(1,L"JSON",originalLocale)) return 1;
				localeFrame.frameTime += std::chrono::milliseconds(20);(void)mainFrame(localeFrame);
				liveLocaleVerified = true;
			}
			// 使用与产品相同的 mailbox/dispatcher；这些 HWND 值只是注册身份，从不调用 USER32。
			// 主栏的时间事件与暂存输入经主内容处理器由同一 worker 执行；登记须早于 worker、晚于它结束。
			MainInteractionHandlerScope mainInput(owner);
			auto inputWorker = CreateOffscreenInteractionWorker();
			if (!inputWorker) return 1;
			MainInputFeedback mainFeedback;
			const HWND mainIdentity = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(0x100));
			if (!RegisterInteractionSurface(mainIdentity, 1, MainInputFeedback::Handle, nullptr, MainInputFeedback::Cancel, &mainFeedback, false)) return 1;
			InputRegistration mainRegistration{ mainIdentity };
			Pipeline::Scheduler scheduler;
			if (!nativeFrame || !scheduler.ConfigureRawCapture(32768)) return 1;
			std::atomic<unsigned> frameOrdinal = 0;
			std::atomic_bool complete = false;
			std::atomic<unsigned> callbackCount = 0;
			std::int64_t idleExtraCallbacks = -1;
			unsigned submittedInput = 0;
			std::uint64_t mainCulledDraws = 0;
			unsigned visibleMainFrames = 0;
			std::uint64_t appliedFeedback = 0;
			const auto submitMainInput = [&](UINT message, std::uint64_t hit)
			{
				SurfaceInputEvent event; event.window = mainIdentity; event.generation = 1;
				event.message = message; event.hitButtonId = hit;
				if (SubmitSurfaceInput(event)) ++submittedInput;
			};
			bool registered = scheduler.Register(Pipeline::Client::Bar,
				[&](const Pipeline::FrameContext& context)
				{
					++callbackCount;
					const unsigned frame = frameOrdinal.fetch_add(1) + 1;
					// 首批由生产协调器完成浮动启动放置，下一批再按正常状态展开，避免首帧覆盖fixture。
					if(frame==2){owner.barState.fold=false;owner.UpdateRendering(false);}
					if (frame <= TotalFrames)
					{
						const unsigned phase = frame % 120;
						const bool drawOpen=phase>=25&&phase<55,moreOpen=phase>=65&&phase<95;
						if(owner.barState.drawAttribute!=drawOpen||owner.barState.moreExpanded!=moreOpen)
						{
							owner.barState.drawAttribute=drawOpen;owner.barState.moreExpanded=moreOpen;
							owner.UpdateRendering(false);
						}
						if (phase == 5) submitMainInput(WM_MOUSEMOVE, 1);
						if (phase == 12) submitMainInput(WM_LBUTTONDOWN, 1);
						if (phase == 18) submitMainInput(WM_LBUTTONUP, 1);
						if (phase == 35) submitMainInput(WM_MOUSELEAVE, 0);
					}
					else if (frame == TotalFrames + 1)
					{
						owner.barState.drawAttribute = owner.barState.moreExpanded = false;
						owner.UpdateRendering(false);
						submitMainInput(WM_CANCELMODE, 0);
					}
					// 输入线程只发布期望值，所有动画对象仍由当前 render owner 修改。
					const auto desired = mainFeedback.desired.load(std::memory_order_acquire);
					if (desired != appliedFeedback)
					{
						if (auto* button = owner.barButtonSet.preset[static_cast<int>(BarButtonPresetEnum::Draw)])
						{
							if (desired & 0xFFFFFFFFULL) (void)StartButtonHoverVisual(*button);
							else (void)StopButtonHoverVisual(*button, false);
							SetButtonPressedVisual(*button, (desired >> 32) != 0);
						}
						appliedFeedback = desired;
					}
					// 主栏中心由生产显示布局持有；在另一枚真实按钮上持续按压动画，保留 Draw 的输入反馈。
					SetButtonPressedVisual(*activityButton, frame <= TotalFrames && (frame % 2) != 0);
					const auto result = mainFrame(context);
					if(frame>WarmFrames&&frame<=TotalFrames)
					{
						const auto* graph = board ? ExternalBarGraphForBenchmark(owner) : &owner;
						if (!graph) return Pipeline::FrameResult::DeviceLost;
						mainCulledDraws+=graph->spec.GetFrameCulledDrawCount();
						const auto visibleButton=[](const BarButtonClass* button)
						{
							return button&&button->button.enable.val&&button->button.w.val>0&&button->button.h.val>0
								&&button->icon.enable.val&&button->icon.w.val>0&&button->icon.h.val>0&&button->icon.pct.val>0.001
								&&button->name.enable.val&&button->name.size.val>0&&button->name.pct.val>0.001;
						};
						const auto body=graph->shapeMap.at(BarUISetShapeEnum::MainBar);
						if(!graph->barState.fold&&body&&body->enable.val&&body->pct.val>0.001
							&&visibleButton(graph->barButtonSet.preset[static_cast<int>(BarButtonPresetEnum::Draw)])
							&&visibleButton(graph->barButtonSet.preset[static_cast<int>(BarButtonPresetEnum::Geometry)]))++visibleMainFrames;
					}
					if (frame > TotalFrames) complete.store(true, std::memory_order_release);
					return frame <= TotalFrames && result != Pipeline::FrameResult::DeviceLost
						? Pipeline::FrameResult::Continue : result;
				});
			for (unsigned index = 0; index < PageClients.size(); ++index)
			{
				const bool visible = workload == Workload::Ppt
					|| (workload == Workload::Whiteboard && index < 2);
				const LONG left = (index % 2) ? static_cast<LONG>(1500 * scale) : 0;
				const LONG top = index < 2 ? static_cast<LONG>(950 * scale) : static_cast<LONG>(450 * scale);
				const double logicalWidth = workload == Workload::Whiteboard
					? (index == 0 ? BarWhiteboardPaginationLeftWidthDip : BarWhiteboardPaginationWidthDip)
					: index >= 2 ? BarPptPaginationShortSideDip : BarPptPaginationLongSideDip;
				const double logicalHeight = workload == Workload::Whiteboard ? BarWhiteboardPaginationHeightDip
					: index >= 2 ? BarPptPaginationLongSideDip : BarPptPaginationShortSideDip;
				const LONG width = static_cast<LONG>(std::ceil(logicalWidth * scale));
				const LONG height = static_cast<LONG>(std::ceil(logicalHeight * scale));
				struct PageInputMapping { POINT destination{}; bool ready=false; };
				auto mapping=std::make_shared<PageInputMapping>();
				const HWND identity=reinterpret_cast<HWND>(static_cast<std::uintptr_t>(0x101+index));
				const auto callback = Pages::CreatePageControlOffscreenRenderCallback(index,
					[&, workload] { return PageSnapshot(workload, (std::min)(frameOrdinal.load(), TotalFrames)); },
					RECT{ left, top, left + width, top + height }, static_cast<float>(scale),
					[mapping](const UPDATELAYEREDWINDOWINFO& info)
					{
						if(!ReceivePresentation(info)||!info.pptDst)return FALSE;
						mapping->destination=*info.pptDst;mapping->ready=true;return TRUE;
					}, identity);
				registered &= scheduler.Register(PageClients[index],
					[&, callback, visible, mapping, identity, left, top, scale, index](const Pipeline::FrameContext& context)
					{
						++callbackCount;
						const auto result = callback(context);
						const unsigned frame=frameOrdinal.load();
						if(visible&&mapping->ready&&frame<=TotalFrames)
						{
							const auto phase=frame%120;
							const UINT message=phase==5?WM_MOUSEMOVE:phase==12?WM_LBUTTONDOWN
								:phase==18?WM_LBUTTONUP:phase==35?WM_MOUSELEAVE:0;
							if(message)
							{
								SurfaceInputEvent event;event.window=identity;event.generation=1;event.message=message;
								event.screenPoint={left+static_cast<LONG>(35*scale)-mapping->destination.x,
									top+static_cast<LONG>(25*scale)-mapping->destination.y};
								(void)SubmitSurfaceInput(event);
								// 输入可能在当前绘制后到达，由同一个调度器安排后续帧消费反馈。
								scheduler.Request(Pipeline::Mask(PageClients[index]));
							}
						}
						// 局部 Scheduler 的光照需求由此显式请求；实际生产回调与提交规则不变。
						return frameOrdinal.load() <= TotalFrames && visible && result == Pipeline::FrameResult::Idle
							? Pipeline::FrameResult::Continue : result;
					});
			}
			const bool started = registered && scheduler.Start([](Clock::time_point now)
				{ return Pipeline::FrameContext{ Pipeline::GetDeviceEpoch(), Pipeline::GetSharedAssets(), now }; });
			if (started)
			{
				scheduler.Request(Pipeline::Mask(Pipeline::Client::Bar) | Pipeline::PptPageMask());
				const auto deadline = Clock::now() + std::chrono::minutes(3);
				while (!complete.load(std::memory_order_acquire) && Clock::now() < deadline)
					std::this_thread::sleep_for(std::chrono::milliseconds(10));
				if (complete.load() && workload == Workload::Whiteboard && run == 3)
				{
					// 等共享 hover 的正常淡出结束，再观测真正静置是否还在持续唤醒。
					std::this_thread::sleep_for(std::chrono::seconds(6));
					const auto before = callbackCount.load();
					std::this_thread::sleep_for(std::chrono::seconds(2));
					idleExtraCallbacks = callbackCount.load() - before;
				}
			}
			scheduler.Stop();
			const auto inputDeadline = Clock::now() + std::chrono::seconds(1);
			while (mainFeedback.received.load(std::memory_order_acquire) < submittedInput && Clock::now() < inputDeadline)
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			const auto report = scheduler.TakeRawCapture();
			if (!started || !complete.load() || !report) return 1;
			const auto prefix = directory / (std::string(Name(workload)) + "-"
				+ std::to_string(static_cast<unsigned>(scale * 100)) + "-" + std::to_string(run));
			WriteRaw(prefix, *report, receipts);
			int failures = !report->sealed || report->callbackDropped || report->batchDropped
				|| report->invalidCallbacks || report->invalidBatches ? 1 : 0;
			std::vector<double> batchMs, mainMs, computeMs, drawMs, getDcMs, mainIntervals;
			std::uint64_t mainCommits = 0, allCommits = 0, warmMaskCreates = 0;
			std::array<std::uint64_t, 4> pageCommits{};
			std::int64_t previousMainCommit = 0;
			for (const auto& batch : report->batches)
				if (batch.batchSerial > WarmFrames && batch.batchSerial <= TotalFrames)
					batchMs.push_back(Milliseconds(*report, batch.endTicks - batch.beginTicks));
			for (const auto& row : report->callbacks)
			{
				if (row.batchSerial <= WarmFrames || row.batchSerial > TotalFrames) continue;
				const auto& frame = row.frame;
				if (row.batchSerial == 0 || row.batchSerial > report->batches.size()
					|| report->batches[row.batchSerial - 1].frameTimeTicks != row.frameTimeTicks) ++failures;
				if (frame.presentFailed || row.result == Pipeline::FrameResult::DeviceLost || frame.callbackException) ++failures;
				if (row.client != Pipeline::Client::Bar && workload == Workload::Main) ++failures;
				if (row.client == Pipeline::Client::PptMiddleLeft || row.client == Pipeline::Client::PptMiddleRight)
					if (workload == Workload::Whiteboard) ++failures;
				computeMs.push_back(ComputeMilliseconds(frame));
				drawMs.push_back(frame.stageMs[static_cast<size_t>(Pipeline::FrameStage::Draw)]);
				getDcMs.push_back(frame.stageMs[static_cast<size_t>(Pipeline::FrameStage::GetDC)]);
				warmMaskCreates += frame.light.roundedParentCreate;
				allCommits += frame.presentCommitted;
				for(std::size_t i=0;i<PageClients.size();++i)
					if(row.client==PageClients[i])pageCommits[i]+=frame.presentCommitted;
				if (row.client == Pipeline::Client::Bar)
				{
					mainMs.push_back(Milliseconds(*report, row.endTicks - row.startTicks));
					if (std::abs(frame.zoom - scale) > 0.001) ++failures;
					const auto* external = FindExternalCommit(receipts,row);
					if (external && (external->epoch != row.contextEpoch || external->commitTicks <= row.startTicks
						|| external->commitTicks > row.endTicks || frame.hasBarCommitStamp)) ++failures;
					if (external || frame.hasBarCommitStamp)
					{
						const auto ticks = external ? external->commitTicks : frame.barCommitTicks;
						allCommits += external != nullptr;
						++mainCommits;
						if (previousMainCommit) mainIntervals.push_back(Milliseconds(*report, ticks - previousMainCommit));
						previousMainCommit = ticks;
					}
				}
			}
			if (submittedInput < 24 || mainFeedback.received.load(std::memory_order_acquire) != submittedInput) ++failures;
			if (batchMs.size() != ActiveFrames || mainMs.size() != ActiveFrames || mainCommits != ActiveFrames) ++failures;
			for(std::size_t i=0;i<PageClients.size();++i)
			{
				const bool visible=workload==Workload::Ppt||(workload==Workload::Whiteboard&&i<2);
				if(pageCommits[i]!=(visible?ActiveFrames:0))++failures;
			}
			const double p95 = Quantile(batchMs, 0.95), p99 = Quantile(batchMs, 0.99);
			const bool budget = p95 <= 16.67 && p99 <= 33.4;
			if (!budget) ++failures;
			if (idleExtraCallbacks > 0) ++failures;
			if(mainCulledDraws==0||visibleMainFrames!=ActiveFrames)++failures;
			summary << Name(workload) << ',' << scale << ',' << run << ',' << batchMs.size() << ','
				<< mainCommits << ',' << allCommits << ',' << p95 << ',' << p99 << ','
				<< Quantile(mainMs, 0.95) << ',' << Quantile(computeMs, 0.95) << ','
				<< Quantile(drawMs, 0.95) << ',' << Quantile(getDcMs, 0.95) << ','
				<< Quantile(mainIntervals, 0.95) << ',' << Quantile(mainIntervals, 0.99) << ','
				<< warmMaskCreates << ',' << report->callbackDropped << ',' << idleExtraCallbacks << ','
				<< mainFeedback.received.load() << ',' << mainCulledDraws << ',' << visibleMainFrames << ',' << pageCommits[0] << ',' << pageCommits[1] << ','
				<< pageCommits[2] << ',' << pageCommits[3] << ',' << failures << '\n';
			summary.flush();
			std::fprintf(stderr, "[UI3MultiTarget] %s scale=%.2f run=%u batches=%zu p95=%.3f p99=%.3f mainCommits=%llu visible=%u culled=%llu failures=%d\n",
				Name(workload), scale, run, batchMs.size(), p95, p99,
				static_cast<unsigned long long>(mainCommits), visibleMainFrames,
				static_cast<unsigned long long>(mainCulledDraws), failures);
			return failures;
		}
	}

	int RunUi3MultiTargetOffscreenBenchmark()
	{
		SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
		_CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
		_CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
		const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		if (FAILED(com)) return 2;
		if (FAILED(Pipeline::Initialize())) { CoUninitialize(); return 3; }
		IdtFontFileLoader::IsLoaderInitialized(); IdtFontCollectionLoader::IsLoaderInitialized();
		const std::array<UINT, 8> fonts{ IDR_TTF1, IDR_TTF7, IDR_TTF3, IDR_TTF8, IDR_NOTO_JP_REGULAR, IDR_NOTO_JP_BOLD, IDR_NOTO_KR_REGULAR, IDR_NOTO_KR_BOLD };
		int failures = FAILED(Pipeline::InitializeFontCollection(IdtFontFileLoader::GetLoader(),
			IdtFontCollectionLoader::GetLoader(), fonts)) || !I18n::load(1, L"JSON", L"zh-CN") ? 1 : 0;
		const std::filesystem::path directory = L"TestResults/ui3-shared-runtime";
		std::filesystem::create_directories(directory);
		// 真实 UI 配置归一化仍可写盘，但基准不能改动应用或源码目录中的配置。
		const auto originalGlobalPath=globalPath;
		globalPath=(std::filesystem::absolute(directory)/L"runtime-config").wstring()+L"\\";
		std::filesystem::create_directories(std::filesystem::path(globalPath)/L"Inkeys/Config");
		std::ofstream summary(directory / L"summary.csv");
		summary << "workload,scale,run,batches,main_commits,all_commits,batch_p95_ms,batch_p99_ms,main_p95_ms,compute_p95_ms,draw_p95_ms,getdc_p95_ms,main_commit_interval_p95_ms,main_commit_interval_p99_ms,warm_mask_creates,dropped,idle_extra_callbacks,input_events,main_culled_draws,main_visible_frames,page0_commits,page1_commits,page2_commits,page3_commits,failures\n";
		UiAnimationEnabled = true; UiAnimationSpeedRate = 1.0;
		BarUiEdgeLightingEnabled = true; BarUiDynamicEdgeLightingEnabled = true;
		BarUiDebugModeEnabled = false;
		bool presetsInitialized=false;
		bool firstCaseOnly=false;
#if INKEYS_TESTING
		// 仅缩小诊断样本数；首例仍执行原600帧负载、全部门槛和正常资源释放。
		wchar_t firstCaseFlag[2]{};
		firstCaseOnly=GetEnvironmentVariableW(L"INKEYS_UI3_BENCHMARK_FIRST_CASE_ONLY",
			firstCaseFlag,2)==1 && firstCaseFlag[0]==L'1';
#endif
		if (firstCaseOnly)
			failures += MeasureRun(Workload::Main, 1.0, 1, summary, directory, presetsInitialized);
		else
			for (const double scale : { 1.0, 1.5, 2.0 })
				for (const auto workload : { Workload::Main, Workload::Ppt, Workload::Whiteboard })
					for (unsigned run = 1; run <= 3; ++run)
						failures += MeasureRun(workload, scale, run, summary, directory, presetsInitialized);
		DesktopBarInstance().specTarget.Discard();
		Pipeline::Shutdown();
		globalPath=originalGlobalPath;
		CoUninitialize();
		return failures ? 1 : 0;
	}

#if INKEYS_TESTING
	namespace
	{
		constexpr double WorkspaceCenteringTolerance = 0.000001;
		struct WorkspaceCenteringUlw
		{
			POINT destination{};
			POINT source{};
			SIZE size{};
			RECT dirty{};
			bool fullReplacement = false;
		};
		struct WorkspaceReleaseWindow
		{
			RECT bounds{};
			POINT pending{}, presented{};
		};
		struct WorkspaceWindowEvent
		{
			unsigned long long order = 0;
			bool directMove = false;
			POINT position{};
			unsigned long long transitionSerial = 0;
			unsigned long long deferredSerial = 0;
			unsigned long long presentedSerial = 0;
			std::string phase;
		};
		struct WorkspaceCenteringStats
		{
			unsigned presented = 0;
			unsigned intermediatePresented = 0;
			unsigned mappingFailures = 0;
			unsigned worstFrame = 0;
			double maximumError = 0.0;
			double maximumIntermediateError = 0.0;
			double minimumWidth = std::numeric_limits<double>::infinity();
			double maximumWidth = 0.0;
			double minimumY = std::numeric_limits<double>::infinity();
			double maximumY = 0.0;
			unsigned verticalMovingFrames = 0;
			double firstIdleYJump = 0.0, maximumYStep = 0.0;
		};

		class WorkspaceCenteringFixture
		{
		public:
			WorkspaceCenteringFixture(double scale, bool left, bool& presetsInitialized,
				std::ofstream& samples, bool negativeOrigin = false)
				: scale_(scale), left_(left), negativeOrigin_(negativeOrigin),
					presetsInitialized_(presetsInitialized), samples_(samples),
					caseName_(std::string(negativeOrigin ? "negative-" : "")
						+ (left ? "left-" : "right-")
						+ std::to_string(static_cast<unsigned>(scale * 100.0)))
			{
			}

			bool RunPanelCapacity(const char* panel, bool compact)
			{
				using namespace std::chrono_literals;
				caseName_ += std::string(compact ? "-compact-" : "-large-") + panel;
				const bool geometry = std::string_view(panel) == "Geometry";
				const bool more = std::string_view(panel) == "More";
				const bool recall = std::string_view(panel) == "Recall";
				const bool eraser = std::string_view(panel) == "Eraser";
				const bool body = std::string_view(panel) == "Body";
				const bool resize = std::string_view(panel) == "Resize";
				const bool timingOnly = std::string_view(panel) == "IndicatorTiming";
				const bool overlay = std::string_view(panel) == "IndicatorOverlay";
				const bool indicatorTest = timingOnly || overlay || std::string_view(panel) == "Indicator";
				// 完整叠层另有调试框，内容全绘对照只用于正常提交与仅追踪组。
				verifyPixels_ = indicatorTest && !timingOnly && !overlay;
				// 显式启用时把同一份源 DC 与脏区交给真实 ULW。测试不显示窗口，读回另做全绘对照。
				wchar_t nativeFlag[2]{};
				if (indicatorTest && !timingOnly && GetEnvironmentVariableW(L"INKEYS_UI3_TEST_NATIVE_ULW", nativeFlag, 2) == 1
					&& nativeFlag[0] == L'1')
				{
					native_.window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED, L"STATIC",
						L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
					if (!native_.window) return Fail("create native indicator target");
				}
				struct RestoreDebugMode
				{
					bool previous = BarUiDebugModeEnabled;
					~RestoreDebugMode() { BarUiDebugModeEnabled = previous; }
				} restoreDebug;
				BarUiDebugModeEnabled = overlay;
				if (!resize && !indicatorTest && !more && !recall && !eraser && !geometry && !body) return Fail("unknown panel");
				const auto mode = compact ? BarSizeMode::Compact : BarSizeMode::Large;
				auto& bar = DesktopBarInstance();
				bar.barStyle.requestedSizeMode = static_cast<int>(mode);
				if (!Initialize(scale_ == 1.25 ? 1 : 2, indicatorTest && scale_ == 2.0)) return false;
				const auto initial = bar.BottomDockPresentedSnapshot();
				if (bar.AppliedSizeMode() != mode || !EqualRect(&initial.monitorBounds, &monitor_.bounds)
					|| bar.PendingDisplaySnapshot().dpi != monitor_.effectiveDpiX)
					return Fail("unexpected panel size mode or display");
				if (eraser)
				{
					(void)ChangeStateModeToEraser();
					bar.UpdateRendering(false);
					if (!Settle()) return false;
				}

				// 先让启动动画的预约过期。之后逐帧观察真实位图，避免仅比较首末尺寸漏掉中途重建。
				frameTime_ += 6s;
				if (!Settle()) return false;
				const auto baseline = bar.specTarget.PixelSize();
				auto target = baseline;
				unsigned grows = 0, shrinks = 0;
				auto window = lastWindow_;
				const auto generation = bar.specTarget.DeviceGeneration();
				unsigned windowGrows = 0, windowShrinks = 0, fullPresents = 0;
				bool segmentPresented = false, lateGrowth = false;
				LONG firstHeight = 0;
				Pipeline::FrameDiagnostics timing;
				unsigned fullReason = 0;
				constexpr std::uint64_t transitionIndicatorKey = 0xDA00000000000044ULL;
				struct ResetHooks
				{
					BarUISetClass& owner;
					bool active;
					WorkspaceCenteringFixture& fixture;
					std::uint64_t key;
					~ResetHooks()
					{
						if (!active) return;
						// 离屏用例共享桌面实例。中途断言失败也要用原帧时钟结清本例的条目，
						// 避免其加宽量改变下一例的初始居中位置或残留在其他指示器退场后。
						if (StatusIndicatorCount())
						{
							for (unsigned i = 0; i < 5; ++i) RetireStatusIndicator(key + i);
							(void)fixture.Settle();
						}
						SetStatusIndicatorTestTime(nullptr);
						SetBarCapacityTestDiagnostics(nullptr);
						SetBarVisualShadowTestHook(owner, {});
					}
				} resetHooks{ bar, resize || indicatorTest, *this, transitionIndicatorKey };
				if (resize || indicatorTest)
				{
					SetStatusIndicatorTestTime(&frameTime_);
					SetBarCapacityTestDiagnostics(&timing);
					SetBarVisualShadowTestHook(bar, [&](const BarVisualShadowFrame& value) { fullReason = value.fullReason; });
				}
				unsigned partial = 0, movedPartial = 0, overlayFull = 0;
				unsigned foldedChanges = 0;
				std::uint64_t frontKey = 0, selectedKey = 0;
				std::size_t docked = 0;
				bool fanOpen = false;
				std::array<std::vector<double>, 3> timings;
				Clock::time_point committed{};
				const auto step = [&](const char* phase, unsigned frame, bool rejectMaintenance = false)
				{
					if (frame == 0) segmentPresented = false;
					const auto previousWindow = window;
					const auto previousSnapshot = bar.BottomDockPresentedSnapshot();
					bool widthChanged = false, rootMoved = false, partialRoot = false;
					const unsigned priorComparisons = comparedFrames_;
					timing = {};
					fullReason = 0;
					pixelDiff_ = 0;
					const auto begin = Clock::now();
					const auto prior = window.size;
					const auto before = bar.BottomDockPresentedSnapshot().serial;
					const auto failuresBefore = injectedPresentFailures_;
					const auto now = frameTime_;
					if (rejectMaintenance) failNextPresent_ = true;
					if (!Step(phase, nullptr, frame, false)) return false;
					const double elapsed = std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
					const auto snapshot = bar.BottomDockPresentedSnapshot();
					const bool accepted = snapshot.serial != before;
					const auto size = bar.specTarget.PixelSize();
					const bool injected = injectedPresentFailures_ != failuresBefore;
					if ((!injected && lastResult_ == Pipeline::FrameResult::Retry) || accepted != presentedUlw_.has_value()
						|| bar.specTarget.DeviceGeneration() != generation)
						return Fail("panel frame failed to commit");
					if (accepted)
					{
						window = *presentedUlw_;
						committed = now;
						if (window.fullReplacement) ++fullPresents;
					}
					const bool windowGrew = window.size.cx > prior.cx || window.size.cy > prior.cy;
					const bool backingGrew = size.width > target.width || size.height > target.height;
					if (windowGrew) ++windowGrows;
					if (accepted && !segmentPresented) firstHeight = window.size.cy;
					if (window.size.cx < prior.cx || window.size.cy < prior.cy) ++windowShrinks;
					if (size.width != target.width || size.height != target.height)
					{
						// 仅维护拒收用例允许真实位图先缩小，成功窗口仍由上一次受理的提交决定。
						if (rejectMaintenance)
						{
							if (!injected || !attemptedUlw_ || !attemptedUlw_->fullReplacement || backingGrew)
								return Fail("maintenance did not reject a full replacement after shrinking");
						}
						else if (!accepted || !window.fullReplacement)
							return Fail("target change without a full successful replacement");
						if (backingGrew) ++grows;
						if (size.width < target.width || size.height < target.height) ++shrinks;
						target = size;
					}
					const auto shape = bar.geometryAttribute.PresentationSnapshot();
					const auto eraserFrame = bar.eraserAttribute.PresentationSnapshot();
					const auto recallFrame = bar.recallAttribute.PresentationSnapshot();
					if (indicatorTest || resize)
					{
						ReadStatusIndicatorTestState(frontKey, selectedKey, docked, fanOpen);
						if (accepted) ReadBarIndicatorTestFrame(widthChanged, rootMoved, partialRoot);
					}
					const auto motion = indicatorTest ? bar.statusIndicator.MotionBounds()
						: body && bar.barState.eraserAttribute ? bar.eraserAttribute.MotionBounds()
						: geometry ? bar.geometryAttribute.MotionBounds()
						: eraser ? bar.eraserAttribute.MotionBounds() : recall ? bar.recallAttribute.MotionBounds() : RECT{};
					const auto reserve = indicatorTest ? bar.statusIndicator.CapacityBounds()
						: body && bar.barState.eraserAttribute ? bar.eraserAttribute.CapacityBounds()
						: geometry ? bar.geometryAttribute.CapacityBounds()
						: eraser ? bar.eraserAttribute.CapacityBounds() : recall ? bar.recallAttribute.CapacityBounds() : RECT{};
					const auto area = [](const RECT& r) { return static_cast<long long>(r.right - r.left) * (r.bottom - r.top); };
					const RECT entire{ 0, 0, window.size.cx, window.size.cy };
					const RECT dirty = !accepted ? RECT{} : window.fullReplacement ? entire : window.dirty;
					const auto stage = [&](Pipeline::FrameStage id) { return timing.stageMs[static_cast<size_t>(id)]; };
					const auto bodyShape = bar.shapeMap[BarUISetShapeEnum::MainBar];
					samples_ << caseName_ << ',' << phase << ',' << frame << ','
						<< std::chrono::duration_cast<std::chrono::milliseconds>(now - frameOrigin_).count()
						<< ',' << snapshot.serial << ',' << accepted << ',' << snapshot.zoom
						<< ',' << window.destination.x << ',' << window.destination.y
						<< ',' << window.source.x << ',' << window.source.y
						<< ',' << window.size.cx << ',' << window.size.cy
						<< ',' << target.width << ',' << target.height << ',' << (accepted && window.fullReplacement)
						<< ',' << grows << ',' << shrinks << ',' << windowGrows << ',' << windowShrinks
						<< ',' << fullPresents << ',' << generation << ',' << snapshot.mainCenterScreenX << ',' << snapshot.mainCenterScreenY
						<< ',' << (geometry ? bar.barState.geometryAttribute.load() : eraser ? bar.barState.eraserAttribute.load()
							: recall ? bar.barState.recallAttribute.load() : bar.barState.moreExpanded.load())
						<< ',' << (geometry ? shape.pose.scale : eraser ? eraserFrame.panelPose.scale
							: recall ? recallFrame.panelPose.scale : bar.morePanel.Geometry())
						<< ',' << shape.visible << ',' << shape.below << ',' << shape.opacity
						<< ',' << shape.panel.left << ',' << shape.panel.top << ',' << shape.panel.right << ',' << shape.panel.bottom
						<< ',' << shape.paletteVisible << ',' << shape.palette.left << ',' << shape.palette.top
						<< ',' << shape.palette.right << ',' << shape.palette.bottom
						<< ',' << motion.left << ',' << motion.top << ',' << motion.right << ',' << motion.bottom
						<< ',' << reserve.left << ',' << reserve.top << ',' << reserve.right << ',' << reserve.bottom
						<< ',' << injected << ',' << (attemptedUlw_ ? attemptedUlw_->size.cx : 0)
						<< ',' << (attemptedUlw_ ? attemptedUlw_->size.cy : 0)
						<< ',' << dirty.left << ',' << dirty.top << ',' << dirty.right << ',' << dirty.bottom
						<< ',' << area(dirty) << ',' << area(entire) << ',' << fullReason << ',' << pixelDiff_
						<< ',' << bar.barStyle.requestedSizeMode.load() << ',' << static_cast<int>(bar.AppliedSizeMode())
						<< ',' << bodyShape->w.val << ',' << bodyShape->w.tar << ',' << bodyShape->x.tar
						<< ',' << bar.statusIndicator.CompactExtraWidth() << ',' << elapsed
						<< ',' << stage(Pipeline::FrameStage::Draw) << ',' << stage(Pipeline::FrameStage::GetDC)
						<< ',' << (verifyPixels_ ? -1.0 : stage(Pipeline::FrameStage::ULW))
						<< ',' << widthChanged << ',' << rootMoved << ',' << partialRoot << ',' << bar.barState.fold.load()
						<< ',' << frontKey << ',' << selectedKey << ',' << docked << ',' << fanOpen << '\n';
					if (pixelDiff_) return Fail("partial indicator pixels disagree with full replay");
					if (verifyPixels_ && accepted && comparedFrames_ != priorComparisons + 1)
						return Fail("committed indicator frame missing full replay");
					if (indicatorTest && accepted && frame && widthChanged
						&& previousWindow.source.x == window.source.x && previousWindow.source.y == window.source.y
						&& prior.cx == window.size.cx && prior.cy == window.size.cy)
					{
						const bool moved = previousSnapshot.mainCenterScreenX != snapshot.mainCenterScreenX;
						if (overlay && rootMoved)
						{
							if (partialRoot || !window.fullReplacement) return Fail("overlay did not replace the moving root");
							++overlayFull;
						}
						if (bar.barState.fold)
						{
							if (partialRoot || moved || rootMoved) return Fail("folded control unexpectedly moved the root");
							++foldedChanges;
						}
						if (snapshot.mode == BarBottomDockMode::Floating && !moved && !fullReason && area(dirty) >= area(entire))
							return Fail("stationary compact indicator dirtied the entire window");
						if (area(dirty) > 0 && area(dirty) < area(entire))
						{
							// 只统计同一成功帧内真正居中的局部根移动，全绘重放在上面逐像素核验。
							if (verifyPixels_ && moved && rootMoved && partialRoot && !window.fullReplacement && !bar.barState.fold
								&& snapshot.mode == BarBottomDockMode::BottomDocked
								&& snapshot.centerMode == BarBottomDockCenterMode::Centered
								&& snapshot.centerPhase == BarBottomDockPhase::Stable) ++movedPartial;
							else if (snapshot.mode == BarBottomDockMode::Floating && !moved) ++partial;
						}
					}
					if (indicatorTest && accepted && !verifyPixels_)
					{
						timings[0].push_back(stage(Pipeline::FrameStage::Draw));
						timings[1].push_back(stage(Pipeline::FrameStage::GetDC));
						timings[2].push_back(stage(Pipeline::FrameStage::ULW));
					}
					// 每个真实目标只允许首个成功提交扩大窗口或位图。移动、空帧和拒收不计作增长。
					if (segmentPresented && (windowGrew || backingGrew))
					{
						std::fprintf(stderr, "[BarPanelCapacity] phase=%s frame=%u windowGrew=%d backingGrew=%d\n",
							phase, frame, windowGrew, backingGrew);
						if (!body) return Fail("growth after first committed frame of fixed segment");
						lateGrowth = true;
					}
					segmentPresented |= accepted;
					return true;
				};
				if (resize || indicatorTest)
				{
					const auto run = [&](const char* phase, unsigned count = 0, unsigned firstFrame = 0)
					{
						bar.UpdateRendering(false);
						bool tightened = false;
						for (unsigned i = 0; i < (count ? count : 240u); ++i)
						{
							const auto before = windowShrinks;
							if (!step(phase, firstFrame + i)) return false;
							// 最后一帧成功提交仍返回 Continue，下一次无提交回调才进入 Idle。
							if (tightened && presentedUlw_) return Fail("another commit followed window tightening");
							tightened |= windowShrinks != before;
							if (!count && i && lastResult_ == Pipeline::FrameResult::Idle) break;
						}
						return (segmentPresented && (count || lastResult_ == Pipeline::FrameResult::Idle))
							|| Fail("transition missing or did not settle");
					};
					StatusIndicatorSpec indicator;
					indicator.key = transitionIndicatorKey;
					indicator.text = L"状态切换";
					if (resize)
					{
						const auto change = [&](BarSizeMode next, const char* phase, unsigned count = 0)
						{
							bar.barStyle.requestedSizeMode = static_cast<int>(next);
							return run(phase, count) && (bar.AppliedSizeMode() == next || Fail("size request missed"));
						};
						if (!change(BarSizeMode::Large, "ToLarge")) return false;
						const auto previousShrinks = shrinks;
						frameTime_ = committed + 4900ms;
						if (!change(BarSizeMode::Compact, "ToCompact") || shrinks != previousShrinks)
							return Fail("short reopen reclaimed the backing");
						frameTime_ = committed + 5s;
						if (!change(BarSizeMode::Large, "DueReopen", 6)
							|| !change(BarSizeMode::Compact, "Reverse", 5)
							|| !change(BarSizeMode::Large, "ReverseAgain") || shrinks != previousShrinks)
							return Fail("reversed resize or deadline reopen failed");
						PublishStatusIndicator(indicator);
						if (!run("BeforeResize") || !change(BarSizeMode::Compact, "ResizeWithStatus")) return false;
						RetireStatusIndicator(indicator.key);
						if (!run("AfterResize") || StatusIndicatorCount()) return Fail("resize indicator did not retire");
						if (!change(BarSizeMode::Large, "BeforeDpi", 7)) return false;
						// 同一布局中途改 DPI 和工作区，从已有姿态开始新的显示段。
						auto display = std::make_shared<Inkeys::Display::Snapshot>();
						display->generation = 100;
						monitor_.effectiveDpiX = monitor_.effectiveDpiY = scale_ == 1.25 ? 144 : 120;
						monitor_.workArea.bottom -= 17;
						display->monitors = { monitor_ };
						display->virtualBounds = monitor_.bounds;
						display->primaryIndex = 0;
						bar.PublishDisplaySnapshot(display);
						return run("ResizeDpi") && (bar.PendingDisplaySnapshot().dpi == monitor_.effectiveDpiX
							|| Fail("resize did not consume the changed DPI"));
					}
					// 先在展开居中状态验证长文入场、移动中拒收与恢复，再让两项在同次到期时交接。
					indicator.text = L"正在为演示准备标注";
					// 计时另起夹具，避免停用读回后沿用缺少中间帧的像素和渲染缓存。
					if (timingOnly)
					{
						PublishStatusIndicator(indicator);
						if (!run("TimedCenteredShow", 36)) return false;
						RetireStatusIndicator(indicator.key);
						if (!run("TimedCenteredHide")) return false;
						Access::MoveFloating(bar, !left_, false);
						if (!run("TimedToFloating")) return false;
						PublishStatusIndicator(indicator);
						if (!run("TimedShow", 36)) return false;
						RetireStatusIndicator(indicator.key);
						if (!run("TimedHide") || StatusIndicatorCount()) return Fail("timed indicator did not retire");
					}
					else
					{
						if (!CheckEarlyStatusIndicatorClose()) return Fail("early fan close reserved full selection area");
						StatusIndicatorSpec next = indicator;
						next.key = indicator.key + 1;
						next.text = L"完成";
						PublishStatusIndicator(indicator);
						if (!run("CenteredShow", 7)) return false;
						failNextPresent_ = true;
						const auto failures = injectedPresentFailures_;
						if (!run("CenteredRetry", 40, 7) || failures + 1 != injectedPresentFailures_ || verifyFullReplacementRetry_)
							return Fail("centered indicator rejection did not recover on a complete frame");
						if (!(overlay ? overlayFull : movedPartial) || frontKey != indicator.key)
							return Fail("no verified centered input for the selected diagnostics mode");
						PublishStatusIndicator(next);
						if (!run("CenteredQueue", 30) || frontKey != indicator.key) return Fail("queue displaced front early");
						const auto centeredEntry = overlay ? overlayFull : movedPartial;
						frameTime_ += 3s;
						if (!run("CenteredHandoff", 72) || frontKey != next.key || docked != 1 ||
							(overlay ? overlayFull : movedPartial) == centeredEntry)
							return Fail("centered handoff missing a verified partial root move");
						RetireStatusIndicator(indicator.key);
						RetireStatusIndicator(next.key);
						if (!run("CenteredHide") || StatusIndicatorCount()) return Fail("centered queue did not retire");
						// 同批的五次到期都没有新输入。短文停留时不能先收紧，下一条长文又扩窗。
						for (unsigned i = 0; i < 5; ++i)
						{
							auto queued = indicator;
							queued.key += i;
							queued.text = i % 2 ? L"正在为演示准备标注，长提示文本验证" : L"好";
							PublishStatusIndicator(queued);
						}
						if (!run("QueueFive", 48) || frontKey != indicator.key) return Fail("invalid five-item queue");
						const auto queuedWindow = windowGrows, queuedBacking = grows;
						for (unsigned i = 1; i <= 5; ++i)
						{
							frameTime_ += 3s;
							if (!run("QueueFlight", 74) || docked != i || frontKey != (i == 5 ? 0 : indicator.key + i))
								return Fail("unexpected queue identity during flight");
							if (windowGrows != queuedWindow || grows != queuedBacking)
								return Fail("automatic queue handoff grew past its initial reservation");
						}
						QueueStatusIndicatorTestAction(next.key);
						if (!run("QueueFan") || !fanOpen) return Fail("queued fan did not open");
						QueueStatusIndicatorTestAction(next.key);
						if (!run("QueueSelect", 24) || selectedKey != next.key) return Fail("queued selection missing");
						RetireStatusIndicator(next.key);
						if (!run("QueueRemove") || docked != 4 || fanOpen) return Fail("queued deletion did not settle");
						for (unsigned i = 0; i < 5; ++i) RetireStatusIndicator(indicator.key + i);
						if (!run("QueueDone") || StatusIndicatorCount()) return Fail("queue leaked a status item");
						// 短持久项交给长通知。到期无需新输入，通知只淡出，最后恰好留一个停靠方块。
						auto notice = indicator;
						notice.lifetime = StatusIndicatorLifetime::Notification;
						PublishStatusIndicator(next);
						PublishStatusIndicator(notice);
						if (!run("MixedQueue", 48) || frontKey != next.key) return Fail("mixed queue did not start");
						const auto mixedWindow = windowGrows, mixedBacking = grows;
						frameTime_ += 3s;
						if (!run("MixedFlight", 74) || frontKey != notice.key || docked != 1)
							return Fail("persistent item did not hand off to notification");
						frameTime_ += 3s;
						if (!run("MixedFade") || frontKey || docked != 1 || StatusIndicatorCount() != 1 ||
							windowGrows != mixedWindow || grows != mixedBacking)
							return Fail("mixed notification outgrew its reservation or did not retire");
						RetireStatusIndicator(next.key);
						if (!run("MixedDone") || StatusIndicatorCount()) return Fail("mixed queue leaked a status item");
						if (native_.window)
						{
							std::fprintf(stderr, "[BarIndicatorULW] case=%s commits=%u partial=%u\n",
								caseName_.c_str(), native_.commits, native_.partial);
							if (!native_.commits || (!overlay && !native_.partial)) return Fail("native ULW coverage missing");
						}
						if (overlay)
						{
							std::fprintf(stderr, "[BarIndicator] case=%s overlayFull=%u partialRoot=%u\n",
								caseName_.c_str(), overlayFull, movedPartial);
							return overlayFull && !movedPartial;
						}

						Access::MoveFloating(bar, !left_, false);
						if (!run("ToFloating")) return false;
						if (bar.BottomDockPresentedSnapshot().mode != BarBottomDockMode::Floating)
							return Fail("indicator baseline did not detach");
						PublishStatusIndicator(indicator);
						if (!run("BeforeReject", 7)) return false;
						failNextPresent_ = true;
						const auto floatingFailures = injectedPresentFailures_;
						if (!run("RejectAndRetry", 40, 7) || floatingFailures + 1 != injectedPresentFailures_ || verifyFullReplacementRetry_)
							return Fail("floating indicator rejection did not recover on a complete frame");
						RetireStatusIndicator(indicator.key);
						if (!run("RetireAfterRetry")) return false;
						bar.barState.fold = true;
						bar.ClearBottomDockCenterForFold();
						if (!run("IndicatorFold")) return false;

						// 折叠按钮分别置于屏幕中央和两侧，重放短文交给长文、飞行、扇形选中及删除补位。
						for (const double fraction : { .5, .05, .95 })
						{
							Access::MoveFloating(bar, fraction < .5, false, fraction);
							if (!run(fraction == .5 ? "FoldedCenter" : fraction < .5 ? "FoldedLeft" : "FoldedRight")) return false;
							const auto placed = bar.BottomDockPresentedSnapshot();
							if (!bar.barState.fold || placed.mode != BarBottomDockMode::Floating
								|| std::abs(placed.mainCenterScreenX - monitor_.bounds.left - fraction * bar.barWindow.w) > 2)
								return Fail("folded indicator control did not reach requested position");
							const auto changes = foldedChanges;
							PublishStatusIndicator(next);
							PublishStatusIndicator(indicator);
							if (!run("FoldedQueue", 40) || frontKey != next.key || foldedChanges == changes)
								return Fail("folded short entry missing");
							const auto beforeHandoff = target.height;
							const auto foldedWindow = windowGrows, foldedBacking = grows;
							frameTime_ += 3s;
							if (!run("FoldedHandoff", 72) || frontKey != indicator.key || docked != 1 || target.height > beforeHandoff)
								return Fail("known folded handoff missed flight capacity or wrong front");
							frameTime_ += 3s;
							if (!run("FoldedDock") || docked != 2 || frontKey) return Fail("two tiles did not land");
							if (windowGrows != foldedWindow || grows != foldedBacking)
								return Fail("folded handoff outgrew its queue reservation");
							QueueStatusIndicatorTestAction(indicator.key);
							if (!run("FanOpen") || !fanOpen) return Fail("fan did not open");
							QueueStatusIndicatorTestAction(indicator.key);
							if (!run("FanSelect", 24) || selectedKey != indicator.key) return Fail("fan selection missing");
							QueueStatusIndicatorTestAction(0);
							if (!run("FanClose") || fanOpen || selectedKey) return Fail("fan did not close");
							RetireStatusIndicator(indicator.key);
							if (!run("DockShift") || docked != 1) return Fail("remaining tile did not take the free slot");
							RetireStatusIndicator(next.key);
							if (!run("FoldedRetire") || StatusIndicatorCount()) return Fail("folded queue did not retire");
						}
						if (!partial || !comparedFrames_) return Fail("indicator partial coverage missing");
					}
					if (!timingOnly)
					{
						std::fprintf(stderr, "[BarIndicator] case=%s stationary=%u moving=%u compared=%u\n",
							caseName_.c_str(), partial, movedPartial, comparedFrames_);
						return true;
					}
					for (size_t i = 0; i < timings.size(); ++i)
					{
						double total = 0;
						for (const double ms : timings[i]) total += ms;
						if (timings[i].empty()) return Fail("no indicator stage samples");
						std::fprintf(stderr, "[BarIndicator] case=%s stationary=%u moving=%u compared=%u stage=%s avg=%.3f p95=%.3f first=%.3f\n",
							caseName_.c_str(), partial, movedPartial, comparedFrames_, i == 0 ? "draw" : i == 1 ? "getDC" : "offscreen",
							total / timings[i].size(), Quantile(timings[i], 0.95), timings[i].front());
					}
					return true;
				}
				if (body)
				{
					// 以业务目标为界。换向中的收拢、重新展开和落地回弹仍属于同一次操作。
					const auto run = [&](const char* phase, unsigned frames = 0)
					{
						bar.UpdateRendering(false);
						for (unsigned i = 0; i < (frames ? frames : 240u); ++i)
						{
							if (!step(phase, i)) return false;
							if (!frames && i && lastResult_ == Pipeline::FrameResult::Idle) break;
						}
						if (!segmentPresented || (!frames && lastResult_ != Pipeline::FrameResult::Idle))
							return Fail("body transition missing or did not settle");
						return true;
					};
					const auto fold = [&](bool folded, const char* phase, unsigned frames = 0)
					{
						bar.barState.fold = folded;
						if (folded) bar.ClearBottomDockCenterForFold();
						else bar.RequestBottomDockCenterAfterExpand();
						return run(phase, frames);
					};
					if (!fold(true, "Fold")) return false;
					const auto foldedWidth = window.size.cx;
					if (!fold(false, "Expand") || window.size.cx <= foldedWidth)
						return Fail("main bar failed to expand");
					if (!fold(true, "FoldPartial", 7) || !fold(false, "ExpandReverse", 6)
						|| !fold(true, "FoldReverse") || !fold(false, "ExpandAgain")) return false;
					// 让三秒自动停靠与渲染使用同一帧时钟，避免 WARP 耗时让换向随机撞上新的目标。
					struct ResetTime { ~ResetTime() { SetStatusIndicatorTestTime(nullptr); } } resetTime;
					SetStatusIndicatorTestTime(&frameTime_);
					StatusIndicatorSpec indicator;
					indicator.key = 0xDA00000000000043ULL;
					indicator.text = L"状态切换";
					PublishStatusIndicator(indicator);
					if (!run("StatusShow") || IsBarWindowRectEmpty(bar.statusIndicator.Bounds()))
						return Fail("indicator did not appear");
					const auto move = [&](bool right, bool below, const char* phase)
					{
						Access::MoveFloating(bar, right, below);
						if (!run(phase)) return false;
						return (bar.barState.widgetPosition.mainBar == right && bar.barState.widgetPosition.primaryBar == below)
							|| Fail("direction change did not reach the requested side");
					};
					if (!move(left_, true, "TurnWithStatus")) return false;
					frameTime_ += 3s;
					if (!run("StatusDock") || !move(!left_, false, "TurnDocked")) return false;
					RetireStatusIndicator(indicator.key);
					if (!run("StatusHide") || !IsBarWindowRectEmpty(bar.statusIndicator.Bounds()))
						return Fail("indicator did not retire");
					PublishStatusIndicator(indicator);
					if (!run("StatusAgain")) return false;
					frameTime_ += 3s;
					if (!move(left_, true, "TurnAndDock")) return false;
					RetireStatusIndicator(indicator.key);
					if (!run("RetireDocked") || !move(!left_, false, "TurnBack")) return false;
					bar.barState.drawAttribute = true;
					if (!run("DrawOpen") || !move(!left_, true, "DrawFlip")) return false;
					bar.barState.drawAttributeBar.penTypeMenuAnchorMode = static_cast<int>(GetStateModeSnapshot().Pen.ModeSelect);
					bar.barState.drawAttributeBar.penTypeMenuOpen = true;
					if (!run("PenMenu") || !bar.barState.drawAttributeBar.penTypeMenuOpen)
						return Fail("pen menu did not open");
					bar.barState.drawAttributeBar.penTypeMenuOpen = false;
					if (!run("PenMenuClose")) return false;
					bar.barState.drawAttributeBar.colorPickerOpen = true;
					if (!run("PickerOpen") || !move(!left_, false, "PickerFlip")) return false;
					bar.barState.drawAttributeBar.colorPickerOpen = false;
					bar.barState.drawAttribute = false;
					if (!run("DrawClose")) return false;
					bar.barState.moreExpanded = true;
					if (!run("MoreOpen") || !move(!left_, true, "MoreFlip")) return false;
					const auto beforeTurn = target.width;
					if (!move(left_, true, "MoreTurn")) return false;
					if (target.width > beforeTurn) return Fail("More turn exceeded existing backing width");
					bar.barState.moreExpanded = false;
					if (!run("MoreClose")) return false;
					(void)ChangeStateModeToEraser();
					if (!run("SelectEraser")) return false;
					bar.barState.eraserAttribute = bar.barState.eraserSensitivityOpen = true;
					if (!run("EraserOpen") || !move(left_, false, "EraserFlip")
						|| !move(!left_, false, "EraserTurn")) return false;
					bar.barState.eraserAttribute = bar.barState.eraserSensitivityOpen = false;
					if (!run("EraserClose")) return false;
					(void)ChangeStateModeToShape();
					if (!run("SelectShape")) return false;
					bar.barState.geometryAttribute = true;
					if (!run("ShapeOpen") || !move(!left_, true, "ShapeFlip")
						|| !move(left_, true, "ShapeTurn")) return false;
					bar.barState.geometryAttribute = false;
					if (!run("ShapeClose")) return false;
					std::fprintf(stderr,"[BarPanelCapacity] case=%s grows=%u shrinks=%u lateGrowth=%d\n",
						caseName_.c_str(), grows, shrinks, lateGrowth);
					return !lateGrowth || Fail("growth after first committed frame of fixed segment");
				}
				// 图形走已呈现命中和生产按钮回调。按帧时钟还原上一次有效切换距今多久，
				// 避免 WARP 实际耗时改变双击合并结果，也不向下一组夹具遗留合并状态。
				Clock::time_point lastToggle{};
				const auto clickGeometry = [&]()
				{
					const auto* button = bar.barButtonSet.preset[static_cast<int>(BarButtonPresetEnum::Geometry)];
					if (!button) return Fail("geometry button missing");
					const double zoom = bar.BottomDockPresentedSnapshot().zoom;
					const auto& box = button->button;
					const auto bounds = bar.BottomDockBodyVisualBounds({
						static_cast<LONG>(std::lround(box.inhX * zoom)), static_cast<LONG>(std::lround(box.inhY * zoom)),
						static_cast<LONG>(std::lround((box.inhX + box.w.val) * zoom)),
						static_cast<LONG>(std::lround((box.inhY + box.h.val) * zoom)) });
					const auto hit = HitPresentedLayoutButtonForTest({
						(bounds.left + bounds.right) / 2, (bounds.top + bounds.bottom) / 2 });
					if (hit.get() != button) return Fail("geometry button center missed presented layout");
					const bool wasOpen = bar.barState.geometryAttribute;
					auto& toggles = Access::Toggles(bar);
					const auto saved = std::exchange(toggles, BarToggleClickCoalescer{});
					if (lastToggle != Clock::time_point{})
						(void)toggles.TryBegin(BarToggleChannel::GeometryAttribute, Clock::now() - (frameTime_ - lastToggle));
					const bool dispatched = bar.DispatchButtonAction(*hit);
					toggles = saved;
					if (!dispatched || GetStateModeSnapshot().StateModeSelect != StateModeSelectEnum::IdtShape)
						return Fail("geometry button did not select shape tool");
					if (bar.barState.geometryAttribute != wasOpen) lastToggle = frameTime_;
					bar.UpdateRendering(true);
					return true;
				};
				if (geometry)
				{
					const auto select = frameTime_;
					if (!clickGeometry()) return false;
					for (unsigned i = 0; frameTime_ < select + 221ms; ++i)
					{
						if (!step("SelectGeometry", i)) return false;
						if (bar.barState.geometryAttribute || bar.geometryAttribute.PresentationSnapshot().visible
							|| !IsBarWindowRectEmpty(bar.geometryAttribute.CapacityBounds()) || grows || shrinks)
							return Fail("tool selection reserved hidden geometry panel");
					}
					frameTime_ = select + 221ms;
				}
				const auto transition = [&](const char* phase, bool open, bool menu)
				{
					const auto previous = committed;
					if (recall)
					{
						// 无画布历史时只注入已受理的撤回事件，避免真实命令和墙钟自动关窗干扰帧时间。
						std::scoped_lock lock(bar.recallChromeMutex);
						bar.recallChrome = ApplyRecallChromeEvent(bar.recallChrome,
							open ? RecallChromeEvent::UndoClick : RecallChromeEvent::IdleElapsed);
					}
					else if (eraser)
					{
						bar.barState.eraserAttribute = open;
						bar.barState.eraserSensitivityOpen = menu;
					}
					else if (geometry)
					{
						if (!clickGeometry() || bar.barState.geometryAttribute != open)
							return Fail("geometry toggle did not change the target");
					}
					else bar.barState.moreExpanded = open;
					if (!geometry) bar.UpdateRendering(false);
					for (unsigned i = 0; i < 180; ++i)
					{
						if (!step(phase, i)) return false;
						if (i == 0 && geometry && open && (IsBarWindowRectEmpty(bar.geometryAttribute.MotionBounds())
							|| IsBarWindowRectEmpty(bar.geometryAttribute.CapacityBounds())))
							return Fail("first geometry frame omitted the opening motion");
						if (i == 0 || lastResult_ != Pipeline::FrameResult::Idle) continue;
						const auto eraserFrame = bar.eraserAttribute.PresentationSnapshot();
						const bool visible = eraser ? eraserFrame.panelVisible
							: recall ? bar.recallAttribute.PresentationSnapshot().panelVisible
							: geometry ? bar.geometryAttribute.PresentationSnapshot().visible
							: bar.shapeMap[BarUISetShapeEnum::MorePanel]->pct.val > .01;
						if (previous == committed || visible != open || (eraser && eraserFrame.menuVisible != menu))
							return Fail("requested panel state was not presented");
						if (geometry && (!IsBarWindowRectEmpty(bar.geometryAttribute.MotionBounds())
							|| !IsBarWindowRectEmpty(bar.geometryAttribute.CapacityBounds())))
							return Fail("settled geometry retained motion bounds");
						return true;
					}
					return Fail("panel animation did not settle");
				};
				const auto initialWindowGrows = windowGrows;
				if (!transition("Open", true, false)) return false;
				if (windowGrows != initialWindowGrows + 1) return Fail("cold open did not expand window once");
				const unsigned parentGrows = grows;
				if (eraser && !transition("Menu", true, true)) return false;
				const auto peak = target;
				const auto expandedHeight = window.size.cy;
				const unsigned coldGrows = grows;
				if (parentGrows > 1 || coldGrows - parentGrows > 1 || shrinks)
					return Fail("repeated target changes within a fixed opening segment");
				if (!transition("Close", false, false)) return false;
				const auto closed = window.size;
				if (closed.cy >= expandedHeight) return Fail("closing panel did not reduce the viewport");

				// 以最后成功收窗帧计时，保留上次的旧期限，验证再次开合后它不会提前回收。
				Clock::time_point firstClose{};
				// 4K 更多面板连续开合十轮，覆盖多个已失效的回收期限。
				const unsigned repeats = !compact && more && scale_ == 2.0 ? 9 : 1;
				for (unsigned cycle = 0; cycle < repeats; ++cycle)
				{
					firstClose = committed;
					// 最后一轮在旧期限恰好到达时重开，业务几何应优先于回收。
					frameTime_ = firstClose + (cycle == 8 ? 5000ms : recall ? 1530ms : eraser ? 356ms : 304ms);
					const auto beforeReopen = windowGrows;
					if (!transition("Reopen", true, false)) return false;
					if (windowGrows != beforeReopen + 1) return Fail("warm open did not expand window once");
					if ((eraser && !transition("ReopenMenu", true, true))
						|| !transition("Reclose", false, false)) return false;
					if (grows != coldGrows || shrinks) return Fail("repeated opening changed capacity");
				}
				const auto lastClose = committed;
				if (repeats == 1)
				{
					frameTime_ = firstClose + 5s;
					if (!step("StaleDeadline", 0)) return false;
				}
				else
				{
					// 同尺寸刷新必须真实提交，且不能滚动延长首次成功收窗的保留期。
					for (unsigned i = 1; i < 50; ++i)
					{
						frameTime_ = lastClose + i * 100ms;
						bar.frameSignals.renderOnceFlag.store(true);
						if (!step("Refresh", i) || !presentedUlw_) return Fail("missing same-size refresh");
					}
				}
				frameTime_ = lastClose + 4999ms;
				if (!step("BeforeDeadline", 0)) return false;
				if (grows != coldGrows || shrinks) return Fail("warm cycle did not reuse the backing");

				// 真实主栏交互泵先消费渲染端发布的期限，再用同一时刻驱动离屏提交。
				frameTime_ = lastClose + 5s;
				if (!compact && !PumpBarCapacityDeadlineForTest(bar, frameTime_))
					return Fail("worker missed the published capacity deadline");
				if (!step("Deadline", 0)) return false;
				std::fprintf(stderr,
					"[BarPanelCapacity] case=%s initial=%ux%u peak=%ux%u closedWindow=%ldx%ld final=%ux%u grows=%u shrinks=%u\n",
					caseName_.c_str(), baseline.width, baseline.height, peak.width, peak.height,
					closed.cx, closed.cy, target.width, target.height, grows, shrinks);
				// 启动基线可能含取整或动画余量。按基线已达门槛则必须回收，实际回收也要满足收益条件。
				const auto worthwhile = [&](D2D1_SIZE_U size)
				{
					const auto large = static_cast<std::uint64_t>(peak.width) * peak.height;
					const auto capacityPixelCount = static_cast<std::uint64_t>(size.width) * size.height;
					return large > capacityPixelCount * 2 && large - capacityPixelCount >= 262144;
				};
				const bool requireShrink = !compact || worthwhile(baseline);
				if (!coldGrows || grows != coldGrows || (requireShrink && shrinks != 1)
					|| (shrinks && !worthwhile(target))
					|| window.size.cx != closed.cx || window.size.cy != closed.cy)
					return Fail("unexpected delayed shrink or closed viewport");
				frameTime_ = lastClose + 5001ms;
				if (!step("AfterDeadline", 0)) return false;
				if (presentedUlw_ || lastResult_ != Pipeline::FrameResult::Idle)
					return Fail("capacity maintenance did not return to idle");
				if (geometry && !compact && scale_ == 1.25)
				{
					// 160–220 ms 的手测节奏中，合并掉的点击仍属于原段。按真实目标改向重置段号。
					if (!clickGeometry() || !bar.barState.geometryAttribute) return Fail("rapid open failed");
					unsigned frame = 0, changes = 0;
					double peakScale = 0;
					for (const auto interval : { 160ms, 176ms, 208ms, 192ms, 220ms, 160ms, 192ms, 176ms })
					{
						const auto next = frameTime_ + interval;
						while (frameTime_ < next)
						{
							if (!step("RapidGeometry", frame++)) return false;
							const auto shape = bar.geometryAttribute.PresentationSnapshot();
							if (shape.visible) peakScale = (std::max)(peakScale, shape.pose.scale);
						}
						frameTime_ = next;
						const bool wasOpen = bar.barState.geometryAttribute;
						if (!clickGeometry()) return false;
						if (bar.barState.geometryAttribute != wasOpen) { ++changes; frame = 0; }
					}
					if (changes != 4 || !bar.barState.geometryAttribute || peakScale <= 1.0)
						return Fail("rapid geometry input did not exercise coalescing and reversal");
					for (unsigned i = 0; i < 180; ++i)
					{
						if (!step("RapidSettle", frame++)) return false;
						if (lastResult_ == Pipeline::FrameResult::Idle) break;
					}
					const auto shape = bar.geometryAttribute.PresentationSnapshot();
					if (lastResult_ != Pipeline::FrameResult::Idle || !shape.visible || !shape.acceptsInput || shape.paletteVisible)
						return Fail("geometry panel not ready for palette input");
					const auto swatch = shape.items[GeometryColorButton];
					ExMessage message{};
					message.x = static_cast<short>(std::lround(EraserRectCenterX(swatch) * shape.zoom));
					message.y = static_cast<short>(std::lround(EraserRectCenterY(swatch) * shape.zoom));
					bool accepted = false;
					for (const auto type : { WM_LBUTTONDOWN, WM_LBUTTONUP })
					{
						message.message = static_cast<USHORT>(type);
						message.lbutton = type == WM_LBUTTONDOWN;
						if (!bar.geometryAttribute.Pointer(bar, message, false, false, &accepted))
							return Fail("palette trigger missed presented geometry");
					}
					if (!accepted) return Fail("palette trigger rejected");
					for (unsigned i = 0; i < 180; ++i)
					{
						if (!step("Palette", i)) return false;
						if (i == 0 && (IsBarWindowRectEmpty(bar.geometryAttribute.MotionBounds())
							|| IsBarWindowRectEmpty(bar.geometryAttribute.CapacityBounds())))
							return Fail("first palette frame omitted the opening motion");
						if (lastResult_ == Pipeline::FrameResult::Idle) break;
					}
					const auto palette = bar.geometryAttribute.PresentationSnapshot();
					if (lastResult_ != Pipeline::FrameResult::Idle || !palette.paletteVisible || !palette.hits[GeometrySwatchBegin].enabled
						|| !IsBarWindowRectEmpty(bar.geometryAttribute.CapacityBounds()))
						return Fail("geometry palette did not settle");
					if (!transition("CloseWithPalette", false, false)
						|| bar.geometryAttribute.PresentationSnapshot().paletteVisible)
						return Fail("closing geometry left the palette visible");
				}
				if (repeats > 1)
				{
					// 开场只预约本段的回弹，峰值处实际反向才扩大窗口，位图已经包含一次反向余量。
					bar.barState.moreExpanded = true;
					bar.UpdateRendering(false);
					double peakProgress = 0;
					for (unsigned i = 0; i < 60; ++i)
					{
						if (!step("ReverseOpen", i)) return false;
						const auto progress = bar.morePanel.Geometry();
						if (progress < peakProgress) break;
						peakProgress = progress;
					}
					const auto openPeak = window.size.cy;
					if (peakProgress <= 1 || !transition("ReverseClose", false, false)
						|| firstHeight <= openPeak || grows != coldGrows + 1
						|| !transition("BusyOpen", true, false)) return Fail("missing More reversal at overshoot");
					bar.barState.moreExpanded = false;
					bar.UpdateRendering(false);
					const auto start = frameTime_;
					const auto beforeBusy = windowShrinks;
					for (unsigned i = 0; i <= 65; ++i)
					{
						frameTime_ = start + i * 100ms;
						bar.frameSignals.renderOnceFlag.store(true);
						if (!step("BusyClose", i) || !presentedUlw_) return Fail("missing busy close frame");
						if (windowShrinks != beforeBusy || window.size.cy < expandedHeight || shrinks != 1
							|| grows != coldGrows + 1 || PumpBarCapacityDeadlineForTest(bar, committed))
							return Fail("continuous redraw settled window or reclaimed backing before idle");
					}
					// 拒收首次休眠末帧，成功快照与回收期限都必须等完整重试后才能推进。
					failNextPresent_ = true;
					if (!step("BusyReject", 0) || failNextPresent_ || !attemptedUlw_ || presentedUlw_
						|| attemptedUlw_->size.cy != closed.cy || observedFailureSerialHolds_ != 1
						|| PumpBarCapacityDeadlineForTest(bar, frameTime_ + 5s))
						return Fail("rejected final frame advanced busy close");
					Clock::time_point settled{};
					for (unsigned i = 0; i < 180; ++i)
					{
						if (!step("BusySettle", i)) return false;
						if (settled == Clock::time_point{} && windowShrinks != beforeBusy) settled = committed;
						if (windowShrinks != beforeBusy && lastResult_ == Pipeline::FrameResult::Idle) break;
					}
					if (windowShrinks != beforeBusy + 1 || window.size.cy != closed.cy || window.size.cx != closed.cx
						|| shrinks != 1 || verifyFullReplacementRetry_ || lastResult_ != Pipeline::FrameResult::Idle)
						return Fail("busy close did not settle once on idle retry");
					frameTime_ = settled + 4999ms;
					if (PumpBarCapacityDeadlineForTest(bar, frameTime_) || !step("BusyBeforeDeadline", 0)
						|| shrinks != 1 || presentedUlw_) return Fail("busy close deadline started before acceptance");
					frameTime_ = settled + 5s;
					if (!PumpBarCapacityDeadlineForTest(bar, frameTime_) || !step("BusyDeadline", 0)
						|| shrinks != 2 || grows != coldGrows + 1 || windowShrinks != beforeBusy + 1
						|| window.size.cx != closed.cx || window.size.cy != closed.cy)
						return Fail("busy close did not reclaim only the backing after five seconds");
					frameTime_ = settled + 5001ms;
					if (!step("BusyAfterDeadline", 0) || presentedUlw_ || lastResult_ != Pipeline::FrameResult::Idle)
						return Fail("busy close maintenance did not return to idle");

					// 另开合一次，在到期维护已切换位图后拒收，复用上轮正常回收的实际尺寸作对照。
					const auto compactTarget = target;
					if (!transition("MaintenanceOpen", true, false) || !transition("MaintenanceClose", false, false))
						return false;
					const auto priorWindow = window;
					const auto priorShrinks = shrinks;
					const auto priorSnapshot = bar.BottomDockPresentedSnapshot();
					const auto* draw = bar.barButtonSet.preset[static_cast<int>(BarButtonPresetEnum::Draw)];
					if (!draw || target.height <= compactTarget.height || window.size.cx != closed.cx || window.size.cy != closed.cy)
						return Fail("maintenance rejection needs a closed window with retained backing");
					const double hitX = draw->button.inhX + draw->button.w.val / 2.0;
					const double hitY = draw->button.inhY + draw->button.h.val / 2.0;
					if (!bar.HitTestPresentedButton(*draw, hitX, hitY)) return Fail("missing pre-maintenance hit");
					const auto sameWindow = [&](const WorkspaceCenteringUlw& sample)
					{
						return sample.destination.x == priorWindow.destination.x && sample.destination.y == priorWindow.destination.y
							&& sample.size.cx == priorWindow.size.cx && sample.size.cy == priorWindow.size.cy;
					};
					frameTime_ = committed + 5s;
					if (!PumpBarCapacityDeadlineForTest(bar, frameTime_) || !step("MaintenanceReject", 0, true)
						|| failNextPresent_ || !attemptedUlw_ || presentedUlw_ || lastResult_ != Pipeline::FrameResult::Retry
						|| !verifyFullReplacementRetry_ || bar.BottomDockPresentedSnapshot().serial != priorSnapshot.serial)
						return Fail("rejected maintenance advanced the successful snapshot or skipped retry");
					if (target.width != compactTarget.width || target.height != compactTarget.height || shrinks != priorShrinks + 1)
						return Fail("rejected maintenance did not retain the new compact backing");
					if (!sameWindow(*attemptedUlw_) || !bar.HitTestPresentedButton(*draw, hitX, hitY))
						return Fail("rejected maintenance moved or resized the window or lost the hit");
					const auto retrySource = attemptedUlw_->source;
					if (!step("MaintenanceRetry", 0) || !presentedUlw_ || !window.fullReplacement
						|| verifyFullReplacementRetry_ || bar.BottomDockPresentedSnapshot().serial <= priorSnapshot.serial)
						return Fail("maintenance retry did not commit a full replacement");
					if (target.width != compactTarget.width || target.height != compactTarget.height || shrinks != priorShrinks + 1
						|| window.source.x != retrySource.x || window.source.y != retrySource.y)
						return Fail("maintenance retry changed the compact backing or source");
					if (!sameWindow(window) || !bar.HitTestPresentedButton(*draw, hitX, hitY))
						return Fail("maintenance retry moved or resized the window or lost the hit");
					// 全脏恢复会重新武装休眠末帧。该帧可以提交，但不能再次换图、调整窗口或启动回收。
					if (!step("MaintenanceSettle", 0) || !sameWindow(window) || target.width != compactTarget.width
						|| target.height != compactTarget.height || shrinks != priorShrinks + 1
						|| PumpBarCapacityDeadlineForTest(bar, frameTime_ + 5s))
						return Fail("maintenance recovery changed the surface or armed another deadline");
					if (!step("MaintenanceIdle", 0) || attemptedUlw_ || lastResult_ != Pipeline::FrameResult::Idle)
						return Fail("maintenance retry did not return to idle");
				}
				if (repeats > 1 || (compact && more))
				{
					StatusIndicatorSpec indicator;
					indicator.key = 0xDA00000000000042ULL;
					indicator.text = L"状态";
					const auto before = grows;
					PublishStatusIndicator(indicator);
					for (unsigned i = 0; i < 60; ++i)
						if (!step("Indicator", i)) return false;
					if (!StatusIndicatorCount() || IsBarWindowRectEmpty(bar.statusIndicator.Bounds())
						|| grows > before + 1) return Fail("indicator missing or repeated growth");
					RetireStatusIndicator(indicator.key);
					if (!Settle()) return false;
				}
				return true;
			}

			int Run()
			{
				if (negativeOrigin_)
				{
					const auto actual = Inkeys::Display::GetSnapshot();
					if (actual && actual->Primary())
					{
						std::fprintf(stderr,
							"[UI3WorkspaceCentering] case=%s result=SKIP reason=real-display-service\n",
							caseName_.c_str());
						return 0;
					}
				}
				if (!Initialize()) return failures_;
				if (!RunFreezeHideTransition()) return failures_;
				if (!RunPhase("DesktopToPpt", [&] { workspaceScope_->Set(WorkspaceScene::Presentation); PublishPptSession(1, true, nullptr); }, true, true)) return failures_;
				if (!RunPhase("LeavePpt", [&] { workspaceScope_->Set(WorkspaceScene::Desktop); PublishPptSession(1, false, nullptr); }, true)) return failures_;
				if (!Settle()) return failures_;
				if (!CheckParkedPhase("DesktopToWhiteboard", WorkspaceScene::Whiteboard, 52)) return failures_;
				if (!CheckParkedPhase("LeaveWhiteboard", WorkspaceScene::Desktop, 52)) return failures_;
				if (!RunPhase("DesktopToPptBeforeSwitch", [&] { workspaceScope_->Set(WorkspaceScene::Presentation); PublishPptSession(1, true, nullptr); }, true)) return failures_;
				if (!Settle()) return failures_;
				if (!CheckParkedPhase("PptToWhiteboard", WorkspaceScene::Whiteboard, 52)) return failures_;
				if (!CheckParkedPhase("WhiteboardToPpt", WorkspaceScene::Presentation, 52)) return failures_;
				if (!CheckParkedPhase("RapidSettledPptToWhiteboard", WorkspaceScene::Whiteboard, 6)
					|| !CheckParkedPhase("RapidSettledWhiteboardToPpt", WorkspaceScene::Presentation, 6)) return failures_;
				if (!RunPhase("FinalLeavePpt", [&] { workspaceScope_->Set(WorkspaceScene::Desktop); PublishPptSession(1, false, nullptr); }, true)) return failures_;
				if (!RunRapidReverse() || !RunRestoreAnimationsOff() || !RunEntryPolicyMatrix()
					|| !RunProgrammaticRigidity()) return failures_;
				std::fprintf(stderr, "[UI3WorkspaceCentering] case=%s complete failures=%d\n",
					caseName_.c_str(), failures_);
				return failures_;
			}


			int RunPerformance(unsigned cycles, unsigned run, const std::filesystem::path& directory,
				std::ofstream& summary, bool svgTimingEnabled)
			{
				if (!Initialize()) return failures_;
				struct SvgFrame
				{
					Ui3SvgStageTimings timing;
					std::int64_t frameTicks = 0;
					unsigned phase = 0;
					bool observationUnchanged = true;
				};
				// 固定上界、owner唯一写；结束join后才写盘，不把验真probe当计量开关。
				std::vector<SvgFrame> svgFrames(svgTimingEnabled ? 32768 : 0);
				unsigned svgTimingDropped = 0;
				struct Transition { unsigned phase = 0, begin = 0, end = 0; };
				constexpr std::array<const char*, 6> names{
					"DesktopToPpt", "PptToDesktop", "DesktopToWhiteboard",
					"WhiteboardToPpt", "PptToWhiteboard", "WhiteboardToDesktop" };
				std::vector<Transition> transitions;
				transitions.reserve(cycles * names.size());
				Pipeline::Scheduler scheduler;
				if (!scheduler.ConfigureRawCapture(32768)) return Fail("raw capture allocation failed"), failures_;
				std::atomic_bool complete = false;
				unsigned ordinal = 0, phase = 0;
				Workload workload = Workload::Main;
				auto phaseStart = Clock::now();
				bool begin = true, returning = false;
				auto board = std::make_unique<BarUISetClass>(BarInstancePolicy::Whiteboard());
				InitializeUI(*board);
				board->barButtonSet.PresetInitialization();
				board->barButtonSet.RegisterBuiltInComponents();
				board->barButtonSet.Load();
				board->barState.fold = false;
				board->barState.widgetPosition.mainBar = true;
				const SIZE client{monitor_.bounds.right-monitor_.bounds.left,monitor_.bounds.bottom-monitor_.bounds.top};
				FrameTarget boardStorage(FrameTargetKind::PlainBitmap);
				std::vector<ExternalCommit> receipts;
				receipts.reserve(32768);
				// 与 Initialize 中已结算的桌面容量一致，先经真实展开/收起绘制建立白板块的高水位。
				const bool animation = UiAnimationEnabled;
				UiAnimationEnabled = false;
				for (bool open : {true,false})
				{
					board->barState.drawAttribute = open;
					board->PublishExternalRenderSnapshot();
					auto result = PaintWhiteboardBenchmarkFrame(*board,boardStorage,
						{Pipeline::GetDeviceEpoch(),Pipeline::GetSharedAssets(),Clock::now()},client,scale_,receipts);
					if (result != Pipeline::FrameResult::Continue && result != Pipeline::FrameResult::Idle)
					{
						UiAnimationEnabled = animation;
						return Fail("whiteboard benchmark warmup failed"), failures_;
					}
				}
				UiAnimationEnabled = animation;
				receipts.clear();
				const auto setWorkspace = [&](Workload next, bool pptSession)
				{
					workload = next;
					workspaceScope_->Set(next == Workload::Ppt ? WorkspaceScene::Presentation
						: next == Workload::Whiteboard ? WorkspaceScene::Whiteboard : WorkspaceScene::Desktop);
					PublishPptSession(1,pptSession,nullptr);
					SetWhiteboardActive(next == Workload::Whiteboard);
					owner_->UpdateRendering(false);
				};
				// 业务意图、动画对象与分页快照都只在同一串行render owner上访问。
				bool registered = scheduler.Register(Pipeline::Client::Bar, [&](const Pipeline::FrameContext& frame)
				{
					++ordinal;
					SvgFrame* svgFrame = svgTimingEnabled && ordinal <= svgFrames.size() ? &svgFrames[ordinal - 1] : nullptr;
					if (svgTimingEnabled && !svgFrame) ++svgTimingDropped;
					SvgStageTimingScope svgTiming(svgFrame ? &svgFrame->timing : nullptr);
					auto* originalObservation = CurrentUi3SvgScope();
					if (svgFrame && originalObservation) ++failures_;
					if (svgFrame) { svgFrame->frameTicks = frame.frameTime.time_since_epoch().count(); svgFrame->phase = phase % 6; }
					if (begin)
					{
						phaseStart = frame.frameTime;
						const unsigned direction = phase % 6;
						returning = direction == 3 || direction == 5;
						if (!returning)
							setWorkspace(direction == 0 ? Workload::Ppt : direction == 1 ? Workload::Main : Workload::Whiteboard,
								direction == 0 || direction == 4);
						if (workload == Workload::Whiteboard)
						{
							// 入场后展开、退场前收起，测量全部落在仍可见的白板实例上。
							board->barState.drawAttribute = !returning;
							board->PublishExternalRenderSnapshot();
						}
						transitions.push_back({ phase % 6, ordinal, ordinal });
						scheduler.Request(Pipeline::PptPageMask());
						begin = false;
					}
					const auto previousDesktopSerial = owner_->BottomDockPresentedSnapshot().serial;
					attemptedUlw_.reset();
					auto result = mainFrame_(frame);
					if (workload == Workload::Whiteboard)
					{
						if (attemptedUlw_ || previousDesktopSerial != owner_->BottomDockPresentedSnapshot().serial
							|| result != Pipeline::FrameResult::Idle)
							result = Pipeline::FrameResult::DeviceLost;
						else if (const auto due = board->ExternalNextDue(); due <= frame.frameTime)
							result = PaintWhiteboardBenchmarkFrame(*board,boardStorage,frame,client,scale_,receipts);
						else if (due != UiNoDeadline) result = Pipeline::FrameResult::Continue;
					}
					if (svgFrame) svgFrame->observationUnchanged = CurrentUi3SvgScope() == originalObservation;
					transitions.back().end = ordinal;
					if (result == Pipeline::FrameResult::DeviceLost || rejectedMappingAttempts_)
					{
						++failures_; complete.store(true, std::memory_order_release); return Pipeline::FrameResult::Idle;
					}
					// 等真实动画落定；700ms只是场景间隔下限，不能以空Continue计有效提交。
					if (result == Pipeline::FrameResult::Idle && frame.frameTime - phaseStart >= std::chrono::milliseconds(700))
					{
						if (returning)
						{
							returning = false;
							setWorkspace(phase % 6 == 3 ? Workload::Ppt : Workload::Main, phase % 6 == 3);
							scheduler.Request(Pipeline::PptPageMask());
							return Pipeline::FrameResult::Continue;
						}
						if (++phase == cycles * names.size())
						{
							complete.store(true, std::memory_order_release); return Pipeline::FrameResult::Idle;
						}
						begin = true;
					}
					return Pipeline::FrameResult::Continue;
				});
				for (unsigned index = 0; index < PageClients.size(); ++index)
				{
					const LONG x = index % 2 ? 1500 : 0, y = index < 2 ? 950 : 450;
					const auto page = Pages::CreatePageControlOffscreenRenderCallback(index, [&]
					{
						auto snapshot = PageSnapshot(workload, 0);
						snapshot.whiteboard.menu = 0;
						return snapshot;
					}, RECT{ x, y, x + static_cast<LONG>((index < 2 ? 305 : 80) * scale_),
						y + static_cast<LONG>((index < 2 ? 80 : 240) * scale_) }, static_cast<float>(scale_), ReceivePresentation);
					registered &= scheduler.Register(PageClients[index], page);
				}
				const bool started = registered && scheduler.Start([](Clock::time_point now)
					{ return Pipeline::FrameContext{ Pipeline::GetDeviceEpoch(), Pipeline::GetSharedAssets(), now }; });
				if (started)
				{
					scheduler.Request(Pipeline::Mask(Pipeline::Client::Bar));
					const auto deadline = Clock::now() + std::chrono::seconds(cycles * 12 + 30);
					while (!complete.load(std::memory_order_acquire) && Clock::now() < deadline)
						std::this_thread::sleep_for(std::chrono::milliseconds(20));
				}
				scheduler.Stop();
				const auto raw = scheduler.TakeRawCapture();
				if (!started || !complete.load() || !raw || !raw->sealed || raw->callbackDropped || raw->batchDropped || raw->invalidCallbacks || raw->invalidBatches)
					return Fail("transition run incomplete or capture dropped"), failures_;
				const std::string stem = "transition-" + std::to_string(static_cast<unsigned>(scale_ * 100)) + "-" + std::to_string(run);
				WriteRaw(directory / stem, *raw, receipts);
				// 覆盖稳态基准的metadata标签，不能把固定120/600帧冒充本次转场负载。
				std::ofstream metadata(directory / (stem + "-metadata.json"));
				metadata << "{\"schemaVersion\":" << raw->schemaVersion << ",\"sealed\":" << raw->sealed
					<< ",\"clockPeriodNum\":" << raw->clockPeriodNum << ",\"clockPeriodDen\":" << raw->clockPeriodDen
					<< ",\"callbackDropped\":" << raw->callbackDropped << ",\"batchDropped\":" << raw->batchDropped
					<< ",\"activity\":\"six-directed-workspace-transitions\",\"whiteboardActivity\":\"open-panel-after-enter-close-before-return\",\"backend\":\"WARP\",\"nativeUlw\":false,\"freezeCovered\":false,\"nativeCoordinatorCovered\":false,\"freshCapacityCovered\":false,\"cycles\":" << cycles
					<< ",\"numericSvgTiming\":" << svgTimingEnabled << ",\"svgStageCount\":" << Ui3SvgStageCount << ",\"svgTimingDropped\":" << svgTimingDropped << "}\n";
				if (svgTimingEnabled)
				{
					std::ofstream svgCsv(directory / (stem + "-svg.csv"));
					svgCsv << "batch,ordinal,phase,frame_ticks,committed,clock_reads,parse_calls,parse_ms,raster_calls,raster_ms,upload_calls,upload_ms,draw_calls,draw_ms,observation_unchanged\n";
					unsigned matched = 0;
					for (const auto& row : raw->callbacks)
					{
						if (row.client != Pipeline::Client::Bar) continue;
						if (matched >= ordinal || matched >= svgFrames.size()) { ++failures_; break; }
						const auto& svg = svgFrames[matched++];
						if (svg.frameTicks != row.frameTimeTicks || !svg.observationUnchanged) ++failures_;
						svgCsv << row.batchSerial << ',' << matched << ',' << names[svg.phase] << ',' << svg.frameTicks
							<< ',' << (row.frame.presentCommitted || FindExternalCommit(receipts,row) != nullptr) << ',' << svg.timing.clockReads;
						for (unsigned stage = 0; stage < Ui3SvgStageCount; ++stage)
							svgCsv << ',' << svg.timing.calls[stage] << ',' << svg.timing.elapsedMs[stage];
						svgCsv << ',' << svg.observationUnchanged << '\n';
					}
					if (svgTimingDropped || matched != ordinal || !svgCsv) ++failures_;
				}
				std::ofstream phases(directory / (stem + "-phases.csv"));
				phases << "phase,begin_batch,end_batch\n";
				for (const auto& transition : transitions)
					phases << names[transition.phase] << ',' << transition.begin << ',' << transition.end << '\n';
				for (unsigned direction = 0; direction < names.size(); ++direction)
				{
					std::vector<double> batches, callbacks, draws, getdc, intervals, compute;
					unsigned commits = 0, resizing = 0;
					for (const auto& transition : transitions)
					{
						if (transition.phase != direction) continue;
						const ExternalCommit* previousBoard = nullptr;
						unsigned boardCommits = 0;
						std::int64_t previousCommit = 0;
						std::uint64_t previousSuccess = 0, previousEpoch = 0, previousGeneration = 0;
						SIZE previousSize[2]{};
						unsigned transitionResizes = 0;
						for (const auto& row : raw->callbacks)
						{
							if (row.client != Pipeline::Client::Bar || row.batchSerial < transition.begin || row.batchSerial > transition.end) continue;
							if (row.frame.presentFailed || row.frame.callbackException) ++failures_;
							const auto* external = FindExternalCommit(receipts,row);
							if (!external && !row.frame.presentCommitted) { previousCommit = 0; continue; }
							const auto ticks = external ? external->commitTicks : row.frame.barCommitTicks;
							if ((!external && row.barCommitStatus != Pipeline::BarCommitStampStatus::Valid) || !row.validTime
								|| (external && (row.frame.hasBarCommitStamp || external->epoch != row.contextEpoch))
								|| row.contextEpoch != row.frame.epoch || ticks <= row.startTicks || ticks > row.endTicks)
								{ ++failures_; previousCommit = 0; continue; }
							++commits;
							if (external)
							{
								++boardCommits;
								if (previousBoard && external == previousBoard + 1 && previousBoard->epoch == external->epoch)
									intervals.push_back(Milliseconds(*raw, ticks - previousBoard->commitTicks));
								previousBoard = external;
							}
							else if (previousCommit && row.hasPreviousTrueBarCommit && row.previousTrueBarCommitTicks == previousCommit
								&& row.barSuccessSerial == previousSuccess + 1 && row.contextEpoch == previousEpoch
								&& row.callbackGeneration == previousGeneration)
								intervals.push_back(Milliseconds(*raw, ticks - previousCommit));
							previousCommit = external ? 0 : ticks;
							previousSuccess = row.barSuccessSerial; previousEpoch = row.contextEpoch; previousGeneration = row.callbackGeneration;
							callbacks.push_back(Milliseconds(*raw, row.endTicks - row.startTicks));
							const auto& batch = raw->batches[row.batchSerial - 1];
							if (batch.frameTimeTicks != row.frameTimeTicks) ++failures_;
							batches.push_back(Milliseconds(*raw, batch.endTicks - batch.beginTicks));
							compute.push_back(ComputeMilliseconds(row.frame));
							draws.push_back(row.frame.stageMs[static_cast<unsigned>(Pipeline::FrameStage::Draw)]);
							getdc.push_back(row.frame.stageMs[static_cast<unsigned>(Pipeline::FrameStage::GetDC)]);
							auto& size = previousSize[external ? 1 : 0];
							if (size.cx && (size.cx != row.frame.targetSize.cx || size.cy != row.frame.targetSize.cy)) { ++resizing; ++transitionResizes; }
							size = row.frame.targetSize;
						}
						if (direction >= 2 && boardCommits < 2) ++failures_;
						// 首次pending placement在第二帧才建立真实显示目标，允许该次明确重定向增长一次。
						const unsigned allowed = transition.begin == 1 ? 1u : 0u;
						if (transitionResizes > allowed)
						{
							++failures_;
							std::fprintf(stderr,"[UI3TransitionPerf] FAIL repeated target growth direction=%s count=%u allowed=%u\n",
								names[direction],transitionResizes,allowed);
						}
					}
					if (!commits || intervals.empty()) ++failures_;
					summary << scale_ << ',' << run << ',' << names[direction] << ',' << cycles << ',' << commits << ','
						<< Quantile(batches,.95) << ',' << Quantile(batches,.99) << ',' << Quantile(callbacks,.95) << ','
						<< Quantile(compute,.95) << ',' << Quantile(draws,.95) << ',' << Quantile(getdc,.95) << ','
						<< Quantile(intervals,.95) << ',' << Quantile(intervals,.99) << ',' << resizing << ',' << failures_ << '\n';
					std::fprintf(stderr, "[UI3TransitionPerf] scale=%.2f run=%u %s commits=%u batchP95=%.3f getdcP95=%.3f intervalP95=%.3f resize=%u\n",
						scale_, run, names[direction], commits, Quantile(batches,.95), Quantile(getdc,.95), Quantile(intervals,.95), resizing);
				}
				summary.flush();
				return failures_;
			}

			int RunFoldedCapacity()
			{
				using namespace std::chrono_literals;
				caseName_ += "-folded-capacity";
				DesktopBarInstance().barStyle.requestedSizeMode = static_cast<int>(BarSizeMode::Large);
				if (!Initialize(1, scale_ == 2.0)) return failures_;
				auto& bar = *owner_;
				for (unsigned pass = 0; pass < 2; ++pass)
				{
					bar.barState.fold = true;
					bar.ClearBottomDockCenterForFold();
					bar.UpdateRendering(false);
					if (!Settle()) return failures_;
					if (!pass && scale_ == 1.5)
					{
						Access::CenterFolded(bar);
						bar.UpdateRendering(false);
						if (!Settle()) return failures_;
						if (std::abs(bar.BottomDockPresentedSnapshot().mainCenterScreenX - 960) > 2)
							return Fail("folded click did not start at monitor center");
					}
					frameTime_ += pass ? 1100ms : 6000ms;
					if (!Settle()) return failures_;
					// 生产 Seek 在 Down 就冻结拖动表面，须从按下前开始数实际位图变化。
					const auto baseline = bar.specTarget.PixelSize();
					auto previous = baseline;
					unsigned grows = 0, lateWindow = 0, committed = 0;
					SIZE window{};
					const bool sequence = RunUi3BottomDockInteractionSequence(bar, [&](const char* phase, POINT)
					{
						if (!Step(phase, nullptr, 0, false)) return false;
						const auto target = bar.specTarget.PixelSize();
						if (target.width > previous.width || target.height > previous.height) ++grows;
						previous = target;
						if (!presentedUlw_ || bar.BottomDockPresentedSnapshot().dragActive
							|| std::string_view(phase) == "Begin") return true;
						const auto next = presentedUlw_->size;
						if (committed && (next.cx > window.cx || next.cy > window.cy))
						{
							++lateWindow;
							std::fprintf(stderr, "[UI3FoldedCapacity] phase=%s step=%u previous=%ldx%ld next=%ldx%ld x=%ld\n",
								phase, committed, window.cx, window.cy, next.cx, next.cy, presentedUlw_->destination.x);
						}
						window = next;
						++committed;
						return true;
					}, 0.5, [](HWND, int, int) -> BOOL { return TRUE; }, {}, {}, true);
					std::fprintf(stderr, "[UI3FoldedCapacity] case=%s pass=%u start=%ux%u end=%ux%u grows=%u lateWindow=%u commits=%u\n",
						caseName_.c_str(), pass, baseline.width, baseline.height, previous.width, previous.height,
						grows, lateWindow, committed);
					if (!sequence || bar.barState.fold || committed < 2 || lastResult_ != Pipeline::FrameResult::Idle
						|| grows > (pass ? 0u : 1u) || lateWindow)
						Fail("folded click exceeded its expansion budget");
				}
				return failures_;
			}

			// 收纳：停靠基线、截断线、任务栏交错、中途反向、光位与资源分配。
			int RunStow(bool compact)
			{
				caseName_ += compact ? "-stow-compact" : "-stow-large";
				DesktopBarInstance().barStyle.requestedSizeMode = static_cast<int>(compact ? BarSizeMode::Compact : BarSizeMode::Large);
				if (!Initialize(1)) return failures_;
				auto& bar = *owner_;
				if (!Settle()) return failures_;
				frameTime_ += std::chrono::seconds(6);
				if (!Settle()) return failures_;
				// 离屏回调没有调度器诊断，直接数绘制器缓存里的凸起遮罩（变体键为负）。
				struct RendererProbe : UIRendering
				{
					static unsigned TabMasks(UIRendering& renderer)
					{
						unsigned count = 0;
						for (const auto& mask : renderer.*&RendererProbe::frameGeometryDiffuseMaskCache)
							count += mask.geometryVariantQuarter < 0;
						return count;
					}
				};
				unsigned long long generation = 200;
				const auto publish = [&](LONG dockTop)
				{
					// dockTop=0 表示没有任务栏垫底，停靠线退到屏幕底边以上 5 DIP。
					monitor_.workArea.bottom = dockTop ? dockTop : monitor_.bounds.bottom;
					monitor_.taskbar = {};
					monitor_.taskbar.edge = dockTop ? Inkeys::Display::TaskbarEdge::Bottom : Inkeys::Display::TaskbarEdge::Left;
					monitor_.taskbar.dockTopPx = dockTop;
					auto display = std::make_shared<Inkeys::Display::Snapshot>();
					display->generation = ++generation;
					display->monitors = { monitor_ };
					display->virtualBounds = monitor_.bounds;
					bar.PublishDisplaySnapshot(display);
				};
				const LONG taskbarTop = monitor_.bounds.bottom - static_cast<LONG>(std::lround(48 * scale_));
				publish(taskbarTop);
				if (!Settle()) return failures_;
				const auto docked = bar.BottomDockPresentedSnapshot();
				const double dockedY = docked.mainCenterScreenY;
				const double travel = 200.0 * scale_;
				if (!bar.PresentedStowHit().tab.visible || bar.PresentedStowHit().blocksBar) { (void)Fail("docked bar does not offer its stow tab"); return failures_; }
				double lastY = dockedY;
				unsigned backingChanges = 0;
				auto backing = bar.specTarget.PixelSize();
				RECT window{};
				double edgeCurrent = taskbarTop;
				const auto frame = [&](const char* phase, unsigned index, double edgeLimit)
				{
					if (!Step(phase, nullptr, index, false)) return false;
					const auto size = bar.specTarget.PixelSize();
					if (size.width != backing.width || size.height != backing.height)
					{
						std::fprintf(stderr, "[UI3Stow] case=%s phase=%s frame=%u backing=%ux%u->%ux%u\n", caseName_.c_str(), phase, index,
							backing.width, backing.height, size.width, size.height);
						++backingChanges; backing = size;
					}
					const auto snapshot = bar.BottomDockPresentedSnapshot();
					if (!std::isfinite(snapshot.mainCenterScreenY) || std::abs(snapshot.mainCenterScreenY - lastY) > travel * .35)
						return Fail("stow motion jumped between frames");
					lastY = snapshot.mainCenterScreenY;
					if (presentedUlw_)
					{
						window = { presentedUlw_->destination.x, presentedUlw_->destination.y,
							presentedUlw_->destination.x + presentedUlw_->size.cx, presentedUlw_->destination.y + presentedUlw_->size.cy };
						// 任务栏上不能出现任何主栏像素：窗口底边不得越过收起线。
						if (snapshot.stowOffsetPx != 0.0 && window.bottom > std::lround(edgeLimit))
						{
							std::fprintf(stderr, "[UI3Stow] case=%s phase=%s frame=%u bottom=%ld limit=%.1f\n", caseName_.c_str(), phase, index, window.bottom, edgeLimit);
							return Fail("stowed window crosses its clipping edge");
						}
					}
					const auto hit = bar.PresentedStowHit();
					// 关闭功能时主栏自行展开，凸起随之撤销，但移动中仍不接受主栏输入。
					if (snapshot.stowOffsetPx != 0.0 && (!hit.blocksBar
						|| (Inkeys::config.UI.Bar.Stow.Enable && !hit.tab.visible))) return Fail("moving bar lost its only entry or accepts bar input");
					return true;
				};
				const auto settle = [&](const char* phase, double edgeLimit)
				{
					for (unsigned i = 0; i < 180; ++i)
					{
						if (!frame(phase, i, edgeLimit)) return false;
						if (i && lastResult_ == Pipeline::FrameResult::Idle) return true;
					}
					return Fail("stow animation did not reach idle");
				};
				const auto toggle = [&] { bar.ToggleStow(); bar.UpdateRendering(false); };
				const auto checkStowed = [&](double edge)
				{
					const auto hit = bar.PresentedStowHit().tab;
					const auto snapshot = bar.BottomDockPresentedSnapshot();
					const double top = snapshot.monitorOrigin.y + hit.boundsDip.top * snapshot.zoom;
					const double center = snapshot.monitorOrigin.x + (hit.boundsDip.left + hit.boundsDip.right) / 2.0 * snapshot.zoom;
					const double visible = edge - top, expected = BarStowTabVisibleDip * bar.barStyle.dpiZoom * bar.barStyle.configZoom;
					const auto light = bar.lightingStateMachine.SnapshotFrameLighting().primaryLight;
					std::fprintf(stderr, "[UI3Stow] case=%s stowed window=(%ld,%ld,%ld,%ld) edge=%.1f visible=%.2f center=%.2f light=%.2f,%.2f\n",
						caseName_.c_str(), window.left, window.top, window.right, window.bottom, edge, visible, center,
						light.x + snapshot.monitorOrigin.x, light.y + snapshot.monitorOrigin.y);
					if (window.bottom != std::lround(edge)) return Fail("stowed window does not end at the clipping edge");
					if (std::abs(visible - expected) > 1.0) return Fail("stowed tab leaves an unexpected height");
					if (std::abs(center - (monitor_.bounds.left + monitor_.bounds.right) / 2.0) > 1.0) return Fail("centered bar does not keep its tab on the screen center");
					if (std::abs(light.x + snapshot.monitorOrigin.x - center) > 1.0 || std::abs(light.y + snapshot.monitorOrigin.y - edge) > 1.0)
						return Fail("primary light is not anchored to the tab center on the clipping edge");
					return true;
				};
				const auto checkDocked = [&](double expected)
				{
					const auto snapshot = bar.BottomDockPresentedSnapshot();
					if (snapshot.stowOffsetPx != 0.0 || snapshot.mainCenterScreenY != expected)
					{
						std::fprintf(stderr, "[UI3Stow] case=%s docked=%.12f expected=%.12f\n", caseName_.c_str(), snapshot.mainCenterScreenY, expected);
						return Fail("bar did not return to its exact docked position");
					}
					return true;
				};
				for (unsigned cycle = 0; cycle < 3; ++cycle)
				{
					backingChanges = 0;
					toggle();
					if (!settle("Stow", edgeCurrent) || !checkStowed(edgeCurrent)) return failures_;
					toggle();
					if (!settle("Unstow", edgeCurrent) || !checkDocked(dockedY)) return failures_;
					// 首轮允许按收起时的凸起高度扩一次位图，之后不得再分配；遮罩与凸起宽高无关，始终只有一张。
					const unsigned masks = RendererProbe::TabMasks(bar.spec);
					if (backingChanges > (cycle ? 0u : 1u) || masks != 1)
					{
						std::fprintf(stderr, "[UI3Stow] case=%s cycle=%u backing=%u masks=%u\n", caseName_.c_str(), cycle, backingChanges, masks);
						{ (void)Fail("stow cycle keeps reallocating surfaces or light masks"); return failures_; }
					}
				}
				// 收展两个方向的中途反向，之后仍精确回到原位。
				for (const unsigned at : { 2u, 6u, 11u })
				{
					toggle();
					for (unsigned i = 0; i < at; ++i) if (!frame("StowReverse", i, edgeCurrent)) return failures_;
					toggle();
					for (unsigned i = 0; i < at; ++i) if (!frame("UnstowReverse", i, edgeCurrent)) return failures_;
					toggle();
					if (!settle("StowAgain", edgeCurrent) || !checkStowed(edgeCurrent)) return failures_;
					toggle();
					if (!settle("UnstowAgain", edgeCurrent) || !checkDocked(dockedY)) return failures_;
				}
				// 任务栏在收起的开始、中段、结束时降下再升起；默认过渡曲线的回弹允许截断线短暂越过端点。
				const double overshoot = 48 * scale_ * .12;
				for (const unsigned at : { 0u, 8u, 40u })
				{
					toggle();
					for (unsigned i = 0; i < at; ++i) if (!frame("StowTaskbar", i, edgeCurrent)) return failures_;
					publish(0);
					if (!settle("TaskbarHides", monitor_.bounds.bottom + overshoot) || !checkStowed(monitor_.bounds.bottom)) return failures_;
					publish(taskbarTop);
					if (!settle("TaskbarRises", monitor_.bounds.bottom + overshoot) || !checkStowed(taskbarTop)) return failures_;
					publish(0);
					for (unsigned i = 0; i < 6; ++i) if (!frame("TaskbarHidesAgain", i, monitor_.bounds.bottom + overshoot)) return failures_;
					toggle();
					publish(taskbarTop);
					if (!settle("UnstowTaskbar", monitor_.bounds.bottom + overshoot) || !checkDocked(dockedY)) return failures_;
				}
				// 收纳中关闭功能：展开回原位且凸起消失，重新开启后仍保持展开。
				{
					struct RestoreStow { ~RestoreStow() { Inkeys::config.UI.Bar.Stow.Enable = true; } } restoreStow;
					toggle();
					if (!settle("StowBeforeDisable", edgeCurrent) || !checkStowed(edgeCurrent)) return failures_;
					Inkeys::config.UI.Bar.Stow.Enable = false;
					bar.UpdateRendering(false);
					if (!settle("StowDisabled", edgeCurrent) || !checkDocked(dockedY)) return failures_;
					if (bar.barState.stowed || bar.PresentedStowHit().tab.visible) { (void)Fail("disabled stow keeps its tab"); return failures_; }
					Inkeys::config.UI.Bar.Stow.Enable = true;
					bar.UpdateRendering(false);
					if (!settle("StowEnabled", edgeCurrent) || !checkDocked(dockedY)) return failures_;
					if (!bar.PresentedStowHit().tab.visible) { (void)Fail("enabled stow did not regain its tab"); return failures_; }
				}
				// 放映不接管时进出都保持收纳：停靠基线换场景的那一帧，凸起也不能离开原位。
				{
					auto& mask = Inkeys::config.UI.Bar.Workspace.Ppt.AutoDockMask;
					struct RestoreMask { int value; ~RestoreMask() { Inkeys::config.UI.Bar.Workspace.Ppt.AutoDockMask = value; } } restoreMask{ mask.load() };
					mask = 0;
					const auto tabTop = [&]
					{
						const auto snapshot = bar.BottomDockPresentedSnapshot();
						return snapshot.monitorOrigin.y + bar.PresentedStowHit().tab.boundsDip.top * snapshot.zoom;
					};
					toggle();
					if (!settle("StowBeforePpt", edgeCurrent) || !checkStowed(taskbarTop)) return failures_;
					for (const bool entering : { true, false })
					{
						workspaceScope_->Set(entering ? WorkspaceScene::Presentation : WorkspaceScene::Desktop);
						PublishPptSession(1, entering, nullptr);
						double previous = tabTop();
						for (unsigned i = 0; i < 60; ++i)
						{
							if (!frame(entering ? "PptEnter" : "PptLeave", i, monitor_.bounds.bottom + overshoot)) return failures_;
							const double top = tabTop();
							if (std::abs(top - previous) > 48 * scale_ * .35 || !bar.barState.stowed)
							{
								std::fprintf(stderr, "[UI3Stow] case=%s entering=%d frame=%u top=%.2f previous=%.2f stowed=%d\n", caseName_.c_str(),
									entering, i, top, previous, bar.barState.stowed.load());
								{ (void)Fail("stow tab jumped while switching presentation"); return failures_; }
							}
							previous = top;
						}
						if (!settle("PptSettled", monitor_.bounds.bottom + overshoot)) return failures_;
					}
					if (!checkStowed(taskbarTop)) return failures_;
					toggle();
					if (!settle("UnstowAfterPpt", edgeCurrent) || !checkDocked(dockedY)) return failures_;
				}
				// 步骤提示条继承主栏：与凸起上沿的间距在整个收展过程中保持 5 DIP。
				{
					auto snapshot = std::make_shared<Inkeys::Drawing::Draw3::ShapeUiSnapshot>();
					snapshot->identity.session = snapshot->identity.generation = 9;
					snapshot->construction.active = true;
					snapshot->construction.preset = draw3::shapes::PresetKind::Arc;
					snapshot->construction.step = 2; snapshot->construction.totalSteps = 2;
					snapshot->construction.confirmedSteps = 1;
					Inkeys::Drawing::Draw3::PublishShapeUiSnapshot(snapshot);
					struct ResetPrompt { ~ResetPrompt() { Inkeys::Drawing::Draw3::PublishShapeUiSnapshot({}); } } resetPrompt;
					bar.UpdateRendering(false);
					if (!settle("Prompt", edgeCurrent)) return failures_;
					const auto gap = [&]
					{
						const auto dock = bar.BottomDockPresentedSnapshot();
						const double pad = std::ceil(ThemeMaterial::SurfaceShadowOutsetDip * dock.zoom) + RenderingAttribute::dirtyAntialiasPadding;
						return bar.PresentedStowHit().tab.boundsDip.top * dock.zoom - (bar.constructionPrompt.Bounds().bottom - pad);
					};
					const double expected = BarStowPromptGapDip * bar.BottomDockPresentedSnapshot().zoom;
					backingChanges = 0;
					for (const char* phase : { "PromptStow", "PromptUnstow" })
					{
						toggle();
						for (unsigned i = 0; i < 60; ++i)
						{
							if (!frame(phase, i, edgeCurrent)) return failures_;
							if (std::abs(gap() - expected) > 1.0)
							{
								std::fprintf(stderr, "[UI3Stow] case=%s phase=%s frame=%u gap=%.2f expected=%.2f\n", caseName_.c_str(), phase, i, gap(), expected);
								{ (void)Fail("construction prompt does not follow the stow tab"); return failures_; }
							}
						}
					}
				}
				if (backingChanges > 1) { (void)Fail("prompt stow keeps reallocating surfaces"); return failures_; }
				bar.UpdateRendering(false);
				if (!settle("PromptGone", edgeCurrent) || !checkDocked(dockedY)) return failures_;
				// 放映期间没有任务栏垫底；折叠与离开底栏都会撤销收纳，不留下没有入口的主栏。
				toggle();
				if (!settle("BeforeFold", edgeCurrent)) return failures_;
				bar.barState.fold = true;
				bar.UpdateRendering(false);
				lastY = bar.BottomDockPresentedSnapshot().mainCenterScreenY;
				if (!Settle()) return failures_;
				if (bar.barState.stowed || bar.PresentedStowHit().tab.visible || bar.BottomDockPresentedSnapshot().stowOffsetPx != 0.0)
					{ (void)Fail("folding keeps a stale stow state"); return failures_; }
				bar.barState.fold = false;
				bar.UpdateRendering(false);
				if (!Settle()) return failures_;
				if (!bar.PresentedStowHit().tab.visible) { (void)Fail("expanded docked bar did not regain its tab"); return failures_; }
				Access::MoveFloating(bar, true, false);
				bar.UpdateRendering(false);
				if (!Settle()) return failures_;
				if (bar.PresentedStowHit().tab.visible || bar.shapeMap[BarUISetShapeEnum::MainBar]->topTab.Visible())
					{ (void)Fail("floating bar keeps the stow tab"); return failures_; }
				std::fprintf(stderr, "[UI3Stow] case=%s PASS\n", caseName_.c_str());
				return failures_;
			}

			int RunInterruptedExpand()
			{
				using namespace std::chrono_literals;
				caseName_ += "-reverse-down";
				DesktopBarInstance().barStyle.requestedSizeMode = static_cast<int>(BarSizeMode::Large);
				if (!Initialize(1, true)) return failures_;
				auto& bar = *owner_;
				const auto fold = [&](bool folded) {
					bar.barState.fold = folded;
					if (folded) bar.ClearBottomDockCenterForFold();
					else bar.RequestBottomDockCenterAfterExpand();
					bar.UpdateRendering(false);
				};
				// 从同一居中基准移向实测位置和右边缘，再在展开期间反向收起并走正式 Seek。
				for (const bool expandLeft : {false, true})
				for (const unsigned frames : {3u, 7u, 15u})
				{
					fold(true);
					if (!Settle()) return failures_;
					const double targetX = expandLeft ? .9 * monitor_.pixelWidth : 836.0;
					Access::MoveFloating(bar, !expandLeft, false, targetX / monitor_.pixelWidth);
					bar.UpdateRendering(false);
					if (!Settle()) return failures_;
					if (std::abs(bar.BottomDockPresentedSnapshot().mainCenterScreenX - targetX) > 1)
						return Fail("rapid expansion missed its folded starting position");
					fold(false);
					for (unsigned i = 0; i < frames; ++i)
						if (!Step("RapidExpand", nullptr, i, false)) return failures_;
					if (bar.barState.widgetPosition.mainBar == expandLeft)
						return Fail("rapid expansion opened on the wrong side");
					fold(true);
					if (!Step("RapidReverse", nullptr, 0, false)) return failures_;
					unsigned downs = 0, recovered = 0;
					const auto sequence = RunUi3BottomDockInteractionSequence(bar, [&](const char* phase, POINT pointer)
					{
						if (!Step(phase, nullptr, 0, false)) return false;
						if (!presentedUlw_) return true;
						const auto& sample = *presentedUlw_;
						const auto snapshot = bar.BottomDockPresentedSnapshot();
						if (std::string_view(phase) == "Begin")
						{
							const auto backing = bar.specTarget.PixelSize();
							std::fprintf(stderr, "[UI3RapidExpand] case=%s expandLeft=%d reverse=%u pointer=%ld anchor=%.1f viewport=%ldx%ld target=%ux%u\n",
								caseName_.c_str(), expandLeft, frames, pointer.x, snapshot.mainCenterScreenX, sample.size.cx, sample.size.cy, backing.width, backing.height);
							if (!snapshot.dragActive || sample.size.cx > static_cast<LONG>(monitor_.pixelWidth))
								return Fail("rapid Down lost capture or exceeded the field monitor width");
							++downs;
						}
						else if (!snapshot.dragActive) ++recovered;
						return true;
					}, .5, [](HWND, int, int) -> BOOL { return TRUE; }, {}, {}, true);
					if (!sequence || downs != 1 || !recovered || bar.barState.fold || lastResult_ != Pipeline::FrameResult::Idle)
					{
						Fail("rapid expansion did not release and settle");
						break;
					}
				}
				return failures_;
			}

			int RunFoldedClickRelease()
			{
				if (!Initialize()) return failures_;
				caseName_ += "-folded-click-no-animation";
				owner_->barState.fold = true;
				owner_->ClearBottomDockCenterForFold();
				owner_->UpdateRendering(false);
				if (!Settle()) return failures_;
				if (owner_->BottomDockPresentedSnapshot().mode != BarBottomDockMode::BottomDocked)
				{
					Fail("folded click fixture is not vertically docked");
					return failures_;
				}
				std::optional<WorkspaceCenteringUlw> prepared;
				unsigned releaseCommits = 0;
				bool pendingObserved = false;
				const bool sequence = RunUi3BottomDockInteractionSequence(*owner_, [&](const char* phase, POINT)
				{
					activeWindowPhase_ = phase;
					const std::string_view step(phase);
					if (step == "ClickExpandRelease")
					{
						const auto input = Access::ReleaseWindow(*owner_);
						pendingObserved = input.pending.x - input.presented.x == 1
							&& input.pending.y == input.presented.y && !owner_->barState.fold;
						if (!pendingObserved) return Fail("micro-click did not leave its final input pending before expansion");
					}
					const auto before = owner_->BottomDockPresentedSnapshot();
					const auto inputBefore = Access::ReleaseWindow(*owner_);
					if (!Step(phase, nullptr, 0, false)) return false;
					const auto after = owner_->BottomDockPresentedSnapshot();
					if (step == "ClickExpandRelease")
					{
						// 越界补帧只能放弃旧表面，不能丢掉尾输入或推进成功快照来伪装释放完成。
						const auto inputAfter = Access::ReleaseWindow(*owner_);
						if (presentedUlw_ || after.serial != before.serial
							|| inputAfter.pending.x != inputBefore.pending.x || inputAfter.pending.y != inputBefore.pending.y
							|| inputAfter.presented.x != inputBefore.presented.x || inputAfter.presented.y != inputBefore.presented.y)
							return Fail("overflow flush consumed input or published an unsuccessful frame");
					}
					if (step == "Begin")
					{
						if (!presentedUlw_ || !after.dragActive) return Fail("folded Down did not freeze its surface");
						prepared = *presentedUlw_;
					}
					else if (after.serial != before.serial && !after.dragActive) ++releaseCommits;
					return true;
				}, 0.5, [](HWND, int, int) -> BOOL { return TRUE; }, {}, {}, true);
				const auto final = owner_->BottomDockPresentedSnapshot();
				const auto input = Access::ReleaseWindow(*owner_);
				const auto mainBar = owner_->shapeMap[BarUISetShapeEnum::MainBar];
				const LONG finalWidth = input.bounds.right - input.bounds.left;
				if (!sequence || !pendingObserved || !prepared || !releaseCommits || final.dragActive
					|| owner_->barState.fold || mainBar->w.val < mainBar->w.tar - 0.001
					|| finalWidth <= prepared->size.cx || input.pending.x != 0 || input.pending.y != 0
					|| lastResult_ != Pipeline::FrameResult::Idle)
					Fail("folded micro-click did not finish release, expand beyond its old envelope and return idle");
				std::fprintf(stderr, "[UI3FoldedClickRelease] case=%s pending=%u released=%u active=%u preparedW=%ld finalW=%ld idle=%u failures=%d\n",
					caseName_.c_str(), pendingObserved ? 1u : 0u, releaseCommits, final.dragActive ? 1u : 0u,
					prepared ? prepared->size.cx : 0, finalWidth, lastResult_ == Pipeline::FrameResult::Idle ? 1u : 0u, failures_);
				return failures_;
			}

			int RunDockTransitions(unsigned workspace = 0)
			{
				if (negativeOrigin_)
				{
					const auto actual = Inkeys::Display::GetSnapshot();
					if (actual && actual->Primary())
					{
						std::fprintf(stderr, "[UI3BottomDock] case=%s result=SKIP reason=real-display-service\n", caseName_.c_str());
						return 0;
					}
				}
				if (!Initialize()) return failures_;
				if (!RunRebaseRoundTrip()) return failures_;
				if (!UiAnimationEnabled) caseName_ += "-animations-off";
				if (workspace)
				{
					caseName_ += workspace == 1 ? "-ppt" : "-whiteboard";
					SetCurrentPageHasContent(true);
					if (!SetTool(false) || !Settle()) return failures_;
					if (workspace == 1)
					{
						workspaceScope_->Set(WorkspaceScene::Presentation);
						PublishPptSession(1, true, nullptr);
					}
					else
					{
						if (!CheckParkedPhase("CombinedEnterWhiteboard", WorkspaceScene::Whiteboard, 5)
							|| !CheckParkedPhase("CombinedReturnDesktop", WorkspaceScene::Desktop, 5)) return failures_;
					}
					SetCurrentPageHasContent(false);
					if (!SetTool(true)) return failures_;
					for (unsigned frame = 0; frame < 5; ++frame)
						if (!Step("CombinedEnter", nullptr, frame, true)) return failures_;
				}
				const std::array<double, 3> grabRatios{ 33.0 / 81.0, 38.0 / 81.0, 0.5 };
				grabRatio_ = grabRatios[workspace % grabRatios.size()];
				if (!left_ && workspace == 2) grabRatio_ = 1.0;
				if (left_ && workspace == 2) grabRatio_ = 0.0;
				if (negativeOrigin_ && workspace == 2) grabRatio_ = 1.0;
				if (!UiAnimationEnabled) grabRatio_ = 38.0 / 81.0;
				activeGrabRatio_ = grabRatio_;
				const auto mainButton = owner_->superellipseMap[BarUISetSuperellipseEnum::MainButton];
				const double initialStroke = mainButton->ft.has_value()
					? (std::max)(0.0, static_cast<double>(mainButton->ft->val)) : 0.0;
				presentedVisibleHeight_ = mainButton->h.val + initialStroke;
				windowEvents_.clear();
				windowEventOrdinal_ = 0;
				activeWindowPhase_ = nullptr;
				directMoveCount_ = 0;
				prematureDirectMoves_ = 0;
				globalBarrierInjections_ = 0;
				unsigned captured = 0, detached = 0, absorbed = 0, shownIndicators = 0, successes = 0;
				struct FixedSurfaceFrame
				{
					unsigned long long session = 0, displaySerial = 0;
					double zoom = 0.0;
					WorkspaceCenteringUlw ulw;
					SIZE target{};
					POINT pointer{};
					bool pointerUnclamped = false;
				};
				std::optional<FixedSurfaceFrame> fixedSurface;
				std::optional<WorkspaceCenteringUlw> lastHeldUlw;
				unsigned fixedFrames = 0, fixedOriginChecks = 0, fixedDownPrepares = 0;
				unsigned fixedPartialPresents = 0, fixedBothTransitions = 0, fixedReleaseCommits = 0;
				double downGrabOffsetX = 0.0, downGrabOffsetY = 0.0;
				double downHalfWidth = 0.0, downHalfHeight = 0.0;
				double downTopPointerOffset = 0.0;
				double lastSuccessfulPointerY = 0.0, lastSuccessfulTop = 0.0;
				const auto effectivePointerY = [&](LONG rawY, const RECT& monitorBounds)
				{
					// 独立按未形变主体和 Down 抓点计算屏幕钳制，不从已呈现映射反推输入。
					const double minimum = monitorBounds.top + downHalfHeight;
					const double maximum = (std::max)(minimum, monitorBounds.bottom - downHalfHeight);
					return std::clamp(static_cast<double>(rawY) - downGrabOffsetY, minimum, maximum)
						+ downGrabOffsetY;
				};
				bool retryNeedsFullReplacement = false;
				const auto screenY = [](const auto& snapshot, double y)
					{ return snapshot.monitorOrigin.y + y * snapshot.zoom + snapshot.directTranslation.y; };
				const auto screenX = [](const auto& snapshot, double x)
					{ return snapshot.monitorOrigin.x + x * snapshot.zoom + snapshot.directTranslation.x; };
				const auto directMove = [&](HWND, int x, int y) -> BOOL
				{
					RecordWindowEvent(true, POINT{ x, y });
					return TRUE;
				};
				const auto beforeMove = [&](const char* phase)
				{
					activeWindowPhase_ = phase;
					if (std::string_view(phase) == "DirectMoveGlobalBarrier")
					{
						// 本手势没有 awaited；另一个写者只发布全局 deferred，不改变两轴候选。
						Access::PublishDeferred(*owner_);
						++globalBarrierInjections_;
					}
				};
				std::array<std::optional<SIZE>, 3> repeatedDownSizes;
				// 远处浮动 → 居中底栏：本次按下准备的手势表面是整段手势与松手恢复的窗口上限。
				std::optional<SIZE> farGestureSurface;
				unsigned farCommits = 0;
				std::optional<WorkspaceCenteringUlw> repeatedDown, repeatedRelease;
				SIZE repeatedTarget{}, firstRoundMaximumTarget{};
				RECT repeatedExpectedWindow{};
				WorkspaceReleaseWindow repeatedReleaseInput;
				bool repeatedFlushPending = false;
				unsigned repeatedReleases = 0, repeatedFlushCommits = 0, repeatedTailCommits = 0, repeatedTailFrames = 0;
				unsigned initialTailFrames = 0, initialTailCommits = 0, repeatedShrinks = 0;
				std::optional<WorkspaceCenteringUlw> initialTailLast, repeatedTailLast;
				const auto windowShrank = [](const auto& held, const auto& settled)
				{
					return held && settled && settled->size.cx <= held->size.cx && settled->size.cy <= held->size.cy
						&& (settled->size.cx < held->size.cx || settled->size.cy < held->size.cy);
				};
				std::ofstream tail(std::filesystem::path(L"TestResults/ui3-bottom-dock") / (caseName_ + "-release-tail.csv"));
				tail << "frame,committed,dst_x,dst_y,src_x,src_y,w,h,target_w,target_h,top,bottom\n";
				std::ofstream repeats(std::filesystem::path(L"TestResults/ui3-bottom-dock") / (caseName_ + "-repeated-releases.csv"));
				repeats << "trial,phase,committed,pointer_x,pointer_y,mode,center_mode,dst_x,dst_y,src_x,src_y,w,h,target_w,target_h,warmup,pending_x,pending_y,presented_x,presented_y,expected_x,expected_y,before_root_x,before_root_y,drag_active\n";
				D2D1_SIZE_U farTarget{};
				const auto repeatRelease = [&](unsigned trial, const char* phase, POINT pointer)
				{
					activeWindowPhase_ = phase;
					const std::string_view step(phase);
					const auto before = owner_->BottomDockPresentedSnapshot();
					if (step == "RepeatRelease")
					{
						// 由独立采样的窗口和 pending/presented 差确定末笔终点，不从呈现结果回算。
						repeatedReleaseInput = Access::ReleaseWindow(*owner_);
						const POINT delta{ repeatedReleaseInput.pending.x - repeatedReleaseInput.presented.x,
							repeatedReleaseInput.pending.y - repeatedReleaseInput.presented.y };
						repeatedExpectedWindow = TranslateBarWindowRect(repeatedReleaseInput.bounds, delta);
						repeatedFlushPending = delta.x != 0 || delta.y != 0;
					}
					presentedUlw_.reset(); attemptedUlw_.reset();
					owner_->UpdateRendering(false);
					lastResult_ = mainFrame_(Pipeline::FrameContext{
						Pipeline::GetDeviceEpoch(), Pipeline::GetSharedAssets(), frameTime_ });
					frameTime_ += std::chrono::milliseconds(16);
					const auto after = owner_->BottomDockPresentedSnapshot();
					const auto target = owner_->specTarget.PixelSize();
					const bool committed = presentedUlw_ && after.serial != before.serial
						&& lastResult_ == Pipeline::FrameResult::Continue;
					if (lastResult_ == Pipeline::FrameResult::DeviceLost || rejectedMappingAttempts_)
						return Fail("repeated release lost device or submitted invalid geometry");
					const auto ulw = presentedUlw_.value_or(WorkspaceCenteringUlw{});
					if (step == "RepeatSettle" && trial == 0)
					{
						// 完整恢复期必须真的收窗；不能只验证 Up 不闪而永久保留透明预留。
						if (committed)
						{
							++initialTailCommits;
							if (after.dragActive) return Fail("release recovery restored an active drag");
							initialTailLast = ulw;
						}
						tail << initialTailFrames++ << ',' << committed << ',' << ulw.destination.x << ',' << ulw.destination.y
							<< ',' << ulw.source.x << ',' << ulw.source.y << ',' << ulw.size.cx << ',' << ulw.size.cy
							<< ',' << target.width << ',' << target.height << ',' << screenY(after, after.mapping.visualTopDip)
							<< ',' << screenY(after, after.mapping.visualBottomDip) << '\n';
					}
					if (step == "RepeatDown")
					{
						if (!committed || !after.dragActive) return Fail("repeated Down did not prepare its surface");
						repeatedDown = ulw;
						repeatedTarget = { static_cast<LONG>(target.width), static_cast<LONG>(target.height) };
						if (trial >= 3 && trial < 6)
						{
							repeatedDownSizes[trial % 3] = ulw.size;
							firstRoundMaximumTarget.cx = (std::max)(firstRoundMaximumTarget.cx, repeatedTarget.cx);
							firstRoundMaximumTarget.cy = (std::max)(firstRoundMaximumTarget.cy, repeatedTarget.cy);
						}
						else if (trial >= 6 && (ulw.size.cx > repeatedDownSizes[trial % 3]->cx
							|| ulw.size.cy > repeatedDownSizes[trial % 3]->cy
							|| repeatedTarget.cx > firstRoundMaximumTarget.cx || repeatedTarget.cy > firstRoundMaximumTarget.cy))
							return Fail("identical repeated gesture accumulated transparent viewport or backing capacity");
					}
					if (step == "RepeatRelease" || step == "RepeatReleased")
					{
						if (!committed || !repeatedDown)
							return Fail("repeated Up did not commit its final input or released identity");
						if (ulw.destination.x != repeatedExpectedWindow.left || ulw.destination.y != repeatedExpectedWindow.top
							|| ulw.size.cx != repeatedExpectedWindow.right - repeatedExpectedWindow.left
							|| ulw.size.cy != repeatedExpectedWindow.bottom - repeatedExpectedWindow.top
							|| ulw.source.x != repeatedDown->source.x || ulw.source.y != repeatedDown->source.y
							|| target.width != static_cast<UINT32>(repeatedTarget.cx)
							|| target.height != static_cast<UINT32>(repeatedTarget.cy))
							return Fail("final input or Up changed its independently expected native geometry");
						if (step == "RepeatRelease" && after.dragActive != repeatedFlushPending)
							return Fail("pending final input did not precede the released identity by one held commit");
						if (step == "RepeatReleased" && (!repeatedFlushPending || after.dragActive))
							return Fail("final input flush did not hand off exactly once to the released identity");
						if (after.dragActive) ++repeatedFlushCommits;
						const unsigned goal = trial % 3;
						if ((goal == 2 && after.mode != BarBottomDockMode::Floating)
							|| (goal != 2 && after.mode != BarBottomDockMode::BottomDocked)
							|| (goal == 0 && after.centerMode != BarBottomDockCenterMode::Centered)
							|| (goal == 1 && after.centerMode != BarBottomDockCenterMode::Free))
							return Fail("repeated release did not cover Centered, Free and Floating targets");
						if (!after.dragActive)
						{
							repeatedRelease = ulw;
							repeatedTailFrames = repeatedTailCommits = 0;
							repeatedTailLast.reset();
							++repeatedReleases;
						}
					}
					if (step.starts_with("Far"))
					{
						// 每段手势各自以本段 Down 准备的表面为上限；Down 必须成功提交，松手后核验目标模式。
						if (step.ends_with("Down"))
						{
							if (!committed || !after.dragActive) return Fail("far gesture Down did not prepare its surface");
							farGestureSurface = ulw.size;
							farTarget = target;
							++farCommits;
						}
						else if (committed && (!farGestureSurface || ulw.size.cx > farGestureSurface->cx || ulw.size.cy > farGestureSurface->cy))
						{
							std::fprintf(stderr, "[UI3BottomDock] case=%s phase=%s farWindow=(%ld,%ld) surface=(%ld,%ld)\n",
								caseName_.c_str(), phase, ulw.size.cx, ulw.size.cy,
								farGestureSurface ? farGestureSurface->cx : 0L, farGestureSurface ? farGestureSurface->cy : 0L);
							return Fail("far floating to centered dock grew the window beyond its gesture surface");
						}
						if (step == "FarReverse" && (!committed || !after.dragActive
							|| target.width != farTarget.width || target.height != farTarget.height
							|| std::abs(after.mainCenterScreenX - pointer.x) > 1))
							return Fail("cross-screen reversal changed its backing or lost the pointer");
						if ((step.ends_with("Release") || step.ends_with("Released")) && !after.dragActive)
						{
							const bool centered = step.starts_with("FarCenter");
							if (!committed || (centered ? after.mode != BarBottomDockMode::BottomDocked
									|| after.centerMode != BarBottomDockCenterMode::Centered
								: after.mode != BarBottomDockMode::Floating))
								return Fail("far gesture release did not commit its Floating / Centered target");
							++farCommits;
						}
					}
					if (step == "RepeatTail")
					{
						++repeatedTailFrames;
						if (committed)
						{
							++repeatedTailCommits;
							if (after.dragActive) return Fail("repeated recovery restored an active drag");
							repeatedTailLast = ulw;
						}
					}
					if (step == "RepeatTail" && repeatedTailFrames == 125)
					{
						if (!windowShrank(repeatedDown, repeatedTailLast))
							return Fail("completed release retained the oversized drag window");
						++repeatedShrinks;
					}
					repeats << trial << ',' << phase << ',' << committed << ',' << pointer.x << ',' << pointer.y
						<< ',' << static_cast<unsigned>(after.mode) << ',' << static_cast<unsigned>(after.centerMode)
						<< ',' << ulw.destination.x << ',' << ulw.destination.y << ',' << ulw.source.x << ',' << ulw.source.y
						<< ',' << ulw.size.cx << ',' << ulw.size.cy << ',' << target.width << ',' << target.height
						<< ',' << (trial < 3) << ',' << repeatedReleaseInput.pending.x << ',' << repeatedReleaseInput.pending.y
						<< ',' << repeatedReleaseInput.presented.x << ',' << repeatedReleaseInput.presented.y
						<< ',' << repeatedExpectedWindow.left << ',' << repeatedExpectedWindow.top
						<< ',' << before.mainCenterScreenX << ',' << before.mainCenterScreenY << ',' << after.dragActive << '\n';
					return true;
				};
				const bool sequence = RunUi3BottomDockInteractionSequence(*owner_, [&](const char* phase, POINT pointer)
				{
					activeWindowPhase_ = phase;
					const auto before = owner_->BottomDockPresentedSnapshot();
					const double beforeRoot = (before.mapping.baseTopDip + before.mapping.baseBottomDip) / 2.0;
					const double beforeTop = screenY(before, before.mapping.visualTopDip);
					if (std::string_view(phase) == "Begin" || std::string_view(phase) == "ReleaseRetry")
					{
						const auto actualAnchor = ResolveBarBottomDockGrabAnchor(before.mapping,
							beforeRoot, presentedVisibleHeight_, pointer.y, before.monitorOrigin.y,
							before.directTranslation.y, before.zoom);
						if (!actualAnchor.valid) return Fail("dock Down did not resolve the actual normalized grab");
						activeGrabRatio_ = actualAnchor.normalizedY;
						fixedSurface.reset();
						downGrabOffsetX = pointer.x - before.mainCenterScreenX;
						const double stroke = mainButton->ft.has_value()
							? (std::max)(0.0, static_cast<double>(mainButton->ft->tar)) : 0.0;
						downHalfWidth = (mainButton->GetW() + stroke) * before.zoom / 2.0;
						downHalfHeight = (before.mapping.baseBottomDip - before.mapping.baseTopDip) * before.zoom / 2.0;
						downGrabOffsetY = (actualAnchor.normalizedY - 0.5) * downHalfHeight * 2.0;
						// 独立保存 Down 顶边相对有效输入的偏移；贴屏幕边缘时 raw pointer 可能已被钳制。
						const double effectiveDownY = effectivePointerY(pointer.y, before.monitorBounds);
						downTopPointerOffset = beforeTop - effectiveDownY;
						lastSuccessfulPointerY = effectiveDownY;
						lastSuccessfulTop = beforeTop;
					}
					const bool injecting = std::string_view(phase).ends_with("Failure");
					failNextPresent_ = injecting;
					presentedUlw_.reset(); attemptedUlw_.reset();
					owner_->UpdateRendering(false);
					lastResult_ = mainFrame_(Pipeline::FrameContext{
						Pipeline::GetDeviceEpoch(), Pipeline::GetSharedAssets(), frameTime_ });
					frameTime_ += std::chrono::milliseconds(16);
					const auto after = owner_->BottomDockPresentedSnapshot();
					if (lastResult_ == Pipeline::FrameResult::DeviceLost || rejectedMappingAttempts_)
						return Fail("dock frame lost device or submitted invalid source/target");
					if (injecting && failNextPresent_) return Fail("requested failure never reached the present sink");
					if (presentedUlw_ && lastResult_ != Pipeline::FrameResult::Continue)
						return Fail("successful sink did not complete the D2D presentation transaction");
					const bool successful = presentedUlw_.has_value()
						&& lastResult_ == Pipeline::FrameResult::Continue && after.serial != before.serial;
					if (injecting)
					{
						if ((std::string_view(phase) != "ReleaseAbsorbFailure" && after.serial != before.serial)
							|| after.mode != before.mode || after.transitionSerial != before.transitionSerial)
							return Fail("failed candidate advanced the successful shape/serial");
						retryNeedsFullReplacement = true;
					}
					if (successful && retryNeedsFullReplacement)
					{
						// 映射稳定时允许完整 client dirty；映射变化才必须 prcDirty=nullptr。
						const auto& retry = *presentedUlw_;
						const bool fullCoverage = retry.fullReplacement || (retry.dirty.left == 0 && retry.dirty.top == 0
							&& retry.dirty.right == retry.size.cx && retry.dirty.bottom == retry.size.cy);
						if (!fullCoverage) return Fail("dock failure retry did not repaint the full window");
						retryNeedsFullReplacement = false;
					}

					if (successful) ++successes;
					const double top = screenY(after, after.mapping.visualTopDip);
					const double bottom = screenY(after, after.mapping.visualBottomDip);
					const double oldHeight = (before.mapping.visualBottomDip - before.mapping.visualTopDip) * before.zoom;
					const double heightError = bottom - top - oldHeight;
					const auto afterButton = owner_->superellipseMap[BarUISetSuperellipseEnum::MainButton];
					const double afterStroke = afterButton->ft.has_value()
						? (std::max)(0.0, static_cast<double>(afterButton->ft->val)) : 0.0;
					const double afterVisibleHeight = afterButton->h.val + afterStroke;
					const double effectiveY = effectivePointerY(pointer.y, after.monitorBounds);
					const double expectedTop = effectiveY + downTopPointerOffset;
					const double topError = top - expectedTop;
					const bool dragFrame = std::string_view(phase) != "ReleaseAbsorbFailure"
						&& std::string_view(phase) != "FinalRelease";
					const bool downFrame = std::string_view(phase) == "Begin"
						|| std::string_view(phase) == "ReleaseRetry";
					if (downFrame && (!successful || !after.dragActive))
						return Fail("Down did not commit the prepared fixed drag surface");
					if (successful && dragFrame)
					{
						if (!after.dragActive) return Fail("held frame lost its active drag identity");
						const auto& ulw = *presentedUlw_;
						const auto pixels = owner_->specTarget.PixelSize();
						const SIZE target{ static_cast<LONG>(pixels.width), static_cast<LONG>(pixels.height) };
						// 原点期望只取独立输入差；屏幕钳制段不套用未经钳制的 pointer 公式。
						const double rawCenterX = pointer.x - downGrabOffsetX;
						const double rawCenterY = pointer.y - downGrabOffsetY;
						const bool unclamped = rawCenterX >= after.monitorBounds.left + downHalfWidth
							&& rawCenterX <= after.monitorBounds.right - downHalfWidth
							&& rawCenterY >= after.monitorBounds.top + downHalfHeight
							&& rawCenterY <= after.monitorBounds.bottom - downHalfHeight;
						const bool sameSurface = fixedSurface && fixedSurface->session == after.dragSession
							&& fixedSurface->displaySerial == after.displaySerial
							&& std::abs(fixedSurface->zoom - after.zoom) <= 0.000001;
						if (!sameSurface)
							fixedSurface = FixedSurfaceFrame{ after.dragSession, after.displaySerial,
								after.zoom, ulw, target, pointer, unclamped };
						else
						{
							const auto& first = *fixedSurface;
							if (ulw.source.x != first.ulw.source.x || ulw.source.y != first.ulw.source.y
								|| ulw.size.cx != first.ulw.size.cx || ulw.size.cy != first.ulw.size.cy
								|| target.cx != first.target.cx || target.cy != first.target.cy)
								return Fail("held source, window size or target capacity changed within one fixed surface");
							if (unclamped && first.pointerUnclamped)
							{
								const long long expectedX = static_cast<long long>(first.ulw.destination.x)
									+ pointer.x - first.pointer.x;
								const long long expectedY = static_cast<long long>(first.ulw.destination.y)
									+ pointer.y - first.pointer.y;
								if (ulw.destination.x != expectedX || ulw.destination.y != expectedY)
								{
									std::fprintf(stderr, "[UI3BottomDock] case=%s phase=%s fixedOriginError=(%lld,%lld)\n",
										caseName_.c_str(), phase, ulw.destination.x - expectedX, ulw.destination.y - expectedY);
									return Fail("native origin did not follow independent pointer displacement");
								}
								++fixedOriginChecks;
							}
							if (!ulw.fullReplacement) ++fixedPartialPresents;
						}
						lastHeldUlw = ulw;
						++fixedFrames;
						if (downFrame) ++fixedDownPrepares;
						if (std::string_view(phase) == "BothDetach") fixedBothTransitions |= 1u;
						if (std::string_view(phase) == "BothCapture") fixedBothTransitions |= 2u;
					}
					if (successful && std::string_view(phase) == "FinalRelease")
					{
						if (after.dragActive) return Fail("Up did not commit the released surface identity");
						const auto releasedPixels = owner_->specTarget.PixelSize();
						if (!lastHeldUlw || !fixedSurface
							|| releasedPixels.width != static_cast<UINT32>(fixedSurface->target.cx)
							|| releasedPixels.height != static_cast<UINT32>(fixedSurface->target.cy)
							|| presentedUlw_->destination.x != lastHeldUlw->destination.x
							|| presentedUlw_->destination.y != lastHeldUlw->destination.y
							|| presentedUlw_->source.x != lastHeldUlw->source.x
							|| presentedUlw_->source.y != lastHeldUlw->source.y
							|| presentedUlw_->size.cx != lastHeldUlw->size.cx
							|| presentedUlw_->size.cy != lastHeldUlw->size.cy)
							return Fail("Up changed the retained native origin, source or size");
						++fixedReleaseCommits;
					}
					if (successful && dragFrame && std::abs(topError) > WorkspaceCenteringTolerance)
					{
						++failures_;
						std::fprintf(stderr, "[UI3BottomDock] case=%s phase=%s grab=%.9f topError=%.9f\n",
							caseName_.c_str(), phase, activeGrabRatio_, topError);
					}
					double transitionTopError = 0.0, transitionBottomError = 0.0;
					if (successful && before.mode != after.mode)
					{
						const bool detaching = before.mode == BarBottomDockMode::BottomDocked
							&& after.mode == BarBottomDockMode::Floating;
						if (detaching) ++detached;
						else if (before.mode == BarBottomDockMode::Floating
							&& after.mode == BarBottomDockMode::BottomDocked) ++captured;
						// before 可能已随 SetWindowPos 平移；仅补上尚未显示的真实指针位移。
						const double inputShift = effectiveY - lastSuccessfulPointerY;
						const double displayedShift = beforeTop - lastSuccessfulTop;
						const double effectiveShift = inputShift - displayedShift;
						transitionTopError = top - (beforeTop + effectiveShift);
						transitionBottomError = bottom - (screenY(before, before.mapping.visualBottomDip) + effectiveShift);
						const double expectedError = UiAnimationEnabled
							? (std::max)(std::abs(transitionTopError), std::abs(transitionBottomError))
							: detaching ? std::abs(bottom - top
								- (after.mapping.baseBottomDip - after.mapping.baseTopDip) * after.zoom) : 0.0;
						if (expectedError > WorkspaceCenteringTolerance)
						{
							++failures_;
							std::fprintf(stderr, "[UI3BottomDock] case=%s phase=%s transitionTopError=%.9f transitionBottomError=%.9f heightError=%.9f\n",
								caseName_.c_str(), phase, transitionTopError, transitionBottomError, heightError);
						}
					}
					if (successful && !UiAnimationEnabled
						&& std::string_view(phase) == "FinalRelease")
					{
						const bool settled = after.phase == BarBottomDockPhase::Stable
							&& !after.recoveryActive && !after.dragActive
							&& std::abs(after.mapping.visualTopDip - after.mapping.baseTopDip)
								<= WorkspaceCenteringTolerance
							&& std::abs(after.mapping.visualBottomDip - after.mapping.baseBottomDip)
								<= WorkspaceCenteringTolerance
							&& std::abs(after.elasticOffsetDip) <= WorkspaceCenteringTolerance;
						if (!settled) return Fail("animations-off release did not settle to the base mapping");
					}
					if (std::string_view(phase) == "ReleaseAbsorbFailure")
					{
						++absorbed;
						const double error = (std::max)({
							std::abs(top - screenY(before, before.mapping.visualTopDip)),
							std::abs(bottom - screenY(before, before.mapping.visualBottomDip)),
							std::abs(screenX(after, after.horizontalMapping.visualLeftDip) - screenX(before, before.horizontalMapping.visualLeftDip)),
							std::abs(screenX(after, after.horizontalMapping.visualRightDip) - screenX(before, before.horizontalMapping.visualRightDip)) });
						if (error > WorkspaceCenteringTolerance)
						{
							++failures_;
							std::fprintf(stderr, "[UI3BottomDock] case=%s absorbScreenError=%.9f\n", caseName_.c_str(), error);
						}
					}
					if (successful && after.indicatorVisible)
					{
						++shownIndicators;
						const auto& ulw = *presentedUlw_;
						const RECT window{ ulw.destination.x, ulw.destination.y,
							ulw.destination.x + ulw.size.cx, ulw.destination.y + ulw.size.cy };
						if (!ContainsBarWindowRect(window, TranslateBarWindowRect(
							after.indicatorBounds, POINT{ after.monitorOrigin.x + after.directTranslation.x,
								after.monitorOrigin.y + after.directTranslation.y })))
							return Fail("visible indicator escapes submitted window");
					}
					if (successful)
					{
						presentedVisibleHeight_ = afterVisibleHeight;
						lastSuccessfulPointerY = effectiveY;
						lastSuccessfulTop = top;
					}
					const auto target = owner_->specTarget.PixelSize();
					const auto ulw = attemptedUlw_.value_or(WorkspaceCenteringUlw{});
					samples_ << caseName_ << ',' << phase << ',' << after.serial << ',' << after.transitionSerial
						<< ',' << successful << ',' << static_cast<unsigned>(after.mode) << ',' << static_cast<unsigned>(after.centerMode)
						<< ',' << after.elasticOffsetDip << ',' << top << ',' << bottom << ',' << heightError
						<< ',' << pointer.x << ',' << pointer.y << ',' << after.directTranslation.x << ',' << after.directTranslation.y
						<< ',' << ulw.source.x << ',' << ulw.source.y << ',' << ulw.size.cx << ',' << ulw.size.cy
						<< ',' << target.width << ',' << target.height << ',' << ulw.fullReplacement
						<< ',' << ulw.destination.x << ',' << ulw.destination.y << ',' << ulw.dirty.left << ',' << ulw.dirty.top
						<< ',' << ulw.dirty.right << ',' << ulw.dirty.bottom << ',' << attemptedUlw_.has_value()
						<< ',' << static_cast<unsigned>(after.phase) << ',' << static_cast<unsigned>(after.centerPhase)
						<< ',' << std::chrono::duration<double, std::milli>(frameTime_ - frameOrigin_).count() - 16.0
						<< ',' << static_cast<double>(owner_->shapeMap[BarUISetShapeEnum::MainBar]->w.val)
						<< ',' << static_cast<bool>(UiAnimationEnabled)
						<< ',' << activeGrabRatio_ << ',' << expectedTop << ',' << topError
						<< ',' << transitionTopError << ',' << transitionBottomError << '\n';
					return true;
				}, grabRatio_, directMove, beforeMove, repeatRelease);
				if (!tail || initialTailFrames != 125 || initialTailCommits < (UiAnimationEnabled ? 2u : 1u)
					|| !windowShrank(lastHeldUlw, initialTailLast))
					Fail("release tail did not cover successful recovery frames");
				std::fprintf(stderr, "[UI3ReleaseSurface] case=%s tailFrames=%u commits=%u\n", caseName_.c_str(), initialTailFrames, initialTailCommits);
				if (!repeats || repeatedReleases != 9 || repeatedFlushCommits != 3 || repeatedTailFrames != 125 || repeatedShrinks != 9)
					Fail("repeated release sequence did not cover warmup, final-input flush and six measured recoveries");
				// 远处手势接在九次重复松手之后；前段已失败的用例（既有 PPT/白板基线失败）不重复计数。
				// 两段各一次成功 Down 与一次核验过目标模式的松手。
				if (repeats && repeatedReleases == 9 && farCommits != 4)
					Fail("far floating to centered dock gesture did not commit both Downs and releases");
				std::fprintf(stderr, "[UI3RepeatedRelease] case=%s warmup=3 ups=%u flush=%u lastTailFrames=%u lastTailCommits=%u\n",
					caseName_.c_str(), repeatedReleases, repeatedFlushCommits, repeatedTailFrames, repeatedTailCommits);
				std::fprintf(stderr, "[UI3ReleaseShrink] case=%s initial=%u repeated=%u\n",
					caseName_.c_str(), windowShrank(lastHeldUlw, initialTailLast) ? 1u : 0u, repeatedShrinks);
				std::ofstream events(std::filesystem::path(L"TestResults/ui3-bottom-dock")
					/ (caseName_ + "-window-events.csv"));
				events << "order,kind,x,y,transition_serial,deferred_serial,presented_serial,phase\n";
				for (const auto& event : windowEvents_)
					events << event.order << ',' << (event.directMove ? "SetWindowPos" : "ULW")
						<< ',' << event.position.x << ',' << event.position.y << ',' << event.transitionSerial
						<< ',' << event.deferredSerial << ',' << event.presentedSerial << ',' << event.phase << '\n';
				const auto directAfterBarrier = std::count_if(windowEvents_.begin(), windowEvents_.end(),
					[](const auto& event)
					{ return event.directMove && event.phase == "DirectMoveAfterBarrier"; });
				if (!sequence || !captured || detached < 2 || absorbed != 1 || !shownIndicators || successes < 20
					|| injectedPresentFailures_ != 3 || retryNeedsFullReplacement || !events
					|| !directMoveCount_ || !directAfterBarrier || prematureDirectMoves_
					|| globalBarrierInjections_ != 1 || fixedDownPrepares != 2 || fixedFrames < 20
					|| fixedOriginChecks < 10 || !fixedPartialPresents || fixedBothTransitions != 3
					|| fixedReleaseCommits != 1)
					Fail("dock production sequence did not cover its required stages");
				std::fprintf(stderr, "[UI3FixedDrag] case=%s frames=%u down=%u pointerChecks=%u partial=%u both=%u up=%u\n",
					caseName_.c_str(), fixedFrames, fixedDownPrepares, fixedOriginChecks,
					fixedPartialPresents, fixedBothTransitions, fixedReleaseCommits);
				std::fprintf(stderr, "[UI3BottomDock] case=%s capture=%u detach=%u absorb=%u indicator=%u direct=%u premature=%u successes=%u failures=%d\n",
					caseName_.c_str(), captured, detached, absorbed, shownIndicators, directMoveCount_,
					prematureDirectMoves_, successes, failures_);
				return failures_;
			}

		private:
			struct Access : BarUISetClass
			{
				static void CenterFolded(BarUISetClass& bar)
				{
					(bar.*&Access::directWindowDragTranslationX) = static_cast<LONG>(std::lround(
						bar.barWindow.w / 2.0 - bar.BottomDockPresentedSnapshot().mainCenterScreenX));
				}
				static void MoveFloating(BarUISetClass& bar, bool right, bool below, double indicatorFraction = 0.0)
				{
					// 从松手吸收入口移动主按钮，让生产位置策略判定左右与上下方向。
					(bar.*&Access::BeginBottomDockTransition)();
					(bar.*&Access::bottomDockMode) = BarBottomDockMode::Floating;
					(bar.*&Access::bottomDockCenterMode) = BarBottomDockCenterMode::Free;
					(void)(bar.*&Access::FinishBottomDockTransition)(true);
					const auto root = bar.superellipseMap[BarUISetSuperellipseEnum::MainButton];
					(bar.*&Access::directWindowDragTranslationX) = static_cast<LONG>(std::lround(
						(indicatorFraction > 0 ? indicatorFraction : (right ? 0.12 : 0.88)) * bar.barWindow.w - root->x.val * bar.barStyle.zoom));
					(bar.*&Access::directWindowDragTranslationY) = static_cast<LONG>(std::lround(
						(below ? 0.32 : 0.64) * bar.barWindow.h - root->y.val * bar.barStyle.zoom));
				}
				static BarToggleClickCoalescer& Toggles(BarUISetClass& bar)
				{
					return bar.*&Access::toggleClickCoalescer;
				}
				static WorkspaceReleaseWindow ReleaseWindow(BarUISetClass& bar)
				{
					std::lock_guard lock(bar.*&Access::directWindowDragMutex);
					return { bar.*&Access::committedWindowScreenBounds,
						POINT{ (bar.*&Access::directWindowDragTranslationX).load(std::memory_order_acquire),
							(bar.*&Access::directWindowDragTranslationY).load(std::memory_order_acquire) },
						POINT{ (bar.*&Access::directWindowPresentedTranslationX).load(std::memory_order_acquire),
							(bar.*&Access::directWindowPresentedTranslationY).load(std::memory_order_acquire) } };
				}
				static void PublishDeferred(BarUISetClass& bar)
				{
					(bar.*&Access::BeginBottomDockTransition)();
					(void)(bar.*&Access::FinishBottomDockTransition)(true);
				}
				static unsigned long long Transition(BarUISetClass& bar)
				{
					return (bar.*&Access::bottomDockTransitionSerial).load(std::memory_order_acquire);
				}
				static unsigned long long Deferred(BarUISetClass& bar)
				{
					return (bar.*&Access::bottomDockDeferredTransitionSerial).load(std::memory_order_acquire);
				}
				static unsigned long long Presented(BarUISetClass& bar)
				{
					return (bar.*&Access::bottomDockPresentedTransitionSerial).load(std::memory_order_acquire);
				}
			};

			void RecordWindowEvent(bool directMove, POINT position)
			{
				WorkspaceWindowEvent event;
				event.order = ++windowEventOrdinal_;
				event.directMove = directMove;
				event.position = position;
				event.transitionSerial = Access::Transition(*owner_);
				event.deferredSerial = Access::Deferred(*owner_);
				event.presentedSerial = Access::Presented(*owner_);
				event.phase = activeWindowPhase_ ? activeWindowPhase_ : "";
				windowEvents_.push_back(event);
				if (!directMove) return;
				++directMoveCount_;
				if (event.deferredSerial > event.presentedSerial)
				{
					++prematureDirectMoves_;
					++failures_;
					std::fprintf(stderr, "[UI3BottomDock] case=%s prematureSetWindowPos order=%llu deferred=%llu presented=%llu\n",
						caseName_.c_str(), event.order, event.deferredSerial, event.presentedSerial);
				}
			}

			bool Fail(const char* reason)
			{
				++failures_;
				std::fprintf(stderr, "[UI3WorkspaceCentering] case=%s error=%s\n",
					caseName_.c_str(), reason);
				return false;
			}

			bool RunRebaseRoundTrip()
			{
				struct Access : BarUISetClass
				{
					static void Rebase(BarUISetClass& bar, POINT translation, POINT screen, POINT layout)
					{
						std::lock_guard lock(bar.*&Access::directWindowDragMutex);
						(bar.*&Access::RebaseBottomDockPresentedWindow)(translation, screen, layout);
					}
				};
				const auto before = owner_->BottomDockPresentedSnapshot();
				auto* draw = owner_->barButtonSet.preset[static_cast<int>(BarButtonPresetEnum::Draw)];
				if (!draw) return Fail("rebase hit fixture missing");
				const double hitX = draw->button.inhX + draw->button.w.val / 2.0;
				const double hitY = draw->button.inhY + draw->button.h.val / 2.0;
				if (!owner_->HitTestPresentedButton(*draw, hitX, hitY)) return Fail("rebase initial hit missing");
				for (const POINT absorbed : { POINT{ 31, -47 }, POINT{ -53, 29 } })
				{
					{
						Access::Rebase(*owner_, POINT{ before.directTranslation.x - absorbed.x,
							before.directTranslation.y - absorbed.y }, {}, absorbed);
					}
					const auto after = owner_->BottomDockPresentedSnapshot();
					const auto y = [](const auto& snapshot, double dip)
						{ return snapshot.monitorOrigin.y + dip * snapshot.zoom + snapshot.directTranslation.y; };
					const auto x = [](const auto& snapshot, double dip)
						{ return snapshot.monitorOrigin.x + dip * snapshot.zoom + snapshot.directTranslation.x; };
					const bool matches = std::abs(y(after, after.mapping.visualTopDip) - y(before, before.mapping.visualTopDip)) < WorkspaceCenteringTolerance
						&& std::abs(y(after, after.mapping.visualBottomDip) - y(before, before.mapping.visualBottomDip)) < WorkspaceCenteringTolerance
						&& std::abs(x(after, after.horizontalMapping.visualLeftDip) - x(before, before.horizontalMapping.visualLeftDip)) < WorkspaceCenteringTolerance
						&& std::abs(x(after, after.horizontalMapping.visualRightDip) - x(before, before.horizontalMapping.visualRightDip)) < WorkspaceCenteringTolerance
						&& owner_->HitTestPresentedButton(*draw, hitX + absorbed.x / before.zoom, hitY + absorbed.y / before.zoom);
					Access::Rebase(*owner_, before.directTranslation, {}, POINT{ -absorbed.x, -absorbed.y });
					if (!matches) return Fail("layout absorption changed physical endpoints or button hit");
				}
				const POINT moved{ 17, -23 };
				Access::Rebase(*owner_, POINT{ before.directTranslation.x + moved.x,
					before.directTranslation.y + moved.y }, moved, {});
				const auto afterMove = owner_->BottomDockPresentedSnapshot();
				const bool movedCenter = std::abs(afterMove.visualBodyCenterScreenX - before.visualBodyCenterScreenX - moved.x) < WorkspaceCenteringTolerance;
				Access::Rebase(*owner_, before.directTranslation, POINT{ -moved.x, -moved.y }, {});
				return movedCenter || Fail("physical move did not translate the successful visual center");
			}

			bool RunFreezeHideTransition()
			{
				const int originalMode = GetSelectAndClickThroughMode();
				auto* freeze = owner_->barButtonSet.preset[static_cast<int>(BarButtonPresetEnum::Freeze)];
				std::ofstream trace(std::filesystem::path(L"TestResults/ui3-workspace-centering")
					/ ("freeze-" + caseName_ + ".csv"));
				trace << "order,mode,frame,x,y,target_x,target_y,anchor_x,anchor_y,alpha,center_error\n";
				if (!freeze || !trace) return Fail("freeze fixture missing");
				const auto originalMembers = owner_->barButtonSet.buttonList.Snapshot();
				for (const bool reverseA2 : { false, true })
				{
					if (reverseA2)
					{
						auto reordered = originalMembers;
						const auto board = std::find_if(reordered.begin(), reordered.end(), [](const auto& b)
							{ return b && b->preset == BarButtonPresetEnum::Whiteboard; });
						const auto freezeAt = std::find_if(reordered.begin(), reordered.end(), [&](const auto& b)
							{ return b.get() == freeze; });
						if (board == reordered.end() || freezeAt == reordered.end()) return Fail("A2 order fixture missing");
						if (board < freezeAt) std::rotate(board, board + 1, freezeAt + 1);
						else
						{
							auto first = freezeAt;
							if (first != reordered.begin() && (*(first - 1))->preset == BarButtonPresetEnum::Pierce) --first;
							std::rotate(first, board, board + 1);
						}
						owner_->barButtonSet.buttonList.Replace(std::move(reordered));
					}
				for (const int mode : { 0, 1 })
				{
					SetSelectAndClickThroughMode(mode);
					SetCurrentPageHasContent(true);
					if (!SetTool(false) || !Settle()) return false;
					const auto members = owner_->barButtonSet.buttonList.Snapshot();
					if (!freeze->IsVisible()) return Fail("desktop Freeze must start visible");
					workspaceScope_->Set(WorkspaceScene::Presentation);
					PublishPptSession(1, true, nullptr);
					SetCurrentPageHasContent(false);
					if (!SetTool(true)) return false;
					unsigned fadingFrames = 0;
					for (unsigned frame = 0; frame < 52; ++frame)
					{
						if (!Step("FreezeHide", nullptr, frame, frame < 25)) return false;
						if (owner_->barButtonSet.buttonList.Snapshot() != members)
							return Fail("Freeze hide changed list membership/order");
						BarButtonClass* anchor = nullptr;
						for (const auto& member : members)
						{
							if (member.get() == freeze) break;
							if (member && member->IsVisible()) anchor = member.get();
						}
						if (!anchor || freeze->IsVisible()) return Fail("PPT Freeze hide/anchor missing");
						const auto presented = owner_->BottomDockPresentedSnapshot();
						const double centerError = presented.visualBodyCenterScreenX
							- ResolveBarBottomDockMonitorCenterScreenX(presented.monitorBounds);
						trace << reverseA2 << ',' << mode << ',' << frame << ',' << freeze->button.x.val << ',' << freeze->button.y.val
							<< ',' << freeze->button.x.tar << ',' << freeze->button.y.tar
							<< ',' << anchor->button.x.tar << ',' << anchor->button.y.tar
							<< ',' << freeze->icon.pct.val << ',' << centerError << '\n';
						if (std::abs(freeze->button.x.tar - anchor->button.x.tar) > WorkspaceCenteringTolerance
							|| std::abs(freeze->button.y.tar - anchor->button.y.tar) > WorkspaceCenteringTolerance)
						{
							std::fprintf(stderr, "[UI3WorkspaceCentering] case=%s freezeMode=%d target=(%.6f,%.6f) anchor=(%.6f,%.6f)\n",
								caseName_.c_str(), mode, static_cast<double>(freeze->button.x.tar), static_cast<double>(freeze->button.y.tar),
								static_cast<double>(anchor->button.x.tar), static_cast<double>(anchor->button.y.tar));
							return Fail("hidden Freeze did not collapse to its visible predecessor");
						}
						if (freeze->icon.pct.val > 0.000001 && freeze->icon.pct.val < 0.999999) ++fadingFrames;
						if (std::abs(centerError) > WorkspaceCenteringTolerance)
							return Fail("Freeze hide lost centered root");
					}
					if (!fadingFrames || freeze->icon.pct.val > 0.000001)
						return Fail("Freeze did not use the existing fade animation");
					workspaceScope_->Set(WorkspaceScene::Desktop);
					PublishPptSession(1, false, nullptr);
					if (!SetTool(false) || !Settle()) return false;
				}
				}
				owner_->barButtonSet.buttonList.Replace(originalMembers);
				SetSelectAndClickThroughMode(originalMode);
				SetCurrentPageHasContent(false);
				owner_->UpdateRendering();
				std::fprintf(stderr, "[UI3WorkspaceCentering] case=%s freezeHide=PASS\n", caseName_.c_str());
				return Settle();
			}

			bool SetTool(bool selection)
			{
				const auto expected = selection ? StateModeSelectEnum::IdtSelection
					: StateModeSelectEnum::IdtPen;
				if (GetStateModeSnapshot().StateModeSelect != expected)
				{
					const bool changed = selection ? ChangeStateModeToSelection() : ChangeStateModeToPen();
					if (!changed && GetStateModeSnapshot().StateModeSelect != expected)
						return Fail(selection ? "selection transition rejected" : "pen transition rejected");
				}
				owner_->UpdateRendering(false);
				return true;
			}

			bool CompareFullFrame(const BarMainBarContentReplay& replay)
			{
				if (FAILED(referenceTarget_->Ensure(Pipeline::GetDeviceEpoch(), replay.targetSize.width, replay.targetSize.height)))
					return false;
				auto* context = referenceTarget_->DeviceContext();
				const auto& v = replay.viewport;
				replay.prepare(*referenceRenderer_, context, replay.mapping);
				FrameTransaction draw(*referenceTarget_, D2D1_RECT_F{ static_cast<float>(v.left), static_cast<float>(v.top),
					static_cast<float>(v.right), static_cast<float>(v.bottom) });
				if (!draw.Active()) return false;
				replay.draw(*referenceRenderer_, context, replay.mapping);
				const auto result = draw.Commit([&](const FramePresentSource& source) -> FramePresentOutcome
				{
					UPDATELAYEREDWINDOWINFO info{};
					info.psize = &lastWindow_.size;
					info.pptSrc = &lastWindow_.source;
					info.hdcSrc = source.sourceDc;
					std::vector<std::uint32_t> pixels;
					if (!SaveTransitionPixels({}, info, &pixels) || pixels.size() != retained_.size())
						return { false, ERROR_INVALID_DATA };
					const LONG width = lastWindow_.size.cx;
					RECT diff{ width, lastWindow_.size.cy, 0, 0 };
					unsigned outside = 0;
					size_t first = pixels.size();
					for (size_t i = 0; i < pixels.size(); ++i)
					{
						if (pixels[i] == retained_[i]) continue;
						++pixelDiff_;
						if (first == pixels.size()) first = i;
						const POINT p{ static_cast<LONG>(i % width), static_cast<LONG>(i / width) };
						if (!lastWindow_.fullReplacement && !PtInRect(&lastWindow_.dirty, p)) ++outside;
						diff.left = (std::min)(diff.left, p.x);
						diff.top = (std::min)(diff.top, p.y);
						diff.right = (std::max)(diff.right, p.x + 1);
						diff.bottom = (std::max)(diff.bottom, p.y + 1);
					}
					if (first < pixels.size())
						std::fprintf(stderr, "[BarIndicatorPixels] case=%s phase=%s frame=%u diff=%u outside=%u "
							"rect=%ld,%ld,%ld,%ld first=%zu,%zu retained=%08x replay=%08x dirty=%ld,%ld,%ld,%ld full=%d\n",
							caseName_.c_str(), pixelPhase_ ? pixelPhase_ : "initial", pixelFrame_, pixelDiff_, outside,
							diff.left, diff.top, diff.right, diff.bottom, first % width, first / width,
							static_cast<unsigned>(retained_[first]), static_cast<unsigned>(pixels[first]),
							lastWindow_.dirty.left, lastWindow_.dirty.top, lastWindow_.dirty.right,
							lastWindow_.dirty.bottom, static_cast<int>(lastWindow_.fullReplacement));
					++comparedFrames_;
					return { true, ERROR_SUCCESS };
				});
				return result.PixelsCommitted();
			}

			bool Initialize(LONG screenFactor = 0, bool fieldDisplay = false)
			{
				owner_ = &DesktopBarInstance();
				workspaceScope_.reset();
				workspaceScope_.emplace(WorkspaceScene::Desktop);
				if (!*workspaceScope_) return Fail("workspace scene fixture initialization failed");
				SetWhiteboardActive(false);
				PublishPptSession(1, false, nullptr);
				UpdateSceneMonitor(nullptr);
				const auto actualDisplay = Inkeys::Display::GetSnapshot();
				const bool syntheticDisplay = screenFactor || !actualDisplay || !actualDisplay->Primary();
				if (!syntheticDisplay) monitor_ = *actualDisplay->Primary();
				else
				{
					// 无显示服务的严格无窗口环境使用确定的单屏；场景查询不到快照时不会覆盖它。
					const LONG left = negativeOrigin_ ? -1920 : 0;
					const LONG top = negativeOrigin_ ? -240 : 0;
					const LONG factor = screenFactor ? screenFactor : 1;
					const LONG width = fieldDisplay ? 2880 : 1920 * factor;
					const LONG height = fieldDisplay ? 1920 : 1080 * factor;
					monitor_.bounds = { left, top, left + width, top + height };
					monitor_.workArea = { left, top, monitor_.bounds.right, top + height - (fieldDisplay ? 96 : 40 * factor) };
					monitor_.pixelWidth = width;
					monitor_.pixelHeight = height;
					monitor_.effectiveDpiX = monitor_.effectiveDpiY = static_cast<UINT>(
						std::lround(USER_DEFAULT_SCREEN_DPI * scale_));
					monitor_.primary = monitor_.fallback = true;
				}
				auto display = std::make_shared<Inkeys::Display::Snapshot>();
				display->generation = actualDisplay ? actualDisplay->generation : 1;
				display->monitors = { monitor_ };
				display->primaryIndex = 0;
				display->virtualBounds = monitor_.bounds;
				display->topology = actualDisplay ? actualDisplay->topology
					: Inkeys::Display::DisplayTopology::Unknown;
				display->fallback = actualDisplay ? actualDisplay->fallback : true;

				owner_->specTarget.Discard();
				owner_->barWindow.x = monitor_.bounds.left;
				owner_->barWindow.y = monitor_.bounds.top;
				owner_->barWindow.w = static_cast<unsigned>(monitor_.bounds.right - monitor_.bounds.left);
				owner_->barWindow.h = static_cast<unsigned>(monitor_.bounds.bottom - monitor_.bounds.top);
				owner_->barState.drawAttribute = owner_->barState.moreExpanded = false;
				(void)owner_->InitializeStartupPlacement(
					Inkeys::UI::StartupPlacement::CenteredBottomBar);
				InitializeUI(*owner_);
				owner_->barStyle.dpiZoom = 1.0;
				owner_->barStyle.configZoom = syntheticDisplay ? 1.0 : scale_;
				owner_->barStyle.zoom = scale_;
				owner_->barState.widgetPosition.mainBar = !left_;
				owner_->barState.widgetPosition.primaryBar = false;
				if (!presetsInitialized_)
				{
					owner_->barButtonSet.PresetInitialization();
					owner_->barButtonSet.RegisterBuiltInComponents();
					presetsInitialized_ = true;
				}
				owner_->barButtonSet.Load();
				owner_->barButtonSet.StateUpdate();
				owner_->barMedia.LoadFormat();
				owner_->ConfigureLocalizedTypography();
				SetContentStateUpdatesReady(true);
				SetCurrentPageHasContent(false);
				if (!SetTool(false)) return false;
				(void)owner_->InitializeStartupPlacement(
					Inkeys::UI::StartupPlacement::CenteredBottomBar);
				owner_->barState.widgetPosition.mainBar = !left_;
				owner_->barState.widgetPosition.primaryBar = false;
				owner_->PublishDisplaySnapshot(display);
				serialAtInitialize_ = owner_->BottomDockPresentedSnapshot().serial;
				BarMainBarContentReplayCallback replay;
				if (verifyPixels_)
				{
					referenceRenderer_ = std::make_unique<UIRendering>(MakeMainBarRenderingServices(owner_));
					referenceRenderer_->ConfigureLocalizedTypography();
					referenceTarget_ = std::make_unique<FrameTarget>(*referenceRenderer_);
					replay = [this](const BarMainBarContentReplay& content)
					{
						if (verifyPixels_ && !CompareFullFrame(content)) ++pixelDiff_;
					};
				}
				mainFrame_ = CreateBarOffscreenRenderCallback(*owner_, [&](const UPDATELAYEREDWINDOWINFO& info)
					{
						if (!ReceivePresentation(info) || !info.pptDst)
						{
							++rejectedMappingAttempts_;
							return FALSE;
						}
						WorkspaceCenteringUlw sample;
						sample.destination = *info.pptDst;
						sample.source = *info.pptSrc;
						sample.size = *info.psize;
						sample.fullReplacement = info.prcDirty == nullptr;
						if (info.prcDirty) sample.dirty = *info.prcDirty;
						const auto target = owner_->specTarget.PixelSize();
						const bool sourceValid = sample.source.x >= 0 && sample.source.y >= 0
							&& static_cast<unsigned long long>(sample.source.x)
								+ static_cast<unsigned long long>(sample.size.cx) <= target.width
							&& static_cast<unsigned long long>(sample.source.y)
								+ static_cast<unsigned long long>(sample.size.cy) <= target.height;
						if (!sourceValid)
						{
							++rejectedMappingAttempts_;
							return FALSE;
						}
						attemptedUlw_ = sample;
						RecordWindowEvent(false, sample.destination);
						if (failNextPresent_)
						{
							failNextPresent_ = false;
							++injectedPresentFailures_;
							return FALSE;
						}
						if (native_.window)
						{
							if (!UpdateLayeredWindowIndirect(native_.window, &info))
							{
								std::fprintf(stderr, "[BarIndicatorULW] case=%s error=%lu\n", caseName_.c_str(), GetLastError());
								++rejectedMappingAttempts_;
								return FALSE;
							}
							++native_.commits;
							if (!sample.fullReplacement && (sample.dirty.right - sample.dirty.left < sample.size.cx ||
								sample.dirty.bottom - sample.dirty.top < sample.size.cy)) ++native_.partial;
						}
						if (verifyPixels_)
						{
							std::vector<std::uint32_t> source;
							if (!SaveTransitionPixels({}, info, &source)) ++pixelDiff_;
							else if (sample.fullReplacement || retained_.empty()) retained_ = std::move(source);
							else if (retained_.size() != source.size() || sample.dirty.left < 0 || sample.dirty.top < 0
								|| sample.dirty.right > sample.size.cx || sample.dirty.bottom > sample.size.cy
								|| IsBarWindowRectEmpty(sample.dirty)) ++pixelDiff_;
							else
							{
								// 模拟 ULW 仅替换提交的客户区，旧像素随 HWND 一起平移。
								for (LONG y = sample.dirty.top; y < sample.dirty.bottom; ++y)
								{
									const auto offset = static_cast<size_t>(y) * sample.size.cx + sample.dirty.left;
									std::copy_n(source.begin() + offset, sample.dirty.right - sample.dirty.left, retained_.begin() + offset);
								}
							}
						}
						if (pixelPhase_ && (pixelFrame_ == 1 || pixelFrame_ == 6 || pixelFrame_ == 15 || pixelFrame_ == 25)
							&& GetEnvironmentVariableW(L"INKEYS_UI3_TRANSITION_PIXELS", nullptr, 0) != 0)
						{
							const auto path = std::filesystem::path(L"TestResults/ui3-workspace-centering/pixels");
							std::filesystem::create_directories(path);
							if (!SaveTransitionPixels(path / (caseName_ + "-" + pixelPhase_ + "-" + std::to_string(pixelFrame_) + ".bgra"), info))
								++rejectedMappingAttempts_;
						}
						lastWindow_ = sample;
						presentedUlw_ = sample;
						return TRUE;
					}, std::move(replay));
				if (!mainFrame_) return Fail("offscreen callback creation failed");
				frameTime_ = Clock::now();
				frameOrigin_ = frameTime_;
				if (!Settle()) return false;
				if (left_ && !PrepareLeftBaseline(display)) return false;
				const auto snapshot = owner_->BottomDockPresentedSnapshot();
				const double expected = ResolveBarBottomDockMonitorCenterScreenX(snapshot.monitorBounds);
				if (!snapshot.serial || snapshot.serial == serialAtInitialize_
					|| snapshot.mode != BarBottomDockMode::BottomDocked
					|| snapshot.centerMode != BarBottomDockCenterMode::Centered
					|| snapshot.centerPhase != BarBottomDockPhase::Stable || owner_->barState.fold
					|| owner_->barState.widgetPosition.mainBar != !left_
					|| std::abs(snapshot.visualBodyCenterScreenX - expected) > WorkspaceCenteringTolerance)
					return Fail("initial centered expanded baseline is invalid");
				std::fprintf(stderr, "[UI3WorkspaceCentering] case=%s baseline center=%.9f zoom=%.6f serial=%llu\n",
					caseName_.c_str(), snapshot.visualBodyCenterScreenX, snapshot.zoom,
					static_cast<unsigned long long>(snapshot.serial));
				return true;
			}

			bool PrepareLeftBaseline(const Inkeys::Display::SnapshotPtr& display)
			{
				if (!display || display->monitors.size() != 1)
					return Fail("left setup requires one known monitor");
				const auto mainButton = owner_->superellipseMap[BarUISetSuperellipseEnum::MainButton];
				const auto mainBar = owner_->shapeMap[BarUISetShapeEnum::MainBar];
				const auto presented = owner_->BottomDockPresentedSnapshot();
				if (!mainButton || !mainBar || !presented.serial)
					return Fail("left setup lacks a presented right baseline");
				const double zoom = (std::max)(0.000001, presented.zoom);
				const double buttonStroke = mainButton->ft.has_value()
					? (std::max)(0.0, static_cast<double>(mainButton->ft->val)) : 0.0;
				const double barStroke = mainBar->ft.has_value()
					? (std::max)(0.0, static_cast<double>(mainBar->ft->val)) : 0.0;
				const double monitorCenterLocal = (
					ResolveBarBottomDockMonitorCenterScreenX(presented.monitorBounds)
					- presented.monitorOrigin.x - presented.directTranslation.x) / zoom;
				const auto leftPlacement = ResolveBarBottomDockCenteredRootPlacement(
					monitorCenterLocal, mainButton->w.val + buttonStroke,
					-mainBar->x.val, mainBar->w.val + barStroke);
				if (!leftPlacement.valid) return Fail("left setup target is invalid");
				const double targetRootScreen = presented.monitorOrigin.x
					+ leftPlacement.mainCenterDip * zoom;
				if (targetRootScreen <= presented.mainCenterScreenX)
					return Fail("left setup does not require a rightward free move");

				// Free 下复用生产换屏钳制移动根，再恢复原显示器并由既有自动居中捕获接管。
				owner_->ClearBottomDockCenterForFold();
				owner_->UpdateRendering(false);
				auto shifted = std::make_shared<Inkeys::Display::Snapshot>(*display);
				auto& monitor = shifted->monitors.front();
				const double halfWidth = (mainButton->w.val + buttonStroke) * zoom / 2.0;
				const LONG newLeft = static_cast<LONG>(std::ceil(targetRootScreen - halfWidth));
				const LONG delta = newLeft - monitor.bounds.left;
				const auto shift = [delta](RECT& rect)
					{
						rect.left += delta; rect.right += delta;
					};
				shift(monitor.bounds); shift(monitor.workArea); shift(shifted->virtualBounds);
				owner_->PublishDisplaySnapshot(shifted);
				if (!Settle()) return false;
				owner_->PublishDisplaySnapshot(display);
				if (!Settle()) return false;
				owner_->barState.widgetPosition.mainBar = false;
				owner_->RequestBottomDockCenterAfterExpand();
				owner_->UpdateRendering(false);
				return Settle();
			}

			bool Step(const char* phase, WorkspaceCenteringStats* stats,
				unsigned phaseFrame, bool intermediate)
			{
				presentedUlw_.reset(); attemptedUlw_.reset();
				const auto before = owner_->BottomDockPresentedSnapshot();
				const unsigned presentFailuresBefore = injectedPresentFailures_;
				const bool resumedFromIdle = lastResult_ == Pipeline::FrameResult::Idle;
				const double frameTimeMs = std::chrono::duration<double, std::milli>(
					frameTime_ - frameOrigin_).count();
				pixelPhase_ = phase; pixelFrame_ = phaseFrame;
				const auto result = mainFrame_(Pipeline::FrameContext{
					Pipeline::GetDeviceEpoch(), Pipeline::GetSharedAssets(), frameTime_ });
				pixelPhase_ = nullptr;
				frameTime_ += std::chrono::milliseconds(16);
				++frameOrdinal_;
				if (result == Pipeline::FrameResult::DeviceLost)
					return Fail("render device lost");
				lastResult_ = result;
				const auto after = owner_->BottomDockPresentedSnapshot();
				if (injectedPresentFailures_ != presentFailuresBefore)
				{
					if (after.serial != before.serial)
						return Fail("failed present advanced the successful snapshot");
					++observedFailureSerialHolds_;
					verifyFullReplacementRetry_ = true;
					std::fprintf(stderr,
						"[UI3WorkspaceCentering] case=%s phase=%s injectedFailureSerialHeld=%llu\n",
						caseName_.c_str(), phase, static_cast<unsigned long long>(after.serial));
				}
				if (rejectedMappingAttempts_)
				{
					const unsigned rejected = std::exchange(rejectedMappingAttempts_, 0u);
					if (stats) stats->mappingFailures += rejected;
					return Fail("present sink rejected an invalid ULW/source tuple");
				}
				if (after.serial == before.serial) return true;
				if (after.serial < before.serial || !presentedUlw_)
					return Fail("successful serial lacks its ULW tuple");
				const auto target = owner_->specTarget.PixelSize();
				const auto& ulw = *presentedUlw_;
				const bool sourceValid = ulw.source.x >= 0 && ulw.source.y >= 0
					&& ulw.size.cx > 0 && ulw.size.cy > 0
					&& static_cast<unsigned long long>(ulw.source.x)
						+ static_cast<unsigned long long>(ulw.size.cx) <= target.width
					&& static_cast<unsigned long long>(ulw.source.y)
						+ static_cast<unsigned long long>(ulw.size.cy) <= target.height;
				if (!sourceValid)
				{
					if (stats) ++stats->mappingFailures;
					std::fprintf(stderr,
						"[UI3WorkspaceCentering] case=%s phase=%s frame=%u serial=%llu source=(%ld,%ld) size=(%ld,%ld) target=(%u,%u)\n",
						caseName_.c_str(), phase, phaseFrame,
						static_cast<unsigned long long>(after.serial), ulw.source.x, ulw.source.y,
						ulw.size.cx, ulw.size.cy, target.width, target.height);
					return Fail("pptSrc + psize escapes the real target");
				}
				const bool dirtyValid = ulw.fullReplacement
					|| (ulw.dirty.left >= 0 && ulw.dirty.top >= 0
						&& ulw.dirty.right > ulw.dirty.left && ulw.dirty.bottom > ulw.dirty.top
						&& ulw.dirty.right <= ulw.size.cx && ulw.dirty.bottom <= ulw.size.cy);
				if (!dirtyValid) return Fail("partial present dirty escapes the submitted source");
				if (verifyFullReplacementRetry_)
				{
					if (!ulw.fullReplacement && !(verifyPixels_ && SameBarWindowRect(ulw.dirty, RECT{ 0, 0, ulw.size.cx, ulw.size.cy }))) return Fail("present failure retry was not a full replacement");
					verifyFullReplacementRetry_ = false;
				}
				const auto presentedRootXDip = [](const auto& snapshot)
					{
						return (snapshot.mainCenterScreenX - snapshot.monitorOrigin.x
							- snapshot.directTranslation.x) / snapshot.zoom
							- snapshot.horizontalMapping.rigidGripTranslationXDip;
					};
				if (stats && std::abs(presentedRootXDip(after) - presentedRootXDip(before))
					> WorkspaceCenteringTolerance && !ulw.fullReplacement)
					return Fail("root X movement did not use a full window replacement");
				if (!stats) return true;
				if (after.mode != BarBottomDockMode::BottomDocked
					|| after.centerMode != BarBottomDockCenterMode::Centered
					|| after.centerPhase != BarBottomDockPhase::Stable || owner_->barState.fold)
					return Fail("workspace phase left the expanded stable centered bottom dock");
				const auto mainButton = owner_->superellipseMap[BarUISetSuperellipseEnum::MainButton];
				const auto mainBar = owner_->shapeMap[BarUISetShapeEnum::MainBar];
				if (!mainButton || !mainBar) return Fail("main geometry missing after present");
				const double yStep = std::abs(after.mainCenterScreenY - before.mainCenterScreenY);
				if (stats->presented == 0 && resumedFromIdle) stats->firstIdleYJump = yStep;
				if (yStep > 0.01) ++stats->verticalMovingFrames;
				stats->maximumYStep = (std::max)(stats->maximumYStep, yStep);
				++stats->presented;
				const double expected = ResolveBarBottomDockMonitorCenterScreenX(after.monitorBounds);
				const double error = after.visualBodyCenterScreenX - expected;
				if (std::abs(error) > stats->maximumError)
				{
					stats->maximumError = std::abs(error);
					stats->worstFrame = phaseFrame;
				}
				if (intermediate)
				{
					++stats->intermediatePresented;
					stats->maximumIntermediateError = (std::max)(
						stats->maximumIntermediateError, std::abs(error));
				}
				stats->minimumWidth = (std::min)(stats->minimumWidth,
					static_cast<double>(mainBar->w.val));
				stats->maximumWidth = (std::max)(stats->maximumWidth,
					static_cast<double>(mainBar->w.val));
				stats->minimumY = (std::min)(stats->minimumY, after.mainCenterScreenY);
				stats->maximumY = (std::max)(stats->maximumY, after.mainCenterScreenY);
				samples_ << caseName_ << ',' << phase << ',' << phaseFrame << ',' << frameOrdinal_
					<< ',' << frameTimeMs << ',' << (resumedFromIdle ? 0.0 : 0.016)
					<< ',' << after.serial << ',' << after.transitionSerial << ',' << after.displaySerial
					<< ',' << static_cast<unsigned>(after.mode) << ',' << static_cast<unsigned>(after.centerMode)
					<< ',' << static_cast<unsigned>(after.centerPhase) << ',' << error
					<< ',' << after.visualBodyCenterScreenX << ',' << expected
					<< ',' << after.mainCenterScreenX << ',' << after.mainCenterScreenY
					<< ',' << mainButton->x.val << ',' << mainBar->x.val << ',' << mainBar->w.val
					<< ',' << after.zoom << ',' << after.directTranslation.x << ',' << after.directTranslation.y
					<< ',' << ulw.destination.x << ',' << ulw.destination.y
					<< ',' << ulw.source.x << ',' << ulw.source.y << ',' << ulw.size.cx << ',' << ulw.size.cy
					<< ',' << target.width << ',' << target.height << ',' << ulw.fullReplacement
					<< ',' << ulw.dirty.left << ',' << ulw.dirty.top << ',' << ulw.dirty.right << ',' << ulw.dirty.bottom << '\n';
				return true;
			}

			bool Settle()
			{
				for (unsigned frame = 0; frame < 180; ++frame)
				{
					if (!Step("Settle", nullptr, frame, false)) return false;
					if (frame > 0 && lastResult_ == Pipeline::FrameResult::Idle) return true;
				}
				return Fail("production animation did not settle");
			}

			void Report(const char* phase, const WorkspaceCenteringStats& stats,
				bool requireGeometry, bool expectVerticalMovement)
			{
				const double widthTravel = stats.presented
					? stats.maximumWidth - stats.minimumWidth : 0.0;
				const double verticalTravel = stats.presented
					? stats.maximumY - stats.minimumY : 0.0;
				const bool passed = stats.presented >= (requireGeometry ? 12u : 1u)
					&& stats.maximumError <= WorkspaceCenteringTolerance
					&& (!requireGeometry || stats.intermediatePresented > 0)
					&& (!requireGeometry || widthTravel > 0.01)
					&& (!expectVerticalMovement || (verticalTravel > 0.01
						&& stats.verticalMovingFrames >= 2
						&& stats.firstIdleYJump <= WorkspaceCenteringTolerance
						&& stats.maximumYStep <= verticalTravel * 0.25 + WorkspaceCenteringTolerance));
				if (!passed) ++failures_;
				std::fprintf(stderr,
					"[UI3WorkspaceCentering] case=%s phase=%s presents=%u intermediatePresents=%u widthTravel=%.6f yTravel=%.6f yMovingFrames=%u firstIdleYJump=%.6f maxYStep=%.6f maxCenterError=%.9f intermediateError=%.9f worstFrame=%u mappingFailures=%u result=%s\n",
					caseName_.c_str(), phase, stats.presented, stats.intermediatePresented,
					widthTravel, verticalTravel, stats.verticalMovingFrames, stats.firstIdleYJump,
					stats.maximumYStep, stats.maximumError, stats.maximumIntermediateError,
					stats.worstFrame, stats.mappingFailures, passed ? "PASS" : "FAIL");
			}

			bool CheckParkedPhase(const char* phase, WorkspaceScene next, unsigned frames)
			{
				const auto before = owner_->BottomDockPresentedSnapshot();
				const auto body = owner_->shapeMap[BarUISetShapeEnum::MainBar];
				const auto root = owner_->superellipseMap[BarUISetSuperellipseEnum::MainButton];
				if (!body || !root || !before.serial) return Fail("missing parked bar geometry");
				const double width = body->w.val, x = root->x.val, y = root->y.val;
				const auto dock = owner_->IsBottomDockLayoutLocked();
				const auto center = owner_->IsCenteredBottomDock();
				if (!workspaceScope_->Set(next)) return Fail("workspace commit rejected");
				SetWhiteboardActive(next == WorkspaceScene::Whiteboard);
				for (unsigned frame = 0; frame < frames; ++frame)
				{
					if (!Step(phase, nullptr, frame, false)) return false;
					const auto after = owner_->BottomDockPresentedSnapshot();
					if (attemptedUlw_ || after.serial != before.serial || root->x.val != x || root->y.val != y
						|| body->w.val != width || owner_->IsBottomDockLayoutLocked() != dock
						|| owner_->IsCenteredBottomDock() != center)
						return Fail("whiteboard workspace changed or presented the parked desktop bar");
				}
				std::fprintf(stderr, "[UI3WorkspaceCentering] case=%s phase=%s frames=%u presents=0 result=PASS\n",
					caseName_.c_str(), phase, frames);
				return true;
			}

			bool RunPhase(const char* phase, const std::function<void()>& activate,
				bool expectVerticalMovement, bool injectPresentFailure = false)
			{
				if (!SetTool(false) || !Settle()) return false;
				WorkspaceCenteringStats stats;
				// 行程从最后成功帧开始；还须检查多个 Y 移动帧，不能把首帧瞬移算作动画。
				const auto before = owner_->BottomDockPresentedSnapshot();
				stats.minimumY = stats.maximumY = before.mainCenterScreenY;
				if (const auto mainBar = owner_->shapeMap[BarUISetShapeEnum::MainBar])
					stats.minimumWidth = stats.maximumWidth = static_cast<double>(mainBar->w.val);
				activate();
				for (unsigned frame = 0; frame < 52; ++frame)
				{
					if (frame == 6 && !SetTool(true)) return false;
					if (frame == 18 && !SetTool(false)) return false;
					if (frame == 10 && injectPresentFailure) failNextPresent_ = true;
					if (!Step(phase, &stats, frame, frame < 25)) return false;
				}
				if (injectPresentFailure && (failNextPresent_ || injectedPresentFailures_ != 1
					|| observedFailureSerialHolds_ != 1 || verifyFullReplacementRetry_))
					return Fail("injected present failure did not complete full retry recovery");
				Report(phase, stats, true, expectVerticalMovement);
				return true;
			}

			bool RunRapidReverse()
			{
				if (!SetTool(false) || !Settle()) return false;
				const auto runShort = [&](const char* phase, const std::function<void()>& activate,
					unsigned frames)
					{
						WorkspaceCenteringStats stats;
						activate();
						for (unsigned frame = 0; frame < frames; ++frame)
							if (!Step(phase, &stats, frame, true)) return false;
						const bool finalLeave = std::string_view(phase).starts_with("RapidFinalLeave");
						Report(phase, stats, false, finalLeave);
						return true;
					};
				if (!runShort("RapidEnterPpt", [&] { workspaceScope_->Set(WorkspaceScene::Presentation); PublishPptSession(1, true, nullptr); }, 6)) return false;
				if (!CheckParkedPhase("RapidPptToWhiteboard", WorkspaceScene::Whiteboard, 6)) return false;
				// 首帧只解除停放，动画时钟的零步长保证回到离开时的位置。
				// 此前 PPT 入场仍在途，从下一拍续播，不要求原有 PPT 动画静止。
				const auto parked = owner_->BottomDockPresentedSnapshot();
				const double parkedWidth = owner_->shapeMap[BarUISetShapeEnum::MainBar]->w.val;
				if (!workspaceScope_->Set(WorkspaceScene::Presentation)) return Fail("PPT resume rejected");
				SetWhiteboardActive(false);
				if (!Step("RapidWhiteboardToPpt", nullptr, 0, false)) return false;
				const auto resumed = owner_->BottomDockPresentedSnapshot();
				if (resumed.mainCenterScreenX != parked.mainCenterScreenX || resumed.mainCenterScreenY != parked.mainCenterScreenY
					|| owner_->shapeMap[BarUISetShapeEnum::MainBar]->w.val != parkedWidth
					|| resumed.mode != parked.mode || resumed.centerMode != parked.centerMode)
					return Fail("resumed PPT animation jumped across the parked interval");
				for (unsigned frame = 1; frame < 6; ++frame)
					if (!Step("RapidWhiteboardToPpt", nullptr, frame, true)) return false;
				if (!runShort("RapidFinalLeave", [&] { workspaceScope_->Set(WorkspaceScene::Desktop); PublishPptSession(1, false, nullptr); }, 52)) return false;
				if (!runShort("RapidReenterPpt", [&] { workspaceScope_->Set(WorkspaceScene::Presentation); PublishPptSession(1, true, nullptr); }, 6)) return false;
				if (!runShort("RapidLeaveBeforeReenter", [&] { workspaceScope_->Set(WorkspaceScene::Desktop); PublishPptSession(1, false, nullptr); }, 6)) return false;
				if (!runShort("RapidReenterDuringLeave", [&] { workspaceScope_->Set(WorkspaceScene::Presentation); PublishPptSession(1, true, nullptr); }, 6)) return false;
				if (!runShort("RapidFinalLeaveAfterReenter", [&] { workspaceScope_->Set(WorkspaceScene::Desktop); PublishPptSession(1, false, nullptr); }, 52)) return false;
				return SetTool(false) && Settle();
			}

			// 设置页“场景进入策略”：进入前五种主栏状态 × 勾选/未勾选 × 三种方向，进入后与退出后的形态都必须符合契约。
			bool RunEntryPolicyMatrix()
			{
				struct Access : BarUISetClass
				{
					static void SetDockState(BarUISetClass& bar, bool docked, bool centered, bool folded)
					{
						(bar.*&Access::BeginBottomDockTransition)();
						(bar.*&Access::bottomDockMode).store(docked ? BarBottomDockMode::BottomDocked
							: BarBottomDockMode::Floating, std::memory_order_relaxed);
						(bar.*&Access::bottomDockCenterMode).store(centered ? BarBottomDockCenterMode::Centered
							: BarBottomDockCenterMode::Free, std::memory_order_relaxed);
						(bar.*&Access::bottomDockPhase).store(BarBottomDockPhase::Stable, std::memory_order_relaxed);
						(bar.*&Access::bottomDockCenterPhase).store(BarBottomDockPhase::Stable, std::memory_order_relaxed);
						(bar.*&Access::bottomDockElasticOffsetDip).store(0.0, std::memory_order_relaxed);
						(bar.*&Access::bottomDockCenterElasticOffsetDip).store(0.0, std::memory_order_relaxed);
						(bar.*&Access::bottomDockRecoveryActive).store(false, std::memory_order_relaxed);
						(void)(bar.*&Access::FinishBottomDockTransition)(true);
						bar.barState.fold = folded;
					}
				};
				auto& workspace = Inkeys::config.UI.Bar.Workspace;
				const int savedMask = workspace.Ppt.AutoDockMask.load(), savedDirection = workspace.Ppt.Direction.load();
				struct RestoreConfig
				{
					int mask, direction;
					~RestoreConfig()
					{
						Inkeys::config.UI.Bar.Workspace.Ppt.AutoDockMask = mask;
						Inkeys::config.UI.Bar.Workspace.Ppt.Direction = direction;
					}
				} restoreConfig{ savedMask, savedDirection };
				struct Pre { const char* name; bool docked, centered, folded; int bit; };
				const Pre states[] = {
					{ "BottomCentered", true, true, false, BarWorkspaceAutoDockBottom },
					{ "BottomFree", true, false, false, BarWorkspaceAutoDockBottom },
					{ "BottomFolded", true, false, true, BarWorkspaceAutoDockBottomFolded },
					{ "Floating", false, false, false, BarWorkspaceAutoDockFloating },
					{ "FloatingFolded", false, false, true, BarWorkspaceAutoDockFloatingFolded } };
				double traceMaxError = 0.0, traceMaxStep = 0.0, traceMaxScaleError = 0.0;
				unsigned traceReversals = 0;
				const auto runFrames = [&](const char* phase)
					{
						double previousX = std::numeric_limits<double>::quiet_NaN(), previousDelta = 0.0;
						traceMaxError = traceMaxStep = traceMaxScaleError = 0.0; traceReversals = 0;
						for (unsigned frame = 0; frame < 60; ++frame)
						{
							if (!Step(phase, nullptr, frame, false)) return false;
							const auto snapshot = owner_->BottomDockPresentedSnapshot();
							// 场景放置是程序性移动，不是吸附手势：主栏只能刚性平移/展开，不得被水平果冻拉伸或压缩。
							traceMaxScaleError = (std::max)(traceMaxScaleError,
								std::abs(snapshot.horizontalMapping.scaleX - 1.0));
							const double x = snapshot.mainCenterScreenX;
							if (std::isfinite(previousX))
							{
								const double delta = x - previousX;
								if (std::abs(delta) > 0.01)
								{
									if (previousDelta * delta < 0.0) ++traceReversals;
									previousDelta = delta;
								}
								traceMaxStep = (std::max)(traceMaxStep, std::abs(delta));
							}
							previousX = x;
							traceMaxError = (std::max)(traceMaxError, std::abs(snapshot.visualBodyCenterScreenX
								- ResolveBarBottomDockMonitorCenterScreenX(snapshot.monitorBounds)));
						}
						return Settle();
					};
				for (const auto& pre : states)
					for (const int mask : { 0, 15 })
						for (const int direction : { 0, 1, 2 })
						{
							if (!SetTool(false) || !Settle()) return false;
							Access::SetDockState(*owner_, pre.docked, pre.centered, pre.folded);
							owner_->UpdateRendering(false);
							if (!Settle()) return false;
							const bool baselineSide = owner_->barState.widgetPosition.mainBar;
							workspace.Ppt.AutoDockMask = mask;
							workspace.Ppt.Direction = direction;
							workspaceScope_->Set(WorkspaceScene::Presentation);
							PublishPptSession(1, true, nullptr);
							if (!runFrames("EntryPolicyEnter")) return false;
							const double enterError = traceMaxError, enterStep = traceMaxStep;
							const double enterScaleError = traceMaxScaleError;
							const unsigned enterReversals = traceReversals;
							const auto entered = owner_->BottomDockPresentedSnapshot();
							const bool takeOver = (mask & pre.bit) != 0;
							const bool expectedSide = takeOver && direction != 0 ? direction == 1 : baselineSide;
							bool entryOk;
							if (takeOver)
								entryOk = entered.mode == BarBottomDockMode::BottomDocked
									// 展开与居中不能互相覆盖：进入动画期间根 X 不得往返。
									&& enterReversals == 0
									&& entered.centerMode == BarBottomDockCenterMode::Centered
									&& entered.centerPhase == BarBottomDockPhase::Stable && !owner_->barState.fold
									&& owner_->barState.widgetPosition.mainBar == expectedSide
									&& std::abs(entered.visualBodyCenterScreenX
										- ResolveBarBottomDockMonitorCenterScreenX(entered.monitorBounds)) <= 0.05;
							else
								entryOk = (entered.mode == BarBottomDockMode::BottomDocked) == pre.docked
									&& owner_->barState.fold == pre.folded;
							entryOk = entryOk && enterScaleError <= WorkspaceCenteringTolerance;
							workspaceScope_->Set(WorkspaceScene::Desktop);
							PublishPptSession(1, false, nullptr);
							if (!runFrames("EntryPolicyLeave")) return false;
							const double leaveScaleError = traceMaxScaleError;
							const auto left = owner_->BottomDockPresentedSnapshot();
							const bool restoreOk = (left.mode == BarBottomDockMode::BottomDocked) == pre.docked
								&& (left.centerMode == BarBottomDockCenterMode::Centered) == pre.centered
								&& owner_->barState.fold == pre.folded
								&& owner_->barState.widgetPosition.mainBar == baselineSide
								&& leaveScaleError <= WorkspaceCenteringTolerance;
							std::fprintf(stderr,
								"[UI3WorkspaceCentering] case=%s phase=EntryPolicy pre=%s mask=%d direction=%d enter=%s restore=%s maxErr=%.2f maxStep=%.2f reversals=%u enterScaleErr=%.6f leaveScaleErr=%.6f\n",
								caseName_.c_str(), pre.name, mask, direction, entryOk ? "PASS" : "FAIL", restoreOk ? "PASS" : "FAIL", enterError, enterStep, enterReversals, enterScaleError, leaveScaleError);
							if (!entryOk || !restoreOk) ++failures_;
						}
				workspace.Ppt.AutoDockMask = savedMask;
				workspace.Ppt.Direction = savedDirection;
				// 回到居中展开基线，供后续用例继续使用。
				Access::SetDockState(*owner_, true, true, false);
				owner_->UpdateRendering(false);
				return Settle();
			}

			// 缩放倍率与 DPI 变化是程序性环境变化，不是吸附手势：主栏只能刚性缩放，
			// 不得把远端钉在上一成功像素上产生水平果冻（每个成功帧 scaleX 恒为 1）。
			bool RunProgrammaticRigidity()
			{
				struct Access : BarUISetClass
				{
					static void SetDockState(BarUISetClass& bar, bool docked, bool centered)
					{
						(bar.*&Access::BeginBottomDockTransition)();
						(bar.*&Access::bottomDockMode).store(docked ? BarBottomDockMode::BottomDocked
							: BarBottomDockMode::Floating, std::memory_order_relaxed);
						(bar.*&Access::bottomDockCenterMode).store(centered ? BarBottomDockCenterMode::Centered
							: BarBottomDockCenterMode::Free, std::memory_order_relaxed);
						(bar.*&Access::bottomDockPhase).store(BarBottomDockPhase::Stable, std::memory_order_relaxed);
						(bar.*&Access::bottomDockCenterPhase).store(BarBottomDockPhase::Stable, std::memory_order_relaxed);
						(bar.*&Access::bottomDockElasticOffsetDip).store(0.0, std::memory_order_relaxed);
						(bar.*&Access::bottomDockCenterElasticOffsetDip).store(0.0, std::memory_order_relaxed);
						(bar.*&Access::bottomDockRecoveryActive).store(false, std::memory_order_relaxed);
						(void)(bar.*&Access::FinishBottomDockTransition)(true);
						bar.barState.fold = false;
					}
				};
				const double baseConfigZoom = static_cast<double>(owner_->barStyle.configZoom);
				const auto restoreZoom = [&] { owner_->barStyle.configZoom = baseConfigZoom; };
				double maxScaleError = 0.0;
				unsigned viewportMisses = 0;
				const auto sample = [&]
					{
						// 同时检查比例与端点：视觉左右端必须等于布局端点，不能只看 scaleX。
						const auto snapshot = owner_->BottomDockPresentedSnapshot();
						const auto& mapping = snapshot.horizontalMapping;
						maxScaleError = (std::max)({ maxScaleError, std::abs(mapping.scaleX - 1.0),
							std::abs(mapping.visualLeftDip - mapping.baseLeftDip),
							std::abs(mapping.visualRightDip - mapping.baseRightDip) });
						// 刚性缩放后的主栏必须完整落在本次提交的窗口内，不能被旧倍率外框裁掉；
						// 越出显示器的部分由 barWindow 合法裁剪，先按显示器边界截断。
						if (presentedUlw_)
						{
							const double left = (std::max)(static_cast<double>(snapshot.monitorBounds.left),
								snapshot.monitorOrigin.x + snapshot.directTranslation.x
									+ mapping.visualLeftDip * snapshot.zoom);
							const double right = (std::min)(static_cast<double>(snapshot.monitorBounds.right),
								snapshot.monitorOrigin.x + snapshot.directTranslation.x
									+ mapping.visualRightDip * snapshot.zoom);
							if (left < presentedUlw_->destination.x - 1.0
								|| right > presentedUlw_->destination.x + presentedUlw_->size.cx + 1.0)
							{
								if (viewportMisses++ < 2)
									std::fprintf(stderr,
										"[UI3WorkspaceCentering] case=%s phase=ProgrammaticRigidity viewportMiss body=(%.1f,%.1f) window=(%ld,%ld) zoom=%.4f monitor=(%ld,%ld)\n",
										caseName_.c_str(), left, right, presentedUlw_->destination.x,
										presentedUlw_->destination.x + presentedUlw_->size.cx, snapshot.zoom,
										snapshot.monitorBounds.left, snapshot.monitorBounds.right);
							}
						}
					};
				const auto measure = [&](const char* phase, unsigned frames)
					{
						for (unsigned frame = 0; frame < frames; ++frame)
						{
							if (!Step(phase, nullptr, frame, false)) return false;
							sample();
						}
						return true;
					};
				// 每次环境变化都必须等到新的成功帧，避免未上屏时沿用上一档的恒等快照通过。
				const auto awaitPresent = [&](const char* phase, auto&& presented)
					{
						for (unsigned frame = 0; frame < 12; ++frame)
						{
							if (!Step(phase, nullptr, frame, false)) return false;
							sample();
							if (presented(owner_->BottomDockPresentedSnapshot())) return true;
						}
						return Fail("programmatic rigidity change was never presented");
					};
				const auto awaitNextSerial = [&](const char* phase)
					{
						const auto serial = owner_->BottomDockPresentedSnapshot().serial;
						return awaitPresent(phase, [serial](const auto& snapshot) { return snapshot.serial != serial; });
					};
				const auto publishDpi = [&](double factor)
					{
						auto monitor = monitor_;
						monitor.effectiveDpiX = monitor.effectiveDpiY = static_cast<UINT>(
							std::lround(static_cast<double>(monitor_.effectiveDpiX) * factor));
						auto display = std::make_shared<Inkeys::Display::Snapshot>();
						display->generation = 1;
						display->monitors = { monitor };
						display->primaryIndex = 0;
						display->virtualBounds = monitor.bounds;
						display->fallback = true;
						owner_->PublishDisplaySnapshot(display);
					};
				struct Pre { const char* name; bool docked, centered; };
				for (const Pre pre : { Pre{ "BottomCentered", true, true },
					Pre{ "BottomFree", true, false }, Pre{ "Floating", false, false } })
				{
					maxScaleError = 0.0;
					if (!SetTool(false) || !Settle()) return false;
					Access::SetDockState(*owner_, pre.docked, pre.centered);
					owner_->UpdateRendering(false);
					if (!Settle()) return false;
					// 一次性改倍率再还原，然后模拟滑块逐帧连续改倍率。
					maxScaleError = 0.0; viewportMisses = 0;
					for (const double factor : { 1.25, 1.0, 0.8, 1.0 })
					{
						owner_->barStyle.configZoom = baseConfigZoom * factor;
						owner_->UpdateRendering(false);
						if (!awaitNextSerial("RigidityZoomStep") || !measure("RigidityZoomStep", 30))
						{
							restoreZoom(); return false;
						}
					}
					for (unsigned step = 1; step <= 12; ++step)
					{
						owner_->barStyle.configZoom = baseConfigZoom * (1.0 + 0.04 * step);
						owner_->UpdateRendering(false);
						if (!awaitNextSerial("RigidityZoomSlide")) { restoreZoom(); return false; }
					}
					restoreZoom();
					owner_->UpdateRendering(false);
					if (!awaitNextSerial("RigidityZoomRestore") || !measure("RigidityZoomRestore", 40)
						|| !Settle()) return false;
					const double zoomScaleError = maxScaleError;
					const unsigned zoomViewportMisses = viewportMisses;
					// 非拖动 DPI 变化：底栏直接重算，悬浮走 0.4 秒位置/比例过渡，两者都不得形变。
					maxScaleError = 0.0; viewportMisses = 0;
					for (const double factor : { 1.25, 1.0 })
					{
						const auto displaySerial = owner_->BottomDockPresentedSnapshot().displaySerial;
						publishDpi(factor);
						if (!awaitPresent("RigidityDpi", [displaySerial](const auto& snapshot)
							{ return snapshot.displaySerial != displaySerial; })
							|| !measure("RigidityDpi", 40) || !Settle()) return false;
					}
					const double dpiScaleError = maxScaleError;
					const unsigned dpiViewportMisses = viewportMisses;
					const bool passed = zoomScaleError <= WorkspaceCenteringTolerance
						&& dpiScaleError <= WorkspaceCenteringTolerance
						&& zoomViewportMisses == 0 && dpiViewportMisses == 0;
					std::fprintf(stderr,
						"[UI3WorkspaceCentering] case=%s phase=ProgrammaticRigidity pre=%s zoomScaleErr=%.6f dpiScaleErr=%.6f viewportMisses=%u/%u result=%s\n",
						caseName_.c_str(), pre.name, zoomScaleError, dpiScaleError,
						zoomViewportMisses, dpiViewportMisses, passed ? "PASS" : "FAIL");
					if (!passed) ++failures_;
				}
				// 回到居中展开基线，供后续用例继续使用。
				Access::SetDockState(*owner_, true, true);
				owner_->UpdateRendering(false);
				return Settle();
			}

			bool RunRestoreAnimationsOff()
			{
				if (!SetTool(false) || !Settle()) return false;
				const double desktopY = owner_->BottomDockPresentedSnapshot().mainCenterScreenY;
				struct RestoreAnimation
				{
					bool enabled = static_cast<bool>(UiAnimationEnabled);
					~RestoreAnimation() { UiAnimationEnabled = enabled; }
				} restoreAnimation;
				UiAnimationEnabled = false;
				workspaceScope_->Set(WorkspaceScene::Presentation);
				PublishPptSession(1, true, nullptr);
				if (!Settle()) return false;
				workspaceScope_->Set(WorkspaceScene::Desktop);
				PublishPptSession(1, false, nullptr);
				if (!Step("AnimationsOffLeave", nullptr, 0, false)) return false;
				if (std::abs(owner_->BottomDockPresentedSnapshot().mainCenterScreenY - desktopY)
					> WorkspaceCenteringTolerance) return Fail("animations-off Leave did not restore Y immediately");
				return Settle();
			}

			double scale_ = 1.0;
			bool left_ = false;
			bool negativeOrigin_ = false;
			bool& presetsInitialized_;
			std::ofstream& samples_;
			std::string caseName_;
			BarUISetClass* owner_ = nullptr;
			std::optional<Inkeys::Testing::WorkspaceSceneScope> workspaceScope_;
			Inkeys::Display::MonitorInfo monitor_{};
			struct NativeTarget
			{
				HWND window = nullptr;
				unsigned commits = 0, partial = 0;
				~NativeTarget() { if (window) DestroyWindow(window); }
			} native_;
			bool verifyPixels_ = false;
			unsigned comparedFrames_ = 0, pixelDiff_ = 0;
			std::unique_ptr<UIRendering> referenceRenderer_;
			std::unique_ptr<FrameTarget> referenceTarget_;
			std::vector<std::uint32_t> retained_;
			std::function<Pipeline::FrameResult(const Pipeline::FrameContext&)> mainFrame_;
			WorkspaceCenteringUlw lastWindow_{};
			std::optional<WorkspaceCenteringUlw> presentedUlw_, attemptedUlw_;
			Clock::time_point frameTime_{};
			Clock::time_point frameOrigin_{};
			Pipeline::FrameResult lastResult_ = Pipeline::FrameResult::Idle;
			unsigned frameOrdinal_ = 0;
			unsigned rejectedMappingAttempts_ = 0;
			unsigned injectedPresentFailures_ = 0;
			unsigned observedFailureSerialHolds_ = 0;
			unsigned long long serialAtInitialize_ = 0;
			int failures_ = 0;
			bool failNextPresent_ = false;
			bool verifyFullReplacementRetry_ = false;
			double grabRatio_ = 0.5;
			double activeGrabRatio_ = 0.5;
			double presentedVisibleHeight_ = 81.0;
			std::vector<WorkspaceWindowEvent> windowEvents_;
			unsigned long long windowEventOrdinal_ = 0;
			const char* activeWindowPhase_ = nullptr;
			const char* pixelPhase_ = nullptr;
			unsigned pixelFrame_ = 0;
			unsigned directMoveCount_ = 0;
			unsigned prematureDirectMoves_ = 0;
			unsigned globalBarrierInjections_ = 0;
		};
	}

	static int RunUi3GeometryTests(bool bottomDock, bool panelCapacity = false)
	{
		SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
		_CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
		_CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
		const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		if (FAILED(com)) return 2;
		if (FAILED(Pipeline::Initialize())) { CoUninitialize(); return 3; }
		IdtFontFileLoader::IsLoaderInitialized();
		IdtFontCollectionLoader::IsLoaderInitialized();
		const std::array<UINT, 8> fonts{ IDR_TTF1, IDR_TTF7, IDR_TTF3, IDR_TTF8, IDR_NOTO_JP_REGULAR, IDR_NOTO_JP_BOLD, IDR_NOTO_KR_REGULAR, IDR_NOTO_KR_BOLD };
		const HRESULT fontResult = Pipeline::InitializeFontCollection(
			IdtFontFileLoader::GetLoader(), IdtFontCollectionLoader::GetLoader(), fonts);
		const std::filesystem::path directory = panelCapacity ? L"TestResults/ui3-panel-capacity" : bottomDock
			? L"TestResults/ui3-bottom-dock" : L"TestResults/ui3-workspace-centering";
		std::filesystem::create_directories(directory);
		const auto originalGlobalPath = globalPath;
		globalPath = (std::filesystem::absolute(directory) / L"runtime-config").wstring() + L"\\";
		std::filesystem::create_directories(std::filesystem::path(globalPath) / L"Inkeys/Config");
		std::ofstream samples(directory / L"samples.csv");
		if (panelCapacity) samples << "case,phase,frame,time_ms,serial,accepted,zoom,dest_x,dest_y,source_x,source_y,window_w,window_h,target_w,target_h,full_replacement,grows,shrinks,"
			"window_grows,window_shrinks,full_presents,generation,main_x,main_y,open,panel_scale_or_progress,"
			"shape_visible,below,opacity,panel_left,panel_top,panel_right,panel_bottom,palette_visible,palette_left,palette_top,palette_right,palette_bottom,"
			"motion_left,motion_top,motion_right,motion_bottom,reserve_left,reserve_top,reserve_right,reserve_bottom,injected_failure,attempt_w,attempt_h,dirty_l,dirty_t,dirty_r,dirty_b,dirty_area,window_area,full_reason,pixel_diff,requested_size,applied_size,bar_w,target_bar_w,target_bar_x,extra_dip,callback_ms,draw_ms,getdc_ms,offscreen_ms,width_changed,root_moved,partial_root,folded,front_key,selected_key,docked_count,fan_open\n";
		else if (bottomDock) samples << "case,phase,serial,transition_serial,successful,mode,center_mode,elastic,top,bottom,height_error,pointer_x,pointer_y,direct_x,direct_y,source_x,source_y,window_w,window_h,target_w,target_h,full_replacement,dest_x,dest_y,dirty_left,dirty_top,dirty_right,dirty_bottom,present_attempted,dock_phase,center_phase,frame_time_ms,main_bar_width,animations_enabled,grab_ratio,expected_top,top_error,transition_top_error,transition_bottom_error\n";
		else samples << "case,phase,phase_frame,attempt,frame_time_ms,animation_dt_s,presented_serial,transition_serial,display_serial,mode,center_mode,center_phase,center_error_px,visual_center_px,expected_center_px,main_center_x,main_center_y,main_button_x,main_bar_x,main_bar_width,zoom,direct_x,direct_y,dest_x,dest_y,source_x,source_y,window_w,window_h,target_w,target_h,full_replacement,dirty_left,dirty_top,dirty_right,dirty_bottom\n";
		UiAnimationEnabled = true;
		UiAnimationSpeedRate = 1.0;
		BarUiEdgeLightingEnabled = true;
		BarUiDynamicEdgeLightingEnabled = true;
		BarUiDebugModeEnabled = false;
		bool presetsInitialized = false;
		int failures = FAILED(fontResult) || !I18n::load(1, L"JSON", L"zh-CN") || !samples ? 1 : 0;
		if (bottomDock && !failures && Inkeys::Testing::TakeShard())
		{
			UiAnimationEnabled = false;
			WorkspaceCenteringFixture fixture(1.0, false, presetsInitialized, samples);
			failures += fixture.RunFoldedClickRelease();
			UiAnimationEnabled = true;
			for (double scale : { 1.25, 1.5, 2.0 })
			{
				WorkspaceCenteringFixture folded(scale, scale == 1.25, presetsInitialized, samples);
				failures += folded.RunFoldedCapacity();
			}
			WorkspaceCenteringFixture rapid(2.0, false, presetsInitialized, samples);
			failures += rapid.RunInterruptedExpand();
		}
		if (panelCapacity && !failures)
		{
			for (const bool left : {false, true})
			{
				if (!Inkeys::Testing::TakeShard()) continue;
				WorkspaceCenteringFixture fixture(2.0, left, presetsInitialized, samples);
				if (!fixture.RunPanelCapacity("Indicator", true)) ++failures;
			}
			if (Inkeys::Testing::TakeShard())
			{
				WorkspaceCenteringFixture overlay(2.0, false, presetsInitialized, samples);
				if (!overlay.RunPanelCapacity("IndicatorOverlay", true)) ++failures;
			}
			for (const double scale : { 1.25, 1.5 })
				for (const char* scenario : { "Indicator", "IndicatorTiming", "Resize" })
				{
					if (!Inkeys::Testing::TakeShard()) continue;
					WorkspaceCenteringFixture fixture(scale, scale == 1.5, presetsInitialized, samples);
					if (!fixture.RunPanelCapacity(scenario, true)) ++failures;
				}
			for (const bool compact : { false, true })
			{
				if (!Inkeys::Testing::TakeShard()) continue;
				WorkspaceCenteringFixture fixture(2.0, compact, presetsInitialized, samples);
				if (!fixture.RunPanelCapacity("Body", compact)) ++failures;
			}
			for (const double scale : { 1.25, 1.5, 2.0 })
			{
				for (const char* panel : { "More", "Recall", "Eraser", "Geometry" })
				{
					if (!Inkeys::Testing::TakeShard()) continue;
					WorkspaceCenteringFixture fixture(scale, false, presetsInitialized, samples);
					if (!fixture.RunPanelCapacity(panel, false)) ++failures;
				}
			}
			for (const char* panel : { "More", "Geometry" })
			{
				if (!Inkeys::Testing::TakeShard()) continue;
				WorkspaceCenteringFixture compact(2.0, false, presetsInitialized, samples);
				if (!compact.RunPanelCapacity(panel, true)) ++failures;
			}
		}
		else if (!failures)
			for (const double scale : { 1.0, 1.5 })
				for (const bool left : { false, true })
				{
					if (!bottomDock && !Inkeys::Testing::TakeShard()) continue;
					WorkspaceCenteringFixture fixture(scale, left, presetsInitialized, samples);
					if (bottomDock)
					{
						for (unsigned workspace = 0; workspace < 3; ++workspace)
						{
							if (!Inkeys::Testing::TakeShard()) continue;
							WorkspaceCenteringFixture dockFixture(scale, left, presetsInitialized, samples);
							failures += dockFixture.RunDockTransitions(workspace);
						}
					}
					else failures += fixture.Run();
				}
		if (!panelCapacity && !failures)
			for (const bool left : { false, true })
			{
				if (!bottomDock && !Inkeys::Testing::TakeShard()) continue;
				WorkspaceCenteringFixture fixture(1.0, left, presetsInitialized, samples, true);
				if (bottomDock)
				{
					for (unsigned workspace = 0; workspace < 3; ++workspace)
					{
						if (!Inkeys::Testing::TakeShard()) continue;
						WorkspaceCenteringFixture dockFixture(1.0, left, presetsInitialized, samples, true);
						failures += dockFixture.RunDockTransitions(workspace);
					}
				}
				else failures += fixture.Run();
			}
		if (bottomDock && !failures && Inkeys::Testing::TakeShard())
		{
			UiAnimationEnabled = false;
			WorkspaceCenteringFixture fixture(1.0, false, presetsInitialized, samples);
			failures += fixture.RunDockTransitions();
			UiAnimationEnabled = true;
		}
		// 收纳按缩放与尺寸各占一个分片；放在最后，不改变前面各项的分片位置。
		if (bottomDock && !failures)
		{
			for (const double scale : { 1.0, 1.5 })
				for (const bool compact : { false, true })
				{
					if (!Inkeys::Testing::TakeShard()) continue;
					WorkspaceCenteringFixture fixture(scale, compact, presetsInitialized, samples, scale == 1.0 && compact);
					failures += fixture.RunStow(compact);
				}
			DesktopBarInstance().barStyle.requestedSizeMode = static_cast<int>(BarSizeMode::Large);
		}
		DesktopBarInstance().specTarget.Discard();
		Pipeline::Shutdown();
		globalPath = originalGlobalPath;
		CoUninitialize();
		std::fprintf(stderr, "[UI3WorkspaceCentering] summary failures=%d result=%s\n",
			failures, failures ? "FAIL" : "PASS");
		return failures ? 1 : 0;
	}
	int RunBarPanelCapacityOffscreenTest() { return RunUi3GeometryTests(false, true); }
	int RunUi3WorkspaceCenteringTest()
	{
		// 性能模式仍复用生产协调器与现有离屏入口；不创建产品窗口。
		if (GetEnvironmentVariableW(L"INKEYS_UI3_TRANSITION_PERF", nullptr, 0) == 0)
			return RunUi3GeometryTests(false);
		SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
		const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		if (FAILED(com)) return 2;
		if (FAILED(Pipeline::Initialize())) { CoUninitialize(); return 3; }
		IdtFontFileLoader::IsLoaderInitialized(); IdtFontCollectionLoader::IsLoaderInitialized();
		const std::array<UINT,4> fonts{ IDR_TTF1, IDR_TTF7, IDR_TTF3, IDR_TTF8 };
		int failures = FAILED(Pipeline::InitializeFontCollection(IdtFontFileLoader::GetLoader(), IdtFontCollectionLoader::GetLoader(), fonts)) || !I18n::load(1,L"JSON",L"zh-CN");
		wchar_t setting[32]{};
		const bool configured = GetEnvironmentVariableW(L"INKEYS_UI3_TRANSITION_PERF",setting,32) != 0;
		const bool svgPilot = configured && std::wstring_view(setting) == L"svg-pilot";
		const bool pilot = svgPilot || (configured && std::wstring_view(setting) == L"pilot");
		const bool svgTimingEnabled = GetEnvironmentVariableW(L"INKEYS_UI3_TRANSITION_SVG_TIMING", nullptr, 0) != 0;
		unsigned cycles = pilot ? 2u : 30u;
		if (!pilot && GetEnvironmentVariableW(L"INKEYS_UI3_TRANSITION_CYCLES", setting, 32))
		{
			const int requested = _wtoi(setting);
			if (requested < 1 || requested > 30) { Pipeline::Shutdown(); CoUninitialize(); return 2; }
			cycles = static_cast<unsigned>(requested);
		}
		const std::filesystem::path directory = L"TestResults/ui3-workspace-transition/current";
		std::filesystem::create_directories(directory);
		const auto originalPath = globalPath;
		globalPath = (std::filesystem::absolute(directory)/L"runtime-config").wstring()+L"\\";
		std::filesystem::create_directories(std::filesystem::path(globalPath)/L"Inkeys/Config");
		std::ofstream samples(directory/L"geometry.csv"), summary(directory/L"summary.csv");
		summary << "scale,run,direction,cycles,commits,batch_p95_ms,batch_p99_ms,bar_p95_ms,compute_p95_ms,draw_p95_ms,getdc_p95_ms,interval_p95_ms,interval_p99_ms,target_changes,failures\n";
		UiAnimationEnabled=true; UiAnimationSpeedRate=1; BarUiEdgeLightingEnabled=true; BarUiDynamicEdgeLightingEnabled=true; BarUiDebugModeEnabled=false;
		bool initialized=false;
		for (double scale : {1.0,1.5,2.0})
		{
			if (pilot && scale != 1.0 && !(svgPilot && scale == 2.0)) continue;
			for (unsigned run=1;run<=(pilot?1u:3u);++run)
			{
				WorkspaceCenteringFixture fixture(scale,false,initialized,samples);
				failures += fixture.RunPerformance(cycles,run,directory,summary,svgTimingEnabled);
			}
		}
		DesktopBarInstance().specTarget.Discard(); Pipeline::Shutdown(); globalPath=originalPath; CoUninitialize();
		return failures?1:0;
	}
	int RunUi3BottomDockTransitionTest() { return RunUi3GeometryTests(true); }
#else
	int RunUi3BottomDockTransitionTest() { return 2; }
	int RunUi3WorkspaceCenteringTest()
	{
		return 2;
	}
#endif
}

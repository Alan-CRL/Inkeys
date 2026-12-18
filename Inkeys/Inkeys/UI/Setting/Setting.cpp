module;

#include "Setting.Wrap.h"

// ImFluent 使用 imgui_internal.h，升级 Dear ImGui 时必须同步验证固定快照。
#if IMGUI_VERSION_NUM != 19270
#error "Inkeys Setting requires Dear ImGui 1.92.7 (IMGUI_VERSION_NUM == 19270)"
#endif

#include "../../../IdtConfiguration.h"
#include "../../../IdtDraw.h"
#include "../../../IdtI18n.h"
#include "../../../IdtI18nKeys.g.h"
#include "../../../IdtImage.h"
#include "../../../IdtMagnification.h"
#include "../../../IdtOther.h"
#include "../../../IdtPlug-in.h"
#include "../../../IdtStart.h"
#include "../../../IdtState.h"
#include "../../Drawing/Draw3/Draw3.Bridge.h"
#include "../../Drawing/Draw3/Draw3.Product.h"
#include "../../Drawing/Draw3/Draw3.PalmEraser.h"
#include "../../Input/KeyboardShortcuts.h"
#include "../../Window/Window.Legacy.hpp"
#include "../../Window/Window.MessageDispatch.h"
#include "../../Window/Window.DiagnosticSnapshot.h"
#include "Setting.SessionState.h"
#include "imgui/misc/freetype/imgui_freetype.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <cmath>
#include <cstdint>
#include <map>
#include "../StartupPreview.Effect.h"
#include "Setting.Pages.h"
#include "Setting.Search.h"
#include "Setting.PerformanceDashboard.h"
#include "Setting.PageTransition.h"
#include "Setting.HomeEntryCache.h"
#include "Setting.EraserDemoGpu.h"
#include "../../../resource.h"
#include "Setting.FrameSubmission.h"
#include "Setting.PointerInput.h"
#include "Setting.Scroll.h"
#include "../../../SuperTop/IdtSuperTop.h"
#include "../../Helper/Helper.Fatal.h"

#include <shlobj.h>
#include <shlwapi.h>
#include <dwmapi.h>
#include <tpcshrd.h>
#include <d2dbasetypes.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <chrono>
#include <condition_variable>
#include <coroutine>
#include <deque>
#include <mutex>
#include <optional>
#include <stop_token>
#include <atomic>
#include <unordered_map>
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "dwmapi.lib")

#ifdef MessageBox
#undef MessageBox
#endif

module Inkeys.UI.Setting;

import Inkeys.Display;
import Inkeys.UI.Bar;
import Inkeys.UI.Ppt;
import Inkeys.UI.PageControl;
import Inkeys.UI.RenderPipeline;
import Inkeys.Helper.Thread;
import Inkeys.Helper.ProcessScheduling;
import Inkeys.Net.Update;
import Inkeys.Load;
import Inkeys.Other.Inputs;
import Inkeys.Conv.Text;
import Inkeys.Helper.CrashHandler;
import Inkeys.Other.Config;
import Inkeys.UI.Bar.LayoutModel;
import Inkeys.Window;
import Inkeys.UI.MessageBox;
import Inkeys.UI.StartupPlacement;
import Inkeys.Plugin.BarCatalog;
import Inkeys.Drawing.Draw3.contact_measurement;
#include "Setting.ComponentEditor.h"
#include "Setting.Plugins.h"
#include "Setting.IconTextures.h"

using namespace Inkeys::UI::UI3;

// 从 imgui_impl_win32.cpp 中前向声明消息处理器
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandlerEx(
	HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam, ImGuiIO& io);

using namespace std;
namespace Design = Inkeys::UI::Setting::Design;
namespace SettingSearch = Inkeys::UI::Setting::Search;

// 输入控件处理本帧编辑后，只有展示结果时才取快照。提示与确认跳转共用本次条件。
void SettingSearch::State::ReadEraserConditions()
{
	const auto eraser = EraserPreferencesSnapshot();
	conditions.eraserAutomatic = eraser.automaticEnabled;
	using Inkeys::Drawing::Draw3::SpeedEraser::EraserKind;
	conditions.speedTouch = eraser.entries[2].kind == EraserKind::Speed;
	conditions.speedTip = eraser.entries[3].kind == EraserKind::Speed;
	conditions.speedTail = eraser.entries[4].kind == EraserKind::Speed;
	conditions.palmDynamic = PalmEraserPreferencesSnapshot().sizeMode == 0;
}

namespace
{
	// 控件与索引从同一声明读取稳定标识和原始标题键。
	namespace SettingRows
	{
		struct Row
		{
			const char* id;
			const char* title;
			const char* description;
			Design::NavigationDestination destination;
			Design::DrawingSubpage drawing;
		};
#define SEARCH_NAMED(name, id, page, section, detail, title, description, options, parent) \
		constexpr Row name{ id, title, description, { Design::PageId::page, Design::Section::section }, Design::DrawingSubpage::detail };
#include "Setting.Search.Pages.def"
#include "Setting.Search.def"
#undef SEARCH_NAMED
		static_assert(std::string_view(SettingRows::ComponentClassislandClassswap.id) == Inkeys::BarComponentId::ClassislandClassswap);
		static_assert(std::string_view(SettingRows::ComponentClassislandProfile.id) == Inkeys::BarComponentId::ClassislandProfile);
		static_assert(std::string_view(SettingRows::ComponentClassislandSettings.id) == Inkeys::BarComponentId::ClassislandSettings);
		static_assert(std::string_view(SettingRows::ComponentNamePicker.id) == Inkeys::BarComponentId::NamePicker);
		static_assert(std::string_view(SettingRows::ComponentKeyboardAltF4.id) == Inkeys::BarComponentId::KeyboardAltF4);
		static_assert(std::string_view(SettingRows::ComponentKeyboardesc.id) == Inkeys::BarComponentId::Keyboardesc);
		static_assert(std::string_view(SettingRows::ComponentLockWorkStation.id) == Inkeys::BarComponentId::LockWorkStation);
		static_assert(std::string_view(SettingRows::ComponentDesktop.id) == Inkeys::BarComponentId::Desktop);
		static_assert(std::string_view(SettingRows::ComponentControl.id) == Inkeys::BarComponentId::Control);
		static_assert(std::string_view(SettingRows::ComponentTaskmgr.id) == Inkeys::BarComponentId::Taskmgr);
		static_assert(std::string_view(SettingRows::ComponentExplorer.id) == Inkeys::BarComponentId::Explorer);
		static_assert(std::string_view(SettingRows::ComponentUserDivider.id) == Inkeys::BarButtonId::UserDivider);

		SettingSearch::Target RelatedTarget(Design::RelatedSetting related)
		{
			using Link = Design::RelatedSetting;
			using Target = SettingSearch::Target;
			// 复用真实编辑行的声明，关联入口本身不进入搜索索引。
			auto row = [](const Row& item) {
				return Target{ Target::Kind::Row, item.destination, item.drawing, item.id };
			};
			switch (related)
			{
			case Link::Layout: return { Target::Kind::Page, { Design::PageId::Components } };
			case Link::SuperTop:
			{
				Target target{ Target::Kind::Page, SuperTop.destination };
				target.builtin = Target::Builtin::SuperTop;
				return target;
			}
			case Link::Device: return row(PaintDevice);
			case Link::Performance: return row(CanvasFrameRate);
			case Link::Position: return row(StartupPlacement);
			case Link::Collapse:
			{
				static constexpr std::array group{ CollapseDrawing.id, CollapseErasing.id, CollapseDragging.id, CollapseOutsideClick.id };
				auto target = row(CollapseDrawing);
				target.group = group;
				return target;
			}
			case Link::Cache: return row(CacheTier);
			case Link::Animation: return row(AnimationRate);
			default: return {};
			}
		}
	}
}


namespace
{
	using Inkeys::UI::RenderPipeline::FrameContext;
	using Inkeys::UI::RenderPipeline::FrameResult;

	atomic<bool> settingInitialized = false;
	atomic<bool> settingSessionShouldStop = false;
	atomic<bool> settingWindowActive = true;
	Inkeys::UI::Setting::BackdropMode settingPaletteBackdropMode =
		Inkeys::UI::Setting::BackdropMode::Solid; // 仅渲染线程：与已应用的 palette 同批冻结。
	atomic<Inkeys::UI::Setting::BackdropMode> settingBackdropMode =
		Inkeys::UI::Setting::BackdropMode::Solid;
	atomic<Inkeys::UI::Setting::InteractiveWindowOperation>
		settingInteractiveOperation =
		Inkeys::UI::Setting::InteractiveWindowOperation::None;
	atomic<LRESULT> settingCaptionPressedHit = HTNOWHERE;
	mutex settingLifecycleMutex;
	// Win32 backend 会调用 SetCapture/ReleaseCapture/IME，可能同步重入同一 WndProc。
	recursive_mutex settingImguiMutex;
	mutex settingStateMutex;
	mutex settingTitleBarGeometryMutex;
	mutex settingDrainMutex;
	condition_variable settingDrainCondition;
	bool settingSessionDrained = true;
	struct SettingPalmTestContact
	{
		Inkeys::Drawing::Draw3::ContactMeasurementSample latest{};
		Inkeys::Drawing::Draw3::PalmEraser::State palm{};
		bool isTouch = false;
	};
	struct SettingPalmTestRuntime
	{
		std::unique_ptr<Inkeys::Drawing::Draw3::ContactMeasurementSession> session;
		std::unordered_map<std::uint64_t, SettingPalmTestContact> contacts;
		HWND child = nullptr;
		RECT region{};
		bool stopPending = false;
		bool groupHadContact = false;
		bool finalVisible = false;
		bool finalTouch = false;
		float finalAreaPixels = 0.0F;
		bool measured = false;
	};
	SettingPalmTestRuntime settingPalmTest;
	// 仅共享渲染线程访问；注销先于协程局部草稿销毁，避免留下悬空捕获。
	function<void()> settingCommitPendingEdits;
	struct SettingPendingEditsScope
	{
		explicit SettingPendingEditsScope(function<void()> commit)
		{ settingCommitPendingEdits = std::move(commit); }
		~SettingPendingEditsScope() { settingCommitPendingEdits = {}; }
	};
	void CommitPendingSettingEdits()
	{
		if (settingCommitPendingEdits) settingCommitPendingEdits();
	}
	void CommitSettingEditsBeforeSuspend(const Inkeys::UI::Setting::SessionDecision& decision)
	{
		if (decision.releasePresentation || decision.resetInput) CommitPendingSettingEdits();
	}
	mutex settingInitializeMutex;
	condition_variable settingInitializeCondition;
	bool settingInitializeCompleted = false;
	bool settingInitializeSucceeded = false;
	atomic<uint64_t> settingThemeSerial = 1;
	uint64_t settingConsumedThemeSerial = 0;
	FrameContext settingFrameContext;
	FrameResult settingFrameResult = FrameResult::Idle;
	bool settingNavigationClockIdle = true; // 仅共享渲染线程访问，跳过恢复帧的隐藏/移动耗时。
	uint64_t settingSessionEpoch = 0;
	struct SettingEraserCursorCache
	{
		struct Entry
		{
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> texture;
			ImVec2 size{};
			bool attempted = false;
		};
		std::array<Entry, 18> entries;
		float scale = 0;
		bool dark = false;
		void Reset() { for (auto& entry : entries) entry = {}; scale = 0; }
		void Draw(const Inkeys::UI::Setting::LayoutRect& bounds, Inkeys::Drawing::Draw3::EraserCursorAppearance appearance)
		{
			using namespace Inkeys::Drawing::Draw3;
			const float unit = Design::Pixels(1);
			if (scale != unit || dark != Design::IsDarkMode())
			{ Reset(); scale = unit; dark = Design::IsDarkMode(); }
			const size_t slot = static_cast<size_t>(appearance.shape) * 6 + static_cast<size_t>(appearance.pattern) * 2 + static_cast<size_t>(appearance.theme);
			auto& entry = entries[slot];
			if (!entry.attempted && g_pd3dDevice)
			{
				entry.attempted = true;
				const auto half = ResolveEraserHalfSize(appearance.shape, 24 * unit);
				const float intendedShortSide = (std::min)(half.x, half.y) * 2;
				const auto bakedSide = static_cast<uint32_t>((std::max)(1.0F, std::round(intendedShortSide)));
				const float bakeScale = bakedSide / intendedShortSide;
				auto raster = RasterizeEraserCursor(appearance, bakedSide, 6 * unit * bakeScale);
				if (!raster.levels.empty())
				{
					auto& level = raster.levels.front();
					// Draw3/D2D 使用预乘图；ImGui 默认混合要求直通 alpha，上传前仅转换通道。
					for (size_t pixel = 0; pixel < level.bgra.size(); pixel += 4)
					{
						const unsigned alpha = level.bgra[pixel + 3];
						for (size_t channel = 0; channel < 3; ++channel)
							level.bgra[pixel + channel] = alpha ? static_cast<uint8_t>((std::min)(255u,
								(level.bgra[pixel + channel] * 255u + alpha / 2) / alpha)) : 0;
					}
					D3D11_TEXTURE2D_DESC desc{};
					desc.Width = level.width; desc.Height = level.height; desc.MipLevels = desc.ArraySize = 1;
					desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; desc.SampleDesc.Count = 1;
					desc.Usage = D3D11_USAGE_IMMUTABLE; desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
					const D3D11_SUBRESOURCE_DATA data{ level.bgra.data(), level.width * 4, 0 };
					Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
					if (SUCCEEDED(g_pd3dDevice->CreateTexture2D(&desc, &data, texture.GetAddressOf())))
						g_pd3dDevice->CreateShaderResourceView(texture.Get(), nullptr, entry.texture.GetAddressOf());
					entry.size = { level.width / bakeScale, level.height / bakeScale };
				}
			}
			if (!entry.texture) return;
			const ImVec2 origin((bounds.left + bounds.right - entry.size.x) * 0.5F,
				(bounds.top + bounds.bottom - entry.size.y) * 0.5F);
			ImGui::GetWindowDrawList()->AddImage(reinterpret_cast<ImTextureID>(entry.texture.Get()), origin,
				{ origin.x + entry.size.x, origin.y + entry.size.y });
		}
	} settingEraserCursors;
	Design::EraserDemoPlayer settingEraserDemo; // 与设置共享设备和线程，演示只播放预计算帧。
	Design::HomeEntryPageCache settingHomeEntryCache; // 唯一共享渲染线程的临时 GPU 页面快照。
	Design::FrameSubmissionCache settingFrameSubmission; // 有界的上次成功呈现值快照，不持有 GPU 资源。
	Inkeys::UI::Setting::SessionState settingSessionState;
	Inkeys::UI::Setting::BusinessCompletionSnapshot settingLastBusinessCompletion;
	Inkeys::UI::Setting::TitleBarGeometry settingTitleBarGeometry;
	float settingTitleTextWidth = 0.0F;
	float settingVersionTextWidth = 0.0F;
	HRESULT settingLastResourceFailure = S_OK;
	// 教学安全模式：只在设置窗口可见时累计持续失败（隐藏期间的 resident 重建失败不计）。只在渲染线程读写。
	bool settingFailureTrackingVisible = false;
	HRESULT settingLastRemovedReason = S_OK;
	const char* settingLastFailureStage = nullptr;
	uint64_t settingLastFailureEpoch = 0;

	FrameResult ResolveSettingResourceFailure(const char* stage, HRESULT result = E_FAIL)
	{
		// 先保存失败与设备原因，再清理 lease；泛化 OOM/E_FAIL 也可能来自已移除的设备。
		settingHomeEntryCache.Reset(); settingEraserDemo.Reset(); settingEraserCursors.Reset(); Inkeys::UI::Setting::IconTextures::Reset(); settingFrameSubmission.Reset();
		if (SUCCEEDED(result)) result = E_FAIL;
		const HRESULT removedReason = g_pd3dDevice ? g_pd3dDevice->GetDeviceRemovedReason() : S_OK;
		// 所有调用点都是真实 API 失败（遮挡探测的正常 Retry 不经过这里）；共享设备丢失另计到 UiDeviceRecovery。
		if (settingFailureTrackingVisible && !Inkeys::UI::Setting::IsSharedDeviceLoss(result, removedReason))
			Inkeys::Fatal::RecordFailure(Inkeys::Fatal::FailureSlot::UiSetting);
		if (result != settingLastResourceFailure || removedReason != settingLastRemovedReason
			|| stage != settingLastFailureStage || settingFrameContext.epoch.generation != settingLastFailureEpoch)
		{
			Inkeys::Log::TryFormat(Inkeys::Log::Level::Error, Inkeys::Log::Module::Setting, "{} 失败 HRESULT=0x{:08X}, deviceReason=0x{:08X}, epoch={}",
				stage, static_cast<unsigned long>(result), static_cast<unsigned long>(removedReason),
				settingFrameContext.epoch.generation);
			settingLastResourceFailure = result; settingLastRemovedReason = removedReason;
			settingLastFailureStage = stage; settingLastFailureEpoch = settingFrameContext.epoch.generation;
		}
		return Inkeys::UI::Setting::IsSharedDeviceLoss(result, removedReason)
			? FrameResult::DeviceLost : FrameResult::Retry;
	}

#if defined(INKEYS_SETTING_ENTRY_PROFILE)
	// 仅 Debug + 显式环境变量启用。512 帧值样本，不逐帧格式化/写盘、不新增调度请求。
	struct SettingEntryProfiler
	{
		using Clock=std::chrono::steady_clock;
		struct Sample
		{
			double cpu, backend, present, frameGap, presentGap;
			int vertices, indices, batches, phase;
			bool fast, rootSuppressed;
		};
		struct Stats { double median=0, p95=0, maximum=0; };
		std::array<Sample,512> samples{};
		std::uint64_t serial=0;
		size_t count=0, dropped=0, skipped=0, snapshotBytes=0, backendFailures=0, cleared=0, copied=0;
		bool enabled=false, active=false, havePrevious=false;
		Clock::time_point started{}, previousFrame{}, previousPresent{};
		SettingEntryProfiler()
		{
			wchar_t value[2]{};
			enabled=GetEnvironmentVariableW(L"INKEYS_SETTING_ENTRY_PROFILE",value,2)==1 && value[0]==L'1';
		}
		~SettingEntryProfiler() { Flush("session-end"); }
		static double Micros(Clock::time_point a,Clock::time_point b)
		{ return std::chrono::duration<double,std::micro>(b-a).count(); }
		void Begin(std::uint64_t next,Clock::time_point time)
		{
			if (!enabled || next==serial) return;
			Flush("hidden-or-replaced"); serial=next; active=true; count=dropped=skipped=snapshotBytes=backendFailures=cleared=copied=0; havePrevious=false; started=time;
		}
		Stats Measure(double Sample::* field,int phase=-1) const
		{
			std::array<double,512> values{}; size_t size=0;
			for (size_t i=0;i<count;++i)
				if ((phase<0 || samples[i].phase==phase) && samples[i].*field>0) values[size++]=samples[i].*field;
			if (!size) return {};
			std::sort(values.begin(),values.begin()+size);
			return {values[(size-1)/2],values[static_cast<size_t>((size-1)*.95)],values[size-1]};
		}
		void RecordSkipped(Clock::time_point frame,size_t bytes)
		{
			if (!active) return;
			++skipped; snapshotBytes=bytes; previousFrame=frame; // 不伪造 Present 时间或 GPU 样本。
		}
		void Record(Clock::time_point frame,Clock::time_point cpu,Clock::time_point backend,
			Clock::time_point completed,const Design::HomeMotionState& motion,const ImDrawData* data,bool rootSuppressed)
		{
			if (!active) return;
			int phase=(!motion.preparation.ready || (motion.preparation.revealPending && !motion.preparation.revealReady)) ? 0 : motion.entryElapsed<Design::HomeEntryTiming::Wait ? 1
				: motion.entryElapsed<Design::HomeEntryTiming::WritingEnd ? 2 : motion.entryElapsed<=Design::HomeEntryTiming::DockStart ? 3
				: motion.entryElapsed<Design::HomeEntryTiming::SettleStart ? 4 : 5;
			int batches=0;
			for (const auto* list : data->CmdLists) for (const auto& command : list->CmdBuffer)
				if (command.ElemCount && !command.UserCallback) ++batches;
			if (count<samples.size()) samples[count++]={Micros(frame,cpu),Micros(cpu,backend),Micros(backend,completed),
				havePrevious ? Micros(previousFrame,frame) : 0,havePrevious ? Micros(previousPresent,completed) : 0,
				data->TotalVtxCount,data->TotalIdxCount,batches,phase,motion.preparation.skipBackground,rootSuppressed};
			else ++dropped;
			previousFrame=frame; previousPresent=completed; havePrevious=true;
			if (!motion.EntryActive() && motion.entry!=Design::HomeMotionState::Entry::Pending)
				Flush(motion.entry==Design::HomeMotionState::Entry::Skipped ? "skipped" : motion.entryElapsed>=Design::HomeEntryTiming::Total ? "finished" : "cancelled");
		}
		void Flush(const char* outcome)
		{
			if (!active) return;
			active=false;
			if (!count || !Inkeys::Log::Enabled(Inkeys::Log::Level::Info)) return;
			const auto gap=Measure(&Sample::frameGap), presented=Measure(&Sample::presentGap);
			size_t fast=0,rootsSuppressed=0; int maximumVertices=0,maximumIndices=0,maximumBatches=0;
			for (size_t i=0;i<count;++i) { fast+=samples[i].fast; rootsSuppressed+=samples[i].rootSuppressed; maximumVertices=(std::max)(maximumVertices,samples[i].vertices);
				maximumIndices=(std::max)(maximumIndices,samples[i].indices); maximumBatches=(std::max)(maximumBatches,samples[i].batches); }
			Inkeys::Log::Info(Inkeys::Log::Module::Setting, "[SettingEntryPerf] show={} outcome={} submitted-frames={} skipped-frames={} snapshot-bytes={} backend-failures={} clear-frames={} page-copy-frames={} dropped={} fast={} solid-root-suppressed={} wall-ms={:.3f} frame-gap-us median={:.3f} p95={:.3f} max={:.3f} present-return-gap-us median={:.3f} p95={:.3f} max={:.3f} max-vtx={} max-idx={} max-batches={} sample-bytes={}",
				serial,outcome,count,skipped,snapshotBytes,backendFailures,cleared,copied,dropped,fast,rootsSuppressed,Micros(started,previousPresent)/1000,gap.median,gap.p95,gap.maximum,
				presented.median,presented.p95,presented.maximum,maximumVertices,maximumIndices,maximumBatches,sizeof(samples));
			static constexpr const char* names[]{"prepare","wait","writing","hold","dock","settle"};
			for (int phase=0;phase<6;++phase)
			{
				size_t frames=0,rootFrames=0; for (size_t i=0;i<count;++i) if (samples[i].phase==phase)
				{ ++frames; rootFrames+=samples[i].rootSuppressed; }
				if (!frames) continue;
				const auto cpu=Measure(&Sample::cpu,phase), backend=Measure(&Sample::backend,phase), present=Measure(&Sample::present,phase);
				Inkeys::Log::Info(Inkeys::Log::Module::Setting, "[SettingEntryPerf] show={} phase={} frames={} solid-root-suppressed={} cpu-us median={:.3f} p95={:.3f} max={:.3f} backend-us median={:.3f} p95={:.3f} max={:.3f} Present-us median={:.3f} p95={:.3f} max={:.3f}",
					serial,names[phase],frames,rootFrames,cpu.median,cpu.p95,cpu.maximum,backend.median,backend.p95,backend.maximum,present.median,present.p95,present.maximum);
			}
		}
	};
#endif

	constexpr UINT SettingFrameThemeMessage = WM_APP + 0x531;
	// 页面拖动/惯性越界的窗口位移：渲染线程写最新状态并唤醒，设置窗口线程调用 uxtheme panning feedback。
	constexpr UINT SettingPanningFeedbackMessage = WM_APP + 0x533;
	struct SettingPanningMailbox
	{
		bool active = false;
		int offsetY = 0;
		bool bounce = false;
		int bounceY = 0;
	};
	mutex settingPanningMutex;
	SettingPanningMailbox settingPanningMailbox;
	// 以下仅设置窗口线程访问：反馈期间与系统回位动画期间，WM_MOVE 一律记录反馈开始前的原位。
	bool settingPanningFeedbackActive = false;
	bool settingPanningRestoring = false;
	// 窗口线程 Begin/UpdatePanningFeedback 失败时通知渲染线程改为只硬停，避免累计没有视觉反馈的越界量。
	atomic<bool> settingPanningBeginFailed = false;
	ULONGLONG settingPanningRestoreDeadline = 0;
	POINT settingPanningOrigin{};
	// UpdatePanningFeedback 文档规定最大位移 30 像素。
	constexpr LONG SettingPanningMaxOffset = 30;
	constexpr wchar_t SettingClientDpiProperty[] = L"Inkeys.Setting.ClientDpi";

	using Inkeys::UI::Setting::SettingAccentState;
	Inkeys::UI::Setting::SettingBackdropState settingNativeBackdrop;
	bool settingFrameDarkMode = false; // 仅 HWND owner 读取/更新，交互结束恢复同一主题。

	struct SettingAccentPolicy
	{
		SettingAccentState state = SettingAccentState::Disabled;
		DWORD flags = 0;
		DWORD gradientColor = 0;
		DWORD animationId = 0;
	};

	struct SettingWindowCompositionAttributeData
	{
		int attribute = 19; // WCA_ACCENT_POLICY
		PVOID data = nullptr;
		SIZE_T size = 0;
	};

	using SetWindowCompositionAttributeProc = BOOL(WINAPI*)(
		HWND, SettingWindowCompositionAttributeData*);

	[[nodiscard]] SetWindowCompositionAttributeProc
		QuerySetWindowCompositionAttribute() noexcept
	{
		static const auto function =
			reinterpret_cast<SetWindowCompositionAttributeProc>(GetProcAddress(
				GetModuleHandleW(L"user32.dll"), "SetWindowCompositionAttribute"));
		return function;
	}

	bool SetSettingAcrylic(HWND hwnd, bool enabled, bool darkMode = false) noexcept
	{
		const auto setCompositionAttribute =
			QuerySetWindowCompositionAttribute();
		if (!hwnd || !setCompositionAttribute) return false;

		SettingAccentPolicy policy{};
		// 静止与拖动/缩放统一用普通 BlurBehind：Acrylic 与 Blur 来回切换会让底色明暗跳变，
		// 且 Acrylic 在 move loop 中重模糊较重。着色由根窗口 AppBase 一层负责。
		policy.state = Inkeys::UI::Setting::ResolveSettingAccentState(enabled);
		// GradientColor 使用 AABBGGRR；BlurBehind 下不参与着色，仅保留极淡主题色作兼容默认值。
		policy.gradientColor = enabled ? (darkMode ? 0x10202020U : 0x10F7F7F7U) : 0U;
		SettingWindowCompositionAttributeData data{};
		data.data = &policy;
		data.size = sizeof(policy);
		return setCompositionAttribute(hwnd, &data) != FALSE;
	}

	void SetSettingInteractiveOperation(HWND,
		Inkeys::UI::Setting::InteractiveWindowOperation operation) noexcept
	{
		// 材质在拖动/缩放与静止时保持同一方案，交互状态只记录、不重设 DWM accent。
		settingInteractiveOperation.store(operation, memory_order_release);
	}

	void DisableSettingBackdrop(HWND hwnd) noexcept
	{
		if (!hwnd) return;
		const BOOL redirectionAlpha = FALSE;
		(void)DwmSetWindowAttribute(hwnd, DWMWA_REDIRECTIONBITMAP_ALPHA,
			&redirectionAlpha, sizeof(redirectionAlpha));
		SetSettingAcrylic(hwnd, false);
		// frame margin 属于框架几何（零侧边 frame 的阴影），撤销材质时不清除。
	}

	int settingFrameMarginTop = -1; // 仅 HWND owner 线程读写；-1 表示需重新确认。

	void ApplySettingFrameMargins(HWND hwnd, bool force = false) noexcept
	{
		// accent 平台恢复态为零侧边 frame，需非零 margin 才保留 DWM 阴影；只扩展顶部 1 px。
		const int top = hwnd && Inkeys::Window::UsesSettingOutsideResize()
			&& !IsZoomed(hwnd) ? 1 : 0;
		if (!hwnd || (!force && top == settingFrameMarginTop)) return;
		const MARGINS margins{ 0, 0, top, 0 };
		// 零 margin 失败（如 Win7 composition 关闭）无需逐条 WM_WINDOWPOSCHANGED 重试；composition 变化会强制重设。
		settingFrameMarginTop = SUCCEEDED(DwmExtendFrameIntoClientArea(hwnd, &margins)) || top == 0 ? top : -1;
	}

	[[nodiscard]] Inkeys::UI::Setting::BackdropMode
		ApplySettingBackdrop(HWND hwnd, bool darkMode) noexcept
	{
		if (!hwnd) return Inkeys::UI::Setting::BackdropMode::Solid;
		// Win10 RS4+ 与 Win11 统一使用 accent 动态模糊；更早系统直接 Solid，不提供 Aero 回退。
		bool eligible = Inkeys::config.UI.Setting.BackdropBlur.load() != 0
			&& Inkeys::Window::IsSettingCompositionEnabled()
			&& Inkeys::Window::QuerySettingPlatformCapabilities().acrylic;
		HIGHCONTRASTW highContrast{ sizeof(highContrast) };
		if (eligible && SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(highContrast), &highContrast, 0)
			&& (highContrast.dwFlags & HCF_HIGHCONTRASTON)) eligible = false;
		// 不设置系统 backdrop/Mica；等价请求保持已经成功应用的 BlurBehind，不先撤销。
		return Inkeys::UI::Setting::ResolveBackdropMode(settingNativeBackdrop.Apply(
			reinterpret_cast<std::uintptr_t>(hwnd), eligible, darkMode,
			[&] { return SetSettingAcrylic(hwnd, true, darkMode); },
			[&] { DisableSettingBackdrop(hwnd); }));
	}

	[[nodiscard]] UINT QuerySettingDpi(HWND hwnd) noexcept
	{
		using GetDpiForWindowProc = UINT(WINAPI*)(HWND);
		static const auto getDpiForWindow = reinterpret_cast<GetDpiForWindowProc>(
			GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
		const UINT dpi = getDpiForWindow && hwnd ? getDpiForWindow(hwnd) : 0;
		// 属性属于真实 HWND；Win8.1 最新消息优先于可能尚未刷新的显示快照。
		const UINT messageDpi = hwnd ? static_cast<UINT>(reinterpret_cast<UINT_PTR>(
			GetPropW(hwnd, SettingClientDpiProperty))) : 0;
		if (dpi || messageDpi)
			return Inkeys::UI::Setting::ResolveSettingClientDpi(dpi, messageDpi, 0, 0);
		const auto snapshot = hwnd ? Inkeys::Display::GetSnapshot() : nullptr;
		const auto* monitor = snapshot ? snapshot->Find(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST)) : nullptr;
		const UINT monitorDpi = monitor ? monitor->effectiveDpiX : 0;
		if (monitorDpi) return Inkeys::UI::Setting::ResolveSettingClientDpi(0, 0, monitorDpi, 0);
		HDC screen = GetDC(nullptr);
		const UINT fallback = screen
			? static_cast<UINT>(GetDeviceCaps(screen, LOGPIXELSX)) : USER_DEFAULT_SCREEN_DPI;
		if (screen) ReleaseDC(nullptr, screen);
		return Inkeys::UI::Setting::ResolveSettingClientDpi(0, 0, 0, fallback);
	}

	[[nodiscard]] Inkeys::UI::Setting::WindowFrameRect FrameRect(const RECT& rect) noexcept
	{
		return { static_cast<int>(rect.left), static_cast<int>(rect.top),
			static_cast<int>(rect.right), static_cast<int>(rect.bottom) };
	}

	[[nodiscard]] Inkeys::UI::Setting::WindowFrameInsets QuerySettingFrameInsets(
		HWND hwnd, bool maximized = false) noexcept
	{
		const RECT frame = Inkeys::Window::QuerySettingClientFrameInsets(
			hwnd, maximized, QuerySettingDpi(hwnd));
		return { static_cast<int>(frame.left), static_cast<int>(frame.top),
			static_cast<int>(frame.right), static_cast<int>(frame.bottom) };
	}

	void UpdateSettingScale(UINT dpi) noexcept
	{
		// 设置界面只随系统 DPI 缩放，不再叠加用户倍率。
		settingGlobalScale = Inkeys::UI::Setting::DpiScale(dpi);
	}

	void ApplySettingTheme(HWND hwnd) noexcept
	{
		// ImGui/ImFluent 只在渲染线程帧边界换色，系统主题消息不覆盖用户偏好。
		const auto backdrop = settingBackdropMode.load(memory_order_acquire);
		// 透明度档位只影响半透明底色 alpha；档位变化经 settingThemeSerial 回到这里重算。
		Design::ApplyPalette(Inkeys::config.UI.Setting.DarkMode, backdrop,
			Inkeys::config.UI.Setting.BackdropBlur.load() == 2);
		settingPaletteBackdropMode = backdrop;
		ImFluent::GetStyle().NavItemHeight = 36.0F;
		Widgets::style.ApplyGlobal(Design::ScrollbarTrackSize);
		Design::ApplyScrollbars();
		if (backdrop != Inkeys::UI::Setting::BackdropMode::Solid)
		{
			// 根窗口保留半透明 AppBase 作为标题栏、侧栏与正文唯一的一层底色；ImFluent 表面不再重复铺。
			ImFluent::GetStyle().Colors[ImFluentCol_SolidBgBase].w = 0.0F;
		}
		if (hwnd)
		{
			const ImU32 base = Design::AppBase;
			const COLORREF captionColor = RGB((base >> IM_COL32_R_SHIFT) & 0xFF,
				(base >> IM_COL32_G_SHIFT) & 0xFF, (base >> IM_COL32_B_SHIFT) & 0xFF);
			// 不跨线程同步改 HWND 样式；独立消息只携带已冻结的明暗和颜色。
			(void)PostMessageW(hwnd, SettingFrameThemeMessage,
				Inkeys::config.UI.Setting.DarkMode, static_cast<LPARAM>(captionColor));
		}
	}

	void ApplySettingFrameTheme(HWND hwnd, bool darkMode, COLORREF captionColor) noexcept
	{
		settingFrameDarkMode = darkMode;
		const BOOL darkFrame = darkMode;
		(void)DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE,
			&darkFrame, sizeof(darkFrame));
		(void)DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR,
			&captionColor, sizeof(captionColor));
		const COLORREF textColor = darkMode ? RGB(243, 243, 243) : RGB(32, 32, 32);
		(void)DwmSetWindowAttribute(hwnd, DWMWA_TEXT_COLOR, &textColor, sizeof(textColor));
		// 外框交回系统，保留获焦主题色与失焦/系统着色偏好，不用固定灰覆盖。
		const COLORREF borderColor = DWMWA_COLOR_DEFAULT;
		(void)DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &borderColor, sizeof(borderColor));
		const auto backdrop = ApplySettingBackdrop(hwnd, darkMode);
		// 普通主题重应用不重复提交 frame；composition 改变的消息会强制重设。
		ApplySettingFrameMargins(hwnd);
		if (settingBackdropMode.exchange(backdrop, memory_order_acq_rel) != backdrop)
		{
			// 可选材质成功/回退后，由渲染线程统一更新表面及根背景的 alpha。
			settingThemeSerial.fetch_add(1, memory_order_release);
			Inkeys::UI::RenderPipeline::Request(Inkeys::UI::RenderPipeline::Client::Settings);
		}
	}

	// accent 平台的透明 resize 边框窗口：承接全部缩放热区（HWND 内不再有缩放命中），不绘制、不进 Window::Service。
	// 仅 Setting HWND 线程创建、同步与销毁；owner 为 Setting，z-order 策略按 owner 链容许穿插。
	constexpr wchar_t SettingResizeBorderClass[] = L"Inkeys.Window.SettingResizeBorder";
	HWND settingResizeBorder = nullptr;
	Inkeys::UI::Setting::WindowResizeBorderGeometry settingResizeBorderGeometry{};

	[[nodiscard]] LRESULT SettingResizeBorderHitTest(HWND border, LPARAM lParam) noexcept
	{
		const HWND setting = GetWindow(border, GW_OWNER);
		// 模态期间 Setting 被禁用，边框也不能绕过模态开始缩放；几何由同线程的最近一次同步发布。
		if (!setting || border != settingResizeBorder || !IsWindowEnabled(setting)
			|| IsIconic(setting) || IsZoomed(setting))
			return HTNOWHERE;
		using Inkeys::UI::Setting::WindowFrameHit;
		switch (Inkeys::UI::Setting::HitTestWindowResizeBorder(settingResizeBorderGeometry,
			GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)))
		{
		case WindowFrameHit::TopLeft: return HTTOPLEFT;
		case WindowFrameHit::TopRight: return HTTOPRIGHT;
		case WindowFrameHit::BottomLeft: return HTBOTTOMLEFT;
		case WindowFrameHit::BottomRight: return HTBOTTOMRIGHT;
		case WindowFrameHit::Left: return HTLEFT;
		case WindowFrameHit::Right: return HTRIGHT;
		case WindowFrameHit::Top: return HTTOP;
		case WindowFrameHit::Bottom: return HTBOTTOM;
		default: return HTNOWHERE;
		}
	}

	LRESULT CALLBACK SettingResizeBorderProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
	{
		switch (msg)
		{
		case WM_NCHITTEST:
			return SettingResizeBorderHitTest(hwnd, lParam);
		case WM_SETCURSOR:
		{
			LPCWSTR cursor = nullptr;
			switch (LOWORD(lParam))
			{
			case HTLEFT: case HTRIGHT: cursor = IDC_SIZEWE; break;
			case HTTOP: case HTBOTTOM: cursor = IDC_SIZENS; break;
			case HTTOPLEFT: case HTBOTTOMRIGHT: cursor = IDC_SIZENWSE; break;
			case HTTOPRIGHT: case HTBOTTOMLEFT: cursor = IDC_SIZENESW; break;
			default: break;
			}
			if (!cursor) break;
			SetCursor(LoadCursorW(nullptr, cursor));
			return TRUE;
		}
		case WM_MOUSEACTIVATE:
			return MA_NOACTIVATE;
		case WM_SHOWWINDOW:
			// Setting 从最小化还原时系统会重新显示 owned 窗口；显隐只由 SyncSettingResizeBorder 决定，避免还原到最大化时露出。
			if (wParam && lParam == SW_PARENTOPENING) return 0;
			break;
		case WM_NCLBUTTONDOWN:
		{
			const HWND setting = GetWindow(hwnd, GW_OWNER);
			const auto hit = static_cast<LRESULT>(wParam);
			// HT 八方向与 WMSZ 同序，SC_SIZE 低位按偏移得到方向。
			static_assert(HTRIGHT - HTLEFT + WMSZ_LEFT == WMSZ_RIGHT && HTTOP - HTLEFT + WMSZ_LEFT == WMSZ_TOP
				&& HTTOPLEFT - HTLEFT + WMSZ_LEFT == WMSZ_TOPLEFT && HTTOPRIGHT - HTLEFT + WMSZ_LEFT == WMSZ_TOPRIGHT
				&& HTBOTTOM - HTLEFT + WMSZ_LEFT == WMSZ_BOTTOM && HTBOTTOMLEFT - HTLEFT + WMSZ_LEFT == WMSZ_BOTTOMLEFT
				&& HTBOTTOMRIGHT - HTLEFT + WMSZ_LEFT == WMSZ_BOTTOMRIGHT);
			// 悬停后才弹出的模态同样禁止从边框开始缩放。
			if (!setting || !IsWindowEnabled(setting) || hit < HTLEFT || hit > HTBOTTOMRIGHT) return 0;
			// 系统 size loop 仍在 Setting 上运行，WM_SYSCOMMAND 路径发布 Size 并切换轻量模糊。
			(void)SetForegroundWindow(setting);
			(void)SendMessageW(setting, WM_SYSCOMMAND,
				SC_SIZE | static_cast<WPARAM>(hit - HTLEFT + WMSZ_LEFT), lParam);
			return 0;
		}
		case WM_NCLBUTTONDBLCLK:
		{
			// 与原生窗口一致：双击上/下边框由 Setting 的 DefWindowProc 纵向最大化；其余方向无语义。
			const HWND setting = GetWindow(hwnd, GW_OWNER);
			if (setting && IsWindowEnabled(setting) && (wParam == HTTOP || wParam == HTBOTTOM))
				(void)SendMessageW(setting, WM_NCLBUTTONDBLCLK, wParam, lParam);
			return 0;
		}
		case WM_NCRBUTTONDOWN:
		case WM_NCRBUTTONUP:
			// 边框窗口自身没有系统菜单语义。
			return 0;
		case WM_NCDESTROY:
			// owner 销毁时系统会先销毁 owned 窗口。
			if (settingResizeBorder == hwnd)
			{
				settingResizeBorder = nullptr;
				settingResizeBorderGeometry = {};
			}
			break;
		default:
			break;
		}
		return ::DefWindowProcW(hwnd, msg, wParam, lParam);
	}

	[[nodiscard]] bool CreateSettingResizeBorder(HWND setting) noexcept
	{
		static const bool registered = []() noexcept
		{
			WNDCLASSEXW windowClass{ sizeof(windowClass) };
			windowClass.lpfnWndProc = SettingResizeBorderProc;
			windowClass.hInstance = GetModuleHandleW(nullptr);
			windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
			windowClass.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
			windowClass.lpszClassName = SettingResizeBorderClass;
			return RegisterClassExW(&windowClass) != 0
				|| GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
		}();
		if (!registered) return false;
		DWORD exStyle = WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
		if (GetWindowLongPtrW(setting, GWL_EXSTYLE) & WS_EX_TOPMOST) exStyle |= WS_EX_TOPMOST;
		const HWND border = CreateWindowExW(exStyle, SettingResizeBorderClass, L"", WS_POPUP,
			0, 0, 0, 0, setting, nullptr, GetModuleHandleW(nullptr), nullptr);
		if (!border) return false;
		// alpha 为 0 的分层窗口不接收鼠标；1/255 的黑色不可见，同时保留命中。
		if (!SetLayeredWindowAttributes(border, 0, 1, LWA_ALPHA))
		{
			DestroyWindow(border);
			return false;
		}
		settingResizeBorder = border;
		settingResizeBorderGeometry = {};
		return true;
	}

	void HideSettingResizeBorder() noexcept
	{
		if (settingResizeBorder) (void)ShowWindow(settingResizeBorder, SW_HIDE);
	}

	void DestroySettingResizeBorder() noexcept
	{
		const HWND border = exchange(settingResizeBorder, nullptr);
		settingResizeBorderGeometry = {};
		if (border && IsWindow(border)) DestroyWindow(border);
	}

	void SyncSettingResizeBorder(HWND setting) noexcept
	{
		// 最大化/还原改变零侧边 frame 是否生效，阴影 margin 随同确认（未变化时不调用 DWM）。
		ApplySettingFrameMargins(setting);
		// 最小化、最大化与隐藏都没有外侧热区；Win7/8/8.1 和早期 Win10 从不创建。
		RECT window{};
		if (!setting || !Inkeys::Window::UsesSettingOutsideResize() || !IsWindowVisible(setting)
			|| IsIconic(setting) || IsZoomed(setting) || !GetWindowRect(setting, &window))
		{
			HideSettingResizeBorder();
			return;
		}
		const UINT dpi = QuerySettingDpi(setting);
		const SIZE sizing = Inkeys::Window::QuerySettingFrameThickness(dpi);
		const int radius = Inkeys::Window::QuerySettingPlatformCapabilities().roundedCorners
			? Inkeys::UI::Setting::ScaleDip(Inkeys::UI::Setting::WindowCornerRadiusDip,
				Inkeys::UI::Setting::DpiScale(dpi)) : 0;
		const auto geometry = Inkeys::UI::Setting::ResolveWindowResizeBorderGeometry(FrameRect(window),
			{ static_cast<int>(sizing.cx), static_cast<int>(sizing.cy),
				static_cast<int>(sizing.cx), static_cast<int>(sizing.cy) }, radius);
		if (geometry.Empty() || (!settingResizeBorder && !CreateSettingResizeBorder(setting)))
		{
			HideSettingResizeBorder();
			return;
		}
		const auto& previous = settingResizeBorderGeometry;
		// 移动只改位置；尺寸、DPI 或圆角变化才重建区域。
		if (previous.outer.Width() != geometry.outer.Width()
			|| previous.outer.Height() != geometry.outer.Height()
			|| previous.excluded.left != geometry.excluded.left
			|| previous.excluded.top != geometry.excluded.top
			|| previous.cornerRadius != geometry.cornerRadius)
		{
			HRGN region = CreateRectRgn(0, 0, geometry.outer.Width(), geometry.outer.Height());
			const auto& hole = geometry.excluded;
			// CreateRoundRectRgn 比 CreateRectRgn 在右/下各少一像素；补偿后挖空恰为 HWND，
			// 否则边框窗口会盖住 Setting 最右列与最下行（滚动条边缘）并返回 HTNOWHERE。
			HRGN excluded = geometry.cornerRadius > 0
				? CreateRoundRectRgn(hole.left, hole.top, hole.right + 1, hole.bottom + 1,
					geometry.cornerRadius * 2, geometry.cornerRadius * 2)
				: CreateRectRgn(hole.left, hole.top, hole.right, hole.bottom);
			const bool combined = region && excluded
				&& CombineRgn(region, region, excluded, RGN_DIFF) != ERROR;
			if (excluded) DeleteObject(excluded);
			// SetWindowRgn 成功后区域归系统所有；失败时先隐藏，下次同步重建区域。
			if (!combined || !SetWindowRgn(settingResizeBorder, region, FALSE))
			{
				if (region) DeleteObject(region);
				HideSettingResizeBorder();
				settingResizeBorderGeometry = {};
				return;
			}
		}
		if (!SetWindowPos(settingResizeBorder, nullptr, geometry.outer.left, geometry.outer.top,
			geometry.outer.Width(), geometry.outer.Height(),
			SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_SHOWWINDOW))
		{
			// 移动/显示失败后不能沿用旧位置的热区，下次同步重新确认。
			HideSettingResizeBorder();
			settingResizeBorderGeometry = {};
			return;
		}
		settingResizeBorderGeometry = geometry;
	}

	[[nodiscard]] float QuerySettingCaptionButtonWidth(
		HWND /*hwnd*/, float titleBarHeight) noexcept
	{
		// 按当前 Fluent/Windows 视觉目标使用 46-DIP caption cell。
		// 这里固定标题栏几何比例，而不是用传统 SM_CXSIZE/SM_CYSIZE
		// 比值放大；后者在高 DPI 下会让自绘按钮明显过宽。
		const float scale = titleBarHeight > 0.0F
			? titleBarHeight / Inkeys::UI::Setting::TitleBarHeightDip
			: 1.0F;
		return Inkeys::UI::Setting::TitleBarCaptionButtonWidthDip * scale;
	}

	[[nodiscard]] Inkeys::UI::Setting::TitleBarGeometry
		ResolveSettingTitleBarGeometry(HWND hwnd,
			float titleTextWidth = -1.0F,
			float versionTextWidth = -1.0F) noexcept
	{
		RECT client{};
		const float clientWidth = hwnd && GetClientRect(hwnd, &client)
			? static_cast<float>(max(0L, client.right - client.left))
			: static_cast<float>(max(0, SettingWindowWidth));
		const float titleBarHeight = Inkeys::UI::Setting::TitleBarHeightDip
			* settingGlobalScale;
		lock_guard lock(settingTitleBarGeometryMutex);
		if (titleTextWidth >= 0.0F) settingTitleTextWidth = titleTextWidth;
		if (versionTextWidth >= 0.0F) settingVersionTextWidth = versionTextWidth;
		settingTitleBarGeometry = Inkeys::UI::Setting::ResolveTitleBarGeometry(
			clientWidth, settingGlobalScale,
			QuerySettingCaptionButtonWidth(hwnd, titleBarHeight),
			settingTitleTextWidth, settingVersionTextWidth);
		return settingTitleBarGeometry;
	}

	// 内置组件在主栏上的图标（类型 "UI" 的 SVG 资源，名称与 Bar.Button.cpp 注册内置组件时用的一致）。
	// 读出的文本缓存到进程结束，返回的指针一直有效；不是内置组件或资源缺失时返回空。
	[[nodiscard]] const std::string* BuiltinComponentIconSvg(std::string_view id)
	{
		static const std::pair<const char*, const wchar_t*> table[] = {
			{ Inkeys::BarComponentId::Explorer, L"compExplorer" },
			{ Inkeys::BarComponentId::Taskmgr, L"compTaskManager" },
			{ Inkeys::BarComponentId::Control, L"compControlPanel" },
			{ Inkeys::BarComponentId::Desktop, L"compShowDesktop" },
			{ Inkeys::BarComponentId::LockWorkStation, L"compLockScreen" },
			{ Inkeys::BarComponentId::Keyboardesc, L"compEscape" },
			{ Inkeys::BarComponentId::KeyboardAltF4, L"compAltF4" },
			{ Inkeys::BarComponentId::NamePicker, L"compNamePicker" },
			{ Inkeys::BarComponentId::ClassislandSettings, L"compClassSettings" },
			{ Inkeys::BarComponentId::ClassislandProfile, L"compClassProfile" },
			{ Inkeys::BarComponentId::ClassislandClassswap, L"compClassSwap" },
		};
		static std::map<std::string, std::string, std::less<>> cache;
		if (const auto found = cache.find(id); found != cache.end()) return found->second.empty() ? nullptr : &found->second;
		for (const auto& [componentId, resource] : table)
		{
			if (std::string_view(componentId) != id) continue;
			std::string svg;
			const HMODULE module = GetModuleHandleW(nullptr);
			if (const HRSRC info = FindResourceW(module, resource, L"UI"))
				if (const HGLOBAL loaded = LoadResource(module, info))
					if (const void* data = LockResource(loaded)) svg.assign(static_cast<const char*>(data), SizeofResource(module, info));
			if (svg.size() >= 3 && svg.compare(0, 3, "\xEF\xBB\xBF") == 0) svg.erase(0, 3);
			const std::string& stored = cache.emplace(std::string(id), std::move(svg)).first->second;
			return stored.empty() ? nullptr : &stored;
		}
		return nullptr;
	}

	[[nodiscard]] bool LoadSettingIconTexture(HICON icon) noexcept
	{
		constexpr int iconTextureSize = 64;
		if (!icon) return false;

		BITMAPINFO bitmapInfo{};
		bitmapInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
		bitmapInfo.bmiHeader.biWidth = iconTextureSize;
		bitmapInfo.bmiHeader.biHeight = -iconTextureSize;
		bitmapInfo.bmiHeader.biPlanes = 1;
		bitmapInfo.bmiHeader.biBitCount = 32;
		bitmapInfo.bmiHeader.biCompression = BI_RGB;

		void* iconPixels = nullptr;
		HDC screenDc = GetDC(nullptr);
		HDC memoryDc = screenDc ? CreateCompatibleDC(screenDc) : nullptr;
		HBITMAP bitmap = memoryDc
			? CreateDIBSection(screenDc, &bitmapInfo, DIB_RGB_COLORS,
				&iconPixels, nullptr, 0)
			: nullptr;
		bool loaded = false;
		if (bitmap && iconPixels)
		{
			const HGDIOBJ previousBitmap = SelectObject(memoryDc, bitmap);
			ZeroMemory(iconPixels, iconTextureSize * iconTextureSize * 4);
			// 统一以高分辨率缓存 HWND 图标，渲染时再按系统 DPI 缩放。
			const BOOL drawn = DrawIconEx(memoryDc, 0, 0, icon,
				iconTextureSize, iconTextureSize, 0, nullptr, DI_NORMAL);
			if (previousBitmap) SelectObject(memoryDc, previousBitmap);
			if (drawn)
			{
				auto* pixels = static_cast<unsigned char*>(iconPixels);
				for (int pixel = 0; pixel < iconTextureSize * iconTextureSize; ++pixel)
				{
					const int offset = pixel * 4;
					const unsigned int alpha = pixels[offset + 3];
					if (alpha == 0 || alpha == 255) continue;
					// DrawIconEx 输出预乘 alpha；ImGui DX11 混合前还原为直通道颜色。
					pixels[offset + 0] = static_cast<unsigned char>(
						min(255U, pixels[offset + 0] * 255U / alpha));
					pixels[offset + 1] = static_cast<unsigned char>(
						min(255U, pixels[offset + 1] * 255U / alpha));
					pixels[offset + 2] = static_cast<unsigned char>(
						min(255U, pixels[offset + 2] * 255U / alpha));
				}
				loaded = LoadTextureFromMemory(
					pixels,
					iconTextureSize, iconTextureSize, &TextureSettingSign[0]);
			}
		}
		if (bitmap) DeleteObject(bitmap);
		if (memoryDc) DeleteDC(memoryDc);
		if (screenDc) ReleaseDC(nullptr, screenDc);
		return loaded;
	}

	[[nodiscard]] bool LoadSettingWindowIconTexture(HWND hwnd) noexcept
	{
		HICON icon = reinterpret_cast<HICON>(SendMessageW(hwnd, WM_GETICON, ICON_SMALL2, 0));
		if (!icon) icon = reinterpret_cast<HICON>(SendMessageW(hwnd, WM_GETICON, ICON_SMALL, 0));
		if (!icon) icon = reinterpret_cast<HICON>(SendMessageW(hwnd, WM_GETICON, ICON_BIG, 0));
		if (!icon) icon = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICONSM));
		if (!icon) icon = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICON));
		return LoadSettingIconTexture(icon);
	}

	[[nodiscard]] LRESULT HitTestSettingClientTitleBar(
		HWND hwnd, LPARAM lParam) noexcept
	{
		const POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
		POINT clientPoint = point;
		if (!ScreenToClient(hwnd, &clientPoint)) return HTCLIENT;
		const auto geometry = ResolveSettingTitleBarGeometry(hwnd);
		const float x = static_cast<float>(clientPoint.x);
		const float y = static_cast<float>(clientPoint.y);
		if (geometry.close.Contains(x, y)) return HTCLOSE;
		if (geometry.maximize.Contains(x, y)) return HTMAXBUTTON;
		if (geometry.minimize.Contains(x, y)) return HTMINBUTTON;
		if (geometry.HitsClientControl(x, y))
			return HTCLIENT;
		if (geometry.icon.Contains(x, y)) return HTSYSMENU;

		// 除交互控件外，整条标题栏 都明确交给 Win32 作为
		// HTCAPTION。拖窗、双击最大化、Aero Snap 等因此走系统的
		// non-client move loop，而不是依赖 ImGui/client mouse dragging。
		if (y >= 0.0F && y < geometry.height) return HTCAPTION;
		return HTCLIENT;
	}

	[[nodiscard]] ImRect ToImRect(
		const Inkeys::UI::Setting::LayoutRect& rect,
		const ImVec2& origin) noexcept
	{
		return { { origin.x + rect.left, origin.y + rect.top },
			{ origin.x + rect.right, origin.y + rect.bottom } };
	}

	[[nodiscard]] bool IsSettingChromeHovered(HWND hwnd,
		const Inkeys::UI::Setting::LayoutRect& rect) noexcept
	{
		POINT point{};
		return hwnd && GetCursorPos(&point) && ScreenToClient(hwnd, &point)
			&& rect.Contains(static_cast<float>(point.x),
				static_cast<float>(point.y));
	}

	[[nodiscard]] ImU32 SettingChromeColor(
		ImFluentCol color, float alpha = 1.0F) noexcept
	{
		ImVec4 resolved = ImGui::ColorConvertU32ToFloat4(Widgets::Color(color));
		resolved.w *= alpha;
		return ImGui::GetColorU32(resolved);
	}

	void RenderSettingCaptionButton(ImDrawList* drawList, HWND hwnd,
		const ImVec2& origin, const Inkeys::UI::Setting::LayoutRect& rect,
		const char* glyph, bool closeButton, bool active)
	{
		const ImRect bounds = ToImRect(rect, origin);
		const bool hovered = active && IsSettingChromeHovered(hwnd, rect);
		const bool held = hovered && (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
		if (hovered)
		{
			ImU32 fill = 0;
			if (closeButton)
			{
				// Windows 关闭按钮的 critical red 与普通 subtle hover 分开处理。
				fill = held ? IM_COL32(164, 38, 27, 255)
					: IM_COL32(196, 43, 28, 255);
			}
			else
			{
				fill = SettingChromeColor(held
					? ImFluentCol_SubtleFillTertiary
					: ImFluentCol_SubtleFillSecondary);
			}
			drawList->AddRectFilled(bounds.Min, bounds.Max, fill);
		}

		const ImU32 glyphColor = closeButton && hovered
			? IM_COL32(255, 255, 255, 255)
			: SettingChromeColor(ImFluentCol_TextPrimary,
				active ? 1.0F : 0.55F);

		// 标题栏按钮使用合并的 Fluent System Icons，单独指定字号，避免随正文放大。
		// 新字形在 em 内的留白各不相同，先量实际墨迹（字体 glyf 头的包围盒不可信），再把长边缩放到原视觉尺寸并按墨迹居中。
		ImFont* font = ImGui::GetFont();
		unsigned int codepoint = 0;
		ImTextCharFromUtf8(&codepoint, glyph, nullptr);
		float glyphFontSize = Inkeys::UI::Setting::TitleBarCaptionGlyphSizeDip * settingGlobalScale;
		ImVec2 inkMin, inkMax;
		if (!ImFluent::GetGlyphInkBounds(font, glyphFontSize, codepoint, &inkMin, &inkMax)) return;
		const float extent = (std::max)(inkMax.x - inkMin.x, inkMax.y - inkMin.y);
		if (extent <= 0.0F) return;
		glyphFontSize *= Inkeys::UI::Setting::TitleBarCaptionGlyphExtentDip * settingGlobalScale / extent;
		if (!ImFluent::GetGlyphInkBounds(font, glyphFontSize, codepoint, &inkMin, &inkMax)) return;
		drawList->AddText(font, glyphFontSize,
			{ std::round((bounds.Min.x + bounds.Max.x - inkMin.x - inkMax.x) * 0.5F),
				std::round((bounds.Min.y + bounds.Max.y - inkMin.y - inkMax.y) * 0.5F) },
			glyphColor, glyph);
	}

	[[nodiscard]] bool IsSettingCaptionHit(LRESULT hit) noexcept
	{
		return hit == HTMINBUTTON || hit == HTMAXBUTTON || hit == HTCLOSE;
	}

	void InvokeSettingCaptionCommand(HWND hwnd, LRESULT hit) noexcept
	{
		if (!hwnd) return;
		switch (hit)
		{
		case HTMINBUTTON:
			(void)PostMessageW(hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);
			break;
		case HTMAXBUTTON:
			(void)PostMessageW(hwnd, WM_SYSCOMMAND,
				IsZoomed(hwnd) ? SC_RESTORE : SC_MAXIMIZE, 0);
			break;
		case HTCLOSE:
			// Settings 的既有语义是关闭按钮隐藏窗口；SC_CLOSE 会在本
			// WndProc 中统一拦截到 Hide()，不会退出整个 Inkeys 进程。
			(void)PostMessageW(hwnd, WM_SYSCOMMAND, SC_CLOSE, 0);
			break;
		default:
			break;
		}
	}

	void UpdateLegacySettingSystemMenu(HWND hwnd, HMENU menu) noexcept
	{
		const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
		const auto state = Inkeys::UI::Setting::ResolveSettingSystemMenuState(
			IsIconic(hwnd) != FALSE, IsZoomed(hwnd) != FALSE, (style & WS_THICKFRAME) != 0,
			(style & WS_MINIMIZEBOX) != 0, (style & WS_MAXIMIZEBOX) != 0);
		const auto enable = [&](UINT command, bool available)
			{ (void)EnableMenuItem(menu, command, MF_BYCOMMAND | (available ? MF_ENABLED : MF_GRAYED)); };
		enable(SC_RESTORE, state.restore); enable(SC_MOVE, state.move); enable(SC_SIZE, state.size);
		enable(SC_MINIMIZE, state.minimize); enable(SC_MAXIMIZE, state.maximize);
	}

	void ShowLegacySettingSystemMenu(HWND hwnd, const POINT* location = nullptr) noexcept
	{
		// 旧 Aero 去掉原生 caption 后仍展示 HWND 自带的本地化系统菜单，不另造菜单资源。
		HMENU menu = GetSystemMenu(hwnd, FALSE);
		if (!menu) return;
		POINT point{};
		if (location) point = *location;
		else
		{
			const auto geometry = ResolveSettingTitleBarGeometry(hwnd);
			point = { static_cast<LONG>(geometry.icon.left), static_cast<LONG>(geometry.height) };
			if (!ClientToScreen(hwnd, &point)) return;
		}
		settingCaptionPressedHit.store(HTNOWHERE, memory_order_release);
		(void)SetForegroundWindow(hwnd);
		UpdateLegacySettingSystemMenu(hwnd, menu);
		const UINT command = static_cast<UINT>(TrackPopupMenuEx(menu,
			TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, hwnd, nullptr));
		// 所有动作仍回到既有系统命令路径，SC_CLOSE 继续隐藏设置而不退出软件。
		if (command) (void)PostMessageW(hwnd, WM_SYSCOMMAND, command, 0);
	}

	enum class SettingBusinessKind
	{
		SyncDraw3State,
		RetryCanvasRecovery,
		RetryWorkspaceTransition,
		WorkspaceTransitionFailureNotice,
		WriteConfig,
		ShellExecute,
		Information,
		ConfirmRestart,
		// 调试页“崩溃恢复测试”：确认后触发 crashTest 指定的故障。
		ConfirmCrashTest,
		CaptureWindowSnapshot,
		Restart,
		Close,
		ShowWindow,
		HideWindow,
		ClearInstallerAndSetAutoUpdate,
		ClearInstallerAndSetChannel,
		ClearInstallerAndSetArchitecture,
		CreateShortcut,
		EnsureShortcut,
		ConfigureDdb,
		RestartDdb,
		WriteDdb,
		SetStartup,
		StartAutomaticUpdate,
		// 把某个第三方插件的设置项取值写盘，value 为插件 ID；写出的是执行时刻取值表里最新的值。
		WritePluginSettings,
		// 内置第三方插件的安装、升级/降级或卸载：value 为插件 ID，pluginAction 为操作，text 为插件名（卸载确认框用）。
		// dialogText 依次为：提示框标题、确定、失败说明、卸载框标题、卸载框正文（含 {}）、是、否。
		PluginPackage,
	};

	struct SettingBusinessCommand
	{
		SettingBusinessKind kind = SettingBusinessKind::WriteConfig;
		wstring text;
		wstring verb;
		wstring parameters;
		wstring directory;
		string value;
		string digest;
		string jsonPayload;
		string ddbCloseJsonPayload;
		string ddbOpenJsonPayload;
		Inkeys::Drawing::Draw3::CanvasRecoveryState recovery;
		std::uint64_t workspaceFailureRevision = 0;
		std::uint64_t visibilitySerial = 0;
		bool flag = false;
		bool secondaryFlag = false;
		int showCommand = SW_SHOW;
		I18n::TextSnapshot dialogText;
		Inkeys::Business::DesktopShortcut::Kind shortcutKind = Inkeys::Business::DesktopShortcut::Kind::App;
		int crashTest = 0; // 0 野指针、1 模拟绘制致命错误、2 模拟界面卡死
		Inkeys::UI::Setting::Plugins::PackageAction pluginAction = Inkeys::UI::Setting::Plugins::PackageAction::Install;
		chrono::steady_clock::time_point windowSnapshotDue{};
	};

	class SettingBusinessQueue
	{
	public:
		using ExecuteOverride = bool (*)(const SettingBusinessCommand&, stop_token, void*);
		explicit SettingBusinessQueue(ExecuteOverride execute = nullptr, void* context = nullptr)
			: executeOverride_(execute), executeContext_(context) {}
		bool Start()
		{
			lock_guard lock(mutex_);
			if (worker_.joinable()) return true;
			stopping_ = false;
			try
			{
				worker_ = jthread([this](stop_token token) { Run(token); });
			}
			catch (...)
			{
				return false;
			}
			return true;
		}

		void Stop() noexcept
		{
			{
				lock_guard lock(mutex_);
				stopping_ = true;
				windowSnapshotDue_.reset();
			}
			// 先取消正在显示的对话框，再等待 FIFO；已接受的持久化命令仍需排空。
			worker_.request_stop();
			condition_.notify_all();
			if (worker_.joinable())
			{
				worker_.join();
			}
			lock_guard lock(mutex_);
			commands_.clear();
		}

		void Enqueue(SettingBusinessCommand command)
		{
			{
				lock_guard lock(mutex_);
				if (stopping_ || !worker_.joinable()) return;
				if (command.kind == SettingBusinessKind::CaptureWindowSnapshot)
				{
					if (windowSnapshotDue_) return;
					windowSnapshotDue_ = chrono::steady_clock::now() + chrono::seconds(5);
				}
				else
				{
					// FIFO 节点完整拥有 payload，禁止借用帧内字符串或临时对象。
					commands_.push_back(std::move(command));
				}
			}
			condition_.notify_one();
		}

		bool WindowSnapshotPending()
		{
			lock_guard lock(mutex_);
			return windowSnapshotDue_.has_value();
		}

	private:
		void Run(stop_token token) noexcept
		{
			for (;;)
			{
				SettingBusinessCommand command;
				bool cancelExternal = false;
				{
					unique_lock lock(mutex_);
					// 定时等待释放队列锁，让配置写入和其他命令继续按 FIFO 执行。
					const auto due = windowSnapshotDue_;
					const auto ready = [&] { return stopping_ || !commands_.empty() || windowSnapshotDue_ != due; };
					if (due) condition_.wait_until(lock, token, *due, ready);
					else condition_.wait(lock, token, ready);
					// 停止生产后继续排空既有命令，避免退出时丢失最后一次配置写盘。
					cancelExternal = stopping_ || token.stop_requested();
					if (!cancelExternal && windowSnapshotDue_ && chrono::steady_clock::now() >= *windowSnapshotDue_)
					{
						command.kind = SettingBusinessKind::CaptureWindowSnapshot;
						command.windowSnapshotDue = *windowSnapshotDue_;
					}
					else
					{
						if (commands_.empty() && cancelExternal) break;
						if (commands_.empty()) continue;
						command = std::move(commands_.front());
						commands_.pop_front();
					}
				}
				bool succeeded = false;
				try
				{
					if (!cancelExternal || MustDrain(command.kind))
						succeeded = executeOverride_ ? executeOverride_(command, token, executeContext_)
							: Execute(command, token);
				}
				catch (...) { succeeded = false; }
				if (command.kind == SettingBusinessKind::CaptureWindowSnapshot)
				{
					lock_guard lock(mutex_);
					if (windowSnapshotDue_ == command.windowSnapshotDue) windowSnapshotDue_.reset();
				}
				if (executeOverride_) continue; // 无窗口生产探针不发布真实 UI 状态。
				{
					lock_guard stateLock(settingStateMutex);
					const auto nextSerial =
						settingSessionState.BusinessCompletion().serial + 1;
					// worker 只在此发布不可变完成快照，渲染线程负责消费。
					settingSessionState.PublishBusinessCompletion(nextSerial, succeeded);
				}
				Inkeys::UI::RenderPipeline::Request(
					Inkeys::UI::RenderPipeline::Client::Settings);
			}
		}

		static bool MustDrain(SettingBusinessKind kind) noexcept
		{
			return kind == SettingBusinessKind::WriteConfig || kind == SettingBusinessKind::WriteDdb
				|| kind == SettingBusinessKind::ConfigureDdb || kind == SettingBusinessKind::RestartDdb
				|| kind == SettingBusinessKind::ClearInstallerAndSetAutoUpdate
				|| kind == SettingBusinessKind::ClearInstallerAndSetChannel
				|| kind == SettingBusinessKind::ClearInstallerAndSetArchitecture
				|| kind == SettingBusinessKind::WritePluginSettings;
		}
		bool CaptureWindowSnapshot(chrono::steady_clock::time_point due, stop_token token)
		{
			{
				lock_guard lock(mutex_);
				if (windowSnapshotDue_ != due || token.stop_requested() || offSignal.load() != 0) return false;
			}
			const auto snapshot = Inkeys::Window::GetService().CaptureDiagnosticSnapshot();
			if (!snapshot) return false;

			namespace Draw3 = Inkeys::Drawing::Draw3;
			const auto runtime = Draw3::ProductRuntimeSnapshot();
			const wchar_t* workspace = runtime.workspace == Draw3::Bridge::Workspace::Whiteboard ? L"whiteboard"
				: runtime.workspace == Draw3::Bridge::Workspace::Presentation ? L"ppt" : L"desktop";
			const auto backend = utf8ToUtf16(Draw3::InputPreferenceName(runtime.resolvedInputBackend));
			const auto line = Inkeys::Window::Detail::FormatDiagnosticSnapshot(*snapshot,
				{ workspace, backend, runtime.running, runtime.selectionMode, runtime.presentationInputReady,
					runtime.inputDownPublished, runtime.inputMovePublished, runtime.inputTerminalPublished });

			// 设置窗口关闭不取消采集（延时就是为了让用户回到现场）；只有队列停止或程序退出才放弃。
			lock_guard lock(mutex_);
			if (windowSnapshotDue_ != due || token.stop_requested() || offSignal.load() != 0) return false;
			Inkeys::Log::Info(Inkeys::Log::Module::Window, line);
			return true;
		}

		bool Execute(const SettingBusinessCommand& command, stop_token token)
		{
			if (token.stop_requested() && !MustDrain(command.kind)) return false;
			switch (command.kind)
			{
			case SettingBusinessKind::CaptureWindowSnapshot:
				return CaptureWindowSnapshot(command.windowSnapshotDue, token);
			case SettingBusinessKind::RetryCanvasRecovery:
				return Inkeys::Drawing::Draw3::RetryProductCanvasRecovery(command.recovery);
			case SettingBusinessKind::RetryWorkspaceTransition:
				return RetryWorkspaceTransitionIfRevision(command.workspaceFailureRevision);
			case SettingBusinessKind::SyncDraw3State:
				::SyncDraw3State();
				return true;
			case SettingBusinessKind::WriteConfig:
				// 唯一保存入口：写出执行时最新的完整配置，后写者不会把他人的新值回退。
				return Inkeys::config.Write();
			case SettingBusinessKind::ShellExecute:
				return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,
					command.verb.empty() ? nullptr : command.verb.c_str(),
					command.text.c_str(),
					command.parameters.empty() ? nullptr : command.parameters.c_str(),
					command.directory.empty() ? nullptr : command.directory.c_str(),
					command.showCommand)) > 32;
			case SettingBusinessKind::WorkspaceTransitionFailureNotice:
				// 排队期间可能已取消或成功重试；旧故障不能再弹提示。
				if (WorkspaceTransitionFailureRevision() != command.workspaceFailureRevision) return false;
				[[fallthrough]];
			case SettingBusinessKind::Information:
			{
				const auto& title = command.dialogText.text[0];
				const auto& okLabel = command.dialogText.text[1];
				auto request = Inkeys::UI::MessageBox::MakeOkRequest(
					title.c_str(), command.text.c_str());
				request.language = command.dialogText.language;
				request.cancellation = token;
				request.labels.ok = okLabel.c_str();
				request.owner = Inkeys::Window::GetService().Handle(
					Inkeys::Window::WindowRole::Setting);
				request.requireOwner = true;
				request.fallback.modality =
					Inkeys::UI::MessageBox::SystemModality::System;
				return Inkeys::UI::MessageBox::Show(request)
					!= Inkeys::UI::MessageBox::Result::Failed;
			}
			case SettingBusinessKind::ConfirmRestart:
			{
				const auto& title = command.dialogText.text[0];
				const auto& okLabel = command.dialogText.text[1];
				const auto& cancelLabel = command.dialogText.text[2];
				auto request = Inkeys::UI::MessageBox::MakeOkCancelRequest(
					title.c_str(), command.text.c_str());
				request.language = command.dialogText.language;
				request.cancellation = token;
				request.labels.ok = okLabel.c_str();
				request.labels.cancel = cancelLabel.c_str();
				request.owner = Inkeys::Window::GetService().Handle(
					Inkeys::Window::WindowRole::Setting);
				request.requireOwner = true;
				request.fallback.modality =
					Inkeys::UI::MessageBox::SystemModality::System;
				if (Inkeys::UI::MessageBox::Show(request)
					== Inkeys::UI::MessageBox::Result::Ok && !token.stop_requested())
					RestartProgram();
				return true;
			}
			case SettingBusinessKind::ConfirmCrashTest:
			{
				// 确认框在业务 worker 上等待用户，不占用 UI3 调度线程（否则等待本身会被看门狗判为卡死）。
				const auto& title = command.dialogText.text[0];
				const auto& okLabel = command.dialogText.text[1];
				const auto& cancelLabel = command.dialogText.text[2];
				auto request = Inkeys::UI::MessageBox::MakeOkCancelRequest(
					title.c_str(), command.text.c_str());
				request.language = command.dialogText.language;
				request.cancellation = token;
				request.labels.ok = okLabel.c_str();
				request.labels.cancel = cancelLabel.c_str();
				request.defaultResult = Inkeys::UI::MessageBox::Result::Cancel;
				request.owner = Inkeys::Window::GetService().Handle(
					Inkeys::Window::WindowRole::Setting);
				request.requireOwner = true;
				request.fallback.modality =
					Inkeys::UI::MessageBox::SystemModality::System;
				if (Inkeys::UI::MessageBox::Show(request)
					!= Inkeys::UI::MessageBox::Result::Ok || token.stop_requested()) return true;
				if (command.crashTest == 0)
				{
					// 真实访问违规：走 Windows 崩溃回调（UEF）路径。volatile 防止编译器优化掉写入。
					int* volatile wildPointer = nullptr;
					*wildPointer = 0x1C6;
				}
				else if (command.crashTest == 1)
					Inkeys::Drawing::Draw3::InjectProductDebugFatal();
				else if (command.crashTest == 2)
				{
					// 让 UI3 共享调度线程卡住 20 秒，约 15 秒后由看门狗按 ThreadHang 处理。
					// 看门狗未启动（启动未完成）时不会触发，不投递，避免白白卡住界面。
					if (!Inkeys::Fatal::RuntimeArmed())
					{
						Inkeys::Log::Warn(Inkeys::Log::Module::Setting, "模拟界面卡死未执行：教学安全模式看门狗未启动");
						return true;
					}
					if (!Inkeys::UI::RenderPipeline::PostControl([] { Sleep(20000); }))
						Inkeys::Log::Warn(Inkeys::Log::Module::Setting, "模拟界面卡死未执行：UI3 调度器拒绝控制任务");
				}
				return true;
			}
			case SettingBusinessKind::Restart:
				RestartProgram();
				return true;
			case SettingBusinessKind::Close:
				CloseProgram();
				return true;
			case SettingBusinessKind::ShowWindow:
			{
				const auto current = [serial = command.visibilitySerial]
				{
					lock_guard stateLock(settingStateMutex);
					return settingSessionState.IsVisible() && settingSessionState.GetOpenRequest().serial == serial;
				};
				if (!current()) return true;
				auto& windows = Inkeys::Window::GetService();
				constexpr auto role = Inkeys::Window::WindowRole::Setting;
				const bool shown = windows.Show(role, current);
				if (IsWindowVisible(windows.Handle(role))) return shown;
				// 原生显示未生效时，仅撤销这一次 Show，避免让主栏保留过期的高亮。
				lock_guard stateLock(settingStateMutex);
				if (settingSessionState.IsVisible() && settingSessionState.GetOpenRequest().serial == command.visibilitySerial)
					settingSessionState.SetVisible(false);
				return false;
			}
			case SettingBusinessKind::HideWindow:
				return Inkeys::Window::GetService().Hide(Inkeys::Window::WindowRole::Setting,
					[serial = command.visibilitySerial]
					{
						lock_guard stateLock(settingStateMutex);
						return !settingSessionState.IsVisible() && settingSessionState.HideSerial() == serial;
					});
			case SettingBusinessKind::ClearInstallerAndSetAutoUpdate:
			case SettingBusinessKind::ClearInstallerAndSetChannel:
			case SettingBusinessKind::ClearInstallerAndSetArchitecture:
			{
				const auto installerDir = globalPath + L"installer";
				error_code ec;
				if (filesystem::exists(installerDir, ec)) filesystem::remove_all(installerDir, ec);
				if (!ec) filesystem::create_directory(installerDir, ec);
				if (ec) return false;
				return Inkeys::config.Write();
			}
			case SettingBusinessKind::CreateShortcut:
			case SettingBusinessKind::EnsureShortcut:
			{
				// FIFO worker 独占本次冻结的名称/路径；COM 初始化也留在执行线程。
				const HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
				if (FAILED(initialized) && initialized != RPC_E_CHANGED_MODE) return false;
				struct ComScope { HRESULT result; ~ComScope() { if (SUCCEEDED(result)) CoUninitialize(); } } com{ initialized };
				if (!Inkeys::Business::DesktopShortcut::IsValidName(command.text, command.parameters.size())
					|| command.parameters.empty()) return false;
				if (command.kind == SettingBusinessKind::EnsureShortcut)
					return shortcutAssistant.SetShortcut(command.text, command.flag, command.secondaryFlag, command.parameters, command.shortcutKind, command.directory);
				const auto path = (filesystem::path(command.parameters) / (command.text + L".lnk")).wstring();
				if (_waccess(path.c_str(), 0) != -1 && shortcutAssistant.MatchesShortcut(path, command.directory, command.shortcutKind)) return true;
				const bool succeeded = shortcutAssistant.CreateShortcut(path, command.directory, command.shortcutKind);
				if (succeeded) SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
				return succeeded;
			}
			case SettingBusinessKind::ConfigureDdb:
			{
				const wstring& executable = command.text;
				if (executable != pluginPath + L"DesktopDrawpadBlocker\\DesktopDrawpadBlocker.exe" ||
					command.directory != pluginPath + L"DesktopDrawpadBlocker" ||
					command.digest != ddbInteractionSetList.DdbSHA256) return false;
				// 写盘的是执行时最新配置，提权也以该时刻的管理员偏好为准，避免用户已关闭后仍以管理员启动。
				const bool savedRunAsAdmin = Inkeys::config.PlugIn.DesktopDrawpadBlocker.RunAsAdmin;
				const bool configWritten = Inkeys::config.Write();
				if (token.stop_requested()) return configWritten;
				if (command.flag)
				{
					if (!configWritten) return false;
					error_code ec;
					filesystem::create_directories(command.directory, ec);
					if (ec) return false;
					const DWORD directoryAttributes = GetFileAttributesW(command.directory.c_str());
					const DWORD executableAttributes = GetFileAttributesW(executable.c_str());
					if (directoryAttributes == INVALID_FILE_ATTRIBUTES ||
						!(directoryAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
						(directoryAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
						(executableAttributes != INVALID_FILE_ATTRIBUTES &&
							(executableAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))))
						return false;
					bool extract = _waccess(executable.c_str(), 0) == -1;
					if (!extract && !command.digest.empty())
					{
						sha256wrapper wrapper;
						extract = wrapper.getHashFromFileW(executable) != command.digest;
						if (extract && isProcessRunning(executable.c_str()))
						{
							WriteDdbInteractionJson(command.ddbCloseJsonPayload);
							for (int i = 0; i < 20 && !token.stop_requested() && isProcessRunning(executable.c_str()); ++i)
								this_thread::sleep_for(chrono::milliseconds(500));
						}
					}
					if (token.stop_requested()) return configWritten;
					if (extract && !Inkeys::Load::ExtractResourceFile(
						executable, L"EXE", MAKEINTRESOURCE(237))) return false;
					if (token.stop_requested()) return configWritten;
					if (!isProcessRunning(executable.c_str()))
					{
						WriteDdbInteractionJson(command.ddbOpenJsonPayload);
						return LaunchVerifiedDesktopDrawpadBlocker(command.secondaryFlag && savedRunAsAdmin);
					}
					return true;
				}
				// 禁用请求即使配置写回失败也要撤销正在运行的插件与自启。
				const bool closeRequested = WriteDdbInteractionJson(command.ddbCloseJsonPayload);
				SetStartupState(false, executable, L"$Inkeys_DesktopDrawpadBlocker");
				error_code ec;
				filesystem::remove(command.directory + L"\\start_up.signal", ec);
				return configWritten && closeRequested;
			}
			case SettingBusinessKind::RestartDdb:
			{
				if (command.text != pluginPath + L"DesktopDrawpadBlocker\\DesktopDrawpadBlocker.exe")
					return false;
				const bool savedRunAsAdmin = Inkeys::config.PlugIn.DesktopDrawpadBlocker.RunAsAdmin;
				const bool configWritten = Inkeys::config.Write();
				if (token.stop_requested()) return configWritten;
				// 提升必须先持久化，且以本次写盘时的偏好为准；降权即使写盘失败仍优先降低本次权限。
				const bool elevate = command.flag && savedRunAsAdmin;
				if (!configWritten && elevate) return false;
				if (!isProcessRunning(command.text.c_str())) return configWritten;
				WriteDdbInteractionJson(command.ddbCloseJsonPayload);
				for (int i = 0; i < 25 && !token.stop_requested() && isProcessRunning(command.text.c_str()); ++i)
					this_thread::sleep_for(chrono::milliseconds(500));
				if (token.stop_requested()) return configWritten;
				if (isProcessRunning(command.text.c_str())) return false;
				WriteDdbInteractionJson(command.ddbOpenJsonPayload);
				return LaunchVerifiedDesktopDrawpadBlocker(elevate) && configWritten;
			}
			case SettingBusinessKind::WriteDdb:
				(void)Inkeys::config.Write();
				return WriteDdbInteractionJson(command.ddbCloseJsonPayload);
			case SettingBusinessKind::SetStartup:
				return SetStartupState(command.flag, command.text,
					command.parameters);
			case SettingBusinessKind::StartAutomaticUpdate:
				thread(AutomaticUpdate).detach();
				return true;
			case SettingBusinessKind::WritePluginSettings:
				return Inkeys::UI::Setting::Plugins::FlushSettings(command.value);
			case SettingBusinessKind::PluginPackage:
			{
				namespace Plugins = Inkeys::UI::Setting::Plugins;
				const auto& text = command.dialogText.text;
				const auto settingOwner = Inkeys::Window::GetService().Handle(Inkeys::Window::WindowRole::Setting);
				bool keepData = true;
				if (command.pluginAction == Plugins::PackageAction::Uninstall)
				{
					// 是否保留用户数据：“是”保留、“否”一并删除；右上角 × 取消卸载。
					wstring body = text[4];
					if (const size_t at = body.find(L"{}"); at != wstring::npos) body.replace(at, 2, command.text);
					auto request = Inkeys::UI::MessageBox::MakeYesNoRequest(text[3].c_str(), body.c_str());
					request.language = command.dialogText.language;
					request.cancellation = token;
					request.labels.yes = text[5].c_str();
					request.labels.no = text[6].c_str();
					request.showCloseButton = true;
					request.dismissEnabled = true;
					request.dismissResult = Inkeys::UI::MessageBox::Result::Dismissed;
					request.owner = settingOwner;
					request.requireOwner = true;
					request.fallback.modality = Inkeys::UI::MessageBox::SystemModality::System;
					const auto answer = Inkeys::UI::MessageBox::Show(request);
					if (token.stop_requested() || (answer != Inkeys::UI::MessageBox::Result::Yes
						&& answer != Inkeys::UI::MessageBox::Result::No))
					{
						Plugins::CancelPackageAction(command.value);
						return true;
					}
					keepData = answer == Inkeys::UI::MessageBox::Result::Yes;
				}
				const Plugins::PackageOutcome outcome = Plugins::RunPackageAction(command.pluginAction, command.value, keepData);
				// 启用状态改在内存里；写盘失败时重启后可能回到旧状态，记下来便于排查。
				if (outcome.needsConfigWrite && !Inkeys::config.Write())
					Inkeys::Log::TryFormat(Inkeys::Log::Level::Warn, Inkeys::Log::Module::Setting,
						"插件 {} 的安装、卸载或替换完成后，配置没能写盘", command.value);
				if (outcome.ok || token.stop_requested()) return true;
				// 失败：说明加原因，用提示框告诉用户（详细经过在日志里）。
				wstring message = text[2];
				if (!outcome.detail.empty()) message += L"\n" + utf8ToUtf16(outcome.detail);
				auto request = Inkeys::UI::MessageBox::MakeOkRequest(text[0].c_str(), message.c_str());
				request.language = command.dialogText.language;
				request.cancellation = token;
				request.labels.ok = text[1].c_str();
				request.owner = settingOwner;
				request.requireOwner = true;
				request.fallback.modality = Inkeys::UI::MessageBox::SystemModality::System;
				(void)Inkeys::UI::MessageBox::Show(request);
				return true;
			}
			}
			return false;
		}

		ExecuteOverride executeOverride_ = nullptr;
		void* executeContext_ = nullptr;
		mutex mutex_;
		condition_variable_any condition_;
		deque<SettingBusinessCommand> commands_;
		optional<chrono::steady_clock::time_point> windowSnapshotDue_;
		jthread worker_;
		bool stopping_ = true;
	};

	SettingBusinessQueue settingBusinessQueue;
	// 拖动透明度期间只合并保存请求；窗口隐藏或关闭时由 Hide/Shutdown 补写。
	atomic<bool> cursorOpacitySavePending{ false };
	thread_local bool settingRenderingOnCurrentThread = false;

	struct SettingRenderScope
	{
		bool previous = settingRenderingOnCurrentThread;
		SettingRenderScope() { settingRenderingOnCurrentThread = true; }
		~SettingRenderScope() { settingRenderingOnCurrentThread = previous; }
	};

	void QueueBusiness(SettingBusinessCommand command)
	{
		// 同一渲染帧入队的正文与公共文案冻结在一起；worker 不再读取后来的语言。
		if (command.dialogText.text.size() < 3 && (command.kind == SettingBusinessKind::Information
			|| command.kind == SettingBusinessKind::ConfirmRestart
			|| command.kind == SettingBusinessKind::ConfirmCrashTest
			|| command.kind == SettingBusinessKind::WorkspaceTransitionFailureNotice))
		{
			command.dialogText.text = { L"Inkeys Tips", L"OK", L"Cancel" };
			(void)I18n::capture({ I18nKey.Dialogs.Common.TipsTitle, I18nKey.Dialogs.Common.OK,
				I18nKey.Dialogs.Common.Cancel }, command.dialogText);
		}
		// 配置值在生产者线程写入 Inkeys::config；worker 执行时统一经 Inkeys::config.Write() 写出最新状态。
		// DDB 交换文件内容仍在入队时冻结，保持插件命令的 FIFO 语义。
		switch (command.kind)
		{
		case SettingBusinessKind::ClearInstallerAndSetAutoUpdate:
		case SettingBusinessKind::ClearInstallerAndSetChannel:
		case SettingBusinessKind::ClearInstallerAndSetArchitecture:
			if (command.kind == SettingBusinessKind::ClearInstallerAndSetAutoUpdate)
				Inkeys::config.Application.Update.Enable = command.flag;
			else if (command.kind == SettingBusinessKind::ClearInstallerAndSetChannel)
				Inkeys::config.SetUpdateChannel(command.value);
			else
				Inkeys::config.SetUpdateArchitecture(command.value);
			break;
		case SettingBusinessKind::ConfigureDdb:
			Inkeys::config.PlugIn.DesktopDrawpadBlocker.Enable = command.flag;
			Inkeys::config.PlugIn.DesktopDrawpadBlocker.RunAsAdmin = command.secondaryFlag;
			ddbInteractionSetList.hostPath = command.parameters;
			command.ddbCloseJsonPayload = CaptureDdbInteractionJson(true, true);
			command.ddbOpenJsonPayload = CaptureDdbInteractionJson(true, false);
			break;
		case SettingBusinessKind::RestartDdb:
			command.ddbCloseJsonPayload = CaptureDdbInteractionJson(true, true);
			command.ddbOpenJsonPayload = CaptureDdbInteractionJson(true, false);
			break;
		case SettingBusinessKind::WriteDdb:
			command.ddbCloseJsonPayload = CaptureDdbInteractionJson(
				command.flag, command.secondaryFlag);
			break;
		default:
			break;
		}
		settingBusinessQueue.Enqueue(std::move(command));
	}

	void QueueConfigWrite()
	{
		// 设置渲染与 Draw3 都会提交；worker 执行时写出最新配置，无需在入队时冻结快照。
		QueueBusiness({ SettingBusinessKind::WriteConfig });
	}

	void RenderDraw3InputMode(const IdtSysVersionStruct& version, const string& restartRequired)
	{
		using namespace Inkeys::Drawing::Draw3;
		const auto& text = I18nKey.SettingsUI.Performance.InputMode;
		auto& saved = Inkeys::config.Experimental.Inkeys3.Draw3.InputMode;
		const auto preference = static_cast<InputPreference>(saved.load());
		const vector<string> items{
			IA(I18nKey.SettingsUI.Performance.PresentationMode.Automatic) + IA(I18nKey.SettingsUI.Design.RecommendedSuffix),
			"RealTimeStylus", "WM_POINTER", IA(text.MouseCompatibility) };
		// 说明只面向用户；实际后端与回退原因在“软件调试”画布初始化输出中展示。
		const string description = IA(text.E);
		// 所有选项都可选，便携版换到其他系统时由启动链自动回退（Win7 手选 Pointer 解析为 RTS）。
		int selected = static_cast<int>(preference);
		// RTS 不接收精确式触控板手势；Win8.1/10 只有 WM_POINTER 能用白板触控板手势。
		if (preference == InputPreference::RealTimeStylus)
			Design::Notice("##draw3-input-rts-touchpad", IA(text.RtsTouchpadNotice).c_str(), nullptr);
		else if (preference == InputPreference::Pointer && !SupportsPointerInput(version.majorVersion, version.minorVersion))
			Design::Notice("##draw3-input-pointer-unsupported", IA(text.PointerUnsupported).c_str(), nullptr,
				ImFluentInfoSeverity_Warning);
		// 鼠标兼容是可选的降级方式而非不兼容组合，用信息级别说明它放弃的能力。
		else if (preference == InputPreference::MouseCompatibility)
			Design::Notice("##draw3-input-mouse-compat", IA(text.MouseCompatibilityNotice).c_str(), nullptr);
		if (Design::ComboRow(SettingRows::Draw3InputMode.id, IA(SettingRows::Draw3InputMode.title).c_str(), description.c_str(), "\uec8d",
			selected, items, restartRequired.c_str(), true, true))
		{
			saved = selected;
			QueueConfigWrite();
		}
	}

	void QueuePptComWriteSetting()
	{
		// PPT 配置已并入 main.json：先通知 PPT 界面刷新，再按普通配置写盘。
		Inkeys::UI::Ppt::NotifyConfigurationChanged(Inkeys::UI::Ppt::ConfigGroup::All);
		QueueConfigWrite();
	}

	bool CommitDesktopShortcutNamePreference(const Design::DesktopShortcutDraft& draft, std::size_t directoryLength,
		const Design::DesktopShortcutDraft* other = nullptr)
	{
		using namespace Inkeys::Business::DesktopShortcut;
		const bool whiteboard = draft.names.kind == Kind::Whiteboard;
		auto customName = utf8ToUtf16(draft.customName);
		if (draft.preset == CustomPreset(draft.names.kind) && !IsValidName(customName, directoryLength)) return false;
		const auto name = Design::ResolveDesktopShortcutDraftName(draft);
		if (other && Design::DesktopShortcutDraftNamesCollide(draft, *other)) return false;
		const auto otherPreference = whiteboard ? Inkeys::config.GetShortcutNamePreference() : Inkeys::config.GetWhiteboardShortcutNamePreference();
		const auto otherNames = other ? other->names : CaptureDesktopShortcutNames(whiteboard ? Kind::App : Kind::Whiteboard);
		if (NamesCollide(name, ResolveName(otherPreference.first, otherPreference.second, otherNames))) return false;
		if (!IsValidName(customName)) customName = whiteboard
			? Inkeys::config.GetWhiteboardShortcutNamePreference().second : Inkeys::config.GetShortcutNamePreference().second;
		return whiteboard ? Inkeys::config.SetWhiteboardShortcutNamePreference(draft.preset, std::move(customName))
			: Inkeys::config.SetShortcutNamePreference(draft.preset, std::move(customName));
	}

	SettingBusinessCommand MakeDesktopShortcutCommand(SettingBusinessKind kind, const wstring& directory,
		const Inkeys::Business::DesktopShortcut::NameOptions& names)
	{
		const bool whiteboard = names.kind == Inkeys::Business::DesktopShortcut::Kind::Whiteboard;
		const auto preference = whiteboard ? Inkeys::config.GetWhiteboardShortcutNamePreference() : Inkeys::config.GetShortcutNamePreference();
		SettingBusinessCommand command;
		command.kind = kind; command.shortcutKind = names.kind;
		command.text = Inkeys::Business::DesktopShortcut::ResolveName(preference.first, preference.second, names);
		command.directory = GetCurrentExePath();
		command.parameters = directory;
		command.flag = whiteboard ? Inkeys::config.Application.WhiteboardShortcut.CorrectLnk.load() : Inkeys::config.Application.Shortcut.CorrectLnk.load();
		command.secondaryFlag = whiteboard ? Inkeys::config.Application.WhiteboardShortcut.CreateLnk.load() : Inkeys::config.Application.Shortcut.CreateLnk.load();
		return command;
	}

	void QueueShellExecute(wstring target, wstring verb = {},
		wstring parameters = {}, wstring directory = {}, int showCommand = SW_SHOW)
	{
		SettingBusinessCommand command;
		command.kind = SettingBusinessKind::ShellExecute;
		command.text = std::move(target);
		command.verb = std::move(verb);
		command.parameters = std::move(parameters);
		command.directory = std::move(directory);
		command.showCommand = showCommand;
		QueueBusiness(std::move(command));
	}

	void QueueInformation(wstring message)
	{
		QueueBusiness({ SettingBusinessKind::Information, std::move(message) });
	}

	void QueueConfirmRestart(wstring message)
	{
		QueueBusiness({ SettingBusinessKind::ConfirmRestart, std::move(message) });
	}

	void QueueConfirmCrashTest(int crashTest, wstring message)
	{
		SettingBusinessCommand command{ SettingBusinessKind::ConfirmCrashTest, std::move(message) };
		command.crashTest = crashTest;
		QueueBusiness(std::move(command));
	}

	// 内置第三方插件的操作：在渲染线程上冻结确认框与失败提示的文案，交给后台队列执行。
	void QueuePluginPackage(Inkeys::UI::Setting::Plugins::PackageAction action, const std::string& pluginId,
		const std::string& pluginName)
	{
		SettingBusinessCommand command;
		command.kind = SettingBusinessKind::PluginPackage;
		command.value = pluginId;
		command.text = utf8ToUtf16(pluginName);
		command.pluginAction = action;
		const auto& detail = I18nKey.SettingsUI.PlugIn.ThirdParty.Detail;
		command.dialogText.text = { L"Inkeys Tips", L"OK", L"The operation did not complete.", L"Uninstall plugin",
			L"Keep the user data of {}?", L"Yes", L"No" };
		(void)I18n::capture({ I18nKey.Dialogs.Common.TipsTitle, I18nKey.Dialogs.Common.OK, detail.OperationFailed,
			detail.UninstallDialogTitle, detail.UninstallDialogBody, I18nKey.Dialogs.Common.Yes, I18nKey.Dialogs.Common.No },
			command.dialogText);
		QueueBusiness(std::move(command));
	}

	void QueueRestart()
	{
		// 用户已确认重启；不能让旧业务队列阻止 15 秒监督器启动。
		::RestartProgram();
	}

	void QueueClose()
	{
		// 用户已确认关闭；原队列仍由正常退出流程排空。
		::CloseProgram();
	}

	void QueueDdbWriteInteraction(bool change, bool close)
	{
		SettingBusinessCommand command;
		command.kind = SettingBusinessKind::WriteDdb;
		command.flag = change;
		command.secondaryFlag = close;
		QueueBusiness(std::move(command));
	}

	bool QueueSetStartup(bool enabled, wstring path, const wstring& name)
	{
		SettingBusinessCommand command;
		command.kind = SettingBusinessKind::SetStartup;
		command.flag = enabled;
		command.text = std::move(path);
		command.parameters = name;
		QueueBusiness(std::move(command));
		return true;
	}

	void QueueAutomaticUpdate()
	{
		QueueBusiness({ SettingBusinessKind::StartAutomaticUpdate });
	}

	HINSTANCE QueueShellExecuteCompat(HWND, LPCWSTR operation, LPCWSTR file,
		LPCWSTR parameters, LPCWSTR directory, INT showCommand)
	{
		QueueShellExecute(file ? file : L"", operation ? operation : L"",
			parameters ? parameters : L"", directory ? directory : L"", showCommand);
		return reinterpret_cast<HINSTANCE>(static_cast<INT_PTR>(33));
	}

	struct SettingSessionCoroutine
	{
		struct promise_type
		{
			unique_lock<recursive_mutex>* inputLock = nullptr;
			SettingSessionCoroutine get_return_object() noexcept
			{
				return SettingSessionCoroutine(
					coroutine_handle<promise_type>::from_promise(*this));
			}
			suspend_always initial_suspend() const noexcept { return {}; }
			suspend_always final_suspend() const noexcept { return {}; }
			void return_void() const noexcept {}
			void unhandled_exception() const noexcept { terminate(); }
		};

		SettingSessionCoroutine() = default;
		explicit SettingSessionCoroutine(coroutine_handle<promise_type> value) noexcept
			: handle(value) {}
		SettingSessionCoroutine(SettingSessionCoroutine&& other) noexcept
			: handle(exchange(other.handle, {})) {}
		SettingSessionCoroutine& operator=(SettingSessionCoroutine&& other) noexcept
		{
			if (this == &other) return *this;
			Reset();
			handle = exchange(other.handle, {});
			return *this;
		}
		~SettingSessionCoroutine() { Reset(); }
		SettingSessionCoroutine(const SettingSessionCoroutine&) = delete;
		SettingSessionCoroutine& operator=(const SettingSessionCoroutine&) = delete;

		void Resume(unique_lock<recursive_mutex>& inputLock)
		{
			if (!handle || handle.done()) return;
			struct ResumeLockScope
			{
				unique_lock<recursive_mutex>*& activeLock;
				unique_lock<recursive_mutex>* previous;
				~ResumeLockScope() { activeLock = previous; }
			};
			// 只借用本次 Resume 的锁；挂起/返回后清除，不能跨帧保存调用栈引用。
			auto& activeLock = handle.promise().inputLock;
			const ResumeLockScope scope{ activeLock, exchange(activeLock, &inputLock) };
			handle.resume();
		}
		HRESULT Present(IDXGISwapChain* swapChain)
		{
			return Inkeys::UI::Setting::WithSettingInputUnlocked(
				*handle.promise().inputLock, [swapChain] { return swapChain->Present(1, 0); });
		}
		[[nodiscard]] bool Done() const noexcept { return !handle || handle.done(); }
		void Reset() noexcept
		{
			if (handle) handle.destroy();
			handle = {};
		}

		coroutine_handle<promise_type> handle{};
	};

	SettingSessionCoroutine settingSession;
}

// 软件构建信息
// signal1
struct
{
	wstring url;

	wstring repoUrl;
	wstring branch;
	wstring submitter;
	wstring buildTime;

	wstring buildOS;
	wstring buildOSVersion;
	wstring buildRunnerImageOS;
	wstring buildRunnerImageVersion;

	wstring msBuildVersion;
} settingCICD;
// signal1

namespace
{
	// 关闭系统触摸/笔的点击、长按等视觉反馈；SetWindowFeedbackSetting 为 Win8+ API，动态获取以兼容 Win7。
	void ConfigureNativeTouchFeedback(HWND hwnd) noexcept
	{
		using SetWindowFeedbackSettingFn = BOOL(WINAPI*)(HWND, FEEDBACK_TYPE, DWORD, UINT32, const void*);
		const HMODULE user32 = GetModuleHandleW(L"user32.dll");
		const auto setFeedback = user32
			? reinterpret_cast<SetWindowFeedbackSettingFn>(GetProcAddress(user32, "SetWindowFeedbackSetting"))
			: nullptr;
		if (!setFeedback) return;
		constexpr FEEDBACK_TYPE types[] = {
			FEEDBACK_TOUCH_CONTACTVISUALIZATION, FEEDBACK_TOUCH_TAP, FEEDBACK_TOUCH_DOUBLETAP,
			FEEDBACK_TOUCH_PRESSANDHOLD, FEEDBACK_TOUCH_RIGHTTAP, FEEDBACK_PEN_BARRELVISUALIZATION,
			FEEDBACK_PEN_TAP, FEEDBACK_PEN_DOUBLETAP, FEEDBACK_PEN_PRESSANDHOLD, FEEDBACK_PEN_RIGHTTAP,
			FEEDBACK_GESTURE_PRESSANDTAP };
		const BOOL disabled = FALSE;
		// 单项失败只影响该反馈，不影响窗口创建。
		for (const auto type : types) (void)setFeedback(hwnd, type, 0, sizeof(disabled), &disabled);
	}

	ImGuiMouseSource ToImGuiMouseSource(Inkeys::UI::Setting::PointerInput::Source source) noexcept
	{
		return source == Inkeys::UI::Setting::PointerInput::Source::Pen ? ImGuiMouseSource_Pen : ImGuiMouseSource_TouchScreen;
	}

	// 设置本地 Pointer 路由的消费者：在设置窗口线程、ImGui 锁内把触摸/笔接触写入 IO，并标明设备类型。
	void ApplySettingPointerEvent(const Inkeys::UI::Setting::PointerInput::PointerEvent& event)
	{
		using Type = Inkeys::UI::Setting::PointerInput::PointerEvent::Type;
		if (!Inkeys::UI::Setting::IsVisible()) return;
		lock_guard lock(settingImguiMutex);
		if (!ImGui::GetCurrentContext()) return;
		ImGuiIO& io = ImGui::GetIO();
		io.AddMouseSourceEvent(ToImGuiMouseSource(event.source));
		switch (event.type)
		{
		case Type::Begin:
			io.AddMousePosEvent(event.x, event.y);
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
			break;
		case Type::Update:
			io.AddMousePosEvent(event.x, event.y);
			break;
		case Type::End:
			io.AddMousePosEvent(event.x, event.y);
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
			// 触摸没有悬停，抬起后移出窗口；笔的悬停由兼容鼠标继续提供。
			if (event.source == Inkeys::UI::Setting::PointerInput::Source::Touch) io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
			break;
		case Type::Cancel:
			// 先移出再松开：ImGui 不会把被取消的接触判为点击。
			io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
			break;
		}
	}

	struct SettingPanningApi
	{
		BOOL(WINAPI* begin)(HWND) = nullptr;
		BOOL(WINAPI* update)(HWND, LONG, LONG, BOOL) = nullptr;
		BOOL(WINAPI* end)(HWND, BOOL) = nullptr;
	};

	// 文件资源管理器同款越界反馈（Win7 起由 uxtheme 提供）；按系统目录完整路径加载，缺失则只在边界硬停。
	const SettingPanningApi& QuerySettingPanningApi() noexcept
	{
		static const SettingPanningApi api = []() noexcept
		{
			SettingPanningApi result;
			HMODULE module = GetModuleHandleW(L"uxtheme.dll");
			if (!module)
			{
				wchar_t path[MAX_PATH]{};
				const UINT length = GetSystemDirectoryW(path, MAX_PATH);
				if (length > 0 && length < MAX_PATH - 13 && wcscat_s(path, L"\\uxtheme.dll") == 0) module = LoadLibraryW(path);
			}
			if (!module) return result;
			result.begin = reinterpret_cast<decltype(result.begin)>(GetProcAddress(module, "BeginPanningFeedback"));
			result.update = reinterpret_cast<decltype(result.update)>(GetProcAddress(module, "UpdatePanningFeedback"));
			result.end = reinterpret_cast<decltype(result.end)>(GetProcAddress(module, "EndPanningFeedback"));
			if (!result.begin || !result.update || !result.end) result = {};
			return result;
		}();
		return api;
	}

	// 渲染线程：只保留最新拖动越界状态，回弹事件单独保留一次，避免被后续状态合并掉。
	void PublishSettingPanningFeedback(const Inkeys::UI::Setting::Scroll::PanningFeedback& feedback)
	{
		{
			lock_guard lock(settingPanningMutex);
			settingPanningMailbox.active = feedback.active;
			settingPanningMailbox.offsetY = feedback.offsetY;
			if (feedback.bounce) { settingPanningMailbox.bounce = true; settingPanningMailbox.bounceY = feedback.bounceY; }
		}
		if (setting_window) (void)PostMessageW(setting_window, SettingPanningFeedbackMessage, 0, 0);
	}

	// 进入反馈前记录原位；回位动画尚未结束时再次进入，沿用同一原位。
	bool BeginSettingPanning(HWND hwnd, const SettingPanningApi& api)
	{
		if (settingPanningFeedbackActive) return true;
		if (!settingPanningRestoring)
		{
			RECT rect{};
			if (!GetWindowRect(hwnd, &rect)) return false;
			settingPanningOrigin = { rect.left, rect.top };
		}
		settingPanningFeedbackActive = api.begin(hwnd) != FALSE;
		if (!settingPanningFeedbackActive) settingPanningBeginFailed.store(true, memory_order_release);
		return settingPanningFeedbackActive;
	}

	void EndSettingPanning(HWND hwnd, const SettingPanningApi& api, bool animateBack)
	{
		if (!settingPanningFeedbackActive) return;
		// 动画回位期间仍记录原位；直接回位或调用失败时同步结束。回位动画最长按 1 秒兜底，
		// 避免没收到精确回到原位的 WM_MOVE 时，之后的程序化移动仍被记成旧原位。
		settingPanningRestoring = animateBack;
		settingPanningRestoreDeadline = GetTickCount64() + 1000;
		if (!api.end(hwnd, animateBack ? TRUE : FALSE)) settingPanningRestoring = false;
		settingPanningFeedbackActive = false;
	}

	// 设置窗口线程：panning feedback 会移动 HWND，只能在所属线程调用。
	void ApplySettingPanningFeedback(HWND hwnd)
	{
		SettingPanningMailbox request;
		{
			lock_guard lock(settingPanningMutex);
			request = settingPanningMailbox;
			settingPanningMailbox.bounce = false;
			settingPanningMailbox.bounceY = 0;
		}
		const auto& api = QuerySettingPanningApi();
		if (!api.begin || !Inkeys::UI::Setting::IsVisible() || IsIconic(hwnd)) return;
		if (request.bounce && BeginSettingPanning(hwnd, api))
		{
			// 惯性撞边界：一次位移后由系统动画回位。
			const bool updated = api.update(hwnd, 0, std::clamp<LONG>(request.bounceY, -SettingPanningMaxOffset, SettingPanningMaxOffset), TRUE) != FALSE;
			EndSettingPanning(hwnd, api, updated);
			if (!updated) settingPanningBeginFailed.store(true, memory_order_release);
		}
		if (request.active)
		{
			if (BeginSettingPanning(hwnd, api)
				&& !api.update(hwnd, 0, std::clamp<LONG>(request.offsetY, -SettingPanningMaxOffset, SettingPanningMaxOffset), FALSE))
			{
				EndSettingPanning(hwnd, api, false);
				settingPanningBeginFailed.store(true, memory_order_release);
			}
		}
		else EndSettingPanning(hwnd, api, true);
	}

	// 隐藏、销毁、取消模式、DPI 变化：立即回到原位，不播放回弹。
	void StopSettingPanningFeedback(HWND hwnd)
	{
		{
			lock_guard lock(settingPanningMutex);
			settingPanningMailbox = {};
		}
		if (const auto& api = QuerySettingPanningApi(); api.end) EndSettingPanning(hwnd, api, false);
		settingPanningRestoring = false;
	}

	// 渲染线程、ImGui 锁内，紧跟 ImGui_ImplWin32_NewFrame：覆盖 backend 用系统光标补的位置。
	void ApplySettingPointerOverride()
	{
		Inkeys::UI::Setting::PointerInput::PointerOverride pointer;
		if (!Inkeys::UI::Setting::PointerInput::ReadPointerOverride(pointer)) return;
		ImGuiIO& io = ImGui::GetIO();
		io.AddMouseSourceEvent(ToImGuiMouseSource(pointer.source));
		io.AddMousePosEvent(pointer.x, pointer.y);
	}

	std::uint64_t PalmTestContactKey(const Inkeys::Drawing::Draw3::ContactMeasurementSample& sample) noexcept
	{
		return (sample.generation * 0x9E3779B185EBCA87ull)
			^ (static_cast<std::uint64_t>(sample.tabletContextId) << 32)
			^ sample.contactId;
	}

	// 窗口线程独占测量会话。渲染线程只提交可见区域并读取上一批反馈。
	constexpr UINT PalmTestFrameMessage = WM_APP + 0x534;
	struct PalmTestExchange
	{
		std::mutex mutex;
		RECT region{};
		bool requested = false, posted = false, scrolling = false;
		RECT actualBounds{};
		HWND target = nullptr;
		Design::PalmEraserTestFeedback feedback;
	} palmExchange;

	// 只在 Setting 渲染线程使用。Win7 使用传统 HWND blt 交换链，不依赖分层子窗或 Flip。
	struct PalmPresentation
	{
		Microsoft::WRL::ComPtr<IDXGISwapChain> chain;
		Microsoft::WRL::ComPtr<ID3D11RenderTargetView> view;
		HWND target = nullptr;
		UINT width = 0, height = 0;

		HRESULT Prepare(ID3D11Device* device, HWND child, UINT w, UINT h)
		{
			if (target != child) *this = {};
			HRESULT hr;
			if (!chain)
			{
				Microsoft::WRL::ComPtr<IDXGIDevice> dxgi;
				Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
				Microsoft::WRL::ComPtr<IDXGIFactory> factory;
				if (FAILED(hr = device->QueryInterface(IID_PPV_ARGS(&dxgi)))
					|| FAILED(hr = dxgi->GetAdapter(&adapter))
					|| FAILED(hr = adapter->GetParent(IID_PPV_ARGS(&factory)))) return hr;
				DXGI_SWAP_CHAIN_DESC desc{};
				desc.BufferDesc.Width = w;
				desc.BufferDesc.Height = h;
				desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
				desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
				desc.BufferCount = desc.SampleDesc.Count = 1;
				desc.OutputWindow = child;
				desc.Windowed = TRUE;
				desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
				if (FAILED(hr = factory->CreateSwapChain(device, &desc, &chain))) return hr;
				target = child;
			}
			else if (width != w || height != h)
			{
				view.Reset();
				if (FAILED(hr = chain->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0))) return hr;
			}
			width = w;
			height = h;
			if (view) return S_OK;
			Microsoft::WRL::ComPtr<ID3D11Texture2D> buffer;
			if (FAILED(hr = chain->GetBuffer(0, IID_PPV_ARGS(&buffer)))) return hr;
			return device->CreateRenderTargetView(buffer.Get(), nullptr, &view);
		}

		HRESULT Draw(ID3D11DeviceContext* context, ImDrawList* list, RECT bounds, ImU32 background)
		{
			// 父窗坐标的顶点和裁剪矩形共享同一个偏移，只截取实际可见的客户区。
			ImDrawData data;
			data.Valid = true;
			data.DisplayPos = { static_cast<float>(bounds.left), static_cast<float>(bounds.top) };
			data.DisplaySize = { static_cast<float>(width), static_cast<float>(height) };
			data.FramebufferScale = { 1, 1 };
			data.Textures = ImGui::GetDrawData()->Textures;
			data.AddDrawList(list);
			const auto color = ImGui::ColorConvertU32ToFloat4(background);
			const float clear[] = { color.x, color.y, color.z, 1.0F };
			context->OMSetRenderTargets(1, view.GetAddressOf(), nullptr);
			context->ClearRenderTargetView(view.Get(), clear);
			if (data.TotalVtxCount) ImGui_ImplDX11_RenderDrawData(&data);
			context->OMSetRenderTargets(0, nullptr, nullptr);
			return ImGui_ImplDX11_GetLastResult();
		}
	} palmPresentation;

	void ResetPalmTestState() noexcept
	{
		if (settingPalmTest.session)
		{
			settingPalmTest.session->Cancel();
			const auto report = settingPalmTest.session->Stop();
			// 鼠标生产者未证明停产时保留附着对象，避免析构/重启绕过 Stop 的安全边界。
			if (!report.complete)
			{
				settingPalmTest.stopPending = true;
			}
			else
			{
				settingPalmTest.session.reset();
				settingPalmTest.stopPending = false;
			}
		}
		settingPalmTest.contacts.clear();
		settingPalmTest.region = {};
		settingPalmTest.groupHadContact = false;
		settingPalmTest.finalVisible = false;
		settingPalmTest.finalTouch = false;
		settingPalmTest.finalAreaPixels = 0.0F;
		settingPalmTest.measured = false;
	}

	std::int64_t PalmTestQpcNow() noexcept
	{
		LARGE_INTEGER value{};
		return QueryPerformanceCounter(&value) ? value.QuadPart : 0;
	}

	std::int64_t PalmTestQpcFrequency() noexcept
	{
		static const std::int64_t frequency = []() noexcept
		{
			LARGE_INTEGER value{};
			return QueryPerformanceFrequency(&value) ? value.QuadPart : 0;
		}();
		return frequency;
	}

	Design::PalmEraserTestInputKind PalmTestInputKind(
		Inkeys::Drawing::Draw3::InputDeviceType type) noexcept
	{
		using Type = Inkeys::Drawing::Draw3::InputDeviceType;
		switch (type)
		{
		case Type::MouseLeft: return Design::PalmEraserTestInputKind::MouseLeft;
		case Type::MouseRight: return Design::PalmEraserTestInputKind::MouseRight;
		case Type::Touch: return Design::PalmEraserTestInputKind::Touch;
		case Type::Pen: return Design::PalmEraserTestInputKind::PenTip;
		default: return Design::PalmEraserTestInputKind::Unknown;
		}
	}

	void EnsurePalmTestSession()
	{
		if (!settingPalmTest.child) return;
		if (settingPalmTest.stopPending)
		{
			if (!settingPalmTest.session) settingPalmTest.stopPending = false;
			else
			{
				settingPalmTest.session->Cancel();
				if (!settingPalmTest.session->Stop().complete) return;
				settingPalmTest.session.reset();
				settingPalmTest.stopPending = false;
			}
		}
		if (!settingPalmTest.session)
			settingPalmTest.session = std::make_unique<
				Inkeys::Drawing::Draw3::ContactMeasurementSession>();
		if (!settingPalmTest.session->Active())
		{
			Inkeys::Drawing::Draw3::ContactMeasurementOptions options;
			options.includeMouse = true;
			RECT client{};
			GetClientRect(settingPalmTest.child, &client);
			options.region = client;
			const auto runtime = Inkeys::Drawing::Draw3::ProductHost().RuntimeSnapshot();
			options.preference = runtime.inputPreference;
			options.largeScreen = runtime.largeScreenForcedRts;
			if (!settingPalmTest.session->Start(settingPalmTest.child, options))
			{
				// Start 失败时会话可能仍保留窗口附着；统一转入 Stop 重试，不能直接析构。
				settingPalmTest.stopPending = true;
				return;
			}
		}
	}

	void PumpPalmTest(const Inkeys::Drawing::Draw3::PalmEraser::Settings& preferences,
		const Inkeys::Drawing::Draw3::SpeedEraser::DisplayScale& display,
		Design::PalmEraserTestFeedback& feedback)
	{
		feedback = {};
		feedback.measured = settingPalmTest.measured;
		if (!settingPalmTest.session || !settingPalmTest.session->Active())
		{
			feedback.finalVisible = settingPalmTest.finalVisible;
			feedback.finalAreaPixels = settingPalmTest.finalAreaPixels;
			feedback.finalTouch = settingPalmTest.finalTouch;
			return;
		}

		std::vector<Inkeys::Drawing::Draw3::ContactMeasurementSample> samples;
		settingPalmTest.session->Drain(samples);
		const auto scale = Inkeys::Drawing::Draw3::PalmEraser::ResolvePreviewScale(display);
		const std::int64_t now = PalmTestQpcNow();
		const std::int64_t frequency = PalmTestQpcFrequency();
		for (const auto& sample : samples)
		{
			const std::uint64_t key = PalmTestContactKey(sample);
			if (sample.phase == Inkeys::Drawing::Draw3::ContactPhase::Down)
			{
				if (settingPalmTest.contacts.empty())
				{
					settingPalmTest.finalVisible = false;
					settingPalmTest.finalTouch = false;
					settingPalmTest.finalAreaPixels = 0.0F;
					settingPalmTest.measured = false;
				}
				SettingPalmTestContact contact;
				using namespace Inkeys::Drawing::Draw3;
				// 设置页允许在开启功能前校准面积，真实画板仍按工具开关判定。
				contact.isTouch = sample.deviceType == InputDeviceType::Touch
					&& (sample.sourceKind == SpeedEraser::SourceKind::Touch || sample.sourceKind == SpeedEraser::SourceKind::Unknown);
				auto measurement = preferences;
				measurement.enabled = true;
				measurement.tools[static_cast<size_t>(PalmEraser::ToolCategory::Pen)] = true;
				contact.palm.Begin(measurement, scale, PalmEraser::ToolCategory::Pen,
					sample.qpc > 0 ? sample.qpc : now, frequency);
				settingPalmTest.contacts[key] = contact;
				settingPalmTest.groupHadContact = true;
			}
			auto found = settingPalmTest.contacts.find(key);
			if (found == settingPalmTest.contacts.end()) continue;
			found->second.latest = sample;
			// 同一条生产路径校验单位、比例与截止时间，红框取窗口内有效最大面积。
			found->second.palm.Observe({ sample.rawContactSize.width, sample.rawContactSize.height,
				sample.contactSize.width, sample.contactSize.height, sample.contactAreaUnits },
				sample.qpc > 0 ? sample.qpc : now);

			if (sample.phase == Inkeys::Drawing::Draw3::ContactPhase::Up
				|| sample.phase == Inkeys::Drawing::Draw3::ContactPhase::Cancelled)
			{
				if (sample.phase == Inkeys::Drawing::Draw3::ContactPhase::Up)
					found->second.palm.Advance(sample.qpc > 0 ? sample.qpc : now);
				const bool touch = found->second.isTouch;
				// 多指只在最后一个接触结束时结算；面积也必须跟随该最后手势，
				// 不能沿用较早抬起手指的更大面积。
				settingPalmTest.finalAreaPixels =
					static_cast<float>(found->second.palm.maximumAreaPx);
				settingPalmTest.finalTouch = touch;
				found->second.palm.End();
				settingPalmTest.contacts.erase(found);
				if (settingPalmTest.contacts.empty() && settingPalmTest.groupHadContact)
				{
					if (sample.phase == Inkeys::Drawing::Draw3::ContactPhase::Cancelled)
					{
						settingPalmTest.groupHadContact = false;
						settingPalmTest.finalVisible = false;
						settingPalmTest.measured = false;
						continue;
					}
					settingPalmTest.finalVisible = settingPalmTest.finalAreaPixels > 0.0F;
					settingPalmTest.measured = true;
					settingPalmTest.groupHadContact = false;
				}
			}
		}

		for (auto& [key, contact] : settingPalmTest.contacts)
		{
			contact.palm.Advance(now);
			Design::PalmEraserTestContact view;
			view.input = contact.latest.isInvertedCursor && contact.latest.deviceType == Inkeys::Drawing::Draw3::InputDeviceType::Pen
				? Design::PalmEraserTestInputKind::PenTail : PalmTestInputKind(contact.latest.deviceType);
			// 测量样本以子窗口为原点，ImGui 仍在父窗口客户区绘制。
			view.centerX = contact.latest.position.x + static_cast<float>(settingPalmTest.region.left);
			view.centerY = contact.latest.position.y + static_cast<float>(settingPalmTest.region.top);
			if (contact.latest.ContactSizeValid())
			{
				view.width = contact.latest.contactSize.width;
				view.height = contact.latest.contactSize.height;
				view.areaPixels = view.width * view.height;
				view.hasArea = true;
				if (display.physicalAvailable && display.cmPerPixelX > 0.0F && display.cmPerPixelY > 0.0F)
				{
					view.widthCm = view.width * display.cmPerPixelX;
					view.heightCm = view.height * display.cmPerPixelY;
					view.areaCm2 = view.widthCm * view.heightCm;
					view.hasPhysicalArea = true;
				}
			}
			feedback.contacts.push_back(view);
		}
		feedback.measured = settingPalmTest.measured;
		feedback.finalAreaPixels = settingPalmTest.finalAreaPixels;
		feedback.finalVisible = settingPalmTest.finalVisible;
		feedback.finalTouch = settingPalmTest.finalTouch;
	}
}

namespace
{
	LRESULT CALLBACK PalmTestChildProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
	{
		// 子窗由共享渲染线程的独立交换链呈现，避免 GDI 擦除已提交的帧。
		switch (message)
		{
		case WM_NCHITTEST: return HTCLIENT;
		case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
		case WM_ERASEBKGND: return 1;
		case WM_PAINT:
			ValidateRect(hwnd, nullptr);
			return 0;
		case WM_GESTURE:
			CloseGestureInfoHandle(reinterpret_cast<HGESTUREINFO>(lParam));
			return 0;
		case WM_CONTEXTMENU:
		case WM_POINTERWHEEL:
		case WM_POINTERHWHEEL:
			return 0;
		case WM_DESTROY:
			ResetPalmTestState();
			return 0;
		case WM_NCDESTROY:
			if (settingPalmTest.child == hwnd) settingPalmTest.child = nullptr;
			return DefWindowProcW(hwnd, message, wParam, lParam);
		}
		LRESULT result = 0;
		if (settingPalmTest.session && settingPalmTest.session->HandleMessage(hwnd, message, wParam, lParam, result))
			return result;
		// PT_MOUSE 及兼容模式依赖系统默认鼠标提升，提升后的按键仍投递给子窗。
		return DefWindowProcW(hwnd, message, wParam, lParam);
	}

	void ClosePalmTestChild()
	{
		ResetPalmTestState();
		if (!settingPalmTest.child) return;
		if (settingPalmTest.stopPending)
		{
			ShowWindow(settingPalmTest.child, SW_HIDE);
			return;
		}
		DestroyWindow(settingPalmTest.child);
	}

	bool PositionPalmTestChild(HWND parent, RECT region)
	{
		auto& test = settingPalmTest;
		RECT client{};
		if (!GetClientRect(parent, &client) || !IntersectRect(&region, &client, &region))
		{
			// 滚出或弹窗遮挡时释放原生输入，只保留已经结束的测量结果。
			if (test.child)
			{
				const bool measured = test.measured;
				const auto area = test.finalAreaPixels;
				const bool visible = test.finalVisible, touch = test.finalTouch;
				ClosePalmTestChild();
				test.measured = measured;
				test.finalAreaPixels = area;
				test.finalVisible = visible;
				test.finalTouch = touch;
			}
			return false;
		}
		if (!test.child)
		{
			static constexpr wchar_t name[] = L"Inkeys.Setting.PalmTest";
			const auto instance = GetModuleHandleW(nullptr);
			WNDCLASSW wc{};
			wc.lpfnWndProc = PalmTestChildProc;
			wc.hInstance = instance;
			wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
			wc.lpszClassName = name;
			if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
			test.child = CreateWindowExW(WS_EX_NOPARENTNOTIFY | WS_EX_NOACTIVATE, name, L"",
				WS_CHILD, 0, 0, 0, 0, parent, nullptr, instance, nullptr);
			if (!test.child) return false;
			// 禁止系统将子窗内的滑动转换成父页面的平移手势。
			GESTURECONFIG gestures{ 0, 0, GC_ALLGESTURES };
			SetGestureConfig(test.child, 0, 1, &gestures, sizeof(gestures));
		}
		if (!EqualRect(&test.region, &region) || !(GetWindowLongPtrW(test.child, GWL_STYLE) & WS_VISIBLE))
		{
			if (!SetWindowPos(test.child, HWND_TOP, region.left, region.top,
				region.right - region.left, region.bottom - region.top,
				SWP_SHOWWINDOW | SWP_NOACTIVATE | SWP_NOCOPYBITS)) return false;
			test.region = region;
		}
		return true;
	}

	void SubmitPalmTestFrame(const Inkeys::UI::Setting::LayoutRect* bounds, bool scrolling = false)
	{
		std::lock_guard lock(palmExchange.mutex);
		if (!bounds && !palmExchange.requested) return;
		palmExchange.requested = bounds != nullptr;
		palmExchange.scrolling = scrolling;
		palmExchange.region = bounds ? RECT{ static_cast<LONG>(std::ceil(bounds->left)),
			static_cast<LONG>(std::ceil(bounds->top)), static_cast<LONG>(std::floor(bounds->right)),
			static_cast<LONG>(std::floor(bounds->bottom)) } : RECT{};
		if (!bounds)
		{
			palmExchange.feedback = {};
			palmExchange.actualBounds = {};
			palmExchange.target = nullptr;
		}
		if (!palmExchange.posted)
			palmExchange.posted = PostMessageW(setting_window, PalmTestFrameMessage, 0, 0) != FALSE;
	}

	void ProcessPalmTestFrame(HWND hwnd)
	{
		RECT region{};
		bool requested, scrolling;
		{
			std::lock_guard lock(palmExchange.mutex);
			palmExchange.posted = false;
			requested = palmExchange.requested;
			scrolling = palmExchange.scrolling;
			region = palmExchange.region;
		}
		if (!requested || !IsWindowVisible(hwnd) || (GetFocus() != hwnd && (!settingPalmTest.child || GetFocus() != settingPalmTest.child)))
		{
			ClosePalmTestChild();
			return;
		}
		// 滚动期间父窗已有同一份 ImGui 绘制列表，暂时隐藏原生窗口，避免异步定位拖影。
		if (scrolling && !IsRectEmpty(&region))
		{
			auto& test = settingPalmTest;
			if (test.child && IsWindowVisible(test.child))
			{
				if (test.session)
				{
					test.session->SetRegion(RECT{});
					test.session->Cancel();
				}
				test.contacts.clear();
				test.groupHadContact = false;
				ShowWindow(test.child, SW_HIDE);
			}
		}
		else if (PositionPalmTestChild(hwnd, region))
		{
			EnsurePalmTestSession();
			RECT client{};
			if (settingPalmTest.session && GetClientRect(settingPalmTest.child, &client))
				settingPalmTest.session->SetRegion(client);
		}
		Design::PalmEraserTestFeedback feedback;
		PumpPalmTest(PalmEraserPreferencesSnapshot(),
			Inkeys::Drawing::Draw3::ProductHost().EraserDisplayScaleSnapshot(), feedback);
		// 从系统回读实际窗口边界，调试框可反映定位失败或异步布局延迟。
		RECT actual{};
		if (settingPalmTest.child && IsWindowVisible(settingPalmTest.child) && GetWindowRect(settingPalmTest.child, &actual))
			MapWindowPoints(nullptr, hwnd, reinterpret_cast<POINT*>(&actual), 2);
		std::lock_guard lock(palmExchange.mutex);
		if (palmExchange.requested)
		{
			palmExchange.feedback = std::move(feedback);
			palmExchange.actualBounds = actual;
			palmExchange.target = IsRectEmpty(&actual) ? nullptr : settingPalmTest.child;
		}
	}

}

// Win32 消息处理器
// 您可以阅读 io.WantCaptureMouse、io.WantCaptureKeyboard 标志，以了解 dear imgui 是否想使用您的输入。
// - 当 io.WantCaptureMouse 为 true 时，请勿将鼠标输入数据发送到主应用程序，或者清除/覆盖鼠标数据的副本。
// - 当 io.WantCaptureKeyboard 为 true 时，请勿将键盘输入数据发送到主应用程序，或者清除/覆盖键盘数据的副本。
// 通常，您可以始终将所有输入传递给 dear imgui，并根据这两个标志在应用程序中隐藏它们。
LRESULT WINAPI ImGuiWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	if (msg == PalmTestFrameMessage)
	{
		ProcessPalmTestFrame(hWnd);
		return 0;
	}
	if (msg == WM_KILLFOCUS || msg == WM_DESTROY || msg == WM_CANCELMODE || msg == WM_DPICHANGED
		|| msg == WM_NCDESTROY || (msg == WM_SHOWWINDOW && !wParam))
	{
		SubmitPalmTestFrame(nullptr);
		ClosePalmTestChild();
	}
	// 隐藏、销毁、取消模式与 DPI 变化先结束活动的触摸/笔接触（不产生点击），原有处理照常进行。
	if (msg == WM_CANCELMODE || msg == WM_DPICHANGED || msg == WM_NCDESTROY || (msg == WM_SHOWWINDOW && !wParam))
	{
		Inkeys::UI::Setting::PointerInput::CancelContact(ApplySettingPointerEvent);
		StopSettingPanningFeedback(hWnd);
	}
	// 与主栏同一框架：接触阶段 Pointer（Win7 为 WM_TOUCH）由设置本地路由消费并导入 ImGui；
	// 返回 0 使系统不再为该接触派生兼容鼠标与长按右键。
	if (Inkeys::UI::Setting::PointerInput::HandleWindowMessage(hWnd, msg, wParam, lParam, ApplySettingPointerEvent))
		return 0;
	// 创建、客户区、最大化及命中使用同一 frame 合同，保留系统 move/size loop。
	switch (msg)
	{
	case WM_CREATE:
		ConfigureNativeTouchFeedback(hWnd);
		Inkeys::UI::Setting::PointerInput::ConfigureWindow(hWnd);
		break;
	case WM_TABLET_QUERYSYSTEMGESTURESTATUS:
		// 与主栏观感一致：触摸长按不再转为右键，并关闭笔点击/笔桶键反馈与 flick。
		return TABLET_DISABLE_PRESSANDHOLD | TABLET_DISABLE_PENTAPFEEDBACK
			| TABLET_DISABLE_PENBARRELFEEDBACK | TABLET_DISABLE_FLICKS;
	case Inkeys::Window::MessageDispatch::SettingCancelModalMessage:
	{
		if (lParam != 0 || !Inkeys::Window::IsSettingModalWakeCurrent(hWnd, static_cast<std::uintptr_t>(wParam)))
			return 0;
		GUITHREADINFO information{ sizeof(information) };
		if (GetGUIThreadInfo(GetCurrentThreadId(), &information)
			&& (((information.flags & GUI_INMOVESIZE) && information.hwndMoveSize == hWnd)
				|| ((information.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE)) && information.hwndMenuOwner == hWnd)))
			// 只取消本代 Setting 的移动/系统菜单循环，不取消别的 HWND，也不重入命令队列。
			return ImGuiWndProc(hWnd, WM_CANCELMODE, 0, 0);
		return 0;
	}
	case SettingPanningFeedbackMessage:
		ApplySettingPanningFeedback(hWnd);
		return 0;
	case SettingFrameThemeMessage:
		if (!settingSessionShouldStop.load(memory_order_acquire))
			ApplySettingFrameTheme(hWnd, wParam != FALSE, static_cast<COLORREF>(lParam));
		return 0;
	case WM_NCCALCSIZE:
	{
		if (!lParam) return 0;
		RECT& proposed = wParam
			? reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam)->rgrc[0]
			: *reinterpret_cast<RECT*>(lParam);
		// 恢复态顶部仅保留 DWM 描边，accent 平台左/右/下为 0；最大化仍完整内缩系统 frame，与 USER32 工作区一致。
		const auto client = Inkeys::UI::Setting::InsetWindowFrameRect(
			FrameRect(proposed), QuerySettingFrameInsets(hWnd, IsZoomed(hWnd) != FALSE));
		proposed = { client.left, client.top, client.right, client.bottom };
		return 0;
	}
	case WM_NCPAINT:
		return ::DefWindowProcW(hWnd, msg, wParam, lParam);
	case WM_NCHITTEST:
	{
		RECT outer{}, client{};
		POINT clientOrigin{};
		if (!GetWindowRect(hWnd, &outer) || !GetClientRect(hWnd, &client)
			|| !ClientToScreen(hWnd, &clientOrigin))
			return ::DefWindowProcW(hWnd, msg, wParam, lParam);
		OffsetRect(&client, clientOrigin.x, clientOrigin.y);
		const LRESULT clientHit = HitTestSettingClientTitleBar(hWnd, lParam);
		const SIZE sizing = Inkeys::Window::QuerySettingFrameThickness(QuerySettingDpi(hWnd));
		// 外部边框创建、区域设置或显示失败时，恢复完整的窗口内四边/四角缩放热区。
		const bool usesOutsideResize = Inkeys::Window::UsesSettingOutsideResize();
		const bool outsideResize = usesOutsideResize && settingResizeBorder
			&& IsWindowVisible(settingResizeBorder) && !settingResizeBorderGeometry.Empty();
		const bool insideResize = !outsideResize;
		const auto hitClient = insideResize && usesOutsideResize
			? Inkeys::UI::Setting::InsetWindowFrameRect(FrameRect(outer),
				{ static_cast<int>(sizing.cx), static_cast<int>(sizing.cy),
					static_cast<int>(sizing.cx), static_cast<int>(sizing.cy) })
			: FrameRect(client);
		const auto actualClient = FrameRect(client);
		// 只保护实际标题栏控件，正文的 HTCLIENT 不能屏蔽回退后的侧边/底边缩放。
		const bool protectTitleControl = clientHit != HTCAPTION
			&& GET_Y_LPARAM(lParam) < client.top + Inkeys::UI::Setting::TitleBarHeightDip * settingGlobalScale;
		using Inkeys::UI::Setting::WindowFrameHit;
		switch (Inkeys::UI::Setting::HitTestWindowFrame(FrameRect(outer), hitClient,
			GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), IsZoomed(hWnd) != FALSE,
			insideResize ? static_cast<int>(sizing.cy) : 0, protectTitleControl, insideResize, &actualClient))
		{
		case WindowFrameHit::TopLeft: return HTTOPLEFT;
		case WindowFrameHit::TopRight: return HTTOPRIGHT;
		case WindowFrameHit::BottomLeft: return HTBOTTOMLEFT;
		case WindowFrameHit::BottomRight: return HTBOTTOMRIGHT;
		case WindowFrameHit::Left: return HTLEFT;
		case WindowFrameHit::Right: return HTRIGHT;
		case WindowFrameHit::Top: return HTTOP;
		case WindowFrameHit::Bottom: return HTBOTTOM;
		case WindowFrameHit::Outside: return HTNOWHERE;
		default: return clientHit;
		}
	}

	case WM_SYSKEYDOWN:
		if (wParam == VK_SPACE && Inkeys::Window::UsesLegacySettingFrame())
		{
			ShowLegacySettingSystemMenu(hWnd);
			return 0;
		}
		break;
	case WM_INITMENU:
		if (Inkeys::Window::UsesLegacySettingFrame()
			&& reinterpret_cast<HMENU>(wParam) == GetSystemMenu(hWnd, FALSE))
		{
			UpdateLegacySettingSystemMenu(hWnd, reinterpret_cast<HMENU>(wParam));
			return 0;
		}
		break;
	case WM_NCLBUTTONDOWN:
	{
		const LRESULT hit = static_cast<LRESULT>(wParam);
		if (hit == HTSYSMENU && Inkeys::Window::UsesLegacySettingFrame())
		{
			ShowLegacySettingSystemMenu(hWnd);
			return 0;
		}
		const auto operation =
			Inkeys::UI::Setting::InteractiveOperationFromHitTest(hit);
		if (operation != Inkeys::UI::Setting::InteractiveWindowOperation::None)
			SetSettingInteractiveOperation(hWnd, operation);
		if (IsSettingCaptionHit(hit))
		{
			settingCaptionPressedHit.store(hit, memory_order_release);
			Inkeys::UI::RenderPipeline::Request(
				Inkeys::UI::RenderPipeline::Client::Settings);
			return 0;
		}
		const LRESULT result = ::DefWindowProcW(hWnd, msg, wParam, lParam);
		if (operation != Inkeys::UI::Setting::InteractiveWindowOperation::None
			&& settingInteractiveOperation.load(memory_order_acquire) == operation)
		{
			SetSettingInteractiveOperation(hWnd,
				Inkeys::UI::Setting::InteractiveWindowOperation::None);
			Inkeys::UI::RenderPipeline::Request(
				Inkeys::UI::RenderPipeline::Client::Settings);
		}
		return result;
	}
	case WM_NCLBUTTONUP:
	{
		const LRESULT pressed = settingCaptionPressedHit.exchange(
			HTNOWHERE, memory_order_acq_rel);
		const LRESULT released = HitTestSettingClientTitleBar(hWnd, lParam);
		if (IsSettingCaptionHit(pressed))
		{
			if (released == pressed) InvokeSettingCaptionCommand(hWnd, pressed);
			Inkeys::UI::RenderPipeline::Request(
				Inkeys::UI::RenderPipeline::Client::Settings);
			return 0;
		}
		return ::DefWindowProcW(hWnd, msg, wParam, lParam);
	}
	case WM_NCLBUTTONDBLCLK:
		if (wParam == HTSYSMENU && Inkeys::Window::UsesLegacySettingFrame())
		{
			(void)PostMessageW(hWnd, WM_SYSCOMMAND, SC_CLOSE, 0);
			return 0;
		}
		return ::DefWindowProcW(hWnd, msg, wParam, lParam);
	case WM_NCRBUTTONDOWN:
		return ::DefWindowProcW(hWnd, msg, wParam, lParam);
	case WM_NCRBUTTONUP:
		if ((wParam == HTCAPTION || wParam == HTSYSMENU) && Inkeys::Window::UsesLegacySettingFrame())
		{
			const POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
			ShowLegacySettingSystemMenu(hWnd, &point);
			return 0;
		}
		return ::DefWindowProcW(hWnd, msg, wParam, lParam);
	case WM_NCMOUSEMOVE:
		// 拖窗时不持续唤醒 D3D11；仅 caption button hover 需要刷新。
		if (IsSettingCaptionHit(static_cast<LRESULT>(wParam)))
			Inkeys::UI::RenderPipeline::Request(
				Inkeys::UI::RenderPipeline::Client::Settings);
		return ::DefWindowProcW(hWnd, msg, wParam, lParam);
	case WM_NCMOUSELEAVE:
		settingCaptionPressedHit.store(HTNOWHERE, memory_order_release);
		Inkeys::UI::RenderPipeline::Request(
			Inkeys::UI::RenderPipeline::Client::Settings);
		return ::DefWindowProcW(hWnd, msg, wParam, lParam);
	case WM_SHOWWINDOW:
		if (!wParam)
		{
			HideSettingResizeBorder();
			// Hide 的外部意图可能已清空 operation，这里统一复位交互状态。
			SetSettingInteractiveOperation(hWnd,
				Inkeys::UI::Setting::InteractiveWindowOperation::None);
			{
				lock_guard stateLock(settingStateMutex);
				// FIFO 的原生 Hide 可晚于 Show；清旧输入但保留最新显隐意图。
				settingSessionState.InvalidateSession();
			}
			Inkeys::UI::RenderPipeline::Request(Inkeys::UI::RenderPipeline::Client::Settings);
			return 0;
		}
		break;
	case WM_NCDESTROY:
		settingNativeBackdrop.Invalidate();
		(void)RemovePropW(hWnd, SettingClientDpiProperty);
		return ::DefWindowProcW(hWnd, msg, wParam, lParam);
	case WM_CAPTURECHANGED:
		// ReleaseCapture 同步重入此消息时不能等待渲染线程的 ImGui 锁。
		settingCaptionPressedHit.store(HTNOWHERE, memory_order_release);
		return 0;
	case WM_CANCELMODE:
		settingCaptionPressedHit.store(HTNOWHERE, memory_order_release);
		SetSettingInteractiveOperation(hWnd,
			Inkeys::UI::Setting::InteractiveWindowOperation::None);
		Inkeys::UI::RenderPipeline::Request(Inkeys::UI::RenderPipeline::Client::Settings);
		break;
	case WM_NCACTIVATE:
		settingWindowActive.store(wParam != FALSE, memory_order_release);
		Inkeys::UI::RenderPipeline::Request(
			Inkeys::UI::RenderPipeline::Client::Settings);
		return ::DefWindowProcW(hWnd, msg, wParam, lParam);
	case WM_SYSCOMMAND:
	{
		if ((wParam & 0xFFF0) == SC_KEYMENU && lParam == VK_SPACE
			&& Inkeys::Window::UsesLegacySettingFrame())
		{
			ShowLegacySettingSystemMenu(hWnd);
			return 0;
		}
		const auto operation =
			Inkeys::UI::Setting::InteractiveOperationFromSystemCommand(wParam);
		if (operation != Inkeys::UI::Setting::InteractiveWindowOperation::None)
			SetSettingInteractiveOperation(hWnd, operation);
		if ((wParam & 0xFFF0) == SC_CLOSE)
		{
			Inkeys::UI::Setting::Hide();
			return 0;
		}
		const LRESULT result = ::DefWindowProcW(hWnd, msg, wParam, lParam);
		if (operation != Inkeys::UI::Setting::InteractiveWindowOperation::None
			&& settingInteractiveOperation.load(memory_order_acquire) == operation)
		{
			SetSettingInteractiveOperation(hWnd,
				Inkeys::UI::Setting::InteractiveWindowOperation::None);
			Inkeys::UI::RenderPipeline::Request(
				Inkeys::UI::RenderPipeline::Client::Settings);
		}
		return result;
	}
	default:
		break;
	}

	if (Inkeys::UI::Setting::IsSettingImGuiInputMessage(msg, wParam, lParam)
		&& Inkeys::UI::Setting::IsVisible())
	{
		// 原生 move/size/cursor 消息绕过 IO 锁，不等待整帧绘制或 Present。
		lock_guard lock(settingImguiMutex);
		// 触摸停放后的第一条真实鼠标/笔悬停消息：backend 仍在跟踪鼠标时不会补位置，先补真实光标位置，
		// 保证这条消息带来的滚轮或按键命中光标下的控件，而不是窗口外的停放位置。
		if (ImGui::GetCurrentContext() && msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST
			&& Inkeys::UI::Setting::PointerInput::TakeParkRelease())
		{
			const DWORD position = GetMessagePos();
			POINT cursor{ GET_X_LPARAM(position), GET_Y_LPARAM(position) };
			if (ScreenToClient(hWnd, &cursor))
			{
				ImGuiIO& io = ImGui::GetIO();
				// 与 backend 一致按消息签名区分笔悬停与真实鼠标，避免同坐标去重后来源停留在错误设备上。
				io.AddMouseSourceEvent(Inkeys::Message::IsPenGeneratedMouseMessage(msg, static_cast<ULONG_PTR>(GetMessageExtraInfo()))
					? ImGuiMouseSource_Pen : ImGuiMouseSource_Mouse);
				io.AddMousePosEvent(static_cast<float>(cursor.x), static_cast<float>(cursor.y));
			}
		}
		if (ImGui::GetCurrentContext()
			&& ImGui_ImplWin32_WndProcHandlerEx(
				hWnd, msg, wParam, lParam, ImGui::GetIO())
			// Alt+Space 必须继续交给 DefWindowProc 打开原生系统菜单。
			&& !(msg == WM_SYSKEYDOWN && wParam == VK_SPACE))
			return true;
	}

	switch (msg)
	{
	case WM_GETMINMAXINFO:
	{
		auto* minMax = reinterpret_cast<MINMAXINFO*>(lParam);
		if (!minMax) return 0;
		MONITORINFO monitor{ sizeof(monitor) };
		const bool hasMonitor = GetMonitorInfoW(
			MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST), &monitor) != FALSE;
		const auto frame = QuerySettingFrameInsets(hWnd);
		const float scale = Inkeys::UI::Setting::DpiScale(QuerySettingDpi(hWnd));
		const auto minimum = Inkeys::UI::Setting::ResolveMinimumWindowFrame(
			Inkeys::UI::Setting::ScaleDip(Inkeys::UI::Setting::MinimumWidthDip, scale),
			Inkeys::UI::Setting::ScaleDip(Inkeys::UI::Setting::MinimumHeightDip, scale), frame,
			hasMonitor ? monitor.rcWork.right - monitor.rcWork.left : 0,
			hasMonitor ? monitor.rcWork.bottom - monitor.rcWork.top : 0);
		// 保留 USER32 的 primary-monitor 最大化协议，避免目标尺寸被再次补偿。
		Inkeys::UI::Setting::ApplyWindowFrameMinimumTrack(*minMax, minimum);
		return 0;
	}

	case WM_ENTERSIZEMOVE:
		// 用户开始移动/缩放窗口：之后的位置都是真实位置，不再沿用越界反馈前的原位。
		settingPanningRestoring = false;
		// 未知入口默认按 Size 处理，优先保证 live resize 不停帧。
		if (settingInteractiveOperation.load(memory_order_acquire)
			== Inkeys::UI::Setting::InteractiveWindowOperation::None)
			SetSettingInteractiveOperation(hWnd,
				Inkeys::UI::Setting::InteractiveWindowOperation::Size);
		return 0;
	case WM_EXITSIZEMOVE:
		SetSettingInteractiveOperation(hWnd,
			Inkeys::UI::Setting::InteractiveWindowOperation::None);
		Inkeys::UI::RenderPipeline::Request(
			Inkeys::UI::RenderPipeline::Client::Settings);
		return 0;
	case WM_DPICHANGED:
	{
		const UINT dpi = LOWORD(wParam);
		if (dpi) (void)SetPropW(hWnd, SettingClientDpiProperty,
			reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(dpi)));
		UpdateSettingScale(dpi ? dpi : QuerySettingDpi(hWnd));
		{
			lock_guard stateLock(settingStateMutex);
			// DPI 变化只请求字体图集重建，普通窗口缩放不触碰字体资源。
			settingSessionState.QueueFontRebuild();
		}
		const auto* suggested = reinterpret_cast<const RECT*>(lParam);
		if (suggested)
		{
			SetWindowPos(hWnd, nullptr, suggested->left, suggested->top,
				suggested->right - suggested->left,
				suggested->bottom - suggested->top,
				SWP_NOZORDER | SWP_NOACTIVATE);
		}
		// 建议矩形可能不改尺寸，frame 厚度与圆角半径仍随 DPI 变化。
		SyncSettingResizeBorder(hWnd);
		return 0;
	}
	case WM_DWMCOMPOSITIONCHANGED:
		settingNativeBackdrop.Invalidate();
		// composition 开关会改变恢复态顶部/侧边 inset，立即重算而不等待用户 resize。
		SetWindowPos(hWnd, nullptr, 0, 0, 0, 0,
			SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
		// DWM 重启后不保证保留旧 margin，强制重新确认阴影 margin。
		ApplySettingFrameMargins(hWnd, true);
		[[fallthrough]];
	case WM_THEMECHANGED:
		settingNativeBackdrop.Invalidate();
		[[fallthrough]];
	case WM_SETTINGCHANGE:
		// 系统边框宽度等度量变化后同步外侧热区。
		SyncSettingResizeBorder(hWnd);
		settingThemeSerial.fetch_add(1, memory_order_release);
		Inkeys::UI::RenderPipeline::Request(
			Inkeys::UI::RenderPipeline::Client::Settings);
		break;
	case WM_ACTIVATE:
		settingWindowActive.store(LOWORD(wParam) != WA_INACTIVE,
			memory_order_release);
		Inkeys::UI::RenderPipeline::Request(
			Inkeys::UI::RenderPipeline::Client::Settings);
		break;
	case WM_SIZE:
		if (wParam == SIZE_MINIMIZED)
			return 0;
		{
			SettingWindowWidth = static_cast<int>(LOWORD(lParam));
			SettingWindowHeight = static_cast<int>(HIWORD(lParam));
			lock_guard stateLock(settingStateMutex);
			settingSessionState.QueueResize(
				static_cast<UINT>(LOWORD(lParam)),
				static_cast<UINT>(HIWORD(lParam)));
		}
		// UI 线程只发布最新尺寸，ResizeBuffers 仍由渲染线程执行。
		Inkeys::UI::RenderPipeline::Request(
			Inkeys::UI::RenderPipeline::Client::Settings);
		return 0;
	case WM_CLOSE:
		Inkeys::UI::Setting::Hide();
		return 0;
	case WM_DESTROY:
	{
		DestroySettingResizeBorder();
		settingFrameMarginTop = -1;
		SetSettingInteractiveOperation(hWnd,
			Inkeys::UI::Setting::InteractiveWindowOperation::None);
		// 防御其他流氓软件关闭我的窗口
		return 0;
	}

	case WM_WINDOWPOSCHANGED:
		// 位置、尺寸、显隐与最大化/最小化都经过这里；DefWindowProc 继续派生 WM_SIZE/WM_MOVE。
		SyncSettingResizeBorder(hWnd);
		break;

	case WM_MOVE:
		RECT rect;
		GetWindowRect(hWnd, &rect);
		// 越界反馈只是临时位移，记录反馈前的原位；回位动画到达原位后恢复正常记录。
		if (settingPanningRestoring && !settingPanningFeedbackActive && GetTickCount64() > settingPanningRestoreDeadline)
			settingPanningRestoring = false;
		if (settingPanningFeedbackActive || settingPanningRestoring)
		{
			if (!settingPanningFeedbackActive && rect.left == settingPanningOrigin.x && rect.top == settingPanningOrigin.y)
				settingPanningRestoring = false;
			SettingWindowX = settingPanningOrigin.x;
			SettingWindowY = settingPanningOrigin.y;
			break;
		}

		SettingWindowX = rect.left;
		SettingWindowY = rect.top;

		break;
	}

	return ::DefWindowProcW(hWnd, msg, wParam, lParam);
}

void SettingWindowBegin()
{
	// 尺寸计算
	{
		UpdateSettingScale(QuerySettingDpi(nullptr));
		const auto snapshot = Inkeys::Display::GetSnapshot();
		const auto* primary = snapshot ? snapshot->Primary() : nullptr;
		RECT workArea = primary ? primary->workArea : RECT{ 0, 0, 960, 700 };
		if (!primary) (void)SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
		const int rawWorkWidth = static_cast<int>(workArea.right - workArea.left);
		const int rawWorkHeight = static_cast<int>(workArea.bottom - workArea.top);
		const int workWidth = rawWorkWidth > 1 ? rawWorkWidth : 1;
		const int workHeight = rawWorkHeight > 1 ? rawWorkHeight : 1;
		// 高系统 DPI 下，启动窗口仍需完整落在工作区内。
		SettingWindowWidth = Inkeys::UI::Setting::ResolveWindowExtent(
			Inkeys::UI::Setting::DefaultWidthDip, settingGlobalScale, workWidth);
		SettingWindowHeight = Inkeys::UI::Setting::ResolveWindowExtent(
			Inkeys::UI::Setting::DefaultHeightDip, settingGlobalScale, workHeight);
		SettingWindowX = workArea.left + max(0,
			(workWidth - SettingWindowWidth) / 2);
		SettingWindowY = workArea.top + max(0,
			(workHeight - SettingWindowHeight) / 2);
	}
}

[[nodiscard]] bool AddSettingFontResource(UINT resourceId, float size,
	ImFontConfig* config, ImFont** result = nullptr)
{
	HMODULE module = GetModuleHandleW(nullptr);
	HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(resourceId), L"TTF");
	if (!resource) return false;
	HGLOBAL loaded = LoadResource(module, resource);
	void* data = loaded ? LockResource(loaded) : nullptr;
	const DWORD dataSize = SizeofResource(module, resource);
	if (!data || !dataSize) return false;
	ImFont* font = ImGui::GetIO().Fonts->AddFontFromMemoryTTF(
		data, dataSize, size, config);
	if (result) *result = font;
	return font != nullptr;
}

void BindSettingFonts()
{
	ImGuiIO& io = ImGui::GetIO();
	ImFluent::SetIconFont(ImFontDesignIcons, Inkeys::UI::Setting::Design::IconGlyphScale);

	io.FontDefault = ImFontMain;
	// Strong 层级绑定真实内嵌粗体，不通过描边或重复绘制伪造字重。
	ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_Caption,
		ImFontMain, 12.0F);
	ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_Body,
		ImFontMain, 14.0F);
	ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_BodyStrong,
		ImFontStrong, 14.0F);
	ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_Subtitle,
		ImFontStrong, 20.0F);
	ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_Title,
		ImFontStrong, 28.0F);
	ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_TitleLarge,
		ImFontStrong, 40.0F);
	ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_Display,
		ImFontStrong, 68.0F);
}

static int settingPendingLanguage = -1;

[[nodiscard]] bool RebuildSettingFonts(const Inkeys::Localization::Locale& locale = I18n::locale())
{
	ImGuiIO& io = ImGui::GetIO();
	io.Fonts->Clear();
	// 与字体测试同一入口：FreeType 加载器、基线像素对齐和灰度 Alpha8 图集。
	Inkeys::UI::Setting::Design::ConfigureFreeTypeAtlas(*io.Fonts);
	ImFontMain = nullptr;
	ImFontStrong = nullptr;
	ImFontDesignMain = nullptr;
	ImFontDesignStrong = nullptr;
	ImFontDesignIcons = nullptr;
	ImGui::GetStyle().FontScaleDpi = settingGlobalScale;

	const std::array<UINT, 4> regularFallbacks{
		IDR_TTF1, IDR_TTF3, IDR_NOTO_JP_REGULAR, IDR_NOTO_KR_REGULAR };
	const std::array<UINT, 4> strongFallbacks{
		IDR_TTF7, IDR_TTF8, IDR_NOTO_JP_BOLD, IDR_NOTO_KR_BOLD };
	auto addTextFace = [&](UINT primaryResource, const auto& fallbacks,
		bool design, ImFont** result)
		{
			const bool notoPrimary = primaryResource == IDR_NOTO_JP_REGULAR || primaryResource == IDR_NOTO_JP_BOLD
				|| primaryResource == IDR_NOTO_KR_REGULAR || primaryResource == IDR_NOTO_KR_BOLD;
			auto add = [&](UINT resource, bool merge)
				{
					const bool noto = resource == IDR_NOTO_JP_REGULAR || resource == IDR_NOTO_JP_BOLD
						|| resource == IDR_NOTO_KR_REGULAR || resource == IDR_NOTO_KR_BOLD;
					using namespace Inkeys::UI::Setting::Design;
					// 每个合并源按自己的字族和角色校准，旧 Harmony 脸保持原始尺度。
					auto config = FreeTypeTextFontConfig(noto,
						design ? TextFontRole::Design : TextFontRole::Legacy, notoPrimary);
					config.MergeMode = merge;
					return AddSettingFontResource(resource,
						Inkeys::UI::Setting::Design::FontReferenceSize, &config, merge ? nullptr : result);
				};
			if (!add(primaryResource, false)) return false;
			// 主语言先占字形，其他字库仅补缺；语言页在任何当前语言下都含日/韩母语名。
			for (const UINT resource : fallbacks)
				if (resource != primaryResource && !add(resource, true)) return false;
			if (design) return true;

			ImFontConfig iconConfig;
			iconConfig.OversampleH = 1;
			iconConfig.OversampleV = 1;
			iconConfig.RasterizerDensity = settingGlobalScale;
			iconConfig.FontLoader = ImFontAtlasGetFontLoaderForStbTruetype();
			iconConfig.FontDataOwnedByAtlas = false;
			iconConfig.GlyphOffset.y = 10.0F;
			iconConfig.PixelSnapH = true;
			iconConfig.MergeMode = true;
			// 旧式控件合并图标，设计控件独立绑定同一份 Fluent System Icons 字体。
			return AddSettingFontResource(IDR_TTF2, 36.0F, &iconConfig);
		};
	if (!addTextFace(locale.regularFont, regularFallbacks, false, &ImFontMain)
		|| !addTextFace(locale.boldFont, strongFallbacks, false, &ImFontStrong)
		|| !addTextFace(locale.regularFont, regularFallbacks, true, &ImFontDesignMain)
		|| !addTextFace(locale.boldFont, strongFallbacks, true, &ImFontDesignStrong)) return false;
	auto designIconConfig = Inkeys::UI::Setting::Design::IconFontConfig(settingGlobalScale);
	designIconConfig.FontLoader = ImFontAtlasGetFontLoaderForStbTruetype();
	if (!AddSettingFontResource(IDR_TTF2, Inkeys::UI::Setting::Design::FontReferenceSize,
		&designIconConfig, &ImFontDesignIcons)) return false;
	BindSettingFonts();
	// 先初始化 resident atlas；动态字体的真实字号/字形仍在遮罩下首帧准备。
	return io.Fonts->Build();
}

// 所有调用都在帧边界；旧 atlas 的纹理必须先释放，再撤销队列/注册和元数据。
void DisposeSettingAtlas(ImFontAtlas* atlas)
{
    auto& textures = ImGui::GetPlatformIO().Textures;
    for (auto* texture : atlas->TexList)
    {
        if (texture->BackendUserData)
        {
            texture->SetStatus(ImTextureStatus_WantDestroy);
            texture->UnusedFrames = 1;
            ImGui_ImplDX11_UpdateTexture(texture);
        }
        textures.find_erase(texture);
    }
    ImGui::UnregisterFontAtlas(atlas);
    atlas->OwnerContext = nullptr;
    IM_DELETE(atlas);
}

[[nodiscard]] bool ReplaceSettingFonts(const Inkeys::Localization::Locale& locale,
    I18n::PreparedLanguage* language = nullptr)
{
    auto& io = ImGui::GetIO();
    ImFontAtlas* previous = io.Fonts;
    const std::array<ImFont*, 5> saved{ ImFontMain, ImFontStrong,
        ImFontDesignMain, ImFontDesignStrong, ImFontDesignIcons };
    const float previousScale = ImGui::GetStyle().FontScaleDpi;
    ImFontAtlas* candidate = nullptr;
    try { candidate = IM_NEW(ImFontAtlas)(); } catch (...) { return false; }
    candidate->OwnerContext = GImGui;
    candidate->RendererHasTextures = true;
    ImGui::RegisterFontAtlas(candidate);
    io.Fonts = candidate;
    bool ready = false;
    try
    {
        ready = RebuildSettingFonts(locale);
        if (ready) ImGui::SetCurrentFont(ImFontMain, 14.0F, 0.0F);
        if (ready)
        {
            for (auto* texture : candidate->TexList)
            {
                ImGui_ImplDX11_UpdateTexture(texture);
                if (texture->Status != ImTextureStatus_OK) { ready = false; break; }
            }
        }
        if (ready) ready = !ImGuiFreeType::HasFontLoadFailure(candidate);
        if (ready && language) ready = I18n::commit(std::move(*language));
    }
    catch (...) { ready = false; }
    if (!ready)
    {
        io.Fonts = previous;
        ImFontMain = saved[0]; ImFontStrong = saved[1];
        ImFontDesignMain = saved[2]; ImFontDesignStrong = saved[3]; ImFontDesignIcons = saved[4];
        ImGui::GetStyle().FontScaleDpi = previousScale;
        BindSettingFonts();
        ImGui::SetCurrentFont(ImFontMain, 14.0F, 0.0F);
        DisposeSettingAtlas(candidate);
        return false;
    }
    // 当前帧尚未 NewFrame，撤销上一帧图集引用；窗口/导航状态保持原 context。
    DisposeSettingAtlas(previous);
    settingHomeEntryCache.Reset();
    settingFrameSubmission.Reset();
    return true;
}
// 生产帧边界和无窗口回归共用同一决策，避免同字族切换误重建图集。
[[nodiscard]] bool ApplyPreparedSettingLanguage(const Inkeys::Localization::Locale& locale,
    I18n::PreparedLanguage& prepared, bool rebuildFonts)
{
    const auto& current = I18n::locale();
    return locale.regularFont == current.regularFont && locale.boldFont == current.boldFont && !rebuildFonts
        ? I18n::commit(std::move(prepared)) : ReplaceSettingFonts(locale, &prepared);
}

namespace
{
	struct SettingResourceTexture
	{
		std::size_t slot;
		LPCWSTR name;
		int width, height;
		SettingTextureConversion conversion;
		bool scale;
	};
	const std::array<SettingResourceTexture, 10> settingResourceTextures = {{
		{ 5, L"PluginFlag1", 30, 30, SettingTextureConversion::StraightBgra, true },
		{ 6, L"PluginFlag2", 30, 30, SettingTextureConversion::StraightBgra, true },
		{ 8, L"PluginFlag3", 30, 30, SettingTextureConversion::StraightBgra, true },
		{ 10, L"PluginFlag4", 30, 30, SettingTextureConversion::StraightBgra, true },
		{ 3, L"Profile_Picture", 45, 45, SettingTextureConversion::StraightBgra, true },
		{ 7, L"Home_Feedback", 100, 100, SettingTextureConversion::WhiteAlphaMask, true },
		{ 11, L"SETTING_GITHUB", 64, 64, SettingTextureConversion::WhiteAlphaMask, true },
		{ 12, MAKEINTRESOURCEW(IDR_SETTING_ERASER_DEMO_FINE), 2304, 432, SettingTextureConversion::StraightBgra, false },
		{ 13, MAKEINTRESOURCEW(IDR_SETTING_ERASER_DEMO_SWEEP), 2304, 432, SettingTextureConversion::StraightBgra, false },
		{ 9, L"SettingSponsor", 650, 460, SettingTextureConversion::StraightBgra, true }
	}};
	constexpr std::size_t requiredSettingTextureIndexes[] = { 0, 3, 5, 6, 7, 8, 9, 10, 11 };

	SettingTextureRecipe SettingRecipe(const SettingResourceTexture& source, float scale) noexcept
	{
		return { source.name, source.scale ? static_cast<int>(source.width * scale) : 0,
			source.scale ? static_cast<int>(source.height * scale) : 0,
			source.scale ? 0 : source.width, source.scale ? 0 : source.height, source.conversion };
	}

	bool DecodeSettingTexture(const SettingTextureRecipe& recipe,
		std::vector<unsigned char>& data, int& width, int& height)
	{
		Inkeys::Graphics::DibSurface surface;
		if (!recipe.resourceName || !LoadSurfaceFromResource(&surface, L"PNG", recipe.resourceName,
			recipe.requestedWidth, recipe.requestedHeight) || surface.empty()) return false;
		width = surface.width(); height = surface.height();
		if ((recipe.expectedWidth && width != recipe.expectedWidth)
			|| (recipe.expectedHeight && height != recipe.expectedHeight)) return false;
		const auto pixels = surface.pixels();
		data.resize(pixels.size() * 4);
		for (std::size_t pixel = 0; pixel < pixels.size(); ++pixel)
		{
			const unsigned color = pixels[pixel], alpha = color >> 24;
			for (unsigned channel = 0; channel < 3; ++channel)
				data[pixel * 4 + channel] = static_cast<unsigned char>(
					recipe.conversion == SettingTextureConversion::WhiteAlphaMask
						? 255U : alpha ? ((color >> (channel * 8)) & 255) * 255 / alpha : 0U);
			data[pixel * 4 + 3] = static_cast<unsigned char>(alpha);
		}
		return true;
	}

	bool LoadSettingResourceTexture(std::size_t slot, const SettingTextureRecipe& recipe, bool remember) noexcept
	{
		try
		{
			std::vector<unsigned char> pixels;
			int width = 0, height = 0;
			if (!DecodeSettingTexture(recipe, pixels, width, height)) return false;
			// 已验证的配方也供可选 atlas 在后续 epoch 重试；解码像素不常驻。
			if (remember) settingTextureRecipes[slot] = recipe;
			return LoadTextureFromMemory(pixels.data(), width, height, &TextureSettingSign[slot]);
		}
		catch (...) { return false; }
	}

	void InitializeSettingResourceTextures(float scale) noexcept
	{
		for (const auto& source : settingResourceTextures)
			(void)LoadSettingResourceTexture(source.slot, SettingRecipe(source, scale), true);
	}
}

bool RecreateSettingTextures()
{
	CleanupSettingTextures();
	for (std::size_t index = 0; index < settingTextureRecipes.size(); ++index)
	{
		bool loaded = true;
		if (settingTextureRecipes[index].resourceName)
			loaded = LoadSettingResourceTexture(index, settingTextureRecipes[index], false);
		else if (!settingTexturePixels[index].empty())
			loaded = LoadTextureFromMemory(settingTexturePixels[index].data(), settingSign[index].width,
				settingSign[index].height, &TextureSettingSign[index]);
		if (!loaded && index < 12)
		{
			CleanupSettingTextures();
			return false;
		}
	}
	return true;
}

SettingSessionCoroutine RunSettingSession()
{
	// 设置 I/O 等业务投递 FIFO worker；确认的退出意图直接建立 15 秒保护。
	#define ShellExecuteW QueueShellExecuteCompat
	#define SetStartupState QueueSetStartup
	#define RestartProgram QueueRestart
	#define CloseProgram QueueClose
	auto GetUpdateChannel = []() { return Inkeys::config.GetUpdateTarget().channel; };
	auto SetUpdateChannel = [](const string& channel) { Inkeys::config.SetUpdateChannel(channel); };
	auto GetUpdateArchitecture = []() { return Inkeys::config.GetUpdateTarget().architecture; };
	auto SetUpdateArchitecture = [](const string& architecture) { Inkeys::config.SetUpdateArchitecture(architecture); };
	auto GetEnableAutoUpdate = []() { return Inkeys::config.Application.Update.Enable.load(); };
	auto SetEnableAutoUpdate = [](bool enable) { Inkeys::config.Application.Update.Enable = enable; };
	{
		if (!AcquireDeviceLease(settingFrameContext.epoch))
		{
			settingFrameResult = ResolveSettingResourceFailure("AcquireDeviceLease");
			settingHomeEntryCache.Reset(); settingEraserDemo.Reset(); settingEraserCursors.Reset(); Inkeys::UI::Setting::IconTextures::Reset();
			CleanupDeviceD3D();
			co_return;
		}
		settingSessionEpoch = settingFrameContext.epoch.generation;

			InitializeSettingResourceTextures(settingGlobalScale);
			(void)LoadSettingWindowIconTexture(setting_window);
			// 1/2 是已退役的旧主页槽位；保留其他共享纹理的既有编号。
			if (ranges::any_of(requiredSettingTextureIndexes,
				[](size_t index) { return TextureSettingSign[index] == nullptr; }))
			{
				settingFrameResult = ResolveSettingResourceFailure("ResidentTextures");
				CleanupSettingTextures();
				CleanupSettingTextureCache();
				settingHomeEntryCache.Reset(); settingEraserDemo.Reset(); settingEraserCursors.Reset(); Inkeys::UI::Setting::IconTextures::Reset();
				CleanupDeviceD3D();
				co_return;
			}
		}

		IMGUI_CHECKVERSION();
		ImGui::CreateContext();
		ImGuiIO& io = ImGui::GetIO(); (void)io;
		io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
		io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
		io.IniFilename = nullptr;

		ImGui::StyleColorsLight();

		const bool win32BackendInitialized = ImGui_ImplWin32_Init(setting_window);
		// 窗口位移 API 缺失（理论上 Win7 起都有）时滚动只在边界硬停，不累计越界量。
		Inkeys::UI::Setting::Scroll::SetPanningFeedbackAvailable(QuerySettingPanningApi().begin != nullptr);
		long backendInitResult = E_FAIL;
		const bool dx11BackendInitialized = win32BackendInitialized
			&& ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext, &backendInitResult);
		if (!dx11BackendInitialized || !RebuildSettingFonts()
			|| !ImGui_ImplDX11_CreateDeviceObjects())
		{
			settingFrameResult = ResolveSettingResourceFailure("InitializeFontsBackend",
				dx11BackendInitialized ? ImGui_ImplDX11_GetLastResult() : backendInitResult);
			if (dx11BackendInitialized) ImGui_ImplDX11_Shutdown();
			if (win32BackendInitialized) ImGui_ImplWin32_Shutdown();
			CleanupSettingTextures();
			CleanupSettingTextureCache();
			io.Fonts->Clear();
			ImFluent::ResetContext();
			ImGui::DestroyContext();
			settingHomeEntryCache.Reset(); settingEraserDemo.Reset(); settingEraserCursors.Reset(); Inkeys::UI::Setting::IconTextures::Reset();
			CleanupDeviceD3D();
			co_return;
		}

		const uint64_t initialThemeSerial = settingThemeSerial.load(memory_order_acquire);
		ApplySettingTheme(setting_window);
		settingConsumedThemeSerial = initialThemeSerial;

		// 设置参数（只保留跨帧会话状态；普通开关每帧从 Inkeys::config 现读）

		bool EnableFixWithChangeArchitecture = true;
		bool EnableAutoUpdate = false;

		int SelectLanguage = Inkeys::config.Application.Language;

		float BarZoom = static_cast<float>(Inkeys::config.UI.Bar.Zoom2.load());
		bool BarZoomSavePending = false;
		int ThemeMode = Inkeys::NormalizeThemeMode(
			Inkeys::config.Experimental.Inkeys3.UI3.ThemeMode);
		int SizeMode = static_cast<int>(NormalizeBarSizeMode(
			Inkeys::config.Experimental.Inkeys3.UI3.SizeMode));
		int BackgroundOpacity = Inkeys::NormalizeResidentBackgroundOpacity(
			Inkeys::config.Experimental.Inkeys3.UI3.BackgroundOpacity);
		int ContentOpacity = Inkeys::NormalizeResidentContentOpacity(
			Inkeys::config.Experimental.Inkeys3.UI3.ContentOpacity);
		bool ResidentOpacitySavePending = false;

		// 插件参数：PPT 缩放滑块拖动中实时应用、松手才写盘，Record 为写盘基准，Unifie 为纯界面状态。

		float BottomSideBothWidgetScale = static_cast<float>(Inkeys::config.PlugIn.PPTHelper.BottomSideBothWidgetScale.load());
		float BottomSideBothWidgetScaleRecord = BottomSideBothWidgetScale;
		float MiddleSideBothWidgetScale = static_cast<float>(Inkeys::config.PlugIn.PPTHelper.MiddleSideBothWidgetScale.load());
		float MiddleSideBothWidgetScaleRecord = MiddleSideBothWidgetScale;
		bool BottomSideBothWidgetScaleUnifie = true;
		bool MiddleSideBothWidgetScaleUnifie = true;

		// 实验选项
		struct
		{
			struct
			{
				bool AllowFractionalFontSize = Inkeys::config.Experimental.Inkeys3.UI3.AllowFractionalFontSize;
				bool AnimationEnable = Inkeys::config.Experimental.Inkeys3.UI3.Animation.Enable;
				float AnimationSpeedRate = static_cast<float>(clamp(
					static_cast<double>(Inkeys::config.Experimental.Inkeys3.UI3.Animation.SpeedRate), 0.1, 5.0));
				bool AnimationSpeedSavePending = false;
				bool EdgeLightingEnable = Inkeys::config.Experimental.Inkeys3.UI3.EdgeLighting.Enable;
				bool DynamicEdgeLighting = Inkeys::config.Experimental.Inkeys3.UI3.EdgeLighting.Dynamic;
				bool DebugMode = Inkeys::config.Experimental.Inkeys3.UI3.Debug.Enable;
				bool ShowFrameRate = Inkeys::config.Experimental.Inkeys3.UI3.Debug.ShowFrameRate;
				bool CanvasDebug = IsCanvasDebugEnabled();
				bool EnableZhaoxinCompatibility = Inkeys::config.Experimental.Inkeys3.Draw3.EnableZhaoxinCompatibility;
				bool EnableWaitableWait = Inkeys::config.Experimental.Inkeys3.Draw3.EnableWaitableWait;
				bool EnableUlwAsyncReadback = Inkeys::config.Experimental.Inkeys3.Draw3.EnableUlwAsyncReadback;
				bool EnableUlwMultiStepCommit = Inkeys::config.Experimental.Inkeys3.Draw3.EnableUlwMultiStepCommit;
				Inkeys::UI::Setting::StartupPreviewPreference StartupPreviewPreferenceState{
					Inkeys::config.Experimental.Inkeys3.UI3.StartupPreview.Enable };
				bool TouchAreaConsoleOutput = Inkeys::config.Experimental.Inkeys3.ConsoleOutput.TouchArea;
				bool PptCOMConsoleOutput = Inkeys::config.Experimental.Inkeys3.ConsoleOutput.PptCOM;
				bool Draw3ConsoleOutput = Inkeys::config.Experimental.Inkeys3.ConsoleOutput.Draw3;
				bool HapticsConsoleOutput = Inkeys::config.Experimental.Inkeys3.ConsoleOutput.Haptics;
				bool CursorConsoleOutput = Inkeys::config.Experimental.Inkeys3.ConsoleOutput.Cursor;
				bool CanvasPanConsoleOutput = Inkeys::config.Experimental.Inkeys3.ConsoleOutput.CanvasPan;
				bool ContactAreaConsoleOutput = Inkeys::config.Experimental.Inkeys3.ConsoleOutput.ContactArea;
				bool InputTraceConsoleOutput = Inkeys::config.Experimental.Inkeys3.ConsoleOutput.InputTrace;
				bool ShapeRecognitionConsoleOutput =
					Inkeys::config.Experimental.Inkeys3.ConsoleOutput.ShapeRecognition;
			}Inkeys3;
		}Experimental;

		// ==========

		int settingTab = 0;
		int settingPlugInTab = 0;
		// 第三方插件详情子页当前显示的插件 ID。
		std::string settingThirdPartyPlugin;
		// 组件页：组件库 Tab 与“恢复默认布局”两段式确认（3 秒内再次点击才执行，离开页面即复位）。
		int componentLibraryTab = 0;
		bool componentResetArmed = false;
		double componentResetArmedAt = 0.0;
		int componentPageFrame = -2;
		Design::DrawingSubpage drawingSubpage = Design::DrawingSubpage::Overview;
		// 橡皮形状专页可从交互与手势页或光标页进入，返回时回到进入前的子页。
		Design::DrawingSubpage eraserShapeReturn = Design::DrawingSubpage::Overview;
		Inkeys::UI::Setting::Design::NavigationState navigationState;
		Design::NavigationDestination destination;
		Design::HomeMotionState homeMotion;
		Design::PageMotionState pageMotion;
		Design::PageTransitionState pageTransition;
		Design::SettingOpenNavigation openNavigation;
		SettingSearch::State search;
#if defined(INKEYS_SETTING_ENTRY_PROFILE)
		SettingEntryProfiler entryProfiler;
#endif
		std::uint64_t consumedHideSerial=0;
		bool resetHomeScroll=false;
		const auto desktopShortcutDirectory = GetDesktopShortcutDirectory();
		Design::DesktopShortcutDraft desktopShortcutDraft, whiteboardShortcutDraft{ Inkeys::Business::DesktopShortcut::Kind::Whiteboard };
		// 日志清理两行的“自定义”模式与输入文本跨帧保留；已保存值每帧从配置刷新。
		Design::LogLimitDraft logRetentionDraft, logMaxSizeDraft;
		auto initializeShortcut = [&](Design::DesktopShortcutDraft& draft)
		{
			using namespace Inkeys::Business::DesktopShortcut;
			const bool whiteboard = draft.names.kind == Kind::Whiteboard;
			const auto preference = whiteboard ? Inkeys::config.GetWhiteboardShortcutNamePreference() : Inkeys::config.GetShortcutNamePreference();
			draft.names = CaptureDesktopShortcutNames(draft.names.kind);
			draft.preset = NormalizePreset(preference.first, preference.second, draft.names.simplifiedChinese,
				desktopShortcutDirectory.size(), draft.names.kind);
			draft.customName = utf16ToUtf8(preference.second);
			draft.lastValidName = ResolveName(draft.preset, preference.second, draft.names);
			draft.directoryLength = desktopShortcutDirectory.size();
			draft.desktopAvailable = !desktopShortcutDirectory.empty();
			if (draft.preset != preference.first && (whiteboard
				? Inkeys::config.SetWhiteboardShortcutNamePreference(draft.preset, preference.second)
				: Inkeys::config.SetShortcutNamePreference(draft.preset, preference.second))) QueueConfigWrite();
		};
		initializeShortcut(desktopShortcutDraft); initializeShortcut(whiteboardShortcutDraft);
		auto commitDesktopShortcutName = [&](Inkeys::Business::DesktopShortcut::Kind kind = Inkeys::Business::DesktopShortcut::Kind::App)
		{
			const bool whiteboard = kind == Inkeys::Business::DesktopShortcut::Kind::Whiteboard;
			const auto& draft = whiteboard ? whiteboardShortcutDraft : desktopShortcutDraft;
			const auto& other = whiteboard ? desktopShortcutDraft : whiteboardShortcutDraft;
			if (CommitDesktopShortcutNamePreference(draft, desktopShortcutDirectory.size(), &other)) QueueConfigWrite();
		};
		auto queueDesktopShortcut = [&](SettingBusinessKind action, Inkeys::Business::DesktopShortcut::Kind kind = Inkeys::Business::DesktopShortcut::Kind::App)
		{
			const bool whiteboard = kind == Inkeys::Business::DesktopShortcut::Kind::Whiteboard;
			const auto& draft = whiteboard ? whiteboardShortcutDraft : desktopShortcutDraft;
			const auto& other = whiteboard ? desktopShortcutDraft : whiteboardShortcutDraft;
			if (Design::IsDesktopShortcutDraftValid(draft, other))
			{
				auto command = MakeDesktopShortcutCommand(action, desktopShortcutDirectory, draft.names);
				const auto otherPreference = whiteboard ? Inkeys::config.GetShortcutNamePreference() : Inkeys::config.GetWhiteboardShortcutNamePreference();
				// 名称提交失败时不能改用旧配置创建，也不能覆盖另一类已保存名称。
				if (Inkeys::Business::DesktopShortcut::NamesCollide(command.text, Design::ResolveDesktopShortcutDraftName(draft))
					&& !Inkeys::Business::DesktopShortcut::NamesCollide(command.text,
						Inkeys::Business::DesktopShortcut::ResolveName(otherPreference.first, otherPreference.second, other.names)))
					QueueBusiness(std::move(command));
			}
		};
		bool palmSavePending = false;
		const auto commitPalmSliders = [&]() {
			if (std::exchange(palmSavePending, false)) QueueConfigWrite();
		};
		auto commitGeneralSliders = [&]()
		{
			commitPalmSliders();
			commitDesktopShortcutName();
			commitDesktopShortcutName(Inkeys::Business::DesktopShortcut::Kind::Whiteboard);
			// 导航可能使拖动控件下一帧不再渲染，离页时仍完成已有的释放保存合同。
			if (BarZoomSavePending || Experimental.Inkeys3.AnimationSpeedSavePending || ResidentOpacitySavePending)
			{
				QueueConfigWrite();
				BarZoomSavePending = false;
				Experimental.Inkeys3.AnimationSpeedSavePending = false;
				ResidentOpacitySavePending = false;
			}
		};
		const SettingPendingEditsScope pendingEditsScope{commitGeneralSliders};
		auto navigateTo = [&](Design::NavigationDestination requested)
		{
			requested = Design::NormalizeDestination(requested);
			if (requested != destination)
			{
				commitGeneralSliders();
				if (requested.page!=Design::PageId::Home)
					Design::ConfigureHomeMotion(homeMotion,false,homeMotion.showSerial,0,
						Experimental.Inkeys3.AnimationEnable,Experimental.Inkeys3.AnimationSpeedRate);
			}
			destination = requested;
			settingTab = static_cast<int>(destination.page);
			Design::NotifyNavigationDestination(navigationState, destination);
		};
		auto synchronizeDestination = [&]()
		{
			// 保留业务 switch 的原编号；旧配置/快捷键路由统一映射到通用子页。
			auto requested = Design::DestinationForPage(settingTab);
			// 同一页内保留当前子页；跨页时由导航表回落到默认（首个）子页。
			if (requested.page == destination.page) requested.section = destination.section;
			navigateTo(requested);
		};

		// 首次恢复只完成常驻资源预热；Show 后才创建交换链并进入绘制循环。
		settingFrameResult = FrameResult::Idle;
		co_await suspend_always{};

		while (!settingSessionShouldStop.load(memory_order_acquire))
		{
#if defined(INKEYS_SETTING_ENTRY_PROFILE)
			const auto entryFrameBegin=entryProfiler.enabled ? SettingEntryProfiler::Clock::now() : SettingEntryProfiler::Clock::time_point{};
#endif
			// Start the Dear ImGui frame
			ImGui_ImplDX11_NewFrame();
			ImGui_ImplWin32_NewFrame();
			ApplySettingPointerOverride();
			ImGui::NewFrame();
			ImDrawList* palmList = nullptr;
			ImU32 palmBackground = 0;
			ImDrawList* entryRootDraw=nullptr; ImDrawList* entryTitleDraw=nullptr;
			std::pair<int,int> captionMaskVertices{ 0, 0 }; // 半透明 caption 占位在 entryTitleDraw 中的顶点区间。
			bool entryRootSuppressed=false;
			bool eraserDemoVisited=false;
			for (auto* draft : { &desktopShortcutDraft, &whiteboardShortcutDraft })
			{
				draft->names = CaptureDesktopShortcutNames(draft->names.kind);
				const auto preference = draft->names.kind == Inkeys::Business::DesktopShortcut::Kind::Whiteboard
					? Inkeys::config.GetWhiteboardShortcutNamePreference() : Inkeys::config.GetShortcutNamePreference();
				draft->lastValidName = Inkeys::Business::DesktopShortcut::ResolveName(preference.first, preference.second, draft->names);
				if (draft->preset == Inkeys::Business::DesktopShortcut::Brand && !draft->names.simplifiedChinese)
				{
					draft->preset = Inkeys::Business::DesktopShortcut::Default;
					// 品牌在非简中已按缺省解析，仍须保存规范 ID；文件动作另行检查双类冲突。
					const bool changed = draft->names.kind == Inkeys::Business::DesktopShortcut::Kind::Whiteboard
						? Inkeys::config.SetWhiteboardShortcutNamePreference(draft->preset, preference.second)
						: Inkeys::config.SetShortcutNamePreference(draft->preset, preference.second);
					if (changed) QueueConfigWrite();
				}
			}
			Design::FrameSubmissionKey submissionKey;
			const bool submissionInput=!GImGui->InputEventsTrail.empty();
			if (submissionInput) settingFrameSubmission.Reset();
			// 本帧 backdrop/底色一致快照；caption 的主题点击只在下帧 ApplySettingTheme 换色。
			const auto entryBackdrop=settingPaletteBackdropMode;
			const bool transparentBackdrop=entryBackdrop!=Inkeys::UI::Setting::BackdropMode::Solid;
			const ImVec4 clearColorValue=ImGui::GetStyle().Colors[ImGuiCol_WindowBg];
			std::uint64_t hideSerial, showSerial;
			bool settingVisible;
			Inkeys::UI::Setting::SettingOpenRequest openRequest;
#if defined(INKEYS_SETTING_ENTRY_PROFILE)
			std::uint64_t entryProfileShowSerial;
#endif
			{ lock_guard stateLock(settingStateMutex); hideSerial=settingSessionState.HideSerial();
				showSerial=settingSessionState.ShowSerial(); settingVisible=settingSessionState.IsVisible();
				openRequest=settingSessionState.GetOpenRequest();
#if defined(INKEYS_SETTING_ENTRY_PROFILE)
				entryProfileShowSerial=settingSessionState.ShowSerial();
#endif
			}
#if defined(INKEYS_SETTING_ENTRY_PROFILE)
			entryProfiler.Begin(entryProfileShowSerial,entryFrameBegin);
#endif
			// 首个可见帧启动预建，普通打开、无动画和直达详情共用同一 Show 序号。
			if (settingVisible) search.OnShow(showSerial);
			if (hideSerial!=consumedHideSerial)
			{
				commitGeneralSliders();
				search.query.clear();
				search.ClearTarget();
			}
			if (Design::ConsumeSettingHomeReset(hideSerial,consumedHideSerial,destination,navigationState,homeMotion))
			{
				settingTab=0; resetHomeScroll=true; settingFrameSubmission.Reset();
			}
			const auto openAction = openNavigation.Consume(openRequest, settingVisible, showSerial, hideSerial,
				Experimental.Inkeys3.AnimationEnable
				&& Inkeys::UI::Setting::ShouldPlaySettingEntryAnimation(Inkeys::config.UI.Setting.EntryAnimation.load(), showSerial));
			if (openAction == Design::SettingOpenNavigation::Action::Home)
			{
				navigateTo({ Design::PageId::Home }); resetHomeScroll = true;
			}
			if (openAction == Design::SettingOpenNavigation::Action::SpeedEraser)
			{
				// 在首帧正文排布前选中详情；开屏缓存从一开始就是目标页。
				navigateTo({ Design::PageId::Draw, Design::Section::DrawInteraction });
				Design::NavigateDrawingSubpage(navigationState, drawingSubpage, Design::DrawingSubpage::SpeedEraser);
				settingFrameSubmission.Reset();
			}
			if (openAction == Design::SettingOpenNavigation::Action::SoftwareVersion)
			{
				navigateTo({ Design::PageId::Version });
				settingFrameSubmission.Reset();
			}
			// 窗口位移调用失败的降级在帧首生效，本帧拖动不再抵扣已没有视觉反馈的越界量。
			if (settingPanningBeginFailed.exchange(false, memory_order_acq_rel))
				Inkeys::UI::Setting::Scroll::SetPanningFeedbackAvailable(false);
			// 组件页预览浮在列表之上：悬停须在拖动滚动与惯性接住之前归还预览，按在主栏上的这次按下才不被列表接住。
			Inkeys::UI::Setting::ComponentEditor::ClaimOverlayHoverBeforeScrolling();
			Design::BeginDragScrolling(navigationState);
			// 所有页面默认使用 ImFluent Body 字体，局部字号只通过 scoped PushFont 切换。
			ImFluent::PushFluentStyle();
			EnableAutoUpdate = GetEnableAutoUpdate();

			{
				//定义栏操作
				enum settingTabEnum
				{
					tab1,
					Language,
					tabCICD,
					tabConfiguration,
					tab2,
					tab3,
					// 保留已删除页面的编号空洞，导航和旧内部路由不随发布清理偏移。
					tab4 = 8,
					tabComponent,
					tab5,
					tab6,
					tab8,
					tab9,
					tabExperimental,
					tabFeedback = 15,
					tabPerformance = 16,
					tabLinkage = 17,
					tabWindow = 18,
					tabKeys = 19,
					tabLogsConfig = 20,
					tabAppearance = 21,
					tabStorage = static_cast<int>(Design::PageId::Storage),
				};
				enum settingPlugInTabEnum
				{
					tabPlug1,
					tabPlug2,
					tabSuperTop = 3,
					tabPlugDDB,
					tabThirdParty // 第三方插件的详情子页，具体是哪个插件见 settingThirdPartyPlugin
				};

				auto applyTarget = [&](const SettingSearch::Target& target)
				{
					navigationState.DismissOverlay();
					navigateTo(target.destination);
					if (target.destination.page == Design::PageId::Draw)
					{
						eraserShapeReturn = Design::DrawingSubpage::Overview;
						Design::NavigateDrawingSubpage(navigationState, drawingSubpage, target.drawing);
					}
					if (target.destination.page == Design::PageId::Plugins)
					{
						settingThirdPartyPlugin = target.plugin;
						using Builtin = SettingSearch::Target::Builtin;
						switch (target.builtin)
						{
						case Builtin::Ppt: settingPlugInTab = tabPlug2; break;
						case Builtin::SuperTop: settingPlugInTab = tabSuperTop; break;
						case Builtin::Ddb: settingPlugInTab = tabPlugDDB; break;
						default: settingPlugInTab = target.plugin.empty() ? tabPlug1 : tabThirdParty; break;
						}
					}
					if (target.componentGroup >= 0) componentLibraryTab = target.componentGroup;
				};
				// 子页路由键：绘制页叠加详情层（高位为子页，低 4 位为详情）；插件沿用自己的标签页；其余页取导航子页。
				const auto currentSubpage = [&]() {
					return settingTab == settingTabEnum::tab4 ? settingPlugInTab
						: settingTab == settingTabEnum::tab3 ? (static_cast<int>(destination.section) << 4) | static_cast<int>(drawingSubpage)
						: static_cast<int>(destination.section);
				};
				ImGui::SetNextWindowPos({ 0,0 });//设置窗口位置
				ImGui::SetNextWindowSize({ static_cast<float>(SettingWindowWidth),static_cast<float>(SettingWindowHeight) });//设置窗口大小
				entryRootSuppressed=Design::CanOmitHomeEntryRootBackground(homeMotion,!transparentBackdrop,ImGui::GetStyle().Alpha,clearColorValue);
				if (entryRootSuppressed)
					ImGui::SetNextWindowBgAlpha(0); // NoBackground 还会删除外框；这里只抑制同色重复填充。

				ImGui::PushStyleColor(ImGuiCol_Border,
					Widgets::Color(ImFluentCol_SurfaceStrokeDefault));
				ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 0.0F, 0.0F });
				// 根背景与描边跟随系统窗口外形：仅 Win11 恢复态为圆角；Win7/8/8.1/10 与最大化均为直角，
				// 否则直角窗口的四角会露出圆角外的透明/模糊底。
				const auto platform = Inkeys::Window::QuerySettingPlatformCapabilities();
				const bool roundedRoot = platform.roundedCorners && !IsZoomed(setting_window);
				ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding,
					roundedRoot ? ImGui::GetStyle().WindowRounding : 0.0F);
				// 自绘描边只用于零侧边 frame 的 accent 平台（Win10 RS4+/Win11）；Win7/8/8.1 保留系统 sizing frame，
				// DWM 外框即边界，再画一圈会在系统框内重复。
				ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize,
					platform.acrylic ? ImGui::GetStyle().WindowBorderSize : 0.0F);
				ImGui::Begin("主窗口", nullptr, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoTitleBar);//开始绘制窗口
				ImGui::PopStyleVar(3);
				ImGui::PopStyleColor();
				entryRootDraw=ImGui::GetWindowDrawList();

				const float widthDip = static_cast<float>(SettingWindowWidth) / settingGlobalScale;
				navigationState.Resize(widthDip);
				synchronizeDestination();
				const float navigationDelta = settingNavigationClockIdle ? 0.0F : ImGui::GetIO().DeltaTime;
				settingNavigationClockIdle = false;
				Design::UpdateNavigationOpenWidth(navigationState, ImFontDesignMain, ImFontDesignStrong);
				Design::AdvanceNavigationAnimations(navigationState, navigationDelta,
					Experimental.Inkeys3.AnimationEnable, Experimental.Inkeys3.AnimationSpeedRate);
				Design::ConfigureRowAnimations(navigationDelta,
					Experimental.Inkeys3.AnimationEnable, Experimental.Inkeys3.AnimationSpeedRate);
				const auto shellGeometry = Inkeys::UI::Setting::Design::ResolveShellGeometry(
					widthDip, static_cast<float>(SettingWindowHeight) / settingGlobalScale, navigationState);

				Design::ConfigureHomeMotion(homeMotion,destination.page==Design::PageId::Home,showSerial,
					navigationDelta,Experimental.Inkeys3.AnimationEnable,Experimental.Inkeys3.AnimationSpeedRate,
					!navigationState.BlockContentInput() && settingWindowActive.load(memory_order_acquire),
					Inkeys::UI::Setting::ShouldPlaySettingEntryAnimation(Inkeys::config.UI.Setting.EntryAnimation.load(), showSerial),
					openNavigation.fadeOnly && (openNavigation.target==Inkeys::UI::Setting::SettingOpenTarget::SoftwareVersion
						? destination.page==Design::PageId::Version
						: destination.page==Design::PageId::Draw && drawingSubpage==Design::DrawingSubpage::SpeedEraser));
				bool entryInputBlock = false;

				// TitleBar 与三个 caption buttons 始终由 Inkeys 自绘；DWM 只做
				// 可选的外框/阴影/圆角增强，因此 Win7 关闭 Aero 时也不会退回
				// 系统标题栏。
				constexpr bool customTitleBar = true;
				if (customTitleBar)
				{
					const string titleText = IA(I18nKey.SettingsUI.N);
					const string versionLabel = utf16ToUtf8(editionVersion);
					ImFluent::PushFont(ImFluentTextStyle_Caption);
					const float titleTextWidth = ImGui::CalcTextSize(titleText.c_str()).x;
					ImFluent::PopFont();
					ImFluent::PushFont(ImFluentTextStyle_Caption);
					const float versionTextWidth = ImGui::CalcTextSize(versionLabel.c_str()).x;
					ImFluent::PopFont();
					const auto titleBarGeometry = ResolveSettingTitleBarGeometry(
						setting_window, titleTextWidth, versionTextWidth);
					entryInputBlock = Design::CancelHomeEntryOnInput(homeMotion, &titleBarGeometry, &shellGeometry);
					const bool blockTitleInput = entryInputBlock || Design::HomeEntryBlocksTitle(homeMotion);
					if (ImFluent::BeginTitleBar(nullptr, titleBarGeometry.height))
					{
						const ImVec2 origin = ImGui::GetWindowPos();
						ImDrawList* drawList = ImGui::GetWindowDrawList();
						entryTitleDraw=drawList;
						// Solid 用主题底色铺满 caption；半透明材质下与侧栏、正文共用根窗口的同一层底色，
						// 仅开屏期间与正文遮罩同色同不透明度。开屏状态在本帧稍后才推进，先占位，
						// 帧末按遮罩颜色回填顶点，避免首帧标题栏透出遮罩下的画面。
						captionMaskVertices={ drawList->VtxBuffer.Size, drawList->VtxBuffer.Size };
						drawList->AddRectFilled(origin,
							{ origin.x + ImGui::GetWindowSize().x, origin.y + titleBarGeometry.height },
							Design::PaletteForTheme(Design::IsDarkMode()).appBase);
						if (transparentBackdrop) captionMaskVertices.second=drawList->VtxBuffer.Size;
						const bool active = settingWindowActive.load(memory_order_acquire);
						const ImRect iconBounds = ToImRect(titleBarGeometry.icon, origin);
						if (TextureSettingSign[0])
						{
							drawList->AddImage((ImTextureID)(intptr_t)TextureSettingSign[0],
								iconBounds.Min, iconBounds.Max, { 0.0F, 0.0F }, { 1.0F, 1.0F },
								IM_COL32(255, 255, 255, active ? 255 : 140));
						}

						ImFluent::PushFont(ImFluentTextStyle_Caption);
						const float titleLeft = titleBarGeometry.icon.right
							+ Inkeys::UI::Setting::TitleBarContentSpacingDip * settingGlobalScale;
						const ImVec4 titleClip{ origin.x + titleLeft, origin.y,
							origin.x + titleBarGeometry.identity.right,
							origin.y + titleBarGeometry.height };
						const ImU32 titleColor = SettingChromeColor(
							ImFluentCol_TextPrimary, active ? 1.0F : 0.55F);
						if (titleBarGeometry.identity.right > titleLeft)
							drawList->AddText(ImGui::GetFont(), ImGui::GetFontSize(),
								{ origin.x + titleLeft,
									origin.y + (titleBarGeometry.height - ImGui::GetFontSize()) * 0.5F },
								titleColor, titleText.c_str(), nullptr, 0.0F, &titleClip);
						ImFluent::PopFont();

						// 五个业务控件从首帧绘制，动画结束前及取消帧禁止悬停、激活和快捷键。
						ImGui::PushStyleVar(ImGuiStyleVar_DisabledAlpha, 1.0F);
						ImGui::BeginDisabled(blockTitleInput);
						if (titleBarGeometry.search.Width() > 0.0F)
						{
							const auto bounds = ToImRect(titleBarGeometry.search, origin);
							ImGui::SetCursorScreenPos(bounds.Min);
							ImGui::SetNextItemWidth(bounds.GetWidth());
							const bool focus = !blockTitleInput && active && !ImGui::GetTopMostPopupModal()
								&& ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_F, ImGuiInputFlags_RouteGlobal);
							search.conditions.edgeLighting = Experimental.Inkeys3.EdgeLightingEnable;
							search.conditions.animation = Experimental.Inkeys3.AnimationEnable;
							search.conditions.statusIndicator = Inkeys::config.Experimental.Inkeys3.UI3.StatusIndicator.Enable;
							search.conditions.startupPreview = Experimental.Inkeys3.StartupPreviewPreferenceState.ConfiguredEnabled();
							Design::BindTextFonts(ImFontDesignMain, ImFontDesignStrong);
							if (search.Draw(focus) && search.pending.kind != SettingSearch::Target::Kind::Sidebar)
								applyTarget(search.pending);
							Design::BindTextFonts(ImFontMain, ImFontStrong);
						}

						{
							if (titleBarGeometry.versionVisible)
							{
								const ImRect versionBounds = ToImRect(titleBarGeometry.version, origin);
								ImGui::SetCursorScreenPos(versionBounds.Min);
								if (ImGui::InvisibleButton("##setting-titlebar-version",
									versionBounds.GetSize()))
								{
									// RightHeader 版本入口与导航中的“软件版本”复用同一路由。
									settingTab = settingTabEnum::tab6;
								}
								const bool versionHovered = ImGui::IsItemHovered();
								const bool versionHeld = ImGui::IsItemActive();
								if (versionHovered)
								{
									const float insetY = 4.0F * settingGlobalScale;
									drawList->AddRectFilled(
										{ versionBounds.Min.x, versionBounds.Min.y + insetY },
										{ versionBounds.Max.x, versionBounds.Max.y - insetY },
										SettingChromeColor(versionHeld
											? ImFluentCol_SubtleFillTertiary
											: ImFluentCol_SubtleFillSecondary),
										4.0F * settingGlobalScale);
								}
								ImFluent::PushFont(ImFluentTextStyle_Caption);
								const ImVec2 versionSize = ImGui::CalcTextSize(versionLabel.c_str());
								drawList->AddText({
									versionBounds.Min.x + (versionBounds.GetWidth() - versionSize.x) * 0.5F,
									versionBounds.Min.y + (versionBounds.GetHeight() - versionSize.y) * 0.5F },
									SettingChromeColor(ImFluentCol_TextPrimary,
										active ? 1.0F : 0.55F), versionLabel.c_str());
								ImFluent::PopFont();
							}

							const ImRect themeBounds = ToImRect(titleBarGeometry.themeToggle, origin);
							ImGui::SetCursorScreenPos(themeBounds.Min);
							if (ImGui::InvisibleButton("##setting-theme-toggle", themeBounds.GetSize(),
								ImGuiButtonFlags_EnableNav))
							{
								Inkeys::config.UI.Setting.DarkMode = !Design::IsDarkMode();
								QueueConfigWrite();
								// 下一帧先换色，再 PushFluentStyle；主题切换不重建 atlas/device。
								settingThemeSerial.fetch_add(1, memory_order_release);
								Inkeys::UI::RenderPipeline::Request(Inkeys::UI::RenderPipeline::Client::Settings);
							}
							if (ImGui::IsItemHovered())
							{
								const float inset = 4.0F * settingGlobalScale;
								drawList->AddRectFilled({ themeBounds.Min.x, themeBounds.Min.y + inset },
									{ themeBounds.Max.x, themeBounds.Max.y - inset },
									SettingChromeColor(ImGui::IsItemActive()
										? ImFluentCol_SubtleFillTertiary : ImFluentCol_SubtleFillSecondary), inset);
							}
							ImFluent::DrawIcon(Design::IsDarkMode() ? "\uf8a1" : "\uf87d",
								themeBounds.Min, themeBounds.Max, Design::NavigationGlyphSize,
								SettingChromeColor(ImFluentCol_TextPrimary, active ? 1.0F : 0.55F));

							if (Design::RenderFeedbackButton(titleBarGeometry.feedback, destination.page == Design::PageId::Feedback,
								navigationState, active ? 1.0F : 0.55F)) navigateTo({ Design::PageId::Feedback });

							if (Design::RenderDebugButton(titleBarGeometry.debug, destination.page == Design::PageId::Debug,
								navigationState, active ? 1.0F : 0.55F)) navigateTo({ Design::PageId::Debug });
						}
						ImGui::EndDisabled();
						ImGui::PopStyleVar();

						ImFluent::PushFont(ImFluentTextStyle_Body);
						RenderSettingCaptionButton(drawList, setting_window, origin,
							titleBarGeometry.minimize, "\uebd1", false, active);
						RenderSettingCaptionButton(drawList, setting_window, origin,
							titleBarGeometry.maximize,
							IsZoomed(setting_window) ? "\uf78c" : "\ueb76",
							false, active);
						RenderSettingCaptionButton(drawList, setting_window, origin,
							titleBarGeometry.close, "\uf36a", true, active);
						ImFluent::PopFont();
						ImFluent::EndTitleBar();
					}
				}

				// 内容与导航单独排布；窄窗覆盖展开不改变正文宽度及其滚动位置。
				synchronizeDestination();
				const auto requestedDestination = destination;
				const int requestedTab = settingTab, requestedPlugin = settingPlugInTab;
				const auto requestedDrawing = drawingSubpage;
				const int requestedSubpage = currentSubpage();
				const auto displayedRoute = pageTransition.Resolve({settingTab, requestedSubpage},
					navigationDelta, Experimental.Inkeys3.AnimationEnable, Experimental.Inkeys3.AnimationSpeedRate,
					resetHomeScroll || openAction != Design::SettingOpenNavigation::Action::None
					|| homeMotion.EntryActive() || homeMotion.entry == Design::HomeMotionState::Entry::Pending);
				const bool holdingPage = pageTransition.Holding();
				if (holdingPage)
				{
					// 淡出期间只替换正文绘制路由，导航仍保留最新目标和未活动的子页状态。
					settingTab = displayedRoute.page;
					destination = Design::DestinationForPage(settingTab);
					if (destination.page == Design::PageId::Plugins) settingPlugInTab = displayedRoute.subpage;
					else if (destination.page == Design::PageId::Draw)
					{
						destination.section = static_cast<Design::Section>(displayedRoute.subpage >> 4);
						drawingSubpage = static_cast<Design::DrawingSubpage>(displayedRoute.subpage & 15);
					}
					else destination.section = static_cast<Design::Section>(displayedRoute.subpage);
					destination = Design::NormalizeDestination(destination);
				}
				if (holdingPage) Design::SuppressDepartingPageInput(pageMotion);
				bool blockContentInput = navigationState.BlockContentInput();
				std::uint64_t entryFontSerial;
				{
					lock_guard stateLock(settingStateMutex);
					entryFontSerial=settingSessionState.FontRebuildSerial();
				}
				blockContentInput|=entryInputBlock;
				const auto& contentGeometry = shellGeometry.content;
				const auto entryKey=Design::MakeHomeEntryFrameKey(
					{Widgets::Dip(contentGeometry.left),Widgets::Dip(contentGeometry.top),
					Widgets::Dip(contentGeometry.right),Widgets::Dip(contentGeometry.bottom)},
					Widgets::Dip(shellGeometry.gutter),settingSessionEpoch,entryFontSerial,SelectLanguage,
					ImFontDesignMain,ImFontDesignStrong,ImFontDesignIcons,
					static_cast<int>(entryBackdrop));
				submissionKey.output=entryKey; submissionKey.showSerial=showSerial; submissionKey.hideSerial=hideSerial;
				submissionKey.themeSerial=settingConsumedThemeSerial;
				settingHomeEntryCache.Validate(homeMotion,entryKey);
				const bool skipEntryBackground=Design::BeginHomeEntryFrame(homeMotion,entryKey,
					!blockContentInput && !navigationState.flyoutOpen
					&& !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId|ImGuiPopupFlags_AnyPopupLevel));
				const int pageSubpage = currentSubpage();
				const auto pageRoute = (static_cast<std::uint64_t>(settingTab) << 32)
					| static_cast<std::uint32_t>(pageSubpage);
				// 真正导航才重播；字标开屏复用原快照，不在结束后追加一轮页面动画。
				Design::ConfigurePageMotion(pageMotion, pageRoute,
					homeMotion.EntryActive() || homeMotion.entry == Design::HomeMotionState::Entry::Pending, resetHomeScroll, I18n::revision(), holdingPage);
				// 写完后捕获真实无字标页；渐退/归位复用 GPU 像素，终态前才恢复 child 排布。
				if (!skipEntryBackground)
				{
				ImGui::SetCursorPos({ Widgets::Dip(contentGeometry.left), Widgets::Dip(contentGeometry.top) });
				// 正文与侧栏同底（WinUI NavigationView 样式），只有带描边的卡片浮在其上；
				// 半透明材质与不透明回退都由根窗口 AppBase 统一铺底，正文 child 不再另铺 PageSurface。
				ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
				ImGui::PushStyleVar(ImGuiStyleVar_DisabledAlpha, 1.0F);
				ImGui::BeginDisabled(blockContentInput);
				ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
					{ Widgets::Dip(shellGeometry.gutter), Widgets::Dip(28.0F) });
				ImGui::PushID(settingTab);
				// 插件/绘制详情及通用子页各自保存滚动状态，标签翻译不参与窗口标识。
				ImGui::PushID(pageSubpage);
				Design::BeginScrollChild("##setting-content", { Widgets::Dip(contentGeometry.Width()), Widgets::Dip(contentGeometry.Height()) },
					ImGuiChildFlags_AlwaysUseWindowPadding,
					(blockContentInput || holdingPage) ? ImGuiWindowFlags_NoInputs : ImGuiWindowFlags_None,resetHomeScroll,
					homeMotion.home && (homeMotion.EntryActive() || homeMotion.entry==Design::HomeMotionState::Entry::Pending),
					true, Design::PageScrollbarAlpha(pageMotion) * pageTransition.Opacity(), &pageMotion);
				ImGuiWindow* contentWindow = ImGui::GetCurrentWindow();
				resetHomeScroll=false;
				const auto root=ImGui::GetMainViewport(); const auto clip=contentWindow->ClipRect;
				Design::ConfigureHomeEntryViewport(homeMotion,
					{root->Pos.x,root->Pos.y+Widgets::Dip(Inkeys::UI::Setting::TitleBarHeightDip),root->Pos.x+root->Size.x,root->Pos.y+root->Size.y},
					{clip.Min.x,clip.Min.y,clip.Max.x,clip.Max.y});
				ImGui::PopStyleVar();
				ImGui::PopStyleColor();
				Design::BeginPageMotion(pageMotion);
				// 所有设置页面共享校准字体；离开内容区后再恢复标题栏字体。
				Design::BindTextFonts(ImFontDesignMain, ImFontDesignStrong);
				ImFluent::PushFont(ImFluentTextStyle_Body);
				const float availablePageWidth = ImGui::GetContentRegionAvail().x;
				const float pageWidth = (std::min)(availablePageWidth,
					Widgets::Dip(Inkeys::UI::Setting::Design::PageMaximumWidth));
				const float pageOffset = max(0.0F, (availablePageWidth - pageWidth) * 0.5F);
				ImGui::SetCursorPosX(ImGui::GetCursorPosX() + pageOffset);
				(void)Design::BeginScrollChild("##setting-page-content", { pageWidth, 0.0F },
					ImGuiChildFlags_AutoResizeY);

				// 旧页面淡出时仍在提交原控件，只有目标页可消费此次定位。
				Design::RowLocator searchRow;
				// 整页目标没有行，等淡出结束后再让新页回到顶部。
				if (!holdingPage && search.pending.kind == SettingSearch::Target::Kind::Page)
				{
					if (search.pending.destination == destination) ImGui::SetScrollY(contentWindow, 0.0F);
					search.ClearTarget();
				}
				if (!holdingPage && search.pending.kind == SettingSearch::Target::Kind::Row && !search.pending.row.empty())
				{
					const auto& target = search.pending;
					if (target.destination != destination
						|| (destination.page == Design::PageId::Draw && target.drawing != drawingSubpage)
						|| (!target.plugin.empty() && target.plugin != settingThirdPartyPlugin)
						|| (!search.reveal && ImGui::GetTime() >= search.highlightUntil))
						search.ClearTarget();
					else
					{
						searchRow = { target.row.c_str(), contentWindow, search.reveal };
						searchRow.group = target.group;
						searchRow.highlightUntil = search.highlightUntil;
						Design::SetRowLocator(&searchRow);
					}
				}

				// 页面只提交内容与业务事件，尺寸及文本对齐由 Design 层负责。
				const bool sectionPage = destination.page == Design::PageId::Appearance || destination.page == Design::PageId::Window
					|| destination.page == Design::PageId::Keys || destination.page == Design::PageId::LogsConfig;
				// 外观、窗口与显示器、按键与快捷键、日志共用通用页的草稿与事件接线；配置页由独立业务分支承载。
				const int contentPage = destination.page == Design::PageId::LogsConfig
					&& destination.section == Design::Section::LogsConfiguration ? settingTabEnum::tabConfiguration
					: sectionPage ? settingTabEnum::tab2 : settingTab;
				if (contentPage != settingTabEnum::tab3 || drawingSubpage != Design::DrawingSubpage::PalmEraser)
				{
					commitPalmSliders();
					SubmitPalmTestFrame(nullptr);
				}
				if ((contentPage != settingTabEnum::tab3 || drawingSubpage != Design::DrawingSubpage::Cursor) &&
					cursorOpacitySavePending.exchange(false))
					QueueConfigWrite();
				auto related = Design::RelatedSetting::None;
				static const auto inputOsVersion = GetWindowsVersion();
				switch (contentPage)
				{
					// 主页
				case settingTabEnum::tab1:
				{
					using Inkeys::UI::Setting::Design::HomeAction;
					const string version = utf16ToUtf8(editionVersion);
					const auto action = Inkeys::UI::Setting::Design::RenderHome({
						(ImTextureID)(intptr_t)TextureSettingSign[4],
						static_cast<float>(max(1, settingSign[4].height)) / max(1, settingSign[4].width), version.c_str(),
						(ImTextureID)(intptr_t)TextureSettingSign[3], (ImTextureID)(intptr_t)TextureSettingSign[7],
						static_cast<float>(max(1, settingSign[7].height)) / max(1, settingSign[7].width) }, &homeMotion);
					switch (action)
					{
					case HomeAction::Appearance: navigateTo({ Design::PageId::Appearance, Design::Section::AppearanceTheme }); break;
					case HomeAction::Shortcuts: navigateTo({ Design::PageId::Keys }); break;
					case HomeAction::Draw: navigateTo({ Design::PageId::Draw, Design::Section::DrawInteraction }); drawingSubpage = Design::DrawingSubpage::Overview; break;
					case HomeAction::Plugins: settingTab = settingTabEnum::tab4; settingPlugInTab = settingPlugInTabEnum::tabPlug1; break;
					case HomeAction::General: navigateTo({ Design::PageId::General, Design::Section::Basic }); break;
					case HomeAction::Language: settingTab = settingTabEnum::Language; break;
					case HomeAction::Support: settingTab = settingTabEnum::tab8; break;
					case HomeAction::Version: settingTab = settingTabEnum::tab6; break;
					case HomeAction::TermsOfUse:
						ShellExecuteW(0, 0, I18n::isIdentifying(L"zh-CN") ? L"https://www.inkeys.top/tos/zh-cn.html" : L"https://www.inkeys.top/tos/en-us.html", 0, 0, SW_SHOW); break;
					case HomeAction::Website:
						ShellExecuteW(0, 0, I18n::isIdentifying(L"zh-CN") ? L"https://www.inkeys.top" : L"https://en.inkeys.top", 0, 0, SW_SHOW); break;
					case HomeAction::GitHub:
						ShellExecuteW(0, 0, L"https://github.com/Alan-CRL/Inkeys", 0, 0, SW_SHOW); break;
					case HomeAction::License:
						ShellExecuteW(0, 0, L"https://www.gnu.org/licenses/gpl-3.0.html", 0, 0, SW_SHOW); break;
					case HomeAction::GitCode:
						ShellExecuteW(0, 0, L"https://gitcode.com/alan16356/Inkeys", 0, 0, SW_SHOW); break;
					case HomeAction::Community:
						ShellExecuteW(0, 0, I18n::isIdentifying(L"zh-CN") ? L"https://qm.qq.com/cgi-bin/qm/qr?k=9V2l83dc0yP4UYeDF-NkTX0o7_TcYqlh&jump_from=webapi&authKey=LsLLUhb1KSzHYbc8k5nCQDqTtRcRUCEE3j+DdR9IgHaF/7JF7LLpY191hsiYEBz6" : L"https://github.com/Alan-CRL/Inkeys/discussions", 0, 0, SW_SHOW); break;
					case HomeAction::Bilibili:
						ShellExecuteW(0, 0, L"https://space.bilibili.com/1330313497", 0, 0, SW_SHOW); break;
					case HomeAction::Feedback: navigateTo({ Design::PageId::Feedback }); break;
					case HomeAction::Contact:
						ShellExecuteW(0, 0, L"mailto:alan-crl@foxmail.com", 0, 0, SW_SHOW); break;
					default: break;
					}
					break;
				}

				// 反馈入口共享同一页；二维码继续使用常驻会话的原始资源。
				case settingTabEnum::tabFeedback:
				{
					const auto action = Design::RenderFeedback((ImTextureID)(intptr_t)TextureSettingSign[7],
						static_cast<float>(max(1, settingSign[7].height)) / max(1, settingSign[7].width),
						(ImTextureID)(intptr_t)TextureSettingSign[11]);
					if (action == Design::FeedbackAction::Issues)
						ShellExecuteW(0, 0, L"https://github.com/Alan-CRL/Inkeys/issues", 0, 0, SW_SHOW);
					else if (action == Design::FeedbackAction::Questionnaire)
						ShellExecuteW(0, 0, L"https://www.wjx.cn/vm/mqNTTRL.aspx#", 0, 0, SW_SHOW);
					else if (action == Design::FeedbackAction::Community)
						ShellExecuteW(0, 0, I18n::isIdentifying(L"zh-CN") ? L"https://qm.qq.com/cgi-bin/qm/qr?k=9V2l83dc0yP4UYeDF-NkTX0o7_TcYqlh&jump_from=webapi&authKey=LsLLUhb1KSzHYbc8k5nCQDqTtRcRUCEE3j+DdR9IgHaF/7JF7LLpY191hsiYEBz6" : L"https://github.com/Alan-CRL/Inkeys/discussions", 0, 0, SW_SHOW);
					else if (action == Design::FeedbackAction::Contact)
						ShellExecuteW(0, 0, L"mailto:alan-crl@foxmail.com", 0, 0, SW_SHOW);
					break;
				}

				// 语言
				case settingTabEnum::Language:
				{
					Design::PageHeader(IA(I18nKey.SettingsUI.Language.N).c_str());
					Design::SectionHeader(IA(I18nKey.SettingsUI.Language.UI.N).c_str());

					{
						vector<string> languages;
						languages.reserve(Inkeys::Localization::Locales.size());
						for (const int index : Inkeys::Localization::DisplayOrder)
							languages.emplace_back(Inkeys::Localization::NativeLabel(Inkeys::Localization::Locales[index]));
						SelectLanguage = settingPendingLanguage >= 0 ? settingPendingLanguage : Inkeys::config.Application.Language.load();
						// Combo 行号只用于展示，发布和保存仍使用稳定的语言索引。
						int displayLanguage = Inkeys::Localization::DisplayIndexForLocale(SelectLanguage);
						const int previousLanguage = displayLanguage;
						if (Design::ComboRow(SettingRows::LanguageUi.id,
							IA(SettingRows::LanguageUi.title).c_str(),
							IA(SettingRows::LanguageUi.description).c_str(), "\uf45a",
							displayLanguage, languages)
							&& previousLanguage != displayLanguage)
						{
							settingPendingLanguage = Inkeys::Localization::LocaleIndexForDisplay(displayLanguage);
						}
					}
					// 仅跟随已发布的语言，候选字体加载失败时海报保持原样。
					Design::RenderLanguagePoster(Inkeys::Localization::IndexForSystemLanguage(I18n::languageId()));
					break;
				}
				// 配置保存
				case settingTabEnum::tabConfiguration:
				{
					Design::PageHeader(IA(I18nKey.SettingsUI.Design.LogsConfiguration).c_str());
					Design::SectionHeader(IA(I18nKey.SettingsUI.Configuration.Clean.N).c_str());

					{
						bool autoClean = Inkeys::config.Config.AutoClean;
						if (Design::ToggleRow(SettingRows::ConfigurationClean.id,
							IA(SettingRows::ConfigurationClean.title).c_str(),
							IA(SettingRows::ConfigurationClean.description).c_str(), "\uf34c",
							autoClean, IA(I18nKey.SettingsUI.Configuration.Clean.EnableNote).c_str()))
						{
							Inkeys::config.Config.AutoClean = autoClean;
							QueueConfigWrite();
						}
					}
					break;
				}
				// 软件版本
				case settingTabEnum::tab6:
				{
					Design::PageHeader(IA(I18nKey.SettingsUI.Version.N).c_str());
					Design::PageContentStart();
					{
						// 原固定底栏的状态和动作移到版本页，仍使用发布版状态机和 FIFO。
						using enum AutomaticUpdateStateEnum;
						const auto updateState = AutomaticUpdateState;
						const char* statusKey = I18nKey.SettingsUI.Update.NotStarted;
						ImFluentInfoSeverity severity = ImFluentInfoSeverity_Informational;
						bool manualDownload = false;
						switch (updateState)
						{
						case UpdateNotStarted: severity = ImFluentInfoSeverity_Warning; manualDownload = true; break;
						case UpdateObtainInformation: statusKey = I18nKey.SettingsUI.Update.ObtainInformation; manualDownload = true; break;
						case UpdateInformationFail: statusKey = I18nKey.SettingsUI.Update.InformationFail; severity = ImFluentInfoSeverity_Critical; manualDownload = true; break;
						case UpdateInformationDamage: statusKey = I18nKey.SettingsUI.Update.InformationDamage; severity = ImFluentInfoSeverity_Critical; manualDownload = true; break;
						case UpdateInformationUnStandardized: statusKey = I18nKey.SettingsUI.Update.InformationUnStandardized; severity = ImFluentInfoSeverity_Critical; manualDownload = true; break;
						case UpdateDownloading: statusKey = I18nKey.SettingsUI.Update.Downloading; break;
						case UpdateDownloadFail: statusKey = I18nKey.SettingsUI.Update.DownloadFail; severity = ImFluentInfoSeverity_Critical; manualDownload = true; break;
						case UpdateDownloadDamage: statusKey = I18nKey.SettingsUI.Update.DownloadDamage; severity = ImFluentInfoSeverity_Critical; manualDownload = true; break;
						case UpdateRestart: statusKey = I18nKey.SettingsUI.Update.Restart; break;
						case UpdateLatest: statusKey = I18nKey.SettingsUI.Update.Latest; severity = ImFluentInfoSeverity_Success; break;
						case UpdateNewer: statusKey = I18nKey.SettingsUI.Update.Newer; severity = ImFluentInfoSeverity_Success; break;
						case UpdateNew: statusKey = I18nKey.SettingsUI.Update.New; severity = ImFluentInfoSeverity_Warning; break;
						}
						string status = IA(statusKey);
						if (updateState == UpdateDownloading)
						{
							try { status = vformat(status, make_format_args(downloadLine)); }
							catch (...) {}
							const double downloaded = static_cast<double>(downloadNewProgramState.downloadedSize.load());
							const double size = static_cast<double>(downloadNewProgramState.fileSize.load());
							if (size > 0.0 && downloaded <= size) status += format(" {:.1f}%", downloaded / size * 100.0);
						}
						if (updateState == UpdateLatest || updateState == UpdateNewer)
						{
							const string channel = GetUpdateChannel();
							const char* channelKey = channel == "LTS" ? I18nKey.SettingsUI.Update.Channel.LTS
								: channel == "Insider" ? I18nKey.SettingsUI.Update.Channel.Insider
								: channel == "Dev" ? I18nKey.SettingsUI.Update.Channel.Dev
								: channel == "Canary" ? I18nKey.SettingsUI.Update.Channel.Canary : I18nKey.SettingsUI.Update.Channel.Other;
							status += " (" + IA(channelKey) + ")";
						}
						const auto unavailableInformation = [&]
						{
							QueueInformation(I18n::getWOr(I18nKey.Dialogs.UpdateModuleUnavailable.Body,
								L"The automatic update module is not active, which indicates that this is not an official release.\nGo to Software Version and select Repair Software."));
						};
						Design::Notice("##update-status", IA(I18nKey.SettingsUI.Version.StatusTitle).c_str(), status.c_str(), severity);
						const string check = IA(I18nKey.SettingsUI.Update.Check);
						const string manual = IA(I18nKey.SettingsUI.Update.ManualDownload);
						if (updateState == UpdateNotStarted)
						{
							const int action = Design::ButtonGroupRow(SettingRows::UpdateActions.id, IA(SettingRows::UpdateActions.title).c_str(),
								nullptr, "\uf190", { { "repair", IA(I18nKey.SettingsUI.Update.Repair) }, { "manual", manual }, { "check", check } });
							if (action == 0 || action == 2) unavailableInformation();
							else if (action == 1) ShellExecuteW(0, 0, L"https://www.inkeys.top/", 0, 0, SW_SHOW);
						}
						else if (manualDownload)
						{
							const int action = Design::ButtonGroupRow(SettingRows::UpdateActions.id, IA(SettingRows::UpdateActions.title).c_str(),
								nullptr, "\uf190", { { "manual", manual }, { "check", check } });
							if (action == 0) ShellExecuteW(0, 0, L"https://www.inkeys.top/", 0, 0, SW_SHOW);
							else if (action == 1) AutomaticUpdateState = UpdateObtainInformation;
						}
						else if (updateState == UpdateNew)
						{
							const int action = Design::ButtonGroupRow(SettingRows::UpdateActions.id, IA(SettingRows::UpdateActions.title).c_str(),
								nullptr, "\uf190", { { "update", IA(I18nKey.SettingsUI.Update.UpdateNow), true }, { "check", check } });
							if (action >= 0)
							{
								if (action == 0) mandatoryUpdate = true;
								AutomaticUpdateState = UpdateObtainInformation;
							}
						}
						else if (Design::ButtonRow(SettingRows::UpdateActions.id, check.c_str(), nullptr, "\uf190", check.c_str()))
							AutomaticUpdateState = UpdateObtainInformation;
					}
					// 更新状态/动作始终位于页首，版本信息使用同一蓝色说明块。
					wstring versionText;
					versionText += IW(I18nKey.SettingsUI.Version.Info.ReleaseVersion) + L" "
						+ editionVersion + L"(" + editionDate + L")\n";
					versionText += IW(I18nKey.SettingsUI.Version.Info.ReleaseDate) + L" " + buildTime + L"\n";
					versionText += IW(I18nKey.SettingsUI.Version.Info.ReleaseArch) + L" "
						+ programArchitecture + L" | " + targetArchitecture + L"\n";
					versionText += IW(I18nKey.SettingsUI.Version.Update.Channel.N) + L" "
						+ utf8ToUtf16(GetUpdateChannel()) + L"\n";
				#ifdef IDT_RELEASE
					versionText += IW(I18nKey.SettingsUI.Version.Info.ReleaseTag);
				#else
					versionText += IW(I18nKey.SettingsUI.Version.Info.DebugTag);
				#endif
					versionText += L"\n" + IW(settingCICD.url.empty()
						? I18nKey.SettingsUI.Version.Info.ManualBuild : I18nKey.SettingsUI.Version.Info.AutoBuild);
					if (Design::Notice("##version-info", IA(I18nKey.SettingsUI.Version.N).c_str(),
						utf16ToUtf8(versionText).c_str(), ImFluentInfoSeverity_Informational,
						settingCICD.url.empty() ? nullptr : IA(I18nKey.SettingsUI.Version.Info.CICDInfo).c_str()))
						settingTab = settingTabEnum::tabCICD;

					if (Design::ConditionalBlock block{"##version-manual-visibility",
						AutomaticUpdateState == AutomaticUpdateStateEnum::UpdateNew}; block)
					{
						if (Design::ButtonRow(SettingRows::VersionManualUpdate.id, IA(SettingRows::VersionManualUpdate.title).c_str(),
								nullptr, "\uf190", IA(I18nKey.SettingsUI.Version.ManualUpdate.ManualUpdate).c_str()))
						{
							mandatoryUpdate = true;
							AutomaticUpdateState = AutomaticUpdateStateEnum::UpdateObtainInformation;
						}
					}
					if (Design::ConditionalBlock block{"##version-architecture-visibility", inconsistentArchitecture}; block)
					{
						Design::Notice("##version-architecture-warning",
							IA(I18nKey.SettingsUI.Version.N).c_str(),
							IA(I18nKey.SettingsUI.Version.VersionTip).c_str(),
							ImFluentInfoSeverity_Warning);
					}

					Design::SectionHeader(
						IA(I18nKey.SettingsUI.Version.UserInfo.N).c_str());
					const string userIdDescription = IA(I18nKey.SettingsUI.Version.UserInfo.UserId)
						+ " " + utf16ToUtf8(userId);
					{
						if (Design::ButtonRow(SettingRows::VersionUserId.id,
							IA(SettingRows::VersionUserId.title).c_str(),
							userIdDescription.c_str(), "\uf32b",
							IA(I18nKey.Operate.Copy).c_str()))
						{
							OpenClipboard(nullptr);
							EmptyClipboard();
							const size_t size = (userId.length() + 1) * sizeof(wchar_t);
							HGLOBAL hGlobal = GlobalAlloc(GMEM_MOVEABLE, size);
							if (hGlobal)
							{
								wchar_t* destination = static_cast<wchar_t*>(GlobalLock(hGlobal));
								if (destination)
								{
									wcscpy_s(destination, userId.length() + 1, userId.c_str());
									GlobalUnlock(hGlobal);
									SetClipboardData(CF_UNICODETEXT, hGlobal);
								}
								else
								{
									GlobalFree(hGlobal);
								}
							}
							CloseClipboard();
						}
					}

					Design::SectionHeader(IA(I18nKey.SettingsUI.Version.Repair.N).c_str());
					{
						if (Design::ButtonRow(SettingRows::VersionRepair.id,
							IA(SettingRows::VersionRepair.title).c_str(),
							IA(SettingRows::VersionRepair.description).c_str(), "\uee86",
							IA(I18nKey.Operate.Repair).c_str()))
						{
							if (EnableFixWithChangeArchitecture)
							{
								if (targetArchitecture == L"win64") SetUpdateArchitecture("win64");
								else if (targetArchitecture == L"arm64") SetUpdateArchitecture("arm64");
								else SetUpdateArchitecture("win32");
								QueueConfigWrite();
							}
							mandatoryUpdate = true;
							if (AutomaticUpdateState == AutomaticUpdateStateEnum::UpdateNotStarted)
								QueueAutomaticUpdate();
							else
								AutomaticUpdateState = AutomaticUpdateStateEnum::UpdateObtainInformation;
						}
					}
					{
						Design::ToggleRow(SettingRows::VersionRepairArchitecture.id,
							IA(SettingRows::VersionRepairArchitecture.title).c_str(),
							nullptr, "\uf462",
							EnableFixWithChangeArchitecture);
					}

					Design::SectionHeader(IA(I18nKey.SettingsUI.Version.Update.N).c_str());
					{
						const bool previousAutoUpdate = EnableAutoUpdate;
						Design::ToggleRow(SettingRows::VersionAutoUpdate.id,
							IA(SettingRows::VersionAutoUpdate.title).c_str(),
							nullptr, "\uf190",
							EnableAutoUpdate);
						if (previousAutoUpdate != EnableAutoUpdate)
						{
							if (!EnableAutoUpdate
								&& AutomaticUpdateState == AutomaticUpdateStateEnum::UpdateRestart)
							{
								SettingBusinessCommand command;
								command.kind = SettingBusinessKind::ClearInstallerAndSetAutoUpdate;
								command.flag = EnableAutoUpdate;
								QueueBusiness(std::move(command));
								AutomaticUpdateState = AutomaticUpdateStateEnum::UpdateObtainInformation;
							}
							else
							{
								SetEnableAutoUpdate(EnableAutoUpdate);
								QueueConfigWrite();
								if (EnableAutoUpdate
									&& AutomaticUpdateState == AutomaticUpdateStateEnum::UpdateNew)
									AutomaticUpdateState = AutomaticUpdateStateEnum::UpdateObtainInformation;
							}
						}
					}
					Design::Notice("##version-channel-notice",
						IA(I18nKey.SettingsUI.Version.Update.Channel.N).c_str(),
						IA(I18nKey.SettingsUI.Version.Update.ChannelTip).c_str(),
						ImFluentInfoSeverity_Informational);
					{
						vector<string> channels{
							IA(I18nKey.SettingsUI.Version.Update.Channel.LTS),
							IA(I18nKey.SettingsUI.Version.Update.Channel.Insider),
							IA(I18nKey.SettingsUI.Version.Update.Channel.Canary)
						};
						const string currentChannel = GetUpdateChannel();
						int channelIndex = currentChannel == "Insider" ? 1
							: (currentChannel == "Canary" ? 2 : 0);
						const int previousChannelIndex = channelIndex;
						if (Design::ComboRow(SettingRows::VersionUpdateChannel.id,
							IA(SettingRows::VersionUpdateChannel.title).c_str(),
							nullptr, "\uf6a9",
							channelIndex, channels) && previousChannelIndex != channelIndex)
						{
							const string selectedChannel = channelIndex == 1 ? "Insider"
								: (channelIndex == 2 ? "Canary" : "LTS");
							if (selectedChannel != currentChannel)
							{
								if (AutomaticUpdateState == AutomaticUpdateStateEnum::UpdateRestart)
								{
									SettingBusinessCommand command;
									command.kind = SettingBusinessKind::ClearInstallerAndSetChannel;
									command.value = selectedChannel;
									QueueBusiness(std::move(command));
									AutomaticUpdateState = AutomaticUpdateStateEnum::UpdateObtainInformation;
								}
								else
								{
									SetUpdateChannel(selectedChannel);
									QueueConfigWrite();
									if (AutomaticUpdateState != AutomaticUpdateStateEnum::UpdateNotStarted)
										AutomaticUpdateState = AutomaticUpdateStateEnum::UpdateObtainInformation;
								}
							}
						}
					}
					{
						vector<string> architectures{
							IA(I18nKey.SettingsUI.Version.Update.Arch.K_64),
							IA(I18nKey.SettingsUI.Version.Update.Arch.K_32),
							IA(I18nKey.SettingsUI.Version.Update.Arch.Arm64)
						};
						const string currentArchitecture = GetUpdateArchitecture();
						int architectureIndex = currentArchitecture == "win64" ? 0
							: (currentArchitecture == "arm64" ? 2 : 1);
						const int previousArchitectureIndex = architectureIndex;
						if (Design::ComboRow(SettingRows::VersionUpdateArchitecture.id,
							IA(SettingRows::VersionUpdateArchitecture.title).c_str(),
							IA(SettingRows::VersionUpdateArchitecture.description).c_str(), "\uf462",
							architectureIndex, architectures)
							&& previousArchitectureIndex != architectureIndex)
						{
							const string selectedArchitecture = architectureIndex == 0 ? "win64"
								: (architectureIndex == 2 ? "arm64" : "win32");
							if (selectedArchitecture != currentArchitecture)
							{
								if (AutomaticUpdateState == AutomaticUpdateStateEnum::UpdateRestart)
								{
									SettingBusinessCommand command;
									command.kind = SettingBusinessKind::ClearInstallerAndSetArchitecture;
									command.value = selectedArchitecture;
									QueueBusiness(std::move(command));
									AutomaticUpdateState = AutomaticUpdateStateEnum::UpdateObtainInformation;
								}
								else
								{
									SetUpdateArchitecture(selectedArchitecture);
									QueueConfigWrite();
									if (AutomaticUpdateState != AutomaticUpdateStateEnum::UpdateNotStarted)
										AutomaticUpdateState = AutomaticUpdateStateEnum::UpdateObtainInformation;
								}
							}
						}
					}
					break;
				}

				// CI/CD 构建详情
				case settingTabEnum::tabCICD:
				{
					if (Design::IconButton("##cicd-back", "\uf15b"))
						settingTab = settingTabEnum::tab6;
					Design::PageHeader(IA(I18nKey.SettingsUI.CICD.N).c_str(), "CI/CD");
					Design::PageContentStart();

					const auto action = Design::RenderCicdDetails({
						utf16ToUtf8(settingCICD.url), utf16ToUtf8(settingCICD.repoUrl),
						utf16ToUtf8(settingCICD.branch), utf16ToUtf8(settingCICD.submitter),
						utf16ToUtf8(settingCICD.buildTime), utf16ToUtf8(settingCICD.buildOS),
						utf16ToUtf8(settingCICD.buildOSVersion), utf16ToUtf8(settingCICD.buildRunnerImageOS),
						utf16ToUtf8(settingCICD.buildRunnerImageVersion), utf16ToUtf8(settingCICD.msBuildVersion) });
					if (action == Design::CicdAction::Run)
						ShellExecuteW(nullptr, nullptr, settingCICD.url.c_str(), nullptr, nullptr, SW_SHOW);
					else if (action == Design::CicdAction::Repository)
						ShellExecuteW(nullptr, nullptr, settingCICD.repoUrl.c_str(), nullptr, nullptr, SW_SHOW);
					break;
				}

				// ---------------------

				// 常规
				case settingTabEnum::tab2:
				{
					Inkeys::UI::Setting::Design::GeneralDraft draft{
						Inkeys::config.Application.StartUp.load(), BarZoom, Experimental.Inkeys3.EdgeLightingEnable,
						Inkeys::config.UI.TopSleepTime.load(), Inkeys::config.UI.Bar.RightClickClose.load(),
						std::clamp(Inkeys::config.Application.TeachingSafetyMode.load(), 0, 2),
						Experimental.Inkeys3.StartupPreviewPreferenceState.ConfiguredEnabled(),
						Experimental.Inkeys3.AnimationEnable, Experimental.Inkeys3.AnimationSpeedRate,
						Experimental.Inkeys3.DynamicEdgeLighting,
						// 按 GeneralDraft 字段顺序位置初始化：桌面画布非全屏位于启动位置之前，缺位会让后续字段整体错位。
						Inkeys::config.UI.DesktopCanvasNonFullscreen.load(),
						static_cast<int>(Inkeys::UI::NormalizeStartupPlacement(Inkeys::config.UI.Bar.StartupPlacement.load())),
						std::clamp(Inkeys::config.UI.Bar.UseTaskbarHeightAsScaleBase.load(), 0, 2) };
					draft.settingEntryAnimation = Inkeys::config.UI.Setting.EntryAnimation;
					draft.crashRecoverInk = Inkeys::config.Application.CrashRecoverInk;
					draft.startupEffect = static_cast<int>(Inkeys::UI::NormalizeStartupPreviewEffect(
						Inkeys::config.Experimental.Inkeys3.UI3.StartupPreview.Effect.load()));
					draft.allowMultipleInstances = Inkeys::config.Config.AllowMultipleInstances;
					draft.desktopCanvasNonFullscreen = Inkeys::config.UI.DesktopCanvasNonFullscreen;
					{
						auto& status = Inkeys::config.Experimental.Inkeys3.UI3.StatusIndicator;
						draft.statusIndicator = status.Enable;
						draft.statusIndicatorTypes = { static_cast<bool>(status.PptSlideshow),
							static_cast<bool>(status.SuperTop), static_cast<bool>(status.NewVersion) };
						using Inkeys::UI::Bar::NormalizeBarWorkspaceAutoDockMask;
						const auto& workspace = Inkeys::config.UI.Bar.Workspace;
						draft.pptDockMask = NormalizeBarWorkspaceAutoDockMask(workspace.Ppt.AutoDockMask.load());
						draft.pptDockDirection = std::clamp(workspace.Ppt.Direction.load(), 0, 2);
					}
					draft.themeMode = ThemeMode - Inkeys::ThemeModeDark;
					draft.sizeMode = SizeMode;
					draft.settingThemeMode = Inkeys::config.UI.Setting.DarkMode ? 0 : 1;
					draft.settingBackdropBlur = std::clamp(Inkeys::config.UI.Setting.BackdropBlur.load(), 0, 2);
					// 背景未自定义时显示当前主栏主题的默认值；内容透明度直接显示保存值。
					draft.backgroundOpacityDefault = static_cast<float>(GetThemeDefaultResidentBackgroundOpacity(
						Inkeys::ThemeModeUsesDarkStyle(ThemeMode)));
					draft.backgroundOpacity = BackgroundOpacity == Inkeys::ResidentBackgroundOpacityThemeDefault
						? draft.backgroundOpacityDefault : static_cast<float>(BackgroundOpacity) / 100.0F;
					draft.contentOpacity = static_cast<float>(ContentOpacity) / 100.0F;
					// 每帧冻结本页偏好，页面只产出事件，运行时通知仍留在既有 FIFO 业务域。
					draft.selectMode = GetSelectAndClickThroughMode();
					// 后台可同步设备模式，每帧读取原子值，不能沿用常驻会话的旧草稿。
					draft.paintDevice = std::clamp(Inkeys::config.Drawing.PaintDevice.load(), 0, 1);
					const int iconOrder = Inkeys::config.UI.Bar.IconOrder.load();
					const int expansionDirection = Inkeys::config.UI.Bar.ExpandDirectionAdjustment.load();
					draft.iconOrder = iconOrder >= 0 && iconOrder < 4 ? iconOrder : 0;
					draft.expansionDirection = expansionDirection >= 0 && expansionDirection < 2 ? expansionDirection : 1;
					auto& policies = Inkeys::config.UI.Bar.AutoCollapse;
					IdtAtomic<int>* collapsePreferences[]{ &policies.Drawing, &policies.Erasing, &policies.Dragging, &policies.OutsideClick };
					for (int item = 0; item < 4; ++item)
					{
						const int stored = collapsePreferences[item]->load();
						draft.autoCollapse[item] = stored >= 0 && stored <= 2 ? stored : (item == 0 ? 1 : 0);
					}
					auto& shortcuts = Inkeys::config.Input.Shortcuts;
					IdtAtomic<bool>* shortcutPreferences[]{ &shortcuts.ToggleAnnotation, &shortcuts.Undo, &shortcuts.RedoY,
						&shortcuts.RedoShiftZ, &shortcuts.Clear, &shortcuts.Freeze };
					for (int item = 0; item < 6; ++item) draft.shortcuts[item] = shortcutPreferences[item]->load();
					if (destination.page == Design::PageId::Keys)
					{
						const auto shortcutStatus = Inkeys::Input::KeyboardShortcuts::GetStatus();
						string globalStatus = !shortcutStatus.running ? IA(I18nKey.SettingsUI.HotKey.NotRunning)
							: !shortcuts.ToggleAnnotation.load() ? (shortcutStatus.hotkeyRegistered
								? (shortcutStatus.hotkeyError ? IA(I18nKey.SettingsUI.HotKey.UnregisterFailed) : IA(I18nKey.SettingsUI.HotKey.Disabling))
								: IA(I18nKey.SettingsUI.HotKey.Disabled))
							: shortcutStatus.hotkeyRegistered ? IA(I18nKey.SettingsUI.HotKey.Registered)
							: shortcutStatus.hotkeyError ? IA(I18nKey.SettingsUI.HotKey.RegisterFailed) : IA(I18nKey.SettingsUI.HotKey.Registering);
						if (shortcutStatus.hotkeyError != 0)
							globalStatus += " (" + to_string(shortcutStatus.hotkeyError) + ")";
						string hookStatus = !shortcutStatus.hookInstalled ? IA(I18nKey.SettingsUI.HotKey.HookFailed)
							: shortcutStatus.synchronizationPending ? IA(I18nKey.SettingsUI.HotKey.SynchronizationPending)
							: IA(I18nKey.SettingsUI.HotKey.HookReady);
						if (shortcutStatus.hookError != 0) hookStatus += " (" + to_string(shortcutStatus.hookError) + ")";
						draft.shortcutGlobalStatus = std::move(globalStatus);
						draft.shortcutHookStatus = std::move(hookStatus);
						draft.shortcutStatusWarning = shortcutStatus.hotkeyError || shortcutStatus.hookError;
					}
					desktopShortcutDraft.correct = Inkeys::config.Application.Shortcut.CorrectLnk;
					desktopShortcutDraft.create = Inkeys::config.Application.Shortcut.CreateLnk;
					whiteboardShortcutDraft.correct = Inkeys::config.Application.WhiteboardShortcut.CorrectLnk;
					whiteboardShortcutDraft.create = Inkeys::config.Application.WhiteboardShortcut.CreateLnk;
					draft.desktopShortcut = desktopShortcutDraft;
					draft.whiteboardShortcut = whiteboardShortcutDraft;
					draft.logThreshold = std::clamp(Inkeys::config.Application.Logging.Threshold.load(), 0, 4);
					logRetentionDraft.value = (std::max)(0, Inkeys::config.Application.Logging.RetentionDays.load());
					logMaxSizeDraft.value = (std::max)(0, Inkeys::config.Application.Logging.MaxSizeMB.load());
					draft.logRetention = logRetentionDraft;
					draft.logMaxSize = logMaxSizeDraft;
					const auto events = Inkeys::UI::Setting::Design::RenderGeneral(draft, destination);
					related = events.related;
					// 放映场景：主栏进入放映的行为由 RenderGeneral 渲染，PPT 演示助手的控件设置沿用原写回与通知。
					if (destination.section == Design::Section::WindowPresentationScene)
					{
						const auto renderToggleCard = [&](const char* id, const char* title,
							const char* description, const char* glyph, bool& value, auto&& changed, const char* note = nullptr)
							{
								if (Design::ToggleRow(id, title, description, glyph, value, note))
									changed(value);
							};
						Design::SectionHeader(
							IA(I18nKey.SettingsUI.PlugIn.PPTHelper.WidgetDisplay.N).c_str());
						bool pptShowBottomBoth = Inkeys::config.PlugIn.PPTHelper.ShowBottomBoth;
						bool pptShowMiddleBoth = Inkeys::config.PlugIn.PPTHelper.ShowMiddleBoth;
						renderToggleCard(SettingRows::PptBottomPair.id,
							IA(SettingRows::PptBottomPair.title).c_str(),
							nullptr, "\ue8ac", pptShowBottomBoth, [&](bool value)
							{
								Inkeys::config.PlugIn.PPTHelper.ShowBottomBoth = value;
								QueuePptComWriteSetting();
								Inkeys::UI::Ppt::NotifyConfigurationChanged(
									Inkeys::UI::Ppt::ConfigGroup::BottomPair);
							});
						renderToggleCard(SettingRows::PptMiddlePair.id,
							IA(SettingRows::PptMiddlePair.title).c_str(),
							nullptr, "\ue8b0", pptShowMiddleBoth, [&](bool value)
							{
								Inkeys::config.PlugIn.PPTHelper.ShowMiddleBoth = value;
								QueuePptComWriteSetting();
								Inkeys::UI::Ppt::NotifyConfigurationChanged(
									Inkeys::UI::Ppt::ConfigGroup::MiddlePair);
							});
						const int idleFadeOptions[]{ 0, 5, 10, 15, 30 };
						const int idleFadeSeconds = Inkeys::config.PlugIn.PPTHelper.IdleFadeSeconds.load();
						int idleFadeIndex = 2;
						for (int option = 0; option < 5; ++option)
							if (idleFadeOptions[option] == idleFadeSeconds) idleFadeIndex = option;
						std::vector<std::string> idleFadeItems{
							IA(I18nKey.SettingsUI.PlugIn.PPTHelper.WidgetDisplay.IdleFadeOff) };
						for (int option = 1; option < 5; ++option)
							idleFadeItems.push_back(vformat(
								IA(I18nKey.SettingsUI.PlugIn.PPTHelper.WidgetDisplay.IdleFadeSeconds),
								make_format_args(idleFadeOptions[option])));
						Design::PptIdleFadeDraft idleFadeDraft{
							Inkeys::config.PlugIn.PPTHelper.IdleFadeBottomPair.load(),
							Inkeys::config.PlugIn.PPTHelper.IdleFadeMiddlePair.load(),
							Inkeys::config.PlugIn.PPTHelper.IdleFadeMainBar.load(), idleFadeIndex };
						const auto idleFadeEvents = Design::RenderPptIdleFadeRow(idleFadeDraft, idleFadeItems);
						if (idleFadeEvents.timeout || idleFadeEvents.bottomPair || idleFadeEvents.middlePair || idleFadeEvents.mainBar)
						{
							// 时长与范围共用一张卡片，只写本帧改变的字段并合并一次保存/通知。
							if (idleFadeEvents.timeout) Inkeys::config.PlugIn.PPTHelper.IdleFadeSeconds = idleFadeOptions[idleFadeDraft.timeoutIndex];
							if (idleFadeEvents.bottomPair) Inkeys::config.PlugIn.PPTHelper.IdleFadeBottomPair = idleFadeDraft.bottomPair;
							if (idleFadeEvents.middlePair) Inkeys::config.PlugIn.PPTHelper.IdleFadeMiddlePair = idleFadeDraft.middlePair;
							if (idleFadeEvents.mainBar) Inkeys::config.PlugIn.PPTHelper.IdleFadeMainBar = idleFadeDraft.mainBar;
							QueueConfigWrite();
							Inkeys::UI::Ppt::NotifyConfigurationChanged(Inkeys::UI::Ppt::ConfigGroup::IdleFade);
						}

						Design::SectionHeader(
							IA(I18nKey.SettingsUI.PlugIn.PPTHelper.WidgetPosition.N).c_str());
						{
							if (Design::ButtonRow(SettingRows::PptResetPosition.id,
								IA(SettingRows::PptResetPosition.title).c_str(),
								nullptr, "\uf13f",
								IA(I18nKey.SettingsUI.PlugIn.PPTHelper.Reset).c_str()))
							{
								Inkeys::UI::Ppt::ResetPositions();
								QueuePptComWriteSetting();
							}
						}
						bool pptMemoryWidgetPosition = Inkeys::config.PlugIn.PPTHelper.MemoryWidgetPosition;
						renderToggleCard(SettingRows::PptRememberPosition.id,
							IA(SettingRows::PptRememberPosition.title).c_str(),
							nullptr, "\ue762", pptMemoryWidgetPosition, [&](bool value)
							{
								Inkeys::config.PlugIn.PPTHelper.MemoryWidgetPosition = value;
								QueuePptComWriteSetting();
							});

						Design::SectionHeader(
							IA(I18nKey.SettingsUI.PlugIn.PPTHelper.WidgetScale.N).c_str());
						bool anyScaleActive = false;
						bool bottomSyncEnabled = false;
						bool middleSyncEnabled = false;
						bool bottomEdited = false;
						bool middleEdited = false;
						const auto renderScaleCard = [&](const char* id, const char* title,
							float& value, bool& unified, bool& syncEnabled, bool& edited)
							{
								const string resetLabel = IA(I18nKey.SettingsUI.PlugIn.PPTHelper.Reset);
								const string syncLabel = IA(I18nKey.SettingsUI.PlugIn.PPTHelper.Sync);
								const string indicator = vformat(
									IA(I18nKey.SettingsUI.PlugIn.PPTHelper.WidgetScale.Ind),
									make_format_args(value));
								const float resetWidth = Design::ButtonWidth(resetLabel.c_str());
								const float syncWidth = Design::ButtonWidth(syncLabel.c_str());
								const float requestedWidth = max(240.0F, resetWidth + syncWidth + 8.0F);
								const auto measure = Design::MeasureRow(ImGui::GetContentRegionAvail().x / Design::Pixels(1.0F),
									requestedWidth, 72.0F);
								const bool wrapButtons = resetWidth + syncWidth + 8.0F > measure.actionWidth;
								Design::SettingRow(id, title, indicator.c_str(), "\uf58f", requestedWidth,
									wrapButtons ? 112.0F : 72.0F, [&](const Inkeys::UI::Setting::LayoutRect& bounds)
									{
										// 活动状态在slider提交后立刻捕获，后续按钮不能覆盖松手保存判定。
										ImGui::SetNextItemWidth(bounds.Width());
										edited = Design::Slider("##scale", &value, 0.5F, 3.0F, "%.2f");
										value = round(value * 100.0F) / 100.0F;
										anyScaleActive = anyScaleActive || ImGui::IsItemActive();
										const float actualResetWidth = min(bounds.Width(), Design::Pixels(resetWidth));
										const float actualSyncWidth = min(bounds.Width(), Design::Pixels(syncWidth));
										const float resetX = wrapButtons ? bounds.right - actualResetWidth
											: bounds.right - actualResetWidth - Design::Pixels(8.0F) - actualSyncWidth;
										ImGui::SetCursorScreenPos({ resetX, bounds.top + Design::Pixels(40.0F) });
										if (Design::Button((resetLabel + "###reset").c_str(), { actualResetWidth, Design::Pixels(32.0F) }))
										{
											value = 1.0F;
											edited = true;
										}
										ImGui::SetCursorScreenPos({ bounds.right - actualSyncWidth,
											bounds.top + Design::Pixels(wrapButtons ? 80.0F : 40.0F) });
										const bool previousUnified = unified;
										Design::ToggleButton((syncLabel + "###sync").c_str(), &unified,
											{ actualSyncWidth, Design::Pixels(32.0F) });
										syncEnabled = !previousUnified && unified;
									});
							};
						renderScaleCard(SettingRows::PptBottomScale.id,
							IA(SettingRows::PptBottomScale.title).c_str(),
							BottomSideBothWidgetScale, BottomSideBothWidgetScaleUnifie,
							bottomSyncEnabled, bottomEdited);
						renderScaleCard(SettingRows::PptMiddleScale.id,
							IA(SettingRows::PptMiddleScale.title).c_str(),
							MiddleSideBothWidgetScale, MiddleSideBothWidgetScaleUnifie,
							middleSyncEnabled, middleEdited);

						const auto linkedScale = Inkeys::UI::Setting::ResolveLinkedPptScaleDraft(
							{ BottomSideBothWidgetScale, MiddleSideBothWidgetScale,
								BottomSideBothWidgetScaleUnifie, MiddleSideBothWidgetScaleUnifie },
							bottomEdited, middleEdited, bottomSyncEnabled, middleSyncEnabled);
						BottomSideBothWidgetScale = linkedScale.bottom;
						MiddleSideBothWidgetScale = linkedScale.middle;
						// 发布版拖动/重置/同步立即应用；写盘只在所有滑块松手后进入 FIFO。
						auto& pptScaleConfig = Inkeys::config.PlugIn.PPTHelper;
						if (static_cast<float>(pptScaleConfig.BottomSideBothWidgetScale.load()) != BottomSideBothWidgetScale)
						{
							pptScaleConfig.BottomSideBothWidgetScale = BottomSideBothWidgetScale;
							Inkeys::UI::Ppt::NotifyConfigurationChanged(Inkeys::UI::Ppt::ConfigGroup::BottomPair);
						}
						if (static_cast<float>(pptScaleConfig.MiddleSideBothWidgetScale.load()) != MiddleSideBothWidgetScale)
						{
							pptScaleConfig.MiddleSideBothWidgetScale = MiddleSideBothWidgetScale;
							Inkeys::UI::Ppt::NotifyConfigurationChanged(Inkeys::UI::Ppt::ConfigGroup::MiddlePair);
						}
						if (!anyScaleActive)
						{
							if (BottomSideBothWidgetScaleRecord != BottomSideBothWidgetScale)
							{
								pptScaleConfig.BottomSideBothWidgetScale = BottomSideBothWidgetScale;
								BottomSideBothWidgetScaleRecord = BottomSideBothWidgetScale;
								QueuePptComWriteSetting();
								Inkeys::UI::Ppt::NotifyConfigurationChanged(Inkeys::UI::Ppt::ConfigGroup::BottomPair);
							}
							if (MiddleSideBothWidgetScaleRecord != MiddleSideBothWidgetScale)
							{
								pptScaleConfig.MiddleSideBothWidgetScale = MiddleSideBothWidgetScale;
								MiddleSideBothWidgetScaleRecord = MiddleSideBothWidgetScale;
								QueuePptComWriteSetting();
								Inkeys::UI::Ppt::NotifyConfigurationChanged(Inkeys::UI::Ppt::ConfigGroup::MiddlePair);
							}
						}

						Design::SectionHeader(
							IA(I18nKey.SettingsUI.PlugIn.PPTHelper.Tentative.N).c_str());
						// 接管后的两个子项内联在开关下方，开关关闭时随条件动画收起；两项各自保留选择。
						bool autoTakeOver = Inkeys::config.PlugIn.PPTHelper.AutoTakeOver;
						bool autoTakeOverOnce = Inkeys::config.PlugIn.PPTHelper.AutoTakeOverOnce;
						bool autoTakeOverExpand = Inkeys::config.PlugIn.PPTHelper.AutoTakeOverExpand;
						bool autoTakeOverOnceChanged = false, autoTakeOverExpandChanged = false;
						const auto& takeOverKeys = I18nKey.SettingsUI.PlugIn.PPTHelper.Tentative;
						const auto takeOverOptions = Design::InlineCheckboxes("##ppt-auto-takeover-options", {
							{ IA(takeOverKeys.AutoTakeOverOnce), &autoTakeOverOnce, &autoTakeOverOnceChanged },
							{ IA(takeOverKeys.AutoTakeOverExpand), &autoTakeOverExpand, &autoTakeOverExpandChanged } },
							"##ppt-auto-takeover-options-visibility", autoTakeOver);
						const bool autoTakeOverToggled = Design::ToggleRow(SettingRows::PptAutoTakeover.id, IA(SettingRows::PptAutoTakeover.title).c_str(),
							IA(SettingRows::PptAutoTakeover.description).c_str(), "\uee79", autoTakeOver, nullptr, &takeOverOptions);
						if (autoTakeOverToggled || autoTakeOverOnceChanged || autoTakeOverExpandChanged)
						{
							Inkeys::config.PlugIn.PPTHelper.AutoTakeOver = autoTakeOver;
							Inkeys::config.PlugIn.PPTHelper.AutoTakeOverOnce = autoTakeOverOnce;
							Inkeys::config.PlugIn.PPTHelper.AutoTakeOverExpand = autoTakeOverExpand;
							QueueConfigWrite();
						}
						// \u957f\u6309\u6309\u8f93\u5165\u8bbe\u5907\u5355\u72ec\u5f00\u5173\uff0c\u8bbe\u5907\u9879\u5185\u8054\u5728\u603b\u5f00\u5173\u4e0b\u65b9\uff1b\u603b\u5f00\u5173\u5173\u95ed\u65f6\u968f\u6761\u4ef6\u52a8\u753b\u6536\u8d77\uff0c\u5404\u9879\u4fdd\u7559\u9009\u62e9\u3002
						auto& longPressConfig = Inkeys::config.PlugIn.PPTHelper.Tentative;
						bool enableLongPress = longPressConfig.EnablePageButtonLongPress;
						bool longPressMouse = longPressConfig.PageButtonLongPressMouse;
						bool longPressTouch = longPressConfig.PageButtonLongPressTouch;
						bool longPressPen = longPressConfig.PageButtonLongPressPen;
						bool longPressMouseChanged = false, longPressTouchChanged = false, longPressPenChanged = false;
						// \u8bbe\u5907\u540d\u79f0\u6cbf\u7528\u5b9e\u65f6\u7b14\u950b\u7684\u540c\u540d\u6587\u6848\u3002
						const auto& deviceKeys = I18nKey.SettingsUI.Draw.General.LiveTaper;
						const auto longPressDevices = Design::InlineCheckboxes("##ppt-long-press-devices", {
							{ IA(deviceKeys.Mouse), &longPressMouse, &longPressMouseChanged },
							{ IA(deviceKeys.Touch), &longPressTouch, &longPressTouchChanged },
							{ IA(deviceKeys.Pen), &longPressPen, &longPressPenChanged } },
							"##ppt-long-press-devices-visibility", enableLongPress);
						const bool longPressToggled = Design::ToggleRow(SettingRows::PptLongPress.id,
							IA(SettingRows::PptLongPress.title).c_str(),
							nullptr, "\uec8a", enableLongPress, nullptr, &longPressDevices);
						if (longPressToggled || longPressMouseChanged || longPressTouchChanged || longPressPenChanged)
						{
							longPressConfig.EnablePageButtonLongPress = enableLongPress;
							longPressConfig.PageButtonLongPressMouse = longPressMouse;
							longPressConfig.PageButtonLongPressTouch = longPressTouch;
							longPressConfig.PageButtonLongPressPen = longPressPen;
							QueueConfigWrite();
						}
					}
					if (destination.section == Design::Section::DesktopShortcuts)
					{
						desktopShortcutDraft = std::move(draft.desktopShortcut);
						whiteboardShortcutDraft = std::move(draft.whiteboardShortcut);
						auto applyShortcutEvents = [&](Design::DesktopShortcutDraft& shortcut, bool nameChanged, bool create, bool correctChanged, bool createChanged)
						{
							const auto kind = shortcut.names.kind;
							const bool whiteboard = kind == Inkeys::Business::DesktopShortcut::Kind::Whiteboard;
							if (nameChanged || create) commitDesktopShortcutName(kind);
							if (create) queueDesktopShortcut(SettingBusinessKind::CreateShortcut, kind);
							if (correctChanged)
							{
								(whiteboard ? Inkeys::config.Application.WhiteboardShortcut.CorrectLnk : Inkeys::config.Application.Shortcut.CorrectLnk) = shortcut.correct;
								QueueConfigWrite();
								if (shortcut.correct) queueDesktopShortcut(SettingBusinessKind::EnsureShortcut, kind);
							}
							if (createChanged)
							{
								(whiteboard ? Inkeys::config.Application.WhiteboardShortcut.CreateLnk : Inkeys::config.Application.Shortcut.CreateLnk) = shortcut.create;
								QueueConfigWrite();
								if (shortcut.correct) queueDesktopShortcut(SettingBusinessKind::EnsureShortcut, kind);
							}
						};
						applyShortcutEvents(desktopShortcutDraft, events.desktopNamePresetChanged || events.desktopNameCommitted,
							events.createShortcut, events.desktopCorrectChanged, events.desktopCreateChanged);
						applyShortcutEvents(whiteboardShortcutDraft, events.whiteboardNamePresetChanged || events.whiteboardNameCommitted,
							events.createWhiteboardShortcut, events.whiteboardCorrectChanged, events.whiteboardCreateChanged);
					}
					// 页面只返回一次交互结果，所有副作用继续留在既有 FIFO/配置接线域。
					if (destination.section == Design::Section::Basic)
					{
						if (events.startupChanged && Inkeys::config.Application.StartUp != draft.startup)
						{
							SetStartupState(draft.startup, GetCurrentExePath(), L"$Inkeys");
							Inkeys::config.Application.StartUp = draft.startup;
							QueueConfigWrite();
						}
						if (events.safetyModeChanged && Inkeys::config.Application.TeachingSafetyMode != draft.safetyMode)
						{
							Inkeys::config.Application.TeachingSafetyMode = draft.safetyMode;
							QueueConfigWrite();
							CrashHandler::SetFlag(draft.safetyMode);
						}
						if (events.crashRecoverInkChanged && Inkeys::config.Application.CrashRecoverInk != draft.crashRecoverInk)
						{
							Inkeys::config.Application.CrashRecoverInk = draft.crashRecoverInk;
							SyncDraw3State(); // 绘制线程下一次操作即按新开关处理
							QueueConfigWrite();
						}
					}

					// 交互模式位于通用·基础；仅在用户改动且值确有变化时写回并刷新绘制标尺。
					if (events.paintDeviceChanged && Inkeys::config.Drawing.PaintDevice != draft.paintDevice)
					{
						Inkeys::config.Drawing.PaintDevice = draft.paintDevice;
						SyncDraw3State();
						QueueConfigWrite();
						drawingScale = GetDrawingScale();
						stopTimingError = GetStopTimingError();
					}
					if (events.startupPlacementChanged)
					{
						Inkeys::config.UI.Bar.StartupPlacement = draft.startupPlacement;
						QueueConfigWrite();
					}
					if (events.pptDockMaskChanged || events.pptDockDirectionChanged)
					{
						// 场景进入策略只在下次进入 PPT 时由渲染线程读取，立即保存即可。
						auto& workspace = Inkeys::config.UI.Bar.Workspace;
						if (events.pptDockMaskChanged) workspace.Ppt.AutoDockMask = draft.pptDockMask;
						if (events.pptDockDirectionChanged) workspace.Ppt.Direction = draft.pptDockDirection;
						QueueConfigWrite();
					}
					if (destination.page == Design::PageId::Appearance)
					{
						if (events.themeModeChanged)
						{
							ThemeMode = Inkeys::NormalizeThemeMode(draft.themeMode + Inkeys::ThemeModeDark);
							if (Inkeys::config.Experimental.Inkeys3.UI3.ThemeMode != ThemeMode)
							{
								// 先更新配置和运行时目标，再异步持久化本次选择。
								Inkeys::config.Experimental.Inkeys3.UI3.ThemeMode = ThemeMode;
								Inkeys::UI::Bar::SetThemeMode(ThemeMode);
								QueueConfigWrite();
							}
						}
						if (events.settingThemeModeChanged)
						{
							const bool settingDark = draft.settingThemeMode == 0;
							if (Inkeys::config.UI.Setting.DarkMode != settingDark)
							{
								// 与标题栏切换按钮同一路径：下一帧先换色，不重建 atlas/device。
								Inkeys::config.UI.Setting.DarkMode = settingDark;
								QueueConfigWrite();
								settingThemeSerial.fetch_add(1, memory_order_release);
								Inkeys::UI::RenderPipeline::Request(Inkeys::UI::RenderPipeline::Client::Settings);
							}
						}
						if (events.settingBackdropBlurChanged && Inkeys::config.UI.Setting.BackdropBlur.load() != draft.settingBackdropBlur)
						{
							// 走主题重应用路径：HWND 线程按新档位重设 accent，渲染线程按档位与材质统一换底色 alpha。
							Inkeys::config.UI.Setting.BackdropBlur = draft.settingBackdropBlur;
							QueueConfigWrite();
							settingThemeSerial.fetch_add(1, memory_order_release);
							Inkeys::UI::RenderPipeline::Request(Inkeys::UI::RenderPipeline::Client::Settings);
						}
						{
							int nextBackground = BackgroundOpacity;
							if (events.backgroundOpacityReset)
								nextBackground = Inkeys::ResidentBackgroundOpacityThemeDefault;
							else if (events.backgroundOpacityChanged)
								nextBackground = Inkeys::NormalizeResidentBackgroundOpacity(
									static_cast<int>(lround(draft.backgroundOpacity * 100.0F)));
							const int nextContent = Inkeys::NormalizeResidentContentOpacity(
								static_cast<int>(lround(draft.contentOpacity * 100.0F)));
							if (nextBackground != BackgroundOpacity || nextContent != ContentOpacity)
							{
								// 拖动中实时预览，松手或点击重置后再持久化。
								BackgroundOpacity = nextBackground;
								ContentOpacity = nextContent;
								Inkeys::config.Experimental.Inkeys3.UI3.BackgroundOpacity = BackgroundOpacity;
								Inkeys::config.Experimental.Inkeys3.UI3.ContentOpacity = ContentOpacity;
								Inkeys::UI::Bar::SetResidentOpacity(BackgroundOpacity, ContentOpacity);
								ResidentOpacitySavePending = true;
							}
							if (ResidentOpacitySavePending && !events.backgroundOpacityActive && !events.contentOpacityActive)
							{
								QueueConfigWrite();
								ResidentOpacitySavePending = false;
							}
						}
						if (events.startupPreviewChanged
							&& Experimental.Inkeys3.StartupPreviewPreferenceState.SetConfigured(draft.startupPreview))
						{
							Inkeys::config.Experimental.Inkeys3.UI3.StartupPreview.Enable = draft.startupPreview;
							if (Experimental.Inkeys3.StartupPreviewPreferenceState.ConsumeWritePending())
								QueueConfigWrite();
						}
						if (events.startupEffectChanged)
						{
							Inkeys::config.Experimental.Inkeys3.UI3.StartupPreview.Effect =
								static_cast<int>(Inkeys::UI::NormalizeStartupPreviewEffect(draft.startupEffect));
							QueueConfigWrite();
						}
						if (events.settingEntryAnimationChanged)
						{
							Inkeys::config.UI.Setting.EntryAnimation = draft.settingEntryAnimation;
							QueueConfigWrite();
						}
						Experimental.Inkeys3.AnimationEnable = draft.animation;
						if (events.animationChanged)
						{
							if (!draft.animation) Design::SnapNavigationAnimations(navigationState);
							Inkeys::config.Experimental.Inkeys3.UI3.Animation.Enable = draft.animation;
							Inkeys::UI::Bar::SetAnimationOptions(draft.animation, draft.animationRate);
							QueueConfigWrite();
						}
						Experimental.Inkeys3.DynamicEdgeLighting = draft.dynamicEdgeLighting;
						if (events.dynamicEdgeLightingChanged)
						{
							Inkeys::config.Experimental.Inkeys3.UI3.EdgeLighting.Dynamic = draft.dynamicEdgeLighting;
							Inkeys::UI::Bar::SetEdgeLightingOptions(draft.edgeLighting, draft.dynamicEdgeLighting);
							QueueConfigWrite();
						}
						Experimental.Inkeys3.EdgeLightingEnable = draft.edgeLighting;
						if (events.edgeLightingChanged && Inkeys::config.Experimental.Inkeys3.UI3.EdgeLighting.Enable != draft.edgeLighting)
						{
							Inkeys::config.Experimental.Inkeys3.UI3.EdgeLighting.Enable = draft.edgeLighting;
							Inkeys::UI::Bar::SetEdgeLightingOptions(draft.edgeLighting, Experimental.Inkeys3.DynamicEdgeLighting);
							QueueConfigWrite();
						}
					}
					if (destination.section == Design::Section::AppearanceStyle)
					{
						if (events.sizeModeChanged)
						{
							SizeMode = static_cast<int>(NormalizeBarSizeMode(draft.sizeMode));
							if (Inkeys::config.Experimental.Inkeys3.UI3.SizeMode != SizeMode)
							{
								// 与主题一致：先更新配置与运行时目标，几何由主栏渲染线程热切换，再异步持久化。
								Inkeys::config.Experimental.Inkeys3.UI3.SizeMode = SizeMode;
								Inkeys::UI::Bar::SetSizeMode(SizeMode);
								QueueConfigWrite();
							}
						}
						if (events.taskbarScaleBaseChanged)
						{
							Inkeys::config.UI.Bar.UseTaskbarHeightAsScaleBase = draft.taskbarScaleBase;
							Inkeys::UI::Bar::RefreshScaleBase();
							QueueConfigWrite();
						}
						BarZoom = draft.barZoom;
						if (fabs(BarZoom - static_cast<float>(Inkeys::config.UI.Bar.Zoom2.load())) > 0.0001F)
						{
							Inkeys::config.UI.Bar.Zoom2 = static_cast<double>(BarZoom);
							Inkeys::UI::Bar::SetConfigZoom(static_cast<double>(BarZoom));
							BarZoomSavePending = true;
						}
						if (!events.barZoomActive && BarZoomSavePending)
						{
							QueueConfigWrite();
							BarZoomSavePending = false;
						}
					}
					if (destination.section == Design::Section::WindowBehavior)
					{
						// 行为页顶部的“窗口行为”分组。
						if (events.rightClickCloseChanged && Inkeys::config.UI.Bar.RightClickClose != draft.rightClickClose)
						{
							Inkeys::config.UI.Bar.RightClickClose = draft.rightClickClose;
							QueueConfigWrite();
						}
						if (events.desktopCanvasNonFullscreenChanged
							&& Inkeys::config.UI.DesktopCanvasNonFullscreen != draft.desktopCanvasNonFullscreen)
						{
							Inkeys::config.UI.DesktopCanvasNonFullscreen = draft.desktopCanvasNonFullscreen;
							QueueConfigWrite();
							// 立即生效：窗口服务按新策略重算 Drawpad 底行与 NonRude。
							Inkeys::Window::GetService().SetDrawpadNonFullscreen(draft.desktopCanvasNonFullscreen);
						}
						if (events.topIntervalChanged && Inkeys::config.UI.TopSleepTime != draft.topInterval)
						{
							Inkeys::config.UI.TopSleepTime = draft.topInterval;
							QueueConfigWrite();
							topWindowNow = true;
						}
					}
					if (destination.section == Design::Section::LogsLog)
					{
						logRetentionDraft = std::move(draft.logRetention);
						logMaxSizeDraft = std::move(draft.logMaxSize);
						auto& logging = Inkeys::config.Application.Logging;
						if (events.logThresholdChanged && logging.Threshold != draft.logThreshold)
						{
							// 等级立即生效，无需重启。
							logging.Threshold = draft.logThreshold;
							Inkeys::Log::SetThreshold(static_cast<Inkeys::Log::Threshold>(draft.logThreshold));
							QueueConfigWrite();
						}
						if (events.logRetentionChanged || events.logMaxSizeChanged)
						{
							// 页面只在值合法且确有变化时发事件；清理投递到日志写线程，不在渲染线程遍历文件。
							logging.RetentionDays = logRetentionDraft.value;
							logging.MaxSizeMB = logMaxSizeDraft.value;
							QueueConfigWrite();
							Inkeys::Log::ApplyRetention(logRetentionDraft.value, logMaxSizeDraft.value);
						}
						if (events.openLogFolder)
						{
							// 目录可能被用户删除；先补建再交给业务线程打开。
							const std::wstring logDirectory = Inkeys::Log::Directory();
							if (!logDirectory.empty())
							{
								(void)CreateDirectoryW(logDirectory.c_str(), nullptr);
								QueueShellExecute(logDirectory);
							}
						}
					}
					if (events.statusIndicatorChanged || std::ranges::any_of(events.statusIndicatorTypesChanged, std::identity{}))
					{
						auto& status = Inkeys::config.Experimental.Inkeys3.UI3.StatusIndicator;
						status.Enable = draft.statusIndicator;
						status.PptSlideshow = draft.statusIndicatorTypes[0];
						status.SuperTop = draft.statusIndicatorTypes[1];
						status.NewVersion = draft.statusIndicatorTypes[2];
						// 先发布到主栏 owner，再落盘；过滤不注销状态，重新开启时以收起态恢复。
						Inkeys::UI::Bar::SetStatusIndicatorOptions(draft.statusIndicator,
							draft.statusIndicatorTypes[0], draft.statusIndicatorTypes[1], draft.statusIndicatorTypes[2]);
						QueueConfigWrite();
					}
					if (events.allowMultipleInstancesChanged)
					{
						// 只保存后续启动的准入偏好，不影响或关闭已经运行的实例。
						Inkeys::config.Config.AllowMultipleInstances = draft.allowMultipleInstances;
						QueueConfigWrite();
					}
					if (events.selectModeChanged && SetSelectAndClickThroughMode(draft.selectMode))
						QueueConfigWrite();
					if (events.iconOrderChanged || events.expansionDirectionChanged)
					{
						if (events.iconOrderChanged) Inkeys::config.UI.Bar.IconOrder = draft.iconOrder;
						if (events.expansionDirectionChanged) Inkeys::config.UI.Bar.ExpandDirectionAdjustment = draft.expansionDirection;
						DesktopBarInstance().UpdateRendering(false);
						QueueConfigWrite();
					}
					for (int item = 0; item < 4; ++item)
						if (events.autoCollapseChanged[item])
						{
							*collapsePreferences[item] = draft.autoCollapse[item];
							QueueConfigWrite();
						}
					bool shortcutsChanged = false;
					for (int item = 0; item < 6; ++item)
						if (events.shortcutsChanged[item])
						{
							*shortcutPreferences[item] = draft.shortcuts[item];
							shortcutsChanged = true;
						}
					if (shortcutsChanged)
					{
						uint32_t mask = 0;
						for (int item = 0; item < 6; ++item) if (shortcutPreferences[item]->load()) mask |= 1U << item;
						// 注册和卸载继续由键盘线程异步完成。
						Inkeys::Input::KeyboardShortcuts::SetEnabled(mask);
						QueueConfigWrite();
					}
					break;
				}

				// 绘制
				case settingTabEnum::tab3:
				{
					if (drawingSubpage == Design::DrawingSubpage::Cursor)
					{
						namespace Cursor = Inkeys::Drawing::Draw3;
						using Cursor::CursorDevice;
						auto& cursor = Inkeys::config.Drawing.Cursor;
						const int legacyMouseStyle = cursor.MouseStyle.load(), legacyPenStyle = cursor.PenStyle.load();
						const auto deviceStyle = [&](CursorDevice device, int configured) {
							return Cursor::RestoreDeviceCursorStyle(device, configured, legacyMouseStyle, legacyPenStyle);
						};
						static const bool injectedSourceAvailable = GetProcAddress(
							GetModuleHandleW(L"user32.dll"), "GetCurrentInputMessageSource") != nullptr;
						Design::CursorPageDraft draft;
						draft.mouse = Cursor::CursorStyleToItemIndex(CursorDevice::Mouse, deviceStyle(CursorDevice::Mouse, cursor.Mouse.load()));
						draft.touch = Cursor::CursorStyleToItemIndex(CursorDevice::Touch, deviceStyle(CursorDevice::Touch, cursor.Touch.load()));
						draft.screenPen = Cursor::CursorStyleToItemIndex(CursorDevice::ScreenPen, deviceStyle(CursorDevice::ScreenPen, cursor.ScreenPen.load()));
						draft.tablet = Cursor::CursorStyleToItemIndex(CursorDevice::Tablet, deviceStyle(CursorDevice::Tablet, cursor.Tablet.load()));
						draft.injectedMouse = cursor.InjectedMouseAsTablet.load();
						draft.dotHideOnContact = static_cast<int>(Cursor::RestoreDotCursorHideMode(cursor.DotHideOnContact.load()));
						// 与 PublishDraw3StateLocked 同口径规范化，越界配置不让滑块与实际渲染不一致。
						draft.opacity = {
							Cursor::NormalizeCursorOpacityPercent(Cursor::CursorStyle::Pen, cursor.PenOpacity.load()) / 100.0F,
							Cursor::NormalizeCursorOpacityPercent(Cursor::CursorStyle::HighlightPen, cursor.HighlightPenFillOpacity.load()) / 100.0F,
							Cursor::NormalizeCursorOpacityPercent(Cursor::CursorStyle::Dot, cursor.DotOpacity.load()) / 100.0F,
							Cursor::NormalizeCursorOpacityPercent(Cursor::CursorStyle::HighlightDot, cursor.HighlightDotFillOpacity.load()) / 100.0F };
						draft.injectedAvailable = injectedSourceAvailable;
						const auto events = Design::RenderCursorPage(draft);
						if (events.back)
							Design::NavigateDrawingSubpage(navigationState, drawingSubpage, Design::DrawingSubpage::Overview);
						else if (events.eraserShapeEntry)
						{
							eraserShapeReturn = Design::DrawingSubpage::Cursor;
							Design::NavigateDrawingSubpage(navigationState, drawingSubpage, Design::DrawingSubpage::EraserShape);
						}
						const bool deviceChanged = events.mouse || events.touch || events.screenPen || events.tablet ||
							events.injectedMouse || events.dotHideOnContact;
						if (deviceChanged)
						{
							// 只写被改动的设备；未改动的设备继续沿用旧版配置或默认值。
							const auto styleValue = [](CursorDevice device, int index) { return static_cast<int>(Cursor::CursorStyleFromItemIndex(device, index)); };
							if (events.mouse) cursor.Mouse = styleValue(CursorDevice::Mouse, draft.mouse);
							if (events.touch) cursor.Touch = styleValue(CursorDevice::Touch, draft.touch);
							if (events.screenPen) cursor.ScreenPen = styleValue(CursorDevice::ScreenPen, draft.screenPen);
							if (events.tablet) cursor.Tablet = styleValue(CursorDevice::Tablet, draft.tablet);
							if (events.injectedMouse) cursor.InjectedMouseAsTablet = draft.injectedMouse;
							if (events.dotHideOnContact) cursor.DotHideOnContact = draft.dotHideOnContact;
						}
						bool opacityChanged = false, opacityActive = false;
						IdtAtomic<int>* opacityFields[4]{ &cursor.PenOpacity, &cursor.HighlightPenFillOpacity,
							&cursor.DotOpacity, &cursor.HighlightDotFillOpacity };
						for (int index = 0; index < 4; ++index)
						{
							if (events.opacityChanged[index])
							{
								*opacityFields[index] = static_cast<int>(std::lround(draft.opacity[index] * 100.0F));
								opacityChanged = true;
							}
							opacityActive |= events.opacityActive[index];
						}
						if (deviceChanged || opacityChanged) SyncDraw3State();
						if (deviceChanged)
						{
							QueueConfigWrite();
							cursorOpacitySavePending = false;
						}
						else if (opacityChanged) cursorOpacitySavePending = true;
						if (!opacityActive && cursorOpacitySavePending.exchange(false))
							QueueConfigWrite();
						break;
					}
					if (drawingSubpage == Design::DrawingSubpage::EraserShape)
					{
						const auto eraser = EraserPreferencesSnapshot();
						Design::EraserShapeDraft draft;
						draft.eraserShape = static_cast<int>(eraser.shape);
						draft.eraserPattern = static_cast<int>(eraser.cursorPattern);
						draft.eraserTheme = static_cast<int>(eraser.cursorTheme);
						const auto events = Design::RenderEraserShapePage(draft, [&](const Inkeys::UI::Setting::LayoutRect& bounds,
							Inkeys::Drawing::Draw3::EraserCursorAppearance appearance) {
							settingEraserCursors.Draw(bounds, appearance);
						});
						if (events.eraserShape || events.eraserPattern || events.eraserTheme)
							SetEraserCursorPreference(events.eraserShape ? draft.eraserShape : -1,
								events.eraserPattern ? draft.eraserPattern : -1, events.eraserTheme ? draft.eraserTheme : -1);
						if (events.back)
							Design::NavigateDrawingSubpage(navigationState, drawingSubpage, eraserShapeReturn);
						break;
					}
					if (drawingSubpage == Design::DrawingSubpage::PalmEraser)
					{
						namespace Palm = Inkeys::Drawing::Draw3::PalmEraser;
						auto preferences = PalmEraserPreferencesSnapshot();
						const auto display = Inkeys::Drawing::Draw3::ProductHost().EraserDisplayScaleSnapshot();
						const auto scale = Palm::ResolvePreviewScale(display);
						auto reference = preferences; reference.thresholdPercent = 100;
						Design::PalmEraserDraft draft;
						draft.enabled = preferences.enabled;
						draft.recognitionWindowMs = preferences.recognitionWindowMs;
						draft.thresholdPercent = preferences.thresholdPercent;
						draft.parallelWriting = preferences.parallelWriting;
						draft.multiTouchEnabled = Inkeys::config.Drawing.MultiTouchEnabled.load();
						draft.laserMultiTouchEnabled = Inkeys::config.Drawing.Laser.MultiTouchEnabled.load();
						draft.tools = preferences.tools;
						draft.shape = preferences.shape;
						draft.sizeMode = preferences.sizeMode;
						draft.sizeMethods = preferences.sizeMethods;
						draft.sizeMultiplierPercent = preferences.sizeMultiplierPercent;
						const auto eraser = EraserPreferencesSnapshot();
						draft.eraserShape = static_cast<int>(eraser.shape);
						draft.eraserPattern = static_cast<int>(eraser.cursorPattern);
						draft.eraserTheme = static_cast<int>(eraser.cursorTheme);
						// 预览与识别读取同一已应用绘图输出，不使用设置窗口所在屏幕的 DPI。
						draft.referenceAreaPixels = Palm::ThresholdAreaPixels(reference, scale);
						// 仅可信物理映射可显示厘米；DPI 回退仍只显示像素，避免把估算当实尺。
						if (scale.available && !scale.estimated)
							draft.referenceAreaCm2 = draft.referenceAreaPixels * scale.mmPerPixelX * scale.mmPerPixelY / 100.0;
						draft.previewEstimated = scale.estimated;
						draft.physicalSizeWarning = display.monitor != 0 && scale.available && scale.estimated;
						{
							std::lock_guard lock(palmExchange.mutex);
							draft.testFeedback = palmExchange.feedback;
						}
						const auto events = Design::RenderPalmEraser(draft, [&](const Inkeys::UI::Setting::LayoutRect& bounds,
							Inkeys::Drawing::Draw3::EraserCursorAppearance appearance) {
							settingEraserCursors.Draw(bounds, appearance);
						});
						// 同时覆盖滚轮、拖动滚动条、触摸和惯性。连续滚轮消息间保持短暂静止期。
						auto* page = ImGui::GetCurrentWindow();
						auto& storage = page->StateStorage;
						const auto scrollId = page->GetID("##palm-last-scroll");
						const auto settleId = page->GetID("##palm-scroll-settle");
						const float scrollY = contentWindow->Scroll.y;
						const auto& io = ImGui::GetIO();
						const bool moving = io.MouseWheel != 0 || io.MouseWheelH != 0
							|| Inkeys::UI::Setting::Scroll::Animating()
							|| storage.GetFloat(scrollId, scrollY) != scrollY;
						storage.SetFloat(scrollId, scrollY);
						const float settle = moving ? .12F : (std::max)(0.0F, storage.GetFloat(settleId) - io.DeltaTime);
						storage.SetFloat(settleId, settle);
						// 动画和连续调节时保留父窗绘制，避免每个刻度都重设子窗与交换链。
						const bool scrolling = settle > 0 || Inkeys::UI::Setting::Scroll::Dragging()
							|| holdingPage || pageMotion.opening || pageMotion.exiting
							|| pageMotion.elapsed < Design::PageMotionTiming::Total
							|| pageTransition.Opacity() < 1.0F || events.thresholdActive;
						SubmitPalmTestFrame(events.back ? nullptr : &draft.testRegion, scrolling);
						if (!events.back && !scrolling && draft.testRegion.Width() > 0 && draft.testRegion.Height() > 0)
						{
							palmList = draft.testDrawList;
							palmBackground = draft.testBackground;
							if (palmList && Experimental.Inkeys3.DebugMode)
							{
								RECT r;
								{
									std::lock_guard lock(palmExchange.mutex);
									r = palmExchange.actualBounds;
								}
								if (r.right - r.left > 2 && r.bottom - r.top > 2)
									palmList->AddRect({ r.left + 1.0F, r.top + 1.0F }, { r.right - 1.0F, r.bottom - 1.0F },
									IM_COL32(0, 115, 255, 255), 0, 0, 2.0F);
							}
						}
						if (events.back)
							Design::NavigateDrawingSubpage(navigationState, drawingSubpage, Design::DrawingSubpage::Overview);
						const bool palmSliderActive = events.thresholdActive || events.sizeMultiplierActive;
						if (events.enabledChanged || events.recognitionWindowChanged || events.thresholdChanged
							|| events.parallelWritingChanged || events.shapeChanged || events.sizeModeChanged || events.sizeMultiplierChanged
							|| std::any_of(events.sizeMethodsChanged.begin(), events.sizeMethodsChanged.end(), [](bool changed) { return changed; })
							|| std::any_of(events.toolsChanged.begin(), events.toolsChanged.end(), [](bool changed) { return changed; }))
						{
							preferences.enabled = draft.enabled;
							preferences.recognitionWindowMs = draft.recognitionWindowMs;
							preferences.thresholdPercent = draft.thresholdPercent;
							preferences.parallelWriting = draft.parallelWriting;
							preferences.tools = draft.tools;
							preferences.shape = draft.shape;
							preferences.sizeMode = draft.sizeMode;
							preferences.sizeMethods = draft.sizeMethods;
							preferences.sizeMultiplierPercent = draft.sizeMultiplierPercent;
							// 与主栏缩放一致，连续编辑实时生效，结束编辑后只请求一次写盘。
							palmSavePending |= SetPalmEraserPreference(preferences, false);
						}
						if (!palmSliderActive || events.back || holdingPage) commitPalmSliders();
						break;
					}
					if (drawingSubpage == Design::DrawingSubpage::SpeedEraser)
					{
						namespace Eraser = Inkeys::Drawing::Draw3::SpeedEraser;
						// 每帧整表快照与 UI3 共用；总开关关闭不覆盖五入口偏好。
						const auto preferences = EraserPreferencesSnapshot();
						auto& host = Inkeys::Drawing::Draw3::ProductHost();
						auto options = host.EraserDevelopmentOptions();
						Design::SpeedEraserDraft draft;
						draft.automaticEnabled = preferences.automaticEnabled;
						draft.sensitivity = static_cast<int>(preferences.sensitivity);
						for (int entry = 0; entry < 5; ++entry)
							draft.enabled[entry] = preferences.entries[entry].kind == Eraser::EraserKind::Speed;
						for (int pen = 0; pen < 2; ++pen)
							draft.penResponses[pen] = static_cast<int>(preferences.entries[pen + 3].penResponse);
						draft.automaticPenSupported = AutomaticPenResponseAvailable();
						draft.touchArea = options.touchContactAreaAssistance;
						// 使用绘制 Host 已应用的同代标尺，不能以设置窗口屏幕或待应用标定代替。
						draft.physicalSizeWarning = Eraser::DirectInputUsesDpiFallback(host.EraserDisplayScaleSnapshot());
						const auto events = Design::RenderSpeedEraser(draft, [&](bool visible, float canvasWidth) {
							eraserDemoVisited = true;
							return settingEraserDemo.Prepare(g_pd3dDevice, g_pd3dDeviceContext,
								{ TextureSettingSign[12], TextureSettingSign[13] }, visible, canvasWidth, navigationDelta,
								Experimental.Inkeys3.AnimationEnable, Experimental.Inkeys3.AnimationSpeedRate, Design::IsDarkMode());
						});
						if (events.back)
							Design::NavigateDrawingSubpage(navigationState, drawingSubpage, Design::DrawingSubpage::Overview);
						if (events.automaticChanged || events.sensitivityChanged)
							SetGlobalEraserPreference(-1, events.sensitivityChanged ? draft.sensitivity : -1,
								events.automaticChanged ? (draft.automaticEnabled ? 1 : 0) : -1);
						bool saveEntries = false;
						for (int entry = 0; entry < 5; ++entry)
						{
							const bool responseChanged = entry >= 3 && events.penResponseChanged[entry - 3];
							if (!events.enabledChanged[entry] && !responseChanged) continue;
							SetEraserInputPreference(entry, draft.enabled[entry] ? 1 : 0,
								responseChanged ? draft.penResponses[entry - 3] : -1);
							saveEntries = true;
						}
						if (events.touchAreaChanged)
						{
							options.touchContactAreaAssistance = draft.touchArea;
							host.SetEraserDevelopmentOptions(options);
							Inkeys::config.Experimental.Inkeys3.Draw3.TouchContactAreaAssistance = draft.touchArea;
						}
						if (saveEntries || events.touchAreaChanged) QueueConfigWrite();
						break;
					}
					// 绘制·保存：桌面画布始终保存（“启用桌面画布自动保存”已去掉，以后提供按天数清理）；原存储页的画布缓存并入此页。
					if (destination.section == Design::Section::DrawSave)
					{
						Design::PageHeader(IA(I18nKey.SettingsUI.Design.DrawSave).c_str());
						auto& cache = Inkeys::config.Storage.CanvasCache;
						Design::CanvasCacheDraft draft{ cache.Tier.load(), cache.CustomUndoMB.load(), cache.CustomCompositionMB.load() };
						std::tie(draft.displayUndoMB, draft.displayCompositionMB) = Inkeys::Drawing::Draw3::ResolveProductCacheBudgetMB(draft.tier);
						if (Design::RenderCanvasCache(draft))
						{
							cache.Tier = draft.tier;
							cache.CustomUndoMB = draft.customUndoMB;
							cache.CustomCompositionMB = draft.customCompositionMB;
							Inkeys::Drawing::Draw3::ApplyProductCacheBudget();
							QueueConfigWrite();
						}
						break;
					}
					// 其余两个子页：绘制效果（笔迹视觉）与交互与手势（输入、橡皮、光标、白板、触觉）。
					const bool effectsPage = destination.section == Design::Section::DrawEffects;
					Design::PageHeader(IA(effectsPage ? I18nKey.SettingsUI.Design.DrawEffects : I18nKey.SettingsUI.Design.DrawInteraction).c_str());

					const auto workspaceFailure = WorkspaceTransitionFailureRevision();
					if (Design::ConditionalBlock block{"##workspace-recovery-visibility", workspaceFailure != 0}; block)
					{
						if (Design::Notice("##workspace-recovery",
							IA(I18nKey.UI.Bar.CanvasRecovery.Failed).c_str(),
							IA(I18nKey.UI.Bar.CanvasRecovery.RecoveryHint).c_str(),
							ImFluentInfoSeverity_Warning, IA(I18nKey.UI.Bar.CanvasRecovery.RetryCanvas).c_str()))
						{
							// 按钮携带用户看到的协调故障版本，不借用 Host 故障令牌或执行时的新版本。
							SettingBusinessCommand retry;
							retry.kind = SettingBusinessKind::RetryWorkspaceTransition;
							retry.workspaceFailureRevision = workspaceFailure;
							QueueBusiness(std::move(retry));
						}
					}
					const auto canvasRuntime = Inkeys::Drawing::Draw3::ProductRuntimeSnapshot();
					if (Design::ConditionalBlock block{"##canvas-recovery-visibility",
						canvasRuntime.recovery.status != Inkeys::Drawing::Draw3::CanvasRecoveryStatus::None}; block)
					{
						const bool protectedConflict = canvasRuntime.recovery.status ==
							Inkeys::Drawing::Draw3::CanvasRecoveryStatus::ProtectedConflict;
						ImGui::BeginDisabled(canvasRuntime.consumerFatal || !canvasRuntime.recovery.retryAvailable);
						if (Design::Notice("##canvas-recovery",
							block.RetainText("title", IA(protectedConflict ? I18nKey.UI.Bar.CanvasRecovery.Conflict : I18nKey.UI.Bar.CanvasRecovery.Failed).c_str()),
							block.RetainText("description", IA(protectedConflict ? I18nKey.UI.Bar.CanvasRecovery.ProtectedHint : I18nKey.UI.Bar.CanvasRecovery.RecoveryHint).c_str()),
							ImFluentInfoSeverity_Warning, IA(I18nKey.UI.Bar.CanvasRecovery.RetryCanvas).c_str()))
						{
							// 捕获当前呈现的令牌；业务执行时再次核验，旧点击不能重试后来场景。
							SettingBusinessCommand retry;
							retry.kind = SettingBusinessKind::RetryCanvasRecovery;
							retry.recovery = canvasRuntime.recovery;
							QueueBusiness(std::move(retry));
						}
						ImGui::EndDisabled();
					}

					auto& drawingOptions = Inkeys::config.Drawing;
					const auto publishLaserOptions = [&]()
					{
						const auto& laser = drawingOptions.Laser;
						const auto& particles = drawingOptions.Particles;
						Inkeys::Drawing::Draw3::ProductHost().SetLaserOptions(laser.MultiTouchEnabled.load(), {
							particles.Enabled.load(), particles.Direction.load() == 1, particles.LaserTrail.load(),
							particles.LaserDissolve.load(), particles.ClearDissolve.load(), laser.ClickWaveEnabled.load(),
							static_cast<uint32_t>(particles.Limit.load()) });
					};
					bool multiTouchEnabled = drawingOptions.MultiTouchEnabled;
					const int savedPredictionMode = drawingOptions.InkPredictionMode.load();
					// 下拉框按用户习惯排列，不能直接把索引当成内部预测模式。
					int predictionIndex = savedPredictionMode == 0 ? 2 : savedPredictionMode == 1 ? 1 : 0;
					bool multiTouchChanged = false, predictionChanged = false;
					// 多指、预测共用同一次下发；每帧都从配置读取两项，只有当前页渲染的控件会改变值，故两个子页提交互不覆盖。
					const auto commitGeneralDrawingOptions = [&]()
					{
						if (multiTouchChanged || predictionChanged)
						{
							const int predictionModes[]{ 2, 1, 0 };
							const int predictionMode = predictionModes[predictionIndex];
							drawingOptions.MultiTouchEnabled = multiTouchEnabled;
							drawingOptions.InkPredictionMode = predictionMode;
							auto& host = Inkeys::Drawing::Draw3::ProductHost();
							host.SetGeneralDrawingOptions(multiTouchEnabled, predictionMode);
							// 隐藏只停用激光多指，不覆盖保存的子项偏好。
							publishLaserOptions();
							QueueConfigWrite();
						}
					};
					if (effectsPage)
					{
						Design::SectionHeader(IA(I18nKey.SettingsUI.Design.InkEffectsSection).c_str());
						predictionChanged = Design::ComboRow(SettingRows::DrawInkPrediction.id,
							IA(SettingRows::DrawInkPrediction.title).c_str(),
							IA(SettingRows::DrawInkPrediction.description).c_str(), "\uf605", predictionIndex,
							{ IA(I18nKey.SettingsUI.Draw.General.InkPrediction.Precise) + IA(I18nKey.SettingsUI.Design.RecommendedSuffix),
								IA(I18nKey.SettingsUI.Draw.General.InkPrediction.Fast),
								IA(I18nKey.SettingsUI.Draw.General.InkPrediction.Disabled) });
						commitGeneralDrawingOptions();

						auto& taper = drawingOptions.LiveTaper;
						bool taperEnabled = taper.Enabled.load(), mouse = taper.Mouse.load();
						bool touch = taper.Touch.load(), pen = taper.Pen.load();
						bool mouseChanged = false, touchChanged = false, penChanged = false;
						const auto& taperKeys = I18nKey.SettingsUI.Draw.General.LiveTaper;
						// 不提供收起动画 ID，主开关关闭时设备项留在原位，只禁用交互。
						const auto taperDevices = Design::InlineCheckboxes("##draw-live-taper-devices", {
							{ IA(taperKeys.Mouse), &mouse, &mouseChanged },
							{ IA(taperKeys.Touch), &touch, &touchChanged },
							{ IA(taperKeys.Pen), &pen, &penChanged } }, nullptr, taperEnabled);
						const bool taperChanged = Design::ToggleRow(SettingRows::DrawLiveTaper.id, IA(SettingRows::DrawLiveTaper.title).c_str(),
							IA(SettingRows::DrawLiveTaper.description).c_str(), "\ue8d7", taperEnabled, nullptr, &taperDevices);
						if (taperChanged || mouseChanged || touchChanged || penChanged)
						{
							taper.Enabled = taperEnabled;
							taper.Mouse = mouse;
							taper.Touch = touch;
							taper.Pen = pen;
							Inkeys::Drawing::Draw3::ProductHost().SetLiveTaperOptions(taperEnabled, mouse, touch, pen);
							QueueConfigWrite();
						}

						Design::SectionHeader(IA(I18nKey.SettingsUI.Draw.Laser.N).c_str());
						auto& laser = drawingOptions.Laser;
						auto& particleOptions = drawingOptions.Particles;
						bool particles = particleOptions.Enabled.load(), trail = particleOptions.LaserTrail.load();
						bool dissolve = particleOptions.LaserDissolve.load(), clearDissolve = particleOptions.ClearDissolve.load();
						int direction = particleOptions.Direction.load() == 1 ? 1 : 0;
						int limit = particleOptions.Limit.load();
						bool directionChanged = false, limitChanged = false;
						bool trailChanged = false, dissolveChanged = false, clearDissolveChanged = false;
						const auto& keys = I18nKey.SettingsUI.Draw.Laser.Particles;
						// 两个下拉共用一个内联块，分割线放在复选框之前；总开关关闭时整块收起。
						const std::string directionLabel = IA(keys.Direction);
						const std::vector<std::string> directions{ IA(keys.DirectionLeftUp), IA(keys.DirectionRightUp) };
						const std::string limitLabel = IA(keys.Limit);
						const std::vector<std::string> limits{ IA(keys.LimitLow),
							IA(keys.LimitMedium) + IA(I18nKey.SettingsUI.Design.RecommendedSuffix),
							IA(keys.LimitHigh), IA(keys.LimitExtreme) };
						const auto details = Design::InlineStack(
							Design::InlineCombos(
								Design::InlineCombo("##draw-particle-direction", directionLabel.c_str(), direction, directions, directionChanged),
								Design::InlineCombo("##draw-particle-limit", limitLabel.c_str(), limit, limits, limitChanged)),
							Design::InlineCheckboxes("##draw-particle-effects", {
								{ IA(keys.Trail), &trail, &trailChanged },
								{ IA(keys.Dissolve), &dissolve, &dissolveChanged },
								{ IA(keys.Clear), &clearDissolve, &clearDissolveChanged } }),
							"##draw-particle-details", particles);
						const bool particlesChanged = Design::ToggleRow(SettingRows::DrawCanvasParticles.id,
							IA(SettingRows::DrawCanvasParticles.title).c_str(), IA(keys.E).c_str(), "\uf70f", particles, nullptr, &details);
						// 点击光波不属于粒子效果，独立一行。
						const auto& clickKeys = I18nKey.SettingsUI.Draw.Laser.ClickWave;
						bool clickWave = laser.ClickWaveEnabled.load();
						const bool clickWaveChanged = Design::ToggleRow(SettingRows::DrawLaserClickWave.id,
							IA(SettingRows::DrawLaserClickWave.title).c_str(), IA(SettingRows::DrawLaserClickWave.description).c_str(), "\uec8d", clickWave);
						if (particlesChanged || directionChanged || limitChanged || trailChanged || dissolveChanged ||
							clearDissolveChanged || clickWaveChanged)
						{
							particleOptions.Enabled = particles;
							particleOptions.Direction = direction;
							particleOptions.Limit = limit;
							particleOptions.LaserTrail = trail;
							particleOptions.LaserDissolve = dissolve;
							particleOptions.ClearDissolve = clearDissolve;
							laser.ClickWaveEnabled = clickWave;
							publishLaserOptions();
							QueueConfigWrite();
						}
					}
					else
					{
						Design::SectionHeader(IA(I18nKey.SettingsUI.Draw.Touch.N).c_str());
						// 按工具的子项内联在总开关下方；总开关关闭时原位禁用并保留各自选择。激光笔子项沿用 Laser.MultiTouchEnabled。
						auto& multiTouchTools = drawingOptions.MultiTouchTools;
						bool multiTouchPen = multiTouchTools.Pen.load(), multiTouchHighlighter = multiTouchTools.Highlighter.load();
						bool multiTouchLaser = drawingOptions.Laser.MultiTouchEnabled.load();
						bool multiTouchEraser = multiTouchTools.Eraser.load(), multiTouchShape = multiTouchTools.Shape.load();
						bool multiTouchPenChanged = false, multiTouchHighlighterChanged = false, multiTouchLaserChanged = false;
						bool multiTouchEraserChanged = false, multiTouchShapeChanged = false;
						const auto& multiTouchKeys = I18nKey.SettingsUI.Draw.General.MultiTouch;
						const auto multiTouchToolRows = Design::InlineCheckboxes("##draw-multi-touch-tools", {
							{ IA(multiTouchKeys.Pen), &multiTouchPen, &multiTouchPenChanged },
							{ IA(multiTouchKeys.Highlighter), &multiTouchHighlighter, &multiTouchHighlighterChanged },
							{ IA(multiTouchKeys.Laser), &multiTouchLaser, &multiTouchLaserChanged },
							{ IA(multiTouchKeys.Eraser), &multiTouchEraser, &multiTouchEraserChanged },
							{ IA(multiTouchKeys.Shape), &multiTouchShape, &multiTouchShapeChanged } }, nullptr, multiTouchEnabled);
						multiTouchChanged = Design::ToggleRow(SettingRows::DrawMultiTouch.id, IA(SettingRows::DrawMultiTouch.title).c_str(),
							IA(SettingRows::DrawMultiTouch.description).c_str(), "\uec8d", multiTouchEnabled, nullptr, &multiTouchToolRows);
						commitGeneralDrawingOptions();
						if (multiTouchPenChanged || multiTouchHighlighterChanged || multiTouchEraserChanged || multiTouchShapeChanged)
						{
							multiTouchTools.Pen = multiTouchPen;
							multiTouchTools.Highlighter = multiTouchHighlighter;
							multiTouchTools.Eraser = multiTouchEraser;
							multiTouchTools.Shape = multiTouchShape;
							Inkeys::Drawing::Draw3::ProductHost().SetMultiTouchToolOptions(
								multiTouchPen, multiTouchHighlighter, multiTouchEraser, multiTouchShape);
							QueueConfigWrite();
						}
						if (multiTouchLaserChanged)
						{
							drawingOptions.Laser.MultiTouchEnabled = multiTouchLaser;
							publishLaserOptions();
							QueueConfigWrite();
						}
						bool reconnectEnabled = Inkeys::config.Experimental.Inkeys3.Draw3.InterruptedStrokeReconnect;
						auto& reconnectConfig = Inkeys::config.Experimental.Inkeys3.Draw3;
						bool reconnectTouch = reconnectConfig.InterruptedStrokeReconnectTouch;
						bool reconnectPenTail = reconnectConfig.InterruptedStrokeReconnectPenTail;
						bool reconnectTouchChanged = false, reconnectPenTailChanged = false;
						const auto& reconnectKeys = I18nKey.SettingsUI.Draw.Touch.InterruptedStrokeReconnect;
						// 适用设备内联在开关下方，开关关闭时用控件自带的条件动画收起；两项各自保留选择。
						const auto reconnectDevices = Design::InlineCheckboxes("##断触接续-设备", {
							{ IA(reconnectKeys.Touch), &reconnectTouch, &reconnectTouchChanged },
							{ IA(reconnectKeys.PenTail), &reconnectPenTail, &reconnectPenTailChanged } },
							"##reconnect-devices-visibility", reconnectEnabled);
						const bool reconnectToggled = Design::ToggleRow(SettingRows::断触接续.id, IA(SettingRows::断触接续.title).c_str(),
							IA(SettingRows::断触接续.description).c_str(), "\uec8d", reconnectEnabled, nullptr, &reconnectDevices);
						if (reconnectToggled || reconnectTouchChanged || reconnectPenTailChanged)
						{
							reconnectConfig.InterruptedStrokeReconnect = reconnectEnabled;
							reconnectConfig.InterruptedStrokeReconnectTouch = reconnectTouch;
							reconnectConfig.InterruptedStrokeReconnectPenTail = reconnectPenTail;
							Inkeys::Drawing::Draw3::ProductHost().SetInterruptedStrokeReconnectEnabled(reconnectEnabled);
							Inkeys::Drawing::Draw3::ProductHost().SetInterruptedStrokeReconnectDevices(reconnectTouch, reconnectPenTail);
							QueueConfigWrite();
						}

						// 形状识别分组（交互和手势页，触摸与橡皮擦之间）：直线拉直、形状纠正、后台识别优先级。
						Design::SectionHeader(IA(I18nKey.SettingsUI.Draw.ShapeRecognitionSection).c_str());
						// 直线拉直：与形状纠正互相独立，同样随 Draw3 状态下发、下一次抬笔即按新开关处理。
						bool lineStraightening = drawingOptions.LineStraightening.load();
						const auto& lineStraighteningKeys = I18nKey.SettingsUI.Draw.General.LineStraightening;
						if (Design::ToggleRow(SettingRows::DrawLineStraightening.id, IA(SettingRows::DrawLineStraightening.title).c_str(),
							IA(SettingRows::DrawLineStraightening.description).c_str(), "\ue8d7", lineStraightening))
						{
							drawingOptions.LineStraightening = lineStraightening;
							SyncDraw3State();
							QueueConfigWrite();
						}

						// 形状纠正：写回配置后随 Draw3 状态下发，绘制线程下一次抬笔即按新开关处理。
						bool shapeCorrection = drawingOptions.ShapeCorrection.load();
						const auto& shapeCorrectionKeys = I18nKey.SettingsUI.Draw.General.ShapeCorrection;
						if (Design::ToggleRow(SettingRows::DrawShapeCorrection.id, IA(SettingRows::DrawShapeCorrection.title).c_str(),
							IA(SettingRows::DrawShapeCorrection.description).c_str(), "\ue8d7", shapeCorrection))
						{
							drawingOptions.ShapeCorrection = shapeCorrection;
							SyncDraw3State();
							QueueConfigWrite();
						}

						// 停留纠正：与上面两项完全独立；随 Draw3 状态下发，下一次停留即按新开关处理。
						bool dwellCorrection = drawingOptions.DwellCorrection.load();
						const auto& dwellCorrectionKeys = I18nKey.SettingsUI.Draw.General.DwellCorrection;
						if (Design::ToggleRow(SettingRows::DrawDwellCorrection.id, IA(SettingRows::DrawDwellCorrection.title).c_str(),
							IA(SettingRows::DrawDwellCorrection.description).c_str(), "\ue8d7", dwellCorrection))
						{
							drawingOptions.DwellCorrection = dwellCorrection;
							SyncDraw3State();
							QueueConfigWrite();
						}

						// 后台识别优先级：“低”在书写与平移时暂停识别计算、识别线程低于普通优先级；随 Draw3 状态下发，从下一个识别任务起生效。
						int recognitionPriority = drawingOptions.RecognitionPriority.load() == 1 ? 1 : 0;
						const auto& recognitionPriorityKeys = I18nKey.SettingsUI.Draw.General.RecognitionPriority;
						if (Design::ComboRow(SettingRows::DrawRecognitionPriority.id, IA(SettingRows::DrawRecognitionPriority.title).c_str(),
							IA(SettingRows::DrawRecognitionPriority.description).c_str(), "\ue9e0", recognitionPriority,
							{ IA(recognitionPriorityKeys.Low) + IA(I18nKey.SettingsUI.Design.RecommendedSuffix),
								IA(recognitionPriorityKeys.Standard) }))
						{
							drawingOptions.RecognitionPriority = recognitionPriority;
							SyncDraw3State();
							QueueConfigWrite();
						}

						Design::SectionHeader(IA(I18nKey.SettingsUI.Draw.Eraser.N).c_str());
						const auto eraserTarget = Design::RenderDrawingEraserEntries(drawingSubpage);
						if (eraserTarget == Design::DrawingSubpage::EraserShape) eraserShapeReturn = Design::DrawingSubpage::Overview;
						Design::NavigateDrawingSubpage(navigationState, drawingSubpage, eraserTarget);

						Design::SectionHeader(IA(I18nKey.SettingsUI.Draw.Cursor.N).c_str());
						if (Design::NavigationRow(SettingRows::CursorEntry.id, IA(SettingRows::CursorEntry.title).c_str(),
							IA(SettingRows::CursorEntry.description).c_str(), "\ue443"))
							Design::NavigateDrawingSubpage(navigationState, drawingSubpage, Design::DrawingSubpage::Cursor);

						Design::SectionHeader(IA(I18nKey.SettingsUI.Draw.WhiteboardSection).c_str());
						if (Inkeys::Drawing::Draw3::ShowWhiteboardRtsNotice(
							inputOsVersion.majorVersion, inputOsVersion.buildNumber, canvasRuntime.inputMode))
							Design::Notice("##whiteboard-rts-input",
								IA(I18nKey.SettingsUI.Draw.General.CanvasPanInertia.RtsNotice).c_str(), nullptr);
						else if (Inkeys::Drawing::Draw3::IsRtsInput(canvasRuntime.inputMode) &&
							(canvasRuntime.touchpadGestureAvailability == Inkeys::Drawing::Draw3::TouchpadAvailability::RegistrationUnavailable ||
							 canvasRuntime.touchpadGestureAvailability == Inkeys::Drawing::Draw3::TouchpadAvailability::InitFailed))
							Design::Notice("##whiteboard-rts-touchpad-unavailable",
								IA(I18nKey.SettingsUI.Draw.General.CanvasPanInertia.RtsGestureUnavailable).c_str(), nullptr);
						Design::Notice("##whiteboard-touchpad-requirement",
							IA(I18nKey.SettingsUI.Draw.General.CanvasPanInertia.TouchpadRequirement).c_str(), nullptr);
						auto& panPreferences = drawingOptions.Whiteboard.PanInertia;
						Inkeys::Drawing::Draw3::CanvasPanInertiaOptions panInertia{
							panPreferences.Enabled.load(), panPreferences.Mouse.load(), panPreferences.Touchpad.load(),
							panPreferences.Touch.load(), panPreferences.Pen.load(), panPreferences.PenTail.load() };
						if (Design::RenderCanvasPanInertia(panInertia).Changed())
						{
							// 隐藏内联区仅改变有效惯性，保存全部设备偏好以便重新启用。
							panPreferences.Enabled = panInertia.enabled;
							panPreferences.Mouse = panInertia.mouse;
							panPreferences.Touchpad = panInertia.touchpad;
							panPreferences.Touch = panInertia.touch;
							panPreferences.Pen = panInertia.pen;
							panPreferences.PenTail = panInertia.penTail;
							Inkeys::Drawing::Draw3::ProductHost().SetCanvasPanInertiaOptions(panInertia);
							QueueConfigWrite();
						}

						Design::SectionHeader(IA(I18nKey.SettingsUI.Draw.Haptics.N).c_str());
						auto& haptics = Inkeys::config.Drawing.Haptics;
						bool drawingHaptics = haptics.Drawing, buttonHaptics = haptics.Buttons;
						const bool drawingHapticsChanged = Design::ToggleRow(SettingRows::绘制时震动反馈.id,
							IA(SettingRows::绘制时震动反馈.title).c_str(), nullptr, "\ue8d7", drawingHaptics);
						const bool buttonHapticsChanged = Design::ToggleRow(SettingRows::按钮震动反馈.id,
							IA(SettingRows::按钮震动反馈.title).c_str(), nullptr, "\ue8d7", buttonHaptics);
						if (drawingHapticsChanged || buttonHapticsChanged)
						{
							haptics.Drawing = drawingHaptics;
							haptics.Buttons = buttonHaptics;
							Inkeys::Drawing::Draw3::ProductHost().SetHapticPreferences(drawingHaptics, buttonHaptics);
							QueueConfigWrite();
						}
					}
					Design::SectionHeader(IA(I18nKey.SettingsUI.Related.Section).c_str());
					if (effectsPage)
					{
						if (Design::NavigationRow("##related-performance", IA(I18nKey.SettingsUI.Related.Performance).c_str(), nullptr, "\ued9b"))
							related = Design::RelatedSetting::Performance;
					}
					else if (Design::NavigationRow("##related-device", IA(I18nKey.SettingsUI.Related.Device).c_str(), nullptr, "\uec8d"))
						related = Design::RelatedSetting::Device;
					break;
				}

				// 插件
				case settingTabEnum::tab4:
				{
					const auto renderPluginHeader = [&](const char* title,
						const char* subtitle, const wchar_t* sourceUrl = nullptr, const char* inlineLinkLabel = nullptr)
						{
							if (Design::IconButton("##plugin-back", "\uf15b"))
								settingPlugInTab = settingPlugInTabEnum::tabPlug1;
							// 给出 inlineLinkLabel 时链接与版本号同行；否则沿用标题下方单独一行的 GitHub 链接。
							if (sourceUrl && inlineLinkLabel)
							{
								if (Design::PageHeaderWithLink(title, subtitle, inlineLinkLabel))
									ShellExecuteW(nullptr, nullptr, sourceUrl, nullptr, nullptr, SW_SHOW);
							}
							else
							{
								Design::PageHeader(title, subtitle);
								if (sourceUrl && Design::HyperlinkButton("GitHub"))
									ShellExecuteW(nullptr, nullptr, sourceUrl, nullptr, nullptr, SW_SHOW);
							}
							Design::PageContentStart();
						};
					const auto renderPluginOverviewCard = [&](const char* id,
						const char* title, const string& status, const char* description,
						int iconIndex, int target, const char* note = nullptr)
						{
							string overviewDescription = status;
							if (!overviewDescription.empty() && description && *description)
								overviewDescription += "\n";
							if (description) overviewDescription += description;
							// 沿用 Inkeys2 的四个 PluginFlag PNG 及原有纹理索引。
							if (Design::NavigationRow(id, title, overviewDescription.c_str(), nullptr,
								(ImTextureID)(intptr_t)TextureSettingSign[iconIndex], IM_COL32_WHITE, note))
								settingPlugInTab = target;
						};
					const auto renderToggleCard = [&](const char* id, const char* title,
						const char* description, const char* glyph, bool& value, auto&& changed, const char* note = nullptr)
						{
							if (Design::ToggleRow(id, title, description, glyph, value, note))
								changed(value);
						};

					switch (settingPlugInTab)
					{
					case settingPlugInTabEnum::tabPlug1:
					{
						Design::PageHeader(IA(I18nKey.SettingsUI.PlugIn.N).c_str());
						Design::PageContentStart();
						// “内置插件”块：三张内置卡片，之后是内置第三方插件（IslandCaller、SecRandom）；都不受第三方插件服务开关影响。
						Design::SectionHeader(IA(I18nKey.SettingsUI.PlugIn.ThirdParty.BuiltinSection).c_str());
						// PPT 演示助手回到插件页：概览卡沿用版本号状态行与原 PluginFlag 纹理。
						const wstring pptComVersion = GetPptComVersion();
						const string pptStatus = pptComVersion.substr(0, 7) == L"Error: "
							? IA(I18nKey.SettingsUI.PlugIn.PPTHelper.VersionError)
							: utf16ToUtf8(pptComVersion);
						renderPluginOverviewCard(SettingRows::PptHelper.id,
							IA(SettingRows::PptHelper.title).c_str(), pptStatus,
							IA(I18nKey.SettingsUI.PlugIn.PPTHelper.E).c_str(), 5,
							settingPlugInTabEnum::tabPlug2, IA(I18nKey.SettingsUI.PlugIn.PPTHelper.SupportNote).c_str());
						renderPluginOverviewCard(SettingRows::SuperTop.id,
							IA(SettingRows::SuperTop.title).c_str(), "20260202a",
							IA(I18nKey.SettingsUI.PlugIn.SuperTop.E).c_str(), 10,
							settingPlugInTabEnum::tabSuperTop, IA(I18nKey.SettingsUI.PlugIn.SuperTop.SupportNote).c_str());
						renderPluginOverviewCard(SettingRows::Ddb.id,
							IA(SettingRows::Ddb.title).c_str(),
							utf16ToUtf8(ddbInteractionSetList.DdbEdition),
							IA(I18nKey.SettingsUI.PlugIn.DesktopDrawpadBlocker.E).c_str(), 8,
							settingPlugInTabEnum::tabPlugDDB);

						if (std::string opened = Inkeys::UI::Setting::Plugins::DrawBuiltinRows(QueueConfigWrite, g_pd3dDevice); !opened.empty())
						{
							settingThirdPartyPlugin = std::move(opened);
							settingPlugInTab = settingPlugInTabEnum::tabThirdParty;
						}

						// 第三方插件块：服务关闭时是介绍、风险警告与启用按钮；开启时是服务块与插件列表。点某一行进入它的详情子页。
						// 打开目录与网址走设置页已有的后台队列，不在渲染线程上调用 ShellExecute。
						const auto pluginShellOpen = [](const std::wstring& target) { QueueShellExecute(target); };
						// “立即重启”与侧栏的“重启软件”相同：直接重启，不另行确认。
						const auto pluginRestart = [] { Inkeys::UI::Setting::Hide(); RestartProgram(); };
						if (std::string opened = Inkeys::UI::Setting::Plugins::DrawOverview(QueueConfigWrite, pluginShellOpen, pluginRestart, g_pd3dDevice);
							!opened.empty())
						{
							settingThirdPartyPlugin = std::move(opened);
							settingPlugInTab = settingPlugInTabEnum::tabThirdParty;
						}
						break;
					}

					case settingPlugInTabEnum::tabThirdParty:
					{
						const auto header = Inkeys::UI::Setting::Plugins::GetDetailHeader(settingThirdPartyPlugin);
						if (!header.found)
						{
							// 插件目录已被移走：回到概览页。
							settingPlugInTab = settingPlugInTabEnum::tabPlug1;
							break;
						}
						// 页头：名称后同一行是状态胶囊，下面是版本号。
						if (Design::IconButton("##plugin-back", "\uf15b"))
							settingPlugInTab = settingPlugInTabEnum::tabPlug1;
						Design::PageHeaderWithChip(header.title.c_str(), header.subtitle.c_str(), header.chip.c_str(),
							static_cast<Design::ChipTone>(header.chipTone));
						Design::PageContentStart();
						// 插件设置项的取值写盘同样交给后台队列，退出时与配置写盘一样会排空。
						Inkeys::UI::Setting::Plugins::DrawDetail(settingThirdPartyPlugin, QueueConfigWrite,
							[](const std::wstring& target) { QueueShellExecute(target); },
							[](const std::string& pluginId)
							{
								SettingBusinessCommand command;
								command.kind = SettingBusinessKind::WritePluginSettings;
								command.value = pluginId;
								QueueBusiness(std::move(command));
							}, QueuePluginPackage);
						break;
					}

					case settingPlugInTabEnum::tabPlug2:
					{
						const auto& ppt = I18nKey.SettingsUI.PlugIn.PPTHelper;
						// 本帧只取一次版本快照，判断错误与生成文案都用同一份。
						const wstring pptComVersion = GetPptComVersion();
						const string pptVersionText = pptComVersion.substr(0, 7) == L"Error: "
							? IA(ppt.VersionError) : utf16ToUtf8(pptComVersion);
						// 详细介绍链接与版本号同行。
						renderPluginHeader(IA(ppt.N).c_str(), pptVersionText.c_str(),
							L"https://www.inkeys.top/version/introduction/pptcom3.html", IA(ppt.Details).c_str());
						// 提示与告警放在页头下、分区之前（同 DDB 授权告警位置）：权限提示固定显示，版本异常与管理员告警按检测结果出现。
						if (Design::Notice("##ppt-setup-notice", IA(ppt.TipTitle).c_str(), IA(ppt.Tip).c_str(),
							ImFluentInfoSeverity_Informational, IA(ppt.Solve).c_str()))
							ShellExecuteW(nullptr, nullptr, L"https://www.inkeys.top/tutorial/ppt-com",
								nullptr, nullptr, SW_SHOW);
						if (Design::ConditionalBlock block{"##ppt-version-visibility", pptComVersion.substr(0, 7) == L"Error: "}; block)
						{
							const string error = IA(ppt.Error) + utf16ToUtf8(pptComVersion);
							Design::Notice("##ppt-version-error", IA(ppt.VersionError).c_str(),
								block.RetainText("description", error.c_str()), ImFluentInfoSeverity_Warning);
						}
						if (Design::ConditionalBlock block{"##ppt-admin-visibility", pptRunAsAdminDetected.load()}; block)
						{
							if (Design::Notice("##ppt-admin-notice", IA(ppt.WarnTitle).c_str(), IA(ppt.Warn).c_str(),
								ImFluentInfoSeverity_Warning, IA(ppt.Solve).c_str()))
								ShellExecuteW(nullptr, nullptr, L"https://www.inkeys.top/tutorial/ppt-admin",
									nullptr, nullptr, SW_SHOW);
						}
						Design::SectionHeader(IA(ppt.UseSection).c_str());
						// 总开关只在启动时读取：关闭后不再加载 PptCOM，也就不会识别放映。
						bool pptEnable = Inkeys::config.PlugIn.PPTHelper.Enable;
						renderToggleCard(SettingRows::PptEnable.id, IA(SettingRows::PptEnable.title).c_str(),
							IA(SettingRows::PptEnable.description).c_str(), "\uf4e4", pptEnable, [&](bool value)
							{
								Inkeys::config.PlugIn.PPTHelper.Enable = value;
								QueueConfigWrite();
							}, IA(I18nKey.SettingsUI.Design.NextStartupRequired).c_str());
						// 放映时控件的显示、位置与缩放在“窗口与显示器 → 放映场景”里设置，这里给一个跳转。
						if (Design::NavigationRow(SettingRows::PptPresentationScene.id, IA(SettingRows::PptPresentationScene.title).c_str(),
							IA(SettingRows::PptPresentationScene.description).c_str(), "\uedff"))
							navigateTo({ Design::PageId::Window, Design::Section::WindowPresentationScene });
						break;
					}

					case settingPlugInTabEnum::tabSuperTop:
					{
						renderPluginHeader(IA(I18nKey.SettingsUI.PlugIn.SuperTop.N).c_str(),
							"20260202a");
						Design::Notice("##super-top-notice",
							IA(I18nKey.SettingsUI.PlugIn.SuperTop.N).c_str(),
							IA(I18nKey.SettingsUI.PlugIn.SuperTop.Warn).c_str(),
							ImFluentInfoSeverity_Warning);
						Design::SectionHeader(
							IA(I18nKey.SettingsUI.PlugIn.SuperTop.Capability.N).c_str());
						const string superTopDescription = hasSuperTop
							? IA(I18nKey.SettingsUI.PlugIn.SuperTop.Capability.SuperTopE1)
							: IA(I18nKey.SettingsUI.PlugIn.SuperTop.Capability.SuperTopE2);
						bool superTopEnable = Inkeys::config.PlugIn.SuperTop.Enable;
						renderToggleCard(SettingRows::SuperTopEnable.id,
							IA(SettingRows::SuperTopEnable.title).c_str(),
							superTopDescription.c_str(), "\uf601",
							superTopEnable, [&](bool value)
							{
								Inkeys::config.PlugIn.SuperTop.Enable = value;
								QueueConfigWrite();
							}, IA(I18nKey.SettingsUI.PlugIn.SuperTop.Capability.SuperTopNote).c_str());
						break;
					}

					case settingPlugInTabEnum::tabPlugDDB:
					{
						const auto& ddb = I18nKey.SettingsUI.PlugIn.DesktopDrawpadBlocker;
						auto& ddbConfig = Inkeys::config.PlugIn.DesktopDrawpadBlocker;
						renderPluginHeader(
							IA(I18nKey.SettingsUI.PlugIn.DesktopDrawpadBlocker.N).c_str(),
							utf16ToUtf8(ddbInteractionSetList.DdbEdition).c_str(),
							L"https://github.com/Alan-CRL/DesktopDrawpadBlocker");
						Design::Notice("##ddb-license-notice",
							IA(ddb.LicenseTitle).c_str(),
							IA(ddb.LicenseDescription).c_str(),
							ImFluentInfoSeverity_Warning);

						Design::SectionHeader(IA(ddb.UseSection).c_str());
						bool ddbEnable = ddbConfig.Enable;
						renderToggleCard(SettingRows::DdbEnable.id, IA(SettingRows::DdbEnable.title).c_str(),
							IA(SettingRows::DdbEnable.description).c_str(), "\uf869",
							ddbEnable, [&](bool value)
							{
								// 开关值由 ConfigureDdb 入队时写入配置并冻结快照。
								SettingBusinessCommand command;
								command.kind = SettingBusinessKind::ConfigureDdb;
								command.flag = value;
								command.secondaryFlag = ddbConfig.RunAsAdmin;
								command.text = pluginPath
									+ L"DesktopDrawpadBlocker\\DesktopDrawpadBlocker.exe";
								command.directory = pluginPath + L"DesktopDrawpadBlocker";
								command.parameters = GetCurrentExePath();
								command.digest = ddbInteractionSetList.DdbSHA256;
								QueueBusiness(std::move(command));
							});

						Design::SectionHeader(IA(ddb.GeneralSection).c_str());
						bool ddbRunAsAdmin = ddbConfig.RunAsAdmin;
						renderToggleCard(SettingRows::DdbAdmin.id, IA(SettingRows::DdbAdmin.title).c_str(),
							IA(SettingRows::DdbAdmin.description).c_str(), "\ue78f",
							ddbRunAsAdmin, [&](bool value)
							{
								// RestartDdb 入队时冻结配置快照，先持久化再重启插件。
								ddbConfig.RunAsAdmin = value;
								SettingBusinessCommand command;
								command.kind = SettingBusinessKind::RestartDdb;
								command.flag = value;
								command.text = pluginPath
									+ L"DesktopDrawpadBlocker\\DesktopDrawpadBlocker.exe";
								QueueBusiness(std::move(command));
							});
						{
							const int sleepTime = ddbConfig.SleepTime;
							int intervalIndex = sleepTime == 500 ? 0
								: (sleepTime == 1000 ? 1
									: (sleepTime == 3000 ? 2
										: (sleepTime == 10000 ? 4 : 3)));
							const int previousIntervalIndex = intervalIndex;
							vector<string> intervals{
								IA(ddb.IntervalShort), IA(ddb.IntervalMediumShort), IA(ddb.IntervalMedium), IA(ddb.IntervalMediumLong), IA(ddb.IntervalLong)
							};
							if (Design::ComboRow(SettingRows::DdbInterval.id,
								IA(SettingRows::DdbInterval.title).c_str(),
								IA(SettingRows::DdbInterval.description).c_str(), "\ued88",
								intervalIndex, intervals)
								&& previousIntervalIndex != intervalIndex)
							{
								if (intervalIndex == 0) ddbConfig.SleepTime = 500;
								else if (intervalIndex == 1) ddbConfig.SleepTime = 1000;
								else if (intervalIndex == 2) ddbConfig.SleepTime = 3000;
								else if (intervalIndex == 4) ddbConfig.SleepTime = 10000;
								else ddbConfig.SleepTime = 5000;
								// WriteDdb 入队时同时冻结并写入 main.json。
								QueueDdbWriteInteraction(true, false);
							}
						}

						Design::SectionHeader(IA(ddb.PrecisionSection).c_str());
						struct DdbInterceptRow
						{
							const char* id;
							const char* title;
							const char* description;
							IdtAtomic<bool>* value;
							const char* note = nullptr;
						};
						// 数组保存稳定 key，不能保存临时译文的 c_str 指针。
						const DdbInterceptRow interceptRows[] = {
							{ SettingRows::DdbSeewo3.id, SettingRows::DdbSeewo3.title, nullptr,
								&ddbConfig.Intercept.SeewoWhiteboard3Floating },
							{ SettingRows::DdbSeewo5.id, SettingRows::DdbSeewo5.title, nullptr,
								&ddbConfig.Intercept.SeewoWhiteboard5Floating },
							{ SettingRows::DdbSeewo5c.id, SettingRows::DdbSeewo5c.title, nullptr,
								&ddbConfig.Intercept.SeewoWhiteboard5CFloating },
							{ SettingRows::DdbPincoSidebar.id, SettingRows::DdbPincoSidebar.title, nullptr,
								&ddbConfig.Intercept.SeewoPincoSideBarFloating },
							{ SettingRows::DdbPincoDrawing.id, SettingRows::DdbPincoDrawing.title, SettingRows::DdbPincoDrawing.description,
								&ddbConfig.Intercept.SeewoPincoDrawingFloating },
							{ SettingRows::DdbSeewoPpt.id, SettingRows::DdbSeewoPpt.title, nullptr,
								&ddbConfig.Intercept.SeewoPPTFloating },
							{ SettingRows::DdbIwbAssistant.id, SettingRows::DdbIwbAssistant.title, nullptr,
								&ddbConfig.Intercept.SeewoIwbAssistantFloating },
							{ SettingRows::DdbYiou.id, SettingRows::DdbYiou.title, SettingRows::DdbYiou.description,
								&ddbConfig.Intercept.YiouBoardFloating },
							{ SettingRows::DdbAiclass.id, SettingRows::DdbAiclass.title, nullptr,
								&ddbConfig.Intercept.AiClassFloating },
							{ SettingRows::DdbClassinx.id, SettingRows::DdbClassinx.title, nullptr,
								&ddbConfig.Intercept.ClassInXFloating },
							{ SettingRows::DdbIntelligentClass.id, SettingRows::DdbIntelligentClass.title, SettingRows::DdbIntelligentClass.description, &ddbConfig.Intercept.IntelligentClassFloating },
							{ SettingRows::DdbChangyan4.id, SettingRows::DdbChangyan4.title, SettingRows::DdbChangyan4.description,
								&ddbConfig.Intercept.ChangYanFloating, ddb.AdministratorNote },
							{ SettingRows::DdbChangyan5.id, SettingRows::DdbChangyan5.title, SettingRows::DdbChangyan5.description,
								&ddbConfig.Intercept.ChangYan5Floating, ddb.AdministratorNote },
							{ SettingRows::DdbIclass30Sidebar.id, SettingRows::DdbIclass30Sidebar.title, SettingRows::DdbIclass30Sidebar.description, &ddbConfig.Intercept.Iclass30SidebarFloating },
							{ SettingRows::DdbIclass30Drawing.id, SettingRows::DdbIclass30Drawing.title, SettingRows::DdbIclass30Drawing.description,
								&ddbConfig.Intercept.Iclass30Floating, ddb.AdministratorNote },
							{ SettingRows::DdbSeewoDesktopSidebar.id, SettingRows::DdbSeewoDesktopSidebar.title, SettingRows::DdbSeewoDesktopSidebar.description,
								&ddbConfig.Intercept.SeewoDesktopSideBarFloating, ddb.AdministratorNote },
							{ SettingRows::DdbSeewoDesktopDrawing.id, SettingRows::DdbSeewoDesktopDrawing.title, SettingRows::DdbSeewoDesktopDrawing.description,
								&ddbConfig.Intercept.SeewoDesktopDrawingFloating, ddb.AdministratorNote }
						};
						bool interceptChanged = false;
						for (const auto& row : interceptRows)
						{
							const auto title = IA(row.title);
							const auto description = row.description ? IA(row.description) : string{};
							const auto note = row.note ? IA(row.note) : string{};
							bool value = *row.value;
							if (Design::ToggleRow(row.id, title.c_str(), row.description ? description.c_str() : nullptr, "\uee65", value, row.note ? note.c_str() : nullptr))
							{
								*row.value = value;
								interceptChanged = true;
							}
						}
						if (interceptChanged)
						{
							// WriteDdb 入队时同时冻结并写入 main.json。
							QueueDdbWriteInteraction(true, false);
						}
						break;
					}
					}
					break;
				}

				case settingTabEnum::tabComponent:
				{
					const auto& component = I18nKey.SettingsUI.Component;
					Design::PageHeader(IA(component.N).c_str());
					// 标题下是组件列表（内层滚动视口），主栏预览固定在页面底部：外层内容恰好填满正文视口而不再滚动，
					// 拖动滚动与滚轮自然落到内层。列表与其他页面一样伸到正文窗口底边，预览主栏浮在列表之上；
					// 列表底部留白使滚到底时最后一项停在主栏本体上方一个行距。属性面板与 More 向上展开时同样盖在列表之上。
					// 主栏本体与覆盖区的悬停须在列表提交前归还给预览，列表控件才不会与预览同时受理。
					Inkeys::UI::Setting::ComponentEditor::ClaimOverlayHover();
					float componentPageBottom = 0.0F, componentPageLeft = 0.0F, componentPreviewBottom = 0.0F, componentLibraryTail = 0.0F;
					{
						const float libraryWidth = ImGui::GetContentRegionAvail().x;
						const ImVec2 libraryOrigin = ImGui::GetCursorScreenPos();
						componentPageLeft = libraryOrigin.x;
						// 与其他页面一致：滚动区伸到正文窗口右缘与底边（滚动条贴窗口右缘），底部留白放进滚动内容。
						// 子窗口裁剪取父级 ClipRect，先放宽到正文窗口外框，在 EndChild 后恢复。
						const ImRect parentClip = ImGui::GetCurrentWindow()->ClipRect;
						const ImRect outer = contentWindow->OuterRectClipped;
						ImGui::PushClipRect(parentClip.Min, outer.Max, false);
						// 按外层未滚动时的位置计算：旧滚动值（如外层测高滞后的一帧）不会让高度多算，外层下一帧即回到 0。
						const float libraryTop = libraryOrigin.y + contentWindow->Scroll.y;
						componentPageBottom = std::floor(contentWindow->InnerRect.Max.y - contentWindow->WindowPadding.y) - 1.0F
							- contentWindow->Scroll.y;
						// 预览块贴底：垃圾桶胶囊下沿到正文底边留一个行距（与最后一项到主栏的间隙一致）。
						// 主栏本体顶取上一帧已确认的几何（相机只增不减）；首帧无预览时留白取最小值，下一帧即让出主栏。
						componentPreviewBottom = Inkeys::UI::Setting::ComponentEditor::BlockBottom(contentWindow->InnerRect.Max.y);
						const float previewBodyTop = componentPreviewBottom - Inkeys::UI::Setting::ComponentEditor::ReservedHeight();
						const float libraryBottom = contentWindow->Pos.y + contentWindow->Size.y;
						const float libraryHeight = std::floor(libraryBottom - libraryTop);
						// 列表被主栏盖住的部分（到主栏本体顶上方一个行距为止）补进底部留白，滚到底时与列表停在主栏上方时一致。
						componentLibraryTail = contentWindow->WindowPadding.y
							+ (std::max)(0.0F, std::floor(libraryBottom - (previewBodyTop - Design::Pixels(Design::RowGap))));
						const float libraryRight = contentWindow->Pos.x + contentWindow->Size.x;
						Design::BeginScrollChild("##component-library", { (std::max)(libraryWidth, libraryRight - libraryOrigin.x),
							(std::max)(Design::Pixels(1.0F), libraryHeight) }, ImGuiChildFlags_None, ImGuiWindowFlags_None, false, false, false,
							Design::PageScrollbarAlpha(pageMotion) * pageTransition.Opacity());
						// 内容宽度固定为页面宽度：无论滚动条是否出现，卡片都与其他页面同宽。
						auto* library = ImGui::GetCurrentWindow();
						const float bodyRight = library->Pos.x + libraryWidth;
						library->WorkRect.Max.x = (std::min)(library->WorkRect.Max.x, bodyRight);
						library->ParentWorkRect.Max.x = (std::min)(library->ParentWorkRect.Max.x, bodyRight);
						library->ContentRegionRect.Max.x = (std::min)(library->ContentRegionRect.Max.x, bodyRight);
						// 首块前的间隙属于滚动内容，与卡片之间的行距相同：零高度占位只留下一个 ItemSpacing.y。
						ImGui::Dummy({ 0.0F, 0.0F });
					}
					using namespace Inkeys::UI::Bar;
					auto& buttons = DesktopBarInstance().barButtonSet;
					auto layout = buttons.ReadBarLayout();
					const auto catalog = buttons.GetLayoutCatalog();
					// 提交一次编辑：设置页运行在共享渲染线程，Applied 后交设置业务队列写盘；
					// 过期快照丢弃本次操作。之后统一重读已发布的规范布局。返回是否已应用。
					auto applyLayout = [&](const BarLayoutModel& next, bool resetLegacy = false)
					{
						if (!layout) return false;
						const auto result = buttons.ApplyBarLayout(*layout, next, resetLegacy);
						const bool applied = result == decltype(result)::Applied;
						if (applied) QueueConfigWrite();
						layout = buttons.ReadBarLayout();
						return applied;
					};
					searchRow.scroll = ImGui::GetCurrentWindow();
					const int componentFrame = ImGui::GetFrameCount();
					if (componentPageFrame != componentFrame - 1 || ImGui::GetTime() - componentResetArmedAt > 3.0)
						componentResetArmed = false;
					componentPageFrame = componentFrame;

					if (Design::NavigationRow(SettingRows::ComponentShortcut.id, IA(SettingRows::ComponentShortcut.title).c_str(),
						IA(component.ShortcutDescription).c_str(), "\ue05c"))
						navigateTo({ Design::PageId::Appearance, Design::Section::AppearanceStyle });
					const std::string resetLabel = IA(componentResetArmed ? component.ResetConfirm : component.ResetButton);
					if (Design::ButtonRow(SettingRows::ComponentReset.id, IA(SettingRows::ComponentReset.title).c_str(),
						IA(component.ResetDescription).c_str(), "\uf13d", resetLabel.c_str(), componentResetArmed) && layout)
					{
						if (componentResetArmed)
						{
							// 重置当前尺寸固定区及共用扩展区，同时清空旧组件开关。
							applyLayout(Reset(layout->sizeMode), true);
							// 属性面板列表两种尺寸共用，一并恢复默认；预览的面板监视会取消进行中的面板拖动。
							if (const auto panels = buttons.ReadPanelLayout())
							{
								PanelLayoutValues defaults;
								for (std::size_t i = 0; i < defaults.lists.size(); ++i)
									defaults.lists[i] = DefaultList(static_cast<PanelListId>(i));
								if (!(*panels == defaults))
								{
									const auto result = buttons.ApplyPanelLayout(*panels, defaults);
									if (result == decltype(result)::Applied) QueueConfigWrite();
								}
							}
							componentResetArmed = false;
						}
						else
						{
							componentResetArmed = true;
							componentResetArmedAt = ImGui::GetTime();
						}
					}

					// 组件库目录：前四个分类固定，之后按插件动态追加；“全部”按此顺序连续排列。
					// 插件注册的组件排在最后，每个插件一个分类（从 5 起），页签名是插件名称（有插件组件时才有这些栏）。
					struct ComponentEntry
					{
						const char* id;
						int group;
						const char* glyph;
						const char* title;
						const char* shortText;
						const char* description;
						const char* note;
						// 插件组件的文字由插件提供：上面三个文字字段直接是 UTF-8 文本，不是多语言键。
						bool literal = false;
					};
					const ComponentEntry builtinEntries[]
					{
						{ SettingRows::ComponentUserDivider.id, 1, "\uebd0", SettingRows::ComponentUserDivider.title, component.DividerShort, component.DividerDescription, nullptr },
						{ SettingRows::ComponentExplorer.id, 2, "\uf42e", SettingRows::ComponentExplorer.title, component.ExplorerShort, component.ExplorerDescription, nullptr },
						{ SettingRows::ComponentTaskmgr.id, 2, "\ue9e0", SettingRows::ComponentTaskmgr.title, component.TaskManagerShort, component.TaskManagerDescription, nullptr },
						{ SettingRows::ComponentControl.id, 2, "\uf6a9", SettingRows::ComponentControl.title, component.ControlPanelShort, component.ControlPanelDescription, nullptr },
						{ SettingRows::ComponentDesktop.id, 2, "\uf359", SettingRows::ComponentDesktop.title, component.ShowDesktopShort, component.ShowDesktopDescription, nullptr },
						{ SettingRows::ComponentLockWorkStation.id, 2, "\ue78f", SettingRows::ComponentLockWorkStation.title, component.LockScreenShort, component.LockScreenDescription, nullptr },
						{ SettingRows::ComponentKeyboardesc.id, 2, "\uf4b8", SettingRows::ComponentKeyboardesc.title, component.EscapeShort, component.EscapeDescription, nullptr },
						{ SettingRows::ComponentKeyboardAltF4.id, 2, "\uf4b8", SettingRows::ComponentKeyboardAltF4.title, component.AltF4Short, component.AltF4Description, nullptr },
						{ SettingRows::ComponentNamePicker.id, 3, "\uf5a8", SettingRows::ComponentNamePicker.title, component.NamePickerShort, component.NamePickerDescription, component.NamePickerRequirement },
						{ SettingRows::ComponentClassislandSettings.id, 4, "\uf6a9", SettingRows::ComponentClassislandSettings.title, component.ClassIslandSettingsShort, component.ClassIslandSettingsDescription, nullptr },
						{ SettingRows::ComponentClassislandProfile.id, 4, "\uf3dd", SettingRows::ComponentClassislandProfile.title, component.ClassIslandProfileShort, component.ClassIslandProfileDescription, nullptr },
						{ SettingRows::ComponentClassislandClassswap.id, 4, "\uf3dd", SettingRows::ComponentClassislandClassswap.title, component.ClassIslandSwapShort, component.ClassIslandSwapDescription, component.ClassIslandSwapNote },
					};
					// 插件组件取自进程级目录，只在目录有增删时重取一次（取的是内存快照；设置页在共享渲染线程上，
					// 这里不读盘、不调用插件）。目录变化时主栏一侧会请求设置页重画。
					struct PluginLibraryEntry { std::string id, pluginId, title, description; Inkeys::Plugin::BarIcon icon; };
					static std::vector<PluginLibraryEntry> pluginLibrary;
					static std::uint64_t pluginLibraryRevision = 0;
					if (const auto revision = Inkeys::Plugin::GlobalBarCatalog().StructureRevision(); revision != pluginLibraryRevision)
					{
						pluginLibrary.clear();
						for (const auto& item : Inkeys::Plugin::GlobalBarCatalog().Snapshot())
							pluginLibrary.push_back({ item.id, item.pluginId, utf16ToUtf8(item.title), utf16ToUtf8(item.description), item.icon });
						pluginLibraryRevision = revision;
					}
					constexpr int firstPluginGroup = 5;
					std::vector<ComponentEntry> entries(std::begin(builtinEntries), std::end(builtinEntries));
					// 只列出桌面主栏实例确实登记为插件组件的那些：与内置组件撞号而被跳过的不列，
					// 否则同一个 ID 会出现两张卡片。布局里的未知按钮不在目录里，这里自然不出现。
					// 按插件第一次出现的顺序给每个插件分一个分类。
					std::vector<std::string> pluginGroups;
					for (const auto& item : pluginLibrary)
					{
						if (!buttons.PluginComponentState(item.id)) continue;
						auto group = std::find(pluginGroups.begin(), pluginGroups.end(), item.pluginId);
						if (group == pluginGroups.end()) group = pluginGroups.insert(pluginGroups.end(), item.pluginId);
						entries.push_back({ item.id.c_str(), firstPluginGroup + static_cast<int>(group - pluginGroups.begin()), "\uf133",
							item.title.c_str(), item.description.c_str(), item.description.c_str(), nullptr, true });
					}
					auto entryText = [](const ComponentEntry& entry, const char* field)
					{
						return entry.literal ? std::string(field) : IA(field);
					};
					auto isDivider = [](const char* id) { return std::string_view(id) == Inkeys::BarButtonId::UserDivider; };
					// 左侧图标与主栏上的按钮同款（用户 2026-12-15）：内置组件取主栏注册时用的同一份 SVG 资源，插件组件取它注册的
					// SVG / PNG；单色 SVG 的占位色换成设置页正文色，随深浅色变化。分割线仍用 Fluent 字形。
					// canvasDip 是图标位边长，contentDip 是图标所占的大小（与 Fluent 字形的视觉大小相近）。
					auto entryIcon = [&](const ComponentEntry& entry, float canvasDip, float contentDip) -> ImTextureID
					{
						if (isDivider(entry.id)) return 0;
						const int canvas = (std::max)(1, static_cast<int>(std::lround(Design::Pixels(canvasDip))));
						const int content = (std::max)(1, static_cast<int>(std::lround(Design::Pixels(contentDip))));
						const ImU32 text = Design::TextPrimary;
						// ImU32 是 0xAABBGGRR，换成 0xAARRGGBB（连同正文色的不透明度）。
						const std::uint32_t color = (text & 0xFF000000u) | ((text & 0xFFu) << 16) | (text & 0xFF00u) | ((text >> 16) & 0xFFu);
						const std::string key = std::string("component:") + entry.id + (canvasDip > 28.0F ? ":card" : ":row");
						if (!entry.literal)
						{
							const std::string* svg = BuiltinComponentIconSvg(entry.id);
							return svg ? static_cast<ImTextureID>(Inkeys::UI::Setting::IconTextures::Svg(g_pd3dDevice, key, *svg, color, canvas, content)) : 0;
						}
						const auto plugin = std::find_if(pluginLibrary.begin(), pluginLibrary.end(), [&](const auto& item) { return item.id == entry.id; });
						if (plugin == pluginLibrary.end()) return 0;
						const Inkeys::Plugin::BarIcon& icon = plugin->icon;
						if (icon.kind == Inkeys::Plugin::BarIconKind::Svg)
							return icon.svg ? static_cast<ImTextureID>(Inkeys::UI::Setting::IconTextures::Svg(g_pd3dDevice, key, *icon.svg, color, canvas, content)) : 0;
						return icon.png ? static_cast<ImTextureID>(Inkeys::UI::Setting::IconTextures::Png(g_pd3dDevice, key, *icon.png, canvas, content)) : 0;
					};
					// 组件看 B1/More（含隐藏）；用户分割线看 A1/B1/A2。
					auto present = [&](const char* id)
					{
						if (!layout) return false;
						auto any = [&](Segment segment)
						{
							return std::ranges::any_of((*layout)[segment], [&](const auto& entry) { return entry.Id == id; });
						};
						return isDivider(id) ? any(Segment::A1) || any(Segment::B1) || any(Segment::A2)
							: any(Segment::B1) || any(Segment::More);
					};
					// 无实例：“+”按 AutoAdd 加入（B1 已有 ≥2 个组件时进 More）；有实例：删除全部。分割线没有“+”。
					auto actionGlyph = [&](const ComponentEntry& entry) -> const char*
					{
						if (present(entry.id)) return "\uf34c";
						return isDivider(entry.id) ? nullptr : "\uf109";
					};
					auto runAction = [&](const ComponentEntry& entry)
					{
						if (!layout) return;
						if (present(entry.id))
							applyLayout(isDivider(entry.id) ? RemoveUserDividers(*layout) : RemoveAllOf(*layout, entry.id, catalog));
						else if (!isDivider(entry.id))
							if (auto next = AutoAdd(*layout, entry.id, catalog))
							{
								// 已应用且新组件以可见项进了 More（B1 已有 ≥2 个组件）时展开预览的 More；被拒时不展开。
								if (applyLayout(*next) && std::ranges::any_of((*next)[Segment::More],
									[&](const auto& item) { return item.Id == entry.id && item.Visible; }))
									Inkeys::UI::Setting::ComponentEditor::RevealMore();
							}
					};
					const std::string addTooltip = IA(component.AddTooltip), removeTooltip = IA(component.RemoveTooltip);
					auto beginDrag = [&](const ComponentEntry& entry)
					{
						Inkeys::UI::Setting::ComponentEditor::BeginLibraryDrag(entry.id, ImGui::GetIO().MousePos,
							ImGui::GetIO().MouseSource == ImGuiMouseSource_TouchScreen);
					};

					// 卡片与条目：鼠标越阈值即拖动；触摸/笔需按住静止才抓起，否则交给页面滚动。
					bool libraryHolding = false;
					Design::SectionHeader(IA(component.AddSection).c_str());
					std::vector<std::string> tabs{ IA(component.TabAll), IA(component.BuiltinSection), IA(component.TabDesktop),
						"NamePicker", "ClassIsland" };
					// 每个有组件的插件一栏，页签名是插件名称；没有任何插件组件时页面与没有插件时完全一样。
					for (const std::string& pluginId : pluginGroups) tabs.push_back(Inkeys::UI::Setting::Plugins::DisplayNameOf(pluginId));
					componentLibraryTab = std::clamp(componentLibraryTab, 0, static_cast<int>(tabs.size()) - 1);
					Design::TabStrip("component-library-tabs", tabs, componentLibraryTab);
					if (componentLibraryTab == 0)
					{
						// “全部”：不分小节，所有卡片按 Tab 顺序连续排成一个矩形卡片网格，说明使用精简文案。
						const float gap = Design::Pixels(Design::ComponentCardGap), minimumWidth = Design::Pixels(Design::ComponentCardMinimumWidth),
							cardHeight = Design::Pixels(Design::ComponentCardHeight);
						{
							const float available = ImGui::GetContentRegionAvail().x;
							const int columns = (std::max)(1, static_cast<int>((available + gap) / (minimumWidth + gap)));
							const float cardWidth = std::floor((available - gap * static_cast<float>(columns - 1)) / static_cast<float>(columns));
							ImVec2 rowOrigin = ImGui::GetCursorScreenPos();
							int column = 0;
							for (const auto& entry : entries)
							{
								const std::string title = entryText(entry, entry.title), shortText = entryText(entry, entry.shortText);
								const char* glyph = actionGlyph(entry);
								Design::ComponentCardSpec spec;
								spec.title = title.c_str();
								spec.description = shortText.c_str();
								spec.glyph = entry.glyph;
								spec.iconTexture = entryIcon(entry, 32.0F, 24.0F);
								spec.actionGlyph = glyph;
								spec.actionTooltip = present(entry.id) ? removeTooltip.c_str() : addTooltip.c_str();
								spec.actionEnabled = layout.has_value();
								ImGui::SetCursorScreenPos({ rowOrigin.x + static_cast<float>(column) * (cardWidth + gap), rowOrigin.y });
								bool dragStarted = false, holding = false;
								if (Design::ComponentCard(entry.id, spec, { cardWidth, cardHeight }, layout ? &dragStarted : nullptr, true, &holding))
									runAction(entry);
								libraryHolding |= holding;
								// 开始拖动后交给预览宿主：浮起的是按当前尺寸样式绘制的按钮图标。
								if (dragStarted) beginDrag(entry);
								if (++column == columns)
								{
									column = 0;
									rowOrigin.y += cardHeight + gap;
								}
							}
							if (column > 0) rowOrigin.y += cardHeight + gap;
							// 卡片逐个 Dummy 已登记内容范围；这里把光标放回网格下方并补一个零尺寸项。
							ImGui::SetCursorScreenPos({ rowOrigin.x, rowOrigin.y + Design::Pixels(8.0F) });
							ImGui::Dummy({ 0.0F, 0.0F });
						}
					}
					else
					{
						// 专属 Tab：整行条目，说明使用完整段落，前置条件放在补充说明。
						if (componentLibraryTab == 4)
							Design::Notice("##classisland-protocol-notice", "ClassIsland",
								IA(component.ClassIslandProtocolNote).c_str(), ImFluentInfoSeverity_Informational);
						for (const auto& entry : entries)
						{
							if (entry.group != componentLibraryTab) continue;
							const std::string title = entryText(entry, entry.title), description = entryText(entry, entry.description);
							const std::string note = entry.note ? IA(entry.note) : std::string{};
							const char* glyph = actionGlyph(entry);
							const std::string& tooltip = present(entry.id) ? removeTooltip : addTooltip;
							const ImVec2 rowTop = ImGui::GetCursorScreenPos();
							const float rowWidth = ImGui::GetContentRegionAvail().x;
							bool actionHovered = false;
							Design::SettingRow(entry.id, title.c_str(), description.c_str(), entry.glyph, 32.0F, 32.0F,
								[&](const Inkeys::UI::Setting::LayoutRect& bounds)
								{
									if (!glyph) return;
									ImFluent::BeginDisabled(!layout);
									const bool clicked = Design::IconButton("##action", glyph, { bounds.Width(), bounds.Height() });
									ImFluent::EndDisabled();
									actionHovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
									if (actionHovered) ImFluent::SetItemTooltip("%s", tooltip.c_str());
									if (clicked) runAction(entry);
								}, Design::Card, Design::Stroke, entryIcon(entry, 24.0F, 20.0F), IM_COL32_WHITE, false, note.empty() ? nullptr : note.c_str());
							// 整行（操作键之外）作为拖动源；行尾间隙不计入。
							const float rowBottom = ImGui::GetCursorScreenPos().y - Design::Pixels(Design::RowGap);
							ImGui::PushID(entry.id);
							bool holding = false;
							const bool rowDrag = layout && Design::DragSourceOverlay("##row-drag", rowTop,
								{ rowTop.x + rowWidth, rowBottom }, actionHovered, true, &holding);
							libraryHolding |= holding;
							ImGui::PopID();
							if (rowDrag) beginDrag(entry);
						}
					}
					// 触摸/笔按住卡片等待抓起时手指静止不产生输入，逐帧请求渲染以推进按住计时。
					if (libraryHolding) Inkeys::UI::RenderPipeline::Request(Inkeys::UI::RenderPipeline::Client::Settings);
					// 底部留白放进滚动内容：正文底部内边距加上被预览主栏盖住的高度，滚动区本身伸到窗口底边。
					ImGui::Dummy({ 0.0F, componentLibraryTail });
					ImGui::EndChild();
					ImGui::PopClipRect();
					// 主栏预览贴页面底部（胶囊下沿到正文底边一个行距），在列表之后提交以盖住列表。
					ImGui::SetCursorScreenPos({ componentPageLeft, ImGui::GetCursorScreenPos().y });
					Inkeys::UI::Setting::ComponentEditor::Draw(contentWindow, QueueConfigWrite,
						pageTransition.Opacity(), blockContentInput || holdingPage, componentPreviewBottom);
					// 伸进 gutter/底部内边距的部分不计入页面内容范围，外层不产生横向或纵向滚动。
					{
						auto* page = ImGui::GetCurrentWindow();
						page->DC.CursorMaxPos.x = (std::min)(page->DC.CursorMaxPos.x, page->WorkRect.Max.x);
						page->DC.CursorMaxPos.y = (std::min)(page->DC.CursorMaxPos.y, componentPageBottom);
					}
					break;
				}
				case settingTabEnum::tabPerformance:
				{
					Design::PageHeader(IA(I18nKey.SettingsUI.Performance.N).c_str());
					{
						// 设备性能看板：报告版本未变时 Host 不复制；数据与写盘都在绘制侧，设置页只读。
						static Inkeys::Drawing::Draw3::DevicePerformance::Report performanceReport;
						static std::uint64_t performanceRevision = 0;
						if (Inkeys::Drawing::Draw3::ProductHost().DevicePerformanceSnapshot(performanceRevision, performanceReport))
							performanceRevision = performanceReport.revision;
						Design::PerformanceDashboardInput dashboard;
						dashboard.report = &performanceReport;
						// 软件调试页的预览：只替换显示用的报告，真实记录与统计照常进行。
						Inkeys::Drawing::Draw3::DevicePerformance::Report previewReport;
						const auto preview = Design::PerformanceDashboardPreviewSelection();
						const bool previewing = preview != Design::PerformanceDashboardPreview::Off;
						if (previewing)
						{
							previewReport = Design::MakePerformanceDashboardPreview(preview, Inkeys::config.Drawing.FrameRate.load());
							dashboard.report = &previewReport;
						}
						dashboard.recordingEnabled = Inkeys::config.Drawing.DevicePerformanceRecording.load();
						dashboard.delta = navigationDelta;
						dashboard.animationsEnabled = Experimental.Inkeys3.AnimationEnable;
						dashboard.animationRate = Experimental.Inkeys3.AnimationSpeedRate;
						const auto events = Design::RenderPerformanceDashboard(dashboard);
						// 预览时开关与清除只作用于虚拟显示，不改动真实记录、账本和文件。
						if (events.recordingChanged && !previewing)
						{
							Inkeys::config.Drawing.DevicePerformanceRecording = events.recordingEnabled;
							// 即时生效：关闭后绘制线程不再累加、不再写盘。
							Inkeys::Drawing::Draw3::ProductHost().SetDevicePerformanceRecording(events.recordingEnabled);
							QueueConfigWrite();
						}
						if (events.clearRequested && !previewing) Inkeys::Drawing::Draw3::ProductHost().ClearDevicePerformance();
					}
					Design::SectionHeader(IA(I18nKey.SettingsUI.Performance.FrameRateSection).c_str());
					// 界面帧率与画布帧率并联在同一张卡片里；两项各自的生效时机不变。
					Design::BeginRowGroup("##frame-rate-group", 2);
					int interfaceFrameIndex = Inkeys::config.UI.FrameRate.load() == 30 ? 0 : 1;
					if (Design::ComboRow(SettingRows::InterfaceFrameRate.id, IA(SettingRows::InterfaceFrameRate.title).c_str(),
						IA(SettingRows::InterfaceFrameRate.description).c_str(), "\ue9e0", interfaceFrameIndex,
						{ "30 FPS", "60 FPS" + IA(I18nKey.SettingsUI.Design.RecommendedSuffix) }))
					{
						const int frameRate = interfaceFrameIndex == 0 ? 30 : 60;
						Inkeys::config.UI.FrameRate = frameRate;
						Inkeys::UI::RenderPipeline::SetFrameRate(frameRate);
						QueueConfigWrite();
					}
					const int canvasFrameRates[]{ 30, 60, 120, 240 };
					const int canvasFrameRate = Inkeys::config.Drawing.FrameRate.load();
					int canvasFrameIndex = canvasFrameRate == 30 ? 0 : canvasFrameRate == 60 ? 1 : canvasFrameRate == 240 ? 3 : 2;
					if (Design::ComboRow(SettingRows::CanvasFrameRate.id, IA(SettingRows::CanvasFrameRate.title).c_str(),
						IA(SettingRows::CanvasFrameRate.description).c_str(), "\ue9e0", canvasFrameIndex,
						{ "30 FPS", "60 FPS", "120 FPS" + IA(I18nKey.SettingsUI.Design.RecommendedSuffix), "240 FPS" },
						IA(I18nKey.SettingsUI.Design.RestartRequired).c_str()))
					{
						Inkeys::config.Drawing.FrameRate = canvasFrameRates[canvasFrameIndex];
						QueueConfigWrite();
					}
					Design::EndRowGroup();
					Design::SectionHeader(IA(I18nKey.SettingsUI.Performance.RenderingSection).c_str());
					// 启动偏好统一保存，运行中的画布继续使用已建立的设备与交换链。
					auto& draw3Config = Inkeys::config.Experimental.Inkeys3.Draw3;
					const auto& renderingText = I18nKey.SettingsUI.Performance;
					// 只需提示重启生效的行也保留 i 样式，不把提示提升为说明文字。
					const string restartRequired = IA(I18nKey.SettingsUI.Design.RestartRequired);
					{
						// 存储值固定（0 自动 / 1 硬件 / 2 软件 / 3 兼容一），下拉按 自动 / 硬件 / 兼容一 / 软件 显示。
						using AccelerationPreference = Inkeys::Draw3RenderAccelerationPreference;
						constexpr AccelerationPreference accelerationOrder[]{ AccelerationPreference::Automatic,
							AccelerationPreference::Hardware, AccelerationPreference::HardwareCompatibility, AccelerationPreference::Software };
						const int storedAcceleration = draw3Config.RenderAcceleration.load();
						int accelerationIndex = 0;
						for (int index = 0; index < 4; ++index)
							if (static_cast<int>(accelerationOrder[index]) == storedAcceleration) accelerationIndex = index;
						// 内联区：常驻 i 提示；兆芯开关只对自动/硬件加速有意义，兼容一（已强制兼容）与软件加速下收起并保留值。
						const string accelerationInfo = IA(renderingText.RenderAcceleration.Info);
						const string zhaoxinTitle = IA(I18nKey.SettingsUI.Experimental.Draw3.ZhaoxinCompatibility.N);
						const string zhaoxinDescription = IA(I18nKey.SettingsUI.Experimental.Draw3.ZhaoxinCompatibility.E);
						bool zhaoxinChanged = false;
						const bool zhaoxinApplies = accelerationOrder[accelerationIndex] == AccelerationPreference::Automatic
							|| accelerationOrder[accelerationIndex] == AccelerationPreference::Hardware;
						const auto accelerationDetails = Design::InlineStack(Design::InlineInfo(accelerationInfo.c_str()),
							Design::InlineToggle("##draw3-zhaoxin", zhaoxinTitle.c_str(), zhaoxinDescription.c_str(), restartRequired.c_str(),
								Experimental.Inkeys3.EnableZhaoxinCompatibility, zhaoxinChanged, "##draw3-zhaoxin-visibility", zhaoxinApplies));
						if (Design::ComboRow(SettingRows::Draw3Acceleration.id, IA(SettingRows::Draw3Acceleration.title).c_str(),
							nullptr, "\uf359", accelerationIndex,
							{ IA(renderingText.RenderAcceleration.Automatic) + IA(I18nKey.SettingsUI.Design.RecommendedSuffix),
								IA(renderingText.RenderAcceleration.Hardware), IA(renderingText.RenderAcceleration.HardwareCompatibility),
								IA(renderingText.RenderAcceleration.Software) },
							restartRequired.c_str(), true, true, -1, &accelerationDetails))
						{
							draw3Config.RenderAcceleration = static_cast<int>(accelerationOrder[std::clamp(accelerationIndex, 0, 3)]);
							QueueConfigWrite();
						}
						if (zhaoxinChanged)
						{
							Inkeys::config.Experimental.Inkeys3.Draw3.EnableZhaoxinCompatibility = Experimental.Inkeys3.EnableZhaoxinCompatibility;
							QueueConfigWrite();
						}
					}
					// GPU 偏好与 GPU 调度优先级并联在同一张卡片里；高性能档的黄色提示放在卡片上方。
					// 适配器偏好只作用于硬件尝试顺序（软件加速档不读取）；按性能页约定不置灰。
					// GPU 调度档位与电源节流即时生效：写入配置后立即应用到本进程，无需重启。
					{
						const auto applyProcessScheduling = [&draw3Config]()
						{
							(void)Inkeys::Helper::ApplyProcessScheduling(
								Inkeys::Helper::NormalizeGpuSchedulingTier(draw3Config.GpuSchedulingPriority.load()),
								draw3Config.DisablePowerThrottling.load());
						};
						const auto& adapterText = renderingText.AdapterPreference;
						const auto& schedulingText = renderingText.GpuSchedulingPriority;
						int schedulingTier = static_cast<int>(Inkeys::Helper::NormalizeGpuSchedulingTier(draw3Config.GpuSchedulingPriority.load()));
						if (schedulingTier == static_cast<int>(Inkeys::Helper::GpuSchedulingTier::Performance))
							Design::Notice("##gpu-scheduling-performance", IA(schedulingText.PerformanceNotice).c_str(), nullptr,
								ImFluentInfoSeverity_Warning);
						Design::BeginRowGroup("##gpu-group", 2);
						int adapterPreference = draw3Config.AdapterPreference.load();
						if (Design::ComboRow(SettingRows::Draw3AdapterPreference.id, IA(SettingRows::Draw3AdapterPreference.title).c_str(),
							IA(SettingRows::Draw3AdapterPreference.description).c_str(), "\uf359", adapterPreference,
							{ IA(adapterText.Automatic) + IA(I18nKey.SettingsUI.Design.RecommendedSuffix),
								IA(adapterText.Integrated), IA(adapterText.Discrete) },
							restartRequired.c_str()))
						{
							draw3Config.AdapterPreference = adapterPreference;
							QueueConfigWrite();
						}
						const string schedulingInfo = IA(schedulingText.Info);
						if (Design::ComboRow(SettingRows::GpuSchedulingPriority.id, IA(SettingRows::GpuSchedulingPriority.title).c_str(), IA(SettingRows::GpuSchedulingPriority.description).c_str(),
							"\uf359", schedulingTier,
							{ IA(schedulingText.Standard), IA(schedulingText.Balanced) + IA(I18nKey.SettingsUI.Design.RecommendedSuffix),
								IA(schedulingText.Performance) },
							schedulingInfo.c_str()))
						{
							draw3Config.GpuSchedulingPriority = schedulingTier;
							applyProcessScheduling();
							QueueConfigWrite();
						}
						Design::EndRowGroup();
						bool disablePowerThrottling = draw3Config.DisablePowerThrottling.load();
						if (Design::ToggleRow(SettingRows::DisablePowerThrottling.id, IA(SettingRows::DisablePowerThrottling.title).c_str(),
							IA(SettingRows::DisablePowerThrottling.description).c_str(), "\uf359", disablePowerThrottling))
						{
							draw3Config.DisablePowerThrottling = disablePowerThrottling;
							applyProcessScheduling();
							QueueConfigWrite();
						}
					}

					Design::SectionHeader(IA(renderingText.AdvancedSection).c_str());
					{
						bool unthrottledMouseMove = Inkeys::config.Experimental.Inkeys3.Draw3.UnthrottledMouseMoveWhileDrawing;
						if (Design::ToggleRow(SettingRows::Draw3UnthrottledMouseMove.id, IA(SettingRows::Draw3UnthrottledMouseMove.title).c_str(),
							IA(SettingRows::Draw3UnthrottledMouseMove.description).c_str(), "\uf359", unthrottledMouseMove))
						{
							Inkeys::config.Experimental.Inkeys3.Draw3.UnthrottledMouseMoveWhileDrawing = unthrottledMouseMove;
							SyncDraw3State(); // 即时生效：随光标设置下发到窗口线程。
							QueueConfigWrite();
						}
					}

					Design::SectionHeader(IA(renderingText.LowLevelSection).c_str());
					RenderDraw3InputMode(inputOsVersion, restartRequired);
					// 所有组合都允许选择，便携版换到其他系统时由启动链自动回退；这里只提示不兼容（警告）与系统条件（信息）。
					using Inkeys::Draw3PresentationPreference;
					const bool win8OrLater = inputOsVersion.majorVersion > 6 ||
						(inputOsVersion.majorVersion == 6 && inputOsVersion.minorVersion >= 2);
					int presentation = draw3Config.PresentationMode.load();
					if (presentation == static_cast<int>(Draw3PresentationPreference::DirectComposition) && !win8OrLater)
						Design::Notice("##draw3-presentation-dcomp-unsupported",
							IA(renderingText.PresentationMode.DcompUnsupported).c_str(), nullptr, ImFluentInfoSeverity_Warning);
					else if (presentation == static_cast<int>(Draw3PresentationPreference::Win7Dwm))
					{
						if (win8OrLater)
						{
							const string windowsName = inputOsVersion.majorVersion == 6
								? (inputOsVersion.minorVersion == 2 ? "8" : "8.1")
								: (inputOsVersion.buildNumber >= 22000 ? "11" : "10");
							string warning;
							try { warning = vformat(IA(renderingText.PresentationMode.Win7dwmUnsupportedFormat), make_format_args(windowsName)); }
							catch (const format_error&) { warning = IA(renderingText.PresentationMode.Win7dwmUnsupportedFormat); }
							Design::Notice("##draw3-presentation-win7dwm-unsupported", warning.c_str(), nullptr,
								ImFluentInfoSeverity_Warning);
						}
						else Design::Notice("##draw3-presentation-win7dwm-aero",
							IA(renderingText.PresentationMode.Win7dwmAeroRequired).c_str(), nullptr);
					}
					if (Design::ComboRow(SettingRows::Draw3Presentation.id, IA(SettingRows::Draw3Presentation.title).c_str(),
						nullptr, "\uf359", presentation,
						{ IA(renderingText.PresentationMode.Automatic) + IA(I18nKey.SettingsUI.Design.RecommendedSuffix),
							"DirectComposition", "Win7dwm", "UpdateLayeredWindow" },
						restartRequired.c_str(), true, true))
					{
						draw3Config.PresentationMode = presentation;
						QueueConfigWrite();
					}
					const auto& whiteboardPresentationText = renderingText.WhiteboardPresentationMode;
					int whiteboardPresentation = draw3Config.WhiteboardPresentationMode.load();
					if (!win8OrLater && whiteboardPresentation == static_cast<int>(Inkeys::Draw3WhiteboardPresentationPreference::DirectComposition))
						Design::Notice("##draw3-whiteboard-presentation-dcomp-unsupported",
							IA(whiteboardPresentationText.DcompUnsupported).c_str(), nullptr, ImFluentInfoSeverity_Warning);
					if (Design::ComboRow(SettingRows::Draw3WhiteboardPresentation.id, IA(SettingRows::Draw3WhiteboardPresentation.title).c_str(),
						nullptr, "\uf359", whiteboardPresentation,
						{ IA(renderingText.PresentationMode.Automatic) + IA(I18nKey.SettingsUI.Design.RecommendedSuffix),
							"DirectComposition", IA(whiteboardPresentationText.Manual) },
						restartRequired.c_str(), true, true))
					{
						draw3Config.WhiteboardPresentationMode = whiteboardPresentation;
						QueueConfigWrite();
					}
					// 五档对应三个后端各自的配置键；手改出的混合组合不选中任何档，原值保留。
					int alignment = Inkeys::Draw3CompositionAlignIndex(draw3Config.UlwCompositionAlign.load(),
						draw3Config.Win7DwmCompositionAlign.load(), draw3Config.DcompCompositionAlign.load());
					const auto& alignText = renderingText.CompositionAlign;
					if (Design::ComboRow(SettingRows::Draw3CompositionAlign.id, IA(SettingRows::Draw3CompositionAlign.title).c_str(),
						nullptr, "\uf359", alignment,
						{ IA(alignText.Always) + IA(I18nKey.SettingsUI.Design.RecommendedSuffix), IA(alignText.Off),
							IA(alignText.UlwOnly), IA(alignText.Win7dwmOnly), IA(alignText.DcompOnly) },
						restartRequired.c_str(), true, true))
					{
						const auto choice = Inkeys::Draw3CompositionAlignFromIndex(alignment);
						draw3Config.UlwCompositionAlign = choice.ulw;
						draw3Config.Win7DwmCompositionAlign = choice.win7Dwm;
						draw3Config.DcompCompositionAlign = choice.dcomp;
						QueueConfigWrite();
					}
					if (Design::ToggleRow(SettingRows::Draw3WaitableWait.id, IA(SettingRows::Draw3WaitableWait.title).c_str(),
						IA(SettingRows::Draw3WaitableWait.description).c_str(), "\uf359", Experimental.Inkeys3.EnableWaitableWait, restartRequired.c_str()))
					{
						Inkeys::config.Experimental.Inkeys3.Draw3.EnableWaitableWait = Experimental.Inkeys3.EnableWaitableWait;
						QueueConfigWrite();
					}
					if (Design::ToggleRow(SettingRows::Draw3UlwAsyncReadback.id, IA(SettingRows::Draw3UlwAsyncReadback.title).c_str(),
						nullptr, "\uf359", Experimental.Inkeys3.EnableUlwAsyncReadback, restartRequired.c_str(), nullptr, true))
					{
						Inkeys::config.Experimental.Inkeys3.Draw3.EnableUlwAsyncReadback = Experimental.Inkeys3.EnableUlwAsyncReadback;
						QueueConfigWrite();
					}
					if (Design::ToggleRow(SettingRows::Draw3UlwMultiStepCommit.id, IA(SettingRows::Draw3UlwMultiStepCommit.title).c_str(),
						IA(SettingRows::Draw3UlwMultiStepCommit.description).c_str(), "\uf359", Experimental.Inkeys3.EnableUlwMultiStepCommit))
					{
						Inkeys::config.Experimental.Inkeys3.Draw3.EnableUlwMultiStepCommit = Experimental.Inkeys3.EnableUlwMultiStepCommit;
						SyncDraw3State();
						QueueConfigWrite();
					}
					Design::SectionHeader(IA(I18nKey.SettingsUI.Related.Section).c_str());
					if (Design::NavigationRow("##related-cache", IA(I18nKey.SettingsUI.Related.Cache).c_str(), nullptr, "\uf4f8"))
						related = Design::RelatedSetting::Cache;
					break;
				}
				case settingTabEnum::tabExperimental:
				{
					Design::PageHeader(IA(I18nKey.SettingsUI.Experimental.N).c_str());
					Design::SectionHeader("Inkeys3");

					// 仅在实际拖动或键盘调整后取整，直达本页不应改写既有精度。
					bool animationRateActive = false;
					if (Experimental.Inkeys3.AnimationEnable &&
						Design::SliderRow(SettingRows::AnimationRate.id, IA(SettingRows::AnimationRate.title).c_str(),
							IA(SettingRows::AnimationRate.description).c_str(), "\ue9e0", Experimental.Inkeys3.AnimationSpeedRate,
							0.1F, 5.0F, animationRateActive, "%.1fx"))
					{
						auto& rate = Experimental.Inkeys3.AnimationSpeedRate;
						rate = round(rate * 10.0F) / 10.0F;
						if (fabs(rate - static_cast<float>(Inkeys::config.Experimental.Inkeys3.UI3.Animation.SpeedRate.load())) > 0.0001F)
						{
							Inkeys::config.Experimental.Inkeys3.UI3.Animation.SpeedRate = static_cast<double>(rate);
							Inkeys::UI::Bar::SetAnimationOptions(Experimental.Inkeys3.AnimationEnable, rate);
							Experimental.Inkeys3.AnimationSpeedSavePending = true;
						}
					}
					if (!animationRateActive && Experimental.Inkeys3.AnimationSpeedSavePending)
					{
						QueueConfigWrite();
						Experimental.Inkeys3.AnimationSpeedSavePending = false;
					}

					Experimental.Inkeys3.AllowFractionalFontSize =
						Inkeys::config.Experimental.Inkeys3.UI3.AllowFractionalFontSize.load();
					if (Design::ToggleRow(SettingRows::AllowFractionalFontSize.id,
						IA(SettingRows::AllowFractionalFontSize.title).c_str(),
						IA(SettingRows::AllowFractionalFontSize.description).c_str(),
						"\uf7e4", Experimental.Inkeys3.AllowFractionalFontSize))
					{
						Inkeys::config.Experimental.Inkeys3.UI3.AllowFractionalFontSize = Experimental.Inkeys3.AllowFractionalFontSize;
						// 只发轻请求，由现有渲染 owner 更新字号缓存与脏区。
						DesktopBarInstance().UpdateRendering(false);
						Inkeys::UI::PageControl::NotifyLayoutChanged();
						QueueConfigWrite();
					}

					break;
				}
				case settingTabEnum::tab8:
				{
					Design::PageHeader(IA(I18nKey.SettingsUI.Sponsor.N).c_str());
					Design::PageContentStart();
					const float sponsorWidth = min(ImGui::GetContentRegionAvail().x,
						700.0F * settingGlobalScale);
					const float sponsorAspect = settingSign[9].width > 0
						? static_cast<float>(settingSign[9].height)
							/ static_cast<float>(settingSign[9].width)
						: 0.56F;
					const bool sponsorCardVisible = Design::BeginCard("##sponsor-card",
						{ sponsorWidth, 0.0F }, ImFluentCardStyle_Filled);
					if (sponsorCardVisible)
					{
						const float imageWidth = ImGui::GetContentRegionAvail().x;
						ImGui::Image((ImTextureID)(intptr_t)TextureSettingSign[9],
							{ imageWidth, imageWidth * sponsorAspect });
					}
					Design::EndCard();
					Design::RenderSponsorThanks(IA(I18nKey.SettingsUI.Sponsor.Thanks).c_str(), sponsorWidth);
					break;
				}
				case settingTabEnum::tab9:
				{
					Design::PageHeader(IA(I18nKey.SettingsUI.DebugSoftware.N).c_str());
					Design::SectionHeader(IA(I18nKey.SettingsUI.DebugSoftware.RenderingSection).c_str());
					if (Design::ToggleRow(SettingRows::ExperimentalDirtyDebug.id, IA(SettingRows::ExperimentalDirtyDebug.title).c_str(),
						IA(SettingRows::ExperimentalDirtyDebug.description).c_str(), "\uee86", Experimental.Inkeys3.DebugMode))
					{
						Inkeys::config.Experimental.Inkeys3.UI3.Debug.Enable = Experimental.Inkeys3.DebugMode;
						Inkeys::UI::Bar::SetDebugOptions(Experimental.Inkeys3.DebugMode, Experimental.Inkeys3.ShowFrameRate);
						Inkeys::Drawing::Draw3::NotifyLayerDebugDisplayChanged();
						// 翻页控件复用同一脏区调试开关（不显示帧率），运行中切换也必须同步，与启动路径一致。
						Inkeys::UI::Ppt::SetDebugEnabled(Experimental.Inkeys3.DebugMode);
						QueueConfigWrite();
					}
					if (Design::ConditionalBlock block{"##debug-frame-rate-visibility", Experimental.Inkeys3.DebugMode}; block)
					{
						if (Design::ToggleRow("##experimental-frame-rate", IA(I18nKey.SettingsUI.DebugSoftware.FrameRate.N).c_str(),
								IA(I18nKey.SettingsUI.DebugSoftware.FrameRate.E).c_str(), "\ue9e0", Experimental.Inkeys3.ShowFrameRate))
						{
							Inkeys::config.Experimental.Inkeys3.UI3.Debug.ShowFrameRate = Experimental.Inkeys3.ShowFrameRate;
							Inkeys::UI::Bar::SetDebugOptions(Experimental.Inkeys3.DebugMode, Experimental.Inkeys3.ShowFrameRate);
							QueueConfigWrite();
						}
					}
					bool delayWaiting = Inkeys::config.Experimental.Inkeys3.UI3.Debug.DelayWaitingOperations;
					if (Design::ToggleRow("##debug-delay-waiting", IA(I18nKey.SettingsUI.DebugSoftware.DelayWaiting.N).c_str(),
						IA(I18nKey.SettingsUI.DebugSoftware.DelayWaiting.E).c_str(), "\ue9e0", delayWaiting))
					{
						Inkeys::config.Experimental.Inkeys3.UI3.Debug.DelayWaitingOperations = delayWaiting;
						QueueConfigWrite();
					}
					Design::SectionHeader(IA(I18nKey.SettingsUI.DebugSoftware.CanvasSection).c_str());
					Experimental.Inkeys3.CanvasDebug = IsCanvasDebugEnabled();
					if (Design::ToggleRow(SettingRows::ExperimentalCanvasDebug.id, IA(SettingRows::ExperimentalCanvasDebug.title).c_str(),
						IA(SettingRows::ExperimentalCanvasDebug.description).c_str(), "\ue9e0", Experimental.Inkeys3.CanvasDebug))
					{
						// 热生效且不持久化：每次启动都需要重新打开；同步 Draw3 与主栏按钮，不需要重启。
						SetCanvasDebugEnabled(Experimental.Inkeys3.CanvasDebug);
					}
					{
						// 性能看板预览：只替换性能页看板的显示数据，不影响记录与统计；不写配置，重启恢复“默认”。
						auto& preview = Design::PerformanceDashboardPreviewSelection();
						int previewIndex = static_cast<int>(preview);
						if (Design::ComboRow("##debug-perf-dashboard-preview", IA(I18nKey.SettingsUI.DebugSoftware.PerformancePreview.N).c_str(),
							IA(I18nKey.SettingsUI.DebugSoftware.PerformancePreview.E).c_str(), "\ue9e0", previewIndex,
							{ IA(I18nKey.SettingsUI.DebugSoftware.PerformancePreview.Off), IA(I18nKey.SettingsUI.DebugSoftware.PerformancePreview.Empty),
							  IA(I18nKey.SettingsUI.DebugSoftware.PerformancePreview.Ample), IA(I18nKey.SettingsUI.DebugSoftware.PerformancePreview.Moderate),
							  IA(I18nKey.SettingsUI.DebugSoftware.PerformancePreview.Tight), IA(I18nKey.SettingsUI.DebugSoftware.PerformancePreview.Overloaded),
							  IA(I18nKey.SettingsUI.DebugSoftware.PerformancePreview.Previous) }))
							preview = static_cast<Design::PerformanceDashboardPreview>(std::clamp(previewIndex, 0,
								static_cast<int>(Design::PerformanceDashboardPreview::Count) - 1));
					}
					Design::SectionHeader(IA(I18nKey.SettingsUI.DebugSoftware.StatusIndicator.Section).c_str());
					// 只发布调试命令；条目和动画由主栏渲染线程独占，计数读取其原子快照。
					const int statusAction = Design::ButtonGroupRow("##status-indicator-debug",
						IA(I18nKey.SettingsUI.DebugSoftware.StatusIndicator.N).c_str(),
						IA(I18nKey.SettingsUI.DebugSoftware.StatusIndicator.E).c_str(), "\uf4a3", {
							{ "add", IA(I18nKey.SettingsUI.DebugSoftware.StatusIndicator.Add), false,
								Inkeys::UI::Bar::StatusIndicatorCount() >= 25 },
							{ "remove", IA(I18nKey.SettingsUI.DebugSoftware.StatusIndicator.Remove), false,
								Inkeys::UI::Bar::DebugStatusIndicatorCount() == 0 } });
					if (statusAction == 0) Inkeys::UI::Bar::DebugAddRandomStatusIndicator();
					else if (statusAction == 1) Inkeys::UI::Bar::DebugRemoveStatusIndicator();
					// 崩溃恢复测试：按当前“崩溃处理方式”处理，验证自动重启与墨迹恢复；确认框在业务 worker 上弹出。
					Design::SectionHeader(IA(I18nKey.SettingsUI.DebugSoftware.CrashTest.Section).c_str());
					const int crashTestAction = Design::ButtonGroupRow("##crash-recovery-test",
						IA(I18nKey.SettingsUI.DebugSoftware.CrashTest.N).c_str(),
						IA(I18nKey.SettingsUI.DebugSoftware.CrashTest.E).c_str(), "\uf869", {
							{ "wild-pointer", IA(I18nKey.SettingsUI.DebugSoftware.CrashTest.WildPointer), false, false },
							{ "draw3-fatal", IA(I18nKey.SettingsUI.DebugSoftware.CrashTest.Draw3Fatal), false, false },
							{ "ui-hang", IA(I18nKey.SettingsUI.DebugSoftware.CrashTest.UiHang), false, false } });
					if (crashTestAction == 0)
						QueueConfirmCrashTest(0, IW(I18nKey.SettingsUI.DebugSoftware.CrashTest.ConfirmWildPointer));
					else if (crashTestAction == 1)
						QueueConfirmCrashTest(1, IW(I18nKey.SettingsUI.DebugSoftware.CrashTest.ConfirmDraw3Fatal));
					else if (crashTestAction == 2)
						QueueConfirmCrashTest(2, IW(I18nKey.SettingsUI.DebugSoftware.CrashTest.ConfirmUiHang));
					Design::SectionHeader(IA(I18nKey.SettingsUI.DebugSoftware.ConsoleSection).c_str());
					const auto& snapshotText = I18nKey.SettingsUI.DebugSoftware.WindowSnapshot;
					const bool snapshotPending = settingBusinessQueue.WindowSnapshotPending();
					if (Design::ButtonGroupRow(SettingRows::WindowSnapshot.id, IA(SettingRows::WindowSnapshot.title).c_str(), "", "\uf869", {
						{ "record", IA(snapshotPending ? snapshotText.Pending : snapshotText.Record), false, snapshotPending } }) == 0)
					{
						lock_guard stateLock(settingStateMutex);
						if (settingSessionState.IsVisible())
							QueueBusiness({ SettingBusinessKind::CaptureWindowSnapshot });
					}
					const auto consoleToggle = [&](const char* id, const char* title, const char* description,
						bool& value, auto& saved)
					{
						if (Design::ToggleRow(id, title, description, "\uee6f", value,
							IA(I18nKey.SettingsUI.Design.RestartRequired).c_str()))
						{
							saved = value;
							QueueConfigWrite();
						}
					};
					consoleToggle("##console-touch-area", IA(I18nKey.SettingsUI.Experimental.ConsoleOutput.TouchArea.N).c_str(),
						IA(I18nKey.SettingsUI.Experimental.ConsoleOutput.TouchArea.E).c_str(),
						Experimental.Inkeys3.TouchAreaConsoleOutput, Inkeys::config.Experimental.Inkeys3.ConsoleOutput.TouchArea);
					consoleToggle("##console-ppt-com", IA(I18nKey.SettingsUI.Experimental.ConsoleOutput.PptCOM.N).c_str(),
						IA(I18nKey.SettingsUI.Experimental.ConsoleOutput.PptCOM.E).c_str(),
						Experimental.Inkeys3.PptCOMConsoleOutput, Inkeys::config.Experimental.Inkeys3.ConsoleOutput.PptCOM);
					consoleToggle("##console-draw3", IA(I18nKey.SettingsUI.Experimental.ConsoleOutput.Draw3.N).c_str(),
						IA(I18nKey.SettingsUI.Experimental.ConsoleOutput.Draw3.E).c_str(),
						Experimental.Inkeys3.Draw3ConsoleOutput, Inkeys::config.Experimental.Inkeys3.ConsoleOutput.Draw3);
					consoleToggle("##console-shape-recognition", IA(I18nKey.SettingsUI.Experimental.ConsoleOutput.ShapeRecognition.N).c_str(),
						IA(I18nKey.SettingsUI.Experimental.ConsoleOutput.ShapeRecognition.E).c_str(),
						Experimental.Inkeys3.ShapeRecognitionConsoleOutput, Inkeys::config.Experimental.Inkeys3.ConsoleOutput.ShapeRecognition);
					consoleToggle("测试触控反馈", IA(I18nKey.SettingsUI.Experimental.ConsoleOutput.Haptics.N).c_str(),
						IA(I18nKey.SettingsUI.Experimental.ConsoleOutput.Haptics.E).c_str(),
						Experimental.Inkeys3.HapticsConsoleOutput, Inkeys::config.Experimental.Inkeys3.ConsoleOutput.Haptics);
					consoleToggle("##console-cursor", IA(I18nKey.SettingsUI.Experimental.ConsoleOutput.Cursor.N).c_str(),
						IA(I18nKey.SettingsUI.Experimental.ConsoleOutput.Cursor.E).c_str(),
						Experimental.Inkeys3.CursorConsoleOutput, Inkeys::config.Experimental.Inkeys3.ConsoleOutput.Cursor);
					consoleToggle("##console-canvas-pan", IA(I18nKey.SettingsUI.Experimental.ConsoleOutput.CanvasPan.N).c_str(),
						IA(I18nKey.SettingsUI.Experimental.ConsoleOutput.CanvasPan.E).c_str(),
						Experimental.Inkeys3.CanvasPanConsoleOutput, Inkeys::config.Experimental.Inkeys3.ConsoleOutput.CanvasPan);
					consoleToggle("##console-contact-area", IA(I18nKey.SettingsUI.Experimental.ConsoleOutput.ContactArea.N).c_str(),
						IA(I18nKey.SettingsUI.Experimental.ConsoleOutput.ContactArea.E).c_str(),
						Experimental.Inkeys3.ContactAreaConsoleOutput, Inkeys::config.Experimental.Inkeys3.ConsoleOutput.ContactArea);
					consoleToggle("##console-input-trace", IA(I18nKey.SettingsUI.Experimental.ConsoleOutput.InputTrace.N).c_str(),
						IA(I18nKey.SettingsUI.Experimental.ConsoleOutput.InputTrace.E).c_str(),
						Experimental.Inkeys3.InputTraceConsoleOutput, Inkeys::config.Experimental.Inkeys3.ConsoleOutput.InputTrace);
					const auto displaySnapshot = Inkeys::Display::GetSnapshot();
					Design::SectionHeader(IA(I18nKey.SettingsUI.DebugSoftware.CanvasInformation).c_str());
					Inkeys::Drawing::Draw3::PresentationFallbackReport canvasFallback;
					auto canvasInformation = Inkeys::Drawing::Draw3::ProductHost().CanvasInformation(&canvasFallback);
					// 进程级 GPU 调度类与电源节流不属于画布 owner，取最近一次应用的缓存结果拼在末尾；显示与复制共用同一字符串。
					if (!canvasInformation.empty() && canvasInformation.back() != '\n') canvasInformation += '\n';
					canvasInformation += Inkeys::Helper::FormatProcessSchedulingInformation(Inkeys::Helper::LastProcessSchedulingResult());
					if (!canvasFallback.presentationWarning.empty())
						Design::Notice("##canvas-presentation-fallback", IA(I18nKey.SettingsUI.DebugSoftware.PresentationFallback).c_str(),
							canvasFallback.presentationWarning.c_str(), ImFluentInfoSeverity_Warning);
					{
						// 输入方式回退与呈现回退同位置提示：首选（手选取偏好，自动取解析结果）→ 实际后端 + 失败原因。
						using namespace Inkeys::Drawing::Draw3;
						const auto& inputText = I18nKey.SettingsUI.Performance.InputMode;
						const auto inputRuntime = ProductHost().RuntimeSnapshot();
						if (inputRuntime.inputFallback != InputFallback::None)
						{
							const auto preferenceName = [&](InputPreference value) -> string
							{
								switch (value)
								{
								case InputPreference::RealTimeStylus: return IA(inputText.RtsExtended);
								case InputPreference::Pointer: return "WM_POINTER";
								case InputPreference::MouseCompatibility: return IA(inputText.MouseCompatibility);
								default: return IA(inputText.Unavailable);
								}
							};
							string actualName;
							switch (inputRuntime.inputMode)
							{
							case HostInputMode::RtsExtended: actualName = IA(inputText.RtsExtended); break;
							case HostInputMode::RtsBasicXY: actualName = IA(inputText.RtsBasicXY); break;
							case HostInputMode::Pointer: actualName = "WM_POINTER"; break;
							case HostInputMode::Win32Mouse: actualName = IA(inputText.MouseCompatibility); break;
							default: actualName = IA(inputText.Unavailable); break;
							}
							const string preferredName = preferenceName(inputRuntime.inputPreference != InputPreference::Automatic
								? inputRuntime.inputPreference : inputRuntime.resolvedInputBackend);
							string warning;
							try { warning = vformat(IA(inputText.FallbackFormat), make_format_args(preferredName, actualName)); }
							catch (const format_error&) { warning = preferredName + " → " + actualName; }
							// 失败原因是位标志，同一次启动可能连续降级多项。
							for (const auto& [reason, key] : {
								pair{ InputFallback::PointerUnavailableOnOs, inputText.PointerUnavailableOnOs },
								pair{ InputFallback::PointerInitFailed, inputText.PointerInitFailed },
								pair{ InputFallback::RtsExtendedFailed, inputText.RtsExtendedFailed },
								pair{ InputFallback::RtsFailed, inputText.RtsFailed },
								pair{ InputFallback::MouseFailed, inputText.MouseFailed } })
								if (HasInputFallback(inputRuntime.inputFallback, reason)) warning += " " + IA(key);
							Design::Notice("##canvas-input-fallback", IA(I18nKey.SettingsUI.DebugSoftware.InputFallback).c_str(),
								warning.c_str(), ImFluentInfoSeverity_Warning);
						}
					}
					// 复用只读文本卡片的测量排版，独立ID避免与下方EDID卡片共享状态。
					ImGui::PushID("canvas-initialization");
					Design::RenderEdidCard(canvasInformation.c_str());
					Design::CopyButton("##copy-canvas-information", IA(I18nKey.Operate.Copy).c_str(), canvasInformation.c_str());
					ImGui::PopID();

					Design::SectionHeader(IA(I18nKey.SettingsUI.DebugSoftware.DisplayInformation).c_str());
					std::string edidText = "EDID (Extended Display Identification Data)\n";
					if (!displaySnapshot)
					{
						edidText += "显示快照不可用";
					}
					else
					{
						std::wstring summary = L"活动拓扑：";
						summary += Inkeys::Display::DisplayTopologyText(displaySnapshot->topology);
						summary += L" | 监视器数量：" + std::to_wstring(displaySnapshot->monitors.size());
						edidText += utf16ToUtf8(summary);

						for (std::size_t monitorIndex = 0; monitorIndex < displaySnapshot->monitors.size(); ++monitorIndex)
						{
							const auto& monitor = displaySnapshot->monitors[monitorIndex];
							const Inkeys::Display::ActiveDisplayTargetInfo* target = nullptr;
							if (monitor.targetIndex && *monitor.targetIndex < displaySnapshot->activeTargets.size())
								target = &displaySnapshot->activeTargets[*monitor.targetIndex];

							std::wstring monitorName = target && !target->monitorFriendlyName.empty()
								? target->monitorFriendlyName : L"未知显示器";
							std::wstring windowsMonitor = monitor.deviceName;
							const auto displayNamePosition = windowsMonitor.find(L"DISPLAY");
							if (displayNamePosition != std::wstring::npos)
								windowsMonitor.erase(0, displayNamePosition);

							std::wstring line = L"显示器 " + std::to_wstring(monitorIndex + 1);
							if (monitor.primary) line += L"（主）";
							line += L"：" + monitorName;
							line += L" | Windows " + windowsMonitor;
							line += L" | " + std::to_wstring(monitor.pixelWidth) + L"x" +
								std::to_wstring(monitor.pixelHeight) + L" px";
							line += L" | DPI (X/Y): " + std::to_wstring(monitor.effectiveDpiX) + L" × " +
								std::to_wstring(monitor.effectiveDpiY);
							if (monitor.physicalSize.available)
							{
								line += L" | 物理 " + std::to_wstring(monitor.physicalSize.widthCm) + L"x" +
									std::to_wstring(monitor.physicalSize.heightCm) + L" cm";
							}
							else
							{
								line += L" | 物理不可用（" + std::wstring(Inkeys::Display::PhysicalSizeUnavailableReasonText(
									monitor.physicalSize.unavailableReason)) + L"）";
							}
							line += L" | EDID " + std::wstring(Inkeys::Display::EdidStatusText(monitor.edid.status));
							line += L"，原始 " + std::to_wstring(monitor.edid.rawPhysicalWidthCm) + L"x" +
								std::to_wstring(monitor.edid.rawPhysicalHeightCm) + L" cm";

							edidText += "\n\n" + utf16ToUtf8(line);
						}
					}
					Design::RenderEdidCard(edidText.c_str());
					Design::CopyButton("##copy-display-edid", IA(I18nKey.Operate.Copy).c_str(), edidText.c_str());

					break;
				}
				}
				Design::SetRowLocator(nullptr);
				if (searchRow.id && search.reveal && !searchRow.found && ImGui::GetTime() >= search.highlightUntil)
					search.ClearTarget();
				if (searchRow.found && search.reveal)
				{
					search.reveal = false;
					search.highlightUntil = ImGui::GetTime() + 1.5;
				}
				// 等本帧业务写回与旧定位结束再切换，避免旧页消费新请求或保留旧行的字符串指针。
				if (related != Design::RelatedSetting::None && !holdingPage)
				{
					auto target = SettingRows::RelatedTarget(related);
					applyTarget(target);
					// 纯页面沿用该页记忆的滚动位置，只有搜索页面结果会要求回到顶部。
					if (target.kind == SettingSearch::Target::Kind::Page) search.ClearTarget();
					else search.SetTarget(std::move(target));
				}
				// 只淡出当前实际旧页内容，正文底色保持稳定；轨道透明度已在Begin中组合一次。
				if (holdingPage) Design::ApplyContentAlpha(ImGui::GetCurrentWindow(), pageTransition.Opacity());
				ImGui::EndChild();
				ImFluent::PopFont();
				Design::BindTextFonts(ImFontMain, ImFontStrong);
				Design::EndPageMotion();
				Design::CompleteHomeEntryLayout(homeMotion);
				ImGui::EndChild();
				ImGui::PopID();
				ImGui::PopID();
				ImGui::EndDisabled();
				ImGui::PopStyleVar();

				if (navigationState.overlayOpen)
				{
					ImGui::SetCursorPos({ Widgets::Dip(contentGeometry.left), Widgets::Dip(contentGeometry.top) });
					ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 8));
					ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 0.0F, 0.0F });
					ImGui::BeginChild("##settings-nav-scrim", { Widgets::Dip(contentGeometry.Width()), Widgets::Dip(contentGeometry.Height()) },
						ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
					if (ImGui::InvisibleButton("##dismiss-overlay", ImGui::GetContentRegionAvail()))
						navigationState.DismissOverlay();
					ImGui::EndChild();
					ImGui::PopStyleVar();
					ImGui::PopStyleColor();
				}
				if (holdingPage)
				{
					settingTab = requestedTab; destination = requestedDestination;
					settingPlugInTab = requestedPlugin; drawingSubpage = requestedDrawing;
				}
				}
				Design::RenderHomeEntryOverlay(homeMotion);
				Inkeys::UI::Setting::Design::BindTextFonts(ImFontDesignMain, ImFontDesignStrong);
				ImFluent::PushFont(ImFluentTextStyle_Body);
				synchronizeDestination();
				// 正文只渲染一次；若本帧关闭动画，导航使用已归位状态重新解析自己的几何。
				const auto navigationGeometry = Design::ResolveShellGeometry(static_cast<float>(SettingWindowWidth) / settingGlobalScale,
					static_cast<float>(SettingWindowHeight) / settingGlobalScale, navigationState);
				ImGui::PushStyleVar(ImGuiStyleVar_DisabledAlpha,1.0F);
				ImGui::BeginDisabled(entryInputBlock);
				const bool detailPage = (destination.page == Design::PageId::Draw && drawingSubpage != Design::DrawingSubpage::Overview)
					|| (destination.page == Design::PageId::Plugins && settingPlugInTab != settingPlugInTabEnum::tabPlug1);
				// 侧栏入口只高亮。回车不能直接触发重启、退出或打开外部网页。
				Design::RowLocator sidebarRow;
				if (search.pending.kind == SettingSearch::Target::Kind::Sidebar)
				{
					if (ImGui::GetTime() >= search.highlightUntil) search.ClearTarget();
					else
					{
						sidebarRow.id = search.pending.row.c_str();
						Design::SetRowLocator(&sidebarRow);
					}
				}
				const auto navigationAction = Design::RenderNavigationPane(navigationGeometry, navigationState, destination,
					transparentBackdrop, detailPage, &homeMotion);
				Design::SetRowLocator(nullptr);
				ImGui::EndDisabled();
				ImGui::PopStyleVar();
				ImFluent::PopFont();
				Inkeys::UI::Setting::Design::BindTextFonts(ImFontMain, ImFontStrong);
				if (navigationAction.kind == Design::NavigationActionKind::Navigate)
				{
					search.ClearTarget();
					navigateTo(navigationAction.destination);
					if (settingTab == settingTabEnum::tab4) settingPlugInTab = settingPlugInTabEnum::tabPlug1;
					if (settingTab == settingTabEnum::tab3)
						Design::NavigateDrawingSubpage(navigationState, drawingSubpage, Design::DrawingSubpage::Overview);
				}
				else if (navigationAction.kind == Design::NavigationActionKind::Community)
					ShellExecuteW(0, 0, I18n::isIdentifying(L"zh-CN") ? L"https://www.inkeys.top/community.html" : L"https://en.inkeys.top/community.html", 0, 0, SW_SHOW);
				else if (navigationAction.kind == Design::NavigationActionKind::Restart)
				{ commitGeneralSliders(); Inkeys::UI::Setting::Hide(); RestartProgram(); }
				else if (navigationAction.kind == Design::NavigationActionKind::Exit)
				{ commitGeneralSliders(); Inkeys::UI::Setting::Hide(); CloseProgram(); }
				if (entryTitleDraw)
				{
					// 与遮罩同帧同色：未播放时 alpha 为 0，整块占位不可见。
					const ImU32 mask=Design::HomeEntryMaskColor(homeMotion);
					for (int vertex=captionMaskVertices.first;vertex<captionMaskVertices.second;++vertex)
						entryTitleDraw->VtxBuffer[vertex].col=mask;
				}

				ImGui::End();
			}

			// 复用旧设置拖动算法，正文、导航和弹层的位移每帧只交给一个宿主。
			Design::ApplyDragScrolling(navigationState);
			if (Inkeys::UI::Setting::Scroll::PanningFeedback panning; Inkeys::UI::Setting::Scroll::TakePanningFeedback(panning))
				PublishSettingPanningFeedback(panning);

			// 离开子页也显式暂停；重新进入只消费当前帧增量，不追赶离页时间。
			if (!eraserDemoVisited)
				(void)settingEraserDemo.Prepare(g_pd3dDevice, g_pd3dDeviceContext,
					{ TextureSettingSign[12], TextureSettingSign[13] }, false, 0, 0,
					Experimental.Inkeys3.AnimationEnable, Experimental.Inkeys3.AnimationSpeedRate, Design::IsDarkMode());
			// 渲染
			ImFluent::PopFluentStyle();
			ImGui::EndFrame();
			ImGui::Render();
            if (ImGuiFreeType::HasFontLoadFailure(io.Fonts))
            {
                // 缺字回退可能已进入缓存：禁止Present该帧，下一安全帧必须替换整张atlas。
                { lock_guard stateLock(settingStateMutex); settingSessionState.QueueFontRebuild(); }
                settingHomeEntryCache.Reset(); settingFrameSubmission.Reset();
                Design::CompleteHomeEntryFrame(homeMotion,false,false);
                settingFrameResult = ResolveSettingResourceFailure("FreeTypeLoad", E_FAIL);
                co_await suspend_always{};
                continue;
            }
			Design::FilterHomeEntryDrawData(homeMotion,ImGui::GetDrawData(),entryRootDraw,entryTitleDraw,ImGui::GetForegroundDrawList());
			const float clearColor[4] = {
				transparentBackdrop ? 0.0F : clearColorValue.x * clearColorValue.w,
				transparentBackdrop ? 0.0F : clearColorValue.y * clearColorValue.w,
				transparentBackdrop ? 0.0F : clearColorValue.z * clearColorValue.w,
				transparentBackdrop ? 0.0F : clearColorValue.w
			};
			submissionKey.clear={clearColor[0],clearColor[1],clearColor[2],clearColor[3]};
			submissionKey.target=reinterpret_cast<std::uintptr_t>(g_mainRenderTargetView);
			submissionKey.cacheRevision=settingHomeEntryCache.Revision();
			submissionKey.demoRevision=settingEraserDemo.Revision();
			// 组件页预览纹理的像素可在绘制数据不变时改变（局部光栅、拖放浮层），以修订号参与重复帧比较。
			submissionKey.previewRevision=Inkeys::UI::Setting::ComponentEditor::Revision();
			const HRESULT frameResources=ImGui_ImplDX11_GetLastResult();
			const HRESULT frameDevice=g_pd3dDevice->GetDeviceRemovedReason();
			if (FAILED(frameDevice))
			{
				Design::CompleteHomeEntryFrame(homeMotion,false,false);
				settingFrameResult=ResolveSettingResourceFailure("FrameDevice",frameDevice);
				co_await suspend_always{}; continue;
			}
			// NewFrame 不会清除上次 Map/OOM 错误；旧 backend 失败只强制重绘，交由真实 Render 重试。
			const bool duplicate=!palmList && !palmPresentation.chain && settingFrameSubmission.CanSkip(ImGui::GetDrawData(),submissionKey,
				submissionInput || FAILED(frameResources) || Design::RequiresHomeEntrySubmission(homeMotion));
#if defined(INKEYS_SETTING_ENTRY_PROFILE)
			const auto entryCpuEnd=entryProfiler.enabled ? SettingEntryProfiler::Clock::now() : SettingEntryProfiler::Clock::time_point{};
#endif
			if (duplicate)
			{
				// CPU 帧已消费输入/推进延迟与时钟；复用 compositor 上次成功画面，不接触 discard buffer。
				// 此路径没有准备/捕获/恢复事务，不调用 Complete 虚增真实提交计数或回滚时间。
#if defined(INKEYS_SETTING_ENTRY_PROFILE)
				entryProfiler.RecordSkipped(entryFrameBegin,settingFrameSubmission.StoredBytes());
#endif
				settingFrameResult=FrameResult::Continue;
				co_await suspend_always{}; continue;
			}
			g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
			g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetView, clearColor);
			bool entryCaptured=false;
#if defined(INKEYS_SETTING_ENTRY_PROFILE)
			Design::HomeEntryPageCache::RenderStats entryRenderStats;
			if (entryProfiler.active) ++entryProfiler.cleared;
#endif
			const HRESULT backendResult=settingHomeEntryCache.Render(g_pd3dDevice,g_pd3dDeviceContext,g_mainRenderTargetView,
				homeMotion,ImGui::GetDrawData(),ImGui::GetForegroundDrawList(),entryCaptured
#if defined(INKEYS_SETTING_ENTRY_PROFILE)
				,&entryRenderStats
#endif
			);
#if defined(INKEYS_SETTING_ENTRY_PROFILE)
			if (entryProfiler.active) entryProfiler.copied+=entryRenderStats.copies;
			const auto entryBackendEnd=entryProfiler.enabled ? SettingEntryProfiler::Clock::now() : SettingEntryProfiler::Clock::time_point{};
#endif
			if (FAILED(backendResult))
			{
				// 纹理/Map 失败不能继续 Present 空白或残缺帧；保留原 epoch 恢复仲裁。
#if defined(INKEYS_SETTING_ENTRY_PROFILE)
				++entryProfiler.backendFailures; // 未调用 Present，不记录伪造的呈现返回间隔。
				entryProfiler.Flush("backend-failure");
#endif
				Design::CompleteHomeEntryFrame(homeMotion,false,false);
				settingFrameResult = ResolveSettingResourceFailure("RenderDrawData", backendResult);
				co_await suspend_always{};
				continue;
			}
			if (palmList || palmPresentation.chain)
			{
				HWND child;
				RECT bounds;
				{
					std::lock_guard lock(palmExchange.mutex);
					child = palmExchange.target;
					bounds = palmExchange.actualBounds;
				}
				// DXGI 建链、改尺寸和呈现均可能同步调用窗口线程，不能持有输入锁等待。
				auto& input = *settingSession.handle.promise().inputLock;
				HRESULT hr = Inkeys::UI::Setting::WithSettingInputUnlocked(input, [&]() -> HRESULT {
					if (!palmList || !child || !IsWindow(child) || IsRectEmpty(&bounds))
					{
						palmPresentation = {};
						return S_FALSE;
					}
					return palmPresentation.Prepare(g_pd3dDevice, child,
						bounds.right - bounds.left, bounds.bottom - bounds.top);
				});
				if (hr == S_OK)
				{
					hr = palmPresentation.Draw(g_pd3dDeviceContext, palmList, bounds, palmBackground);
					if (SUCCEEDED(hr))
						hr = Inkeys::UI::Setting::WithSettingInputUnlocked(input,
							[] { return palmPresentation.chain->Present(0, 0); });
				}
				if (FAILED(hr))
				{
					Inkeys::UI::Setting::WithSettingInputUnlocked(input, [] { palmPresentation = {}; });
					if (FAILED(g_pd3dDevice->GetDeviceRemovedReason()))
					{
						settingFrameResult = ResolveSettingResourceFailure("PalmPresentation", hr);
						co_await suspend_always{};
						continue;
					}
				}
			}
			const HRESULT result = settingSession.Present(g_pSwapChain);
			g_SwapChainOccluded = (result == DXGI_STATUS_OCCLUDED);
#if defined(INKEYS_SETTING_ENTRY_PROFILE)
			if (entryProfiler.active) entryProfiler.Record(entryFrameBegin,entryCpuEnd,entryBackendEnd,SettingEntryProfiler::Clock::now(),homeMotion,ImGui::GetDrawData(),entryRootSuppressed);
			if (result!=S_OK) entryProfiler.Flush(result==DXGI_STATUS_OCCLUDED ? "occluded" : "present-failure");
#endif
			Design::CompleteHomeEntryFrame(homeMotion,result==S_OK,Design::HomeEntryTexturesReady(ImGui::GetDrawData()),entryCaptured);
			if (result!=S_OK || !homeMotion.EntryActive()) settingHomeEntryCache.Reset();
			if (result==S_OK)
			{
				// 字体 backend 可能刚发布 atlas 尺寸/ID；记录实际完成后的身份供下一帧精确匹配。
				if (const auto* atlas=io.Fonts->TexData)
				{
					submissionKey.output.texture=atlas->UniqueID;
					submissionKey.output.atlasWidth=atlas->Width; submissionKey.output.atlasHeight=atlas->Height;
				}
				submissionKey.cacheRevision=settingHomeEntryCache.Revision();
				submissionKey.demoRevision=settingEraserDemo.Revision();
				submissionKey.previewRevision=Inkeys::UI::Setting::ComponentEditor::Revision();
				settingFrameSubmission.ConfirmPresented(ImGui::GetDrawData(),submissionKey);
#if defined(INKEYS_SETTING_ENTRY_PROFILE)
				entryProfiler.snapshotBytes=settingFrameSubmission.StoredBytes();
#endif
			}
			else settingFrameSubmission.Reset();
			if (FAILED(result))
				settingFrameResult = ResolveSettingResourceFailure("Present", result);
			else
			{
				settingFrameResult = FrameResult::Continue;
				settingLastResourceFailure = S_OK; settingLastFailureStage = nullptr;
				// DXGI_STATUS_OCCLUDED 等成功码不代表已提交，只有 S_OK 才清除失败计时。
				if (result == S_OK) Inkeys::Fatal::RecordSuccess(Inkeys::Fatal::FailureSlot::UiSetting);
			}
			co_await suspend_always{};
		}

		//::ShowWindow(setting_window, SW_HIDE);
		Inkeys::Fatal::ClearFailure(Inkeys::Fatal::FailureSlot::UiSetting);

		// HWND 会晚于 Setting session 销毁，先撤销可选材质避免残留透明状态。
		DisableSettingBackdrop(setting_window);
		settingBackdropMode.store(
			Inkeys::UI::Setting::BackdropMode::Solid, memory_order_release);
		palmPresentation = {};
		// Shutdown 在渲染线程按 backend -> SRV -> presentation 逆序释放。
		ImGui_ImplDX11_Shutdown();
		ImGui_ImplWin32_Shutdown();
		CleanupSettingTextures();
		CleanupSettingTextureCache();
		io.Fonts->Clear();
		ImFluent::ResetContext();
		ImGui::DestroyContext();
		settingHomeEntryCache.Reset(); settingEraserDemo.Reset(); settingEraserCursors.Reset(); Inkeys::UI::Setting::IconTextures::Reset(); settingFrameSubmission.Reset();
		CleanupDeviceD3D();
	settingSessionEpoch = 0;
	#undef CloseProgram
	#undef RestartProgram
	#undef ShellExecuteW
	#undef SetStartupState
	co_return;
}

namespace
{
	// 先注销并排空帧回调，再排空常驻会话；否则迟到的隐藏请求会在最终清理后重新创建会话。
	template<class Unregister, class PostControl>
	bool QueueFinalSettingDrain(Unregister unregister, PostControl postControl,
		Inkeys::UI::RenderPipeline::ControlTask drain)
	{
		unregister();
		return postControl(std::move(drain));
	}

	void DrainSettingSessionOnRenderThread() noexcept
	{
		settingNavigationClockIdle = true; settingFrameSubmission.Reset();
		if (!settingSession.Done())
		{
			unique_lock imguiLock(settingImguiMutex);
			// 退出可发生在隐藏后尚无新 ImGui 帧时，先提交有效草稿再排空协程。
			CommitPendingSettingEdits();
			settingSessionShouldStop.store(true, memory_order_release);
			SettingRenderScope renderScope;
			settingSession.Resume(imguiLock);
		}
		settingSession.Reset();
		settingSessionEpoch = 0;
		{
			lock_guard lock(settingDrainMutex);
			settingSessionDrained = true;
		}
		settingDrainCondition.notify_all();
	}

	FrameResult RenderSettingFrame(const FrameContext& context)
	{
		auto pauseNavigationClock = [](FrameResult result)
		{
			// 所有未实际绘制的路径都在渲染线程标记；可见低帧率仍持续推进动画。
			settingNavigationClockIdle = true; settingFrameSubmission.Reset();
			return result;
		};
		settingFrameContext = context; // 初始化/重建失败的诊断也使用本次 epoch。
		Inkeys::UI::Setting::SessionDecision decision;
		Inkeys::UI::Setting::ResizeSnapshot resize;
		uint64_t fontRebuildSerial = 0, inputResetSerial = 0;
		{
			lock_guard stateLock(settingStateMutex);
			settingSessionState.SetOccluded(g_SwapChainOccluded);
			decision = settingSessionState.Resolve(
				context.epoch.generation, !settingSession.Done(),
				g_pSwapChain != nullptr);
			settingFailureTrackingVisible = settingSessionState.IsVisible();
			if (!settingFailureTrackingVisible) Inkeys::Fatal::ClearFailure(Inkeys::Fatal::FailureSlot::UiSetting);
			resize = settingSessionState.Resize();
			fontRebuildSerial = settingSessionState.FontRebuildSerial();
			inputResetSerial = settingSessionState.InputResetSerial();
			if (decision.consumeBusinessCompletion)
			{
				settingLastBusinessCompletion = settingSessionState.BusinessCompletion();
				settingSessionState.ConsumeBusinessCompletion(
					settingLastBusinessCompletion.serial);
			}
		}

		// Hide 后可能直接休眠：在释放 RTV、清输入或提前返回前提交，不强行恢复无呈现协程。
		CommitSettingEditsBeforeSuspend(decision);
		if (decision.releasePresentation || decision.rebuildDeviceResources || decision.rebuildFonts || decision.resize)
		{ settingHomeEntryCache.Reset(); settingFrameSubmission.Reset(); }
		// 预览自行按画布宽度分桶调整目标纹理，普通窗口缩放不重编译播放着色器。
		if (decision.releasePresentation || decision.rebuildDeviceResources) palmPresentation = {};
		if (decision.rebuildDeviceResources) { settingEraserDemo.Reset(); settingEraserCursors.Reset(); Inkeys::UI::Setting::IconTextures::Reset(); }
		if (decision.releasePresentation)
		{
			// Hide 只撤销呈现而保留同 epoch 的预览缓存；恢复时不追赶隐藏期间的时间。
			(void)settingEraserDemo.Prepare(g_pd3dDevice, g_pd3dDeviceContext,
				{ TextureSettingSign[12], TextureSettingSign[13] }, false, 0, 0,
				false, 1.0F, false); // invisible 分支只暂停时钟，不读取主题或播放参数。
			CleanupPresentation();
			lock_guard stateLock(settingStateMutex);
			settingSessionState.ReleasePresentation();
		}

		if (decision.initializeResident)
		{
			{
				lock_guard stateLock(settingStateMutex);
				// 当前没有旧 context；在新建前消费 Hide，之后到达的 Hide 仍须下帧收束。
				settingSessionState.ReleaseResident();
			}
			settingSessionShouldStop.store(false, memory_order_release);
			settingFrameContext = context;
			settingFrameResult = FrameResult::Retry;
			settingSession = RunSettingSession();
			{
				lock_guard lock(settingDrainMutex);
				settingSessionDrained = false;
			}
			{
				unique_lock imguiLock(settingImguiMutex);
				settingSession.Resume(imguiLock);
			}

			const bool succeeded = !settingSession.Done();
			if (succeeded)
			{
				lock_guard stateLock(settingStateMutex);
				settingSessionState.CommitEpoch(context.epoch.generation);
			}
			else
			{
				settingSession.Reset();
				settingSessionEpoch = 0;
				lock_guard lock(settingDrainMutex);
				settingSessionDrained = true;
				settingDrainCondition.notify_all();
			}
			{
				lock_guard initializeLock(settingInitializeMutex);
				settingInitializeSucceeded = succeeded;
				settingInitializeCompleted = true;
			}
			settingInitializeCondition.notify_all();
			if (!succeeded) return pauseNavigationClock(settingFrameResult);
		}

		if (decision.rebuildDeviceResources && !settingSession.Done())
		{
			lock_guard imguiLock(settingImguiMutex);
			CleanupPresentation();
			if (ImGui::GetIO().BackendRendererUserData)
				ImGui_ImplDX11_Shutdown();
			CleanupSettingTextures();
			settingHomeEntryCache.Reset(); settingEraserDemo.Reset(); settingEraserCursors.Reset(); Inkeys::UI::Setting::IconTextures::Reset();
			CleanupDeviceD3D();
			const bool acquired = AcquireDeviceLease(context.epoch);
			long backendInitResult = E_FAIL;
			const bool backendInitialized = acquired
				&& ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext, &backendInitResult);
			if (!backendInitialized || !ImGui_ImplDX11_CreateDeviceObjects()
				|| !RecreateSettingTextures())
			{
				// epoch 失败后保持 resident context，先分类设备状态再撤销半成品。
				const auto failure = ResolveSettingResourceFailure("RebuildDeviceResources",
					backendInitialized ? ImGui_ImplDX11_GetLastResult() : backendInitResult);
				if (backendInitialized) ImGui_ImplDX11_Shutdown();
				CleanupSettingTextures();
				settingHomeEntryCache.Reset(); settingEraserDemo.Reset(); settingEraserCursors.Reset(); Inkeys::UI::Setting::IconTextures::Reset();
				CleanupDeviceD3D();
				return pauseNavigationClock(failure);
			}
			settingSessionEpoch = context.epoch.generation;
			lock_guard stateLock(settingStateMutex);
			settingSessionState.CommitEpoch(context.epoch.generation);
		}

        if (settingPendingLanguage >= 0 && !settingSession.Done())
        {
            const int target = std::exchange(settingPendingLanguage, -1);
            const auto& locale = Inkeys::Localization::LocaleForIndex(target);
            I18n::PreparedLanguage prepared;
            lock_guard imguiLock(settingImguiMutex);
            if (I18n::prepare(1, L"JSON", locale.code, prepared)
                && ApplyPreparedSettingLanguage(locale, prepared, decision.rebuildFonts))
            {
                settingHomeEntryCache.Reset(); settingFrameSubmission.Reset();
                Widgets::style.ApplyGlobal(Inkeys::UI::Setting::Design::ScrollbarTrackSize);
                Inkeys::UI::Setting::Design::ApplyScrollbars();
                // 语言 revision 不会自行唤醒 idle 客户端；可见表面须主动提交新文案。
                Inkeys::UI::RenderPipeline::Request(Inkeys::UI::RenderPipeline::Client::Bar);
                Inkeys::UI::PageControl::NotifyLayoutChanged();
                Inkeys::config.Application.Language = target;
                QueueConfigWrite();
                lock_guard stateLock(settingStateMutex);
                settingSessionState.QueueFontRebuild();
                fontRebuildSerial = settingSessionState.FontRebuildSerial();
                settingSessionState.ConsumeFontRebuild(fontRebuildSerial);
                decision.rebuildFonts = false;
            }
        }
		if (decision.rebuildFonts && !settingSession.Done())
		{
			lock_guard imguiLock(settingImguiMutex);
			if (!ReplaceSettingFonts(I18n::locale()))
				return pauseNavigationClock(ResolveSettingResourceFailure("RebuildFonts", ImGui_ImplDX11_GetLastResult()));
			Widgets::style.ApplyGlobal(Inkeys::UI::Setting::Design::ScrollbarTrackSize);
			Inkeys::UI::Setting::Design::ApplyScrollbars();
			lock_guard stateLock(settingStateMutex);
			settingSessionState.ConsumeFontRebuild(fontRebuildSerial);
		}

		if (decision.resetInput && !settingSession.Done())
		{
			lock_guard imguiLock(settingImguiMutex);
			// 隐藏后快速重开不能延续旧惯性或越界反馈。
			Inkeys::UI::Setting::Scroll::Cancel();
			auto& io = ImGui::GetIO();
			io.ClearEventsQueue();
			io.ClearInputKeys();
			io.ClearInputMouse();
			// 隐藏期间可没有 ImGui 帧；重开时复制链接不继承上一轮悬停成功状态。
			GImGui->HoveredId = GImGui->HoveredIdPreviousFrame = 0;
			// 复用 backend 的释放路径清除内部按键掩码；字体、纹理和 context 继续常驻。
			for (UINT message : { WM_LBUTTONUP, WM_RBUTTONUP, WM_MBUTTONUP, WM_XBUTTONUP })
				ImGui_ImplWin32_WndProcHandlerEx(setting_window, message,
					message == WM_XBUTTONUP ? MAKEWPARAM(0, XBUTTON1) : 0, 0, io);
			ImGui_ImplWin32_WndProcHandlerEx(setting_window, WM_XBUTTONUP, MAKEWPARAM(0, XBUTTON2), 0, io);
			ImGui::ClearActiveID();
			GImGui->MovingWindow = nullptr;
			settingFrameSubmission.Reset();
			lock_guard stateLock(settingStateMutex);
			settingSessionState.ConsumeInputReset(inputResetSerial);
		}

		const uint64_t themeSerial = settingThemeSerial.load(memory_order_acquire);
		if (!settingSession.Done() && themeSerial != settingConsumedThemeSerial)
		{
			settingFrameSubmission.Reset();
			// 主题消息在隐藏态也立即更新 resident style，不等待下一次 Show。
			lock_guard imguiLock(settingImguiMutex);
			ApplySettingTheme(setting_window);
			settingConsumedThemeSerial = themeSerial;
		}

		// 只有 Move 可复用 compositor 缓存；Size 必须继续 resize/render/present。
		if (settingInteractiveOperation.load(memory_order_acquire)
			== Inkeys::UI::Setting::InteractiveWindowOperation::Move)
			return pauseNavigationClock(FrameResult::Idle);

		if (decision.createPresentation && !g_pSwapChain)
		{
			if (!CreatePresentation(setting_window, context.epoch))
				return pauseNavigationClock(ResolveSettingResourceFailure("CreatePresentation"));
		}

		// 遮挡帧仍需探测；探测成功后继续本帧，不能因旧 render=false 停止调度。
		if (!decision.HasPresentationWork() || settingSession.Done() || !g_pSwapChain)
			return pauseNavigationClock(FrameResult::Idle);

		if (decision.probeOcclusion && g_pSwapChain)
		{
			const HRESULT probeResult = g_pSwapChain->Present(0, DXGI_PRESENT_TEST);
			if (probeResult == DXGI_STATUS_OCCLUDED) return pauseNavigationClock(FrameResult::Retry);
			if (FAILED(probeResult)) return pauseNavigationClock(ResolveSettingResourceFailure("ProbeOcclusion", probeResult));
			g_SwapChainOccluded = false;
			lock_guard stateLock(settingStateMutex);
			settingSessionState.SetOccluded(false);
		}

		if (decision.resize && !settingSession.Done() && g_pSwapChain)
		{
			const HRESULT resizeResult = ResizeSwapChain(resize.width, resize.height);
			if (FAILED(resizeResult))
			{
				const auto failure = ResolveSettingResourceFailure("ResizeSwapChain", resizeResult);
				CleanupPresentation();
				lock_guard stateLock(settingStateMutex);
				settingSessionState.ReleasePresentation();
				return pauseNavigationClock(failure);
			}
			lock_guard stateLock(settingStateMutex);
			settingSessionState.ConsumeResize(resize.serial);
		}

		settingFrameContext = context;

		{
			unique_lock imguiLock(settingImguiMutex);
			SettingRenderScope renderScope;
			settingSession.Resume(imguiLock);
		}
		if (settingSession.Done())
		{
			settingSession.Reset();
			settingSessionEpoch = 0;
			lock_guard lock(settingDrainMutex);
			settingSessionDrained = true;
			settingDrainCondition.notify_all();
		}
		else
		{
			lock_guard stateLock(settingStateMutex);
			settingSessionState.CommitEpoch(context.epoch.generation);
		}
		if (settingFrameResult != FrameResult::Continue) settingNavigationClockIdle = true;
		return settingFrameResult;
	}

	void ShowSetting(Inkeys::UI::Setting::SettingOpenTarget target)
	{
		if (!settingInitialized.load(memory_order_acquire)) return;
		{
			lock_guard stateLock(settingStateMutex);
			settingSessionState.RequestShow(target);
			// 在同一把锁下发布意图并入队，避免跨线程的 Show/Hide 颠倒原生执行顺序。
			settingBusinessQueue.Enqueue({ .kind = SettingBusinessKind::ShowWindow,
				.visibilitySerial = settingSessionState.GetOpenRequest().serial });
		}
		Inkeys::UI::RenderPipeline::Request(Inkeys::UI::RenderPipeline::Client::Settings);
	}
}

namespace Inkeys::UI::Setting
{
	void QueueWorkspaceTransitionFailureNotice(std::uint64_t revision, bool whiteboardTarget, bool whiteboardInvolved)
	{
		SettingBusinessCommand notice;
		notice.kind = SettingBusinessKind::WorkspaceTransitionFailureNotice;
		notice.workspaceFailureRevision = revision;
		const auto key = whiteboardTarget ? I18nKey.Dialogs.WorkspaceTransitionFailure.Whiteboard :
			whiteboardInvolved ? I18nKey.Dialogs.WorkspaceTransitionFailure.Return : I18nKey.Dialogs.WorkspaceTransitionFailure.Primary;
		// 此入口可由业务线程调用，正文也必须与按钮/字族在同一读锁下冻结。
		if (I18n::capture({ I18nKey.Dialogs.Common.TipsTitle, I18nKey.Dialogs.Common.OK,
			I18nKey.Dialogs.Common.Cancel, key }, notice.dialogText))
			notice.text = notice.dialogText.text[3];
		else
		{
			notice.dialogText.text = { L"Inkeys Tips", L"OK", L"Cancel" };
			notice.text = L"The workspace transition failed. Automatic retries have stopped. Retry from the Drawing settings page.";
		}
		QueueBusiness(std::move(notice));
	}

	void RequestConfigWrite() { QueueConfigWrite(); }

	bool DeferDraw3SyncIfRendering()
	{
		if (!settingRenderingOnCurrentThread) return false;
		// 渲染持有 ImGui 锁，不能同步等待同样需要该锁的 HWND 线程。
		QueueBusiness({ SettingBusinessKind::SyncDraw3State });
		return true;
	}

	bool Initialize()
	{
		lock_guard lock(settingLifecycleMutex);
		if (settingInitialized.load(memory_order_acquire)) return true;
		if (!setting_window || !settingBusinessQueue.Start()) return false;
		RECT client{};
		if (GetClientRect(setting_window, &client))
		{
			SettingWindowWidth = static_cast<int>(client.right - client.left);
			SettingWindowHeight = static_cast<int>(client.bottom - client.top);
			lock_guard stateLock(settingStateMutex);
			settingSessionState.QueueResize(
				static_cast<UINT>(SettingWindowWidth),
				static_cast<UINT>(SettingWindowHeight));
		}
		if (!Inkeys::UI::RenderPipeline::Register(
			Inkeys::UI::RenderPipeline::Client::Settings, RenderSettingFrame))
		{
			settingBusinessQueue.Stop();
			return false;
		}
		{
			lock_guard stateLock(settingStateMutex);
			settingSessionState.SetVisible(false);
		}
		{
			lock_guard initializeLock(settingInitializeMutex);
			settingInitializeCompleted = false;
			settingInitializeSucceeded = false;
		}
		Inkeys::UI::RenderPipeline::Request(
			Inkeys::UI::RenderPipeline::Client::Settings);
		{
			unique_lock initializeLock(settingInitializeMutex);
			settingInitializeCondition.wait(initializeLock,
				[] { return settingInitializeCompleted; });
			if (!settingInitializeSucceeded)
			{
				Inkeys::UI::RenderPipeline::Unregister(
					Inkeys::UI::RenderPipeline::Client::Settings);
				settingBusinessQueue.Stop();
				return false;
			}
		}
		settingInitialized.store(true, memory_order_release);
		// 插件在运行期改了设置项（取值、是否可用、说明文字）时请求一帧，详情页才会跟着变。
		Inkeys::UI::Setting::Plugins::SetSettingsChangeWake([]
			{ Inkeys::UI::RenderPipeline::Request(Inkeys::UI::RenderPipeline::Client::Settings); });
		return true;
	}

	void Shutdown() noexcept
	{
		unique_lock lifecycleLock(settingLifecycleMutex);
		if (!settingInitialized.exchange(false, memory_order_acq_rel)) return;
		Inkeys::UI::Setting::Plugins::SetSettingsChangeWake(nullptr);
		settingInteractiveOperation.store(
			InteractiveWindowOperation::None, memory_order_release);
		if (cursorOpacitySavePending.exchange(false)) QueueConfigWrite();
		{
			lock_guard stateLock(settingStateMutex);
			settingSessionState.SetVisible(false);
			settingBusinessQueue.Enqueue({ .kind = SettingBusinessKind::HideWindow,
				.visibilitySerial = settingSessionState.HideSerial() });
		}
		const bool drainPosted = QueueFinalSettingDrain(
			[] { Inkeys::UI::RenderPipeline::Unregister(Inkeys::UI::RenderPipeline::Client::Settings); },
			[](auto drain) { return Inkeys::UI::RenderPipeline::PostControl(std::move(drain)); }, []
			{
				DrainSettingSessionOnRenderThread();
				lock_guard stateLock(settingStateMutex);
				settingSessionState.ReleaseResident();
			});
		if (drainPosted)
		{
			unique_lock drainLock(settingDrainMutex);
			settingDrainCondition.wait(drainLock, [] { return settingSessionDrained; });
		}
		else
		{
			Inkeys::Log::Error(Inkeys::Log::Module::Setting,
				"渲染管线已停止，无法在线程内排空设置会话");
		}
		settingBusinessQueue.Stop();
	}

	void Show() { ShowSetting(SettingOpenTarget::Current); }

	void ShowSpeedEraser() { ShowSetting(SettingOpenTarget::SpeedEraser); }
	void ShowSoftwareVersion() { ShowSetting(SettingOpenTarget::SoftwareVersion); }

	void Hide()
	{
		if (!settingInitialized.load(memory_order_acquire)) return;
		// Hide 可能由 modal loop 外部触发，不能依赖随后一定收到 EXIT。
		settingInteractiveOperation.store(
			InteractiveWindowOperation::None, memory_order_release);
		if (cursorOpacitySavePending.exchange(false)) QueueConfigWrite();
		{
			lock_guard stateLock(settingStateMutex);
			settingSessionState.SetVisible(false);
			settingBusinessQueue.Enqueue({ .kind = SettingBusinessKind::HideWindow,
				.visibilitySerial = settingSessionState.HideSerial() });
		}
		Inkeys::UI::RenderPipeline::Request(
			Inkeys::UI::RenderPipeline::Client::Settings);
	}

	void Toggle()
	{
		const bool visible = IsVisible();
		bool focused = false;
		if (visible)
		{
			auto& windowService = Inkeys::Window::GetService();
			const HWND setting = windowService.Handle(
				Inkeys::Window::WindowRole::Setting);
			// Bar 不激活自身，因此以前台线程的真实焦点 HWND 判断 Setting 是否仍有焦点。
			focused = setting && IsWindowVisible(setting) && !IsIconic(setting)
				&& GetForegroundWindow() == setting
				&& Inkeys::Window::Service::LastFocusWindow() == setting;
		}

		switch (ResolveBarButtonClickAction(visible, focused))
		{
		case BarButtonClickAction::Hide:
			Hide();
			break;
		case BarButtonClickAction::ShowAndActivate:
		case BarButtonClickAction::Activate:
			// Show 命令会在 Setting owner thread 中恢复窗口并交还前台与输入焦点。
			Show();
			break;
		}
	}

	bool IsVisible() noexcept
	{
		lock_guard stateLock(settingStateMutex);
		return settingSessionState.IsVisible();
	}

	WNDPROC WindowProc() noexcept
	{
		return ImGuiWndProc;
	}
}

WNDPROC SettingWindowProc() noexcept
{
	return Inkeys::UI::Setting::WindowProc();
}

namespace Inkeys::UI::Setting
{
	static bool CheckPalmChildPixels(HWND parent, HWND child)
	{
		using Microsoft::WRL::ComPtr;
		ComPtr<ID3D11Device> device;
		ComPtr<ID3D11DeviceContext> context;
		if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
			D3D11_SDK_VERSION, &device, nullptr, &context))) return false;
		ImGui::CreateContext();
		ImGui::GetIO().IniFilename = nullptr;
		ImGui::GetIO().DisplaySize = { 300, 200 };
		const bool initialized = ImGui_ImplDX11_Init(device.Get(), context.Get());
		PalmPresentation surface;
		const auto frame = [&](RECT bounds, bool marker) {
			if (FAILED(surface.Prepare(device.Get(), child, bounds.right - bounds.left, bounds.bottom - bounds.top))) return false;
			ImGui_ImplDX11_NewFrame();
			ImGui::NewFrame();
			auto* list = ImGui::GetForegroundDrawList();
			list->AddRectFilled({ 30, 40 }, { 50, 60 }, IM_COL32(0, 115, 255, 255));
			if (marker) list->AddRectFilled({ 80, 40 }, { 100, 60 }, IM_COL32_WHITE);
			ImGui::Render();
			if (FAILED(surface.Draw(context.Get(), list, bounds, IM_COL32_BLACK))) return false;
			ComPtr<ID3D11Texture2D> buffer, staging;
			if (FAILED(surface.chain->GetBuffer(0, IID_PPV_ARGS(&buffer)))) return false;
			D3D11_TEXTURE2D_DESC desc{};
			buffer->GetDesc(&desc);
			desc.Usage = D3D11_USAGE_STAGING;
			desc.BindFlags = desc.MiscFlags = 0;
			desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			if (FAILED(device->CreateTexture2D(&desc, nullptr, &staging))) return false;
			context->CopyResource(staging.Get(), buffer.Get());
			D3D11_MAPPED_SUBRESOURCE mapped{};
			if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;
			const auto* row = reinterpret_cast<const ImU32*>(static_cast<const BYTE*>(mapped.pData)
				+ (50 - bounds.top) * mapped.RowPitch);
			const bool valid = row[40 - bounds.left] == IM_COL32(0, 115, 255, 255)
				&& row[90 - bounds.left] == (marker ? IM_COL32_WHITE : IM_COL32_BLACK);
			context->Unmap(staging.Get(), 0);
			return valid && SUCCEEDED(surface.chain->Present(0, 0));
		};
		const bool ok = initialized && frame({ 20, 30, 280, 190 }, true)
			&& frame({ 20, 30, 280, 190 }, false)
			&& PositionPalmTestChild(parent, { 20, -40, 280, 80 }) && frame({ 20, 0, 280, 80 }, false);
		if (initialized) ImGui_ImplDX11_Shutdown();
		ImGui::DestroyContext();
		std::fprintf(stderr, "[PalmTestChild] draw/clear/resize pixels: %s\n", ok ? "PASS" : "FAIL");
		return ok;
	}

	int RunPalmTestChildProbe() noexcept
	{
		// 隐藏父窗，覆盖真实子窗的命中、裁剪、关闭与重建，不启动设置 UI。
		HWND parent = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 50, 50, 300, 200,
			nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
		if (!parent) return 1;
		const auto matches = [&](RECT expected) {
			RECT actual{};
			if (!GetWindowRect(settingPalmTest.child, &actual)) return false;
			MapWindowPoints(nullptr, parent, reinterpret_cast<POINT*>(&actual), 2);
			std::fprintf(stderr, "[PalmTestChild] bounds %ld %ld %ld %ld hit=%d outside=%d\n",
				actual.left, actual.top, actual.right, actual.bottom,
				ChildWindowFromPoint(parent, { 25, 35 }) == settingPalmTest.child,
				ChildWindowFromPoint(parent, { 5, 35 }) == parent);
			return EqualRect(&actual, &expected) && GetParent(settingPalmTest.child) == parent
				&& ChildWindowFromPoint(parent, { 25, 35 }) == settingPalmTest.child
				&& ChildWindowFromPoint(parent, { 5, 35 }) == parent;
		};
		bool ok = PositionPalmTestChild(parent, { 20, 30, 280, 190 }) && matches({ 20, 30, 280, 190 });
		const auto child = settingPalmTest.child;
		if (ok)
		{
			using namespace Inkeys::Drawing::Draw3;
			settingPalmTest.session = std::make_unique<ContactMeasurementSession>();
			ContactMeasurementOptions options;
			options.includeMouse = true;
			options.preference = InputPreference::MouseCompatibility;
			ok = settingPalmTest.session->Start(child, options);
			// 鼠标后端丢弃启动时刻及更早的消息，需使用新时钟刻度的真实队列时间。
			const DWORD tick = GetTickCount();
			while (GetTickCount() == tick) Sleep(1);
			const auto dispatch = [&](UINT message, WPARAM buttons) {
				MSG queued{};
				if (!PostMessageW(child, message, buttons, MAKELPARAM(12, 15))
					|| !PeekMessageW(&queued, child, message, message, PM_REMOVE)) return false;
				DispatchMessageW(&queued);
				return true;
			};
			ok = ok && dispatch(WM_LBUTTONUP, 0) && dispatch(WM_LBUTTONDOWN, MK_LBUTTON)
				&& dispatch(WM_LBUTTONUP, 0);
			std::vector<ContactMeasurementSample> samples;
			settingPalmTest.session->Drain(samples);
			std::fprintf(stderr, "[PalmTestChild] started=%d samples=%zu\n", ok, samples.size());
			ok = ok && samples.size() == 2 && samples.front().phase == ContactPhase::Down
				&& samples.back().phase == ContactPhase::Up;
		}
		ok = ok && CheckPalmChildPixels(parent, child) && matches({ 20, 0, 280, 80 })
			&& !PositionPalmTestChild(parent, { 20, -80, 280, -5 }) && !IsWindow(child) && !settingPalmTest.session
			&& PositionPalmTestChild(parent, { 20, 30, 280, 240 }) && matches({ 20, 30, 280, 200 });
		ClosePalmTestChild();
		DestroyWindow(parent);
		std::fprintf(stderr, "[PalmTestChild] isolation and lifetime: %s\n", ok ? "PASS" : "FAIL");
		return ok ? 0 : 1;
	}

	int RunTextureRecoveryProductionTest() noexcept
	{
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
		if (settingInitialized.load() || g_pd3dDevice || Inkeys::Window::GetService().Running()) return 2;
		int failures = 0;
		const auto check = [&](bool passed, const char* message)
		{
			if (passed) return;
			++failures;
			std::fprintf(stderr, "[setting-texture-recovery] %s\n", message);
		};
		const auto readTexture = [&](std::size_t slot, std::vector<unsigned char>& output)
		{
			if (!TextureSettingSign[slot]) return false;
			Microsoft::WRL::ComPtr<ID3D11Resource> resource;
			TextureSettingSign[slot]->GetResource(resource.GetAddressOf());
			Microsoft::WRL::ComPtr<ID3D11Texture2D> texture, staging;
			if (FAILED(resource.As(&texture))) return false;
			D3D11_TEXTURE2D_DESC desc{}; texture->GetDesc(&desc);
			if (desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM) return false;
			desc.Usage = D3D11_USAGE_STAGING; desc.BindFlags = 0; desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			if (FAILED(g_pd3dDevice->CreateTexture2D(&desc, nullptr, staging.GetAddressOf()))) return false;
			g_pd3dDeviceContext->CopyResource(staging.Get(), texture.Get());
			D3D11_MAPPED_SUBRESOURCE mapped{};
			if (FAILED(g_pd3dDeviceContext->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;
			try { output.resize(static_cast<std::size_t>(desc.Width) * desc.Height * 4); }
			catch (...) { g_pd3dDeviceContext->Unmap(staging.Get(), 0); throw; }
			for (UINT row = 0; row < desc.Height; ++row)
				std::memcpy(output.data() + static_cast<std::size_t>(row) * desc.Width * 4,
					static_cast<const unsigned char*>(mapped.pData) + static_cast<std::size_t>(row) * mapped.RowPitch,
					static_cast<std::size_t>(desc.Width) * 4);
			g_pd3dDeviceContext->Unmap(staging.Get(), 0);
			return true;
		};
		// 参考实现保留原初始化逐通道规则，与生产配方转换独立核对真实资源像素。
		const auto referencePixels = [](const SettingResourceTexture& source, float scale,
			std::vector<unsigned char>& output)
		{
			Inkeys::Graphics::DibSurface surface;
			const int width = source.scale ? static_cast<int>(source.width * scale) : 0;
			const int height = source.scale ? static_cast<int>(source.height * scale) : 0;
			if (!LoadSurfaceFromResource(&surface, L"PNG", source.name, width, height)) return false;
			output.resize(surface.pixels().size() * 4);
			for (std::size_t pixel = 0; pixel < surface.pixels().size(); ++pixel)
			{
				const DWORD color = surface.pixels()[pixel];
				const unsigned char alpha = static_cast<unsigned char>((color & 0xFF000000) >> 24);
				if (source.conversion == SettingTextureConversion::WhiteAlphaMask)
					output[pixel * 4] = output[pixel * 4 + 1] = output[pixel * 4 + 2] = 255;
				else
				{
					output[pixel * 4] = alpha ? static_cast<unsigned char>((color & 0xFF) * 255 / alpha) : 0;
					output[pixel * 4 + 1] = alpha ? static_cast<unsigned char>(((color & 0xFF00) >> 8) * 255 / alpha) : 0;
					output[pixel * 4 + 2] = alpha ? static_cast<unsigned char>(((color & 0xFF0000) >> 16) * 255 / alpha) : 0;
				}
				output[pixel * 4 + 3] = alpha;
			}
			return true;
		};
		const auto noViews = []
		{
			return std::ranges::all_of(TextureSettingSign, [](auto* view) { return view == nullptr; });
		};
		const auto pixelCapacity = []
		{
			std::size_t bytes = 0;
			for (const auto& pixels : settingTexturePixels) bytes += pixels.capacity();
			return bytes;
		};
		HICON icon = nullptr;
		try
		{
			icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_ICON1),
				IMAGE_ICON, 64, 64, LR_DEFAULTCOLOR));
			check(icon != nullptr, "load actual icon without HWND");
			for (const float scale : { 1.0F, 2.0F })
			{
				CleanupSettingTextures(); CleanupSettingTextureCache(); CleanupDeviceD3D();
				Inkeys::UI::RenderPipeline::DeviceEpoch first{}, second{};
				const auto createDevice = [](auto& epoch)
				{
					const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
					return SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
						D3D11_CREATE_DEVICE_BGRA_SUPPORT, &level, 1, D3D11_SDK_VERSION,
						epoch.d3dDevice.GetAddressOf(), nullptr, epoch.immediateContext.GetAddressOf()));
				};
				if (!createDevice(first) || !createDevice(second)) { check(false, "create two real WARP epochs"); break; }
				check(AcquireDeviceLease(first), "acquire initial epoch");
				InitializeSettingResourceTextures(scale);
				check(LoadSettingIconTexture(icon), "upload real window icon");
				check(std::ranges::all_of(requiredSettingTextureIndexes,
					[](std::size_t slot) { return TextureSettingSign[slot] != nullptr; }), "all required slots uploaded");
				check(TextureSettingSign[1] == nullptr && TextureSettingSign[2] == nullptr && TextureSettingSign[4] == nullptr,
					"retired slots remain unused");
				std::array<std::vector<unsigned char>, 14> reference;
				reference[0] = settingTexturePixels[0];
				for (const auto& source : settingResourceTextures)
				{
					check(referencePixels(source, scale, reference[source.slot]), "decode independent reference");
					std::vector<unsigned char> actual;
					check(readTexture(source.slot, actual) && actual == reference[source.slot],
						"initial GPU bytes match original resource conversion");
					check(settingTexturePixels[source.slot].capacity() == 0, "PNG decoded pixels are not retained");
				}
				check(pixelCapacity() == 64 * 64 * 4, "only 16KiB raw icon remains resident");
				CleanupSettingTextures(); CleanupDeviceD3D();
				check(AcquireDeviceLease(second) && RecreateSettingTextures(), "rebuild from source recipes on new epoch");
				for (std::size_t slot = 0; slot < reference.size(); ++slot)
				{
					if (reference[slot].empty()) continue;
					std::vector<unsigned char> actual;
					check(readTexture(slot, actual) && actual == reference[slot], "new epoch GPU pixels remain identical");
				}
				const auto source = settingTextureRecipes[3];
				settingTextureRecipes[3].resourceName = L"INKEYS_MISSING_TEXTURE_RECOVERY_RESOURCE";
				check(!RecreateSettingTextures() && noViews(), "missing required resource rolls back every candidate");
				settingTextureRecipes[3] = source;
				check(RecreateSettingTextures(), "missing required source can retry");
				for (const int required : { 0, 9 })
					for (const bool failView : { false, true })
					{
						settingTextureTestFailSlot = required; settingTextureTestFailView = failView;
						check(!RecreateSettingTextures() && noViews(), "required texture/view OOM rolls back all SRVs");
						settingTextureTestFailSlot = -1;
						check(RecreateSettingTextures(), "GPU creation failure remains retryable");
					}
				for (const std::size_t optional : { std::size_t{12}, std::size_t{13} })
				{
					settingTextureTestFailSlot = static_cast<int>(optional); settingTextureTestFailView = true;
					check(RecreateSettingTextures() && TextureSettingSign[optional] == nullptr,
						"optional atlas failure preserves required images");
					settingTextureTestFailSlot = -1;
					check(RecreateSettingTextures(), "optional atlas source retained for next retry");
				}
				std::printf("[setting-texture-recovery] scale=%.1f active_slots=11 resident_cpu_bytes=%zu hwnd=0\n",
					scale, pixelCapacity());
			}
		}
		catch (...) { check(false, "unexpected exception"); }
		settingTextureTestFailSlot = -1; settingTextureTestFailView = false;
		CleanupSettingTextures(); CleanupSettingTextureCache(); CleanupDeviceD3D();
		if (icon) DestroyIcon(icon);
		check(noViews() && pixelCapacity() == 0 && std::ranges::none_of(settingTextureRecipes,
			[](const auto& source) { return source.resourceName != nullptr; }), "shutdown releases views and all recovery storage");
		std::printf("[setting-texture-recovery] failures=%d hwnd=0\n", failures);
		return failures ? 1 : 0;
#else
		return 2;
#endif
	}

    int RunFontLifecycleProductionTest() noexcept
    {
        int failures = 0;
        auto check = [&](bool value, const char* label) { if (!value) { ++failures; std::fprintf(stderr, "[font-lifecycle] %s\n", label); } };
        ID3D11Device* device = nullptr; ID3D11DeviceContext* context = nullptr;
        ID3D11Texture2D* target = nullptr; ID3D11RenderTargetView* view = nullptr;
        const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &level, 1,
            D3D11_SDK_VERSION, &device, nullptr, &context))) return 1;
        D3D11_TEXTURE2D_DESC desc{}; desc.Width = 900; desc.Height = 600; desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &target))
            || FAILED(device->CreateRenderTargetView(target, nullptr, &view)))
        {
            if (target) target->Release(); context->Release(); device->Release(); return 1;
        }
        ImGui::CreateContext(); ImGui::GetIO().IniFilename = nullptr;
        ImGui::GetIO().DisplaySize = { 900,600 }; ImGui::GetIO().DeltaTime = 1.0F/60.0F;
        bool backend = ImGui_ImplDX11_Init(device, context);
        try
        {
            check(backend, "backend initialization");
            if (backend && I18n::load(1,L"JSON",L"zh-CN") && RebuildSettingFonts())
            {
                const auto checkAtlasPolicy = [&] {
                    const auto* atlas = ImGui::GetIO().Fonts;
                    check(atlas->TexDesiredFormat == ImTextureFormat_Alpha8
                        && (atlas->FontLoaderFlags & ImGuiFreeTypeLoaderFlags_SnapAscentToPixelGrid),
                        "production atlas uses Alpha8 and pixel-aligned baselines");
                };
                checkAtlasPolicy();
                auto draw = [&](bool expectedFailure = false)
                {
                    ImGui_ImplDX11_NewFrame(); ImGui::NewFrame();
                    ImGui::Begin("font-lifecycle###persistent");
                    if (ImGui::GetFrameCount() == 1) ImGui::GetStateStorage()->SetInt(17,1234);
                    ImGui::PushFont(ImFontDesignMain,14.0F);
                    ImGui::TextUnformatted(IA(I18nKey.SettingsUI.Language.UI.Select).c_str());
                    ImGui::PopFont(); ImGui::End(); ImGui::Render();
                    context->OMSetRenderTargets(1,&view,nullptr);
                    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
                    check(expectedFailure ? FAILED(ImGui_ImplDX11_GetLastResult()) : SUCCEEDED(ImGui_ImplDX11_GetLastResult()),"rendered dynamic glyph upload/result");
                };
                draw();
                auto* persistent = ImGui::FindWindowByName("font-lifecycle###persistent");
                const auto* originalContext = GImGui;
                // 真正的补缺字号分配失败不能伪装为“不含此字”；cmap查询本身不分配字号。
                auto* testAtlas=ImGui::GetIO().Fonts;
                auto resource=FindResourceW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDR_NOTO_KR_REGULAR),L"TTF");
                void* koreanData=LockResource(LoadResource(GetModuleHandleW(nullptr),resource));
                ImFontConfig* koreanSource=nullptr;
                for (auto& source : testAtlas->Sources)
                    if (source.MergeMode && source.FontData==koreanData) { koreanSource=&source; break; }
                check(koreanSource!=nullptr,"find real Korean fallback source");
                if (koreanSource)
                {
                    const auto* loader=ImGuiFreeType::GetFontLoader();
                    auto* unvisitedSize=ImFontDesignMain->GetFontBaked(17.0F);
                    bool failAllocation=true;
                    ImGuiFreeType::SetAllocatorFunctions(+[](size_t size,void* state)->void*
                    {
                        auto& fail=*static_cast<bool*>(state);
                        if (fail) { fail=false; return nullptr; }
                        return ImGui::MemAlloc(size);
                    },+[](void* memory,void*) { ImGui::MemFree(memory); },&failAllocation);
                    check(!loader->FontSrcContainsGlyph(testAtlas,koreanSource,0xD800)
                        && failAllocation && !ImGuiFreeType::HasFontLoadFailure(testAtlas),"genuinely absent glyph is not loader failure");
                    check(loader->FontSrcContainsGlyph(testAtlas,koreanSource,0xAC00)
                        && failAllocation && !ImGuiFreeType::HasFontLoadFailure(testAtlas),"coverage probe does not allocate size");
                    check(unvisitedSize->FindGlyphNoFallback(0xAC00)==nullptr
                        && !failAllocation && ImGuiFreeType::HasFontLoadFailure(testAtlas),"first merged FT size allocation failure is sticky");
                    ImGuiFreeType::SetAllocatorFunctions(+[](size_t size,void*)->void* { return ImGui::MemAlloc(size); },
                        +[](void* memory,void*) { ImGui::MemFree(memory); });
                    check(ReplaceSettingFonts(I18n::locale()) && !ImGuiFreeType::HasFontLoadFailure(ImGui::GetIO().Fonts),
                        "new atlas recovers from poisoned lookup state");
                    draw();
                }
                for (int cycle=0; cycle<3; ++cycle)
                    for (const auto& locale : Inkeys::Localization::Locales)
                    {
                        I18n::PreparedLanguage next;
                        check(I18n::prepare(1,L"JSON",locale.code,next),"prepare language");
                        auto* previousAtlas = ImGui::GetIO().Fonts;
                        const auto& current = I18n::locale();
                        const bool reuse = cycle != 0 && locale.regularFont == current.regularFont && locale.boldFont == current.boldFont;
                        check(ApplyPreparedSettingLanguage(locale,next,cycle == 0),"production font decision stages or reuses and commits");
                        checkAtlasPolicy();
                        check((ImGui::GetIO().Fonts == previousAtlas) == reuse,"same-family locale reuses atlas while rebuild replaces it");
                        draw(); draw();
                        check(GImGui==originalContext && persistent==ImGui::FindWindowByName("font-lifecycle###persistent")
                            && persistent->StateStorage.GetInt(17)==1234,"context/window storage retained");
                        check(GImGui->FontAtlases.Size==1,"single registered active atlas after retirement");
                    }
#if defined(INKEYS_IMGUI_DX11_TESTING) || (defined(INKEYS_ENABLE_UI3_PRESENTATION_HARNESS) && INKEYS_ENABLE_UI3_PRESENTATION_HARNESS)
                I18n::PreparedLanguage uploadFailure;
                check(I18n::prepare(1,L"JSON",L"ja-JP",uploadFailure),"prepare upload failure");
                auto* retainedAtlas=ImGui::GetIO().Fonts;
                const auto retainedRevision=I18n::revision();
                ImGui_ImplDX11_TestFailNext(ImGui_ImplDX11_TestFailure_Texture,E_OUTOFMEMORY);
                check(!ReplaceSettingFonts(Inkeys::Localization::LocaleForIndex(4),&uploadFailure),"candidate upload fails");
                check(ImGui::GetIO().Fonts==retainedAtlas && I18n::revision()==retainedRevision,
                    "upload failure retains prior language/font");
                draw();
                // 发布后的设备纹理重建仍走原失败/重试合同，不把失败 DrawData 交给 Present。
                ImGui_ImplDX11_InvalidateDeviceObjects();
                ImGui_ImplDX11_TestFailNext(ImGui_ImplDX11_TestFailure_Texture,E_OUTOFMEMORY);
                draw(true); draw();
                check(I18n::revision()==retainedRevision,"postcommit backend retry does not republish locale");
#endif
                I18n::PreparedLanguage stale;
                check(I18n::prepare(1,L"JSON",L"ja-JP",stale),"prepare failure fixture");
                --stale.baseRevision;
                auto* before = ImGui::GetIO().Fonts; const auto revision=I18n::revision();
                check(!ReplaceSettingFonts(Inkeys::Localization::LocaleForIndex(4),&stale),"stale publication rejects staged atlas");
                check(ImGui::GetIO().Fonts==before && I18n::revision()==revision && GImGui->FontAtlases.Size==1,
                    "failed candidate preserves prior atlas and language");
                draw();
            }
            else check(false,"initial language/fonts");
        }
        catch (...) { check(false,"unexpected exception"); }
        if (backend) ImGui_ImplDX11_Shutdown();
        ImFluent::ResetContext(); ImGui::DestroyContext();
        ImFontMain=nullptr; ImFontStrong=nullptr; ImFontDesignMain=nullptr; ImFontDesignStrong=nullptr; ImFontDesignIcons=nullptr;
        view->Release(); target->Release(); context->Release(); device->Release();
        std::printf("[font-lifecycle] failures=%d\n",failures);
        return failures ? 1 : 0;
    }
	namespace
	{
		bool RunSettingShutdownRenderingCase(bool oldOrder, bool holdCallback)
		{
			using namespace Inkeys::UI::RenderPipeline;
			struct Probe
			{
				mutex mutex;
				condition_variable changed;
				SessionState session;
				bool entered = false, release = false, unregisterEntered = false, cleanupPosted = false;
				bool drainRan = false, afterSettingsSlot = false, resident = true, drained = false;
				unsigned recreated = 0;
			} probe;
			probe.session.CommitEpoch(1);
			probe.session.SetVisible(false);
			Scheduler scheduler;
			jthread stopping;
			struct Cleanup
			{
				Probe& probe; Scheduler& scheduler; jthread& stopping;
				~Cleanup()
				{
					{ lock_guard lock(probe.mutex); probe.release = true; }
					probe.changed.notify_all();
					if (stopping.joinable()) stopping.join();
					scheduler.Stop();
				}
			} cleanup{ probe, scheduler, stopping };
			if (!scheduler.Register(Client::Settings, [&](const auto&)
				{
					unique_lock lock(probe.mutex);
					probe.entered = true; probe.changed.notify_all();
					if (holdCallback && !probe.drainRan) probe.changed.wait(lock, [&] { return probe.release; });
					// 复用真实隐藏会话决策：没有 resident 时，即使不可见也会先初始化常驻部分。
					if (probe.session.Resolve(1, probe.resident, false).initializeResident)
					{
						probe.resident = true; probe.drained = false; ++probe.recreated;
						probe.session.CommitEpoch(1);
					}
					return FrameResult::Idle;
				}) || !scheduler.Register(Client::Bar, [&](const auto&)
				{
					lock_guard lock(probe.mutex);
					// Bar 排在 Settings 之前；控制任务在本批全部回调结束后才会执行。
					if (probe.drainRan) (void)scheduler.PostControl([&]
					{
						lock_guard completed(probe.mutex);
						probe.afterSettingsSlot = true; probe.changed.notify_all();
					});
					return FrameResult::Idle;
				}) || !scheduler.Start()) return false;
			{
				unique_lock lock(probe.mutex);
				if (!probe.changed.wait_for(lock, chrono::seconds(2), [&] { return probe.entered; })) return false;
			}
			const auto drain = [&]
			{
				{
					lock_guard lock(probe.mutex);
					probe.resident = false; probe.drained = true; probe.drainRan = true;
					probe.session.ReleaseResident();
				}
				// 对应最终清理后到达的 Hide/业务完成请求，不依赖 Sleep 争抢 waiter。
				scheduler.Request(Mask(Client::Settings) | Mask(Client::Bar));
			};
			bool queued = false;
			if (oldOrder) queued = scheduler.PostControl(drain);
			else
			{
				stopping = jthread([&]
				{
					queued = QueueFinalSettingDrain([&]
						{
							{ lock_guard lock(probe.mutex); probe.unregisterEntered = true; }
							probe.changed.notify_all();
							scheduler.Unregister(Client::Settings);
						}, [&](auto task)
						{
							{ lock_guard lock(probe.mutex); probe.cleanupPosted = true; }
							return scheduler.PostControl(std::move(task));
						}, drain);
				});
				if (holdCallback)
				{
					unique_lock lock(probe.mutex);
					if (!probe.changed.wait_for(lock, chrono::seconds(2), [&] { return probe.unregisterEntered; })
						|| probe.cleanupPosted || probe.drainRan) return false;
					probe.release = true; probe.changed.notify_all();
				}
				stopping.join();
			}
			if (!queued) return false;
			bool expected = false;
			{
				unique_lock lock(probe.mutex);
				if (!probe.changed.wait_for(lock, chrono::seconds(2), [&] { return probe.afterSettingsSlot; })) return false;
				expected = oldOrder ? probe.resident && !probe.drained && probe.recreated == 1
					: !probe.resident && probe.drained && probe.recreated == 0;
			}
			if (oldOrder) scheduler.Unregister(Client::Settings);
			return expected;
		}

		bool RunSettingShutdownRenderingTests()
		{
			const bool negative = RunSettingShutdownRenderingCase(true, false);
			const bool hidden = RunSettingShutdownRenderingCase(false, false);
			const bool active = RunSettingShutdownRenderingCase(false, true);
			std::fprintf(stderr, "[SettingShutdownRendering] old-order-recreated=%d hidden-drained=%d active-callback-drained=%d\n",
				negative, hidden, active);
			return negative && hidden && active;
		}
	}

	int RunBusinessCancellationProductionTest() noexcept
	{
		if (settingInitialized.load() || Inkeys::Window::GetService().Running()) return 2;
		struct Probe
		{
			mutex mutex;
			condition_variable_any entered;
			bool dialog = false;
			atomic_uint writes = 0, external = 0;
			atomic_bool cancelled = false;
		} probe;
		const auto execute = +[](const SettingBusinessCommand& command, stop_token token, void* opaque)
		{
			auto& probe = *static_cast<Probe*>(opaque);
			if (command.kind == SettingBusinessKind::Information)
			{
				unique_lock lock(probe.mutex);
				probe.dialog = true; probe.entered.notify_all();
				probe.entered.wait_until(lock, token, chrono::steady_clock::now() + chrono::seconds(2), [] { return false; });
				probe.cancelled = token.stop_requested();
			}
			else if (command.kind == SettingBusinessKind::WriteConfig)
				++probe.writes;
			else ++probe.external;
			return true;
		};
		try
		{
			if (!RunSettingShutdownRenderingTests()) return 1;
			SettingBusinessQueue queue(execute, &probe);
			if (!queue.Start()) return 1;
			SettingBusinessCommand dialog; dialog.kind = SettingBusinessKind::Information; queue.Enqueue(dialog);
			{
				unique_lock lock(probe.mutex);
				if (!probe.entered.wait_for(lock, chrono::seconds(2), [&] { return probe.dialog; }))
				{ lock.unlock(); queue.Stop(); return 1; }
			}
			SettingBusinessCommand write; write.kind = SettingBusinessKind::WriteConfig; queue.Enqueue(write);
			SettingBusinessCommand external; external.kind = SettingBusinessKind::ShellExecute; queue.Enqueue(external);
			queue.Enqueue(write);
			const auto started = chrono::steady_clock::now();
			queue.Stop();
			const bool bounded = chrono::steady_clock::now() - started < chrono::seconds(1);
			queue.Enqueue(write);
			const bool drained = probe.writes == 2 && probe.external == 0;
			if (!queue.Start()) return 1;
			queue.Enqueue(write); queue.Stop();
			bool shortcutPassed = false;
			{
				Inkeys::Config savedConfig; savedConfig = Inkeys::config;
				struct Restore { Inkeys::Config& saved; ~Restore() { Inkeys::config=saved; } } restore{savedConfig};
				// 不创建 HWND/ImGui 帧：真实 Hide 决策和关闭排空都必须提交草稿，销毁后不再调用捕获。
				bool pendingEditsPassed = false;
				{
					Design::DesktopShortcutDraft app, board(Inkeys::Business::DesktopShortcut::Kind::Whiteboard);
					app.preset = Inkeys::Business::DesktopShortcut::Custom; app.customName = "App before hide";
					board.preset = Inkeys::Business::DesktopShortcut::WhiteboardCustom; board.customName = "Board before hide";
					Inkeys::UI::Setting::SessionState session;
					session.CommitEpoch(1); session.SetVisible(true);
					unsigned commits = 0;
					{
						const SettingPendingEditsScope scope{[&] {
							++commits;
							(void)CommitDesktopShortcutNamePreference(app, 30, &board);
							(void)CommitDesktopShortcutNamePreference(board, 30, &app);
						}};
						CommitSettingEditsBeforeSuspend(session.Resolve(1, true, true));
						const bool visibleUnchanged = commits == 0;
						session.SetVisible(false);
						const auto hidden = session.Resolve(1, true, true);
						CommitSettingEditsBeforeSuspend(hidden);
						const bool hiddenSaved = !hidden.HasPresentationWork() && commits == 1
							&& Inkeys::config.GetShortcutNamePreference().second == L"App before hide"
							&& Inkeys::config.GetWhiteboardShortcutNamePreference().second == L"Board before hide";
						session.ConsumeInputReset(session.InputResetSerial()); session.SetVisible(true);
						app.customName = "App after quick reopen";
						session.SetVisible(false); session.SetVisible(true);
						const auto reopened = session.Resolve(1, true, false);
						CommitSettingEditsBeforeSuspend(reopened);
						const bool quickReopenSaved = reopened.resetInput && !reopened.releasePresentation
							&& Inkeys::config.GetShortcutNamePreference().second == L"App after quick reopen";
						app.customName = "App before shutdown";
						CommitPendingSettingEdits();
						const bool shutdownSaved = Inkeys::config.GetShortcutNamePreference().second == L"App before shutdown";
						app.customName = "CON"; board.customName = "App before shutdown";
						CommitPendingSettingEdits();
						pendingEditsPassed = visibleUnchanged && hiddenSaved && quickReopenSaved && shutdownSaved
							&& Inkeys::config.GetShortcutNamePreference().second == L"App before shutdown"
							&& Inkeys::config.GetWhiteboardShortcutNamePreference().second == L"Board before hide";
					}
					const auto retiredCommits = commits;
					CommitPendingSettingEdits();
					pendingEditsPassed &= !settingCommitPendingEdits && commits == retiredCommits;
				}
				if (!pendingEditsPassed) { std::fputs("[SettingPendingEdits] FAIL: hidden/reopen/shutdown commit or retirement\n", stderr); return 1; }
				struct FrozenProbe
				{
					mutex mutex; condition_variable condition;
					bool release=false, entered=false, valid=true; int received=0;
				} frozen;
				const auto capture = +[](const SettingBusinessCommand& command, stop_token, void* context) {
					auto& state=*static_cast<FrozenProbe*>(context); unique_lock lock(state.mutex);
					if (command.kind==SettingBusinessKind::Information)
					{
						state.entered=true; state.condition.notify_all();
						state.condition.wait_for(lock,chrono::seconds(2),[&] { return state.release; });
					}
					else
					{
						const bool whiteboard = command.shortcutKind==Inkeys::Business::DesktopShortcut::Kind::Whiteboard;
						state.valid &= (command.kind==SettingBusinessKind::CreateShortcut || command.kind==SettingBusinessKind::EnsureShortcut)
							&& command.text==(whiteboard ? L"Board original" : L"Inkeys(Original)") && command.parameters==L"C:\\frozen-desktop"
							&& command.flag==!whiteboard && command.secondaryFlag==whiteboard;
						++state.received; state.condition.notify_all();
					}
					return true;
				};
				SettingBusinessQueue shortcutQueue(capture,&frozen);
				if (!shortcutQueue.Start()) return 1;
				shortcutQueue.Enqueue(dialog);
				{
					unique_lock lock(frozen.mutex);
					if (!frozen.condition.wait_for(lock,chrono::seconds(2),[&] { return frozen.entered; })) { lock.unlock(); shortcutQueue.Stop(); return 1; }
				}
				Design::DesktopShortcutDraft draft; draft.preset=Inkeys::Business::DesktopShortcut::Custom; draft.customName="Before leaving";
				const bool committed=CommitDesktopShortcutNamePreference(draft,30)
					&& Inkeys::config.GetShortcutNamePreference().second==L"Before leaving";
				draft.customName="CON";
				const bool invalidRetained=!CommitDesktopShortcutNamePreference(draft,30)
					&& Inkeys::config.GetShortcutNamePreference().second==L"Before leaving";
				Design::DesktopShortcutDraft board(Inkeys::Business::DesktopShortcut::Kind::Whiteboard);
				board.preset=Inkeys::Business::DesktopShortcut::WhiteboardCustom; board.customName="before leaving";
				draft.customName="Before leaving";
				const auto previousBoard=Inkeys::config.GetWhiteboardShortcutNamePreference();
				const bool collisionRetained=!CommitDesktopShortcutNamePreference(board,30,&draft)
					&& Inkeys::config.GetWhiteboardShortcutNamePreference()==previousBoard;
				board.customName="Board original";
				const bool boardCommitted=CommitDesktopShortcutNamePreference(board,30,&draft)
					&& Inkeys::config.GetWhiteboardShortcutNamePreference().second==L"Board original";
				draft.customName="board ORIGINAL";
				const bool reverseCollisionRetained=!CommitDesktopShortcutNamePreference(draft,30,&board)
					&& Inkeys::config.GetShortcutNamePreference().second==L"Before leaving";
				board.lastValidName=L"Board original"; board.customName="CON";
				const bool invalidOtherRetained=!CommitDesktopShortcutNamePreference(draft,30,&board)
					&& Inkeys::config.GetShortcutNamePreference().second==L"Before leaving";
				Design::DesktopShortcutDraft staleApp, staleBoard(Inkeys::Business::DesktopShortcut::Kind::Whiteboard);
				staleApp.preset=Inkeys::Business::DesktopShortcut::Custom; staleBoard.preset=Inkeys::Business::DesktopShortcut::WhiteboardCustom;
				staleApp.customName="Board original"; staleBoard.customName="Before leaving";
				const bool staleOtherRetained=!CommitDesktopShortcutNamePreference(staleApp,30,&staleBoard)
					&& !CommitDesktopShortcutNamePreference(staleBoard,30,&staleApp)
					&& Inkeys::config.GetShortcutNamePreference().second==L"Before leaving"
					&& Inkeys::config.GetWhiteboardShortcutNamePreference().second==L"Board original";
				Inkeys::config.SetShortcutNamePreference(Inkeys::Business::DesktopShortcut::Annotation,L"");
				Inkeys::config.Application.Shortcut.CorrectLnk=true; Inkeys::config.Application.Shortcut.CreateLnk=false;
				Inkeys::Business::DesktopShortcut::NameOptions names; names.presets[2]=L"Inkeys(Original)";
				shortcutQueue.Enqueue(MakeDesktopShortcutCommand(SettingBusinessKind::CreateShortcut,L"C:\\frozen-desktop",names));
				shortcutQueue.Enqueue(MakeDesktopShortcutCommand(SettingBusinessKind::EnsureShortcut,L"C:\\frozen-desktop",names));
				Inkeys::config.Application.WhiteboardShortcut.CorrectLnk=false; Inkeys::config.Application.WhiteboardShortcut.CreateLnk=true;
				Inkeys::Business::DesktopShortcut::NameOptions boardNames(Inkeys::Business::DesktopShortcut::Kind::Whiteboard);
				shortcutQueue.Enqueue(MakeDesktopShortcutCommand(SettingBusinessKind::CreateShortcut,L"C:\\frozen-desktop",boardNames));
				shortcutQueue.Enqueue(MakeDesktopShortcutCommand(SettingBusinessKind::EnsureShortcut,L"C:\\frozen-desktop",boardNames));
				Inkeys::config.SetWhiteboardShortcutNamePreference(Inkeys::Business::DesktopShortcut::WhiteboardCustom,L"Board changed after enqueue");
				Inkeys::config.Application.WhiteboardShortcut.CorrectLnk=true; Inkeys::config.Application.WhiteboardShortcut.CreateLnk=false;
				Inkeys::config.SetShortcutNamePreference(Inkeys::Business::DesktopShortcut::Custom,L"After enqueue");
				Inkeys::config.Application.Shortcut.CorrectLnk=false; Inkeys::config.Application.Shortcut.CreateLnk=true; names.presets[2]=L"Changed language";
				{
					unique_lock lock(frozen.mutex); frozen.release=true; frozen.condition.notify_all();
					shortcutPassed=frozen.condition.wait_for(lock,chrono::seconds(2),[&] { return frozen.received==4; })
						&& frozen.valid && committed && invalidRetained && collisionRetained && boardCommitted && reverseCollisionRetained && invalidOtherRetained && staleOtherRetained;
				}
				shortcutQueue.Stop();
			}
			const bool passed = bounded && drained && probe.cancelled && probe.writes == 3 && shortcutPassed;
			std::fprintf(stderr, "[SettingBusinessCancellation] %s: dialog stop, durable FIFO drain, external cancellation, restart\n", passed ? "PASS" : "FAIL");
			return passed ? 0 : 1;
		}
		catch (...) { return 1; }
	}
}

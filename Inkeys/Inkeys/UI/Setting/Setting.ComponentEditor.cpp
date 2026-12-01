#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "Setting.Controls.h"
#include "../../../IdtI18n.h"
#include "../../../IdtI18nKeys.g.h"
#include "../../../IdtState.h"
#include "imgui/imgui_internal.h"
#include "imgui/imgui_impl_dx11.h"
#include <d2d1_1helper.h>
#include <d3d11.h>
#include <dwrite_1.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

import Inkeys.Other.Config;
import Inkeys.UI.Bar;
import Inkeys.UI.Bar.Metrics;
import Inkeys.UI.Bar.PanelLayoutModel;
import Inkeys.UI.RenderPipeline;
import Inkeys.UI.UI3;
#include "Setting.ComponentEditor.h"

namespace Inkeys::UI::Setting::ComponentEditor
{
	using namespace Bar;
	using namespace UI3;
	using Microsoft::WRL::ComPtr;
	namespace Pipeline = Inkeys::UI::RenderPipeline;
	namespace
	{
		// 主栏已公开按钮集合成员，沿用该成员的类型。
		using BarButtons = decltype(barUISet.barButtonSet);

		struct Texture
		{
			ComPtr<ID2D1Bitmap1> bitmap;
			ComPtr<ID3D11ShaderResourceView> view;
			UINT width = 0, height = 0;
			bool Ensure(const Pipeline::DeviceEpoch &epoch, ID2D1DeviceContext *dc, UINT w, UINT h)
			{
				if (view && width == w && height == h) return true;
				D3D11_TEXTURE2D_DESC desc{};
				desc.Width = w;
				desc.Height = h;
				desc.MipLevels = 1;
				desc.ArraySize = 1;
				desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
				desc.SampleDesc.Count = 1;
				desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
				ComPtr<ID3D11Texture2D> texture;
				ComPtr<IDXGISurface> surface;
				Texture next;
				auto properties = D2D1::BitmapProperties1(
					D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(desc.Format, D2D1_ALPHA_MODE_PREMULTIPLIED));
				if (FAILED(epoch.d3dDevice->CreateTexture2D(&desc, nullptr, &texture)) ||
					FAILED(texture.As(&surface)) ||
					FAILED(epoch.d3dDevice->CreateShaderResourceView(texture.Get(), nullptr, &next.view)) ||
					FAILED(dc->CreateBitmapFromDxgiSurface(surface.Get(), &properties, &next.bitmap)))
					return false;
				next.width = w;
				next.height = h;
				*this = std::move(next);
				return true;
			}
			void Image(ImDrawList *list, ImVec2 offset, D2D1_RECT_F clip) const
			{
				list->AddCallback(ImGui_ImplDX11_PremultipliedBegin, nullptr);
				list->AddImage((ImTextureID)(uintptr_t)view.Get(), {offset.x + clip.left, offset.y + clip.top},
							   {offset.x + clip.right, offset.y + clip.bottom}, {clip.left / width, clip.top / height},
							   {clip.right / width, clip.bottom / height});
				list->AddCallback(ImGui_ImplDX11_PremultipliedEnd, nullptr);
			}
		};

		struct Editor
		{
			BarContentInstance instance;
			FrameTarget target{instance.Renderer(), FrameTargetKind::ExternalContext};
			Texture preview, overlay;
			ComPtr<ID2D1DeviceContext> dc;
			uint64_t generation = 0, revision = 0, pointerSerial = 0;
			std::optional<BarLayoutModel> model;
			std::optional<PanelLayoutValues> panelLayout, panelAtPress;
			PreviewFrame visible;
			std::optional<D2D1_POINT_2F> drawnPointer;
			PreviewPressInput<BarContentInstance, PreviewHit> input;
			std::variant<Position, std::string> source;
			int lastFrame = -1;
			ImGuiID capture = 0;
			bool dirty = true;
			double fixedUntil = 0;
			ImVec2 lastMouse{};
			std::optional<ImVec2> cursorStart, cursorEnd;
			float trashAmount = 0;
			bool trashEnabled = false, trashHot = false;
			bool discardPending = false, previewReady = false;
			int releasedFrames = 0;
			struct Style
			{
				double width, height, targetHeight;
				BarSizeMode sizeMode;
				int order;
				double overflowTop;
				bool edgeLight, dynamicLight, fractionalFont;
				std::array<double, 4> drawPenContext;
				uint64_t language;
				double theme, contentOpacity, backgroundOpacity;
				bool animation;
				double rate;
				bool operator==(const Style &) const = default;
			};
			std::optional<Style> style;
			~Editor()
			{
				target.BindRenderer(nullptr);
				target.Discard();
			}
			void Cancel(bool fadeTrash = false)
			{
				input.Cancel(instance);
				panelAtPress.reset();
				ClearCapture();
				if (!fadeTrash) trashAmount = 0;
			}
			void ClearCapture()
			{
				if (capture && ImGui::GetActiveID() == capture) ImGui::ClearActiveID();
				cursorStart.reset();
				cursorEnd.reset();
				releasedFrames = 0;
				dirty = true;
			}
			std::optional<BarLayoutModel> SyncLayout(BarButtons& buttons)
			{
				auto published = buttons.ReadBarLayout();
				if (!published)
				{
					Cancel();
					model.reset();
					return {};
				}
				const auto publishedPanels = buttons.ReadPanelLayout();
				const bool barChanged = !model || !(*model == *published);
				const bool panelsChanged = panelLayout != publishedPanels;
				if (barChanged || panelsChanged)
				{
					// 主栏快照包含尺寸档，面板虽共用列表，换档时原命中也失效。
					Cancel();
					++revision;
					if (barChanged)
					{
						model = published;
						instance.SetLayout(*published, revision);
					}
					if (panelsChanged)
					{
						panelLayout = publishedPanels;
						instance.SetPanelLayout(panelLayout, revision);
					}
				}
				return published;
			}
			bool Device(const Pipeline::DeviceEpoch &epoch)
			{
				if (!discardPending && dc && generation == epoch.generation) return true;
				// 同一代目标丢失也要取消手势，不把旧按压带进重建的纹理。
				if (discardPending || dc)
				{
					Cancel();
					instance.Suspend();
				}
				discardPending = false;
				target.Discard();
				dc.Reset();
				preview = {};
				overlay = {};
				visible = {};
				dirty = true;
				generation = epoch.generation;
				return epoch.d2dDevice && epoch.d3dDevice &&
					   SUCCEEDED(epoch.d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc));
			}
			template <class Paint>
			HRESULT Render(Texture &texture, const Pipeline::DeviceEpoch &epoch, UINT w, UINT h, Paint paint)
			{
				if (!texture.Ensure(epoch, dc.Get(), w, h)) return E_FAIL;
				if (const HRESULT attached = target.AttachExternalContext(dc.Get(), generation, w, h); FAILED(attached))
					return attached;
				dc->SetTarget(texture.bitmap.Get());
				dc->SetDpi(96, 96);
				dc->BeginDraw();
				dc->Clear(D2D1::ColorF(0, 0.f));
				target.BeginFrame(dc.Get(), D2D1::RectF(0, 0, float(w), float(h)));
				const HRESULT commands = paint();
				target.FinishDrawCommands(dc.Get());
				target.EndFrame(dc.Get());
				const HRESULT hr = dc->EndDraw();
				target.NotifyExternalEndDraw(hr);
				dc->SetTarget(nullptr);
				// D2D 要求目标失效后丢弃本地资源；但当帧 ImGui 绘制列表可能已引用预览 SRV，
				// 只做标记，由下一帧开头（尚未提交图像时）统一丢弃，Device() 随后按同一设备代次重建。
				if (hr == D2DERR_RECREATE_TARGET) discardPending = true;
				return FAILED(commands) ? commands : hr;
			}
		};
		std::unique_ptr<Editor> editor;
		Editor &Session()
		{
			if (editor) return *editor;
			editor = std::make_unique<Editor>();
			// 页外无 Draw 调用，通过 ImGui 帧末和会话销毁钩子释放捕获与设备资源。
			ImGuiContextHook hook;
			hook.Type = ImGuiContextHookType_EndFramePost;
			hook.Callback = [](ImGuiContext *ctx, ImGuiContextHook *) {
				if (editor && editor->lastFrame == ctx->FrameCount - 1)
				{
					editor->Cancel();
					editor->instance.Suspend();
					editor->fixedUntil = 0;
				}
			};
			ImGui::AddContextHook(ImGui::GetCurrentContext(), &hook);
			hook.Type = ImGuiContextHookType_Shutdown;
			hook.Callback = [](ImGuiContext *, ImGuiContextHook *) { editor.reset(); };
			ImGui::AddContextHook(ImGui::GetCurrentContext(), &hook);
			return *editor;
		}
		void Wake()
		{
			Pipeline::Request(Pipeline::Client::Settings);
		}
		D2D1_POINT_2F Pt(ImVec2 p)
		{
			return {p.x, p.y};
		}
		D2D1_RECT_F LocalRect(const ImRect& rect, ImVec2 offset)
		{
			return {rect.Min.x - offset.x, rect.Min.y - offset.y, rect.Max.x - offset.x, rect.Max.y - offset.y};
		}
		ImVec2 Offset(ImVec2 origin, const PreviewFrame &f)
		{
			// 预览块位于纹理的 bounds.top 处（其上方为属性面板越界区），与宿主原点对齐。
			return {origin.x, origin.y - f.bounds.top};
		}
		// 有展开面板时，面板可越出预览块覆盖上方页面标题；面板相关的指针判定按越界区一并计入。
		D2D1_RECT_F PanelArea(const PreviewFrame &f)
		{
			return {f.bounds.left, 0, f.bounds.right, f.bounds.bottom};
		}
	}
	bool TestPanelLayoutWatcher(const BarLayoutModel& fixture, bool geometry, bool changeSize)
	{
		struct Restore
		{
			BarLayoutConfigValues barLayout = config.GetBarLayout();
			PanelLayoutValues layout = config.GetPanelLayout();
			bool animation = UiAnimationEnabled;
			int sizeMode = barUISet.barStyle.appliedSizeMode.load();
			ImGuiContext* previous = ImGui::GetCurrentContext();
			ImGuiContext* context = ImGui::CreateContext();
			~Restore()
			{
				ImGui::DestroyContext(context);
				ImGui::SetCurrentContext(previous);
				UiAnimationEnabled = animation;
				barUISet.barStyle.appliedSizeMode.store(sizeMode);
				config.ReplaceBarLayout(barLayout, false);
				config.ReplacePanelLayout(layout);
			}
		} restore;
		ImGui::SetCurrentContext(restore.context);
		UiAnimationEnabled = false;
		barUISet.barStyle.appliedSizeMode.store(static_cast<int>(fixture.sizeMode));
		config.ReplaceBarLayout(ToConfig(fixture, fixture.sizeMode, restore.barLayout), false);
		BarButtons buttons;
		buttons.PresetInitialization();
		buttons.RegisterBuiltInComponents();
		buttons.InitializeBarLayout();
		Editor e;
		const auto model = e.SyncLayout(buttons);
		const auto epoch = Pipeline::GetDeviceEpoch();
		if (!model || model->sizeMode != fixture.sizeMode || !e.panelLayout || !e.Device(epoch)) return false;
		PreviewInputs in;
		in.width = 1000; in.height = 620;
		in.sizeMode = model->sizeMode;
		in.targetHeight = ResolveBarSizeMetrics(in.sizeMode).barHeight;
		in.edgeLighting = in.dynamicLighting = false;
		in.typography = BarContentInstance::CurrentTypography();
		const auto assets = Pipeline::GetSharedAssets();
		in.writeFactory = assets.dwriteFactory.Get();
		in.fonts = assets.fontCollection.Get();
		const auto paint = [&]
		{
			in.time += std::chrono::milliseconds(16);
			const auto frame = e.instance.Advance(in);
			const bool painted = SUCCEEDED(e.Render(e.preview, epoch, 1000, 620, [&] { return e.instance.Draw(e.target, frame); }));
			e.instance.ConfirmFrame(frame.frameId, painted);
			return painted;
		};
		const auto panel = geometry ? PreviewPanel::Geometry : PreviewPanel::Draw;
		e.instance.SetToolMode(geometry ? StateModeSelectEnum::IdtShape : StateModeSelectEnum::IdtPen);
		const auto* anchor = geometry ? BarButtonId::Geometry : BarButtonId::Draw;
		if (!paint()) return false;
		for (const auto& hit : e.instance.Geometry().items)
		{
			if (hit.position && (*model)[hit.position->segment][hit.position->index].Id == anchor)
			{
				e.instance.Activate(hit);
				break;
			}
		}
		if (!paint() || e.instance.OpenPanel() != panel) return false;
		const PanelItemRef source{geometry ? PanelListId::GeometryRegular : PanelListId::DrawColors, 0};
		const auto& hits = e.instance.Geometry().panelItems;
		const auto item = std::find_if(hits.begin(), hits.end(), [source](const auto& hit) { return hit.panelItem == source; });
		if (item == hits.end()) return false;
		const auto hit = *item;
		const auto point = D2D1::Point2F((hit.rect.left + hit.rect.right) / 2, (hit.rect.top + hit.rect.bottom) / 2);
		e.panelAtPress = e.panelLayout;
		e.capture = 1;
		ImGui::SetActiveID(e.capture, nullptr);
		if (!e.input.Begin(e.instance, hit, 0, DragPointerKind::Mouse, point, e.revision, 1)
			|| !e.input.Update(e.instance, 0, {point.x + 12, point.y}, hit, true, true, e.dirty)
			|| !e.input.PanelDragging() || ImGui::GetActiveID() != e.capture || !paint()) return false;
		if (changeSize)
		{
			const auto snapshot = e.panelAtPress;
			const auto oldRevision = e.revision;
			const auto nextSize = in.sizeMode == BarSizeMode::Large ? BarSizeMode::Compact : BarSizeMode::Large;
			// 尺寸档经实栏的换档入口发布，设置页仍走生产快照检查。
			if (!buttons.ConsumeLayoutReload(nextSize)) return false;
			const auto next = e.SyncLayout(buttons);
			if (!next || next->sizeMode != nextSize || e.revision != oldRevision + 1 || e.panelLayout != snapshot
				|| e.input.drag.Phase() != DragPhase::Idle || e.input.PanelSource() || e.panelAtPress
				|| ImGui::GetActiveID() != 0) return false;
			in.sizeMode = nextSize;
			in.targetHeight = ResolveBarSizeMetrics(nextSize).barHeight;
			int writes = 0;
			const PanelDropTarget drop{DropAction::Swap, PanelItemRef{source.list, 1}};
			return !CommitPanelDrop(e.input, e.instance, buttons, snapshot, source, drop,
				nextSize == BarSizeMode::Compact, 0, point, [&] { ++writes; })
				&& writes == 0 && buttons.ReadPanelLayout() == snapshot && config.GetPanelLayout() == *snapshot && paint()
				&& std::any_of(e.instance.Geometry().panelItems.begin(), e.instance.Geometry().panelItems.end(),
					[&](const auto& restored) { return restored.panelItem == source && restored.panelControl == hit.panelControl; });
		}
		auto external = *e.panelLayout;
		if (!Swap(external[source.list], 0, 1)
			|| buttons.ApplyPanelLayout(*e.panelAtPress, external) != BarButtons::ApplyResult::Applied) return false;
		// 由页面每帧使用的检查读取新发布值，并通过同一 Cancel 路径释放捕获。
		const auto oldRevision = e.revision;
		return e.SyncLayout(buttons) && e.revision == oldRevision + 1 && e.panelLayout == external
			&& e.input.drag.Phase() == DragPhase::Idle && !e.panelAtPress && ImGui::GetActiveID() == 0 && paint()
			&& std::any_of(e.instance.Geometry().panelItems.begin(), e.instance.Geometry().panelItems.end(),
				[&](const auto& restored) { return restored.panelItem == source && restored.panelControl != hit.panelControl; })
			&& buttons.ReadPanelLayout() == external;
	}

	bool DragActive()
	{
		return editor && editor->input.drag.Phase() == DragPhase::Dragging;
	}
	void BeginLibraryDrag(const char *id, ImVec2 point, bool touch)
	{
		auto &e = Session();
		if (!id || !e.previewReady || e.input.drag.Phase() != DragPhase::Idle) return;
		e.source = std::string(id);
		const auto kind = ImGui::GetIO().MouseSource == ImGuiMouseSource_Pen ? DragPointerKind::Pen
						  : touch											 ? DragPointerKind::Touch
																			 : DragPointerKind::Mouse;
		e.input.drag.BeginDragging(kind == DragPointerKind::Mouse ? 0 : 1, kind, Pt(point), {e.revision});
		ImGui::SetActiveID(e.capture, ImGui::GetCurrentWindow());
		e.dirty = true;
		Wake();
	}
	void Draw(ImGuiWindow* scroll, void (*queueWrite)(), float pageOpacity, bool inputBlocked)
	{
		auto &e = Session();
		auto &io = ImGui::GetIO();
		auto *window = ImGui::GetCurrentWindow();
		e.capture = window->GetID("##component-preview");
		// 每次进入组件页按当前布局重算固定相机（缩放与高度在页内只增不减）。
		if (e.lastFrame != ImGui::GetFrameCount() - 1) e.instance.ResetCamera();
		e.lastFrame = ImGui::GetFrameCount();
		e.previewReady = false;
		auto &buttons = barUISet.barButtonSet;
		const auto published = e.SyncLayout(buttons);
		if (!published) return;
		auto epoch = Pipeline::GetDeviceEpoch();
		if (!e.Device(epoch))
		{
			e.Cancel();
			Wake();
			return;
		}
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		ImVec2 mouse = io.MousePos;
		const float width = std::floor(ImGui::GetContentRegionAvail().x);
		if (width < 1)
		{
			e.Cancel();
			return;
		}
		const auto catalog = buttons.GetLayoutCatalog();
		const auto &cfg = config.Experimental.Inkeys3.UI3;
		PreviewInputs in;
		in.time = std::chrono::steady_clock::now();
		in.width = width;
		// 预览固定在页面上方，下方组件库独立滚动；预览（含 More 多行扩展）最多占正文视口一半。
		in.height = (std::max)(Design::Pixels(80), scroll->InnerClipRect.GetHeight() * 0.5f);
		in.targetHeight = Design::Pixels(64);
		// 提示浮窗按设置窗口的系统 DIP 缩放，不随预览（主栏）缩放与尺寸档位变化。
		in.hintScale = Design::Pixels(1.0F);
		in.sizeMode = published->sizeMode;
		// 预览块上方到正文可视区上沿（标题栏下沿）的空间，属性面板可以向上越界覆盖页面标题。
		in.overflowTop = (std::max)(0.f, std::floor(origin.y - window->ClipRect.Min.y));
		in.drawPenContext = ReadPenWidthContext();
		in.iconOrder = config.UI.Bar.IconOrder.load();
		in.edgeLighting = cfg.EdgeLighting.Enable.load();
		in.dynamicLighting = cfg.EdgeLighting.Dynamic.load();
		in.fractionalFont = cfg.AllowFractionalFontSize.load();
		in.typography = BarContentInstance::CurrentTypography();
		const auto assets = Pipeline::GetSharedAssets();
		in.writeFactory = assets.dwriteFactory.Get();
		in.fonts = assets.fontCollection.Get();
		const auto kind = io.MouseSource == ImGuiMouseSource_TouchScreen ? DragPointerKind::Touch
						  : io.MouseSource == ImGuiMouseSource_Pen		 ? DragPointerKind::Pen
																		 : DragPointerKind::Mouse;
		const uint32_t pointer = kind == DragPointerKind::Mouse ? 0 : 1;
		// 拖动中输入来源变化（鼠标与触摸混用）时，ImGui 合流后的坐标与按键已不属于同一接触，
		// 继续会把放下落到错误位置甚至误删，因此取消。逐条检查本帧实际消费的指针事件，
		// 而不只看帧末来源：同一帧先触摸移动、后鼠标抬起时帧末来源是鼠标，坐标却来自触摸。
		const auto toKind = [](ImGuiMouseSource source)
		{
			return source == ImGuiMouseSource_TouchScreen ? DragPointerKind::Touch
				: source == ImGuiMouseSource_Pen ? DragPointerKind::Pen : DragPointerKind::Mouse;
		};
		bool sourceChanged = e.input.drag.Phase() != DragPhase::Idle && kind != e.input.drag.Kind();
		if (e.input.drag.Phase() != DragPhase::Idle)
			for (const ImGuiInputEvent &event : ImGui::GetCurrentContext()->InputEventsTrail)
				if ((event.Type == ImGuiInputEventType_MousePos && toKind(event.MousePos.MouseSource) != e.input.drag.Kind()) ||
					(event.Type == ImGuiInputEventType_MouseButton && toKind(event.MouseButton.MouseSource) != e.input.drag.Kind()))
					sourceChanged = true;
		// 原生捕获被夺走后收不到抬起，ImGui 会一直认为按住，下一次点击才补发抬起（可能落到别处）。
		// 设置页渲染线程无法查询窗口线程的捕获，鼠标拖动时改用与线程无关的物理主按钮状态：
		// 系统已松开而 ImGui 仍认为按住，连续 3 帧即取消。触摸没有可靠的等价状态，不做此判定。
		if (e.input.drag.Phase() != DragPhase::Idle && e.input.drag.Kind() == DragPointerKind::Mouse && io.MouseDown[0])
		{
			const int primary = ::GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
			e.releasedFrames = (::GetAsyncKeyState(primary) & 0x8000) ? 0 : e.releasedFrames + 1;
		}
		else
			e.releasedFrames = 0;
		const bool captureLost = e.releasedFrames >= 3;
		in.mouse = kind == DragPointerKind::Mouse;
		ImVec2 offset = Offset(origin, e.visible);
		D2D1_POINT_2F local{mouse.x - offset.x, mouse.y - offset.y};
		const bool windowHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
		const bool panelOpen = e.instance.OpenPanel() != PreviewPanel::None;
		const PreviewPointerLocation pressLocation{local,
			panelOpen ? PanelArea(e.visible) : LocalRect({origin, {origin.x + width, origin.y + e.visible.extent.height}}, offset),
			LocalRect(window->ClipRect, offset)};
		const bool over = windowHovered && pressLocation.ClippedIn() && pressLocation.InsidePreview();
		const bool free = ImGui::GetActiveID() == 0 || ImGui::GetActiveID() == e.capture;
		if (over && free) in.pointer = local;
		if (e.lastMouse.x != mouse.x || e.lastMouse.y != mouse.y) ++e.pointerSerial;
		in.pointerSerial = e.pointerSerial;
		e.lastMouse = mouse;
		// 设置 Pointer 路由把系统取消的触摸/笔接触写成“移出窗口后松开”；拖动中指针位置无效时按取消处理，
		// 不能当作在预览区外放下（否则可删除项会被误删）。
		// 只用于触摸/笔：鼠标拖出客户区时 backend 的 WM_MOUSELEAVE 也会写无效坐标，松开仍按原放下规则处理。
		const bool pointerCancelled = e.input.drag.Phase() != DragPhase::Idle && e.input.drag.Kind() != DragPointerKind::Mouse
			&& !ImGui::IsMousePosValid(&mouse);
		const bool cancelled = inputBlocked || (ImGui::GetCurrentContext()->CurrentItemFlags & ImGuiItemFlags_Disabled) || io.AppFocusLost || ImGui::IsKeyPressed(ImGuiKey_Escape) ||
							   (e.input.drag.Phase() != DragPhase::Idle && ImGui::GetActiveID() != e.capture) || sourceChanged || captureLost || pointerCancelled;
		if (cancelled)
		{
			e.Cancel();
			e.fixedUntil = 0;
		}
		const auto presentedHit = e.instance.HitTest(local, true);
		const double now = ImGui::GetTime();
		const bool leftPress = ImGui::IsMouseClicked(0);
		// 整个设置窗口都可收起 More（含组件库、其他控件和空白）；这段逻辑只随组件页提交。
		const auto* viewport = ImGui::GetMainViewport();
		const ImRect settingsRect(viewport->Pos, {viewport->Pos.x + viewport->Size.x, viewport->Pos.y + viewport->Size.y});
		// 观察按下边沿，允许同一点击继续交给 ImGui 控件处理。
		if (!inputBlocked && (io.MouseClicked[0] || io.MouseClicked[1]) && settingsRect.Contains(mouse)
			&& e.instance.ShouldDismissMoreOnPress(over, local))
		{
			e.instance.SetMoreExpanded(false);
			e.dirty = true;
		}
		const bool hadPress = e.input.drag.Phase() != DragPhase::Idle;
		if (e.input.DismissPanelOnPress(e.instance, inputBlocked, io.MouseClicked[0], io.MouseClicked[1],
			windowHovered, pressLocation))
		{
			if (hadPress && e.input.drag.Phase() == DragPhase::Idle)
			{
				e.panelAtPress.reset();
				e.ClearCapture();
			}
			e.dirty = true;
		}
		if (e.input.drag.Phase() == DragPhase::Idle && !cancelled && over && free && !ImGui::IsAnyItemHovered() && leftPress)
		{
			if (presentedHit.kind == PreviewHitKind::Boundary)
				e.fixedUntil = now + 0.8;
			else if (presentedHit.position || presentedHit.kind == PreviewHitKind::More || presentedHit.kind == PreviewHitKind::Close
				|| presentedHit.kind == PreviewHitKind::PanelItem || presentedHit.kind == PreviewHitKind::PanelControl)
			{
				if (presentedHit.position) e.source = *presentedHit.position;
				if (presentedHit.panelItem) e.panelAtPress = e.panelLayout;
				e.dirty |= e.input.Begin(e.instance, presentedHit, pointer, kind, Pt(mouse), e.revision, Design::Pixels(1));
				ImGui::SetActiveID(e.capture, window);
			}
		}
		if (e.input.drag.Phase() != DragPhase::Idle)
		{
			ImGui::KeepAliveID(e.capture);
			if (!e.input.Update(e.instance, pointer, Pt(mouse), presentedHit, over, io.MouseDown[0], e.dirty))
				e.Cancel();
		}
		in.editing = DragActive() || e.input.CloseHeld();
		Editor::Style style{in.width,
							in.height,
							in.targetHeight,
							in.sizeMode,
							in.iconOrder,
							in.overflowTop,
							in.edgeLighting,
							in.dynamicLighting,
							in.fractionalFont,
							{static_cast<double>(in.drawPenContext.paintDevice), in.drawPenContext.effectiveDpi,
							 static_cast<double>(in.drawPenContext.pixelWidth), static_cast<double>(in.drawPenContext.pixelHeight)},
							in.typography.revision,
							GetThemeLightWeight(),
							GetThemeResidentContentOpacity(),
							GetThemeResidentBackgroundOpacityOverride(),
							UiAnimationEnabled,
							UiAnimationSpeedRate};
		const bool due = (e.visible.hintDeadline && in.time >= *e.visible.hintDeadline)
			|| (e.visible.panelDeadline && in.time >= *e.visible.panelDeadline);
		const bool pointerChanged =
			in.pointer.has_value() != e.drawnPointer.has_value() ||
			(in.pointer && (in.pointer->x != e.drawnPointer->x || in.pointer->y != e.drawnPointer->y));
		auto frame = e.instance.Advance(in);
		// 静止时复用已确认的像素；动画结束的最后一帧也必须提交。
		if (e.dirty || !e.style || *e.style != style || frame.active || e.visible.active || due || pointerChanged ||
			frame.panelDeadline != e.visible.panelDeadline || !e.instance.Geometry().frameId)
		{
			const bool ok = SUCCEEDED(e.Render(e.preview, epoch, UINT(in.width), UINT(std::ceil(in.overflowTop + in.height)),
									 [&] { return e.instance.Draw(e.target, frame); }));
			e.instance.ConfirmFrame(frame.frameId, ok);
			e.dirty = !ok;
			if (ok)
			{
				e.visible = frame;
				e.style = style;
				e.drawnPointer = in.pointer;
			}
			else
			{
				e.Cancel();
				Wake();
				return;
			}
		}
		e.previewReady = !inputBlocked;
		offset = Offset(origin, e.visible);
		local = {mouse.x - offset.x, mouse.y - offset.y};
		const auto hit = e.instance.HitTest(local, e.input.PanelDragging());
		Design::PageBlockScope previewBlock("##component-preview-block");
		auto* list = window->DrawList;
		const int imageBegin = list->VtxBuffer.Size;
		// 连同块上方的越界区一起贴出（无面板时该区透明），面板覆盖在页面标题之上。
		e.preview.Image(list, offset, PanelArea(e.visible));
		const int imageEnd = list->VtxBuffer.Size;
		ImGui::Dummy({width, e.visible.extent.height + Design::Pixels(Design::RowGap)});
		const bool dragging = DragActive();
		const bool release = pointer == e.input.drag.PointerId() && ImGui::IsMouseReleased(0);
		const auto &palette = Design::GetPalette();
		const auto &keys = I18nKey.SettingsUI.Component;
		const PreviewPointerLocation dropLocation{local, e.visible.bounds, LocalRect(window->ClipRect, offset)};
		const bool clipped = dropLocation.ClippedIn();
		const auto *from = std::get_if<Position>(&e.source);
		const auto* panelFrom = e.input.PanelSource();
		const float step =
			UiAnimationEnabled ? 1.f - std::exp(-io.DeltaTime * 16.f * float(UiAnimationSpeedRate)) : 1.f;
		// 面板抓起时立即隐藏胶囊（含前次拖动的淡出），也跳过命中检测。
		const bool panelDragging = e.input.PanelDragging();
		if (panelDragging) e.trashAmount = 0;
		else e.trashAmount += ((dragging ? 1.f : 0.f) - e.trashAmount) * step;
		if (!dragging && e.trashAmount < 1.f / 255) e.trashAmount = 0;

		const auto& bounds = e.visible.bounds;
		bool trash = false;
		if (!panelDragging && (dragging || e.trashAmount > 0))
		{
			const std::string trashLabel = IA(keys.TrashLabel);
			const float padding = Design::Pixels(16), glyph = Design::Pixels(16), gap = Design::Pixels(8);
			const float labelWidth = Design::TextWidth(trashLabel.c_str());
			const auto r = TrashBounds(bounds, e.instance.Geometry().body.bottom,
				padding * 2 + glyph + gap + labelWidth, Design::Pixels(36));
			const ImRect capsule({offset.x + r.left, offset.y + r.top}, {offset.x + r.right, offset.y + r.bottom});
			// 松手后冻结最后的配色，淡出期间只绘制，命中仍由当前拖动决定。
			if (dragging)
			{
				trash = e.input.HitsTrash(dropLocation, r);
				e.trashEnabled = !from || Remove(*published, *from, catalog).has_value();
				e.trashHot = trash && e.trashEnabled;
			}
			const auto fade = [&](ImU32 c) {
				return (c & ~IM_COL32_A_MASK) | (ImU32((c >> IM_COL32_A_SHIFT) * e.trashAmount) << IM_COL32_A_SHIFT);
			};
			if (capsule.GetHeight() > 0)
			{
				// 与设置标题栏危险按钮使用相同的主题填充和反色前景。
				const auto ink = fade(e.trashHot ? ImGui::ColorConvertFloat4ToU32(ImFluent::GetStyle().Colors[ImFluentCol_TextOnAccentPrimary])
					: e.trashEnabled ? palette.textPrimary : palette.textDisabled);
				const auto fill = fade(e.trashHot ? ImGui::ColorConvertFloat4ToU32(ImFluent::GetStyle().Colors[ImFluentCol_SystemFillCritical]) : palette.card);
				const float rounding = capsule.GetHeight() / 2;
				list->AddRectFilled(capsule.Min, capsule.Max, fill, rounding);
				if (!e.trashHot) list->AddRect(capsule.Min, capsule.Max, fade(palette.stroke), rounding);
				const float centerY = capsule.GetCenter().y;
				const float glyphLeft = capsule.Min.x + padding;
				const float textLeft = glyphLeft + glyph + gap;
				list->PushClipRect(capsule.Min, capsule.Max, true);
				ImFluent::DrawIcon(list, "\ue74d", {glyphLeft, centerY - glyph / 2},
					{glyphLeft + glyph, centerY + glyph / 2}, 16.0F, ink);
				const float textWidth = (std::min)(labelWidth + 1, capsule.Max.x - padding - textLeft);
				if (textWidth > 0)
					Design::TextAt(trashLabel.c_str(), {textLeft, centerY - Design::TextHeight(trashLabel.c_str(), labelWidth + 1) / 2},
						textWidth, ImFluentTextStyle_Body, ink);
				list->PopClipRect();
			}
		}
		if (dragging)
		{
			const bool outsidePreview = !dropLocation.InsidePreview();
			DropTarget drop{panelFrom ? DropAction::NotAllowed : DropAction::Invalid, {}};
			PanelDropTarget panelDrop;
			std::optional<std::pair<D2D1_POINT_2F, D2D1_POINT_2F>> insertLine;
			if (panelFrom && e.panelAtPress)
			{
				const PreviewPointerLocation panelLocation{local, PanelArea(e.visible), dropLocation.clip};
				panelDrop = ResolvePanelFrameDrop(e.instance, *e.panelAtPress, *panelFrom, panelLocation, hit, insertLine);
				drop.action = panelDrop.action;
			}
			else if (!panelFrom)
			{
				const ItemSource source =
					from ? ItemSource(*from) : ItemSource(std::string_view(std::get<std::string>(e.source)));
				auto gaps = clipped && !outsidePreview ? e.instance.InsertionGaps(local) : std::vector<PreviewGap>{};
				std::vector<Position> positions;
				for (const auto &gap : gaps)
					positions.push_back(gap.position);
				// 指针压在条目上：预览项可与之交换，库项就近插入到该条目所在段的合法缝。
				const bool overItem = clipped && !outsidePreview && hit.position
					&& (hit.kind == PreviewHitKind::Item || hit.kind == PreviewHitKind::UserDivider);
				auto nearGaps = overItem ? e.instance.NearestGaps(local, hit.position->segment) : std::vector<PreviewGap>{};
				std::vector<Position> nearPositions;
				for (const auto &gap : nearGaps)
					nearPositions.push_back(gap.position);
				drop = ResolveDragFrameDrop(e.input, e.instance, hit, clipped, now, e.dirty,
					*published, source, catalog, trash, outsidePreview, positions,
					overItem ? hit.position : std::nullopt, nearPositions);
				if (drop.action == DropAction::Insert)
				{
					const auto same = [&](const auto &g) {
						return g.position.index == drop.gap->index && g.position.segment == drop.gap->segment;
					};
					auto gap = std::find_if(gaps.begin(), gaps.end(), same);
					if (gap == gaps.end()) gap = std::find_if(nearGaps.begin(), nearGaps.end(), same);
					insertLine.emplace(gap->start, gap->end);
				}
			}
			if (insertLine)
			{
				auto follow = [&](std::optional<ImVec2> &old, D2D1_POINT_2F dest) {
					if (!old) old = ImVec2(dest.x, dest.y);
					old->x += (dest.x - old->x) * step;
					old->y += (dest.y - old->y) * step;
					return ImVec2(offset.x + old->x, offset.y + old->y);
				};
				const auto a = follow(e.cursorStart, insertLine->first), b = follow(e.cursorEnd, insertLine->second);
				const float thickness = Design::Pixels(3);
				window->DrawList->AddLine(a, b, palette.accent, thickness);
				for (auto point : {a, b})
					window->DrawList->AddCircleFilled(point, thickness / 2, palette.accent);
			}
			else
			{
				e.cursorStart.reset();
				e.cursorEnd.reset();
			}
			// 预览内放不下（库卡片无合法插入缝、区域锁定按钮离开本区）统一提示“此处不可放置”；
			// 预览外或垃圾桶上仍说明取消添加/不可删除。
			const bool notHereInPreview = !outsidePreview && !trash
				&& (drop.action == DropAction::CancelAdd || drop.action == DropAction::NotAllowed);
			const char* hint = notHereInPreview || (panelFrom && drop.action == DropAction::NotAllowed) ? keys.DragNotHere
				: drop.action == DropAction::Swap      ? keys.DragSwap
				: drop.action == DropAction::Insert     ? keys.DragInsert
				: drop.action == DropAction::Store     ? keys.DragStore
				: drop.action == DropAction::Delete    ? keys.DragDelete
				: drop.action == DropAction::CancelAdd ? keys.DragCancelAdd
				: drop.action == DropAction::NotAllowed ? keys.DragNotAllowed : keys.DragNotHere;
			const bool danger = drop.action == DropAction::Delete || (!panelDragging && e.trashHot);
			const std::optional<COLORREF> outline = danger ? std::optional<COLORREF>(RGB(
				(palette.criticalText >> IM_COL32_R_SHIFT) & 255, (palette.criticalText >> IM_COL32_G_SHIFT) & 255,
				(palette.criticalText >> IM_COL32_B_SHIFT) & 255)) : std::nullopt;
			const UINT w = UINT(std::ceil(Design::Pixels(512))), h = UINT(std::ceil(Design::Pixels(200)));
			const ImVec2 ghostOrigin{std::clamp(mouse.x - w / 2, 0.f, (std::max)(0.f, io.DisplaySize.x - w)),
									 std::clamp(mouse.y - h / 2, 0.f, (std::max)(0.f, io.DisplaySize.y - h))};
			if (SUCCEEDED(e.Render(e.overlay, epoch, w, h, [&] {
					const D2D1_POINT_2F point{mouse.x - ghostOrigin.x, mouse.y - ghostOrigin.y};
					return panelFrom ? e.instance.DrawGhost(e.target, *panelFrom, point, IW(hint))
						: e.instance.DrawGhost(e.target, e.source, point, IW(hint), outline);
				})))
				e.overlay.Image(ImGui::GetForegroundDrawList(), ghostOrigin, {0, 0, float(w), float(h)});
			else
			{
				// 浮层绘制失败（含目标失效）：本帧不提交放下，安全取消。
				e.previewReady = false;
				e.Cancel();
				Wake();
			}
			if (release && DragActive() && panelFrom)
			{
				CommitPanelDrop(e.input, e.instance, buttons, e.panelAtPress, *panelFrom, panelDrop,
					published->sizeMode == BarSizeMode::Compact, pointer, Pt(mouse), queueWrite);
				e.panelAtPress.reset();
				e.ClearCapture();
				if (const auto layout = buttons.ReadPanelLayout(); e.panelLayout != layout)
				{
					e.panelLayout = layout;
					e.instance.SetPanelLayout(e.panelLayout, ++e.revision);
				}
			}
			else if (release && DragActive())
			{
				const auto sourceRevision = e.input.drag.Payload().token;
				e.input.drag.Release(pointer, Pt(mouse));
				std::optional<BarLayoutModel> next;
				const bool swap = drop.action == DropAction::Swap && from && drop.gap;
				if (swap)
					next = Swap(*published, *from, *drop.gap, catalog);
				else if (drop.gap)
					next = from ? Move(*published, *from, *drop.gap, catalog)
								: Insert(*published, std::get<std::string>(e.source), *drop.gap, catalog);
				else if (drop.action == DropAction::Delete)
					next = Remove(*published, *from, catalog);
				if (next)
				{
					const auto result = buttons.ApplyBarLayout(*published, *next);
					if (result == decltype(result)::Applied)
					{
						queueWrite();
						// 交换直接改列表位置，按钮靠布局动画移动。
						if (swap) e.instance.PlaceSwap(*next, *drop.gap, sourceRevision);
						else if (drop.gap) e.instance.Place(*next, *drop.gap, sourceRevision);
					}
				}
				e.Cancel(true);
				e.model = buttons.ReadBarLayout();
				if (e.model) e.instance.SetLayout(*e.model, ++e.revision);
			}
		}
		else if (release && e.input.Release(e.instance, pointer, Pt(mouse), hit, presentedHit, over, e.revision, e.dirty))
			e.ClearCapture();
		if (e.fixedUntil > now)
		{
			if (!dragging)
			{
				const UINT w = UINT(std::ceil(Design::Pixels(320))), h = UINT(std::ceil(Design::Pixels(100)));
				const ImVec2 topLeft{std::clamp(mouse.x - w / 2, 0.f, (std::max)(0.f, io.DisplaySize.x - w)),
									 std::clamp(mouse.y - h / 2, 0.f, (std::max)(0.f, io.DisplaySize.y - h))};
				if (SUCCEEDED(e.Render(e.overlay, epoch, w, h, [&] {
						return e.instance.DrawFollowingHint(e.target, {mouse.x - topLeft.x, mouse.y - topLeft.y},
															IW(keys.DragFixed), 12);
					})))
					e.overlay.Image(ImGui::GetForegroundDrawList(), topLeft, {0, 0, float(w), float(h)});
				else
				{
					e.previewReady = false;
					e.Cancel();
					e.fixedUntil = 0;
				}
			}
			Wake();
		}
		FinishPreviewBlock(previewBlock, *list, imageBegin, imageEnd, pageOpacity);
		if (e.dirty || dragging || e.trashAmount > 0 || frame.active || frame.hintDeadline || frame.panelDeadline) Wake();
	}
}

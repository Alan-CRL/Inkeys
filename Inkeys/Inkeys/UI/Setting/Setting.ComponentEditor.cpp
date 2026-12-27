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
#include <functional>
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
		using BarButtons = decltype(DesktopBarInstance().barButtonSet);
		// 预览与浮层纹理像素的修订号（会话销毁后不归零，保证跨会话也单调）。
		std::uint64_t textureRevision = 0;

		struct Texture
		{
			ComPtr<ID2D1Bitmap1> bitmap;
			ComPtr<ID3D11ShaderResourceView> view;
			UINT width = 0, height = 0;
			// created 报告本次是否新建了纹理（新纹理没有旧像素，预览须在开帧前把它当作根布局替换整块重画）。
			bool Ensure(const Pipeline::DeviceEpoch &epoch, ID2D1DeviceContext *dc, UINT w, UINT h, bool *created = nullptr)
			{
				if (created) *created = false;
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
				if (created) *created = true;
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

		struct EditHelp
		{
			EditHelpState state;
			ImRect anchor, flyout, close;
			bool anchorHot = false, closeHot = false, showClose = false;
			float amount = 0;

			bool Contains(ImVec2 mouse) const { return anchor.Contains(mouse) || flyout.Contains(mouse); }

			// 在页面窗口处理上一次实际画出的命中框。预览子窗口不接收输入，列表已在帧首让出悬停。
			void Input(bool hovered, const ImRect& clip)
			{
				const auto& io = ImGui::GetIO();
				const bool overAnchor = hovered && anchor.Contains(io.MousePos);
				const bool inside = hovered && flyout.Contains(io.MousePos);
				const auto button = [](const char* name, const ImRect& rect, bool& hot) {
					const auto id = ImGui::GetID(name);
					bool held = false;
					hot = false;
					return rect.GetHeight() > 0 && ImGui::ItemAdd(rect, id, nullptr, ImGuiItemFlags_NoNav)
						&& ImGui::ButtonBehavior(rect, id, &hot, &held, ImGuiButtonFlags_PressedOnClick | ImGuiButtonFlags_NoNavFocus);
				};
				ImGui::PushClipRect(clip.Min, clip.Max, false);
				const bool activate = button("##component-edit-help", anchor, anchorHot);
				const bool dismiss = button("##component-edit-close", close, closeHot)
					|| ((io.MouseClicked[0] || io.MouseClicked[1]) && !overAnchor && !inside);
				ImGui::PopClipRect();
				if (anchorHot || closeHot) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
				state.Update(anchorHot && io.MouseSource != ImGuiMouseSource_TouchScreen, activate, dismiss);
			}

			// 渐显/渐隐进度（0 为完全隐藏）；仍在过渡时宿主需继续唤醒。
			bool Animating() const { return amount != (state.Open() ? 1.f : 0.f); }

			void Draw(ImDrawList* list, const ImRect& capsule, const ImRect& clip, float step)
			{
				anchor = capsule;
				anchor.ClipWith(clip);
				flyout = close = {};
				const bool open = state.Open();
				amount += ((open ? 1.f : 0.f) - amount) * step;
				if (amount < 1.f / 255) amount = 0;
				else if (amount > 254.f / 255) amount = 1;
				// 关闭按钮是否显示只在打开期间更新：退场渐隐时保持最后的样子，不在淡出中途闪掉。
				if (open) showClose = state.Pinned();
				if (amount <= 0) return;

				// 说明与胶囊之间留一道间隙。关闭按钮那一列无论是否显示都保留，悬停与固定两态宽度和换行一致。
				const auto text = IA(I18nKey.SettingsUI.Related.EditHelp);
				const float padding = Design::Pixels(12), side = Design::Pixels(32), inset = Design::Pixels(4), gap = Design::Pixels(8);
				const float width = (std::min)(Design::Pixels(380), clip.GetWidth());
				const float textWidth = width - padding * 2 - side - inset;
				// 极小裁剪区无法呈现完整关闭按钮时，解除固定，避免保留不可见的浮窗。
				if (textWidth <= 0 || anchor.Min.y - gap - clip.Min.y < side + 2 * inset)
				{
					state.Dismiss(true);
					amount = 0;
					return;
				}
				const float height = (std::max)(side + 2 * inset, Design::TextHeight(text.c_str(), textWidth) + 2 * padding);
				const float bottom = anchor.Min.y - gap;
				const float x = std::clamp(anchor.GetCenter().x - width / 2, clip.Min.x, (std::max)(clip.Min.x, clip.Max.x - width));
				const float y = (std::max)(clip.Min.y, bottom - height);
				const ImRect rect{x, y, x + width, bottom};
				const ImRect button{rect.Max.x - inset - side, y + inset, rect.Max.x - inset, y + inset + side};
				// 只有固定后的浮窗接收点击（关闭键与“点内部不收起”）；悬停预览和退场中的浮窗不拦截预览输入。
				if (open && showClose)
				{
					flyout = rect;
					close = button;
				}
				const auto& colors = Design::PaletteForTheme(Design::IsDarkMode());
				const auto fade = [&](ImU32 color) {
					const auto alpha = ImU32(std::round(((color >> IM_COL32_A_SHIFT) & 0xFF) * amount));
					return (color & ~IM_COL32_A_MASK) | (alpha << IM_COL32_A_SHIFT);
				};
				list->AddRectFilled(rect.Min, rect.Max, fade(colors.cardSecondary), Design::Pixels(8));
				list->AddRect(rect.Min, rect.Max, fade(colors.stroke), Design::Pixels(8));
				list->PushClipRect(rect.Min, rect.Max, true);
				Design::TextAt(text.c_str(), {x + padding, y + padding}, textWidth, ImFluentTextStyle_Body, fade(colors.textPrimary));
				if (showClose)
				{
					if (closeHot && close.GetHeight() > 0) list->AddRectFilled(button.Min, button.Max, fade(colors.subtleHover), Design::Pixels(4));
					ImFluent::DrawIcon(list, "\uf369", button.Min, button.Max, 16.f, fade(colors.textPrimary));
				}
				list->PopClipRect();
			}
		};

		struct Editor
		{
			BarContentInstance instance;
			FrameTarget& target = instance.Target();
			PreviewSink sink{target};
			Texture preview, overlay;
			ComPtr<ID2D1DeviceContext> dc;
			uint64_t generation = 0, revision = 0, pointerSerial = 0;
			std::optional<BarLayoutModel> model;
			std::optional<PanelLayoutValues> panelLayout, panelAtPress;
			PreviewFrame visible;
			PreviewPressInput<BarContentInstance, PreviewHit> input;
			std::variant<Position, std::string> source;
			int lastFrame = -1;
			ImGuiID capture = 0;
			bool dirty = true;
			double fixedUntil = 0;
			ImVec2 lastMouse{};
			// 上一帧预览块左上角（屏幕坐标）：组件列表先于预览提交，列表前的覆盖层命中判定用它换算本地坐标。
			std::optional<ImVec2> lastOrigin;
			// 最近一次已确认帧的主栏本体（纹理坐标）。实例状态一变（如松手选中工具）就作废命中几何，
			// 而页面在下一帧预览推进之前就要按本体排布列表与预览块，因此不能直接读 Geometry()。
			std::optional<D2D1_RECT_F> body;
			// 组件列表与预览共同的页面窗口（上一帧记录）：帧首认领悬停时本帧尚未进入该窗口。
			ImGuiWindow* page = nullptr;
			std::optional<ImVec2> cursorStart, cursorEnd;
			EditHelp help;
			float trashAmount = 0;
			bool trashEnabled = false, trashHot = false;
			bool discardPending = false, previewReady = false;
			// 组件卡片“+”把组件加入 More 后请求展开；同帧预览同步布局后消费（卡片先于预览提交）。
			bool revealMore = false;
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
				// 不含栏目透明度：预览固定按主题默认值显示，改设置不必整幅重画。
				double theme;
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
				if (!fadeTrash)
				{
					help = {};
					trashAmount = 0;
				}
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
				// 浮层纹理像素即将改变：先推进修订号，设置帧不会把本帧当作重复帧跳过。
				++textureRevision;
				const RECT block{0, 0, static_cast<LONG>(w), static_cast<LONG>(h)};
				return sink.Paint(dc.Get(), texture.bitmap.Get(), generation, block, block, std::ref(paint), discardPending);
			}
			// 预览按表面帧管线的计划光栅（ui3-layers §7.1）：纹理新建在开帧前报告；只清空并重画计划给出的范围，
			// 静止帧不光栅。是否出帧、刷新哪里只由管线决定，宿主只报告样式变化与提交结果。
			bool Present(const Pipeline::DeviceEpoch &epoch, const PreviewFrame &frame, UINT w, UINT h, bool structuralChange)
			{
				bool created = false;
				const bool ensured = preview.Ensure(epoch, dc.Get(), w, h, &created);
				const auto plan = instance.Plan(structuralChange, created);
				bool ok = ensured;
				if (ok && plan.raster)
				{
					// 预览纹理像素即将改变（失败时损伤区也可能已清空）：先推进修订号。
					++textureRevision;
					ok = SUCCEEDED(sink.Paint(dc.Get(), preview.bitmap.Get(), generation,
						{0, 0, static_cast<LONG>(w), static_cast<LONG>(h)}, plan.damage,
						[&] { return instance.Draw(target, frame); }, discardPending));
				}
				instance.Complete(plan, ok);
				return ok;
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
					// 切页即收起 More（直接落定，回到本页不播放收起动画）。
					editor->instance.CollapseMore();
					editor->revealMore = false;
					editor->fixedUntil = 0;
					// 离页后窗口可能已改变尺寸：重新进入时，在本页首帧预览确认之前，不按离页前的原点认领悬停。
					editor->previewReady = false;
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
			int sizeMode = DesktopBarInstance().barStyle.appliedSizeMode.load();
			ImGuiContext* previous = ImGui::GetCurrentContext();
			ImGuiContext* context = ImGui::CreateContext();
			~Restore()
			{
				ImGui::DestroyContext(context);
				ImGui::SetCurrentContext(previous);
				UiAnimationEnabled = animation;
				DesktopBarInstance().barStyle.appliedSizeMode.store(sizeMode);
				config.ReplaceBarLayout(barLayout, false);
				config.ReplacePanelLayout(layout);
			}
		} restore;
		ImGui::SetCurrentContext(restore.context);
		UiAnimationEnabled = false;
		DesktopBarInstance().barStyle.appliedSizeMode.store(static_cast<int>(fixture.sizeMode));
		config.ReplaceBarLayout(ToConfig(fixture, fixture.sizeMode, restore.barLayout), false);
		BarButtons buttons{DesktopBarInstance()};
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
			return e.Present(epoch, frame, 1000, 620, false);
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
	std::uint64_t Revision()
	{
		return textureRevision;
	}
	void RevealMore()
	{
		Session().revealMore = true;
		Wake();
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
	float ReservedHeight()
	{
		if (!editor || editor->visible.bounds.bottom <= 0 || !editor->body) return 0;
		const auto& e = *editor;
		return (std::max)(0.f, e.visible.bounds.bottom - e.body->top);
	}
	float BlockBottom(float edge)
	{
		const float gap = Design::Pixels(Design::RowGap);
		if (!editor || editor->visible.bounds.bottom <= 0 || !editor->body) return std::floor(edge - gap);
		// 胶囊在主栏下方预留区居中（TrashBounds），块底低于胶囊下沿的余量越出到正文底部内边距里。
		const auto& e = *editor;
		const float reserve = (std::max)(0.f, e.visible.bounds.bottom - e.body->bottom);
		const float capsule = (std::min)(Design::Pixels(36), reserve);
		return std::floor(edge - gap + (reserve - capsule) / 2);
	}
	// 预览在组件列表之后绘制、浮在列表之上：主栏本体、展开的面板与 More 盖住的列表不受理悬停与按下。
	// 本体按上一帧已确认的矩形判定（内边距空白也算），其余按上一帧呈现命中；预览块其余透明处仍归列表。
	static void ClaimOverlayHoverFor(ImGuiWindow* page)
	{
		if (!editor || !editor->previewReady || !editor->lastOrigin || !page) return;
		auto &e = *editor;
		auto &g = *ImGui::GetCurrentContext();
		bool underPage = false;
		for (auto* w = g.HoveredWindow; w && !underPage; w = w->ParentWindow) underPage = w != page && w->ParentWindow == page;
		if (!underPage) return;
		const ImVec2 mouse = ImGui::GetIO().MousePos;
		if (!ImGui::IsMousePosValid(&mouse)) return;
		const ImVec2 offset = Offset(*e.lastOrigin, e.visible);
		const D2D1_POINT_2F local{mouse.x - offset.x, mouse.y - offset.y};
		const bool onBody = e.body && local.x >= e.body->left && local.x < e.body->right
			&& local.y >= e.body->top && local.y < e.body->bottom;
		if (!onBody && !e.help.Contains(mouse) && e.instance.HitTest(local, true).kind == PreviewHitKind::Empty) return;
		// 本帧悬停归页面窗口：列表控件不再悬停与受理按下，预览按页面窗口悬停接收输入。
		g.HoveredWindow = page;
		g.HoveredWindowUnderMovingWindow = page;
	}
	void ClaimOverlayHoverBeforeScrolling()
	{
		// 上一帧画过组件页才认领（页面窗口取上一帧记录的同一窗口）。
		if (editor && editor->lastFrame == ImGui::GetFrameCount() - 1) ClaimOverlayHoverFor(editor->page);
	}
	void ClaimOverlayHover()
	{
		auto* page = ImGui::GetCurrentWindow();
		if (editor) editor->page = page;
		ClaimOverlayHoverFor(page);
	}
	void Draw(ImGuiWindow* scroll, void (*queueWrite)(), float pageOpacity, bool inputBlocked, float bottom)
	{
		auto &e = Session();
		auto &io = ImGui::GetIO();
		auto *window = ImGui::GetCurrentWindow();
		e.capture = window->GetID("##component-preview");
		// 进入组件页时直接应用当前布局的相机目标。
		if (e.lastFrame != ImGui::GetFrameCount() - 1) e.instance.ResetCamera();
		e.lastFrame = ImGui::GetFrameCount();
		e.previewReady = false;
		auto &buttons = DesktopBarInstance().barButtonSet;
		const auto published = e.SyncLayout(buttons);
		// “+”加入 More 的展开请求：同步布局后才能看到新项；无可见 More 项（含未应用）时为空操作，请求只用一次。
		const bool reveal = std::exchange(e.revealMore, false);
		if (!published) return;
		if (reveal) e.instance.SetMoreExpanded(true);
		auto epoch = Pipeline::GetDeviceEpoch();
		if (!e.Device(epoch))
		{
			e.Cancel();
			Wake();
			return;
		}
		// 推进前按上一确认帧的块高处理输入，首帧按高度上限估计。
		const float heightLimit = (std::max)(Design::Pixels(80), scroll->InnerClipRect.GetHeight() * 0.5f);
		const float blockHeight = e.visible.extent.height > 0 ? e.visible.extent.height : heightLimit;
		ImVec2 origin{ImGui::GetCursorScreenPos().x, std::floor(bottom - blockHeight)};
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
		// 预览固定在页面底部，上方组件列表独立滚动；预览（含 More 多行扩展）最多占正文视口一半。
		in.height = heightLimit;
		in.targetHeight = Design::Pixels(64);
		// 提示浮窗按设置窗口的系统 DIP 缩放，不随预览（主栏）缩放与尺寸档位变化。
		in.hintScale = Design::Pixels(1.0F);
		in.sizeMode = published->sizeMode;
		// 将固定底边到裁剪上沿的空间交给预览，块高和纹理原点由同一帧的相机决定。
		in.bottomAnchoredHeight = (std::max)(heightLimit, std::floor(bottom - window->ClipRect.Min.y));
		// 预览的绘制与指针判定共用的宿主裁剪：上沿为页面可视区上沿，下沿放宽到正文窗口外框（块底可越进底部内边距）。
		const ImRect hostClip(window->ClipRect.Min, scroll->OuterRectClipped.Max);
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
			LocalRect(hostClip, offset)};
		const bool helpHit = windowHovered && e.help.Contains(mouse);
		const bool over = windowHovered && !helpHit && pressLocation.ClippedIn() && pressLocation.InsidePreview();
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
			const bool waitForLeave = windowHovered && e.help.anchor.Contains(mouse);
			e.Cancel();
			e.help.state.Dismiss(waitForLeave);
			e.fixedUntil = 0;
		}
		else if (e.input.drag.Phase() == DragPhase::Idle)
		{
			e.help.Input(windowHovered, hostClip);
			if (e.help.state.Open()) e.fixedUntil = 0;
		}
		const auto presentedHit = e.instance.HitTest(local, true);
		const double now = ImGui::GetTime();
		const bool leftPress = ImGui::IsMouseClicked(0);
		// 点外部收起只针对属性面板；More 展开后不随外部按下收起（便于连续拖入多个控件），只由 More 入口、X、打开属性面板与离页收起。
		const auto* viewport = ImGui::GetMainViewport();
		const ImRect settingsRect(viewport->Pos, {viewport->Pos.x + viewport->Size.x, viewport->Pos.y + viewport->Size.y});
		const bool hadPress = e.input.drag.Phase() != DragPhase::Idle;
		if (e.input.DismissPanelOnPress(e.instance, inputBlocked || helpHit, io.MouseClicked[0], io.MouseClicked[1],
			windowHovered, pressLocation, settingsRect.Contains(mouse)))
		{
			if (hadPress && e.input.drag.Phase() == DragPhase::Idle)
			{
				e.panelAtPress.reset();
				e.ClearCapture();
			}
			e.dirty = true;
		}
		// 预览在组件列表之后提交，本帧悬停 ID 已包含列表项；不看上一帧（否则刚从卡片移入覆盖面板时首击被挡）。
		if (e.input.drag.Phase() == DragPhase::Idle && !cancelled && over && free && ImGui::GetCurrentContext()->HoveredId == 0 && leftPress)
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
							*in.bottomAnchoredHeight,
							in.edgeLighting,
							in.dynamicLighting,
							in.fractionalFont,
							{static_cast<double>(in.drawPenContext.paintDevice), in.drawPenContext.effectiveDpi,
							 static_cast<double>(in.drawPenContext.pixelWidth), static_cast<double>(in.drawPenContext.pixelHeight)},
							in.typography.revision,
							GetThemeLightWeight(),
							UiAnimationEnabled,
							UiAnimationSpeedRate};
		auto frame = e.instance.Advance(in);
		// 是否光栅、光栅哪里只由预览的表面帧管线决定（ui3-layers §7）；宿主只报告样式变化（无视觉键登记的结构变化）。
		// 静止时纹理保留已确认的像素，不再重画。
		{
			const bool ok = e.Present(epoch, frame, UINT(in.width), UINT(std::ceil(*in.bottomAnchoredHeight)),
				!e.style || *e.style != style);
			e.dirty = !ok;
			if (ok)
			{
				e.visible = frame;
				e.style = style;
				// 几何已随本帧确认：缓存主栏本体，供下一帧页面排布（本帧稍后的松手激活会作废命中几何）。
				if (const auto& geometry = e.instance.Geometry(); geometry.frameId) e.body = geometry.body;
			}
			else
			{
				e.Cancel();
				Wake();
				return;
			}
		}
		e.previewReady = !inputBlocked;
		// 本帧块高和纹理原点都已确认，贴图与松手命中使用同一个偏移。
		origin.y = std::floor(bottom - e.visible.extent.height);
		e.lastOrigin = origin;
		offset = Offset(origin, e.visible);
		local = {mouse.x - offset.x, mouse.y - offset.y};
		const auto hit = e.instance.HitTest(local, e.input.PanelDragging());
		// 预览画在组件列表之后建立的透明子窗口里：子窗口晚于列表绘制，向上展开的面板与 More 盖在列表之上；
		// 子窗口不接收鼠标，悬停与按下仍按页面窗口和几何判定（覆盖区由 ClaimOverlayHover 在列表前归还）。
		ImGui::SetCursorScreenPos(offset);
		// 块底可越进正文底部内边距（胶囊到底边留一个行距）：子窗口裁剪取父级 ClipRect，先放宽到正文窗口外框。
		ImGui::PushClipRect(hostClip.Min, hostClip.Max, false);
		const float layerHeight = (std::max)(1.f, std::ceil(e.visible.bounds.bottom));
		ImGui::BeginChild("##component-preview-layer", {width, layerHeight}, ImGuiChildFlags_None,
			ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar
			| ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings);
		// 入场区块建在子窗口内：透明度组只包住子窗口自己的列表。建在页面窗口时，入场期间子窗口会被并入
		// 页面窗口列表，而页面窗口列表先于组件列表子窗口绘制，预览被卡片盖住，淡入结束才回到最上层。
		Design::PageBlockScope previewBlock("##component-preview-block");
		auto* list = ImGui::GetWindowDrawList();
		const int imageBegin = list->VtxBuffer.Size;
		// 连同块上方的越界区一起贴出（无面板时该区透明），面板覆盖在组件列表与页面标题之上。
		e.preview.Image(list, offset, PanelArea(e.visible));
		const int imageEnd = list->VtxBuffer.Size;
		const bool dragging = DragActive();
		const bool release = pointer == e.input.drag.PointerId() && ImGui::IsMouseReleased(0);
		const auto &palette = Design::GetPalette();
		const auto &keys = I18nKey.SettingsUI.Component;
		const PreviewPointerLocation dropLocation{local, e.visible.bounds, LocalRect(hostClip, offset)};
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
		if (dragging) e.help = {};
		if (!panelDragging)
		{
			const auto label = IA(dragging ? keys.TrashLabel : I18nKey.SettingsUI.Related.EditBar);
			const float padding = Design::Pixels(16), glyph = Design::Pixels(16), gap = Design::Pixels(8);
			const float labelWidth = Design::TextWidth(label.c_str());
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
			// 常驻底板只绘制一份文字，删除状态的颜色沿用拖动进度淡入淡出。
			const auto fade = [&](ImU32 idle, ImU32 active) {
				return ImGui::ColorConvertFloat4ToU32(ImLerp(ImGui::ColorConvertU32ToFloat4(idle),
					ImGui::ColorConvertU32ToFloat4(active), e.trashAmount));
			};
			if (capsule.GetHeight() > 0)
			{
				const auto& colors = Design::PaletteForTheme(Design::IsDarkMode());
				const auto ink = fade(colors.textPrimary,
					e.trashHot ? ImGui::ColorConvertFloat4ToU32(ImFluent::GetStyle().Colors[ImFluentCol_TextOnAccentPrimary])
					: e.trashEnabled ? colors.textPrimary : colors.textDisabled);
				const auto fill = fade(colors.cardSecondary,
					e.trashHot ? ImGui::ColorConvertFloat4ToU32(ImFluent::GetStyle().Colors[ImFluentCol_SystemFillCritical]) : colors.card);
				const float rounding = capsule.GetHeight() / 2;
				list->AddRectFilled(capsule.Min, capsule.Max, fill, rounding);
				if (e.help.anchorHot) list->AddRectFilled(capsule.Min, capsule.Max, colors.rowHover, rounding);
				list->AddRect(capsule.Min, capsule.Max, fade(colors.stroke, e.trashHot ? 0 : colors.stroke), rounding);
				const float centerY = capsule.GetCenter().y;
				const float glyphLeft = capsule.Min.x + padding;
				const float textLeft = glyphLeft + glyph + gap;
				list->PushClipRect(capsule.Min, capsule.Max, true);
				ImFluent::DrawIcon(list, dragging ? "\uf34c" : "\uf63d", {glyphLeft, centerY - glyph / 2},
					{glyphLeft + glyph, centerY + glyph / 2}, 16.0F, ink);
				const float textWidth = (std::min)(labelWidth + 1, capsule.Max.x - padding - textLeft);
				if (textWidth > 0)
					Design::TextAt(label.c_str(), {textLeft, centerY - Design::TextHeight(label.c_str(), labelWidth + 1) / 2},
						textWidth, ImFluentTextStyle_Body, ink);
				list->PopClipRect();
				if (!dragging) e.help.Draw(list, capsule, ImGui::GetCurrentWindow()->ClipRect, step);
				else if (release) e.help.anchor = capsule;
			}
			else e.help = {};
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
				list->AddLine(a, b, palette.accent, thickness);
				for (auto point : {a, b})
					list->AddCircleFilled(point, thickness / 2, palette.accent);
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
				// 松手后指针可能仍停在原删除区，等移出胶囊后才恢复悬停提示。
				e.Cancel(true);
				e.help.state.Dismiss(e.help.anchor.Contains(mouse));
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
		// 子窗口内只有绘制命令、光标不前进：用零宽占位把区块底撑到子窗口底，否则块顶贴可视区上沿时
		// 区块按“不可见”跳过入场。占位与子窗口等高，不产生滚动范围。
		ImGui::SetCursorScreenPos(offset);
		ImGui::Dummy({0.f, layerHeight});
		// 区块收尾（入场位移与整体透明度）在子窗口结束前执行，只作用于子窗口自己的列表。
		FinishPreviewBlock(previewBlock, *list, imageBegin, imageEnd, pageOpacity);
		ImGui::EndChild();
		ImGui::PopClipRect();
		// 唤醒仍归宿主（输入、拖动、垃圾桶、推进与两个期限）；管线尚有出帧需求（失败重试、调试末帧等）时同样唤醒。
		if (e.dirty || dragging || e.trashAmount > 0 || e.help.Animating() || frame.active || frame.hintDeadline || frame.panelDeadline
			|| e.instance.NeedsPresent()) Wake();
	}
}

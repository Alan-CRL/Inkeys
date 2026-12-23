#include "Setting.Pages.h"
#include "Setting.HomeBrand.h"
#include "imfluent/imfluent_internal.h"
#include <cstring>
#include <cfloat>
#include <format>
#include "../../../IdtI18n.h"
#include "../../../IdtI18nKeys.g.h"
#include <array>
#include "imgui/imgui_internal.h"
#include "../../Drawing/Draw3/Draw3.CursorSettings.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <system_error>

import Inkeys.Conv.Text;
import Inkeys.Display;
import Inkeys.Other.Config;
import Inkeys.UI.StartupPlacement;

namespace Inkeys::UI::Setting::Design
{
	namespace
	{
		// 页面只读声明中的控件与文案，索引和导航由搜索模块独立展开。
		namespace SearchRows
		{
			struct Row
			{
				const char* id;
				const char* title;
				std::string_view descriptions;

				std::string Title() const { return IA(title); }
				std::string Description() const
				{
					// 多段说明的第一项是行正文，其余为附注或按条件选用的文案。
					return IA(std::string(descriptions.substr(0, descriptions.find('|'))));
				}

				// 重复行用「PushID 索引/局部 ID」定位，控件仍沿用原来的 ImGui ID 栈。
				const char* LocalId() const
				{
					const char* slash = std::strchr(id, '/');
					return slash ? slash + 1 : id;
				}

				// 同一局部 ID 下的多行按完整标识定位，沿用标准行实际提交后的游标和行距。
				void LocateScoped(const ImVec2& origin) const
				{
					LocateRow(id, origin, { origin.x + ImGui::GetContentRegionAvail().x,
						ImGui::GetCursorScreenPos().y - Pixels(RowGap) });
				}
			};

			void LocateCard(const Row& row)
			{
				// EndCard 后父窗口的最后一个 item 就是该卡片，离屏时也保留布局。
				LocateRow(row.id, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
			}

			InlineRowContent LocatedCombo(const char* id, const char* label, int& value,
				const std::vector<std::string>& items, bool& changed, const char* visibilityId = nullptr, bool visible = true)
			{
				auto content = InlineCombo(id, label, value, items, changed, visibilityId, visible);
				content.render = [id, render = std::move(content.render)](const LayoutRect& bounds) {
					render(bounds);
					LocateRow(id, { bounds.left, bounds.top }, { bounds.right, bounds.bottom });
				};
				return content;
			}

#define SEARCH_NAMED(name, id, page, section, detail, title, description, options, parent) \
			constexpr Row name{ id, title, description };
#include "Setting.Search.Pages.def"
#undef SEARCH_NAMED
		}

		struct InlineSpan { std::string text; HomeAction action = HomeAction::None; };
		struct InlineFragment { std::string text; float x, y, width; size_t span, line; HomeAction action; };
		struct InlineLayout { std::vector<InlineFragment> fragments; float height = 0; };

		InlineLayout MeasureInline(std::initializer_list<InlineSpan> spans, float width,
			ImFluentTextStyle role, bool centered, float fontSize = 0, float lineDip = 0)
		{
			InlineLayout result;
			std::string joined; for (const auto& span : spans) joined += span.text;
			ImFluent::PushFont(role, fontSize);
			const float lineHeight = Pixels(lineDip ? lineDip : role == ImFluentTextStyle_Caption ? CaptionText.lineHeight : BodyText.lineHeight);
			const char* cursor = joined.c_str(); const char* end = cursor + joined.size(); size_t line = 0;
			while (cursor < end)
			{
				const char* stop = ImGui::GetFont()->CalcWordWrapPosition(ImGui::GetFontSize(), cursor, end, width);
				if (stop == cursor) { unsigned codepoint; stop += (std::max)(1, ImTextCharFromUtf8(&codepoint, cursor, end)); }
				const float lineWidth = ImGui::CalcTextSize(cursor, stop).x;
				float x = centered ? (width - lineWidth) * .5F : 0;
				size_t offset = 0, spanIndex = 0;
				for (const auto& span : spans)
				{
					const size_t from = (std::max)(offset, static_cast<size_t>(cursor - joined.c_str()));
					const size_t to = (std::min)(offset + span.text.size(), static_cast<size_t>(stop - joined.c_str()));
					if (to > from)
					{
						std::string text = joined.substr(from, to - from);
						const float fragmentWidth = ImGui::CalcTextSize(text.c_str()).x;
						result.fragments.push_back({text, x, line * lineHeight, fragmentWidth, spanIndex, line, span.action});
						x += fragmentWidth;
					}
					offset += span.text.size(); ++spanIndex;
				}
				cursor = stop; while (cursor < end && (*cursor == ' ' || *cursor == '\t')) ++cursor;
				++line;
			}
			result.height = line * lineHeight;
			ImFluent::PopFont();
			return result;
		}

		void DrawInline(const char* id, const InlineLayout& layout, ImVec2 origin,
			ImFluentTextStyle role, ImU32 color, HomeAction& action, float fontSize = 0, float lineDip = 0,
			HomeAction locate = HomeAction::None)
		{
			// 先测完整句子的换行；链接只登记各行中的真实片段，不把前后说明变成链接。
			ImGui::PushID(id);
			const float lineHeight = Pixels(lineDip ? lineDip : role == ImFluentTextStyle_Caption ? CaptionText.lineHeight : BodyText.lineHeight);
			ImFluent::PushFont(role, fontSize);
			ImRect linkBounds(FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX);
			for (const auto& fragment : layout.fragments)
			{
				const ImVec2 pos(origin.x + fragment.x, origin.y + fragment.y);
				ImU32 ink = color;
				if (fragment.action != HomeAction::None)
				{
					// 直接合并目标链接换行后的排版范围，片段被视口裁剪时也能定位。
					if (fragment.action == locate)
						linkBounds.Add(ImRect(pos, { pos.x + fragment.width, pos.y + lineHeight }));
					ImGui::PushID(static_cast<int>(fragment.span)); ImGui::PushID(static_cast<int>(fragment.line));
					ImGui::SetCursorScreenPos(pos);
					if (ImGui::InvisibleButton("##inline-link", {fragment.width, lineHeight}, ImGuiButtonFlags_EnableNav)) action = fragment.action;
					AllowContentDrag();
					ink = ImFluent::GetColorU32(ImGui::IsItemActive() ? ImFluentCol_AccentTextTertiary
						: ImGui::IsItemHovered() ? ImFluentCol_AccentTextSecondary : ImFluentCol_AccentTextPrimary);
					if (ImGui::IsItemHovered())
					{
						ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
						ImGui::GetWindowDrawList()->AddLine({pos.x,pos.y+lineHeight-1}, {pos.x+fragment.width,pos.y+lineHeight-1}, ink);
					}
					ImGui::PopID(); ImGui::PopID();
				}
				ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), ImGui::GetFontSize(),
					{std::round(pos.x),std::round(pos.y+(lineHeight-ImGui::GetFontSize())*.5F)},ink,fragment.text.c_str());
			}
			ImFluent::PopFont();
			ImGui::PopID();
			if (!linkBounds.IsInverted()) LocateRow(id, linkBounds.Min, linkBounds.Max);
		}

		void CenteredCopy(const char* text, ImVec2 origin, float width, ImFluentTextStyle role,
			ImU32 color, HomeAction& action)
		{
			DrawInline("##home-copy", MeasureInline({{text}}, width, role, true), origin, role, color, action);
		}

		void HeroBackground(ImDrawList* draw, ImVec2 origin, float width, float height)
		{
			const auto& palette = GetPalette();
			const int start = draw->VtxBuffer.Size;
			draw->AddRectFilled(origin, {origin.x+width,origin.y+height}, palette.heroFill, Pixels(4));
			// 仅着色本横幅的圆角顶点，保留抗锯齿 alpha；不会溢出到页面背景。
			for (int i = start; i < draw->VtxBuffer.Size; ++i)
			{
				auto& v = draw->VtxBuffer[i];
				const float x = std::clamp((v.pos.x-origin.x)/width, 0.0F, 1.0F);
				const float y = std::clamp((v.pos.y-origin.y)/height, 0.0F, 1.0F);
				ImU32 color = v.col & IM_COL32_A_MASK;
				for (int shift : {IM_COL32_R_SHIFT,IM_COL32_G_SHIFT,IM_COL32_B_SHIFT})
				{
					const float a = static_cast<float>((palette.heroMint >> shift) & 255), b = static_cast<float>((palette.heroLavender >> shift) & 255);
					const float base = static_cast<float>((palette.heroFill >> shift) & 255);
					color |= static_cast<ImU32>(std::round((a+(b-a)*x)*(1-y*.72F)+base*y*.72F)) << shift;
				}
				v.col = color;
			}
			draw->AddRect(origin, {origin.x+width,origin.y+height}, palette.heroStroke, Pixels(4));
		}

		bool HomePointerAllowed(const HomeMotionState& motion)
		{
			const auto& io=ImGui::GetIO();
			return !motion.EntryActive() && motion.entry!=HomeMotionState::Entry::Pending
				&& motion.pointerAllowed && !io.AppFocusLost && io.MouseSource==ImGuiMouseSource_Mouse
				&& !ImGui::IsAnyMouseDown() && !ImGui::IsAnyItemActive()
				&& !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId|ImGuiPopupFlags_AnyPopupLevel)
				&& ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows);
		}

		void DrawHomeBrand(ImDrawList* draw, ImVec2 origin, float width, HomeMotionState* motion)
		{
			const float height=HomeBrand::Height(width);
			const ImRect bounds(origin,{origin.x+width,origin.y+height});
			ImRect envelope=bounds; envelope.Expand(Pixels(14));
			const bool visible=envelope.Overlaps(ImGui::GetCurrentWindow()->ClipRect);
			if (motion) { motion->brandOrigin=origin; motion->brandWidth=width; motion->brandVisible=visible; }
			if (motion && motion->EntryActive()) { motion->x=motion->y=0; return; }
			if (!visible) return;
			if (!motion) { HomeBrand::Draw(draw,origin,width,IsDarkMode()); return; }
			float targetX=0, targetY=0;
			if (motion->enabled && HomePointerAllowed(*motion))
			{
				const auto mouse=ImGui::GetIO().MousePos, center=bounds.GetCenter();
				const float dx=(std::max)(0.0F,std::abs(mouse.x-center.x)-width*.5F);
				const float dy=(std::max)(0.0F,std::abs(mouse.y-center.y)-height*.5F);
				const float fade=1-HomeBrand::Smooth(std::hypot(dx,dy)/Pixels(120));
				targetX=std::clamp((mouse.x-center.x)/(width*.5F),-1.0F,1.0F)*fade;
				targetY=std::clamp((mouse.y-center.y)/(height*.5F),-1.0F,1.0F)*fade;
			}
			const float follow=1-std::exp(-motion->delta/.16F);
			auto advance=[&](float value,float target) {
				value+=(target-value)*follow;
				return !motion->enabled || std::abs(value-target)<.0001F ? target : value;
			};
			motion->x=advance(motion->x,targetX); motion->y=advance(motion->y,targetY);
			HomeBrand::Prepare(motion->cache,width,Pixels(1),IsDarkMode(),motion->x,motion->y);
			HomeBrand::Draw(draw,origin,width,IsDarkMode(),&motion->cache);
		}

		bool HomeIconButton(const char* id, const char* label, const char* icon, ImVec2 pos,
			float width, bool accent, HomeMotionState* motion)
		{
			ImGui::SetCursorScreenPos(pos);
			if (!accent)
			{
				const bool dark=IsDarkMode();
				ImFluent::PushStyleColor(ImFluentCol_ControlFillDefault,dark ? IM_COL32(255,255,255,14) : IM_COL32(255,255,255,155));
				ImFluent::PushStyleColor(ImFluentCol_ControlFillSecondary,dark ? IM_COL32(255,255,255,24) : IM_COL32(255,255,255,205));
				ImFluent::PushStyleColor(ImFluentCol_ControlFillTertiary,dark ? IM_COL32(255,255,255,10) : IM_COL32(255,255,255,115));
			}
			const bool pressed = accent ? AccentButton(id, {width,Pixels(36)}) : Button(id, {width,Pixels(36)});
			if (!accent) ImFluent::PopStyleColor(3);
			AllowContentDrag();
			float pulse=0;
			if (motion)
			{
				auto& state=motion->buttons[accent ? 1 : 0];
				const auto minimum=ImGui::GetItemRectMin(), maximum=ImGui::GetItemRectMax();
				motion->buttonBounds[accent ? 1 : 0]={minimum.x,minimum.y,maximum.x,maximum.y};
				const bool hovered=ImGui::IsItemHovered() && HomePointerAllowed(*motion);
				if (hovered && !state.hovered && motion->enabled) state.elapsed=0;
				state.hovered=hovered;
				state.elapsed=motion->enabled && motion->pointerAllowed ? (std::min)(.32F,state.elapsed+motion->delta) : .32F;
				pulse=state.elapsed<.32F ? std::sin(state.elapsed/.32F*3.141592654F) : 0;
			}
			ImDrawList* draw=ImGui::GetWindowDrawList();
			if (accent) draw->AddLine({pos.x+Pixels(4),pos.y+Pixels(1)},
				{pos.x+width-Pixels(4),pos.y+Pixels(1)},IM_COL32(255,255,255,32),Pixels(1));
			const ImU32 ink = ImFluent::GetColorU32(accent ? ImFluentCol_TextOnAccentPrimary : ImFluentCol_TextPrimary);
			const float textWidth = ControlTextWidth(label), groupWidth = Pixels(24) + textWidth;
			const float left = pos.x + (width-groupWidth)*.5F;
			const int start=draw->VtxBuffer.Size;
			ImFluent::DrawIcon(icon, {left,pos.y}, {left+Pixels(16),pos.y+Pixels(36)},16,ink);
			// 仅图标顶点动一下，控件命中框、标签和键盘焦点保持原位。
			const ImVec2 center(left+Pixels(8),pos.y+Pixels(18));
			const float angle=accent ? 0 : pulse*.14F, c=std::cos(angle), sn=std::sin(angle), growth=1+pulse*.12F;
			for (int i=start;i<draw->VtxBuffer.Size;++i)
			{
				auto& v=draw->VtxBuffer[i]; const float x=(v.pos.x-center.x)*growth,y=(v.pos.y-center.y)*growth;
				v.pos={center.x+x*c-y*sn,center.y+x*sn+y*c-(accent ? Pixels(1.5F)*pulse : 0)};
			}
			if (!accent && pulse>.001F)
			{
				const ImU32 glint=(Accent & ~IM_COL32_A_MASK)|(static_cast<ImU32>(pulse*120)<<IM_COL32_A_SHIFT);
				const ImVec2 point(left+Pixels(18),pos.y+Pixels(9));
				draw->AddLine({point.x-Pixels(2),point.y},{point.x+Pixels(2),point.y},glint);
				draw->AddLine({point.x,point.y-Pixels(2)},{point.x,point.y+Pixels(2)},glint);
			}
			ImFluent::PushFont(ImFluentTextStyle_Body, ControlText.size);
			draw->AddText(ImGui::GetFont(),ImGui::GetFontSize(),
				{std::round(left+Pixels(24)),std::round(pos.y+(Pixels(36)-ImGui::GetFontSize())*.5F)},ink,label);
			ImFluent::PopFont();
			return pressed;
		}

		void Link(const char* /*id*/, const char* label, HomeAction kind, HomeAction& action, bool bodyFont = false)
		{
			ImGui::PushID(static_cast<int>(kind));
			const std::string stableLabel = std::string(label) + "###link";
			// 作者联系方式统一正文大小，其他页面链接保留原控件字号与稳定 ID。
			if (bodyFont) ImFluent::PushFont(ImFluentTextStyle_Body);
			const bool pressed = bodyFont ? ImFluent::HyperlinkButton(stableLabel.c_str()) : HyperlinkButton(stableLabel.c_str());
			if (bodyFont) ImFluent::PopFont();
			if (pressed) action = kind;
			ImGui::PopID();
		}
	}

	HomeEntryPose ResolveHomeEntryPose(const HomeMotionState& state)
	{
		HomeEntryPose pose{state.brandOrigin,state.brandWidth,1,0};
		if (!state.EntryActive()) return pose;
		const float time=state.entryElapsed;
		pose.origin=state.entryStart; pose.width=state.entryStartWidth; pose.opacity=1;
		pose.writing=time>=HomeEntryTiming::WritingEnd ? 1.0F
			: std::clamp((time-HomeEntryTiming::Wait)/HomeEntryTiming::Writing,0.0F,1.0F);
		// 详情入口写完即原地渐隐；主页仍保留停留与归位。
		if (state.fadeOnly)
		{
			pose.opacity=1-HomeBrand::Smooth(std::clamp((time-HomeEntryTiming::WritingEnd)/HomeEntryTiming::Dock,0.0F,1.0F));
			return pose;
		}
		// 六笔完全写好后保持 600ms；1.90s 前不透出界面、不移动字标。
		if (time<=HomeEntryTiming::DockStart) return pose;
		const float phase=std::clamp((time-HomeEntryTiming::DockStart)/HomeEntryTiming::Dock,0.0F,1.0F), u=HomeBrand::Smooth(phase), v=1-u;
		const float dpi=Pixels(1), endWidth=state.brandWidth*1.004F;
		const ImVec2 start(state.entryStart.x+state.entryStartWidth*.5F,state.entryStart.y+HomeBrand::Height(state.entryStartWidth)*.5F);
		const ImVec2 target(state.brandOrigin.x+state.brandWidth*.5F,state.brandOrigin.y+HomeBrand::Height(state.brandWidth)*.5F+1.5F*dpi);
		const ImVec2 p1(start.x+36*dpi,start.y-42*dpi), p2(target.x-24*dpi,target.y-38*dpi);
		const ImVec2 center(v*v*v*start.x+3*v*v*u*p1.x+3*v*u*u*p2.x+u*u*u*target.x,
			v*v*v*start.y+3*v*v*u*p1.y+3*v*u*u*p2.y+u*u*u*target.y);
		pose.width=state.entryStartWidth+(endWidth-state.entryStartWidth)*u;
		pose.origin={center.x-pose.width*.5F,center.y-HomeBrand::Height(pose.width)*.5F};
		pose.opacity=1-HomeBrand::Smooth(phase);
		if (time>=HomeEntryTiming::SettleStart)
		{
			const float settle=1-HomeBrand::Smooth((time-HomeEntryTiming::SettleStart)/HomeEntryTiming::Settle);
			pose.width=state.brandWidth*(1+.004F*settle);
			pose.origin={state.brandOrigin.x+(state.brandWidth-pose.width)*.5F,
				state.brandOrigin.y+1.5F*dpi*settle+(HomeBrand::Height(state.brandWidth)-HomeBrand::Height(pose.width))*.5F};
		}
		return pose;
	}

	namespace { void ResolveHomeEntryLayout(HomeMotionState& state); }

	void ConfigureHomeEntryViewport(HomeMotionState& state, ImVec4 clientContent, ImVec4 contentClip)
	{
		state.clientContent=clientContent; state.contentClip=contentClip;
		state.viewportReady=clientContent.z>clientContent.x && clientContent.w>clientContent.y
			&& contentClip.z>contentClip.x && contentClip.w>contentClip.y;
		if (state.fadeOnly) ResolveHomeEntryLayout(state);
	}

	bool CanOmitHomeEntryRootBackground(const HomeMotionState& state, bool solidBackdrop,
		float styleAlpha, ImVec4 windowBackground) noexcept
	{
		// 同色不透明 clear 已建立底色；只省根填充，保留 Begin 原 flags 的边框与输入合同。
		return state.home && state.EntryActive() && solidBackdrop && styleAlpha==1 && windowBackground.w==1
			&& std::isfinite(windowBackground.x) && windowBackground.x>=0 && windowBackground.x<=1
			&& std::isfinite(windowBackground.y) && windowBackground.y>=0 && windowBackground.y<=1
			&& std::isfinite(windowBackground.z) && windowBackground.z>=0 && windowBackground.z<=1;
	}

	HomeEntryFrameKey MakeHomeEntryFrameKey(ImVec4 contentBounds, float gutter, std::uint64_t epoch,
		std::uint64_t fontSerial, int language, ImFont* regular, ImFont* strong, ImFont* icons, int backdrop)
	{
		const auto& io=ImGui::GetIO(); const auto* atlas=io.Fonts;
		HomeEntryFrameKey key;
		key.geometry={io.DisplaySize.x,io.DisplaySize.y,io.DisplayFramebufferScale.x,io.DisplayFramebufferScale.y,
			contentBounds.x,contentBounds.y,contentBounds.z,contentBounds.w,gutter,Pixels(1)};
		key.fonts={reinterpret_cast<std::uintptr_t>(atlas),reinterpret_cast<std::uintptr_t>(regular),
			reinterpret_cast<std::uintptr_t>(strong),reinterpret_cast<std::uintptr_t>(icons)};
		key.epoch=epoch; key.fontSerial=fontSerial; key.language=language; key.dark=IsDarkMode(); key.backdrop=backdrop;
		const auto& style=ImGui::GetStyle(); const auto color=style.Colors[ImGuiCol_WindowBg];
		key.material={style.Alpha,color.x,color.y,color.z,color.w};
		if (atlas->TexData)
		{
			key.texture=atlas->TexData->UniqueID; key.atlasWidth=atlas->TexData->Width; key.atlasHeight=atlas->TexData->Height;
		}
		return key;
	}

	bool BeginHomeEntryFrame(HomeMotionState& state, const HomeEntryFrameKey& key, bool allowFreeze)
	{
		auto& prep=state.preparation; prep.managed=true; ++prep.frame;
		prep.skipBackground=false; prep.fullFrame=true; prep.layoutReady=false; prep.previousElapsed=state.entryElapsed;
		if (!state.EntryActive() && state.entry!=HomeMotionState::Entry::Pending) return false;
		if (!prep.keyValid || prep.key!=key)
		{
			// DPI/布局/字形图集/资源 epoch 变化时先重走真实页；保留已消费 Show 与动画进度。
			prep.key=key; prep.keyValid=true; prep.ready=false; prep.warmFrames=0;
			prep.revealFrames=0; prep.revealReady=false; prep.revealPending=false;
			prep.restoreFrames=0; prep.restoreReady=prep.restorePending=false; state.entryLayoutValidated=false;
		}
		if (!allowFreeze) { FinishHomeEntry(state); return false; }
		if (!prep.ready || !state.EntryActive()) return false;
		const float next=(std::min)(state.EntryTotal(),state.entryElapsed+state.delta);
		if (!prep.revealReady && next>=HomeEntryTiming::WritingEnd)
		{
			// 书写完成后仍保持不透明：至少两次完整排布且 native 已消费当前测量后，再截无字标页。
			prep.revealPending=true;
			state.entryElapsed=(std::max)(state.entryElapsed,HomeEntryTiming::WritingEnd);
			return false;
		}
		if (next>=state.EntryTotal() && !prep.restoreReady)
		{
			// 终态前在缓存遮挡下恢复真实 child，至少两帧且尺寸就绪才解除遮挡。
			prep.restorePending=true;
			return false;
		}
		state.entryElapsed=next;
		if (next>=state.EntryTotal()) { FinishHomeEntry(state); return false; }
		// style alpha 非 1 时蒙版未真正不透明；截图就绪前仍需绘制实际底层。
		if (!prep.revealReady && key.material[0]!=1) return false;
		prep.skipBackground=true; prep.fullFrame=false; ++prep.skippedFrames;
		return true;
	}

	bool HomeEntryTexturesReady(const ImDrawData* data)
	{
		if (!data || !data->Textures) return false;
		for (const auto* texture : *data->Textures)
			if (texture->Status==ImTextureStatus_WantCreate || texture->Status==ImTextureStatus_WantUpdates) return false;
		const auto* texture=ImGui::GetIO().Fonts->TexData;
		return texture && texture->Status==ImTextureStatus_OK && texture->GetTexID()!=ImTextureID_Invalid;
	}

	void CompleteHomeEntryLayout(HomeMotionState& state)
	{
		auto& prep=state.preparation;
		prep.layoutReady=false;
		if (!prep.managed || !prep.fullFrame || !state.EntryActive()) return;
		// ImGui Begin 使用上帧测量：多层 AutoResize/换行的当前高度必须先传播到 native ContentSize。
		// 仅检查本帧真实提交的正文子树；按 CalcWindowContentSizes 的 explicit/保留/取整规则比较。
		auto ready=[&](auto&& self, ImGuiWindow* window) -> bool {
			const bool preserve=(window->Collapsed && window->AutoFitFramesX<=0 && window->AutoFitFramesY<=0)
				|| (window->Hidden && window->HiddenFramesCannotSkipItems==0 && window->HiddenFramesCanSkipItems>0);
			if (!preserve) for (int axis=0;axis<2;++axis)
			{
				const float explicitSize=window->ContentSizeExplicit[axis];
				const float measured=explicitSize!=0 ? explicitSize
					: ImTrunc64(window->DC.CursorMaxPos[axis]-window->DC.CursorStartPos[axis]);
				const float ideal=explicitSize!=0 ? explicitSize
					: ImTrunc64((std::max)(window->DC.CursorMaxPos[axis],window->DC.IdealMaxPos[axis])-window->DC.CursorStartPos[axis]);
				if (window->ContentSize[axis]!=measured || window->ContentSizeIdeal[axis]!=ideal) return false;
			}
			for (auto* child : window->DC.ChildWindows)
				if (child->Active && child->LastFrameActive==GImGui->FrameCount && !self(self,child)) return false;
			return true;
		};
		auto* content=ImGui::GetCurrentWindow();
		prep.layoutReady=!content->SkipItems && ready(ready,content);
	}

	void CompleteHomeEntryFrame(HomeMotionState& state, bool submitted, bool texturesReady, bool captured)
	{
		auto& prep=state.preparation;
		if (!prep.managed || prep.submitted==prep.frame || !state.EntryActive()) return;
		prep.submitted=prep.frame;
		if (!submitted || !texturesReady)
		{
			// 失败/遮挡帧不消费动画时间；下一次可呈现帧重新确认字体和资源事务。
			state.entryElapsed=prep.previousElapsed; prep.ready=false; prep.layoutReady=false; prep.warmFrames=0;
			prep.revealFrames=0; prep.revealReady=false; prep.restoreFrames=0; prep.restoreReady=prep.restorePending=false;
			if (++prep.attempts>=6) FinishHomeEntry(state);
			return;
		}
		if (!prep.fullFrame) return;
		if (!prep.ready)
		{
			// 最多六次准备；故障继续走原 Retry/DeviceLost，不能在加载页永久等待。
			if (++prep.attempts>=6) { FinishHomeEntry(state); return; }
			if (submitted && texturesReady) { if (++prep.warmFrames>=2) prep.ready=true; }
			else prep.warmFrames=0;
		}
		if (prep.revealPending && !prep.revealReady)
		{
			++prep.revealFrames;
			if (captured && prep.layoutReady && prep.revealFrames>=2) prep.revealReady=true;
			else if (prep.revealFrames>=6) FinishHomeEntry(state);
		}
		if (prep.restorePending && !prep.restoreReady)
		{
			++prep.restoreFrames;
			if (prep.layoutReady && prep.restoreFrames>=2) prep.restoreReady=true;
			else if (prep.restoreFrames>=6) FinishHomeEntry(state);
		}
	}

	void FilterHomeEntryDrawData(const HomeMotionState& state, ImDrawData* data,
		ImDrawList* root, ImDrawList* titleBar, ImDrawList* foreground)
	{
		if (!data || !state.preparation.managed || !state.preparation.ready || !state.EntryActive()
			|| (!state.preparation.skipBackground && !state.preparation.revealReady)) return;
		// 捕获帧保留完整背景；复用/终态暖帧仅提交标题栏与单份前景，根填充不可覆盖缓存像素。
		int count=0; data->TotalVtxCount=data->TotalIdxCount=0;
		for (auto* list : data->CmdLists)
		{
			if (list!=root && list!=titleBar && list!=foreground) continue;
			if (list==root)
				for (auto& command : list->CmdBuffer) command.ClipRect.w=(std::min)(command.ClipRect.w,state.clientContent.y);
			data->CmdLists[count++]=list;
			data->TotalVtxCount+=list->VtxBuffer.Size; data->TotalIdxCount+=list->IdxBuffer.Size;
		}
		data->CmdLists.resize(count); data->CmdListsCount=count;
	}

	bool ConsumeSettingHomeReset(std::uint64_t resetSerial, std::uint64_t& consumed,
		NavigationDestination& destination, NavigationState& navigation, HomeMotionState& motion)
	{
		if (resetSerial==consumed) return false;
		consumed=resetSerial; destination={}; FinishHomeEntry(motion);
		navigation.overlayOpen=navigation.flyoutOpen=navigation.restoreParentFocus=false;
		navigation.mouseReleaseBarrier=false;
		for (auto& group : navigation.groups) { group.expanded=false; group.reveal.Reset(0); }
		navigation.childFocusId=navigation.childWindowItemId=0; navigation.inlineChildFocused=false;
		navigation.scrollSelectedGroup=false;
		navigation.contentPage=0; navigation.contentSection=Section::None;
		navigation.contentReveal.Reset(1); navigation.flyoutReveal.Reset(0);
		navigation.ClearIndicator(); motion.buttons={};
		ImGui::ClearActiveID(); GImGui->MovingWindow=nullptr;
		// ClosePopupToLevel 要求栈非空；从首层弹窗保存的导航窗回溯，不能重新聚焦已关闭的弹窗。
		auto* focus=GImGui->NavWindow;
		if (!GImGui->OpenPopupStack.empty() && GImGui->OpenPopupStack[0].RestoreNavWindow)
			focus=GImGui->OpenPopupStack[0].RestoreNavWindow;
		while (focus && (focus->RootWindow->Flags & ImGuiWindowFlags_Popup)) focus=focus->RootWindow->ParentWindow;
		auto* root=focus ? focus->RootWindow : nullptr;
		if (!GImGui->OpenPopupStack.empty()) ImGui::ClosePopupToLevel(0,false);
		ImGui::NavMoveRequestCancel();
		// 无缺帧快速重开时根窗不 Appearing；清旧 ID 后保留正常 Tab 导航入口。
		if (root) { root->NavLastIds[0]=root->NavLastIds[1]=0; root->NavLastChildNavWindow=nullptr; }
		ImGui::FocusWindow(root);
		if (root) ImGui::NavInitWindow(root,true);
		return true;
	}

	ImU32 HomeEntryMaskColor(const HomeMotionState& state)
	{
		const float opacity=state.EntryActive() ? ResolveHomeEntryPose(state).opacity : 0.0F;
		return (AppBase & ~IM_COL32_A_MASK)|(static_cast<ImU32>(std::round(opacity*255))<<IM_COL32_A_SHIFT);
	}

	void RenderHomeEntryOverlay(const HomeMotionState& state)
	{
		if (!state.EntryActive()) return;
		const auto pose=ResolveHomeEntryPose(state); auto* draw=ImGui::GetForegroundDrawList();
		const auto bounds=state.clientContent;
		draw->PushClipRect({bounds.x,bounds.y},{bounds.z,bounds.w},false);
		if (pose.opacity>0)
			draw->AddRectFilled({bounds.x,bounds.y},{bounds.z,bounds.w},HomeEntryMaskColor(state));
		const int firstVertex=draw->VtxBuffer.Size;
		HomeBrand::DrawWriting(draw,pose.origin,pose.width,IsDarkMode(),pose.writing);
		if (state.fadeOnly)
			for (int i=firstVertex;i<draw->VtxBuffer.Size;++i)
			{
				auto& color=draw->VtxBuffer[i].col;
				const auto alpha=static_cast<ImU32>(std::round(((color>>IM_COL32_A_SHIFT)&0xff)*pose.opacity));
				color=(color & ~IM_COL32_A_MASK)|(alpha<<IM_COL32_A_SHIFT);
			}
		draw->PopClipRect();
	}

	bool CancelHomeEntryOnInput(HomeMotionState& state, const TitleBarGeometry* title, const ShellGeometry* shell)
	{
		if (!HomeEntryBlocksTitle(state)) return false;
		const auto& io=ImGui::GetIO();
		// 按下位置决定整次手势的归属，按住后移出标题栏或底部按钮也不打断开屏。
		const auto protectedPoint = [&](ImVec2 point) {
			const auto origin = ImGui::GetMainViewport()->Pos;
			point.x -= origin.x; point.y -= origin.y;
			if (title && title->HitsClientControl(point.x, point.y)) return true;
			if (!shell) return false;
			const auto& pane = shell->pane;
			const auto sections = ResolveNavigationPaneGeometry(pane.Width(), pane.Height(), ImFluent::GetStyle().NavItemHeight);
			// pane 与 footer 是两层 child，原点按 ImGui 的窗口规则分别取整。
			point.x -= ImTrunc(Pixels(pane.left));
			point.y -= ImTrunc(Pixels(pane.top)) + ImTrunc(Pixels(sections.footer.top));
			for (int index : { 2, 3 })
			{
				const auto& row = sections.footerItems[index];
				const float top = Pixels(row.top - sections.footer.top);
				if (point.x >= Pixels(row.left) && point.x < ImTrunc(Pixels(pane.Width())) - Pixels(row.left)
					&& point.y >= top && point.y < top + Pixels(row.Height())) return true;
			}
			return false;
		};
		bool cancel = false;
		// Win32 还可能把 Ctrl+F 单独作为 WM_CHAR 的 ACK 控制字符送到下一帧。
		for (const auto character : io.InputQueueCharacters)
			cancel |= character != 0x06;
		for (int button=0; button<ImGuiMouseButton_COUNT; ++button)
			if (io.MouseDown[button] && !protectedPoint(io.MouseClickedPos[button])) cancel=true;
		if ((io.MouseWheel!=0 || io.MouseWheelH!=0) && !protectedPoint(io.MousePos)) cancel=true;
		// 鼠标也会映射为命名键，不能重复处理。Ctrl+F 在开屏期间既不聚焦也不跳过动画。
		if (io.KeyCtrl && ImGui::IsKeyDown(ImGuiKey_F))
			ImGui::SetKeyOwner(ImGuiKey_F, ImGuiKeyOwner_Any, ImGuiInputFlags_LockUntilRelease);
		for (int key=ImGuiKey_NamedKey_BEGIN; key<ImGuiKey_MouseLeft; ++key)
			if (key!=ImGuiKey_LeftCtrl && key!=ImGuiKey_RightCtrl)
				cancel|=ImGui::IsKeyDown(static_cast<ImGuiKey>(key));
		if (cancel) FinishHomeEntry(state);
		// 返回本帧屏障：即使取消也不能把同一个按下穿透为链接/导航点击。
		return cancel;
	}

	namespace
	{
		void ResolveHomeEntryLayout(HomeMotionState& state)
		{
			if (!state.viewportReady || (!state.EntryActive() && state.entry!=HomeMotionState::Entry::Pending)) return;
			const float dpi=Pixels(1);
			const std::array<float,17> key{state.clientContent.x,state.clientContent.y,state.clientContent.z,state.clientContent.w,
				state.contentClip.x,state.contentClip.y,state.contentClip.z,state.contentClip.w,
				state.heroOrigin.x,state.heroOrigin.y,state.heroSize.x,state.heroSize.y,
				state.brandOrigin.x,state.brandOrigin.y,state.brandWidth,HomeBrand::Height(state.brandWidth),dpi};
			if (state.entryLayoutValidated && state.entryLayoutKey==key)
			{
				if (!state.preparation.managed) state.entryElapsed=(std::min)(state.EntryTotal(),state.entryElapsed+state.delta);
				if (state.entryElapsed>=state.EntryTotal()) FinishHomeEntry(state);
				return;
			}
			state.entryLayoutKey=key; state.entryLayoutValidated=true;
			state.entryStartWidth=(std::min)(580*dpi,(state.clientContent.z-state.clientContent.x)*.7F);
			state.entryStart={(state.clientContent.x+state.clientContent.z-state.entryStartWidth)*.5F,
				(state.clientContent.y+state.clientContent.w-HomeBrand::Height(state.entryStartWidth))*.5F};
			auto contains=[](ImVec4 rect,ImVec2 origin,ImVec2 size,float margin) {
				return origin.x-margin>=rect.x && origin.y-margin>=rect.y
					&& origin.x+size.x+margin<=rect.z && origin.y+size.y+margin<=rect.w;
			};
			bool fits=state.fadeOnly || contains(state.contentClip,state.heroOrigin,state.heroSize,0);
			// 在同一真实布局上验证完整曲线包络；首帧 AutoResize clip 未测量也不影响前景覆盖。
			HomeMotionState probe; probe.entry=HomeMotionState::Entry::Playing;
			probe.fadeOnly=state.fadeOnly;
			probe.brandOrigin=state.brandOrigin; probe.brandWidth=state.brandWidth;
			probe.entryStart=state.entryStart; probe.entryStartWidth=state.entryStartWidth;
			for (int i=0;fits && i<=64;++i)
			{
				probe.entryElapsed=HomeEntryTiming::DockStart+(HomeEntryTiming::Dock+HomeEntryTiming::Settle)*i/64;
				const auto pose=ResolveHomeEntryPose(probe);
				fits=contains(state.clientContent,pose.origin,{pose.width,HomeBrand::Height(pose.width)},14*dpi);
			}
			if (!fits) { state.entry=HomeMotionState::Entry::Skipped; state.x=state.y=0; return; }
			if (state.entry==HomeMotionState::Entry::Pending)
			{
				state.entry=HomeMotionState::Entry::Playing; state.entryElapsed=0; ++state.entries;
			}
			else if (!state.preparation.managed) state.entryElapsed=(std::min)(state.EntryTotal(),state.entryElapsed+state.delta);
			if (state.entryElapsed>=state.EntryTotal()) FinishHomeEntry(state);
		}
	}

	void ApplyContentAlpha(ImGuiWindow* window, float alpha)
	{
		// 旧页整棵内容（含自绘文字/图标和子卡片）作为一块淡出；块内重叠控件不各自透出下层。
		ApplyGroupOpacity(window, alpha);
	}

	VersionParts FormatVersion(const std::string& version, const std::string& date)
	{
		VersionParts result{ version, {}, {} };
		const auto isTriplet = [](std::string_view value)
		{
			for (int i = 0; i < 3; ++i)
			{
				const auto end = value.find_first_not_of("0123456789");
				if (value.empty() || end == 0) return false;
				if (i == 2) return end == std::string_view::npos;
				if (end == std::string_view::npos || value[end] != '.') return false;
				value.remove_prefix(end + 1);
			}
			return false;
		};
		const auto split = version.find_first_of("-+");
		if (split != std::string::npos && split + 1 < version.size() && isTriplet(std::string_view(version).substr(0, split)))
		{
			result.main = version.substr(0, split);
			result.suffix = version.substr(split);
		}

		// 日期版本只做显示转换，版本前缀与修订字母仍由更新模块按原值比较。
		std::string_view digits(date);
		const auto dash = digits.find('-');
		if (dash != std::string_view::npos && isTriplet(digits.substr(0, dash))) digits.remove_prefix(dash + 1);
		if (digits.size() < 8 || digits.substr(0, 8).find_first_not_of("0123456789") != std::string_view::npos ||
			digits.substr(8).find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ") != std::string_view::npos) return result;
		unsigned value = 0;
		std::from_chars(digits.data(), digits.data() + 8, value);
		const std::chrono::year_month_day day{ std::chrono::year(static_cast<int>(value / 10000)),
			std::chrono::month(value / 100 % 100), std::chrono::day(value % 100) };
		if (value >= 10000 && day.ok())
			result.date = std::format("{}-{}-{}", digits.substr(0, 4), digits.substr(4, 2), digits.substr(6, 2));
		return result;
	}

	VersionAction RenderVersionOverview(const VersionContent& content)
	{
		PageBlockScope motion("##version-overview");
		const auto& palette = GetPalette();
		const auto& keys = I18nKey.SettingsUI.Version.Overview;
		const auto parts = FormatVersion(content.version, content.date);
		const auto origin = ImGui::GetCursorScreenPos();
		const float width = ImGui::GetContentRegionAvail().x;
		const float pad = Pixels(width >= Pixels(520) ? 24.0F : 16.0F);
		const float left = origin.x + pad, inner = (std::max)(1.0F, width - 2 * pad);
		const float gap = Pixels(16);
		const float numberSize = inner >= Pixels(420) ? 54.0F : 40.0F;
		const float suffixSize = numberSize / 3;
		const auto caption = ImFluentTextStyle_Caption;
		const auto body = ImFluentTextStyle_Body;
		const auto bold = ImFluentTextStyle_BodyStrong;
		const auto number = MeasureInline({ { parts.main } }, inner, bold, false, numberSize, numberSize + 8);
		const auto suffix = MeasureInline({ { parts.suffix } }, inner, body, false, suffixSize, suffixSize + 6);
		const float numberWidth = number.fragments.empty() ? 0 : number.fragments.front().width;
		const float suffixWidth = suffix.fragments.empty() ? 0 : suffix.fragments.front().width;
		const bool wrapSuffix = number.fragments.size() > 1 || suffix.fragments.size() > 1 || numberWidth + suffixWidth > inner;
		const float numberHeight = number.height + (wrapSuffix ? suffix.height : 0);
		const auto date = parts.date.empty() ? std::string{} : IA(keys.Date) + "  " + parts.date;
		const auto badge = content.status == VersionStatus::Latest ? IA(keys.Latest) :
			content.status == VersionStatus::Available ? IA(keys.Available) :
			content.status == VersionStatus::Ahead ? IA(keys.Ahead) : std::string{};
		const float dateWidth = TextWidth(date.c_str(), caption);
		const float badgeWidth = badge.empty() ? 0 : (std::min)(inner, TextWidth(badge.c_str(), caption) + Pixels(20));
		const float badgeTextWidth = (std::max)(1.0F, badgeWidth - Pixels(20));
		const float badgeHeight = badge.empty() ? 0 : TextHeight(badge.c_str(), badgeTextWidth, caption) + Pixels(8);
		const float dateHeight = date.empty() ? 0 : TextHeight(date.c_str(), inner, caption);
		const float badgeOffset = date.empty() ? 0 : dateWidth + Pixels(12);
		// 先给文字留位。宽度不足时先收起字标，再把较长的状态放到下一行。
		const bool stackBadge = badgeHeight && dateHeight && badgeOffset + badgeWidth > inner;
		const float lineHeight = stackBadge ? dateHeight + Pixels(6) + badgeHeight : (std::max)(dateHeight, badgeHeight);
		const float brandWidth = (std::min)(Pixels(160), inner * .26F);
		const bool showBrand = inner >= Pixels(340) && !wrapSuffix && !stackBadge &&
			(std::max)(numberWidth + suffixWidth, badgeOffset + badgeWidth) + gap + brandWidth <= inner;
		const float lineY = origin.y + pad + numberHeight + (lineHeight ? Pixels(8) : 0);
		const float fieldsY = (std::max)(lineY + lineHeight, origin.y + pad + (showBrand ? HomeBrand::Height(brandWidth) : 0)) + Pixels(20);

		struct Field { std::string label, value; float top = 0, labelHeight = 0; };
		Field fields[] = {
			{ IA(keys.Channel), content.channel },
			{ IA(keys.Arch), content.architectures },
			{ IA(keys.Build), IA(content.release ? keys.Release : keys.Debug) + " · " + (content.automated ? "CI/CD" : IA(keys.Manual)) },
			{ IA(I18nKey.SettingsUI.CICD.BuildTime), content.buildTime }
		};
		float preferred = Pixels(112);
		for (const auto& field : fields)
			preferred = (std::max)({ preferred, TextWidth(field.label.c_str(), caption), TextWidth(field.value.c_str(), body) });
		const int columns = inner >= preferred * 4 + gap * 3 ? 4 : inner >= Pixels(248) + gap ? 2 : 1;
		const float cell = (inner - gap * (columns - 1)) / columns;
		float y = fieldsY;
		for (int row = 0; row < 4; row += columns)
		{
			float bottom = y;
			for (int i = row; i < row + columns; ++i)
			{
				auto& field = fields[i];
				field.top = y;
				field.labelHeight = TextHeight(field.label.c_str(), cell, caption) + Pixels(4);
				bottom = (std::max)(bottom, y + field.labelHeight + TextHeight(field.value.c_str(), cell, body));
			}
			y = bottom + gap;
		}

		const float ruleY = y;
		struct Destination { const SearchRows::Row& row; VersionAction action; std::string label = row.Title(); ImVec2 pos{}; float width = 0, height = 0; };
		Destination links[] = { { SearchRows::VersionChanges, VersionAction::Changes },
			{ SearchRows::VersionDownload, VersionAction::Download },
			{ SearchRows::VersionBuildDetails, VersionAction::BuildDetails } };
		const int count = content.automated ? 3 : 2;
		float x = 0, rowHeight = 0;
		y += Pixels(12);
		for (int i = 0; i < count; ++i)
		{
			auto& link = links[i];
			link.width = (std::min)(inner, TextWidth(link.label.c_str(), body) + Pixels(21));
			if (x && x + link.width > inner) { y += rowHeight + Pixels(8); x = rowHeight = 0; }
			link.pos = { left + (i == 2 ? inner - link.width : x), y };
			link.height = TextHeight(link.label.c_str(), (std::max)(1.0F, link.width - Pixels(20)), body);
			rowHeight = (std::max)(rowHeight, link.height);
			x += link.width + Pixels(24);
		}
		const float height = y + rowHeight + Pixels(14) - origin.y;
		ImGui::Dummy({ width, height });
		auto* draw = ImGui::GetWindowDrawList();
		HeroBackground(draw, origin, width, height);
		if (showBrand) HomeBrand::Draw(draw, { left + inner - brandWidth, origin.y + pad }, brandWidth, IsDarkMode());
		HomeAction ignored = HomeAction::None;
		DrawInline("##version-main", number, { left, origin.y + pad }, bold, TextPrimary, ignored, numberSize, numberSize + 8);
		if (!parts.suffix.empty())
		{
			const float offset = wrapSuffix ? number.height : Pixels(1 + (numberSize - suffixSize) * .78F);
			DrawInline("##version-suffix", suffix, { left + (wrapSuffix ? 0 : numberWidth), origin.y + pad + offset },
				body, palette.heroDescription, ignored, suffixSize, suffixSize + 6);
		}
		if (!date.empty()) TextAt(date.c_str(), { left, lineY + (stackBadge ? 0 : (lineHeight - dateHeight) * .5F) }, inner, caption, palette.heroDescription);
		if (!badge.empty())
		{
			const ImVec2 pos{ left + (stackBadge ? 0 : badgeOffset), lineY + (stackBadge ? dateHeight + Pixels(6) : (lineHeight - badgeHeight) * .5F) };
			const bool latest = content.status == VersionStatus::Latest;
			draw->AddRectFilled(pos, { pos.x + badgeWidth, pos.y + badgeHeight }, latest ? palette.performanceFill[1] : palette.artPenSelection, Pixels(12));
			TextAt(badge.c_str(), { pos.x + Pixels(10), pos.y + Pixels(4) }, badgeTextWidth, caption, latest ? palette.performanceAccent[1] : Accent);
		}
		for (int i = 0; i < 4; ++i)
		{
			const float columnX = left + (i % columns) * (cell + gap);
			TextAt(fields[i].label.c_str(), { columnX, fields[i].top }, cell, caption, palette.heroDescription);
			TextAt(fields[i].value.c_str(), { columnX, fields[i].top + fields[i].labelHeight }, cell, body);
		}
		draw->AddLine({ left, ruleY }, { left + inner, ruleY }, palette.artRule, Pixels(1));
		VersionAction action = VersionAction::None;
		ImGui::PushID("##version-links");
		for (int i = 0; i < count; ++i)
		{
			const auto& link = links[i];
			ImGui::PushID(i);
			ImGui::SetCursorScreenPos(link.pos);
			if (ImGui::InvisibleButton("##open", { link.width, link.height }, ImGuiButtonFlags_EnableNav)) action = link.action;
			LocateRow(link.row.id, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
			AllowContentDrag();
			const bool hovered = ImGui::IsItemHovered();
			if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
			const auto color = ImFluent::GetColorU32(hovered ? ImFluentCol_AccentTextSecondary : ImFluentCol_AccentTextPrimary);
			TextAt(link.label.c_str(), link.pos, (std::max)(1.0F, link.width - Pixels(20)), body, color);
			const float right = link.pos.x + link.width - Pixels(3), mid = link.pos.y + Pixels(10);
			const float a = Pixels(4);
			if (i == 2)
			{
				draw->AddLine({right-a,mid-a}, {right,mid}, color, Pixels(1.3F));
				draw->AddLine({right,mid}, {right-a,mid+a}, color, Pixels(1.3F));
			}
			else
			{
				draw->AddLine({right-2*a,mid+a}, {right,mid-a}, color, Pixels(1.3F));
				draw->AddLine({right-2*a,mid-a}, {right,mid-a}, color, Pixels(1.3F));
				draw->AddLine({right,mid-a}, {right,mid+a}, color, Pixels(1.3F));
			}
			ImGui::PopID();
		}
		ImGui::PopID();
		ImGui::SetCursorScreenPos({ origin.x, origin.y + height + Pixels(RowGap) });
		return action;
	}

	bool RenderVersionDownload(const char* status, const char* check, unsigned long long downloaded, unsigned long long total)
	{
		InlineRowContent progress;
		const bool known = total && downloaded <= total;
		if (known)
		{
			const double fraction = static_cast<double>(downloaded) / total;
			progress.height = [](float) { return Pixels(16); };
			progress.render = [fraction](const LayoutRect& bounds)
			{
				const auto percent = std::format("{:.1f}%", fraction * 100);
				const float textWidth = TextWidth(percent.c_str(), ImFluentTextStyle_Caption) + Pixels(1);
				const float right = bounds.right - textWidth - Pixels(10);
				const float middle = (bounds.top + bounds.bottom) * .5F, radius = Pixels(2);
				const auto bar = [&](float end, ImU32 color)
				{
					if (end > bounds.left) ImGui::GetWindowDrawList()->AddRectFilled(
						{ bounds.left, middle - radius }, { end, middle + radius }, color, radius);
				};
				bar(right, GetPalette().artRule);
				bar(bounds.left + (right - bounds.left) * static_cast<float>(fraction), Accent);
				TextAt(percent.c_str(), { bounds.right - textWidth, bounds.top }, textWidth, ImFluentTextStyle_Caption, Accent);
			};
		}
		bool clicked = false;
		// 下载进度与普通检查按钮共用搜索目标，状态变化后仍可定位。
		SettingRow(SearchRows::UpdateActions.id, status, nullptr, "\uf190", ButtonWidth(check), ControlHeight,
			[&](const LayoutRect& bounds) { clicked = Button(check, { bounds.Width(), bounds.Height() }); },
			Card, Stroke, 0, IM_COL32_WHITE, false, nullptr, true, known ? &progress : nullptr);
		return clicked;
	}

	CicdAction RenderCicdDetails(const CicdContent& content)
	{
		CicdAction action = CicdAction::None;
		if (NavigationRow("##cicd-run-link", "CI/CD", content.url.c_str(), "\uf4e4"))
			action = CicdAction::Run;
		if (NavigationRow("##cicd-repository-link", IA(I18nKey.SettingsUI.CICD.Repository).c_str(),
			content.repoUrl.c_str(), "\uf378"))
			action = CicdAction::Repository;
		PageContentStart();
		std::string details;
		details += IA(I18nKey.SettingsUI.CICD.Branch) + ": " + content.branch + "\n";
		details += IA(I18nKey.SettingsUI.CICD.Submitter) + ": " + content.submitter + "\n";
		details += IA(I18nKey.SettingsUI.CICD.BuildTime) + ": " + content.buildTime + "\n\n";
		details += IA(I18nKey.SettingsUI.CICD.BuildSystem) + ": " + content.buildOS + "\n";
		details += IA(I18nKey.SettingsUI.CICD.BuildSystemVersion) + ": " + content.buildOSVersion + "\n";
		details += IA(I18nKey.SettingsUI.CICD.RunnerImageSystem) + ": " + content.buildRunnerImageOS + "\n";
		details += IA(I18nKey.SettingsUI.CICD.RunnerImageVersion) + ": " + content.buildRunnerImageVersion + "\n\n";
		details += IA(I18nKey.SettingsUI.CICD.MSBuildVersion) + "\n" + content.msBuildVersion;
		const float width = ImGui::GetContentRegionAvail().x;
		const float padding = Pixels(ImFluent::GetStyle().CardPadding);
		const float textHeight = TextHeight(details.c_str(), (std::max)(1.0F, width - padding * 2.0F));
		const float height = std::ceil(textHeight + padding * 2.0F);
		// 当前帧按真实完整元数据定高，长工具链输出交给外层页面滚动，不截成内层小视口。
		ImGui::SetNextWindowSizeConstraints({ 0.0F, height }, { FLT_MAX, height });
		ImGui::SetNextWindowContentSize({ 0.0F, textHeight });
		if (BeginCard("##cicd-details", { width, height })) Text(details.c_str());
		EndCard();
		return action;
	}

	namespace
	{
		// 示例只向设置页的绘制列表提交矢量轮廓，不创建画布或命中区域。
		struct GuidePen
		{
			ImDrawList* draw;
			ImVec2 center;
			float scale, weight;

			ImVec2 At(float x, float y) const { return { center.x + x * scale, center.y + y * scale }; }
			void Path(ImU32 color, std::initializer_list<ImVec2> points, bool closed = false) const
			{
				for (auto p : points) draw->PathLineTo(At(p.x, p.y));
				draw->PathStroke(color, closed ? ImDrawFlags_Closed : ImDrawFlags_None, weight);
			}
			void Arc(ImU32 color, float radius, float from, float to) const
			{
				draw->PathArcTo(center, scale * radius, from, to, 36);
				draw->PathStroke(color, ImDrawFlags_None, weight);
			}
		};

		void DrawLineExample(const GuidePen& pen, int kind)
		{
			pen.Path(TextSecondary, { {-6,0}, {6,0} });
			pen.Path(TextSecondary, { {1,-5}, {6,0}, {1,5} });
			if (kind == 1)
			{
				// 手绘和纠正后的虚线都显示识别所需的最少三段。
				for (int i = 0; i < 3; ++i)
				{
					const float x = 21.0F * i, y = 8.0F - 6.0F * i;
					pen.Path(TextPrimary, { {x-77,y}, {x-70,y-(i == 1 ? 1.0F : 3.0F)}, {x-63,y-4} });
					pen.Path(Accent, { {x+21,y}, {x+35,y-4} });
				}
				return;
			}
			pen.Path(TextPrimary, { {-77,8}, {-64,3}, {-53,2}, {-40,-3}, {-32,-3}, {-21,-8} });
			pen.Path(Accent, { {21,8}, {77,-8} });
			if (kind == 2)
			{
				pen.Path(TextPrimary, { {-36,-12}, {-21,-8}, {-31,4} });
				pen.Path(Accent, { {62,-12}, {77,-8}, {66,4} });
			}
		}

		void DrawShapeStep(const GuidePen& pen, int scene, int step)
		{
			const auto fresh = GetPalette().artGreen;
			if (scene == 0)
			{
				pen.Path(step == 2 ? Accent : TextPrimary, { {-44,27}, {-44,-27}, {44,-27}, {44,27} }, step == 2);
				if (step == 1) pen.Path(fresh, { {-44,27}, {-24,25}, {0,27}, {21,29}, {44,27} });
			}
			else if (scene == 1)
			{
				// 半条上边与对角先分开，最后补齐轮廓，展示无固定笔顺的拼接。
				if (step == 3)
				{
					pen.Path(Accent, { {-44,27}, {-44,-27}, {44,-27}, {44,27} }, true);
					return;
				}
				pen.Path(TextPrimary, { {-44,-27}, {-23,-28}, {0,-26} });
				if (step >= 1) pen.Path(step == 1 ? fresh : TextPrimary, { {43,0}, {44,26}, {0,27} });
				if (step == 2)
				{
					pen.Path(fresh, { {0,-26}, {43,-28}, {43,0} });
					pen.Path(fresh, { {-44,-27}, {-43,27}, {0,27} });
				}
			}
			else if (step == 3)
				pen.draw->AddCircle(pen.center, pen.scale * 29, Accent, 40, pen.weight);
			else
			{
				// 整段圆弧重复描画。稍微错开半径，避免后画的一笔完全遮住原稿。
				pen.Arc(TextPrimary, 31, 2.6F, 6.7F);
				if (step >= 1) pen.Arc(step == 1 ? fresh : TextPrimary, 27, 2.9F, 7.8F);
				if (step == 2) pen.Arc(fresh, 29, -0.4F, 4.3F);
			}
		}

		void DrawHoldStep(const GuidePen& pen, int step)
		{
			const auto end = pen.At(30, -7);
			if (step == 0) pen.Path(TextPrimary, { {-42,12}, {-23,7}, {-9,6}, {13,-3}, {30,-7} });
			if (step == 1)
			{
				pen.Path(Accent, { {-42,12}, {30,-7} });
				GuidePen{ pen.draw, end, pen.scale, pen.weight }.Arc(Accent, 11, -1.57F, 3.6F);
			}
			if (step == 2)
			{
				for (int i = 0; i < 6; ++i)
				{
					const float x = -42.0F + 12 * i, y = 12.0F - 3.2F * i;
					pen.Path(TextSecondary, { {x,y}, {x+6,y-1.6F} });
				}
				pen.Path(TextSecondary, { {35,-12}, {43,-8}, {46,2}, {40,-1} });
				pen.Path(TextSecondary, { {46,2}, {50,-4} });
				pen.Path(Accent, { {-42,12}, {46,11} });
			}
			pen.draw->AddCircleFilled(step == 2 ? pen.At(46,11) : end, pen.weight * 1.45F, Accent);
		}

		void DrawGalleryShape(const GuidePen& pen, int index)
		{
			switch (index)
			{
			case 0: pen.draw->AddCircle(pen.center, 14 * pen.scale, Accent, 32, pen.weight); break;
			case 1:
				pen.draw->AddEllipse(pen.center, { 21 * pen.scale, 13 * pen.scale }, Accent, 0, 36, pen.weight);
				break;
			case 2: pen.Path(Accent, { {-19,13}, {0,-13}, {19,13} }, true); break;
			case 3: pen.Path(Accent, { {-18,-13}, {-18,13}, {18,13} }, true); break;
			case 4: pen.Path(Accent, { {-14,-14}, {14,-14}, {14,14}, {-14,14} }, true); break;
			case 5: pen.Path(Accent, { {-21,-12}, {21,-12}, {21,12}, {-21,12} }, true); break;
			case 6: pen.Path(Accent, { {-22,0}, {0,-14}, {22,0}, {0,14} }, true); break;
			case 7: pen.Path(Accent, { {-11,-12}, {22,-12}, {11,12}, {-22,12} }, true); break;
			case 8: pen.Path(Accent, { {-11,-12}, {11,-12}, {22,12}, {-22,12} }, true); break;
			case 9: pen.Path(Accent, { {-20,11}, {-12,-14}, {20,-6}, {13,14} }, true); break;
			case 10: pen.Path(Accent, { {0,-16}, {15.22F,-4.94F}, {9.4F,12.94F}, {-9.4F,12.94F}, {-15.22F,-4.94F} }, true); break;
			case 11: pen.draw->AddNgon(pen.center, 16 * pen.scale, Accent, 6, pen.weight); break;
			}
		}

		enum class GuideKind { Lines, Shapes, Hold };

		// 测高与绘制共用排版，内联区展开时仍按完整宽度换行。三页取各项最大高度，避免翻页时推移图集。
		float DrawingGuide(GuideKind kind, float width, const LayoutRect* bounds, SmartDrawingDemo& demo, float delta)
		{
			const auto& k = I18nKey.SettingsUI.Draw.SmartDrawing;
			const auto& g = I18nKey.UI.Bar.GeometryAttributes;
			const auto& palette = GetPalette();
			auto* draw = bounds ? ImGui::GetWindowDrawList() : nullptr;
			const float x = bounds ? bounds->left : 0, top = bounds ? bounds->top : 0;
			const float gap = Pixels(8), padding = Pixels(12);
			const bool shapes = kind == GuideKind::Shapes, lines = kind == GuideKind::Lines;
			const bool stacked = lines && width < Pixels(540);
			const float iconHeight = Pixels(shapes ? 64.0F : 44.0F);
			constexpr auto caption = ImFluentTextStyle_Caption;
			constexpr auto heading = ImFluentTextStyle_BodyStrong;
			struct Scene
			{
				const char* title;
				const char* hint;
				std::array<const char*, 4> labels;
				int Count() const { return labels[3] ? 4 : 3; }
			};
			const Scene examples[] = {
				{ k.AgainTitle, k.AgainHint, { k.ThreeSides, k.FourthSide, k.RectangleResult } },
				{ k.OrderTitle, k.OrderHint, { k.HalfSide, k.CornerStep, k.CloseOutline, k.RectangleResult } },
				{ k.OverlapTitle, k.OverlapHint, { k.FirstArc, k.TraceArc, k.CloseOutline, k.CircleResult } }
			};
			const Scene line{ nullptr, k.LineHint, { g.StraightLineLabel, g.DashedLabel, g.ArrowLabel } };
			const Scene hold{ nullptr, k.HoldHint, { k.KeepDown, k.OneSecond, k.AdjustEnd } };
			const char* tips[] = { k.StraightTip, k.DashTip, k.ArrowTip };
			const auto labelWidth = [&](int count) {
				return (std::max)(1.0F, (stacked ? width * .52F : width / count) - gap * 2);
			};
			float titleHeight = 0, hintHeight = 0, labelHeight = 0, tipHeight = 0;
			for (int page = 0; page < (shapes ? 3 : 1); ++page)
			{
				const auto& item = shapes ? examples[page] : lines ? line : hold;
				if (item.title) titleHeight = (std::max)(titleHeight, TextHeight(IA(item.title).c_str(), width, heading) + Pixels(4));
				hintHeight = (std::max)(hintHeight, TextHeight(IA(item.hint).c_str(), width));
				const float available = labelWidth(item.Count());
				for (int i = 0; i < item.Count(); ++i)
				{
					labelHeight = (std::max)(labelHeight, TextHeight(IA(item.labels[i]).c_str(), available, caption));
					if (lines) tipHeight = (std::max)(tipHeight, TextHeight(IA(tips[i]).c_str(), available, caption));
				}
			}
			const float board = top + titleHeight + hintHeight + padding;
			const float row = stacked ? (std::max)(iconHeight, labelHeight + tipHeight) + gap * 2
				: iconHeight + labelHeight + tipHeight + padding * 2;
			const float bottom = board + (stacked ? 3 : 1) * row;
			const auto centerText = [&](const char* key, float mid, float y, float available, ImU32 color) {
				const auto text = IA(key);
				const float extent = (std::min)(available, TextWidth(text.c_str(), caption) + Pixels(1));
				TextAt(text.c_str(), { mid - extent * .5F, y }, extent, caption, color);
			};
			if (draw && ImGui::IsRectVisible({ x, top }, { x + width, bottom }))
			{
				// 只累计示例可见期间的真实帧时间。禁用动效时仍按八秒换页，圆点只作指示。
				if (shapes && ImGui::IsRectVisible({ x, board }, { x + width, bottom }))
				{
					demo.elapsed += delta;
					if (demo.elapsed >= 8.0F)
					{
						demo.elapsed = std::fmod(demo.elapsed, 8.0F);
						demo.scene = (demo.scene + 1) % 3;
					}
				}
				const auto& scene = shapes ? examples[demo.scene] : lines ? line : hold;
				if (scene.title) TextAt(IA(scene.title).c_str(), { x, top }, width, heading);
				TextAt(IA(scene.hint).c_str(), { x, top + titleHeight }, width, ImFluentTextStyle_Body, shapes ? TextSecondary : TextPrimary);
				draw->AddRectFilled({ x, board }, { x + width, bottom }, palette.featureTint[0], Pixels(6));
				const float pitch = Pixels(12);
				for (float dy = board + pitch * .5F; dy < bottom - Pixels(3); dy += pitch)
					for (float dx = x + pitch * .5F; dx < x + width - Pixels(3); dx += pitch)
						draw->AddCircleFilled({ dx, dy }, Pixels(.7F), palette.artCool, 4);
				const float col = stacked ? width : width / scene.Count();
				const float available = labelWidth(scene.Count());
				for (int i = 0; i < scene.Count(); ++i)
				{
					const float left = x + (stacked ? 0 : col * i);
					const float y = board + (stacked ? row * i : 0);
					const float mid = left + col * (stacked ? .24F : .5F);
					const float cy = y + (stacked ? row * .5F : padding + iconHeight * .5F);
					const float space = (std::max)(1.0F, col * (stacked ? .48F : 1.0F) - gap * 2);
					GuidePen pen{ draw, { mid, cy }, (std::min)(space / (lines ? 172 : 112), iconHeight / (shapes ? 74 : 48)), Pixels(2) };
					if (i > 0 && lines)
					{
						if (stacked) draw->AddLine({ x + gap, y }, { x + width - gap, y }, Stroke);
						else draw->AddLine({ left, y + gap }, { left, bottom - gap }, Stroke);
					}
					else if (i > 0)
					{
						GuidePen{ draw, { left, cy }, Pixels(1), Pixels(1.3F) }.Path(TextSecondary, { {-2,-4}, {2,0}, {-2,4} });
					}
					if (lines) DrawLineExample(pen, i);
					else if (shapes) DrawShapeStep(pen, demo.scene, i);
					else DrawHoldStep(pen, i);
					const float tx = stacked ? x + width * .74F : mid;
					const float ty = stacked ? y + (row - labelHeight - tipHeight) * .5F : y + padding + iconHeight;
					centerText(scene.labels[i], tx, ty, available, TextPrimary);
					if (lines) centerText(tips[i], tx, ty + labelHeight, available, TextSecondary);
				}
			}
			if (!shapes) return bottom - top;

			const float rule = bottom + Pixels(30);
			const auto title = IA(k.Gallery);
			if (draw)
			{
				for (int i = 0; i < 3; ++i)
					draw->AddCircleFilled({ x + width * .5F + (i - 1) * Pixels(13), bottom + Pixels(15) },
						Pixels(3), i == demo.scene ? Accent : palette.artRule);
				draw->AddLine({ x, rule }, { x + width, rule }, Stroke);
				TextAt(title.c_str(), { x, rule + padding }, width, heading);
			}
			const char* gallery[] = { g.CircleLabel, g.EllipseLabel, g.TriangleLabel, k.RightTriangle,
				I18nKey.SettingsUI.Draw.Cursor.Eraser.Square, g.RectangleLabel, g.RhombusLabel, g.ParallelogramLabel,
				g.TrapezoidLabel, k.ConvexQuad, k.Pentagon, k.Hexagon };
			float cell = Pixels(88);
			for (auto key : gallery) cell = (std::max)(cell, TextWidth(IA(key).c_str(), caption) + gap);
			// 优先均分十二个图形，长译文允许在两列中继续折行。
			const int cols = width >= 6 * cell ? 6 : width >= 4 * cell ? 4 : width >= 3 * cell ? 3 : 2;
			const float col = width / cols, available = (std::max)(1.0F, col - gap);
			float y = rule + padding + TextHeight(title.c_str(), width, heading);
			for (int group = 0; group < 12; group += cols)
			{
				float height = 0;
				for (int j = 0; j < cols; ++j)
				{
					const auto key = gallery[group + j];
					height = (std::max)(height, TextHeight(IA(key).c_str(), available, caption));
					if (!draw) continue;
					const float mid = x + col * (j + .5F);
					DrawGalleryShape({ draw, { mid, y + Pixels(28) }, (std::min)(Pixels(.9F), available / 50), Pixels(1.8F) }, group + j);
					centerText(key, mid, y + Pixels(48), available, TextSecondary);
				}
				y += Pixels(48) + height;
			}
			return y - top;
		}
	}

	SmartDrawingEvents RenderSmartDrawing(SmartDrawingDraft& draft, SmartDrawingDemo& demo, float delta)
	{
		SmartDrawingEvents changes{};
		const auto& keys = I18nKey.SettingsUI.Draw.General;
		changes.back = IconButton("##smart-drawing-back", "\uf15b");
		PageHeader(IA(I18nKey.SettingsUI.Draw.SmartDrawing.Name).c_str());
		PageContentStart();
		const auto toggle = [&](const SearchRows::Row& row, const char* icon, bool& enabled, GuideKind kind) {
			InlineRowContent guide;
			guide.visibilityId = "##drawing-guide";
			guide.visible = enabled;
			guide.height = [&](float width) { return DrawingGuide(kind, width, nullptr, demo, 0); };
			guide.render = [&](const LayoutRect& area) {
				DrawingGuide(kind, area.Width(), &area, demo, enabled ? delta : 0);
			};
			return ToggleRow(row.id, row.Title().c_str(), row.Description().c_str(), icon, enabled, nullptr, &guide);
		};
		changes.line = toggle(SearchRows::DrawLineStraightening, "\ue8d7", draft.line, GuideKind::Lines);
		changes.shape = toggle(SearchRows::DrawShapeCorrection, "\ue91b", draft.shape, GuideKind::Shapes);
		changes.dwell = toggle(SearchRows::DrawDwellCorrection, "\ue823", draft.dwell, GuideKind::Hold);
		const auto& priority = keys.RecognitionPriority;
		const auto& row = SearchRows::DrawRecognitionPriority;
		changes.priority = ComboRow(row.id, row.Title().c_str(), row.Description().c_str(),
			"\ue9e0", draft.priority, { IA(priority.Low) + IA(I18nKey.SettingsUI.Design.RecommendedSuffix), IA(priority.Standard) });
		return changes;
	}

	DrawingSubpage RenderDrawingEraserEntries(DrawingSubpage current)
	{
		if (NavigationRow(SearchRows::SpeedEraserEntry.id, SearchRows::SpeedEraserEntry.Title().c_str(),
			SearchRows::SpeedEraserEntry.Description().c_str(), "\ueb15"))
			current = DrawingSubpage::SpeedEraser;
		if (NavigationRow(SearchRows::PalmEraserEntry.id, SearchRows::PalmEraserEntry.Title().c_str(),
			SearchRows::PalmEraserEntry.Description().c_str(), "\uec8d"))
			current = DrawingSubpage::PalmEraser;
		if (NavigationRow(SearchRows::EraserShapeEntry.id, SearchRows::EraserShapeEntry.Title().c_str(),
			SearchRows::EraserShapeEntry.Description().c_str(), "\ue5e4"))
			current = DrawingSubpage::EraserShape;
		return current;
	}

	namespace
	{
		// 与 Draw3 实际光标共用尺寸/描边常量；预览是近似，不替代真实绘制验收。
		std::array<ImVec2, 5> InsetCursorPreviewPolygon(const ImVec2 points[5], float distance)
		{
			const auto cross = [](ImVec2 left, ImVec2 right) { return left.x * right.y - left.y * right.x; };
			float area = 0.0F;
			for (int index = 0; index < 5; ++index) area += cross(points[index], points[(index + 1) % 5]);
			const float direction = area >= 0.0F ? 1.0F : -1.0F;
			std::array<ImVec2, 5> result{};
			for (int index = 0; index < 5; ++index)
			{
				const ImVec2 previous = points[(index + 4) % 5], current = points[index], next = points[(index + 1) % 5];
				const ImVec2 edges[2]{ { current.x - previous.x, current.y - previous.y },
					{ next.x - current.x, next.y - current.y } };
				ImVec2 normals[2]{};
				for (int edge = 0; edge < 2; ++edge)
				{
					const float length = (std::max)(0.0001F, std::sqrt(edges[edge].x * edges[edge].x + edges[edge].y * edges[edge].y));
					normals[edge] = { -edges[edge].y / length * direction, edges[edge].x / length * direction };
				}
				const ImVec2 origin{ previous.x + normals[0].x * distance, previous.y + normals[0].y * distance };
				const ImVec2 other{ current.x + normals[1].x * distance, current.y + normals[1].y * distance };
				const float denominator = cross(edges[0], edges[1]);
				if (std::abs(denominator) < 0.0001F)
					result[index] = { current.x + (normals[0].x + normals[1].x) * 0.5F * distance,
						current.y + (normals[0].y + normals[1].y) * 0.5F * distance };
				else
				{
					const float t = cross({ other.x - origin.x, other.y - origin.y }, edges[1]) / denominator;
					result[index] = { origin.x + edges[0].x * t, origin.y + edges[0].y * t };
				}
			}
			return result;
		}

		void DrawCursorPreview(const LayoutRect& rect, Inkeys::Drawing::Draw3::CursorStyle style, float opacity)
		{
			namespace Cursor = Inkeys::Drawing::Draw3;
			ImDrawList* draw = ImGui::GetWindowDrawList();
			const ImVec2 min(rect.left, rect.top), max(rect.right, rect.bottom);
			const float corner = Pixels(4.0F);
			const bool dark = IsDarkMode();
			draw->AddRectFilled(min, max, dark ? IM_COL32(52, 54, 60, 255) : Card, corner);
			draw->AddRect(min, max, dark ? IM_COL32(255, 255, 255, 36) : Stroke, corner);
			const ImVec2 center((min.x + max.x) * 0.5F, (min.y + max.y) * 0.5F);
			const int opacityByte = static_cast<int>(std::round(std::clamp(opacity, 0.25F, 1.0F) * 255.0F));
			const ImU32 ink = IM_COL32(255, 15, 0, opacityByte);
			const bool highlight = Cursor::IsHighlightedCursorStyle(style);
			const float unit = Pixels(1.0F);
			const float edgeWidth = style == Cursor::CursorStyle::HighlightDot
				? Cursor::CursorHighlightDotEdgeWidthPx(10.0F * unit, unit)
				: (std::max)(1.0F, (highlight ? Cursor::kCursorHighlightEdgeDip : Cursor::kCursorPlainEdgeDip) * unit);
			const ImU32 edge = highlight ? IM_COL32(245, 245, 245, 255) : IM_COL32(184, 184, 184, opacityByte);
			switch (style)
			{
			case Cursor::CursorStyle::Arrow:
			{
				// 与 GPU 共用 12x19 归一化参考轮廓，按校准后的 DIP 尺寸显示。
				const ImVec2 origin(center.x - Cursor::kCursorArrowWidthDip * 0.5F * unit,
					center.y - Cursor::kCursorArrowHeightDip * 0.5F * unit);
				constexpr float arrow[7][2]{ {0.0F, 0.0F}, {0.0F, 16.5F}, {3.8F, 12.8F}, {6.6F, 19.0F},
					{9.1F, 17.9F}, {6.4F, 11.9F}, {11.4F, 11.9F} };
				ImVec2 points[7];
				for (int index = 0; index < 7; ++index)
					points[index] = { origin.x + arrow[index][0] / 12.0F * Cursor::kCursorArrowWidthDip * unit,
						origin.y + arrow[index][1] / 19.0F * Cursor::kCursorArrowHeightDip * unit };
				const ImU32 white = IM_COL32(255, 255, 255, 255);
				const ImVec2 head1[3]{ points[0], points[1], points[2] };
				const ImVec2 head2[3]{ points[0], points[2], points[5] };
				const ImVec2 head3[3]{ points[0], points[5], points[6] };
				const ImVec2 tail[4]{ points[2], points[3], points[4], points[5] };
				draw->AddConvexPolyFilled(head1, 3, white);
				draw->AddConvexPolyFilled(head2, 3, white);
				draw->AddConvexPolyFilled(head3, 3, white);
				draw->AddConvexPolyFilled(tail, 4, white);
				draw->AddPolyline(points, 7, IM_COL32(0, 0, 0, 255), ImDrawFlags_Closed, Cursor::CursorArrowOutlineWidthPx(unit));
				break;
			}
			case Cursor::CursorStyle::None:
			{
				const float radius = 7.0F * unit;
				const ImU32 dim = IM_COL32(200, 200, 200, 120);
				draw->AddCircle(center, radius, dim, 0, (std::max)(1.0F, unit));
				draw->AddLine({ center.x - radius * 0.7F, center.y + radius * 0.7F },
					{ center.x + radius * 0.7F, center.y - radius * 0.7F }, dim, (std::max)(1.0F, unit));
				break;
			}
			case Cursor::CursorStyle::Dot:
			case Cursor::CursorStyle::HighlightDot:
			{
				// 小圆点沿用实际光标的圆形预览（随笔宽，这里取常见笔宽）。
				const float radius = 5.0F * unit;
				if (highlight)
				{
					draw->AddCircleFilled(center, radius, IM_COL32(0, 0, 0, 255));
					draw->AddCircleFilled(center, radius - Cursor::kCursorHighlightOuterEdgePx, edge);
					draw->AddCircleFilled(center, radius - Cursor::kCursorHighlightOuterEdgePx - edgeWidth, ink);
				}
				else
				{
					draw->AddCircleFilled(center, radius, ink);
					draw->AddCircle(center, radius, edge, 0, edgeWidth);
				}
				break;
			}
			case Cursor::CursorStyle::Pen:
			case Cursor::CursorStyle::HighlightPen:
			{
				// 左上尖端为热点，笔身向右下；热点放在预览块左上区域以完整容纳 24 DIP 笔形。
				const ImVec2 tip(center.x - 12.0F * unit, center.y - 12.0F * unit);
				constexpr float axis = 0.70710678F;
				const auto at = [&](float along, float across)
				{
					return ImVec2(tip.x + (along * axis + across * axis) * unit, tip.y + (along * axis - across * axis) * unit);
				};
				const ImVec2 points[5]{ at(0, 0), at(6, 3.4F), at(30, 3.4F), at(30, -3.4F), at(6, -3.4F) };
				if (highlight)
				{
					const auto light = InsetCursorPreviewPolygon(points, Cursor::kCursorHighlightOuterEdgePx);
					const auto fill = InsetCursorPreviewPolygon(points, Cursor::kCursorHighlightOuterEdgePx + edgeWidth);
					draw->AddConvexPolyFilled(points, 5, IM_COL32(0, 0, 0, 255));
					draw->AddConvexPolyFilled(light.data(), 5, edge);
					draw->AddConvexPolyFilled(fill.data(), 5, ink);
				}
				else
				{
					draw->AddConvexPolyFilled(points, 5, ink);
					draw->AddPolyline(points, 5, edge, ImDrawFlags_Closed, edgeWidth);
				}
				break;
			}
			}
		}
	}

	CursorPageEvents RenderCursorPage(CursorPageDraft& draft)
	{
		namespace Cursor = Inkeys::Drawing::Draw3;
		using Cursor::CursorDevice;
		using Cursor::CursorStyle;
		CursorPageEvents events;
		const auto& cursor = I18nKey.SettingsUI.Draw.Cursor;
		events.back = IconButton("##cursor-back", "\uf15b");
		PageHeader(IA(cursor.N).c_str());
		PageContentStart();

		const std::string styleNames[6]{ IA(cursor.Style.None), IA(cursor.Style.Arrow), IA(cursor.Style.Pen),
			IA(cursor.Style.HighlightPen), IA(cursor.Style.Dot), IA(cursor.Style.HighlightDot) };
		// 下拉项顺序即枚举顺序；触摸从“无光标”开始，其余设备从“鼠标”开始。
		const auto itemsFor = [&](CursorDevice device)
		{
			std::vector<std::string> items;
			for (int value = device == CursorDevice::Touch ? 0 : 1; value <= 5; ++value) items.push_back(styleNames[value]);
			return items;
		};
		const auto opacityIndex = [](CursorStyle style)
		{
			return style == CursorStyle::HighlightPen ? 1 : style == CursorStyle::Dot ? 2
				: style == CursorStyle::HighlightDot ? 3 : 0;
		};
		const auto row = [&](const SearchRows::Row& setting, const char* glyph,
			CursorDevice device, int& index)
		{
			index = std::clamp(index, 0, Cursor::CursorStyleItemCount(device) - 1);
			return ComboPreviewRow(setting.id, setting.Title().c_str(), setting.Description().c_str(), glyph, index, itemsFor(device),
				[&](const LayoutRect& area) {
					const auto style = Cursor::CursorStyleFromItemIndex(device, index);
					DrawCursorPreview(area, style, draft.opacity[opacityIndex(style)]);
				});
		};

		SectionHeader(IA(cursor.Devices).c_str());
		events.mouse = row(SearchRows::CursorMouse, "\ue443", CursorDevice::Mouse, draft.mouse);
		events.touch = row(SearchRows::CursorTouch, "\uec8d", CursorDevice::Touch, draft.touch);
		events.screenPen = row(SearchRows::CursorScreenPen, "\ue8d7", CursorDevice::ScreenPen, draft.screenPen);
		events.tablet = row(SearchRows::CursorTablet, "\uf3dd", CursorDevice::Tablet, draft.tablet);

		// 橡皮光标为独立分类，位于“按设备设置”与“数位板识别”之间；形状、纹样与明暗在橡皮形状专页设置。
		SectionHeader(IA(cursor.Eraser.N).c_str());
		events.eraserShapeEntry = NavigationRow(SearchRows::CursorShapeEntry.id, SearchRows::CursorShapeEntry.Title().c_str(),
			SearchRows::CursorShapeEntry.Description().c_str(), "\ue5e4");

		SectionHeader(IA(cursor.PenDevices).c_str());
		ImFluent::BeginDisabled(!draft.injectedAvailable);
		events.injectedMouse = ToggleRow(SearchRows::CursorInjectedMouse.id, SearchRows::CursorInjectedMouse.Title().c_str(),
			SearchRows::CursorInjectedMouse.Description().c_str(), "\uf4a3", draft.injectedMouse,
			draft.injectedAvailable ? nullptr : IA(cursor.InjectedMouse.Unavailable).c_str());
		ImFluent::EndDisabled();

		SectionHeader(IA(cursor.OpacitySection).c_str());
		const float opacityActionWidth = (ImGui::GetContentRegionAvail().x >= Pixels(740.0F) ? 240.0F : 196.0F)
			+ SliderResetExtraWidthDip;
		const std::string resetLabel = IA(I18nKey.SettingsUI.Regular.Appearance.ResetDefault);
		constexpr std::array opacityRows{ SearchRows::CursorPenOpacity, SearchRows::CursorHighlightPenFillOpacity,
			SearchRows::CursorDotOpacity, SearchRows::CursorHighlightDotFillOpacity };
		constexpr CursorStyle opacityStyles[4]{ CursorStyle::Pen, CursorStyle::HighlightPen,
			CursorStyle::Dot, CursorStyle::HighlightDot };
		for (int index = 0; index < 4; ++index)
		{
			SettingRow(opacityRows[index].id, opacityRows[index].Title().c_str(), nullptr, index < 2 ? "\uf3dd" : "\uec8d",
				opacityActionWidth, ControlHeight, [&](const LayoutRect& bounds) {
					events.opacityChanged[index] = SliderResetAction(bounds, draft.opacity[index], 0.25F, 1.0F,
						events.opacityActive[index], events.opacityReset[index], resetLabel.c_str());
				});
			if (events.opacityChanged[index])
				draft.opacity[index] = std::round(draft.opacity[index] * 100.0F) / 100.0F;
			if (events.opacityReset[index])
			{
				const float value = Cursor::DefaultCursorOpacityPercent(opacityStyles[index]) / 100.0F;
				events.opacityChanged[index] |= draft.opacity[index] != value;
				draft.opacity[index] = value;
			}
		}
		SectionHeader(IA(cursor.FineControl).c_str());
		const auto& hide = cursor.DotHideOnContact;
		draft.dotHideOnContact = static_cast<int>(Cursor::RestoreDotCursorHideMode(draft.dotHideOnContact));
		events.dotHideOnContact = ComboRow(SearchRows::CursorDotHide.id, SearchRows::CursorDotHide.Title().c_str(),
			SearchRows::CursorDotHide.Description().c_str(), "\ue5f2",
			draft.dotHideOnContact, { IA(hide.Off), IA(hide.ScreenPen), IA(hide.Tablet), IA(hide.Both) });
		return events;
	}

	EraserShapeEvents RenderEraserShapePage(EraserShapeDraft& draft, const EraserCursorPreviewPresenter& preview)
	{
		namespace Cursor = Inkeys::Drawing::Draw3;
		EraserShapeEvents events;
		events.back = IconButton("##eraser-shape-back", "\uf15b");
		PageHeader(IA(I18nKey.SettingsUI.Draw.Eraser.ShapeEntry.N).c_str());
		PageContentStart();
		{
			const auto& eraser = I18nKey.SettingsUI.Draw.Cursor.Eraser;
			draft.eraserShape = draft.eraserShape >= 0 && draft.eraserShape <= 2 ? draft.eraserShape : 0;
			draft.eraserPattern = draft.eraserPattern >= 0 && draft.eraserPattern <= 2 ? draft.eraserPattern : 0;
			draft.eraserTheme = draft.eraserTheme == 1 ? 1 : 0;
			std::vector<PreviewSelectorGroup> groups(2);
			groups[0].selectedIndex = &draft.eraserShape; groups[0].changed = &events.eraserShape;
			groups[1].selectedIndex = &draft.eraserPattern; groups[1].changed = &events.eraserPattern;
			groups[1].separatorBefore = true;
			const char* shapeLabels[]{ eraser.Circle, eraser.Rectangle, eraser.Square };
			const char* patternLabels[]{ eraser.Grips, eraser.Inkeys, eraser.Sparkle };
			for (int index = 0; index < 3; ++index)
			{
				groups[0].items.push_back({ IA(shapeLabels[index]), [&, index](const LayoutRect& area) {
					if (preview) preview(area, { static_cast<Cursor::EraserShape>(index),
						static_cast<Cursor::EraserCursorPattern>(draft.eraserPattern), static_cast<Cursor::EraserCursorTheme>(draft.eraserTheme) }); } });
				groups[1].items.push_back({ IA(patternLabels[index]), [&, index](const LayoutRect& area) {
					if (preview) preview(area, { static_cast<Cursor::EraserShape>(draft.eraserShape),
						static_cast<Cursor::EraserCursorPattern>(index), static_cast<Cursor::EraserCursorTheme>(draft.eraserTheme) }); } });
			}
			const auto inlineContent = InlinePreviewSelector("##eraser-cursor-options", std::move(groups));
			const std::vector<std::string> themes{ IA(eraser.Light), IA(eraser.Dark) };
			const float comboWidth = (std::max)(160.0F, (std::max)(ControlTextWidth(themes[0].c_str()),
				ControlTextWidth(themes[1].c_str())) / Pixels(1) + 48.0F);
			SettingRow(SearchRows::EraserCursor.id, SearchRows::EraserCursor.Title().c_str(),
				SearchRows::EraserCursor.Description().c_str(), nullptr,
				comboWidth, ControlHeight, [&](const LayoutRect&) {
					events.eraserTheme = ComboBox("##select", &draft.eraserTheme, themes);
				}, Card, Stroke, 0, IM_COL32_WHITE, false, nullptr, true, &inlineContent);
		}
		return events;
	}

	PalmEraserEvents RenderPalmEraser(PalmEraserDraft& draft, const EraserCursorPreviewPresenter& preview)
	{
		draft.testRegion = {};
		draft.testDrawList = nullptr;
		PalmEraserEvents events;
		const auto& palm = I18nKey.SettingsUI.Draw.Eraser.PalmEraser;
		events.back = IconButton("##palm-eraser-back", "\uf15b");
		PageHeader(IA(palm.N).c_str());
		PageContentStart();
		const float width = ImGui::GetContentRegionAvail().x;
		const float padding = Pixels(ImFluent::GetStyle().CardPadding);
		const float innerWidth = (std::max)(1.0F, width - padding * 2.0F);
		if (ConditionalBlock block{"##palm-size-visibility", draft.physicalSizeWarning}; block)
		{
			Notice("##palm-eraser-size-warning", IA(palm.SizeWarningTitle).c_str(),
				IA(palm.SizeWarningDescription).c_str(), ImFluentInfoSeverity_Warning);
		}
		SectionHeader(IA(I18nKey.SettingsUI.Draw.Eraser.SpeedEraser.BasicSettings).c_str());
		events.enabledChanged = ToggleRow(SearchRows::PalmEnabled.id, SearchRows::PalmEnabled.Title().c_str(),
			nullptr, "\uec8d", draft.enabled);
		constexpr std::array<int, 4> windows{ 100, 150, 250, 500 };
		const auto found = std::find(windows.begin(), windows.end(), draft.recognitionWindowMs);
		int windowIndex = found == windows.end() ? 1 : static_cast<int>(found - windows.begin());
		events.recognitionWindowChanged = ComboRow(SearchRows::PalmWindow.id, SearchRows::PalmWindow.Title().c_str(),
			SearchRows::PalmWindow.Description().c_str(), "\uf2dd", windowIndex,
			{ "100ms", "150ms" + IA(I18nKey.SettingsUI.Design.RecommendedSuffix), "250ms", "500ms" });
		if (events.recognitionWindowChanged) draft.recognitionWindowMs = windows[windowIndex];

		const std::array<const char*, 4> ratios{ "1:1", "4:3", "2:1", "1:2" };
		constexpr std::array<double, 4> aspects{ 1, 4.0 / 3.0, 2, .5 };
		// 比例只属于当前页面；切换比例不改变手掌阈值或触发配置保存。
		auto* pageStorage = ImGui::GetStateStorage();
		const auto ratioStateId = ImGui::GetID("##palm-eraser-preview-ratio-state");
		int ratioIndex = std::clamp(pageStorage->GetInt(ratioStateId, 0), 0, 3);
		const double noteArea = draft.referenceAreaPixels * draft.thresholdPercent / 100.0;
		std::string thresholdNote;
		if (std::isfinite(noteArea) && noteArea > 0)
		{
			const double widthPx = std::sqrt(noteArea * aspects[ratioIndex]), heightPx = std::sqrt(noteArea / aspects[ratioIndex]);
			const double areaCm2 = draft.referenceAreaCm2 * draft.thresholdPercent / 100.0;
			if (!draft.previewEstimated && std::isfinite(areaCm2) && areaCm2 > 0)
			{
				const double widthCm = std::sqrt(areaCm2 * aspects[ratioIndex]), heightCm = std::sqrt(areaCm2 / aspects[ratioIndex]);
				thresholdNote = std::vformat(IA(palm.ThresholdSizePhysical), std::make_format_args(widthCm, heightCm, widthPx, heightPx));
			}
			else thresholdNote = std::vformat(IA(palm.ThresholdSizePixels), std::make_format_args(widthPx, heightPx));
		}

		const auto reset = IA(I18nKey.Operate.Reset);
		const float resetWidth = ButtonWidth(reset.c_str()), numberWidth = 40.0F;
		const float actionWidth = numberWidth + 12.0F + 120.0F + ControlSpacing + resetWidth;
		const auto measure = MeasureRow(width / Pixels(1), actionWidth, ControlHeight);
		const bool resetBelow = measure.actionWidth < numberWidth + 12.0F + 24.0F + ControlSpacing + resetWidth;
		// 滑块和重置属于同一条目；极窄时只在条目内部换行，不增加独立重置卡片。
		SettingRow(SearchRows::PalmThreshold.id, SearchRows::PalmThreshold.Title().c_str(),
			SearchRows::PalmThreshold.Description().c_str(),
			"\uec8d", actionWidth, resetBelow ? ControlHeight * 2 + ControlSpacing : ControlHeight,
			[&](const LayoutRect& bounds) {
				char percentage[24]; ImFormatString(percentage, IM_ARRAYSIZE(percentage), "%d%%", draft.thresholdPercent);
				TextAt(percentage, { bounds.left, bounds.top + Pixels(6) }, Pixels(numberWidth));
				const float sliderLeft = bounds.left + Pixels(numberWidth + 12);
				const float buttonLeft = bounds.right - Pixels(resetWidth);
				ImGui::SetCursorScreenPos({ sliderLeft, bounds.top });
				ImGui::SetNextItemWidth((std::max)(1.0F, (resetBelow ? bounds.right : buttonLeft - Pixels(ControlSpacing)) - sliderLeft));
				events.thresholdChanged = SliderInt("##slider", &draft.thresholdPercent, 1, 400, "%d%%", ImGuiSliderFlags_AlwaysClamp);
				events.thresholdActive = ImGui::IsItemActive();
				ImGui::SetCursorScreenPos({ buttonLeft, bounds.top + (resetBelow ? Pixels(ControlHeight + ControlSpacing) : 0) });
				if (Button((reset + "###reset").c_str(), { Pixels(resetWidth), Pixels(ControlHeight) }))
				{
					events.thresholdReset = true;
					events.thresholdChanged |= draft.thresholdPercent != 100;
					draft.thresholdPercent = 100;
				}
			}, Card, Stroke, 0, IM_COL32_WHITE, false, thresholdNote.c_str());

		const double area = draft.referenceAreaPixels * draft.thresholdPercent / 100.0;
		const bool available = std::isfinite(area) && area > 0;
		const auto previewTitle = SearchRows::PalmPreview.Title();
		const auto previewDescription = !available ? IA(palm.PreviewUnavailable)
			: draft.previewEstimated ? IA(palm.PreviewEstimated) : SearchRows::PalmPreview.Description();
		const float titleHeight = TextHeight(previewTitle.c_str(), innerWidth, ImFluentTextStyle_BodyStrong);
		const float descriptionHeight = TextHeight(previewDescription.c_str(), innerWidth, ImFluentTextStyle_Caption);
		const float headingHeight = titleHeight + Pixels(8) + descriptionHeight;
		const ImVec2 size = available ? ImVec2(static_cast<float>(std::sqrt(area * aspects[ratioIndex])),
			static_cast<float>(std::sqrt(area / aspects[ratioIndex]))) : ImVec2();
		const float comboWidth = Pixels(112), inset = Pixels(10);
		const float hintWidth = (std::max)(1.0F, innerWidth - comboWidth - Pixels(12));
		const auto testHint = IA(palm.PreviewTestHint);
		const float rowHeight = (std::max)(Pixels(ControlHeight),
			TextHeight(testHint.c_str(), hintWidth, ImFluentTextStyle_Caption));
		// 结果跟随当前阈值，即使红框因超出视口而隐藏也可继续调节。
		const ImU32 red = ImFluent::GetColorU32(ImFluentCol_SystemFillCritical);
		const ImU32 green = ImFluent::GetColorU32(ImFluentCol_SystemFillSuccess);
		const auto result = draft.testFeedback.Result(available ? area : 0);
		const char* resultKey = palm.TestStatusUnmeasured;
		ImU32 resultColor = TextSecondary;
		if (result == PalmEraserTestResult::NotActivated)
		{
			resultKey = palm.TestStatusNotActivated;
			resultColor = red;
		}
		else if (result == PalmEraserTestResult::Activated)
		{
			resultKey = palm.TestStatusActivated;
			resultColor = green;
		}
		const float resultGap = Pixels(8);
		const float resultHeight = TextHeight(IA(resultKey).c_str(), innerWidth, ImFluentTextStyle_Caption);
		const float dividerSpacing = Pixels(12);
		const float staticHeight = rowHeight + dividerSpacing + 1.0F + dividerSpacing
			+ headingHeight + Pixels(16) + resultGap + resultHeight;
		const float minimumCardHeight = Pixels(DefaultHeightDip * .90F);
		// 按当前阈值重新测高，缩小时回到预设下限。
		const float minimumViewportHeight = (std::max)(Pixels(180.0F),
			minimumCardHeight - padding * 2.0F - staticHeight);
		const float canvasWidth = available ? (std::max)(size.x + inset * 2, innerWidth) : innerWidth;
		const float canvasHeight = (std::max)(size.y + inset * 2, minimumViewportHeight);
		const float scrollReserve = canvasWidth > innerWidth ? Pixels(ScrollbarTrackSize) : 0;
		const float viewportHeight = canvasHeight;
		const float contentHeight = staticHeight + viewportHeight + scrollReserve;
		const float previewCardHeight = std::ceil((std::max)(minimumCardHeight, contentHeight + padding * 2));
		ImGui::SetNextWindowSizeConstraints({ 0, previewCardHeight }, { FLT_MAX, previewCardHeight });
		ImGui::SetNextWindowContentSize({ 0, contentHeight });
		if (BeginCard(SearchRows::PalmPreview.id, { width, previewCardHeight }))
		{
			const auto origin = ImGui::GetCursorScreenPos();
			const float dividerY = origin.y + rowHeight + dividerSpacing;
			const float headingTop = dividerY + 1.0F + dividerSpacing;
			const float viewportTop = headingTop + headingHeight + Pixels(16);
			const float resultTop = viewportTop + viewportHeight + scrollReserve + resultGap;
			ImGui::SetCursorScreenPos(origin);
			ImGui::SetNextItemWidth(comboWidth);
			if (ComboBox("##palm-eraser-preview-ratio", &ratioIndex, ratios.data(), static_cast<int>(ratios.size())))
				pageStorage->SetInt(ratioStateId, ratioIndex);
			TextAt(testHint.c_str(), { origin.x + comboWidth + Pixels(12),
				origin.y + (rowHeight - TextHeight(testHint.c_str(), hintWidth, ImFluentTextStyle_Caption)) * .5F },
				hintWidth, ImFluentTextStyle_Caption, TextSecondary);
			auto* cardWindow = ImGui::GetCurrentWindow();
			cardWindow->DrawList->AddLine({ origin.x, dividerY }, { origin.x + innerWidth, dividerY }, Stroke, 1.0F);
			TextAt(previewTitle.c_str(), { origin.x, headingTop }, innerWidth, ImFluentTextStyle_BodyStrong);
			TextAt(previewDescription.c_str(), { origin.x, headingTop + titleHeight + Pixels(8) }, innerWidth,
				ImFluentTextStyle_Caption, TextSecondary);
			ImGui::SetCursorScreenPos({ origin.x, viewportTop });
			ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 0, 0 });
			// 测试区始终保留固定高度；只有横向内容超出时才预留横向滚动轨道。
			ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, Pixels(ScrollbarTrackSize));
			ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarPadding, Pixels(ScrollbarPadding));
			ImGui::SetNextWindowContentSize({ canvasWidth, canvasHeight });
			if (ImGui::BeginChild("##palm-eraser-preview-shapes", { innerWidth, viewportHeight + scrollReserve },
				ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoBackground))
			{
				auto* draw = ImGui::GetWindowDrawList();
				const auto* window = ImGui::GetCurrentWindow();
				const auto top = ImGui::GetCursorScreenPos();
				// ImGui 和测量样本都以客户区为原点，滚动后只接收可见部分的新接触。
				draft.testDrawList = draw;
				// 原生子窗清屏与滚动期间的父窗绘制共用不透明底色。
				draft.testBackground = IsDarkMode() ? IM_COL32(60, 60, 60, 255) : IM_COL32(232, 232, 232, 255);
				const auto clip = window->InnerClipRect;
				if (!clip.IsInverted() && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup))
					draft.testRegion = { clip.Min.x, clip.Min.y, clip.Max.x, clip.Max.y };
				const float frameLeft = available && size.x > innerWidth ? inset : (canvasWidth - size.x) * .5F;
				const ImVec2 frameTopLeft{ top.x + frameLeft, top.y + (canvasHeight - size.y) * .5F };
				const ImVec2 frameCenter{ frameTopLeft.x + size.x * .5F, frameTopLeft.y + size.y * .5F };
				draw->PushClipRect(clip.Min, clip.Max, true);
				draw->AddRectFilled(clip.Min, clip.Max, draft.testBackground);
				const float rounding = Pixels(4);
				if (available)
					draw->AddRect(frameTopLeft, { frameTopLeft.x + size.x, frameTopLeft.y + size.y },
						Accent, rounding, 0, 2.0F);

				// 两种线型都比较当前蓝框面积，底部文案还需确认触摸来源。
				const auto drawArea = [&](ImVec2 a, ImVec2 b, double measured, ImU32 color) {
					if (available && measured >= area)
					{
						draw->AddRect(a, b, color, rounding, 0, 2.0F);
						return;
					}
					// 保留四段完整圆弧，虚线只在直边分段，短边的半径随尺寸收窄。
					const float radius = (std::min)({ rounding, (b.x - a.x) * .5F, (b.y - a.y) * .5F });
					const auto edge = [&](ImVec2 from, ImVec2 to) {
						const float length = std::abs(to.x - from.x) + std::abs(to.y - from.y);
						if (length <= 0) return;
						const int parts = (std::max)(3, static_cast<int>(std::ceil(length / Pixels(8))) | 1);
						for (int part = 0; part < parts; part += 2)
							draw->AddLine(ImLerp(from, to, static_cast<float>(part) / parts),
								ImLerp(from, to, static_cast<float>(part + 1) / parts), color, 2.0F);
					};
					const auto corner = [&](ImVec2 center, int start) {
						draw->PathArcToFast(center, radius, start, start + 3);
						draw->PathStroke(color, 0, 2.0F);
					};
					const float left = a.x + radius, right = b.x - radius;
					const float topY = a.y + radius, bottom = b.y - radius;
					edge({ left, a.y }, { right, a.y });
					edge({ left, b.y }, { right, b.y });
					edge({ a.x, topY }, { a.x, bottom });
					edge({ b.x, topY }, { b.x, bottom });
					corner({ right, bottom }, 0);
					corner({ left, bottom }, 3);
					corner({ left, topY }, 6);
					corner({ right, topY }, 9);
				};
				const auto& feedback = draft.testFeedback;
				const double finalArea = feedback.finalAreaPixels;
				const bool finalAreaValid = feedback.finalVisible && std::isfinite(finalArea) && finalArea > 0;
				if (finalAreaValid)
				{
					const float finalWidth = static_cast<float>(std::sqrt(finalArea * aspects[ratioIndex]));
					const float finalHeight = static_cast<float>(std::sqrt(finalArea / aspects[ratioIndex]));
					// 终态框必须完整落在当前测试视口内；不可显示时只保留底部结果文字。
					if (available && frameCenter.x - finalWidth * .5F >= clip.Min.x
						&& frameCenter.x + finalWidth * .5F <= clip.Max.x
						&& frameCenter.y - finalHeight * .5F >= clip.Min.y
						&& frameCenter.y + finalHeight * .5F <= clip.Max.y)
					{
						const ImVec2 finalTopLeft{ frameCenter.x - finalWidth * .5F, frameCenter.y - finalHeight * .5F };
						const ImVec2 finalBottomRight{ finalTopLeft.x + finalWidth, finalTopLeft.y + finalHeight };
						drawArea(finalTopLeft, finalBottomRight, finalArea, red);
					}
				}
				ImFluent::PushFont(ImFluentTextStyle_Caption);
				const auto drawFeedbackText = [&](const std::string& text, ImVec2 position)
				{
					draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(), position, green, text.c_str());
				};
				for (const auto& contact : feedback.contacts)
				{
					const ImVec2 center{ contact.centerX, contact.centerY };
					if (contact.hasArea && contact.width > 0 && contact.height > 0)
						drawArea({ center.x - contact.width * .5F, center.y - contact.height * .5F },
							{ center.x + contact.width * .5F, center.y + contact.height * .5F }, contact.areaPixels, green);
					draw->AddCircleFilled(center, Pixels(3), green);
					const auto& input = I18nKey.SettingsUI.Draw.Eraser.Input;
					const char* inputKey = input.Unknown;
					switch (contact.input)
					{
					case PalmEraserTestInputKind::MouseLeft: inputKey = input.MouseLeft; break;
					case PalmEraserTestInputKind::MouseRight: inputKey = input.MouseRight; break;
					case PalmEraserTestInputKind::Touch: inputKey = input.Touch; break;
					case PalmEraserTestInputKind::PenTip: inputKey = input.PenTip; break;
					case PalmEraserTestInputKind::PenTail: inputKey = input.PenTail; break;
					default: break;
					}
					const auto inputText = IA(inputKey);
					const float textTop = center.y + (contact.hasArea ? contact.height * .5F : 0) + Pixels(6);
					const float textLeft = center.x + Pixels(6);
					drawFeedbackText(inputText, { textLeft, textTop });
					if (!contact.hasArea) continue;
					auto dimensions = std::format("{:.0f} px × {:.0f} px", contact.width, contact.height);
					auto areaText = std::format("{:.0f} px²", contact.areaPixels);
					if (contact.hasPhysicalArea)
					{
						dimensions += std::format(" / {:.2f} cm × {:.2f} cm", contact.widthCm, contact.heightCm);
						areaText += std::format(" / {:.2f} cm²", contact.areaCm2);
					}
					const float line = Pixels(CaptionText.lineHeight);
					drawFeedbackText(dimensions, { textLeft, textTop + line });
					drawFeedbackText(areaText, { textLeft, textTop + 2 * line });
				}
				ImFluent::PopFont();
				draw->PopClipRect();
				ImGui::SetCursorScreenPos(top);
				ImGui::Dummy({ canvasWidth, canvasHeight });
			}
			ImGui::EndChild(); ImGui::PopStyleVar(3);
			TextAt(IA(resultKey).c_str(), { origin.x, resultTop }, innerWidth, ImFluentTextStyle_Caption, resultColor);
			// 完整高度始终进入外层页面滚动；超宽示例只在预览块横向查看。
			ImGui::SetCursorScreenPos(origin); ImGui::Dummy({ innerWidth, contentHeight });
		}
		EndCard();
		SearchRows::LocateCard(SearchRows::PalmPreview);
		SectionHeader(IA(I18nKey.SettingsUI.Draw.Eraser.SpeedEraser.FineControl).c_str());
		// 适用工具归入精细控制，位于边擦边写上方。
		const auto& pen = I18nKey.UI.Bar.DrawAttributes;
		CheckboxGroup(SearchRows::PalmTools.id, SearchRows::PalmTools.Title().c_str(), "\ue8d7", {
			{ IA(pen.SoftPenLabel), &draft.tools[0], &events.toolsChanged[0] },
			{ IA(pen.HardPenLabel), &draft.tools[1], &events.toolsChanged[1] },
			{ IA(pen.HighlighterLabel), &draft.tools[2], &events.toolsChanged[2] },
			{ IA(pen.LaserLabel), &draft.tools[3], &events.toolsChanged[3] },
			{ IA(I18nKey.UI.Centre.Eraser), &draft.tools[4], &events.toolsChanged[4] },
			{ IA(I18nKey.UI.Bar.MainButtons.GeometryLabel), &draft.tools[5], &events.toolsChanged[5] },
			{ IA(pen.BrushLabel), &draft.tools[6], &events.toolsChanged[6] } });
		SearchRows::LocateCard(SearchRows::PalmTools);
		std::string parallelNote;
		// 多指总开关或激光笔子项关闭时统一提示；不依赖手掌总开关，也不替用户修改其他偏好。
		if (draft.parallelWriting && (!draft.multiTouchEnabled || !draft.laserMultiTouchEnabled))
			parallelNote = IA(palm.ParallelWritingMultiTouchNote);
		events.parallelWritingChanged = ToggleRow(SearchRows::PalmParallel.id, SearchRows::PalmParallel.Title().c_str(),
			SearchRows::PalmParallel.Description().c_str(), "\uec8d", draft.parallelWriting, parallelNote.c_str());
		SectionHeader(IA(palm.SizeSection).c_str());
		draft.sizeMode = draft.sizeMode >= 0 && draft.sizeMode <= 2 ? draft.sizeMode : 0;
		const char* sizeNotes[]{ palm.SizeModeDynamicNote, palm.SizeModeFollowDefaultNote, palm.SizeModeFixedNote };
		events.sizeModeChanged = ComboRow(SearchRows::PalmSizeMode.id, SearchRows::PalmSizeMode.Title().c_str(),
			SearchRows::PalmSizeMode.Description().c_str(), "\uec8d", draft.sizeMode,
			{ IA(palm.SizeModeDynamic) + IA(I18nKey.SettingsUI.Design.RecommendedSuffix),
				IA(palm.SizeModeFollowDefault), IA(palm.SizeModeFixed) }, IA(sizeNotes[draft.sizeMode]).c_str());
		if (ConditionalBlock block{ "##palm-eraser-dynamic-size", draft.sizeMode == 0 }; block)
		{
			const auto& eraser = I18nKey.SettingsUI.Draw.Cursor.Eraser;
			const int defaultShape = draft.eraserShape >= 0 && draft.eraserShape <= 2 ? draft.eraserShape : 0;
			const int shape = draft.shape >= 0 && draft.shape <= 2 ? draft.shape : defaultShape;
			const char* methodKeys[3][4]{
				{ palm.MethodEllipseArea, palm.MethodRectangleArea, palm.MethodInscribedCircle, palm.MethodCircumscribedCircle },
				{ palm.MethodRectangleArea, palm.MethodEllipseArea, palm.MethodInscribedRectangle, palm.MethodCircumscribedRectangle },
				{ palm.MethodEllipseArea, palm.MethodRectangleArea, palm.MethodInscribedSquare, palm.MethodCircumscribedSquare } };
			std::vector<std::string> methods;
			for (const char* key : methodKeys[shape]) methods.push_back(IA(key));
			methods[0] += IA(I18nKey.SettingsUI.Design.RecommendedSuffix);
			const char* shapeKeys[]{ eraser.Circle, eraser.Rectangle, eraser.Square };
			const auto shapeName = IA(shapeKeys[shape]);
			const auto shapeNote = std::vformat(IA(palm.SizeMethodShapeNote), std::make_format_args(shapeName));
			// 每种形状分别记住方法；跟随默认时只编辑当前生效形状的那一项。
			int& method = draft.sizeMethods[shape];
			method = method >= 0 && method <= 3 ? method : 0;
			events.sizeMethodsChanged[shape] = ComboRow(SearchRows::PalmSizeMethod.id, SearchRows::PalmSizeMethod.Title().c_str(),
				SearchRows::PalmSizeMethod.Description().c_str(), "\uec8d", method, methods, shapeNote.c_str());
			const float multiplierWidth = (ImGui::GetContentRegionAvail().x >= Pixels(740.0F) ? 240.0F : 196.0F)
				+ SliderResetExtraWidthDip;
			const auto resetLabel = IA(I18nKey.SettingsUI.Regular.Appearance.ResetDefault);
			float multiplier = static_cast<float>(draft.sizeMultiplierPercent);
			SettingRow(SearchRows::PalmSizeMultiplier.id, SearchRows::PalmSizeMultiplier.Title().c_str(),
				SearchRows::PalmSizeMultiplier.Description().c_str(),
				"\uec8d", multiplierWidth, ControlHeight, [&](const LayoutRect& bounds) {
					events.sizeMultiplierChanged = SliderResetAction(bounds, multiplier, 25.0F, 300.0F,
						events.sizeMultiplierActive, events.sizeMultiplierReset, resetLabel.c_str(), "%.0f%%"); });
			if (events.sizeMultiplierChanged) draft.sizeMultiplierPercent = std::clamp(static_cast<int>(std::round(multiplier)), 25, 300);
			if (events.sizeMultiplierReset)
			{
				events.sizeMultiplierChanged |= draft.sizeMultiplierPercent != 100;
				draft.sizeMultiplierPercent = 100;
			}
		}
		{
			namespace Cursor = Inkeys::Drawing::Draw3;
			const auto& eraser = I18nKey.SettingsUI.Draw.Cursor.Eraser;
			// 明暗与纹样全局共用，这里只说明来源；手掌只能另选形状。
			SectionHeader(IA(eraser.N).c_str());
			Notice("##palm-eraser-cursor-note", IA(palm.CursorNoticeTitle).c_str(),
				IA(palm.CursorNoticeDescription).c_str(), ImFluentInfoSeverity_Informational);
			const int defaultShape = draft.eraserShape >= 0 && draft.eraserShape <= 2 ? draft.eraserShape : 0;
			const auto pattern = static_cast<Cursor::EraserCursorPattern>(
				draft.eraserPattern >= 0 && draft.eraserPattern <= 2 ? draft.eraserPattern : 0);
			const auto theme = draft.eraserTheme == 1 ? Cursor::EraserCursorTheme::Dark : Cursor::EraserCursorTheme::Light;
			// 选择器索引 0 为“跟随默认”（预览默认形状），其余依次为三种形状。
			int selected = draft.shape >= 0 && draft.shape <= 2 ? draft.shape + 1 : 0;
			std::vector<PreviewSelectorGroup> groups(1);
			groups[0].selectedIndex = &selected; groups[0].changed = &events.shapeChanged;
			const char* labels[]{ palm.FollowDefault, eraser.Circle, eraser.Rectangle, eraser.Square };
			for (int index = 0; index < 4; ++index)
				groups[0].items.push_back({ IA(labels[index]), [&, index](const LayoutRect& area) {
					if (preview) preview(area, { static_cast<Cursor::EraserShape>(index == 0 ? defaultShape : index - 1),
						pattern, theme }); } });
			const auto inlineContent = InlinePreviewSelector("##palm-eraser-shape-options", std::move(groups));
			SettingRow(SearchRows::PalmShape.id, SearchRows::PalmShape.Title().c_str(), SearchRows::PalmShape.Description().c_str(), nullptr,
				0, 0, [](const LayoutRect&) {}, Card, Stroke, 0, IM_COL32_WHITE, false, nullptr, true, &inlineContent);
			if (events.shapeChanged) draft.shape = selected - 1;
		}
		return events;
	}

	CanvasPanInertiaEvents RenderCanvasPanInertia(Inkeys::Drawing::Draw3::CanvasPanInertiaOptions& options)
	{
		CanvasPanInertiaEvents events;
		const auto& text = I18nKey.SettingsUI.Draw.General.CanvasPanInertia;
		const auto devices = InlineCheckboxes("##canvas-pan-devices", {
			{ IA(text.Mouse), &options.mouse, &events.devicesChanged[0] },
			{ IA(text.Touchpad), &options.touchpad, &events.devicesChanged[1] },
			{ IA(text.Touch), &options.touch, &events.devicesChanged[2] },
			{ IA(text.Pen), &options.pen, &events.devicesChanged[3] },
			{ IA(text.PenTail), &options.penTail, &events.devicesChanged[4] } },
			"##canvas-pan-devices-visibility", options.enabled);
		events.enabledChanged = ToggleRow(SearchRows::PanInertia.id, SearchRows::PanInertia.Title().c_str(),
			SearchRows::PanInertia.Description().c_str(), "\uec8d", options.enabled, nullptr, &devices);
		return events;
	}

	SpeedEraserEvents RenderSpeedEraser(SpeedEraserDraft& draft, const EraserDemoPresenter& presenter)
	{
		SpeedEraserEvents events;
		const auto& eraser = I18nKey.SettingsUI.Draw.Eraser;
		events.back = IconButton("##speed-eraser-back", "\uf15b");
		PageHeader(IA(eraser.Kind.Speed).c_str());
		PageContentStart();
		const auto& speed = eraser.SpeedEraser;
		const std::string introduction = IA(speed.Introduction);
		const float width = ImGui::GetContentRegionAvail().x;
		const float padding = Pixels(ImFluent::GetStyle().CardPadding);
		const float innerWidth = (std::max)(1.0F, width - padding * 2.0F);
		const float textHeight = TextHeight(introduction.c_str(), innerWidth);
		float contentHeight = textHeight;
		const float gap = Pixels(16.0F), smallGap = Pixels(8.0F);
		const bool stacked = innerWidth < Pixels(600.0F);
		const float canvasWidth = stacked ? innerWidth : (innerWidth - gap) * 0.5F;
		const float canvasHeight = canvasWidth * EraserDemoCanvasHeight / EraserDemoCanvasWidth;
		const std::array<std::string, 2> titles{ IA(speed.DemoFineTitle), IA(speed.DemoSweepTitle) };
		const std::array<std::string, 2> descriptions{ IA(speed.DemoFineDescription), IA(speed.DemoSweepDescription) };
		const std::array<std::string, 2> labels{ IA(eraser.Kind.Fixed), IA(eraser.Kind.Speed) };
		const float titleHeight = (std::max)(TextHeight(titles[0].c_str(), innerWidth, ImFluentTextStyle_Subtitle),
			TextHeight(titles[1].c_str(), innerWidth, ImFluentTextStyle_Subtitle));
		const float descriptionHeight = (std::max)(TextHeight(descriptions[0].c_str(), innerWidth),
			TextHeight(descriptions[1].c_str(), innerWidth));
		const float labelHeight = (std::max)(TextHeight(labels[0].c_str(), canvasWidth, ImFluentTextStyle_BodyStrong),
			TextHeight(labels[1].c_str(), canvasWidth, ImFluentTextStyle_BodyStrong));
		const float headingHeight = titleHeight + smallGap + descriptionHeight + gap;
		const float boardHeight = labelHeight + smallGap + canvasHeight;
		const float boardsHeight = stacked ? boardHeight * 2.0F + gap : boardHeight;
		EraserDemoPresentation demo;
		bool deferredDemo = false;
		if (presenter)
		{
			// 先用真实字体和画布比例测量，再仅调用一次播放端；被外层滚动裁剪时不初始化/推进。
			const auto origin = ImGui::GetCursorScreenPos();
			const auto* window = ImGui::GetCurrentWindow();
			bool visible = false;
			for (int board = 0; board < 2; ++board)
			{
				const ImVec2 top(origin.x + padding + (stacked ? 0.0F : board * (canvasWidth + gap)),
					origin.y + padding + headingHeight + labelHeight + smallGap + (stacked ? board * (boardHeight + gap) : 0.0F));
				visible |= !window->SkipItems && window->ClipRect.Overlaps(ImRect(top, { top.x + canvasWidth, top.y + canvasHeight }));
			}
			demo = presenter(visible, canvasWidth);
			// 首次恢复到已滚动位置时暂未创建纹理，仍保留完整高度，避免压缩页面破坏滚动恢复。
			deferredDemo = !visible && !demo.texture;
			if (demo.texture || deferredDemo) contentHeight += headingHeight + boardsHeight + gap + Pixels(8.0F) + gap;
		}
		const float height = std::ceil(contentHeight + padding * 2.0F);
		ImGui::SetNextWindowSizeConstraints({ 0.0F, height }, { FLT_MAX, height });
		ImGui::SetNextWindowContentSize({ 0.0F, contentHeight });
		if (BeginCard("##speed-eraser-introduction", { width, height }))
		{
			const auto origin = ImGui::GetCursorScreenPos();
			auto* draw = ImGui::GetWindowDrawList();
			float y = origin.y;
			if (demo.texture || deferredDemo)
			{
				const int scene = std::clamp(demo.scene, 0, 1);
				TextAt(titles[scene].c_str(), { origin.x, y }, innerWidth, ImFluentTextStyle_Subtitle);
				y += titleHeight + smallGap;
				TextAt(descriptions[scene].c_str(), { origin.x, y }, innerWidth, ImFluentTextStyle_Body, TextSecondary);
				y = origin.y + headingHeight;
				const ImU32 tint = IM_COL32(255, 255, 255, static_cast<int>(std::clamp(demo.opacity, 0.0F, 1.0F) * 255));
				for (int board = 0; board < 2; ++board)
				{
					const ImVec2 label(origin.x + (stacked ? 0.0F : board * (canvasWidth + gap)),
						y + (stacked ? board * (boardHeight + gap) : 0.0F));
					TextAt(labels[board].c_str(), label, canvasWidth, ImFluentTextStyle_BodyStrong);
					const ImVec2 top(label.x, label.y + labelHeight + smallGap);
					const ImVec2 bottom(top.x + canvasWidth, top.y + canvasHeight);
					const float rounding = Pixels(4.0F);
					draw->AddRectFilled(top, bottom, IsDarkMode() ? IM_COL32(18, 59, 50, 255) : IM_COL32(247, 248, 250, 255), rounding);
					if (demo.texture) draw->AddImageRounded(demo.texture, top, bottom, { board * 0.5F, 0 }, { (board + 1) * 0.5F, 1 }, tint, rounding);
					draw->AddRect(top, bottom, Stroke, rounding, 0, 1.0F);
				}
				y += boardsHeight + gap;
				for (int dot = 0; dot < 2; ++dot)
					draw->AddCircleFilled({ origin.x + innerWidth * 0.5F + Pixels(dot == 0 ? -6.0F : 6.0F), y + Pixels(4.0F) },
						Pixels(3.0F), dot == scene ? Accent : Stroke);
				y += Pixels(8.0F) + gap;
			}
			TextAt(introduction.c_str(), { origin.x, y }, innerWidth);
			// 整卡一次登记完整高度，说明自然换行，内容交给页面滚动而不是卡内滚动。
			ImGui::Dummy({ innerWidth, contentHeight });
		}
		EndCard();
		if (ConditionalBlock block{"##speed-size-visibility", draft.physicalSizeWarning}; block)
		{
			PageContentStart();
			Notice("##speed-eraser-size-warning", IA(speed.SizeWarningTitle).c_str(),
				IA(speed.SizeWarningDescription).c_str(), ImFluentInfoSeverity_Warning);
		}

		SectionHeader(IA(speed.BasicSettings).c_str());
		events.automaticChanged = ToggleRow(SearchRows::EraserAutomatic.id, SearchRows::EraserAutomatic.Title().c_str(),
			nullptr, "\ueb15", draft.automaticEnabled);
		const auto& sensitivity = I18nKey.UI.Bar.EraserAttributes;
		events.sensitivityChanged = ComboRow(SearchRows::EraserSensitivity.id, SearchRows::EraserSensitivity.Title().c_str(),
			nullptr, "\uf587", draft.sensitivity,
			{ IA(sensitivity.LowLabel), IA(sensitivity.MediumLabel), IA(sensitivity.HighLabel) });
		constexpr std::array responseRows{ SearchRows::PenTipResponse, SearchRows::PenTailResponse };
		const std::array<std::string, 5> entries{
			IA(eraser.Input.MouseLeft), IA(eraser.Input.MouseRight), IA(eraser.Input.Touch),
			responseRows[0].Title(), responseRows[1].Title() };
		CheckboxGroup(SearchRows::EraserDevices.id, SearchRows::EraserDevices.Title().c_str(), "\uf4c3", {
			{ entries[0], &draft.enabled[0], &events.enabledChanged[0] },
			{ entries[1], &draft.enabled[1], &events.enabledChanged[1] },
			{ entries[2], &draft.enabled[2], &events.enabledChanged[2] },
			{ entries[3], &draft.enabled[3], &events.enabledChanged[3] },
			{ entries[4], &draft.enabled[4], &events.enabledChanged[4] } });
		SearchRows::LocateCard(SearchRows::EraserDevices);
		// 总开关已开、对应设备仍未勾选时，精细选项的实际前置项是设备卡。
		if (draft.automaticEnabled)
		{
			if (!draft.enabled[2]) SearchRows::LocateCard(SearchRows::EraserTouchArea);
			if (!draft.enabled[3]) SearchRows::LocateCard(responseRows[0]);
			if (!draft.enabled[4]) SearchRows::LocateCard(responseRows[1]);
		}

		// 显示条件只跟随本帧开关与设备选择，隐藏时保留原有精细偏好。
		if (ConditionalBlock block{"##eraser-fine-visibility",
			draft.automaticEnabled && (draft.enabled[2] || draft.enabled[3] || draft.enabled[4])}; block)
		{
			SectionHeader(IA(speed.FineControl).c_str());
			const std::vector<std::string> responses{ IA(eraser.Response.Auto),
				IA(eraser.Response.ScreenPen), IA(eraser.Response.Digitizer) };
			const int first = draft.automaticPenSupported ? 0 : 1;
			const std::vector<std::string> availableResponses(responses.begin() + first, responses.end());
			for (int pen = 0; pen < 2; ++pen)
			{
				const int entry = pen + 3;
				ImGui::PushID(entry);
				if (ConditionalBlock responseBlock{"##eraser-response-visibility", draft.enabled[entry]}; responseBlock)
				{
					int response = std::clamp(draft.penResponses[pen], first, 2) - first;
					const auto origin = ImGui::GetCursorScreenPos();
					events.penResponseChanged[pen] = ComboRow(responseRows[pen].LocalId(), entries[entry].c_str(),
						responseRows[pen].Description().c_str(), "\ue8d7", response, availableResponses);
					responseRows[pen].LocateScoped(origin);
					// Win7 隐藏 Auto 项后仍返回稳定枚举，只在用户真正选择时更新草稿。
					if (events.penResponseChanged[pen]) draft.penResponses[pen] = response + first;
				}
				ImGui::PopID();
			}
			if (ConditionalBlock touchBlock{"##eraser-touch-visibility", draft.enabled[2]}; touchBlock)
				events.touchAreaChanged = ToggleRow(SearchRows::EraserTouchArea.id, SearchRows::EraserTouchArea.Title().c_str(),
					SearchRows::EraserTouchArea.Description().c_str(), "\uec8d", draft.touchArea, IA(eraser.TouchArea.Note).c_str());
		}
		return events;
	}

	const char* LanguageGreeting(int localeIndex) noexcept
	{
		// 问候语始终使用各自的母语，顺序与 Locales 的持久化索引一致，不随菜单排序变化。
		static constexpr std::array greetings{
			"Hello", "你好", "哈囉", "你好呀", "こんにちは", "안녕하세요", "Bonjour", "Hallo", "Hola", "Olá",
			"Привет", "Halo", "Xin chào", "Merhaba", "Ciao", "Cześć", "Привіт", "¡Hola!", "Bună", "Hello!" };
		static_assert(greetings.size() == Localization::Locales.size());
		return greetings[Localization::IsValidIndex(localeIndex) ? localeIndex : 0];
	}

	void RenderLanguagePoster(int localeIndex)
	{
		const auto& language = I18nKey.SettingsUI.Language;
		const float width = ImGui::GetContentRegionAvail().x;
		const float padding = Pixels(ImFluent::GetStyle().CardPadding);
		const float inner = (std::max)(1.0F, width - 2 * padding - 2);
		const float artHeight = std::clamp(inner * .42F, Pixels(208), Pixels(308));
		const float copyWidth = (std::max)(1.0F, inner - Pixels(12));
		// 署名统一用普通正文字号与颜色，不再区分加粗标题和小字。
		const auto harmony = MeasureInline({ { IA(language.Harmony) } }, copyWidth, ImFluentTextStyle_Body, true);
		const auto huawei = MeasureInline({ { "Copyright 2021-2023 Huawei Device Co., Ltd. All Rights Reserved." } },
			copyWidth, ImFluentTextStyle_Body, true);
		const auto noto = MeasureInline({ { IA(language.Noto) } }, copyWidth, ImFluentTextStyle_Body, true);
		const auto adobe = MeasureInline({ { "Copyright 2014-2021 Adobe (http://www.adobe.com/), with Reserved Font Name 'Source'" } },
			copyWidth, ImFluentTextStyle_Body, true);
		// 先测出本帧署名的实际行数，切换语言或收窄窗口时不沿用上一帧的卡片高度。
		const float body = artHeight + Pixels(44) + harmony.height + huawei.height + noto.height + adobe.height;
		const float height = std::ceil(body + padding * 2);
		ImGui::SetNextWindowSizeConstraints({ 0, height }, { FLT_MAX, height });
		ImGui::SetNextWindowContentSize({ 0, body });
		if (BeginCard("##language-poster", { width, height }, ImFluentCardStyle_Filled))
		{
			const auto origin = ImGui::GetCursorScreenPos();
			auto* draw = ImGui::GetWindowDrawList();
			const auto& palette = GetPalette();
			// 每个语种只取一个代表问候语（英、中、西各有地区变体），按文字体系交错排列，相邻位置少出现同类字形。
			// 选中语种整组退出四周，只在中央出现；其余 15 个语种依次填入下方 15 个错落位置。
			static constexpr int representatives[]{ 4, 6, 10, 7, 5, 12, 0, 9, 1, 13, 16, 14, 8, 15, 11, 18 };
			static constexpr auto family = [](int index) { return PRIMARYLANGID(Localization::Locales[index].language); };
			static_assert([] {
				// 代表项须覆盖全部语种且互不同族，否则会漏掉语种或在四周重复。
				for (const auto& locale : Localization::Locales)
				{
					int matches = 0;
					for (const int index : representatives) matches += family(index) == PRIMARYLANGID(locale.language);
					if (matches != 1) return false;
				}
				return true;
			}());
			// 位置绕开中央问候语的最大占位（约 x .28-.72、y .37-.63）；大小、倾角与色调交错，避免成行成列。
			struct Slot { float x, y, span, angle, size; int tone; };
			static constexpr Slot slots[]{
				{ .10F, .16F, .16F, -.16F, 22, 0 }, { .30F, .09F, .18F, .05F, 18, 3 }, { .53F, .14F, .22F, -.04F, 26, 1 },
				{ .76F, .08F, .16F, .12F, 18, 2 }, { .92F, .23F, .14F, -.10F, 22, 0 }, { .17F, .33F, .20F, .10F, 30, 1 },
				{ .85F, .43F, .21F, -.08F, 30, 3 }, { .07F, .56F, .12F, -.20F, 18, 2 }, { .94F, .66F, .11F, .18F, 18, 1 },
				{ .23F, .71F, .21F, -.06F, 28, 3 }, { .55F, .83F, .24F, .07F, 26, 0 }, { .79F, .82F, .18F, .11F, 24, 2 },
				{ .09F, .90F, .15F, .14F, 18, 1 }, { .31F, .93F, .15F, -.12F, 18, 2 }, { .92F, .93F, .14F, -.08F, 20, 3 } };
			static_assert(std::size(slots) + 1 == std::size(representatives));
			auto word = [&](const Slot& slot, int index, ImU32 ink, ImFluentTextStyle style)
			{
				ImFluent::PushFont(style, slot.size);
				const int start = draw->VtxBuffer.Size;
				// 先提交完整字形，再按实际字图旋转、居中。裁剪由卡片的绘制命令完成，避免滚动时斜字提前消失。
				ImGui::GetFont()->RenderText(draw, ImGui::GetFontSize(), { 0, 0 }, ink,
					{ -FLT_MAX, -FLT_MAX, FLT_MAX, FLT_MAX }, LanguageGreeting(index), nullptr);
				ImFluent::PopFont();
				const int end = draw->VtxBuffer.Size;
				if (start == end) return;
				ImGui::ShadeVertsTransformPos(draw, start, end, {}, std::cos(slot.angle), std::sin(slot.angle), {});
				ImRect bounds(FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX);
				for (int i = start; i < end; ++i) bounds.Add(draw->VtxBuffer[i].pos);
				const float fit = (std::min)({ 1.0F, inner * slot.span / bounds.GetWidth(),
					artHeight * (slot.angle == 0 ? .23F : .14F) / bounds.GetHeight() });
				const ImVec2 center(origin.x + inner * slot.x, origin.y + artHeight * slot.y);
				ImGui::ShadeVertsTransformPos(draw, start, end, bounds.GetCenter(), fit, 0, center);
			};
			const int selectedFamily = PRIMARYLANGID(Localization::LocaleForIndex(localeIndex).language);
			std::size_t next = 0;
			for (const int index : representatives)
			{
				if (family(index) == selectedFamily || next == std::size(slots)) continue;
				const Slot& slot = slots[next++];
				// 字越大越实，形成前后层次；第四种色调取强调色的淡色，与中央问候语呼应。
				const float depth = std::clamp((slot.size - 18.0F) / 12.0F, 0.0F, 1.0F);
				const ImU32 tone = slot.tone == 3 ? palette.accent : palette.featureInk[slot.tone];
				const ImU32 ink = slot.tone == 3 ? ImGui::GetColorU32(tone, .30F + depth * .22F)
					: ImGui::GetColorU32(tone, .48F + depth * .30F);
				word(slot, index, ink, slot.size >= 26 ? ImFluentTextStyle_BodyStrong : ImFluentTextStyle_Body);
			}
			word({ .5F, .5F, .55F, 0, 60, 3 }, localeIndex, palette.accent, ImFluentTextStyle_BodyStrong);

			const float divider = origin.y + artHeight + Pixels(12);
			draw->AddLine({ origin.x, divider }, { origin.x + inner, divider }, palette.stroke);
			ImVec2 pos(origin.x + (inner - copyWidth) * .5F, divider + Pixels(16));
			HomeAction ignored = HomeAction::None;
			DrawInline("##harmony", harmony, pos, ImFluentTextStyle_Body, TextPrimary, ignored);
			pos.y += harmony.height + Pixels(2);
			DrawInline("##huawei", huawei, pos, ImFluentTextStyle_Body, TextPrimary, ignored);
			pos.y += huawei.height + Pixels(10);
			DrawInline("##noto", noto, pos, ImFluentTextStyle_Body, TextPrimary, ignored);
			pos.y += noto.height + Pixels(2);
			DrawInline("##adobe", adobe, pos, ImFluentTextStyle_Body, TextPrimary, ignored);
			ImGui::Dummy({ inner, body });
		}
		EndCard();
	}

	void RenderSponsorThanks(const char* text, float widthPixels)
	{
		PageBlockScope motion("##sponsor-thanks-motion");
		const float width = (std::max)(1.0F, widthPixels);
		const auto origin = ImGui::GetCursorScreenPos();
		ImFluent::PushFont(ImFluentTextStyle_Body);
		const float size = ImGui::GetFontSize(), lineHeight = Pixels(BodyText.lineHeight);
		auto* baked = ImGui::GetFontBaked();
		const float glyphScale = size / baked->Size;
		// 换行按advance，但真实字图可越过advance；为两端墨迹和居中取整各留半物理像素。
		float leftOverhang = 0.0F, rightOverhang = 0.0F;
		const char* scan = text; const char* textEnd = text + std::strlen(text);
		while (scan < textEnd)
		{
			unsigned int point = 0; const int length = ImTextCharFromUtf8(&point, scan, textEnd);
			if (length <= 0) break;
			scan += length;
			const auto* glyph = baked->FindGlyph(static_cast<ImWchar>(point));
			if (!glyph->Visible) continue;
			leftOverhang = (std::max)(leftOverhang, -glyph->X0 * glyphScale);
			rightOverhang = (std::max)(rightOverhang, (glyph->X1 - glyph->AdvanceX) * glyphScale);
		}
		auto layout = MeasureInline({ { text } }, (std::max)(1.0F, width - leftOverhang - rightOverhang - 1.0F), ImFluentTextStyle_Body, true);
		float top = 0.0F, bottom = layout.height;
		for (auto& fragment : layout.fragments)
		{
			// 换行尾部空白和字形左右边距不属于可见文字，不能用 advance 宽度作视觉居中。
			while (!fragment.text.empty() && (fragment.text.back() == ' ' || fragment.text.back() == '\t')) fragment.text.pop_back();
			float advance = 0.0F, left = FLT_MAX, right = -FLT_MAX, inkTop = FLT_MAX, inkBottom = -FLT_MAX;
			const char* cursor = fragment.text.c_str(); const char* end = cursor + fragment.text.size();
			while (cursor < end)
			{
				unsigned int point = 0; const int length = ImTextCharFromUtf8(&point, cursor, end);
				if (length <= 0) break;
				cursor += length;
				const auto* glyph = baked->FindGlyph(static_cast<ImWchar>(point));
				if (glyph->Visible)
				{
					left = (std::min)(left, advance + glyph->X0 * glyphScale);
					right = (std::max)(right, advance + glyph->X1 * glyphScale);
					inkTop = (std::min)(inkTop, glyph->Y0 * glyphScale);
					inkBottom = (std::max)(inkBottom, glyph->Y1 * glyphScale);
				}
				advance += glyph->AdvanceX * glyphScale;
			}
			if (left == FLT_MAX) continue;
			fragment.x = (width - (right - left)) * 0.5F - left;
			fragment.width = advance;
			const float drawY = std::round(origin.y + fragment.y + (lineHeight - size) * 0.5F) - origin.y;
			top = (std::min)(top, drawY + inkTop);
			bottom = (std::max)(bottom, drawY + inkBottom);
		}
		// 与 DrawInline 的像素取整一致，完整登记变音符号和下伸部的真实高度。
		const float shift = std::ceil(-top);
		for (auto& fragment : layout.fragments) fragment.y += shift;
		layout.height = std::ceil(bottom + shift);
		ImFluent::PopFont();
		HomeAction ignored = HomeAction::None;
		DrawInline("##sponsor-thanks", layout, origin, ImFluentTextStyle_Body, TextPrimary, ignored);
		ImGui::Dummy({ width, layout.height });
	}

	FeedbackAction RenderFeedback(ImTextureID qrTexture, float qrAspect, ImTextureID githubTexture)
	{
		PageHeader(IA(I18nKey.SettingsUI.Feedback.N).c_str(), IA(I18nKey.SettingsUI.Feedback.Description).c_str());
		PageContentStart();
		FeedbackAction action = FeedbackAction::None;
		if (NavigationRow(SearchRows::FeedbackIssues.id, SearchRows::FeedbackIssues.Title().c_str(),
			SearchRows::FeedbackIssues.Description().c_str(), "\ue1d5", githubTexture, TextPrimary))
			action = FeedbackAction::Issues;
		if (NavigationRow(SearchRows::FeedbackQuestionnaire.id, SearchRows::FeedbackQuestionnaire.Title().c_str(),
			SearchRows::FeedbackQuestionnaire.Description().c_str(), "\uf3dd"))
			action = FeedbackAction::Questionnaire;
		const float qrHeight = 96.0F * (std::isfinite(qrAspect) && qrAspect > 0.0F ? qrAspect : 1.0F);
		SettingRow(SearchRows::FeedbackQr.id, SearchRows::FeedbackQr.Title().c_str(),
			SearchRows::FeedbackQr.Description().c_str(), nullptr, 96.0F, qrHeight,
			[&](const LayoutRect& bounds)
			{
				// 白色透明 mask 复用同一纹理，主题只改变 tint；三边间距由公共行 padding 保证。
				if (qrTexture) ImGui::GetWindowDrawList()->AddImage(qrTexture,
					{ bounds.left, bounds.top }, { bounds.right, bounds.bottom }, { 0, 0 }, { 1, 1 }, TextPrimary);
			}, Card, Stroke, 0, IM_COL32_WHITE, true);
		SectionHeader(IA(I18nKey.SettingsUI.Feedback.ContactSection).c_str());
		std::string community = SearchRows::FeedbackCommunity.Title();
		if (I18n::isIdentifying(L"zh-CN")) community += " " + IA(I18nKey.SettingsUI.Home.GroupE);
		if (NavigationRow(SearchRows::FeedbackCommunity.id, community.c_str(),
			SearchRows::FeedbackCommunity.Description().c_str(), "\uf5a8"))
			action = FeedbackAction::Community;
		const std::string emailDescription = "alan-crl@foxmail.com\n"
			+ SearchRows::FeedbackContact.Description();
		if (NavigationRow(SearchRows::FeedbackContact.id, SearchRows::FeedbackContact.Title().c_str(),
			emailDescription.c_str(), "\uf506"))
			action = FeedbackAction::Contact;
		const std::string author = "AlanCRL · " + SearchRows::FeedbackAuthorQQ.Title();
		SettingRow(SearchRows::FeedbackAuthorQQ.id, author.c_str(), nullptr, "\uf5bd", TextWidth("2685549821") / Pixels(1.0F) + 16.0F,
			BodyText.size + ImFluent::GetStyle().SpacingXSmall * 2.0F,
			[](const LayoutRect&) { CopyHyperlink("##feedback-author-qq-copy", "2685549821", "2685549821"); });
		return action;
	}

	PptIdleFadeEvents RenderPptIdleFadeRow(PptIdleFadeDraft& draft, const std::vector<std::string>& items)
	{
		PptIdleFadeEvents events;
		const auto& keys = I18nKey.SettingsUI.PlugIn.PPTHelper.WidgetDisplay;
		const std::array labels{ IA(keys.IdleFadeBottomPair), IA(keys.IdleFadeMiddlePair), IA(keys.IdleFadeMainBar) };
		const std::array values{ &draft.bottomPair, &draft.middlePair, &draft.mainBar };
		const std::array changed{ &events.bottomPair, &events.middlePair, &events.mainBar };
		float widest = 0, comboWidth = 160;
		for (const auto& label : labels) widest = (std::max)(widest, ControlTextWidth(label.c_str()) + Pixels(32));
		for (const auto& item : items) comboWidth = (std::max)(comboWidth, ControlTextWidth(item.c_str()) / Pixels(1) + 48);
		const auto columnsFor = [&](float width) { return width >= (std::max)(Pixels(440), widest * 2 + Pixels(16)) ? 2 : 1; };
		InlineRowContent scopes;
		scopes.visibilityId = "##ppt-idle-fade-options"; scopes.visible = draft.timeoutIndex != 0;
		scopes.height = [&](float width) {
			const int rows = (3 + columnsFor(width) - 1) / columnsFor(width);
			return rows * Pixels(ControlHeight) + (rows - 1) * Pixels(ControlSpacing);
		};
		scopes.render = [&](const LayoutRect& bounds) {
			// 三项只占父卡片的内联区，不再建立额外标题、图标或卡片。
			const int columns = columnsFor(bounds.Width());
			const float columnWidth = (bounds.Width() - Pixels(16) * (columns - 1)) / columns;
			ImGui::PushID("##ppt-idle-fade-scopes"); ImFluent::BeginDisabled(draft.timeoutIndex == 0);
			for (int index = 0; index < 3; ++index)
			{
				ImGui::SetCursorScreenPos({ bounds.left + (index % columns) * (columnWidth + Pixels(16)),
					bounds.top + (index / columns) * Pixels(ControlHeight + ControlSpacing) });
				ImGui::PushID(index); *changed[index] = Checkbox((labels[index] + "###scope").c_str(), values[index]); ImGui::PopID();
			}
			ImFluent::EndDisabled(); ImGui::PopID();
		};
		SettingRow(SearchRows::PptIdleFade.id, SearchRows::PptIdleFade.Title().c_str(),
			SearchRows::PptIdleFade.Description().c_str(), "\ue5f2",
			(std::min)(320.0F, comboWidth), ControlHeight,
			[&](const LayoutRect&) { events.timeout = ComboBox("##select", &draft.timeoutIndex, items); },
			Card, Stroke, 0, IM_COL32_WHITE, false, nullptr, true, &scopes);
		return events;
	}

	std::wstring ResolveDesktopShortcutDraftName(const DesktopShortcutDraft& draft)
	{
		return draft.preset == Business::DesktopShortcut::CustomPreset(draft.names.kind)
			? utf8ToUtf16(draft.customName) : Business::DesktopShortcut::ResolveName(draft.preset, L"", draft.names);
	}

	bool DesktopShortcutDraftNamesCollide(const DesktopShortcutDraft& draft, const DesktopShortcutDraft& other)
	{
		const auto name = ResolveDesktopShortcutDraftName(draft);
		// 被拒绝的草稿不能替代最后有效名称；两份名称都受保护，避免交叉编辑抢占。
		return Business::DesktopShortcut::NamesCollide(name, ResolveDesktopShortcutDraftName(other))
			|| Business::DesktopShortcut::NamesCollide(name, other.lastValidName);
	}

	bool IsDesktopShortcutDraftValid(const DesktopShortcutDraft& draft, const DesktopShortcutDraft& other)
	{
		const auto name = ResolveDesktopShortcutDraftName(draft);
		return draft.desktopAvailable && Business::DesktopShortcut::IsValidName(name, draft.directoryLength)
			&& !DesktopShortcutDraftNamesCollide(draft, other);
	}

	static void RenderGeneralBasic(GeneralDraft& draft, GeneralEvents& events)
	{
		SectionHeader(IA(I18nKey.SettingsUI.Design.OperationModeSection).c_str());
		// 操作模式说明独立成蓝色信息卡；选择行保留完整操作空间。
		const std::vector<std::string> modeNames{
			IA(I18nKey.SettingsUI.Regular.SelectAndClickThrough.Combined),
			IA(I18nKey.SettingsUI.Regular.SelectAndClickThrough.Separate) };
		const std::string modeDescription = modeNames[0] + ": "
			+ SearchRows::SelectMode.Description() + "\n"
			+ modeNames[1] + ": " + IA(I18nKey.SettingsUI.Regular.SelectAndClickThrough.SeparateDescription) + "\n"
			+ IA(I18nKey.SettingsUI.Regular.SelectAndClickThrough.ClickThrough) + ": "
			+ IA(I18nKey.SettingsUI.Regular.SelectAndClickThrough.ClickThroughDescription);
		Notice("##operation-mode-notice", SearchRows::SelectMode.Title().c_str(),
			modeDescription.c_str());
		events.selectModeChanged = ComboRow(SearchRows::SelectMode.id, SearchRows::SelectMode.Title().c_str(),
			nullptr, "\ue443", draft.selectMode, modeNames);

		SectionHeader(IA(I18nKey.SettingsUI.Draw.Effect.N).c_str());
		{
			const std::vector<std::string> devices{
				IA(I18nKey.SettingsUI.Draw.Effect.Device.Touch),
				IA(I18nKey.SettingsUI.Draw.Effect.Device.MousePen) };
			const std::string deviceDescription = devices[0] + ": " + SearchRows::PaintDevice.Description()
				+ "\n" + devices[1] + ": " + IA(I18nKey.SettingsUI.Draw.Effect.Device.MousePenE);
			events.paintDeviceChanged = ComboRow(SearchRows::PaintDevice.id, SearchRows::PaintDevice.Title().c_str(),
				deviceDescription.c_str(), "\uf4c3", draft.paintDevice, devices);
		}

		SectionHeader(IA(I18nKey.SettingsUI.Regular.StartUp.N).c_str());
		events.startupChanged = ToggleRow(SearchRows::Startup.id, SearchRows::Startup.Title().c_str(),
			SearchRows::Startup.Description().c_str(), "\uf60e", draft.startup);
		events.allowMultipleInstancesChanged = ToggleRow(SearchRows::MultipleInstances.id,
			SearchRows::MultipleInstances.Title().c_str(),
			SearchRows::MultipleInstances.Description().c_str(), "\uf359", draft.allowMultipleInstances);

		SectionHeader(IA(I18nKey.SettingsUI.Design.SafetyRecoverySection).c_str());
		events.safetyModeChanged = ComboRow(SearchRows::SafetyMode.id, SearchRows::SafetyMode.Title().c_str(),
			SearchRows::SafetyMode.Description().c_str(), "\ue78f", draft.safetyMode,
			{ IA(I18nKey.SettingsUI.Regular.Tentative.SafeMode.Mode1), IA(I18nKey.SettingsUI.Regular.Tentative.SafeMode.Mode2),
			IA(I18nKey.SettingsUI.Regular.Tentative.SafeMode.Mode3) },
			IA(I18nKey.SettingsUI.Regular.Tentative.SafeMode.Note).c_str());
		events.crashRecoverInkChanged = ToggleRow(SearchRows::RecoverInk.id, SearchRows::RecoverInk.Title().c_str(),
			SearchRows::RecoverInk.Description().c_str(), "\uf13f", draft.crashRecoverInk);
	}

	// 外观·主题：主题与光源；透明度位于外观·样式底部，动画相关条目位于外观·动画子页。
	static void RenderAppearanceTheme(GeneralDraft& draft, GeneralEvents& events)
	{
		const std::vector<std::string> themeOptions{ IA(I18nKey.SettingsUI.Regular.Appearance.Theme.Dark),
			IA(I18nKey.SettingsUI.Regular.Appearance.Theme.Light) };

		SectionHeader(IA(I18nKey.SettingsUI.Design.ThemeSection).c_str());
		// 主栏主题只影响 UI3 Bar；设置窗口配色单独选择，与标题栏切换按钮共用同一偏好。
		events.themeModeChanged = ComboRow(SearchRows::BarTheme.id, SearchRows::BarTheme.Title().c_str(),
			SearchRows::BarTheme.Description().c_str(), "\uf2f5", draft.themeMode, themeOptions);
		events.settingThemeModeChanged = ComboRow(SearchRows::SettingTheme.id, SearchRows::SettingTheme.Title().c_str(),
			SearchRows::SettingTheme.Description().c_str(), "\uf592", draft.settingThemeMode, themeOptions);

		SectionHeader(IA(I18nKey.SettingsUI.Design.LightingSection).c_str());
		events.edgeLightingChanged = ToggleRow(SearchRows::EdgeLighting.id, SearchRows::EdgeLighting.Title().c_str(),
			SearchRows::EdgeLighting.Description().c_str(), "\uf8a1", draft.edgeLighting);
		if (ConditionalBlock block{"##edge-lighting-visibility", draft.edgeLighting}; block)
			events.dynamicEdgeLightingChanged = ToggleRow(SearchRows::DynamicEdgeLighting.id,
				SearchRows::DynamicEdgeLighting.Title().c_str(),
				SearchRows::DynamicEdgeLighting.Description().c_str(), "\uf8a1", draft.dynamicEdgeLighting);
	}

	// 外观·样式底部的透明度块：主栏常驻透明度与设置窗口背景动态模糊。
	static void RenderAppearanceOpacity(GeneralDraft& draft, GeneralEvents& events)
	{
		const float sliderWidth = ImGui::GetContentRegionAvail().x >= Pixels(740.0F) ? 240.0F : 196.0F;
		const float resetSliderWidth = sliderWidth + SliderResetExtraWidthDip;
		const std::string resetLabel = IA(I18nKey.SettingsUI.Regular.Appearance.ResetDefault);
		SectionHeader(IA(I18nKey.SettingsUI.Design.OpacitySection).c_str());
		// 只作用于常驻的主栏、主按钮与分页；弹出面板保持原透明度以保证可读。
		SettingRow(SearchRows::BackgroundOpacity.id, SearchRows::BackgroundOpacity.Title().c_str(),
			SearchRows::BackgroundOpacity.Description().c_str(), "\uf2f7", resetSliderWidth, 32.0F,
			[&](const LayoutRect& bounds) { events.backgroundOpacityChanged = SliderResetAction(bounds, draft.backgroundOpacity,
				0.30F, 1.00F, events.backgroundOpacityActive, events.backgroundOpacityReset, resetLabel.c_str()); });
		if (events.backgroundOpacityReset) draft.backgroundOpacity = draft.backgroundOpacityDefault;
		bool contentOpacityReset = false;
		SettingRow(SearchRows::ContentOpacity.id, SearchRows::ContentOpacity.Title().c_str(),
			SearchRows::ContentOpacity.Description().c_str(), "\uf462", resetSliderWidth, 32.0F,
			[&](const LayoutRect& bounds) { events.contentOpacityChanged = SliderResetAction(bounds, draft.contentOpacity,
				0.30F, 1.00F, events.contentOpacityActive, contentOpacityReset, resetLabel.c_str()); });
		if (contentOpacityReset) { draft.contentOpacity = 1.0F; events.contentOpacityChanged = true; }
		// 关闭后设置窗口改用不透明底色；不支持 accent 模糊的系统上档位无效果。
		events.settingBackdropBlurChanged = ComboRow(SearchRows::BackdropBlur.id,
			SearchRows::BackdropBlur.Title().c_str(),
			SearchRows::BackdropBlur.Description().c_str(), "\uf592", draft.settingBackdropBlur,
			{ IA(I18nKey.SettingsUI.Regular.Appearance.SettingBackdropBlur.Off),
			IA(I18nKey.SettingsUI.Regular.Appearance.SettingBackdropBlur.Standard),
			IA(I18nKey.SettingsUI.Regular.Appearance.SettingBackdropBlur.High) });
	}

	static void RenderAppearanceAnimation(GeneralDraft& draft, GeneralEvents& events)
	{
		SectionHeader(IA(I18nKey.SettingsUI.Design.AnimationSection).c_str());
		events.animationChanged = ToggleRow(SearchRows::Animation.id, SearchRows::Animation.Title().c_str(),
			SearchRows::Animation.Description().c_str(), "\uf605", draft.animation);
		if (events.animationChanged) ConfigureRowAnimations(0.0F, draft.animation, draft.animationRate);
		// 实验室的动画速度仅在启用动画时可见，入口与目标共用这一前提。
		if (draft.animation && NavigationRow("##related-animation", IA(I18nKey.SettingsUI.Related.Animation).c_str(), nullptr, "\ue9e0"))
			events.related = RelatedSetting::Animation;
		// 效果选择是加载动画卡片的内联下半区：关闭时随条件动画收起并保留偏好，选择仍由现有配置队列保存。
		const std::string startupEffectLabel = SearchRows::StartupEffect.Title();
		const std::vector<std::string> startupEffects{ IA(I18nKey.SettingsUI.Regular.StartUp.StartupEffect.Shimmer),
			IA(I18nKey.SettingsUI.Regular.StartUp.StartupEffect.Aurora),
			IA(I18nKey.SettingsUI.Regular.StartUp.StartupEffect.PixelAssembly) };
		const auto startupEffect = SearchRows::LocatedCombo(SearchRows::StartupEffect.id, startupEffectLabel.c_str(), draft.startupEffect,
			startupEffects, events.startupEffectChanged, "##startup-effect-visibility", draft.startupPreview);
		events.startupPreviewChanged = ToggleRow(SearchRows::StartupPreview.id,
			SearchRows::StartupPreview.Title().c_str(),
			SearchRows::StartupPreview.Description().c_str(), "\uf605", draft.startupPreview,
			IA(I18nKey.SettingsUI.Design.NextStartupRequired).c_str(), &startupEffect);
		events.settingEntryAnimationChanged = ComboRow(SearchRows::EntryAnimation.id,
			SearchRows::EntryAnimation.Title().c_str(),
			SearchRows::EntryAnimation.Description().c_str(), "\uf605", draft.settingEntryAnimation,
			{ IA(I18nKey.SettingsUI.Regular.StartUp.SettingEntryAnimation.Off),
			IA(I18nKey.SettingsUI.Regular.StartUp.SettingEntryAnimation.First),
			IA(I18nKey.SettingsUI.Regular.StartUp.SettingEntryAnimation.Always) });
	}

	static void RenderAppearanceStyle(GeneralDraft& draft, GeneralEvents& events)
	{
		// 外观·样式：主栏缩放在前，随后为主栏图标排列；启动与场景位置位于窗口与显示器·场景子页。
		const float sliderWidth = ImGui::GetContentRegionAvail().x >= Pixels(740.0F) ? 240.0F : 196.0F;
		const float resetSliderWidth = sliderWidth + SliderResetExtraWidthDip;
		const std::string resetLabel = IA(I18nKey.SettingsUI.Regular.Appearance.ResetDefault);
		SectionHeader(IA(I18nKey.SettingsUI.Design.ScalingSection).c_str());
		// 界面尺寸是缩放分区的首项，影响主栏与翻页控件；选项顺序与配置值一致：0=大尺寸，1=小尺寸。
		const std::vector<std::string> sizeOptions{ IA(I18nKey.SettingsUI.Regular.Appearance.UiSize.Large),
			IA(I18nKey.SettingsUI.Regular.Appearance.UiSize.Small) };
		events.sizeModeChanged = ComboRow(SearchRows::UiSize.id, SearchRows::UiSize.Title().c_str(),
			SearchRows::UiSize.Description().c_str(), "\uf58f", draft.sizeMode, sizeOptions);
		events.taskbarScaleBaseChanged = ComboRow(SearchRows::TaskbarScaleBase.id,
			SearchRows::TaskbarScaleBase.Title().c_str(),
			SearchRows::TaskbarScaleBase.Description().c_str(), "\ue05c", draft.taskbarScaleBase,
			{ IA(I18nKey.SettingsUI.Regular.Appearance.TaskbarScaleBase.Off),
			IA(I18nKey.SettingsUI.Regular.Appearance.TaskbarScaleBase.Base),
			IA(I18nKey.SettingsUI.Regular.Appearance.TaskbarScaleBase.Actual) });
		bool barZoomReset = false;
		SettingRow(SearchRows::BarZoom.id, SearchRows::BarZoom.Title().c_str(),
			SearchRows::BarZoom.Description().c_str(), "\uf58f", resetSliderWidth, 32.0F,
			[&](const LayoutRect& bounds) { events.barZoomChanged = SliderResetAction(bounds, draft.barZoom, 0.50F, 2.00F,
				events.barZoomActive, barZoomReset, resetLabel.c_str()); });
		if (barZoomReset) { draft.barZoom = 1.0F; events.barZoomChanged = true; }

		SectionHeader(IA(I18nKey.SettingsUI.Design.IconArrangementSection).c_str());
		const std::vector<std::string> layoutTitles{
			SearchRows::IconOrder.Title(),
			SearchRows::ExpansionDirection.Title() };
		const std::vector<std::vector<std::string>> layoutOptions{
			{ IA(I18nKey.SettingsUI.Regular.ToolbarIconOrder.FollowMainButton),
			IA(I18nKey.SettingsUI.Regular.ToolbarIconOrder.FollowMainButtonReverse),
			IA(I18nKey.SettingsUI.Regular.ToolbarIconOrder.LeftToRight),
			IA(I18nKey.SettingsUI.Regular.ToolbarIconOrder.RightToLeft) },
			{ IA(I18nKey.SettingsUI.Regular.ToolbarExpansionDirection.Centerline),
			IA(I18nKey.SettingsUI.Regular.ToolbarExpansionDirection.WhenSpaceInsufficient) } };
		events.iconOrderChanged = ComboRow(SearchRows::IconOrder.id, layoutTitles[0].c_str(), nullptr,
			"\uecd9", draft.iconOrder, layoutOptions[0]);
		events.expansionDirectionChanged = ComboRow(SearchRows::ExpansionDirection.id, layoutTitles[1].c_str(), nullptr,
			"\uecd9", draft.expansionDirection, layoutOptions[1]);
		if (NavigationRow("##related-layout", IA(I18nKey.SettingsUI.Related.Layout).c_str(), nullptr, "\uf56b"))
			events.related = RelatedSetting::Layout;
		RenderAppearanceOpacity(draft, events);

		SectionHeader(IA(I18nKey.SettingsUI.Related.Section).c_str());
		if (NavigationRow("##related-position", IA(I18nKey.SettingsUI.Related.Position).c_str(), nullptr, "\uf4f8"))
			events.related = RelatedSetting::Position;
		if (NavigationRow("##related-collapse", IA(I18nKey.SettingsUI.Related.Collapse).c_str(), nullptr, "\uf2a3"))
			events.related = RelatedSetting::Collapse;
	}

	static void RenderWindowDesktopScene(GeneralDraft& draft, GeneralEvents& events)
	{
		const auto& position = I18nKey.SettingsUI.Position;
		SectionHeader(IA(I18nKey.SettingsUI.Design.StartupSection).c_str());
		// 启动位置只保存下次启动的偏好，保持当前运行中的主栏位置；类型与位置是同一枚举的展示拆分。
		const auto placement = Inkeys::UI::NormalizeStartupPlacement(draft.startupPlacement);
		int placementType = Inkeys::UI::StartupPlacementType(placement);
		int placementPosition = Inkeys::UI::StartupPlacementPosition(placement);
		const std::vector<std::string> typeItems{ IA(position.TypeBottomBar), IA(position.TypeTopBar), IA(position.TypeFloating) };
		const std::vector<std::string> positionItems = placementType == 2
			? std::vector<std::string>{ IA(position.FloatBottomLeft), IA(position.FloatBottomRight), IA(position.FloatBottomCenter) }
			: std::vector<std::string>{ IA(position.ExpandRight), IA(position.ExpandLeft) };
		bool typeChanged = false, positionChanged = false;
		const std::string positionLabel = SearchRows::StartupPosition.Title();
		const std::string startupTitle = SearchRows::StartupPlacement.Title();
		const std::string startupDescription = SearchRows::StartupPlacement.Description();
		const std::string startupNote = IA(I18nKey.SettingsUI.Design.NextStartupRequired);
		float typeWidth = 160.0F;
		for (const auto& item : typeItems) typeWidth = (std::max)(typeWidth, ControlTextWidth(item.c_str()) / Pixels(1.0F) + 48.0F);
		const InlineRowContent positionContent = SearchRows::LocatedCombo(SearchRows::StartupPosition.id, positionLabel.c_str(),
			placementPosition, positionItems, positionChanged);
		SettingRow(SearchRows::StartupPlacement.id, startupTitle.c_str(), startupDescription.c_str(), "\uf4f8",
			(std::min)(320.0F, typeWidth), ControlHeight,
			[&](const LayoutRect&) { typeChanged = ComboBox("##select", &placementType, typeItems); },
			Card, Stroke, 0, IM_COL32_WHITE, false, startupNote.c_str(), true, &positionContent);
		if (typeChanged || positionChanged)
		{
			// 切换类型时位置回到该类型的首项，避免旧下标落到另一类选项上。
			if (typeChanged) placementPosition = 0;
			draft.startupPlacement = static_cast<int>(Inkeys::UI::StartupPlacementFromSelection(placementType, placementPosition));
			events.startupPlacementChanged = true;
		}
	}

	// 放映场景只渲染主栏进入放映时的行为；PPT 演示助手的控件设置由 Setting.cpp 紧随其后渲染。
	static void RenderWindowPresentationScene(GeneralDraft& draft, GeneralEvents& events)
	{
		const auto& position = I18nKey.SettingsUI.Position;
		// PPT 场景：复选框决定进入前的哪些主栏状态会自动变成居中底栏。
		const auto workspaceRow = [&](const char* id, const char* title, const char* description, const char* glyph,
			int& mask, int& direction, bool& maskChanged, bool& directionChanged)
		{
			const std::array<std::string, 4> labels{ IA(position.StateBottom), IA(position.StateBottomFolded),
				IA(position.StateFloating), IA(position.StateFloatingFolded) };
			const std::vector<std::string> directions{ IA(position.DirectionKeep), IA(position.ExpandRight), IA(position.ExpandLeft) };
			const std::string directionLabel = SearchRows::PptDirection.Title();
			float widest = 0;
			for (const auto& label : labels) widest = (std::max)(widest, ControlTextWidth(label.c_str()) + Pixels(32));
			const auto columnsFor = [&](float width) { return width >= (std::max)(Pixels(440), widest * 2 + Pixels(16)) ? 2 : 1; };
			InlineRowContent content;
			content.height = [&](float width) {
				const int rows = (4 + columnsFor(width) - 1) / columnsFor(width);
				return (rows + 1) * Pixels(ControlHeight) + rows * Pixels(ControlSpacing);
			};
			content.render = [&](const LayoutRect& bounds) {
				const int columns = columnsFor(bounds.Width());
				const float columnWidth = (bounds.Width() - Pixels(16) * (columns - 1)) / columns;
				const int rows = (4 + columns - 1) / columns;
				ImGui::PushID(id);
				for (int index = 0; index < 4; ++index)
				{
					ImGui::SetCursorScreenPos({ bounds.left + (index % columns) * (columnWidth + Pixels(16)),
						bounds.top + (index / columns) * Pixels(ControlHeight + ControlSpacing) });
					bool checked = (mask >> index) & 1;
					ImGui::PushID(index);
					if (Checkbox((labels[index] + "###state").c_str(), &checked))
					{
						mask = checked ? (mask | (1 << index)) : (mask & ~(1 << index));
						maskChanged = true;
					}
					ImGui::PopID();
				}
				const float top = bounds.top + rows * Pixels(ControlHeight + ControlSpacing);
				const auto combo = SearchRows::LocatedCombo(SearchRows::PptDirection.id, directionLabel.c_str(), direction, directions, directionChanged);
				combo.render({ bounds.left, top, bounds.right, top + Pixels(ControlHeight) });
				ImGui::PopID();
			};
			SettingRow(id, title, description, glyph, 0.0F, 0.0F, [](const LayoutRect&) {},
				Card, Stroke, 0, IM_COL32_WHITE, false, nullptr, true, &content);
		};
		SectionHeader(IA(position.PptSection).c_str());
		const std::string pptTitle = SearchRows::PptAutoDock.Title(), pptDescription = SearchRows::PptAutoDock.Description();
		workspaceRow(SearchRows::PptAutoDock.id, pptTitle.c_str(), pptDescription.c_str(), "\ue5f2",
			draft.pptDockMask, draft.pptDockDirection, events.pptDockMaskChanged, events.pptDockDirectionChanged);
	}

	static void RenderWindowBehavior(GeneralDraft& draft, GeneralEvents& events)
	{
		// 窗口行为在最前：右键关闭、桌面画布非全屏与置顶间隔；自动收起随后。
		SectionHeader(IA(I18nKey.SettingsUI.Design.WindowBehaviorSection).c_str());
		events.rightClickCloseChanged = ToggleRow(SearchRows::RightClickClose.id, SearchRows::RightClickClose.Title().c_str(),
			SearchRows::RightClickClose.Description().c_str(), "\ueefb", draft.rightClickClose);
		events.desktopCanvasNonFullscreenChanged = ToggleRow(SearchRows::DesktopCanvas.id,
			SearchRows::DesktopCanvas.Title().c_str(),
			SearchRows::DesktopCanvas.Description().c_str(), "\uf15f",
			draft.desktopCanvasNonFullscreen);
		events.topIntervalChanged = ComboRow(SearchRows::TopInterval.id, SearchRows::TopInterval.Title().c_str(),
			SearchRows::TopInterval.Description().c_str(), "\ued88", draft.topInterval,
			{ IA(I18nKey.SettingsUI.Regular.Behavior.TopWindow.K_100ms), IA(I18nKey.SettingsUI.Regular.Behavior.TopWindow.K_500ms),
			IA(I18nKey.SettingsUI.Regular.Behavior.TopWindow.K_1s), IA(I18nKey.SettingsUI.Regular.Behavior.TopWindow.K_3s),
			IA(I18nKey.SettingsUI.Regular.Behavior.TopWindow.K_5s), IA(I18nKey.SettingsUI.Regular.Behavior.TopWindow.K_10s),
			IA(I18nKey.SettingsUI.Regular.Behavior.TopWindow.K_30s) });
		if (NavigationRow("##related-super-top", IA(I18nKey.SettingsUI.Related.SuperTop).c_str(), nullptr, "\uf601"))
			events.related = RelatedSetting::SuperTop;

		SectionHeader(IA(I18nKey.SettingsUI.Regular.AutoCollapse.N).c_str());
		constexpr std::array collapseRows{ SearchRows::CollapseDrawing, SearchRows::CollapseErasing,
			SearchRows::CollapseDragging, SearchRows::CollapseOutsideClick };
		const std::vector<std::string> collapseOptions{ IA(I18nKey.SettingsUI.Regular.AutoCollapse.Off),
			IA(I18nKey.SettingsUI.Regular.AutoCollapse.NonBottom), IA(I18nKey.SettingsUI.Regular.AutoCollapse.Always) };
		for (int item = 0; item < 4; ++item)
			events.autoCollapseChanged[item] = ComboRow(collapseRows[item].id, collapseRows[item].Title().c_str(),
				nullptr, "\uf2a3", draft.autoCollapse[item], collapseOptions);

		SectionHeader(IA(I18nKey.SettingsUI.Regular.Stow.N).c_str());
		events.barStowChanged[0] = ToggleRow(SearchRows::StowEnable.id, SearchRows::StowEnable.Title().c_str(),
			SearchRows::StowEnable.Description().c_str(), "\uf2a3", draft.barStow[0]);
		// 依赖项随总开关显隐，隐藏时保留各自的值。
		if (ConditionalBlock block{ "##bar-stow-visibility", draft.barStow[0] }; block)
		{
			const std::string leaveTitle = SearchRows::StowHoverLeave.Title(), leaveDescription = SearchRows::StowHoverLeave.Description();
			auto leave = InlineToggle(SearchRows::StowHoverLeave.id, leaveTitle.c_str(), leaveDescription.c_str(), nullptr,
				draft.barStow[2], events.barStowChanged[2], "##bar-stow-hover-visibility", draft.barStow[1]);
			leave.render = [render = std::move(leave.render)](const LayoutRect& bounds) {
				render(bounds);
				LocateRow(SearchRows::StowHoverLeave.id, { bounds.left, bounds.top }, { bounds.right, bounds.bottom });
			};
			events.barStowChanged[1] = ToggleRow(SearchRows::StowHover.id, SearchRows::StowHover.Title().c_str(),
				SearchRows::StowHover.Description().c_str(), "\ue443", draft.barStow[1], nullptr, &leave);
			events.barStowChanged[3] = ToggleRow(SearchRows::StowStroke.id, SearchRows::StowStroke.Title().c_str(),
				SearchRows::StowStroke.Description().c_str(), "\ue8d7", draft.barStow[3]);
		}
	}

	static void RenderStatusIndicator(GeneralDraft& draft, GeneralEvents& events)
	{
		const auto& keys = I18nKey.SettingsUI.StatusIndicator;
		Notice("##status-indicator-notice", IA(keys.N).c_str(), IA(keys.E).c_str());
		events.statusIndicatorChanged = ToggleRow(SearchRows::StatusIndicator.id, SearchRows::StatusIndicator.Title().c_str(),
			SearchRows::StatusIndicator.Description().c_str(), "\uf114", draft.statusIndicator);
		// 显示条件只跟随本帧总开关；隐藏时保留各类勾选值。
		if (ConditionalBlock block{ "##status-indicator-types-visibility", draft.statusIndicator }; block)
		{
			CheckboxGroup(SearchRows::IndicatorTypes.id, SearchRows::IndicatorTypes.Title().c_str(), "\uf378", {
				{ IA(keys.TypeSlideshow), &draft.statusIndicatorTypes[0], &events.statusIndicatorTypesChanged[0] },
				{ IA(keys.TypeSuperTop), &draft.statusIndicatorTypes[1], &events.statusIndicatorTypesChanged[1] },
				{ IA(keys.TypeNewVersion), &draft.statusIndicatorTypes[2], &events.statusIndicatorTypesChanged[2] } });
			SearchRows::LocateCard(SearchRows::IndicatorTypes);
		}
	}

	static void RenderKeyShortcuts(GeneralDraft& draft, GeneralEvents& events)
	{
		Notice("##hotkey-notice", IA(I18nKey.SettingsUI.HotKey.N).c_str(), IA(I18nKey.SettingsUI.HotKey.E).c_str());
		if (ConditionalBlock block{"##hotkey-status-visibility",
			!draft.shortcutGlobalStatus.empty() || !draft.shortcutHookStatus.empty()}; block)
		{
			Notice("##hotkey-status", block.RetainText("title", draft.shortcutGlobalStatus.c_str()),
				block.RetainText("description", draft.shortcutHookStatus.c_str()),
				draft.shortcutStatusWarning ? ImFluentInfoSeverity_Warning : ImFluentInfoSeverity_Informational);
		}
		constexpr std::array shortcutRows{ SearchRows::ShortcutToggleAnnotation, SearchRows::ShortcutUndo,
			SearchRows::ShortcutRedoY, SearchRows::ShortcutRedoShiftZ, SearchRows::ShortcutClear, SearchRows::ShortcutFreeze };
		for (int item = 0; item < 6; ++item)
		{
			if (item == 0) SectionHeader(IA(I18nKey.SettingsUI.Design.ShortcutGlobalSection).c_str());
			else if (item == 1) SectionHeader(IA(I18nKey.SettingsUI.Design.ShortcutEditingSection).c_str());
			else if (item == 5) SectionHeader(IA(I18nKey.SettingsUI.Design.ShortcutAuxiliarySection).c_str());
			ImGui::PushID(item);
			const std::string shortcutTitle = shortcutRows[item].Title() + "  (" + FixedShortcutLabels[item] + ")";
			const auto origin = ImGui::GetCursorScreenPos();
			events.shortcutsChanged[item] = ToggleRow(shortcutRows[item].LocalId(), shortcutTitle.c_str(),
				shortcutRows[item].Description().c_str(), "\uf4b8", draft.shortcuts[item],
				item == 5 ? IA(I18nKey.SettingsUI.HotKey.FreezeNote).c_str() : nullptr);
			shortcutRows[item].LocateScoped(origin);
			ImGui::PopID();
		}
	}

	static void RenderDesktopShortcuts(GeneralDraft& draft, GeneralEvents& events)
	{
		using namespace Business::DesktopShortcut;
		const auto& keys = I18nKey.SettingsUI.DesktopShortcut;
		// 两类使用相同控件/动画，只以稳定 ID 与独立草稿区分。
		struct ShortcutRows
		{
			const char* nameId;
			SearchRows::Row create, correct, autoCreate;
		};
		auto renderCategory = [&](DesktopShortcutDraft& shortcut, const DesktopShortcutDraft& other,
			const char* title, const ShortcutRows& rows, bool& nameCommitted, bool& presetChanged,
			bool& createRequested, bool& correctChanged, bool& createChanged)
		{
			const auto valid = [&] { return IsDesktopShortcutDraftValid(shortcut, other); };
			const auto error = [&] { return IA(DesktopShortcutDraftNamesCollide(shortcut, other) ? keys.NameConflict : keys.InvalidName); };
			const int custom = CustomPreset(shortcut.names.kind);
			SectionHeader(IA(title).c_str());
			const std::string create = IA(I18nKey.Operate.Create), invalidName = error();
			InlineRowContent inlineName;
			inlineName.height = [&](float width) {
				return Pixels(ControlHeight) + (valid() ? 0.0F : Pixels(8) + (std::max)(Pixels(20),
					TextHeight(invalidName.c_str(), (std::max)(1.0F, width - Pixels(24)), ImFluentTextStyle_Caption)));
			};
			inlineName.render = [&](const LayoutRect& bounds) {
				ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 0, 0 });
				// 透明 child 只承载控件和输入；外框与分隔线由上方 SettingRow 统一绘制。
				if (ImGui::BeginChild(rows.nameId, { bounds.Width(), bounds.Height() },
					ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
				{
					const auto origin = ImGui::GetCursorScreenPos();
					const float innerWidth = ImGui::GetContentRegionAvail().x;
					const float gap = Pixels(ControlSpacing);
					const float comboWidth = (std::min)(Pixels(300), (std::max)(1.0F, (innerWidth - gap) * .55F));
					const float leftWidth = (std::max)(1.0F, innerWidth - comboWidth - gap);
					std::vector<std::string> names;
					for (int index = 0; index < PresetCount(shortcut.names.kind, shortcut.names.simplifiedChinese); ++index)
					{
						const int preset = PresetForIndex(index, shortcut.names.simplifiedChinese, shortcut.names.kind);
						names.push_back(preset == custom ? IA(keys.CustomName) : utf16ToUtf8(shortcut.names.presets[preset]));
					}
					if (shortcut.preset == custom)
					{
						ImGui::SetNextItemWidth(leftWidth);
						nameCommitted = TextBox("##desktop-shortcut-custom", shortcut.customName,
							IA(keys.CustomHint).c_str(), ImGuiInputTextFlags_EnterReturnsTrue);
						nameCommitted |= ImGui::IsItemDeactivatedAfterEdit();
					}
					else TextAt(IA(keys.NameLabel).c_str(), { origin.x, origin.y + Pixels(5) }, leftWidth);
					ImGui::SetCursorScreenPos({ origin.x + innerWidth - comboWidth, origin.y });
					ImGui::SetNextItemWidth(comboWidth);
					int index = IndexForPreset(shortcut.preset, shortcut.names.simplifiedChinese, shortcut.names.kind);
					const auto previous = ResolveName(shortcut.preset, utf8ToUtf16(shortcut.customName), shortcut.names);
					if (ComboBox("##desktop-shortcut-preset", &index, names, &shortcut.namePopup, I18n::revision()))
					{
						shortcut.preset = PresetForIndex(index, shortcut.names.simplifiedChinese, shortcut.names.kind);
						// 从预设进入自定义时使用当时的显示名；重开已保存的自定义不走此分支。
						if (shortcut.preset == custom) shortcut.customName = utf16ToUtf8(previous);
						presetChanged = true;
					}
					ImGui::SetCursorScreenPos(origin); ImGui::Dummy({ innerWidth, Pixels(ControlHeight) });
					if (!valid()) InfoText(error().c_str());
				}
				ImGui::EndChild(); ImGui::PopStyleVar();
			};
			SettingRow(rows.create.id, rows.create.Title().c_str(),
				rows.create.Description().c_str(), "\uf4e4", ButtonWidth(create.c_str()), ControlHeight,
				[&](const LayoutRect& bounds) {
					ImGui::PushID("create"); ImFluent::BeginDisabled(!valid());
					createRequested = Button((create + "###button").c_str(), { bounds.Width(), bounds.Height() });
					ImFluent::EndDisabled(); ImGui::PopID();
				}, Card, Stroke, 0, IM_COL32_WHITE, false, nullptr, true, &inlineName);
			correctChanged = ToggleRow(rows.correct.id, rows.correct.Title().c_str(),
				rows.correct.Description().c_str(), "\uf4e4", shortcut.correct);
			createChanged = ToggleRow(rows.autoCreate.id, rows.autoCreate.Title().c_str(),
				rows.autoCreate.Description().c_str(), "\uf4e4", shortcut.create);
			if (!valid()) { createRequested = false; nameCommitted = false; }
		};
		renderCategory(draft.desktopShortcut, draft.whiteboardShortcut, keys.ApplicationSection,
			{ "##desktop-shortcut-name", SearchRows::DesktopCreate, SearchRows::DesktopCorrect, SearchRows::DesktopAutoCreate },
			events.desktopNameCommitted, events.desktopNamePresetChanged, events.createShortcut, events.desktopCorrectChanged, events.desktopCreateChanged);
		renderCategory(draft.whiteboardShortcut, draft.desktopShortcut, keys.WhiteboardSection,
			{ "##whiteboard-shortcut-name", SearchRows::WhiteboardCreate, SearchRows::WhiteboardCorrect, SearchRows::WhiteboardAutoCreate },
			events.whiteboardNameCommitted, events.whiteboardNamePresetChanged, events.createWhiteboardShortcut, events.whiteboardCorrectChanged, events.whiteboardCreateChanged);
	}

	// 自定义上限只接受 1..maximum 的纯数字（允许首尾空白）；符号、小数、空串与越界都视为非法。
	static bool ParseLogLimit(const std::string& text, int maximum, int& value)
	{
		const size_t begin = text.find_first_not_of(" \t"), end = text.find_last_not_of(" \t");
		if (begin == std::string::npos) return false;
		long long parsed = 0;
		for (size_t index = begin; index <= end; ++index)
		{
			if (text[index] < '0' || text[index] > '9') return false;
			parsed = parsed * 10 + (text[index] - '0');
			if (parsed > maximum) return false;
		}
		if (parsed < 1) return false;
		value = static_cast<int>(parsed);
		return true;
	}

	// 预设下拉 + “自定义”内联输入。选中自定义只展开输入框；回车或失焦时校验，
	// 合法才改 value 并返回 true，非法则恢复修改前的值（原值为预设时同时退回该预设）。
	static bool LogLimitRow(const char* id, const char* title, const char* description, const char* glyph,
		LogLimitDraft& draft, const std::vector<int>& presets, const std::vector<std::string>& items,
		const char* customLabel, int maximum)
	{
		const auto textFor = [](int value) { return value > 0 ? std::to_string(value) : std::string(); };
		const auto presetIt = std::find(presets.begin(), presets.end(), draft.value);
		// 已保存值不属于任何预设时恒显示自定义。
		if (presetIt == presets.end() && !draft.custom) { draft.custom = true; draft.text = textFor(draft.value); }
		const int customIndex = static_cast<int>(presets.size());
		int index = draft.custom ? customIndex : static_cast<int>(presetIt - presets.begin());
		float comboWidth = 160.0F;
		for (const auto& item : items)
			comboWidth = (std::max)(comboWidth, ControlTextWidth(item.c_str()) / Pixels(1.0F) + 48.0F);
		bool comboChanged = false, committed = false;
		InlineRowContent custom;
		custom.visibilityId = "##custom-visibility"; custom.visible = draft.custom;
		custom.height = [](float) { return Pixels(ControlHeight); };
		custom.render = [&](const LayoutRect& bounds)
		{
			const float width = (std::min)(Pixels(160.0F), (std::max)(1.0F, bounds.Width() * 0.6F));
			const float labelWidth = (std::max)(1.0F, bounds.Width() - width - Pixels(ControlSpacing));
			ImGui::PushID("custom");
			// 与 SettingRow 同一提交标记，内联项也可按稳定 ID 判断本帧是否真实提交。
			ImGui::GetStateStorage()->SetInt(ImGui::GetID("##description-frame"), ImGui::GetFrameCount());
			TextAt(customLabel, { bounds.left, bounds.top + (Pixels(ControlHeight) - TextHeight(customLabel, labelWidth)) * 0.5F }, labelWidth);
			ImFluent::BeginDisabled(!custom.visible); // 收起动画期间保留显示但不可交互。
			ImGui::SetCursorScreenPos({ bounds.right - width, bounds.top });
			ImGui::SetNextItemWidth(width);
			const bool entered = TextBox("##value", draft.text, nullptr,
				ImGuiInputTextFlags_CharsDecimal | ImGuiInputTextFlags_EnterReturnsTrue);
			committed = entered || ImGui::IsItemDeactivated();
			ImFluent::EndDisabled();
			ImGui::PopID();
		};
		SettingRow(id, title, description, glyph, (std::min)(320.0F, comboWidth), ControlHeight,
			[&](const LayoutRect&) { comboChanged = ComboBox("##select", &index, items); },
			Card, Stroke, 0, IM_COL32_WHITE, false, nullptr, true, &custom);

		bool changed = false;
		if (comboChanged)
		{
			if (index == customIndex)
			{
				// 进入自定义时以当前值预填，尚未提交前不改配置。
				if (!draft.custom) { draft.custom = true; draft.text = textFor(draft.value); }
			}
			else if (index >= 0 && index < customIndex)
			{
				draft.custom = false;
				if (presets[static_cast<size_t>(index)] != draft.value) { draft.value = presets[static_cast<size_t>(index)]; changed = true; }
			}
		}
		else if (committed && draft.custom)
		{
			int parsed = 0;
			if (ParseLogLimit(draft.text, maximum, parsed))
			{
				changed = parsed != draft.value;
				draft.value = parsed;
				draft.text = textFor(parsed);
			}
			else
			{
				draft.text = textFor(draft.value);
				if (std::find(presets.begin(), presets.end(), draft.value) != presets.end()) draft.custom = false;
			}
		}
		return changed;
	}

	static void RenderLogs(GeneralDraft& draft, GeneralEvents& events)
	{
		const auto& keys = I18nKey.SettingsUI.Logs;
		SectionHeader(IA(keys.OutputSection).c_str());
		events.logThresholdChanged = ComboRow(SearchRows::LogThreshold.id, SearchRows::LogThreshold.Title().c_str(),
			SearchRows::LogThreshold.Description().c_str(), "\ue9e0",
			draft.logThreshold, { IA(keys.Level.Debug), IA(keys.Level.Info), IA(keys.Level.Warn), IA(keys.Level.Error), IA(keys.Level.Off) });
		events.openLogFolder = ButtonRow(SearchRows::LogFolder.id, SearchRows::LogFolder.Title().c_str(),
			SearchRows::LogFolder.Description().c_str(), "\uf42e",
			IA(keys.Folder.Button).c_str());

		SectionHeader(IA(keys.CleanSection).c_str());
		// 0 = 永不清理 / 无限制；选项顺序与 presets 一一对应，末项为“自定义”。
		events.logRetentionChanged = LogLimitRow(SearchRows::LogRetention.id, SearchRows::LogRetention.Title().c_str(),
			SearchRows::LogRetention.Description().c_str(), "\uf47e",
			draft.logRetention, { 1, 3, 7, 14, 30, 0 },
			{ IA(keys.Retention.K_1d), IA(keys.Retention.K_3d), IA(keys.Retention.K_7d), IA(keys.Retention.K_14d),
			IA(keys.Retention.K_30d), IA(keys.Retention.Never), IA(keys.Custom) },
			IA(keys.Retention.CustomLabel).c_str(), 3650);
		events.logMaxSizeChanged = LogLimitRow(SearchRows::LogMaxSize.id, SearchRows::LogMaxSize.Title().c_str(),
			SearchRows::LogMaxSize.Description().c_str(), "\uf34c",
			draft.logMaxSize, { 50, 100, 200, 500, 1024, 0 },
			{ "50 MB", "100 MB", "200 MB", "500 MB", "1024 MB", IA(keys.MaxSize.Unlimited), IA(keys.Custom) },
			IA(keys.MaxSize.CustomLabel).c_str(), 102400);
	}

	// 档位行内联的一行容量：非“自定义”只显示当前档位的实际容量文字；“自定义”显示输入框，单位跟在框后。
	static bool CanvasCacheSizeLine(const char* id, const char* title, const char* unit, int& value, int displayValue,
		int minimum, int maximum, bool editable, const LayoutRect& bounds)
	{
		ImGui::PushID(id);
		// 与 SettingRow 同一提交标记，内联项也可按稳定 ID 判断本帧是否真实提交。
		ImGui::GetStateStorage()->SetInt(ImGui::GetID("##description-frame"), ImGui::GetFrameCount());
		const float height = Pixels(ControlHeight);
		const float boxWidth = Pixels(112.0F), gap = Pixels(8.0F);
		const auto centered = [&](const char* text, float width) { return bounds.top + (height - TextHeight(text, width)) * 0.5F; };
		const float unitWidth = TextWidth(unit);
		const std::string valueText = std::to_string(displayValue) + " " + unit;
		const float valueWidth = editable ? boxWidth + gap + unitWidth : TextWidth(valueText.c_str());
		const float titleWidth = (std::max)(1.0F, bounds.Width() - valueWidth - Pixels(ControlSpacing));
		TextAt(title, { bounds.left, centered(title, titleWidth) }, titleWidth);
		bool changed = false;
		if (!editable)
			TextAt(valueText.c_str(), { bounds.right - valueWidth, centered(valueText.c_str(), valueWidth) }, valueWidth,
				ImFluentTextStyle_Body, TextSecondary);
		else
		{
			ImGui::SetCursorScreenPos({ bounds.right - valueWidth, bounds.top });
			ImGui::SetNextItemWidth(boxWidth);
			// 编辑中的文本由 ImGui 持有，提交前保留上一次保存的容量。
			auto text = std::to_string(value);
			const bool entered = TextBox("##value", text, nullptr,
				ImGuiInputTextFlags_CharsDecimal | ImGuiInputTextFlags_EnterReturnsTrue);
			const bool committed = entered || ImGui::IsItemDeactivatedAfterEdit();
			TextAt(unit, { bounds.right - unitWidth, centered(unit, unitWidth) }, unitWidth);
			int parsed = 0;
			const char* end = text.data() + text.size();
			const auto result = committed ? std::from_chars(text.data(), end, parsed) : std::from_chars_result{};
			if (committed && result.ptr == end && result.ec != std::errc::invalid_argument)
			{
				// 粘贴超宽整数时也按方向钳制，避免窄化后写入错误容量。
				const int next = result.ec == std::errc::result_out_of_range
					? (text.front() == '-' ? minimum : maximum) : std::clamp(parsed, minimum, maximum);
				changed = next != value;
				value = next;
			}
		}
		LocateRow(id, { bounds.left, bounds.top }, { bounds.right, bounds.bottom });
		ImGui::PopID();
		return changed;
	}

	bool RenderCanvasCache(CanvasCacheDraft& draft)
	{
		using Limits = Inkeys::CanvasCacheCustomLimits;
		const auto& keys = I18nKey.SettingsUI.Storage;
		SectionHeader(IA(keys.CacheSection).c_str());
		const std::vector<std::string> tiers{ IA(keys.Tier.Auto), IA(keys.Tier.Low), IA(keys.Tier.Medium),
			IA(keys.Tier.High), IA(keys.Tier.Custom) };
		const std::string unit = IA(keys.Unit), undoTitle = SearchRows::CacheUndo.Title(), compositionTitle = SearchRows::CacheComposition.Title();
		float comboWidth = 160.0F;
		for (const auto& item : tiers)
			comboWidth = (std::max)(comboWidth, ControlTextWidth(item.c_str()) / Pixels(1.0F) + 48.0F);
		bool changed = false;
		// 两行容量常驻在档位行内，切换档位只换显示方式，不改变行高。
		InlineRowContent sizes;
		sizes.height = [](float) { return Pixels(ControlHeight) * 2.0F + Pixels(ControlSpacing); };
		sizes.render = [&](const LayoutRect& bounds)
		{
			// 档位下拉先于内联区渲染，本帧切到“自定义”即可编辑。
			const bool editable = draft.tier == static_cast<int>(Inkeys::CanvasCacheTier::Custom);
			const float step = Pixels(ControlHeight + ControlSpacing);
			changed |= CanvasCacheSizeLine(SearchRows::CacheUndo.id, undoTitle.c_str(), unit.c_str(), draft.customUndoMB,
				draft.displayUndoMB, Limits::UndoMinMB, Limits::UndoMaxMB, editable,
				{ bounds.left, bounds.top, bounds.right, bounds.top + Pixels(ControlHeight) });
			changed |= CanvasCacheSizeLine(SearchRows::CacheComposition.id, compositionTitle.c_str(), unit.c_str(), draft.customCompositionMB,
				draft.displayCompositionMB, Limits::CompositionMinMB, Limits::CompositionMaxMB, editable,
				{ bounds.left, bounds.top + step, bounds.right, bounds.top + step + Pixels(ControlHeight) });
		};
		SettingRow(SearchRows::CacheTier.id, SearchRows::CacheTier.Title().c_str(),
			SearchRows::CacheTier.Description().c_str(), "\ue6e3", (std::min)(320.0F, comboWidth), ControlHeight,
			[&](const LayoutRect&) { changed |= ComboBox("##select", &draft.tier, tiers); },
			Card, Stroke, 0, IM_COL32_WHITE, false, nullptr, true, &sizes);
		return changed;
	}

	// 显示器页：顶部提示多显示器绘图暂不支持，随后每台显示器一张只读信息卡。
	static void RenderWindowDisplay()
	{
		const auto& keys = I18nKey.SettingsUI.Monitor;
		Notice("##multi-monitor-notice", IA(keys.MultiMonitorNotice.N).c_str(), IA(keys.MultiMonitorNotice.E).c_str());
		SectionHeader(IA(keys.Section).c_str());
		// 快照是显示模块的只读缓存，设置帧内不枚举 Shell/EDID；显示器变化后下一帧随新快照刷新。
		const auto snapshot = Inkeys::Display::GetSnapshot();
		if (!snapshot || snapshot->monitors.empty())
		{
			Text(IA(keys.SnapshotUnavailable).c_str(), ImFluentTextStyle_Body, TextSecondary);
			return;
		}
		const std::array<std::string, 5> labels{ IA(keys.Name), IA(keys.WindowsName), IA(keys.Resolution),
			IA(keys.Dpi), IA(keys.PhysicalSize) };
		const float width = ImGui::GetContentRegionAvail().x;
		const float padding = Pixels(ImFluent::GetStyle().CardPadding);
		const float innerWidth = (std::max)(1.0F, width - padding * 2.0F);
		const float columnGap = Pixels(24.0F), titleGap = Pixels(8.0F), lineGap = Pixels(4.0F);
		// 所有卡片共用同一标签列宽，窄窗口时限制在内宽一半以内，过长标签自行换行。
		float labelWidth = 0.0F;
		for (const auto& label : labels) labelWidth = (std::max)(labelWidth, TextWidth(label.c_str()));
		labelWidth = (std::min)(std::ceil(labelWidth), innerWidth * 0.5F);
		const float valueWidth = (std::max)(1.0F, innerWidth - labelWidth - columnGap);
		for (std::size_t index = 0; index < snapshot->monitors.size(); ++index)
		{
			const auto& monitor = snapshot->monitors[index];
			const Inkeys::Display::ActiveDisplayTargetInfo* target = nullptr;
			if (monitor.targetIndex && *monitor.targetIndex < snapshot->activeTargets.size())
				target = &snapshot->activeTargets[*monitor.targetIndex];
			const std::size_t number = index + 1;
			std::string title;
			try { title = std::vformat(IA(monitor.primary ? keys.PrimaryTitle : keys.Title), std::make_format_args(number)); }
			catch (const std::format_error&) { title = std::to_string(number); }
			// 设备名形如 \\.\DISPLAY1，只保留 DISPLAY 起的部分，与调试页一致。
			std::wstring windowsName = monitor.deviceName;
			if (const auto position = windowsName.find(L"DISPLAY"); position != std::wstring::npos) windowsName.erase(0, position);
			const std::array<std::string, 5> values{
				target && !target->monitorFriendlyName.empty() ? utf16ToUtf8(target->monitorFriendlyName) : IA(keys.UnknownName),
				utf16ToUtf8(windowsName),
				std::format("{} × {} px", monitor.pixelWidth, monitor.pixelHeight),
				std::format("{} × {}", monitor.effectiveDpiX, monitor.effectiveDpiY),
				monitor.physicalSize.available
					? std::format("{} × {} cm", monitor.physicalSize.widthCm, monitor.physicalSize.heightCm) : IA(keys.Unavailable) };
			// 先按本帧宽度测出每行高度，整卡一次定高，长名称换行交给页面滚动。
			const float titleHeight = TextHeight(title.c_str(), innerWidth, ImFluentTextStyle_BodyStrong);
			std::array<float, 5> rowHeights{};
			float contentHeight = titleHeight + titleGap;
			for (std::size_t row = 0; row < labels.size(); ++row)
			{
				rowHeights[row] = (std::max)(TextHeight(labels[row].c_str(), labelWidth), TextHeight(values[row].c_str(), valueWidth));
				contentHeight += rowHeights[row] + (row + 1 < labels.size() ? lineGap : 0.0F);
			}
			const float height = std::ceil(contentHeight + padding * 2.0F);
			ImGui::PushID(static_cast<int>(index));
			ImGui::SetNextWindowSizeConstraints({ 0.0F, height }, { FLT_MAX, height });
			ImGui::SetNextWindowContentSize({ 0.0F, contentHeight });
			if (BeginCard("##monitor-card", { width, height }))
			{
				const auto origin = ImGui::GetCursorScreenPos();
				float y = origin.y;
				TextAt(title.c_str(), { origin.x, y }, innerWidth, ImFluentTextStyle_BodyStrong);
				y += titleHeight + titleGap;
				for (std::size_t row = 0; row < labels.size(); ++row)
				{
					TextAt(labels[row].c_str(), { origin.x, y }, labelWidth, ImFluentTextStyle_Body, TextSecondary);
					TextAt(values[row].c_str(), { origin.x + labelWidth + columnGap, y }, valueWidth);
					y += rowHeights[row] + lineGap;
				}
				ImGui::Dummy({ innerWidth, contentHeight });
			}
			EndCard();
			ImGui::PopID();
		}
	}

	GeneralEvents RenderGeneral(GeneralDraft& draft, NavigationDestination destination)
	{
		GeneralEvents events;
		destination = NormalizeDestination(destination);
		// 配置页由原配置保存业务分支承载，避免在此重复提交标题或控件。
		if (destination.section == Section::LogsConfiguration) return events;
		// 页标题与侧栏项共用同一份导航表文案，保证两处一致。
		const int childIndex = NavigationChildIndex(destination.page, destination.section);
		const char* title = childIndex >= 0 ? NavigationChildren(destination.page)[static_cast<size_t>(childIndex)].labelKey
			: I18nKey.SettingsUI.Design.NavKeysShortcuts;
		PageHeader(IA(title).c_str());
		// 仅渲染当前页；未显示字段继续使用同一草稿，不触发写回或重置。
		switch (destination.section)
		{
		case Section::Basic: RenderGeneralBasic(draft, events); break;
		case Section::AppearanceStyle: RenderAppearanceStyle(draft, events); break;
		case Section::AppearanceTheme: RenderAppearanceTheme(draft, events); break;
		case Section::AppearanceAnimation: RenderAppearanceAnimation(draft, events); break;
		case Section::StatusIndicator: RenderStatusIndicator(draft, events); break;
		case Section::DesktopShortcuts: RenderDesktopShortcuts(draft, events); break;
		case Section::WindowDesktopScene: RenderWindowDesktopScene(draft, events); break;
		case Section::WindowPresentationScene: RenderWindowPresentationScene(draft, events); break;
		case Section::WindowBehavior: RenderWindowBehavior(draft, events); break;
		case Section::LogsLog: RenderLogs(draft, events); break;
		case Section::WindowDisplay: RenderWindowDisplay(); break;
		default:
			if (destination.page == PageId::Keys) RenderKeyShortcuts(draft, events);
			break;
		}
		return events;
	}

	HomeAction RenderHome(const HomeContent& content, HomeMotionState* motion)
	{
		HomeAction action = HomeAction::None;
		const auto& palette = GetPalette();
		PageBlockScope heroMotion("##home-hero-motion");
		PageHeader(IA(I18nKey.SettingsUI.Home.N).c_str(), IA(I18nKey.SettingsUI.Design.HomeWelcome).c_str());
		ImGui::SetCursorPosY(ImGui::GetCursorPosY() + Pixels(20.0F));
		const ImVec2 heroOrigin = ImGui::GetCursorScreenPos();
		const float width = ImGui::GetContentRegionAvail().x;
		const float inset = Pixels(width >= Pixels(700.0F) ? 28.0F : 20.0F);
		const float copyWidth = (std::max)(1.0F, width - inset*2);
		const float brandWidth = (std::min)(copyWidth*.8F, Pixels(520));
		const float brandHeight = HomeBrand::Height(brandWidth);
		const std::string heroTitle = IA(I18nKey.SettingsUI.Design.HeroTitle);
		const std::string heroDescription = IA(I18nKey.SettingsUI.Design.HeroDescription);
		const std::string slogan=heroTitle+IA(I18nKey.SettingsUI.Design.HeroJoin)+heroDescription;
		const bool oneLine=TextWidth(slogan.c_str())<=copyWidth;
		const auto first=MeasureInline({{oneLine ? slogan : heroTitle}},copyWidth,ImFluentTextStyle_Body,true);
		const auto second=MeasureInline({{oneLine ? "" : heroDescription}},copyWidth,ImFluentTextStyle_Body,true);
		const std::string openTitle=IA(I18nKey.SettingsUI.Design.HomeOpenSourceTitle);
		const auto openCopy=MeasureInline({{openTitle}},copyWidth,ImFluentTextStyle_BodyStrong,true,16,22);
		const auto repositories=MeasureInline({{IA(I18nKey.SettingsUI.Design.HomeRepositoryPrefix)},
			{SearchRows::HomeGitHub.Title(),HomeAction::GitHub},
			{IA(I18nKey.SettingsUI.Design.HomeRepositoryJoin)},
			{SearchRows::HomeGitCode.Title(),HomeAction::GitCode},
			{IA(I18nKey.SettingsUI.Design.HomeRepositorySuffix)}},copyWidth,ImFluentTextStyle_Caption,true);
		const std::string star=SearchRows::HomeGitHub.Description(), sponsor=IA(I18nKey.SettingsUI.Design.HomeSponsorAction);
		const float buttonWidth=(std::min)(copyWidth,(std::max)(Pixels(156),
			(std::max)(ControlTextWidth(star.c_str()),ControlTextWidth(sponsor.c_str()))+Pixels(56)));
		const bool buttonsInline=buttonWidth*2+Pixels(12)<=copyWidth;
		const float top=Pixels(width>=Pixels(700) ? 56.0F : 40.0F);
		const float heroHeight=top+brandHeight+Pixels(32)+first.height+second.height+Pixels(24+1+20)
			+openCopy.height+Pixels(8)+repositories.height+Pixels(16)+Pixels(buttonsInline ? 36.0F : 80.0F)+Pixels(28);
		ImGui::Dummy({width,heroHeight});
		ImDrawList* draw=ImGui::GetWindowDrawList();
		HeroBackground(draw,heroOrigin,width,heroHeight);
		if (motion)
		{
			motion->heroOrigin=heroOrigin; motion->heroSize={width,heroHeight};
			const auto clip=ImGui::GetCurrentWindow()->ClipRect;
			motion->heroVisible=clip.GetWidth()>0 && clip.GetHeight()>0
				&& ImRect(heroOrigin,{heroOrigin.x+width,heroOrigin.y+heroHeight}).Overlaps(clip);
			motion->brandOrigin={heroOrigin.x+(width-brandWidth)*.5F,heroOrigin.y+top}; motion->brandWidth=brandWidth;
			ResolveHomeEntryLayout(*motion);
			if (motion->entry == HomeMotionState::Entry::Skipped) ResumeSkippedPageOpening();
		}
		DrawHomeBrand(draw,{heroOrigin.x+(width-brandWidth)*.5F,heroOrigin.y+top},brandWidth,motion);
		float y=heroOrigin.y+top+brandHeight+Pixels(32);
		DrawInline("##home-slogan-first",first,{heroOrigin.x+inset,y},ImFluentTextStyle_Body,palette.heroDescription,action);
		y+=first.height;
		DrawInline("##home-slogan-second",second,{heroOrigin.x+inset,y},ImFluentTextStyle_Body,palette.heroDescription,action);
		y+=second.height+Pixels(24);
		const float lineWidth=(std::min)(copyWidth,Pixels(640));
		draw->AddLine({heroOrigin.x+(width-lineWidth)*.5F,y},{heroOrigin.x+(width+lineWidth)*.5F,y},palette.heroStroke,Pixels(1));
		y+=Pixels(21);
		DrawInline("##home-open-title",openCopy,{heroOrigin.x+inset,y},ImFluentTextStyle_BodyStrong,TextPrimary,action,16,22);
		y+=openCopy.height+Pixels(8);
		DrawInline(SearchRows::HomeGitCode.id, repositories, {heroOrigin.x+inset,y},
			ImFluentTextStyle_Caption, TextSecondary, action, 0, 0, HomeAction::GitCode);
		y+=repositories.height+Pixels(16);
		const float bx=heroOrigin.x+(width-buttonWidth-(buttonsInline ? buttonWidth+Pixels(12) : 0))*.5F;
		// 仓库链接、Star 和页脚 GitHub 指向同一地址，统一定位到 Star 按钮。
		if (HomeIconButton(SearchRows::HomeGitHub.id,star.c_str(),"\uf70f",{bx,y},buttonWidth,false,motion)) action=HomeAction::GitHub;
		LocateRow(SearchRows::HomeGitHub.id, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
		if (HomeIconButton("##home-sponsor",sponsor.c_str(),"\uf479",
			{buttonsInline ? bx+buttonWidth+Pixels(12) : bx,y+Pixels(buttonsInline ? 0.0F : 44.0F)},buttonWidth,true,motion)) action=HomeAction::Support;

		heroMotion.Finish();
		const ImVec2 copyrightOrigin(heroOrigin.x,heroOrigin.y+heroHeight+Pixels(16));
		const std::string copyrightText = IA(I18nKey.SettingsUI.Design.HomeCopyright);
		const std::string redistribution = IA(I18nKey.SettingsUI.Design.HomeRedistribution);
		const float copyrightHeight = TextHeight(copyrightText.c_str(),copyWidth);
		const auto license = MeasureInline({{IA(I18nKey.SettingsUI.Design.HomeLicensePrefix)},
			{SearchRows::HomeLicense.Title(),HomeAction::License},
			{IA(I18nKey.SettingsUI.Design.HomeLicenseSuffix)}},copyWidth,ImFluentTextStyle_Caption,true);
		const float redistributionHeight = TextHeight(redistribution.c_str(),copyWidth,ImFluentTextStyle_Caption);
		const float copyrightBlockHeight = copyrightHeight+Pixels(4)+license.height+Pixels(2)+redistributionHeight;
		ImGui::SetCursorScreenPos(copyrightOrigin);
		PageBlockScope copyrightMotion("##home-copyright-motion");
		ImGui::Dummy({width,copyrightBlockHeight});
		const ImVec2 copyrightAfter = ImGui::GetCursorScreenPos();
		y=copyrightOrigin.y;
		CenteredCopy(copyrightText.c_str(),{copyrightOrigin.x+inset,y},copyWidth,ImFluentTextStyle_Body,TextPrimary,action);
		y+=copyrightHeight+Pixels(4);
		DrawInline(SearchRows::HomeLicense.id, license, {copyrightOrigin.x+inset,y},
			ImFluentTextStyle_Caption, TextSecondary, action, 0, 0, HomeAction::License);
		y+=license.height+Pixels(2);
		CenteredCopy(redistribution.c_str(),{copyrightOrigin.x+inset,y},copyWidth,ImFluentTextStyle_Caption,TextSecondary,action);
		ImGui::SetCursorScreenPos({copyrightAfter.x,copyrightAfter.y+Pixels(24)});
		copyrightMotion.Finish();

		SectionHeader(IA(I18nKey.SettingsUI.Design.Explore).c_str());
		struct Feature { const char* title; const char* description; const char* icon; HomeAction action; ImU32 tint; ImU32 ink; };
		const std::array features{
			Feature{ I18nKey.SettingsUI.Design.GeneralAppearance, I18nKey.SettingsUI.Design.AppearanceDescription, "\uf2f5", HomeAction::Appearance, palette.featureTint[1], palette.featureInk[1] },
			Feature{ I18nKey.SettingsUI.Draw.N, I18nKey.SettingsUI.Design.DrawDescription, "\ue8d7", HomeAction::Draw, palette.featureTint[0], palette.featureInk[0] }
		};
		const bool featureColumns = width >= Pixels(560.0F);
		const float featureWidth = featureColumns ? (width - Pixels(12.0F)) / 2.0F : width;
		float featureHeight = Pixels(164.0F);
		for (const auto& feature : features)
			featureHeight = (std::max)(featureHeight, Pixels(128.0F) + TextHeight(IA(feature.description).c_str(), featureWidth - Pixels(40.0F), ImFluentTextStyle_Caption));
		const ImVec2 featureOrigin = ImGui::GetCursorScreenPos();
		for (size_t index = 0; index < features.size(); ++index)
		{
			const auto& feature = features[index];
			const ImVec2 origin(featureOrigin.x + (featureColumns ? static_cast<float>(index) * (featureWidth + Pixels(12.0F)) : 0.0F),
				featureOrigin.y + (featureColumns ? 0.0F : static_cast<float>(index) * (featureHeight + Pixels(8.0F))));
			ImGui::PushID(static_cast<int>(index));
			ImGui::SetCursorScreenPos(origin);
			PageBlockScope featureMotion("##home-feature-motion");
			if (Button("##feature", { featureWidth, featureHeight })) action = feature.action;
			AllowContentDrag();
			draw->AddRectFilled({ origin.x + 1.0F, origin.y + 1.0F }, { origin.x + featureWidth - 1.0F, origin.y + Pixels(84.0F) }, feature.tint, Pixels(4.0F));
			ImFluent::DrawIcon(feature.icon, origin, { origin.x + featureWidth, origin.y + Pixels(84.0F) }, 36.0F, feature.ink);
			TextAt(IA(feature.title).c_str(), { origin.x + Pixels(16.0F), origin.y + Pixels(100.0F) }, featureWidth - Pixels(48.0F), ImFluentTextStyle_BodyStrong);
			TextAt(IA(feature.description).c_str(), { origin.x + Pixels(16.0F), origin.y + Pixels(124.0F) }, featureWidth - Pixels(40.0F), ImFluentTextStyle_Caption, TextSecondary);
			ImFluent::DrawIcon("\uf2b0", { origin.x + featureWidth - Pixels(32.0F), origin.y + Pixels(100.0F) }, { origin.x + featureWidth - Pixels(12.0F), origin.y + Pixels(120.0F) }, 12.0F, TextSecondary);
			ImGui::PopID();
		}
		ImGui::SetCursorScreenPos({ featureOrigin.x, featureOrigin.y + (featureColumns ? featureHeight : featureHeight * 2.0F + Pixels(8.0F)) + Pixels(4.0F) });

		// 宽窗常用设置与作者卡并排；窄窗按阅读顺序纵向排列。
		const bool bottomColumns = width >= Pixels(740.0F);
		const ImVec2 bottomOrigin(featureOrigin.x, ImGui::GetCursorScreenPos().y + Pixels(24.0F));
		const float commonWidth = bottomColumns ? (width - Pixels(20.0F)) * (1.2F / 2.2F) : width;
		ImGui::SetCursorScreenPos(bottomOrigin);
		BeginScrollChild("##home-common", { commonWidth, 0.0F }, ImGuiChildFlags_AutoResizeY);
		Text(IA(I18nKey.SettingsUI.Design.CommonSettings).c_str(), ImFluentTextStyle_BodyStrong);
		ImGui::SetCursorPosY(ImGui::GetCursorPosY() + Pixels(4.0F));
		auto entry = [&](const char* id, const char* title, const char* description, const char* icon, HomeAction target)
		{
			const ImVec2 origin = ImGui::GetCursorScreenPos();
			const float entryWidth = ImGui::GetContentRegionAvail().x;
			const float copyWidth = (std::max)(1.0F, entryWidth - Pixels(92.0F));
			const float titleHeight = TextHeight(title, copyWidth);
			const float descriptionHeight = TextHeight(description, copyWidth, ImFluentTextStyle_Caption);
			const float height = (std::max)(Pixels(60.0F), titleHeight + descriptionHeight + Pixels(24.0F));
			ImGui::PushID(id);
			PageBlockScope entryMotion("##home-common-motion");
			if (Button("##entry", { entryWidth, height })) action = target;
			AllowContentDrag();
			ImFluent::DrawIcon(icon, { origin.x + Pixels(12.0F), origin.y }, { origin.x + Pixels(40.0F), origin.y + height }, 20.0F, TextPrimary);
			const float textY = origin.y + (height - titleHeight - descriptionHeight) * 0.5F;
			TextAt(title, { origin.x + Pixels(52.0F), textY }, copyWidth);
			TextAt(description, { origin.x + Pixels(52.0F), textY + titleHeight }, copyWidth, ImFluentTextStyle_Caption, TextSecondary);
			ImFluent::DrawIcon("\uf2b0", { origin.x + entryWidth - Pixels(36.0F), origin.y }, { origin.x + entryWidth - Pixels(12.0F), origin.y + height }, 12.0F, TextSecondary);
			ImGui::PopID();
		};
		entry("home-general", IA(I18nKey.SettingsUI.Design.GeneralBasic).c_str(), IA(I18nKey.SettingsUI.Design.GeneralDescription).c_str(), "\uf6a9", HomeAction::General);
		entry("home-shortcuts", IA(I18nKey.SettingsUI.HotKey.N).c_str(), IA(I18nKey.SettingsUI.Design.ShortcutsDescription).c_str(), "\uf4b8", HomeAction::Shortcuts);
		entry("home-plugins", IA(I18nKey.SettingsUI.PlugIn.N).c_str(), IA(I18nKey.SettingsUI.Design.PluginDescription).c_str(), "\ue9e9", HomeAction::Plugins);
		entry("home-feedback", IA(I18nKey.SettingsUI.Feedback.N).c_str(), IA(I18nKey.SettingsUI.Feedback.Description).c_str(), "\uf5d2", HomeAction::Feedback);
		ImGui::EndChild();
		const float commonBottom = ImGui::GetItemRectMax().y;
		ImGui::SetCursorScreenPos({ bottomColumns ? bottomOrigin.x + commonWidth + Pixels(20.0F) : bottomOrigin.x,
			bottomColumns ? bottomOrigin.y : commonBottom + Pixels(24.0F) });
		const float authorWidth = bottomColumns ? width - commonWidth - Pixels(20.0F) : width;
		BeginScrollChild("##home-author-section", { authorWidth, 0.0F }, ImGuiChildFlags_AutoResizeY);
		Text(IA(I18nKey.SettingsUI.Design.Improve).c_str(), ImFluentTextStyle_BodyStrong);
		ImGui::SetCursorPosY(ImGui::GetCursorPosY() + Pixels(4.0F));
		const bool authorVisible = BeginCard("##author");
		if (authorVisible)
		{
			const ImVec2 authorOrigin = ImGui::GetCursorScreenPos();
			const float authorCopyWidth = (std::max)(1.0F, ImGui::GetContentRegionAvail().x - Pixels(48.0F));
			const std::string developer = IA(I18nKey.SettingsUI.Home.Developer);
			const float bioHeight = (std::max)(Pixels(36.0F), Pixels(20.0F) + TextHeight(developer.c_str(), authorCopyWidth, ImFluentTextStyle_Caption));
			ImGui::Dummy({ ImGui::GetContentRegionAvail().x, bioHeight });
			ImGui::GetWindowDrawList()->AddCircleFilled({ authorOrigin.x + Pixels(18.0F), authorOrigin.y + Pixels(18.0F) }, Pixels(18.0F), palette.avatarFill);
			if (content.avatarTexture)
				ImGui::GetWindowDrawList()->AddImage(content.avatarTexture, authorOrigin,
					{ authorOrigin.x + Pixels(36.0F), authorOrigin.y + Pixels(36.0F) });
			else
				ImFluent::DrawIcon("\uf5bd", authorOrigin, { authorOrigin.x + Pixels(36.0F), authorOrigin.y + Pixels(36.0F) }, 20.0F, TextSecondary);
			TextAt("AlanCRL", { authorOrigin.x + Pixels(48.0F), authorOrigin.y }, authorCopyWidth);
			TextAt(developer.c_str(), { authorOrigin.x + Pixels(48.0F), authorOrigin.y + Pixels(20.0F) }, authorCopyWidth, ImFluentTextStyle_Caption, TextSecondary);
			ImGui::SetCursorPosY(ImGui::GetCursorPosY() + Pixels(12.0F));
			const float qqLabelWidth = TextWidth("QQ");
			TextAt("QQ", ImGui::GetCursorScreenPos(), qqLabelWidth, ImFluentTextStyle_Body, TextSecondary);
			ImGui::Dummy({ qqLabelWidth, Pixels(BodyText.lineHeight) });
			ImGui::SameLine(0.0F, Pixels(8.0F));
			CopyHyperlink("##home-author-qq-copy", "2685549821", "2685549821");
			const float emailLabelWidth = TextWidth("Email");
			TextAt("Email", ImGui::GetCursorScreenPos(), emailLabelWidth, ImFluentTextStyle_Body, TextSecondary);
			ImGui::Dummy({ emailLabelWidth, Pixels(BodyText.lineHeight) });
			ImGui::SameLine(0.0F, Pixels(8.0F));
			CopyHyperlink("##home-author-email-copy", "alan-crl@foxmail.com", "alan-crl@foxmail.com");
			const std::string groupTitle = IA(I18nKey.SettingsUI.Home.Group);
			if (I18n::isIdentifying(L"zh-CN"))
			{
				// 群标题只占自身宽度，让群号链接保持在同一行。
				const float titleWidth = TextWidth(groupTitle.c_str());
				TextAt(groupTitle.c_str(), ImGui::GetCursorScreenPos(), titleWidth, ImFluentTextStyle_Body, TextSecondary);
				ImGui::Dummy({ titleWidth, Pixels(BodyText.lineHeight) });
				ImGui::SameLine(0.0F, Pixels(8.0F));
				Link("home-group", IA(I18nKey.SettingsUI.Home.GroupE).c_str(), HomeAction::Community, action, true);
			}
			else
				Link("home-group", groupTitle.c_str(), HomeAction::Community, action, true);
			ImGui::SetCursorPosY(ImGui::GetCursorPosY() + Pixels(10.0F));
			ImFluent::BeginWrapPanel(Pixels(16.0F), Pixels(8.0F));
			const std::array links{
				std::pair{ I18nKey.SettingsUI.Sponsor.N, HomeAction::Support }
			};
			for (const auto& link : links)
			{
				const std::string label = IA(link.first);
				ImFluent::WrapPanelNextItem(ControlTextWidth(label.c_str()) + Pixels(16.0F));
				Link(link.first, label.c_str(), link.second, action);

			}
			ImFluent::EndWrapPanel();
		}
		EndCard();
		ImGui::EndChild();
		const float authorBottom = ImGui::GetItemRectMax().y;
		ImGui::SetCursorScreenPos({ bottomOrigin.x, (std::max)(commonBottom, authorBottom) + Pixels(20.0F) });

		PageBlockScope footerMotion("##home-footer-motion");
		ImFluent::BeginWrapPanel(Pixels(16.0F), Pixels(8.0F));
		constexpr std::array footer{
			std::pair{ SearchRows::HomeTerms, HomeAction::TermsOfUse },
			std::pair{ SearchRows::HomeWebsite, HomeAction::Website },
			std::pair{ SearchRows::HomeGitHub, HomeAction::GitHub },
			std::pair{ SearchRows::HomeBilibili, HomeAction::Bilibili }
		};
		for (const auto& [row, kind] : footer)
		{
			const auto label = row.Title();
			ImFluent::WrapPanelNextItem(ControlTextWidth(label.c_str()) + Pixels(16.0F));
			Link(row.id, label.c_str(), kind, action);
			if (kind != HomeAction::GitHub)
				LocateRow(row.id, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
		}
		ImFluent::EndWrapPanel();
		footerMotion.Finish();
		Text(IA(I18nKey.SettingsUI.Home.Prompt).c_str(), ImFluentTextStyle_Caption, TextSecondary);
		return action;
	}
}

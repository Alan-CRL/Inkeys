#include "Setting.Controls.h"
#include "Setting.Scroll.h"
#include "imfluent/imfluent_internal.h"
#include "Setting.Theme.h"
#include "imgui/imgui_internal.h"
#include "imgui/imgui_impl_dx11.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <system_error>
#include <vector>
#include <utility>

namespace Inkeys::UI::Setting::Design
{
	namespace
	{
		constexpr Palette lightPalette{
			.appBase = IM_COL32(243, 243, 243, 255),
			.pageSurface = IM_COL32(250, 250, 250, 255),
			.card = IM_COL32(255, 255, 255, 255),
			.cardSecondary = IM_COL32(250, 250, 250, 255),
			.stroke = IM_COL32(229, 229, 229, 255),
			.textPrimary = IM_COL32(32, 32, 32, 255),
			.textSecondary = IM_COL32(97, 97, 97, 255),
			.textDisabled = IM_COL32(154, 154, 154, 255),
			.accent = IM_COL32(0, 103, 192, 255),
			.criticalText = IM_COL32(196, 43, 28, 255),
			.subtleHover = IM_COL32(231, 231, 231, 255),
			.subtlePressed = IM_COL32(224, 224, 224, 255),
			.rowHover = IM_COL32(0, 0, 0, 5),
			.rowPressed = IM_COL32(0, 0, 0, 10),
			.selection = IM_COL32(0, 103, 192, 56),
			.scrollbar = IM_COL32(96, 96, 96, 104),
			.scrollbarHovered = IM_COL32(96, 96, 96, 150),
			.scrollbarActive = IM_COL32(80, 80, 80, 184),
			.notice = { IM_COL32(241, 246, 251, 255), IM_COL32(235, 246, 238, 255),
				IM_COL32(255, 248, 223, 255), IM_COL32(253, 239, 237, 255) },
			.heroFill = IM_COL32(234, 242, 249, 255),
			.heroStroke = IM_COL32(220, 232, 241, 255),
			.heroEyebrow = IM_COL32(73, 101, 120, 255),
			.heroDescription = IM_COL32(78, 96, 112, 255),
			.heroMint = IM_COL32(221, 242, 239, 255),
			.heroLavender = IM_COL32(238, 232, 249, 255),
			.artCool = IM_COL32(220, 234, 247, 255),
			.artWarm = IM_COL32(244, 232, 220, 255),
			.artStroke = IM_COL32(197, 216, 231, 255),
			.artRule = IM_COL32(189, 204, 214, 255),
			.artAxis = IM_COL32(141, 168, 189, 255),
			.artWarmInk = IM_COL32(191, 148, 107, 255),
			.artPenSelection = IM_COL32(226, 240, 252, 255),
			.artOrange = IM_COL32(210, 154, 101, 255),
			.artGreen = IM_COL32(119, 163, 142, 255),
			.featureTint = { IM_COL32(242, 246, 250, 255), IM_COL32(247, 242, 237, 255), IM_COL32(240, 244, 243, 255) },
			.featureInk = { IM_COL32(69, 104, 131, 255), IM_COL32(156, 113, 83, 255), IM_COL32(84, 116, 107, 255) },
			.avatarFill = IM_COL32(240, 240, 240, 255),
			// 绿/黄/红底与 notice 成功/警告/严重一致，accent 对齐 ImFluent SystemFill；灰为“适中”。
			.performanceFill = { IM_COL32(255, 255, 255, 255), IM_COL32(235, 246, 238, 255), IM_COL32(241, 241, 243, 255),
				IM_COL32(255, 248, 223, 255), IM_COL32(253, 239, 237, 255) },
			.performanceAccent = { IM_COL32(110, 110, 118, 255), IM_COL32(15, 123, 15, 255), IM_COL32(110, 110, 118, 255),
				IM_COL32(157, 93, 0, 255), IM_COL32(196, 43, 28, 255) },
		};
		constexpr Palette darkPalette{
			.appBase = IM_COL32(32, 32, 32, 255),
			.pageSurface = IM_COL32(39, 39, 39, 255),
			.card = IM_COL32(45, 45, 45, 255),
			.cardSecondary = IM_COL32(50, 50, 50, 255),
			.stroke = IM_COL32(61, 61, 61, 255),
			.textPrimary = IM_COL32(242, 242, 242, 255),
			.textSecondary = IM_COL32(190, 190, 190, 255),
			.textDisabled = IM_COL32(120, 120, 120, 255),
			.accent = IM_COL32(96, 205, 255, 255),
			.criticalText = IM_COL32(255, 153, 164, 255),
			.subtleHover = IM_COL32(53, 53, 53, 255),
			.subtlePressed = IM_COL32(47, 47, 47, 255),
			.rowHover = IM_COL32(255, 255, 255, 8),
			.rowPressed = IM_COL32(255, 255, 255, 4),
			.selection = IM_COL32(0, 75, 112, 255),
			.scrollbar = IM_COL32(180, 180, 180, 140),
			.scrollbarHovered = IM_COL32(200, 200, 200, 180),
			.scrollbarActive = IM_COL32(222, 222, 222, 210),
			.notice = { IM_COL32(38, 51, 62, 255), IM_COL32(37, 55, 43, 255),
				IM_COL32(64, 56, 31, 255), IM_COL32(68, 42, 43, 255) },
			.heroFill = IM_COL32(29, 44, 58, 255),
			.heroStroke = IM_COL32(48, 66, 82, 255),
			.heroEyebrow = IM_COL32(159, 196, 222, 255),
			.heroDescription = IM_COL32(188, 206, 220, 255),
			.heroMint = IM_COL32(29, 59, 62, 255),
			.heroLavender = IM_COL32(47, 43, 66, 255),
			.artCool = IM_COL32(38, 62, 81, 255),
			.artWarm = IM_COL32(70, 57, 45, 255),
			.artStroke = IM_COL32(74, 98, 117, 255),
			.artRule = IM_COL32(86, 110, 130, 255),
			.artAxis = IM_COL32(119, 150, 172, 255),
			.artWarmInk = IM_COL32(210, 171, 133, 255),
			.artPenSelection = IM_COL32(42, 72, 94, 255),
			.artOrange = IM_COL32(222, 170, 121, 255),
			.artGreen = IM_COL32(146, 188, 168, 255),
			.featureTint = { IM_COL32(40, 53, 66, 255), IM_COL32(59, 49, 42, 255), IM_COL32(40, 55, 50, 255) },
			.featureInk = { IM_COL32(157, 195, 222, 255), IM_COL32(219, 181, 147, 255), IM_COL32(158, 199, 180, 255) },
			.avatarFill = IM_COL32(58, 58, 58, 255),
			.performanceFill = { IM_COL32(43, 43, 43, 255), IM_COL32(37, 55, 43, 255), IM_COL32(48, 48, 52, 255),
				IM_COL32(64, 56, 31, 255), IM_COL32(68, 42, 43, 255) },
			.performanceAccent = { IM_COL32(170, 170, 178, 255), IM_COL32(108, 203, 95, 255), IM_COL32(170, 170, 178, 255),
				IM_COL32(252, 225, 0, 255), IM_COL32(255, 153, 164, 255) },
		};
		Palette activePalette = lightPalette;
		bool activeDarkMode = false;

		float rowAnimationDelta = 0.0F, rowAnimationRate = 1.0F;
		bool rowAnimationsEnabled = false;
		PageMotionState* activePageMotion = nullptr;
		ImGuiWindow* pageMotionOwner = nullptr;
		int pageMotionDepth = 0, conditionalMotionDepth = 0;
		bool pageMotionUserScroll = false;
		std::vector<PageBlockScope> cardMotionScopes;
		// 并联卡片：组内行数与已提交行数；整组共用一个页面入场块。
		struct RowGroupState { int count = 0, index = 0; };
		RowGroupState rowGroup;
		std::vector<PageBlockScope> rowGroupMotionScopes;
		std::vector<ImGuiID> conditionalMotionParents;
		// 本帧并入父列表的child命令index区间；外层块位移时同步平移这些原child裁剪。
		struct MergedDrawRange { ImDrawList* list; unsigned begin, end; };
		std::vector<MergedDrawRange> mergedDrawRanges;
		struct TrackedBelowPopup { std::uintptr_t context = 0; ImGuiID id = 0; int frame = -1; };
		TrackedBelowPopup trackedBelowPopup;

		void CloseBelowPopup(ImGuiID id, bool restoreFocus = true)
		{
			if (!id) return;
			for (int level = 0; level < GImGui->OpenPopupStack.Size; ++level)
				if (GImGui->OpenPopupStack[level].PopupId == id)
				{
					const auto* popup = GImGui->OpenPopupStack[level].Window;
					ImGui::ClosePopupToLevel(level, restoreFocus && GImGui->NavWindow == popup);
					break;
				}
		}

		float MotionEase(float progress)
		{
			const float remaining = 1.0F - std::clamp(progress, 0.0F, 1.0F);
			return 1.0F - remaining * remaining * remaining;
		}

		bool MotionInput(const ImVec4& bounds, bool pointer)
		{
			const auto& io = ImGui::GetIO();
			const bool inside = ImRect({ bounds.x, bounds.y }, { bounds.z, bounds.w }).Contains(io.MousePos);
			if (pointer && inside && (io.MouseWheel != 0 || io.MouseWheelH != 0
				|| ImGui::IsMouseClicked(0) || ImGui::IsMouseClicked(1)
				|| ImGui::IsMouseReleased(0) || ImGui::IsMouseReleased(1))) return true;
			for (auto key : { ImGuiKey_Tab, ImGuiKey_Enter, ImGuiKey_KeypadEnter, ImGuiKey_Space,
				ImGuiKey_UpArrow, ImGuiKey_DownArrow, ImGuiKey_LeftArrow, ImGuiKey_RightArrow,
				ImGuiKey_PageUp, ImGuiKey_PageDown, ImGuiKey_Home, ImGuiKey_End })
				if (ImGui::IsKeyPressed(key)) return true;
			return io.InputQueueCharacters.Size > 0;
		}

		void OffsetMotionDraw(ImGuiWindow* window, int firstVertex, float offset)
		{
			if (offset == 0.0F) return;
			for (int index = firstVertex; index < window->DrawList->VtxBuffer.Size; ++index)
				window->DrawList->VtxBuffer[index].pos.y += offset;
		}

		void OffsetMotionClip(ImDrawCmd& command, float offset)
		{
			command.ClipRect.y = (std::max)(pageMotionOwner->ClipRect.Min.y, command.ClipRect.y + offset);
			command.ClipRect.w = (std::min)(pageMotionOwner->ClipRect.Max.y, command.ClipRect.w + offset);
			command.ClipRect.w = (std::max)(command.ClipRect.y, command.ClipRect.w);
		}

		void OffsetMotionChild(ImGuiWindow* window, float offset)
		{
			OffsetMotionDraw(window, 0, offset);
			for (auto& command : window->DrawList->CmdBuffer)
				if (!command.UserCallback) OffsetMotionClip(command, offset);
			for (auto* child : window->DC.ChildWindows)
				if (child->Active && child->LastFrameActive == GImGui->FrameCount) OffsetMotionChild(child, offset);
		}

		void OffsetMergedClips(ImDrawList* list, int firstIndex, float offset)
		{
			if (offset == 0.0F) return;
			for (const auto& range : mergedDrawRanges)
				if (range.list == list && range.begin >= static_cast<unsigned>(firstIndex))
					for (auto& command : list->CmdBuffer)
						if (!command.UserCallback && command.IdxOffset >= range.begin && command.IdxOffset < range.end)
							OffsetMotionClip(command, offset);
		}

		// 无整块合成backend时的退路；透明度为0时逐顶点结果与整块合成完全等价。
		void FadeMotionDraw(ImDrawList* list, int firstVertex, float alpha)
		{
			for (int index = firstVertex; index < list->VtxBuffer.Size; ++index)
			{
				auto& vertex = list->VtxBuffer[index];
				const ImU32 opacity = static_cast<ImU32>(std::round((vertex.col >> IM_COL32_A_SHIFT) * alpha));
				vertex.col = (vertex.col & ~IM_COL32_A_MASK) | (opacity << IM_COL32_A_SHIFT);
			}
		}

		void FadeMotionChild(ImGuiWindow* window, float alpha)
		{
			FadeMotionDraw(window->DrawList, 0, alpha);
			for (auto* child : window->DC.ChildWindows)
				if (child->Active && child->LastFrameActive == GImGui->FrameCount) FadeMotionChild(child, alpha);
		}

		// 按ImGui实际提交顺序（自身列表后接各child）把child几何并入块所在列表，原child列表清空不再提交。
		void MergeChildDraw(ImDrawList* target, ImGuiWindow* child)
		{
			if (!child->Active || child->Hidden) return;
			auto* source = child->DrawList;
			if (source->_Splitter._Count > 1) source->ChannelsMerge();
			const unsigned vertexBase = target->VtxBuffer.Size, indexBase = target->IdxBuffer.Size;
			const int dataBase = target->_CallbacksDataBuf.Size;
			for (auto command : source->CmdBuffer)
			{
				if (command.ElemCount == 0 && !command.UserCallback) continue;
				command.VtxOffset += vertexBase; command.IdxOffset += indexBase;
				if (command.UserCallback && command.UserCallbackDataSize > 0) command.UserCallbackDataOffset += dataBase;
				target->CmdBuffer.push_back(command);
			}
			auto append = [](auto& destination, const auto& values) {
				const int size = destination.Size;
				destination.resize(size + values.Size);
				if (values.Size) std::memcpy(destination.Data + size, values.Data, values.Size * sizeof(values.Data[0]));
			};
			append(target->VtxBuffer, source->VtxBuffer); append(target->IdxBuffer, source->IdxBuffer);
			append(target->_CallbacksDataBuf, source->_CallbacksDataBuf);
			if (target->IdxBuffer.Size > static_cast<int>(indexBase))
				mergedDrawRanges.push_back({ target, indexBase, static_cast<unsigned>(target->IdxBuffer.Size) });
			source->CmdBuffer.resize(0); source->VtxBuffer.resize(0); source->IdxBuffer.resize(0);
			source->_CallbacksDataBuf.resize(0);
			source->_CmdHeader.VtxOffset = 0; source->_VtxCurrentIdx = 0;
			source->AddDrawCmd();
			source->_VtxWritePtr = source->VtxBuffer.Data; source->_IdxWritePtr = source->IdxBuffer.Data;
			for (auto* nested : child->DC.ChildWindows) MergeChildDraw(target, nested);
		}

		// 把块的父列表区间及其本帧child树包进透明度组：backend先按原alpha合成整块，再整体乘opacity一次。
		void CommitOpacityGroup(ImGuiWindow* window, int firstIndex, int firstVertex, int firstChild, float opacity)
		{
			if (!std::isfinite(opacity) || opacity >= 1.0F) return;
			opacity = (std::max)(0.0F, opacity);
			auto* list = window->DrawList;
			if (opacity <= 0.0F || list->_Splitter._Count > 1 || !ImGui_ImplDX11_SupportsOpacityGroups()
				|| !(ImGui::GetIO().BackendFlags & ImGuiBackendFlags_RendererHasVtxOffset))
			{
				FadeMotionDraw(list, firstVertex, opacity);
				for (int index = firstChild; index < window->DC.ChildWindows.Size; ++index)
				{
					auto* child = window->DC.ChildWindows[index];
					if (child->Active && child->LastFrameActive == GImGui->FrameCount) FadeMotionChild(child, opacity);
				}
				return;
			}
			const int vertices = list->VtxBuffer.Size;
			for (int index = firstChild; index < window->DC.ChildWindows.Size; ++index) MergeChildDraw(list, window->DC.ChildWindows[index]);
			auto& commands = list->CmdBuffer;
			const auto first = static_cast<unsigned>(firstIndex);
			// 前一兄弟组的结束哨兵可能与本组起点同index，必须留在开始哨兵之前。
			int at = commands.Size;
			while (at > 0 && (commands[at - 1].IdxOffset > first
				|| (commands[at - 1].IdxOffset == first && commands[at - 1].UserCallback != ImGui_ImplDX11_OpacityGroupEnd))) --at;
			if (at > 0 && !commands[at - 1].UserCallback && commands[at - 1].IdxOffset + commands[at - 1].ElemCount > first)
			{
				// 块从命令中途开始时按真实index边界拆分，前段仍在组外。
				ImDrawCmd tail = commands[at - 1];
				commands[at - 1].ElemCount = first - tail.IdxOffset;
				tail.ElemCount -= commands[at - 1].ElemCount; tail.IdxOffset = first;
				commands.insert(commands.Data + at, tail);
			}
			std::uint32_t bits = 0; std::memcpy(&bits, &opacity, sizeof(bits));
			ImDrawCmd marker = commands[(std::min)(at, commands.Size - 1)];
			marker.ElemCount = 0; marker.IdxOffset = first;
			marker.UserCallback = ImGui_ImplDX11_OpacityGroupBegin;
			marker.UserCallbackData = reinterpret_cast<void*>(static_cast<std::uintptr_t>(bits));
			marker.UserCallbackDataSize = 0; marker.UserCallbackDataOffset = -1;
			commands.insert(commands.Data + at, marker);
			marker.UserCallback = ImGui_ImplDX11_OpacityGroupEnd; marker.IdxOffset = list->IdxBuffer.Size;
			if (!commands.back().UserCallback && commands.back().ElemCount == 0) commands.back() = marker;
			else commands.push_back(marker);
			if (list->VtxBuffer.Size != vertices) { list->_CmdHeader.VtxOffset = list->VtxBuffer.Size; list->_VtxCurrentIdx = 0; }
			list->AddDrawCmd();
			list->_VtxWritePtr = list->VtxBuffer.Data + list->VtxBuffer.Size;
			list->_IdxWritePtr = list->IdxBuffer.Data + list->IdxBuffer.Size;
		}

		void ClipConditionalDraw(ImGuiWindow* window, int firstIndex, float top, float bottom)
		{
			auto& commands = window->DrawList->CmdBuffer;
			for (int index = 0; index < commands.Size; ++index)
			{
				const auto command = commands[index];
				if (command.ElemCount == 0 || command.IdxOffset + command.ElemCount <= static_cast<unsigned>(firstIndex)) continue;
				if (command.IdxOffset < static_cast<unsigned>(firstIndex))
				{
					// PopClipRect可能合并相邻命令；按真实index边界拆分，不能连带裁掉前一块。
					ImDrawCmd tail = command;
					commands[index].ElemCount = static_cast<unsigned>(firstIndex) - command.IdxOffset;
					tail.IdxOffset = static_cast<unsigned>(firstIndex);
					tail.ElemCount -= commands[index].ElemCount;
					commands.insert(commands.Data + index + 1, tail);
					++index;
				}
				auto& clip = commands[index].ClipRect;
				clip.y = (std::max)(clip.y, top);
				clip.w = (std::max)(clip.y, (std::min)(clip.w, bottom));
			}
		}

		void ClipConditionalChild(ImGuiWindow* window, float top, float bottom)
		{
			ClipConditionalDraw(window, 0, top, bottom);
			for (auto* child : window->DC.ChildWindows)
				if (child->Active && child->LastFrameActive == GImGui->FrameCount) ClipConditionalChild(child, top, bottom);
		}

		void CompensateConditionalHeight(ImGuiWindow* window, float top, float previous, float current)
		{
			const float delta = current - previous;
			// 贴底补偿已在宿主Begin之前应用，不能再次按各块累加。
			if (activePageMotion->pinnedBottom) return;
			if (pageMotionUserScroll || delta == 0.0F || top + (std::max)(current, previous) > pageMotionOwner->ClipRect.Min.y) return;
			// 变化完全在视口上方时同步重基准后续布局，避免等下一帧补scroll造成抖动。
			pageMotionOwner->Scroll.y = (std::max)(0.0F, pageMotionOwner->Scroll.y + delta);
			for (auto* ancestor = window; ancestor; ancestor = ancestor->ParentWindow)
			{
				ancestor->DC.CursorPos.y -= delta; ancestor->DC.CursorMaxPos.y -= delta;
				ancestor->DC.CursorStartPos.y -= delta; ancestor->DC.CursorPosPrevLine.y -= delta;
				if (ancestor == pageMotionOwner) break;
			}
		}


		std::string stateOn = "On";
		std::string stateOff = "Off";
		std::string copyPrompt = "Click to copy";
		std::string copySuccess = "Copied";

		class ControlFontScope
		{
		public:
			ControlFontScope() { ImFluent::PushFont(ImFluentTextStyle_Body, ControlText.size); }
			~ControlFontScope() { ImFluent::PopFont(); }
			ControlFontScope(const ControlFontScope&) = delete;
			ControlFontScope& operator=(const ControlFontScope&) = delete;
		};

		void DrawCardSurface(ImDrawList* draw, const ImVec2& origin, const ImVec2& bottom,
			ImU32 fill, ImU32 border, float rounding)
		{
			// 内容卡沿用普通设置行的铺满背景和 1 物理像素描边，圆角仍由各自布局决定。
			draw->AddRectFilled(origin, bottom, fill, rounding);
			draw->AddRect(origin, bottom, border, rounding);
		}

		void DrawGroupedCardSurface(ImDrawList* draw, const ImVec2& origin, const ImVec2& bottom,
			ImU32 fill, ImU32 border, float rounding, bool first, bool last)
		{
			const ImDrawFlags corners = first && last ? ImDrawFlags_RoundCornersAll : first ? ImDrawFlags_RoundCornersTop
				: last ? ImDrawFlags_RoundCornersBottom : ImDrawFlags_RoundCornersNone;
			draw->AddRectFilled(origin, bottom, fill, rounding, corners);
			// 首行画完整描边，其下边即与下一行的分割线；后续行省去上边，避免与上一行下边叠成 2 像素或加深半透明描边。
			if (first)
			{
				draw->AddRect(origin, bottom, border, rounding, corners);
				return;
			}
			// 半像素偏移与 AddRect 一致，左右边与上一行描边对齐。
			const float left = origin.x + 0.5F, right = bottom.x - 0.5F, lower = bottom.y - 0.5F;
			const float radius = last ? (std::min)(rounding, (std::min)(right - left, lower - origin.y) * 0.5F) : 0.0F;
			draw->PathLineTo({ right, origin.y });
			if (radius >= 0.5F)
			{
				draw->PathArcToFast({ right - radius, lower - radius }, radius, 0, 3);
				draw->PathArcToFast({ left + radius, lower - radius }, radius, 3, 6);
			}
			else
			{
				draw->PathLineTo({ right, lower });
				draw->PathLineTo({ left, lower });
			}
			draw->PathLineTo({ left, origin.y });
			draw->PathStroke(border, ImDrawFlags_None, 1.0F);
		}

		ImVec2 ResolveButtonSize(const char* label, const ImVec2& size)
		{
			// 默认宽度复用行布局的自然测量；显式尺寸及库的自动高度保持原语义。
			return { size.x == 0.0F ? Pixels(ButtonWidth(label)) : size.x, size.y };
		}

		void AdvanceGap(float desiredDip)
		{
			// 用布局项登记空白，空分组后直接结束 child 时同样保持 ImGui 边界合法。
			const float extra = Pixels(desiredDip) - ImGui::GetStyle().ItemSpacing.y * 2.0F;
			ImGui::Dummy({ 0.0F, (std::max)(0.0F, extra) });
		}

		TypographyMetrics Metrics(ImFluentTextStyle style)
		{
			switch (style)
			{
			case ImFluentTextStyle_Caption: return CaptionText;
			case ImFluentTextStyle_Title: return TitleText;
			case ImFluentTextStyle_Subtitle: return { 20.0F, 28.0F };
			default: return BodyText;
			}
		}

		std::vector<std::string_view> Lines(const char* text, float widthPixels)
		{
			std::vector<std::string_view> lines;
			if (!text || !*text) return lines;
			const char* cursor = text;
			const char* end = text + std::strlen(text);
			while (cursor < end)
			{
				const char* paragraphEnd = (std::find)(cursor, end, '\n');
				const char* lineEnd = ImGui::GetFont()->CalcWordWrapPosition(
					ImGui::GetFontSize(), cursor, paragraphEnd, (std::max)(1.0F, widthPixels));
				if (lineEnd == cursor && cursor < paragraphEnd)
				{
					// 最窄可用宽度下仍按完整 UTF-8 字符前进，避免拆出半个汉字。
					unsigned int codepoint;
					lineEnd += (std::max)(1, ImTextCharFromUtf8(&codepoint, cursor, paragraphEnd));
				}
				lines.emplace_back(cursor, lineEnd - cursor);
				cursor = lineEnd;
				if (cursor == paragraphEnd && cursor < end) ++cursor;
				else while (cursor < end && (*cursor == ' ' || *cursor == '\t')) ++cursor;
			}
			return lines;
		}
	}

	const ImU32& AppBase = activePalette.appBase;
	const ImU32& PageSurface = activePalette.pageSurface;
	const ImU32& Card = activePalette.card;
	const ImU32& Stroke = activePalette.stroke;
	const ImU32& TextPrimary = activePalette.textPrimary;
	const ImU32& TextSecondary = activePalette.textSecondary;
	const ImU32& Accent = activePalette.accent;

	const Palette& PaletteForTheme(bool darkMode) noexcept { return darkMode ? darkPalette : lightPalette; }
	const Palette& GetPalette() noexcept { return activePalette; }
	bool IsDarkMode() noexcept { return activeDarkMode; }

	float Pixels(float dip) { return dip * ImGui::GetStyle().FontScaleDpi; }

	float TextHeight(const char* text, float widthPixels, ImFluentTextStyle style)
	{
		ImFluent::PushFont(style);
		const float height = static_cast<float>(Lines(text, widthPixels).size()) * Pixels(Metrics(style).lineHeight);
		ImFluent::PopFont();
		return height;
	}

	float TextWidth(const char* text, ImFluentTextStyle style)
	{
		ImFluent::PushFont(style);
		const float width = ImGui::CalcTextSize(text ? text : "").x;
		ImFluent::PopFont();
		return width;
	}

	void TextAt(const char* text, ImVec2 position, float widthPixels,
		ImFluentTextStyle style, ImU32 color)
	{
		ImFluent::PushFont(style);
		const auto lines = Lines(text, widthPixels);
		const float lineHeight = Pixels(Metrics(style).lineHeight);
		position.y += (lineHeight - ImGui::GetFontSize()) * 0.5F;
		for (const auto line : lines)
		{
			ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), ImGui::GetFontSize(),
				{ std::round(position.x), std::round(position.y) }, color,
				line.data(), line.data() + line.size());
			position.y += lineHeight;
		}
		ImFluent::PopFont();
	}

	void Text(const char* text, ImFluentTextStyle style, ImU32 color)
	{
		PageBlockScope motion("##text");
		const ImVec2 position = ImGui::GetCursorScreenPos();
		const float width = ImGui::GetContentRegionAvail().x;
		const float height = TextHeight(text, width, style);
		TextAt(text, position, width, style, color);
		ImGui::Dummy({ width, height });
	}

	namespace
	{
		float InfoTextInset(ImFluentTextStyle style) { return Pixels(Metrics(style).lineHeight + 6.0F); }

		// Fluent System Icons 只有线框字形，提示用的实心 i 按旧 Segoe InfoSolid（U+F167）比例直接绘制：
		// 圆径 0.9375 em；点与竖线用 TextOnAccent，等同旧字形镂空处在深浅主题下透出的底色。
		void DrawInfoBadge(ImDrawList* draw, ImVec2 center, float em)
		{
			const float diameter = em * 0.9375F, stem = (std::max)(diameter / 30.0F, 0.5F);
			draw->AddCircleFilled(center, diameter * 0.5F, Accent);
			const ImU32 mark = ImFluent::GetColorU32(ImFluentCol_TextOnAccentPrimary);
			draw->AddCircleFilled({ center.x, center.y - diameter * 0.2F }, diameter * 0.05F, mark);
			// 竖线最后绘制且不带圆角，测试据此以其 4 个顶点定位紧随其后的提示正文。
			draw->AddRectFilled({ center.x - stem, center.y - diameter * 0.1F },
				{ center.x + stem, center.y + diameter * 0.7F / 3.0F }, mark);
		}

		float InfoTextHeight(const char* text, float widthPixels, ImFluentTextStyle style, bool showIcon = true)
		{
			if (!text || !*text) return 0.0F;
			return (std::max)(Pixels(Metrics(style).lineHeight),
				TextHeight(text, (std::max)(1.0F, widthPixels - (showIcon ? InfoTextInset(style) : 0.0F)), style));
		}

		void InfoTextAt(const char* text, ImVec2 position, float widthPixels, ImFluentTextStyle style, bool showIcon = true)
		{
			if (!text || !*text) return;
			const auto metrics = Metrics(style);
			const float slot = Pixels(metrics.lineHeight), inset = showIcon ? InfoTextInset(style) : 0.0F;
			if (showIcon)
			{
				// 按实际字体的大写 H 墨迹中线居中，而非行槽中线：FreeType 下字形重心比行槽中线低约 0.08 em。
				ImFluent::PushFont(style);
				const float fontSize = ImGui::GetFontSize();
				auto* baked = ImGui::GetFontBaked();
				const auto* reference = baked->FindGlyphNoFallback('H');
				const float top = std::round(position.y + (slot - fontSize) * 0.5F);
				const float middle = reference ? top + (reference->Y0 + reference->Y1) * 0.5F * fontSize / baked->Size
					: position.y + slot * 0.5F;
				ImFluent::PopFont();
				DrawInfoBadge(ImGui::GetWindowDrawList(), { position.x + slot * 0.5F, middle }, fontSize);
			}
			TextAt(text, { position.x + inset, position.y }, (std::max)(1.0F, widthPixels - inset), style, TextPrimary);
		}
	}

	void InfoText(const char* text, ImFluentTextStyle style)
	{
		PageBlockScope motion("##info-text");
		if (!text || !*text) return;
		const auto position = ImGui::GetCursorScreenPos();
		const float width = ImGui::GetContentRegionAvail().x;
		InfoTextAt(text, position, width, style);
		ImGui::Dummy({ width, InfoTextHeight(text, width, style) });
	}

	namespace
	{
		// 拖动滚动的键协议与宿主仲裁已移到 Setting.Scroll；滚动条样式仍按同一窗口状态键保存。
		using Scroll::WindowStateId;

		ImGuiWindow* ChildWindow(const char* id)
		{
			auto* parent = ImGui::GetCurrentWindow();
			char name[512];
			ImFormatString(name, sizeof(name), "%s/%s_%08X", parent->Name, id, parent->GetID(id));
			return ImGui::FindWindowByName(name);
		}

		// 每个 ImGui window 的 storage 随 session 释放，快速反向不复用旧端点。
		class ScrollbarStyleScope
		{
			ImGuiWindow* window;
			float phase, previousSize, previousPadding;
			bool settled;
			ImVec4 previousColors[3];
		public:
			explicit ScrollbarStyleScope(ImGuiWindow* existing, bool input = true, bool settleLayout = false, float visualAlpha = 1.0F)
				: window(existing), phase(0.0F), settled(settleLayout)
			{
				previousSize = ImGui::GetStyle().ScrollbarSize;
				previousPadding = ImGui::GetStyle().ScrollbarPadding;
				for (int index = 0; index < 3; ++index) previousColors[index] = ImGui::GetStyle().Colors[ImGuiCol_ScrollbarGrab + index];
				// 只在本帧真正提交此宿主时消费；未提交/关闭的旧 Popup 不留下 target。
				if (input) Scroll::ConsumePendingScroll(window);
				if (window)
				{
					auto& storage = window->StateStorage;
					NavigationTween tween(storage.GetFloat(WindowStateId(window, "##scrollbar-value")));
					tween.target = storage.GetFloat(WindowStateId(window, "##scrollbar-target"));
					tween.start = storage.GetFloat(WindowStateId(window, "##scrollbar-start"));
					tween.progress = storage.GetFloat(WindowStateId(window, "##scrollbar-progress"));
					const int last = storage.GetInt(WindowStateId(window, "##scrollbar-frame"), -2);
					// 关闭/未提交后重开从不可见状态开始，不复用旧条的退出装饰。
					if (settled) tween.Reset(1.0F);
					else if (last != GImGui->FrameCount && last != GImGui->FrameCount - 1) tween.Reset(0.0F);
					if (!settled && last != GImGui->FrameCount)
						tween.Advance(last == GImGui->FrameCount - 1 ? rowAnimationDelta : 0.0F, 0.160F / rowAnimationRate, rowAnimationsEnabled);
					phase = tween.value;
					storage.SetFloat(WindowStateId(window, "##scrollbar-value"), tween.value);
					storage.SetFloat(WindowStateId(window, "##scrollbar-target"), tween.target);
					storage.SetFloat(WindowStateId(window, "##scrollbar-start"), tween.start);
					storage.SetFloat(WindowStateId(window, "##scrollbar-progress"), tween.progress);
				}
				// 关闭动画时首帧也使用完整 native 轨道；开启时由零宽开始。
				// 入场截图及恢复帧直接使用真实终态轨道，不能把缺席后的零宽补间截进缓存。
				if (settled || !rowAnimationsEnabled) phase = 1.0F;
				ImGui::GetStyle().ScrollbarSize = Pixels(ScrollbarTrackSize) * phase;
				ImGui::GetStyle().ScrollbarPadding = Pixels(ScrollbarPadding) * phase;
				for (auto color : { ImGuiCol_ScrollbarGrab, ImGuiCol_ScrollbarGrabHovered, ImGuiCol_ScrollbarGrabActive })
				{
					ImVec4 value = ImGui::GetStyle().Colors[color]; value.w *= phase * std::clamp(visualAlpha, 0.0F, 1.0F);
					ImGui::GetStyle().Colors[color] = value;
				}
			}
			void Finish(ImGuiWindow* actual)
			{
				if (!actual || !actual->Active || actual->SkipItems) return;
				window = actual;
				auto& storage = window->StateStorage;
				const float target = window->ScrollbarY ? 1.0F : 0.0F;
				const float oldTarget = storage.GetFloat(WindowStateId(window, "##scrollbar-target"));
				if (target != oldTarget)
				{
					storage.SetFloat(WindowStateId(window, "##scrollbar-start"), phase);
					storage.SetFloat(WindowStateId(window, "##scrollbar-progress"), 0.0F);
				}
				storage.SetFloat(WindowStateId(window, "##scrollbar-target"), target);
				storage.SetInt(WindowStateId(window, "##scrollbar-frame"), GImGui->FrameCount);
				if (settled)
				{
					// 无溢出仍由 native 决定不显示；清掉退出装饰，嵌套 child 继承本帧稳定策略。
					storage.SetFloat(WindowStateId(window, "##scrollbar-start"), target);
					storage.SetFloat(WindowStateId(window, "##scrollbar-progress"), 1.0F);
				}
				storage.SetInt(WindowStateId(window, "##scrollbar-settled-frame"), settled ? GImGui->FrameCount : -2);
				if (settled || !rowAnimationsEnabled) phase = target;
				storage.SetFloat(WindowStateId(window, "##scrollbar-value"), phase);
				if (window->ScrollbarY && phase > 0.0F)
				{
					// 与本库 ScrollbarEx 的几何保持一致；只缓存退出装饰，不扫描正文顶点。
					ImRect rail = ImGui::GetWindowScrollbarRect(window, ImGuiAxis_Y);
					const float padding = ImTrunc((std::min)(ImGui::GetStyle().ScrollbarPadding, (std::min)(rail.GetWidth(), rail.GetHeight()) * 0.5F));
					rail.Expand(-padding);
					const float visible = static_cast<float>(static_cast<ImS64>(window->InnerRect.GetHeight()));
					const float total = static_cast<float>(static_cast<ImS64>(window->ContentSize.y + window->WindowPadding.y * 2.0F));
					const float height = static_cast<float>(static_cast<int>(std::clamp(rail.GetHeight() * visible / (std::max)(1.0F, (std::max)(visible, total)),
						(std::min)(rail.GetHeight(), ImGui::GetStyle().GrabMinSize), rail.GetHeight())));
					const float ratio = std::clamp(static_cast<float>(static_cast<ImS64>(window->Scroll.y)) / (std::max)(1.0F, total - visible), 0.0F, 1.0F);
					const float top = rail.Min.y + ratio * (rail.GetHeight() - height);
					storage.SetFloat(WindowStateId(window, "##scrollbar-thumb-top"), (top - window->Pos.y) / Pixels(1.0F));
					storage.SetFloat(WindowStateId(window, "##scrollbar-thumb-bottom"), (top + height - window->Pos.y) / Pixels(1.0F));
					const ImGuiID scrollbarId = ImGui::GetWindowScrollbarID(window, ImGuiAxis_Y);
					storage.SetInt(WindowStateId(window, "##scrollbar-thumb-state"), GImGui->ActiveId == scrollbarId ? 2 : GImGui->HoveredId == scrollbarId ? 1 : 0);
				}
				else if (!window->ScrollbarY && phase > 0.0001F)
				{
					const float reserve = Pixels(ScrollbarTrackSize) * phase;
					window->ScrollbarSizes.x = reserve;
					window->DecoOuterSizeX2 += reserve;
					window->InnerRect.Max.x -= reserve;
					if (window->ContentSizeExplicit.x == 0.0F)
					{
						window->WorkRect.Max.x -= reserve;
						window->ParentWorkRect.Max.x -= reserve;
						window->ContentRegionRect.Max.x -= reserve;
					}
					window->InnerClipRect.Max.x = (std::min)(window->InnerClipRect.Max.x,
						ImFloor(window->InnerRect.Max.x - window->WindowBorderSize * 0.5F));
					const float top = window->Pos.y + Pixels(storage.GetFloat(WindowStateId(window, "##scrollbar-thumb-top")));
					const float bottom = (std::min)(window->Pos.y + window->Size.y,
						window->Pos.y + Pixels(storage.GetFloat(WindowStateId(window, "##scrollbar-thumb-bottom"))));
					window->DrawList->PushClipRect(window->OuterRectClipped.Min, window->OuterRectClipped.Max, false);
					if (bottom > top && reserve > 0.0F)
						window->DrawList->AddRectFilled({ window->InnerRect.Max.x + ImTrunc(Pixels(ScrollbarPadding) * phase), top },
							{ window->Pos.x + window->Size.x - ImTrunc(Pixels(ScrollbarPadding) * phase), bottom },
							ImGui::GetColorU32(static_cast<ImGuiCol>(ImGuiCol_ScrollbarGrab + storage.GetInt(WindowStateId(window, "##scrollbar-thumb-state")))), Pixels(2.0F));
					window->DrawList->PopClipRect();
					// Begin 已压入 inner clip，内容绘制与真正 item 可用宽一起过渡。
					if (GImGui->CurrentWindow == window)
					{
						ImGui::PopClipRect(); ImGui::PushClipRect(window->InnerClipRect.Min, window->InnerClipRect.Max, true);
					}
				}
			}
			~ScrollbarStyleScope()
			{
				// Card/Expander 持有自己的 padding/bg 栈；独立滚动字段直接恢复，保持其 LIFO。
				ImGui::GetStyle().ScrollbarSize = previousSize;
				ImGui::GetStyle().ScrollbarPadding = previousPadding;
				for (int index = 0; index < 3; ++index) ImGui::GetStyle().Colors[ImGuiCol_ScrollbarGrab + index] = previousColors[index];
			}
		};
	}

	bool BeginScrollChild(const char* id, const ImVec2& size, ImGuiChildFlags childFlags, ImGuiWindowFlags flags, bool resetToTop, bool settleScrollbarLayout, bool stableBodyLayout, float visualAlpha, PageMotionState* motion)
	{
		auto* existing=ChildWindow(id);
		if (resetToTop && existing) Scroll::ResetWindow(existing);
		if (resetToTop) ImGui::SetNextWindowScroll({0,0});
		// 正文宽度是当前布局预算，不继承AutoResize子页上一帧的旧宽度。
		const float bodyContentWidth = (std::max)(0.0F, ImTrunc(size.x) - ImGui::GetStyle().WindowPadding.x * 2.0F);
		if (stableBodyLayout) ImGui::SetNextWindowContentSize({bodyContentWidth, 0});
		if (stableBodyLayout && motion && existing)
		{
			auto& state = *motion;
			const bool userScroll = MotionInput(state.bounds, true) || ImGui::IsAnyMouseDown()
				|| ImGui::GetIO().MouseWheel != 0 || ImGui::GetIO().MouseWheelH != 0 || Scroll::Animating();
			if (userScroll || resetToTop) state.pinnedBottom = false;
			const bool resized = state.owner == existing->ID && (state.viewport.x != ImTrunc(size.x) || state.viewport.y != ImTrunc(size.y));
			if (resized)
			{
				state.contentHeight = state.predictedDelta = 0; state.pinnedBottom = false;
				for (auto& [key, condition] : state.conditions)
					if (condition.generation == state.generation)
					{ condition.reveal.Reset(condition.reveal.target); condition.height = condition.occupied = 0; }
			}
			if (state.owner == existing->ID && state.contentHeight > 0 && !resized)
			{
				// AutoResizeY的native测高晚一帧；使用已提交真实内容和本帧条件增量消除贴底漂移。
				ImGui::SetNextWindowContentSize({bodyContentWidth, (std::max)(0.0F, state.contentHeight + state.predictedDelta)});
				if (state.pinnedBottom && !userScroll)
					ImGui::SetNextWindowScroll({0, (std::max)(0.0F, state.contentHeight + state.predictedDelta
							+ existing->WindowPadding.y * 2.0F - existing->InnerRect.GetHeight())});
			}
		}
		auto* parent = ImGui::GetCurrentWindow();
		settleScrollbarLayout |= parent->StateStorage.GetInt(WindowStateId(parent, "##scrollbar-settled-frame"), -2) == GImGui->FrameCount;
		ScrollbarStyleScope scrollbar(existing, !(flags & ImGuiWindowFlags_NoMouseInputs), settleScrollbarLayout || stableBodyLayout, visualAlpha);
		const bool visible = ImGui::BeginChild(id, size, childFlags, flags);
		auto* window = ImGui::GetCurrentWindow();
		scrollbar.Finish(window);
		if (stableBodyLayout && window->ScrollbarY)
		{
			// 轨道占用现有右侧gutter，不再随出现/消失挤压正文；须在任何内容item提交前执行一次。
			const float compensation = (std::min)(window->ScrollbarSizes.x, window->WindowPadding.x);
			window->InnerRect.Max.x += compensation;
			window->ScrollMax.x = (std::max)(0.0F, window->ScrollMax.x - compensation);
			const float previousScroll = window->Scroll.x;
			window->Scroll.x = (std::min)(window->Scroll.x, window->ScrollMax.x);
			const float rebase = previousScroll - window->Scroll.x;
			// native内容范围也须使用同一gutter预算，否则看不到横条仍能被水平滚轮移走8DIP。
			window->WorkRect.Min.x += rebase; window->WorkRect.Max.x += rebase;
			window->ParentWorkRect.Min.x += rebase; window->ParentWorkRect.Max.x += rebase;
			window->ContentRegionRect.Min.x += rebase; window->ContentRegionRect.Max.x += rebase;
			window->DC.CursorStartPos.x += rebase; window->DC.CursorPos.x += rebase;
			window->DC.CursorMaxPos.x += rebase; window->DC.CursorPosPrevLine.x += rebase;
			window->DC.Indent.x += rebase;
		}
		return visible;
	}

	bool BeginScrollPopupModal(const char* id, ImGuiWindowFlags flags)
	{
		const ImGuiID popupId = ImGui::GetID(id);
		ImGuiWindow* window = nullptr;
		for (const auto& popup : GImGui->OpenPopupStack) if (popup.PopupId == popupId) window = popup.Window;
		ScrollbarStyleScope scrollbar(window);
		const bool visible = ImGui::BeginPopupModal(id, nullptr, flags);
		if (visible) scrollbar.Finish(ImGui::GetCurrentWindow());
		return visible;
	}

	void RenderEdidCard(const char* text)
	{
		const float width = ImGui::GetContentRegionAvail().x;
		const float padding = Pixels(ImFluent::GetStyle().CardPadding);
		const float textWidth = (std::max)(1.0F, width - padding * 2.0F);
		const float textHeight = TextHeight(text, textWidth);
		const float height = std::ceil(textHeight + padding * 2.0F);
		// 显式约束当前排版的完整高度，避免 AutoResizeY 使用上一帧测量。
		ImGui::SetNextWindowSizeConstraints({ 0.0F, height }, { FLT_MAX, height });
		ImGui::SetNextWindowContentSize({ 0.0F, textHeight });
		if (BeginCard("##display-edid", { width, height })) Text(text);
		EndCard();
	}

	void PageHeader(const char* title, const char* description)
	{
		PageBlockScope motion("##page-header");
		Text(title, ImFluentTextStyle_Title);
		if (description && *description)
			Text(description, ImFluentTextStyle_Body, TextSecondary);
	}

	bool PageHeaderWithLink(const char* title, const char* description, const char* linkLabel)
	{
		PageBlockScope motion("##page-header");
		Text(title, ImFluentTextStyle_Title);
		if (description && *description)
		{
			// 说明按自然宽度占位，链接用正文字号接在同一行，与主页“QQ + 号码”同一排布。
			const float width = TextWidth(description);
			TextAt(description, ImGui::GetCursorScreenPos(), width, ImFluentTextStyle_Body, TextSecondary);
			ImGui::Dummy({ width, Pixels(BodyText.lineHeight) });
			ImGui::SameLine(0.0F, Pixels(8.0F));
		}
		ImFluent::PushFont(ImFluentTextStyle_Body, BodyText.size);
		const bool pressed = ImFluent::HyperlinkButton((std::string(linkLabel) + "###page-header-link").c_str());
		ImFluent::PopFont();
		return pressed;
	}

	void SectionHeader(const char* title)
	{
		PageBlockScope motion("##section-header", true);
		AdvanceGap(SectionGap);
		Text(title, ImFluentTextStyle_BodyStrong);
		AdvanceGap(8.0F);
	}

	void PageContentStart()
	{
		AdvanceGap(24.0F);
	}

	float ControlTextWidth(const char* text)
	{
		ControlFontScope font;
		return ImGui::CalcTextSize(text ? text : "", nullptr, true).x;
	}

	float ButtonWidth(const char* label)
	{
		return (std::max)(72.0F, ControlTextWidth(label) / Pixels(1.0F) + 32.0F);
	}

	namespace
	{
		float PredictConditionalHeight(PageMotionState& state, ImGuiID key)
		{
			auto& condition = state.conditions.at(key);
			if (condition.predictionFrame == ImGui::GetFrameCount()) return condition.predicted;
			float full = condition.height;
			for (auto& [childKey, child] : state.conditions)
				if (child.parent == key && child.generation == state.generation && child.frame == ImGui::GetFrameCount() - 1)
					full += PredictConditionalHeight(state, childKey) - child.occupied;
			condition.predicted = std::round((std::max)(0.0F, full) * condition.reveal.value);
			condition.predictionFrame = ImGui::GetFrameCount();
			return condition.predicted;
		}
	}

	void ConfigurePageMotion(PageMotionState& state, std::uint64_t routeKey, bool opening, bool reset, std::uint64_t layoutRevision, bool exiting)
	{
		const auto context = reinterpret_cast<std::uintptr_t>(ImGui::GetCurrentContext());
		if (state.context != context) { state = {}; state.context = context; }
		const bool newFrame = state.frame != ImGui::GetFrameCount();
		const auto& io = ImGui::GetIO();
		const auto atlas = reinterpret_cast<std::uintptr_t>(io.Fonts);
		const auto font = reinterpret_cast<std::uintptr_t>(io.Fonts->Fonts.empty() ? nullptr : io.Fonts->Fonts[0]);
		const float scale = ImGui::GetStyle().FontScaleDpi;
		const bool layoutChanged = state.initialized && (state.layoutRevision != layoutRevision
			|| state.layoutAtlas != atlas || state.layoutFont != font || state.layoutScale != scale);
		if (layoutChanged)
		{
			// 字体/语言/倍率只重测几何，不制造新的导航或沿用旧高度预测。
			state.contentHeight = 0; state.pinnedBottom = false;
			for (auto& [key, condition] : state.conditions)
			{ condition.reveal.Reset(condition.reveal.target); condition.height = condition.occupied = 0; }
		}
		state.layoutRevision = layoutRevision; state.layoutAtlas = atlas; state.layoutFont = font; state.layoutScale = scale;
		const bool changed = !state.initialized || state.route != routeKey || reset;
		if (changed)
		{
			state.route = routeKey; ++state.generation; state.initialized = true;
			state.elapsed = rowAnimationsEnabled && !opening ? 0.0F : PageMotionTiming::Total;
			state.hadBlocks = false; state.owner = 0; state.contentHeight = 0; state.pinnedBottom = false;
			state.blockProgress.clear();
		}
		else if (!exiting && state.frame != ImGui::GetFrameCount() && state.hadBlocks)
			state.elapsed = (std::min)(PageMotionTiming::Total, state.elapsed + rowAnimationDelta * rowAnimationRate);
		// 开屏结束只恢复页面，不再派发一轮逐块入场；取消输入不消费原始事件。
		if (opening || !rowAnimationsEnabled || (!changed && !exiting && MotionInput(state.bounds, true))) state.elapsed = PageMotionTiming::Total;
		state.opening = opening; state.exiting = exiting; state.frame = ImGui::GetFrameCount(); state.visibleOrder = 0;
		state.navigationFrame = changed; state.lastBlockTop = -1.0e20F;
		state.blockOccurrences.clear(); mergedDrawRanges.clear();
		if (state.elapsed >= PageMotionTiming::FadeEnd) state.blockProgress.clear();
		state.predictedDelta = 0.0F;
		// 先推进已登记的条件高度，再开始正文布局；首个目标变化帧只登记目标和测高。
		for (auto& [key, condition] : state.conditions)
			if (newFrame && !layoutChanged && condition.generation == state.generation && condition.frame == ImGui::GetFrameCount() - 1)
				condition.reveal.Advance(exiting ? 0.0F : rowAnimationDelta, 0.180F / rowAnimationRate, rowAnimationsEnabled && !opening);
		for (auto& [key, condition] : state.conditions)
			if (condition.parent == 0 && condition.generation == state.generation && condition.frame == ImGui::GetFrameCount() - 1)
				state.predictedDelta += PredictConditionalHeight(state, key) - condition.occupied;
	}

	void ApplyGroupOpacity(ImGuiWindow* window, float opacity)
	{
		if (window) CommitOpacityGroup(window, 0, 0, 0, opacity);
	}

	void SuppressDepartingPageInput(const PageMotionState& state)
	{
		auto* owner = ImGui::FindWindowByID(state.owner);
		if (!owner) return;
		auto belongs = [owner](ImGuiWindow* window) {
			for (; window; window = window->ParentWindow) if (window == owner) return true;
			return false;
		};
		auto& context = *GImGui;
		// 只撤销旧正文的输入归属，不把控件变灰，也不影响侧栏和标题栏操作。
		if (belongs(context.ActiveIdWindow)) ImGui::ClearActiveID();
		// NewFrame的hover仍可能来自上一帧，首个淡出帧也不能重新取得旧Slider。
		if (belongs(context.HoveredWindow)) context.HoveredWindow = nullptr;
		if (belongs(context.HoveredWindowUnderMovingWindow)) context.HoveredWindowUnderMovingWindow = nullptr;
		// 滚轮/导航可能已在NewFrame排队，只清理旧正文及其上一帧实际子树。
		auto clearScrollTargets = [](auto&& self, ImGuiWindow* window) -> void {
			window->ScrollTarget = { FLT_MAX, FLT_MAX };
			for (auto* child : window->DC.ChildWindows) self(self, child);
		};
		clearScrollTargets(clearScrollTargets, owner);
		if (belongs(context.NavWindow))
		{
			context.NavId = context.NavActivateId = context.NavActivateDownId = 0;
			context.NavActivatePressedId = context.NavNextActivateId = 0;
		}
	}

	void ResumeSkippedPageOpening()
	{
		// 首次实际布局不容纳字标时改播普通页面入场，用户主动取消仍由原开屏落定。
		if (activePageMotion && activePageMotion->opening)
		{
			activePageMotion->opening = false;
			activePageMotion->elapsed = 0.0F;
		}
	}

	float PageScrollbarAlpha(const PageMotionState& state)
	{
		// 滑块随正文入场渐显；离页时由调用方叠加同一退场透明度。
		return rowAnimationsEnabled && !state.opening ? MotionEase(state.elapsed / PageMotionTiming::FadeEnd) : 1.0F;
	}

	void BeginPageMotion(PageMotionState& state)
	{
		IM_ASSERT(activePageMotion == nullptr);
		activePageMotion = &state; pageMotionOwner = ImGui::GetCurrentWindow(); pageMotionDepth = 0;
		const auto bounds = pageMotionOwner->Rect();
		// 命中范围包含尚未可见的native轨道，按下先落定再由同一原生控件处理。
		state.bounds = { bounds.Min.x, bounds.Min.y, bounds.Max.x, bounds.Max.y };
		if (!state.navigationFrame && !state.exiting && MotionInput(state.bounds, true)) state.elapsed = PageMotionTiming::Total;
		pageMotionUserScroll = ImGui::GetIO().MouseWheel != 0.0F || ImGui::IsAnyMouseDown()
			|| MotionInput(state.bounds, false) || Scroll::Animating();
		const bool atBottom = pageMotionOwner->ScrollMax.y > 0.0F
			&& std::abs(pageMotionOwner->Scroll.y - pageMotionOwner->ScrollMax.y) <= Pixels(1.0F);
		if (pageMotionUserScroll) state.pinnedBottom = false;
		else if (atBottom) state.pinnedBottom = true;
	}

	void EndPageMotion()
	{
		IM_ASSERT(pageMotionDepth == 0 && conditionalMotionDepth == 0 && cardMotionScopes.empty());
		float bottom = pageMotionOwner->DC.CursorStartPos.y;
		bool measuredChild = false;
		for (auto* child : pageMotionOwner->DC.ChildWindows)
			if (child->Active && child->LastFrameActive == GImGui->FrameCount && (child->ChildFlags & ImGuiChildFlags_AutoResizeY))
			{
				bottom = (std::max)(bottom, child->DC.CursorMaxPos.y + child->WindowPadding.y);
				measuredChild = true;
			}
		if (!measuredChild) bottom = pageMotionOwner->DC.CursorMaxPos.y;
		activePageMotion->contentHeight = (std::max)(0.0F, bottom - pageMotionOwner->DC.CursorStartPos.y);
		activePageMotion->owner = pageMotionOwner->ID;
		activePageMotion->viewport = pageMotionOwner->Size;
		// 名称控件离页/隐藏后不再提交，不能让旧弹层保留输入归属。
		if (trackedBelowPopup.context == reinterpret_cast<std::uintptr_t>(GImGui)
			&& trackedBelowPopup.frame != GImGui->FrameCount)
		{
			CloseBelowPopup(trackedBelowPopup.id, false);
			trackedBelowPopup = {};
		}
		activePageMotion = nullptr; pageMotionOwner = nullptr;
	}

	PageBlockScope::PageBlockScope(const char* id, bool section) : section_(section)
	{
		if (!activePageMotion || pageMotionDepth != 0) return;
		state_ = activePageMotion; window_ = ImGui::GetCurrentWindow(); id_ = window_->GetID(id);
		origin_ = ImGui::GetCursorScreenPos(); firstVertex_ = window_->DrawList->VtxBuffer.Size;
		firstIndex_ = window_->DrawList->IdxBuffer.Size; firstChild_ = window_->DC.ChildWindows.Size;
		++pageMotionDepth;
	}

	PageBlockScope::PageBlockScope(PageBlockScope&& other) noexcept
		: state_(std::exchange(other.state_, nullptr)), window_(other.window_), origin_(other.origin_),
		firstVertex_(other.firstVertex_), firstIndex_(other.firstIndex_), firstChild_(other.firstChild_),
		opacity_(other.opacity_), id_(other.id_), section_(other.section_) {}

	PageBlockScope::~PageBlockScope() { Finish(); }

	void PageBlockScope::Finish()
	{
		if (!state_) return;
		--pageMotionDepth;
		const float bottom = (std::max)(origin_.y, window_->DC.CursorPos.y);
		const auto& clip = pageMotionOwner->ClipRect;
		if (!window_->SkipItems && origin_.y < clip.Max.y && bottom > clip.Min.y)
		{
			const int order = std::abs(origin_.y - state_->lastBlockTop) <= Pixels(1.0F)
				? state_->lastBlockOrder : state_->visibleOrder;
			const float delay = (std::min)(PageMotionTiming::MaxDelay, order * PageMotionTiming::Stagger);
			if (!section_) state_->visibleOrder = (std::max)(state_->visibleOrder, order + 1);
			state_->lastBlockTop = origin_.y; state_->lastBlockOrder = order;
			state_->hadBlocks = true;
			const bool animated = rowAnimationsEnabled && !state_->opening;
			float position = animated ? MotionEase((state_->elapsed - delay) / PageMotionTiming::Move) : 1.0F;
			const float fade = std::clamp((state_->elapsed - delay) / PageMotionTiming::Fade, 0.0F, 1.0F);
			// 透明度单独走平滑S曲线，避免位移到位时文字也瞬间变为全实。
			float alpha = animated ? fade * fade * (3.0F - 2.0F * fade) : 1.0F;
			if (state_->elapsed < PageMotionTiming::FadeEnd && !state_->opening)
			{
				const int occurrence = state_->blockOccurrences[id_]++;
				const ImGuiID key = ImHashData(&occurrence, sizeof(occurrence), id_);
				auto& previous = state_->blockProgress[key];
				// 异步提示插到前方时顺序号会改变，同一可见块不能因此向后退或重新变淡。
				alpha = previous.opacity = (std::max)(previous.opacity, alpha);
				position = previous.position = (std::max)(previous.position, position);
			}
			const float offset = Pixels(12.0F) * (1.0F - position);
			// 仅平移当前块的新顶点及其本帧 child；真实占位与事件保持唯一终态布局。
			if (offset != 0.0F)
			{
				OffsetMotionDraw(window_, firstVertex_, offset);
				OffsetMergedClips(window_->DrawList, firstIndex_, offset);
				for (int index = firstChild_; index < window_->DC.ChildWindows.Size; ++index)
				{
					auto* child = window_->DC.ChildWindows[index];
					if (child->Active && child->LastFrameActive == GImGui->FrameCount) OffsetMotionChild(child, offset);
				}
			}
			// 位移完成后整块合成一次；同范围的条件显隐透明度已乘入，不重复嵌套。
			CommitOpacityGroup(window_, firstIndex_, firstVertex_, firstChild_, alpha * opacity_);
		}
		mergedDrawRanges.clear();
		state_ = nullptr;
	}

	namespace
	{
		ConditionalMotionState* PrepareConditionalMotion(ImGuiID key, bool visible)
		{
			if (!activePageMotion) return nullptr;
			auto& condition = activePageMotion->conditions[key];
			if (condition.generation != activePageMotion->generation)
			{
				condition.generation = activePageMotion->generation;
				condition.reveal.Reset(visible ? 1.0F : 0.0F); condition.height = condition.occupied = 0.0F;
			}
			condition.reveal.Target(visible ? 1.0F : 0.0F);
			if (!rowAnimationsEnabled || activePageMotion->opening) condition.reveal.Reset(visible ? 1.0F : 0.0F);
			return &condition;
		}
	}

	ConditionalBlock::ConditionalBlock(const char* id, bool visible) : block_(id), visible_(visible)
	{
		if (!activePageMotion) { render_ = visible; return; }
		window_ = ImGui::GetCurrentWindow(); accountHeight_ = conditionalMotionDepth == 0;
		const ImGuiID local = window_->GetID(id);
		const ImGuiID key = ImHashData(&activePageMotion->route, sizeof(activePageMotion->route), local);
		motion_ = PrepareConditionalMotion(key, visible);
		motion_->parent = conditionalMotionParents.empty() ? 0 : conditionalMotionParents.back();
		motion_->frame = ImGui::GetFrameCount();
		render_ = visible || motion_->reveal.value > 0.0F;
		origin_ = ImGui::GetCursorScreenPos();
		if (!render_)
		{
			if (accountHeight_ && motion_->height > 0.0F) CompensateConditionalHeight(window_, origin_.y, motion_->occupied, 0.0F);
			motion_->occupied = 0.0F;
			return;
		}
		previousMaximum_ = window_->DC.CursorMaxPos;
		firstChild_ = window_->DC.ChildWindows.Size; firstVertex_ = window_->DrawList->VtxBuffer.Size;
		firstIndex_ = window_->DrawList->IdxBuffer.Size;
		++conditionalMotionDepth; conditionalMotionParents.push_back(key);
		// 保留原条件分支的真实游标布局；额外EndGroup会把已裁剪子块的旧Rect和间距重新算入父高度。
		ImGui::PushStyleVar(ImGuiStyleVar_DisabledAlpha, 1.0F);
		ImGui::BeginDisabled(!visible || motion_->reveal.value < 0.9999F); disabled_ = true;
	}

	const char* ConditionalBlock::RetainText(const char* key, const char* current)
	{
		if (!motion_) return current ? current : "";
		auto& text = motion_->text[ImHashStr(key)];
		if (visible_) text = current ? current : "";
		return text.c_str();
	}

	ConditionalBlock::~ConditionalBlock()
	{
		if (!motion_ || !render_) return;
		if (disabled_) { ImGui::EndDisabled(); ImGui::PopStyleVar(); }
		--conditionalMotionDepth; conditionalMotionParents.pop_back();
		const float fullHeight = (std::max)(0.0F, window_->DC.CursorPos.y - origin_.y);
		const float value = rowAnimationsEnabled ? motion_->reveal.value : (visible_ ? 1.0F : 0.0F);
		// 预测和实际占位使用同一物理像素取整，避免native滚动取整逐帧累积。
		const float height = std::round(fullHeight * value);
		const float oldHeight = motion_->occupied;
		const bool continuing = motion_->height > 0.0F;
		motion_->height = fullHeight; motion_->occupied = height;
		if (value < 0.9999F)
		{
			ClipConditionalDraw(window_, firstIndex_, origin_.y, origin_.y + height);
			for (int index = firstChild_; index < window_->DC.ChildWindows.Size; ++index)
				ClipConditionalChild(window_->DC.ChildWindows[index], origin_.y, origin_.y + height);
			window_->DrawList->AddDrawCmd();
			// 自身就是顶层块时交给块在位移后一并合成；嵌套条件块单独成组，外层再整体合成。
			if (block_.Active()) block_.MultiplyOpacity(value);
			else CommitOpacityGroup(window_, firstIndex_, firstVertex_, firstChild_, value);
			window_->DC.CursorPos = { origin_.x, origin_.y + height };
			window_->DC.CursorMaxPos.y = (std::max)(previousMaximum_.y, origin_.y + height);
			window_->DC.CursorPosPrevLine = window_->DC.CursorPos;
			window_->DC.CurrLineSize = window_->DC.PrevLineSize = { 0.0F, 0.0F };
			window_->DC.IsSameLine = window_->DC.IsSetPos = false;
		}
		if (accountHeight_ && continuing) CompensateConditionalHeight(window_, origin_.y, oldHeight, height);
	}

	void ConfigureRowAnimations(float delta, bool enabled, float rate)
	{
		rowAnimationDelta = std::isfinite(delta) ? std::clamp(delta, 0.0F, 0.25F) : 0.0F;
		rowAnimationRate = std::isfinite(rate) ? std::clamp(rate, 0.1F, 5.0F) : 1.0F;
		rowAnimationsEnabled = enabled;
		if (!enabled && activePageMotion)
		{
			activePageMotion->elapsed = PageMotionTiming::Total;
			for (auto& [id, condition] : activePageMotion->conditions) condition.reveal.Reset(condition.reveal.target);
		}
	}

	namespace
	{
		// SetNextRowTitleChip 登记、下一次 SettingRow 取走的标题胶囊。
		struct PendingTitleChip
		{
			std::string text;
			ChipTone tone = ChipTone::Neutral;
		} pendingTitleChip;
	}

	void SetNextRowTitleChip(const char* text, ChipTone tone)
	{
		pendingTitleChip.text = text ? text : "";
		pendingTitleChip.tone = tone;
	}

	namespace
	{
		thread_local RowLocator* activeLocator = nullptr;
	}

	void SetRowLocator(RowLocator* locator)
	{
		activeLocator = locator;
	}

	void LocateRow(const char* id, const ImVec2& topLeft, const ImVec2& bottomRight)
	{
		auto* locator = activeLocator;
		if (!locator || locator->found || !id) return;
		const bool grouped = !locator->group.empty();
		const char* expected = grouped ? locator->group[locator->matched] : locator->id;
		if (!expected || std::strcmp(expected, id) != 0) return;

		// 每行在自己的入场动效范围内绘制，搜索与关联入口共用高亮时钟。
		const float alpha = rowAnimationsEnabled && !locator->reveal && locator->highlightUntil > 0.0
			? MotionEase(static_cast<float>(locator->highlightUntil - ImGui::GetTime()) / 0.2F) : 1.0F;
		ImGui::GetWindowDrawList()->AddRect(topLeft, bottomRight, ImGui::GetColorU32(GetPalette().accent, alpha),
			Pixels(4.0F), 0, Pixels(2.0F));

		if (locator->matched++ == 0) locator->top = topLeft.y;
		locator->bottom = bottomRight.y;
		if (grouped && locator->matched < locator->group.size()) return;
		locator->found = true;
		auto* owner = locator->scroll;
		if (!locator->reveal || !owner) return;
		// 自适应子窗口只排版。最后一行提交后一次定位，避免贴底补偿在下一帧覆盖目标。
		if (owner == pageMotionOwner && activePageMotion) activePageMotion->pinnedBottom = false;
		const bool alignTop = grouped && locator->bottom - locator->top > owner->InnerRect.GetHeight();
		const float anchor = alignTop ? locator->top : (locator->top + locator->bottom) * 0.5F;
		ImGui::SetScrollFromPosY(owner, anchor - owner->Pos.y, alignTop ? 0.0F : 0.5F);
	}

	void SettingRow(const char* id, const char* title, const char* description,
		const char* glyph, float actionWidthDip, float actionHeightDip,
		const std::function<void(const LayoutRect&)>& action, ImU32 fill, ImU32 border, ImTextureID iconTexture, ImU32 iconTint, bool keepDescriptionInline, const char* note, bool showNoteIcon, const InlineRowContent* inlineContent,
		bool keepNoteAsInfo)
	{
		PageBlockScope motion(id);
		// 并联卡片内的位置：非末行不留行间距，下一行紧贴其下边开始。
		const bool grouped = rowGroup.count > 0;
		const bool groupFirst = !grouped || rowGroup.index == 0;
		const bool groupLast = !grouped || rowGroup.index + 1 >= rowGroup.count;
		if (grouped) ++rowGroup.index;
		const PendingTitleChip titleChip = std::exchange(pendingTitleChip, PendingTitleChip{});
		// 只有普通说明之外的补充才画 i；单独一段前提仍按原说明排版和着色。
		// 调用方显式要求时（如仅需“重启生效”提示的底层选项），无说明也保留 i 提示样式。
		if (!keepNoteAsInfo && (!description || !*description) && note && *note)
		{
			description = note;
			note = nullptr;
		}
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		const float initialCursorStartY = ImGui::GetCurrentWindow()->DC.CursorStartPos.y;
		const float width = ImGui::GetContentRegionAvail().x;
		const auto measure = MeasureRow(width / Pixels(1.0F), actionWidthDip,
			actionHeightDip, iconTexture != 0 || (glyph && *glyph));
		// Tween 保存在当前 ImGui 窗口的稳定行 ID 下，随会话销毁，不残留跨 context 指针。
		ImGui::PushID(id);
		auto* storage = ImGui::GetStateStorage();
		const auto valueId = ImGui::GetID("##description-value");
		const auto targetId = ImGui::GetID("##description-target");
		const auto startId = ImGui::GetID("##description-start");
		const auto progressId = ImGui::GetID("##description-progress");
		const auto frameId = ImGui::GetID("##description-frame");
		NavigationTween tween(storage->GetFloat(valueId));
		tween.target = storage->GetFloat(targetId);
		tween.start = storage->GetFloat(startId);
		tween.progress = storage->GetFloat(progressId);
		const int frame = ImGui::GetFrameCount(), previousFrame = storage->GetInt(frameId, -2);
		const bool hasDescription = (description && *description) || (note && *note);
		const float threshold = DescriptionMinimumWidth
			+ (tween.target > 0.5F ? DescriptionWidthHysteresis : 0.0F);
		// 图片内容行可固定说明在左列，避免窄窗通用退让把文字排到二维码下方。
		const bool below = !keepDescriptionInline && hasDescription && !measure.stacked && measure.actionWidth > 0.0F
			&& measure.textWidth < threshold;
		if (previousFrame < 0 || measure.stacked || !hasDescription) tween.Reset(below ? 1.0F : 0.0F);
		tween.Target(below ? 1.0F : 0.0F);
		// 页切换/隐藏期间不计入动画时长；同一帧重复测量不会推进两次。
		tween.Advance(previousFrame == frame - 1 ? rowAnimationDelta : 0.0F,
			0.160F / rowAnimationRate, rowAnimationsEnabled);
		storage->SetFloat(valueId, tween.value); storage->SetFloat(targetId, tween.target);
		storage->SetFloat(startId, tween.start); storage->SetFloat(progressId, tween.progress);
		storage->SetInt(frameId, frame);
		ImGui::PopID();
		const float titleHeight = TextHeight(title, Pixels(measure.textWidth));
		const float inlineDescriptionHeight = TextHeight(description, Pixels(measure.textWidth), ImFluentTextStyle_Caption);
		const float descriptionHeight = TextHeight(description,
			Pixels(DescriptionWidth(measure, tween.value)), ImFluentTextStyle_Caption);
		const float noteHeight = InfoTextHeight(note, Pixels(DescriptionWidth(measure, tween.value)), ImFluentTextStyle_Caption, showNoteIcon);
		const float inlineNoteHeight = InfoTextHeight(note, Pixels(measure.textWidth), ImFluentTextStyle_Caption, showNoteIcon);
		const auto row = ResolveRowWithNote(measure, titleHeight / Pixels(1.0F),
			descriptionHeight / Pixels(1.0F), inlineDescriptionHeight / Pixels(1.0F),
			noteHeight / Pixels(1.0F), inlineNoteHeight / Pixels(1.0F), tween.value);
		// 整行占位同时登记尾部间隙，最后一行后直接 EndChild 也不会越过内容边界。
		const float inlinePadding = inlineContent ? Pixels(ImFluent::GetStyle().CardPadding) : 0.0F;
		const float inlineWidth = (std::max)(1.0F, width - inlinePadding * 2.0F);
		const float inlineHeight = inlineContent && inlineContent->height ? (std::max)(0.0F, inlineContent->height(inlineWidth)) : 0.0F;
		const float fullInlineHeight = inlineContent ? inlinePadding * 2.0F + inlineHeight : 0.0F;
		float occupiedInlineHeight = fullInlineHeight;
		if (inlineContent && inlineContent->visibilityId)
		{
			ImGui::PushID(id);
			const ImGuiID local = ImGui::GetID(inlineContent->visibilityId);
			const ImGuiID key = activePageMotion ? ImHashData(&activePageMotion->route, sizeof(activePageMotion->route), local) : 0;
			const auto* condition = PrepareConditionalMotion(key, inlineContent->visible);
			occupiedInlineHeight = condition ? std::round(fullInlineHeight * condition->reveal.value)
				: inlineContent->visible ? fullInlineHeight : 0.0F;
			ImGui::PopID();
		}
		const float headerHeight = inlineContent && inlineContent->visibilityId
			? std::round(origin.y + Pixels(row.height)) - origin.y : Pixels(row.height);
		const float fullHeight = headerHeight + occupiedInlineHeight;
		// 组内行下边取整到物理像素，相邻两行共用同一条分割线位置；占位也登记到这条整数下边，
		// 避免下边进位后结束游标越过 ItemSize 登记的边界（子窗口末项 EndChild 断言）。
		const float rowBottom = grouped ? std::round(origin.y + fullHeight) : origin.y + fullHeight;
		const float groupedHeight = rowBottom - origin.y;
		ImGui::Dummy({ width, grouped ? groupedHeight + (groupLast ? Pixels(RowGap) : 0.0F)
			: inlineContent ? fullHeight + Pixels(RowGap) : Pixels(row.height + RowGap) });
		ImDrawList* draw = ImGui::GetWindowDrawList();
		const ImVec2 bottom(origin.x + width, rowBottom);
		if (grouped) DrawGroupedCardSurface(draw, origin, bottom, fill, border, Pixels(4.0F), groupFirst, groupLast);
		else DrawCardSurface(draw, origin, bottom, fill, border, Pixels(4.0F));
		LocateRow(id, origin, bottom);
		if (titleChip.text.empty())
			TextAt(title, { origin.x + Pixels(row.title.left), origin.y + Pixels(row.title.top) },
				Pixels(row.title.Width()));
		else
		{
			// 标题按单行处理：胶囊接在标题文字之后，标题过长时给胶囊让出位置。
			const float gap = Pixels(8.0F), chipWidth = StatusChipWidth(titleChip.text.c_str());
			const float titleWidth = (std::max)(1.0F, (std::min)(TextWidth(title), Pixels(row.title.Width()) - chipWidth - gap));
			const ImVec2 titlePosition{ origin.x + Pixels(row.title.left), origin.y + Pixels(row.title.top) };
			TextAt(title, titlePosition, titleWidth);
			const float chipHeight = Pixels(20.0F);
			DrawStatusChip(draw, titleChip.text.c_str(), { titlePosition.x + titleWidth + gap,
				titlePosition.y + (Pixels(BodyText.lineHeight) - chipHeight) * 0.5F }, chipHeight, titleChip.tone);
		}
		TextAt(description, { origin.x + Pixels(row.description.left), origin.y + Pixels(row.description.top) },
			Pixels(row.description.Width()), ImFluentTextStyle_Caption, TextSecondary);
		InfoTextAt(note, { origin.x + Pixels(row.note.left), origin.y + Pixels(row.note.top) },
			Pixels(row.note.Width()), ImFluentTextStyle_Caption, showNoteIcon);
		// PNG 默认保留原色，单色透明图案可由调用方显式指定前景色。
		if (iconTexture)
			draw->AddImage(iconTexture,
				{ origin.x + Pixels(row.icon.left), origin.y + Pixels(row.icon.top) },
				{ origin.x + Pixels(row.icon.right), origin.y + Pixels(row.icon.bottom) },
				{ 0.0F, 0.0F }, { 1.0F, 1.0F }, iconTint);
		else if (measure.hasIcon)
			ImFluent::DrawIcon(glyph,
				{ origin.x + Pixels(row.icon.left), origin.y + Pixels(row.icon.top) },
				{ origin.x + Pixels(row.icon.right), origin.y + Pixels(row.icon.bottom) }, RowGlyphSize, TextPrimary);
		const LayoutRect actionPixels{ origin.x + Pixels(row.action.left), origin.y + Pixels(row.action.top),
			origin.x + Pixels(row.action.right), origin.y + Pixels(row.action.bottom) };
		ImGui::PushID(id);
		ImGui::SetCursorScreenPos({ actionPixels.left, actionPixels.top });
		ImGui::PushItemWidth((std::max)(1.0F, actionPixels.Width()));
		action(actionPixels);
		ImGui::PopItemWidth();
		ImGui::PopID();
		if (inlineContent)
		{
			const float divider = std::round(origin.y + Pixels(row.height));
			const auto renderInline = [&] {
				draw->AddLine({ origin.x + 1.0F, divider }, { bottom.x - 1.0F, divider }, border, 1.0F);
				const LayoutRect body{ origin.x + inlinePadding, divider + inlinePadding,
					bottom.x - inlinePadding, divider + inlinePadding + inlineHeight };
				ImGui::SetCursorScreenPos({ body.left, body.top });
				if (inlineContent->render) inlineContent->render(body);
			};
			if (inlineContent->visibilityId)
			{
				// 外框先按同一个条件进度测高；仅内联内容交给原条件块裁剪/渐隐。
				ImGui::SetCursorScreenPos({ origin.x, divider }); ImGui::PushID(id);
				if (ConditionalBlock block{ inlineContent->visibilityId, inlineContent->visible }; block)
				{
					renderInline();
					ImGui::SetCursorScreenPos({ origin.x, divider + fullInlineHeight });
				}
				ImGui::PopID();
			}
			else renderInline();
		}
		// 视口上方的条件高度变化会同步重基准布局，结束游标不能覆盖这次补偿（内联区内部的条件块同理）。
		const float conditionalOffset = inlineContent
			? ImGui::GetCurrentWindow()->DC.CursorStartPos.y - initialCursorStartY : 0.0F;
		// ItemSize 会截到物理像素；结束游标使用同一取整，避免分数 DPI 多出半像素。
		ImGui::SetCursorScreenPos({ origin.x, (groupLast ? std::floor(bottom.y + Pixels(RowGap)) : bottom.y) + conditionalOffset });
	}

	bool ToggleAction(const LayoutRect& bounds, bool& value)
	{
		// 状态文本由页面传递到行左侧时也能保持开关末端在同一条轴上。
		ImGui::SetCursorScreenPos({ bounds.right - Pixels(40.0F), bounds.top + (bounds.Height() - Pixels(20.0F)) * 0.5F });
		return ToggleSwitch("##toggle", &value);
	}

	bool SliderAction(const LayoutRect& bounds, float& value, float minimum,
		float maximum, bool& active)
	{
		char percentage[24];
		ImFormatString(percentage, IM_ARRAYSIZE(percentage), "%d%%", static_cast<int>(std::round(value * 100.0F)));
		const float numberWidth = Pixels(40.0F);
		TextAt(percentage, { bounds.left, bounds.top + Pixels(6.0F) }, numberWidth);
		ImGui::SetCursorScreenPos({ bounds.left + numberWidth + Pixels(12.0F), bounds.top });
		ImGui::SetNextItemWidth((std::max)(Pixels(24.0F), bounds.Width() - numberWidth - Pixels(12.0F)));
		const bool changed = Slider("##slider", &value, minimum, maximum, "%.2f");
		active = ImGui::IsItemActive();
		value = std::round(value * 100.0F) / 100.0F;
		return changed;
	}

	bool SliderResetAction(const LayoutRect& bounds, float& value, float minimum,
		float maximum, bool& active, bool& reset, const char* resetTooltip, const char* format)
	{
		char output[64];
		if (format) ImFormatString(output, IM_ARRAYSIZE(output), format, value);
		else ImFormatString(output, IM_ARRAYSIZE(output), "%d%%", static_cast<int>(std::round(value * 100.0F)));
		const float numberWidth = (std::min)(Pixels(72.0F), (std::max)(Pixels(40.0F), TextWidth(output)));
		const float resetSize = Pixels(ControlHeight);
		const float gap = Pixels(12.0F);
		TextAt(output, { bounds.left, bounds.top + Pixels(6.0F) }, numberWidth);
		ImGui::SetCursorScreenPos({ bounds.left + numberWidth + gap, bounds.top });
		ImGui::SetNextItemWidth((std::max)(Pixels(24.0F), bounds.Width() - numberWidth - resetSize - gap * 2.0F));
		const bool changed = Slider("##slider", &value, minimum, maximum, format ? format : "%.2f");
		active = ImGui::IsItemActive();
		ImGui::SetCursorScreenPos({ bounds.right - resetSize, bounds.top });
		reset = IconButton("##reset", "\uf13d", { resetSize, resetSize });
		if (resetTooltip && ImGui::IsItemHovered()) ImFluent::SetItemTooltip("%s", resetTooltip);
		return changed;
	}

	bool Button(const char* label, const ImVec2& size)
	{
		ControlFontScope font;
		return ImFluent::Button(label, ResolveButtonSize(label, size));
	}

	bool CopyButton(const char* id, const char* label, const char* text)
	{
		if (ImGui::GetCurrentWindow()->SkipItems) return false;
		const float available = (std::max)(1.0F, ImGui::GetContentRegionAvail().x);
		const float width = (std::min)(available, Pixels(ButtonWidth(label)));
		const float offset = available - width;
		// 布局缩进不把按钮尾部间距标为新内容；Indent(0)代表默认缩进，必须跳过。
		if (offset > 0.0F) ImGui::Indent(offset);
		ImGui::PushID(id);
		const bool pressed = Button(label, { width, Pixels(ControlHeight) });
		if (pressed) ImGui::SetClipboardText(text ? text : "");
		ImGui::PopID();
		if (offset > 0.0F) ImGui::Unindent(offset);
		return pressed;
	}

	bool AccentButton(const char* label, const ImVec2& size)
	{
		ControlFontScope font;
		return ImFluent::AccentButton(label, ResolveButtonSize(label, size));
	}

	bool AccentNavigationItem(const char* id, const char* label, bool selected,
		const char* glyph, bool compact)
	{
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		const ImVec2 size(ImGui::GetContentRegionAvail().x,
			Pixels(ImFluent::GetStyle().NavItemHeight));
		const bool pressed = AccentButton(id, size);
		const ImU32 foreground = ImFluent::GetColorU32(ImFluentCol_TextOnAccentPrimary);
		ImFluent::DrawIcon(glyph, { origin.x + Pixels(8.0F), origin.y },
			{ origin.x + Pixels(32.0F), origin.y + size.y }, NavigationGlyphSize, foreground);
		if (!compact)
			TextAt(label, { origin.x + Pixels(44.0F), origin.y + (size.y - Pixels(BodyText.lineHeight)) * 0.5F },
				(std::max)(0.0F, size.x - Pixels(52.0F)), ImFluentTextStyle_Body, foreground);
		else if (ImGui::IsItemHovered())
			ImFluent::SetItemTooltip("%s", label);
		if (selected)
		{
			// 强调按钮的选中标记使用同一前景色，深浅主题都与填充保持对比。
			const float middle = origin.y + size.y * 0.5F;
			ImGui::GetWindowDrawList()->AddRectFilled({ origin.x, middle - Pixels(8.0F) },
				{ origin.x + Pixels(3.0F), middle + Pixels(8.0F) }, foreground, Pixels(1.5F));
		}
		return pressed;
	}

	bool CaptionNavigationButton(const char* id, const char* label, bool selected,
		const ImVec2& size)
	{
		// 调试入口只换文字角色和交互层级，仍沿用真实 Fluent Button 的动画与键盘焦点。
		const std::string stableLabel = std::string(label) + "###" + id;
		ImFluent::PushFont(ImFluentTextStyle_Caption, CaptionText.size);
		ImFluent::PushStyleColor(ImFluentCol_ControlFillDefault,
			selected ? GetPalette().subtleHover : IM_COL32(0, 0, 0, 0));
		ImFluent::PushStyleColor(ImFluentCol_ControlFillSecondary, GetPalette().subtleHover);
		ImFluent::PushStyleColor(ImFluentCol_ControlFillTertiary, GetPalette().subtlePressed);
		ImFluent::PushStyleColor(ImFluentCol_ControlStrokeDefault, IM_COL32(0, 0, 0, 0));
		// 上游增加顶部高光边，无边框封装需同时清除上下两条边。
		ImFluent::PushStyleColor(ImFluentCol_ElevationControlTop, IM_COL32(0, 0, 0, 0));
		ImFluent::PushStyleColor(ImFluentCol_ElevationControlBottom, IM_COL32(0, 0, 0, 0));
		ImFluent::PushStyleColor(ImFluentCol_TextPrimary, selected ? TextPrimary : TextSecondary);
		const bool pressed = ImFluent::Button(stableLabel.c_str(), size);
		ImFluent::PopStyleColor(7);
		ImFluent::PopFont();
		return pressed;
	}

	bool HyperlinkButton(const char* label)
	{
		ControlFontScope font;
		return ImFluent::HyperlinkButton(label);
	}

	bool CopyHyperlink(const char* id, const char* label, const char* value)
	{
		if (ImGui::GetCurrentWindow()->SkipItems) return false;
		ImGui::PushID(id);
		auto* storage = ImGui::GetStateStorage();
		const ImGuiID copiedId = ImGui::GetID("##copy-completed");
		const ImGuiID frameId = ImGui::GetID("##copy-render-frame");
		const int frame = ImGui::GetFrameCount(), previousFrame = storage->GetInt(frameId, -2);
		// 移页或隐藏期间未连续提交的链接，不继承上次悬停的复制成功状态。
		bool copied = (previousFrame == frame - 1 || previousFrame == frame) && storage->GetBool(copiedId);
		const std::string stableLabel = std::string(label) + "###copy-link";
		ImFluent::PushFont(ImFluentTextStyle_Body, BodyText.size);
		const bool pressed = ImFluent::HyperlinkButton(stableLabel.c_str());
		ImFluent::PopFont();
		const bool hovered = ImGui::IsItemHovered();
		const ImGuiID linkId = ImGui::GetItemID();
		if (!hovered || (previousFrame != frame && GImGui->HoveredIdPreviousFrame != linkId)) copied = false;
		if (pressed)
		{
			ImGui::SetClipboardText(value);
			copied = true;
		}
		storage->SetBool(copiedId, copied);
		storage->SetInt(frameId, frame);
		ImGui::PopID();
		// Tooltip 会提交新的 item，交互状态必须在它之前取完。
		if (hovered) ImFluent::SetItemTooltip("%s", (copied ? copySuccess : copyPrompt).c_str());
		return pressed;
	}

	bool IconButton(const char* id, const char* glyph, const ImVec2& requestedSize)
	{
		const ImVec2 position = ImGui::GetCursorScreenPos();
		const ImVec2 size(requestedSize.x > 0.0F ? requestedSize.x : Pixels(ControlHeight),
			requestedSize.y > 0.0F ? requestedSize.y : Pixels(ControlHeight));
		ImGui::PushID(id);
		const bool pressed = Button("##icon", size);
		ImFluent::DrawIcon(glyph, position, { position.x + size.x, position.y + size.y }, NavigationGlyphSize, TextPrimary);
		ImGui::PopID();
		return pressed;
	}

	bool ToggleButton(const char* label, bool* value, const ImVec2& size)
	{
		ControlFontScope font;
		return ImFluent::ToggleButton(label, value, size);
	}

	bool Checkbox(const char* label, bool* value)
	{
		ControlFontScope font;
		return ImFluent::Checkbox(label, value);
	}

	bool RadioButton(const char* label, int* value, int selectedValue)
	{
		ControlFontScope font;
		return ImFluent::RadioButton(label, value, selectedValue);
	}

	bool RadioButton(const char* label, bool selected)
	{
		ControlFontScope font;
		return ImFluent::RadioButton(label, selected);
	}

	bool ToggleSwitch(const char* label, bool* value, const char* onText, const char* offText)
	{
		ControlFontScope font;
		return ImFluent::ToggleSwitch(label, value, onText, offText);
	}

	// 本地保留当前 Fluent Combo 外观；Popup 在真实条目提交前接入共享滚动机制。
	namespace
	{
		using namespace ImFluent;
		// 与上游保持相同的整像素描边和透明度合成，项目下拉框仍独立接入滚动。
	    static float StrokeWidth()
	    {
	        return ImMax( 1.f, IM_ROUND( FluentDpx( 1.f ) ) );
	    }

	    // A 1 dp outline inside [a, b] on whole pixels (AddRect centres a stroke half a pixel in, which blurs wider strokes).
	    static void StrokeRect( ImDrawList * dl, const ImVec2 & a, const ImVec2 & b, ImU32 col, float rounding, ImDrawFlags flags = 0 )
	    {
	        const float t = StrokeWidth();
	        const float h = t * 0.5f;
	        dl->PathRect( ImVec2( a.x + h, a.y + h ), ImVec2( b.x - h, b.y - h ), ImMax( 0.f, rounding - h ), flags );
	        dl->PathStroke( col, ImDrawFlags_Closed, t );
	    }

	    // Fill inside the 1 dp border (WinUI BackgroundSizing="InnerBorderEdge"), so the border blends with what is behind the control.
	    static void FillInsideBorder( ImDrawList * dl, const ImVec2 & a, const ImVec2 & b, ImU32 col, float rounding, ImDrawFlags flags = 0 )
	    {
	        const float t = StrokeWidth();
	        dl->AddRectFilled( ImVec2( a.x + t, a.y + t ), ImVec2( b.x - t, b.y - t ), col, ImMax( 0.f, rounding - t ), flags );
	    }

	    // The colour that, drawn over `under`, composites to `want` on any background (clamped where no colour can).
	    static ImU32 OverlayToComposite( ImU32 under, ImU32 want )
	    {
	        const float a_under = ( float )( ( under >> IM_COL32_A_SHIFT ) & 0xFF ) / 255.f;
	        const float a_want  = ( float )( ( want >> IM_COL32_A_SHIFT ) & 0xFF ) / 255.f;
	        const float a       = a_under < 1.f ? ImMax( 0.f, ( a_want - a_under ) / ( 1.f - a_under ) ) : 0.f;
	        if ( a <= 0.f )
	            return 0;
	        ImU32 out = ( ImU32 )( a * 255.f + 0.5f ) << IM_COL32_A_SHIFT;
	        for ( int shift : { IM_COL32_R_SHIFT, IM_COL32_G_SHIFT, IM_COL32_B_SHIFT } )
	        {
	            const float u = ( float )( ( under >> shift ) & 0xFF );
	            const float w = ( float )( ( want >> shift ) & 0xFF );
	            out |= ( ImU32 )ImClamp( ( w * a_want - u * a_under * ( 1.f - a ) ) / a + 0.5f, 0.f, 255.f ) << shift;
	        }
	        return out;
	    }

	    // WinUI elevation border: the side colour with a 1 dp edge of another colour at the bottom (light theme, accent controls)
	    // or at the top (dark theme); the edge strip goes over the side stroke, in the colour that composites to the edge colour.
	    static void RenderElevationBorder( ImDrawList * dl, const ImRect & bb, float rounding, ImU32 sides, ImU32 top, ImU32 bottom, float edge_thickness )
	    {
	        StrokeRect( dl, bb.Min, bb.Max, sides, rounding );

	        const float t = ImMax( StrokeWidth(), IM_ROUND( FluentDpx( edge_thickness > 0.f ? edge_thickness : 1.f ) ) );
	        if ( top != sides )
	            if ( const ImU32 strip = OverlayToComposite( sides, top ) )
	                dl->AddRectFilled( ImVec2( bb.Min.x + rounding, bb.Min.y ), ImVec2( bb.Max.x - rounding, bb.Min.y + t ), strip );
	        if ( bottom != sides )
	            if ( const ImU32 strip = OverlayToComposite( sides, bottom ) )
	                dl->AddRectFilled( ImVec2( bb.Min.x + rounding, bb.Max.y - t ), ImVec2( bb.Max.x - rounding, bb.Max.y ), strip );
	    }


	    static void PushOverlayWindowStyle( float padding_x, float padding_y )
	    {
	        using namespace ImFluent;
	        const ImFluentStyle & style = ImFluent::GetStyle();
	        ImGui::PushStyleColor( ImGuiCol_PopupBg, ImFluent::GetColorU32( ImFluentCol_SolidBgQuarternary ) );
	        ImGui::PushStyleColor( ImGuiCol_Border, ImFluent::GetColorU32( ImFluentCol_SurfaceStrokeFlyout ) );
	        ImGui::PushStyleVar( ImGuiStyleVar_PopupRounding, FluentDpx( style.OverlayCornerRadius ) );
	        ImGui::PushStyleVar( ImGuiStyleVar_WindowPadding, ImVec2( FluentDpx( padding_x ), FluentDpx( padding_y ) ) );
	    }

	    static void PopOverlayWindowStyle()
	    {
	        ImGui::PopStyleVar( 2 );
	        ImGui::PopStyleColor( 2 );
	    }

	    static int ResolveComboPopupMaxItems( ImGuiComboFlags flags )
	    {
	        if ( flags & ImGuiComboFlags_HeightSmall )
	            return 4;
	        if ( flags & ImGuiComboFlags_HeightLarge )
	            return 20;
	        if ( flags & ImGuiComboFlags_HeightLargest )
	            return -1;
	        return 8;
	    }

	    static float CalcComboPopupMaxHeight( int max_items, float row_h )
	    {
	        if ( max_items <= 0 )
	            return FLT_MAX;
	        const ImFluentStyle & style = ImFluent::GetStyle();
	        const float spacing_y       = ImGui::GetStyle().ItemSpacing.y;
	        const float padding_y       = ImFluent::FluentDpx( style.SpacingXSmall );
	        return row_h * max_items + spacing_y * ImMax( 0, max_items - 1 ) + padding_y * 2.f;
	    }

	    static const ImU32 kAnimSeed = 0xF1ECF1ECu;

	    static inline ImU32 LerpColorU32( ImU32 a, ImU32 b, float t )
	    {
	        if ( t <= 0.f )
	            return a;
	        if ( t >= 1.f )
	            return b;
	        // INKEYS PATCH: 先按透明度加权，避免透明黑到浅色的中间帧合成出暗色；输出仍为普通 RGBA。
	        const float aa = ( float )( ( a >> 24 ) & 0xFF );
	        const float ba = ( float )( ( b >> 24 ) & 0xFF );
	        const float wa = aa * ( 1.f - t );
	        const float wb = ba * t;
	        const float alpha = wa + wb;
	        if ( alpha <= 0.f )
	            return 0;
	        ImU32 result = ( ImU32 )( alpha + 0.5f ) << 24;
	        for ( int shift = 0; shift < 24; shift += 8 )
	        {
	            const float channel = ( ( float )( ( a >> shift ) & 0xFF ) * wa
	                + ( float )( ( b >> shift ) & 0xFF ) * wb ) / alpha;
	            result |= ( ImU32 )( channel + 0.5f ) << shift;
	        }
	        return result;
	    }

	    static bool AnimFrameContiguous( ImGuiStorage * s, ImGuiID frame_key )
	    {
	        const int currentFrame = ImGui::GetFrameCount();
	        const bool contiguous  = ( s->GetInt( frame_key, -1 ) == currentFrame - 1 );
	        s->SetInt( frame_key, currentFrame );
	        return contiguous;
	    }

	    static ImGuiID AnimStateKey( ImGuiID id, int channel, bool & out_continuous, ImGuiStorage *& out_storage )
	    {
	        ImGuiStorage * s  = ImGui::GetStateStorage();
	        const ImGuiID kId = id ^ kAnimSeed ^ ( ( ImGuiID )channel * 0x9E3779B9u );
	        out_continuous    = AnimFrameContiguous( s, kId + 1 );
	        out_storage       = s;
	        return kId;
	    }

	    static ImU32 AnimateColorU32( ImGuiID id, ImU32 target, float seconds = 0.083f, int channel = 0 )
	    {
	        bool continuous;
	        ImGuiStorage * s;
	        const ImGuiID kId = AnimStateKey( id, channel, continuous, s );
	        if ( !continuous )
	        {
	            s->SetInt( kId, ( int )target );
	            return target;
	        }
	        ImU32 cur = ( ImU32 )s->GetInt( kId, ( int )target );
	        if ( cur == target )
	            return target;
	        const float dt = ImGui::GetIO().DeltaTime;
	        const float t  = ( seconds <= 0.f ) ? 1.f : 1.f - expf( -dt / seconds );
	        cur            = LerpColorU32( cur, target, t );
	        s->SetInt( kId, ( int )cur );
	        return cur;
	    }

	    static float AnimateFloat( ImGuiID id, float target, float seconds = 0.20f, int channel = 0 )
	    {
	        bool continuous;
	        ImGuiStorage * s;
	        const ImGuiID kId = AnimStateKey( id, channel, continuous, s );
	        if ( !continuous )
	        {
	            s->SetFloat( kId, target );
	            return target;
	        }
	        float cur = s->GetFloat( kId, target );
	        if ( cur == target )
	            return target;
	        const float dt = ImGui::GetIO().DeltaTime;
	        const float tt = ( seconds <= 0.f ) ? 1.f : 1.f - expf( -dt / seconds );
	        cur            = cur + ( target - cur ) * tt;
	        s->SetFloat( kId, cur );
	        return cur;
	    }

	    static void RenderChevronLerp( ImDrawList * dl, float cx, float cy, float L, float t, ImU32 col, float th, bool point_up_at_zero = false )
	    {
	        const float s = point_up_at_zero ? -1.f : 1.f;
	        const ImVec2 a( cx - L, cy + s * ( -L * 0.5f + t * L ) );
	        const ImVec2 b( cx, cy + s * ( L * 0.5f - t * L ) );
	        const ImVec2 c( cx + L, cy + s * ( -L * 0.5f + t * L ) );
	        dl->AddLine( a, b, col, th );
	        dl->AddLine( b, c, col, th );
	    }

	    static void RenderComboChevron( ImDrawList * dl, const ImRect & chev_bb, ImU32 col, ImGuiID anim_id, bool open )
	    {
	        const ImFluentStyle & style = ImFluent::GetStyle();
	        const float L               = ImFluent::FluentDpx( style.ChevronGlyphSize );
	        const float th              = ImFluent::FluentDpx( style.StrokeMedium );
	        const float t               = AnimateFloat( anim_id, open ? 1.f : 0.f, 0.20f );
	        const float cx              = ( chev_bb.Min.x + chev_bb.Max.x ) * 0.5f;
	        const float cy              = ( chev_bb.Min.y + chev_bb.Max.y ) * 0.5f;
	        RenderChevronLerp( dl, cx, cy, L, t, col, th );
	    }

		// 快捷键沿用 ImFluent 的可重绑定动作，并消费方向键，避免同时触发页面导航。
	    static bool ConsumeNavArrow( ImGuiID id, ImGuiDir dir )
	    {
	        ImGuiContext & g = *GImGui;
	        if ( g.NavId != id || g.NavMoveDir != dir || !g.NavMoveSubmitted )
	            return false;
	        ImGui::NavClearPreferredPosForAxis( ( dir == ImGuiDir_Left || dir == ImGuiDir_Right ) ? ImGuiAxis_X : ImGuiAxis_Y );
	        ImGui::NavMoveRequestCancel();
	        g.NavCursorVisible = true;
	        return true;
	    }

	    // Chord press with exact modifiers, wherever focus is. A 0 chord (action turned off) is never pressed.
	    static bool IsActionPressed( ImGuiKeyChord chord )
	    {
	        return chord != 0 && ImGui::IsKeyChordPressed( chord );
	    }

	    // Chord press (exact modifiers) whose key `owner_id` takes, so ImGui's navigation does not also use it (Home/End/PageUp/PageDown scroll).
	    static bool IsChordPressedOwned( ImGuiKeyChord chord, ImGuiID owner_id, bool repeat = true )
	    {
	        if ( chord == 0 )
	            return false;
	        ImGui::SetKeyOwner( ( ImGuiKey )( chord & ~ImGuiMod_Mask_ ), owner_id );
	        return ImGui::IsKeyChordPressed( chord, repeat ? ImGuiInputFlags_Repeat : ImGuiInputFlags_None, owner_id );
	    }

	    // Chord press for the nav-focused item: an arrow chord is taken from the nav move request, other keys are owned by the item.
	    static bool IsFocusedItemChordPressed( ImGuiID id, ImGuiKeyChord chord, bool repeat = true )
	    {
	        ImGuiContext & g = *GImGui;
	        if ( chord == 0 || g.NavId != id || g.ActiveId != 0 )
	            return false;
	        const ImGuiKey key = ( ImGuiKey )( chord & ~ImGuiMod_Mask_ );
	        if ( key == ImGuiKey_LeftArrow || key == ImGuiKey_RightArrow || key == ImGuiKey_UpArrow || key == ImGuiKey_DownArrow )
	        {
	            if ( g.IO.KeyMods != ( chord & ImGuiMod_Mask_ ) )
	                return false;
	            const ImGuiDir dir = key == ImGuiKey_LeftArrow ? ImGuiDir_Left : key == ImGuiKey_RightArrow ? ImGuiDir_Right : key == ImGuiKey_UpArrow ? ImGuiDir_Up : ImGuiDir_Down;
	            return ConsumeNavArrow( id, dir );
	        }
	        return IsChordPressedOwned( chord, id, repeat );
	    }


	    static bool IsItemFocused( ImGuiID id )
	    {
	        ImGuiContext & g = *ImGui::GetCurrentContext();
	        return g.NavId == id && g.NavCursorVisible;
	    }

	    static void RenderNavFocusRing( const ImRect & bb, float rounding )
	    {
	        const ImFluentStyle & style = ImFluent::GetStyle();
	        const float outer           = FluentDpx( style.FocusStrokeThicknessOuter );
	        const float inner           = FluentDpx( style.FocusStrokeThicknessInner );
	        const float pad             = outer;

	        ImDrawList * dl = ImGui::GetForegroundDrawList();

	        dl->AddRect( bb.Min, bb.Max, ImFluent::GetColorU32( ImFluentCol_FocusStrokeInner ), rounding, 0, inner );

	        dl->AddRect( ImVec2( bb.Min.x - pad, bb.Min.y - pad ), ImVec2( bb.Max.x + pad, bb.Max.y + pad ), ImFluent::GetColorU32( ImFluentCol_FocusStrokeOuter ), rounding + pad, 0, outer );
	    }

	    static void RenderComboFocus(ImGuiID id, const ImRect& bounds, float radius)
	    {
	        if (IsItemFocused(id)) RenderNavFocusRing(bounds, radius);
	    }

	}

	bool ComboBox( const char * label, int * current_item, const char * const items[], int items_count, ImGuiComboFlags flags, BelowComboMotion* motion, std::uint64_t revision, int disabledItem )
	{
	    ControlFontScope font;
	    using namespace ImFluent;
	    ImGuiWindow * w = ImGui::GetCurrentWindow();
	    if ( w->SkipItems )
	    {
	        if (motion) { CloseBelowPopup(motion->popup); *motion = {}; }
	        return false;
	    }

	    IM_ASSERT( ( flags & ( ImGuiComboFlags_NoArrowButton | ImGuiComboFlags_NoPreview ) ) != ( ImGuiComboFlags_NoArrowButton | ImGuiComboFlags_NoPreview ) );

	    const ImFluentStyle & style = ImFluent::GetStyle();
	    const float h               = FluentDpx( style.ControlHeight );
	    const float r               = FluentDpx( style.ControlCornerRadius );
	    const float chev_w          = ( flags & ImGuiComboFlags_NoArrowButton ) ? 0.f : h;
	    const char * preview        = ( current_item && *current_item >= 0 && *current_item < items_count && items[ *current_item ] ) ? items[ *current_item ] : "";

	    float full_w;
	    if ( flags & ImGuiComboFlags_NoPreview )
	        full_w = chev_w;
	    else if ( flags & ImGuiComboFlags_WidthFitPreview )
	        full_w = chev_w + ( preview && *preview ? ImGui::CalcTextSize( preview ).x : 0.f ) + FluentDpx( style.SpacingLarge ) * 2.f;
	    else
	        full_w = ImGui::CalcItemWidth();

	    const ImVec2 pos = w->DC.CursorPos;
	    const ImRect bb( pos, ImVec2( pos.x + full_w, pos.y + h ) );

	    const ImGuiID id = w->GetID( label );
	    ImGui::ItemSize( bb );
	    if ( !ImGui::ItemAdd( bb, id ) )
	    {
	        if (motion) { CloseBelowPopup(motion->popup); *motion = {}; }
	        return false;
	    }

	    ImGuiContext & gctx = *ImGui::GetCurrentContext();
	    bool hovered = false, held = false;
	    ImGui::ButtonBehavior( bb, id, &hovered, &held );
	    const bool disabled = ( GImGui->LastItemData.ItemFlags & ImGuiItemFlags_Disabled );

	    const ImGuiID popup_id = ImHashStr( "##fl_cb_popup", 0, id );
	    bool popup_open = ImGui::IsPopupOpen( popup_id, ImGuiPopupFlags_None );
	    bool scopedBlocked = false;
	    if (motion)
	    {
	        std::vector<std::string> currentItems;
	        for (int index = 0; index < items_count; ++index) currentItems.emplace_back(items[index] ? items[index] : "");
	        const auto context = reinterpret_cast<std::uintptr_t>(GImGui);
	        const auto atlas = ImGui::GetIO().Fonts->TexData ? ImGui::GetIO().Fonts->TexData->UniqueID : 0;
	        const bool invalid = motion->context != context || motion->popup != popup_id || motion->revision != revision
	            || motion->atlas != atlas || motion->scale != Pixels(1.0F) || motion->items != currentItems
	            || (motion->frame != GImGui->FrameCount && motion->frame != GImGui->FrameCount - 1);
	        if (invalid)
	        {
	            if (motion->context == context) CloseBelowPopup(motion->popup);
	            *motion = {}; motion->context = context; motion->popup = popup_id; motion->revision = revision;
	            motion->atlas = atlas; motion->scale = Pixels(1.0F); motion->items = std::move(currentItems);
	            popup_open = ImGui::IsPopupOpen(popup_id, ImGuiPopupFlags_None);
	        }
	        bool blocked = disabled || (activePageMotion && activePageMotion->exiting);
	        for (auto* owner = w; owner; owner = owner->ParentWindow)
	            blocked |= (owner->Flags & ImGuiWindowFlags_NoMouseInputs) != 0;
	        scopedBlocked = blocked;
	        if (blocked) { CloseBelowPopup(popup_id); motion->reveal.Reset(0.0F); popup_open = false; }
	    }

	    // 仅自身弹层允许入口再次点击收起；实际 HoveredWindow 仍隔离被弹层覆盖的其他控件。
	    const bool click_in_bb  = ImGui::IsMouseClicked( ImGuiMouseButton_Left )
	        && ImGui::IsMouseHoveringRect( bb.Min, bb.Max, false )
	        && ImGui::IsWindowHovered( ImGuiHoveredFlags_AllowWhenBlockedByActiveItem
	            | (popup_open ? ImGuiHoveredFlags_AllowWhenBlockedByPopup : 0) );
	    const bool nav_activate = ( gctx.NavActivateId == id );
	    const auto& actions = ImFluent::GetActions();
	    const bool key_open = !popup_open && !disabled
	        && ( IsFocusedItemChordPressed( id, actions.TogglePopup, false )
	            || IsFocusedItemChordPressed( id, actions.OpenPopup, false ) );
	    const bool toggle       = ( click_in_bb || nav_activate || key_open ) && !disabled && !scopedBlocked;

	    if ( toggle )
	    {
	        if ( popup_open )
	        {
	            for ( int index = 0; index < gctx.OpenPopupStack.Size; ++index )
	                if ( gctx.OpenPopupStack[index].PopupId == popup_id ) { ImGui::ClosePopupToLevel(index, true); break; }
	        }
	        else
	        {
	            ImGui::OpenPopupEx( popup_id, ImGuiPopupFlags_None );
	        }
	    }

	    ImDrawList * dl = w->DrawList;
	    ImU32 fill_target;
	    if ( disabled )
	        fill_target = ImFluent::GetColorU32( ImFluentCol_ControlFillDisabled );
	    else if ( held || popup_open )
	        fill_target = ImFluent::GetColorU32( ImFluentCol_ControlFillTertiary );
	    else if ( hovered )
	        fill_target = ImFluent::GetColorU32( ImFluentCol_ControlFillSecondary );
	    else
	        fill_target = ImFluent::GetColorU32( ImFluentCol_ControlFillDefault );
	    const ImU32 fill = AnimateColorU32( id, fill_target );
	    FillInsideBorder( dl, bb.Min, bb.Max, fill, r );

	    const ImU32 stroke     = ImFluent::GetColorU32( ImFluentCol_ControlStrokeDefault );
	    const ImU32 stroke_top = ImFluent::GetColorU32( ImFluentCol_ElevationControlTop );
	    const ImU32 stroke_bot = ImFluent::GetColorU32( ImFluentCol_ElevationControlBottom );
	    if ( !held && !popup_open && !disabled )
	        RenderElevationBorder( dl, bb, r, stroke, stroke_top, stroke_bot, 1.f );
	    else
	        StrokeRect( dl, bb.Min, bb.Max, stroke, r );

	    const ImU32 text_col = ImFluent::GetColorU32( disabled ? ImFluentCol_TextDisabled : ImFluentCol_TextPrimary );
	    if ( !( flags & ImGuiComboFlags_NoPreview ) && preview && *preview )
	    {
	        const float pad_x = FluentDpx( style.SpacingLarge );
	        ImFluentStackGuard g;
	        g.PushStyleColor( ImGuiCol_Text, text_col );
	        const ImVec2 tmin( bb.Min.x + pad_x, bb.Min.y );
	        const ImVec2 tmax( bb.Max.x - chev_w, bb.Max.y );
	        const ImRect text_clip( tmin, tmax );
	        ImGui::RenderTextClipped( tmin, tmax, preview, ImGui::FindRenderedTextEnd( preview ), NULL, ImVec2( 0.f, 0.5f ), &text_clip );
	    }

	    if ( chev_w > 0.f )
	    {
	        const ImRect chev_bb( ImVec2( bb.Max.x - chev_w, bb.Min.y ), bb.Max );
	        const ImU32 chev_col = ImFluent::GetColorU32( disabled ? ImFluentCol_TextDisabled : ImFluentCol_TextSecondary );
	        RenderComboChevron( dl, chev_bb, chev_col, id ^ 0xCAFEu, popup_open );
	    }

	    RenderComboFocus( id, bb, r );

	    bool changed              = false;
	    const int popup_max_items = ResolveComboPopupMaxItems( flags );
	    const float popup_max_h   = CalcComboPopupMaxHeight( popup_max_items, h );
	    const bool logicalOpen = ImGui::IsPopupOpen(popup_id, ImGuiPopupFlags_None);
	    bool decoration = false;
	    const auto* viewport = ImGui::GetWindowViewport();
	    const float gap = FluentDpx(style.SpacingXSmall);
	    const float below = (std::max)(0.0F, viewport->WorkPos.y + viewport->WorkSize.y - Pixels(4) - bb.Max.y - gap);
	    const float above = (std::max)(0.0F, bb.Min.y - gap - viewport->WorkPos.y - Pixels(4));
	    const float natural = items_count * h + (std::max)(0, items_count - 1) * ImGui::GetStyle().ItemSpacing.y + gap * 2.0F;
	    const float desired = (std::min)(natural, popup_max_h);
	    // 优先向下；放不下且上方更宽裕时向上，两侧均不足则在较大一侧滚动。
	    const bool opensAbove = below < desired && above > below;
	    const float available = opensAbove ? above : below;
	    const float availableWidth = (std::max)(1.0F, viewport->WorkPos.x + viewport->WorkSize.x - bb.Min.x - Pixels(4));
	    const ImVec2 popupSize((std::min)(bb.GetWidth(), availableWidth), (std::min)(desired, available));
	    ImVec2 popupPosition(bb.Min.x, opensAbove ? bb.Min.y - gap - popupSize.y : bb.Max.y + gap);
	    if (available <= 0) CloseBelowPopup(popup_id);
	    if (motion)
	    {
	        if (available <= 0) motion->reveal.Reset(0);
	        const float target = logicalOpen && available > 0 ? 1.0F : 0.0F;
	        const bool targetChanged = motion->reveal.target != target;
	        motion->reveal.Target(target);
	        if (motion->frame != GImGui->FrameCount)
	            motion->reveal.Advance(!targetChanged && motion->frame == GImGui->FrameCount - 1 ? rowAnimationDelta : 0.0F,
	                0.180F / rowAnimationRate, rowAnimationsEnabled);
	        motion->frame = GImGui->FrameCount;
	        decoration = !ImGui::IsPopupOpen(popup_id, ImGuiPopupFlags_None) && motion->reveal.value > 0.0001F;
	        // 展开与退出沿当前方向平移，始终限制在所选一侧的客户区预算内。
	        const float offset = (std::min)(Pixels(12) * (1.0F - motion->reveal.value), (std::max)(0.0F, available - popupSize.y));
	        popupPosition.y += opensAbove ? -offset : offset;
	        motion->position = popupPosition; motion->size = popupSize;
	        if (motion->reveal.value > 0 || logicalOpen)
	            trackedBelowPopup = { reinterpret_cast<std::uintptr_t>(GImGui), popup_id, GImGui->FrameCount };
	    }
	    ImGui::SetNextWindowPos(popupPosition);
	    ImGui::SetNextWindowSizeConstraints({ popupSize.x, 1 }, { popupSize.x, (std::max)(1.0F, popupSize.y) });
	    ImGui::SetNextWindowSize(popupSize);
	    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, { 1, 1 });

	    PushOverlayWindowStyle( style.SpacingXSmall, style.SpacingXSmall );
	    ImGuiWindowFlags cb_wflags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings;
	    ImGuiWindow* popup_window = nullptr;
	    for ( const auto& popup : GImGui->OpenPopupStack ) if ( popup.PopupId == popup_id ) popup_window = popup.Window;
	    char decorationName[40]; ImFormatString(decorationName, sizeof(decorationName), "##BelowComboExit_%08x", popup_id);
	    if (decoration)
	    {
	        popup_window = ImGui::FindWindowByName(decorationName);
	        ImGui::SetNextWindowScroll({ -1, motion->scroll });
	        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImGui::GetStyleColorVec4(ImGuiCol_PopupBg));
	        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, ImGui::GetStyle().PopupRounding);
	        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, ImGui::GetStyle().PopupBorderSize);
	    }
	    {
	    ScrollbarStyleScope scrollbar(popup_window, !decoration);
	    // 退出装饰不是 Popup，不进入 OpenPopupStack，也不取得鼠标、滚轮或导航焦点。
	    const bool renderPopup = decoration ? ImGui::Begin(decorationName, nullptr, cb_wflags | ImGuiWindowFlags_NoInputs
	        | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoBringToFrontOnFocus) : ImGui::BeginPopupEx(popup_id, cb_wflags);
	    if (renderPopup)
	    {
	        auto* popup_host = ImGui::GetCurrentWindow();
	        scrollbar.Finish(popup_host);
	        if (motion && !decoration) motion->selected = current_item ? *current_item : -1;
	        if (decoration) ImGui::BringWindowToDisplayFront(popup_host);
	        // Home/End 手动设置焦点，也要跳过置灰项。
	        const int firstEnabled = disabledItem == 0 ? 1 : 0;
	        const int lastEnabled = disabledItem == items_count - 1 ? items_count - 2 : items_count - 1;
	        int focus_only = -1;
	        if ( !decoration && gctx.NavWindow == popup_host && gctx.NavId != 0 && firstEnabled <= lastEnabled )
	        {
	            if ( IsChordPressedOwned( actions.FirstItem, popup_id, false ) ) focus_only = firstEnabled;
	            if ( IsChordPressedOwned( actions.LastItem, popup_id, false ) ) focus_only = lastEnabled;
	        }
	        const float row_advance = h + ImGui::GetStyle().ItemSpacing.y;
	        ImGuiListClipper clipper;
	        clipper.Begin( items_count, row_advance );
	        if ( current_item && *current_item >= 0 && *current_item < items_count )
	            clipper.IncludeItemByIndex( *current_item );
	        if ( focus_only >= 0 ) clipper.IncludeItemByIndex( focus_only );
	        while ( clipper.Step() )
	        {
	            for ( int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i )
	            {
	                if ( !items[ i ] )
	                    continue;
	                ImGui::PushID( i );
	                const bool sel = decoration ? motion->selected == i : (current_item && *current_item == i);
	                if ( i == disabledItem ) ImGui::BeginDisabled();
	                const bool pressed = ImFluent::Selectable( items[ i ], sel, NULL, h );
	                if ( i == disabledItem ) ImGui::EndDisabled();
	                if ( pressed && !decoration && i != disabledItem )
	                {
	                    if ( current_item )
	                        *current_item = i;
	                    changed = true;
	                    if (motion) motion->selected = i;
	                    ImGui::CloseCurrentPopup();
	                }
	                const auto item_id = gctx.LastItemData.ID;
	                if ( sel && !decoration && i != disabledItem ) ImGui::SetItemDefaultFocus();
	                if ( i == firstEnabled ) ConsumeNavArrow( item_id, ImGuiDir_Up );
	                if ( i == lastEnabled ) ConsumeNavArrow( item_id, ImGuiDir_Down );
	                if ( i == focus_only )
	                {
	                    ImGui::SetFocusID( item_id, popup_host );
	                    ImGui::SetScrollHereY();
	                    gctx.NavCursorVisible = true;
	                }
	                AllowContentDrag();
	                ImGui::PopID();
	            }
	        }
	        // 只关闭原本已展开的列表，避免本帧 F4 打开后又立即关闭。
	        if ( !decoration && popup_open && ( IsActionPressed( actions.TogglePopup )
	            || IsActionPressed( actions.ClosePopup ) || ImGui::IsKeyPressed( ImGuiKey_Tab, false ) ) )
	            ImGui::CloseCurrentPopup();
	        if (motion && !decoration) motion->scroll = popup_host->Scroll.y;
	        if (motion) ApplyGroupOpacity(popup_host, motion->reveal.value);
	        if (!decoration) ImGui::EndPopup();
	    }
	    if (decoration) ImGui::End();
	    }
	    if (decoration) { ImGui::PopStyleVar(2); ImGui::PopStyleColor(); }
	    PopOverlayWindowStyle();
	    ImGui::PopStyleVar();

	    return changed;
	}

	bool ComboBox(const char* label, int* value, const std::vector<std::string>& items, BelowComboMotion* motion, std::uint64_t revision, int disabledItem)
	{
		std::vector<const char*> views;
		for (const auto& item : items) views.push_back(item.c_str());
		return ComboBox(label, value, views.data(), static_cast<int>(views.size()), 0, motion, revision, disabledItem);
	}

	bool Slider(const char* label, float* value, float minimum, float maximum,
		const char* format, ImGuiSliderFlags flags)
	{
		ControlFontScope font;
		return ImFluent::Slider(label, value, minimum, maximum, format, flags);
	}

	bool SliderInt(const char* label, int* value, int minimum, int maximum,
		const char* format, ImGuiSliderFlags flags)
	{
		ControlFontScope font;
		return ImFluent::SliderInt(label, value, minimum, maximum, format, flags);
	}

	bool NumberBox(const char* label, double* value, double step, double fastStep,
		const char* format, ImGuiInputTextFlags flags)
	{
		ControlFontScope font;
		return ImFluent::NumberBox(label, value, step, fastStep, format, flags);
	}

	bool TextBox(const char* label, std::string& value, const char* hint, ImGuiInputTextFlags flags)
	{
		ControlFontScope font;
		return ImFluent::TextBox(label, value, hint, flags);
	}

	bool TextBox(const char* label, char* value, size_t capacity, const char* hint, ImGuiInputTextFlags flags)
	{
		ControlFontScope font;
		return ImFluent::TextBox(label, value, capacity, hint, flags);
	}

	bool BeginCard(const char* id, const ImVec2& size, ImFluentCardStyle style)
	{
		cardMotionScopes.emplace_back(id);
		ScrollbarStyleScope scrollbar(ChildWindow(id));
		const auto& cardStyle = ImFluent::GetStyle();
		const ImU32 fill = ImFluent::GetColorU32(style == ImFluentCardStyle_Outlined
			? ImFluentCol_CardBgSecondary : ImFluentCol_CardBgDefault);
		const ImU32 border = ImFluent::GetColorU32(ImFluentCol_CardStrokeDefault);
		// 内容卡与设置行、EDID 卡同用 4 DIP 圆角；8 DIP 的 Overlay 圆角只留给弹层。
		const float rounding = Pixels(cardStyle.ControlCornerRadius);
		// 保留上游 child 的布局/样式栈，只有表面绘制改为与 SettingRow 共用。
		ImGui::PushStyleColor(ImGuiCol_ChildBg, fill);
		ImGui::PushStyleColor(ImGuiCol_Border, border);
		ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, rounding);
		ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0F);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Pixels(cardStyle.CardPadding), Pixels(cardStyle.CardPadding)));
		const bool visible = ImGui::BeginChild(id, size, ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened
			| ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoBackground);
		auto* window = ImGui::GetCurrentWindow();
		const ImRect rect = window->Rect();
		// 底板需画满卡片外缘（子窗口自身 ClipRect 已内缩），但必须与父窗口的裁剪区求交（与 ImGui 子窗口 host_rect 一致），
		// 否则滚动到标题栏下方时底板会越过页面裁剪画到标题栏上，而文字仍被裁掉。
		ImRect surfaceClip = rect;
		if (window->ParentWindow) surfaceClip.ClipWithFull(window->ParentWindow->ClipRect);
		window->DrawList->PushClipRect(surfaceClip.Min, surfaceClip.Max, false);
		DrawCardSurface(window->DrawList, rect.Min, rect.Max, fill, border, rounding);
		window->DrawList->PopClipRect();
		scrollbar.Finish(window);
		return visible;
	}

	void EndCard()
	{
		ImFluent::EndCard();
		cardMotionScopes.pop_back();
	}

	void BeginRowGroup(const char* id, int count)
	{
		IM_ASSERT(rowGroup.count == 0 && count > 0);
		// 整组一个入场块：组内各行的块作用域因嵌套而不生效，两行一起位移和渐显，不会在入场时拆开。
		rowGroupMotionScopes.emplace_back(id);
		rowGroup = { (std::max)(1, count), 0 };
	}

	void EndRowGroup()
	{
		IM_ASSERT(rowGroup.count > 0 && rowGroup.index == rowGroup.count);
		rowGroup = {};
		rowGroupMotionScopes.pop_back();
	}

	void TextCard(const char* id, const char* text)
	{
		if (!text || !*text) return;
		if (BeginCard(id, { ImGui::GetContentRegionAvail().x, 0.0F }, ImFluentCardStyle_Filled))
			Text(text, ImFluentTextStyle_Body);
		EndCard();
	}

	void CheckboxGroup(const char* id, const char* title, const char* glyph,
		std::initializer_list<CheckboxSpec> items)
	{
		const float width = ImGui::GetContentRegionAvail().x;
		const float padding = Pixels(ImFluent::GetStyle().CardPadding);
		const float innerWidth = (std::max)(1.0F, width - padding * 2.0F);
		const float iconWidth = glyph && *glyph ? Pixels(40.0F) : 0.0F;
		const float headerHeight = (std::max)(Pixels(ControlHeight), TextHeight(title, (std::max)(1.0F, innerWidth - iconWidth)));
		float widestItem = 0.0F;
		for (const auto& item : items)
			widestItem = (std::max)(widestItem, ControlTextWidth(item.label.c_str()) + Pixels(32.0F));
		const float gap = Pixels(16.0F), rowHeight = Pixels(ControlHeight), rowGap = Pixels(ControlSpacing);
		const int columns = innerWidth >= (std::max)(Pixels(440.0F), widestItem * 2.0F + gap) ? 2 : 1;
		const int rows = (static_cast<int>(items.size()) + columns - 1) / columns;
		const float bodyHeight = rows * rowHeight + (std::max)(0, rows - 1) * rowGap;
		const float height = std::ceil(headerHeight + bodyHeight + padding * 4.0F);
		// 只画一个完整外框，标题分隔线属于同一张卡；当前帧明确高度，避免上一帧 AutoResize 裁掉复选项。
		ImGui::SetNextWindowSizeConstraints({ 0.0F, height }, { FLT_MAX, height });
		ImGui::SetNextWindowContentSize({ 0.0F, height - padding * 2.0F });
		if (BeginCard(id, { width, height }))
		{
			const ImVec2 origin = ImGui::GetCursorScreenPos();
			TextAt(title, { origin.x + iconWidth, origin.y + (headerHeight - TextHeight(title,
				(std::max)(1.0F, innerWidth - iconWidth))) * 0.5F }, (std::max)(1.0F, innerWidth - iconWidth));
			if (iconWidth > 0.0F)
				ImFluent::DrawIcon(glyph, { origin.x, origin.y }, { origin.x + Pixels(RowGlyphSize), origin.y + headerHeight }, RowGlyphSize, TextPrimary);
			const float dividerY = std::round(origin.y + headerHeight + padding);
			auto* window = ImGui::GetCurrentWindow();
			window->DrawList->AddLine({ window->Pos.x + 1.0F, dividerY },
				{ window->Pos.x + window->Size.x - 1.0F, dividerY }, Stroke, 1.0F);
			const float columnWidth = (innerWidth - gap * (columns - 1)) / columns;
			int index = 0;
			for (const auto& item : items)
			{
				ImGui::SetCursorScreenPos({ origin.x + (index % columns) * (columnWidth + gap),
					dividerY + padding + (index / columns) * (rowHeight + rowGap) });
				ImGui::PushID(index++);
				const std::string label = item.label + "###device";
				*item.changed = Checkbox(label.c_str(), item.value);
				ImGui::PopID();
			}
		}
		EndCard();
	}

	void Details(const char* id, const char* title, const std::function<void()>& content)
	{
		ImGui::PushID(id);
		bool expanded = ImGui::GetStateStorage()->GetBool(ImGui::GetID("##open"));
		const std::string label = std::string(title) + "###details";
		ControlFontScope font;
		const bool visible = [&] {
			ScrollbarStyleScope scrollbar(ChildWindow(label.c_str()));
			const bool open = ImFluent::BeginExpander(label.c_str(), &expanded);
			if (open) scrollbar.Finish(ImGui::GetCurrentWindow());
			return open;
		}();
		if (visible)
		{
			content();
			ImFluent::EndExpander();
		}
		ImGui::GetStateStorage()->SetBool(ImGui::GetID("##open"), expanded);
		ImGui::PopID();
	}

	void Details(const char* id, const char* title, const char* description)
	{
		Details(id, title, [&] { Text(description, ImFluentTextStyle_Caption, TextSecondary); });
	}

	void SetStateLabels(const char* onText, const char* offText)
	{
		stateOn = onText ? onText : "";
		stateOff = offText ? offText : "";
	}

	void SetCopyLabels(const char* prompt, const char* copied)
	{
		// 由上层注入本地化文案，基础控件不依赖应用的 i18n 聚合头。
		copyPrompt = prompt && *prompt ? prompt : "Click to copy";
		copySuccess = copied && *copied ? copied : "Copied";
	}

	bool ToggleRow(const char* id, const char* title, const char* description,
		const char* glyph, bool& value, const char* note, const InlineRowContent* inlineContent, bool keepNoteAsInfo)
	{
		const float labelWidth = (std::max)(TextWidth(stateOn.c_str()), TextWidth(stateOff.c_str()));
		bool changed = false;
		SettingRow(id, title, description, glyph, labelWidth / Pixels(1.0F) + 52.0F, 20.0F,
			[&](const LayoutRect& bounds)
			{
				changed = ToggleAction(bounds, value);
				TextAt(value ? stateOn.c_str() : stateOff.c_str(), { bounds.left, bounds.top }, labelWidth);
			}, Card, Stroke, 0, IM_COL32_WHITE, false, note, true, inlineContent, keepNoteAsInfo);
		return changed;
	}

	InlineRowContent InlineCombo(const char* id, const char* label, int& value,
		const std::vector<std::string>& items, bool& changed, const char* visibilityId, bool visible)
	{
		InlineRowContent content;
		content.visibilityId = visibilityId; content.visible = visible;
		content.height = [](float) { return Pixels(ControlHeight); };
		content.render = [id, label, &value, &items, &changed](const LayoutRect& bounds)
		{
			// 下拉宽度沿用 ComboRow 规则并右对齐到父行操作列；标签占剩余宽度并垂直居中。
			float comboWidth = 160.0F;
			for (const auto& item : items)
				comboWidth = (std::max)(comboWidth, ControlTextWidth(item.c_str()) / Pixels(1.0F) + 48.0F);
			const float width = (std::min)(Pixels((std::min)(320.0F, comboWidth)), (std::max)(1.0F, bounds.Width() * 0.6F));
			const float labelWidth = (std::max)(1.0F, bounds.Width() - width - Pixels(ControlSpacing));
			ImGui::PushID(id);
			// 与 SettingRow 同一提交标记，内联项也可按稳定 ID 判断本帧是否真实提交。
			ImGui::GetStateStorage()->SetInt(ImGui::GetID("##description-frame"), ImGui::GetFrameCount());
			TextAt(label, { bounds.left, bounds.top + (Pixels(ControlHeight) - TextHeight(label, labelWidth)) * 0.5F }, labelWidth);
			ImGui::SetCursorScreenPos({ bounds.right - width, bounds.top });
			ImGui::SetNextItemWidth(width);
			if (ComboBox("##select", &value, items)) changed = true;
			ImGui::PopID();
		};
		return content;
	}

	InlineRowContent InlineCombos(InlineRowContent upper, InlineRowContent lower)
	{
		InlineRowContent content;
		content.height = [upper, lower](float width)
		{
			return upper.height(width) + Pixels(ControlSpacing) + lower.height(width);
		};
		content.render = [upper, lower](const LayoutRect& bounds)
		{
			const float upperBottom = bounds.top + upper.height(bounds.Width());
			upper.render({ bounds.left, bounds.top, bounds.right, upperBottom });
			lower.render({ bounds.left, upperBottom + Pixels(ControlSpacing), bounds.right, bounds.bottom });
		};
		return content;
	}

	InlineRowContent InlineCheckboxes(const char* id, std::vector<CheckboxSpec> items,
		const char* visibilityId, bool visible)
	{
		InlineRowContent content;
		content.visibilityId = visibilityId; content.visible = visible;
		// 列数规则与 CheckboxGroup 一致：每列放得下最宽的一项且总宽不小于 440 DIP 才分两列。
		const auto columnsFor = [items](float width)
		{
			float widest = 0.0F;
			for (const auto& item : items)
				widest = (std::max)(widest, ControlTextWidth(item.label.c_str()) + Pixels(32.0F));
			return width >= (std::max)(Pixels(440.0F), widest * 2.0F + Pixels(16.0F)) ? 2 : 1;
		};
		content.height = [items, columnsFor](float width)
		{
			const int columns = columnsFor(width);
			const int rows = (static_cast<int>(items.size()) + columns - 1) / columns;
			return rows * Pixels(ControlHeight) + (std::max)(0, rows - 1) * Pixels(ControlSpacing);
		};
		content.render = [id, items, columnsFor, visible](const LayoutRect& bounds)
		{
			const int columns = columnsFor(bounds.Width());
			const float gap = Pixels(16.0F);
			const float columnWidth = (bounds.Width() - gap * (columns - 1)) / columns;
			ImGui::PushID(id);
			// 与 SettingRow 同一提交标记，内联项也可按稳定 ID 判断本帧是否真实提交。
			ImGui::GetStateStorage()->SetInt(ImGui::GetID("##description-frame"), ImGui::GetFrameCount());
			ImFluent::BeginDisabled(!visible); // 收起动画期间保留显示但不可交互。
			int index = 0;
			for (const auto& item : items)
			{
				ImGui::SetCursorScreenPos({ bounds.left + (index % columns) * (columnWidth + gap),
					bounds.top + (index / columns) * Pixels(ControlHeight + ControlSpacing) });
				ImGui::PushID(index++);
				const std::string label = item.label + "###inline-checkbox";
				if (item.value && item.changed) *item.changed = Checkbox(label.c_str(), item.value);
				ImGui::PopID();
			}
			ImFluent::EndDisabled();
			ImGui::PopID();
		};
		return content;
	}

	InlineRowContent InlineStack(InlineRowContent upper, InlineRowContent lower,
		const char* visibilityId, bool visible)
	{
		InlineRowContent content;
		content.visibilityId = visibilityId; content.visible = visible;
		// 分割线上下各留一个控件间距；下半块可单独收起时，“分割线 + 下半块”按同一条件进度计高。
		content.height = [upper, lower](float width)
		{
			const float lowerHeight = Pixels(ControlSpacing) * 2.0F + 1.0F + lower.height(width);
			if (!lower.visibilityId) return upper.height(width) + lowerHeight;
			// 与渲染时 ConditionalBlock 使用同一 ID 栈与路由键，测高和裁剪取同一进度。
			const ImGuiID local = ImGui::GetID(lower.visibilityId);
			const ImGuiID key = activePageMotion ? ImHashData(&activePageMotion->route, sizeof(activePageMotion->route), local) : 0;
			const auto* condition = PrepareConditionalMotion(key, lower.visible);
			return upper.height(width) + (condition ? std::round(lowerHeight * condition->reveal.value)
				: lower.visible ? lowerHeight : 0.0F);
		};
		content.render = [upper, lower, visible](const LayoutRect& bounds)
		{
			const float upperHeight = upper.height(bounds.Width());
			const float lowerTop = bounds.top + upperHeight;
			const auto renderLower = [&]
			{
				const float line = lowerTop + Pixels(ControlSpacing);
				const float lowerHeight = lower.height(bounds.Width());
				ImGui::GetWindowDrawList()->AddLine({ bounds.left, line }, { bounds.right, line }, GetPalette().stroke, 1);
				lower.render({ bounds.left, line + 1.0F + Pixels(ControlSpacing), bounds.right, line + 1.0F + Pixels(ControlSpacing) + lowerHeight });
				return line + 1.0F + Pixels(ControlSpacing) + lowerHeight;
			};
			ImFluent::BeginDisabled(!visible); // 收起动画期间保留显示但不可交互。
			upper.render({ bounds.left, bounds.top, bounds.right, lowerTop });
			if (!lower.visibilityId) renderLower();
			else
			{
				// 条件块按游标测量完整高度，再裁剪到当前进度；收起期间禁交互、不产生事件。
				ImGui::SetCursorScreenPos({ bounds.left, lowerTop });
				if (ConditionalBlock block{ lower.visibilityId, lower.visible }; block)
					ImGui::SetCursorScreenPos({ bounds.left, renderLower() });
			}
			ImFluent::EndDisabled();
		};
		return content;
	}

	InlineRowContent InlineToggle(const char* id, const char* title, const char* description, const char* note,
		bool& value, bool& changed, const char* visibilityId, bool visible)
	{
		InlineRowContent content;
		content.visibilityId = visibilityId; content.visible = visible;
		// 右侧开关与状态文字宽度同 ToggleRow；文字列与操作区之间留 16 DIP，说明与 i 提示之间留 4 DIP（同 SettingRow）。
		const auto actionWidth = [] { return (std::max)(TextWidth(stateOn.c_str()), TextWidth(stateOff.c_str())) + Pixels(52.0F); };
		const auto textWidth = [actionWidth](float width) { return (std::max)(1.0F, width - actionWidth() - Pixels(16.0F)); };
		const auto noteGap = [description, note] { return description && *description && note && *note ? Pixels(4.0F) : 0.0F; };
		content.height = [title, description, note, textWidth, noteGap](float width)
		{
			const float text = textWidth(width);
			const float height = TextHeight(title, text) + TextHeight(description, text, ImFluentTextStyle_Caption)
				+ noteGap() + InfoTextHeight(note, text, ImFluentTextStyle_Caption);
			return (std::max)(height, Pixels(20.0F));
		};
		content.render = [id, title, description, note, &value, &changed, visible, actionWidth, textWidth, noteGap](const LayoutRect& bounds)
		{
			const float text = textWidth(bounds.Width());
			ImGui::PushID(id);
			// 与 SettingRow 同一提交标记，内联项也可按稳定 ID 判断本帧是否真实提交。
			ImGui::GetStateStorage()->SetInt(ImGui::GetID("##description-frame"), ImGui::GetFrameCount());
			float y = bounds.top;
			TextAt(title, { bounds.left, y }, text);
			y += TextHeight(title, text);
			TextAt(description, { bounds.left, y }, text, ImFluentTextStyle_Caption, TextSecondary);
			y += TextHeight(description, text, ImFluentTextStyle_Caption) + noteGap();
			InfoTextAt(note, { bounds.left, y }, text, ImFluentTextStyle_Caption);
			// 开关在内联区高度内垂直居中，状态文字在开关左侧，与 ToggleRow 一致。
			const float width = actionWidth(), center = bounds.top + bounds.Height() * 0.5F;
			const LayoutRect action{ bounds.right - width, center - Pixels(10.0F), bounds.right, center + Pixels(10.0F) };
			const float labelWidth = width - Pixels(52.0F);
			ImFluent::BeginDisabled(!visible); // 收起动画期间保留显示但不可交互。
			if (ToggleAction(action, value)) changed = true;
			ImFluent::EndDisabled();
			TextAt(value ? stateOn.c_str() : stateOff.c_str(), { action.left, action.top }, labelWidth);
			ImGui::PopID();
		};
		return content;
	}

	InlineRowContent InlineInfo(const char* text)
	{
		InlineRowContent content;
		content.height = [text](float width) { return InfoTextHeight(text, width, ImFluentTextStyle_Caption); };
		content.render = [text](const LayoutRect& bounds)
		{
			InfoTextAt(text, { bounds.left, bounds.top }, bounds.Width(), ImFluentTextStyle_Caption);
		};
		return content;
	}

	namespace
	{
		struct PreviewSelectorGeometry
		{
			std::vector<LayoutRect> items, dividers;
			float height = 0;
		};
		PreviewSelectorGeometry MeasurePreviewSelector(const std::vector<PreviewSelectorGroup>& groups, float width)
		{
			PreviewSelectorGeometry result;
			const float side = Pixels(72), gap = Pixels(8), padding = Pixels(4);
			const float available = (std::max)(side, width - padding * 2);
			float x = 0, y = padding, rowHeight = 0;
			for (const auto& group : groups)
			{
				bool first = true;
				for (const auto& item : group.items)
				{
					const bool separator = first && group.separatorBefore && x > 0;
					const float space = x > 0 ? separator ? Pixels(29) : gap : 0;
					if (x > 0 && x + space + side > available)
					{ x = 0; y += rowHeight + gap; rowHeight = 0; }
					else if (x > 0)
					{
						if (separator) result.dividers.push_back({ padding + x + Pixels(14), y + Pixels(4),
							padding + x + Pixels(14) + 1, y + side - Pixels(4) });
						x += space;
					}
					const float height = side + Pixels(6) + TextHeight(item.label.c_str(), side, ImFluentTextStyle_Caption);
					result.items.push_back({ padding + x, y, padding + x + side, y + height });
					rowHeight = (std::max)(rowHeight, height); x += side; first = false;
				}
			}
			result.height = y + rowHeight + padding;
			return result;
		}
	}

	InlineRowContent InlinePreviewSelector(const char* id, std::vector<PreviewSelectorGroup> groups)
	{
		InlineRowContent content;
		content.height = [groups](float width) { return MeasurePreviewSelector(groups, width).height; };
		content.render = [id, groups](const LayoutRect& bounds)
		{
			const auto geometry = MeasurePreviewSelector(groups, bounds.Width());
			auto* draw = ImGui::GetWindowDrawList(); const auto& palette = GetPalette();
			ImGui::PushID(id);
			for (const auto& divider : geometry.dividers)
				draw->AddLine({ bounds.left + divider.left, bounds.top + divider.top },
					{ bounds.left + divider.left, bounds.top + divider.bottom }, palette.stroke, 1);
			size_t offset = 0;
			for (size_t groupIndex = 0; groupIndex < groups.size(); ++groupIndex)
			{
				const auto& group = groups[groupIndex]; ImGui::PushID(static_cast<int>(groupIndex));
				for (size_t index = 0; index < group.items.size(); ++index, ++offset)
				{
					const auto& item = group.items[index]; const auto& local = geometry.items[offset];
					const ImVec2 origin(bounds.left + local.left, bounds.top + local.top);
					const ImVec2 end(origin.x + Pixels(72), origin.y + Pixels(72));
					ImGui::PushID(static_cast<int>(index)); ImGui::SetCursorScreenPos(origin);
					if (ImGui::InvisibleButton("##preview", { local.Width(), local.Height() }, ImGuiButtonFlags_EnableNav)
						&& group.selectedIndex && *group.selectedIndex != static_cast<int>(index))
					{
						*group.selectedIndex = static_cast<int>(index);
						if (group.changed) *group.changed = true;
					}
					const bool selected = group.selectedIndex && *group.selectedIndex == static_cast<int>(index);
					draw->AddRectFilled(origin, end, ImGui::IsItemHovered() ? palette.rowHover : palette.cardSecondary, Pixels(4));
					draw->AddRect(origin, end, palette.stroke, Pixels(4));
					if (selected) draw->AddRect({ origin.x - Pixels(3), origin.y - Pixels(3) },
						{ end.x + Pixels(3), end.y + Pixels(3) }, palette.accent, Pixels(7), 0, Pixels(2));
					if (ImGui::IsItemFocused()) draw->AddRect({ origin.x + Pixels(2), origin.y + Pixels(2) },
						{ end.x - Pixels(2), end.y - Pixels(2) }, palette.textPrimary, Pixels(2));
					if (item.preview) item.preview({ origin.x, origin.y, end.x, end.y });
					const float labelWidth = (std::min)(Pixels(72), TextWidth(item.label.c_str(), ImFluentTextStyle_Caption));
					TextAt(item.label.c_str(), { origin.x + (Pixels(72) - labelWidth) * 0.5F, end.y + Pixels(6) },
						labelWidth, ImFluentTextStyle_Caption, selected ? palette.textPrimary : palette.textSecondary);
					ImGui::PopID();
				}
				ImGui::PopID();
			}
			ImGui::PopID();
		};
		return content;
	}

	bool ComboRow(const char* id, const char* title, const char* description,
		const char* glyph, int& value, const std::vector<std::string>& items, const char* note, bool showNoteIcon,
		bool keepNoteAsInfo, int disabledItem, const InlineRowContent* inlineContent)
	{
		float width = 160.0F;
		for (const auto& item : items)
			width = (std::max)(width, ControlTextWidth(item.c_str()) / Pixels(1.0F) + 48.0F);
		bool changed = false;
		SettingRow(id, title, description, glyph, (std::min)(320.0F, width), ControlHeight,
			[&](const LayoutRect&) { changed = ComboBox("##select", &value, items, nullptr, 0, disabledItem); }, Card, Stroke, 0, IM_COL32_WHITE, false, note, showNoteIcon,
			inlineContent, keepNoteAsInfo);
		return changed;
	}

	bool ComboPreviewRow(const char* id, const char* title, const char* description,
		const char* glyph, int& value, const std::vector<std::string>& items,
		const std::function<void(const LayoutRect&)>& preview, const char* note)
	{
		constexpr float previewWidth = 44.0F, previewGap = 12.0F;
		float width = 160.0F;
		for (const auto& item : items)
			width = (std::max)(width, ControlTextWidth(item.c_str()) / Pixels(1.0F) + 48.0F);
		bool changed = false;
		SettingRow(id, title, description, glyph, previewWidth + previewGap + (std::min)(320.0F, width), ControlHeight,
			[&](const LayoutRect& bounds)
			{
				preview({ bounds.left, bounds.top, bounds.left + Pixels(previewWidth), bounds.bottom });
				ImGui::SetCursorScreenPos({ bounds.left + Pixels(previewWidth + previewGap), bounds.top });
				ImGui::SetNextItemWidth((std::max)(1.0F, bounds.Width() - Pixels(previewWidth + previewGap)));
				changed = ComboBox("##select", &value, items);
			}, Card, Stroke, 0, IM_COL32_WHITE, false, note);
		return changed;
	}

	bool SliderRow(const char* id, const char* title, const char* description,
		const char* glyph, float& value, float minimum, float maximum, bool& active, const char* format, const char* note)
	{
		bool changed = false;
		active = false;
		SettingRow(id, title, description, glyph, 240.0F, ControlHeight, [&](const LayoutRect& bounds)
			{
				char output[64];
				ImFormatString(output, IM_ARRAYSIZE(output), format, value);
				const float numberWidth = (std::min)(Pixels(72.0F), (std::max)(Pixels(40.0F), TextWidth(output)));
				TextAt(output, { bounds.left, bounds.top + Pixels(6.0F) }, numberWidth);
				ImGui::SetCursorScreenPos({ bounds.left + numberWidth + Pixels(12.0F), bounds.top });
				ImGui::SetNextItemWidth((std::max)(Pixels(24.0F), bounds.Width() - numberWidth - Pixels(12.0F)));
				changed = Slider("##slider", &value, minimum, maximum, format);
				active = ImGui::IsItemActive();
			}, Card, Stroke, 0, IM_COL32_WHITE, false, note);
		return changed;
	}

	bool SliderIntRow(const char* id, const char* title, const char* description,
		const char* glyph, int& value, int minimum, int maximum, bool& active, const char* format, const char* note)
	{
		bool changed = false;
		active = false;
		SettingRow(id, title, description, glyph, 240.0F, ControlHeight, [&](const LayoutRect& bounds)
			{
				char output[64];
				ImFormatString(output, IM_ARRAYSIZE(output), format, value);
				const float numberWidth = (std::min)(Pixels(72.0F), (std::max)(Pixels(40.0F), TextWidth(output)));
				TextAt(output, { bounds.left, bounds.top + Pixels(6.0F) }, numberWidth);
				ImGui::SetCursorScreenPos({ bounds.left + numberWidth + Pixels(12.0F), bounds.top });
				ImGui::SetNextItemWidth((std::max)(Pixels(24.0F), bounds.Width() - numberWidth - Pixels(12.0F)));
				changed = SliderInt("##slider", &value, minimum, maximum, format);
				active = ImGui::IsItemActive();
			}, Card, Stroke, 0, IM_COL32_WHITE, false, note);
		return changed;
	}

	bool TextInputRow(const char* id, const char* title, const char* description,
		const char* glyph, std::string& value, int maxLength, const char* hint, const char* note)
	{
		bool changed = false;
		SettingRow(id, title, description, glyph, 240.0F, ControlHeight, [&](const LayoutRect&)
			{
				// 编辑中的文本由输入框自己持有；提交之前 value 保持上一次保存的内容。
				std::string text = value;
				bool entered = false;
				{
					ControlFontScope font;
					entered = ImFluent::TextBox("##value", text, hint, ImGuiInputTextFlags_EnterReturnsTrue,
						ImFluentTextBoxFlags_None, (std::max)(0, maxLength));
				}
				if ((entered || ImGui::IsItemDeactivatedAfterEdit()) && text != value)
				{
					value = std::move(text);
					changed = true;
				}
			}, Card, Stroke, 0, IM_COL32_WHITE, false, note);
		return changed;
	}

	bool IntegerInputRow(const char* id, const char* title, const char* description,
		const char* glyph, long long& value, long long minimum, long long maximum, const char* note)
	{
		bool changed = false;
		SettingRow(id, title, description, glyph, 180.0F, ControlHeight, [&](const LayoutRect&)
			{
				// 编辑中的文本由输入框自己持有；提交之前 value 保持上一次保存的值。
				std::string text = std::to_string(value);
				const bool entered = TextBox("##value", text, nullptr,
					ImGuiInputTextFlags_CharsDecimal | ImGuiInputTextFlags_EnterReturnsTrue);
				if (!entered && !ImGui::IsItemDeactivatedAfterEdit()) return;
				// 只接受整串都是整数的输入（允许首尾空白与前导正号）；其余一律放弃，输入框回到原值。
				const char* begin = text.data();
				const char* end = begin + text.size();
				while (begin < end && (*begin == ' ' || *begin == '\t')) ++begin;
				while (end > begin && (end[-1] == ' ' || end[-1] == '\t')) --end;
				if (begin < end && *begin == '+') ++begin; // from_chars 不接受正号
				long long parsed = 0;
				const auto result = std::from_chars(begin, end, parsed);
				if (begin == end || result.ptr != end || result.ec == std::errc::invalid_argument) return;
				// 超出 64 位范围时按方向收到对应的一端。
				const long long next = result.ec == std::errc::result_out_of_range
					? (*begin == '-' ? minimum : maximum) : std::clamp(parsed, minimum, maximum);
				if (next != value)
				{
					value = next;
					changed = true;
				}
			}, Card, Stroke, 0, IM_COL32_WHITE, false, note);
		return changed;
	}

	namespace
	{
		// 数字输入行编辑中的草稿。同一时刻只有一个输入框处于编辑状态，所以一份就够；
		// 记下帧号，行不再绘制（切页、窗口隐藏）之后留下的草稿不会在很久以后被当成新的输入。
		struct NumberRowDraft
		{
			ImGuiID id = 0;
			double value = 0.0;
			int frame = -2;
		} numberRowDraft;
	}

	bool NumberInputRow(const char* id, const char* title, const char* description,
		const char* glyph, double& value, double minimum, double maximum, double step, const char* format, const char* note)
	{
		bool changed = false;
		SettingRow(id, title, description, glyph, 180.0F, ControlHeight, [&](const LayoutRect&)
			{
				// 与 NumberBox 内部的输入框是同一个 ID（此处已在行的 ID 作用域之内）。
				const ImGuiID inputId = ImGui::GetID("##value");
				const int frame = ImGui::GetFrameCount();
				const bool resumed = numberRowDraft.id == inputId && numberRowDraft.frame >= frame - 1;
				double draft = resumed ? numberRowDraft.value : value;
				(void)NumberBox("##value", &draft, step, step * 10.0, format);
				if (ImGui::GetActiveID() == inputId)
				{
					// 仍在编辑：只记草稿不提交，免得每敲一个键都产生一次改动。
					numberRowDraft = { inputId, draft, frame };
					return;
				}
				if (numberRowDraft.id == inputId) numberRowDraft = {};
				// 回车、失去焦点或点了加减按钮：收进范围后提交。输入不是有限的数时保持原值。
				if (!std::isfinite(draft)) return;
				draft = std::clamp(draft, minimum, maximum);
				if (draft != value)
				{
					value = draft;
					changed = true;
				}
			}, Card, Stroke, 0, IM_COL32_WHITE, false, note);
		return changed;
	}

	bool ButtonRow(const char* id, const char* title, const char* description,
		const char* glyph, const char* label, bool accent, const char* note)
	{
		bool clicked = false;
		SettingRow(id, title, description, glyph, ButtonWidth(label), ControlHeight,
			[&](const LayoutRect& bounds)
			{
				const std::string stableLabel = std::string(label) + "###action";
				clicked = accent ? AccentButton(stableLabel.c_str(), { bounds.Width(), bounds.Height() })
					: Button(stableLabel.c_str(), { bounds.Width(), bounds.Height() });
			}, Card, Stroke, 0, IM_COL32_WHITE, false, note);
		return clicked;
	}

	int ButtonGroupRow(const char* id, const char* title, const char* description,
		const char* glyph, std::initializer_list<ButtonSpec> buttons, const char* note, ImU32 fill, ImU32 border)
	{
		std::vector<float> widths;
		for (const auto& button : buttons) widths.push_back(ButtonWidth(button.label.c_str()));
		const float available = MeasureRow(ImGui::GetContentRegionAvail().x / Pixels(1.0F),
			FLT_MAX, ControlHeight, glyph && *glyph).actionWidth;
		const auto group = ResolveButtonGroup(widths, (std::min)(ButtonGroupMaximumWidth, available));
		int clicked = -1;
		SettingRow(id, title, description, glyph, group.width, group.height,
			[&](const LayoutRect& bounds)
			{
				size_t index = 0;
				for (const auto& button : buttons)
				{
					const auto& rect = group.items[index];
					ImGui::SetCursorScreenPos({ bounds.left + Pixels(rect.left), bounds.top + Pixels(rect.top) });
					ImGui::PushID(button.id);
					ImFluent::BeginDisabled(button.disabled);
					const std::string label = button.label + "###button";
					const bool pressed = button.accent ? AccentButton(label.c_str(), { Pixels(rect.Width()), Pixels(rect.Height()) })
						: Button(label.c_str(), { Pixels(rect.Width()), Pixels(rect.Height()) });
					ImFluent::EndDisabled();
					ImGui::PopID();
					if (pressed) clicked = static_cast<int>(index);
					++index;
				}
			}, fill, border, 0, IM_COL32_WHITE, false, note);
		return clicked;
	}

	bool NavigationRow(const char* id, const char* title, const char* description, const char* glyph, ImTextureID iconTexture, ImU32 iconTint, const char* note)
	{
		PageBlockScope motion(id);
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		const float width = ImGui::GetContentRegionAvail().x;
		SettingRow(id, title, description, glyph, 24.0F, 24.0F, [&](const LayoutRect& bounds)
			{
				ImFluent::DrawIcon("\uf2b0", { bounds.left, bounds.top }, { bounds.right, bounds.bottom }, 12.0F, TextSecondary);
			}, Card, Stroke, iconTexture, iconTint, false, note);
		const ImVec2 next = ImGui::GetCursorScreenPos();
		ImGui::SetCursorScreenPos(origin);
		ImFluent::PushStyleColor(ImFluentCol_ControlFillDefault, IM_COL32(0, 0, 0, 0));
		ImFluent::PushStyleColor(ImFluentCol_ControlFillSecondary, GetPalette().rowHover);
		ImFluent::PushStyleColor(ImFluentCol_ControlFillTertiary, GetPalette().rowPressed);
		ImFluent::PushStyleColor(ImFluentCol_ControlStrokeDefault, IM_COL32(0, 0, 0, 0));
		// 上游增加顶部高光边，无边框封装需同时清除上下两条边。
		ImFluent::PushStyleColor(ImFluentCol_ElevationControlTop, IM_COL32(0, 0, 0, 0));
		ImFluent::PushStyleColor(ImFluentCol_ElevationControlBottom, IM_COL32(0, 0, 0, 0));
		ImGui::PushID(id);
		const bool clicked = Button("##navigate", { width, (std::max)(1.0F, next.y - origin.y - Pixels(RowGap)) });
		ImGui::PopID();
		ImFluent::PopStyleColor(6);
		ImGui::SetCursorScreenPos(next);
		return clicked;
	}

	bool TabStrip(const char* id, const std::vector<std::string>& labels, int& selected)
	{
		PageBlockScope motion(id);
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		const float available = (std::max)(1.0F, ImGui::GetContentRegionAvail().x);
		const float height = Pixels(36.0F), padding = Pixels(12.0F), gap = Pixels(4.0F);
		ImDrawList* draw = ImGui::GetWindowDrawList();
		bool changed = false;
		float x = 0.0F, y = 0.0F;
		ImGui::PushID(id);
		for (int index = 0; index < static_cast<int>(labels.size()); ++index)
		{
			const float textWidth = TextWidth(labels[index].c_str());
			const float width = textWidth + padding * 2.0F;
			// 标签按顺序排布，放不下时整项换行，不截断文字。
			if (x > 0.0F && x + width > available) { x = 0.0F; y += height + gap; }
			const ImVec2 position{ origin.x + x, origin.y + y };
			const bool active = index == selected;
			ImGui::SetCursorScreenPos(position);
			ImGui::PushID(index);
			// 与标题栏导航按钮同一套无边框 Fluent Button，只换正文字号与选中下划线。
			ImFluent::PushFont(ImFluentTextStyle_Body, BodyText.size);
			ImFluent::PushStyleColor(ImFluentCol_ControlFillDefault, IM_COL32(0, 0, 0, 0));
			ImFluent::PushStyleColor(ImFluentCol_ControlFillSecondary, GetPalette().subtleHover);
			ImFluent::PushStyleColor(ImFluentCol_ControlFillTertiary, GetPalette().subtlePressed);
			ImFluent::PushStyleColor(ImFluentCol_ControlStrokeDefault, IM_COL32(0, 0, 0, 0));
			ImFluent::PushStyleColor(ImFluentCol_ElevationControlTop, IM_COL32(0, 0, 0, 0));
			ImFluent::PushStyleColor(ImFluentCol_ElevationControlBottom, IM_COL32(0, 0, 0, 0));
			ImFluent::PushStyleColor(ImFluentCol_TextPrimary, active ? TextPrimary : TextSecondary);
			const std::string stableLabel = labels[index] + "###tab";
			if (ImFluent::Button(stableLabel.c_str(), { width, height }) && !active)
			{
				selected = index;
				changed = true;
			}
			ImFluent::PopStyleColor(7);
			ImFluent::PopFont();
			ImGui::PopID();
			if (active)
			{
				const float lineWidth = (std::max)(Pixels(16.0F), textWidth * 0.6F);
				const float left = position.x + (width - lineWidth) * 0.5F;
				draw->AddRectFilled({ left, position.y + height - Pixels(3.0F) }, { left + lineWidth, position.y + height },
					Accent, Pixels(1.5F));
			}
			x += width + gap;
		}
		ImGui::PopID();
		ImGui::SetCursorScreenPos(origin);
		ImGui::Dummy({ available, y + height + Pixels(RowGap) });
		return changed;
	}

	bool DragSourceOverlay(const char* id, const ImVec2& min, const ImVec2& max, bool skip, bool holdForTouch, bool* holding)
	{
		const ImVec2 cursor = ImGui::GetCursorScreenPos();
		bool started = false;
		if (holding) *holding = false;
		if (!skip && max.x > min.x && max.y > min.y)
		{
			ImGui::SetCursorScreenPos(min);
			ImGui::InvisibleButton(id, { max.x - min.x, max.y - min.y });
			const auto& io = ImGui::GetIO();
			if (holdForTouch && io.MouseSource != ImGuiMouseSource_Mouse)
			{
				// 触摸/笔：登记为内容型按钮，抓起前越过原生拖动阈值时由帧首的页面拖动滚动夺取活动项；
				// 静止容差与该阈值相同，因此不存在“既不抓起也不滚动”的区间。
				AllowContentDrag();
				const bool active = ImGui::IsItemActive();
				const float tolerance = io.MouseDragThreshold;
				const bool still = io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] < tolerance * tolerance;
				started = active && still && io.MouseDownDuration[ImGuiMouseButton_Left] >= DragSourceTouchHoldSeconds;
				if (holding) *holding = active && still && !started;
			}
			else
			{
				// 鼠标或未启用长按：清除同一按钮此前触摸按住时留下的内容型登记，避免页面拖动滚动抢先接管。
				auto* window = ImGui::GetCurrentWindow();
				const ImGuiID key = ImHashStr("##content-drag-button", 0, window->ID);
				if (ImGui::IsItemActive() && static_cast<ImGuiID>(window->StateStorage.GetInt(key)) == ImGui::GetItemID())
					window->StateStorage.SetInt(key, 0);
				const float threshold = Pixels(io.MouseSource == ImGuiMouseSource_Mouse ? 4.0F : 10.0F);
				started = ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, threshold);
			}
		}
		ImGui::SetCursorScreenPos(cursor);
		return started;
	}

	float ComponentCardTextWidth(float cardWidth)
	{
		// 左：内边距 + 32 DIP 图标 + 内边距；右：内边距 + 28 DIP 操作键 + 4 DIP 间隔。
		return (std::max)(1.0F, cardWidth - Pixels(12.0F) * 3.0F - Pixels(32.0F) - Pixels(28.0F + 4.0F));
	}

	bool ComponentCard(const char* id, const ComponentCardSpec& spec, const ImVec2& size, bool* dragStarted,
		bool holdForTouch, bool* holding)
	{
		// 与其他设置行一样参与页面入场（渐显与上浮）；同一行的卡片顶边相同，共用一个入场次序。
		PageBlockScope motion(id);
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		const ImVec2 bottom{ origin.x + size.x, origin.y + size.y };
		ImDrawList* draw = ImGui::GetWindowDrawList();
		DrawCardSurface(draw, origin, bottom, Card, Stroke, Pixels(4.0F));
		const float padding = Pixels(12.0F), iconSize = Pixels(32.0F), actionSize = Pixels(28.0F);
		const bool hasAction = spec.actionGlyph && *spec.actionGlyph;
		if (spec.iconTexture)
			draw->AddImage(spec.iconTexture, { origin.x + padding, origin.y + (size.y - iconSize) * 0.5F },
				{ origin.x + padding + iconSize, origin.y + (size.y + iconSize) * 0.5F });
		else if (spec.glyph && *spec.glyph)
			ImFluent::DrawIcon(spec.glyph, { origin.x + padding, origin.y + (size.y - iconSize) * 0.5F },
				{ origin.x + padding + iconSize, origin.y + (size.y + iconSize) * 0.5F }, 24.0F, TextPrimary);
		const float textLeft = origin.x + padding * 2.0F + iconSize;
		// 无论有无操作键都按同一文字宽度排版，“+”与垃圾桶切换时文字不跳动。
		const float textWidth = ComponentCardTextWidth(size.x);
		const float textRight = textLeft + textWidth;
		// 标题最多两行；说明按卡片剩余高度显示（最多两行），卡片高度固定，网格不会错位。
		const float titleHeight = (std::min)(TextHeight(spec.title, textWidth), Pixels(BodyText.lineHeight) * 2.0F);
		const float lineHeight = Pixels(CaptionText.lineHeight);
		const float descriptionRoom = (std::max)(0.0F, size.y - padding * 2.0F - titleHeight);
		const float descriptionLines = (std::min)(2.0F, std::floor(descriptionRoom / lineHeight));
		const float descriptionHeight = (std::min)(TextHeight(spec.description, textWidth, ImFluentTextStyle_Caption), lineHeight * descriptionLines);
		const float contentTop = origin.y + (std::max)(padding, (size.y - titleHeight - descriptionHeight) * 0.5F);
		// 卡片高度固定：标题与说明都裁剪在卡片内，超长文案不会压到下一张卡片。
		draw->PushClipRect(origin, bottom, true);
		TextAt(spec.title, { textLeft, contentTop }, textWidth);
		if (spec.description && *spec.description)
		{
			draw->PushClipRect({ textLeft, contentTop + titleHeight }, { textRight, contentTop + titleHeight + descriptionHeight }, true);
			TextAt(spec.description, { textLeft, contentTop + titleHeight }, textWidth, ImFluentTextStyle_Caption, TextSecondary);
			draw->PopClipRect();
		}
		draw->PopClipRect();
		bool clicked = false, actionHovered = false;
		ImGui::PushID(id);
		if (hasAction)
		{
			ImGui::SetCursorScreenPos({ bottom.x - padding * 0.5F - actionSize, origin.y + padding * 0.5F });
			ImFluent::BeginDisabled(!spec.actionEnabled);
			clicked = IconButton("##action", spec.actionGlyph, { actionSize, actionSize });
			ImFluent::EndDisabled();
			actionHovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
			if (spec.actionTooltip && *spec.actionTooltip && actionHovered)
				ImFluent::SetItemTooltip("%s", spec.actionTooltip);
		}
		ImGui::SetCursorScreenPos(origin);
		if (holding) *holding = false;
		const bool drag = dragStarted && DragSourceOverlay("##drag", origin, bottom, actionHovered, holdForTouch, holding);
		if (dragStarted) *dragStarted = drag;
		ImGui::PopID();
		ImGui::SetCursorScreenPos(origin);
		ImGui::Dummy(size);
		return clicked;
	}

	bool Notice(const char* id, const char* title, const char* description,
		ImFluentInfoSeverity severity, const char* actionLabel)
	{
		const ImU32 fill = GetPalette().notice[std::clamp(severity,
			static_cast<int>(ImFluentInfoSeverity_Informational), static_cast<int>(ImFluentInfoSeverity_Critical))];
		bool clicked = false;
		SettingRow(id, title, description, "\uf4a3", actionLabel ? ButtonWidth(actionLabel) : 0.0F,
			actionLabel ? ControlHeight : 0.0F, [&](const LayoutRect& bounds)
			{
				if (actionLabel)
					clicked = Button((std::string(actionLabel) + "###notice-action").c_str(), { bounds.Width(), bounds.Height() });
			}, fill, Stroke);
		return clicked;
	}

	void ApplyScrollbars()
	{
		// 保留 8-DIP 命中轨道，仅绘制中间细灰 thumb，轨道自身透明。
		auto& style = ImGui::GetStyle();
		style.ScrollbarSize = Pixels(ScrollbarTrackSize);
		style.ScrollbarPadding = Pixels(ScrollbarPadding);
		style.ScrollbarRounding = Pixels(3.0F);
		style.Colors[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
		style.Colors[ImGuiCol_ScrollbarGrab] = ImGui::ColorConvertU32ToFloat4(GetPalette().scrollbar);
		style.Colors[ImGuiCol_ScrollbarGrabHovered] = ImGui::ColorConvertU32ToFloat4(GetPalette().scrollbarHovered);
		style.Colors[ImGuiCol_ScrollbarGrabActive] = ImGui::ColorConvertU32ToFloat4(GetPalette().scrollbarActive);
	}

	void ApplyPalette(bool darkMode, BackdropMode backdrop, bool highTransparency)
	{
		// 只在帧边界换色；SetAccentColor 会重建 preset，项目 token 最后覆盖。
		activeDarkMode = ResolveThemeMode(darkMode) == ThemeMode::Dark;
		activePalette = PaletteForTheme(activeDarkMode);
		// 只让原生材质参与大表面合成；纯色回退及前景、描边保持原样。
		if (backdrop != BackdropMode::Solid)
		{
			auto alpha = [](ImU32 value, int opacity) {
				return (value & ~IM_COL32_A_MASK) | (static_cast<ImU32>(opacity) << IM_COL32_A_SHIFT);
			};
			// 根底色是唯一着色层：“透明度高”沿用原 80%，“透明度标准”取 90%，只透出约一半的下层窗口。
			activePalette.appBase = alpha(activePalette.appBase, highTransparency ? 204 : 230);
			activePalette.pageSurface = alpha(activePalette.pageSurface, 230);
			// 卡片与描边按 WinUI 3 CardBackgroundFillColor/CardStrokeColor 取值；控件直接沿用 ImFluent 预设的同名 WinUI 值。
			activePalette.card = activeDarkMode ? IM_COL32(255, 255, 255, 13) : IM_COL32(255, 255, 255, 179);
			activePalette.cardSecondary = activeDarkMode ? IM_COL32(255, 255, 255, 8) : IM_COL32(246, 246, 246, 128);
			activePalette.stroke = activeDarkMode ? IM_COL32(0, 0, 0, 25) : IM_COL32(0, 0, 0, 15);
			// 主页横幅、功能卡与头像底是带色卡片，取与浅色卡片相同的 70% 不透明度。
			activePalette.heroFill = alpha(activePalette.heroFill, 179);
			for (auto& tint : activePalette.featureTint) tint = alpha(tint, 179);
			activePalette.avatarFill = alpha(activePalette.avatarFill, 179);
			// 性能看板档位底色同属带色卡片。
			for (auto& fill : activePalette.performanceFill) fill = alpha(fill, 179);
			// 与 WinUI SubtleFill 一致：半透明叠色随材质变深/变浅，选中项不再是不透明亮白块。
			activePalette.subtleHover = activeDarkMode ? IM_COL32(255, 255, 255, 15) : IM_COL32(0, 0, 0, 9);
			activePalette.subtlePressed = activeDarkMode ? IM_COL32(255, 255, 255, 10) : IM_COL32(0, 0, 0, 6);
		}
		ImFluent::SetThemePreset(activeDarkMode ? ImFluentThemePreset_Dark : ImFluentThemePreset_Light);
		ImFluent::SetAccentColor(ImColor(Accent));
		auto& style = ImFluent::GetStyle();
		style.NavItemHeight = 36.0F;
		style.NavPaneOpenWidth = OpenPaneWidth;
		style.NavPaneCompactWidth = CompactPaneWidth;
		style.ControlHeight = 32.0F;
		style.ControlCornerRadius = 4.0F;
		style.StandardIconSize = NavigationGlyphSize;
		style.ToggleSwitchWidth = 40.0F;
		style.ToggleSwitchHeight = 20.0F;
		const auto& colors = GetPalette();
		auto color = [](ImU32 value) { return ImGui::ColorConvertU32ToFloat4(value); };
		style.Colors[ImFluentCol_TextPrimary] = color(TextPrimary);
		style.Colors[ImFluentCol_TextSecondary] = color(TextSecondary);
		style.Colors[ImFluentCol_TextDisabled] = color(colors.textDisabled);
		style.Colors[ImFluentCol_CardBgDefault] = color(Card);
		style.Colors[ImFluentCol_CardBgSecondary] = color(colors.cardSecondary);
		style.Colors[ImFluentCol_CardStrokeDefault] = color(Stroke);
		style.Colors[ImFluentCol_CardStrokeSolid] = color(Stroke);
		// 浮层和输入控件也复用 LayerFill，保持实色，避免底层文字直接透出。
		const auto& solidColors = PaletteForTheme(activeDarkMode);
		const auto overlay = color(solidColors.cardSecondary);
		style.Colors[ImFluentCol_LayerFillDefault] = overlay;
		style.Colors[ImFluentCol_LayerFillAlt] = overlay;
		style.Colors[ImFluentCol_SolidBgBase] = color(AppBase);
		style.Colors[ImFluentCol_SolidBgQuarternary] = color(solidColors.pageSurface);
		style.Colors[ImFluentCol_SubtleFillSecondary] = color(colors.subtleHover);
		style.Colors[ImFluentCol_SubtleFillTertiary] = color(colors.subtlePressed);
		style.Colors[ImFluentCol_AccentFillSelectedTextBg] = color(colors.selection);

		// ImGui 弹出层与表格同样同步；普通嵌套 child 透明，避免多层叠出亮色底。
		auto* imguiColors = ImGui::GetStyle().Colors;
		imguiColors[ImGuiCol_Text] = color(TextPrimary);
		imguiColors[ImGuiCol_TextDisabled] = color(colors.textDisabled);
		imguiColors[ImGuiCol_WindowBg] = color(AppBase);
		imguiColors[ImGuiCol_ChildBg] = { 0.0F, 0.0F, 0.0F, 0.0F };
		imguiColors[ImGuiCol_PopupBg] = overlay;
		imguiColors[ImGuiCol_TitleBg] = imguiColors[ImGuiCol_TitleBgActive]
			= imguiColors[ImGuiCol_TitleBgCollapsed] = color(solidColors.appBase);
		imguiColors[ImGuiCol_MenuBarBg] = overlay;
		imguiColors[ImGuiCol_Header] = imguiColors[ImGuiCol_HeaderActive] = color(colors.subtleHover);
		imguiColors[ImGuiCol_HeaderHovered] = color(colors.subtlePressed);
		imguiColors[ImGuiCol_TabSelected] = imguiColors[ImGuiCol_TabDimmedSelected] = color(colors.cardSecondary);
		imguiColors[ImGuiCol_TabHovered] = color(colors.subtleHover);
		imguiColors[ImGuiCol_TableHeaderBg] = color(colors.cardSecondary);
		imguiColors[ImGuiCol_TableRowBgAlt] = color(colors.rowHover);
		imguiColors[ImGuiCol_TextSelectedBg] = color(colors.selection);
		ApplyScrollbars();
	}
	ImU32 ChipColor(ChipTone tone)
	{
		const Palette& palette = GetPalette();
		switch (tone)
		{
		case ChipTone::Accent: return palette.accent;
		case ChipTone::Success: return palette.performanceAccent[1];
		case ChipTone::Caution: return palette.performanceAccent[3];
		case ChipTone::Critical: return palette.performanceAccent[4];
		default: return palette.performanceAccent[0];
		}
	}

	float StatusChipWidth(const char* text)
	{
		return TextWidth(text ? text : "", ImFluentTextStyle_Caption) + Pixels(16.0F);
	}

	float DrawStatusChip(ImDrawList* draw, const char* text, ImVec2 position, float height, ChipTone tone)
	{
		if (!text || !*text) return 0.0F;
		const ImU32 color = ChipColor(tone);
		const float width = StatusChipWidth(text);
		// 底色取文字色的约 14% 不透明度，与性能看板的 DrawChip 相同。
		const ImU32 fill = (color & ~IM_COL32_A_MASK) | (static_cast<ImU32>(36) << IM_COL32_A_SHIFT);
		draw->AddRectFilled(position, { position.x + width, position.y + height }, fill, height * 0.5F);
		TextAt(text, { position.x + Pixels(8.0F), position.y + (height - Pixels(16.0F)) * 0.5F }, width, ImFluentTextStyle_Caption, color);
		return width;
	}

	void PageHeaderWithChip(const char* title, const char* description, const char* chipText, ChipTone tone)
	{
		PageBlockScope motion("##page-header");
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		Text(title, ImFluentTextStyle_Title);
		if (chipText && *chipText)
		{
			const float available = ImGui::GetContentRegionAvail().x;
			const float chipHeight = Pixels(24.0F);
			const float x = origin.x + (std::min)(TextWidth(title, ImFluentTextStyle_Title), available) + Pixels(12.0F);
			DrawStatusChip(ImGui::GetWindowDrawList(), chipText, { x, origin.y + (Pixels(TitleText.lineHeight) - chipHeight) * 0.5F },
				chipHeight, tone);
		}
		if (description && *description)
			Text(description, ImFluentTextStyle_Body, TextSecondary);
	}

	ToggleNavigationResult ToggleNavigationRow(const char* id, const char* title, const char* description,
		const char* glyph, bool* toggle, const char* chipText, ChipTone tone, ImTextureID iconTexture, ImU32 iconTint)
	{
		PageBlockScope motion(id);
		ToggleNavigationResult result;
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		const float width = ImGui::GetContentRegionAvail().x;
		// 操作列：与 ToggleRow 相同的“开/关”文字与开关（文字宽 + 52 DIP），再隔 16 DIP 是箭头（24 DIP）。
		// 开关在行画完、覆盖按钮提交之后再提交，才能接住点击。
		const float labelWidth = toggle ? (std::max)(TextWidth(stateOn.c_str()), TextWidth(stateOff.c_str())) : 0.0F;
		const float toggleWidth = toggle ? labelWidth / Pixels(1.0F) + 52.0F + 16.0F : 0.0F;
		LayoutRect toggleBounds{};
		if (chipText && *chipText) SetNextRowTitleChip(chipText, tone);
		SettingRow(id, title, description, glyph, toggleWidth + 24.0F, 24.0F, [&](const LayoutRect& bounds)
			{
				ImFluent::DrawIcon("\uf2b0", { bounds.right - Pixels(24.0F), bounds.top }, { bounds.right, bounds.bottom }, 12.0F, TextSecondary);
				toggleBounds = bounds;
			}, Card, Stroke, iconTexture, iconTint, false, nullptr);
		const ImVec2 next = ImGui::GetCursorScreenPos();
		ImGui::SetCursorScreenPos(origin);
		ImFluent::PushStyleColor(ImFluentCol_ControlFillDefault, IM_COL32(0, 0, 0, 0));
		ImFluent::PushStyleColor(ImFluentCol_ControlFillSecondary, GetPalette().rowHover);
		ImFluent::PushStyleColor(ImFluentCol_ControlFillTertiary, GetPalette().rowPressed);
		ImFluent::PushStyleColor(ImFluentCol_ControlStrokeDefault, IM_COL32(0, 0, 0, 0));
		ImFluent::PushStyleColor(ImFluentCol_ElevationControlTop, IM_COL32(0, 0, 0, 0));
		ImFluent::PushStyleColor(ImFluentCol_ElevationControlBottom, IM_COL32(0, 0, 0, 0));
		ImGui::PushID(id);
		// 允许后提交的开关盖在覆盖按钮之上接收悬停与点击。
		if (toggle) ImGui::SetNextItemAllowOverlap();
		result.navigate = Button("##navigate", { width, (std::max)(1.0F, next.y - origin.y - Pixels(RowGap)) });
		ImFluent::PopStyleColor(6);
		if (toggle)
		{
			// 开关区的右缘在箭头左侧 16 DIP 处；文字在开关区左端，与 ToggleRow 的排法一致。
			const float toggleRight = toggleBounds.right - Pixels(24.0F + 16.0F);
			const float top = toggleBounds.top + (toggleBounds.Height() - Pixels(20.0F)) * 0.5F;
			TextAt(*toggle ? stateOn.c_str() : stateOff.c_str(), { toggleRight - Pixels(52.0F) - labelWidth, top }, labelWidth);
			ImGui::SetCursorScreenPos({ toggleRight - Pixels(40.0F), top });
			result.toggled = ToggleSwitch("##row-toggle", toggle);
		}
		ImGui::PopID();
		ImGui::SetCursorScreenPos(next);
		return result;
	}

	void Divider(bool gapBelow)
	{
		PageBlockScope motion("##divider");
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		const float width = ImGui::GetContentRegionAvail().x;
		// 上一块按惯例在底部留了 RowGap，光标在它下缘之下 RowGap 处：只补到 DividerGap。
		const float top = std::floor(origin.y - Pixels(RowGap) + Pixels(DividerGap));
		const float bottom = top + Pixels(1.0F);
		ImGui::GetWindowDrawList()->AddRectFilled({ origin.x, top }, { origin.x + width, bottom },
			ImFluent::GetColorU32(ImFluentCol_DividerStrokeDefault));
		// 下一块从线下 DividerGap 处开始（gapBelow 为假时紧贴线下）；先用 Dummy 登记占位，再把光标放到准确位置，不带 ImGui 的行距。
		const float next = std::floor(bottom + (gapBelow ? Pixels(DividerGap) : 0.0F));
		ImGui::Dummy({ width, (std::max)(0.0F, next - origin.y) });
		ImGui::SetCursorScreenPos({ origin.x, next });
	}

	void CenteredTextCard(const char* id, const char* text, float widthPixels)
	{
		if (!text || !*text) return;
		const float available = ImGui::GetContentRegionAvail().x;
		const float width = (std::min)(available, widthPixels);
		ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (available - width) * 0.5F);
		if (BeginCard(id, { width, 0.0F }, ImFluentCardStyle_Filled))
			Text(text, ImFluentTextStyle_Body);
		EndCard();
	}

	void CenteredNotice(const char* id, const char* title, const char* text, ImFluentInfoSeverity severity, float widthPixels)
	{
		PageBlockScope motion(id);
		const float available = ImGui::GetContentRegionAvail().x;
		const float width = (std::min)(available, widthPixels);
		const ImVec2 cursor = ImGui::GetCursorScreenPos();
		const ImVec2 origin{ cursor.x + (available - width) * 0.5F, cursor.y };
		const float padding = Pixels(ImFluent::GetStyle().CardPadding);
		const float iconWidth = Pixels(32.0F);
		const float textWidth = (std::max)(1.0F, width - padding * 2.0F - iconWidth);
		const float titleHeight = title && *title ? TextHeight(title, textWidth) : 0.0F;
		const float bodyHeight = text && *text ? TextHeight(text, textWidth, ImFluentTextStyle_Caption) : 0.0F;
		const float gap = titleHeight > 0.0F && bodyHeight > 0.0F ? Pixels(4.0F) : 0.0F;
		const float height = std::ceil((std::max)(Pixels(20.0F), titleHeight + gap + bodyHeight) + padding * 2.0F);
		ImDrawList* draw = ImGui::GetWindowDrawList();
		const ImU32 fill = GetPalette().notice[std::clamp(severity,
			static_cast<int>(ImFluentInfoSeverity_Informational), static_cast<int>(ImFluentInfoSeverity_Critical))];
		DrawCardSurface(draw, origin, { origin.x + width, origin.y + height }, fill, Stroke, Pixels(4.0F));
		ImFluent::DrawIcon("\uf4a3", { origin.x + padding, origin.y + padding }, { origin.x + padding + Pixels(20.0F), origin.y + padding + Pixels(20.0F) },
			RowGlyphSize, TextPrimary);
		const float textLeft = origin.x + padding + iconWidth;
		if (titleHeight > 0.0F) TextAt(title, { textLeft, origin.y + padding }, textWidth);
		if (bodyHeight > 0.0F)
			TextAt(text, { textLeft, origin.y + padding + titleHeight + gap }, textWidth, ImFluentTextStyle_Caption, TextSecondary);
		ImGui::SetCursorScreenPos(cursor);
		ImGui::Dummy({ available, height + Pixels(RowGap) });
	}

	void CenteredGlyph(const char* glyph, float sizeDip, ImU32 color)
	{
		PageBlockScope motion("##centered-glyph");
		const ImVec2 cursor = ImGui::GetCursorScreenPos();
		const float available = ImGui::GetContentRegionAvail().x;
		const float size = Pixels(sizeDip);
		const ImVec2 min{ cursor.x + (available - size) * 0.5F, cursor.y };
		ImFluent::DrawIcon(glyph, min, { min.x + size, min.y + size }, sizeDip, color);
		ImGui::Dummy({ available, size + Pixels(12.0F) });
	}
}

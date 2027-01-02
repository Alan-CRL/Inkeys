#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include "../support/Record.h"
#include "../support/Visual.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <unordered_map>
#include <cstdlib>

#include "../../Inkeys/Inkeys/UI/Setting/Setting.Design.h"
#include "../../Inkeys/Inkeys/UI/Setting/Setting.Typography.h"
#include "../../Inkeys/Inkeys/UI/Setting/Setting.Controls.h"
#include "../../Inkeys/Inkeys/UI/Setting/Setting.Pages.h"
#include "../../Inkeys/Inkeys/UI/Setting/Setting.PerformanceDashboard.h"
#include "../../Inkeys/Inkeys/UI/Setting/Setting.SessionState.h"
#include "../../Inkeys/Inkeys/UI/Setting/Setting.FrameSubmission.h"
#include "../../Inkeys/Inkeys/UI/Setting/Setting.HomeBrand.h"
#include "../../Inkeys/Inkeys/UI/Setting/Setting.Scroll.h"
#include "../../Inkeys/IdtI18n.h"
#include "../../Inkeys/IdtI18nKeys.g.h"
#include "home_warp.h"
#include "../support/Artifacts.h"
#include "../../Inkeys/additional/imfluent/imfluent.h"
#include "../../Inkeys/additional/imfluent/imfluent_internal.h"
#include "../../Inkeys/additional/imfluent/imfluent_icons.h"
#include "../../Inkeys/additional/imgui/imgui_internal.h"

#include <array>
#include <cfloat>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <format>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>
#include <unordered_set>

import Inkeys.Other.Config;

// 导航测试只读取语言源的标签，不初始化产品配置、资源或异步服务。
std::string I18n::getA(std::string key)
{
	const auto found = i18n.find(key);
	return found == i18n.end() ? key : found->second;
}

bool I18n::isIdentifying(const wchar_t* language)
{
	return identifying == language;
}

namespace
{
	using namespace Inkeys::UI::Setting;
	namespace Design = Inkeys::UI::Setting::Design;

	struct Checks
	{
		int failures = 0;
		void Expect(bool condition, const char* name, std::source_location where = std::source_location::current())
		{
			(void)Inkeys::Testing::Record(condition, name, where);
			if (condition) return;
			++failures;
			std::cerr << "[SettingDesign] failed: " << name << '\n';
		}
	};

	// 所有点击复制都进入内存后端，回归不得覆盖用户系统剪贴板。
	struct ClipboardProbe
	{
		std::vector<std::string> values;
		decltype(ImGui::GetPlatformIO().Platform_SetClipboardTextFn) previous;
		inline static ClipboardProbe* active = nullptr;
		ClipboardProbe* previousProbe = nullptr;
		ClipboardProbe() : previous(ImGui::GetPlatformIO().Platform_SetClipboardTextFn), previousProbe(active)
		{
			active = this;
			ImGui::GetPlatformIO().Platform_SetClipboardTextFn = [](ImGuiContext*, const char* value) {
				if (active) active->values.emplace_back(value);
			};
		}
		~ClipboardProbe() { ImGui::GetPlatformIO().Platform_SetClipboardTextFn = previous; active = previousProbe; }
	};

	void CheckDrawData(Checks& checks);

	bool Near(float left, float right, float tolerance = 0.001F)
	{
		return std::abs(left - right) <= tolerance;
	}

	bool SameRect(const LayoutRect& left, const LayoutRect& right)
	{
		return Near(left.left, right.left) && Near(left.top, right.top)
			&& Near(left.right, right.right) && Near(left.bottom, right.bottom);
	}

	bool Disjoint(const LayoutRect& left, const LayoutRect& right)
	{
		return left.right <= right.left || right.right <= left.left
			|| left.bottom <= right.top || right.bottom <= left.top;
	}

	bool Contains(const LayoutRect& outer, const LayoutRect& inner)
	{
		return inner.left >= outer.left && inner.top >= outer.top
			&& inner.right <= outer.right && inner.bottom <= outer.bottom
			&& inner.Width() >= 0.0F && inner.Height() >= 0.0F;
	}

	void CheckNavigation(Checks& checks)
	{
		Design::NavigationState state;
		state.Resize(960.0F);
		const auto open = Design::ResolveShellGeometry(960.0F, 700.0F, state);
		checks.Expect(state.Expanded() && !state.narrow,
			"default desktop navigation opens");
		state.Toggle();
		const auto compact = Design::ResolveShellGeometry(960.0F, 700.0F, state);
		checks.Expect(!state.Expanded() && state.desktopCompact
			&& compact.content.left < open.content.left
			&& Near(compact.pane.left, open.pane.left),
			"desktop collapse releases content width without moving the leading axis");

		state.Resize(720.0F);
		const auto narrow = Design::ResolveShellGeometry(720.0F, 520.0F, state);
		state.Toggle();
		const auto overlay = Design::ResolveShellGeometry(720.0F, 520.0F, state);
		checks.Expect(state.overlayOpen && state.Expanded()
			&& overlay.pane.Width() > narrow.pane.Width()
			&& SameRect(overlay.content, narrow.content)
			&& Near(overlay.pageWidth, narrow.pageWidth),
			"opening narrow overlay preserves content position and width");
		state.Resize(800.0F);
		checks.Expect(state.overlayOpen && state.desktopCompact,
			"resize within narrow mode preserves overlay and desktop preference");
		state.DismissOverlay();
		checks.Expect(!state.overlayOpen && state.desktopCompact,
			"dismiss closes only overlay");
		state.Toggle();
		state.Resize(960.0F);
		checks.Expect(!state.overlayOpen && !state.Expanded() && state.desktopCompact,
			"returning to desktop clears overlay and restores manual collapse");
		state.Toggle();
		state.Resize(720.0F);
		state.Resize(960.0F);
		checks.Expect(state.Expanded() && !state.desktopCompact,
			"desktop open preference also survives the narrow round trip");

		for (const float width : { 720.0F, 800.0F, 960.0F, 1200.0F, 1440.0F })
		{
			state.Resize(width);
			const auto shell = Design::ResolveShellGeometry(width, 700.0F, state);
			const LayoutRect window{ 0.0F, 0.0F, width, 700.0F };
			const LayoutRect page{ shell.content.left + shell.pageOffset,
				shell.content.top, shell.content.left + shell.pageOffset + shell.pageWidth,
				shell.content.bottom };
			checks.Expect(Contains(window, shell.pane) && Contains(window, shell.content)
				&& Contains(shell.content, page)
				&& Near(page.left - shell.content.left, shell.content.right - page.right),
				"responsive shell retains bounded panes and symmetric page gutters");
		}
	}

	void CheckNavigationPaneGeometry(Checks& checks)
	{
		for (float scale : { 1.0F, 1.25F, 1.5F, 1.875F, 2.0F, 4.0F })
			for (const ImVec2 size : { ImVec2(720, 520), ImVec2(960, 700), ImVec2(1440, 900) })
				for (bool expanded : { false, true })
				{
					Design::NavigationState state;
					state.Resize(size.x * scale / scale);
					if (state.Expanded() != expanded) state.Toggle();
					const auto shell = Design::ResolveShellGeometry(size.x, size.y, state);
					const auto regions = Design::ResolveNavigationPaneGeometry(
						shell.pane.Width(), shell.pane.Height());
					const LayoutRect pane{ 0, 0, shell.pane.Width(), shell.pane.Height() };
					checks.Expect(regions.fits && Contains(pane, regions.top) && Contains(pane, regions.middle)
						&& Contains(pane, regions.footer) && Disjoint(regions.top, regions.middle)
						&& Disjoint(regions.middle, regions.footer) && Contains(regions.top, regions.menu),
						"production pane geometry fits disjoint fixed and scrolling regions at all sizes/DPI/modes");
					for (const auto& row : regions.topItems)
						checks.Expect(Contains(regions.top, row) && Near(row.Height(), 36),
							"two fixed top navigation rows retain 36 DIP height");
					for (const auto& row : regions.footerItems)
						checks.Expect(Contains(regions.footer, row) && Near(row.Height(), 36),
							"community/sponsor/restart/exit fit the measured fixed footer");
					checks.Expect(regions.menu.bottom <= regions.topItems[0].top
						&& regions.topItems[1].bottom < regions.separators[0].top
						&& regions.separators[1].bottom < regions.footerItems[0].top
						&& regions.footerItems[1].bottom < regions.separators[2].top
						&& regions.separators[2].bottom < regions.footerItems[2].top,
						"menu, all three thin separators and fixed rows keep their requested order");
					for (const auto& divider : regions.separators)
						checks.Expect(Contains(pane, divider) && Near(divider.Height(), 1),
							"separators stay within the pane and one DIP thick");
					checks.Expect(Near(regions.footer.bottom - regions.footerItems[3].bottom, 8)
						&& Near(regions.footer.Height(), 184),
						"footer ends after close action with only its original bottom inset and no debug reservation");
					checks.Expect(Near(regions.middleContentHeight, 36.0F * Design::NavigationMiddleItemCount + 4.0F * (Design::NavigationMiddleItemCount - 1))
						&& Near(regions.top.Height() + regions.middle.Height() + regions.footer.Height(), pane.Height())
						&& (size.y != 520 || regions.middleContentHeight > regions.middle.Height()),
						"remaining height alone budgets the thirteen-root middle with overflow at minimum size");
				}
		const auto shortPane = Design::ResolveNavigationPaneGeometry(248, 240);
		checks.Expect(!shortPane.fits && Near(shortPane.middle.Height(), 0)
			&& Disjoint(shortPane.top, shortPane.footer),
			"abnormally short existing client explicitly reports insufficient height without fixed-region overlap");
	}

	std::filesystem::path FindFontDirectory()
	{
		std::array<wchar_t, 32768> executable{};
		const DWORD length = GetModuleFileNameW(nullptr, executable.data(),
			static_cast<DWORD>(executable.size()));
		const auto executableDirectory = length > 0 && length < executable.size()
			? std::filesystem::path(executable.data()).parent_path() : std::filesystem::path{};
		// 工作目录、编译来源和 exe 位置都能定位字库；找不到真实字库必须失败。
		for (auto root : { std::filesystem::current_path(),
			std::filesystem::absolute(std::filesystem::path(__FILE__)).parent_path(),
			executableDirectory })
		{
			for (int depth = 0; depth < 7 && !root.empty(); ++depth)
			{
				const auto fonts = root / "Inkeys" / "src" / "ttf";
				if (std::filesystem::is_regular_file(fonts / "HarmonyOS_Sans_SC_Regular.ttf"))
					return fonts;
				const auto parent = root.parent_path();
				if (parent == root) break;
				root = parent;
			}
		}
		return {};
	}

	struct FontData
	{
		const char* name;
		std::vector<char> bytes;
	};

	bool LoadNavigationLabels(const std::filesystem::path& fontDirectory, const char* language = "zh-CN")
	{
		std::ifstream stream(fontDirectory.parent_path() / "i18n" / (std::string(language) + ".jsonc"), std::ios::binary);
		Json::Value source;
		Json::CharReaderBuilder reader;
		std::string errors;
		if (!Json::parseFromStream(reader, stream, &source, &errors)) return false;
		I18n::i18n.clear();
		auto flatten = [&](auto&& self, const Json::Value& node, const std::string& path) -> void {
			if (node.isString()) I18n::i18n[path] = node.asString();
			else if (node.isObject())
				for (const auto& key : node.getMemberNames())
					self(self, node[key], path.empty() ? key : path + "/" + key);
		};
		flatten(flatten, source, "");
		I18n::identifying = std::wstring(language, language + std::strlen(language));
		return !I18n::i18n.empty();
	}

	struct ImGuiSession
	{
		ImGuiContext* previous = ImGui::GetCurrentContext();
		ImGuiContext* context = ImGui::CreateContext();

		ImGuiSession()
		{
			ImGui::SetCurrentContext(context);
			ImFluent::ResetContext();
			auto& io = ImGui::GetIO();
			io.IniFilename = nullptr;
			io.LogFilename = nullptr;
			io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
			io.DisplaySize = ImVec2(1440.0F, 1000.0F);
			io.DeltaTime = 1.0F / 60.0F;
			// 只启用 CPU atlas 的动态字号路径，不注册任何平台或渲染后端。
			auto& platform = ImGui::GetPlatformIO();
			platform.Renderer_TextureMaxWidth = 16384;
			platform.Renderer_TextureMaxHeight = 16384;
		}

		~ImGuiSession()
		{
			ImFluent::ResetContext();
			ImGui::DestroyContext(context);
			ImGui::SetCurrentContext(previous);
		}
	};

	float MeasureHeight(ImFont* font, const char* text,
		Design::TypographyMetrics metrics, float widthDip, float scale)
	{
		if (!text || !*text) return 0.0F;
		const auto style = metrics.size == Design::CaptionText.size
			? ImFluentTextStyle_Caption : ImFluentTextStyle_Body;
		ImFluent::SetFluentTextStyleFont(style, font, metrics.size);
		return Design::TextHeight(text, widthDip * scale, style) / scale;
	}

	void CheckMeasuredRows(Checks& checks, ImFont* font, float scale)
	{
		constexpr const char* title = "保持设置窗口与书写工具在最前端";
		constexpr const char* description =
			"较短的置顶间隔会增加资源消耗。When a presentation changes focus, "
			"keep the writing tools available without covering the setting description.";
		constexpr const char* longAction = "Create a desktop shortcut for all users";
		const float actionWidth = font->CalcTextSizeA(
			Design::BodyText.size * scale, FLT_MAX, 0.0F, longAction).x / scale + 32.0F;
		for (const float windowWidth : { 720.0F, 960.0F, 1440.0F })
		{
			Design::NavigationState navigation;
			// 布局 API 只接收 DIP；物理窗口尺寸在边界除以有效倍率一次。
			const float widthDip = windowWidth * scale / scale;
			navigation.Resize(widthDip);
			const auto shell = Design::ResolveShellGeometry(widthDip, 700.0F, navigation);
			for (const float requestedAction : { 76.0F, actionWidth, actionWidth * 2.0F + 8.0F })
			{
				const auto measure = Design::MeasureRow(shell.pageWidth, requestedAction, 32.0F);
				const float textHeight = MeasureHeight(font, title, Design::BodyText,
					measure.textWidth, scale)
					+ MeasureHeight(font, description, Design::CaptionText, measure.textWidth, scale);
				const auto row = Design::ResolveRowLayout(measure, textHeight);
				const LayoutRect bounds{ 0.0F, 0.0F, shell.pageWidth, row.height };
				checks.Expect(Contains(bounds, row.text) && Contains(bounds, row.icon)
					&& Contains(bounds, row.action) && Disjoint(row.text, row.action)
					&& Disjoint(row.text, row.icon) && Disjoint(row.icon, row.action),
					"measured Chinese and English rows contain disjoint text, icon and action");
				checks.Expect(Near(row.action.right, shell.pageWidth - measure.padding)
					&& Near(row.action.Width(), measure.actionWidth),
					"short and long actions anchor their actual right edge to the same inset");
				checks.Expect(row.stacked
					? row.action.top >= row.text.bottom + 12.0F
					: Near(row.text.top + row.text.Height() * 0.5F,
						row.action.top + row.action.Height() * 0.5F),
					"rows center inline controls or put constrained actions below text");
			}
		}

		const auto narrowMeasure = Design::MeasureRow(320.0F, actionWidth, 64.0F);
		const auto large = Design::MeasureRow(1040.0F, actionWidth, 64.0F);
		const auto smallRow = Design::ResolveRowLayout(narrowMeasure,
			MeasureHeight(font, description, Design::BodyText, narrowMeasure.textWidth, scale));
		const auto largeRow = Design::ResolveRowLayout(large,
			MeasureHeight(font, description, Design::BodyText, large.textWidth, scale));
		checks.Expect(smallRow.stacked && !largeRow.stacked && smallRow.height > largeRow.height,
			"long measured content reflows and grows at constrained content width");
		const auto textOnly = Design::MeasureRow(320.0F, 0.0F, 0.0F, false);
		const auto textOnlyRow = Design::ResolveRowLayout(textOnly,
			MeasureHeight(font, description, Design::BodyText, textOnly.textWidth, scale));
		checks.Expect(!textOnlyRow.stacked && textOnlyRow.text.left < smallRow.text.left
			&& textOnlyRow.text.Width() > smallRow.text.Width(),
			"text-only rows reclaim icon and action space");
	}

	void CheckSettingAttentionRows(Checks& checks, const std::array<ImFont*, 5>& fonts, float scale)
	{
		const char* descriptions[]{ "调整窗口在桌面上的显示方式，保持书写与操作连贯。",
			"調整視窗在桌面上的顯示方式，保持書寫與操作連貫。",
			"Choose how the window stays visible while you write and interact with other applications." };
		const char* notes[]{ "重新启动软件后生效。启用此功能前，请确认当前账户已获得访问该位置的权限，并妥善保存尚未备份的文件。",
			"重新啟動軟體後生效。啟用此功能前，請確認目前帳戶已取得存取該位置的權限，並妥善儲存尚未備份的檔案。",
			"Restart the application to apply this change. Make sure your account can access this location and save any files that have not been backed up." };
		int frames = 0;
		for (int language = 0; language < 3; ++language)
		for (bool dark : { false, true })
		{
			Design::BindTextFonts(fonts[language == 1 ? 2 : 0], fonts[language == 1 ? 3 : 1]);
			ImFluent::SetIconFont(fonts.back()); Design::ApplyPalette(dark);
			struct Sample { float height = 0, reveal = 0; LayoutRect action, note; };
			auto draw = [&](float width, const char* description, const char* note, bool animate) {
				const bool noteIsDescription = (!description || !*description) && note && *note;
				const char* displayedDescription = noteIsDescription ? note : description;
				const char* extraNote = noteIsDescription ? nullptr : note;
				Design::ConfigureRowAnimations(1.0F / 60, animate, 1);
				auto& io = ImGui::GetIO(); io.DisplaySize = { 1600 * scale, 1800 * scale }; io.DeltaTime = 1.0F / 60;
				io.AddMousePosEvent(-1000,-1000); io.AddMouseButtonEvent(0,false);
				ImGui::NewFrame(); ImGui::SetNextWindowPos({0,0}); ImGui::SetNextWindowSize({width*scale,1600*scale});
				ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{0,0});
				ImGui::Begin("##attention-layout",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoScrollbar);
				ImGui::PopStyleVar(); ImGui::PushID(language * 2 + dark);
				const ImVec2 origin = ImGui::GetCursorScreenPos();
				const float actualWidth = ImGui::GetContentRegionAvail().x / scale;
				const auto measure = Design::MeasureRow(actualWidth,180,32);
				const int firstVertex = ImGui::GetWindowDrawList()->VtxBuffer.Size;
				int endText = firstVertex, calls = 0; Sample sample;
				Design::SettingRow("attention", "Screen drawing", description,"\uf6a9",180,32,
					[&](const LayoutRect& bounds) { ++calls; sample.action=bounds; endText=ImGui::GetWindowDrawList()->VtxBuffer.Size;
						ImGui::Dummy({bounds.Width(),bounds.Height()}); }, Design::Card,Design::Stroke,0,IM_COL32_WHITE,false,note);
				ImGui::PushID("attention"); sample.reveal=ImGui::GetStateStorage()->GetFloat(ImGui::GetID("##description-value")); ImGui::PopID();
				const auto noteHeight = [&](float widthDip) {
					return extraNote && *extraNote ? (std::max)(Design::CaptionText.lineHeight,
						Design::TextHeight(extraNote,(std::max)(1.0F,(widthDip-Design::CaptionText.lineHeight-6)*scale),ImFluentTextStyle_Caption)/scale) : 0.0F;
				};
				const float descHeight = Design::TextHeight(displayedDescription,Design::DescriptionWidth(measure,sample.reveal)*scale,ImFluentTextStyle_Caption)/scale;
				const float inlineDescHeight = Design::TextHeight(displayedDescription,measure.textWidth*scale,ImFluentTextStyle_Caption)/scale;
				const float titleHeight = Design::TextHeight("Screen drawing",measure.textWidth*scale)/scale;
				const auto geometry = Design::ResolveRowWithNote(measure,titleHeight,descHeight,inlineDescHeight,
					noteHeight(Design::DescriptionWidth(measure,sample.reveal)),noteHeight(measure.textWidth),sample.reveal);
				sample.height=geometry.height;
				const auto physical = [&](LayoutRect rect) { return LayoutRect{origin.x+rect.left*scale,origin.y+rect.top*scale,
					origin.x+rect.right*scale,origin.y+rect.bottom*scale}; };
				sample.note=physical(geometry.note);
				const LayoutRect card{0,0,actualWidth,geometry.height};
				checks.Expect(calls==1 && SameRect(sample.action,physical(geometry.action)),"attention row submits its action once at measured bounds");
				checks.Expect(Contains(card,geometry.title)&&Contains(card,geometry.description)&&Contains(card,geometry.action),"attention row contains all original regions");
				checks.Expect(Disjoint(geometry.title,geometry.action)&&Disjoint(geometry.description,geometry.action),"attention description motion avoids the action");
				checks.Expect(Near(ImGui::GetCursorScreenPos().y,origin.y+(geometry.height+Design::RowGap)*scale,1),"following cursor includes the full note and gap");
				if (!extraNote || !*extraNote)
				{
					const auto before = Design::ResolveMultilineRowLayout(measure,titleHeight,descHeight,inlineDescHeight,sample.reveal);
					checks.Expect(Near(before.height,geometry.height)&&SameRect(before.title,geometry.title)&&SameRect(before.description,geometry.description)
						&&SameRect(before.action,geometry.action)&&SameRect(before.icon,geometry.icon),"no extra note preserves exact ordinary-description geometry");
					if (noteIsDescription)
					{
						int descriptionVertices = 0, informationVertices = 0, expectedGlyphs = 0;
						const auto* list = ImGui::GetWindowDrawList();
						for (int i = firstVertex; i < endText; ++i)
						{
							descriptionVertices += list->VtxBuffer[i].col == Design::TextSecondary;
							informationVertices += list->VtxBuffer[i].col == Design::Accent;
						}
						ImFluent::PushFont(ImFluentTextStyle_Caption);
						for (const char* cursor = displayedDescription; *cursor;)
						{
							unsigned int codepoint; cursor += ImTextCharFromUtf8(&codepoint,cursor,nullptr);
							const auto* glyph = ImGui::GetFontBaked()->FindGlyph(static_cast<ImWchar>(codepoint));
							if (codepoint >= 32 && glyph && glyph->Visible) ++expectedGlyphs;
						}
						ImFluent::PopFont();
						checks.Expect(informationVertices == 0 && descriptionVertices == expectedGlyphs * 4,
							"standalone prerequisite emits its complete ordinary-description text without an information glyph");
					}
				}
				else
				{
					checks.Expect(Contains(card,geometry.note)&&Disjoint(geometry.note,geometry.action)&&Disjoint(geometry.note,geometry.title)
						&&Disjoint(geometry.note,geometry.description),"wrapped note stays below explanation and outside action throughout reflow");
					const float inset=(Design::CaptionText.lineHeight+6)*scale;
					LayoutRect iconInk{FLT_MAX,FLT_MAX,-FLT_MAX,-FLT_MAX}; int icons=0, textVertices=0;
					const auto* list=ImGui::GetWindowDrawList();
					for(int i=firstVertex;i<endText;++i)
					{
						const auto& vertex=list->VtxBuffer[i];
						if(vertex.col==Design::Accent)
						{
							++icons; iconInk.left=(std::min)(iconInk.left,vertex.pos.x); iconInk.right=(std::max)(iconInk.right,vertex.pos.x);
							iconInk.top=(std::min)(iconInk.top,vertex.pos.y); iconInk.bottom=(std::max)(iconInk.bottom,vertex.pos.y);
						}
						if(vertex.col==Design::TextPrimary && vertex.pos.y>=sample.note.top-0.5F && vertex.pos.x>=sample.note.left+inset-1)
						{
							++textVertices;
							checks.Expect(vertex.pos.x<=sample.note.right+1 && vertex.pos.y<=sample.note.bottom+1,"actual normal-color note glyph stays inside wrapped allocation");
						}
					}
					int expectedGlyphs=0;
					ImFluent::PushFont(ImFluentTextStyle_Caption);
					for(const char* cursor=extraNote;*cursor;)
					{
						unsigned int codepoint; cursor+=ImTextCharFromUtf8(&codepoint,cursor,nullptr);
						const auto* glyph=ImGui::GetFontBaked()->FindGlyph(static_cast<ImWchar>(codepoint));
						if(codepoint>=32 && glyph && glyph->Visible)++expectedGlyphs;
					}
					ImFluent::PopFont();
					// 实心 i 直接绘制：强调色圆盘内圈顶点（抗锯齿外缘透明，不计入）应接近 0.9375 em 圆径。
					const float badge=0.9375F*Design::CaptionText.size*scale;
					checks.Expect(icons>0 && Near(iconInk.Width(),badge-1,1.0F)&&Near(iconInk.Height(),badge-1,1.0F),"one blue information badge uses the Caption icon size");
					checks.Expect(textVertices==expectedGlyphs*4 && iconInk.right<=sample.note.left+inset,"note emits every localized glyph once in normal foreground beside the information icon");
				}
				const float nextTop=ImGui::GetCursorScreenPos().y;
				Design::SettingRow("following","Following row",nullptr,nullptr,80,32,[&](const LayoutRect& bounds){
					checks.Expect(bounds.top>=nextTop,"next real control starts after note allocation"); ImGui::Dummy({bounds.Width(),bounds.Height()}); });
				ImGui::PopID(); ImGui::End(); ImGui::Render(); CheckDrawData(checks); ++frames;
				return sample;
			};
			for(float width:{900.0F,500.0F,320.0F})
			for(const char* description:{descriptions[language],"",static_cast<const char*>(nullptr)})
			{
				const auto plain=draw(width,description,nullptr,false),empty=draw(width,description,"",false);
				checks.Expect(Near(plain.height,empty.height)&&SameRect(plain.action,empty.action),"empty note does not reserve hidden space");
				const auto noted=draw(width,description,notes[language],false);
				checks.Expect(noted.height>=plain.height,"long localized content contributes measured height");
				if (!description || !*description)
				{
					const auto ordinary = draw(width,notes[language],nullptr,false);
					checks.Expect(Near(noted.height,ordinary.height)&&SameRect(noted.action,ordinary.action),
						"note without description has the same real row geometry as a normal description");
				}
			}
			draw(900,descriptions[language],notes[language],false);
			bool intermediate=false;
			for(float width:{500.0F,900.0F})
			for(int frame=0;frame<12;++frame)
			{
				const auto sample=draw(width,descriptions[language],notes[language],true);
				intermediate|=sample.reveal>0 && sample.reveal<1;
			}
			checks.Expect(intermediate,"note and explanation participate in live description movement");
		}
		// 逐个调用公开封装，确保note透传；没有后台、窗口或渲染设备。
		Design::BindTextFonts(fonts[0],fonts[1]); ImFluent::SetIconFont(fonts.back()); Design::ApplyPalette(false);
		for(int kind=0;kind<7;++kind)
		{
			float heights[2]{};
			for(int withNote=0;withNote<2;++withNote)
			{
				Design::ConfigureRowAnimations(0,false,1); ImGui::NewFrame(); ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize({900*scale,1000*scale});
				ImGui::Begin("##attention-wrappers",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings);
				bool toggle=false,active=false;int selected=0,integer=2;float value=2;const char* note=withNote?"Restart the application to apply this change.":nullptr;
				const float top=ImGui::GetCursorScreenPos().y;
				switch(kind)
				{
				case 0: Design::ToggleRow("toggle","Title","Explanation","\uf6a9",toggle,note);break;
				case 1: Design::ComboRow("combo","Title","Explanation","\uf6a9",selected,{"Option one","Option two"},note);break;
				case 2: Design::SliderRow("slider","Title","Explanation","\uf6a9",value,0,5,active,"%.1f",note);break;
				case 3: Design::SliderIntRow("integer","Title","Explanation","\uf6a9",integer,0,5,active,"%d",note);break;
				case 4: Design::ButtonRow("button","Title","Explanation","\uf6a9","Apply",false,note);break;
				case 5: Design::ButtonGroupRow("buttons","Title","Explanation","\uf6a9",{{"first","Apply"},{"second","Reset"}},note);break;
				case 6: Design::NavigationRow("navigation","Title","Explanation","\uf6a9",0,IM_COL32_WHITE,note);break;
				}
				heights[withNote]=ImGui::GetCursorScreenPos().y-top;
				const float infoTop=ImGui::GetCursorScreenPos().y;
				Design::InfoText(""); checks.Expect(Near(infoTop,ImGui::GetCursorScreenPos().y),"empty group information emits no layout item");
				Design::InfoText(note);checks.Expect(!withNote || ImGui::GetCursorScreenPos().y>infoTop,"group information shares automatic measured layout");
				ImGui::End();ImGui::Render();CheckDrawData(checks);++frames;
			}
			checks.Expect(heights[1]>heights[0],"public setting-row wrapper reserves its optional note");
		}
		Design::ApplyPalette(false);Design::ConfigureRowAnimations(0,false,1);
		std::cout<<"[SettingAttention] scale="<<scale<<" frames="<<frames<<'\n';
	}

	// 三种整行输入控件（文本、整数、数字）：备注透传；没有输入时不产生改动、值保持原样。
	// 单独成函数、放在每档缩放的最后运行：输入框会往共享的字体图集里补字形，
	// 放在前面会改变后续用例里图集扩容的时机（越南语说明文字的字图用例对此敏感）。
	void CheckInputRowWrappers(Checks& checks, const std::array<ImFont*, 5>& fonts, float scale)
	{
		Design::BindTextFonts(fonts[0],fonts[1]); ImFluent::SetIconFont(fonts.back()); Design::ApplyPalette(false);
		int frames=0;
		for(int kind=0;kind<3;++kind)
		{
			float heights[2]{};
			for(int withNote=0;withNote<2;++withNote)
			{
				ImGui::GetIO().AddMousePosEvent(-100,-100); ImGui::GetIO().AddMouseButtonEvent(0,false);
				Design::ConfigureRowAnimations(0,false,1); ImGui::NewFrame(); ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize({900*scale,1000*scale});
				ImGui::Begin("##input-row-wrappers",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings);
				std::string text="abc";long long integer=3;double number=2.5;bool changed=false;
				const char* note=withNote?"Restart the application to apply this change.":nullptr;
				const float top=ImGui::GetCursorScreenPos().y;
				switch(kind)
				{
				case 0: changed=Design::TextInputRow("text-input","Title","Explanation","\uf6a9",text,16,nullptr,note);break;
				case 1: changed=Design::IntegerInputRow("integer-input","Title","Explanation","\uf6a9",integer,0,10,note);break;
				case 2: changed=Design::NumberInputRow("number-input","Title","Explanation","\uf6a9",number,0,10,0.5,"%.2f",note);break;
				}
				checks.Expect(!changed && text=="abc" && integer==3 && number==2.5,"idle input rows report no change and keep their values");
				heights[withNote]=ImGui::GetCursorScreenPos().y-top;
				ImGui::End();ImGui::Render();CheckDrawData(checks);++frames;
			}
			checks.Expect(heights[1]>heights[0],"input-row wrappers reserve their optional note");
		}
		Design::ConfigureRowAnimations(0,false,1);
		std::cout<<"[InputRows] scale="<<scale<<" frames="<<frames<<'\n';
	}

	void CheckMultilineRowAnimations(Checks& checks, const std::array<ImFont*, 5>& fonts,
		const std::filesystem::path& fontDirectory, float scale)
	{
		const std::array<const char*, 3> languages{ "zh-CN", "zh-TW", "en-US" };
		for (size_t language = 0; language < languages.size(); ++language)
		{
			std::ifstream stream(fontDirectory.parent_path() / "i18n"
				/ (std::string(languages[language]) + ".jsonc"), std::ios::binary);
			Json::Value source;
			Json::CharReaderBuilder reader;
			std::string errors;
			if (!Json::parseFromStream(reader, stream, &source, &errors))
			{
				checks.Expect(false, "responsive rows load the actual SC/TC/English localization fixtures");
				continue;
			}
			const auto& setting = source["SettingsUI"]["Regular"]["Behavior"]["TopWindow"];
			const std::string title = setting["N"].asString(), description = setting["E"].asString();
			checks.Expect(!title.empty() && !description.empty(), "top interval retains its complete localized explanation");
			Design::BindTextFonts(fonts[language == 1 ? 2 : 0], fonts[language == 1 ? 3 : 1]);
			ImFluent::SetIconFont(fonts.back());
			for (bool dark : { false, true })
			for (int kind = 0; kind < 3; ++kind)
			{
				struct Sample { float reveal = 0, target = 0, height = 0; Design::RowMeasure measure; LayoutRect description; };
				int calls = 0;
				float value = 1.25F;
				int selected = 0;
				bool diagnosed = false;
				auto draw = [&](float width, float requestedAction, bool enabled, float rate,
					bool visible = true, float delta = 1.0F / 120.0F,
					const char* windowId = "##multiline-transition") {
					Design::ApplyPalette(dark);
					Design::ConfigureRowAnimations(delta, enabled, rate);
					auto& io = ImGui::GetIO();
					io.DeltaTime = (std::max)(delta, 0.001F);
					io.DisplaySize = { 1440 * scale, 1600 * scale };
					io.AddMousePosEvent(-1000, -1000); io.AddMouseButtonEvent(0, false);
					ImGui::NewFrame();
					ImGui::SetNextWindowPos({ 0, 0 });
					ImGui::SetNextWindowSize({ width * scale, 1500 * scale });
					ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 0, 0 });
					ImGui::Begin(windowId, nullptr, ImGuiWindowFlags_NoDecoration
						| ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar);
					ImGui::PopStyleVar();
					// 相同窗口中的语言/主题/操作分别使用稳定行 ID；另一个窗口验证状态隔离。
					ImGui::PushID(static_cast<int>(language) * 6 + static_cast<int>(dark) * 3 + kind);
					Sample sample;
					if (visible)
					{
						const ImVec2 origin = ImGui::GetCursorScreenPos();
						const float actualWidth = ImGui::GetContentRegionAvail().x / scale;
						const auto group = Design::ResolveButtonGroup({ Design::ButtonWidth("Restore defaults"),
							Design::ButtonWidth("Export configuration"), Design::ButtonWidth("More options") },
							(std::min)(requestedAction, Design::MeasureRow(actualWidth, FLT_MAX, 32).actionWidth));
						const float actionWidth = kind == 2 ? group.width : kind == 0
							? (std::min)(240.0F, requestedAction) : requestedAction;
						const float actionHeight = kind == 2 ? group.height : kind == 1 ? 64.0F : 32.0F;
						const int firstVertex = ImGui::GetWindowDrawList()->VtxBuffer.Size;
						int captionEnd = firstVertex;
						LayoutRect action, clip;
						std::vector<LayoutRect> controls;
						bool changed = false;
						const int previousCalls = calls;
						Design::SettingRow("responsive", title.c_str(), description.c_str(), "\ueb76", actionWidth, actionHeight,
							[&](const LayoutRect& bounds) {
								++calls; action = bounds;
								// Combo 的灰色箭头不是说明字形；在唯一 action 绘制前截取文本顶点。
								captionEnd = ImGui::GetWindowDrawList()->VtxBuffer.Size;
								const auto currentClip = ImGui::GetWindowDrawList()->_ClipRectStack.back();
								clip = { currentClip.x, currentClip.y, currentClip.z, currentClip.w };
								auto record = [&] {
									const auto a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
									controls.push_back({ a.x, a.y, b.x, b.y });
								};
								if (kind == 0)
								{
									bool active = false;
									changed = Design::SliderAction(bounds, value, 0.5F, 2, active); record();
									checks.Expect(!active, "responsive idle slider has no active edit");
								}
								else if (kind == 1)
								{
									const float top = bounds.top + (bounds.Height() - 32 * scale) * 0.5F;
									ImGui::SetCursorScreenPos({ bounds.left, top });
									changed |= Design::Button("Reset", { 72 * scale, 32 * scale }); record();
									ImGui::SetCursorScreenPos({ bounds.left + 80 * scale, top });
									ImGui::SetNextItemWidth(bounds.Width() - 80 * scale);
									const char* options[]{ "Medium (3s)", "Long (10s)" };
									changed |= Design::ComboBox("##choice", &selected, options, 2); record();
								}
								else
									for (size_t index = 0; index < group.items.size(); ++index)
									{
										const auto& item = group.items[index];
										ImGui::SetCursorScreenPos({ bounds.left + item.left * scale, bounds.top + item.top * scale });
										ImGui::PushID(static_cast<int>(index));
										changed |= Design::Button("Action", { item.Width() * scale, item.Height() * scale }); record();
										ImGui::PopID();
									}
								});
						checks.Expect(calls == previousCalls + 1 && !changed && Near(value, 1.25F) && selected == 0,
							"each animated frame submits exactly one idle action without changing its values");
						ImGui::PushID("responsive");
						const auto* storage = ImGui::GetStateStorage();
						sample.reveal = storage->GetFloat(ImGui::GetID("##description-value"));
						sample.target = storage->GetFloat(ImGui::GetID("##description-target"));
						ImGui::PopID();
						sample.measure = Design::MeasureRow(actualWidth, actionWidth, actionHeight);
						const auto& measure = sample.measure;
						const auto geometry = Design::ResolveMultilineRowLayout(measure,
							Design::TextHeight(title.c_str(), measure.textWidth * scale) / scale,
							Design::TextHeight(description.c_str(), Design::DescriptionWidth(measure, sample.reveal) * scale,
								ImFluentTextStyle_Caption) / scale,
							Design::TextHeight(description.c_str(), measure.textWidth * scale, ImFluentTextStyle_Caption) / scale,
							sample.reveal);
						sample.description = geometry.description; sample.height = geometry.height;
						const LayoutRect card{ 0, 0, actualWidth, geometry.height };
						checks.Expect(Contains(card, geometry.title) && Contains(card, geometry.description)
							&& Contains(card, geometry.action) && Contains(card, geometry.icon)
							&& Disjoint(geometry.title, geometry.action) && Disjoint(geometry.description, geometry.action)
							&& Disjoint(geometry.title, geometry.description) && Disjoint(geometry.icon, geometry.title)
							&& Disjoint(geometry.icon, geometry.description) && Disjoint(geometry.icon, geometry.action),
							"every live row frame contains disjoint title/description/icon/actions");
						auto physical = [&](const LayoutRect& rect) -> LayoutRect {
							return { origin.x + rect.left * scale, origin.y + rect.top * scale,
								origin.x + rect.right * scale, origin.y + rect.bottom * scale };
						};
						const auto descriptionBounds = physical(geometry.description);
						for (const auto& control : controls)
							checks.Expect(control.left >= action.left - 1 && control.top >= action.top - 1
								&& control.right <= action.right + 1 && control.bottom <= action.bottom + 1
								&& Disjoint(control, descriptionBounds) && Disjoint(control, physical(geometry.title))
								&& Disjoint(control, physical(geometry.icon)),
								"actual slider/button/combo/group rectangles fit their right-aligned action allocation");
						checks.Expect(Near(action.right, origin.x + (actualWidth - measure.padding) * scale, 1),
							"every natural action budget remains right aligned during reflow");
						const float followingTop = ImGui::GetCursorScreenPos().y;
						checks.Expect(Near(followingTop, origin.y + (geometry.height + Design::RowGap) * scale, 1),
							"downstream cursor follows the current complete wrapped-text height");
						LayoutRect ink{ FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX };
						const auto* list = ImGui::GetWindowDrawList();
						int captionVertices = 0;
						for (int vertex = firstVertex; vertex < captionEnd; ++vertex)
							if (list->VtxBuffer[vertex].col == Design::TextSecondary)
							{
								++captionVertices;
								const auto point = list->VtxBuffer[vertex].pos;
								ink.left = (std::min)(ink.left, point.x); ink.right = (std::max)(ink.right, point.x);
								ink.top = (std::min)(ink.top, point.y); ink.bottom = (std::max)(ink.bottom, point.y);
							}
						int visibleGlyphs = 0;
						ImFluent::PushFont(ImFluentTextStyle_Caption);
						for (const char* cursor = description.c_str(); *cursor;)
						{
							unsigned int codepoint;
							cursor += ImTextCharFromUtf8(&codepoint, cursor, nullptr);
							const auto* glyph = ImGui::GetFontBaked()->FindGlyph(static_cast<ImWchar>(codepoint));
							if (codepoint >= 32 && glyph && glyph->Visible) ++visibleGlyphs;
						}
						ImFluent::PopFont();
						const bool complete = captionVertices == visibleGlyphs * 4;
						const bool contained = ink.Width() > 0 && Contains(clip, ink)
							&& ink.left >= descriptionBounds.left - scale && ink.right <= descriptionBounds.right + scale
							&& ink.top >= descriptionBounds.top - scale && ink.bottom <= descriptionBounds.bottom + scale
							&& Disjoint(ink, action);
						checks.Expect(complete, "every non-space localized description glyph is emitted exactly once");
						checks.Expect(contained, "actual description vertices remain unclipped inside the live text envelope and avoid controls");
						if ((!complete || !contained) && !diagnosed)
						{
							diagnosed = true;
							std::cerr << "[MultilineInk] language=" << languages[language] << " scale=" << scale
								<< " dark=" << dark << " kind=" << kind << " width=" << actualWidth << " reveal=" << sample.reveal
								<< " vertices=" << captionVertices << "/" << visibleGlyphs * 4
								<< " ink=" << ink.left << ',' << ink.top << ',' << ink.right << ',' << ink.bottom << '\n';
						}
						// 下一张真实公共行也提交 item，覆盖连续卡片及末项 End 的 ImGui 占位合同。
						Design::SettingRow("following", "Following setting", nullptr, nullptr, 80, 32,
							[&](const LayoutRect& bounds) {
								checks.Expect(bounds.top >= followingTop
									&& followingTop >= origin.y + geometry.height * scale,
									"the next real card and its control start below every visible description glyph");
								checks.Expect(!Design::Button("Next", { bounds.Width(), bounds.Height() }), "following card has no idle action");
							});
						if (kind == 2)
							checks.Expect(Design::ButtonGroupRow("public-group", "Actions", nullptr, "\ueb76",
								{ { "restore", "Restore defaults" }, { "export", "Export configuration" },
								{ "more", "More options" } }) == -1, "the actual public wrapping-group row creates no idle event");
					}
					ImGui::PopID(); ImGui::End(); ImGui::Render();
					return sample;
				};
				const auto baseline = draw(900, 320, false, 1);
				const float narrowWidth = baseline.measure.actionWidth + 88 + 220;
				const float wideWidth = baseline.measure.actionWidth + 88 + 340;
				const auto first = draw(narrowWidth, 320, true, 1, true, 1.0F / 120, "##multiline-first");
				checks.Expect(Near(first.reveal, 1), "first appearance resolves directly to the current responsive mode");
				draw(wideWidth, 320, false, 1);
				bool intermediate = false;
				for (int step = 1; step <= 10; ++step)
				{
					const auto sample = draw(wideWidth - 12 * step, 320, true, 1);
					intermediate |= sample.reveal > 0 && sample.reveal < 1;
				}
				checks.Expect(intermediate, "progressive window widths produce visible intermediate layouts");
				draw(wideWidth, 320, false, 1);
				Sample expanding;
				for (int frame = 0; frame < 20; ++frame)
				{
					expanding = draw(narrowWidth, 320, true, 1);
					if (expanding.reveal >= 0.65F) break;
				}
				checks.Expect(expanding.reveal >= 0.65F && expanding.reveal < 1
					&& expanding.description.Width() > expanding.measure.textWidth,
					"reversal is exercised after full-width expansion has actually begun");
				const auto reverse = draw(wideWidth, 320, true, 1);
				checks.Expect(reverse.reveal < expanding.reveal && reverse.reveal > 0 && Near(reverse.target, 0),
					"late reversal shrinks from current visible progress without resetting");
				for (int frame = 0; frame < 24; ++frame) draw(narrowWidth, 320, true, 1);
				const auto below = draw(narrowWidth, 320, true, 1);
				checks.Expect(Near(below.reveal, 1) && Near(below.description.right, narrowWidth - 16, 1)
					&& below.description.top >= 16 + below.measure.actionHeight,
					"settled fallback places the complete description below header/action across the full inner width");
				for (float budget : { 282.0F, 294.0F, 280.0F, 288.0F })
					checks.Expect(Near(draw(baseline.measure.actionWidth + 88 + budget, 320, true, 1).target, 1),
						"small width jitter inside the return margin never redirects the layout");
				const auto immediate = draw(wideWidth, 320, false, 1);
				checks.Expect(Near(immediate.reveal, 0), "animation disabled settles the real layout immediately");
				const auto beforeHide = draw(narrowWidth, 320, true, 0.1F);
				draw(narrowWidth, 320, true, 0.1F, false);
				const auto resumed = draw(narrowWidth, 320, true, 0.1F, true, 0.25F);
				checks.Expect(Near(beforeHide.reveal, resumed.reveal), "absent-page clock is excluded on the first visible frame");
				const auto zeroDelta = draw(narrowWidth, 320, true, 0.1F, true, 0);
				checks.Expect(Near(resumed.reveal, zeroDelta.reveal), "session resume delta zero excludes hidden wall-clock time");
				const auto faster = draw(narrowWidth, 320, true, 5);
				checks.Expect(faster.reveal > zeroDelta.reveal, "changing the existing speed advances from the current rendered progress");
				const float fixedWidth = baseline.measure.actionWidth + 88 + 240;
				const auto smallAction = draw(fixedWidth, 160, false, 1);
				const auto largerAction = draw(fixedWidth, 320, true, 1);
				checks.Expect(Near(smallAction.reveal, 0) && largerAction.reveal > 0 && Near(largerAction.target, 1),
					"changing only the natural action budget redirects the complete description");
				const auto stacked = draw(300, 320, true, 1);
				checks.Expect(stacked.measure.stacked && Near(stacked.reveal, 0),
					"extreme narrowing safely stacks the actual controls below the full description in the current frame");
				checks.Expect(calls > 50 && Near(value, 1.25F) && selected == 0,
					"real continuous slider/combo/tall wrapping-group frames preserve business values");
			}
		}
		Design::ApplyPalette(false);
		Design::ConfigureRowAnimations(0, false, 1);
	}

	void CheckGlyphs(Checks& checks, ImFont* font, const char* face,
		Design::TypographyMetrics metrics, float scale)
	{
		ImGui::PushFont(font, metrics.size);
		const float size = ImGui::GetFontSize();
		auto* baked = ImGui::GetFontBaked();
		float top = FLT_MAX;
		float bottom = -FLT_MAX;
		bool available = true;
		for (const auto point : U"Agpqy（）【】中文设置繁體，。")
		{
			if (point == U'\0') continue;
			const auto* glyph = baked->FindGlyphNoFallback(static_cast<ImWchar>(point));
			available &= glyph && glyph->Visible && glyph->X1 > glyph->X0 && glyph->Y1 > glyph->Y0;
			if (!glyph) continue;
			top = (std::min)(top, glyph->Y0);
			bottom = (std::max)(bottom, glyph->Y1);
		}
		checks.Expect(available, "bundled SC/TC regular and bold provide real Chinese and descender glyphs");
		checks.Expect(Near(size, metrics.size * scale, 0.501F),
			"ImGui semantic size scales once with at most half-pixel native quantization");
		const float linePadding = (metrics.lineHeight * scale - size) * 0.5F;
		const bool fits = top + linePadding >= -0.5F
			&& bottom + linePadding <= metrics.lineHeight * scale + 0.5F;
		checks.Expect(fits, "calibrated visible glyphs fit caption, body and title line boxes");
		if (!available || !fits)
			std::cerr << "  face=" << face << " size=" << metrics.size
				<< " scale=" << scale << " bounds=[" << top << ',' << bottom
				<< "] padding=" << linePadding << " line=" << metrics.lineHeight * scale << '\n';
		// 特征字母须有真实字形；其重音越过名义行框并不等于被实际控件裁切。
		bool accentsAvailable = true;
		for (const auto point : U"ĐđĂăÂâÊêÔôƠơƯưẮằẶẤầẬẾềỆỐồỘỚờỢỨừỰỔỞĞğİıŞşĄąĆćĘęŁłŃńÓóŚśŹźŻżÎîȘșȚțҐґЄєІіЇї")
		{
			if (point == U'\0') continue;
			const auto* glyph = baked->FindGlyphNoFallback(static_cast<ImWchar>(point));
			accentsAvailable &= glyph && glyph->Visible && glyph->X1 > glyph->X0 && glyph->Y1 > glyph->Y0;
		}
		checks.Expect(accentsAvailable, "semantic caption, control, body and title sizes retain all added locale accent glyphs");
		const auto* fullWidth = baked->FindGlyphNoFallback(L'中');
		// stb保留连续advance；FreeType hinting会把advance取整到栅格像素，另含26.6字号请求精度。
		const bool hinted = ImGui::GetIO().Fonts->FontLoader == ImGuiFreeType::GetFontLoader();
		const float density = baked->RasterizerDensity * font->Sources[0]->RasterizerDensity;
		const float advanceTolerance = hinted ? (0.5F + 1.0F / 64.0F) / density : size * 0.025F;
		const float opticalAdvance = size * Design::TextOpticalScale;
		const bool matchingAdvance = fullWidth && Near(fullWidth->AdvanceX, opticalAdvance, advanceTolerance);
		if (!matchingAdvance) std::cerr << "[FontAdvance] face=" << face << " size=" << size << " scale=" << scale
			<< " expected=" << opticalAdvance << " actual=" << (fullWidth ? fullWidth->AdvanceX : -1)
			<< " tolerance=" << advanceTolerance << " density=" << density << '\n';
		checks.Expect(matchingAdvance,
			"full-width Chinese advance follows the optical em with only loader-specific raster rounding");
		const auto* capital = baked->FindGlyphNoFallback(L'A');
		const auto* descender = baked->FindGlyphNoFallback(L'g');
		checks.Expect(capital && descender && descender->Y1 > capital->Y1,
			"Latin descenders survive the shared baseline correction");
		ImGui::PopFont();
	}

	void CheckTextRendering(Checks& checks, ImFont* font, float scale)
	{
		constexpr const char* text =
			"Agpqy（）【】 中文设置繁體\n"
			"较短的置顶间隔会增加资源消耗。Long English descriptions wrap "
			"without shrinking the font or cutting descenders.";
		for (const auto style : { ImFluentTextStyle_Caption, ImFluentTextStyle_Body,
			ImFluentTextStyle_Title })
		{
			const float size = style == ImFluentTextStyle_Caption ? Design::CaptionText.size
				: style == ImFluentTextStyle_Title ? Design::TitleText.size : Design::BodyText.size;
			ImFluent::SetFluentTextStyleFont(style, font, size);
			const ImVec2 origin(400.0F * scale, 400.0F * scale);
			const float width = 260.0F * scale;
			const float height = Design::TextHeight(text, width, style);
			auto* list = ImGui::GetWindowDrawList();
			const int first = list->VtxBuffer.Size;
			Design::TextAt(text, origin, width, style);
			LayoutRect ink{ FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX };
			for (int index = first; index < list->VtxBuffer.Size; ++index)
			{
				const auto& position = list->VtxBuffer[index].pos;
				ink.left = (std::min)(ink.left, position.x);
				ink.top = (std::min)(ink.top, position.y);
				ink.right = (std::max)(ink.right, position.x);
				ink.bottom = (std::max)(ink.bottom, position.y);
			}
			checks.Expect(ink.Width() > 0.0F && ink.top >= origin.y - 0.5F
				&& ink.bottom <= origin.y + height + 0.5F,
				"production TextHeight contains the actual multi-line TextAt vertices");
			checks.Expect(ink.left >= origin.x - scale && ink.right <= origin.x + width + scale,
				"production wrapping preserves the measured horizontal text budget");
		}
	}

	void CheckSettingRows(Checks& checks, ImFont* regular, ImFont* icons, float scale)
	{
		Design::ApplyPalette();
		ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_Body, regular, Design::BodyText.size);
		ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_Caption, regular, Design::CaptionText.size);
		ImFluent::SetIconFont(icons);
		for (const float widthDip : { 252.0F, 320.0F, 624.0F })
		{
			for (int kind = 0; kind < 4; ++kind)
			{
				ImGui::PushID(static_cast<int>(widthDip) * 10 + kind);
				ImGui::SetCursorScreenPos(ImVec2(760.0F * scale, 16.0F * scale));
				ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0F, 0.0F));
				ImGui::BeginChild("##measured-row", ImVec2(widthDip * scale, 400.0F * scale),
					ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
				ImFluent::PushFont(ImFluentTextStyle_Body);
				const auto origin = ImGui::GetCursorScreenPos();
				const float actualWidth = ImGui::GetContentRegionAvail().x;
				LayoutRect allocation;
				LayoutRect control;
				int calls = 0;
				bool changed = false;
				bool enabled = true;
				bool active = false;
				float zoom = 1.25F;
				int selected = 0;
				const char* options[]{ "默认设置 Agpqy", "Traditional Chinese option" };
				Design::SettingRow("general.sample", "保持工具在最前端 Agpqy",
					"较短的置顶间隔会增加资源消耗。Long English settings descriptions remain readable.",
					"\uf480", kind == 0 ? 72.0F : kind == 1 ? 76.0F : 240.0F,
					32.0F, [&](const LayoutRect& bounds)
					{
						++calls;
						allocation = bounds;
						switch (kind)
						{
						case 0:
							changed = Design::Button("重置", ImVec2(bounds.Width(), bounds.Height()));
							break;
						case 1: changed = Design::ToggleAction(bounds, enabled); break;
						case 2: changed = Design::SliderAction(bounds, zoom, 1.0F, 2.0F, active); break;
						case 3: changed = Design::ComboBox("##choice", &selected, options, 2); break;
						}
						const auto minimum = ImGui::GetItemRectMin();
						const auto maximum = ImGui::GetItemRectMax();
						control = { minimum.x, minimum.y, maximum.x, maximum.y };
					});
				const float rowBottom = ImGui::GetCursorScreenPos().y - Design::RowGap * scale;
				const LayoutRect row{ origin.x, origin.y, origin.x + actualWidth, rowBottom };
				checks.Expect(calls == 1 && !changed && enabled && !active
					&& Near(zoom, 1.25F) && selected == 0,
					"production SettingRow measures once and invokes one idle action");
				const bool actionFits = Contains(row, allocation) && Contains(allocation, control)
					// ImGui 对宽度取整；只容许一个物理像素内的量化，不容许空列导致的左偏。
					&& Near(control.right, allocation.right, 1.0F);
				checks.Expect(actionFits,
					"real button, toggle, slider and combo stay within their right-anchored allocation");
				if (!actionFits)
					std::cerr << "  scale=" << scale << " width=" << widthDip << " kind=" << kind
						<< " allocation=[" << allocation.left << ',' << allocation.top << ','
						<< allocation.right << ',' << allocation.bottom << "] control=["
						<< control.left << ',' << control.top << ',' << control.right << ','
						<< control.bottom << "] row-bottom=" << row.bottom << '\n';
				ImFluent::PopFont();
				const auto* window = ImGui::GetCurrentWindow();
				if (window->DC.CursorPos.x > window->DC.CursorMaxPos.x
					|| window->DC.CursorPos.y > window->DC.CursorMaxPos.y)
					std::cerr << "[SettingRow scope] scale=" << scale << " width=" << widthDip
						<< " kind=" << kind << " cursor=" << window->DC.CursorPos.x << ','
						<< window->DC.CursorPos.y << " max=" << window->DC.CursorMaxPos.x
						<< ',' << window->DC.CursorMaxPos.y << '\n';
				ImGui::EndChild();
				ImGui::PopStyleVar();
				ImGui::PopID();
			}
		}
	}

	LayoutRect GlyphDrawBounds(ImDrawList* list, int first,
		const ImFontGlyph& glyph)
	{
		LayoutRect bounds{ FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX };
		for (int index = first; index < list->VtxBuffer.Size; ++index)
		{
			const auto& vertex = list->VtxBuffer[index];
			if (vertex.uv.x < glyph.U0 || vertex.uv.x > glyph.U1
				|| vertex.uv.y < glyph.V0 || vertex.uv.y > glyph.V1) continue;
			bounds.left = (std::min)(bounds.left, vertex.pos.x);
			bounds.top = (std::min)(bounds.top, vertex.pos.y);
			bounds.right = (std::max)(bounds.right, vertex.pos.x);
			bounds.bottom = (std::max)(bounds.bottom, vertex.pos.y);
		}
		return bounds;
	}

	void CheckVietnameseCaptionClipping(Checks& checks, ImFont* regular, ImFont* strong, ImFont* icons, float scale)
	{
		Design::BindTextFonts(regular, strong); ImFluent::SetIconFont(icons);
		auto& io = ImGui::GetIO(); const auto previousSize = io.DisplaySize;
		const bool previousDark = Design::IsDarkMode();
		const struct { std::string title, description; ImWchar point; } samples[]{
			{ IA(I18nKey.SettingsUI.PlugIn.SuperTop.Capability.SuperTop), IA(I18nKey.SettingsUI.PlugIn.SuperTop.Capability.SuperTopE1), 0x1ee8 },
			{ IA(I18nKey.SettingsUI.Version.Update.Channel.N), IA(I18nKey.SettingsUI.Version.Update.ChannelTip), 0x1ed4 },
			{ IA(I18nKey.SettingsUI.Regular.Appearance.TaskbarScaleBase.N), IA(I18nKey.SettingsUI.Regular.Appearance.TaskbarScaleBase.E), 0x1ede } };
		// 先空跑一轮烘焙本字号字形：前序用例使字图集将满时，首帧烘焙会重排字图集并改写字形 UV，
		// 本帧已提交的顶点仍是旧 UV，按 UV 匹配会误报未绘制。
		for (const bool warmup : { true, false }) for (const bool dark : { false, true }) for (const float width : { 360.0F, 620.0F })
		for (int kind = 0; kind < 3; ++kind)
		for (int attempt = 0; attempt < 2; ++attempt)
		{
			// 字体图集在本帧内换了纹理（扩容或重排）时，帧内已发出的顶点带的是旧 UV，与帧后查到的字图对不上。
			// 这是比对手段本身的限制，不是裁切问题：只在这种情况下重画一帧再比（见下方的重试条件）。
			const int atlasBefore = io.Fonts->TexData ? io.Fonts->TexData->UniqueID : -1;
			Design::ApplyPalette(dark); Design::ConfigureRowAnimations(0, false, 1);
			io.DisplaySize = { (width + 32) * scale, 900 * scale };
			io.AddMousePosEvent(-100, -100); io.AddMouseButtonEvent(0, false);
			ImGui::NewFrame(); ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(io.DisplaySize);
			ImGui::Begin("##vietnamese-caption-clipping", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
			ImFluent::PushFont(ImFluentTextStyle_Body);
			auto* list = ImGui::GetWindowDrawList(); const int first = list->VtxBuffer.Size;
			const auto origin = ImGui::GetCursorScreenPos(); const auto& sample = samples[kind];
			if (kind == 0)
			{
				bool value = false;
				Design::ToggleRow("##vi-toggle-caption", sample.title.c_str(), sample.description.c_str(), "\uf601", value);
			}
			else if (kind == 1)
				Design::Notice("##vi-notice-caption", sample.title.c_str(), sample.description.c_str(), ImFluentInfoSeverity_Informational);
			else
				Design::SettingRow("##vi-row-caption", sample.title.c_str(), sample.description.c_str(), "\ue05c", 0, 0, [](const LayoutRect&) {});
			const float bottom = ImGui::GetCursorScreenPos().y - Design::Pixels(Design::RowGap);
			ImFluent::PushFont(ImFluentTextStyle_Caption);
			auto* baked = ImGui::GetFontBaked(); const float glyphScale = ImGui::GetFontSize() / baked->Size;
			const auto* found = baked->FindGlyphNoFallback(sample.point); const ImFontGlyph glyph = found ? *found : ImFontGlyph{};
			checks.Expect(found && Near(ImGui::GetFontSize(), Design::CaptionText.size * scale, 0.501F),
				"actual Vietnamese row explanations keep the semantic Caption12 size");
			ImFluent::PopFont(); ImFluent::PopFont(); ImGui::End(); ImGui::Render(); CheckDrawData(checks);
			if (warmup) continue;
			bool emitted = false, complete = true;
			// 匹配实际完整字图四角，再用引用该字图的绘制命令clip检查GPU裁切。
			for (int index = first; index + 3 < list->VtxBuffer.Size; ++index)
			{
				const auto* quad = &list->VtxBuffer[index];
				if (!found || quad[0].col != Design::TextSecondary
					|| quad[0].uv.x != glyph.U0 || quad[0].uv.y != glyph.V0
					|| quad[1].uv.x != glyph.U1 || quad[1].uv.y != glyph.V0
					|| quad[2].uv.x != glyph.U1 || quad[2].uv.y != glyph.V1
					|| quad[3].uv.x != glyph.U0 || quad[3].uv.y != glyph.V1) continue;
				emitted = true;
				complete &= Near(quad[1].pos.x - quad[0].pos.x, (glyph.X1 - glyph.X0) * glyphScale, 0.1F)
					&& Near(quad[3].pos.y - quad[0].pos.y, (glyph.Y1 - glyph.Y0) * glyphScale, 0.1F)
					&& quad[0].pos.y >= origin.y && quad[2].pos.y <= bottom;
				bool referenced = false;
				for (const auto& command : list->CmdBuffer)
				{
					if (command.UserCallback) continue;
					bool usesQuad = false;
					for (unsigned int at = command.IdxOffset; at < command.IdxOffset + command.ElemCount; ++at)
					{
						const auto vertex = command.VtxOffset + list->IdxBuffer[at];
						usesQuad |= vertex >= static_cast<unsigned>(index) && vertex < static_cast<unsigned>(index + 4);
					}
					if (!usesQuad) continue;
					referenced = true;
					complete &= quad[0].pos.x >= command.ClipRect.x && quad[0].pos.y >= command.ClipRect.y
						&& quad[2].pos.x <= command.ClipRect.z && quad[2].pos.y <= command.ClipRect.w;
				}
				complete &= referenced;
			}
			const int atlasAfter = io.Fonts->TexData ? io.Fonts->TexData->UniqueID : -1;
			if (!emitted && attempt == 0 && atlasAfter != atlasBefore)
			{
				std::cerr << "[VietnameseCaption] atlas texture changed during the frame (" << atlasBefore << " -> " << atlasAfter
					<< "), repeating kind=" << kind << " scale=" << scale << " width=" << width << " dark=" << dark << '\n';
				continue;
			}
			checks.Expect(emitted && complete, "actual Vietnamese Caption accents retain full glyph quads inside their row and submitted clip");
			if (!emitted || !complete) std::cerr << "[VietnameseCaption] kind=" << kind << " scale=" << scale
				<< " width=" << width << " dark=" << dark << " codepoint=" << sample.point << " emitted=" << emitted << " complete=" << complete << '\n';
			break;
		}
		io.DisplaySize = previousSize; Design::ApplyPalette(previousDark);
	}

	LayoutRect VertexBounds(ImDrawList* list, int first, ImU32 color = 0, bool filterColor = false)
	{
		LayoutRect bounds{ FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX };
		for (int index = first; index < list->VtxBuffer.Size; ++index)
		{
			const auto& vertex = list->VtxBuffer[index];
			if (filterColor && vertex.col != color) continue;
			bounds.left = (std::min)(bounds.left, vertex.pos.x);
			bounds.top = (std::min)(bounds.top, vertex.pos.y);
			bounds.right = (std::max)(bounds.right, vertex.pos.x);
			bounds.bottom = (std::max)(bounds.bottom, vertex.pos.y);
		}
		return bounds;
	}

	void CheckControlTypography(Checks& checks, ImFont* regular, float scale)
	{
		Design::ApplyPalette();
		ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_Body, regular, Design::BodyText.size);
		ImFluent::PushFont(ImFluentTextStyle_Body);
		const auto* surroundingFont = ImGui::GetFont();
		const float surroundingSize = ImGui::GetFontSize();
		constexpr const char* label = "Agpqy 创建桌面快捷方式";
		const float bodyWidth = Design::TextWidth(label);
		const float controlWidth = Design::ControlTextWidth(label);
		const float naturalWidth = Design::ButtonWidth(label) * scale;
		ImGui::PushFont(regular, Design::ControlText.size);
		const auto* glyph = ImGui::GetFontBaked()->FindGlyphNoFallback(L'A');
		const ImFontGlyph shape = glyph ? *glyph : ImFontGlyph{};
		ImGui::PopFont();
		for (int variant = 0; variant < 3; ++variant)
		{
			ImGui::PushID(variant);
			ImGui::SetCursorScreenPos(ImVec2(32.0F * scale, (350.0F + variant * 48.0F) * scale));
			const ImVec2 requested = variant == 2 ? ImVec2(240.0F * scale, 40.0F * scale) : ImVec2(0, 0);
			auto* list = ImGui::GetWindowDrawList();
			const int first = list->VtxBuffer.Size;
			const bool clicked = variant == 1
				? Design::AccentButton(label, requested) : Design::Button(label, requested);
			const auto size = ImGui::GetItemRectSize();
			const auto ink = GlyphDrawBounds(list, first, shape);
			checks.Expect(!clicked && glyph && ink.Width() > 0.0F
				&& controlWidth < bodyWidth && size.x >= controlWidth,
				"production buttons render the independent control face below body text size");
			const float expectedWidth = variant == 2 ? requested.x : naturalWidth;
			const float expectedHeight = variant == 2 ? requested.y : 32.0F * scale;
			checks.Expect(Near(size.x, expectedWidth, 1.0F) && Near(size.y, expectedHeight, 1.0F),
				"button natural measurement matches drawing while explicit size remains intact");
			if (!Near(size.x, expectedWidth, 1.0F))
				std::cerr << "  scale=" << scale << " variant=" << variant << " expected=" << expectedWidth
					<< " actual=" << size.x << " text=" << controlWidth << '\n';
			checks.Expect(ImGui::GetFont() == surroundingFont
				&& Near(ImGui::GetFontSize(), surroundingSize),
				"control typography restores the surrounding semantic font");
			ImGui::PopID();
		}
		ImFluent::PopFont();
	}

	void CheckButtonGroupGeometry(Checks& checks)
	{
		const std::vector<float> widths{
			Design::ButtonWidth("Reset"), Design::ButtonWidth("取消"), Design::ButtonWidth("Options")
		};
		const auto wide = Design::ResolveButtonGroup(widths, 320.0F);
		const auto narrow = Design::ResolveButtonGroup(widths, 180.0F);
		checks.Expect(narrow.height > wide.height && narrow.items.size() == widths.size(),
			"natural button widths wrap into additional rows when the budget narrows");
		for (const auto* geometry : { &wide, &narrow })
		{
			const LayoutRect bounds{ 0.0F, 0.0F, geometry->width, geometry->height };
			bool contained = true;
			bool separate = true;
			bool aligned = true;
			for (std::size_t index = 0; index < geometry->items.size(); ++index)
			{
				const auto& item = geometry->items[index];
				contained &= Contains(bounds, item);
				for (std::size_t next = index + 1; next < geometry->items.size(); ++next)
					separate &= Disjoint(item, geometry->items[next]);
				if (index + 1 == geometry->items.size()
					|| !Near(item.top, geometry->items[index + 1].top))
					aligned &= Near(item.right, geometry->width);
			}
			checks.Expect(contained && separate && aligned,
				"wrapped button geometry stays disjoint and aligns each line by its last button");
		}
		const auto longButton = Design::ResolveButtonGroup(
			{ Design::ButtonWidth("Restore every user preference to the original configuration") }, 180.0F);
		checks.Expect(longButton.items.size() == 1 && longButton.width <= 180.0F
			&& longButton.items.front().Width() > 0.0F,
			"a single overlong localized button remains inside the available action width");
	}

	void CheckVersionOverview(Checks& checks, ImFont* regular, ImFont* strong, ImFont* icons, float scale)
	{
		using namespace Design;
		BindTextFonts(regular, strong);
		ImFluent::SetIconFont(icons);
		auto& io = ImGui::GetIO();
		const auto previousSize = io.DisplaySize;
		const bool previousDark = IsDarkMode();
		const bool trickle = io.ConfigInputTrickleEventQueue;
		io.ConfigInputTrickleEventQueue = false;
		VersionContent fixture{ "3.0.0-dev.14163", "3.0.0-20261109a", "Canary", "x64 / ARM64",
			"2026-11-09 18:26:43", true, true, VersionStatus::Available };
		for (bool dark : { false, true }) for (float width : { 290.0F, 780.0F })
		{
			ApplyPalette(dark);
			ConfigureRowAnimations(0, false, 1);
			float height = 0, progressHeight = 0;
			ImVec2 link{};
			auto frame = [&](ImVec2 mouse, bool down, unsigned downloaded, unsigned total)
			{
				io.DisplaySize = { 920 * scale, 920 * scale };
				io.AddMousePosEvent(mouse.x, mouse.y);
				io.AddMouseButtonEvent(0, down);
				ImGui::NewFrame();
				ImGui::SetNextWindowPos({ 0, 0 });
				ImGui::SetNextWindowSize({ width * scale, 900 * scale });
				ImGui::Begin("##version-overview-test", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
				const auto origin = ImGui::GetCursorScreenPos();
				RowLocator locator{ fixture.automated ? "##version-build-details" : "##version-download" };
				SetRowLocator(&locator);
				const auto action = RenderVersionOverview(fixture);
				SetRowLocator(nullptr);
				checks.Expect(locator.found, "search locates the last available version link");
				const float next = ImGui::GetCursorScreenPos().y;
				height = next - origin.y;
				const auto item = ImGui::GetItemRectMin();
				link = { item.x + 3 * scale, item.y + 5 * scale };
				checks.Expect(ImGui::GetItemRectMax().y < next, "version links stay inside the overview");
				locator = { "##update-actions" };
				SetRowLocator(&locator);
				RenderVersionDownload("Downloading", "Check", downloaded, total);
				SetRowLocator(nullptr);
				checks.Expect(locator.found, "download progress keeps the update search target");
				progressHeight = ImGui::GetCursorScreenPos().y - next;
				ImGui::End();
				ImGui::Render();
				CheckDrawData(checks);
				return action;
			};
			const ImVec2 outside(-100, -100);
			fixture.automated = true;
			fixture.status = VersionStatus::Available;
			frame(outside, false, 0, 0);
			const float unknown = progressHeight;
			checks.Expect(frame(outside, false, 468, 1000) == VersionAction::None && progressHeight > unknown,
				"valid progress adds a measured inline bar and does not activate a link");
			const float known = progressHeight;
			frame(outside, false, 0, 100);
			checks.Expect(progressHeight == known, "zero percent is a known progress value");
			frame(outside, false, 101, 100);
			checks.Expect(progressHeight == unknown, "invalid byte counts remove the progress area");
			frame(outside, false, 100, 100);
			checks.Expect(progressHeight == known, "completed download occupies the same progress area");
			const float shortHeight = height;
			frame(link, true, 0, 0);
			checks.Expect(frame(link, false, 0, 0) == VersionAction::BuildDetails, "build details dispatch without opening a window");
			fixture.automated = false;
			fixture.status = VersionStatus::Unknown;
			frame(outside, false, 0, 0);
			frame(link, true, 0, 0);
			checks.Expect(frame(link, false, 0, 0) == VersionAction::Download, "manual build omits the details link");
			const auto saved = fixture.version;
			fixture.version += std::string(240, 'W');
			fixture.status = VersionStatus::Ahead;
			frame(outside, false, 0, 0);
			checks.Expect(height > shortHeight, "long version text reflows in the current frame");
			fixture.version = saved;
			fixture.status = VersionStatus::Latest;
			frame(outside, false, 0, 0);
		}
		io.ConfigInputTrickleEventQueue = trickle;
		io.DisplaySize = previousSize;
		ApplyPalette(previousDark);
	}

	void CheckCicdAndSponsorContent(Checks& checks, ImFont* regular, ImFont* strong, ImFont* icons, float scale)
	{
		Design::BindTextFonts(regular, strong); ImFluent::SetIconFont(icons);
		auto& io = ImGui::GetIO(); const auto oldDisplay = io.DisplaySize;
		const bool oldTrickle = io.ConfigInputTrickleEventQueue, oldDark = Design::IsDarkMode();
		const float oldAlpha = ImGui::GetStyle().Alpha;
		io.ConfigInputTrickleEventQueue = false; ImGui::GetStyle().Alpha = 1;
		// 元数据只存在于此无窗口夹具的局部对象中，生产 settingCICD 保持真实值。
		Design::CicdContent fixture{ "https://example.invalid/actions/runs/20261024",
			"https://example.invalid/repository", "test/long-metadata-layout", "fixture author",
			"2026-10-24T00:00:00Z", "Windows", "Windows 11 ARM64", "windows-arm64", "20261024.1",
			"MSBuild fixture\n" + std::string(240, 'W') + "\n~FINAL_TOOLCHAIN_LINE~" };
		for (bool dark : { false, true }) for (float widthDip : { 260.0F, 620.0F })
		{
			Design::ApplyPalette(dark); Design::ConfigureRowAnimations(0, false, 1);
			ImGuiWindow* host = nullptr; ImGuiWindow* card = nullptr;
			ImVec2 origin{}; float cardHeight = 0; LayoutRect tailInk{}; bool tailAvailable = false;
			auto frame = [&](float scroll, ImVec2 mouse, bool down) {
				io.DisplaySize = { 900 * scale, 700 * scale };
				io.AddMousePosEvent(mouse.x, mouse.y); io.AddMouseButtonEvent(0, down);
				ImGui::NewFrame(); ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(io.DisplaySize);
				ImGui::Begin("##cicd-layout-fixture", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
				ImGui::SetNextWindowScroll({ 0, scroll });
				Design::BeginScrollChild("##cicd-fixture-scroll", { widthDip * scale, 340 * scale }, ImGuiChildFlags_AlwaysUseWindowPadding);
				host = ImGui::GetCurrentWindow(); origin = ImGui::GetCursorScreenPos();
				const auto action = Design::RenderCicdDetails(fixture);
				cardHeight = ImGui::GetItemRectSize().y; card = nullptr;
				for (auto* candidate : GImGui->Windows)
					if (candidate->ParentWindow == host && candidate->ChildId == host->GetID("##cicd-details")) card = candidate;
				tailInk = {}; tailAvailable = false;
				if (card)
				{
					ImFluent::PushFont(ImFluentTextStyle_Body);
					const auto* tail = ImGui::GetFont()->GetFontBaked(ImGui::GetFontSize())->FindGlyphNoFallback('~');
					if (tail) { tailInk = GlyphDrawBounds(card->DrawList, 0, *tail); tailAvailable = true; }
					ImFluent::PopFont();
				}
				ImGui::EndChild();
				ImGui::End(); ImGui::Render(); CheckDrawData(checks);
				return action;
			};
			const ImVec2 outside(-100, -100);
			for (int pass = 0; pass < 3; ++pass)
				checks.Expect(frame(0, outside, false) == Design::CicdAction::None, "CI/CD metadata layout never launches or dispatches an idle action");
			checks.Expect(card && card->ContentSize.y > 0 && card->ScrollMax.y <= 1.0F
				&& cardHeight > 300 * scale && host->ScrollMax.y > 0,
				"long CI/CD metadata gets its full card height and uses the outer page scrollbar");
			const float longHeight = cardHeight;
			for (int pass = 0; pass < 3; ++pass) frame(host->ScrollMax.y, outside, false);
			checks.Expect(card && tailAvailable && tailInk.Width() > 0
				&& tailInk.top >= card->ClipRect.Min.y - 1 && tailInk.bottom <= card->ClipRect.Max.y + 1,
				"the actual final CI/CD toolchain line can be reached and rendered by scrolling the outer page");
			for (int pass = 0; pass < 2; ++pass) frame(0, outside, false);
			const ImVec2 link(origin.x + 24 * scale, origin.y + 24 * scale);
			frame(0, link, true);
			checks.Expect(frame(0, link, false) == Design::CicdAction::Run,
				"actual CI/CD link returns its action without opening a browser inside the renderer");
			frame(0, outside, false);
			const auto longVersion = fixture.msBuildVersion; fixture.msBuildVersion = "MSBuild fixture";
			for (int pass = 0; pass < 3; ++pass) frame(0, outside, false);
			checks.Expect(card && cardHeight < longHeight && card->ScrollMax.y <= 1.0F,
				"CI/CD card remeasures when temporary long metadata is removed");
			fixture.msBuildVersion = longVersion;

			io.DisplaySize = { 900 * scale, 700 * scale };
			io.AddMousePosEvent(-100, -100); io.AddMouseButtonEvent(0, false);
			ImGui::NewFrame(); ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(io.DisplaySize);
			ImGui::Begin("##sponsor-thanks-fixture", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
			auto* draw = ImGui::GetWindowDrawList(); const auto textOrigin = ImGui::GetCursorScreenPos();
			const int first = draw->VtxBuffer.Size;
			Design::RenderSponsorThanks(IA(I18nKey.SettingsUI.Sponsor.Thanks).c_str(), widthDip * scale);
			const auto box = LayoutRect{ ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y,
				ImGui::GetItemRectMax().x, ImGui::GetItemRectMax().y };
			const auto ink = VertexBounds(draw, first, Design::TextPrimary, true);
			if (!(ink.Width() > 0 && Contains(box, ink) && Near(box.Width(), widthDip * scale, 1)))
				std::cerr << "[SponsorBounds] " << IA(I18nKey.Language) << " width=" << widthDip << " scale=" << scale
					<< " box=" << box.left << "," << box.top << "," << box.right << "," << box.bottom
					<< " ink=" << ink.left << "," << ink.top << "," << ink.right << "," << ink.bottom << '\n';
			checks.Expect(ink.Width() > 0 && Contains(box, ink) && Near(box.Width(), widthDip * scale, 1),
				"sponsor thanks uses primary body text and reserves all wrapped ink below its image card");
			std::array<LayoutRect, 16> lines; std::array<bool, 16> used{};
			for (auto& line : lines) line = { FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX };
			for (int index = first; index + 3 < draw->VtxBuffer.Size; index += 4)
			{
				const auto& a = draw->VtxBuffer[index]; const auto& c = draw->VtxBuffer[index + 2];
				if (a.col != Design::TextPrimary) continue;
				const int line = static_cast<int>(((a.pos.y + c.pos.y) * .5F - textOrigin.y) / (Design::BodyText.lineHeight * scale));
				if (line < 0 || line >= static_cast<int>(lines.size())) continue;
				used[line] = true; auto& bounds = lines[line];
				bounds.left = (std::min)(bounds.left, a.pos.x); bounds.right = (std::max)(bounds.right, c.pos.x);
			}
			int lineCount = 0;
			for (size_t line = 0; line < lines.size(); ++line) if (used[line])
			{
				if (!Near((lines[line].left + lines[line].right) * .5F, textOrigin.x + widthDip * scale * .5F, 2.5F * scale))
					std::cerr << "[SponsorLine] " << IA(I18nKey.Language) << " width=" << widthDip << " scale=" << scale
						<< " line=" << line << " ink=" << lines[line].left << "," << lines[line].right
						<< " center=" << textOrigin.x + widthDip * scale * .5F << '\n';
				++lineCount; checks.Expect(Near((lines[line].left + lines[line].right) * .5F,
					textOrigin.x + widthDip * scale * .5F, 2.5F * scale), "each actual sponsor thanks line is horizontally centered");
			}
			checks.Expect(lineCount > 0 && (widthDip > 300 || lineCount > 1), "sponsor body copy wraps in a narrow content column");
			ImGui::End(); ImGui::Render(); CheckDrawData(checks);
		}
		fixture = {};
		io.DisplaySize = oldDisplay; io.ConfigInputTrickleEventQueue = oldTrickle;
		ImGui::GetStyle().Alpha = oldAlpha; Design::ApplyPalette(oldDark);
	}


	void CheckHomeFeedbackContent(Checks& checks, ImFont* regular, ImFont* strong, ImFont* icons, float scale)
	{
		using Design::HomeAction;
		using Design::FeedbackAction;
		ClipboardProbe clipboard;
		Design::BindTextFonts(regular, strong); ImFluent::SetIconFont(icons);
		auto& io = ImGui::GetIO(); const auto oldDisplay = io.DisplaySize;
		const auto oldFlags = io.ConfigFlags; const bool oldTrickle = io.ConfigInputTrickleEventQueue;
		const bool oldDark = Design::IsDarkMode();
		io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard; io.ConfigInputTrickleEventQueue = false;
		const ImVec2 outside(-100, -100); const ImTextureID qr = static_cast<ImTextureID>(0xFEE1);
		const ImTextureID github = static_cast<ImTextureID>(0xFEE2);
		for (bool dark : { false, true }) for (float width : { 360.0F, 900.0F })
		{
			Design::ApplyPalette(dark); Design::NavigationState navigation; bool feedbackPage = false;
			ImGuiWindow* page = nullptr; ImGuiWindow* common = nullptr; ImGuiWindow* author = nullptr;
			LayoutRect qrInk{}, qrSurface{}; bool qrVisible = false, githubVisible = false, imageTintsValid = true;
			auto expect = [&](bool condition, const char* name, std::source_location where = std::source_location::current()) {
				if (!condition) std::cerr << "[HomeFeedback] scale=" << scale << " width=" << width << " dark=" << dark << '\n';
				checks.Expect(condition, name, where);
			};
			Design::RowLocator searchLocator;
			auto frame = [&](ImVec2 mouse, bool down) {
				io.DisplaySize = { (width + 32) * scale, 2600 * scale }; io.DeltaTime = 1.0F / 60;
				io.AddMousePosEvent(mouse.x, mouse.y); io.AddMouseButtonEvent(0, down);
				ImGui::NewFrame(); Design::BeginDragScrolling(navigation); Design::ConfigureRowAnimations(0, false, 1);
				ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(io.DisplaySize);
				ImGui::Begin("##home-feedback-fixture", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
				page = ImGui::GetCurrentWindow();
				std::pair<HomeAction, FeedbackAction> action{ HomeAction::None, FeedbackAction::None };
				if (searchLocator.id) Design::SetRowLocator(&searchLocator);
				if (feedbackPage) action.second = Design::RenderFeedback(qr, 1.25F, github);
				else action.first = Design::RenderHome({ 0, 1, "REMOVED_VERSION_LINK", 0, qr, 1.25F });
				Design::SetRowLocator(nullptr);
				common = author = nullptr;
				for (auto* candidate : GImGui->Windows) if (candidate->Active)
				{
					if (candidate->ParentWindow == page && candidate->ChildId == page->GetID("##home-common")) common = candidate;
					if (std::strstr(candidate->Name, "##author_")) author = candidate;
				}
				ImGui::End(); Design::ApplyDragScrolling(navigation); ImGui::Render(); CheckDrawData(checks);
				qrVisible = githubVisible = false; imageTintsValid = true; qrInk = { FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX };
				// CPU 夹具只识别直传二维码 ID，不查询尚未上传的动态字库纹理。
				const ImDrawList* qrDraw = nullptr; int qrFirstVertex = -1;
				for (const auto* list : ImGui::GetDrawData()->CmdLists) for (const auto& command : list->CmdBuffer)
					if (!command.TexRef._TexData && (command.TexRef._TexID == qr || command.TexRef._TexID == github) && command.ElemCount)
					{
						const bool isQr = command.TexRef._TexID == qr;
						qrVisible |= isQr; githubVisible |= !isQr;
						for (unsigned index = 0; index < command.ElemCount; ++index)
						{
							const auto& vertex = list->VtxBuffer[command.VtxOffset + list->IdxBuffer[command.IdxOffset + index]];
							imageTintsValid &= vertex.col == Design::TextPrimary;
							if (!isQr) continue;
							qrDraw = list; const int vertexIndex = static_cast<int>(command.VtxOffset + list->IdxBuffer[command.IdxOffset + index]);
							if (qrFirstVertex < 0 || vertexIndex < qrFirstVertex) qrFirstVertex = vertexIndex;
							const auto& pos = vertex.pos;
							qrInk.left = (std::min)(qrInk.left, pos.x); qrInk.right = (std::max)(qrInk.right, pos.x);
							qrInk.top = (std::min)(qrInk.top, pos.y); qrInk.bottom = (std::max)(qrInk.bottom, pos.y);
						}
					}
				qrSurface = { FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX };
				if (qrDraw && qrFirstVertex >= 0)
				{
					// 按真实提交顺序取图片之前最近的描边primitive，不能按宽Y范围混入相邻卡片的边。
					int last = qrFirstVertex - 1;
					while (last >= 0 && qrDraw->VtxBuffer[last].col != Design::Stroke) --last;
					int first = last;
					while (first >= 0 && (qrDraw->VtxBuffer[first].col == Design::Stroke
						|| qrDraw->VtxBuffer[first].col == (Design::Stroke & ~IM_COL32_A_MASK))) --first;
					for (int index = first + 1; index <= last; ++index)
					{
						const auto& vertex = qrDraw->VtxBuffer[index]; if (vertex.col != Design::Stroke) continue;
						qrSurface.left = (std::min)(qrSurface.left, vertex.pos.x); qrSurface.right = (std::max)(qrSurface.right, vertex.pos.x);
						qrSurface.top = (std::min)(qrSurface.top, vertex.pos.y); qrSurface.bottom = (std::max)(qrSurface.bottom, vertex.pos.y);
					}
				}
				return action;
			};
			// 从搜索选中链接只定位，不能打开网页、发邮件或触发复制。
			if (!dark && width == 360.0F && scale == 1.0F)
			{
				for (const char* id : { "##home-star", "##home-repositories", "##home-license", "##home-terms",
					"##home-website", "##home-bilibili", "##feedback-issues", "##feedback-questionnaire",
					"##feedback-qr", "##feedback-community", "##feedback-contact", "##feedback-author-qq" })
				{
					feedbackPage = std::string_view(id).starts_with("##feedback");
					searchLocator = { id };
					const auto actions = frame(outside, false);
					expect(searchLocator.found && actions.first == HomeAction::None && actions.second == FeedbackAction::None, id);
				}
				feedbackPage = false;
				searchLocator = {};
			}
			// 用真实导航登记获得 item 矩形，再点击；不复制主页各区块的高度/坐标公式。
			auto focusRect = [&](ImGuiWindow* window, ImGuiID id) {
				if (!window) { expect(false, "actual Home content child exists"); return ImRect{}; }
				ImGui::FocusWindow(window);
				ImGui::SetNavID(id, ImGuiNavLayer_Main, window->NavRootFocusScopeId, ImRect{});
				GImGui->NavCursorVisible = true; frame(outside, false);
				expect(GImGui->NavId == id && GImGui->NavIdIsAlive, "requested real Home/feedback control registers keyboard navigation");
				// 当前 ImGui 的导航矩形相对 CursorStartPos，含 padding/scroll，不能只加窗口 Pos。
				return ImGui::WindowRectRelToAbs(window, window->NavRectRel[ImGuiNavLayer_Main]);
			};
			auto click = [&](const ImRect& rect) {
				const ImVec2 point((rect.Min.x + rect.Max.x) * .5F, (rect.Min.y + rect.Max.y) * .5F);
				frame(point, false); frame(point, true); auto action = frame(point, false); frame(outside, false); return action;
			};
			for (int pass = 0; pass < 3; ++pass) expect(frame(outside, false).first == HomeAction::None, "idle Home never dispatches navigation");
			std::array<ImRect, 2> features;
			for (int index = 0; index < 2; ++index)
			{
				features[index] = focusRect(page, ImHashStr("##feature", 0, page->GetID(index)));
				expect(click(features[index]).first == (index == 0 ? HomeAction::Appearance : HomeAction::Draw),
					"actual recommended cards navigate to appearance first and drawing second");
			}
			expect(features[0].Max.x <= features[1].Min.x || features[0].Max.y <= features[1].Min.y,
				"recommended cards preserve left-to-right or stacked reading order without overlap");
			const std::array entries{ std::pair{ "home-general", HomeAction::General },
				std::pair{ "home-shortcuts", HomeAction::Shortcuts }, std::pair{ "home-plugins", HomeAction::Plugins },
				std::pair{ "home-feedback", HomeAction::Feedback } };
			float previousBottom = -FLT_MAX;
			for (const auto& entry : entries)
			{
				if (!common) { expect(false, "common settings child is present"); break; }
				const auto rect = focusRect(common, ImHashStr("##entry", 0, common->GetID(entry.first)));
				expect(rect.Min.y >= previousBottom, "all four common settings cards appear in their requested order"); previousBottom = rect.Max.y;
				expect(click(rect).first == entry.second, "actual common setting card returns its distinct destination");
			}
			if (author)
			{
				const auto id = ImHashStr("###link", 0, author->GetID(static_cast<int>(HomeAction::Community)));
				expect(click(focusRect(author, id)).first == HomeAction::Community,
					"localized QQ number or Discussions title remains a real community hyperlink");
				for (const auto& copy : { std::pair{ "##home-author-qq-copy", "2685549821" },
					std::pair{ "##home-author-email-copy", "alan-crl@foxmail.com" } })
				{
					const auto count = clipboard.values.size();
					const auto copyId = ImHashStr("###copy-link", 0, author->GetID(copy.first));
					expect(click(focusRect(author, copyId)).first == HomeAction::None && clipboard.values.size() == count + 1
						&& clipboard.values.back() == copy.second, "Home author contact copies exactly once without navigating or mailing");
				}
				const auto legacyContact = ImHashStr("###link", 0, author->GetID(static_cast<int>(HomeAction::Contact)));
				ImGui::FocusWindow(author); ImGui::SetNavID(legacyContact, ImGuiNavLayer_Main, author->NavRootFocusScopeId, ImRect{}); frame(outside, false);
				expect(GImGui->NavId != legacyContact || !GImGui->NavIdIsAlive, "Home author card no longer registers its old contact action");
				const auto support = ImHashStr("###link", 0, author->GetID(static_cast<int>(HomeAction::Support)));
				expect(click(focusRect(author, support)).first == HomeAction::Support, "renamed coffee link keeps the original sponsor destination");
			}
			else expect(false, "localized author card is present");
			const auto termsId = ImHashStr("###link", 0, page->GetID(static_cast<int>(HomeAction::TermsOfUse)));
			expect(click(focusRect(page, termsId)).first == HomeAction::TermsOfUse, "localized Terms of Use footer remains a real separate navigation action");
			ImGui::FocusWindow(page); const auto versionId = ImHashStr("###link", 0, page->GetID(static_cast<int>(HomeAction::Version)));
			ImGui::SetNavID(versionId, ImGuiNavLayer_Main, page->NavRootFocusScopeId, ImRect{}); frame(outside, false);
			expect(GImGui->NavId != versionId || !GImGui->NavIdIsAlive, "Home footer no longer registers the version hyperlink");
			feedbackPage = true; ImGui::FocusWindow(page);
			for (int pass = 0; pass < 3; ++pass) expect(frame(outside, false).second == FeedbackAction::None, "idle feedback page never opens an external channel");
			ImRect questionnaire;
			for (const auto& target : { std::pair{ "##feedback-issues", FeedbackAction::Issues },
				std::pair{ "##feedback-questionnaire", FeedbackAction::Questionnaire },
				std::pair{ "##feedback-community", FeedbackAction::Community }, std::pair{ "##feedback-contact", FeedbackAction::Contact } })
			{
				const auto rect = focusRect(page, ImHashStr("##navigate", 0, page->GetID(target.first)));
				if (target.second == FeedbackAction::Questionnaire) questionnaire = rect;
				expect(click(rect).second == target.second, "real feedback channel card returns the correct report, questionnaire, community or contact action");
			}
			const auto beforeQqCopy = clipboard.values.size();
			const auto qqScope = ImHashStr("##feedback-author-qq-copy", 0, page->GetID("##feedback-author-qq"));
			expect(click(focusRect(page, ImHashStr("###copy-link", 0, qqScope))).second == FeedbackAction::None
				&& clipboard.values.size() == beforeQqCopy + 1 && clipboard.values.back() == "2685549821",
				"feedback QQ copies through the same platform helper while email retains its distinct mail action");
			frame(outside, false);
			expect(githubVisible && imageTintsValid, "actual GitHub PNG and QR use the current light or dark text foreground");
			expect(qrSurface.Width() > 0 && Near(qrInk.top - qrSurface.top, qrSurface.bottom - qrInk.bottom, 1.5F)
				&& Near(qrInk.top - qrSurface.top, qrSurface.right - qrInk.right, 1.5F),
				"compact right-hand QR has equal actual top, bottom and right padding");
			expect(qrVisible && qrInk.Width() > 0 && Near(qrInk.Height() / qrInk.Width(), 1.25F, .01F)
				&& qrInk.top > questionnaire.Max.y && qrInk.Width() <= 96 * scale + 1
				&& qrInk.left >= page->WorkRect.Min.x - 1 && qrInk.right <= page->WorkRect.Max.x + 1,
				"QR is always rendered below both channels without hovering, fits the page and preserves its image aspect");
		}
		io.DisplaySize = oldDisplay; io.ConfigFlags = oldFlags; io.ConfigInputTrickleEventQueue = oldTrickle;
		Design::ApplyPalette(oldDark);
	}

	void CheckCompositeContainers(Checks& checks, float scale, bool verify)
	{
		constexpr const char* description =
			"Agpqy（）【】 详细说明保留完整内容。\n"
			"Long descriptions and warnings remain readable when the window is narrow. "
			"Changing the interval can increase resource consumption; review this explanation before changing it.";
		std::array<float, 2> groupHeights{};
		ImFluent::PushFont(ImFluentTextStyle_Body);
		for (int widthIndex = 0; widthIndex < 2; ++widthIndex)
		{
			const float widthDip = widthIndex == 0 ? 252.0F : 624.0F;
			for (int kind = 0; kind < 8; ++kind)
			{
				ImGui::PushID(10000 + widthIndex * 100 + kind);
				ImGui::SetCursorScreenPos(ImVec2(32.0F * scale, 20.0F * scale));
				ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0F, 0.0F));
				ImGui::BeginChild("##composite", ImVec2(widthDip * scale, 850.0F * scale),
					ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
				auto* host = ImGui::GetCurrentWindow();
				const auto origin = ImGui::GetCursorScreenPos();
				const float available = ImGui::GetContentRegionAvail().x;
				const float fontSize = ImGui::GetFontSize();
				int contentCalls = 0;
				const auto containerBase = ImGui::GetStyle(); const int containerVars = GImGui->StyleVarStack.Size, containerColors = GImGui->ColorStack.Size;
				auto checkContainer = [&](bool card) {
					const auto& fluent = ImFluent::GetStyle(); const auto& current = ImGui::GetStyle();
					// ImGui 的无边框 child 默认忽略 padding，必须检查实际窗口而不仅是 style 栈。
					if (verify && card) checks.Expect(
						Near(ImGui::GetCurrentWindow()->WindowPadding.x, ImFluent::FluentDpx(fluent.CardPadding))
						&& Near(ImGui::GetCurrentWindow()->WindowPadding.y, ImFluent::FluentDpx(fluent.CardPadding)),
						"borderless vendor Card retains actual child window padding for content geometry");
					if (verify) checks.Expect(Near(current.WindowPadding.x, ImFluent::FluentDpx(card ? fluent.CardPadding : fluent.SpacingXLarge))
						&& Near(current.WindowPadding.y, ImFluent::FluentDpx(card ? fluent.CardPadding : fluent.SpacingLarge))
						&& ImGui::GetColorU32(ImGuiCol_ChildBg) == ImFluent::GetColorU32(ImFluentCol_CardBgDefault)
						&& GImGui->StyleVarStack.Size == containerVars + (card ? 3 : 2) && GImGui->ColorStack.Size == containerColors + (card ? 2 : 1)
						&& current.ScrollbarSize == containerBase.ScrollbarSize && current.ScrollbarPadding == containerBase.ScrollbarPadding
						&& std::memcmp(&current.Colors[ImGuiCol_ScrollbarGrab], &containerBase.Colors[ImGuiCol_ScrollbarGrab], sizeof(ImVec4) * 3) == 0,
						"inside real Card/Details content the vendor padding/background stacks and independent scrollbar fields remain intact");
				};
				auto nestedContainer = [&](bool card) {
					checkContainer(card);
					Design::BeginScrollChild("##container-scroll", { 0, 60 * scale });
					ImGui::Dummy({ 0, 120 * scale }); ImGui::EndChild();
					checkContainer(card);
				};
				bool activated = false;
				if (kind == 0)
				{
					activated = Design::ButtonGroupRow("actions", "Actions", nullptr, "\uf480",
						{ { "reset", "Reset" }, { "cancel", "取消" }, { "options", "Options" } }) != -1;
					groupHeights[widthIndex] = (ImGui::GetCursorScreenPos().y - origin.y) / scale;
					if (verify)
						checks.Expect(Near(ImGui::GetItemRectMax().x,
							origin.x + available - Design::MeasureRow(available / scale, 0.0F, 0.0F).padding * scale, 1.0F),
							"production ButtonGroupRow anchors its final drawn button to the row inset");
				}
				else if (kind == 1 || kind == 2)
				{
					ImGui::PushID("details");
					ImGui::GetStateStorage()->SetBool(ImGui::GetID("##open"), kind == 2);
					ImGui::PopID();
					Design::Details("details", "Detailed explanation with a deliberately long localized heading",
						[&]
						{
							++contentCalls;
							nestedContainer(false);
							const auto textOrigin = ImGui::GetCursorScreenPos();
							const float textWidth = ImGui::GetContentRegionAvail().x;
							const float measured = Design::TextHeight(description, textWidth, ImFluentTextStyle_Caption);
							auto* draw = ImGui::GetWindowDrawList();
							const int first = draw->VtxBuffer.Size;
							Design::Text(description, ImFluentTextStyle_Caption, Design::TextSecondary);
							const auto ink = VertexBounds(draw, first);
							if (verify)
								checks.Expect(ink.Width() > 0.0F
									&& ink.top >= textOrigin.y - 1.0F
									&& ink.bottom <= textOrigin.y + measured + 1.0F
									&& ink.right <= textOrigin.x + textWidth + 1.0F,
									"expanded Details contains the production multi-line description vertices");
						});
				}
				else if (kind == 3)
				{
					activated = Design::Notice("warning", "请阅读完整说明 Agpqy", description,
						ImFluentInfoSeverity_Warning, "Learn more");
					if (verify)
						checks.Expect(ImGui::GetCursorScreenPos().y - origin.y > 72.0F * scale
							&& ImGui::GetItemRectMax().x <= origin.x + available,
							"long Notice grows around its warning and right-side action");
				}
				else if (kind == 4) Design::PageContentStart();
				else if (kind == 5) Design::SectionHeader("A section can be the final item");
				else if (kind == 6)
					activated = Design::NavigationRow("navigation", "Navigate to details", description, "\uf480");
				else
				{
					if (Design::BeginCard("card"))
					{
						++contentCalls;
						nestedContainer(true);
						Design::Text(description);
					}
					Design::EndCard();
				}
				if (verify)
				{
					checks.Expect(ImGui::GetCurrentWindow() == host && !activated
						&& Near(ImGui::GetFontSize(), fontSize),
						"typed containers restore parent and font scopes without idle actions");
					if (kind == 1 || kind == 2 || kind == 7)
						checks.Expect(contentCalls == (kind == 1 ? 0 : 1),
							"closed Details skips content and open containers render it once");
				}
				// 直接结束容器，保留空分组、展开详情和末行的真实光标合同。
				ImGui::EndChild();
				ImGui::PopStyleVar();
				ImGui::PopID();
			}
		}
		if (verify)
			checks.Expect(groupHeights[0] > groupHeights[1],
				"drawn ButtonGroupRow grows after wrapping at narrow content width");
		ImFluent::PopFont();
	}

	void CheckScrollbars(Checks& checks, float scale)
	{
		Design::ApplyPalette();
		const float firstSize = ImGui::GetStyle().ScrollbarSize;
		const float firstPadding = ImGui::GetStyle().ScrollbarPadding;
		Design::ApplyScrollbars();
		Design::ApplyScrollbars();
		const auto& style = ImGui::GetStyle();
		checks.Expect(Near(firstSize, style.ScrollbarSize) && Near(firstPadding, style.ScrollbarPadding)
			&& style.Colors[ImGuiCol_ScrollbarBg].w == 0.0F,
			"repeated scrollbar setup preserves scale and keeps the track transparent");
		const auto rest = style.Colors[ImGuiCol_ScrollbarGrab];
		const auto hover = style.Colors[ImGuiCol_ScrollbarGrabHovered];
		const auto active = style.Colors[ImGuiCol_ScrollbarGrabActive];
		checks.Expect(Near(rest.x, rest.y) && Near(rest.y, rest.z)
			&& hover.w > rest.w && active.w > hover.w,
			"neutral scrollbar thumb has distinguishable hover and drag states");
		ImGui::SetCursorScreenPos(ImVec2(1000.0F * scale, 20.0F * scale));
		auto* parentDraw = ImGui::GetWindowDrawList();
		const int parentFirst = parentDraw->VtxBuffer.Size;
		ImGui::SetNextWindowContentSize(ImVec2(0.0F, 2000.0F * scale));
		ImGui::BeginChild("##scrollbar", ImVec2(200.0F * scale, 240.0F * scale),
			ImGuiChildFlags_None, ImGuiWindowFlags_AlwaysVerticalScrollbar);
		auto* window = ImGui::GetCurrentWindow();
		const auto track = ImGui::GetWindowScrollbarRect(window, ImGuiAxis_Y);
		auto thumb = VertexBounds(window->DrawList, 0,
			ImGui::GetColorU32(ImGuiCol_ScrollbarGrab), true);
		// ImGui 可把子窗口装饰合并到父 draw list，仍读取本次 BeginChild 的真实顶点。
		if (thumb.Width() <= 0.0F)
			thumb = VertexBounds(parentDraw, parentFirst, ImGui::GetColorU32(ImGuiCol_ScrollbarGrab), true);
		const bool rendered = window->ScrollbarY && Near(track.GetWidth(), 8.0F * scale, 1.0F)
			&& thumb.Width() > 0.0F && thumb.Width() < track.GetWidth()
			&& thumb.left >= track.Min.x && thumb.right <= track.Max.x;
		checks.Expect(rendered,
			"actual scrollbar uses one scaled hit track with a narrower visible thumb");
		if (!rendered)
			std::cerr << "  scale=" << scale << " scrollbar=" << window->ScrollbarY
				<< " track=[" << track.Min.x << ',' << track.Max.x << "] thumb=["
				<< thumb.left << ',' << thumb.right << "] vertices=" << window->DrawList->VtxBuffer.Size << '\n';
		ImGui::EndChild();
	}

	float Brightness(ImU32 color)
	{
		const auto rgb = ImGui::ColorConvertU32ToFloat4(color);
		return rgb.x + rgb.y + rgb.z;
	}

	void CheckThemeSwitching(Checks& checks, ImFont* regular, float scale)
	{
		// 直接测试上游换肤入口，避免项目 ApplyPalette 再覆盖尺寸而掩盖回归。
		auto& fluent = ImFluent::GetStyle();
		const auto savedFluent = fluent;
		const auto savedImGui = ImGui::GetStyle();
		const auto savedPreset = ImFluent::GetThemePreset();
		fluent.ControlHeight = 37.0F;
		fluent.CardPadding = 19.0F;
		fluent.ControlContentPadding = ImVec2(13.0F, 7.0F);
		fluent.SpacingLarge = 17.0F;
		const char* customText = "Custom empty result";
		fluent.LocalizationTable[ImFluentLocKey_AutoSuggestNoSuggestions] = customText;
		ImFluent::SetThemePreset(ImFluentThemePreset_Light);
		const auto lightText = ImFluent::GetColorU32(ImFluentCol_TextPrimary);
		for (const auto preset : { ImFluentThemePreset_Dark, ImFluentThemePreset_Light })
		{
			ImFluent::SetThemePreset(preset);
			checks.Expect(Near(fluent.ControlHeight, 37) && Near(fluent.CardPadding, 19)
				&& Near(fluent.ControlContentPadding.x, 13) && Near(fluent.ControlContentPadding.y, 7)
				&& Near(fluent.SpacingLarge, 17)
				&& fluent.LocalizationTable[ImFluentLocKey_AutoSuggestNoSuggestions] == customText,
				"vendor theme switches preserve custom control metrics and localization pointers");
			checks.Expect((ImFluent::GetColorU32(ImFluentCol_TextPrimary) == lightText)
				== (preset == ImFluentThemePreset_Light),
				"vendor theme switches still replace light and dark colors");
		}
		ImFluent::SetThemePreset(savedPreset);
		fluent = savedFluent;
		ImGui::GetStyle() = savedImGui;
		const auto& light = Design::PaletteForTheme(false);
		const auto& dark = Design::PaletteForTheme(true);
		checks.Expect(Brightness(dark.appBase) < Brightness(light.appBase)
			&& Brightness(dark.card) < Brightness(light.card)
			&& Brightness(dark.textPrimary) > Brightness(dark.card)
			&& Brightness(light.textPrimary) < Brightness(light.card),
			"light and dark semantic surfaces retain opposite readable text contrast");
		// 每个 DPI 都覆盖原生材质和不支持系统的纯色回退，不削弱控件边缘。
		for (bool materialDark : { false, true })
		{
			Design::ApplyPalette(materialDark);
			const auto solid = Design::GetPalette();
			const auto solidFluent = ImFluent::GetStyle();
			const float styleAlpha = ImGui::GetStyle().Alpha;
			for (auto backdrop : { BackdropMode::Acrylic, BackdropMode::Solid })
			{
				Design::ApplyPalette(materialDark, backdrop);
				const auto& palette = Design::GetPalette();
				const bool material = backdrop != BackdropMode::Solid;
				const ImU32 surfaces[]{ palette.appBase, palette.pageSurface, palette.heroFill, palette.featureTint[0], palette.avatarFill };
				const ImU32 bases[]{ solid.appBase, solid.pageSurface, solid.heroFill, solid.featureTint[0], solid.avatarFill };
				// 根底色按透明度档位：默认“标准”为 230（90%），“高”沿用原 204（80%）；Solid 不受档位影响。
				const ImU32 alphas[]{ 230, 230, 179, 179, 179 };
				for (int i = 0; i < 5; ++i)
					checks.Expect((surfaces[i] & ~IM_COL32_A_MASK) == (bases[i] & ~IM_COL32_A_MASK)
						&& (surfaces[i] >> IM_COL32_A_SHIFT) == (material ? alphas[i] : 255),
						"native material changes only surface alpha; Solid restores exact opaque RGB");
				Design::ApplyPalette(materialDark, backdrop, true);
				checks.Expect((Design::GetPalette().appBase & ~IM_COL32_A_MASK) == (solid.appBase & ~IM_COL32_A_MASK)
					&& (Design::GetPalette().appBase >> IM_COL32_A_SHIFT) == (material ? 204u : 255u),
					"high transparency lowers only the root base alpha to 204; Solid stays opaque");
				Design::ApplyPalette(materialDark, backdrop);
				// WinUI 3 CardBackgroundFillColor/CardStrokeColor/SubtleFill；Solid 恢复原不透明 token。
				const ImU32 winUi[]{ materialDark ? IM_COL32(255, 255, 255, 13) : IM_COL32(255, 255, 255, 179),
					materialDark ? IM_COL32(255, 255, 255, 8) : IM_COL32(246, 246, 246, 128),
					materialDark ? IM_COL32(0, 0, 0, 25) : IM_COL32(0, 0, 0, 15),
					materialDark ? IM_COL32(255, 255, 255, 15) : IM_COL32(0, 0, 0, 9),
					materialDark ? IM_COL32(255, 255, 255, 10) : IM_COL32(0, 0, 0, 6) };
				const ImU32 tokens[]{ palette.card, palette.cardSecondary, palette.stroke, palette.subtleHover, palette.subtlePressed };
				const ImU32 solidTokens[]{ solid.card, solid.cardSecondary, solid.stroke, solid.subtleHover, solid.subtlePressed };
				for (int i = 0; i < 5; ++i)
					checks.Expect(tokens[i] == (material ? winUi[i] : solidTokens[i]),
						"native material uses WinUI 3 card, stroke and subtle fills; Solid restores opaque tokens");
				checks.Expect(palette.textPrimary == solid.textPrimary && palette.textSecondary == solid.textSecondary
					&& palette.textDisabled == solid.textDisabled
					&& palette.accent == solid.accent && ImGui::GetStyle().Alpha == styleAlpha,
					"material preserves readable foregrounds and global style alpha");
				for (int i = 0; i < ImFluentCol_COUNT; ++i)
				{
					if (i == ImFluentCol_CardBgDefault || i == ImFluentCol_CardBgSecondary
						|| i == ImFluentCol_CardStrokeDefault || i == ImFluentCol_CardStrokeSolid
						|| i == ImFluentCol_SubtleFillSecondary || i == ImFluentCol_SubtleFillTertiary
						|| i == ImFluentCol_SolidBgBase) continue;
					checks.Expect(ImGui::ColorConvertFloat4ToU32(ImFluent::GetStyle().Colors[i])
						== ImGui::ColorConvertFloat4ToU32(solidFluent.Colors[i]),
						"material preserves all Fluent control fills, borders, focus and icon colors");
				}
				checks.Expect(ImGui::ColorConvertFloat4ToU32(ImGui::GetStyle().Colors[ImGuiCol_PopupBg]) == solid.cardSecondary
					&& ImFluent::GetStyle().Colors[ImFluentCol_LayerFillAlt].w == 1.0F
					&& ImFluent::GetStyle().Colors[ImFluentCol_LayerFillDefault].w == 1.0F
					&& ImFluent::GetStyle().Colors[ImFluentCol_SolidBgQuarternary].w == 1.0F
					&& ImGui::GetStyle().Colors[ImGuiCol_MenuBarBg].w == 1.0F
					&& ImGui::GetStyle().Colors[ImGuiCol_TitleBgActive].w == 1.0F,
					"menus, modal popups and overlay navigation retain opaque readable surfaces");
			}
		}
		Design::ApplyPalette(false);
		const auto* activePalette = &Design::GetPalette();
		const auto* textAlias = &Design::TextPrimary;
		for (int transition = 0; transition < 3; ++transition)
		{
			const bool darkMode = transition == 1;
			const float bodyWidth = Design::TextWidth("Agpqy 中文");
			const float titleWidth = Design::TextWidth("Agpqy 中文", ImFluentTextStyle_Title);
			const float controlWidth = Design::ControlTextWidth("Agpqy 中文");
			ImGui::PushFont(regular, Design::BodyText.size);
			auto* baked = ImGui::GetFontBaked();
			baked->FindGlyphNoFallback(L'A');
			ImGui::PopFont();
			auto& io = ImGui::GetIO();
			auto* atlas = io.Fonts;
			auto* texture = atlas->TexData;
			const auto* pixels = texture->Pixels;
			const auto* defaultFont = io.FontDefault;
			const int fontCount = atlas->Fonts.Size;
			const int textureCount = atlas->TexList.Size;
			const int glyphCount = baked->Glyphs.Size;
			const float size = ImGui::GetFontSize();
			const float mainScale = ImGui::GetStyle().FontScaleMain;
			Design::ApplyPalette(darkMode);
			Design::ApplyPalette(darkMode);
			const auto& palette = Design::GetPalette();
			checks.Expect(Design::IsDarkMode() == darkMode && &palette == activePalette
				&& &Design::TextPrimary == textAlias
				&& Design::TextPrimary == palette.textPrimary && Design::Card == palette.card,
				"theme switches update the stable tokens used by default control arguments");
			checks.Expect(io.Fonts == atlas && io.FontDefault == defaultFont
				&& atlas->Fonts.Size == fontCount && atlas->TexData == texture
				&& texture->Pixels == pixels && atlas->TexList.Size == textureCount
				&& baked->Glyphs.Size == glyphCount && Near(ImGui::GetFontSize(), size)
				&& Near(ImGui::GetStyle().FontScaleDpi, scale)
				&& Near(ImGui::GetStyle().FontScaleMain, mainScale),
				"repeated theme changes keep font size, atlas pixels and existing glyph resources");
			checks.Expect(Near(Design::TextWidth("Agpqy 中文"), bodyWidth)
				&& Near(Design::TextWidth("Agpqy 中文", ImFluentTextStyle_Title), titleWidth)
				&& Near(Design::ControlTextWidth("Agpqy 中文"), controlWidth),
				"theme changes preserve the actual body, title and control font bindings");
			checks.Expect(ImFluent::GetThemePreset() ==
				(darkMode ? ImFluentThemePreset_Dark : ImFluentThemePreset_Light)
				&& ImGui::GetColorU32(ImGuiCol_TitleBgActive) == palette.appBase
				&& ImGui::GetColorU32(ImGuiCol_PopupBg) == palette.cardSecondary
				&& ImGui::GetStyle().Colors[ImGuiCol_ScrollbarBg].w == 0.0F
				&& ImGui::GetColorU32(ImGuiCol_ScrollbarGrab) == palette.scrollbar
				&& Near(ImGui::GetStyle().ScrollbarSize, 8.0F * scale),
				"caption, popup and scrollbar styles switch together without repeated scaling");

			ImGui::PushID(20000 + transition);
			ImGui::SetCursorScreenPos(ImVec2(760.0F * scale, 20.0F * scale));
			ImGui::BeginChild("##theme-controls", ImVec2(600.0F * scale, 900.0F * scale),
				ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
			auto* draw = ImGui::GetWindowDrawList();
			int first = draw->VtxBuffer.Size;
			Design::PageHeader("Appearance", "Agpqy 设置主题");
			checks.Expect(VertexBounds(draw, first, palette.textPrimary, true).Width() > 0.0F
				&& VertexBounds(draw, first, palette.textSecondary, true).Width() > 0.0F,
				"actual page heading and description use the current theme colors");
			first = draw->VtxBuffer.Size;
			const bool button = Design::Button("Theme action");
			checks.Expect(!button && VertexBounds(draw, first, palette.textPrimary, true).Width() > 0.0F
				&& VertexBounds(draw, first,
					ImGui::ColorConvertFloat4ToU32(ImFluent::GetStyle().Colors[ImFluentCol_ControlFillDefault]),
					true).Width() > 0.0F,
				"actual button fill and text follow the selected ImFluent theme");
			// 用互不相同的强对比边框色捕捉新增的上边高光，避免透明背景把遗漏的描边藏住。
			const ImU32 borderColors[]{ IM_COL32(251, 17, 199, 255),
				IM_COL32(17, 251, 199, 255), IM_COL32(199, 251, 17, 255) };
			for (bool captionSelected : { false, true })
			{
				ImGui::PushID(captionSelected ? 1 : 0);
				ImFluent::PushStyleColor(ImFluentCol_ControlStrokeDefault, borderColors[0]);
				ImFluent::PushStyleColor(ImFluentCol_ElevationControlTop, borderColors[1]);
				ImFluent::PushStyleColor(ImFluentCol_ElevationControlBottom, borderColors[2]);
				first = draw->VtxBuffer.Size;
				Design::CaptionNavigationButton("borderless-caption", "Caption", captionSelected,
					ImVec2(180 * scale, 32 * scale));
				ImFluent::PopStyleColor(3);
				int borderVertices = 0;
				for (int index = first; index < draw->VtxBuffer.Size; ++index)
					for (const auto border : borderColors)
						if ((draw->VtxBuffer[index].col & IM_COL32_A_MASK) != 0
							&& (draw->VtxBuffer[index].col & ~IM_COL32_A_MASK) == (border & ~IM_COL32_A_MASK))
							++borderVertices;
				checks.Expect(borderVertices == 0 && VertexBounds(draw, first,
					captionSelected ? palette.textPrimary : palette.textSecondary, true).Width() > 0,
					"light/dark caption navigation buttons keep visible text and suppress all top/bottom border strips");
				ImGui::PopID();
			}
			char text[]{ "Agpqy 中文" };
			ImGui::SetNextItemWidth(240.0F * scale);
			first = draw->VtxBuffer.Size;
			const bool textChanged = Design::TextBox("##theme-input", text, sizeof(text));
			checks.Expect(!textChanged
				&& VertexBounds(draw, first, palette.textPrimary, true).Width() > 0.0F,
				"input text remains visible with the theme's foreground");
			const char* items[]{ "Agpqy 中文", "Second option" };
			int selected = 0;
			ImGui::SetNextItemWidth(240.0F * scale);
			first = draw->VtxBuffer.Size;
			const bool choiceChanged = Design::ComboBox("##theme-choice", &selected, items, 2);
			checks.Expect(!choiceChanged && selected == 0
				&& VertexBounds(draw, first, palette.textPrimary, true).Width() > 0.0F,
				"actual combo preview changes color without changing its value");
			for (int severity = ImFluentInfoSeverity_Informational; severity <= ImFluentInfoSeverity_Critical; ++severity)
			{
				ImGui::PushID(severity);
				first = draw->VtxBuffer.Size;
				const bool notice = Design::Notice("notice", "Agpqy 状态提示",
					"Descriptions remain readable in both themes.", static_cast<ImFluentInfoSeverity>(severity));
				const auto fill = palette.notice[severity];
				checks.Expect(!notice && VertexBounds(draw, first, fill, true).Width() > 0.0F
					&& VertexBounds(draw, first, palette.textPrimary, true).Width() > 0.0F
					&& (darkMode ? Brightness(fill) < Brightness(palette.textPrimary)
						: Brightness(fill) > Brightness(palette.textPrimary)),
					"all Notice severities draw the current themed surface and readable text");
				ImGui::PopID();
			}
			// 浅/深/浅都在同一 atlas 会话中提交，末项仍直接结束 child。
			ImGui::EndChild();
			ImGui::PopID();
		}
		Design::ApplyPalette(false);
	}

	void CheckCompactedSettingPages(Checks& checks, ImFont* regular, ImFont* strong, ImFont* icons, float scale)
	{
		using namespace Design;
		auto& io = ImGui::GetIO();
		const auto previousSize = io.DisplaySize;
		const float previousDelta = io.DeltaTime, previousTimer = io.ConfigMemoryCompactTimer;
		io.ConfigMemoryCompactTimer = .02F;
		BindTextFonts(regular, strong); ImFluent::SetIconFont(icons);
		NavigationState navigation;
		NavigationDestination destination{ PageId::Home };
		GeneralDraft draft;
		struct Frame { ImGuiWindow* outer = nullptr; ImGuiWindow* inner = nullptr; };
		auto draw = [&](NavigationDestination requested, bool reset = false) {
			destination = NormalizeDestination(requested); NotifyNavigationDestination(navigation, destination);
			io.DisplaySize = { 960 * scale, 700 * scale }; io.DeltaTime = 1.0F / 60;
			io.AddMousePosEvent(-100, -100); io.AddMouseButtonEvent(0, false);
			ImGui::NewFrame(); BeginDragScrolling(navigation); ConfigureRowAnimations(io.DeltaTime, true, 1);
			ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(io.DisplaySize);
			ImGui::Begin("##compacted-setting-root", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
			ImGui::PushID(static_cast<int>(destination.page)); ImGui::PushID(static_cast<int>(destination.section));
			BeginScrollChild("##setting-content", { 640 * scale, 450 * scale }, ImGuiChildFlags_AlwaysUseWindowPadding,
				ImGuiWindowFlags_None, reset);
			Frame frame; frame.outer = ImGui::GetCurrentWindow();
			BeginScrollChild("##setting-page-content", { 600 * scale, 0 }, ImGuiChildFlags_AutoResizeY);
			frame.inner = ImGui::GetCurrentWindow();
			if (destination.page == PageId::Home) (void)RenderHome({});
			else (void)RenderGeneral(draft, destination);
			ImGui::EndChild(); ImGui::EndChild(); ImGui::PopID(); ImGui::PopID(); ImGui::End();
			ApplyDragScrolling(navigation); ImGui::Render();
			checks.Expect(ImGui::GetDrawData()->Valid, "returning setting pages render valid draw data after native memory compaction");
			return frame;
		};
		const NavigationDestination away{ PageId::Appearance, Section::AppearanceTheme };
		for (const auto target : { NavigationDestination{ PageId::Home }, NavigationDestination{ PageId::General, Section::Basic } })
		{
			for (bool reset : { false, true })
			{
				Frame old; for (int index = 0; index < 4; ++index) old = draw(target);
				for (int index = 0; index < 8; ++index) draw(away);
				checks.Expect(old.outer->MemoryCompacted && old.inner->MemoryCompacted
					&& old.outer->IDStack.empty() && old.inner->IDStack.empty(),
					"inactive actual home/basic windows have their ID stacks cleared by native ImGui GC");
				const auto revived = draw(target, reset);
				checks.Expect(revived.outer == old.outer && revived.inner == old.inner
					&& !revived.outer->IDStack.empty() && !revived.inner->IDStack.empty(),
					"ordinary navigation and scroll reset safely revive the same compacted page windows");
			}
		}
		io.DisplaySize = previousSize; io.DeltaTime = previousDelta; io.ConfigMemoryCompactTimer = previousTimer;
	}

	void CheckAutoSuggestBox(Checks& checks, ImFont* regular, ImFont* strong, ImFont* icons, float scale)
	{
		Design::BindTextFonts(regular, strong);
		ImFluent::SetIconFont(icons);
		Design::ApplyPalette(false);
		auto& io = ImGui::GetIO();
		const auto size = io.DisplaySize;
		const auto flags = io.ConfigFlags;
		const bool trickle = io.ConfigInputTrickleEventQueue;
		io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
		io.ConfigInputTrickleEventQueue = false;
		io.DisplaySize = { 720 * scale, 390 * scale };
		struct Sample
		{
			std::string observed;
			std::string longText = "栏A目##" + std::string(100, 'W') + "测试";
			// 标题跳过 A 和 ##，末段跨过省略位置。副标题只命中“栏A”。
			const int ranges[6]{ 0, 3, 4, 7, 9, static_cast<int>(longText.size()) };
			bool highlight = false;
			const char* targetKey = "plugin.first";
			int count = 2;
		} sample;
		const auto collect = [](const char* term, void* data, ImVector<ImFluentSuggestion>& rows) {
			auto& source = *static_cast<Sample*>(data);
			source.observed = term;
			if (source.observed == "none") return;
			for (int i = 0; i < source.count; ++i)
				rows.push_back({ source.longText.c_str(), i ? "Plugin B" : source.longText.c_str(), ImFluentIcon_Search, source.targetKey });
			if (source.highlight && !rows.empty())
			{
				rows[0].TitleHighlights = source.ranges;
				rows[0].TitleHighlightCount = 3;
				rows[0].SubtitleHighlightBytes = 4;
			}
		};
		struct Frame
		{
			int selected = -1;
			bool active = false, focusedLine = false, all = false, escaped = false;
			ImRect field;
			ImGuiWindow* popup = nullptr;
		};
		std::string query;
		float x = 240, width = 150;
		bool legacy = false, inspectEllipsis = false;
		char original[32]{};
		const char* choices[]{ "Alpha", "Beta" };
		const ImVec2 outside{ -100, -100 };
		Design::NavigationState navigation;
		auto draw = [&](ImVec2 mouse = ImVec2(-100, -100), bool down = false, bool focus = false) {
			io.AddMousePosEvent(mouse.x, mouse.y);
			io.AddMouseButtonEvent(0, down);
			ImGui::NewFrame();
			Design::BeginDragScrolling(navigation);
			ImGui::SetNextWindowPos({ 0, 0 });
			ImGui::SetNextWindowSize(io.DisplaySize);
			ImGui::Begin("##autosuggest-probe", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
			ImFluent::PushFont(ImFluentTextStyle_Body);
			ImGui::SetCursorScreenPos({ x * scale, 4 * scale });
			ImGui::SetNextItemWidth(width * scale);
			Frame frame;
			if (legacy)
				ImFluent::AutoSuggestBox("##legacy", original, sizeof(original), choices, 2, &frame.selected);
			else
				frame.selected = ImFluent::SearchBox("##search", query, "Search", "No match", focus, collect, &sample);
			frame.field = { ImGui::GetItemRectMin(), ImGui::GetItemRectMax() };
			frame.active = ImGui::IsItemActive();
			const auto accentLine = ImFluent::GetColorU32(ImFluentCol_ElevationTextControlFocusedBottom);
			for (const auto& vertex : ImGui::GetWindowDrawList()->VtxBuffer)
				if (vertex.col == accentLine && Near(vertex.pos.y, frame.field.Max.y, 1)) frame.focusedLine = true;
			if (auto* state = ImGui::GetInputTextState(ImGui::GetItemID()); state && frame.active)
				frame.all = state->HasSelection() && std::abs(state->GetSelectionEnd() - state->GetSelectionStart()) == state->TextLen;
			frame.escaped = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
			for (const auto& popup : GImGui->OpenPopupStack)
				if (popup.Window && popup.Window->Active) frame.popup = popup.Window;
			if (inspectEllipsis && frame.popup)
			{
				// 核对两行真实省略号的字形顶点，避免只测到裁剪矩形。
				for (const auto role : { ImFluentTextStyle_Body, ImFluentTextStyle_Caption })
				{
					ImFluent::PushFont(role);
					const auto* glyph = ImGui::GetFontBaked()->FindGlyphNoFallback(ImGui::GetFont()->EllipsisChar);
					const auto bounds = glyph ? GlyphDrawBounds(frame.popup->DrawList, 0, *glyph) : LayoutRect{};
					checks.Expect(glyph && bounds.Width() > 0 && bounds.left > frame.popup->Rect().GetCenter().x,
						"long suggestion title and path each draw a trailing ellipsis");

					// 按各自字号的图集坐标检查第一行候选，避免把选中底色或第二个同名标题算作命中。
					const bool title = role == ImFluentTextStyle_Body;
					const auto normal = ImFluent::GetColorU32(title ? ImFluentCol_TextPrimary : ImFluentCol_TextSecondary);
					const auto accent = ImFluent::GetColorU32(ImFluentCol_AccentTextPrimary);
					const auto hasColor = [&](ImWchar point, bool hit) {
						const auto* shape = ImGui::GetFontBaked()->FindGlyphNoFallback(point);
						if (!shape) return false;
						const auto expected = sample.highlight && hit ? accent : normal;
						int vertices = 0;
						for (const auto& vertex : frame.popup->DrawList->VtxBuffer)
						{
							if (vertex.pos.y >= frame.popup->Rect().GetCenter().y
								|| vertex.uv.x < shape->U0 || vertex.uv.x > shape->U1
								|| vertex.uv.y < shape->V0 || vertex.uv.y > shape->V1) continue;
							if (vertex.col != expected) return false;
							++vertices;
						}
						return vertices >= 4;
					};
					checks.Expect(normal != accent && hasColor(L'栏', true) && hasColor('A', !title)
						&& hasColor(L'目', title) && hasColor('#', false) && hasColor('W', title)
						&& hasColor(ImGui::GetFont()->EllipsisChar, false),
						"UTF-8 suggestion colors cover only the requested title spans and caption prefix, excluding ellipses");
					ImFluent::PopFont();
				}
			}
			ImFluent::PopFont();
			ImGui::End();
			Design::ApplyDragScrolling(navigation);
			ImGui::Render();
			return frame;
		};
		auto click = [&](ImVec2 point) {
			draw(point);
			draw(point, true);
			return draw(point);
		};
		auto press = [&](ImGuiKey key) {
			io.AddKeyEvent(key, true);
			const auto result = draw();
			io.AddKeyEvent(key, false);
			draw();
			return result;
		};
		draw();
		const auto initial = draw(outside, false, true);
		checks.Expect(initial.active && !initial.popup && sample.observed.empty(), "empty search focuses without results");
		io.AddInputCharactersUTF8(" 　");
		checks.Expect(!draw().popup && sample.observed.empty(), "blank search skips collection");
		checks.Expect(draw(outside, false, true).all, "focus request selects the entire active UTF-8 query");
		io.AddInputCharactersUTF8("透明度");
		auto frame = draw();
		checks.Expect(frame.popup && sample.observed == "透明度" && query == sample.observed,
			"search collects the post-edit value in the input frame");
		inspectEllipsis = true;
		frame = draw();
		sample.highlight = true;
		for (bool dark : { true, false })
		{
			Design::ApplyPalette(dark);
			frame = draw();
			checks.Expect(frame.popup && frame.active, "theme changes preserve the highlighted search popup");
		}
		sample.highlight = false;
		inspectEllipsis = false;
		checks.Expect(frame.popup && Near(frame.field.GetHeight(), 32 * scale, 1) && Near(frame.field.GetWidth(), width * scale, 1)
			&& Near(initial.field.Min.x, frame.field.Min.x) && Near(initial.field.Max.x, frame.field.Max.x)
			&& frame.popup->Size.x >= 360 * scale && Near(frame.popup->Rect().GetCenter().x, frame.field.GetCenter().x, 1)
			&& frame.popup->Pos.y > frame.field.Max.y, "wide independent popup leaves the title field unchanged");
		CheckDrawData(checks);
		press(ImGuiKey_DownArrow);
		frame = press(ImGuiKey_Enter);
		checks.Expect(frame.selected == 1 && !frame.popup && !frame.active && query == "透明度",
			"keyboard picks second identical title without rewriting the search");
		frame = click(initial.field.GetCenter());
		checks.Expect(frame.popup && frame.active, "click reopens previous search");
		if (frame.popup)
		{
			const auto bounds = frame.popup->Rect();
			frame = click({ bounds.GetCenter().x, bounds.Min.y + 0.25F * bounds.GetHeight() });
			checks.Expect(frame.selected == 0 && !frame.popup && !frame.active && query == "透明度",
				"mouse press and release picks the first matching index and preserves user input");
		}
		checks.Expect(draw(outside, false, true).all, "focus request selects the entire inactive query");
		frame = draw();
		if (frame.popup)
		{
			const auto bounds = frame.popup->Rect();
			const ImVec2 first{ bounds.GetCenter().x, bounds.Min.y + 0.25F * bounds.GetHeight() };
			draw(first);
			draw(first, true);
			sample.longText = "Updated";
			checks.Expect(draw(first).selected == -1, "a refreshed row cannot inherit a pending mouse click");
			draw();
			draw(outside, false, true);
			sample.targetKey = "plugin.replacement";
			checks.Expect(press(ImGuiKey_Enter).selected == -1, "identical labels with a replacement target cannot inherit Enter");
			draw(outside, false, true);
			draw(first);
			draw(first, true);
			sample.targetKey = "plugin.same-label";
			checks.Expect(draw(first).selected == -1, "identical labels with a replacement target cannot inherit a click");
			draw();
			draw(outside, false, true);
			sample.longText = "Replaced";
			checks.Expect(press(ImGuiKey_Enter).selected == -1, "a refreshed row cannot inherit keyboard confirmation");
			draw(outside, false, true);
		}
		io.AddInputCharactersUTF8("none");
		frame = draw();
		checks.Expect(frame.popup && query == "none" && press(ImGuiKey_Enter).selected == -1,
			"no-match panel cannot commit");
		frame = press(ImGuiKey_Escape);
		checks.Expect(!frame.active && !frame.popup && !frame.escaped && query == "none",
			"Escape is consumed and preserves search text");
		frame = click({ initial.field.Max.x - 15 * scale, initial.field.GetCenter().y });
		checks.Expect(frame.active && !frame.popup && query.empty(), "clear from inactive field keeps text focus");
		io.AddInputCharactersUTF8("A");
		draw();
		io.AddInputCharactersUTF8("字");
		frame = press(ImGuiKey_Enter);
		checks.Expect(frame.active && frame.popup && frame.selected == -1 && query == "A字",
			"same-frame composition text and Enter only refresh results");
		Design::ApplyPalette(true);
		sample.count = 24;
		x = 8;
		frame = draw();
		checks.Expect(frame.popup && Near(frame.popup->Pos.x, 0, 1), "left-edge popup slides into the viewport");
		x = 560;
		frame = draw();
		checks.Expect(frame.popup && frame.popup->Rect().Max.x <= io.DisplaySize.x && frame.popup->ScrollbarY,
			"right-edge search stays inside with a vertical scrollbar");
		press(ImGuiKey_UpArrow);
		frame = draw();
		checks.Expect(frame.popup && frame.popup->Scroll.y > 0 && press(ImGuiKey_KeypadEnter).selected == 23,
			"wrapped keyboard selection scrolls to the last result");
		x = 16;
		width = 410;
		frame = draw(outside, false, true);
		checks.Expect(frame.popup && Near(frame.popup->Size.x, frame.field.GetWidth(), 1), "large input sets the minimum result width");
		frame = draw();
		if (frame.popup && frame.popup->ScrollbarY)
		{
			// 检查实际绘制的焦点线，覆盖按下、拖动、松手和惯性滚动。
			io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
			auto point = frame.popup->Rect().GetCenter();
			draw(point);
			checks.Expect(draw(point, true).focusedLine, "pressing a suggestion keeps the search underline");
			for (int step = 0; step < 4; ++step)
			{
				point.y -= 15 * scale;
				frame = draw(point, true);
				checks.Expect(frame.focusedLine && frame.popup && frame.popup->Scroll.y > 0, "touch drag scrolls results with search focus visible");
			}
			frame = draw(point);
			const float released = frame.popup ? frame.popup->Scroll.y : 0;
			checks.Expect(frame.focusedLine && frame.selected == -1 && released > 0, "release keeps search focus without selecting a row");
			frame = draw();
			checks.Expect(frame.active && frame.focusedLine && frame.popup && frame.popup->Scroll.y > released,
				"search resumes editing while results coast");
			io.AddMouseSourceEvent(ImGuiMouseSource_Mouse);
			if (frame.popup) click(ImGui::GetWindowScrollbarRect(frame.popup, ImGuiAxis_Y).GetCenter());
			frame = draw();
			checks.Expect(frame.popup && frame.active && frame.selected == -1, "scrollbar release restores search focus");
		}
		frame = click({ 650 * scale, 150 * scale });
		checks.Expect(!frame.active && !frame.focusedLine && !frame.popup && query == "A字", "click elsewhere closes results without losing text");
		io.DisplaySize.x = 300 * scale;
		width = 150;
		frame = draw(outside, false, true);
		checks.Expect(frame.popup && frame.popup->Pos.x >= 0 && frame.popup->Rect().Max.x <= io.DisplaySize.x,
			"viewport narrower than minimum popup width constrains both edges");
		press(ImGuiKey_Escape);
		io.DisplaySize.x = 720 * scale;
		legacy = true;
		frame = draw();
		click(frame.field.GetCenter());
		frame = draw();
		checks.Expect(frame.popup && Near(frame.popup->Size.x, width * scale, 1), "legacy autosuggest opens at input width with empty filter");
		press(ImGuiKey_DownArrow);
		frame = press(ImGuiKey_Enter);
		checks.Expect(frame.selected == 1 && std::strcmp(original, "Beta") == 0, "legacy autosuggest commits the item into the buffer");
		Design::ApplyPalette(false);
		io.DisplaySize = size;
		io.ConfigFlags = flags;
		io.ConfigInputTrickleEventQueue = trickle;
	}

	void CheckComboBoxInteraction(Checks& checks, ImFont* regular, float scale, BackdropMode backdrop)
	{
		auto& io = ImGui::GetIO();
		const auto previousFlags = io.ConfigFlags;
		const bool previousTrickle = io.ConfigInputTrickleEventQueue;
		const auto previousSize = io.DisplaySize;
		const auto savedActions = ImFluent::GetActions();
		io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
		io.ConfigInputTrickleEventQueue = false;
		io.DisplaySize = ImVec2(640 * scale, 420 * scale);
		ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_Body, regular, Design::BodyText.size);
		Design::ApplyPalette(false, backdrop);
		const char* options[]{ "First", "Second", "Third", "Fourth" };
		std::array<int, 2> selected{ 2, 0 }, changes{};
		std::array<ImRect, 2> bounds{};
		std::array<ImGuiID, 2> ids{}, popupIds{};
		bool disabled = false;
		Design::NavigationState navigation;
		ImGuiWindow* host = nullptr;
		const ImVec2 outside(-100, -100);
		struct Frame { std::array<bool, 2> open{}; ImGuiWindow* popup = nullptr; };
		auto draw = [&](ImVec2 mouse, bool down) {
			io.AddMousePosEvent(mouse.x, mouse.y); io.AddMouseButtonEvent(0, down);
			ImGui::NewFrame(); Design::BeginDragScrolling(navigation);
			ImGui::SetNextWindowPos(ImVec2(0, 0)); ImGui::SetNextWindowSize(io.DisplaySize);
			ImGui::SetNextWindowContentSize(ImVec2(0, 900 * scale));
			ImGui::Begin("##combo-upgrade-input", nullptr, ImGuiWindowFlags_NoDecoration
				| ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove);
			host = ImGui::GetCurrentWindow();
			for (int index = 0; index < 2; ++index)
			{
				const char* label = index == 0 ? "##combo-upper" : "##combo-under-popup";
				ImGui::SetCursorScreenPos(ImVec2(30 * scale, (30 + index * 50) * scale));
				ids[index] = host->GetID(label);
				popupIds[index] = ImHashStr("##fl_cb_popup", 0, ids[index]);
				if (disabled && index == 0) ImGui::BeginDisabled();
				ImGui::SetNextItemWidth(240 * scale);
				changes[index] += Design::ComboBox(label, &selected[index], options, 4) ? 1 : 0;
				if (disabled && index == 0) ImGui::EndDisabled();
				// Popup 内的 Selectable 会改写 LastItemData，只在列表关闭时记录主体真实 item 范围。
				if (!ImGui::IsPopupOpen(popupIds[index], ImGuiPopupFlags_None))
					bounds[index] = ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
			}
			Frame result;
			for (int index = 0; index < 2; ++index)
				result.open[index] = ImGui::IsPopupOpen(popupIds[index], ImGuiPopupFlags_None);
			for (const auto& popup : GImGui->OpenPopupStack)
				if (popup.PopupId == popupIds[0] && popup.Window && popup.Window->Active)
					result.popup = popup.Window;
			ImGui::End(); Design::ApplyDragScrolling(navigation); ImGui::Render();
			for (int index = 0; index < 2; ++index)
				result.open[index] = ImGui::IsPopupOpen(popupIds[index], ImGuiPopupFlags_AnyPopupLevel);
			return result;
		};
		auto idle = [&](int count = 3) {
			Frame result; for (int index = 0; index < count; ++index) result = draw(outside, false);
			return result;
		};
		auto click = [&](ImVec2 point) {
			draw(point, false); draw(point, true); return draw(point, false);
		};
		auto chord = [&](ImGuiKeyChord value) {
			const auto key = static_cast<ImGuiKey>(value & ~ImGuiMod_Mask_);
			for (const auto mod : { ImGuiMod_Ctrl, ImGuiMod_Shift, ImGuiMod_Alt, ImGuiMod_Super })
				if (value & mod) io.AddKeyEvent(mod, true);
			io.AddKeyEvent(key, true); draw(outside, false);
			io.AddKeyEvent(key, false);
			for (const auto mod : { ImGuiMod_Ctrl, ImGuiMod_Shift, ImGuiMod_Alt, ImGuiMod_Super })
				if (value & mod) io.AddKeyEvent(mod, false);
			draw(outside, false); return idle(2);
		};
		auto focus = [&] {
			ImGui::FocusWindow(host);
			ImRect relative = bounds[0]; relative.Translate(ImVec2(-host->Pos.x, -host->Pos.y));
			ImGui::SetNavID(ids[0], ImGuiNavLayer_Main, host->NavRootFocusScopeId, relative);
			GImGui->NavCursorVisible = true;
		};
		idle();
		auto frame = click(bounds[0].GetCenter()); frame = idle();
		checks.Expect(frame.open[0] && !frame.open[1] && frame.popup,
			"real combo mouse click opens only its own popup");
		if (frame.popup)
		{
			// 检查真正提交的浮层顶点，避免颜色 scope 恢复后掩盖弹层透明回归。
			const ImU32 opaqueBackground = Design::PaletteForTheme(false).pageSurface;
			bool hasOpaqueFill = false;
			for (const auto& vertex : frame.popup->DrawList->VtxBuffer)
				if (vertex.col == opaqueBackground) { hasOpaqueFill = true; break; }
			checks.Expect(hasOpaqueFill,
				"actual combo popup emits opaque background vertices for Solid and Acrylic");
			const auto rowMin = frame.popup->DC.CursorStartPos;
			const float top = (std::max)(rowMin.y, bounds[1].Min.y);
			const float bottom = (std::min)(rowMin.y + ImFluent::FluentDpx(ImFluent::GetStyle().ControlHeight), bounds[1].Max.y);
			checks.Expect(bottom > top && bounds[1].Contains(ImVec2(rowMin.x + 30 * scale, (top + bottom) * 0.5F)),
				"popup first selectable actually overlaps the second combo hit area");
			frame = click(ImVec2(rowMin.x + 30 * scale, (top + bottom) * 0.5F));
			checks.Expect(selected[0] == 0 && changes[0] == 1 && selected[1] == 0
				&& changes[1] == 0 && !frame.open[0] && !frame.open[1],
				"clicking an overlapping popup row selects once without opening the combo underneath");
		}
		// 弹层开合必须与生产滚动捕获一起测试，普通空白点击不能被捕获吞掉。
		for (bool arrow : { false, true })
		{
			idle(); const auto body = bounds[0];
			const ImVec2 entry(arrow ? body.Max.x - 12 * scale : body.Min.x + 35 * scale, body.GetCenter().y);
			frame = click(entry); frame = idle();
			checks.Expect(frame.open[0], "combo body and chevron both open their owning popup");
			frame = click(entry);
			checks.Expect(!frame.open[0] && selected[0] == 0 && changes[0] == 1,
				"clicking the open combo body or chevron closes without changing its value");
		}
		idle(); frame = click(bounds[0].GetCenter()); frame = idle();
		checks.Expect(frame.open[0], "outside-dismiss scenario starts with a real open popup");
		frame = click(ImVec2(400 * scale, 250 * scale));
		checks.Expect(!frame.open[0] && selected[0] == 0 && changes[0] == 1
			&& GImGui->ActiveId == 0, "blank click closes combo without background scroll capture or value edits");
		if (!GImGui->OpenPopupStack.empty()) ImGui::ClosePopupToLevel(0, true);
		idle(); focus();
		frame = chord(ImFluent::GetActions().TogglePopup);
		checks.Expect(frame.open[0], "F4 opens a keyboard-focused wrapped combo");
		frame = chord(ImFluent::GetActions().LastItem);
		checks.Expect(frame.open[0] && selected[0] == 0,
			"End moves popup focus without prematurely changing the selected value");
		frame = chord(ImGuiKey_Enter);
		checks.Expect(!frame.open[0] && selected[0] == 3 && changes[0] == 2,
			"Enter commits the End-focused last popup row exactly once");
		focus(); frame = chord(ImFluent::GetActions().OpenPopup);
		checks.Expect(frame.open[0], "Alt Down opens a keyboard-focused wrapped combo");
		chord(ImFluent::GetActions().FirstItem); chord(ImGuiKey_DownArrow);
		frame = chord(ImGuiKey_Enter);
		checks.Expect(!frame.open[0] && selected[0] == 1 && changes[0] == 3,
			"Home and native Down navigation followed by Enter commit the second popup row");
		for (const auto close : { ImFluent::GetActions().TogglePopup, ImFluent::GetActions().ClosePopup })
		{
			focus(); frame = chord(ImFluent::GetActions().TogglePopup);
			checks.Expect(frame.open[0], "keyboard close scenario starts with a real open popup");
			frame = chord(close);
			checks.Expect(!frame.open[0] && selected[0] == 1 && changes[0] == 3,
				"F4 and Alt Up close the popup without committing another value");
		}
		// 改绑用真实按键事件证明封装读取上游 action 表，不能只测试默认 F4 常量。
		ImFluent::GetActions().TogglePopup = ImGuiKey_F6;
		focus(); frame = chord(ImGuiKey_F4);
		checks.Expect(!frame.open[0], "rebound combo no longer responds to the old F4 binding");
		frame = chord(ImGuiKey_F6);
		checks.Expect(frame.open[0], "wrapped combo honors a customized upstream popup action");
		frame = chord(ImGuiKey_F6);
		checks.Expect(!frame.open[0], "customized popup action also closes its popup");
		ImFluent::GetActions() = savedActions;
		disabled = true; idle();
		frame = click(bounds[0].GetCenter());
		checks.Expect(!frame.open[0], "disabled wrapped combo rejects mouse opening");
		focus(); frame = chord(ImFluent::GetActions().TogglePopup);
		checks.Expect(!frame.open[0] && selected[0] == 1 && changes[0] == 3,
			"disabled wrapped combo rejects keyboard opening and retains its value");
		if (!GImGui->OpenPopupStack.empty()) ImGui::ClosePopupToLevel(0, true);
		io.ConfigFlags = previousFlags; io.ConfigInputTrickleEventQueue = previousTrickle;
		io.DisplaySize = previousSize;
		Design::ApplyPalette(false);
	}

	void CheckDisabledComboRowItem(Checks& checks, float scale)
	{
		auto& io = ImGui::GetIO();
		const auto oldFlags = io.ConfigFlags;
		const auto oldSize = io.DisplaySize;
		const bool oldTrickle = io.ConfigInputTrickleEventQueue;
		io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
		io.ConfigInputTrickleEventQueue = false;
		io.DisplaySize = { 640 * scale, 420 * scale };
		ImGuiWindow* host = nullptr;
		ImGuiID comboId = 0, popupId = 0;
		int selected = 0, changes = 0;
		auto draw = [&](ImVec2 mouse = { -100, -100 }, bool down = false) {
			io.AddMousePosEvent(mouse.x, mouse.y); io.AddMouseButtonEvent(0, down);
			ImGui::NewFrame();
			ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(io.DisplaySize);
			ImGui::Begin("##disabled-combo-row", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
			host = ImGui::GetCurrentWindow();
			ImGui::PushID("##input"); comboId = ImGui::GetID("##select"); ImGui::PopID();
			popupId = ImHashStr("##fl_cb_popup", 0, comboId);
			if (Design::ComboRow("##input", "Input", nullptr, nullptr, selected,
				{ "Automatic", "RealTimeStylus", "WM_POINTER", "Mouse" }, nullptr, true, false, 2)) ++changes;
			ImGui::End(); ImGui::Render();
		};
		auto key = [&](ImGuiKey value) {
			io.AddKeyEvent(value, true); draw(); io.AddKeyEvent(value, false); draw(); draw();
		};
		auto open = [&] {
			ImGui::FocusWindow(host);
			ImGui::SetNavID(comboId, ImGuiNavLayer_Main, host->NavRootFocusScopeId, ImRect{});
			GImGui->NavCursorVisible = true;
			key(ImGuiKey_F4);
		};
		draw(); draw(); open();
		ImGuiWindow* popup = nullptr;
		for (const auto& entry : GImGui->OpenPopupStack)
			if (entry.PopupId == popupId) popup = entry.Window;
		checks.Expect(popup && popup->Active, "ComboRow opens with its disabled item still in the list");
		if (popup && popup->Active)
		{
			const float height = ImFluent::FluentDpx(ImFluent::GetStyle().ControlHeight);
			const auto start = popup->DC.CursorStartPos;
			const float pointerTop = start.y + 2 * (height + ImGui::GetStyle().ItemSpacing.y);
			auto disabledColor = ImGui::ColorConvertU32ToFloat4(ImFluent::GetColorU32(ImFluentCol_TextPrimary));
			disabledColor.w *= ImGui::GetStyle().DisabledAlpha;
			const ImU32 disabledText = ImGui::GetColorU32(disabledColor);
			bool greyed = false;
			for (const auto& vertex : popup->DrawList->VtxBuffer)
				if (vertex.pos.y >= pointerTop && vertex.pos.y < pointerTop + height && vertex.col == disabledText) greyed = true;
			checks.Expect(greyed, "disabled Pointer label is drawn with the disabled text opacity");
			const ImVec2 pointerItem(start.x + 24 * scale, pointerTop + height / 2);
			draw(pointerItem); draw(pointerItem, true); draw(pointerItem);
			checks.Expect(selected == 0 && changes == 0 && ImGui::IsPopupOpen(popupId, ImGuiPopupFlags_AnyPopupLevel),
				"clicking the disabled Pointer row neither commits nor closes the popup");
			if (!GImGui->OpenPopupStack.empty()) ImGui::ClosePopupToLevel(0, true);
			draw(); open();
			key(ImGuiKey_Home); key(ImGuiKey_DownArrow); key(ImGuiKey_DownArrow); key(ImGuiKey_Enter);
			checks.Expect(selected == 3 && changes == 1 && !ImGui::IsPopupOpen(popupId, ImGuiPopupFlags_AnyPopupLevel),
				"keyboard navigation skips Pointer and commits mouse compatibility once");
		}
		if (!GImGui->OpenPopupStack.empty()) ImGui::ClosePopupToLevel(0, true);
		io.ConfigFlags = oldFlags; io.ConfigInputTrickleEventQueue = oldTrickle; io.DisplaySize = oldSize;
	}

	struct FlatSample
	{
		ImVec4 visible{};
		ImU32 fill = 0;
		int triangles = 0;
	};

	float Cross(ImVec2 a, ImVec2 b, ImVec2 p)
	{
		return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
	}

	ImVec4 Composite(ImU32 foreground, ImVec4 background)
	{
		const auto color = ImGui::ColorConvertU32ToFloat4(foreground);
		return { color.x * color.w + background.x * (1.0F - color.w),
			color.y * color.w + background.y * (1.0F - color.w),
			color.z * color.w + background.z * (1.0F - color.w), 1.0F };
	}

	// 只栅格化白像素平面三角形；样点避开文字、图标、圆角和描边。
	FlatSample SampleFlatDrawData(ImVec2 point, const ImDrawList* controlList,
		int firstVertex, int lastVertex, ImU32 background)
	{
		FlatSample result{ ImGui::ColorConvertU32ToFloat4(background) };
		const auto white = ImGui::GetIO().Fonts->TexUvWhitePixel;
		for (const auto* list : ImGui::GetDrawData()->CmdLists)
		{
			for (const auto& command : list->CmdBuffer)
			{
				if (command.UserCallback || point.x < command.ClipRect.x || point.x >= command.ClipRect.z
					|| point.y < command.ClipRect.y || point.y >= command.ClipRect.w) continue;
				for (unsigned int index = command.IdxOffset;
					index + 2 < command.IdxOffset + command.ElemCount; index += 3)
				{
					const unsigned int ia = command.VtxOffset + list->IdxBuffer[index];
					const unsigned int ib = command.VtxOffset + list->IdxBuffer[index + 1];
					const unsigned int ic = command.VtxOffset + list->IdxBuffer[index + 2];
					const auto& a = list->VtxBuffer[ia];
					const auto& b = list->VtxBuffer[ib];
					const auto& c = list->VtxBuffer[ic];
					if (a.col != b.col || b.col != c.col
						|| a.uv.x != white.x || a.uv.y != white.y
						|| b.uv.x != white.x || b.uv.y != white.y
						|| c.uv.x != white.x || c.uv.y != white.y) continue;
					const float ab = Cross(a.pos, b.pos, point);
					const float bc = Cross(b.pos, c.pos, point);
					const float ca = Cross(c.pos, a.pos, point);
					if (!((ab > 0 && bc > 0 && ca > 0) || (ab < 0 && bc < 0 && ca < 0))) continue;
					result.visible = Composite(a.col, result.visible);
					++result.triangles;
					if (list == controlList && ia >= static_cast<unsigned int>(firstVertex)
						&& ib >= static_cast<unsigned int>(firstVertex) && ic >= static_cast<unsigned int>(firstVertex)
						&& ia < static_cast<unsigned int>(lastVertex) && ib < static_cast<unsigned int>(lastVertex)
						&& ic < static_cast<unsigned int>(lastVertex)) result.fill = a.col;
				}
			}
		}
		return result;
	}


	void CheckCopyButtonAtWindowEnd(Checks& checks, ImFont* regular, ImFont* strong, float scale)
	{
		Design::BindTextFonts(regular, strong);
		auto& io = ImGui::GetIO(); const auto previousDisplay = io.DisplaySize;
		auto* context = ImGui::GetCurrentContext();
		const auto previousCallback = context->ErrorCallback;
		void* previousUserData = context->ErrorCallbackUserData;
		const bool previousAssert = io.ConfigErrorRecoveryEnableAssert, previousTooltip = io.ConfigErrorRecoveryEnableTooltip;
		std::vector<std::string> errors;
		context->ErrorCallbackUserData = &errors;
		context->ErrorCallback = [](ImGuiContext* ctx, void* data, const char* message) {
			static_cast<std::vector<std::string>*>(data)->emplace_back(message);
			std::cerr << "[CopyButtonLastItemError] window=" << (ctx->CurrentWindow ? ctx->CurrentWindow->Name : "NULL")
				<< " message=" << message << '\n';
		};
		const std::string label = IA(I18nKey.Operate.Copy);
		int frames = 0, clipped = 0, scrolled = 0, exactWidth = 0, narrowWidth = 0;
		for (int kind : { 1, 0, 2, 3 }) for (int widthCase = 0; widthCase < 3; ++widthCase)
		for (float outerIndent : { 0.0F, 16.0F }) for (int pass = 0; pass < 4; ++pass)
		{
			io.DisplaySize = { 900 * scale, 600 * scale }; io.DeltaTime = 1.0F / 60;
			io.AddMousePosEvent(-100, -100); io.AddMouseButtonEvent(0, false);
			ImGui::NewFrame();
			ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 8 * scale, 8 * scale });
			ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, { 4 * scale, 7.5F * scale });
			const float naturalWidth = Design::Pixels(Design::ButtonWidth(label.c_str()));
			const float width = widthCase == 0 ? 320 * scale : widthCase == 1 ? naturalWidth : naturalWidth * .5F;
			ImGui::SetNextWindowPos({ 0, 0 });
			ImGui::SetNextWindowSize({ kind == 3 ? width + (outerIndent + 16) * scale : 640 * scale, 400 * scale });
			ImGui::Begin("##copy-last-item-root", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
			ImGui::PushID(kind * 100 + widthCase * 10 + static_cast<int>(outerIndent));
			if (kind != 3)
			{
				ImGui::SetNextWindowScroll({ 0, kind == 1 ? 200 * scale : 0 });
				ImGui::BeginChild("##setting-page-content", { width + (outerIndent + 16) * scale, kind == 0 ? 0 : 100 * scale },
					ImGuiChildFlags_AlwaysUseWindowPadding | (kind == 0 ? ImGuiChildFlags_AutoResizeY : 0), ImGuiWindowFlags_NoScrollbar);
			}
			auto* host = ImGui::GetCurrentWindow();
			if (outerIndent > 0) ImGui::Indent(outerIndent * scale);
			if (kind == 1 || kind == 2) ImGui::Dummy({ 0, 220 * scale });
			const ImVec2 origin = ImGui::GetCursorScreenPos();
			const float available = ImGui::GetContentRegionAvail().x;
			ImGui::PushID("tail-copy"); const ImGuiID expectedId = ImGui::GetID(label.c_str()); ImGui::PopID();
			Design::CopyButton("tail-copy", label.c_str(), "完整中文诊断\n最后一项立即结束窗口");
			if (!host->SkipItems)
			{
				const auto button = GImGui->LastItemData.Rect;
				checks.Expect(ImGui::GetItemID() == expectedId && Near(button.GetHeight(), Design::Pixels(Design::ControlHeight), 1),
					"last-item copy preserves the real standard button ID and size");
				checks.Expect(Near(button.Max.x, origin.x + available, 1) && Near(ImGui::GetCursorScreenPos().x, origin.x, .01F),
					"last-item copy aligns right and restores normal or outer-indented left origin");
				checks.Expect(Near(ImGui::GetCursorScreenPos().y,
					ImTrunc(origin.y + button.GetHeight() + ImGui::GetStyle().ItemSpacing.y), .01F),
					"last-item copy advances by one standard button and one native item spacing");
				clipped += !button.Overlaps(host->InnerClipRect); scrolled += host->Scroll.y > 0;
				exactWidth += Near(available, naturalWidth, .01F); narrowWidth += available < naturalWidth - 1;
			}
			if (outerIndent > 0) ImGui::Unindent(outerIndent * scale);
			// CopyButton是真正末项；此后不提交Dummy、标题或其他item来掩盖未登记的尾部位置。
			if (kind != 3) ImGui::EndChild();
			ImGui::PopID(); ImGui::End();
			checks.Expect(context->ErrorCountCurrentFrame == 0 && errors.empty(),
				"copy as the last child/root item closes through real ImGui EndChild/End without errors");
			ImGui::PopStyleVar(2); ImGui::Render(); CheckDrawData(checks); ++frames;
		}
		checks.Expect(clipped > 0 && scrolled > 0 && exactWidth > 0 && narrowWidth > 0,
			"last-item copy covers clipped/scrolled children and exact/narrow control widths");
		checks.Expect(io.ConfigErrorRecoveryEnableAssert == previousAssert && io.ConfigErrorRecoveryEnableTooltip == previousTooltip,
			"last-item regression leaves native assertion and tooltip diagnostics enabled as configured");
		context->ErrorCallback = previousCallback; context->ErrorCallbackUserData = previousUserData;
		io.DisplaySize = previousDisplay;
		std::cout << "[CopyButtonWindowEnd] scale=" << scale << " frames=" << frames << " errors=" << errors.size() << '\n';
	}

	void CheckDiagnosticCopyButtons(Checks& checks, ImFont* regular, ImFont* strong, float scale)
	{
		CheckCopyButtonAtWindowEnd(checks, regular, strong, scale);
		ClipboardProbe clipboard;
		Design::BindTextFonts(regular, strong);
		auto& io = ImGui::GetIO();
		const auto previousDisplay = io.DisplaySize;
		const bool previousTrickle = io.ConfigInputTrickleEventQueue, previousDark = Design::IsDarkMode();
		io.ConfigInputTrickleEventQueue = false;
		const ImVec2 outside(-100, -100);
		const std::string label = IA(I18nKey.Operate.Copy);
		const char* ids[]{ "##copy-canvas-information", "##copy-display-edid" };
		int frames = 0;
		for (bool dark : { false, true }) for (float width : { 260.0F, 640.0F })
		{
			Design::ApplyPalette(dark);
			std::array<std::string, 2> text{
				"画布初始化信息\n设备：硬件GPU\n交换链：DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL\n输入：RealTimeStylus",
				"EDID (Extended Display Identification Data)\n活动拓扑：扩展 | 监视器数量：4" };
			for (int line = 1; line <= 18; ++line)
				text[0] += "\n中文长行诊断 " + std::to_string(line) + "：保持当前帧的完整缓存文本，不截断为屏幕可见部分。";
			for (int monitor = 1; monitor <= 4; ++monitor)
				text[1] += "\n\n显示器 " + std::to_string(monitor)
					+ "：中文显示器完整名称 | DPI (X/Y): 192 × 192 | EDID 已解析，物理尺寸与原始状态全部保留。";
			struct Frame
			{
				std::array<ImRect, 2> card{}, button{};
				std::array<ImGuiID, 2> id{};
				ImRect clip;
				float scroll = 0;
			};
			auto draw = [&](ImVec2 mouse, bool down, float scroll)
			{
				io.DisplaySize = { (width + 32) * scale, 400 * scale }; io.DeltaTime = 1.0F / 60;
				io.AddMousePosEvent(mouse.x, mouse.y); io.AddMouseButtonEvent(0, down);
				ImGui::NewFrame();
				ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(io.DisplaySize);
				ImGui::SetNextWindowScroll({ 0, scroll });
				ImGui::Begin("##diagnostic-copy-buttons", nullptr, ImGuiWindowFlags_NoDecoration
					| ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove);
				Frame frame; auto* page = ImGui::GetCurrentWindow();
				frame.scroll = page->Scroll.y; frame.clip = page->InnerClipRect;
				for (int block = 0; block < 2; ++block)
				{
					// 卡片各自隔离；复制按钮放在相同父作用域，检验helper的id参数本身有效。
					ImGui::PushID(block); Design::RenderEdidCard(text[block].c_str());
					frame.card[block] = GImGui->LastItemData.Rect; ImGui::PopID();
					const ImVec2 origin = ImGui::GetCursorScreenPos();
					const float right = origin.x + ImGui::GetContentRegionAvail().x;
					const float expectedWidth = (std::min)(ImGui::GetContentRegionAvail().x, Design::Pixels(Design::ButtonWidth(label.c_str())));
					Design::CopyButton(ids[block], label.c_str(), text[block].c_str());
					frame.button[block] = GImGui->LastItemData.Rect; frame.id[block] = ImGui::GetItemID();
					checks.Expect(Near(frame.button[block].GetWidth(), expectedWidth, 1)
						&& Near(frame.button[block].GetHeight(), Design::Pixels(Design::ControlHeight), 1)
						&& Near(frame.button[block].Max.x, right, 1) && frame.button[block].Min.y >= frame.card[block].Max.y,
						"diagnostic copy is a standard 32 DIP button below its block and aligned to its right edge");
					checks.Expect(Near(ImGui::GetCursorScreenPos().x, origin.x, .01F),
						"copy helper restores the original left cursor without rewinding vertical layout");
					Design::Text("后续标题", ImFluentTextStyle_BodyStrong);
					checks.Expect(Near(GImGui->LastItemData.Rect.Min.x, origin.x, .01F)
						&& GImGui->LastItemData.Rect.Min.y >= frame.button[block].Max.y,
						"the following title remains left aligned and below the copy button");
				}
				checks.Expect(frame.id[0] && frame.id[1] && frame.id[0] != frame.id[1],
					"same-label diagnostic copy buttons have independent identities");
				ImGui::Dummy({ 0, 200 * scale });
				ImGui::End(); ImGui::Render(); CheckDrawData(checks); ++frames;
				return frame;
			};
			auto frame = draw(outside, false, 0);
			for (int warm = 0; warm < 3; ++warm) frame = draw(outside, false, 0);
			auto copy = [&](int block)
			{
				const float scroll = (std::max)(0.0F, frame.scroll + frame.button[block].Min.y - 80 * scale);
				for (int warm = 0; warm < 3; ++warm) frame = draw(outside, false, scroll);
				const ImVec2 point = frame.button[block].GetCenter();
				checks.Expect(frame.clip.Contains(point) && frame.card[block].Min.y < frame.clip.Min.y,
					"copy remains usable while the beginning of a long diagnostic block is outside the viewport");
				const auto before = clipboard.values.size();
				frame = draw(point, false, scroll); frame = draw(point, true, scroll); frame = draw(point, false, scroll);
				checks.Expect(clipboard.values.size() == before + 1 && clipboard.values.back() == text[block],
					"real standard-button click copies the entire current UTF-8 diagnostic string through the fake clipboard");
			};
			copy(0); copy(1);
			text[0] += "\n当前帧新增中文诊断：复制更新后的完整内容。";
			frame = draw(outside, false, frame.scroll); copy(0);
		}
		io.DisplaySize = previousDisplay; io.ConfigInputTrickleEventQueue = previousTrickle;
		Design::ApplyPalette(previousDark);
		std::cout << "[DiagnosticCopyButtons] scale=" << scale << " frames=" << frames << '\n';
	}

	// 性能看板展开区：任何语言、宽度下进度条与文字都不重叠，几何纠正行的条右端和百分比与上面各行对齐。
	void CheckPerformanceDashboard(Checks& checks, ImFont* regular, ImFont* strong, ImFont* icons, float scale)
	{
		using namespace Inkeys::Drawing::Draw3::DevicePerformance;
		using Preview = Design::PerformanceDashboardPreview;
		Design::BindTextFonts(regular, strong); ImFluent::SetIconFont(icons);
		auto& io = ImGui::GetIO();
		const auto oldSize = io.DisplaySize; const bool oldTrickle = io.ConfigInputTrickleEventQueue;
		io.ConfigInputTrickleEventQueue = false;
		Design::ApplyPalette(false);
		const auto& palette = Design::GetPalette();
		const ImU32 track = (palette.textSecondary & ~IM_COL32_A_MASK) | (40u << IM_COL32_A_SHIFT);
		struct Frame { std::vector<ImRect> tracks, texts; ImRect card; };
		const auto draw = [&](const Report& report, float width, ImVec2 mouse, bool down)
		{
			io.DisplaySize = { (width + 32) * scale, 900 * scale };
			io.AddMousePosEvent(mouse.x, mouse.y); io.AddMouseButtonEvent(0, down);
			ImGui::NewFrame(); Design::ConfigureRowAnimations(0, false, 1);
			ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(io.DisplaySize);
			ImGui::Begin("##performance-dashboard-cpu", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
			ImFluent::PushFont(ImFluentTextStyle_Body);
			const auto* list = ImGui::GetWindowDrawList();
			const int first = list->VtxBuffer.Size;
			Design::PerformanceDashboardInput input; input.report = &report; input.animationsEnabled = false;
			(void)Design::RenderPerformanceDashboard(input);
			Frame frame;
			const auto& vertices = list->VtxBuffer;
			frame.card = { { FLT_MAX, FLT_MAX }, { -FLT_MAX, -FLT_MAX } };
			const ImVec2 white = ImGui::GetFontTexUvWhitePixel();
			const auto shape = [&](int i) { return vertices[i].uv.x == white.x && vertices[i].uv.y == white.y; };
			for (int i = first; i < vertices.Size && shape(i); ++i) frame.card.Add(vertices[i].pos);
			// 细线用的是图集里的线条纹理，不在白点上；按描边颜色排除，免得当成文字。
			const ImU32 stroke = palette.stroke & ~IM_COL32_A_MASK;
			for (int i = first; i < vertices.Size;)
			{
				if (!shape(i) && (vertices[i].col & ~IM_COL32_A_MASK) == stroke && vertices[i].col != palette.textPrimary) ++i;
				else if (!shape(i))
				{
					// 字形每四个顶点一组。
					ImRect glyph{ { FLT_MAX, FLT_MAX }, { -FLT_MAX, -FLT_MAX } };
					for (int corner = 0; corner < 4 && i < vertices.Size; ++corner) glyph.Add(vertices[i++].pos);
					frame.texts.push_back(glyph);
				}
				else if (vertices[i].col == track)
				{
					// 抗锯齿的外沿顶点颜色相同但 alpha 为 0，与实心部分一起构成连续的一段。
					ImRect bar{ { FLT_MAX, FLT_MAX }, { -FLT_MAX, -FLT_MAX } };
					const ImU32 rgb = track & ~IM_COL32_A_MASK;
					for (; i < vertices.Size && shape(i) && (vertices[i].col == track || vertices[i].col == rgb); ++i)
						if (vertices[i].col == track) bar.Add(vertices[i].pos);
					frame.tracks.push_back(bar);
				}
				else ++i;
			}
			ImFluent::PopFont(); ImGui::End(); ImGui::Render(); CheckDrawData(checks);
			return frame;
		};
		// 展开状态在看板内部保存：点一次右上角按钮切换。
		const auto toggle = [&](const Report& report, float width)
		{
			const auto card = draw(report, width, { -100, -100 }, false).card;
			const ImVec2 button(card.Max.x - 40 * scale, card.Min.y + 36 * scale);
			(void)draw(report, width, button, false); (void)draw(report, width, button, true);
			(void)draw(report, width, button, false);
		};
		const auto overlaps = [](const Frame& frame)
		{
			int count = 0;
			for (std::size_t i = 0; i < frame.texts.size(); ++i)
				for (const auto& bar : frame.tracks) count += frame.texts[i].Overlaps(bar) ? 1 : 0;
			for (std::size_t i = 0; i < frame.tracks.size(); ++i)
				for (std::size_t j = i + 1; j < frame.tracks.size(); ++j) count += frame.tracks[i].Overlaps(frame.tracks[j]) ? 1 : 0;
			return count;
		};
		toggle(Design::MakePerformanceDashboardPreview(Preview::Ample, 120), 900);
		for (const float width : { 480.0F, 640.0F, 900.0F })
			for (const auto preview : { Preview::Empty, Preview::Ample, Preview::Moderate, Preview::Overloaded, Preview::Previous })
			{
				Report report = Design::MakePerformanceDashboardPreview(preview, 120);
				(void)draw(report, width, { -100, -100 }, false);
				const Frame frame = draw(report, width, { -100, -100 }, false);
				checks.Expect(!frame.texts.empty() && overlaps(frame) == 0, "dashboard bars never overlap text or each other");
				for (const auto& text : frame.texts)
					if (text.Max.x > frame.card.Max.x || text.Min.x < frame.card.Min.x) { checks.Expect(false, "dashboard text stays inside its card"); break; }
				if (preview == Preview::Empty) checks.Expect(frame.tracks.empty(), "an empty report draws no bars");
				if (preview != Preview::Ample || width < 640) continue;
				checks.Expect(frame.tracks.size() == kDimensionCount + 2, "every dimension has one bar and geometry has two");
				if (frame.tracks.size() != kDimensionCount + 2) continue;
				const ImRect& reference = frame.tracks[0];
				const ImRect& lift = frame.tracks[kDimensionCount];
				const ImRect& compute = frame.tracks[kDimensionCount + 1];
				checks.Expect(Near(lift.Min.x, reference.Min.x, 1) && Near(compute.Max.x, reference.Max.x, 1),
					"geometry bars share the outer edges of the rows above");
				checks.Expect(lift.GetWidth() < compute.GetWidth() && lift.Max.x < compute.Min.x, "the latency bar is the shorter one");
				// 紧跟条右侧的第一列文字是百分比：取百分比列内最右的字形右沿，与第一行比较。
				const auto percentRight = [&](const ImRect& bar)
				{
					float right = 0;
					for (const auto& text : frame.texts)
						if (text.GetCenter().y > bar.Min.y - 8 * scale && text.GetCenter().y < bar.Max.y + 8 * scale
							&& text.Min.x > bar.Max.x && text.Max.x <= reference.Max.x + 73 * scale) right = (std::max)(right, text.Max.x);
					return right;
				};
				checks.Expect(percentRight(compute) > 0 && Near(percentRight(compute), percentRight(reference), 1.5F * scale),
					"the geometry percentage lines up with the column above");
			}
		// 笔数已够但没有渲染帧：仍显示剩余次数，不能退回没有次数的旧提示。
		Report stalled; stalled.overallRemainingSamples = 0;
		Report one; one.overallRemainingSamples = 1;
		checks.Expect(draw(stalled, 900, { -100, -100 }, false).texts.size() == draw(one, 900, { -100, -100 }, false).texts.size(),
			"an unavailable overall figure always states how many more are needed");
		toggle(Design::MakePerformanceDashboardPreview(Preview::Ample, 120), 900); // 恢复收起
		io.DisplaySize = oldSize; io.ConfigInputTrickleEventQueue = oldTrickle;
	}

	void CheckCopyAndCardPolish(Checks& checks, ImFont* regular, ImFont* strong, float scale)
	{
		CheckDiagnosticCopyButtons(checks, regular, strong, scale);
		ClipboardProbe clipboard; Design::BindTextFonts(regular, strong);
		auto& io = ImGui::GetIO(); const auto display = io.DisplaySize;
		const bool oldTrickle = io.ConfigInputTrickleEventQueue, oldDark = Design::IsDarkMode();
		auto& style = ImGui::GetStyle(); const float shortDelay = style.HoverDelayShort, normalDelay = style.HoverDelayNormal, stationary = style.HoverStationaryDelay;
		style.HoverDelayShort = style.HoverDelayNormal = style.HoverStationaryDelay = 0; io.ConfigInputTrickleEventQueue = false;
		const ImVec2 outside(-100, -100);
		for (bool dark : { false, true })
		{
			Design::ApplyPalette(dark); ImRect qq, email;
			auto frame = [&](ImVec2 mouse, bool down, bool render = true) {
				io.DisplaySize = { 640 * scale, 480 * scale }; io.DeltaTime = 1.0F / 30;
				io.AddMousePosEvent(mouse.x, mouse.y); io.AddMouseButtonEvent(0, down);
				ImGui::NewFrame(); ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(io.DisplaySize);
				ImGui::Begin("##copy-tooltip-fixture", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
				ImGui::LogToBuffer();
				if (render)
				{
					ImGui::SetCursorScreenPos({ 40 * scale, 60 * scale });
					Design::CopyHyperlink("qq", "2685549821", "2685549821");
					if (mouse.x < 0) { qq = GImGui->LastItemData.Rect;
						checks.Expect(Near(qq.GetWidth(), Design::TextWidth("2685549821"), 1), "copy contact link uses the same Body text size as its QQ and community labels"); }
					ImGui::SetCursorScreenPos({ 40 * scale, 120 * scale });
					Design::CopyHyperlink("email", "alan-crl@foxmail.com", "alan-crl@foxmail.com");
					if (mouse.x < 0) email = GImGui->LastItemData.Rect;
				}
				const std::string tooltip = GImGui->LogBuffer.c_str(); ImGui::LogFinish();
				ImGui::End(); ImGui::Render(); CheckDrawData(checks); return tooltip;
			};
			for (int pass = 0; pass < 3; ++pass) frame(outside, false);
			auto center = [](const ImRect& r) { return ImVec2((r.Min.x + r.Max.x) * .5F, (r.Min.y + r.Max.y) * .5F); };
			const auto qqPoint = center(qq), emailPoint = center(email);
			const auto clickText = IA(I18nKey.SettingsUI.Design.ClickToCopy), successText = IA(I18nKey.SettingsUI.Design.Copied);
			frame(qqPoint, false); auto tip = frame(qqPoint, false);
			checks.Expect(tip.find(clickText) != std::string::npos, "real hover tooltip initially says click to copy");
			const auto count = clipboard.values.size(); frame(qqPoint, true); tip = frame(qqPoint, false);
			checks.Expect(clipboard.values.size() == count + 1 && clipboard.values.back() == "2685549821"
				&& tip.find(successText) != std::string::npos, "mouse click copies exact QQ and changes real tooltip to copied");
			for (int pass = 0; pass < 3; ++pass) checks.Expect(frame(qqPoint, false).find(successText) != std::string::npos,
				"copy success remains visible for the current continuous hover");
			frame(outside, false); frame(qqPoint, false);
			checks.Expect(frame(qqPoint, false).find(clickText) != std::string::npos, "leaving then re-entering restores click-to-copy tooltip");
			frame(emailPoint, false); frame(emailPoint, true); tip = frame(emailPoint, false);
			checks.Expect(!clipboard.values.empty() && clipboard.values.back() == "alan-crl@foxmail.com" && tip.find(successText) != std::string::npos,
				"email copy uses its own contents and hover success state");
			GImGui->HoveredId = GImGui->HoveredIdPreviousFrame = 0;
			checks.Expect(frame(emailPoint, false).find(clickText) != std::string::npos, "native frameless hide input reset clears the prior success hover");
			for (int pass = 0; pass < 3; ++pass) frame(outside, false, false);
			frame(emailPoint, false);
			checks.Expect(frame(emailPoint, false).find(clickText) != std::string::npos, "links returning after missing frames do not retain a stale success tooltip");

			// 比较实际描边mesh的纹理行与边界，不只比较两个颜色常量。
			for (int pass = 0; pass < 3; ++pass)
			{
				io.AddMousePosEvent(-100, -100); io.AddMouseButtonEvent(0, false); ImGui::NewFrame();
				ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(io.DisplaySize);
				ImGui::Begin("##card-stroke-fixture", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
				ImDrawList* rowDraw = ImGui::GetWindowDrawList(); const auto rowOrigin = ImGui::GetCursorScreenPos();
				const int first = rowDraw->VtxBuffer.Size;
				Design::SettingRow("##surface-row", "", nullptr, nullptr, 16, 96, [](const auto&) {});
				const int last = rowDraw->VtxBuffer.Size;
				ImGui::SetNextWindowSizeConstraints({ 0, 128 * scale }, { FLT_MAX, 128 * scale });
				Design::BeginCard("##surface-card", { 0, 128 * scale }); auto* card = ImGui::GetCurrentWindow();
				ImGui::Dummy({ 1, 32 * scale }); Design::EndCard();
				auto signature = [&](ImDrawList* list, int begin, int end, float top) {
					std::vector<ImVec2> uv; float minY = FLT_MAX;
					for (int i = begin; i < end; ++i) if (list->VtxBuffer[i].col == Design::Stroke)
					{
						const auto& v = list->VtxBuffer[i]; minY = (std::min)(minY, v.pos.y - top);
						if (std::none_of(uv.begin(), uv.end(), [&](ImVec2 p) { return p.x == v.uv.x && p.y == v.uv.y; })) uv.push_back(v.uv);
					}
					std::sort(uv.begin(), uv.end(), [](ImVec2 a, ImVec2 b) { return a.x == b.x ? a.y < b.y : a.x < b.x; });
					return std::pair{ minY, uv };
				};
				const auto a = signature(rowDraw, first, last, rowOrigin.y), b = signature(card->DrawList, 0, card->DrawList->VtxBuffer.Size, card->Pos.y);
				bool sameUv = a.second.size() == b.second.size() && !a.second.empty();
				for (size_t i = 0; sameUv && i < a.second.size(); ++i) sameUv &= a.second[i].x == b.second[i].x && a.second[i].y == b.second[i].y;
				checks.Expect(sameUv && Near(a.first, b.first, .2F), "Row, sponsor and EDID shared Card surfaces use the same physical stroke mesh and color at this DPI");
				ImGui::End(); ImGui::Render(); CheckDrawData(checks);
			}
		}
		io.DisplaySize = display; io.ConfigInputTrickleEventQueue = oldTrickle;
		style.HoverDelayShort = shortDelay; style.HoverDelayNormal = normalDelay; style.HoverStationaryDelay = stationary; Design::ApplyPalette(oldDark);
	}

	void CheckAnimatedColorEndpoints(Checks& checks, ImFont* regular, float scale)
	{
		auto& io = ImGui::GetIO();
		const auto previousDisplay = io.DisplaySize;
		const float previousDelta = io.DeltaTime;
		const bool previousTrickle = io.ConfigInputTrickleEventQueue, previousDark = Design::IsDarkMode();
		io.DisplaySize = { 600 * scale, 300 * scale }; io.ConfigInputTrickleEventQueue = false;
		ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_Body, regular, Design::BodyText.size);
		const ImVec2 outside(-100, -100);
		int frames = 0, caseId = 0;
		for (auto backdrop : { BackdropMode::Solid, BackdropMode::Acrylic })
		for (bool dark : { false, true }) for (int hz : { 30, 60, 120, 240 })
		{
			Design::ApplyPalette(dark, backdrop); io.DeltaTime = 1.0F / hz; ++caseId;
			std::array<ImRect, 3> bounds{};
			std::array<int, 3> activations{};
			auto draw = [&](ImVec2 mouse, bool down, bool submit = true, bool transparentButton = false) {
				io.AddMousePosEvent(mouse.x, mouse.y); io.AddMouseButtonEvent(0, down);
				ImGui::NewFrame(); ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(io.DisplaySize);
				ImGui::Begin("##animated-color-endpoints", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
				ImGui::PushID(caseId);
				auto* list = ImGui::GetWindowDrawList();
				std::array<int, 3> first{}, last{};
				if (submit) for (int kind = 0; kind < 3; ++kind)
				{
					ImGui::SetCursorScreenPos({ 20 * scale, (20 + kind * 64) * scale });
					first[kind] = list->VtxBuffer.Size;
					bool pressed = false;
					if (kind < 2) pressed = ImFluent::NavItemEx(kind ? "selected" : "idle", "Navigation", kind == 1, nullptr, false);
					else
					{
						if (transparentButton)
						{
							ImFluent::PushStyleColor(ImFluentCol_ControlFillDefault, IM_COL32(0, 0, 0, 0));
							ImFluent::PushStyleColor(ImFluentCol_ControlFillSecondary, IM_COL32(255, 255, 255, 179));
						}
						pressed = ImFluent::Button("Button", { 240 * scale, 32 * scale });
						if (transparentButton) ImFluent::PopStyleColor(2);
					}
					activations[kind] += pressed ? 1 : 0;
					bounds[kind] = GImGui->LastItemData.Rect; last[kind] = list->VtxBuffer.Size;
				}
				ImGui::PopID(); ImGui::End(); ImGui::Render(); ++frames;
				std::array<FlatSample, 3> result{};
				if (submit) for (int kind = 0; kind < 3; ++kind)
					result[kind] = SampleFlatDrawData({ bounds[kind].Min.x + bounds[kind].GetWidth() * .62F + .37F,
						bounds[kind].Min.y + 4.61F * scale }, list, first[kind], last[kind], Design::AppBase);
				return result;
			};
			auto frame = draw(outside, false); frame = draw(outside, false);
			const auto nav = bounds[0].GetCenter(), button = bounds[2].GetCenter();
			const int settleFrames = static_cast<int>(std::ceil(.8F * hz));
			for (int pass = 0; pass < settleFrames; ++pass) frame = draw(nav, false);
			const auto hover = ImFluent::GetColorU32(ImFluentCol_SubtleFillSecondary);
			checks.Expect(frame[0].fill == hover && frame[1].fill == hover,
				"real navigation hover and persistent selection reach exact theme fill endpoints at every frame rate");
			draw(nav, true); frame = draw(nav, false);
			for (int pass = 0; pass < settleFrames; ++pass) frame = draw(outside, false);
			checks.Expect((frame[0].fill & IM_COL32_A_MASK) == 0 && frame[1].fill == hover && activations[0] == 1,
				"hover/press/release then leave removes every alpha unit from unselected navigation without clearing selection");
			if ((frame[0].fill & IM_COL32_A_MASK) != 0) std::cerr << "[ColorEndpoint] hz=" << hz << " dark=" << dark
				<< " backdrop=" << static_cast<int>(backdrop) << " residual-alpha=" << (frame[0].fill >> IM_COL32_A_SHIFT) << '\n';
			for (int pass = 0; pass < settleFrames; ++pass) frame = draw(button, false);
			checks.Expect(frame[2].fill == ImFluent::GetColorU32(ImFluentCol_ControlFillSecondary),
				"ordinary button sharing the color animator reaches its exact hover endpoint");
			for (int pass = 0; pass < settleFrames; ++pass) frame = draw(outside, false);
			checks.Expect(frame[2].fill == ImFluent::GetColorU32(ImFluentCol_ControlFillDefault),
				"ordinary button sharing the color animator returns to its exact default endpoint");
			// 中途反向后仍到达端点；缺席后重提不能继承旧的半透明尾帧。
			draw(nav, false); draw(outside, false); draw(nav, true); draw(outside, false);
			for (int pass = 0; pass < settleFrames; ++pass) frame = draw(outside, false);
			checks.Expect((frame[0].fill & IM_COL32_A_MASK) == 0, "rapidly reversed navigation color still reaches the transparent endpoint");
			draw(nav, false); draw(outside, false, false); frame = draw(outside, false);
			checks.Expect((frame[0].fill & IM_COL32_A_MASK) == 0, "navigation reappearing after a missing frame resets directly to its real target");
			// 使用真实按钮验证透明黑到浅色的可见中间帧，防止端点修复回退为普通RGBA插值。
			for (int pass = 0; pass < settleFrames; ++pass) frame = draw(outside, false, true, true);
			frame = draw(button, false, true, true);
			checks.Expect((frame[2].fill & IM_COL32_A_MASK) != 0 && (frame[2].fill & ~IM_COL32_A_MASK) == (IM_COL32_WHITE & ~IM_COL32_A_MASK),
				"transparent-to-light button interpolation keeps visible RGB white instead of darkening the alpha ramp");
		}
		io.DisplaySize = previousDisplay; io.DeltaTime = previousDelta; io.ConfigInputTrickleEventQueue = previousTrickle;
		Design::ApplyPalette(previousDark);
		std::cout << "[ColorEndpoint] scale=" << scale << " cases=" << caseId << " frames=" << frames << '\n';
	}

	void CheckAnimatedColors(Checks& checks, ImFont* regular, float scale)
	{
		struct Capture { ImDrawList* list = nullptr; int first = 0, last = 0; ImRect rect; };
		struct Frame { std::array<FlatSample, 5> sample{}; std::array<ImRect, 5> rect{};
			bool popup = false; ImGuiID popupId = 0; ImGuiWindow* popupWindow = nullptr; };
		std::array<int, 2> selected{ 0, 0 };
		std::array<int, 5> activations{};
		const char* options[]{ "First", "Second", "Third" };
		int frames = 0, samples = 0, violations = 0;
		std::array<int, 5> kindSamples{}, kindViolations{};
		std::array<float, 5> kindWorst{};
		float worst = 0.0F;
		auto& io = ImGui::GetIO();
		io.ConfigInputTrickleEventQueue = false;
		Design::ApplyPalette(false);
		ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_Body, regular, Design::BodyText.size);
		auto draw = [&](ImVec2 mouse, bool down, bool dark)
		{
			Design::ApplyPalette(dark);
			io.AddMousePosEvent(mouse.x, mouse.y);
			io.AddMouseButtonEvent(0, down);
			ImGui::NewFrame();
			ImGui::SetNextWindowPos(ImVec2(0, 0));
			ImGui::SetNextWindowSize(ImVec2(600 * scale, 440 * scale));
			ImGui::Begin("##hover-draw-data", nullptr, ImGuiWindowFlags_NoDecoration
				| ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove);
			std::array<Capture, 5> capture{};
			for (int kind = 0; kind < 4; ++kind)
			{
				ImGui::SetCursorScreenPos(ImVec2(20 * scale, (20 + 64 * kind) * scale));
				auto& item = capture[kind];
				item.list = ImGui::GetWindowDrawList(); item.first = item.list->VtxBuffer.Size;
				bool activated = false;
				if (kind == 0) activated = ImFluent::NavItemEx("hover-nav", "Navigation", false, nullptr, false);
				else if (kind == 1) activated = Design::Button("Hover button", ImVec2(240 * scale, 32 * scale));
				else
				{
					ImGui::SetNextItemWidth(240 * scale);
					activated = Design::ComboBox(kind == 2 ? "##hover-combo-a" : "##hover-combo-b",
						&selected[kind - 2], options, 3);
				}
				activations[kind] += activated ? 1 : 0;
				// Popup结束会恢复combo的LastItemData，主体范围仍由实际item提供。
				item.rect = ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
				item.last = item.list->VtxBuffer.Size;
			}
			Frame frame;
			if (!ImGui::GetCurrentContext()->OpenPopupStack.empty())
			{
				const auto& popup = ImGui::GetCurrentContext()->OpenPopupStack.back();
				frame.popupId = popup.PopupId; frame.popupWindow = popup.Window;
				if (popup.Window && popup.Window->Active && !popup.Window->Hidden)
				{
					frame.popup = true;
					auto& item = capture[4];
					item.list = popup.Window->DrawList;
					item.last = item.list->VtxBuffer.Size;
					const auto start = popup.Window->DC.CursorStartPos;
					const float row = 32 * scale + ImGui::GetStyle().ItemSpacing.y;
					item.rect = ImRect(ImVec2(start.x, start.y + row),
						ImVec2(popup.Window->WorkRect.Max.x, start.y + row + 32 * scale));
				}
			}
			ImGui::End();
			ImGui::Render();
			++frames;
			for (int kind = 0; kind < 5; ++kind)
			{
				const auto& item = capture[kind]; frame.rect[kind] = item.rect;
				if (!item.list) continue;
				const ImU32 background = kind == 4
					? ImGui::GetColorU32(ImGuiCol_PopupBg) : Design::AppBase;
				const auto point = ImVec2(item.rect.Min.x + item.rect.GetWidth() * 0.62F + 0.37F,
					item.rect.Min.y + 4.61F * scale);
				frame.sample[kind] = SampleFlatDrawData(point, item.list, item.first, item.last, background);
				if (kind == 4 && frame.sample[kind].fill == background) frame.sample[kind].fill = 0;
			}
			return frame;
		};
		auto target = [](int kind, int state)
		{
			return ImFluent::GetColorU32(kind == 0 || kind == 4
				? (state == 0 ? ImFluentCol_SubtleFillTransparent
					: state == 1 ? ImFluentCol_SubtleFillSecondary : ImFluentCol_SubtleFillTertiary)
				: (state == 0 ? ImFluentCol_ControlFillDefault
					: state == 1 ? ImFluentCol_ControlFillSecondary : ImFluentCol_ControlFillTertiary));
		};
		auto verify = [&](const Frame& previous, const Frame& current, int kind, int state)
		{
			if (kind == 4 && (!previous.popup || !current.popup)) return;
			const auto background = ImGui::ColorConvertU32ToFloat4(kind == 4
				? ImGui::GetColorU32(ImGuiCol_PopupBg) : Design::AppBase);
			const auto start = Composite(previous.sample[kind].fill, background);
			const auto end = Composite(target(kind, state), background);
			const auto visible = current.sample[kind].visible;
			checks.Expect(current.sample[kind].triangles > 0, "hover samples actual clipped DrawData flat triangles");
			auto component = [](ImVec4 color, int channel) { return channel == 0 ? color.x : channel == 1 ? color.y : color.z; };
			for (int channel = 0; channel < 3; ++channel)
			{
				const float lower = (std::min)(component(start, channel), component(end, channel));
				const float upper = (std::max)(component(start, channel), component(end, channel));
				const float excess = (std::max)(lower - component(visible, channel), component(visible, channel) - upper);
				worst = (std::max)(worst, excess);
				kindWorst[kind] = (std::max)(kindWorst[kind], excess);
				if (excess > 1.01F / 255.0F)
				{
					++kindViolations[kind];
					if (violations++ == 0) std::cerr << "[HoverDrawData] first failure kind=" << kind
						<< " frame=" << frames << " scale=" << scale << " visible=" << component(visible, channel)
						<< " endpoints=" << component(start, channel) << ',' << component(end, channel) << '\n';
				}
			}
			++samples; ++kindSamples[kind];
		};
		const ImVec2 outside(-100, -100);
		auto frame = draw(outside, false, false);
		frame = draw(outside, false, false);
		for (const bool dark : { false, true, false })
		{
			for (int kind = 0; kind < 3; ++kind)
			{
				const auto mouse = frame.rect[kind].GetCenter();
				// 首次进入、快速进出、按下/释放及同一session浅深切换。
				for (int step = 0; step < 28; ++step)
				{
					const bool hover = step < 8 || (step >= 10 && step < 24);
					const bool down = kind < 2 && step >= 18 && step < 21;
					const auto next = draw(hover ? mouse : outside, down, dark);
					verify(frame, next, kind, down ? 2 : hover ? 1 : 0);
					frame = next;
				}
			}
		}
		checks.Expect(activations[0] == 3 && activations[1] == 3 && activations[2] == 0,
			"animated navigation/button release once without editing an idle combo");
		ImGuiID firstPopupId = 0;
		ImGuiWindow* firstPopupWindow = nullptr;
		for (int owner : { 2, 2, 3 })
		{
			const auto pressedBody = draw(frame.rect[owner].GetCenter(), true, false);
			verify(frame, pressedBody, owner, 2); frame = pressedBody;
			const auto openBody = draw(outside, false, false);
			verify(frame, openBody, owner, 2); frame = openBody;
			frame = draw(outside, false, false);
			checks.Expect(frame.popup && selected[owner - 2] == 0, "actual combo popup opens without changing selection");
			if (!frame.popup) continue;
			if (!firstPopupId) { firstPopupId = frame.popupId; firstPopupWindow = frame.popupWindow; }
			if (owner == 3) checks.Expect(frame.popupId != firstPopupId && frame.popupWindow != firstPopupWindow,
				"combos with identical option labels retain distinct popup storage owners");
			const auto mouse = frame.rect[4].GetCenter();
			for (int step = 0; step < 18; ++step)
			{
				const bool hover = step < 8 || step >= 10;
				const auto next = draw(hover ? mouse : outside, false, step >= 12);
				verify(frame, next, 4, hover ? 1 : 0); frame = next;
			}
			// 点击外部走真实popup关闭路径，下一轮重开仍从透明端点启动。
			frame = draw(ImVec2(520 * scale, 400 * scale), true, false);
			frame = draw(outside, false, false);
			checks.Expect(!frame.popup && selected[owner - 2] == 0, "popup close/reopen preserves combo value");
		}
		const auto pressedBody = draw(frame.rect[3].GetCenter(), true, false);
		verify(frame, pressedBody, 3, 2); frame = pressedBody;
		const auto openBody = draw(outside, false, false);
		verify(frame, openBody, 3, 2); frame = openBody;
		frame = draw(outside, false, false);
		checks.Expect(frame.popup, "actual combo must open for the final selectable press/release case");
		if (frame.popup)
		{
			const auto mouse = frame.rect[4].GetCenter();
			const auto pressed = draw(mouse, true, false);
			verify(frame, pressed, 4, 2);
			frame = draw(mouse, false, false);
			checks.Expect(selected[1] == 1 && !frame.popup && activations[3] == 1,
				"popup selectable commits one value on release and closes its owning combo");
		}
		std::cout << "[HoverDrawData] scale=" << scale << " frames=" << frames << " samples=" << samples
			<< " violations=" << violations << " worst=" << worst << '\n';
		for (int kind : { 0, 1, 2, 3, 4 })
			std::cout << "[HoverDrawData] kind=" << kind << " samples=" << kindSamples[kind]
				<< " violations=" << kindViolations[kind] << " worst=" << kindWorst[kind] << '\n';
		checks.Expect(violations == 0, "animated visible fills stay within previous and target endpoints (1 LSB)");
		Design::ApplyPalette(false);
	}

	void CheckDrawData(Checks& checks)
	{
		const auto* data = ImGui::GetDrawData();
		checks.Expect(data && data->Valid && data->TotalVtxCount > 0 && data->TotalIdxCount > 0,
			"native controls produce non-empty DrawData without a window");
		if (!data) return;
		bool valid = true;
		for (const auto* list : data->CmdLists)
		{
			for (const auto& vertex : list->VtxBuffer)
				valid &= std::isfinite(vertex.pos.x) && std::isfinite(vertex.pos.y)
					&& std::isfinite(vertex.uv.x) && std::isfinite(vertex.uv.y);
			for (const auto& command : list->CmdBuffer)
			{
				valid &= std::isfinite(command.ClipRect.x) && std::isfinite(command.ClipRect.y)
					&& std::isfinite(command.ClipRect.z) && std::isfinite(command.ClipRect.w)
					&& command.ClipRect.z >= command.ClipRect.x
					&& command.ClipRect.w >= command.ClipRect.y
					&& command.IdxOffset + command.ElemCount <= static_cast<unsigned int>(list->IdxBuffer.Size);
				for (unsigned int index = command.IdxOffset;
					index < command.IdxOffset + command.ElemCount; ++index)
					valid &= command.VtxOffset + list->IdxBuffer[static_cast<int>(index)]
						< static_cast<unsigned int>(list->VtxBuffer.Size);
			}
		}
		checks.Expect(valid, "DrawData retains finite clip rectangles and valid indexed geometry");
		bool pixels = false;
		if (data->Textures)
			for (const auto* texture : *data->Textures)
				pixels |= texture->Pixels && texture->Width > 0 && texture->Height > 0;
		checks.Expect(pixels, "bundled fonts generate CPU atlas pixels");
	}

	void CheckCanvasPanInertia(Checks& checks, ImFont* regular, ImFont* strong, ImFont* icons,
		float scale, bool exerciseInput)
	{
		using namespace Design;
		using Inkeys::Drawing::Draw3::CanvasPanInertiaOptions;
		BindTextFonts(regular, strong); ImFluent::SetIconFont(icons);
		auto& io = ImGui::GetIO(); const auto oldFlags = io.ConfigFlags; const auto oldSize = io.DisplaySize;
		const bool oldTrickle = io.ConfigInputTrickleEventQueue;
		io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard; io.ConfigInputTrickleEventQueue = false;
		const ImVec2 outside(-100, -100);
		for (const bool dark : { false, true }) for (const float width : { 360.0F, 900.0F })
		{
			ApplyPalette(dark); CanvasPanInertiaOptions options;
			checks.Expect(options.Encode() == 29u, "pan inertia starts with mouse/tail off and other input types on");
			ImGuiWindow* page = nullptr; int masterChanges = 0; std::array<int, 5> deviceChanges{};
			struct Frame { CanvasPanInertiaEvents events; float height = 0; bool devices = false; };
			auto draw = [&](ImVec2 mouse, bool down) {
				io.DisplaySize = { (width + 32) * scale, 1200 * scale };
				io.AddMousePosEvent(mouse.x, mouse.y); io.AddMouseButtonEvent(0, down);
				ImGui::NewFrame(); ConfigureRowAnimations(0, false, 1);
				ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(io.DisplaySize);
				ImGui::Begin("##canvas-pan-inertia-cpu", nullptr,
					ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove);
				page = ImGui::GetCurrentWindow(); ImFluent::PushFont(ImFluentTextStyle_Body);
				Frame frame; frame.events = RenderCanvasPanInertia(options); frame.height = ImGui::GetCursorPosY();
				ImGui::PushID("##canvas-pan-inertia"); ImGui::PushID("##canvas-pan-devices");
				frame.devices = ImGui::GetStateStorage()->GetInt(ImGui::GetID("##description-frame"), -1) == ImGui::GetFrameCount();
				ImGui::PopID(); ImGui::PopID();
				masterChanges += frame.events.enabledChanged ? 1 : 0;
				for (int index = 0; index < 5; ++index) deviceChanges[index] += frame.events.devicesChanged[index] ? 1 : 0;
				ImFluent::PopFont(); ImGui::End(); ImGui::Render(); return frame;
			};
			auto focusRect = [&](int index) {
				ImGuiID id = ImHashStr("##canvas-pan-inertia", 0, page->ID);
				if (index < 0) id = ImHashStr("##toggle", 0, id);
				else {
					id = ImHashStr("##canvas-pan-devices", 0, id); id = ImHashData(&index, sizeof(index), id);
					id = ImHashStr("###inline-checkbox", 0, id);
				}
				ImGui::FocusWindow(page); ImGui::SetNavID(id, ImGuiNavLayer_Main, page->NavRootFocusScopeId, ImRect{});
				GImGui->NavCursorVisible = true; draw(outside, false);
				checks.Expect(GImGui->NavId == id && GImGui->NavIdIsAlive, "real inertia control registers its distinct navigation ID");
				return ImGui::WindowRectRelToAbs(page, page->NavRectRel[ImGuiNavLayer_Main]);
			};
			auto click = [&](const ImRect& rect) {
				const auto point = rect.GetCenter(); draw(point, false); draw(point, true);
				const auto result = draw(point, false); draw(outside, false); return result;
			};
			for (int pass = 0; pass < 3; ++pass)
				checks.Expect(!draw(outside, false).events.Changed(), "idle inertia row never emits preference writes");
			checks.Expect(draw(outside, false).devices, "master on exposes all five inline input types");
			std::array<ImRect, 5> choices;
			for (int index = 0; index < 5; ++index) choices[index] = focusRect(index);
			for (int index = 0; index < 5; ++index)
			{
				const auto& rect = choices[index];
				checks.Expect(rect.GetWidth() > 0 && rect.GetHeight() > 0 && rect.Min.x >= page->Pos.x
					&& rect.Max.x <= page->Pos.x + page->Size.x && rect.Min.y >= page->Pos.y
					&& rect.Max.y <= page->Pos.y + page->Size.y,
					"localized inertia checkbox and hit rectangle fit the page");
				for (int other = index + 1; other < 5; ++other)
					checks.Expect(!rect.Overlaps(choices[other]), "five inertia checkboxes have disjoint hit areas");
			}
			checks.Expect(width < 500 ? Near(choices[0].Min.x, choices[1].Min.x, 1) && choices[0].Max.y < choices[1].Min.y
				: Near(choices[0].Min.y, choices[1].Min.y, 1) && choices[0].Max.x < choices[1].Min.x,
				"inertia inline devices reflow from one column to two at the available width");
			const auto saved = options; const float expandedHeight = draw(outside, false).height;
			options.enabled = false; const auto hidden = draw(outside, false);
			checks.Expect(!hidden.devices && !hidden.events.Changed() && hidden.height < expandedHeight - scale
				&& (options.Encode() & ~1u) == (saved.Encode() & ~1u),
				"master off collapses inline choices without erasing device preferences");
			const auto hiddenClick = click(choices[0]);
			checks.Expect(!hiddenClick.events.Changed() && options.Encode() == (saved.Encode() & ~1u),
				"collapsed devices cannot be edited through their previous hit areas");
			options = saved; draw(outside, false); CheckDrawData(checks);
			if (!exerciseInput || dark || width < 500) continue;
			// 实际鼠标点击五项，事件和偏好必须一一对应，而不是只检查渲染数据。
			for (int index = 0; index < 5; ++index)
			{
				const auto before = options.Encode(); const auto clicked = click(focusRect(index));
				checks.Expect((before ^ options.Encode()) == (1u << (index + 1))
					&& clicked.events.devicesChanged[index] && deviceChanges[index] == 1 && !clicked.events.enabledChanged,
					"one device click changes only that preference and emits exactly one event");
				for (int other = 0; other < 5; ++other) if (other != index)
					checks.Expect(!clicked.events.devicesChanged[other], "device edit does not emit another input type event");
			}
			const auto preferences = options.Encode() & ~1u;
			click(focusRect(-1));
			checks.Expect(!options.enabled && masterChanges == 1 && (options.Encode() & ~1u) == preferences,
				"master click disables inertia and preserves all five selected preferences");
			const auto off = draw(outside, false); checks.Expect(!off.devices, "master click hides the inline region");
			click(focusRect(-1));
			checks.Expect(options.enabled && masterChanges == 2 && (options.Encode() & ~1u) == preferences
				&& draw(outside, false).devices, "re-enabling the master restores the original input choices");
		}
		io.ConfigFlags = oldFlags; io.ConfigInputTrickleEventQueue = oldTrickle; io.DisplaySize = oldSize;
	}

	void CheckSpeedEraserPage(Checks& checks, ImFont* regular, ImFont* strong, ImFont* icons,
		float scale, bool exerciseInput)
	{
		using namespace Design;
		BindTextFonts(regular, strong); ImFluent::SetIconFont(icons);
		auto& io = ImGui::GetIO(); const auto oldFlags = io.ConfigFlags;
		const bool oldTrickle = io.ConfigInputTrickleEventQueue; const auto oldSize = io.DisplaySize;
		io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard; io.ConfigInputTrickleEventQueue = false;
		const ImVec2 outside(-100, -100);
		for (const bool dark : { false, true }) for (const float width : { 360.0F, 900.0F })
		{
			ApplyPalette(dark); NavigationState navigation;
			SpeedEraserDraft draft; draft.automaticEnabled = false; draft.penResponses = { 1, 2 };
			struct Frame { SpeedEraserEvents events; std::array<bool, 2> response{};
				bool automatic = false, sensitivity = false, area = false, warning = false; int warningVertices = 0; float fineSpace = 0; };
			ImGuiWindow* page = nullptr; ImGuiWindow* devices = nullptr;
			std::array<int, 5> enabledChanges{}; std::array<int, 2> responseChanges{};
			int automaticChanges = 0, sensitivityChanges = 0, areaChanges = 0, backEvents = 0;
			auto noEdits = [](const SpeedEraserEvents& events) {
				return !events.back && !events.automaticChanged && !events.sensitivityChanged && !events.touchAreaChanged
					&& std::none_of(events.enabledChanged.begin(), events.enabledChanged.end(), [](bool value) { return value; })
					&& std::none_of(events.penResponseChanged.begin(), events.penResponseChanged.end(), [](bool value) { return value; });
			};
			auto draw = [&](ImVec2 mouse, bool down) {
				io.DisplaySize = { (width + 32) * scale, 2600 * scale };
				io.AddMousePosEvent(mouse.x, mouse.y); io.AddMouseButtonEvent(0, down);
				ImGui::NewFrame(); BeginDragScrolling(navigation); ConfigureRowAnimations(0, false, 1);
				ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(io.DisplaySize);
				ImGui::Begin("##speed-eraser-page-cpu", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
				page = ImGui::GetCurrentWindow(); ImFluent::PushFont(ImFluentTextStyle_Body);
				Frame frame; frame.events = RenderSpeedEraser(draft);
				auto rowSeen = [&](const char* id) {
					ImGui::PushID(id); const auto stamp = ImGui::GetID("##description-frame"); ImGui::PopID();
					return ImGui::GetStateStorage()->GetInt(stamp, -1) == ImGui::GetFrameCount();
				};
				frame.automatic = rowSeen("##eraser-automatic"); frame.sensitivity = rowSeen("##eraser-sensitivity");
				frame.area = rowSeen("##eraser-touch-area"); frame.warning = rowSeen("##speed-eraser-size-warning");
				for (int index = 0; index < 2; ++index) {
					ImGui::PushID(index + 3); frame.response[index] = rowSeen("##eraser-response"); ImGui::PopID();
					responseChanges[index] += frame.events.penResponseChanged[index] ? 1 : 0;
				}
				for (int index = 0; index < 5; ++index) enabledChanges[index] += frame.events.enabledChanged[index] ? 1 : 0;
				automaticChanges += frame.events.automaticChanged ? 1 : 0;
				sensitivityChanges += frame.events.sensitivityChanged ? 1 : 0;
				areaChanges += frame.events.touchAreaChanged ? 1 : 0; backEvents += frame.events.back ? 1 : 0;
				devices = nullptr;
				for (auto* candidate : GImGui->Windows)
					if (candidate->Active && candidate->ParentWindow == page && candidate->ChildId == page->GetID("##eraser-devices")) devices = candidate;
				if (devices) frame.fineSpace = ImGui::GetCursorScreenPos().y - (devices->Pos.y + devices->Size.y);
				for (const auto& vertex : page->DrawList->VtxBuffer)
					if (vertex.col == GetPalette().notice[ImFluentInfoSeverity_Warning]) ++frame.warningVertices;
				ImFluent::PopFont(); ImGui::End(); ApplyDragScrolling(navigation); ImGui::Render();
				return frame;
			};
			auto controlId = [&](const char* row, const char* control, int entry = -1) {
				const ImGuiID seed = entry < 0 ? page->ID : page->GetID(entry);
				return ImHashStr(control, 0, ImHashStr(row, 0, seed));
			};
			auto focusRect = [&](ImGuiWindow* owner, ImGuiID id) {
				if (!owner) { checks.Expect(false, "speed eraser controls keep a live owner window"); return ImRect{}; }
				ImGui::FocusWindow(owner);
				ImGui::SetNavID(id, ImGuiNavLayer_Main, owner->NavRootFocusScopeId, ImRect{});
				GImGui->NavCursorVisible = true; draw(outside, false);
				checks.Expect(GImGui->NavId == id && GImGui->NavIdIsAlive, "actual speed eraser item registers navigation");
				return ImGui::WindowRectRelToAbs(owner, owner->NavRectRel[ImGuiNavLayer_Main]);
			};
			auto click = [&](const ImRect& rect) {
				const auto point = rect.GetCenter(); draw(point, false); draw(point, true);
				const auto result = draw(point, false); draw(outside, false); return result;
			};
			auto chord = [&](ImGuiKey key) {
				io.AddKeyEvent(key, true); draw(outside, false); io.AddKeyEvent(key, false); draw(outside, false);
			};
			for (int pass = 0; pass < 3; ++pass)
				checks.Expect(noEdits(draw(outside, false).events), "idle speed eraser page never dispatches configuration edits");
			checks.Expect(devices && devices->Active && devices->ScrollMax.y <= 1,
				"device choices are permanently expanded and fit without an inner scroll region");
			std::array<ImRect, 5> choices;
			for (int index = 0; index < 5; ++index)
				choices[index] = focusRect(devices, devices ? ImHashStr("###device", 0, devices->GetID(index)) : 0);
			if (devices) for (int index = 0; index < 5; ++index)
			{
				const auto& rect = choices[index];
				checks.Expect(rect.GetWidth() > 0 && rect.GetHeight() > 0 && rect.Min.x >= devices->Pos.x
					&& rect.Max.x <= devices->Pos.x + devices->Size.x && rect.Min.y >= devices->Pos.y
					&& rect.Max.y <= devices->Pos.y + devices->Size.y,
					"localized checkbox labels and their hit rectangles remain inside the shared device card");
				for (int other = index + 1; other < 5; ++other)
					checks.Expect(!rect.Overlaps(choices[other]), "all five device checkbox hit areas are disjoint");
			}
			checks.Expect(width < 500 ? Near(choices[0].Min.x, choices[1].Min.x, 1) && choices[0].Max.y < choices[1].Min.y
				: Near(choices[0].Min.y, choices[1].Min.y, 1) && choices[0].Max.x < choices[1].Min.x,
				"actual device card reflows from one column to two columns at the available width");
			const float hiddenFineSpace = draw(outside, false).fineSpace;
			for (const bool automatic : { false, true }) for (int mask = 0; mask < 8; ++mask)
			{
				draft.automaticEnabled = automatic; draft.enabled[2] = (mask & 4) != 0;
				draft.enabled[3] = (mask & 1) != 0; draft.enabled[4] = (mask & 2) != 0;
				draft.physicalSizeWarning = (mask & 1) != 0; const auto frame = draw(outside, false);
				checks.Expect(noEdits(frame.events) && frame.automatic && frame.sensitivity
					&& frame.area == (automatic && draft.enabled[2])
					&& frame.response[0] == (automatic && draft.enabled[3]) && frame.response[1] == (automatic && draft.enabled[4])
					&& draft.penResponses == std::array<int, 2>{ 1, 2 } && !draft.touchArea,
					"fine controls follow their enabled device and master switch without changing hidden preferences");
				checks.Expect(automatic && mask != 0 ? frame.fineSpace > hiddenFineSpace + scale
					: Near(frame.fineSpace, hiddenFineSpace, 1),
					"the complete fine-control section consumes no space when its three controls are hidden");
				checks.Expect(frame.warning == draft.physicalSizeWarning && (frame.warningVertices > 0) == draft.physicalSizeWarning,
					"real physical-size notice uses the warning surface independently of the master switch");
			}
			CheckDrawData(checks);
			if (!exerciseInput || dark || width < 500) continue;
			// 真正点击每一设备；总开关关闭时只能改所选偏好，不创建其他字段事件。
			draft.automaticEnabled = false; draft.enabled.fill(false); draw(outside, false);
			for (int index = 0; index < 5; ++index)
			{
				const auto before = draft.enabled;
				const auto result = click(focusRect(devices, ImHashStr("###device", 0, devices->GetID(index))));
				checks.Expect(draft.enabled[index] && result.events.enabledChanged[index] && enabledChanges[index] == 1,
					"each device remains editable while automatic erasing is disabled and emits exactly one event");
				for (int other = 0; other < 5; ++other) if (other != index)
					checks.Expect(draft.enabled[other] == before[other] && !result.events.enabledChanged[other],
						"a device click preserves the other four input preferences");
			}
			focusRect(page, controlId("##eraser-sensitivity", "##select"));
			chord(ImGuiKey_F4); chord(ImGuiKey_End); chord(ImGuiKey_Enter);
			checks.Expect(draft.sensitivity == 2 && sensitivityChanges == 1 && !draft.automaticEnabled,
				"shared low/medium/high sensitivity commits the high enum once while the master switch is off");
			checks.Expect(!draw(outside, false).area && !draft.touchArea && areaChanges == 0,
				"disabled automatic erasing hides contact-area assistance without editing its value");
			const auto preferences = draft.enabled;
			const auto masterOn = click(focusRect(page, controlId("##eraser-automatic", "##toggle")));
			checks.Expect(draft.automaticEnabled && automaticChanges == 1 && draft.enabled == preferences
				&& draft.sensitivity == 2 && !draft.touchArea && masterOn.area && masterOn.response[0] && masterOn.response[1],
				"master activation exposes the selected fine controls in the same frame and preserves preferences");
			click(focusRect(page, controlId("##eraser-touch-area", "##toggle")));
			checks.Expect(draft.touchArea && areaChanges == 1, "enabled touch contact-area assistance commits exactly one edit");
			const auto withoutTouch = click(focusRect(devices, ImHashStr("###device", 0, devices->GetID(2))));
			checks.Expect(!draft.enabled[2] && !withoutTouch.area && withoutTouch.response[0] && withoutTouch.response[1]
				&& draft.touchArea && areaChanges == 1 && !withoutTouch.events.touchAreaChanged,
				"unchecking touch immediately hides only its fine control and retains contact-area assistance");
			const auto withTouch = click(focusRect(devices, ImHashStr("###device", 0, devices->GetID(2))));
			checks.Expect(draft.enabled[2] && withTouch.area && draft.touchArea && enabledChanges[2] == 3 && areaChanges == 1,
				"rechecking touch restores its fine control with the saved value and no extra area edit");
			const auto savedResponses = draft.penResponses;
			const auto masterOff = click(focusRect(page, controlId("##eraser-automatic", "##toggle")));
			checks.Expect(!draft.automaticEnabled && !masterOff.area && !masterOff.response[0] && !masterOff.response[1]
				&& Near(masterOff.fineSpace, hiddenFineSpace, 1) && draft.enabled == preferences && draft.touchArea
				&& draft.penResponses == savedResponses && areaChanges == 1,
				"master deactivation removes the whole fine section immediately without clearing its saved choices");
			const auto restored = click(focusRect(page, controlId("##eraser-automatic", "##toggle")));
			checks.Expect(draft.automaticEnabled && automaticChanges == 3 && restored.area && restored.response[0] && restored.response[1]
				&& draft.touchArea && draft.penResponses == savedResponses,
				"reactivating automatic erasing restores all selected fine controls without resetting them");
			for (int pen = 0; pen < 2; ++pen)
			{
				focusRect(page, controlId("##eraser-response", "##select", pen + 3));
				chord(ImGuiKey_F4); chord(ImGuiKey_Home); chord(ImGuiKey_Enter);
				checks.Expect(draft.penResponses[pen] == 0 && responseChanges[pen] == 1,
					"supported pen selector can commit Automatic without changing the other pen entry");
			}
			draft.automaticPenSupported = false; draft.penResponses = { 2, 2 }; draw(outside, false);
			for (int pen = 0; pen < 2; ++pen)
			{
				focusRect(page, controlId("##eraser-response", "##select", pen + 3));
				chord(ImGuiKey_F4); chord(ImGuiKey_Home); chord(ImGuiKey_Enter);
				checks.Expect(draft.penResponses[pen] == 1 && responseChanges[pen] == 2,
					"Windows 7 first visible option maps to ScreenPen enum 1 instead of Automatic enum 0");
				focusRect(page, controlId("##eraser-response", "##select", pen + 3));
				chord(ImGuiKey_F4); chord(ImGuiKey_End); chord(ImGuiKey_Enter);
				checks.Expect(draft.penResponses[pen] == 2 && responseChanges[pen] == 3,
					"Windows 7 last visible option retains Tablet enum 2");
			}
			click(focusRect(devices, ImHashStr("###device", 0, devices->GetID(3))));
			const auto disabledTip = draw(outside, false);
			checks.Expect(!draft.enabled[3] && enabledChanges[3] == 2 && !disabledTip.response[0] && disabledTip.response[1]
				&& draft.penResponses == std::array<int, 2>{ 2, 2 },
				"unchecking pen tip hides only its calculation row and retains its stored calculation choice");
			const auto backRect = focusRect(page, controlId("##speed-eraser-back", "##icon"));
			click(backRect);
			checks.Expect(backEvents == 1 && backRect.Min.y <= page->Pos.y + page->WindowPadding.y + scale,
				"detail starts with the actual back arrow and returns one navigation event");
			checks.Expect(noEdits(draw(outside, false).events), "settled speed eraser controls produce no repeated edits");
		}
		io.ConfigFlags = oldFlags; io.ConfigInputTrickleEventQueue = oldTrickle; io.DisplaySize = oldSize;
		ApplyPalette(false);
	}

	void CheckPalmEraserPage(Checks& checks, ImFont* regular, ImFont* strong, ImFont* icons,
		float scale, bool exerciseInput)
	{
		using namespace Design;
		BindTextFonts(regular, strong); ImFluent::SetIconFont(icons);
		auto& io = ImGui::GetIO(); const auto oldFlags = io.ConfigFlags;
		const bool oldTrickle = io.ConfigInputTrickleEventQueue; const auto oldSize = io.DisplaySize;
		io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard; io.ConfigInputTrickleEventQueue = false;
		const ImVec2 outside(-100, -100);
		for (const bool dark : { false, true }) for (const float width : { 360.0F, 900.0F })
		{
			ApplyPalette(dark); NavigationState navigation; PalmEraserDraft draft;
			draft.referenceAreaPixels = 40000; draft.referenceAreaCm2 = 25;
			const auto& palmKeys = I18nKey.SettingsUI.Draw.Eraser.PalmEraser;
			auto physicalNote = [&](double cmWidth, double cmHeight, double pxWidth, double pxHeight) {
				return std::vformat(IA(palmKeys.ThresholdSizePhysical), std::make_format_args(cmWidth, cmHeight, pxWidth, pxHeight)); };
			auto pixelNote = [&](double pxWidth, double pxHeight) {
				return std::vformat(IA(palmKeys.ThresholdSizePixels), std::make_format_args(pxWidth, pxHeight)); };
			std::string expectedNote = physicalNote(5, 5, 200, 200);
			ImGuiWindow* page = nullptr; ImGuiWindow* tools = nullptr; ImGuiWindow* preview = nullptr; ImGuiWindow* shapes = nullptr;
			struct Frame { PalmEraserEvents events; bool enabled = false, window = false, threshold = false, parallel = false, warning = false;
				int warningVertices = 0, outlineVertices = 0; bool centerFilled = false, introduction = false, noteVisible = false, noteMatches = false; std::vector<ImRect> rectangles; std::string loggedText;
				ImRect warningBounds{ { FLT_MAX, FLT_MAX }, { -FLT_MAX, -FLT_MAX } }; };
			std::array<int, 7> toolEdits{}; int enabledEdits = 0, windowEdits = 0, thresholdEdits = 0, resetEvents = 0, parallelEdits = 0, backEvents = 0;
			auto noEdits = [](const PalmEraserEvents& events) {
				return !events.back && !events.enabledChanged && !events.recognitionWindowChanged && !events.thresholdChanged
					&& !events.thresholdReset && !events.parallelWritingChanged && !events.shapeChanged && !events.sizeModeChanged
					&& !events.sizeMultiplierChanged && !events.sizeMultiplierReset
					&& std::none_of(events.sizeMethodsChanged.begin(), events.sizeMethodsChanged.end(), [](bool value) { return value; })
					&& std::none_of(events.toolsChanged.begin(), events.toolsChanged.end(), [](bool value) { return value; });
			};
			auto draw = [&](ImVec2 mouse, bool down, bool captureText = false, bool animated = false) {
				io.DisplaySize = { (width + 32) * scale, 3200 * scale };
				io.AddMousePosEvent(mouse.x, mouse.y); io.AddMouseButtonEvent(0, down);
				ImGui::NewFrame(); BeginDragScrolling(navigation); ConfigureRowAnimations(animated ? .05F : 0, animated, 1);
				ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(io.DisplaySize);
				ImGui::Begin("##palm-eraser-page-cpu", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
				page = ImGui::GetCurrentWindow(); ImFluent::PushFont(ImFluentTextStyle_Body);
				if (captureText) ImGui::LogToBuffer();
				Frame frame; frame.events = RenderPalmEraser(draft);
				if (captureText) { frame.loggedText = GImGui->LogBuffer.c_str(); ImGui::LogFinish(); }
				auto rowSeen = [&](const char* id) {
					ImGui::PushID(id); const auto stamp = ImGui::GetID("##description-frame"); ImGui::PopID();
					return ImGui::GetStateStorage()->GetInt(stamp, -1) == ImGui::GetFrameCount();
				};
				frame.enabled = rowSeen("##palm-eraser-enabled"); frame.window = rowSeen("##palm-eraser-window");
				frame.threshold = rowSeen("##palm-eraser-threshold"); frame.parallel = rowSeen("##palm-eraser-parallel");
				frame.warning = rowSeen("##palm-eraser-size-warning");
				auto child = [&](ImGuiWindow* owner, const char* id) -> ImGuiWindow* {
					if (owner) for (auto* candidate : GImGui->Windows)
						if (candidate->Active && candidate->ParentWindow == owner && candidate->ChildId == owner->GetID(id)) return candidate;
					return nullptr;
				};
				tools = child(page, "##palm-eraser-tools"); preview = child(page, "##palm-eraser-preview");
				shapes = child(preview, "##palm-eraser-preview-shapes");
				frame.introduction = child(page, "##palm-eraser-introduction") != nullptr;
				// 从真实描边顶点恢复路径中心线，排除抗锯齿外沿，不把测试重算尺寸当作绘制证据。
				if (shapes)
				{
					auto* list = shapes->DrawList; const ImU32 rgb = GetPalette().accent & ~IM_COL32_A_MASK;
					int first = 0; while (first < list->VtxBuffer.Size && (list->VtxBuffer[first].col & ~IM_COL32_A_MASK) != rgb) ++first;
					int last = first; while (last < list->VtxBuffer.Size && (list->VtxBuffer[last].col & ~IM_COL32_A_MASK) == rgb) ++last;
					const bool textured = (list->Flags & ImDrawListFlags_AntiAliasedLinesUseTex) != 0;
					const int stride = textured ? 2 : 4;
					if (last - first >= stride * 4)
					{
						ImRect rect({ FLT_MAX, FLT_MAX }, { -FLT_MAX, -FLT_MAX });
						for (int index = first; index + stride <= last; index += stride)
						{
							const auto& one = list->VtxBuffer[index + (textured ? 0 : 1)].pos;
							const auto& two = list->VtxBuffer[index + (textured ? 1 : 2)].pos;
							rect.Add({ (one.x + two.x) * .5F, (one.y + two.y) * .5F });
						}
						rect.Expand(.5F); frame.rectangles.push_back(rect); frame.outlineVertices = last - first;
						for (const auto& command : list->CmdBuffer)
							for (unsigned index = command.IdxOffset; index + 2 < command.IdxOffset + command.ElemCount; index += 3)
							{
								const int one = static_cast<int>(command.VtxOffset + list->IdxBuffer[index]);
								const int two = static_cast<int>(command.VtxOffset + list->IdxBuffer[index + 1]);
								const int three = static_cast<int>(command.VtxOffset + list->IdxBuffer[index + 2]);
								if (one >= first && one < last && two >= first && two < last && three >= first && three < last)
									frame.centerFilled |= ImTriangleContainsPoint(list->VtxBuffer[one].pos, list->VtxBuffer[two].pos,
										list->VtxBuffer[three].pos, rect.GetCenter());

							}
					}
				}
				// 实心 i 最后绘制的竖线是 4 个 TextOnAccent 顶点，其后紧跟 Caption 正文，校验本帧期望提示的真实字形。
				const ImU32 infoMark = ImFluent::GetColorU32(ImFluentCol_TextOnAccentPrimary);
				std::vector<int> noteStarts;
				for (int index = 4; index < page->DrawList->VtxBuffer.Size; ++index)
				{
					const auto* vertex = &page->DrawList->VtxBuffer[index];
					if (vertex[-1].col == infoMark && vertex[-4].col == infoMark && vertex[0].col != infoMark)
						noteStarts.push_back(index);
				}
				ImFluent::PushFont(ImFluentTextStyle_Caption);
				auto textAt = [&](int start, const std::string& text) {
					for (const char* cursor = text.c_str(); *cursor;)
					{
						unsigned codepoint; cursor += ImTextCharFromUtf8(&codepoint, cursor, nullptr);
						const auto* glyph = ImGui::GetFontBaked()->FindGlyph(static_cast<ImWchar>(codepoint));
						if (!glyph || !glyph->Visible) continue;
						if (start + 3 >= page->DrawList->VtxBuffer.Size) return false;
						const auto& one = page->DrawList->VtxBuffer[start]; const auto& three = page->DrawList->VtxBuffer[start + 2];
						if (!(one.col == TextPrimary && three.col == TextPrimary && one.uv.x == glyph->U0 && one.uv.y == glyph->V0
							&& three.uv.x == glyph->U1 && three.uv.y == glyph->V1)) return false;
						start += 4;
					}
					return true;
				};
				// 手掌大小分组及其后的说明恒带 i；遇到粗细方式说明即停止，只检查其上方阈值与边擦边写的提示。
				const char* sizeNotes[]{ palmKeys.SizeModeDynamicNote, palmKeys.SizeModeFollowDefaultNote, palmKeys.SizeModeFixedNote };
				const auto sizeNote = IA(sizeNotes[std::clamp(draft.sizeMode, 0, 2)]);
				int noteStart = -1;
				for (const int start : noteStarts)
				{
					if (textAt(start, sizeNote)) break;
					if (noteStart < 0) noteStart = start;
				}
				frame.noteVisible = noteStart >= 0;
				frame.noteMatches = frame.noteVisible && !expectedNote.empty() && textAt(noteStart, expectedNote);
				ImFluent::PopFont();
				for (const auto& vertex : page->DrawList->VtxBuffer)
					if (vertex.col == GetPalette().notice[ImFluentInfoSeverity_Warning])
					{ ++frame.warningVertices; frame.warningBounds.Add(vertex.pos); }
				for (int index = 0; index < 7; ++index) toolEdits[index] += frame.events.toolsChanged[index] ? 1 : 0;
				enabledEdits += frame.events.enabledChanged ? 1 : 0; windowEdits += frame.events.recognitionWindowChanged ? 1 : 0;
				thresholdEdits += frame.events.thresholdChanged ? 1 : 0; resetEvents += frame.events.thresholdReset ? 1 : 0;
				parallelEdits += frame.events.parallelWritingChanged ? 1 : 0; backEvents += frame.events.back ? 1 : 0;
				ImFluent::PopFont(); ImGui::End(); ApplyDragScrolling(navigation); ImGui::Render();
				checks.Expect(GImGui->ErrorCountCurrentFrame == 0, "actual palm page completes without ImGui layout or stack errors");
				return frame;
			};
			auto checkCentered = [&](const Frame& frame) {
				if (shapes && frame.rectangles.size() == 1 && frame.rectangles[0].GetWidth() + 2 * Pixels(10) <= shapes->InnerRect.GetWidth())
					checks.Expect(Near(frame.rectangles[0].GetCenter().x, shapes->InnerRect.GetCenter().x, .05F),
						"the raw-pixel outline is horizontally centered whenever it fits the actual preview viewport");
			};
			auto controlId = [&](const char* row, const char* control) { return ImHashStr(control, 0, ImHashStr(row, 0, page->ID)); };
			auto focusRect = [&](ImGuiWindow* owner, ImGuiID id) {
				if (!owner) { checks.Expect(false, "palm eraser controls keep a live owner"); return ImRect{}; }
				ImGui::FocusWindow(owner); ImGui::SetNavID(id, ImGuiNavLayer_Main, owner->NavRootFocusScopeId, ImRect{});
				GImGui->NavCursorVisible = true; draw(outside, false);
				checks.Expect(GImGui->NavId == id && GImGui->NavIdIsAlive, "actual palm eraser item registers navigation");
				return ImGui::WindowRectRelToAbs(owner, owner->NavRectRel[ImGuiNavLayer_Main]);
			};
			auto clickAt = [&](ImVec2 point) {
				draw(point, false); draw(point, true); const auto frame = draw(point, false); draw(outside, false); return frame;
			};
			auto click = [&](const ImRect& rect) { return clickAt(rect.GetCenter()); };
			auto chord = [&](ImGuiKey key) { io.AddKeyEvent(key, true); draw(outside, false); io.AddKeyEvent(key, false); draw(outside, false); };
			Frame frame;
			for (int pass = 0; pass < 3; ++pass) { frame = draw(outside, false); checks.Expect(noEdits(frame.events), "idle palm page never dispatches edits"); }
			const auto logged = draw(outside, false, true);
			checks.Expect(logged.loggedText.find("150ms" + IA(I18nKey.SettingsUI.Design.RecommendedSuffix)) != std::string::npos,
				"real palm combo renders 150ms with the localized recommended suffix");
			checks.Expect(!draft.enabled && draft.recognitionWindowMs == 150 && draft.thresholdPercent == 100 && draft.parallelWriting
				&& std::all_of(draft.tools.begin(), draft.tools.end(), [](bool enabled) { return enabled; }),
				"palm UI defaults keep the recommended window, 100 percent, parallel writing and all seven tools");
			checks.Expect(frame.enabled && frame.window && frame.threshold && frame.parallel && tools && preview && shapes,
				"all palm preferences and preview are present while the master switch is disabled");
			checks.Expect(!frame.introduction, "palm detail removes the introduction card");
			checks.Expect(frame.noteVisible && frame.noteMatches, "trusted threshold note draws the standard i and current centimeters plus pixels");
			checkCentered(frame);
			checks.Expect(frame.rectangles.size() == 1 && frame.outlineVertices > 16 && !frame.centerFilled,
				"palm preview submits one rounded theme-accent outline with an empty center");
			if (frame.rectangles.size() == 1)
				checks.Expect(Near(frame.rectangles[0].GetWidth(), 200, .01F) && Near(frame.rectangles[0].GetHeight(), 200, .01F),
					"default 1:1 preview keeps raw 200 pixel dimensions independent of UI DPI and font scale");
			if (shapes && frame.rectangles.size() == 1)
			{
				const auto center = frame.rectangles.front().GetCenter();
				checks.Expect((draft.testBackground & IM_COL32_A_MASK) == IM_COL32_A_MASK
					&& ((draft.testBackground & 255) < 128) == dark,
					"measurement background is opaque and follows the active theme");
				const auto countColor = [&](ImU32 color) {
					int count = 0;
					for (const auto& vertex : shapes->DrawList->VtxBuffer)
						if (vertex.col == color) ++count;
					return count;
				};
				const ImU32 red = GetPalette().criticalText;
				const ImU32 green = dark ? IM_COL32(108, 203, 95, 255) : IM_COL32(15, 123, 15, 255);
				const auto statusHasColor = [&](ImU32 color) {
					for (const auto& vertex : preview->DrawList->VtxBuffer)
						if (vertex.pos.y >= shapes->Pos.y + shapes->Size.y && vertex.col == color) return true;
					return false;
				};
				draft.testFeedback.contacts.push_back({ PalmEraserTestInputKind::PenTail, center.x, center.y });
				draw(outside, false);
				checks.Expect(countColor(green) > 0 && !countColor(red),
					"pen tail without an area still shows live feedback without a final box");
				auto& live = draft.testFeedback.contacts.front();
				live.hasArea = true;
				live.width = live.height = 80;
				live.areaPixels = 6400;
				draw(outside, false);
				// 统计上边缘中部有无跨过半条边的长三角形，排除文字、触点及圆角。
				const auto continuousTop = [&](ImU32 color, float centerY) {
					const auto* list = shapes->DrawList;
					for (const auto& cmd : list->CmdBuffer)
						for (unsigned n = cmd.IdxOffset; n + 2 < cmd.IdxOffset + cmd.ElemCount; n += 3)
						{
							const auto& a = list->VtxBuffer[cmd.VtxOffset + list->IdxBuffer[n]];
							const auto& b = list->VtxBuffer[cmd.VtxOffset + list->IdxBuffer[n + 1]];
							const auto& c = list->VtxBuffer[cmd.VtxOffset + list->IdxBuffer[n + 2]];
							if ((a.col & ~IM_COL32_A_MASK) != (color & ~IM_COL32_A_MASK)) continue;
							if (std::abs(a.pos.y - centerY + 40) > 4 || std::abs(b.pos.y - centerY + 40) > 4
								|| std::abs(c.pos.y - centerY + 40) > 4) continue;
							if ((std::max)({ a.pos.x, b.pos.x, c.pos.x }) - (std::min)({ a.pos.x, b.pos.x, c.pos.x }) > 40)
								return true;
						}
					return false;
				};
				const bool liveDashed = countColor(green) > 0 && !continuousTop(green, center.y);
				draft.thresholdPercent = 16;
				draw(outside, false);
				checks.Expect(liveDashed && continuousTop(green, center.y),
					"live outline responds to threshold changes at equality");
				draft.thresholdPercent = 100;
				draft.testFeedback.contacts.clear();
				draft.testFeedback.finalVisible = true;
				draft.testFeedback.finalAreaPixels = 6400;
				draft.testFeedback.measured = true;
				checks.Expect(draft.testFeedback.Result(6400) == PalmEraserTestResult::NotActivated,
					"non-touch input cannot activate the palm test");
				draft.testFeedback.finalTouch = true;
				checks.Expect(draft.testFeedback.Result(40000) == PalmEraserTestResult::NotActivated
					&& draft.testFeedback.Result(6400) == PalmEraserTestResult::Activated
					&& draft.testFeedback.Result(2500) == PalmEraserTestResult::Activated,
					"retained touch reports success at and above the current area threshold");
				const auto before = draw(outside, false);
				const bool inactiveRed = statusHasColor(red);
				const bool dashed = countColor(red) > 0 && !before.rectangles.empty() && !continuousTop(red, before.rectangles.front().GetCenter().y);
				// 保持上次触摸面积不变，只把阈值降至与红框面积相等。
				draft.thresholdPercent = 16;
				const auto after = draw(outside, false);
				// 卡片随蓝框尺寸回缩，红框以当前帧的蓝框中心为准。
				checks.Expect(inactiveRed && statusHasColor(green),
					"status below the test area switches from theme red to theme green at the threshold");
				checks.Expect(dashed && !after.rectangles.empty() && continuousTop(red, after.rectangles.front().GetCenter().y),
					"changing the current threshold switches a retained outline from dashed to solid at equality");
				draft.thresholdPercent = 100;
				draft.testFeedback.finalAreaPixels = 1e8F;
				draw(outside, false);
				checks.Expect(!countColor(red), "oversized final outline is hidden");
				draft.testFeedback = {};
				const float baseHeight = preview->Size.y;
				draft.referenceAreaPixels = 4000000;
				draw(outside, false);
				const float grownHeight = preview->Size.y;
				draft.referenceAreaPixels = 40000;
				draw(outside, false);
				checks.Expect(grownHeight > baseHeight && Near(preview->Size.y, baseHeight, 1.0F),
					"reducing the threshold restores the normal preview card height");
			}
			const auto masterRect = focusRect(page, controlId("##palm-eraser-enabled", "##toggle"));
			const auto windowRect = focusRect(page, controlId("##palm-eraser-window", "##select"));
			checks.Expect(masterRect.GetHeight() > 0 && windowRect.GetHeight() > 0 && masterRect.Max.y < windowRect.Min.y,
				"the master toggle precedes the recognition-window row in the actual page layout");
			// 四种比例都读真实描边；切换页面状态不改变阈值面积或派发设置事件。
			for (int index = 0; index < 4; ++index)
			{
				page->StateStorage.SetInt(page->GetID("##palm-eraser-preview-ratio-state"), index);
				const std::array<std::array<double, 4>, 4> dimensions{ std::array<double, 4>{ 5, 5, 200, 200 },
					{ 5.77, 4.33, 231, 173 }, { 7.07, 3.54, 283, 141 }, { 3.54, 7.07, 141, 283 } };
				const auto& values = dimensions[index]; expectedNote = physicalNote(values[0], values[1], values[2], values[3]);
				for (int pass = 0; pass < 2; ++pass) frame = draw(outside, false);
				const float ratios[]{ 1, 4.0F / 3, 2, .5F };
				checkCentered(frame);
				checks.Expect(frame.noteMatches, "centimeter and pixel threshold text follows each selected preview ratio");
				checks.Expect(frame.rectangles.size() == 1 && noEdits(frame.events), "ratio preview is singular and does not edit preferences");
				if (frame.rectangles.size() == 1)
					checks.Expect(Near(frame.rectangles[0].GetWidth() * frame.rectangles[0].GetHeight(), 40000, 2)
						&& Near(frame.rectangles[0].GetWidth() / frame.rectangles[0].GetHeight(), ratios[index], .001F),
						"actual 1:1, 4:3, 2:1 and 1:2 outlines retain equal raw pixel areas at every UI DPI");
			}
			page->StateStorage.SetInt(page->GetID("##palm-eraser-preview-ratio-state"), 0); expectedNote = physicalNote(5, 5, 200, 200); frame = draw(outside, false);
			const auto ratioRect = focusRect(preview, preview ? preview->GetID("##palm-eraser-preview-ratio") : 0);
			checks.Expect(frame.rectangles.size() == 1 && preview && shapes && ratioRect.Min.y < shapes->Pos.y
				&& ratioRect.Min.x >= preview->InnerRect.Min.x && ratioRect.Max.x <= preview->InnerRect.Max.x,
				"ratio dropdown occupies the preview card's first row above the clipped test area");
			checks.Expect(preview && tools && tools->Pos.y >= preview->Pos.y + preview->Size.y
				&& preview->ScrollMax.y < 1 && tools->ScrollMax.y < 1 && shapes && shapes->ScrollMax.y < 1,
				"preview height belongs to the full page and tools follow without inner vertical scrolling");
			std::array<ImRect, 7> choices;
			for (int index = 0; index < 7; ++index)
				choices[index] = focusRect(tools, tools ? ImHashStr("###device", 0, tools->GetID(index)) : 0);
			if (tools) for (int index = 0; index < 7; ++index)
			{
				checks.Expect(choices[index].GetWidth() > 0 && choices[index].GetHeight() > 0
					&& choices[index].Min.x >= tools->Pos.x && choices[index].Max.x <= tools->Pos.x + tools->Size.x
					&& choices[index].Min.y >= tools->Pos.y && choices[index].Max.y <= tools->Pos.y + tools->Size.y,
					"all seven localized tool checkboxes fit their actual card including Brush");
				for (int other = index + 1; other < 7; ++other)
					checks.Expect(!choices[index].Overlaps(choices[other]), "palm tool hit rectangles do not overlap");
			}
			for (bool enabled : { false, true })
			{
				draft.enabled = enabled; draft.physicalSizeWarning = true;
				const auto masterBelowWarning = focusRect(page, controlId("##palm-eraser-enabled", "##toggle"));
				frame = draw(outside, false);
				checks.Expect(!frame.warningBounds.IsInverted() && frame.warningBounds.Max.y < masterBelowWarning.Min.y,
					"the untrusted-size warning is above the master toggle in the actual page layout");
				checks.Expect(frame.warning && frame.warningVertices > 0 && frame.window && frame.threshold && frame.parallel && noEdits(frame.events),
					"palm physical-scale warning and editable preferences do not depend on the master switch");
				draft.physicalSizeWarning = false; frame = draw(outside, false);
				checks.Expect(!frame.warning && frame.warningVertices == 0, "trusted scale removes the palm warning without an edit");
			}
			for (int percentage : { 1, 100, 400 })
			{
				draft.thresholdPercent = percentage;
				const double sideCm = percentage == 1 ? .5 : percentage == 100 ? 5 : 10;
				const double sidePx = percentage == 1 ? 20 : percentage == 100 ? 200 : 400;
				expectedNote = physicalNote(sideCm, sideCm, sidePx, sidePx);
				for (int pass = 0; pass < 2; ++pass) frame = draw(outside, false);
				checks.Expect(frame.noteMatches, "trusted size note follows the current 1, 100 and 400 percent area multiplier");
				checkCentered(frame);
			}
			draft.thresholdPercent = 100;
			draft.enabled = false; draft.referenceAreaPixels = 0; frame = draw(outside, false);
			checks.Expect(shapes && frame.rectangles.empty() && !frame.noteVisible && noEdits(frame.events),
				"unpublished scale keeps the test viewport but shows no fabricated threshold dimensions");
			// 暂无面积预览时仅有并行提示的 i；复用真实字形检查覆盖两种说明及全局优先级。
			for (bool master : { false, true }) for (bool parallel : { false, true })
			for (bool multiTouch : { false, true }) for (bool laserMultiTouch : { false, true })
			{
				draft.enabled = master; draft.parallelWriting = parallel;
				draft.multiTouchEnabled = multiTouch; draft.laserMultiTouchEnabled = laserMultiTouch;
				const bool shouldShow = parallel && (!multiTouch || !laserMultiTouch);
				expectedNote = !shouldShow ? "" : IA(palmKeys.ParallelWritingMultiTouchNote);
				for (int pass = 0; pass < 2; ++pass) frame = draw(outside, false);
				checks.Expect(frame.noteVisible == shouldShow && (!shouldShow || frame.noteMatches),
					"parallel-writing note follows both multi-touch flags with one message and ignores the palm master switch");
				checks.Expect(noEdits(frame.events) && draft.enabled == master && draft.parallelWriting == parallel
					&& draft.multiTouchEnabled == multiTouch && draft.laserMultiTouchEnabled == laserMultiTouch,
					"conditional parallel-writing guidance never edits any preference");
			}
			draft.enabled = false; draft.parallelWriting = true; draft.multiTouchEnabled = true; draft.laserMultiTouchEnabled = true;
			// 绘图输出 150% 系统 DPI 的 100×100 DIP 回退应为 150×150px，设置 UI 的倍率不能再次相乘。
			draft.referenceAreaPixels = 22500; draft.previewEstimated = true; draft.physicalSizeWarning = true;
			for (int percentage : { 1, 100, 400 })
			{
				draft.thresholdPercent = percentage;
				const double sidePx = percentage == 1 ? 15 : percentage == 100 ? 150 : 300; expectedNote = pixelNote(sidePx, sidePx);
				for (int pass = 0; pass < 2; ++pass) frame = draw(outside, false);
				checks.Expect(frame.rectangles.size() == 1 && frame.warning && frame.warningVertices > 0 && noEdits(frame.events),
					"untrusted physical scale retains a usable system-DIP preview and warning while the master switch is off");
				checks.Expect(frame.noteVisible && frame.noteMatches, "estimated scale shows only actual pixel dimensions even if a stale centimeter reference exists");
				checkCentered(frame);
				if (frame.rectangles.size() == 1)
					checks.Expect(Near(frame.rectangles[0].GetWidth(), 150 * std::sqrt(percentage / 100.0F), .01F)
						&& Near(frame.rectangles[0].GetHeight(), frame.rectangles[0].GetWidth(), .01F),
						"system-DIP fallback scales area percentage once and remains independent of settings UI DPI");
			}
			draft.thresholdPercent = 100; draft.physicalSizeWarning = false; expectedNote = pixelNote(150, 150); draw(outside, false);
			CheckDrawData(checks);
			if (!exerciseInput || dark || width < 500) continue;

			for (int index : { 1, 2, 3, 0 })
			{
				focusRect(preview, preview->GetID("##palm-eraser-preview-ratio")); chord(ImGuiKey_F4); chord(ImGuiKey_Home);
				for (int step = 0; step < index; ++step) chord(ImGuiKey_DownArrow);
				chord(ImGuiKey_Enter); frame = draw(outside, false);
				const float ratios[]{ 1, 4.0F / 3, 2, .5F };
				checks.Expect(page->StateStorage.GetInt(page->GetID("##palm-eraser-preview-ratio-state"), 0) == index
					&& frame.rectangles.size() == 1 && Near(frame.rectangles[0].GetWidth() / frame.rectangles[0].GetHeight(), ratios[index], .001F)
					&& noEdits(frame.events) && enabledEdits == 0 && thresholdEdits == 0 && windowEdits == 0,
					"all real ratio choices persist across reconstructed frames without saving palm preferences");
			}
			// 通过真实鼠标和键盘操作生产控件；Brush 与其他六项完全相同。
			for (int index = 0; index < 7; ++index)
			{
				const auto before = draft.tools; const auto edited = click(focusRect(tools, ImHashStr("###device", 0, tools->GetID(index))));
				checks.Expect(!draft.tools[index] && toolEdits[index] == 1 && edited.events.toolsChanged[index] && !draft.enabled,
					"each tool including Brush is editable once while palm erasing is disabled");
				for (int other = 0; other < 7; ++other) if (other != index)
					checks.Expect(draft.tools[other] == before[other] && !edited.events.toolsChanged[other], "tool edit preserves every other palm preference");
			}
			click(focusRect(tools, ImHashStr("###device", 0, tools->GetID(6))));
			checks.Expect(draft.tools[6] && toolEdits[6] == 2, "Brush can be re-enabled with its own stored draft value");
			int edits = 0;
			for (int index : { 0, 2, 3, 1 })
			{
				focusRect(page, controlId("##palm-eraser-window", "##select")); chord(ImGuiKey_F4); chord(ImGuiKey_Home);
				for (int step = 0; step < index; ++step) chord(ImGuiKey_DownArrow);
				chord(ImGuiKey_Enter); ++edits;
				const int windows[]{ 100, 150, 250, 500 };
				checks.Expect(draft.recognitionWindowMs == windows[index] && windowEdits == edits && !draft.enabled,
					"all four real recognition choices commit stable millisecond values exactly once");
			}
			const auto slider = focusRect(page, controlId("##palm-eraser-threshold", "##slider"));
			clickAt({ slider.Min.x + 1, slider.GetCenter().y });
			checks.Expect(draft.thresholdPercent == 1 && thresholdEdits == 1, "real palm threshold slider reaches 1 percent");
			clickAt({ slider.Max.x - 1, slider.GetCenter().y });
			checks.Expect(draft.thresholdPercent == 400 && thresholdEdits == 2, "real palm threshold slider reaches 400 percent");
			const auto resetRect = focusRect(page, controlId("##palm-eraser-threshold", "###reset"));
			checks.Expect(std::abs(resetRect.GetCenter().y - slider.GetCenter().y) <= scale,
				"threshold slider and reset button occupy the same setting row");
			click(focusRect(page, controlId("##palm-eraser-parallel", "##toggle")));
			const auto savedTools = draft.tools; const int savedWindow = draft.recognitionWindowMs;
			click(resetRect);
			checks.Expect(draft.thresholdPercent == 100 && resetEvents == 1 && thresholdEdits == 3 && !draft.enabled
				&& !draft.parallelWriting && parallelEdits == 1 && draft.tools == savedTools && draft.recognitionWindowMs == savedWindow,
				"reset changes only the area percentage while retaining parallel writing, tools, window and master preferences");
			const auto master = click(focusRect(page, controlId("##palm-eraser-enabled", "##toggle")));
			checks.Expect(draft.enabled && enabledEdits == 1 && master.window && master.threshold && master.parallel && draft.tools == savedTools,
				"master activation retains every editable palm preference");
			const auto back = focusRect(page, controlId("##palm-eraser-back", "##icon")); click(back);
			checks.Expect(backEvents == 1 && back.Min.y <= page->Pos.y + page->WindowPadding.y + scale,
				"palm detail uses the existing top back-arrow control and emits one navigation event");
			checks.Expect(noEdits(draw(outside, false).events), "settled palm controls never repeat edit events");

			// 单例超宽仍保持原像素大小，只有这一预览视图产生横向滚动。
			draft.thresholdPercent = 100; draft.referenceAreaPixels = std::pow(width * scale * 1.25F, 2);
			for (int pass = 0; pass < 3; ++pass) frame = draw(outside, false, false, true);
			checks.Expect(shapes && shapes->ScrollbarX && shapes->ScrollMax.x > 0 && shapes->ScrollMax.y < 1
				&& shapes->ScrollbarSizes.y >= Pixels(ScrollbarTrackSize) - 1
				&& preview && preview->ScrollMax.x == 0 && preview->ScrollMax.y < 1 && frame.rectangles.size() == 1,
				"an oversized palm example is horizontally scrollable without adding vertical or whole-page horizontal scrolling");
			if (shapes && frame.rectangles.size() == 1)
			{
				const auto& outline = frame.rectangles[0];
				checks.Expect(Near(outline.Min.x - shapes->InnerRect.Min.x + shapes->Scroll.x, Pixels(10), 1.0F)
					&& Near(outline.Min.y - shapes->InnerRect.Min.y, Pixels(10), 1.0F)
					&& Near(shapes->InnerRect.Max.y - outline.Max.y, Pixels(10), 2.0F),
					"oversized threshold keeps ten DIP above, below and on the left");
				const float rawWidth = frame.rectangles[0].GetWidth();
				const float lastScroll = shapes->ScrollMax.x;
				ImGui::SetScrollX(shapes, lastScroll); frame = draw(outside, false);
				checks.Expect(shapes->Scroll.x > 0 && frame.rectangles.size() == 1 && Near(frame.rectangles[0].GetWidth(), rawWidth, .01F),
					"horizontal viewing preserves the original raw-pixel threshold dimensions");
			}
			CheckDrawData(checks);
		}
		io.ConfigFlags = oldFlags; io.ConfigInputTrickleEventQueue = oldTrickle; io.DisplaySize = oldSize; ApplyPalette(false);
	}

	void CheckSpeedEraserDemoPage(Checks& checks, ImFont* regular, ImFont* strong, ImFont* icons, float scale)
	{
		using namespace Design;
		BindTextFonts(regular, strong); ImFluent::SetIconFont(icons);
		auto& io = ImGui::GetIO(); const auto oldSize = io.DisplaySize;
		for (const bool dark : { false, true }) for (const float width : { 360.0F, 900.0F })
		{
			ApplyPalette(dark); NavigationState navigation; SpeedEraserDraft draft;
			struct Frame { int calls = 0, images = 0; bool visible = false; float width = 0, height = 0, scroll = 0;
				std::array<ImRect, 2> bounds{}, uv{}; };
			auto draw = [&](int scene, bool clipped = false, bool failed = false) {
				Frame result; const auto texture = static_cast<ImTextureID>(0xEA00 + scene);
				io.DisplaySize = { (width + 32) * scale, 1400 * scale };
				io.AddMousePosEvent(-100, -100); io.AddMouseButtonEvent(0, false);
				ImGui::NewFrame(); BeginDragScrolling(navigation); ConfigureRowAnimations(0, false, 1);
				ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(io.DisplaySize); ImGui::SetNextWindowScroll({ 0, 0 });
				ImGui::Begin("##speed-eraser-demo-page-cpu", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
				auto* page = ImGui::GetCurrentWindow();
				if (clipped) ImGui::SetCursorPosY(io.DisplaySize.y + Pixels(100));
				ImFluent::PushFont(ImFluentTextStyle_Body);
				(void)RenderSpeedEraser(draft, [&](bool visible, float canvasWidth) {
					++result.calls; result.visible = visible; result.width = canvasWidth;
					return EraserDemoPresentation{ failed || !visible ? 0 : texture, scene, 0.85F };
				});
				for (auto* candidate : GImGui->Windows)
					if (candidate->Active && candidate->ParentWindow == page
						&& candidate->ChildId == page->GetID("##speed-eraser-introduction"))
					{ result.height = candidate->Size.y; result.scroll = candidate->ScrollMax.y; }
				ImFluent::PopFont(); ImGui::End(); ApplyDragScrolling(navigation); ImGui::Render();
				// 只读取显式用户纹理的命令；CPU 字库尚未上传，不能对它调用 backend GetTexID。
				for (const auto* list : ImGui::GetDrawData()->CmdLists) for (const auto& command : list->CmdBuffer)
					if (!command.TexRef._TexData && command.TexRef._TexID == texture && command.ElemCount)
					{
						ImRect bounds({ FLT_MAX, FLT_MAX }, { -FLT_MAX, -FLT_MAX });
						ImRect uv({ FLT_MAX, FLT_MAX }, { -FLT_MAX, -FLT_MAX });
						for (unsigned index = command.IdxOffset; index < command.IdxOffset + command.ElemCount; ++index)
						{
							const auto& vertex = list->VtxBuffer[command.VtxOffset + list->IdxBuffer[index]];
							bounds.Add(vertex.pos); uv.Add(vertex.uv);
						}
						const int board = uv.Min.x < 0.25F ? 0 : 1;
						result.bounds[board] = bounds; result.uv[board] = uv; ++result.images;
					}
				return result;
			};
			for (int warm = 0; warm < 3; ++warm) draw(0);
			float heroHeight = 0;
			for (int scene = 0; scene < 2; ++scene)
			{
				const auto result = draw(scene);
				checks.Expect(result.calls == 1 && result.visible && result.width > 0,
					"actual hero invokes its presenter once after measuring a visible physical canvas");
				checks.Expect(result.images == 2 && Near(result.uv[0].Min.x, 0) && Near(result.uv[0].Max.x, 0.5F)
					&& Near(result.uv[1].Min.x, 0.5F) && Near(result.uv[1].Max.x, 1),
					"both real hero images use distinct halves of the presented fixed/speed texture");
				for (int board = 0; board < 2; ++board)
					// 抗锯齿描边两侧共外扩 1px；x64 的 ImGui 用 SSE 近似平方根，会再多出约万分之一像素。
					checks.Expect(Near(result.bounds[board].GetWidth(), result.width, 1.5F)
						&& Near(result.bounds[board].GetHeight(), result.width * EraserDemoCanvasHeight / EraserDemoCanvasWidth, 1.5F),
						"presenter width matches actual equal-aspect images under system DPI");
				checks.Expect(width < 500 ? Near(result.bounds[0].Min.x, result.bounds[1].Min.x, 1)
					&& result.bounds[0].Max.y < result.bounds[1].Min.y
					: Near(result.bounds[0].Min.y, result.bounds[1].Min.y, 1) && result.bounds[0].Max.x < result.bounds[1].Min.x,
					"actual demo stacks at narrow widths and keeps equal columns at wide widths");
				checks.Expect(result.scroll <= 1 && result.height > result.bounds[1].Max.y - result.bounds[0].Min.y,
					"whole localized hero and introduction fit one card without inner scrolling");
				if (scene) checks.Expect(Near(result.height, heroHeight, 1), "carousel title changes preserve card height and page scroll");
				heroHeight = result.height;
			}
			const auto clipped = draw(1, true);
			checks.Expect(clipped.calls == 1 && !clipped.visible && clipped.images == 0 && Near(clipped.height, heroHeight, 1),
				"fully clipped preview reports pause once while retaining stable page layout");
			for (int warm = 0; warm < 3; ++warm) draw(0, false, true);
			const auto failed = draw(0, false, true);
			checks.Expect(failed.calls == 1 && failed.images == 0 && failed.height < heroHeight && failed.scroll <= 1,
				"unavailable optional assets leave the compact readable introduction and settings layout");
			CheckDrawData(checks);
		}
		io.DisplaySize = oldSize; ApplyPalette(false);
	}

	void CheckSettingOpenNavigation(Checks& checks)
	{
		using namespace Inkeys::UI::Setting;
		using Action = Design::SettingOpenNavigation::Action;
		for (int mode : { 0, 1, 2 })
		{
			SessionState session; Design::SettingOpenNavigation navigation;
			for (int opening = 1; opening <= 2; ++opening)
			{
				session.RequestShow(SettingOpenTarget::SpeedEraser);
				const auto request = session.GetOpenRequest();
				const auto action = navigation.Consume(request, session.IsVisible(), session.ShowSerial(), session.HideSerial(),
					ShouldPlaySettingEntryAnimation(mode, session.ShowSerial()));
				checks.Expect(session.ShowSerial() == opening && request.opening
					&& action == Action::SpeedEraser
					&& navigation.fadeOnly == (mode == 2 || (mode == 1 && opening == 1)),
					"eraser entry uses the real Show count for off/first/always policies");
				session.SetVisible(false);
			}
		}
		SessionState session; Design::SettingOpenNavigation navigation; Design::HomeMotionState motion;
		auto consume = [&](bool entryAllowed = true) {
			return navigation.Consume(session.GetOpenRequest(), session.IsVisible(), session.ShowSerial(), session.HideSerial(), entryAllowed);
		};
		session.RequestShow(SettingOpenTarget::SpeedEraser); (void)consume();
		session.RequestShow(SettingOpenTarget::SpeedEraser);
		checks.Expect(consume() == Action::SpeedEraser && session.ShowSerial() == 1 && !session.GetOpenRequest().opening,
			"visible eraser shortcut activates and navigates directly without a new Show or replay");
		session.SetVisible(false); session.RequestShow(SettingOpenTarget::SpeedEraser); (void)consume();
		session.RequestShow(SettingOpenTarget::Current);
		checks.Expect(consume() == Action::None && !navigation.fadeOnly, "newer ordinary Show cancels a delayed eraser route");
		session.SetVisible(false); session.RequestShow(SettingOpenTarget::SpeedEraser); (void)consume();
		const auto stale = session.GetOpenRequest();
		session.SetVisible(false);
		checks.Expect(consume() == Action::None && !navigation.fadeOnly, "Hide cancels an unfinished eraser entry");
		session.RequestShow(SettingOpenTarget::Current); (void)consume();
		checks.Expect(navigation.Consume(stale, true, session.ShowSerial(), session.HideSerial(), true) == Action::None,
			"a stale route cannot cross Hide/Show identities");
		session.SetVisible(false); session.RequestShow(SettingOpenTarget::SpeedEraser);
		checks.Expect(consume(false) == Action::SpeedEraser, "disabled animations route directly even when the entry policy allows playback");
		session.SetVisible(false); session.RequestShow(SettingOpenTarget::SpeedEraser); (void)consume();
		Design::ConfigureHomeMotion(motion, false, session.ShowSerial(), 0, true, 1, true, true, navigation.fadeOnly);
		checks.Expect(motion.entry == Design::HomeMotionState::Entry::Pending && motion.fadeOnly,
			"detail entry starts without rendering Home");
		Design::ConfigureHomeMotion(motion, false, session.ShowSerial(), 0, true, 1);
		checks.Expect(!motion.EntryActive(), "leaving the target cancels the overlay without a delayed route");

		// 新版本状态直达软件版本页：同一 Show/开屏规则，并记住目标供“仍在目标页”判定。
		{
			SessionState version; Design::SettingOpenNavigation route;
			version.RequestShow(SettingOpenTarget::SoftwareVersion);
			const auto action = route.Consume(version.GetOpenRequest(), version.IsVisible(), version.ShowSerial(), version.HideSerial(),
				ShouldPlaySettingEntryAnimation(1, version.ShowSerial()));
			checks.Expect(action == Action::SoftwareVersion && route.target == SettingOpenTarget::SoftwareVersion && route.fadeOnly,
				"software version entry routes to the Version page with the first-open fade");
			version.RequestShow(SettingOpenTarget::SoftwareVersion);
			checks.Expect(route.Consume(version.GetOpenRequest(), version.IsVisible(), version.ShowSerial(), version.HideSerial(), true)
				== Action::SoftwareVersion && !route.fadeOnly, "visible settings navigate to Version without replaying the entry");
			version.RequestShow(SettingOpenTarget::SpeedEraser);
			checks.Expect(route.Consume(version.GetOpenRequest(), version.IsVisible(), version.ShowSerial(), version.HideSerial(), true)
				== Action::SpeedEraser && route.target == SettingOpenTarget::SpeedEraser, "a newer eraser route replaces the Version target");
		}
	}

	void CheckSpeedEraserEntry(Checks& checks, ImFont* regular, ImFont* strong, ImFont* icons, float scale)
	{
		using namespace Design;
		BindTextFonts(regular,strong); ImFluent::SetIconFont(icons);
		HomeMotionState motion; SpeedEraserDraft draft;
		auto& io=ImGui::GetIO(); const auto oldSize=io.DisplaySize;
		io.DisplaySize={960*scale,700*scale};
		ImVec2 start{}; float width=0; bool sawFade=false;
		for (int frame=0;frame<130;++frame)
		{
			io.AddMousePosEvent(-100,-100); io.AddMouseButtonEvent(0,false); ImGui::NewFrame();
			ConfigureHomeMotion(motion,false,1,1.0F/60,true,1,true,true,true);
			ImGui::SetNextWindowPos({0,0}); ImGui::SetNextWindowSize(io.DisplaySize);
			ImGui::Begin("##eraser-first-frame",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings);
			ConfigureHomeEntryViewport(motion,{0,Inkeys::UI::Setting::TitleBarHeightDip*scale,960*scale,700*scale},{0,Inkeys::UI::Setting::TitleBarHeightDip*scale,960*scale,700*scale});
			ConfigureRowAnimations(0,false,1);
			(void)RenderSpeedEraser(draft);
			const auto pose=ResolveHomeEntryPose(motion);
			if (frame==0)
			{
				start=pose.origin; width=pose.width;
				checks.Expect(motion.EntryActive() && ImGui::GetCurrentWindow()->DC.CursorMaxPos.y>0,
					"first detail frame renders the actual eraser page under the writing overlay");
			}
			if (motion.EntryActive())
			{
				checks.Expect(Near(pose.origin.x,start.x) && Near(pose.origin.y,start.y) && Near(pose.width,width),
					"detail entry keeps the lettering position and size throughout writing and fade");
				sawFade|=pose.opacity>0 && pose.opacity<1;
				if (motion.entryElapsed<=HomeEntryTiming::WritingEnd)
					checks.Expect(pose.opacity==1,"detail remains opaque until lettering completes");
			}
			auto* foreground=ImGui::GetForegroundDrawList(); const int first=foreground->VtxBuffer.Size;
			RenderHomeEntryOverlay(motion);
			for (int i=first;i<foreground->VtxBuffer.Size;++i)
				checks.Expect(((foreground->VtxBuffer[i].col>>IM_COL32_A_SHIFT)&0xff)<=std::round(255*pose.opacity),
					"both lettering and cover fade together over the target page");
			ImGui::End(); ImGui::Render(); CheckDrawData(checks);
		}
		checks.Expect(sawFade && motion.entries==1 && !motion.EntryActive(),"detail entry fades once then finishes without docking");
		io.DisplaySize=oldSize;
	}

	void CheckSmartDrawing(Checks& checks, ImFont* regular, ImFont* strong, ImFont* icons, float scale)
	{
		using namespace Design;
		BindTextFonts(regular, strong); ImFluent::SetIconFont(icons);
		auto& io = ImGui::GetIO();
		const auto previousSize = io.DisplaySize;
		for (bool dark : { false, true })
		{
			ApplyPalette(dark);
			NavigationState navigation;
			SmartDrawingDraft draft{ true, true, true, 1 };
			SmartDrawingDemo demo;
			io.DisplaySize = { (dark ? 368 : 920) * scale, 2400 * scale };
			auto draw = [&](float delta, bool clipped = false, const char* target = nullptr) {
				io.AddMousePosEvent(-100, -100); io.AddMouseButtonEvent(0, false);
				ImGui::NewFrame(); BeginDragScrolling(navigation); ConfigureRowAnimations(0, false, 1);
				ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(io.DisplaySize); ImGui::SetNextWindowScroll({ 0, 0 });
				ImGui::Begin("##smart-drawing-layout", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
				ImFluent::PushFont(ImFluentTextStyle_Body);
				if (clipped) ImGui::PushClipRect({ 0, 0 }, { 1, 1 }, true);
				RowLocator locator{ target };
				if (target) SetRowLocator(&locator);
				const auto changes = RenderSmartDrawing(draft, demo, delta);
				SetRowLocator(nullptr);
				if (target) checks.Expect(locator.found, target);
				const float height = ImGui::GetCursorPosY();
				if (clipped) ImGui::PopClipRect();
				checks.Expect(!changes.back && !changes.line && !changes.shape && !changes.dwell && !changes.priority
					&& draft.priority == 1, "smart drawing examples do not edit options or navigate");
				ImFluent::PopFont(); ImGui::End(); ApplyDragScrolling(navigation); ImGui::Render();
				return height;
			};
			for (const char* id : { "##draw-line-straightening", "##draw-shape-correction", "##draw-dwell-correction", "##draw-recognition-priority" })
				draw(0, false, id);
			const float full = draw(7.75F);
			checks.Expect(demo.scene == 0 && Near(demo.elapsed, 7.75F), "first scene stays visible for eight seconds");
			draw(1, true);
			checks.Expect(demo.scene == 0 && Near(demo.elapsed, 7.75F), "clipped example does not consume the visible interval");
			for (int i = 1; i <= 3; ++i)
			{
				const float height = draw(i == 1 ? .25F : 8.0F);
				checks.Expect(demo.scene == i % 3 && Near(height, full), "localized carousel wraps without moving the gallery or lower rows");
			}
			draft.shape = false;
			const float withoutShapes = draw(8);
			checks.Expect(demo.scene == 0 && withoutShapes < full && draft.line && draft.dwell, "hiding shapes stops playback independently");
			draft.line = false;
			const float onlyHold = draw(0);
			draft.dwell = false;
			checks.Expect(draw(0) < onlyHold && onlyHold < withoutShapes, "line and hold illustrations collapse independently");
		}
		ApplyPalette(false); io.DisplaySize = previousSize;
	}

	void CheckDrawingSubpageScroll(Checks& checks, ImFont* regular, ImFont* strong, ImFont* icons, float scale)
	{
		using namespace Design;
		BindTextFonts(regular, strong); ImFluent::SetIconFont(icons);
		NavigationState navigation; navigation.animationsEnabled = true;
		NotifyNavigationDestination(navigation, { PageId::Draw });
		DrawingSubpage subpage = DrawingSubpage::Overview; SpeedEraserDraft draft; PalmEraserDraft palm; CursorPageDraft cursorDraft;
		SmartDrawingDemo smartDemo; SmartDrawingDraft smart{ true, true, true, 0 };
		palm.referenceAreaPixels = 40000;
		auto& io = ImGui::GetIO(); const auto oldSize = io.DisplaySize;
		auto draw = [&](DrawingSubpage requested, float scroll = -1.0F, ImVec2 mouse = ImVec2(-100, -100), bool down = false) {
			NavigateDrawingSubpage(navigation, subpage, requested);
			io.DisplaySize = { 960 * scale, 700 * scale }; io.AddMousePosEvent(mouse.x, mouse.y); io.AddMouseButtonEvent(0, down);
			ImGui::NewFrame(); BeginDragScrolling(navigation); ConfigureRowAnimations(0, false, 1);
			ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(io.DisplaySize);
			ImGui::Begin("##drawing-detail-scroll", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
			// 与产品宿主相同的页面/子页 ID；滚动由真正 BeginScrollChild 保存，不复制滚动值到测试模型。
			ImGui::PushID(static_cast<int>(PageId::Draw)); ImGui::PushID(static_cast<int>(subpage));
			BeginScrollChild("##setting-content", { 640 * scale, 400 * scale }, ImGuiChildFlags_AlwaysUseWindowPadding);
			auto* host = ImGui::GetCurrentWindow();
			if (subpage == DrawingSubpage::SpeedEraser) (void)RenderSpeedEraser(draft);
			else if (subpage == DrawingSubpage::SmartDrawing) (void)RenderSmartDrawing(smart, smartDemo, 0);
			else if (subpage == DrawingSubpage::PalmEraser) (void)RenderPalmEraser(palm);
			else if (subpage == DrawingSubpage::Cursor) (void)RenderCursorPage(cursorDraft);
			else
			{
				NavigateDrawingSubpage(navigation, subpage, RenderDrawingEraserEntries(subpage));
				ImGui::Dummy({ 1, 1600 * scale });
			}
			if (scroll >= 0) ImGui::SetScrollY(scroll);
			ImGui::EndChild(); ImGui::PopID(); ImGui::PopID(); ImGui::End();
			ApplyDragScrolling(navigation); ImGui::Render(); return host;
		};
		draw(DrawingSubpage::Overview); draw(DrawingSubpage::Overview, 180 * scale);
		auto* overview = draw(DrawingSubpage::Overview);
		const float storedOverview = overview->Scroll.y;
		auto* detail = draw(DrawingSubpage::SpeedEraser);
		checks.Expect(navigation.contentPage == static_cast<int>(PageId::Draw) && detail != overview
			&& Near(navigation.contentReveal.value, 0) && Near(detail->Scroll.y, 0),
			"drawing detail keeps its sidebar destination and starts an independent scroll host and content transition");
		draw(DrawingSubpage::SpeedEraser, 80 * scale); detail = draw(DrawingSubpage::SpeedEraser);
		const float storedDetail = detail->Scroll.y;
		auto* returned = draw(DrawingSubpage::Overview);
		checks.Expect(returned == overview && storedOverview > 0 && Near(returned->Scroll.y, storedOverview),
			"returning from eraser detail restores the actual drawing overview scroll position");
		auto* revisited = draw(DrawingSubpage::SpeedEraser);
		checks.Expect(revisited == detail && storedDetail > 0 && Near(revisited->Scroll.y, storedDetail),
			"reopening eraser detail preserves its own scroll position independently");
		auto* smartDetail = draw(DrawingSubpage::SmartDrawing);
		checks.Expect(smartDetail != detail && smartDetail != overview && Near(smartDetail->Scroll.y, 0),
			"smart drawing has a separate scroll host");
		draw(DrawingSubpage::SmartDrawing, 60 * scale);
		const float smartScroll = draw(DrawingSubpage::SmartDrawing)->Scroll.y;
		checks.Expect(draw(DrawingSubpage::Overview) == overview && Near(overview->Scroll.y, storedOverview)
			&& smartScroll > 0 && Near(draw(DrawingSubpage::SmartDrawing)->Scroll.y, smartScroll),
			"smart drawing and the interaction overview each restore their own scroll position");
		auto* palmDetail = draw(DrawingSubpage::PalmEraser);
		checks.Expect(palmDetail != detail && palmDetail != overview && Near(palmDetail->Scroll.y, 0)
			&& navigation.contentPage == static_cast<int>(PageId::Draw),
			"palm detail has a third stable child identity without changing the drawing sidebar selection");
		draw(DrawingSubpage::PalmEraser, 120 * scale); palmDetail = draw(DrawingSubpage::PalmEraser);
		const float storedPalm = palmDetail->Scroll.y;
		checks.Expect(draw(DrawingSubpage::SpeedEraser) == detail && Near(detail->Scroll.y, storedDetail),
			"opening palm detail does not overwrite speed eraser scroll state");
		checks.Expect(draw(DrawingSubpage::Overview) == overview && Near(overview->Scroll.y, storedOverview),
			"returning from palm detail restores overview scroll state");
		checks.Expect(draw(DrawingSubpage::PalmEraser) == palmDetail && storedPalm > 0 && Near(palmDetail->Scroll.y, storedPalm),
			"palm detail restores its own real scroll position on re-entry");
		auto* cursorDetail = draw(DrawingSubpage::Cursor);
		checks.Expect(cursorDetail != detail && cursorDetail != palmDetail && cursorDetail != overview
			&& Near(cursorDetail->Scroll.y, 0) && navigation.contentPage == static_cast<int>(PageId::Draw),
			"cursor page has its own stable child identity under the drawing sidebar destination");
		cursorDraft.mouse = 9; cursorDraft.touch = -3; cursorDraft.screenPen = 7; cursorDraft.tablet = 5;
		cursorDraft.injectedAvailable = false;
		draw(DrawingSubpage::Cursor);
		checks.Expect(cursorDraft.mouse == 4 && cursorDraft.touch == 0 && cursorDraft.screenPen == 4 && cursorDraft.tablet == 4,
			"cursor page clamps every device selection to that device's legal style range");
		draw(DrawingSubpage::PalmEraser);
		AdvanceNavigationAnimations(navigation, .05F, true, 1); const float reveal = navigation.contentReveal.value;
		NavigateDrawingSubpage(navigation, subpage, subpage);
		checks.Expect(Near(navigation.contentReveal.value, reveal), "same drawing subpage does not restart its transition");
		navigation.animationsEnabled = false;
		NavigateDrawingSubpage(navigation, subpage, DrawingSubpage::Overview);
		checks.Expect(Near(navigation.contentReveal.value, 1), "drawing detail navigation respects disabled animations");
		// 入口也直接回放生产控件，核对 Speed 后紧跟 Palm，而非复制文案/命中公式。
		draw(DrawingSubpage::Overview, 0); overview = draw(DrawingSubpage::Overview);
		auto entryRect = [&](const char* entry) {
			const auto id = ImHashStr("##navigate", 0, overview->GetID(entry));
			ImGui::FocusWindow(overview); ImGui::SetNavID(id, ImGuiNavLayer_Main, overview->NavRootFocusScopeId, ImRect{});
			draw(DrawingSubpage::Overview);
			checks.Expect(GImGui->NavId == id && GImGui->NavIdIsAlive, "eraser overview entry registers its actual stable navigation item");
			return ImGui::WindowRectRelToAbs(overview, overview->NavRectRel[ImGuiNavLayer_Main]);
		};
		const auto speedEntry = entryRect("##speed-eraser-entry"), palmEntry = entryRect("##palm-eraser-entry");
		checks.Expect(palmEntry.Min.y > speedEntry.Max.y && Near(palmEntry.Min.x, speedEntry.Min.x, 1)
			&& Near(palmEntry.GetWidth(), speedEntry.GetWidth(), 1), "palm entry immediately follows speed eraser with matching row geometry");
		for (const auto target : { DrawingSubpage::PalmEraser, DrawingSubpage::SpeedEraser })
		{
			const auto point = (target == DrawingSubpage::PalmEraser ? palmEntry : speedEntry).GetCenter();
			draw(DrawingSubpage::Overview, -1, point); draw(DrawingSubpage::Overview, -1, point, true);
			draw(DrawingSubpage::Overview, -1, point);
			checks.Expect(subpage == target && navigation.contentPage == static_cast<int>(PageId::Draw), "actual overview row click navigates to its drawing child");
			draw(DrawingSubpage::Overview);
		}
		io.DisplaySize = oldSize;
	}

	void CheckBelowComboPopup(Checks& checks, ImFont* regular, ImFont* strong, ImFont* icons, float scale)
	{
		Design::BindTextFonts(regular,strong); ImFluent::SetIconFont(icons); Design::ApplyPalette(false);
		auto& io=ImGui::GetIO(); const auto oldSize=io.DisplaySize; const auto oldFlags=io.ConfigFlags;
		const bool oldTrickle=io.ConfigInputTrickleEventQueue; io.ConfigInputTrickleEventQueue=false;
		io.ConfigFlags|=ImGuiConfigFlags_NavEnableKeyboard; io.DisplaySize={620*scale,480*scale};
		Design::BelowComboMotion motion; Design::PageMotionState page;
		std::vector<std::string> items; for (int i=0;i<12;++i) items.push_back("Option "+std::to_string(i));
		bool animated=true, submit=true, scoped=true; float rate=1, top=100*scale; std::uint64_t revision=1;
		int selected=0, changes=0, clicks=0; ImGuiWindow* host=nullptr;
		const ImVec2 outside{-100,-100};
		struct Frame { ImGuiWindow* popup=nullptr; ImGuiWindow* exit=nullptr; ImRect button; ImRect underlying, popupBounds; float opacity=0; bool changed=false; };
		auto draw=[&](ImVec2 mouse=ImVec2(-100,-100),bool down=false) {
			io.AddMousePosEvent(mouse.x,mouse.y); io.AddMouseButtonEvent(0,down);
			ImGui::NewFrame(); Design::ConfigureRowAnimations(1.0F/60,animated,rate);
			ImGui::SetNextWindowPos({0,0}); ImGui::SetNextWindowSize(io.DisplaySize);
			ImGui::Begin("##below-combo-cpu",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoMove);
			host=ImGui::GetCurrentWindow(); ImFluent::PushFont(ImFluentTextStyle_Body);
			Design::ConfigurePageMotion(page,17,true); Design::BeginPageMotion(page);
			Frame frame;
			ImGui::SetCursorPos({20*scale,50*scale}); if (Design::Button("Underlying")) ++clicks;
			frame.underlying={ImGui::GetItemRectMin(),ImGui::GetItemRectMax()};
			ImGui::SetCursorPos({20*scale,top}); Design::Text("Shortcut name");
			if (submit)
			{
				ImGui::SetCursorPos({180*scale,top}); ImGui::SetNextItemWidth(240*scale);
				frame.changed=Design::ComboBox("##below-combo-probe",&selected,items,scoped ? &motion : nullptr,revision);
				changes+=frame.changed ? 1 : 0;
			}
			Design::EndPageMotion(); ImFluent::PopFont(); ImGui::End(); ImGui::Render();
			for (const auto& popup:GImGui->OpenPopupStack) if (popup.PopupId==motion.popup) frame.popup=popup.Window;
			if (frame.popup) frame.popupBounds=frame.popup->Rect();
			char name[40]; ImFormatString(name,sizeof(name),"##BelowComboExit_%08x",motion.popup);
			if (auto* exit=ImGui::FindWindowByName(name);exit && exit->LastFrameActive==ImGui::GetFrameCount()) frame.exit=exit;
			frame.button=ImGui::WindowRectRelToAbs(host,host->NavRectRel[ImGuiNavLayer_Main]); frame.opacity=motion.reveal.value;
			return frame;
		};
		auto idle=[&](int count=1) {Frame result; for(int i=0;i<count;++i) result=draw(); return result;};
		auto focus=[&] {
			ImGui::FocusWindow(host); ImGui::SetNavID(host->GetID("##below-combo-probe"),ImGuiNavLayer_Main,host->NavRootFocusScopeId,ImRect{});
			return draw().button;
		};
		auto key=[&](ImGuiKey value) { io.AddKeyEvent(value,true); auto first=draw(); io.AddKeyEvent(value,false); auto second=draw(); return second.popup || second.exit ? second : first; };
		auto open=[&] { idle(2); const auto button=focus(); key(ImGuiKey_F4); return std::pair{button,draw()}; };
		auto [button,opening]=open();
		checks.Expect(opening.popup && opening.opacity>0 && opening.opacity<1,"opt-in popup has a real intermediate opening frame");
		auto complete=idle(20);
		checks.Expect(complete.popup && Near(complete.opacity,1),"below popup reaches a full-opacity endpoint");
		if (complete.popup)
		{
			checks.Expect(complete.popup->Pos.y>=button.Max.y && complete.popup->Pos.x>=button.Min.x-1
				&& complete.popup->Pos.x+complete.popup->Size.x<=io.DisplaySize.x+1
				&& complete.popup->Pos.y+complete.popup->Size.y<=io.DisplaySize.y-Design::Pixels(4)+1,
				"real popup stays below/right of the button and inside available viewport space");
			ImGui::SetScrollY(complete.popup,100*scale); complete=idle(2);
		}
		const float scroll=motion.scroll;
		key(ImGuiKey_Escape); auto closing=idle(2);
		checks.Expect(!closing.popup && closing.exit && closing.opacity>0 && closing.opacity<1,"closing renders a fading non-popup decoration");
		if (closing.exit)
		{
			checks.Expect((closing.exit->Flags&ImGuiWindowFlags_NoInputs)==ImGuiWindowFlags_NoInputs
				&& GImGui->HoveredWindow!=closing.exit && GImGui->NavWindow!=closing.exit && GImGui->ActiveIdWindow!=closing.exit,
				"closing decoration owns neither mouse, navigation nor active input");
			checks.Expect(scroll>0 && Near(closing.exit->Scroll.y,scroll,1),"scrolled popup keeps the same visible row range while fading out");
		}
		// Exit is still visible, but a separate real control accepts a fresh click.
		const auto point=closing.underlying.GetCenter(); draw(point,false); draw(point,true); auto clicked=draw(point,false);
		checks.Expect(clicks==1 && !clicked.changed,"underlying control remains usable while closing decoration fades");
		idle(20); checks.Expect(!draw().exit && Near(motion.reveal.value,0),"closed endpoint removes all decoration");
		// A quick close/open reverses from the current value, rather than resetting to zero.
		auto firstOpen=open().second; idle(5); key(ImGuiKey_Escape); idle(); const float before=motion.reveal.value;
		focus(); const float atReverse=motion.reveal.value; io.AddKeyEvent(ImGuiKey_F4,true); auto reverse=draw(); io.AddKeyEvent(ImGuiKey_F4,false); auto resumed=draw();
		checks.Expect(reverse.popup && Near(reverse.opacity,atReverse,.001F) && resumed.opacity>=reverse.opacity && before>0,
			"reopening reverses continuously from the current closing opacity");
		// Disable animations during motion: both endpoints must settle immediately.
		animated=false; auto instant=draw(); checks.Expect(instant.popup && Near(instant.opacity,1),"global animation off settles opening immediately");
		key(ImGuiKey_Escape); instant=draw(); checks.Expect(!instant.popup && !instant.exit && Near(instant.opacity,0),"global animation off closes immediately without decoration");
		animated=true; rate=1; ++revision; idle(); auto slow=open().second; const float slowOpacity=slow.opacity;
		++revision; idle(); rate=2; auto fast=open().second;
		checks.Expect(fast.opacity>slowOpacity,"popup timing follows existing global animation rate");
		// Selection is committed exactly once; no stale exit control can commit again.
		idle(20); auto live=draw(); const int beforeChanges=changes;
		if (live.popup)
		{
			// 前面的滚动测试会让同名弹层窗口保留滚动位置；回到顶部，保证第 2 项被列表裁剪器提交。
			ImGui::SetScrollY(live.popup,0); live=draw();
			checks.Expect(live.popup!=nullptr,"popup is still open after scrolling back to the top");
			if (live.popup)
			{
			const int item=2; const auto id=ImHashStr(items[item].c_str(),0,ImHashData(&item,sizeof(item),live.popup->ID));
			ImGui::FocusWindow(live.popup); ImGui::SetNavID(id,ImGuiNavLayer_Main,live.popup->NavRootFocusScopeId,ImRect{});
			GImGui->NavCursorVisible=true; // SetNavID 不会像真实方向键导航那样显示焦点，Enter 激活依赖它。
			draw(); key(ImGuiKey_Enter); idle(4);
			checks.Expect(selected==2 && changes==beforeChanges+1,"actual popup selection emits one event despite exit rendering");
			}
		}
		// 底部不足一行时应向上，保留真实可操作列表和同方向的退出动画。
		++revision; idle(); top=io.DisplaySize.y-50*scale; auto shortPopup=open().second;
		checks.Expect(shortPopup.popup && shortPopup.popupBounds.Max.y<=shortPopup.button.Min.y
			&& shortPopup.popupBounds.Min.y>=Design::Pixels(4)-1
			&& shortPopup.popupBounds.GetHeight()>Design::Pixels(Design::ControlHeight),"bottom animated popup opens above with usable rows");
		key(ImGuiKey_Escape); const auto aboveClosing=idle(2);
		checks.Expect(!aboveClosing.popup && aboveClosing.exit && aboveClosing.exit->Pos.y>=Design::Pixels(4)-1
			&& aboveClosing.exit->Pos.y+aboveClosing.exit->Size.y<=shortPopup.button.Min.y
			&& (aboveClosing.exit->Flags&ImGuiWindowFlags_NoInputs)==ImGuiWindowFlags_NoInputs,
			"upward popup exit stays above its anchor and cannot capture input");
		++revision; auto replaced=draw(); checks.Expect(!replaced.popup && !replaced.exit,"language/layout revision retires old popup without stale resources");
		top=260*scale; open(); submit=false; auto omitted=draw();
		checks.Expect(!omitted.popup,"leaving the page retires the unsubmitted scoped popup");
		submit=true; auto returned=draw(); checks.Expect(!returned.popup && !returned.exit,"returning after omission does not resurrect old popup motion");
		idle(20); scoped=false; animated=false; items.resize(4); selected=1;
		// 普通 Combo 不传 motion；必须首帧完整避让，不能等 AutoResize 的下一帧。
		auto openFirstFrame=[&] {
			idle(2); const auto button=focus();
			io.AddKeyEvent(ImGuiKey_F4,true); const auto first=draw();
			io.AddKeyEvent(ImGuiKey_F4,false); draw(); return std::pair{button,first};
		};
		const int beforeMouseChoices=changes;
		top=io.DisplaySize.y-44*scale;
		for (int item=0;item<4;++item)
		{
			auto [anchor,first]=openFirstFrame();
			checks.Expect(first.popup && first.popupBounds.Max.y<=anchor.Min.y
				&& first.popupBounds.Min.y>=Design::Pixels(4)-1,
				"ordinary bottom Combo opens fully above on its first popup frame");
			if (!first.popup) continue;
			const auto id=ImHashStr(items[item].c_str(),0,ImHashData(&item,sizeof(item),first.popup->ID));
			ImGui::FocusWindow(first.popup); ImGui::SetNavID(id,ImGuiNavLayer_Main,first.popup->NavRootFocusScopeId,ImRect{});
			GImGui->NavCursorVisible=true; draw();
			checks.Expect(GImGui->NavId==id && GImGui->NavIdIsAlive,"actual upward option registers its navigation rectangle");
			const auto choice=ImGui::WindowRectRelToAbs(first.popup,first.popup->NavRectRel[ImGuiNavLayer_Main]);
			checks.Expect(choice.Min.y>=Design::Pixels(4)-1 && choice.Max.y<=io.DisplaySize.y-Design::Pixels(4)+1,
				"every ordinary upward option is inside the client and mouse reachable");
			const auto optionPoint=choice.GetCenter(); draw(optionPoint,false); draw(optionPoint,true); draw(optionPoint,false); idle(2);
			checks.Expect(selected==item && changes==beforeMouseChoices+item+1,
				"mouse selects each of four upward options exactly once, including the last");
		}
		top=40*scale; auto [upperAnchor,downward]=openFirstFrame();
		checks.Expect(downward.popup && downward.popupBounds.Min.y>=upperAnchor.Max.y,
			"ordinary Combo keeps downward placement when its full list fits");
		io.DisplaySize.y=300*scale; top=io.DisplaySize.y-44*scale; const auto resized=draw();
		checks.Expect(resized.popup && resized.popupBounds.Min.y>=Design::Pixels(4)-1
			&& resized.popupBounds.Max.y<=top,
			"an open ordinary Combo recomputes upward placement during a client resize");
		key(ImGuiKey_Escape); idle(2);
		io.DisplaySize.y=220*scale; top=100*scale; items.clear();
		for (int item=0;item<12;++item) items.push_back("Option "+std::to_string(item));
		const auto limited=openFirstFrame().second; idle(3); const auto scrolled=draw();
		checks.Expect(limited.popup && scrolled.popup && scrolled.popup->ScrollMax.y>0
			&& scrolled.popupBounds.Min.y>=Design::Pixels(4)-1 && scrolled.popupBounds.Max.y<=io.DisplaySize.y-Design::Pixels(4)+1,
			"when neither side fits the full list, the larger side stays bounded and scrollable");
		const int beforeEnd=changes; key(ImGuiKey_End); key(ImGuiKey_Enter); idle(2);
		checks.Expect(selected==11 && changes==beforeEnd+1,"End and Enter reach the final row in a height-limited upward list");
		idle(); io.ConfigFlags=oldFlags; io.ConfigInputTrickleEventQueue=oldTrickle; io.DisplaySize=oldSize;
		Design::ConfigureRowAnimations(0,false,1);
		std::cout<<"[BelowComboPopup] scale="<<scale<<" changes="<<changes<<" underlying-clicks="<<clicks<<'\n';
	}


	void CheckCursorPageControls(Checks& checks, ImFont* regular, ImFont* strong, ImFont* icons, float scale)
	{
		using namespace Design;
		BindTextFonts(regular, strong); ImFluent::SetIconFont(icons); ApplyPalette(false);
		auto& io = ImGui::GetIO(); const auto oldSize = io.DisplaySize; const auto oldFlags = io.ConfigFlags;
		const bool oldTrickle = io.ConfigInputTrickleEventQueue;
		io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard; io.ConfigInputTrickleEventQueue = false;
		const ImVec2 outside(-100, -100);
		for (float width : { 340.0F, 780.0F })
		{
			CursorPageDraft draft; draft.injectedAvailable = false; bool bottomCase = false;
			ImGuiWindow* host = nullptr; int edits = 0; ImRect note;
			std::array<int, 4> opacityEdits{}, opacityResets{};
			std::array<bool, 4> opacityActiveSeen{};
			int darkPreviewVertices = 0, quarterInkVertices = 0;
			auto draw = [&](ImVec2 mouse = ImVec2(-100, -100)) {
				io.DisplaySize = { (width + 32) * scale, (bottomCase ? 480 : 2400) * scale }; io.AddMousePosEvent(mouse.x, mouse.y);
				ImGui::NewFrame(); ConfigureRowAnimations(0, false, 1);
				ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(io.DisplaySize);
				ImGui::Begin("##cursor-page-controls-cpu", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
				host = ImGui::GetCurrentWindow(); ImFluent::PushFont(ImFluentTextStyle_Body);
				const auto events = RenderCursorPage(draft);
				edits += events.dotHideOnContact ? 1 : 0;
				for (int index = 0; index < 4; ++index)
				{
					opacityEdits[index] += events.opacityChanged[index] ? 1 : 0;
					opacityResets[index] += events.opacityReset[index] ? 1 : 0;
					opacityActiveSeen[index] |= events.opacityActive[index];
				}
				checks.Expect(!events.back && !events.mouse && !events.touch && !events.screenPen && !events.tablet && !events.injectedMouse,
					"cursor fine control never edits unrelated device preferences");
				note = ImRect(FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX);
				darkPreviewVertices = quarterInkVertices = 0;
				for (const auto& vertex : host->DrawList->VtxBuffer)
				{
					if (vertex.col == GetPalette().notice[ImFluentInfoSeverity_Informational]) note.Add(vertex.pos);
					darkPreviewVertices += vertex.col == IM_COL32(52, 54, 60, 255) ? 1 : 0;
					quarterInkVertices += vertex.col == IM_COL32(255, 15, 0, 64) ? 1 : 0;
				}
				ImFluent::PopFont(); ImGui::End(); ImGui::Render(); CheckDrawData(checks);
			};
			for (int pass = 0; pass < 3; ++pass) draw();
			checks.Expect(draft.dotHideOnContact == 1 && edits == 0, "cursor contact hiding defaults to screen pen without a write event");
			checks.Expect(draft.opacity == CursorPageDraft{}.opacity && darkPreviewVertices == 0,
				"cursor opacity defaults are stable and the light preview has no fixed dark rectangle");
			const auto rowId = ImHashStr("##cursor-dot-hide", 0, host->ID);
			const auto comboId = ImHashStr("##select", 0, rowId);
			auto focusRect = [&](ImGuiID id) {
				ImGui::FocusWindow(host); ImGui::SetNavID(id, ImGuiNavLayer_Main, host->NavRootFocusScopeId, ImRect{});
				GImGui->NavCursorVisible = true; draw();
				checks.Expect(GImGui->NavId == id && GImGui->NavIdIsAlive, "cursor fine control registers actual keyboard navigation");
				return ImGui::WindowRectRelToAbs(host, host->NavRectRel[ImGuiNavLayer_Main]);
			};
			const auto combo = focusRect(comboId);
			// 设备光标说明已按用户要求移除，光标页不再绘制蓝色信息块。
			checks.Expect(note.Min.y > note.Max.y,
				"cursor page no longer draws the removed blue device-cursor notice");
			checks.Expect(combo.Min.x >= host->Pos.x && combo.Max.x <= host->Pos.x + host->Size.x
				&& host->ScrollMax.x == 0, "cursor fine control fits both narrow and wide layouts");
			auto chord = [&](ImGuiKey key) { io.AddKeyEvent(key, true); draw(); io.AddKeyEvent(key, false); draw(); };
			auto click = [&](ImVec2 point) {
				draw(point); io.AddMouseButtonEvent(0, true); draw(point);
				io.AddMouseButtonEvent(0, false); draw(point); draw(outside);
			};
			const char* opacityRows[4]{ "##cursor-pen-opacity", "##cursor-highlight-pen-opacity",
				"##cursor-dot-opacity", "##cursor-highlight-dot-opacity" };
			constexpr float opacityDefaults[4]{ 0.50F, 0.50F, 0.25F, 0.50F };
			for (int index = 0; index < 4; ++index)
			{
				const auto before = draft.opacity;
				const auto row = ImHashStr(opacityRows[index], 0, host->ID);
				const auto slider = focusRect(ImHashStr("##slider", 0, row));
				click({ slider.Min.x + 1.0F, slider.GetCenter().y });
				checks.Expect(Near(draft.opacity[index], 0.25F) && opacityActiveSeen[index],
					"actual cursor opacity slider reaches its 25 percent minimum");
				for (int other = 0; other < 4; ++other) if (other != index)
					checks.Expect(Near(draft.opacity[other], before[other]),
						"editing one cursor opacity leaves the other three unchanged");
				click({ std::nextafter(slider.Max.x, slider.Min.x), slider.GetCenter().y });
				checks.Expect(Near(draft.opacity[index], 1.0F) &&
					opacityEdits[index] >= (Near(before[index], 0.25F) ? 1 : 2),
					"actual cursor opacity slider reaches 100 percent and emits edit events");
				// 图标按钮只要求鼠标可用；按 SliderResetAction 的既有间距点击其真实区域。
				const ImVec2 resetCenter{ slider.Max.x + Pixels(12.0F + ControlHeight * 0.5F), slider.GetCenter().y };
				click(resetCenter);
				checks.Expect(Near(draft.opacity[index], opacityDefaults[index]) && opacityResets[index] == 1,
					"cursor opacity reset restores its style-specific default exactly once");
			}
			draft.mouse = 1; draft.opacity[0] = 0.25F; draw();
			checks.Expect(quarterInkVertices > 0, "actual cursor preview uses the edited 25 percent pen fill");
			ApplyPalette(true); draw();
			checks.Expect(darkPreviewVertices > 0, "dark cursor preview retains its existing dark background");
			ApplyPalette(false); draw();
			checks.Expect(darkPreviewVertices == 0, "switching back to light removes the dark preview background");
			for (int mode = 0; mode < 4; ++mode)
			{
				focusRect(comboId); chord(ImGuiKey_F4); chord(ImGuiKey_Home);
				for (int next = 0; next < mode; ++next) chord(ImGuiKey_DownArrow);
				chord(ImGuiKey_Enter); draw();
				checks.Expect(draft.dotHideOnContact == mode && edits == mode + 1,
					"actual cursor combo selects each mode in order and dispatches one write event");
			}
			const int savedEdits = edits;
			for (int invalid : { -1, 4, 99 })
			{
				draft.dotHideOnContact = invalid; draw();
				checks.Expect(draft.dotHideOnContact == 1 && edits == savedEdits,
					"invalid cursor draft modes restore the default without emitting an edit");
			}
			if (width == 780.0F)
			{
				bottomCase = true; draw(); draw(); ImGui::SetScrollY(host, host->ScrollMax.y); draw(); draw();
				const auto bottomAnchor = focusRect(comboId);
				const auto popupId = ImHashStr("##fl_cb_popup", 0, comboId);
				io.AddKeyEvent(ImGuiKey_F4, true); draw(); ImGuiWindow* popup = nullptr;
				for (const auto& open : GImGui->OpenPopupStack) if (open.PopupId == popupId) popup = open.Window;
				checks.Expect(popup && popup->Pos.y >= Pixels(4) - 1 && popup->Pos.y + popup->Size.y <= bottomAnchor.Min.y,
					"actual cursor page at its scroll bottom opens its last Combo upward immediately");
				io.AddKeyEvent(ImGuiKey_F4, false); draw();
				if (popup)
				{
					const int last = 3; const std::string label = IA(I18nKey.SettingsUI.Draw.Cursor.DotHideOnContact.Both);
					const auto id = ImHashStr(label.c_str(), 0, ImHashData(&last, sizeof(last), popup->ID));
					ImGui::FocusWindow(popup); ImGui::SetNavID(id, ImGuiNavLayer_Main, popup->NavRootFocusScopeId, ImRect{});
					GImGui->NavCursorVisible = true; draw();
					checks.Expect(GImGui->NavId == id && GImGui->NavIdIsAlive, "actual last cursor hide option has a live hit rectangle");
					const auto choice = ImGui::WindowRectRelToAbs(popup, popup->NavRectRel[ImGuiNavLayer_Main]);
					const auto point = choice.GetCenter(); draw(point);
					io.AddMouseButtonEvent(0, true); draw(point);
					io.AddMouseButtonEvent(0, false); draw(point);
					checks.Expect(draft.dotHideOnContact == 3 && edits == savedEdits + 1,
						"mouse selects the last option in the real cursor page's bottom Combo exactly once");
				}
			}

		}
		io.ConfigFlags = oldFlags; io.ConfigInputTrickleEventQueue = oldTrickle; io.DisplaySize = oldSize;
		std::cout << "[CursorPage] scale=" << scale << " locale=" << I18n::getA("SettingsUI/Draw/Cursor/N") << '\n';
	}

	void CheckEraserCursorCard(Checks& checks, ImFont* regular, ImFont* strong, ImFont* icons, float scale)
	{
		using namespace Design;
		namespace Cursor = Inkeys::Drawing::Draw3;
		BindTextFonts(regular,strong); ImFluent::SetIconFont(icons);
		auto& io=ImGui::GetIO(); const auto oldSize=io.DisplaySize; const auto oldFlags=io.ConfigFlags;
		const bool oldTrickle=io.ConfigInputTrickleEventQueue;
		io.ConfigFlags|=ImGuiConfigFlags_NavEnableKeyboard; io.ConfigInputTrickleEventQueue=false;
		const auto& keys=I18nKey.SettingsUI.Draw.Cursor.Eraser;
		const char* labels[]{keys.Circle,keys.Rectangle,keys.Square,keys.Grips,keys.Inkeys,keys.Sparkle};
		for(const char* key : { keys.N,keys.Appearance,keys.E,keys.Light,keys.Dark,keys.Circle,keys.Rectangle,keys.Square,keys.Grips,keys.Inkeys,keys.Sparkle })
			checks.Expect(IA(key)!=key,"eraser cursor locale resolves every new key");
		for(bool dark : {false,true}) for(float width : {340.0F,780.0F})
		{
			ApplyPalette(dark); EraserShapeDraft draft;
			std::array<LayoutRect,6> tiles{}; std::array<Cursor::EraserCursorAppearance,6> appearances{};
			std::array<int,6> labelFirst{};
			const std::array<std::string,9> textSamples{IA(keys.Appearance),IA(keys.E),IA(keys.Circle),IA(keys.Rectangle),IA(keys.Square),
				IA(keys.Grips),IA(keys.Inkeys),IA(keys.Sparkle),IA(I18nKey.SettingsUI.Draw.Cursor.PenDevices)};
			const std::array<ImFluentTextStyle,9> textStyles{ImFluentTextStyle_Body,ImFluentTextStyle_Caption,
				ImFluentTextStyle_Caption,ImFluentTextStyle_Caption,ImFluentTextStyle_Caption,ImFluentTextStyle_Caption,
				ImFluentTextStyle_Caption,ImFluentTextStyle_Caption,ImFluentTextStyle_BodyStrong};
			std::array<int,9> textVertices{};
			ImGuiWindow* host=nullptr; std::array<int,3> edits{}; size_t count=0;
			const auto draw=[&](ImVec2 mouse=ImVec2(-100,-100))
			{
				io.DisplaySize={(width+32)*scale,3200*scale};io.AddMousePosEvent(mouse.x,mouse.y);
				ImGui::NewFrame();ConfigureRowAnimations(0,false,1);
				ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize(io.DisplaySize);
				ImGui::Begin("##eraser-cursor-card-cpu",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings);
				host=ImGui::GetCurrentWindow();ImFluent::PushFont(ImFluentTextStyle_Body);count=0;
				// 字体 baked 对象只在有效窗口帧内读取；帧后验证只消费期望顶点数。
				for(size_t sample=0;sample<textSamples.size();++sample)
				{
					ImFluent::PushFont(textStyles[sample]);int visible=0;
					for(const char* cursor=textSamples[sample].c_str();*cursor;)
					{
						unsigned point;cursor+=ImTextCharFromUtf8(&point,cursor,nullptr);
						const auto* glyph=ImGui::GetFontBaked()->FindGlyph(static_cast<ImWchar>(point));
						if(point>=32&&glyph&&glyph->Visible)++visible;
					}
					ImFluent::PopFont();textVertices[sample]=visible*4;
				}
				const auto events=RenderEraserShapePage(draft,[&](const LayoutRect& bounds,Cursor::EraserCursorAppearance appearance){
					if(count<tiles.size()){tiles[count]=bounds;appearances[count]=appearance;labelFirst[count]=host->DrawList->VtxBuffer.Size;}++count;
				});
				edits[0]+=events.eraserShape;edits[1]+=events.eraserPattern;edits[2]+=events.eraserTheme;
				checks.Expect(!events.back,"eraser selector edits only its own draft dimensions");
				ImFluent::PopFont();ImGui::End();ImGui::Render();CheckDrawData(checks);
			};
			for(int frame=0;frame<3;++frame)draw();
			const auto comboId=ImHashStr("##select",0,ImHashStr("##eraser-cursor",0,host->ID));
			ImGui::FocusWindow(host);ImGui::SetNavID(comboId,ImGuiNavLayer_Main,host->NavRootFocusScopeId,ImRect{});draw();
			// 从生产 DrawList 的连续卡片填充顶点定位真实外框，不新增产品测试挂钩。
			auto* list=host->DrawList;
			LayoutRect card{};const int followingFirst=list->VtxBuffer.Size;bool foundCard=false;
			const ImU32 cardRgb=GetPalette().card&~IM_COL32_A_MASK;
			for(int first=0;first<list->VtxBuffer.Size;)
			{
				if((list->VtxBuffer[first].col&~IM_COL32_A_MASK)!=cardRgb){++first;continue;}
				int end=first;LayoutRect surface{FLT_MAX,FLT_MAX,-FLT_MAX,-FLT_MAX};
				while(end<list->VtxBuffer.Size&&(list->VtxBuffer[end].col&~IM_COL32_A_MASK)==cardRgb)
				{
					const auto point=list->VtxBuffer[end++].pos;
					surface.left=(std::min)(surface.left,point.x);surface.right=(std::max)(surface.right,point.x);
					surface.top=(std::min)(surface.top,point.y);surface.bottom=(std::max)(surface.bottom,point.y);
				}
				if(Contains(surface,tiles[0])&&Contains(surface,tiles[5])){card=surface;foundCard=true;break;}
				first=end;
			}
			checks.Expect(foundCard,"actual eraser card surface is present on the eraser shape page");
			const auto expectedVertices=[&](const char* text,ImFluentTextStyle style)
			{
				for(size_t sample=0;sample<textSamples.size();++sample)
					if(textStyles[sample]==style&&textSamples[sample]==text)return textVertices[sample];
				return -1;
			};
			const auto checkInk=[&](const char* text,ImFluentTextStyle style,ImU32 color,int first,int end,
				const LayoutRect& area,const LayoutRect* exclude=nullptr)
			{
				int vertices=0;LayoutRect ink{FLT_MAX,FLT_MAX,-FLT_MAX,-FLT_MAX};std::vector<bool> selected(list->VtxBuffer.Size,false);
				for(int at=first;at<end;++at)
				{
					const auto& vertex=list->VtxBuffer[at];const auto point=vertex.pos;
					if(vertex.col!=color||point.x<area.left-1||point.x>area.right+1||point.y<area.top-1||point.y>area.bottom+1||
						(exclude&&point.x>=exclude->left&&point.x<=exclude->right&&point.y>=exclude->top&&point.y<=exclude->bottom))continue;
					++vertices;selected[at]=true;ink.left=(std::min)(ink.left,point.x);ink.right=(std::max)(ink.right,point.x);
					ink.top=(std::min)(ink.top,point.y);ink.bottom=(std::max)(ink.bottom,point.y);
				}
				bool clipped=false;
				for(const auto& command:list->CmdBuffer)if(!command.UserCallback)
					for(unsigned at=command.IdxOffset;at<command.IdxOffset+command.ElemCount;++at)
					{
						const auto vertex=command.VtxOffset+list->IdxBuffer[at];if(!selected[vertex])continue;
						const auto point=list->VtxBuffer[vertex].pos;
						clipped|=point.x<command.ClipRect.x||point.x>command.ClipRect.z||point.y<command.ClipRect.y||point.y>command.ClipRect.w;
					}
				checks.Expect(vertices==expectedVertices(text,style)&&ink.Width()>0&&!clipped,
					"actual localized eraser text emits every glyph inside its card and submitted clip");
				return ink;
			};
			const auto comboRect=ImGui::WindowRectRelToAbs(host,host->NavRectRel[ImGuiNavLayer_Main]);
			const LayoutRect action{comboRect.Min.x-1,comboRect.Min.y-1,comboRect.Max.x+1,comboRect.Max.y+1};
			const LayoutRect header{card.left,card.top,card.right,tiles[0].top-Pixels(ImFluent::GetStyle().CardPadding+4)};
			const auto titleInk=checkInk(IA(keys.Appearance).c_str(),ImFluentTextStyle_Body,TextPrimary,0,labelFirst[0],header,&action);
			const auto descriptionInk=checkInk(IA(keys.E).c_str(),ImFluentTextStyle_Caption,TextSecondary,0,labelFirst[0],header,&action);
			checks.Expect(Contains(card,titleInk)&&Contains(card,descriptionInk)&&Disjoint(titleInk,descriptionInk)&&
				Disjoint(titleInk,action)&&Disjoint(descriptionInk,action),"actual card title and explanation fit and avoid the theme dropdown");
			for(size_t index=0;index<tiles.size();++index)
			{
				const auto tile=tiles[index];const LayoutRect label{tile.left,tile.bottom+Pixels(6),tile.right,card.bottom};
				const auto ink=checkInk(IA(labels[index]).c_str(),ImFluentTextStyle_Caption,index==0||index==3?TextPrimary:TextSecondary,
					labelFirst[index],index+1<tiles.size()?labelFirst[index+1]:followingFirst,label);
				checks.Expect(Contains(card,ink),"actual preview labels stay in the card");
			}
			checks.Expect(count==6 && host->ScrollMax.x==0,"all six eraser previews fit without horizontal clipping");
			for(size_t index=0;index<tiles.size();++index)
			{
				const auto tile=tiles[index];
				checks.Expect(Near(tile.Width(),72*scale)&&Near(tile.Height(),72*scale)&&
					tile.left>=host->Pos.x&&tile.right<=host->Pos.x+host->Size.x,"preview buttons keep their 72 DIP size at narrow and wide widths");
				const float bottom=tile.bottom+Pixels(6)+TextHeight(IA(labels[index]).c_str(),tile.Width(),ImFluentTextStyle_Caption);
				checks.Expect(bottom<host->Pos.y+host->Size.y,"translated preview labels have their complete measured height");
				for(size_t next=index+1;next<tiles.size();++next)
					if(tiles[next].top>tile.top+1) checks.Expect(tiles[next].top>=bottom+Pixels(8)-1,
						"wrapped preview rows leave space for the full translated label");
			}
			const auto click=[&](size_t index){const auto rect=tiles[index];const ImVec2 center((rect.left+rect.right)/2,(rect.top+rect.bottom)/2);
				draw(center);io.AddMouseButtonEvent(0,true);draw(center);io.AddMouseButtonEvent(0,false);draw(center);draw();};
			for(int index : {1,2,0}){click(index);checks.Expect(draft.eraserShape==index,"clicking each shape updates the actual page draft");}
			for(int index : {1,2,0}){click(index+3);checks.Expect(draft.eraserPattern==index,"clicking each pattern updates the actual page draft");}
			checks.Expect(edits[0]==3&&edits[1]==3&&edits[2]==0,"shape and pattern clicks dispatch exactly one event each");
			const auto selector=ImHashStr("##eraser-cursor-options",0,host->ID);
			const int group=0,index=2;
			const auto option=ImHashStr("##preview",0,ImHashData(&index,sizeof(index),ImHashData(&group,sizeof(group),selector)));
			ImGui::FocusWindow(host);ImGui::SetNavID(option,ImGuiNavLayer_Main,host->NavRootFocusScopeId,ImRect{});
			GImGui->NavCursorVisible=true;draw();
			checks.Expect(GImGui->NavId==option&&GImGui->NavIdIsAlive,"preview buttons participate in real keyboard focus navigation");
			const auto chord=[&](ImGuiKey key){io.AddKeyEvent(key,true);draw();io.AddKeyEvent(key,false);draw();};
			chord(ImGuiKey_Space);checks.Expect(draft.eraserShape==2&&edits[0]==4,"keyboard activation selects the focused shape");
			const auto combo=ImHashStr("##select",0,ImHashStr("##eraser-cursor",0,host->ID));
			ImGui::FocusWindow(host);ImGui::SetNavID(combo,ImGuiNavLayer_Main,host->NavRootFocusScopeId,ImRect{});draw();
			chord(ImGuiKey_F4);chord(ImGuiKey_End);chord(ImGuiKey_Enter);draw();
			checks.Expect(draft.eraserTheme==1&&edits[2]==1,"light and dark dropdown updates only the eraser appearance theme");
			for(size_t item=0;item<6;++item)
				checks.Expect(appearances[item].theme==Cursor::EraserCursorTheme::Dark&&
					(item<3?appearances[item].pattern==static_cast<Cursor::EraserCursorPattern>(draft.eraserPattern):
					appearances[item].shape==static_cast<Cursor::EraserShape>(draft.eraserShape)),
					"every preview receives the selected shape or pattern and independent eraser theme");
		}
		{
			// 手掌页“橡皮光标”分类：4 个形状预览（跟随默认 + 三形状），明暗/纹样只读取全局草稿。
			const auto& palmKeys=I18nKey.SettingsUI.Draw.Eraser.PalmEraser;
			for(const char* key : { palmKeys.CursorNoticeTitle,palmKeys.CursorNoticeDescription,palmKeys.Shape,palmKeys.ShapeDescription,palmKeys.FollowDefault })
				checks.Expect(IA(key)!=key,"palm eraser cursor locale resolves every new key");
			ApplyPalette(false);PalmEraserDraft draft;draft.eraserShape=1;draft.eraserPattern=2;draft.eraserTheme=1;
			std::array<LayoutRect,4> tiles{};std::array<Cursor::EraserCursorAppearance,4> appearances{};size_t count=0;int edits=0;
			ImGuiWindow* host=nullptr;bool sizeModeVisible=false,sizeMethodVisible=false,sizeMultiplierVisible=false;
			std::array<int,3> methodEdits{};int modeEdits=0,multiplierEdits=0,multiplierResets=0;
			const auto draw=[&](ImVec2 mouse=ImVec2(-100,-100))
			{
				io.DisplaySize={812*scale,3200*scale};io.AddMousePosEvent(mouse.x,mouse.y);
				ImGui::NewFrame();ConfigureRowAnimations(0,false,1);
				ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize(io.DisplaySize);
				ImGui::Begin("##palm-eraser-shape-cpu",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings);
				host=ImGui::GetCurrentWindow();ImFluent::PushFont(ImFluentTextStyle_Body);count=0;
				const auto events=RenderPalmEraser(draft,[&](const LayoutRect& bounds,Cursor::EraserCursorAppearance appearance){
					if(count<tiles.size()){tiles[count]=bounds;appearances[count]=appearance;}++count;});
				edits+=events.shapeChanged;modeEdits+=events.sizeModeChanged;
				for(size_t index=0;index<methodEdits.size();++index)methodEdits[index]+=events.sizeMethodsChanged[index];
				multiplierEdits+=events.sizeMultiplierChanged;multiplierResets+=events.sizeMultiplierReset;
				const auto seen=[&](const char* row){return host->StateStorage.GetInt(
					ImHashStr("##description-frame",0,ImHashStr(row,0,host->ID)),-1)==ImGui::GetFrameCount();};
				sizeModeVisible=seen("##palm-eraser-size-mode");sizeMethodVisible=seen("##palm-eraser-size-method");
				sizeMultiplierVisible=seen("##palm-eraser-size-multiplier");
				ImFluent::PopFont();ImGui::End();ImGui::Render();CheckDrawData(checks);
			};
			for(int frame=0;frame<3;++frame)draw();
			checks.Expect(count==4,"palm page shows follow-default plus three shape previews");
			checks.Expect(appearances[0].shape==Cursor::EraserShape::Rectangle&&appearances[3].shape==Cursor::EraserShape::Square&&
				appearances[2].pattern==Cursor::EraserCursorPattern::Sparkle&&appearances[1].theme==Cursor::EraserCursorTheme::Dark,
				"palm previews use the default shape for follow and the global pattern and theme");
			const auto click=[&](size_t index){const auto rect=tiles[index];const ImVec2 center((rect.left+rect.right)/2,(rect.top+rect.bottom)/2);
				draw(center);io.AddMouseButtonEvent(0,true);draw(center);io.AddMouseButtonEvent(0,false);draw(center);draw();};
			click(3);checks.Expect(draft.shape==2&&edits==1,"clicking a palm shape selects an independent shape");
			click(0);checks.Expect(draft.shape==-1&&edits==2,"clicking follow default restores following the regular eraser");
			checks.Expect(sizeModeVisible&&sizeMethodVisible&&sizeMultiplierVisible,
				"dynamic palm size shows both the method and multiplier controls");
			const auto focus=[&](const char* row,const char* control){
				const auto id=ImHashStr(control,0,ImHashStr(row,0,host->ID));
				ImGui::FocusWindow(host);ImGui::SetNavID(id,ImGuiNavLayer_Main,host->NavRootFocusScopeId,ImRect{});
				GImGui->NavCursorVisible=true;draw();
				checks.Expect(GImGui->NavId==id&&GImGui->NavIdIsAlive,"palm size control registers real keyboard navigation");
				return ImGui::WindowRectRelToAbs(host,host->NavRectRel[ImGuiNavLayer_Main]);};
			const auto chord=[&](ImGuiKey key){io.AddKeyEvent(key,true);draw();io.AddKeyEvent(key,false);draw();};
			focus("##palm-eraser-size-mode","##select");chord(ImGuiKey_F4);chord(ImGuiKey_End);chord(ImGuiKey_Enter);draw();
			checks.Expect(draft.sizeMode==2&&modeEdits==1&&sizeModeVisible&&!sizeMethodVisible&&!sizeMultiplierVisible,
				"fixed palm size hides method and multiplier without hiding its mode control");
			draft.sizeMode=1;draw();
			checks.Expect(!sizeMethodVisible&&!sizeMultiplierVisible,"follow-default fixed palm size hides dynamic controls");
			focus("##palm-eraser-size-mode","##select");chord(ImGuiKey_F4);chord(ImGuiKey_Home);chord(ImGuiKey_Enter);draw();
			checks.Expect(draft.sizeMode==0&&modeEdits==2&&sizeMethodVisible&&sizeMultiplierVisible,
				"returning to dynamic palm size restores its controls with one mode event");
			const char* methodKeys[3][4]{
				{palmKeys.MethodEllipseArea,palmKeys.MethodRectangleArea,palmKeys.MethodInscribedCircle,palmKeys.MethodCircumscribedCircle},
				{palmKeys.MethodRectangleArea,palmKeys.MethodEllipseArea,palmKeys.MethodInscribedRectangle,palmKeys.MethodCircumscribedRectangle},
				{palmKeys.MethodEllipseArea,palmKeys.MethodRectangleArea,palmKeys.MethodInscribedSquare,palmKeys.MethodCircumscribedSquare}};
			for(const bool follow : {false,true})for(int shape=0;shape<3;++shape)
			{
				draft.shape=follow?-1:shape;draft.eraserShape=follow?shape:(shape+1)%3;draft.sizeMethods={};draw();
				const auto before=methodEdits;
				focus("##palm-eraser-size-method","##select");chord(ImGuiKey_F4);draw();
				ImGuiWindow* popup=GImGui->OpenPopupStack.empty()?nullptr:GImGui->OpenPopupStack.back().Window;
				checks.Expect(popup!=nullptr,"palm size method opens the actual option popup");
				if(!popup)continue;
				for(int option=0;option<4;++option)
				{
					std::string label=IA(methodKeys[shape][option]);
					if(option==0)label+=IA(I18nKey.SettingsUI.Design.RecommendedSuffix);
					const auto id=ImHashStr(label.c_str(),0,ImHashData(&option,sizeof(option),popup->ID));
					ImGui::FocusWindow(popup);ImGui::SetNavID(id,ImGuiNavLayer_Main,popup->NavRootFocusScopeId,ImRect{});draw();
					checks.Expect(GImGui->NavId==id&&GImGui->NavIdIsAlive,
						"palm method options match the effective explicit or followed shape and recommended order");
				}
				chord(ImGuiKey_Enter);draw();
				for(int index=0;index<3;++index)checks.Expect(draft.sizeMethods[index]==(index==shape?3:0)&&
					methodEdits[index]==before[index]+(index==shape?1:0),
					"changing a palm size method writes only the effective shape method and one event");
			}
			// 手掌大小分组：三行按序不重叠且不越出页面；下拉框须完整容纳每个本地化选项（含推荐后缀），不靠截断。
			const auto fits=[&](const std::string& label,const ImRect& select){
				const bool result=Design::ControlTextWidth(label.c_str())+Pixels(40.0F)<=select.GetWidth()+.5F;
				if(!result)std::cerr<<"[PalmSizeFit] scale="<<scale<<" text="<<label<<" textPx="<<Design::ControlTextWidth(label.c_str())
					<<" selectPx="<<select.GetWidth()<<std::endl;
				return result;};
			for(int shape=0;shape<3;++shape)
			{
				draft.shape=shape;draft.sizeMode=0;draw();
				const auto mode=focus("##palm-eraser-size-mode","##select");
				const auto method=focus("##palm-eraser-size-method","##select");
				const auto slider=focus("##palm-eraser-size-multiplier","##slider");
				checks.Expect(mode.GetHeight()>0&&method.GetHeight()>0&&slider.GetHeight()>0&&
					mode.Max.y<=method.Min.y&&method.Max.y<=slider.Min.y,
					"palm size rows keep mode, method and multiplier in order without overlap");
				for(const auto& rect:{mode,method,slider})
					checks.Expect(rect.Min.x>=host->InnerRect.Min.x-.5F&&rect.Max.x<=host->InnerRect.Max.x+.5F,
						"palm size controls stay inside the actual page width");
				for(int option=0;option<4;++option)
				{
					std::string label=IA(methodKeys[shape][option]);
					if(option==0)label+=IA(I18nKey.SettingsUI.Design.RecommendedSuffix);
					checks.Expect(fits(label,method),"palm size method dropdown fits every localized option without truncation");
				}
				for(const auto& label:{IA(palmKeys.SizeModeDynamic)+IA(I18nKey.SettingsUI.Design.RecommendedSuffix),
					IA(palmKeys.SizeModeFollowDefault),IA(palmKeys.SizeModeFixed)})
					checks.Expect(fits(label,mode),"palm size mode dropdown fits every localized option without truncation");
			}
			draft.shape=-1;
			draft.sizeMultiplierPercent=250;draw();
			// 图标按钮只要求鼠标可用；与透明度用例一样按 SliderResetAction 的既有间距点击真实区域。
			const auto slider=focus("##palm-eraser-size-multiplier","##slider");
			const ImVec2 center{slider.Max.x+Pixels(12.0F+ControlHeight*0.5F),slider.GetCenter().y};
			draw(center);io.AddMouseButtonEvent(0,true);draw(center);io.AddMouseButtonEvent(0,false);draw(center);draw();
			checks.Expect(draft.sizeMultiplierPercent==100&&multiplierEdits==1&&multiplierResets==1,
				"palm size multiplier icon reset writes 100 percent with one edit event");
		}
		io.ConfigFlags=oldFlags;io.ConfigInputTrickleEventQueue=oldTrickle;io.DisplaySize=oldSize;ApplyPalette(false);
	}

	void CheckPptIdleFadeScopes(Checks& checks, ImFont* regular, ImFont* strong, ImFont* icons, float scale)
	{
		using namespace Design;
		BindTextFonts(regular, strong); ImFluent::SetIconFont(icons); ApplyPalette(false);
		auto& io = ImGui::GetIO(); const auto oldSize = io.DisplaySize; const auto oldFlags = io.ConfigFlags;
		const bool oldTrickle = io.ConfigInputTrickleEventQueue;
		io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard; io.ConfigInputTrickleEventQueue = false;
		const ImVec2 outside(-100, -100);
		const auto& keys = I18nKey.SettingsUI.PlugIn.PPTHelper.WidgetDisplay;
		std::vector<std::string> items{ IA(keys.IdleFadeOff) };
		for (int seconds : { 5, 10, 15, 30 }) items.push_back(std::vformat(IA(keys.IdleFadeSeconds), std::make_format_args(seconds)));
		for (float width : { 340.0F, 780.0F })
		{
			PptIdleFadeDraft draft; ImGuiWindow* host = nullptr; LayoutRect card{}; PageMotionState motion;
			std::array<int, 3> edits{}; int timeEdits = 0;
			bool scrollCase = false; float scrollRequest = -1, anchorY = 0;
			auto values = [&] { return std::array{ draft.bottomPair, draft.middlePair, draft.mainBar }; };
			auto draw = [&](ImVec2 mouse, bool down, bool animated = false) {
				io.DisplaySize = { (width + 32) * scale, (scrollCase ? 320 : 900) * scale };
				io.AddMousePosEvent(mouse.x, mouse.y); io.AddMouseButtonEvent(0, down);
				ImGui::NewFrame(); ConfigureRowAnimations(animated ? .03F : 0, animated, 1);
				ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(io.DisplaySize);
				if (scrollRequest >= 0) { ImGui::SetNextWindowScroll({ 0, scrollRequest }); scrollRequest = -1; }
				ImGui::Begin("##ppt-idle-fade-scopes-cpu", nullptr,
					ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
				host = ImGui::GetCurrentWindow(); ImFluent::PushFont(ImFluentTextStyle_Body);
				ConfigurePageMotion(motion, 1701, false); BeginPageMotion(motion);
				if (scrollCase) ImGui::Dummy({ 1, Pixels(480) });
				const auto origin = ImGui::GetCursorScreenPos(); const float rowWidth = ImGui::GetContentRegionAvail().x;
				const auto events = RenderPptIdleFadeRow(draft, items);
				card = { origin.x, origin.y, origin.x + rowWidth, ImGui::GetCursorScreenPos().y - Pixels(RowGap) };
				const std::array changed{ events.bottomPair, events.middlePair, events.mainBar };
				for (int index = 0; index < 3; ++index) edits[index] += changed[index] ? 1 : 0;
				timeEdits += events.timeout ? 1 : 0;
				for (auto* window : GImGui->Windows)
					checks.Expect(!(window->Active && window->ParentWindow == host
						&& window->ChildId == host->GetID("##ppt-idle-fade-scopes")),
						"PPT scopes share the timeout row without a second child card or title");
				if (scrollCase)
				{
					ImGui::Dummy({ 1, Pixels(300) }); anchorY = ImGui::GetCursorScreenPos().y;
					ImGui::Dummy({ 1, Pixels(32) }); ImGui::Dummy({ 1, Pixels(480) });
				}
				EndPageMotion(); ImFluent::PopFont(); ImGui::End(); ImGui::Render(); CheckDrawData(checks);
				return changed;
			};
			for (int pass = 0; pass < 3; ++pass) draw(outside, false);
			checks.Expect(values() == std::array{ true, true, false } && draft.timeoutIndex == 2
				&& edits == std::array{ 0, 0, 0 } && timeEdits == 0,
				"PPT timeout/scopes retain their defaults without emitting a write event");
			const auto rowId = ImHashStr("##ppt-idle-fade", 0, host->ID);
			const auto scopeId = ImHashStr("##ppt-idle-fade-scopes", 0, rowId);
			auto focusRect = [&](ImGuiID id) {
				ImGui::FocusWindow(host); ImGui::SetNavID(id, ImGuiNavLayer_Main, host->NavRootFocusScopeId, ImRect{});
				GImGui->NavCursorVisible = true; draw(outside, false);
				checks.Expect(GImGui->NavId == id && GImGui->NavIdIsAlive, "PPT inline item registers actual keyboard navigation");
				return ImGui::WindowRectRelToAbs(host, host->NavRectRel[ImGuiNavLayer_Main]);
			};
			std::array<ImRect, 3> choices;
			for (int index = 0; index < 3; ++index)
			{
				choices[index] = focusRect(ImHashStr("###scope", 0, ImHashData(&index, sizeof(index), scopeId)));
				const auto& rect = choices[index];
				checks.Expect(rect.GetWidth() > 0 && rect.GetHeight() > 0 && rect.Min.x >= card.left
					&& rect.Max.x <= card.right && rect.Min.y >= card.top && rect.Max.y <= card.bottom + 1,
					"localized scope labels and dock-only note remain within the shared parent card");
			}
			auto click = [&](int index) {
				const auto point = choices[index].GetCenter();
				draw(point, false); draw(point, true); const auto changed = draw(point, false); draw(outside, false);
				return changed;
			};
			for (int index = 0; index < 3; ++index)
			{
				for (int other = index + 1; other < 3; ++other)
					checks.Expect(!choices[index].Overlaps(choices[other]), "PPT scope hit rectangles do not overlap");
				const auto before = values(); const auto changed = click(index); const auto after = values();
				for (int item = 0; item < 3; ++item)
					checks.Expect(after[item] == (item == index ? !before[item] : before[item])
						&& changed[item] == (item == index) && edits[item] == (item <= index ? 1 : 0),
						"a PPT scope click changes only its preference and dispatches once");
			}
			click(2);
			checks.Expect(values() == std::array{ false, false, false }, "PPT scopes permit deselecting all regions");
			const auto saved = values(); const auto savedEdits = edits; const float expandedHeight = card.Height();
			const auto comboId = ImHashStr("##select", 0, rowId);
			auto chord = [&](ImGuiKey key) { io.AddKeyEvent(key, true); draw(outside, false); io.AddKeyEvent(key, false); draw(outside, false); };
			focusRect(comboId); chord(ImGuiKey_F4); chord(ImGuiKey_Home); chord(ImGuiKey_Enter); draw(outside, false);
			checks.Expect(draft.timeoutIndex == 0 && timeEdits == 1 && card.Height() < expandedHeight,
				"turning the actual timeout combo off collapses its inline choices and emits one event");
			for (int index = 0; index < 3; ++index) click(index);
			checks.Expect(values() == saved && edits == savedEdits,
				"collapsed choices retain preferences and cannot dispatch edits at old hit positions");
			focusRect(comboId); chord(ImGuiKey_F4); chord(ImGuiKey_End); chord(ImGuiKey_Enter); draw(outside, false); click(2);
			checks.Expect(draft.timeoutIndex == 4 && timeEdits == 2 && !draft.bottomPair && !draft.middlePair && draft.mainBar,
				"reenabling the timeout expands the same card and preserves independently editable preferences");
			if ((I18n::isIdentifying(L"zh-CN") || I18n::isIdentifying(L"en-US")) && scale != 1.5F)
			{
				const auto beforeMotion = values(); const auto beforeEdits = edits;
				const float fullHeight = card.Height(); draft.timeoutIndex = 0;
				draw(outside, false, true); draw(outside, false, true); draw(outside, false, true);
				const float middleHeight = card.Height();
				checks.Expect(middleHeight < fullHeight && !motion.conditions.empty()
					&& motion.conditions.begin()->second.reveal.value > 0 && motion.conditions.begin()->second.reveal.value < 1,
					"idle choices collapse with real intermediate card height and fade progress");
				draft.timeoutIndex = 4; draw(outside, false, true);
				checks.Expect(motion.conditions.begin()->second.reveal.value > 0
					&& motion.conditions.begin()->second.reveal.value < 1 && card.Height() < fullHeight
					&& std::abs(card.Height() - middleHeight) < Pixels(64), "reversing inline motion keeps its current intermediate state");
				for (int frame = 0; frame < 12; ++frame) draw(outside, false, true);
				checks.Expect(std::abs(card.Height() - fullHeight) <= 1, "inline expansion reaches the full parent-card height");
				draft.timeoutIndex = 0;
				for (int frame = 0; frame < 12; ++frame) draw(outside, false, true);
				const float closedHeight = card.Height();
				checks.Expect(closedHeight < middleHeight && values() == beforeMotion && edits == beforeEdits,
					"animated collapse removes the inline region without changing any preference");
				draft.timeoutIndex = 4; draw(outside, false);
				checks.Expect(std::abs(card.Height() - fullHeight) <= 1, "disabled animations reveal the inline region immediately");
				// 把整张卡片滚到视口上方，真实后续锚点不能被行末缓存坐标拉回。
				scrollCase = true; draw(outside, false); draw(outside, false);
				scrollRequest = host->Scroll.y + card.bottom + Pixels(200); draw(outside, false); draw(outside, false);
				const float stableAnchor = anchorY;
				checks.Expect(card.bottom < host->ClipRect.Min.y && anchorY > host->ClipRect.Min.y,
					"scroll fixture places the inline row above the viewport and its following anchor within view");
				draft.timeoutIndex = 0;
				for (int frame = 0; frame < 10; ++frame)
				{
					const float previousOccupied = motion.conditions.begin()->second.occupied, previousScroll = host->Scroll.y;
					draw(outside, false, true);
					const float extent = card.bottom + host->Scroll.y - previousScroll
						+ (std::max)(0.0F, previousOccupied - motion.conditions.begin()->second.occupied);
					checks.Expect(extent <= host->ClipRect.Min.y + 1, "collapse fixture stays fully above the viewport before compensation");
					checks.Expect(std::abs(anchorY - stableAnchor) <= 2, "inline collapse above the viewport preserves the following anchor");
				}
				draft.timeoutIndex = 4;
				for (int frame = 0; frame < 10; ++frame)
				{
					const float previousOccupied = motion.conditions.begin()->second.occupied, previousScroll = host->Scroll.y;
					draw(outside, false, true);
					const float extent = card.bottom + host->Scroll.y - previousScroll
						+ (std::max)(0.0F, previousOccupied - motion.conditions.begin()->second.occupied);
					checks.Expect(extent <= host->ClipRect.Min.y + 1, "expansion fixture stays fully above the viewport before compensation");
					if (std::abs(anchorY - stableAnchor) > 2)
						std::cerr << "[PptInlineAnchor] width=" << width << " scale=" << scale << " frame=" << frame
							<< " anchor=" << anchorY << " expected=" << stableAnchor << " scroll=" << host->Scroll.y
							<< " occupied=" << motion.conditions.begin()->second.occupied
							<< " reveal=" << motion.conditions.begin()->second.reveal.value << '\n';
					checks.Expect(std::abs(anchorY - stableAnchor) <= 2, "inline expansion above the viewport preserves the following anchor");
				}
				scrollCase = false; scrollRequest = 0; draw(outside, false);
			}
		}
		io.AddMousePosEvent(outside.x, outside.y); io.AddMouseButtonEvent(0, false);
		io.DisplaySize = oldSize; io.ConfigFlags = oldFlags; io.ConfigInputTrickleEventQueue = oldTrickle;
		ConfigureRowAnimations(0, false, 1);
	}

	void CheckGeneralSections(Checks& checks, ImFont* regular, ImFont* strong, ImFont* icons, float scale)
	{
		Design::BindTextFonts(regular, strong); ImFluent::SetIconFont(icons); Design::ApplyPalette(false);
		// 子页属于哪个页面由导航表推断；按键与快捷键无子页，单独构造目的地。
		const auto Dest = [](Design::Section section) { return Design::NavigationDestination{ Design::PageForSection(section), section }; };
		const Design::NavigationDestination keysPage{ Design::PageId::Keys };
		Design::GeneralDraft draft{ true, 1.37F, false, 5, true, 1, false, false, 4.7F, true };
		draft.iconOrder = 3; draft.expansionDirection = 0;
		auto& io = ImGui::GetIO(); const auto previousFlags = io.ConfigFlags;
		const bool previousTrickle = io.ConfigInputTrickleEventQueue;
		io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard; io.ConfigInputTrickleEventQueue = false;
		io.DisplaySize = ImVec2(1100 * scale, 1600 * scale);
		struct Frame
		{
			Design::GeneralEvents events; LayoutRect lastItem; float height = 0; int vertices = 0, blueVertices = 0;
			bool operation = false, layout = false, collapse = false, shortcuts = false, startupPreview = false, desktopShortcuts = false, startupEffect = false;
			bool uiSize = false, entryAnimation = false, obsoleteSettingZoom = false, barZoom = false, allowMultipleInstances = false, animationRate = false, paintDevice = false;
			bool logs = false, pptAutoDock = false, whiteboardAutoDock = false;
		};
		ImGuiWindow* host = nullptr;
		int modeChanges = 0, entryAnimationChanges = 0, multipleInstanceChanges = 0, startupEffectChanges = 0; std::array<int, 6> shortcutChanges{};
		// 小视口下整组放不下，仅在最后一个目标提交时对齐第一项。
		auto checkGroupAnchor = [&](ImGuiWindow* window)
		{
			Design::RowLocator group;
			static constexpr const char* ids[]{ "first", "last" };
			group.group = ids;
			group.id = ids[0];
			group.scroll = window;
			group.reveal = true;
			const float end = window->InnerRect.GetHeight() + 100.0F;
			Design::SetRowLocator(&group);
			Design::LocateRow("first", { 10, 40 }, { 120, 90 });
			Design::LocateRow("unrelated", { 10, 100 }, { 120, 150 });
			checks.Expect(!group.found && group.matched == 1 && window->ScrollTarget.y == FLT_MAX,
				"group navigation waits for all requested rows and skips unrelated rows");
			Design::LocateRow("last", { 10, end }, { 120, end + 50 });
			Design::SetRowLocator(nullptr);
			checks.Expect(group.found && group.matched == 2 && Near(window->ScrollTargetCenterRatio.y, 0.0F)
				&& Near(window->ScrollTarget.y, 40.0F), "oversized related group scrolls to its first row");
			window->ScrollTarget.y = FLT_MAX;
		};
		checks.Expect(!draft.allowMultipleInstances, "multiple-instance preference is disabled in the initial general draft");
		auto draw = [&](Design::NavigationDestination destination, ImVec2 mouse, bool down)
		{
			io.AddMousePosEvent(mouse.x, mouse.y); io.AddMouseButtonEvent(0, down);
			ImGui::NewFrame(); ImGui::SetNextWindowPos(ImVec2(0, 0)); ImGui::SetNextWindowSize(io.DisplaySize);
			ImGui::Begin("##general-section-cpu", nullptr, ImGuiWindowFlags_NoDecoration
				| ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove);
			host = ImGui::GetCurrentWindow();
			ImFluent::PushFont(ImFluentTextStyle_Body); ImGui::PushID(static_cast<int>(destination.section));
			if (!host->WasActive) checkGroupAnchor(host);
			Design::RowLocator locator;
			if (destination.section == Design::Section::AppearanceStyle) locator.id = "bar-background-opacity";
			if (destination.section == Design::Section::Basic) locator.id = "crash-recover-ink";
			if (destination == keysPage) locator.id = "5/##启用固定快捷键";
			// 用实际窗口行为页检查组定位，确保前面的置顶行不会被选中。
			static constexpr const char* collapseIds[]{ "绘制自动收起", "擦除自动收起", "拖动自动收起", "栏外点击自动收起" };
			if (destination.section == Design::Section::WindowBehavior)
			{
				locator.id = collapseIds[0];
				locator.group = collapseIds;
				locator.scroll = host;
				locator.reveal = true;
			}
			if (locator.id) Design::SetRowLocator(&locator);
			Frame frame; frame.events = Design::RenderGeneral(draft, destination);
			Design::SetRowLocator(nullptr);
			if (locator.id) checks.Expect(locator.found, "search locates rows on the actual settings page without an edit");
			if (!locator.group.empty())
			{
				checks.Expect(locator.matched == 4 && locator.bottom > locator.top + 120 * scale
					&& Near(host->ScrollTargetCenterRatio.y, 0.5F),
					"auto-collapse navigation centers the four real controls together");
				host->ScrollTarget.y = FLT_MAX;
			}
			frame.lastItem = { ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y,
				ImGui::GetItemRectMax().x, ImGui::GetItemRectMax().y };
			frame.height = ImGui::GetCursorPosY();
			// 读取生产 SettingsRow 本帧写入的状态，验证行真正属于对应子页。
			auto rowSeen = [&](const char* row) {
				ImGui::PushID(row); const auto id = ImGui::GetID("##description-frame"); ImGui::PopID();
				return ImGui::GetStateStorage()->GetInt(id, -1) == ImGui::GetFrameCount();
			};
			frame.operation = rowSeen("##选择与穿透"); frame.layout = rowSeen("主栏图标顺序") && rowSeen("主栏展开方向调整");
			frame.desktopShortcuts = rowSeen("desktop-shortcut-create") && rowSeen("desktop-shortcut-correct") && rowSeen("desktop-shortcut-auto-create")
				&& rowSeen("whiteboard-shortcut-create") && rowSeen("whiteboard-shortcut-correct") && rowSeen("whiteboard-shortcut-auto-create");
			frame.collapse = rowSeen("栏外点击自动收起"); frame.startupPreview = rowSeen("startup-preview");
			// 效果选择是加载动画行的内联区，提交标记位于父行 ID 之下。
			ImGui::PushID("startup-preview"); frame.startupEffect = rowSeen("startup-effect"); ImGui::PopID();
			frame.entryAnimation = rowSeen("setting-entry-animation"); frame.animationRate = rowSeen("animation-rate");
			frame.uiSize = rowSeen("##界面尺寸");
			frame.allowMultipleInstances = rowSeen("allow-multiple-instances"); frame.paintDevice = rowSeen("##draw-device");
			frame.obsoleteSettingZoom = rowSeen("setting-zoom"); frame.barZoom = rowSeen("bar-zoom");
			frame.pptAutoDock = rowSeen("##ppt-auto-dock"); frame.whiteboardAutoDock = rowSeen("##whiteboard-auto-dock");
			frame.logs = rowSeen("log-threshold") && rowSeen("log-folder") && rowSeen("log-retention") && rowSeen("log-max-size");
			ImGui::PushID(5); frame.shortcuts = rowSeen("##启用固定快捷键"); ImGui::PopID();
			for (const auto& vertex : host->DrawList->VtxBuffer)
				if (vertex.col == Design::GetPalette().notice[0]) ++frame.blueVertices;
			modeChanges += frame.events.selectModeChanged ? 1 : 0;
			entryAnimationChanges += frame.events.settingEntryAnimationChanged ? 1 : 0;
			startupEffectChanges += frame.events.startupEffectChanged ? 1 : 0;
			multipleInstanceChanges += frame.events.allowMultipleInstancesChanged ? 1 : 0;
			for (int item = 0; item < 6; ++item) shortcutChanges[item] += frame.events.shortcutsChanged[item] ? 1 : 0;
			ImGui::PopID(); ImFluent::PopFont(); ImGui::End(); ImGui::Render();
			frame.vertices = ImGui::GetDrawData()->TotalVtxCount;
			return frame;
		};
		auto noEdits = [](const Design::GeneralEvents& events) {
			return !events.desktopNamePresetChanged && !events.desktopNameCommitted && !events.desktopCorrectChanged && !events.desktopCreateChanged
				&& !events.whiteboardNamePresetChanged && !events.whiteboardNameCommitted && !events.whiteboardCorrectChanged
				&& !events.whiteboardCreateChanged && !events.createWhiteboardShortcut
				&& !events.startupChanged && !events.createShortcut
				&& !events.barZoomChanged && !events.barZoomActive && !events.settingEntryAnimationChanged
				&& !events.edgeLightingChanged && !events.topIntervalChanged && !events.rightClickCloseChanged
				&& !events.safetyModeChanged && !events.crashRecoverInkChanged && !events.allowMultipleInstancesChanged && !events.startupPreviewChanged && !events.startupEffectChanged && !events.animationChanged
				&& !events.dynamicEdgeLightingChanged
				&& !events.startupPlacementChanged && !events.taskbarScaleBaseChanged && !events.sizeModeChanged
				&& !events.pptDockMaskChanged && !events.pptDockDirectionChanged
				&& !events.selectModeChanged && !events.iconOrderChanged && !events.expansionDirectionChanged
				&& std::none_of(events.autoCollapseChanged.begin(), events.autoCollapseChanged.end(), [](bool value) { return value; })
				&& std::none_of(events.shortcutsChanged.begin(), events.shortcutsChanged.end(), [](bool value) { return value; })
				&& !events.statusIndicatorChanged
				&& std::none_of(events.statusIndicatorTypesChanged.begin(), events.statusIndicatorTypesChanged.end(), [](bool value) { return value; })
				&& !events.logThresholdChanged && !events.logRetentionChanged && !events.logMaxSizeChanged && !events.openLogFolder;
		};
		const ImVec2 outside(-100, -100);
		// 每个带子页的页面的各子页，加上无子页的按键页；显示器页只读，不产生编辑事件。
		for (const auto page : { Dest(Design::Section::Basic), Dest(Design::Section::StatusIndicator),
			Dest(Design::Section::DesktopShortcuts), Dest(Design::Section::AppearanceStyle), Dest(Design::Section::AppearanceTheme), Dest(Design::Section::AppearanceAnimation),
			Dest(Design::Section::WindowDesktopScene), Dest(Design::Section::WindowPresentationScene), Dest(Design::Section::WindowBehavior),
			Dest(Design::Section::WindowDisplay), Dest(Design::Section::LogsLog), keysPage })
		{
			const auto section = page.section;
			draw(page, outside, false); const auto frame = draw(page, outside, false);
			checks.Expect(frame.vertices > 0 && noEdits(frame.events), "actual settings subpage renders without creating idle edits");
			checks.Expect(frame.operation == (section == Design::Section::Basic)
				&& frame.paintDevice == (section == Design::Section::Basic)
				&& frame.layout == (section == Design::Section::AppearanceStyle)
				&& frame.collapse == (section == Design::Section::WindowBehavior)
				&& frame.shortcuts == (page.page == Design::PageId::Keys)
				&& frame.desktopShortcuts == (section == Design::Section::DesktopShortcuts)
				&& frame.startupPreview == (section == Design::Section::AppearanceAnimation) && !frame.startupEffect
				&& frame.entryAnimation == (section == Design::Section::AppearanceAnimation)
				&& frame.uiSize == (section == Design::Section::AppearanceStyle)
				&& frame.barZoom == (section == Design::Section::AppearanceStyle) && !frame.obsoleteSettingZoom
				&& frame.allowMultipleInstances == (section == Design::Section::Basic)
				&& frame.logs == (section == Design::Section::LogsLog),
				"settings rows stay in their pages with the new entry-animation mode and no separate Settings zoom");
			checks.Expect(frame.pptAutoDock == (section == Design::Section::WindowPresentationScene) && !frame.whiteboardAutoDock,
				"workspace position page retains PPT auto-dock and removes whiteboard auto-dock");
			if (section == Design::Section::Basic)
				checks.Expect(frame.blueVertices > 0, "actual operation-mode explanation draws the themed blue informational card");
			checks.Expect(draft.startup && Near(draft.barZoom, 1.37F) && draft.settingEntryAnimation == 1
				&& !draft.edgeLighting && draft.topInterval == 5 && draft.rightClickClose && draft.safetyMode == 1
				&& !draft.startupPreview && !draft.animation && Near(draft.animationRate, 4.7F) && draft.dynamicEdgeLighting
				&& draft.selectMode == 0 && draft.iconOrder == 3 && draft.expansionDirection == 0 && !draft.allowMultipleInstances,
				"page filtering and conditional hidden controls preserve every resident draft value");
		}
		auto focus = [&](Design::NavigationDestination destination, const char* row, const char* control, int item = -1, const char* parent = nullptr) {
			const int value = static_cast<int>(destination.section);
			ImGuiID seed = ImHashData(&value, sizeof(value), host->ID);
			if (item >= 0) seed = ImHashData(&item, sizeof(item), seed);
			if (parent) seed = ImHashStr(parent, 0, seed);
			const ImGuiID id = ImHashStr(control, 0, ImHashStr(row, 0, seed));
			ImGui::FocusWindow(host);
			ImGui::SetNavID(id, ImGuiNavLayer_Main, host->NavRootFocusScopeId, ImRect(1, 1, 20, 20));
			GImGui->NavCursorVisible = true;
		};
		auto chord = [&](Design::NavigationDestination destination, ImGuiKey key) {
			io.AddKeyEvent(key, true); auto down = draw(destination, outside, false);
			io.AddKeyEvent(key, false); auto up = draw(destination, outside, false);
			return down.events.startupPreviewChanged || up.events.startupPreviewChanged;
		};
		// 实际键盘输入验证搬移后的控件仍只产生一次原业务事件。
		draw(Dest(Design::Section::Basic), outside, false);
		focus(Dest(Design::Section::Basic), "##选择与穿透", "##select");
		chord(Dest(Design::Section::Basic), ImGuiKey_F4); chord(Dest(Design::Section::Basic), ImGuiKey_Home);
		chord(Dest(Design::Section::Basic), ImGuiKey_DownArrow); chord(Dest(Design::Section::Basic), ImGuiKey_Enter);
		checks.Expect(draft.selectMode == 1 && modeChanges == 1, "relocated operation combo commits its actual selection once");
		const auto previewHidden = draw(Dest(Design::Section::AppearanceAnimation), outside, false);
		focus(Dest(Design::Section::AppearanceAnimation), "startup-preview", "##toggle");
		const bool previewChanged = chord(Dest(Design::Section::AppearanceAnimation), ImGuiKey_Space);
		checks.Expect(draft.startupPreview && previewChanged && !draft.animation && Near(draft.animationRate, 4.7F),
			"appearance loading-animation switch remains independently editable while general animations are disabled");
		const auto previewShown = draw(Dest(Design::Section::AppearanceAnimation), outside, false);
		checks.Expect(!previewHidden.startupEffect && previewShown.startupEffect
			&& previewShown.height > previewHidden.height + 40 * scale,
			"startup effect selector is an inline area of the enabled loading-animation card");
		focus(Dest(Design::Section::AppearanceAnimation), "startup-effect", "##select", -1, "startup-preview");
		chord(Dest(Design::Section::AppearanceAnimation), ImGuiKey_F4); chord(Dest(Design::Section::AppearanceAnimation), ImGuiKey_Home);
		chord(Dest(Design::Section::AppearanceAnimation), ImGuiKey_DownArrow); chord(Dest(Design::Section::AppearanceAnimation), ImGuiKey_DownArrow);
		chord(Dest(Design::Section::AppearanceAnimation), ImGuiKey_Enter);
		checks.Expect(draft.startupEffect == 2 && startupEffectChanges == 1 && draft.startupPreview,
			"startup effect combo selects pixel assembly through the actual keyboard event once");
		focus(Dest(Design::Section::AppearanceAnimation), "startup-preview", "##toggle");
		chord(Dest(Design::Section::AppearanceAnimation), ImGuiKey_Space);
		const auto effectHidden = draw(Dest(Design::Section::AppearanceAnimation), outside, false);
		checks.Expect(!effectHidden.startupEffect && draft.startupEffect == 2 && startupEffectChanges == 1,
			"disabling startup animation hides the selector without resetting its preference");
		focus(Dest(Design::Section::AppearanceAnimation), "startup-preview", "##toggle");
		chord(Dest(Design::Section::AppearanceAnimation), ImGuiKey_Space);
		checks.Expect(draw(Dest(Design::Section::AppearanceAnimation), outside, false).startupEffect && draft.startupEffect == 2,
			"enabling startup animation restores the stored effect");
		draw(Dest(Design::Section::AppearanceAnimation), outside, false);
		focus(Dest(Design::Section::AppearanceAnimation), "setting-entry-animation", "##select");
		chord(Dest(Design::Section::AppearanceAnimation), ImGuiKey_F4); chord(Dest(Design::Section::AppearanceAnimation), ImGuiKey_Home);
		chord(Dest(Design::Section::AppearanceAnimation), ImGuiKey_DownArrow); chord(Dest(Design::Section::AppearanceAnimation), ImGuiKey_DownArrow);
		chord(Dest(Design::Section::AppearanceAnimation), ImGuiKey_Enter);
		checks.Expect(draft.settingEntryAnimation == 2 && entryAnimationChanges == 1
			&& draft.startupPreview && !draft.animation && Near(draft.barZoom, 1.37F),
			"opening-animation combo commits one persistent choice independently of startup preview and the animation switch");
		// 真实安全页控件往返切换，只产生其保存事件，不影响教学安全模式或其他偏好。
		draw(Dest(Design::Section::Basic), outside, false);
		focus(Dest(Design::Section::Basic), "allow-multiple-instances", "##toggle");
		chord(Dest(Design::Section::Basic), ImGuiKey_Space);
		checks.Expect(draft.allowMultipleInstances && multipleInstanceChanges == 1 && draft.safetyMode == 1,
			"actual safety-page switch enables multiple instances with one independent event");
		draw(Dest(Design::Section::Basic), outside, false);
		focus(Dest(Design::Section::Basic), "allow-multiple-instances", "##toggle");
		chord(Dest(Design::Section::Basic), ImGuiKey_Space);
		checks.Expect(!draft.allowMultipleInstances && multipleInstanceChanges == 2 && draft.safetyMode == 1,
			"actual safety-page switch disables future extra instances without changing the safety selection");
		draw(keysPage, outside, false);
		focus(keysPage, "##启用固定快捷键", "##toggle", 5);
		chord(keysPage, ImGuiKey_Space);
		checks.Expect(!draft.shortcuts[5] && shortcutChanges[5] == 1
			&& std::all_of(draft.shortcuts.begin(), draft.shortcuts.begin() + 5, [](bool value) { return value; }),
			"independent shortcuts page toggles only the chosen shortcut and returns one configuration event");
		// 新页实际控件保持独立事件；无效编辑不能误触发创建。
		draw(Dest(Design::Section::DesktopShortcuts), outside, false);
		focus(Dest(Design::Section::DesktopShortcuts), "desktop-shortcut-correct", "##toggle");
		io.AddKeyEvent(ImGuiKey_Space,true); auto desktopDown=draw(Dest(Design::Section::DesktopShortcuts),outside,false);
		io.AddKeyEvent(ImGuiKey_Space,false); auto desktopUp=draw(Dest(Design::Section::DesktopShortcuts),outside,false);
		checks.Expect(!draft.desktopShortcut.correct && !draft.desktopShortcut.create
			&& (desktopDown.events.desktopCorrectChanged || desktopUp.events.desktopCorrectChanged)
			&& !desktopDown.events.desktopCreateChanged && !desktopUp.events.desktopCreateChanged,
			"actual correction switch returns only its independent preference event");
		draft.desktopShortcut.preset=Inkeys::Business::DesktopShortcut::Custom; draft.desktopShortcut.customName="CON";
		auto invalidName=draw(Dest(Design::Section::DesktopShortcuts),outside,false);
		checks.Expect(!invalidName.events.createShortcut && !invalidName.events.desktopNameCommitted
			&& draft.desktopShortcut.customName=="CON", "invalid custom draft remains editable without producing a creation/save event");
		for (float width : {440.0F,1100.0F})
		{
			io.DisplaySize.x=width*scale; draft.desktopShortcut.customName="My Inkeys";
			draw(Dest(Design::Section::DesktopShortcuts),outside,false); draw(Dest(Design::Section::DesktopShortcuts),outside,false);
			ImGuiWindow* card=nullptr;
			for (auto* window : GImGui->Windows) if (strstr(window->Name,"##desktop-shortcut-name") && window->LastFrameActive==ImGui::GetFrameCount()) card=window;
			checks.Expect(card!=nullptr,"desktop shortcut inline name card is actually rendered");
			if (!card) continue;
			checks.Expect((card->Flags & ImGuiWindowFlags_NoBackground) && card->WindowBorderSize == 0
				&& Near(card->WindowPadding.x,0) && Near(card->WindowPadding.y,0),
				"name controls are an unbordered transparent inline child rather than a second card");
			const auto surface = SampleFlatDrawData({card->Pos.x-8*scale,card->Pos.y+16*scale},host->DrawList,0,host->DrawList->VtxBuffer.Size,Design::AppBase);
			const auto expectedSurface = ImGui::ColorConvertU32ToFloat4(Design::Card);
			checks.Expect(Near(surface.visible.x,expectedSurface.x,.01F) && Near(surface.visible.y,expectedSurface.y,.01F)
				&& Near(surface.visible.z,expectedSurface.z,.01F),"create row outer surface extends beside the lower name area");
			const auto dividerY=std::round(card->Pos.y-Design::Pixels(ImFluent::GetStyle().CardPadding));
			// 1px 抗锯齿线使用线条纹理，不是纯白平面三角形；直接检查绘制数据中的描边色顶点横跨整张卡片。
			float lineMin=FLT_MAX, lineMax=-FLT_MAX; const ImU32 strokeRgb=Design::Stroke&0x00FFFFFF;
			for (const auto* list : ImGui::GetDrawData()->CmdLists)
				for (const auto& vertex : list->VtxBuffer)
					if ((vertex.col&0x00FFFFFF)==strokeRgb && (vertex.col>>24)!=0 && std::fabs(vertex.pos.y-dividerY)<=1.5F)
					{ lineMin=(std::min)(lineMin,vertex.pos.x); lineMax=(std::max)(lineMax,vertex.pos.x); }
			const float cardPadding=Design::Pixels(ImFluent::GetStyle().CardPadding);
			checks.Expect(lineMin<=card->Pos.x-cardPadding+2*scale && lineMax>=card->Pos.x+card->Size.x+cardPadding-2*scale,
				"one shared outer card has a real full-width header/body divider");
			auto controlRect=[&](const char* id) {
				ImGui::FocusWindow(card); ImGui::SetNavID(card->GetID(id),ImGuiNavLayer_Main,card->NavRootFocusScopeId,ImRect{});
				draw(Dest(Design::Section::DesktopShortcuts),outside,false);
				checks.Expect(GImGui->NavIdIsAlive,"desktop name control exposes a real stable navigation item");
				return ImGui::WindowRectRelToAbs(card,card->NavRectRel[ImGuiNavLayer_Main]);
			};
			const auto input=controlRect("##desktop-shortcut-custom"), combo=controlRect("##desktop-shortcut-preset");
			checks.Expect(input.Max.x<=combo.Min.x && input.GetWidth()>0 && combo.GetWidth()>0,
				"real custom input stays left of preset combo in narrow and wide windows");
		}
		io.DisplaySize.x=1100*scale;
		draft.desktopShortcut.names.simplifiedChinese=true;
		draft.desktopShortcut.names.presets[2]=L"Inkeys(批注)";
		draft.desktopShortcut.preset=Inkeys::Business::DesktopShortcut::Annotation;
		draft.desktopShortcut.customName="old custom";
		auto desktopDraw=[&] { return draw(Dest(Design::Section::DesktopShortcuts),outside,false); };
		auto nameCard=[&]() -> ImGuiWindow* {
			for (auto* window : GImGui->Windows) if (strstr(window->Name,"##desktop-shortcut-name") && window->LastFrameActive==ImGui::GetFrameCount()) return window;
			return nullptr;
		};
		desktopDraw(); desktopDraw();
		if (auto* card=nameCard())
		{
			ImGui::FocusWindow(card); ImGui::SetNavID(card->GetID("##desktop-shortcut-preset"),ImGuiNavLayer_Main,card->NavRootFocusScopeId,ImRect{});
			desktopDraw();
			io.AddKeyEvent(ImGuiKey_Enter,true); desktopDraw(); io.AddKeyEvent(ImGuiKey_Enter,false); desktopDraw();
			ImGuiWindow* popup=GImGui->OpenPopupStack.empty() ? nullptr : GImGui->OpenPopupStack.back().Window;
			checks.Expect(popup!=nullptr,"actual preset combo opens its selection popup");
			if (popup)
			{
				const int last=4; const auto custom=IA(I18nKey.SettingsUI.DesktopShortcut.CustomName);
				const auto id=ImHashStr(custom.c_str(),0,ImHashData(&last,sizeof(last),popup->ID));
				ImGui::FocusWindow(popup); ImGui::SetNavID(id,ImGuiNavLayer_Main,popup->NavRootFocusScopeId,ImRect{});
				desktopDraw(); io.AddKeyEvent(ImGuiKey_Enter,true); const auto chosen=desktopDraw();
				io.AddKeyEvent(ImGuiKey_Enter,false); desktopDraw();
				checks.Expect(draft.desktopShortcut.preset==Inkeys::Business::DesktopShortcut::Custom
					&& draft.desktopShortcut.customName=="Inkeys(批注)" && chosen.events.desktopNamePresetChanged
					&& !chosen.events.createShortcut,"real preset-to-custom choice seeds the previous visible name without a file action");
			}
		}
		desktopDraw();
		if (auto* card=nameCard(); card && draft.desktopShortcut.preset==Inkeys::Business::DesktopShortcut::Custom)
		{
			auto edit=[&](const char* value) {
				ImGui::FocusWindow(card); ImGui::SetNavID(card->GetID("##desktop-shortcut-custom"),ImGuiNavLayer_Main,card->NavRootFocusScopeId,ImRect{});
				desktopDraw(); const auto point=ImGui::WindowRectRelToAbs(card,card->NavRectRel[ImGuiNavLayer_Main]).GetCenter();
				draw(Dest(Design::Section::DesktopShortcuts),point,false); draw(Dest(Design::Section::DesktopShortcuts),point,true); draw(Dest(Design::Section::DesktopShortcuts),point,false);
				io.AddKeyEvent(ImGuiMod_Ctrl,true); io.AddKeyEvent(ImGuiKey_A,true); desktopDraw();
				io.AddKeyEvent(ImGuiKey_A,false); io.AddKeyEvent(ImGuiMod_Ctrl,false); io.AddInputCharactersUTF8(value);
				return desktopDraw();
			};
			const auto typing=edit("Saved by Enter");
			checks.Expect(draft.desktopShortcut.customName=="Saved by Enter" && !typing.events.desktopNameCommitted && !typing.events.createShortcut,
				"real custom typing updates only the resident draft");
			io.AddKeyEvent(ImGuiKey_Enter,true); const auto enter=desktopDraw(); io.AddKeyEvent(ImGuiKey_Enter,false); const auto enterUp=desktopDraw();
			checks.Expect((enter.events.desktopNameCommitted || enterUp.events.desktopNameCommitted) && !enter.events.createShortcut,
				"real Enter produces the name-save event without creating a shortcut");
			edit("Saved by blur");
			draw(Dest(Design::Section::DesktopShortcuts),{30*scale,30*scale},false);
			const auto blurDown=draw(Dest(Design::Section::DesktopShortcuts),{30*scale,30*scale},true);
			const auto blurUp=draw(Dest(Design::Section::DesktopShortcuts),{30*scale,30*scale},false);
			checks.Expect(draft.desktopShortcut.customName=="Saved by blur" && (blurDown.events.desktopNameCommitted || blurUp.events.desktopNameCommitted)
				&& !blurDown.events.createShortcut,"real focus loss produces the name-save event without a file action");
		}
		// 白板复用相同布局与真实控件，持久化 ID 和应用类不同。
		using ShortcutKind = Inkeys::Business::DesktopShortcut::Kind;
		draw(Dest(Design::Section::DesktopShortcuts),outside,false);
		focus(Dest(Design::Section::DesktopShortcuts),"whiteboard-shortcut-correct","##toggle");
		io.AddKeyEvent(ImGuiKey_Space,true); auto boardDown=desktopDraw();
		io.AddKeyEvent(ImGuiKey_Space,false); auto boardUp=desktopDraw();
		checks.Expect(!draft.whiteboardShortcut.correct && !draft.whiteboardShortcut.create && !draft.desktopShortcut.correct
			&& (boardDown.events.whiteboardCorrectChanged || boardUp.events.whiteboardCorrectChanged)
			&& !boardDown.events.desktopCorrectChanged && !boardUp.events.desktopCorrectChanged,
			"whiteboard correction has an independent real toggle event");
		focus(Dest(Design::Section::DesktopShortcuts),"whiteboard-shortcut-auto-create","##toggle");
		io.AddKeyEvent(ImGuiKey_Space,true); boardDown=desktopDraw();
		io.AddKeyEvent(ImGuiKey_Space,false); boardUp=desktopDraw();
		checks.Expect(draft.whiteboardShortcut.create && !draft.desktopShortcut.create
			&& (boardDown.events.whiteboardCreateChanged || boardUp.events.whiteboardCreateChanged)
			&& !boardDown.events.desktopCreateChanged && !boardUp.events.desktopCreateChanged,
			"whiteboard creation guarantee does not change the application switch");
		draft.whiteboardShortcut.names.simplifiedChinese=true;
		draft.whiteboardShortcut.names.presets[0]=L"Inkeys白板";
		draft.whiteboardShortcut.preset=Inkeys::Business::DesktopShortcut::Default;
		auto boardCard=[&]() -> ImGuiWindow* {
			for (auto* window : GImGui->Windows) if (strstr(window->Name,"##whiteboard-shortcut-name") && window->LastFrameActive==ImGui::GetFrameCount()) return window;
			return nullptr;
		};
		desktopDraw(); desktopDraw();
		if (auto* card=boardCard())
		{
			ImGui::FocusWindow(card); ImGui::SetNavID(card->GetID("##desktop-shortcut-preset"),ImGuiNavLayer_Main,card->NavRootFocusScopeId,ImRect{});
			desktopDraw(); io.AddKeyEvent(ImGuiKey_Enter,true); desktopDraw(); io.AddKeyEvent(ImGuiKey_Enter,false); desktopDraw();
			ImGuiWindow* popup=GImGui->OpenPopupStack.empty() ? nullptr : GImGui->OpenPopupStack.back().Window;
			checks.Expect(popup!=nullptr,"whiteboard preset combo opens with its independent stable ID");
			if (popup)
			{
				const int last=2; const auto custom=IA(I18nKey.SettingsUI.DesktopShortcut.CustomName);
				const auto id=ImHashStr(custom.c_str(),0,ImHashData(&last,sizeof(last),popup->ID));
				ImGui::FocusWindow(popup); ImGui::SetNavID(id,ImGuiNavLayer_Main,popup->NavRootFocusScopeId,ImRect{});
				desktopDraw(); io.AddKeyEvent(ImGuiKey_Enter,true); const auto chosen=desktopDraw();
				io.AddKeyEvent(ImGuiKey_Enter,false); desktopDraw();
				checks.Expect(draft.whiteboardShortcut.preset==Inkeys::Business::DesktopShortcut::WhiteboardCustom
					&& draft.whiteboardShortcut.customName=="Inkeys白板" && chosen.events.whiteboardNamePresetChanged
					&& !chosen.events.desktopNamePresetChanged && !chosen.events.createWhiteboardShortcut,
					"whiteboard custom selection seeds the displayed name using ID2 without file actions");
			}
		}
		else checks.Expect(false,"whiteboard inline name card is actually rendered");
		for (float width : {440.0F,1100.0F})
		{
			io.DisplaySize.x=width*scale; desktopDraw(); desktopDraw();
			if (auto* card=boardCard())
			{
				auto rect=[&](const char* id) {
					ImGui::FocusWindow(card); ImGui::SetNavID(card->GetID(id),ImGuiNavLayer_Main,card->NavRootFocusScopeId,ImRect{});
					desktopDraw(); checks.Expect(GImGui->NavIdIsAlive,"whiteboard name control retains stable navigation identity");
					return ImGui::WindowRectRelToAbs(card,card->NavRectRel[ImGuiNavLayer_Main]);
				};
				const auto input=rect("##desktop-shortcut-custom"), combo=rect("##desktop-shortcut-preset");
				checks.Expect(input.Max.x<=combo.Min.x && input.GetWidth()>0 && combo.GetWidth()>0,
					"whiteboard shares the non-overlapping input/combo layout at narrow and wide widths");
			}
		}
		io.DisplaySize.x=1100*scale;
		draft.desktopShortcut.preset=Inkeys::Business::DesktopShortcut::Custom; draft.desktopShortcut.customName="Shared name";
		draft.whiteboardShortcut.preset=Inkeys::Business::DesktopShortcut::WhiteboardCustom; draft.whiteboardShortcut.customName="Separate board";
		const auto validBoardFrame=desktopDraw();
		draft.whiteboardShortcut.customName="SHARED NAME";
		const auto conflicted=desktopDraw();
		checks.Expect(!Design::IsDesktopShortcutDraftValid(draft.desktopShortcut,draft.whiteboardShortcut)
			&& !Design::IsDesktopShortcutDraftValid(draft.whiteboardShortcut,draft.desktopShortcut)
			&& !conflicted.events.createShortcut && !conflicted.events.createWhiteboardShortcut
			&& !conflicted.events.desktopNameCommitted && !conflicted.events.whiteboardNameCommitted
			&& conflicted.height>validBoardFrame.height,"cross-category case-insensitive conflict shows an inline error for both and suppresses create/save");
		draft.desktopShortcut.lastValidName=L"Shared name";
		draft.whiteboardShortcut.lastValidName=L"Separate board";
		draft.desktopShortcut.customName="Separate board"; draft.whiteboardShortcut.customName="Shared name";
		const auto crossedDrafts=desktopDraw();
		checks.Expect(!Design::IsDesktopShortcutDraftValid(draft.desktopShortcut,draft.whiteboardShortcut)
			&& !Design::IsDesktopShortcutDraftValid(draft.whiteboardShortcut,draft.desktopShortcut)
			&& !crossedDrafts.events.createShortcut && !crossedDrafts.events.createWhiteboardShortcut,
			"two rejected crossed drafts cannot claim the other category's last saved name");
		draft.whiteboardShortcut.customName="CON"; draft.desktopShortcut.customName="SEPARATE BOARD";
		const auto invalidOther=desktopDraw();
		checks.Expect(!Design::IsDesktopShortcutDraftValid(draft.desktopShortcut,draft.whiteboardShortcut)
			&& !invalidOther.events.createShortcut,"an invalid counterpart draft still protects its last valid saved name");
		draft.desktopShortcut.customName="Shared name";
		draft.whiteboardShortcut.customName="Separate board";
		checks.Expect(Design::IsDesktopShortcutDraftValid(draft.desktopShortcut,draft.whiteboardShortcut)
			&& Design::IsDesktopShortcutDraftValid(draft.whiteboardShortcut,draft.desktopShortcut),"correcting either name makes both categories valid again");
		auto hidden = draw(Dest(Design::Section::AppearanceTheme), outside, false);
		draft.animation = true; draft.edgeLighting = true;
		draw(Dest(Design::Section::AppearanceTheme), outside, false);
		const auto shown = draw(Dest(Design::Section::AppearanceTheme), outside, false);
		// 动画速率已迁到实验选项；外观页只增加动态光影行，并保留原速率。
		checks.Expect(shown.height > hidden.height + 40 * scale && !shown.animationRate
			&& draft.dynamicEdgeLighting && Near(draft.animationRate, 4.7F),
			"actual appearance page reveals dynamic lighting, keeps rate in experimental options, and preserves stored values");
		draft.animation = false; draft.edgeLighting = false;
		// 缩放位于外观·样式页最前；用滑块的真实导航矩形定位，“恢复默认”按钮紧挨在其右侧（12 DIP 间隙 + 半个 32 DIP 按钮）。
		draw(Dest(Design::Section::AppearanceStyle), outside, false);
		focus(Dest(Design::Section::AppearanceStyle), "bar-zoom", "##slider");
		draw(Dest(Design::Section::AppearanceStyle), outside, false);
		const auto sliderRect = ImGui::WindowRectRelToAbs(host, host->NavRectRel[ImGuiNavLayer_Main]);
		checks.Expect(GImGui->NavIdIsAlive && sliderRect.GetWidth() > 0 && sliderRect.Min.y < 400 * scale,
			"the scale slider is among the first style-page rows and exposes a real navigation rectangle");
		const ImVec2 slider(sliderRect.Max.x - 40.0F * scale, sliderRect.GetCenter().y);
		draw(Dest(Design::Section::AppearanceStyle), slider, false);
		const auto dragging = draw(Dest(Design::Section::AppearanceStyle), slider, true);
		const auto committed = draw(Dest(Design::Section::AppearanceStyle), slider, false);
		checks.Expect(dragging.events.barZoomActive && !committed.events.barZoomActive
			&& draft.barZoom >= .5F && draft.barZoom <= 2 && !Near(draft.barZoom, 1.37F)
			&& draft.settingEntryAnimation == 2,
			"the style-page scale slider preserves main-bar drag/release behavior");
		const ImVec2 reset(sliderRect.Max.x + 28.0F * scale, sliderRect.GetCenter().y);
		draw(Dest(Design::Section::AppearanceStyle), reset, false);
		draw(Dest(Design::Section::AppearanceStyle), reset, true);
		const auto resetDone = draw(Dest(Design::Section::AppearanceStyle), reset, false);
		checks.Expect(Near(draft.barZoom, 1.0F) && resetDone.events.barZoomChanged && !resetDone.events.barZoomActive,
			"the scale reset button restores 100% through the normal change event");
		// 复用真实行为与安全页，把教学安全的公共 Combo 放到客户区底部，验证跨页面生效。
		{
			const auto behaviorSection = Dest(Design::Section::Basic);
			const auto savedBehavior = draft;
			io.DisplaySize.y = 480 * scale;
			draw(behaviorSection, outside, false); draw(behaviorSection, outside, false);
			ImGui::SetScrollY(host, host->ScrollMax.y); draw(behaviorSection, outside, false);
			focus(behaviorSection, "teaching-safety", "##select"); draw(behaviorSection, outside, false);
			const auto teachingRect = ImGui::WindowRectRelToAbs(host, host->NavRectRel[ImGuiNavLayer_Main]);
			ImGui::SetScrollY(host, (std::max)(0.0F, host->Scroll.y + teachingRect.Max.y - (io.DisplaySize.y - Design::Pixels(24))));
			draw(behaviorSection, outside, false); draw(behaviorSection, outside, false);
			focus(behaviorSection, "teaching-safety", "##select"); draw(behaviorSection, outside, false);
			const auto teachingAnchor = ImGui::WindowRectRelToAbs(host, host->NavRectRel[ImGuiNavLayer_Main]);
			const auto teachingComboId = GImGui->NavId;
			checks.Expect(GImGui->NavIdIsAlive && teachingAnchor.Max.y >= io.DisplaySize.y - Design::Pixels(32),
				"real teaching safety Combo is registered at the client bottom");
			io.AddKeyEvent(ImGuiKey_F4, true); draw(behaviorSection, outside, false);
			ImGuiWindow* teachingPopup = nullptr;
			const auto teachingPopupId = ImHashStr("##fl_cb_popup", 0, teachingComboId);
			for (const auto& teachingOpen : GImGui->OpenPopupStack) if (teachingOpen.PopupId == teachingPopupId) teachingPopup = teachingOpen.Window;
			checks.Expect(teachingPopup && teachingPopup->Pos.y >= Design::Pixels(4) - 1
				&& teachingPopup->Pos.y + teachingPopup->Size.y <= teachingAnchor.Min.y,
				"real teaching safety Combo opens upward completely on its first frame");
			io.AddKeyEvent(ImGuiKey_F4, false); draw(behaviorSection, outside, false);
			if (teachingPopup)
			{
				const int teachingLastItem = 2;
				const auto teachingLastLabel = IA(I18nKey.SettingsUI.Regular.Tentative.SafeMode.Mode3);
				const auto teachingLastId = ImHashStr(teachingLastLabel.c_str(), 0,
					ImHashData(&teachingLastItem, sizeof(teachingLastItem), teachingPopup->ID));
				ImGui::FocusWindow(teachingPopup); ImGui::SetNavID(teachingLastId, ImGuiNavLayer_Main, teachingPopup->NavRootFocusScopeId, ImRect{});
				GImGui->NavCursorVisible = true; draw(behaviorSection, outside, false);
				checks.Expect(GImGui->NavIdIsAlive && GImGui->NavId == teachingLastId, "actual final teaching safety option registers its hit rectangle");
				const auto teachingOptionRect = ImGui::WindowRectRelToAbs(teachingPopup, teachingPopup->NavRectRel[ImGuiNavLayer_Main]);
				checks.Expect(teachingOptionRect.Min.y >= Design::Pixels(4) - 1 && teachingOptionRect.Max.y <= io.DisplaySize.y - Design::Pixels(4) + 1,
					"final teaching safety option is fully inside the client for real mouse selection");
				const auto teachingOptionPoint = teachingOptionRect.GetCenter();
				draw(behaviorSection, teachingOptionPoint, false);
				auto teachingDown = draw(behaviorSection, teachingOptionPoint, true).events;
				auto teachingUp = draw(behaviorSection, teachingOptionPoint, false).events;
				const int teachingEdits = (teachingDown.safetyModeChanged ? 1 : 0) + (teachingUp.safetyModeChanged ? 1 : 0);
				teachingDown.safetyModeChanged = teachingUp.safetyModeChanged = false;
				checks.Expect(draft.safetyMode == 2 && teachingEdits == 1 && noEdits(teachingDown) && noEdits(teachingUp)
					&& draft.autoCollapse == savedBehavior.autoCollapse && draft.topInterval == savedBehavior.topInterval
					&& draft.rightClickClose == savedBehavior.rightClickClose && draft.allowMultipleInstances == savedBehavior.allowMultipleInstances,
					"mouse commits final teaching safety option once without editing other behavior preferences");
			}
		}
		// 同一生产条件行覆盖深浅色和窄布局，隐藏期间不能产生偏好事件。
		for (bool dark : { false, true }) for (float width : { 540.0F, 1100.0F })
		{
			Design::ApplyPalette(dark); io.DisplaySize = ImVec2(width * scale, 1600 * scale);
			draft.startupPreview = false; draw(Dest(Design::Section::AppearanceAnimation), outside, false);
			const auto hiddenEffect = draw(Dest(Design::Section::AppearanceAnimation), outside, false);
			draft.startupPreview = true; draw(Dest(Design::Section::AppearanceAnimation), outside, false);
			const auto visibleEffect = draw(Dest(Design::Section::AppearanceAnimation), outside, false);
			checks.Expect(!hiddenEffect.startupEffect && visibleEffect.startupEffect && draft.startupEffect == 2
				&& !hiddenEffect.events.startupEffectChanged && !visibleEffect.events.startupEffectChanged,
				"startup effect condition preserves selection across themes and narrow layouts without idle edits");
		}
		// StatusIndicatorControls：复用本页真实 ID/导航矩形回放；追加在既有按控件次序定位的测试之后。
		{
			const auto section = Dest(Design::Section::StatusIndicator);
			draft.statusIndicator = true; draft.statusIndicatorTypes = { true, false, true };
			draw(section, outside, false); draw(section, outside, false);
			const int sectionValue = static_cast<int>(section.section);
			const auto groupId = ImHashStr("##status-indicator-types", 0, ImHashData(&sectionValue, sizeof(sectionValue), host->ID));
			ImGuiWindow* types = nullptr;
			for (auto* candidate : GImGui->Windows)
				if (candidate->Active && candidate->ParentWindow == host && candidate->ChildId == groupId) types = candidate;
			checks.Expect(types != nullptr, "StatusIndicatorControls: actual type checkbox card exists");
			std::array<ImRect, 3> choices{};
			if (types) for (int index = 0; index < 3; ++index)
			{
				const auto id = ImHashStr("###device", 0, types->GetID(index));
				ImGui::FocusWindow(types); ImGui::SetNavID(id, ImGuiNavLayer_Main, types->NavRootFocusScopeId, ImRect{});
				GImGui->NavCursorVisible = true; draw(section, outside, false);
				checks.Expect(GImGui->NavId == id && GImGui->NavIdIsAlive,
					"StatusIndicatorControls: actual checkbox registers navigation");
				choices[index] = ImGui::WindowRectRelToAbs(types, types->NavRectRel[ImGuiNavLayer_Main]);
			}
			auto toggleMaster = [&] {
				draw(section, outside, false); focus(section, "status-indicator", "##toggle");
				io.AddKeyEvent(ImGuiKey_Space, true); auto down = draw(section, outside, false).events;
				io.AddKeyEvent(ImGuiKey_Space, false); auto up = draw(section, outside, false).events;
				const int changes = (down.statusIndicatorChanged ? 1 : 0) + (up.statusIndicatorChanged ? 1 : 0);
				down.statusIndicatorChanged = up.statusIndicatorChanged = false;
				checks.Expect(changes == 1 && noEdits(down) && noEdits(up),
					"StatusIndicatorControls: master toggles once with no type or unrelated event");
			};
			const auto mixed = draft.statusIndicatorTypes;
			toggleMaster();
			checks.Expect(!draft.statusIndicator && draft.statusIndicatorTypes == mixed,
				"StatusIndicatorControls: disabling master preserves mixed checks");
			// 点击隐藏前的三个真实命中位置，验证总开关关闭时不能修改子项。
			if (types) for (const auto& rect : choices)
			{
				const auto point = rect.GetCenter(); draw(section, point, false);
				const auto down = draw(section, point, true).events, up = draw(section, point, false).events;
				checks.Expect(noEdits(down) && noEdits(up) && !draft.statusIndicator && draft.statusIndicatorTypes == mixed,
					"StatusIndicatorControls: hidden type controls cannot edit preferences");
			}
			toggleMaster(); draw(section, outside, false);
			checks.Expect(draft.statusIndicator && draft.statusIndicatorTypes == mixed,
				"StatusIndicatorControls: restoring master restores mixed checks");
			if (types) for (int index = 0; index < 3; ++index)
			{
				const auto before = draft.statusIndicatorTypes;
				const auto point = choices[index].GetCenter(); draw(section, point, false);
				auto down = draw(section, point, true).events, up = draw(section, point, false).events;
				const int changes = (down.statusIndicatorTypesChanged[index] ? 1 : 0) + (up.statusIndicatorTypesChanged[index] ? 1 : 0);
				down.statusIndicatorTypesChanged[index] = up.statusIndicatorTypesChanged[index] = false;
				auto expected = before; expected[index] = !expected[index];
				checks.Expect(changes == 1 && noEdits(down) && noEdits(up) && draft.statusIndicator
					&& draft.statusIndicatorTypes == expected,
					"StatusIndicatorControls: each checkbox emits only its own event once");
			}
			checks.Expect(noEdits(draw(section, outside, false).events), "StatusIndicatorControls: settled page emits no repeated edits");
		}
		Design::ApplyPalette(false);
		io.ConfigFlags = previousFlags; io.ConfigInputTrickleEventQueue = previousTrickle;
		io.DisplaySize = ImVec2(1440 * scale, 1000 * scale);
	}

	// 导航表是侧栏、旧入口重定向与页面路由的唯一数据源；这里只做纯数据断言，不创建窗口。
	void CheckStoragePage(Checks& checks, ImFont* regular, ImFont* strong, ImFont* icons, float scale)
	{
		using Inkeys::CanvasCacheTier;
		using Limits = Inkeys::CanvasCacheCustomLimits;
		constexpr const char* tierRow = "canvas-cache-tier";
		constexpr const char* undoRow = "canvas-cache-undo";
		constexpr const char* compositionRow = "canvas-cache-composition";
		Design::BindTextFonts(regular, strong); ImFluent::SetIconFont(icons); Design::ApplyPalette(false);
		Design::ConfigureRowAnimations(0, false, 1);
		auto& io = ImGui::GetIO();
		const auto oldSize = io.DisplaySize;
		const auto oldFlags = io.ConfigFlags;
		const auto oldTrickle = io.ConfigInputTrickleEventQueue;
		io.DisplaySize = { 900 * scale, 700 * scale };
		io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
		io.ConfigInputTrickleEventQueue = false;
		Design::CanvasCacheDraft draft{ static_cast<int>(CanvasCacheTier::Auto), Limits::UndoMinMB + 1, Limits::CompositionMaxMB - 1, 64, 192 };
		Design::GeneralDraft general{};
		ImGuiWindow* host = nullptr;
		int saves = 0;
		bool allCacheRows = false, anyCacheRow = false, logRow = false;
		int sectionCount = 0;
		std::size_t blockCount = 0;
		float height = 0;
		bool storage = true;
		auto draw = [&](ImVec2 mouse = { -100, -100 }, bool down = false)
		{
			io.AddMousePosEvent(mouse.x, mouse.y); io.AddMouseButtonEvent(0, down);
			ImGui::NewFrame();
			ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(io.DisplaySize);
			ImGui::Begin("##storage-page-cpu", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
			host = ImGui::GetCurrentWindow();
			ImFluent::PushFont(ImFluentTextStyle_Body);
			Design::PageMotionState motion;
			motion.elapsed = 0;
			motion.navigationFrame = true;
			Design::BeginPageMotion(motion);
			if (storage) saves += Design::RenderCanvasCache(draft) ? 1 : 0;
			else Design::RenderGeneral(general, Design::Section::LogsLog);
			Design::EndPageMotion();
			blockCount = motion.blockOccurrences.size();
			sectionCount = motion.blockOccurrences[host->GetID("##section-header")];
			auto sawRow = [&](const char* id) {
				return ImGui::GetStateStorage()->GetInt(ImHashStr("##description-frame", 0, host->GetID(id)), -1)
					== ImGui::GetFrameCount();
			};
			allCacheRows = sawRow(tierRow) && sawRow(undoRow) && sawRow(compositionRow);
			anyCacheRow = sawRow(tierRow) || sawRow(undoRow) || sawRow(compositionRow);
			logRow = sawRow("log-threshold") || sawRow("log-folder") || sawRow("log-retention") || sawRow("log-max-size");
			height = ImGui::GetCursorPosY();
			ImFluent::PopFont(); ImGui::End(); ImGui::Render();
		};
		auto key = [&](ImGuiKey pressed) {
			io.AddKeyEvent(pressed, true); draw(); io.AddKeyEvent(pressed, false); draw(); draw();
		};
		auto focus = [&](const char* row, const char* control) {
			const auto id = ImHashStr(control, 0, host->GetID(row));
			ImGui::FocusWindow(host); ImGui::SetNavID(id, ImGuiNavLayer_Main, host->NavRootFocusScopeId, ImRect{});
			GImGui->NavCursorVisible = true;
			draw();
			return id;
		};
		auto click = [&](ImVec2 point) { draw(point); draw(point, true); draw(point); };
		auto chooseTier = [&](ImGuiKey endpoint) {
			focus(tierRow, "##select");
			key(ImGuiKey_F4); key(endpoint); key(ImGuiKey_Enter);
		};
		auto edit = [&](ImVec2 point, int value) {
			click(point);
			io.AddKeyEvent(ImGuiMod_Ctrl, true); io.AddKeyEvent(ImGuiKey_A, true); draw(point);
			io.AddKeyEvent(ImGuiKey_A, false); io.AddKeyEvent(ImGuiMod_Ctrl, false);
			io.AddInputCharactersUTF8(std::to_string(value).c_str()); draw(point);
		};

		draw(); draw();
		const float automaticHeight = height;
		// 两行容量是档位行的内联区，不再是独立行块。
		checks.Expect(allCacheRows && sectionCount == 1 && blockCount == 2 && !logRow && saves == 0,
			"cache section renders one section with both capacities inline under the tier row in Auto without edits or log rows");
		chooseTier(ImGuiKey_End);
		checks.Expect(draft.tier == static_cast<int>(CanvasCacheTier::Custom) && saves == 1 && Near(height, automaticHeight),
			"real tier selection emits one save and enables custom inputs without moving the layout");

		const auto undoId = focus(undoRow, "##value");
		const auto undoPoint = ImGui::WindowRectRelToAbs(host, host->NavRectRel[ImGuiNavLayer_Main]).GetCenter();
		edit(undoPoint, Limits::UndoMinMB - 1);
		checks.Expect(GImGui->ActiveId == undoId && saves == 1, "custom undo box accepts typing without committing before Enter");
		key(ImGuiKey_Enter);
		checks.Expect(draft.customUndoMB == Limits::UndoMinMB && saves == 2, "Enter commits one clamped undo capacity save");

		const auto compositionId = focus(compositionRow, "##value");
		const auto compositionPoint = ImGui::WindowRectRelToAbs(host, host->NavRectRel[ImGuiNavLayer_Main]).GetCenter();
		edit(compositionPoint, Limits::CompositionMaxMB + 1);
		checks.Expect(GImGui->ActiveId == compositionId && saves == 2, "custom composition box accepts typing without committing before blur");
		click({ 30 * scale, 20 * scale });
		checks.Expect(draft.customCompositionMB == Limits::CompositionMaxMB && saves == 3,
			"blur commits one clamped composition capacity save");

		chooseTier(ImGuiKey_Home);
		click(undoPoint);
		const bool undoDisabled = GImGui->ActiveId != undoId;
		click(compositionPoint);
		checks.Expect(draft.tier == static_cast<int>(CanvasCacheTier::Auto) && saves == 4
			&& allCacheRows && Near(height, automaticHeight) && undoDisabled && GImGui->ActiveId != compositionId,
			"outside the custom tier the capacities are plain text and clicks cannot activate an input");
		chooseTier(ImGuiKey_End);
		checks.Expect(saves == 5 && draft.customUndoMB == Limits::UndoMinMB
			&& draft.customCompositionMB == Limits::CompositionMaxMB, "switching tiers preserves the saved custom capacities");
		storage = false; draw();
		checks.Expect(logRow && !anyCacheRow && saves == 5, "the adjacent logs page never renders canvas cache rows");

		io.DisplaySize = oldSize; io.ConfigFlags = oldFlags; io.ConfigInputTrickleEventQueue = oldTrickle;
	}

	void CheckNavigationTree(Checks& checks)
	{
		using namespace Design;
		std::array<int, 32> seen{};
		bool unique = true, labels = true, glyphs = true;
		ForEachNavigationPage([&](const NavigationEntry& entry) {
			unique &= ++seen[static_cast<size_t>(entry.page)] == 1;
			labels &= entry.labelKey && *entry.labelKey; glyphs &= entry.glyph && *entry.glyph;
			for (const auto& child : entry.children)
			{
				labels &= child.labelKey && *child.labelKey; glyphs &= child.glyph && *child.glyph;
				unique &= PageForSection(child.section) == entry.page;
			}
		});
		for (auto page : { PageId::Home, PageId::Language, PageId::Support, PageId::Feedback, PageId::Debug })
			checks.Expect(seen[static_cast<size_t>(page)] == 1, "search includes the fixed and caption page entries");
		checks.Expect(unique && labels && glyphs, "navigation table has unique pages, children owned by one page, and a label plus glyph for every item");
		checks.Expect(NavigationMiddleItemCount == 11 && NavigationGroupCount == 5,
			"navigation exposes eleven middle roots of which general, appearance, drawing, window and logs own child pages");
		checks.Expect(NavigationEntryIndex(PageId::General) == 0 && NavigationEntryIndex(PageId::Appearance) == 1
			&& NavigationEntryIndex(PageId::Draw) == 2 && NavigationEntryIndex(PageId::Window) == 3
			&& NavigationEntryIndex(PageId::Keys) == 4 && NavigationEntryIndex(PageId::LogsConfig) == 5
			&& NavigationEntryIndex(PageId::Storage) < 0 && NavigationEntryIndex(PageId::Performance) == 6
			&& NavigationEntryIndex(PageId::Components) + 1 == NavigationEntryIndex(PageId::Plugins),
			"navigation order puts appearance between general and drawing, hides storage, performance follows logs, and components before plugins");
		checks.Expect(NavigationChildren(PageId::General).size() == 3 && NavigationChildren(PageId::Appearance).size() == 3
			&& NavigationChildren(PageId::Draw).size() == 3
			&& NavigationChildren(PageId::Window).size() == 4 && NavigationChildren(PageId::LogsConfig).size() == 2
			&& NavigationChildren(PageId::Keys).empty() && NavigationGroupIndex(PageId::Keys) < 0,
			"each group exposes its designed child pages and the keys page stays a plain root");
		// 存储页已隐藏，旧路由重定向到绘制·保存（画布缓存所在页）。
		checks.Expect(NavigationChildren(PageId::Storage).empty() && NavigationGroupIndex(PageId::Storage) < 0
			&& DestinationForPage(static_cast<int>(PageId::Storage)) == NavigationDestination{ PageId::Draw, Section::DrawSave }
			&& NormalizeDestination({ PageId::Storage, Section::LogsLog }) == NavigationDestination{ PageId::Draw, Section::DrawSave },
			"the hidden storage route redirects to the drawing save page");
		// 联动页已撤销，旧路由重定向到窗口与显示器·放映场景。
		checks.Expect(NavigationEntryIndex(PageId::Linkage) < 0
			&& DestinationForPage(static_cast<int>(PageId::Linkage)) == NavigationDestination{ PageId::Window, Section::WindowPresentationScene },
			"the retired linkage route redirects to the presentation scene page");
		checks.Expect(NormalizeDestination({ PageId::Configuration }) == NavigationDestination{ PageId::LogsConfig, Section::LogsConfiguration }
			&& NormalizeDestination({ PageId::HotKeys }) == NavigationDestination{ PageId::Keys, Section::None }
			&& DestinationForPage(static_cast<int>(PageId::Appearance)) == NavigationDestination{ PageId::Appearance, Section::AppearanceStyle }
			&& DestinationForPage(static_cast<int>(PageId::Draw)) == NavigationDestination{ PageId::Draw, Section::DrawEffects }
			&& DestinationForPage(static_cast<int>(PageId::Window)) == NavigationDestination{ PageId::Window, Section::WindowBehavior }
			&& DestinationForPage(static_cast<int>(PageId::LogsConfig)) == NavigationDestination{ PageId::LogsConfig, Section::LogsLog },
			"legacy configuration and hotkey routes redirect and child pages default to their first child");
		checks.Expect(NormalizeDestination({ PageId::General, Section::DrawInteraction }) == NavigationDestination{ PageId::General, Section::Basic }
			&& NormalizeDestination({ PageId::Performance, Section::Basic }) == NavigationDestination{ PageId::Performance, Section::None }
			&& NormalizeDestination({ PageId::Keys, Section::WindowDisplay }) == NavigationDestination{ PageId::Keys, Section::None },
			"foreign or missing sections fall back to the owning page's default instead of leaking across pages");
		NavigationState state;
		NavigationDestination destination{ PageId::Window, Section::WindowBehavior };
		NotifyNavigationDestination(state, destination);
		destination = { PageId::Draw, Section::DrawInteraction };
		NotifyNavigationDestination(state, destination);
		checks.Expect(state.LastSection(PageId::Window) == Section::WindowBehavior && state.LastSection(PageId::Draw) == Section::DrawInteraction
			&& state.LastSection(PageId::General) == Section::Basic && state.TryGroup(PageId::Keys) == nullptr,
			"every group remembers its own last child and untouched groups report their default");
	}

	void CheckHierarchicalNavigation(Checks& checks, ImFont* regular, ImFont* strong, ImFont* icons, float scale)
	{
		using Design::Section;
		using Design::NavigationActionKind;
		using Design::PageId;
		struct Frame
		{
			Design::NavigationAction action;
			Design::ShellGeometry shell;
			ImGuiWindow* list = nullptr;
			ImGuiWindow* parentWindow = nullptr;
			ImGuiWindow* group = nullptr;
			ImGuiWindow* footer = nullptr;
			LayoutRect indicator{ FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX };
			bool indicatorDrawn = false;
			std::vector<ImVec2> indicatorPoints;
			int sponsorBlueText = 0, sponsorOtherIcon = 0, sponsorBlueIcon = 0;
			FlatSample sponsorFill, menuFill;
			LayoutRect menu;
			ImGuiWindow* top = nullptr; unsigned int menuAlpha = 0;
			std::array<ImVec2, 2> fixedOrigins{};
			float paneWidth = 0, scroll = 0, maximumScroll = 0, contentAlpha = 1;
			unsigned int glyphAlpha = 0, flatAlpha = 0;
			LayoutRect body, feedback, debug;
			int vertices = 0;
		};
		auto& io = ImGui::GetIO();
		const auto previousFlags = io.ConfigFlags;
		io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
		io.ConfigInputTrickleEventQueue = false;
		Design::BindTextFonts(regular, strong);
		ImFluent::SetIconFont(icons);
		Design::NavigationState state;
		// 通用分组的展开状态与命中框（其余分组由各自专项断言覆盖）。
		auto& general = state.Group(PageId::General);
		Design::NavigationDestination selected;
		ImVec2 size(960, 700);
		bool animated = false, dark = false, detailPage = false;
		float rate = 1;
		float frameDelta = 1.0F / 60.0F;
		float constrainedFlyoutBottom = 0;
		int frames = 0, navigations = 0, businessActions = 0, bodyActions = 0, bodyDraws = 0;
		float requestedScroll = -1;
		const ImVec2 outside(-100, -100);
		auto center = [](const LayoutRect& bounds) { return ImVec2((bounds.left + bounds.right) / 2,
			(bounds.top + bounds.bottom) / 2); };
		auto draw = [&](ImVec2 mouse, bool down)
		{
			Design::ApplyPalette(dark);
			io.DisplaySize = ImVec2(size.x * scale, size.y * scale);
			io.DeltaTime = frameDelta;
			io.AddMousePosEvent(mouse.x, mouse.y); io.AddMouseButtonEvent(0, down);
			state.Resize(size.x);
			Design::AdvanceNavigationAnimations(state, io.DeltaTime, animated, rate);
			Frame frame; frame.shell = Design::ResolveShellGeometry(size.x, size.y, state);
			if (constrainedFlyoutBottom > 0) frame.shell.content.bottom = constrainedFlyoutBottom;
			frame.contentAlpha = Design::ContentAlpha(state);
			ImGui::NewFrame(); Design::BeginDragScrolling(state);
			Design::ConfigureRowAnimations(io.DeltaTime, animated, rate);
			ImGui::SetNextWindowPos(ImVec2(0, 0)); ImGui::SetNextWindowSize(io.DisplaySize);
			ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
			ImGui::Begin("##hierarchical-navigation-cpu", nullptr, ImGuiWindowFlags_NoDecoration
				| ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar
				| ImGuiWindowFlags_NoScrollWithMouse);
			ImFluent::PushFont(ImFluentTextStyle_Body);
			const auto title = ResolveTitleBarGeometry(size.x * scale, scale, 46 * scale, 100 * scale, 80 * scale);
			frame.feedback = title.feedback;
			if (Design::RenderFeedbackButton(title.feedback, selected.page == PageId::Feedback, state))
			{
				if (selected.page != PageId::Feedback) ++navigations;
				selected = { PageId::Feedback }; Design::NotifyNavigationDestination(state, selected);
			}
			frame.debug = title.debug;
			if (Design::RenderDebugButton(title.debug, selected.page == PageId::Debug, state))
			{
				if (selected.page != PageId::Debug) ++navigations;
				selected = { PageId::Debug }; Design::NotifyNavigationDestination(state, selected);
			}
			// 同产品一样先提交一份正文；菜单关闭的鼠标释放由导航屏障阻止穿透。
			ImGui::SetCursorScreenPos(ImVec2((frame.shell.content.left + 64) * scale, 180 * scale));
			ImGui::BeginChild("##hierarchy-body", ImVec2(320 * scale, 100 * scale), ImGuiChildFlags_None,
				ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
			auto* bodyWindow = ImGui::GetCurrentWindow();
			Design::TextAt("正文 Agpqy", ImGui::GetCursorScreenPos(), 240 * scale, ImFluentTextStyle_Body);
			ImGui::SetCursorPos(ImVec2(8 * scale, 40 * scale));
			ImGui::BeginDisabled(state.BlockContentInput());
			bodyActions += Design::Button("Body action", ImVec2(160 * scale, 32 * scale)) ? 1 : 0;
			frame.body = { ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y,
				ImGui::GetItemRectMax().x, ImGui::GetItemRectMax().y };
			++bodyDraws;
			ImGui::EndDisabled(); ImGui::EndChild();
			Design::ApplyContentAlpha(bodyWindow, frame.contentAlpha);
			const auto white = io.Fonts->TexUvWhitePixel;
			for (const auto& vertex : bodyWindow->DrawList->VtxBuffer)
			{
				const unsigned int alpha = (vertex.col >> IM_COL32_A_SHIFT) & 0xff;
				if (vertex.uv.x == white.x && vertex.uv.y == white.y) frame.flatAlpha = (std::max)(frame.flatAlpha, alpha);
				else frame.glyphAlpha = (std::max)(frame.glyphAlpha, alpha);
			}
			frame.action = Design::RenderNavigationPane(frame.shell, state, selected, false, detailPage);
			if (frame.action.kind == NavigationActionKind::Navigate)
			{
				++navigations; selected = Design::NormalizeDestination(frame.action.destination);
				Design::NotifyNavigationDestination(state, selected);
			}
			else if (frame.action.kind != NavigationActionKind::None) ++businessActions;
			for (auto* window : ImGui::GetCurrentContext()->Windows)
			{
				if (!window->Active || window->RootWindow != ImGui::GetCurrentWindow()) continue;
				const std::string name(window->Name);
				// ImGui child 名含父路径，必须先识别更深的子列表，不能误把它当中段滚动窗。
				if (name.find("##settings-group-children") != std::string::npos) frame.group = window;
				else if (name.find("##settings-nav-list") != std::string::npos)
				{
					frame.list = window; frame.scroll = window->Scroll.y; frame.maximumScroll = window->ScrollMax.y;
					if (requestedScroll >= 0) ImGui::SetScrollY(window, requestedScroll);
				}
				else if (name.find("##settings-nav-top") != std::string::npos) { frame.fixedOrigins[0] = window->Pos; frame.top = window; }
				else if (name.find("##settings-nav-footer") != std::string::npos)
				{ frame.fixedOrigins[1] = window->Pos; frame.footer = window; }
				else if (name.find("##settings-pane") != std::string::npos) frame.paneWidth = window->Size.x;
			}
			frame.parentWindow = frame.list;
			ImFluent::PopFont(); ImGui::End(); ImGui::PopStyleVar();
			Design::ApplyDragScrolling(state); ImGui::Render();
			++frames; frame.vertices = ImGui::GetDrawData()->TotalVtxCount;
			checks.Expect(ImGui::GetDrawData()->Valid && frame.vertices > 0,
				"production hierarchy renders real controls every CPU frame");
			bool finite = true;
			for (const auto* list : ImGui::GetDrawData()->CmdLists)
			{
				for (const auto& vertex : list->VtxBuffer)
					finite &= std::isfinite(vertex.pos.x) && std::isfinite(vertex.pos.y);
				for (const auto& command : list->CmdBuffer)
					finite &= std::isfinite(command.ClipRect.x) && std::isfinite(command.ClipRect.y)
						&& command.ClipRect.z >= command.ClipRect.x && command.ClipRect.w >= command.ClipRect.y;
			}
			checks.Expect(finite, "continuous hierarchy DrawData retains finite bounded geometry");
			const ImU32 blue = ImFluent::GetColorU32(ImFluentCol_AccentFillDefault);
			for (auto* window : ImGui::GetCurrentContext()->Windows)
			{
				if (!window->Active || std::string(window->Name).find("##settings-nav-") == std::string::npos) continue;
				for (const auto& vertex : window->DrawList->VtxBuffer)
				{
					if (vertex.col != blue || vertex.uv.x != white.x || vertex.uv.y != white.y) continue;
					frame.indicatorDrawn = true;
					frame.indicatorPoints.push_back(vertex.pos);
					frame.indicator.left = (std::min)(frame.indicator.left, vertex.pos.x);
					frame.indicator.top = (std::min)(frame.indicator.top, vertex.pos.y);
					frame.indicator.right = (std::max)(frame.indicator.right, vertex.pos.x);
					frame.indicator.bottom = (std::max)(frame.indicator.bottom, vertex.pos.y);
				}
			}
			if (frame.list)
			{
				const auto track = ImGui::GetWindowScrollbarRect(frame.list, ImGuiAxis_Y);
				// 行右缘距滚动滑块（轨道内缩 ScrollbarPadding）留 4 DIP，与左侧距窗口边一致，且不进入轨道命中区。
				const float right = frame.list->ScrollbarY ? track.Min.x + (Design::ScrollbarPadding - Design::RowGap) * scale
					: frame.list->ContentRegionRect.Max.x;
				bool separated = !frame.list->ScrollbarX;
				for (const auto& bounds : state.middleBounds) separated &= bounds.right <= right + 1;
				if (general.chevronBounds.Width() > 0) separated &= general.chevronBounds.right <= right + 1;
				if (frame.group) for (const auto& bounds : general.childBounds) separated &= bounds.right <= right + 1;
				checks.Expect(separated, "all production middle roots, arrows and inline children leave the scrollbar thumb gap and hit track clear");
				checks.Expect(Near(state.middleBounds.back().right, frame.list->ContentRegionRect.Max.x, 1),
					"navigation hit rectangles use the same current-frame available width with or without the scrollbar");
				// 亚像素入场和被裁掉的宿主尚无可见thumb，稳定及可见过渡帧仍核对实际DrawData。
				if (frame.list->ScrollbarY && !frame.list->Hidden && !frame.list->SkipItems
					&& track.GetWidth() >= 1.0F && track.GetHeight() >= 1.0F
					&& track.Overlaps(frame.list->OuterRectClipped))
				{
					unsigned alpha = 0;
					for (auto* list : ImGui::GetDrawData()->CmdLists) for (const auto& vertex : list->VtxBuffer)
						if (vertex.pos.x >= track.Min.x && vertex.pos.x <= track.Max.x && vertex.pos.y >= track.Min.y && vertex.pos.y <= track.Max.y)
							for (auto color : { ImGuiCol_ScrollbarGrab, ImGuiCol_ScrollbarGrabHovered, ImGuiCol_ScrollbarGrabActive })
								if ((vertex.col & ~IM_COL32_A_MASK) == (ImGui::GetColorU32(color) & ~IM_COL32_A_MASK)) alpha = (std::max)(alpha, (vertex.col >> IM_COL32_A_SHIFT) & 255);
					checks.Expect(alpha > 0 && track.GetWidth() <= Design::ScrollbarTrackSize * scale + 1,
						"actual production navigation draws the themed thumb at its current animated track width and alpha");
				}
			}
			if (frame.top)
			{
				const auto regions = Design::ResolveNavigationPaneGeometry(frame.shell.pane.Width(), frame.shell.pane.Height(), 36);
				const auto origin = frame.top->Pos;
				frame.menu = { origin.x + regions.menu.left * scale, origin.y + regions.menu.top * scale,
					origin.x + regions.menu.right * scale, origin.y + regions.menu.bottom * scale };
				frame.menuFill = SampleFlatDrawData({ frame.menu.left + 29.37F * scale, frame.menu.top + 4.61F * scale },
					frame.top->DrawList, 0, frame.top->DrawList->VtxBuffer.Size, Design::AppBase);
				for (const auto& vertex : frame.top->DrawList->VtxBuffer)
					if (vertex.uv.x == white.x && vertex.uv.y == white.y && frame.menu.Contains(vertex.pos.x, vertex.pos.y))
						frame.menuAlpha = (std::max)(frame.menuAlpha, (vertex.col >> IM_COL32_A_SHIFT) & 0xff);
			}
			if (frame.footer)
			{
				const auto& sponsor = state.footerBounds[1];
				const ImU32 textBlue = ImFluent::GetColorU32(ImFluentCol_AccentFillDefault);
				for (const auto& vertex : frame.footer->DrawList->VtxBuffer)
				{
					if (!sponsor.Contains(vertex.pos.x, vertex.pos.y)
						|| (vertex.uv.x == white.x && vertex.uv.y == white.y)) continue;
					if (vertex.pos.x >= sponsor.left + 44 * scale && vertex.col == textBlue) ++frame.sponsorBlueText;
					if (vertex.pos.x < sponsor.left + 40 * scale)
					{
						frame.sponsorOtherIcon += vertex.col != textBlue ? 1 : 0;
						frame.sponsorBlueIcon += vertex.col == textBlue ? 1 : 0;
					}
				}
				frame.sponsorFill = SampleFlatDrawData({ sponsor.right - 10 * scale, sponsor.top + 21 * scale },
					frame.footer->DrawList, 0, frame.footer->DrawList->VtxBuffer.Size, Design::AppBase);
			}
			return frame;
		};
		auto idle = [&](int count = 3) { Frame frame; for (int i = 0; i < count; ++i) frame = draw(outside, false); return frame; };
		auto click = [&](const LayoutRect& bounds) {
			const auto mouse = center(bounds); draw(mouse, false); draw(mouse, true); return draw(mouse, false);
		};
		auto key = [&](ImGuiKey pressed) {
			io.AddKeyEvent(pressed, true); draw(outside, false);
			io.AddKeyEvent(pressed, false); return draw(outside, false);
		};
		auto focusParent = [&](const Frame& frame) {
			if (!frame.parentWindow) return;
			ImGui::FocusWindow(frame.parentWindow);
			ImGui::SetNavID(general.parentItemId, ImGuiNavLayer_Main, frame.parentWindow->NavRootFocusScopeId,
				ImRect(ImVec2(general.parentBounds.left - frame.parentWindow->Pos.x, general.parentBounds.top - frame.parentWindow->Pos.y),
					ImVec2(general.parentBounds.right - frame.parentWindow->Pos.x, general.parentBounds.bottom - frame.parentWindow->Pos.y)));
			ImGui::GetCurrentContext()->NavCursorVisible = true;
		};
		checks.Expect(!general.expanded && Near(general.reveal.value, 0),
			"a new resident navigation state starts with its child group folded");
		Frame frame = draw(outside, false);
		checks.Expect(!general.expanded && Near(general.reveal.value, 0)
			&& !frame.group && general.childBounds[0].Height() == 0,
			"the first real draw has no expanded child window or one-frame reveal flash");
		frame = idle(2);
		if (general.parentBounds.Width() <= 0 || general.chevronBounds.Width() <= 0
			|| !Disjoint(general.parentBounds, general.chevronBounds))
			std::cerr << "[HierarchyRect] scale=" << scale << " parent=" << general.parentBounds.left << ','
				<< general.parentBounds.top << ',' << general.parentBounds.right << ',' << general.parentBounds.bottom
				<< " chevron=" << general.chevronBounds.left << ',' << general.chevronBounds.top << ','
				<< general.chevronBounds.right << ',' << general.chevronBounds.bottom << '\n';
		checks.Expect(general.parentBounds.Width() > 0 && general.chevronBounds.Width() > 0
			&& Disjoint(general.parentBounds, general.chevronBounds),
			"actual parent label and chevron have separate hit rectangles");
		// 新性能根项追加独立路由，不能借用已退役的页面编号。
		const int beforePerformance = navigations;
		click(state.middleBounds[Design::NavigationEntryIndex(PageId::Performance)]); frame = idle();
		checks.Expect(selected.page == PageId::Performance && navigations == beforePerformance + 1,
			"performance root between drawing and plugins routes to its independent page");
		selected = { PageId::Home }; Design::NotifyNavigationDestination(state, selected); frame = idle();
		const int beforeArrow = navigations;
		click(general.chevronBounds); frame = idle();
		checks.Expect(general.expanded && navigations == beforeArrow && selected.page == PageId::Home,
			"real chevron expands the default folded group without routing the current page");
		click(general.chevronBounds); frame = idle();
		checks.Expect(!general.expanded && navigations == beforeArrow && selected.page == PageId::Home,
			"real chevron folds the group without routing the current page");
		click(general.parentBounds); frame = idle();
		checks.Expect(general.expanded && selected.page == PageId::General && selected.section == Section::Basic,
			"real parent label enters default basic and expands the group");
		// 第五个子页在展开树中可选中，折叠/展开仍记住同一目的地。
		size.y = 1000; frame = idle(); click(general.childBounds[2]); frame = idle();
		checks.Expect(selected.section == Section::DesktopShortcuts && general.lastSection == Section::DesktopShortcuts,
			"fifth inline child selects the independent shortcuts page");
		click(general.parentBounds); frame = idle(); click(general.parentBounds); frame = idle();
		checks.Expect(general.expanded && selected.section == Section::DesktopShortcuts,
			"parent fold and reopen preserve the fifth shortcut child");
		click(general.childBounds[2]); frame = idle();
		checks.Expect(selected.section == Section::DesktopShortcuts && general.lastSection == Section::DesktopShortcuts,
			"sixth inline child selects desktop shortcuts after keyboard shortcuts");
		click(general.parentBounds); frame = idle(); click(general.parentBounds); frame = idle();
		checks.Expect(general.expanded && selected.section == Section::DesktopShortcuts,
			"fold and reopen preserve the sixth desktop-shortcut child");
		click(general.childBounds[0]); frame = idle(); size.y = 700; requestedScroll = 0; frame = idle(); requestedScroll = -1;
		click(general.childBounds[1]); frame = idle();
		checks.Expect(selected.section == Section::StatusIndicator && general.lastSection == Section::StatusIndicator,
			"real inline child commits its composite destination and remembered child");
		const int beforeAppearanceFold = navigations;
		click(general.parentBounds); frame = idle();
		checks.Expect(!general.expanded && selected.section == Section::StatusIndicator
			&& general.lastSection == Section::StatusIndicator && navigations == beforeAppearanceFold,
			"repeated parent click folds appearance without routing or changing the remembered child");
		click(general.parentBounds); frame = idle();
		checks.Expect(general.expanded && selected.section == Section::StatusIndicator
			&& navigations == beforeAppearanceFold,
			"parent label reopens its remembered appearance page without redundant navigation");
		click(general.childBounds[2]); frame = idle();
		focusParent(frame); key(ImGuiKey_DownArrow); frame = idle();
		checks.Expect(state.childFocusId != 0 && ImGui::GetCurrentContext()->NavId == state.childFocusId,
			"a real child owns keyboard focus before its parent is clicked to fold");
		const int beforeStorageFold = navigations;
		click(general.parentBounds); frame = idle();
		checks.Expect(!general.expanded && selected.section == Section::DesktopShortcuts
			&& general.lastSection == Section::DesktopShortcuts && navigations == beforeStorageFold
			&& ImGui::GetCurrentContext()->NavId == general.parentItemId,
			"repeated parent click also preserves the storage page rather than falling back to basic");
		click(general.parentBounds); frame = idle();
		checks.Expect(general.expanded && selected.section == Section::DesktopShortcuts
			&& navigations == beforeStorageFold,
			"reopening the parent restores storage without changing its body destination");
		click(general.childBounds[1]); frame = idle();
		focusParent(frame); key(ImGuiKey_LeftArrow); frame = idle();
		checks.Expect(!general.expanded && selected.section == Section::StatusIndicator,
			"keyboard left folds without changing the remembered page");
		focusParent(frame); key(ImGuiKey_RightArrow); frame = idle();
		checks.Expect(general.expanded, "keyboard right opens the focused parent group");
		const int beforeKeyboardFold = navigations;
		focusParent(frame); key(ImGuiKey_Enter); frame = idle();
		checks.Expect(selected.page == PageId::General && !general.expanded
			&& selected.section == Section::StatusIndicator && navigations == beforeKeyboardFold
			&& ImGui::GetCurrentContext()->NavId == general.parentItemId,
			"keyboard enter on an expanded parent folds it without navigating its body");
		focusParent(frame); key(ImGuiKey_Space); frame = idle();
		checks.Expect(general.expanded && selected.section == Section::StatusIndicator
			&& navigations == beforeKeyboardFold && ImGui::GetCurrentContext()->NavId == general.parentItemId,
			"keyboard space reopens the parent with the same remembered child");
		// 点击动画中完全被裁掉的子项区域，不能激活该子项；同一区域的可见根项允许正常响应。
		general.expanded = false; frame = idle();
		animated = true; rate = 0.1F; general.expanded = true; frame = draw(outside, false);
		checks.Expect(frame.group && general.childBounds[2].top >= frame.group->InnerClipRect.Max.y,
			"real opening child-window clip excludes the storage item at the beginning of the animation");
		click(general.childBounds[2]); frame = idle();
		checks.Expect(selected != Design::NavigationDestination{ PageId::General, Section::DesktopShortcuts },
			"clicking the fully clipped storage item cannot activate an invisible general child");
		// 该区域下方现为“窗口”分组父行，点击会顺带展开它；立即收起，后续裁剪断言只面对通用分组。
		for (auto& group : state.groups) if (&group != &general) { group.expanded = false; group.reveal.Reset(0.0F); }
		frame = draw(outside, false);
		if (frame.group)
		{
			LayoutRect visibleBasic = general.childBounds[0];
			visibleBasic.top = (std::max)(visibleBasic.top, frame.group->InnerClipRect.Min.y);
			visibleBasic.bottom = (std::min)(visibleBasic.bottom, frame.group->InnerClipRect.Max.y);
			checks.Expect(visibleBasic.Height() > 0, "the real clip retains a visible portion of the basic item");
			click(visibleBasic); frame = idle();
			checks.Expect(selected == Design::NavigationDestination{ PageId::General, Section::Basic },
				"the visible clipped portion of a real child still accepts mouse activation");
		}
		rate = 5; frame = idle(5); animated = false; frame = idle();
		click(general.childBounds[1]); frame = idle();
		state.Toggle(); selected = { PageId::Home, Section::Basic }; Design::NotifyNavigationDestination(state, selected);
		frame = idle();
		click(general.parentBounds); frame = idle();
		checks.Expect(selected.section == Section::StatusIndicator && !state.flyoutOpen,
			"compact first click navigates to remembered child without opening a menu");
		const int beforeMenu = navigations;
		click(general.parentBounds); frame = idle();
		checks.Expect(state.flyoutOpen && navigations == beforeMenu && state.flyoutBounds.Width() > 0,
			"compact second click opens actual popup without redundant navigation");
		const LayoutRect client{ 0, 0, size.x * scale, size.y * scale };
		checks.Expect(Contains(client, state.flyoutBounds) && Near(state.flyoutBounds.Width(), 248 * scale, 1)
			&& state.flyoutBounds.top >= general.parentBounds.bottom,
			"actual child menu is 248 DIP and opens below its anchor within the client");
		click(general.parentBounds); frame = idle();
		checks.Expect(!state.flyoutOpen && navigations == beforeMenu,
			"compact third click closes the popup without navigating");
		click(general.parentBounds); frame = idle();
		checks.Expect(Contains(state.flyoutBounds, general.flyoutChildBounds[Design::GeneralChildren.size() - 1]),
			"compact popup geometry contains all general children");
		click(general.flyoutChildBounds[2]); frame = idle();
		checks.Expect(!state.flyoutOpen && selected.section == Section::DesktopShortcuts,
			"fifth compact popup child enters the same independent shortcuts page");
		click(general.parentBounds); frame = idle();
		click(general.flyoutChildBounds[2]); frame = idle();
		checks.Expect(!state.flyoutOpen && selected.section == Section::DesktopShortcuts,
			"sixth compact popup child enters desktop shortcuts after keyboard shortcuts");
		click(general.parentBounds); frame = idle();
		click(general.flyoutChildBounds[2]); frame = idle();
		checks.Expect(!state.flyoutOpen && selected.page == PageId::General && selected.section == Section::DesktopShortcuts,
			"real popup child selects storage and closes the popup");
		click(general.parentBounds); frame = idle();
		const auto storageFocus = ImGui::GetCurrentContext()->NavId;
		key(ImGuiKey_UpArrow); frame = idle();
		const auto interactionFocus = ImGui::GetCurrentContext()->NavId;
		checks.Expect(interactionFocus != 0 && interactionFocus != storageFocus
			&& selected.section == Section::DesktopShortcuts,
			"keyboard up moves real flyout focus without navigating its body");
		key(ImGuiKey_UpArrow); frame = idle();
		checks.Expect(ImGui::GetCurrentContext()->NavId != interactionFocus,
			"a second up moves focus to the next visible flyout item");
		key(ImGuiKey_DownArrow); frame = idle();
		checks.Expect(ImGui::GetCurrentContext()->NavId == interactionFocus
			&& selected.section == Section::DesktopShortcuts,
			"keyboard down returns to the observed flyout item without activating it");
		key(ImGuiKey_Space); frame = idle();
		checks.Expect(!state.flyoutOpen && selected == Design::NavigationDestination{ PageId::General, Section::StatusIndicator },
			"keyboard space activates the focused real flyout item and closes the menu");
		click(general.parentBounds); frame = idle();
		const int beforeBusiness = businessActions;
		click(state.footerBounds[3]); frame = idle();
		checks.Expect(!state.flyoutOpen && businessActions == beforeBusiness,
			"outside click dismisses real popup without activating the exit footer below it");
		click(general.parentBounds); frame = idle();
		const int beforeBody = bodyActions, beforeBodyNavigation = navigations;
		LayoutRect outsideBody = frame.body;
		// 正文按钮中心可能正好落入基本子项，选择按钮真实位于浮层之外的可见部分。
		outsideBody.left = (std::max)(outsideBody.left, state.flyoutBounds.right + 1.0F);
		const auto outsideBodyPoint = center(outsideBody);
		const bool outsideBodyReachable = outsideBody.Width() > 0 && outsideBody.Height() > 0
			&& frame.body.Contains(outsideBodyPoint.x, outsideBodyPoint.y)
			&& !state.flyoutBounds.Contains(outsideBodyPoint.x, outsideBodyPoint.y);
		checks.Expect(outsideBodyReachable, "the real body button retains a mouse target outside the popup");
		checks.Expect(selected == Design::NavigationDestination{ PageId::General, Section::StatusIndicator }
			&& general.lastSection == Section::StatusIndicator,
			"the outside-body case begins with the actual previously selected interaction page");
		if (outsideBodyReachable) click(outsideBody);
		frame = idle();
		checks.Expect(!state.flyoutOpen && bodyActions == beforeBody && navigations == beforeBodyNavigation
			&& selected == Design::NavigationDestination{ PageId::General, Section::StatusIndicator }
			&& general.lastSection == Section::StatusIndicator,
			"popup outside press and release cannot penetrate the actual body button or change the current page");
		click(general.parentBounds); frame = idle(); key(ImGuiKey_Escape); frame = idle();
		checks.Expect(!state.flyoutOpen && ImGui::GetCurrentContext()->NavId == general.parentItemId,
			"escape closes the actual popup and returns focus to its compact parent");
		size = ImVec2(720, 560); frame = idle(); state.Toggle(); frame = idle();
		checks.Expect(state.overlayOpen && Near(frame.shell.content.left, 48), "narrow expansion retains compact body reservation");
		general.expanded = false; selected = { PageId::Home, Section::Basic };
		Design::NotifyNavigationDestination(state, selected); frame = idle();
		const int beforeOverlayParent = navigations;
		LayoutRect overlayParentHit;
		auto clickVisibleOverlayParent = [&]() {
			LayoutRect visible = general.parentBounds;
			if (frame.list)
			{
				// 窄窗中段可能为最近子项滚动，仅点击父行实际仍可见的裁剪交集。
				visible.left = (std::max)(visible.left, frame.list->InnerClipRect.Min.x);
				visible.top = (std::max)(visible.top, frame.list->InnerClipRect.Min.y);
				visible.right = (std::min)(visible.right, frame.list->InnerClipRect.Max.x);
				visible.bottom = (std::min)(visible.bottom, frame.list->InnerClipRect.Max.y);
			}
			const bool reachable = frame.list && visible.Width() > 0 && visible.Height() > 0;
			overlayParentHit = visible;
			checks.Expect(reachable, "the narrow parent retains a visible clipped mouse target");
			if (reachable) click(visible);
			frame = idle();
		};
		auto checkOverlayParent = [&](bool passed, const char* message) {
			if (!passed)
				std::cerr << "[HierarchyOverlayParent] " << message << " scale=" << scale
					<< " overlay=" << state.overlayOpen << " expanded=" << general.expanded
					<< " selected=" << static_cast<int>(selected.page) << ',' << static_cast<int>(selected.section)
					<< " remembered=" << static_cast<int>(general.lastSection)
					<< " routes=" << navigations << " before=" << beforeOverlayParent
					<< " parent=" << general.parentBounds.left << ',' << general.parentBounds.top << ','
					<< general.parentBounds.right << ',' << general.parentBounds.bottom
					<< " clip=" << (frame.list ? frame.list->InnerClipRect.Min.x : 0) << ','
					<< (frame.list ? frame.list->InnerClipRect.Min.y : 0) << ','
					<< (frame.list ? frame.list->InnerClipRect.Max.x : 0) << ','
					<< (frame.list ? frame.list->InnerClipRect.Max.y : 0)
					<< " clicked=" << overlayParentHit.left << ',' << overlayParentHit.top << ','
					<< overlayParentHit.right << ',' << overlayParentHit.bottom
					<< " nav=" << ImGui::GetCurrentContext()->NavId << " parentId=" << general.parentItemId
					<< " hovered=" << ImGui::GetCurrentContext()->HoveredId
					<< " active=" << ImGui::GetCurrentContext()->ActiveId << '\n';
			checks.Expect(passed, message);
		};
		clickVisibleOverlayParent();
		checkOverlayParent(state.overlayOpen && general.expanded && selected.page == PageId::General
			&& selected.section == Section::StatusIndicator && navigations == beforeOverlayParent + 1,
			"narrow parent expansion enters its remembered child while keeping the group visible");
		clickVisibleOverlayParent();
		checkOverlayParent(state.overlayOpen && !general.expanded && selected.section == Section::StatusIndicator
			&& general.lastSection == Section::StatusIndicator && navigations == beforeOverlayParent + 1,
			"narrow repeated parent click folds only its children and preserves its body");
		clickVisibleOverlayParent();
		checkOverlayParent(state.overlayOpen && general.expanded && selected.section == Section::StatusIndicator,
			"narrow parent can reopen the preserved child inside the same overlay");
		click(general.childBounds[0]); frame = idle();
		checks.Expect(!state.overlayOpen && selected.section == Section::Basic,
			"an actual narrow leaf selection still closes the overlay after parent expansion");
		state.Toggle(); frame = idle();
		focusParent(frame); key(ImGuiKey_DownArrow); frame = idle();
		checks.Expect(state.childFocusId != 0 && ImGui::GetCurrentContext()->NavId == state.childFocusId
			&& state.childFocusId != general.parentItemId,
			"keyboard down focuses a real inline child inside the narrow overlay");
		const auto focusBeforeOverlayEscape = ImGui::GetCurrentContext()->NavId;
		key(ImGuiKey_Escape); frame = idle();
		if (state.overlayOpen || ImGui::GetCurrentContext()->NavId != general.parentItemId)
			std::cerr << "[HierarchyEscape] scale=" << scale << " before=" << focusBeforeOverlayEscape
				<< " after=" << ImGui::GetCurrentContext()->NavId << " child=" << state.childFocusId
				<< " parent=" << general.parentItemId << " restore=" << state.restoreParentFocus
				<< " reveal=" << general.reveal.value << " overlay=" << state.overlayOpen
				<< " expanded=" << state.Expanded() << " parentY=" << general.parentBounds.top << ','
				<< general.parentBounds.bottom << " listClip=" << (frame.list ? frame.list->InnerClipRect.Min.y : 0)
				<< ',' << (frame.list ? frame.list->InnerClipRect.Max.y : 0) << '\n';
		checks.Expect(!state.overlayOpen && ImGui::GetCurrentContext()->NavId == general.parentItemId,
			"escape closes overlay and restores the parent when its inline child held keyboard focus");
		state.Toggle(); frame = idle(); click(general.childBounds[0]); frame = idle();
		checks.Expect(!state.overlayOpen && selected.section == Section::Basic,
			"actual narrow child selection closes only the overlay and keeps its destination");
		size = ImVec2(960, 700); state.desktopCompact = false; frame = idle();
		focusParent(frame); key(ImGuiKey_DownArrow); frame = idle();
		checks.Expect(state.childFocusId != 0 && ImGui::GetCurrentContext()->NavId == state.childFocusId,
			"a real inline child can hold focus before a responsive mode change");
		size = ImVec2(720, 560); frame = idle();
		checks.Expect(!state.Expanded() && ImGui::GetCurrentContext()->NavId == general.parentItemId,
			"resizing a focused inline child into compact navigation restores visible parent focus");

		// 固定 child 的真实位置、滚动范围与末项命中来自生产提交，避免复制菜单实现。
		for (bool nextDark : { false, true })
		for (const ImVec2 nextSize : { ImVec2(720, 520), ImVec2(960, 700), ImVec2(1440, 900) })
		for (bool expanded : { false, true })
		{
			dark = nextDark; size = nextSize; state.Resize(size.x);
			if (state.Expanded() != expanded) state.Toggle();
			general.expanded = true; selected = { PageId::Home, Section::Basic }; requestedScroll = 0;
			frame = idle(); const auto origins = frame.fixedOrigins;
			requestedScroll = frame.maximumScroll; frame = idle();
			checks.Expect(frame.list && Near(frame.scroll, frame.maximumScroll, 1)
				&& (size.y != 520 || frame.maximumScroll > 0),
				"actual hierarchical middle scroll reaches its final root at minimum/default/wide sizes");
			checks.Expect(Near(frame.fixedOrigins[0].y, origins[0].y) && Near(frame.fixedOrigins[1].y, origins[1].y),
				"actual fixed top/footer origins survive middle scrolling across sizes and themes");
			if (frame.list)
			{
				const LayoutRect visible{ frame.list->InnerClipRect.Min.x, frame.list->InnerClipRect.Min.y,
					frame.list->InnerClipRect.Max.x, frame.list->InnerClipRect.Max.y };
				if (!Contains(visible, state.middleBounds.back()))
					std::cerr << "[HierarchyScroll] scale=" << scale << " size=" << size.x << 'x' << size.y
						<< " expanded=" << expanded << " narrow=" << state.narrow << " overlay=" << state.overlayOpen
						<< " scroll=" << frame.scroll << '/' << frame.maximumScroll
						<< " content=" << frame.list->ContentSize.y << " inner=" << frame.list->InnerRect.GetHeight()
						<< " cursorMax=" << frame.list->DC.CursorMaxPos.y << " pos=" << frame.list->Pos.y
						<< " clip=" << visible.left << ',' << visible.top << ',' << visible.right << ',' << visible.bottom
						<< " last=" << state.middleBounds.back().left << ',' << state.middleBounds.back().top << ','
						<< state.middleBounds.back().right << ',' << state.middleBounds.back().bottom << '\n';
				checks.Expect(Contains(visible, state.middleBounds.back()), "last real software-version root is fully visible at the scroll end");
			}
			const int before = navigations; click(state.middleBounds.back()); frame = idle();
			checks.Expect(selected.page == PageId::Version && navigations == before + 1,
				"software version remains reachable through the final root at every size/mode/theme");
			requestedScroll = -1;
		}

		// 详情与上一级共用路由，但侧栏选中和点击响应按独立页面处理。
		size = ImVec2(1440, 1100); state.Resize(size.x); state.desktopCompact = false;
		general.expanded = false;
		auto& detailDrawGroup = state.Group(PageId::Draw);
		const auto rememberedDrawSection = detailDrawGroup.lastSection;
		detailDrawGroup.expanded = true; requestedScroll = 0;
		for (const auto parent : { Design::NavigationDestination{ PageId::Draw, Section::DrawInteraction },
			Design::NavigationDestination{ PageId::Plugins } })
		{
			selected = parent;
			Design::NotifyNavigationDestination(state, selected);
			frame = idle();
			checks.Expect(frame.indicatorDrawn, "the overview has a visible selection indicator");
			detailPage = true; frame = idle();
			checks.Expect(!frame.indicatorDrawn && !state.indicatorInitialized,
				"an independent detail removes the previous sidebar selection");
			const auto entry = parent.page == PageId::Draw
				? detailDrawGroup.childBounds[Design::NavigationChildIndex(parent.page, parent.section)]
				: state.middleBounds[Design::NavigationEntryIndex(parent.page)];
			const auto action = click(entry).action;
			checks.Expect(action.kind == NavigationActionKind::Navigate && action.destination == parent,
				"clicking the parent destination from a detail navigates back to its overview");
			detailPage = false; frame = idle();
			checks.Expect(frame.indicatorDrawn, "returning from a detail restores the overview selection");
		}
		detailDrawGroup.expanded = false;
		detailDrawGroup.lastSection = rememberedDrawSection;

		// 动画参数推动真实 pane/DrawData，同时检验反向、速率及关闭，不只测补间公式。
		size = ImVec2(960, 700); state.Resize(size.x); state.desktopCompact = false;
		requestedScroll = 0; dark = false; animated = false; frame = idle(); requestedScroll = -1;
		selected = { PageId::General, Section::StatusIndicator };
		Design::NotifyNavigationDestination(state, selected); general.expanded = true; frame = idle();
		animated = true; rate = 1;
		const int beforeRapidParent = navigations;
		click(general.parentBounds); frame = draw(outside, false);
		const float foldingReveal = general.reveal.value;
		checks.Expect(!general.expanded && foldingReveal > 0 && foldingReveal < 1 && frame.group
			&& Near(frame.group->Size.y, (Design::NavigationRowHeight * Design::GeneralChildren.size() + Design::RowGap * (Design::GeneralChildren.size() - 1)) * scale * foldingReveal, 1)
			&& selected.section == Section::StatusIndicator && navigations == beforeRapidParent
			&& Near(frame.contentAlpha, 1),
			"real parent folding animates the clipped group geometry without restarting the body fade");
		click(general.parentBounds); const float reversingReveal = general.reveal.value;
		frame = draw(outside, false);
		checks.Expect(general.expanded && general.reveal.value > reversingReveal && general.reveal.value < 1
			&& frame.group && Near(frame.group->Size.y, (Design::NavigationRowHeight * Design::GeneralChildren.size() + Design::RowGap * (Design::GeneralChildren.size() - 1)) * scale * general.reveal.value, 1)
			&& selected.section == Section::StatusIndicator && navigations == beforeRapidParent
			&& Near(frame.contentAlpha, 1),
			"rapid parent reversal continues from the current real child-window height without re-navigating");
		frame = idle(12); click(general.parentBounds); animated = false; frame = draw(outside, false);
		checks.Expect(!general.expanded && Near(general.reveal.value, 0) && !frame.group
			&& selected.section == Section::StatusIndicator && navigations == beforeRapidParent
			&& Near(frame.contentAlpha, 1),
			"disabling animations settles a parent fold immediately without altering its body");
		click(general.parentBounds); frame = idle();
		checks.Expect(general.expanded && Near(general.reveal.value, 1)
			&& selected.section == Section::StatusIndicator && navigations == beforeRapidParent,
			"parent expansion with animations disabled restores its remembered page and full child height");
		// 正文自身尚在淡入时收起父行，也应继续同一份正文过渡，而非重新开始。
		animated = true; click(general.childBounds[2]); frame = draw(outside, false);
		const float fadingBody = frame.contentAlpha;
		const float fadingProgress = state.contentReveal.progress, fadingTarget = state.contentReveal.target;
		const int beforeFadingFold = navigations;
		click(general.parentBounds); frame = draw(outside, false);
		checks.Expect(fadingBody > 0 && fadingBody < 1 && !general.expanded
			&& state.contentReveal.value >= fadingBody && state.contentReveal.progress >= fadingProgress
			&& state.contentReveal.target == fadingTarget && selected.section == Section::DesktopShortcuts
			&& general.lastSection == Section::DesktopShortcuts && navigations == beforeFadingFold,
			"folding while storage is fading preserves its active transition and remembered destination");
		animated = false; frame = idle(); click(general.parentBounds); frame = idle();
		animated = true; rate = 1; state.Toggle();
		const float startingWidth = frame.paneWidth;
		frame = draw(outside, false); const float closingWidth = frame.paneWidth;
		checks.Expect(closingWidth < startingWidth && closingWidth > 48 * scale,
			"first animated collapse frame draws an intermediate physical pane width");
		state.Toggle(); frame = draw(outside, false);
		checks.Expect(frame.paneWidth > closingWidth && frame.paneWidth < startingWidth,
			"rapid reversal continues from the current rendered width without jumping");
		animated = false; frame = draw(outside, false);
		checks.Expect(Near(frame.paneWidth, 248 * scale, 1) && Near(frame.contentAlpha, 1),
			"disabling animation snaps actual pane geometry and content alpha in the same frame");
		for (float speed : { 0.1F, 5.0F })
		{
			rate = speed; animated = true; state.Toggle(); float previousWidth = frame.paneWidth;
			const int expectedFrames = static_cast<int>(std::ceil(0.2F / speed * 60)) + 2;
			for (int i = 0; i < expectedFrames; ++i)
			{
				if (i == 1) dark = !dark;
				frame = draw(outside, false);
				checks.Expect(frame.paneWidth <= previousWidth + 1 && frame.paneWidth >= 48 * scale - 1,
					"actual width motion remains monotonic and bounded during theme and speed changes");
				checks.Expect(Near(frame.paneWidth / scale, frame.shell.pane.Width(), 1),
					"drawn pane width and content layout use the same animation geometry");
				previousWidth = frame.paneWidth;
			}
			checks.Expect(Near(frame.paneWidth, 48 * scale, 1), "actual pane reaches compact target at the configured rate");
			animated = false; state.Toggle(); frame = idle();
		}
		// 中途变速仍从当前进度推进，直接检查真实 pane 绘制宽度而非另写补间公式。
		animated = true; rate = 1; state.Toggle(); frame = idle(2);
		float previousWidth = frame.paneWidth;
		rate = 0.1F; frame = draw(outside, false);
		checks.Expect(frame.paneWidth < previousWidth && frame.paneWidth > 48 * scale,
			"slowing a live pane tween continues toward its target without rewinding the rendered width");
		previousWidth = frame.paneWidth;
		rate = 5.0F; frame = draw(outside, false);
		checks.Expect(frame.paneWidth < previousWidth && frame.paneWidth >= 48 * scale - 1,
			"speeding a live pane tween preserves progress and remains bounded in actual DrawData");
		frame = idle(5);
		checks.Expect(Near(frame.paneWidth, 48 * scale, 1),
			"a pane tween changed to the fastest rate still reaches its final geometry");
		animated = false; state.Toggle(); frame = idle();

		// 可见慢帧不能被当成隐藏恢复而丢弃，否则低帧率下导航永远停在起点。
		animated = true; rate = 0.1F; frameDelta = 0.2F; state.Toggle();
		previousWidth = frame.paneWidth; frame = draw(outside, false);
		checks.Expect(frame.paneWidth < previousWidth && frame.paneWidth > 48 * scale,
			"a visible 200 ms frame advances real pane motion rather than freezing it");
		for (int index = 0; index < 45; ++index)
		{
			previousWidth = frame.paneWidth; frame = draw(outside, false);
			checks.Expect(frame.paneWidth <= previousWidth + 1 && frame.paneWidth >= 48 * scale - 1,
				"slow visible frames keep the production navigation geometry monotonic and bounded");
		}
		checks.Expect(Near(frame.paneWidth, 48 * scale, 1),
			"slow visible frames converge on the compact navigation target");
		frameDelta = 1.0F / 60.0F;
		animated = false; state.Toggle(); frame = idle();

		// 先经过真实一帧更新策略，再按产品顺序通知新目的地；上一帧关闭动画时通知应直接显示。
		animated = true; rate = 1; frame = draw(outside, false);
		selected = { PageId::General, Section::StatusIndicator };
		Design::NotifyNavigationDestination(state, selected); frame = draw(outside, false);
		checks.Expect(frame.contentAlpha > 0 && frame.contentAlpha < 1,
			"new body controls render once with a partial fade after a composite destination changes");
		checks.Expect(frame.glyphAlpha > 0 && frame.flatAlpha > 0
			&& frame.glyphAlpha <= static_cast<unsigned int>(std::ceil(255 * frame.contentAlpha))
			&& frame.flatAlpha <= static_cast<unsigned int>(std::ceil(255 * frame.contentAlpha)),
			"production content fade reaches both direct text glyphs and real control fill vertices");
		selected.section = Section::DesktopShortcuts; Design::NotifyNavigationDestination(state, selected); frame = idle(10);
		checks.Expect(Near(frame.contentAlpha, 1) && bodyDraws == frames,
			"rapid page changes converge on one body render per frame without duplicate controls");
		checks.Expect(Design::DestinationForPage(static_cast<int>(PageId::Configuration))
			== Design::NavigationDestination{ PageId::LogsConfig, Section::LogsConfiguration }
			&& Design::DestinationForPage(static_cast<int>(PageId::HotKeys))
			== Design::NavigationDestination{ PageId::Keys, Section::None },
			"production legacy-route normalization preserves configuration and hotkey entry destinations");
		// 其余带子页的分组：各自展开、记忆子页和选中，互不干扰通用分组。
		const auto sizeBeforeGroups = size; const auto selectedBeforeGroups = selected;
		const bool animatedBeforeGroups = animated, generalExpandedBeforeGroups = general.expanded;
		const float rateBeforeGroups = rate;
		animated = false; rate = 1; size = ImVec2(960, 1200); state.Resize(size.x); state.desktopCompact = false; state.overlayOpen = false;
		selected = { PageId::Home }; Design::NotifyNavigationDestination(state, selected);
		general.expanded = false; frame = idle();
		const auto generalRemembered = general.lastSection;
		auto& drawGroup = state.Group(PageId::Draw);
		auto& windowGroup = state.Group(PageId::Window);
		auto& logsGroup = state.Group(PageId::LogsConfig);
		checks.Expect(!drawGroup.expanded && !windowGroup.expanded && !logsGroup.expanded && state.TryGroup(PageId::Keys) == nullptr,
			"only pages with children own a navigation group and start folded");
		click(drawGroup.parentBounds); frame = idle();
		checks.Expect(drawGroup.expanded && !general.expanded && selected == Design::NavigationDestination{ PageId::Draw, Section::DrawEffects }
			&& drawGroup.childBounds[2].Width() > 0 && drawGroup.childBounds[3].Width() == 0,
			"drawing group opens on its first child and exposes exactly two real children");
		click(drawGroup.childBounds[1]); frame = idle();
		checks.Expect(selected == Design::NavigationDestination{ PageId::Draw, Section::DrawInteraction }
			&& drawGroup.lastSection == Section::DrawInteraction && general.lastSection == generalRemembered,
			"drawing interaction child is selected and remembered only by the drawing group");
		click(windowGroup.parentBounds); frame = idle();
		checks.Expect(windowGroup.expanded && selected == Design::NavigationDestination{ PageId::Window, Section::WindowBehavior }
			&& windowGroup.childBounds[3].Width() > 0 && drawGroup.expanded,
			"window group opens on its behavior page with four children while the drawing group stays open");
		click(windowGroup.childBounds[3]); frame = idle();
		checks.Expect(selected == Design::NavigationDestination{ PageId::Window, Section::WindowDisplay }
			&& windowGroup.lastSection == Section::WindowDisplay,
			"the empty displays page is a real navigable child");
		click(logsGroup.parentBounds); frame = idle();
		checks.Expect(logsGroup.expanded && selected == Design::NavigationDestination{ PageId::LogsConfig, Section::LogsLog }
			&& logsGroup.childBounds[1].Width() > 0 && logsGroup.childBounds[2].Width() == 0,
			"logs and configuration group opens on the empty logs page");
		click(logsGroup.childBounds[1]); frame = idle();
		checks.Expect(selected == Design::NavigationDestination{ PageId::LogsConfig, Section::LogsConfiguration },
			"configuration child routes to the migrated configuration page");
		const int beforeKeys = navigations;
		click(state.middleBounds[Design::NavigationEntryIndex(PageId::Keys)]); frame = idle();
		checks.Expect(selected == Design::NavigationDestination{ PageId::Keys, Section::None } && navigations == beforeKeys + 1,
			"the keys root routes directly without owning a group");
		click(drawGroup.parentBounds); frame = idle();
		checks.Expect(!drawGroup.expanded && selected.page == PageId::Keys, "folding an unselected group does not navigate");
		click(drawGroup.parentBounds); frame = idle();
		checks.Expect(drawGroup.expanded && selected == Design::NavigationDestination{ PageId::Draw, Section::DrawInteraction },
			"reopening a group restores its own remembered child");
		// 还原到本段之前的场景，后续指示条/滚动专项仍只面对通用分组。
		for (auto& group : state.groups) group.expanded = false;
		general.expanded = generalExpandedBeforeGroups; animated = animatedBeforeGroups; rate = rateBeforeGroups;
		size = sizeBeforeGroups; state.Resize(size.x); selected = selectedBeforeGroups;
		Design::NotifyNavigationDestination(state, selected); frame = idle();
		std::cout << "[HierarchyDrawData] scale=" << scale << " frames=" << frames << " navigations=" << navigations
			<< " businessActions=" << businessActions << " bodyActions=" << bodyActions << '\n';
		const int originalFrames = frames;
		auto indicatorCenter = [](const Frame& actual) { return (actual.indicator.top + actual.indicator.bottom) * 0.5F; };
		auto rowCenter = [](const LayoutRect& row) { return (row.top + row.bottom) * 0.5F; };
		auto expectAttached = [&](const Frame& actual, const LayoutRect& row) {
			checks.Expect(actual.indicatorDrawn && Near(indicatorCenter(actual), rowCenter(row), 0.75F)
				&& actual.indicator.Width() <= 3 * scale + 1 && actual.indicator.Height() <= 16 * scale + 1,
				"actual DrawData contains one blue bar attached to its selected navigation row");
			float topLeft = FLT_MAX, topRight = -FLT_MAX, bottomLeft = FLT_MAX, bottomRight = -FLT_MAX;
			for (const auto& point : actual.indicatorPoints)
			{
				if (Near(point.y, actual.indicator.top, 0.01F * scale))
				{ topLeft = (std::min)(topLeft, point.x); topRight = (std::max)(topRight, point.x); }
				if (Near(point.y, actual.indicator.bottom, 0.01F * scale))
				{ bottomLeft = (std::min)(bottomLeft, point.x); bottomRight = (std::max)(bottomRight, point.x); }
			}
			checks.Expect(actual.indicatorDrawn && topLeft <= topRight && bottomLeft <= bottomRight
				&& topRight - topLeft < actual.indicator.Width() * 0.25F
				&& bottomRight - bottomLeft < actual.indicator.Width() * 0.25F,
				"actual blue-bar geometry narrows at both ends into full capsule caps rather than flat edges");
		};
		// 存储增加 40 DIP 中段内容，高度同步加 40 DIP，保留原滚动余量并让后移的性能入口可见。
		size = ImVec2(960, 680); state.Resize(size.x); state.desktopCompact = false;
		general.expanded = false; animated = false; dark = false; rate = 1; requestedScroll = 0;
		frame = idle(); requestedScroll = -1; click(state.middleBounds[Design::NavigationEntryIndex(PageId::Performance)]); frame = idle();
		animated = true; frame = idle(12); expectAttached(frame, state.middleBounds[Design::NavigationEntryIndex(PageId::Performance)]);
		const ImVec2 wheelPoint(frame.list->InnerClipRect.Max.x - 2, frame.list->InnerClipRect.Min.y + 20 * scale);
		frame = draw(wheelPoint, false);
		for (float wheel : { -0.2F, -0.2F, 0.2F, 0.2F })
		{
			const float previousRow = rowCenter(state.middleBounds[Design::NavigationEntryIndex(PageId::Performance)]), previousBar = indicatorCenter(frame), previousScroll = frame.scroll;
			io.AddMouseWheelEvent(0, wheel); frame = draw(wheelPoint, false);
			checks.Expect(std::abs(frame.scroll - previousScroll) > 0.1F,
				"real mouse wheel moves the selected middle row in both scrolling directions");
			checks.Expect(Near(indicatorCenter(frame) - previousBar, rowCenter(state.middleBounds[Design::NavigationEntryIndex(PageId::Performance)]) - previousRow, 0.75F),
				"selected blue bar and its real row move by the same scroll delta in the same frame");
			expectAttached(frame, state.middleBounds[Design::NavigationEntryIndex(PageId::Performance)]);
		}
		click(state.middleBounds[Design::NavigationEntryIndex(PageId::Keys)]); frame = draw(outside, false);
		checks.Expect(selected.page == PageId::Keys && state.indicatorY.Active() && state.indicatorY.progress == 0,
			"a real tab change still begins a distinct 160 ms selection transition");
		for (float wheel : { -0.1F, 0.1F })
		{
			const float previousStart = state.indicatorY.start, previousProgress = state.indicatorY.progress;
			const float previousRow = rowCenter(state.middleBounds[Design::NavigationEntryIndex(PageId::Keys)]);
			io.AddMouseWheelEvent(0, wheel); frame = draw(wheelPoint, false);
			checks.Expect(state.indicatorY.progress > previousProgress
				&& Near((state.indicatorY.start - previousStart) * scale, rowCenter(state.middleBounds[Design::NavigationEntryIndex(PageId::Keys)]) - previousRow, 0.75F)
				&& frame.indicatorDrawn && Near(indicatorCenter(frame), state.indicatorY.value * scale, 0.75F),
				"scrolling during a tab transition translates the actual blue bar without restarting its progress");
		}
		click(state.middleBounds[Design::NavigationEntryIndex(PageId::Performance)]); frame = draw(outside, false);
		checks.Expect(selected.page == PageId::Performance && state.indicatorY.Active() && state.indicatorY.progress == 0
			&& Near(state.indicatorY.start * scale, indicatorCenter(frame), 0.75F),
			"reversing the tab selection starts from the current rendered blue-bar position");
		frame = idle(12); expectAttached(frame, state.middleBounds[Design::NavigationEntryIndex(PageId::Performance)]);
		// click返回帧仍画旧锚点，首个新目的地帧同时滚动，验证跨锚点的起点补偿。
		frame = click(state.middleBounds[Design::NavigationEntryIndex(PageId::Keys)]);
		const float oldAnchorRow = rowCenter(state.middleBounds[Design::NavigationEntryIndex(PageId::Performance)]), oldAnchorBar = indicatorCenter(frame), oldAnchorScroll = frame.scroll;
		io.AddMouseWheelEvent(0, -0.1F); frame = draw(wheelPoint, false);
		checks.Expect(selected.page == PageId::Keys && std::abs(frame.scroll - oldAnchorScroll) > 0.1F
			&& state.indicatorY.progress == 0 && state.indicatorY.Active() && frame.indicatorDrawn
			&& Near(state.indicatorY.start * scale, oldAnchorBar + rowCenter(state.middleBounds[Design::NavigationEntryIndex(PageId::Performance)]) - oldAnchorRow, 0.75F)
			&& Near(indicatorCenter(frame), state.indicatorY.start * scale, 0.75F)
			&& Near(state.indicatorY.target * scale, rowCenter(state.middleBounds[Design::NavigationEntryIndex(PageId::Keys)]), 0.75F),
			"a real tab change and wheel in the same frame compensate the old anchor scroll before starting the new transition");
		frame = idle(12); expectAttached(frame, state.middleBounds[Design::NavigationEntryIndex(PageId::Keys)]);
		selected = { PageId::General, Section::Basic }; Design::NotifyNavigationDestination(state, selected);
		requestedScroll = frame.maximumScroll; frame = idle(12);
		const auto clippedAnchor = state.indicatorItemId;
		checks.Expect(!frame.indicatorDrawn && state.indicatorInitialized,
			"a selected row outside the real clip retains its indicator anchor without drawing a stray bar");
		requestedScroll = 0; frame = idle(3); requestedScroll = -1;
		checks.Expect(state.indicatorItemId == clippedAnchor && state.indicatorY.progress >= 0.99F,
			"bringing the same clipped anchor back into view does not restart the selection transition");
		expectAttached(frame, general.parentBounds);
		requestedScroll = frame.maximumScroll; frame = idle(3);
		selected = { PageId::Draw }; Design::NotifyNavigationDestination(state, selected);
		frame = idle(12); const auto changedClippedAnchor = state.indicatorItemId;
		checks.Expect(!frame.indicatorDrawn && changedClippedAnchor != clippedAnchor && state.indicatorY.progress >= 0.99F,
			"a destination changed while both real rows are clipped still advances its distinct selection anchor");
		requestedScroll = 0; frame = idle(3); requestedScroll = -1;
		checks.Expect(state.indicatorItemId == changedClippedAnchor && state.indicatorY.progress >= 0.99F,
			"revealing a destination changed outside the clip retains its completed transition");
		expectAttached(frame, state.middleBounds[Design::NavigationEntryIndex(PageId::Draw)]);
		size = ImVec2(960, 700); frame = idle(); click(state.middleBounds[Design::NavigationEntryIndex(PageId::Keys)]); frame = idle(12);
		click(general.chevronBounds); frame = draw(outside, false); expectAttached(frame, state.middleBounds[Design::NavigationEntryIndex(PageId::Keys)]);
		checks.Expect(general.reveal.Active() && !state.indicatorY.Active(),
			"expanding another group moves the same selected row and blue bar together without an extra lag");
		click(general.chevronBounds); frame = draw(outside, false); expectAttached(frame, state.middleBounds[Design::NavigationEntryIndex(PageId::Keys)]);
		frame = idle(12); animated = false;
		auto sameVisibleColor = [](ImVec4 a, ImVec4 b) { return Near(a.x, b.x, 0.02F)
			&& Near(a.y, b.y, 0.02F) && Near(a.z, b.z, 0.02F); };
		for (bool sponsorDark : { false, true })
		for (bool sponsorCompact : { false, true })
		{
			dark = sponsorDark; state.desktopCompact = sponsorCompact;
			selected = { PageId::Home, Section::Basic }; Design::NotifyNavigationDestination(state, selected);
			frame = idle(20);
			checks.Expect(sameVisibleColor(frame.sponsorFill.visible, ImGui::ColorConvertU32ToFloat4(Design::AppBase))
				&& frame.sponsorBlueIcon > 0 && frame.sponsorOtherIcon == 0
				&& (sponsorCompact ? frame.sponsorBlueText == 0 : frame.sponsorBlueText > 0),
				"sponsor uses an ordinary unfilled row with text and icon matching the current blue-bar theme token");
			const auto sponsorMouse = center(state.footerBounds[1]);
			for (int i = 0; i < 20; ++i) frame = draw(sponsorMouse, false);
			const auto subtle = Composite(ImFluent::GetColorU32(ImFluentCol_SubtleFillSecondary), ImGui::ColorConvertU32ToFloat4(Design::AppBase));
			checks.Expect(sameVisibleColor(frame.sponsorFill.visible, subtle), "sponsor hover uses the ordinary subtle navigation background");
			const int beforeSponsor = navigations;
			click(state.footerBounds[1]); frame = idle(20);
			checks.Expect(selected.page == PageId::Support && navigations == beforeSponsor + 1
				&& sameVisibleColor(frame.sponsorFill.visible, subtle),
				"the actual sponsor row navigates to its existing page and keeps the normal selected background");
			expectAttached(frame, state.footerBounds[1]);
		}
		const int debugStart = frames;
		for (bool debugDark : { false, true })
		for (int mode : { 0, 1, 2 })
		for (bool debugAnimated : { false, true })
		{
			dark = debugDark; animated = debugAnimated; requestedScroll = -1;
			// 存储页让中段多出 40 DIP：高度同步加 40 DIP，后移的组件入口才仍在可见区内可点击。
			size = ImVec2(mode == 2 ? 720.0F : 960.0F, 740.0F); state.Resize(size.x);
			state.desktopCompact = mode == 1; state.overlayOpen = mode == 2;
			selected = { PageId::Home }; Design::NotifyNavigationDestination(state, selected); frame = idle(20);
			selected = { PageId::Draw }; Design::NotifyNavigationDestination(state, selected); frame = idle(1);
			// 真正按下标题栏入口，包含普通选中条尚在移动时的进入。
			frame = click(frame.debug);
			checks.Expect(selected.page == PageId::Debug && !frame.indicatorDrawn && !state.indicatorInitialized
				&& state.indicatorItemId == 0 && state.indicatorWindowId == 0
				&& !state.indicatorX.Active() && !state.indicatorY.Active() && !state.overlayOpen,
				"actual titlebar debug click hides the blue bar and drops its anchor and motion in the activation frame");
			const int beforeRepeat = navigations; frame = click(frame.debug);
			checks.Expect(navigations == beforeRepeat && !frame.indicatorDrawn && selected.page == PageId::Debug,
				"repeating the actual debug button keeps the page without a stray selection bar");
			if (mode == 2)
			{
				state.Toggle(); frame = idle(20);
				checks.Expect(state.overlayOpen && state.Expanded() && !frame.indicatorDrawn,
					"debug page can reopen the narrow overlay without destination synchronization closing it");
			}
			frame = click(state.middleBounds[Design::NavigationEntryIndex(PageId::Components)]);
			checks.Expect(selected.page == PageId::Components && !state.indicatorY.Active(),
				"return from debug binds the selected row directly instead of sliding from an old blue-bar anchor");
			frame = draw(outside, false); expectAttached(frame, state.middleBounds[Design::NavigationEntryIndex(PageId::Components)]);
			selected = { PageId::Draw }; Design::NotifyNavigationDestination(state, selected); frame = draw(outside, false);
			checks.Expect(state.indicatorY.Active() == animated,
				"ordinary destinations resume their configured blue-bar transition after leaving debug");
			selected = { PageId::Debug }; Design::NotifyNavigationDestination(state, selected); frame = draw(outside, false);
			checks.Expect(!frame.indicatorDrawn && !state.indicatorY.Active(), "rapid reversal to debug suppresses blue-bar motion immediately");
			selected = { PageId::Components }; Design::NotifyNavigationDestination(state, selected); frame = draw(outside, false);
			expectAttached(frame, state.middleBounds[Design::NavigationEntryIndex(PageId::Components)]);
		}
		// 紧凑轨道的真实模态子菜单不能吞掉标题栏 Debug；它只继续隔离正文。
		animated = true; size = ImVec2(960, 700); state.desktopCompact = true; state.overlayOpen = false;
		selected = { PageId::Home }; Design::NotifyNavigationDestination(state, selected); frame = idle(20);
		click(general.parentBounds); frame = idle(12);
		click(general.parentBounds); frame = idle(12);
		checks.Expect(state.flyoutOpen && state.IsFlyoutOpen(), "real compact parent opens the navigation modal before debug activation");
		frame = click(frame.debug);
		checks.Expect(selected.page == PageId::Debug && !state.IsFlyoutOpen() && !frame.indicatorDrawn,
			"titlebar debug remains actionable over the real navigation modal and closes it on activation");
		selected = { PageId::Home }; Design::NotifyNavigationDestination(state, selected); frame = idle(20);
		click(general.parentBounds); frame = idle(12);
		if (!state.IsFlyoutOpen()) { click(general.parentBounds); frame = idle(12); }
		checks.Expect(state.IsFlyoutOpen(), "compact navigation modal is open before feedback activation");
		const int feedbackBodyActions = bodyActions;
		frame = click(frame.feedback);
		checks.Expect(selected.page == PageId::Feedback && !state.IsFlyoutOpen() && !frame.indicatorDrawn
			&& bodyActions == feedbackBodyActions,
			"feedback titlebar button remains actionable over navigation modal, closes it and clears sidebar selection without body activation");
		std::cout << "[DebugNavigationDrawData] scale=" << scale << " frames=" << frames - debugStart << '\n';
		std::cout << "[IndicatorSponsorDrawData] scale=" << scale << " frames=" << frames - originalFrames << '\n';
		const int menuStart = frames;
		for (bool menuDark : { false, true })
		for (int mode : { 0, 1, 2 })
		{
			Design::NavigationState menuState; state = menuState; dark = menuDark; animated = false;
			size = ImVec2(mode == 2 ? 720.0F : 960.0F, 700.0F); state.Resize(size.x);
			state.desktopCompact = mode == 1; state.overlayOpen = mode == 2;
			selected = { PageId::Home }; Design::NotifyNavigationDestination(state, selected);
			frame = idle(20);
			auto sameMenuColor = [&](ImU32 target) {
				const auto expected = ImGui::ColorConvertU32ToFloat4(target);
				// Fluent渐近混色按8位量化，稳定端点允许3LSB误差，三种反馈仍明确分开。
				const bool matches = Near(frame.menuFill.visible.x, expected.x, 3.01F / 255)
					&& Near(frame.menuFill.visible.y, expected.y, 3.01F / 255)
					&& Near(frame.menuFill.visible.z, expected.z, 3.01F / 255);
				if (!matches) std::cerr << "[HamburgerColor] scale=" << scale << " mode=" << mode
					<< " dark=" << dark << " actual=" << frame.menuFill.visible.x << ','
					<< frame.menuFill.visible.y << ',' << frame.menuFill.visible.z << " expected="
					<< expected.x << ',' << expected.y << ',' << expected.z << '\n';
				return matches;
			};
			checks.Expect(frame.top && Near(frame.menu.Width(), 40 * scale)
				&& Near(frame.menu.Height(), 36 * scale) && sameMenuColor(Design::AppBase) && frame.menuAlpha <= 3,
				"actual hamburger starts transparent with the same hit size in expanded, compact and overlay panes");
			const auto mouse = center(frame.menu);
			for (int index = 0; index < 20; ++index) frame = draw(mouse, false);
			checks.Expect(frame.menuFill.triangles > 0 && sameMenuColor(Design::GetPalette().subtleHover),
				"actual hamburger DrawData reaches the sidebar hover fill in both themes");
			const ImVec4 hoveredMenuColor = frame.menuFill.visible;
			const bool wasCompact = state.desktopCompact, wasOverlay = state.overlayOpen;
			const int beforeMenuNavigation = navigations, beforeMenuBusiness = businessActions;
			for (int index = 0; index < 20; ++index)
			{
				frame = draw(mouse, true);
				checks.Expect(state.desktopCompact == wasCompact && state.overlayOpen == wasOverlay,
					"holding the actual hamburger preserves the pane target until release");
			}
			const auto pressedTarget = ImGui::ColorConvertU32ToFloat4(Design::GetPalette().subtlePressed);
			auto pressedDistance = [&](ImVec4 value) { return std::abs(value.x - pressedTarget.x)
				+ std::abs(value.y - pressedTarget.y) + std::abs(value.z - pressedTarget.z); };
			checks.Expect(sameMenuColor(Design::GetPalette().subtlePressed)
				&& pressedDistance(frame.menuFill.visible) < pressedDistance(hoveredMenuColor),
				"actual held hamburger approaches the pressed fill and is distinct from its preceding hover fill");
			std::cout << "[HamburgerColors] scale=" << scale << " mode=" << mode << " dark=" << dark
				<< " hover=" << hoveredMenuColor.x * 255 << " held=" << frame.menuFill.visible.x * 255;
			// 用真实按下/释放确认只切换一次，随后移出应恢复透明，不改变页面或业务动作。
			frame = draw(mouse, false); frame = idle(30);
			checks.Expect(state.desktopCompact == (mode == 2 ? wasCompact : !wasCompact)
				&& state.overlayOpen == (mode == 2 ? !wasOverlay : wasOverlay)
				&& navigations == beforeMenuNavigation && businessActions == beforeMenuBusiness
				&& sameMenuColor(Design::AppBase) && frame.menuAlpha <= 3,
				"actual hamburger release toggles the pane once and mouse leave restores its transparent fill");
			std::cout << " leave=" << frame.menuFill.visible.x * 255 << " alpha=" << frame.menuAlpha << '\n';
		}
		std::cout << "[HamburgerDrawData] scale=" << scale << " frames=" << frames - menuStart << '\n';
		const int scrollbarStart = frames;
		for (bool theme : { false, true }) for (int mode : { 0, 1, 2 })
		{
			Design::NavigationState next; state = next; dark = theme; animated = false;
			size = ImVec2(mode == 2 ? 720.0F : 960.0F, 600); state.Resize(size.x);
			state.desktopCompact = mode == 1; state.overlayOpen = mode == 2;
			selected = { PageId::Home }; general.expanded = false; frame = idle(4);
			// 根项增加后原600-DIP夹具也可能溢出，显隐应由实际行范围与可用高度决定。
			auto middleOverflows = [&]() {
				const float contentHeight = std::ceil(state.middleBounds.back().bottom) + 1.0F
					- state.middleBounds.front().top + frame.list->WindowPadding.y * 2.0F;
				return contentHeight > frame.list->InnerRect.GetHeight();
			};
			checks.Expect(frame.list && frame.list->ScrollbarY == middleOverflows(),
				"collapsed navigation scrollbar follows actual root extent and available middle height");
			general.expanded = true; frame = idle(4);
			checks.Expect(frame.list->ScrollbarY == middleOverflows(),
				"inline expansion scrollbar follows actual content overflow in every pane mode");
			size.y = 520; frame = idle(4);
			checks.Expect(frame.list->ScrollbarY && frame.maximumScroll > 0, "minimum-height navigation overflows in every pane mode");
			const auto gapTrack = ImGui::GetWindowScrollbarRect(frame.list, ImGuiAxis_Y);
			// 行右缘距滑块 4 DIP（与左侧距窗口边一致），滑块在轨道内缩 ScrollbarPadding，故距轨道左缘 4-2 DIP。
			checks.Expect(Near(gapTrack.Min.x - state.middleBounds.back().right, (Design::RowGap - Design::ScrollbarPadding) * scale, 1),
				"actual navigation leaves the same 4 DIP gap to the scrollbar thumb as to the window edge");
			if (mode == 1)
			{
				focusParent(frame); frame = idle(2); const auto track = ImGui::GetWindowScrollbarRect(frame.list, ImGuiAxis_Y);
				const auto white = io.Fonts->TexUvWhitePixel; bool glyphsClear = true; int glyphs = 0;
				for (const auto& vertex : frame.list->DrawList->VtxBuffer)
					if ((vertex.uv.x != white.x || vertex.uv.y != white.y) && vertex.col == Design::TextPrimary
						&& vertex.pos.y >= frame.list->InnerClipRect.Min.y && vertex.pos.y <= frame.list->InnerClipRect.Max.y)
					{ ++glyphs; glyphsClear &= vertex.pos.x < track.Min.x; }
				checks.Expect(glyphs > 0 && glyphsClear && GImGui->NavId == general.parentItemId,
					"compact real focused icon glyphs stay to the left of the visible scrollbar track");
			}
			const int before = navigations, beforeTrackBusiness = businessActions; const auto destination = selected;
			const auto origins = frame.fixedOrigins; const bool groupOpen = general.expanded;
			const auto track = ImGui::GetWindowScrollbarRect(frame.list, ImGuiAxis_Y);
			const ImVec2 trackPoint(track.GetCenter().x, track.Max.y - 12 * scale);
			const float beforeTrackScroll = frame.scroll;
			draw(trackPoint, false); frame = draw(trackPoint, true);
			const float seekScroll = frame.scroll;
			checks.Expect(GImGui->ActiveId == ImGui::GetWindowScrollbarID(frame.list, ImGuiAxis_Y), "pressing the real navigation track keeps scrollbar ownership");
			checks.Expect(seekScroll > beforeTrackScroll, "pressing the real navigation track changes Scroll.y with the default page seek policy");
			LayoutRect thumb{ FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX };
			for (auto* list : ImGui::GetDrawData()->CmdLists) for (const auto& vertex : list->VtxBuffer)
				if (vertex.col == ImGui::GetColorU32(ImGuiCol_ScrollbarGrabActive) && track.Contains(vertex.pos))
				{ thumb.left = (std::min)(thumb.left, vertex.pos.x); thumb.right = (std::max)(thumb.right, vertex.pos.x);
					thumb.top = (std::min)(thumb.top, vertex.pos.y); thumb.bottom = (std::max)(thumb.bottom, vertex.pos.y); }
			checks.Expect(thumb.Width() > 0 && thumb.Height() > 0, "actual active thumb DrawData supplies its drag hit point");
			draw(trackPoint, false); const auto grab = center(thumb); draw(grab, false); frame = draw(grab, true);
			const float beforeThumbDrag = frame.scroll; frame = draw({ grab.x, grab.y - 25 * scale }, true);
			checks.Expect(frame.scroll < beforeThumbDrag && GImGui->ActiveId == ImGui::GetWindowScrollbarID(frame.list, ImGuiAxis_Y),
				"holding the actual rendered thumb reverses Scroll.y while retaining scrollbar ownership");
			draw({ grab.x, grab.y - 25 * scale }, false);
			checks.Expect(navigations == before && businessActions == beforeTrackBusiness && selected == destination && general.expanded == groupOpen,
				"scrollbar press and drag cannot activate a navigation root, chevron or footer action");
			// 实际行右端到轨道之间的空白可以沿用旧 void 拖动，但不会点击导航。
			requestedScroll = 0; frame = idle(3); requestedScroll = -1;
			const ImVec2 gap(track.Min.x - 2 * scale, frame.list->InnerClipRect.GetCenter().y);
			for (auto source : { ImGuiMouseSource_Mouse, ImGuiMouseSource_TouchScreen })
			{
				io.AddMouseSourceEvent(source); draw(gap, false); draw(gap, true);
				const float initial = frame.list->Scroll.y;
				frame = draw({ gap.x, gap.y - 20 * scale }, true); frame = draw({ gap.x, gap.y - 20 * scale }, true);
				if (source == ImGuiMouseSource_Mouse)
				{
					// 鼠标只用滚轮与滚动条：空白处按住拖动不滚动，也不触发导航或业务。
					checks.Expect(Near(frame.scroll, initial, 1) && navigations == before && businessActions == beforeTrackBusiness && selected == destination,
						"mouse holding navigation gap no longer drag-scrolls and triggers no route or business action");
					draw({ gap.x, gap.y - 20 * scale }, false);
					continue;
				}
				checks.Expect(frame.scroll > initial && navigations == before && businessActions == beforeTrackBusiness && selected == destination,
					"touch-source holding navigation gap scrolls the real list without route or business actions");
				frame = draw({ gap.x, gap.y - 5 * scale }, true); frame = draw({ gap.x, gap.y - 5 * scale }, false);
				checks.Expect(Near(frame.fixedOrigins[0].y, origins[0].y) && Near(frame.fixedOrigins[1].y, origins[1].y), "dragging middle content keeps top and footer fixed");
			}
			// 以下导航拖动场景使用触摸来源（鼠标已不再拖动滚动）。
			io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen); general.expanded = false; size.y = 900; frame = idle(4);
			checks.Expect(!frame.list->ScrollbarY && Near(frame.scroll, 0), "fold and resize remove the actual bar and clamp the old scroll position");
		}
		// 子列表固定 child 的 padding 仍由 nav-list 消费，选中蓝条跟随下一 Begin 的真实位置。
		Design::NavigationState inlineState; state = inlineState; size = ImVec2(960, 520); animated = false; dark = false;
		general.expanded = true; selected = { PageId::General, Section::StatusIndicator }; frame = idle(4);
		requestedScroll = 0; frame = idle(3); requestedScroll = -1;
		if (frame.group)
		{
			const ImVec2 padding(frame.group->InnerClipRect.Min.x + 2 * scale, center(general.childBounds[1]).y);
			const float beforeInlineScroll = frame.scroll; const int beforeInlineNavigation = navigations;
			draw(padding, false); draw(padding, true); draw({ padding.x, padding.y - 15 * scale }, true); frame = draw({ padding.x, padding.y - 15 * scale }, true);
			checks.Expect(Near(frame.scroll - beforeInlineScroll, 15 * scale, 1) && Near(frame.group->Scroll.y, 0) && navigations == beforeInlineNavigation,
				"actual inline child padding drag scrolls navigation once while its fixed clip child stays at zero");
			expectAttached(frame, general.childBounds[1]); draw(padding, false); frame = idle();
		}
		// 正常最小窗的四项浮层可完整容纳；再给真实 renderer 更短客户裁剪，覆盖其溢出分支。
		Design::NavigationState flyoutState; state = flyoutState; size = ImVec2(960, 520); dark = false; animated = true;
		state.desktopCompact = true; selected = { PageId::General }; frame = idle(20);
		state.flyoutOpen = true; frame = idle(20);
		auto* flyout = ImGui::FindWindowByID(state.flyoutWindowId);
		checks.Expect(flyout && Near(flyout->ScrollMax.y, 0), "real navigation flyout fits its four entries at the normal minimum client size");
		constrainedFlyoutBottom = 140; frame = idle(4); flyout = ImGui::FindWindowByID(state.flyoutWindowId);
		checks.Expect(flyout && flyout->ScrollbarY && flyout->ScrollMax.y > 0, "actual production flyout clamp creates a scroll owner for constrained client bounds");
		if (flyout)
		{
			const ImVec2 padding(flyout->InnerClipRect.Min.x + 1, flyout->InnerClipRect.GetCenter().y);
			const int beforeFlyoutNavigation = navigations, beforeFlyoutBusiness = businessActions;
			const float middleBefore = frame.scroll, initial = flyout->Scroll.y;
			draw(padding, false); draw(padding, true); draw({ padding.x, padding.y - 15 * scale }, true); frame = draw({ padding.x, padding.y - 15 * scale }, true);
			checks.Expect(flyout->Scroll.y > initial && Near(frame.scroll, middleBefore) && navigations == beforeFlyoutNavigation && businessActions == beforeFlyoutBusiness,
				"actual navigation popup padding drag consumes one delta without scrolling middle navigation or choosing a child");
			state.CloseFlyout(); frame = draw({ padding.x, padding.y - 30 * scale }, true);
			checks.Expect(state.IsFlyoutOpen() && !state.flyoutOpen && flyout->ScrollTarget.y == FLT_MAX,
				"already ended disabled navigation flyout does not consume drag during its close animation");
			draw(outside, false); frame = idle(20);
			checks.Expect(!state.IsFlyoutOpen() && GImGui->OpenPopupStack.empty(), "navigation fade completes popup closure and its drag ownership together");
		}
		constrainedFlyoutBottom = 0;
		for (bool theme : { false, true }) for (int mode : { 0, 1, 2 })
		{
			Design::NavigationState fresh; state = fresh; dark = theme; animated = true; rate = 1;
			size = { mode == 2 ? 720.0F : 960.0F, 900 }; state.Resize(size.x); state.desktopCompact = mode == 1; state.overlayOpen = mode == 2;
			selected = { PageId::Home }; frame = idle(24); const float fullWidth = state.middleBounds.back().Width();
			size.y = 520; bool partial = false;
			for (int index = 0; index < 18; ++index)
			{
				frame = draw(outside, false); const float width = frame.list->ScrollbarSizes.x;
				if (frame.list->ScrollbarY && width > 0 && width < 7.99F * scale)
				{ partial = true; checks.Expect(state.middleBounds.back().Width() < fullWidth && state.middleBounds.back().Width() > fullWidth - 8 * scale - 1,
					"actual navigation row background and hit rectangle continuously shrink through scrollbar appearance"); }
			}
			checks.Expect(partial && Near(frame.list->ScrollbarSizes.x, 8 * scale, 1), "every pane mode has a partial native scrollbar transition followed by its full 8 DIP endpoint");
			const int routeBefore = navigations; const float initial = frame.scroll;
			const auto point = center(state.middleBounds[1]); draw(point, false); draw(point, true);
			frame = draw({ point.x, point.y - 15 * scale }, true);
			checks.Expect(frame.scroll > initial && navigations == routeBefore, "dragging actual navigation row content crosses native threshold and scrolls in that input frame");
			draw({ point.x, point.y - 15 * scale }, false); checks.Expect(navigations == routeBefore, "navigation content drag cancels route release while ordinary taps retain routing");
			size.y = 900; bool fading = false;
			for (int index = 0; index < 18; ++index)
			{
				frame = draw(outside, false); const float width = frame.list->ScrollbarSizes.x;
				if (!frame.list->ScrollbarY && width > 0 && width < 7.99F * scale)
				{ fading = true; checks.Expect(state.middleBounds.back().Width() > fullWidth - 8 * scale - 1 && state.middleBounds.back().Width() < fullWidth,
					"actual navigation hit width expands while its rail exits without a full-width input overlap"); }
			}
			checks.Expect(fading && frame.list->ScrollbarSizes.x == 0 && Near(state.middleBounds.back().Width(), fullWidth, 1), "navigation exit reaches zero rail reservation and restores its normal gap and width");
		}
		std::cout << "[NavigationScrollbarDragDrawData] scale=" << scale << " frames=" << frames - scrollbarStart << '\n';
		io.ConfigFlags = previousFlags;
		io.DisplaySize = ImVec2(1440 * scale, 1000 * scale);
		Design::ApplyPalette(false);
	}

	void CheckDragScrolling(Checks& checks, ImFont* regular, ImFont* strong, float scale)
	{
		auto& io = ImGui::GetIO(); io.ConfigInputTrickleEventQueue = false;
		Design::BindTextFonts(regular, strong); Design::ApplyPalette(false);
		Design::NavigationState state;
		// 滚动模块的惯性/越界状态跨帧保存，每个倍率从干净状态开始。
		Inkeys::UI::Setting::Scroll::Testing::Reset();
		struct Frame { ImGuiWindow* page = nullptr; ImGuiWindow* inner = nullptr; ImGuiWindow* popup = nullptr;
			ImGuiID active = 0; ImRect button, slider, text, combo; float pageScroll = 0, innerScroll = 0; };
		int mode = 0, frames = 0, buttons = 0, selected = 0, movingFrames = 0; bool closePopup = false, omitPopup = false;
		float reset = -1, sliderValue = 0.5F; bool comboAnimated = false, nativeCombo = false; int comboCount = 40; char text[64] = "Original text";
		std::vector<std::string> options; for (int index = 0; index < 40; ++index) options.push_back("Option " + std::to_string(index));
		auto draw = [&](ImVec2 mouse, bool down) {
			io.DisplaySize = { 800 * scale, 560 * scale }; io.DeltaTime = 1.0F / 60;
			io.AddMousePosEvent(mouse.x, mouse.y); io.AddMouseButtonEvent(0, down); ImGui::NewFrame(); Design::BeginDragScrolling(state);
			Design::ConfigureRowAnimations(io.DeltaTime, comboAnimated, 1);
			ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(io.DisplaySize);
			// 与产品相同的固定 root flags，不能用测试独有 NoMove 隐藏空白 child 的移动风险。
			ImGui::Begin("##drag-scroll-production-root", nullptr, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize
				| ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoTitleBar);
			ImGui::SetCursorPos({ 40 * scale, 50 * scale });
			ImGui::SetNextWindowContentSize({ 0, 1100 * scale });
			Design::BeginScrollChild("##drag-scroll-page", { 430 * scale, 240 * scale });
			Frame frame; frame.page = ImGui::GetCurrentWindow(); if (reset >= 0) ImGui::SetScrollY(reset);
			if (mode == 1)
				Design::BeginScrollChild("##drag-scroll-auto-body", { 0, 0 }, ImGuiChildFlags_AutoResizeY);
			if (mode == 2 || mode == 3)
			{
				ImGui::SetNextWindowContentSize({ 0, 600 * scale });
				Design::BeginScrollChild("##drag-scroll-nested", { 340 * scale, 140 * scale }, ImGuiChildFlags_None,
					mode == 3 ? ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse : ImGuiWindowFlags_None);
				frame.inner = ImGui::GetCurrentWindow(); if (reset >= 0) ImGui::SetScrollY(reset);
				ImGui::Dummy({ 0, 600 * scale }); ImGui::EndChild();
			}
			else
			{
				buttons += Design::Button("Drag test button", { 170 * scale, 32 * scale }) ? 1 : 0;
				frame.button = { ImGui::GetItemRectMin(), ImGui::GetItemRectMax() };
				ImGui::SetNextItemWidth(170 * scale); ImGui::SliderFloat("##drag-test-slider", &sliderValue, 0, 1);
				frame.slider = { ImGui::GetItemRectMin(), ImGui::GetItemRectMax() };
				ImGui::SetNextItemWidth(170 * scale); Design::TextBox("##drag-test-text", text, sizeof(text));
				frame.text = { ImGui::GetItemRectMin(), ImGui::GetItemRectMax() };
				if (!omitPopup) { ImGui::SetNextItemWidth(170 * scale);
					if (nativeCombo)
					{
						ImFluent::PushFont(ImFluentTextStyle_Body, Design::ControlText.size);
						std::vector<const char*> items; for (int index = 0; index < comboCount; ++index) items.push_back(options[index].c_str());
						ImFluent::ComboBox("##drag-test-combo", &selected, items.data(), comboCount);
						ImFluent::PopFont();
					}
					else Design::ComboBox("##drag-test-combo", &selected, std::vector<std::string>(options.begin(), options.begin() + comboCount));
					frame.combo = { ImGui::GetItemRectMin(), ImGui::GetItemRectMax() }; }
				ImGui::Dummy({ 0, 900 * scale });
			}
			if (mode == 1) ImGui::EndChild();
			ImGui::EndChild(); ImGui::End();
			for (const auto& popup : GImGui->OpenPopupStack) if (popup.Window && popup.Window->Active) frame.popup = popup.Window;
			if (closePopup && frame.popup) ImGui::ClosePopupToLevel(0, false);
			auto& g = *GImGui; auto* previous = g.CurrentWindow; auto* stack = g.StackSizesInBeginForCurrentWindow;
			auto* table = g.CurrentTable; auto* font = g.Font; const float fontSize = g.FontSize;
			const float dpi = g.CurrentDpiScale, density = g.FontRasterizerDensity;
			const auto last = g.LastItemData; const int depth = g.CurrentWindowStack.Size;
			const auto pageClip = frame.page->ClipRect; const auto innerClip = frame.inner ? frame.inner->ClipRect : ImRect();
			const int vertices = frame.page->DrawList->VtxBuffer.Size, commands = frame.page->DrawList->CmdBuffer.Size;
			Design::ApplyDragScrolling(state);
			checks.Expect(g.CurrentWindow == previous && g.StackSizesInBeginForCurrentWindow == stack && g.CurrentTable == table
				&& g.Font == font && g.FontSize == fontSize && g.CurrentDpiScale == dpi && g.FontRasterizerDensity == density
				&& g.CurrentWindowStack.Size == depth && std::memcmp(&last, &g.LastItemData, sizeof(last)) == 0,
				"frame-end drag deployment restores current window, font, table, DPI, stack and last actual item");
			checks.Expect(frame.page->ClipRect.Min.x == pageClip.Min.x && frame.page->ClipRect.Min.y == pageClip.Min.y && frame.page->ClipRect.Max.x == pageClip.Max.x && frame.page->ClipRect.Max.y == pageClip.Max.y
				&& (!frame.inner || (frame.inner->ClipRect.Min.x == innerClip.Min.x && frame.inner->ClipRect.Min.y == innerClip.Min.y && frame.inner->ClipRect.Max.x == innerClip.Max.x && frame.inner->ClipRect.Max.y == innerClip.Max.y))
				&& frame.page->DrawList->VtxBuffer.Size == vertices && frame.page->DrawList->CmdBuffer.Size == commands,
				"drag deployment restores End-popped clips and adds no drawing or clip-stack commands");
			frame.active = g.ActiveId; frame.pageScroll = frame.page->Scroll.y; frame.innerScroll = frame.inner ? frame.inner->Scroll.y : 0;
			ImGui::Render(); ++frames; movingFrames += g.MovingWindow ? 1 : 0;
			checks.Expect(Near(frame.page->RootWindow->Pos.x, 0) && Near(frame.page->RootWindow->Pos.y, 0), "actual fixed product root stays positioned during child void fallback");
			checks.Expect(ImGui::GetDrawData()->Valid && ImGui::GetDrawData()->TotalVtxCount > 0, "drag regression renders real production controls and DrawData");
			return frame;
		};
		const ImVec2 outside(-100, -100);
		auto idle = [&](int count = 3) { Frame frame; for (int index = 0; index < count; ++index) frame = draw(outside, false); return frame; };
		auto center = [](const ImRect& rect) { return rect.GetCenter(); };
		Frame frame;
		for (auto source : { ImGuiMouseSource_Mouse, ImGuiMouseSource_TouchScreen }) for (mode = 0; mode < 4; ++mode)
		{
			io.AddMouseSourceEvent(source); reset = 100 * scale; frame = idle(4); reset = -1;
			const ImVec2 point = mode >= 2 ? ImVec2(frame.inner->InnerClipRect.Max.x - 14 * scale, frame.inner->InnerClipRect.GetCenter().y)
				: ImVec2(frame.page->InnerClipRect.Max.x - 30 * scale, frame.page->InnerClipRect.GetCenter().y);
			draw(point, false); frame = draw(point, true);
			const float originalPage = frame.pageScroll, originalInner = frame.innerScroll;
			frame = draw({ point.x, point.y - 30 * scale }, true);
			// 已抓取位移在当前 Begin 生效；零位移续帧不能给父子再次应用。
			frame = draw({ point.x, point.y - 30 * scale }, true);
			if (source == ImGuiMouseSource_Mouse)
			{
				// 鼠标只用滚轮与滚动条：按住内容拖动既不滚动页面也不抓取滚动覆盖层。
				checks.Expect(Near(frame.pageScroll, originalPage, 1) && (!frame.inner || Near(frame.innerScroll, originalInner, 1))
					&& frame.active != frame.page->GetID("##scrolldraggingoverlay"), "mouse drag on content no longer scrolls the page");
				draw({ point.x, point.y - 30 * scale }, false); frame = idle();
				continue;
			}
			checks.Expect(mode == 2 ? Near(frame.pageScroll, originalPage, 1) && Near(frame.innerScroll - originalInner, 30 * scale, 1)
				: Near(frame.pageScroll - originalPage, 30 * scale, 1) && (!frame.inner || Near(frame.innerScroll, originalInner, 1)),
				"touch drag once at the nearest real scroll owner, including auto-height and fixed children");
			frame = draw({ point.x, point.y - 10 * scale }, true); frame = draw({ point.x, point.y - 10 * scale }, true);
			checks.Expect(mode == 2 ? Near(frame.innerScroll - originalInner, 10 * scale, 1) : Near(frame.pageScroll - originalPage, 10 * scale, 1),
				"reversing a held drag uses physical MouseDelta once without multiplying DPI again");
			// 停住超过抬起静止时长再松手：不产生惯性，松手即停。
			for (int index = 0; index < 6; ++index) frame = draw({ point.x, point.y - 10 * scale }, true);
			frame = draw({ point.x, point.y - 10 * scale }, false); const float released = mode == 2 ? frame.innerScroll : frame.pageScroll;
			frame = draw({ point.x, point.y - 40 * scale }, false); frame = draw(outside, false);
			checks.Expect(Near(mode == 2 ? frame.innerScroll : frame.pageScroll, released, 1) && !Inkeys::UI::Setting::Scroll::Animating(),
				"release after holding still stops content scrolling immediately");
			if (mode == 0)
			{
				reset = 100 * scale; frame = idle(); reset = -1; draw(point, false); frame = draw(point, true);
				const auto id = frame.page->GetID("##scrolldraggingoverlay");
				checks.Expect(frame.active == id, "void dragging retains the exact historical overlay identity");
				frame = draw({ 780 * scale, point.y - 40 * scale }, true); frame = draw({ 780 * scale, point.y - 40 * scale }, true);
				checks.Expect(frame.active == id && frame.pageScroll > 100 * scale, "captured historical overlay stays alive and scrolls after the pointer leaves its window");
				draw(outside, false); frame = idle();
			}
		}
		// 以下拖动场景改用触摸来源（鼠标已不再拖动滚动）；越界只累计窗口位移，内容仍在边界硬停。
		io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen); mode = 0; reset = 0; frame = idle(); reset = -1;
		const ImVec2 edgePoint(frame.page->InnerClipRect.Max.x - 30 * scale, frame.page->InnerClipRect.GetCenter().y);
		draw(edgePoint, false); draw(edgePoint, true); draw({ edgePoint.x, edgePoint.y + 100 * scale }, true);
		frame = draw({ edgePoint.x, edgePoint.y + 100 * scale }, true);
		checks.Expect(Near(frame.pageScroll, 0), "historical drag target clamps at the top boundary on next Begin");
		draw(outside, false); reset = 100 * scale; frame = idle(); reset = -1;
		draw(edgePoint, false); draw(edgePoint, true); draw({ edgePoint.x, edgePoint.y - 2000 * scale }, true);
		frame = draw({ edgePoint.x, edgePoint.y - 2000 * scale }, true);
		checks.Expect(Near(frame.pageScroll, frame.page->ScrollMax.y, 1), "captured historical drag clamps at bottom without an internal alternate gesture");
		// 反向先回收封顶的越界量（MaxOverpanPixels / OverpanResistance），之后才滚动内容。
		draw({ edgePoint.x, edgePoint.y + 1000 * scale }, true); frame = draw({ edgePoint.x, edgePoint.y + 1000 * scale }, true);
		checks.Expect(Near(frame.pageScroll, 0), "rapid captured reversal from bottom clamps back to top after recovering the capped overpan");
		draw(outside, false); reset = 100 * scale; frame = idle(); reset = -1;
		const float beforeExternalDown = frame.pageScroll;
		draw({ edgePoint.x, edgePoint.y + 20 * scale }, false); draw(outside, true);
		frame = draw(edgePoint, true);
		std::cout << "[HeldEnterDrag] scale=" << scale << " delta=" << io.MouseDelta.y << " target=" << frame.page->ScrollTarget.y
			<< " owned=" << io.MouseDownOwned[0] << " active=" << GImGui->ActiveId << " hovered=" << (GImGui->HoveredWindow ? GImGui->HoveredWindow->Name : "none") << '\n';
		frame = draw({ edgePoint.x, edgePoint.y - 20 * scale }, true); frame = draw({ edgePoint.x, edgePoint.y - 20 * scale }, true);
		// 库拒绝整个 viewport 外开始的未归属按下，不能把原 child fallback 扩大成外部手势。
		checks.Expect(!io.MouseDownOwned[0] && !GImGui->HoveredWindow && Near(frame.pageScroll, beforeExternalDown, 1),
			"unowned mouse-down outside the viewport stays excluded after entering content, preserving the original ImGui input ownership");
		draw(outside, false); reset = 0; frame = idle(); reset = -1;
		const int before = buttons; auto button = center(frame.button); draw(button, false); frame = draw(button, true);
		const auto buttonId = frame.active; const float scroll = frame.pageScroll;
		frame = draw({ button.x, button.y + 8 * scale }, true); frame = draw({ button.x, button.y + 8 * scale }, true);
		checks.Expect(frame.active == buttonId && Near(frame.pageScroll, scroll), "holding a real button prevents the old void overlay from stealing its ActiveId");
		draw(button, false); frame = idle(); checks.Expect(buttons == before + 1, "ordinary real button release still clicks exactly once");
		auto slider = center(frame.slider); draw(slider, false); frame = draw(slider, true); const auto sliderId = frame.active;
		frame = draw({ slider.x + 20 * scale, slider.y + 4 * scale }, true); frame = draw({ slider.x + 20 * scale, slider.y + 4 * scale }, true);
		checks.Expect(frame.active == sliderId && Near(frame.pageScroll, 0) && sliderValue != 0.5F, "real slider retains dragging and does not scroll its page");
		draw(slider, false); frame = idle(); auto textbox = center(frame.text); draw(textbox, false); frame = draw(textbox, true); const auto textId = frame.active;
		frame = draw({ textbox.x, textbox.y + 5 * scale }, true); frame = draw({ textbox.x, textbox.y + 5 * scale }, true);
		checks.Expect(frame.active == textId && Near(frame.pageScroll, 0) && std::string(text) == "Original text", "real text input selection retains ownership and content");
		draw(textbox, false); frame = idle(); ImGui::ClearActiveID();
		// 长 Combo 使用真实生产控件的内部 Popup；从非条目 padding 起拖保留旧 OnVoid 规则。
		auto combo = center(frame.combo); draw(combo, false); draw(combo, true); frame = draw(combo, false); frame = idle(3);
		checks.Expect(frame.popup && frame.popup->ScrollbarY && frame.popup->ScrollMax.y > 0, "long real Combo creates an actually scrollable internal popup");
		if (frame.popup)
		{
			const ImVec2 padding(frame.popup->InnerClipRect.Min.x + 1, frame.popup->InnerClipRect.GetCenter().y);
			const float pageBefore = frame.pageScroll, popupBefore = frame.popup->Scroll.y;
			draw(padding, false); draw(padding, true); frame = draw({ padding.x, padding.y - 35 * scale }, true); frame = draw({ padding.x, padding.y - 35 * scale }, true);
			checks.Expect(frame.popup && frame.popup->Scroll.y > popupBefore && Near(frame.pageScroll, pageBefore) && selected == 0,
				"dragging actual Combo popup padding scrolls only its popup without selecting a row");
			auto* submittedPopup = frame.popup; const float hiddenTarget = submittedPopup->ScrollTarget.y;
			omitPopup = true; frame = draw({ padding.x, padding.y - 45 * scale }, true); omitPopup = false;
			checks.Expect(!submittedPopup->Active && submittedPopup->ScrollTarget.y == hiddenTarget,
				"a popup omitted from the current frame cannot reuse its previous Active state or consume captured dragging");
			frame = draw({ padding.x, padding.y - 45 * scale }, true);
			closePopup = true; const float closedTarget = submittedPopup->ScrollTarget.y; frame = draw({ padding.x, padding.y - 60 * scale }, true); closePopup = false;
			checks.Expect(GImGui->OpenPopupStack.empty() && (!frame.popup || frame.popup->ScrollTarget.y == closedTarget), "already submitted closed popup cannot consume another drag delta");
			draw(outside, false); omitPopup = true; frame = idle(); omitPopup = false;
		}
		// 真实长下拉列表从条目本身起拖，随后缩短内容验证退出宽度在提交条目前完成。
		comboAnimated = true; frame = idle(12); auto opening = center(frame.combo);
		draw(opening, false); draw(opening, true); frame = draw(opening, false); frame = idle(24);
		checks.Expect(frame.popup && Near(frame.popup->ScrollbarSizes.x, 8 * scale, 1), "real long Combo reaches its full animated native scrollbar endpoint");
		if (frame.popup)
		{
			const ImVec2 row(frame.popup->WorkRect.Min.x + 40 * scale, frame.popup->WorkRect.Min.y + 16 * scale);
			draw(row, false); frame = draw(row, true); const auto rowId = frame.active; const float popupBefore = frame.popup->Scroll.y;
			frame = draw({ row.x, row.y - 20 * scale }, true);
			checks.Expect(frame.popup && rowId && frame.active != rowId && frame.popup->Scroll.y > popupBefore && selected == 0,
				"drag from a real Combo Selectable transfers its owned press at the native threshold and scrolls without selecting it");
			frame = draw({ row.x, row.y - 20 * scale }, false);
			checks.Expect(frame.popup && selected == 0, "releasing a Combo content drag keeps its popup and value");
			comboCount = 2; bool fade = false;
			for (int index = 0; index < 24; ++index)
			{
				frame = draw(outside, false);
				if (frame.popup && !frame.popup->ScrollbarY && frame.popup->ScrollbarSizes.x > 0 && frame.popup->ScrollbarSizes.x < 7.99F * scale)
				{
					fade = true;
					checks.Expect(Near(frame.popup->DC.CursorMaxPos.x, frame.popup->ContentRegionRect.Max.x, 1), "actual shortened Combo row draw/hit width is submitted after the shared fading reservation");
				}
			}
			if (frame.popup) std::cout << "[ComboShortEndpoint] scale=" << scale << " fade=" << fade << " bar=" << frame.popup->ScrollbarY
				<< " reserve=" << frame.popup->ScrollbarSizes.x << " max=" << frame.popup->ScrollMax.y << " content=" << frame.popup->ContentSize.y
				<< " inner=" << frame.popup->InnerRect.GetHeight() << " size=" << frame.popup->Size.y << " padding=" << frame.popup->WindowPadding.y << '\n';
			const bool shortBar = frame.popup && frame.popup->ScrollbarY;
			const float shortReserve = frame.popup ? frame.popup->ScrollbarSizes.x : -1, shortMax = frame.popup ? frame.popup->ScrollMax.y : -1;
			if (!shortBar) checks.Expect(fade && shortReserve == 0 && shortMax == 0,
				"a fitting real two-row Combo releases its full native rail after its exit transition");
			// 1.875 倍的原生 auto-size 截断会留下 0.5px 真溢出，先与未修改 vendor 严格对照。
			nativeCombo = true; frame = idle(24); nativeCombo = false;
			checks.Expect(frame.popup && frame.popup->ScrollbarY == shortBar && frame.popup->ScrollbarSizes.x == shortReserve && frame.popup->ScrollMax.y == shortMax,
				"short real Combo scrollbar visibility and range exactly match the same-version native vendor at fractional DPI");
			if (frame.popup) std::cout << "[ComboNativeShortEndpoint] scale=" << scale << " bar=" << frame.popup->ScrollbarY
				<< " reserve=" << frame.popup->ScrollbarSizes.x << " max=" << frame.popup->ScrollMax.y << " content=" << frame.popup->ContentSize.y
				<< " inner=" << frame.popup->InnerRect.GetHeight() << " size=" << frame.popup->Size.y << " padding=" << frame.popup->WindowPadding.y << '\n';
			comboCount = 40; frame = idle(24); comboCount = 0; bool emptyFade = false;
			for (int index = 0; index < 24; ++index)
			{
				frame = draw(outside, false);
				emptyFade |= frame.popup && !frame.popup->ScrollbarY && frame.popup->ScrollbarSizes.x > 0 && frame.popup->ScrollbarSizes.x < 7.99F * scale;
			}
			// 空列表的原生圆角最小高度足以容纳 padding，是所有倍率都真实零溢出的 fixture。
			checks.Expect(emptyFade && frame.popup && !frame.popup->ScrollbarY && frame.popup->ScrollbarSizes.x == 0 && frame.popup->ScrollMax.y == 0,
				"a genuinely fitting empty real Combo releases its native rail and has zero scrolling range at every scale");
			if (frame.popup) std::cout << "[ComboEmptyEndpoint] scale=" << scale << " bar=" << frame.popup->ScrollbarY
				<< " reserve=" << frame.popup->ScrollbarSizes.x << " max=" << frame.popup->ScrollMax.y << '\n';
			if (frame.popup)
			{
				const float pageBefore = frame.pageScroll; const ImVec2 pad(frame.popup->InnerRect.Min.x + 1, frame.popup->InnerRect.GetCenter().y);
				draw(pad, false); draw(pad, true); frame = draw({ pad.x, pad.y - 12 * scale }, true); draw(outside, false);
				checks.Expect(Near(frame.pageScroll, pageBefore), "a no-range Combo cannot propagate its content drag to the background page");
			}
			closePopup = true; frame = idle(1); closePopup = false; comboCount = 40; frame = idle(4);
			opening = center(frame.combo); draw(opening, false); draw(opening, true); frame = draw(opening, false);
			checks.Expect(frame.popup && frame.popup->ScrollbarSizes.x < 7.99F * scale, "closed Combo reopens with a new visibility transition rather than stale full-width decoration");
			frame = idle(24); closePopup = true; frame = idle(1); closePopup = false;
		}
		comboAnimated = false; frame = idle();
		state.mouseReleaseBarrier = true; reset = 100 * scale; frame = idle(); reset = -1;
		const ImVec2 blank(frame.page->InnerClipRect.Max.x - 25 * scale, frame.page->InnerClipRect.GetCenter().y);
		draw(blank, false); draw(blank, true); draw({ blank.x, blank.y - 30 * scale }, true); frame = draw({ blank.x, blank.y - 30 * scale }, true);
		checks.Expect(Near(frame.pageScroll, 100 * scale, 1), "ended disabled scopes cannot bypass the navigation release input barrier at frame end");
		draw(outside, false); state.mouseReleaseBarrier = false; idle();

		// 触摸惯性、点按停住、滚轮停止、越界窗口位移与惯性撞边界回弹。
		namespace Scroll = Inkeys::UI::Setting::Scroll;
		Scroll::PanningFeedback panning;
		(void)Scroll::TakePanningFeedback(panning);
		const auto fling = [&](float startScroll, float distance) {
			reset = startScroll; frame = idle(); reset = -1;
			const ImVec2 start(frame.page->InnerClipRect.Max.x - 30 * scale, frame.page->InnerClipRect.GetCenter().y);
			draw(start, false); draw(start, true);
			for (int step = 1; step <= 4; ++step) draw({ start.x, start.y - distance * step / 4 }, true);
			return draw({ start.x, start.y - distance }, false);
		};
		frame = fling(100 * scale, 80 * scale);
		const float flingRelease = frame.pageScroll;
		checks.Expect(Scroll::Animating(), "a quick touch fling starts inertia");
		frame = draw(outside, false); const float firstStep = frame.pageScroll - flingRelease;
		frame = draw(outside, false); const float secondStep = frame.pageScroll - flingRelease - firstStep;
		checks.Expect(firstStep > 0 && secondStep > 0 && secondStep <= firstStep, "inertia keeps scrolling in the fling direction and decelerates");
		for (int index = 0; index < 600 && Scroll::Animating(); ++index) frame = draw(outside, false);
		checks.Expect(!Scroll::Animating() && frame.pageScroll > flingRelease, "inertia decays to a stop on its own");

		frame = fling(100 * scale, 80 * scale);
		const int clicksBeforeCatch = buttons;
		frame = draw(outside, false);
		// 惯性已把顶部按钮滚出视口，在页面中央点按；按下被滚动覆盖层抓取，下方内容拿不到这次按下。
		const ImVec2 catchPoint = frame.page->InnerClipRect.GetCenter();
		const float beforeCatch = frame.pageScroll;
		frame = draw(catchPoint, true);
		checks.Expect(!Scroll::Animating() && frame.active == frame.page->GetID("##scrolldraggingoverlay"), "tapping during fast inertia catches the page");
		frame = draw(catchPoint, false); frame = draw(outside, false); frame = draw(outside, false);
		checks.Expect(buttons == clicksBeforeCatch && Near(frame.pageScroll, beforeCatch, 2) && !Scroll::Animating(),
			"the catching tap stops inertia and is consumed by the scroll capture");

		// 鼠标点按同样接住：锁定左键直到松开，直接轮询按键的控件读不到；鼠标拖动不滚动，松开不起惯性。
		frame = fling(100 * scale, 80 * scale);
		frame = draw(outside, false);
		io.AddMouseSourceEvent(ImGuiMouseSource_Mouse);
		const float beforeMouseCatch = frame.pageScroll;
		frame = draw(catchPoint, true);
		checks.Expect(!Scroll::Animating() && frame.active == frame.page->GetID("##scrolldraggingoverlay")
			&& !ImGui::TestKeyOwner(ImGuiKey_MouseLeft, ImGuiKeyOwner_Any), "a mouse press during fast inertia is caught and locked from other controls");
		frame = draw({ catchPoint.x, catchPoint.y - 40 * scale }, true);
		frame = draw({ catchPoint.x, catchPoint.y - 40 * scale }, false); frame = draw(outside, false);
		checks.Expect(Near(frame.pageScroll, beforeMouseCatch, 2) && !Scroll::Animating(), "a caught mouse press neither drag-scrolls nor starts inertia");
		io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);

		frame = fling(100 * scale, 80 * scale);
		io.AddMouseWheelEvent(0, -1); frame = draw(outside, false); frame = draw(outside, false);
		const float afterWheel = frame.pageScroll; frame = draw(outside, false);
		checks.Expect(!Scroll::Animating() && Near(frame.pageScroll, afterWheel, 1), "a wheel tick stops touch inertia");

		reset = 0; frame = idle(); reset = -1; (void)Scroll::TakePanningFeedback(panning);
		draw(edgePoint, false); draw(edgePoint, true); draw({ edgePoint.x, edgePoint.y + 40 * scale }, true);
		checks.Expect(Scroll::TakePanningFeedback(panning) && panning.active && panning.offsetY > 0,
			"pulling down past the top moves the window down instead of the content");
		frame = draw({ edgePoint.x, edgePoint.y + 400 * scale }, true);
		(void)Scroll::TakePanningFeedback(panning);
		checks.Expect(Near(frame.pageScroll, 0) && panning.active && Near(static_cast<float>(panning.offsetY), Scroll::MaxOverpanPixels, 1),
			"overpan window displacement is capped at the documented 30 physical pixels while the content stays at the boundary");
		for (int index = 0; index < 6; ++index) draw({ edgePoint.x, edgePoint.y + 400 * scale }, true);
		frame = draw({ edgePoint.x, edgePoint.y + 400 * scale }, false);
		checks.Expect(Scroll::TakePanningFeedback(panning) && !panning.active && !Scroll::Animating(),
			"releasing an overpan ends the window displacement without starting inertia");

		frame = fling(frame.page->ScrollMax.y - 200 * scale, 80 * scale);
		for (int index = 0; index < 120 && Scroll::Animating(); ++index) frame = draw(outside, false);
		checks.Expect(Near(frame.pageScroll, frame.page->ScrollMax.y, 1) && Scroll::TakePanningFeedback(panning) && panning.bounce && panning.bounceY < 0,
			"inertia hitting the bottom stops at the boundary and bounces the window upward");

		// 窗口位移 API 不可用：边界只硬停，不累计越界量，反向立即滚动内容。
		Scroll::SetPanningFeedbackAvailable(false);
		reset = 0; frame = idle(); reset = -1; (void)Scroll::TakePanningFeedback(panning);
		draw(edgePoint, false); draw(edgePoint, true); draw({ edgePoint.x, edgePoint.y + 40 * scale }, true);
		frame = draw({ edgePoint.x, edgePoint.y + 40 * scale }, true);
		checks.Expect(Near(frame.pageScroll, 0) && !Scroll::TakePanningFeedback(panning), "without the panning API the top boundary hard-stops with no window feedback");
		draw({ edgePoint.x, edgePoint.y + 10 * scale }, true); frame = draw({ edgePoint.x, edgePoint.y + 10 * scale }, true);
		checks.Expect(Near(frame.pageScroll, 30 * scale, 1), "without the panning API a reversal scrolls immediately instead of recovering hidden overpan");
		for (int index = 0; index < 6; ++index) draw({ edgePoint.x, edgePoint.y + 10 * scale }, true);
		draw({ edgePoint.x, edgePoint.y + 10 * scale }, false);
		Scroll::SetPanningFeedbackAvailable(true);
		reset = 0; frame = idle(); reset = -1;
		std::cout << "[DragScrollDrawData] scale=" << scale << " frames=" << frames << " rootMovingFrames=" << movingFrames << '\n';
	}

	// 组件库拖动源的触摸/笔长按：按住静止满时长才起拖，此前越过原生阈值交给页面拖动滚动；鼠标仍越阈值即起拖。
	void CheckDragSourceTouchHold(Checks& checks, ImFont* regular, ImFont* strong, float scale)
	{
		auto& io = ImGui::GetIO(); io.ConfigInputTrickleEventQueue = false;
		Design::BindTextFonts(regular, strong); Design::ApplyPalette(false);
		Design::NavigationState state;
		bool holdMode = true, resetScroll = false;
		struct Frame { bool started = false, holding = false; float scroll = 0; ImRect source; };
		auto draw = [&](ImGuiMouseSource source, ImVec2 mouse, bool down) {
			io.DisplaySize = { 800 * scale, 560 * scale }; io.DeltaTime = 1.0F / 60;
			io.AddMouseSourceEvent(source); io.AddMousePosEvent(mouse.x, mouse.y); io.AddMouseButtonEvent(0, down);
			ImGui::NewFrame(); Design::BeginDragScrolling(state); Design::ConfigureRowAnimations(io.DeltaTime, false, 1);
			ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(io.DisplaySize);
			ImGui::Begin("##drag-hold-root", nullptr, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize
				| ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoTitleBar);
			ImGui::SetCursorPos({ 40 * scale, 50 * scale });
			Design::BeginScrollChild("##drag-hold-page", { 430 * scale, 240 * scale });
			Frame frame; auto* page = ImGui::GetCurrentWindow(); if (resetScroll) ImGui::SetScrollY(0);
			const ImVec2 origin = ImGui::GetCursorScreenPos();
			frame.source = { origin, { origin.x + 300 * scale, origin.y + 96 * scale } };
			frame.started = Design::DragSourceOverlay("##hold-source", frame.source.Min, frame.source.Max, false, holdMode, &frame.holding);
			ImGui::Dummy({ 0, 1100 * scale });
			ImGui::EndChild(); ImGui::End();
			Design::ApplyDragScrolling(state);
			frame.scroll = page->Scroll.y;
			ImGui::Render();
			return frame;
		};
		const ImVec2 outside{ 700 * scale, 520 * scale };
		// 每个场景从页面顶部开始，前一场景的拖动滚动不影响按下位置。
		auto reset = [&] { resetScroll = true; for (int index = 0; index < 3; ++index) draw(ImGuiMouseSource_Mouse, outside, false); resetScroll = false; };
		for (const auto source : { ImGuiMouseSource_TouchScreen, ImGuiMouseSource_Pen })
		{
			reset();
			auto frame = draw(source, outside, false);
			const ImVec2 press = frame.source.GetCenter();
			// 静止按住：时长未到前只报告等待，达到时长那一帧起拖，页面不滚动。
			int startedAt = -1; bool waited = false;
			for (int index = 0; index < 40 && startedAt < 0; ++index)
			{
				frame = draw(source, press, true);
				if (frame.started) startedAt = index;
				else waited |= frame.holding;
			}
			const int expected = static_cast<int>(std::ceil(Design::DragSourceTouchHoldSeconds * 60.0F - 0.001F));
			checks.Expect(waited && startedAt >= expected - 1 && startedAt <= expected + 1 && Near(frame.scroll, 0),
				"touch/pen drag source starts only after holding still for the hold duration and does not scroll the page");
			draw(source, press, false); reset();
			// 未到时长即松开：不起拖。
			frame = draw(source, press, true); bool started = frame.started;
			for (int index = 0; index < 10; ++index) started |= draw(source, press, true).started;
			started |= draw(source, press, false).started;
			checks.Expect(!started, "touch/pen release before the hold duration does not start a drag");
			reset();
			// 抓起前移出原生阈值：交给页面拖动滚动，后续静止也不再起拖。
			frame = draw(source, press, true); started = frame.started;
			float y = press.y;
			for (int index = 0; index < 6; ++index) { y -= 8 * scale; frame = draw(source, { press.x, y }, true); started |= frame.started; }
			for (int index = 0; index < 40; ++index) { frame = draw(source, { press.x, y }, true); started |= frame.started; }
			checks.Expect(!started && frame.scroll > 20 * scale && !frame.holding,
				"touch/pen movement past the native drag threshold before the hold scrolls the page instead of starting a drag");
			draw(source, { press.x, y }, false); reset();
		}
		// 鼠标不受长按影响：越过 4 DIP 即起拖；同一拖动源此前被触摸按过，残留的内容型登记也不能让页面滚动抢先。
		{
			reset();
			auto frame = draw(ImGuiMouseSource_Mouse, outside, false);
			const ImVec2 press = frame.source.GetCenter();
			frame = draw(ImGuiMouseSource_Mouse, press, true);
			bool started = frame.started;
			frame = draw(ImGuiMouseSource_Mouse, { press.x, press.y - 6 * scale }, true); started |= frame.started;
			checks.Expect(started && Near(frame.scroll, 0), "mouse drag source still starts once past 4 DIP without holding");
			draw(ImGuiMouseSource_Mouse, { press.x, press.y - 6 * scale }, false); reset();
		}
		// 未启用长按时触摸沿用 10 DIP 阈值立即起拖。
		{
			holdMode = false; reset();
			auto frame = draw(ImGuiMouseSource_TouchScreen, outside, false);
			const ImVec2 press = frame.source.GetCenter();
			frame = draw(ImGuiMouseSource_TouchScreen, press, true);
			bool started = frame.started;
			frame = draw(ImGuiMouseSource_TouchScreen, { press.x, press.y - 12 * scale }, true); started |= frame.started;
			checks.Expect(started, "touch drag source without hold mode keeps the immediate 10 DIP threshold");
			draw(ImGuiMouseSource_TouchScreen, { press.x, press.y - 12 * scale }, false); reset();
			holdMode = true;
		}
		io.AddMouseSourceEvent(ImGuiMouseSource_Mouse);
	}

	// b8beea0b 的实际旧部署，仅用于同一真实主页输入/CPU对照，不作为新算法测试替身。
	void LegacyScrollWhenDraggingOnVoid(const ImVec2& delta, ImGuiMouseButton mouse_button)
	{
		ImGuiContext& g = *ImGui::GetCurrentContext();
		ImGuiWindow* window = g.CurrentWindow;
		bool hovered = false;
		bool held = false;
		ImGuiID id = window->GetID("##scrolldraggingoverlay");
		ImGui::KeepAliveID(id);

		ImGui::ButtonBehavior(window->Rect(), id, &hovered, &held, mouse_button);
		if (!held && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ImGui::IsMouseDown(mouse_button))
			held = true;

		if (held && delta.x != 0.0f) ImGui::SetScrollX(window, window->Scroll.x + delta.x);
		if (held && delta.y != 0.0f) ImGui::SetScrollY(window, window->Scroll.y + delta.y);
	}

	void ApplyLegacyDragScrolling(const Design::NavigationState& state)
	{
		ImGuiContext& g = *ImGui::GetCurrentContext();
		auto eligible = [&](ImGuiWindow* window) {
			if (!window || !window->Active || window->Hidden || window->SkipItems || window->ScrollMax.y <= 0.0F
				|| (window->Flags & (ImGuiWindowFlags_NoMouseInputs | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_Tooltip))) return false;
			// 已绘制却已关闭的 Popup、淡出导航及释放屏障都不能继续消费正文输入。
			for (auto* ancestor = window; ancestor; ancestor = ancestor->ParentWindow)
				if ((ancestor->Flags & ImGuiWindowFlags_Popup)
					&& !ImGui::IsPopupOpen(ancestor->PopupId, ImGuiPopupFlags_AnyPopupLevel)) return false;
			if (window->ID == state.flyoutWindowId)
				return state.flyoutOpen && !state.mouseReleaseBarrier;
			if (state.BlockContentInput()) return window->ID == state.navigationScrollWindowId && !state.mouseReleaseBarrier;
			return true;
		};
		ImGuiWindow* owner = nullptr;
		// overlay 抓取后即使移出也继续 KeepAlive；先选唯一指针，避免 FocusWindow 重排窗口列表。
		if (eligible(g.ActiveIdWindow) && g.ActiveId == g.ActiveIdWindow->GetID("##scrolldraggingoverlay"))
			owner = g.ActiveIdWindow;
		if (!owner)
			for (auto* window = g.HoveredWindow; window; window = window->ParentWindow)
				if (eligible(window)) { owner = window; break; }
		if (!owner) return;
		// End 已弹出内裁剪；局部恢复原调用环境，helper 不绘制，不改变字体/表格或 Begin 栈。
		ImGuiWindow* previous = g.CurrentWindow;
		const ImRect previousClip = owner->ClipRect;
		g.CurrentWindow = owner;
		owner->ClipRect = owner->InnerClipRect;
		ImVec2 mouse_delta = ImGui::GetIO().MouseDelta;
		LegacyScrollWhenDraggingOnVoid(ImVec2(0.0f, -mouse_delta.y), ImGuiMouseButton_Left);
		owner->ClipRect = previousClip;
		g.CurrentWindow = previous;
	}



	// 插件详情页用到的行控件样张（含三种整行输入控件）：真实 DX11/WARP 离屏渲染，不创建窗口。
	// 只在设置了环境变量 INKEYS_PLUGIN_ROW_SHOTS（输出目录）时运行，供人工核对外观。
	void CapturePluginSettingRows(Checks& checks, const std::array<FontData, 9>& sources, float scale, const std::filesystem::path& output)
	{
		for (bool dark : { false, true })
		{
			ImGuiSession session;
			Design::ConfigureFreeTypeAtlas(*ImGui::GetIO().Fonts);
			ImGui::GetStyle().FontScaleDpi = scale;
			std::array<ImFont*, 2> fonts{};
			for (int weight = 0; weight < 2; ++weight)
			{
				auto config = Design::FreeTypeTextFontConfig(false, Design::TextFontRole::Design, false);
				fonts[weight] = ImGui::GetIO().Fonts->AddFontFromMemoryTTF(
					const_cast<char*>(sources[weight].bytes.data()), static_cast<int>(sources[weight].bytes.size()),
					Design::FontReferenceSize, &config);
			}
			auto iconConfig = Design::IconFontConfig(scale);
			iconConfig.FontLoader = ImFontAtlasGetFontLoaderForStbTruetype();
			auto* icons = ImGui::GetIO().Fonts->AddFontFromMemoryTTF(
				const_cast<char*>(sources.back().bytes.data()), static_cast<int>(sources.back().bytes.size()),
				Design::FontReferenceSize, &iconConfig);
			ImGui::GetIO().FontDefault = fonts[0];
			Design::BindTextFonts(fonts[0], fonts[1]); ImFluent::SetIconFont(icons, Design::IconGlyphScale); Design::ApplyPalette(dark);
			bool toggle = true, active = false, changed = false;
			int mode = 0;
			float speed = 1.0F;
			long long count = 3;
			double ratio = 0.5;
			std::string greeting = "你好，Inkeys", locked = "不可编辑的内容", empty;
			const auto path = output / (std::string("plugin-setting-rows-") + (dark ? "dark-" : "light-")
				+ std::to_string(static_cast<int>(scale * 100)) + ".png");
			const auto failures = SaveSettingFontComparison(path, scale, [&] {
				Design::ConfigureRowAnimations(0, false, 1);
				ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
				ImGui::PushStyleColor(ImGuiCol_WindowBg, Design::PageSurface);
				ImGui::Begin("##plugin-rows-root", nullptr, ImGuiWindowFlags_NoDecoration
					| ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar);
				ImGui::PopStyleColor();
				ImGui::SetCursorPos({ 40 * scale, 12 * scale });
				Design::BeginScrollChild("##plugin-rows-page", { 860 * scale, 1080 * scale });
				Design::SectionHeader("插件设置");
				changed |= Design::ToggleRow("##rows-toggle", "启用问候语", "开关：关闭后下面的“问候语”一项不可编辑。", "", toggle);
				changed |= Design::TextInputRow("##rows-text", "问候语", "文本输入：回车或失去焦点时提交。", "", greeting, 64);
				changed |= Design::TextInputRow("##rows-text-empty", "备注", "文本输入：内容为空时显示提示文字。", "", empty, 64, "还没有填写");
				changed |= Design::ComboRow("##rows-select", "模式", "下拉：选中即提交。", "", mode, { "普通", "安静", "详细" });
				changed |= Design::SliderRow("##rows-slider", "速度", "滑块：松手时提交。", "", speed, 0, 10, active, "%.1f");
				changed |= Design::IntegerInputRow("##rows-integer", "次数", "整数输入：只接受 1 到 10 的整数。", "", count, 1, 10);
				changed |= Design::NumberInputRow("##rows-number", "比例", "数字输入：0 到 1，加减按钮每次 0.05。", "", ratio, 0, 1, 0.05, "%.2f");
				Design::SectionHeader("被插件设为不可用的项");
				ImFluent::BeginDisabled(true);
				changed |= Design::TextInputRow("##rows-text-disabled", "问候语", "插件可以在运行期把某一项设为不可操作。", "", locked, 64);
				changed |= Design::IntegerInputRow("##rows-integer-disabled", "次数", "", "", count, 1, 10);
				changed |= Design::NumberInputRow("##rows-number-disabled", "比例", "", "", ratio, 0, 1, 0.05, "%.2f");
				ImFluent::EndDisabled();
				Design::SectionHeader("操作");
				changed |= Design::ButtonRow("##rows-button", "写入当前时间", "按钮：点击后由插件处理。", "", "测试");
				Design::InfoText("说明文字：这些行都由插件的声明文件给出，由宿主绘制。");
				ImGui::EndChild(); ImGui::End();
			}, 6);
			checks.Expect(failures == 0, "plugin setting rows render through the real WARP backend without a window");
			checks.Expect(!changed && toggle && mode == 0 && count == 3 && ratio == 0.5 && greeting == "你好，Inkeys",
				"plugin setting rows report no change while idle");
			std::cout << "[PluginRows] saved " << path.string() << '\n';
		}
	}

	// 插件详情页的版式样张：按 Setting.Plugins.cpp 的 DrawDetail 的顺序用同一批控件（Design::TextCard、TabStrip、行控件）
	// 画出内置第三方插件 IslandCaller（已安装、本地版本比自带新；未安装）与第三方 Hello、“插件设置”“插件属性”两个页签，深浅色各一套。
	// DrawDetail 本身依赖插件宿主，不在无界面工程里，这里的文字与行取自两者的清单、设置声明与 zh-CN 文案。
	// 与上面的样张一样只在设置了 INKEYS_PLUGIN_ROW_SHOTS 时运行。
	void CapturePluginDetailPages(Checks& checks, const std::array<FontData, 9>& sources, float scale, const std::filesystem::path& output)
	{
		struct Plugin
		{
			const char* file;
			const char* name;
			const char* version;
			const char* description;
			bool bundled;   // 内置第三方插件
			bool installed;
		};
		constexpr const char* islandCallerDescription =
			"在主栏上添加一个点名按钮，通过 IslandCaller 的 IpcLite 接口随机抽取学生。需要 ClassIsland 与开启了 IpcLite 的 IslandCaller。";
		const Plugin plugins[] = {
			{ "islandcaller", "IslandCaller", "1.0.0", islandCallerDescription, true, true },
			{ "islandcaller-not-installed", "IslandCaller", "1.0.0", islandCallerDescription, true, false },
			{ "hello", "Hello 示例插件", "0.2.0",
				"Inkeys 插件 SDK 的示例：演示启动、就绪、退出回调，日志、路径、宿主信息、任务与定时器服务，主栏组件，以及声明式设置项。", false, true },
		};
		for (bool dark : { false, true })
			for (const Plugin& plugin : plugins)
				for (int tab = 0; tab < 2; ++tab)
				{
					ImGuiSession session;
					Design::ConfigureFreeTypeAtlas(*ImGui::GetIO().Fonts);
					ImGui::GetStyle().FontScaleDpi = scale;
					std::array<ImFont*, 2> fonts{};
					for (int weight = 0; weight < 2; ++weight)
					{
						auto config = Design::FreeTypeTextFontConfig(false, Design::TextFontRole::Design, false);
						fonts[weight] = ImGui::GetIO().Fonts->AddFontFromMemoryTTF(
							const_cast<char*>(sources[weight].bytes.data()), static_cast<int>(sources[weight].bytes.size()),
							Design::FontReferenceSize, &config);
					}
					auto iconConfig = Design::IconFontConfig(scale);
					iconConfig.FontLoader = ImFontAtlasGetFontLoaderForStbTruetype();
					auto* icons = ImGui::GetIO().Fonts->AddFontFromMemoryTTF(
						const_cast<char*>(sources.back().bytes.data()), static_cast<int>(sources.back().bytes.size()),
						Design::FontReferenceSize, &iconConfig);
					ImGui::GetIO().FontDefault = fonts[0];
					Design::BindTextFonts(fonts[0], fonts[1]); ImFluent::SetIconFont(icons, Design::IconGlyphScale); Design::ApplyPalette(dark);
					int selected = tab;
					bool changed = false, toggle = true, enabled = true;
					long long count = 1;
					float speed = 1.0F;
					bool sliderActive = false;
					std::string greeting = "你好，Inkeys";
					const auto info = [](const char* id, const char* title, const char* value)
					{
						Design::SettingRow(id, title, value, "", 0.0F, 0.0F, [](const Inkeys::UI::Setting::LayoutRect&) {});
					};
					const auto path = output / (std::string("plugin-detail-") + plugin.file + (tab == 0 ? "-settings-" : "-properties-")
						+ (dark ? "dark-" : "light-") + std::to_string(static_cast<int>(scale * 100)) + ".png");
					const auto failures = SaveSettingFontComparison(path, scale, [&] {
						Design::ConfigureRowAnimations(0, false, 1);
						ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
						ImGui::PushStyleColor(ImGuiCol_WindowBg, Design::PageSurface);
						ImGui::Begin("##plugin-detail-root", nullptr, ImGuiWindowFlags_NoDecoration
							| ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar);
						ImGui::PopStyleColor();
						ImGui::SetCursorPos({ 40 * scale, 12 * scale });
						Design::BeginScrollChild("##plugin-detail-page", { 860 * scale, 1080 * scale });
						// 与 DrawDetail 一致：页头（名称 + 状态胶囊 + 版本）→ 控制块（启用开关、版本说明、安装按钮行）→ 分割线 → 介绍 → 分割线 → 页签。
						Design::PageHeaderWithChip(plugin.name, plugin.version, plugin.installed ? (plugin.bundled ? "已加载（可更新）" : "已加载") : "未安装",
							plugin.installed ? (plugin.bundled ? Design::ChipTone::Caution : Design::ChipTone::Success) : Design::ChipTone::Neutral);
						if (plugin.installed)
							changed |= Design::ToggleRow("##detail-enable", "启用此插件", "被自动禁用的插件在重新启用后，禁用记录会被清除。",
								"\uf60e", enabled, "下次启动时生效");
						if (plugin.bundled)
						{
							const std::string versions = std::string("自带版本 1.2.0  ·  本地版本 ") + (plugin.installed ? plugin.version : "未安装")
								+ "\n运行的是本地版本。插件可能通过自身的更新等功能获得比自带更新的版本，所以 Inkeys 不会自动用自带版本覆盖本地版本。";
							Design::Notice("##detail-bundled", "内置第三方插件", versions.c_str(), ImFluentInfoSeverity_Informational);
							if (!plugin.installed)
								changed |= Design::ButtonGroupRow("##detail-package", "插件安装", "Inkeys 自带此插件的安装版，安装后即可启用。",
									"\uf150", { { "install", "安装", true, false } }) >= 0;
							else
								changed |= Design::ButtonGroupRow("##detail-package", "插件安装",
									"卸载会删除插件的程序文件，可以选择是否保留用户数据；升级或降级会用 Inkeys 自带的版本替换本地版本，用户数据保留。",
									"\uf150", { { "uninstall", "卸载", false, false }, { "replace", "升级", true, false } }) >= 0;
						}
						Design::Divider();
						Design::TextCard("##plugin-introduction-card", plugin.description);
						Design::Divider();
						changed |= Design::TabStrip("plugin-detail-tabs", { "插件设置", "插件属性" }, selected);
						if (selected == 0)
						{
							if (!plugin.installed)
								Design::Text("安装此插件后即可修改它的设置。", ImFluentTextStyle_Body, Design::TextSecondary);
							else if (plugin.bundled)
							{
								changed |= Design::IntegerInputRow("##detail-count", "点名人数", "每次点名抽取的学生人数，1 到 10。", "", count, 1, 10);
							}
							else
							{
								changed |= Design::ToggleRow("##detail-greeting-enabled", "启用问候语", "关闭后下面的“问候语”一项不可编辑。", "", toggle);
								changed |= Design::TextInputRow("##detail-greeting", "问候语", "启动时写进日志。", "", greeting, 64);
								changed |= Design::SliderRow("##detail-speed", "速度", "滑块：松手时提交。", "", speed, 0, 10, sliderActive, "%.1f");
								Design::SectionHeader("操作");
								changed |= Design::ButtonRow("##detail-test", "写入当前时间", "按钮：点击后由插件处理。", "", "测试");
							}
						}
						else
						{
							const auto copyRow = [&](const char* id, const char* title, const char* value)
							{
								changed |= Design::ButtonRow(id, title, value, "", "复制");
							};
							info("##detail-state", "状态", plugin.installed ? "已加载" : "未安装");
							copyRow("##detail-id", "插件 ID", plugin.bundled ? "hickorytrail.islandcaller" : "example.hello");
							copyRow("##detail-version", "版本", plugin.version);
							copyRow("##detail-author", "作者", plugin.bundled ? "AlanCRL, HickoryTrail" : "AlanCRL");
							copyRow("##detail-sdk", "SDK 版本", "0.2.0");
							if (plugin.installed)
								changed |= Design::ButtonRow("##detail-folder", "所在目录",
									plugin.bundled ? "D:\\Inkeys\\Inkeys\\Plugin\\hickorytrail.islandcaller" : "D:\\Inkeys\\Inkeys\\Plugin\\example.hello",
									"", "打开");
							if (plugin.installed)
								changed |= Design::ButtonRow("##detail-log-folder", "打开日志文件夹",
									"在资源管理器中打开存放此插件日志的文件夹。没有写过日志的插件，文件夹是空的。", "\uf42e", "打开");
						}
						ImGui::EndChild(); ImGui::End();
					}, 6);
					checks.Expect(failures == 0, "plugin detail page sample renders through the real WARP backend without a window");
					checks.Expect(!changed && selected == tab, "plugin detail page sample reports no change while idle");
					std::cout << "[PluginDetail] saved " << path.string() << '\n';
				}
	}

	// 插件概览页的版式样张：按 Setting.cpp 与 Setting.Plugins.cpp 的顺序画“内置插件”块（三张内置卡片的位置用导航行代替，
	// 之后是 IslandCaller 行）与“第三方插件”块，服务关闭、开启各一张，深浅色各一套。与上面的样张一样只在设置了 INKEYS_PLUGIN_ROW_SHOTS 时运行。
	void CapturePluginOverviewPages(Checks& checks, const std::array<FontData, 9>& sources, float scale, const std::filesystem::path& output)
	{
		for (bool dark : { false, true })
			for (bool serviceOn : { false, true })
			{
				ImGuiSession session;
				Design::ConfigureFreeTypeAtlas(*ImGui::GetIO().Fonts);
				ImGui::GetStyle().FontScaleDpi = scale;
				std::array<ImFont*, 2> fonts{};
				for (int weight = 0; weight < 2; ++weight)
				{
					auto config = Design::FreeTypeTextFontConfig(false, Design::TextFontRole::Design, false);
					fonts[weight] = ImGui::GetIO().Fonts->AddFontFromMemoryTTF(
						const_cast<char*>(sources[weight].bytes.data()), static_cast<int>(sources[weight].bytes.size()),
						Design::FontReferenceSize, &config);
				}
				auto iconConfig = Design::IconFontConfig(scale);
				iconConfig.FontLoader = ImFontAtlasGetFontLoaderForStbTruetype();
				auto* icons = ImGui::GetIO().Fonts->AddFontFromMemoryTTF(
					const_cast<char*>(sources.back().bytes.data()), static_cast<int>(sources.back().bytes.size()),
					Design::FontReferenceSize, &iconConfig);
				ImGui::GetIO().FontDefault = fonts[0];
				Design::BindTextFonts(fonts[0], fonts[1]); ImFluent::SetIconFont(icons, Design::IconGlyphScale); Design::ApplyPalette(dark);
				bool changed = false, islandCaller = true, hello = true, broken = false;
				const auto path = output / (std::string("plugin-overview-") + (serviceOn ? "on-" : "off-")
					+ (dark ? "dark-" : "light-") + std::to_string(static_cast<int>(scale * 100)) + ".png");
				const auto failures = SaveSettingFontComparison(path, scale, [&] {
					Design::ConfigureRowAnimations(0, false, 1);
					ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
					ImGui::PushStyleColor(ImGuiCol_WindowBg, Design::PageSurface);
					ImGui::Begin("##plugin-overview-root", nullptr, ImGuiWindowFlags_NoDecoration
						| ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar);
					ImGui::PopStyleColor();
					ImGui::SetCursorPos({ 40 * scale, 12 * scale });
					Design::BeginScrollChild("##plugin-overview-page", { 860 * scale, 1080 * scale });
					Design::PageHeader("插件");
					Design::PageContentStart();
					Design::SectionHeader("内置插件");
					changed |= Design::NavigationRow("##ppt", "PPT演示助手 3 Lite", "20260101a\n为正在放映的 PowerPoint 与 WPS 演示提供联动与交互。", "\uf359");
					changed |= Design::ToggleNavigationRow("##isc", "IslandCaller", "AlanCRL, HickoryTrail\n1.0.0", "\uf133", &islandCaller,
						"已加载", Design::ChipTone::Success).toggled;
					Design::SectionHeader("第三方插件");
					changed |= Design::Notice("##restart", "重启后生效", "第三方插件的改动需要重启 Inkeys 后才会生效。",
						ImFluentInfoSeverity_Informational, "立即重启");
					if (!serviceOn)
					{
						ImGui::Dummy({ 0.0F, Design::Pixels(40.0F) });
						Design::CenteredGlyph("\uf133", 64.0F, Design::TextPrimary);
						Design::CenteredTextCard("##intro", "第三方插件可以为 Inkeys 增加新的功能，例如在主栏上添加按钮、与其他教学软件联动。"
							"插件由第三方作者开发，放进插件目录后即可在这里查看、启用和设置。", Design::Pixels(560.0F));
						Design::CenteredNotice("##risk", "启用第三方插件前请了解风险",
							"第三方插件在 Inkeys 进程内运行，拥有与 Inkeys 完全相同的权限：可以读写你的文件、访问网络；启用超级置顶时还会一并获得相应权限。"
							"插件出错可能导致 Inkeys 崩溃。请只启用来源可信的插件。", ImFluentInfoSeverity_Warning, Design::Pixels(560.0F));
						const float available = ImGui::GetContentRegionAvail().x, width = Design::Pixels(Design::ButtonWidth("启用第三方插件"));
						ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (available - width) * 0.5F);
						changed |= Design::AccentButton("启用第三方插件###enable");
					}
					else
					{
						changed |= Design::ButtonGroupRow("##service", "第三方插件服务", "0.2.0", "\uf133",
							{ { "import", "导入插件", false, true }, { "folder", "插件目录", false, false }, { "disable", "禁用第三方插件", false, false } },
							nullptr, Design::GetPalette().notice[ImFluentInfoSeverity_Informational], Design::Stroke) >= 0;
						Design::Divider();
						changed |= Design::ToggleNavigationRow("##hello", "Hello 示例插件", "AlanCRL\n0.2.0", "\uf133", &hello,
							"已启用，重启后加载", Design::ChipTone::Accent).navigate;
						changed |= Design::ToggleNavigationRow("##broken", "示例：无法加载", "Someone\n1.0.0", "\uf133", &broken,
							"无法加载", Design::ChipTone::Critical).navigate;
					}
					ImGui::EndChild(); ImGui::End();
				}, 6);
				checks.Expect(failures == 0, "plugin overview page sample renders through the real WARP backend without a window");
				checks.Expect(!changed, "plugin overview page sample reports no change while idle");
				std::cout << "[PluginOverview] saved " << path.string() << '\n';
			}
	}

	void CheckPageMotionOffscreen(Checks& checks, const std::array<FontData, 9>& sources, float scale)
	{
		// 每份样张独立context，真实DX11上传动态字体；不复用CPU回放的模拟TexID。
		for (bool dark : { false, true })
			for (int scene = 0; scene < 7; ++scene)
			{
				ImGuiSession session;
				Design::ConfigureFreeTypeAtlas(*ImGui::GetIO().Fonts);
				ImGui::GetStyle().FontScaleDpi = scale;
				std::array<ImFont*, 2> fonts{};
				for (int weight = 0; weight < 2; ++weight)
				{
					auto config = Design::FreeTypeTextFontConfig(false, Design::TextFontRole::Design, false);
					fonts[weight] = ImGui::GetIO().Fonts->AddFontFromMemoryTTF(
						const_cast<char*>(sources[weight].bytes.data()), static_cast<int>(sources[weight].bytes.size()),
						Design::FontReferenceSize, &config);
				}
				auto iconConfig = Design::IconFontConfig(scale);
				iconConfig.FontLoader = ImFontAtlasGetFontLoaderForStbTruetype();
				auto* icons = ImGui::GetIO().Fonts->AddFontFromMemoryTTF(
					const_cast<char*>(sources.back().bytes.data()), static_cast<int>(sources.back().bytes.size()),
					Design::FontReferenceSize, &iconConfig);
				ImGui::GetIO().FontDefault = fonts[0];
				Design::BindTextFonts(fonts[0], fonts[1]); ImFluent::SetIconFont(icons); Design::ApplyPalette(dark);
				Design::PageMotionState motion; Design::PageTransitionState transition;
				bool sawOldExit = false, sawNewEntry = false;
				Design::GeneralDraft draft{}; draft.animation = true; draft.animationRate = 1;
				draft.edgeLighting = scene != 2;
				int frame = 0;
				const int capture = scene == 0 ? 12 : scene == 1 ? 30 : scene == 4 ? 20 : scene == 6 ? 78 : 65;
				const auto path = Inkeys::Testing::ArtifactDirectory() / "motion"
					/ (std::string(scene == 4 ? "home-" : "appearance-") + (dark ? "dark-" : "light-")
						+ std::to_string(static_cast<int>(scale * 100)) + "-" + std::to_string(scene) + ".png");
				const auto failures = SaveSettingFontComparison(path, scale, [&] {
					++frame;
					if (frame == 60 && (scene == 2 || scene == 3)) draft.edgeLighting = scene == 2;
					Design::ConfigureRowAnimations(1.0F / 60, true, 1);
					ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
					ImGui::Begin("##motion-warp-root", nullptr, ImGuiWindowFlags_NoDecoration
						| ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar);
					const Design::PageRoute requested{scene >= 5 && frame >= 60 ? 15 : 4, 0};
					const auto displayed = transition.Resolve(requested, 1.0F / 60, true, 1);
					if (transition.Holding()) sawOldExit = displayed.page == 4;
					if (displayed.page == 15) sawNewEntry = true;
					Design::ConfigurePageMotion(motion, static_cast<std::uint64_t>(displayed.page), false, false, 0, transition.Holding());
					if (transition.Holding()) Design::SuppressDepartingPageInput(motion);
					ImGui::SetCursorPos({ 40 * scale, 40 * scale });
					ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 24 * scale, 28 * scale });
					Design::BeginScrollChild("##motion-warp-body", { 860 * scale, 850 * scale }, ImGuiChildFlags_AlwaysUseWindowPadding,
						transition.Holding() ? ImGuiWindowFlags_NoInputs : 0, false, false, true,
						Design::PageScrollbarAlpha(motion) * transition.Opacity(), &motion);
					ImGui::PopStyleVar(); Design::BeginPageMotion(motion);
					Design::BeginScrollChild("##motion-warp-page", { ImGui::GetContentRegionAvail().x, 0 }, ImGuiChildFlags_AutoResizeY);
					if (scene == 4)
						checks.Expect(Design::RenderHome({}) == Design::HomeAction::None,
							"actual WARP home entry performs no synthetic navigation");
					else if (displayed.page == 15)
						checks.Expect(Design::RenderFeedback(0, 1.0F, 0) == Design::FeedbackAction::None,
							"new feedback page is rendered only after outgoing route commit");
					else
					{
						const auto events = Design::RenderGeneral(draft, Design::Section::AppearanceTheme);
						checks.Expect(!events.edgeLightingChanged && !events.animationChanged,
							"actual WARP appearance capture performs no synthetic configuration action");
					}
					if (transition.Holding()) Design::ApplyContentAlpha(ImGui::GetCurrentWindow(), transition.Opacity());
					ImGui::EndChild(); Design::EndPageMotion(); ImGui::EndChild(); ImGui::End();
				}, capture);
				checks.Expect(failures == 0, "real WARP renders page entry and conditional reveal without HWND");
				if (scene == 5) checks.Expect(sawOldExit && !sawNewEntry, "GPU departure sample still renders original page rather than requested new content");
				if (scene == 6) checks.Expect(sawOldExit && sawNewEntry, "GPU sequence commits and fades new content after original page departure");
				std::cout << "[PageMotionOffscreen] " << path.string() << " frames=" << frame << " failures=" << failures << '\n';
			}
	}

	void CheckPageAndConditionalMotion(Checks& checks, ImFont* regular, ImFont* strong, ImFont* icons, float scale)
	{
		using namespace Design;
		BindTextFonts(regular, strong); ImFluent::SetIconFont(icons); ApplyPalette(false);
		auto& io = ImGui::GetIO(); io.ConfigInputTrickleEventQueue = false;
		PageMotionState motion;
		std::uint64_t route = 1;
		bool animated = true, opening = false, departing = false, longPage = false, visible = false, nested = true;
		bool generalPage = false, conditionAtBottom = false, focusRootNextFrame = false;
		float bodyWidth = 700.0F, departureOpacity = 1.0F; std::uint64_t layoutRevision = 0;
		GeneralDraft general{}; general.animation = true; general.animationRate = 1.0F;
		float requestedScroll = -1.0F;
		int actions = 0, frames = 0, startupEffectEdits = 0;
		const ImVec2 outside(-100, -100);
		struct Frame
		{
			ImGuiWindow* owner = nullptr;
			float width = 0, firstY = 0, firstDrawY = 0, after = 0, scroll = 0;
			unsigned firstAlpha = 0, secondAlpha = 0, afterAlpha = 0, thumbAlpha = 0;
			ImRect action;
			std::string retained; ImGuiID firstAction = 0, startupEffectId = 0;
			ImGuiWindow* effectOwner = nullptr; float effectOpacity = 0; bool effectRendered = false;
		};
		auto draw = [&](ImVec2 mouse, bool down, float wheel = 0.0F) {
			io.DisplaySize = { 960 * scale, (generalPage ? 1600 : 700) * scale }; io.DeltaTime = 1.0F / 60;
			io.AddMousePosEvent(mouse.x, mouse.y); io.AddMouseButtonEvent(0, down);
			if (wheel != 0) io.AddMouseWheelEvent(0, wheel);
			ImGui::NewFrame(); ConfigureRowAnimations(io.DeltaTime, animated, 1.0F);
			ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(io.DisplaySize);
			ImGui::Begin("##motion-production-root", nullptr, ImGuiWindowFlags_NoDecoration
				| ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar);
			if (focusRootNextFrame)
			{
				ImGui::FocusWindow(ImGui::GetCurrentWindow());
				ImGui::NavInitWindow(ImGui::GetCurrentWindow(), true);
				focusRootNextFrame = false;
			}
			ConfigurePageMotion(motion, route, opening, false, layoutRevision, departing);
			if (departing) SuppressDepartingPageInput(motion);
			ImGui::SetCursorPos({ 40 * scale, 40 * scale });
			ImGui::PushID(static_cast<int>(route));
			ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 24 * scale, 28 * scale });
			auto* parentDraw = ImGui::GetWindowDrawList();
			const int parentFirst = parentDraw->VtxBuffer.Size;
			BeginScrollChild("##motion-body", { bodyWidth * scale, (generalPage ? 1400 : 360) * scale }, ImGuiChildFlags_AlwaysUseWindowPadding,
				departing ? ImGuiWindowFlags_NoInputs : 0, false, false, true, PageScrollbarAlpha(motion) * departureOpacity, &motion);
			ImGui::PopStyleVar(); Frame frame; frame.owner = ImGui::GetCurrentWindow();
			if (frame.owner->ScrollbarY)
			{
				// native 装饰可能写入父列表，检查真实滑块顶点而不是只检查透明度公式。
				const auto track = ImGui::GetWindowScrollbarRect(frame.owner, ImGuiAxis_Y);
				const auto thumbRgb = ImGui::GetColorU32(ImGuiCol_ScrollbarGrab) & ~IM_COL32_A_MASK;
				auto readThumb = [&](ImDrawList* list, int first) {
					for (int index = first; index < list->VtxBuffer.Size; ++index)
					{
						const auto& vertex = list->VtxBuffer[index];
						if ((vertex.col & ~IM_COL32_A_MASK) == thumbRgb && track.Contains(vertex.pos))
							frame.thumbAlpha = (std::max)(frame.thumbAlpha, vertex.col >> IM_COL32_A_SHIFT);
					}
				};
				readThumb(frame.owner->DrawList, 0); readThumb(parentDraw, parentFirst);
			}
			if (requestedScroll >= 0) { ImGui::SetScrollY(requestedScroll); requestedScroll = -1; }
			BeginPageMotion(motion);
			frame.width = ImGui::GetContentRegionAvail().x;
			BeginScrollChild("##motion-page", { frame.width, 0 }, ImGuiChildFlags_AutoResizeY);
			auto* body = ImGui::GetCurrentWindow();
			if (generalPage)
			{
				const auto events = RenderGeneral(general, Section::AppearanceAnimation);
				startupEffectEdits += events.startupEffectChanged ? 1 : 0;
				frame.effectOwner = body;
				// 内联效果区挂在加载动画父行 ID 下，条件状态与控件均以同一父作用域定位。
				ImGui::PushID("startup-preview");
				frame.startupEffectId = ImHashStr("##select", 0, body->GetID("startup-effect"));
				ImGui::PushID("startup-effect");
				frame.effectRendered = ImGui::GetStateStorage()->GetInt(ImGui::GetID("##description-frame"), -1) == ImGui::GetFrameCount();
				ImGui::PopID();
				const auto effectCondition = ImHashData(&motion.route, sizeof(motion.route), body->GetID("##startup-effect-visibility"));
				ImGui::PopID();
				if (const auto it = motion.conditions.find(effectCondition); it != motion.conditions.end())
					frame.effectOpacity = it->second.reveal.value;
				checks.Expect(!events.edgeLightingChanged && !events.dynamicEdgeLightingChanged,
					"actual appearance motion does not manufacture UI events during layout");
			}
			else
			{
				frame.firstY = ImGui::GetCursorScreenPos().y;
				auto cardAlpha = [&](int first, float* top) {
					unsigned alpha = 0;
					for (int i = first; i < body->DrawList->VtxBuffer.Size; ++i)
					{
						const auto& vertex = body->DrawList->VtxBuffer[i];
						if ((vertex.col & ~IM_COL32_A_MASK) != (Card & ~IM_COL32_A_MASK)) continue;
						alpha = (std::max)(alpha, vertex.col >> IM_COL32_A_SHIFT);
						if (top) *top = (std::min)(*top, vertex.pos.y);
					}
					return alpha;
				};
				int first = body->DrawList->VtxBuffer.Size;
				actions += ButtonRow("##motion-first", "First", "A real setting row", nullptr, "Action");
				frame.action = GImGui->LastItemData.Rect; frame.firstAction = GImGui->LastItemData.ID; frame.firstDrawY = FLT_MAX;
				frame.firstAlpha = cardAlpha(first, &frame.firstDrawY);
				first = body->DrawList->VtxBuffer.Size;
				ButtonRow("##motion-second", "Second", nullptr, nullptr, "Action");
				frame.secondAlpha = cardAlpha(first, nullptr);
				auto extraRows = [&] {
					if (longPage) for (int row = 0; row < 14; ++row)
					{
						ImGui::PushID(row);
						ButtonRow("##motion-extra", "More", nullptr, nullptr, "Action");
						ImGui::PopID();
					}
				};
				if (conditionAtBottom) extraRows();
				if (ConditionalBlock block{"##motion-condition", visible}; block)
				{
					frame.retained = block.RetainText("title", visible ? "Dynamic" : "");
					Notice("##motion-warning", frame.retained.c_str(), "Condition changes the real occupied height");
					if (ConditionalBlock inner{"##motion-nested", nested}; inner)
						ButtonRow("##motion-detail", "Detail", nullptr, nullptr, "Action");
				}
				frame.after = ImGui::GetCursorScreenPos().y;
				first = body->DrawList->VtxBuffer.Size;
				ButtonRow("##motion-after", "After", nullptr, nullptr, "Action");
				frame.afterAlpha = cardAlpha(first, nullptr);
				if (!conditionAtBottom) extraRows();
			}
			ImGui::EndChild(); EndPageMotion(); frame.scroll = frame.owner->Scroll.y;
			ImGui::EndChild(); ImGui::PopID(); ImGui::End(); ImGui::Render(); ++frames;
			CheckDrawData(checks);
			checks.Expect(frame.owner->ScrollMax.x == 0 && frame.owner->Scroll.x == 0 && !frame.owner->ScrollbarX,
				"stable body gutter never manufactures horizontal scroll range or movement");
			return frame;
		};
		auto idle = [&](int count = 1) { Frame f; for (int i = 0; i < count; ++i) f = draw(outside, false); return f; };
		auto frame = idle(); const float width = frame.width;
		checks.Expect(frame.firstAlpha == 0 && frame.secondAlpha == 0,
			"new actual page begins with invisible card geometry while terminal layout is already available");
		frame = idle(6);
		checks.Expect(frame.firstAlpha > frame.secondAlpha && frame.secondAlpha > 0
			&& frame.firstDrawY > frame.firstY && frame.firstDrawY < frame.firstY + 12 * scale,
			"real setting cards overlap their nonlinear upward entry in visual order without moving item layout");
		frame = idle(9);
		const float slowerDrawY = frame.firstDrawY; const unsigned slowerAlpha = frame.firstAlpha;
		frame = idle(7);
		checks.Expect(Near(frame.firstDrawY, frame.firstY, 1) && frame.firstAlpha > 0 && frame.firstAlpha < 255,
			"position reaches its endpoint while the slower opacity curve still has a visible tail");
		frame = idle(24);
		checks.Expect(frame.firstAlpha == 255 && Near(frame.firstDrawY, frame.firstY, 1),
			"real card entry reaches exact stable geometry and alpha");
		checks.Expect(slowerDrawY > frame.firstDrawY + 0.01F && slowerAlpha < 255,
			"slower entry still moves after previous220ms measured against actual final AA geometry");
		auto reachFirstAction = [&](bool enterChildren) {
			const auto previousNavFlags = io.ConfigFlags; io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
			focusRootNextFrame = true; frame = idle();
			bool reached = GImGui->NavId == frame.firstAction;
			for (int attempt = 0; attempt < 12 && !reached; ++attempt)
			{
				io.AddKeyEvent(ImGuiKey_Tab, true); frame = idle();
				io.AddKeyEvent(ImGuiKey_Tab, false); frame = idle();
				reached = GImGui->NavId == frame.firstAction;
				bool childAnchor = false;
				for (auto* window : GImGui->Windows)
					childAnchor |= window->Active && window->ParentWindow == GImGui->NavWindow && window->ChildId == GImGui->NavId;
				// 非NavFlattened子容器是原生导航锚点，Enter进入后再Tab到其真实控件。
				if (!reached && enterChildren && childAnchor)
				{
					io.AddKeyEvent(ImGuiKey_Enter, true); frame = idle();
					io.AddKeyEvent(ImGuiKey_Enter, false); frame = idle();
					reached = GImGui->NavId == frame.firstAction;
				}
			}
			io.ConfigFlags = previousNavFlags;
			return reached;
		};
		const bool baselineTabOnly = reachFirstAction(false);
		const bool baselineKeyboard = reachFirstAction(true);
		checks.Expect(baselineKeyboard, "baseline real keyboard navigation enters native child containers and reaches the first action");
		++route; frame = idle(8);
		const float frozenY = frame.firstDrawY; const unsigned frozenAlpha = frame.firstAlpha;
		departing = true; frame = idle(4);
		checks.Expect(Near(frame.firstDrawY, frozenY, 0.01F) && frame.firstAlpha == frozenAlpha,
			"departing page freezes its actual partially entered pose instead of flashing fully opaque");
		const int beforeDepartureClick = actions;
		const ImVec2 oldAction = frame.action.GetCenter();
		draw(oldAction, false); draw(oldAction, true); draw(oldAction, false);
		checks.Expect(actions == beforeDepartureClick, "fading old content retains its normal palette but cannot execute a mouse action");
		// 使用真实旧正文窗口校验键盘/ActiveID归属，只撤销旧正文，不碰同级导航。
		ImGuiWindow* oldBody = frame.owner;
		ImGui::SetActiveID(ImHashStr("##departing-active"), oldBody);
		GImGui->NavWindow = oldBody; GImGui->NavId = GImGui->NavActivateId = ImHashStr("##departing-nav");
		SuppressDepartingPageInput(motion);
		checks.Expect(GImGui->ActiveId == 0 && GImGui->NavActivateId == 0 && GImGui->NavId == 0,
			"old body active and queued keyboard activation are removed without synthetic key events");
		ImGuiWindow* sibling = oldBody->ParentWindow;
		const ImGuiID siblingId = ImHashStr("##caption-or-sidebar-active");
		ImGui::SetActiveID(siblingId, sibling); GImGui->NavWindow = sibling; GImGui->NavActivateId = siblingId;
		SuppressDepartingPageInput(motion);
		checks.Expect(GImGui->ActiveId == siblingId && GImGui->NavActivateId == siblingId,
			"departure does not suppress sibling caption or navigation interaction");
		ImGui::ClearActiveID(); GImGui->NavActivateId = 0;
		departing = false; ++route; frame = idle(50);
		const bool afterDepartureKeyboard = reachFirstAction(true);
		checks.Expect(afterDepartureKeyboard, "new page keyboard navigation remains reachable after outgoing input ownership is cleared");
		std::cout << "[PageKeyboard] scale=" << scale << " baseline-tab=" << baselineTabOnly
			<< " baseline-child-activation=" << baselineKeyboard << " after-departure=" << afterDepartureKeyboard << '\n';
		visible = false; ++route; frame = idle(3);
		unsigned previousAlpha = frame.afterAlpha; visible = true;
		for (int i = 0; i < 16; ++i)
		{
			frame = idle();
			checks.Expect(frame.afterAlpha >= previousAlpha, "async preceding block insertion cannot make an existing entering card fade backwards");
			previousAlpha = frame.afterAlpha;
		}
		visible = false; frame = idle(34);
		const auto generation = motion.generation;
		idle(); checks.Expect(motion.generation == generation && motion.elapsed >= PageMotionTiming::Total,
			"repeated current-route notifications do not replay page entry");
		longPage = true; ++route;
		bool sawRail = false, sawThumbDuringContent = false;
		const unsigned fullThumbAlpha = ImGui::GetColorU32(ImGuiCol_ScrollbarGrab) >> IM_COL32_A_SHIFT;
		unsigned previousThumbAlpha = 0;
		for (int i = 0; i < 50; ++i)
		{
			frame = idle(); sawRail |= frame.owner->ScrollbarY;
			checks.Expect(Near(frame.width, width, 1), "short-to-long page keeps the exact body width from first visible frame through scrollbar reveal");
			sawThumbDuringContent |= frame.firstAlpha > 0 && frame.firstAlpha < 255
				&& frame.thumbAlpha > 0 && frame.thumbAlpha < fullThumbAlpha;
			checks.Expect(frame.thumbAlpha >= previousThumbAlpha, "actual vertical thumb fades in monotonically with page content");
			previousThumbAlpha = frame.thumbAlpha;
		}
		checks.Expect(sawRail && frame.owner->ScrollMax.y > 0 && PageScrollbarAlpha(motion) == 1,
			"long real page has a scrollable full rail after entry completes");
		checks.Expect(sawThumbDuringContent && frame.thumbAlpha == fullThumbAlpha,
			"actual vertical thumb is already fading while content fades and reaches its exact endpoint");
		departing = true;
		for (float opacity : { 1.0F, 0.75F, 0.5F, 0.25F, 0.0F })
		{
			departureOpacity = opacity; frame = idle();
			checks.Expect(frame.thumbAlpha <= previousThumbAlpha
				&& std::abs(static_cast<float>(frame.thumbAlpha) - fullThumbAlpha * opacity) <= 1.0F,
				"actual departing vertical thumb shares content opacity exactly once and reaches zero");
			previousThumbAlpha = frame.thumbAlpha;
		}
		departing = false; departureOpacity = 1.0F;

		io.AddMouseWheelEvent(-1.0F, 0.0F); frame = draw({200 * scale, 200 * scale}, false); idle();
		checks.Expect(frame.owner->Scroll.x == 0 && frame.owner->ScrollMax.x == 0,
			"real horizontal wheel cannot displace a stable vertical-only body");
		++route; frame = idle(); frame = idle(3);
		const ImVec2 click = frame.action.GetCenter();
		draw(click, false); frame = draw(click, true);
		checks.Expect(motion.elapsed >= PageMotionTiming::Total && frame.firstAlpha == 255,
			"first real pointer press immediately settles entry before registering actionable items");
		draw(click, false);
		checks.Expect(actions == 1, "same pointer action is executed exactly once without swallowing or synthetic replay");
		++route; idle();
		frame = draw({ 200 * scale, 200 * scale }, false, -1);
		checks.Expect(motion.elapsed >= PageMotionTiming::Total, "real wheel input immediately settles page motion");
		idle(2); requestedScroll = 240 * scale; frame = idle(3);
		const float saved = frame.scroll; ++route; idle(2); --route; frame = idle(3);
		checks.Expect(Near(frame.scroll, saved, 1), "returning route replays motion but retains its own existing scroll position");
		opening = true; ++route; idle(3); opening = false; frame = idle();
		checks.Expect(motion.elapsed >= PageMotionTiming::Total && frame.firstAlpha == 255,
			"special home opening hands off to stable content without appending another entry");
		animated = false; longPage = false; visible = false; ++route; frame = idle(5);
		const float baseAfter = frame.after;
		checks.Expect(!frame.owner->ScrollbarY && Near(frame.width, width, 1),
			"short settled page has no fake scrollbar and no extra rail column");
		animated = true; visible = true;
		bool partial = false; float previousAfter = baseAfter;
		for (int i = 0; i < 14; ++i)
		{
			frame = idle(); partial |= frame.after > baseAfter + 1 && i < 8;
			checks.Expect(frame.after >= previousAfter - 1, "conditional insertion smoothly pushes subsequent actual rows downward");
			previousAfter = frame.after;
		}
		const float fullAfter = frame.after;
		checks.Expect(partial && fullAfter > baseAfter + 50 * scale, "conditional content has intermediate occupied heights and a full measured endpoint");
		visible = false; frame = idle();
		checks.Expect(frame.retained == "Dynamic", "disappearing status retains its displayed text while fading out");
		previousAfter = frame.after;
		for (int i = 0; i < 14; ++i)
		{
			frame = idle();
			checks.Expect(frame.after <= previousAfter + 1, "conditional removal smoothly pulls actual following rows upward");
			previousAfter = frame.after;
		}
		checks.Expect(Near(frame.after, baseAfter, 1), "conditional removal reaches exact zero occupied height including final fade frame");
		visible = true; idle(3); visible = false; idle(2); visible = true; frame = idle();
		checks.Expect(frame.after > baseAfter && frame.after < fullAfter,
			"rapid conditional reversal continues from its visible height instead of snapping to endpoints");
		animated = false; frame = idle();
		checks.Expect(Near(frame.after, fullAfter, 1), "disabling global animations immediately settles conditional layout");
		animated = true; longPage = true; visible = true; ++route; frame = idle(50);
		requestedScroll = 500 * scale; frame = idle(3);
		const float anchoredAfter = frame.after; visible = false;
		for (int i = 0; i < 14; ++i)
		{
			frame = idle();
			checks.Expect(Near(frame.after, anchoredAfter, 1.5F), "a conditional block entirely above the viewport preserves the following visible content anchor");
		}
		// 条件块在底部可见区域内变化，必须在Begin前补偿，不能靠上方块的局部修正通过。
		conditionAtBottom = true; visible = false; ++route; idle(50);
		requestedScroll = 100000 * scale; frame = idle(3);
		const float bottomAfter = frame.after; visible = true;
		for (int i = 0; i < 15; ++i)
		{
			frame = idle();
			checks.Expect(Near(frame.after, bottomAfter, 1), "visible bottom insertion preserves the exact footer anchor in the same frame");
		}
		visible = false;
		for (int i = 0; i < 15; ++i)
		{
			frame = idle();
			checks.Expect(Near(frame.after, bottomAfter, 1), "visible bottom removal preserves its footer anchor through the zero-height tail");
		}
		visible = true; idle(14); nested = false;
		for (int i = 0; i < 15; ++i)
		{
			frame = idle();
			checks.Expect(Near(frame.after, bottomAfter, 1), "nested bottom visibility uses one predicted parent extent without double compensation");
		}
		const auto layoutGeneration = motion.generation; bodyWidth = 640;
		frame = idle(2);
		checks.Expect(motion.generation == layoutGeneration && motion.elapsed >= PageMotionTiming::Total && frame.scroll >= 0,
			"body resize invalidates old extent without replaying navigation or invalid scroll");
		const float previousScale = ImGui::GetStyle().FontScaleDpi;
		ImGui::GetStyle().FontScaleDpi *= 1.125F; ++layoutRevision; frame = idle(2);
		checks.Expect(motion.generation == layoutGeneration && motion.elapsed >= PageMotionTiming::Total && frame.scroll >= 0,
			"font scale and language-layout revision remeasure geometry without another entry");
		ImGui::GetStyle().FontScaleDpi = previousScale; bodyWidth = 700; nested = true;
		++route; frame = idle(3);
		checks.Expect(frame.owner->ScrollbarY && PageScrollbarAlpha(motion) < 1, "actual long page keeps its native track while the thumb fades in");
		const ImVec2 railPress = ImGui::GetWindowScrollbarRect(frame.owner, ImGuiAxis_Y).GetCenter();
		draw(railPress, false); frame = draw(railPress, true);
		checks.Expect(motion.elapsed >= PageMotionTiming::Total && PageScrollbarAlpha(motion) == 1,
			"pressing the fading native rail settles and reveals it before the same native press is consumed");
		draw(railPress, false); conditionAtBottom = false;
		++route; io.AddKeyEvent(ImGuiKey_DownArrow, true); idle();
		idle(19);
		checks.Expect(motion.elapsed >= PageMotionTiming::Total, "held navigation-key repeat settles active page entry when it actually repeats");
		io.AddKeyEvent(ImGuiKey_DownArrow, false); idle();
		// 经过实际页面Renderer，不以测试中的独立条件块冒充产品接入。
		generalPage = true; general.edgeLighting = false; ++route; idle(50);
		general.edgeLighting = true; idle(14);
		bool retainedState = false;
		for (const auto& [id, value] : motion.conditions)
			retainedState |= value.generation == motion.generation && value.reveal.value == 1 && value.height > 0;
		checks.Expect(retainedState, "actual RenderGeneral appearance uses persistent conditional motion state");
		general.edgeLighting = false; idle(14);
		general.startupPreview = true; general.startupEffect = 2; frame = idle(14);
		checks.Expect(frame.effectRendered && Near(frame.effectOpacity, 1),
			"actual startup effect row fully reveals through production conditional motion");
		const auto navFlags = io.ConfigFlags; io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
		ImGui::FocusWindow(frame.effectOwner);
		ImGui::SetNavID(frame.startupEffectId, ImGuiNavLayer_Main, frame.effectOwner->NavRootFocusScopeId, ImRect(1, 1, 20, 20));
		GImGui->NavCursorVisible = true; frame = idle();
		checks.Expect(GImGui->NavId == frame.startupEffectId && GImGui->NavIdIsAlive,
			"startup effect combo owns a live native navigation item before closing");
		general.startupPreview = false; frame = idle(3);
		checks.Expect(frame.effectRendered && frame.effectOpacity > 0 && frame.effectOpacity < 1,
			"startup effect row retains its exit visual while collapsing");
		const int popupCount = GImGui->OpenPopupStack.Size;
		io.AddKeyEvent(ImGuiKey_F4, true); idle(); io.AddKeyEvent(ImGuiKey_F4, false); idle();
		checks.Expect(GImGui->OpenPopupStack.Size == popupCount && startupEffectEdits == 0 && general.startupEffect == 2,
			"collapsing startup selector rejects activation while preserving its effect");
		frame = idle(14);
		checks.Expect(!frame.effectRendered && Near(frame.effectOpacity, 0),
			"collapsed startup effect row leaves no live control");
		io.ConfigFlags = navFlags;
		HomeMotionState home; home.entry = HomeMotionState::Entry::Pending;
		checks.Expect(HomeEntryBlocksTitle(home), "opening preparation blocks title actions");
		home.entry = HomeMotionState::Entry::Playing;
		for (bool fadeOnly : { false, true })
		{
			home.fadeOnly = fadeOnly;
			home.entryElapsed = home.EntryTotal() - .001F;
			checks.Expect(HomeEntryBlocksTitle(home), "title actions stay inert through the final settling frame");
		}
		FinishHomeEntry(home); checks.Expect(!HomeEntryBlocksTitle(home), "completion restores title actions");
		std::cout << "[PageConditionalMotion] scale=" << scale << " frames=" << frames << " actions=" << actions << '\n';
	}

	void CheckHomeScrollFollowup(Checks& checks, ImFont* regular, ImFont* strong, float scale)
	{
		Design::BindTextFonts(regular, strong); Design::ApplyPalette(false);
		auto& io = ImGui::GetIO(); io.ConfigInputTrickleEventQueue = false;
		Design::NavigationState state; bool animated = false, dark = false;
		float viewport = 380, rate = 1, requested = -1, lateTarget = -1; ImGuiWindow* lateOwner = nullptr;
		int frames = 0, actions = 0; bool legacyMode = false, benchmarking = false;
		std::array<std::array<std::vector<double>, 2>, 2> samples;
		struct Frame { ImGuiWindow* outer = nullptr; ImGuiWindow* body = nullptr; ImGuiWindow* author = nullptr;
			float scroll = 0, width = 0, reserve = 0, glyphY = FLT_MAX, authorGlyphY = FLT_MAX;
			ImGuiWindow* common = nullptr; ImRect feature{ { FLT_MAX, FLT_MAX }, { -FLT_MAX, -FLT_MAX } };
			ImVec2 text; ImGuiID active = 0; bool bar = false; unsigned alpha = 0; };
		const ImVec2 outside(-100, -100);
		auto draw = [&](ImVec2 mouse, bool down) {
			Design::ApplyPalette(dark); io.DisplaySize = { 1000 * scale, 1000 * scale }; io.DeltaTime = 1.0F / 60;
			io.AddMousePosEvent(mouse.x, mouse.y); io.AddMouseButtonEvent(0, down); ImGui::NewFrame();
			const auto begin = std::chrono::steady_clock::now(); if (!legacyMode) Design::BeginDragScrolling(state);
			Design::ConfigureRowAnimations(io.DeltaTime, animated, rate);
			ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(io.DisplaySize);
			ImGui::Begin("##home-scroll-production-root", nullptr, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize
				| ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoTitleBar);
			ImGui::SetCursorPos({ 40 * scale, 50 * scale });
			ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 28 * scale, 28 * scale });
			if (lateTarget >= 0 && lateOwner) ImGui::SetScrollY(lateOwner, lateTarget);
			Design::BeginScrollChild("##setting-content", { 850 * scale, viewport * scale }, ImGuiChildFlags_AlwaysUseWindowPadding);
			ImGui::PopStyleVar(); Frame frame; frame.outer = ImGui::GetCurrentWindow();
			if (requested >= 0) ImGui::SetScrollY(requested);
			const float available = ImGui::GetContentRegionAvail().x;
			const float pageWidth = (std::min)(available, Design::Pixels(Design::PageMaximumWidth));
			ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (available - pageWidth) * 0.5F);
			Design::BeginScrollChild("##setting-page-content", { pageWidth, 0 }, ImGuiChildFlags_AutoResizeY);
			frame.body = ImGui::GetCurrentWindow(); frame.text = ImGui::GetCursorScreenPos();
			const auto styleBefore = ImGui::GetStyle(); const int colorsBefore = GImGui->ColorStack.Size, varsBefore = GImGui->StyleVarStack.Size;
			actions += Design::RenderHome({ 0, 1.0F, "3.0.0-dev.3981", 0, 0, 1.0F }) != Design::HomeAction::None;
			checks.Expect(ImGui::GetStyle().ScrollbarSize == styleBefore.ScrollbarSize && ImGui::GetStyle().ScrollbarPadding == styleBefore.ScrollbarPadding
				&& ImGui::GetStyle().WindowPadding.x == styleBefore.WindowPadding.x && ImGui::GetStyle().WindowPadding.y == styleBefore.WindowPadding.y
				&& std::memcmp(ImGui::GetStyle().Colors, styleBefore.Colors, sizeof(styleBefore.Colors)) == 0
				&& GImGui->ColorStack.Size == colorsBefore && GImGui->StyleVarStack.Size == varsBefore,
				"actual Home Card/child scopes restore scrollbar fields, padding, all colors and vendor style stack depths exactly");
			ImGui::EndChild(); ImGui::EndChild(); ImGui::End();
			for (auto* window : GImGui->Windows) if (window->Active)
			{
				const std::string name(window->Name);
				if (name.find("##author_") != std::string::npos) frame.author = window;
				if (name.find("##home-common_") != std::string::npos) frame.common = window;
			}
			if (legacyMode) ApplyLegacyDragScrolling(state); else Design::ApplyDragScrolling(state); frame.active = GImGui->ActiveId;
			frame.scroll = frame.outer->Scroll.y + frame.body->Scroll.y;
			frame.width = frame.outer->ContentRegionRect.GetWidth(); frame.reserve = frame.outer->ScrollbarSizes.x; frame.bar = frame.outer->ScrollbarY;
			ImGui::Render(); ++frames;
			if (benchmarking && (!down || !io.MouseClicked[0]))
				samples[legacyMode ? 1 : 0][down ? 1 : 0].push_back(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - begin).count());
			const auto white = io.Fonts->TexUvWhitePixel;
			for (const auto& vertex : frame.body->DrawList->VtxBuffer)
			{
				if (frame.glyphY == FLT_MAX && vertex.col == Design::TextPrimary && (vertex.uv.x != white.x || vertex.uv.y != white.y)) frame.glyphY = vertex.pos.y;
				if (vertex.col == Design::GetPalette().featureTint[0]) frame.feature.Add(vertex.pos);
			}
			if (frame.author) for (const auto& vertex : frame.author->DrawList->VtxBuffer)
				if (frame.authorGlyphY == FLT_MAX && vertex.col == Design::TextPrimary && (vertex.uv.x != white.x || vertex.uv.y != white.y)) frame.authorGlyphY = vertex.pos.y;
			checks.Expect(ImGui::GetDrawData()->Valid && ImGui::GetDrawData()->TotalVtxCount > 0, "actual production Home draws cards and controls every input frame");
			const ImRect rail = ImGui::GetWindowScrollbarRect(frame.outer, ImGuiAxis_Y);
			for (const auto* list : ImGui::GetDrawData()->CmdLists) for (const auto& vertex : list->VtxBuffer)
				if (vertex.pos.x >= rail.Min.x && vertex.pos.x <= rail.Max.x && vertex.pos.y >= rail.Min.y && vertex.pos.y <= rail.Max.y
					&& (vertex.col & ~IM_COL32_A_MASK) == (Design::GetPalette().scrollbar & ~IM_COL32_A_MASK))
					frame.alpha = (std::max)(frame.alpha, (vertex.col >> IM_COL32_A_SHIFT) & 255);
			return frame;
		};
		auto idle = [&](int count = 4) { Frame frame; for (int index = 0; index < count; ++index) frame = draw(outside, false); return frame; };
		Frame frame = idle(8);
		checks.Expect(frame.outer->ScrollbarY && frame.outer->ScrollMax.y > 0, "actual Home content exceeds its real production viewport");
		for (auto source : { ImGuiMouseSource_Mouse, ImGuiMouseSource_TouchScreen })
		{
			io.AddMouseSourceEvent(source); requested = 0; frame = idle(); requested = -1;
			const ImVec2 hero(frame.text.x + 400 * scale, frame.text.y + 140 * scale);
			draw(hero, false); frame = draw(hero, true); const float before = frame.scroll, textBefore = frame.text.y, glyphBefore = frame.glyphY;
			frame = draw({ hero.x, hero.y - 20 * scale }, true);
			if (source == ImGuiMouseSource_Mouse)
			{
				checks.Expect(Near(frame.scroll, before, 1), "mouse drag on Home content no longer scrolls it");
				draw(outside, false);
				continue;
			}
			checks.Expect(Near(frame.scroll - before, 20 * scale, 1) && Near(textBefore - frame.text.y, 20 * scale, 1) && Near(glyphBefore - frame.glyphY, 20 * scale, 1),
				"Home hero drag updates actual Scroll and production content position in the movement frame without an extra frame");
			const auto capture = frame.active;
			frame = draw({ hero.x - 300 * scale, hero.y - 45 * scale }, true);
			checks.Expect(capture && frame.active == capture && Near(frame.scroll - before, 45 * scale, 1), "Home captured drag crosses noninteractive content and sibling regions without losing ownership");
			draw(outside, false); requested = frame.scroll + frame.feature.Min.y - frame.outer->InnerRect.Min.y - 40 * scale; frame = idle(); requested = -1;
			// 真实 feature card 位于 hero 后；用其绘制文本/图标区域起拖，而非空窗口。
			checks.Expect(frame.feature.GetWidth() > 0 && frame.feature.GetHeight() > 0, "actual Home feature tint geometry is present in production DrawData");
			const ImVec2 feature = frame.feature.GetCenter();
			draw(feature, false); frame = draw(feature, true); const float cardBefore = frame.scroll; const auto cardId = frame.active;
			const int actionBefore = actions;
			frame = draw({ feature.x, feature.y - 25 * scale }, true);
			checks.Expect(cardId && frame.active != cardId && Near(frame.scroll - cardBefore, 25 * scale, 1), "actual Home feature content card crosses the native drag threshold and transfers its stable ActiveId to scrolling");
			draw({ feature.x, feature.y - 25 * scale }, false); frame = idle();
			checks.Expect(actions == actionBefore, "dragging Home content card cancels its navigation click exactly once");
			requested = frame.outer->ScrollMax.y; frame = idle(); requested = -1;
			checks.Expect(frame.common && frame.author && frame.authorGlyphY != FLT_MAX, "real Home author/card and common siblings are visible at the bottom");
			if (frame.common && frame.author)
			{
				const ImVec2 author(frame.author->WorkRect.Min.x + scale, frame.author->WorkRect.Min.y + 10 * scale);
				draw(author, false); frame = draw(author, true); const float previous = frame.scroll, authorGlyph = frame.authorGlyphY;
				frame = draw({ author.x, author.y + 20 * scale }, true); const auto ownerId = frame.active;
				checks.Expect(Near(previous - frame.scroll, 20 * scale, 1) && Near(frame.authorGlyphY - authorGlyph, 20 * scale, 1),
					"drag from actual nested Home author card updates ancestor Scroll and actual author glyph vertices in the same movement frame");
				frame = draw({ frame.common->WorkRect.Min.x + 20 * scale, author.y + 30 * scale }, true);
				checks.Expect(ownerId && frame.active == ownerId && Near(previous - frame.scroll, 30 * scale, 1), "captured author drag crosses to the actual common sibling without losing or doubling its owner");
				draw(outside, false); frame = idle(); requested = frame.outer->ScrollMax.y; frame = idle(); requested = -1;
				const ImVec2 common(frame.common->WorkRect.Min.x + 100 * scale, frame.common->WorkRect.Min.y + 50 * scale);
				draw(common, false); frame = draw(common, true); const float commonBefore = frame.scroll; const auto commonId = frame.active;
				frame = draw({ common.x, common.y + 20 * scale }, true);
				checks.Expect(commonId && frame.active != commonId && Near(commonBefore - frame.scroll, 20 * scale, 1), "actual common settings entry transfers its real ActiveId to its nearest scrolling ancestor after the native threshold");
				draw(outside, false); checks.Expect(actions == actionBefore, "nested common/author dragging does not invoke Home actions");
			}

		}
		// 以下首页拖动与基准场景使用触摸来源（鼠标已不再拖动滚动）。
		io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen); requested = 0; frame = idle(); requested = -1;
		legacyMode = true; requested = 0; frame = idle(); requested = -1;
		const ImVec2 baselinePoint(frame.outer->InnerRect.Min.x + 2 * scale, frame.outer->InnerRect.GetCenter().y);
		draw(baselinePoint, false); frame = draw(baselinePoint, true); const float legacyBefore = frame.scroll, legacyGlyph = frame.glyphY;
		frame = draw({ baselinePoint.x, baselinePoint.y - 20 * scale }, true);
		checks.Expect(Near(frame.scroll, legacyBefore) && Near(frame.glyphY, legacyGlyph), "exact accepted legacy helper leaves actual Home Scroll and glyphs one frame behind the movement input");
		frame = draw({ baselinePoint.x, baselinePoint.y - 20 * scale }, true);
		checks.Expect(Near(frame.scroll - legacyBefore, 20 * scale, 1) && Near(legacyGlyph - frame.glyphY, 20 * scale, 1), "exact legacy helper updates real Home only at the next native Begin");
		draw(outside, false); legacyMode = false; requested = 0; frame = idle(); requested = -1;
		const ImVec2 precise(frame.outer->InnerRect.Min.x + 2 * scale, frame.outer->InnerRect.GetCenter().y);
		draw(precise, false); frame = draw(precise, true); const float preciseBefore = frame.scroll;
		float actualDelta = 0;
		for (int index = 1; index <= 20; ++index)
		{ frame = draw({ precise.x, precise.y - index * 0.25F }, true); actualDelta -= io.MouseDelta.y; }
		checks.Expect(Near(frame.scroll - preciseBefore, actualDelta, 1), "high-frequency quarter-pixel events use the real ImGui-quantized MouseDelta without lost or repeated motion");
		ImGui::SetScrollY(frame.outer, frame.outer->Scroll.y + 13 * scale); frame = draw({ precise.x, precise.y - 8 }, true);
		checks.Expect(Near(frame.outer->Scroll.y - preciseBefore - actualDelta, 13 * scale, 1), "an existing native external scroll target retains priority over captured content dragging");
		const float lateBefore = frame.scroll; lateOwner = frame.outer; lateTarget = frame.outer->Scroll.y + 9 * scale;
		frame = draw({ precise.x, precise.y - 11 }, true); lateTarget = -1;
		checks.Expect(Near(frame.scroll - lateBefore, 9 * scale, 1), "an external target posted after drag sampling but before the actual Begin is not overwritten by pending content motion");
		const float resumed = frame.scroll; frame = draw({ precise.x, precise.y - 14 }, true);
		checks.Expect(Near(frame.scroll - resumed, 3, 1), "captured motion rebases from the actual consumed external target on its next frame");
		draw(outside, false); requested = frame.scroll + frame.feature.Min.y - frame.outer->InnerRect.Min.y - 40 * scale; frame = idle(); requested = -1;
		io.ConfigInputTrickleEventQueue = true; const auto tap = frame.feature.GetCenter(); const int tapsBefore = actions;
		draw(tap, false); io.AddMouseButtonEvent(0, true); io.AddMouseButtonEvent(0, false);
		draw(tap, false); frame = draw(tap, false); frame = idle(2);
		checks.Expect(actions == tapsBefore + 1, "a quick real Home card tap with default input trickling invokes exactly one original navigation action");
		io.ConfigInputTrickleEventQueue = false; requested = 0; frame = idle(); requested = -1;
		// 原生末帧目标的对照：真实 SetScrollY 不改变已提交内容，新部署在下一帧 Begin 前消费。
		const float oldScroll = frame.outer->Scroll.y; ImGui::SetScrollY(frame.outer, oldScroll + 18 * scale);
		checks.Expect(Near(frame.outer->Scroll.y, oldScroll), "native frame-end SetScrollY baseline leaves the already-rendered frame unchanged");
		frame = idle(1); checks.Expect(Near(frame.outer->Scroll.y - oldScroll, 18 * scale, 1), "native baseline applies only at the following Begin, unlike the held production drag movement frame");
		requested = 0; frame = idle(); requested = -1;
		for (bool theme : { false, true })
		{
			dark = theme; animated = true; viewport = 2400; frame = idle(24);
			checks.Expect(!frame.bar && frame.reserve == 0, "Home overflow removal completes with no permanent scrollbar reservation");
			const float fullWidth = frame.width; viewport = 380;
			for (int index = 0; index < 12; ++index) { frame = draw(outside, false);
				std::cout << "[HomeScrollbarEnter] scale=" << scale << " step=" << index << " bar=" << frame.bar << " reserve=" << frame.reserve << " width=" << frame.width << " alpha=" << frame.alpha << '\n';
				if (frame.bar && frame.reserve > 0 && frame.reserve < 7.99F * scale) break; }
			checks.Expect(frame.bar && frame.reserve > 0 && frame.reserve < Design::Pixels(Design::ScrollbarTrackSize), "actual Home native scrollbar appears with a partial animated width");
			checks.Expect(frame.width < fullWidth && frame.width > fullWidth - Design::Pixels(Design::ScrollbarTrackSize), "actual Home content width continuously shrinks with its native rail");
			checks.Expect(frame.alpha > 0 && frame.alpha < ((Design::GetPalette().scrollbar >> IM_COL32_A_SHIFT) & 255), "actual Home thumb DrawData fades in together with its width");
			frame = idle(24); const float settled = frame.reserve;
			viewport = 2400;
			for (int index = 0; index < 12; ++index) { frame = draw(outside, false);
				std::cout << "[HomeScrollbarExit] scale=" << scale << " step=" << index << " bar=" << frame.bar << " reserve=" << frame.reserve << " width=" << frame.width << " alpha=" << frame.alpha << '\n';
				if (!frame.bar && frame.reserve > 0 && frame.reserve < settled - 0.01F) break; }
			checks.Expect(!frame.bar && frame.reserve > 0 && frame.reserve < settled, "native hidden Home rail retains only fading decoration and smoothly releases its content width");
			checks.Expect(frame.alpha > 0, "hidden Home rail has actual fading thumb vertices");
			const float reversing = frame.reserve; viewport = 380; frame = draw(outside, false);
			checks.Expect(frame.reserve <= reversing + 0.1F * scale, "quick overflow reversal continues from the currently visible scrollbar width");
			rate = 2.5F; frame = idle(16); viewport = 2400; animated = false; frame = idle(2);
			checks.Expect(!frame.bar && frame.reserve == 0 && Near(frame.width, fullWidth, 1), "animation disable restores full native content width with zero hidden input reservation");
		}
		animated = false; dark = false; viewport = 380; rate = 1;
		for (bool baseline : { true, false })
		{
			legacyMode = baseline; requested = 100 * scale; frame = idle(12); requested = -1;
			benchmarking = true; frame = idle(100); benchmarking = false;
			const ImVec2 point(frame.outer->InnerRect.Min.x + 2 * scale, frame.outer->InnerRect.GetCenter().y);
			draw(point, false); frame = draw(point, true); const float before = frame.scroll;
			benchmarking = true;
			for (int index = 1; index <= 100; ++index) frame = draw({ point.x, point.y - index }, true);
			benchmarking = false; frame = draw({ point.x, point.y - 100 }, true);
			checks.Expect(Near(frame.scroll - before, 100, 1), "both warmed legacy and new CPU samples actually scroll the same production Home by the same total input");
			draw(outside, false); frame = idle();
		}
		for (int baseline = 0; baseline < 2; ++baseline) for (int held = 0; held < 2; ++held)
		{
			auto values = samples[baseline][held]; std::sort(values.begin(), values.end());
			checks.Expect(values.size() == 100, "Home CPU timing separates exactly 100 warmed idle or captured frames per actual implementation");
			if (!values.empty()) std::cout << "[HomeCpuSubmission] scale=" << scale << " legacy=" << baseline << " held=" << held << " samples=" << values.size()
				<< " medianUs=" << values[values.size() / 2] << " p95Us=" << values[values.size() * 95 / 100] << '\n';
		}
		std::cout << "[HomeScrollFollowup] scale=" << scale << " frames=" << frames << '\n';
		Design::ConfigureRowAnimations(0, false, 1); Design::ApplyPalette(false);
	}

	void CheckHomeBrandDesign(Checks& checks, const std::array<ImFont*, 5>& fonts,
		const std::filesystem::path& fontDirectory, float scale)
	{
		using Design::HomeAction;
		const auto& mesh = Design::HomeBrand::Geometry();
		checks.Expect(&mesh == &Design::HomeBrand::Geometry() && mesh.size.y > mesh.size.x*.38F
			&& mesh.vertices.size() < 65536, "complete cached website glyph includes the y descender and fits the native index budget");
		auto& io = ImGui::GetIO(); io.ConfigInputTrickleEventQueue = false;
		const auto previousFlags = io.ConfigFlags;
		io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
		const ImVec2 outside(-100,-100);
		int frames = 0, actionCount = 0, wrappedLicenseRows = 0, wrappedLicenseCases = 0, entryPlays=0, entrySkips=0;
		for (const char* language : {"zh-CN","zh-TW","en-US"})
		{
			checks.Expect(LoadNavigationLabels(fontDirectory,language), "home fixtures load each actual localization source");
			const bool traditional = std::strcmp(language,"zh-TW")==0;
			Design::BindTextFonts(fonts[traditional ? 2 : 0],fonts[traditional ? 3 : 1]); ImFluent::SetIconFont(fonts.back());
			const auto label = [&](const char* key) { return I18n::getA(std::string("SettingsUI/Design/")+key); };
			const std::string welcome = label("HomeWelcome"), signature=label("HomeCopyright");
			const float fullLicenseWidth = Design::TextWidth(label("HomeLicenseName").c_str(),ImFluentTextStyle_Caption);
			checks.Expect(welcome == (traditional ? "歡迎使用 Inkeys3" : std::strcmp(language,"en-US")==0
				? "Welcome to Inkeys3" : "欢迎使用 智绘教Inkeys 3"), "home uses the approved localized welcome");
			checks.Expect(signature.find("2023-2027")!=std::string::npos && (std::strcmp(language,"en-US")!=0
				|| (signature.find("Chen Runlin")!=std::string::npos && signature.find("Chen Yunlam")!=std::string::npos)),
				"copyright retains the full year range and both English names");
			const std::string slogan=label("HeroTitle")+label("HeroJoin")+label("HeroDescription");
			checks.Expect(slogan == (traditional ? "讓螢幕上的書寫行雲流水，讓每一次操作都賞心悅目。" : std::strcmp(language,"en-US")==0
				? "Fluid ink. Beautiful motion. Screen annotation that feels as good as it looks."
				: "让屏幕上的书写行云流水，让每一次操作都赏心悦目。"), "two measured slogan paragraphs retain the exact approved full wording");
			for (bool dark : {false,true}) for (const ImVec2 size : {ImVec2(320,520),ImVec2(480,520),ImVec2(720,520),ImVec2(960,700),ImVec2(1440,900)})
			for (bool expanded : {false,true})
			{
				Design::NavigationState state; state.Resize(size.x); if (state.Expanded()!=expanded) state.Toggle();
				const auto shell=Design::ResolveShellGeometry(size.x,size.y,state);
				float viewport=shell.content.Height(), requested=-1;
				bool probeEntry=false; Design::HomeMotionState gateMotion;
				std::unordered_set<ImU32> inkColors; for (const auto& v : mesh.vertices) inkColors.insert(dark ? v.dark : v.light);
				struct GlyphGroup { ImRect bounds; ImU32 color; };
				struct Frame { ImGuiWindow* outer; ImGuiWindow* page; HomeAction action; ImGuiID hovered, active;
					ImRect brand{{FLT_MAX,FLT_MAX},{-FLT_MAX,-FLT_MAX}}, nav;
					float featureY=FLT_MAX, pageTop, width; std::vector<GlyphGroup> groups; std::vector<std::pair<ImGuiID,HomeAction>> ids; };
				auto draw = [&](ImVec2 mouse, bool down) {
					Design::ApplyPalette(dark); Design::ConfigureRowAnimations(0,false,1);
					io.DisplaySize={size.x*scale,2600*scale}; io.AddMousePosEvent(mouse.x,mouse.y); io.AddMouseButtonEvent(0,down);
					ImGui::NewFrame(); Design::BeginDragScrolling(state);
					ImGui::SetNextWindowPos({0,0}); ImGui::SetNextWindowSize(io.DisplaySize);
					ImGui::Begin("##home-brand-root",nullptr,ImGuiWindowFlags_NoTitleBar|ImGuiWindowFlags_NoResize|ImGuiWindowFlags_NoCollapse
						|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
					ImGui::SetCursorPos({shell.content.left*scale,shell.content.top*scale});
					Design::BeginScrollChild("##setting-content",{shell.content.Width()*scale,viewport*scale},ImGuiChildFlags_AlwaysUseWindowPadding);
					Frame f; f.outer=ImGui::GetCurrentWindow(); if (requested>=0) ImGui::SetScrollY(requested);
					const float available=ImGui::GetContentRegionAvail().x, width=(std::min)(available,Design::Pixels(Design::PageMaximumWidth));
					ImGui::SetCursorPosX(ImGui::GetCursorPosX()+(available-width)*.5F);
					Design::BeginScrollChild("##setting-page-content",{width,0},ImGuiChildFlags_AutoResizeY);
					f.page=ImGui::GetCurrentWindow(); f.pageTop=ImGui::GetCursorScreenPos().y; f.width=ImGui::GetContentRegionAvail().x;
					const int fontStack=GImGui->FontStack.Size, colorStack=GImGui->ColorStack.Size, varStack=GImGui->StyleVarStack.Size;
					if (probeEntry)
					{
						Design::ConfigureHomeMotion(gateMotion,true,1,0,true,1);
						const auto clip=f.outer->ClipRect;
						Design::ConfigureHomeEntryViewport(gateMotion,{0,Inkeys::UI::Setting::TitleBarHeightDip*scale,size.x*scale,size.y*scale},
							{clip.Min.x,clip.Min.y,clip.Max.x,clip.Max.y});
					}
					f.action=Design::RenderHome({0,1,"3.0.0-dev.3981",0,0,1},probeEntry ? &gateMotion : nullptr); actionCount += f.action!=HomeAction::None;
					checks.Expect(fontStack==GImGui->FontStack.Size && colorStack==GImGui->ColorStack.Size && varStack==GImGui->StyleVarStack.Size,
						"real home brand/copyright/card restores font, color and style scopes");
					f.ids={{ImGui::GetID("##home-star"),HomeAction::GitHub},{ImGui::GetID("##home-sponsor"),HomeAction::Support}};
					for (const auto section : {std::pair{"##home-license",1},std::pair{"##home-repositories",1},std::pair{"##home-repositories",3}})
					{
						ImGui::PushID(section.first); ImGui::PushID(section.second);
						for (int line=0;line<10;++line) { ImGui::PushID(line); f.ids.emplace_back(ImGui::GetID("##inline-link"),
							section.second==3 ? HomeAction::GitCode : std::strcmp(section.first,"##home-license")==0 ? HomeAction::License : HomeAction::GitHub); ImGui::PopID(); }
						ImGui::PopID(); ImGui::PopID();
					}
					ImGui::EndChild(); ImGui::EndChild();
					if (probeEntry) Design::RenderHomeEntryOverlay(gateMotion);
					ImGui::End(); Design::ApplyDragScrolling(state);
					f.hovered=GImGui->HoveredId; f.active=GImGui->ActiveId;
					f.nav=f.page->NavRectRel[ImGuiNavLayer_Main]; f.nav.Translate(f.page->Pos);
					ImGui::Render(); ++frames;
					const auto white=io.Fonts->TexUvWhitePixel;
					for (const auto& vertex : f.page->DrawList->VtxBuffer)
					{
						if (vertex.uv.x==white.x && vertex.uv.y==white.y && inkColors.contains(vertex.col)) f.brand.Add(vertex.pos);
						if (vertex.col==Design::GetPalette().featureTint[0]) f.featureY=(std::min)(f.featureY,vertex.pos.y);
					}
					// 从真实字形 quad 聚合文字块，点击定位不复制产品的横幅/版权/按钮高度公式。
					const auto& list=*f.page->DrawList;
					for (const auto& cmd : list.CmdBuffer) for (unsigned i=0;i+5<cmd.ElemCount;++i)
					{
						const auto* index=list.IdxBuffer.Data+cmd.IdxOffset+i;
						if (index[0]!=index[3] || index[2]!=index[4]) continue;
						const auto& a=list.VtxBuffer[cmd.VtxOffset+index[0]]; const auto& c=list.VtxBuffer[cmd.VtxOffset+index[2]];
						if (a.col!=c.col || (a.uv.x==white.x && a.uv.y==white.y) || a.uv.x==c.uv.x || a.uv.y==c.uv.y) continue;
						if (a.pos.y<=f.brand.Max.y || a.pos.y>=f.featureY) continue;
						ImRect bounds(a.pos,c.pos); bool merged=false;
						for (auto& group : f.groups) if (group.color==a.col && group.bounds.Min.y<bounds.Max.y && bounds.Min.y<group.bounds.Max.y
							&& bounds.Min.x>=group.bounds.Max.x-scale*2 && bounds.Min.x<=group.bounds.Max.x+scale*8)
						{ group.bounds.Add(bounds); merged=true; break; }
						if (!merged) f.groups.push_back({bounds,a.col}); i+=5;
					}
					CheckDrawData(checks); return f;
				};
				auto idle = [&](int count=4) { Frame f; for (int i=0;i<count;++i) f=draw(outside,false); return f; };
				Frame frame=idle();
				probeEntry=true; const auto gateFrame=draw(outside,false); probeEntry=false;
				const ImRect hero(gateMotion.heroOrigin,{gateMotion.heroOrigin.x+gateMotion.heroSize.x,gateMotion.heroOrigin.y+gateMotion.heroSize.y});
				if (gateMotion.EntryActive())
				{
					++entryPlays;
					checks.Expect(gateFrame.outer->ClipRect.Contains(hero) && gateMotion.entryElapsed==0,
						"actual language/theme/navigation/scale layout plays only with the whole hero in its viewport");
				}
				else
				{
					++entrySkips;
					checks.Expect(gateMotion.entry==Design::HomeMotionState::Entry::Skipped,
						"insufficient actual matrix layout consumes Show and renders the normal static page");
				}
				frame=idle(1);
				checks.Expect(frame.outer->ScrollMax.y>0 && frame.page->ScrollMax.y==0 && frame.outer->ScrollMax.x==0,
					"real window-sized home scrolls vertically at its ancestor without nested or horizontal overflow");
				viewport=2400; frame=idle();
				const float inset=Design::Pixels(frame.width>=Design::Pixels(700) ? 28.0F : 20.0F);
				checks.Expect(Near(frame.brand.GetWidth(),(std::min)((frame.width-inset*2)*.8F,Design::Pixels(520)),1)
					&& Near(frame.brand.GetHeight()/frame.brand.GetWidth(),mesh.size.y/mesh.size.x,.002F)
					&& frame.brand.Min.y>=frame.pageTop && frame.brand.Max.y<frame.featureY,
					"actual cached rainbow DrawData scales within the hero and retains complete aspect/descender in every theme/width/scale");
				std::vector<float> sloganRows;
				for (const auto& group : frame.groups) if (group.color==Design::GetPalette().heroDescription)
				{
					if (sloganRows.empty() || !Near(sloganRows.back(),group.bounds.Min.y,scale*2)) sloganRows.push_back(group.bounds.Min.y);
					checks.Expect(group.bounds.Min.y>frame.brand.Max.y+scale*20,"real slogan has readable separation below the complete descender");
				}
				const float inner=frame.width-inset*2;
				checks.Expect(Design::TextWidth(slogan.c_str())<=inner ? sloganRows.size()==1 : sloganRows.size()>=2,
					"actual localized slogan uses one regular-weight line when it fits and multiple lines when narrow");
				if (Design::TextWidth(slogan.c_str())>inner && Design::TextWidth(label("HeroTitle").c_str())<=inner
					&& Design::TextWidth(label("HeroDescription").c_str())<=inner)
					checks.Expect(sloganRows.size()==2,"both semantic slogan phrases occupy exactly two equal-style lines when they fit individually");
				for (const auto& group : frame.groups)
					checks.Expect(group.bounds.Min.x>=frame.page->WorkRect.Min.x-scale*2 && group.bounds.Max.x<=frame.page->WorkRect.Max.x+scale*2,
						"actual slogan/copyright/repository/button glyphs stay inside the page budget");
				if (scale==1 && !dark && !expanded && size.x<=720)
				{
					const auto candidates=frame.groups; std::vector<std::pair<ImGuiID,ImVec2>> links;
					for (const auto& group : candidates)
					{
						const ImVec2 point=group.bounds.GetCenter(); frame=draw(point,false);
						for (const auto [id,kind] : frame.ids) if (frame.hovered==id) { links.emplace_back(id,point); break; }
					}
					std::unordered_set<ImGuiID> checked;
					ImRect starBounds,sponsorBounds; int licenseTaps=0; bool licenseFound=false,githubFound=false,gitcodeFound=false,supportFound=false;
					for (const auto [id,point] : links)
					{
						if (!checked.insert(id).second) continue;
						frame=draw(point,false); HomeAction expected=HomeAction::None;
						for (const auto [item,kind] : frame.ids) if (item==id) expected=kind;
						const int before=actionCount; frame=draw(point,true); const ImRect hitBounds=frame.nav;
						checks.Expect(frame.active==id,"new links/buttons receive their real active item on down");
						frame=draw(point,false); checks.Expect(frame.action==expected && actionCount==before+1,"each actual wrapped link/button tap returns exactly its original action once");
						frame=idle(1); checks.Expect(actionCount==before+1,"idle rendering produces no extra home business action");
						// 使用真实轻点留下的焦点和键盘输入，不直接赋值 NavActivateId 伪造激活。
						checks.Expect(GImGui->NavId==id,"each new home link/button retains its actual keyboard focus after a tap");
						// 鼠标激活按原生规则隐藏焦点框；先用 Tab 进入键盘导航，再测试 Enter/Space。
						const int beforeTab=actionCount;
						io.AddKeyEvent(ImGuiKey_Tab,true); draw(outside,false);
						io.AddKeyEvent(ImGuiKey_Tab,false); draw(outside,false); frame=idle(1);
						checks.Expect(GImGui->NavId==id && GImGui->NavCursorVisible && actionCount==beforeTab,
							"real Tab enters keyboard navigation on each focused home link/button without activating it");
						for (const ImGuiKey key : {ImGuiKey_Enter,ImGuiKey_Space})
						{
							const int beforeKey=actionCount;
							io.AddKeyEvent(key,true); const auto keyDown=draw(outside,false);
							io.AddKeyEvent(key,false); const auto keyUp=draw(outside,false);
							checks.Expect((keyDown.action==expected || keyUp.action==expected) && actionCount==beforeKey+1,
								"real Enter/Space activates every wrapped home link and open-source button exactly once");
							frame=idle(1); checks.Expect(actionCount==beforeKey+1 && GImGui->NavId==id && GImGui->NavCursorVisible,
								"keyboard activation retains visible item focus and produces no action on the next idle frame");
						}
						if (id==frame.ids[0].first) starBounds=hitBounds;
						if (id==frame.ids[1].first) sponsorBounds=hitBounds;
						licenseFound |= expected==HomeAction::License; githubFound |= expected==HomeAction::GitHub;
						gitcodeFound |= expected==HomeAction::GitCode; supportFound |= expected==HomeAction::Support;
						wrappedLicenseRows += expected==HomeAction::License; licenseTaps += expected==HomeAction::License;
						viewport=shell.content.Height(); requested=(std::max)(0.0F,point.y-frame.outer->InnerRect.Min.y-viewport*.5F); frame=idle(); requested=-1;
						// 拖动转滚动只对触摸/笔生效，仅在这次拖动期间切换来源。
						io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
						const ImVec2 visible(point.x,point.y-frame.outer->Scroll.y); frame=draw(visible,false); frame=draw(visible,true);
						const float scrollBefore=frame.outer->Scroll.y; const int beforeDrag=actionCount;
						frame=draw({visible.x,visible.y-25*scale},true);
						checks.Expect(frame.active!=id && Near(frame.outer->Scroll.y-scrollBefore,25*scale,1),"new text links and open-source buttons transfer capture to real scrolling after the native threshold");
						frame=draw({visible.x,visible.y-25*scale},false); checks.Expect(actionCount==beforeDrag,"dragging a new home link/button cancels the click action");
						io.AddMouseSourceEvent(ImGuiMouseSource_Mouse);
						viewport=2400; requested=0; frame=idle(); requested=-1; frame=idle();
					}
					checks.Expect(licenseFound && githubFound && gitcodeFound && supportFound,"actual drawn copyright/repository/star/sponsor controls expose all four business actions");
					wrappedLicenseCases += licenseTaps>=2;
					checks.Expect(fullLicenseWidth<=frame.width-inset*2 || licenseTaps>=2,"every license name fragment remains clickable when the real constrained content forces multiple lines");
					checks.Expect(starBounds.GetWidth()>0 && Near(starBounds.GetWidth(),sponsorBounds.GetWidth(),1)
						&& !starBounds.Overlaps(sponsorBounds),"real ImFluent star and heart button hit bounds are equal width and disjoint");
					checks.Expect(size.x!=320 || (Near(starBounds.Min.x,sponsorBounds.Min.x,1) && sponsorBounds.Min.y>=starBounds.Max.y),
						"constrained card content moves full width star/sponsor controls below the copy and stacks them without overlap");
				}
			}
		}
		checks.Expect(scale!=1 || wrappedLicenseRows>=3,"all real localized license controls were tapped without opening external applications");
		checks.Expect(scale!=1 || wrappedLicenseCases>0,"actual localized license link fragments include at least one genuinely wrapped case");
		checks.Expect(entryPlays>0 && entrySkips>0,"real three-language/theme/navigation size matrix includes both fitting and skipped entries");
		checks.Expect(LoadNavigationLabels(fontDirectory),"home tests restore the default Chinese fixtures for existing regressions");
		Design::BindTextFonts(fonts[0],fonts[1]); Design::ApplyPalette(false); Design::ConfigureRowAnimations(0,false,1);
		io.ConfigFlags = previousFlags;
		std::cout << "[HomeBrandDesign] scale=" << scale << " frames=" << frames << " linkTaps=" << actionCount
			<< " entry-plays="<<entryPlays<<" entry-skips="<<entrySkips<<'\n';
	}

	void CheckFrameSubmission(Checks& checks)
	{
		ImDrawList list(nullptr);
		list.VtxBuffer.resize(3); list.IdxBuffer.resize(3); list.CmdBuffer.resize(1);
		for (int i=0;i<3;++i)
		{
			list.VtxBuffer[i]={{static_cast<float>(i),static_cast<float>(i+1)},{.25F,.5F},IM_COL32(50,100,150,255)};
			list.IdxBuffer[i]=static_cast<ImDrawIdx>(i);
		}
		// ImVector::resize 不运行元素构造；显式初始化 callback/offset，避免把未定义字节当真实渲染命令。
		auto& cmd=list.CmdBuffer[0]; cmd=ImDrawCmd{};
		cmd.ClipRect={0,0,100,100}; cmd.TexRef=ImTextureRef(ImTextureID(31)); cmd.ElemCount=3;
		ImDrawData data; data.Valid=true; data.DisplaySize={100,100}; data.FramebufferScale={1,1};
		data.CmdLists.push_back(&list); data.CmdListsCount=1; data.TotalVtxCount=data.TotalIdxCount=3;
		Design::FrameSubmissionKey key; key.output.epoch=1; key.target=7; key.clear={.1F,.2F,.3F,1};
		Design::FrameSubmissionCache snapshot;
		checks.Expect(!snapshot.CanSkip(&data,key),"first output must actually submit before it can be deduplicated");
		snapshot.ConfirmPresented(&data,key);
		const auto stored=snapshot.StoredBytes(); const auto capacity=snapshot.Capacity();
		checks.Expect(stored>0 && stored<Design::FrameSubmissionCache::BudgetBytes && snapshot.CanSkip(&data,key),
			"successful output owns a bounded exact value snapshot");
		for (int i=0;i<100;++i) checks.Expect(snapshot.CanSkip(&data,key),"unchanged frames reuse the same successful output");
		checks.Expect(snapshot.StoredBytes()==stored && snapshot.Capacity()==capacity,"duplicate comparison does not grow or overwrite snapshot storage");
		auto reject=[&](auto mutate,auto restore) {
			mutate(); checks.Expect(!snapshot.CanSkip(&data,key),"each actual renderer field mutation forces submission");
			restore(); checks.Expect(snapshot.CanSkip(&data,key),"restoring exact output matches the owned successful snapshot");
		};
		auto scalar=[&](auto& field) { const auto old=field; reject([&]{field+=1;},[&]{field=old;}); };
		scalar(list.VtxBuffer[0].pos.x); scalar(list.VtxBuffer[0].pos.y);
		scalar(list.VtxBuffer[0].uv.x); scalar(list.VtxBuffer[0].uv.y); scalar(list.VtxBuffer[0].col);
		scalar(list.IdxBuffer[0]); scalar(cmd.ClipRect.x); scalar(cmd.ClipRect.y); scalar(cmd.ClipRect.z); scalar(cmd.ClipRect.w);
		scalar(cmd.TexRef._TexID); scalar(cmd.VtxOffset); scalar(cmd.IdxOffset); scalar(cmd.ElemCount);
		scalar(data.DisplayPos.x); scalar(data.DisplaySize.x); scalar(data.FramebufferScale.x);
		checks.Expect(!snapshot.CanSkip(&data,key,true),"explicit resource or layout transaction never skips submission");
		reject([&]{cmd.UserCallback=ImDrawCallback_ResetRenderState;},[&]{cmd.UserCallback=nullptr;});
		// 只切换后端混合状态的预乘回调（组件页预览）按回调与参数的值比较：相同可复用，换回调或换参数都强制提交。
		cmd.UserCallback=ImGui_ImplDX11_PremultipliedBegin; snapshot.ConfirmPresented(&data,key);
		checks.Expect(snapshot.CanSkip(&data,key),"state-only premultiplied callbacks are compared by value and can be reused");
		reject([&]{cmd.UserCallback=ImGui_ImplDX11_PremultipliedEnd;},[&]{cmd.UserCallback=ImGui_ImplDX11_PremultipliedBegin;});
		reject([&]{cmd.UserCallbackData=&key;},[&]{cmd.UserCallbackData=nullptr;});
		reject([&]{cmd.UserCallback=ImDrawCallback_ResetRenderState;},[&]{cmd.UserCallback=ImGui_ImplDX11_PremultipliedBegin;});
		cmd.UserCallback=ImGui_ImplDX11_PremultipliedEnd; snapshot.ConfirmPresented(&data,key);
		checks.Expect(snapshot.CanSkip(&data,key),"the premultiplied end callback is also reusable on its own");
		// 其他回调即使两帧完全相同也不能成为可复用的基准。
		cmd.UserCallback=ImDrawCallback_ResetRenderState; snapshot.ConfirmPresented(&data,key);
		checks.Expect(!snapshot.CanSkip(&data,key),"identical frames with any other callback still force submission");
		cmd.UserCallback=nullptr; snapshot.ConfirmPresented(&data,key);
		ImTextureData texture; texture.SetTexID(31); texture.SetStatus(ImTextureStatus_OK);
		ImVector<ImTextureData*> textures; textures.push_back(&texture); data.Textures=&textures;
		for (const auto status : {ImTextureStatus_WantCreate,ImTextureStatus_WantUpdates,ImTextureStatus_WantDestroy,ImTextureStatus_Destroyed})
		{
			texture.SetStatus(status); checks.Expect(!snapshot.CanSkip(&data,key),"every pending texture lifecycle action executes the real backend");
		}
		texture.SetStatus(ImTextureStatus_OK); cmd.TexRef=texture.GetTexRef();
		checks.Expect(snapshot.CanSkip(&data,key),"texture indirection compares the actual GetTexID rather than pointer storage");
		texture.SetTexID(ImTextureID_Invalid); checks.Expect(!snapshot.CanSkip(&data,key),"not-yet-uploaded indirect texture is rejected before GetTexID assertions");
		texture.SetTexID(31); cmd.TexRef=ImTextureRef(ImTextureID(31)); data.Textures=nullptr;
		for (int i=0;i<14;++i)
		{
			auto changed=key;
			switch(i)
			{
			case 0: ++changed.output.epoch; break; case 1: ++changed.output.fontSerial; break;
			case 2: ++changed.output.language; break; case 3: ++changed.output.backdrop; break;
			case 4: changed.clear[0]+=.1F; break; case 5: ++changed.cacheRevision; break;
			case 6: ++changed.target; break; case 7: ++changed.showSerial; break; case 8: ++changed.hideSerial; break;
			case 9: ++changed.themeSerial; break; case 10: changed.output.geometry[0]+=1; break; case 11: changed.output.material[0]=.5F; break;
			case 12: ++changed.demoRevision; break;
			case 13: ++changed.previewRevision; break;
			}
			checks.Expect(!snapshot.CanSkip(&data,changed),"target/session/material/font/cache identities invalidate a duplicate");
		}
		list.VtxBuffer[0].col=IM_COL32(1,2,3,255);
		checks.Expect(!snapshot.CanSkip(&data,key),"unsuccessful attempted output cannot replace last successful presentation");
		snapshot.Reset(); checks.Expect(!snapshot.CanSkip(&data,key),"failed or occluded submission requires the next identical frame to retry");
		snapshot.ConfirmPresented(&data,key); checks.Expect(snapshot.CanSkip(&data,key),"real successful retry publishes its own snapshot");
		list.VtxBuffer.resize(static_cast<int>(Design::FrameSubmissionCache::BudgetBytes/sizeof(ImDrawVert)+1));
		data.TotalVtxCount=list.VtxBuffer.Size; snapshot.ConfirmPresented(&data,key);
		checks.Expect(snapshot.StoredBytes()==0 && !snapshot.CanSkip(&data,key) && snapshot.Capacity()==capacity,
			"over-budget output submits normally without growing snapshot memory");
		Design::HomeMotionState motion; motion.entry=Design::HomeMotionState::Entry::Playing;
		checks.Expect(Design::RequiresHomeEntrySubmission(motion),"unprepared entry must count only actual submissions");
		motion.preparation.managed=motion.preparation.ready=motion.preparation.keyValid=motion.preparation.revealReady=true;
		motion.preparation.fullFrame=false; motion.preparation.key=key.output;
		motion.entryElapsed=Design::HomeEntryTiming::WritingEnd+.01F; motion.delta=.05F;
		const auto submitted=motion.preparation.submitted;
		for (int i=0;i<14;++i)
		{
			Design::BeginHomeEntryFrame(motion,key.output);
			checks.Expect(!Design::RequiresHomeEntrySubmission(motion),"ordinary cached hold and dock may reuse exact output");
		}
		checks.Expect(motion.entryElapsed>Design::HomeEntryTiming::DockStart && motion.preparation.submitted==submitted,
			"skipped hold frames advance the 600ms clock without inventing backend warm successes");
		motion.preparation.fullFrame=true; checks.Expect(Design::RequiresHomeEntrySubmission(motion),"capture and restore full layout frames always submit");
		std::cout<<"[FrameSubmission] snapshot-budget="<<Design::FrameSubmissionCache::BudgetBytes<<" exact-fields=17 invalidation-keys=12\n";
	}

	void CheckHomeEntryPreparation(Checks& checks)
	{
		using Timing=Design::HomeEntryTiming;
		checks.Expect(Near(Timing::Total,1.98F) && Near(Timing::Writing,.90F) && Near(Timing::Hold,.32F),
			"one shared timing definition keeps the brisk entrance, writing and opaque hold");
		Design::HomeMotionState state; Design::HomeEntryFrameKey key;
		key.geometry={1000,1100,1,1,200,32,1000,1100,20,1}; key.epoch=1; key.fontSerial=1;
		state.home=true; state.showSerial=1; state.entry=Design::HomeMotionState::Entry::Playing;
		state.entryElapsed=.4F; state.entryLayoutValidated=true;
		const ImVec4 solidColor(.4F,.5F,.6F,1);
		checks.Expect(Design::CanOmitHomeEntryRootBackground(state,true,1,solidColor),
			"active home entry with opaque style and Solid clear permits only root background alpha override");
		checks.Expect(!Design::CanOmitHomeEntryRootBackground(state,false,1,solidColor)
			&& !Design::CanOmitHomeEntryRootBackground(state,true,.8F,solidColor)
			&& !Design::CanOmitHomeEntryRootBackground(state,true,1,{.4F,.5F,.6F,.8F})
			&& !Design::CanOmitHomeEntryRootBackground(state,true,1,{1.1F,.5F,.6F,1}),
			"transparent backdrop/style/background and non-normalized RGB cannot use redundant root suppression");
		auto inactive=state; Design::FinishHomeEntry(inactive);
		checks.Expect(!Design::CanOmitHomeEntryRootBackground(inactive,true,1,solidColor),"static or finished setting root retains legacy background");
		Design::ConfigureHomeMotion(state,true,1,.05F,true,5);
		checks.Expect(!Design::BeginHomeEntryFrame(state,key) && state.entryElapsed==.4F,
			"fastest animation rate cannot advance unprepared first frame");
		Design::CompleteHomeEntryFrame(state,true,true); Design::CompleteHomeEntryFrame(state,true,true);
		checks.Expect(state.preparation.warmFrames==1 && !state.preparation.ready,"duplicate completion cannot count as second successful warm frame");
		Design::BeginHomeEntryFrame(state,key); Design::CompleteHomeEntryFrame(state,true,true);
		checks.Expect(state.preparation.ready && state.entryElapsed==.4F,"exactly two distinct full submitted frames prepare entry");
		checks.Expect(Design::BeginHomeEntryFrame(state,key) && Near(state.entryElapsed,.65F),
			"ready opaque frame skips invisible background and advances clamped rate-scaled delta");
		Design::CompleteHomeEntryFrame(state,true,true);
		const auto ready=state;
		for (int field=0;field<27;++field)
		{
			state=ready; state.entryLayoutValidated=true; auto changed=key;
			if (field<10) changed.geometry[field]+=1;
			else if (field<14) changed.fonts[field-10]+=1;
			else switch (field)
			{
			case 14: ++changed.epoch; break; case 15: ++changed.fontSerial; break; case 16: ++changed.language; break;
			case 17: ++changed.texture; break; case 18: ++changed.atlasWidth; break; case 19: ++changed.atlasHeight; break;
			case 20: changed.dark=!changed.dark; break;
			case 26: ++changed.backdrop; break;
			default: changed.material[field-21]+=.1F; break;
			}
			checks.Expect(!Design::BeginHomeEntryFrame(state,changed) && !state.preparation.ready && !state.entryLayoutValidated
				&& state.entryElapsed==ready.entryElapsed,"every actual layout/font/atlas/epoch/theme/language key invalidates fast frame without replay");
		}
		state=ready; Design::BeginHomeEntryFrame(state,key); Design::CompleteHomeEntryFrame(state,false,false);
		checks.Expect(!state.preparation.ready && state.entryElapsed==ready.entryElapsed,
			"failed submission rolls back consumed delta and forces real resource preparation");
		for (int failure=0;failure<8 && state.EntryActive();++failure)
		{ Design::BeginHomeEntryFrame(state,key); Design::CompleteHomeEntryFrame(state,false,false); }
		checks.Expect(!state.EntryActive() && state.preparation.attempts<=6,"failed preparation is bounded and cannot permanently trap loading overlay");
		state=ready; state.entryElapsed=Timing::WritingEnd-.01F;
		for (int frame=0;frame<2;++frame)
		{
			checks.Expect(!Design::BeginHomeEntryFrame(state,key) && state.entryElapsed==Timing::WritingEnd,
				"rate 5 captures only after writing completes while the cover remains opaque");
			state.preparation.layoutReady=frame==1;
			Design::CompleteHomeEntryFrame(state,true,true,frame==1);
		}
		checks.Expect(state.preparation.revealReady && Design::BeginHomeEntryFrame(state,key),
			"successful no-logo capture freezes background throughout hold");
		state.entryElapsed=Timing::DockStart;
		checks.Expect(Design::BeginHomeEntryFrame(state,key) && state.entryElapsed>Timing::DockStart,
			"translucent docking freezes page and navigation CPU generation");
		state.entryElapsed=Timing::Total-.005F;
		for (int frame=0;frame<2;++frame)
		{
			checks.Expect(!Design::BeginHomeEntryFrame(state,key) && state.EntryActive(),
				"terminal child warm frames stay hidden behind cached page");
			state.preparation.layoutReady=true;
			Design::CompleteHomeEntryFrame(state,true,true);
		}
		checks.Expect(state.preparation.restoreReady && !Design::BeginHomeEntryFrame(state,key) && !state.EntryActive(),
			"after two full terminal submissions normal static frame resumes");
		// 即使字体/提交都成功，旧 native ContentSize 仍不能作为截图或恢复完成的依据。
		state=ready; state.entryElapsed=Timing::WritingEnd-.01F;
		for (int frame=0;frame<2;++frame)
		{ Design::BeginHomeEntryFrame(state,key); Design::CompleteHomeEntryFrame(state,true,true,true); }
		checks.Expect(!state.preparation.revealReady && !state.preparation.layoutReady && state.entryElapsed==Timing::WritingEnd,
			"two successful frames with unconsumed native sizes cannot publish a page snapshot");
		Design::BeginHomeEntryFrame(state,key); state.preparation.layoutReady=true; Design::CompleteHomeEntryFrame(state,true,true,true);
		checks.Expect(state.preparation.revealReady && state.preparation.revealFrames==3,
			"capture readiness follows the actual layout measurement instead of a larger fixed warm-frame constant");
		state.entryElapsed=Timing::Total-.005F;
		for (int frame=0;frame<2;++frame)
		{ Design::BeginHomeEntryFrame(state,key); Design::CompleteHomeEntryFrame(state,true,true); }
		checks.Expect(!state.preparation.restoreReady && state.EntryActive(),"unconsumed native restore sizes stay behind the cache after two successful submissions");
		Design::BeginHomeEntryFrame(state,key); state.preparation.layoutReady=true; Design::CompleteHomeEntryFrame(state,true,true);
		checks.Expect(state.preparation.restoreReady && state.preparation.restoreFrames==3,"restoration also waits for current native layout readiness");
		state.preparation.restoreReady=false; state.preparation.restoreFrames=0;
		for (int frame=0;frame<6 && state.EntryActive();++frame)
		{ Design::BeginHomeEntryFrame(state,key); Design::CompleteHomeEntryFrame(state,true,true); }
		checks.Expect(!state.EntryActive() && state.preparation.restoreFrames==6,"nonconverging native layout restoration terminates within its existing six-submission budget");
		state=ready; state.entryElapsed=Timing::WritingEnd-.01F;
		for (int frame=0;frame<6 && state.EntryActive();++frame)
		{ Design::BeginHomeEntryFrame(state,key); Design::CompleteHomeEntryFrame(state,true,true,true); }
		checks.Expect(!state.EntryActive() && state.preparation.revealFrames==6,"nonconverging native capture layout also terminates within the six-submission budget");
		state=ready; Design::ConfigureHomeMotion(state,true,2,.05F,true,1);
		checks.Expect(state.entry==Design::HomeMotionState::Entry::Pending && !state.preparation.ready && !state.preparation.managed,
			"new actual Show discards prior preparation without retaining GPU or ImGui resource pointers");
		state=ready; Design::ConfigureHomeMotion(state,false,1,.05F,true,1);
		checks.Expect(!state.EntryActive(),"navigation away terminates prepared overlay without late replay");
		std::cout<<"[HomeEntryPreparation] total="<<Timing::Total<<" ready-frames=2 invalidation-keys=27 bounded-state-bytes="
			<<sizeof(state.preparation)<<'\n';
	}

	void CheckHomeMotion(Checks& checks, ImFont* regular, ImFont* strong, ImFont* icons, float scale)
	{
		CheckHomeEntryPreparation(checks);
		Design::BindTextFonts(regular,strong); ImFluent::SetIconFont(icons); Design::ApplyPalette(false);
		auto& io=ImGui::GetIO(); io.ConfigInputTrickleEventQueue=false;
		Design::HomeMotionState motion;
		std::uint64_t serial=1; bool enabled=true, allowed=true, dark=false, popup=false;
		int entryMode=2;
		float delta=1.0F/60, rate=1, scroll=0, viewport=800;
		bool resetScroll=false;
		std::uint64_t hideSerial=0,consumedHideSerial=0;
		Design::NavigationState resetNavigation; Design::NavigationDestination resetDestination;
		const ImVec2 outside(-100,-100);
		struct Frame { std::vector<ImVec2> text; int vertices=0, indices=0; float scroll=0, maximum=0; ImRect clip; ImGuiWindow* window=nullptr; };
		auto frame=[&](ImVec2 mouse, ImGuiMouseSource source=ImGuiMouseSource_Mouse, bool down=false) {
			io.DisplaySize={1000*scale,1000*scale}; io.DeltaTime=1.0F/60;
			io.AddMouseSourceEvent(source); io.AddMousePosEvent(mouse.x,mouse.y); io.AddMouseButtonEvent(0,down);
			ImGui::NewFrame(); Design::ApplyPalette(dark); Design::ConfigureRowAnimations(0,false,1);
			ImGui::SetNextWindowPos({0,0}); ImGui::SetNextWindowSize(io.DisplaySize);
			ImGui::Begin("##home-motion-root",nullptr,ImGuiWindowFlags_NoTitleBar|ImGuiWindowFlags_NoResize
				|ImGuiWindowFlags_NoCollapse|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
			const bool reset=Design::ConsumeSettingHomeReset(hideSerial,consumedHideSerial,resetDestination,resetNavigation,motion);
			resetScroll|=reset;
			Design::BeginScrollChild("##motion-scroll",{900*scale,viewport*scale},0,0,resetScroll);
			if (!resetScroll) ImGui::SetScrollY(scroll);
			resetScroll=false;
			Design::ConfigureHomeMotion(motion,true,serial,delta,enabled,rate,allowed,
				Inkeys::UI::Setting::ShouldPlaySettingEntryAnimation(entryMode,serial));
			const bool entryBlocked=Design::CancelHomeEntryOnInput(motion);
			const auto actualClip=ImGui::GetCurrentWindow()->ClipRect;
			Design::ConfigureHomeEntryViewport(motion,{0,Inkeys::UI::Setting::TitleBarHeightDip*scale,io.DisplaySize.x,io.DisplaySize.y},
				{actualClip.Min.x,actualClip.Min.y,actualClip.Max.x,actualClip.Max.y});
			ImGui::PushStyleVar(ImGuiStyleVar_DisabledAlpha,1); ImGui::BeginDisabled(entryBlocked);
			checks.Expect(Design::RenderHome({0,1,"test",0,0,1},&motion)==Design::HomeAction::None,
				"home animation never dispatches a business action");
			ImGui::EndDisabled(); ImGui::PopStyleVar();
			Frame result; const auto* window=ImGui::GetCurrentWindow(); result.window=ImGui::GetCurrentWindow();
			result.scroll=window->Scroll.y; result.maximum=window->ScrollMax.y; result.clip=window->ClipRect;
			const auto& draw=*ImGui::GetWindowDrawList();
			result.vertices=draw.VtxBuffer.Size; result.indices=draw.IdxBuffer.Size;
			const auto white=io.Fonts->TexUvWhitePixel;
			for (const auto& v : draw.VtxBuffer) if (v.uv.x!=white.x || v.uv.y!=white.y) result.text.push_back(v.pos);
			ImGui::EndChild();
			if (popup) ImGui::OpenPopup("##motion-gate");
			if (ImGui::BeginPopup("##motion-gate")) { ImGui::TextUnformatted("gate"); if (!popup) ImGui::CloseCurrentPopup(); ImGui::EndPopup(); }
			Design::RenderHomeEntryOverlay(motion);
			ImGui::End(); ImGui::Render(); CheckDrawData(checks); return result;
		};
		auto idle=[&](int count=180) { Frame result; for (int i=0;i<count;++i) result=frame(outside); return result; };
		idle();
		checks.Expect(motion.entries==1 && !motion.EntryActive() && motion.x==0 && motion.y==0,
			"first home entry plays once then reaches a stable neutral pose");
		const auto allocations=motion.cache.allocations, rebuilt=motion.cache.rebuilds;
		const Frame resting=idle(10);
		checks.Expect(motion.cache.rebuilds==rebuilt && motion.cache.allocations==allocations,
			"settled real homepage reuses transformed geometry with no hot-path cache allocation");
		const ImVec2 center(motion.brandOrigin.x+motion.brandWidth*.5F,motion.brandOrigin.y+Design::HomeBrand::Height(motion.brandWidth)*.5F);
		for (const ImVec2 corner : {ImVec2(-1,-1),ImVec2(1,-1),ImVec2(-1,1),ImVec2(1,1)})
		{
			const ImVec2 point(center.x+corner.x*motion.brandWidth*.49F,center.y+corner.y*Design::HomeBrand::Height(motion.brandWidth)*.49F);
			Frame moving; for (int i=0;i<100;++i) moving=frame(point);
			checks.Expect(motion.x*corner.x>.9F && motion.y*corner.y>.9F && std::abs(motion.x)<=1 && std::abs(motion.y)<=1,
				"real mouse corners produce bounded perspective targets without feedback from transformed bounds");
			checks.Expect(moving.vertices==resting.vertices && moving.indices==resting.indices && moving.text.size()==resting.text.size(),
				"perspective keeps real page tessellation and text submission counts unchanged");
			bool same=moving.text.size()==resting.text.size();
			for (size_t i=0;same && i<moving.text.size();++i) same=Near(moving.text[i].x,resting.text[i].x,.1F)&&Near(moving.text[i].y,resting.text[i].y,.1F);
			checks.Expect(same,"actual slogan, copyright, button labels and hit-layout remain still while only the transparent brand moves");
			const auto& mesh=Design::HomeBrand::Geometry(); bool bounds=true,alpha=true;
			for (size_t i=0;i<mesh.vertices.size();++i)
			{
				const auto& v=motion.cache.vertices[i];
				bounds &= v.pos.x>=-Design::Pixels(14) && v.pos.x<=motion.brandWidth+Design::Pixels(14)
					&& v.pos.y>=-Design::Pixels(14) && v.pos.y<=Design::HomeBrand::Height(motion.brandWidth)+Design::Pixels(14);
				alpha &= (v.color&IM_COL32_A_MASK)==(mesh.vertices[i].light&IM_COL32_A_MASK);
			}
			checks.Expect(bounds && alpha,"all transformed descender and antialiasing vertices fit reserved envelope and retain transparent alpha");
		}
		const ImVec2 edge(center.x+motion.brandWidth*.45F,center.y);
		for (const auto source : {ImGuiMouseSource_TouchScreen,ImGuiMouseSource_Pen})
		{
			// 每个来源先建立真实偏转；来源附着在位置事件上，需跨像素移动以避免 ImGui 去重。
			frame({edge.x-Design::Pixels(2),edge.y});
			for (int i=0;i<100;++i) frame(edge);
			checks.Expect(io.MouseSource==ImGuiMouseSource_Mouse && motion.x>.85F,
				"each non-mouse gate starts from an actual mouse-source event and mouse-driven tilt");
			const ImVec2 nonMouseEdge(edge.x+Design::Pixels(2),edge.y);
			for (int i=0;i<100;++i) frame(nonMouseEdge,source);
			checks.Expect(io.MouseSource==source,"actual displaced input event switches to the tested pen or touch source");
			checks.Expect(motion.x==0 && motion.y==0,"touch and pen input return the wordmark to rest despite a nonzero pointer target");
		}
		for (int i=0;i<60;++i) frame(edge);
		allowed=false; idle(); checks.Expect(motion.x==0 && motion.y==0,"navigation overlay and inactive HWND gate return motion to rest"); allowed=true;
		for (int i=0;i<60;++i) frame(edge);
		for (int i=0;i<100;++i) frame(edge,ImGuiMouseSource_Mouse,true);
		frame(outside); checks.Expect(motion.x==0 && motion.y==0,"held input cancels pointer motion without moving page controls");
		for (int i=0;i<60;++i) frame(edge);
		popup=true; for (int i=0;i<100;++i) frame(edge);
		checks.Expect(motion.x==0 && motion.y==0,"real popup blocks perspective even with mouse in brand bounds"); popup=false; idle(3);
		idle();
		for (size_t button=0;button<2;++button)
		{
			const auto bounds=motion.buttonBounds[button];
			const ImVec2 point((bounds.x+bounds.z)*.5F,(bounds.y+bounds.w)*.5F);
			frame(point); frame(point);
			checks.Expect(motion.buttons[button].hovered && motion.buttons[button].elapsed>0 && motion.buttons[button].elapsed<.32F,
				"real open-source button hover starts a short icon feedback once");
			for (int i=0;i<60;++i) frame(point);
			const auto stableBounds=motion.buttonBounds[button];
			checks.Expect(motion.buttons[button].elapsed==.32F && bounds.x==stableBounds.x && bounds.y==stableBounds.y
				&& bounds.z==stableBounds.z && bounds.w==stableBounds.w,"held hover stops its icon pulse without moving the real Fluent hit rectangle");
			idle(3);
		}
		const auto entries=motion.entries;
		dark=true; idle(3); dark=false; idle(3);
		checks.Expect(motion.entries==entries && !motion.EntryActive(),"theme changes and repeated current-page frames do not replay entry");
		Design::ConfigureHomeMotion(motion,false,serial,delta,true,rate);
		checks.Expect(!motion.home && !motion.EntryActive(),"leaving home cancels entrance immediately");
		delta=0; frame(outside);
		checks.Expect(motion.entries==entries && !motion.EntryActive(),"internal navigation back to home does not replay");
		++serial; frame(outside);
		checks.Expect(motion.entries==entries+1 && motion.entryElapsed==0 && motion.EntryActive(),"hidden-to-visible serial starts a fresh entry with rebased time");
		const auto start=Design::ResolveHomeEntryPose(motion);
		for (float time : {1.30F,1.60F,1.898F})
		{
			motion.entryElapsed=HomeEntryPhaseTime(time); frame(outside); const auto pose=Design::ResolveHomeEntryPose(motion);
			checks.Expect(pose.writing==1 && pose.opacity==1 && pose.origin.x==start.origin.x && pose.origin.y==start.origin.y
				&& pose.width==start.width,"all six strokes complete before the exact opaque centre hold");
		}
		motion.entryElapsed=HomeEntryPhaseTime(2.16F); frame(outside); const auto curve=Design::ResolveHomeEntryPose(motion);
		const ImVec2 a(start.origin.x+start.width*.5F,start.origin.y+Design::HomeBrand::Height(start.width)*.5F);
		const ImVec2 b(motion.brandOrigin.x+motion.brandWidth*.5F,motion.brandOrigin.y+Design::HomeBrand::Height(motion.brandWidth)*.5F);
		const ImVec2 c(curve.origin.x+curve.width*.5F,curve.origin.y+Design::HomeBrand::Height(curve.width)*.5F);
		const float deviation=std::abs((b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x))/std::hypot(b.x-a.x,b.y-a.y);
		checks.Expect(curve.opacity>0 && curve.opacity<1 && deviation>scale,"dock fades and follows a real spatial curve away from straight interpolation");
		motion.entryElapsed=HomeEntryPhaseTime(.50F);
		delta=.02F; rate=1; frame(outside);
		const auto openingRebuilds=motion.cache.rebuilds; const auto openingBounds=motion.buttonBounds;
		for (int i=0;i<8;++i) frame(outside);
		checks.Expect(motion.cache.rebuilds==openingRebuilds,"writing and overlay do not recompute the original logo mesh");
		for (size_t i=0;i<openingBounds.size();++i)
			checks.Expect(std::memcmp(&openingBounds[i],&motion.buttonBounds[i],sizeof(ImVec4))==0,"entrance preserves actual home button hit regions");
		const float beforeSpeedChange=motion.entryElapsed;
		rate=2; frame(outside); checks.Expect(Near(motion.entryElapsed-beforeSpeedChange,.04F),"speed changes advance from current entry progress");
		delta=0; frame(outside); const float paused=motion.entryElapsed; frame(outside);
		checks.Expect(motion.entryElapsed==paused,"rebased resume frames do not accumulate hidden or skipped wall time");
		enabled=false; frame(outside); enabled=true; frame(outside);
		checks.Expect(!motion.EntryActive(),"disable finishes current show permanently, re-enable does not replay");
		delta=.02F; scroll=1200; frame(outside); frame(outside);
		const auto originalViewport=frame(outside);
		std::cout<<"[HomeMotionCull] scale="<<scale<<" viewport="<<viewport*scale
			<<" scroll="<<originalViewport.scroll<<" max="<<originalViewport.maximum
			<<" brandBottom="<<motion.brandOrigin.y+Design::HomeBrand::Height(motion.brandWidth)+Design::Pixels(14)
			<<" clipTop="<<originalViewport.clip.Min.y<<'\n';
		// 横幅重排后旧 800 DIP 视口可能无法把字标完全滚走；收窄视口建立真实离屏前置条件。
		viewport=300; frame(outside); frame(outside); const auto clipped=frame(outside);
		checks.Expect(clipped.scroll>0 && clipped.scroll<=clipped.maximum
			&& motion.brandOrigin.y+Design::HomeBrand::Height(motion.brandWidth)+Design::Pixels(14)<clipped.clip.Min.y,
			"ancestor scroll actually moves the full brand envelope above the smaller viewport");
		std::cout<<"[HomeMotionCull] scale="<<scale<<" viewport="<<viewport*scale
			<<" scroll="<<clipped.scroll<<" max="<<clipped.maximum
			<<" brandBottom="<<motion.brandOrigin.y+Design::HomeBrand::Height(motion.brandWidth)+Design::Pixels(14)
			<<" clipTop="<<clipped.clip.Min.y<<'\n';
		const auto offscreenRebuilds=motion.cache.rebuilds;
		const auto hidden=idle(5);
		checks.Expect(!motion.brandVisible && motion.cache.rebuilds==offscreenRebuilds,
			"real ancestor scrolling culls wordmark submission and pauses logo geometry updates");
		// 滚动只改变可见性，不产生新的显示事件。
		scroll=clipped.scroll+motion.heroOrigin.y+motion.heroSize.y-clipped.clip.Min.y-100*scale;
		frame(outside); frame(outside); const auto logoClippedBuilds=motion.cache.rebuilds;
		const auto footerOnly=frame(outside);
		checks.Expect(!motion.brandVisible && motion.heroVisible && !motion.EntryActive()
			&& motion.cache.rebuilds==logoClippedBuilds,"visible hero footer leaves completed entrance and culled ink stable");
		checks.Expect(footerOnly.text.size()>0,"partially visible hero retains real foreground submission");
		scroll=10000; frame(outside); frame(outside);
		checks.Expect(!motion.heroVisible && !motion.brandVisible && !motion.EntryActive(),
			"fully offscreen hero never pretends to enter the page again");
		viewport=800; scroll=0; frame(outside); frame(outside);
		checks.Expect(motion.brandVisible && motion.entries==entries+1 && hidden.vertices<resting.vertices,
			"scrolling back restores cached brand without a new home entry");
		enabled=false; frame(edge);
		checks.Expect(motion.x==0 && motion.y==0 && !motion.EntryActive(),"animation off snaps pose and entrance in the same production frame");
		enabled=true; idle();
		checks.Expect(motion.cache.allocations==allocations,"all warmed parallax, reflection and culling paths reuse allocated vertex storage");
		viewport=220; ++serial; delta=0; frame(outside);
		checks.Expect(motion.entry==Design::HomeMotionState::Entry::Skipped,"true Show with entire measured hero outside viewport skips all entry");
		viewport=800; frame(outside);
		checks.Expect(!motion.EntryActive(),"enlarging a skipped Show never starts a late entrance");
		++serial; frame(outside); checks.Expect(motion.EntryActive(),"next true Show may play when the measured hero fits");
		viewport=220; frame(outside); viewport=800; frame(outside);
		checks.Expect(!motion.EntryActive(),"shrinking active entry cancels permanently for the current Show");
		scroll=400; frame(outside); frame(outside);
		resetDestination={Design::PageId::Appearance,Design::Section::AppearanceTheme};
		resetNavigation.overlayOpen=resetNavigation.flyoutOpen=true; resetNavigation.contentReveal.Reset(.2F);
		resetNavigation.childFocusId=123; resetNavigation.childWindowItemId=456; resetNavigation.inlineChildFocused=true;
		++hideSerial; scroll=0; ++serial;
		const auto resetFrame=frame(outside);
		checks.Expect(resetDestination.page==Design::PageId::Home && !resetNavigation.overlayOpen && !resetNavigation.flyoutOpen
			&& resetNavigation.contentReveal.value==1 && !resetNavigation.childFocusId && !resetNavigation.childWindowItemId
			&& !resetNavigation.inlineChildFocused && resetFrame.scroll==0 && motion.EntryActive(),
			"production Hide reset and pre-Begin scroll helper return Home to top on first reopened layout");
		const auto resetEntries=motion.entries; frame(outside);
		checks.Expect(motion.entries==resetEntries && consumedHideSerial==hideSerial,"consumed Hide reset and repeated Show do not restart entry");
		const auto star=motion.buttonBounds[0]; const ImVec2 button((star.x+star.z)*.5F,(star.y+star.w)*.5F);
		frame(button,ImGuiMouseSource_Mouse,true); frame(button,ImGuiMouseSource_Mouse,false);
		checks.Expect(!motion.EntryActive(),"actual mouse press cancels entrance and its release cannot activate the newly revealed Star");
		++serial; frame(outside); io.AddKeyEvent(ImGuiKey_Space,true); frame(outside);
		io.AddKeyEvent(ImGuiKey_Space,false); frame(outside);
		checks.Expect(!motion.EntryActive(),"actual key event cancels entrance without a synthetic navigation/activation");
		for (ImGuiKey key : {ImGuiKey_Tab,ImGuiKey_DownArrow,ImGuiKey_Space})
		{
			io.AddKeyEvent(key,true); frame(outside); // 隐藏前已按住，下一 Show 帧没有新的 pressed 边沿。
			checks.Expect(ImGui::IsKeyDown(key) && ImGui::IsKeyPressed(key,false),"held-key fixture begins with a real key edge");
			++serial; frame(outside);
			checks.Expect(ImGui::IsKeyDown(key) && !ImGui::IsKeyPressed(key,false) && !motion.EntryActive(),
				"key already held before Show cancels entrance before repeated navigation can pass through");
			io.AddKeyEvent(key,false); frame(outside);
			checks.Expect(!motion.EntryActive(),"releasing a held cancellation key cannot replay or activate revealed controls");
		}
		// 首次机会在布局验证前消耗；用真实页面的小视口验证第二次符合尺寸也不会补播。
		motion={}; ++hideSerial; serial=1; entryMode=1; enabled=true; viewport=220; scroll=0; delta=0;
		frame(outside);
		checks.Expect(motion.entry==Design::HomeMotionState::Entry::Skipped,
			"first-only entry skips the first real opening when its viewport is too small");
		viewport=800; ++serial; frame(outside);
		checks.Expect(motion.entry==Design::HomeMotionState::Entry::Skipped && motion.enabled && motion.pointerAllowed,
			"second opening cannot replay a skipped first entry and keeps other home motion enabled");
		entryMode=2; ++serial; frame(outside);
		checks.Expect(motion.EntryActive(),"always mode may play a later eligible opening");
		entryMode=0; ++serial; frame(outside);
		checks.Expect(!motion.EntryActive() && motion.enabled,"off mode skips only the entry rather than all home animation");
		motion={}; ++hideSerial; serial=1; entryMode=1; enabled=false; frame(outside);
		enabled=true; frame(outside); ++serial; frame(outside);
		checks.Expect(!motion.EntryActive(),"first opening with global animation disabled cannot defer entry to the second opening");
		motion={}; ++hideSerial; serial=1; frame(outside);
		checks.Expect(motion.EntryActive(),"first-only mode plays an eligible first opening");
		++serial; frame(outside);
		checks.Expect(!motion.EntryActive(),"first-only mode does not play the second opening after an eligible first opening");
		entryMode=2;
		const auto previousFlags=io.ConfigFlags; io.ConfigFlags|=ImGuiConfigFlags_NavEnableKeyboard;
		for (bool withPopup : {false,true})
		{
			enabled=false; const auto before=frame(outside);
			const ImVec2 blank(before.clip.Min.x+1,before.clip.Min.y+1);
			frame(blank,ImGuiMouseSource_Mouse,true); frame(blank,ImGuiMouseSource_Mouse,false);
			popup=withPopup; frame(outside); frame(outside);
			if (withPopup) checks.Expect(!GImGui->OpenPopupStack.empty() && GImGui->NavWindow
				&& (GImGui->NavWindow->Flags & ImGuiWindowFlags_Popup),"keyboard reopen fixture starts with a real focused popup");
			++hideSerial; ++serial; popup=false;
			const auto reopened=frame(outside); const auto* root=reopened.window->RootWindow;
			checks.Expect(!root->Appearing && GImGui->NavWindow && GImGui->NavWindow->RootWindow==root
				&& !(GImGui->NavWindow->Flags & ImGuiWindowFlags_Popup) && GImGui->OpenPopupStack.empty(),
				"fast Hide/Show rebinds the existing setting root rather than losing keyboard focus or keeping a closed popup");
			io.AddKeyEvent(ImGuiKey_Tab,true); frame(outside); io.AddKeyEvent(ImGuiKey_Tab,false); frame(outside);
			checks.Expect(GImGui->NavWindow==root && GImGui->NavId==reopened.window->ChildId,
				"first Tab after fast reopen focuses the actual Home content host without a mouse or Ctrl+Tab");
			// 沿用原生非扁平 child 的 Enter 进入规则，再以真实 Tab 到达页面控件。
			io.AddKeyEvent(ImGuiKey_Enter,true); frame(outside); io.AddKeyEvent(ImGuiKey_Enter,false); frame(outside);
			const auto starId=reopened.window->GetID("##home-star"); bool reached=GImGui->NavId==starId && GImGui->NavWindow==reopened.window;
			for (int step=0;step<16 && !reached;++step)
			{
				io.AddKeyEvent(ImGuiKey_Tab,true); frame(outside);
				io.AddKeyEvent(ImGuiKey_Tab,false); frame(outside);
				reached=GImGui->NavId==starId && GImGui->NavWindow==reopened.window;
			}
			checks.Expect(reached,"real Tab after stable fast reopen reaches the actual Home Star control without mouse or Ctrl+Tab recovery");
		}
		io.ConfigFlags=previousFlags;
		Design::ApplyPalette(false); io.AddMouseSourceEvent(ImGuiMouseSource_Mouse);
		std::cout<<"[HomeMotion] scale="<<scale<<" entries="<<motion.entries<<" cacheBuilds="<<motion.cache.rebuilds<<" allocations="<<motion.cache.allocations<<'\n';
	}

	void CheckEdidCard(Checks& checks, ImFont* regular, ImFont* strong, float scale)
	{
		Design::BindTextFonts(regular, strong);
		auto& io = ImGui::GetIO();
		const std::string single = "Topology: Single | Monitor count: 1\n\nMonitor 1 (Primary): Screen | Windows DISPLAY1 | 2880x1920 px | DPI 144x144 | Physical 28.000000x18.000000 cm | EDID Valid, raw 28x18 cm";
		std::string multiple = "Topology: Extended | Monitor count: 8";
		for (int index = 1; index <= 8; ++index)
			multiple += "\n\nMonitor " + std::to_string(index) + ": Extremely long monitor friendly name with repeated model identifiers ABCDEFGHIJKLMNOPQRSTUVWXYZ | Windows DISPLAY" + std::to_string(index)
				+ " | 3840x2160 px | DPI 144x144 | Physical unavailable (EDID Read failed) | EDID Read failed, raw 0x0 cm";
		int frames = 0, outlineBoundarySamples = 0;
		for (bool dark : { false, true })
		{
			Design::ApplyPalette(dark);
			std::array<float, 5> heights{};
			for (int sample = 0; sample < 5; ++sample)
			{
				const char* text = sample == 0 ? "显示快照不可用" : sample == 1 || sample == 4 ? single.c_str() : multiple.c_str();
				const float width = (sample == 3 ? 230.0F : 620.0F) * scale;
				float pageScroll = 0;
				for (int pass = 0; pass < 4; ++pass)
				{
					io.DisplaySize = ImVec2(1440 * scale, 1000 * scale);
					io.AddMousePosEvent(-100, -100); io.AddMouseButtonEvent(0, false);
					ImGui::NewFrame();
					ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize({ width + 80 * scale, 400 * scale });
					ImGui::Begin("##edid-card-cpu", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
					ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 0, 0 });
					ImGui::SetNextWindowScroll({ 0, pass == 3 ? pageScroll : 0 });
					ImGui::BeginChild("##edid-page", { width, 300 * scale });
					auto* page = ImGui::GetCurrentWindow();
					ImGui::BeginChild("##edid-page-content", { ImGui::GetContentRegionAvail().x, 0 }, ImGuiChildFlags_AutoResizeY);
					auto* body = ImGui::GetCurrentWindow();
					Design::RenderEdidCard(text);
					ImGuiWindow* card = body->DC.ChildWindows.empty() ? nullptr : body->DC.ChildWindows.back();
					checks.Expect(card && card->Size.y > 0 && Near(card->Scroll.y, 0) && Near(card->ScrollMax.y, 0)
						&& !card->ScrollbarY && !card->ScrollbarX,
						"actual EDID card has complete height with no internal scrollbar on its first frame and every width/text change");
					if (card)
					{
						heights[sample] = card->Size.y;
						checks.Expect(card->DC.CursorMaxPos.y <= card->Pos.y + card->Size.y - card->WindowPadding.y + 1,
							"real EDID text layout including the final line stays inside the full measured card");
						const auto white = io.Fonts->TexUvWhitePixel;
						int glyphs = 0; float glyphBottom = -FLT_MAX;
						for (const auto& vertex : card->DrawList->VtxBuffer)
						{
							// 卡片边框也会使用 atlas 中的线纹理，只取实际正文颜色的字形。
							if (vertex.col != Design::TextPrimary || (vertex.uv.x == white.x && vertex.uv.y == white.y))
							{
								if (vertex.pos.y < card->Pos.y || vertex.pos.y > card->Pos.y + card->Size.y + 1) ++outlineBoundarySamples;
								continue;
							}
							++glyphs; glyphBottom = (std::max)(glyphBottom, vertex.pos.y);
							checks.Expect(vertex.pos.x >= card->Pos.x && vertex.pos.x <= card->Pos.x + card->Size.x + 1
								&& vertex.pos.y >= card->Pos.y && vertex.pos.y <= card->Pos.y + card->Size.y + 1,
								"actual EDID glyph vertices remain bounded by their themed card");
						}
						if (pass == 3) checks.Expect(glyphs > 0 && glyphBottom > card->Pos.y + card->Size.y - card->WindowPadding.y - 24 * scale,
							"scrolling the outer page exposes the final actual EDID glyphs without scrolling the card");
					}
					ImGui::EndChild();
					if (pass == 2) pageScroll = page->ScrollMax.y;
					if (pass >= 2) checks.Expect(Near(body->ScrollMax.y, 0) && Near(body->Scroll.y, 0)
						&& ((sample == 2 || sample == 3) ? page->ScrollMax.y > 0 : Near(page->ScrollMax.y, 0)),
						"long EDID content scrolls at the outer page while the auto-height page body remains fully expanded");
					ImGui::EndChild(); ImGui::PopStyleVar(); ImGui::End(); ImGui::Render(); ++frames;
					checks.Expect(ImGui::GetDrawData()->Valid && ImGui::GetDrawData()->TotalVtxCount > 0, "EDID regression submits real DrawData");
				}
			}
			checks.Expect(heights[1] > heights[0] && heights[2] > heights[1] && heights[3] > heights[2]
				&& Near(heights[4], heights[1], 1), "actual card grows for multiple monitors and narrow wrapping and shrinks immediately with shorter text");
		}
		std::cout << "[EdidCardDrawData] scale=" << scale << " frames=" << frames << " outlineBoundarySamples=" << outlineBoundarySamples << '\n';
		Design::ApplyPalette(false);
	}

	void CheckNavigationScrolling(Checks& checks, ImFont* regular, ImFont* icons, float scale)
	{
		Design::ApplyPalette(false);
		ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_Body, regular, Design::BodyText.size);
		ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_Caption, regular, Design::CaptionText.size);
		ImFluent::SetIconFont(icons);
		for (bool dark : { false, true })
		for (const ImVec2 size : { ImVec2(720, 520), ImVec2(960, 700), ImVec2(1440, 900) })
			for (bool expanded : { false, true })
			{
				Design::ApplyPalette(dark);
				Design::NavigationState state; state.Resize(size.x);
				if (state.Expanded() != expanded) state.Toggle();
				const auto shell = Design::ResolveShellGeometry(size.x, size.y, state);
				const auto regions = Design::ResolveNavigationPaneGeometry(shell.pane.Width(), shell.pane.Height(), 36);
				std::array<ImVec2, 2> fixedOrigins{};
				float maximumScroll = 0;
				for (int pass = 0; pass < 3; ++pass)
				{
					ImGui::GetIO().AddMousePosEvent(-100, -100);
					ImGui::GetIO().AddMouseButtonEvent(0, false);
					ImGui::NewFrame();
					ImGui::SetNextWindowPos(ImVec2(0, 0));
					ImGui::SetNextWindowSize(ImVec2(size.x * scale, size.y * scale));
					ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
					ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, Design::RowGap * scale));
					ImGui::Begin("##navigation-region-tests", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
					ImGui::PushID(static_cast<int>(size.x) + (expanded ? 1 : 0));
					ImFluent::PushFont(ImFluentTextStyle_Body);
					auto begin = [&](const char* id, const LayoutRect& region, bool fixed) {
						ImGui::SetCursorPos(ImVec2((shell.pane.left + region.left) * scale, (shell.pane.top + region.top) * scale));
						ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4 * scale, 0));
						ImGui::BeginChild(id, ImVec2(region.Width() * scale, region.Height() * scale), ImGuiChildFlags_AlwaysUseWindowPadding,
							ImGuiWindowFlags_NoScrollbar | (fixed ? ImGuiWindowFlags_NoScrollWithMouse : 0));
					};
					auto position = [&](const LayoutRect& row, float offset) {
						ImGui::SetCursorPos(ImVec2(row.left * scale, (row.top - offset) * scale));
					};
					auto end = [] { ImGui::EndChild(); ImGui::PopStyleVar(); };
					begin("top", regions.top, true);
					const auto topOrigin = ImGui::GetWindowPos();
					for (int i = 0; i < 2; ++i) {
						position(regions.topItems[i], 0); ImGui::PushID(i);
						ImFluent::NavItemEx("item", i == 0 ? "Home" : "Language", i == 0, nullptr, !expanded); ImGui::PopID();
					}
					checks.Expect(Near(ImGui::GetScrollY(), 0) && (pass == 0 || Near(ImGui::GetScrollMaxY(), 0)), "actual fixed top child has no scroll range"); end();
					ImGui::SetNextWindowScroll(ImVec2(0, pass == 2 ? maximumScroll : 0));
					begin("middle", regions.middle, false);
					int lastVertices = 0;
					for (int i = 0; i < static_cast<int>(Design::NavigationMiddleItemCount); ++i) {
						ImGui::PushID(i); const int first = ImGui::GetWindowDrawList()->VtxBuffer.Size;
						const bool last = i + 1 == static_cast<int>(Design::NavigationMiddleItemCount);
						ImFluent::NavItemEx("item", "Middle page", last, nullptr, !expanded);
						if (last) lastVertices = ImGui::GetWindowDrawList()->VtxBuffer.Size - first;
						ImGui::PopID();
					}
					if (pass == 1) maximumScroll = ImGui::GetScrollMaxY();
					if (pass == 2) checks.Expect(lastVertices > 0 && Near(ImGui::GetScrollY(), maximumScroll, 1.0F)
						&& (size.y != 520 || maximumScroll > 0), "actual middle child scroll reaches the final root entry at minimum size"); end();
					begin("footer", regions.footer, true);
					const auto footerOrigin = ImGui::GetWindowPos();
					for (int i = 0; i < 4; ++i) {
						position(regions.footerItems[i], regions.footer.top); ImGui::PushID(i);
						if (i == 1) {
							auto* list = ImGui::GetWindowDrawList(); const int first = list->VtxBuffer.Size;
							checks.Expect(!Design::AccentNavigationItem("##sponsor", "Sponsor", false, "\uf537", !expanded), "idle sponsor has no action");
							checks.Expect(VertexBounds(list, first, ImFluent::GetColorU32(ImFluentCol_AccentFillDefault), true).Width() > 0,
								"real sponsor wrapper keeps accent fill in compact and expanded modes");
						} else if (i == 3) {
							auto* list = ImGui::GetWindowDrawList(); const int first = list->VtxBuffer.Size;
							const auto red = Design::GetPalette().criticalText;
							ImFluent::PushStyleColor(ImFluentCol_TextPrimary, red);
							ImFluent::NavItemEx("item", "Close", false, "\uf369", !expanded); ImFluent::PopStyleColor();
							checks.Expect(VertexBounds(list, first, red, true).Width() > 0,
								"real close text/icon uses the light/dark critical foreground without changing its background");
						} else ImFluent::NavItemEx("item", "Fixed action", false, nullptr, !expanded);
						ImGui::PopID();
					}
					checks.Expect(Near(ImGui::GetScrollY(), 0) && (pass == 0 || Near(ImGui::GetScrollMaxY(), 0)), "actual fixed footer child has no scroll range"); end();
					if (pass == 0) fixedOrigins = { topOrigin, footerOrigin };
					else checks.Expect(Near(topOrigin.x, fixedOrigins[0].x) && Near(topOrigin.y, fixedOrigins[0].y)
						&& Near(footerOrigin.x, fixedOrigins[1].x) && Near(footerOrigin.y, fixedOrigins[1].y),
						"real fixed child origins do not move when middle content scrolls");
					checks.Expect(Near(ImGui::GetScrollY(), 0) && (pass == 0 || Near(ImGui::GetScrollMaxY(), 0)), "actual region host does not create an outer scroll range");
					ImFluent::PopFont(); ImGui::PopID(); ImGui::End(); ImGui::PopStyleVar(2); ImGui::Render();
				}
			}
	}

	void CheckAppearanceIconSet(Checks& checks, ImFont* icons)
	{
		// 外观页行图标与“恢复默认”按钮：主题、透明度、动画速率与缩放分区使用的全部码位。
		constexpr std::array<ImWchar, 10> codes{ 0xf2f5, 0xf592, 0xf2f7, 0xf462,
			0xf605, 0xed9b, 0xf13d, 0xf8a1, 0xe05c, 0xf58f };
		ImGui::PushFont(icons, Design::NavigationGlyphSize);
		for (const ImWchar code : codes)
		{
			const auto* found = ImGui::GetFontBaked()->FindGlyphNoFallback(code);
			checks.Expect(found && found->Visible, "all appearance page glyphs exist in the bundled icon font");
		}
		ImGui::PopFont();
	}

	void CheckSidebarIconSet(Checks& checks, ImFont* icons, float scale)
	{
		constexpr std::array<ImWchar, 16> codes{ 0xf480, 0xf833, 0xe1bb, 0xf6dc,
			0xf133, 0xf56b, 0xf4b8, 0xe9e0, 0xed9b, 0xf4cb, 0xf4a3, 0xf5a8, 0xf537, 0xf13d, 0xf369, 0xe6e3 };
		ImFluent::SetIconFont(icons);
		for (std::size_t index = 0; index < codes.size(); ++index)
		{
			ImGui::PushFont(icons, Design::NavigationGlyphSize);
			const auto* found = ImGui::GetFontBaked()->FindGlyphNoFallback(codes[index]);
			const auto glyph = found ? *found : ImFontGlyph{};
			// 字体 glyf 头的包围盒左下多出留白，居中以字图集中的实际墨迹为准。
			ImVec2 inkMin(glyph.X0, glyph.Y0), inkMax(glyph.X1, glyph.Y1);
			if (found) ImFluent::GetGlyphInkBounds(icons, ImGui::GetFontSize(), codes[index], &inkMin, &inkMax);
			ImGui::PopFont();
			checks.Expect(found && glyph.Visible, "all sidebar semantic glyphs exist in the bundled icon font");
			if (!found) continue;
			char text[5]{}; ImTextCharToUtf8(text, codes[index]);
			auto* draw = ImGui::GetWindowDrawList();
			const int first = draw->VtxBuffer.Size;
			const ImVec2 min(420 * scale, (20 + 36 * static_cast<float>(index)) * scale);
			const ImVec2 max(min.x + 24 * scale, min.y + 36 * scale);
			ImFluent::DrawIcon(text, min, max, Design::NavigationGlyphSize, Design::TextPrimary);
			const auto bounds = GlyphDrawBounds(draw, first, glyph);
			checks.Expect(bounds.Width() > 0 && bounds.Height() > 0
				&& Near(bounds.left + (inkMin.x + inkMax.x) * 0.5F - glyph.X0, (min.x + max.x) * 0.5F, 1.0F)
				&& Near(bounds.top + (inkMin.y + inkMax.y) * 0.5F - glyph.Y0, (min.y + max.y) * 0.5F, 1.0F),
				"actual semantic sidebar icon ink draws centered inside the unchanged glyph slot");
		}
	}

	void CheckNativeControls(Checks& checks, ImFont* regular, ImFont* icons, float scale)
	{
		Design::ApplyPalette();
		ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_Body, regular, Design::BodyText.size);
		ImFluent::SetIconFont(icons);
		ImFluent::PushFont(ImFluentTextStyle_Body);
		ImGui::SetCursorScreenPos(ImVec2(32.0F * scale, 32.0F * scale));
		const bool button = Design::Button("创建快捷方式 Agpqy", ImVec2(240.0F * scale, 32.0F * scale));
		const auto buttonSize = ImGui::GetItemRectSize();
		bool enabled = true;
		ImGui::SetCursorScreenPos(ImVec2(32.0F * scale, 80.0F * scale));
		const bool toggle = Design::ToggleSwitch("##state", &enabled, "开启", "关闭");
		const auto toggleSize = ImGui::GetItemRectSize();
		float zoom = 1.25F;
		ImGui::SetCursorScreenPos(ImVec2(32.0F * scale, 120.0F * scale));
		ImGui::SetNextItemWidth(240.0F * scale);
		const bool slider = Design::Slider("##zoom", &zoom, 1.0F, 2.0F, "%.2f");
		int selected = 0;
		const char* items[]{ "默认设置 Agpqy", "繁體中文選項" };
		ImGui::SetCursorScreenPos(ImVec2(32.0F * scale, 168.0F * scale));
		ImGui::SetNextItemWidth(240.0F * scale);
		const bool combo = Design::ComboBox("##choice", &selected, items, 2);
		checks.Expect(!button && !toggle && !slider && !combo && enabled
			&& Near(zoom, 1.25F) && selected == 0,
			"measuring and drawing idle controls causes no edits");
		checks.Expect(Near(buttonSize.y, 32.0F * scale) && toggleSize.y <= buttonSize.y
			&& toggleSize.x > 40.0F * scale,
			"native button and toggle use scaled control geometry");

		ImGui::CalcTextSize("主页");
		ImGui::PushFont(icons, Design::NavigationGlyphSize);
		const auto* glyph = ImGui::GetFontBaked()->FindGlyphNoFallback(0xf480);
		const ImFontGlyph iconShape = glyph ? *glyph : ImFontGlyph{};
		ImGui::PopFont();
		checks.Expect(glyph && glyph->Visible, "navigation uses the bundled Fluent icon face");
		if (glyph)
		{
			// 截取真实图标顶点比较展开/收起中心，不用布局常量相等冒充绘制验证。
			auto* list = ImGui::GetWindowDrawList();
			ImGui::SetCursorScreenPos(ImVec2(4.0F * scale, 230.0F * scale));
			const int openFirst = list->VtxBuffer.Size;
			ImFluent::NavItemEx("nav.open", "主页", true, "\uf480", false);
			const auto open = GlyphDrawBounds(list, openFirst, iconShape);
			ImGui::SetCursorScreenPos(ImVec2(4.0F * scale, 280.0F * scale));
			const int compactFirst = list->VtxBuffer.Size;
			ImFluent::NavItemEx("nav.compact", "主页", true, "\uf480", true);
			const auto compact = GlyphDrawBounds(list, compactFirst, iconShape);
			checks.Expect(open.Width() > 0.0F && compact.Width() > 0.0F
				&& Near(open.left + open.Width() * 0.5F,
					compact.left + compact.Width() * 0.5F, 0.1F)
				&& Near(compact.top - open.top, 50.0F * scale, 1.0F),
				"drawn navigation glyph keeps its axis when labels collapse");
		}
		ImFluent::PopFont();
	}
}

namespace
{
	void CheckLocaleTextAndSelector(Checks& checks, ImFont* regular, ImFont* strong, ImFont* icons, float scale, int localeIndex)
	{
		Design::BindTextFonts(regular, strong); ImFluent::SetIconFont(icons);
		std::vector<std::string> labels;
		for (const int index : Inkeys::Localization::DisplayOrder) labels.emplace_back(Inkeys::Localization::NativeLabel(Inkeys::Localization::Locales[index]));
		auto& io = ImGui::GetIO(); const auto previousSize = io.DisplaySize;
		for (float width : { 360.0F, 620.0F })
		{
			io.DisplaySize = { (width + 32) * scale, 900 * scale };
			ImGui::NewFrame(); ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(io.DisplaySize);
			ImGui::Begin("##all-locale-text", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
			ImFluent::PushFont(ImFluentTextStyle_Body);
			for (const auto& label : labels)
				checks.Expect(Design::ControlTextWidth(label.c_str()) / scale + 48.0F <= 320.5F,
					"native name, locale code and Beta fit the language selector including its arrow reserve");
			// 新语导航回归；旧语既有文案不在本次扩展中重译。
			bool addedLocale = false;
			for (std::size_t index = 11; index < Inkeys::Localization::Locales.size(); ++index)
				addedLocale |= I18n::isIdentifying(Inkeys::Localization::Locales[index].code);
			// 扣除child左右留白、图标/间距及尾部内边距，保持生产字号。
			if (addedLocale) for (const auto* key : { I18nKey.SettingsUI.Home.N, I18nKey.SettingsUI.Language.N,
				I18nKey.SettingsUI.Regular.N, I18nKey.SettingsUI.Draw.N, I18nKey.SettingsUI.Storage.N, I18nKey.SettingsUI.Performance.N,
				I18nKey.SettingsUI.PlugIn.N, I18nKey.SettingsUI.Component.N, I18nKey.SettingsUI.Design.Experimental,
				I18nKey.SettingsUI.Version.N })
			{
				const float reserve = key == I18nKey.SettingsUI.Regular.N ? Design::NavigationRowHeight : 0.0F;
				const float available = Design::Pixels(Design::OpenPaneWidth - 8.0F - 44.0F - 8.0F - reserve);
				const auto text = IA(key);
				const bool fits = ImGui::CalcTextSize(text.c_str()).x <= available + 0.5F;
				checks.Expect(fits, "localized expanded navigation labels fit their actual text clips");
				if (!fits) std::cerr << "[LocaleNavigation] " << key << " text=" << text << " available=" << available << '\n';
			}
			int selected = Inkeys::Localization::DisplayIndexForLocale(9);
			Design::ComboRow("##language-ui", IA(I18nKey.SettingsUI.Language.UI.Select).c_str(),
				IA(I18nKey.SettingsUI.Language.UI.SelectE).c_str(), "\uf45a", selected, labels);
			checks.Expect(Inkeys::Localization::LocaleIndexForDisplay(selected) == 9, "sorted twenty-language combo renders without changing saved preference");
			// 检查真实卡片顶点，防止语言或宽度改变后中心偏移，或署名被卡片裁掉。
			auto* host = ImGui::GetCurrentWindow();
			Design::RenderLanguagePoster(localeIndex);
			ImGuiWindow* card = nullptr;
			for (auto* child : host->DC.ChildWindows)
				if (child->ChildId == host->GetID("##language-poster")) card = child;
			checks.Expect(card && card->ParentWindow == host, "language page contains its font poster");
			if (card)
			{
				const auto title = VertexBounds(card->DrawList, 0, Design::GetPalette().accent, true);
				// 署名四行统一用正文主色，整体须在问候语下方并完整留在卡片内。
				const auto notice = VertexBounds(card->DrawList, 0, Design::TextPrimary, true);
				checks.Expect(title.Width() > 0 && Near((title.left + title.right) * .5F, card->Rect().GetCenter().x, 2 * scale)
					&& title.bottom < notice.top && notice.Height() > 0 && notice.bottom <= card->ClipRect.Max.y + 1
					&& notice.left >= card->ClipRect.Min.x - 1 && notice.right <= card->ClipRect.Max.x + 1,
					"centered greeting and visible font credits fit the language poster");
			}
			for (ImFont* font : { regular, strong })
			{
				ImGui::PushFont(font, Design::BodyText.size);
				auto* baked = ImGui::GetFontBaked();
				auto checkText = [&](const std::string& text, const char* key)
					{
						const char* cursor = text.c_str(); const char* end = cursor + text.size();
						while (cursor < end)
						{
							unsigned int point = 0; const int length = ImTextCharFromUtf8(&point, cursor, end);
							if (length <= 0) break;
							cursor += length;
							if (point < 32 || point == 0xfe0f) continue;
							const auto* glyph = baked->FindGlyphNoFallback(static_cast<ImWchar>(point));
							if (!glyph) std::cerr << "[LocaleGlyph] " << key << " U+" << std::hex << point << std::dec << '\n';
							checks.Expect(glyph != nullptr, "real regular and bold ImGui faces have every localized and mixed-selector glyph");
						}
					};
				for (const auto& [key, text] : I18n::i18n) checkText(text, key.c_str());
				for (const auto& label : labels) checkText(label, "language selector");
				for (const int index : Inkeys::Localization::DisplayOrder)
					checkText(Design::LanguageGreeting(index), "language poster");
				ImGui::PopFont();
			}
			ImFluent::PopFont(); ImGui::End(); ImGui::Render(); CheckDrawData(checks);
		}
		if (scale == 1.0F && I18n::isIdentifying(L"en-US"))
		{
			// 用真实按键选择排序后的菜单项，不能只用索引往返代替控件提交。
			const auto previousFlags = io.ConfigFlags;
			const bool previousTrickle = io.ConfigInputTrickleEventQueue;
			io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
			io.ConfigInputTrickleEventQueue = false;
			io.DisplaySize = { 640, 900 };
			int selected = Inkeys::Localization::DisplayIndexForLocale(9), saved = 9, requested = -1, changes = 0;
			ImGuiWindow* host = nullptr; ImGuiID comboId = 0, popupId = 0;
			auto draw = [&] {
				io.AddMousePosEvent(-100, -100); io.AddMouseButtonEvent(0, false);
				ImGui::NewFrame(); ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(io.DisplaySize);
				ImGui::Begin("##sorted-locale-selection", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
				host = ImGui::GetCurrentWindow(); ImFluent::PushFont(ImFluentTextStyle_Body);
				ImGui::PushID("##language-choice"); comboId = ImGui::GetID("##select"); ImGui::PopID();
				popupId = ImHashStr("##fl_cb_popup", 0, comboId);
				if (Design::ComboRow("##language-choice", IA(I18nKey.SettingsUI.Language.UI.Select).c_str(),
					IA(I18nKey.SettingsUI.Language.UI.SelectE).c_str(), "\uf45a", selected, labels))
				{
					requested = Inkeys::Localization::LocaleIndexForDisplay(selected);
					saved = requested; ++changes;
				}
				ImFluent::PopFont(); ImGui::End(); ImGui::Render(); CheckDrawData(checks);
				return ImGui::IsPopupOpen(popupId, ImGuiPopupFlags_AnyPopupLevel);
			};
			auto key = [&](ImGuiKey value) {
				io.AddKeyEvent(value, true); draw(); io.AddKeyEvent(value, false); draw(); draw(); return draw();
			};
			draw(); draw(); draw();
			const struct { int row; int index; const wchar_t* code; } targets[]{
				{ 0, 7, L"de-DE" }, { 1, 19, L"en-GB" }, { 2, 0, L"en-US" }, { 19, 2, L"zh-TW" } };
			for (const auto& target : targets)
			{
				const int before = changes, oldSaved = saved;
				ImGui::FocusWindow(host);
				ImGui::SetNavID(comboId, ImGuiNavLayer_Main, host->NavRootFocusScopeId, ImRect({ 0, 0 }, { 100, 32 }));
				GImGui->NavCursorVisible = true;
				checks.Expect(key(ImGuiKey_F4), "real F4 opens the sorted language ComboRow");
				key(target.row == 19 ? ImGuiKey_End : ImGuiKey_Home);
				if (target.row != 19) for (int row = 0; row < target.row; ++row) key(ImGuiKey_DownArrow);
				checks.Expect(saved == oldSaved && changes == before, "popup navigation never saves an uncommitted language");
				const bool open = key(ImGuiKey_Enter);
				checks.Expect(!open && selected == target.row && changes == before + 1,
					"real Enter commits the chosen sorted row exactly once");
				checks.Expect(requested == target.index && saved == target.index
					&& std::wstring_view(Inkeys::Localization::LocaleForIndex(requested).code) == target.code,
					"sorted row requests and saves the expected stable language identity");
			}
			if (!GImGui->OpenPopupStack.empty()) ImGui::ClosePopupToLevel(0, true);
			io.ConfigFlags = previousFlags; io.ConfigInputTrickleEventQueue = previousTrickle;
		}
		io.DisplaySize = previousSize;
	}
}

namespace
{
	void CheckLocalizedComponentAndPluginRows(Checks& checks, ImFont* regular, ImFont* strong, ImFont* icons, float scale)
	{
		Design::BindTextFonts(regular,strong);ImFluent::SetIconFont(icons);
		Design::ConfigureRowAnimations(0,false,1);
		const auto& c=I18nKey.SettingsUI.Component;
		const auto& d=I18nKey.SettingsUI.PlugIn.DesktopDrawpadBlocker;
		const struct {const char* title;const char* description=nullptr;const char* note=nullptr;} rows[]{
			{c.ExplorerTitle},{c.TaskManagerTitle},{c.ControlPanelTitle},{c.ShowDesktopTitle},{c.LockScreenTitle},
			{c.EscapeTitle},{c.AltF4Title},
			{c.NamePickerTitle,c.NamePickerRequirement},{c.ClassIslandSettingsTitle},{c.ClassIslandProfileTitle},
			{c.ClassIslandSwapTitle,c.ClassIslandSwapNote},
			{d.EnableTitle,d.EnableDescription},{d.AdministratorTitle,d.AdministratorDescription},
			{d.Seewo3Title},{d.Seewo5Title},{d.Seewo5CTitle},{d.PincoSidebarTitle},
			{d.PincoDrawingTitle,d.IncludesPptNote},{d.SeewoPptTitle},{d.IwbAssistantTitle},
			{d.YiouTitle,d.IncludesPptNote},{d.AiClassTitle},{d.ClassInXTitle},{d.IntelligentClassTitle,d.IncludesPptNote},
			{d.ChangYan4Title,d.RestoresWhiteboardNote,d.AdministratorNote},
			{d.ChangYan5Title,d.RestoresWhiteboardNote,d.AdministratorNote},
			{d.Iclass30SidebarTitle,d.AdministratorNote},{d.Iclass30DrawingTitle,d.WindowTrackingNote,d.AdministratorNote},
			{d.SeewoDesktopSidebarTitle,d.SeewoDesktopVersionsNote,d.AdministratorNote},
			{d.SeewoDesktopDrawingTitle,d.SeewoDesktopVersionsNote,d.AdministratorNote}
		};
		auto& io=ImGui::GetIO();const auto previousSize=io.DisplaySize;
		for(float width:{360.0F,620.0F})
		{
			auto drawRow=[&](const char* key,const std::function<void()>& render)
			{
				io.DisplaySize={(width+32)*scale,2400*scale};
				io.AddMousePosEvent(-100,-100);io.AddMouseButtonEvent(0,false);
				ImGui::NewFrame();ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize(io.DisplaySize);
				ImGui::SetNextWindowScroll({0,0});
				ImGui::Begin("##localized-component-plugin-row",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings);
				ImFluent::PushFont(ImFluentTextStyle_Body);
				const auto origin=ImGui::GetCursorScreenPos();const float contentWidth=ImGui::GetContentRegionAvail().x;
				auto* draw=ImGui::GetWindowDrawList();const int first=draw->VtxBuffer.Size;
				render();
				const LayoutRect bounds{origin.x,origin.y,origin.x+contentWidth,ImGui::GetCursorScreenPos().y};
				for(const auto color:{Design::TextPrimary,Design::TextSecondary})
				{
					const auto ink=VertexBounds(draw,first,color,true);
					if(ink.left==FLT_MAX)continue;
					const bool contained=Contains(bounds,ink);
					if(!contained)std::cerr<<"[LocaleRow] "<<IA(I18nKey.Language)<<" key="<<key<<" width="<<width<<" scale="<<scale<<'\n';
					checks.Expect(contained,"localized component/plugin row reserves all title, description and note ink");
				}
				ImFluent::PopFont();ImGui::End();ImGui::Render();CheckDrawData(checks);
			};
			for(const auto& row:rows)
			{
				const auto title=IA(row.title),description=row.description?IA(row.description):std::string{},note=row.note?IA(row.note):std::string{};
				bool value=false;
				drawRow(row.title,[&]{Design::ToggleRow("##localized-toggle",title.c_str(),row.description?description.c_str():nullptr,"\uee65",value,row.note?note.c_str():nullptr);});
				checks.Expect(!value,"localized component/plugin copy audit never changes an option");
			}
			const auto licenseTitle=IA(d.LicenseTitle),licenseBody=IA(d.LicenseDescription);
			drawRow(d.LicenseDescription,[&]{Design::Notice("##localized-license",licenseTitle.c_str(),licenseBody.c_str(),ImFluentInfoSeverity_Warning);});
			// 组件库：专属 Tab 条目使用完整说明；“全部”卡片按最小宽度 220 DIP、固定高度 76 DIP 排版，
			// 标题与最多两行精简说明都必须留在卡片内。
			const struct {const char* title;const char* shortText;const char* description;const char* note=nullptr;} library[]{
				{c.DividerTitle,c.DividerShort,c.DividerDescription},
				{c.ExplorerTitle,c.ExplorerShort,c.ExplorerDescription},{c.TaskManagerTitle,c.TaskManagerShort,c.TaskManagerDescription},
				{c.ControlPanelTitle,c.ControlPanelShort,c.ControlPanelDescription},{c.ShowDesktopTitle,c.ShowDesktopShort,c.ShowDesktopDescription},
				{c.LockScreenTitle,c.LockScreenShort,c.LockScreenDescription},{c.EscapeTitle,c.EscapeShort,c.EscapeDescription},
				{c.AltF4Title,c.AltF4Short,c.AltF4Description},
				{c.NamePickerTitle,c.NamePickerShort,c.NamePickerDescription,c.NamePickerRequirement},
				{c.ClassIslandSettingsTitle,c.ClassIslandSettingsShort,c.ClassIslandSettingsDescription},
				{c.ClassIslandProfileTitle,c.ClassIslandProfileShort,c.ClassIslandProfileDescription},
				{c.ClassIslandSwapTitle,c.ClassIslandSwapShort,c.ClassIslandSwapDescription,c.ClassIslandSwapNote}
			};
			for(const auto& item:library)
			{
				const auto title=IA(item.title),shortText=IA(item.shortText),description=IA(item.description),note=item.note?IA(item.note):std::string{};
				drawRow(item.description,[&]{Design::SettingRow("##localized-library-row",title.c_str(),description.c_str(),"\uf109",32.0F,32.0F,
					[](const LayoutRect&){},Design::Card,Design::Stroke,0,IM_COL32_WHITE,false,item.note?note.c_str():nullptr);});
				drawRow(item.shortText,[&]{
					Design::ComponentCardSpec spec;spec.title=title.c_str();spec.description=shortText.c_str();spec.glyph="\uf109";spec.actionGlyph="\uf109";
					checks.Expect(!Design::ComponentCard("##localized-library-card",spec,
						{Design::Pixels(Design::ComponentCardMinimumWidth),Design::Pixels(Design::ComponentCardHeight)}),
						"localized component card audit never triggers its action");});
				// 卡片会裁剪越界文字，墨迹检查无法发现被截断的标题，因此直接断言排版余量：
				// 最小卡片宽度下标题不超过两行，且标题之下至少还能完整显示一行精简说明。
				const float textWidth=Design::ComponentCardTextWidth(Design::Pixels(Design::ComponentCardMinimumWidth));
				const float titleHeight=Design::TextHeight(title.c_str(),textWidth);
				const bool titleFits=titleHeight<=Design::Pixels(Design::BodyText.lineHeight)*2.0F+0.5F;
				const bool descriptionFits=Design::Pixels(Design::ComponentCardHeight)-Design::Pixels(12.0F)*2.0F-titleHeight
					>=Design::Pixels(Design::CaptionText.lineHeight)-0.5F;
				if(!titleFits||!descriptionFits)std::cerr<<"[LocaleCard] "<<IA(I18nKey.Language)<<" key="<<item.title<<" width="<<width<<" scale="<<scale<<'\n';
				checks.Expect(titleFits&&descriptionFits,"localized component card title fits two lines and leaves room for its summary");
			}
			const auto classIslandBody=IA(c.ClassIslandProtocolNote);
			drawRow(c.ClassIslandProtocolNote,[&]{Design::Notice("##localized-classisland","ClassIsland",classIslandBody.c_str(),ImFluentInfoSeverity_Informational);});
			const auto intervalTitle=IA(d.IntervalTitle),intervalDescription=IA(d.IntervalDescription);
			const std::vector<std::string> intervals{IA(d.IntervalShort),IA(d.IntervalMediumShort),IA(d.IntervalMedium),IA(d.IntervalMediumLong),IA(d.IntervalLong)};
			int selected=3;
			drawRow(d.IntervalTitle,[&]{Design::ComboRow("##localized-ddb-interval",intervalTitle.c_str(),intervalDescription.c_str(),"\ued88",selected,intervals);});
			checks.Expect(selected==3,"localized DDB interval audit keeps the selected value");
		}
		io.DisplaySize=previousSize;
	}
}

namespace
{
	// 固定cf4d9120的stb基线；生产FreeType调参不能同步移动负对照。
	ImFontConfig FrozenStbFontConfig(float scale, bool noto, bool design, bool primaryNoto)
	{
		ImFontConfig config; config.OversampleH=config.OversampleV=1;
		config.FontDataOwnedByAtlas=false; config.RasterizerDensity=scale;
		config.ExtraSizeScale=noto?(design?1.448F*.97F:1.448F/1.213F):(design?1.213F*.97F:1.0F);
		config.GlyphOffset.y=30*((design?.025F:0)-(primaryNoto?1160.0F/1448.0F-928.0F/1213.0F:0));
		return config;
	}
	void CheckNotoFontCalibration(Checks& checks, std::array<FontData,9>& sources,
		const std::filesystem::path& fontDirectory)
	{
		const auto output=Inkeys::Testing::ArtifactDirectory()/"setting-fonts";
		for (float scale:{1.0F,1.5F,2.0F})
		{
			// 与普通CPU回放隔离；真实后端必须先于任何模拟纹理ID运行。
			ImGuiSession session;
			ImGui::GetStyle().FontScaleDpi=scale;
			Design::ApplyPalette(true);
			struct Faces {const char* name;const char* locale;ImFont* design[2]{};ImFont* legacy[2]{};bool before=false;};
			std::array<Faces,5> faces{{
				{"zh-CN reference","zh-CN"},{"ja-JP before","ja-JP",{},{},true},
				{"ja-JP calibrated","ja-JP"},{"ko-KR before","ko-KR",{},{},true},
				{"ko-KR calibrated","ko-KR"}}};
			auto addFace=[&](std::size_t primary,bool design,bool before)
			{
				ImFont* font=nullptr;
				auto add=[&](std::size_t source,bool merge)
				{
					const bool noto=source>=4;
					auto config=before
						? FrozenStbFontConfig(scale,false,design && !noto,false)
						: FrozenStbFontConfig(scale,noto,design,primary>=4);
					config.MergeMode=merge;
					auto* result=ImGui::GetIO().Fonts->AddFontFromMemoryTTF(sources[source].bytes.data(),
						static_cast<int>(sources[source].bytes.size()),Design::FontReferenceSize,&config);
					if (!merge) font=result;
					checks.Expect(result!=nullptr,"calibration loads actual regular/bold and fallback font assets");
				};
				add(primary,false);
				for (std::size_t fallback=primary%2;fallback<8;fallback+=2)
					if (fallback!=primary) add(fallback,true);
				return font;
			};
			for (std::size_t col=0;col<faces.size();++col)
			{
				const std::size_t primary=col==0?0:col<=2?4:6;
				for (std::size_t weight=0;weight<2;++weight)
				{
					faces[col].design[weight]=addFace(primary+weight,true,faces[col].before);
					faces[col].legacy[weight]=addFace(primary+weight,false,faces[col].before);
				}
			}
			auto iconConfig=Design::IconFontConfig(scale);
			ImFont* icons=ImGui::GetIO().Fonts->AddFontFromMemoryTTF(sources.back().bytes.data(),
				static_cast<int>(sources.back().bytes.size()),Design::FontReferenceSize,&iconConfig);
			ImGui::GetIO().FontDefault=faces[0].design[0];
			auto drawComparison=[&]
			{
				ImGui::SetNextWindowPos({0,0}); ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
				ImGui::Begin("##font-calibration-comparison",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoMove);
				for (std::size_t col=0;col<faces.size();++col)
				{
					auto& face=faces[col];const float x=(16+198*col)*scale,width=180*scale;
					ImGui::SetCursorScreenPos({x,18*scale});
					// 各列拥有真实独立content起点；SectionHeader的ItemSize不能把X重置到整张图左侧。
					ImGui::BeginChild(static_cast<ImGuiID>(2000+col),{width,1000*scale},ImGuiChildFlags_None,
						ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
					Design::BindTextFonts(faces[0].design[0],faces[0].design[1]);
					Design::TextAt(face.name,{x,18*scale},width,ImFluentTextStyle_Caption,Design::TextSecondary);
					Design::BindTextFonts(face.design[0],face.design[1]);ImFluent::SetIconFont(icons);
					Design::TextAt("設定",{x,58*scale},width,ImFluentTextStyle_Title,Design::TextPrimary);
					Design::TextAt("Inkeys 100%",{x,112*scale},width,ImFluentTextStyle_Subtitle,Design::TextPrimary);
					Design::TextAt("設定 言語 基本",{x,160*scale},width,ImFluentTextStyle_Body,Design::TextPrimary);
					Design::TextAt("Inkeys Agpqy 100%",{x,195*scale},width,ImFluentTextStyle_Body,Design::TextPrimary);
					Design::TextAt("课 日本語 한국어",{x,225*scale},width,ImFluentTextStyle_Body,Design::TextPrimary);
					checks.Expect(LoadNavigationLabels(fontDirectory,face.locale),"font preview loads real localized interface text");
					ImGui::SetCursorScreenPos({x,255*scale});ImGui::PushItemWidth(width);
					Design::PageHeader(IA(I18nKey.SettingsUI.Language.N).c_str());
					ImGui::SetCursorScreenPos({x,325*scale});
					Design::SectionHeader(IA(I18nKey.SettingsUI.Language.UI.N).c_str());
					auto descriptionOrigin=ImGui::GetCursorScreenPos();descriptionOrigin.y+=4*scale;
					Design::TextAt(IA(I18nKey.SettingsUI.Language.UI.SelectE).c_str(),{x,descriptionOrigin.y},width,
						ImFluentTextStyle_Body,Design::TextSecondary);
					ImGui::SetCursorScreenPos({x,470*scale});
					bool value=true;
					// 实际控件放入与每列相同宽度的child，避免借用整张图的正文预算。
					ImGui::BeginChild(static_cast<ImGuiID>(100+col),{width,230*scale},ImGuiChildFlags_None,ImGuiWindowFlags_NoSavedSettings);
					Design::ToggleRow("##font-preview-toggle",IA(I18nKey.SettingsUI.Design.EdgeLighting).c_str(),
						IA(I18nKey.SettingsUI.Design.EdgeLightingDescription).c_str(),"\uf45a",value);
					ImGui::EndChild();ImGui::PopItemWidth();
					Design::BindTextFonts(faces[0].design[0],faces[0].design[1]);
					Design::TextAt("Legacy / caption",{x,735*scale},width,ImFluentTextStyle_Caption,Design::TextSecondary);
					for (int weight=0;weight<2;++weight)
					{
						ImGui::PushFont(face.legacy[weight],20);
						ImGui::GetWindowDrawList()->AddText({x,(775+50*weight)*scale},Design::TextPrimary,"Inkeys 設定 100%");
						ImGui::PopFont();
					}
					ImGui::EndChild();
					if (col!=0) ImGui::GetWindowDrawList()->AddLine({x-8*scale,16*scale},{x-8*scale,900*scale},IM_COL32(90,90,90,160));
				}
				ImGui::End();
			};
			const auto file=output/("noto-calibration-"+std::to_string(static_cast<int>(scale*100))+".png");
			checks.failures+=SaveSettingFontComparison(file,scale,drawComparison);

			ImGui::NewFrame();ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
			ImGui::Begin("##font-calibration-bounds",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings);
			auto measure=[&](ImFont* font,float size,const char* text)
			{
				auto* draw=ImGui::GetWindowDrawList();const int first=draw->VtxBuffer.Size;
				ImGui::PushFont(font,size);draw->AddText({30*scale,70*scale},Design::TextPrimary,text);ImGui::PopFont();
				return VertexBounds(draw,first,Design::TextPrimary,true);
			};
			float oldInk[2][2][2]{},referenceInk[2][2][2]{};
			for (bool design:{false,true}) for (int weight=0;weight<2;++weight)
				for (float size:{12.0F,13.0F,14.0F,20.0F,28.0F,40.0F})
					// 字号用共享汉字及无下伸部的大写/数字作锚；不同字族g/q造型不应被当作字号失配。
					for (const char* text:{"設定言語","H 100%"})
					{
						const auto reference=measure(design?faces[0].design[weight]:faces[0].legacy[weight],size,text);
						for (int col:{2,4})
						{
							const auto actual=measure(design?faces[col].design[weight]:faces[col].legacy[weight],size,text);
							const auto old=measure(design?faces[col-1].design[weight]:faces[col-1].legacy[weight],size,text);
							const float ratio=actual.Height()/reference.Height(),oldRatio=old.Height()/reference.Height();
							// 小字号glyph quad含栅格边距；仅容许一物理像素差，不按DPI放宽。
							const bool matched=(ratio>=0.90F && ratio<=1.10F)
								|| std::abs(actual.Height()-reference.Height())<=1.0F;
							const bool aligned=std::abs(actual.bottom-reference.bottom)<=2.0F*scale;
							if (!matched || !aligned) std::cerr<<"[NotoCalibration] "<<faces[col].locale<<" design="<<design<<" weight="<<weight
								<<" size="<<size<<" scale="<<scale<<" text="<<text<<" ratio="<<ratio<<" oldratio="<<oldRatio<<" reference="<<reference.top<<','<<reference.bottom
								<<" actual="<<actual.top<<','<<actual.bottom<<'\n';
							checks.Expect(matched,"real calibrated Noto glyphs match the reference ink height, including a lower size bound");
							checks.Expect(aligned,"real Noto glyph baselines remain aligned with the matching Harmony role");
							// 累加真实ink，避免小字号两端各一像素取整让单个负对照偶然接近基准。
							oldInk[design][weight][col/2-1]+=old.Height();
							referenceInk[design][weight][col/2-1]+=reference.Height();
						}
					}
			for (int design=0;design<2;++design) for(int weight=0;weight<2;++weight) for(int language=0;language<2;++language)
			{
				const float oldRatio=oldInk[design][weight][language]/referenceInk[design][weight][language];
				std::cout<<"[NotoNegativeControl] design="<<design<<" weight="<<weight<<" language="<<language<<" scale="<<scale<<" oldratio="<<oldRatio<<'\n';
				checks.Expect(oldRatio<(design?0.85F:0.92F),"aggregate real uncalibrated Noto exposes the original size regression");
			}
			for (int col:{2,4}) for(bool design:{false,true}) for(int weight=0;weight<2;++weight)
			{
				auto* font=design?faces[col].design[weight]:faces[col].legacy[weight];
				const auto capital=measure(font,14,"H"),descender=measure(font,14,"Hgq");
				checks.Expect(descender.bottom>capital.bottom,"calibrated real Noto preserves Latin descenders in each role and weight");
			}
			// 「课」在 JP/KR 中缺字；「한국어」在 Harmony 中缺字，检查真实合并后的同排基线。
			for (bool design:{false,true}) for (int weight=0;weight<2;++weight)
				for (float size:{14.0F,28.0F,40.0F})
				{
					const auto harmony=measure(design?faces[0].design[weight]:faces[0].legacy[weight],size,"课");
					for (int col:{2,4})
					{
						const auto actual=measure(design?faces[col].design[weight]:faces[col].legacy[weight],size,"课");
						checks.Expect(std::abs(actual.top-harmony.top)<=1.25F*scale && std::abs(actual.bottom-harmony.bottom)<=1.25F*scale,
							"Harmony fallback keeps matching ink size and baseline inside calibrated Noto");
					}
					const auto korean=measure(design?faces[4].design[weight]:faces[4].legacy[weight],size,"한국어");
					const auto mixed=measure(design?faces[0].design[weight]:faces[0].legacy[weight],size,"한국어");
					checks.Expect(std::abs(mixed.top-korean.top)<=1.25F*scale && std::abs(mixed.bottom-korean.bottom)<=1.25F*scale,
						"Korean fallback keeps matching ink size and baseline inside unchanged Harmony");
				}
			ImGui::End();ImGui::Render();CheckDrawData(checks);
			std::cout<<"[NotoCalibration] scale="<<scale<<" output="<<file.string()<<" failures="<<checks.failures<<'\n';
		}
		checks.Expect(LoadNavigationLabels(fontDirectory),"calibration restores Chinese fixtures after its independent contexts");
	}
}


namespace
{
	struct PageAllocationMeter
	{
		std::unordered_map<void*, size_t> sizes;
		size_t live = 0, peak = 0;
		void Add(void* p, size_t bytes) { if (p) { sizes.emplace(p, bytes); live += bytes; peak = (std::max)(peak, live); } }
		void Remove(void* p) { auto it = sizes.find(p); if (it != sizes.end()) { live -= it->second; sizes.erase(it); } }
	};
	struct PageAllocationScope
	{
		ImGuiMemAllocFunc oldAlloc{}; ImGuiMemFreeFunc oldFree{}; void* oldUser{};
		PageAllocationMeter imgui, freetype;
		PageAllocationScope()
		{
			ImGui::GetAllocatorFunctions(&oldAlloc, &oldFree, &oldUser);
			ImGui::SetAllocatorFunctions([](size_t n, void* u) -> void* { auto& a = *static_cast<PageAllocationScope*>(u); void* p = a.oldAlloc(n, a.oldUser); a.imgui.Add(p, n); return p; },
				[](void* p, void* u) { auto& a = *static_cast<PageAllocationScope*>(u); a.imgui.Remove(p); a.oldFree(p, a.oldUser); }, this);
			// FreeType独立统计，不再经ImGui allocator，避免重复计数。
			ImGuiFreeType::SetAllocatorFunctions([](size_t n, void* u) -> void* { void* p = std::malloc(n); static_cast<PageAllocationMeter*>(u)->Add(p,n); return p; },
				[](void* p, void* u) { static_cast<PageAllocationMeter*>(u)->Remove(p); std::free(p); }, &freetype);
		}
		~PageAllocationScope()
		{
			ImGuiFreeType::SetAllocatorFunctions([](size_t n, void*) -> void* { return ImGui::MemAlloc(n); }, [](void* p, void*) { ImGui::MemFree(p); }, nullptr);
			ImGui::SetAllocatorFunctions(oldAlloc, oldFree, oldUser);
		}
	};
	void CheckFreeTypeRealPages(Checks& checks, std::array<FontData,9>& sources,
		const std::filesystem::path& directory)
	{
		const auto output=Inkeys::Testing::ArtifactDirectory()/"setting-fonts/pages";
		std::filesystem::create_directories(output);
		std::ofstream csv(output/"page-metrics.csv");
		std::unordered_map<std::string,size_t> baselineBytes;
		csv<<"locale,scale,dark,page,loader,cpu_atlas_bytes,gpu_atlas_logical_bytes,glyph_top,glyph_bottom,glyph_advance,body_height,metric_size,metric_missing_glyphs,imgui_live_including_cpu_atlas,ft_live,total_runtime_without_common_sources,actual_warm_frames,stable_samples,fixed_120,boundary24_total,plateau24_matches_final\n";
		for(const auto& locale:Inkeys::Localization::Locales)
		for(float scale:{1.0F,1.25F,1.5F,1.875F,2.0F,4.0F})
		{
			const std::string code=locale.codeUtf8;
			char localeFilter[32]{},scaleFilter[32]{};
			GetEnvironmentVariableA("INKEYS_FONT_PAGE_LOCALE",localeFilter,32);
			GetEnvironmentVariableA("INKEYS_FONT_PAGE_SCALE",scaleFilter,32);
			if(localeFilter[0] && code!=localeFilter) continue;
			if(scaleFilter[0] && std::to_string(static_cast<int>(scale*100))!=scaleFilter) continue;
			if(scale==4 && code!="zh-CN" && code!="ja-JP" && code!="ko-KR" && code!="en-US") continue;
			const int primary=locale.regularFont==IDR_NOTO_JP_REGULAR?4:locale.regularFont==IDR_NOTO_KR_REGULAR?6:locale.regularFont==IDR_TTF3?2:0;
			for(bool dark:{false,true}) for(bool candidate:{false,true})
			{
				PageAllocationScope allocations; ImGuiSession session; auto& io=ImGui::GetIO();
				if(candidate) { Design::ConfigureFreeTypeAtlas(*io.Fonts);char snap[4]{};GetEnvironmentVariableA("INKEYS_FONT_SNAP_BASELINE",snap,4);if(snap[0]=='1')io.Fonts->FontLoaderFlags|=ImGuiFreeTypeLoaderFlags_SnapAscentToPixelGrid; }
				ImGui::GetStyle().FontScaleDpi=scale; Design::ApplyPalette(dark);
				ImFont* faces[4]{};
				for(int role=0;role<4;++role)
				{
					const int weight=role%2; const bool design=role>=2;
					auto add=[&](int source,bool merge) {
						auto config=candidate?Design::FreeTypeTextFontConfig(source>=4,design?Design::TextFontRole::Design:Design::TextFontRole::Legacy,primary>=4):FrozenStbFontConfig(scale,source>=4,design,primary>=4);
						config.MergeMode=merge;
						return io.Fonts->AddFontFromMemoryTTF(sources[source].bytes.data(),static_cast<int>(sources[source].bytes.size()),30,&config);
					};
					faces[role]=add(primary+weight,false);
					for(int source=weight;source<8;source+=2) if(source!=primary+weight) add(source,true);
					if(!design)
					{
						ImFontConfig merge; merge.OversampleH=merge.OversampleV=1; merge.RasterizerDensity=scale;
						merge.FontDataOwnedByAtlas=false; merge.PixelSnapH=true; merge.MergeMode=true;
						merge.FontLoader=ImFontAtlasGetFontLoaderForStbTruetype(); merge.GlyphOffset.y=10;
						io.Fonts->AddFontFromMemoryTTF(sources.back().bytes.data(),static_cast<int>(sources.back().bytes.size()),36,&merge);
					}
				}
				auto iconConfig=Design::IconFontConfig(scale); iconConfig.FontLoader=ImFontAtlasGetFontLoaderForStbTruetype();
				ImFont* icons=io.Fonts->AddFontFromMemoryTTF(sources.back().bytes.data(),static_cast<int>(sources.back().bytes.size()),30,&iconConfig);
				io.FontDefault=faces[0]; ImFluent::SetIconFont(icons,Design::IconGlyphScale);
				ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_Caption,faces[0],12);
				ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_Body,faces[0],14);
				ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_BodyStrong,faces[1],14);
				ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_Subtitle,faces[1],20);
				ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_Title,faces[1],28);
				ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_TitleLarge,faces[1],40);
				ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_Display,faces[1],68);
				// 与生产DX11初始化后的动态atlas合同一致，避免独立夹具误走legacy预烘焙。
				io.Fonts->RendererHasTextures=true;
				checks.Expect(io.Fonts->Build(),"initialize exact resident four-role atlas before first frame");
				checks.Expect(io.Fonts->RendererHasTextures,"real page initialization stays on dynamic texture path");
				checks.Expect(LoadNavigationLabels(directory,locale.codeUtf8),"real page snapshot loads actual locale");
				for(int page=0;page<4;++page)
				{
					Design::NavigationState navigation; navigation.Resize(1000);
					const auto destination=Design::NormalizeDestination({(page==0 || page==3)?Design::PageId::Language:page==1?Design::PageId::General:Design::PageId::Home});
					Design::NotifyNavigationDestination(navigation,destination);
					Design::UpdateNavigationOpenWidth(navigation,faces[2],faces[3]);
					const auto shell=Design::ResolveShellGeometry(1000,1100,navigation);
					Design::GeneralDraft draft{}; int frame=0;
					const int interactionFrames=page==0?44:0, targetFrames=interactionFrames+120;
					const bool fixed120=(code=="en-US" && scale==1) || (code=="ja-JP" && scale==2);
					bool stopStable=false; int stableSamples=0; float previousBody=-1;
					size_t boundary24=0; std::vector<size_t> previousFingerprint,boundaryFingerprint;
					const int savedSelection=static_cast<int>(&locale-Inkeys::Localization::Locales.data()); int selection=Inkeys::Localization::DisplayIndexForLocale(savedSelection);
					ImGuiID languagePopup=0; ImGuiWindow* popupWindow=nullptr;
					bool sawPopup=false,sawTop=false,sawBottom=false,sawClosed=false;
					io.ConfigFlags|=ImGuiConfigFlags_NavEnableKeyboard; io.ConfigInputTrickleEventQueue=false; float measuredTop=0,measuredBottom=0,measuredAdvance=0,measuredBody=0,metricSize=0; int missingMetricGlyphs=0;
					const auto filename=code+"-"+std::to_string(static_cast<int>(scale*100))+(dark?"-dark":"-light")+"-"+std::to_string(page)+(candidate?"-freetype.png":"-stb.png");
					checks.failures+=SaveSettingFontComparison(output/filename,scale,[&] {
						Design::ConfigureRowAnimations(0,false,1);
						ImGui::SetNextWindowPos({0,0}); ImGui::SetNextWindowSize(io.DisplaySize);
						ImGui::Begin("##font-real-page",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoMove);
						// 标题与版本确实绘制Legacy脸；不能只增加未使用的角色来抬高基线预算。
						Design::BindTextFonts(faces[0],faces[1]);
						ImFluent::PushFont(ImFluentTextStyle_Caption);
						const auto title=IA(I18nKey.SettingsUI.N); const char* version="3.0.0-dev.12112";
						const auto geometry=ResolveTitleBarGeometry(1000*scale,scale,46*scale,ImGui::CalcTextSize(title.c_str()).x,ImGui::CalcTextSize(version).x);
						const float titleX=geometry.icon.right+TitleBarContentSpacingDip*scale;
						const ImVec4 clip{titleX,0,geometry.identity.right,geometry.height};
						ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(),ImGui::GetFontSize(),{titleX,(geometry.height-ImGui::GetFontSize())*.5F},Design::TextPrimary,title.c_str(),nullptr,0,&clip);
						const auto versionSize=ImGui::CalcTextSize(version);
						if(geometry.versionVisible) ImGui::GetWindowDrawList()->AddText({geometry.version.left+(geometry.version.Width()-versionSize.x)*.5F,geometry.version.top+(geometry.version.Height()-versionSize.y)*.5F},Design::TextPrimary,version);
						ImFluent::PopFont();
						ImGui::PushFont(faces[0],TitleBarCaptionGlyphSizeDip);
						ImGui::GetWindowDrawList()->AddText({geometry.minimize.left+12*scale,10*scale},Design::TextPrimary,"\uebd1");
						ImGui::GetWindowDrawList()->AddText({geometry.maximize.left+12*scale,10*scale},Design::TextPrimary,"\ueb76");
						ImGui::GetWindowDrawList()->AddText({geometry.close.left+12*scale,10*scale},Design::TextPrimary,"\uf36a");
						ImGui::PopFont();
						Design::BindTextFonts(faces[2],faces[3]);
						ImFluent::PushFont(ImFluentTextStyle_Body);
						ImGui::SetCursorPos({(shell.content.left+24)*scale,64*scale});
						Design::BeginScrollChild("##font-page-body",{(shell.content.Width()-48)*scale,1000*scale});
						const float beginY=ImGui::GetCursorScreenPos().y;
						if(page==0 || page==3)
						{
							Design::PageHeader(IA(I18nKey.SettingsUI.Language.N).c_str());
							Design::SectionHeader(IA(I18nKey.SettingsUI.Language.UI.N).c_str());
							std::vector<std::string> labels; for(const int index:Inkeys::Localization::DisplayOrder) labels.emplace_back(Inkeys::Localization::NativeLabel(Inkeys::Localization::Locales[index]));
							auto* languageHost=ImGui::GetCurrentWindow(); ImGui::PushID("##language");
							const ImGuiID comboId=ImGui::GetID("##select"); ImGui::PopID();
							languagePopup=ImHashStr("##fl_cb_popup",0,comboId);
							Design::ComboRow("##language",IA(I18nKey.SettingsUI.Language.UI.Select).c_str(),IA(I18nKey.SettingsUI.Language.UI.SelectE).c_str(),"\uf45a",selection,labels);
							Design::RenderLanguagePoster(savedSelection);
							if(page==0 && frame==2) {
								ImGui::FocusWindow(languageHost);
								ImGui::SetNavID(comboId,ImGuiNavLayer_Main,languageHost->NavRootFocusScopeId,ImRect({0,0},{100*scale,32*scale}));
								GImGui->NavCursorVisible=true;
							}
							popupWindow=nullptr;
							for(const auto& popup:GImGui->OpenPopupStack) if(popup.PopupId==languagePopup && popup.Window && popup.Window->Active) popupWindow=popup.Window;
							if(popupWindow) { sawPopup=true; sawTop|=popupWindow->Scroll.y<=1; sawBottom|=popupWindow->Scroll.y>=popupWindow->ScrollMax.y-1; }
							if(sawPopup && !ImGui::IsPopupOpen(languagePopup,ImGuiPopupFlags_AnyPopupLevel)) sawClosed=true;
							checks.Expect(Inkeys::Localization::LocaleIndexForDisplay(selection)==savedSelection,"opening and scrolling sorted language popup never changes selected language");
							if(page==0 && frame==44) {
								const ImFontBaked* baked=nullptr;
								if(io.Fonts->Builder) for(const auto& entry:io.Fonts->Builder->BakedMap.Data) {
									const auto* item=static_cast<const ImFontBaked*>(entry.val_p);
									if(item && !item->WantDestroy && item->OwnerFont==faces[2] && item->Size==ImGui::GetRoundedFontSize(Design::ControlText.size*scale)) { baked=item;break; }
								}
								checks.Expect(baked!=nullptr,"popup created actual Control13 bake");
								for(const auto& label:labels) {
									const char* cursor=label.c_str(); const char* end=cursor+label.size();
									while(cursor<end) { unsigned int point=0; int length=ImTextCharFromUtf8(&point,cursor,end); if(length<=0) break; cursor+=length; if(point<=32) continue;
										bool present=false; if(baked) for(const auto& glyph:baked->Glyphs) if(glyph.Codepoint==point) { present=true; break; }
										// 只检查已生成Glyphs，不调用FindGlyph触发补字而掩盖未访问列表。
										checks.Expect(present,"native language popup really rasterized every visible selector character at Control13");
									}
								}
							}
						}
						else if(page==1) (void)Design::RenderGeneral(draft,Design::Section::Basic);
						else
						{
							// 静态主页不传入入场motion，不能在不透明开屏遮罩下错误判定字体已稳定。
							(void)Design::RenderHome({0,1,"3.0.0",0,0,1},nullptr);
						}
						const float bodyHeight=ImGui::GetCursorScreenPos().y-beginY;
						++frame;
						{
							// 只观察真实下拉框已烘焙的Control字形；测量不得扩容字体缓存或改变内存基线。
							metricSize=ImGui::GetRoundedFontSize(Design::ControlText.size*scale);
							const ImFontBaked* observed=nullptr;
							if(io.Fonts->Builder) for(const auto& entry:io.Fonts->Builder->BakedMap.Data)
							{
								const auto* candidateBake=static_cast<const ImFontBaked*>(entry.val_p);
								if(candidateBake && !candidateBake->WantDestroy && candidateBake->OwnerFont==faces[2]
									&& candidateBake->Size==metricSize) { observed=candidateBake; break; }
							}
							float top=FLT_MAX,bottom=-FLT_MAX,advance=0;missingMetricGlyphs=0;
							for(ImWchar point:{ImWchar('H'),ImWchar('g'),ImWchar(0x4e2d),ImWchar(0xd55c)})
							{
								const ImFontGlyph* glyph=nullptr;
								if(observed) for(const auto& bakedGlyph:observed->Glyphs)
									if(bakedGlyph.Codepoint==point){glyph=&bakedGlyph;break;}
								if(!glyph){++missingMetricGlyphs;continue;}
								top=(std::min)(top,glyph->Y0);bottom=(std::max)(bottom,glyph->Y1);advance+=glyph->AdvanceX;
							}
							measuredTop=top==FLT_MAX?0:top;measuredBottom=bottom==-FLT_MAX?0:bottom;
							measuredAdvance=advance;measuredBody=bodyHeight;
						}
						ImGui::EndChild();
						(void)Design::RenderNavigationPane(shell,navigation,destination);
						ImFluent::PopFont(); Design::BindTextFonts(faces[0],faces[1]); ImGui::End();
					},targetFrames,[&] {
						// 事件通过真实ImGui队列进入下一帧，不直接调用OpenPopup或绘制名字替身。
						if(page==0) {
							if(frame==3 || frame==42) io.AddKeyEvent(ImGuiKey_F4,true);
							if(frame==4 || frame==43) io.AddKeyEvent(ImGuiKey_F4,false);
							if((frame==8 || frame==24) && popupWindow) {
								const auto center=popupWindow->InnerRect.GetCenter(); io.AddMousePosEvent(center.x,center.y);
							}
							if(frame==10) io.AddMouseWheelEvent(0,-30);
							if(frame==26) io.AddMouseWheelEvent(0,30);
							if(frame==44) io.AddMousePosEvent(-100,-100);
						}
						checks.Expect(!ImGuiFreeType::HasFontLoadFailure(io.Fonts),"all page submissions reject late fallback font initialization failure");
						size_t cpu=0,gpu=0; bool texturesReady=true;
						std::vector<size_t> fingerprint{allocations.imgui.live,allocations.freetype.live,static_cast<size_t>(io.Fonts->Fonts.Size),static_cast<size_t>(io.Fonts->Sources.Size)};
						for(const auto* texture:io.Fonts->TexList)
						{
							texturesReady &= texture->Status==ImTextureStatus_OK || texture->Status==ImTextureStatus_Destroyed;
							fingerprint.insert(fingerprint.end(),{size_t(texture->Width),size_t(texture->Height),size_t(texture->Status),size_t(texture->Format)});
							if(texture->Pixels) cpu+=size_t(texture->Width)*texture->Height*texture->BytesPerPixel;
							if(texture->TexID!=ImTextureID_Invalid)
							{
								auto* srv=reinterpret_cast<ID3D11ShaderResourceView*>(texture->TexID);
								Microsoft::WRL::ComPtr<ID3D11Resource> resource; srv->GetResource(&resource);
								Microsoft::WRL::ComPtr<ID3D11Texture2D> actual;
								if(SUCCEEDED(resource.As(&actual))) { D3D11_TEXTURE2D_DESC desc{}; actual->GetDesc(&desc); gpu+=size_t(desc.Width)*desc.Height*(desc.Format==DXGI_FORMAT_R8_UNORM?1:4); }
							}
						}
						const auto total=allocations.imgui.live+allocations.freetype.live+gpu;
						fingerprint.push_back(gpu);
						if(io.Fonts->Builder) for(const auto& entry:io.Fonts->Builder->BakedMap.Data) {
							const auto* baked=static_cast<const ImFontBaked*>(entry.val_p);
							if(!baked) continue;
							fingerprint.insert(fingerprint.end(),{reinterpret_cast<size_t>(baked->OwnerFont),size_t(baked->Size*1000),size_t(baked->RasterizerDensity*1000),size_t(baked->Glyphs.Size),size_t(baked->WantDestroy)});
						}
						const bool visited=page!=0 || (sawPopup && sawTop && sawBottom && sawClosed && !ImGui::IsPopupOpen(languagePopup,ImGuiPopupFlags_AnyPopupLevel));
						const int warmFrames=frame-interactionFrames;
						if(warmFrames>0 && visited && texturesReady && fingerprint==previousFingerprint && measuredBody==previousBody) ++stableSamples;
						else stableSamples=(warmFrames>0 && visited && texturesReady)?1:0;
						previousFingerprint=fingerprint; previousBody=measuredBody;
						if(warmFrames==24) { boundary24=total;boundaryFingerprint=fingerprint; }
						const bool stable=warmFrames>=24 && stableSamples>=8 && visited && texturesReady;
						if(frame!=targetFrames && !(stable && !fixed120)) return;
						stopStable=true;
						checks.Expect(stable,"actual page reaches eight identical post-submit samples after minimum24 warm frames within120");
						checks.Expect(visited,"real popup visitation completes before steady page budget");
						if(page==0) std::cout<<"[LanguagePopupVisit] "<<code<<" scale="<<scale<<" candidate="<<candidate<<" open="<<sawPopup<<" top="<<sawTop<<" bottom="<<sawBottom<<" closed="<<sawClosed<<'\n';
						if(fixed120) std::cout<<"[PagePlateau24vs120] "<<code<<" scale="<<scale<<" page="<<page<<" candidate="<<candidate<<" total24="<<boundary24<<" total120="<<total<<" fingerprintEqual="<<(boundaryFingerprint==fingerprint)<<'\n';
						const auto budgetKey=code+std::to_string(scale)+std::to_string(dark)+std::to_string(page);
						if(!candidate) baselineBytes[budgetKey]=total;
						else {
							if(total>baselineBytes.at(budgetKey)) std::cerr<<"[PageFontBudget] "<<budgetKey<<" old="<<baselineBytes.at(budgetKey)<<" new="<<total<<'\n';
							checks.Expect(total<=baselineBytes.at(budgetKey),"same warmed actual page font runtime memory does not exceed stb baseline");
						}
						csv<<code<<','<<scale<<','<<dark<<','<<page<<','<<(candidate?"freetype":"stb")<<','<<cpu<<','<<gpu<<','<<measuredTop<<','<<measuredBottom<<','<<measuredAdvance<<','<<measuredBody<<','<<metricSize<<','<<missingMetricGlyphs<<','<<allocations.imgui.live<<','<<allocations.freetype.live<<','<<total<<','<<warmFrames<<','<<stableSamples<<','<<fixed120<<','<<boundary24<<','<<(boundaryFingerprint==fingerprint)<<'\n'; csv.flush();
					},[&] {return stopStable;});
				}
			}
		}
		checks.Expect(LoadNavigationLabels(directory),"real page snapshots restore default locale");
	}
}
// 设置页画面对比：用生产页面、字体与着色器离屏渲染，与仓库内的基准图逐像素比较。
static void CheckPageVisuals(Checks& checks, const std::array<ImFont*, 5>& fonts, const std::filesystem::path& directory, float scale)
{
	using Inkeys::Testing::Importance;
	enum class Subpage { None, SpeedEraser, PalmEraser, Cursor, SmartDrawing };
	struct Page { const char* name; Design::NavigationDestination destination; Importance importance; Subpage subpage = Subpage::None; };
	const auto section = [](Design::Section value) { return Design::NavigationDestination{ Design::PageForSection(value), value }; };
	const Page pages[] = {
		{ "home", { Design::PageId::Home }, Importance::Major },
		{ "basic", section(Design::Section::Basic), Importance::Major },
		{ "appearance-style", section(Design::Section::AppearanceStyle), Importance::Major },
		// 绘制页的正文由各子页自己绘制，这里直接渲染子页。
		{ "speed-eraser", section(Design::Section::DrawEffects), Importance::Major, Subpage::SpeedEraser },
		{ "cursor", section(Design::Section::DrawEffects), Importance::Major, Subpage::Cursor },
		{ "palm-eraser", section(Design::Section::DrawEffects), Importance::Minor, Subpage::PalmEraser },
		{ "smart-drawing", section(Design::Section::DrawEffects), Importance::Minor, Subpage::SmartDrawing },
		{ "desktop-shortcuts", section(Design::Section::DesktopShortcuts), Importance::Minor },
		{ "appearance-theme", section(Design::Section::AppearanceTheme), Importance::Minor },
		{ "appearance-animation", section(Design::Section::AppearanceAnimation), Importance::Minor },
		{ "window-behavior", section(Design::Section::WindowBehavior), Importance::Minor },
	};
	auto& io = ImGui::GetIO();
	checks.Expect(LoadNavigationLabels(directory), "visual pages load the default language");
	for (const bool dark : { false, true })
		for (const auto& page : pages)
		{
			// 大缩放只比对重要页面，控制基准图总大小。
			if (scale > 1.5F && page.importance != Importance::Major) continue;
			Design::ApplyPalette(dark);
			Design::NavigationState navigation;
			navigation.Resize(1000);
			const auto destination = Design::NormalizeDestination(page.destination);
			Design::NotifyNavigationDestination(navigation, destination);
			Design::UpdateNavigationOpenWidth(navigation, fonts[0], fonts[1]);
			const auto shell = Design::ResolveShellGeometry(1000, 1100, navigation);
			Design::GeneralDraft draft{};
			Design::SpeedEraserDraft speed{};
			Design::PalmEraserDraft palm{};
			palm.enabled = true;
			Design::CursorPageDraft cursor{};
			Design::SmartDrawingDraft smart{ true, true, true, 0 };
			Design::SmartDrawingDemo demo{};
			const auto name = std::string("setting/") + page.name + (dark ? "-dark-" : "-light-") + std::to_string(static_cast<int>(scale * 100));
			auto file = Inkeys::Testing::ArtifactDirectory() / "pages" / (name.substr(8) + ".png");
			checks.failures += SaveSettingFontComparison(file, scale, [&]
				{
					Design::ConfigureRowAnimations(0, false, 1);
					ImGui::SetNextWindowPos({ 0, 0 });
					ImGui::SetNextWindowSize(io.DisplaySize);
					ImGui::Begin("##visual-page", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove);
					Design::BindTextFonts(fonts[0], fonts[1]);
					ImFluent::SetIconFont(fonts.back());
					ImFluent::PushFont(ImFluentTextStyle_Body);
					ImGui::SetCursorPos({ (shell.content.left + 24) * scale, 64 * scale });
					Design::BeginScrollChild("##visual-body", { (shell.content.Width() - 48) * scale, 1000 * scale });
					if (destination.page == Design::PageId::Home) (void)Design::RenderHome({ 0, 1, "3.0.0", 0, 0, 1 }, nullptr);
					else if (page.subpage == Subpage::SpeedEraser) (void)Design::RenderSpeedEraser(speed);
					else if (page.subpage == Subpage::PalmEraser) (void)Design::RenderPalmEraser(palm);
					else if (page.subpage == Subpage::Cursor) (void)Design::RenderCursorPage(cursor);
					else if (page.subpage == Subpage::SmartDrawing) (void)Design::RenderSmartDrawing(smart, demo, 0);
					else (void)Design::RenderGeneral(draft, destination);
					ImGui::EndChild();
					(void)Design::RenderNavigationPane(shell, navigation, destination);
					ImFluent::PopFont();
					ImGui::End();
				}, 24);
			(void)Inkeys::Testing::MatchImageFile(name, file, { page.importance });
		}
	// 性能看板样张：只输出供查看，不设基准图；重叠与对齐由 CheckPerformanceDashboard 判定。
	if (scale > 1.5F) return;
	for (const bool dark : { false, true })
	{
		Design::ApplyPalette(dark);
		using Preview = Design::PerformanceDashboardPreview;
		for (const auto preview : { Preview::Empty, Preview::Ample, Preview::Moderate, Preview::Overloaded })
		{
			auto report = Design::MakePerformanceDashboardPreview(preview, 120);
			report.evaluatedUnixSeconds = 0; // 样张不带当前时间
			int frame = 0;
			const auto file = Inkeys::Testing::ArtifactDirectory() / "dashboard" / ("preview-" + std::to_string(static_cast<int>(preview))
				+ (dark ? "-dark-" : "-light-") + std::to_string(static_cast<int>(scale * 100)) + ".png");
			checks.failures += SaveSettingFontComparison(file, scale, [&]
				{
					Design::ConfigureRowAnimations(0, false, 1);
					ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize(io.DisplaySize);
					ImGui::Begin("##visual-dashboard", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove);
					Design::BindTextFonts(fonts[0], fonts[1]); ImFluent::SetIconFont(fonts.back());
					ImFluent::PushFont(ImFluentTextStyle_Body);
					Design::PerformanceDashboardInput input; input.report = &report; input.animationsEnabled = false;
					// 展开状态跨样张保留，只在第一张点一次。
					static bool expanded = false;
					const float top = ImGui::GetCursorScreenPos().y + 24 * scale;
					const ImVec2 button(ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x - 40 * scale, top + 36 * scale);
					(void)Design::RenderPerformanceDashboard(input);
					if (!expanded && frame == 2) io.AddMousePosEvent(button.x, button.y);
					if (!expanded && frame == 4) io.AddMouseButtonEvent(0, true);
					if (!expanded && frame == 6) { io.AddMouseButtonEvent(0, false); expanded = true; }
					if (frame == 9) io.AddMousePosEvent(-100, -100);
					++frame;
					ImFluent::PopFont(); ImGui::End();
				}, 24);
		}
	}
}

// 整组检查按缩放档和语言切开，每份只跑其中一块，可以并行，也能单独重现。
struct DesignScope
{
	enum class Part { All, Calibration, HomeWarp, HomeWarpBenchmark, Visual, Base, Locale, Pages } part = Part::All;
	float scale = 0;
	int locale = -1;
	bool Has(Part value) const { return part == Part::All || part == value; }
};
static DesignScope designScope;

int RunSettingDesignTests(bool copyOnly = false, bool eraserOnly = false, bool attentionOnly = false, bool generalOnly = false, bool fontPagesOnly = false)
{
	Checks checks;
	const auto development = Design::FormatVersion("3.0.0-dev.14163", "3.0.0-20261109a");
	checks.Expect(development.main == "3.0.0" && development.suffix == "-dev.14163" && development.date == "2026-11-09",
		"version date drops only the version prefix and revision");
	const auto release = Design::FormatVersion("3.1.0", "3.1.0");
	checks.Expect(release.main == "3.1.0" && release.suffix.empty() && release.date.empty(),
		"plain version has neither a suffix nor a synthetic date");
	checks.Expect(Design::FormatVersion("preview-x", "20280229").main == "preview-x" &&
		Design::FormatVersion("3.1.0+meta", "20280229").date == "2028-02-29" &&
		Design::FormatVersion("3.1.0", "20260229").date.empty() &&
		Design::FormatVersion("3.1.0", "3.1.0-20260431a").date.empty(), "version formatting validates calendar dates");
	CheckSettingOpenNavigation(checks);
	CheckNavigation(checks);
	CheckNavigationPaneGeometry(checks);
	CheckFrameSubmission(checks);
	const auto fontDirectory = FindFontDirectory();
	if (fontDirectory.empty())
	{
		checks.Expect(false, "cannot locate Inkeys/src/ttf from test source or working directory");
		return checks.failures;
	}
	checks.Expect(LoadNavigationLabels(fontDirectory), "actual navigation loads bundled Chinese label fixtures");
	std::array<FontData, 9> sources{ {
		{ "HarmonyOS_Sans_SC_Regular.ttf", {} },
		{ "HarmonyOS_SansSC_Bold.ttf", {} },
		{ "HarmonyOS_Sans_TC_Regular.ttf", {} },
		{ "HarmonyOS_SansTC_Bold.ttf", {} },
		{ "NotoSansJP-Regular.ttf", {} },
		{ "NotoSansJP-Bold.ttf", {} },
		{ "NotoSansKR-Regular.ttf", {} },
		{ "NotoSansKR-Bold.ttf", {} },
		{ "FluentSystemIcons-Regular.ttf", {} },
	} };
	for (auto& source : sources)
	{
		std::ifstream stream(fontDirectory / source.name, std::ios::binary);
		source.bytes.assign(std::istreambuf_iterator<char>(stream), {});
		if (source.bytes.empty())
		{
			checks.Expect(false, source.name);
			return checks.failures;
		}
	}

	char motionFilter[4]{};
	const bool motionOnly = GetEnvironmentVariableA("INKEYS_SETTING_MOTION_ONLY", motionFilter, 4) != 0;
	char pptIdleFilter[4]{};
	const bool pptIdleOnly = GetEnvironmentVariableA("INKEYS_SETTING_PPT_IDLE_ONLY", pptIdleFilter, 4) != 0;
	char cursorFilter[4]{};
	const bool cursorOnly = GetEnvironmentVariableA("INKEYS_SETTING_CURSOR_ONLY", cursorFilter, 4) != 0;
	char popupFilter[4]{};
	const bool popupOnly = GetEnvironmentVariableA("INKEYS_SETTING_POPUP_ONLY", popupFilter, 4) != 0;
	char warpFilter[4]{};
	const bool warpOnly=GetEnvironmentVariableA("INKEYS_FONT_WARP_ONLY",warpFilter,4)!=0;
	char focusedPages[32]{};
	if(fontPagesOnly || GetEnvironmentVariableA("INKEYS_FONT_PAGE_LOCALE",focusedPages,32))
	{
		CheckFreeTypeRealPages(checks,sources,fontDirectory);
		return checks.failures;
	}
	if (!popupOnly && !cursorOnly && !pptIdleOnly && !motionOnly && !warpOnly && !eraserOnly && !attentionOnly && designScope.Has(DesignScope::Part::Calibration)) CheckNotoFontCalibration(checks,sources,fontDirectory);
	if (designScope.part == DesignScope::Part::Calibration) return checks.failures;

	// 系统 DPI 100/125/150/200%，另覆盖系统 DPI × 用户倍率的组合。
	for (const float scale : { 1.0F, 1.25F, 1.5F, 2.0F, 1.875F, 3.0F, 4.0F })
	{
		if ((generalOnly || pptIdleOnly || cursorOnly || popupOnly) && scale != 1.0F && scale != 1.5F && scale != 1.875F) continue;
		if (motionOnly && scale != 1.0F && scale != 1.875F) continue;
		if (designScope.scale != 0 && scale != designScope.scale) continue;
		ImGuiSession session;
		Design::ConfigureFreeTypeAtlas(*ImGui::GetIO().Fonts);
		ClipboardProbe settingsClipboard;
		ImGui::GetStyle().FontScaleDpi = scale;
		ImGui::GetIO().DisplaySize = ImVec2(1440.0F * scale, 1000.0F * scale);
		std::array<ImFont*, 8> localeFonts{};
		bool loaded = true;
		for (std::size_t index = 0; index < localeFonts.size(); ++index)
		{
			auto config = Design::FreeTypeTextFontConfig(index>=4,Design::TextFontRole::Design,index>=4);
			localeFonts[index] = ImGui::GetIO().Fonts->AddFontFromMemoryTTF(
				sources[index].bytes.data(), static_cast<int>(sources[index].bytes.size()), Design::FontReferenceSize, &config);
			loaded &= localeFonts[index] != nullptr;
			// 与产品一致：主语言字形先占位，其余同字重的 SC/TC/JP/KR 仅补缺。
			for (std::size_t fallback = index % 2; fallback < localeFonts.size(); fallback += 2)
			{
				if (fallback == index) continue;
				config = Design::FreeTypeTextFontConfig(fallback>=4,Design::TextFontRole::Design,index>=4);
				config.MergeMode = true;
				loaded &= ImGui::GetIO().Fonts->AddFontFromMemoryTTF(sources[fallback].bytes.data(),
					static_cast<int>(sources[fallback].bytes.size()), Design::FontReferenceSize, &config) != nullptr;
			}
		}
		auto iconConfig = Design::IconFontConfig(scale);
		iconConfig.FontLoader = ImFontAtlasGetFontLoaderForStbTruetype();
		ImFont* icons = ImGui::GetIO().Fonts->AddFontFromMemoryTTF(sources.back().bytes.data(),
			static_cast<int>(sources.back().bytes.size()), Design::FontReferenceSize, &iconConfig);
		loaded &= icons != nullptr;
		std::array<ImFont*, 5> fonts{ localeFonts[0], localeFonts[1], localeFonts[2], localeFonts[3], icons };
		auto localeFontIndex = [](const Inkeys::Localization::Locale& locale) -> std::size_t
			{
				if (locale.regularFont == IDR_NOTO_JP_REGULAR) return 4;
				if (locale.regularFont == IDR_NOTO_KR_REGULAR) return 6;
				return locale.regularFont == IDR_TTF3 ? 2 : 0;
			};
		checks.Expect(loaded, "actual bundled font sources load into ImGui");
		if (!loaded) continue;
		ImGui::GetIO().FontDefault = fonts[0];
		ImFluent::SetFluentTextStyleFont(ImFluentTextStyle_BodyStrong, fonts[1], Design::BodyText.size);
		if(warpOnly) return checks.failures+RunSettingHomeWarpProbe(fonts[0],fonts[1],fonts.back());
		if (motionOnly)
		{
			char captureMotion[4]{};
			if (GetEnvironmentVariableA("INKEYS_SETTING_MOTION_SNAPSHOTS", captureMotion, 4))
				CheckPageMotionOffscreen(checks, sources, scale);
			CheckPageAndConditionalMotion(checks, fonts[0], fonts[1], fonts.back(), scale);
			if (scale == 1.0F)
			{
				// 额外覆盖非整数padding，避免先截断两侧padding而制造亚像素横向范围。
				ImGui::GetStyle().FontScaleDpi = 1.2F;
				CheckPageAndConditionalMotion(checks, fonts[0], fonts[1], fonts.back(), 1.2F);
				ImGui::GetStyle().FontScaleDpi = scale;
			}
			continue;
		}
		if (popupOnly)
		{
			CheckAutoSuggestBox(checks, fonts[0], fonts[1], fonts.back(), scale);
			CheckBelowComboPopup(checks, fonts[0], fonts[1], fonts.back(), scale);
			for (auto backdrop : { BackdropMode::Solid, BackdropMode::Acrylic })
				CheckComboBoxInteraction(checks, fonts[0], scale, backdrop);
			CheckDisabledComboRowItem(checks, scale);
			CheckDragScrolling(checks, fonts[0], fonts[1], scale);
			CheckDragSourceTouchHold(checks, fonts[0], fonts[1], scale);
			CheckCursorPageControls(checks, fonts[0], fonts[1], fonts.back(), scale);
			continue;
		}
		if (cursorOnly)
		{
			for (const auto& locale : Inkeys::Localization::Locales)
			{
				checks.Expect(LoadNavigationLabels(fontDirectory, locale.codeUtf8), "cursor tests load actual locale resources");
				const auto fontIndex = localeFontIndex(locale);
				CheckCursorPageControls(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], fonts.back(), scale);
				CheckEraserCursorCard(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], fonts.back(), scale);
			}
			continue;
		}
		if (pptIdleOnly)
		{
			for (const auto& locale : Inkeys::Localization::Locales)
			{
				checks.Expect(LoadNavigationLabels(fontDirectory, locale.codeUtf8), "PPT scope tests load actual locale resources");
				const auto fontIndex = localeFontIndex(locale);
				CheckPptIdleFadeScopes(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], fonts.back(), scale);
			}
			continue;
		}
		if (generalOnly)
		{
			for (const auto& locale : Inkeys::Localization::Locales)
			{
				checks.Expect(LoadNavigationLabels(fontDirectory, locale.codeUtf8), "general-only tests load actual language resources");
				const auto fontIndex = localeFontIndex(locale);
				CheckGeneralSections(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], fonts.back(), scale);
				CheckCanvasPanInertia(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], fonts.back(), scale, scale == 1.0F);
				CheckPptIdleFadeScopes(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], fonts.back(), scale);
			}
			checks.Expect(LoadNavigationLabels(fontDirectory), "storage page loads the default language fixture");
			CheckStoragePage(checks, fonts[0], fonts[1], fonts.back(), scale);
			CheckBelowComboPopup(checks,fonts[0],fonts[1],fonts.back(),scale);
			continue;
		}
		if (attentionOnly)
		{
			// 样张输出目录由环境变量给出；没有设置时不渲染、不写文件。
			wchar_t rowShots[MAX_PATH]{};
			if ((scale == 1.0F || scale == 1.5F) && GetEnvironmentVariableW(L"INKEYS_PLUGIN_ROW_SHOTS", rowShots, MAX_PATH) != 0)
				CapturePluginSettingRows(checks, sources, scale, rowShots);
			if (scale == 1.0F && rowShots[0] != L'\0') CapturePluginDetailPages(checks, sources, scale, rowShots);
			if (scale == 1.0F && rowShots[0] != L'\0') CapturePluginOverviewPages(checks, sources, scale, rowShots);
			CheckSettingAttentionRows(checks,fonts,scale);
			CheckDiagnosticCopyButtons(checks,fonts[0],fonts[1],scale);
			CheckInputRowWrappers(checks,fonts,scale);
			continue;
		}
		if (eraserOnly)
		{
			CheckSpeedEraserEntry(checks,fonts[0],fonts[1],fonts.back(),scale);
			for (const auto& locale : Inkeys::Localization::Locales)
			{
				checks.Expect(LoadNavigationLabels(fontDirectory, locale.codeUtf8), "speed eraser page loads actual localized resources");
				const auto fontIndex = localeFontIndex(locale);
				CheckSpeedEraserPage(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], fonts.back(), scale,
					scale == 1.0F || scale == 1.875F);
				CheckPalmEraserPage(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], fonts.back(), scale,
					scale == 1.0F || scale == 1.875F);
				CheckSpeedEraserDemoPage(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], fonts.back(), scale);
				CheckSmartDrawing(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], fonts.back(), scale);
				CheckEraserCursorCard(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], fonts.back(), scale);
			}
			if (scale == 1.0F || scale == 1.875F) CheckDrawingSubpageScroll(checks, fonts[0], fonts[1], fonts.back(), scale);
			continue;
		}
		if (copyOnly)
		{
			for (const auto& locale : Inkeys::Localization::Locales)
			{
				checks.Expect(LoadNavigationLabels(fontDirectory, locale.codeUtf8), "copy polish loads actual localized resources");
				const auto fontIndex = localeFontIndex(locale);
				CheckCopyAndCardPolish(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], scale);
				CheckHomeFeedbackContent(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], fonts.back(), scale);
			}
			continue;
		}
		using Part = DesignScope::Part;
		// 真正 DX11 backend 必须在 CPU 测试写入模拟 TexID 之前创建和销毁纹理。
		if (scale==1.0F && designScope.Has(Part::HomeWarp)) checks.failures+=RunSettingHomeWarpProbe(fonts[0],fonts[1],fonts.back());
		if (designScope.part == Part::HomeWarp) return checks.failures;
		if (designScope.part == Part::Visual)
		{
			CheckPageVisuals(checks, fonts, fontDirectory, scale);
			return checks.failures;
		}
		if (designScope.part == Part::HomeWarpBenchmark) return checks.failures + RunSettingHomeWarpBenchmark(fonts[0], fonts[1], fonts.back());
		if (designScope.Has(Part::Base))
		{
			ImGui::NewFrame();
			ImGui::SetNextWindowPos(ImVec2(0.0F, 0.0F));
			ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
			ImGui::Begin("##setting-cpu-tests", nullptr,
				ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings
				| ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollWithMouse);
			for (std::size_t index = 0; index < fonts.size() - 1; ++index)
			{
				for (const auto metrics : { Design::CaptionText, Design::BodyText,
					Design::TitleText, Design::ControlText })
					CheckGlyphs(checks, fonts[index], sources[index].name, metrics, scale);
				CheckTextRendering(checks, fonts[index], scale);
			}
			CheckMeasuredRows(checks, fonts[0], scale);
			CheckNativeControls(checks, fonts[0], fonts.back(), scale);
			CheckSidebarIconSet(checks, fonts.back(), scale);
			CheckAppearanceIconSet(checks, fonts.back());
			CheckSettingRows(checks, fonts[0], fonts.back(), scale);
			CheckControlTypography(checks, fonts[0], scale);
			CheckButtonGroupGeometry(checks);
			CheckCompositeContainers(checks, scale, false);
			ImGui::End();
			ImGui::Render();
			CheckDrawData(checks);

			// AutoResizeY 的详情和卡片先完成一帧测量，再检查真实可见内容。
			ImGui::NewFrame();
			ImGui::SetNextWindowPos(ImVec2(0.0F, 0.0F));
			ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
			ImGui::Begin("##setting-cpu-tests", nullptr,
				ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings
				| ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollWithMouse);
			CheckCompositeContainers(checks, scale, true);
			CheckScrollbars(checks, scale);
			CheckThemeSwitching(checks, fonts[0], scale);
			ImGui::End();
			ImGui::Render();
			CheckDrawData(checks);
			CheckAutoSuggestBox(checks, fonts[0], fonts[1], fonts.back(), scale);
			for (auto backdrop : { BackdropMode::Solid, BackdropMode::Acrylic })
				CheckComboBoxInteraction(checks, fonts[0], scale, backdrop);
			CheckDisabledComboRowItem(checks, scale);
			CheckDrawData(checks);
			CheckMultilineRowAnimations(checks, fonts, fontDirectory, scale);
			CheckSettingAttentionRows(checks,fonts,scale);
			CheckNavigationScrolling(checks, fonts[0], fonts.back(), scale);
			CheckEdidCard(checks, fonts[0], fonts[1], scale);
			CheckHomeBrandDesign(checks, fonts, fontDirectory, scale);
			if (scale==1.0F || scale==1.875F) CheckHomeMotion(checks,fonts[0],fonts[1],fonts.back(),scale);
			if (scale==1.0F || scale==1.875F) CheckPageAndConditionalMotion(checks,fonts[0],fonts[1],fonts.back(),scale);
		}
		if ((scale == 1.0F || scale == 1.5F || scale == 1.875F) && designScope.Has(Part::Locale))
		{
			for (const auto& locale : Inkeys::Localization::Locales)
			{
				if (designScope.locale >= 0 && &locale != &Inkeys::Localization::Locales[designScope.locale]) continue;
				checks.Expect(LoadNavigationLabels(fontDirectory, locale.codeUtf8), "reorganized settings load actual language resources");
				const auto fontIndex = localeFontIndex(locale);
				CheckLocaleTextAndSelector(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], fonts.back(), scale,
					static_cast<int>(&locale - Inkeys::Localization::Locales.data()));
				if (std::strcmp(locale.codeUtf8, "vi-VN") == 0)
					CheckVietnameseCaptionClipping(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], fonts.back(), scale);
				CheckLocalizedComponentAndPluginRows(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], fonts.back(), scale);
				CheckCursorPageControls(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], fonts.back(), scale);
				CheckGeneralSections(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], fonts.back(), scale);
				CheckCanvasPanInertia(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], fonts.back(), scale, scale == 1.0F);
				CheckPptIdleFadeScopes(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], fonts.back(), scale);
				CheckSpeedEraserPage(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], fonts.back(), scale, scale == 1.0F);
				CheckPalmEraserPage(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], fonts.back(), scale, scale == 1.0F);
				CheckSpeedEraserDemoPage(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], fonts.back(), scale);
				CheckSmartDrawing(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], fonts.back(), scale);
				CheckVersionOverview(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], fonts.back(), scale);
				CheckCicdAndSponsorContent(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], fonts.back(), scale);
				CheckHomeFeedbackContent(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], fonts.back(), scale);
				CheckCopyAndCardPolish(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], scale);
				CheckPerformanceDashboard(checks, localeFonts[fontIndex], localeFonts[fontIndex + 1], fonts.back(), scale);
			}
			checks.Expect(LoadNavigationLabels(fontDirectory), "reorganized settings restore default language fixtures");
		}
		if (!designScope.Has(Part::Pages)) continue;
		if (scale == 1.0F || scale == 1.5F || scale == 1.875F)
		{
			CheckBelowComboPopup(checks, fonts[0], fonts[1], fonts.back(), scale);
			CheckCompactedSettingPages(checks, fonts[0], fonts[1], fonts.back(), scale);
			CheckDrawingSubpageScroll(checks, fonts[0], fonts[1], fonts.back(), scale);
			CheckStoragePage(checks, fonts[0], fonts[1], fonts.back(), scale);
			CheckNavigationTree(checks);
			CheckHierarchicalNavigation(checks, fonts[0], fonts[1], fonts.back(), scale);
			CheckDragScrolling(checks, fonts[0], fonts[1], scale);
			CheckDragSourceTouchHold(checks, fonts[0], fonts[1], scale);
			CheckHomeScrollFollowup(checks, fonts[0], fonts[1], scale);
		}
		if (scale == 1.0F || scale == 1.875F) { CheckAnimatedColors(checks, fonts[0], scale); CheckAnimatedColorEndpoints(checks, fonts[0], scale); }
		// 放在本档缩放的最后：见函数说明。
		CheckInputRowWrappers(checks,fonts,scale);
	}
	return checks.failures;
}

namespace
{
	int RunDesignScope(DesignScope scope)
	{
		designScope = scope;
		return RunSettingDesignTests();
	}

	// 每个缩放档、每种语言各登记一个用例；增加语言时自动跟随，不需要改这里。
	const bool designRegistered = []
		{
			using Part = DesignScope::Part;
			using Inkeys::Testing::Suite;
			const std::string tags = "[warp][setting][design]";
			Suite("design-calibration", tags, [] { return RunDesignScope({ Part::Calibration }); });
			Suite("design-home-warp", tags, [] { return RunDesignScope({ Part::HomeWarp, 1.0F }); });
			Suite("home-warp-benchmark", tags + "[bench]", [] { return RunDesignScope({ Part::HomeWarpBenchmark, 1.0F }); });
			for (const float scale : { 1.0F, 1.5F, 2.0F })
				Suite("visual-pages-" + std::to_string(static_cast<int>(scale * 100)), tags + "[visual][alone]",
					[scale] { return RunDesignScope({ Part::Visual, scale }); });
			for (const float scale : { 1.0F, 1.25F, 1.5F, 2.0F, 1.875F, 3.0F, 4.0F })
			{
				const std::string percent = std::to_string(static_cast<int>(scale * 1000 + .5F) / 10);
				Suite("design-base-" + percent, tags, [scale] { return RunDesignScope({ Part::Base, scale }); });
				Suite("design-pages-" + percent, tags, [scale] { return RunDesignScope({ Part::Pages, scale }); });
			}
			for (int index = 0; index < static_cast<int>(Inkeys::Localization::Locales.size()); ++index)
				Suite(std::string("design-locale-") + Inkeys::Localization::Locales[index].codeUtf8, tags + "[i18n]",
					[index] { return RunDesignScope({ Part::Locale, 0, index }); });
			return true;
		}();
}

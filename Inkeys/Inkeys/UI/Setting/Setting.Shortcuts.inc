	// 按行动和稳定目标组织列表。文案和主栏位置都不参与匹配。
	namespace ShortcutPage
	{
		using Keys::Action;
		using Keys::Binding;
		const auto& labels = I18nKey.SettingsUI.HotKey;
		const auto& buttons = I18nKey.UI.Bar.MainButtons;
		const auto& shapes = I18nKey.UI.Bar.GeometryAttributes;

		std::string ActionName(const Binding& item, const ShortcutDraft& draft)
		{
			const char* names[]{ labels.RoundTrip, buttons.SelectLabel, buttons.ClickThroughLabel,
				labels.PenAction, labels.EraseAction, labels.SwapAction, labels.ShapeAction,
				buttons.SoftPenLabel, buttons.HardPenLabel, buttons.HighlighterLabel, buttons.LaserLabel,
				labels.UndoAction, labels.RedoYN, labels.ClearEmpty, labels.ClearOnly, labels.FreezeN };
			static_assert(std::size(names) == static_cast<size_t>(Action::ShapePreset));
			if (item.action < Action::ShapePreset) return IA(names[static_cast<size_t>(item.action)]);
			switch (item.action)
			{
			case Action::HoldEraser: return IA(labels.HeldEraser);
			case Action::HoldPen: return IA(labels.HeldPen);
			case Action::HoldLaser: return IA(labels.HeldLaser);
			case Action::Navigate: return IA(labels.Navigation);
			case Action::ShapePreset:
			{
				const char* preset[]{ shapes.StraightLineLabel, shapes.ArrowLabel, shapes.RectangleLabel,
					shapes.CircleLabel, shapes.EllipseLabel, shapes.TriangleLabel, shapes.ParallelogramLabel,
					shapes.RhombusLabel, shapes.TrapezoidLabel, shapes.RegularPolygonLabel, shapes.PolygonLabel,
					shapes.PolylineLabel, shapes.ArcLabel, shapes.SectorLabel, shapes.CuboidLabel, shapes.CubeLabel,
					shapes.CylinderLabel, shapes.ConeLabel, shapes.PrismLabel, shapes.PyramidLabel };
				static_assert(std::size(preset) == Keys::ShapeIds.size());
				for (size_t i = 0; i < std::size(preset); ++i)
					if (Keys::ShapeId(i) == item.target) return IA(preset[i]);
				break;
			}
			case Action::Component:
				for (const auto& entry : draft.components)
					if (entry.id == item.target)
					{
						const bool duplicate = std::any_of(draft.components.begin(), draft.components.end(),
							[&](const auto& other) { return other.id != entry.id && other.name == entry.name; });
						return duplicate ? entry.name + " (" + entry.id + ")" : entry.name;
					}
				break;
			default: break;
			}
			return item.target;
		}

		std::string DeviceNames(std::uint8_t mask)
		{
			const auto& d = I18nKey.SettingsUI.Draw.General.LiveTaper;
			std::string names;
			if (mask & Keys::Mouse) names = IA(d.Mouse);
			if (mask & Keys::Touch) names += (names.empty() ? "" : " / ") + IA(d.Touch);
			if (mask & Keys::Pen) names += (names.empty() ? "" : " / ") + IA(d.Pen);
			return names;
		}

		std::vector<std::string> PenNames()
		{
			return { IA(labels.RecentPen), IA(buttons.SoftPenLabel), IA(buttons.HardPenLabel), IA(buttons.HighlighterLabel) };
		}

		std::string Scope(const Binding& item)
		{
			if (!Keys::IsHold(item.action)) return IA(item.global ? labels.Global : labels.Local);
			auto scope = DeviceNames(item.devices);
			if (item.action == Action::HoldPen) scope += " · " + PenNames()[static_cast<size_t>(item.pen)];
			return scope;
		}

		std::string Effect(const Binding& item)
		{
			if (Keys::IsHold(item.action)) return IA(labels.HoldTab);
			return IA(item.action == Action::ToggleAnnotation || item.action == Action::ToggleEraser ||
				item.action == Action::Freeze ? labels.Toggle : labels.Press);
		}

		std::string KeyName(Keys::Trigger t)
		{
			if (t.source == Keys::Source::Pen) return IA(labels.PenButton) + " " + std::to_string(t.key);
			if (t.source == Keys::Source::Mouse)
				return t.key == VK_RBUTTON ? IA(labels.RightMouse) :
					IA(labels.MouseAux) + " " + std::to_string(t.key - VK_XBUTTON1 + 1);
			if ((t.key >= 'A' && t.key <= 'Z') || (t.key >= '0' && t.key <= '9'))
				return std::string(1, static_cast<char>(t.key));
			if (t.key == VK_DELETE) return "Delete";
			if (t.key >= VK_NUMPAD0 && t.key <= VK_NUMPAD9) return "Num " + std::to_string(t.key - VK_NUMPAD0);
			const auto scan = MapVirtualKeyW(t.key, MAPVK_VK_TO_VSC_EX);
			wchar_t name[100]{};
			const auto code = ((scan & 255) << 16) | ((scan & 0xff00) == 0xe000 ? 1u << 24 : 0);
			if (scan && GetKeyNameTextW(static_cast<LONG>(code), name, 100)) return utf16ToUtf8(name);
			return std::format("VK {:02X}", t.key);
		}

		// 标题和键帽先在同一条轨道上排版，超过可用宽度才换行；展开器按实际行高留位。
		struct Summary
		{
			struct Part
			{
				std::string text;
				float x, y, width, height;
				ImU32 color;
				bool cap;
				ImFluentTextStyle role;
			};
			float width, x = 0, y = 0, line = 0;
			std::vector<Part> parts;

			void Add(std::string text, ImU32 color, bool cap = false, float gap = 6, ImFluentTextStyle role = ImFluentTextStyle_Caption)
			{
				const float pad = cap ? Pixels(6) : 0;
				const float w = (std::min)(width, TextWidth(text.c_str(), role) + pad * 2);
				const float h = TextHeight(text.c_str(), (std::max)(1.0F, w - pad * 2), role);
				if (x > 0 && x + Pixels(gap) + w > width) { x = 0; y += line + Pixels(5); line = 0; }
				if (x > 0) x += Pixels(gap);
				parts.push_back({ std::move(text), x, y, w, h, color, cap, role });
				x += w;
				line = (std::max)(line, (std::max)(Pixels(24), h + Pixels(6)));
			}

			void KeysFor(const Keys::Trigger& t, ImU32 color)
			{
				bool first = true;
				auto key = [&](std::string value)
				{
					if (!first) Add("+", TextSecondary, false, 4);
					Add(std::move(value), color, true, first ? 18.0F : 4.0F);
					first = false;
				};
				if (t.modifiers & MOD_CONTROL) key("Ctrl");
				if (t.modifiers & MOD_ALT) key("Alt");
				if (t.modifiers & MOD_SHIFT) key("Shift");
				if (t.modifiers & MOD_WIN) key("Win");
				key(KeyName(t));
			}

			float Height() const { return y + line; }
			void Draw(ImVec2 origin, ImDrawList* draw) const
			{
				for (const auto& part : parts)
				{
					const ImVec2 start(origin.x + part.x, origin.y + part.y);
					if (part.cap)
					{
						const ImVec2 end(start.x + part.width, start.y + part.height + Pixels(6));
						draw->AddRectFilled(start, end, GetPalette().cardSecondary, Pixels(4));
						draw->AddRect(start, end, Stroke, Pixels(4));
					}
					const float pad = part.cap ? Pixels(6) : 0;
					TextAt(part.text.c_str(), { start.x + pad, start.y + Pixels(3) },
						(std::max)(1.0F, part.width - 2 * pad), part.role, part.color);
				}
			}
			void Show() const
			{
				Draw(ImGui::GetCursorScreenPos(), ImGui::GetWindowDrawList());
				ImGui::Dummy({ width, Height() });
			}
		};

		bool Missing(const ShortcutDraft& draft, const Binding& item)
		{
			return item.action == Action::Component && std::none_of(draft.components.begin(), draft.components.end(),
				[&](const auto& c) { return c.id == item.target && c.enabled; });
		}

		void Describe(Summary& row, const ShortcutDraft& draft, const Binding& item, bool full)
		{
			const bool unavailable = Missing(draft, item);
			row.KeysFor(item.trigger, item.enabled && !unavailable ? TextPrimary : TextSecondary);
			if (full) row.Add(Effect(item), TextSecondary);
			row.Add(Scope(item), TextSecondary);
			if (!item.enabled) row.Add(IA(I18nKey.SettingsUI.PlugIn.ThirdParty.State.Disabled), TextSecondary);
			if (unavailable) row.Add(IA(labels.Unavailable), GetPalette().criticalText);
			else for (const auto& [id, message] : draft.errors)
				if (id == item.id) row.Add(message, GetPalette().criticalText);
		}

		void Group(ShortcutDraft& draft, GeneralEvents& events, Action action, const std::string& target = {})
		{
			Binding initial;
			initial.action = action;
			initial.target = target;
			initial.global = action == Action::ToggleAnnotation;
			if (Keys::IsHold(action)) initial.devices = Keys::Mouse | Keys::Touch | Keys::Pen;
			auto matches = [&](const Binding& b) { return b.action == action && b.target == target; };
			const auto start = ImGui::GetCursorScreenPos();
			Summary summary{ (std::max)(Pixels(32), ImGui::GetContentRegionAvail().x - Pixels(64)) };
			summary.Add(ActionName(initial, draft), TextPrimary, false, 0, ImFluentTextStyle_Body);
			bool empty = true;
			for (const auto& b : draft.config.bindings)
				if (matches(b))
				{
					Describe(summary, draft, b, false);
					empty = false;
				}
			if (empty) summary.Add(IA(labels.NoKey), TextSecondary, false, 18);

			ImGui::PushID(static_cast<int>(action));
			ImGui::PushID(target.c_str());
			auto& height = ImFluent::GetStyle().ControlHeight;
			const float standard = height;
			height = summary.Height() / Pixels(1) + 20;
			Details("shortcut-group", "", [&]
			{
				height = standard;
				for (const auto& b : draft.config.bindings)
				{
					if (!matches(b)) continue;
					ImGui::PushID(std::to_string(b.id).c_str());
					const auto edit = IA(labels.EditKey), remove = IA(labels.RemoveKey);
					const float controls = Pixels(ButtonWidth(edit.c_str()) + ButtonWidth(remove.c_str()) + 76);
					const float available = ImGui::GetContentRegionAvail().x;
					const bool stack = available < controls + Pixels(190);
					Summary row{ stack ? available : available - controls };
					Describe(row, draft, b, true);
					row.Show();
					if (!stack) ImGui::SameLine(0, Pixels(8));
					bool enabled = b.enabled;
					if (ToggleSwitch("##enabled", &enabled))
					{
						auto change = b;
						change.enabled = enabled;
						if (enabled && (!Keys::Valid(change, draft.config.navigation) || !Keys::Conflicts(draft.config, change).empty()))
							draft.Edit(change, false);
						else
						{
							events.shortcutsChanged = draft.config;
							Keys::Replace(*events.shortcutsChanged, change);
						}
					}
					ImGui::SameLine();
					if (Button(edit.c_str())) draft.Edit(b, false);
					ImGui::SameLine();
					if (Button(remove.c_str()))
					{
						events.shortcutsChanged = draft.config;
						std::erase_if(events.shortcutsChanged->bindings, [&](const auto& old) { return old.id == b.id; });
					}
					ImGui::PopID();
					ImGui::Separator();
				}
				if (!Missing(draft, initial) && Button(IA(labels.AddKey).c_str())) draft.Edit(initial, true);
			});
			height = standard;
			if (ImGui::IsRectVisible(start, { start.x + summary.width + Pixels(64), start.y + summary.Height() + Pixels(20) }))
				summary.Draw({ start.x + Pixels(14), start.y + Pixels(10) }, ImGui::GetWindowDrawList());
			ImGui::PopID();
			ImGui::PopID();
		}

		void EditScope(Binding& item)
		{
			if (!Keys::IsHold(item.action))
			{
				int selected = item.global ? 1 : 0;
				ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
				if (ComboBox("##scope", &selected, { IA(labels.Local), IA(labels.Global) })) item.global = selected == 1;
				return;
			}
			Text(IA(labels.Devices).c_str());
			const bool right = item.trigger.source == Keys::Source::Mouse && item.trigger.key == VK_RBUTTON;
			ImGui::BeginDisabled(right && item.action == Action::HoldEraser);
			for (auto mask : { Keys::Mouse, Keys::Touch, Keys::Pen })
			{
				const auto name = DeviceNames(mask);
				if (mask != Keys::Mouse && ImGui::GetContentRegionAvail().x >
					ImGui::GetItemRectMax().x - ImGui::GetCursorScreenPos().x + Pixels(56) + ControlTextWidth(name.c_str()))
					ImGui::SameLine();
				bool checked = (item.devices & mask) != 0;
				if (Checkbox(name.c_str(), &checked)) item.devices ^= mask;
			}
			ImGui::EndDisabled();
			if (item.action == Action::HoldPen)
			{
				int pen = static_cast<int>(item.pen);
				ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
				if (ComboBox("##pen-kind", &pen, PenNames())) item.pen = static_cast<Keys::PenKind>(pen);
			}
		}

		void Dialog(ShortcutDraft& draft, GeneralEvents& events)
		{
			auto& editor = draft.editor;
			constexpr auto popup = "##shortcut-editor";
			if (!editor.open && !ImGui::IsPopupOpen(popup)) return;
			if (editor.open && !ImGui::IsPopupOpen(popup)) ImGui::OpenPopup(popup);
			const auto viewport = ImGui::GetMainViewport();
			const auto width = (std::min)(Pixels(520), viewport->WorkSize.x - Pixels(24));
			ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Always, { .5F, .5F });
			ImGui::SetNextWindowSizeConstraints({ width, 0 }, { width, viewport->WorkSize.y - Pixels(24) });
			ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { Pixels(22), Pixels(20) });
			ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, Pixels(10));
			ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, { Pixels(10), Pixels(10) });
			ImGui::PushStyleColor(ImGuiCol_PopupBg, GetPalette().pageSurface);
			// 自行提交按钮，避免 Enter / Esc 同时完成录入和对话框默认动作。
			const bool visible = BeginScrollPopupModal(popup, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize
				| ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings);
			if (visible && editor.open)
			{
				auto& item = editor.item;
				const bool navigation = item.action == Action::Navigate;
				Text(ActionName(item, draft).c_str(), ImFluentTextStyle_BodyStrong);
				if (!navigation)
				{
					Text(Effect(item).c_str(), ImFluentTextStyle_Caption, TextSecondary);
					const char* hint = item.action == Action::ClearOrSelect ? labels.ClearHint :
						item.action == Action::Clear ? labels.KeepHint : item.action == Action::ToggleAnnotation ? labels.ToggleAnnotationE :
						item.action == Action::Freeze ? labels.FreezeNote : nullptr;
					if (hint) Text(IA(hint).c_str(), ImFluentTextStyle_Caption, TextSecondary);
					if (item.trigger.key)
					{
						Summary keys{ ImGui::GetContentRegionAvail().x };
						keys.KeysFor(item.trigger, TextPrimary);
						keys.Show();
					}
					if (editor.capturing) Text(IA(labels.Listen).c_str(), ImFluentTextStyle_Body, Accent);
					else if (Button(IA(labels.CaptureKey).c_str())) editor.capturing = true;
					EditScope(item);
				}
				const bool reserved = !navigation && draft.config.navigation && Keys::Reserved(item.trigger);
				const bool valid = navigation || (!reserved && Keys::Valid(item, draft.config.navigation));
				if (!valid && item.trigger.key && !editor.capturing)
				{
					auto local = item;
					local.global = false;
					Text(IA(reserved ? labels.Reserved : item.global && Keys::Valid(local, false) ? labels.GlobalRule :
						labels.InvalidKey).c_str(), ImFluentTextStyle_Caption, GetPalette().criticalText);
				}
				const auto conflicts = Keys::Conflicts(draft.config, item);
				bool replacing = false;
				for (const auto& old : draft.config.bindings)
				{
					if (!valid || editor.capturing) break;
					if (navigation ? !draft.NavigationConflict(old) :
						std::find(conflicts.begin(), conflicts.end(), old.id) == conflicts.end()) continue;
					if (!replacing)
					{
						ImGui::Separator();
						Text(IA(navigation ? labels.DisableKeys : labels.Conflict).c_str(), ImFluentTextStyle_Body, GetPalette().criticalText);
						replacing = true;
					}
					Summary row{ ImGui::GetContentRegionAvail().x };
					row.Add(ActionName(old, draft), TextPrimary);
					Describe(row, draft, old, true);
					row.Show();
					if (Keys::IsHold(item.action) && Keys::IsHold(old.action))
					{
						auto detail = IA(labels.ReplaceKey) + " · " + DeviceNames(old.devices & item.devices);
						if (const auto kept = static_cast<std::uint8_t>(old.devices & ~item.devices))
							detail += "     " + IA(labels.Retained) + " · " + DeviceNames(kept) + " · " + ActionName(old, draft);
						Text(detail.c_str(), ImFluentTextStyle_Caption, TextSecondary);
					}
				}
				ImGui::Separator();
				ImGui::BeginDisabled(!valid || editor.capturing);
				if (AccentButton(IA(replacing && !navigation ? labels.ReplaceKey : labels.SaveKey).c_str()))
				{
					events.shortcutsChanged = navigation ? draft.WithNavigation(true) : draft.config;
					if (!navigation) Keys::Replace(*events.shortcutsChanged, item);
					editor = {};
				}
				ImGui::EndDisabled();
				ImGui::SameLine();
				if (Button(IA(I18nKey.Dialogs.Common.Cancel).c_str())) editor = {};
			}
			if (visible)
			{
				if (!editor.open) ImGui::CloseCurrentPopup();
				ImGui::EndPopup();
			}
			ImGui::PopStyleColor();
			ImGui::PopStyleVar(3);
		}

		void Components(ShortcutDraft& draft, GeneralEvents& events)
		{
			// 已注销的组件仍按原标识保留一组，避免同名组件接管旧记录。
			std::vector<std::pair<std::string, std::vector<std::string>>> categories;
			auto append = [&](const std::string& category, const std::string& target)
			{
				for (auto& [name, ids] : categories)
					if (name == category) { ids.push_back(target); return; }
				categories.push_back({ category, { target } });
			};
			for (const auto& component : draft.components)
				if (component.enabled)
					append(component.category.empty() ? IA(I18nKey.SettingsUI.Component.N) : component.category, component.id);
			std::vector<std::string> missing;
			for (const auto& b : draft.config.bindings)
				if (Missing(draft, b) && std::find(missing.begin(), missing.end(), b.target) == missing.end())
				{
					missing.push_back(b.target);
					append(IA(labels.Unavailable), b.target);
				}
			for (const auto& [name, ids] : categories)
			{
				SectionHeader(name.c_str());
				for (const auto& id : ids) Group(draft, events, Action::Component, id);
			}
		}

		void Render(ShortcutDraft& draft, GeneralEvents& events)
		{
			TabStrip("shortcut-tabs", { IA(labels.N), IA(labels.HoldTab) }, draft.tab);
			if (draft.saveFailed) Notice("shortcut-save", IA(labels.SaveFailure).c_str(), "", ImFluentInfoSeverity_Critical);
			if (!draft.service.empty()) Notice("shortcut-service", draft.service.c_str(), "", ImFluentInfoSeverity_Warning);
			if (draft.tab == 0)
			{
				bool navigation = draft.config.navigation;
				if (ToggleRow("shortcut-navigation", IA(labels.Navigation).c_str(), IA(labels.NavigationNote).c_str(), "\uf4b8", navigation))
				{
					if (navigation && std::any_of(draft.config.bindings.begin(), draft.config.bindings.end(),
						[&](const auto& b) { return draft.NavigationConflict(b); }))
						draft.Edit({ .action = Action::Navigate }, false);
					else events.shortcutsChanged = draft.WithNavigation(navigation);
				}
				SectionHeader(IA(labels.NameMode).c_str());
				for (auto a : { Action::ToggleAnnotation, Action::Select, Action::PassThrough }) Group(draft, events, a);
				SectionHeader(IA(labels.NameTools).c_str());
				for (auto a : { Action::Pen, Action::Eraser, Action::ToggleEraser, Action::Shape, Action::SoftPen,
					Action::HardPen, Action::Highlighter, Action::Laser }) Group(draft, events, a);
				SectionHeader(IA(I18nKey.SettingsUI.DebugSoftware.CanvasSection).c_str());
				for (auto a : { Action::Undo, Action::Redo, Action::ClearOrSelect, Action::Clear, Action::Freeze }) Group(draft, events, a);
				for (size_t i = 0; i < Keys::ShapeIds.size(); ++i)
				{
					if (i == 0 || i == 14) SectionHeader(IA(i == 0 ? shapes.CategoryRegularLabel : shapes.CategorySolidLabel).c_str());
					Group(draft, events, Action::ShapePreset, std::string(Keys::ShapeId(i)));
				}
				Components(draft, events);
			}
			else
			{
				Notice("shortcut-device-note", IA(labels.HoldTab).c_str(), IA(labels.DeviceNote).c_str(), ImFluentInfoSeverity_Informational);
				for (auto a : { Action::HoldEraser, Action::HoldPen, Action::HoldLaser }) Group(draft, events, a);
			}
			Dialog(draft, events);
		}
	}

// 主栏交互线程在旧手势退栈、快捷键归属和画布身份复核后调用。
namespace Inkeys::Input::Bindings
{
	namespace
	{
		using Mode = StateModeSelectEnum;
		using Preset = draw3::shapes::PresetKind;

		// 只按绑定的稳定 ID 解析，和用户重排后的面板、分组及可见序号无关。
		constexpr std::optional<Preset> ShortcutPreset(std::string_view target)
		{
			constexpr std::array presets{
				Preset::Line, Preset::Arrow, Preset::Rectangle, Preset::Circle, Preset::Ellipse,
				Preset::Triangle, Preset::Parallelogram, Preset::Rhombus, Preset::Trapezoid,
				Preset::RegularPolygon, Preset::Polygon, Preset::Polyline, Preset::Arc, Preset::Sector,
				Preset::Cuboid, Preset::Cube, Preset::Cylinder, Preset::Cone, Preset::Prism, Preset::Pyramid
			};
			static_assert(presets.size() == ShapeIds.size());
			for (std::size_t i = 0; i < presets.size(); ++i)
				if (ShapeId(i) == target) return presets[i];
			return std::nullopt;
		}

		static_assert(ShortcutPreset("regular-polygon") == Preset::RegularPolygon);
		static_assert(ShortcutPreset("pyramid") == Preset::Pyramid);
		static_assert(!ShortcutPreset("angle") && !ShortcutPreset(""));

		// 插件清单禁止使用 Component 首段。按注册原型取回调，无须布局里有按钮副本。
		bool BuiltInComponent(const BarButtonRegistrationClass& entry)
		{
			return entry.zone == BarButtonLayoutZoneEnum::Extension &&
				entry.kind == BarButtonRegistrationKindEnum::EntityButton && entry.id.starts_with("Component.") &&
				entry.button && entry.button->clickFunc;
		}

		std::shared_ptr<BarUISetClass> ShortcutWhiteboard()
		{
			std::lock_guard lock(hostedRegistrationMutex);
			for (auto it = hostedRegistrations.rbegin(); it != hostedRegistrations.rend(); ++it)
			{
				const auto registration = it->lock();
				if (!registration) continue;
				// 主栏由注册对象持有，离开注册锁后仍须保留其生命周期。
				if (auto* owner = registration->NavigationOwner())
					return std::shared_ptr<BarUISetClass>(registration, owner);
			}
			return {};
		}

		void ExecuteComponent(const std::string& id, bool whiteboard)
		{
			if (id.empty() || Plugin::GlobalPolicyCenter().DeniedBarButtons()->contains(id)) return;
			// 插件目录在锁内复核注册和启用状态，再交给插件运行时，避免停放的桌面主栏误报环境。
			if (!id.starts_with("Component."))
			{
				(void)Plugin::GlobalBarCatalog().Click(id,
					whiteboard ? Plugin::BarEnvironmentWhiteboard : Plugin::BarEnvironmentDesktop);
				return;
			}
			const auto board = whiteboard ? ShortcutWhiteboard() : std::shared_ptr<BarUISetClass>{};
			if (whiteboard && !board) return;
			auto& owner = board ? *board : DesktopBarInstance();
			BarButtonRegistrationClass entry;
			if (!owner.barButtonSet.TryGetRegistration(id, entry) || !BuiltInComponent(entry)) return;
			// 和按钮共用执行门禁及所属主栏的业务队列。快捷键没有指针接触凭据。
			(void)owner.DispatchButtonAction(*entry.button);
		}

		bool SelectPreset(std::string_view target, const StateModeVersionedSnapshot& before)
		{
			const auto preset = ShortcutPreset(target);
			if (!preset) return false;
			auto revision = before.revision;
			if (before.state.StateModeSelect != Mode::IdtShape)
			{
				if (!ChangeStateModeToShape()) return false;
				// 进入形状只增加一次修订。期间若有人改了工具，不能借新修订覆盖它。
				++revision;
			}
			const bool changed = SetShapeToolPresetIfRevision(*preset, revision);
			return changed || before.state.StateModeSelect != Mode::IdtShape;
		}

		struct EraserReturn
		{
			WorkspaceScene workspace;
			std::uint64_t revision;
			Mode tool;

			constexpr Mode Resolve(WorkspaceScene current, std::uint64_t currentRevision) const
			{
				return current == workspace && currentRevision == revision ? tool : Mode::IdtPen;
			}
		};

		static_assert([] {
			constexpr EraserReturn fromShape{ WorkspaceScene::Desktop, 5, Mode::IdtShape };
			return fromShape.Resolve(WorkspaceScene::Desktop, 5) == Mode::IdtShape &&
				fromShape.Resolve(WorkspaceScene::Desktop, 6) == Mode::IdtPen &&
				fromShape.Resolve(WorkspaceScene::Whiteboard, 5) == Mode::IdtPen;
		}());

		bool ToggleEraser(const StateModeVersionedSnapshot& before, WorkspaceScene workspace)
		{
			// 橡皮只切换顶层工具，IdtState 保留笔型、激光开关、图形及宽色。修订不变才可沿用这份记忆。
			static EraserReturn previous{ WorkspaceScene::Desktop, 0, Mode::IdtPen };
			if (before.state.StateModeSelect != Mode::IdtEraser)
			{
				if (!ChangeStateModeToEraser()) return false;
				previous = EraserReturn{ workspace, before.revision + 1, before.state.StateModeSelect };
				return true;
			}
			switch (previous.Resolve(workspace, before.revision))
			{
			case Mode::IdtShape: return ChangeStateModeToShape();
			case Mode::IdtSelection:
				return ChangeStateModeForShortcutIfRevision(false, before.revision, UI::Freeze::Snapshot().revision);
			case Mode::IdtClickThrough: return ChangeStateModeToClickThrough();
			default: return ChangeStateModeToPen();
			}
		}
	}

	extern "C++" void RefreshComponents()
	{
		const auto denied = Plugin::GlobalPolicyCenter().DeniedBarButtons();
		std::vector<Component> components;
		for (const auto& entry : DesktopBarInstance().barButtonSet.GetExtensionRegistrations())
		{
			if (!BuiltInComponent(entry)) continue;
			components.push_back({ entry.id, utf16ToUtf8(entry.settingsName), utf16ToUtf8(entry.categoryName),
				!denied->contains(entry.id) });
		}
		const auto category = IA(I18nKey.SettingsUI.Component.PluginSection);
		for (const auto& entry : Plugin::GlobalBarCatalog().Snapshot())
			components.push_back({ entry.id, utf16ToUtf8(entry.title), category,
				entry.enabled && !denied->contains(entry.id) });
		// PublishComponents 在目录锁内逐项比较，内容相同不会触发输入服务重新配置。
		PublishComponents(std::move(components));
	}

	extern "C++" void Execute(Action action, const std::string& target)
	{
		const auto scene = GetWorkspaceSceneSnapshot();
		// 白板最小化时已回到主工作区，仍允许操作桌面或放映。
		if (scene.pending || WhiteboardSwitching()) return;
		const bool whiteboard = scene.committed == WorkspaceScene::Whiteboard;
		if (whiteboard && (scene.minimized || scene.committedMinimized)) return;
		if (action == Action::Component)
		{
			ExecuteComponent(target, whiteboard);
			return;
		}

		const auto before = GetStateModeVersionedSnapshot();
		if (GetWorkspaceSceneSnapshot().revision != scene.revision ||
			StateModeTransitionRevision() != before.revision) return;
		bool changed = false;
		switch (action)
		{
		case Action::Select:
			if (before.state.StateModeSelect != Mode::IdtSelection)
				changed = ChangeStateModeToSelectionFromButton();
			break;
		case Action::PassThrough: changed = ChangeStateModeToClickThrough(); break;
		case Action::Pen: changed = ChangeStateModeToPen(); break;
		case Action::Eraser: changed = ChangeStateModeToEraser(); break;
		case Action::ToggleEraser: changed = ToggleEraser(before, scene.committed); break;
		case Action::Shape: changed = ChangeStateModeToShape(); break;
		case Action::SoftPen: changed = ChangeStateModeToPenTool(PenToolSelectionEnum::SoftPen); break;
		case Action::HardPen: changed = ChangeStateModeToPenTool(PenToolSelectionEnum::HardPen); break;
		case Action::Highlighter: changed = ChangeStateModeToPenTool(PenToolSelectionEnum::Highlighter); break;
		case Action::Laser: changed = ChangeStateModeToPenTool(PenToolSelectionEnum::Laser); break;
		case Action::ShapePreset: changed = SelectPreset(target, before); break;
		default: return;
		}
		if (!changed) return;
		if (whiteboard)
		{
			if (const auto board = ShortcutWhiteboard()) board->CollapseAuxiliaryPanels(true);
		}
		else DesktopBarInstance().CollapseAuxiliaryPanels(true);
		UI::Bar::RefreshToolState();
	}
}

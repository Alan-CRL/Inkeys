module;

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../../Helper/Ui3PresentationFixtureAuth.h"
#include "../../../IdtMain.h"

#include "../../../IdtI18n.h"
#include "../../../IdtI18nKeys.g.h"
// 历史遗留问题
#include "../../../IdtState.h"
#include "../../Drawing/Draw3/Draw3.Product.h"
#include "../../Drawing/Draw3/Draw3.ShapeInteraction.h"
#include "../../Drawing/Draw3/Draw3.HapticDiagnostics.h"
#include "../../Drawing/Draw3/Draw3.PresentationState.h"

#include "../../../IdtConfiguration.h"
#include "../../Window/Window.Legacy.hpp"
#include <optional>
#include "../../Input/UiTouchRouting.h"

#include <d2d1_1.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cmath>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

#include <cstdint>

module Inkeys.UI.Bar;
import :Button;
import :MainContent;

import :Main;
import :Layout;
import :Theme;
import Inkeys.UI.Bar.Metrics;
import Inkeys.UI.Bar.EraserAttributeLayout;

import Inkeys.Conv.Color;
import Inkeys.Other.Inputs;
import Inkeys.Conv.Text;
import Inkeys.Other.Config;
import Inkeys.UI.Bar.LayoutModel;
import Inkeys.UI.Bar.PanelLayoutModel;
import Inkeys.Business.ComponentActions;
import Inkeys.UI.Freeze;
import Inkeys.UI.Setting;
import Inkeys.Window;
import Inkeys.UI.UI3.PresentationProbe;
import Inkeys.UI.UI3.Material;
import Inkeys.UI.Bar.BottomDock;
import Inkeys.UI.Bar.WindowGeometry;
import Inkeys.UI.Bar.A2;
import Inkeys.UI.Bar.PresentationSource;
import Inkeys.Plugin.BarCatalog;
import Inkeys.Plugin.Policy;

using namespace Inkeys::UI::UI3;

using Inkeys::Business::BuiltInComponentAction;
using Inkeys::Business::ExecuteBuiltInComponentAction;
using Inkeys::UI::Bar::BarClearClickAction;
using Inkeys::UI::Bar::BarToggleChannel;
using Inkeys::UI::Bar::ResolveBarClearClickAction;
using Inkeys::UI::Bar::ResolveBarDrawButtonToggleDecision;

bool BarButtonClass::TransitionContent(
	const wstring& iconResourceName, const wstring& label, bool immediateLabel)
{
	// 先缩到新标签所需字号，再在透明中点换字；换回短标签前保留小字号。
	if (preset == BarButtonPresetEnum::Select || preset == BarButtonPresetEnum::Pierce)
	{
		compactMultilineLabel = label.find(L'\n') != wstring::npos;
		if (compactMultilineLabel && name.size.val > 9.0) name.size.SetDirect(9.0);
	}
	bool changed = false;
	// 立即模式（首次投影、换语言）图标也零时长切换，不经缩放中点。
	if (iconKind == ButtonIconKindEnum::Svg && !iconResourceName.empty())
		changed |= icon.TransitionToResource(L"UI", iconResourceName, immediateLabel ? std::optional<double>(0.0) : std::nullopt);
	// 跨字族切换不能在新字体下等待旧语言文字的淡出中点。
	changed |= immediateLabel ? name.SetStringImmediate(label) : name.TransitionToString(label);
	return changed;
}

void BarButtonSetClass::ExecuteClearClick(bool doubleClickContinuation)
{
	using Inkeys::Drawing::Draw3::Bridge::SceneActionScope;
	if (!owner_.CanExecuteInputAction("clear", doubleClickContinuation ? SceneActionScope::Page : SceneActionScope::Revision)) return;
	// 清空按钮不经过 DispatchButtonAction，按它自己的组件 ID 在这里查插件策略开关（“进入批注”不影响清空）。
	if (Inkeys::Plugin::GlobalPolicyCenter().DeniedBarButtons()->contains(Inkeys::BarButtonId::Clean)) return;
	if (!doubleClickContinuation)
	{
		clearAttemptedForDoubleClick = false;
		clearAcceptedForDoubleClick = false;
	}
	const bool selectionMode =
		GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtSelection;
	// 清空只针对墨迹：页面上只有激光轨迹时按空页处理，激光照常走完自己的留存与飘散。
	const BarClearClickAction action = ResolveBarClearClickAction(
		selectionMode, Inkeys::Drawing::Draw3::Bridge::ControlFactsFor(owner_.ReadSceneFacts()).hasContent,
		doubleClickContinuation, clearAttemptedForDoubleClick,
		clearAcceptedForDoubleClick);
	if (action == BarClearClickAction::EnterSelection)
	{
		clearAttemptedForDoubleClick = false;
		clearAcceptedForDoubleClick = false;
		if (!selectionMode) ChangeStateModeToSelection();
		return;
	}
	if (action != BarClearClickAction::PublishClear)
	{
		clearAttemptedForDoubleClick = false;
		clearAcceptedForDoubleClick = false;
		return;
	}

	const auto result = Inkeys::Drawing::Draw3::PublishProductCommand(
		Inkeys::Drawing::Draw3::Bridge::CommandType::Clear);
	// 只有已进入 Draw3 FIFO 的首次 Clear，才允许双击第二击直接进入选择。
	clearAttemptedForDoubleClick = true;
	clearAcceptedForDoubleClick =
		result == Inkeys::Drawing::Draw3::Bridge::CommandResult::Accepted;
}

bool BarButtonSetClass::RegisterButton(
	const std::string& id,
	BarButtonClass* button,
	bool allowMultiple,
	BarButtonLayoutZoneEnum zone,
	bool defaultUserVisible,
	const wstring& categoryName,
	const wstring& settingsName,
	bool closeMoreAfterAction)
{
	if (id.empty() || button == nullptr) return false;

	// 官方固定区必须 Inkeys. 前缀；扩展区必须为非 Inkeys. 的点分 ID。
	if (zone == BarButtonLayoutZoneEnum::FixedA1 || zone == BarButtonLayoutZoneEnum::FixedA2)
	{
		if (!Inkeys::IsOfficialBarButtonIdPrefix(id)) return false;
	}
	else if (!Inkeys::IsExtensionBarButtonId(id)
		&& !(zone == BarButtonLayoutZoneEnum::Extension
			&& id == Inkeys::BarButtonId::Setting))
	{
		return false;
	}

	unique_lock lock(registrationMutex);
	if (registrations.contains(id)) return false;

	if (!owner_.policy.actionsLive) button->clickFunc = {};
	button->id = id;
	button->only = !allowMultiple;
	button->baseSize = button->size.load();
	button->baseUserVisible = defaultUserVisible;
	button->userVisible = defaultUserVisible;
	button->closeMoreAfterAction = closeMoreAfterAction;
	shared_ptr<BarButtonClass> ownedButton(button);
	registrations.emplace(
		id,
		BarButtonRegistrationClass{
			id,
			move(ownedButton),
			BarButtonRegistrationKindEnum::EntityButton,
			allowMultiple,
			zone,
			button->size.load(),
			defaultUserVisible,
			categoryName,
			settingsName,
			closeMoreAfterAction
		});
	registrationOrder.push_back(id);
	return true;
}

bool BarButtonSetClass::RegisterLayoutMarker(const std::string& id)
{
	if (id != Inkeys::BarButtonId::MoreBoundary) return false;
	unique_lock lock(registrationMutex);
	if (registrations.contains(id)) return false;
	registrations.emplace(id, BarButtonRegistrationClass{
		id,
		nullptr,
		BarButtonRegistrationKindEnum::LayoutMarker,
		false,
		BarButtonLayoutZoneEnum::Extension,
		ButtonSizeEnum::twoTwo,
		true,
		{},
		{},
		true
	});
	registrationOrder.push_back(id);
	return true;
}

bool BarButtonSetClass::UnregisterExtensionButton(const std::string& id)
{
	// 扩展 ID 的格式本身就排除了固定区按钮、分割线与设置按钮。
	if (!Inkeys::IsExtensionBarButtonId(id)) return false;
	shared_ptr<BarButtonClass> prototype;
	{
		lock_guard lock(presentationMutex);
		unique_lock registrationLock(registrationMutex);
		const auto registration = registrations.find(id);
		if (registration == registrations.end()
			|| registration->second.kind != BarButtonRegistrationKindEnum::EntityButton
			|| registration->second.zone != BarButtonLayoutZoneEnum::Extension
			|| !registration->second.allowMultiple) return false;
		prototype = std::move(registration->second.button);
		registrations.erase(registration);
		std::erase(registrationOrder, id);
		// 布局里的副本可能正在被命中或绘制，这里不动它们：下一次装载布局时注册项已经查不到，
		// 它们按“未复用的实例”进退休列表，等新帧成功呈现后释放。只记下这个 ID，防止它在这之前
		// 重新注册时，旧副本被当成新组件的副本复用。
		pluginStaleIds_.insert(id);
	}
	// 可多份项的原型只是复制模板，不在任何列表里；放到锁外析构。
	return true;
}

namespace
{
	// 图标数据不可用（PNG 解码失败、SVG 解析不出尺寸）的那几次注册。几个主栏实例各自建按钮，
	// 靠它保证同一次注册只尝试一次、只记一条日志；之后的实例直接建成没有图标的按钮。
	std::mutex pluginIconFailureMutex;
	std::unordered_set<std::uint64_t> pluginIconFailures;

	bool PluginIconFailed(std::uint64_t token)
	{
		std::lock_guard lock(pluginIconFailureMutex);
		return pluginIconFailures.contains(token);
	}

	void NotePluginIconFailure(const Inkeys::Plugin::BarComponent& component, const char* kind)
	{
		{
			std::lock_guard lock(pluginIconFailureMutex);
			if (!pluginIconFailures.insert(component.token).second) return;
		}
		// 同步可能发生在渲染线程上，只用非阻塞日志。
		Inkeys::Log::TryFormat(Inkeys::Log::Level::Warn, Inkeys::Log::Module::Plugin,
			"插件主栏组件的图标无法使用，按钮不显示图标: id={}, kind={}", component.id, kind);
	}

	// 没能登记进主栏的组件 ID（与已有的非插件注册项重名，或 ID 不合扩展区的规则）：每个 ID 只记一条日志。
	std::mutex pluginRejectedMutex;
	std::unordered_set<std::string> pluginRejectedIds;

	void NotePluginComponentRejected(const std::string& id, const char* reason)
	{
		{
			std::lock_guard lock(pluginRejectedMutex);
			if (!pluginRejectedIds.insert(id).second) return;
		}
		Inkeys::Log::TryFormat(Inkeys::Log::Level::Warn, Inkeys::Log::Module::Plugin,
			"插件主栏组件未登记到主栏: id={}, reason={}", id, reason);
	}

	// 按目录里的一项建注册原型。与内置组件同一套初值，区别只在文字、图标与点击的来源。
	BarButtonClass* MakePluginComponentButton(const Inkeys::Plugin::BarComponent& component, std::uint32_t environment)
	{
		using Inkeys::Plugin::BarIconKind;
		auto* obj = new BarButtonClass;
		obj->size = ButtonSizeEnum::twoTwo;
		obj->hide = false;
		obj->only = true;

		obj->name.Initialization(0.0, 0.0, 0.0, 0.0, component.label, 0.0);
		obj->name.enable.Initialization(true);
		obj->button.Initialization(0.0, 0.0, 0.0, 0.0, 4.0, 4.0, nullopt, GetThemeColor(ThemeColorEnum::Surface), nullopt);
		obj->button.enable.Initialization(true);

		// icon 承载布局、透明度与动画；SVG 图标的内容也在它里面，随主题与选中态着色。
		obj->icon.Initialization(0.0, 0.0, GetThemeColor(ThemeColorEnum::IconPrimary), nullopt);
		if (!PluginIconFailed(component.token))
		{
			if (component.icon.kind == BarIconKind::Svg)
			{
				if (component.icon.svg) obj->icon.InitializationFromString(utf8ToUtf16(*component.icon.svg));
				// 解析不出尺寸的图元宽高恒为零，不会进入逐帧的光栅化。
				if (!(obj->icon.rW > 0.0 && obj->icon.rH > 0.0)) NotePluginIconFailure(component, "svg");
			}
			else
			{
				// PNG 按原样绘制、不着色：解码成预乘位图放进 PNG 载荷，icon 只借它的宽高比做布局。
				obj->pngIcon.Initialization(0.0, 0.0);
				if (component.icon.png
					&& obj->pngIcon.InitializationFromMemory(component.icon.png->data(), component.icon.png->size()))
				{
					obj->iconKind = ButtonIconKindEnum::Png;
					obj->icon.rW = obj->pngIcon.rW;
					obj->icon.rH = obj->pngIcon.rH;
				}
				else NotePluginIconFailure(component, "png");
			}
		}
		obj->icon.enable.Initialization(true);

		// 点击只转给目录：目录在自己的锁之外调用处理函数，处理函数只把事件投递到插件的工作线程。
		// 这里是界面交互线程，不运行插件代码，也不持有主栏的锁。
		obj->clickFunc = [id = component.id, environment](BarUISetClass&)
		{
			(void)Inkeys::Plugin::GlobalBarCatalog().Click(id, environment);
		};
		return obj;
	}

	WidgetState PluginWidgetState(bool enabled, bool selected) noexcept
	{
		// 三态互斥：禁用优先于选中。
		return !enabled ? WidgetState::Disable : selected ? WidgetState::Selected : WidgetState::None;
	}
}

BarPluginSyncResult BarButtonSetClass::SyncPluginComponents()
{
	using namespace Inkeys::Plugin;
	BarPluginSyncResult result;
	auto& catalog = GlobalBarCatalog();
	// 先读修订号再取快照：快照不会比修订号旧；其间目录又变了的话，下一次比较仍不相等，不会漏掉。
	const auto structure = catalog.StructureRevision();
	const auto state = catalog.StateRevision();
	const bool structureChanged = structure != pluginStructureRevision_.load(std::memory_order_acquire);
	if (!structureChanged && state == pluginStateRevision_.load(std::memory_order_acquire)) return result;
	// 目录的锁只在取快照时持有，不与主栏的锁嵌套。
	const auto components = catalog.Snapshot();

	if (structureChanged)
	{
		// pluginComponents_ 只有本函数会写，而本函数只在本实例自己的线程上运行：
		// 先在锁内算出差异，建按钮（解析 SVG、解码 PNG）放到锁外，再回到锁内改注册表。
		vector<std::string> removed;
		vector<const BarComponent*> added;
		{
			lock_guard lock(presentationMutex);
			for (const auto& [id, known] : pluginComponents_)
			{
				const auto found = std::find_if(components.begin(), components.end(),
					[&](const BarComponent& component) { return component.id == id; });
				// 目录里已经没有，或同一 ID 换了一次注册（注销后重新注册）。
				if (found == components.end() || found->token != known.token) removed.push_back(id);
			}
			shared_lock registrationLock(registrationMutex);
			for (const auto& component : components)
			{
				const auto known = pluginComponents_.find(component.id);
				if (known != pluginComponents_.end() && known->second.token == component.token) continue;
				// 撞号防护：这个 ID 已经被本实例的非插件注册项（内置组件或固定按钮）占用时跳过，
				// 既不覆盖也不替换已有的注册项。插件 ID 的保留前缀已经挡住了正常途径，这里是最后一道。
				if (known == pluginComponents_.end() && registrations.contains(component.id))
				{
					NotePluginComponentRejected(component.id, "id-taken");
					continue;
				}
				added.push_back(&component);
			}
		}
		const std::uint32_t environment = owner_.policy.TrimForWhiteboard() ? BarEnvironmentWhiteboard : BarEnvironmentDesktop;
		vector<BarButtonClass*> buttons;
		buttons.reserve(added.size());
		for (const auto* component : added) buttons.push_back(MakePluginComponentButton(*component, environment));
		const wstring category = IW(I18nKey.SettingsUI.Component.PluginSection);

		lock_guard lock(presentationMutex);
		for (const auto& id : removed)
		{
			(void)UnregisterExtensionButton(id);
			pluginComponents_.erase(id);
			result.removed.push_back(id);
			result.structure = true;
		}
		for (size_t index = 0; index < added.size(); ++index)
		{
			const auto& component = *added[index];
			// 与内置组件一样可多份；组件库分类统一为“插件”，条目名取插件给的名称。预览实例的点击由注册入口清掉。
			if (!RegisterButton(component.id, buttons[index], true, BarButtonLayoutZoneEnum::Extension, true,
				category, component.title))
			{
				// ID 不合扩展区的规则：这个组件不进主栏。
				delete buttons[index];
				NotePluginComponentRejected(component.id, "invalid-id");
				continue;
			}
			pluginComponents_.insert_or_assign(component.id, PluginComponent{ component.token, true, false, component.title });
			result.registered.push_back(component.id);
			result.structure = true;
		}
	}

	{
		// 状态与栏内文字。结构变化之后也过一遍：新注册的原型取到当前状态，之后克隆出的副本随之带上。
		lock_guard lock(presentationMutex);
		for (const auto& component : components)
		{
			const auto known = pluginComponents_.find(component.id);
			if (known == pluginComponents_.end() || known->second.token != component.token) continue;
			bool changed = known->second.enabled != component.enabled || known->second.selected != component.selected;
			known->second.enabled = component.enabled;
			known->second.selected = component.selected;
			const WidgetState widgetState = PluginWidgetState(component.enabled, component.selected);
			const auto apply = [&](BarButtonClass* button)
			{
				if (!button) return;
				// 与语言切换相同：原位换字，不重建按钮，也不丢按压状态。
				changed |= button->name.SetStringImmediate(component.label);
				button->state->state = widgetState;
			};
			{
				shared_lock registrationLock(registrationMutex);
				if (const auto registration = registrations.find(component.id); registration != registrations.end())
					apply(registration->second.button.get());
			}
			// 刚换过注册的 ID，旧副本即将在重载时退休，不必再改。
			if (!pluginStaleIds_.contains(component.id))
				for (const auto& segment : instances)
					if (const auto group = segment.find(component.id); group != segment.end())
						for (const auto& instance : group->second) apply(instance.button.get());
			result.state |= changed;
		}
	}
	pluginStructureRevision_.store(structure, std::memory_order_release);
	pluginStateRevision_.store(state, std::memory_order_release);
	return result;
}

std::optional<WidgetState> BarButtonSetClass::PluginComponentState(const std::string& id) const
{
	lock_guard lock(presentationMutex);
	const auto known = pluginComponents_.find(id);
	if (known == pluginComponents_.end()) return std::nullopt;
	return PluginWidgetState(known->second.enabled, known->second.selected);
}

std::wstring BarButtonSetClass::PluginComponentTitle(const std::string& id) const
{
	lock_guard lock(presentationMutex);
	const auto known = pluginComponents_.find(id);
	return known == pluginComponents_.end() ? std::wstring{} : known->second.title;
}

bool BarButtonSetClass::PluginSyncAffectsLayout(const BarPluginSyncResult& sync) const
{
	using namespace Inkeys::UI::Bar;
	if (!sync.structure) return false;
	// 与 Load 取同一份：已提交的布局，没有时回落到配置。
	const auto size = owner_.AppliedSizeMode();
	const auto committed = ReadBarLayout(size);
	return sync.AffectsLayout(committed ? *committed : FromConfig(Inkeys::config.GetBarLayout(), GetLayoutCatalog(), size));
}

bool BarButtonSetClass::IsRegistered(const std::string& id) const
{
	shared_lock lock(registrationMutex);
	return registrations.contains(id);
}

bool BarButtonSetClass::TryGetRegistration(const std::string& id, BarButtonRegistrationClass& outRegistration) const
{
	shared_lock lock(registrationMutex);
	auto registration = registrations.find(id);
	if (registration == registrations.end()) return false;

	outRegistration = registration->second;
	return true;
}

vector<BarButtonRegistrationClass> BarButtonSetClass::GetExtensionRegistrations() const
{
	shared_lock lock(registrationMutex);
	vector<BarButtonRegistrationClass> result;
	result.reserve(registrationOrder.size());
	for (const std::string& id : registrationOrder)
	{
		auto registration = registrations.find(id);
		if (registration == registrations.end()) continue;
		if (registration->second.zone != BarButtonLayoutZoneEnum::Extension) continue;
		result.push_back(registration->second);
	}
	return result;
}

BarMoreButtonSnapshotClass BarButtonSetClass::GetMoreButtonSnapshot() const
{
	lock_guard lock(moreSnapshotMutex);
	return moreSnapshot;
}

vector<shared_ptr<BarButtonClass>> BarButtonSetClass::GetReusableButtons() const
{
	vector<shared_ptr<BarButtonClass>> result;
	{
		shared_lock lock(registrationMutex);
		result.reserve(registrations.size() + 3);
		// 多份项的注册对象只是复制模板，布局中的副本见下方实例组。
		for (const auto& [id, registration] : registrations)
			if (registration.button && !registration.allowMultiple) result.push_back(registration.button);
	}
	{
		// 多份项（扩展组件、用户分割线）的布局实例：隐藏项仍留在实例组中，下次重载按位置复用同一对象。
		lock_guard lock(presentationMutex);
		for (const auto& segment : instances)
			for (const auto& [id, group] : segment)
				for (const auto& instance : group)
					if (instance.button) result.push_back(instance.button);
	}
	for (const auto* runtime : { &moreButton, &mainPierceButton, &mainCanvasDebugButton })
		if (*runtime) result.push_back(*runtime);
	return result;
}

void BarButtonSetClass::PresetInitialization()
{
	const COLORREF defaultButtonFill = GetThemeColor(ThemeColorEnum::Surface);
	const COLORREF defaultIconColor = GetThemeColor(ThemeColorEnum::IconPrimary);
	contentProjected_ = false;

	// 分隔线
	{
		BarButtonClass* obj = new BarButtonClass;
		const COLORREF dividerColor = GetThemeColor(ThemeColorEnum::Divider);
		{
			obj->size = ButtonSizeEnum::oneTwo;
			obj->preset = BarButtonPresetEnum::Divider;
			obj->hide = false;

			obj->only = false; // 允许多个分隔线
		}

		{
			obj->name.Initialization(0.0, 0.0, 0.0, 0.0, L"", 0.0);
			obj->name.enable.Initialization(false);
		}
		{
			// Divider 直接使用 Shape 细线，SVG 资源继续保留但不参与视觉。
			obj->button.Initialization(0.0, 0.0, 1.0, 50.0, 0.5, 0.5,
				1.0, dividerColor, dividerColor);
			obj->button.pct.Initialization(0.30);
			obj->button.framePct = UiPctClass(0.0);
			obj->button.frameLightPct = UiPctClass(0.0);
			obj->button.frameRendering = UiFrameRenderingEnum::PointLight;
			obj->button.frameLightColor = UiFrameLightColorEnum::Frame;
			obj->button.framePrimaryLightEnabled = false;
			obj->button.enable.Initialization(true);
		}
		{
			obj->icon.Initialization(0.0, 0.0, defaultIconColor, nullopt);
			obj->icon.pct.Initialization(0.0);
			obj->icon.enable.Initialization(false);
		}

		obj->state = &barButtonState[(int)obj->preset.load()];
		preset[(int)obj->preset.load()] = obj;
	}

	// 选择
	{
		BarButtonClass* obj = new BarButtonClass;
		{
			obj->size = ButtonSizeEnum::twoTwo;
			obj->preset = BarButtonPresetEnum::Select;
			obj->hide = false;
		}

		// 首帧内容按实例策略给出：白板窗口每次进入都新建白板栏，一出现就是“拖动”，不从桌面的“选择”过渡。
		const auto selectStyle = Inkeys::UI::Bar::ResolveSelectStyle(owner_.policy.TrimForWhiteboard(), false, true);
		{
			obj->name.Initialization(0.0, 0.0, 0.0, 0.0,
				selectStyle.LocalizedLabel(I18n::getW, Inkeys::UI::Bar::ShapeToolLabel), 0.0);
			obj->name.enable.Initialization(true);
		}
		{
			obj->button.Initialization(0.0, 0.0, 0.0, 0.0, 4.0, 4.0, nullopt, defaultButtonFill, nullopt);
			obj->button.enable.Initialization(true);
		}
		{
			obj->icon.Initialization(0.0, 0.0, defaultIconColor, nullopt);
			obj->icon.InitializationFromResource(L"UI", selectStyle.icon);
			obj->icon.enable.Initialization(true);
		}

		{
			obj->clickFunc = [](BarUISetClass&) -> void
				{
					ChangeStateModeToSelectionFromButton();
				};
		}

		obj->state = &barButtonState[(int)obj->preset.load()];
		preset[(int)obj->preset.load()] = obj;
	}
	// 绘制
	{
		BarButtonClass* obj = new BarButtonClass;
		{
			obj->size = ButtonSizeEnum::twoTwo;
			obj->preset = BarButtonPresetEnum::Draw;
			obj->hide = false;
		}

		{
			obj->name.Initialization(0.0, 0.0, 0.0, 0.0,
				IW(I18nKey.UI.Bar.MainButtons.DrawLabel), 0.0);
			obj->name.enable.Initialization(true);
		}
		{
			obj->button.Initialization(0.0, 0.0, 0.0, 0.0, 4.0, 4.0, nullopt, defaultButtonFill, nullopt);
			obj->button.enable.Initialization(true);
		}
		{
			obj->icon.Initialization(0.0, 0.0, defaultIconColor, nullopt);
			obj->icon.InitializationFromResource(L"UI", L"barBrush1");
			obj->icon.enable.Initialization(true);
		}

		{
			obj->clickFunc = [](BarUISetClass& barOwner) -> void
				{
					// 真 Draw callback 第一业务写前再核当前 Up 和同一个 Pen baseline。
					if (!Inkeys::UI::Bar::PermitAuthorizedFixtureAction(Inkeys::UI::UI3::Ui3FiniteScene::DrawAttribute,
						Inkeys::UI::Bar::Ui3FixtureActionPoint::Callback)) return;
					// 可视化期间底层借用的工具身份不算已选中：点击必须真正切换工具才能退出可视化。
					if (stateMode.StateModeSelect != StateModeSelectEnum::IdtPen || IsCanvasDebugVisualActive())
					{
						Inkeys::UI::UI3::RejectCurrentUi3FiniteBusiness(Inkeys::UI::UI3::Ui3FiniteStatus::UnsupportedState);
						if (ChangeStateModeToPen())
						{
							barOwner.barState.drawAttribute = false;
							barOwner.barState.geometryAttribute = false;
						}
					}
					else
					{
						if (!barOwner.TryBeginToggle(
							BarToggleChannel::DrawAttribute))
						{
							Inkeys::UI::UI3::RejectCurrentUi3FiniteBusiness(Inkeys::UI::UI3::Ui3FiniteStatus::RejectedByBusiness);
							return;
						}
						// 只在真实toggle接受点标记，之后仍走原决策与StateUpdate规范化。
						Inkeys::UI::UI3::MarkCurrentUi3FiniteBusinessAccepted();
						const auto decision = ResolveBarDrawButtonToggleDecision(
							barOwner.barState.drawAttribute);
						if (decision.openDrawAttribute) barOwner.PanelOpening();
						barOwner.barState.drawAttribute =
							decision.openDrawAttribute;
					}
				};
		}

		obj->state = &barButtonState[(int)obj->preset.load()];
		preset[(int)obj->preset.load()] = obj;
	}
	// 擦除
	{
		BarButtonClass* obj = new BarButtonClass;
		{
			obj->size = ButtonSizeEnum::twoTwo;
			obj->preset = BarButtonPresetEnum::Eraser;
			obj->hide = false;
		}

		{
			obj->name.Initialization(0.0, 0.0, 0.0, 0.0,
				IW(I18nKey.UI.Bar.MainButtons.EraserLabel), 0.0);
			obj->name.enable.Initialization(true);
		}
		{
			obj->button.Initialization(0.0, 0.0, 0.0, 0.0, 4.0, 4.0, nullopt, defaultButtonFill, nullopt);
			obj->button.enable.Initialization(true);
		}
		{
			obj->icon.Initialization(0.0, 0.0, defaultIconColor, nullopt);
			obj->icon.InitializationFromResource(L"UI", L"barEraser");
			obj->icon.enable.Initialization(true);
		}

		{
			obj->clickFunc = [](BarUISetClass& barOwner) -> void
				{
					const auto selectedMode = GetStateModeSnapshot().StateModeSelect;
					if (selectedMode != StateModeSelectEnum::IdtEraser || IsCanvasDebugVisualActive())
					{
						// 切工具的首击不参与开合合并，下一击仍可立即展开属性栏。
						barOwner.eraserAttribute.RememberEntryFromSelection(
							selectedMode == StateModeSelectEnum::IdtSelection &&
							Inkeys::Drawing::Draw3::Bridge::ControlFactsFor(barOwner.ReadSceneFacts()).hasContent);
						ChangeStateModeToEraser();
					}
					else if (barOwner.TryBeginToggle(BarToggleChannel::EraserAttribute))
					{
						const bool open = !barOwner.barState.eraserAttribute;
						if (open) barOwner.PanelOpening();
						else barOwner.CollapseAuxiliaryPanels();
						barOwner.barState.eraserAttribute = open;
					}
				};
		}

		obj->state = &barButtonState[(int)obj->preset.load()];
		preset[(int)obj->preset.load()] = obj;
	}
	// 几何
	{
		BarButtonClass* obj = new BarButtonClass;
		{
			obj->size = ButtonSizeEnum::twoTwo;
			obj->preset = BarButtonPresetEnum::Geometry;
			obj->hide = false;
		}

		{
			obj->name.Initialization(0.0, 0.0, 0.0, 0.0,
				IW(I18nKey.UI.Bar.MainButtons.GeometryLabel), 0.0);
			obj->name.enable.Initialization(true);
		}
		{
			obj->button.Initialization(0.0, 0.0, 0.0, 0.0, 4.0, 4.0, nullopt, defaultButtonFill, nullopt);
			obj->button.enable.Initialization(true);
		}
		{
			obj->icon.Initialization(0.0, 0.0, defaultIconColor, defaultIconColor);
			obj->icon.InitializationFromResource(L"UI", L"barGeometry");
			obj->icon.enable.Initialization(true);
			// 固定工具的大头针角标；在发布给渲染线程前挂载。
			obj->badge.emplace();
			Inkeys::UI::UI3::InitializeButtonBadge(*obj->badge);
		}

		{
			obj->clickFunc = [](BarUISetClass& barOwner) -> void
				{
					if (stateMode.StateModeSelect != StateModeSelectEnum::IdtShape || IsCanvasDebugVisualActive())
					{
						// 首次只切换工具；和绘制属性一致，再次点击才展开面板。
						if (ChangeStateModeToShape())
						{
							barOwner.barState.drawAttribute = false;
							barOwner.barState.geometryAttribute = false;
						}
					}
					else
					{
						if (!barOwner.TryBeginToggle(
							BarToggleChannel::GeometryAttribute)) return;
						bool open = !static_cast<bool>(barOwner.barState.geometryAttribute);
						if (open) barOwner.PanelOpening();
						barOwner.barState.geometryAttribute = open;
					}
				};
		}

		obj->state = &barButtonState[(int)obj->preset.load()];
		preset[(int)obj->preset.load()] = obj;
	}

	// 撤回
	{
		BarButtonClass* obj = new BarButtonClass;
		{
			obj->size = ButtonSizeEnum::twoTwo;
			obj->preset = BarButtonPresetEnum::Recall;
			obj->hide = false;
		}

		{
			obj->name.Initialization(0.0, 0.0, 0.0, 0.0,
				IW(I18nKey.UI.Bar.MainButtons.UndoLabel), 0.0);
			obj->name.enable.Initialization(true);
		}
		{
			obj->button.Initialization(0.0, 0.0, 0.0, 0.0, 4.0, 4.0, nullopt, defaultButtonFill, nullopt);
			obj->button.enable.Initialization(true);
		}
		{
			obj->icon.Initialization(0.0, 0.0, defaultIconColor, nullopt);
			obj->icon.InitializationFromResource(L"UI", L"barRecall");
			obj->icon.enable.Initialization(true);
		}

		{
			obj->clickFunc = [](BarUISetClass& barOwner) -> void
				{
					// 灰色不可用时不发命令，但连点会延长已有的 3 秒保护。
					barOwner.OpenRecallFromUndo();
				};
		}

		obj->state = &barButtonState[(int)obj->preset.load()];
		preset[(int)obj->preset.load()] = obj;
	}
	// 主栏 Redo：默认隐藏。浮窗收起且 Redo 仍可用时变成 Undo 上方的 2×1。
	{
		auto* obj = new BarButtonClass;
		obj->size = ButtonSizeEnum::twoTwo;
		obj->preset = BarButtonPresetEnum::Redo;
		obj->hide = true;
		obj->userVisible = true;
		obj->name.Initialization(0.0, 0.0, 0.0, 0.0,
			IW(I18nKey.UI.Bar.MainButtons.RedoLabel), 0.0);
		obj->name.enable.Initialization(true);
		obj->button.Initialization(0.0, 0.0, 0.0, 0.0, 4.0, 4.0, nullopt, defaultButtonFill, nullopt);
		obj->button.enable.Initialization(true);
		obj->icon.Initialization(0.0, 0.0, defaultIconColor, nullopt);
		obj->icon.InitializationFromResource(L"UI", L"barRedo");
		obj->icon.enable.Initialization(true);
		obj->clickFunc = [](BarUISetClass& barOwner) -> void
			{
				// 点中后 Redo 变成 2×2，Undo 进入浮窗；灰色时不发命令。
				barOwner.OpenRecallFromRedo();
			};
		obj->state = &barButtonState[(int)BarButtonPresetEnum::Redo];
		preset[(int)BarButtonPresetEnum::Redo] = obj;
	}
	// 清空
	{
		BarButtonClass* obj = new BarButtonClass;
		{
			obj->size = ButtonSizeEnum::twoTwo;
			obj->preset = BarButtonPresetEnum::Clean;
			obj->hide = false;
		}

		{
			obj->name.Initialization(0.0, 0.0, 0.0, 0.0,
				IW(I18nKey.UI.Bar.MainButtons.ClearLabel), 0.0);
			obj->name.enable.Initialization(true);
		}
		{
			obj->button.Initialization(0.0, 0.0, 0.0, 0.0, 4.0, 4.0, nullopt, defaultButtonFill, nullopt);
			obj->button.enable.Initialization(true);
		}
		{
			obj->icon.Initialization(0.0, 0.0, defaultIconColor, nullopt);
			obj->icon.InitializationFromResource(L"UI", L"barClean");
			obj->icon.enable.Initialization(true);
		}

		{
			obj->clickFunc = [](BarUISetClass& barOwner) -> void
				{
					barOwner.barButtonSet.ExecuteClearClick(false);
				};
		}

		obj->state = &barButtonState[(int)obj->preset.load()];
		preset[(int)obj->preset.load()] = obj;
	}

	// 白板
	{
		BarButtonClass* obj = new BarButtonClass;
		{
			obj->size = ButtonSizeEnum::twoOne;
			obj->preset = BarButtonPresetEnum::Whiteboard;
			obj->hide = false;
		}

		// 白板栏的白板按钮首帧即为“关闭白板”，不从桌面的“白板”过渡。
		const auto whiteboardStyle = Inkeys::UI::Bar::ResolveWhiteboardStyle(owner_.policy.TrimForWhiteboard(), false, false);
		{
			obj->name.Initialization(0.0, 0.0, 0.0, 0.0,
				whiteboardStyle.LocalizedLabel(I18n::getW, Inkeys::UI::Bar::ShapeToolLabel), 0.0);
			obj->name.enable.Initialization(true);
		}
		{
			obj->button.Initialization(0.0, 0.0, 0.0, 0.0, 4.0, 4.0,
				nullopt, defaultButtonFill, nullopt);
			obj->button.enable.Initialization(true);
		}
		{
			obj->icon.Initialization(0.0, 0.0, defaultIconColor, nullopt);
			obj->icon.InitializationFromResource(L"UI", whiteboardStyle.icon);
			obj->icon.enable.Initialization(true);
		}

		{
			obj->clickFunc = [](BarUISetClass& owner) -> void
				{
					auto& service = Inkeys::Window::GetService();
					const auto failure = WorkspaceTransitionFailureRevision();
					// 回滚后活动环境已恢复，按钮仍按失败请求的工作区版本处理取消。
					const bool requested = failure ? (failure & 1U) != 0 : WhiteboardRequested();
					const bool minimized = service.WhiteboardWindowMinimized();
					const bool whiteboardInstance = owner.policy.TrimForWhiteboard();
					// 双击保护跨桌面栏与白板栏：只有会真正进入/退出/恢复的按下才计时，窗口内的再次触发一律忽略；
					// 不产生动作的按下（如白板已请求时再按桌面栏）不占用窗口；失败回滚的取消不受限。
					if (!(requested && failure))
					{
						const auto action = Inkeys::UI::Bar::ResolveBarWhiteboardButtonActionFor(whiteboardInstance, requested, minimized);
						// 记下这一击的位置：对面主栏只吞落在它附近的第二击。
						POINT cursor{};
						(void)GetCursorPos(&cursor);
						if (action == Inkeys::UI::Bar::BarWhiteboardButtonAction::None
							|| !Inkeys::UI::Bar::WhiteboardRequestGuard().TryBegin(whiteboardInstance, cursor.x, cursor.y,
								Inkeys::UI::Bar::WhiteboardDoubleClickWindow(GetDoubleClickTime()))) return;
					}
					Inkeys::UI::Bar::DispatchBarWhiteboardButtonAction(whiteboardInstance, requested,
						minimized, failure,
						[] { (void)RequestWhiteboardWindowView(false); },
						[](bool active) { RequestWhiteboardActive(active); },
						[](std::uint64_t failure) { (void)CancelFailedWhiteboardTransitionIfRevision(failure); });
				};
		}

		obj->state = &barButtonState[(int)obj->preset.load()];
		preset[(int)obj->preset.load()] = obj;
	}

	// 独立穿透只进入运行时列表，保留旧 A2 配置迁移边界。
	{
		mainPierceButton = std::make_shared<BarButtonClass>();
		auto* obj = mainPierceButton.get();
		obj->size = ButtonSizeEnum::twoOne;
		obj->preset = BarButtonPresetEnum::Pierce;
		obj->hide = true;
		obj->name.Initialization(0.0, 0.0, 0.0, 0.0,
			IW(I18nKey.UI.Bar.MainButtons.ClickThroughLabel), 0.0);
		obj->name.enable.Initialization(true);
		obj->button.Initialization(0.0, 0.0, 0.0, 0.0, 4.0, 4.0, nullopt, defaultButtonFill, nullopt);
		obj->button.enable.Initialization(true);
		obj->icon.Initialization(0.0, 0.0, defaultIconColor, nullopt);
		obj->icon.InitializationFromResource(L"UI", L"barPierce");
		obj->icon.enable.Initialization(true);
		obj->clickFunc = [](BarUISetClass&) { ToggleClickThroughFromButton(); };
		obj->state = &barButtonState[(int)BarButtonPresetEnum::Pierce];
		preset[(int)BarButtonPresetEnum::Pierce] = obj;
	}

	// 画布调试可视化：默认隐藏，画布调试开启时由统一主栏投影显示。
	{
		mainCanvasDebugButton = std::make_shared<BarButtonClass>();
		auto* obj = mainCanvasDebugButton.get();
		obj->size = ButtonSizeEnum::twoTwo;
		obj->preset = BarButtonPresetEnum::CanvasDebug;
		obj->hide = true;
		obj->userVisible = true;
		obj->name.Initialization(0.0, 0.0, 0.0, 0.0,
			IW(I18nKey.UI.Bar.MainButtons.CanvasDebugLabel), 0.0);
		obj->name.enable.Initialization(true);
		obj->button.Initialization(0.0, 0.0, 0.0, 0.0, 4.0, 4.0, nullopt, defaultButtonFill, nullopt);
		obj->button.enable.Initialization(true);
		obj->icon.Initialization(0.0, 0.0, defaultIconColor, nullopt);
		obj->icon.InitializationFromResource(L"UI", L"barCanvasDebug");
		obj->icon.enable.Initialization(true);
		obj->clickFunc = [](BarUISetClass&)
			{
				(void)ToggleCanvasDebugVisualFromButton();
			};
		obj->state = &barButtonState[(int)BarButtonPresetEnum::CanvasDebug];
		preset[(int)BarButtonPresetEnum::CanvasDebug] = obj;
	}

	// 定格
	{
		BarButtonClass* obj = new BarButtonClass;
		{
			obj->size = ButtonSizeEnum::twoTwo;
			obj->preset = BarButtonPresetEnum::Freeze;
			obj->hide = false;
		}

		{
			obj->name.Initialization(0.0, 0.0, 0.0, 0.0,
				IW(I18nKey.UI.Bar.MainButtons.FreezeLabel), 0.0);
			obj->name.enable.Initialization(true);
		}
		{
			obj->button.Initialization(0.0, 0.0, 0.0, 0.0, 4.0, 4.0, nullopt, defaultButtonFill, nullopt);
			obj->button.enable.Initialization(true);
		}
		{
			obj->icon.Initialization(0.0, 0.0, defaultIconColor, nullopt);
			obj->icon.InitializationFromResource(L"UI", L"barFreeze");
			obj->icon.enable.Initialization(true);
		}

		{
			obj->clickFunc = [](BarUISetClass&) -> void
				{
					(void)ToggleFreezeFromButton();
				};
		}

		obj->state = &barButtonState[(int)obj->preset.load()];
		preset[(int)obj->preset.load()] = obj;
	}

	// 结束放映
	{
		BarButtonClass* obj = new BarButtonClass;
		{
			obj->size = ButtonSizeEnum::twoTwo;
			obj->preset = BarButtonPresetEnum::EndShow;
			obj->hide = true;
		}

		{
			obj->name.Initialization(0.0, 0.0, 0.0, 0.0,
				IW(I18nKey.UI.Bar.MainButtons.EndPresentationLabel), 0.0);
			obj->name.enable.Initialization(true);
		}
		{
			obj->button.Initialization(0.0, 0.0, 0.0, 0.0, 4.0, 4.0,
				nullopt, defaultButtonFill, nullopt);
			obj->button.enable.Initialization(true);
		}
		{
			obj->icon.Initialization(0.0, 0.0, defaultIconColor, nullopt);
			obj->icon.InitializationFromResource(L"UI", L"barEndShow");
			obj->icon.enable.Initialization(true);
		}

		obj->clickFunc = [](BarUISetClass&) { Inkeys::UI::Bar::RequestEndShow(); };
		obj->state = &barButtonState[(int)obj->preset.load()];
		preset[(int)obj->preset.load()] = obj;
	}

	// 设置
	{
		BarButtonClass* obj = new BarButtonClass;
		{
			obj->size = ButtonSizeEnum::twoTwo;
			obj->preset = BarButtonPresetEnum::Setting;
			obj->hide = false;

		}

		{
			obj->name.Initialization(0.0, 0.0, 0.0, 0.0,
				IW(I18nKey.UI.Bar.MainButtons.SettingsLabel), 0.0);
			obj->name.enable.Initialization(true);
		}
		{
			obj->button.Initialization(0.0, 0.0, 0.0, 0.0, 4.0, 4.0, nullopt, defaultButtonFill, nullopt);
			obj->button.enable.Initialization(true);
		}
		{
			obj->icon.Initialization(0.0, 0.0, defaultIconColor, nullopt);
			obj->icon.InitializationFromResource(L"UI", L"barSetting");
			obj->icon.enable.Initialization(true);
		}

		{
			obj->clickFunc = [](BarUISetClass&) -> void
				{
					Inkeys::UI::Setting::Toggle();
				};
		}

		obj->state = &barButtonState[(int)obj->preset.load()];
		preset[(int)obj->preset.load()] = obj;
	}

	// 官方按钮使用稳定 ID；A1/A2 固定区与扩展区在注册时写死分区和默认显隐。
	// 穿透和画布调试是运行时伴随项，不经过注册表。
	if (!owner_.policy.actionsLive)
	{
		mainPierceButton->clickFunc = {};
		mainCanvasDebugButton->clickFunc = {};
	}
	RegisterButton(Inkeys::BarButtonId::Select, preset[(int)BarButtonPresetEnum::Select], false, BarButtonLayoutZoneEnum::FixedA1);
	RegisterButton(Inkeys::BarButtonId::Draw, preset[(int)BarButtonPresetEnum::Draw], false, BarButtonLayoutZoneEnum::FixedA1);
	RegisterButton(Inkeys::BarButtonId::Eraser, preset[(int)BarButtonPresetEnum::Eraser], false, BarButtonLayoutZoneEnum::FixedA1);
	RegisterButton(Inkeys::BarButtonId::Geometry, preset[(int)BarButtonPresetEnum::Geometry], false, BarButtonLayoutZoneEnum::FixedA1);
	RegisterButton(Inkeys::BarButtonId::Recall, preset[(int)BarButtonPresetEnum::Recall], false, BarButtonLayoutZoneEnum::FixedA1);
	RegisterButton(Inkeys::BarButtonId::Redo, preset[(int)BarButtonPresetEnum::Redo], false, BarButtonLayoutZoneEnum::FixedA1);
	RegisterButton(Inkeys::BarButtonId::Clean, preset[(int)BarButtonPresetEnum::Clean], false, BarButtonLayoutZoneEnum::FixedA1);
	// Divider 不进 A1 配置 required 集；仅作运行时交界注入模板（可多实例拷贝）。
	RegisterButton(Inkeys::BarButtonId::Divider, preset[(int)BarButtonPresetEnum::Divider], true, BarButtonLayoutZoneEnum::FixedA1);
	RegisterButton(Inkeys::BarButtonId::Whiteboard, preset[(int)BarButtonPresetEnum::Whiteboard], false, BarButtonLayoutZoneEnum::FixedA2);
	RegisterButton(Inkeys::BarButtonId::Freeze, preset[(int)BarButtonPresetEnum::Freeze], false, BarButtonLayoutZoneEnum::FixedA2);
	RegisterButton(Inkeys::BarButtonId::EndShow, preset[(int)BarButtonPresetEnum::EndShow], false, BarButtonLayoutZoneEnum::FixedA2);
	RegisterButton(Inkeys::BarButtonId::Setting, preset[(int)BarButtonPresetEnum::Setting], false, BarButtonLayoutZoneEnum::Extension);
	RegisterLayoutMarker(Inkeys::BarButtonId::MoreBoundary);

	BarButtonRegistrationClass dividerRegistration;
	if (TryGetRegistration(Inkeys::BarButtonId::Divider, dividerRegistration)
		&& dividerRegistration.button)
	{
		// 两条交界线由集合长期持有，运行时替换列表时不会释放正在绘制的对象。
		auto* userDivider = new BarButtonClass(*dividerRegistration.button);
		userDivider->state = &userDivider->localState;
		if (!RegisterButton(Inkeys::BarButtonId::UserDivider, userDivider, true, BarButtonLayoutZoneEnum::FixedA1))
			delete userDivider;
		boundaryDividers[0] = make_shared<BarButtonClass>(*dividerRegistration.button);
		boundaryDividers[1] = make_shared<BarButtonClass>(*dividerRegistration.button);
	}
	// 更多入口是硬编码控件，不进入注册表或持久化序列。
	moreButton = make_shared<BarButtonClass>();
	moreButton->id = Inkeys::BarButtonId::MoreBoundary;
	moreButton->preset = BarButtonPresetEnum::More;
	moreButton->size = ButtonSizeEnum::twoTwo;
	moreButton->hide = false;
	moreButton->userVisible = true;
	moreButton->name.Initialization(0.0, 0.0, 0.0, 0.0,
		IW(I18nKey.UI.Bar.MainButtons.MoreLabel), 0.0);
	moreButton->name.enable.Initialization(true);
	moreButton->button.Initialization(0.0, 0.0, 0.0, 0.0, 4.0, 4.0, nullopt, defaultButtonFill, nullopt);
	moreButton->button.enable.Initialization(true);
	moreButton->icon.Initialization(0.0, 0.0, defaultIconColor, nullopt);
	moreButton->icon.InitializationFromResource(L"UI", L"barMore");
	moreButton->icon.enable.Initialization(true);
	moreButton->state = &moreButton->localState;
}

void BarButtonSetClass::RegisterBuiltInComponents()
{
	const auto& componentText = I18nKey.SettingsUI.Component;
	const auto& componentLabels = I18nKey.UI.Bar.Components;
	const COLORREF defaultButtonFill = GetThemeColor(ThemeColorEnum::Surface);
	const COLORREF defaultIconColor = GetThemeColor(ThemeColorEnum::IconPrimary);

	auto registerComponent = [&](const char* id,
		const wchar_t* categoryName,
		const wchar_t* settingsName,
		const wchar_t* shortText,
		const wchar_t* iconResource,
		BuiltInComponentAction action)
	{
		BarButtonRegistrationClass existingRegistration;
		if (TryGetRegistration(id, existingRegistration)) return;

		BarButtonClass* obj = new BarButtonClass;
		obj->size = ButtonSizeEnum::twoTwo;
		obj->hide = false;
		obj->only = true;

		obj->name.Initialization(0.0, 0.0, 0.0, 0.0, shortText, 0.0);
		obj->name.enable.Initialization(true);
		obj->button.Initialization(0.0, 0.0, 0.0, 0.0, 4.0, 4.0, nullopt, defaultButtonFill, nullopt);
		obj->button.enable.Initialization(true);

		// 组件图标为主题占位色 SVG，与其他按钮共用着色与选中/悬停变色。
		obj->icon.Initialization(0.0, 0.0, defaultIconColor, nullopt);
		obj->icon.InitializationFromResource(L"UI", iconResource);
		if (obj->icon.svg.GetVal().empty())
		{
			delete obj;
			return;
		}
		obj->icon.enable.Initialization(true);
		obj->clickFunc = [action](BarUISetClass& owner)
		{
			switch (action)
			{
			case BuiltInComponentAction::Escape:
			case BuiltInComponentAction::AltF4:
			case BuiltInComponentAction::LockWorkStation:
				ExecuteBuiltInComponentAction(action);
				break;
			default:
				// 组件 Shell/COM/URI 交给有序业务队列，不阻塞 UI3 worker。
				(void)owner.QueueComponentAction([action] { ExecuteBuiltInComponentAction(action); });
				break;
			}
		};

		if (!RegisterButton(
			id, obj, true, BarButtonLayoutZoneEnum::Extension, true,
			categoryName, settingsName))
		{
			delete obj;
		}
	};

	// 顺序与设置页的分组顺序一致，启动导入按同一顺序处理。
	registerComponent(
		Inkeys::BarComponentId::Explorer,
		IW(componentText.SoftwareSection).c_str(), IW(componentText.ExplorerTitle).c_str(), IW(componentLabels.ExplorerLabel).c_str(), L"compExplorer",
		BuiltInComponentAction::Explorer);
	registerComponent(
		Inkeys::BarComponentId::Taskmgr,
		IW(componentText.SoftwareSection).c_str(), IW(componentText.TaskManagerTitle).c_str(), IW(componentLabels.TaskManagerLabel).c_str(), L"compTaskManager",
		BuiltInComponentAction::TaskManager);
	registerComponent(
		Inkeys::BarComponentId::Control,
		IW(componentText.SoftwareSection).c_str(), IW(componentText.ControlPanelTitle).c_str(), IW(componentLabels.ControlPanelLabel).c_str(), L"compControlPanel",
		BuiltInComponentAction::ControlPanel);

	registerComponent(
		Inkeys::BarComponentId::Desktop,
		IW(componentText.SystemSection).c_str(), IW(componentText.ShowDesktopTitle).c_str(), IW(componentLabels.ShowDesktopLabel).c_str(), L"compShowDesktop",
		BuiltInComponentAction::ShowDesktop);
	registerComponent(
		Inkeys::BarComponentId::LockWorkStation,
		IW(componentText.SystemSection).c_str(), IW(componentText.LockScreenTitle).c_str(), IW(componentLabels.LockScreenLabel).c_str(), L"compLockScreen",
		BuiltInComponentAction::LockWorkStation);

	registerComponent(
		Inkeys::BarComponentId::Keyboardesc,
		IW(componentText.KeyboardSection).c_str(), IW(componentText.EscapeTitle).c_str(), IW(componentLabels.EscapeLabel).c_str(), L"compEscape",
		BuiltInComponentAction::Escape);
	registerComponent(
		Inkeys::BarComponentId::KeyboardAltF4,
		IW(componentText.KeyboardSection).c_str(), IW(componentText.AltF4Title).c_str(), L"Alt+F4", L"compAltF4",
		BuiltInComponentAction::AltF4);

	registerComponent(
		Inkeys::BarComponentId::NamePicker,
		IW(componentText.RollCallSection).c_str(), IW(componentText.NamePickerTitle).c_str(), IW(componentLabels.RollCallLabel).c_str(), L"compNamePicker",
		BuiltInComponentAction::NamePicker);

	registerComponent(
		Inkeys::BarComponentId::ClassislandSettings,
		IW(componentText.ClassIslandSection).c_str(), IW(componentText.ClassIslandSettingsTitle).c_str(), IW(componentLabels.ClassIslandSettingsLabel).c_str(), L"compClassSettings",
		BuiltInComponentAction::ClassIslandSettings);
	registerComponent(
		Inkeys::BarComponentId::ClassislandProfile,
		IW(componentText.ClassIslandSection).c_str(), IW(componentText.ClassIslandProfileTitle).c_str(), IW(componentLabels.ClassIslandProfileLabel).c_str(), L"compClassProfile",
		BuiltInComponentAction::ClassIslandProfile);
	registerComponent(
		Inkeys::BarComponentId::ClassislandClassswap,
		IW(componentText.ClassIslandSection).c_str(), IW(componentText.ClassIslandSwapTitle).c_str(), IW(componentLabels.ClassIslandSwapLabel).c_str(), L"compClassSwap",
		BuiltInComponentAction::ClassIslandClassSwap);
}

void BarButtonSetClass::StateUpdate()
{
	StateUpdate(GetStateModeSnapshot());
}
void BarButtonSetClass::StateUpdate(const StateModeClass& stateMode)
{
	PrepareMainPanels(stateMode);
	UpdateMainPresentation(stateMode);
}
void BarButtonSetClass::PrepareMainPanels(const StateModeClass& stateMode)
{
	if (!preset[(int)BarButtonPresetEnum::Draw]) return;
	// 面板Close可能发布轻量刷新，放在表现锁外；主栏最终目标随后统一应用。
	PresetHoming(stateMode);
}
void BarButtonSetClass::UpdateMainPresentation(const StateModeClass& stateMode)
{
	lock_guard lock(presentationMutex);
	ApplyMainPresentationLocked(stateMode);
}
vector<BarMainButtonLayoutEntry> BarButtonSetClass::MainLayoutSnapshot()
{
	lock_guard lock(presentationMutex);
	vector<BarMainButtonLayoutEntry> result;
	result.reserve(tot);
	for (int index = 0; index < tot; ++index)
		if (auto* button = buttonList.Get(index))
			result.push_back({ button, button->size.load(), button->IsVisible() });
	return result;
}
BarPresentationEnvironment BarButtonSetClass::ReadPresentationEnvironment() const
{
	const auto scene = owner_.ReadSceneFacts();
	const auto controls = Inkeys::Drawing::Draw3::Bridge::ControlFactsFor(scene);
	return {owner_.policy.TrimForWhiteboard(),
		owner_.policy.workspaceTrim == Inkeys::UI::Bar::BarWorkspaceTrim::Workspace &&
			Inkeys::UI::Bar::PptPresentationActive(), controls.hasContent,
		IsWhiteboardFeatureEnabled(), GetSelectAndClickThroughMode() == 1, controls.laserHoldsBar,
		Inkeys::UI::Freeze::IsAvailable(), Inkeys::UI::Freeze::IsActive(), Inkeys::UI::Freeze::IsSupported(),
		IsCanvasDebugEnabled(), IsCanvasDebugVisualActive(), Inkeys::UI::Setting::IsVisible(),
		Inkeys::Window::GetService().WhiteboardWindowMinimized(), scene.revision != 0,
		controls.canUndo, controls.canRedo};
}

void BarButtonSetClass::ApplyMainPresentationLocked(const StateModeClass& stateMode, bool immediateLabel)
{
	if (!preset[(int)BarButtonPresetEnum::Draw]) return;
	// 首次投影直接落定（文字与图标都不过渡）：新建的白板栏不会从初始化内容变到实际内容。
	immediateLabel = immediateLabel || !contentProjected_;
	contentProjected_ = true;
	// 所有动态网格共用这一组输入，内容缓存不能短路几何投影。
	const auto env = externalPresentation_ ? *externalPresentation_ : ReadPresentationEnvironment();
	const bool whiteboard = env.whiteboard;
	const bool selection = stateMode.StateModeSelect == StateModeSelectEnum::IdtSelection;
	const bool compactSelection = Inkeys::Drawing::Draw3::ShouldCompactDrawpadBar(
		whiteboard, selection, env.hasContent, env.laserVisible);
	const bool selectionWithoutContent = selection &&
		!Inkeys::Drawing::Draw3::DrawpadHasVisibleContent(env.hasContent, env.laserVisible);
	const bool fold = owner_.barState.fold;
	const bool hasMoreButtons = GetMoreButtonSnapshot().HasButtons();
	const bool moreOpen = !fold && owner_.barState.moreExpanded && hasMoreButtons;
	const auto a2 = Inkeys::UI::Bar::ResolveBarA2Projection(
		owner_.policy.workspaceTrim == Inkeys::UI::Bar::BarWorkspaceTrim::Workspace && env.presentation,
		whiteboard, env.featureEnabled, env.separate, selectionWithoutContent, env.freezeAvailable);
	// 外部图元只投影交互 owner 已发布的历史，不在渲染线程重新读取产品历史或安排桌面定时器。
	const auto recall = externalPresentation_
		? Inkeys::UI::Bar::ResolveRecallChrome(owner_.recallChrome, compactSelection, owner_.AppliedSizeMode() == BarSizeMode::Compact)
		: env.sceneHistoryKnown ? owner_.RecallChromeView(compactSelection, {env.canUndo, env.canRedo})
		: owner_.RecallChromeView(compactSelection);
	if (externalPresentation_) owner_.recallChromePresentation = recall;
	if (fold || !hasMoreButtons) owner_.barState.moreExpanded = false;
	// 读取渲染线程已落地的档位，保证投影与本帧布局使用同一尺寸。
	const bool compactSize = NormalizeBarSizeMode(owner_.barStyle.appliedSizeMode.load(
		std::memory_order_acquire)) == BarSizeMode::Compact;
	const Inkeys::UI::Bar::MainBarPresentationInput input{ stateMode.StateModeSelect,
		whiteboard, env.hasContent, env.featureEnabled, env.freezeAvailable,
		env.freezeActive, env.canvasDebugEnabled, env.canvasDebugVisual, env.settingsVisible, moreOpen, compactSize, a2, recall,
		env.laserVisible, env.freezeSupported };
	// 插件策略开关的外观：每次投影取一次快照（只拷贝指针）。
	const auto deniedButtons = Inkeys::Plugin::GlobalPolicyCenter().DeniedBarButtons();
	// “进入批注”被禁用（不作用于白板）：批注类工具按钮中不是当前工具的显示禁用；当前工具的按钮保持选中、可点
	// （点它是开属性面板）。“当前工具”与状态层的判定一致，取顶层工具本身。
	const bool annotationEntryDenied = !whiteboard && Inkeys::Plugin::GlobalPolicyCenter().AnnotationEntryDenied();
	const auto deniedAnnotationTool = [&](BarButtonPresetEnum buttonPreset)
	{
		if (!annotationEntryDenied) return false;
		switch (buttonPreset)
		{
		case BarButtonPresetEnum::Draw: return stateMode.StateModeSelect != StateModeSelectEnum::IdtPen;
		case BarButtonPresetEnum::Eraser: return stateMode.StateModeSelect != StateModeSelectEnum::IdtEraser;
		case BarButtonPresetEnum::Geometry: return stateMode.StateModeSelect != StateModeSelectEnum::IdtShape;
		default: return false;
		}
	};
	const auto apply = [&](BarButtonClass* button)
	{
		if (!button) return;
		auto [size, hide, state] = Inkeys::UI::Bar::ResolveMainBarPresentation(
			button->preset.load(), button->baseSize.load(), input);
		button->size = size;
		button->userVisible = button->baseUserVisible.load();
		button->hide = hide;
		// 插件组件的状态取自目录（同步时记在 pluginComponents_ 里）；内置组件仍按上面的预设投影。
		if (!pluginComponents_.empty() && button->preset.load() == BarButtonPresetEnum::None)
			if (const auto known = pluginComponents_.find(button->id); known != pluginComponents_.end())
				state = PluginWidgetState(known->second.enabled, known->second.selected);
		// 被策略禁用的按钮显示禁用：三态互斥，禁用优先于选中。没有组件 ID 的伴随按钮不属于功能点。
		if ((!button->id.empty() && deniedButtons->contains(button->id)) || deniedAnnotationTool(button->preset.load()))
			state = WidgetState::Disable;
		button->state->state = state;
	};
	{
		shared_lock lock(registrationMutex);
		for (const auto& [id, registration] : registrations) apply(registration.button.get());
	}
	for (const auto& segment : instances)
		for (const auto& [id, group] : segment)
			for (const auto& instance : group) apply(instance.button.get());
	for (const auto& divider : boundaryDividers) apply(divider.get());
	apply(moreButton.get()); apply(mainPierceButton.get());
	apply(mainCanvasDebugButton.get());
	owner_.barState.recallAttribute = recall.popupOpen;
	// 内容仍从当前动画值过渡；同目标不会重启文字或图标动画。
	// 长标签换行由语言资源指定，翻译调整不再依赖英文原文匹配。
	const auto style = Inkeys::UI::Bar::ResolveSelectStyle(whiteboard, env.separate, selection);
	preset[(int)BarButtonPresetEnum::Select]->TransitionContent(style.icon, style.LocalizedLabel(I18n::getW, Inkeys::UI::Bar::ShapeToolLabel), immediateLabel);
	UpdateDrawButtonStyle(stateMode, immediateLabel);
	UpdateWhiteboardButtonStyle(whiteboard, env.whiteboardMinimized, immediateLabel);
	UpdateEraserButtonStyle(stateMode, immediateLabel);
	UpdateGeometryButtonStyle(stateMode, immediateLabel);
}
void BarButtonSetClass::RefreshLocalizedText()
{
	lock_guard lock(presentationMutex);
	// 原位替换文字，不重建按钮或丢失按压/工具状态。
	if (auto* button = preset[(int)BarButtonPresetEnum::Recall]) button->name.SetStringImmediate(IW(I18nKey.UI.Bar.MainButtons.UndoLabel));
	if (auto* button = preset[(int)BarButtonPresetEnum::Clean]) button->name.SetStringImmediate(IW(I18nKey.UI.Bar.MainButtons.ClearLabel));
	if (auto* button = preset[(int)BarButtonPresetEnum::Freeze]) button->name.SetStringImmediate(IW(I18nKey.UI.Bar.MainButtons.FreezeLabel));
	if (auto* button = preset[(int)BarButtonPresetEnum::EndShow]) button->name.SetStringImmediate(IW(I18nKey.UI.Bar.MainButtons.EndPresentationLabel));
	if (auto* button = preset[(int)BarButtonPresetEnum::Setting]) button->name.SetStringImmediate(IW(I18nKey.UI.Bar.MainButtons.SettingsLabel));
	if (moreButton) moreButton->name.SetStringImmediate(IW(I18nKey.UI.Bar.MainButtons.MoreLabel));
	if (auto* button = preset[(int)BarButtonPresetEnum::Redo]) button->name.SetStringImmediate(IW(I18nKey.UI.Bar.MainButtons.RedoLabel));
	if (mainCanvasDebugButton) mainCanvasDebugButton->name.SetStringImmediate(IW(I18nKey.UI.Bar.MainButtons.CanvasDebugLabel));
	drawButtonStyleKey = -1; eraserButtonStyleKey = -1; geometryButtonStyleKey = -1;
	unique_lock registrationsLock(registrationMutex);
	if (auto it = registrations.find(Inkeys::BarComponentId::Explorer); it != registrations.end()) {
		auto& entry = it->second;
		entry.categoryName = IW(I18nKey.SettingsUI.Component.SoftwareSection);
		entry.settingsName = IW(I18nKey.SettingsUI.Component.ExplorerTitle);
		if (entry.button) entry.button->name.SetStringImmediate(IW(I18nKey.UI.Bar.Components.ExplorerLabel));
	}
	if (auto it = registrations.find(Inkeys::BarComponentId::Taskmgr); it != registrations.end()) {
		auto& entry = it->second;
		entry.categoryName = IW(I18nKey.SettingsUI.Component.SoftwareSection);
		entry.settingsName = IW(I18nKey.SettingsUI.Component.TaskManagerTitle);
		if (entry.button) entry.button->name.SetStringImmediate(IW(I18nKey.UI.Bar.Components.TaskManagerLabel));
	}
	if (auto it = registrations.find(Inkeys::BarComponentId::Control); it != registrations.end()) {
		auto& entry = it->second;
		entry.categoryName = IW(I18nKey.SettingsUI.Component.SoftwareSection);
		entry.settingsName = IW(I18nKey.SettingsUI.Component.ControlPanelTitle);
		if (entry.button) entry.button->name.SetStringImmediate(IW(I18nKey.UI.Bar.Components.ControlPanelLabel));
	}
	if (auto it = registrations.find(Inkeys::BarComponentId::Desktop); it != registrations.end()) {
		auto& entry = it->second;
		entry.categoryName = IW(I18nKey.SettingsUI.Component.SystemSection);
		entry.settingsName = IW(I18nKey.SettingsUI.Component.ShowDesktopTitle);
		if (entry.button) entry.button->name.SetStringImmediate(IW(I18nKey.UI.Bar.Components.ShowDesktopLabel));
	}
	if (auto it = registrations.find(Inkeys::BarComponentId::LockWorkStation); it != registrations.end()) {
		auto& entry = it->second;
		entry.categoryName = IW(I18nKey.SettingsUI.Component.SystemSection);
		entry.settingsName = IW(I18nKey.SettingsUI.Component.LockScreenTitle);
		if (entry.button) entry.button->name.SetStringImmediate(IW(I18nKey.UI.Bar.Components.LockScreenLabel));
	}
	if (auto it = registrations.find(Inkeys::BarComponentId::Keyboardesc); it != registrations.end()) {
		auto& entry = it->second;
		entry.categoryName = IW(I18nKey.SettingsUI.Component.KeyboardSection);
		entry.settingsName = IW(I18nKey.SettingsUI.Component.EscapeTitle);
		if (entry.button) entry.button->name.SetStringImmediate(IW(I18nKey.UI.Bar.Components.EscapeLabel));
	}
	if (auto it = registrations.find(Inkeys::BarComponentId::KeyboardAltF4); it != registrations.end()) {
		auto& entry = it->second;
		entry.categoryName = IW(I18nKey.SettingsUI.Component.KeyboardSection);
		entry.settingsName = IW(I18nKey.SettingsUI.Component.AltF4Title);
	}
	if (auto it = registrations.find(Inkeys::BarComponentId::NamePicker); it != registrations.end()) {
		auto& entry = it->second;
		entry.categoryName = IW(I18nKey.SettingsUI.Component.RollCallSection);
		entry.settingsName = IW(I18nKey.SettingsUI.Component.NamePickerTitle);
		if (entry.button) entry.button->name.SetStringImmediate(IW(I18nKey.UI.Bar.Components.RollCallLabel));
	}
	if (auto it = registrations.find(Inkeys::BarComponentId::ClassislandSettings); it != registrations.end()) {
		auto& entry = it->second;
		entry.categoryName = IW(I18nKey.SettingsUI.Component.ClassIslandSection);
		entry.settingsName = IW(I18nKey.SettingsUI.Component.ClassIslandSettingsTitle);
		if (entry.button) entry.button->name.SetStringImmediate(IW(I18nKey.UI.Bar.Components.ClassIslandSettingsLabel));
	}
	if (auto it = registrations.find(Inkeys::BarComponentId::ClassislandProfile); it != registrations.end()) {
		auto& entry = it->second;
		entry.categoryName = IW(I18nKey.SettingsUI.Component.ClassIslandSection);
		entry.settingsName = IW(I18nKey.SettingsUI.Component.ClassIslandProfileTitle);
		if (entry.button) entry.button->name.SetStringImmediate(IW(I18nKey.UI.Bar.Components.ClassIslandProfileLabel));
	}
	if (auto it = registrations.find(Inkeys::BarComponentId::ClassislandClassswap); it != registrations.end()) {
		auto& entry = it->second;
		entry.categoryName = IW(I18nKey.SettingsUI.Component.ClassIslandSection);
		entry.settingsName = IW(I18nKey.SettingsUI.Component.ClassIslandSwapTitle);
		if (entry.button) entry.button->name.SetStringImmediate(IW(I18nKey.UI.Bar.Components.ClassIslandSwapLabel));
	}
	// 插件组件只有分类名跟随界面语言；条目名与栏内文字由插件提供，这里不改。
	for (const auto& [id, known] : pluginComponents_)
		if (auto it = registrations.find(id); it != registrations.end())
			it->second.categoryName = IW(I18nKey.SettingsUI.Component.PluginSection);
	for (const auto& segment : instances)
		for (const auto& [id, group] : segment)
		{
			// 已注销、尚未重载的插件组件没有注册项：副本留到重载时退休，这里跳过。
			const auto registration = registrations.find(id);
			if (registration == registrations.end() || !registration->second.button) continue;
			for (const auto& instance : group)
				instance.button->name.SetStringImmediate(registration->second.button->name.content.GetTar());
		}
	registrationsLock.unlock();
	// 复用当前业务状态投影，立即替换动态文案而不重新触发工具动作。
	if (owner_.policy.workspaceTrim != Inkeys::UI::Bar::BarWorkspaceTrim::Page)
		ApplyMainPresentationLocked(GetBarWorkspaceStateModeSnapshot(owner_.policy.TrimForWhiteboard()), true);
}

void BarButtonSetClass::UpdateDrawButtonStyle(const StateModeClass& stateMode, bool immediateLabel)
{
	bool selected = stateMode.StateModeSelect == StateModeSelectEnum::IdtPen && !(externalPresentation_ ? externalPresentation_->canvasDebugVisual : IsCanvasDebugVisualActive());
	bool laser = stateMode.laserActive;
	bool highlighter =
		!laser && stateMode.Pen.ModeSelect == PenModeSelectEnum::IdtPenHighlighter1;
	bool hardPen = !laser && !highlighter &&
		stateMode.Pen.ModeSelect == PenModeSelectEnum::IdtPenHardPen;
	int styleKey = (selected ? 2 : 0) + (highlighter ? 1 : 0) +
		(laser ? 4 : 0) + (hardPen ? 8 : 0);
	if (drawButtonStyleKey == styleKey) return;

	lock_guard<mutex> lock(drawStyleMutex);
	if (drawButtonStyleKey == styleKey) return;
	auto button = preset[(int)BarButtonPresetEnum::Draw];
	if (!button) return;
	const auto style = Inkeys::UI::Bar::ResolveDrawStyle(selected, laser, highlighter, hardPen);
	button->TransitionContent(style.icon, style.LocalizedLabel(I18n::getW, Inkeys::UI::Bar::ShapeToolLabel), immediateLabel);
	drawButtonStyleKey = styleKey;
}
void BarButtonSetClass::UpdateWhiteboardButtonStyle(bool active, bool minimized, bool immediateLabel)
{
	auto whiteboard = preset[(int)BarButtonPresetEnum::Whiteboard];
	if (!whiteboard) return;
	if (auto* pierce = preset[(int)BarButtonPresetEnum::Pierce])
	{
		const auto style = Inkeys::UI::Bar::ResolvePierceStyle();
		pierce->TransitionContent(style.icon, style.LocalizedLabel(I18n::getW, Inkeys::UI::Bar::ShapeToolLabel), immediateLabel);
	}
	const bool resume = active && minimized;
	const bool returnToShow = active && !resume && (externalPresentation_ ? externalPresentation_->presentation : Inkeys::UI::Bar::PptPresentationActive());
	const auto style = Inkeys::UI::Bar::ResolveWhiteboardStyle(active, resume, returnToShow);
	whiteboard->TransitionContent(style.icon, style.LocalizedLabel(I18n::getW, Inkeys::UI::Bar::ShapeToolLabel), immediateLabel);
}
void BarButtonSetClass::UpdateEraserButtonStyle(const StateModeClass& stateMode, bool immediateLabel)
{
	bool selected = stateMode.StateModeSelect == StateModeSelectEnum::IdtEraser && !(externalPresentation_ ? externalPresentation_->canvasDebugVisual : IsCanvasDebugVisualActive());
	int styleKey = selected ? 1 : 0;
	if (eraserButtonStyleKey == styleKey) return;

	lock_guard<mutex> lock(eraserStyleMutex);
	if (eraserButtonStyleKey == styleKey) return;
	auto button = preset[(int)BarButtonPresetEnum::Eraser];
	if (!button) return;
	const auto style = Inkeys::UI::Bar::ResolveEraserStyle(selected);
	button->TransitionContent(style.icon, style.LocalizedLabel(I18n::getW, Inkeys::UI::Bar::ShapeToolLabel), immediateLabel);
	eraserButtonStyleKey = styleKey;
}
void BarButtonSetClass::UpdateGeometryButtonStyle(const StateModeClass& stateMode, bool immediateLabel)
{
	const bool selected = stateMode.StateModeSelect == StateModeSelectEnum::IdtShape && !(externalPresentation_ ? externalPresentation_->canvasDebugVisual : IsCanvasDebugVisualActive());
	const auto tool = GetShapeToolSpec(stateMode);
	// 当前图形工具处于固定状态时显示角标；固定位并入 styleKey，切换时才重投影。
	const bool pinned = selected && IsShapeToolPinned(stateMode);
	const int styleKey = selected ? 1 + static_cast<int>(tool.preset) * 100
		+ static_cast<int>(tool.creationMode) * 16 + static_cast<int>(tool.sides) + (pinned ? 1 << 20 : 0) : 0;
	if (geometryButtonStyleKey == styleKey) return;
	lock_guard<mutex> lock(geometryStyleMutex);
	if (geometryButtonStyleKey == styleKey) return;
	auto* button = preset[(int)BarButtonPresetEnum::Geometry];
	if (!button) return;
	const auto style = Inkeys::UI::Bar::ResolveGeometryStyle(selected, pinned, tool);
	if (button->badge) button->badge->shown = style.badge;
	button->TransitionContent(style.icon, style.LocalizedLabel(I18n::getW, Inkeys::UI::Bar::ShapeToolLabel), immediateLabel);
	geometryButtonStyleKey = styleKey;
}

Inkeys::BarButtonSizeKind BarButtonSetClass::ToConfigSize(ButtonSizeEnum size)
{
	switch (size)
	{
	case ButtonSizeEnum::twoTwo: return Inkeys::BarButtonSizeKind::TwoTwo;
	case ButtonSizeEnum::twoOne: return Inkeys::BarButtonSizeKind::TwoOne;
	case ButtonSizeEnum::oneTwo: return Inkeys::BarButtonSizeKind::OneTwo;
	case ButtonSizeEnum::oneOne: return Inkeys::BarButtonSizeKind::OneOne;
	}
	return Inkeys::BarButtonSizeKind::TwoTwo;
}

ButtonSizeEnum BarButtonSetClass::ToRuntimeSize(Inkeys::BarButtonSizeKind size)
{
	switch (size)
	{
	case Inkeys::BarButtonSizeKind::TwoTwo: return ButtonSizeEnum::twoTwo;
	case Inkeys::BarButtonSizeKind::TwoOne: return ButtonSizeEnum::twoOne;
	case Inkeys::BarButtonSizeKind::OneTwo: return ButtonSizeEnum::oneTwo;
	case Inkeys::BarButtonSizeKind::OneOne: return ButtonSizeEnum::oneOne;
	}
	return ButtonSizeEnum::twoTwo;
}

Inkeys::UI::Bar::BarLayoutCatalog BarButtonSetClass::GetLayoutCatalog() const
{
	using namespace Inkeys::UI::Bar;
	BarLayoutCatalog catalog;
	shared_lock lock(registrationMutex);
	for (const auto& [id, entry] : registrations)
	{
		auto zone = entry.zone == BarButtonLayoutZoneEnum::FixedA1 ? Segment::A1 :
			entry.zone == BarButtonLayoutZoneEnum::FixedA2 ? Segment::A2 : Segment::B1;
		catalog.emplace(id, BarLayoutDescriptor{ zone, ToConfigSize(entry.defaultSize),
			entry.kind == BarButtonRegistrationKindEnum::EntityButton, entry.allowMultiple, id == Inkeys::BarButtonId::Redo });
	}
	return catalog;
}

namespace
{
	Inkeys::UI::Bar::PanelLayoutValues NormalizePanelLayout(Inkeys::UI::Bar::PanelLayoutValues values)
	{
		using namespace Inkeys::UI::Bar;
		for (size_t i = 0; i < values.lists.size(); ++i)
		{
			const auto id = static_cast<PanelListId>(i);
			values[id] = Normalize(id, std::move(values[id])).list;
		}
		return values;
	}
}

void BarButtonSetClass::InitializeBarLayout()
{
	using namespace Inkeys::UI::Bar;
	lock_guard applyLock(layoutApplyMutex);
	if (ReadBarLayout()) return;
	const auto enabled = Inkeys::config.GetLegacyBarComponents();
	const auto values = Inkeys::config.GetBarLayout();
	const auto panels = Inkeys::config.GetPanelLayout();
	const auto catalog = GetLayoutCatalog();
	const bool deriveCompact = values.compactA1.empty() && values.compactA2.empty()
		&& !Inkeys::config.ReadAllHasValue("UI.Bar.CompactFixedButtonsA1")
		&& !Inkeys::config.ReadAllHasValue("UI.Bar.CompactFixedButtonsA2");
	auto normalized = NormalizeBarLayoutForStartup(values, catalog, enabled, deriveCompact);
	auto normalizedPanels = NormalizePanelLayout(panels);
	std::array sizeLayouts{ FromConfig(normalized, catalog, BarSizeMode::Large),
		FromConfig(normalized, catalog, BarSizeMode::Compact) };
	const bool needsSave = !enabled.empty() || values != normalized || panels != normalizedPanels;
	PanelLayoutRevisions panelRevisions{};
	for (size_t i = 0; i < normalizedPanels.lists.size(); ++i)
		if (normalizedPanels.lists[i] != DefaultList(static_cast<PanelListId>(i))) ++panelRevisions[i];
	Inkeys::config.ReplaceBarLayout(normalized, true, normalizedPanels);
	{
		lock_guard lock(layoutCommitMutex);
		committedLayout = std::move(normalized);
		committedSizeLayouts = std::move(sizeLayouts);
		committedPanelLayout = std::move(normalizedPanels);
		panelLayoutRevisions = panelRevisions;
	}
	// 启动初始化在渲染回调之外；主栏与面板共用一次同步保存。
	// 保存失败不丢弃内存结果，下次完整保存仍会包含此次规范化。
	if (needsSave) (void)Inkeys::config.Write();
}

std::optional<Inkeys::UI::Bar::BarLayoutModel> BarButtonSetClass::ReadBarLayout() const
{
	return ReadBarLayout(owner_.AppliedSizeMode());
}

std::optional<Inkeys::UI::Bar::BarLayoutModel> BarButtonSetClass::ReadBarLayout(BarSizeMode size) const
{
	lock_guard lock(layoutCommitMutex);
	if (!committedLayout) return std::nullopt;
	return committedSizeLayouts[static_cast<size_t>(size)];
}

BarButtonSetClass::ApplyResult BarButtonSetClass::ApplyBarLayout(
	const Inkeys::UI::Bar::BarLayoutModel& expected, const Inkeys::UI::Bar::BarLayoutModel& next, bool resetLegacy)
{
	using namespace Inkeys::UI::Bar;
	// ApplyBarLayout / ApplyPanelLayout 的调用与 ConsumeLayoutReload(nextSize) 换档必须在同一串行渲染调度器执行。
	// 写回使用校验时捕获的尺寸；调用方负责排队保存。
	lock_guard applyLock(layoutApplyMutex);
	const auto size = owner_.AppliedSizeMode();
	Inkeys::BarLayoutConfigValues base;
	{
		lock_guard lock(layoutCommitMutex);
		if (!committedLayout || committedSizeLayouts[static_cast<size_t>(size)] != expected)
			return ApplyResult::Stale;
		base = *committedLayout;
	}
	const auto catalog = GetLayoutCatalog();
	const auto model = FromConfig(ToConfig(next, size, base), catalog, size);
	auto normalized = ToConfig(model, size, base);
	const bool changed = base != normalized;
	if (!changed)
	{
		const bool cleared = resetLegacy && Inkeys::config.ReplaceBarLayout(std::move(normalized), true);
		return cleared ? ApplyResult::Applied : ApplyResult::Unchanged;
	}
	std::array sizeLayouts{ FromConfig(normalized, catalog, BarSizeMode::Large),
		FromConfig(normalized, catalog, BarSizeMode::Compact) };
	Inkeys::config.ReplaceBarLayout(normalized, resetLegacy);
	{
		lock_guard lock(layoutCommitMutex);
		committedLayout = std::move(normalized);
		committedSizeLayouts = std::move(sizeLayouts);
		reloadPending.store(true);
	}
	owner_.UpdateRendering(false);
	return ApplyResult::Applied;
}

std::optional<Inkeys::UI::Bar::PanelLayoutValues> BarButtonSetClass::ReadPanelLayout() const
{
	lock_guard lock(layoutCommitMutex);
	return committedPanelLayout;
}

BarButtonSetClass::ApplyResult BarButtonSetClass::ApplyPanelLayout(
	const Inkeys::UI::Bar::PanelLayoutValues& expected, const Inkeys::UI::Bar::PanelLayoutValues& next)
{
	lock_guard applyLock(layoutApplyMutex);
	if (ReadPanelLayout() != expected) return ApplyResult::Stale;
	auto normalized = NormalizePanelLayout(next);
	if (normalized == expected) return ApplyResult::Unchanged;
	Inkeys::config.ReplacePanelLayout(normalized);
	{
		lock_guard lock(layoutCommitMutex);
		// 仅实际变更的列表递增，命中帧可以独立校验网格与页签。
		for (size_t i = 0; i < normalized.lists.size(); ++i)
			if (normalized.lists[i] != expected.lists[i]) ++panelLayoutRevisions[i];
		committedPanelLayout = std::move(normalized);
	}
	// 请求一帧供属性面板读取新快照；保存由提交者排队。
	owner_.UpdateRendering(false);
	// 形状编辑器色板只在 Draw3 推进时读取颜色顺序，静止时需单独唤醒。
	Inkeys::Drawing::Draw3::RequestShapeEditorRefresh();
	return ApplyResult::Applied;
}

Inkeys::UI::Bar::PanelLayoutRevisions BarButtonSetClass::PublishedPanelRevisions(
	const std::optional<Inkeys::UI::Bar::PanelLayoutValues>* previous,
	const std::optional<Inkeys::UI::Bar::PanelLayoutValues>& next)
{
	lock_guard lock(layoutCommitMutex);
	// 已提交布局的代次由 ApplyPanelLayout 维护；这里只补没有已提交布局的实例，
	// 使按下校验读到的代次与渲染对象随快照采用的代次同源。
	if (!committedPanelLayout && previous && *previous != next)
		for (size_t i = 0; i < panelLayoutRevisions.size(); ++i)
			if (!*previous || !next || (**previous).lists[i] != next->lists[i]) ++panelLayoutRevisions[i];
	return panelLayoutRevisions;
}

bool BarButtonSetClass::ConsumeLayoutReload(std::optional<BarSizeMode> nextSize)
{
	if (!reloadPending.exchange(false) && !nextSize) return false;
	// 先暂停命中、递增代次，再替换列表：交互线程此后冻结的命中一律作废，
	// 之前已按下的手势在抬起时因代次不符而不执行动作（实例被复用时同样有效）。
	layoutHitSuspended.store(true, std::memory_order_release);
	layoutGeneration.fetch_add(1, std::memory_order_acq_rel);
	if (nextSize)
		owner_.barStyle.appliedSizeMode.store(static_cast<int>(*nextSize), std::memory_order_release);
	Load();
	return true;
}

bool BarButtonSetClass::IsActiveLayoutButton(const shared_ptr<BarButtonClass>& button, bool inMore) const
{
	lock_guard lock(presentationMutex);
	const auto members = inMore ? GetMoreButtonSnapshot().explicitMore : buttonList.Snapshot();
	return button && button->IsVisible() && std::find(members.begin(), members.end(), button) != members.end();
}

void BarButtonSetClass::AppendBoundaryDivider(
	vector<shared_ptr<BarButtonClass>>& activeButtons,
	size_t boundaryIndex)
{
	if (boundaryIndex >= 2 || !boundaryDividers[boundaryIndex]) return;

	// 交界分割线强制可见，尺寸用注册默认；不写配置。
	BarButtonRegistrationClass registration;
	if (!TryGetRegistration(Inkeys::BarButtonId::Divider, registration)) return;
	boundaryDividers[boundaryIndex]->baseUserVisible = true;
	boundaryDividers[boundaryIndex]->baseSize = registration.defaultSize;
	activeButtons.push_back(boundaryDividers[boundaryIndex]);
}

void BarButtonSetClass::Load()
{
	using namespace Inkeys::UI::Bar;
	const auto size = owner_.AppliedSizeMode();
	auto committed = ReadBarLayout(size);
	const auto model = committed ? std::move(*committed) : FromConfig(Inkeys::config.GetBarLayout(), GetLayoutCatalog(), size);
	unique_lock lock(presentationMutex);
	LoadLayoutLocked(model);
	ApplyMainPresentationLocked(GetBarWorkspaceStateModeSnapshot(owner_.policy.TrimForWhiteboard()));
}

void BarButtonSetClass::LoadLayoutLocked(const Inkeys::UI::Bar::BarLayoutModel& model)
{
	using namespace Inkeys::UI::Bar;
	const auto size = model.sizeMode;
	auto append = [&](Segment zone, vector<shared_ptr<BarButtonClass>>& output)
	{
		const auto& entries = model[zone];
		auto& previous = instances[static_cast<size_t>(zone)];
		InstanceGroups next;
		vector<shared_ptr<BarButtonClass>> ordered(entries.size());
		for (size_t i = 0; i < entries.size(); ++i)
		{
			const auto& entry = entries[i];
			BarButtonRegistrationClass registration;
			if (!TryGetRegistration(entry.Id, registration) || !registration.button) continue;
			if (registration.allowMultiple) next[entry.Id].push_back({ i, entry.Visible, registration.button });
			else ordered[i] = registration.button;
		}
		for (auto& [id, group] : next)
		{
			auto old = previous.find(id);
			// 单份可随排序移动；多份同 ID 的身份有歧义时整组换新，避免旧手势提交到另一份。
			// 注销后重新注册的 ID 一律换新：旧副本属于上一次注册。
			bool reuse = old != previous.end() && !pluginStaleIds_.contains(id) && group.size() == old->second.size() &&
				(group.size() == 1 || std::equal(group.begin(), group.end(), old->second.begin(),
					[](const Instance& a, const Instance& b) { return a.index == b.index && a.visible == b.visible; }));
			for (size_t i = 0; i < group.size(); ++i)
			{
				auto& instance = group[i];
				if (reuse) instance.button = std::move(old->second[i].button);
				else
				{
					instance.button = make_shared<BarButtonClass>(*instance.button);
					instance.button->state = &instance.button->localState;
				}
				ordered[instance.index] = instance.button;
			}
		}
		// 未复用的地址仍可能出现在上一成功帧的命中表中。
		for (auto& [id, group] : previous)
			for (auto& instance : group)
				if (instance.button) retiredInstances.push_back(std::move(instance.button));
		previous = std::move(next);
		for (size_t i = 0; i < ordered.size(); ++i)
		{
			if (!ordered[i]) continue;
			ordered[i]->baseUserVisible = entries[i].Visible;
			ordered[i]->baseSize = ToRuntimeSize(entries[i].Size);
			if (entries[i].Visible) output.push_back(ordered[i]);
		}
	};

	vector<shared_ptr<BarButtonClass>> activeButtons;
	append(Segment::A1, activeButtons);
	BarButtonRegistrationClass redo;
	if (size == BarSizeMode::Large && TryGetRegistration(Inkeys::BarButtonId::Redo, redo))
	{
		// 大尺寸仍在撤回前插入伴随项，两个 2×1 叠进原来的 2×2 格子。
		const auto recall = std::find_if(activeButtons.begin(), activeButtons.end(),
			[](const shared_ptr<BarButtonClass>& button)
			{
				return button && button->preset == BarButtonPresetEnum::Recall;
			});
		// 用户移除固定区撤回时，不额外插入依附于它的重做。
		if (recall != activeButtons.end()) activeButtons.insert(recall, redo.button);
	}
	BarMoreButtonSnapshotClass more;
	append(Segment::More, more.explicitMore);
	{
		lock_guard snapshotLock(moreSnapshotMutex);
		moreSnapshot = std::move(more);
	}
	AppendBoundaryDivider(activeButtons, 0);
	append(Segment::B1, activeButtons);
	if (moreButton) activeButtons.push_back(moreButton);
	AppendBoundaryDivider(activeButtons, 1); // B | A2
	append(Segment::A2, activeButtons);
	if (mainCanvasDebugButton)
	{
		// 紧跟 A1 的清空按钮；固定区被用户精简掉清空时退到最前。
		auto insertAt = activeButtons.begin();
		const auto clean = std::find_if(activeButtons.begin(), activeButtons.end(),
			[](const shared_ptr<BarButtonClass>& button)
			{
				return button && button->preset == BarButtonPresetEnum::Clean;
			});
		if (clean != activeButtons.end()) insertAt = clean + 1;
		activeButtons.insert(insertAt, mainCanvasDebugButton);
	}
	if (mainPierceButton)
	{
		const auto freeze = std::find_if(activeButtons.begin(), activeButtons.end(),
			[](const shared_ptr<BarButtonClass>& button)
			{
				return button && button->preset == BarButtonPresetEnum::Freeze;
			});
		if (freeze != activeButtons.end()) activeButtons.insert(freeze, mainPierceButton);
	}

	// 先在列表锁内替换整段序列，再发布数量；注册表和边界实例继续持有对象所有权。
	const int activeButtonCount = static_cast<int>(activeButtons.size());
	buttonList.Replace(move(activeButtons));
	tot = activeButtonCount;
	// 各段都已按当前注册表重建，已注销 ID 的旧副本全部进了退休列表。
	pluginStaleIds_.clear();

}

void BarButtonSetClass::ReleaseRetiredLayoutInstances(std::optional<std::uint64_t> expectedGeneration)
{
	lock_guard lock(presentationMutex);
	if (expectedGeneration && *expectedGeneration != LayoutGeneration()) return;
	retiredInstances.clear();
	// 本函数只在帧成功呈现、新命中表发布之后调用：此时恢复按钮命中准入。
	layoutHitSuspended.store(false, std::memory_order_release);
}

void BarButtonSetClass::ResetIconCaches()
{
	vector<shared_ptr<BarButtonClass>> buttons;
	{
		lock_guard lock(presentationMutex);
		shared_lock registrationLock(registrationMutex);
		for (const auto& [id, registration] : registrations) buttons.push_back(registration.button);
		for (const auto& segment : instances)
			for (const auto& [id, group] : segment)
				for (const auto& instance : group) buttons.push_back(instance.button);
		buttons.insert(buttons.end(), retiredInstances.begin(), retiredInstances.end());
		for (const auto& divider : boundaryDividers) buttons.push_back(divider);
		buttons.push_back(moreButton);
	}
	for (const auto& button : buttons)
	{
		if (!button) continue;
		button->icon.ResetCache();
		if (button->iconKind == ButtonIconKindEnum::Png) button->pngIcon.ResetCache();
	}
}

void BarButtonSetClass::PresetHoming(const StateModeClass& stateMode)
{
	// 白板内切换工具或折叠主栏时，也要收起已展开的绘制属性。
	const bool canvasDebugVisual = IsCanvasDebugVisualActive();
	// 外部渲染图上的 Close 不会回写交互实例，切走工具时须同时撤下源端的橡皮面板请求。
	if (owner_.policy.TrimForWhiteboard() && owner_.barState.eraserAttribute &&
		(stateMode.StateModeSelect != StateModeSelectEnum::IdtEraser || canvasDebugVisual || owner_.barState.fold))
		owner_.eraserAttribute.Close(owner_);
	if (stateMode.StateModeSelect != StateModeSelectEnum::IdtPen
		|| canvasDebugVisual
		|| owner_.barState.fold
		|| !preset[(int)BarButtonPresetEnum::Draw]->IsVisible())
	{
		owner_.barState.drawAttribute = false;
	}
	if (stateMode.StateModeSelect != StateModeSelectEnum::IdtShape
		|| canvasDebugVisual
		|| owner_.barState.fold
		|| !preset[(int)BarButtonPresetEnum::Geometry]->IsVisible())
	{
		owner_.barState.geometryAttribute = false;
	}
	if (owner_.barState.fold) owner_.barState.moreExpanded = false;
	// 折叠收起浮窗；Redo 仍可用时收成 2×1，而不是重新弹出。
	if (owner_.barState.fold) owner_.recallAttribute.Close(owner_);
}

namespace
{
	// 主栏已落地小尺寸档位：撤回外观改为两键常驻、无弹窗。
	bool IsCompactSizeBar(const BarUISetClass& owner)
	{
		return NormalizeBarSizeMode(owner.barStyle.appliedSizeMode.load(std::memory_order_acquire))
			== BarSizeMode::Compact;
	}

	bool IsCompactSelectionBar(const BarUISetClass& owner)
	{
		const auto controls = Inkeys::Drawing::Draw3::Bridge::ControlFactsFor(owner.ReadSceneFacts());
		return Inkeys::Drawing::Draw3::ShouldCompactDrawpadBar(owner.policy.TrimForWhiteboard(),
			GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtSelection,
			controls.hasContent, controls.laserHoldsBar);
	}

	void UpdateRecallDeadlineLocked(BarUISetClass& owner, Inkeys::UI::Bar::RecallChromeState before)
	{
		using namespace Inkeys::UI::Bar;
		if (RecallChromeNeedsIdleRestart(before, owner.recallChrome))
		{
			owner.ArmRecallChromeIdleDeadline();
			owner.ArmRecallChromeIdleTimer();
		}
		else if (!owner.recallChrome.settlePending && owner.recallChromeIdleArmed)
		{
			owner.recallChromeIdleArmed = false;
			owner.DisarmRecallChromeIdleTimer();
		}
	}

	void ApplyRecallAvailabilityLocked(BarUISetClass& owner,
		Inkeys::UI::Bar::RecallHistoryAvailability availability)
	{
		using namespace Inkeys::UI::Bar;
		const auto before = owner.recallChrome;
		owner.recallChrome = ApplyRecallChromeEvent(before, RecallChromeEvent::Availability, availability);
		UpdateRecallDeadlineLocked(owner, before);
	}

	void RefreshRecallAvailabilityLocked(BarUISetClass& owner)
	{
		const auto& facts = owner.ReadSceneFacts().facts;
		ApplyRecallAvailabilityLocked(owner, {facts.canUndo, facts.canRedo});
	}

	void ApplyRecallCommandResultLocked(BarUISetClass& owner, bool redo,
		Inkeys::UI::Bar::RecallHistoryAvailability clickAvailability, bool accepted)
	{
		using namespace Inkeys::UI::Bar;
		const auto before = owner.recallChrome;
		owner.recallChrome = ApplyRecallChromeCommandResult(before, redo, clickAvailability, accepted);
		UpdateRecallDeadlineLocked(owner, before);
	}

	bool EngageRecallCommand(BarUISetClass& owner, bool redo, bool popupCommand = false)
	{
		using namespace Inkeys::UI::Bar;
		RecallHistoryAvailability clickAvailability;
		bool commandEnabled = false;
		bool stalePopup = false;
		const auto trace = [&](const char* reason, int result = -1) {
			namespace Diag = Inkeys::Drawing::Draw3::HapticDiagnostics;
			if (Diag::Enabled() && owner.policy.TrimForWhiteboard())
				Diag::Log("whiteboard_history", "tid=%lu redo=%d popup=%d canUndo=%d canRedo=%d reason=%s result=%d",
					GetCurrentThreadId(), redo, popupCommand, clickAvailability.canUndo, clickAvailability.canRedo, reason, result);
		};
		{
			std::scoped_lock lock(owner.recallChromeMutex);
			RefreshRecallAvailabilityLocked(owner);
			clickAvailability = owner.recallChrome.availability;
			const auto view = ResolveRecallChrome(owner.recallChrome, IsCompactSelectionBar(owner), IsCompactSizeBar(owner));
			stalePopup = popupCommand && (!view.popupOpen || view.popupShowsRedo != redo);
			commandEnabled = RecallChromeCommandEnabled(clickAvailability, redo);
			if (!stalePopup && !commandEnabled) ApplyRecallCommandResultLocked(owner, redo, clickAvailability, false);
		}
		if (stalePopup) { trace("stale_popup"); return false; }
		if (!commandEnabled) { trace("disabled"); owner.UpdateRendering(false); return false; }
		// 撤回/重做会改变同页修订，连续点击只要求仍是原页。
		if (!owner.CanExecuteInputAction(redo ? "redo" : "undo", Inkeys::Drawing::Draw3::Bridge::SceneActionScope::Page))
		{
			trace("action_rejected");
			return false;
		}
		const auto result = Inkeys::Drawing::Draw3::PublishProductCommand(redo
			? Inkeys::Drawing::Draw3::Bridge::CommandType::Redo
			: Inkeys::Drawing::Draw3::Bridge::CommandType::Undo);
		trace(result == Inkeys::Drawing::Draw3::Bridge::CommandResult::Accepted ? "accepted" : "rejected", static_cast<int>(result));
		if (result != Inkeys::Drawing::Draw3::Bridge::CommandResult::Accepted)
		{
			{
				std::scoped_lock lock(owner.recallChromeMutex);
				ApplyRecallCommandResultLocked(owner, redo, clickAvailability, false);
			}
			owner.UpdateRendering(false);
			return false;
		}
		// 连点合并期间如果已让位，新的有效命令也必须先收起其他面板。
		const bool toggle = !popupCommand && owner.TryBeginToggle(BarToggleChannel::RecallAttribute);
		bool opening = false;
		{
			std::scoped_lock lock(owner.recallChromeMutex);
			opening = !popupCommand && !IsCompactSizeBar(owner) && !IsCompactSelectionBar(owner)
				&& !ResolveRecallChrome(owner.recallChrome).popupOpen;
		}
		if (opening) owner.PanelOpening(true);
		else if (toggle) owner.CollapseAuxiliaryPanels();
		{
			std::scoped_lock lock(owner.recallChromeMutex);
			ApplyRecallCommandResultLocked(owner, redo, clickAvailability, true);
		}
		owner.UpdateRendering(false);
		return true;
	}
}

Inkeys::UI::Bar::RecallChromeView BarUISetClass::RecallChromeView()
{
	std::scoped_lock lock(recallChromeMutex);
	return recallChromePresentation;
}
Inkeys::UI::Bar::RecallChromeView BarUISetClass::RecallChromeView(bool compactSelection)
{
	std::scoped_lock lock(recallChromeMutex);
	RefreshRecallAvailabilityLocked(*this);
	recallChromePresentation = Inkeys::UI::Bar::ResolveRecallChrome(recallChrome, compactSelection, IsCompactSizeBar(*this));
	return recallChromePresentation;
}

Inkeys::UI::Bar::RecallChromeView BarUISetClass::RecallChromeView(bool compactSelection,
	Inkeys::UI::Bar::RecallHistoryAvailability availability)
{
	std::scoped_lock lock(recallChromeMutex);
	ApplyRecallAvailabilityLocked(*this, availability);
	recallChromePresentation = Inkeys::UI::Bar::ResolveRecallChrome(recallChrome, compactSelection, IsCompactSizeBar(*this));
	return recallChromePresentation;
}

void BarUISetClass::NoteRecallHistoryAvailability(bool canUndo, bool canRedo)
{
	bool changed = false;
	{
		std::scoped_lock lock(recallChromeMutex);
		if (recallChrome.availability.canUndo == canUndo
			&& recallChrome.availability.canRedo == canRedo)
			return;
		ApplyRecallAvailabilityLocked(*this, { canUndo, canRedo });
		changed = true;
	}
	if (changed) UpdateRendering(false);
}

bool BarUISetClass::PollRecallChromeIdleTimer(unsigned& retryMs)
{
	retryMs = 0;
	std::scoped_lock lock(recallChromeMutex);
	if (!recallChrome.settlePending || !recallChromeIdleArmed)
		return false;
	const auto now = std::chrono::steady_clock::now();
	if (now >= recallChromeIdleDeadline) return true;
	auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
		recallChromeIdleDeadline - now).count();
	if (remaining < 1) remaining = 1;
	retryMs = static_cast<unsigned>(remaining);
	return false;
}

void BarUISetClass::ArmRecallChromeIdleDeadline()
{
	using namespace std::chrono;
	recallChromeIdleDeadline = steady_clock::now()
		+ duration_cast<steady_clock::duration>(duration<double>(
			Inkeys::UI::Bar::RecallChromeIdleSeconds));
	recallChromeIdleArmed = true;
}

void BarUISetClass::OpenRecallFromUndo()
{
	(void)EngageRecallCommand(*this, false);
}

void BarUISetClass::OpenRecallFromRedo()
{
	(void)EngageRecallCommand(*this, true);
}

void BarUISetClass::NoteRecallPopupRedo()
{
	OpenRecallFromRedo();
}

bool BarUISetClass::ActivateRecallPopupCommand()
{
	bool showsRedo = true;
	{
		std::scoped_lock lock(recallChromeMutex);
		RefreshRecallAvailabilityLocked(*this);
		const auto view = Inkeys::UI::Bar::ResolveRecallChrome(recallChrome, IsCompactSelectionBar(*this), IsCompactSizeBar(*this));
		if (!view.popupOpen) return false;
		showsRedo = view.popupShowsRedo;
	}
	return EngageRecallCommand(*this, showsRedo, true);
}

void BarUISetClass::YieldRecallToPanel()
{
	using namespace Inkeys::UI::Bar;
	{
		std::scoped_lock lock(recallChromeMutex);
		// barState 可能还没投影刚受理的命令，按交互所有者锁内的弹窗身份判断。
		const auto before = recallChrome;
		if (!ResolveRecallChrome(before).popupOpen || IsCompactSizeBar(*this) || IsCompactSelectionBar(*this)) return;
		const auto& facts = ReadSceneFacts().facts;
		recallChrome = ApplyRecallChromeEvent(before, RecallChromeEvent::YieldToPanel, {facts.canUndo, facts.canRedo});
		recallYieldPageEpoch = facts.pageEpoch;
		barState.recallAttribute = false;
		UpdateRecallDeadlineLocked(*this, before);
	}
	recallAttribute.ResetPointerFeedback();
	stowTab.ResetPointerFeedback();
}

void BarUISetClass::NoteRecallPopupDismissed()
{
	{
		std::scoped_lock lock(recallChromeMutex);
		RefreshRecallAvailabilityLocked(*this);
		recallChrome = Inkeys::UI::Bar::ApplyRecallChromeEvent(
			recallChrome, Inkeys::UI::Bar::RecallChromeEvent::Dismiss);
	}
	UpdateRendering(false);
}

bool BarUISetClass::ClearRecallForDrawing()
{
	bool changed = false;
	{
		std::scoped_lock lock(recallChromeMutex);
		const auto oldAvailability = recallChrome.availability;
		const auto before = recallChrome;
		recallChrome = Inkeys::UI::Bar::ApplyRecallChromeEvent(
			recallChrome, Inkeys::UI::Bar::RecallChromeEvent::SuppressPopup);
		// 短笔画可能在交互线程处理起笔前就已提交。
		if (before.yieldPending) UpdateRecallDeadlineLocked(*this, before);
		RefreshRecallAvailabilityLocked(*this);
		changed = oldAvailability.canUndo != recallChrome.availability.canUndo
			|| oldAvailability.canRedo != recallChrome.availability.canRedo
			|| before.layout != recallChrome.layout || before.hold != recallChrome.hold
			|| Inkeys::UI::Bar::ResolveRecallChrome(before,
				IsCompactSelectionBar(*this), IsCompactSizeBar(*this)).popupOpen;
	}
	const bool stowChanged = stowTab.ResetPointerFeedback();
	return recallAttribute.ResetPointerFeedback() || stowChanged || changed;
}

void BarUISetClass::SettleRecallChromeForWorkspace()
{
	{
		std::scoped_lock lock(recallChromeMutex);
		RefreshRecallAvailabilityLocked(*this);
		recallChrome = Inkeys::UI::Bar::ApplyRecallChromeEvent(
			recallChrome, Inkeys::UI::Bar::RecallChromeEvent::ReturnToDesktop);
	}
	recallAttribute.ResetPointerFeedback();
	stowTab.ResetPointerFeedback();
	UpdateRendering(false);
}

bool BarUISetClass::AdvanceRecallChromeIdle(double)
{
	{
		std::scoped_lock lock(recallChromeMutex);
		if (!recallChrome.settlePending || !recallChromeIdleArmed)
			return false;
		if (std::chrono::steady_clock::now() < recallChromeIdleDeadline)
			return false;
		if (recallChrome.yieldPending)
		{
			// 旧定时消息可能在换页或清空历史后才被消费，锁内复核并按新一页重新计时。
			const auto before = recallChrome;
			const auto& facts = ReadSceneFacts().facts;
			recallChrome = Inkeys::UI::Bar::ApplyRecallChromeEvent(before,
				Inkeys::UI::Bar::RecallChromeEvent::Availability, {facts.canUndo, facts.canRedo});
			if (recallYieldPageEpoch != facts.pageEpoch)
			{
				recallYieldPageEpoch = facts.pageEpoch;
				++recallChrome.idleResetSerial;
			}
			UpdateRecallDeadlineLocked(*this, before);
			if (!recallChrome.settlePending || recallChrome.idleResetSerial != before.idleResetSerial) return true;
		}
		recallChrome = Inkeys::UI::Bar::ApplyRecallChromeEvent(
			recallChrome, Inkeys::UI::Bar::RecallChromeEvent::IdleElapsed);
		recallChromeIdleArmed = false;
		DisarmRecallChromeIdleTimer();
	}
	recallAttribute.ResetPointerFeedback();
	stowTab.ResetPointerFeedback();
	return true;
}

namespace Inkeys::UI::Bar
{
	bool StartButtonHoverVisual(BarButtonClass& button) noexcept
	{
		return Inkeys::UI::UI3::StartButtonHoverVisual(button,
			button.preset == BarButtonPresetEnum::Divider);
	}

	bool StopButtonHoverVisual(BarButtonClass& button, bool immediate,
		bool preserveVisual) noexcept
	{
		return Inkeys::UI::UI3::StopButtonHoverVisual(button, immediate, preserveVisual,
			button.preset == BarButtonPresetEnum::Divider);
	}

	void ConfigureButtonVisualTargets(UIRendering& renderer, BarButtonClass& button,
		ButtonVisualLayoutKind layoutKind, double duration, double scale, bool direct,
		std::optional<double> iconHeightOverride, std::optional<double> fontTargetScale)
	{
		const auto metrics = ResolveButtonVisualMetrics(layoutKind);
		const double labelSize = button.LabelFontSize(metrics.primaryFontSizeDip);
		// 只为图形标签按实际宿主测量；其他按钮沿用网格字号。
		auto* measurement = button.preset == BarButtonPresetEnum::Geometry
			&& metrics.primarySlotWidthDip > 4 && labelSize > 0 ? &renderer : nullptr;
		Inkeys::UI::UI3::ConfigureButtonVisualTargets(button, layoutKind, duration, scale,
			direct, iconHeightOverride, fontTargetScale, labelSize, measurement);
	}

	ButtonAnimationResult AdvanceButtonVisual(BarButtonClass& button,
		const ButtonAnimationContext& frame, UiWordClass* secondary)
	{
		return Inkeys::UI::UI3::AdvanceButtonVisual(button, frame, secondary,
			button.preset == BarButtonPresetEnum::Divider);
	}

	ButtonHitSnapshot ResolveButtonHitSnapshot(BarButtonClass& button,
		const UiInheritClass& inherit) noexcept
	{
		return Inkeys::UI::UI3::ResolveButtonHitSnapshot(button, inherit,
			button.IsVisible() && button.button.enable.val && button.preset != BarButtonPresetEnum::Divider,
			button.state->state != WidgetState::Disable);
	}

	bool DrawButtonVisual(UIRendering& renderer,
		ID2D1DeviceContext* deviceContext, BarButtonClass& button,
		const UiInheritClass& inherit, const ButtonDrawOptions& options)
	{
		return Inkeys::UI::UI3::DrawButtonVisual(renderer, deviceContext, button, inherit,
			options, button.preset == BarButtonPresetEnum::Divider);
	}
}

namespace Inkeys::UI::Bar
{
	BarButtonListLayout ResolveBarButtonListLayout(
		const std::vector<std::shared_ptr<BarButtonClass>>& buttons,
		BarButtonListLayoutKind kind,
		const std::vector<std::shared_ptr<BarButtonClass>>& secondGroup,
		BarSizeMode sizeMode)
	{
		const auto& sizeMetrics = ResolveBarSizeMetrics(sizeMode);
		const bool compact = sizeMode == BarSizeMode::Compact;
		const ListLayoutMetrics listMetrics{ sizeMetrics.gap, sizeMetrics.one, sizeMetrics.two };
		ListLayoutSpec spec;
		spec.height = sizeMetrics.barHeight;
		std::vector<ListLayoutItem> items;
		std::vector<std::shared_ptr<BarButtonClass>> identities;
		auto Append = [&](const auto& group)
		{
			for (const auto& button : group)
			{
				if (!button) continue;
				const auto size = button->size.load();
				ListLayoutItem item;
				switch (size)
				{
				case ButtonSizeEnum::oneOne: item.columnSpan = 1; item.rowSpan = 1; break;
				case ButtonSizeEnum::twoOne: item.columnSpan = 2; item.rowSpan = 1; break;
				case ButtonSizeEnum::oneTwo: item.columnSpan = 1; item.rowSpan = 2; break;
				default: item.columnSpan = item.rowSpan = 2; break;
				}
				item.width = item.columnSpan == 2 ? sizeMetrics.two : sizeMetrics.one;
				item.height = item.rowSpan == 2 ? sizeMetrics.two : sizeMetrics.one;
				item.visible = button->IsVisible(); item.separator = button->preset == BarButtonPresetEnum::Divider;
				if (kind == BarButtonListLayoutKind::Main && button->id == Inkeys::BarButtonId::UserDivider)
				{
					item.width = 1.0;
					item.height = compact ? sizeMetrics.dividerHeight : 50.0;
					item.centerHeight = sizeMetrics.one;
					item.exclusiveColumn = !compact;
					item.columnSpan = 1;
					item.rowSpan = compact ? 1 : 2;
				}
				else if (kind == BarButtonListLayoutKind::GeometryGrid)
				{
					// 形状类别：大尺寸固定 2×2，小尺寸统一 1×1。
					item.columnSpan = item.rowSpan = compact ? 1 : 2;
					item.width = item.height = compact ? sizeMetrics.one : ButtonTwoSideDip;
				}
				else if (kind == BarButtonListLayoutKind::GroupedGrid)
				{
					if (size == ButtonSizeEnum::oneTwo) item.width = 10.0;
				}
				else if (kind == BarButtonListLayoutKind::SingleRow
					|| (compact && kind == BarButtonListLayoutKind::Main))
				{
					if (item.separator && compact && kind == BarButtonListLayoutKind::Main)
					{
						// 小尺寸主栏分割线：与大尺寸同语义，落在两按钮之间的间隙正中，不额外占宽；按 1×1 行高居中。
						item.width = ButtonFrameThicknessDip; item.height = sizeMetrics.dividerHeight;
						item.columnSpan = item.rowSpan = 1; item.centerHeight = sizeMetrics.one;
						item.columnBoundary = true;
					}
					else if (item.separator)
					{
						item.width = ButtonFrameThicknessDip; item.height = ButtonOneSideDip - 4;
						item.columnSpan = item.rowSpan = 1; item.centerHeight = ButtonOneSideDip;
					}
				}
				else if (size != ButtonSizeEnum::oneOne && size != ButtonSizeEnum::twoOne
					&& size != ButtonSizeEnum::twoTwo)
				{
					// 主栏边界线不占网格；尺寸与位置偏移仍由产品侧提供。
					item.columnBoundary = true; item.boundaryInsetX = ButtonGapDip / 2.0;
					item.width = 1.0; item.height = 50.0;
				}
				items.push_back(item); identities.push_back(button);
			}
		};
		Append(buttons);
		const auto firstEnd = items.size();
		if (kind == BarButtonListLayoutKind::GeometryGrid)
		{
			spec.kind = ListLayoutKind::FixedGrid;
			// 列数固定为一整行（大尺寸 6 个 2×2、小尺寸 12 个 1×1，宽度均为 445），
			// 图形不足一行时靠左排列，面板与顶栏宽度不随本类图形数量收窄。
			spec.columns = compact ? 12 : 6;
			if (compact) spec.cellColumnSpan = spec.cellRowSpan = 1;
		}
		else if (kind == BarButtonListLayoutKind::GroupedGrid)
		{
			// 列数使用原始快照长度（含空引用），分组边界也保留原快照的非空判定。
			const auto count = (std::max)(size_t{1}, buttons.size() + secondGroup.size());
			spec.kind = ListLayoutKind::GroupedGrid;
			// 小尺寸全部为 1×1：一行最多 10 个，列数随数量增长，保持接近方形。
			spec.columns = compact
				? (std::min)(10, (std::max)(1, static_cast<int>(std::ceil(std::sqrt(static_cast<double>(count)) * 1.5))))
				: 2 * (std::min)(5, (std::max)(1,
					static_cast<int>(std::ceil(std::sqrt(static_cast<double>(count))))));
			spec.minimumRows = 1;
			Append(secondGroup);
			const bool showDivider = !buttons.empty() && !secondGroup.empty();
			if (compact)
			{
				// 小尺寸列数不超过单行实际项数（两组分行时取较多的一组），避免两个按钮占三列宽。
				const std::size_t rowItems = showDivider
					? (std::max)(firstEnd, items.size() - firstEnd) : items.size();
				spec.columns = (std::min)(spec.columns, (std::max)(1, static_cast<int>(rowItems)));
			}
			spec.groups.push_back({0, firstEnd, spec.columns, false, compact ? 1 : 2, false});
			spec.groups.push_back({firstEnd, items.size(), spec.columns, showDivider, 1, showDivider});
		}
		else if (kind != BarButtonListLayoutKind::SingleRow && !compact)
		{
			spec.kind = ListLayoutKind::GroupedGrid; spec.packing = ListGridPacking::PairedRows;
		}
		// 小尺寸主栏走单行流：起步与间距 5，行中心 = 5 + 32.5/2 = 21.25，恰为 42.5 高的中线。
		// 小尺寸形状网格的定列格边取 1×1 边长。
		const auto packed = ResolveListLayout(items, spec, compact && kind == BarButtonListLayoutKind::GeometryGrid
			? ListLayoutMetrics{ sizeMetrics.gap, sizeMetrics.one, sizeMetrics.one } : listMetrics);
		BarButtonListLayout layout;
		layout.width = packed.width; layout.height = packed.height; layout.subColumns = packed.columns;
		layout.totalRows = packed.rows; layout.showDivider = packed.showDivider;
		layout.explicitRows = packed.groups.empty() ? packed.rows : packed.groups.front().endRow;
		for (const auto& p : packed.placements)
		{
			BarButtonListPlacement placement;
			placement.button = identities[p.itemIndex];
			placement.x = p.x; placement.y = p.y; placement.width = p.width; placement.height = p.height;
			placement.column = p.column; placement.row = p.row;
			placement.columnSpan = p.columnSpan; placement.rowSpan = p.rowSpan;
			placement.forced = p.groupIndex == 1;
			layout.placements.push_back(std::move(placement));
		}
		return layout;
	}
}

std::shared_ptr<const BarUISetClass::ExternalHits> BarUISetClass::CaptureExternalHits(
	std::uint64_t version, std::uint64_t layoutGeneration, const RECT& clip, double zoom,
	const Inkeys::UI::Bar::BarBottomDockHorizontalMapping& horizontal,
	const Inkeys::UI::Bar::BarBottomDockVerticalMapping& vertical)
{
	auto hits = std::make_shared<ExternalHits>();
	hits->version = version;
	hits->layoutGeneration = layoutGeneration;
	hits->clip = clip;
	hits->zoom = zoom;
	hits->horizontal = horizontal;
	hits->vertical = vertical;
	// 渲染图和交互实例的节点地址不同，只有已投影的按钮身份能跨实例交付。
	const auto captureButtons = [&](const auto& buttons) {
		for (const auto& button : buttons)
		{
			if (!button) continue;
			const auto hit = candidateButtonHits_.find(button.get());
			if (hit != candidateButtonHits_.end()) hits->buttonById.emplace(button->id,hit->second);
		}
	};
	captureButtons(barButtonSet.buttonList.Snapshot());
	const auto more = barButtonSet.GetMoreButtonSnapshot();
	captureButtons(more.explicitMore);
	captureButtons(more.forcedOverflow);
	hits->buttons = std::move(candidateInstanceHits_.buttons);
	hits->moreButtons = std::move(candidateInstanceHits_.moreButtons);
	hits->grip = candidateInstanceHits_.grip;
	hits->stow = candidateInstanceHits_.stow;
	hits->visiblePanels = std::move(candidateInstanceHits_.visiblePanels);
	for (const auto& entry : panelStack.DrawOrder())
	{
		hits->inputPriority[entry.id] = entry.inputPriority;
		if (candidateInstanceHits_.visiblePanelMask & (1u << entry.id))
			hits->panels[entry.id] = entry.panel->Candidate();
	}
	const auto visible = [&](BarPanelId id) { return hits->panels[static_cast<PanelId>(id)].visible; };
	if (visible(BarPanelId::DrawAttribute) || visible(BarPanelId::More)
		|| visible(BarPanelId::OverflowTooltip) || visible(BarPanelId::AnnotationTooltip))
	{
		for (const auto& [id, shape] : shapeMap)
			if (const auto it = candidateVisualHits_.find(shape.get()); it != candidateVisualHits_.end())
				hits->shapeMembers.emplace(id, it->second);
	}
	if (visible(BarPanelId::DrawAttribute))
	{
		using namespace Inkeys::UI::Bar;
		const auto& base = *shapeMap.at(BarUISetShapeEnum::DrawAttributeBar);
		const auto& region = *shapeMap.at(BarUISetShapeEnum::DrawAttributeBar_ThicknessSelect);
		const auto& adjust = *shapeMap.at(BarUISetShapeEnum::DrawAttributeBar_ThicknessAdjust);
		const auto& thumb = *shapeMap.at(BarUISetShapeEnum::DrawAttributeBar_ThicknessSliderThumb);
		const auto& popup = *shapeMap.at(BarUISetShapeEnum::DrawAttributeBar_ThicknessPreviewPopupSurface);
		hits->slider = CalculateBarThicknessPreviewGeometry(base,region,UiInheritClass(region.inhX,region.inhY),adjust,UiInheritClass(adjust.inhX,adjust.inhY));
		const bool hasThumb = thumb.w.val > 0 && thumb.h.val > 0;
		hits->overflowHintPresent = barState.drawAttributeBar.thicknessOverflowHintPresent;
		hits->thumbReady = hasThumb && thumb.pct.val >= 0.999999;
		hits->popupVisible = popup.w.val > 0 && popup.h.val > 0 && popup.pct.val > 0.000001;
		hits->dial = CalculateBarThicknessFineDialGeometry(hits->slider, hasThumb ? thumb.inhY + thumb.h.val/2 : hits->slider.sliderCenterY,
			base.inhY, base.inhY + base.h.val);
	}
	if (visible(BarPanelId::ColorPicker)) hits->picker = colorPicker.Snapshot();
	if (visible(BarPanelId::GeometryAttribute))
		hits->geometry = std::make_shared<Inkeys::UI::Bar::GeometryAttributePresentation>(geometryAttribute.frame_);
	if (visible(BarPanelId::EraserAttribute) || visible(BarPanelId::EraserMenu))
		hits->eraser = eraserAttribute.parts_.frame_;
	if (visible(BarPanelId::RecallAttribute)) hits->recall = recallAttribute.frame_;
	hits->eraserReordering = !eraserAttribute.motion_.reorderProgress_.IsSame();
	if (visible(BarPanelId::ConstructionPrompt))
	{
		hits->promptButtons = constructionPrompt.frame_.buttons;
		hits->promptIdentity = constructionPrompt.frame_.identity;
		hits->promptInput = constructionPrompt.frame_.input;
	}
	if (policy.showMainButton)
	{
		hits->indicatorZoom = statusIndicator.zoom_;
		for (const auto& item : statusIndicator.layout_.entries)
			if (item.role != Inkeys::UI::Bar::StatusIndicatorRole::None)
				hits->indicators.push_back(item);
	}
	return hits;
}

void BarUISetClass::AcceptExternalHits(std::shared_ptr<const ExternalHits> hits, POINT translation, POINT clientOrigin, double dpi)
{
	std::lock_guard lock(presentedButtonHitsMutex_);
	if (!hits || (presentedExternalHits_ && hits->version <= presentedExternalHits_->version)) return;
	presentedExternalHits_ = std::move(hits);
	presentedExternalTranslation_ = translation;
	presentedExternalOrigin_ = clientOrigin;
	presentedExternalDpi_ = dpi;
}

Inkeys::UI::Bar::BarExternalInputFrame BarUISetClass::CaptureInputFrame() const
{
	std::lock_guard lock(presentedButtonHitsMutex_);
	return {presentedExternalHits_,presentedExternalTranslation_,presentedExternalOrigin_,presentedExternalDpi_};
}
void BarUISetClass::BindInputFrame(const Inkeys::UI::Bar::BarExternalInputFrame& frame)
{
	const auto& hits = frame.hits;
	{
		std::scoped_lock lock(presentedButtonHitsMutex_, geometryAttribute.presentationMutex_,
			eraserAttribute.presentationMutex_, recallAttribute.presentationMutex_, constructionPrompt.mutex_);
		// 翻页让位和历史到期只发布快照，交互树的 StateUpdate 还可能在两次输入之间重写 hide。
		// 两个历史按钮均为固定单例，即使复用同一帧，按下、抬起也须按已受理的显隐判定。
		if (hits && hits->layoutGeneration == barButtonSet.LayoutGeneration())
		{
			for (const auto preset : {BarButtonPresetEnum::Recall, BarButtonPresetEnum::Redo})
			{
				auto* button = barButtonSet.preset[static_cast<int>(preset)];
				if (!button) continue;
				const auto it = hits->buttonById.find(button->id);
				if (it != hits->buttonById.end() && button->hide.load() == it->second.visible)
					button->hide = !it->second.visible;
			}
		}
		if (workerInputFrame_.hits == hits) return;
		workerInputFrame_ = frame;
		barStyle.zoom = hits->zoom;
		barStyle.dpiZoom = frame.dpi;
		// 溢出入口由渲染图按实际笔宽生成，输入使用此次接触绑定的可见版本。
		barState.drawAttributeBar.thicknessOverflowHintPresent = hits->overflowHintPresent;
		// 同一扩展按钮可以重复配置。相同 ID 按同一版本的主栏、显式 More、溢出序列对应。
		presentedButtonHits_.clear();
		std::map<std::string,decltype(hits->buttonById.cbegin())> nextHit;
		const auto bindButtons = [&](const auto& buttons) {
			for (const auto& button : buttons)
			{
				if (!button) continue;
				auto it = nextHit.try_emplace(button->id,hits->buttonById.lower_bound(button->id)).first;
				auto& next = it->second;
				if (next != hits->buttonById.end() && next->first == button->id)
				{
					presentedButtonHits_[button.get()] = next->second;
					++next;
				}
			}
		};
		bindButtons(barButtonSet.buttonList.Snapshot());
		const auto more = barButtonSet.GetMoreButtonSnapshot();
		bindButtons(more.explicitMore);
		bindButtons(more.forcedOverflow);
		// 属性面板的 Pointer 读取所属实例的已呈现成员；与同一批面板外框一起交付。
		const auto panel = [&](Panel& p, BarPanelId id) {
			p.SetCandidate(hits->panels[static_cast<PanelId>(id)]);
			p.CommitPresented();
		};
		panel(geometryAttribute.panel_, BarPanelId::GeometryAttribute);
		panel(eraserAttribute.parts_.panel_, BarPanelId::EraserAttribute);
		panel(eraserAttribute.parts_.menuPanel_, BarPanelId::EraserMenu);
		panel(recallAttribute.panel_, BarPanelId::RecallAttribute);
		panel(constructionPrompt.panel_, BarPanelId::ConstructionPrompt);
		geometryAttribute.presented_ = hits->geometry ? *hits->geometry : Inkeys::UI::Bar::GeometryAttributePresentation{};
		eraserAttribute.presented_ = hits->eraser.value_or(Inkeys::UI::Bar::EraserAttributePresentation{});
		eraserAttribute.reorderBlocksItems_ = hits->eraserReordering;
		recallAttribute.presented_ = hits->recall.value_or(Inkeys::UI::Bar::RecallAttributePresentation{});
		auto& prompt = constructionPrompt.presented_;
		prompt.visible = hits->panels[static_cast<PanelId>(BarPanelId::ConstructionPrompt)].visible;
		prompt.buttons = hits->promptButtons;
		prompt.identity = hits->promptIdentity;
		prompt.input = hits->promptInput;
		prompt.zoom = hits->zoom;
	}
	colorPicker.CommitPresented(hits->picker.value_or(ColorPickerSnapshot{}));
	barButtonSet.ReleaseRetiredLayoutInstances(hits->layoutGeneration);
}

namespace
{
	bool GeometryPaletteOwnsPoint(const PanelFrame& panel, const Inkeys::UI::Bar::GeometryAttributePresentation* frame, double x, double y)
	{
		// 调色层可以跨出父面板，只补入同一呈现帧的色板矩形，保留两者之间的透明空隙。
		return panel.visible && panel.blocksInput && frame && frame->paletteVisible
			&& frame->palette.Contains(x / frame->zoom, y / frame->zoom);
	}
}

Inkeys::UI::Bar::BarHit BarUISetClass::HitTestExternal(const ExternalHits& hits, POINT point, bool* auxiliary, bool* stowTab)
{
	using namespace Inkeys::UI::Bar;
	if (!PtInRect(&hits.clip, point)) return BarHit::None;
	const double zoom = hits.zoom;
	const auto pixel = [](const auto& p)
	{ return POINT{static_cast<LONG>(std::lround(p.logicalX)), static_cast<LONG>(std::lround(p.logicalY))}; };
	const POINT rigid = pixel(ResolveBarBottomDockRigidHitTestPoint(point.x, point.y, hits.horizontal, hits.vertical, zoom));
	const POINT body = pixel(ResolveBarBottomDockBodyHitTestPointFromRigid(rigid.x, rigid.y, hits.horizontal, hits.vertical, zoom));
	const POINT grip = pixel(ResolveBarBottomDockGripHitTestPointFromRigid(rigid.x, rigid.y, hits.horizontal, hits.vertical, zoom));
	{
		// 步骤提示条在凸起之上；其余面板与按钮都让位给凸起及其扩展点击区。
		const auto& prompt = hits.panels[static_cast<PanelId>(BarPanelId::ConstructionPrompt)];
		if (!prompt.OwnsPoint(rigid.x / zoom, rigid.y / zoom)
			&& HitTestStowTab(hits.stow, body.x / zoom, body.y / zoom))
		{
			if (stowTab) *stowTab = true;
			return BarHit::Button;
		}
	}
	if (BarStatusIndicatorPanel::HitTestEntries(hits.indicators, grip, hits.indicatorZoom))
		return BarHit::Button;
	// 面板栈仅提供固定的输入优先级；范围与坐标倍率全部取自同一候选。
	const auto containsPanel = [&](PanelId id)
	{
		const auto& frame = hits.panels[id];
		switch (static_cast<BarPanelId>(id))
		{
		case BarPanelId::GeometryAttribute:
			return frame.OwnsPoint(rigid.x, rigid.y) || GeometryPaletteOwnsPoint(frame, hits.geometry.get(), rigid.x, rigid.y);
		case BarPanelId::EraserAttribute: case BarPanelId::EraserMenu: case BarPanelId::RecallAttribute:
			return frame.OwnsPoint(rigid.x, rigid.y);
		case BarPanelId::BottomDockIndicator:
			return frame.OwnsPoint(point.x, point.y);
		case BarPanelId::Main:
			return frame.OwnsPoint(body.x / zoom, body.y / zoom);
		default:
			return frame.OwnsPoint(rigid.x / zoom, rigid.y / zoom);
		}
	};
	std::optional<PanelId> front;
	for (std::size_t i = 0; i < hits.panels.size(); ++i)
	{
		const auto id = static_cast<PanelId>(i);
		if (containsPanel(id) && (!front || hits.inputPriority[id] > hits.inputPriority[*front])) front = id;
	}
	const bool main = front == static_cast<PanelId>(BarPanelId::Main);
	const bool more = front == static_cast<PanelId>(BarPanelId::More);
	if (auxiliary) *auxiliary = front && !main;
	if (front && !main && !more) return BarHit::Panel;
	const auto contains = [zoom](const auto& list, POINT p)
	{
		return std::any_of(list.begin(), list.end(), [&](const auto& hit)
			{ return HitTestButton(hit, p.x / zoom, p.y / zoom); });
	};
	if ((more && contains(hits.moreButtons, rigid)) || (!more && (contains(hits.buttons, body)
		|| HitTestButton(hits.grip, grip.x / zoom, grip.y / zoom)))) return BarHit::Button;
	if (more || contains(hits.visiblePanels, rigid)) return BarHit::Panel;
	return main ? BarHit::Body : BarHit::None;
}

std::function<bool(POINT)> BarUISetClass::ExternalNavigationHit() const
{
	std::lock_guard lock(presentedButtonHitsMutex_);
	if (!presentedExternalHits_) return {};
	// 导航回调可晚于宿主销毁，只持有上屏版 CPU 命中与固定优先级。
	return [hits = presentedExternalHits_, translation = presentedExternalTranslation_](POINT point) {
		point.x -= translation.x;
		point.y -= translation.y;
		return HitTestExternal(*hits, point) != Inkeys::UI::Bar::BarHit::None;
	};
}

Inkeys::UI::Bar::BarHit BarUISetClass::HitTestInstance(POINT layoutPoint, bool* auxiliary, bool* stowTab) const
{
	using Inkeys::UI::Bar::BarHit;
	if (auxiliary) *auxiliary = false;
	if (stowTab) *stowTab = false;
	if (!committedPresentationAlpha.load(std::memory_order_acquire)) return BarHit::None;
	if (specTarget.Kind() == FrameTargetKind::ExternalContext)
	{
		std::shared_ptr<const ExternalHits> hits;
		{
			std::lock_guard lock(presentedButtonHitsMutex_);
			hits = presentedExternalHits_;
			layoutPoint.x -= presentedExternalTranslation_.x;
			layoutPoint.y -= presentedExternalTranslation_.y;
		}
		if (hits) return HitTestExternal(*hits, layoutPoint, auxiliary, stowTab);
	}
	for (;;)
	{
		const auto before = BottomDockPresentedSnapshot();
		const POINT rigid = BottomDockRigidHitTestPoint(layoutPoint);
		const POINT body = BottomDockBodyHitTestPointFromRigid(rigid);
		const POINT grip = BottomDockGripHitTestPointFromRigid(rigid);
		const double zoom = (std::max)(0.000001, before.zoom);
		std::uint32_t visiblePanels;
		{
			std::lock_guard lock(presentedButtonHitsMutex_);
			const auto& clip = presentedInstanceHits_.clip;
			if (clip && !PtInRect(&*clip, layoutPoint)) return BarHit::None;
			visiblePanels = presentedInstanceHits_.visiblePanelMask;
		}
		const auto front = FrontPresentedPanel(rigid.x, rigid.y, visiblePanels);
		BarHit result = BarHit::None;
		const bool main = front == static_cast<PanelId>(BarPanelId::Main);
		const bool more = front == static_cast<PanelId>(BarPanelId::More);
		const bool covered = front == static_cast<PanelId>(BarPanelId::BottomDockIndicator)
			|| front == static_cast<PanelId>(BarPanelId::ConstructionPrompt);
		if (!covered && HitTestStowTab(PresentedStowHit(), body.x / zoom, body.y / zoom)) result = BarHit::Button;
		else if (statusIndicator.HitTestPresented(grip)) result = BarHit::Button;
		else if (front && !main && !more) result = BarHit::Panel;
		else
		{
			std::lock_guard lock(presentedButtonHitsMutex_);
			const auto hits = [&](const auto& buttons, POINT point)
			{
				return std::any_of(buttons.begin(), buttons.end(), [&](const auto& button)
					{ return HitTestButton(button, point.x / zoom, point.y / zoom); });
			};
			if ((more && hits(presentedInstanceHits_.moreButtons, rigid))
				|| (!more && hits(presentedInstanceHits_.buttons, body))
				|| (!more && HitTestButton(presentedInstanceHits_.grip, grip.x / zoom, grip.y / zoom)))
				result = BarHit::Button;
			else if (more || hits(presentedInstanceHits_.visiblePanels, rigid)) result = BarHit::Panel;
			else if (main) result = BarHit::Body;
		}
		if (BottomDockPresentedSnapshot().serial == before.serial) return result;
	}
}

// 隐藏自检从已提交按钮的几何反算客户区中心，再经窗口注入真实接触。
bool BarUISetClass::TestExternalButtonPoint(unsigned id, POINT& client) const
{
	using namespace Inkeys::UI::Bar;
	std::lock_guard lock(presentedButtonHitsMutex_);
	if (!presentedExternalHits_) return false;
	const auto& hits = *presentedExternalHits_;
	const ButtonHitSnapshot* hit = nullptr;
	const bool main = id < 3 || id == 6;
	double x, y;
	if (id == 9)
	{
		// 灵敏度入口是自动粗细按钮右侧的独立区域，用已提交姿态计算中心。
		if (!hits.eraser || !hits.eraser->panelVisible) return false;
		const auto& r = hits.eraser->geometry.items[static_cast<int>(EraserAttributeItem::Extension)];
		if (r.Width() <= 0 || r.Height() <= 0) return false;
		x = (r.left + r.right) * 0.5 * hits.eraser->zoom;
		y = (r.top + r.bottom) * 0.5 * hits.eraser->zoom;
	}
	else if (id == 17 || id == 18)
	{
		// 17 为收纳凸起的可见部分，18 为其下方不绘制的扩展点击区。
		if (!hits.stow.tab.visible) return false;
		const auto& r = hits.stow.tab.boundsDip;
		x = (r.left + r.right) * 0.5 * hits.zoom;
		y = id == 17 ? r.top * hits.zoom + 6.0 * presentedExternalDpi_ : r.bottom * hits.zoom - 2.0;
	}
	else if (id == 12)
	{
		if (!hits.recall || !hits.recall->panelVisible) return false;
		const auto& r = hits.recall->geometry.items[0];
		x = (r.left + r.right) * 0.5 * hits.recall->zoom;
		y = (r.top + r.bottom) * 0.5 * hits.recall->zoom;
	}
	else
	{
		if (main)
		{
			const auto button = id == 0 ? Inkeys::BarButtonId::Draw : id == 1 ? Inkeys::BarButtonId::Eraser :
				id == 2 ? Inkeys::BarButtonId::Recall : Inkeys::BarButtonId::Geometry;
			const auto found = hits.buttonById.find(std::string(button));
			if (found == hits.buttonById.end()) return false;
			hit = &found->second;
		}
		else if (id == 14 || id == 15 || id == 16)
		{
			if (!hits.geometry) return false;
			const auto& geometry = *hits.geometry;
			hit = &geometry.hits[id == 14 ? GeometryCloseButton : id == 15 ? GeometryColorButton : GeometrySwatchBegin];
			// 自检必须命中主面板左侧的真实色块，不能退化为面板内点击。
			if (id == 16 && (!geometry.paletteVisible || EraserRectCenterX(geometry.items[GeometrySwatchBegin]) >= geometry.panel.left))
				return false;
		}
		else if (id == 13)
		{
			if (!hits.promptInput) return false;
			hit = &hits.promptButtons[3]; // 构造提示的取消按钮。
		}
		else if (id == 8 || id == 10)
		{
			if (!hits.picker) return false;
			hit = id == 8 ? &hits.picker->close : &hits.picker->palette;
		}
		else
		{
			if ((id > 7 && !(id == 11 && hits.overflowHintPresent)) || !hits.panels[static_cast<PanelId>(BarPanelId::DrawAttribute)].visible) return false;
			const auto key = id == 11 ? BarUISetShapeEnum::DrawAttributeBar_ThicknessOverflowInfoHit :
				id == 4 ? BarUISetShapeEnum::DrawAttributeBar_ThicknessSliderHit :
				id == 7 ? BarUISetShapeEnum::DrawAttributeBar_ColorSelect12 :
				id == 3 ? BarUISetShapeEnum::DrawAttributeBar_ColorSelect2 : BarUISetShapeEnum::DrawAttributeBar_ColorSelect3;
			const auto found = hits.shapeMembers.find(key);
			if (found == hits.shapeMembers.end()) return false;
			hit = &found->second;
		}
		if (!hit->visible || !hit->enabled) return false;
		const auto& r = hit->boundsDip;
		x = (r.left + r.right) * 0.5 * hits.zoom;
		y = (r.top + r.bottom) * 0.5 * hits.zoom;
	}
	if (main)
	{
		x = MapBarBottomDockBodyPixelX(x, hits.horizontal, hits.zoom);
		y = MapBarBottomDockBodyPixelY(y, hits.vertical, hits.zoom);
	}
	else
	{
		x += hits.horizontal.rigidOverlayTranslationXDip * hits.zoom;
		y += hits.vertical.rigidOverlayTranslationYDip * hits.zoom;
	}
	client = {static_cast<LONG>(std::lround(x)) + presentedExternalTranslation_.x,
		static_cast<LONG>(std::lround(y)) + presentedExternalTranslation_.y};
	return true;
}

bool BarUISetClass::HitTestPresentedButton(const BarButtonClass& button,
	double x, double y) const
{
	std::lock_guard lock(presentedButtonHitsMutex_);
	const auto& current = workerInputFrame_.hits ? workerInputFrame_.hits : presentedExternalHits_;
	if (current && current->layoutGeneration != barButtonSet.LayoutGeneration()) return false;
	if (current && !workerInputFrame_.hits)
	{
		const auto [first,last] = current->buttonById.equal_range(button.id);
		return std::any_of(first,last,[&](const auto& item) { return Inkeys::UI::UI3::HitTestButton(item.second,x,y); });
	}
	const auto hit = presentedButtonHits_.find(&button);
	return hit != presentedButtonHits_.end() && Inkeys::UI::UI3::HitTestButton(hit->second, x, y);
}

const Panel* BarUISetClass::PanelForShape(const UiShapeClass& shape) const
{
	const std::pair<BarUISetShapeEnum, const Panel*> panels[] = {
		{BarUISetShapeEnum::MainBar, &mainPanel}, {BarUISetShapeEnum::MorePanel, &morePanel},
		{BarUISetShapeEnum::DrawAttributeBar, &drawAttributePanel},
		{BarUISetShapeEnum::DrawAttributeBar_ThicknessAnnotationPopup, &annotationTooltipPanel},
		{BarUISetShapeEnum::DrawAttributeBar_ThicknessOverflowPopup, &overflowTooltipPanel}
	};
	for (const auto& [id, panel] : panels)
		if (const auto it = shapeMap.find(id); it != shapeMap.end() && it->second.get() == &shape) return panel;
	return colorPicker.Shape(ColorPickerPart::Panel).get() == &shape ? &colorPickerPanel : nullptr;
}

bool BarUISetClass::HitTestPresentedShape(const UiShapeClass& shape,double x,double y) const
{
	std::lock_guard lock(presentedButtonHitsMutex_);
	const auto& current = workerInputFrame_.hits ? workerInputFrame_.hits : presentedExternalHits_;
	if (current)
	{
		if (const auto panel = PanelForShape(shape))
			for (const auto& entry : panelStack.DrawOrder())
				if (entry.panel == panel) return current->panels[entry.id].OwnsPoint(x,y);
		if (const auto& picker = current->picker; picker)
		{
			if (colorPicker.Shape(ColorPickerPart::Palette).get() == &shape) return HitTestButton(picker->palette,x,y);
			if (colorPicker.Shape(ColorPickerPart::Tone).get() == &shape) return HitTestButton(picker->tone,x,y);
			if (colorPicker.Shape(ColorPickerPart::Close).get() == &shape) return HitTestButton(picker->close,x,y);
		}
		for (const auto& [id, member] : shapeMap)
			if (member.get() == &shape)
			{
				const auto hit = current->shapeMembers.find(id);
				return hit != current->shapeMembers.end() && Inkeys::UI::UI3::HitTestButton(hit->second,x,y);
			}
		return false;
	}
	if (const auto panel = PanelForShape(shape))
		return std::isfinite(x) && std::isfinite(y) && panel->Presented().OwnsPoint(x, y);
	const auto hit=presentedVisualHits_.find(&shape);
	return hit!=presentedVisualHits_.end() && Inkeys::UI::UI3::HitTestButton(hit->second,x,y);
}

std::optional<PanelId> BarUISetClass::FrontPresentedPanel(double x, double y, std::uint32_t mask) const
{
	if (!std::isfinite(x) || !std::isfinite(y)) return std::nullopt;
	for (;;)
	{
		const auto before = BottomDockPresentedSnapshot();
		const double zoom = (std::max)(0.000001, before.zoom);
		const auto front = panelStack.FrontPanelIf([&](const PanelStackEntry& entry) {
			if (!(mask & (1u << entry.id))) return false;
			const auto id = static_cast<BarPanelId>(entry.id);
			{
				std::lock_guard lock(presentedButtonHitsMutex_);
				const auto& current = workerInputFrame_.hits ? workerInputFrame_.hits : presentedExternalHits_;
				if (current)
				{
					const auto& hits = *current;
					double px = x, py = y;
					if (id == BarPanelId::Main)
					{
						const auto p = Inkeys::UI::Bar::ResolveBarBottomDockBodyHitTestPointFromRigid(x,y,hits.horizontal,hits.vertical,hits.zoom);
						px = p.logicalX; py = p.logicalY;
					}
					if (id != BarPanelId::GeometryAttribute && id != BarPanelId::EraserAttribute
						&& id != BarPanelId::EraserMenu && id != BarPanelId::RecallAttribute)
					{ px /= hits.zoom; py /= hits.zoom; }
					return hits.panels[entry.id].OwnsPoint(px,py) || (id == BarPanelId::GeometryAttribute
						&& GeometryPaletteOwnsPoint(hits.panels[entry.id], hits.geometry.get(), px, py));
				}
			}
			PanelFrame frame;
			double px = x, py = y;
			switch (id)
			{
			case BarPanelId::GeometryAttribute:
				{
					std::lock_guard lock(geometryAttribute.presentationMutex_); frame = geometryAttribute.panel_.Presented();
					if (GeometryPaletteOwnsPoint(frame, &geometryAttribute.presented_, px, py)) return true;
				} break;
			case BarPanelId::EraserAttribute: case BarPanelId::EraserMenu:
				{ std::lock_guard lock(eraserAttribute.presentationMutex_); frame = entry.panel->Presented(); } break;
			case BarPanelId::RecallAttribute:
				{ std::lock_guard lock(recallAttribute.presentationMutex_); frame = recallAttribute.panel_.Presented(); } break;
			case BarPanelId::ConstructionPrompt:
				{ std::lock_guard lock(constructionPrompt.mutex_); frame = constructionPrompt.panel_.Presented(); px /= constructionPrompt.presented_.zoom; py /= constructionPrompt.presented_.zoom; } break;
			case BarPanelId::BottomDockIndicator:
				// 原生直移会重定位旧像素；范围继续取同一 seqlock 快照，不能读未重定位的副本。
				frame.visible = before.indicatorVisible && before.indicatorOccluding;
				frame.interaction.bounds = {static_cast<double>(before.indicatorBounds.left), static_cast<double>(before.indicatorBounds.top),
					static_cast<double>(before.indicatorBounds.right), static_cast<double>(before.indicatorBounds.bottom)};
				px = std::lround(x + before.horizontalMapping.rigidOverlayTranslationXDip * before.zoom);
				py = std::lround(y + before.rigidTranslationDip * before.zoom);
				break;
			default:
				{ std::lock_guard lock(presentedButtonHitsMutex_); frame = entry.panel->Presented(); }
				if (id == BarPanelId::Main)
				{
					const auto point = BottomDockBodyHitTestPointFromRigid({static_cast<LONG>(x), static_cast<LONG>(y)});
					px = point.x; py = point.y;
				}
				px /= zoom; py /= zoom;
				break;
			}
			return frame.OwnsPoint(px, py);
		});
		if (BottomDockPresentedSnapshot().serial == before.serial) return front;
	}
}
bool BarUISetClass::HitTestPresentedShape(const UiSuperellipseClass& shape,double x,double y) const
{
	std::lock_guard lock(presentedButtonHitsMutex_);
	const auto hit=presentedVisualHits_.find(&shape);
	return hit!=presentedVisualHits_.end() && Inkeys::UI::UI3::HitTestButton(hit->second,x,y);
}

void BarUISetClass::PreparePresentedButtonHits(const StateModeClass& /*stateMode*/, double frameZoom)
{
	if (frameZoom <= 0) frameZoom = static_cast<double>(barStyle.zoom);
	candidateInstanceHits_ = {};
	std::unordered_map<const BarButtonClass*, Inkeys::UI::UI3::ButtonHitSnapshot> next;
	auto Add = [&](const std::shared_ptr<BarButtonClass>& button, bool more)
	{
		if (!button) return;
		auto hit = Inkeys::UI::Bar::ResolveButtonHitSnapshot(*button,
			UiInheritClass(button->button.inhX, button->button.inhY));
		hit.visible = hit.visible && !barState.fold && (!more || barState.moreExpanded);
		if (hit.visible) (more ? candidateInstanceHits_.moreButtons : candidateInstanceHits_.buttons).push_back(hit);
		next.emplace(button.get(), hit);
	};
	for (const auto& button : barButtonSet.buttonList.Snapshot()) Add(button, false);
	const auto more = barButtonSet.GetMoreButtonSnapshot();
	for (const auto& button : more.explicitMore) Add(button, true);
	for (const auto& button : more.forcedOverflow) Add(button, true);
	candidateInstanceHits_.stow = stowTab.CandidateHit();
	// 透明 hit area 的 pct=0 是有意设计，沿用原 IsClick 几何语义；可用性仍由交互调用方门控。
	std::unordered_map<const void*,Inkeys::UI::UI3::ButtonHitSnapshot> visualHits;
	for (Panel* panel : {&mainPanel, &morePanel, &colorPickerPanel, &annotationTooltipPanel,
		&overflowTooltipPanel, &drawAttributePanel}) panel->SetCandidate(PanelFrame{});
	auto SetPanel = [&](Panel& panel, const UiShapeClass& shape, const ButtonHitSnapshot& hit)
	{
		const auto& r = hit.boundsDip;
		// 与原命中表共用 FLOAT 舍入与 DIP 容差；透明 hit area 不以 pct 判断可用性。
		PanelFrame frame;
		frame.interaction = {{r.left, r.top, r.right, r.bottom}, hit.radiusX, hit.radiusY,
			PanelHitGeometry::RoundedWithPixelTolerance, 1, true};
		frame.visible = hit.visible && hit.enabled;
		const RECT bounds = RenderingAttribute::GetWeigetRect(shape, frameZoom);
		frame.visualBounds = {static_cast<double>(bounds.left), static_cast<double>(bounds.top),
			static_cast<double>(bounds.right), static_cast<double>(bounds.bottom)};
		panel.SetCandidate(frame);
		if (!shape.enable.val || shape.pct.val <= 0)
			for (const auto& entry : panelStack.DrawOrder())
				if (entry.panel == &panel) candidateInstanceHits_.visiblePanelMask &= ~(1u << entry.id);
	};
	for(const auto& [id,shape]:shapeMap)if(shape)
	{
		const auto hit = Inkeys::UI::UI3::ResolveShapeHitSnapshot(*shape,
			UiInheritClass(shape->inhX,shape->inhY),
			// 新面板独立发布命中，原透明控件不再接受输入。
			id < BarUISetShapeEnum::GeometryAttributeBar || id > BarUISetShapeEnum::GeometryAttributeBar_Close);
		if ((id == BarUISetShapeEnum::DrawAttributeBar_PenTypeMenu
			|| id == BarUISetShapeEnum::DrawAttributeBar_ThicknessSliderThumb
			|| id == BarUISetShapeEnum::DrawAttributeBar_ThicknessPreviewPopupSurface)
			&& shape->enable.val && shape->pct.val > 0) candidateInstanceHits_.visiblePanels.push_back(hit);
		if (const auto panel = PanelForShape(*shape)) SetPanel(*const_cast<Panel*>(panel), *shape, hit);
		else visualHits.emplace(shape.get(), hit);
	}
	for (const auto& shape : colorPicker.Shapes())
	{
		const auto hit = ResolveShapeHitSnapshot(*shape, {shape->inhX, shape->inhY});
		if ((shape == colorPicker.Shape(ColorPickerPart::Preview) || shape == colorPicker.Shape(ColorPickerPart::HoldHint))
			&& shape->enable.val && shape->pct.val > 0)
			candidateInstanceHits_.visiblePanels.push_back(hit);
		if (shape == colorPicker.Shape(ColorPickerPart::Panel)) SetPanel(colorPickerPanel, *shape, hit);
		else visualHits.emplace(shape.get(), hit);
	}
	for(const auto& [id,shape]:superellipseMap)if(shape)
	{
		Inkeys::UI::UI3::ButtonHitSnapshot hit;
		hit.boundsDip=D2D1::RectF(static_cast<FLOAT>(shape->inhX),static_cast<FLOAT>(shape->inhY),
			static_cast<FLOAT>(shape->inhX+shape->w.val),static_cast<FLOAT>(shape->inhY+shape->h.val));
		hit.visible=shape->w.val>0 && shape->h.val>0;hit.enabled=true;
		hit.superellipseExponent=shape->n?static_cast<double>(shape->n->val):0.0;
		if (id == BarUISetSuperellipseEnum::MainButton && policy.showMainButton
			&& shape->enable.val && shape->pct.val > 0) candidateInstanceHits_.grip = hit;
		visualHits.emplace(shape.get(),hit);
	}
	// 分配和几何整理在 seqlock 奇数区之外完成，提交段只交换已经构造好的表。
	candidateButtonHits_=std::move(next);candidateVisualHits_=std::move(visualHits);
}

void BarUISetClass::PublishPresentedButtonHits()
{
	std::lock_guard lock(presentedButtonHitsMutex_);
	std::swap(presentedInstanceHits_, candidateInstanceHits_);
	presentedButtonHits_.swap(candidateButtonHits_);presentedVisualHits_.swap(candidateVisualHits_);
	for (Panel* panel : {&mainPanel, &morePanel, &colorPickerPanel, &annotationTooltipPanel,
		&overflowTooltipPanel, &bottomDockIndicatorPanel, &drawAttributePanel}) panel->CommitPresented();
	colorPicker.CommitPresented(colorPicker.Snapshot());
}

module;

#include "../../IdtMain.h"
#include "../../IdtConfiguration.h"
#include "../Input/ShortcutBindings.h"
#include "../UI/StartupPreview.Effect.h"

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <stdexcept>
#include <utility>
#include <vector>

export module Inkeys.Other.Config;

import Inkeys.UI.Bar.Metrics;
import Inkeys.UI.Bar.PanelLayoutModel;

using namespace Inkeys::UI::UI3;

export namespace Inkeys
{
	inline constexpr int ThemeModeDark = 1;
	inline constexpr int ThemeModeLight = 2;

	// 主题配置只接受 1/2；旧配置缺失或异常值统一回退深色。
	constexpr int NormalizeThemeMode(int themeMode) noexcept
	{
		return themeMode == ThemeModeLight ? ThemeModeLight : ThemeModeDark;
	}

	constexpr bool ThemeModeUsesDarkStyle(int themeMode) noexcept
	{
		return NormalizeThemeMode(themeMode) == ThemeModeDark;
	}

	// 常驻表面透明度（百分比）：背景 0 表示跟随主题默认值，其余与内容透明度均限制在 30~100。
	inline constexpr int ResidentOpacityMinimumPercent = 30;
	inline constexpr int ResidentOpacityMaximumPercent = 100;
	inline constexpr int ResidentBackgroundOpacityThemeDefault = 0;
	inline constexpr int ResidentContentOpacityDefault = 100;

	constexpr int NormalizeResidentBackgroundOpacity(int percent) noexcept
	{
		if (percent == ResidentBackgroundOpacityThemeDefault) return percent;
		if (percent < ResidentOpacityMinimumPercent) return ResidentOpacityMinimumPercent;
		return percent > ResidentOpacityMaximumPercent ? ResidentOpacityMaximumPercent : percent;
	}

	constexpr int NormalizeResidentContentOpacity(int percent) noexcept
	{
		if (percent < ResidentOpacityMinimumPercent) return ResidentOpacityMinimumPercent;
		return percent > ResidentOpacityMaximumPercent ? ResidentOpacityMaximumPercent : percent;
	}

	enum class CanvasCacheTier { Auto = 0, Low = 1, Medium = 2, High = 3, Custom = 4 };

	struct CanvasCacheCustomLimits
	{
		static constexpr int UndoMinMB = 8;
		static constexpr int UndoMaxMB = 512;
		static constexpr int CompositionMinMB = 24;
		static constexpr int CompositionMaxMB = 1024;
	};

	struct CanvasCacheCustomValues { int undoMB, compositionMB; };
	struct CanvasCacheDeviceInfo
	{
		std::optional<std::uint64_t> physicalBytes, adapterBytes, primaryPixels;
		bool warp = false, win7 = false;
	};
	struct CanvasCacheBudget
	{
		std::uint64_t undoBytes;
		std::uint32_t undoMaxEntries;
		std::uint64_t compositionBytes;
	};

	constexpr CanvasCacheBudget ResolveCanvasCacheBudget(CanvasCacheTier tier, CanvasCacheCustomValues custom,
		const CanvasCacheDeviceInfo& info) noexcept
	{
		constexpr std::uint64_t mib = 1024 * 1024, gib = 1024 * mib;
		if (tier == CanvasCacheTier::Auto && !info.win7 && !info.warp &&
			info.physicalBytes && info.adapterBytes && info.primaryPixels)
		{
			// 适配器内存含共享系统内存，核显通常远高于 800 MiB；低档只留给内存或显存确实紧张的设备。
			if (*info.physicalBytes < 7 * gib / 2 || *info.adapterBytes < 800 * mib) tier = CanvasCacheTier::Low;
			else if (*info.physicalBytes >= 16 * gib && *info.adapterBytes >= 4 * gib &&
				*info.primaryPixels >= 3840ull * 2160 * 9 / 10) tier = CanvasCacheTier::High;
		}
		switch (tier)
		{
		case CanvasCacheTier::Low: return {32 * mib, 10, 96 * mib};
		case CanvasCacheTier::High: return {128 * mib, 40, 384 * mib};
		case CanvasCacheTier::Custom:
		{
			using Limits = CanvasCacheCustomLimits;
			const int undo = std::clamp(custom.undoMB, Limits::UndoMinMB, Limits::UndoMaxMB);
			const int composition = std::clamp(custom.compositionMB, Limits::CompositionMinMB, Limits::CompositionMaxMB);
			return {undo * mib, static_cast<std::uint32_t>(std::clamp((undo * 20 + 32) / 64, 4, 128)), composition * mib};
		}
		default: return {64 * mib, 20, 192 * mib};
		}
	}

	enum class Draw3PresentationPreference { Automatic, DirectComposition, Win7Dwm, Ulw };
	enum class Draw3WhiteboardPresentationPreference { Automatic, DirectComposition, Manual };
	enum class Draw3InputPreference { Automatic, RealTimeStylus, Pointer, MouseCompatibility };
	// 自动 / 硬件加速 / 兼容一：硬件优先、失败回退 WARP；兼容一另对硬件设备强制兼容上传；软件加速：直接使用 WARP。
	// 存储值固定：兼容一追加为 3，下拉显示顺序由设置页映射（自动/硬件/兼容一/软件）。
	enum class Draw3RenderAccelerationPreference { Automatic, Hardware, Software, HardwareCompatibility };
	// 硬件加速可用时的适配器偏好：自动（主显示器适配器优先，再按枚举顺序）、优先核显、优先独显。
	enum class Draw3AdapterPreference { Automatic, Integrated, Discrete };

	// 合成时机对齐下拉框：始终、关闭、仅 UpdateLayeredWindow、仅 Win7dwm、仅 DirectComposition，
	// 背后是三个后端各自的配置键（Ulw/Win7Dwm/DcompCompositionAlign）。
	struct Draw3CompositionAlignChoice
	{
		bool ulw = true;
		bool win7Dwm = true;
		bool dcomp = true;
	};

	constexpr int Draw3CompositionAlignIndex(bool ulw, bool win7Dwm, bool dcomp) noexcept
	{
		if (ulw && win7Dwm && dcomp) return 0;
		if (!ulw && !win7Dwm && !dcomp) return 1;
		if (ulw && !win7Dwm && !dcomp) return 2;
		if (!ulw && win7Dwm && !dcomp) return 3;
		if (!ulw && !win7Dwm && dcomp) return 4;
		// 只有手改配置才会出现其它组合：下拉框不选中任何项，原值保留到用户重新选择。
		return -1;
	}

	constexpr Draw3CompositionAlignChoice Draw3CompositionAlignFromIndex(int index) noexcept
	{
		return { index == 0 || index == 2, index == 0 || index == 3, index == 0 || index == 4 };
	}

	enum class ConfigUploadMode
	{
		NoUpload,
		Upload
	};

	// 颜色和纹理一次发布/复制，异步配置快照不能混用两次选择的字段。
	struct WhiteboardThemePreference
	{
		std::uint32_t backgroundRgb = 0x123B32;
		std::uint32_t pattern = 0;
		friend bool operator==(const WhiteboardThemePreference&, const WhiteboardThemePreference&) = default;
	};

	// value 缺失表示尚未载入。无法识别的原文单独保留，不能当成旧版或用户主动清空。
	struct ShortcutBindingPreferences
	{
		std::optional<Input::Bindings::Config> value;
		std::optional<Json::Value> unsupported;
	};

	namespace BarButtonId
	{
		inline constexpr char UserDivider[] = "Inkeys.Bar.UserDivider";
		inline constexpr char Divider[] = "Inkeys.Bar.Divider";
		inline constexpr char MoreBoundary[] = "Inkeys.Bar.MoreBoundary";
		inline constexpr char Select[] = "Inkeys.Bar.Select";
		inline constexpr char Draw[] = "Inkeys.Bar.Draw";
		inline constexpr char Eraser[] = "Inkeys.Bar.Eraser";
		inline constexpr char Geometry[] = "Inkeys.Bar.Geometry";
		inline constexpr char Recall[] = "Inkeys.Bar.Recall";
		inline constexpr char Redo[] = "Inkeys.Bar.Redo";
		inline constexpr char Clean[] = "Inkeys.Bar.Clean";
		inline constexpr char Whiteboard[] = "Inkeys.Bar.Whiteboard";
		inline constexpr char Freeze[] = "Inkeys.Bar.Freeze";
		inline constexpr char EndShow[] = "Inkeys.Bar.EndShow";
		inline constexpr char Setting[] = "Inkeys.Bar.Setting";
	}

// 与 ButtonSizeEnum 对应的配置侧尺寸枚举，JSON 使用同名字符串。
		enum class BarButtonSizeKind
		{
			TwoTwo,
			TwoOne,
			OneTwo,
			OneOne
		};

		// A1/A2 固定区：只存 Id 与 Size；Visible 不进配置。
		struct BarFixedButtonLayoutEntry
		{
			bool operator==(const BarFixedButtonLayoutEntry&) const = default;
			std::string Id;
			BarButtonSizeKind Size = BarButtonSizeKind::TwoTwo;
		};

		// B 扩展区：Id + Size + 用户显隐。
		struct BarExtensionButtonLayoutEntry
		{
			bool operator==(const BarExtensionButtonLayoutEntry&) const = default;
			std::string Id;
			BarButtonSizeKind Size = BarButtonSizeKind::TwoTwo;
			bool Visible = true;
		};

		namespace BarComponentId
		{
			inline constexpr char Explorer[] = "Component.ShortcutButton.Appliance.Explorer";
			inline constexpr char Taskmgr[] = "Component.ShortcutButton.Appliance.Taskmgr";
			inline constexpr char Control[] = "Component.ShortcutButton.Appliance.Control";
			inline constexpr char Desktop[] = "Component.ShortcutButton.System.Desktop";
			inline constexpr char LockWorkStation[] = "Component.ShortcutButton.System.LockWorkStation";
			inline constexpr char Keyboardesc[] = "Component.ShortcutButton.Keyboard.Keyboardesc";
			inline constexpr char KeyboardAltF4[] = "Component.ShortcutButton.Keyboard.KeyboardAltF4";
			inline constexpr char NamePicker[] = "Component.ShortcutButton.RollCall.NamePicker";
			inline constexpr char ClassislandSettings[] = "Component.ShortcutButton.Linkage.ClassislandSettings";
			inline constexpr char ClassislandProfile[] = "Component.ShortcutButton.Linkage.ClassislandProfile";
			inline constexpr char ClassislandClassswap[] = "Component.ShortcutButton.Linkage.ClassislandClassswap";
		}

		// 兼容旧单数组 ButtonLayout 的读取形态（仅迁移使用）。
		struct BarLegacyButtonLayoutEntry
		{
			std::string Id;
			bool Visible = true;
		};

		template <typename ElementT>
		class ConfigSequence
		{
		public:
			using ElementType = ElementT;

			ConfigSequence() = default;
			ConfigSequence(std::initializer_list<ElementT> valuesIn) : values(valuesIn) {}
			explicit ConfigSequence(std::vector<ElementT> valuesIn) : values(std::move(valuesIn)) {}
			ConfigSequence(const ConfigSequence& other) : values(other.Snapshot()) {}

			ConfigSequence& operator=(const ConfigSequence& other)
			{
				if (this != &other) Replace(other.Snapshot());
				return *this;
			}

			std::vector<ElementT> Snapshot() const
			{
				// 序列化及外部读取都先取得一致快照，避免观察到修改中的半成品。
				std::shared_lock lock(rwMutex);
				return values;
			}

			void Replace(std::vector<ElementT> valuesIn)
			{
				// 完整的新序列只在独占锁内一次性替换。
				std::unique_lock lock(rwMutex);
				values = std::move(valuesIn);
			}

		private:
			mutable std::shared_mutex rwMutex;
			std::vector<ElementT> values;
		};

		// 自定义序列类型可特化该适配器，向配置层提供一致快照和事务式替换。
		template <typename SequenceT>
		struct ConfigSequenceAdapter;

		template <typename ElementT>
		struct ConfigSequenceAdapter<ConfigSequence<ElementT>>
		{
			using ElementType = ElementT;

			static std::vector<ElementT> Snapshot(const ConfigSequence<ElementT>& sequence)
			{
				return sequence.Snapshot();
			}

			static void Replace(ConfigSequence<ElementT>& sequence, std::vector<ElementT> values)
			{
				sequence.Replace(std::move(values));
			}
		};

		inline BarButtonSizeKind DefaultSizeForBarButtonId(std::string_view id)
		{
			if (id == BarButtonId::Divider || id == BarButtonId::UserDivider) return BarButtonSizeKind::OneTwo;
			if (id == BarButtonId::Whiteboard || id == BarButtonId::Freeze)
				return BarButtonSizeKind::TwoOne;
			return BarButtonSizeKind::TwoTwo;
		}

inline bool IsFixedButtonsA1Id(std::string_view id)
			{
				// Divider 不进 A1 配置；仅在 A1|B / B|A2 交界由运行时注入。
				return id == BarButtonId::Select
					|| id == BarButtonId::Draw
					|| id == BarButtonId::Eraser
					|| id == BarButtonId::Geometry
					|| id == BarButtonId::Recall
					|| id == BarButtonId::Clean;
			}

			inline bool IsRuntimeBoundaryDividerId(std::string_view id)
			{
				return id == BarButtonId::Divider;
			}

		inline constexpr bool IsFixedButtonsA2Id(std::string_view id)
		{
			return id == BarButtonId::Whiteboard || id == BarButtonId::Freeze
				|| id == BarButtonId::EndShow;
		}

		inline bool IsOfficialFixedBarButtonId(std::string_view id)
		{
			return IsFixedButtonsA1Id(id) || IsFixedButtonsA2Id(id);
		}

		// 官方按钮 ID 必须以 Inkeys. 开头（当前形如 Inkeys.Bar.Select）。
		inline bool IsOfficialBarButtonIdPrefix(std::string_view id)
		{
			constexpr std::string_view kPrefix = "Inkeys.";
			return id.size() > kPrefix.size() && id.substr(0, kPrefix.size()) == kPrefix;
		}

		// 点分 ID：至少两段，形如 xxx.xxx 或 xxx.xxx.xxx；不允许首尾点或空段。
		inline bool IsDottedBarButtonId(std::string_view id)
		{
			if (id.empty() || id.front() == '.' || id.back() == '.') return false;

			bool sawDot = false;
			bool segmentNonEmpty = false;
			for (const char ch : id)
			{
				if (ch == '.')
				{
					if (!segmentNonEmpty) return false;
					sawDot = true;
					segmentNonEmpty = false;
					continue;
				}
				segmentNonEmpty = true;
			}

			return sawDot && segmentNonEmpty;
		}

		// 扩展/插件按钮：点分 ID，且不得占用官方 Inkeys. 前缀。
		inline bool IsExtensionBarButtonId(std::string_view id)
		{
			return IsDottedBarButtonId(id) && !IsOfficialBarButtonIdPrefix(id);
		}

inline ConfigSequence<BarFixedButtonLayoutEntry> MakeDefaultFixedButtonsA1()
			{
				return {
					{ BarButtonId::Select, BarButtonSizeKind::TwoTwo },
					{ BarButtonId::Draw, BarButtonSizeKind::TwoTwo },
					{ BarButtonId::Geometry, BarButtonSizeKind::TwoTwo },
					{ BarButtonId::Eraser, BarButtonSizeKind::TwoTwo },
					{ BarButtonId::Recall, BarButtonSizeKind::TwoTwo },
					{ BarButtonId::Clean, BarButtonSizeKind::TwoTwo },
				};
			}

		inline ConfigSequence<BarExtensionButtonLayoutEntry> MakeDefaultExtensionButtons()
		{
			return {
				{ BarButtonId::MoreBoundary, BarButtonSizeKind::TwoTwo, true },
				{ BarButtonId::Setting, BarButtonSizeKind::TwoTwo, true },
			};
		}

		inline ConfigSequence<BarFixedButtonLayoutEntry> MakeDefaultFixedButtonsA2()
		{
			return {
				{ BarButtonId::Whiteboard, BarButtonSizeKind::TwoOne },
				{ BarButtonId::Freeze, BarButtonSizeKind::TwoTwo },
				{ BarButtonId::EndShow, BarButtonSizeKind::TwoTwo },
			};
		}

		inline std::vector<BarFixedButtonLayoutEntry> DeriveCompactFixedButtonsA1(std::vector<BarFixedButtonLayoutEntry> entries)
		{
			const auto recall = std::find_if(entries.begin(), entries.end(),
				[](const auto& entry) { return entry.Id == BarButtonId::Recall; });
			// 派生使用已规范化的大尺寸 A1，保留分割线与其余按钮的原有顺序。
			if (recall != entries.end()) entries.insert(recall + 1, BarFixedButtonLayoutEntry{ BarButtonId::Redo });
			return entries;
		}

		inline ConfigSequence<BarFixedButtonLayoutEntry> MakeDefaultCompactFixedButtonsA1()
		{
			return ConfigSequence<BarFixedButtonLayoutEntry>(DeriveCompactFixedButtonsA1(MakeDefaultFixedButtonsA1().Snapshot()));
		}

		inline ConfigSequence<BarFixedButtonLayoutEntry> MakeDefaultCompactFixedButtonsA2()
		{
			return MakeDefaultFixedButtonsA2();
		}

		struct BarLayoutConfigValues
		{
			std::vector<BarFixedButtonLayoutEntry> a1;
			std::vector<BarFixedButtonLayoutEntry> a2;
			std::vector<BarFixedButtonLayoutEntry> compactA1 = MakeDefaultCompactFixedButtonsA1().Snapshot();
			std::vector<BarFixedButtonLayoutEntry> compactA2 = MakeDefaultCompactFixedButtonsA2().Snapshot();
			std::vector<BarExtensionButtonLayoutEntry> extension;
			bool operator==(const BarLayoutConfigValues& other) const
			{
				return a1 == other.a1 && a2 == other.a2 && compactA1 == other.compactA1
					&& compactA2 == other.compactA2 && extension == other.extension;
			}
		};
	}

export namespace Inkeys::ConfigDetail
{
	[[nodiscard]] constexpr bool ResolveDefaultLargeScreenDevice(bool primaryHasTouch,
		bool physicalSizeAvailable, int widthCm, int heightCm) noexcept
	{
		// 将 35 英寸 16:9 对角线换算为面积；尺寸未知时仍要求主屏有触摸映射。
		constexpr double diagonalCm = 35.0 * 2.54;
		constexpr double referenceAreaCm2 = diagonalCm * diagonalCm * 16 * 9 / (16 * 16 + 9 * 9);
		return primaryHasTouch && (!physicalSizeAvailable
			|| static_cast<double>(widthCm) * heightCm > referenceAreaCm2);
	}

	// 启动时冻结硬件缺省；schema 只读缓存，不能触发硬件枚举或读取用户 PaintDevice。
	void SetDefaultLargeScreenDevice(bool largeScreen) noexcept;
	[[nodiscard]] bool GetDefaultLargeScreenDevice() noexcept;

	void WriteHiddenConfigValue(Json::Value& parent, const char* name, const Json::Value& value, bool writeFile);
	void AppendConfigUploadValue(std::string& result, const std::string& key, std::string value, bool writeReferer, bool stripGuidBraces = false);

	template <typename T>
	struct ConfigSourceBinding
	{
		const T* value;
		std::shared_mutex* mutex;
	};

	template <typename T>
	ConfigSourceBinding<T> BindConfigSource(const T* value, std::shared_mutex* mutex)
	{
		return { value, mutex };
	}

	template <typename T>
	class ConfigReadOnlyValue
	{
	public:
		explicit ConfigReadOnlyValue(T value) : fixedValue(std::move(value)) {}
		explicit ConfigReadOnlyValue(const T* value) : ConfigReadOnlyValue(ConfigSourceBinding<T>{ value, nullptr }) {}
		explicit ConfigReadOnlyValue(ConfigSourceBinding<T> sourceIn) : source(sourceIn)
		{
			if (!source.value) throw std::invalid_argument("Config source must not be null");
		}

		T Snapshot() const
		{
			if (!source.value) return fixedValue;
			// 构造时仅保存地址；输出时在来源锁内复制，编码和 I/O 不持来源锁。
			// 调用 Config 前须释放来源锁，锁顺序为 Config -> 来源。
			if (source.mutex)
			{
				std::shared_lock lock(*source.mutex);
				return *source.value;
			}
			return *source.value;
		}

	private:
		T fixedValue{};
		ConfigSourceBinding<T> source{ nullptr, nullptr };
	};
}

namespace Inkeys::ConfigDetail
{
	template <typename HandlerT>
	class SchemaWalker
	{
	public:
		explicit SchemaWalker(HandlerT& handlerIn) : handler(handlerIn) {}

		template <typename GroupT, typename FnT>
		void BeginGroup(const char* name, GroupT& group, FnT&& fn)
		{
			handler.EnterGroup(name);
			fn(group);
			handler.LeaveGroup();
		}

		template <typename ValueT>
		void Value(const char* name, ValueT& value, const ValueT& defaultValue, bool canReadFromDocument, Inkeys::ConfigUploadMode uploadMode, const char* uploadName)
		{
			handler.HandleValue(name, value, defaultValue, canReadFromDocument, uploadMode, uploadName);
		}

		template <typename T>
		void HiddenValue(const char* name, ConfigReadOnlyValue<T>& value, bool writeFile, bool writeReferer, const char* uploadName)
		{
			handler.HandleHiddenValue(name, value, writeFile, writeReferer, uploadName);
		}

	private:
		HandlerT& handler;
	};
}

#define INKEYS_CONFIG_SCHEMA(GROUP, X, H) \
	GROUP(Config, \
		X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, AutoClean, false) \
		X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, AllowMultipleInstances, false) \
	) \
	GROUP(Info, \
		H(true, true, "id", std::wstring, UserId, &::userId) \
		H(true, false, "ev", std::wstring, EditionVersion, &::editionVersion) \
		H(true, true, "ed", std::wstring, EditionDate, &::editionDate) \
		H(true, true, "pa", std::wstring, ProgramArchitecture, &::programArchitecture) \
		H(true, false, "NaN", std::wstring, TargetArchitecture, &::targetArchitecture) \
		H(true, true, "we", std::wstring, WindowsEdition, &::windowsEdition) \
	) \
GROUP(UI, \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, FrameRate, 60) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, TopSleepTime, 3) \
			/* 桌面/PPT 绘制时 Drawpad 保留底行与 NonRude（兼容自动隐藏任务栏升起，但无法屏蔽边缘手势）；默认全屏。 */ \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, DesktopCanvasNonFullscreen, false) \
			GROUP(Setting, \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, DarkMode, false) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, EntryAnimation, 1) \
				/* 设置窗口背景动态模糊（Win10 RS4+ accent 模糊）：0=关闭（不透明底色）、1=透明度标准、2=透明度高。 */ \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, BackdropBlur, 1) \
			) \
			GROUP(Bar, \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, RightClickClose, false) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<double>, Zoom2, 1.0) \
				/* 大屏设备默认按任务栏基础量缩放，其余设备默认关闭；界面尺寸默认统一为大尺寸。 */ \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, UseTaskbarHeightAsScaleBase, ConfigDetail::GetDefaultLargeScreenDevice() ? 1 : 0) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, StartupPlacement, 0) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, SelectAndClickThroughMode, 0) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, IconOrder, 0) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, ExpandDirectionAdjustment, 1) \
				GROUP(Workspace, \
					GROUP(Ppt, \
						X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, AutoDockMask, 1) \
						X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, Direction, 0) \
					) \
				) \
				GROUP(AutoCollapse, \
					X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, Drawing, 0) \
					X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, Erasing, 0) \
					X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, Dragging, 0) \
					X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, OutsideClick, 0) \
				) \
				X(ConfigUploadMode::NoUpload, "NaN", ConfigSequence<BarFixedButtonLayoutEntry>, FixedButtonsA1, MakeDefaultFixedButtonsA1()) \
				X(ConfigUploadMode::NoUpload, "NaN", ConfigSequence<BarExtensionButtonLayoutEntry>, ExtensionButtons, MakeDefaultExtensionButtons()) \
				X(ConfigUploadMode::NoUpload, "NaN", ConfigSequence<BarFixedButtonLayoutEntry>, FixedButtonsA2, MakeDefaultFixedButtonsA2()) \
				X(ConfigUploadMode::NoUpload, "NaN", ConfigSequence<BarFixedButtonLayoutEntry>, CompactFixedButtonsA1, MakeDefaultCompactFixedButtonsA1()) \
				X(ConfigUploadMode::NoUpload, "NaN", ConfigSequence<BarFixedButtonLayoutEntry>, CompactFixedButtonsA2, MakeDefaultCompactFixedButtonsA2()) \
				GROUP(Panels, \
					GROUP(Draw, \
						X(ConfigUploadMode::NoUpload, "NaN", ConfigSequence<std::string>, ColorRows, Inkeys::UI::Bar::DefaultList(Inkeys::UI::Bar::PanelListId::DrawColors)) \
						X(ConfigUploadMode::NoUpload, "NaN", ConfigSequence<std::string>, PenTypes, Inkeys::UI::Bar::DefaultList(Inkeys::UI::Bar::PanelListId::DrawPenTypes)) \
						X(ConfigUploadMode::NoUpload, "NaN", ConfigSequence<std::string>, ThicknessBrush, Inkeys::UI::Bar::DefaultList(Inkeys::UI::Bar::PanelListId::DrawThicknessBrush)) \
						X(ConfigUploadMode::NoUpload, "NaN", ConfigSequence<std::string>, ThicknessHighlighter, Inkeys::UI::Bar::DefaultList(Inkeys::UI::Bar::PanelListId::DrawThicknessHighlighter)) \
						X(ConfigUploadMode::NoUpload, "NaN", ConfigSequence<std::string>, ThicknessLaser, Inkeys::UI::Bar::DefaultList(Inkeys::UI::Bar::PanelListId::DrawThicknessLaser)) \
					) \
					GROUP(Geometry, \
						X(ConfigUploadMode::NoUpload, "NaN", ConfigSequence<std::string>, Pages, Inkeys::UI::Bar::DefaultList(Inkeys::UI::Bar::PanelListId::GeometryPages)) \
						X(ConfigUploadMode::NoUpload, "NaN", ConfigSequence<std::string>, Regular, Inkeys::UI::Bar::DefaultList(Inkeys::UI::Bar::PanelListId::GeometryRegular)) \
						X(ConfigUploadMode::NoUpload, "NaN", ConfigSequence<std::string>, Solid, Inkeys::UI::Bar::DefaultList(Inkeys::UI::Bar::PanelListId::GeometrySolid)) \
						X(ConfigUploadMode::NoUpload, "NaN", ConfigSequence<std::string>, CoordinateFunction, Inkeys::UI::Bar::DefaultList(Inkeys::UI::Bar::PanelListId::GeometryCoordinateFunction)) \
					) \
					GROUP(Eraser, \
						X(ConfigUploadMode::NoUpload, "NaN", ConfigSequence<std::string>, Sizes, Inkeys::UI::Bar::DefaultList(Inkeys::UI::Bar::PanelListId::EraserSizes)) \
						X(ConfigUploadMode::NoUpload, "NaN", ConfigSequence<std::string>, Actions, Inkeys::UI::Bar::DefaultList(Inkeys::UI::Bar::PanelListId::EraserActions)) \
					) \
				) \
				GROUP(ShortcutButton, \
					GROUP(Appliance, \
						X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Explorer, false) \
						X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Taskmgr, false) \
						X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Control, false) \
					) \
					GROUP(System, \
						X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Desktop, false) \
						X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, LockWorkStation, false) \
					) \
					GROUP(Keyboard, \
						X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Keyboardesc, false) \
						X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, KeyboardAltF4, false) \
					) \
					GROUP(RollCall, \
						X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, NamePicker, false) \
					) \
					GROUP(Linkage, \
						X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, ClassislandSettings, false) \
						X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, ClassislandProfile, false) \
						X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, ClassislandClassswap, false) \
					) \
				) \
			) \
		) \
	GROUP(Application, \
		/* Language 为 -1 表示尚未确定，启动时按系统语言补齐；保存值沿用旧地区索引。 */ \
		X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, Language, -1) \
		X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, StartUp, false) \
		/* 教学安全模式（崩溃处理方式）：0 提示并重启（默认）、1 静默重启、2 直接退出。 */ \
		X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, TeachingSafetyMode, 0) \
		/* 崩溃重启或非正常结束后再次启动时恢复已持久化的墨迹；开启时三场景逐笔追加写入。 */ \
		X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, CrashRecoverInk, true) \
		GROUP(Update, \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Enable, true) \
			/* 频道随上报信息发送（原 Info.ch）；字符串字段只能经 GetUpdateTarget/SetUpdate* 加锁访问。 */ \
			X(ConfigUploadMode::Upload, "ch", std::string, Channel, "LTS") \
			/* 空串表示尚未确定，启动时按程序架构补齐。 */ \
			X(ConfigUploadMode::NoUpload, "NaN", std::string, Architecture, "") \
		) \
		GROUP(Shortcut, \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, NamePreset, 0) \
			X(ConfigUploadMode::NoUpload, "NaN", std::wstring, CustomName, L"") \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, CorrectLnk, true) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, CreateLnk, false) \
		) \
		GROUP(WhiteboardShortcut, \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, NamePreset, 0) \
			X(ConfigUploadMode::NoUpload, "NaN", std::wstring, CustomName, L"") \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, CorrectLnk, true) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, CreateLnk, false) \
		) \
		/* 日志：保留天数 0=永不清理（自定义 1..3650），总量上限 MB 0=无限制（自定义 1..102400），等级 0 调试..4 关闭；越界回默认。 */ \
		GROUP(Logging, \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, RetentionDays, 7) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, MaxSizeMB, 0) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, Threshold, 1) \
		) \
	) \
	GROUP(Input, \
		GROUP(Shortcuts, \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, ToggleAnnotation, true) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Undo, true) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, RedoY, true) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, RedoShiftZ, true) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Clear, true) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Freeze, true) \
			X(ConfigUploadMode::NoUpload, "NaN", ShortcutBindingPreferences, Bindings, ShortcutBindingPreferences{}) \
		) \
	) \
	GROUP(Drawing, \
		/* 0 大屏触摸 1 普通设备；缺省按启动时冻结的大屏判定。 */ \
		X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, PaintDevice, ConfigDetail::GetDefaultLargeScreenDevice() ? 0 : 1) \
		X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, FrameRate, 120) \
		X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, MultiTouchEnabled, true) \
		X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, InkPredictionMode, 2) \
		/* 多指绘图按工具的子项，只在 MultiTouchEnabled 开启时生效；激光笔子项沿用 Laser.MultiTouchEnabled。 */ \
		GROUP(MultiTouchTools, \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Pen, true) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Highlighter, true) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Eraser, true) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Shape, true) \
		) \
		GROUP(LiveTaper, \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Enabled, true) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Mouse, true) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Touch, true) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Pen, true) \
		) \
		/* 形状纠正：抬笔后自动纠正手绘的形状；关闭后不做识别计算，运行中切换即时生效。 */ \
		X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, ShapeCorrection, true) \
		/* 直线拉直：抬笔后把意图为直线的单笔普通笔迹换成直线；与形状纠正互相独立，运行中切换即时生效。 */ \
		X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, LineStraightening, true) \
		/* 停留纠正：书写中停笔约 1 秒就地拉直直线或纠正形状，可继续拖动、抬笔进入编辑；与上面两项完全独立，运行中切换即时生效。 */ \
		X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, DwellCorrection, true) \
		/* 后台识别优先级：0 低（默认，书写与平移时暂停识别计算、识别线程低于普通优先级）、1 标准（普通优先级、照常计算）；只影响纠正出现的快慢。 */ \
		X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, RecognitionPriority, 0) \
		/* 设备性能看板：关闭后绘制线程不累加、不写盘；数据只存本机 Inkeys/Memory，不上传。 */ \
		X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, DevicePerformanceRecording, true) \
		/* 画布粒子效果：总开关默认关闭；Direction 0 向左上、1 向右上；Limit 0 低、1 中、2 高、3 极致，默认中；子项保留各自选择。 */ \
		GROUP(Particles, \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Enabled, false) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, Direction, 0) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, Limit, 1) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, LaserTrail, true) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, LaserDissolve, true) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, ClearDissolve, true) \
		) \
		GROUP(Laser, \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, MultiTouchEnabled, false) \
			/* 点击光波不属于画布粒子效果，独立开关。 */ \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, ClickWaveEnabled, true) \
		) \
		GROUP(Whiteboard, \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<WhiteboardThemePreference>, DefaultTheme, WhiteboardThemePreference{}) \
			GROUP(PanInertia, \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Enabled, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Mouse, false) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Touchpad, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Touch, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Pen, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, PenTail, false) \
			) \
		) \
		GROUP(Haptics, \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Drawing, true) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Buttons, true) \
		) \
		GROUP(Cursor, \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, MouseStyle, 0) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, PenStyle, 0) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, Mouse, -1) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, Touch, -1) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, ScreenPen, -1) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, Tablet, -1) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, InjectedMouseAsTablet, false) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, DotHideOnContact, 1) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, PenOpacity, 50) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, HighlightPenFillOpacity, 50) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, DotOpacity, 25) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, HighlightDotFillOpacity, 50) \
		) \
		GROUP(Eraser, \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, Shape, 0) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, CursorPattern, 0) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, CursorTheme, 0) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Automatic, true) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, BaseDiameterDip, 32) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, Sensitivity, 1) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, MouseLeft, -1) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, MouseRight, -1) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, Touch, -1) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, PenTip, -1) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, PenTail, -1) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, PenTipResponse, -1) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, PenTailResponse, -1) \
		) \
		GROUP(PalmEraser, \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Enabled, ConfigDetail::GetDefaultLargeScreenDevice()) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, ThresholdPercent, 100) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, RecognitionWindowMs, 150) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, ParallelWriting, true) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, Shape, -1) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, SizeMode, 0) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, SizeMethodCircle, 0) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, SizeMethodRectangle, 0) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, SizeMethodSquare, 0) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, SizeMultiplierPercent, 100) \
			GROUP(Tools, \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Pen, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, HardPen, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Highlighter, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Laser, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Eraser, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Shape, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Brush, true) \
			) \
		) \
	) \
	GROUP(Storage, \
		GROUP(CanvasCache, \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, Tier, static_cast<int>(CanvasCacheTier::Auto)) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, CustomUndoMB, 64) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, CustomCompositionMB, 192) \
		) \
	) \
	GROUP(Experimental, \
		GROUP(Inkeys3, \
			GROUP(Draw3, \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, InterruptedStrokeReconnect, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, InterruptedStrokeReconnectTouch, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, InterruptedStrokeReconnectPenTail, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, TouchContactAreaAssistance, false) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, PresentationMode, static_cast<int>(Draw3PresentationPreference::Automatic)) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, WhiteboardPresentationMode, static_cast<int>(Draw3WhiteboardPresentationPreference::Automatic)) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, InputMode, static_cast<int>(Draw3InputPreference::Automatic)) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, RenderAcceleration, static_cast<int>(Draw3RenderAccelerationPreference::Automatic)) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, AdapterPreference, static_cast<int>(Draw3AdapterPreference::Automatic)) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, EnableZhaoxinCompatibility, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, EnableWaitableWait, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, EnableUlwAsyncReadback, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, EnableUlwMultiStepCommit, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, UlwCompositionAlign, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Win7DwmCompositionAlign, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, DcompCompositionAlign, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, UnthrottledMouseMoveWhileDrawing, false) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, GpuSchedulingPriority, 1) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, DisablePowerThrottling, true) \
			) \
			GROUP(ConsoleOutput, \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, PptCOM, false) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Draw3, false) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, ShapeRecognition, false) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Haptics, false) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, TouchArea, false) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Cursor, false) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, CanvasPan, false) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, ContactArea, false) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, InputTrace, false) \
			) \
			GROUP(UI3, \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, ThemeMode, ThemeModeDark) 				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, BackgroundOpacity, ResidentBackgroundOpacityThemeDefault) 				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, ContentOpacity, ResidentContentOpacityDefault) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, SizeMode, 0) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, AllowFractionalFontSize, false) \
				GROUP(StartupPreview, \
					X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Enable, ::StartupPreviewEnabledDefault) \
					X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, Effect, static_cast<int>(::Inkeys::UI::StartupPreviewEffect::Shimmer)) \
					X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<double>, CachedStartupBarWidthDip, ::StartupPreviewCachedWidthDefaultDip) \
					X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<double>, CachedStartupBarWidthDipCompact, ::StartupPreviewCachedWidthCompactDefaultDip) \
				) \
				GROUP(Debug, \
					X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Enable, false) \
					X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, ShowFrameRate, false) \
					X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, DelayWaitingOperations, false) \
				) \
				GROUP(EdgeLighting, \
					X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Enable, true) \
					X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Dynamic, false) \
				) \
				GROUP(Animation, \
					X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Enable, true) \
					X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<double>, SpeedRate, 1.0) \
				) \
				GROUP(StatusIndicator, \
					X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Enable, true) \
					X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, PptSlideshow, true) \
					X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, SuperTop, true) \
					X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, NewVersion, true) \
				) \
			) \
		) \
	) \
	GROUP(PlugIn, \
		GROUP(PPTHelper, \
			/* 总开关只在启动时读取；关闭后不加载 PptCOM，不识别放映。 */ \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Enable, true) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, AutoTakeOver, false) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, AutoTakeOverOnce, true) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, AutoTakeOverExpand, true) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, IdleFadeSeconds, 10) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, IdleFadeBottomPair, true) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, IdleFadeMiddlePair, true) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, IdleFadeMainBar, false) \
			/* PPT 控件显示、记忆位置、位置与缩放。 */ \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, MemoryWidgetPosition, true) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, ShowBottomBoth, true) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, ShowMiddleBoth, false) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, ShowBottomMiddle, true) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<double>, BottomBothWidth, 0.0) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<double>, BottomBothHeight, 0.0) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<double>, MiddleBothWidth, 0.0) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<double>, MiddleBothHeight, 0.0) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<double>, BottomMiddleWidth, 0.0) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<double>, BottomMiddleHeight, 0.0) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<double>, BottomSideBothWidgetScale, 1.0) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<double>, BottomSideMiddleWidgetScale, 1.0) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<double>, MiddleSideBothWidgetScale, 1.0) \
			GROUP(Tentative, \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, EnablePageButtonLongPress, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, PageButtonLongPressMouse, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, PageButtonLongPressTouch, false) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, PageButtonLongPressPen, true) \
			) \
		) \
		GROUP(SuperTop, \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Enable, false) \
		) \
		/* DDB 的 interaction_configuration.json 仍由外部进程读取，此处只保存 Inkeys 侧偏好。 */ \
		GROUP(DesktopDrawpadBlocker, \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Enable, false) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, RunAsAdmin, false) \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<int>, SleepTime, 5000) \
			GROUP(Intercept, \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, SeewoWhiteboard3Floating, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, SeewoWhiteboard5Floating, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, SeewoWhiteboard5CFloating, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, SeewoPincoSideBarFloating, false) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, SeewoPincoDrawingFloating, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, SeewoPPTFloating, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, SeewoIwbAssistantFloating, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, YiouBoardFloating, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, AiClassFloating, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, ClassInXFloating, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, IntelligentClassFloating, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, ChangYanFloating, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, ChangYan5Floating, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Iclass30SidebarFloating, false) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Iclass30Floating, true) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, SeewoDesktopSideBarFloating, false) \
				X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, SeewoDesktopDrawingFloating, true) \
			) \
		) \
		/* 第三方插件：总开关默认关；只有列在 Enabled 里的插件才加载；AutoDisabled 每项为“ID|原因编号|详情”。 */ \
		GROUP(ThirdParty, \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, Enable, false) \
			X(ConfigUploadMode::NoUpload, "NaN", ConfigSequence<std::string>, Enabled, std::vector<std::string>{}) \
			X(ConfigUploadMode::NoUpload, "NaN", ConfigSequence<std::string>, AutoDisabled, std::vector<std::string>{}) \
		) \
	)

namespace Inkeys
{
	/*
	示例：

	Inkeys::Config cfg;
	cfg.ReadMini({ "PlugIn.PPTHelper" });
	bool enabled = cfg.PlugIn.PPTHelper.autoTakeOver.load();

	新增项时，只需要在下面的 schema 里继续写这一处：
	GROUP(...)
		X(...)
	*/
	export class Config
	{
	public:
	#define INKEYS_CONFIG_DECLARE_GROUP(groupName, ...) struct groupName##_Node { __VA_ARGS__ } groupName;
	#define INKEYS_CONFIG_DECLARE_VALUE(uploadMode, uploadName, valueType, valueName, defaultValue) valueType valueName{ defaultValue };
	#define INKEYS_CONFIG_DECLARE_H_VALUE(writeFile, writeReferer, uploadName, valueType, valueName, source) ConfigDetail::ConfigReadOnlyValue<valueType> valueName{ source };
		INKEYS_CONFIG_SCHEMA(INKEYS_CONFIG_DECLARE_GROUP, INKEYS_CONFIG_DECLARE_VALUE, INKEYS_CONFIG_DECLARE_H_VALUE)
		#undef INKEYS_CONFIG_DECLARE_GROUP
		#undef INKEYS_CONFIG_DECLARE_VALUE
		#undef INKEYS_CONFIG_DECLARE_H_VALUE

	public:
		Inkeys::Config& operator=(const Inkeys::Config& other);

		BarLayoutConfigValues GetBarLayout() const;
		std::vector<std::string> GetLegacyBarComponents() const;
		// 返回是否清除了旧开关，布局相同的重置也据此决定是否保存。
		bool ReplaceBarLayout(BarLayoutConfigValues values, bool clearLegacy,
			std::optional<Inkeys::UI::Bar::PanelLayoutValues> startupPanels = std::nullopt);
		Inkeys::UI::Bar::PanelLayoutValues GetPanelLayout() const;
		void ReplacePanelLayout(Inkeys::UI::Bar::PanelLayoutValues values);
		bool ReadAll();
		// 最近一次 ReadAll 读到的原文件是否含该点分路径（区分“键缺失”与“值为默认”，供一次性迁移）。
		[[nodiscard]] bool ReadAllHasValue(std::string_view dottedPath) const;
		// 启动准入可只读所选偏好，禁止兼容布局迁移写盘。
		bool ReadMini(std::initializer_list<std::string_view> paths, bool readOnly = false);
		bool Write();
		Inkeys::Input::Bindings::Config GetShortcutBindings() const;
		bool SaveShortcutBindings(const Inkeys::Input::Bindings::Config& next);
		bool SetWhiteboardThemeDefault(std::uint32_t backgroundRgb, std::uint32_t pattern) noexcept;
		std::pair<int, std::wstring> GetShortcutNamePreference() const;
		bool SetShortcutNamePreference(int preset, std::wstring customName);
		std::pair<int, std::wstring> GetWhiteboardShortcutNamePreference() const;
		bool SetWhiteboardShortcutNamePreference(int preset, std::wstring customName);
		// 更新频道/架构为字符串字段，与整个 Config 的快照复制共用锁。
		struct UpdateTarget
		{
			bool enable = true;
			std::string channel;
			std::string architecture;
		};
		UpdateTarget GetUpdateTarget() const;
		void SetUpdateChannel(std::string channel);
		void SetUpdateArchitecture(std::string architecture);
		// PPT 控件四个坐标与记忆开关整组更新，与 Write() 共用锁，避免写出半新半旧的组合。
		void SetPptHelperPositions(double bottomX, double bottomY, double middleX, double middleY, bool remember);
		std::string GetUploadInfo();
		std::wstring GetFilePath() const;
		void ResetToDefaults();

	private:
		mutable shared_mutex rwMutex;
		bool WriteLocked(const Inkeys::Input::Bindings::Config* shortcuts = nullptr);

	private:
		Json::Value loadedDocument = Json::Value(Json::objectValue);
		bool hasLoadedDocument = false;
		Json::Value readAllDocument = Json::Value(Json::objectValue);
		bool hasReadAllDocument = false;
		bool compactLayoutPending = false;
		bool panelLayoutPending = false;
		void ReplacePanelLayoutLocked(Inkeys::UI::Bar::PanelLayoutValues values);

		template <typename HandlerT>
		void TraverseSchema(HandlerT&& handler)
		{
			auto& group = *this;
			Inkeys::ConfigDetail::SchemaWalker<HandlerT> walker(handler);

		#define INKEYS_CONFIG_TRAVERSE_GROUP(groupName, ...) walker.BeginGroup(#groupName, group.groupName, [&](auto& group) { __VA_ARGS__ });
		#define INKEYS_CONFIG_TRAVERSE_X_VALUE(uploadMode, uploadName, valueType, valueName, defaultValue) walker.Value(#valueName, group.valueName, valueType{ defaultValue }, true, uploadMode, uploadName);
		#define INKEYS_CONFIG_TRAVERSE_H_VALUE(writeFile, writeReferer, uploadName, valueType, valueName, source) walker.HiddenValue(#valueName, group.valueName, writeFile, writeReferer, uploadName);
			INKEYS_CONFIG_SCHEMA(INKEYS_CONFIG_TRAVERSE_GROUP, INKEYS_CONFIG_TRAVERSE_X_VALUE, INKEYS_CONFIG_TRAVERSE_H_VALUE)
			#undef INKEYS_CONFIG_TRAVERSE_GROUP
			#undef INKEYS_CONFIG_TRAVERSE_X_VALUE
			#undef INKEYS_CONFIG_TRAVERSE_H_VALUE
		}

bool ReadImpl(const std::vector<std::string>& paths, bool readOnly = false);
			void ApplyDefaults(const std::vector<std::string>& paths);
			void ApplyDocument(const Json::Value& root, const std::vector<std::string>& paths, bool includeWriteOnly = false);
			void OverlayDocument(Json::Value& root);
			// 旧 UI.Bar.ButtonLayout 单数组拆到 A1/B/A2；仅在新区字段缺失时执行。
			bool TryMigrateLegacyBarButtonLayout(Json::Value& root);
			bool LoadDocumentOnly(Json::Value& outRoot) const;
			static bool WriteDocumentToFile(const std::wstring& filePath, const Json::Value& root);
		};

	inline Inkeys::Config& Config::operator=(const Inkeys::Config& other)
	{
		if (this == &other) return *this;

		unique_lock<shared_mutex> thisLock(rwMutex, defer_lock);
		shared_lock<shared_mutex> otherLock(other.rwMutex, defer_lock);
		std::lock(thisLock, otherLock);

		// 内部复制不经过文件输出：X 复制状态，H 复制来源描述符，绝不回写外部变量。
	#define INKEYS_CONFIG_COPY_GROUP(groupName, ...) groupName = other.groupName;
	#define INKEYS_CONFIG_COPY_X(...)
	#define INKEYS_CONFIG_COPY_H(...)
		INKEYS_CONFIG_SCHEMA(INKEYS_CONFIG_COPY_GROUP, INKEYS_CONFIG_COPY_X, INKEYS_CONFIG_COPY_H)
	#undef INKEYS_CONFIG_COPY_GROUP
	#undef INKEYS_CONFIG_COPY_X
	#undef INKEYS_CONFIG_COPY_H
		loadedDocument = other.loadedDocument;
		hasLoadedDocument = other.hasLoadedDocument;
		readAllDocument = other.readAllDocument;
		hasReadAllDocument = other.hasReadAllDocument;
		compactLayoutPending = other.compactLayoutPending;
		panelLayoutPending = other.panelLayoutPending;
		return *this;
	}

	// 全局配置集合
	export inline Config config{}; // 实时配置集
	export inline Config configOnce{}; // 首次启动配置集
}

#undef INKEYS_CONFIG_SCHEMA

/*
维护说明：

这套配置的目标是：后续只改上面的 INKEYS_CONFIG_SCHEMA(...) 这一处，
不再手动修改其他结构体、反射表、读写逻辑。

一、添加一个配置项
直接在目标 GROUP 内新增一行 X(ConfigUploadMode::NoUpload, "NaN", type, name, defaultValue)。

示例：
GROUP(Config, \
	X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, autoClean, false) \
	X(ConfigUploadMode::NoUpload, "NaN", int, saveVersion, 1) \
)

添加后即可自动获得：
1. 成员访问：config.Config.saveVersion
2. ReadAll / ReadMini 读取
3. Write 写回
4. JSON 路径：Config.saveVersion

二、修改一个配置项
直接修改对应的 X(...) 即可。

示例：
X(ConfigUploadMode::NoUpload, "NaN", bool, autoClean, false)
改成
X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, autoClean, false)

或者：
X(ConfigUploadMode::NoUpload, "NaN", int, saveVersion, 1)
改成
X(ConfigUploadMode::NoUpload, "NaN", int, saveVersion, 2)

说明：
1. 改类型：只改这一处即可。
2. 改默认值：只改这一处即可。
3. 改名字：JSON 键名也会跟着变。
   旧名字对应的旧 JSON 键不会自动迁移。
   如果 Config.autoClean 为 false，旧键会保留；
   如果 Config.autoClean 为 true，下次 Write 时旧键会被清理。

三、删除一个配置项
直接删除对应的 X(...) 行。

示例：
删除
X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, autoTakeOverExpand, false)

说明：
1. 代码里的成员访问路径会同步消失。
2. 如果 Config.autoClean 为 false，磁盘里的旧 JSON 键会暂时保留。
3. 如果 Config.autoClean 为 true，下一次 Write 时旧 JSON 键会被清理。

四、添加一个嵌套 GROUP
直接在 schema 里继续嵌套 GROUP(...)。

示例：
GROUP(Experimental, \
	GROUP(Inkeys3, \
		GROUP(UI3, \
			X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, enable, false) \
		) \
	) \
)

添加后即可自动获得：
1. 成员访问：config.Experimental.Inkeys3.UI3.enable
2. JSON 路径：Experimental.Inkeys3.UI3.enable
3. mini 读取：
   config.ReadMini({ "Experimental.Inkeys3" });
   config.ReadMini({ "Experimental.Inkeys3.UI3.enable" });

五、删除一个嵌套 GROUP
直接删除整个 GROUP(...) 块即可。

说明：
1. 这个 GROUP 下所有成员都会一起消失。
2. autoClean 的行为和删除单项相同。

六、推荐使用方式
1. 全量读取：
   config.ReadAll();
2. 仅读一部分：
   config.ReadMini({ "PlugIn.PPTHelper" });
3. 一次读取多个对象或叶子：
   config.ReadMini({ "Config", "PlugIn.PPTHelper", "Experimental.Inkeys3.UI3.enable" });
4. 读取 atomic 值：
   bool enabled = config.PlugIn.PPTHelper.autoTakeOver.load();
5. 修改后写回：
   config.PlugIn.PPTHelper.autoTakeOver = true;
   config.Write();

七、当前支持的值类型
1. bool
2. 整数类型
3. 浮点类型
4. std::string
5. std::wstring
6. IdtAtomic<以上类型>
7. ConfigSequence<元素类型>

八、添加顺序序列
ConfigSequence<T> 内部使用 shared_mutex。读取 JSON 时会先完整解析数组，
全部元素有效后再一次性替换；写入 JSON 时先在读锁下取得一致快照。

自定义元素类型需要在 Other.Config.cpp 中补 JsonValueCodec<T>，
负责单个元素与 Json::Value 之间的校验和转换。

如果已有自定义序列容器，不需要改为 std::vector：
在本模块中为它特化 ConfigSequenceAdapter<T>，提供 ElementType、
Snapshot(...) 和 Replace(...)，即可复用相同的 JSON 数组协议。

九、只读信息 H 的来源与输出
H(writeFile, writeReferer, refererName, type, name, source) 的两个输出开关独立。
示例：H(true, false, "NaN", std::wstring, FixedInfo, L"fixed") 保存固定值；
H(true, true, "id", std::wstring, UserId, &::userId) 每次输出读取变量最新地址值；
跨线程来源使用 ConfigDetail::BindConfigSource(&value, &mutex)，地址和锁须长期有效。
H 不参与文档读取或默认值重置；文件开关关闭时移除该已知键，未知键策略不变。
通过 config.Info.UserId.Snapshot() 读取副本，Config 复制保持来源绑定。

如果新增了这里未支持的普通值类型，需要去 Other.Config.cpp 里补 JsonValueCodec。
除这种“新增全新类型支持”的情况外，日常新增、修改、删除配置项或 GROUP，
都只需要改 INKEYS_CONFIG_SCHEMA(...) 这一处。
*/

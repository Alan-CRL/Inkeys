module;

#include <algorithm>
#include <cmath>
#include <cstdint>

export module Inkeys.UI.Timer.Layout;

// 布局与命中：纯几何，不含 D2D/DWrite/窗口。
// 全部单位 DIP。设计稿见 C:\Inkeys_计时器设计\03_计时器v3_UI3材质皮.md。
//
// 这里顺手修掉了 v3 文档里两处自相矛盾的数字（文档第 47/48 行）：
//   1) 滚轮视口写 170、列底纹写 128，但行高 50 × 3 行 = 150；
//      统一取 150（正好三行），列底纹也改成 68×150，否则底纹装不下整列。
//   2) chip 总宽 5×66 + 4×7 = 358，超了内容宽 352（左右留 24）；
//      改成左右留 21，chip 组整体居中，宽度不动。
export namespace Inkeys::UI::Timer::Layout
{
	struct Box
	{
		double x = 0.0;
		double y = 0.0;
		double w = 0.0;
		double h = 0.0;

		[[nodiscard]] constexpr double Right() const noexcept { return x + w; }
		[[nodiscard]] constexpr double Bottom() const noexcept { return y + h; }
		[[nodiscard]] constexpr double CenterX() const noexcept { return x + w / 2.0; }
		[[nodiscard]] constexpr double CenterY() const noexcept { return y + h / 2.0; }

		[[nodiscard]] constexpr bool Contains(double px, double py) const noexcept
		{
			return px >= x && px <= x + w && py >= y && py <= y + h;
		}

		// 命中按圆角矩形判；视觉上的超椭圆与圆角矩形最大差 0.5 DIP 量级，
		// 命中不需要复刻曲线，只要不出现"看着在框里点不到"。
		[[nodiscard]] bool ContainsRounded(double px, double py, double radius) const noexcept
		{
			if (!Contains(px, py)) return false;
			const double r = (std::min)(radius, (std::min)(w, h) / 2.0);
			if (r <= 0.0) return true;
			const double cx = std::clamp(px, x + r, x + w - r);
			const double cy = std::clamp(py, y + r, y + h - r);
			const double dx = px - cx;
			const double dy = py - cy;
			return dx * dx + dy * dy <= r * r;
		}
	};

	// ---- 面板：400 × 382 ----
	inline constexpr double PanelWidthDip = 400.0;
	inline constexpr double PanelHeightDip = 382.0;
	inline constexpr double PanelCornerRadiusDip = 20.0;
	inline constexpr double PanelExponent = 5.0;
	inline constexpr double PanelPaddingDip = 24.0;

	inline constexpr double TitleHeightDip = 32.0;
	inline constexpr double TitleTopDip = 12.0;

	// 无边框窗口没有系统标题栏，"关掉"这颗只能自己给。放在右上角、和标题同一行。
	inline constexpr double CloseSizeDip = 26.0;
	inline constexpr double CloseInsetDip = 12.0;

	inline constexpr double TabTrackWidthDip = 246.0;
	inline constexpr double TabTrackHeightDip = 30.0;
	inline constexpr int TabCount = 3;
	inline constexpr double TabCornerRadiusDip = 8.0;

	inline constexpr int ChipCount = 5;
	inline constexpr double ChipWidthDip = 66.0;
	inline constexpr double ChipHeightDip = 25.0;
	inline constexpr double ChipGapDip = 7.0;
	inline constexpr double ChipCornerRadiusDip = 7.0;
	inline constexpr double ChipSidePaddingDip = 21.0;

	inline constexpr int WheelCount = 3;
	inline constexpr double WheelRowHeightDip = 50.0;
	inline constexpr int WheelVisibleRows = 3;
	inline constexpr double WheelViewportHeightDip = 150.0; // 3 × 50
	inline constexpr double WheelBackingWidthDip = 68.0;
	inline constexpr double WheelColonGapDip = 22.0;
	inline constexpr double WheelBackingCornerRadiusDip = 12.0;
	inline constexpr double WheelEdgeFadeDip = 13.0;

	inline constexpr double PlayDiameterDip = 56.0;
	inline constexpr double SmallButtonDiameterDip = 38.0;
	inline constexpr double ButtonGapDip = 24.0;

	inline constexpr double ProgressHeightDip = 2.0;

	enum class ShapeId : std::uint16_t
	{
		None = 0,
		Surface,
		Title,
		TabTrack,
		TabCountdown,
		TabStopwatch,
		TabClock,
		Chip0,
		Chip1,
		Chip2,
		Chip3,
		Chip4,
		Wheel0,
		Wheel1,
		Wheel2,
		Play,
		Reset,
		Fullscreen,
		Close,
		Progress,
		Count,
	};

	[[nodiscard]] constexpr ShapeId TabShape(int index) noexcept
	{
		return static_cast<ShapeId>(
			static_cast<int>(ShapeId::TabCountdown) + std::clamp(index, 0, TabCount - 1));
	}

	[[nodiscard]] constexpr ShapeId ChipShape(int index) noexcept
	{
		return static_cast<ShapeId>(
			static_cast<int>(ShapeId::Chip0) + std::clamp(index, 0, ChipCount - 1));
	}

	[[nodiscard]] constexpr ShapeId WheelShape(int index) noexcept
	{
		return static_cast<ShapeId>(
			static_cast<int>(ShapeId::Wheel0) + std::clamp(index, 0, WheelCount - 1));
	}

	struct PanelLayout
	{
		Box surface{};
		Box title{};
		Box tabTrack{};
		Box tabs[TabCount]{};
		Box chips[ChipCount]{};
		Box wheelBacking[WheelCount]{};
		Box wheelViewport[WheelCount]{};
		Box play{};
		Box reset{};
		Box fullscreen{};
		Box close{};
		Box progress{};
	};

	// 竖直堆叠（自上而下，单位 DIP）：
	//   title 12..44 | tabs 56..86 | chips 98..123 | wheels 135..285 | buttons 303..359 | progress 380..382
	inline constexpr double TabTopDip = 56.0;
	inline constexpr double ChipTopDip = 98.0;
	inline constexpr double WheelTopDip = 135.0;
	inline constexpr double ButtonTopDip = 303.0;
	inline constexpr double ProgressTopDip = PanelHeightDip - ProgressHeightDip;

	[[nodiscard]] inline PanelLayout ComputePanel() noexcept
	{
		PanelLayout layout;
		layout.surface = { 0.0, 0.0, PanelWidthDip, PanelHeightDip };
		layout.title = { PanelPaddingDip, TitleTopDip,
			PanelWidthDip - PanelPaddingDip * 2.0, TitleHeightDip };
		// 压在标题这一行的中线：标题条高 32、这颗 26，上沿让出 (32-26)/2。
		layout.close = { PanelWidthDip - CloseInsetDip - CloseSizeDip,
			TitleTopDip + (TitleHeightDip - CloseSizeDip) / 2.0,
			CloseSizeDip, CloseSizeDip };

		layout.tabTrack = { (PanelWidthDip - TabTrackWidthDip) / 2.0, TabTopDip,
			TabTrackWidthDip, TabTrackHeightDip };
		const double tabWidth = TabTrackWidthDip / TabCount;
		for (int i = 0; i < TabCount; ++i)
		{
			layout.tabs[i] = { layout.tabTrack.x + tabWidth * i, TabTopDip, tabWidth,
				TabTrackHeightDip };
		}

		const double chipGroupWidth = ChipCount * ChipWidthDip + (ChipCount - 1) * ChipGapDip;
		const double chipLeft = (PanelWidthDip - chipGroupWidth) / 2.0;
		for (int i = 0; i < ChipCount; ++i)
		{
			layout.chips[i] = { chipLeft + (ChipWidthDip + ChipGapDip) * i, ChipTopDip,
				ChipWidthDip, ChipHeightDip };
		}

		// 三列 + 两条冒号间隙，整组居中；冒号位置由相邻两列推出，不单独占一列。
		const double wheelGroupWidth = WheelCount * WheelBackingWidthDip
			+ (WheelCount - 1) * WheelColonGapDip;
		const double wheelLeft = (PanelWidthDip - wheelGroupWidth) / 2.0;
		for (int i = 0; i < WheelCount; ++i)
		{
			const double x = wheelLeft + (WheelBackingWidthDip + WheelColonGapDip) * i;
			layout.wheelBacking[i] = { x, WheelTopDip, WheelBackingWidthDip,
				WheelViewportHeightDip };
			layout.wheelViewport[i] = { x, WheelTopDip, WheelBackingWidthDip,
				WheelViewportHeightDip };
		}

		const double buttonGroupWidth = SmallButtonDiameterDip * 2.0 + PlayDiameterDip
			+ ButtonGapDip * 2.0;
		const double buttonLeft = (PanelWidthDip - buttonGroupWidth) / 2.0;
		layout.reset = { buttonLeft, ButtonTopDip + (PlayDiameterDip - SmallButtonDiameterDip) / 2.0,
			SmallButtonDiameterDip, SmallButtonDiameterDip };
		layout.play = { buttonLeft + SmallButtonDiameterDip + ButtonGapDip, ButtonTopDip,
			PlayDiameterDip, PlayDiameterDip };
		layout.fullscreen = { layout.play.Right() + ButtonGapDip,
			layout.reset.y, SmallButtonDiameterDip, SmallButtonDiameterDip };

		layout.progress = { 0.0, ProgressTopDip, PanelWidthDip, ProgressHeightDip };
		return layout;
	}

	// ---- 收起态卡片：396 × 136 ----
	// 数字来自易教学收起态实拍（物理 447×154 ÷ 1.129），换回 DIP 后的整数化结果。
	inline constexpr double CardWidthDip = 396.0;
	inline constexpr double CardHeightDip = 136.0;
	inline constexpr double CardCornerRadiusDip = 16.0;
	inline constexpr double CardExponent = 4.0;
	inline constexpr double CardSidePaddingDip = 11.0;
	inline constexpr double CardTileWidthDip = 110.0;
	inline constexpr double CardTileHeightDip = 86.0;
	inline constexpr double CardTileGapDip = 22.0;
	inline constexpr double CardColonWidthDip = 22.0;
	inline constexpr double CardColonDotDiameterDip = 11.5;
	inline constexpr double CardDigitFontSizeDip = 72.0;
	inline constexpr int CardDigitFontWeight = 500;
	inline constexpr double CardColonFontSizeDip = 34.0;

	struct CardLayout
	{
		Box surface{};
		Box tiles[WheelCount]{};
		Box colonDots[WheelCount][2]{}; // 每条冒号两个点：上、下
	};

	[[nodiscard]] inline CardLayout ComputeCard() noexcept
	{
		CardLayout layout;
		layout.surface = { 0.0, 0.0, CardWidthDip, CardHeightDip };
		const double tileTop = (CardHeightDip - CardTileHeightDip) / 2.0;
		for (int i = 0; i < WheelCount; ++i)
		{
			const double x = CardSidePaddingDip + (CardTileWidthDip + CardTileGapDip) * i;
			layout.tiles[i] = { x, tileTop, CardTileWidthDip, CardTileHeightDip };
		}
		// 两个点对称分布在中线上下各 13.75 DIP；实拍点的竖直跨度 63…118 px ≈ 49 DIP。
		constexpr double dotOffset = 13.75;
		for (int i = 0; i < WheelCount - 1; ++i)
		{
			const double colonCx = layout.tiles[i].Right() + CardTileGapDip / 2.0;
			const double dotDiameter = CardColonDotDiameterDip;
			layout.colonDots[i][0] = { colonCx - dotDiameter / 2.0,
				layout.tiles[i].CenterY() - dotOffset - dotDiameter / 2.0, dotDiameter, dotDiameter };
			layout.colonDots[i][1] = { colonCx - dotDiameter / 2.0,
				layout.tiles[i].CenterY() + dotOffset - dotDiameter / 2.0, dotDiameter, dotDiameter };
		}
		return layout;
	}

	// 面板命中：自小而大，先按钮、chip、tab，最后整块面板。
	[[nodiscard]] inline ShapeId HitTest(const PanelLayout& layout,
		double x, double y) noexcept
	{
		if (layout.play.ContainsRounded(x, y, PlayDiameterDip / 2.0)) return ShapeId::Play;
		if (layout.reset.ContainsRounded(x, y, SmallButtonDiameterDip / 2.0)) return ShapeId::Reset;
		if (layout.fullscreen.ContainsRounded(x, y, SmallButtonDiameterDip / 2.0))
			return ShapeId::Fullscreen;
		// 先于 title：这颗压在标题条上，标题不是可操作项，谁在上面谁赢。
		if (layout.close.ContainsRounded(x, y, CloseSizeDip / 2.0)) return ShapeId::Close;
		for (int i = 0; i < ChipCount; ++i)
			if (layout.chips[i].ContainsRounded(x, y, ChipCornerRadiusDip)) return ChipShape(i);
		for (int i = 0; i < TabCount; ++i)
			if (layout.tabs[i].Contains(x, y)) return TabShape(i);
		for (int i = 0; i < WheelCount; ++i)
			if (layout.wheelBacking[i].ContainsRounded(x, y, WheelBackingCornerRadiusDip))
				return WheelShape(i);
		if (layout.tabTrack.Contains(x, y)) return ShapeId::TabTrack;
		if (layout.progress.Contains(x, y)) return ShapeId::Progress;
		if (layout.title.Contains(x, y)) return ShapeId::Title;
		if (layout.surface.ContainsRounded(x, y, PanelCornerRadiusDip)) return ShapeId::Surface;
		return ShapeId::None;
	}

	// 收起态整张卡片都可点（展开），命中只分"卡内/卡外"。
	[[nodiscard]] inline ShapeId HitTestCard(const CardLayout& layout,
		double x, double y) noexcept
	{
		return layout.surface.ContainsRounded(x, y, CardCornerRadiusDip)
			? ShapeId::Surface : ShapeId::None;
	}

	// 滚轮局部命中：把面板坐标换成该列视口内的相对 y。
	[[nodiscard]] inline double WheelLocalY(const PanelLayout& layout, int column,
		double y) noexcept
	{
		column = std::clamp(column, 0, WheelCount - 1);
		return y - layout.wheelViewport[column].y;
	}
}

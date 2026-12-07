// 计时器预览的全部绘制：面板、收起态卡片、按钮图标、全屏。
//
// 窗口那边（Inkeys/app）只剩"什么时候画什么"，这里负责"画成什么样"：
// 同一份代码同时喂给预览 harness 和正式集成，像素才可能逐字节一致。
// 对外只开一层口子：Frame（一帧要看的东西）+ Draw（把它画出来）。
module;

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <string>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include "../Bar/Bar.ThemeMaterial.h"

export module Inkeys.UI.Timer.Scene;

export import Inkeys.UI.Timer.Layout;
export import Inkeys.UI.Timer.Model;
export import Inkeys.UI.Timer.Surface;
export import Inkeys.UI.Wheel.Picker;

namespace L = Inkeys::UI::Timer::Layout;
namespace M = Inkeys::UI::Timer;
namespace W = Inkeys::UI::Wheel;

export namespace Inkeys::UI::Timer::Scene
{
	using Microsoft::WRL::ComPtr;

	// 一帧的全部输入。窗口每帧填一遍，Draw 只读它，不回头找窗口要别的东西。
	// 坐标系：面板那条路用 DIP + originXDip/YDip（面板原点在窗口里的位置）；
	// 全屏那条路用"相对显示器左上角的 DIP"，by 设计，两张坐标系只靠 stageMix 衔接。
	struct Frame
	{
		Surface* surface = nullptr;
		Model* model = nullptr;
		Wheel::Column* columns = nullptr;
		double card = 0.0;          // 收起进度：0 = 面板，1 = 卡片
		double fade = 1.0;          // 当前内容的整体透明度（收起过渡里 DrawPanel 会改）
		Layout::ShapeId hot = Layout::ShapeId::None;
		double lightWeight = 0.0;   // 0 = 深色，1 = 浅色
		bool stage = false;         // true = 画全屏那条路
		double stageWidthDip = 0.0; // 全屏窗口的宽高（DIP）
		double stageHeightDip = 0.0;
		double stageMix = 0.0;      // 全屏过渡：0 = 卡片还在原位，1 = 卡片到屏心
		double stageFromXDip = 0.0; // 进全屏前卡片中心的屏幕坐标（相对显示器左上角，DIP）
		double stageFromYDip = 0.0;
		double deviceScale = 1.0;   // DIP → 像素
		double originXDip = 0.0;    // 面板原点在窗口里的位置（留白 + 居中 shift）
		double originYDip = 0.0;
		double tabPosition = 0.0;   // 选中 tab 的 pill 左沿（弹簧推进）
		double chipPosition = 0.0;  // 选中预设 chip 的 pill 左沿（同一条弹簧）
		double chipAlpha = 1.0;     // 手拖滚轮到不对应任何预设时 pill 淡出
		int dragColumn = -1;        // 正在手拖的滚轮列，-1 = 没在拖
	};

	enum class Action
	{
		None,
		Tab,
		Chip,
		Wheel,
		Play,
		Reset,
		Fullscreen,
		Close,
		Surface,
	};

	struct Palette
	{
		D2D1_COLOR_F text;
		D2D1_COLOR_F secondaryText;
		D2D1_COLOR_F accent;
		D2D1_COLOR_F surface;
		D2D1_COLOR_F frame;
		D2D1_COLOR_F subtleFill;
		D2D1_COLOR_F chipFill;
		D2D1_COLOR_F backdrop;
		D2D1_COLOR_F shadow;
	};

	[[nodiscard]] Palette ResolvePalette(double lightWeight);

	struct Modes
	{
		bool chips = true;
		bool wheels = true;
		bool readout = false;
		bool play = true;
		bool reset = true;
		// 设定值（滚轮/预设）只在 Setup 可改。跑着或响铃时改设定会把"剩余"写回总时长，
		// 运行被打断，而且之后按重置也回不到原设定——这就是"重置不对劲"的真身。
		bool edit = true;
		// 设定态（还没开始计时）重置没有意义：画暗一点，并且不吃点击。
		bool resetEnabled = true;
		// 跑着/暂停/响铃时锁段：换段会清锚点，等于把在跑的倒计时或秒表静默丢掉。
		bool tabs = true;
	};

	// 某个动作在当前模式下吃不吃点击。悬停高亮和真点击共用这一张表——
	// 以前两处各写一份判断，锁住之后必然走散（按钮点不动，但悬停还亮着）。
	[[nodiscard]] bool ActionEnabled(const Modes& modes, Action action) noexcept;

	// 开始/重置被藏掉时（时钟段），全屏按钮移到面板正中，别留个右偏的孤钮。
	[[nodiscard]] Layout::Box FullscreenBox(const Layout::PanelLayout& layout,
		const Modes& modes) noexcept;

	[[nodiscard]] Modes ModesFor(const Model& model) noexcept;

	// 一帧画完。窗口只管 BeginDraw/Clear/EndDraw/Present，中间全交给这里。
	void Draw(Frame& frame);
}

namespace Inkeys::UI::Timer::Scene::detail
{
	using Microsoft::WRL::ComPtr;

	// ---- 与仓库一致的主题取值 ----
	// 深色端点来自 Bar.Theme.cppm:96-119（Surface #181818、边框 255 白、Accent #58FFEC），
	// 浅色端点来自 Bar.ThemeMaterial.h:LightColor。正式集成时这两行由宿主注入。
	constexpr BarThemeMaterial::Color DarkSurfaceColor = BarThemeMaterial::Rgb(24, 24, 24);
	constexpr BarThemeMaterial::Color DarkFrameColor = BarThemeMaterial::Rgb(255, 255, 255);
	constexpr BarThemeMaterial::Color DarkAccentColor = BarThemeMaterial::Rgb(88, 255, 236);

	constexpr double PanelFillOpacity = 0.94;

	inline D2D1_COLOR_F ToColor(BarThemeMaterial::Color color, float alpha = 1.0f) noexcept
	{
		return D2D1::ColorF(
			((color >> 0) & 0xFF) / 255.0f,
			((color >> 8) & 0xFF) / 255.0f,
			((color >> 16) & 0xFF) / 255.0f,
			alpha);
	}

	inline double SmoothStep(double t) noexcept
	{
		t = std::clamp(t, 0.0, 1.0);
		return t * t * (3.0 - 2.0 * t);
	}

	inline L::Box LerpBox(const L::Box& from, const L::Box& to, double t) noexcept
	{
		return L::Box{ from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t,
			from.w + (to.w - from.w) * t, from.h + (to.h - from.h) * t };
	}

	inline D2D1_COLOR_F BlendColor(const D2D1_COLOR_F& from, const D2D1_COLOR_F& to,
		double t) noexcept
	{
		const auto f = static_cast<float>(std::clamp(t, 0.0, 1.0));
		return D2D1::ColorF(from.r + (to.r - from.r) * f, from.g + (to.g - from.g) * f,
			from.b + (to.b - from.b) * f, from.a + (to.a - from.a) * f);
	}

	inline ComPtr<ID2D1PathGeometry> MakeRoundedPath(ID2D1Factory* factory, const L::Box& box,
		double radius, double exponent)
	{
		ComPtr<ID2D1PathGeometry> path;
		if (FAILED(factory->CreatePathGeometry(path.GetAddressOf()))) return nullptr;
		ComPtr<ID2D1GeometrySink> sink;
		if (FAILED(path->Open(sink.GetAddressOf()))) return nullptr;

		const float x = static_cast<float>(box.x), y = static_cast<float>(box.y);
		const float w = static_cast<float>(box.w), h = static_cast<float>(box.h);
		const float r = static_cast<float>((std::min)({ radius, box.w / 2.0, box.h / 2.0 }));
		// 超椭圆指数越大角越方；用三次贝塞尔把圆角向外拉一点，逼近 n>2 的手感。
		const float pull = static_cast<float>(std::clamp(0.36 + 0.10 * (exponent - 2.0) / 3.0, 0.30, 0.60));
		const float c = r * pull;
		const float ax = x + w, ay = y + h;
		const float pi = 3.14159265358979f;

		sink->BeginFigure(D2D1::Point2F(x + r, y), D2D1_FIGURE_BEGIN_FILLED);
		sink->AddLine(D2D1::Point2F(ax - r, y));
		sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(ax - c, y), D2D1::Point2F(ax, y + c),
			D2D1::Point2F(ax, y + r)));
		sink->AddLine(D2D1::Point2F(ax, ay - r));
		sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(ax, ay - c), D2D1::Point2F(ax - c, ay),
			D2D1::Point2F(ax - r, ay)));
		sink->AddLine(D2D1::Point2F(x + r, ay));
		sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(x + c, ay), D2D1::Point2F(x, ay - c),
			D2D1::Point2F(x, ay - r)));
		sink->AddLine(D2D1::Point2F(x, y + r));
		sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(x, y + c), D2D1::Point2F(x + c, y),
			D2D1::Point2F(x + r, y)));
		sink->EndFigure(D2D1_FIGURE_END_CLOSED);
		(void)pi;
		if (FAILED(sink->Close())) return nullptr;
		return path;
	}

	inline ComPtr<ID2D1PathGeometry> MakeCirclePath(ID2D1Factory* factory, const L::Box& box)
	{
		ComPtr<ID2D1EllipseGeometry> ellipse;
		const D2D1_ELLIPSE e = D2D1::Ellipse(
			D2D1::Point2F(static_cast<float>(box.CenterX()), static_cast<float>(box.CenterY())),
			static_cast<float>(box.w / 2.0), static_cast<float>(box.h / 2.0));
		if (FAILED(factory->CreateEllipseGeometry(e, ellipse.GetAddressOf()))) return nullptr;
		ComPtr<ID2D1PathGeometry> path;
		if (FAILED(factory->CreatePathGeometry(path.GetAddressOf()))) return nullptr;
		ComPtr<ID2D1GeometrySink> sink;
		if (FAILED(path->Open(sink.GetAddressOf()))) return nullptr;
		if (FAILED(ellipse->Outline(nullptr, sink.Get()))) return nullptr;
		if (FAILED(sink->Close())) return nullptr;
		return path;
	}

	// 文本格式/布局缓存：静态时不重建，满足"每帧不建 IDWriteTextLayout"的合同。
	// 按工厂分桶（预览只有一个 DWrite 工厂、一个 UI 线程，所以不设锁）。
	struct TextCache
	{
		std::map<int, ComPtr<IDWriteTextFormat>> formats;
		std::map<std::wstring, ComPtr<IDWriteTextLayout>> layouts;
	};

	inline TextCache& CacheFor(IDWriteFactory* factory)
	{
		static std::map<IDWriteFactory*, TextCache> caches;
		return caches[factory];
	}

	// 一次绘制用的画布：一个呈现面 + 一块文本缓存 + 当前的 fade。
	// fade 是"这批内容整体的透明度"，收起过渡里由 DrawPanel 逐段改，改完自己归 1。
	struct Canvas
	{
		Surface* surface = nullptr;
		TextCache* text = nullptr;
		double fade = 1.0;

		[[nodiscard]] ID2D1DeviceContext* Context() const noexcept { return surface->Context(); }
		[[nodiscard]] ID2D1Factory1* D2DFactory() const noexcept { return surface->D2DFactory(); }

		IDWriteTextFormat* Format(double sizeDip, int weight)
		{
			const int key = static_cast<int>(sizeDip * 10.0) * 10 + weight / 100;
			auto it = text->formats.find(key);
			if (it != text->formats.end()) return it->second.Get();
			ComPtr<IDWriteTextFormat> format;
			if (FAILED(surface->Write()->CreateTextFormat(L"Segoe UI", nullptr,
				static_cast<DWRITE_FONT_WEIGHT>(weight), DWRITE_FONT_STYLE_NORMAL,
				DWRITE_FONT_STRETCH_NORMAL, static_cast<float>(sizeDip), L"", format.GetAddressOf())))
				return nullptr;
			format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
			format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
			format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
			text->formats.emplace(key, format);
			return format.Get();
		}

		// 布局盒必须等于目标盒：居中对齐是相对布局尺寸算的，给 2048 宽会把字推到面板外。
		IDWriteTextLayout* Layout(const std::wstring& content, double sizeDip, int weight,
			double widthDip, double heightDip)
		{
			const std::wstring key = content + L"|" + std::to_wstring(static_cast<int>(sizeDip * 10.0))
				+ L"|" + std::to_wstring(weight) + L"|"
				+ std::to_wstring(static_cast<int>(widthDip * 10.0)) + L"|"
				+ std::to_wstring(static_cast<int>(heightDip * 10.0));
			auto it = text->layouts.find(key);
			if (it != text->layouts.end()) return it->second.Get();
			auto* format = Format(sizeDip, weight);
			if (!format) return nullptr;
			ComPtr<IDWriteTextLayout> layout;
			if (FAILED(surface->Write()->CreateTextLayout(content.c_str(),
				static_cast<UINT32>(content.size()), format,
				static_cast<float>((std::max)(widthDip, 1.0)),
				static_cast<float>((std::max)(heightDip, 1.0)), layout.GetAddressOf())))
				return nullptr;
			text->layouts.emplace(key, layout);
			return layout.Get();
		}

		void DrawText(const std::wstring& content, const L::Box& box, double sizeDip, int weight,
			const D2D1_COLOR_F& color)
		{
			if (fade <= 0.002) return;
			auto* layout = Layout(content, sizeDip, weight, box.w, box.h);
			if (!layout) return;
			auto paint = color;
			paint.a *= static_cast<float>(fade);
			ComPtr<ID2D1SolidColorBrush> brush;
			if (FAILED(Context()->CreateSolidColorBrush(paint, brush.GetAddressOf()))) return;
			Context()->DrawTextLayout(
				D2D1::Point2F(static_cast<float>(box.x), static_cast<float>(box.y)),
				layout, brush.Get());
		}

		void FillRect(const D2D1_RECT_F& rect, const D2D1_COLOR_F& color)
		{
			if (fade <= 0.002) return;
			auto paint = color;
			paint.a *= static_cast<float>(fade);
			ComPtr<ID2D1SolidColorBrush> brush;
			if (FAILED(Context()->CreateSolidColorBrush(paint, brush.GetAddressOf()))) return;
			Context()->FillRectangle(rect, brush.Get());
		}

		void FillPath(ID2D1PathGeometry* path, const D2D1_COLOR_F& color)
		{
			if (!path || fade <= 0.002) return;
			auto paint = color;
			paint.a *= static_cast<float>(fade);
			ComPtr<ID2D1SolidColorBrush> brush;
			if (FAILED(Context()->CreateSolidColorBrush(paint, brush.GetAddressOf()))) return;
			Context()->FillGeometry(path, brush.Get());
		}

		void StrokePath(ID2D1PathGeometry* path, const D2D1_COLOR_F& color, double widthDip)
		{
			if (!path || fade <= 0.002) return;
			auto paint = color;
			paint.a *= static_cast<float>(fade);
			ComPtr<ID2D1SolidColorBrush> brush;
			if (FAILED(Context()->CreateSolidColorBrush(paint, brush.GetAddressOf()))) return;
			Context()->DrawGeometry(path, brush.Get(), static_cast<float>(widthDip));
		}
	};

	// Material 投影：跟 Bar 的 `DrawSurfaceMaterialShadows` 同一套数学——
	// 8 段描边带、二次衰减、按 SourceOver 反解每段 alpha（(C-P)/(1-P)），
	// 累积覆盖精确等于 alpha·(1-r/R)²。
	// 之前那版是"叠 10 个越来越大的实心圆角矩形"：alpha 靠累乘，剖面既不是二次也不是
	// 高斯，1.5 DIP 一档还会看出一圈圈台阶，整体就是一大坨灰。描边带从同一轮廓往外糊，
	// 档与档之间按反解出来的 alpha 叠，出来的就是一条连续的衰减曲线。
	// 半径也压下来了：Bar 是 10/28 DIP（它是一条横贯整屏的长条），
	// 面板只有 400×382，照抄 28 会糊成一圈脏边。
	void DrawMaterialShadow(Canvas& g, const D2D1_COLOR_F& color, const L::Box& box,
		double cornerRadiusDip, double exponent, double strength)
	{
		if (strength <= 0.002) return;
		auto* factory = g.D2DFactory();
		struct Band { double radiusDip; double offsetYDip; double alpha; };
		constexpr Band bands[2] = {
			{ 6.0, 2.0, 0.22 },   // 贴着边的一层：紧、略深，管"贴桌面"的那点接触感
			{ 12.0, 5.0, 0.12 },  // 拉开的一层：淡、远，管"浮起来"的高度
		};
		// 12 段：8 段时相邻两段的间隔是 0.75 DIP、跳变 4%，投影里能看出细台阶；
		// 12 段把跳变压到 2.7%，代价只是每帧多画四条描边。
		constexpr int samples = 12;
		for (const Band& band : bands)
		{
			const L::Box shadowBox{ box.x, box.y + band.offsetYDip, box.w, box.h };
			const auto path = MakeRoundedPath(factory, shadowBox, cornerRadiusDip, exponent);
			if (!path) continue;
			double previous = 0.0;
			for (int sample = samples; sample > 0; --sample)
			{
				const double falloff = 1.0 - static_cast<double>(sample - 1) / samples;
				const double coverage = band.alpha * strength * falloff * falloff;
				const double bandAlpha = (coverage - previous) / (1.0 - previous);
				previous = coverage;
				auto paint = color;
				paint.a = static_cast<float>(bandAlpha);
				g.StrokePath(path.Get(), paint, 2.0 * band.radiusDip * sample / samples);
			}
		}
	}

	// ---- 下面这七只是同一张画的不同部分，互相调用，所以先声明 ----

	void DrawCardContent(Frame& frame, Canvas& g, const Palette& palette, double dx = 0.0,
		double dy = 0.0);
	void DrawCard(Frame& frame, Canvas& g, const Palette& palette, double dx = 0.0,
		double dy = 0.0);
	void DrawCloseButton(Canvas& g, const Palette& palette, const L::Box& box, bool hovered);
	void DrawSecondaryButton(Canvas& g, const Palette& palette, const L::Box& box,
		bool fullscreen, bool enabled = true);
	void DrawStage(Frame& frame, Canvas& g, const Palette& palette, double widthDip,
		double heightDip, double deviceScale, double ease, double fromX, double fromY);
	void DrawPanel(Frame& frame, Canvas& g, const Palette& palette);

void DrawPanel(Frame& frame, Canvas& g, const Palette& palette)
{
	auto* ctx = g.Context();
	auto* factory = g.D2DFactory();
	const auto layout = L::ComputePanel();
	const auto modes = ModesFor(*frame.model);
	const L::Box panel = layout.surface;

	// 收起：表面从面板盒一路收到卡片盒（400×382 r20 → 396×136 r16），面板件淡出、
	// 卡片内容淡入。两个入口（点全屏 / 静置 6 秒）共用这一条通道，不再各画各的。
	const double p = std::clamp(frame.card, 0.0, 1.0);
	const double eased = SmoothStep(p);
	const auto cardLayout = L::ComputeCard();
	const L::Box cardBox{ panel.x + (panel.w - cardLayout.surface.w) / 2.0,
		panel.y + (panel.h - cardLayout.surface.h) / 2.0,
		cardLayout.surface.w, cardLayout.surface.h };
	const L::Box surface = LerpBox(panel, cardBox, eased);
	// 面板件压缩用：进来时的变换（DIP→像素那层），做完内容要还回去。
	D2D1_MATRIX_3X2_F prior{};

	// 真投影：窗是透明的，投影只能自己画在留白里；范围 12 DIP。
	// 收起过渡里跟着淡掉，浅色底上整体减半（同样的 alpha 在白背景上会糊成一圈灰）。
	if (eased < 0.999)
	{
		const double strength = (1.0 - eased) * (1.0 - 0.5 * frame.lightWeight);
		DrawMaterialShadow(g, palette.shadow, surface,
			L::PanelCornerRadiusDip + (L::CardCornerRadiusDip - L::PanelCornerRadiusDip) * eased,
			L::PanelExponent, strength);
	}
	auto surfacePath = MakeRoundedPath(factory, surface,
		L::PanelCornerRadiusDip + (L::CardCornerRadiusDip - L::PanelCornerRadiusDip) * eased,
		L::PanelExponent);
	// 无边框 + 合成之后，这层材质底下是任意桌面内容（不像 Bar 还有自己那层底），
	// 0.80 会把后面的正文透出来，糊得不能看；窗口自己能叠，这里补到 0.93 左右。
	auto surfaceColor = palette.surface;
	surfaceColor.a = surfaceColor.a + 0.13f > 1.0f ? 1.0f : surfaceColor.a + 0.13f;
	g.FillPath(surfacePath.Get(), surfaceColor);
	// 卡片态不带边框：全屏（= 那张悬浮小卡）就是一块没边的材质，描边只属于面板。
	// 过渡里按 eased 淡掉，不然收拢最后一帧会"啪"跳一下。
	if (eased < 0.999)
	{
		auto edgeColor = palette.frame;
		edgeColor.a *= static_cast<float>((std::min)(1.0, (1.0 - eased) * 3.0));
		g.StrokePath(surfacePath.Get(), edgeColor, 1.0);
	}

	// 顶部高光：24 DIP 白→透明（收起时跟着淡出）
	if (eased < 0.5)
	{
		ComPtr<ID2D1GradientStopCollection> stops;
		D2D1_GRADIENT_STOP data[2]{};
		data[0].position = 0.0f;
		data[0].color = ToColor(BarThemeMaterial::Rgb(255, 255, 255),
			static_cast<float>(0.10 * (1.0 - eased * 2.0)));
		data[1].position = 1.0f;
		data[1].color = ToColor(BarThemeMaterial::Rgb(255, 255, 255), 0.0f);
		if (SUCCEEDED(ctx->CreateGradientStopCollection(data, 2, stops.GetAddressOf())))
		{
			ComPtr<ID2D1LinearGradientBrush> brush;
			const auto props = D2D1::LinearGradientBrushProperties(
				D2D1::Point2F(0.0f, static_cast<float>(surface.y)),
				D2D1::Point2F(0.0f, static_cast<float>(surface.y + 24.0)));
			if (SUCCEEDED(ctx->CreateLinearGradientBrush(props, stops.Get(),
				brush.GetAddressOf())))
			{
				const D2D1_RECT_F band = D2D1::RectF(static_cast<float>(surface.x + 1.0),
					static_cast<float>(surface.y + 1.0),
					static_cast<float>(surface.Right() - 1.0),
					static_cast<float>(surface.y + 25.0));
				ctx->FillRectangle(band, brush.Get());
			}
		}
	}

	// 收起过渡：面板件跟着表面整块压扁、淡出，卡片内容随后淡入。
	if (eased < 0.999)
	{
		// 只裁不缩就是一幕"拉帘子"：标题、×、底部按钮在半路上被切掉半截。这里按
		// 表面盒子的比例把面板件整块缩放，内容跟着一起缩，谁都切不着。缩放比在内容
		// 淡净（30%）之前就到 0.9 以上，压扁本身几乎看不见。
		const double sx = surface.w / panel.w;
		const double sy = surface.h / panel.h;
		ctx->GetTransform(&prior);
		ctx->SetTransform(D2D1::Matrix3x2F::Scale(static_cast<float>(sx),
			static_cast<float>(sy))
			* D2D1::Matrix3x2F::Translation(
				static_cast<float>(surface.x - panel.x * sx),
				static_cast<float>(surface.y - panel.y * sy)) * prior);
		ctx->PushAxisAlignedClip(D2D1::RectF(static_cast<float>(surface.x),
			static_cast<float>(surface.y), static_cast<float>(surface.Right()),
			static_cast<float>(surface.Bottom())), D2D1_ANTIALIAS_MODE_ALIASED);
		// 面板件在 30% 就淡干净：表面这时候已经裁掉一大截，慢一点淡就是一幕"拉帘子"，
		// 而且会和随后进场的卡片数字糊成两套数字。
		g.fade = 1.0 - std::clamp(eased * 3.4, 0.0, 1.0);

	// 标题
	g.DrawText(L"计时器", layout.title, 15.0, 600, palette.text);

	// Tab：轨道 + 三段。选中块是一条会滑动的 pill，位置由 Frame 的弹簧推进，
	// 所以切段是滑过去、字色跟着 pill 的距离混，而不是"啪"一下换块。
	auto trackPath = MakeRoundedPath(factory, layout.tabTrack, L::TabCornerRadiusDip, 4.0);
	g.FillPath(trackPath.Get(), palette.chipFill);
	const int segment = std::clamp(static_cast<int>(frame.model->Segment()), 0, L::TabCount - 1);
	const wchar_t* tabLabels[3] = { L"倒计时", L"秒表", L"时钟" };
	{
		L::Box pill = layout.tabs[segment];
		pill.x = frame.tabPosition;
		auto fill = palette.accent;
		fill.a = 0.16f;
		g.FillPath(MakeRoundedPath(factory, pill, L::TabCornerRadiusDip, 4.0).Get(),
			fill);
	}
	for (int i = 0; i < L::TabCount; ++i)
	{
		const double distance = std::abs(layout.tabs[i].CenterX()
			- (frame.tabPosition + layout.tabs[i].w / 2.0));
		const double t = std::clamp(1.0 - distance / layout.tabs[i].w, 0.0, 1.0);
		// 锁段时"我在哪"要留着（选中块和选中字照旧），"别的地方去不了"才该暗：
		// 所以只压没选中的那两段，选中段原样。
		const double emphasis = modes.tabs ? 1.0 : (t > 0.5 ? 1.0 : 0.55);
		g.DrawText(tabLabels[i], layout.tabs[i], 12.5, t > 0.5 ? 600 : 500,
			BlendColor(palette.secondaryText, palette.accent, t * emphasis));
	}

	// 预设 chip：底全部铺同一个色，选中态是一块会滑动的 pill（同 tab 那套弹簧）。
	// 手拖滚轮到不对应任何预设时 pill 淡出，alpha 就是这件事的可视化。
	const int presets[L::ChipCount] = { 3, 5, 15, 30, 60 };
	if (modes.chips)
	{
		L::Box pill = layout.chips[0];
		pill.x = frame.chipPosition;
		for (int i = 0; i < L::ChipCount; ++i)
			g.FillPath(MakeRoundedPath(factory, layout.chips[i],
				L::ChipCornerRadiusDip, 4.0).Get(), palette.chipFill);
		if (frame.chipAlpha > 0.004)
		{
			auto fill = palette.accent;
			fill.a = 0.18f * static_cast<float>(frame.chipAlpha);
			g.FillPath(MakeRoundedPath(factory, pill, L::ChipCornerRadiusDip, 4.0).Get(),
				fill);
		}
		for (int i = 0; i < L::ChipCount; ++i)
		{
			const double distance = std::abs(layout.chips[i].CenterX()
				- (pill.x + pill.w / 2.0));
			const double t = std::clamp(1.0 - distance / layout.chips[i].w, 0.0, 1.0)
				* frame.chipAlpha;
			wchar_t label[16]{};
			swprintf_s(label, L"%d 分", presets[i]);
			g.DrawText(label, layout.chips[i], 11.5, t > 0.5 ? 600 : 500,
				BlendColor(palette.secondaryText, palette.accent, t));
		}
	}

	// 运行中不做选择，中间整块换成收起态那张三格数字卡片：同一个绘制函数，
	// 形态与收起时完全一致，只是位置居中在面板的滚轮区。
	if (modes.readout)
	{
		const auto card = L::ComputeCard();
		const double dx = (L::PanelWidthDip - card.surface.w) / 2.0;
		const double dy = layout.wheelViewport[0].CenterY() - card.surface.h / 2.0;
		DrawCard(frame, g, palette, dx, dy);
	}
	else
	{
	// 三列滚轮
	for (int i = 0; i < L::WheelCount; ++i)
	{
		const bool focused = frame.hot == L::WheelShape(i) || frame.dragColumn == i;
		auto backPath = MakeRoundedPath(factory, layout.wheelBacking[i],
			L::WheelBackingCornerRadiusDip, 4.0);
		auto backFill = palette.chipFill;
		if (focused)
		{
			backFill = palette.accent;
			backFill.a = 0.10f;
		}
		g.FillPath(backPath.Get(), backFill);
		if (focused) g.StrokePath(backPath.Get(), [&] { auto c = palette.accent; c.a = 0.26f; return c; }(), 1.0);

		const auto viewport = layout.wheelViewport[i];
		ctx->PushAxisAlignedClip(D2D1::RectF(static_cast<float>(viewport.x),
			static_cast<float>(viewport.y), static_cast<float>(viewport.Right()),
			static_cast<float>(viewport.Bottom())), D2D1_ANTIALIAS_MODE_ALIASED);
		const auto slots = frame.columns[i].Slots();
		for (const auto& slot : slots)
		{
			if (slot.opacity <= 0.01) continue;
			wchar_t text[4]{};
			swprintf_s(text, L"%02d", slot.value);
			// SlotView::offsetDip 是相对视口中心的偏移，不是相对视口顶边。
			const L::Box slotBox{ viewport.x,
				viewport.CenterY() + slot.offsetDip - L::WheelRowHeightDip / 2.0,
				viewport.w, L::WheelRowHeightDip };
			auto color = palette.text;
			color.a = static_cast<float>(std::clamp(slot.opacity, 0.0, 1.0));
			g.DrawText(text, slotBox, slot.fontSizeDip, slot.fontWeight, color);
		}

		// 上下 13 DIP 渐隐：用面板表面色盖住，模拟滚轮外的遮罩
		ComPtr<ID2D1GradientStopCollection> stops;
		D2D1_GRADIENT_STOP data[2]{};
		data[0].position = 0.0f;
		data[0].color = palette.surface;
		data[1].position = 1.0f;
		data[1].color = palette.surface;
		data[1].color.a = 0.0f;
		if (SUCCEEDED(ctx->CreateGradientStopCollection(data, 2, stops.GetAddressOf())))
		{
			for (int edge = 0; edge < 2; ++edge)
			{
				ComPtr<ID2D1LinearGradientBrush> brush;
				const float top = static_cast<float>(edge == 0 ? viewport.y
					: viewport.Bottom() - L::WheelEdgeFadeDip);
				const float bottom = top + static_cast<float>(L::WheelEdgeFadeDip);
				auto props = D2D1::LinearGradientBrushProperties(
					D2D1::Point2F(0.0f, edge == 0 ? top : bottom),
					D2D1::Point2F(0.0f, edge == 0 ? bottom : top));
				if (SUCCEEDED(ctx->CreateLinearGradientBrush(props, stops.Get(),
					brush.GetAddressOf())))
				{
					const D2D1_RECT_F rect = D2D1::RectF(static_cast<float>(viewport.x), top,
						static_cast<float>(viewport.Right()), bottom);
					ctx->FillRectangle(rect, brush.Get());
				}
			}
		}
		ctx->PopAxisAlignedClip();
	}
	}

	// 按钮：播放主色圆、两侧浅色圆
	if (modes.play)
	{
		auto playPath = MakeCirclePath(factory, layout.play);
		g.FillPath(playPath.Get(), palette.accent);
		// 三角/暂停条：用两条竖直圆角矩形表达暂停，播放时用四边形
		ComPtr<ID2D1SolidColorBrush> brush;
		// 主色圆上的图标：深色主题用近黑，浅色主题用白，否则对比不足。
		// 这颗图标直接走 FillGeometry（不经 Canvas 那层 fade），透明度得自己乘，
		// 否则收起过渡里圆淡没了、三角还挂在那儿。
		// 跟主题权重一起插值：写成 >0.5 三目，主题渐变的中间那一帧会啪一下换色。
		auto inkColor = ToColor(BarThemeMaterial::MixColor(BarThemeMaterial::Rgb(16, 16, 16),
			BarThemeMaterial::Rgb(255, 255, 255), frame.lightWeight));
		inkColor.a *= static_cast<float>(g.fade);
		if (SUCCEEDED(ctx->CreateSolidColorBrush(inkColor, brush.GetAddressOf())))
		{
			if (frame.model->IsRunning())
			{
				const double barW = 4.0, barH = 18.0;
				const double cx = layout.play.CenterX(), cy = layout.play.CenterY();
				ctx->FillRoundedRectangle(D2D1::RoundedRect(
					D2D1::RectF(static_cast<float>(cx - 8.5), static_cast<float>(cy - barH / 2.0),
						static_cast<float>(cx - 8.5 + barW), static_cast<float>(cy + barH / 2.0)),
					1.5f, 1.5f), brush.Get());
				ctx->FillRoundedRectangle(D2D1::RoundedRect(
					D2D1::RectF(static_cast<float>(cx + 4.5), static_cast<float>(cy - barH / 2.0),
						static_cast<float>(cx + 4.5 + barW), static_cast<float>(cy + barH / 2.0)),
					1.5f, 1.5f), brush.Get());
			}
			else
			{
				ComPtr<ID2D1PathGeometry> triangle;
				if (SUCCEEDED(factory->CreatePathGeometry(triangle.GetAddressOf())))
				{
					ComPtr<ID2D1GeometrySink> sink;
					if (SUCCEEDED(triangle->Open(sink.GetAddressOf())))
					{
						const double cx = layout.play.CenterX() + 2.0, cy = layout.play.CenterY();
						sink->BeginFigure(D2D1::Point2F(static_cast<float>(cx - 6.0),
							static_cast<float>(cy - 9.0)), D2D1_FIGURE_BEGIN_FILLED);
						sink->AddLine(D2D1::Point2F(static_cast<float>(cx + 8.0),
							static_cast<float>(cy)));
						sink->AddLine(D2D1::Point2F(static_cast<float>(cx - 6.0),
							static_cast<float>(cy + 9.0)));
						sink->EndFigure(D2D1_FIGURE_END_CLOSED);
						if (SUCCEEDED(sink->Close())) ctx->FillGeometry(triangle.Get(), brush.Get());
					}
				}
			}
		}

	}
	const L::Box fullscreenBox = FullscreenBox(layout, modes);
	if (modes.reset)
		DrawSecondaryButton(g, palette, layout.reset, false, modes.resetEnabled);
	DrawSecondaryButton(g, palette, fullscreenBox, true);
	// 右上角那颗 ×。无边框之后没有系统标题栏，退出只能自己给一颗。
	DrawCloseButton(g, palette, layout.close, frame.hot == L::ShapeId::Close);

	// 图标下面补一行小字。光一个圆圈谁也认不出是重置还是刷新；
	// 文字贴各自圆的底边，随圆的直径走（主钮大、副钮小），不强行对齐成一行。
	const auto caption = [&](const L::Box& circle, const wchar_t* text, D2D1_COLOR_F color)
	{
		const L::Box box{ circle.x - 20.0, circle.Bottom() + 1.0, circle.w + 40.0, 14.0 };
		g.DrawText(text, box, 10.5, 500, color);
	};
	if (modes.play)
	{
		// 暂停后接着跑，写"继续"才不会让人以为要重头再来
		const wchar_t* label = frame.model->IsRunning() ? L"暂停"
			: (frame.model->State() == M::RunState::Paused ? L"继续" : L"开始");
		caption(layout.play, label, palette.secondaryText);
	}
	if (modes.reset)
	{
		// 设定态按重置等于原地踏步，连字一起压暗
		auto dim = palette.secondaryText;
		if (!modes.resetEnabled) dim.a *= 0.35f;
		caption(layout.reset, L"重置", dim);
	}
	caption(fullscreenBox, L"全屏", palette.secondaryText);

	// 底部进度（收起过渡时跟着面板件一起淡出）
	if (frame.model->TotalSeconds() > 0)
	{
		const double progress = std::clamp(frame.model->Progress(), 0.0, 1.0);
		const L::Box bar{ panel.x, layout.progress.y, panel.w * progress,
			layout.progress.h };
		auto accent = palette.accent;
		accent.a *= static_cast<float>(g.fade);
		ComPtr<ID2D1SolidColorBrush> brush;
		if (SUCCEEDED(ctx->CreateSolidColorBrush(accent, brush.GetAddressOf())))
			ctx->FillRectangle(D2D1::RectF(static_cast<float>(bar.x),
				static_cast<float>(bar.y), static_cast<float>(bar.x + bar.w),
				static_cast<float>(bar.y + bar.h)), brush.Get());
	}
	g.fade = 1.0;
	ctx->PopAxisAlignedClip();
	ctx->SetTransform(prior);
	}

	// 收起态内容：和面板共用同一块正在变形的表面，所以这里只画数字。
	if (eased > 0.001)
	{
		// 数字接在面板件彻底淡净之后进场（0.30 起、0.70 落定）：先看见盒子变形，
		// 再看见数字落定，中间不留任何一帧同时画着两套数字。
		g.fade = std::clamp((eased - 0.30) / 0.40, 0.0, 1.0);
		DrawCardContent(frame, g, palette, cardBox.x, cardBox.y);
		g.fade = 1.0;
	}

}

// 全屏 = 整屏一块纯色 + 中间一张放大版的收起态卡片。样式只有一份（DrawCard），
// 放大靠变换矩阵，不用第二套绘制，卡片将来改了长相这里自动跟。


void DrawStage(Frame& frame, Canvas& g, const Palette& palette, double widthDip,
	double heightDip, double deviceScale, double ease, double fromX, double fromY)
{
	auto* ctx = g.Context();
	// 自带的变换：DIP → 像素靠 deviceScale，内容再加一层 k。别继承外面的，Render 那条路
	// 只设了一个 DIP→像素，而这里的成对缩放/平移必须一次算对，否则卡片偏到左上角。
	const float s = static_cast<float>(deviceScale);
	ctx->SetTransform(D2D1::Matrix3x2F::Scale(s, s));
	// 纯色底：深色端 #0C0C0C、浅色端 #E2E2E2（跟非合成路径那块底同一个值）。
	// 不能用 surface——卡片自己就是那个色，铺满之后卡片整个消失，只剩一圈投影。
	// 底色 alpha 跟着 ease 走：ease=0 那一帧整屏还是桌面（透明），内容才能"接着原位
	// 长大"，而不是先闪一整块纯色再飞出来。
	auto bg = palette.backdrop;
	bg.a = static_cast<float>(ease);
	g.FillRect(D2D1::RectF(0.0f, 0.0f, static_cast<float>(widthDip),
		static_cast<float>(heightDip)), bg);

	// 全屏不是"卡片单独飞"：面板就在原地一边收成卡片（DrawPanel 那条 morph），一边
	// 整体放大到 k、中心走到屏心。两件事同一帧推进，高度从 382 单调收到 220，
	// 不会先缩成一张小卡再弹起来，也不会出现"先收再放"的停顿。
	const auto panel = L::ComputePanel().surface;
	const auto card = L::ComputeCard().surface;
	const L::Box cardBox{ panel.x + (panel.w - card.w) / 2.0,
		panel.y + (panel.h - card.h) / 2.0, card.w, card.h };
	const L::Box morph = LerpBox(panel, cardBox, SmoothStep(std::clamp(frame.card, 0.0, 1.0)));
	// 内容占屏宽 52%：1440 宽下是 396→749 DIP，大得够远看；窄屏收着点，别顶到边。
	// 放大倍数和中心都按 ease 插值：ease=0 时 k=1、中心=进全屏前那一眼的位置，
	// 这一帧跟面板路径画出来的东西严丝合缝，眼睛看不出换过窗口；ease=1 就是定态。
	const double targetScale = std::clamp(widthDip * 0.52 / card.w, 1.3, 2.4);
	const double k = 1.0 + (targetScale - 1.0) * ease;
	const double centerX = fromX + (widthDip * 0.5 - fromX) * ease;
	const double centerY = fromY + (heightDip * 0.5 - fromY) * ease;
	ctx->SetTransform(
		D2D1::Matrix3x2F::Scale(static_cast<float>(k * deviceScale),
			static_cast<float>(k * deviceScale))
		* D2D1::Matrix3x2F::Translation(
			static_cast<float>((centerX - morph.CenterX() * k) * deviceScale),
			static_cast<float>((centerY - morph.CenterY() * k) * deviceScale)));
	detail::DrawPanel(frame, g, palette);
	ctx->SetTransform(D2D1::IdentityMatrix());
}

// 只画内容：三格数字 + 冒号。表面由调用方画——留着这一层，
// 收起过渡时面板和卡片才共用同一块"正在变形"的表面。
void DrawCardContent(Frame& frame, Canvas& g, const Palette& palette, double dx,
	double dy)
{
	auto* factory = g.D2DFactory();
	auto card = L::ComputeCard();
	auto Shift = [dx, dy](L::Box& box) { box.x += dx; box.y += dy; };
	for (auto& tile : card.tiles) Shift(tile);
	for (auto& pair : card.colonDots) { Shift(pair[0]); Shift(pair[1]); }

	// 卡片每格就是一只窄视口滚轮：行高抬到格高，字号按比例放大，
	// 复用面板那套弹簧，所以收起态在跑秒时也会滚。
	constexpr double cardRowDip = L::CardTileHeightDip;
	constexpr double rowScale = cardRowDip / L::WheelRowHeightDip;
	constexpr double fontScale = L::CardDigitFontSizeDip / W::CenterFontSizeDip;
	for (int i = 0; i < 3; ++i)
	{
		auto tilePath = MakeRoundedPath(factory, card.tiles[i], 6.0, 4.0);
		auto fill = palette.chipFill;
		fill.a = 0.10f;
		g.FillPath(tilePath.Get(), fill);

		const auto& tile = card.tiles[i];
		g.Context()->PushAxisAlignedClip(D2D1::RectF(static_cast<float>(tile.x),
			static_cast<float>(tile.y), static_cast<float>(tile.Right()),
			static_cast<float>(tile.Bottom())), D2D1_ANTIALIAS_MODE_ALIASED);
		for (const auto& slot : frame.columns[i].Slots())
		{
			if (slot.opacity <= 0.01) continue;
			const L::Box slotBox{ tile.x,
				tile.CenterY() + slot.offsetDip * rowScale - cardRowDip / 2.0,
				tile.w, cardRowDip };
			wchar_t text[4]{};
			swprintf_s(text, L"%02d", slot.value);
			auto color = palette.text;
			color.a *= static_cast<float>(slot.opacity);
			g.DrawText(text, slotBox, slot.fontSizeDip * fontScale,
				slot.fontWeight, color);
		}
		g.Context()->PopAxisAlignedClip();
	}
	for (int i = 0; i < 2; ++i)
	{
		for (int dot = 0; dot < 2; ++dot)
		{
			const auto& box = card.colonDots[i][dot];
			g.FillPath(MakeCirclePath(factory, box).Get(), palette.secondaryText);
		}
	}
}


void DrawCard(Frame& frame, Canvas& g, const Palette& palette, double dx, double dy)
{
	auto* factory = g.D2DFactory();
	auto card = L::ComputeCard();
	auto Shift = [dx, dy](L::Box& box) { box.x += dx; box.y += dy; };
	Shift(card.surface);
	// 全屏那张卡底下是不透明的底板，投影照样走同一套带绘制：
	// 原来那层"偏移 3 DIP 的实心圆角矩形"在纯色底上就是一圈硬边。
	DrawMaterialShadow(g, palette.shadow, card.surface, L::CardCornerRadiusDip,
		L::CardExponent, 1.0);
	auto surfacePath = MakeRoundedPath(factory, card.surface, L::CardCornerRadiusDip,
		L::CardExponent);
	g.FillPath(surfacePath.Get(), palette.surface);
	// 无边框：卡片只有材质和投影，没有那圈 1 px 描边。
	DrawCardContent(frame, g, palette, dx, dy);
}

// 无边框没有系统标题栏，"退出"得自己给一颗。常态只有两根斜线，悬停才补一层底。
void DrawCloseButton(Canvas& g, const Palette& palette, const L::Box& box, bool hovered)
{
	auto* factory = g.D2DFactory();
	auto* ctx = g.Context();
	if (!factory || !ctx) return;

	if (hovered)
	{
		auto circle = MakeCirclePath(factory, box);
		auto fill = palette.subtleFill;
		fill.a = 0.18f * static_cast<float>(g.fade);
		if (circle) g.FillPath(circle.Get(), fill);
	}

	auto ink = palette.secondaryText;
	ink.a *= static_cast<float>(g.fade);
	ComPtr<ID2D1SolidColorBrush> brush;
	if (FAILED(ctx->CreateSolidColorBrush(ink, brush.GetAddressOf()))) return;

	ComPtr<ID2D1PathGeometry> cross;
	if (FAILED(factory->CreatePathGeometry(cross.GetAddressOf()))) return;
	ComPtr<ID2D1GeometrySink> sink;
	if (FAILED(cross->Open(sink.GetAddressOf()))) return;
	const float cx = static_cast<float>(box.CenterX());
	const float cy = static_cast<float>(box.CenterY());
	const float d = 4.6f;
	sink->BeginFigure(D2D1::Point2F(cx - d, cy - d), D2D1_FIGURE_BEGIN_FILLED);
	sink->AddLine(D2D1::Point2F(cx + d, cy + d));
	sink->EndFigure(D2D1_FIGURE_END_OPEN);
	sink->BeginFigure(D2D1::Point2F(cx + d, cy - d), D2D1_FIGURE_BEGIN_FILLED);
	sink->AddLine(D2D1::Point2F(cx - d, cy + d));
	sink->EndFigure(D2D1_FIGURE_END_OPEN);
	if (FAILED(sink->Close())) return;

	const D2D1_STROKE_STYLE_PROPERTIES styleProps = D2D1::StrokeStyleProperties(
		D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_FLAT,
		D2D1_LINE_JOIN_MITER, 4.0f, D2D1_DASH_STYLE_SOLID, 0.0f);
	ComPtr<ID2D1StrokeStyle> strokeStyle;
	if (FAILED(factory->CreateStrokeStyle(styleProps, nullptr, 0,
		strokeStyle.GetAddressOf()))) return;
	ctx->DrawGeometry(cross.Get(), brush.Get(), 1.8f, strokeStyle.Get());
}


void DrawSecondaryButton(Canvas& g, const Palette& palette, const L::Box& box,
	bool fullscreen, bool enabled)
{
	auto* factory = g.D2DFactory();
	auto* ctx = g.Context();
	auto circle = MakeCirclePath(factory, box);
	auto fill = palette.subtleFill;
	fill.a = 0.18f;
	if (!enabled) fill.a = 0.06f;
	g.FillPath(circle.Get(), fill);

	// 不可点时整颗图标压到 30%，底也压暗：让人一眼看出"现在按了没反应"，
	// 而不是点了之后怀疑程序卡住。
	auto ink = palette.text;
	if (!enabled) ink.a *= 0.30f;
	ink.a *= static_cast<float>(g.fade);
	ComPtr<ID2D1SolidColorBrush> brush;
	if (FAILED(ctx->CreateSolidColorBrush(ink, brush.GetAddressOf()))) return;
	const double cx = box.CenterX(), cy = box.CenterY();

	const D2D1_STROKE_STYLE_PROPERTIES styleProps = D2D1::StrokeStyleProperties(
		D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_FLAT,
		D2D1_LINE_JOIN_MITER, 4.0f, D2D1_DASH_STYLE_SOLID, 0.0f);
	ComPtr<ID2D1StrokeStyle> strokeStyle;
	if (FAILED(factory->CreateStrokeStyle(styleProps, nullptr, 0,
		strokeStyle.GetAddressOf()))) return;

	ComPtr<ID2D1PathGeometry> stroke;
	if (FAILED(factory->CreatePathGeometry(stroke.GetAddressOf()))) return;
	ComPtr<ID2D1GeometrySink> sink;
	if (FAILED(stroke->Open(sink.GetAddressOf()))) return;

	if (fullscreen)
	{
		// 四角外张括角
		const double outer = 7.2, arm = 4.6;
		for (int i = 0; i < 4; ++i)
		{
			const double sx = (i & 1) ? 1.0 : -1.0;
			const double sy = (i & 2) ? 1.0 : -1.0;
			sink->BeginFigure(D2D1::Point2F(static_cast<float>(cx + sx * outer),
				static_cast<float>(cy + sy * (outer - arm))), D2D1_FIGURE_BEGIN_HOLLOW);
			sink->AddLine(D2D1::Point2F(static_cast<float>(cx + sx * outer),
				static_cast<float>(cy + sy * outer)));
			sink->AddLine(D2D1::Point2F(static_cast<float>(cx + sx * (outer - arm)),
				static_cast<float>(cy + sy * outer)));
			sink->EndFigure(D2D1_FIGURE_END_OPEN);
		}
		if (SUCCEEDED(sink->Close()))
			ctx->DrawGeometry(stroke.Get(), brush.Get(), 1.8f, strokeStyle.Get());
		return;
	}

	// 重置：开口圆环 + 坐在环末端的三角箭尖。缺口 75°，否则箭尖和环黏成一团。
	const double r = 7.2;
	const double a1 = 4.712;               // 环末端停在 12 点，箭尖朝右
	const double a0 = a1 - 4.98;           // 缺口落在 1–2 点方向
	const auto point = [&](double a)
	{
		return D2D1::Point2F(static_cast<float>(cx + r * std::cos(a)),
			static_cast<float>(cy + r * std::sin(a)));
	};
	// 弧自己折线化：ArcSegment 的顺/逆时针在 y 轴向下的空间里跟直觉反着来，
	// 折线采样没有这个歧义。
	sink->BeginFigure(point(a0), D2D1_FIGURE_BEGIN_HOLLOW);
	constexpr int segments = 48;
	for (int i = 1; i <= segments; ++i)
		sink->AddLine(point(a0 + (a1 - a0) * i / segments));
	sink->EndFigure(D2D1_FIGURE_END_OPEN);
	if (SUCCEEDED(sink->Close()))
		ctx->DrawGeometry(stroke.Get(), brush.Get(), 1.8f, strokeStyle.Get());

	const double px = cx + r * std::cos(a1), py = cy + r * std::sin(a1);
	const double tx = -std::sin(a1), ty = std::cos(a1);   // 顺时针切线
	const double ux = std::cos(a1), uy = std::sin(a1);    // 径向朝外
	ComPtr<ID2D1PathGeometry> head;
	if (FAILED(factory->CreatePathGeometry(head.GetAddressOf()))) return;
	ComPtr<ID2D1GeometrySink> headSink;
	if (FAILED(head->Open(headSink.GetAddressOf()))) return;
	const double len = 5.4, wide = 3.4, inset = 0.8;
	headSink->BeginFigure(D2D1::Point2F(static_cast<float>(px + tx * len),
		static_cast<float>(py + ty * len)), D2D1_FIGURE_BEGIN_FILLED);
	headSink->AddLine(D2D1::Point2F(
		static_cast<float>(px + ux * wide - tx * inset),
		static_cast<float>(py + uy * wide - ty * inset)));
	headSink->AddLine(D2D1::Point2F(
		static_cast<float>(px - ux * wide - tx * inset),
		static_cast<float>(py - uy * wide - ty * inset)));
	headSink->EndFigure(D2D1_FIGURE_END_CLOSED);
	if (SUCCEEDED(headSink->Close()))
		ctx->FillGeometry(head.Get(), brush.Get());
}

}

namespace Inkeys::UI::Timer::Scene
{
	Palette ResolvePalette(double lightWeight)
	{
		const auto material = BarThemeMaterial::Resolve(lightWeight, detail::DarkSurfaceColor,
			detail::DarkFrameColor);
		const auto accentDark = detail::DarkAccentColor;
		const auto accentLight = BarThemeMaterial::LightColor(BarThemeMaterial::ColorRole::Accent);
		const auto textLight = BarThemeMaterial::LightColor(BarThemeMaterial::ColorRole::TextPrimary);
		const auto subtleLight = BarThemeMaterial::LightColor(BarThemeMaterial::ColorRole::SubtleFill);

		Palette palette;
		const float w = static_cast<float>(lightWeight);
		palette.surface = detail::ToColor(material.surface,
			static_cast<float>(detail::PanelFillOpacity));
		palette.frame = detail::ToColor(material.surfaceFrame,
			static_cast<float>(0.18 * material.frameOpacityScale));
		palette.accent = detail::ToColor(BarThemeMaterial::MixColor(accentDark, accentLight,
			lightWeight));
		palette.text = detail::ToColor(BarThemeMaterial::MixColor(BarThemeMaterial::Rgb(255, 255, 255),
			textLight, lightWeight));
		palette.secondaryText = palette.text;
		palette.secondaryText.a = 0.55f;
		// 浅色端不能用"白 + 低透明度"，在白底上等于没画；改成中性黑低透明度。
		// 两端各自都对，中间也得连续：颜色插值、透明度线性，别用 0.5 一刀切。
		palette.subtleFill = detail::ToColor(
			BarThemeMaterial::MixColor(BarThemeMaterial::Rgb(0, 0, 0), subtleLight, w),
			static_cast<float>(0.07 + (0.22 - 0.07) * w));
		palette.chipFill = detail::ToColor(
			BarThemeMaterial::MixColor(BarThemeMaterial::Rgb(255, 255, 255),
				BarThemeMaterial::Rgb(0, 0, 0), w),
			static_cast<float>(0.07 + (0.05 - 0.07) * w));
		palette.backdrop = detail::ToColor(BarThemeMaterial::MixColor(BarThemeMaterial::Rgb(12, 12, 12),
			BarThemeMaterial::Rgb(226, 226, 226), lightWeight));
		palette.shadow = detail::ToColor(BarThemeMaterial::Rgb(0, 0, 0),
			static_cast<float>(0.35 * (1.0 - w) + 0.10 * w));
		return palette;
	}

	bool ActionEnabled(const Modes& modes, Action action) noexcept
	{
		switch (action)
		{
		case Action::Chip: return modes.chips && modes.edit;
		case Action::Wheel: return modes.wheels && modes.edit;
		case Action::Play: return modes.play;
		case Action::Reset: return modes.reset && modes.resetEnabled;
		case Action::Tab: return modes.tabs;
		case Action::Fullscreen: return true;
		case Action::Close: return true;
		case Action::Surface: return true;
		default: return false;
		}
	}

	Layout::Box FullscreenBox(const Layout::PanelLayout& layout, const Modes& modes) noexcept
	{
		L::Box box = layout.fullscreen;
		if (!modes.play)
			box.x = layout.surface.x + (layout.surface.w - box.w) / 2.0;
		return box;
	}

	Modes ModesFor(const Model& model) noexcept
	{
		Modes modes;
		switch (model.Segment())
		{
		case M::SegmentKind::Stopwatch:
			modes.chips = false;
			modes.wheels = false;
			modes.readout = true;
			break;
		case M::SegmentKind::Clock:
			modes.chips = false;
			modes.wheels = false;
			modes.readout = true;
			modes.play = false;
			modes.reset = false;
			break;
		case M::SegmentKind::Countdown:
		default:
			modes.readout = model.IsRunning();
			modes.edit = model.State() == M::RunState::Setup;
			break;
		}
		// 设定态（Setup）= 还没开始计时，"重置"回到的就是眼前这个值，所以置灰。
		modes.resetEnabled = modes.reset && model.CanReset();
		// 跑着、响铃、响完停在那（Finished）时锁 tab；暂停放开——跟模型层 SetSegment 的
		// 闸门一一对应，写反了就是"点得动但换不了段"或者"点不动却很安静地换了段"。
		modes.tabs = model.State() == M::RunState::Setup || model.State() == M::RunState::Paused;
		return modes;
	}

	void Draw(Frame& frame)
	{
		if (!frame.surface || !frame.model || !frame.columns) return;
		auto* ctx = frame.surface->Context();
		if (!ctx) return;

		const auto palette = ResolvePalette(frame.lightWeight);
		detail::Canvas g;
		g.surface = frame.surface;
		g.text = &detail::CacheFor(frame.surface->Write());
		g.fade = frame.fade;

		if (frame.stage)
		{
			// 全屏自带变换（整屏底色 + 放大卡片），别继承面板那套坐标。
			detail::DrawStage(frame, g, palette, frame.stageWidthDip, frame.stageHeightDip,
				frame.deviceScale, detail::SmoothStep(frame.stageMix), frame.stageFromXDip,
				frame.stageFromYDip);
			return;
		}

		// 面板坐标系：DIP → 像素，再平移到窗口里的面板原点（留白 + 居中 shift 由窗口算）。
		const float s = static_cast<float>(frame.deviceScale);
		ctx->SetTransform(D2D1::Matrix3x2F::Scale(s, s)
			* D2D1::Matrix3x2F::Translation(
				static_cast<float>(frame.originXDip * frame.deviceScale),
				static_cast<float>(frame.originYDip * frame.deviceScale)));
		detail::DrawPanel(frame, g, palette);
	}
}

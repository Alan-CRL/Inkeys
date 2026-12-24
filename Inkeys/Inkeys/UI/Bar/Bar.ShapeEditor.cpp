module;
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../../../IdtMain.h"
#include "../../../../Tests/support/Record.h"
#include "../../../../Tests/support/Shard.h"
#include "../../../IdtState.h"
#include "../../../IdtI18n.h"
#include "../../../IdtI18nKeys.g.h"
#include "../../Drawing/Draw3/Draw3.ShapeInteraction.h"
#include "../../Drawing/Draw3/Draw3.PresentationLayers.h"
#include "../../Drawing/Draw3/Draw3.Bridge.h"
#include <ink_stroke_modeler/stroke_modeler.h>
#include <d2d1_1helper.h>
#include <wincodec.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <condition_variable>
#include <limits>
#include <atomic>
#include <vector>
#include <deque>
#include <filesystem>
#include <fstream>
#include <cstring>
#include <crtdbg.h>
#include <cstdint>
#include <span>

module Inkeys.UI.Bar;
import :Scene;
import :Main;
import :Layout;
import :Theme;
import Inkeys.UI.UI3;
import Inkeys.UI.UI3.FramePacing;
import Inkeys.UI.UI3.SurfaceCapacity;
import Inkeys.UI.Bar.EraserAttributeMotion;
import Inkeys.Drawing.Draw3.drawing_controller;
import Inkeys.Drawing.Draw3.ink_prediction;
import Inkeys.Drawing.Draw3.graphics_initialization;
import Inkeys.UI.UI3.Material;
import Inkeys.UI.Bar.ShapeGesture;
import Inkeys.UI.Bar.PanelLayoutModel;
import Inkeys.Other.Config;
import Inkeys.UI.Bar.Haptics;
import Inkeys.UI.UI3.Interaction;
import Inkeys.UI.UI3.Progress;

using namespace Inkeys::UI::UI3;
extern const double BarUiDividerRadius;
extern const double BarUiDividerCursorLightIntensity;
extern const double BarDrawAttributeSurfaceOpacity;
namespace Inkeys::UI::Bar
{
	using namespace Inkeys::Drawing::Draw3;
	using namespace draw3::shapes;
	SurfaceSharedLighting ReadShapeEditorSharedLighting() noexcept
	{ return ReadSharedLighting().lighting; }
	namespace
	{
		// 离屏入口也需在首帧发布前完成订阅，保持原发布端的无条件检查。
		// 两个光照域都订阅，但只有编辑器当前所在的域会唤醒它。
		std::atomic<LightingDomain> shapeEditorLightingDomain{LightingDomain::Desktop};
		// 唤醒目标：已提交的可见面板（屏幕像素）。与光照损伤同口径“面板 ∩ 影响圆”（面板内按钮、色块、分隔线也有点光描边），
		// 光照不经过编辑器面板时不唤醒。须先于下方订阅登记构造、后于它析构。
		struct ShapeLightingWakeTarget
		{
			std::mutex mutex;
			std::vector<RECT> panels;
			double outset = 0;
		} shapeLightingWake;
		LightingSubscriptionTarget ShapeLightingTarget(LightingDomain domain)
		{
			LightingSubscriptionTarget target;target.enabled=shapeEditorLightingDomain.load()==domain;
			{
				std::scoped_lock lock(shapeLightingWake.mutex);
				for(const RECT& panel:shapeLightingWake.panels)target.borders.push_back({panel,panel,true});
				target.damageOutsetPixels=shapeLightingWake.outset;
			}
			target.notify=[]{
				Inkeys::Drawing::Draw3::RequestShapeEditorRefresh();
			};
			return target;
		}
		struct ShapeLightingRegistration
		{
			LightingSubscriberToken token=AddSharedLightingSubscriber([]{return ShapeLightingTarget(LightingDomain::Desktop);});
			LightingSubscriberToken whiteboardToken=AddSharedLightingSubscriber(
				[]{return ShapeLightingTarget(LightingDomain::Whiteboard);},LightingDomain::Whiteboard);
			~ShapeLightingRegistration(){RemoveSharedLightingSubscriber(token);RemoveSharedLightingSubscriber(whiteboardToken);}
		} shapeLightingRegistration;

		constexpr unsigned Color = 1, Style = 2, Pattern = 5, Thickness = 9, Sides = 12, Swatch = Sides+GeometrySidesCount, Tone = Swatch+11, Rotate = Tone+1;
		constexpr unsigned SidesEntry = Rotate+1, Aux = SidesEntry+1, Custom = Aux+3, PickerClose = Custom+1;
		constexpr unsigned TriangleMode = PickerClose+1, TrapezoidMode = TriangleMode+3, Finish = TrapezoidMode+1, FlipHorizontal = Finish+1, FlipVertical = FlipHorizontal+1, Rotate45 = FlipVertical+1, Rotate90 = Rotate45+1, PaletteClose = Rotate90+1, Count = PaletteClose+1;
		constexpr unsigned PaletteHit = 100, OutsideLayerHit = 101;
		// 样式栏操作后保持不动的时长（同主栏撤回 chrome 空闲期）；停指后预测外推的最长存活。
		constexpr auto ToolbarIdleHold = std::chrono::seconds(3);
		constexpr auto PredictionLinger = std::chrono::milliseconds(30);
		constexpr std::array<Auxiliary, 3> AuxiliaryBits{Auxiliary::Center, Auxiliary::Foci, Auxiliary::Diagonals};
		constexpr std::array<unsigned, 23> ToolbarItems{Color, Style, Style+1, Pattern, Pattern+1, Pattern+2, Pattern+3,
			Thickness, Thickness+1, Thickness+2, SidesEntry, TriangleMode, TriangleMode+1, TriangleMode+2, TrapezoidMode, Aux, Aux+1, Aux+2, FlipHorizontal, FlipVertical, Rotate45, Rotate90, Finish};
		constexpr std::array<unsigned, 8> GroupStarts{Style, Pattern, Thickness, SidesEntry, TriangleMode, TrapezoidMode, Aux, Finish};
		unsigned EditorPanel(unsigned id)
		{
			return id >= Sides && id<Swatch ? 1 : (id >= Swatch && id<Tone) || id == Custom || id == PaletteClose ? 2 : id == Tone || id == PickerClose ? 3 : 0;
		}
		double ShapeWidthScale(const ShapeObject& object)
		{
			const auto& t = object.transform;
			return std::sqrt(std::abs(static_cast<double>(t.m11)*t.m22-static_cast<double>(t.m12)*t.m21));
		}
		D2D1_RECT_F EditorRect(EraserAttributeRect r)
		{
			return {static_cast<FLOAT>(r.left), static_cast<FLOAT>(r.top), static_cast<FLOAT>(r.right), static_cast<FLOAT>(r.bottom)};
		}
		EraserAttributeRect EditorRect(D2D1_RECT_F r)
		{
			return {r.left, r.top, r.right, r.bottom};
		}
		EraserSurfacePose FitEditorPose(EraserSurfacePose pose, EraserAttributeRect shell, EraserAttributeRect work)
		{
			// UiFitSurfacePose只平移；先按GeometryAttribute同一方式约束回弹峰值，再夹紧位置。
			const double bounded = (std::min)({pose.scale, work.Width()/shell.Width(), work.Height()/shell.Height()});
			if (bounded>0 && bounded<pose.scale)
			{
				const auto current = pose.Apply(shell); const double cx = EraserRectCenterX(current), cy = EraserRectCenterY(current);
				pose.scale = bounded; pose.x = cx-EraserRectCenterX(shell)*bounded; pose.y = cy-EraserRectCenterY(shell)*bounded;
			}
			pose = UiFitSurfacePose(pose, shell, work);
			// 贴边包络相减可能多出浮点尾差，不能因此跳过整轴夹紧；直接约束平移量。
			const double left = work.left-shell.left*pose.scale, top = work.top-shell.top*pose.scale;
			const double right = work.right-shell.right*pose.scale, bottom = work.bottom-shell.bottom*pose.scale;
			pose.x = (std::clamp)(pose.x, left, right >= left ? right : left);
			pose.y = (std::clamp)(pose.y, top, bottom >= top ? bottom : top);
			return pose;
		}
		EraserSurfacePose ResolveEditorPickerPose(double geometryProgress, EraserAttributeRect work,
			EraserAttributeRect paletteRect, double triggerX, double triggerY, bool preferBelow, bool& placedBelow)
		{
			const EraserAttributeRect panel{0, 0, 300, 209};
			// 就近贴住色板，空间不足时允许盖住下层，只按工作区限制尺寸。
			const double fit = (std::min)({1., work.Width()/panel.Width(), work.Height()/panel.Height()});
			const double top = preferBelow ? paletteRect.bottom+8 : paletteRect.top-8-panel.Height()*fit;
			const auto base = FitEditorPose({fit, triggerX-panel.Width()*fit/2, top}, panel, work);
			placedBelow = EraserRectCenterY(base.Apply(panel)) >= EraserRectCenterY(paletteRect);
			const double ax = (triggerX-base.x)/base.scale, ay = (triggerY-base.y)/base.scale;
			const auto pose = UiResolveSurfacePose(panel, {ax, ay, ax, ay}, geometryProgress, 300.*60./370.);
			return FitEditorPose(UiComposeSurfacePose(base, pose), panel, work);
		}
		bool EmptyRect(RECT r)
		{
			return r.right <= r.left || r.bottom <= r.top;
		}

		bool Inside(D2D1_RECT_F r, double x, double y)
		{
			return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
		}

		COLORREF ShapeRgbToUiColor(std::uint32_t rgb) noexcept
		{
			return RGB((rgb>>16)&255, (rgb>>8)&255, rgb&255);
		}

		std::uint32_t UiColorToShapeRgb(COLORREF color) noexcept
		{
			return (static_cast<std::uint32_t>(GetRValue(color))<<16)|(static_cast<std::uint32_t>(GetGValue(color))<<8)|GetBValue(color);
		}

		void InitShape(UiShapeClass& p, double radius, double opacity)
		{
			p.Initialization(0, 0, 1, 1, radius, radius, ButtonFrameThicknessDip, GetThemeColor(ThemeColorEnum::Surface),
				GetThemeColor(ThemeColorEnum::SurfaceFrame));
			p.enable.Initialization(true);
			p.pct.SetDirect(opacity);
			p.framePct.emplace(BarMainBarFrameOpacity);
			p.frameLightPct.emplace(BarMainBarFrameOpacity);
			p.frameRendering = UiFrameRenderingEnum::PointLight;
			p.frameLightColor = UiFrameLightColorEnum::PenWhenDrawing;
		}

		void PlaceShape(UiShapeClass& p, double x, double y, double w, double h)
		{
			p.x.SetDirect(x+w/2);
			p.y.SetDirect(y+h/2);
			p.w.SetDirect(w);
			p.h.SetDirect(h);
			p.UpInh({x, y});
		}

		bool HasOpacity(BarButtonClass& p)
		{
			return p.icon.pct.val > .000001 || p.name.pct.val > .000001 || p.button.pct.val > .000001;
		}

		bool SaveEditorPng(const std::filesystem::path& path, const BYTE* bytes, UINT width, UINT height, UINT stride)
		{
			Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
			Microsoft::WRL::ComPtr<IWICStream> stream;
			Microsoft::WRL::ComPtr<IWICBitmapEncoder> encoder;
			Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
			Microsoft::WRL::ComPtr<IPropertyBag2> properties;
			HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
			if (SUCCEEDED(hr)) hr = factory->CreateStream(&stream);
			if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
			if (SUCCEEDED(hr)) hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
			if (SUCCEEDED(hr)) hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
			if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&frame, &properties);
			if (SUCCEEDED(hr)) hr = frame->Initialize(properties.Get());
			if (SUCCEEDED(hr)) hr = frame->SetSize(width, height);
			WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
			if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&format);
			if (SUCCEEDED(hr)) hr = frame->WritePixels(height, stride, height*stride, const_cast<BYTE*>(bytes));
			if (SUCCEEDED(hr)) hr = frame->Commit();
			if (SUCCEEDED(hr)) hr = encoder->Commit();
			return SUCCEEDED(hr);
		}

		template<class Target>
		std::vector<BYTE> ReadEditorPixels(Target& frameTarget, SIZE extent)
		{
			auto* dc = frameTarget.DeviceContext();
			auto* target = frameTarget.TargetBitmap();
			if (!dc || !target || extent.cx <= 0 || extent.cy <= 0) return {};
			Microsoft::WRL::ComPtr<ID2D1Bitmap1> readable;
			const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ|D2D1_BITMAP_OPTIONS_CANNOT_DRAW, target->GetPixelFormat());
			const D2D1_RECT_U crop{0, 0, static_cast<UINT32>(extent.cx), static_cast<UINT32>(extent.cy)};
			if (FAILED(dc->CreateBitmap({crop.right, crop.bottom}, nullptr, 0, &props, &readable)) || FAILED(readable->CopyFromBitmap(nullptr,
				target, &crop))) return {};
			D2D1_MAPPED_RECT mapped{};
			if (FAILED(readable->Map(D2D1_MAP_OPTIONS_READ, &mapped))) return {};
			std::vector<BYTE> pixels(static_cast<size_t>(extent.cx)*extent.cy*4);
			for (LONG row = 0; row<extent.cy; ++row) std::memcpy(pixels.data()+static_cast<size_t>(row)*extent.cx*4,
				mapped.bits+static_cast<size_t>(row)*mapped.pitch, extent.cx*4);
			readable->Unmap();
			return pixels;
		}

		std::array<double, 3> EditorPixelRgb(const std::vector<BYTE>& pixels, SIZE extent, int x, int y)
		{
			if (x<0 || y<0 || x >= extent.cx || y >= extent.cy || pixels.size() != static_cast<size_t>(extent.cx)*extent.cy*4) return {};
			const size_t p = (static_cast<size_t>(y)*extent.cx+x)*4;
			const double alpha = pixels[p+3];
			if (alpha<180) return {-1, -1, -1};
			return {(std::min)(255., pixels[p+2]*255./alpha), (std::min)(255., pixels[p+1]*255./alpha), (std::min)(255., pixels[p]*255./alpha)};
		}

		struct EditorGlyphEvidence
		{
			unsigned pixels = 0;
			double peak = 0;
		};
		EditorGlyphEvidence InspectEditorGlyph(const std::vector<BYTE>& pixels, SIZE extent, D2D1_RECT_F rect, POINT background,
			COLORREF foreground, std::optional<COLORREF> sourceBackground = std::nullopt)
		{
			EditorGlyphEvidence result;
			if (rect.right <= rect.left || rect.bottom <= rect.top) return result;
			const auto base = sourceBackground ? std::array<double, 3>{double(GetRValue(*sourceBackground)), double(GetGValue(*sourceBackground)),
				double(GetBValue(*sourceBackground))} : EditorPixelRgb(pixels, extent, background.x, background.y);
			if (base[0]<0) return result;
			const std::array<double, 3> target{double(GetRValue(foreground)), double(GetGValue(foreground)), double(GetBValue(foreground))};
			std::array<double, 3> delta{};
			double norm = 0;
			for (unsigned c = 0; c<3; ++c)
			{
				delta[c] = target[c]-base[c];
				norm += delta[c]*delta[c];
			}
			if (norm<100) return result;
			for (int y = (std::max)(0, static_cast<int>(std::ceil(rect.top))); y<(std::min)(extent.cy,
				static_cast<LONG>(rect.bottom)); ++y) for (int x = (std::max)(0, static_cast<int>(std::ceil(rect.left))); x<(std::min)(extent.cx,
				static_cast<LONG>(rect.right)); ++x)
			{
				const auto actual = EditorPixelRgb(pixels, extent, x, y);
				if (actual[0]<0) continue;
				double projection = 0;
				for (unsigned c = 0; c<3; ++c) projection += (actual[c]-base[c])*delta[c];
				projection /= norm;
				double residual = 0;
				for (unsigned c = 0; c<3; ++c)
				{
					const double error = actual[c]-base[c]-projection*delta[c];
					residual += error*error;
				}
				if (projection>.20 && projection<1.15 && residual<(sourceBackground ? 36. : (std::max)(324., norm*.04)))
				{
					++result.pixels;
					result.peak = (std::max)(result.peak, projection);
				}
			}
			return result;
		}

		struct EditorFrameVisual
		{
			D2D1_ROUNDED_RECT rounded;
			D2D1::Matrix3x2F transform;
			FLOAT thickness;
		};
		EditorFrameVisual ResolveEditorFrame(const ShapeUiSnapshot& snapshot, RECT bounds, double scale)
		{
			const auto& t = snapshot.object->transform;
			const double sx = std::hypot(t.m11, t.m12);
			const double sy = (t.m11 * t.m22 - t.m12 * t.m21) / sx;
			const auto& f = snapshot.frameRect;
			const FLOAT left = static_cast<FLOAT>((std::min)(f.left * sx, f.right * sx));
			const FLOAT top = static_cast<FLOAT>((std::min)(f.top * sy, f.bottom * sy));
			const FLOAT width = static_cast<FLOAT>((std::max)(scale, (f.right - f.left) * sx));
			const FLOAT height = static_cast<FLOAT>((std::max)(scale, std::abs((f.bottom - f.top) * sy)));
			// 轴向缩放烘焙进矩形尺寸，D2D矩阵只保留旋转和平移，线宽与圆角不随对象缩放。
			return {D2D1::RoundedRect({left, top, left + width, top + height}, static_cast<FLOAT>(6 * scale), static_cast<FLOAT>(6 * scale)),
				D2D1::Matrix3x2F(static_cast<FLOAT>(t.m11 / sx), static_cast<FLOAT>(t.m12 / sx), static_cast<FLOAT>(-t.m12 / sx),
				static_cast<FLOAT>(t.m11 / sx), static_cast<FLOAT>(snapshot.canvasOriginX + t.dx - bounds.left),
				static_cast<FLOAT>(snapshot.canvasOriginY + t.dy - bounds.top)), static_cast<FLOAT>(2 * scale)};
		}
		PresetKind EditorPreset(const ShapeObject& object) noexcept
		{
			return object.construction ? object.construction->tool.preset : object.kind == Kind::Line ? PresetKind::Line
				: object.kind == Kind::Circle ? PresetKind::Circle : object.kind == Kind::Ellipse ? PresetKind::Ellipse : PresetKind::Rectangle;
		}
		bool ShowEditorFrame(PresetKind preset) noexcept
		{
			return preset != PresetKind::Line && preset != PresetKind::Arrow && preset != PresetKind::Rectangle;
		}

		std::wstring Resource(unsigned id)
		{
			if (id >= Style && id < Pattern) return std::array<const wchar_t*, 3>{L"barShapeOutline", L"barShapeFill", L"barShapeOutlineFill"}[id-Style];
			if (id >= Pattern && id < Thickness) return std::array<const wchar_t*, 4>{L"barShapeSolid", L"barShapeDashed", L"barShapeDotted",
				L"barShapeDashDot"}[id-Pattern];
			if (id >= Aux && id<Aux+3) return std::array<const wchar_t*, 3>{L"barShapeAuxCenter", L"barShapeAuxFoci", L"barShapeAuxDiagonals"}[id-Aux];
			if (id >= TriangleMode && id<TriangleMode+3) return L"barShapeTriangle";
			if (id == TrapezoidMode) return L"barShapeTrapezoid";
			if (id == Finish) return L"fluentCheckmark12Filled";
			if (id == FlipHorizontal) return L"barShapeFlipHorizontal";
			if (id == FlipVertical) return L"barShapeFlipVertical";
			if (id == Rotate45) return L"barShapeRotate45";
			if (id == Rotate90) return L"barShapeRotate90";
			if (id == Rotate) return L"barShapeRotate";
			if (id == Tone) return L"colorSun";
			if (id == PaletteClose) return L"barCloseSmall";
			if ((id >= Swatch && id<Tone) || id == Custom) return L"colorSelect";
			return {};
		}
	}

	namespace
	{
		// 只保留 Host 队列拥塞的终结意图，绘制线程在同一会话内重试。
		class ShapeIntentSender
		{
			public : using Publisher = std::function<Bridge::CommandResult(const ShapeUiAction&)>;
			using Snapshot = std::function<std::shared_ptr<const ShapeUiSnapshot>()>;
			ShapeIntentSender(Publisher publish, Snapshot snapshot) : publish_(std::move(publish)), snapshot_(std::move(snapshot))
			{
			}
			bool Send(const ShapeUiAction& action)
			{
				std::scoped_lock lock(mutex_);
				const auto current = snapshot_();
				std::erase_if(pending_, [&](const ShapeUiAction& old)
				{
					return !Current(current, old);
				});
				const bool terminal = Terminal(action.kind);
				pendingRetry_.store(!pending_.empty(),std::memory_order_release);
				if (!pending_.empty())
				{
					if (!terminal) return false;
					for (auto& old : pending_) if (old.identity.session == action.identity.session
						&& old.identity.documentGeneration == action.identity.documentGeneration
						&& old.identity.displayGeneration == action.identity.displayGeneration && old.identity.workspace == action.identity.workspace
						&& old.identity.pageId == action.identity.pageId && old.identity.pageIndex == action.identity.pageIndex
						&& old.identity.objectId == action.identity.objectId && old.kind == action.kind)
					{
						old = action;
						return true;
					}
					// 同一当前会话最多五类终结，各类只保留最后一次意图。
					if (pending_.size() >= 5) return false;
					pending_.push_back(action);
					return true;
				}
				const auto result = publish_(action);
				if (result == Bridge::CommandResult::Accepted) return true;
				if (terminal && result == Bridge::CommandResult::QueueFull)
				{
					pending_.push_back(action);
					pendingRetry_.store(true,std::memory_order_release);
					return true;
				}
				return false;
			}
			std::chrono::steady_clock::time_point Tick(std::chrono::steady_clock::time_point now)
			{
				if (!pendingRetry_.load(std::memory_order_acquire)) return std::chrono::steady_clock::time_point::max();
				std::scoped_lock lock(mutex_);
				while (!pending_.empty())
				{
					const auto& action = pending_.front();
					const auto current = snapshot_();
					if (!Current(current, action))
					{
						pending_.pop_front();
						continue;
					}
					if (publish_(action) == Bridge::CommandResult::QueueFull) return now+std::chrono::milliseconds(16);
					pending_.pop_front();
				}
				pendingRetry_.store(false,std::memory_order_release);
				return std::chrono::steady_clock::time_point::max();
			}
			void Clear()
			{
				std::scoped_lock lock(mutex_);
				pending_.clear();
				pendingRetry_.store(false,std::memory_order_release);
			}
			private : static bool Terminal(ShapeUiActionKind kind)
			{
				return kind == ShapeUiActionKind::CommitEdit || kind == ShapeUiActionKind::CancelEdit || kind == ShapeUiActionKind::CloseEditor
					|| kind == ShapeUiActionKind::ConstructionCommitPointEdit || kind == ShapeUiActionKind::ConstructionCancelPointEdit
					|| kind == ShapeUiActionKind::ConstructionComplete || kind == ShapeUiActionKind::ConstructionCancel
					// 下一步按 PRD R2 沿用终结意图的有界重试，队列满时不能丢失用户的前进操作。
					|| kind == ShapeUiActionKind::ConstructionForward;
			}
			static bool Current(const std::shared_ptr<const ShapeUiSnapshot>& s, const ShapeUiAction& action)
			{
				if (!s) return false;
				const auto& a = action.identity;
				const auto& b = s->identity;
				if (a.session != b.session || a.documentGeneration != b.documentGeneration || a.displayGeneration != b.displayGeneration
					|| a.workspace != b.workspace || a.pageId != b.pageId || a.pageIndex != b.pageIndex) return false;
				// 构造快照没有 object；前进与完成/取消都按同一会话及对象身份重试。
				if (action.kind == ShapeUiActionKind::ConstructionBeginPointEdit || action.kind == ShapeUiActionKind::ConstructionPreviewPointEdit || action.kind == ShapeUiActionKind::ConstructionCommitPointEdit || action.kind == ShapeUiActionKind::ConstructionCancelPointEdit || action.kind == ShapeUiActionKind::ConstructionComplete || action.kind == ShapeUiActionKind::ConstructionCancel
					|| action.kind == ShapeUiActionKind::ConstructionForward) return s->construction.active && a.objectId == b.objectId;
				return s->object && a.objectId == b.objectId;
			}
			std::mutex mutex_;
			std::deque<ShapeUiAction> pending_;
			std::atomic_bool pendingRetry_ = false;
			Publisher publish_;
			Snapshot snapshot_;
		};
		ShapeIntentSender& IntentSender()
		{
			static ShapeIntentSender sender{[](const auto& a)
			{
				return PublishShapeUiAction(a);
			}, []
			{
				return ProductShapeUiSnapshot();
			}};
			return sender;
		}
	}

	bool SubmitShapeUiIntent(const ShapeUiAction& action) noexcept
	{
		try
		{
			const bool accepted = IntentSender().Send(action);
			RequestShapeEditorRefresh();
			return accepted;
		}
		catch (...)
		{
			return false;
		}
	}

	std::chrono::steady_clock::time_point RetryShapeUiIntents(std::chrono::steady_clock::time_point now) noexcept
	{
		try
		{
			return IntentSender().Tick(now);
		}
		catch (...)
		{
			return now+std::chrono::milliseconds(16);
		}
	}

	void ClearShapeUiIntents() noexcept
	{
		IntentSender().Clear();
	}

	// 沿用绘制的建模参数与预测模式；输入为真实接触时间，压力固定且不会进入图形样式。
	struct ShapeDragPredictor
	{
		ShapeContactGesture::Key key;
		ink::stroke_model::StrokeModeler model;
		ink::stroke_model::StrokeModelParams params;
		std::vector<ink::stroke_model::Result> output, prediction;
		double start = 0, last = 0;
		Vec2 previous{};
		bool ready = false;
		void Begin(ShapeContactGesture::Key identity, Vec2 point, double seconds, const ShapeUiSnapshot& snapshot)
		{
			key=identity; start=last=seconds; previous=point;
			const auto config=CreateStrokeModelConfiguration(static_cast<int>(snapshot.displayScale*96),static_cast<StrokeTimingProfileId>(snapshot.timingProfile));
			params=config.modelParams;
			ApplyPredictionMode(params,config.kalmanPredictorParams,static_cast<InkPredictionMode>(snapshot.predictionMode));
			ready=snapshot.predictionMode!=0 && model.Reset(params).ok();
			if (ready) ready=model.Update({.event_type=ink::stroke_model::Input::EventType::kDown,
				.position={point.x,point.y},.time=ink::stroke_model::Time(0),.pressure=1},output).ok();
		}
		std::optional<Vec2> Move(Vec2 point, double seconds)
		{
			if (!ready) return {};
			// 重复/倒退时钟不补造采样；长时间无输入后清空旧速度，避免停笔后突然外推。
			if (!std::isfinite(seconds) || seconds<=last) return {};
			if (seconds-last>.1)
			{
				start=last=seconds; previous=point; output.clear(); prediction.clear();
				ready=model.Reset(params).ok() && model.Update({.event_type=ink::stroke_model::Input::EventType::kDown,
					.position={point.x,point.y},.time=ink::stroke_model::Time(0),.pressure=1},output).ok();
				return {};
			}
			const Vec2 delta{point.x-previous.x,point.y-previous.y}; previous=point; last=seconds;
			output.clear(); prediction.clear();
			if (!model.Update({.event_type=ink::stroke_model::Input::EventType::kMove,.position={point.x,point.y},
				.time=ink::stroke_model::Time(seconds-start),.pressure=1},output).ok() || !model.Predict(prediction).ok()) { ready=false; return {}; }
			if (prediction.empty()) return {};
			const auto end=prediction.back().position;
			// 模型的平滑追赶可能落后于原始指针；编辑始终至少显示真实位置，不新增拖动迟滞。
			if (!std::isfinite(end.x) || !std::isfinite(end.y) || (end.x-point.x)*delta.x+(end.y-point.y)*delta.y<=0) return {};
			return Vec2{end.x,end.y};
		}
	};

	struct ShapeEditorSurface::Impl
	{
		UIRendering renderer{MakeBarLocalizedTypographyServices()};
		// 宿主持有的帧目标（不拥有）；renderer 经 BindFrameTarget 绑定上去，宿主驱动帧生命周期。
		FrameTarget* boundTarget = nullptr;
		FrameTarget layerTarget{FrameTargetKind::ExternalContext};
		bool presentedEnabled = false;
		BarButtonListClass attributes;
		std::array<std::shared_ptr<BarButtonClass>, Count> buttons;
		std::array<std::shared_ptr<BarButtonClass>, GroupStarts.size()> dividers;
		UiShapeClass toolbar, sidesPanel, palettePanel;
		ColorPicker colorPicker{false, UiCurveEnum::EaseOutSine};
		std::array<Panel,4> panels{Panel{"ShapeToolbar"},Panel{"ShapeSides"},Panel{"ShapePalette"},Panel{"ShapePicker"}};
		PanelStack panelStack{{0,&panels[0],0,0},{1,&panels[1],1,1},{2,&panels[2],2,2},{3,&panels[3],3,3}};
		std::array<UiShapeClass, 12> swatchSurfaces;
		UiPNGClass colorWheel;
		std::array<UiValueClass, Count> x, y;
		std::array<UiValueClass, GroupStarts.size()> dividerX, dividerY;
		UiValueClass toolbarWidthValue{0}, toolbarHeightValue{0}, toolbarX{0}, toolbarY{0};
		UiTimelineClass memberBatch;
		std::array<bool, Count> memberWanted{};
		std::array<bool, GroupStarts.size()> dividerWanted{};
		BarAttributePanelMotion toolbarMotion, paletteMotion, sidesMotion;
		bool twoRows = false;
		bool toolbarBelow = true;
		int toolbarPlacement = 0;
		UiValueClass dockResidualX{0}, dockResidualY{0};
		double dockTargetX = 0, dockTargetY = 0;
		double toolbarFit = 1;
		std::array<double, 3> auxiliaryWidths{};
		std::array<double, 4> constraintWidths{};
		std::array<std::wstring, 3> auxiliaryLabels{};
		std::array<std::wstring, 4> constraintLabels{};
		std::wstring auxiliaryFontFamily, auxiliaryLocale;
		std::uint64_t auxiliaryFontGeneration = 0;
		UiPctClass editOpacity{0};
		FrameAnimationClock clock;
		std::shared_ptr<const ShapeUiSnapshot> snapshot;
		GeometryResult geometry;
		RECT work{}, bar{}, bounds{};
		double scale = 1;
		bool active = false, initialized = false, requestedVisible = false;
		std::atomic_bool colorOpen = false, sidesOpen = false, pickerOpen = false;
		std::uint64_t deviceGeneration = 0;
		std::array<float, 3> widths{2, 4, 6};
		struct Frame
		{
			std::shared_ptr<const ShapeUiSnapshot> snapshot;
			GeometryResult geometry;
			std::vector<EditHandle> visualHandles;
			RECT bounds{}, work{}, mainBar{};
			double scale = 1, opacity = 0;
			std::uint64_t presentationGeneration = 0;
			D2D1_RECT_F toolbar{}, parameters{}, colors{}, picker{}, palette{};
			std::array<EraserSurfacePose, 4> poses{};
			// 各层展开态（几何进度 1，含工作区 fit）倍率，只作字号取整目标；开合全程不变，文字与表面等比。
			std::array<double, 4> fontTargetScales{1, 1, 1, 1};
			std::array<double, 4> panelOpacity{};
			std::array<PanelFrame,4> panelFrames{};
			bool paletteLayer = false, sidesLayer = false, pickerLayer = false, pickerBelow = true, pickerInteractive = false;
			ColorPickerSnapshot pickerFrame;
			COLORREF pickerColor = 0;
			double markerX = 0, markerY = 0;
			bool markerVisible = false;
			std::array<ButtonHitSnapshot, Count> buttons{};
			bool visible = false, input = false, darkTone = false;
			std::array<float, 3> widths{};
		};
		Frame candidate, presented;
		mutable std::mutex inputMutex;
		// 期限与锚点随编辑场景保存；锚点存屏幕像素，DPI 变化时才重新换算。
		std::chrono::steady_clock::time_point toolbarHoldUntil{};
		std::function<std::chrono::steady_clock::time_point()> toolbarNow = [] { return std::chrono::steady_clock::now(); };
		double toolbarHoldX = 0, toolbarHoldY = 0;
		bool toolbarHoldFrozen = false, toolbarHoldResume = false, toolbarOperationActive = false;
		// 当前已配置的编辑场景；旧呈现帧上的迟到操作不得把旧锚点冻结到新图形上。
		ShapeUiIdentity toolbarScene{};
		static bool SameToolbarScene(const ShapeUiIdentity& a, const ShapeUiIdentity& b)
		{
			return a.session == b.session && a.objectId == b.objectId && a.documentGeneration == b.documentGeneration
				&& a.displayGeneration == b.displayGeneration && a.workspace == b.workspace && a.pageId == b.pageId && a.pageIndex == b.pageIndex;
		}
		ButtonPointerState pointer;
		ShapeUiIdentity buttonIdentity; // 按钮按下时冻结场景，后续纯视觉呈现不能取消本次点击。
		unsigned hover = 0, pressed = 0, appliedPressed = 0;
		Inkeys::UI::UI3::HoverTargetReconciler<unsigned> hoverVisual{0u}; // 仅渲染侧：已施加的悬停按钮
		bool constructionGesture = false;
		bool gesture = false, paletteGesture = false, dismissGesture = false;
		Inkeys::UI::Bar::Haptics::ButtonMotionGate paletteTap; // 与主栏选色板同规则：未超出拖动门限的完整抬起才算轻点。
		ShapeStyle pickerBaseStyle;
		ShapeUiIdentity pickerIdentity;
		ShapeUiIdentity gestureIdentity;
		Vec2 down, pointerOffset{};
		unsigned handleDockSide = 0;
		std::optional<float> dockDeterminant;
		float dockTangentSign = 1;
		Vec2 handleDock{}, handleTangent{1,0}, handleEdge{}, dockFitOffset{};
		std::uint32_t handle = 0;
		std::function<void(const ShapeUiAction&)> actionSink;
		struct HandleVisual
		{
			std::uint32_t id = 0;
			EditHandleKind kind = EditHandleKind::Vertex;
			Vec2 position;
			UiValueClass offsetX{0}, offsetY{0};
			UiSVGClass glyph; std::wstring glyphResource;
			UiValueClass centerDiameter{12}, accent{1}, iconScale{1}, scale{.75}, bracketThickness{4};
			UiPctClass opacity{0};
			bool wanted = false;
		};
		std::vector<std::unique_ptr<HandleVisual>> handles;
		std::atomic_uint32_t hoveredHandle = UINT32_MAX, pressedHandle = UINT32_MAX;
		// 拖动由场景自己的 EditSession 先行计算候选，权威快照用于校正与收尾。
		ShapeContactGesture contacts;
		std::vector<std::unique_ptr<ShapeDragPredictor>> predictors;
		std::optional<ShapeContactGesture::Key> contactOwner;
		bool contactTouch=false, contactPen=false;
		std::optional<Vec2> inputPrediction;
		std::optional<ShapeUiAction> predictionAction;
		std::chrono::steady_clock::time_point predictionDeadline{};
		EditSession localEdit;
		bool localEditActive = false;
		std::uint64_t localRevision = 0;
		std::shared_ptr<const ShapeUiSnapshot> localSnapshot;
		std::shared_ptr<const GeometryResult> localGeometry;
		bool localPending = false;
		std::uint64_t localUpGeneration = 0;
		std::chrono::steady_clock::time_point localUpTime{};
		// 渲染线程私有：本帧输入来源。
		std::shared_ptr<const ShapeUiSnapshot> sourceSnapshot, sourceLocal;
		bool tracking = false, holdingLocal = false;
		LightingDomain lightingDomain = LightingDomain::Desktop;
		// 订阅者光照（UI3 唯一实现 AdvanceSubscribedSurfaceLighting 的状态）。
		SubscribedSurfaceLighting subscribedLighting;
		double appliedSurfaceOpacity = -1, appliedContentOpacity = -1, appliedLightWeight = -1;
		Microsoft::WRL::ComPtr<ID2D1Factory> geometryFactory;
		Microsoft::WRL::ComPtr<ID2D1StrokeStyle> connectorStyle;
		Microsoft::WRL::ComPtr<ID2D1PathGeometry> bracketGeometry;
		FLOAT bracketRadius = 0;
		double bracketScale = 0;
		std::uint64_t bracketGeometryCreations = 0; // 离屏回归计数，不参与渲染决策。
		// 编辑器可见成员登记表（绘制线程私有）：包络统一为屏幕像素；手柄按 id 懒登记、按存活集合退休。
		VisualDirtyRegistry visualRegistry;
		bool visualsRegistered = false;
		VisualGroupId visualChrome;
		std::vector<std::pair<std::uint32_t, VisualId>> handleVisualEntries;
		// ---- 表面帧管线（E，ui3-layers.md §7.1）：出帧需求、损伤、受理与整块重试只走 UI3 管线（绘制线程私有）。
		// 声明顺序即构造顺序：能力、跟踪器、决策先于管线（管线引用它们，Impl 在堆上地址稳定）。
		// Draw3 图层块：自画调试框，无保活像素。跟踪器坐标为屏幕像素（与登记表同一坐标）。
		SurfacePresenterCaps presenterCaps{false, true};
		DirtyRegionTracker tracker;
		SurfacePresentDecision decision;
		SurfaceFramePipeline pipeline{tracker, decision, presenterCaps};
		static constexpr DirtyVisualKey MembersDirtyKey = 1; // 登记表有损伤时的分类键（只作标记，不观察）
		VisualAttempt preparedAttempt; // 最近一次准备的登记表候选：开帧时并入，受理时只确认它
		bool preparedAttemptValid = false;
		bool advanceFact = false;   // 推进阶段之外的变化（快照/工作区/主栏、主题、粗细），下一次分类报推进
		bool lightingFact = false;  // 本帧订阅光照有局部损伤
		bool planRastered = false;  // 打开的计划已实际光栅（DrawLayerTile 被调用）
		bool deviceChanged = false; // 设备代次变化：下一次开计划之前交给管线
		std::uint64_t plannedRevision = 0; // 打开且有像素的计划，等待光栅结束确认
		Impl()
		{
			renderer.ConfigureLocalizedTypography();
			InitShape(toolbar, BarMainBarCornerRadiusDip, BarMainBarFillOpacity);
			for (auto* p : {&sidesPanel, &palettePanel}) InitShape(*p, 8, BarDrawAttributeSurfaceOpacity);
			panels[0].BindFrame(toolbar);panels[1].BindFrame(sidesPanel);panels[2].BindFrame(palettePanel);
			panels[3].BindFrame(*colorPicker.Shape(ColorPickerPart::Panel));
			colorWheel.Initialization(0, 0);
			colorWheel.InitializationFromResource(L"PNG", L"colorCustom");
			colorWheel.SetWH(30, 30);
			colorWheel.w.SetDirect(30); colorWheel.h.SetDirect(30);
			colorWheel.enable.Initialization(true); colorWheel.pct.SetDirect(1);
			colorPicker.SetCloseRequest([this] { pickerOpen = false; });
			colorPicker.SetLabels({IW(I18nKey.UI.Bar.ColorPicker.RedChannelLabel), IW(I18nKey.UI.Bar.ColorPicker.GreenChannelLabel), IW(I18nKey.UI.Bar.ColorPicker.BlueChannelLabel), IW(I18nKey.UI.Bar.ColorPicker.OpacityLabel)}, IW(I18nKey.UI.Bar.ColorPicker.HoldColorLabel));
			for (auto& swatch : swatchSurfaces)
			{
				InitShape(swatch, 4, 1);
				swatch.framePct->SetDirect(.18);
				swatch.frameLightPct.reset(); // 与主栏一致，点光透明度直接取色块自身pct。
				swatch.framePrimaryLightEnabled = false;
				swatch.frameLightColor = UiFrameLightColorEnum::Frame;
				swatch.frameCursorLightIntensityScale = .50; // 与主栏色块的鼠标点光强度一致。
				swatch.frameLightOpacitySource = UiFrameLightOpacitySourceEnum::ObjectPct;
			}
			for (unsigned id = 1; id<Count; ++id)
			{
				if (id == Tone || id == PickerClose) continue;
				auto& p = buttons[id];
				p = std::make_shared<BarButtonClass>();
				p->hide = false;
				p->size = ButtonSizeEnum::oneOne;
				InitShape(p->button, ButtonCornerRadiusDip, 0);
				p->button.framePct->SetDirect(0);
				p->button.frameLightPct->SetDirect(0);
				p->button.frameLightColor = UiFrameLightColorEnum::Frame;
				p->button.framePrimaryLightEnabled = false;
				p->button.frameCursorLightIntensityScale = ButtonCursorLightIntensity;
				p->icon.Initialization(0, 0, GetThemeColor(ThemeColorEnum::TextPrimary), GetThemeColor(ThemeColorEnum::TextPrimary));
				p->name.Initialization(0, 0, ButtonOneSideDip, ButtonOneSideDip, L"", 12, GetThemeColor(ThemeColorEnum::TextPrimary));
				const auto resource = Resource(id);
				p->icon.enable.Initialization(!resource.empty());
				if (!resource.empty()) p->icon.InitializationFromResource(L"UI", resource);
				// 公共oneOne布局必须在载荷就绪后解析SVG比例；它默认没有文字槽。
				std::optional<double> iconHeight;
				if ((id >= Swatch && id < Tone) || id == Custom) iconHeight = 15;
				if (id == PaletteClose) iconHeight = 18;
				ConfigureButtonVisualTargets(renderer, *p, ButtonVisualLayoutKind::StandardOneOne, 0, 1, true, iconHeight);
				p->name.enable.Initialization(true);
				if ((id >= Sides && id<Swatch) || id == SidesEntry)
				{
					p->name.SetStringImmediate(id == SidesEntry ? L"3" : std::to_wstring(id-Sides+3));
					p->name.x.SetDirect(0);
					p->name.y.SetDirect(0);
					p->name.w.SetDirect(ButtonOneSideDip);
					p->name.h.SetDirect(ButtonOneSideDip);
					p->name.size.SetDirect(13);
				}
				if (id == Custom)
				{
					p->button.rw->SetDirect(15); p->button.rh->SetDirect(15);
					p->icon.x.SetDirect(7.5); p->icon.y.SetDirect(7.5);
				}
				if (id == Rotate)
				{
					p->button.rw->SetDirect(ButtonOneSideDip/2);
					p->button.rh->SetDirect(ButtonOneSideDip/2);
				}
			}
			std::vector<std::shared_ptr<BarButtonClass>> list;
			for (unsigned id : ToolbarItems) if (id)
			{
				const auto group = std::find(GroupStarts.begin(), GroupStarts.end(), id);
				if (group != GroupStarts.end())
				{
					auto& d = dividers[static_cast<size_t>(group-GroupStarts.begin())];
					d = std::make_shared<BarButtonClass>();
					d->preset = BarButtonPresetEnum::Divider; d->size = ButtonSizeEnum::oneTwo; d->hide = false;
					InitShape(d->button, BarUiDividerRadius, .30);
					d->button.framePct->SetDirect(0); d->button.frameLightPct->SetDirect(1);
					d->button.frameLightColor = UiFrameLightColorEnum::Frame;
					d->button.framePrimaryLightEnabled = false;
					d->button.frameCursorLightIntensityScale = BarUiDividerCursorLightIntensity;
					d->icon.enable.Initialization(false); d->name.enable.Initialization(false);
					list.push_back(d);
				}
				list.push_back(buttons[id]);
			}
			attributes.Replace(std::move(list));
		}

		void HoldToolbar(const Frame& frame, bool inProgress = false)
		{
			std::scoped_lock lock(inputMutex);
			if (!frame.snapshot || !SameToolbarScene(frame.snapshot->identity, toolbarScene)) return;
			if (!toolbarHoldFrozen)
			{
				// 必须从成功呈现的坐标冻结，不能锁存尚未上屏的候选位置。
				toolbarHoldX = frame.bounds.left+frame.toolbar.left*frame.scale;
				toolbarHoldY = frame.bounds.top+frame.toolbar.top*frame.scale;
				toolbarHoldFrozen = true; toolbarHoldResume = false;
			}
			toolbarOperationActive = inProgress;
			toolbarHoldUntil = toolbarNow()+ToolbarIdleHold;
		}
		// 调用方持有 inputMutex：按钮/取色手势结束后才开始 3s 空闲倒计时。
		void ReleaseToolbarOperationLocked()
		{
			if (toolbarOperationActive) { toolbarOperationActive = false; toolbarHoldUntil = toolbarNow()+ToolbarIdleHold; }
		}
		// 编辑手势只在同一会话、文档与显示代次内有效。
		bool GestureSceneMatches(const Frame& frame) const
		{
			return frame.snapshot && frame.snapshot->identity.session == gestureIdentity.session
				&& frame.snapshot->identity.documentGeneration == gestureIdentity.documentGeneration
				&& frame.snapshot->identity.displayGeneration == gestureIdentity.displayGeneration;
		}
		void EndEditGesture() { gesture = false; pressedHandle = UINT32_MAX; }
		void ClearToolbarHold(bool animate)
		{
			std::scoped_lock lock(inputMutex);
			toolbarHoldResume = animate && (toolbarHoldFrozen || toolbarHoldResume);
			toolbarHoldFrozen = toolbarOperationActive = false;
			toolbarHoldUntil = {};
		}
		std::chrono::steady_clock::time_point TickToolbarIdle(std::chrono::steady_clock::time_point now)
		{
			std::scoped_lock lock(inputMutex);
			if (!toolbarHoldFrozen || toolbarOperationActive) return std::chrono::steady_clock::time_point::max();
			if (now < toolbarHoldUntil) return toolbarHoldUntil;
			toolbarHoldFrozen = false; toolbarHoldResume = true;
			return now; // 只返回一次到期信号，随后由既有残差动画续帧。
		}
		bool Emit(ShapeUiAction action)
		{
			std::function<void(const ShapeUiAction&)> sink;
			{
				std::scoped_lock lock(inputMutex);
				sink = actionSink;
			}
			if (sink)
			{
				sink(action);
				return true;
			}
			return SubmitShapeUiIntent(action);
		}

		static Vec2 CanvasPoint(const Frame& frame, POINT p)
		{
			return {static_cast<float>(p.x-frame.snapshot->canvasOriginX), static_cast<float>(p.y-frame.snapshot->canvasOriginY)};
		}

		std::uint64_t localBaseRevision = 0;
		// 与绘制线程同一EditSession算法：本地候选只驱动控制点/外框显示，不进入文档。
		void TrackLocal(const Frame& frame, Vec2 point, bool up, std::uint64_t upGeneration,
			std::optional<Vec2> predicted = {}, const ShapeGestureTransform* transform = nullptr, const ShapeGestureTransform* predictedTransform = nullptr)
		{
			if (!localEditActive || !frame.snapshot) return;
			std::shared_ptr<ShapeUiSnapshot> local;
			std::shared_ptr<GeometryResult> world;
			const auto revision=localBaseRevision+(++localRevision);
			const bool valid=transform ? localEdit.PreviewTransform(transform->pivot,transform->translation,transform->scale,transform->rotation,revision) : localEdit.Preview(point,revision);
			auto visual=localEdit; // 预测不能累计真实旋转角或成为下一次真实输入的基准。
			if (!up && valid)
			{
				if (predictedTransform) visual.PreviewTransform(predictedTransform->pivot,predictedTransform->translation,predictedTransform->scale,predictedTransform->rotation,revision);
				else if (predicted) visual.Preview(*predicted,revision);
			}
			if (valid) if (const auto& next = visual.Candidate())
			{
				local = std::make_shared<ShapeUiSnapshot>(*frame.snapshot);
				local->object = *next;
				local->editGestureActive = true;
				local->handles = BuildEditHandles(*next, {local->displayScale, .25f}, &local->frameRect);
				world = std::make_shared<GeometryResult>();
				if (BuildGeometry(*next, *world, {local->displayScale, .25f})) local->bounds = world->bounds;
				else world.reset();
			}
			std::scoped_lock lock(inputMutex);
			if (local)
			{
				localSnapshot = std::move(local);
				localGeometry = std::move(world);
			}
			// 抬手后保持最后候选直到绘制线程发布手势结束快照，避免松手瞬间回弹再追赶。
			if (up)
			{
				localEditActive = false;
				if (localSnapshot)
				{
					localPending = true;
					localUpTime = std::chrono::steady_clock::now();
					localUpGeneration = upGeneration;
				}
			}
		}

		ShapeEditorHit Hit(const Frame& frame, POINT p) const
		{
			const double x = (p.x-frame.bounds.left)/frame.scale, y = (p.y-frame.bounds.top)/frame.scale;
			const auto front = panelStack.FrontPanel(x,y,[&](const PanelStackEntry& entry)->const PanelFrame&{return frame.panelFrames[entry.id];});
			return HitFrame(frame,p,front);
		}

		static ShapeEditorHit HitFrame(const Frame& frame, POINT p, std::optional<PanelId> front)
		{
			ShapeEditorHit hit;
			if (!frame.visible || !frame.snapshot || !frame.snapshot->object || frame.snapshot->drawingPreview) return hit;
			hit.identity = frame.snapshot->identity;
			const double lx = (p.x-frame.bounds.left)/frame.scale, ly = (p.y-frame.bounds.top)/frame.scale;
			if ((frame.pickerLayer || frame.paletteLayer || frame.sidesLayer) && !PtInRect(&frame.work,p) && !PtInRect(&frame.bounds,p)) return hit;
			// 弹层同时充当输入屏障；外部按下只关闭最上层，不继续命中浮条或对象。
			const auto layerHit = [&](PanelId panel, unsigned first, unsigned last)
			{
				hit.occupied = true;
				if (!front || *front!=panel) { hit.button = OutsideLayerHit; return; }
				for (unsigned id = first; id<last; ++id) if (HitTestButton(frame.buttons[id], lx, ly)) { hit.button = id; return; }
			};
			if (frame.snapshot->construction.active) {
				if (frame.snapshot->construction.preset!=PresetKind::Polyline && frame.snapshot->construction.preset!=PresetKind::Polygon) return hit;
				const Vec2 point=CanvasPoint(frame,p); float nearest=22*22*frame.scale*frame.scale;
				for(const auto& h:frame.visualHandles) { const float dx=point.x-h.position.x,dy=point.y-h.position.y,d=dx*dx+dy*dy; if(h.kind==EditHandleKind::Vertex && d<=nearest) {nearest=d;hit.occupied=true;hit.handle=h.id;} }
				return hit;
			}
			if (frame.pickerLayer)
			{
				layerHit(3, Tone, Tone+1);
				const auto part = ColorPicker::Hit(frame.pickerFrame, lx, ly);
				if (part == ColorPickerPart::Close) hit.button = PickerClose;
				else if (part == ColorPickerPart::Tone) hit.button = Tone;
				else if (part == ColorPickerPart::Palette && frame.input && frame.buttons[Tone].enabled && frame.pickerInteractive) hit.button = PaletteHit;
				return hit;
			}
			if (frame.paletteLayer)
			{
				layerHit(2, Swatch, Tone);
				if (front==2 && HitTestButton(frame.buttons[Custom], lx, ly)) hit.button = Custom;
				if (front==2 && HitTestButton(frame.buttons[PaletteClose], lx, ly)) hit.button = PaletteClose;
				return hit;
			}
			if (frame.sidesLayer) { layerHit(1, Sides, Swatch); return hit; }
			for (unsigned id : ToolbarItems) if (id && HitTestButton(frame.buttons[id], lx, ly))
			{
				hit.occupied = true; hit.button = id; return hit;
			}
			if (front==0) { hit.occupied = true; return hit; }
			if (!frame.input || frame.snapshot->construction.active) return hit;
			const Vec2 point = CanvasPoint(frame, p);
			float nearest = std::numeric_limits<float>::max();
			int priority = 4;
			for (const auto& h : frame.visualHandles)
			{
				const float dx = point.x-h.position.x, dy = point.y-h.position.y, d = dx*dx+dy*dy;
				const int rank = (h.kind == EditHandleKind::Rotate || h.kind == EditHandleKind::Move) ? 0 : h.kind == EditHandleKind::Scale ? 2 : 1;
				// 旋转钮优先；其余控制点取最近者，仅在等距时让专属点优先。
				const bool closer = rank == 0 ? priority != 0 || d < nearest
					: priority != 0 && (d < nearest || (d == nearest && (rank < priority || (h.kind == EditHandleKind::Focus && hit.handle == EditHandleId::Center))));
				if (d <= 22*22*frame.scale*frame.scale && closer)
				{
					priority = rank;
					nearest = d;
					hit.occupied = true;
					hit.handle = h.id; hit.body = h.kind == EditHandleKind::Move;
				}
			}
			if (hit.occupied) return hit;
			const auto body = HitTest(*frame.snapshot->object, frame.geometry, point, static_cast<float>(3*frame.scale));
			const auto preset=EditorPreset(*frame.snapshot->object);
			const auto& t=frame.snapshot->object->transform;
			const float determinant=t.m11*t.m22-t.m12*t.m21;
			const Vec2 delta{point.x-t.dx,point.y-t.dy};
			const Vec2 local{(t.m22*delta.x-t.m21*delta.y)/determinant,(-t.m12*delta.x+t.m11*delta.y)/determinant};
			const auto& box=frame.snapshot->frameRect;
			const bool centerArea=preset!=PresetKind::Line && preset!=PresetKind::Arrow && box.valid
				&& local.x>=box.left && local.x<=box.right && local.y>=box.top && local.y<=box.bottom;
			if (centerArea || body.kind != HitKind::None)
			{
				hit.occupied = true;
				hit.body = true;
			}
			return hit;
		}

		void Configure(std::shared_ptr<const ShapeUiSnapshot> next, RECT nextWork, RECT nextBar)
		{
			if (!next || !next->object || (snapshot && !SameToolbarScene(next->identity, snapshot->identity))) ClearToolbarHold(false);
			{ std::scoped_lock lock(inputMutex); toolbarScene = next ? next->identity : ShapeUiIdentity{}; }
			const auto updateWidths = [&]
			{
				if (!snapshot || !snapshot->object) return;
				const auto state = GetStateModeSnapshot();
				std::array<float, 3> nextWidths{};
				for (int i = 0; i<3; ++i) nextWidths[i] = static_cast<float>(GetBarThicknessPresetMetrics(PenModeSelectEnum::IdtPenSoftPen, i,
					state).resolvedWidthDip*scale);
				if (nextWidths != widths)
				{
					widths = nextWidths;
					advanceFact = true; // 粗细档宽度由登记表采样，像素差异由登记表得出
				}
			};
			std::shared_ptr<const ShapeUiSnapshot> local;
			std::shared_ptr<const GeometryResult> localWorld;
			{
				std::scoped_lock lock(inputMutex);
				if (localSnapshot)
				{
					const auto& a = localSnapshot->identity;
					bool drop = !next || !next->object || next->identity.session != a.session
						|| next->identity.documentGeneration != a.documentGeneration || next->identity.displayGeneration != a.displayGeneration
						|| next->identity.pageId != a.pageId;
					// 抬手后等绘制线程发布手势结束的新快照再交还；Commit被拒或丢失时限时回落到权威快照。
					if (!drop && localPending) drop = (next->identity.generation != localUpGeneration && !next->editGestureActive)
						|| std::chrono::steady_clock::now()-localUpTime>std::chrono::milliseconds(500);
					if (drop)
					{
						localSnapshot.reset();
						localGeometry.reset();
						localPending = false;
					}
					else
					{
						local = localSnapshot;
						localWorld = localGeometry;
					}
				}
				holdingLocal = localSnapshot && localPending;
			}
			tracking = local != nullptr;
			if (next == sourceSnapshot && local == sourceLocal && EqualRect(&work, &nextWork) && EqualRect(&bar, &nextBar))
			{
				updateWidths();
				return;
			}
			advanceFact = true; // 外框、手柄、面板位姿的像素差异由登记表采样得出
			sourceSnapshot = next;
			sourceLocal = local;
			if (local && next && next->object && local->object)
			{
				// 身份与场景沿用最新权威快照，对象/控制点/外框取本地候选；世界几何已在处理输入时构建。
				auto merged = std::make_shared<ShapeUiSnapshot>(*next);
				merged->object = local->object;
				merged->handles = local->handles;
				merged->bounds = local->bounds;
				merged->frameRect = local->frameRect;
				merged->editGestureActive = true;
				if (localWorld) geometry = *localWorld;
				else
				{
					GeometryResult built;
					if (BuildGeometry(*merged->object, built, {merged->displayScale})) geometry = std::move(built);
				}
				next = std::move(merged);
			}
			else if (next && next->object && (!snapshot || snapshot->object != next->object || snapshot->displayScale != next->displayScale || !snapshot->object))
			{
				GeometryResult built;
				if (BuildGeometry(*next->object, built, {next->displayScale}))
				{
					geometry = std::move(built);
				}
				else next.reset();
			}
			if (!next || !next->object || (snapshot && next->identity.session != snapshot->identity.session))
			{
				std::scoped_lock lock(inputMutex);
				colorOpen = sidesOpen = pickerOpen = false;
			}
			requestedVisible = next && next->object.has_value();
			if (requestedVisible) snapshot = std::move(next);
			work = nextWork;
			bar = nextBar;
			const double nextScale = snapshot ? (std::max)(.5f, snapshot->displayScale) : 1;
			if (scale != nextScale) initialized = false;
			scale = nextScale;
			toolbarMotion.Retarget(requestedVisible && snapshot && !snapshot->construction.active && !snapshot->drawingPreview, requestedVisible ? .4 : .24);
			const bool entering = requestedVisible && (!candidate.snapshot || candidate.snapshot->identity.session != snapshot->identity.session
				|| candidate.snapshot->identity.objectId != snapshot->identity.objectId || !candidate.visible);
			if (entering)
			{
				handles.clear();
				initialized = false;
				toolbarBelow = true; handleDockSide = 0; dockDeterminant.reset(); dockTangentSign = 1;
				memberWanted.fill(false); dividerWanted.fill(false);
				memberBatch.Restart(0);
				toolbarMotion = {}; paletteMotion = {}; sidesMotion = {};
				toolbarMotion.Retarget(!snapshot->construction.active && !snapshot->drawingPreview, .4);
				colorOpen = sidesOpen = pickerOpen = false;
				colorPicker.Reset();
				editOpacity.SetDirect(0);
			}
			const auto curve = requestedVisible ? UiCurveEnum::EaseOutCubic : UiCurveEnum::EaseInCubic;
			editOpacity.SetTar(requestedVisible ? 1 : 0, requestedVisible ? .28 : .16, std::nullopt, false, {curve, curve, 0.0, false});
			updateWidths();
		}

		bool Advance(std::chrono::steady_clock::time_point now)
		{
			const double dt = clock.Tick(now), speed = (std::max)(.01, static_cast<double>(UiAnimationSpeedRate));
			const auto anim = UiAnimationAdvanceContextClass::ForFrame(dt, speed);
			active = false;
			bool changed = false;
			const double surfaceOpacity = GetThemeResidentSurfaceOpacity(BarMainBarFillOpacity);
			const double contentOpacity = GetThemeResidentContentOpacity();
			const double lightWeight = GetThemeLightWeight();
			if (surfaceOpacity != appliedSurfaceOpacity || contentOpacity != appliedContentOpacity || lightWeight != appliedLightWeight)
			{
				appliedSurfaceOpacity = surfaceOpacity;
				appliedContentOpacity = contentOpacity;
				appliedLightWeight = lightWeight;
				advanceFact = true; // 三项由登记表根组采样
			}
			const auto step = [&](auto& value)
			{
				const auto r = UiAdvanceAnimation(value, anim);
				active |= r.active;
				changed |= r.changed;
			};
			// 新会话的首帧必须呈现紧凑态，不能把会话建立前的时钟间隔计入入场。
			if (initialized) changed |= toolbarMotion.Advance(anim);
			active |= toolbarMotion.Active();
			step(editOpacity);
			if (!snapshot || !snapshot->object)
			{
				candidate.visible = false;
				candidate.input = false;
				for(auto& panel:panels){panel.SetExternalState(false,0,0);panel.SetCandidate(PanelFrame{});}
				candidate.panelFrames={};
				return changed;
			}
			const auto& object = *snapshot->object;
			const auto preset = EditorPreset(object);
			const auto capabilities = GetToolCapabilities(preset);
			const bool showStyle = capabilities.fill, showStroke = object.style.stroke || !showStyle;
			const bool openColor = requestedVisible && colorOpen.load(), openSides = requestedVisible && sidesOpen.load() && capabilities.regularSides;
			const bool openPicker = openColor && pickerOpen.load();
			unsigned hoverId, pressedId;
			{
				std::scoped_lock lock(inputMutex); hoverId = hover; pressedId = pressed;
			}
			// 预设色层关闭也保留完整 .4 秒，让 EaseInBack 曲线的回弹段能够呈现。
			paletteMotion.Retarget(openColor, .4);
			sidesMotion.Retarget(openSides, openSides ? .4 : .24);
			colorPicker.SampleHold(now);
			const COLORREF pickerSource = ShapeRgbToUiColor(object.style.stroke ? object.style.strokeRgb : object.style.fillRgb);
			colorPicker.Retarget(openPicker, pickerSource, 100.*(object.style.stroke ? object.style.strokeOpacity : object.style.fillOpacity), ButtonDefaultOperationDurationSeconds, true);
			const auto pickerStep = colorPicker.Advance({dt, speed, static_cast<bool>(UiAnimationEnabled), false, true, true}, true);
			changed |= pickerStep.changed; active |= pickerStep.active || static_cast<bool>(colorPicker.colorPickerPointerPressed);
			for (auto* motion : {&paletteMotion, &sidesMotion}) { changed |= motion->Advance(anim); active |= motion->Active(); }
			const bool auxiliaryTypographyChanged = auxiliaryFontFamily != renderer.GetFontFamily() || auxiliaryLocale != renderer.GetTextLocale()
				|| auxiliaryFontGeneration != renderer.GetDeviceGeneration();
			bool auxiliaryLayoutChanged = false;
			for (size_t bit = 0; bit<AuxiliaryBits.size(); ++bit)
			{
				const auto label = ShapeAuxiliaryLabel(AuxiliaryBits[bit],preset);
				if (auxiliaryTypographyChanged || auxiliaryLabels[bit] != label || auxiliaryWidths[bit] <= 0)
				{
					auxiliaryLabels[bit] = label;
					const double width = ceil(renderer.MeasureText(label, 12).width)+44;
					auxiliaryLayoutChanged |= auxiliaryWidths[bit] != width;
					auxiliaryWidths[bit] = width;
				}
				auto& p = *buttons[Aux+bit];
				if (p.name.TargetContent() != label) changed |= p.name.SetStringImmediate(label);
				const double textWidth = auxiliaryWidths[bit]-44;
				p.name.enable.Initialization(true); p.name.x.SetDirect(12); p.name.y.SetDirect(0);
				p.name.w.SetDirect(textWidth); p.name.h.SetDirect(ButtonOneSideDip); p.name.size.SetDirect(12); p.name.fontTargetSize = 12;
				p.icon.x.SetDirect(-(textWidth+4)/2); p.icon.y.SetDirect(0); p.icon.SetWH(20, 20);
				p.icon.w.SetDirect(p.icon.w.tar); p.icon.h.SetDirect(p.icon.h.tar);
			}
			for (size_t mode = 0; mode<constraintWidths.size(); ++mode)
			{
				const auto constraint = static_cast<PlanarConstraint>(mode == 3 ? 1 : mode);
				const auto label = mode == 3 && (preset == PresetKind::Prism || preset == PresetKind::Pyramid) ? I18n::getWOr(preset == PresetKind::Prism ? "UI/Bar/GeometryAttributes/RightPrismLabel" : "UI/Bar/GeometryAttributes/RightPyramidLabel",preset == PresetKind::Prism ? L"正棱柱" : L"正棱锥") : ShapePlanarConstraintLabel(constraint);
				if (auxiliaryTypographyChanged || constraintLabels[mode] != label || constraintWidths[mode] <= 0)
				{
					constraintLabels[mode] = label;
					const double width = ceil(renderer.MeasureText(label,12).width)+44+(mode==1?12:0);
					auxiliaryLayoutChanged |= constraintWidths[mode] != width; constraintWidths[mode] = width;
				}
				const unsigned id = mode == 3 ? TrapezoidMode : TriangleMode+static_cast<unsigned>(mode);
				auto& p = *buttons[id];
				if (p.name.TargetContent() != label) changed |= p.TransitionContent(mode == 3 ? (preset == PresetKind::Prism ? L"barShapePrism" : preset == PresetKind::Pyramid ? L"barShapePyramid" : L"barShapeTrapezoid") : L"barShapeTriangle",label);
				const double textWidth = constraintWidths[mode]-44-(mode==1?12:0);
				p.name.enable.Initialization(true); p.name.x.SetDirect(12-(mode==1?6:0)); p.name.y.SetDirect(0);
				p.name.w.SetDirect(textWidth); p.name.h.SetDirect(ButtonOneSideDip); p.name.size.SetDirect(12); p.name.fontTargetSize = 12;
				p.icon.x.SetDirect(-(textWidth+4)/2-(mode==1?6:0)); p.icon.y.SetDirect(0); p.icon.SetWH(20,20);
				p.icon.w.SetDirect(p.icon.w.tar); p.icon.h.SetDirect(p.icon.h.tar);
			}
			for (unsigned id : {FlipHorizontal,FlipVertical}) {
				buttons[id]->name.SetStringImmediate(I18n::getWOr(id == FlipHorizontal ? "UI/Bar/GeometryAttributes/FlipHorizontalLabel" : "UI/Bar/GeometryAttributes/FlipVerticalLabel",id == FlipHorizontal ? L"水平翻转" : L"竖直翻转"));
				buttons[id]->name.enable.Initialization(false); // 保留语义名称，按钮仅显示专属图标。
			}
			for (unsigned id : {Rotate45,Rotate90}) {
				buttons[id]->name.SetStringImmediate(I18n::getWOr(id == Rotate45 ? "UI/Bar/GeometryAttributes/Rotate45Label" : "UI/Bar/GeometryAttributes/Rotate90Label",id == Rotate45 ? L"顺时针旋转45°" : L"顺时针旋转90°"));
				buttons[id]->name.enable.Initialization(false);
			}
			auxiliaryFontFamily = renderer.GetFontFamily(); auxiliaryLocale = renderer.GetTextLocale();
			auxiliaryFontGeneration = renderer.GetDeviceGeneration();
			std::array<bool, Count> wanted{};
			for (unsigned id : ToolbarItems) if (id)
			{
				// 圆在任意平面角度下镜像外观不变；其余预设保留屏幕轴翻转。
			wanted[id] = id == Color || id == Finish || ((id == FlipHorizontal || id == FlipVertical) && preset != PresetKind::Circle) || (id >= Style && id<Pattern && showStyle) || (id >= Pattern && id<Sides && showStroke)
					|| ((id == Rotate45 || id == Rotate90) && preset != PresetKind::Circle && preset < PresetKind::Cuboid)
					|| (id == SidesEntry && capabilities.regularSides) || (id >= Aux && id<Aux+3 && showStroke && (SupportedAuxiliary(preset)&AuxiliaryBits[id-Aux]) != Auxiliary::None)
					|| (id >= TriangleMode && id<TriangleMode+3 && preset == PresetKind::Triangle) || (id == TrapezoidMode && (preset == PresetKind::Trapezoid || preset == PresetKind::Prism || preset == PresetKind::Pyramid));
				buttons[id]->hide = !wanted[id];
			}
			std::array<bool, GroupStarts.size()> nextDividers{};
			// 分组顺序由浮条目录决定，不能拿非连续的控件ID范围判断可见性。
			const auto visible = [&](unsigned id) { return wanted[id]; };
			for (size_t group = 0; group<GroupStarts.size(); ++group)
			{
				const auto begin = std::find(ToolbarItems.begin(),ToolbarItems.end(),GroupStarts[group]);
				const auto end = group+1<GroupStarts.size() ? std::find(begin,ToolbarItems.end(),GroupStarts[group+1]) : ToolbarItems.end();
				nextDividers[group] = std::any_of(ToolbarItems.begin(),begin,visible) && std::any_of(begin,end,visible);
				dividers[group]->hide = !nextDividers[group];
			}
			auto layout = ResolveBarButtonListLayout(attributes.Snapshot(), BarButtonListLayoutKind::SingleRow);
			double widthShift = 0;
			for (auto& placement : layout.placements)
			{
				double width = placement.width;
				for (size_t bit = 0; bit<AuxiliaryBits.size(); ++bit) if (placement.button == buttons[Aux+bit]) width = auxiliaryWidths[bit];
				for (size_t mode = 0; mode<constraintWidths.size(); ++mode)
					if (placement.button == buttons[mode == 3 ? TrapezoidMode : TriangleMode+static_cast<unsigned>(mode)]) width = constraintWidths[mode];
				const double delta = width-placement.width;
				placement.x += widthShift+delta/2; placement.width = width;
				if (placement.button->IsVisible()) widthShift += delta;
			}
			layout.width += widthShift;
			const double available = (std::max)(1., (work.right-work.left)/scale-10);
			const bool nextTwoRows = true;
			// 两行按目录语义分组，不按非连续的按钮 ID 大小判断所在行。
			const std::array<unsigned, 10> firstRow{Color, Style, Style+1, Pattern, Pattern+1, Pattern+2, Pattern+3, Thickness, Thickness+1, Thickness+2};
			const auto rowOf = [&](unsigned id) { return std::find(firstRow.begin(),firstRow.end(),id) != firstRow.end() ? 0u : 1u; };
			std::array<double, Count> targetX{}, targetY{};
			std::array<double, GroupStarts.size()> targetDividerX{}, targetDividerY{};
			std::array<double,2> rowWidth{5,5};
			std::array<bool,2> rowHasButton{};
			for (const auto& p : layout.placements)
			{
				unsigned id = 0; size_t divider = dividers.size();
				for (unsigned k : ToolbarItems) if (buttons[k] == p.button) { id = k; break; }
				for (size_t k = 0; k<dividers.size(); ++k) if (dividers[k] == p.button) { divider = k; break; }
				if (!id && divider == dividers.size()) continue;
				const unsigned row = rowOf(id ? id : GroupStarts[divider]);
				const bool visible = id ? wanted[id] : nextDividers[divider] && rowHasButton[row];
				if (!id) { nextDividers[divider] = visible; dividers[divider]->hide = !visible; }
				const double px = rowWidth[row]+p.width/2, py = 5+ButtonOneSideDip/2+row*(ButtonOneSideDip+5);
				if (id) { targetX[id] = px; targetY[id] = py; if (visible) rowHasButton[row] = true; }
				else { targetDividerX[divider] = px; targetDividerY[divider] = py; }
				if (visible) rowWidth[row] += p.width+5;
			}
			const double firstWidth = rowWidth[0], secondWidth = rowWidth[1];
			// 完成按钮始终靠右下角；其分隔线随按钮一起对齐。
			const double finishShift = (std::max)(firstWidth,secondWidth)-secondWidth;
			targetX[Finish] += finishShift; targetDividerX.back() += finishShift;
			// 隐藏成员收向本帧前一可见成员；不存在前项时才使用后一项。
			for (size_t i = 0; i<ToolbarItems.size(); ++i) if (const unsigned id = ToolbarItems[i]; id && !wanted[id])
			{
				unsigned anchor = 0;
				for (size_t j = i; j>0; --j) if (ToolbarItems[j-1] && wanted[ToolbarItems[j-1]]) { anchor = ToolbarItems[j-1]; break; }
				if (!anchor) for (size_t j = i+1; j<ToolbarItems.size(); ++j) if (ToolbarItems[j] && wanted[ToolbarItems[j]]) { anchor = ToolbarItems[j]; break; }
				targetX[id] = targetX[anchor]; targetY[id] = targetY[anchor];
			}
			for (size_t di = 0; di<dividers.size(); ++di) if (!nextDividers[di])
			{
				unsigned anchor = Color;
				for (unsigned id : ToolbarItems) { if (id == GroupStarts[di]) break; if (wanted[id]) anchor = id; }
				targetDividerX[di] = targetX[anchor]; targetDividerY[di] = targetY[anchor];
			}
			const double targetWidth = nextTwoRows ? (std::max)(firstWidth, secondWidth) : layout.width;
			const double targetHeight = ButtonOneSideDip+10+(nextTwoRows ? ButtonOneSideDip+5 : 0);
			bool layoutChanged = !initialized || auxiliaryLayoutChanged || wanted != memberWanted || nextDividers != dividerWanted || nextTwoRows != twoRows;
			double batchDuration = .4, phase = 0;
			bool restart = false;
			if (layoutChanged && initialized)
			{
				if (memberBatch.CanJoin()) { batchDuration = memberBatch.GetRemainingDuration(); phase = memberBatch.GetProgress(); }
				else { memberBatch.Restart(.4); restart = true; }
			}
			const UiCurveSpecClass batchCurve{UiCurveEnum::EaseOutCubic, UiCurveEnum::EaseOutCubic, phase, phase>0};
			const auto layoutValue = [&](auto& value, double target)
			{
				if (!initialized) value.SetDirect(target);
				else if (layoutChanged) value.SetTar(target, batchDuration, std::nullopt, restart, batchCurve);
				step(value);
			};
			layoutValue(toolbarWidthValue, targetWidth); layoutValue(toolbarHeightValue, targetHeight);
			const double toolbarWidth = toolbarWidthValue.val, toolbarHeight = toolbarHeightValue.val;
			// 两行仍超宽时继续等比缩小；0.75只决定何时分行，不是最终缩放下限。
			toolbarFit = (std::min)({1., available/(std::max)(1., (std::max)(targetWidth, toolbarWidth)),
				available/(std::max)(targetHeight, toolbarHeight)});
			memberWanted = wanted; dividerWanted = nextDividers; twoRows = nextTwoRows;
			const auto& f = snapshot->frameRect;
			// 旋转后的屏幕包围框决定水平停靠边，不沿局部底边移动到侧面。
			const std::array<Vec2,4> corners{ApplyTransform(object.transform,{f.left,f.top}),ApplyTransform(object.transform,{f.right,f.top}),
				ApplyTransform(object.transform,{f.right,f.bottom}),ApplyTransform(object.transform,{f.left,f.bottom})};
			float minX=corners[0].x,maxX=minX,minY=corners[0].y,maxY=minY;
			for (const auto& p : corners) { minX=(std::min)(minX,p.x); maxX=(std::max)(maxX,p.x); minY=(std::min)(minY,p.y); maxY=(std::max)(maxY,p.y); }
			// 控件停靠仅在闲置且当前边超屏时换边；手势期间沿同一外框边跟随。
			const bool dockCapsule = std::any_of(snapshot->handles.begin(),snapshot->handles.end(),[](const auto& h){return h.kind==EditHandleKind::Rotate;});
			const bool hasDock = dockCapsule || std::any_of(snapshot->handles.begin(),snapshot->handles.end(),[](const auto& h){return h.kind==EditHandleKind::Move;});
			const auto previousDock=handleDock,previousTangent=handleTangent;
			if(hasDock && f.valid) {
				std::array<Vec2,4> centers{}, tangents{}, edges{}; std::array<double,4> overflow{};
				const Vec2 middle{(corners[0].x+corners[2].x)/2,(corners[0].y+corners[2].y)/2};
				for(unsigned side=0;side<4;++side) {
					const auto a=corners[side],b=corners[(side+1)%4]; const double length=(std::max)(1.,static_cast<double>(std::hypot(b.x-a.x,b.y-a.y)));
					tangents[side]={static_cast<float>((b.x-a.x)/length),static_cast<float>((b.y-a.y)/length)};
					edges[side]={(a.x+b.x)/2,(a.y+b.y)/2}; Vec2 normal{tangents[side].y,-tangents[side].x};
					if((edges[side].x-middle.x)*normal.x+(edges[side].y-middle.y)*normal.y<0) {normal.x=-normal.x;normal.y=-normal.y;}
					centers[side]={edges[side].x+static_cast<float>(30*scale)*normal.x,edges[side].y+static_cast<float>(30*scale)*normal.y};
					const double rx=(10+(dockCapsule?10*std::abs(tangents[side].x):0))*scale,ry=(10+(dockCapsule?10*std::abs(tangents[side].y):0))*scale;
					const double x=centers[side].x+snapshot->canvasOriginX,y=centers[side].y+snapshot->canvasOriginY;
					overflow[side]=(std::max)(0.,work.left+rx-x)+(std::max)(0.,x+rx-work.right)+(std::max)(0.,work.top+ry-y)+(std::max)(0.,y+ry-work.bottom);
				}
				const auto& transform=object.transform;
				const float determinant=transform.m11*transform.m22-transform.m12*transform.m21;
				if(!dockDeterminant && determinant<0) {
					// 重开镜像对象没有上一帧可参考，仍从屏幕上侧开始，而非镜像后的局部顶边。
					for(unsigned side=1;side<4;++side) if(centers[side].y<centers[handleDockSide].y) handleDockSide=side;
					const auto tangent=tangents[handleDockSide];
					dockTangentSign=tangent.x<0 || (tangent.x==0 && tangent.y<0) ? -1.f : 1.f;
				}
				if(dockDeterminant && determinant*(*dockDeterminant)<0) {
					// 镜像的是图形，不是编辑器：选靠近原控件的框边，并保持两个按钮的朝向顺序。
					unsigned nearest=0; float distance=std::numeric_limits<float>::max();
					for(unsigned side=0;side<4;++side) {
						const float d=std::hypot(centers[side].x-previousDock.x,centers[side].y-previousDock.y);
						if(d<distance) {nearest=side;distance=d;}
					}
					handleDockSide=nearest;
					dockTangentSign=tangents[nearest].x*previousTangent.x+tangents[nearest].y*previousTangent.y<0 ? -1.f : 1.f;
				}
				dockDeterminant=determinant;
				if(!tracking && pressedHandle==UINT32_MAX && overflow[handleDockSide]>0) {
					unsigned best=handleDockSide; double distance=0;
					for(unsigned side=0;side<4;++side) { const double d=std::hypot(centers[side].x-centers[handleDockSide].x,centers[side].y-centers[handleDockSide].y);
						if(overflow[side]<overflow[best] || (overflow[side]==overflow[best] && d<distance)) {best=side;distance=d;} }
					handleDockSide=best;
				}
				handleDock=centers[handleDockSide];handleTangent={tangents[handleDockSide].x*dockTangentSign,tangents[handleDockSide].y*dockTangentSign};handleEdge=edges[handleDockSide];
				if(tracking || pressedHandle!=UINT32_MAX) {handleDock.x+=dockFitOffset.x;handleDock.y+=dockFitOffset.y;} else dockFitOffset={};
				if(!tracking && pressedHandle==UINT32_MAX && overflow[handleDockSide]>0) {
					const float rx=static_cast<float>((10+(dockCapsule?10*std::abs(handleTangent.x):0))*scale),ry=static_cast<float>((10+(dockCapsule?10*std::abs(handleTangent.y):0))*scale);
					handleDock.x=std::clamp(handleDock.x,work.left-snapshot->canvasOriginX+rx,(std::max)(work.left-snapshot->canvasOriginX+rx,work.right-snapshot->canvasOriginX-rx));
					handleDock.y=std::clamp(handleDock.y,work.top-snapshot->canvasOriginY+ry,(std::max)(work.top-snapshot->canvasOriginY+ry,work.bottom-snapshot->canvasOriginY-ry));
					dockFitOffset={handleDock.x-centers[handleDockSide].x,handleDock.y-centers[handleDockSide].y};
				}
			}
			changed|=previousDock!=handleDock || previousTangent!=handleTangent;
			float topDockY=minY,bottomDockY=maxY;
			// 旋转钮伸出外框，顶部停靠须在其外再留间距，否则浮条会遮住可操作区域。
			for (const auto& h : snapshot->handles) if(h.kind==EditHandleKind::Rotate || h.kind==EditHandleKind::Move) { topDockY=(std::min)(topDockY,handleDock.y-static_cast<float>(20*scale)); bottomDockY=(std::max)(bottomDockY,handleDock.y+static_cast<float>(20*scale)); }
			const Vec2 topAnchor{(minX+maxX)/2,topDockY}, bottomAnchor{(minX+maxX)/2,bottomDockY};
			const double fittedWidth = toolbarWidth*toolbarFit, fittedHeight = toolbarHeight*toolbarFit;
			const EraserAttributeRect safeWork{work.left/scale+5, work.top/scale+5, work.right/scale-5, work.bottom/scale-5};
			const auto candidatePose = [&](bool below)
			{
				const auto& anchor = below ? bottomAnchor : topAnchor;
				// 横向钳制不代表上下空间不足，必须在判断换边之前完成。
				const double x=(std::clamp)((snapshot->canvasOriginX+anchor.x)/scale-fittedWidth/2,safeWork.left,(std::max)(safeWork.left,safeWork.right-fittedWidth));
				return EraserSurfacePose{toolbarFit, x,
					(snapshot->canvasOriginY+anchor.y)/scale+(below ? 16 : -16-fittedHeight)};
			};
			const auto fits = [&](const EraserSurfacePose& pose)
			{
				const auto rect = pose.Apply({0, 0, toolbarWidth, toolbarHeight});
				constexpr double epsilon = .000001;
				if (rect.left<safeWork.left-epsilon || rect.top<safeWork.top-epsilon
					|| rect.right>safeWork.right+epsilon || rect.bottom>safeWork.bottom+epsilon) return false;
				RECT screen{static_cast<LONG>(std::floor(rect.left*scale)), static_cast<LONG>(std::floor(rect.top*scale)),
					static_cast<LONG>(std::ceil(rect.right*scale)), static_cast<LONG>(std::ceil(rect.bottom*scale))}, overlap{};
				return EmptyRect(bar) || !IntersectRect(&overlap, &screen, &bar);
			};
			const bool currentFits = fits(candidatePose(toolbarBelow));
			const bool nextBelow = !currentFits && fits(candidatePose(!toolbarBelow)) ? !toolbarBelow : toolbarBelow;
			int nextPlacement = nextBelow ? 0 : 1;
			auto position = FitEditorPose(candidatePose(nextBelow), {0, 0, toolbarWidth, toolbarHeight}, safeWork);
			if (!currentFits && !fits(candidatePose(!nextBelow)))
			{
				// 两侧都放不下时优先避开主栏和图形，再选择离当前显示位置最近的候选，避免来回跳边。
				const EraserAttributeRect shapeRect{(snapshot->canvasOriginX+minX)/scale,(snapshot->canvasOriginY+minY)/scale,
					(snapshot->canvasOriginX+maxX)/scale,(snapshot->canvasOriginY+maxY)/scale};
				const EraserAttributeRect mainRect{bar.left/scale,bar.top/scale,bar.right/scale,bar.bottom/scale};
				auto overlap = [](const EraserAttributeRect& a,const EraserAttributeRect& b) { return (std::max)(0.,(std::min)(a.right,b.right)-(std::max)(a.left,b.left))*(std::max)(0.,(std::min)(a.bottom,b.bottom)-(std::max)(a.top,b.top)); };
				auto score = [&](const EraserSurfacePose& pose) { const auto r=pose.Apply({0,0,toolbarWidth,toolbarHeight}); return std::array<double,3>{overlap(r,mainRect),overlap(r,shapeRect),std::hypot(pose.x-toolbarX.val,pose.y-toolbarY.val)}; };
				const std::array<EraserSurfacePose,4> choices{candidatePose(nextBelow),candidatePose(!nextBelow),
					EraserSurfacePose{toolbarFit,shapeRect.left-16-fittedWidth,EraserRectCenterY(shapeRect)-fittedHeight/2},
					EraserSurfacePose{toolbarFit,shapeRect.right+16,EraserRectCenterY(shapeRect)-fittedHeight/2}};
				for (size_t index=0;index<choices.size();++index) { auto fitted=FitEditorPose(choices[index],{0,0,toolbarWidth,toolbarHeight},safeWork); if (score(fitted)<score(position)) { position=fitted; nextPlacement=index<2 ? (index==0 ? (nextBelow?0:1) : (nextBelow?1:0)) : static_cast<int>(index); } }
			}
			toolbarFit = position.scale;
			TickToolbarIdle(now);
			bool frozen, resume; double frozenX, frozenY;
			{
				std::scoped_lock lock(inputMutex);
				frozen = toolbarHoldFrozen; resume = toolbarHoldResume; toolbarHoldResume = false;
				frozenX = toolbarHoldX/scale; frozenY = toolbarHoldY/scale;
			}
			// 保护期只更新期望停靠点；解除时同一分支也从冻结点消退残差。
			if (!initialized || frozen) { dockResidualX.SetDirect(0); dockResidualY.SetDirect(0); }
			else if (resume || toolbarPlacement != nextPlacement) {
				dockResidualX.SetDirect((resume ? frozenX : static_cast<double>(toolbarX.val))-position.x); dockResidualY.SetDirect((resume ? frozenY : static_cast<double>(toolbarY.val))-position.y);
				const UiCurveSpecClass curve{UiCurveEnum::EaseOutCubic,UiCurveEnum::EaseOutCubic,0,false};
				dockResidualX.SetTar(0,.4,std::nullopt,true,curve); dockResidualY.SetTar(0,.4,std::nullopt,true,curve);
			}
			// 到期前的空闲间隔不计入新残差动画，首帧仍从冻结位置开始。
			const auto dockAnim=UiAnimationAdvanceContextClass::ForFrame(resume ? 0.0 : dt,speed);
			for (auto* value : {&dockResidualX,&dockResidualY}) { const auto r=UiAdvanceAnimation(*value,dockAnim); active|=r.active; changed|=r.changed; }
			if (!frozen) { toolbarPlacement=nextPlacement; toolbarBelow=nextBelow; }
			dockTargetX=position.x; dockTargetY=position.y;
			if (frozen) { position.x=frozenX; position.y=frozenY; position=FitEditorPose(position,{0,0,toolbarWidth,toolbarHeight},safeWork); }
			toolbarX.SetDirect(position.x+dockResidualX.val); toolbarY.SetDirect(position.y+dockResidualY.val);
			const auto& anchor = toolbarBelow ? bottomAnchor : topAnchor;
			const double anchorX = ((snapshot->canvasOriginX+anchor.x)/scale-toolbarX.val)/toolbarFit;
			const double anchorY = ((snapshot->canvasOriginY+anchor.y)/scale-toolbarY.val)/toolbarFit;
			auto barFrame = UiResolvePanelFrame(toolbarMotion, {0, 0, toolbarWidth, toolbarHeight}, {anchorX, anchorY, anchorX, anchorY}, 60);
			std::array<EraserSurfacePose, 4> poses{};
			std::array<double, 4> fontTargetScales{1, 1, 1, 1};
			poses[0] = FitEditorPose(UiComposeSurfacePose({toolbarFit, toolbarX.val, toolbarY.val}, barFrame.pose), {0, 0, toolbarWidth, toolbarHeight}, safeWork);
			if (frozen)
			{
				// 显隐和尺寸动画照常推进，只锁存最终表面的左上锚点。
				poses[0].x=position.x; poses[0].y=position.y;
				poses[0]=FitEditorPose(poses[0],{0,0,toolbarWidth,toolbarHeight},safeWork);
				std::scoped_lock lock(inputMutex); toolbarHoldX=poses[0].x*scale; toolbarHoldY=poses[0].y*scale;
			}
			const bool below = toolbarBelow;
			const auto layerBase = [&](EraserAttributeRect panel, EraserAttributeRect parent, double triggerX, bool preferBelow, bool& placedBelow, bool allowOverlap)
			{
				const double fit = (std::min)({1., safeWork.Width()/panel.Width(), safeWork.Height()/panel.Height()});
				placedBelow = preferBelow;
				double top = preferBelow ? parent.bottom+8 : parent.top-8-panel.Height()*fit;
				if ((top<safeWork.top || top+panel.Height()*fit>safeWork.bottom) && !allowOverlap) { placedBelow = !preferBelow; top = placedBelow ? parent.bottom+8 : parent.top-8-panel.Height()*fit; }
				return FitEditorPose({fit, triggerX-panel.Width()*fit/2, top}, panel, safeWork);
			};
			const auto layerPose = [&](const BarAttributePanelMotion& motion, EraserAttributeRect panel, EraserAttributeRect parent,
				double triggerX, double triggerY, bool preferBelow, bool& placedBelow, bool allowOverlap)
			{
				const double fit = (std::min)({1., safeWork.Width()/panel.Width(), safeWork.Height()/panel.Height()});
				const auto base = layerBase(panel, parent, triggerX, preferBelow, placedBelow, allowOverlap);
				const double ax = (triggerX-base.x)/fit, ay = (triggerY-base.y)/fit;
				const auto frame = UiResolvePanelFrame(motion, panel, {ax, ay, ax, ay}, 60);
				return FitEditorPose(UiComposeSurfacePose(base, frame.pose), panel, safeWork);
			};
			// 每帧只读一次配置；按钮继续使用稳定颜色身份，绘制、命中和 Up 无需按最新顺序反查。
			const auto colorOrder = paletteMotion.Visible() ? Inkeys::config.UI.Bar.Panels.Draw.ColorRows.Snapshot() : PanelList{};
			const auto colorSlots = ResolveDrawColorSlots(colorOrder.empty() ? nullptr : &colorOrder);
			const double customX = 20 + (colorSlots.back() % 6) * 35, customY = 20 + (colorSlots.back() / 6) * 35;
			const auto barRect = poses[0].Apply({0, 0, toolbarWidth, toolbarHeight});
			bool layerBelow = below, sidesBelow = below, pickerBelow = below;
			const double sidesPanelWidth = preset == PresetKind::RegularPolygon ? 192.5 : 117.5, sidesPanelHeight = preset == PresetKind::RegularPolygon ? 117.5 : 80;
			poses[1] = layerPose(sidesMotion, {0, 0, sidesPanelWidth, sidesPanelHeight}, barRect, poses[0].x+targetX[SidesEntry]*poses[0].scale,
				poses[0].y+targetY[SidesEntry]*poses[0].scale, below, sidesBelow, false);
			poses[2] = layerPose(paletteMotion, {0, 0, GeometryPaletteWidth, GeometryPaletteHeight}, barRect, poses[0].x+targetX[Color]*poses[0].scale,
				poses[0].y+targetY[Color]*poses[0].scale, below, layerBelow, true);
			const auto paletteRect = poses[2].Apply({0, 0, GeometryPaletteWidth, GeometryPaletteHeight});
			if (colorPicker.Visible()) poses[3] = ResolveEditorPickerPose(colorPicker.Geometry(), safeWork, paletteRect,
				poses[2].x+customX*poses[2].scale, poses[2].y+customY*poses[2].scale, layerBelow, pickerBelow);
			// 字号取整目标取展开态链（几何进度 1，面板姿态为恒等）：工具栏按目标宽高的静止 fit，参数/色板以工具栏展开态为父级，
			// 取色器按工作区适配。不追当前回弹、紧凑倍率与收缩中的下层矩形，开合全程目标不变、文字与表面等比。
			// 后续用户展开倍率须乘在各层展开态姿态上。
			{
				const double toolbarRestFit = (std::min)({1., available/(std::max)(1., targetWidth), available/(std::max)(1., targetHeight)});
				const EraserAttributeRect restShell{0, 0, targetWidth, targetHeight};
				auto toolbarExpanded = FitEditorPose(UiComposeSurfacePose({toolbarRestFit, toolbarX.val, toolbarY.val}, barFrame.expandedPose), restShell, safeWork);
				if (frozen) { toolbarExpanded.x = poses[0].x; toolbarExpanded.y = poses[0].y; toolbarExpanded = FitEditorPose(toolbarExpanded, restShell, safeWork); }
				fontTargetScales[0] = toolbarExpanded.scale;
				const auto barExpanded = toolbarExpanded.Apply(restShell);
				const auto expandedLayer = [&](const BarAttributePanelMotion& motion, EraserAttributeRect panel, unsigned trigger, bool& placedBelow)
				{
					const auto base = layerBase(panel, barExpanded, toolbarExpanded.x+targetX[trigger]*toolbarExpanded.scale, below, placedBelow, trigger == Color);
					return FitEditorPose(UiComposeSurfacePose(base, UiResolvePanelFrame(motion, panel, {0, 0, 0, 0}, 60).expandedPose), panel, safeWork);
				};
				bool sidesExpandedBelow = below, paletteExpandedBelow = below, pickerExpandedBelow = below;
				fontTargetScales[1] = expandedLayer(sidesMotion, {0, 0, sidesPanelWidth, sidesPanelHeight}, SidesEntry, sidesExpandedBelow).scale;
				const auto paletteExpanded = expandedLayer(paletteMotion, {0, 0, GeometryPaletteWidth, GeometryPaletteHeight}, Color, paletteExpandedBelow);
				fontTargetScales[2] = paletteExpanded.scale;
				if (colorPicker.Visible())
					fontTargetScales[3] = ResolveEditorPickerPose(1.0, safeWork, paletteExpanded.Apply({0, 0, GeometryPaletteWidth, GeometryPaletteHeight}),
						paletteExpanded.x+customX*paletteExpanded.scale, paletteExpanded.y+customY*paletteExpanded.scale, paletteExpandedBelow, pickerExpandedBelow).scale;
			}
			RECT nextBounds{};
			std::array<RECT,4> panelVisualBounds{};
			const auto include = [&](EraserAttributeRect rect)
			{
				RECT pixels{static_cast<LONG>(std::floor((rect.left-8)*scale)), static_cast<LONG>(std::floor((rect.top-8)*scale)),
					static_cast<LONG>(std::ceil((rect.right+8)*scale)), static_cast<LONG>(std::ceil((rect.bottom+8)*scale))};
				if (EmptyRect(nextBounds)) nextBounds = pixels; else UnionRect(&nextBounds, &nextBounds, &pixels);
				return pixels;
			};
			panelVisualBounds[0]=include(barRect);
			if(hasDock) include({(snapshot->canvasOriginX+handleDock.x)/scale-24,(snapshot->canvasOriginY+handleDock.y)/scale-24,(snapshot->canvasOriginX+handleDock.x)/scale+24,(snapshot->canvasOriginY+handleDock.y)/scale+24});
			// 退场点仍在绘制，窗口不能只按新快照中的点收缩。
			for(const auto& v:handles) if(v->opacity.val>0) include({(snapshot->canvasOriginX+v->position.x)/scale-18,(snapshot->canvasOriginY+v->position.y)/scale-18,(snapshot->canvasOriginX+v->position.x)/scale+18,(snapshot->canvasOriginY+v->position.y)/scale+18});
			if (sidesMotion.Visible()) panelVisualBounds[1]=include(poses[1].Apply({0, 0, sidesPanelWidth, sidesPanelHeight}));
			if (paletteMotion.Visible()) panelVisualBounds[2]=include(paletteRect);
			if (colorPicker.Visible()) panelVisualBounds[3]=include(poses[3].Apply({0, 0, 300, 209}));
			for (const auto& h : snapshot->handles)
			{
				nextBounds.left = (std::min)(nextBounds.left, static_cast<LONG>(std::floor(snapshot->canvasOriginX+h.position.x-56*scale)));
				nextBounds.right = (std::max)(nextBounds.right, static_cast<LONG>(std::ceil(snapshot->canvasOriginX+h.position.x+56*scale)));
				nextBounds.top = (std::min)(nextBounds.top, static_cast<LONG>(std::floor(snapshot->canvasOriginY+h.position.y-56*scale)));
				nextBounds.bottom = (std::max)(nextBounds.bottom, static_cast<LONG>(std::ceil(snapshot->canvasOriginY+h.position.y+56*scale)));
			}
			if (snapshot->bounds.valid)
			{
				const auto& b = snapshot->bounds;
				RECT body{static_cast<LONG>(snapshot->canvasOriginX+b.left-8*scale), static_cast<LONG>(snapshot->canvasOriginY+b.top-8*scale),
					static_cast<LONG>(snapshot->canvasOriginX+b.right+8*scale), static_cast<LONG>(snapshot->canvasOriginY+b.bottom+8*scale)};
				UnionRect(&nextBounds, &nextBounds, &body);
			}
			if (snapshot->frameRect.valid && !snapshot->construction.active)
			{
				const auto& f = snapshot->frameRect;
				const std::array<Vec2, 4> corners{{{f.left, f.top}, {f.right, f.top}, {f.right, f.bottom}, {f.left, f.bottom}}};
				for (const auto local : corners)
				{
					const auto point = ApplyTransform(object.transform, local);
					nextBounds.left = (std::min)(nextBounds.left, static_cast<LONG>(std::floor(snapshot->canvasOriginX+point.x-(2.5*scale+1))));
					nextBounds.top = (std::min)(nextBounds.top, static_cast<LONG>(std::floor(snapshot->canvasOriginY+point.y-(2.5*scale+1))));
					nextBounds.right = (std::max)(nextBounds.right, static_cast<LONG>(std::ceil(snapshot->canvasOriginX+point.x+(2.5*scale+1))));
					nextBounds.bottom = (std::max)(nextBounds.bottom, static_cast<LONG>(std::ceil(snapshot->canvasOriginY+point.y+(2.5*scale+1))));
				}
			}
			if (!EqualRect(&bounds, &nextBounds)) changed = true;
			bounds = nextBounds;
			Frame next;
			next.snapshot = snapshot; next.geometry = geometry; next.bounds = bounds; next.work = work; next.mainBar = bar; next.scale = scale;
			next.widths = widths; next.opacity = toolbarMotion.Opacity();
			next.visible = toolbarMotion.Visible() || editOpacity.val>.000001;
			// 已呈现的圆点立即可拖；浮条的入场动画不能把首个按下漏给画布。
			next.input = requestedVisible && editOpacity.val>.000001;
			const bool toolbarInput = !toolbarMotion.Active() && toolbarMotion.Opacity()>.99 && editOpacity.IsSame();
			next.darkTone = colorPicker.colorPickerDarkTone; next.pickerBelow = pickerBelow;
			next.pickerInteractive = pickerOpen.load();
			next.paletteLayer = paletteMotion.Visible(); next.sidesLayer = sidesMotion.Visible(); next.pickerLayer = colorPicker.Visible();
			next.panelOpacity = {toolbarMotion.Opacity(), sidesMotion.Opacity(), paletteMotion.Opacity(), colorPicker.Opacity()};
			for (auto& pose : poses) { pose.x -= bounds.left/scale; pose.y -= bounds.top/scale; }
			next.poses = poses; next.fontTargetScales = fontTargetScales;
			next.toolbar = EditorRect(poses[0].Apply({0, 0, toolbarWidth, toolbarHeight}));
			if (next.sidesLayer) next.parameters = EditorRect(poses[1].Apply({0, 0, sidesPanelWidth, sidesPanelHeight}));
			if (next.paletteLayer) next.colors = EditorRect(poses[2].Apply({0, 0, GeometryPaletteWidth, GeometryPaletteHeight}));
			if (next.pickerLayer) { next.picker = EditorRect(poses[3].Apply({0, 0, 300, 209})); next.palette = EditorRect(poses[3].Apply({5, 40, 295, 172})); }
			PlaceShape(toolbar, 0, 0, toolbarWidth, toolbarHeight); PlaceShape(sidesPanel, 0, 0, sidesPanelWidth, sidesPanelHeight);
			PlaceShape(palettePanel, 0, 0, GeometryPaletteWidth, GeometryPaletteHeight);
			for (unsigned k = 0; k<GeometrySidesCount; ++k) { wanted[Sides+k] = next.sidesLayer && (preset == PresetKind::RegularPolygon || k < 6); const unsigned columns = preset == PresetKind::RegularPolygon ? 5 : 3; targetX[Sides+k] = 21.25+(k%columns)*37.5; targetY[Sides+k] = 21.25+(k/columns)*37.5; }
			for (unsigned id = 0; id < colorSlots.size(); ++id)
			{
				const auto button = id < 11 ? Swatch + id : Custom;
				const auto slot = colorSlots[id];
				wanted[button] = next.paletteLayer; targetX[button] = 20 + (slot % 6) * 35; targetY[button] = 20 + (slot / 6) * 35;
			}
			wanted[PaletteClose] = next.paletteLayer; targetX[PaletteClose] = GeometryPaletteWidth-20; targetY[PaletteClose] = 20;
			buttons[SidesEntry]->name.SetStringImmediate(std::to_wstring(object.construction ? object.construction->tool.sides : 3));
			const COLORREF currentColor = ShapeRgbToUiColor(object.style.stroke ? object.style.strokeRgb : object.style.fillRgb);
			bool rowStable = toolbarWidthValue.IsSame() && toolbarHeightValue.IsSame();
			// 悬停计划在 Retarget 之后逐按钮执行（保持原顺序），循环后提交；跳过的按钮不施加。
			const auto hoverPlan = hoverVisual.Prepare(hoverId);
			for (unsigned id = 1; id<Count; ++id) if (id != Rotate && id != Tone && id != PickerClose)
			{
				auto& p = *buttons[id]; const unsigned panel = EditorPanel(id);
				const bool selected = id == Color ? openColor : id == SidesEntry ? openSides : id >= Aux && id<Aux+3 ? (object.style.auxiliary&AuxiliaryBits[id-Aux]) != Auxiliary::None
					: id >= TriangleMode && id<TriangleMode+3 ? object.construction && object.construction->tool.constraint == static_cast<PlanarConstraint>(id-TriangleMode)
					: id == TrapezoidMode ? object.construction && ((preset == PresetKind::Prism || preset == PresetKind::Pyramid) ? object.construction->tool.rightSolid : object.construction->tool.constraint == PlanarConstraint::Isosceles)
					: id >= Swatch && id<Tone ? currentColor == (GetPresetColor(static_cast<BarThemePresetColorEnum>(id-Swatch))&0x00FFFFFF)
					: id == Custom ? !IsBarPresetColor(currentColor) : id >= Style && id<Pattern ? (id == Style ? object.style.stroke
						: id == Style+1 ? object.style.fill : object.style.stroke && object.style.fill)
					: id >= Pattern && id<Thickness ? static_cast<unsigned>(object.style.linePattern) == id-Pattern
					: id >= Thickness && id<Sides ? std::abs(object.style.width*ShapeWidthScale(object)-widths[id-Thickness])<.01
					: id >= Sides && id<Swatch ? object.construction && object.construction->tool.sides == id-Sides+3 : false;
				p.state->state = selected ? WidgetState::Selected : WidgetState::None;
				const bool badge = (id >= Swatch && id<Tone) || id == Custom;
				Inkeys::UI::UI3::RetargetButtonInteractionVisual(DesktopBarInstance().barStyle.darkStyle, p, wanted[id], true, selected && !badge, panel ? .12 : batchDuration,
					badge ? std::optional<COLORREF>(GetThemeColor(ThemeColorEnum::TextPrimary)) : std::nullopt, badge ? selected : !Resource(id).empty());
				if (!panel && layoutChanged) { p.icon.pct.SetTar(p.icon.pct.tar, batchDuration, std::nullopt, true, batchCurve); p.name.pct.SetTar(p.name.pct.tar, batchDuration, std::nullopt, true, batchCurve); }
				if (hoverPlan.Enters(id)) StartButtonHoverVisual(p);
				if (hoverPlan.Leaves(id)) StopButtonHoverVisual(p, false);
				if (id == pressedId || id == appliedPressed) SetButtonPressedVisual(p, id == pressedId);
				if (!panel) { layoutValue(x[id], targetX[id]); layoutValue(y[id], targetY[id]); }
				else { x[id].SetDirect(targetX[id]); y[id].SetDirect(targetY[id]); }
				if (!initialized || panel) { p.icon.pct.SetDirect(wanted[id] && (!badge || selected) ? 1 : 0); p.name.pct.SetDirect(wanted[id] ? 1 : 0); }
				if (!initialized) { p.button.pct.SetDirect(p.button.pct.tar); p.button.frameLightPct->SetDirect(p.button.frameLightPct->tar); }
				const auto result = AdvanceButtonVisual(p, {dt, speed, static_cast<bool>(UiAnimationEnabled), false, wanted[id] || HasOpacity(p), true});
				active |= result.active; changed |= result.changed; p.hide = !wanted[id] && !HasOpacity(p);
				const bool auxiliary = id >= Aux && id<Aux+3;
				const bool constraint = id >= TriangleMode && id<TriangleMode+3 || id == TrapezoidMode;
				const double side = panel == 2 || panel == 3 ? 30 : ButtonOneSideDip;
				const double width = auxiliary ? auxiliaryWidths[id-Aux] : constraint ? constraintWidths[id == TrapezoidMode ? 3 : id-TriangleMode] : side;
				PlaceShape(p.button, x[id].val-width/2, y[id].val-side/2, width, side);
				next.buttons[id] = ResolveButtonHitSnapshot(p, {p.button.inhX, p.button.inhY});
				// 自定义色轮的圆形反馈仍沿用色块原有热区。
				if (id == Custom) next.buttons[id].radiusX = next.buttons[id].radiusY = ButtonCornerRadiusDip;
				next.buttons[id].boundsDip = EditorRect(poses[panel].Apply(EditorRect(next.buttons[id].boundsDip)));
				next.buttons[id].visible = next.visible && !p.hide.load();
				const bool panelInput = panel == 1 ? openSides && !sidesMotion.Active() : panel == 2 ? openColor && !paletteMotion.Active() && !next.pickerLayer : panel == 3 ? openPicker && !colorPicker.Active() : !next.paletteLayer && !next.sidesLayer;
				next.buttons[id].enabled &= wanted[id] && next.input && toolbarInput && panelInput;
				if (!panel) rowStable &= x[id].IsSame() && y[id].IsSame() && p.icon.pct.IsSame() && p.name.pct.IsSame();
			}
			for (unsigned id : ToolbarItems) if (id) next.buttons[id].enabled &= rowStable;
			for (size_t di = 0; di<dividers.size(); ++di)
			{
				auto& d = *dividers[di]; layoutValue(dividerX[di], targetDividerX[di]); layoutValue(dividerY[di], targetDividerY[di]);
				if (!initialized) { d.button.pct.SetDirect(nextDividers[di] ? .30 : 0); d.button.frameLightPct->SetDirect(nextDividers[di] ? 1 : 0); }
				else if (layoutChanged) { d.button.pct.SetTar(nextDividers[di] ? .30 : 0, batchDuration, std::nullopt, restart, batchCurve); d.button.frameLightPct->SetTar(nextDividers[di] ? 1 : 0, batchDuration, std::nullopt, restart, batchCurve); }
				const auto result = AdvanceButtonVisual(d, {dt, speed, static_cast<bool>(UiAnimationEnabled), false, true, false});
				active |= result.active; changed |= result.changed;
				PlaceShape(d.button, dividerX[di].val-.5, dividerY[di].val-(ButtonOneSideDip-4)/2, 1, ButtonOneSideDip-4);
				d.button.fill->SetDirect(GetThemeColor(ThemeColorEnum::Divider));
				d.button.frame->SetDirect(GetThemeColor(ThemeColorEnum::Divider));
			}
			if (static_cast<bool>(UiAnimationEnabled)) memberBatch.Advance(dt, speed); else memberBatch.Restart(0);
			active |= memberBatch.IsActive(); hoverVisual.Commit(hoverId); appliedPressed = pressedId;
			// 子控件与面板逐帧共用同一材质权重，避免浅色按钮仍解析为深色点光。
			for (auto& p : buttons) if (p) p->button.lightMaterial = lightWeight;
			for (auto& p : dividers) p->button.lightMaterial = lightWeight;
			for (auto& p : swatchSurfaces) p.lightMaterial = lightWeight;
			for (auto* p : {&toolbar, &sidesPanel, &palettePanel})
			{
				p->themeSurface = true; p->residentSurface = p == &toolbar; p->lightMaterial = lightWeight;
				p->lightFillOpacityScale = p == &toolbar ? ThemeMaterial::LightResidentSurfaceOpacityScale : 1;
				p->pct.SetDirect(p == &toolbar ? BarMainBarFillOpacity : BarDrawAttributeSurfaceOpacity);
				p->fill->SetDirect(GetThemeColor(ThemeModeEnum::Dark, ThemeColorEnum::Surface));
				p->frame->SetDirect(GetThemeColor(ThemeModeEnum::Dark, ThemeColorEnum::SurfaceFrame));
			}
			if (!colorPicker.colorPickerPointerPressed) colorPicker.ProjectColor(currentColor, IsBarPresetColor(currentColor), pickerBelow);
			ColorPickerPlacement pickerPlacement; pickerPlacement.below = pickerBelow;
			pickerPlacement.hostOpacity = true; pickerPlacement.cursorLightIntensityScale = 1.; pickerPlacement.lightWeight = lightWeight;
			pickerPlacement.buttonBackgroundDuration = .12; pickerPlacement.keepButtonsVisibleDuringClose = true;
			colorPicker.SetLabels({IW(I18nKey.UI.Bar.ColorPicker.RedChannelLabel), IW(I18nKey.UI.Bar.ColorPicker.GreenChannelLabel), IW(I18nKey.UI.Bar.ColorPicker.BlueChannelLabel), IW(I18nKey.UI.Bar.ColorPicker.OpacityLabel)}, IW(I18nKey.UI.Bar.ColorPicker.HoldColorLabel));
			colorPicker.Layout(renderer, pickerPlacement);
			const auto pickerFeedback = colorPicker.RenderedFeedback();
			next.pickerColor = pickerFeedback.color; next.markerX = pickerFeedback.x; next.markerY = pickerFeedback.y; next.markerVisible = pickerFeedback.markerVisible;
			next.pickerFrame = colorPicker.Snapshot();
			// 样式栏原来用矩形色板命中；视觉圆角不改变其四角输入范围。
			next.pickerFrame.palette.radiusX = next.pickerFrame.palette.radiusY = 0;
			for (auto* hit : {&next.pickerFrame.panel, &next.pickerFrame.palette, &next.pickerFrame.tone, &next.pickerFrame.close})
			{
				hit->boundsDip = EditorRect(poses[3].Apply(EditorRect(hit->boundsDip)));
				hit->visible = next.pickerLayer; hit->enabled = next.input && toolbarInput && openPicker && !colorPicker.Active();
			}
			next.buttons[Tone] = next.pickerFrame.tone; next.buttons[PickerClose] = next.pickerFrame.close;
			const UiCurveSpecClass stateCurve{UiCurveEnum::EaseOutCubic, UiCurveEnum::EaseOutCubic, 0.0, false};
			for (auto& v : handles) v->wanted = false;
			auto uiHandles = snapshot->handles;
			for (const auto& h : snapshot->handles) if (h.kind == EditHandleKind::Rotate) { uiHandles.push_back({0,EditHandleKind::Move,h.position}); break; }
			const bool capsule = std::any_of(uiHandles.begin(),uiHandles.end(),[](const auto& h){return h.kind==EditHandleKind::Rotate;});
			// 焦点成对选位：短轴镜像优先，不能因逐点贪心使左右落在任意两侧。
			std::array<Vec2,2> focusOffsets{};std::vector<EditHandle> focusPair;bool focusPairFits=false;
			for(const auto& h:uiHandles)if(h.kind==EditHandleKind::Focus)focusPair.push_back(h);
			if(focusPair.size()==2) {
				Vec2 axis{focusPair[0].position.x-focusPair[1].position.x,focusPair[0].position.y-focusPair[1].position.y};
				double length=std::hypot(axis.x,axis.y);if(length<.001){axis={object.transform.m11,object.transform.m12};length=(std::max)(.001,static_cast<double>(std::hypot(axis.x,axis.y)));}
				axis={static_cast<float>(axis.x/length),static_cast<float>(axis.y/length)};const Vec2 normal{-axis.y,axis.x};
				double best=std::numeric_limits<double>::max();
				for(float side:{-1.f,1.f})for(float outward:{1.f,-1.f}) {
					std::array<Vec2,2> offsets{};double penalty=0;
					for(unsigned i=0;i<2;++i) {
						const float sign=i? -outward:outward;offsets[i]={static_cast<float>(17*scale)*(axis.x*sign+normal.x*side),static_cast<float>(17*scale)*(axis.y*sign+normal.y*side)};
						const Vec2 q{focusPair[i].position.x+offsets[i].x,focusPair[i].position.y+offsets[i].y};const double x=q.x+snapshot->canvasOriginX,y=q.y+snapshot->canvasOriginY;
						if(x<work.left+12*scale||x>work.right-12*scale||y<work.top+12*scale||y>work.bottom-12*scale)penalty+=1000000;
						if(x/scale>barRect.left-12&&x/scale<barRect.right+12&&y/scale>barRect.top-12&&y/scale<barRect.bottom+12)penalty+=1000000;
						for(const auto& other:uiHandles)if(other.id!=focusPair[i].id)penalty+=(std::max)(0.,30*scale-std::hypot(q.x-other.position.x,q.y-other.position.y))*100;
						for(const auto& old:handles)if(old->id==focusPair[i].id)penalty+=std::hypot(offsets[i].x-old->offsetX.tar,offsets[i].y-old->offsetY.tar);
					}
					penalty+=(std::max)(0.,24*scale-std::hypot(focusPair[0].position.x+offsets[0].x-focusPair[1].position.x-offsets[1].x,focusPair[0].position.y+offsets[0].y-focusPair[1].position.y-offsets[1].y))*100;
					if(penalty<best){best=penalty;focusOffsets=offsets;focusPairFits=penalty<1000000;}
				}
			}
			for (const auto& h : uiHandles)
			{
				if(snapshot->drawingPreview) continue;
				auto found = std::find_if(handles.begin(), handles.end(), [&](const auto& v)
				{
					return v->id == h.id;
				});
				if (found == handles.end())
				{
					// 退场后已移除的点不可从保留快照重建，否则中心点会反复启动状态动画。
					if (!requestedVisible) continue;
					auto v = std::make_unique<HandleVisual>();
					v->id = h.id;
					v->glyph.Initialization(0,0,GetThemeColor(ThemeColorEnum::TextPrimary),GetThemeColor(ThemeColorEnum::TextPrimary));
					v->glyph.enable.Initialization(true);
					handles.push_back(std::move(v));
					found = handles.end() - 1;
				}
				auto& v = **found;
				v.wanted = requestedVisible;
				v.kind = h.kind;
				const bool auxiliary = object.style.stroke && ((h.kind == EditHandleKind::Center && (object.style.auxiliary&Auxiliary::Center) != Auxiliary::None)
					|| (h.kind == EditHandleKind::Focus && (object.style.auxiliary&Auxiliary::Foci) != Auxiliary::None));
				// 显示点时将拖动柄移到旁边；几何位置与视觉偏移分别保存。
				Vec2 offset{};
				if (h.kind==EditHandleKind::Rotate || h.kind==EditHandleKind::Move) { const float shift=static_cast<float>(capsule?(h.kind==EditHandleKind::Rotate?-10:10)*scale:0); offset={handleDock.x+shift*handleTangent.x-h.position.x,handleDock.y+shift*handleTangent.y-h.position.y}; }
				if (auxiliary) {
					const std::array<Vec2,8> offsets{{{17,-17},{-17,-17},{17,17},{-17,17},{0,-24},{0,24},{24,0},{-24,0}}};
					double best=std::numeric_limits<double>::max();
					for (const auto candidateOffset : offsets) {
						const Vec2 candidate{h.position.x+static_cast<float>(candidateOffset.x*scale),h.position.y+static_cast<float>(candidateOffset.y*scale)};
						double penalty=0;
						const double px=snapshot->canvasOriginX+candidate.x,py=snapshot->canvasOriginY+candidate.y;
						if (px<work.left+12*scale || px>work.right-12*scale || py<work.top+12*scale || py>work.bottom-12*scale) penalty+=1000000;
						// 小图形的避让柄可能越过外框，选位同时避开正在显示的样式栏。
						if (px/scale > barRect.left-12 && px/scale < barRect.right+12 &&
							py/scale > barRect.top-12 && py/scale < barRect.bottom+12) penalty+=1000000;
						for (const auto& other : snapshot->handles) if (other.id!=h.id) penalty+=(std::max)(0.,30*scale-std::hypot(candidate.x-other.position.x,candidate.y-other.position.y))*100;
						for (const auto& other : next.visualHandles) penalty+=(std::max)(0.,30*scale-std::hypot(candidate.x-other.position.x,candidate.y-other.position.y))*100;
						penalty+=std::hypot(candidateOffset.x*scale-v.offsetX.tar,candidateOffset.y*scale-v.offsetY.tar);
						if(penalty<best) {best=penalty; offset={static_cast<float>(candidateOffset.x*scale),static_cast<float>(candidateOffset.y*scale)};}
					}
				}
				if(auxiliary && h.kind==EditHandleKind::Focus && focusPair.size()==2 && focusPairFits) offset=focusOffsets[h.id==focusPair[0].id?0:1];
				if (h.kind==EditHandleKind::Rotate || h.kind==EditHandleKind::Move) { v.offsetX.SetDirect(offset.x);v.offsetY.SetDirect(offset.y); } else { v.offsetX.SetTar(offset.x,.24); v.offsetY.SetTar(offset.y,.24); }
				if (h.kind==EditHandleKind::Center || h.kind==EditHandleKind::Focus || h.kind==EditHandleKind::Move) {
					const std::wstring resource=(auxiliary || h.kind==EditHandleKind::Move) ? L"barShapeMove" : h.kind==EditHandleKind::Focus ? L"barShapeAuxFoci" : L"barShapeAuxCenter";
					if(v.glyphResource!=resource) { if(v.glyphResource.empty()) v.glyph.InitializationFromResource(L"UI",resource); else v.glyph.TransitionToResource(L"UI",resource); v.glyphResource=resource; }
					const auto advanced=AdvanceSvgVisual(v.glyph,{dt,speed,static_cast<bool>(UiAnimationEnabled),false,true,true}); changed|=advanced.changed; active|=advanced.active;
				}
				step(v.offsetX); step(v.offsetY);
				v.position = {h.position.x+static_cast<float>(v.offsetX.val),h.position.y+static_cast<float>(v.offsetY.val)};
				next.visualHandles.push_back({h.id,h.kind,v.position});
				const bool pressed = pressedHandle == h.id, hovered = hoveredHandle == h.id;
				const double normal = h.kind == EditHandleKind::Center ? 8 : 12;
				v.centerDiameter.SetTar(normal + (pressed ? -2 : hovered ? 2 : 0), .12, std::nullopt, false, stateCurve);
				v.accent.SetTar(pressed ? .80 : hovered && h.kind != EditHandleKind::Scale ? .90 : 1.0, .12, std::nullopt, false, stateCurve);
				v.iconScale.SetTar(pressed ? .92 : hovered ? 1.08 : 1.0, .12, std::nullopt, false, stateCurve);
				v.bracketThickness.SetTar(hovered && !pressed ? 5.0 : 4.0, .12, std::nullopt, false, stateCurve);
			}
			for (auto& v : handles)
			{
				const auto opacityCurve = v->wanted ? UiCurveEnum::EaseOutCubic : UiCurveEnum::EaseInCubic;
				const auto scaleCurve = v->wanted ? UiCurveEnum::EaseOutBack : UiCurveEnum::EaseInCubic;
				v->opacity.SetTar(v->wanted ? 1.0 : 0.0, v->wanted ? .28 : .16, std::nullopt, false, {opacityCurve, opacityCurve, 0.0, false});
				v->scale.SetTar(v->wanted ? 1.0 : .75, v->wanted ? .28 : .16, std::nullopt, false, {scaleCurve, scaleCurve, 0.0, false});
				step(v->opacity);
				step(v->scale);
				step(v->centerDiameter);
				step(v->accent);
				step(v->iconScale);
				step(v->bracketThickness);
			}
			// 胶囊整体入场缩放时，两半中心和命中也使用相同的当前缩放。
			if(capsule)for(auto& v:handles)if(v->kind==EditHandleKind::Rotate||v->kind==EditHandleKind::Move) {
				const float offset=static_cast<float>((v->kind==EditHandleKind::Rotate?-10:10)*scale*v->scale.val);
				v->position={handleDock.x+offset*handleTangent.x,handleDock.y+offset*handleTangent.y};
				for(auto& h:next.visualHandles)if(h.id==v->id)h.position=v->position;
			}
			std::erase_if(handles, [](const auto& v)
			{
				return !v->wanted && v->opacity.IsSame() && v->opacity.val <= .000001;
			});
			if (!requestedVisible && !toolbarMotion.Visible() && editOpacity.IsSame() && handles.empty())
			{
				// 所有可见退场通道结束后释放会话，隐藏布局不再续帧。
				snapshot.reset();
				memberWanted.fill(false); dividerWanted.fill(false); memberBatch.Restart(0);
				for (unsigned id = 1; id<Count; ++id) { x[id].SetDirect(0); y[id].SetDirect(0); }
				for (size_t di = 0; di<dividers.size(); ++di) { dividerX[di].SetDirect(0); dividerY[di].SetDirect(0); }
				toolbarWidthValue.SetDirect(0); toolbarHeightValue.SetDirect(0);
				geometry = {};
				candidate = {};
				for(auto& panel:panels){panel.SetExternalState(false,0,0);panel.SetCandidate(PanelFrame{});}
				initialized = false;
				active = false;
				// 会话退场：块随之撤下（不可见不开计划）；下一次出现时整块。
				pipeline.RequireFull();
				PrepareVisualMembers();
				return true;
			}
			// 订阅者光照（UI3 唯一实现）：受光范围 = 可见面板整体（面板内按钮、色块、分隔线也有点光描边），表面局部像素；
			// 映射（编辑器包络）或总开关变化整块，否则只把“面板 ∩ 光照影响圆（旧 ∪ 新）”并入跟踪器。
			std::array<RECT,4> lit{};
			std::size_t litCount = 0;
			for (const auto& visual : panelVisualBounds)
				if (!EmptyRect(visual))
				{
					lit[litCount] = visual;
					OffsetRect(&lit[litCount++], -bounds.left, -bounds.top);
				}
			const auto lightChange = AdvanceSubscribedSurfaceLighting(subscribedLighting, renderer, lightingDomain, bounds,
				std::span<const RECT>(lit.data(), litCount), BarUiEdgeLightingEnabled);
			if (lightChange.full) pipeline.RequireFull();
			else if (!DirtyRegionTracker::IsEmpty(lightChange.damage))
			{
				RECT damage = lightChange.damage;
				OffsetRect(&damage, bounds.left, bounds.top);
				tracker.IncludeDamage({}, damage);
				lightingFact = true;
			}
			const std::array<D2D1_RECT_F,4> panelRects{next.toolbar,next.parameters,next.colors,next.picker};
			const std::array<bool,4> panelVisible{next.visible,next.sidesLayer,next.paletteLayer,next.pickerLayer};
			const std::array<bool,4> panelOpen{requestedVisible&&!snapshot->construction.active&&!snapshot->drawingPreview,openSides,openColor,openPicker};
			const std::array<double,4> panelGeometry{toolbarMotion.Geometry(),sidesMotion.Geometry(),paletteMotion.Geometry(),colorPicker.Geometry()};
			for(std::size_t i=0;i<panels.size();++i){
				const auto& r=panelRects[i];
				PanelFrame f;f.interaction.bounds={r.left,r.top,r.right,r.bottom};f.visible=panelVisible[i];
				// 复用窗口包络已取整的 8 DIP 外扩，避免再次从 FLOAT 命中矩形推导。
				const auto& visual=panelVisualBounds[i];
				f.visualBounds={static_cast<double>(visual.left-bounds.left),static_cast<double>(visual.top-bounds.top),
					static_cast<double>(visual.right-bounds.left),static_cast<double>(visual.bottom-bounds.top)};
				panels[i].SetExternalState(panelOpen[i],panelGeometry[i],next.panelOpacity[i]);panels[i].SetCandidate(f);
				next.panelFrames[i]=f;
			}
			candidate = std::move(next);
			initialized = true;
			PrepareVisualMembers();
			ClassifyFrame(changed || active);
			// 抬手后等待权威快照期间保持续帧，Commit被拒且无新快照时也能按500ms期限回落，不残留本地候选。
			active |= holdingLocal;
			return changed || active;
		}

		// 管线第 1–3 步（ui3-layers §7.1）：登记表准备 → 有成员损伤时标记分类键 → 只报推进事实交给 Classify。
		void ClassifyFrame(bool advanced)
		{
			preparedAttempt = visualRegistry.Prepare();
			preparedAttemptValid = true;
			pipeline.ResetKeepAlive();
			const bool registryDamage = preparedAttempt.HasDamage();
			if (registryDamage) tracker.MarkChanged(MembersDirtyKey);
			const bool lighting = std::exchange(lightingFact, false);
			// 推进而登记表无损伤、无光照损伤，才算只推进（编辑器全部可见成员都已登记）。
			const bool progressOnly = !registryDamage && !lighting;
			(void)pipeline.Classify({std::exchange(advanceFact, false) || advanced || registryDamage || tracker.HasPendingDamage(),
				false, lighting, false, progressOnly, DebugModeEnabled(), false});
		}

		// 无像素计划不光栅：命中几何与已提交不同时宿主须让块提交一次（命中在层表受理时提交）。
		// 位置变化都伴随像素损伤；这里比较不带像素的部分（快照、可交互性、按钮可用、面板可见）。
		bool HitLayoutChanged() const
		{
			const auto& a = candidate;
			const auto& b = presented;
			if (a.snapshot != b.snapshot || a.visible != b.visible || a.input != b.input || a.pickerInteractive != b.pickerInteractive
				|| a.paletteLayer != b.paletteLayer || a.sidesLayer != b.sidesLayer || a.pickerLayer != b.pickerLayer
				|| a.visualHandles.size() != b.visualHandles.size() || !EqualRect(&a.bounds, &b.bounds)) return true;
			for (std::size_t i = 0; i < a.buttons.size(); ++i)
				if (a.buttons[i].visible != b.buttons[i].visible || a.buttons[i].enabled != b.buttons[i].enabled
					|| std::memcmp(&a.buttons[i].boundsDip, &b.buttons[i].boundsDip, sizeof(D2D1_RECT_F)) != 0) return true;
			for (std::size_t i = 0; i < a.panelFrames.size(); ++i)
				if (a.panelFrames[i].visible != b.panelFrames[i].visible) return true;
			return false;
		}

		COLORREF EditorAccent() const
		{
			return MixUiColor(GetThemeColor(ThemeModeEnum::Dark, ThemeColorEnum::Accent),
				GetThemeColor(ThemeModeEnum::Light, ThemeColorEnum::Accent), appliedLightWeight);
		}
		static RECT AroundPoint(double x, double y, double radius)
		{
			return {static_cast<LONG>(std::floor(x-radius)), static_cast<LONG>(std::floor(y-radius)),
				static_cast<LONG>(std::ceil(x+radius)), static_cast<LONG>(std::ceil(y+radius))};
		}
		// 面板成员：局部像素（DIP×scale）套面板位姿后得屏幕像素，与 Draw 的面板变换一致；外扩 1 像素吸收取整。
		RECT MapPanelVisual(unsigned panel, const RECT& r) const
		{
			const auto& pose = candidate.poses[panel];
			const double ox = bounds.left+pose.x*scale, oy = bounds.top+pose.y*scale;
			return {static_cast<LONG>(std::floor(ox+r.left*pose.scale))-1, static_cast<LONG>(std::floor(oy+r.top*pose.scale))-1,
				static_cast<LONG>(std::ceil(ox+r.right*pose.scale))+1, static_cast<LONG>(std::ceil(oy+r.bottom*pose.scale))+1};
		}
		// 与 Draw 相同的按钮绘制集合及所在面板。
		template<class F> void ForEachDrawnButton(F&& f)
		{
			for (unsigned id : ToolbarItems) if (id) f(id, 0u);
			for (unsigned id = Sides; id<Swatch; ++id) f(id, 1u);
			for (unsigned id = Swatch; id<Tone; ++id) f(id, 2u);
			f(Custom, 2u);
			f(PaletteClose, 2u);
		}

		// 准备阶段（推进末尾、绘制之前）：原先在 Draw 中改写视觉对象的字段前移到这里，Draw 只读；
		// 同时维护成员登记：固定成员首次登记一次，手柄按 id 懒登记、按存活集合退休。
		void PrepareVisualMembers()
		{
			if (!visualsRegistered) { RegisterVisuals(); visualsRegistered = true; }
			std::erase_if(handleVisualEntries, [&](const auto& entry)
			{
				const bool alive = std::any_of(handles.begin(), handles.end(), [&](const auto& v) { return v->id == entry.first; });
				if (!alive) visualRegistry.Remove(entry.second);
				return !alive;
			});
			for (const auto& v : handles)
				if (std::none_of(handleVisualEntries.begin(), handleVisualEntries.end(), [&](const auto& entry) { return entry.first == v->id; }))
					handleVisualEntries.push_back({v->id, visualRegistry.Add(visualChrome, MakeHandleVisualSampler(v->id), "shape.handle"+std::to_string(v->id))});
			if (!candidate.visible || !snapshot || !snapshot->object) return;
			// 按钮继承坐标：DrawButtonVisual 内以同值重写（同几何面板 PrepareVisuals），采样读到本帧绘制值。
			ForEachDrawnButton([&](unsigned id, unsigned)
			{
				auto& p = *buttons[id];
				if (!p.hide) (void)PrepareButtonVisualInheritance(p, UiInheritClass(p.button.inhX, p.button.inhY));
			});
			for (auto& d : dividers) (void)PrepareButtonVisualInheritance(*d, UiInheritClass(d->button.inhX, d->button.inhY));
			// 色板色块：原 DrawButton 自绘内容中的写入（Custom 只留描边圆环，填充由核心圆另画）。
			const auto placeSwatch = [&](unsigned id)
			{
				auto& surface = swatchSurfaces[id == Custom ? 11 : id-Swatch];
				const auto& button = buttons[id]->button;
				PlaceShape(surface, button.inhX, button.inhY, 30, 30);
				surface.frame->SetDirect(GetThemeColor(ThemeColorEnum::SwatchFrame));
				if (id == Custom) { surface.fill.reset(); surface.rw->SetDirect(15); surface.rh->SetDirect(15); }
				else
				{
					if (!surface.fill) surface.fill.emplace(0);
					surface.fill->SetDirect(GetPresetColor(static_cast<BarThemePresetColorEnum>(id-Swatch)));
				}
			};
			for (unsigned id = Swatch; id<Tone; ++id) placeSwatch(id);
			placeSwatch(Custom);
			if (snapshot->drawingPreview) return;
			const auto accent = EditorAccent();
			const auto darkFill = MixUiColor(GetThemeColor(ThemeModeEnum::Dark, ThemeColorEnum::Surface), GetThemeColor(ThemeModeEnum::Dark, ThemeColorEnum::TextPrimary), .20);
			const bool capsule = std::any_of(handles.begin(), handles.end(), [](const auto& h) { return h->kind == EditHandleKind::Rotate; });
			for (const auto& h : handles)
			{
				const bool rotate = h->kind == EditHandleKind::Rotate;
				const FLOAT cx = static_cast<FLOAT>(snapshot->canvasOriginX+h->position.x-bounds.left), cy = static_cast<FLOAT>(snapshot->canvasOriginY+h->position.y-bounds.top);
				if (capsule && (rotate || h->kind == EditHandleKind::Move))
				{
					// 原 drawCapsule 中旋转柄底板与两枚图标的写入。
					const auto fill = MixUiColor(darkFill, RGB(255, 255, 255), appliedLightWeight);
					if (rotate) PlaceShape(buttons[Rotate]->button, cx/scale-10, cy/scale-10, 20, 20);
					auto& icon = rotate ? buttons[Rotate]->icon : h->glyph; const double d = 16*h->iconScale.val*h->scale.val; const auto color = MixUiColor(fill, accent, h->accent.val);
					icon.w.SetDirect(d); icon.h.SetDirect(d); icon.pct.SetDirect(1); if (icon.color1) icon.color1->SetDirect(color); if (icon.color2) icon.color2->SetDirect(color);
					icon.UpInh({cx/scale-d/2, cy/scale-d/2});
					continue;
				}
				const bool movePoint = h->kind == EditHandleKind::Center || h->kind == EditHandleKind::Focus || h->kind == EditHandleKind::Move;
				if (!movePoint || h->opacity.val <= .000001) continue;
				// DrawSliderThumb 对图标的写入（UI3 共用函数）：按其公式同值预写，绘制时的重写不改变状态。
				const FLOAT outer = static_cast<FLOAT>(20 * scale * h->scale.val);
				if (outer <= 0.0F || appliedContentOpacity * h->opacity.val <= 0.0) continue;
				const COLORREF outerFill = MixUiColor(darkFill, RGB(255, 255, 255), ThemeMaterial::ClampWeight(appliedLightWeight));
				const COLORREF iconColor = MixUiColor(outerFill, accent, ThemeMaterial::ClampWeight(h->accent.val));
				const double diameter = 16.0 * (h->iconScale.val * h->scale.val);
				h->glyph.w.SetDirect(diameter); h->glyph.h.SetDirect(diameter); h->glyph.pct.SetDirect(1.0);
				if (h->glyph.color1) h->glyph.color1->SetDirect(iconColor);
				if (h->glyph.color2) h->glyph.color2->SetDirect(iconColor);
				h->glyph.UpInh({cx / scale - diameter / 2.0, cy / scale - diameter / 2.0});
			}
		}

		// 普通圆柄与 Scale 角标柄：与 Draw 的手柄循环同条件；包络与状态都取屏幕像素。
		VisualSampler MakeHandleVisualSampler(std::uint32_t id)
		{
			return [this, id](VisualSample& out)
			{
				const auto found = std::find_if(handles.begin(), handles.end(), [id](const auto& v) { return v->id == id; });
				if (found == handles.end()) return;
				const auto& v = **found;
				if (v.opacity.val <= .000001) return;
				const double x = snapshot->canvasOriginX+v.position.x, y = snapshot->canvasOriginY+v.position.y;
				auto& s = out.state;
				s.Int(static_cast<int>(v.kind)); s.Real(x); s.Real(y);
				if (v.kind == EditHandleKind::Scale)
				{
					const auto visual = ResolveEditorFrame(*snapshot, RECT{}, scale);
					auto inverse = visual.transform;
					if (!inverse.Invert()) return;
					const auto local = inverse.TransformPoint({static_cast<FLOAT>(x), static_cast<FLOAT>(y)});
					const auto& rect = visual.rounded.rect;
					const bool left = local.x < (rect.left + rect.right) / 2, top = local.y < (rect.top + rect.bottom) / 2;
					const FLOAT radius = (std::min)({visual.rounded.radiusX, (rect.right-rect.left)/2, (rect.bottom-rect.top)/2});
					const FLOAT arm = radius + static_cast<FLOAT>(12 * scale);
					const auto m = D2D1::Matrix3x2F(left ? 1.f : -1.f, 0, 0, top ? 1.f : -1.f, left ? rect.left : rect.right, top ? rect.top : rect.bottom) * visual.transform;
					RECT box{};
					for (const auto point : {D2D1_POINT_2F{0, 0}, D2D1_POINT_2F{arm, 0}, D2D1_POINT_2F{0, arm}, D2D1_POINT_2F{arm, arm}})
					{
						const auto p = m.TransformPoint(point);
						const RECT one = AroundPoint(p.x, p.y, v.bracketThickness.val * scale + 2);
						if (!out.visible) { out.visible = true; box = one; } else UnionRect(&box, &box, &one);
					}
					out.bounds = box;
					s.Real(m._11); s.Real(m._12); s.Real(m._21); s.Real(m._22); s.Real(m._31); s.Real(m._32);
					s.Real(radius); s.Real(v.bracketThickness.val); s.Real(v.accent.val);
					return;
				}
				// 胶囊存在时旋转柄与移动柄由胶囊成员绘制。
				const bool capsule = std::any_of(handles.begin(), handles.end(), [](const auto& h) { return h->kind == EditHandleKind::Rotate; });
				if (capsule && (v.kind == EditHandleKind::Rotate || v.kind == EditHandleKind::Move)) return;
				const double outer = 20 * scale * v.scale.val, opacity = appliedContentOpacity * v.opacity.val;
				if (!(outer > 0) || !(opacity > 0)) return;
				const bool movePoint = v.kind == EditHandleKind::Center || v.kind == EditHandleKind::Focus || v.kind == EditHandleKind::Move;
				out.visible = true;
				out.bounds = AroundPoint(x, y, (std::max)(outer / 2, movePoint ? v.glyph.w.val * scale * .7072 : 0.) + 2);
				s.Real(outer); s.Real(movePoint ? 0. : v.centerDiameter.val * scale * v.scale.val); s.Real(v.accent.val); s.Real(opacity);
				s.Real(v.iconScale.val); s.Real(v.scale.val);
				if (movePoint) WriteVisualState(s, v.glyph, false);
			};
		}

		// 成员全表（e0 E-R5）：根组 → 只读预览以外的编辑外观组 → 四个面板组；登记一次，采样器按 Draw 的可见条件取值。
		void RegisterVisuals()
		{
			auto& registry = visualRegistry;
			const std::function<double()> zoom = [this] { return scale; };
			const auto root = registry.AddGroup([this](VisualGroupSample& out)
			{
				out.visible = candidate.visible && snapshot && snapshot->object; if (!out.visible) return;
				auto& s = out.state;
				s.Real(scale); s.Real(appliedContentOpacity); s.Real(appliedLightWeight); s.Real(appliedSurfaceOpacity); s.Real(editOpacity.val);
				s.Color(EditorAccent()); s.Color(GetThemeColor(ThemeColorEnum::TextPrimary)); s.Color(GetThemeColor(ThemeColorEnum::SwatchFrame));
				s.Bool(static_cast<bool>(BarUiEdgeLightingEnabled));
			});
			// 构造中的只读预览（drawingPreview）只画等腰提示，其余成员都挂在此组下。
			visualChrome = registry.AddGroup([this](VisualGroupSample& out) { out.visible = snapshot && !snapshot->drawingPreview; }, root);
			(void)registry.Add(root, [this](VisualSample& out)
			{
				const auto& object = *snapshot->object;
				if (!object.construction || object.construction->tool.preset != PresetKind::Triangle || object.construction->tool.constraint != PlanarConstraint::Isosceles) return;
				std::array<Vec2,3> points{}; unsigned count = 0;
				for (const auto& h : snapshot->handles) if (h.kind == EditHandleKind::Vertex && count<3) points[count++] = h.position;
				if (count != 3 || !(.90*appliedContentOpacity*editOpacity.val > 0)) return;
				const auto apex = object.construction->tool.constraintVertex%3;
				// 两条斜杠以腰中点为中心：偏移 2.5、半长 3√2、半线宽 0.75（DIP），再外扩抗锯齿。
				const double radius = (2.5+3*std::sqrt(2.)+.75)*scale+2;
				for (unsigned i = 0; i<3; ++i) if (i != apex)
				{
					if (std::hypot(points[i].x-points[apex].x, points[i].y-points[apex].y)<1) continue;
					const RECT leg = AroundPoint(snapshot->canvasOriginX+(points[i].x+points[apex].x)/2., snapshot->canvasOriginY+(points[i].y+points[apex].y)/2., radius);
					if (!out.visible) { out.visible = true; out.bounds = leg; } else UnionRect(&out.bounds, &out.bounds, &leg);
				}
				if (!out.visible) return;
				out.state.UInt(apex);
				for (const auto& p : points) { out.state.Real(snapshot->canvasOriginX+p.x); out.state.Real(snapshot->canvasOriginY+p.y); }
			}, "shape.isoscelesHint");
			(void)registry.Add(visualChrome, [this](VisualSample& out)
			{
				const auto preset = EditorPreset(*snapshot->object);
				if (!snapshot->frameRect.valid || !ShowEditorFrame(preset)) return;
				// 零原点求外框：平移即屏幕坐标（Draw 用块局部坐标，只差块原点）。
				const auto visual = ResolveEditorFrame(*snapshot, RECT{}, scale);
				const auto& r = visual.rounded.rect;
				const double pad = (std::max)(static_cast<double>(visual.thickness), 4*scale)+2;
				for (const auto corner : {D2D1_POINT_2F{r.left, r.top}, D2D1_POINT_2F{r.right, r.top}, D2D1_POINT_2F{r.right, r.bottom}, D2D1_POINT_2F{r.left, r.bottom}})
				{
					const auto p = visual.transform.TransformPoint(corner);
					const RECT one = AroundPoint(p.x, p.y, pad);
					if (!out.visible) { out.visible = true; out.bounds = one; } else UnionRect(&out.bounds, &out.bounds, &one);
				}
				const bool brackets = (preset == PresetKind::Rectangle || preset == PresetKind::RoundedRectangle)
					&& std::none_of(snapshot->handles.begin(), snapshot->handles.end(), [](const auto& h) { return h.kind == EditHandleKind::Scale; });
				auto& s = out.state;
				for (const FLOAT value : {visual.transform._11, visual.transform._12, visual.transform._21, visual.transform._22, visual.transform._31, visual.transform._32,
					r.left, r.top, r.right, r.bottom, visual.rounded.radiusX, visual.rounded.radiusY, visual.thickness}) s.Real(value);
				s.Bool(brackets);
			}, "shape.frame");
			(void)registry.Add(visualChrome, [this](VisualSample& out)
			{
				if (!snapshot->frameRect.valid) return;
				const auto rotates = std::count_if(snapshot->handles.begin(), snapshot->handles.end(), [](const auto& h) { return h.kind == EditHandleKind::Rotate; });
				if (!rotates) return;
				const double ax = snapshot->canvasOriginX+handleEdge.x, ay = snapshot->canvasOriginY+handleEdge.y;
				const double bx = snapshot->canvasOriginX+handleDock.x, by = snapshot->canvasOriginY+handleDock.y, pad = .75*scale+2;
				out.visible = true;
				out.bounds = {static_cast<LONG>(std::floor((std::min)(ax, bx)-pad)), static_cast<LONG>(std::floor((std::min)(ay, by)-pad)),
					static_cast<LONG>(std::ceil((std::max)(ax, bx)+pad)), static_cast<LONG>(std::ceil((std::max)(ay, by)+pad))};
				out.state.Real(ax); out.state.Real(ay); out.state.Real(bx); out.state.Real(by); out.state.UInt(static_cast<std::uint64_t>(rotates));
			}, "shape.connector");
			(void)registry.Add(visualChrome, [this](VisualSample& out)
			{
				const auto rotate = std::find_if(handles.begin(), handles.end(), [](const auto& h) { return h->kind == EditHandleKind::Rotate; });
				if (rotate == handles.end()) return;
				const auto& v = **rotate;
				const double dockX = snapshot->canvasOriginX+handleDock.x, dockY = snapshot->canvasOriginY+handleDock.y;
				out.visible = true; out.bounds = AroundPoint(dockX, dockY, 20*scale*v.scale.val+2);
				auto& s = out.state;
				s.Real(dockX); s.Real(dockY); s.Real(handleTangent.x); s.Real(handleTangent.y); s.Real(v.scale.val); s.Real(v.opacity.val);
				for (const auto& h : handles) if (h->kind == EditHandleKind::Rotate || h->kind == EditHandleKind::Move)
				{
					const auto& icon = h->kind == EditHandleKind::Rotate ? buttons[Rotate]->icon : h->glyph;
					const double x = snapshot->canvasOriginX+h->position.x, y = snapshot->canvasOriginY+h->position.y;
					const RECT glyph = AroundPoint(x, y, icon.w.val*scale*.7072+2);
					UnionRect(&out.bounds, &out.bounds, &glyph);
					s.Int(static_cast<int>(h->kind)); s.Real(x); s.Real(y); WriteVisualState(s, icon, false);
				}
			}, "shape.capsule");
			std::array<VisualGroupId, 4> panelGroups{};
			for (unsigned p = 0; p<panelGroups.size(); ++p)
				panelGroups[p] = registry.AddGroup([this, p](VisualGroupSample& out)
				{
					out.visible = panels[p].Opacity() > .000001; if (!out.visible) return;
					const auto& pose = candidate.poses[p];
					auto& s = out.state;
					s.Real(panels[p].Opacity()); s.Real(pose.scale); s.Real(bounds.left+pose.x*scale); s.Real(bounds.top+pose.y*scale); s.Real(candidate.fontTargetScales[p]);
				}, visualChrome);
			const auto context = [this, zoom](unsigned p, std::function<void(VisualStateWriter&)> extra)
			{
				return VisualSamplerContext{zoom, [this, p](const RECT& r) { return MapPanelVisual(p, r); }, std::move(extra)};
			};
			(void)registry.Add(panelGroups[0], MakeVisualSampler(toolbar, context(0, {})), "shape.toolbar");
			(void)registry.Add(panelGroups[1], MakeVisualSampler(sidesPanel, context(1, {})), "shape.sidesPanel");
			(void)registry.Add(panelGroups[2], MakeVisualSampler(palettePanel, context(2, {})), "shape.palettePanel");
			(void)registry.Add(panelGroups[3], colorPicker.MakeVisualSampler(context(3, {})), "shape.picker");
			for (size_t di = 0; di<dividers.size(); ++di)
			{
				// 分隔线画在按样式栏宽高裁剪的透明度层内：裁剪输入作附加状态，包络取未裁剪（保守）。
				auto inner = MakeButtonVisualSampler(*dividers[di], context(0, [this](VisualStateWriter& s)
				{
					s.Real(toolbarWidthValue.val); s.Real(toolbarWidthValue.tar); s.Real(toolbarHeightValue.val); s.Real(toolbarHeightValue.tar);
				}));
				(void)registry.Add(panelGroups[0], [this, di, inner = std::move(inner)](VisualSample& out)
				{
					if (dividers[di]->button.pct.val > .000001) inner(out);
				}, "shape.divider"+std::to_string(di));
			}
			ForEachDrawnButton([&](unsigned id, unsigned p)
			{
				auto inner = MakeButtonVisualSampler(*buttons[id], context(p, {}));
				(void)registry.Add(panelGroups[p], [this, id, p, inner = std::move(inner)](VisualSample& out)
				{
					auto& b = *buttons[id];
					if (!b.hide) inner(out);
					// 自绘内容（色块、取色入口、粗细胶囊）与三角模式圆点都画在按钮底板矩形内：以底板几何贡献可见性与包络，
					// 并采样其输入（同几何面板粗细胶囊先例）。圆点在按钮绘制之外画，不看 hide。
					const bool badge = (id >= Swatch && id<Tone) || id == Custom;
					const bool content = !b.hide && (badge || ((id == Color || (id >= Thickness && id<Sides)) && b.name.pct.val > 0));
					const bool dots = id == TriangleMode+1 && memberWanted[id] && snapshot->object->construction;
					if (content || dots)
					{
						RECT rect = RenderingAttribute::GetWeigetRect(b.button, scale);
						Inkeys::UI::UI3::Detail::GrowForPress(rect, b.pressScale.val);
						rect = MapPanelVisual(p, rect);
						if (!out.visible) { out.visible = true; out.bounds = rect; out.state.Real(scale); }
						else UnionRect(&out.bounds, &out.bounds, &rect);
						auto& s = out.state;
						s.Bool(content); s.Bool(dots); s.Real(b.pressScale.val); WriteVisualState(s, b.button);
						if (content) { s.Real(b.name.pct.val); s.Color(b.name.color.val); }
						if (content && id >= Thickness && id<Sides) s.Real(widths[id-Thickness]);
						if (content && (id == Color || id == Custom)) s.Color(candidate.pickerColor);
						if (content && badge) { WriteVisualState(s, swatchSurfaces[id == Custom ? 11 : id-Swatch]); if (id == Custom) WriteVisualState(s, colorWheel); }
						if (dots)
						{
							const auto& tool = snapshot->object->construction->tool;
							s.UInt(tool.constraint == PlanarConstraint::Isosceles ? tool.constraintVertex%3 : 3);
						}
					}
					// 样式栏退场成员先画、可见成员后画，绘制先后随 memberWanted 变化。
					if (out.visible) out.state.Bool(memberWanted[id]);
				}, "shape.button"+std::to_string(id));
			});
		}

		// 内容画入宿主交来的设备上下文（即所绑定帧目标的上下文）。
		void DrawButton(unsigned id, ID2D1DeviceContext* context)
		{
			auto& p = *buttons[id];
			if (p.hide) return;
			ButtonDrawOptions options;
			const bool badge = (id >= Swatch && id<Tone) || id == Custom;
			if (id == Color || badge || (id >= Thickness && id<Sides))
			{
				auto drawContent = [&, id](UIRendering& r, ID2D1DeviceContext* dc, ButtonClass& button, const ButtonVisualInheritance& inh)
				{
					const double z = scale;
					const FLOAT cx = static_cast<FLOAT>((inh.button.x+button.button.w.val/2)*z), cy = static_cast<FLOAT>((inh.button.y+button.button.h.val/2)*z);
					const double content = EditorPanel(id) ? 1 : appliedContentOpacity;
					if (id >= Thickness && id<Sides)
					{
						const FLOAT diameter = static_cast<FLOAT>(24*z), width = (std::min)(diameter, (std::max)(1.f, widths[id-Thickness]));
						if (auto* brush = r.ContentSolidBrush(button.name.color.val, button.name.pct.val*content))
						{
							D2D1_MATRIX_3X2_F transform; dc->GetTransform(&transform);
							dc->SetTransform(D2D1::Matrix3x2F::Rotation(-45, {cx, cy})*transform);
							dc->FillRoundedRectangle(D2D1::RoundedRect({cx-diameter/2, cy-width/2, cx+diameter/2, cy+width/2}, width/2, width/2), brush);
							dc->SetTransform(transform);
						}
					}
					else if (id == Color)
					{
						// 取色拖动只消费本地反馈色，当前对象仍只在松手时提交一次SetStyle。
						const auto rgb = candidate.pickerColor;
						const auto rect = D2D1::RoundedRect({cx-static_cast<FLOAT>(10*z), cy-static_cast<FLOAT>(10*z), cx+static_cast<FLOAT>(10*z), cy+static_cast<FLOAT>(10*z)}, static_cast<FLOAT>(4*z), static_cast<FLOAT>(4*z));
						// 共享画刷逐次消费，后取的描边色不能覆盖先前的填充色。
						if (auto* fill = r.ContentSolidBrush(rgb, button.name.pct.val*content)) dc->FillRoundedRectangle(rect, fill);
						if (auto* frame = r.ContentSolidBrush(GetThemeColor(ThemeColorEnum::SwatchFrame), .18*button.name.pct.val*content)) dc->DrawRoundedRectangle(rect, frame, static_cast<FLOAT>(z));
					}
					else
					{
						const unsigned index = id == Custom ? 11 : id-Swatch;
						auto& surface = swatchSurfaces[index];
						// 色块的位置、描边、填充与圆角已在准备阶段（PrepareVisualMembers）写好，绘制只读。
						if (id == Custom)
						{
							r.Png(dc, colorWheel, {inh.button.x, inh.button.y});
							r.Shape(dc, surface, {surface.inhX, surface.inhY});
							const D2D1_ELLIPSE core{{cx, cy}, static_cast<FLOAT>(10*z), static_cast<FLOAT>(10*z)};
							if (auto* fill = r.ContentSolidBrush(candidate.pickerColor, 1)) dc->FillEllipse(core, fill);
							if (auto* frame = r.ContentSolidBrush(GetThemeColor(ThemeColorEnum::SwatchFrame), .18)) dc->DrawEllipse(core, frame, static_cast<FLOAT>(z));
						}
						else r.Shape(dc, surface, {surface.inhX, surface.inhY});
					}
					return true;
				};
				// 色面在反馈之下，选中对勾由共享按钮绘制，始终在最上层。
				if (badge) options.underlay = drawContent;
				else options.content = drawContent;
			}
			if (id == Color) options.drawIcon = false;
			DrawButtonVisual(renderer, context, p, {p.button.inhX, p.button.inhY}, options);
		}

		ID2D1PathGeometry* BracketGeometry(ID2D1Factory* factory, FLOAT radius)
		{
			if (bracketGeometry && bracketRadius == radius && bracketScale == scale) return bracketGeometry.Get();
			bracketGeometry.Reset();
			Microsoft::WRL::ComPtr<ID2D1PathGeometry> path;
			Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
			if (FAILED(factory->CreatePathGeometry(&path))) return nullptr;
			++bracketGeometryCreations;
			if (FAILED(path->Open(&sink))) return nullptr;
			// 缓存左上角标准L，其他角只做镜像/平移；线宽由DrawGeometry独立消费，无须重建路径。
			const FLOAT arm = radius + static_cast<FLOAT>(12 * scale);
			sink->BeginFigure({arm, 0}, D2D1_FIGURE_BEGIN_HOLLOW);
			sink->AddLine({radius, 0});
			sink->AddArc(D2D1::ArcSegment({0, radius}, {radius, radius}, 0,
				D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
			sink->AddLine({0, arm});
			sink->EndFigure(D2D1_FIGURE_END_OPEN);
			if (FAILED(sink->Close())) return nullptr;
			bracketGeometry = std::move(path); bracketRadius = radius; bracketScale = scale;
			return bracketGeometry.Get();
		}

		void Draw(ID2D1DeviceContext* dc)
		{
			if (!candidate.visible) return;
			if (!dc) return;
			auto* factory = renderer.ContextFactory(dc);
			if (geometryFactory.Get() != factory)
			{
				bracketGeometry.Reset();
				connectorStyle.Reset();
				geometryFactory = factory;
			}
			renderer.SetFrameEdgeLightingAllowed(BarUiEdgeLightingEnabled);
			renderer.SetFrameZoom(scale);
			// 每帧重置字号目标变换；仍用立即落定上下文（不引入修正动画与续帧），各层绘制前再设展开态目标。
			renderer.BeginFontFrame(std::chrono::steady_clock::now(), {0.0, 1.0, false, true}, scale);
			const auto& object = *snapshot->object;
			const auto accent = MixUiColor(GetThemeColor(ThemeModeEnum::Dark, ThemeColorEnum::Accent),
				GetThemeColor(ThemeModeEnum::Light, ThemeColorEnum::Accent), appliedLightWeight);
			// 两腰提示仅属于编辑层，不进入文档和导出几何。
			if (object.construction && object.construction->tool.preset == PresetKind::Triangle && object.construction->tool.constraint == PlanarConstraint::Isosceles)
			{
				std::array<Vec2,3> points{}; unsigned count=0;
				for (const auto& h : snapshot->handles) if (h.kind == EditHandleKind::Vertex && count<3) points[count++]=h.position;
				if (count==3) if (auto* brush=renderer.ContentSolidBrush(accent,.90*appliedContentOpacity*editOpacity.val)) {
					const auto apex=object.construction->tool.constraintVertex%3;
					for (unsigned i=0;i<3;++i) if (i!=apex) {
						const double dx=points[i].x-points[apex].x,dy=points[i].y-points[apex].y,length=std::hypot(dx,dy); if(length<1) continue;
						const double tx=dx/length,ty=dy/length,cx=snapshot->canvasOriginX+(points[i].x+points[apex].x)/2-bounds.left,cy=snapshot->canvasOriginY+(points[i].y+points[apex].y)/2-bounds.top;
						// 两条固定屏幕尺度的斜杠只属于编辑提示，随边方向旋转。
						for(double shift:{-2.5,2.5}) { const double x=cx+shift*scale*tx,y=cy+shift*scale*ty,sx=(tx-(i==(apex+1)%3?1:-1)*ty)*3*scale,sy=(ty+(i==(apex+1)%3?1:-1)*tx)*3*scale;
							dc->DrawLine({static_cast<FLOAT>(x-sx),static_cast<FLOAT>(y-sy)},{static_cast<FLOAT>(x+sx),static_cast<FLOAT>(y+sy)},brush,static_cast<FLOAT>(1.5*scale),connectorStyle.Get()); }
					}
				}
			}
			if(snapshot->drawingPreview) return;

			const double frameOpacity = .90 * appliedContentOpacity * editOpacity.val;
			if (!connectorStyle)
			{
				D2D1_STROKE_STYLE_PROPERTIES properties{};
				properties.startCap = properties.endCap = D2D1_CAP_STYLE_ROUND;
				properties.lineJoin = D2D1_LINE_JOIN_ROUND;
				properties.miterLimit = 10;
				(void) geometryFactory->CreateStrokeStyle(properties, nullptr, 0, &connectorStyle);
			}
			// 外框、连接线与角标统一合成，重叠描边不重复增加内容alpha。
			renderer.PushPanelOpacity(dc, {0, 0, static_cast<FLOAT>(bounds.right-bounds.left), static_cast<FLOAT>(bounds.bottom-bounds.top)}, frameOpacity);
			if (snapshot->frameRect.valid)
			{
				if (ShowEditorFrame(EditorPreset(object)))
				{
					const auto visual = ResolveEditorFrame(*snapshot, bounds, scale);
					D2D1_MATRIX_3X2_F original;
					dc->GetTransform(&original);
					dc->SetTransform(visual.transform * original);
					if (auto* brush = renderer.ContentSolidBrush(accent, 1.0)) dc->DrawRoundedRectangle(visual.rounded, brush, visual.thickness);
					// 没有整体缩放柄时，仅四角可直接拖动的矩形类补相同角标；椭圆等不支持四角拖动的图形只画外框。
					const auto framePreset=EditorPreset(object);
					if((framePreset==PresetKind::Rectangle||framePreset==PresetKind::RoundedRectangle)&&!std::any_of(snapshot->handles.begin(),snapshot->handles.end(),[](const auto& h){return h.kind==EditHandleKind::Scale;})) {
						const auto& r=visual.rounded.rect; const FLOAT radius=(std::min)({visual.rounded.radiusX,(r.right-r.left)/2,(r.bottom-r.top)/2});
						if(auto* path=BracketGeometry(factory,radius)) for(unsigned i=0;i<4;++i) {
							const bool left=i==0||i==3,top=i<2; dc->SetTransform(D2D1::Matrix3x2F(left?1.f:-1.f,0,0,top?1.f:-1.f,left?r.left:r.right,top?r.top:r.bottom)*visual.transform*original);
							if(auto* brush=renderer.ContentSolidBrush(accent,1))dc->DrawGeometry(path,brush,static_cast<FLOAT>(4*scale),connectorStyle.Get());
						}
					}
					dc->SetTransform(original);
				}
				for (const auto& h : snapshot->handles) if (h.kind == EditHandleKind::Rotate)
				{
					const auto top = handleEdge;
					const D2D1_POINT_2F start{static_cast<FLOAT>(snapshot->canvasOriginX + top.x - bounds.left),
						static_cast<FLOAT>(snapshot->canvasOriginY + top.y - bounds.top)};
					const D2D1_POINT_2F end{static_cast<FLOAT>(snapshot->canvasOriginX + handleDock.x - bounds.left), static_cast<FLOAT>(snapshot->canvasOriginY + handleDock.y - bounds.top)};
					if (auto* brush = renderer.ContentSolidBrush(accent, 1.0)) dc->DrawLine(start, end, brush, static_cast<FLOAT>(1.5 * scale), connectorStyle.Get());
				}
			}
			const auto rotateHandle=std::find_if(handles.begin(),handles.end(),[](const auto& h){return h->kind==EditHandleKind::Rotate;});
			const auto drawCapsule = [&] {
				if(rotateHandle==handles.end())return;const auto& v=**rotateHandle;
				D2D1_MATRIX_3X2_F original;dc->GetTransform(&original);
				const FLOAT x=static_cast<FLOAT>(snapshot->canvasOriginX+handleDock.x-bounds.left),y=static_cast<FLOAT>(snapshot->canvasOriginY+handleDock.y-bounds.top),r=static_cast<FLOAT>(10*scale*v.scale.val),half=static_cast<FLOAT>(10*scale*v.scale.val);
				// 与普通圆柄复用相同材质公式，独立于外框透明层，不叠加青色边框。
				const auto darkFill=MixUiColor(GetThemeColor(ThemeModeEnum::Dark,ThemeColorEnum::Surface),GetThemeColor(ThemeModeEnum::Dark,ThemeColorEnum::TextPrimary),.20);
				const auto fill=MixUiColor(darkFill,RGB(255,255,255),appliedLightWeight);
				const auto darkFrame=MixUiColor(darkFill,GetThemeColor(ThemeModeEnum::Dark,ThemeColorEnum::TextPrimary),.12);
				const auto lightFrame=MixUiColor(GetThemeColor(ThemeModeEnum::Light,ThemeColorEnum::Surface),GetThemeColor(ThemeModeEnum::Light,ThemeColorEnum::TextPrimary),ThemeMaterial::LightSliderThumbBorderOpacity);
				renderer.PushPanelOpacity(dc,{0,0,static_cast<FLOAT>(bounds.right-bounds.left),static_cast<FLOAT>(bounds.bottom-bounds.top)},appliedContentOpacity*v.opacity.val);
				dc->SetTransform(D2D1::Matrix3x2F(handleTangent.x,handleTangent.y,-handleTangent.y,handleTangent.x,x,y)*original);
				if(auto* brush=renderer.ContentSolidBrush(MixUiColor(darkFrame,lightFrame,appliedLightWeight),1))dc->FillRoundedRectangle(D2D1::RoundedRect({-half-r,-r,half+r,r},r,r),brush);
				const FLOAT inner=(std::max)(0.f,r-static_cast<FLOAT>(scale));
				if(auto* brush=renderer.ContentSolidBrush(fill,1))dc->FillRoundedRectangle(D2D1::RoundedRect({-half-inner,-inner,half+inner,inner},inner,inner),brush);
				dc->SetTransform(original);
				for(const auto& h:handles)if(h->kind==EditHandleKind::Rotate||h->kind==EditHandleKind::Move) {
					const bool rotate=h->kind==EditHandleKind::Rotate;const FLOAT cx=static_cast<FLOAT>(snapshot->canvasOriginX+h->position.x-bounds.left),cy=static_cast<FLOAT>(snapshot->canvasOriginY+h->position.y-bounds.top);
					// 图标尺寸、颜色与继承坐标已在准备阶段写好（PrepareVisualMembers），绘制只读。
					auto& icon=rotate?buttons[Rotate]->icon:h->glyph;
					dc->SetTransform(D2D1::Matrix3x2F::Translation(-cx,-cy)*D2D1::Matrix3x2F(handleTangent.x,handleTangent.y,-handleTangent.y,handleTangent.x,cx,cy)*original);
					renderer.Svg(dc,icon,UiInheritClass(icon.inhX,icon.inhY));
				}
				dc->SetTransform(original);dc->PopLayer();
			};
			// 外框角点先画，专属点覆盖其上，整体移动中心点最后画。
			for (int layer = 0; layer < 3; ++layer)
			{
				if (layer == 1) {dc->PopLayer();drawCapsule();}
				for (const auto& v : handles)
				{
					const int rank = v->kind == EditHandleKind::Scale ? 0 : v->kind == EditHandleKind::Center ? 2 : 1;
					if (rank != layer || v->opacity.val <= .000001) continue;
					const D2D1_POINT_2F center{static_cast<FLOAT>(snapshot->canvasOriginX + v->position.x - bounds.left),
						static_cast<FLOAT>(snapshot->canvasOriginY + v->position.y - bounds.top)};
					if (v->kind == EditHandleKind::Scale)
					{
						const auto visual = ResolveEditorFrame(*snapshot, bounds, scale);
						auto inverse = visual.transform;
						if (!inverse.Invert()) continue;
						const auto local = inverse.TransformPoint(center);
						const auto& rect = visual.rounded.rect;
						const bool left = local.x < (rect.left + rect.right) / 2, top = local.y < (rect.top + rect.bottom) / 2;
						const FLOAT cornerX = left ? rect.left : rect.right, cornerY = top ? rect.top : rect.bottom;
						const FLOAT sx = left ? 1.0F : -1.0F, sy = top ? 1.0F : -1.0F;
						const FLOAT radius = (std::min)({visual.rounded.radiusX, (rect.right-rect.left)/2, (rect.bottom-rect.top)/2});
						auto* path = BracketGeometry(factory, radius);
						if (!path) continue;
						D2D1_MATRIX_3X2_F original;
						dc->GetTransform(&original);
						dc->SetTransform(D2D1::Matrix3x2F(sx, 0, 0, sy, cornerX, cornerY) * visual.transform * original);
						const auto surface = MixUiColor(GetThemeColor(ThemeModeEnum::Dark, ThemeColorEnum::Surface),
							GetThemeColor(ThemeModeEnum::Light, ThemeColorEnum::Surface), appliedLightWeight);
						if (auto* brush = renderer.ContentSolidBrush(MixUiColor(surface, accent, v->accent.val), 1.0)) dc->DrawGeometry(path, brush,
							static_cast<FLOAT>(v->bracketThickness.val * scale), connectorStyle.Get());
						dc->SetTransform(original);
						continue;
					}
					const bool rotate = v->kind == EditHandleKind::Rotate;
					D2D1_MATRIX_3X2_F original;
					dc->GetTransform(&original);
					SliderThumbStyle thumbStyle;
					thumbStyle.centerPx = center;
					thumbStyle.outerDiameterPx = static_cast<FLOAT>(20 * scale * v->scale.val);
					const bool movePoint = v->kind == EditHandleKind::Center || v->kind == EditHandleKind::Focus || v->kind == EditHandleKind::Move;
					thumbStyle.centerDiameterPx = movePoint ? 0 : static_cast<FLOAT>(v->centerDiameter.val * scale * v->scale.val);
					thumbStyle.accentOpacity = v->accent.val;
					thumbStyle.lightWeight = appliedLightWeight;
					thumbStyle.opacity = appliedContentOpacity * v->opacity.val;
					thumbStyle.frameThicknessPx = static_cast<FLOAT>(scale);
					thumbStyle.surfaceColor = MixUiColor(GetThemeColor(ThemeModeEnum::Dark, ThemeColorEnum::Surface),
						GetThemeColor(ThemeModeEnum::Light, ThemeColorEnum::Surface), appliedLightWeight);
					thumbStyle.accentColor = accent;
					thumbStyle.compositeOpacity = true;
					if (rotateHandle==handles.end() || (!rotate && v->kind!=EditHandleKind::Move))
						DrawSliderThumb(renderer, dc, thumbStyle, movePoint ? &v->glyph : nullptr, v->iconScale.val * v->scale.val);
					dc->SetTransform(original);
				}
			}
			D2D1_MATRIX_3X2_F original; dc->GetTransform(&original);
			for (const auto& entry:panelStack.DrawOrder())
			{
				const auto panel=entry.id;
				if (panels[panel].Opacity() <= .000001) continue;
				const auto pose = candidate.poses[panel];
				renderer.PushPanelOpacity(dc, {0, 0, static_cast<FLOAT>(bounds.right-bounds.left), static_cast<FLOAT>(bounds.bottom-bounds.top)}, panels[panel].Opacity());
				dc->SetTransform(D2D1::Matrix3x2F(static_cast<FLOAT>(pose.scale), 0, 0, static_cast<FLOAT>(pose.scale), static_cast<FLOAT>(pose.x*scale), static_cast<FLOAT>(pose.y*scale))*original);
				renderer.SetFrameDiffuseMaskGeometryScale(1./(std::max)(.01, pose.scale));
				// 宿主 DC 原始变换为单位矩阵，目标 Y 向量 {0, 展开态倍率} 即展开时的实际变换。
				renderer.SetFontTargetScale(candidate.fontTargetScales[panel]);
				if (panel != 3) panels[panel].DrawFrame(renderer, dc, {0, 0});
				renderer.SetResidentContentOpacity(panel ? 1 : appliedContentOpacity);
				if (!panel)
				{
					// 退场成员先画，可见成员覆盖；不使用随宽度动画的裁剪揭示内容。
					for (bool visible : {false, true}) for (unsigned id : ToolbarItems) if (id && memberWanted[id] == visible) DrawButton(id, dc);
					if (memberWanted[TriangleMode+1] && object.construction) {
						const auto& b=*buttons[TriangleMode+1]; const auto apex=object.construction->tool.constraint == PlanarConstraint::Isosceles ? object.construction->tool.constraintVertex%3 : 3;
						for(unsigned i=0;i<3;++i) if(auto* brush=renderer.ContentSolidBrush(i==apex ? accent : GetThemeColor(ThemeColorEnum::TextPrimary),i==apex ? 1 : .3)) dc->FillEllipse({{static_cast<FLOAT>((b.button.inhX+b.button.w.val-6)*scale),static_cast<FLOAT>((b.button.inhY+b.button.h.val/2+(static_cast<int>(i)-1)*5)*scale)},static_cast<FLOAT>(1.5*scale),static_cast<FLOAT>(1.5*scale)},brush);
					}
					for (auto& d : dividers) if (d->button.pct.val>.000001)
					{
						renderer.PushPanelOpacity(dc, {0, 0, static_cast<FLOAT>((std::max)(static_cast<double>(toolbarWidthValue.val), static_cast<double>(toolbarWidthValue.tar))*scale), static_cast<FLOAT>((std::max)(static_cast<double>(toolbarHeightValue.val), static_cast<double>(toolbarHeightValue.tar))*scale)}, appliedContentOpacity);
						DrawButtonVisual(renderer, dc, *d, {d->button.inhX, d->button.inhY}); dc->PopLayer();
					}
				}
				else if (panel == 1) for (unsigned id = Sides; id<Swatch; ++id) DrawButton(id, dc);
				else if (panel == 2) { for (unsigned id = Swatch; id<Tone; ++id) DrawButton(id, dc); DrawButton(Custom, dc); DrawButton(PaletteClose, dc); }
				else colorPicker.Draw(renderer, dc);
				renderer.SetResidentContentOpacity(1); renderer.SetFrameDiffuseMaskGeometryScale(1);
				dc->SetTransform(original); dc->PopLayer();
			}
		}

		bool CloseTopLayer()
		{
			if (pickerOpen.exchange(false) || colorOpen.exchange(false) || sidesOpen.exchange(false))
			{
				return true;
			}
			return false;
		}
		ColorPickerPointer PickerInput(const Frame& frame, POINT point)
		{
			ColorPickerPointer input; input.frame = frame.pickerFrame;
			const auto r = frame.palette;
			input.x = (std::clamp)(((point.x-frame.bounds.left)/frame.scale-r.left)/(r.right-r.left), 0., 1.);
			input.y = (std::clamp)(((point.y-frame.bounds.top)/frame.scale-r.top)/(r.bottom-r.top), 0., 1.);
			input.frame.palette.boundsDip = {0, 0, 1, 1};
			input.screen = point; input.now = std::chrono::steady_clock::now(); input.thresholdScale = frame.scale;
			return input;
		}
		void UpdatePickerPoint(const Frame& frame, POINT point)
		{
			colorPicker.ResetHoldIfMoved(point, std::chrono::steady_clock::now(), frame.scale);
			colorPicker.PointerMove(PickerInput(frame, point));
		}
		void Activate(unsigned id, const Frame& frame, POINT screen)
		{
			if (!frame.snapshot || !frame.snapshot->object) return;
			if (id == Finish) ClearToolbarHold(false); else HoldToolbar(frame);
			if (id == Color)
			{
				std::scoped_lock lock(inputMutex);
				colorOpen = !colorOpen.load(); sidesOpen = false; pickerOpen = false;
				return;
			}
			if (id == SidesEntry) { sidesOpen = !sidesOpen.load(); colorOpen = pickerOpen = false; return; }
			if (id == PaletteClose) { colorOpen = false; return; }
			if (id == Custom) { pickerOpen = true; return; }
			if (id == PickerClose) { colorPicker.Activate(ColorPickerPart::Close); return; }
			if (id == Finish) { ShapeUiAction a; a.identity = frame.snapshot->identity; a.kind = ShapeUiActionKind::CloseEditor; a.finishEditing = true; colorOpen = sidesOpen = pickerOpen = false; Emit(a); return; }
			if (id == Tone)
			{
				std::scoped_lock lock(inputMutex);
				colorPicker.Activate(ColorPickerPart::Tone);
				return;
			}
			ShapeUiAction a;
			a.identity = frame.snapshot->identity;
			a.kind = ShapeUiActionKind::SetStyle;
			a.style = frame.snapshot->object->style;
			if (id >= Style && id<Pattern)
			{
				a.style.stroke = id != Style+1;
				a.style.fill = id != Style;
			}
			else if (id == FlipHorizontal || id == FlipVertical) a.kind = id == FlipHorizontal ? ShapeUiActionKind::FlipHorizontal : ShapeUiActionKind::FlipVertical;
			else if (id == Rotate45 || id == Rotate90) a.kind = id == Rotate45 ? ShapeUiActionKind::Rotate45Clockwise : ShapeUiActionKind::Rotate90Clockwise;
			else if (id >= Pattern && id<Thickness)
			{
				// 换线型回到预设节长；纠正得到的自定义虚线只在不换线型时保留。
				if (a.style.linePattern != static_cast<LinePattern>(id-Pattern)) a.style.dashLength = a.style.dashGap = 0;
				a.style.linePattern = static_cast<LinePattern>(id-Pattern);
			}
			else if (id >= Thickness && id<Sides) a.style.width = static_cast<float>(frame.widths[id-Thickness]/ShapeWidthScale(*frame.snapshot->object));
			else if (id >= Sides && id<Swatch)
			{
				a.kind = ShapeUiActionKind::SetSides;
				a.sides = id-Sides+3;
			}
			else if (id >= TriangleMode && id<TriangleMode+3)
			{
				a.kind = ShapeUiActionKind::SetConstraint; a.constraint = static_cast<PlanarConstraint>(id-TriangleMode);
			}
			else if (id == TrapezoidMode && (EditorPreset(*frame.snapshot->object) == PresetKind::Prism || EditorPreset(*frame.snapshot->object) == PresetKind::Pyramid))
			{ a.kind = ShapeUiActionKind::SetRightSolid; a.rightSolid = !frame.snapshot->object->construction->tool.rightSolid; }
			else if (id == TrapezoidMode)
			{
				a.kind = ShapeUiActionKind::SetConstraint;
				a.constraint = frame.snapshot->object->construction && frame.snapshot->object->construction->tool.constraint == PlanarConstraint::Isosceles
					? PlanarConstraint::Free : PlanarConstraint::Isosceles;
			}
			else if (id >= Aux && id<Aux+3)
			{
				// 对象属性沿用SetStyle/Replace事务，不能写下一笔的工具辅助默认值。
				a.style.auxiliary = static_cast<Auxiliary>(static_cast<uint8_t>(a.style.auxiliary)^static_cast<uint8_t>(AuxiliaryBits[id-Aux]));
			}
			else if (id >= Swatch && id<Tone) a.style.strokeRgb = a.style.fillRgb = UiColorToShapeRgb(GetPresetColor(static_cast<BarThemePresetColorEnum>(id-Swatch)));
			else return;
			Emit(a);
		}
	};
	// 编辑器只有 Draw3 图层一条呈现路径：内部绘制器始终绑定图层帧目标。
	ShapeEditorSurface::ShapeEditorSurface() : impl_(std::make_unique<Impl>())
	{
		BindFrameTarget(&impl_->layerTarget);
	}

	ShapeEditorSurface::~ShapeEditorSurface() = default;
	void ShapeEditorSurface::SetLightingDomain(LightingDomain domain) noexcept
	{
		// 全局订阅域总是同步：新实例默认桌面，但上一个实例可能把订阅域留在白板。
		shapeEditorLightingDomain.store(domain);
		if (impl_->lightingDomain == domain) return;
		impl_->lightingDomain = domain;
		// 换域后旧光照快照与影响范围不再有效：下一次刷新按映射变化整块，本帧起即要求整块。
		impl_->subscribedLighting.Invalidate();
		impl_->pipeline.RequireFull();
	}

	void ShapeEditorSurface::Configure(std::shared_ptr<const ShapeUiSnapshot> s, RECT work, RECT bar)
	{
		impl_->Configure(std::move(s), work, bar);
	}

	bool ShapeEditorSurface::Advance(std::chrono::steady_clock::time_point now)
	{
		return impl_->Advance(now);
	}
	std::chrono::steady_clock::time_point ShapeEditorSurface::TickToolbarIdle(std::chrono::steady_clock::time_point now)
	{
		return impl_->TickToolbarIdle(now);
	}

	bool ShapeEditorSurface::Visible() const noexcept
	{
		return impl_->candidate.visible;
	}

	bool ShapeEditorSurface::AnimationActive() const noexcept
	{
		return impl_->active;
	}

	RECT ShapeEditorSurface::Bounds() const noexcept
	{
		return impl_->bounds;
	}

	void ShapeEditorSurface::BindFrameTarget(FrameTarget* target)
	{
		if (impl_->boundTarget == target) return;
		if (impl_->boundTarget) impl_->boundTarget->BindRenderer(nullptr);
		impl_->boundTarget = target;
		if (target) target->BindRenderer(&impl_->renderer);
	}

	void ShapeEditorSurface::PrepareDeviceGeneration(unsigned long long generation)
	{
		// 先清场景自有设备资源，宿主随后才 Ensure 帧目标（与原 EnsureDeviceResources 同序）。
		auto& p = *impl_;
		if (p.deviceGeneration != generation)
		{
			for (auto& b : p.buttons) if (b) b->icon.ResetCache();
			p.colorWheel.ResetCache(); p.colorPicker.ResetDeviceCaches();
			p.bracketGeometry.Reset(); p.connectorStyle.Reset(); p.geometryFactory.Reset();
			// 换代可能发生在光栅中（计划已打开）：只记下，下一次开计划之前再交给管线（§7.1 第 5 步第 4 条）。
			if (p.deviceGeneration) p.deviceChanged = true;
			p.deviceGeneration = generation;
		}
	}

	void ShapeEditorSurface::Draw(ID2D1DeviceContext* dc)
	{
		impl_->Draw(dc);
	}

	HRESULT ShapeEditorSurface::DrawLayerTile(ID2D1DeviceContext* dc, unsigned long long generation, RECT tileScreen)
	{
		auto& target = impl_->layerTarget;
		const LONG width = tileScreen.right - tileScreen.left, height = tileScreen.bottom - tileScreen.top;
		PrepareDeviceGeneration(generation);
		// 打开的计划确有光栅：光栅结束时才按结果确认或拒收（Draw3 已按请求区裁剪并清区）。
		if (impl_->plannedRevision) impl_->planRastered = true;
		const HRESULT attached = target.AttachExternalContext(dc,generation,width,height);
		if (FAILED(attached)) return attached;
		// 保留 DComp 图集的偏移；场景局部坐标在各块使用同一个屏幕原点。
		D2D1_MATRIX_3X2_F original;
		dc->GetTransform(&original);
		const RECT bounds = Bounds();
		const FLOAT x = static_cast<FLOAT>(tileScreen.left-bounds.left), y = static_cast<FLOAT>(tileScreen.top-bounds.top);
		dc->SetTransform(D2D1::Matrix3x2F::Translation(-x,-y)*original);
		target.BeginFrame(dc,{x,y,x+width,y+height});
		struct TileExit
		{
			FrameTarget& target;
			ID2D1DeviceContext* dc;
			D2D1_MATRIX_3X2_F transform;
			~TileExit() { target.FinishDrawCommands(dc); dc->SetTransform(transform); }
		} tileExit{target,dc,original};
		Draw(dc);
		return S_OK;
	}

	void ShapeEditorSurface::NotifyLayerDrawEnded(HRESULT result)
	{
		auto& p = *impl_;
		p.layerTarget.NotifyExternalEndDraw(result);
		// 按光栅确认（prestart §2.1）：没有打开的计划，或本次成功回调与是否光栅无关（DComp 就地路径）时无副作用；
		// 光栅前失败（如候选 surface 创建失败）同样要关闭打开的计划，不能留到下一次开帧才被覆盖（§7.1 失败终态）。
		if (!p.plannedRevision || (!p.planRastered && SUCCEEDED(result))) return;
		const auto revision = std::exchange(p.plannedRevision, 0);
		p.planRastered = false;
		if (FAILED(result))
		{
			// 先报告本次呈现失败（保留需求、下一次整块），再拒收；失败类别 0 不进入按帧序号的退避，重试节奏归 Draw3。
			(void)p.decision.CompleteAttempt(SurfacePresentOutcome{true, false});
			p.pipeline.Reject(revision);
			return;
		}
		// 先结束这次尝试再受理（顺序反过来出帧需求会被清掉）；层表拒收或取消由 Draw3 carry 与整层重建补画。
		(void)p.decision.CompleteAttempt(SurfacePresentOutcome{true, true});
		(void)p.pipeline.Accept(revision, {});
	}

	std::function<bool(POINT)> ShapeEditorSurface::CommittedHitTest(POINT origin) const
	{
		std::scoped_lock lock(impl_->inputMutex);
		if (!impl_->presentedEnabled || !impl_->presented.visible) return {};
		// 窗口线程只保留已提交帧。导航查询不借用场景、D2D 资源或绘制线程的面板对象。
		return [frame = impl_->presented, origin](POINT point)
		{
			point.x += origin.x;
			point.y += origin.y;
			const double x = (point.x-frame.bounds.left)/frame.scale, y = (point.y-frame.bounds.top)/frame.scale;
			// 弹层整体拦截工作区；其余面板中只有浮条可命中。按钮细分沿用同一几何判定。
			const auto front = frame.panelFrames[0].OwnsPoint(x,y) ? std::optional<PanelId>{0} : std::nullopt;
			return Impl::HitFrame(frame,point,front).occupied;
		};
	}

	void ShapeEditorSurface::CommitPresented(bool enabled)
	{
		std::vector<RECT> wakePanels;
		double wakeOutset = 0;
		{
			std::scoped_lock lock(impl_->inputMutex);
			const auto generation = impl_->presented.presentationGeneration+1;
			impl_->presentedEnabled = enabled;
			impl_->presented = impl_->candidate;
			impl_->presented.presentationGeneration = generation;
			impl_->presented.input&=enabled;
			for(auto& panel:impl_->panels)panel.CommitPresented();
			impl_->colorPicker.CommitPresented(impl_->presented.pickerFrame);
			const auto& frame = impl_->presented;
			if (enabled && frame.visible)
				for (const auto& panel : frame.panelFrames)
					if (panel.visible)
					{
						const auto& v = panel.visualBounds;
						wakePanels.push_back({frame.bounds.left+static_cast<LONG>(v.left), frame.bounds.top+static_cast<LONG>(v.top),
							frame.bounds.left+static_cast<LONG>(v.right), frame.bounds.top+static_cast<LONG>(v.bottom)});
					}
			wakeOutset = RenderingAttribute::pointLightDiffuseExtraWidth*frame.scale+RenderingAttribute::dirtyAntialiasPadding;
		}
		// 像素已在光栅成功时确认；这里只提交几何。块不可见（撤下或隐藏）时下一次出现整块。
		if (!enabled) impl_->pipeline.RequireFull();
		std::scoped_lock lock(shapeLightingWake.mutex);
		shapeLightingWake.panels = std::move(wakePanels);
		shapeLightingWake.outset = wakeOutset;
	}

	ShapeEditorFramePlan ShapeEditorSurface::PlanFrame(RECT surface, bool blockMoved)
	{
		auto& p = *impl_;
		ShapeEditorFramePlan result;
		// 上一份计划未光栅（本批未画、取消或被拒）：直接被新计划取代——未受理的损伤仍在跟踪器与登记表中累计，
		// 已光栅未上屏的部分由 Draw3 carry 补画。
		p.plannedRevision = 0;
		p.planRastered = false;
		// 设备代次与块坐标变化在开计划之前交给管线（§7.1 第 5 步第 4、5 条）。
		if (std::exchange(p.deviceChanged, false)) p.pipeline.Retain();
		if (blockMoved) p.pipeline.RequireFull();
		if (!p.decision.ShouldPresent()) return result;
		const bool registered = p.visualsRegistered && p.preparedAttemptValid;
		p.pipeline.BeginDamage(surface, &p.visualRegistry, registered ? &p.preparedAttempt : nullptr, false, false);
		const RECT business = p.pipeline.ResolveBusiness();
		const bool debug = DebugModeEnabled();
		const auto plan = p.pipeline.ResolvePresent({business, surface, false, false, false,
			registered && p.preparedAttempt.HasDamage(), debug});
		// 调试框归 Draw3（ownsDebugOverlay）：这里只得出最终提交范围。
		const auto drawn = p.pipeline.ResolveDebugPresent({plan.present, plan.business, surface, {}, false, false, debug,
			plan.debugFinalIdleFrame});
		result.revision = plan.revision;
		result.full = p.tracker.ResolvedFullDamage() || plan.fallback;
		result.present = result.full ? surface : drawn.present;
		result.pixels = !DirtyRegionTracker::IsEmpty(result.present);
		if (result.pixels)
		{
			p.plannedRevision = plan.revision;
			return result;
		}
		// 无像素计划立即受理（本帧不光栅）：推进登记表、跟踪器与末帧锁存。
		result.hitChanged = p.HitLayoutChanged();
		(void)p.decision.CompleteAttempt(SurfacePresentOutcome{true, true});
		(void)p.pipeline.Accept(plan.revision, {});
		return result;
	}

	ShapeEditorHit ShapeEditorSurface::Hit(POINT screen) const
	{
		std::scoped_lock lock(impl_->inputMutex);
		return impl_->presentedEnabled ? impl_->Hit(impl_->presented, screen) : ShapeEditorHit{};
	}

	bool ShapeEditorSurface::PreservePointerTrajectory(POINT down) const
	{
		std::scoped_lock lock(impl_->inputMutex);
		const auto& frame = impl_->presented;
		const auto hit = impl_->Hit(frame, down);
		if (hit.button || !hit.handle || !frame.snapshot) return false;
		return std::any_of(frame.snapshot->handles.begin(), frame.snapshot->handles.end(), [&](const EditHandle& h)
		{
			return h.id == hit.handle && (h.kind == EditHandleKind::Angle || h.kind == EditHandleKind::Rotate);
		});
	}

	void ShapeEditorSurface::SetActionSink(std::function<void(const ShapeUiAction&)> sink)
	{
		std::scoped_lock lock(impl_->inputMutex);
		impl_->actionSink = std::move(sink);
	}

	void ShapeEditorSurface::ReleaseDeviceResources()
	{
		// 帧目标由宿主持有；其丢弃仍先于场景自有设备资源的清理，保持原有先后。
		if (impl_->boundTarget) impl_->boundTarget->Discard();
		for (auto& b : impl_->buttons) if (b) b->icon.ResetCache();
		impl_->colorWheel.ResetCache(); impl_->colorPicker.ResetDeviceCaches();
		impl_->bracketGeometry.Reset(); impl_->connectorStyle.Reset(); impl_->geometryFactory.Reset();
	}

	std::uint64_t ShapeEditorSurface::PresentedGeneration() const
	{
		std::scoped_lock lock(impl_->inputMutex);
		return impl_->presented.presentationGeneration;
	}

	bool ShapeEditorSurface::Pointer(UINT message, POINT point, bool captureOwned, std::uint64_t expectedPresentation, short wheelDelta)
	{
		auto& p = *impl_;
		Impl::Frame frame;
		ShapeEditorHit hit;
		bool buttonPressed = false, buttonSceneMatches = false;
		// 拖动中只需最新帧做坐标换算，跳过逐move的控制点/本体命中。
		{
			std::scoped_lock lock(p.inputMutex);
			frame = p.presented;
			if (!p.gesture) hit = p.Hit(frame, point);
			buttonPressed = p.pressed > 0 && p.pressed < Count;
			buttonSceneMatches = buttonPressed && frame.snapshot && Impl::SameToolbarScene(p.buttonIdentity,frame.snapshot->identity)
				&& Impl::SameToolbarScene(p.buttonIdentity,p.toolbarScene);
		}
		// 同场景按钮的 Up 沿用 Down 捕获；按压动画呈现的新帧不应吞掉释放。
		const bool presentedEarlier = (message == WM_LBUTTONDOWN || message == WM_MOUSEMOVE ||
			(message == WM_LBUTTONUP && captureOwned && buttonSceneMatches)) && expectedPresentation<frame.presentationGeneration;
		if ((expectedPresentation && expectedPresentation != frame.presentationGeneration && !presentedEarlier && !p.gesture
			&& !p.paletteGesture) || (message == WM_LBUTTONUP && buttonPressed && !buttonSceneMatches)
			|| message == WM_CANCELMODE || message == WM_CAPTURECHANGED || (!captureOwned && (p.gesture || p.paletteGesture)))
		{
			CancelPointer();
			return true;
		}

		if (message == WM_MOUSEWHEEL) return hit.occupied;
		if (p.dismissGesture)
		{
			if (message == WM_LBUTTONUP) { p.dismissGesture = false; p.HoldToolbar(frame); }
			return true;
		}
		if (message == WM_LBUTTONDOWN && hit.button == OutsideLayerHit)
		{
			p.HoldToolbar(frame,true);
			p.CloseTopLayer(); p.dismissGesture = true;
			return true;
		}

		if (p.gesture)
		{
			if (!p.GestureSceneMatches(frame))
			{
				CancelPointer();
				return true;
			}
			if (message == WM_MOUSEMOVE || message == WM_LBUTTONUP)
			{
				const bool up = message == WM_LBUTTONUP;
				std::uint64_t upGeneration = 0;
				if (up)
				{
					const auto current = p.sourceSnapshot;
					upGeneration = current ? current->identity.generation : frame.snapshot->identity.generation;
				}
				ShapeUiAction a;
				a.identity = p.gestureIdentity;
				a.kind = p.constructionGesture ? (up ? ShapeUiActionKind::ConstructionCommitPointEdit : ShapeUiActionKind::ConstructionPreviewPointEdit) : (up ? ShapeUiActionKind::CommitEdit : ShapeUiActionKind::PreviewEdit);
				a.handleId = p.handle;
				a.down = p.down;
				a.point = p.CanvasPoint(frame, point); a.point.x -= p.pointerOffset.x; a.point.y -= p.pointerOffset.y;
				if (!up) a.predictedPoint=p.inputPrediction;
				if (!p.constructionGesture) { p.TrackLocal(frame, a.point, up, upGeneration,a.predictedPoint); a.angleDelta = p.localEdit.AngleDelta(); }
				p.Emit(a);
				p.predictionAction = a.predictedPoint ? std::optional<ShapeUiAction>(a) : std::nullopt;
				p.predictionDeadline=std::chrono::steady_clock::now()+PredictionLinger;
				if (up) p.EndEditGesture();
			}
			return true;
		}

		if (p.paletteGesture)
		{
			if (!frame.snapshot || frame.snapshot->identity.session != p.pickerIdentity.session
				|| frame.snapshot->identity.objectId != p.pickerIdentity.objectId || !p.pickerOpen.load()) { CancelPointer(); return true; }
			if (message == WM_MOUSEMOVE || message == WM_LBUTTONUP) { p.HoldToolbar(frame,message != WM_LBUTTONUP); p.UpdatePickerPoint(frame, point); p.paletteTap.Observe(point); }
			if (message == WM_LBUTTONUP)
			{
				p.paletteGesture = false;
				p.colorPicker.PointerUp(captureOwned);
				// 合法轻点提交（已拥有捕获、未移动）才激活反馈；拖动选色或取消不激活。此处不持 inputMutex。
				if (captureOwned && p.paletteTap.IsClick()) Inkeys::UI::UI3::NotifyActivation();
			}
			return true;
		}

		if (message == WM_LBUTTONDOWN && hit.occupied && !hit.button && (hit.body || hit.handle))
		{
			p.ClearToolbarHold(true);
			p.gesture = true; p.constructionGesture = frame.snapshot->construction.active;
			p.gestureIdentity = hit.identity;
			p.handle = hit.body ? EditHandleId::Body : hit.handle;
			p.down = p.CanvasPoint(frame, point); p.pointerOffset = {};
			if (p.handle) {
				const auto real = std::find_if(frame.snapshot->handles.begin(),frame.snapshot->handles.end(),[&](const auto& h){return h.id == p.handle;});
				const auto visual = std::find_if(frame.visualHandles.begin(),frame.visualHandles.end(),[&](const auto& h){return h.id == p.handle;});
				if (real != frame.snapshot->handles.end() && visual != frame.visualHandles.end() && real->kind != EditHandleKind::Rotate) { p.pointerOffset = {visual->position.x-real->position.x,visual->position.y-real->position.y}; p.down.x -= p.pointerOffset.x; p.down.y -= p.pointerOffset.y; }
			}
			p.pressedHandle = p.handle;
			ShapeUiAction a;
			a.kind = p.constructionGesture ? ShapeUiActionKind::ConstructionBeginPointEdit : ShapeUiActionKind::BeginEdit;
			a.identity = hit.identity;
			a.handleId = p.handle;
			a.down = a.point = p.down;
			if (!p.Emit(a))
			{
				p.EndEditGesture();
				return true;
			}
			p.localEditActive = !p.constructionGesture && p.localEdit.Begin(*frame.snapshot->object, p.handle, p.down, {frame.snapshot->displayScale, .25f});
			p.localBaseRevision = frame.snapshot->object->revision;
			p.localRevision = 0;
			return true;
		}

		if (message == WM_LBUTTONDOWN && hit.button == PaletteHit)
		{
			p.HoldToolbar(frame,true);
			p.paletteGesture = true;
			p.paletteTap.Begin(point, GetSystemMetrics(SM_CXDRAG), GetSystemMetrics(SM_CYDRAG));
			p.pickerIdentity = frame.snapshot->identity; p.pickerBaseStyle = frame.snapshot->object->style;
			ColorPickerCallbacks callbacks;
			callbacks.commit = [&p](COLORREF color) {
				ShapeUiAction action; action.kind = ShapeUiActionKind::SetStyle; action.identity = p.pickerIdentity;
				action.style = p.pickerBaseStyle; action.style.strokeRgb = action.style.fillRgb = UiColorToShapeRgb(color);
				p.Emit(action);
			};
			p.colorPicker.PointerDown(p.PickerInput(frame, point), std::move(callbacks));
			return true;
		}

		if (message == WM_LBUTTONDOWN && hit.button) p.HoldToolbar(frame,true);
		if (message == WM_LBUTTONUP)
		{
			std::scoped_lock lock(p.inputMutex);
			p.ReleaseToolbarOperationLocked();
		}
		ButtonPointerEvent event = message == WM_LBUTTONDOWN ? ButtonPointerEvent::Down : message == WM_LBUTTONUP ? ButtonPointerEvent::Up : message == WM_MOUSELEAVE ? ButtonPointerEvent::Leave : ButtonPointerEvent::Move;
		unsigned activate = 0;
		{
			Inkeys::UI::UI3::DeferredActivation deferred; // 激活反馈在 inputMutex 释放后才发布。
			std::scoped_lock lock(p.inputMutex);
			const auto part = hit.button == Tone ? ColorPickerPart::Tone : hit.button == PickerClose ? ColorPickerPart::Close : ColorPickerPart::Outside;
   ButtonPointerResult r;
   if (part != ColorPickerPart::Outside || p.pressed == Tone || p.pressed == PickerClose) {
    p.pointer.Reset();
    r = p.colorPicker.ButtonInput(event, part);
    const auto hostId = [](std::uint64_t value) -> std::uint64_t { return value == static_cast<std::uint64_t>(ColorPickerPart::Tone) ? Tone : value == static_cast<std::uint64_t>(ColorPickerPart::Close) ? PickerClose : 0; };
    r.hover = hostId(r.hover); r.pressed = hostId(r.pressed); r.activate = hostId(r.activate);
   } else {
    r = p.pointer.Update(event, hit.button);
    if (p.hover == Tone || p.hover == PickerClose) p.colorPicker.SetHover(ColorPickerPart::Outside);
   }
			activate = static_cast<unsigned>(r.activate);
			p.hover = static_cast<unsigned>(r.hover);
			p.pressed = static_cast<unsigned>(r.pressed);
			if (event == ButtonPointerEvent::Down && p.pressed) p.buttonIdentity = hit.identity;
			if (!p.pressed) p.buttonIdentity = {};
			p.hoveredHandle = hit.occupied && !hit.button ? hit.handle : UINT32_MAX;
		}

		if (activate) p.Activate(activate, frame, point);
		return hit.occupied;
	}

	bool ShapeEditorSurface::Contact(UINT message, POINT screen, std::uint64_t source, std::uint32_t contactId,
		bool touch, bool pen, double seconds, bool captureOwned, std::uint64_t presentedRevision)
	{
		auto& p=*impl_;
		const ShapeContactGesture::Key key{source,contactId};
		// 捕获中的 Leave 只是悬停边界，不是取消；无接触的鼠标仍走普通按钮悬停。
		if (message==WM_MOUSELEAVE) return p.contactOwner ? true : Pointer(message,screen,captureOwned,presentedRevision);
		if (message==WM_MOUSEMOVE && !p.contactOwner) return Pointer(message,screen,captureOwned,presentedRevision);
		if (message==WM_CANCELMODE || message==WM_CAPTURECHANGED || !captureOwned) { CancelPointer(); return true; }
		Impl::Frame frame;
		{ std::scoped_lock lock(p.inputMutex); frame=p.presented; }
		if (!frame.snapshot || !frame.snapshot->object) { CancelPointer(); return false; }
		if (p.gesture && !p.GestureSceneMatches(frame)) { CancelPointer(); return true; }
		const auto rawPoint=p.CanvasPoint(frame,screen);
		const auto addPredictor=[&](Vec2 point)
		{
			auto predictor=std::make_unique<ShapeDragPredictor>(); predictor->Begin(key,point,seconds,*frame.snapshot);
			p.predictors.push_back(std::move(predictor));
		};
		if (message==WM_LBUTTONDOWN)
		{
			if (p.contactOwner)
			{
				// 控件/按钮仍由首指独占；只有中心区域的同源触摸可组成多指变换。
				if (!touch || pen || !p.contactTouch || p.contactPen || !p.gesture || !p.contacts.Count()) return true;
				const auto hit=Hit(screen);
				if (!hit.occupied || hit.button || (!hit.body && hit.handle!=EditHandleId::Center)) return true;
				// 新指加入前先收回旧预测，静止的新接触也不能让外推位置滞留。
				TickPrediction(std::chrono::steady_clock::time_point::max());
				if (p.contacts.Add(key,rawPoint,true)) addPredictor(rawPoint);
				return true;
			}
			p.inputPrediction.reset(); p.predictionAction.reset(); p.contacts.Reset(); p.predictors.clear();
			const bool accepted=Pointer(message,screen,captureOwned,presentedRevision);
			if (!accepted) return false;
			p.contactOwner=key; p.contactTouch=touch; p.contactPen=pen;
			if (p.gesture)
			{
				if (!p.constructionGesture && (p.handle==EditHandleId::Body || p.handle==EditHandleId::Center))
				{
					const auto preset=EditorPreset(*frame.snapshot->object);
					p.contacts.Add(key,rawPoint,preset<PresetKind::Cuboid || preset>PresetKind::Pyramid);
					addPredictor(rawPoint);
				}
				else addPredictor({rawPoint.x-p.pointerOffset.x,rawPoint.y-p.pointerOffset.y});
			}
			return true;
		}
		if (!p.contactOwner) return false;
		if (touch!=p.contactTouch || pen!=p.contactPen) return true;
		const bool up=message==WM_LBUTTONUP;
		if (message!=WM_MOUSEMOVE && !up) return Pointer(message,screen,captureOwned,presentedRevision);
		if (p.contacts.Count())
		{
			if (!p.contacts.Contains(key)) return true;
			p.contacts.Update(key,rawPoint);
			std::optional<ShapeGestureTransform> predicted;
			if (!up) for (const auto& predictor:p.predictors) if (predictor->key==key)
				if (const auto point=predictor->Move(rawPoint,seconds)) predicted=p.contacts.Predicted(key,*point);
			const auto transform=p.contacts.Current();
			if (up) { p.contacts.Remove(key); std::erase_if(p.predictors,[&](const auto& value){return value->key==key;}); }
			const bool final=up && !p.contacts.Count();
			ShapeUiAction action; action.identity=p.gestureIdentity; action.handleId=p.handle; action.down=p.down;
			action.point=rawPoint; action.kind=final?ShapeUiActionKind::CommitEdit:ShapeUiActionKind::PreviewEdit;
			action.gestureTransform=transform; action.predictedGestureTransform=predicted;
			const auto current=p.sourceSnapshot;
			p.TrackLocal(frame,rawPoint,final,current?current->identity.generation:frame.snapshot->identity.generation,
				{},&transform,predicted?&*predicted:nullptr);
			p.Emit(action);
			p.predictionAction=predicted?std::optional<ShapeUiAction>(action):std::nullopt;
			p.predictionDeadline=std::chrono::steady_clock::now()+PredictionLinger;
			if (final) { p.EndEditGesture(); p.contactOwner.reset(); p.contacts.Reset(); p.predictors.clear(); }
			return true;
		}
		if (key!=*p.contactOwner) return true;
		p.inputPrediction.reset();
		if (!up && p.gesture) for (const auto& predictor:p.predictors) if (predictor->key==key)
			p.inputPrediction=predictor->Move({rawPoint.x-p.pointerOffset.x,rawPoint.y-p.pointerOffset.y},seconds);
		const bool accepted=Pointer(message,screen,captureOwned,presentedRevision);
		p.inputPrediction.reset();
		if (up) { p.contactOwner.reset(); p.predictors.clear(); p.predictionAction.reset(); }
		return accepted;
	}

	std::chrono::steady_clock::time_point ShapeEditorSurface::TickPrediction(std::chrono::steady_clock::time_point now)
	{
		auto& p=*impl_;
		if (!p.predictionAction) return std::chrono::steady_clock::time_point::max();
		if (now<p.predictionDeadline) return p.predictionDeadline;
		auto action=*p.predictionAction; p.predictionAction.reset();
		Impl::Frame frame; { std::scoped_lock lock(p.inputMutex); frame=p.presented; }
		if (p.gesture && frame.snapshot && frame.snapshot->identity.session==action.identity.session)
		{
			// 停指后预测只能存活一个有限窗口，回到最后真实位置，不向历史追加一笔。
			action.predictedPoint.reset(); action.predictedGestureTransform.reset();
			if (!p.constructionGesture) p.TrackLocal(frame,action.point,false,0,{},action.gestureTransform?&*action.gestureTransform:nullptr);
			p.Emit(action);
		}
		return std::chrono::steady_clock::time_point::max();
	}

	void ShapeEditorSurface::CancelPointer()
	{
		auto& p = *impl_;
		const bool dragging = p.gesture;
		p.contacts.Reset(); p.predictors.clear(); p.contactOwner.reset(); p.inputPrediction.reset(); p.predictionAction.reset();
		if (p.gesture)
		{
			ShapeUiAction a;
			a.kind = p.constructionGesture ? ShapeUiActionKind::ConstructionCancelPointEdit : ShapeUiActionKind::CancelEdit;
			a.identity = p.gestureIdentity;
			p.Emit(a);
		}

		std::scoped_lock lock(p.inputMutex);
		p.ReleaseToolbarOperationLocked();
		p.gesture = p.paletteGesture = p.dismissGesture = false;
		p.colorPicker.Cancel();
		p.pointer.Reset();
		p.hover = p.pressed = 0;
		p.buttonIdentity = {};
		p.hoveredHandle = UINT32_MAX;
		p.pressedHandle = UINT32_MAX;
		// 取消拖动立即退回权威快照；已抬手等待提交的本地候选不受普通取消影响。
		if (dragging)
		{
			p.localEdit.Cancel();
			p.localEditActive = false;
			p.localSnapshot.reset();
			p.localGeometry.reset();
			p.localPending = false;
		}
	}

	bool ShapeEditorSurface::NeedsPresent() const noexcept
	{
		return impl_->decision.ShouldPresent();
	}

	namespace
	{
		// 离屏宿主使用 Draw3 的设备和绘制入口。提交端确认后，测试才调用 CommitPresented。
		struct LayerTestShapeEditor : ShapeEditorSurface
		{
			explicit LayerTestShapeEditor(GraphicsDeviceResources& graphics)
				: graphics(graphics) {}
			GraphicsDeviceResources& graphics;
			Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap;
			unsigned allocations = 0;

			ID2D1DeviceContext* DeviceContext() const noexcept { return graphics.d2dContext.Get(); }
			ID2D1Bitmap1* TargetBitmap() const noexcept { return bitmap.Get(); }
			HRESULT EnsureDeviceResources()
			{
				PrepareDeviceGeneration(graphics.d2dGeneration);
				const RECT bounds = Bounds();
				const auto prior = bitmap ? bitmap->GetPixelSize() : D2D1_SIZE_U{};
				const auto capacity = ResolveSurfaceCapacity({{static_cast<LONG>(prior.width),static_cast<LONG>(prior.height)},
					{(std::max)(1L,bounds.right-bounds.left),(std::max)(1L,bounds.bottom-bounds.top)}, {}, SurfaceCapacityPolicy::Dynamic});
				const D2D1_SIZE_U size{static_cast<UINT32>(capacity.cx),static_cast<UINT32>(capacity.cy)};
				if (prior.width == size.width && prior.height == size.height) return S_OK;
				const auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
					D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
				const HRESULT hr = DeviceContext()->CreateBitmap(size, nullptr, 0, &properties, bitmap.ReleaseAndGetAddressOf());
				if (SUCCEEDED(hr)) ++allocations;
				return hr;
			}
			HRESULT Present(const std::function<BOOL(SIZE)>& sink)
			{
				if (!bitmap) return E_UNEXPECTED;
				const RECT tile = Bounds();
				// 与生产块同序先开管线计划（像素在光栅结束时确认）；本宿主每次整块重画，覆盖计划范围。
				(void)PlanFrame(tile, false);
				auto* dc = DeviceContext();
				dc->SetTarget(bitmap.Get());
				dc->SetDpi(96, 96);
				dc->SetTransform(D2D1::Matrix3x2F::Identity());
				dc->BeginDraw();
				dc->Clear(D2D1::ColorF(0, 0.f));
				const HRESULT draw = DrawLayerTile(dc, graphics.d2dGeneration, tile);
				const HRESULT end = dc->EndDraw();
				NotifyLayerDrawEnded(end);
				dc->SetTarget(nullptr);
				if (FAILED(draw)) return draw;
				if (FAILED(end)) return end;
				return sink({tile.right-tile.left,tile.bottom-tile.top}) ? S_OK : E_FAIL;
			}
		};
	}

	HRESULT RenderShapeEditorGoldenScene(unsigned layer,
		const std::function<BOOL(const UPDATELAYEREDWINDOWINFO&)>& present)
	{
		if (layer > 4 || !present) return E_INVALIDARG;
		ToolSpec tool;
		tool.preset = PresetKind::RegularPolygon;
		tool.creationMode = CreationMode::CenterRadius;
		tool.sides = 5;
		ObjectId id{}; id[0] = 1;
		ShapeStyle objectStyle;
		objectStyle.width = 4;
		objectStyle.strokeRgb = objectStyle.fillRgb = 0x1E8CDCu;
		const auto object = MakePresetShape(tool, {600, 450}, {720, 530}, objectStyle, id);
		if (!object) return E_FAIL;
		auto snapshot = std::make_shared<ShapeUiSnapshot>();
		snapshot->object = *object;
		snapshot->identity.session = snapshot->identity.generation = 1;
		snapshot->identity.objectId = id;
		snapshot->identity.objectRevision = snapshot->identity.documentGeneration = snapshot->identity.displayGeneration = 1;
		snapshot->displayScale = 1;
		snapshot->handles = BuildEditHandles(*object, {1}, &snapshot->frameRect);
		GeometryResult geometry;
		if (!BuildGeometry(*object, geometry, {1})) return E_FAIL;
		snapshot->bounds = geometry.bounds;
		// golden 走生产图层路径：在 UI 呈现管线的 D2D 设备上开独立上下文，按 Draw3 块同序整块光栅。
		const auto epoch = RenderPipeline::GetDeviceEpoch();
		if (!epoch.d2dDevice) return E_FAIL;
		GraphicsDeviceResources graphics;
		graphics.d2dDevice = epoch.d2dDevice;
		graphics.d2dGeneration = epoch.generation;
		if (const HRESULT context = epoch.d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &graphics.d2dContext); FAILED(context)) return context;
		LayerTestShapeEditor scene{graphics};
		auto now = std::chrono::steady_clock::time_point{} + std::chrono::seconds(1);
		// 不经过真实输入，不触发预览/提交期限；保留可注入的工具栏时钟为固定帧时刻。
		scene.impl_->toolbarNow = [&] { return now; };
		scene.SetActionSink([](const ShapeUiAction&) {});
		scene.Configure(snapshot, {0, 0, 1600, 1000}, {});
		unsigned frame = 0;
		const auto settle = [&]
		{
			for (unsigned i = 0; i < 240; ++i)
			{
				now = std::chrono::steady_clock::time_point{} + std::chrono::seconds(1)
					+ std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(++frame / 60.0));
				(void)scene.Advance(now);
			}
		};
		settle();
		const HRESULT initialResources = scene.EnsureDeviceResources();
		if (FAILED(initialResources)) return initialResources;
		scene.impl_->colorOpen = layer == 1 || layer >= 3;
		scene.impl_->sidesOpen = layer == 2;
		scene.impl_->pickerOpen = layer >= 3;
		scene.impl_->colorPicker.colorPickerDarkTone = layer == 4;
		settle();
		// 设备代次可影响文字测量缓存；先让真实资源就绪，再等待布局收敛。
		const HRESULT layerResources = scene.EnsureDeviceResources();
		if (FAILED(layerResources)) return layerResources;
		settle();
		if (scene.AnimationActive()) return S_FALSE;
		const auto& candidate = scene.impl_->candidate;
		if (!scene.Visible() || (layer == 1 && !candidate.paletteLayer)
			|| (layer == 2 && !candidate.sidesLayer) || (layer >= 3 && !candidate.pickerLayer)) return E_FAIL;
		const HRESULT resources = scene.EnsureDeviceResources();
		if (FAILED(resources)) return resources;
		const RECT tile = scene.Bounds();
		const HRESULT submitted = scene.Present([&](SIZE size) -> BOOL
		{
			// 读回块像素，装进 32 位 DIB 交给基线的 ULW 形态捕获端（预乘 alpha 原样保留）。
			const auto pixels = ReadEditorPixels(scene, size);
			if (pixels.empty()) return FALSE;
			BITMAPINFO bitmap{};
			bitmap.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
			bitmap.bmiHeader.biWidth = size.cx;
			bitmap.bmiHeader.biHeight = -size.cy;
			bitmap.bmiHeader.biPlanes = 1;
			bitmap.bmiHeader.biBitCount = 32;
			bitmap.bmiHeader.biCompression = BI_RGB;
			void* data = nullptr;
			HDC dc = CreateCompatibleDC(nullptr);
			HBITMAP dib = dc ? CreateDIBSection(dc, &bitmap, DIB_RGB_COLORS, &data, nullptr, 0) : nullptr;
			HGDIOBJ previous = dib ? SelectObject(dc, dib) : nullptr;
			BOOL presented = FALSE;
			if (previous && previous != HGDI_ERROR && data)
			{
				std::memcpy(data, pixels.data(), pixels.size());
				GdiFlush();
				POINT dst{tile.left, tile.top}, src{};
				BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
				UPDATELAYEREDWINDOWINFO info{sizeof(info)};
				info.hdcSrc = dc;
				info.pptDst = &dst;
				info.psize = &size;
				info.pptSrc = &src;
				info.pblend = &blend;
				info.dwFlags = ULW_ALPHA;
				// 候选层标志不能证明实际绘制；在待测面板内部取样，排除其他层的像素。
				const auto area = layer >= 3 ? candidate.picker : layer == 2 ? candidate.parameters
					: layer == 1 ? candidate.colors : candidate.toolbar;
				unsigned ink = 0;
				if (area.right > area.left && area.bottom > area.top)
					for (unsigned y = 1; y <= 4; ++y)
						for (unsigned x = 1; x <= 4; ++x)
						{
							const auto color = GetPixel(dc,
								static_cast<int>((area.left + (area.right - area.left) * x / 5) * candidate.scale),
								static_cast<int>((area.top + (area.bottom - area.top) * y / 5) * candidate.scale));
							if (color != CLR_INVALID && (GetRValue(color) > 16 || GetGValue(color) > 16 || GetBValue(color) > 16)) ++ink;
						}
				presented = ink >= 12 ? present(info) : FALSE;
			}
			if (previous && previous != HGDI_ERROR) SelectObject(dc, previous);
			if (dib) DeleteObject(dib);
			if (dc) DeleteDC(dc);
			return presented;
		});
		if (SUCCEEDED(submitted)) scene.CommitPresented();
		return submitted;
	}

	int RunShapeEditorOffscreenTest()
	{
		_CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
		_CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
		const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		if (FAILED(com)) return 2;
		if (FAILED(RenderPipeline::Initialize()))
		{
			CoUninitialize();
			return 3;
		}

		GraphicsDeviceResources graphics;
		if (!InitializeGraphicsDevice(graphics, false, false) || !graphics.d2dContext)
		{
			RenderPipeline::Shutdown();
			CoUninitialize();
			return 3;
		}

		RenderPipeline::DeviceEpoch referenceEpoch;
		referenceEpoch.generation = graphics.d2dGeneration;
		referenceEpoch.d2dDevice = graphics.d2dDevice;
		std::filesystem::create_directories(L"Build/shape-p34-ui");
		std::ofstream report("Build/shape-p34-ui/results.log");
		int checks = 0, failures = 0, scenes = 0, commits = 0;
		auto expect = [&](bool ok, const char* why, std::source_location where = std::source_location::current())
		{
			(void)Inkeys::Testing::Record(ok, why, where);
			++checks;
			if (!ok)
			{
				++failures;
				report<<"FAIL "<<why<<" case="<<scenes<<'\n';
			}
		};
		{
			// 真实推进组件的背景动画，防止高频 Move 反复把同目标反馈重置到起点。
			ColorPicker picker;
			auto& background = picker.Button(ColorPickerPart::Tone).button.pct;
			const UiAnimationAdvanceContextClass animation{.05, 1, true, false};
			// 输入只写悬停请求，视觉由渲染侧对账派生；ReconcileHover 即 Advance 开头的同一步，
			// 此处单独调用以保留下面手动推进背景动画的断言口径。
			picker.ButtonInput(ButtonPointerEvent::Move, ColorPickerPart::Tone);
			expect(background.tar == 0, "picker input only writes the hover request");
			picker.ReconcileHover();
			(void)UiAdvanceAnimation(background, animation);
			const double hoverProgress = background.progress;
			picker.ButtonInput(ButtonPointerEvent::Move, ColorPickerPart::Tone);
			picker.ReconcileHover();
			expect(hoverProgress > 0 && background.progress == hoverProgress
				&& background.tar == ButtonHoverOpacity && picker.CloseHoverStage() == ButtonHoverStageEnum::None,
				"picker repeated hover preserves progress and leaves untouched buttons idle");
			picker.SetHover(ColorPickerPart::Outside);
			picker.ReconcileHover();
			(void)UiAdvanceAnimation(background, animation);
			const double fadeProgress = background.progress;
			picker.SetHover(ColorPickerPart::Outside);
			picker.ReconcileHover();
			expect(fadeProgress > 0 && background.progress == fadeProgress && background.tar == 0,
				"picker repeated outside moves preserve the running fade");
			picker.ButtonInput(ButtonPointerEvent::Move, ColorPickerPart::Tone);
			picker.ReconcileHover();
			expect(background.tar == ButtonHoverOpacity && background.progress == 0,
				"picker reentry restarts hover after the host cleared its target");
			picker.Cancel();
			picker.ReconcileHover();
			expect(background.tar == 0, "picker cancellation retires its hovered target");
			picker.ButtonInput(ButtonPointerEvent::Move, ColorPickerPart::Tone);
			picker.ReconcileHover();
			expect(background.tar == ButtonHoverOpacity, "picker can hover again after cancellation");
		}
		{
			// 只经 Advance 接线（与形状编辑器生产调用相同，不手动 ReconcileHover）：每帧 Advance 开头读一次请求并对账。
			ColorPicker picker;
			auto& tone = picker.Button(ColorPickerPart::Tone).button.pct;
			auto& close = picker.Button(ColorPickerPart::Close).button.pct;
			const UiAnimationAdvanceContextClass animation{.05, 1, true, false};
			const auto advance = [&] { (void)picker.Advance({.05, 1, true, false, true, true}, true); };
			picker.SetHover(ColorPickerPart::Tone);
			expect(tone.tar == 0, "picker advance wiring: input only writes the request");
			advance();
			expect(tone.tar == ButtonHoverOpacity && close.tar == 0, "picker advance wiring: advance applies hover");
			picker.SetHover(ColorPickerPart::Close);
			advance();
			expect(tone.tar == 0 && close.tar == ButtonHoverOpacity, "picker advance wiring: advance switches hover");
			// 同一帧内离开又回到同一部位：序号变化重放进入（旧实现 Stop 后 Start），关闭键保持悬停目标。
			(void)UiAdvanceAnimation(close, animation);
			const double before = close.progress;
			picker.SetHover(ColorPickerPart::Outside);
			picker.SetHover(ColorPickerPart::Close);
			advance();
			expect(before > 0 && close.tar == ButtonHoverOpacity && close.progress == 0,
				"picker advance wiring: leave and return within a frame restarts hover");
			// 两帧之间经过另一个有悬停视觉的按钮再返回（色调→关闭→色调）：旧实现即时执行 Start(关闭)/Stop(色调)、Start(色调)/Stop(关闭)，
			// 关闭键的淡出从当前值重启、色调键的悬停从当前值重启；逐部位请求各自重放最后一条，结果相同。
			picker.SetHover(ColorPickerPart::Tone);
			advance();
			(void)UiAdvanceAnimation(close, animation); (void)UiAdvanceAnimation(tone, animation);
			const double closeFade = close.progress, toneHover = tone.progress;
			picker.SetHover(ColorPickerPart::Close);
			picker.SetHover(ColorPickerPart::Tone);
			advance();
			expect(closeFade > 0 && toneHover > 0 && close.tar == 0 && close.progress == 0
				&& tone.tar == ButtonHoverOpacity && tone.progress == 0,
				"picker advance wiring: passing through another hover button restarts both buttons");
			picker.SetHover(ColorPickerPart::Outside);
			advance();
			expect(close.tar == 0 && tone.tar == 0, "picker advance wiring: advance clears hover");
			// 宿主帧首已对账：同帧 Advance 不再读第二次，其间的新请求留到下一帧。
			picker.ReconcileHover();
			picker.SetHover(ColorPickerPart::Tone);
			advance();
			expect(tone.tar == 0, "picker advance after host reconcile does not read the request again");
			advance();
			expect(tone.tar == ButtonHoverOpacity, "picker next advance applies the deferred request");
		}
		{
			ShapeContactGesture gesture;
			const ShapeContactGesture::Key first{1,7}, second{2,7};
			expect(gesture.Add(first,{0,0},true) && gesture.Add(second,{100,0},true),"same contact id on different sources is independent");
			gesture.Update(second,{0,200});
			expect(std::abs(gesture.Current().scale-2)<.001f && std::abs(gesture.Current().rotation-1.5707963f)<.001f,"two contacts resolve uniform scale and rotation");
			const auto before=gesture.Current(); gesture.Remove(first);
			expect(gesture.Current().translation==before.translation && gesture.Current().scale==before.scale,"lifting first finger does not jump");
			gesture.Update(second,{20,220});
			expect(std::abs(gesture.Current().translation.x-before.translation.x-20)<.001f && std::abs(gesture.Current().translation.y-before.translation.y-20)<.001f,"remaining finger continues panning after topology change");
			gesture.Reset(); gesture.Add(first,{0,0},false); gesture.Add(second,{100,0},false); gesture.Update(second,{0,200});
			expect(gesture.Current().rotation==0 && std::abs(gesture.Current().scale-2)<.001f,"3D contact transform rejects rotation but permits scale");
			const auto raw=gesture.Current(); (void)gesture.Predicted(second,{20,220});
			expect(gesture.Current().translation==raw.translation && gesture.Current().scale==raw.scale,"forecast copy cannot alter real contact transform");
			ShapeUiSnapshot state; state.predictionMode=2;
			ShapeDragPredictor predictor; predictor.Begin(first,{0,0},10,state);
			bool predicted=false; for(int i=1;i<40;++i) predicted|=predictor.Move({static_cast<float>(i*8),0},10+i*.008).has_value();
			expect(predicted,"editor uses drawing model to forecast a real moving contact");
			(void)predictor.Move({312,0},10.312); expect(predictor.ready,"duplicate timestamp does not poison future prediction");
			(void)predictor.Move({312,0},11); predicted=false;
			for(int i=1;i<40;++i) predicted|=predictor.Move({static_cast<float>(312+i*8),0},11+i*.008).has_value();
			expect(predicted,"prediction resumes after a genuine stationary pause");
			state.predictionMode=0; predictor.Begin(first,{0,0},20,state);
			expect(!predictor.Move({100,0},20.01),"disabled drawing prediction also disables editor prediction");
		}
		// 复用现有无窗口CPU事务测试，UI3命令同时验证辅助开关真实的一条Replace及撤销/重做。
		if (Inkeys::Testing::TakeShard()) expect(RunShapeDocumentProductionTest() == 0, "production shape journal auxiliary toggles, undo and redo pass");
		expect(ShapeRgbToUiColor(0x1E8CDCu) == RGB(30, 140, 220) && UiColorToShapeRgb(RGB(30, 140, 220)) == 0x1E8CDCu,
			"shape RGB and UI COLORREF keep explicit red and blue channels");
		expect(ShapeRgbToUiColor(0x1E8CDCu) != RGB(220, 140, 30) && UiColorToShapeRgb(RGB(30, 140, 220)) != 0xDC8C1Eu,
			"red-blue-swapped negative color fixture is rejected");
		// 容量为零的发布端模拟QueueFull，验证已开始手势的终结不会丢失或持续唤醒。
		for (auto terminal : {ShapeUiActionKind::CommitEdit, ShapeUiActionKind::CancelEdit, ShapeUiActionKind::CloseEditor,
			ShapeUiActionKind::ConstructionComplete, ShapeUiActionKind::ConstructionCancel, ShapeUiActionKind::ConstructionForward})
		{
			auto state = std::make_shared<ShapeUiSnapshot>();
			state->identity.session = 77;
			state->identity.objectId[0] = 1;
			const bool construction = terminal == ShapeUiActionKind::ConstructionComplete || terminal == ShapeUiActionKind::ConstructionCancel
				|| terminal == ShapeUiActionKind::ConstructionForward;
			// 生产构造快照仅有身份和步骤状态，不包含可编辑 object。
			if (construction)
			{
				state->construction.active = true;
				state->construction.preset = PresetKind::Arc;
				state->construction.totalSteps = 2;
				state->construction.canForward = true;
			}
			else
			{
				state->object = ShapeObject{};
				state->object->id = state->identity.objectId;
			}
			bool full = false;
			std::vector<ShapeUiAction> accepted;
			ShapeIntentSender sender{[&](const ShapeUiAction& action)
			{
				if (full) return Bridge::CommandResult::QueueFull;
				accepted.push_back(action);
				return Bridge::CommandResult::Accepted;
			}, [&]
			{
				return state;
			}};
			if (!construction)
			{
				ShapeUiAction begin;
				begin.kind = ShapeUiActionKind::BeginEdit;
				begin.identity = state->identity;
				expect(sender.Send(begin), "capacity fixture first accepts BeginEdit");
			}
			const std::size_t expected = construction ? 1 : 2;
			full = true;
			ShapeUiAction finish;
			finish.kind = terminal;
			finish.identity = state->identity;
			expect(sender.Send(finish), "QueueFull retains one terminal intent");
			for (unsigned revision = 1; revision <= 128; ++revision)
			{
				finish.identity.generation = revision;
				expect(sender.Send(finish), "same-scene generation changes coalesce to one bounded terminal slot");
			}
			const auto now = std::chrono::steady_clock::now();
			expect(sender.Tick(now) != std::chrono::steady_clock::time_point::max(), "pending terminal alone requests a finite worker tick");
			full = false;
			expect(sender.Tick(now) == std::chrono::steady_clock::time_point::max() && accepted.size() == expected && accepted.back().kind == terminal,
				"restored capacity delivers terminal once and allows worker sleep");
			full = true;
			expect(sender.Send(finish), "second terminal can become pending");
			++state->identity.session;
			full = false;
			expect(sender.Tick(now) == std::chrono::steady_clock::time_point::max() && accepted.size() == expected,
				"old-session pending terminal never crosses a new editor or construction session");
			const auto sleeping = sender.Tick(now);
			if (construction) for (int changed = 0; changed < 7; ++changed)
			{
				state->identity = finish.identity; state->construction.active = true;
				full = true; expect(sender.Send(finish), "construction identity fixture retains pending intent");
				switch (changed)
				{
				case 0: ++state->identity.documentGeneration; break;
				case 1: ++state->identity.displayGeneration; break;
				case 2: ++state->identity.workspace; break;
				case 3: state->identity.pageId[0] ^= 1; break;
				case 4: ++state->identity.pageIndex; break;
				case 5: state->identity.objectId[0] ^= 1; break;
				case 6: state->construction.active = false; break;
				}
				full = false;
				expect(sender.Tick(now) == sleeping && accepted.size() == expected,
					"retired construction scene, object or inactive session never receives a pending terminal");
			}
		}

		auto now = std::chrono::steady_clock::now();
		BarStyleClass style;
		SetThemeStyleSource(&style);
		// 对照完整旧内联公式：主题过渡、缩放、半透明入场和悬停/按下中途均逐像素一致。
		for (double weight : {0.0, .5, 1.0}) for (int state = 0; state < 3; ++state) for (bool moving : {false, true})
		{
			UIRendering thumbRenderer; FrameTarget thumbTarget{thumbRenderer};
			expect(SUCCEEDED(thumbTarget.Ensure(referenceEpoch, 256, 128)), "Thumb regression target initializes");
			auto* dc = thumbTarget.DeviceContext();
			if (!dc) continue;
			const FLOAT zoom = static_cast<FLOAT>(1 + weight);
			const double panelScale = moving ? .63 : 1.0, thumbScale = moving ? .89 : 1.0;
			const double progress = moving ? UiApplyCurve(UiCurveEnum::EaseOutCubic, .5) : 1.0;
			const double accentOpacity = 1 + (state == 1 ? -.10 : state == 2 ? -.20 : 0) * progress;
			const double centerDiameter = 12 + (state == 1 ? 2 : state == 2 ? -2 : 0) * progress;
			const double opacity = moving ? .37 : 1.0;
			const COLORREF surface = MixUiColor(RGB(19, 23, 27), RGB(251, 251, 251), moving ? .31 : weight);
			const COLORREF accent = GetThemeColor(weight < 1 ? ThemeModeEnum::Dark : ThemeModeEnum::Light, ThemeColorEnum::Accent);
			const FLOAT diameterPx = static_cast<FLOAT>(20 * panelScale * thumbScale * zoom);
			const FLOAT centerPx = static_cast<FLOAT>(centerDiameter) * static_cast<FLOAT>(panelScale * thumbScale) * zoom;
			thumbRenderer.SetFrameZoom(zoom);
			thumbTarget.BeginFrame(dc, {0, 0, 256, 128});
			SliderThumbStyle thumbStyle;
			thumbStyle.centerPx = {64, 64};
			thumbStyle.outerDiameterPx = diameterPx;
			thumbStyle.centerDiameterPx = centerPx;
			thumbStyle.accentOpacity = accentOpacity;
			thumbStyle.lightWeight = weight;
			thumbStyle.opacity = opacity;
			thumbStyle.frameThicknessPx = static_cast<FLOAT>(panelScale * zoom);
			thumbStyle.surfaceColor = surface;
			thumbStyle.accentColor = accent;
			DrawSliderThumb(thumbRenderer, dc, thumbStyle);
			const auto darkFill = MixUiColor(GetThemeColor(ThemeModeEnum::Dark, ThemeColorEnum::Surface),
				GetThemeColor(ThemeModeEnum::Dark, ThemeColorEnum::TextPrimary), .20);
			const auto darkFrame = MixUiColor(darkFill, GetThemeColor(ThemeModeEnum::Dark, ThemeColorEnum::TextPrimary), .12);
			const auto lightFrame = MixUiColor(GetThemeColor(ThemeModeEnum::Light, ThemeColorEnum::Surface),
				GetThemeColor(ThemeModeEnum::Light, ThemeColorEnum::TextPrimary), ThemeMaterial::LightSliderThumbBorderOpacity);
			const auto oldCircle = [&](COLORREF color, FLOAT radius)
			{
				if (radius > 0) if (auto* brush = thumbRenderer.ContentSolidBrush(color, opacity))
					dc->FillEllipse(D2D1::Ellipse({192, 64}, radius, radius), brush);
			};
			const FLOAT radius = diameterPx / 2.0F;
			oldCircle(MixUiColor(darkFrame, lightFrame, weight), radius);
			oldCircle(MixUiColor(darkFill, RGB(255, 255, 255), weight),
				(std::max)(0.0F, radius - static_cast<FLOAT>(panelScale * zoom)));
			oldCircle(MixUiColor(surface, accent, accentOpacity), (std::min)(radius * .70F, centerPx / 2.0F));
			thumbTarget.FinishDrawCommands(dc);
			expect(SUCCEEDED(thumbTarget.EndFrame(dc)), "Thumb regression draw completes");
			const auto pixels = ReadEditorPixels(thumbTarget, {256, 128});
			bool identical = !pixels.empty();
			for (int y = 0; y < 128 && identical; ++y) for (int x = 0; x < 128; ++x)
			{
				const auto offset = (static_cast<size_t>(y) * 256 + x) * 4;
				if (std::memcmp(pixels.data() + offset, pixels.data() + offset + 128 * 4, 4) != 0) identical = false;
			}
			expect(identical, "complete old Thumb formula matches helper pixels including center, animated stroke, alpha and intermediate material");
		}

		style.backgroundOpacity = 0;
		style.contentOpacity = 100;

		for (bool dark : {false, true}) for (const wchar_t* language : {L"zh-CN", L"zh-TW", L"en-US"}) for (float scale : {.75f, 1.f, 1.5f,
			2.f}) for (unsigned presetIndex = 0; presetIndex <= static_cast<unsigned>(PresetKind::Pyramid); ++presetIndex)
		{
			if (!Inkeys::Testing::TakeShard()) continue;
			++scenes;
			style.darkStyle = dark;
			expect(I18n::load(1, L"JSON", language), "language resources load");
			const auto preset = static_cast<PresetKind>(presetIndex);
			ToolSpec tool;
			tool.preset = preset;
			tool.creationMode = DefaultCreationMode(preset);
			tool.sides = 5;
			ShapeStyle shapeStyle;
			shapeStyle.width = 4*scale;
			shapeStyle.strokeRgb = shapeStyle.fillRgb = 0x1E8CDCu;
			shapeStyle.strokeOpacity = shapeStyle.fillOpacity = .6f;
			if (preset == PresetKind::Circle) shapeStyle.auxiliary = Auxiliary::Center;
			Construction construction;
			construction.tool = tool;
			construction.start = {130*scale, 150*scale};
			construction.end = {300*scale, 250*scale};
			if (GetToolCapabilities(preset).points) construction.parameters = VertexConstruction{{{130*scale, 130*scale}, {310*scale, 150*scale},
				{280*scale, 280*scale}, {180*scale, 200*scale}}};
			else if (preset == PresetKind::Arc || preset == PresetKind::Sector) construction.parameters = ArcConstruction{4.3f};
			else if (preset == PresetKind::Cuboid || preset == PresetKind::Cube) construction.parameters = SolidConstruction{-120*scale,{120*scale,120*scale}};
			else if (preset >= PresetKind::Cylinder) construction.parameters = SolidConstruction{-120*scale,{120*scale,120*scale}};
			ObjectId id{};
			id[0] = 1;
			id[1] = static_cast<unsigned char>(presetIndex+1);
			auto object = MakeConstructedShape(construction, shapeStyle, id, 1);
			expect(object.has_value(), "approved preset yields editable construction");
			if (!object) continue;
			auto snapshot = std::make_shared<ShapeUiSnapshot>();
			snapshot->object = *object;
			snapshot->identity.session = 1;
			snapshot->identity.generation = 1;
			snapshot->identity.objectId = id;
			snapshot->identity.objectRevision = 1;
			snapshot->identity.documentGeneration = 1;
			snapshot->identity.displayGeneration = 1;
			snapshot->canvasOriginX = -1200;
			snapshot->canvasOriginY = -300;
			snapshot->displayScale = scale;
			snapshot->handles = BuildEditHandles(*object, {scale}, &snapshot->frameRect);
			GeometryResult geometry;
			expect(BuildGeometry(*object, geometry, {scale}), "production geometry builds");
			snapshot->bounds = geometry.bounds;
			expect(snapshot->frameRect.valid, "every preset publishes the shared gapped frame");
			expect(std::count_if(snapshot->handles.begin(), snapshot->handles.end(), [](const EditHandle& h)
			{
				return h.kind == EditHandleKind::Scale;
			}) == (preset >= PresetKind::Cuboid ? 4 : 0), "only solids expose four frame corners; planar frames have no scale handles");
			LayerTestShapeEditor scene{graphics};
			std::vector<ShapeUiAction> actions;
			scene.SetActionSink([&](const auto& action)
			{
				actions.push_back(action);
			});
			const RECT work{-1200, -300, static_cast<LONG>(-1200+900*scale), static_cast<LONG>(-300+700*scale)};
			scene.Configure(snapshot, work, {});
			now += std::chrono::milliseconds(17); scene.Advance(now);
			for (unsigned id = 1; id<Count; ++id) if (id != Rotate)
				expect(scene.impl_->x[id].IsSame() && scene.impl_->y[id].IsSame(), "first frame places every member directly at its target, including hidden members");
			for (size_t di = 0; di<scene.impl_->dividers.size(); ++di)
			{
				const auto& d = *scene.impl_->dividers[di];
				expect(scene.impl_->dividerX[di].IsSame() && scene.impl_->dividerY[di].IsSame(), "first-frame divider position equals target");
				expect(d.button.w.val == 1 && d.button.h.val == ButtonOneSideDip-4 && d.button.frameLightColor == UiFrameLightColorEnum::Frame
					&& !d.button.framePrimaryLightEnabled && d.button.frameCursorLightIntensityScale == BarUiDividerCursorLightIntensity
					&& d.button.framePct->val == 0
					&& d.button.fill->val == GetThemeColor(ThemeColorEnum::Divider)
					&& d.button.frame->val == GetThemeColor(ThemeColorEnum::Divider), "divider parameters and color equal GeometryAttribute SingleRow template");
			}
			expect(scene.impl_->toolbarMotion.Active() && scene.impl_->toolbarMotion.Geometry() == 0, "new session opens using compact panel motion");
			// 同一实例切换主题，不能仅验证重新构造时的分隔线默认色。
			style.darkStyle = !dark; now += std::chrono::milliseconds(17); scene.Advance(now);
			for (const auto& d : scene.impl_->dividers) expect(d->button.fill->val == GetThemeColor(ThemeColorEnum::Divider)
				&& d->button.frame->val == GetThemeColor(ThemeColorEnum::Divider)
				&& d->button.lightMaterial == GetThemeLightWeight(), "theme switch updates divider fill, frame and material in place");
			style.darkStyle = dark; now += std::chrono::milliseconds(17); scene.Advance(now);
			for (int frame = 0; frame<70; ++frame)
			{
				now += std::chrono::milliseconds(17);
				scene.Advance(now);
			}
			expect(scene.Visible(), "editor opens with shared animation");
			expect(!scene.AnimationActive(), "settled editor allows render sleep");
			bool selectedIcon = false;
			for (unsigned id = Style; id<Thickness; ++id)
			{
				const auto& b = *scene.impl_->buttons[id];
				if (b.state->state != WidgetState::Selected) continue;
				selectedIcon = true;
				expect(b.icon.color1->val == GetThemeColor(ThemeColorEnum::Accent)
					&& b.icon.color2->val == GetThemeColor(ThemeColorEnum::Accent)
					&& b.name.color.val == GetThemeColor(ThemeColorEnum::Accent), "selected editor icon and text use the common Accent role");
			}
			expect(selectedIcon, "selected-icon assertion exercises a selected production button");
			for (const auto& b : scene.impl_->buttons) if (b) expect(b->button.lightMaterial == GetThemeLightWeight(), "every button shares the frame light-material weight");
			for (const auto& swatch : scene.impl_->swatchSurfaces) expect(swatch.lightMaterial == GetThemeLightWeight(), "every swatch shares the frame light-material weight");
			expect(scene.impl_->colorPicker.Shape(ColorPickerPart::Preview)->lightMaterial == GetThemeLightWeight() && scene.impl_->colorPicker.Shape(ColorPickerPart::HoldHint)->lightMaterial == GetThemeLightWeight(), "picker shapes share the frame light-material weight");
			if (!dark)
			{
				const auto& b = scene.impl_->buttons[Pattern+1]->button;
				auto material = ThemeMaterial::Resolve(b.lightMaterial, b.fill->val, b.frame->val);
				material.edgeLight = ThemeMaterial::ObjectEdgeLight(material.lightWeight, b.frame->val);
				const auto lighting = ThemeMaterial::ResolveCursorLighting(material, RGB(0, 0, 0), 0);
				expect(lighting.color == ThemeMaterial::LightColor(ThemeMaterial::ColorRole::EdgeLight)
					&& std::abs(lighting.diffuseOpacity-ThemeMaterial::LightFrameDiffuseOpacity)<.000001
					&& material.primaryLightRadiusScale == ThemeMaterial::LightPrimaryRadiusScale
					&& material.cursorLightRadiusScale == ThemeMaterial::LightCursorRadiusScale, "light editor button resolves light-theme point-light color, diffuse and radii");
			}
			expect(SUCCEEDED(scene.EnsureDeviceResources()), "Draw3 epoch creates private editor target");
			unsigned nontransparent = 0;
			SIZE receipt{};
			auto sink = [&](SIZE size)->BOOL
			{
				expect(scene.TargetBitmap() && size.cx>0 && size.cy>0, "layer sink receives a rasterized Draw3 bitmap and extent");
				receipt = size;
				++commits;
				return TRUE;
			};
			auto present = [&]()
			{
				// 与生产层同序：布局改变块尺寸后，先重建当前target，不能读取旧目标外的零像素。
				const HRESULT resource = scene.EnsureDeviceResources();
				if (FAILED(resource)) return resource;
				// 绘制只读：Draw 前后对编辑器登记表采样必须一致（纯度报告为空）。
				(void)scene.impl_->visualRegistry.Prepare();
				const HRESULT hr = scene.Present(sink);
				const auto purity = scene.impl_->visualRegistry.VerifyPurity();
				for (const auto& id : purity.mismatched) report<<"PURITY "<<scene.impl_->visualRegistry.NameOf(id)<<'\n';
				expect(purity.Pure(), "editor visual registry stays pure across Draw");
				if (FAILED(hr)) return hr;
				const auto targetSize = scene.TargetBitmap()->GetPixelSize();
				const RECT bounds = scene.Bounds();
				expect(receipt.cx == bounds.right-bounds.left && receipt.cy == bounds.bottom-bounds.top &&
					targetSize.width >= static_cast<UINT>(receipt.cx) && targetSize.height >= static_cast<UINT>(receipt.cy),
					"logical layer extent equals this frame crop and fits the allocated tile");
				const auto pixels = ReadEditorPixels(scene, receipt);
				expect(pixels.size() == static_cast<size_t>(receipt.cx)*receipt.cy*4, "actual committed layer bitmap can be read after EndDraw");
				nontransparent = 0;
				for (size_t pixel = 3; pixel<pixels.size(); pixel += 4) if (pixels[pixel])++nontransparent;
				if (scene.impl_->appliedContentOpacity<.99) return hr;
				// 低透明度矩阵另测alpha，字形证据要求不透明像素。
				const auto& candidate = scene.impl_->candidate;
				if(candidate.snapshot && candidate.snapshot->drawingPreview) {
					// 首笔只读提示不画工具栏；验证真实斜杠像素，不能用旧编辑器控件坐标取样。
					expect(nontransparent>0 && nontransparent<500 && scene.impl_->handles.empty()&&!scene.impl_->toolbarMotion.Visible(),"read-only preview source contains marks instead of editor chrome");return hr;
				}
				auto glyph = [&](unsigned id, bool word, COLORREF expected)
				{
					const ButtonClass& button = id == Tone ? scene.impl_->colorPicker.Button(ColorPickerPart::Tone) : static_cast<ButtonClass&>(*scene.impl_->buttons[id]);
					const double z = candidate.scale;
					D2D1_RECT_F dip = word ? D2D1_RECT_F{static_cast<float>(button.name.inhX+3), static_cast<float>(button.name.inhY+3),
						static_cast<float>(button.name.inhX+button.name.w.val-3),
						static_cast<float>(button.name.inhY+button.name.h.val-3)} : D2D1_RECT_F{static_cast<float>(button.icon.inhX),
						static_cast<float>(button.icon.inhY), static_cast<float>(button.icon.inhX+button.icon.w.val), static_cast<float>(button.icon.inhY+button.icon.h.val)};
					const auto pose = candidate.poses[EditorPanel(id)];
					if (id != Rotate) dip = EditorRect(pose.Apply(EditorRect(dip)));
					const bool badge = id >= Swatch && id<Tone;
					const std::optional<COLORREF> badgeBase = badge ? std::optional<COLORREF>(RGB(0, 200, 129)) : std::nullopt;
					if (badge)
					{
						// 原colorSelect白勾位于固定绿色圆内；裁掉外圈，不能按主题选中底块推算细线覆盖。
						const float insetX = (dip.right-dip.left)/4, insetY = (dip.bottom-dip.top)/4;
						dip.left += insetX;
						dip.right -= insetX;
						dip.top += insetY;
						dip.bottom -= insetY;
					}
					D2D1_RECT_F rect{static_cast<float>(dip.left*z), static_cast<float>(dip.top*z), static_cast<float>(dip.right*z), static_cast<float>(dip.bottom*z)};
					const POINT blank{static_cast<LONG>((id == Rotate ? button.button.inhX+button.button.w.val/2 : pose.x+(button.button.inhX+button.button.w.val/2)*pose.scale)*z),
						static_cast<LONG>((id == Rotate ? button.button.inhY+2 : pose.y+(button.button.inhY+2)*pose.scale)*z)};
					if (id == Rotate)
					{
						// 上层色板/取色器按既定z序遮住控制点时，不能要求读取下层图标的像素。
						const auto covers = [&](D2D1_RECT_F layer) { return layer.left*z<=rect.left && layer.top*z<=rect.top && layer.right*z>=rect.right && layer.bottom*z>=rect.bottom && Inside(layer,blank.x/z,blank.y/z); };
						if ((candidate.pickerLayer && covers(candidate.picker)) || (candidate.paletteLayer && covers(candidate.colors)) || (candidate.sidesLayer && covers(candidate.parameters))) {
							expect(blank.x>=0 && blank.y>=0 && blank.x<receipt.cx && blank.y<receipt.cy && pixels[(static_cast<size_t>(blank.y)*receipt.cx+blank.x)*4+3]>1,"occluding popup has actual rendered coverage above the rotation handle"); return;
						}
					}
					const auto evidence = InspectEditorGlyph(pixels, receipt, rect, blank, expected, badgeBase);
					if (id==Rotate && scenes==322 && !(evidence.pixels>=2 && evidence.peak>.30)) {
						report<<"ROTATE_DIAGNOSTIC bounds="<<candidate.bounds.left<<','<<candidate.bounds.top<<" toolbar="<<candidate.toolbar.left<<','<<candidate.toolbar.top<<','<<candidate.toolbar.right<<','<<candidate.toolbar.bottom<<" colors="<<candidate.colors.left<<','<<candidate.colors.top<<','<<candidate.colors.right<<','<<candidate.colors.bottom<<" picker="<<candidate.picker.left<<','<<candidate.picker.top<<','<<candidate.picker.right<<','<<candidate.picker.bottom<<" opacity="<<candidate.opacity<<" edit="<<scene.impl_->editOpacity.val<<" glyph="<<button.icon.inhX<<','<<button.icon.inhY<<" transform="<<candidate.snapshot->object->transform.m11<<','<<candidate.snapshot->object->transform.m12<<'\n';
						(void)SaveEditorPng(L"Build/shape-p34-ui/rotate-diagnostic-322.png",pixels.data(),receipt.cx,receipt.cy,receipt.cx*4);
					}

					if (!(evidence.pixels >= 2 && evidence.peak>.30)) report<<"GLYPH id="<<id<<" word="<<word<<" count="<<evidence.pixels<<" peak="<<evidence.peak<<" width="<<rect.right-rect.left<<" height="<<rect.bottom-rect.top<<" rect="<<rect.left<<','<<rect.top<<" bg="<<blank.x<<','<<blank.y<<" bgRgb="<<EditorPixelRgb(pixels, receipt, blank.x, blank.y)[0]<<','<<EditorPixelRgb(pixels, receipt, blank.x, blank.y)[1]<<','<<EditorPixelRgb(pixels, receipt, blank.x, blank.y)[2]<<'\n';
					expect(evidence.pixels >= 2 && evidence.peak>.30,
						word ? "actual emitted side number has foreground ink beyond selected background" : "actual emitted SVG has foreground ink beyond alpha1 hit region and selected background");
					const D2D1_RECT_F empty{0, 0, static_cast<float>(20*z), static_cast<float>(20*z)};
					const auto negative = InspectEditorGlyph(pixels, receipt, empty, {1, 1}, expected, badgeBase);
					expect(negative.pixels == 0, "glyph oracle rejects an actual blank source crop");
					if (badge)
					{
						const double cy = pose.y+(button.button.inhY+button.button.h.val/2)*pose.scale;
						const D2D1_RECT_F padding{static_cast<float>((pose.x+(button.button.inhX+2)*pose.scale)*z), static_cast<float>((cy-2*pose.scale)*z),
							static_cast<float>((pose.x+(button.button.inhX+4)*pose.scale)*z), static_cast<float>((cy+2*pose.scale)*z)};
						const auto baseOnly = InspectEditorGlyph(pixels, receipt, padding, blank, expected, badgeBase);
						expect(baseOnly.pixels == 0, "badge white-stroke oracle rejects the real selected button background without its SVG");
					}
					if (id == Rotate)
					{
						const auto surface = EditorPixelRgb(pixels, receipt, blank.x, blank.y);
						const auto theme = dark ? MixUiColor(GetThemeColor(ThemeModeEnum::Dark, ThemeColorEnum::Surface),
							GetThemeColor(ThemeModeEnum::Dark, ThemeColorEnum::TextPrimary), .20) : RGB(255, 255, 255);
						expect(surface[0] >= 0 && std::abs(surface[0]-GetRValue(theme))<14 && std::abs(surface[1]-GetGValue(theme))<14
							&& std::abs(surface[2]-GetBValue(theme))<14, "rotation control uses the shared Thumb outer fill rather than alpha1 hit coverage");
					}
				};
				for (unsigned id = Style; id<Thickness; ++id) if (candidate.buttons[id].visible) glyph(id, false, scene.impl_->buttons[id]->icon.color1->val);
				for (const auto& h : snapshot->handles) if (h.kind == EditHandleKind::Rotate) glyph(Rotate, false, scene.impl_->buttons[Rotate]->icon.color1->val);
				for (unsigned id = Sides; id<Swatch; ++id) if (candidate.buttons[id].visible) glyph(id, true, scene.impl_->buttons[id]->name.color.val);
				for (unsigned bit = 0; bit<AuxiliaryBits.size(); ++bit) if (candidate.buttons[Aux+bit].visible)
				{
					const auto& button = *scene.impl_->buttons[Aux+bit];
					expect(button.name.enable.val && button.name.content.GetVal() == ShapeAuxiliaryLabel(AuxiliaryBits[bit],preset)
						&& scene.impl_->renderer.MeasureText(button.name.content.GetVal(),button.name.size.val).width <= button.name.w.val+.5
						&& button.button.w.val > ButtonOneSideDip,"floating auxiliary entry reserves a real measured label slot beside its icon");
					glyph(Aux+bit,false,button.icon.color1->val); glyph(Aux+bit,true,button.name.color.val);
				}
				if (scene.impl_->colorOpen.load())
				{
					if (candidate.pickerLayer) glyph(Tone, false, scene.impl_->colorPicker.Button(ColorPickerPart::Tone).icon.color1->val);
					for (unsigned id = Color; id<Tone; ++id) if (id == Color || id >= Swatch)
					{
						const auto& b = *scene.impl_->buttons[id];
						const auto& cell = candidate.buttons[id].boundsDip;
						const double cx = (cell.left+cell.right)/2, cy = (cell.top+cell.bottom)/2;
						const auto color = EditorPixelRgb(pixels, receipt, static_cast<int>(cx*candidate.scale), static_cast<int>(cy*candidate.scale));
						// 取色器可以覆盖下层色块，遮挡处检查前景绘制和命中归属。
						if ((candidate.pickerLayer && Inside(candidate.picker, cx, cy))
							|| (id == Color && candidate.paletteLayer && Inside(candidate.colors, cx, cy)))
						{
							const POINT point{candidate.bounds.left + static_cast<LONG>(cx*candidate.scale),
								candidate.bounds.top + static_cast<LONG>(cy*candidate.scale)};
							const auto hit = scene.impl_->Hit(candidate, point);
							expect(color[0] >= 0 && hit.occupied && hit.button != id,
								"overlapping popup paints and intercepts the covered swatch");
							continue;
						}
						const auto expected = id == Color ? candidate.pickerColor : GetPresetColor(static_cast<BarThemePresetColorEnum>(id-Swatch));
						if (id >= Swatch && b.state->state == WidgetState::Selected) glyph(id, false, RGB(255, 255, 255));
						else
						{
							const bool rgb = color[0] >= 0 && std::abs(color[0]-GetRValue(expected))<14 && std::abs(color[1]-GetGValue(expected))<14
								&& std::abs(color[2]-GetBValue(expected))<14;
							if (!rgb) report<<"COLOR id="<<id<<" x="<<cx*candidate.scale<<" y="<<cy*candidate.scale<<" actual="<<color[0]<<','<<color[1]<<','<<color[2]<<" expected="<<int(GetRValue(expected))<<','<<int(GetGValue(expected))<<','<<int(GetBValue(expected))<<'\n';
							expect(rgb, "actual swatch center keeps its theme RGB color and never aliases the gray frame brush");
						}
					}
				}
				if (scale == 1 && std::wstring(language) == L"zh-CN" && scene.impl_->colorOpen.load() && !pixels.empty())
				{
					const auto image = std::filesystem::path(L"Build/shape-p34-ui")/(L"editor-"+std::to_wstring(presetIndex)+(dark ? L"-dark.png" : L"-light.png"));
					expect(SaveEditorPng(image, pixels.data(), receipt.cx, receipt.cy, receipt.cx*4), "production editor source emits PNG evidence");
				}
				return hr;
			};
			expect(SUCCEEDED(present()), "editor shared draw GetDC ReleaseDC EndDraw transaction succeeds");
			scene.CommitPresented();
			expect(nontransparent>100, "actual emitted editor bitmap contains controls");
			for(const auto& h : snapshot->handles) if(h.kind==EditHandleKind::Rotate) {
				const auto& frame=scene.impl_->presented;
				const double cx=(snapshot->canvasOriginX+h.position.x-frame.bounds.left)/scale,cy=(snapshot->canvasOriginY+h.position.y-frame.bounds.top)/scale;
				expect(frame.toolbar.right<=cx-14 || frame.toolbar.left>=cx+14 || frame.toolbar.bottom<=cy-14 || frame.toolbar.top>=cy+14,"settled toolbar leaves the full rotation control visible and operable");
			}
			if(preset==PresetKind::Circle && scale==1 && dark && std::wstring(language)==L"zh-CN") {
				const auto visual=ResolveEditorFrame(*snapshot,scene.Bounds(),scale);const auto& rect=visual.rounded.rect;
				bool covered=true;for(const D2D1_POINT_2F q:std::array<D2D1_POINT_2F,4>{{{rect.left,rect.top},{rect.right,rect.top},{rect.right,rect.bottom},{rect.left,rect.bottom}}}) {
					const auto v=visual.transform.TransformPoint(q);covered&=v.x>=3&&v.y>=3&&v.x+3<=receipt.cx&&v.y+3<=receipt.cy;
				}
				expect(covered,"circle frame bounds include thick decorative corner stroke and antialias fringe");
			}
			if(preset==PresetKind::Rectangle && scale==1 && dark && std::wstring(language)==L"zh-CN") {
				// 换边只改变UI起点；旋转必须围绕真实中心跟随指针，不能减去原顶部偏移。
				const auto& f=snapshot->frameRect;const auto center=ApplyTransform(snapshot->object->transform,{(f.left+f.right)/2,(f.top+f.bottom)/2});
				for(unsigned side:{1u,2u,3u}) {
					scene.impl_->handleDockSide=side;scene.Configure(snapshot,work,{});now+=std::chrono::milliseconds(17);scene.Advance(now);expect(SUCCEEDED(present()),"side dock rotation frame presents");scene.CommitPresented();
					const auto& hs=scene.impl_->presented.visualHandles;const auto r=std::find_if(hs.begin(),hs.end(),[](const auto& h){return h.kind==EditHandleKind::Rotate;});if(r==hs.end())continue;
					const POINT down{static_cast<LONG>(snapshot->canvasOriginX+r->position.x),static_cast<LONG>(snapshot->canvasOriginY+r->position.y)};
					const Vec2 localDown{static_cast<float>(down.x-snapshot->canvasOriginX),static_cast<float>(down.y-snapshot->canvasOriginY)};
					const POINT end{snapshot->canvasOriginX+static_cast<LONG>(center.x-(localDown.y-center.y)),snapshot->canvasOriginY+static_cast<LONG>(center.y+(localDown.x-center.x))};
					const auto priorSink=scene.impl_->actionSink;std::vector<ShapeUiAction> trajectory;scene.SetActionSink([&](const auto& action){trajectory.push_back(action);});
					scene.Pointer(WM_LBUTTONDOWN,down,true,scene.PresentedGeneration());scene.Pointer(WM_MOUSEMOVE,end,true,scene.PresentedGeneration());
					expect(!trajectory.empty()&&std::hypot(trajectory.front().down.x-localDown.x,trajectory.front().down.y-localDown.y)<.01,"side-docked rotate starts at actual visual pointer");
					EditSession turn;if(!trajectory.empty()&&turn.Begin(*snapshot->object,r->id,trajectory.front().down)&&turn.Preview(trajectory.back().point,2)) {
						const auto result=turn.Candidate();expect(result&&std::abs(std::atan2(result->transform.m12,result->transform.m11)-std::atan2(snapshot->object->transform.m12,snapshot->object->transform.m11)-1.57079632679)<.03,"side-docked quarter circle produces quarter turn");
					}
					scene.CancelPointer();scene.SetActionSink(priorSink);
				}
				scene.impl_->handleDockSide=0;scene.Configure(snapshot,work,{});now+=std::chrono::milliseconds(17);scene.Advance(now);expect(SUCCEEDED(present()),"restore dock after rotation trajectory");scene.CommitPresented();
			}
			if(preset==PresetKind::Ellipse && scale==1 && dark && std::wstring(language)==L"zh-CN") {
				auto foci=std::make_shared<ShapeUiSnapshot>(*snapshot);foci->object->style.auxiliary=foci->object->style.auxiliary|Auxiliary::Foci;++foci->identity.generation;
				scene.Configure(foci,work,{});for(int i=0;i<30;++i){now+=std::chrono::milliseconds(17);scene.Advance(now);}expect(SUCCEEDED(present()),"paired auxiliary foci render");scene.CommitPresented();
				std::vector<EditHandle> real,visual;for(const auto& h:foci->handles)if(h.kind==EditHandleKind::Focus)real.push_back(h);for(const auto& h:scene.impl_->presented.visualHandles)if(h.kind==EditHandleKind::Focus)visual.push_back(h);
				if(real.size()==2&&visual.size()==2) {
					const double ax=real[0].position.x-real[1].position.x,ay=real[0].position.y-real[1].position.y,len=(std::max)(1.,std::hypot(ax,ay));
					const double x0=visual[0].position.x-real[0].position.x,y0=visual[0].position.y-real[0].position.y,x1=visual[1].position.x-real[1].position.x,y1=visual[1].position.y-real[1].position.y;
					expect(std::abs(((x0+x1)*ax+(y0+y1)*ay)/len)<.1&&std::abs((-(x0-x1)*ay+(y0-y1)*ax)/len)<.1,"unobstructed focus controls mirror across ellipse short axis");
				}
				scene.Configure(snapshot,work,{});for(int i=0;i<30;++i){now+=std::chrono::milliseconds(17);scene.Advance(now);}expect(SUCCEEDED(present()),"restore auxiliary setting after paired regression");scene.CommitPresented();
			}
			if(preset==PresetKind::Polyline && scale==1 && dark && std::wstring(language)==L"zh-CN") {
				auto points=std::make_shared<ShapeUiSnapshot>(*snapshot);const Vec2 departingPoint{static_cast<float>(scene.Bounds().right-snapshot->canvasOriginX+200),static_cast<float>(scene.Bounds().bottom-snapshot->canvasOriginY+200)};
				points->handles.push_back({9999,EditHandleKind::Vertex,departingPoint});++points->identity.generation;
				scene.Configure(points,work,{});for(int i=0;i<30;++i){now+=std::chrono::milliseconds(17);scene.Advance(now);}expect(SUCCEEDED(present()),"outlying confirmed point enters full window");scene.CommitPresented();
				auto removed=std::make_shared<ShapeUiSnapshot>(*points);removed->handles.pop_back();++removed->identity.generation;
				scene.Configure(removed,work,{});now+=std::chrono::milliseconds(17);scene.Advance(now);expect(SUCCEEDED(present()),"removed point exit frame renders");scene.CommitPresented();
				const auto pixels=ReadEditorPixels(scene,receipt);const int x=static_cast<int>(snapshot->canvasOriginX+departingPoint.x-scene.Bounds().left),y=static_cast<int>(snapshot->canvasOriginY+departingPoint.y-scene.Bounds().top);
				bool complete=x>=12&&y>=12&&x+12<receipt.cx&&y+12<receipt.cy;
				if(complete)for(const POINT d:std::array<POINT,4>{{{-5,0},{5,0},{0,-5},{0,5}}})complete&=pixels[(static_cast<size_t>(y+d.y)*receipt.cx+x+d.x)*4+3]>1;
				expect(complete,"undo point exit retains all four sides of its circle inside actual layer bitmap");
				scene.Configure(snapshot,work,{});for(int i=0;i<30;++i){now+=std::chrono::milliseconds(17);scene.Advance(now);}expect(SUCCEEDED(present()),"removed point fully retires");scene.CommitPresented();
			}
			if (preset==PresetKind::Rectangle && scale==1 && dark && std::wstring(language)==L"zh-CN") {
				const auto originalDock=scene.impl_->handleDock;RECT clipped=work;clipped.top=static_cast<LONG>(snapshot->canvasOriginY+originalDock.y+1);
				scene.impl_->pressedHandle=1;scene.Configure(snapshot,clipped,{});now+=std::chrono::milliseconds(17);scene.Advance(now);
				expect(scene.impl_->handleDockSide==0,"pressed control retains docking edge even when it leaves work area");
				scene.impl_->pressedHandle=UINT32_MAX;now+=std::chrono::milliseconds(17);scene.Advance(now);
				const auto chosen=scene.impl_->handleDockSide;expect(chosen!=0,"idle overflowing top control moves to another frame side");
				scene.Configure(snapshot,work,{});now+=std::chrono::milliseconds(17);scene.Advance(now);expect(scene.impl_->handleDockSide==chosen,"restored space does not return sticky control to top");
				const auto& t=scene.impl_->handleTangent;const auto& hs=scene.impl_->candidate.visualHandles;
				const auto r=std::find_if(hs.begin(),hs.end(),[](const auto& h){return h.kind==EditHandleKind::Rotate;}),m=std::find_if(hs.begin(),hs.end(),[](const auto& h){return h.kind==EditHandleKind::Move;});
				if(r!=hs.end()&&m!=hs.end())expect(std::abs((m->position.x-r->position.x)*t.y-(m->position.y-r->position.y)*t.x)<.01,"capsule halves follow selected edge tangent");
				scene.impl_->handleDockSide=0;now+=std::chrono::milliseconds(17);scene.Advance(now);expect(SUCCEEDED(present()),"restore top control after docking regression");scene.CommitPresented();
			}
			if ((preset==PresetKind::Rectangle || preset==PresetKind::Cube || preset==PresetKind::Cylinder) && scale==1 && dark && std::wstring(language)==L"zh-CN") {
				// 通过真实镜像对象重建并呈现，覆盖单按钮、胶囊及撤回后的停靠。
				const auto originalDock=scene.impl_->handleDock,originalTangent=scene.impl_->handleTangent;
				for(bool horizontal:{false,true}) {
					const auto mirrored=FlipShape(*snapshot->object,horizontal,snapshot->object->revision+1,{scale,.25f});
					expect(mirrored.has_value(),"dock fixture mirrors actual shape");if(!mirrored)continue;
					auto next=std::make_shared<ShapeUiSnapshot>(*snapshot);next->object=*mirrored;++next->identity.generation;
					next->handles=BuildEditHandles(*next->object,{scale,.25f},&next->frameRect);
					scene.Configure(next,work,{});for(int i=0;i<30;++i){now+=std::chrono::milliseconds(17);scene.Advance(now);}
					expect(SUCCEEDED(present()),"mirrored dock frame renders");scene.CommitPresented();
					expect(std::hypot(scene.impl_->handleDock.x-originalDock.x,scene.impl_->handleDock.y-originalDock.y)<.1,"mirror keeps top controls on original screen edge");
					expect(scene.impl_->handleTangent.x*originalTangent.x+scene.impl_->handleTangent.y*originalTangent.y>.99,"mirror keeps capsule button order");
					ShapeEditorSurface reopened;
					for(int i=0;i<30;++i){reopened.Configure(next,work,{});now+=std::chrono::milliseconds(17);reopened.Advance(now);}
					expect(std::hypot(reopened.impl_->handleDock.x-originalDock.x,reopened.impl_->handleDock.y-originalDock.y)<.1,"reopening mirrored object starts controls on screen top");
					if(preset==PresetKind::Rectangle) expect(reopened.impl_->handleTangent.x*originalTangent.x+reopened.impl_->handleTangent.y*originalTangent.y>.99,"reopening mirrored object retains capsule order along its docked edge");
					scene.Configure(snapshot,work,{});for(int i=0;i<30;++i){now+=std::chrono::milliseconds(17);scene.Advance(now);}
					expect(SUCCEEDED(present()),"undo mirrored dock renders");scene.CommitPresented();
					expect(std::hypot(scene.impl_->handleDock.x-originalDock.x,scene.impl_->handleDock.y-originalDock.y)<.1,"undo mirror retains top controls");
				}
			}
			if (preset==PresetKind::Rectangle && scale==1 && dark && std::wstring(language)==L"zh-CN") {
				const auto h=scene.impl_->presented.visualHandles.back(); const POINT point{snapshot->canvasOriginX+static_cast<LONG>(h.position.x),snapshot->canvasOriginY+static_cast<LONG>(h.position.y)};
				const RECT main{point.x-30,point.y-30,point.x+30,point.y+30};
				scene.Configure(snapshot,work,main); for(int i=0;i<30;++i){now+=std::chrono::milliseconds(17);scene.Advance(now);} expect(SUCCEEDED(present()),"main bar overlap renders");scene.CommitPresented();
				const auto pixels=ReadEditorPixels(scene,receipt);const int x=point.x-scene.Bounds().left,y=point.y-scene.Bounds().top;
				expect(scene.Hit(point).occupied&&x>=0&&y>=0&&x<receipt.cx&&y<receipt.cy&&!pixels.empty()&&pixels[(static_cast<size_t>(y)*receipt.cx+x)*4+3]>0,"transparent main window bounds do not cut editor pixels or hit testing");
				scene.Configure(snapshot,work,{});for(int i=0;i<30;++i){now+=std::chrono::milliseconds(17);scene.Advance(now);}expect(SUCCEEDED(present()),"restore editor after main bar exclusion");scene.CommitPresented();
			}
			if(preset==PresetKind::Triangle && scale==1 && dark && std::wstring(language)==L"zh-CN") {
				auto preview=std::make_shared<ShapeUiSnapshot>(*snapshot);preview->drawingPreview=true;preview->identity.session=0;preview->object->construction->tool.constraint=PlanarConstraint::Isosceles;
				scene.Configure(preview,work,{});for(int i=0;i<30;++i){now+=std::chrono::milliseconds(17);scene.Advance(now);}expect(SUCCEEDED(present()),"read-only triangle drawing hints render");scene.CommitPresented();
				expect(nontransparent>0&&scene.impl_->handles.empty()&&!scene.impl_->toolbarMotion.Visible()&&!scene.Hit({snapshot->canvasOriginX+130,snapshot->canvasOriginY+150}).occupied,"first-stroke isosceles preview renders marks without editing handles toolbar or input coverage");
				scene.Configure(snapshot,work,{});for(int i=0;i<30;++i){now+=std::chrono::milliseconds(17);scene.Advance(now);}expect(SUCCEEDED(present()),"restore editor after drawing preview");scene.CommitPresented();
			}
			const auto normalPixels = ReadEditorPixels(scene,receipt);
			const auto normalFrame = ResolveEditorFrame(*snapshot,scene.Bounds(),scale);
			const int frameX = static_cast<int>(std::floor(normalFrame.rounded.rect.left+(normalFrame.rounded.rect.right-normalFrame.rounded.rect.left)*.25+normalFrame.transform._31));
			const int frameY = static_cast<int>(std::floor(normalFrame.rounded.rect.top+normalFrame.transform._32));
			if (!normalPixels.empty())
			{
				const int alpha = normalPixels[(static_cast<size_t>(frameY)*receipt.cx+frameX)*4+3];
				expect(ShowEditorFrame(preset) ? alpha>100 : alpha<=1,
					"only Line Arrow and Rectangle omit the rounded frame in actual emitted pixels");
			}
			if (preset == PresetKind::Rectangle) for (const auto& h : snapshot->handles) if (h.kind == EditHandleKind::Rotate)
			{
				const auto& f = snapshot->frameRect;
				const auto top = ApplyTransform(object->transform,{(f.left+f.right)/2,f.top});
				const double axis = std::hypot(object->transform.m21,object->transform.m22);
				const double startX = snapshot->canvasOriginX+top.x-scene.Bounds().left;
				const double startY = snapshot->canvasOriginY+top.y-scene.Bounds().top;
				const double endX = snapshot->canvasOriginX+h.position.x-scene.Bounds().left+object->transform.m21/axis*14*scale;
				const double endY = snapshot->canvasOriginY+h.position.y-scene.Bounds().top+object->transform.m22/axis*14*scale;
				const int px = static_cast<int>(std::floor((startX+endX)/2)),py = static_cast<int>(std::floor((startY+endY)/2));
				if (!normalPixels.empty()) expect(normalPixels[(static_cast<size_t>(py)*receipt.cx+px)*4+3]>100,
					"Rectangle hides only the rounded frame and retains the actual rotation connector");
			}
			if (preset == PresetKind::Rectangle || preset == PresetKind::Circle || preset == PresetKind::Ellipse)
			{
				const auto defaults = GetShapeStyle(GetStateModeSnapshot());
				for (unsigned bit = 0; bit<AuxiliaryBits.size(); ++bit) if ((SupportedAuxiliary(preset)&AuxiliaryBits[bit]) != Auxiliary::None)
				{
					actions.clear(); const auto frame = scene.impl_->presented; const auto rect = frame.buttons[Aux+bit].boundsDip;
					const POINT point{frame.bounds.left+static_cast<LONG>((rect.left+rect.right)*scale/2), frame.bounds.top+static_cast<LONG>((rect.top+rect.bottom)*scale/2)};
					expect(scene.Hit(point).button == Aux+bit, "supported auxiliary icon-and-label entry keeps one production hit");
					scene.Pointer(WM_LBUTTONDOWN, point); scene.Pointer(WM_LBUTTONUP, point);
					expect(actions.size() == 1 && actions[0].kind == ShapeUiActionKind::SetStyle
						&& static_cast<uint8_t>(actions[0].style.auxiliary) == (static_cast<uint8_t>(object->style.auxiliary)^static_cast<uint8_t>(AuxiliaryBits[bit])), "auxiliary click emits exactly one current-object style action");
					if (actions.size() == 1)
					{
						const auto changed = BuildShapePropertyCandidate(*object, actions[0], 2, {scale});
						expect(changed.has_value(), "auxiliary action enters canonical property candidate path");
						if (changed)
						{
							auto feedback = frame; auto applied = std::make_shared<ShapeUiSnapshot>(*frame.snapshot); applied->object = *changed; feedback.snapshot = applied;
							actions.clear(); scene.impl_->Activate(Aux+bit, feedback, point);
							expect(actions.size() == 1 && actions[0].style.auxiliary == object->style.auxiliary, "second toggle removes the bit through one style action");
						}
					}
					expect(GetShapeStyle(GetStateModeSnapshot()) == defaults, "object auxiliary changes preserve next-stroke tool defaults");
				}
				actions.clear();
			}
			const auto frameVisual = ResolveEditorFrame(*snapshot, scene.Bounds(), scale);
			expect(std::abs(frameVisual.thickness-2*scale)<.001 && std::abs(frameVisual.rounded.radiusX-6*scale)<.001
				&& std::abs(frameVisual.rounded.radiusY-6*scale)<.001, "frame uses exact 2DIP stroke and 6DIP radii");
			expect(std::abs(std::hypot(frameVisual.transform._11, frameVisual.transform._12)-1)<.001
				&& std::abs(std::hypot(frameVisual.transform._21, frameVisual.transform._22)-1)<.001, "frame transform contains no object scale");
			expect(std::abs(snapshot->frameRect.left-(geometry.bounds.left-8*scale))<.01
				&& std::abs(snapshot->frameRect.top-(geometry.bounds.top-8*scale))<.01
				&& std::abs(snapshot->frameRect.right-(geometry.bounds.right+8*scale))<.01
				&& std::abs(snapshot->frameRect.bottom-(geometry.bounds.bottom+8*scale))<.01, "shared frame keeps 8DIP gap from stroke-inclusive bounds");
			for (const auto& h : snapshot->handles) if (h.kind == EditHandleKind::Rotate)
			{
				const auto& f = snapshot->frameRect;
				const auto top = ApplyTransform(object->transform, {(f.left+f.right)/2, f.top});
				expect(std::abs(std::hypot(h.position.x-top.x, h.position.y-top.y)-24*scale)<.01, "rotate center is 24DIP outward from frame top midpoint");
			}

			const bool matrix = std::wstring(language) == L"zh-CN" && scale >= 1 && (preset == PresetKind::Rectangle
				|| preset == PresetKind::Circle || preset == PresetKind::Cuboid);
			if (matrix)
			{
				auto save = [&](const wchar_t* state)
				{
					const auto pixels = ReadEditorPixels(scene, receipt);
					const auto path = std::filesystem::path(L"Build/shape-p34-ui")/(L"visual-"+std::to_wstring(presetIndex)+(dark ? L"-dark-" : L"-light-")+std::to_wstring(static_cast<int>(scale*100))+L"-"+state+L".png");
					expect(!pixels.empty() && SaveEditorPng(path, pixels.data(), receipt.cx, receipt.cy, receipt.cx*4),
						"visual matrix writes the actual production source bitmap");
					report<<"SCREENSHOT "<<path.string()<<'\n';
					std::fprintf(stderr, "Shape editor screenshot: %s\n", path.string().c_str());
				};
				save(L"normal");
				if (preset == PresetKind::Cuboid)
				{
					const auto pixels = ReadEditorPixels(scene, receipt);
					for (const auto& h : snapshot->handles) if (h.kind == EditHandleKind::Scale)
					{
						const double px = snapshot->canvasOriginX + h.position.x - scene.Bounds().left,
							py = snapshot->canvasOriginY + h.position.y - scene.Bounds().top;
						const double midX = (snapshot->bounds.left + snapshot->bounds.right) / 2,
							midY = (snapshot->bounds.top + snapshot->bounds.bottom) / 2;
						// 取角点外侧像素，避开4DIP描边的AA覆盖边界。
						const int cx = static_cast<int>(h.position.x < midX ? std::floor(px) - 1 : std::ceil(px)),
							cy = static_cast<int>(h.position.y < midY ? std::floor(py) - 1 : std::ceil(py));
						if (!pixels.empty()) expect(pixels[(static_cast<size_t>(cy) * receipt.cx + cx) * 4 + 3] <= 1,
							"frame corner bracket follows rounded arc and leaves the corner center free of a solid Thumb disc");
					}
				}
				if (preset == PresetKind::Cuboid)
				{
					for (const auto& h : snapshot->handles) if (h.kind == EditHandleKind::Scale) { scene.impl_->hoveredHandle = h.id; break; }
					for (int f = 0; f<12; ++f) { now += std::chrono::milliseconds(17); scene.Advance(now); }
					expect(SUCCEEDED(present()), "hover bracket cache warms through production Draw");
					const auto created = scene.impl_->bracketGeometryCreations;
					expect(created == 1, "four corners share one canonical bracket path across stroke-width animation");
					for (int f = 0; f<5; ++f)
					{
						now += std::chrono::milliseconds(17); scene.Advance(now);
						expect(SUCCEEDED(present()), "steady hover redraw succeeds");
					}
					expect(scene.impl_->bracketGeometryCreations == created, "steady hover frames create no new bracket geometry");
					scene.ReleaseDeviceResources();
					expect(SUCCEEDED(present()) && scene.impl_->bracketGeometryCreations == created+1, "device resource release rebuilds the bracket cache once");
					scene.impl_->deviceGeneration ^= 1; // 模拟缓存来自旧epoch，下一帧仍用生产Ensure入口处理。
					expect(SUCCEEDED(present()) && scene.impl_->bracketGeometryCreations == created+2, "device epoch mismatch invalidates the bracket cache once");
					scene.impl_->hoveredHandle = UINT32_MAX;
				}
				for (int state = 0; state<3; ++state)
				{
					for (const auto& v : scene.impl_->handles)
					{
						scene.impl_->hoveredHandle = state == 1 ? v->id : UINT32_MAX;
						scene.impl_->pressedHandle = state == 2 ? v->id : UINT32_MAX;
						for (int f = 0; f<12; ++f)
						{
							now += std::chrono::milliseconds(17);
							scene.Advance(now);
						}
						const double expected = (v->kind == EditHandleKind::Center ? 8 : 12)+(state == 1 ? 2 : state == 2 ? -2 : 0);
						expect(std::abs(v->centerDiameter.val-expected)<.001 && std::abs(v->accent.val-(state == 2 ? .80 : state == 1 && v->kind != EditHandleKind::Scale ? .90 : 1.0))<.001,
							"normal hover and pressed Thumb inner diameter and accent match spec");
						expect(std::abs(v->scale.val-1)<.001, "state changes keep the outer Thumb diameter fixed");
						if (v->kind == EditHandleKind::Scale) expect(std::abs(v->bracketThickness.val-(state == 1 ? 5.0 : 4.0))<.001,
							"frame corner bracket uses 4DIP normal/pressed and 5DIP hover stroke");
						if (v->kind == EditHandleKind::Rotate) expect(std::abs(v->iconScale.val-(state == 1 ? 1.08 : state == 2 ? .92 : 1.0))<.001,
							"rotate icon uses the specified state scale");
					}
					expect(SUCCEEDED(present()), "Thumb state matrix presents");
					scene.CommitPresented();
					save(state == 0 ? L"normal" : state == 1 ? L"hover" : L"pressed");
				}
				scene.impl_->hoveredHandle = scene.impl_->pressedHandle = UINT32_MAX;
				for (int f = 0; f<20; ++f)
				{
					now += std::chrono::milliseconds(17);
					scene.Advance(now);
				}
				expect(SUCCEEDED(present()), "normal Thumb state restores");
				scene.CommitPresented();
				expect(!scene.NeedsPresent(), "settled successful frame clears presentation demand");
				style.backgroundOpacity = 50;
				style.contentOpacity = 60;
				now += std::chrono::milliseconds(17);
				scene.Advance(now);
				expect(scene.NeedsPresent() && std::abs(scene.impl_->appliedSurfaceOpacity-.5)<.001
					&& std::abs(scene.impl_->appliedContentOpacity-.6)<.001, "changed resident opacity requests repaint without a new object snapshot");
				expect(SUCCEEDED(present()), "resident content opacity presents");
				scene.CommitPresented();
				save(L"opacity-50-60");
				const auto faded = ReadEditorPixels(scene, receipt);
				// floor选中线穿过的像素中心；lround在1x时可能跳到只有75%覆盖的AA边缘。
				const int fx = static_cast<int>(std::floor(frameVisual.rounded.rect.left+(frameVisual.rounded.rect.right-frameVisual.rounded.rect.left)*.25+frameVisual.transform._31));
				const int fy = static_cast<int>(std::floor(frameVisual.rounded.rect.top+frameVisual.transform._32));
				if (!faded.empty())
				{
					const int alpha = faded[(static_cast<size_t>(fy)*receipt.cx+fx)*4+3];
					expect(ShowEditorFrame(preset) ? std::abs(alpha-138) <= 2 : alpha <= 1,
						"frame pixel follows resident content only for presets with a visible rounded frame");
				}
				if (scene.impl_->connectorStyle) expect(scene.impl_->connectorStyle->GetStartCap() == D2D1_CAP_STYLE_ROUND
					&& scene.impl_->connectorStyle->GetEndCap() == D2D1_CAP_STYLE_ROUND, "rotate connector uses round caps");
				for (const auto& v : scene.impl_->handles) if (v->kind != EditHandleKind::Rotate && v->kind != EditHandleKind::Scale)
				{
					const auto point = v->position;
					const int px = static_cast<int>(snapshot->canvasOriginX+point.x-scene.Bounds().left),
						py = static_cast<int>(snapshot->canvasOriginY+point.y-scene.Bounds().top);
					if (!faded.empty()) expect(std::abs(int(faded[(static_cast<size_t>(py)*receipt.cx+px)*4+3])-153) <= 2,
						"Thumb pixel alpha follows resident content without auxiliary transparency");
					break;
				}
				if (preset == PresetKind::Circle)
				{
					const auto center = std::find_if(scene.impl_->handles.begin(),scene.impl_->handles.end(),[](const auto& v)
					{ return v->kind == EditHandleKind::Center; });
					expect(center != scene.impl_->handles.end() && (object->style.auxiliary&Auxiliary::Center) != Auxiliary::None,
						"Center opacity fixture enables the supported auxiliary bit and keeps its handle");
					if (center != scene.impl_->handles.end())
					{
						const int px = static_cast<int>(snapshot->canvasOriginX+(*center)->position.x-scene.Bounds().left);
						const int py = static_cast<int>(snapshot->canvasOriginY+(*center)->position.y-scene.Bounds().top);
						if (!faded.empty()) expect(std::abs(int(faded[(static_cast<size_t>(py)*receipt.cx+px)*4+3])-153) <= 2,
							"offset Center Thumb retains the full resident content opacity");
						const POINT point{snapshot->canvasOriginX+static_cast<LONG>(std::lround((*center)->position.x)),
							snapshot->canvasOriginY+static_cast<LONG>(std::lround((*center)->position.y))};
						expect(scene.Hit(point).handle == (*center)->id,"offset Center exposes its animated input region");
					}
				}
				// 用真实浮条shape与主栏初始化参数分别绘制，避免仅断言相同的策略公式。
				UIRendering materialRenderer; FrameTarget materialTarget{materialRenderer};
				expect(SUCCEEDED(materialTarget.Ensure(referenceEpoch, receipt.cx, receipt.cy)), "resident material comparison target initializes");
				if (auto* dc = materialTarget.DeviceContext())
				{
					materialRenderer.SetFrameZoom(scale);
					const D2D1_RECT_F all{0, 0, static_cast<FLOAT>(receipt.cx), static_cast<FLOAT>(receipt.cy)};
					auto drawSurface = [&](UiShapeClass& surface)
					{
						materialTarget.BeginFrame(dc, all);
						DrawBackgroundVisual(materialRenderer, dc, surface, {surface.inhX, surface.inhY});
						materialTarget.FinishDrawCommands(dc);
						expect(SUCCEEDED(materialTarget.EndFrame(dc)), "resident surface comparison draw completes");
						return ReadEditorPixels(materialTarget, receipt);
					};
					auto& toolbar = scene.impl_->toolbar;
					const auto floatingPixels = drawSurface(toolbar);
					UiShapeClass mainBar;
					InitShape(mainBar, BarMainBarCornerRadiusDip, BarMainBarFillOpacity);
					mainBar.fill->SetDirect(GetThemeColor(ThemeModeEnum::Dark, ThemeColorEnum::Surface));
					mainBar.frame->SetDirect(GetThemeColor(ThemeModeEnum::Dark, ThemeColorEnum::SurfaceFrame));
					mainBar.themeSurface = mainBar.residentSurface = true;
					mainBar.lightMaterial = GetThemeLightWeight();
					mainBar.lightFillOpacityScale = ThemeMaterial::LightResidentSurfaceOpacityScale;
					PlaceShape(mainBar, toolbar.inhX, toolbar.inhY, toolbar.w.val, toolbar.h.val);
					const auto mainPixels = drawSurface(mainBar);
					expect(!floatingPixels.empty() && floatingPixels == mainPixels,
						"background 50/content 60 floating surface has exactly the main bar material pixels");
					const int bx = static_cast<int>((toolbar.inhX + toolbar.w.val / 2) * scale),
						by = static_cast<int>((toolbar.inhY + toolbar.h.val / 2) * scale);
					if (!floatingPixels.empty()) expect(std::abs(int(floatingPixels[(static_cast<size_t>(by) * receipt.cx + bx) * 4 + 3])-128) <= 1,
						"resident background alpha is 50 percent independently of content 60 percent");
					auto drawContent = [&](double opacity)
					{
						materialTarget.BeginFrame(dc, all);
						materialRenderer.SetResidentContentOpacity(opacity);
						// 取当前可见的第一个属性图标；直线等无填充组的图形会隐藏样式组，不能固定取 Style。
						int visibleId = Color;
						for (int id = Style; id < Sides; ++id)
						{
							if (scene.impl_->buttons[id]->icon.pct.val > .99)
							{
								visibleId = id;
								break;
							}
						}
						auto& icon = scene.impl_->buttons[visibleId]->icon;
						materialRenderer.Svg(dc, icon, {icon.inhX, icon.inhY});
						materialRenderer.SetResidentContentOpacity(1);
						materialTarget.FinishDrawCommands(dc);
						expect(SUCCEEDED(materialTarget.EndFrame(dc)), "resident content comparison draw completes");
						return ReadEditorPixels(materialTarget, receipt);
					};
					const auto fullContent = drawContent(1), fadedContent = drawContent(GetThemeResidentContentOpacity());
					bool scaled = !fullContent.empty() && fadedContent.size() == fullContent.size();
					unsigned ink = 0;
					for (size_t p = 3; p < fullContent.size() && scaled; p += 4)
					{
						ink += fullContent[p] > 10;
						scaled &= std::abs(int(fadedContent[p]) - int(std::lround(fullContent[p] * .6))) <= 1;
					}
					expect(scaled && ink > 10, "resident SVG content alpha is scaled by exactly 0.6");
				}
				style.backgroundOpacity = 0;
				style.contentOpacity = 100;
				now += std::chrono::milliseconds(17);
				scene.Advance(now);
				expect(SUCCEEDED(present()), "resident opacity restores");
				scene.CommitPresented();
			}
			if (preset == PresetKind::Cuboid)
			{
				for (const auto& h : snapshot->handles) if (h.kind == EditHandleKind::Scale || h.kind == EditHandleKind::Vertex)
				{
					const POINT point{snapshot->canvasOriginX + static_cast<LONG>(std::lround(h.position.x)),
						snapshot->canvasOriginY + static_cast<LONG>(std::lround(h.position.y))};
					expect(scene.Hit(point).handle == h.id, h.kind == EditHandleKind::Scale
						? "cuboid frame corner selects scale even inside a dedicated handle hit area"
						: "cuboid front-face corner selects its vertex even inside a frame corner hit area");
				}
				// 专属点后列时仍能赢得等距；旋转钮即使更远也优先。
				auto fixture = scene.impl_->presented;
				auto input = std::make_shared<ShapeUiSnapshot>(*snapshot);
				input->canvasOriginX = input->canvasOriginY = 0;
				input->handles = {{10, EditHandleKind::Scale, {100, 100}}, {1000, EditHandleKind::Vertex, {120, 100}}};
				fixture.snapshot = input; fixture.visualHandles = input->handles;
				fixture.bounds = {};
				fixture.scale = 1;
				fixture.toolbar = {};
				fixture.panelFrames = {}; // 独立控制点夹具同步清空新增的面板范围。
				fixture.paletteLayer = fixture.sidesLayer = fixture.pickerLayer = false;
				fixture.buttons = {};
				expect(scene.impl_->Hit(fixture, {110, 100}).handle == 1000, "equal distance chooses dedicated handle independently of iteration order");
				std::reverse(input->handles.begin(), input->handles.end()); fixture.visualHandles = input->handles;
				expect(scene.impl_->Hit(fixture, {110, 100}).handle == 1000, "reversed equal-distance order still chooses dedicated handle");
				input->handles.push_back({1, EditHandleKind::Rotate, {100, 110}}); fixture.visualHandles = input->handles;
				expect(scene.impl_->Hit(fixture, {100, 100}).handle == 1, "rotation hit wins before nearest corner or dedicated handle");
				// 椭圆退化为圆时焦点与中心重合，隐藏辅助标记也必须能够重新拉开焦距。
				fixture.visualHandles = {{100,EditHandleKind::Center,{100,100}},{106,EditHandleKind::Focus,{100,100}},{107,EditHandleKind::Focus,{100,100}}};
				expect(scene.impl_->Hit(fixture,{100,100}).handle == 106,"coincident hidden foci remain adjustable instead of being captured by center move");
			}
			if (preset == PresetKind::Polygon && scale == 1 && dark && std::wstring(language)==L"zh-CN") {
				const auto saved=scene.impl_->presented; auto fixture=saved; auto input=std::make_shared<ShapeUiSnapshot>(*snapshot);
				input->construction.active=true; input->construction.preset=PresetKind::Polygon; input->canvasOriginX=input->canvasOriginY=0; fixture.snapshot=input;fixture.bounds={};fixture.scale=1;fixture.input=false;
				fixture.visualHandles={{1000,EditHandleKind::Vertex,{100,100}}};scene.impl_->presented=fixture;actions.clear();
				expect(scene.Hit({100,100}).handle==1000&&!scene.Hit({300,300}).occupied,"active construction captures only confirmed vertices and leaves blank canvas for adding points");
				scene.Pointer(WM_LBUTTONDOWN,{100,100},true);scene.Pointer(WM_MOUSEMOVE,{110,120},true);scene.Pointer(WM_LBUTTONUP,{110,120},true);
				expect(actions.size()==3&&actions[0].kind==ShapeUiActionKind::ConstructionBeginPointEdit&&actions[1].kind==ShapeUiActionKind::ConstructionPreviewPointEdit&&actions[2].kind==ShapeUiActionKind::ConstructionCommitPointEdit&&!scene.impl_->localEditActive,"construction point drag uses its own three runtime actions without completed-object edit session");
				scene.impl_->presented=saved;
			}
			expect(!scene.Hit({work.right-1, work.top+1}).occupied, "blank canvas stays transparent and cannot reselect old objects");
			const auto& uiHandles=scene.impl_->presented.visualHandles;
			const auto uiRotate=std::find_if(uiHandles.begin(),uiHandles.end(),[](const auto& h){return h.kind==EditHandleKind::Rotate;});
			const auto uiMove=std::find_if(uiHandles.begin(),uiHandles.end(),[](const auto& h){return h.kind==EditHandleKind::Move;});
			if(uiRotate!=uiHandles.end()) expect(uiMove!=uiHandles.end()&&std::abs(std::hypot(uiMove->position.x-uiRotate->position.x,uiMove->position.y-uiRotate->position.y)-20*scale)<.01,"planar capsule has separate aligned rotate and move halves");
			if(preset>=PresetKind::Cuboid) expect(uiRotate==uiHandles.end()&&uiMove!=uiHandles.end(),"fixed projection solid exposes movement without two-dimensional rotation");
			const auto visibleHandles = scene.impl_->presented.visualHandles;
			for (const auto& h : visibleHandles)
			{
				// 每个控件都从权威原形独立起步，不能让前一柄的局部预览污染后续命中。
				scene.CancelPointer();
				// 模拟 Draw3 的终态确认；Up 后正常保留的 localPending 只在新权威代次交还。
				snapshot=std::make_shared<ShapeUiSnapshot>(*snapshot); ++snapshot->identity.generation;
				scene.Configure(snapshot,work,{});
				now+=std::chrono::milliseconds(17); scene.Advance(now);
				expect(SUCCEEDED(present()),"each handle restores its original presented shape"); scene.CommitPresented();
				const auto& currentHandles=scene.impl_->presented.visualHandles;
				const auto current=std::find_if(currentHandles.begin(),currentHandles.end(),[&](const auto& v){return v.id==h.id;});
				expect(current!=currentHandles.end(),"restored shape keeps every dedicated handle");
				if(current==currentHandles.end()) continue;
				POINT screen{snapshot->canvasOriginX+static_cast<LONG>(std::lround(current->position.x)), snapshot->canvasOriginY+static_cast<LONG>(std::lround(current->position.y))};
				const auto hit = scene.Hit(screen);
				expect(hit.occupied, "every current handle can receive input");
				const bool requiredCorner=h.kind==EditHandleKind::Scale || preset==PresetKind::Rectangle && h.kind==EditHandleKind::Vertex;
				const bool solidBase=preset>=PresetKind::Cuboid && preset<=PresetKind::Pyramid && h.id==1001;
				if(requiredCorner||solidBase) expect(hit.handle==h.id&&!hit.body,"each scale corner and solid base must win over body hit");
				if (hit.handle != h.id) continue;
				if (preset >= PresetKind::Cuboid && preset <= PresetKind::Pyramid)
					expect(!scene.PreservePointerTrajectory(screen),"solid position and base Z controls permit latest-position coalescing");
				// 相邻44DIP区域按优先级选最近点。
				actions.clear();
				scene.Contact(WM_LBUTTONDOWN, screen, 71, 1, true, false, 1., true, scene.PresentedGeneration());
				scene.Contact(WM_MOUSEMOVE, {screen.x+7, screen.y-4}, 71, 1, true, false, 1.02, true, scene.PresentedGeneration());
				scene.Contact(WM_LBUTTONUP, {screen.x+7, screen.y-4}, 71, 1, true, false, 1.04, true, scene.PresentedGeneration());
				expect(actions.size() == 3 && actions.front().kind == ShapeUiActionKind::BeginEdit
					&& actions.back().kind == ShapeUiActionKind::CommitEdit, "one handle drag emits begin preview and one commit");
				if (actions.size() == 3) expect(actions[0].identity == actions[2].identity && actions[2].point.x-actions[0].down.x == 7,
					"gesture keeps observed identity and document coordinates");
				if(requiredCorner||solidBase) {
					expect(actions.size()==3&&actions.front().handleId==h.id&&!actions.back().gestureTransform,
						"every corner and solid base stays in its dedicated edit transaction");
					expect(scene.impl_->localSnapshot&&scene.impl_->localSnapshot->object
						&&(scene.impl_->localSnapshot->object->geometry!=snapshot->object->geometry
							||scene.impl_->localSnapshot->object->parts!=snapshot->object->parts),
						"each corner and solid base drag changes geometry instead of only revision");
				}
			}
			scene.CancelPointer(); snapshot=std::make_shared<ShapeUiSnapshot>(*snapshot); ++snapshot->identity.generation;
			scene.Configure(snapshot,work,{});
			now+=std::chrono::milliseconds(17); scene.Advance(now);
			expect(SUCCEEDED(present()),"all-handle regression restores original presentation"); scene.CommitPresented();
			const auto oldBounds = scene.Bounds();
			snapshot = std::make_shared<ShapeUiSnapshot>(*snapshot);
			snapshot->canvasOriginX -= 50;
			++snapshot->identity.generation;
			scene.Configure(snapshot, work, {});
			now += std::chrono::milliseconds(17);
			scene.Advance(now);
			expect(FAILED(scene.Present([](const auto&)->BOOL
			{
				return FALSE;
			})), "failed layer submission remains a failure");
			const auto& old = scene.impl_->presented;
			expect(EqualRect(&old.bounds, &oldBounds), "failed presentation preserves old hit snapshot");
			for (int frame = 0; frame<70; ++frame)
			{
				now += std::chrono::milliseconds(17);
				scene.Advance(now);
			}
			expect(SUCCEEDED(present()), "new state can recover after failed layer submission");
			scene.CommitPresented();
			const auto& row = scene.impl_->presented;
			const auto color = row.buttons[Color].boundsDip;
			const POINT colorPoint{row.bounds.left+static_cast<LONG>((color.left+color.right)*row.scale/2),
				row.bounds.top+static_cast<LONG>((color.top+color.bottom)*row.scale/2)};
			if (preset == PresetKind::Rectangle && scale == 1 && dark && std::wstring(language) == L"zh-CN")
			{
				const auto saved = scene.impl_->presented;
				scene.Pointer(WM_LBUTTONDOWN, colorPoint, true, saved.presentationGeneration);
				auto changedScene = std::make_shared<ShapeUiSnapshot>(*saved.snapshot); ++changedScene->identity.session;
				scene.impl_->presented.snapshot = changedScene; ++scene.impl_->presented.presentationGeneration;
				scene.Pointer(WM_LBUTTONUP, colorPoint, true, saved.presentationGeneration);
				expect(!scene.impl_->colorOpen.load() && !scene.impl_->pressed, "older button Up is cancelled after a scene change");
				scene.impl_->presented = saved; scene.CancelPointer();
			}
			const auto downPresentation = scene.PresentedGeneration();
			scene.Pointer(WM_LBUTTONDOWN, colorPoint, true, downPresentation);
			// 按下本身未必请求新帧；这里强制插入一次成功呈现，模拟其他动画在 Down/Up 之间推进代次。
			now += std::chrono::milliseconds(17); scene.Advance(now);
			expect(SUCCEEDED(present()), "intervening frame presents before queued Up"); scene.CommitPresented();
			expect(scene.PresentedGeneration() > downPresentation, "pressed frame advances presentation generation");
			scene.Pointer(WM_LBUTTONUP, colorPoint, true, downPresentation);
			expect(scene.impl_->colorOpen.load(), "older queued Up activates its captured toolbar button");
			scene.Pointer(WM_LBUTTONUP, colorPoint, true, downPresentation);
			expect(scene.impl_->colorOpen.load(), "duplicate older Up cannot activate the button twice");
			for (int frame = 0; frame<70; ++frame)
			{
				now += std::chrono::milliseconds(17);
				scene.Advance(now);
			}
			expect(scene.impl_->colorOpen.load(), "only approved color control opens object palette");
						expect(SUCCEEDED(present()), "object palette reuses production gradient and swatch rendering");
			scene.CommitPresented();
			const auto saveLayer = [&](const wchar_t* layer)
			{
				if (!matrix) return;
				const auto pixels = ReadEditorPixels(scene, receipt);
				const auto path = std::filesystem::path(L"Build/shape-p34-ui")/(L"v2-"+std::to_wstring(presetIndex)+(dark ? L"-dark-" : L"-light-")+std::to_wstring(static_cast<int>(scale*100))+L"-"+layer+L".png");
				expect(!pixels.empty() && SaveEditorPng(path, pixels.data(), receipt.cx, receipt.cy, receipt.cx*4), "bar and layer matrix writes actual production bitmap");
				report<<"SCREENSHOT "<<path.string()<<'\n'; std::fprintf(stderr, "Shape editor screenshot: %s\n", path.string().c_str());
			};
			saveLayer(L"palette");
			if (preset == PresetKind::Rectangle && scale == 1 && dark && std::wstring(language) == L"zh-CN")
			{
				// 只替换离屏进程的颜色顺序，和组件页一样按完整列表发布，不写盘。
				auto& colors = Inkeys::config.UI.Bar.Panels.Draw.ColorRows;
				const auto savedOrder = colors.Snapshot();
				auto order = savedOrder;
				const auto publishOrder = [&] { colors.Replace(order); };
				const auto settleColors = [&]
				{
					for (int f = 0; f < 70; ++f) { now += std::chrono::milliseconds(17); scene.Advance(now); }
					expect(SUCCEEDED(present()), "reordered editor palette renders"); scene.CommitPresented();
				};
				const auto buttonPoint = [&](unsigned id)
				{
					const auto& frame = scene.impl_->presented; const auto rect = frame.buttons[id].boundsDip;
					return POINT{frame.bounds.left + static_cast<LONG>(std::lround((rect.left + rect.right) * frame.scale / 2)),
						frame.bounds.top + static_cast<LONG>(std::lround((rect.top + rect.bottom) * frame.scale / 2))};
				};
				for (const bool reordered : {false, true})
				{
					order = DefaultList(PanelListId::DrawColors);
					if (reordered) std::reverse(order.begin(), order.end());
					publishOrder(); settleColors();
					for (size_t slot = 0; slot < order.size(); ++slot)
					{
						const auto& keys = DrawColorKeys(); const auto& key = order[slot];
						const auto id = static_cast<unsigned>(std::find(keys.begin(), keys.end(), key) - keys.begin());
						const auto button = id < 11 ? Swatch + id : Custom;
						const auto frame = scene.impl_->presented; const auto rect = frame.buttons[button].boundsDip;
						const auto pose = frame.poses[2];
						expect(std::abs((rect.left + rect.right) / 2 - pose.x - (20 + slot % 6 * 35) * pose.scale) < .01
							&& std::abs((rect.top + rect.bottom) / 2 - pose.y - (20 + slot / 6 * 35) * pose.scale) < .01,
							"editor palette uses saved key positions including relocated Custom");
						const auto point = buttonPoint(button);
						expect(scene.Hit(point).button == button, "editor visible slot hits its stable color identity");
						if (id < 11)
						{
							const auto color = GetPresetColor(static_cast<BarThemePresetColorEnum>(id));
							expect(scene.impl_->swatchSurfaces[id].fill->val == color
								&& (scene.impl_->buttons[button]->state->state == WidgetState::Selected)
									== ((color & 0x00FFFFFF) == ShapeRgbToUiColor(frame.snapshot->object->style.strokeRgb)),
								"editor swatch fill and selected badge follow color identity");
							actions.clear(); scene.Pointer(WM_LBUTTONDOWN, point); scene.Pointer(WM_LBUTTONUP, point);
							expect(actions.size() == 1 && actions.back().kind == ShapeUiActionKind::SetStyle
								&& actions.back().style.strokeRgb == UiColorToShapeRgb(color) && scene.impl_->colorOpen.load(),
								"editor swatch Pointer click applies the displayed color and keeps palette open");
						}
						else
						{
							scene.Pointer(WM_LBUTTONDOWN, point); scene.Pointer(WM_LBUTTONUP, point);
							expect(scene.impl_->pickerOpen.load(), "editor relocated Custom Pointer click opens picker");
							settleColors();
							const auto close = buttonPoint(PickerClose);
							scene.Pointer(WM_LBUTTONDOWN, close); scene.Pointer(WM_LBUTTONUP, close); settleColors();
							expect(!scene.impl_->pickerOpen.load() && scene.impl_->colorOpen.load(), "closing relocated picker preserves palette");
						}
					}
				}
				const auto point = buttonPoint(Swatch); actions.clear();
				scene.Pointer(WM_LBUTTONDOWN, point);
				order = DefaultList(PanelListId::DrawColors); publishOrder();
				scene.Pointer(WM_LBUTTONUP, point);
				expect(actions.size() == 1 && actions.back().style.strokeRgb == UiColorToShapeRgb(GetPresetColor(static_cast<BarThemePresetColorEnum>(0))),
					"unpresented editor order change cannot remap release from the visible swatch");
				settleColors();
				const auto newPoint = buttonPoint(Swatch); actions.clear(); scene.Pointer(WM_LBUTTONDOWN, newPoint);
				std::reverse(order.begin(), order.end()); publishOrder(); settleColors();
				scene.Pointer(WM_LBUTTONUP, newPoint);
				expect(actions.empty(), "presented reorder under a held pointer cannot select a different color");
				colors.Replace(savedOrder);
				settleColors(); actions.clear();
			}
			scene.impl_->Activate(Custom, scene.impl_->presented, {});
			for (int f = 0; f<70; ++f) { now += std::chrono::milliseconds(17); scene.Advance(now); }
			expect(scene.impl_->candidate.pickerLayer && scene.impl_->candidate.paletteLayer, "custom entry opens picker above palette");
			expect(SUCCEEDED(present()), "picker marker, RGB and preview use production source"); scene.CommitPresented();
						saveLayer(L"picker");
			actions.clear();
			const auto pickerFrame = scene.impl_->presented; const auto palette = pickerFrame.palette;
			const POINT pick{pickerFrame.bounds.left+static_cast<LONG>((palette.left+(palette.right-palette.left)*.3)*scale),
				pickerFrame.bounds.top+static_cast<LONG>((palette.top+(palette.bottom-palette.top)*.4)*scale)};
			scene.Pointer(WM_LBUTTONDOWN, pick); scene.Pointer(WM_MOUSEMOVE, {pick.x+5, pick.y+3});
			expect(actions.empty(), "picker moves emit no object preview or history action");
			now += std::chrono::milliseconds(17); scene.Advance(now);
			expect(scene.impl_->candidate.snapshot->object->style == pickerFrame.snapshot->object->style
				&& scene.impl_->candidate.pickerColor == scene.impl_->colorPicker.PreviewColor() && scene.impl_->candidate.pickerColor != pickerFrame.pickerColor
				&& scene.impl_->candidate.markerVisible
				&& scene.impl_->candidate.markerX == scene.impl_->colorPicker.colorPickerMarkerX && scene.impl_->candidate.markerY == scene.impl_->colorPicker.colorPickerMarkerY,
				"picker marker and preview change locally while object style stays authoritative");
			expect(SUCCEEDED(present()), "picker drag paints local feedback including actual bar color entry"); scene.CommitPresented();
			scene.Pointer(WM_LBUTTONUP, {pick.x+5, pick.y+3});
			expect(std::count_if(actions.begin(), actions.end(), [](const auto& action) { return action.kind == ShapeUiActionKind::SetStyle; }) == 1
				&& actions.back().kind == ShapeUiActionKind::SetStyle && actions.back().identity == pickerFrame.snapshot->identity,
				"picker release commits one style action with frozen identity");
			actions.clear();
			scene.Pointer(WM_LBUTTONDOWN, pick); scene.Pointer(WM_MOUSEMOVE, {pick.x+8, pick.y+4}); scene.CancelPointer();
			expect(actions.empty() && !scene.impl_->colorPicker.colorPickerPointerPressed, "cancelled picker drag emits no object transaction");
			// 固定时间推进生产长按状态，不等待真实两秒，也不放宽原提交断言。
			const auto holdStart = std::chrono::steady_clock::now();
			scene.Pointer(WM_LBUTTONDOWN, pick);
			scene.impl_->colorPicker.SampleHold(holdStart+std::chrono::milliseconds(2100));
			const auto lockedColor = scene.impl_->colorPicker.PreviewColor();
			scene.Pointer(WM_MOUSEMOVE, {pick.x+25, pick.y+20});
			expect(scene.impl_->colorPicker.colorPickerHoldLocked && scene.impl_->colorPicker.PreviewColor() == lockedColor && actions.empty(),
			 "picker hold locks local color without changing object style");
			scene.Pointer(WM_LBUTTONUP, {pick.x+25, pick.y+20});
			expect(actions.size() == 1 && actions.back().kind == ShapeUiActionKind::SetStyle
			 && actions.back().style.strokeRgb == UiColorToShapeRgb(lockedColor), "locked picker still commits exactly once on release");
			actions.clear();
			scene.impl_->CloseTopLayer();
			for (int f = 0; f<70; ++f) { now += std::chrono::milliseconds(17); scene.Advance(now); }
			expect(SUCCEEDED(present()), "palette remains after picker exit"); scene.CommitPresented();
			actions.clear();
			scene.impl_->Activate(Swatch+2, scene.impl_->presented, {});
			expect(actions.size() == 1 && actions[0].kind == ShapeUiActionKind::SetStyle && actions[0].style.strokeRgb == 0xFF8B00u
				&& actions[0].style.fillRgb == 0xFF8B00u, "orange preset COLORREF maps explicitly to Shape 0xRRGGBB without swapping red and blue");
			if (!actions.empty())
			{
				snapshot = std::make_shared<ShapeUiSnapshot>(*snapshot);
				const auto restyled = RestyleShape(*snapshot->object, actions[0].style, snapshot->object->revision+1,
				{
					scale
				});
				expect(restyled.has_value(), "color fixture applies the same typed restyle operation as production editing");
				if (restyled) snapshot->object = *restyled;
				++snapshot->identity.generation;
				scene.Configure(snapshot, work, {});
				for (int f = 0; f<70; ++f)
				{
					now += std::chrono::milliseconds(17);
					scene.Advance(now);
				}
				expect(SUCCEEDED(present()), "restyling moves the existing colorSelect check to the actual object color");
				scene.CommitPresented();
				expect(scene.impl_->buttons[Swatch+2]->state->state == WidgetState::Selected && scene.impl_->buttons[Swatch+2]->icon.pct.val == 1,
					"selected swatch uses shared colorSelect SVG state");
			}
			actions.clear();
			scene.impl_->CloseTopLayer();
			actions.clear(); scene.impl_->Activate(Finish,scene.impl_->presented,{});
			expect(actions.size()==1 && actions.back().kind==ShapeUiActionKind::CloseEditor && scene.impl_->memberWanted[Finish],"finish check is available and closes the current editor through the terminal action");
			for (unsigned id : {FlipHorizontal,FlipVertical}) {
				expect(scene.impl_->memberWanted[id] == (preset!=PresetKind::Circle),"only rotationally symmetric circle omits screen-axis flips");
				actions.clear(); scene.impl_->Activate(id,scene.impl_->presented,{});
				expect(actions.size()==1 && actions.back().kind==(id==FlipHorizontal ? ShapeUiActionKind::FlipHorizontal : ShapeUiActionKind::FlipVertical),"flip button publishes its distinct object action");
				expect(!scene.impl_->buttons[id]->icon.svg.GetVal().empty(),"flip button uses embedded dedicated icon");
			}
			for (unsigned id : {Rotate45,Rotate90}) {
				expect(scene.impl_->memberWanted[id] == (preset!=PresetKind::Circle && preset<PresetKind::Cuboid),"rotation is visible only for non-circle planar presets");
				actions.clear(); scene.impl_->Activate(id,scene.impl_->presented,{});
				expect(actions.size()==1 && actions.back().kind==(id==Rotate45 ? ShapeUiActionKind::Rotate45Clockwise : ShapeUiActionKind::Rotate90Clockwise),"rotation button publishes its distinct property action");
				expect(!scene.impl_->buttons[id]->icon.svg.GetVal().empty(),"rotation button uses its embedded dedicated icon");
				if (scene.impl_->memberWanted[id]) expect(scene.impl_->y[id].tar==scene.impl_->y[Finish].tar && scene.impl_->x[id].tar>scene.impl_->x[FlipVertical].tar && scene.impl_->x[id].tar<scene.impl_->x[Finish].tar,"rotation follows flips on the bottom row before Finish");
			}
			expect(ToolbarItems.back()==Finish && (preset==PresetKind::Circle || preset>=PresetKind::Cuboid || scene.impl_->x[Rotate45].tar<scene.impl_->x[Rotate90].tar),"45 then 90 then Finish preserves explicit toolbar order");
			expect(scene.impl_->twoRows && scene.impl_->y[Finish].tar>scene.impl_->y[Color].tar && (preset==PresetKind::Circle || scene.impl_->x[Finish].tar>scene.impl_->x[FlipVertical].tar),"two-row toolbar places finish after both flips on the bottom row");
			scene.ReleaseDeviceResources();
			expect(SUCCEEDED(scene.EnsureDeviceResources()), "editor device resources rebuild");
			expect(SUCCEEDED(present()), "rebuilt resources still present actual SVG controls");
			scene.Configure({}, work, {});
			for (int frame = 0; frame<70; ++frame)
			{
				now += std::chrono::milliseconds(17);
				scene.Advance(now);
				if (frame == 10) expect(scene.impl_->handles.empty(), "all handle exit animations finish after their 0.16 second duration");
				if (frame == 16) expect(!scene.Visible() && !scene.AnimationActive(), "editor retires after the 0.24 second surface exit");
			}
			expect(!scene.Visible() && !scene.AnimationActive(), "closed editor retires and stops animation wakeups");
			scene.CommitPresented(false);
			for (int f = 0; f < 3; ++f)
			{
				scene.Configure({}, work, {});
				now += std::chrono::milliseconds(17);
				expect(!scene.Advance(now) && !scene.AnimationActive() && !scene.Visible() && !scene.impl_->snapshot,
					"retired editor remains asleep without recreating snapshot handles");
			}
		}

		// 下方空间只差一小段时，贴边覆盖色板，仍与入口对齐且保持原尺寸。
		{
			bool below = true;
			const auto pose = ResolveEditorPickerPose(1, {0, 0, 1000, 600}, {100, 340, 315, 415}, 295, 395, true, below);
			expect(below && pose.scale == 1 && pose.x == 145 && pose.y == 391,
				"picker stays near its trigger and overlaps the palette at the work edge");
		}
		// 四角与固定像素小工作区：命中、适配和批次都使用生产surface，不复制布局算法。
		for (float scale : {1.f, 1.5f, 2.f}) for (unsigned workSize = 0; workSize<3; ++workSize) for (unsigned corner = 0; corner<4; ++corner)
		{
			if (!Inkeys::Testing::TakeShard()) continue;
			++scenes;
			const bool smallWork = workSize != 0;
			const RECT work{0, 0, workSize == 2 ? 160L : smallWork ? 560L : static_cast<LONG>(900*scale),
				workSize == 2 ? 300L : smallWork ? 420L : static_cast<LONG>(700*scale)};
			ToolSpec tool; tool.preset = PresetKind::RegularPolygon; tool.creationMode = CreationMode::CenterRadius; tool.sides = 5;
			ObjectId id{}; id[0] = 7; ShapeStyle objectStyle; objectStyle.width = 4;
			auto shape = MakePresetShape(tool, {0, 0}, {35, 25}, objectStyle, id);
			expect(shape.has_value(), "corner fixture creates regular polygon"); if (!shape) continue;
			shape->transform.dx = static_cast<float>(corner&1 ? work.right-35 : 35);
			shape->transform.dy = static_cast<float>(corner&2 ? work.bottom-25 : 25);
			auto snapshot = std::make_shared<ShapeUiSnapshot>(); snapshot->object = *shape;
			snapshot->identity.session = 17; snapshot->identity.objectId = id; snapshot->displayScale = scale;
			snapshot->handles = BuildEditHandles(*shape, {scale}, &snapshot->frameRect);
			GeometryResult geometry; BuildGeometry(*shape, geometry, {scale}); snapshot->bounds = geometry.bounds;
			LayerTestShapeEditor scene{graphics}; std::vector<ShapeUiAction> actions;
			scene.SetActionSink([&](const auto& action) { actions.push_back(action); });
			const auto click = [&](unsigned id)
			{
				const auto frame = scene.impl_->presented; const auto r = frame.buttons[id].boundsDip;
				const POINT point{frame.bounds.left+static_cast<LONG>((r.left+r.right)*scale/2), frame.bounds.top+static_cast<LONG>((r.top+r.bottom)*scale/2)};
				expect(scene.Hit(point).button == id, "visible member is located by transformed production hit snapshot");
				scene.Pointer(WM_LBUTTONDOWN, point); scene.Pointer(WM_LBUTTONUP, point);
			};
			const auto contained = [&](D2D1_RECT_F r)
			{
				const auto b = scene.Bounds();
				return b.left+r.left*scale >= work.left+5*scale-.01 && b.top+r.top*scale >= work.top+5*scale-.01
					&& b.left+r.right*scale <= work.right-5*scale+.01 && b.top+r.bottom*scale <= work.bottom-5*scale+.01;
			};
			const auto settle = [&]()
			{
				for (int f = 0; f<35; ++f)
				{
					now += std::chrono::milliseconds(17); scene.Advance(now); const auto& frame = scene.impl_->candidate;
					if (frame.visible)
					{
						expect(contained(frame.toolbar), "bar remains in work area during every panel motion frame");
						if (frame.sidesLayer) expect(contained(frame.parameters), "sides motion remains in work area");
						if (frame.paletteLayer) expect(contained(frame.colors), "palette motion remains in work area");
						if (frame.pickerLayer)
						{
							expect(contained(frame.picker), "picker Back overshoot remains in work area");
							expect(frame.picker.right > frame.picker.left && frame.picker.bottom > frame.picker.top,
								"picker retains positive area even when lower panels occupy the work area");
						}
					}
				}
					scene.CommitPresented();
				std::vector<bool> separators;
				for (const auto& item : scene.impl_->attributes.Snapshot())
				{
					if (item->preset == BarButtonPresetEnum::Divider)
					{
						const auto found = std::find(scene.impl_->dividers.begin(), scene.impl_->dividers.end(), item);
						if (found != scene.impl_->dividers.end() && scene.impl_->dividerWanted[static_cast<size_t>(found-scene.impl_->dividers.begin())]) separators.push_back(true);
					}
					else for (unsigned id : ToolbarItems) if (id && scene.impl_->buttons[id] == item && scene.impl_->memberWanted[id]) separators.push_back(false);
				}
				if (!separators.empty())
				{
					expect(!separators.front() && !separators.back(), "visible groups have no leading or trailing divider");
					for (size_t i = 1; i<separators.size(); ++i) expect(!(separators[i-1] && separators[i]), "hidden groups never leave adjacent dividers");
				}
			};
			scene.Configure(snapshot, work, {}); settle();
			expect(contained(scene.impl_->candidate.toolbar), "bar fits each corner including work areas requiring less than .75 scale");
			expect(scene.impl_->toolbarFit>0 && scene.impl_->toolbarFit <= 1 && (!smallWork || scale<2 || scene.impl_->twoRows), "overflow uses uniform fit then thickness row");
			if (workSize == 2) expect(scene.impl_->twoRows && scene.impl_->toolbarFit<.75, "two rows continue uniform scaling below .75 until they fit");
			click(SidesEntry); settle();
			expect(scene.impl_->candidate.sidesLayer && contained(scene.impl_->candidate.parameters), "sides layer fits work area");
						if (workSize == 1 && corner == 0)
			{
				SIZE receipt{};
				expect(SUCCEEDED(scene.EnsureDeviceResources()), "small-work sides target initializes");
				expect(SUCCEEDED(scene.Present([&](SIZE size)->BOOL { receipt = size; return TRUE; })), "small-work sides emits real Draw3 layer bitmap");
				const auto pixels = ReadEditorPixels(scene, receipt); unsigned visibleNumbers = 0;
				for (unsigned id = Sides; id<Swatch; ++id)
				{
					const auto& b = *scene.impl_->buttons[id]; const auto pose = scene.impl_->candidate.poses[1];
					const auto rect = pose.Apply({b.name.inhX+3, b.name.inhY+3, b.name.inhX+b.name.w.val-3, b.name.inhY+b.name.h.val-3});
					const POINT blank{static_cast<LONG>((pose.x+(b.button.inhX+b.button.w.val/2)*pose.scale)*scale), static_cast<LONG>((pose.y+(b.button.inhY+2)*pose.scale)*scale)};
					const auto evidence = InspectEditorGlyph(pixels, receipt, {static_cast<FLOAT>(rect.left*scale), static_cast<FLOAT>(rect.top*scale), static_cast<FLOAT>(rect.right*scale), static_cast<FLOAT>(rect.bottom*scale)}, blank, b.name.color.val);
					if (evidence.pixels >= 2 && evidence.peak>.30) ++visibleNumbers;
				}
				expect(visibleNumbers == 12, "small-work sides layer keeps all twelve real number glyphs reachable");
				const auto path = std::filesystem::path(L"Build/shape-p34-ui")/(L"v2-sides-small-"+std::to_wstring(static_cast<int>(scale*100))+L".png");
				expect(!pixels.empty() && SaveEditorPng(path, pixels.data(), receipt.cx, receipt.cy, receipt.cx*4), "small-work sides writes actual PNG evidence");
				report<<"SCREENSHOT "<<path.string()<<'\n'; std::fprintf(stderr, "Shape editor screenshot: %s\n", path.string().c_str());
			}
			click(Sides+11);
			expect(actions.size() == 1 && actions.back().kind == ShapeUiActionKind::SetSides && actions.back().sides == 14 && scene.impl_->sidesOpen.load(), "5x3 sides layer applies fourteen and stays open");
			if (!actions.empty()) { const auto changed = BuildShapePropertyCandidate(*shape, actions.back(), 2); expect(changed && changed->construction->tool.sides == 14, "sides action uses existing SetRegularSides candidate path"); }
			scene.impl_->CloseTopLayer(); settle(); actions.clear();
			click(Color); settle();
			expect(contained(scene.impl_->candidate.toolbar) && contained(scene.impl_->candidate.colors), "bar and palette fit four corners and small work area");
			click(PaletteClose);
			now += std::chrono::milliseconds(17); scene.Advance(now);
			expect(std::abs(scene.impl_->paletteMotion.Timeline().GetRemainingDuration() - .383) < .002,
				"editor palette close uses the full .4 second motion");
			now += std::chrono::milliseconds(183); scene.Advance(now);
			expect(scene.impl_->paletteMotion.Geometry() > 1.0,
				"editor palette close keeps the EaseInBack rebound segment");
			settle();
			expect(!scene.impl_->candidate.paletteLayer && scene.impl_->candidate.visible && actions.empty(),
				"palette finishes closing while the editor remains active");
			click(Color); settle();
			click(Custom); settle();
			expect(contained(scene.impl_->candidate.toolbar) && contained(scene.impl_->candidate.colors) && contained(scene.impl_->candidate.picker), "bar plus both layers remain inside work area");
			expect(scene.impl_->palettePanel.pct.val == BarDrawAttributeSurfaceOpacity && !scene.impl_->palettePanel.residentSurface
				&& scene.impl_->colorPicker.Shape(ColorPickerPart::Panel)->pct.val == BarDrawAttributeSurfaceOpacity && !scene.impl_->colorPicker.Shape(ColorPickerPart::Panel)->residentSurface, "layers retain fixed .95 surface opacity independently of resident settings");
			// 工作区空白也属于弹层输入屏障；一次按下/抬起不能继续触发下层动作。
			const POINT outside{work.left+1, work.top+1};
			expect(scene.Hit(outside).button == OutsideLayerHit, "topmost layer captures an outside work-area click");
			scene.Pointer(WM_LBUTTONDOWN, outside); scene.Pointer(WM_LBUTTONUP, outside);
			expect(!scene.impl_->pickerOpen.load() && scene.impl_->colorOpen.load() && actions.empty(), "outside click closes only picker and emits no lower-layer action"); settle();
			scene.Pointer(WM_LBUTTONDOWN, outside); scene.Pointer(WM_LBUTTONUP, outside);
			expect(!scene.impl_->colorOpen.load() && actions.empty(), "second outside click closes only palette");
			settle();
			// 同一surface切换对象，旧会话所有位置与透明度必须丢弃。
			auto switched = std::make_shared<ShapeUiSnapshot>(*snapshot); ++switched->identity.session; switched->identity.objectId[1] = 1;
			const auto other = MakePresetShape({PresetKind::Rectangle, CreationMode::Drag}, {0, 0}, {60, 40}, objectStyle, switched->identity.objectId);
			expect(other.has_value(), "second object has different members and position"); if (!other) continue;
			switched->object = *other; switched->object->transform.dx = static_cast<float>(corner&1 ? 40 : work.right-80);
			switched->object->transform.dy = static_cast<float>(corner&2 ? 40 : work.bottom-80);
			switched->handles = BuildEditHandles(*switched->object, {scale}, &switched->frameRect);
			BuildGeometry(*switched->object, geometry, {scale}); switched->bounds = geometry.bounds;
			scene.Configure(switched, work, {}); now += std::chrono::milliseconds(17); scene.Advance(now);
			for (unsigned id = 1; id<Count; ++id) if (id != Rotate) expect(scene.impl_->x[id].IsSame() && scene.impl_->y[id].IsSame(), "switch-object first frame equals all member targets");
			for (size_t di = 0; di<scene.impl_->dividers.size(); ++di) expect(scene.impl_->dividerX[di].IsSame() && scene.impl_->dividerY[di].IsSame(), "switch-object divider never flies from previous session");
			expect(scene.impl_->toolbarMotion.Active() && scene.impl_->toolbarMotion.Geometry()<1, "switch-object restarts full compact panel motion"); settle();
			auto mixed = std::make_shared<ShapeUiSnapshot>(*switched); mixed->object->style.stroke = mixed->object->style.fill = true;
			scene.Configure(mixed, work, {}); now += std::chrono::milliseconds(17); scene.Advance(now); scene.CommitPresented();
			expect(!scene.impl_->memberWanted[Style+2] && scene.impl_->buttons[Style]->state->state == WidgetState::Selected
				&& scene.impl_->buttons[Style+1]->state->state == WidgetState::Selected,"legacy mixed object selects outline and fill without a third entry");
			actions.clear(); scene.impl_->Activate(Style+1,scene.impl_->presented,{});
			expect(actions.size() == 1 && !actions.back().style.stroke && actions.back().style.fill && mixed->object->style.stroke && mixed->object->style.fill,
				"only clicking a retained entry converts legacy mixed object to single fill mode");
			// 切换填充后，隐藏的线型与粗细锚到前一可见样式；同一批次在前半程可加入。
			auto fill = std::make_shared<ShapeUiSnapshot>(*switched); fill->object->style.stroke = false; fill->object->style.fill = true;
			const double beforeX = scene.impl_->x[Pattern].val;
			scene.Configure(fill, work, {}); now += std::chrono::milliseconds(17); scene.Advance(now);
			expect(std::abs(scene.impl_->x[Pattern].dur-.4)<.001 && std::abs(scene.impl_->toolbarWidthValue.dur-.4)<.001
				&& scene.impl_->x[Pattern].tar == scene.impl_->x[Style+1].tar && scene.impl_->y[Pattern].tar == scene.impl_->y[Style+1].tar,
				"hidden group and toolbar width use .4 second anchored batch");
			expect(!scene.impl_->memberWanted[Pattern] && !scene.impl_->memberWanted[Thickness] && !scene.impl_->memberWanted[Aux+2],
				"pure fill hides stroke and auxiliary controls while retaining their object style bits");
			expect(fill->object->style.auxiliary == switched->object->style.auxiliary,"fill fixture preserves auxiliary state until an explicit toggle");
			expect(std::abs(scene.impl_->x[Pattern].val-beforeX)<std::abs(scene.impl_->x[Pattern].tar-beforeX), "group hide starts continuously without jumping to anchor");
			now += std::chrono::milliseconds(50); scene.Advance(now);
			const double remaining = scene.impl_->memberBatch.GetRemainingDuration();
			scene.Configure(switched, work, {}); now += std::chrono::milliseconds(17); scene.Advance(now);
			expect(std::abs(scene.impl_->toolbarWidthValue.dur-remaining)<.001, "early reversal joins existing batch remaining duration"); settle();
			scene.Configure({}, work, {}); now += std::chrono::milliseconds(17); scene.Advance(now);
			expect(scene.impl_->toolbarMotion.Active() && scene.impl_->toolbarMotion.TargetGeometry() == 0, "close uses panel motion to compact anchor"); settle();
			expect(!scene.impl_->snapshot && !scene.impl_->initialized && !scene.Visible(), "close retires snapshot and layout after .24 second motion");
		}
		// 浮条文字字号取整目标取展开态：开合逐帧走生产呈现，文字按钮的修正目标全程不变，不随当前回弹/紧凑倍率逐帧取整。
		{
			++scenes;
			const float scale = 1.25f;
			const RECT work{0, 0, static_cast<LONG>(900*scale), static_cast<LONG>(700*scale)};
			ToolSpec tool; tool.preset = PresetKind::RegularPolygon; tool.creationMode = CreationMode::CenterRadius; tool.sides = 5;
			ObjectId id{}; id[0] = 9; ShapeStyle objectStyle; objectStyle.width = 4;
			auto shape = MakePresetShape(tool, {0, 0}, {35, 25}, objectStyle, id);
			expect(shape.has_value(), "font target fixture creates regular polygon");
			if (shape)
			{
				shape->transform.dx = 400; shape->transform.dy = 300;
				auto snapshot = std::make_shared<ShapeUiSnapshot>(); snapshot->object = *shape;
				snapshot->identity.session = 19; snapshot->identity.objectId = id; snapshot->displayScale = scale;
				snapshot->handles = BuildEditHandles(*shape, {scale}, &snapshot->frameRect);
				GeometryResult geometry; BuildGeometry(*shape, geometry, {scale}); snapshot->bounds = geometry.bounds;
				LayerTestShapeEditor scene{graphics};
				auto sink = [](SIZE)->BOOL { return TRUE; };
				std::vector<std::pair<unsigned, double>> targets;
				std::array<unsigned, 2> movingSamples{}, sidesSamples{};
				const auto frame = [&](const char* phase, size_t direction)
				{
					now += std::chrono::milliseconds(17); scene.Advance(now);
					if (!scene.impl_->candidate.visible) return;
					const double poseScale = scene.impl_->candidate.poses[0].scale;
					const bool moving = std::abs(poseScale-scene.impl_->candidate.fontTargetScales[0])>.001;
					expect(SUCCEEDED(scene.EnsureDeviceResources()) && SUCCEEDED(scene.Present(sink)), "font target frame presents");
					scene.CommitPresented();
					bool sampled = false;
					for (unsigned item : ToolbarItems)
					{
						if (!item || !scene.impl_->buttons[item]) continue;
						const auto& word = scene.impl_->buttons[item]->name;
						// 只采样本帧确实绘制过的文字（面板与文字可见），跳过修正类构造时的默认系数 1。
						if (!word.enable.val || word.content.GetVal().empty() || word.pct.val<.05 || scene.impl_->candidate.panelOpacity[0]<.05) continue;
						sampled = true;
						const auto found = std::find_if(targets.begin(), targets.end(), [&](const auto& t) { return t.first == item; });
						if (found == targets.end()) targets.emplace_back(item, word.fontCorrection.Target());
						else expect(word.fontCorrection.Target() == found->second, phase);
						// 边数按钮 13 DIP：静止目标即展开态 floor(T)/T，T = 13 × 显示倍率 × 工具栏展开态倍率。
						if (item == SidesEntry)
						{
							if (moving) ++sidesSamples[direction];
							const double t = static_cast<double>(word.size.tar)*scale*scene.impl_->candidate.fontTargetScales[0];
							expect(std::abs(word.fontCorrection.Target()-std::floor(t)/t)<1e-9, "toolbar text rounds against the expanded floor(T)/T target");
						}
					}
					if (sampled && moving) ++movingSamples[direction];
				};
				scene.Configure(snapshot, work, {});
				for (int f = 0; f<35; ++f) frame("opening toolbar text keeps the expanded font rounding target", 0);
				expect(std::abs(scene.impl_->candidate.poses[0].scale-scene.impl_->candidate.fontTargetScales[0])<1e-9, "settled toolbar pose equals its expanded font target scale");
				scene.Configure({}, work, {});
				for (int f = 0; f<35; ++f) frame("closing toolbar text keeps the expanded font rounding target", 1);
				expect(!targets.empty() && movingSamples[0]>2 && movingSamples[1]>2 && sidesSamples[0]>2 && sidesSamples[1]>2, "font target fixture samples drawn toolbar and sides text while opening and while closing");
			}
		}
		// 窄工作区取色器走回退适配：整体收起时下层同步收缩，取色器展开态字号倍率仍按各层展开态求得，全程不变且等于静止实际倍率。
		{
			++scenes;
			bool exercised = false;
			for (const LONG width : {LONG{280}, LONG{260}, LONG{240}, LONG{220}})
			{
				const RECT work{0, 0, width, 430};
				ToolSpec tool; tool.preset = PresetKind::RegularPolygon; tool.creationMode = CreationMode::CenterRadius; tool.sides = 5;
				ObjectId id{}; id[0] = 10; ShapeStyle objectStyle; objectStyle.width = 4;
				auto shape = MakePresetShape(tool, {0, 0}, {30, 20}, objectStyle, id);
				if (!shape) { expect(false, "picker fallback fixture creates regular polygon"); break; }
				shape->transform.dx = static_cast<float>(width/2); shape->transform.dy = 215;
				auto snapshot = std::make_shared<ShapeUiSnapshot>(); snapshot->object = *shape;
				snapshot->identity.session = 21; snapshot->identity.objectId = id; snapshot->displayScale = 1;
				snapshot->handles = BuildEditHandles(*shape, {1}, &snapshot->frameRect);
				GeometryResult geometry; BuildGeometry(*shape, geometry, {1}); snapshot->bounds = geometry.bounds;
				LayerTestShapeEditor scene{graphics};
				const auto advance = [&](int frames) { for (int f = 0; f<frames; ++f) { now += std::chrono::milliseconds(17); scene.Advance(now); } };
				scene.Configure(snapshot, work, {}); advance(35);
				scene.impl_->colorOpen = true; scene.impl_->pickerOpen = true; scene.Configure(snapshot, work, {}); advance(40);
				const auto& rest = scene.impl_->candidate;
				if (!rest.pickerLayer) continue;
				const double restScale = rest.fontTargetScales[3];
				expect(std::abs(restScale-rest.poses[3].scale)<1e-9, "resting picker font target equals its actual fitted scale");
				if (!(restScale>0 && restScale<1-1e-6)) continue;
				exercised = true;
				const double restPalette = rest.poses[2].scale;
				unsigned shrinkingFrames = 0;
				scene.Configure({}, work, {});
				for (int f = 0; f<35; ++f)
				{
					advance(1);
					if (!scene.impl_->candidate.pickerLayer) continue;
					if (scene.impl_->candidate.poses[2].scale<restPalette-1e-6) ++shrinkingFrames;
					expect(scene.impl_->candidate.fontTargetScales[3] == restScale, "fitted picker keeps its expanded font target while lower layers shrink on close");
				}
				expect(shrinkingFrames>0, "picker fallback fixture samples frames where the palette shrinks while the picker is visible");
				break;
			}
			expect(exercised, "picker fallback font fixture reaches a fitted picker scale below 1");
		}
		// 高频拖动：真实Bridge对同一手势预览latest-wins，终结意图在队列拥塞时仍按序送达。
		{
			++scenes;
			auto state = std::make_shared<ShapeUiSnapshot>();
			state->identity.session = 88;
			state->identity.objectId[0] = 8;
			state->object = ShapeObject{};
			state->object->id = state->identity.objectId;
			Bridge::StateBridge bridge(6);
			bool full = false;
			ShapeIntentSender sender{[&](const ShapeUiAction& a)
			{
				return full ? Bridge::CommandResult::QueueFull : bridge.PublishShapeAction(a);
			}, [&]
			{
				return state;
			}};
			ShapeUiAction a;
			a.identity = state->identity;
			a.kind = ShapeUiActionKind::BeginEdit;
			a.handleId = 3;
			a.down = {10, 10};
			expect(sender.Send(a), "coalescing fixture accepts BeginEdit");
			a.kind = ShapeUiActionKind::PreviewEdit;
			bool previewsAccepted = true;
			for (int i = 0; i<1000; ++i)
			{
				a.point = {static_cast<float>(i), static_cast<float>(2*i)};
				previewsAccepted&=sender.Send(a);
			}
			expect(previewsAccepted, "1000 high-frequency moves never hit queue capacity");
			full = true;
			a.kind = ShapeUiActionKind::CommitEdit;
			a.point = {2000, 3000};
			expect(sender.Send(a), "congested commit is retained as a terminal intent");
			a.kind = ShapeUiActionKind::PreviewEdit;
			expect(!sender.Send(a), "a preview behind a pending terminal is dropped instead of overtaking it");
			full = false;
			const auto now = std::chrono::steady_clock::now();
			expect(sender.Tick(now) == std::chrono::steady_clock::time_point::max(), "retry delivers the pending commit");
			Bridge::Command command;
			std::vector<ShapeUiAction> drained;
			while (bridge.TryConsume(command)) if (command.shapeAction) drained.push_back(*command.shapeAction);
			expect(drained.size() == 3 && drained[0].kind == ShapeUiActionKind::BeginEdit && drained[1].kind == ShapeUiActionKind::PreviewEdit
				&& drained[2].kind == ShapeUiActionKind::CommitEdit, "Begin, one latest preview and Commit remain in FIFO order");
			if (drained.size() == 3) expect(drained[1].point.x == 999 && drained[1].point.y == 1998 && drained[2].point.x == 2000,
				"surviving preview is the newest move and Commit carries the final point");
		}
		// 本地跟手：Draw3快照不更新时控制点仍按共享核心候选移动；拖动期间窗口不逐帧重建；抬手后等权威快照交还。
		{
			++scenes;
			ToolSpec tool;
			tool.preset = PresetKind::Rectangle;
			tool.creationMode = DefaultCreationMode(PresetKind::Rectangle);
			ShapeStyle shapeStyle;
			shapeStyle.width = 4;
			ObjectId id{};
			id[0] = 9;
			auto shape = MakePresetShape(tool, {200, 200}, {420, 330}, shapeStyle, id);
			expect(shape.has_value(), "tracking fixture creates a rectangle");
			if (shape)
			{
				constexpr float angle = .37f;
				shape->transform.m11 = std::cos(angle); shape->transform.m12 = std::sin(angle);
				shape->transform.m21 = -std::sin(angle); shape->transform.m22 = std::cos(angle);
				shape->transform.dx = 400; // 让整条浮条无需边缘钳制，专测逐Move的锚点偏移。
				auto snapshot = std::make_shared<ShapeUiSnapshot>();
				snapshot->object = *shape;
				snapshot->identity.session = 5;
				snapshot->identity.generation = 1;
				snapshot->identity.objectId = id;
				snapshot->identity.documentGeneration = 1;
				snapshot->identity.displayGeneration = 1;
				snapshot->displayScale = 1;
				snapshot->handles = BuildEditHandles(*shape, {1.f, .25f}, &snapshot->frameRect);
				GeometryResult geometry;
				BuildGeometry(*shape, geometry, {1.f, .25f});
				snapshot->bounds = geometry.bounds;
				LayerTestShapeEditor scene{graphics};
				std::vector<ShapeUiAction> actions;
				scene.SetActionSink([&](const auto& action)
				{
					actions.push_back(action);
				});
				const RECT work{0, 0, 1600, 1000};
				auto frame = [&]
				{
					scene.Configure(snapshot, work, {});
					now += std::chrono::milliseconds(17);
					scene.Advance(now);
					const bool needed = scene.NeedsPresent();
					if (needed && SUCCEEDED(scene.EnsureDeviceResources()) && SUCCEEDED(scene.Present([](const auto&)->BOOL
					{
						return TRUE;
					}))) scene.CommitPresented();
					return needed;
				};
				for (int f = 0; f<70; ++f) frame();
				expect(!frame(), "settled editor with unchanged snapshot skips rasterization and submission");
				const EditHandle* scaleHandle = nullptr;
				for (const auto& h : snapshot->handles) if (h.kind == EditHandleKind::Vertex && h.id == 1001)
				{
					scaleHandle = &h;
					break;
				}
				expect(scaleHandle != nullptr, "rectangle exposes its upper-right corner away from the bottom toolbar");
				if (scaleHandle)
				{
					const POINT down{static_cast<LONG>(scaleHandle->position.x), static_cast<LONG>(scaleHandle->position.y)};
					// 事件携带的是更早一帧的呈现代次；按下仍以最近成功呈现帧命中，不被吞掉。
					const auto presented = scene.PresentedGeneration();
					actions.clear();
					scene.Pointer(WM_LBUTTONDOWN, down, true, presented>1 ? presented-1 : presented);
					expect(!actions.empty() && actions.front().kind == ShapeUiActionKind::BeginEdit,
						"Down against an earlier successfully presented frame still begins the gesture");
					const auto sameShape = [](ShapeObject a, ShapeObject b)
					{
						a.revision = b.revision = 0;
						return a == b;
					};
					const std::uint32_t begun = actions.empty() ? scaleHandle->id : actions.front().handleId;
					EditSession reference;
					expect(reference.Begin(*shape, begun, {static_cast<float>(down.x), static_cast<float>(down.y)}, {1.f, .25f}), "reference session begins");
					// 断言屏幕包围框，而不是旋转后的局部底边中点。
					const auto screenDockAnchor = [](const ShapeUiSnapshot& state, bool below)
					{
						const auto& f = state.frameRect; const auto& transform = state.object->transform;
						const std::array<Vec2,4> corners{ApplyTransform(transform,{f.left,f.top}),ApplyTransform(transform,{f.right,f.top}),
							ApplyTransform(transform,{f.right,f.bottom}),ApplyTransform(transform,{f.left,f.bottom})};
						float left=corners[0].x,right=left,top=corners[0].y,bottom=top;
						for (const auto& corner : corners) { left=(std::min)(left,corner.x); right=(std::max)(right,corner.x); top=(std::min)(top,corner.y); bottom=(std::max)(bottom,corner.y); }
						return Vec2{(left+right)*.5f,below ? bottom : top};
					};
					unsigned tracked = 0;
					const auto allocations = scene.allocations;
					auto previousCapacity = scene.TargetBitmap()->GetPixelSize();
					bool monotonic = true;
					for (int step = 1; step <= 40; ++step)
					{
						const POINT move{down.x+step*5, down.y+step*3};
						scene.Pointer(WM_MOUSEMOVE, move, true, scene.PresentedGeneration());
						frame();
						const auto capacity = scene.TargetBitmap()->GetPixelSize();
						monotonic &= capacity.width >= previousCapacity.width && capacity.height >= previousCapacity.height;
						previousCapacity = capacity;
						if (reference.Preview({static_cast<float>(move.x), static_cast<float>(move.y)}, 100+step) && reference.Candidate())
						{
							const auto& shown = scene.impl_->presented.snapshot;
							const auto expectedHandles = BuildEditHandles(*reference.Candidate(), {1.f, .25f});
							if (shown && shown->object && sameShape(*shown->object, *reference.Candidate()) && shown->handles == expectedHandles)++tracked;
						}
						const auto& current = scene.impl_->snapshot;
						const auto& frameRect = current->frameRect;
						const auto anchor = screenDockAnchor(*current,true);
						const double expectedX = (std::clamp)(current->canvasOriginX+anchor.x-scene.impl_->toolbarWidthValue.val*scene.impl_->toolbarFit/2,5.,1595.-scene.impl_->toolbarWidthValue.val*scene.impl_->toolbarFit);
						const double expectedY = current->canvasOriginY+anchor.y+16;
						if (!(scene.impl_->toolbarBelow && std::abs(scene.impl_->toolbarX.tar-expectedX)<.001 && std::abs(scene.impl_->toolbarY.tar-expectedY)<.001)) report<<"TRACK_DIAGNOSTIC step="<<step<<" expected="<<expectedX<<","<<expectedY<<" actual="<<scene.impl_->toolbarX.tar<<","<<scene.impl_->toolbarY.tar<<" below="<<scene.impl_->toolbarBelow<<" width="<<scene.impl_->toolbarWidthValue.val<<" fit="<<scene.impl_->toolbarFit<<" frame="<<frameRect.left<<","<<frameRect.top<<","<<frameRect.right<<","<<frameRect.bottom<<"\n";
						expect(scene.impl_->toolbarBelow && std::abs(scene.impl_->toolbarX.tar-expectedX)<.001
							&& std::abs(scene.impl_->toolbarY.tar-expectedY)<.001 && scene.impl_->toolbarX.IsSame() && scene.impl_->toolbarY.IsSame(),
							"every Move retargets the horizontal dock while its position animation remains active");
					}
					expect(tracked == 40, "every move shows the shared-core candidate handles before any Draw3 snapshot arrives");
					expect(monotonic && scene.allocations-allocations <= 4, "drag tile grows in buckets and avoids per-frame texture recreation");
					expect(actions.size() == 41, "each move still emits one preview intent for Bridge coalescing");
					const POINT up{down.x+200, down.y+120};
					scene.Pointer(WM_LBUTTONUP, up, true, scene.PresentedGeneration());
					frame();
					expect(actions.back().kind == ShapeUiActionKind::CommitEdit, "Up emits the commit with the final point");
					reference.Preview({static_cast<float>(up.x), static_cast<float>(up.y)}, 200);
					const auto held = scene.impl_->presented.snapshot;
					expect(held && held->object && reference.Candidate() && sameShape(*held->object, *reference.Candidate()),
						"after Up the local candidate stays until Draw3 confirms, so handles do not snap back");
					if (reference.Candidate())
					{
						snapshot = std::make_shared<ShapeUiSnapshot>(*snapshot);
						snapshot->object = *reference.Candidate();
						snapshot->identity.generation = 7;
						snapshot->handles = BuildEditHandles(*snapshot->object, {1.f, .25f}, &snapshot->frameRect);
						GeometryResult g;
						BuildGeometry(*snapshot->object, g, {1.f, .25f});
						snapshot->bounds = g.bounds;
					}
					frame();
					const auto& committed = scene.impl_->snapshot;
					const auto& committedFrame = committed->frameRect;
					const auto committedAnchor = screenDockAnchor(*committed,scene.impl_->toolbarBelow);
					const double committedX = (std::clamp)(committed->canvasOriginX+committedAnchor.x-scene.impl_->toolbarWidthValue.val*scene.impl_->toolbarFit/2,5.,1595.-scene.impl_->toolbarWidthValue.val*scene.impl_->toolbarFit);
					const double committedY = committed->canvasOriginY+committedAnchor.y+(scene.impl_->toolbarBelow ? 16 : -16-scene.impl_->toolbarHeightValue.val*scene.impl_->toolbarFit);
					report<<"COMMIT_TRACK expected="<<committedX<<","<<committedY<<" actual="<<scene.impl_->toolbarX.tar<<","<<scene.impl_->toolbarY.tar<<" below="<<scene.impl_->toolbarBelow<<"\n";
					expect(std::abs(scene.impl_->toolbarX.tar-committedX)<.001 && std::abs(scene.impl_->toolbarY.tar-committedY)<.001,"Up and authoritative commit preserve the animated target without restarting at the initial anchor");
					for (int f = 0; f<70; ++f) frame();
					expect(scene.impl_->presented.snapshot && scene.impl_->presented.snapshot->identity.generation == 7 && !scene.impl_->tracking,
						"authoritative post-commit snapshot replaces the local candidate");
					expect(!frame(), "after the gesture settles no further presentation is requested");
				}
			}
		}
		// 同一构造快照在真实层块的可见像素、已提交导航命中与编辑手柄命中上应一致。
		for (auto preset : {PresetKind::Polyline,PresetKind::Polygon}) for (float displayScale : {1.f,1.5f})
		{
			if (!Inkeys::Testing::TakeShard()) continue;
			++scenes; ObjectId id{}; id[0]=31;
			ConstructionSession construction;
			expect(construction.Begin({preset,CreationMode::Points},{},id),"coverage fixture begins real point construction");
			for (auto point : {Vec2{600,300},Vec2{1000,700},Vec2{1000,300}})
				expect(construction.ConfirmDrag(point,point),"coverage fixture confirms construction vertex");
			auto state=std::make_shared<ShapeUiSnapshot>(); state->object=construction.Candidate(); state->construction=construction.Status();
			state->identity.session=131; state->identity.objectId=id; state->displayScale=displayScale;
			state->canvasOriginX=-180; state->canvasOriginY=-80;
			for (size_t i=0;i<construction.Points().size();++i) state->handles.push_back({static_cast<uint32_t>(1000+i),EditHandleKind::Vertex,construction.Points()[i]});
			if (!state->object) { expect(false,"coverage fixture has live preview"); continue; }
			GeometryResult geometry; expect(BuildGeometry(*state->object,geometry,{displayScale}),"coverage preview builds"); state->bounds=geometry.bounds;
			LayerTestShapeEditor scene{graphics}; scene.Configure(state,{-200,-100,1400,1000},{});
			for (int i=0;i<40;++i) { now+=std::chrono::milliseconds(17); scene.Advance(now); }
			SIZE extent{};
			expect(SUCCEEDED(scene.EnsureDeviceResources()),"construction coverage target initializes");
			expect(SUCCEEDED(scene.Present([&](SIZE size)->BOOL { extent=size; return TRUE; })),"construction coverage uses real Present");
			scene.CommitPresented();
			const auto pixels=ReadEditorPixels(scene,extent); const auto bounds=scene.Bounds();
			const auto alpha=[&](POINT canvas)->int {
				const int x=canvas.x+state->canvasOriginX-bounds.left,y=canvas.y+state->canvasOriginY-bounds.top;
				if (x<0 || y<0 || x>=extent.cx || y>=extent.cy || pixels.size()!=static_cast<size_t>(extent.cx)*extent.cy*4) return -1;
				return pixels[(static_cast<size_t>(y)*extent.cx+x)*4+3];
			};
			const auto hit = scene.CommittedHitTest({state->canvasOriginX,state->canvasOriginY});
			expect(hit && !hit({800,450}) && alpha({800,450})==0,"blank canvas pixel is transparent and outside the committed layer hit");
			expect(hit && hit({600,300}) && alpha({600,300})>0,"visible construction vertex claims input in the committed layer");
			const POINT halo{600+static_cast<LONG>(16*displayScale),300};
			expect(hit && hit(halo) && alpha(halo)==0,"invisible handle margin claims the contact without painting an alpha floor");
			expect(!scene.Hit({800+state->canvasOriginX,450+state->canvasOriginY}).occupied && scene.Hit({600+state->canvasOriginX,300+state->canvasOriginY}).handle==1000,"real construction frame accepts vertices and leaves bounds blank unoccupied");
		}
		// 注入墙钟，确认三秒期限不会被帧dt或同一停靠分支的目标变化绕过。
		if (Inkeys::Testing::TakeShard())
		{
			++scenes; ObjectId id{}; id[0]=32;
			const auto object=MakePresetShape({PresetKind::Rectangle,CreationMode::Drag},{600,300},{1000,500},{},id);
			expect(object.has_value(),"toolbar hold fixture creates rectangle");
			if (object)
			{
				auto state=std::make_shared<ShapeUiSnapshot>(); state->object=*object; state->identity.session=132; state->identity.objectId=id;
				LayerTestShapeEditor scene{graphics}; scene.impl_->toolbarNow=[&] { return now; };
				scene.SetActionSink([](const ShapeUiAction&){});
				const auto geometry=[&] {
					state->handles=BuildEditHandles(*state->object,{1,.25f},&state->frameRect);
					GeometryResult g; expect(BuildGeometry(*state->object,g),"hold fixture geometry builds"); state->bounds=g.bounds;
				};
				geometry();
				const auto frame=[&] {
					scene.Configure(state,{0,0,1600,1000},{}); scene.Advance(now);
					expect(SUCCEEDED(scene.EnsureDeviceResources()),"hold frame target initializes");
					expect(SUCCEEDED(scene.Present([](SIZE)->BOOL { return TRUE; })),"hold frame presents"); scene.CommitPresented();
				};
				const auto settle=[&] { for(int i=0;i<40;++i) { now+=std::chrono::milliseconds(17); frame(); } };
				const auto anchor=[&] { const auto& f=scene.impl_->presented; return std::array<double,2>{f.bounds.left+f.toolbar.left*f.scale,f.bounds.top+f.toolbar.top*f.scale}; };
				const auto button=[&](unsigned id) { const auto& f=scene.impl_->presented; const auto r=f.buttons[id].boundsDip; return POINT{f.bounds.left+static_cast<LONG>((r.left+r.right)*f.scale/2),f.bounds.top+static_cast<LONG>((r.top+r.bottom)*f.scale/2)}; };
				const auto click=[&](unsigned id) { const auto p=button(id); expect(scene.Hit(p).button==id,"hold operation hits actual presented button"); scene.Pointer(WM_LBUTTONDOWN,p); scene.Pointer(WM_LBUTTONUP,p); };
				const auto moveTarget=[&](float y) { state=std::make_shared<ShapeUiSnapshot>(*state); state->object->transform.dy=y; geometry(); };
				const auto same=[&](const auto& a,const auto& b) { return std::hypot(a[0]-b[0],a[1]-b[1])<.001; };
				settle(); const auto frozen=anchor(); click(Pattern+1); const auto deadline=scene.TickToolbarIdle(now);
				expect(deadline==now+std::chrono::seconds(3),"toolbar operation exposes one finite three-second deadline");
				moveTarget(120); now+=std::chrono::milliseconds(2999); frame();
				expect(same(anchor(),frozen) && scene.impl_->toolbarHoldFrozen,"2999ms keeps last presented anchor despite changed target");
				now+=std::chrono::milliseconds(1);
				expect(scene.TickToolbarIdle(now)==now && scene.TickToolbarIdle(now)==std::chrono::steady_clock::time_point::max(),"3000ms wake is emitted exactly once"); frame();
				expect(!scene.impl_->toolbarHoldFrozen && !scene.impl_->dockResidualY.IsSame() && scene.AnimationActive(),"expiry starts existing residual animation even on same placement branch");
				settle(); expect(!same(anchor(),frozen),"expired hold reaches latest target");
				const auto renewed=anchor(); click(Pattern+2); moveTarget(180); now+=std::chrono::seconds(2); frame(); click(Pattern+3);
				now+=std::chrono::milliseconds(2999); frame(); expect(same(anchor(),renewed),"second operation renews deadline without recapturing target");
				now+=std::chrono::milliseconds(1); frame(); expect(!scene.impl_->toolbarHoldFrozen,"renewed hold expires at its own 3000ms"); settle();
				const auto longPress=anchor(); const auto p=button(Pattern); scene.Pointer(WM_LBUTTONDOWN,p); moveTarget(220);
				now+=std::chrono::milliseconds(3500); frame(); expect(same(anchor(),longPress) && scene.TickToolbarIdle(now)==std::chrono::steady_clock::time_point::max(),"active button gesture stays frozen beyond three seconds without idle wake");
				scene.Pointer(WM_LBUTTONUP,p); expect(scene.TickToolbarIdle(now)==now+std::chrono::seconds(3),"button release starts full three-second idle deadline");
				const POINT body{800,620}; expect(scene.Hit(body).body,"hold fixture shape body remains directly draggable"); scene.Pointer(WM_LBUTTONDOWN,body);
				expect(!scene.impl_->toolbarHoldFrozen && scene.impl_->toolbarHoldResume,"shape manipulation immediately clears hold with animated resume");
				now+=std::chrono::milliseconds(17); frame(); expect(!scene.impl_->dockResidualY.IsSame(),"shape drag resumes residual motion from frozen position"); scene.CancelPointer(); settle();
				click(Pattern+1); click(Finish); expect(!scene.impl_->toolbarHoldFrozen && !scene.impl_->toolbarHoldResume,"Finish clears the hold immediately");
				click(Pattern+1); state=std::make_shared<ShapeUiSnapshot>(*state); ++state->identity.session; frame(); expect(!scene.impl_->toolbarHoldFrozen,"new editor session clears old hold");
				// 新场景已配置但尚未呈现时，旧帧上的迟到点击不能重新冻结。
				settle(); state=std::make_shared<ShapeUiSnapshot>(*state); ++state->identity.session; scene.Configure(state,{0,0,1600,1000},{});
				click(Pattern+1); expect(!scene.impl_->toolbarHoldFrozen && !scene.impl_->toolbarOperationActive,"stale presented frame cannot re-arm hold for the new scene"); frame();
				settle(); click(Color); settle(); click(Custom); settle();
				const auto& picker=scene.impl_->presented; const auto palette=picker.palette;
				const POINT pick{picker.bounds.left+static_cast<LONG>((palette.left+palette.right)*picker.scale/2),picker.bounds.top+static_cast<LONG>((palette.top+palette.bottom)*picker.scale/2)};
				expect(scene.Hit(pick).button==PaletteHit,"hold fixture reaches actual picker palette");
				scene.Pointer(WM_LBUTTONDOWN,pick); now+=std::chrono::milliseconds(3500); frame();
				expect(scene.impl_->toolbarHoldFrozen && scene.TickToolbarIdle(now)==std::chrono::steady_clock::time_point::max(),"active picker gesture suppresses idle expiry");
				scene.Pointer(WM_MOUSEMOVE,{pick.x+3,pick.y+3}); scene.Pointer(WM_LBUTTONUP,{pick.x+3,pick.y+3});
				expect(scene.TickToolbarIdle(now)==now+std::chrono::seconds(3),"picker Move and Up renew the full hold deadline");
				scene.Pointer(WM_LBUTTONDOWN,pick); scene.CancelPointer();
				expect(scene.TickToolbarIdle(now)==now+std::chrono::seconds(3),"cancelled picker gesture releases the hold into idle countdown");
			}
		}
		// 换边粘性与主栏遮挡用真实Advance放置，双侧不足时重复帧必须保持稳定。
		if (Inkeys::Testing::TakeShard())
		{
			++scenes; ObjectId id{}; id[0]=11;
			const auto object=MakePresetShape({PresetKind::Rectangle,CreationMode::Drag},{300,200},{520,330},{},id);
			expect(object.has_value(),"placement fixture creates rectangle");
			if(object)
			{
				auto snapshot=std::make_shared<ShapeUiSnapshot>(); snapshot->object=*object;
				snapshot->identity.session=45; snapshot->identity.objectId=id; snapshot->displayScale=1;
				LayerTestShapeEditor scene{graphics}; RECT work{0,0,1600,1000},bar{};
				const auto place=[&](float dy)
				{
					snapshot=std::make_shared<ShapeUiSnapshot>(*snapshot); snapshot->object->transform.dy=dy;
					snapshot->handles=BuildEditHandles(*snapshot->object,{1,.25f},&snapshot->frameRect);
					GeometryResult geometry; BuildGeometry(*snapshot->object,geometry); snapshot->bounds=geometry.bounds;
					scene.Configure(snapshot,work,bar);
					for(int f=0;f<40;++f){now+=std::chrono::milliseconds(17);scene.Advance(now);scene.CommitPresented();}
				};
				place(0); expect(scene.impl_->toolbarBelow,"new editor defaults below when both sides fit");
				place(600); expect(!scene.impl_->toolbarBelow,"bottom overflow selects the usable top side");
				place(0); expect(!scene.impl_->toolbarBelow,"restored bottom space does not undo the top-side choice");
				place(-160); expect(scene.impl_->toolbarBelow,"top overflow can select the bottom side again");
				place(0); const auto r=scene.impl_->candidate.toolbar; const auto b=scene.Bounds();
				bar={b.left+static_cast<LONG>(std::floor(r.left)),b.top+static_cast<LONG>(std::floor(r.top)),
					b.left+static_cast<LONG>(std::ceil(r.right)),b.top+static_cast<LONG>(std::ceil(r.bottom))};
				place(0); expect(!scene.impl_->toolbarBelow,"main bar obstruction also makes the current side unavailable");
				bar={}; work={0,0,1600,40}; place(0);
				const double x=scene.impl_->toolbarX.val,y=scene.impl_->toolbarY.val; const bool below=scene.impl_->toolbarBelow;
				place(0); expect(scene.impl_->toolbarBelow==below&&scene.impl_->toolbarX.val==x&&scene.impl_->toolbarY.val==y,
					"both unavailable sides keep the current choice and stable fitted position");
			}
		}
		// UI先累计完整轨迹，再发送latest-wins意图；绘制线程只收到终点也不能丢圈数。
		{
			++scenes;
			constexpr float pi = 3.14159265358979323846f;
			Construction c;
			c.tool = {PresetKind::Arc, CreationMode::MultiStage};
			c.start = {400, 300};
			c.end = {400, 420};
			c.parameters = ArcConstruction{pi/36}; // 起角90°、终角95°；到300°的积压批次跨过180°，缺陷版本必然丢方向。
			ObjectId id{};
			id[0] = 10;
			const auto shape = MakeConstructedShape(c, {}, id);
			expect(shape.has_value(), "angle tracking fixture creates an arc");
			if (shape)
			{
				auto state = std::make_shared<ShapeUiSnapshot>();
				state->object = *shape;
				state->identity.session = 6;
				state->identity.objectId = id;
				state->identity.documentGeneration = 1;
				state->identity.displayGeneration = 1;
				state->displayScale = 1;
				state->handles = BuildEditHandles(*shape, {}, &state->frameRect);
				GeometryResult geometry;
				BuildGeometry(*shape, geometry);
				state->bounds = geometry.bounds;
				LayerTestShapeEditor scene{graphics};
				std::vector<ShapeUiAction> actions;
				scene.SetActionSink([&](const auto& a)
				{
					actions.push_back(a);
				});
				const RECT work{0, 0, 1600, 1000};
				auto frame = [&]
				{
					scene.Configure(state, work, {});
					now += std::chrono::milliseconds(17);
					scene.Advance(now);
					if (scene.NeedsPresent() && SUCCEEDED(scene.EnsureDeviceResources()) && SUCCEEDED(scene.Present([](const auto&)->BOOL
					{
						return TRUE;
					}))) scene.CommitPresented();
				};
				for (int i = 0; i<70; ++i) frame();
				const auto end = std::find_if(state->handles.begin(), state->handles.end(), [](const EditHandle& h)
				{
					return h.id == 103;
				});
				expect(end != state->handles.end(), "angle tracking finds the typed end-angle handle");
				if (end != state->handles.end())
				{
					const POINT down{static_cast<LONG>(std::lround(end->position.x)), static_cast<LONG>(std::lround(end->position.y))};
					const auto hit = scene.Hit(down);
					expect(hit.occupied && hit.handle == 103, "arc endpoint remains reachable with dedicated handle priority");
					// 暂停真实worker，整批原始Move入生产邮箱后再一次性消费，禁止用Pointer直调用掩盖合并丢轨迹。
					struct Batch
					{
						std::vector<SurfaceInputEvent> delivered;
						std::mutex mutex;
						std::condition_variable changed;
						bool waiting = false, released = false, done = false;
						unsigned moves = 0, hoverMoves = 0;
						POINT hoverPoint{};
						static void Input(const SurfaceInputEvent& e, void* context)
						{
							auto& self = *static_cast<Batch*>(context);
							if (e.message == WM_NULL)
							{
								std::unique_lock lock(self.mutex);
								self.waiting = true; self.changed.notify_all();
								(void)self.changed.wait_for(lock, std::chrono::seconds(5), [&] { return self.released; });
								return;
							}
							self.delivered.push_back(e);
							if (e.message == WM_MOUSEMOVE)
							{
								if (e.preserveMoveSamples) ++self.moves;
								else { ++self.hoverMoves; self.hoverPoint = e.screenPoint; }
							}
							if (e.message == WM_LBUTTONUP)
							{
								std::scoped_lock lock(self.mutex); self.done = true; self.changed.notify_all();
							}
						}
						static void Cancel(const SurfaceInputEvent& event, void* context)
						{
							auto cancel = event; cancel.message = WM_CANCELMODE;
							static_cast<Batch*>(context)->delivered.push_back(cancel);
						}
					} batch;
					// 离屏 worker 的主栏部分（时间事件、暂存输入）经主内容处理器执行；登记须早于 worker、晚于它结束。
					MainInteractionHandlerScope mainInput(DesktopBarInstance());
					auto worker = CreateOffscreenInteractionWorker();
					expect(static_cast<bool>(worker), "arc mailbox fixture acquires the real offscreen worker");
					const HWND identity = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(0x5348));
					const bool registered = worker && RegisterInteractionSurface(identity, 1, Batch::Input, nullptr, Batch::Cancel, &batch, false);
					expect(registered, "arc mailbox fixture registers a non-native surface");
					if (registered)
					{
						SurfaceInputEvent event; event.window = identity; event.generation = 1;
						event.message = WM_NULL;
						expect(SubmitSurfaceInput(event), "mailbox barrier is admitted");
						{
							std::unique_lock lock(batch.mutex);
							expect(batch.changed.wait_for(lock, std::chrono::seconds(5), [&] { return batch.waiting; }), "worker waits before the complete input burst");
						}
						for (LONG x = 10; x<20; ++x)
						{
							event.message = WM_MOUSEMOVE; event.screenPoint = {x, 10};
							expect(SubmitSurfaceInput(event), "ordinary hover burst enters the same mailbox");
						}
						event.captureOwned = true; event.captureTicket = 1; event.presentedRevision = scene.PresentedGeneration();
						event.preserveMoveSamples = scene.PreservePointerTrajectory(down);
						expect(event.preserveMoveSamples, "native Down classification preserves angle-handle samples before worker dispatch");
						event.message = WM_LBUTTONDOWN; event.screenPoint = down; event.wParam = MK_LBUTTON;
						expect(SubmitSurfaceInput(event), "arc Down enters the real mailbox");
						for (int angle = 90; angle <= 300; angle += 5)
						{
							const float radians = angle*pi/180;
							event.screenPoint = {static_cast<LONG>(std::lround(400+120*std::cos(radians))), static_cast<LONG>(std::lround(300+120*std::sin(radians)))};
							event.message = WM_MOUSEMOVE;
							expect(SubmitSurfaceInput(event), "arc raw sample enters the coalescing path");
						}
						event.message = WM_LBUTTONUP; event.wParam = 0;
						expect(SubmitSurfaceInput(event), "arc Up follows the whole raw burst");
						{
							std::unique_lock lock(batch.mutex); batch.released = true; batch.changed.notify_all();
							expect(batch.changed.wait_for(lock, std::chrono::seconds(5), [&] { return batch.done; }), "worker completes the batched trajectory");
						}
						UnregisterInteractionSurface(identity); expect(DrainInteractionSurfaceCallbacks(), "arc mailbox callbacks drain before fixture destruction");
						expect(batch.moves == 43, "all raw samples from90 to300 survive adjacent-Move coalescing under worker backlog");
						expect(batch.hoverMoves == 1 && batch.hoverPoint.x == 19, "ordinary hover still coalesces to the latest sample in the real mailbox");
					}
					worker.reset();
					// worker 仍实际执行原始邮箱的合并合同；确认排空后，由绘制 owner 消费它交付的有序事件。
					for (const auto& event : batch.delivered)
					{
						if (event.message == WM_CANCELMODE) scene.CancelPointer();
						else scene.Pointer(event.message, event.screenPoint, event.captureOwned, event.presentedRevision);
					}
					expect(!actions.empty() && actions.back().kind == ShapeUiActionKind::CommitEdit && actions.back().angleDelta.has_value(),
						"final UI intent carries the cumulative angle");
					Bridge::StateBridge bridge(6);
					bool published = true;
					for (const auto& action : actions) published &= bridge.PublishShapeAction(action) == Bridge::CommandResult::Accepted;
					Bridge::Command command;
					std::vector<ShapeUiAction> drained;
					while (bridge.TryConsume(command)) if (command.shapeAction) drained.push_back(*command.shapeAction);
					expect(published && drained.size() == 3 && drained[0].kind == ShapeUiActionKind::BeginEdit
						&& drained[1].kind == ShapeUiActionKind::PreviewEdit && drained[2].kind == ShapeUiActionKind::CommitEdit
						&& drained[1].angleDelta == drained[2].angleDelta, "raw mailbox samples still produce one latest-wins Bridge preview before Commit");
					if (!actions.empty() && actions.back().angleDelta)
					{
						EditSession drawing;
						expect(drawing.Begin(*shape, 103, actions.front().down), "drawing-side session starts from the same Down");
						expect(drawing.Preview(actions.back().point, 2, nullptr, actions.back().angleDelta), "one surviving terminal reconstructs the full arc trajectory");
						const auto result = drawing.Commit();
						expect(result && std::abs(std::get<ArcConstruction>(result->construction->parameters).sweepRadians-210*pi/180)<.02f,
							"UI trajectory from90 to300 keeps a210-degree sweep after coalescing");
					}
				}
			}
		}

		if (Inkeys::Testing::TakeShard())
		{
			ObjectId id{}; id[0]=234;
			auto object=MakePresetShape({PresetKind::Rectangle,CreationMode::Drag},{200,200},{600,500},{},id);
			expect(object.has_value(),"round6 native contact fixture creates rectangle");
			if(object)
			{
				auto state=std::make_shared<ShapeUiSnapshot>(); state->object=*object; state->identity.session=991;
				state->identity.objectId=id; state->identity.objectRevision=1; state->predictionMode=0;
				GeometryResult geometry; BuildGeometry(*object,geometry); state->bounds=geometry.bounds;
				state->handles=BuildEditHandles(*object,{},&state->frameRect);
				LayerTestShapeEditor scene{graphics}; std::vector<ShapeUiAction> actions;
				scene.SetActionSink([&](const ShapeUiAction& action){actions.push_back(action);});
				auto now=std::chrono::steady_clock::now();
				for(int i=0;i<75;++i)
				{
					scene.Configure(state,{0,0,1400,1000},{}); now+=std::chrono::milliseconds(17); scene.Advance(now);
					if(SUCCEEDED(scene.EnsureDeviceResources()) && SUCCEEDED(scene.Present([](const auto&)->BOOL{return TRUE;}))) scene.CommitPresented();
					if(i==3) {
						// 首帧入场尚未结束时走真实 Contact，而非只验证稳定后的 Pointer。
						expect(scene.impl_->toolbarMotion.Active(),"first corner regression runs while toolbar is entering");
						const POINT start{200,200},end{180,175}; actions.clear();
						expect(scene.Hit(start).handle==1000&&!scene.Hit(start).body,"visible first corner takes priority over interior during entry");
						scene.Contact(WM_LBUTTONDOWN,start,51,1,true,false,.1,true,scene.PresentedGeneration());
						scene.Contact(WM_MOUSEMOVE,end,51,1,true,false,.12,true,scene.PresentedGeneration());
						scene.Contact(WM_LBUTTONUP,end,51,1,true,false,.14,true,scene.PresentedGeneration());
						expect(actions.size()==3&&actions.front().handleId==1000&&actions.back().kind==ShapeUiActionKind::CommitEdit
							&&!actions.back().gestureTransform,"first contact resizes the corner instead of starting body translation");
						expect(scene.impl_->localSnapshot&&scene.impl_->localSnapshot->object!=state->object,"first visible corner drag changes the local shape");
						scene.CancelPointer(); actions.clear();
					}
				}
				expect(scene.Hit({340,350}).body && scene.Hit({480,350}).body,"unfilled rectangle interior is a movable editor region");
				const auto send=[&](UINT message,POINT point,unsigned finger,double time,bool touch=true,bool pen=false)
				{ return scene.Contact(message,point,42,finger,touch,pen,time,true,scene.PresentedGeneration()); };
				send(WM_LBUTTONDOWN,{340,350},1,1); send(WM_LBUTTONDOWN,{480,350},2,1.01);
				send(WM_MOUSEMOVE,{480,430},2,1.02); const auto transform=scene.impl_->contacts.Current();
				scene.Contact(WM_MOUSELEAVE,{1500,1100},0,0,false,false,1.025,false,scene.PresentedGeneration());
				expect(scene.impl_->gesture && scene.impl_->contacts.Count()==2,"mouse leave during capture does not cancel a multi-contact drag");
				send(WM_LBUTTONUP,{340,350},1,1.03);
				expect(scene.impl_->gesture && scene.impl_->contacts.Count()==1 && actions.back().kind==ShapeUiActionKind::PreviewEdit,"first finger Up does not commit or end body gesture");
				expect(scene.impl_->contacts.Current().translation==transform.translation,"first finger Up preserves displayed transform");
				send(WM_MOUSEMOVE,{500,450},2,1.04); send(WM_LBUTTONUP,{500,450},2,1.05);
				expect(std::count_if(actions.begin(),actions.end(),[](const auto& a){return a.kind==ShapeUiActionKind::BeginEdit;})==1
					&& std::count_if(actions.begin(),actions.end(),[](const auto& a){return a.kind==ShapeUiActionKind::CommitEdit;})==1,"complete multi-finger gesture emits one Begin and one Commit");
				expect(actions.back().gestureTransform && !actions.back().predictedGestureTransform && !scene.impl_->contactOwner,"last Up commits real transform and retires contact owner");
				for(bool pen:{false,true})
				{
					scene.CancelPointer(); actions.clear(); send(WM_LBUTTONDOWN,{340,350},1,2,false,pen);
					send(WM_MOUSEMOVE,{360,370},1,2.02,false,pen); send(WM_LBUTTONUP,{360,370},1,2.03,false,pen);
					expect(!actions.empty() && actions.back().kind==ShapeUiActionKind::CommitEdit && actions.back().gestureTransform
						&& actions.back().gestureTransform->translation==Vec2{20,20},"mouse and screen pen body gestures translate without pressure");
				}
				scene.CancelPointer(); actions.clear(); send(WM_LBUTTONDOWN,{340,350},1,3); send(WM_MOUSEMOVE,{380,390},1,3.02);
				scene.CancelPointer(); expect(!scene.impl_->contactOwner && scene.impl_->contacts.Count()==0 && actions.back().kind==ShapeUiActionKind::CancelEdit,"cancellation retires every contact and rolls back the transaction");
			}
		}
		// 编辑器走生产计划接口（PlanFrame → 按计划区光栅 → NotifyLayerDrawEnded）与图层绘制：局部累积位图与同帧整块重画逐像素一致
		// （手柄悬停/按下/拖动、样式栏按钮悬停与按压、点光扫过工具栏）；点光不经过编辑器时 0 光栅，经过时损伤只在“面板 ∩ 光照影响圆”内。
		if (Inkeys::Testing::TakeShard())
		{
			++scenes;
			ToolSpec tool;
			tool.preset = PresetKind::Rectangle;
			tool.creationMode = DefaultCreationMode(PresetKind::Rectangle);
			ShapeStyle shapeStyle;
			shapeStyle.width = 4;
			ObjectId id{};
			id[0] = 31;
			auto shape = MakePresetShape(tool, {480, 260}, {700, 390}, shapeStyle, id);
			expect(shape.has_value(), "partial accumulation fixture creates a rectangle");
			if (shape)
			{
				auto snapshot = std::make_shared<ShapeUiSnapshot>();
				snapshot->object = *shape;
				snapshot->identity.session = 31;
				snapshot->identity.generation = 1;
				snapshot->identity.objectId = id;
				snapshot->identity.documentGeneration = 1;
				snapshot->identity.displayGeneration = 1;
				snapshot->displayScale = 1;
				snapshot->handles = BuildEditHandles(*shape, {1}, &snapshot->frameRect);
				GeometryResult geometry;
				BuildGeometry(*shape, geometry, {1});
				snapshot->bounds = geometry.bounds;
				LayerTestShapeEditor scene{graphics};
				scene.SetActionSink([](const ShapeUiAction&) {});
				// 块固定为工作区：两张位图都是屏幕像素，包络移动时也能逐像素比较。
				const RECT work{0, 0, 1200, 800};
				const SIZE extent{work.right, work.bottom};
				const auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
					D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
				Microsoft::WRL::ComPtr<ID2D1Bitmap1> accumulated, reference;
				expect(SUCCEEDED(scene.DeviceContext()->CreateBitmap({1200, 800}, nullptr, 0, &properties, &accumulated))
					&& SUCCEEDED(scene.DeviceContext()->CreateBitmap({1200, 800}, nullptr, 0, &properties, &reference)),
					"partial accumulation allocates accumulated and reference bitmaps");
				struct BitmapView
				{
					ID2D1DeviceContext* dc;
					ID2D1Bitmap1* bitmap;
					ID2D1DeviceContext* DeviceContext() const noexcept { return dc; }
					ID2D1Bitmap1* TargetBitmap() const noexcept { return bitmap; }
				} accumulatedView{scene.DeviceContext(), accumulated.Get()}, referenceView{scene.DeviceContext(), reference.Get()};
				// 与 Draw3 PaintLayerTile 同序：只清并重画请求区，请求区外保留旧内容。
				const auto paint = [&](ID2D1Bitmap1* bitmap, RECT request)
				{
					auto* dc = scene.DeviceContext();
					dc->SetTarget(bitmap);
					dc->SetDpi(96, 96);
					dc->SetTransform(D2D1::Matrix3x2F::Identity());
					dc->BeginDraw();
					dc->PushAxisAlignedClip(D2D1::RectF(static_cast<float>(request.left), static_cast<float>(request.top),
						static_cast<float>(request.right), static_cast<float>(request.bottom)), D2D1_ANTIALIAS_MODE_ALIASED);
					dc->Clear(D2D1::ColorF(0, 0.f));
					const HRESULT draw = scene.DrawLayerTile(dc, graphics.d2dGeneration, work);
					dc->PopAxisAlignedClip();
					const HRESULT end = dc->EndDraw();
					dc->SetTarget(nullptr);
					const HRESULT result = FAILED(draw) ? draw : end;
					scene.NotifyLayerDrawEnded(result);
					return result;
				};
				unsigned rasters = 0, partialFrames = 0, mismatches = 0;
				ShapeEditorFramePlan last;
				const auto frame = [&](const char* label)
				{
					now += std::chrono::milliseconds(17);
					scene.Configure(snapshot, work, {});
					scene.Advance(now);
					last = scene.PlanFrame(work, false);
					if (last.pixels)
					{
						++rasters;
						if (!last.full) ++partialFrames;
						expect(SUCCEEDED(paint(accumulated.Get(), last.present)), "planned partial raster succeeds");
					}
					// 与生产同步点一致：块提交（有像素或命中变化）后层表受理，提交命中几何。
					if (last.pixels || last.hitChanged) scene.CommitPresented();
					// 参考帧：同一状态整块重画（此时没有打开的计划，回调无副作用）。
					expect(SUCCEEDED(paint(reference.Get(), work)), "reference whole raster succeeds");
					const auto a = ReadEditorPixels(accumulatedView, extent);
					const auto b = ReadEditorPixels(referenceView, extent);
					if (a.empty() || a != b)
					{
						++mismatches;
						size_t first = 0;
						while (first < a.size() && first < b.size() && a[first] == b[first]) ++first;
						report<<"PARTIAL "<<label<<" x="<<(first/4)%extent.cx<<" y="<<(first/4)/extent.cx<<'\n';
					}
				};
				for (int f = 0; f < 45; ++f) frame("enter");
				expect(scene.Visible() && !scene.AnimationActive(), "partial accumulation editor settles");
				// 手柄：悬停 → 按下 → 拖动 → 抬起，随后发布手势后的权威快照交还本地候选。
				const EditHandle* vertex = nullptr;
				for (const auto& h : snapshot->handles) if (h.kind == EditHandleKind::Vertex) { vertex = &h; break; }
				expect(vertex != nullptr, "partial accumulation rectangle exposes a vertex handle");
				if (vertex)
				{
					const POINT at{static_cast<LONG>(vertex->position.x), static_cast<LONG>(vertex->position.y)};
					const unsigned hoverStart = partialFrames;
					scene.Pointer(WM_MOUSEMOVE, at, false, scene.PresentedGeneration());
					for (int f = 0; f < 15; ++f) frame("handle-hover");
					expect(partialFrames > hoverStart, "handle hover rasters partially");
					scene.Pointer(WM_LBUTTONDOWN, at, true, scene.PresentedGeneration());
					for (int f = 0; f < 10; ++f) frame("handle-press");
					for (int f = 1; f <= 6; ++f)
					{
						scene.Pointer(WM_MOUSEMOVE, {at.x+4*f, at.y+3*f}, true, scene.PresentedGeneration());
						frame("handle-drag");
					}
					scene.Pointer(WM_LBUTTONUP, {at.x+24, at.y+18}, true, scene.PresentedGeneration());
					scene.Pointer(WM_MOUSELEAVE, {}, false, scene.PresentedGeneration());
					auto settled = std::make_shared<ShapeUiSnapshot>(*snapshot);
					settled->identity.generation = 2;
					snapshot = settled;
					for (int f = 0; f < 40; ++f) frame("handle-release");
				}
				// 样式栏按钮：悬停 → 按下 → 移出后抬起（不触发点击）→ 离开。
				unsigned button = 0;
				for (unsigned item : ToolbarItems)
					if (item && item != Color && scene.impl_->presented.buttons[item].visible && scene.impl_->presented.buttons[item].enabled)
					{
						button = item;
						break;
					}
				expect(button != 0, "partial accumulation toolbar exposes an enabled style button");
				if (button)
				{
					const auto& presented = scene.impl_->presented;
					const auto& b = presented.buttons[button].boundsDip;
					const POINT at{presented.bounds.left+static_cast<LONG>((b.left+b.right)/2*presented.scale),
						presented.bounds.top+static_cast<LONG>((b.top+b.bottom)/2*presented.scale)};
					const POINT away{work.right-8, work.bottom-8};
					const unsigned hoverStart = partialFrames;
					scene.Pointer(WM_MOUSEMOVE, at, false, scene.PresentedGeneration());
					for (int f = 0; f < 15; ++f) frame("button-hover");
					expect(partialFrames > hoverStart, "toolbar button hover rasters partially");
					scene.Pointer(WM_LBUTTONDOWN, at, true, scene.PresentedGeneration());
					for (int f = 0; f < 10; ++f) frame("button-press");
					scene.Pointer(WM_MOUSEMOVE, away, true, scene.PresentedGeneration());
					scene.Pointer(WM_LBUTTONUP, away, true, scene.PresentedGeneration());
					scene.Pointer(WM_MOUSELEAVE, {}, false, scene.PresentedGeneration());
					for (int f = 0; f < 25; ++f) frame("button-leave");
				}
				const auto position = [&](unsigned id)
				{
					const auto& shown = scene.impl_->presented;
					const auto& r = shown.buttons[id].boundsDip;
					return POINT{shown.bounds.left + static_cast<LONG>((r.left + r.right) / 2 * shown.scale),
						shown.bounds.top + static_cast<LONG>((r.top + r.bottom) / 2 * shown.scale)};
				};
				const auto entry = position(Color);
				scene.Pointer(WM_LBUTTONDOWN, entry, true, scene.PresentedGeneration());
				scene.Pointer(WM_LBUTTONUP, entry, true, scene.PresentedGeneration());
				for (int f = 0; f < 36; ++f) frame("palette-enter");
				for (unsigned id : {unsigned(Swatch), unsigned(Custom)})
				{
					expect(scene.impl_->presented.buttons[id].enabled, "editor palette exposes a swatch");
					const auto idle = ReadEditorPixels(accumulatedView, extent);
					const unsigned beforeHover = partialFrames;
					scene.Pointer(WM_MOUSEMOVE, position(id), false, scene.PresentedGeneration());
					for (int f = 0; f < 5; ++f) frame("swatch-hover");
					expect(!idle.empty() && ReadEditorPixels(accumulatedView, extent) != idle && partialFrames > beforeHover,
						"editor swatch hover changes pixels through the local damage plan");
					scene.Pointer(WM_MOUSELEAVE, {}, false, scene.PresentedGeneration());
					for (int f = 0; f < 24; ++f) frame("swatch-leave");
					expect(ReadEditorPixels(accumulatedView, extent) == idle, "editor swatch restores idle pixels");
				}
				scene.Pointer(WM_LBUTTONDOWN, {work.right-8, work.bottom-8}, true, scene.PresentedGeneration());
				for (int f = 0; f < 36; ++f) frame("palette-exit");
				// 点光：先在编辑器之外开启边缘光（总开关变化整块一次），再在外面移动（应 0 光栅），最后扫过工具栏。
				SurfaceSharedLighting light;
				light.edgeLightingEnabled = true;
				light.cursorVisible = true;
				light.cursorIntensity = 1;
				light.cursorRadiusPixels = 48;
				light.cursorScreenX = 1150;
				light.cursorScreenY = 40;
				PublishSharedLighting(light);
				for (int f = 0; f < 3; ++f) frame("light-enable");
				const RECT editorBounds = scene.Bounds();
				const double padding = RenderingAttribute::pointLightDiffuseExtraWidth*scene.impl_->scale+RenderingAttribute::dirtyAntialiasPadding;
				const unsigned outsideStart = rasters;
				for (int f = 1; f <= 30; ++f)
				{
					light.cursorScreenY = 40+f*4.;
					RECT influence = ResolveSharedLightInfluence(light, true, padding), overlap{};
					expect(!IntersectRect(&overlap, &influence, &editorBounds), "fixture point light stays outside the editor");
					PublishSharedLighting(light);
					frame("light-outside");
				}
				expect(rasters == outsideStart, "point light outside the editor rasterizes nothing");
				const auto& candidate = scene.impl_->candidate;
				const auto& tv = candidate.panelFrames[0].visualBounds;
				const RECT toolbar{editorBounds.left+static_cast<LONG>(tv.left), editorBounds.top+static_cast<LONG>(tv.top),
					editorBounds.left+static_cast<LONG>(tv.right), editorBounds.top+static_cast<LONG>(tv.bottom)};
				const long long editorArea = static_cast<long long>(editorBounds.right-editorBounds.left)*(editorBounds.bottom-editorBounds.top);
				unsigned swept = 0;
				for (int f = 0; f <= 24; ++f)
				{
					const auto previous = light;
					light.cursorScreenX = toolbar.left-40+(toolbar.right-toolbar.left+80)*f/24.;
					light.cursorScreenY = (toolbar.top+toolbar.bottom)/2.;
					PublishSharedLighting(light);
					frame("light-sweep");
					if (!last.pixels) continue;
					++swept;
					// 允许范围：可见面板 ∩ 旧/新影响圆（外扩 1 像素吸收绘制器局部坐标的取整）。
					RECT allowed{};
					for (const auto& panel : candidate.panelFrames)
					{
						const auto& v = panel.visualBounds;
						const RECT screen{editorBounds.left+static_cast<LONG>(v.left), editorBounds.top+static_cast<LONG>(v.top),
							editorBounds.left+static_cast<LONG>(v.right), editorBounds.top+static_cast<LONG>(v.bottom)};
						for (const SurfaceSharedLighting* source : std::array<const SurfaceSharedLighting*, 2>{&previous, &light})
						{
							RECT circle = ResolveSharedLightInfluence(*source, true, padding), part{};
							InflateRect(&circle, 1, 1);
							if (IntersectRect(&part, &screen, &circle)) UnionRect(&allowed, &allowed, &part);
						}
					}
					RECT inside{};
					expect(!last.full && IntersectRect(&inside, &last.present, &allowed) && EqualRect(&inside, &last.present),
						"point light damage stays within lit panels and the light circles");
					expect(static_cast<long long>(last.present.right-last.present.left)*(last.present.bottom-last.present.top) < editorArea,
						"point light damage is smaller than the editor envelope");
				}
				expect(swept > 0, "point light sweeping the toolbar rasterizes");
				PublishSharedLighting(SurfaceSharedLighting{});
				for (int f = 0; f < 3; ++f) frame("light-restore");
				expect(mismatches == 0, "partial raster accumulation equals whole raster on every frame");
			}
		}

		SetThemeStyleSource(nullptr);
		RenderPipeline::Shutdown();
		CoUninitialize();
		report<<"scenes="<<scenes<<" commits="<<commits<<" checks="<<checks<<" failures="<<failures<<'\n';
		std::fprintf(stderr, "Shape editor scenes=%d commits=%d checks=%d failures=%d\n", scenes, commits, checks, failures);
		return failures ? 1 : 0;
	}
}

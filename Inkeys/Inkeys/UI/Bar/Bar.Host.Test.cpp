module;
// 第二宿主验证（--ui3-host-offscreen-test）：证明主栏内容不依赖主栏自己的窗口与 GDI 兼容目标。
// 同一帧主栏内容经协调器的「内容重放」桥画进测试自建的帧目标（普通位图形态、外部上下文形态）
// 与测试新建的内容绘制器，再与现有 GDI 兼容路径（主栏帧目标 + 帧事务 + 测试提交端读回）逐字节比较。
// 场景搭建与确定性处理复用像素基线入口（Bar.Golden.Test.cpp）；全程不创建任何窗口。
#include "../../../IdtMain.h"
#include "../../../../Tests/support/Shard.h"
#include "../../../../Tests/support/Record.h"
#include "../../../IdtState.h"
#include "../../../IdtI18n.h"
#include "../../../IdtI18nKeys.g.h"
#include "../../../resource.h"
#include "../../Drawing/Draw3/Draw3.ShapeInteraction.h"
#include "../../Drawing/Draw3/Draw3.Product.h"
#include "../../Drawing/Draw3/Draw3.WhiteboardControlsHost.h"
#include "../../Log/Log.h"
#include "../../Window/Window.Legacy.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d2d1_1.h>
#include <d3d11.h>
#include <d2d1helper.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdint>
#include <crtdbg.h>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iterator>
#include <locale>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <future>
#include <variant>
#include <utility>
#include <vector>
#include "../Setting/Setting.Motion.h"
#include "imgui/imgui_impl_dx11.h"
#include "Bar.RoutedInput.h"
#include <tuple>

module Inkeys.UI.Bar;
import Inkeys.UI.Bar.SurfaceLayout;
import Inkeys.UI.UI3.SurfaceCapacity;
import Inkeys.Display;
import :Main;
import :Layout;
import Inkeys.Drawing.Draw3.graphics_initialization;
import Inkeys.Drawing.Draw3.contact_input;
import Inkeys.Drawing.Draw3.environments;
import Inkeys.UI.PageControl;
import :Scene;
import :ContentInstance;
import :MainContent;
import Inkeys.UI.Bar.A2;
import Inkeys.UI.Bar.LayoutModel;
import Inkeys.UI.Bar.EraserAttributeMotion;
import Inkeys.UI.Bar.PanelLayoutModel;
import Inkeys.Other.Config;
import :Theme;
import Inkeys.UI.RenderPipeline;
import Inkeys.UI.UI3.Material;
import Inkeys.Text.Font;
import Inkeys.Plugin.BarCatalog;
#include "../Setting/Setting.ComponentEditor.h"

using namespace Inkeys::UI::UI3;

struct BarSceneFactsTestAccess
{
	static void Bind(BarUISetClass& owner, const Inkeys::Drawing::Draw3::Bridge::EnvironmentSceneChannel& source)
	{
		owner.testSceneFactsSource = &source;
	}
};

namespace Inkeys::UI::Bar
{
	namespace
	{
		namespace Pipeline = Inkeys::UI::RenderPipeline;
		using Microsoft::WRL::ComPtr;

		struct HostScene
		{
			const char* name;
			bool drawAttribute;
			bool dark;
			double scale;
		};
		constexpr HostScene HostScenes[]{
			{"expanded-light-100", false, false, 1.0},
			{"draw-attr-dark-150", true, true, 1.5},
		};
		// 首帧之后再连续渲染的帧数：超过绘制器「连续 8 帧」的遮罩晋升窗口，覆盖缓存状态变化前后。
		constexpr unsigned StabilityFrames = 9;

		// 一幅读回结果：预乘 BGRA8、自上而下、无行间填充。
		struct Frame
		{
			UINT32 width = 0, height = 0;
			std::vector<BYTE> bytes;
			[[nodiscard]] bool Valid() const noexcept
			{ return width && height && bytes.size() == static_cast<size_t>(width) * height * 4; }
		};
		// 现有 GDI 兼容路径一次提交的读回：ULW 源裁剪的像素与几何。
		struct GdiCapture
		{
			Frame frame;
			POINT source{};       // 源裁剪在主栏帧目标位图中的左上角
			POINT destination{};  // 提交到屏幕的左上角
			unsigned serial = 0;  // 第几次读回，用于确认每帧都有新的真实提交
		};
		// 重放回调里只在回调期间有效的闭包不能留存，这里只留几何。
		struct ReplayGeometry
		{
			FrameCoordinateMapping mapping;
			RECT viewport{};
			RECT contentBounds{};
			D2D1_SIZE_U targetSize{};
		};

		struct Report
		{
			std::ostringstream text;
			unsigned checks = 0, failures = 0;
			void Check(bool ok, const std::string& name, const std::string& why = {}, std::source_location where = std::source_location::current())
			{
				(void)Inkeys::Testing::Record(ok, name, where);
				++checks;
				if (ok) { text << "OK " << name << '\n'; return; }
				++failures;
				text << "FAIL " << name << ' ' << (why.empty() ? "check failed" : why) << '\n';
				Inkeys::Log::TryFormat(Inkeys::Log::Level::Error, Inkeys::Log::Module::Bar,
					"Host offscreen check {}: {}", name, why.empty() ? "check failed" : why);
			}
		};

		void CheckFrozenPageHitLayout(Report& report)
		{
			BarPageSurface render, input;
			BarPageSurfaceContent content;
			content.whiteboard=true;
			render.ConfigurePagination(content);
			const auto layout=render.Layout();
			const auto previous=std::find_if(layout.buttons.begin(),layout.buttons.end(),
				[](const auto& button){return button.id==2 && button.enabled;});
			report.Check(previous!=layout.buttons.end(),"page.batch.previous-button");
			if(previous==layout.buttons.end())return;
			const RECT bounds=previous->localPixels;
			const POINT center{(bounds.left+bounds.right)/2,(bounds.top+bounds.bottom)/2};

			const auto first=render.FreezeHitLayout();
			content.interactive[0]=false;
			render.ConfigurePagination(content);
			const auto second=render.FreezeHitLayout();
			report.Check(input.HitTest(center)==0,"page.batch.prepare-keeps-presented");
			input.AcceptHitLayout(*first);
			report.Check(input.HitTest(center)==2,"page.batch.accept-captured-button");
			input.AcceptHitLayout(*second);
			const auto generation=input.PresentedGeneration();
			report.Check(generation==2 && input.HitTest(center)==0 && input.HitTestBackground(center),
				"page.batch.accept-newer");
			input.AcceptHitLayout(*first);
			report.Check(input.PresentedGeneration()==generation && input.HitTest(center)==0,
				"page.batch.ignore-late");
			content.interactive[0]=true;
			render.ConfigurePagination(content);
			render.FreezeHitLayout().reset();
			report.Check(input.PresentedGeneration()==generation && input.HitTest(center)==0,
				"page.batch.discard-keeps-presented");
			render.Reset();
			render.ConfigurePagination(content);
			const auto afterReset=render.FreezeHitLayout();
			input.AcceptHitLayout(*afterReset);
			report.Check(input.PresentedGeneration()==generation+2 && input.HitTest(center)==2,
				"page.batch.render-reset-keeps-version");
			input.Reset();
			input.AcceptHitLayout(*first);
			report.Check(input.HitTest(center)==0 && !input.HitTestBackground(center),
				"page.batch.input-reset-retires-old-hit");
		}

		// 当前线程名下的顶层窗口与 message-only 窗口数。测试的全部绘制都在本线程同步执行，
		// 被测代码若创建了窗口必然归属本线程；按线程统计可避开其他注入线程的无关窗口。
		[[nodiscard]] unsigned CountThreadWindows() noexcept
		{
			unsigned count = 0;
			const DWORD thread = GetCurrentThreadId();
			EnumThreadWindows(thread, [](HWND, LPARAM value) -> BOOL
			{ ++*reinterpret_cast<unsigned*>(value); return TRUE; }, reinterpret_cast<LPARAM>(&count));
			for (HWND window = nullptr; (window = FindWindowExW(HWND_MESSAGE, window, nullptr, nullptr)) != nullptr;)
				if (GetWindowThreadProcessId(window, nullptr) == thread) ++count;
			return count;
		}

		// 位图读回：CPU_READ | CANNOT_DRAW 副本 CopyFromBitmap 后 Map；必须在 EndDraw 之后调用。
		[[nodiscard]] bool ReadBitmap(ID2D1DeviceContext* context, ID2D1Bitmap1* bitmap, Frame& out)
		{
			out = {};
			if (!context || !bitmap) return false;
			const auto size = bitmap->GetPixelSize();
			const auto format = bitmap->GetPixelFormat();
			if (!size.width || !size.height || format.format != DXGI_FORMAT_B8G8R8A8_UNORM
				|| format.alphaMode != D2D1_ALPHA_MODE_PREMULTIPLIED) return false;
			ComPtr<ID2D1Bitmap1> readable;
			const auto properties = D2D1::BitmapProperties1(
				D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, format);
			if (FAILED(context->CreateBitmap(size, nullptr, 0, &properties, &readable))
				|| FAILED(readable->CopyFromBitmap(nullptr, bitmap, nullptr))) return false;
			D2D1_MAPPED_RECT mapped{};
			if (FAILED(readable->Map(D2D1_MAP_OPTIONS_READ, &mapped))) return false;
			const size_t stride = static_cast<size_t>(size.width) * 4;
			const bool valid = mapped.bits && mapped.pitch >= stride;
			if (valid)
			{
				out.bytes.resize(stride * size.height);
				for (UINT32 row = 0; row < size.height; ++row)
					std::memcpy(out.bytes.data() + stride * row,
						mapped.bits + static_cast<size_t>(mapped.pitch) * row, stride);
			}
			const HRESULT unmap = readable->Unmap();
			if (!valid || FAILED(unmap)) { out = {}; return false; }
			out.width = size.width; out.height = size.height;
			return true;
		}

		// 逐字节比较两幅像素；完全相同返回空串，否则给出尺寸差异或首个不同像素与不同像素总数。不设容差。
		[[nodiscard]] std::string Difference(const Frame& a, const Frame& b)
		{
			std::ostringstream text;
			text.imbue(std::locale::classic());
			if (!a.Valid() || !b.Valid() || a.width != b.width || a.height != b.height)
			{
				text << "size " << a.width << 'x' << a.height << '(' << a.bytes.size() << " bytes) vs "
					<< b.width << 'x' << b.height << '(' << b.bytes.size() << " bytes)";
				return text.str();
			}
			if (a.bytes == b.bytes) return {};
			size_t differing = 0, first = 0;
			const size_t total = a.bytes.size() / 4;
			for (size_t pixel = 0; pixel < total; ++pixel)
				if (std::memcmp(a.bytes.data() + pixel * 4, b.bytes.data() + pixel * 4, 4) != 0)
					if (differing++ == 0) first = pixel;
			const auto value = [&](const Frame& frame)
			{
				const BYTE* p = frame.bytes.data() + first * 4;
				text << '(' << int(p[0]) << ',' << int(p[1]) << ',' << int(p[2]) << ',' << int(p[3]) << ')';
			};
			text << "first=(" << first % a.width << ',' << first / a.width << ") bgra="; value(a);
			text << " vs "; value(b);
			text << " differing=" << differing << '/' << total;
			return text.str();
		}

		[[nodiscard]] bool Crop(const Frame& frame, POINT origin, SIZE size, Frame& out)
		{
			out = {};
			if (!frame.Valid() || origin.x < 0 || origin.y < 0 || size.cx <= 0 || size.cy <= 0
				|| static_cast<std::uint64_t>(origin.x) + size.cx > frame.width
				|| static_cast<std::uint64_t>(origin.y) + size.cy > frame.height) return false;
			out.width = static_cast<UINT32>(size.cx); out.height = static_cast<UINT32>(size.cy);
			out.bytes.resize(static_cast<size_t>(size.cx) * size.cy * 4);
			for (LONG row = 0; row < size.cy; ++row)
				std::memcpy(out.bytes.data() + static_cast<size_t>(row) * size.cx * 4,
					frame.bytes.data() + (static_cast<size_t>(origin.y + row) * frame.width + origin.x) * 4,
					static_cast<size_t>(size.cx) * 4);
			return true;
		}

		// 失败时把原始预乘 BGRA 留在输出目录，文件名带尺寸，便于离线对照。
		void Dump(const std::filesystem::path& directory, const std::string& name, const Frame& frame)
		{
			if (!frame.Valid()) return;
			std::ofstream raw(directory / (name + '.' + std::to_string(frame.width) + 'x'
				+ std::to_string(frame.height) + ".bgra"), std::ios::binary | std::ios::trunc);
			raw.write(reinterpret_cast<const char*>(frame.bytes.data()), static_cast<std::streamsize>(frame.bytes.size()));
		}

		// 测试自建的第二宿主：自己的内容绘制器 + 自己的帧目标，不借用主栏的任何目标资源。

		// 只统计原比较区域，失败图保留差异边界附近的像素以便定位控件。
		void CheckPanelPixels(Report& report, const std::string& name, const Frame& preview, const Frame& reference,
			const auto& includes, std::size_t minimumPainted = 0, std::optional<D2D1_RECT_F> panelRegion = {})
		{
			const auto check = name + ".pixels";
			if (!preview.Valid() || !reference.Valid() || preview.width != reference.width || preview.height != reference.height)
			{
				report.Check(false, check, Difference(reference, preview));
				return;
			}
			const LONG width = static_cast<LONG>(reference.width), height = static_cast<LONG>(reference.height);
			RECT bounds{width, height, 0, 0};
			POINT first{};
			std::size_t differing = 0, previewPainted = 0, referencePainted = 0;
			for (LONG y = 0; y < height; ++y)
				for (LONG x = 0; x < width; ++x)
				{
					if (!includes(x, y)) continue;
					const auto i = (static_cast<std::size_t>(y) * width + x) * 4;
					if (!panelRegion || (x >= panelRegion->left && x < panelRegion->right
						&& y >= panelRegion->top && y < panelRegion->bottom))
					{
						previewPainted += preview.bytes[i + 3] != 0;
						referencePainted += reference.bytes[i + 3] != 0;
					}
					if (std::memcmp(preview.bytes.data() + i, reference.bytes.data() + i, 4) == 0) continue;
					if (differing++ == 0) first = {x, y};
					bounds.left = (std::min)(bounds.left, x);
					bounds.top = (std::min)(bounds.top, y);
					bounds.right = (std::max)(bounds.right, x + 1);
					bounds.bottom = y + 1;
				}
			if (differing == 0)
			{
				report.Check(previewPainted >= minimumPainted && referencePainted >= minimumPainted, check,
					"differing=0, preview painted=" + std::to_string(previewPainted) + ", real painted=" + std::to_string(referencePainted));
				return;
			}

			std::ostringstream detail;
			detail << "first=(" << first.x << ',' << first.y << ") differing=" << differing
				<< " bounds=[" << bounds.left << ',' << bounds.top << ")-[" << bounds.right << ',' << bounds.bottom
				<< ") [left,top to right,bottom exclusive]";
			constexpr LONG context = 12;
			const POINT origin{(std::max)(0L, bounds.left - context), (std::max)(0L, bounds.top - context)};
			const SIZE size{(std::min)(width, bounds.right + context) - origin.x,
				(std::min)(height, bounds.bottom + context) - origin.y};
			const auto directory = std::filesystem::path(L"Build/ui3-host/match-fail") / name;
			Frame sample, real;
			std::error_code error;
			std::filesystem::create_directories(directory, error);
			if (!error && Crop(preview, origin, size, sample) && Crop(reference, origin, size, real))
			{
				Dump(directory, "preview", sample);
				Dump(directory, "reference", real);
				// 差值按 BGRA 四通道分别保存，原检查范围之外置零。
				for (LONG y = 0; y < size.cy; ++y)
					for (LONG x = 0; x < size.cx; ++x)
					{
						const auto i = (static_cast<std::size_t>(y) * size.cx + x) * 4;
						const bool compared = includes(x + origin.x, y + origin.y);
						for (std::size_t channel = i; channel < i + 4; ++channel)
							sample.bytes[channel] = compared ? static_cast<BYTE>(std::abs(
								static_cast<int>(sample.bytes[channel]) - real.bytes[channel])) : 0;
					}
				Dump(directory, "abs-diff", sample);
				detail << " crop-origin=(" << origin.x << ',' << origin.y << ") " << directory.generic_string();
			}
			else detail << " could not dump crops" << (error ? ": " + error.message() : "");
			report.Check(false, check, detail.str());
		}

		class SecondHost
		{
		public:
			SecondHost(BarUISetClass& owner, FrameTargetKind kind, bool externalClip)
				: renderer_(Services(owner, resets_)), target_(renderer_, kind), kind_(kind), externalClip_(externalClip)
			{
				// 与主栏对自己绘制器做的初始化相同（BarUISetClass::ConfigureLocalizedTypography）。
				renderer_.ConfigureLocalizedTypography();
				target_.SetExternalDirtyClipEnabled(externalClip);
			}
			SecondHost(const SecondHost&) = delete;
			SecondHost& operator=(const SecondHost&) = delete;
			~SecondHost() { target_.Discard(); }

			// 把重放桥交来的同一帧内容画进自己的目标并读回；宿主自己负责帧的开始、结束与提交。
			bool Render(const BarMainBarContentReplay& replay, const Pipeline::DeviceEpoch& epoch)
			{
				pixels_ = {}; failure_.clear(); result_ = {};
				const bool ok = kind_ == FrameTargetKind::ExternalContext
					? RenderExternal(replay, epoch) : RenderBitmap(replay, epoch);
				if (!ok && failure_.empty()) failure_ = "render failed";
				if (ok) ++frames_;
				return ok;
			}
			void DiscardTarget() { target_.Discard(); }

			[[nodiscard]] UIRendering& Renderer() noexcept { return renderer_; }
			[[nodiscard]] FrameTarget& Target() noexcept { return target_; }
			[[nodiscard]] const Frame& Pixels() const noexcept { return pixels_; }
			[[nodiscard]] const std::string& Failure() const noexcept { return failure_; }
			[[nodiscard]] const FrameTransactionResult& Result() const noexcept { return result_; }
			[[nodiscard]] unsigned Resets() const noexcept { return resets_; }
			[[nodiscard]] unsigned Frames() const noexcept { return frames_; }
			[[nodiscard]] unsigned Recreations() const noexcept { return recreations_; }
			[[nodiscard]] ID2D1Bitmap1* ExternalBitmap() const noexcept { return externalBitmap_.Get(); }

		private:
			// 与主栏绘制器相同的服务（排版缓存、本地化排版、设备缓存清理），只在清理回调上加计数。
			static UIRenderingServices Services(BarUISetClass& owner, unsigned& resets)
			{
				auto services = MakeMainBarRenderingServices(&owner);
				auto forward = std::move(services.resetDeviceCaches);
				services.resetDeviceCaches = [&resets, forward = std::move(forward)]
				{
					++resets;
					if (forward) forward();
				};
				return services;
			}
			[[nodiscard]] static D2D1_RECT_F ViewportRect(const BarMainBarContentReplay& replay) noexcept
			{
				// 与生产路径的脏区同一坐标系：基础变换（只有平移）下的缩放后布局像素。本宿主每帧整幅重画视口。
				return D2D1::RectF(static_cast<FLOAT>(replay.viewport.left), static_cast<FLOAT>(replay.viewport.top),
					static_cast<FLOAT>(replay.viewport.right), static_cast<FLOAT>(replay.viewport.bottom));
			}
			[[nodiscard]] bool Fail(const char* step, HRESULT result)
			{
				std::ostringstream text;
				text << step << " hr=0x" << std::hex << static_cast<unsigned long>(result);
				failure_ = text.str();
				return false;
			}
			// 新建的位图内容未定义：宿主先整幅清空一次，之后每帧只重画视口。
			[[nodiscard]] static HRESULT ClearWhole(ID2D1DeviceContext* context)
			{
				const auto transparent = D2D1::ColorF(0, 0.0F);
				context->BeginDraw();
				context->SetTransform(D2D1::Matrix3x2F::Identity());
				context->Clear(&transparent);
				return context->EndDraw();
			}

			// 普通位图形态：帧目标自建不带 GDI 兼容的位图；帧事务结束绘制后把目标位图交给读回提交端。
			bool RenderBitmap(const BarMainBarContentReplay& replay, const Pipeline::DeviceEpoch& epoch)
			{
				const auto size = target_.PixelSize();
				const bool recreate = !target_.TargetBitmap() || target_.DeviceGeneration() != epoch.generation
					|| size.width != replay.targetSize.width || size.height != replay.targetSize.height;
				HRESULT hr = target_.Ensure(epoch, replay.targetSize.width, replay.targetSize.height);
				if (FAILED(hr)) return Fail("Ensure", hr);
				auto* context = target_.DeviceContext();
				if (!context || !target_.TargetBitmap()) return Fail("Ensure produced no target", E_POINTER);
				if (recreate)
				{
					++recreations_;
					hr = ClearWhole(context);
					if (FAILED(hr)) return Fail("initial clear", hr);
				}
				replay.prepare(renderer_, context, replay.mapping);
				// 新建绘制器的字号帧只能来自重放桥的同步；漏同步在静止像素上看不出来，这里直接断言。
				if (!renderer_.IsFontFrameReady()) return Fail("font frame not synchronized", E_UNEXPECTED);
				FrameTransaction transaction(target_, ViewportRect(replay));
				if (!transaction.Active() || transaction.DeviceContext() != context)
					return Fail("transaction inactive", E_UNEXPECTED);
				replay.draw(renderer_, transaction.DeviceContext(), replay.mapping);
				bool sourceValid = false;
				result_ = transaction.Commit([&](const FramePresentSource& source) -> FramePresentOutcome
				{
					sourceValid = !source.sourceDc && source.targetBitmap == target_.TargetBitmap()
						&& source.pixelSize.width == replay.targetSize.width
						&& source.pixelSize.height == replay.targetSize.height;
					const bool read = sourceValid && ReadBitmap(context, source.targetBitmap, pixels_);
					return { read, read ? static_cast<DWORD>(ERROR_SUCCESS) : static_cast<DWORD>(ERROR_INVALID_DATA) };
				});
				if (!sourceValid) return Fail("present source", E_UNEXPECTED);
				// 没有 GDI interop 的形态：GDI 两步记为成功且不执行；EndDraw 由帧事务执行。
				if (!result_.commitRequested || result_.getDc != S_OK || result_.releaseDc != S_OK
					|| result_.releaseDcAttempted || !result_.presentAttempted || !result_.presentSucceeded
					|| FAILED(result_.endDraw) || !result_.PixelsCommitted())
					return Fail("transaction result", FAILED(result_.endDraw) ? result_.endDraw : E_FAIL);
				if (transaction.Active() || target_.DirtyClipActive()) return Fail("transaction not finished", E_UNEXPECTED);
				return pixels_.Valid();
			}

			// 外部上下文形态：设备上下文与位图都由宿主创建，BeginDraw/清空/EndDraw 由宿主执行，
			// 帧目标只借用上下文并维护绘制器的帧状态。
			bool RenderExternal(const BarMainBarContentReplay& replay, const Pipeline::DeviceEpoch& epoch)
			{
				HRESULT hr = S_OK;
				if (!externalContext_ || externalGeneration_ != epoch.generation)
				{
					if (!epoch.d2dDevice) return Fail("D2DDevice", E_POINTER);
					externalBitmap_.Reset(); externalContext_.Reset();
					hr = epoch.d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &externalContext_);
					if (FAILED(hr)) return Fail("CreateDeviceContext", hr);
					externalContext_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
					externalContext_->SetDpi(96, 96);
					externalContext_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_DEFAULT);
					externalGeneration_ = epoch.generation;
				}
				const auto size = externalBitmap_ ? externalBitmap_->GetPixelSize() : D2D1::SizeU();
				if (!externalBitmap_ || size.width != replay.targetSize.width || size.height != replay.targetSize.height)
				{
					externalContext_->SetTarget(nullptr);
					externalBitmap_.Reset();
					const auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
						D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
					hr = externalContext_->CreateBitmap(replay.targetSize, nullptr, 0, &properties, &externalBitmap_);
					if (FAILED(hr)) return Fail("CreateBitmap", hr);
					externalContext_->SetTarget(externalBitmap_.Get());
					++recreations_;
				}
				ExternalContextSink sink(target_);
				hr = sink.Attach(externalContext_.Get(), epoch.generation,
					{0, 0, static_cast<LONG>(replay.targetSize.width), static_cast<LONG>(replay.targetSize.height)});
				if (FAILED(hr)) return Fail("AttachExternalContext", hr);
				if (target_.DeviceContext() != externalContext_.Get() || target_.TargetBitmap()
					|| target_.GdiInteropRenderTarget()) return Fail("external target state", E_UNEXPECTED);

				externalContext_->BeginDraw();
				// 帧目标在这种形态下不清空：宿主自己整幅清空。
				const auto transparent = D2D1::ColorF(0, 0.0F);
				externalContext_->SetTransform(D2D1::Matrix3x2F::Identity());
				externalContext_->Clear(&transparent);
				replay.prepare(renderer_, externalContext_.Get(), replay.mapping);
				const bool fontFrameReady = renderer_.IsFontFrameReady();
				// 帧目标不推脏区裁剪时由宿主自己裁到视口：内容的柔和阴影会画到视口之外，
				// 必须由宿主或帧目标之一提供裁剪。
				if (!externalClip_)
					externalContext_->PushAxisAlignedClip(ViewportRect(replay), D2D1_ANTIALIAS_MODE_ALIASED);
				bool transactionValid = false;
				{
					FrameTransaction transaction(target_, ViewportRect(replay));
					transactionValid = transaction.Active() && transaction.DeviceContext() == externalContext_.Get()
						&& target_.DirtyClipActive() == externalClip_;
					if (transactionValid)
					{
						replay.draw(renderer_, transaction.DeviceContext(), replay.mapping);
						// 宿主自行呈现：空提交端；事务不替宿主 EndDraw。
						result_ = sink.Submit(transaction);
						transactionValid = !transaction.Active();
					}
				}
				if (!externalClip_) externalContext_->PopAxisAlignedClip();
				const HRESULT endDraw = externalContext_->EndDraw();
				sink.Ended(endDraw);
				if (!fontFrameReady) return Fail("font frame not synchronized", E_UNEXPECTED);
				if (!transactionValid) return Fail("transaction inactive", E_UNEXPECTED);
				if (FAILED(endDraw)) return Fail("EndDraw", endDraw);
				if (!result_.commitRequested || result_.getDc != S_OK || result_.releaseDc != S_OK
					|| result_.releaseDcAttempted || result_.presentAttempted || !result_.presentSucceeded
					|| result_.endDraw != S_OK || !result_.PixelsCommitted())
					return Fail("transaction result", E_FAIL);
				if (target_.DirtyClipActive()) return Fail("clip left active", E_UNEXPECTED);
				return ReadBitmap(externalContext_.Get(), externalBitmap_.Get(), pixels_) || Fail("readback", E_FAIL);
			}

			unsigned resets_ = 0;       // resetDeviceCaches 服务被调用的次数
			unsigned frames_ = 0;       // 成功画完并读回的帧数
			unsigned recreations_ = 0;  // 目标位图（重新）创建的次数
			UIRendering renderer_;
			FrameTarget target_;
			FrameTargetKind kind_;
			bool externalClip_;         // 外部上下文形态下由帧目标（true）还是宿主（false）裁到视口
			ComPtr<ID2D1DeviceContext> externalContext_;
			ComPtr<ID2D1Bitmap1> externalBitmap_;
			std::uint64_t externalGeneration_ = 0;
			Frame pixels_;
			FrameTransactionResult result_;
			std::string failure_;
		};

		// 帧事务的异常收尾：提交端或分步观察回调抛出异常时，事务仍须先 ReleaseDC、再 EndDraw（各一次），
		// 否则设备上下文停在「已 BeginDraw / DC 未归还」状态，下一帧无法开始。用与主栏相同的 GDI 兼容形态验证：
		// 每次抛出之后紧接着做一次完整提交，四步必须全部成功。绘制器不带服务，不触碰主栏的任何缓存。
		void CheckTransactionUnwind(Report& report)
		{
			UIRendering renderer;
			FrameTarget target(renderer, FrameTargetKind::GdiCompatibleBitmap);
			const D2D1_RECT_F whole = D2D1::RectF(0.0F, 0.0F, 64.0F, 64.0F);
			const HRESULT ensured = target.Ensure(Pipeline::GetDeviceEpoch(), 64, 64);
			report.Check(SUCCEEDED(ensured) && target.GdiInteropRenderTarget(), "transaction-unwind.target",
				"GDI compatible frame target was not created");
			if (FAILED(ensured) || !target.GdiInteropRenderTarget()) return;
			const auto commit = [&](const FramePresentSink& sink, const FrameCommitStepObserver& observer,
				FrameTransactionResult& result)
			{
				FrameTransaction transaction(target, whole);
				if (!transaction.Active()) return false;
				result = transaction.Commit(sink, observer);
				return !transaction.Active();
			};
			const FramePresentSink readOnly = [](const FramePresentSource& source) -> FramePresentOutcome
			{ return { source.sourceDc != nullptr, static_cast<DWORD>(ERROR_SUCCESS) }; };
			const auto healthy = [&]
			{
				FrameTransactionResult result;
				return commit(readOnly, {}, result) && result.getDc == S_OK && result.presentAttempted
					&& result.releaseDcAttempted && result.releaseDc == S_OK && result.endDraw == S_OK
					&& result.PixelsCommitted() && !target.DirtyClipActive();
			};
			report.Check(healthy(), "transaction-unwind.baseline", "plain commit failed before any exception");
			struct Case { const char* name; bool throwInSink; FrameCommitStep step; };
			const Case cases[]{
				{"transaction-unwind.sink-throws", true, FrameCommitStep::GetDC},
				{"transaction-unwind.observer-throws-before-get-dc", false, FrameCommitStep::GetDC},
				{"transaction-unwind.observer-throws-before-release-dc", false, FrameCommitStep::ReleaseDC},
				{"transaction-unwind.observer-throws-before-end-draw", false, FrameCommitStep::EndDraw},
			};
			for (const auto& item : cases)
			{
				bool thrown = false;
				try
				{
					FrameTransactionResult ignored;
					const FramePresentSink sink = item.throwInSink
						? FramePresentSink([](const FramePresentSource&) -> FramePresentOutcome { throw std::runtime_error("sink"); })
						: readOnly;
					const FrameCommitStepObserver observer = item.throwInSink ? FrameCommitStepObserver{}
						: FrameCommitStepObserver([&](FrameCommitStep step, bool begin)
						{ if (begin && step == item.step) throw std::runtime_error("observer"); });
					(void)commit(sink, observer, ignored);
				}
				catch (const std::runtime_error&) { thrown = true; }
				// 异常必须传到调用方，且之后的一帧照常完成。
				const bool recovered = healthy();
				report.Check(thrown && recovered, item.name,
					!thrown ? "exception did not reach the caller" : "next frame could not begin, get the DC or commit");
			}
			target.Discard();
		}

		// 三种目标各自拥有帧事务；外部宿主负责清屏和 EndDraw。
		bool PaintPreview(BarContentInstance& instance, const PreviewFrame& frame, FrameTargetKind kind,
			unsigned width, unsigned height, Frame& pixels, unsigned generationOffset = 0, bool failEndDraw = false, const wchar_t* ghostHint = nullptr)
		{
			FrameTarget target(instance.Renderer(),kind);
			FrameTarget storage(FrameTargetKind::PlainBitmap);
			auto epoch = Pipeline::GetDeviceEpoch();
			if (generationOffset)
			{
				ComPtr<ID2D1Device> replacement;
				auto factory = Pipeline::GetSharedAssets().d2dFactory;
				if (FAILED(factory->CreateDevice(epoch.dxgiDevice.Get(),&replacement))) return false;
				epoch.d2dDevice = replacement;
				epoch.generation += generationOffset;
			}
			const bool external = kind == FrameTargetKind::ExternalContext;
			if (FAILED((external ? storage : target).Ensure(epoch,width,height))) return false;
			if (external && FAILED(target.AttachExternalContext(storage.DeviceContext(),epoch.generation,width,height))) return false;
			auto* dc = target.DeviceContext();
			if (external)
			{
				dc->BeginDraw();
				dc->Clear(D2D1::ColorF(0,0.0f));
			}
			target.BeginFrame(dc,D2D1::RectF(0,0,static_cast<float>(width),static_cast<float>(height)));
			const auto transform = ghostHint ? D2D1::Matrix3x2F::Identity() : D2D1::Matrix3x2F::Translation(3.0f,7.0f);
			dc->SetTransform(transform);
			const float dpi=ghostHint ? 96.f : 120.f;
			dc->SetDpi(dpi,dpi);
			// 预览帧走生产确认链（Plan → 绘制 → Complete）；夹具每次都整块绘制，像素与计划范围无关。
			const auto plan = ghostHint ? PreviewPlan{} : instance.Plan(false,false);
			bool ok = ghostHint ? SUCCEEDED(instance.DrawGhost(target,std::string(BarComponentId::Explorer),
				{float(width/2),float(height/2)},ghostHint,std::nullopt)) : SUCCEEDED(instance.Draw(target,frame));
			D2D1_MATRIX_3X2_F returned{};
			float dpiX, dpiY;
			dc->GetTransform(&returned);
			dc->GetDpi(&dpiX,&dpiY);
			ok = ok && !std::memcmp(&transform,&returned,sizeof(returned)) && dpiX == dpi && dpiY == dpi;
			dc->SetDpi(96,96);
			dc->SetTransform(D2D1::Matrix3x2F::Identity());
			target.FinishDrawCommands(dc);
			// 故意制造 D2D 栈不匹配，让已发出命令的外部帧在 EndDraw 失败。
			if (failEndDraw) dc->PopAxisAlignedClip();
			HRESULT hr = target.EndFrame(dc);
			if (external) { hr = dc->EndDraw(); target.NotifyExternalEndDraw(hr); }
			if (!ghostHint) instance.Complete(plan,ok && SUCCEEDED(hr));
			if (failEndDraw) return ok && FAILED(hr);
			ok = ok && SUCCEEDED(hr);
			ok = ok && ReadBitmap(dc,(external ? storage : target).TargetBitmap(),pixels);
			target.Discard();
			return ok;
		}
		void CheckMatchingBarButton(const HostScene& scene, const ReplayGeometry& replay,
			const Frame& real, Report& report)
		{
			BarContentInstance preview;
			auto model = DesktopBarInstance().barButtonSet.ReadBarLayout();
			// 离屏夹具直接调用 Load，走与生产 Load 相同的未提交模型回退。
			if (!model) model = FromConfig(config.GetBarLayout(),DesktopBarInstance().barButtonSet.GetLayoutCatalog(),AppliedSizeMode());
			report.Check(model && !(*model)[Segment::A1].empty(),"preview.match.model");
			if (!model) return;
			preview.SetLayout(*model,1);
			PreviewInputs input;
			// 给 1.5 倍场景留足上下两侧的 More 峰值预留，不让预览高度成为缩放上限。
			constexpr UINT previewWidth = 1600, previewHeight = 720;
			input.width = previewWidth; input.height = previewHeight;
			input.sizeMode = model->sizeMode;
			input.targetHeight = ResolveBarSizeMetrics(input.sizeMode).barHeight * scene.scale;
			input.dynamicLighting = false;
			input.time = std::chrono::steady_clock::time_point{} + std::chrono::seconds(2);
			input.typography = MakeBarLocalizedTypographyServices().localizedTypography();
			const auto assets = Pipeline::GetSharedAssets();
			input.writeFactory = assets.dwriteFactory.Get(); input.fonts = assets.fontCollection.Get();
			auto frame = preview.Advance(input);
			const auto* select = DesktopBarInstance().barButtonSet.preset[static_cast<int>(BarButtonPresetEnum::Select)];
			const auto origin = LayoutToTarget(replay.mapping,D2D1::Point2F(static_cast<float>(select->button.inhX),
				static_cast<float>(select->button.inhY)));
			// 只对齐测试采样的像素相位；预览和实栏不需要使用相同的屏幕坐标。
			if (!scene.drawAttribute) PreviewTestAccess::AlignMainButtonPixelPhase(preview, BarButtonPresetEnum::Select, origin);
			Frame rendered;
			const bool painted = PaintPreview(preview,frame,FrameTargetKind::PlainBitmap,previewWidth,previewHeight,rendered);
			report.Check(painted,"preview.match.render");
			if (!painted) return;
			const auto body = DesktopBarInstance().shapeMap[BarUISetShapeEnum::MainBar];
			const auto previewBody = preview.Geometry().body;
			report.Check(std::abs(previewBody.bottom-previewBody.top-body->h.val*scene.scale)<0.01,
				"preview.match.body-height");
			// 比较与主按钮光锚无关的选择图标和标签；深色属性盘使用不同的遮挡关系。
			if (!scene.drawAttribute)
			{
				for (const auto& h : preview.Geometry().items)
				{
					if (!h.position || (*model)[h.position->segment][h.position->index].Id != BarButtonId::Select) continue;
					Frame sample, reference;
					constexpr LONG inset = 8;
					const SIZE size{static_cast<LONG>(select->button.w.val)-2*inset,
						static_cast<LONG>(select->button.h.val)-2*inset};
					const bool cropped = Crop(real,{static_cast<LONG>(std::floor(origin.x))+inset,
						static_cast<LONG>(std::floor(origin.y))+inset},size,reference)
						&& Crop(rendered,{static_cast<LONG>(std::floor(h.rect.left))+inset,
							static_cast<LONG>(std::floor(h.rect.top))+inset},size,sample);
					if (cropped && sample.bytes!=reference.bytes)
					{
						report.text << "INFO preview.match origin=" << origin.x << "," << origin.y << " vs " << h.rect.left << "," << h.rect.top << '\n';
						Dump(L"Build/ui3-host","preview-select",sample);
						Dump(L"Build/ui3-host","real-select",reference);
					}
					report.Check(cropped && sample.bytes==reference.bytes,"preview.match.select-icon-label",Difference(reference,sample));
					return;
				}
				report.Check(false,"preview.match.select-missing");
			}
		}


		D2D1_POINT_2F Center(D2D1_RECT_F r)
		{
			return D2D1::Point2F((r.left + r.right) / 2, (r.top + r.bottom) / 2);
		}
		// 面板插入线的中点：候选带覆盖整行，线上取点才稳定命中这一条。
		D2D1_POINT_2F GapPoint(const PreviewPanelGap& gap)
		{
			return D2D1::Point2F((gap.start.x + gap.end.x) / 2, (gap.start.y + gap.end.y) / 2);
		}
		PreviewHit EraserAnchor(const PreviewGeometry& geometry, const BarLayoutModel& model)
		{
			for (const auto& hit : geometry.items)
				if (hit.position && model[hit.position->segment][hit.position->index].Id == BarButtonId::Eraser) return hit;
			return {};
		}
		PreviewHit EraserAnchor(const BarContentInstance& preview, const BarLayoutModel& model)
		{
			return EraserAnchor(preview.Geometry(), model);
		}
		PreviewHit EraserControl(const BarContentInstance& preview, int item)
		{
			for (const auto& hit : preview.Geometry().panelItems)
				if ((hit.kind == PreviewHitKind::PanelItem || hit.kind == PreviewHitKind::PanelControl)
					&& hit.panelControl == static_cast<std::size_t>(item)) return hit;
			return {};
		}
		PreviewInputs EraserPreviewInputs(BarSizeMode size)
		{
			PreviewInputs input;
			input.width = 1000; input.height = 620;
			input.sizeMode = size;
			input.targetHeight = ResolveBarSizeMetrics(size).barHeight;
			input.edgeLighting = input.dynamicLighting = false;
			input.time = std::chrono::steady_clock::time_point{} + std::chrono::seconds(2);
			input.typography = BarContentInstance::CurrentTypography();
			const auto assets = Pipeline::GetSharedAssets();
			input.writeFactory = assets.dwriteFactory.Get();
			input.fonts = assets.fontCollection.Get();
			return input;
		}
		PanelLayoutValues DefaultPanelValues()
		{
			PanelLayoutValues values;
			for (std::size_t i = 0; i < values.lists.size(); ++i)
				values.lists[i] = DefaultList(static_cast<PanelListId>(i));
			return values;
		}

		struct PanelMatchMainLayouts
		{
			BarLayoutConfigValues original = config.GetBarLayout();
			int originalSize = DesktopBarInstance().barStyle.appliedSizeMode.load();
			BarLayoutModel large = Reset(BarSizeMode::Large), compact = Reset(BarSizeMode::Compact);

			explicit PanelMatchMainLayouts(std::string_view anchor)
			{
				// 两档使用不同的锚点槽位，避免预览和实栏同时采用错误次序。
				auto& a1 = compact[Segment::A1];
				const auto item = std::find_if(a1.begin(), a1.end(), [anchor](const auto& entry) { return entry.Id == anchor; });
				if (item != a1.end()) std::rotate(item, std::next(item), a1.end());
				config.ReplaceBarLayout(ToConfig(compact, compact.sizeMode, ToConfig(large, large.sizeMode, original)), false);
			}
			~PanelMatchMainLayouts()
			{
				DesktopBarInstance().barStyle.appliedSizeMode.store(originalSize);
				config.ReplaceBarLayout(original, false);
			}
			bool Matches(const BarLayoutModel& model, BarSizeMode size, std::string_view anchor) const
			{
				const auto& a1 = (size == BarSizeMode::Compact ? compact : large)[Segment::A1];
				const auto item = std::find_if(a1.begin(), a1.end(), [anchor](const auto& entry) { return entry.Id == anchor; });
				const auto index = static_cast<std::size_t>(item - a1.begin());
				const auto& loaded = model[Segment::A1];
				return model.sizeMode == size && item != a1.end() && index < loaded.size() && loaded[index].Id == anchor;
			}
		};

		// 与实栏逐像素对照期间：预览展开面板底板取实栏的 95%（预览默认与主栏默认填充相同，是有意差异），离开作用域恢复。
		struct DesktopPanelSurfaceScope
		{
			DesktopPanelSurfaceScope() { PreviewTestAccess::MatchDesktopPanelSurface(true); }
			~DesktopPanelSurfaceScope() { PreviewTestAccess::MatchDesktopPanelSurface(false); }
		};

		void CheckMatchingEraserPanel(Report& report)
		{
			const DesktopPanelSurfaceScope desktopSurface;
			using namespace Inkeys::Drawing::Draw3::SpeedEraser;
			const PanelMatchMainLayouts layouts(BarButtonId::Eraser);
			auto owner = std::make_unique<BarUISetClass>();
			owner->barButtonSet.PresetInitialization();
			owner->barButtonSet.RegisterBuiltInComponents();
			owner->barButtonSet.InitializeBarLayout();
			const auto original = owner->barButtonSet.ReadPanelLayout();
			if (!original) { report.Check(false, "preview.match.panel.eraser.snapshot"); return; }
			struct Restore
			{
				BarUISetClass& owner;
				const PanelLayoutValues& original;
				bool animation = UiAnimationEnabled;
				bool dark = DesktopBarInstance().barStyle.darkStyle;
				int shape = config.Drawing.Eraser.Shape.load();
				int pattern = config.Drawing.Eraser.CursorPattern.load();
				int theme = config.Drawing.Eraser.CursorTheme.load();
				int diameter = config.Drawing.Eraser.BaseDiameterDip.load();
				int sensitivity = config.Drawing.Eraser.Sensitivity.load();
				bool automatic = config.Drawing.Eraser.Automatic.load();
				bool palm = config.Drawing.PalmEraser.Enabled.load();
				~Restore()
				{
					if (const auto current = owner.barButtonSet.ReadPanelLayout(); current && *current != original)
						owner.barButtonSet.ApplyPanelLayout(*current, original);
					UiAnimationEnabled = animation;
					DesktopBarInstance().barStyle.darkStyle = dark;
					config.Drawing.Eraser.Shape = shape;
					config.Drawing.Eraser.CursorPattern = pattern;
					config.Drawing.Eraser.CursorTheme = theme;
					config.Drawing.Eraser.BaseDiameterDip = diameter;
					config.Drawing.Eraser.Sensitivity = sensitivity;
					config.Drawing.Eraser.Automatic = automatic;
					config.Drawing.PalmEraser.Enabled = palm;
					SetThemeStyleSource(nullptr);
				}
			} restore{*owner, *original};
			UiAnimationEnabled = false;
			// 离屏测试无后台线程，直接给实栏设置沙盒默认偏好，避免触发业务发布或写盘。
			const InputSettings preferences;
			config.Drawing.Eraser.Shape = static_cast<int>(preferences.shape);
			config.Drawing.Eraser.CursorPattern = static_cast<int>(preferences.cursorPattern);
			config.Drawing.Eraser.CursorTheme = static_cast<int>(preferences.cursorTheme);
			config.Drawing.Eraser.BaseDiameterDip = static_cast<int>(preferences.baseSize);
			config.Drawing.Eraser.Sensitivity = static_cast<int>(preferences.sensitivity);
			config.Drawing.Eraser.Automatic = preferences.automaticEnabled;
			config.Drawing.PalmEraser.Enabled = ConfigDetail::GetDefaultLargeScreenDevice();
			SetThemeStyleSource(&owner->barStyle);
			const auto assets = Pipeline::GetSharedAssets();
			owner->barMedia.formatCache = std::make_unique<FormatCache>(assets.dwriteFactory.Get());
			owner->superellipseMap[BarUISetSuperellipseEnum::MainButton] =
				std::make_shared<UiSuperellipseClass>(0,0,80,80,3.0,1.0,std::nullopt,std::nullopt);
			owner->shapeMap[BarUISetShapeEnum::MainBar] =
				std::make_shared<UiShapeClass>(0,0,1,1,8,8,1,std::nullopt,std::nullopt);
			const auto defaults = DefaultPanelValues();
			auto custom = defaults;
			custom[PanelListId::EraserSizes] = {"Large","Small","Medium"};
			custom[PanelListId::EraserActions] = {"Palm","Clear","Automatic"};
			for (const auto* values : {&defaults, static_cast<const PanelLayoutValues*>(&custom)})
			{
				const auto current = owner->barButtonSet.ReadPanelLayout();
				if (current && *current != *values)
					owner->barButtonSet.ApplyPanelLayout(*current, *values);
				for (const auto size : {BarSizeMode::Large, BarSizeMode::Compact})
				for (const bool dark : {false, true})
				{
					// 预览面板固定向上展开，只与实栏的上方展开对照。
					const bool below = false;
					const std::string name = std::string("preview.match.panel.eraser.")
						+ (size == BarSizeMode::Large ? "large." : "compact.")
						+ (below ? "below." : "above.") + (dark ? "dark." : "light.")
						+ (values == &defaults ? "default" : "custom");
					owner->barStyle.darkStyle = dark;
					DesktopBarInstance().barStyle.darkStyle = dark;
					owner->barStyle.appliedSizeMode.store(static_cast<int>(size));
					DesktopBarInstance().barStyle.appliedSizeMode.store(static_cast<int>(size));
					owner->barState.fold = false;
					owner->barState.widgetPosition.mainBar = true;
					owner->barState.widgetPosition.primaryBar = below;
					owner->barState.eraserAttribute = true;
					// 预览不提供灵敏度菜单。
					owner->barState.eraserSensitivityOpen = false;

					BarContentInstance preview;
					const auto model = owner->barButtonSet.ReadBarLayout();
					if (!model || !layouts.Matches(*model, size, BarButtonId::Eraser))
					{ report.Check(false, name, "load size-specific second host Eraser slot"); continue; }
					preview.SetLayout(*model, 1);
					preview.SetPanelLayout(*values, 1);
					preview.SetToolMode(StateModeSelectEnum::IdtEraser);
					auto input = EraserPreviewInputs(size);
					Frame pixels;
					PreviewFrame frame;
					const auto paint = [&]
					{
						input.time += std::chrono::milliseconds(16);
						frame = preview.Advance(input);
						return PaintPreview(preview, frame, FrameTargetKind::PlainBitmap, 1000, 620, pixels);
					};
					if (!paint() || !preview.Activate(EraserAnchor(preview, *model)) || !paint())
					{
						report.Check(false, name, "open preview");
						continue;
					}

					// 第二宿主从自身的按钮列表独立求锚点。两幅画共用相机缩放和主栏顶边，便于直接逐像素比较。
					owner->barButtonSet.Load();
					const auto ownButtons = owner->barButtonSet.buttonList.Snapshot();
					const bool compact = size == BarSizeMode::Compact;
					const auto a2 = ResolveBarA2Projection(input.presentation, false, input.whiteboardEnabled,
						GetSelectAndClickThroughMode() == 1, false, input.freezeAvailable);
					const MainBarPresentationInput projection{StateModeSelectEnum::IdtEraser, false, false, input.whiteboardEnabled,
						input.freezeAvailable, false, false, false, input.settingsVisible, false, compact, a2, ResolveRecallChrome({}, false, compact)};
					for (const auto& button : ownButtons)
					{
						const auto visual = ResolveMainBarPresentation(button->preset.load(), button->baseSize.load(), projection);
						button->size = visual.size;
						button->hide = visual.hide;
					}
					const auto packed = ResolveBarButtonListLayout(ownButtons, BarButtonListLayoutKind::Main, {}, size);
					const auto ownEraser = owner->barButtonSet.preset[static_cast<int>(BarButtonPresetEnum::Eraser)];
					const auto placement = std::find_if(packed.placements.begin(), packed.placements.end(),
						[&](const auto& p) { return p.button.get() == ownEraser; });
					if (placement == packed.placements.end()) { report.Check(false, name, "pack second host Eraser"); continue; }
					const auto body = preview.Geometry().body;
					auto& root = *owner->superellipseMap[BarUISetSuperellipseEnum::MainButton];
					auto& main = *owner->shapeMap[BarUISetShapeEnum::MainBar];
					main.w.SetDirect(packed.width);
					main.h.SetDirect(ResolveBarSizeMetrics(size).barHeight);
					root.x.SetDirect(input.width / (2 * frame.scale));
					root.y.SetDirect(body.top / frame.scale + main.h.val / 2);
					auto& eraser = ownEraser->button;
					eraser.x.SetDirect(placement->x); eraser.y.SetDirect(placement->y);
					eraser.w.SetDirect(placement->width); eraser.h.SetDirect(placement->height);
					const RECT work{0, 0, static_cast<LONG>(frame.bounds.right), static_cast<LONG>(frame.bounds.bottom)};
					owner->eraserAttribute.Advance(*owner, 1.0 / 60, 1, frame.scale, 96, work, {}, 0, 0, nullptr, false, true);
					owner->eraserAttribute.PrepareVisuals();
					owner->eraserAttribute.CommitPresented();
					const auto presentation = owner->eraserAttribute.PresentationSnapshot();

					SecondHost second(*owner, FrameTargetKind::PlainBitmap, true);
					auto& renderer = second.Renderer();
					auto& target = second.Target();
					if (FAILED(target.Ensure(Pipeline::GetDeviceEpoch(), 1000, 620)))
					{
						report.Check(false, name, "prepare second host");
						continue;
					}
					renderer.SetFrameZoom(frame.scale);
					renderer.BeginFontFrame(input.time, {0, 1, false, true}, frame.scale);
					renderer.SetFontTargetScale(1);
					renderer.SetFrameLightingSnapshot({}, false);
					auto* dc = target.DeviceContext();
					target.BeginFrame(dc, D2D1::RectF(0,0,1000,620));
					dc->SetTransform(D2D1::Matrix3x2F::Identity());
					owner->eraserAttribute.Draw(renderer, dc);
					target.FinishDrawCommands(dc);
					Frame real;
					const bool rendered = SUCCEEDED(target.EndFrame(dc)) && ReadBitmap(dc, target.TargetBitmap(), real);
					report.Check(rendered && presentation.panelVisible && !presentation.menuVisible
						&& presentation.geometry.below == below, name + ".render");
					const auto toPixels = [&](EraserAttributeRect r)
					{
						return D2D1::RectF(float(r.left * frame.scale), float(r.top * frame.scale),
							float(r.right * frame.scale), float(r.bottom * frame.scale));
					};
					const auto same = [](D2D1_RECT_F a, D2D1_RECT_F b)
					{
						return std::abs(a.left - b.left) < 0.01f && std::abs(a.top - b.top) < 0.01f
							&& std::abs(a.right - b.right) < 0.01f && std::abs(a.bottom - b.bottom) < 0.01f;
					};
					const auto referenceBody = toPixels({main.inhX, main.inhY, main.inhX + main.w.val, main.inhY + main.h.val});
					const auto referenceAnchor = toPixels({eraser.inhX, eraser.inhY, eraser.inhX + eraser.w.val, eraser.inhY + eraser.h.val});
					std::vector<D2D1_RECT_F> surfaces;
					for (const auto& hit : preview.Geometry().panelItems)
						if (hit.kind == PreviewHitKind::PanelSurface) surfaces.push_back(hit.rect);
					// 预览面板限位在主栏两端内（或以主栏居中）：与实栏只差横向平移时只核对尺寸与限位，不比像素。
					const auto reference = toPixels(presentation.geometry.panel);
					if (surfaces.size() == 1 && !same(surfaces[0], reference)
						&& std::abs((surfaces[0].right - surfaces[0].left) - (reference.right - reference.left)) < .01f
						&& std::abs(surfaces[0].top - reference.top) < .01f && std::abs(surfaces[0].bottom - reference.bottom) < .01f)
					{
						report.Check((surfaces[0].left >= body.left - .01f && surfaces[0].right <= body.right + .01f)
							|| std::abs(surfaces[0].left + surfaces[0].right - body.left - body.right) < .02f, name + ".limited-to-bar");
						continue;
					}
					report.Check(same(body, referenceBody) && same(EraserAnchor(preview, *model).rect, referenceAnchor)
						&& surfaces.size() == 1 && same(surfaces[0], reference), name + ".composed-bounds");

					// 橡皮面板画在主栏底板下方。跳过与底板及阴影重叠的像素，其余整幅画都须相同。
					const double shadow = ThemeMaterial::SurfaceShadowOutsetDip * frame.scale + RenderingAttribute::dirtyAntialiasPadding;
					const auto left = static_cast<LONG>(std::floor(referenceBody.left - shadow));
					const auto top = static_cast<LONG>(std::floor(referenceBody.top - shadow));
					const auto right = static_cast<LONG>(std::ceil(referenceBody.right + shadow));
					const auto bottom = static_cast<LONG>(std::ceil(referenceBody.bottom + shadow));
					CheckPanelPixels(report, name, pixels, real, [&](LONG x, LONG y)
					{
						return x < left || x >= right || y < top || y >= bottom;
					}, 1, toPixels(presentation.geometry.panel));
					if (!compact && !below && !dark && values == &defaults)
					{
						// 活动面板跨帧保持沙盒快照，同时覆盖相机布局与预览光标的绘制。
						const auto sandboxPixels = pixels.bytes;
						config.Drawing.Eraser.Shape = static_cast<int>(Drawing::Draw3::EraserShape::Rectangle);
						config.Drawing.Eraser.CursorPattern = static_cast<int>(Drawing::Draw3::EraserCursorPattern::Sparkle);
						config.Drawing.Eraser.CursorTheme = static_cast<int>(Drawing::Draw3::EraserCursorTheme::Dark);
						const bool isolated = paint() && pixels.bytes == sandboxPixels;
						config.Drawing.Eraser.Shape = static_cast<int>(preferences.shape);
						config.Drawing.Eraser.CursorPattern = static_cast<int>(preferences.cursorPattern);
						config.Drawing.Eraser.CursorTheme = static_cast<int>(preferences.cursorTheme);
						report.Check(isolated, "preview.eraser.preferences-isolated");
					}
				}
			}
		}


		PreviewHit DrawAnchor(const PreviewGeometry& geometry, const BarLayoutModel& model)
		{
			for (const auto& hit : geometry.items)
				if (hit.position && model[hit.position->segment][hit.position->index].Id == BarButtonId::Draw) return hit;
			return {};
		}
		PreviewHit DrawAnchor(const BarContentInstance& preview, const BarLayoutModel& model)
		{
			return DrawAnchor(preview.Geometry(), model);
		}

		PreviewHit DrawItem(const BarContentInstance& preview, PanelListId list, std::size_t index)
		{
			for (const auto& hit : preview.Geometry().panelItems)
				if (hit.panelItem == PanelItemRef{list, index}) return hit;
			return {};
		}

		PreviewHit DrawItem(const BarContentInstance& preview, const PanelLayoutValues& values,
			PanelListId list, std::string_view key)
		{
			const auto& items = values[list];
			const auto i = std::find(items.begin(), items.end(), key);
			return i == items.end() ? PreviewHit{} : DrawItem(preview, list, i - items.begin());
		}

		PreviewHit DrawExtension(const BarContentInstance& preview, const PreviewHit& pen)
		{
			for (const auto& hit : preview.Geometry().panelItems)
				if (hit.kind == PreviewHitKind::PanelControl && hit.rect.left >= pen.rect.left
					&& hit.rect.right <= pen.rect.right && hit.rect.top == pen.rect.top
					&& hit.rect.bottom == pen.rect.bottom) return hit;
			return {};
		}

		PreviewHit GeometryAnchor(const BarContentInstance& preview, const BarLayoutModel& model)
		{
			for (const auto& hit : preview.Geometry().items)
				if (hit.position && model[hit.position->segment][hit.position->index].Id == BarButtonId::Geometry) return hit;
			return {};
		}

		PreviewHit GeometryControl(const BarContentInstance& preview, int item)
		{
			for (const auto& hit : preview.Geometry().panelItems)
				if (hit.kind != PreviewHitKind::PanelSurface && hit.panelControl == static_cast<std::size_t>(item)) return hit;
			return {};
		}

		// 设置预览的形状面板不再与实栏逐像素一致（不显示参数行与样式行，分类区固定为最大网格），改为结构断言。
		void CheckMatchingGeometryPanel(Report& report)
		{
			const PanelMatchMainLayouts layouts(BarButtonId::Geometry);
			auto owner = std::make_unique<BarUISetClass>();
			owner->barButtonSet.PresetInitialization();
			owner->barButtonSet.RegisterBuiltInComponents();
			owner->barButtonSet.InitializeBarLayout();
			struct Restore
			{
				bool animation = UiAnimationEnabled;
				~Restore() { UiAnimationEnabled = animation; }
			} restore;
			UiAnimationEnabled = false;
			const auto defaults = DefaultPanelValues();
			auto custom = defaults;
			for (const auto list : {PanelListId::GeometryPages, PanelListId::GeometryRegular, PanelListId::GeometrySolid})
				std::rotate(custom[list].begin(), std::next(custom[list].begin()), custom[list].end());
			for (const auto* values : {&defaults, static_cast<const PanelLayoutValues*>(&custom)})
			for (const auto size : {BarSizeMode::Large, BarSizeMode::Compact})
			{
				const std::string name = std::string("preview.geometry.editor-preview.")
					+ (size == BarSizeMode::Compact ? "compact." : "large.") + (values == &defaults ? "default" : "custom");
				owner->barStyle.appliedSizeMode.store(static_cast<int>(size));
				DesktopBarInstance().barStyle.appliedSizeMode.store(static_cast<int>(size));
				const auto model = owner->barButtonSet.ReadBarLayout();
				if (!model || !layouts.Matches(*model, size, BarButtonId::Geometry))
				{ report.Check(false, name, "load size-specific Geometry slot"); continue; }
				BarContentInstance preview;
				preview.SetLayout(*model, 1);
				preview.SetPanelLayout(*values, 1);
				preview.SetToolMode(StateModeSelectEnum::IdtShape);
				auto input = EraserPreviewInputs(size);
				Frame pixels;
				PreviewFrame frame;
				const auto paint = [&]
				{
					input.time += std::chrono::milliseconds(16);
					frame = preview.Advance(input);
					return PaintPreview(preview, frame, FrameTargetKind::PlainBitmap, 1000, 620, pixels);
				};
				if (!paint() || !preview.Activate(GeometryAnchor(preview, *model)) || !paint() || !paint())
				{
					report.Check(false, name, "open geometry");
					continue;
				}
				const auto closedScale = frame.scale;
				std::vector<D2D1_RECT_F> surfaces;
				bool onlyItemsAndTabs = true;
				for (int tab = 0; tab < GeometrySegmentCount; ++tab)
				{
					const auto segment = GeometryControl(preview, GeometrySegmentBegin + tab);
					if (segment.kind == PreviewHitKind::Empty) { onlyItemsAndTabs = false; break; }
					preview.Activate(segment);
					if (!paint() || !paint()) { onlyItemsAndTabs = false; break; }
					for (const auto& hit : preview.Geometry().panelItems)
					{
						if (hit.kind == PreviewHitKind::PanelSurface) surfaces.push_back(hit.rect);
						// 参数行与样式行不出现：控件只剩分类、页签与关闭按钮。
						else if (hit.panelControl >= GeometryCircleCenter && hit.panelControl < GeometryCloseButton)
							onlyItemsAndTabs = false;
					}
				}
				const auto body = preview.Geometry().body;
				const bool steady = surfaces.size() == static_cast<std::size_t>(GeometrySegmentCount)
					&& std::all_of(surfaces.begin(), surfaces.end(), [&](const auto& r)
					{
						return std::abs(r.left - surfaces[0].left) < 0.01f && std::abs(r.top - surfaces[0].top) < 0.01f
							&& std::abs(r.right - surfaces[0].right) < 0.01f && std::abs(r.bottom - surfaces[0].bottom) < 0.01f;
					});
				report.Check(onlyItemsAndTabs, name + ".no-parameter-or-style-rows");
				report.Check(steady && frame.scale == closedScale, name + ".tab-switch-keeps-panel-size");
				report.Check(std::abs(PreviewTestAccess::PanelSurfaceOpacities(preview)[2]
					- ThemeMaterial::DefaultResidentFillOpacity(GetThemeLightWeight())) < 1e-9, name + ".surface-matches-bar");
				const bool limited = !surfaces.empty() && ((surfaces[0].left >= body.left - 0.01f && surfaces[0].right <= body.right + 0.01f)
					|| std::abs((surfaces[0].left + surfaces[0].right) - (body.left + body.right)) < 0.02f);
				report.Check(limited && surfaces[0].bottom <= body.top, name + ".above-and-within-bar-ends");
			}
		}

		void CheckMatchingDrawPanel(Report& report)
		{
			const DesktopPanelSurfaceScope desktopSurface;
			struct Restore
			{
				PanelLayoutValues layout = config.GetPanelLayout();
				BarLayoutConfigValues main = config.GetBarLayout();
				bool animation = UiAnimationEnabled, edgeLighting = BarUiEdgeLightingEnabled;
				~Restore()
				{
					config.ReplaceBarLayout(main, false, layout);
					UiAnimationEnabled = animation;
					BarUiEdgeLightingEnabled = edgeLighting;
					SetThemeStyleSource(nullptr);
				}
			} restore;
			const auto defaults = DefaultPanelValues();
			auto custom = defaults;
			for (const auto list : {PanelListId::DrawColors, PanelListId::DrawPenTypes,
				PanelListId::DrawThicknessBrush, PanelListId::DrawThicknessHighlighter, PanelListId::DrawThicknessLaser})
				std::rotate(custom[list].begin(), custom[list].begin() + 2, custom[list].end());
			for (const auto size : {BarSizeMode::Large, BarSizeMode::Compact})
			for (const bool dark : {false, true})
			for (const auto* values : {&defaults, static_cast<const PanelLayoutValues*>(&custom)})
			for (const auto family : {PanelListId::DrawThicknessBrush, PanelListId::DrawThicknessHighlighter, PanelListId::DrawThicknessLaser})
			{
				// 预览面板固定向上展开且不提供笔型展开菜单，只与实栏上方展开、菜单关闭的状态对照。
				const bool below = false;
				const bool laser = family == PanelListId::DrawThicknessLaser;
				const bool highlighter = family == PanelListId::DrawThicknessHighlighter;
				const bool soft = values == &defaults;
				const auto tool = laser ? PenToolSelectionEnum::Laser : highlighter ? PenToolSelectionEnum::Highlighter
					: soft ? PenToolSelectionEnum::SoftPen : PenToolSelectionEnum::HardPen;
				const std::string_view penKey = laser ? "Laser" : highlighter ? "Highlighter" : soft ? "SoftPen" : "HardPen";
				const std::string name = std::string("preview.match.panel.draw.") + std::string(penKey)
					+ (size == BarSizeMode::Compact ? ".compact" : ".large") + (below ? ".below" : ".above")
					+ (dark ? ".dark" : ".light") + (values == &defaults ? ".default" : ".custom");
				auto main = Reset(size);
				// 使用两侧通用的布局，让绘制面板远离实栏独有的主按钮，避免阴影重叠和贴边夹取。
				auto& fixed = main[Segment::A1];
				const auto draw = std::find_if(fixed.begin(), fixed.end(),
					[](const auto& entry) { return entry.Id == BarButtonId::Draw; });
				if (draw != fixed.end()) std::rotate(draw, std::next(draw), fixed.end());
				config.ReplaceBarLayout(ToConfig(main, size, restore.main), false);
				const bool menu = false;
				const auto color = GetPresetColor(highlighter ? BarThemePresetColorEnum::ColorSelect11 : BarThemePresetColorEnum::ColorSelect6);
				BarGoldenMainSceneHost host;
				host.drawMatch = BarDrawPanelMatchFixture{size, tool, below, menu, color, *values};
				BarContentInstance preview;
				PreviewFrame frame;
				std::optional<BarLayoutModel> model;
				bool ready = false, compared = false;
				Frame sample;
				host.settled = [&](const std::function<bool()>& renderFrame)
				{
					model = DesktopBarInstance().barButtonSet.ReadBarLayout();
					if (!model) return false;
					preview.SetLayout(*model, 1);
					preview.SetPanelLayout(*values, 1);
					preview.SetToolMode(StateModeSelectEnum::IdtPen);
					using namespace Business::PenWidth;
					const auto real = GetCommittedStateModeSnapshot();
					const auto selection = GetPenWidthSelection(real);
					const auto expectedMode = highlighter ? PenModeSelectEnum::IdtPenHighlighter1
						: soft ? PenModeSelectEnum::IdtPenSoftPen : PenModeSelectEnum::IdtPenHardPen;
					const auto& draw = DesktopBarInstance().barState.drawAttributeBar;
					const bool effective = real.StateModeSelect == StateModeSelectEnum::IdtPen && IsLaserToolActive(real) == laser
						&& (laser || real.Pen.ModeSelect == expectedMode)
						&& GetPenWidthFamily(real) == (laser ? Family::Laser : highlighter ? Family::Highlighter : Family::Brush)
						&& selection.source == Source::Preset && selection.preset == Preset::Medium && GetPenColor(real) == color
						&& AppliedSizeMode() == size && DesktopBarInstance().barButtonSet.ReadPanelLayout() == *values
						&& (GetThemeLightWeight() < 0.5) == dark && DesktopBarInstance().barState.widgetPosition.primaryBar.load() == below
						&& draw.penTypeMenuOpen.load() == menu
						&& (!menu || (draw.penTypeMenuDirectionLocked.load() && draw.penTypeMenuOpenBelow.load() == below
							&& draw.penTypeMenuAnchorMode.load() == static_cast<int>(expectedMode)
							&& DesktopBarInstance().shapeMap.at(BarUISetShapeEnum::DrawAttributeBar_PenTypeMenu)->pct.val > .01));
					report.Check(effective, name + ".effective-state");
					if (!effective) return false;
					auto input = EraserPreviewInputs(size);
					input.drawPenContext = real.penWidthContext;
					const auto renderPreview = [&]
					{
						input.time += std::chrono::milliseconds(16);
						frame = preview.Advance(input);
						return PaintPreview(preview, frame, FrameTargetKind::PlainBitmap, 1000, 620, sample);
					};
					{
						const bool animation = UiAnimationEnabled;
						struct RestoreAnimation { bool value; ~RestoreAnimation() { UiAnimationEnabled = value; } } restore{animation};
						UiAnimationEnabled = false;
						if (!renderPreview() || !preview.Activate(DrawAnchor(preview, *model)) || !renderPreview()) return false;
						if (tool != PenToolSelectionEnum::SoftPen
							&& (!preview.Activate(DrawItem(preview, *values, PanelListId::DrawPenTypes, penKey))
								|| !renderPreview() || !renderPreview())) return false;
						if (menu && (!preview.Activate(DrawExtension(preview, DrawItem(preview, *values, PanelListId::DrawPenTypes, penKey)))
							|| !renderPreview())) return false;
					}
					ready = true;
					return renderFrame() && compared;
				};
				host.replay = [&](const BarMainBarContentReplay& source)
				{
					if (!ready) return;
					// 独立读取实栏成功帧中 Draw 按钮的布局及实栏面板继承坐标。
					const auto* draw = DesktopBarInstance().barButtonSet.preset[static_cast<int>(BarButtonPresetEnum::Draw)];
					const auto& referenceAnchor = draw->button;
					const auto& referencePanel = *DesktopBarInstance().shapeMap.at(BarUISetShapeEnum::DrawAttributeBar);
					const double zoom = source.mapping.layoutScale;
					report.Check(std::abs(frame.scale - zoom) < 0.000001
						&& DesktopBarInstance().barState.widgetPosition.primaryBar.load() == below, name + ".frame");
					PreviewTestAccess::AlignDrawPanelPixelPhase(preview,
						{float(referenceAnchor.inhX * zoom), float(referenceAnchor.inhY * zoom)});
					if (!PaintPreview(preview, frame, FrameTargetKind::PlainBitmap, 1000, 620, sample)) return;
					const auto anchor = DrawAnchor(preview, *model);
					const auto drawPosition = D2D1::Point2F(
						float(referenceAnchor.inhX * zoom), float(referenceAnchor.inhY * zoom));
					auto replay = source;
					replay.mapping.targetOrigin = {
						static_cast<LONG>(std::lround(drawPosition.x - anchor.rect.left)),
						static_cast<LONG>(std::lround(drawPosition.y - anchor.rect.top))};
					// 帧事务在布局像素中裁剪；基础平移后必须覆盖整张第二宿主位图。
					const auto targetOrigin = replay.mapping.targetOrigin;
					replay.viewport = {targetOrigin.x, targetOrigin.y, targetOrigin.x + 1000, targetOrigin.y + 620};
					replay.targetSize = D2D1::SizeU(1000, 620);
					SecondHost second(DesktopBarInstance(), FrameTargetKind::PlainBitmap, true);
					if (!second.Render(replay, Pipeline::GetDeviceEpoch()))
					{
						report.Check(false, name + ".second-host", second.Failure());
						return;
					}
					const auto pixelRect = [&](const UiShapeClass& shape)
					{
						const auto p = LayoutToTarget(replay.mapping, {float(shape.inhX), float(shape.inhY)});
						return D2D1::RectF(p.x, p.y, p.x + float(shape.w.val * zoom), p.y + float(shape.h.val * zoom));
					};
					std::vector<D2D1_RECT_F> expected{pixelRect(referencePanel)};
					if (menu) expected.push_back(pixelRect(*DesktopBarInstance().shapeMap.at(BarUISetShapeEnum::DrawAttributeBar_PenTypeMenu)));
					std::vector<D2D1_RECT_F> actual;
					for (const auto& hit : preview.Geometry().panelItems)
						if (hit.kind == PreviewHitKind::PanelSurface) actual.push_back(hit.rect);
					const auto same = [](D2D1_RECT_F a, D2D1_RECT_F b)
					{
						return std::abs(a.left - b.left) < .01f && std::abs(a.top - b.top) < .01f
							&& std::abs(a.right - b.right) < .01f && std::abs(a.bottom - b.bottom) < .01f;
					};
					// 预览面板限位在主栏两端内（或以主栏居中）：与实栏只差横向平移时只核对尺寸与限位，不比像素。
					if (actual.size() == 1 && expected.size() == 1 && !same(actual[0], expected[0])
						&& std::abs((actual[0].right - actual[0].left) - (expected[0].right - expected[0].left)) < .01f
						&& std::abs(actual[0].top - expected[0].top) < .01f && std::abs(actual[0].bottom - expected[0].bottom) < .01f)
					{
						const auto bar = preview.Geometry().body;
						report.Check((actual[0].left >= bar.left - .01f && actual[0].right <= bar.right + .01f)
							|| std::abs(actual[0].left + actual[0].right - bar.left - bar.right) < .02f, name + ".limited-to-bar");
						compared = true;
						return;
					}
					const bool boundsMatch = actual.size() == expected.size()
						&& std::equal(expected.begin(), expected.end(), actual.begin(), same)
						&& same(pixelRect(referenceAnchor), anchor.rect);
					report.Check(boundsMatch, name + ".composed-bounds");
					const auto& pixels = second.Pixels();
					const double pad = ThemeMaterial::SurfaceShadowOutsetDip * zoom + RenderingAttribute::dirtyAntialiasPadding;
					const auto insideOutset = [](D2D1_RECT_F rect, LONG x, LONG y, double outset)
					{
						return x >= rect.left - outset && x < rect.right + outset
							&& y >= rect.top - outset && y < rect.bottom + outset;
					};
					const auto body = preview.Geometry().body;
					const auto realBody = pixelRect(*DesktopBarInstance().shapeMap.at(BarUISetShapeEnum::MainBar));
					// 预览不显示笔型展开入口（三角与分割线），实栏选中的软笔、硬笔带该入口：逐像素比对排除实栏入口所在区域。
					const auto& realExtension = *DesktopBarInstance().shapeMap.at(BarUISetShapeEnum::DrawAttributeBar_PenTypeExtensionHit);
					const bool realHasExtension = realExtension.w.val > 0 && realExtension.h.val > 0;
					const auto extensionRect = pixelRect(realExtension);
					// 收纳凸起属于实栏并盖在面板之上，设置页预览没有它：同样排除。
					const auto& realBar = *DesktopBarInstance().shapeMap.at(BarUISetShapeEnum::MainBar);
					auto tabRect = realBody;
					tabRect.left += float((realBar.topTab.center - realBar.topTab.width / 2 - realBar.topTab.footRadius) * zoom);
					tabRect.right = realBody.left + float((realBar.topTab.center + realBar.topTab.width / 2 + realBar.topTab.footRadius) * zoom);
					tabRect.top -= float(realBar.topTab.height * zoom);
					const bool realHasTab = realBar.topTab.Visible();
					CheckPanelPixels(report, name, sample, pixels, [&](LONG x, LONG y)
					{
						return !insideOutset(body, x, y, pad) && !insideOutset(realBody, x, y, pad)
							&& !(realHasExtension && insideOutset(extensionRect, x, y, pad))
							&& !(realHasTab && insideOutset(tabRect, x, y, pad))
							&& std::any_of(expected.begin(), expected.end(), [&](auto r) { return insideOutset(r, x, y, pad); });
					}, 101);
					// 夹具验证实栏能否到达并重放目标状态；几何与像素各自报告。
					compared = true;
				};
				report.Check(RunGoldenMainSceneForHost(true, dark, 1.0, host) == S_OK, name + ".fixture");
			}
		}

		// 运行时（组件页提交）改变粗细顺序：实栏打开中的绘制面板经自然帧（生产局部提交）即呈现新顺序，
		// 自然帧画面必须等于随后强制整幅的参考，且与改变前不同。
		void CheckRuntimeDrawPanelOrder(Report& report)
		{
			struct Restore
			{
				PanelLayoutValues layout = config.GetPanelLayout();
				BarLayoutConfigValues main = config.GetBarLayout();
				bool animation = UiAnimationEnabled;
				~Restore()
				{
					config.ReplaceBarLayout(main, false, layout);
					UiAnimationEnabled = animation;
				}
			} restore;
			const auto defaults = DefaultPanelValues();
			for (const auto list : {PanelListId::DrawThicknessBrush, PanelListId::DrawColors, PanelListId::DrawPenTypes})
			for (const auto size : {BarSizeMode::Large, BarSizeMode::Compact})
			{
				const std::string name = std::string("real.draw-panel.runtime-order.") + std::to_string(static_cast<int>(list))
					+ (size == BarSizeMode::Compact ? ".compact" : ".large");
				auto custom = defaults;
				auto& order = custom[list];
				std::rotate(order.begin(), order.end() - 1, order.end());
				auto main = Reset(size);
				auto& fixed = main[Segment::A1];
				const auto draw = std::find_if(fixed.begin(), fixed.end(),
					[](const auto& entry) { return entry.Id == BarButtonId::Draw; });
				if (draw != fixed.end()) std::rotate(draw, std::next(draw), fixed.end());
				config.ReplaceBarLayout(ToConfig(main, size, restore.main), false);
				BarGoldenMainSceneHost host;
				host.drawMatch = BarDrawPanelMatchFixture{size, PenToolSelectionEnum::SoftPen, true, false,
					GetPresetColor(BarThemePresetColorEnum::ColorSelect6), defaults};
				std::vector<BYTE> latest;
				unsigned captures = 0;
				host.captured = [&](const UPDATELAYEREDWINDOWINFO&, const std::vector<BYTE>& bytes) { latest = bytes; ++captures; };
				bool ran = false;
				host.settledNatural = [&](const std::function<bool()>& renderFrame, const std::function<bool()>& naturalFrame)
				{
					if (!renderFrame()) return false;
					const auto before = latest;
					const bool applied = DesktopBarInstance().barButtonSet.ApplyPanelLayout(defaults, custom) == BarButtonSetClass::ApplyResult::Applied;
					const auto capturesBefore = captures;
					for (int i = 0; i < 90; ++i) naturalFrame();
					const auto natural = latest;
					const bool presented = captures != capturesBefore;
					const bool forced = renderFrame();
					report.Check(applied && presented && natural != before, name + ".natural-frame-shows-new-order");
					report.Check(forced && natural == latest, name + ".natural-equals-full-frame");
					DesktopBarInstance().barButtonSet.ApplyPanelLayout(custom, defaults);
					ran = true;
					return true;
				};
				report.Check(RunGoldenMainSceneForHost(true, false, 1.0, host) == S_OK && ran, name + ".fixture");
			}
		}

		void CheckPreviewDrawInput(Report& report)
		{
			using namespace Setting::ComponentEditor;
			ThemeStyleState theme;
			struct Restore
			{
				PanelLayoutValues layout = config.GetPanelLayout();
				bool animation = UiAnimationEnabled;
				~Restore() { config.ReplacePanelLayout(layout); UiAnimationEnabled = animation; SetThemeStyleSource(nullptr); }
			} restore;
			UiAnimationEnabled = false;
			SetThemeStyleSource(&theme);
			const auto check = [&](bool pass, const std::string& name, std::source_location where = std::source_location::current()) { report.Check(pass, "preview.draw." + name, {}, where); };
			const auto size = BarSizeMode::Large;
			const auto model = Reset(size);
			auto values = DefaultPanelValues();
			config.ReplacePanelLayout(values);
			BarButtonSetClass buttons{DesktopBarInstance()};
			buttons.PresetInitialization();
			buttons.RegisterBuiltInComponents();
			buttons.InitializeBarLayout();
			BarContentInstance preview;
			std::uint64_t revision = 1;
			preview.SetLayout(model, revision);
			preview.SetPanelLayout(values, revision);
			preview.SetToolMode(StateModeSelectEnum::IdtSelection);
			auto input = EraserPreviewInputs(size);
			input.drawPenContext = ReadPenWidthContext();
			Frame pixels;
			PreviewFrame frame;
			const auto paint = [&]
			{
				input.time += std::chrono::milliseconds(16);
				frame = preview.Advance(input);
				return PaintPreview(preview, frame, FrameTargetKind::PlainBitmap, 1000, 620, pixels);
			};
			PreviewPressInput<BarContentInstance, PreviewHit> pointer;
			const auto click = [&](const PreviewHit& hit)
			{
				if (hit.kind == PreviewHitKind::Empty) return false;
				const auto point = Center(hit.rect);
				const auto at = preview.HitTest(point);
				bool dirty = false;
				return pointer.Begin(preview, at, 0, DragPointerKind::Mouse, point, revision, 1)
					&& pointer.Release(preview, 0, point, at, at, true, revision, dirty);
			};
			const auto anchor = [&] { return DrawAnchor(preview, model); };
			const auto realBefore = GetStateModeSnapshot();
			const auto& realDraw = DesktopBarInstance().barState.drawAttributeBar;
			const auto pickerBefore = realDraw.colorPickerOpen.load();
			const auto realHelp = [&]
			{
				return std::array{realDraw.thicknessAnnotationPinned.load(), realDraw.thicknessAnnotationHover.load(),
					realDraw.thicknessOverflowPinned.load(), realDraw.thicknessOverflowHover.load()};
			};
			const auto helpBefore = realHelp();
			const auto configBefore = config.GetPanelLayout();
			if (!paint() || !click(anchor()) || preview.ToolMode() != StateModeSelectEnum::IdtPen
				|| preview.OpenPanel() != PreviewPanel::None || !paint()
				|| !click(anchor()) || preview.OpenPanel() != PreviewPanel::Draw || !paint())
			{
				check(false, "select-then-open");
				return;
			}
			check(click(anchor()) && preview.OpenPanel() == PreviewPanel::None && paint()
				&& click(anchor()) && preview.OpenPanel() == PreviewPanel::Draw && paint(), "toggle");
			const auto choose = [&](PanelListId list, std::string_view key)
			{
				return click(DrawItem(preview, values, list, key)) && paint();
			};
			// 小三角在预览中只可拖动排序：点击不展开粗细调节。
			check(choose(PanelListId::DrawThicknessBrush, "Adjust") && !PreviewTestAccess::DrawSliderOpen(preview), "adjust-click-inert");
			const auto paintedChange = [&](PanelListId list, std::string_view key)
			{
				const auto before = pixels.bytes;
				return choose(list, key) && before != pixels.bytes;
			};
			check(paintedChange(PanelListId::DrawColors, "Color1")
				&& paintedChange(PanelListId::DrawThicknessBrush, "Coarse"), "sandbox-color-and-width");
			// 调色盘入口可选中（以主题强调色作为自定义色显示），但不展开颜色选择。
			const auto wheelBefore = pixels.bytes;
			choose(PanelListId::DrawColors, "Custom");
			check(!pickerBefore && paint() && wheelBefore != pixels.bytes && !DesktopBarInstance().barState.drawAttributeBar.colorPickerOpen.load(),
				"color-wheel-selects-without-picker");
			check(choose(PanelListId::DrawPenTypes, "Highlighter")
				&& DrawItem(preview, PanelListId::DrawThicknessHighlighter, 3).kind == PreviewHitKind::PanelItem
				&& DrawItem(preview, PanelListId::DrawThicknessBrush, 0).kind == PreviewHitKind::Empty
				&& paintedChange(PanelListId::DrawThicknessHighlighter, "Fine"), "switch-to-highlighter");
			check(choose(PanelListId::DrawPenTypes, "Laser")
				&& DrawItem(preview, PanelListId::DrawThicknessLaser, 2).kind == PreviewHitKind::PanelItem
				&& DrawItem(preview, PanelListId::DrawThicknessLaser, 3).kind == PreviewHitKind::Empty
				&& DrawItem(preview, PanelListId::DrawThicknessHighlighter, 0).kind == PreviewHitKind::Empty
				&& paintedChange(PanelListId::DrawThicknessLaser, "Coarse"), "switch-to-laser");
			check(choose(PanelListId::DrawPenTypes, "HardPen")
				&& DrawItem(preview, PanelListId::DrawThicknessBrush, 3).kind == PreviewHitKind::PanelItem, "switch-to-hard-pen");
			// 预览不提供笔型展开菜单、粗细滑条与帮助浮窗：绘制面板没有非排序控件；
			// 选中可展开的硬笔时也不显示展开入口（三角与分割线的进度为 0）。
			input.drawPenContext.paintDevice = 1;
			input.drawPenContext.effectiveDpi = 1536;
			check(paint() && DrawExtension(preview, DrawItem(preview, values, PanelListId::DrawPenTypes, "HardPen")).kind == PreviewHitKind::Empty
				&& PreviewTestAccess::DrawExtensionProgress(preview) == 0.0
				&& std::none_of(preview.Geometry().panelItems.begin(), preview.Geometry().panelItems.end(),
					[](const PreviewHit& hit) { return hit.kind == PreviewHitKind::PanelControl; })
				&& PreviewTestAccess::DrawPanelDrawnBounds(preview).size() == 1, "draw-panel-has-no-controls");
			// 组件页预览展开面板底板与预览主栏默认填充相同（实栏为 95%）。
			check(std::abs(PreviewTestAccess::PanelSurfaceOpacities(preview)[0]
				- ThemeMaterial::DefaultResidentFillOpacity(GetThemeLightWeight())) < 1e-9, "draw-panel-surface-matches-bar");
			input.drawPenContext = ReadPenWidthContext();
			if (!paint()) { check(false, "restore-pen-context"); return; }
			check(realHelp() == helpBefore, "help-keeps-real-tooltip-state");
			const auto realAfter = GetStateModeSnapshot();
			const auto selectionSame = [](const auto& a, const auto& b)
			{
				return a.source == b.source && a.preset == b.preset && a.explicitDip == b.explicitDip;
			};
			const auto familySame = [&](const auto& a, const auto& b)
			{
				return a.width == b.width && a.color == b.color && selectionSame(a.widthSelection, b.widthSelection);
			};
			check(realBefore.StateModeSelect == realAfter.StateModeSelect && realBefore.Pen.ModeSelect == realAfter.Pen.ModeSelect
				&& realBefore.laserActive == realAfter.laserActive && familySame(realBefore.Pen.Brush1, realAfter.Pen.Brush1)
				&& familySame(realBefore.Pen.Highlighter1, realAfter.Pen.Highlighter1)
				&& familySame(realBefore.Pen.Laser, realAfter.Pen.Laser) && config.GetPanelLayout() == configBefore,
				"sandbox-keeps-real-preferences");

			std::optional<PanelLayoutValues> atPress;
			int writes = 0;
			const auto lift = [&](PanelListId list, std::size_t index)
			{
				atPress = buttons.ReadPanelLayout();
				const auto hit = DrawItem(preview, list, index);
				if (!atPress || !hit.panelItem) return false;
				const auto point = Center(hit.rect);
				bool dirty = false;
				return pointer.Begin(preview, hit, 0, DragPointerKind::Mouse, point, revision, 1)
					&& pointer.Update(preview, 0, {point.x + 12, point.y}, hit, true, true, dirty)
					&& pointer.PanelDragging() && paint();
			};
			const auto resolve = [&](D2D1_POINT_2F point, bool clipped = true)
			{
				std::optional<std::pair<D2D1_POINT_2F, D2D1_POINT_2F>> line;
				if (!pointer.PanelSource() || !atPress) return PanelDropTarget{};
				const auto drop = ResolvePanelFrameDrop(preview, *atPress, *pointer.PanelSource(),
					{point, frame.bounds, clipped ? frame.bounds : D2D1_RECT_F{}}, preview.HitTest(point), line);
				check(line.has_value() == (drop.action == DropAction::Insert), "insertion-marker");
				return drop;
			};
			const auto commit = [&](D2D1_POINT_2F point)
			{
				const auto* ref = pointer.PanelSource();
				if (!ref) return false;
				const auto result = CommitPanelDrop(pointer, preview, buttons, atPress, *ref, resolve(point), false,
					0, point, [&] { ++writes; });
				if (const auto accepted = buttons.ReadPanelLayout()) values = *accepted;
				return result;
			};
			const auto ghost = [&]
			{
				if (!pointer.PanelSource()) return false;
				FrameTarget target(preview.Renderer(), FrameTargetKind::PlainBitmap);
				if (FAILED(target.Ensure(Pipeline::GetDeviceEpoch(), 180, 140))) return false;
				auto* dc = target.DeviceContext();
				target.BeginFrame(dc, D2D1::RectF(0, 0, 180, 140));
				dc->SetTransform(D2D1::Matrix3x2F::Identity());
				const auto result = preview.DrawGhost(target, *pointer.PanelSource(), {90, 70}, {});
				target.FinishDrawCommands(dc);
				Frame ghostPixels;
				return SUCCEEDED(target.EndFrame(dc)) && SUCCEEDED(result)
					&& ReadBitmap(dc, target.TargetBitmap(), ghostPixels)
					&& ghostPixels.bytes[(70 * ghostPixels.width + 90) * 4 + 3] != 0;
			};

			const auto brush = PanelListId::DrawThicknessBrush;
			const auto colors = PanelListId::DrawColors;
			const auto pens = PanelListId::DrawPenTypes;
			const auto highlighter = PanelListId::DrawThicknessHighlighter;
			const auto laser = PanelListId::DrawThicknessLaser;
			if (!lift(brush, 0)) { check(false, "thickness-lift"); return; }
			const auto trash = TrashBounds(frame.bounds, preview.Geometry().body.bottom, 140, 36);
			const auto trashPoint = Center(trash);
			const auto colorPoint = Center(DrawItem(preview, colors, 0).rect);
			check(ghost() && resolve(colorPoint).action == DropAction::NotAllowed
				&& resolve({-1, -1}).action == DropAction::NotAllowed
				&& resolve(Center(preview.Geometry().body)).action == DropAction::NotAllowed
				&& resolve(Center(DrawItem(preview, brush, 1).rect), false).action == DropAction::NotAllowed
				&& resolve(trashPoint).action == DropAction::NotAllowed
				&& !pointer.HitsTrash({trashPoint, frame.bounds, frame.bounds}, trash)
				&& !commit(trashPoint) && writes == 0 && paint() && DrawItem(preview, brush, 0).panelItem,
				"cross-list-outside-trash-revert");

			for (const auto list : {colors, pens, brush, highlighter, laser})
			{
				if (list == highlighter && !choose(pens, "Highlighter")) { check(false, "activate-highlighter-list"); return; }
				if (list == laser && !choose(pens, "Laser")) { check(false, "activate-laser-list"); return; }
				const auto label = std::to_string(static_cast<int>(list));
				const auto initialWrites = writes;
				// 面板内没有互换：压在条目上按偏向哪侧插入。抓起首项后其余项收拢；
				// 单行/单列与行优先的颜色网格都在第 2 项后半插到其后（最终下标 2）。
				auto expected = values;
				const std::size_t probe = 2, finalIndex = 2;
				Move(expected[list], 0, finalIndex);
				if (!lift(list, 0)) { check(false, "lift-for-side-insert." + label); return; }
				const auto probeRect = DrawItem(preview, list, probe).rect;
				const auto over = list == pens ? D2D1::Point2F(Center(probeRect).x, probeRect.bottom - (probeRect.bottom - probeRect.top) / 4)
					: D2D1::Point2F(probeRect.right - (probeRect.right - probeRect.left) / 4, Center(probeRect).y);
				const auto other = list == colors ? pens : colors;
				check(resolve(Center(DrawItem(preview, other, 0).rect)).action == DropAction::NotAllowed, "cross-list." + label);
				check(ghost() && resolve(over).action == DropAction::Insert && commit(over) && paint()
					&& values == expected && writes == initialWrites + 1, "side-insert." + label);
				const auto toEnd = expected[list].front();
				expected[list].erase(expected[list].begin());
				expected[list].push_back(toEnd);
				if (!lift(list, 0)) { check(false, "lift-for-insert." + label); return; }
				const auto& gaps = preview.Geometry().panelGaps;
				const auto tail = std::find_if(gaps.begin(), gaps.end(), [&](const auto& gap)
					{ return gap.position == PanelItemRef{list, values[list].size()}; });
				const auto at = tail == gaps.end() ? D2D1_POINT_2F{} : GapPoint(*tail);
				check(tail != gaps.end() && resolve(at).action == DropAction::Insert && commit(at) && paint()
					&& values == expected && writes == initialWrites + 2, "insert." + label);
			}
			// 行优先颜色网格：行内插入，以及换行处（上行行尾、下行行首同一下标）。
			for (const std::size_t insertion : {3u, 4u, 7u})
			{
				auto expected = values;
				const auto first = expected[colors].front();
				expected[colors].erase(expected[colors].begin());
				expected[colors].insert(expected[colors].begin() + insertion - 1, first);
				if (!lift(colors, 0)) { check(false, "lift-for-color-grid-insert"); return; }
				const auto& gaps = preview.Geometry().panelGaps;
				const auto gap = std::find_if(gaps.begin(), gaps.end(),
					[&](const auto& entry) { return entry.position == PanelItemRef{colors, insertion}; });
				const auto at = gap == gaps.end() ? D2D1_POINT_2F{} : GapPoint(*gap);
				// 换行处的两条同下标线（下行行首、上行行尾）都应解析到该下标。
				bool everyLine = true;
				std::size_t lines = 0;
				for (const auto& entry : gaps)
					if (entry.position == PanelItemRef{colors, insertion})
					{
						++lines;
						everyLine &= resolve(GapPoint(entry)).gap == PanelItemRef{colors, insertion};
					}
				check(gap != gaps.end() && everyLine && lines == (insertion == 7 ? 2u : 1u)
					&& resolve(at).gap == PanelItemRef{colors, insertion}
					&& commit(at) && paint() && values == expected, "color-grid-interior-insert." + std::to_string(insertion));
			}
			if (!choose(pens, "SoftPen")) { check(false, "return-to-brush-list"); return; }
			// 抓起后其余项收拢、末端空出一格：悬停在空格远端也插到末尾，不必压在空格与上一项之间。
			for (const auto list : {pens, brush})
			{
				const auto label = std::to_string(static_cast<int>(list));
				const auto count = values[list].size();
				const auto moved = values[list].front();
				if (!lift(list, 0)) { check(false, "lift-for-tail-vacancy." + label); return; }
				const auto last = DrawItem(preview, list, count - 1).rect;
				const auto center = Center(last);
				// 槽距为 30 DIP 控件加 5 DIP 间距；空格中心在最后一项之后一个槽距，取其远端四分之一处。
				const float pitch = (list == pens ? last.bottom - last.top : last.right - last.left) * 35.f / 30.f;
				const auto vacancy = list == pens ? D2D1::Point2F(center.x, center.y + pitch * 1.25f)
					: D2D1::Point2F(center.x + pitch * 1.25f, center.y);
				check(ghost() && resolve(vacancy).gap == PanelItemRef{list, count} && commit(vacancy) && paint()
					&& values[list].back() == moved, "tail-vacancy-drop." + label);
			}
			const auto adjust = DrawItem(preview, values, brush, "Adjust");
			if (!adjust.panelItem || !lift(brush, adjust.panelItem->index)) { check(false, "lift-adjust"); return; }
			const auto& brushGaps = preview.Geometry().panelGaps;
			const auto start = std::find_if(brushGaps.begin(), brushGaps.end(),
				[&](const auto& gap) { return gap.position == PanelItemRef{brush, 0}; });
			const auto adjustDrop = start == brushGaps.end() ? D2D1_POINT_2F{} : GapPoint(*start);
			check(start != brushGaps.end() && ghost() && resolve(adjustDrop).action == DropAction::Insert
				&& commit(adjustDrop) && paint() && values[brush].front() == "Adjust", "move-adjust");

			// 列表语义同主栏预览：抓起即离开列表、其余项收拢；放下项直接在新槽加入，不从旧位置移过去。
			{
				const auto sameSlot = [](D2D1_RECT_F a, D2D1_RECT_F b)
				{
					return std::abs(a.left - b.left) < 0.5f && std::abs(a.top - b.top) < 0.5f;
				};
				const auto slot0 = DrawItem(preview, colors, 0).rect;
				const bool lifted = lift(colors, 0);
				check(lifted && sameSlot(DrawItem(preview, colors, 1).rect, slot0), "lift-collapses-list");
				UiAnimationEnabled = true;
				const auto& gaps = preview.Geometry().panelGaps;
				const auto tail = std::find_if(gaps.begin(), gaps.end(),
					[&](const auto& gap) { return gap.position == PanelItemRef{colors, values[colors].size()}; });
				const auto moved = values[colors].front();
				const bool committed = lifted && tail != gaps.end() && commit(GapPoint(*tail)) && paint();
				const auto last = values[colors].size() - 1;
				const auto joined = DrawItem(preview, colors, last).rect;
				for (int i = 0; i < 90 && frame.active; ++i) paint();
				check(committed && values[colors].back() == moved && sameSlot(joined, DrawItem(preview, colors, last).rect),
					"drop-joins-at-target");
				UiAnimationEnabled = false;
				paint();
			}

			// 相机固定：面板展开与收起时缩放、预览块与主栏位置逐帧不变（可用高度受限时也一样）。
			{
				UiAnimationEnabled = true;
				const auto fullHeight = input.height;
				input.height = 300;
				const bool closed = click(anchor()) && preview.OpenPanel() == PreviewPanel::None;
				for (int i = 0; closed && i < 120 && paint() && frame.active; ++i) {}
				const auto resting = frame;
				const auto restingBody = preview.Geometry().body;
				bool steady = closed;
				const auto same = [&]
				{
					const auto body = preview.Geometry().body;
					return frame.scale == resting.scale && frame.bounds.top == resting.bounds.top
						&& frame.bounds.bottom == resting.bounds.bottom && body.top == restingBody.top && body.left == restingBody.left;
				};
				const bool opened = closed && click(anchor()) && preview.OpenPanel() == PreviewPanel::Draw;
				for (int i = 0; opened && i < 120 && paint(); ++i) { steady &= same(); if (!frame.active) break; }
				const bool reclosed = opened && click(anchor()) && preview.OpenPanel() == PreviewPanel::None;
				for (int i = 0; reclosed && i < 120 && paint(); ++i) { steady &= same(); if (!frame.active) break; }
				report.Check(opened && reclosed && steady, "preview.draw.panel-keeps-camera",
					"scale=" + std::to_string(frame.scale) + " resting=" + std::to_string(resting.scale));
				UiAnimationEnabled = false;
				input.height = fullHeight;
				paint();
			}
			check(TestPanelLayoutWatcher(model), "external-layout-watcher-cancels-and-releases-capture");
		}

		void CheckPreviewGeometryInput(Report& report)
		{
			using namespace Setting::ComponentEditor;
			using draw3::shapes::PresetKind;
			struct Restore
			{
				PanelLayoutValues layout = config.GetPanelLayout();
				bool animation = UiAnimationEnabled;
				~Restore() { config.ReplacePanelLayout(layout); UiAnimationEnabled = animation; }
			} restore;
			UiAnimationEnabled = false;
			BarButtonSetClass buttons{DesktopBarInstance()};
			buttons.PresetInitialization();
			buttons.RegisterBuiltInComponents();
			buttons.InitializeBarLayout();
			constexpr auto tabs = PanelListId::GeometryPages, regular = PanelListId::GeometryRegular, solid = PanelListId::GeometrySolid;
			for (const auto size : {BarSizeMode::Large, BarSizeMode::Compact})
			{
				const bool compact = size == BarSizeMode::Compact;
				const std::string name = compact ? "preview.geometry.compact." : "preview.geometry.large.";
				const auto check = [&](bool ok, std::string suffix, std::source_location where = std::source_location::current()) { report.Check(ok, name + suffix, {}, where); };
				auto values = DefaultPanelValues();
				const auto current = buttons.ReadPanelLayout();
				if (!current || (*current != values
					&& buttons.ApplyPanelLayout(*current, values) != BarButtonSetClass::ApplyResult::Applied))
				{
					check(false, "initialize-panel-layout");
					continue;
				}
				auto model = Reset(size);
				BarContentInstance preview;
				constexpr std::uint64_t revision = 1;
				preview.SetLayout(model, revision);
				preview.SetPanelLayout(values, revision);
				PreviewPressInput<BarContentInstance, PreviewHit> pointer;
				auto input = EraserPreviewInputs(size);
				PreviewFrame frame;
				Frame pixels;
				const auto paint = [&]
				{
					input.time += std::chrono::milliseconds(16);
					frame = preview.Advance(input);
					return PaintPreview(preview, frame, FrameTargetKind::PlainBitmap, 1000, 620, pixels);
				};
				const auto click = [&](const PreviewHit& hit)
				{
					if (hit.kind == PreviewHitKind::Empty) return false;
					const auto point = Center(hit.rect);
					bool dirty = pointer.Begin(preview, hit, 0, DragPointerKind::Mouse, point, revision, 1);
					return pointer.Release(preview, 0, point, hit, hit, true, revision, dirty) && dirty;
				};
				const auto anchor = [&] { return GeometryAnchor(preview, model); };
				const auto control = [&](int item) { return GeometryControl(preview, item); };
				if (!paint() || !click(anchor()) || preview.OpenPanel() != PreviewPanel::None || !paint()
					|| preview.ToolMode() != StateModeSelectEnum::IdtShape || !click(anchor()) || !paint()
					|| preview.OpenPanel() != PreviewPanel::Geometry)
				{
					check(false, "select-and-open");
					continue;
				}
				check(click(anchor()) && preview.OpenPanel() == PreviewPanel::None && paint()
					&& click(anchor()) && paint(), "toggle");
				check(click(control(GeometryCloseButton)) && preview.OpenPanel() == PreviewPanel::None && paint()
					&& click(anchor()) && paint(), "close-control");
				const auto corner = [](const PreviewHit& hit)
				{
					return D2D1::Point2F(hit.rect.left + 0.25f, hit.rect.top + 0.25f);
				};
				const auto circle = DrawItem(preview, values, regular, "circle");
				const auto solidTab = control(GeometrySegmentBegin + 1);
				const auto close = control(GeometryCloseButton);
				const auto rounded = [&](const PreviewHit& hit)
				{
					const auto center = preview.HitTest(Center(hit.rect));
					return hit.kind != PreviewHitKind::Empty && center.kind == hit.kind
						&& center.panelControl == hit.panelControl
						&& preview.HitTest(corner(hit)).kind == PreviewHitKind::PanelSurface;
				};
				check(rounded(circle) && rounded(solidTab) && rounded(close), "rounded-button-tab-and-control-corners");
				const auto& hits = preview.Geometry().panelItems;
				const auto surface = std::find_if(hits.begin(), hits.end(),
					[](const auto& hit) { return hit.kind == PreviewHitKind::PanelSurface; });
				const auto outside = surface == hits.end() ? D2D1_POINT_2F{} : corner(*surface);
				check(surface != hits.end() && preview.HitTest(outside).kind == PreviewHitKind::Empty
					&& !preview.ShouldDismissPanelOnPress(true, corner(circle))
					&& pointer.DismissPanelOnPress(preview, false, true, false, true, {outside, frame.bounds, frame.bounds})
					&& preview.OpenPanel() == PreviewPanel::None && paint() && click(anchor()) && paint(), "rounded-surface-corner-dismisses");

				const auto before = GetStateModeVersionedSnapshot();
				const bool realPanelOpen = DesktopBarInstance().barState.geometryAttribute;
				const auto realSides = GeometryCarouselSidesForTest(DesktopBarInstance().geometryAttribute);
				const int polygonItem = GeometryItemForKey(regular, "regularPolygon");
				UiAnimationEnabled = true;
				bool armed = polygonItem >= 0;
				for (int i = 0; armed && !frame.panelDeadline && i < 64; ++i) armed = paint();
				bool advanced = false;
				if (armed && frame.panelDeadline)
				{
					const auto deadline = *frame.panelDeadline;
					input.time = deadline - std::chrono::milliseconds(32);
					advanced = paint() && frame.panelDeadline == deadline
						&& PreviewTestAccess::GeometryIcon(preview, polygonItem) == L"barShapePolygon3"
						&& paint() && frame.panelDeadline == deadline + GeometryCarouselInterval
						&& PreviewTestAccess::GeometryIcon(preview, polygonItem) == L"barShapePolygon4";
				}
				UiAnimationEnabled = false;
				const bool settled = paint() && !frame.panelDeadline;
				check(advanced && GeometryCarouselSidesForTest(DesktopBarInstance().geometryAttribute) == realSides
					&& GetStateModeVersionedSnapshot().revision == before.revision
					&& DesktopBarInstance().barState.geometryAttribute == realPanelOpen && settled,
					"preview-clock-advances-polygon-only");
				if (compact)
				{
					const auto item = DrawItem(preview, values, regular, "circle");
					input.pointer = corner(item);
					++input.pointerSerial;
					const bool cornerIgnored = paint() && !frame.hintDeadline && PreviewTestAccess::ShownHint(preview).empty();
					input.pointer = Center(item.rect);
					++input.pointerSerial;
					bool labelShown = false;
					if (paint() && frame.hintDeadline)
					{
						input.time = *frame.hintDeadline - std::chrono::milliseconds(16);
						labelShown = paint() && PreviewTestAccess::ShownHint(preview) == ShapeCategoryLabel(item.panelControl);
					}
					check(cornerIgnored && labelShown, "confirmed-rounded-hover-shows-category-label");
					input.pointer.reset();
					++input.pointerSerial;
					paint();
				}
				check(click(control(GeometrySegmentBegin + 1)) && paint()
					&& !DrawItem(preview, regular, 0).panelItem && DrawItem(preview, solid, 0).panelItem
					&& click(DrawItem(preview, values, solid, "prism")) && paint()
					&& control(GeometrySidesBegin + 1).kind == PreviewHitKind::Empty, "solid-tab-without-parameter-row");
				const bool changedPage = click(control(GeometrySegmentBegin + 2)) && paint() && !DrawItem(preview, solid, 0).panelItem;
				const auto placeholder = DrawItem(preview, PanelListId::GeometryCoordinateFunction, 0);
				// 同一点只在拖放命中中返回占位项，普通点击落在底板。
				const auto placeholderPoint = Center(placeholder.rect);
				const auto placeholderDrop = preview.HitTest(placeholderPoint, true);
				const auto placeholderClick = preview.HitTest(placeholderPoint);
				bool dirty = false;
				check(changedPage && placeholder.panelItem && placeholderDrop.panelItem == placeholder.panelItem
					&& placeholderClick.kind == PreviewHitKind::PanelSurface
					&& !pointer.Begin(preview, placeholderDrop, 0, DragPointerKind::Mouse, placeholderPoint, revision, 1)
					&& pointer.Release(preview, 0, placeholderPoint, placeholderClick, placeholderDrop, true, revision, dirty)
					&& paint() && PreviewTestAccess::GeometrySandbox(preview).preset == PresetKind::Prism, "placeholder-disabled");
				// 预览不显示参数行与样式行：圆形方式、填充、线型与粗细都没有命中。
				check(click(control(GeometrySegmentBegin)) && paint()
					&& click(DrawItem(preview, values, regular, "circle")) && paint()
					&& control(GeometryCircleBox).kind == PreviewHitKind::Empty
					&& control(GeometryStyleBegin).kind == PreviewHitKind::Empty
					&& control(GeometryPatternBegin).kind == PreviewHitKind::Empty
					&& control(GeometryThicknessBegin).kind == PreviewHitKind::Empty, "circle-without-style-rows");
				const auto sandbox = PreviewTestAccess::GeometrySandbox(preview);
				const auto after = GetStateModeVersionedSnapshot();
				check(sandbox.preset == PresetKind::Circle
					&& after.revision == before.revision && after.state.StateModeSelect == before.state.StateModeSelect
					&& GetShapeToolSpec(after.state) == GetShapeToolSpec(before.state)
					&& GetShapeStyle(after.state) == GetShapeStyle(before.state)
					&& DesktopBarInstance().barState.geometryAttribute == realPanelOpen
					&& after.state.Shape.pinnedPreset == before.state.Shape.pinnedPreset
					&& IsShapeToolPinned(after.state) == IsShapeToolPinned(before.state), "sandbox-does-not-change-real-state");

				std::optional<PanelLayoutValues> expectedAtPress;
				int writes = 0;
				const auto lift = [&](PanelListId list, std::size_t index)
				{
					const auto hit = DrawItem(preview, list, index);
					expectedAtPress = buttons.ReadPanelLayout();
					if (!hit.panelItem || !expectedAtPress) return false;
					const auto point = Center(hit.rect);
					bool dirty = pointer.Begin(preview, hit, 0, DragPointerKind::Mouse, point, revision, 1);
					return pointer.Update(preview, 0, {point.x + 12, point.y}, hit, true, true, dirty)
						&& pointer.PanelDragging() && paint();
				};
				const auto resolve = [&](D2D1_POINT_2F point, bool clipped = true)
				{
					std::optional<std::pair<D2D1_POINT_2F, D2D1_POINT_2F>> marker;
					if (!pointer.PanelSource() || !expectedAtPress) return PanelDropTarget{};
					const auto drop = ResolvePanelFrameDrop(preview, *expectedAtPress, *pointer.PanelSource(),
						{point, frame.bounds, clipped ? frame.bounds : D2D1_RECT_F{}}, preview.HitTest(point, true), marker);
					check(marker.has_value() == (drop.action == DropAction::Insert), "insertion-marker");
					return drop;
				};
				const auto commit = [&](D2D1_POINT_2F point)
				{
					if (!pointer.PanelSource()) return false;
					const auto source = *pointer.PanelSource();
					const auto drop = resolve(point);
					if (!CommitPanelDrop(pointer, preview, buttons, expectedAtPress, source, drop, compact, 0, point, [&] { ++writes; }))
						return false;
					const auto accepted = buttons.ReadPanelLayout();
					if (!accepted) return false;
					values = *accepted;
					return pointer.drag.Phase() == DragPhase::Idle && paint();
				};
				const auto ghost = [&]
				{
					const auto* source = pointer.PanelSource();
					if (!source) return false;
					FrameTarget target(preview.Renderer(), FrameTargetKind::PlainBitmap);
					if (FAILED(target.Ensure(Pipeline::GetDeviceEpoch(), 260, 150))) return false;
					auto* dc = target.DeviceContext();
					target.BeginFrame(dc, D2D1::RectF(0,0,260,150));
					dc->SetTransform(D2D1::Matrix3x2F::Identity());
					const auto hr = preview.DrawGhost(target, *source, {130,75}, {});
					target.FinishDrawCommands(dc);
					Frame readback;
					return SUCCEEDED(target.EndFrame(dc)) && SUCCEEDED(hr) && ReadBitmap(dc, target.TargetBitmap(), readback)
						&& readback.bytes[(75 * readback.width + 130) * 4 + 3] != 0;
				};

				if (!lift(regular, 0)) { check(false, "shape-lift"); continue; }
				const auto trash = TrashBounds(frame.bounds, preview.Geometry().body.bottom, 140, 36);
				const auto trashPoint = Center(trash);
				const auto tab = Center(control(GeometrySegmentBegin + 1).rect);
				check(ghost() && resolve(tab).action == DropAction::NotAllowed
					&& ResolvePanelDrop(values, {regular, 0}, false, false, {{solid, 1}}).action == DropAction::NotAllowed
					&& resolve({-1, -1}).action == DropAction::NotAllowed
					&& resolve(Center(preview.Geometry().body)).action == DropAction::NotAllowed
					&& resolve(Center(DrawItem(preview, regular, 1).rect), false).action == DropAction::NotAllowed
					&& resolve(trashPoint).action == DropAction::NotAllowed && !pointer.HitsTrash({trashPoint, frame.bounds, frame.bounds}, trash)
					&& !commit(trashPoint) && writes == 0 && paint() && DrawItem(preview, regular, 0).panelItem
					&& buttons.ReadPanelLayout() == values, "cross-page-tab-outside-and-trash-revert");

				for (const auto list : {tabs, regular, solid, PanelListId::GeometryCoordinateFunction})
				{
					const std::string key = list == tabs ? "tabs" : list == regular ? "regular" : list == solid ? "solid" : "coordinates";
					if (list == solid || list == PanelListId::GeometryCoordinateFunction)
					{
						const int tab = GeometrySegmentBegin + (list == solid ? 1 : 2);
						if (!click(control(tab)) || !paint()) { check(false, key + ".page"); break; }
					}
					if (!lift(list, 0)) { check(false, key + ".side-insert-lift"); break; }
					// 压在第 2 项后半：插到其后（无互换）。
					const auto probe = DrawItem(preview, list, 2).rect;
					const auto point = D2D1::Point2F(probe.right - (probe.right - probe.left) / 4, Center(probe).y);
					auto expected = values;
					Move(expected[list], 0, 2);
					const bool ghosted = ghost();
					const auto drop = resolve(point);
					const bool committed = drop.action == DropAction::Insert && commit(point);
					std::string order;
					for (const auto& entry : values[list]) order += entry + ",";
					report.Check(ghosted && committed && values == expected, "preview.geometry." + std::string(compact ? "compact." : "large.") + key + ".side-insert",
						"ghost=" + std::to_string(ghosted) + " action=" + std::to_string(static_cast<int>(drop.action))
							+ " gap=" + (drop.gap ? std::to_string(drop.gap->index) : std::string("-")) + " order=" + order);
					const std::size_t columns = compact ? 12 : 6;
					for (const std::size_t gapIndex : list == regular ? std::vector<std::size_t>{3, columns} : std::vector<std::size_t>{3})
					{
						if (!lift(list, 0)) { check(false, key + ".insert-lift"); break; }
						const auto& gaps = preview.Geometry().panelGaps;
						const auto gap = std::find_if(gaps.begin(), gaps.end(), [&](const auto& entry)
						{
							return entry.position == PanelItemRef{list, gapIndex};
						});
						auto moved = values;
						Move(moved[list], 0, gapIndex - 1);
						const auto at = gap == gaps.end() ? D2D1_POINT_2F{} : GapPoint(*gap);
						check(gap != gaps.end() && resolve(at).action == DropAction::Insert && commit(at)
							&& values == moved, key + ".insert." + std::to_string(gapIndex));
					}
				}
				{
					// 抓起后网格收拢，取消时在原槽加入。
					const auto list = PanelListId::GeometryCoordinateFunction;
					const auto slot0 = DrawItem(preview, list, 0).rect;
					const bool lifted = lift(list, 0);
					const auto shifted = DrawItem(preview, list, 1).rect;
					pointer.Cancel(preview);
					const auto restored = paint() ? DrawItem(preview, list, 0).rect : D2D1_RECT_F{};
					check(lifted && std::abs(shifted.left - slot0.left) < 0.5f && std::abs(shifted.top - slot0.top) < 0.5f
						&& std::abs(restored.left - slot0.left) < 0.5f && std::abs(restored.top - slot0.top) < 0.5f, "lift-collapses-and-cancel-returns");
				}
				{
					// 开启动画时放下：放下项第一帧就在新槽、从零缩放加入（同绘制/橡皮面板），不从末尾的隐藏槽移过去；其余项照常让位。
					const auto list = PanelListId::GeometryCoordinateFunction;
					UiAnimationEnabled = true;
					const bool lifted = lift(list, 0);
					// 等抓起后的收拢动画落定（动画中插入线不受理）。
					for (int i = 0; lifted && i < 120 && paint() && frame.active; ++i) {}
					const auto& gaps = preview.Geometry().panelGaps;
					const auto gap = std::find_if(gaps.begin(), gaps.end(),
						[&](const auto& entry) { return entry.position == PanelItemRef{list, 3}; });
					const auto moved = values[list].front();
					const bool committed = lifted && gap != gaps.end() && commit(GapPoint(*gap));
					const int item = committed ? GeometryItemForKey(list, values[list][2]) : -1;
					const auto first = item >= 0 ? PreviewTestAccess::GeometryItemBounds(preview, item) : D2D1_RECT_F{};
					const double firstScale = item >= 0 ? PreviewTestAccess::GeometryItemScale(preview, item) : 1.0;
					// 须每帧绘制成功且推进到静止，才拿稳定帧的位置比较。
					bool painted = committed;
					for (int i = 0; painted && i < 120 && frame.active; ++i) painted = paint();
					const auto settled = item >= 0 ? PreviewTestAccess::GeometryItemBounds(preview, item) : D2D1_RECT_F{};
					check(committed && painted && !frame.active && values[list][2] == moved && item >= 0 && first.right > first.left
						&& std::abs(first.left - settled.left) < 0.5f && std::abs(first.top - settled.top) < 0.5f
						&& firstScale > 0 && firstScale < 0.5 && std::abs(PreviewTestAccess::GeometryItemScale(preview, item) - 1.0) < 1e-6,
						"drop-joins-at-target");
					UiAnimationEnabled = false;
					paint();
				}
				check(writes == 10, "queue-once-per-accepted-drop");
				check(TestPanelLayoutWatcher(model, true), "external-layout-watcher-cancels");
				check(TestPanelLayoutWatcher(model, true, true), "external-size-watcher-cancels-without-commit");
			}
		}

		void CheckPreviewGeometryEnvelope(Report& report)
		{
			struct Restore
			{
				bool animation = UiAnimationEnabled;
				double rate = UiAnimationSpeedRate;
				~Restore() { UiAnimationEnabled = animation; UiAnimationSpeedRate = rate; }
			} restore;
			UiAnimationEnabled = true;
			UiAnimationSpeedRate = 1;
			const auto values = DefaultPanelValues();
			for (const auto size : {BarSizeMode::Large, BarSizeMode::Compact})
			{
				// 预览面板固定向上；相机固定，开合期间主栏、裁框与缩放逐帧不变。
				const std::string name = std::string("preview.geometry.envelope.")
					+ (size == BarSizeMode::Compact ? "compact." : "large.") + "above.";
				auto input = EraserPreviewInputs(size);
				input.height = 360;
				const auto model = Reset(size);
				BarContentInstance preview;
				preview.SetLayout(model, 1);
				preview.SetPanelLayout(values, 1);
				preview.SetToolMode(StateModeSelectEnum::IdtShape);
				PreviewFrame frame;
				Frame pixels;
				const auto paint = [&](int millis = 16)
				{
					input.time += std::chrono::milliseconds(millis);
					frame = preview.Advance(input);
					return PaintPreview(preview, frame, FrameTargetKind::PlainBitmap, 1000, 360, pixels);
				};
				if (!paint()) { report.Check(false, name + "ready"); continue; }
				const auto rectWithin = [](D2D1_RECT_F a, D2D1_RECT_F b, float tolerance)
				{
					return std::abs(a.left - b.left) <= tolerance && std::abs(a.top - b.top) <= tolerance
						&& std::abs(a.right - b.right) <= tolerance && std::abs(a.bottom - b.bottom) <= tolerance;
				};
				for (bool opening : {true, false})
				{
					const auto suffix = opening ? "open" : "close";
					const auto old = PreviewTestAccess::GeometryDrawnBounds(preview);
					const auto body = preview.Geometry().body;
					const auto bounds = frame.bounds;
					const auto scale = frame.scale;
					bool continuous = preview.Activate(GeometryAnchor(preview, model)) && paint(0)
						&& rectWithin(body, preview.Geometry().body, .01f) && rectWithin(bounds, frame.bounds, .01f)
						&& std::abs(scale - frame.scale) < .0001;
					const auto sameTime = PreviewTestAccess::GeometryDrawnBounds(preview);
					// 同一时间点允许面板在锚点处以紧凑态出现，收起时同一时间点不能跳变。
					if (!opening)
						continuous &= old.has_value() == sameTime.has_value() && (!old || (sameTime && rectWithin(*old, *sameTime, .01f)));
					bool fits = true;
					int visible = 0;
					auto previous = preview.Geometry().body;
					for (int i = 0; i < 64 && fits; ++i)
					{
						fits = paint();
						const auto drawn = PreviewTestAccess::GeometryDrawnBounds(preview);
						if (drawn)
						{
							++visible;
							fits &= drawn->left >= -.01f && drawn->top >= -.01f
								&& drawn->right <= frame.bounds.right + .01f && drawn->bottom <= frame.bounds.bottom + .01f;
						}
						continuous &= rectWithin(previous, preview.Geometry().body, .01f)
							&& rectWithin(bounds, frame.bounds, .01f) && std::abs(scale - frame.scale) < .0001;
						previous = preview.Geometry().body;
					}
					report.Check(continuous && fits && visible > 1 && PreviewTestAccess::GeometryDrawnBounds(preview).has_value() == opening,
						name + suffix, "continuous=" + std::to_string(continuous) + " fits=" + std::to_string(fits)
							+ " visible=" + std::to_string(visible));
				}
			}
		}

		void CheckPreviewEraserInput(Report& report)
		{
			using namespace Setting::ComponentEditor;
			using namespace Inkeys::Drawing::Draw3::SpeedEraser;
			const bool animate = UiAnimationEnabled;
			struct RestoreAnimation { bool animate; ~RestoreAnimation() { UiAnimationEnabled = animate; } } restore{animate};
			UiAnimationEnabled = false;
			struct RestorePanelLayout
			{
				PanelLayoutValues original = config.GetPanelLayout();
				~RestorePanelLayout() { config.ReplacePanelLayout(original); }
			} restoreLayout;
			BarButtonSetClass buttons{DesktopBarInstance()};
			buttons.PresetInitialization();
			buttons.RegisterBuiltInComponents();
			buttons.InitializeBarLayout();
			for (const auto size : {BarSizeMode::Large, BarSizeMode::Compact})
			{
				const bool compact = size == BarSizeMode::Compact;
				const std::string name = compact ? "preview.eraser.compact." : "preview.eraser.large.";
				const auto check = [&](bool ok, const char* scenario, std::source_location where = std::source_location::current()) { report.Check(ok, name + scenario, {}, where); };
				auto values = DefaultPanelValues();
				if (compact) values[PanelListId::EraserActions] = {"Automatic","Clear","Palm"};
				const auto current = buttons.ReadPanelLayout();
				if (!current || (*current != values
					&& buttons.ApplyPanelLayout(*current, values) != BarButtonSetClass::ApplyResult::Applied))
				{
					check(false, "initialize-panel-layout");
					continue;
				}
				auto model = Reset(size);
				BarContentInstance preview;
				std::uint64_t revision = 1;
				preview.SetLayout(model, revision);
				preview.SetPanelLayout(values, revision);
				auto input = EraserPreviewInputs(size);
				Frame pixels;
				PreviewFrame frame;
				const auto paint = [&](bool failEndDraw = false)
				{
					input.time += std::chrono::milliseconds(16);
					frame = preview.Advance(input);
					return PaintPreview(preview, frame, FrameTargetKind::ExternalContext, 1000, 620, pixels, 0, failEndDraw);
				};
				PreviewPressInput<BarContentInstance, PreviewHit> pointer;
				const auto click = [&](const PreviewHit& hit, DragPointerKind kind = DragPointerKind::Mouse)
				{
					if (hit.kind == PreviewHitKind::Empty) return false;
					const auto point = Center(hit.rect);
					const auto at = preview.HitTest(point);
					bool dirty = false;
					pointer.Begin(preview, at, 0, kind, point, revision, 1);
					pointer.Release(preview, 0, point, at, at, true, revision, dirty);
					return dirty;
				};
				if (!paint()) { check(false, "ready"); continue; }
				check(click(EraserAnchor(preview, model)) && preview.OpenPanel() == PreviewPanel::None && paint()
					&& preview.ToolMode() == StateModeSelectEnum::IdtEraser, "select-first");
				check(click(EraserAnchor(preview, model)) && preview.OpenPanel() == PreviewPanel::Eraser && paint(), "open-second");
				check(click(EraserAnchor(preview, model)) && preview.OpenPanel() == PreviewPanel::None && paint(), "toggle-close");
				const D2D1_POINT_2F blank{1,1};
				const auto dismiss = [&](D2D1_POINT_2F point, bool left, bool right, bool blocked = false, bool clipped = true)
				{
					return pointer.DismissPanelOnPress(preview, blocked, left, right, true,
						{point, frame.bounds, clipped ? frame.bounds : D2D1_RECT_F{}});
				};
				for (const auto kind : {DragPointerKind::Touch, DragPointerKind::Pen})
				{
					input.mouse = false;
					const bool opened = click(EraserAnchor(preview, model), kind);
					// 触摸和笔按下与鼠标共用宿主收起入口，失败呈现时不使用旧命中。
					check(opened && paint(true) && !preview.Geometry().frameId
						&& !dismiss(blank, true, false)
						&& preview.OpenPanel() == PreviewPanel::Eraser, "failed-presentation-keeps-open");
					check(paint() && EraserControl(preview, 1).kind == PreviewHitKind::PanelItem
						&& !dismiss(Center(EraserControl(preview, 1).rect), true, false)
						&& !dismiss(Center(EraserAnchor(preview, model).rect), true, false)
						&& !dismiss(blank, true, false, false, false)
						&& !dismiss(blank, true, false, true)
						&& !dismiss(blank, false, false), "non-dismissal-hits");
					check(dismiss(blank, kind == DragPointerKind::Touch, kind == DragPointerKind::Pen)
						&& preview.OpenPanel() == PreviewPanel::None && paint(),
						kind == DragPointerKind::Touch ? "touch-outside-dismiss" : "pen-outside-dismiss");
				}
				input.mouse = true;
				check(click(EraserAnchor(preview, model)) && paint(), "reopen");

				const auto preferences = EraserPreferencesSnapshot();
				const bool palm = PalmEraserPreferencesSnapshot().enabled;
				const auto mode = GetStateModeSnapshot().StateModeSelect;
				const auto clearCount = Inkeys::Drawing::Draw3::ProductRuntimeSnapshot().clearCommandCount;
				const auto differentSize = EraserControl(preview, 1);
				check(click(differentSize) && paint() && click(EraserControl(preview, 4)) && paint()
					&& click(EraserControl(preview, 10)) && paint(), "sandbox-selection");
				const auto clearHit = EraserControl(preview, 0);
				if (compact)
					check(clearHit.kind == PreviewHitKind::Empty
						&& !preview.LiftPanelItem({PanelListId::EraserActions,1}, revision), "clear-hidden");
				else
				{
					const auto point = Center(clearHit.rect);
					const auto resting = pixels;
					const bool pressed = clearHit.kind == PreviewHitKind::PanelItem
						&& pointer.Begin(preview, clearHit, 0, DragPointerKind::Mouse, point, revision, 1);
					bool paintedPressed = paint();
					for (int i = 0; i < 40 && paintedPressed && frame.active; ++i)
						paintedPressed = paint();
					paintedPressed = paintedPressed && !frame.active && pixels.bytes != resting.bytes;
					bool dirty = false; // 已提交按压帧，固定指针松手时只靠释放路径唤醒重绘。
					const auto hit = preview.HitTest(point);
					const bool released = pointer.Release(preview, 0, point, hit, hit, true, revision, dirty);
					check(pressed && paintedPressed && released && dirty && paint() && pixels.bytes == resting.bytes
						&& preview.OpenPanel() == PreviewPanel::Eraser, "clear-release-repaints-without-action");
				}
				// 小箭头并入自动粗细的抓起区，预览不提供灵敏度菜单。
				const auto automaticRect = EraserControl(preview, 4).rect;
				const auto arrowHit = preview.HitTest({automaticRect.right - 2, Center(automaticRect).y});
				check(EraserControl(preview, 5).kind == PreviewHitKind::Empty && arrowHit.kind == PreviewHitKind::PanelItem
					&& arrowHit.panelControl == 4 && EraserControl(preview, 8).kind == PreviewHitKind::Empty, "automatic-arrow-inert");
				const auto after = EraserPreferencesSnapshot();
				check(after.baseSize == preferences.baseSize && after.sensitivity == preferences.sensitivity
					&& GetAutomaticState(after) == GetAutomaticState(preferences)
					&& PalmEraserPreferencesSnapshot().enabled == palm && GetStateModeSnapshot().StateModeSelect == mode
					&& Inkeys::Drawing::Draw3::ProductRuntimeSnapshot().clearCommandCount == clearCount, "product-state-isolated");

				std::optional<PanelLayoutValues> expectedAtPress;
				const auto dropAt = [&](D2D1_POINT_2F point, bool clipped = true)
				{
					const auto* source = pointer.PanelSource();
					if (!source || !expectedAtPress) return PanelDropTarget{};
					std::optional<std::pair<D2D1_POINT_2F, D2D1_POINT_2F>> line;
					const auto drop = ResolvePanelFrameDrop(preview, *expectedAtPress, *source,
						{point, frame.bounds, clipped ? frame.bounds : D2D1_RECT_F{}}, preview.HitTest(point), line);
					check(line.has_value() == (drop.action == DropAction::Insert), "drop-insertion-marker");
					return drop;
				};
				const auto lift = [&](int item)
				{
					const auto hit = EraserControl(preview, item);
					if (!hit.panelItem) return std::optional<PanelItemRef>{};
					const auto point = Center(hit.rect);
					bool dirty = false;
					expectedAtPress = buttons.ReadPanelLayout();
					pointer.Begin(preview, hit, 0, DragPointerKind::Mouse, point, revision, 1);
					if (!pointer.Update(preview, 0, {point.x + 12, point.y}, hit, true, true, dirty)
						|| pointer.drag.Phase() != DragPhase::Dragging || !paint())
					{
						pointer.Cancel(preview);
						preview.CancelLift();
						return std::optional<PanelItemRef>{};
					}
					return hit.panelItem;
				};
				const auto paintGhost = [&](PanelItemRef source)
				{
					FrameTarget target(preview.Renderer(), FrameTargetKind::PlainBitmap);
					if (FAILED(target.Ensure(Pipeline::GetDeviceEpoch(), 180, 140))) return false;
					auto* dc = target.DeviceContext();
					target.BeginFrame(dc, D2D1::RectF(0,0,180,140));
					dc->SetTransform(D2D1::Matrix3x2F::Identity());
					const auto drawn = preview.DrawGhost(target, source, {90,70}, {});
					target.FinishDrawCommands(dc);
					const auto ended = target.EndFrame(dc);
					Frame ghost;
					return SUCCEEDED(drawn) && SUCCEEDED(ended) && ReadBitmap(dc, target.TargetBitmap(), ghost)
						&& ghost.bytes[(70 * ghost.width + 90) * 4 + 3] != 0;
				};
				int queuedWrites = 0;
				const auto queueWrite = [&] { ++queuedWrites; };
				const auto commit = [&](PanelItemRef source, D2D1_POINT_2F point)
				{
					const auto drop = dropAt(point);
					if (!CommitPanelDrop(pointer, preview, buttons, expectedAtPress, source, drop, compact, 0, point, queueWrite))
						return false;
					const auto accepted = buttons.ReadPanelLayout();
					if (!accepted) return false;
					values = *accepted;
					return pointer.drag.Phase() == DragPhase::Idle && paint();
				};
				auto source = lift(1);
				if (!source) { check(false, "sizes-lift"); continue; }
				check(paintGhost(*source), "size-ghost");
				const auto large = Center(EraserControl(preview, 3).rect);
				const auto palmPoint = Center(EraserControl(preview, 10).rect);
				check(dropAt(palmPoint).action == DropAction::NotAllowed, "cross-list");
				const auto bodyPoint = Center(preview.Geometry().body);
				const auto capsule = TrashBounds(frame.bounds, preview.Geometry().body.bottom, 140, 36);
				const PreviewPointerLocation trashLocation{Center(capsule), frame.bounds, frame.bounds};
				check(dropAt({-1,-1}).action == DropAction::NotAllowed
					&& dropAt(large).action == DropAction::Insert
					&& dropAt(large, false).action == DropAction::NotAllowed
					&& dropAt(bodyPoint).action == DropAction::NotAllowed
					&& dropAt(trashLocation.point).action == DropAction::NotAllowed, "outside-clipped-and-trash");
				check(pointer.PanelDragging() && !pointer.HitsTrash(trashLocation, capsule), "panel-drag-suppresses-trash");
				check(!commit(*source, trashLocation.point) && queuedWrites == 0
					&& pointer.drag.Phase() == DragPhase::Idle && paint()
					&& EraserControl(preview, 1).panelItem == source, "invalid-drop-reverts");
				pointer.drag.BeginDragging(0, DragPointerKind::Mouse, trashLocation.point, {revision});
				check(pointer.HitsTrash(trashLocation, capsule)
					&& !pointer.HitsTrash({trashLocation.point, frame.bounds, {}}, capsule), "library-trash-respects-clip");
				pointer.Cancel(preview);

				source = lift(1);
				if (!source) { check(false, "sizes-relift"); continue; }
				// 压在大号后半：插到组尾（无互换）。
				const auto largeRect = EraserControl(preview, 3).rect;
				const auto sidePoint = D2D1::Point2F(largeRect.right - (largeRect.right - largeRect.left) / 4, Center(largeRect).y);
				check(dropAt(sidePoint).action == DropAction::Insert && commit(*source, sidePoint) && queuedWrites == 1
					&& values[PanelListId::EraserSizes] == PanelList{"Medium","Large","Small"}
					&& EraserControl(preview, 1).panelItem == PanelItemRef{PanelListId::EraserSizes,2}, "applied-side-insert-queues-once");

				const auto fixed = preview.HitTest(Center(PreviewTestAccess::EraserFixedDividerBounds(preview)));
				check(fixed.kind == PreviewHitKind::PanelSurface && !fixed.panelItem, "fixed-divider-not-liftable");

				source = lift(10);
				if (!source) { check(false, "actions-lift"); continue; }
				const auto& gaps = preview.Geometry().panelGaps;
				// 手掌在末尾：大尺寸插到清空与自动之间，小尺寸（清空隐藏）插到组首。
				const std::size_t insertIndex = compact ? 0 : 1;
				const auto innerGap = std::find_if(gaps.begin(), gaps.end(), [&](const auto& gap)
					{ return gap.position == PanelItemRef{PanelListId::EraserActions,insertIndex}; });
				const auto insertPoint = innerGap == gaps.end() ? D2D1_POINT_2F{} : GapPoint(*innerGap);
				check(dropAt(insertPoint).action == DropAction::Insert && commit(*source, insertPoint)
					&& queuedWrites == 2, "insert");
				if (compact)
					check(values[PanelListId::EraserActions] == PanelList{"Palm","Clear","Automatic"}
						&& EraserControl(preview, 0).kind == PreviewHitKind::Empty, "preserve-hidden-clear-slot");
				else
					check(values[PanelListId::EraserActions] == PanelList{"Clear","Palm","Automatic"}, "persist-action-order");

				source = lift(3);
				if (!source) { check(false, "stale-drop-lift"); continue; }
				const auto stalePoint = Center(EraserControl(preview, 1).rect);
				const auto staleDrop = dropAt(stalePoint);
				// 放下前只更新另一列表，让已按下的快照过期，同时保持落点有效。
				auto concurrent = values;
				std::swap(concurrent[PanelListId::DrawColors][0], concurrent[PanelListId::DrawColors][1]);
				check(expectedAtPress && staleDrop.action == DropAction::Insert
					&& buttons.ApplyPanelLayout(*expectedAtPress, concurrent) == BarButtonSetClass::ApplyResult::Applied
					&& !CommitPanelDrop(pointer, preview, buttons, expectedAtPress, *source, staleDrop, compact, 0, stalePoint, queueWrite)
					&& queuedWrites == 2 && buttons.ReadPanelLayout() == concurrent
					&& pointer.drag.Phase() == DragPhase::Idle && paint()
					&& EraserControl(preview, 3).panelItem == source, "stale-drop-reverts-without-write");
				values = concurrent;

				source = lift(3);
				if (!source) { check(false, "external-change-lift"); continue; }
				auto external = values;
				std::swap(external[PanelListId::EraserSizes][0], external[PanelListId::EraserSizes][1]);
				preview.SetPanelLayout(external, ++revision);
				preview.PlacePanelItem(values, *source, false, revision - 1);
				pointer.Cancel(preview);
				const auto& externalSizes = external[PanelListId::EraserSizes];
				const auto largeIndex = static_cast<std::size_t>(std::find(externalSizes.begin(), externalSizes.end(), "Large") - externalSizes.begin());
				check(paint() && EraserControl(preview, 3).panelItem == PanelItemRef{PanelListId::EraserSizes,largeIndex},
					"external-change-cancels");

				source = lift(3);
				if (!source) { check(false, "main-layout-change-lift"); continue; }
				// 布局重建时只调用实例入口，验证实例自行放回正在抓起的面板项。
				model[Segment::B1].push_back({BarComponentId::Explorer});
				preview.SetLayout(model, ++revision);
				check(paint() && EraserControl(preview, 3).panelItem == source, "main-layout-change-cancels-panel-lift");
				pointer.Cancel(preview);

				if (!compact)
				{
					// 大尺寸清空可在本列表内放下：原位可放，插到组尾后保存。
					source = lift(0);
					check(source && source->list == PanelListId::EraserActions, "clear-liftable");
					if (source)
					{
						const auto& gaps = preview.Geometry().panelGaps;
						const auto at = [&](std::size_t index)
						{
							const auto gap = std::find_if(gaps.begin(), gaps.end(),
								[&](const auto& entry) { return entry.position == PanelItemRef{PanelListId::EraserActions, index}; });
							return gap == gaps.end() ? std::optional<D2D1_POINT_2F>{} : GapPoint(*gap);
						};
						// 原位：清空抓起后本组最左一条插入线（收拢后的原槽）。
						std::optional<D2D1_POINT_2F> home;
						for (const auto& gap : gaps)
							if (gap.position.list == PanelListId::EraserActions && (!home || gap.start.x < home->x)) home = GapPoint(gap);
						const auto tail = at(values[PanelListId::EraserActions].size());
						const auto writesBefore = queuedWrites;
						check(home && dropAt(*home).action == DropAction::Insert, "clear-drop-home-allowed");
						check(tail && dropAt(*tail).action == DropAction::Insert && commit(*source, *tail)
							&& queuedWrites == writesBefore + 1 && values[PanelListId::EraserActions].back() == "Clear", "clear-insert-tail");
					}
				}

				const auto anchor = EraserAnchor(preview, model).position;
				check(anchor && preview.Lift(*anchor, revision) && preview.OpenPanel() == PreviewPanel::None,
					"lift-anchor-closes-panel");
				preview.CancelLift();
				check(paint() && click(EraserAnchor(preview, model)) && paint(), "reopen-after-anchor-lift");
				const auto removed = EraserAnchor(preview, model).position;
				if (removed)
				{
					auto next = model;
					auto& entries = next[removed->segment];
					entries.erase(entries.begin() + removed->index);
					preview.SetLayout(next, ++revision);
				}
				check(removed && paint() && preview.OpenPanel() == PreviewPanel::None, "remove-anchor-closes-panel");
			}
		}

		// 把预览读回的像素（预乘 BGRA）叠到不透明底色上存成 PNG，供人工核对外观。
		bool SaveOpaquePng(const std::filesystem::path& path, const Frame& frame, unsigned backdrop)
		{
			if (!frame.Valid()) return false;
			auto opaque = frame.bytes;
			for (size_t i = 0; i < opaque.size(); i += 4)
			{
				const unsigned rest = 255u - opaque[i + 3];
				for (size_t channel = 0; channel < 3; ++channel)
					opaque[i + channel] = static_cast<BYTE>((std::min)(255u, opaque[i + channel] + (backdrop * rest + 127u) / 255u));
				opaque[i + 3] = 255;
			}
			std::error_code ignored;
			std::filesystem::create_directories(path.parent_path(), ignored);
			ComPtr<IWICImagingFactory> factory; ComPtr<IWICStream> stream; ComPtr<IWICBitmapEncoder> encoder;
			ComPtr<IWICBitmapFrameEncode> encoded; ComPtr<IPropertyBag2> options;
			HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
			if (SUCCEEDED(hr)) hr = factory->CreateStream(&stream);
			if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
			if (SUCCEEDED(hr)) hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
			if (SUCCEEDED(hr)) hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
			if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&encoded, &options);
			if (SUCCEEDED(hr)) hr = encoded->Initialize(options.Get());
			if (SUCCEEDED(hr)) hr = encoded->SetSize(frame.width, frame.height);
			WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
			if (SUCCEEDED(hr)) hr = encoded->SetPixelFormat(&format);
			if (SUCCEEDED(hr)) hr = encoded->WritePixels(frame.height, frame.width * 4, static_cast<UINT>(opaque.size()), opaque.data());
			if (SUCCEEDED(hr)) hr = encoded->Commit();
			if (SUCCEEDED(hr)) hr = encoder->Commit();
			return SUCCEEDED(hr);
		}

		// 未知按钮：布局里有条目、却没有注册项的扩展组件（插件停用、卸载、没加载或出错）。
		// 组件页预览给它画占位按钮，可以移动、收进 More、隐藏与删除；真实主栏不渲染它。
		// 注册项出现后占位换成真按钮、位置不变，注销后又变回占位。
		void CheckPreviewUnknownButtons(Report& report)
		{
			using namespace Inkeys::Plugin;
			const auto check = [&](bool ok, const char* scenario, std::source_location where = std::source_location::current()) { report.Check(ok, std::string("preview.unknown.") + scenario, {}, where); };
			const bool animate = UiAnimationEnabled;
			struct RestoreAnimation { bool animate; ~RestoreAnimation() { UiAnimationEnabled = animate; } } restore{animate};
			UiAnimationEnabled = false;
			static constexpr char pluginId[] = "selftest.gone";
			const std::string unknownId = "selftest.gone.button";
			struct Cleanup { ~Cleanup() { (void)GlobalBarCatalog().RemovePlugin(pluginId); } } cleanup;
			// 真实主栏从配置装载布局：只改内存里的配置，结束时还原。
			struct RestoreLayout
			{
				BarLayoutConfigValues original = config.GetBarLayout();
				~RestoreLayout() { (void)config.ReplaceBarLayout(original, false); }
			} restoreLayout;

			auto model = Reset(BarSizeMode::Large);
			model[Segment::B1] = { { BarComponentId::Explorer }, { unknownId }, { BarComponentId::Control } };
			(void)config.ReplaceBarLayout(ToConfig(model), false);
			BarButtonSetClass real{DesktopBarInstance()};
			real.PresetInitialization();
			real.RegisterBuiltInComponents();
			const auto realComponents = [&]
			{
				(void)real.SyncPluginComponents();
				real.Load();
				std::vector<std::string> ids;
				for (const auto& button : real.buttonList.Snapshot())
					if (button && IsExtensionBarButtonId(button->id)) ids.push_back(button->id);
				return ids;
			};
			const std::vector<std::string> withoutUnknown{ BarComponentId::Explorer, BarComponentId::Control };
			const std::vector<std::string> withUnknown{ BarComponentId::Explorer, unknownId, BarComponentId::Control };
			check(realComponents() == withoutUnknown, "real-bar-skips-unregistered-entry");

			BarContentInstance preview;
			std::uint64_t revision = 1;
			preview.SetLayout(model, revision);
			auto input = EraserPreviewInputs(BarSizeMode::Large);
			Frame pixels;
			PreviewFrame frame;
			const auto paint = [&]
			{
				input.time += std::chrono::milliseconds(16);
				frame = preview.Advance(input);
				return PaintPreview(preview, frame, FrameTargetKind::PlainBitmap, 1000, 620, pixels);
			};
			const auto hitOf = [&](const std::string& id)
			{
				for (const auto& hit : preview.Geometry().items)
					if (hit.kind == PreviewHitKind::Item && hit.position
						&& model[hit.position->segment][hit.position->index].Id == id) return hit;
				return PreviewHit{};
			};
			const auto sameRect = [](const D2D1_RECT_F& a, const D2D1_RECT_F& b)
			{
				return std::abs(a.left - b.left) < 0.01f && std::abs(a.top - b.top) < 0.01f
					&& std::abs(a.right - b.right) < 0.01f && std::abs(a.bottom - b.bottom) < 0.01f;
			};
			const auto isPlaceholder = [&](Position position)
			{
				const auto sample = PreviewTestAccess::SampleItem(preview, position);
				return sample && sample->label == IW(I18nKey.UI.Bar.Components.UnknownLabel)
					&& sample->state == WidgetState::Disable && sample->icon;
			};
			const auto catalog = [&] { return PreviewTestAccess::Owner(preview).barButtonSet.GetLayoutCatalog(); };

			if (!paint()) { check(false, "ready"); return; }
			const Position home{ Segment::B1, 1 };
			const auto placeholder = hitOf(unknownId);
			const auto explorer = hitOf(BarComponentId::Explorer), control = hitOf(BarComponentId::Control);
			check(placeholder.kind == PreviewHitKind::Item && placeholder.position && placeholder.position->segment == Segment::B1
				&& placeholder.position->index == 1 && placeholder.rect.right > placeholder.rect.left, "placeholder-has-a-slot");
			check(isPlaceholder(home) && !catalog().contains(unknownId), "placeholder-shows-unknown-label-and-icon");
			// 占位按钮夹在两侧组件之间，尺寸与它们相同（按布局条目的位置与尺寸）。
			check(explorer.kind == PreviewHitKind::Item && control.kind == PreviewHitKind::Item
				&& std::abs((placeholder.rect.right - placeholder.rect.left) - (explorer.rect.right - explorer.rect.left)) < 0.01f
				&& (std::min)(explorer.rect.left, control.rect.left) < placeholder.rect.left
				&& placeholder.rect.left < (std::max)(explorer.rect.left, control.rect.left), "placeholder-sits-between-neighbours");
			const auto shots = std::filesystem::temp_directory_path() / L"inkeys-codex" / L"plugin" / L"shots";
			check(SaveOpaquePng(shots / L"preview-unknown-button.png", pixels, 0xE8), "screenshot");

			// 大尺寸档也给提示：未知组件加完整 ID。
			{
				std::wstring wideId(unknownId.begin(), unknownId.end());
				const std::wstring format = IW(I18nKey.SettingsUI.Component.UnknownHint);
				const std::wstring expected = std::vformat(format, std::make_wformat_args(wideId));
				input.pointer = Center(placeholder.rect);
				++input.pointerSerial;
				bool shown = paint();
				input.time += std::chrono::seconds(1);
				shown = shown && paint() && PreviewTestAccess::ShownHint(preview) == expected;
				input.pointer = Center(explorer.rect);
				++input.pointerSerial;
				input.time += std::chrono::seconds(1);
				const bool builtinSilent = paint() && paint() && PreviewTestAccess::ShownHint(preview).empty();
				input.pointer.reset();
				++input.pointerSerial;
				check(shown && builtinSilent && paint(), "hover-hint-names-the-unknown-id-only");
			}

			// 注册同一个 ID：占位换成真按钮，位置不变；真实主栏也在同一位置出现。
			BarRegistration registration;
			registration.pluginId = pluginId;
			registration.localId = "button";
			registration.title = L"回来的组件";
			registration.label = L"回来";
			registration.icon.kind = BarIconKind::Svg;
			registration.icon.svg = std::make_shared<const std::string>(
				R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none"><path fill-rule="evenodd" fill="rgba(10,0,7,0)" d="M3 3h18v18H3Z"/></svg>)svg");
			check(GlobalBarCatalog().Register(registration) == BarCatalogResult::Ok && paint(), "register-same-id");
			{
				const auto sample = PreviewTestAccess::SampleItem(preview, home);
				const auto hit = hitOf(unknownId);
				check(sample && sample->label == L"回来" && sample->state == WidgetState::None && sample->icon
					&& hit.kind == PreviewHitKind::Item && sameRect(hit.rect, placeholder.rect) && catalog().contains(unknownId),
					"registered-entry-becomes-the-real-button-in-place");
				check(realComponents() == withUnknown, "real-bar-shows-it-once-registered");
			}
			// 注销：又变回占位，位置不变；真实主栏不再渲染。
			check(GlobalBarCatalog().Remove(unknownId) && paint(), "unregister");
			{
				const auto hit = hitOf(unknownId);
				check(isPlaceholder(home) && hit.kind == PreviewHitKind::Item && sameRect(hit.rect, placeholder.rect),
					"unregistered-entry-returns-to-placeholder-in-place");
				check(realComponents() == withoutUnknown, "real-bar-drops-it-again");
			}

			// 移动：抓起占位按钮放到 B1 末尾（与其他组件相同的抓起、放下接口）。
			{
				const auto next = Move(model, home, { Segment::B1, 3 }, catalog());
				const bool moved = next && preview.Lift(home, revision) && preview.Place(*next, { Segment::B1, 3 }, revision);
				if (next) model = *next;
				preview.SetLayout(model, ++revision);
				const bool painted = paint();
				const auto hit = hitOf(unknownId);
				check(moved && painted && model[Segment::B1][2].Id == unknownId && hit.position && hit.position->index == 2
					&& isPlaceholder({ Segment::B1, 2 }) && !sameRect(hit.rect, placeholder.rect), "placeholder-moves-within-the-bar");
			}
			// 隐藏与重新显示。
			{
				model[Segment::B1][2].Visible = false;
				preview.SetLayout(model, ++revision);
				const bool hidden = paint() && hitOf(unknownId).kind == PreviewHitKind::Empty;
				model[Segment::B1][2].Visible = true;
				preview.SetLayout(model, ++revision);
				check(hidden && paint() && hitOf(unknownId).kind == PreviewHitKind::Item && isPlaceholder({ Segment::B1, 2 }),
					"placeholder-hides-and-shows-with-its-entry");
			}
			// 收进 More。
			{
				const Position from{ Segment::B1, 2 }, gap{ Segment::More, model[Segment::More].size() };
				const auto next = Move(model, from, gap, catalog());
				const bool moved = next && preview.Lift(from, revision) && preview.Place(*next, gap, revision);
				if (next) model = *next;
				preview.SetLayout(model, ++revision);
				check(moved && paint() && model[Segment::More].back().Id == unknownId
					&& isPlaceholder({ Segment::More, model[Segment::More].size() - 1 }), "placeholder-moves-into-more");
			}
			// 删除：布局里不再有这个条目，预览里也没有它的按钮。
			{
				const Position at{ Segment::More, model[Segment::More].size() - 1 };
				const auto next = Remove(model, at, catalog());
				if (next) model = *next;
				preview.SetLayout(model, ++revision);
				const bool gone = std::none_of(model.segments.begin(), model.segments.end(), [&](const auto& segment)
				{
					return std::any_of(segment.begin(), segment.end(), [&](const auto& entry) { return entry.Id == unknownId; });
				});
				check(next && gone && paint() && hitOf(unknownId).kind == PreviewHitKind::Empty, "placeholder-can-be-deleted");
			}
			// 未知项不能新增：组件库没有它，按 ID 插入被布局规则拒绝。
			check(!Insert(model, unknownId, { Segment::B1, 0 }, catalog()), "unknown-id-cannot-be-added");
		}

		void CheckPreviewEraserEnvelope(Report& report)
		{
			using namespace Setting::ComponentEditor;
			struct RestoreAnimation
			{
				bool enabled = UiAnimationEnabled;
				double rate = UiAnimationSpeedRate;
				~RestoreAnimation() { UiAnimationEnabled = enabled; UiAnimationSpeedRate = rate; }
			} restore;
			UiAnimationEnabled = true;
			UiAnimationSpeedRate = 1;
			const auto model = Reset(BarSizeMode::Large);
			{
				// 预览面板固定向上；相机固定，开合期间主栏、锚点与缩放逐帧不变。
				const std::string name = "preview.eraser.envelope.above.";
				auto input = EraserPreviewInputs(BarSizeMode::Large);
				input.height = 360;
				BarContentInstance preview;
				constexpr std::uint64_t revision = 1;
				preview.SetLayout(model, revision);
				preview.SetPanelLayout(DefaultPanelValues(), revision);
				PreviewPressInput<BarContentInstance, PreviewHit> pointer;
				Frame pixels;
				PreviewFrame frame;
				const auto advance = [&]
				{
					input.time += std::chrono::milliseconds(16);
					frame = preview.Advance(input);
				};
				const auto paint = [&]
				{
					return PaintPreview(preview, frame, FrameTargetKind::PlainBitmap, 1000, 360, pixels);
				};
				const auto click = [&](const PreviewHit& hit)
				{
					if (hit.kind == PreviewHitKind::Empty) return false;
					const auto point = Center(hit.rect);
					bool dirty = pointer.Begin(preview, hit, 0, DragPointerKind::Mouse, point, revision, 1);
					return pointer.Release(preview, 0, point, hit, hit, true, revision, dirty) && dirty;
				};
				const auto sameRect = [](D2D1_RECT_F a, D2D1_RECT_F b)
				{
					constexpr float epsilon = 0.01f;
					return std::abs(a.left - b.left) < epsilon && std::abs(a.top - b.top) < epsilon
						&& std::abs(a.right - b.right) < epsilon && std::abs(a.bottom - b.bottom) < epsilon;
				};
				const auto sample = [&](std::size_t expectedSurfaces, const std::string& operation)
				{
					// 点击会作废已呈现命中，仍用点击之前完成的几何做第一组比较。
					const auto& previous = PreviewTestAccess::PendingGeometry(preview);
					const auto anchor = EraserAnchor(previous, model);
					auto lastBar = previous.body;
					auto lastAnchor = anchor.rect;
					double lastScale = frame.scale;
					std::size_t visibleFrames = 0;
					bool fits = true, continuous = anchor.position.has_value();
					for (int i = 0; i < 40; ++i)
					{
						advance();
						const auto& next = PreviewTestAccess::PendingGeometry(preview);
						const auto button = EraserAnchor(next, model);
						continuous &= sameRect(lastBar, next.body) && button.position.has_value()
							&& sameRect(lastAnchor, button.rect) && std::abs(frame.scale - lastScale) < 0.000001;
						lastScale = frame.scale;
						lastBar = next.body;
						lastAnchor = button.rect;
						const auto drawn = PreviewTestAccess::EraserDrawnBounds(preview);
						if (drawn.size() >= expectedSurfaces) ++visibleFrames;
						// 退场时命中已移除，检查绘制所用的几何。
						for (const auto& r : drawn)
							fits &= r.left >= frame.bounds.left && r.top >= frame.bounds.top
								&& r.right <= frame.bounds.right && r.bottom <= frame.bounds.bottom;
					}
					report.Check(continuous, name + operation + "-position-and-scale-continuous");
					return fits && visibleFrames > 1;
				};

				preview.SetToolMode(StateModeSelectEnum::IdtEraser);
				advance();
				if (!paint() || !click(EraserAnchor(preview, model)))
				{
					report.Check(false, name + "open");
					return;
				}
				const bool openFits = sample(1, "open");
				const auto opened = PreviewTestAccess::EraserDrawnBounds(preview);
				const bool shown = paint();
				const auto body = preview.Geometry().body;
				report.Check(openFits && shown && opened.size() == 1 && Center(opened.front()).y < body.top, name + "open-fits");
				const bool dismissed = pointer.DismissPanelOnPress(preview, false, true, false, true,
					{{1,1}, frame.bounds, frame.bounds});
				const bool closeFits = sample(1, "close");
				report.Check(dismissed && closeFits && PreviewTestAccess::EraserDrawnBounds(preview).empty(),
					name + "close-fits");
			}
		}

		void CheckPreviewDrawEnvelope(Report& report)
		{
			using namespace Setting::ComponentEditor;
			struct RestoreAnimation
			{
				bool enabled = UiAnimationEnabled;
				double rate = UiAnimationSpeedRate;
				~RestoreAnimation() { UiAnimationEnabled = enabled; UiAnimationSpeedRate = rate; }
			} restore;
			UiAnimationEnabled = true;
			UiAnimationSpeedRate = 1;
			const auto model = Reset(BarSizeMode::Large);
			const auto values = DefaultPanelValues();
			{
				// 预览面板固定向上；相机固定，开合期间主栏、锚点与缩放逐帧不变。
				const std::string name = "preview.draw.envelope.above.";
				auto input = EraserPreviewInputs(BarSizeMode::Large);
				input.height = 360;
				input.drawPenContext = ReadPenWidthContext();
				BarContentInstance preview;
				constexpr std::uint64_t revision = 1;
				preview.SetLayout(model, revision);
				preview.SetPanelLayout(values, revision);
				PreviewPressInput<BarContentInstance, PreviewHit> pointer;
				Frame pixels;
				PreviewFrame frame;
				const auto advance = [&](int millis = 16)
				{
					input.time += std::chrono::milliseconds(millis);
					frame = preview.Advance(input);
				};
				const auto paint = [&]
				{
					return PaintPreview(preview, frame, FrameTargetKind::PlainBitmap, 1000, 360, pixels);
				};
				const auto click = [&](const PreviewHit& hit)
				{
					if (hit.kind == PreviewHitKind::Empty) return false;
					const auto point = Center(hit.rect);
					bool dirty = pointer.Begin(preview, hit, 0, DragPointerKind::Mouse, point, revision, 1);
					return pointer.Release(preview, 0, point, hit, hit, true, revision, dirty) && dirty;
				};
				const auto fits = [&](const auto& drawn)
				{
					return std::all_of(drawn.begin(), drawn.end(), [&](const auto& r)
					{
						return r.left >= frame.bounds.left && r.top >= frame.bounds.top
							&& r.right <= frame.bounds.right && r.bottom <= frame.bounds.bottom;
					});
				};
				const auto sample = [&](std::size_t expectedSurfaces, const std::string& operation)
				{
					const auto& previous = PreviewTestAccess::PendingGeometry(preview);
					auto lastBody = previous.body;
					auto lastAnchor = DrawAnchor(previous, model);
					double lastScale = frame.scale;
					bool fitted = true, continuous = lastAnchor.position.has_value();
					std::size_t visibleFrames = 0;
					for (int i = 0; i < 64; ++i)
					{
						// 同一时间点的首帧不能跳变，后续帧也必须逐步推进位置和倍率。
						advance(i == 0 ? 0 : 16);
						const auto& geometry = PreviewTestAccess::PendingGeometry(preview);
						const auto anchor = DrawAnchor(geometry, model);
						const float pixelLimit = 0.01f;
						const auto stepFits = [&](D2D1_RECT_F a, D2D1_RECT_F b)
						{
							return std::abs(a.left - b.left) < pixelLimit && std::abs(a.top - b.top) < pixelLimit
								&& std::abs(a.right - b.right) < pixelLimit && std::abs(a.bottom - b.bottom) < pixelLimit;
						};
						continuous &= anchor.position.has_value() && stepFits(lastBody, geometry.body)
							&& stepFits(lastAnchor.rect, anchor.rect) && std::abs(lastScale - frame.scale) < 0.000001;
						lastBody = geometry.body;
						lastAnchor = anchor;
						lastScale = frame.scale;
						const auto drawn = PreviewTestAccess::DrawPanelDrawnBounds(preview);
						if (fitted && !fits(drawn))
						{
							std::string rects;
							for (const auto& r : drawn)
								rects += "[" + std::to_string(r.left) + "," + std::to_string(r.top) + "," + std::to_string(r.right) + "," + std::to_string(r.bottom) + "]";
							report.Check(false, name + operation + "-first-misfit", "frame=" + std::to_string(i) + " drawn=" + rects
								+ " bounds=" + std::to_string(frame.bounds.right) + "x" + std::to_string(frame.bounds.bottom)
								+ " scale=" + std::to_string(frame.scale));
						}
						fitted &= fits(drawn);
						if (drawn.size() == expectedSurfaces) ++visibleFrames;
					}
					report.Check(continuous, name + operation + "-position-and-scale-continuous");
					if (!fitted || visibleFrames <= 1)
						report.Check(false, name + operation + "-fitted", "fitted=" + std::to_string(fitted) + " visible=" + std::to_string(visibleFrames));
					return fitted && visibleFrames > 1;
				};

				advance();
				if (!paint() || !click(DrawAnchor(preview, model)))
				{
					report.Check(false, name + "open");
					return;
				}
				const bool openFits = sample(1, "open");
				const auto opened = PreviewTestAccess::DrawPanelDrawnBounds(preview);
				const auto body = PreviewTestAccess::PendingGeometry(preview).body;
				const bool shown = paint();
				report.Check(openFits && shown && opened.size() == 1 && Center(opened.front()).y < body.top, name + "open-fits");

				const auto& beforeClose = PreviewTestAccess::PendingGeometry(preview);
				const auto heldBody = beforeClose.body;
				const auto heldAnchor = DrawAnchor(beforeClose, model);
				const float heldBottom = frame.bounds.bottom;
				const auto heldScale = frame.scale;
				const bool dismissed = pointer.DismissPanelOnPress(preview, false, true, false, true,
					{{1,1}, frame.bounds, frame.bounds});
				const auto sameRect = [](D2D1_RECT_F a, D2D1_RECT_F b)
				{
					constexpr float epsilon = 0.01f;
					return std::abs(a.left - b.left) < epsilon && std::abs(a.top - b.top) < epsilon
						&& std::abs(a.right - b.right) < epsilon && std::abs(a.bottom - b.bottom) < epsilon;
				};
				bool continuous = heldAnchor.position.has_value(), closeFits = true, wasVisible = true;
				for (int i = 0; i < 64; ++i)
				{
					advance();
					const auto drawn = PreviewTestAccess::DrawPanelDrawnBounds(preview);
					closeFits &= fits(drawn);
					// 收起全程与收起后，主栏、锚点、裁框与缩放都不变（相机固定）。
					const auto& geometry = PreviewTestAccess::PendingGeometry(preview);
					const auto anchor = DrawAnchor(geometry, model);
					continuous &= anchor.position.has_value() && sameRect(heldBody, geometry.body)
						&& sameRect(heldAnchor.rect, anchor.rect) && frame.bounds.bottom == heldBottom && frame.scale == heldScale;
					wasVisible = !drawn.empty();
				}
				report.Check(continuous, name + "close-bar-and-anchor-continuous");
				report.Check(dismissed && closeFits && !wasVisible, name + "close-fits");
			}
		}

		// 组件页预览颜色回归：首帧起选中按钮外观不变（不做图标淡出淡入）；按下沿用当前底色续接，不跳到主栏底色。
		void CheckPreviewColorTransitions(PreviewInputs input, Report& report)
		{
			auto model = Reset();
			BarContentInstance instance;
			instance.SetLayout(model,1);
			Frame pixels;
			auto paint = [&]
			{
				input.time += std::chrono::milliseconds(16);
				auto frame = instance.Advance(input);
				return PaintPreview(instance,frame,FrameTargetKind::PlainBitmap,1200,360,pixels);
			};
			auto find = [&](const char* id) -> PreviewHit
			{
				for (const auto& hit : instance.Geometry().items)
					if (hit.kind == PreviewHitKind::Item && hit.position && model[hit.position->segment][hit.position->index].Id == id) return hit;
				return {};
			};
			auto crop = [&](const PreviewHit& hit)
			{
				// PaintPreview 平移 (3,7)：局部像素 → 位图像素。
				Frame out;
				(void)Crop(pixels, {static_cast<LONG>(std::floor(hit.rect.left)) + 3, static_cast<LONG>(std::floor(hit.rect.top)) + 7},
					{static_cast<LONG>(hit.rect.right - hit.rect.left), static_cast<LONG>(hit.rect.bottom - hit.rect.top)}, out);
				return out;
			};
			auto meanShift = [](const Frame& a, const Frame& b)
			{
				if (!a.Valid() || a.bytes.size() != b.bytes.size()) return 255.0;
				double sum[4]{}, count = static_cast<double>(a.bytes.size() / 4);
				for (size_t k = 0; k < a.bytes.size(); ++k) sum[k % 4] += double(a.bytes[k]) - double(b.bytes[k]);
				double result = 0;
				for (double s : sum) result = (std::max)(result, std::abs(s) / count);
				return result;
			};
			auto worst = [](const Frame& a, const Frame& b)
			{
				if (!a.Valid() || a.bytes.size() != b.bytes.size()) return 255;
				int result = 0;
				for (size_t k = 0; k < a.bytes.size(); ++k) result = (std::max)(result, std::abs(int(a.bytes[k]) - int(b.bytes[k])));
				return result;
			};
			const std::string theme = GetThemeLightWeight() < 0.5 ? "dark" : "light";
			std::vector<Frame> first;
			bool painted = true;
			for (int i = 0; i < 24 && painted; ++i)
			{
				painted = paint();
				first.push_back(crop(find(BarButtonId::Draw)));
			}
			int firstWorst = 0;
			for (const auto& frame : first) firstWorst = (std::max)(firstWorst, worst(frame, first.back()));
			report.Check(painted && firstWorst <= 2, "preview.color.first-frames-stable." + theme,
				"max channel difference " + std::to_string(firstWorst));
			for (int i = 0; i < 20; ++i) (void)paint();
			// 按下首帧相对空闲只能是按压动画的一小步（旧实现清零底色，选中按钮一帧跳回主栏底色）。
			for (const char* id : {BarButtonId::Select, BarButtonId::Draw})
			{
				const auto hit = find(id);
				const auto idle = crop(hit);
				const bool pressed = instance.Press(hit);
				const bool next = paint();
				const double step = meanShift(idle, crop(hit));
				report.Check(pressed && next && step <= 8.0, "preview.color.press-continuous." + theme + "." + id,
					"max channel difference " + std::to_string(step));
				instance.ReleasePress();
				for (int i = 0; i < 30; ++i) (void)paint();
			}
		}

		void CheckPreviewProjection(PreviewInputs input, Report& report)
		{
			struct RestoreAnimation
			{
				bool enabled = UiAnimationEnabled;
				double rate = UiAnimationSpeedRate;
				~RestoreAnimation() { UiAnimationEnabled = enabled; UiAnimationSpeedRate = rate; }
			} restore;
			UiAnimationEnabled = false;
			auto model = Reset(BarSizeMode::Compact);
			model[Segment::B1] = {{BarButtonId::UserDivider,BarButtonSizeKind::OneTwo},{BarButtonId::UserDivider,BarButtonSizeKind::OneTwo},
				{BarComponentId::Explorer,BarButtonSizeKind::TwoTwo,false},{BarComponentId::Explorer},{BarButtonId::Setting}};
			model[Segment::More].clear();
			input.sizeMode = BarSizeMode::Compact;
			input.presentation = true;
			input.edgeLighting = false;
			BarContentInstance instance;
			instance.SetLayout(model,10);
			instance.SetMoreExpanded(true);
			Frame pixels;
			auto paint = [&]
			{
				input.time += std::chrono::milliseconds(20);
				auto frame = instance.Advance(input);
				return PaintPreview(instance,frame,FrameTargetKind::PlainBitmap,1200,360,pixels);
			};
			auto count = [&](PreviewHitKind kind)
			{
				const auto& items = instance.Geometry().items;
				return std::count_if(items.begin(),items.end(),[&](const auto& h){return h.kind==kind;});
			};
			report.Check(paint() && count(PreviewHitKind::UserDivider)==2 && count(PreviewHitKind::Boundary)==2
				&& count(PreviewHitKind::Panel)==0 && count(PreviewHitKind::More)==1,"preview.dividers-empty-more");
			report.Check(!instance.Renderer().SnapshotFrameLighting().edgeLightingEnabled,"preview.edge-off");
			for (const auto& item:instance.Geometry().items)
			{
				if (item.kind!=PreviewHitKind::UserDivider) continue;
				const auto previous=instance.Geometry();
				const D2D1_POINT_2F sample{item.rect.right+previous.dividerReach*0.8f,(item.rect.top+item.rect.bottom)/2};
				const auto before=instance.HitTest(sample);
				auto narrow=input;
				narrow.width=120;
				const auto candidate=instance.Advance(narrow);
				const bool failed=PaintPreview(instance,candidate,FrameTargetKind::ExternalContext,120,360,pixels,0,true);
				const auto after=instance.HitTest(sample);
				report.Check(failed && before.position && after.position && before.kind==PreviewHitKind::UserDivider
					&& before.position->segment==after.position->segment && before.position->index==after.position->index
					&& instance.Geometry().frameId==previous.frameId,"preview.failed-divider-reach");
				break;
			}
			report.Check(paint(),"preview.restore-after-failure");
			bool presentation = false, freeze = false, hidden = false;
			std::optional<Position> recall, redo;
			for (const auto& h : instance.Geometry().items)
			{
				if (!h.position) continue;
				const auto p = *h.position;
				presentation |= model[p.segment][p.index].Id == BarButtonId::EndShow;
				freeze |= model[p.segment][p.index].Id == BarButtonId::Freeze;
				hidden |= p.segment == Segment::B1 && p.index==2;
				if (h.kind==PreviewHitKind::Item && model[p.segment][p.index].Id == BarButtonId::Recall) recall = p;
				if (h.kind==PreviewHitKind::Item && model[p.segment][p.index].Id == BarButtonId::Redo) redo = p;
			}
			report.Check(presentation && !freeze && !hidden,"preview.hidden-projection");
			auto hasItem = [&](Position position)
			{
				const auto& items = instance.Geometry().items;
				return std::any_of(items.begin(), items.end(), [&](const auto& hit)
				{
					return hit.kind == PreviewHitKind::Item && hit.position
						&& hit.position->segment == position.segment && hit.position->index == position.index;
				});
			};
			report.Check(recall && redo && recall->index + 1 == redo->index
				&& instance.Lift(*recall,10) && paint() && !hasItem(*recall) && hasItem(*redo),
				"preview.lift-recall-leaves-redo");
			instance.CancelLift();
			report.Check(paint() && recall && redo && hasItem(*recall) && hasItem(*redo),
				"preview.restore-recall-and-redo");
			const Position firstGap{Segment::A1, 0};
			const auto redoFirst = redo ? Move(model, *redo, firstGap, DesktopBarInstance().barButtonSet.GetLayoutCatalog()) : std::nullopt;
			const bool placedRedo = redoFirst && recall && instance.Lift(*redo, 10) && paint()
				&& hasItem(*recall) && !hasItem(*redo) && instance.Place(*redoFirst, firstGap, 10);
			if (placedRedo) model = *redoFirst;
			else instance.CancelLift();
			report.Check(placedRedo && paint() && hasItem(firstGap)
				&& model[Segment::A1].front().Id == BarButtonId::Redo, "preview.drag-redo-to-first-slot");
			const auto& emptyGeometry = instance.Geometry();
			const auto more = std::find_if(emptyGeometry.items.begin(), emptyGeometry.items.end(),
				[](const auto& hit) { return hit.kind == PreviewHitKind::More; });
			std::optional<D2D1_POINT_2F> morePoint;
			if (more != emptyGeometry.items.end())
				morePoint = D2D1::Point2F((more->rect.left + more->rect.right) / 2, (more->rect.top + more->rect.bottom) / 2);
			report.Check(more != emptyGeometry.items.end() && !instance.Activate(*more) && !instance.MoreExpanded(),
				"preview.empty-more-does-not-toggle");
			const auto catalog = DesktopBarInstance().barButtonSet.GetLayoutCatalog();
			bool emptyHover = false;
			if (morePoint)
			{
				using namespace Setting::ComponentEditor;
				struct CountedPreview
				{
					BarContentInstance& instance;
					int requests = 0;
					bool MoreExpanded() const { return instance.MoreExpanded(); }
					void SetMoreExpanded(bool expanded) { ++requests; instance.SetMoreExpanded(expanded); }
				} preview{instance};
				PreviewPressInput<CountedPreview, PreviewHit> hoverInput;
				hoverInput.drag.BeginDragging(0, DragPointerKind::Mouse, *morePoint, {10});
				const ItemSource source = std::string_view(BarComponentId::Explorer);
				const auto frameId = emptyGeometry.frameId;
				emptyHover = frameId != 0;
				// 每个采样点对应一帧，空面板拒绝展开后也应消费本轮停留。
				for (const double now : {1., 1.5, 1.75, 2.})
				{
					bool dirty = false;
					const auto hit = instance.HitTest(*morePoint);
					const auto drop = ResolveDragFrameDrop(hoverInput, preview, hit, true, now, dirty,
						model, source, catalog, false, false, {});
					emptyHover = emptyHover && hit.kind == PreviewHitKind::More && drop.action == DropAction::Store
						&& !dirty && !instance.MoreExpanded() && instance.Geometry().frameId == frameId;
				}
				emptyHover = emptyHover && preview.requests == 1;
			}
			report.Check(emptyHover, "preview.host-empty-more-hover-stays-clean");
			for (int i=0;i<11;++i) model[Segment::More].push_back({BarComponentId::Explorer});
			instance.SetLayout(model,11);
			report.Check(paint() && !instance.MoreExpanded() && count(PreviewHitKind::Panel)==0, "preview.empty-more-stays-closed");
			instance.SetMoreExpanded(true);
			report.Check(paint() && count(PreviewHitKind::Panel)==1,"preview.wrapped-panel");
			bool wrap = false;
			const auto& gaps = instance.Geometry().gaps;
			for (size_t i=1;i<gaps.size();++i)
				if (gaps[i].position.segment==Segment::More && gaps[i-1].position.segment==Segment::More
					&& gaps[i].position.index==gaps[i-1].position.index && gaps[i].start.y!=gaps[i-1].start.y) wrap=true;
			report.Check(wrap,"preview.more-row-break");
			Frame withoutBadge = pixels;
			PreviewTestAccess::ShowGeometryBadge(instance);
			report.Check(paint() && pixels.bytes!=withoutBadge.bytes,"preview.pinned-badge");
			Frame sameTime, newEpoch;
			auto withBadge = instance.Advance(input);
			const bool paintedSameTime = PaintPreview(instance,withBadge,FrameTargetKind::PlainBitmap,1200,360,sameTime);
			report.Check(paintedSameTime && sameTime.bytes==pixels.bytes,"preview.more-badge-same-time",Difference(pixels,sameTime));
			const bool paintedNewEpoch = PaintPreview(instance,withBadge,FrameTargetKind::ExternalContext,1200,360,newEpoch,1);
			report.Check(paintedNewEpoch && newEpoch.bytes==pixels.bytes,"preview.more-badge-new-epoch",Difference(pixels,newEpoch));
			const Position dividerSource{Segment::B1,1};
			bool preserved = false;
			if (instance.Lift(dividerSource,11) && paint())
				for (const auto& line : instance.Geometry().gaps)
					if (line.position.segment==Segment::B1 && line.position.index==dividerSource.index)
					{
						auto same = Move(model,dividerSource,line.position,catalog);
						preserved = same && *same == model;
					}
			report.Check(preserved,"preview.hidden-item-order");
			instance.CancelLift();
			report.Check(paint(),"preview.hidden-item-restored");
			const Position source{Segment::B1,3};
			report.Check(instance.Lift(source,11) && paint(),"preview.same-zone-lift");
			bool movedRight = false;
			for (const auto& line : instance.Geometry().gaps)
			{
				if (line.position.segment!=Segment::B1 || line.position.index!=model[Segment::B1].size()) continue;
				const auto candidates = instance.InsertionGaps({(line.start.x+line.end.x)/2,(line.start.y+line.end.y)/2});
				for (const auto& candidate : candidates)
				{
					if (candidate.position.segment!=Segment::B1 || candidate.position.index!=model[Segment::B1].size()) continue;
					auto next = Move(model,source,candidate.position,catalog);
					movedRight = next && (*next)[Segment::B1].back().Id==BarComponentId::Explorer
						&& instance.Place(*next,candidate.position,11);
					break;
				}
				break;
			}
			report.Check(movedRight,"preview.source-gap-after-hidden");
			model = Reset();
			model[Segment::B1] = {{BarComponentId::Explorer,BarButtonSizeKind::TwoOne},
				{BarComponentId::Control,BarButtonSizeKind::TwoOne}};
			input.sizeMode = BarSizeMode::Large;
			instance.SetLayout(model,12);
			instance.SetMoreExpanded(false);
			report.Check(paint(),"preview.stacked-pair");
			auto widthBefore = instance.Geometry().body;
			// 双行流只画竖线：同列上下叠放时，下格左侧一条一行高的竖线。
			const auto rowHeight = (widthBefore.bottom - widthBefore.top) * 0.75f;
			const bool stackedGap = std::any_of(instance.Geometry().gaps.begin(),instance.Geometry().gaps.end(),
				[&](const auto& gap){return gap.position.segment==Segment::B1 && gap.position.index==1 && gap.start.x==gap.end.x
					&& gap.end.y-gap.start.y < rowHeight && gap.start.y > widthBefore.top+(widthBefore.bottom-widthBefore.top)/4;});
			report.Check(stackedGap && instance.Lift({Segment::B1,0},12) && paint()
				&& instance.Geometry().body.left==widthBefore.left,"preview.lift-half-column");
			instance.CancelLift();
			// 2×2 后接 1×1：两者之间画满高竖线。
			model[Segment::B1] = {{BarComponentId::Explorer,BarButtonSizeKind::TwoTwo},
				{BarComponentId::Control,BarButtonSizeKind::OneOne}};
			instance.SetLayout(model,12);
			bool fullHeight = false;
			if (paint())
			{
				const auto body = instance.Geometry().body;
				fullHeight = std::any_of(instance.Geometry().gaps.begin(),instance.Geometry().gaps.end(),
					[&](const auto& gap){return gap.position.segment==Segment::B1 && gap.position.index==1 && gap.start.x==gap.end.x
						&& gap.end.y-gap.start.y > (body.bottom-body.top)*0.75f;});
			}
			report.Check(fullHeight,"preview.two-two-gap-full-height");
			model = Reset();
			instance.SetLayout(model,12);
			instance.SetMoreExpanded(false);
			input.sizeMode = BarSizeMode::Large;
			instance.Suspend();
			report.Check(instance.Geometry().items.empty(),"preview.suspended-hits");
			report.Check(paint(),"preview.no-animation");
			const auto original = instance.Geometry().body;
			if (instance.Geometry().items.empty()) { report.Check(false,"preview.empty-layout"); return; }
			const auto first = instance.Geometry().items.front().position;
			report.Check(first && instance.Lift(*first,12) && paint()
				&& instance.Geometry().body.left>original.left,"preview.snap-shrink");
			instance.CancelLift();
			report.Check(paint() && instance.Geometry().body.left==original.left,"preview.snap-cancel");
			if (!first) return;
			auto sampleRate = [&](double rate)
			{
				UiAnimationEnabled = true; UiAnimationSpeedRate = rate;
				instance.Lift(*first,12);
				// 静置后先取基准时刻，再量相同 dt 下的宽度变化。
				input.time += std::chrono::seconds(5);
				instance.Advance(input);
				const bool ok = paint();
				const auto left = instance.Geometry().body.left;
				instance.CancelLift();
				UiAnimationEnabled = false;
				return ok && paint() ? left : -1.0f;
			};
			const auto slow = sampleRate(0.5), fast = sampleRate(2);
			report.Check(slow>original.left && fast>slow,"preview.animation-rate");
			input.height=80;
			report.Check(paint(),"preview.constrained-host");
			auto pose=[&] {
				const auto r=instance.Geometry().body;
				return std::pair{r.top,r.bottom-r.top};
			};
			const auto closed=pose();
			UiAnimationEnabled=true; UiAnimationSpeedRate=1;
			input.time+=std::chrono::seconds(5);
			instance.SetMoreExpanded(true);
			// C5 合同：More 开合全程主栏位置与大小不变（上方常驻预留，相机只读目标）；反向在同一时刻接续。
			report.Check(paint() && pose()==closed,"preview.more-first-frame");
			report.Check(paint() && pose()==closed,"preview.more-mid-frame-stable");
			instance.SetMoreExpanded(false);
			input.time-=std::chrono::milliseconds(20);
			report.Check(paint() && pose()==closed,"preview.more-reverse-frame");
			for (int i=0;i<40;++i) paint();
			report.Check(pose()==closed,"preview.more-close-end");
			instance.SetMoreExpanded(true);
			for (int i=0;i<40;++i) paint();
			report.Check(pose()==closed,"preview.more-open-end");
		}

		// C5 复刻合同：More 回弹时预览相机与主栏不动、X 有像素、底板边缘与末端按钮同批次、分割线可插入 A1/B1/A2。
		// 几何与像素同为预览纹理坐标（Draw 内部以单位变换、96 DPI 绘制）。
		void CheckPreviewReplica(PreviewInputs input, Report& report)
		{
			struct RestoreAnimation
			{
				bool enabled = UiAnimationEnabled;
				double rate = UiAnimationSpeedRate;
				~RestoreAnimation() { UiAnimationEnabled = enabled; UiAnimationSpeedRate = rate; }
			} restore;
			UiAnimationEnabled = true; UiAnimationSpeedRate = 1;
			const auto catalog = DesktopBarInstance().barButtonSet.GetLayoutCatalog();
			std::uint64_t revision = 20;
			for (const auto mode : {BarSizeMode::Large, BarSizeMode::Compact})
			{
				const std::string tag = mode == BarSizeMode::Large ? "large" : "compact";
				auto check = [&](bool ok, const char* label, const std::string& why = {}, std::source_location where = std::source_location::current())
				{ report.Check(ok, "preview.replica." + tag + "." + label, why, where); };
				input.sizeMode = mode;
				{
					// 单独的预览实例只测 More，让其他面板的目标包络和历史预留不掩盖行数变化。
					BarLayoutModel layout{};
					layout.sizeMode = mode;
					layout[Segment::More] = {{BarComponentId::Control}, {BarComponentId::Explorer}};
					BarContentInstance growing;
					growing.SetLayout(layout, 1);
					growing.SetMoreExpanded(true);
					auto sample = input;
					sample.height = 360;
					sample.bottomAnchoredHeight = 600;
					Frame rendered;
					PreviewFrame current;
					bool painted = true;
					constexpr float bottom = 600.f;
					const auto advance = [&]
					{
						sample.time += std::chrono::milliseconds(16);
						current = growing.Advance(sample);
						painted &= PaintPreview(growing, current, FrameTargetKind::PlainBitmap, UINT(sample.width),
							UINT(std::ceil(current.bounds.bottom)), rendered);
						return std::floor(bottom - current.extent.height) + growing.Geometry().body.top - current.bounds.top;
					};
					const auto rectOf = [&](PreviewHitKind kind, std::optional<Position> position = {})
					{
						for (const auto& hit : growing.Geometry().items)
							if (hit.kind == kind && (position ? hit.position && hit.position->segment == position->segment && hit.position->index == position->index : !hit.position)) return hit.rect;
						return D2D1_RECT_F{};
					};
					const auto panelHeight = [&] { const auto panel = rectOf(PreviewHitKind::Panel); return panel.bottom - panel.top; };
					float before = 0;
					for (int i = 0; i < 40; ++i) before = advance();
					const float originalPanelHeight = panelHeight();
					const float originalButtonWidth = rectOf(PreviewHitKind::Item, Position{Segment::More, 0}).right
						- rectOf(PreviewHitKind::Item, Position{Segment::More, 0}).left;
					layout[Segment::More].resize(11, {BarComponentId::Explorer});
					growing.SetLayout(layout, 2);
					std::array<float, 40> trace{};
					trace.front() = advance();
					const float firstPanelHeight = panelHeight();
					for (auto it = trace.begin() + 1; it != trace.end(); ++it) *it = advance();
					const float after = trace.back();
					check(originalPanelHeight > 0.f && firstPanelHeight >= originalPanelHeight - 1.f
						&& panelHeight() > firstPanelHeight + 1.f, "more-grow-panel-size-interpolates");
					const auto settled = rectOf(PreviewHitKind::Item, Position{Segment::More, 0});
					const float startX = (settled.left + settled.right) / 2.f;
					std::swap(layout[Segment::More][0], layout[Segment::More][1]);
					growing.SetLayout(layout, 3);
					advance();
					const auto moving = rectOf(PreviewHitKind::Item, Position{Segment::More, 1});
					const auto movingCenter = D2D1::Point2F((moving.left + moving.right) / 2.f, (moving.top + moving.bottom) / 2.f);
					const auto movingHit = growing.HitTest(movingCenter);
					for (int i = 0; i < 40; ++i) advance();
					const auto end = rectOf(PreviewHitKind::Item, Position{Segment::More, 1});
					const float endX = (end.left + end.right) / 2.f;
					check(originalButtonWidth > 0.f && movingCenter.x >= (std::min)(startX, endX) - 1.f
						&& movingCenter.x <= (std::max)(startX, endX) + 1.f && std::abs(endX - movingCenter.x) > 1.f
						&& movingHit.position && movingHit.position->segment == Segment::More && movingHit.position->index == 1 && !current.active,
						"more-reorder-keeps-presented-hit-and-settles");
					const auto [minY, maxY] = std::minmax_element(trace.begin(), trace.end());
					check(painted && growing.MoreExpanded() && *minY >= (std::min)(before, after) - 1.f
						&& *maxY <= (std::max)(before, after) + 1.f
						&& std::abs(trace.front() - before) <= std::abs(after - before) * 0.35f + 1.f,
						"more-grow-screen-top-continuous",
						"before=" + std::to_string(before) + " first=" + std::to_string(trace[0])
						+ " second=" + std::to_string(trace[1]) + " settled=" + std::to_string(after)
						+ " min=" + std::to_string(*minY) + " max=" + std::to_string(*maxY));
				}
				{
					// 在同一预览内把主栏加宽到必须缩小，再恢复原布局，覆盖控件页提交增删的入口。
					BarContentInstance resizing;
					auto sample = input;
					sample.width = 460;
					sample.bottomAnchoredHeight = 600;
					BarLayoutModel narrow{};
					narrow.sizeMode = mode;
					narrow[Segment::B1] = {{BarComponentId::Explorer}};
					auto wide = narrow;
					wide[Segment::B1].resize(24, {BarComponentId::Explorer});
					Frame rendered;
					bool painted = true;
					const auto advance = [&]
					{
						sample.time += std::chrono::milliseconds(16);
						const auto frame = resizing.Advance(sample);
						painted &= PaintPreview(resizing, frame, FrameTargetKind::PlainBitmap,
							UINT(sample.width), UINT(*sample.bottomAnchoredHeight), rendered);
						return frame.scale;
					};
					const auto settle = [&]
					{
						double scale = 0;
						for (int i = 0; i < 32; ++i) scale = advance();
						return scale;
					};
					resizing.SetLayout(narrow, 1);
					const double original = settle();
					resizing.SetLayout(wide, 2);
					const double reduced = settle();
					resizing.SetLayout(narrow, 3);
					const double first = advance();
					const double restored = settle();
					check(painted && reduced < original - 0.05 && first >= reduced - 1e-6
						&& first < original - 0.05 && std::abs(restored - original) < 1e-6,
						"camera-grows-after-removing-main-buttons",
						"original=" + std::to_string(original) + " reduced=" + std::to_string(reduced)
						+ " first=" + std::to_string(first) + " restored=" + std::to_string(restored));
				}
				auto model = Reset(mode);
				const auto& a1 = model[Segment::A1];
				check(std::any_of(a1.begin(), a1.end(), [](const auto& entry) { return entry.Id == BarButtonId::Redo; })
					== (mode == BarSizeMode::Compact), "redo-only-in-compact-model");
				model[Segment::More] = {{BarComponentId::Explorer}, {BarComponentId::Control}};
				BarContentInstance instance;
				instance.SetLayout(model, ++revision);
				Frame pixels;
				PreviewFrame frame;
				bool ok = true;
				auto paint = [&]
				{
					input.time += std::chrono::milliseconds(16);
					frame = instance.Advance(input);
					return PaintPreview(instance, frame, FrameTargetKind::PlainBitmap, 1200,
						static_cast<unsigned>(std::ceil(input.height)), pixels);
				};
				// 开合 More 时：宿主据以裁切纹理的区域、缩放倍率与主栏底板都不能变；面板要有超过终点的回弹峰值。
				// 宽松宿主之外再测宽度受限的窄宿主（宽度只比主栏略宽，旧实现会把面板宽度/回弹计入缩放）。
				const auto center = [](const D2D1_RECT_F& rect)
				{ return D2D1::Point2F((rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2); };
				auto moreOpen = [&](const char* suffix)
				{
					instance.SetMoreExpanded(false);
					for (int i = 0; i < 60; ++i) ok = paint() && ok;
					const auto closedBody = instance.Geometry().body;
					const auto closedBounds = frame.bounds;
					const double closedScale = frame.scale;
					const auto& items = instance.Geometry().items;
					const auto more = std::find_if(items.begin(), items.end(),
						[](const PreviewHit& hit) { return hit.kind == PreviewHitKind::More; });
					const auto morePoint = more != items.end() ? center(more->rect) : D2D1::Point2F();
					const bool confirmedMore = instance.HitTest(morePoint).kind == PreviewHitKind::More;
					instance.SetMoreExpanded(true);
					// 模拟拖停展开和下一次按下之间的窗口：像素仍在，编辑命中已失效。
					const std::string name = std::string("more-") + suffix;
					check(confirmedMore && instance.MoreExpanded() && !instance.Geometry().frameId
						&& instance.HitTest(morePoint).kind == PreviewHitKind::Empty
						&& instance.InsertionGaps(morePoint).empty(), (name + "-press-before-confirm").c_str());
					float peak = 0, last = 0;
					bool bodyStable = true, regionStable = true, scaleStable = true, heightFits = true;
					for (int i = 0; i < 60; ++i)
					{
						ok = paint() && ok;
						const auto& g = instance.Geometry();
						bodyStable = bodyStable && std::abs(g.body.left - closedBody.left) < 0.01f
							&& std::abs(g.body.top - closedBody.top) < 0.01f && std::abs(g.body.bottom - closedBody.bottom) < 0.01f;
						regionStable = regionStable && std::abs(frame.bounds.top - closedBounds.top) < 0.01f
							&& std::abs(frame.bounds.bottom - closedBounds.bottom) < 0.01f;
						scaleStable = scaleStable && std::abs(frame.scale - closedScale) < 1e-9;
						heightFits = heightFits && frame.extent.height <= input.height;
						for (const auto& item : g.items)
							if (item.kind == PreviewHitKind::Panel) { last = item.rect.bottom - item.rect.top; peak = (std::max)(peak, last); }
					}
					check(instance.Geometry().frameId && instance.HitTest(morePoint).kind == PreviewHitKind::More,
						(name + "-press-after-confirm").c_str());
					check(bodyStable, (name + "-body-stable").c_str());
					check(regionStable, (name + "-region-stable").c_str(), "closed=" + std::to_string(closedBounds.top) + ".."
						+ std::to_string(closedBounds.bottom) + " open=" + std::to_string(frame.bounds.top) + ".." + std::to_string(frame.bounds.bottom));
					check(scaleStable, (name + "-scale-stable").c_str(), "closed=" + std::to_string(closedScale) + " open=" + std::to_string(frame.scale));
					check(heightFits, (name + "-fits-height").c_str());
					check(last > 0 && peak > last + 0.5f, (name + "-overshoot").c_str(),
						"peak=" + std::to_string(peak) + " final=" + std::to_string(last));
				};
				for (int i = 0; i < 60; ++i) ok = paint() && ok;
				const auto closed = instance.Geometry().body;
				const double roomyWidth = input.width;
				input.width = (closed.right - closed.left) * 1.08 + 40;
				moreOpen("narrow");
				input.width = roomyWidth;
				moreOpen("roomy");
				check(ok, "render");
				// X 图标必须真的画出来：关闭键矩形内要有明显的笔画亮度差（底板本身近似均匀）。
				int low = 3 * 255, high = 0;
				for (const auto& item : instance.Geometry().items)
				{
					if (item.kind != PreviewHitKind::Close || !pixels.Valid()) continue;
					for (int y = static_cast<int>(item.rect.top) + 2; y < static_cast<int>(item.rect.bottom) - 2; ++y)
						for (int x = static_cast<int>(item.rect.left) + 2; x < static_cast<int>(item.rect.right) - 2; ++x)
						{
							if (x < 0 || y < 0 || x >= static_cast<int>(pixels.width) || y >= static_cast<int>(pixels.height)) continue;
							const auto* px = &pixels.bytes[(static_cast<size_t>(y) * pixels.width + x) * 4];
							const int sum = px[0] + px[1] + px[2];
							low = (std::min)(low, sum); high = (std::max)(high, sum);
						}
				}
				check(high - low > 150, "close-glyph-pixels", "range=" + std::to_string(high - low));
				instance.SetMoreExpanded(false);
				for (int i = 0; i < 60; ++i) ok = paint() && ok;
				// 从设置宿主的真实落点入口起步：空 B1 的 More 边缘以及 A1/A2 的已呈现缝。
				using Setting::ComponentEditor::DropAction;
				using Setting::ComponentEditor::ResolveDrop;
				const auto geometry = instance.Geometry();
				const auto capsule = Setting::ComponentEditor::TrashBounds(frame.bounds, geometry.body.bottom, 170, 36);
				check(capsule.top > geometry.body.bottom && capsule.bottom < frame.bounds.bottom
					&& std::abs(center(capsule).x - center(geometry.body).x) < 0.1f, "trash-in-presented-reserve");
				auto dropDivider = [&](D2D1_POINT_2F point)
				{
					const bool more = instance.HitTest(point).kind == PreviewHitKind::More;
					std::vector<Position> gaps;
					for (const auto& gap : instance.InsertionGaps(point)) gaps.push_back(gap.position);
					const auto drop = ResolveDrop(model, std::string_view(BarButtonId::UserDivider),
						catalog, false, false, more, gaps);
					const auto inserted = drop.gap ? Insert(model, BarButtonId::UserDivider, *drop.gap, catalog) : std::nullopt;
					return std::pair{drop, inserted};
				};
				for (const auto zone : {Segment::A1, Segment::B1, Segment::A2})
				{
					const auto gap = std::find_if(geometry.gaps.begin(), geometry.gaps.end(),
						[&](const PreviewGap& g) { return g.position.segment == zone && g.position.index == 0; });
					bool inserted = false;
					if (gap != geometry.gaps.end())
					{
						const D2D1_POINT_2F point{gap->start.x, (gap->start.y + gap->end.y) / 2};
						const auto [drop, next] = dropDivider(point);
						const bool moreEdge = zone != Segment::B1 || instance.HitTest(point).kind == PreviewHitKind::More;
						inserted = moreEdge && drop.action == DropAction::Insert && drop.gap && drop.gap->segment == zone
							&& next && (*next)[zone].front().Id == BarButtonId::UserDivider;
					}
					check(inserted, zone == Segment::A1 ? "divider-drop-a1" : zone == Segment::B1 ? "divider-drop-empty-b1-more-edge" : "divider-drop-a2");
				}
				const auto more = std::find_if(geometry.items.begin(), geometry.items.end(),
					[](const PreviewHit& item) { return item.kind == PreviewHitKind::More; });
				check(more != geometry.items.end() && dropDivider(center(more->rect)).first.action == DropAction::CancelAdd,
					"divider-drop-more-cancels");

				if (mode == BarSizeMode::Compact)
				{
					Setting::ComponentEditor::PreviewPressInput<BarContentInstance, PreviewHit> hoverInput;
					auto moreHit = [&]() -> PreviewHit
					{
						for (const auto& item : instance.Geometry().items)
							if (item.kind == PreviewHitKind::More) return item;
						return {};
					};
					auto opensAfterDwell = [&](D2D1_POINT_2F point, const ItemSource& source)
					{
						const auto hit = instance.HitTest(point);
						const auto hoverFrame = [&](bool clipped, double now)
						{
							bool dirty = false;
							Setting::ComponentEditor::ResolveDragFrameDrop(hoverInput, instance, hit, clipped, now, dirty,
								model, source, catalog, false, false, {});
							return dirty;
						};
						return hit.kind == PreviewHitKind::More && hoverInput.drag.Phase() == DragPhase::Dragging
							&& !instance.MoreExpanded() && !hoverFrame(true, 1.)
							&& !hoverFrame(true, 1.49) && !instance.MoreExpanded()
							&& !hoverFrame(false, 1.5) // 裁框外应重置计时。
							&& !hoverFrame(true, 2.)
							&& hoverFrame(true, 2.5) && instance.MoreExpanded();
					};
					// 从靠外的固定项起拖，让同段首缝仍可重排，再取该缝与 More 的已呈现交集。
					const auto fixed = std::find_if(geometry.items.rbegin(), geometry.items.rend(), [](const PreviewHit& item)
					{ return item.kind == PreviewHitKind::Item && item.position && item.position->segment == Segment::A2; });
					bool blocked = false, fixedHover = false;
					if (fixed != geometry.items.rend() && more != geometry.items.end())
					{
						bool dirty = false;
						const bool lifted = hoverInput.Begin(instance, *fixed, 0, DragPointerKind::Mouse, center(fixed->rect), revision, 1.f)
							&& hoverInput.Update(instance, 0, center(more->rect), *more, true, true, dirty)
							&& hoverInput.drag.Phase() == DragPhase::Dragging;
						input.editing = lifted;
						for (int i = 0; i < 60; ++i) ok = paint() && ok;
						const auto& gaps = instance.Geometry().gaps;
						const auto firstGap = std::find_if(gaps.begin(), gaps.end(),
							[](const PreviewGap& gap) { return gap.position.segment == Segment::A2; });
						if (lifted && firstGap != gaps.end())
						{
							const auto button = moreHit().rect;
							const auto& area = firstGap->area;
							const auto overlap = D2D1::RectF((std::max)(area.left, button.left), (std::max)(area.top, button.top),
								(std::min)(area.right, button.right), (std::min)(area.bottom, button.bottom));
							const auto point = center(overlap);
							std::vector<Position> positions;
							for (const auto& gap : instance.InsertionGaps(point)) positions.push_back(gap.position);
							const bool hitMore = instance.HitTest(point).kind == PreviewHitKind::More;
							const auto drop = ResolveDrop(model, *fixed->position, catalog, false, false, hitMore, positions);
							blocked = overlap.left < overlap.right && overlap.top < overlap.bottom && hitMore
								&& std::any_of(positions.begin(), positions.end(), [&](Position pos)
									{ return pos.segment == Segment::A2 && pos.index == firstGap->position.index; })
								&& CanPlace(model, *fixed->position, firstGap->position, catalog) == PlaceDecision::Allowed
								&& drop.action == DropAction::NotAllowed && !drop.gap;
							fixedHover = opensAfterDwell(point, *fixed->position);
						}
					}
					check(blocked, "fixed-a2-drop-more-overlap");
					check(fixedHover, "fixed-a2-hover-more-half-second");
					hoverInput.Cancel(instance);
					instance.SetMoreExpanded(false);
					// 组件库分割线在 More 中心仍是 CancelAdd，悬停计时应照常展开。
					hoverInput.drag.BeginDragging(0, DragPointerKind::Mouse, center(moreHit().rect), {revision});
					input.editing = true;
					for (int i = 0; i < 60; ++i) ok = paint() && ok;
					const auto point = center(moreHit().rect);
					check(dropDivider(point).first.action == DropAction::CancelAdd
						&& opensAfterDwell(point, std::string_view(BarButtonId::UserDivider)), "divider-hover-more-half-second");
					hoverInput.Cancel(instance);
					instance.SetMoreExpanded(false);
					const bool libraryFrameReady = paint();
					ok = libraryFrameReady && ok;

					const auto libraryPoint = center(moreHit().rect);
					hoverInput.drag.BeginDragging(0, DragPointerKind::Mouse, libraryPoint, {revision});
					check(libraryFrameReady && opensAfterDwell(libraryPoint, std::string_view(BarComponentId::Explorer)),
						"host-library-item-hover-more-half-second");
					hoverInput.Cancel(instance);
					instance.SetMoreExpanded(false);
					input.editing = false;
					for (int i = 0; i < 60; ++i) ok = paint() && ok;
				}

				// 布局批次：底板右缘与最右侧主栏项右缘的距离在整个展开过程中保持不变。
				auto grown = model;
				grown[Segment::B1].push_back({BarComponentId::Explorer});
				instance.SetLayout(grown, ++revision);
				const float before = closed.right - closed.left;
				float lowGap = 1e9f, highGap = -1e9f, after = 0;
				for (int i = 0; i < 40; ++i)
				{
					ok = paint() && ok;
					const auto& g = instance.Geometry();
					float right = -1e9f;
					for (const auto& item : g.items)
						if (item.kind != PreviewHitKind::Panel && item.kind != PreviewHitKind::Close
							&& !(item.position && item.position->segment == Segment::More)) right = (std::max)(right, item.rect.right);
					lowGap = (std::min)(lowGap, g.body.right - right); highGap = (std::max)(highGap, g.body.right - right);
					after = g.body.right - g.body.left;
				}
				check(ok && after > before + 1, "batch-grows", "before=" + std::to_string(before) + " after=" + std::to_string(after));
				check(highGap - lowGap < 0.75f, "batch-edge-sync", "spread=" + std::to_string(highGap - lowGap));
				// 分割线：可从组件库插入 A1/B1/A2，不可进入 More。
				model = grown;
				for (const auto zone : {Segment::A1, Segment::B1, Segment::A2})
				{
					const Position gap{zone, 0};
					const auto next = Insert(model, BarButtonId::UserDivider, gap, catalog);
					const bool placed = next && instance.Place(*next, gap, revision);
					check(placed, zone == Segment::A1 ? "divider-insert-a1" : zone == Segment::B1 ? "divider-insert-b1" : "divider-insert-a2");
					if (placed) model = *next;
					ok = paint() && ok;
				}
				check(!Insert(model, BarButtonId::UserDivider, {Segment::More, 0}, catalog), "divider-not-more");
				// 沙盒工具模式：选择后橡皮/图形/撤回收拢隐藏且不再命中；切回绘制恢复，绘制选中显示软笔。
				auto visibleIds = [&]
				{
					std::vector<std::string> ids;
					for (const auto& h : instance.Geometry().items)
						if (h.position && h.kind == PreviewHitKind::Item) ids.push_back(model[h.position->segment][h.position->index].Id);
					return ids;
				};
				auto has = [](const std::vector<std::string>& ids, const char* id)
				{ return std::find(ids.begin(), ids.end(), id) != ids.end(); };
				for (int i = 0; i < 40; ++i) ok = paint() && ok;
				auto findHit = [&](PreviewHitKind kind, const char* id = nullptr) -> PreviewHit
				{
					for (const auto& hit : instance.Geometry().items)
						if (hit.kind == kind && (!id || (hit.position && model[hit.position->segment][hit.position->index].Id == id)))
							return hit;
					return {};
				};
				const auto drawHit = findHit(PreviewHitKind::Item, BarButtonId::Draw);
				check(instance.Press(drawHit) && PreviewTestAccess::PressTarget(instance, drawHit) == ButtonPressScale,
					"press-scale-target");
				input.pointer = D2D1::Point2F((drawHit.rect.left + drawHit.rect.right) / 2, (drawHit.rect.top + drawHit.rect.bottom) / 2);
				++input.pointerSerial;
				ok = paint() && ok;
				check(!frame.hintDeadline, "pressed-no-hover-deadline");
				bool pressInFlight = false;
				for (int i = 0; i < 8; ++i)
				{
					const double scale = PreviewTestAccess::PressScale(instance, drawHit);
					pressInFlight |= ButtonPressScale < scale && scale < 1.0;
					ok = paint() && ok;
				}
				check(pressInFlight, "press-scale-intermediate");
				input.pointer.reset();
				instance.ReleasePress();
				check(PreviewTestAccess::PressTarget(instance, drawHit) == 1.0, "release-scale-target");
				check(instance.Press(drawHit) && drawHit.position && instance.Lift(*drawHit.position, revision)
					&& PreviewTestAccess::PressTarget(instance, drawHit) == 1.0, "lift-releases-press");
				instance.CancelLift();
				ok = paint() && ok;
				const bool pressedBeforeRevision = instance.Press(drawHit);
				instance.SetLayout(model, ++revision);
				check(pressedBeforeRevision && PreviewTestAccess::PressTarget(instance, drawHit) == 1.0,
					"layout-revision-releases-press");
				ok = paint() && ok;
				const bool pressedBeforeSuspend = instance.Press(drawHit);
				instance.Suspend();
				check(pressedBeforeSuspend && PreviewTestAccess::PressTarget(instance, drawHit) == 1.0,
					"suspend-releases-press");
				ok = paint() && ok;
				const auto penIds = visibleIds();
				const auto penBody = instance.Geometry().body;
				using Preset = BarButtonPresetEnum;
				const auto eraserBefore = PreviewTestAccess::SampleCollapse(instance, Preset::Eraser);
				check(instance.Activate(findHit(PreviewHitKind::Item, BarButtonId::Select))
					&& instance.ToolMode() == StateModeSelectEnum::IdtSelection, "activate-select");
				bool collapseInFlight = false;
				for (int i = 0; i < 40; ++i)
				{
					ok = paint() && ok;
					const auto eraser = PreviewTestAccess::SampleCollapse(instance, Preset::Eraser);
					if (eraserBefore && eraser)
						collapseInFlight |= eraser->opacity > 0 && eraser->opacity < 1
							&& eraser->x > (std::min)(eraserBefore->x, eraser->targetX)
							&& eraser->x < (std::max)(eraserBefore->x, eraser->targetX);
				}
				check(collapseInFlight, "select-collapse-intermediate");
				const auto selectIds = visibleIds();
				const auto selectBody = instance.Geometry().body;
				check(has(penIds, BarButtonId::Eraser) && has(penIds, BarButtonId::Geometry) && has(penIds, BarButtonId::Recall)
					&& !has(selectIds, BarButtonId::Eraser) && !has(selectIds, BarButtonId::Geometry) && !has(selectIds, BarButtonId::Recall)
					&& !has(selectIds, BarButtonId::Redo)
					&& selectBody.right - selectBody.left < penBody.right - penBody.left, "select-collapses");
				check(PreviewTestAccess::IsCollapsedTo(instance, Preset::Eraser, Preset::Draw)
					&& PreviewTestAccess::IsCollapsedTo(instance, Preset::Geometry, Preset::Draw)
					&& PreviewTestAccess::IsCollapsedTo(instance, Preset::Recall, Preset::Draw), "select-anchor-and-fade");
				const auto& gaps = instance.Geometry().gaps;
				check(std::none_of(gaps.begin(), gaps.end(), [&](const PreviewGap& gap)
					{
						const auto position = gap.position;
						if (position.segment != Segment::A1 || position.index >= model[Segment::A1].size()) return false;
						const auto& id = model[Segment::A1][position.index].Id;
						return id == BarButtonId::Eraser || id == BarButtonId::Geometry || id == BarButtonId::Recall || id == BarButtonId::Redo;
					}), "select-gaps-exclude-hidden");
				check(instance.Activate(findHit(PreviewHitKind::Item, BarButtonId::Draw))
					&& instance.ToolMode() == StateModeSelectEnum::IdtPen, "activate-draw");
				for (int i = 0; i < 40; ++i) ok = paint() && ok;
				check(visibleIds() == penIds, "pen-restores");
				check(PreviewTestAccess::ButtonLabel(instance, BarButtonPresetEnum::Draw)
					== ResolveDrawStyle(true, false, false, false).LocalizedLabel(I18n::getW, ShapeToolLabel), "draw-soft-pen");
				check(instance.Activate(findHit(PreviewHitKind::Item, BarButtonId::Eraser))
					&& instance.ToolMode() == StateModeSelectEnum::IdtEraser, "activate-eraser");
				ok = paint() && ok;
				check(instance.Activate(findHit(PreviewHitKind::Item, BarButtonId::Geometry))
					&& instance.ToolMode() == StateModeSelectEnum::IdtShape, "activate-geometry");
				ok = paint() && ok;
				const auto moreHit = findHit(PreviewHitKind::More);
				const bool morePressed = instance.Press(moreHit);
				instance.ReleasePress();
				check(morePressed && !instance.MoreExpanded() && instance.Activate(moreHit) && instance.MoreExpanded()
					&& instance.Activate(moreHit) && !instance.MoreExpanded(), "activate-more-toggle");
				instance.Activate(moreHit);
				for (int i = 0; i < 40; ++i) ok = paint() && ok;
				const auto closeHit = findHit(PreviewHitKind::Close);
				check(instance.Press(closeHit) && PreviewTestAccess::PressTarget(instance, closeHit) == ButtonPressScale,
					"press-close-scale-target");
				check(instance.SetClosePressed(false) && PreviewTestAccess::PressTarget(instance, closeHit) == 1.0
					&& instance.SetClosePressed(true) && PreviewTestAccess::PressTarget(instance, closeHit) == ButtonPressScale
					&& instance.MoreExpanded(), "close-visual-leave-and-reenter");
				instance.ReleasePress();
				check(PreviewTestAccess::PressTarget(instance, closeHit) == 1.0, "release-close-scale-target");

				// 通过设置页使用的输入状态机，跨越拖动阈值仍由 X 持有同一次按压。
				Setting::ComponentEditor::PreviewPressInput<BarContentInstance, PreviewHit> hostInput;
				bool inputDirty = false;
				auto xPoint = center(closeHit.rect);
				const auto outside = center(findHit(PreviewHitKind::More).rect);
				auto pressX = [&]
				{
					const auto hit = instance.HitTest(xPoint);
					return hostInput.Begin(instance, hit, 0, DragPointerKind::Mouse, xPoint, revision, 1)
						&& hostInput.CloseHeld() && PreviewTestAccess::PressTarget(instance, closeHit) == ButtonPressScale;
				};
				auto moveX = [&](D2D1_POINT_2F point, bool down = true, bool over = true)
				{
					const auto hit = instance.HitTest(point);
					inputDirty = false;
					return hostInput.Update(instance, 0, point, hit, over, down, inputDirty)
						&& hostInput.CloseHeld() && inputDirty;
				};
				auto releaseX = [&](D2D1_POINT_2F point, std::uint64_t currentRevision, bool over = true,
					std::optional<PreviewHit> afterDraw = {})
				{
					const auto presentedHit = instance.HitTest(point);
					return hostInput.Release(instance, 0, point, afterDraw.value_or(presentedHit), presentedHit, over, currentRevision, inputDirty)
						&& hostInput.drag.Phase() == DragPhase::Idle
						&& PreviewTestAccess::PressTarget(instance, closeHit) == 1.0;
				};
				check(instance.HitTest(outside).kind == PreviewHitKind::More
					&& std::hypot(outside.x - xPoint.x, outside.y - xPoint.y) >= 4.f, "host-close-outside-fixture");
				check(pressX(), "host-close-press");
				check(moveX(outside) && PreviewTestAccess::PressTarget(instance, closeHit) == 1.0
					&& instance.MoreExpanded(), "host-close-leave");
				check(moveX(xPoint) && PreviewTestAccess::PressTarget(instance, closeHit) == ButtonPressScale
					&& instance.MoreExpanded(), "host-close-reenter");
				check(moveX(xPoint, false) && PreviewTestAccess::PressTarget(instance, closeHit) == 1.0
					&& instance.MoreExpanded(), "host-close-up-releases-visual");
				inputDirty = false;
				check(releaseX(xPoint, revision) && !instance.MoreExpanded() && inputDirty, "host-close-release-inside");
				instance.SetMoreExpanded(true);
				for (int i = 0; i < 40; ++i) ok = paint() && ok;
				xPoint = center(findHit(PreviewHitKind::Close).rect);
				check(pressX() && moveX(outside) && releaseX(outside, revision) && instance.MoreExpanded(),
					"host-close-release-outside");
				check(pressX() && moveX(xPoint, true, false) && PreviewTestAccess::PressTarget(instance, closeHit) == 1.0
					&& releaseX(xPoint, revision, false) && instance.MoreExpanded(), "host-close-clipped-release");
				check(pressX() && releaseX(xPoint, revision + 1) && instance.MoreExpanded(),
					"host-close-stale-release");
				// 同一次抬起在绘制前后可以命中不同位置，X 只依据绘制前的结果。
				check(pressX() && releaseX(outside, revision, true, instance.HitTest(xPoint))
					&& instance.MoreExpanded(), "host-close-presented-outside");
				inputDirty = false;
				check(pressX() && releaseX(xPoint, revision, true, instance.HitTest(outside))
					&& !instance.MoreExpanded() && inputDirty, "host-close-presented-inside");
				instance.SetMoreExpanded(true);
				for (int i = 0; i < 40; ++i) ok = paint() && ok;
				xPoint = center(findHit(PreviewHitKind::Close).rect);
				const bool pressedForCancel = pressX();
				hostInput.Cancel(instance);
				check(pressedForCancel && hostInput.drag.Phase() == DragPhase::Idle
					&& PreviewTestAccess::PressTarget(instance, closeHit) == 1.0
					&& !releaseX(xPoint, revision) && instance.MoreExpanded(), "host-close-cancel");

				const auto keepOpenHit = findHit(PreviewHitKind::Item, BarComponentId::Control);
				const auto explorerHit = findHit(PreviewHitKind::Item, BarComponentId::Explorer);
				const auto inMore = [](const PreviewHit& hit) { return hit.position && hit.position->segment == Segment::More; };
				// 组件页预览：More 面板项不收起 More（便于连续拖入），只由 More 入口、X、打开属性面板与离页收起。
				check(inMore(keepOpenHit) && inMore(explorerHit)
					&& !instance.Activate(keepOpenHit) && instance.MoreExpanded()
					&& !instance.Activate(explorerHit) && instance.MoreExpanded(),
					"activate-more-item-keeps-open");
				check(closeHit.kind == PreviewHitKind::Close && instance.Activate(closeHit) && !instance.MoreExpanded(), "activate-close");
				instance.SetMoreExpanded(true);
				for (int i = 0; i < 40; ++i) ok = paint() && ok;
				const double openProgress = PreviewTestAccess::MoreProgress(instance);
				instance.CollapseMore();
				check(openProgress > 0.5 && !instance.MoreExpanded() && PreviewTestAccess::MoreProgress(instance) == 0
					&& paint() && PreviewTestAccess::MoreProgress(instance) == 0, "collapse-more-settles-immediately");
				instance.SetMoreExpanded(true);
				for (int i = 0; i < 40; ++i) ok = paint() && ok;
				if (mode == BarSizeMode::Compact)
				{
					auto hintVisible = [&]
					{
						const auto rect = PreviewTestAccess::HintBounds(instance);
						return rect.right > rect.left;
					};
					auto showMoreHint = [&]
					{
						const auto item = findHit(PreviewHitKind::Item, BarComponentId::Explorer);
						input.pointer = center(item.rect);
						++input.pointerSerial;
						ok = paint() && ok;
						const auto deadline = frame.hintDeadline;
						if (deadline) input.time = *deadline;
						ok = paint() && ok;
						return item.position && item.position->segment == Segment::More && deadline && hintVisible();
					};
					// 提示显示时抓起无关的 B1 项，立即观察清理，避免 Advance 的拖动门禁替被测分支清理。
					const Position b1{Segment::B1, model[Segment::B1].size() - 1};
					const bool shownBeforeCancel = showMoreHint();
					const bool liftedForCancel = instance.Lift(b1, revision);
					const bool shownOnCancel = hintVisible();
					instance.CancelLift();
					check(shownBeforeCancel && liftedForCancel && shownOnCancel && !hintVisible(),
						"cancel-lift-clears-visible-hint");
					// 放回的条目换新实例并播放加入动画，布局动画期间按规则不显示提示，先让动画结束。
					for (int i = 0; i < 40; ++i) ok = paint() && ok;
					const bool shownBeforePlace = showMoreHint();
					const bool liftedForPlace = instance.Lift(b1, revision);
					const bool shownOnPlace = hintVisible();
					const bool placed = liftedForPlace && instance.Place(model, b1, revision);
					check(shownBeforePlace && shownOnPlace && placed && !hintVisible(), "place-clears-visible-hint");
					for (int i = 0; i < 40; ++i) ok = paint() && ok;

					// 保留另一项，让 More 一直展开，避免面板收起的门禁掩盖旧提示。
					const auto hovered = findHit(PreviewHitKind::Item, BarComponentId::Explorer);
					input.pointer = D2D1::Point2F((hovered.rect.left + hovered.rect.right) / 2, (hovered.rect.top + hovered.rect.bottom) / 2);
					++input.pointerSerial;
					ok = paint() && ok;
					const auto deadline = frame.hintDeadline;
					if (deadline) input.time = *deadline;
					ok = paint() && ok;
					const auto shown = PreviewTestAccess::HintBounds(instance);
					check(hovered.position && hovered.position->segment == Segment::More && deadline && shown.right > shown.left,
						"more-item-hint-before-removal");
					model[Segment::More].erase(model[Segment::More].begin());
					instance.SetLayout(model, ++revision);
					ok = paint() && ok;
					const auto cleared = PreviewTestAccess::HintBounds(instance);
					check(instance.MoreExpanded() && !frame.hintDeadline && cleared.right == cleared.left,
						"more-item-hint-cleared-without-pointer-move");
					input.pointer.reset();
				}
				auto moreRows = [&]
				{
					std::vector<float> rows;
					for (const auto& item : instance.Geometry().items)
						if (item.position && item.position->segment == Segment::More
							&& std::find(rows.begin(), rows.end(), item.rect.top) == rows.end())
							rows.push_back(item.rect.top);
					return rows.size();
				};
				const auto priorRows = moreRows();
				// 11 项在大、小尺寸均比单行多两行；检查布局刚替换起的每一帧。
				model[Segment::More].resize(11, {BarComponentId::Explorer});
				instance.SetLayout(model, ++revision);
				bool grownPanelFits = true;
				float firstGrownBottom = 0;
				for (int i = 0; i < 40; ++i)
				{
					ok = paint() && ok;
					const auto panel = findHit(PreviewHitKind::Panel);
					if (i == 0) firstGrownBottom = frame.bounds.bottom;
					grownPanelFits &= panel.kind == PreviewHitKind::Panel && panel.rect.left >= frame.bounds.left
						&& panel.rect.right <= frame.bounds.right && panel.rect.top >= frame.bounds.top
						&& panel.rect.bottom <= frame.bounds.bottom && frame.extent.height <= input.height;
				}
				check(priorRows == 1 && moreRows() == priorRows + 2 && grownPanelFits, "more-grow-two-rows-fits-every-frame");
				check(firstGrownBottom >= frame.bounds.bottom, "more-grow-reserves-target-envelope-immediately");

				// 把可用高度降到稳定包络的一半，宽度和目标栏高保持原值，使高度成为唯一新增的限制。
				const double roomyHeight = input.height;
				const double roomyScale = frame.scale;
				const double roomyExtent = frame.extent.height;
				input.height = std::floor(roomyExtent / 2);
				bool heightScaleCapped = input.height > 0 && input.height < roomyExtent;
				bool constrainedPanelFits = true;
				for (int i = 0; i < 40; ++i)
				{
					ok = paint() && ok;
					const auto panel = findHit(PreviewHitKind::Panel);
					heightScaleCapped &= frame.scale > 0 && frame.scale <= roomyScale * 0.51;
					constrainedPanelFits &= panel.kind == PreviewHitKind::Panel && panel.rect.left >= frame.bounds.left
						&& panel.rect.right <= frame.bounds.right && panel.rect.top >= frame.bounds.top
						&& panel.rect.bottom <= frame.bounds.bottom && frame.extent.height <= input.height;
				}
				check(heightScaleCapped, "more-height-limits-scale-every-frame");
				check(constrainedPanelFits, "more-height-keeps-panel-in-frame");
				input.height = roomyHeight;
				model[Segment::More].resize(1);
				instance.SetLayout(model, ++revision);
				ok = paint() && ok;
				const Position lastMore{Segment::More, 0}, endB1{Segment::B1, model[Segment::B1].size()};
				const auto moved = Move(model, lastMore, endB1, catalog);
				const bool placedLast = moved && instance.Lift(lastMore, revision) && instance.Place(*moved, endB1, revision);
				check(placedLast && !instance.MoreExpanded(), "place-last-more-closes");
				const auto restored = placedLast ? Move(*moved, endB1, lastMore, catalog) : std::nullopt;
				ok = paint() && ok;
				const bool placedBack = restored && instance.Lift(endB1, revision) && instance.Place(*restored, lastMore, revision);
				ok = paint() && ok;
				check(placedBack && !instance.MoreExpanded() && findHit(PreviewHitKind::Panel).kind != PreviewHitKind::Panel,
					"place-more-item-back-stays-closed");

				instance.SetMoreExpanded(true);
				const bool expandedBeforeRebuild = instance.MoreExpanded();
				auto emptyMore = model;
				emptyMore[Segment::More].clear();
				instance.SetLayout(emptyMore, ++revision);
				check(expandedBeforeRebuild && !instance.MoreExpanded(), "rebuild-empty-more-clears-expanded");
				check(ok, "sandbox-render");
			}
		}

		void CheckPreviewPanelInput(PreviewInputs input, Report& report)
		{
			struct RestoreAnimation
			{
				bool enabled = UiAnimationEnabled;
				~RestoreAnimation() { UiAnimationEnabled = enabled; }
			} restore;
			UiAnimationEnabled = false;
			input.edgeLighting = input.dynamicLighting = false;
			auto model = Reset();
			model[Segment::More].push_back({BarComponentId::Explorer});
			BarContentInstance instance;
			constexpr std::uint64_t revision = 1;
			instance.SetLayout(model, revision);
			Setting::ComponentEditor::PreviewPressInput<BarContentInstance, PreviewHit> hostInput;
			Frame pixels;
			PreviewFrame frame;
			auto paint = [&]
			{
				input.time += std::chrono::milliseconds(20);
				frame = instance.Advance(input);
				return PaintPreview(instance, frame, FrameTargetKind::ExternalContext, 1200, 360, pixels);
			};
			auto findHit = [&](PreviewHitKind kind, const char* id) -> PreviewHit
			{
				for (const auto& hit : instance.Geometry().items)
					if (hit.kind == kind && (!id || (hit.position && model[hit.position->segment][hit.position->index].Id == id)))
						return hit;
				return {};
			};
			auto center = [](D2D1_RECT_F r) { return D2D1::Point2F((r.left + r.right) / 2, (r.top + r.bottom) / 2); };
			auto click = [&](PreviewHitKind kind, const char* id = nullptr)
			{
				if (!paint()) return false;
				const auto target = findHit(kind, id);
				if (target.kind != kind) return false;
				const auto point = center(target.rect);
				const auto hit = instance.HitTest(point);
				if (hit.kind != kind) return false;
				bool dirty = hostInput.Begin(instance, hit, 0, DragPointerKind::Mouse, point, revision, 1);
				return hostInput.Release(instance, 0, point, hit, hit, true, revision, dirty) && dirty;
			};

			const struct { const char* id; StateModeSelectEnum mode; PreviewPanel panel; } tools[]{
				{BarButtonId::Geometry, StateModeSelectEnum::IdtShape, PreviewPanel::Geometry},
				{BarButtonId::Eraser, StateModeSelectEnum::IdtEraser, PreviewPanel::Eraser},
				{BarButtonId::Draw, StateModeSelectEnum::IdtPen, PreviewPanel::Draw},
			};
			for (const auto& tool : tools)
			{
				const auto name = std::string("preview.host-panel.") + tool.id;
				report.Check(click(PreviewHitKind::Item, tool.id) && instance.ToolMode() == tool.mode
					&& instance.OpenPanel() == PreviewPanel::None, name + ".select");
				report.Check(click(PreviewHitKind::Item, tool.id) && instance.OpenPanel() == tool.panel, name + ".open");
				report.Check(click(PreviewHitKind::Item, tool.id) && instance.OpenPanel() == PreviewPanel::None, name + ".close");
			}

			// 显式使用无钩子的面板；先结束上一轮 Draw 的退场，再记录静止相机。
			instance.SetPanelHooks(PreviewPanel::Geometry, {});
			instance.SetToolMode(StateModeSelectEnum::IdtShape);
			report.Check(paint() && paint(), "preview.host-panel.stub-baseline");
			const auto closedPixels = pixels.bytes;
			const auto closedFrame = frame;
			report.Check(click(PreviewHitKind::Item, BarButtonId::Geometry) && instance.OpenPanel() == PreviewPanel::Geometry
				&& paint() && frame.scale == closedFrame.scale && frame.extent.width == closedFrame.extent.width
				&& frame.extent.height == closedFrame.extent.height && pixels.bytes == closedPixels
				&& instance.Geometry().panelItems.empty() && instance.Geometry().panelGaps.empty(),
				"preview.host-panel.stub-preserves-preview");
			report.Check(click(PreviewHitKind::Item, BarButtonId::Geometry) && instance.OpenPanel() == PreviewPanel::None,
				"preview.host-panel.stub-close");

			instance.SetToolMode(StateModeSelectEnum::IdtPen);
			report.Check(click(PreviewHitKind::More) && instance.MoreExpanded(), "preview.host-panel.open-more");
			report.Check(click(PreviewHitKind::Item, BarButtonId::Draw) && instance.OpenPanel() == PreviewPanel::Draw
				&& !instance.MoreExpanded(), "preview.host-panel.closes-more");
			report.Check(click(PreviewHitKind::More) && instance.MoreExpanded()
				&& instance.OpenPanel() == PreviewPanel::None, "preview.host-more.closes-panel");
			report.Check(click(PreviewHitKind::Item, BarButtonId::Draw) && instance.OpenPanel() == PreviewPanel::Draw,
				"preview.host-panel.reopen");
		}

		void CheckPreview(const HostScene& scene, Report& report, std::array<Frame,2>& lightSamples)
		{
			const auto assets = Pipeline::GetSharedAssets();
			PreviewInputs input;
			input.time = std::chrono::steady_clock::time_point{} + std::chrono::seconds(1);
			input.width = 1200; input.height = 360;
			input.writeFactory = assets.dwriteFactory.Get(); input.fonts = assets.fontCollection.Get();
			CheckPreviewColorTransitions(input,report);
			CheckPreviewProjection(input,report);
			CheckPreviewPanelInput(input,report);
			CheckPreviewReplica(input,report);
			const auto catalog = DesktopBarInstance().barButtonSet.GetLayoutCatalog();
			const auto point = [](D2D1_RECT_F r){ return D2D1::Point2F((r.left+r.right)/2,(r.top+r.bottom)/2); };
			auto check = [&](bool ok,const char* label, std::source_location where = std::source_location::current()){report.Check(ok,std::string(scene.name)+".preview."+label, {}, where);};
			for (const auto mode : {BarSizeMode::Large,BarSizeMode::Compact})
			{
				auto model = Reset(mode);
				model[Segment::B1].push_back({BarComponentId::Explorer});
				model[Segment::B1].push_back({BarComponentId::Explorer});
				BarContentInstance a,b,control;
				control.SetLayout(Reset(mode),9);
				a.SetLayout(model,7); b.SetLayout(Reset(mode),9);
				input.sizeMode = mode;
				const auto af = a.Advance(input);
				Frame plain, external, gdi;
				const bool painted = PaintPreview(a,af,FrameTargetKind::PlainBitmap,1200,360,plain)
					&& PaintPreview(a,af,FrameTargetKind::ExternalContext,1200,360,external,1)
					&& PaintPreview(a,af,FrameTargetKind::GdiCompatibleBitmap,1200,360,gdi);
				check(painted && plain.bytes == external.bytes && plain.bytes == gdi.bytes
					&& std::any_of(plain.bytes.begin(),plain.bytes.end(),[](BYTE v){return v != 0;}),"targets");
				Frame ghostPixels, bareGhost;
				const bool ghostDrawn = PaintPreview(a,af,FrameTargetKind::ExternalContext,1200,360,bareGhost,0,false,L"")
					&& PaintPreview(a,af,FrameTargetKind::ExternalContext,1200,360,ghostPixels,0,false,L"Hint");
				bool hintVisible = false;
				if (ghostDrawn && bareGhost.Valid() && ghostPixels.Valid())
					for (size_t i=3;i<ghostPixels.bytes.size();i+=4)
						if (bareGhost.bytes[i]==0 && ghostPixels.bytes[i]>64) { hintVisible=true; break; }
				check(hintVisible && ghostPixels.bytes[(180*1200+600)*4+3]>0 && ghostPixels.bytes[3]==0,"ghost-and-hint");
				auto& lightSample = lightSamples[static_cast<size_t>(mode)];
				if (!scene.dark) lightSample = plain;
				else check(lightSample.Valid() && lightSample.bytes!=plain.bytes,"theme-pixels");
				auto insideBudget = [](const Frame& image, const PreviewFrame& frame)
				{
					if (!image.Valid()) return false;
					for (unsigned y=0;y<image.height;++y)
						for (unsigned x=0;x<image.width;++x)
							if (image.bytes[(y*image.width+x)*4+3] &&
								(x==0 || y==0 || x+1==image.width || y+1==image.height ||
								 x+1<frame.bounds.left || x>frame.bounds.right || y+1<frame.bounds.top || y>frame.bounds.bottom))
								return false;
					return true;
				};
				check(insideBudget(plain,af),"shadow-bounds");
				if (!scene.dark && plain.Valid())
				{
					const auto body = a.Geometry().body;
					const auto x = static_cast<unsigned>((body.left+body.right)/2);
					auto alpha = [&](unsigned y){ return plain.bytes[(y*plain.width+x)*4+3]; };
					const auto bottom = static_cast<unsigned>(std::ceil(body.bottom));
					check(bottom+18<plain.height && alpha(bottom+1)>alpha(bottom+18),"shadow-decay");
				}
				const double realZoom = DesktopBarInstance().barStyle.configZoom;
				DesktopBarInstance().barStyle.configZoom = realZoom*1.5;
				Frame zoomed;
				const auto afterZoom = a.Advance(input);
				bool zoomOk = PaintPreview(a,afterZoom,FrameTargetKind::PlainBitmap,1200,360,zoomed);
				DesktopBarInstance().barStyle.configZoom = realZoom;
				check(zoomOk && zoomed.bytes==plain.bytes,"desktop-zoom-independent");
				check(PreviewTestAccess::OwnsInactiveActions(a), "clone-ownership");
				const auto initial = a.Geometry();
				// 固定相机为三个属性面板向上预留（本夹具无越界区），可用高度不足时缩放可低于目标栏高。
				check(initial.body.bottom-initial.body.top<=input.targetHeight+0.01 && af.extent.height<=input.height
					&& std::abs(initial.body.left+initial.body.right-input.width)<0.01,"scale-center");
				auto duplicate = std::find_if(initial.items.begin(),initial.items.end(),[](const PreviewHit& h)
					{ return h.position && h.position->segment == Segment::B1 && h.position->index == 1; });
				if (duplicate == initial.items.end()) {check(false,"duplicate"); continue;}
				auto source = a.HitTest(point(duplicate->rect));
				check(source.position && source.position->segment == Segment::B1 && source.position->index == 1,"duplicate-hit");
				if (!source.position) continue;
				auto other = input;
				other.width = 240;
				other.pointer = D2D1::Point2F(10,20); other.pointerSerial = 1;
				other.time += std::chrono::milliseconds(1);
				const auto bf = b.Advance(other);
				const auto cf = control.Advance(other);
				Frame before,after;
				check(PaintPreview(b,bf,FrameTargetKind::PlainBitmap,240,360,before) && bf.scale < af.scale
					&& b.Geometry().body.left >= 0 && b.Geometry().body.right <= 240,"narrow");
				Frame expected;
				check(PaintPreview(control,cf,FrameTargetKind::PlainBitmap,240,360,expected)
					&& expected.bytes == before.bytes,"control-first");
				if (b.Geometry().items.empty()) { check(false,"narrow-layout"); continue; }
				const auto bState = PreviewTestAccess::ButtonState(b);
				const auto bSerial = b.Renderer().FontFrameSerial();
				const auto bLight = b.Renderer().SnapshotFrameLighting();
				check(a.Lift(*source.position,7),"lift");
				auto local = input;
				local.time += std::chrono::milliseconds(16);
				local.pointer = D2D1::Point2F(100,90); local.pointerSerial = 3;
				a.SetMoreExpanded(true);
				auto advance = [&]
				{
					local.time += std::chrono::milliseconds(40);
					return a.Advance(local);
				};
				PreviewFrame moving;
				for (int i = 0; i < 24; ++i) moving = advance();
				check(PaintPreview(a,moving,FrameTargetKind::PlainBitmap,1200,360,after),"lift-render");
				check(a.Geometry().body.right-a.Geometry().body.left < initial.body.right-initial.body.left,"shrink");
				check(insideBudget(after,moving),"panel-bounds");
				auto query = [&](Position wanted)->std::optional<Position>
				{
					for (const auto& candidate : a.Geometry().gaps)
					{
						if (candidate.position.segment != wanted.segment || candidate.position.index != wanted.index) continue;
						for (const auto& gap : a.InsertionGaps(D2D1::Point2F((candidate.start.x+candidate.end.x)/2,
							(candidate.start.y+candidate.end.y)/2)))
							if (gap.position.segment == wanted.segment && gap.position.index == wanted.index) return gap.position;
					}
					return {};
				};
				auto panelHit = std::find_if(a.Geometry().items.begin(),a.Geometry().items.end(),
					[](const auto& h){return h.kind==PreviewHitKind::Close;});
				check(panelHit!=a.Geometry().items.end() && a.HitTest(point(panelHit->rect)).kind==PreviewHitKind::Close,"more-close");
				const auto gap = query({Segment::More,model[Segment::More].size()});
				const auto moved = gap ? Move(model,*source.position,*gap,catalog) : std::nullopt;
				check(moved && moved->operator[](Segment::More).back().Id == BarComponentId::Explorer
					&& !a.Place(*moved,*gap,6) && a.Place(*moved,*gap,7),"more-move");
				if (!moved) continue;
				a.SetLayout(*moved,8);
				moving = advance();
				check(PaintPreview(a,moving,FrameTargetKind::ExternalContext,1200,360,after),"place-render");
				const auto destination = query({Segment::B1,0});
				const auto inserted = destination ? Insert(*moved,BarComponentId::Explorer,*destination,catalog) : std::nullopt;
				check(inserted && (*inserted)[Segment::B1].size()==2 && a.Place(*inserted,*destination,8),"insert");
				// 模拟预览宿主切主题；恢复后对照另一实例之前的同一帧。
				Frame originalTheme;
				for (int step=0; step<24; ++step) moving = advance();
				const bool originalPainted = PaintPreview(a,moving,FrameTargetKind::PlainBitmap,1200,360,originalTheme);
				const auto surface = a.Geometry().body;
				DesktopBarInstance().barStyle.darkStyle = !scene.dark;
				auto opposite = advance();
				Frame themed;
				bool switched = PaintPreview(a,opposite,FrameTargetKind::PlainBitmap,1200,360,themed);
				DesktopBarInstance().barStyle.darkStyle = scene.dark;
				const size_t surfacePixel = (size_t(surface.top+2)*1200 + size_t((surface.left+surface.right)/2))*4;
				check(originalPainted && switched && originalTheme.Valid() && themed.Valid()
					&& std::memcmp(originalTheme.bytes.data()+surfacePixel,themed.bytes.data()+surfacePixel,3)!=0,"theme-switch");
				const auto light = b.Renderer().SnapshotFrameLighting();
				check(PreviewTestAccess::ButtonState(b)==bState && b.Renderer().FontFrameSerial()==bSerial && light.cursorLight.x==bLight.cursorLight.x
					&& light.primaryLight.y==bLight.primaryLight.y && b.Geometry().frameId==bf.frameId
					&& PaintPreview(b,bf,FrameTargetKind::ExternalContext,240,360,after) && before.bytes==after.bytes,"independent");
				for (unsigned step = 0; step < 3; ++step)
				{
					other.time += std::chrono::milliseconds(15);
					other.pointer = point(b.Geometry().items.front().rect);
					++other.pointerSerial;
					const auto actualFrame = b.Advance(other);
					a.Advance(local);
					const auto controlFrame = control.Advance(other);
					check(PaintPreview(control,controlFrame,FrameTargetKind::PlainBitmap,240,360,expected)
						&& PaintPreview(b,actualFrame,FrameTargetKind::ExternalContext,240,360,after)
						&& after.bytes == expected.bytes && PreviewTestAccess::ButtonState(b)==PreviewTestAccess::ButtonState(control)
						&& b.Renderer().FontFrameSerial()==control.Renderer().FontFrameSerial(),"interleaved-frame");
				}
				local.pointer.reset();
				local.iconOrder = 3;
				a.SetMoreExpanded(false);
				for (int i=0;i<24;++i) moving = advance();
				check(PaintPreview(a,moving,FrameTargetKind::PlainBitmap,1200,360,after),"rtl-render");
				const auto restored = a.Geometry();
				if (restored.items.empty()) { check(false,"rtl-layout"); continue; }
				auto find = [](const PreviewGeometry& geometry, PreviewHitKind kind)
				{
					return std::find_if(geometry.items.begin(),geometry.items.end(),[&](const auto& h){return h.kind==kind;});
				};
				check(find(restored,PreviewHitKind::Panel)==restored.items.end()
					&& restored.items.front().rect.left > restored.items.back().rect.right,"rtl-folded");
				auto target = restored.items.front();
				check(target.position && a.Lift(*target.position,8),"rtl-lift");
				for (int i=0;i<3;++i) moving = advance();
				check(PaintPreview(a,moving,FrameTargetKind::PlainBitmap,1200,360,after) &&
					a.Geometry().body.left > restored.body.left,"lift-in-flight");
				a.CancelLift();
				for (int i=0;i<24;++i) moving = advance();
				check(PaintPreview(a,moving,FrameTargetKind::PlainBitmap,1200,360,after)
					&& std::abs(a.Geometry().body.left-restored.body.left)<0.01,"cancel");
				if (a.Geometry().items.empty()) { check(false,"cancel-layout"); continue; }
				const auto confirmed = a.Geometry().frameId;
				local.pointer = point(a.Geometry().items.front().rect);
				++local.pointerSerial;
				const auto hover = advance();
				// 悬停提示与真实主栏一致，只在小尺寸显示。
				check(hover.hintDeadline.has_value() == (mode == BarSizeMode::Compact),"hover-deadline");
				if (hover.hintDeadline)
				{
					local.time = *hover.hintDeadline - std::chrono::milliseconds(1);
					const auto early = a.Advance(local);
					Frame earlyPixels, shownPixels;
					check(early.hintDeadline && PaintPreview(a,early,FrameTargetKind::PlainBitmap,1200,360,earlyPixels),"hover-499ms");
					local.time += std::chrono::milliseconds(1);
					const auto due = a.Advance(local);
					auto differsAt = [&](int x,int y) {
						if (!earlyPixels.Valid() || !shownPixels.Valid() || x<0 || y<0 || x>=1200 || y>=360) return false;
						const size_t offset = (size_t(y)*1200+x)*4;
						return std::memcmp(earlyPixels.bytes.data()+offset,shownPixels.bytes.data()+offset,4)!=0;
					};
					const auto hint = PreviewTestAccess::HintBounds(a);
					check(!due.hintDeadline && PaintPreview(a,due,FrameTargetKind::PlainBitmap,1200,360,shownPixels)
						&& shownPixels.bytes!=earlyPixels.bytes && differsAt(int(hint.left+4),int((hint.top+hint.bottom)/2))
						&& !differsAt(1,1) && insideBudget(shownPixels,due),"hover-500ms");
					local.mouse = false;
					check(!advance().hintDeadline,"touch");
				}
				auto previous = a.Geometry().frameId;
				FrameTarget unbound;
				moving = advance();
				check(FAILED(a.Draw(unbound,moving)),"invalid-target");
				local.width = 600;
				moving = advance();
				check(PaintPreview(a,moving,FrameTargetKind::ExternalContext,600,360,after,0,true),"end-draw-failed");
				a.Complete(PreviewPlan{confirmed},true);
				check(a.Geometry().frameId==previous,"failed-frame");
			}
		}

		void CheckWhiteboardDevicePixels(Report& report, bool hardware, int themeMode)
		{
			using namespace Inkeys::Drawing::Draw3;
			const std::string name = std::string(hardware ? "whiteboard.pixels.hardware." : "whiteboard.pixels.warp.")
				+ (themeMode == ThemeModeLight ? "light." : "dark.");
			SetThemeMode(themeMode);
			SetSizeMode(static_cast<int>(BarSizeMode::Large));
			SetResidentOpacity(ResidentBackgroundOpacityThemeDefault, ResidentContentOpacityDefault);
			InitializeBarStyle(DesktopBarInstance());
			GraphicsDeviceResources gpu;
			if (!InitializeGraphicsDevice(gpu, hardware, false))
			{
				if (hardware) report.Check(false, name + "device");
				else report.text << "SKIP " << name << "WARP unavailable\n";
				return;
			}
			if (!gpu.d2dContext) { report.Check(false, name + "draw3-context"); return; }

			// 和 S3a 相同，在同一适配器上建立独立参照设备；参照 D2D 设备由 UI3 工厂创建。
			Pipeline::DeviceEpoch reference;
			const HRESULT created = D3D11CreateDevice(hardware ? gpu.adapter.Get() : nullptr,
				hardware ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
				&gpu.featureLevel, 1, D3D11_SDK_VERSION, &reference.d3dDevice, &reference.featureLevel, &reference.immediateContext);
			const auto assets = Pipeline::GetSharedAssets();
			ComPtr<ID2D1DeviceContext> referenceDc;
			if (FAILED(created) || FAILED(reference.d3dDevice.As(&reference.dxgiDevice))
				|| !assets.d2dFactory || FAILED(assets.d2dFactory->CreateDevice(reference.dxgiDevice.Get(), &reference.d2dDevice))
				|| FAILED(reference.d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &referenceDc)))
			{ report.Check(false, name + "reference-device"); return; }
			reference.generation = Pipeline::GetDeviceEpoch().generation + 1;
			struct Options
			{
				bool animation = UiAnimationEnabled, lighting = BarUiDynamicEdgeLightingEnabled;
				~Options() { UiAnimationEnabled = animation; BarUiDynamicEdgeLightingEnabled = lighting; }
			} options;
			UiAnimationEnabled = false;
			BarUiDynamicEdgeLightingEnabled = false;
			const auto time = std::chrono::steady_clock::now();
			using PagePair = Inkeys::UI::PageControl::WhiteboardPages;
			struct Capture { Frame pixels; RECT body{}, bounds{}; };
			const auto capture = [&](ID2D1DeviceContext* dc, std::uint64_t generation, unsigned scene, Capture& out)
			{
				constexpr RECT client{0,0,2400,1000};
				HostedBarFrame main;
				auto owner = std::make_unique<BarUISetClass>(BarInstancePolicy::Whiteboard());
				PagePair pages;
				owner->SyncHostedStyle();
				if (scene < 2)
				{
					owner->barButtonSet.PresetInitialization();
					owner->barButtonSet.RegisterBuiltInComponents();
					owner->barButtonSet.Load();
					owner->barState.fold = false;
					owner->barState.widgetPosition.mainBar = true;
					owner->barState.drawAttribute = scene == 1;
					owner->PublishExternalRenderSnapshot();
					Pipeline::FrameContext context{};
					context.assets = assets;
					context.frameTime = time;
					if (owner->RenderExternalFrame(context, client, std::chrono::milliseconds(16), &main)
						!= Pipeline::FrameResult::Continue || !main.paint) return false;
					out.body = main.body;
					IntersectRect(&main.bounds, &main.bounds, &client);
					out.bounds = main.bounds;
				}
				else
				{
					pages.Update(2, 5, false, 0x123b32, 0, false, 1);
					out.bounds = pages.Prepare(scene - 2, {0,0,305,80}, 1.0f, BarSizeMode::Large, time);
				}
				const LONG width = out.bounds.right-out.bounds.left, height = out.bounds.bottom-out.bounds.top;
				if (width <= 0 || height <= 0) return false;
				const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
					D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
				ComPtr<ID2D1Bitmap1> bitmap;
				if (FAILED(dc->CreateBitmap(D2D1::SizeU(width,height), nullptr, 0, &props, &bitmap))) return false;
				dc->SetTarget(bitmap.Get());
				dc->SetDpi(96,96);
				dc->SetTransform(D2D1::IdentityMatrix());
				dc->BeginDraw();
				dc->Clear(D2D1::ColorF(0,0.f));
				HRESULT hr = scene < 2 ? main.paint(dc, generation) : pages.Draw(scene - 2, dc, generation, time);
				const HRESULT end = dc->EndDraw();
				if (SUCCEEDED(hr)) hr = end;
				dc->SetTarget(nullptr);
				if (scene < 2) owner->CompleteExternalFrame(hr, false);
				else pages.DrawEnded(scene - 2, hr);
				return SUCCEEDED(hr) && ReadBitmap(dc, bitmap.Get(), out.pixels);
			};
			const char* names[]{"body","draw-panel","left-page","right-page"};
			Capture closed;
			for (unsigned scene = 0; scene != 4; ++scene)
			{
				Capture expected, actual;
				const bool captured = capture(referenceDc.Get(), reference.generation, scene, expected)
					&& capture(gpu.d2dContext.Get(), gpu.d2dGeneration, scene, actual);
				bool painted = false;
				if (captured)
				{
					for (UINT y=0; y<actual.pixels.height && !painted; ++y)
						for (UINT x=0; x<actual.pixels.width && !painted; ++x)
						{
							const POINT point{actual.bounds.left + static_cast<LONG>(x), actual.bounds.top + static_cast<LONG>(y)};
							if (scene == 0 && !PtInRect(&actual.body,point)) continue;
							if (scene == 1)
							{
								if (PtInRect(&actual.body,point)) continue;
								if (PtInRect(&closed.bounds,point) && closed.pixels.Valid())
								{
									const auto index = static_cast<size_t>(point.y-closed.bounds.top)*closed.pixels.width
										+ static_cast<size_t>(point.x-closed.bounds.left);
									if (closed.pixels.bytes[index*4 + 3]) continue;
								}
							}
							painted = actual.pixels.bytes[(static_cast<size_t>(y)*actual.pixels.width + x)*4 + 3] != 0;
						}
				}
				// 相同适配器、96 DPI、固定时钟和预乘 BGRA8，共用字库与设备无关绘制输入，逐字节比较。
				report.Check(captured && painted && EqualRect(&actual.bounds,&expected.bounds)
					&& actual.pixels.bytes == expected.pixels.bytes, name + names[scene],
					captured ? Difference(expected.pixels, actual.pixels) : "draw/readback failed");
				if (scene == 0 && captured) closed = std::move(actual);
			}
		}

		void CheckWhiteboardStateDeadlines(Report& report)
		{
			const RECT previousTile{475, 600, 1445, 1087};
			const auto empty = ResolveWhiteboardDrawRect(previousTile, {}, false);
			report.Check(IsRectEmpty(&empty), "bar.hosted.empty.motion");
			for (const RECT required : {RECT{379,664,1349,1087}, RECT{475,504,1445,991},
				RECT{571,696,1541,1183}, RECT{540,800,1200,1024}})
			{
				const auto draw = ResolveWhiteboardDrawRect(previousTile, required, false);
				const auto repeat = ResolveWhiteboardDrawRect(draw, required, false);
				const auto settled = ResolveWhiteboardDrawRect(draw, required, true);
				RECT overlap{};
				report.Check(IntersectRect(&overlap, &draw, &required) && EqualRect(&overlap, &required)
					&& draw.right - draw.left == 970 && draw.bottom - draw.top == 487
					&& EqualRect(&draw, &repeat) && EqualRect(&settled, &required), "bar.hosted.stable.rectangle");
			}
			using namespace Inkeys::Drawing::Draw3;
			using Clock = std::chrono::steady_clock;
			auto worker = CreateOffscreenInteractionWorker();
			if (!worker) { report.Check(false,"bar.hosted.deadline.worker"); return; }
			WhiteboardControlsHost host([] {});
			Layers::LayerTable table;
			auto& layer = table.Ensure(Layers::LayerKind::Controls);
			const auto epoch = Pipeline::GetDeviceEpoch();
			constexpr SIZE wide{4096,1080}, narrow{64,1080};
			double now = 0;
			const auto stage = [&](SIZE size) {
				now += 1;
				layer.clock.active = true;
				layer.clock.nextDue = now + 60000;
				host.Prepare(layer,size,1,2,4,false,0xffffff,0,false,1,now);
				return layer.clock.Due(now);
			};
			const auto admit = [&](double budgetMs) {
				// 与生产 PrepareWorkUnit 同一估算：有推进需求时按全部块，否则按待重画块。
				std::vector<size_t> dirty;
				for (size_t i = 0; i < layer.tiles.size(); ++i)
					if (layer.advanceRequested || layer.tiles[i].redraw) dirty.push_back(i);
				return Layers::AdmitLayerBatch(table.workBudget[static_cast<size_t>(Layers::LayerKind::Controls)],
					false,layer.withdrawingHit,now,now + budgetMs,0,dirty);
			};
			// 每次受理都实际画出候选位图，EndDraw 成功才提交整批并让宿主更新已呈现版本。
			const auto present = [&](bool succeed = true) {
				if (!host.BeginBatch(layer)) return false;
				const auto result = table.Submit([&](const auto&, bool) {
					for (size_t i = 0; i < layer.tiles.size(); ++i)
					{
						const auto bounds = layer.tiles[i].bounds;
						FrameTarget bitmap(FrameTargetKind::PlainBitmap);
						if (FAILED(bitmap.Ensure(epoch,bounds.right-bounds.left,bounds.bottom-bounds.top))) return false;
						auto* dc = bitmap.DeviceContext();
						dc->BeginDraw();
						dc->Clear(D2D1::ColorF(0,0.f));
						const HRESULT drawn = host.Paint(i,dc,epoch.generation);
						const HRESULT ended = dc->EndDraw();
						const HRESULT hr = FAILED(drawn) ? drawn : ended;
						host.DrawEnded(i,hr);
						if (FAILED(hr)) return false;
					}
					return true;
				}, [succeed] { return succeed; });
				if (!succeed)
				{
					host.Discard();
					return result == Layers::SubmitResult::Retry;
				}
				if (result != Layers::SubmitResult::Accepted) return false;
				host.Accept(layer);
				return true;
			};
			const auto await = [](auto condition) {
				const auto limit = Clock::now() + std::chrono::seconds(5);
				while (!condition())
				{
					if (Clock::now() >= limit) return false;
					std::this_thread::yield();
				}
				return true;
			};
			const auto changePanel = [&](bool open) {
				host.RequestDrawPanel(open);
				return await([&] { return bool(host.PublishedPanelMask() & BarPanelMask(BarPanelId::DrawAttribute)) == open; });
			};

			const bool ready = stage(wide) && present() && layer.tiles.size() == 3 && host.AcceptedHitVersion();
			report.Check(ready,"bar.hosted.deadline.visible-baseline");
			if (!ready) return;
			const Layers::LayerTable nextTarget;
			report.Check(host.VisibleHitVersion(table.Committed(Layers::LayerKind::Controls)) == host.AcceptedHitVersion() &&
				!host.VisibleHitVersion(nextTarget.Committed(Layers::LayerKind::Controls)),
				"bar.hosted.deadline.hits-follow-displayed-target");
			const bool opened = changePanel(true) && stage(wide) && !layer.withdrawingHit && !admit(0) && admit(100) && present();
			report.Check(opened,"bar.hosted.deadline.panel-open-obeys-budget");
			if (!opened) return;
			const bool closed = changePanel(false) && stage(wide) && layer.withdrawingHit && admit(0) && present();
			report.Check(closed,"bar.hosted.deadline.panel-close-withdraws");
			if (!closed) return;
			const auto priorHits = host.AcceptedHitVersion();
			const bool rejectedHide = stage(narrow) && layer.withdrawingHit && admit(0) && present(false)
				&& host.AcceptedHitVersion() == priorHits;
			report.Check(rejectedHide,"bar.hosted.deadline.pager-hide-rejected");
			const bool hidden = rejectedHide && stage(narrow) && layer.withdrawingHit && admit(0) && present() && layer.tiles.size() == 2;
			report.Check(hidden,"bar.hosted.deadline.pager-hide-withdraws");
			if (!hidden) return;
			const bool shown = stage(wide) && !layer.withdrawingHit && !admit(0) && admit(100) && present() && layer.tiles.size() == 3;
			report.Check(shown,"bar.hosted.deadline.pager-show-obeys-budget");
			if (!shown) return;
			const auto previous = host.AcceptedHitVersion();
			const bool frozen = await([&] { return host.Freeze(); }) && stage(wide) && layer.tiles.empty()
				&& layer.withdrawingHit && admit(0) && host.AcceptedHitVersion() == previous && present()
				&& host.AcceptedHitVersion() == 0;
			report.Check(frozen,"bar.hosted.deadline.freeze-withdraws-on-commit");
		}

		// 白板三块各走自己的表面帧管线（任务 12-06 D）：翻页加载转圈期间不连带重画主栏块，
		// 主栏面板动画期间不连带重画翻页块。按块统计 BeginBatch 给出的 redraw 次数。
		void CheckWhiteboardPagerIndependence(Report& report)
		{
			using namespace Inkeys::Drawing::Draw3;
			using Clock = std::chrono::steady_clock;
			struct Options
			{
				bool animation = UiAnimationEnabled, edge = BarUiEdgeLightingEnabled, dynamic = BarUiDynamicEdgeLightingEnabled;
				~Options() { UiAnimationEnabled = animation; BarUiEdgeLightingEnabled = edge; BarUiDynamicEdgeLightingEnabled = dynamic; }
			} options;
			// 转圈需要动画；关闭边缘光：光源随主栏变化时翻页的受光重画属于光照合同，不在本用例范围。
			UiAnimationEnabled = true;
			BarUiEdgeLightingEnabled = false;
			BarUiDynamicEdgeLightingEnabled = false;
			auto worker = CreateOffscreenInteractionWorker();
			if (!worker) { report.Check(false,"bar.hosted.pager-independence.worker"); return; }
			WhiteboardControlsHost host([] {});
			Layers::LayerTable table;
			auto& layer = table.Ensure(Layers::LayerKind::Controls);
			const auto epoch = Pipeline::GetDeviceEpoch();
			constexpr SIZE wide{4096,1080};
			double now = 0;
			const auto stage = [&](bool switching) {
				now += 1;
				host.Prepare(layer,wide,1,2,4,switching,0xffffff,0,false,1,now);
			};
			std::array<int,3> redraws{};
			bool trackMotion = false;
			RECT firstMotion{};
			int motionFrames = 0, lateChanges = 0;
			// 与生产同序：开批次后按块计划光栅；无需光栅的块以 S_FALSE 收尾，层表受理后宿主受理命中。
			const auto present = [&] {
				if (!host.BeginBatch(layer)) return false;
				for (size_t i = 0; i < layer.tiles.size() && i < redraws.size(); ++i) redraws[i] += layer.tiles[i].redraw;
				if (trackMotion && !layer.tiles.empty() && layer.tiles.front().capacityAnimating)
				{
					const auto& bar = layer.tiles.front();
					if (!motionFrames++) firstMotion = bar.bounds;
					else if (!EqualRect(&firstMotion, &bar.bounds)) ++lateChanges;
				}
				const auto result = table.Submit([&](const auto&, bool) {
					for (size_t i = 0; i < layer.tiles.size(); ++i)
					{
						if (!layer.tiles[i].redraw) { host.DrawEnded(i,S_FALSE); continue; }
						const auto bounds = layer.tiles[i].bounds;
						FrameTarget bitmap(FrameTargetKind::PlainBitmap);
						if (FAILED(bitmap.Ensure(epoch,bounds.right-bounds.left,bounds.bottom-bounds.top))) return false;
						auto* dc = bitmap.DeviceContext();
						dc->BeginDraw();
						dc->Clear(D2D1::ColorF(0,0.f));
						const HRESULT drawn = host.Paint(i,dc,epoch.generation);
						const HRESULT ended = dc->EndDraw();
						const HRESULT hr = FAILED(drawn) ? drawn : ended;
						host.DrawEnded(i,hr);
						if (FAILED(hr)) return false;
					}
					return true;
				}, [] { return true; });
				if (result == Layers::SubmitResult::Accepted) host.Accept(layer);
				return result == Layers::SubmitResult::Accepted || result == Layers::SubmitResult::Unchanged;
			};
			// 每约 16 ms 一批（批次按实际时刻推进动画）。
			const auto run = [&](Clock::duration span) {
				redraws = {};
				const auto end = Clock::now() + span;
				while (Clock::now() < end)
				{
					if (!present()) return false;
					std::this_thread::sleep_for(std::chrono::milliseconds(16));
				}
				return true;
			};
			// 等到三块连续数批都不再重画（入场与收尾动画结束）。
			const auto settle = [&] {
				const auto limit = Clock::now() + std::chrono::seconds(5);
				for (int idle = 0; idle < 3;)
				{
					if (Clock::now() >= limit || !run(std::chrono::milliseconds(1))) return false;
					idle = redraws == std::array<int,3>{} ? idle + 1 : 0;
				}
				return true;
			};
			stage(false);
			const bool ready = settle() && layer.tiles.size() == 3;
			report.Check(ready,"bar.hosted.pager-independence.baseline");
			if (!ready) return;
			// 翻页加载转圈（500 ms 延迟后出现并持续旋转）：只有翻页块重画。
			stage(true);
			const bool spinning = run(std::chrono::milliseconds(1200));
			report.Check(spinning && redraws[0] == 0 && redraws[1] > 0,"bar.hosted.pager-independence.loading-skips-bar",
				"bar=" + std::to_string(redraws[0]) + " left=" + std::to_string(redraws[1]));
			stage(false);
			if (!settle()) { report.Check(false,"bar.hosted.pager-independence.loading-settles"); return; }
			// 主栏面板展开动画：只有主栏块重画。
			host.RequestDrawPanel(true);
			const auto opened = Clock::now() + std::chrono::seconds(5);
			while (!(host.PublishedPanelMask() & BarPanelMask(BarPanelId::DrawAttribute)) && Clock::now() < opened)
				std::this_thread::yield();
			stage(false);
			trackMotion = true;
			const bool animated = (host.PublishedPanelMask() & BarPanelMask(BarPanelId::DrawAttribute))
				&& run(std::chrono::milliseconds(600));
			trackMotion = false;
			report.Check(motionFrames > 1 && !lateChanges, "bar.hosted.stable.draw",
				"frames=" + std::to_string(motionFrames) + " lateChanges=" + std::to_string(lateChanges));
			report.Check(animated && redraws[0] > 0 && redraws[1] == 0 && redraws[2] == 0,
				"bar.hosted.pager-independence.panel-skips-pagers",
				"bar=" + std::to_string(redraws[0]) + " left=" + std::to_string(redraws[1]) + " right=" + std::to_string(redraws[2]));
		}

		// 用正式的托管批次与层表提交重放白板反向。只给动画传采样时刻，容量回收仍取宿主发布的期限。
		void CheckWhiteboardDrawReverse(Report& report)
		{
			using namespace Inkeys::Drawing::Draw3;
			using Clock = std::chrono::steady_clock;
			struct Restore
			{
				double speed = UiAnimationSpeedRate, zoom = config.UI.Bar.Zoom2.load();
				int base = config.UI.Bar.UseTaskbarHeightAsScaleBase.load(), size = DesktopBarInstance().barStyle.requestedSizeMode.load();
				bool debug = BarUiDebugModeEnabled;
				~Restore()
				{
					UiAnimationSpeedRate = speed;
					config.UI.Bar.Zoom2 = zoom;
					config.UI.Bar.UseTaskbarHeightAsScaleBase = base;
					SetSizeMode(size);
					BarUiDebugModeEnabled = debug;
				}
			} restore;
			UiAnimationSpeedRate = 1;
			config.UI.Bar.Zoom2 = 1;
			config.UI.Bar.UseTaskbarHeightAsScaleBase = static_cast<int>(Inkeys::Display::UiScaleBaseMode::Dpi);
			SetSizeMode(static_cast<int>(BarSizeMode::Large));
			BarUiDebugModeEnabled = false;
			const auto epoch = Pipeline::GetDeviceEpoch();
			auto worker = CreateOffscreenInteractionWorker();
			if (!worker) { report.Check(false, "bar.hosted.reverse.worker"); return; }
			const auto await = [](const auto& ready) {
				const auto end = Clock::now() + std::chrono::seconds(5);
				while (!ready())
				{
					if (Clock::now() >= end) return false;
					std::this_thread::yield();
				}
				return true;
			};
			const auto same = [](SIZE a, SIZE b) { return a.cx == b.cx && a.cy == b.cy; };
			// 400 ms 开启动画的 Back 峰值约在 260 ms。另用奇数宽度覆盖左翻页限位和半像素居中。
			struct Sample { SIZE client; double dpi; int reverseMs; bool clamped = false; };
			constexpr Sample samples[]{
				{{2880,1920},2,354}, {{2880,1920},2,244}, {{2880,1920},2,260}, {{2880,1920},2,276},
				{{1681,800},1.5,354,true}, {{1921,1080},1.25,354}};
			for (const auto& [client, dpi, reverseMs, clamped] : samples)
			{
				const auto name = std::format("bar.hosted.reverse.{}.{}", std::lround(dpi * 100), reverseMs);
				WhiteboardControlsHost host([] {});
				PresentationTarget scene;
				auto& table = scene.upperLayers;
				auto& layer = table.Ensure(Layers::LayerKind::Controls);
				const auto& displayed = table.Committed(Layers::LayerKind::Controls);
				const auto start = Clock::now();
				FrameTarget target(FrameTargetKind::PlainBitmap), left(FrameTargetKind::PlainBitmap), right(FrameTargetKind::PlainBitmap);
				const auto panel = [&](bool open) {
					host.RequestDrawPanel(open);
					return await([&] { return bool(host.PublishedPanelMask() & BarPanelMask(BarPanelId::DrawAttribute)) == open; });
				};
				const auto prepare = [&](SIZE size, double scale, double now) {
					host.Prepare(layer,size,scale,2,4,false,0xffffff,0,false,1,now,{37,-15});
				};
				int accepted = 0, growths = 0, rejected = 0, retries = 0;
				const auto submit = [&](int ms, bool reject = false) {
					const auto hits = host.AcceptedHitVersion(), prior = displayed.revision;
					if (!host.BeginBatch(layer,nullptr,start + std::chrono::milliseconds(ms)) || layer.tiles.empty()) return false;
					auto& bar = layer.tiles.front();
					// 离屏层表没有 presenter，使用生产 Viewport 策略解析本批下限和预约。
					const SIZE required{(std::max)(bar.bounds.right-bar.bounds.left,bar.capacityFloor.cx),
						(std::max)(bar.bounds.bottom-bar.bounds.top,bar.capacityFloor.cy)};
					bar.capacity = ResolveSurfaceCapacity({bar.capacity,required,bar.capacityReserve,
						static_cast<SurfaceCapacityPolicy>(bar.capacityPolicy),layer.sleep.sleeping || bar.debug.finalFrame,bar.capacityAnimating});
					const bool grew = !displayed.tiles.empty() && (bar.capacity.cx > displayed.tiles.front().capacity.cx
						|| bar.capacity.cy > displayed.tiles.front().capacity.cy);
					bool barPainted = false;
					const bool retry = table.NeedsRebuild();
					const auto result = table.Submit([&](const auto&, bool) {
						for (size_t i = 0; i < layer.tiles.size(); ++i)
						{
							const auto& tile = layer.tiles[i];
							if (!retry && i < displayed.tiles.size() && !Layers::TileNeedsRaster(tile,displayed.tiles[i]))
							{
								host.DrawEnded(i,S_FALSE);
								continue;
							}
							auto& bitmap = i == 0 ? target : i == 1 ? left : right;
							const SIZE size = i ? SIZE{tile.bounds.right-tile.bounds.left,tile.bounds.bottom-tile.bounds.top} : bar.capacity;
							if (FAILED(bitmap.Ensure(epoch,size.cx,size.cy))) return false;
							auto* dc = bitmap.DeviceContext();
							dc->BeginDraw();
							dc->Clear(D2D1::ColorF(0,0.f));
							const HRESULT draw = host.Paint(i,dc,epoch.generation);
							const HRESULT end = dc->EndDraw();
							const HRESULT hr = FAILED(draw) ? draw : end;
							host.DrawEnded(i,hr);
							if (FAILED(hr)) return false;
							if (!i) barPainted = true;
						}
						return true;
					}, [reject] { return !reject; });
					if (reject || result != Layers::SubmitResult::Accepted)
					{
						host.Discard(false);
						++rejected;
						return reject && barPainted && result == Layers::SubmitResult::Retry && displayed.revision == prior
							&& host.AcceptedHitVersion() == hits && host.VisibleHitVersion(displayed) == hits;
					}
					host.Accept(layer);
					++accepted;
					retries += retry;
					growths += grew;
					return host.AcceptedHitVersion() > hits && host.VisibleHitVersion(displayed) == host.AcceptedHitVersion();
				};
				// 与最小化恢复相同，解冻首批必须落定；真实交互 worker 发布绘制属性开合。
				if (!await([&] { return host.Freeze(); }) || !await([&] { return host.Resume(); }))
				{ report.Check(false, name + ".resume"); return; }
				prepare(client,dpi,0);
				POINT anchor{};
				if (!submit(0) || !host.TestBarPoint(0,anchor) || host.InstanceHit(anchor) != 1)
				{ report.Check(false, name + ".baseline"); return; }
				const auto closed = displayed.tiles.front();
				const auto& body = closed.mainBarBody;
				const auto centeredLeft = (client.cx - (body.right-body.left)) / 2;
				report.Check(clamped ? (displayed.tiles.size() == 2 && body.left > centeredLeft)
					: (displayed.tiles.size() == 3 && body.left == centeredLeft), name + ".pager-clamp");
				if (!panel(true)) { report.Check(false, name + ".open"); return; }
				prepare(client,dpi,1);
				if (!submit(16)) { report.Check(false, name + ".first"); return; }
				const auto first = displayed.tiles.front();
				const ComPtr<ID2D1Bitmap1> firstBitmap(target.TargetBitmap());
				const POINT blank{anchor.x, (first.bounds.top+closed.bounds.top)/2};
				Frame pixels;
				report.Check(first.capacityAnimating && first.bounds.top < blank.y && blank.y < closed.bounds.top
					&& PtInRect(&first.bounds,blank) && host.InstanceHit(blank) == 0
					&& ReadBitmap(target.DeviceContext(),target.TargetBitmap(),pixels)
					&& pixels.bytes[((blank.y-first.bounds.top)*pixels.width + blank.x-first.bounds.left)*4+3] == 0,
					name + ".transparent");
				int moving = 0, shifted = 0, late = 0, replaced = 0;
				const auto step = [&](int ms) {
					prepare(client,dpi,layer.clock.active ? layer.clock.nextDue : 1+ms);
					if (!submit(16+ms)) return false;
					const auto& bar = displayed.tiles.front();
					if (bar.capacityAnimating)
					{
						++moving;
						shifted += !EqualRect(&first.bounds,&bar.bounds);
					}
					late += !same(bar.capacity,first.capacity);
					replaced += target.TargetBitmap() != firstBitmap.Get();
					return host.InstanceHit(anchor) == 1;
				};
				bool ok = true;
				for (int ms = 16; ok && ms < reverseMs-1; ms += 16) ok = step(ms);
				ok = ok && step(reverseMs-1);
				POINT swatch{};
				report.Check(ok && host.TestBarPoint(3,swatch) && PtInRect(&first.bounds,swatch)
					&& host.InstanceHit(swatch) == 1, name + ".child-hit");
				if (!ok || !panel(false) || !step(reverseMs)) { report.Check(false, name + ".close"); return; }
				const auto reverse = displayed.tiles.front();
				for (int ms = 16; ok && ms <= 640 && !displayed.tiles.front().debug.finalFrame; ms += 16)
					ok = step(reverseMs+ms);
				const auto& settled = displayed.tiles.front();
				const auto stats = std::format("first=({},{}) {}x{} reserve={}x{} reverse=({},{}) {}x{} reserve={}x{} "
					"moving={} shifted={} growths={} late={} bitmapChangedFrames={}",
					first.bounds.left,first.bounds.top,first.capacity.cx,first.capacity.cy,first.capacityReserve.cx,first.capacityReserve.cy,
					reverse.bounds.left,reverse.bounds.top,reverse.capacity.cx,reverse.capacity.cy,reverse.capacityReserve.cx,reverse.capacityReserve.cy,
					moving,shifted,growths,late,replaced);
				report.text << name << ' ' << stats << '\n';
				report.Check(ok && reverse.capacityAnimating && moving > 2 && !shifted && growths == 1 && !late && !replaced,
					name + ".stable",stats);
				report.Check(settled.debug.finalFrame && !settled.capacityAnimating && EqualRect(&settled.bounds,&closed.bounds)
					&& host.InstanceHit(swatch) == 0, name + ".settle");
				if (clamped || dpi == 1.25)
				{
					// 在已呈现的白板上经真实接触路由依次打开形状属性、调色层并点选左伸色块。
					const auto geometry = std::format("bar.hosted.geometry.{}",std::lround(dpi * 100));
					ContactInputCoordinator input;
					scene.canvasViews.front().clipInTarget = {0,0,client.cx,client.cy};
					host.RegisterInput(&scene);
					unsigned contact = 0;
					const auto click = [&](unsigned button) {
						POINT p{};
						if (!host.TestBarPoint(button,p) || !PtInRect(&displayed.tiles.front().bounds,p)) return false;
						ContactSnapshot sample{};
						sample.position = {static_cast<float>(p.x),static_cast<float>(p.y)};
						sample.qpc = ++contact * 2;
						if (!input.PublishDown(1,contact,InputDeviceType::Pen,sample)) return false;
						ContactRecord* record = nullptr;
						while (input.TryDequeue(record) && !record) input.AcknowledgeControlWake();
						if (!record) return false;
						const ContactHandle handle{record,record->Generation()};
						const auto route = scene.inputRouter.RouteDown(scene,input,handle);
						++sample.qpc;
						if (!input.PublishUp(1,contact,sample)) return false;
						if (route == ContactRoute::Canvas) input.Recycle(handle);
						scene.inputRouter.Drain(input);
						return route == ContactRoute::Claimed && !scene.inputRouter.ActiveClaimedCount();
					};
					int ms = 1200;
					const auto presentUntil = [&](unsigned button) {
						POINT p{};
						for (int i = 0; i < 90; ++i)
						{
							ms += 32;
							prepare(client,dpi,ms);
							if (!submit(ms)) return false;
							if (displayed.tiles.front().debug.finalFrame && host.TestBarPoint(button,p)) return true;
						}
						return false;
					};
					const auto saved = GetPenColor();
					const auto white = GetPresetColor(BarThemePresetColorEnum::ColorSelect1);
					const bool opened = ChangeStateModeToShape() && SetPenColor(RGB(19,37,61),false)
						&& click(6) && await([&] { return host.PublishedPanelMask() & BarPanelMask(BarPanelId::GeometryAttribute); })
						&& presentUntil(15);
					const bool palette = opened && click(15) && presentUntil(16);
					const bool applied = palette && click(16) && await([&] { return GetPenColor() == white; });
					report.Check(opened,geometry + ".open");
					report.Check(palette,geometry + ".palette");
					report.Check(applied && presentUntil(16),geometry + ".left-swatch-stays-open");
					report.Check(host.UnregisterInput(&scene,&input),geometry + ".unregister");
					(void)SetPenColor(saved,false);
					(void)ChangeStateModeToPenTool(PenToolSelectionEnum::HardPen);
				}
				if (dpi != 2 || reverseMs != 354) continue;

				const auto due = host.CapacityDeadline();
				if (!due) { report.Check(false, name + ".deadline"); continue; }
				const SIZE retained = settled.capacity;
				// 取消改尺寸、拒收改缩放，再回到原布局；候选不能清掉大纹理、已受理命中或原期限。
				prepare({client.cx-41,client.cy},dpi,*due-2);
				host.Discard();
				report.Check(host.CapacityDeadline() == due, name + ".cancel-resize");
				prepare(client,1.25,*due-1);
				const bool changedScale = submit(1200,true) && !same(layer.tiles.front().capacity,retained)
					&& host.InstanceHit(anchor) == 1;
				prepare(client,dpi,*due-1);
				const bool restored = changedScale && submit(1216) && same(displayed.tiles.front().capacity,retained)
					&& EqualRect(&displayed.tiles.front().bounds,&closed.bounds) && host.CapacityDeadline() == due;
				report.Check(restored,name + ".retry-scale");
				if (!restored) continue;
				prepare(client,dpi,*due);
				// 层表拒收后直接重试，没有第二次 Prepare。
				const bool trimmed = submit(1232,true) && same(layer.tiles.front().capacity,closed.capacity)
					&& same(displayed.tiles.front().capacity,retained) && submit(1248)
					&& same(displayed.tiles.front().capacity,closed.capacity) && !host.CapacityDeadline();
				report.Check(trimmed && rejected == 2 && retries == 2,name + ".retry-trim");
				// 真正受理的新缩放仍按实际绘制范围扩容，不能把旧容量用作上限。
				prepare({3840,2160},2.5,*due+1);
				POINT scaled{};
				const bool scaledUp = trimmed && submit(1264) && host.TestBarPoint(0,scaled) && host.InstanceHit(scaled) == 1;
				const auto& larger = displayed.tiles.front();
				report.Check(scaledUp && larger.capacity.cx > closed.capacity.cx && larger.capacity.cy > closed.capacity.cy
					&& larger.capacity.cx >= larger.bounds.right-larger.bounds.left
					&& larger.capacity.cy >= larger.bounds.bottom-larger.bounds.top, name + ".new-scale");
				report.text << name << " accepted=" << accepted << " rejected=" << rejected << " retries=" << retries << '\n';
			}
		}

		// 白板收纳：真实交互 worker 与接触路由，核对截断、命中、避让范围、翻页独立与重新进入。
		void CheckHostedStow(Report& report)
		{
			using namespace Inkeys::Drawing::Draw3;
			using Clock = std::chrono::steady_clock;
			Inkeys::Testing::WorkspaceSceneScope workspace(WorkspaceScene::Whiteboard);
			if (!workspace) { report.Check(false, "bar.hosted.stow.workspace"); return; }
			struct Restore
			{
				bool animate = UiAnimationEnabled;
				double zoom = config.UI.Bar.Zoom2.load();
				int base = config.UI.Bar.UseTaskbarHeightAsScaleBase.load(), size = DesktopBarInstance().barStyle.requestedSizeMode.load();
				bool enable = config.UI.Bar.Stow.Enable, hover = config.UI.Bar.Stow.HoverExpand, leave = config.UI.Bar.Stow.HoverLeaveStow;
				~Restore() { UiAnimationEnabled = animate; config.UI.Bar.Stow.Enable = enable; config.UI.Bar.Stow.HoverExpand = hover; config.UI.Bar.Stow.HoverLeaveStow = leave; config.UI.Bar.Zoom2 = zoom; config.UI.Bar.UseTaskbarHeightAsScaleBase = base; SetSizeMode(size); }
			} restore;
			UiAnimationEnabled = true;
			(void)ChangeStateModeToPenTool(PenToolSelectionEnum::HardPen);
			config.UI.Bar.Zoom2 = 1;
			config.UI.Bar.Stow.Enable = config.UI.Bar.Stow.HoverLeaveStow = true;
			config.UI.Bar.Stow.HoverExpand = false;
			const auto epoch = Pipeline::GetDeviceEpoch();
			auto worker = CreateOffscreenInteractionWorker();
			if (!worker) { report.Check(false, "bar.hosted.stow.worker"); return; }
			const auto await = [](const auto& ready) {
				const auto end = Clock::now() + std::chrono::seconds(5);
				while (!ready()) { if (Clock::now() >= end) return false; std::this_thread::yield(); }
				return true;
			};
			struct Sample { const char* name; SIZE client; double dpi; BarSizeMode size; Inkeys::Display::UiScaleBaseMode base; };
			for (const auto& sample : { Sample{"large-150", {2560,1440}, 1.5, BarSizeMode::Large, Inkeys::Display::UiScaleBaseMode::Dpi},
				Sample{"compact-100", {1920,1080}, 1, BarSizeMode::Compact, Inkeys::Display::UiScaleBaseMode::TaskbarBasic} })
			{
				if (!Inkeys::Testing::TakeShard()) continue;
				const auto name = std::string("bar.hosted.stow.") + sample.name;
				config.UI.Bar.UseTaskbarHeightAsScaleBase = static_cast<int>(sample.base);
				SetSizeMode(static_cast<int>(sample.size));
				WhiteboardControlsHost host([] {});
				PresentationTarget scene;
				auto& table = scene.upperLayers;
				auto& layer = table.Ensure(Layers::LayerKind::Controls);
				const auto& displayed = table.Committed(Layers::LayerKind::Controls);
				const auto start = Clock::now();
				std::array<FrameTarget, 3> bitmaps{ FrameTarget{FrameTargetKind::PlainBitmap}, FrameTarget{FrameTargetKind::PlainBitmap}, FrameTarget{FrameTargetKind::PlainBitmap} };
				int ms = 0;
				const auto submit = [&] {
					host.Prepare(layer,sample.client,sample.dpi,2,4,false,0xffffff,0,false,1,1+ms,{});
					if (!host.BeginBatch(layer,nullptr,start + std::chrono::milliseconds(ms)) || layer.tiles.empty()) return false;
					const auto result = table.Submit([&](const auto&, bool) {
						for (size_t i = 0; i < layer.tiles.size(); ++i)
						{
							auto& tile = layer.tiles[i];
							tile.capacity = {tile.bounds.right-tile.bounds.left,tile.bounds.bottom-tile.bounds.top};
							if (FAILED(bitmaps[i].Ensure(epoch,tile.capacity.cx,tile.capacity.cy))) return false;
							auto* dc = bitmaps[i].DeviceContext();
							dc->BeginDraw(); dc->Clear(D2D1::ColorF(0,0.f));
							const HRESULT draw = host.Paint(i,dc,epoch.generation), end = dc->EndDraw();
							host.DrawEnded(i,FAILED(draw) ? draw : end);
							if (FAILED(draw) || FAILED(end)) return false;
						}
						return true;
					}, [] { return true; });
					if (result != Layers::SubmitResult::Accepted) { host.Discard(false); return false; }
					host.Accept(layer);
					return true;
				};
				const auto run = [&](int frames) {
					for (int i = 0; i < frames; ++i) { ms += 16; if (!submit()) return false; }
					return true;
				};
				if (!await([&] { return host.Freeze(); }) || !await([&] { return host.Resume(); }) || !run(4))
				{ report.Check(false, name + ".resume"); return; }
				ContactInputCoordinator input;
				scene.canvasViews.front().clipInTarget = {0,0,sample.client.cx,sample.client.cy};
				host.RegisterInput(&scene);
				unsigned contact = 0;
				const auto click = [&](unsigned id, POINT slide = {}) {
					POINT p{};
					if (!host.TestBarPoint(id,p)) return false;
					ContactSnapshot value{};
					value.position = {static_cast<float>(p.x),static_cast<float>(p.y)};
					value.qpc = ++contact * 2;
					if (!input.PublishDown(1,contact,InputDeviceType::Touch,value)) return false;
					ContactRecord* record = nullptr;
					while (input.TryDequeue(record) && !record) input.AcknowledgeControlWake();
					if (!record) return false;
					const ContactHandle handle{record,record->Generation()};
					const auto route = scene.inputRouter.RouteDown(scene,input,handle);
					++value.qpc;
					value.position.x += static_cast<float>(slide.x); value.position.y += static_cast<float>(slide.y);
					if (!input.PublishUp(1,contact,value)) return false;
					if (route == ContactRoute::Canvas) input.Recycle(handle);
					scene.inputRouter.Drain(input);
					return route == ContactRoute::Claimed && !scene.inputRouter.ActiveClaimedCount();
				};
				// 点击经 worker 发布新快照后，画面才会离开当前姿态。
				const auto settleTo = [&](bool stowed) {
					for (int i = 0; i < 400; ++i)
					{
						if (!run(1)) return false;
						const bool body = displayed.tiles.front().mainBarBody.bottom < sample.client.cy;
						if (body != stowed && displayed.tiles.front().debug.finalFrame) return true;
						std::this_thread::yield();
					}
					return false;
				};
				POINT draw{}, extension{};
				const bool ready = run(60) && host.TestBarPoint(0,draw) && host.TestBarPoint(18,extension) && host.InstanceHit(draw) == 1;
				report.Check(ready, name + ".baseline");
				if (!ready) return;
				const auto docked = displayed.tiles.front();
				const RECT pager = displayed.tiles[1].bounds;
				const auto mode = GetStateModeSnapshot().StateModeSelect;
				// 按下后滑出再抬起不收起；扩展区点击收起且不触发其下的按钮。
				report.Check(click(17,{400,0}) && run(20) && displayed.tiles.front().mainBarBody.bottom < sample.client.cy, name + ".slide-out-cancels");
				report.Check(extension.y > docked.mainBarBody.top && click(18) && settleTo(true)
					&& GetStateModeSnapshot().StateModeSelect == mode, name + ".extension-stows");
				const auto stowed = displayed.tiles.front();
				const POINT original{ docked.mainBarBody.left + 24, (docked.mainBarBody.top + docked.mainBarBody.bottom) / 2 };
				POINT tab{}, hidden{};
				const LONG visible = sample.client.cy - stowed.mainBarBody.top;
				report.Check(stowed.mainBarBody.right - stowed.mainBarBody.left < (docked.mainBarBody.right - docked.mainBarBody.left) / 2,
					name + ".avoids-tab-only", std::format("width={}", stowed.mainBarBody.right - stowed.mainBarBody.left));
				// 半圆左上、右上的空白不属于凸起，点击落到画布。
				const POINT corner{ stowed.mainBarBody.left + 4, stowed.mainBarBody.top + 4 };
				report.Check(host.InstanceHit(corner) == 0 && host.InstanceHit({ corner.x, sample.client.cy - 3 }) == 1, name + ".half-circle");
				report.Check(stowed.bounds.bottom <= sample.client.cy + 1 && host.TestBarPoint(17,tab) && host.InstanceHit(tab) == 1
					&& host.InstanceHit(original) == 0 && host.InstanceHit(draw) == 0
					&& std::abs(visible - BarStowTabVisibleDip * sample.dpi) <= 2.0,
					name + ".clipped", std::format("bounds={}..{} body={}..{} visible={}", stowed.bounds.top, stowed.bounds.bottom,
						stowed.mainBarBody.top, stowed.mainBarBody.bottom, visible));
				report.Check(EqualRect(&displayed.tiles[1].bounds,&pager), name + ".pager-stays");
				// 双击合并按真实时钟计 300 ms；离屏帧跑得更快，先等它过去。
				std::this_thread::sleep_for(BarToggleMergeWindow + std::chrono::milliseconds(20));
				// 沿凸起竖直滑过收起线再抬起：那里已没有像素，不能触发展开。
				report.Check(click(17,{0,std::lround(BarStowTabVisibleDip * sample.dpi)}) && run(20)
					&& displayed.tiles.front().mainBarBody.bottom >= sample.client.cy, name + ".slide-below-edge-cancels");
				const bool returned = click(17) && settleTo(false) && run(30);
				const auto& restored = displayed.tiles.front().mainBarBody;
				const bool drawable = host.TestBarPoint(0,hidden);
				report.Check(returned && EqualRect(&restored,&docked.mainBarBody) && drawable
					&& hidden.x == draw.x && hidden.y == draw.y && host.InstanceHit(draw) == 1, name + ".restores",
					std::format("returned={} body={},{},{},{} docked={},{},{},{} drawable={} hidden={},{} draw={},{} hit={}", returned,
						restored.left, restored.top, restored.right, restored.bottom, docked.mainBarBody.left, docked.mainBarBody.top,
						docked.mainBarBody.right, docked.mainBarBody.bottom, drawable, hidden.x, hidden.y, draw.x, draw.y, host.InstanceHit(draw)));
				// 收起后退出再进入，白板主栏从展开状态开始。
				std::this_thread::sleep_for(BarToggleMergeWindow + std::chrono::milliseconds(20));
				const bool again = click(17) && settleTo(true) && host.UnregisterInput(&scene,&input)
					&& await([&] { return host.Freeze(); }) && await([&] { return host.Resume(); }) && run(60);
				report.Check(again && EqualRect(&displayed.tiles.front().mainBarBody,&docked.mainBarBody), name + ".reenter-expanded");
				// 悬停展开：移入半圆立即展开；离开主栏约 3 秒后收起，期间停在主栏上不计时。
				host.RegisterInput(&scene);
				const auto hover = [&](POINT p) { host.UpdateMouseLighting(p); };
				const POINT away{ 10, 10 };
				std::this_thread::sleep_for(BarToggleMergeWindow + std::chrono::milliseconds(20));
				config.UI.Bar.Stow.HoverExpand = true;
				report.Check(run(4) && click(17) && settleTo(true) && host.TestBarPoint(17,tab), name + ".hover-stow");
				hover(tab); hover(away);
				report.Check(settleTo(false), name + ".hover-expands");
				hover(draw);
				std::this_thread::sleep_for(std::chrono::milliseconds(BarStowLeaveMs + 200));
				report.Check(run(20) && displayed.tiles.front().mainBarBody.bottom < sample.client.cy, name + ".hover-stays-inside");
				hover(away);
				const auto left = Clock::now();
				std::this_thread::sleep_for(std::chrono::milliseconds(BarStowLeaveMs - 1000));
				{
					// 只画一帧就检查；机器繁忙、画完已满 3 秒时收起是正确的，按实际时间区分。
					const bool drawn = run(1), expanded = displayed.tiles.front().mainBarBody.bottom < sample.client.cy;
					const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - left).count();
					report.Check(drawn && (expanded || elapsed >= static_cast<long long>(BarStowLeaveMs)), name + ".leave-waits",
						std::format("expanded={} elapsed={}", expanded, elapsed));
				}
				std::this_thread::sleep_until(left + std::chrono::milliseconds(BarStowLeaveMs + 200));
				report.Check(settleTo(true), name + ".leave-stows");
				// 鼠标一直在画布上：自动收起后的第一次移入就要展开。
				hover(tab);
				report.Check(settleTo(false) && run(30), name + ".first-entry-expands");
				// 确认窗口过后单击照常收起，凸起扫过停放的鼠标不会再展开。
				std::this_thread::sleep_for(std::chrono::milliseconds(BarStowConfirmMs + 50));
				report.Check(click(17) && settleTo(true) && run(60) && displayed.tiles.front().mainBarBody.bottom >= sample.client.cy,
					name + ".parked-mouse-keeps-stowed");
				// 收起动画中移入仍可见的主栏本体不算移入半圆。先回到展开状态并让鼠标停在画布。
				hover(away); hover(tab);
				report.Check(settleTo(false), name + ".reentry-expands");
				hover(away);
				std::this_thread::sleep_for(std::chrono::milliseconds(BarStowConfirmMs + 50));
				const bool sinking = click(17) && await([&] { return run(1) && displayed.tiles.front().mainBarBody.bottom >= sample.client.cy; });
				const auto& moving = displayed.tiles.front().mainBarBody;
				const POINT body{ moving.left + 24, sample.client.cy - 6 };
				const bool onBody = host.InstanceHit(body) == 1; // 注入点此刻确实还是可见的主栏本体
				hover(body);
				report.Check(sinking && onBody && settleTo(true) && run(60) && displayed.tiles.front().mainBarBody.bottom >= sample.client.cy,
					name + ".sinking-body-is-not-entry");
				hover(away);
				// 收纳中关闭功能：主栏展开、凸起消失；重新开启后不会突然收起。
				config.UI.Bar.Stow.Enable = false;
				NotifyHostedBarInputsChanged();
				report.Check(settleTo(false) && run(60) && !host.TestBarPoint(17,tab), name + ".disabled-removes-tab");
				config.UI.Bar.Stow.Enable = true;
				NotifyHostedBarInputsChanged();
				report.Check(await([&] { return run(4) && host.TestBarPoint(17,tab); }) && run(30)
					&& EqualRect(&displayed.tiles.front().mainBarBody,&docked.mainBarBody), name + ".enabled-stays-expanded");
				// 重新开启悬停展开时，停在半圆上没动的鼠标不算移入；真正移动后才展开。
				config.UI.Bar.Stow.HoverExpand = false;
				std::this_thread::sleep_for(BarToggleMergeWindow + std::chrono::milliseconds(20));
				const bool again2 = click(17) && settleTo(true) && host.TestBarPoint(17,tab);
				hover(tab);
				config.UI.Bar.Stow.HoverExpand = true;
				NotifyHostedBarInputsChanged();
				report.Check(again2 && run(60) && displayed.tiles.front().mainBarBody.bottom >= sample.client.cy, name + ".reenabled-parked-mouse");
				hover({ tab.x + 2, tab.y });
				report.Check(settleTo(false), name + ".reenabled-moved-mouse");
				config.UI.Bar.Stow.HoverExpand = false;
				(void)host.UnregisterInput(&scene,&input);
				(void)await([&] { return host.Freeze(); });
			}
		}

		// 走白板真实托管布局，检查打开首帧给出的局部纹理尺寸能否容纳后续回弹。
		void CheckHostedDrawCapacity(Report& report)
		{
			// 同一个真实绘制按钮，分别重放普通展开与粗细溢出提示随父面板重开。
			Inkeys::Testing::WorkspaceSceneScope workspace(WorkspaceScene::Whiteboard);
			if (!workspace) { report.Check(false, "bar.hosted.draw.workspace"); return; }
			struct RestoreAnimation
			{
				bool enabled = UiAnimationEnabled;
				~RestoreAnimation() { UiAnimationEnabled = enabled; }
			} restore;
			UiAnimationEnabled = true;
			(void)ChangeStateModeToPenTool(PenToolSelectionEnum::HardPen);
			CheckWhiteboardDrawReverse(report);
			if (!SetPenWidth(200, false)) { report.Check(false, "bar.hosted.draw.width"); return; }
			const auto epoch = Pipeline::GetDeviceEpoch();
			const auto interval = std::chrono::milliseconds(16);
			const RECT client{0,0,1920,1080};
			FrameTarget target(FrameTargetKind::PlainBitmap);
			LONG baseline = 0;
			bool capturedPin = false;
			for (bool pinned : {false, true})
			{
				auto owner = std::make_shared<BarUISetClass>(BarInstancePolicy::Whiteboard());
				owner->ConfigureLocalizedTypography();
				InitializeUI(*owner);
				owner->barButtonSet.PresetInitialization();
				owner->barButtonSet.RegisterBuiltInComponents();
				owner->barButtonSet.Load();
				owner->barButtonSet.StateUpdate(GetBarWorkspaceStateModeSnapshot(true));
				owner->barState.fold = false;
				owner->barState.widgetPosition.mainBar = true;
				auto& draw = owner->barState.drawAttributeBar;
				auto time = std::chrono::steady_clock::now();
				RECT actual{};
				bool popup = false, overflow = false, annotation = false;
				std::shared_ptr<const BarExternalHitSnapshot> presented;
				const auto run = [&](const std::string& name, int count, bool opening = false)
				{
					owner->PublishExternalRenderSnapshot();
					RECT first{}, swept{};
					int late = 0;
					bool transparent = false;
					const LONG closedTop = actual.top;
					for (int i = 0; i < count; ++i)
					{
						HostedBarFrame hosted;
						hosted.dpiScale = hosted.uiScale = 1.25;
						time += interval;
						Pipeline::FrameContext context{epoch, Pipeline::GetSharedAssets(), time};
						if (owner->RenderExternalFrame(context,client,interval,&hosted) != Pipeline::FrameResult::Continue)
						{
							report.Check(false, name + ".prepare");
							return false;
						}
						if (const auto hits = owner->PendingExternalFrameHits())
						{
							presented = hits;
							popup = hits->popupVisible;
							overflow = hits->panels[static_cast<PanelId>(BarPanelId::OverflowTooltip)].visible;
							annotation = hits->panels[static_cast<PanelId>(BarPanelId::AnnotationTooltip)].visible;
						}
						actual = hosted.bounds;
						if (!i)
						{
							first = hosted.reserve;
							transparent = hosted.animating && actual.top == closedTop;
						}
						// 逐边核对布局坐标，避免旧的下方多留空间掩盖上边界追扩。
						const auto inside = [&](const RECT& r) {
							return first.left <= r.left && first.top <= r.top
								&& first.right >= r.right && first.bottom >= r.bottom;
						};
						if (!inside(actual) || !inside(hosted.reserve)) ++late;
						UnionRect(&swept, &swept, &actual);
						// 只改变宿主平移，布局预测应保持不变。
						if (i % 2 && i + 1 < count)
						{
							hosted.translation = {19,-7};
							OffsetRect(&hosted.bounds, hosted.translation.x, hosted.translation.y);
						}
						HRESULT hr = target.Ensure(epoch,actual.right-actual.left,actual.bottom-actual.top);
						if (SUCCEEDED(hr))
						{
							auto* dc = target.DeviceContext();
							dc->BeginDraw();
							dc->Clear(D2D1::ColorF(0,0.f));
							hr = hosted.paint(dc,epoch.generation);
							const HRESULT end = dc->EndDraw();
							if (SUCCEEDED(hr)) hr = end;
						}
						owner->CompleteExternalFrame(hr,false);
						if (FAILED(hr)) { report.Check(false, name + ".paint"); return false; }
					}
					if (opening && !pinned) baseline = swept.top;
					if (closedTop != 0)
					{
						const std::string sample = "first=" + std::to_string(first.top) + ".." + std::to_string(first.bottom)
							+ " swept=" + std::to_string(swept.top) + ".." + std::to_string(swept.bottom)
							+ " extra=" + std::to_string(baseline - swept.top) + " late=" + std::to_string(late)
							+ " hint=" + std::to_string(presented && presented->overflowHintPresent)
							+ " overflow=" + std::to_string(overflow) + " sliderPopup=" + std::to_string(popup);
						report.text << name << ' ' << sample << '\n';
						report.Check(!late && (!opening || (transparent && swept.top < closedTop
							&& presented && presented->overflowHintPresent && !popup
							&& (pinned ? overflow && swept.top < baseline : !overflow))), name, sample);
					}
					return true;
				};
				if (!run("bar.hosted.draw.init", 48)) return;
				auto* button = owner->barButtonSet.preset[static_cast<int>(BarButtonPresetEnum::Draw)];
				// 当前 PanelOpening 会清除旧固定态，单独核对这条真实打开路径。
				draw.thicknessOverflowPinned = capturedPin;
				if (!button || !owner->DispatchButtonAction(*button) || !owner->barState.drawAttribute)
				{
					report.Check(false, "bar.hosted.draw.action");
					return;
				}
				report.Check(!draw.thicknessOverflowPinned, "bar.hosted.draw.clear-old-pin");
				// e7b289df 的绘制回调没有清除固定态。回调后重放旧版组合快照，验证父子同帧起动。
				if (pinned) draw.thicknessOverflowPinned = capturedPin;
				if (!run(pinned ? "bar.hosted.draw.overflow" : "bar.hosted.draw.open", 56, true)) return;
				if (!pinned)
				{
					// 先由已呈现的粗细溢出入口实际接收按下和抬起，避免只靠写标志模拟固定成功。
					if (!presented) { report.Check(false, "bar.hosted.draw.hits"); return; }
					owner->AcceptExternalHits(presented, {}, {}, 1.25);
					POINT point{};
					const bool hit = owner->TestExternalButtonPoint(11, point);
					auto worker = CreateOffscreenInteractionWorker();
					auto input = worker ? BarUISetClass::RegisterRoutedInput(owner, {0xD8D8,1}, [] {}, true) : nullptr;
					using Kind = Inkeys::Input::UiPointer::Kind;
					const auto send = [&](Kind kind)
					{
						Inkeys::UI::Bar::Input::BarPointerInput event{};
						event.layoutPoint = event.sample.screen = point;
						event.sample.source = Inkeys::Input::UiPointer::Source::Mouse;
						event.sample.generation = 1;
						event.sample.kind = kind;
						event.captureToken = 0xD8;
						return input && input->Deliver(event);
					};
					const auto await = [](const auto& ready)
					{
						const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(5);
						while (!ready())
						{
							if (std::chrono::steady_clock::now() >= limit) return false;
							std::this_thread::sleep_for(std::chrono::milliseconds(1));
						}
						return true;
					};
					capturedPin = hit && send(Kind::Down) && send(Kind::Up)
						&& await([&] { return draw.thicknessOverflowPinned.load(); });
					if (input)
					{
						input->Freeze();
						report.Check(await([&] { return input->Unregister(); }), "bar.hosted.draw.unregister");
					}
					report.Check(capturedPin, "bar.hosted.draw.pin-from-hit",
						"hit=" + std::to_string(hit) + " at=" + std::to_string(point.x) + "," + std::to_string(point.y));
					continue;
				}
				owner->barState.drawAttribute = false;
				if (!run("bar.hosted.draw.hide", 48)) return;
				owner->barState.drawAttribute = true;
				if (!run("bar.hosted.draw.reopen", 48, true)) return;
				draw.thicknessOverflowPinned = false;
				owner->barState.drawAttribute = false;
				if (!run("bar.hosted.draw.close", 9)) return;
				owner->barState.drawAttribute = true;
				if (!run("bar.hosted.draw.reverse", 48)) return;
				draw.thicknessViewMode = ThicknessViewMode::Slider;
				draw.thicknessSliderPinned = true;
				if (!run("bar.hosted.draw.slider", 72)) return;
				report.Check(popup, "bar.hosted.draw.slider.visible");
				draw.thicknessViewMode = ThicknessViewMode::Preview;
				draw.thicknessSliderPinned = false;
				draw.penTypeMenuAnchorMode = static_cast<int>(GetBarWorkspaceStateModeSnapshot(true).Pen.ModeSelect);
				draw.penTypeMenuOpen = true;
				if (!run("bar.hosted.draw.menu", 48)) return;
				draw.thicknessAnnotationPinned = true;
				if (!run("bar.hosted.draw.annotation", 48)) return;
				report.Check(annotation, "bar.hosted.draw.annotation.visible");
				draw.thicknessAnnotationPinned = false;
				draw.penTypeMenuOpen = false;
				owner->barState.drawAttribute = false;
				owner->barState.moreExpanded = true;
				if (!run("bar.hosted.draw.to-more", 56)) return;
			}
		}

		void CheckHostedRecallYield(Report& report)
		{
			using namespace Inkeys::Drawing::Draw3::Bridge;
			struct RestoreAnimation
			{
				bool enabled = UiAnimationEnabled;
				double rate = UiAnimationSpeedRate;
				~RestoreAnimation() { UiAnimationEnabled = enabled; UiAnimationSpeedRate = rate; }
			} restore;
			UiAnimationEnabled = true;
			UiAnimationSpeedRate = 1;
			const auto epoch = Pipeline::GetDeviceEpoch();
			const auto interval = std::chrono::milliseconds(16);
			FrameTarget target(FrameTargetKind::PlainBitmap);
			for (const double zoom : {1.25, 1.5})
			{
				// 第二组压低工作区，强制展开态贴上边；两组均按白板真实贴底位置测量。
				const RECT client{0, 0, 1920, zoom == 1.25 ? 1080L : 240L};
				EnvironmentSceneChannel scenes;
				EnvironmentSceneFacts facts;
				facts.workspace = Workspace::Whiteboard;
				facts.hasContent = facts.canUndo = true;
				scenes.Publish(facts);
				auto owner = std::make_unique<BarUISetClass>(BarInstancePolicy::Whiteboard());
				BarSceneFactsTestAccess::Bind(*owner, scenes);
				owner->barStyle.appliedSizeMode = static_cast<int>(BarSizeMode::Large);
				owner->barStyle.requestedSizeMode = static_cast<int>(BarSizeMode::Large);
				owner->barButtonSet.PresetInitialization();
				owner->barButtonSet.RegisterBuiltInComponents();
				owner->barButtonSet.Load();
				owner->barState.fold = false;
				owner->barState.widgetPosition.mainBar = true;
				auto time = std::chrono::steady_clock::now();
				RECT tile{};
				SIZE capacity{};
				const auto run = [&](std::string phase, bool opening, int count, bool interrupt = false)
				{
					const std::string name = "bar.hosted.recall." + std::to_string(std::lround(zoom * 100)) + "." + phase;
					const bool init = phase == "init";
					if (opening)
					{
						// 从两笔中撤回一笔后的受理结果进入真实布局，避免向产品画布发送命令。
						owner->recallChrome = ApplyRecallChromeCommandResult(owner->recallChrome, false,
							{facts.canUndo, facts.canRedo}, true);
						facts.canRedo = true;
						scenes.Publish(facts);
						owner->barState.recallAttribute = true;
					}
					else if (!init)
					{
						// 与交互线程收到有效翻页菜单序号后的让位顺序一致。
						owner->YieldRecallToPanel();
						owner->CollapseAuxiliaryPanels(true);
					}
					owner->PublishExternalRenderSnapshot();
					RECT first{};
					SIZE firstNeed{};
					int moving = 0, growth = 0;
					bool settled = false, popup = false;
					for (int i = 0; i < count; ++i)
					{
						HostedBarFrame hosted;
						hosted.stableTile = true;
						hosted.previousTile = tile;
						hosted.dpiScale = hosted.uiScale = zoom;
						hosted.settleAnimations = init;
						time += interval;
						Pipeline::FrameContext context{epoch, Pipeline::GetSharedAssets(), time};
						if (owner->RenderExternalFrame(context,client,interval,&hosted) != Pipeline::FrameResult::Continue)
						{
							report.Check(false, name + ".prepare");
							return false;
						}
						const auto hits = owner->PendingExternalFrameHits();
						popup = hits && hits->recall.has_value();
						const auto layout = ResolveWhiteboardControlsLayout({client.right, client.bottom},
							{hosted.body.right-hosted.body.left, hosted.body.bottom-hosted.body.top}, hosted.sizeMode, zoom, zoom);
						hosted.translation = {layout.mainBar.left-hosted.body.left, layout.mainBar.top-hosted.body.top};
						OffsetRect(&hosted.bounds, hosted.translation.x, hosted.translation.y);
						const RECT draw = hosted.bounds;
						const LONG w = draw.right-draw.left, h = draw.bottom-draw.top;
						const SIZE need{(std::max)(w, hosted.reserve.right-hosted.reserve.left),
							(std::max)(h, hosted.reserve.bottom-hosted.reserve.top)};
						const bool final = hosted.finalFrame && !hosted.animating;
						if (!i) { first = draw; firstNeed = need; }
						// 同时检查首帧需求和实际高水位。即使热重开没有分配，也不能掩盖迟到的预约。
						const bool grows = need.cx > capacity.cx || need.cy > capacity.cy;
						if (grows) ++growth;
						if (hosted.animating) ++moving;
						RECT overlap{};
						const bool covered = IntersectRect(&overlap, &draw, &hosted.content)
							&& EqualRect(&overlap, &hosted.content);
						if (!covered || (final ? !EqualRect(&draw, &hosted.content) : !EqualRect(&draw, &first))
							|| need.cx > firstNeed.cx || need.cy > firstNeed.cy || (i && grows))
						{
							report.Check(false, name + ".bounds", std::format(
								"frame={} first=({},{},{},{}) need={}x{} draw=({},{},{},{}) need={}x{} covered={} final={}",
								i,first.left,first.top,first.right,first.bottom,firstNeed.cx,firstNeed.cy,
								draw.left,draw.top,draw.right,draw.bottom,need.cx,need.cy,covered,final));
							owner->CompleteExternalFrame(E_FAIL,false,false);
							return false;
						}
						if (phase == "warm-yield" && i == 2)
						{
							// 放弃一次候选，下一帧仍从上次受理的绘制块出发。
							const auto retry = owner->CompleteExternalFrame(E_FAIL,false,false);
							report.Check(retry == Pipeline::FrameResult::Retry, name + ".retry");
							continue;
						}
						HRESULT hr = target.Ensure(epoch,w,h);
						if (SUCCEEDED(hr))
						{
							auto* dc = target.DeviceContext();
							dc->BeginDraw();
							dc->Clear(D2D1::ColorF(0,0.f));
							hr = hosted.paint(dc,epoch.generation);
							const HRESULT end = dc->EndDraw();
							if (SUCCEEDED(hr)) hr = end;
						}
						owner->CompleteExternalFrame(hr,false);
						if (FAILED(hr)) { report.Check(false, name + ".paint"); return false; }
						owner->AcceptExternalHits(hits, hosted.translation, {}, zoom);
						tile = draw;
						capacity.cx = (std::max)(capacity.cx, need.cx);
						capacity.cy = (std::max)(capacity.cy, need.cy);
						if (final)
						{
							// 必须真的切到重做在上、撤回在下的双键布局，普通关闭不能代替让位。
							if (!init && !opening && hits)
							{
								const auto& buttons = hits->buttonById;
								const auto undo = buttons.find(std::string(BarButtonId::Recall));
								const auto redo = buttons.find(std::string(BarButtonId::Redo));
								report.Check(undo != buttons.end() && redo != buttons.end() && undo->second.visible
									&& redo->second.visible && redo->second.boundsDip.bottom < undo->second.boundsDip.top,
									name + ".split");
							}
							settled = hits != nullptr;
							break;
						}
					}
					const auto stats = std::format("moving={} growth={} first={}x{} last={}x{} settled={} popup={}",
						moving,growth,firstNeed.cx,firstNeed.cy,tile.right-tile.left,tile.bottom-tile.top,settled,popup);
					report.text << name << ' ' << stats << '\n';
					const bool ok = (init || moving > 1) && settled != interrupt && popup == (opening || interrupt)
						&& (phase != "warm-yield" || growth == 0);
					report.Check(ok, name, stats);
					return ok;
				};
				if (!run("init",false,1) || !run("open",true,60) || !run("yield",false,60)
					|| !run("reopen",true,60) || !run("interrupt",false,7,true)
					|| !run("reverse",true,60) || !run("warm-yield",false,60)) return;
			}
		}

		void CheckHostedMoreCapacity(Report& report)
		{
			struct RestoreAnimation
			{
				bool enabled = UiAnimationEnabled;
				~RestoreAnimation() { UiAnimationEnabled = enabled; }
			} restore;
			UiAnimationEnabled = true;
			auto owner = std::make_unique<BarUISetClass>(BarInstancePolicy::Whiteboard());
			owner->barButtonSet.PresetInitialization();
			owner->barButtonSet.RegisterBuiltInComponents();
			owner->barButtonSet.Load();
			owner->barState.fold = false;
			owner->barState.widgetPosition.mainBar = true;
			owner->PublishExternalRenderSnapshot();
			const auto epoch = Pipeline::GetDeviceEpoch();
			const auto interval = std::chrono::milliseconds(16);
			auto time = std::chrono::steady_clock::now();
			FrameTarget target(FrameTargetKind::PlainBitmap);
			SIZE reserved{};
			LONG closedHeight = 0, peak = 0;
			bool covered = true, settled = false;
			constexpr int opening = 48;
			for (int i = 0; i < opening + 64; ++i)
			{
				if (i == opening)
				{
					owner->barState.moreExpanded = true;
					owner->PublishExternalRenderSnapshot();
				}
				HostedBarFrame hosted;
				time += interval;
				Pipeline::FrameContext context{epoch, Pipeline::GetSharedAssets(), time};
				if (owner->RenderExternalFrame(context, {0,0,3840,2160}, interval, &hosted) != Pipeline::FrameResult::Continue)
				{
					report.Check(false, "bar.hosted.more.prepare");
					return;
				}
				const LONG width = hosted.bounds.right - hosted.bounds.left;
				const LONG height = hosted.bounds.bottom - hosted.bounds.top;
				if (i == opening - 1) closedHeight = height;
				if (i == opening)
				{
					reserved = {hosted.reserve.right - hosted.reserve.left, hosted.reserve.bottom - hosted.reserve.top};
					covered = hosted.animating;
				}
				if (i >= opening)
				{
					peak = (std::max)(peak, height);
					covered &= width <= reserved.cx && height <= reserved.cy;
					settled = !hosted.animating && EqualRect(&hosted.bounds, &hosted.reserve);
				}
				HRESULT hr = target.Ensure(epoch, width, height);
				if (SUCCEEDED(hr))
				{
					auto* dc = target.DeviceContext();
					dc->BeginDraw();
					dc->Clear(D2D1::ColorF(0,0.f));
					hr = hosted.paint(dc,epoch.generation);
					const HRESULT end = dc->EndDraw();
					if (SUCCEEDED(hr)) hr = end;
				}
				owner->CompleteExternalFrame(hr,false);
				if (FAILED(hr))
				{
					report.Check(false, "bar.hosted.more.paint");
					return;
				}
			}
			report.Check(covered && settled && peak > closedHeight, "bar.hosted.more.reserve",
				"closed=" + std::to_string(closedHeight) + " reserve=" + std::to_string(reserved.cy)
				+ " peak=" + std::to_string(peak) + " settled=" + std::to_string(settled));
		}

		void CheckHostedFrameHandoff(Report& report)
		{
			auto owner = std::make_unique<BarUISetClass>(BarInstancePolicy::Whiteboard());
			owner->barButtonSet.PresetInitialization();
			owner->barButtonSet.RegisterBuiltInComponents();
			owner->barButtonSet.Load();
			owner->barState.fold = false;
			owner->barState.widgetPosition.mainBar = true;
			owner->PublishExternalRenderSnapshot();
			const auto epoch = Pipeline::GetDeviceEpoch();
			Pipeline::FrameContext context{epoch, Pipeline::GetSharedAssets(), std::chrono::steady_clock::now()};
			HostedBarFrame hosted;
			const RECT client{0,0,1920,1080};
			const auto interval = std::chrono::milliseconds(16);
			if (owner->RenderExternalFrame(context,client,interval,&hosted) != Pipeline::FrameResult::Continue)
			{
				report.Check(false,"bar.hosted.handoff.prepare");
				return;
			}
			const auto first = owner->PendingExternalFrameHits();
			FrameTarget target(FrameTargetKind::PlainBitmap);
			if (FAILED(target.Ensure(epoch,hosted.bounds.right-hosted.bounds.left,hosted.bounds.bottom-hosted.bounds.top)))
			{
				report.Check(false,"bar.hosted.handoff.target");
				return;
			}
			auto* dc = target.DeviceContext();
			dc->BeginDraw();
			// 整轮像素尚未完成，交互生产者必须能独立发布下一版；当前的绘制仍使用旧图。
			auto publication = std::async(std::launch::async,[&] {
				owner->barState.fold = true;
				owner->PublishExternalRenderSnapshot();
			});
			const bool independent = publication.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
			dc->Clear(D2D1::ColorF(0,0.f));
			const HRESULT painted = hosted.paint(dc,epoch.generation);
			const HRESULT end = dc->EndDraw();
			owner->CompleteExternalFrame(FAILED(painted) ? painted : end,false);
			publication.get();
			Frame pixels;
			const bool visible = ReadBitmap(dc,target.TargetBitmap(),pixels) &&
				std::any_of(pixels.bytes.begin(),pixels.bytes.end(),[](BYTE v) { return v != 0; });
			report.Check(independent && first && SUCCEEDED(painted) && SUCCEEDED(end) && visible &&
				!(owner->ExternalPanelMask() & BarPanelMask(BarPanelId::Main))
				&& owner->ExternalNextDue() == std::chrono::steady_clock::time_point::min(),
				"bar.hosted.handoff.publish-before-end-draw");
		}

		// 局部重画（B4）：宿主主栏按解析出的块局部损伤只重画变化区（点光扫过主栏），
		// 累积在同一幅位图上的结果须与每帧整块重画逐像素一致。
		void CheckHostedPartialDamage(Report& report)
		{
			struct RestoreOptions
			{
				bool animation = UiAnimationEnabled, edge = BarUiEdgeLightingEnabled, dynamic = BarUiDynamicEdgeLightingEnabled;
				~RestoreOptions()
				{
					UiAnimationEnabled = animation;
					BarUiEdgeLightingEnabled = edge;
					BarUiDynamicEdgeLightingEnabled = dynamic;
				}
			} restore;
			UiAnimationEnabled = BarUiEdgeLightingEnabled = BarUiDynamicEdgeLightingEnabled = true;
			auto owner = std::make_unique<BarUISetClass>(BarInstancePolicy::Whiteboard());
			owner->barButtonSet.PresetInitialization();
			owner->barButtonSet.RegisterBuiltInComponents();
			owner->barButtonSet.Load();
			owner->barState.fold = false;
			owner->barState.widgetPosition.mainBar = true;
			owner->PublishExternalRenderSnapshot();
			const auto epoch = Pipeline::GetDeviceEpoch();
			const RECT client{0,0,1920,1080};
			const auto interval = std::chrono::milliseconds(16);
			FrameTarget partial(FrameTargetKind::PlainBitmap), full(FrameTargetKind::PlainBitmap);
			RECT bounds{};
			int compared = 0, partialFrames = 0, fullFrames = 0, skippedFrames = 0, changedFrames = 0, smallFrames = 0;
			Frame previous;
			std::string mismatch;
			auto time = std::chrono::steady_clock::now();
			// 中段按下再松开一个主栏按钮：按压动画只经观察段登记的视觉键进入损伤（点光已由面板登记覆盖）。
			std::shared_ptr<BarButtonClass> pressed;
			for (const auto& button : owner->barButtonSet.buttonList.Snapshot())
				if (button && button->preset != BarButtonPresetEnum::Divider && button->IsVisible()) { pressed = button; break; }
			// 追加四段（任务 12-06 C）：属性面板打开、面板内色块悬停、色块按压、面板打开时切小尺寸（白板 worker 同一换档入口）。
			constexpr size_t swatch = 3;
			auto& swatchHover = owner->independentHoverRequests[static_cast<size_t>(BarIndependentHoverTarget::DrawAttributeColorSelect1) + swatch];
			constexpr int sizeSwitchFrame = 160, totalFrames = 200;
			bool switchFull = false;
			std::uint32_t switchMask = ~0u;
			LONG largeBodyHeight = 0, compactBodyHeight = 0;
			for (int frame = 0; frame < totalFrames && mismatch.empty(); ++frame)
			{
				if (pressed && (frame == 40 || frame == 46))
				{
					// 交互侧只写请求按下位，快照带请求、渲染图对账（B4）。
					pressed->hoverPressRequest.Press(frame == 40);
					owner->PublishExternalRenderSnapshot();
				}
				else if (frame == 56 || frame == 96 || frame == 116 || frame == 136 || frame == 142)
				{
					if (frame == 56) owner->barState.drawAttribute = true;
					else if (frame == 96) swatchHover.Enter();
					else if (frame == 116) swatchHover.Leave(Inkeys::UI::UI3::HoverLeave::Fade);
					else owner->drawAttributeSwatchFeedback[swatch].pressed = frame == 136;
					owner->PublishExternalRenderSnapshot();
				}
				else if (frame == sizeSwitchFrame)
				{
					owner->barStyle.appliedSizeMode = static_cast<int>(BarSizeMode::Compact);
					owner->barStyle.requestedSizeMode = static_cast<int>(BarSizeMode::Compact);
					owner->CollapseAuxiliaryPanelsForSizeSwitch(false);
					owner->barButtonSet.Load();
					owner->PublishExternalRenderSnapshot();
					switchMask = owner->ExternalPanelMask();
				}
				HostedBarFrame hosted;
				hosted.cursorSerial = static_cast<std::uint64_t>(frame) + 1;
				if (frame >= 4 && frame < 40) hosted.cursorLayout = POINT{bounds.left + 20 + (frame - 4) * 40, (bounds.top + bounds.bottom) / 2};
				time += interval;
				Pipeline::FrameContext context{epoch, Pipeline::GetSharedAssets(), time};
				if (owner->RenderExternalFrame(context,client,interval,&hosted) != Pipeline::FrameResult::Continue)
				{
					mismatch = "prepare frame " + std::to_string(frame);
					break;
				}
				const bool sameMapping = EqualRect(&bounds, &hosted.bounds) != FALSE;
				bounds = hosted.bounds;
				if (frame == sizeSwitchFrame - 1) largeBodyHeight = hosted.body.bottom - hosted.body.top;
				if (frame == sizeSwitchFrame) switchFull = hosted.damage.full;
				if (frame == totalFrames - 1) compactBodyHeight = hosted.body.bottom - hosted.body.top;
				const LONG width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
				if (!sameMapping && (FAILED(partial.Ensure(epoch,width,height)) || FAILED(full.Ensure(epoch,width,height))))
				{
					mismatch = "targets";
					break;
				}
				const RECT whole{0,0,width,height};
				const bool skip = sameMapping && !hosted.damage.full && IsRectEmpty(&hosted.damage.local);
				const RECT clip = !sameMapping || hosted.damage.full ? whole : hosted.damage.local;
				const auto draw = [&](FrameTarget& target, RECT area)
				{
					auto* dc = target.DeviceContext();
					dc->BeginDraw();
					dc->SetTransform(D2D1::Matrix3x2F::Identity());
					dc->PushAxisAlignedClip(D2D1::RectF(float(area.left),float(area.top),float(area.right),float(area.bottom)),
						D2D1_ANTIALIAS_MODE_ALIASED);
					dc->Clear(D2D1::ColorF(0,0.f));
					const HRESULT painted = hosted.paint(dc,epoch.generation);
					dc->PopAxisAlignedClip();
					const HRESULT ended = dc->EndDraw();
					return FAILED(painted) ? painted : ended;
				};
				HRESULT hr = draw(full, whole);
				if (SUCCEEDED(hr) && !skip) hr = draw(partial, clip);
				owner->CompleteExternalFrame(hr,false);
				if (FAILED(hr))
				{
					mismatch = "paint frame " + std::to_string(frame);
					break;
				}
				if (sameMapping && !hosted.damage.full && !skip)
				{
					++partialFrames;
					// 局部矩形须真的小于整块：把局部扩成整块而保留 full=false 也算违规。
					const auto area = [](RECT r) { return std::int64_t(r.right - r.left) * (r.bottom - r.top); };
					if (2 * area(clip) <= area(whole)) ++smallFrames;
				}
				else if (skip) ++skippedFrames;
				else ++fullFrames;
				Frame a, b;
				if (!ReadBitmap(partial.DeviceContext(),partial.TargetBitmap(),a) || !ReadBitmap(full.DeviceContext(),full.TargetBitmap(),b))
				{
					mismatch = "readback";
					break;
				}
				// 整块画面须确实随点光变化，否则比较没有意义。
				if (previous.Valid() && previous.width == b.width && previous.height == b.height && previous.bytes != b.bytes) ++changedFrames;
				previous = b;
				mismatch = Difference(a,b);
				if (!mismatch.empty()) mismatch = "frame " + std::to_string(frame) + " damage=" +
					std::to_string(clip.left) + "," + std::to_string(clip.top) + "," + std::to_string(clip.right) + "," +
					std::to_string(clip.bottom) + ": " + mismatch;
				++compared;
			}
			const std::string stats = "compared=" + std::to_string(compared) + " partial=" + std::to_string(partialFrames) +
				" full=" + std::to_string(fullFrames) + " skipped=" + std::to_string(skippedFrames) + " changed=" + std::to_string(changedFrames) +
				" small=" + std::to_string(smallFrames);
			report.Check(mismatch.empty() && compared >= 50 && smallFrames >= 10 && changedFrames >= 10 && pressed,
				"bar.hosted.partial-damage-matches-full", mismatch.empty() ? stats : mismatch + " " + stats);
			report.Check(true, "bar.hosted.partial-damage-stats " + stats);
			// 换档（面板打开时切小尺寸）：首帧整块；附属面板已由换档入口收起；本体高度按小尺寸度量（缩放 1）。
			const std::uint32_t auxiliary = BarPanelMask(BarPanelId::DrawAttribute) | BarPanelMask(BarPanelId::EraserAttribute)
				| BarPanelMask(BarPanelId::GeometryAttribute) | BarPanelMask(BarPanelId::More);
			const double expectedDrop = ResolveBarSizeMetrics(BarSizeMode::Large).barHeight - ResolveBarSizeMetrics(BarSizeMode::Compact).barHeight;
			const bool heightMatches = largeBodyHeight > 0 && compactBodyHeight > 0
				&& std::abs(static_cast<double>(largeBodyHeight - compactBodyHeight) - expectedDrop) <= 1.0;
			report.Check(mismatch.empty() && switchFull && !(switchMask & auxiliary) && heightMatches, "bar.hosted.size-switch",
				"full=" + std::to_string(switchFull) + " mask=" + std::to_string(switchMask) + " bodyHeight=" + std::to_string(largeBodyHeight)
				+ "->" + std::to_string(compactBodyHeight) + " expectedDrop=" + std::to_string(expectedDrop) + (mismatch.empty() ? "" : " " + mismatch));
		}

		// 快照到达本身不是出帧需求（任务 12-06 C，用户现象 U1）：静止后重发相同快照不光栅；
		// 光标在当前工具按钮内移动并逐帧重发快照，只重画点光影响区，局部累积与整块逐像素一致。
		void CheckHostedRepublish(Report& report)
		{
			struct RestoreOptions
			{
				bool animation = UiAnimationEnabled, edge = BarUiEdgeLightingEnabled, dynamic = BarUiDynamicEdgeLightingEnabled;
				~RestoreOptions()
				{
					UiAnimationEnabled = animation;
					BarUiEdgeLightingEnabled = edge;
					BarUiDynamicEdgeLightingEnabled = dynamic;
				}
			} restore;
			UiAnimationEnabled = BarUiEdgeLightingEnabled = BarUiDynamicEdgeLightingEnabled = true;
			// 与白板宿主相同的工作树初始化；按当前工具投影按钮状态，选中按钮即当前工具按钮。
			auto owner = std::make_unique<BarUISetClass>(BarInstancePolicy::Whiteboard());
			owner->ConfigureLocalizedTypography();
			InitializeUI(*owner);
			owner->barButtonSet.PresetInitialization();
			owner->barButtonSet.RegisterBuiltInComponents();
			owner->barButtonSet.Load();
			owner->barButtonSet.StateUpdate(GetStateModeSnapshot());
			owner->barState.fold = false;
			owner->barState.widgetPosition.mainBar = true;
			const auto epoch = Pipeline::GetDeviceEpoch();
			const RECT client{0,0,1920,1080};
			const auto interval = std::chrono::milliseconds(16);
			FrameTarget partial(FrameTargetKind::PlainBitmap), full(FrameTargetKind::PlainBitmap);
			RECT bounds{};
			auto time = std::chrono::steady_clock::now();
			std::shared_ptr<const BarExternalHitSnapshot> hits;
			std::string broken;
			struct Step { bool sameMapping = false, full = false, skip = false; RECT clip{}; } last;
			std::uint64_t cursorSerial = 0;
			// 一帧：整块目标每帧整块重画，局部目标只按损伤重画（空损伤不光栅），两者逐像素比较。
			const auto frame = [&](std::optional<POINT> cursor) -> bool
			{
				if (!broken.empty()) return false;
				HostedBarFrame hosted;
				hosted.cursorSerial = ++cursorSerial;
				hosted.cursorLayout = cursor;
				time += interval;
				Pipeline::FrameContext context{epoch, Pipeline::GetSharedAssets(), time};
				if (owner->RenderExternalFrame(context,client,interval,&hosted) != Pipeline::FrameResult::Continue)
				{
					broken = "prepare";
					return false;
				}
				if (auto pending = owner->PendingExternalFrameHits()) hits = std::move(pending);
				Step step;
				step.sameMapping = EqualRect(&bounds, &hosted.bounds) != FALSE;
				bounds = hosted.bounds;
				const LONG width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
				if (!step.sameMapping && (FAILED(partial.Ensure(epoch,width,height)) || FAILED(full.Ensure(epoch,width,height))))
				{
					broken = "targets";
					return false;
				}
				const RECT whole{0,0,width,height};
				step.skip = step.sameMapping && hosted.damage.Empty();
				step.full = !step.sameMapping || hosted.damage.full;
				step.clip = step.full ? whole : hosted.damage.local;
				const auto draw = [&](FrameTarget& target, RECT area)
				{
					auto* dc = target.DeviceContext();
					dc->BeginDraw();
					dc->SetTransform(D2D1::Matrix3x2F::Identity());
					dc->PushAxisAlignedClip(D2D1::RectF(float(area.left),float(area.top),float(area.right),float(area.bottom)),
						D2D1_ANTIALIAS_MODE_ALIASED);
					dc->Clear(D2D1::ColorF(0,0.f));
					const HRESULT painted = hosted.paint(dc,epoch.generation);
					dc->PopAxisAlignedClip();
					const HRESULT ended = dc->EndDraw();
					return FAILED(painted) ? painted : ended;
				};
				HRESULT hr = draw(full, whole);
				if (SUCCEEDED(hr) && !step.skip) hr = draw(partial, step.clip);
				// 与 Draw3 相同：判定无需光栅的批次按未光栅收尾。
				owner->CompleteExternalFrame(hr, true, !step.skip);
				Frame a, b;
				if (FAILED(hr) || !ReadBitmap(partial.DeviceContext(),partial.TargetBitmap(),a) || !ReadBitmap(full.DeviceContext(),full.TargetBitmap(),b))
				{
					broken = "paint or readback";
					return false;
				}
				if (const auto difference = Difference(a,b); !difference.empty())
				{
					broken = "partial-vs-full damage=" + std::to_string(step.clip.left) + "," + std::to_string(step.clip.top) + ","
						+ std::to_string(step.clip.right) + "," + std::to_string(step.clip.bottom) + ": " + difference;
					return false;
				}
				last = step;
				return true;
			};
			// 静置到空闲帧（无损伤）。
			owner->PublishExternalRenderSnapshot();
			bool idle = false;
			for (int i = 0; i < 400 && !idle && frame(std::nullopt); ++i) idle = i >= 60 && last.skip;
			// 重发相同快照：每次都是新快照对象，但没有任何推进事实，不出帧、不光栅。
			unsigned rasters = 0;
			for (int i = 0; i < 6 && idle; ++i)
			{
				owner->PublishExternalRenderSnapshot();
				if (frame(std::nullopt) && !last.skip) ++rasters;
			}
			report.Check(idle && broken.empty() && rasters == 0, "bar.hosted.republish-no-raster",
				"idle=" + std::to_string(idle) + " rasters=" + std::to_string(rasters) + " " + broken);

			// 当前工具按钮（选中态）内移动光标，每帧重发快照。
			std::optional<RECT> tool;
			if (hits)
				for (const auto& button : owner->barButtonSet.buttonList.Snapshot())
					if (button && button->IsVisible() && button->state->state == WidgetState::Selected)
						if (const auto found = hits->buttonById.find(button->id); found != hits->buttonById.end())
						{
							const auto& dip = found->second.boundsDip;
							tool = RECT{static_cast<LONG>(std::ceil(dip.left * hits->zoom)), static_cast<LONG>(std::ceil(dip.top * hits->zoom)),
								static_cast<LONG>(std::floor(dip.right * hits->zoom)), static_cast<LONG>(std::floor(dip.bottom * hits->zoom))};
							break;
						}
			unsigned moved = 0, partialFrames = 0;
			std::string why;
			for (int i = 0; i < 24 && tool && why.empty(); ++i)
			{
				const POINT cursor{tool->left + 2 + (tool->right - tool->left - 4) * i / 23, (tool->top + tool->bottom) / 2};
				owner->PublishExternalRenderSnapshot();
				if (!frame(cursor)) break;
				++moved;
				// 损伤横跨主栏全高；凸起抬高了图层块，占比按宽度判断，不受块内上下留白影响。
				if (last.full || 20 * (last.clip.right - last.clip.left) >= 11 * (bounds.right - bounds.left))
					why = std::format("frame {}{} cursor={},{} clip={},{},{},{} tile={}x{}", i, last.full ? " full" : " damage too large",
						cursor.x, cursor.y, last.clip.left, last.clip.top, last.clip.right, last.clip.bottom,
						bounds.right - bounds.left, bounds.bottom - bounds.top);
				else if (!last.skip) ++partialFrames;
			}
			report.Check(tool && broken.empty() && why.empty() && moved == 24 && partialFrames > 0, "bar.hosted.current-tool-cursor-partial",
				"tool=" + std::to_string(tool.has_value()) + " moved=" + std::to_string(moved) + " partial=" + std::to_string(partialFrames)
				+ " " + why + " " + broken);
		}

		// 白板悬停/按压反馈（任务 12-06 B4）：输入侧只写请求，快照只带请求，渲染图与桌面同一帧首对账。
		// 方式一：对当前可见的旧模式控件逐个写请求，只发布一次快照后逐帧推进（不重发快照，避开 R1 整块兜底）：
		// 进入后像素变化；首个变化帧之后只有局部损伤，局部累积与整块逐像素一致，且落在该控件命中矩形外扩范围内；
		// 离开后复原。主栏按压的局部损伤宽高与桌面同操作同一量级。方式二：路由输入端到端悬停一个色块。
		void CheckHostedHoverFeedback(Report& report)
		{
			using Target = BarIndependentHoverTarget;
			using Inkeys::UI::UI3::HoverLeave;
			struct RestoreOptions
			{
				bool animation = UiAnimationEnabled, edge = BarUiEdgeLightingEnabled, dynamic = BarUiDynamicEdgeLightingEnabled;
				~RestoreOptions()
				{
					UiAnimationEnabled = animation;
					BarUiEdgeLightingEnabled = edge;
					BarUiDynamicEdgeLightingEnabled = dynamic;
				}
			} restore;
			// 取色器段切到笔工具时登记恢复动作，用例结束（含提前返回）时恢复原工具。
			struct ToolGuard
			{
				std::function<void()> restore;
				~ToolGuard() { if (restore) restore(); }
			} toolGuard;
			// 动画开、光照关：排除点光带来的像素变化与损伤。
			UiAnimationEnabled = true;
			BarUiEdgeLightingEnabled = BarUiDynamicEdgeLightingEnabled = false;
			// 与白板宿主相同的工作树初始化（路由会话按形状表做命中，需要 InitializeUI）。
			auto owner = std::make_shared<BarUISetClass>(BarInstancePolicy::Whiteboard());
			owner->ConfigureLocalizedTypography();
			InitializeUI(*owner);
			owner->barButtonSet.PresetInitialization();
			owner->barButtonSet.RegisterBuiltInComponents();
			owner->barButtonSet.Load();
			// 白板实例按自己的工作区读取工具（与外部快照同源），按钮状态与呈现一致。
			const auto tool = GetBarWorkspaceStateModeSnapshot(true);
			owner->barButtonSet.StateUpdate(tool);
			owner->barState.fold = false;
			owner->barState.widgetPosition.mainBar = true;
			owner->barState.drawAttribute = true;
			owner->PublishExternalRenderSnapshot();
			const auto epoch = Pipeline::GetDeviceEpoch();
			const RECT client{0,0,1920,1080};
			const auto interval = std::chrono::milliseconds(16);
			FrameTarget partial(FrameTargetKind::PlainBitmap), full(FrameTargetKind::PlainBitmap);
			RECT bounds{};
			auto time = std::chrono::steady_clock::now();
			std::shared_ptr<const BarExternalHitSnapshot> hits;
			const auto text = [](const RECT& r) {
				return std::to_string(r.left) + "," + std::to_string(r.top) + "," + std::to_string(r.right) + "," + std::to_string(r.bottom);
			};
			// 帧准备、绘制、读回失败或局部累积与整块不一致后，其余断言都没有意义。
			std::string broken, phase;
			struct Step { bool sameMapping = false, full = false, skip = false; RECT clip{}; Frame pixels; } last;
			const auto frame = [&]() -> bool
			{
				if (!broken.empty()) return false;
				HostedBarFrame hosted;
				time += interval;
				Pipeline::FrameContext context{epoch, Pipeline::GetSharedAssets(), time};
				if (owner->RenderExternalFrame(context,client,interval,&hosted) != Pipeline::FrameResult::Continue)
				{
					broken = "prepare";
					return false;
				}
				if (auto pending = owner->PendingExternalFrameHits()) hits = std::move(pending);
				Step step;
				step.sameMapping = EqualRect(&bounds, &hosted.bounds) != FALSE;
				bounds = hosted.bounds;
				const LONG width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
				if (!step.sameMapping && (FAILED(partial.Ensure(epoch,width,height)) || FAILED(full.Ensure(epoch,width,height))))
				{
					broken = "targets";
					return false;
				}
				const RECT whole{0,0,width,height};
				step.skip = step.sameMapping && !hosted.damage.full && IsRectEmpty(&hosted.damage.local);
				step.full = !step.sameMapping || hosted.damage.full;
				step.clip = step.full ? whole : hosted.damage.local;
				const auto draw = [&](FrameTarget& target, RECT area)
				{
					auto* dc = target.DeviceContext();
					dc->BeginDraw();
					dc->SetTransform(D2D1::Matrix3x2F::Identity());
					dc->PushAxisAlignedClip(D2D1::RectF(float(area.left),float(area.top),float(area.right),float(area.bottom)),
						D2D1_ANTIALIAS_MODE_ALIASED);
					dc->Clear(D2D1::ColorF(0,0.f));
					const HRESULT painted = hosted.paint(dc,epoch.generation);
					dc->PopAxisAlignedClip();
					const HRESULT ended = dc->EndDraw();
					return FAILED(painted) ? painted : ended;
				};
				HRESULT hr = draw(full, whole);
				if (SUCCEEDED(hr) && !step.skip) hr = draw(partial, step.clip);
				Frame accumulated;
				const bool read = SUCCEEDED(hr) && ReadBitmap(partial.DeviceContext(),partial.TargetBitmap(),accumulated)
					&& ReadBitmap(full.DeviceContext(),full.TargetBitmap(),step.pixels);
				std::string difference = read ? Difference(accumulated, step.pixels) : std::string{};
				// 接受命中：方式二的路由输入按已呈现帧命中。
				owner->CompleteExternalFrame(hr,true);
				if (FAILED(hr))
				{
					broken = "paint";
					return false;
				}
				if (!read)
				{
					broken = "readback";
					return false;
				}
				if (!difference.empty())
				{
					broken = "[" + phase + "] partial-vs-full damage=" + text(step.clip) + ": " + difference;
					return false;
				}
				last = std::move(step);
				return true;
			};
			// 静置到空闲帧（无损伤）：之后的像素才是可比较的基线。
			const auto settle = [&](const std::string& name)
			{
				phase = name;
				owner->PublishExternalRenderSnapshot();
				for (int i = 0; i < 400 && frame(); ++i)
					if (i >= 60 && last.sameMapping && last.skip) return true;
				if (broken.empty()) broken = name + " never idle";
				return false;
			};
			const auto area = [&](const ButtonHitSnapshot* hit, LONG margin = 16) -> std::optional<RECT>
			{
				if (!hit || !hits || hit->boundsDip.right <= hit->boundsDip.left || hit->boundsDip.bottom <= hit->boundsDip.top) return std::nullopt;
				// 命中矩形换成块内像素，外扩抗锯齿、描边与按压缩放的余量。
				const double z = hits->zoom;
				return RECT{static_cast<LONG>(std::floor(hit->boundsDip.left * z)) - bounds.left - margin,
					static_cast<LONG>(std::floor(hit->boundsDip.top * z)) - bounds.top - margin,
					static_cast<LONG>(std::ceil(hit->boundsDip.right * z)) - bounds.left + margin,
					static_cast<LONG>(std::ceil(hit->boundsDip.bottom * z)) - bounds.top + margin};
			};
			const auto shapeArea = [&](BarUISetShapeEnum id, LONG margin = 16) -> std::optional<RECT>
			{
				if (!hits) return std::nullopt;
				const auto found = hits->shapeMembers.find(id);
				return found == hits->shapeMembers.end() ? std::nullopt : area(&found->second, margin);
			};
			const auto buttonArea = [&](const std::string& id) -> std::optional<RECT>
			{
				if (!hits) return std::nullopt;
				const auto found = hits->buttonById.find(id);
				return found == hits->buttonById.end() ? std::nullopt : area(&found->second);
			};
			unsigned probes = 0, partialFrames = 0, thicknessProbes = 0, penProbes = 0;
			std::vector<std::string> skipped;
			const auto probe = [&](const std::string& name, std::optional<RECT> expected, const std::function<void()>& enter,
				const std::function<void()>& leave, SIZE* extent = nullptr)
			{
				if (!broken.empty()) return;
				++probes;
				const std::string check = "bar.hosted.hover." + name;
				if (!expected)
				{
					report.Check(false, check, "no presented hit rect");
					return;
				}
				const Frame before = last.pixels;
				std::string why;
				SIZE largest{};
				// 首个变化帧之后：只许局部（或空）损伤，面积不超过块的一半，且落在控件命中矩形外扩范围内。
				const auto local = [&](int i)
				{
					if (!last.sameMapping) { why = "mapping changed at frame " + std::to_string(i); return false; }
					if (last.skip) return true;
					if (last.full) { why = "full damage at frame " + std::to_string(i); return false; }
					const RECT whole{0,0,bounds.right - bounds.left,bounds.bottom - bounds.top};
					const auto areaOf = [](const RECT& r) { return std::int64_t(r.right - r.left) * (r.bottom - r.top); };
					RECT inside{};
					IntersectRect(&inside, &last.clip, &*expected);
					if (!EqualRect(&inside, &last.clip) || 2 * areaOf(last.clip) > areaOf(whole))
					{
						why = "damage " + text(last.clip) + " outside " + text(*expected) + " at frame " + std::to_string(i);
						return false;
					}
					largest.cx = (std::max)(largest.cx, last.clip.right - last.clip.left);
					largest.cy = (std::max)(largest.cy, last.clip.bottom - last.clip.top);
					++partialFrames;
					return true;
				};
				enter();
				owner->PublishExternalRenderSnapshot();
				int first = -1;
				for (int i = 0; i < 24 && why.empty() && frame(); ++i)
				{
					if (first >= 0) (void)local(i);
					else if (!last.sameMapping) why = "mapping changed at frame " + std::to_string(i);
					else if (last.pixels.bytes != before.bytes) first = i;
				}
				if (why.empty() && first < 0) why = "no pixel change after enter";
				// 离开：首帧（快照到达）之后同样只许局部损伤，直到像素回到进入前并空闲。
				leave();
				owner->PublishExternalRenderSnapshot();
				bool restored = false;
				for (int i = 0; i < 120 && why.empty() && frame(); ++i)
				{
					if (i > 0 && !local(i)) break;
					if (last.skip && last.pixels.bytes == before.bytes) { restored = true; break; }
				}
				if (why.empty() && !restored) why = "pixels not restored after leave";
				report.Check(broken.empty() && why.empty(), check, broken.empty() ? why : broken);
				if (extent) *extent = largest;
			};
			const auto independent = [&](const std::string& name, Target target, BarUISetShapeEnum hit, bool expected,
				std::optional<BarUISetShapeEnum> group = std::nullopt)
			{
				if (!expected)
				{
					// 当前工具下渲染侧不允许该控件悬停，交互侧也不会写进入请求。
					skipped.push_back(name);
					return;
				}
				auto expectedArea = shapeArea(hit);
				if (group)
				{
					// 粗细档与桌面同操作一样按整组登记损伤（桌面 n.draw.thickness-*.hover 为 276x136）；
					// 整组登记含按钮外框阴影与抗锯齿外扩（实测约 18px），组矩形外扩 24px。
					const auto container = shapeArea(*group, 24);
					if (expectedArea && container) UnionRect(&*expectedArea, &*expectedArea, &*container);
					else expectedArea.reset();
				}
				auto& request = owner->independentHoverRequests[static_cast<size_t>(target)];
				probe(name, expectedArea, [&request] { request.Enter(); }, [&request] { request.Leave(HoverLeave::Fade); });
			};
			const auto hoverable = [](const std::shared_ptr<BarButtonClass>& button)
			{
				return button && button->preset != BarButtonPresetEnum::Divider && button->IsVisible()
					&& button->state->state != WidgetState::Disable && button->state->state != WidgetState::Selected;
			};

			// 主栏 + 绘制属性面板。
			bool ready = settle("draw-attribute");
			report.Check(ready, "bar.hosted.hover.baseline", broken);
			if (!ready) return;
			std::shared_ptr<BarButtonClass> pressTarget;
			unsigned index = 0;
			for (const auto& button : owner->barButtonSet.buttonList.Snapshot())
			{
				++index;
				if (!hoverable(button)) continue;
				if (!pressTarget) pressTarget = button;
				probe("main." + button->id + "#" + std::to_string(index), buttonArea(button->id),
					[button] { button->hoverPressRequest.Enter(); }, [button] { button->hoverPressRequest.Leave(HoverLeave::Fade); });
			}
			SIZE pressExtent{};
			if (pressTarget)
				probe("main.press." + pressTarget->id, buttonArea(pressTarget->id), [pressTarget] { pressTarget->hoverPressRequest.Press(true); },
					[pressTarget] { pressTarget->hoverPressRequest.Press(false); }, &pressExtent);
			// 桌面同操作（--ui3-attribute-dirty-test 的 n.main.preset2.press）呈现损伤为 90x86，只比较宽高量级。
			constexpr SIZE desktopPress{90, 86};
			report.Check(broken.empty() && pressTarget && pressExtent.cx * 2 >= desktopPress.cx && pressExtent.cx <= desktopPress.cx * 2
				&& pressExtent.cy * 2 >= desktopPress.cy && pressExtent.cy <= desktopPress.cy * 2, "bar.hosted.hover.main-press-extent",
				"hosted=" + std::to_string(pressExtent.cx) + "x" + std::to_string(pressExtent.cy) + " desktop=90x86");
			for (size_t i = 0; i < owner->drawAttributeSwatchFeedback.size(); ++i)
				independent("swatch" + std::to_string(i + 1), static_cast<Target>(static_cast<int>(Target::DrawAttributeColorSelect1) + i),
					static_cast<BarUISetShapeEnum>(static_cast<int>(BarUISetShapeEnum::DrawAttributeBar_ColorSelect1) + i), true);
			independent("picker-entry", Target::DrawAttributeColorPickerEntry, BarUISetShapeEnum::DrawAttributeBar_ColorSelect12, true);
			// 允许条件与渲染侧 UpdateHoverAnimation 相同（按当前工具）。
			const auto mode = tool.Pen.ModeSelect;
			const auto pen = [&](const std::string& name, Target target, BarUISetShapeEnum hit, bool expected)
			{
				if (expected) ++penProbes;
				independent(name, target, hit, expected);
			};
			pen("brush", Target::DrawAttributeBrush, BarUISetShapeEnum::DrawAttributeBar_Brush1, mode != PenModeSelectEnum::IdtPenHardPen);
			pen("soft-pen", Target::DrawAttributeSoftPen, BarUISetShapeEnum::DrawAttributeBar_SoftPen, mode != PenModeSelectEnum::IdtPenSoftPen);
			pen("laser", Target::DrawAttributeLaser, BarUISetShapeEnum::DrawAttributeBar_Laser, true);
			pen("highlight", Target::DrawAttributeHighlight, BarUISetShapeEnum::DrawAttributeBar_Highlight1,
				mode != PenModeSelectEnum::IdtPenHighlighter1);
			const bool annotation = !tool.laserActive && PenModeSupportsAnnotationLine(mode);
			pen("pen-type-extension", Target::DrawAttributePenTypeExtension, BarUISetShapeEnum::DrawAttributeBar_PenTypeExtensionHit, annotation);
			const bool presetMode = PenModeUsesThicknessPresets(mode, tool) || IsLaserThicknessPresetMode(tool);
			const std::array<std::pair<Target, BarUISetShapeEnum>, 3> presets{{
				{Target::DrawAttributeThicknessFine, BarUISetShapeEnum::DrawAttributeBar_ThicknessFine},
				{Target::DrawAttributeThicknessMedium, BarUISetShapeEnum::DrawAttributeBar_ThicknessMedium},
				{Target::DrawAttributeThicknessCoarse, BarUISetShapeEnum::DrawAttributeBar_ThicknessCoarse}}};
			for (size_t i = 0; i < presets.size(); ++i)
			{
				const bool expected = presetMode && !IsBarThicknessPresetSelected(mode, i, owner->barStyle.dpiZoom, tool);
				if (expected) ++thicknessProbes;
				independent("thickness" + std::to_string(i), presets[i].first, presets[i].second, expected,
					BarUISetShapeEnum::DrawAttributeBar_ThicknessSelect);
			}
			const bool adjust = presetMode && !tool.laserActive
				&& owner->barState.drawAttributeBar.thicknessViewMode == ThicknessViewMode::Preview;
			if (adjust) ++thicknessProbes;
			independent("thickness-adjust", Target::DrawAttributeThicknessAdjust, BarUISetShapeEnum::DrawAttributeBar_ThicknessAdjust, adjust,
				BarUISetShapeEnum::DrawAttributeBar_ThicknessSelect);

			// 笔型菜单：自由线与批注信息角标。
			if (annotation && broken.empty())
			{
				owner->barState.drawAttributeBar.penTypeMenuOpen = true;
				if (settle("pen-type-menu"))
				{
					independent("pen-type-free-line", Target::DrawAttributePenTypeFreeLine, BarUISetShapeEnum::DrawAttributeBar_PenTypeMenuFreeLine, true);
					independent("annotation-info", Target::DrawAttributeAnnotationInfo, BarUISetShapeEnum::DrawAttributeBar_ThicknessAnnotationInfoHit, true);
				}
				owner->barState.drawAttributeBar.penTypeMenuOpen = false;
				(void)settle("pen-type-menu-close");
			}
			else skipped.push_back("pen-type-menu");

			// 取色器：独立目标（色调、关闭）与取色器内部通道（SetHover → RequestedHover 进快照）。
			// 渲染侧只在笔工具下提供取色器（colorPickerAvailable）：与 --ui3-attribute-dirty-test 相同，显式切到笔工具；
			// 本段与之后的路由段都在笔工具下执行，用例结束（toolGuard 析构）恢复原工具。
			unsigned pickerProbes = 0;
			if (broken.empty() && tool.StateModeSelect != StateModeSelectEnum::IdtPen)
			{
				(void)ChangeStateModeToPen();
				toolGuard.restore = [mode = tool.StateModeSelect]
				{
					switch (mode)
					{
					case StateModeSelectEnum::IdtEraser: (void)ChangeStateModeToEraser(); break;
					case StateModeSelectEnum::IdtShape: (void)ChangeStateModeToShape(); break;
					case StateModeSelectEnum::IdtClickThrough: (void)ChangeStateModeToClickThrough(); break;
					default: (void)ChangeStateModeToSelection(); break;
					}
				};
				owner->barButtonSet.StateUpdate(GetStateModeSnapshot());
				(void)settle("pen-tool");
			}
			if (broken.empty())
			{
				owner->barState.drawAttributeBar.colorPickerOpen = true;
				if (settle("color-picker"))
				{
					// 取色器按钮悬停与桌面一样按整块取色器面板登记损伤（桌面 n.draw.picker.tone 为 [67,2,389,234]，322x232）：
					// 容纳矩形取按钮命中矩形与面板视觉范围外扩 24px 的并集。
					const auto pickerArea = [&](ColorPickerPart part) -> std::optional<RECT>
					{
						if (!hits || !hits->picker) return std::nullopt;
						auto button = area(part == ColorPickerPart::Tone ? &hits->picker->tone : &hits->picker->close);
						const auto& panel = hits->panels[static_cast<size_t>(BarPanelId::ColorPicker)].visualBounds;
						if (!button || panel.right <= panel.left || panel.bottom <= panel.top) return std::nullopt;
						const RECT container{static_cast<LONG>(std::floor(panel.left)) - bounds.left - 24,
							static_cast<LONG>(std::floor(panel.top)) - bounds.top - 24,
							static_cast<LONG>(std::ceil(panel.right)) - bounds.left + 24,
							static_cast<LONG>(std::ceil(panel.bottom)) - bounds.top + 24};
						UnionRect(&*button, &*button, &container);
						return button;
					};
					for (const auto [name, target, part] : {std::tuple{"picker-tone", Target::DrawAttributeColorPickerTone, ColorPickerPart::Tone},
						std::tuple{"picker-close", Target::DrawAttributeColorPickerClose, ColorPickerPart::Close}})
					{
						auto& request = owner->independentHoverRequests[static_cast<size_t>(target)];
						++pickerProbes;
						probe(name, pickerArea(part), [&request] { request.Enter(); }, [&request] { request.Leave(HoverLeave::Fade); });
					}
					++pickerProbes;
					probe("picker-internal-tone", pickerArea(ColorPickerPart::Tone), [&] { owner->colorPicker.SetHover(ColorPickerPart::Tone); },
						[&] { owner->colorPicker.SetHover(ColorPickerPart::Outside); });
				}
				owner->barState.drawAttributeBar.colorPickerOpen = false;
				(void)settle("color-picker-close");
			}

			// More 面板：显式 More 项、forcedOverflow 项与关闭按钮。
			const auto moreButtons = owner->barButtonSet.GetMoreButtonSnapshot();
			const size_t overflowCount = moreButtons.forcedOverflow.size();
			if (broken.empty())
			{
				owner->barState.drawAttribute = false;
				owner->barState.moreExpanded = true;
				if (settle("more"))
				{
					index = 0;
					for (const auto* list : {&moreButtons.explicitMore, &moreButtons.forcedOverflow})
						for (const auto& button : *list)
						{
							++index;
							if (!hoverable(button)) continue;
							probe("more." + button->id + "#" + std::to_string(index), buttonArea(button->id),
								[button] { button->hoverPressRequest.Enter(); }, [button] { button->hoverPressRequest.Leave(HoverLeave::Fade); });
						}
					independent("more-close", Target::MoreClose, BarUISetShapeEnum::MorePanelCloseHit, !owner->barState.moreClosePress);
				}
				owner->barState.moreExpanded = false;
				owner->barState.drawAttribute = true;
				(void)settle("more-close");
			}

			// 方式二：路由输入端到端，走生产发布路径（Deliver → worker 会话写请求 → worker 发布快照 → 渲染图对账）。
			// 离屏 worker 线程运行生产 Poll；publishFrames=true 时快照只由 worker 发布，测试不再手动发布。
			bool routed = false;
			std::string routedWhy;
			// 路由按下要绑定白板场景的动作身份（与 --ui3-input-worker-test 相同），否则 Down 被取消并整体收尾。
			std::optional<Inkeys::Testing::WorkspaceSceneScope> routedScene;
			if (broken.empty())
			{
				routedScene.emplace(WorkspaceScene::Whiteboard);
				if (!*routedScene) routedWhy = "workspace scene";
				(void)settle("routed");
			}
			if (broken.empty() && routedWhy.empty())
			{
				constexpr size_t swatch = 3;
				const auto key = static_cast<BarUISetShapeEnum>(static_cast<int>(BarUISetShapeEnum::DrawAttributeBar_ColorSelect1) + swatch);
				const auto target = static_cast<Target>(static_cast<int>(Target::DrawAttributeColorSelect1) + swatch);
				// 工作树不出帧（inhX 为 0）：在块内扫描网格，用与会话相同的已呈现命中求命中点（worker 启动前完成）。
				const double zoom = (std::max)(0.000001, owner->BottomDockPresentedSnapshot().zoom);
				const auto hitPoint = [&](const auto& shape) -> std::optional<POINT>
				{
					const auto hitAt = [&](LONG x, LONG y) { return shape && owner->HitTestPresentedShape(*shape, x / zoom, y / zoom); };
					std::int64_t sumX = 0, sumY = 0, count = 0;
					for (LONG y = bounds.top; y < bounds.bottom; y += 2)
						for (LONG x = bounds.left; x < bounds.right; x += 2)
							if (hitAt(x, y)) { sumX += x; sumY += y; ++count; }
					if (!count) return std::nullopt;
					const POINT point{static_cast<LONG>(sumX / count), static_cast<LONG>(sumY / count)};
					return hitAt(point.x, point.y) ? std::optional<POINT>(point) : std::nullopt;
				};
				const auto swatchPoint = hitPoint(owner->shapeMap[key]);
				// 取色入口（独立目标，笔工具下可用）：按下续接断言用，松开在入口外，不打开取色器。
				const auto entryPoint = hitPoint(owner->shapeMap[BarUISetShapeEnum::DrawAttributeBar_ColorSelect12]);
				auto& request = owner->independentHoverRequests[static_cast<size_t>(target)];
				auto& entryRequest = owner->independentHoverRequests[static_cast<size_t>(Target::DrawAttributeColorPickerEntry)];
				auto worker = CreateOffscreenInteractionWorker();
				auto input = worker ? BarUISetClass::RegisterRoutedInput(owner, {0xB4B4, 1}, [] {}, true) : nullptr;
				const bool registered = worker && input;
				const auto await = [](const auto& condition)
				{
					const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(5);
					while (!condition())
					{
						if (std::chrono::steady_clock::now() >= limit) return false;
						std::this_thread::sleep_for(std::chrono::milliseconds(1));
					}
					return true;
				};
				// 渲染帧与 worker 发布并发：逐帧推进直到条件成立（快照何时到达由 worker 决定）。
				const auto framesUntil = [&](const auto& condition, int limit)
				{
					for (int i = 0; i < limit && frame(); ++i)
					{
						if (condition()) return true;
						std::this_thread::sleep_for(std::chrono::milliseconds(1));
					}
					return false;
				};
				Inkeys::UI::Bar::Input::BarPointerInput event{};
				event.sample.source = Inkeys::Input::UiPointer::Source::Mouse;
				event.sample.generation = 1;
				const auto send = [&](POINT p, Inkeys::Input::UiPointer::Kind kind, std::uint64_t captureToken)
				{
					event.layoutPoint = p;
					event.sample.kind = kind;
					event.sample.screen = p;
					event.captureToken = captureToken;
					return input && input->Deliver(event);
				};
				const POINT away{-30000, -30000};
				using Kind = Inkeys::Input::UiPointer::Kind;
				const Frame before = last.pixels;
				// 悬停色块 → worker 发布 → 像素变化；移出 → 淡出离开 → 复原。
				const bool delivered = swatchPoint && send(*swatchPoint, Kind::Move, 0);
				const bool enteredSeen = delivered && await([&] { return request.Read().hovered; });
				const auto entered = request.Read();
				const bool changed = enteredSeen && framesUntil([&] { return last.pixels.bytes != before.bytes; }, 400);
				const bool departed = send(away, Kind::Move, 0);
				const bool leftSeen = departed && await([&] { return !request.Read().hovered; });
				const auto left = request.Read();
				const bool restored = leftSeen && framesUntil([&] { return last.skip && last.pixels.bytes == before.bytes; }, 600);
				// 独立目标按下：悬停取色入口后按下，请求为 PressContinue 离开；在入口外松开不激活。
				const bool entryHovered = entryPoint && send(*entryPoint, Kind::Move, 0)
					&& await([&] { return entryRequest.Read().hovered; });
				const bool entryDown = entryHovered && send(*entryPoint, Kind::Down, 0x51);
				const bool entryPressSeen = entryDown && await([&] { return !entryRequest.Read().hovered; });
				const auto entryPress = entryRequest.Read();
				const bool entryUp = entryDown && send(away, Kind::Up, 0x51);
				// 结束交互：悬停色块后冻结注册，worker 收尾（FinishInteraction）立即离开悬停目标。
				const bool rehovered = entryUp && swatchPoint && send(*swatchPoint, Kind::Move, 0)
					&& await([&] { return request.Read().hovered; });
				bool unregistered = !input;
				if (input)
				{
					input->Freeze();
					unregistered = await([&] { return input->Unregister(); });
				}
				const auto finished = request.Read();
				input.reset();
				worker.reset();
				routed = registered && unregistered && enteredSeen && entered.hovered && changed && !left.hovered
					&& left.leave == HoverLeave::Fade && left.serial > entered.serial && restored
					&& entryPressSeen && entryPress.leave == HoverLeave::PressContinue && rehovered
					&& !finished.hovered && finished.leave == HoverLeave::Immediate;
				routedWhy = "registered=" + std::to_string(registered) + " points=" + std::to_string(swatchPoint.has_value()) + "/" + std::to_string(entryPoint.has_value())
					+ " delivered=" + std::to_string(delivered) + " entered=" + std::to_string(enteredSeen)
					+ " changed=" + std::to_string(changed) + " left=" + std::to_string(leftSeen && !left.hovered)
					+ "/" + std::to_string(static_cast<int>(left.leave)) + " restored=" + std::to_string(restored)
					+ " entryHovered=" + std::to_string(entryHovered) + " entryPress=" + std::to_string(entryPressSeen)
					+ "/" + std::to_string(static_cast<int>(entryPress.leave)) + " entryUp=" + std::to_string(entryUp)
					+ " rehovered=" + std::to_string(rehovered) + " finished=" + std::to_string(finished.hovered)
					+ "/" + std::to_string(static_cast<int>(finished.leave)) + " unregistered=" + std::to_string(unregistered);
			}
			report.Check(broken.empty() && routed, "bar.hosted.hover.routed-swatch", broken.empty() ? routedWhy : broken);
			std::string skippedText;
			for (const auto& name : skipped) skippedText += (skippedText.empty() ? "" : "/") + name;
			const std::string stats = "probes=" + std::to_string(probes) + " partialFrames=" + std::to_string(partialFrames)
				+ " penProbes=" + std::to_string(penProbes) + " thicknessProbes=" + std::to_string(thicknessProbes)
				+ " forcedOverflow=" + std::to_string(overflowCount) + " tool=" + std::to_string(static_cast<int>(tool.StateModeSelect))
				+ "/" + std::to_string(static_cast<int>(mode)) + " skipped=" + (skippedText.empty() ? "-" : skippedText);
			// 覆盖不能空转：至少有主栏、11 个色块、一个笔型与一个粗细控件被实际验证；取色器色调/关闭/内部通道三个探针必须执行。
			report.Check(broken.empty() && probes >= 20 && penProbes > 0 && thicknessProbes > 0 && pickerProbes == 3, "bar.hosted.hover.coverage",
				broken.empty() ? stats + " pickerProbes=" + std::to_string(pickerProbes) : broken + " " + stats);
			report.Check(true, "bar.hosted.hover-stats " + stats);
		}

		// 组件页预览按管线计划局部重画（任务 12-06 F，ui3-layers §7.1）：两份同输入的预览实例，一份走生产呈现
		// （Plan → PreviewSink::Paint 按计划损伤裁剪、纹理跨帧保留 → Complete），一份每帧整块重画，逐帧逐像素比较。
		// 脚本覆盖悬停与点光、按压、三个面板开合、More 开合、抓起与取消；静止段不出帧。
		void CheckPreviewSurfacePartial(Report& report)
		{
			struct RestoreOptions
			{
				bool animation = UiAnimationEnabled;
				~RestoreOptions() { UiAnimationEnabled = animation; }
			} restore;
			UiAnimationEnabled = true;
			const auto epoch = Pipeline::GetDeviceEpoch();
			const auto assets = Pipeline::GetSharedAssets();
			ComPtr<ID2D1DeviceContext> dc;
			if (!epoch.d2dDevice || FAILED(epoch.d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc)))
			{
				report.Check(false, "preview.surface.device");
				return;
			}
			for (const auto mode : {BarSizeMode::Large, BarSizeMode::Compact})
			{
				const std::string name = std::string("preview.surface.") + (mode == BarSizeMode::Large ? "large" : "compact");
				auto model = Reset(mode);
				model[Segment::More].push_back({BarComponentId::Explorer});
				BarContentInstance partial, full;
				constexpr std::uint64_t revision = 1;
				partial.SetLayout(model, revision);
				full.SetLayout(model, revision);
				PreviewInputs input;
				input.time = std::chrono::steady_clock::time_point{} + std::chrono::seconds(1);
				// 带越界区：面板可越出预览块向上绘制，清空区不与预览 extent 求交。
				input.width = 1200; input.height = 360; input.overflowTop = 60;
				input.sizeMode = mode;
				input.targetHeight = ResolveBarSizeMetrics(mode).barHeight;
				input.typography = BarContentInstance::CurrentTypography();
				input.writeFactory = assets.dwriteFactory.Get(); input.fonts = assets.fontCollection.Get();
				constexpr UINT width = 1200, height = 420;
				const RECT block{0, 0, LONG(width), LONG(height)};
				const auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
					D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
				ComPtr<ID2D1Bitmap1> partialBitmap, fullBitmap;
				if (FAILED(dc->CreateBitmap({width, height}, nullptr, 0, &properties, &partialBitmap))
					|| FAILED(dc->CreateBitmap({width, height}, nullptr, 0, &properties, &fullBitmap)))
				{
					report.Check(false, name + ".bitmaps");
					continue;
				}
				PreviewSink partialSink{partial.Target()}, fullSink{full.Target()};
				bool discard = false, first = true;
				int frames = 0, rasterFrames = 0, partialFrames = 0;
				std::string mismatch;
				// 一帧：两实例同输入推进；局部实例只按计划光栅（纹理保留其余像素），参照实例每帧整块重画。
				auto step = [&]() -> bool
				{
					input.time += std::chrono::milliseconds(16);
					const auto a = partial.Advance(input);
					const auto b = full.Advance(input);
					const auto plan = partial.Plan(false, first);
					bool ok = true;
					if (plan.raster)
						ok = SUCCEEDED(partialSink.Paint(dc.Get(), partialBitmap.Get(), epoch.generation, block, plan.damage,
							[&] { return partial.Draw(partial.Target(), a); }, discard));
					partial.Complete(plan, ok);
					const auto reference = full.Plan(false, first);
					const bool drawn = SUCCEEDED(fullSink.Paint(dc.Get(), fullBitmap.Get(), epoch.generation, block, block,
						[&] { return full.Draw(full.Target(), b); }, discard));
					full.Complete(reference, drawn);
					first = false;
					++frames;
					if (plan.raster)
					{
						++rasterFrames;
						if (!EqualRect(&plan.damage, &block)) ++partialFrames;
					}
					if (mismatch.empty())
					{
						Frame x, y;
						if (!ok || !drawn || !ReadBitmap(dc.Get(), partialBitmap.Get(), x) || !ReadBitmap(dc.Get(), fullBitmap.Get(), y))
							mismatch = "frame " + std::to_string(frames) + ": paint/readback";
						else if (auto difference = Difference(x, y); !difference.empty())
							mismatch = "frame " + std::to_string(frames) + ": " + difference;
					}
					return plan.raster;
				};
				auto run = [&](int count)
				{
					int rastered = 0;
					for (int i = 0; i < count; ++i) rastered += step() ? 1 : 0;
					return rastered;
				};
				auto find = [&](BarContentInstance& instance, const char* id) -> std::optional<PreviewHit>
				{
					for (const auto& hit : instance.Geometry().items)
						if (hit.kind == PreviewHitKind::Item && hit.position && model[hit.position->segment][hit.position->index].Id == id)
							return hit;
					return std::nullopt;
				};
				auto center = [](D2D1_RECT_F r) { return D2D1::Point2F((r.left + r.right) / 2, (r.top + r.bottom) / 2); };
				auto point = [&](std::optional<D2D1_POINT_2F> at, int count)
				{
					input.pointer = at;
					++input.pointerSerial;
					return run(count);
				};
				// 同一点击施加到两个实例（命中各取自己已发布的几何）：按下若干帧、抬起，再执行动作。
				auto click = [&](const char* id, int pressFrames)
				{
					const auto ha = find(partial, id), hb = find(full, id);
					if (!ha || !hb || !partial.Press(*ha) || !full.Press(*hb)) return false;
					run(pressFrames);
					partial.ReleasePress();
					full.ReleasePress();
					return partial.Activate(*ha) && full.Activate(*hb);
				};
				bool scripted = true;
				run(90);
				const int idle = run(30);
				// 悬停与点光：停在绘制按钮上，再沿主栏扫过，最后移出预览。
				if (const auto draw = find(partial, BarButtonId::Draw))
				{
					point(center(draw->rect), 40);
					const auto body = partial.Geometry().body;
					for (int i = 0; i <= 24; ++i)
						point(D2D1::Point2F(body.left + (body.right - body.left) * i / 24.0f, (body.top + body.bottom) / 2), 1);
				}
				else scripted = false;
				point(std::nullopt, 40);
				// 按压与三个面板开合（再次点击同一工具才开合面板）；面板打开时指针停在第一个面板项上。
				for (const char* tool : {BarButtonId::Draw, BarButtonId::Geometry, BarButtonId::Eraser})
				{
					if (partial.OpenPanel() == PreviewPanel::None && tool != BarButtonId::Draw)
					{
						scripted = click(tool, 6) && scripted;
						run(30);
					}
					scripted = click(tool, 6) && partial.OpenPanel() != PreviewPanel::None && scripted;
					run(40);
					const auto& items = partial.Geometry().panelItems;
					if (!items.empty()) point(center(items.front().rect), 30);
					point(std::nullopt, 10);
					scripted = click(tool, 6) && partial.OpenPanel() == PreviewPanel::None && scripted;
					run(40);
				}
				// More 开合。
				partial.SetMoreExpanded(true);
				full.SetMoreExpanded(true);
				run(40);
				partial.SetMoreExpanded(false);
				full.SetMoreExpanded(false);
				run(40);
				// 拖放：抓起一项（收拢）再取消（放回并播放加入动画）。
				if (const auto eraser = find(partial, BarButtonId::Eraser); eraser && eraser->position)
				{
					scripted = partial.Lift(*eraser->position, revision) && full.Lift(*eraser->position, revision) && scripted;
					run(30);
					partial.CancelLift();
					full.CancelLift();
				}
				else scripted = false;
				run(60);
				const int tail = run(30);
				const std::string stats = "frames=" + std::to_string(frames) + " raster=" + std::to_string(rasterFrames)
					+ " partial=" + std::to_string(partialFrames) + " idle=" + std::to_string(idle) + " tail=" + std::to_string(tail);
				report.Check(scripted, name + ".script", stats);
				report.Check(mismatch.empty() && partialFrames >= 20, name + ".partial-matches-full", mismatch.empty() ? stats : mismatch + " " + stats);
				report.Check(idle == 0 && tail == 0, name + ".idle-no-raster", stats);
				report.Check(true, name + "-stats " + stats);
			}
		}

		// 插件可用性（任务 12-06 A，R6）：只用 UI3 公开接口搭一个最小表面——两个图元、成员登记表、
		// 表面帧管线、光照阶段与帧目标，不经过主栏。按管线给出的刷新范围局部重画，累积结果须与每帧整块重画
		// 逐像素一致；动画与点光都停下后只补一个末帧，此后不再出帧。
		void CheckMinimalUi3Surface(Report& report)
		{
			struct RestoreOptions
			{
				bool animation = UiAnimationEnabled;
				~RestoreOptions() { UiAnimationEnabled = animation; }
			} restore;
			UiAnimationEnabled = true;
			constexpr LONG width = 240, height = 80;
			const RECT window{0, 0, width, height};
			const auto epoch = Pipeline::GetDeviceEpoch();
			UIRendering partialRenderer, fullRenderer;
			FrameTarget partial(partialRenderer, FrameTargetKind::PlainBitmap), full(fullRenderer, FrameTargetKind::PlainBitmap);
			if (FAILED(partial.Ensure(epoch, width, height)) || FAILED(full.Ensure(epoch, width, height)))
			{
				report.Check(false, "surface.minimal-host", "targets");
				return;
			}
			// 一个带点光描边的底板与一个淡入的色块。
			UiShapeClass base(10, 10, 220, 60, 12.0, 12.0, 2.0, RGB(40, 44, 52), RGB(200, 200, 200));
			base.frameRendering = UiFrameRenderingEnum::PointLight;
			UiShapeClass chip(150, 25, 30, 30, 6.0, 6.0, std::nullopt, RGB(0, 200, 220), std::nullopt);
			base.enable.Initialization(true);
			chip.enable.Initialization(true);
			base.pct.SetDirect(1.0);
			chip.pct.SetDirect(0.0);
			(void)base.UpInh(UiInheritClass(base.x.val, base.y.val));
			(void)chip.UpInh(UiInheritClass(chip.x.val, chip.y.val));
			VisualDirtyRegistry registry;
			VisualSamplerContext samplerContext;
			samplerContext.zoom = [] { return 1.0; };
			const auto group = registry.AddGroup([](VisualGroupSample& sample) { sample.visible = true; });
			(void)registry.Add(group, MakeVisualSampler(base, samplerContext), "base");
			(void)registry.Add(group, MakeVisualSampler(chip, samplerContext), "chip");
			DirtyRegionTracker tracker;
			SurfacePresentDecision decision;
			SurfaceFramePipeline pipeline{tracker, decision};
			LightingStateMachine lighting;
			constexpr DirtyVisualKey registryKey = 1, primaryKey = 2, cursorKey = 3;
			partialRenderer.SetFrameZoom(1.0);
			fullRenderer.SetFrameZoom(1.0);
			const auto draw = [&](FrameTarget& target, UIRendering& renderer, const RECT& area)
			{
				FrameTransaction transaction(target, D2D1::RectF(float(area.left), float(area.top), float(area.right), float(area.bottom)));
				if (!transaction.Active()) return false;
				auto* dc = transaction.DeviceContext();
				(void)renderer.Shape(dc, base, UiInheritClass(base.inhX, base.inhY));
				(void)renderer.Shape(dc, chip, UiInheritClass(chip.inhX, chip.inhY));
				return transaction.Commit({}).PixelsCommitted();
			};
			int frames = 0, rasterFrames = 0, partialFrames = 0, idleFrames = 0, changedFrames = 0, lastPresentIndex = -1;
			std::string mismatch;
			Frame previous;
			for (int index = 0; index < 110 && mismatch.empty(); ++index)
			{
				++frames;
				const double dt = 1.0 / 60.0;
				if (index == 5) chip.pct.SetTar(1.0, 0.25);
				const auto context = UiAnimationAdvanceContextClass::ForFrame(dt, 1.0, false);
				const bool animated = UiAdvanceAnimation(chip.pct, context).active || !chip.pct.IsSame();
				// 推进阶段：登记表采样；有成员损伤时登记一个分类键（与主栏 PanelMembers 同理）。
				const auto attempt = registry.Prepare();
				if (attempt.HasDamage()) tracker.MarkChanged(registryKey);
				// 光照阶段：点光在第 30–55 帧沿底板滑过。
				UiFrameLightingInput input;
				input.edgeLightingEnabled = input.dynamicEdgeLightingEnabled = true;
				input.cursorAvailable = index >= 30 && index < 55;
				input.cursorSerial = static_cast<unsigned long long>(index);
				input.cursorScreenPoint = D2D1::Point2F(static_cast<float>(20 + (index - 30) * 8), 40.0F);
				const bool lightChanged = AdvanceSurfaceLighting(lighting, partialRenderer, dt, POINT{}, input);
				fullRenderer.SetFrameLightingSnapshot(lighting.SnapshotFrameLighting(), true);
				if (lightChanged)
					pipeline.MarkLighting(lighting.DidFramePrimaryLightChange(), lighting.DidFrameCursorLightChange(), primaryKey, cursorKey);
				(void)pipeline.Classify({animated || attempt.HasDamage(), false, lightChanged});
				// 参考图每帧都整块重画：管线若把真实变化误判为不出帧或空刷新，下面的逐帧比较会失败。
				if (!draw(full, fullRenderer, window))
				{
					mismatch = "reference frame " + std::to_string(index);
					break;
				}
				const auto compare = [&]
				{
					Frame a, b;
					if (!ReadBitmap(partial.DeviceContext(), partial.TargetBitmap(), a) || !ReadBitmap(full.DeviceContext(), full.TargetBitmap(), b))
						return std::string("readback");
					if (previous.Valid() && previous.bytes != b.bytes) ++changedFrames;
					previous = b;
					auto difference = Difference(a, b);
					return difference.empty() ? difference : "frame " + std::to_string(index) + ": " + difference;
				};
				if (!decision.ShouldPresent())
				{
					++idleFrames;
					mismatch = compare();
					continue;
				}
				pipeline.BeginDamage(window, &registry, &attempt, false, false);
				if (tracker.ShouldObserve(primaryKey)) tracker.Observe(primaryKey, lighting.GetFramePrimaryLightDamageBounds());
				if (tracker.ShouldObserve(cursorKey)) tracker.Observe(cursorKey, lighting.GetFrameCursorLightDamageBounds());
				const RECT business = pipeline.ResolveBusiness();
				const auto plan = pipeline.ResolvePresent({business, window, false, false, false, attempt.HasDamage(), false});
				// 按 §7.1 再并入调试覆盖层（这里关闭调试、也不提供保活像素：空范围保持为空，本帧不光栅）。
				const auto overlay = pipeline.ResolveDebugPresent({plan.present, plan.business, window, {}, false, false, false,
					plan.debugFinalIdleFrame});
				lastPresentIndex = index;
				if (!DirtyRegionTracker::IsEmpty(overlay.present))
				{
					++rasterFrames;
					const bool whole = EqualRect(&overlay.present, &window) != FALSE;
					if (!whole) ++partialFrames;
					if (!draw(partial, partialRenderer, overlay.present))
					{
						mismatch = "draw frame " + std::to_string(index);
						break;
					}
				}
				mismatch = compare();
				// §7.1 顺序：先完成提交，再受理（受理对出帧需求做最后决定）。
				SurfacePresentOutcome outcome;
				outcome.acquired = outcome.complete = true;
				outcome.presentedBounds = window;
				(void)decision.CompleteAttempt(outcome);
				(void)pipeline.Accept(plan.revision, {});
			}
			const std::string stats = "frames=" + std::to_string(frames) + " raster=" + std::to_string(rasterFrames)
				+ " partial=" + std::to_string(partialFrames) + " idle=" + std::to_string(idleFrames)
				+ " changed=" + std::to_string(changedFrames) + " lastPresent=" + std::to_string(lastPresentIndex) + " drawnBytes=" + std::to_string(
					std::count_if(previous.bytes.begin(), previous.bytes.end(), [](BYTE v) { return v != 0; }));
			// 静止段（前 5 帧之后到动画开始前、点光离开后）不出帧：空闲帧至少覆盖最后 30 帧的大部分。
			// 静止：点光离开（第 55 帧）后光圈淡出结束即不再出帧，结尾至少 15 帧连续空闲。
			report.Check(mismatch.empty() && partialFrames >= 10 && changedFrames >= 10 && idleFrames >= 25 && lastPresentIndex <= 94,
				"surface.minimal-host", mismatch.empty() ? stats : mismatch + " " + stats);
			report.Check(true, "surface.minimal-host-stats " + stats);
		}

		void CheckExternalFrames(Report& report)
		{
			using Result = Pipeline::FrameResult;
			struct RestoreOptions
			{
				bool animation = UiAnimationEnabled, debug = BarUiDebugModeEnabled;
				~RestoreOptions() { UiAnimationEnabled = animation; BarUiDebugModeEnabled = debug; }
			} restore;
			UiAnimationEnabled = true;
			BarUiDebugModeEnabled = true;
			const auto epoch = Pipeline::GetDeviceEpoch();
			const auto assets = Pipeline::GetSharedAssets();
			FrameTarget storage(FrameTargetKind::PlainBitmap);
			const HRESULT targetHr = storage.Ensure(epoch, 1200, 400);
			if (FAILED(targetHr))
			{
				std::ostringstream why;
				why << "size=1200x400 epoch=" << epoch.generation << " ensure=0x"
					<< std::hex << static_cast<unsigned long>(targetHr);
				report.Check(false, "bar.external.target", why.str());
				return;
			}
			auto* dc = storage.DeviceContext();
			dc->SetDpi(96, 96);
			dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_DEFAULT);
			const RECT block{0,0,1200,400};
			using namespace Inkeys::Drawing::Draw3::Bridge;
			EnvironmentSceneChannel scenes;
			auto whiteboard = std::make_unique<BarUISetClass>(BarInstancePolicy::Whiteboard());
			auto& desktop = DesktopBarInstance();
			BarContentInstance preview;
			auto& previewOwner = PreviewTestAccess::Owner(preview);
			unsigned calls = 0;
			BarButtonClass counted;
			counted.clickFunc = [&](BarUISetClass&) { ++calls; };
			const bool live = desktop.DispatchButtonAction(counted);
			const bool blocked = !previewOwner.DispatchButtonAction(counted);
			report.Check(live && blocked && calls == 1, "bar.policy.preview-action-count",
				"desktopDispatched=" + std::to_string(live) + " previewBlocked=" + std::to_string(blocked)
				+ " actionCalls=" + std::to_string(calls));

			whiteboard->barButtonSet.PresetInitialization();
			whiteboard->barButtonSet.RegisterBuiltInComponents();
			whiteboard->barButtonSet.Load();
			whiteboard->barState.widgetPosition.mainBar = true;
			const bool desktopPanel = desktop.barState.drawAttribute;
			const auto desktopClock = desktop.spec.FontFrameSerial();
			const auto* drawPreset = desktop.barButtonSet.preset[static_cast<int>(BarButtonPresetEnum::Draw)];
			if (!drawPreset)
			{
				report.Check(false, "bar.policy.desktop-fixture", "desktop Draw preset is null, fontFrame="
					+ std::to_string(desktopClock));
				return;
			}
			const auto& desktopDraw = *drawPreset;
			const auto desktopPress = desktopDraw.state->emph.load();
			auto& wbDraw = *whiteboard->barButtonSet.preset[static_cast<int>(BarButtonPresetEnum::Draw)];
			const auto wbPress = wbDraw.state->emph.load();
			const bool wbPanel = whiteboard->barState.drawAttribute;
			PreviewInputs input;
			input.time = std::chrono::steady_clock::now();
			input.width = 1200; input.height = 400;
			input.writeFactory = assets.dwriteFactory.Get(); input.fonts = assets.fontCollection.Get();
			input.typography = BarContentInstance::CurrentTypography();
			const auto layout = Reset(BarSizeMode::Large);
			preview.SetLayout(layout, 1);
			auto frame = preview.Advance(input);
			Frame image;
			const bool painted = PaintPreview(preview, frame, FrameTargetKind::PlainBitmap, 1200, 400, image);
			const auto& items = preview.Geometry().items;
			const auto draw = std::find_if(items.begin(), items.end(), [&](const PreviewHit& hit)
			{ return hit.position && layout[hit.position->segment][hit.position->index].Id == BarButtonId::Draw; });
			if (painted && draw != items.end())
			{
				const auto hit = *draw;
				const bool pressed = preview.Press(hit);
				const auto before = preview.Renderer().FontFrameSerial();
				const double scaleBefore = PreviewTestAccess::PressScale(preview, hit);
				input.time += std::chrono::milliseconds(24);
				preview.Advance(input);
				const bool scaled = PreviewTestAccess::PressScale(preview, hit) < scaleBefore;
				preview.ReleasePress();
				const bool opened = preview.Activate(hit) && preview.OpenPanel() == PreviewPanel::Draw;
				const auto previewClock = preview.Renderer().FontFrameSerial();
				const auto currentDesktopClock = desktop.spec.FontFrameSerial();
				const bool desktopPanelAfter = desktop.barState.drawAttribute;
				const bool wbPanelAfter = whiteboard->barState.drawAttribute;
				const auto desktopPressAfter = desktopDraw.state->emph.load();
				const auto wbPressAfter = wbDraw.state->emph.load();
				std::ostringstream why;
				why << std::boolalpha << "previewPressed=" << pressed << " previewScaled=" << scaled
					<< " previewOpened=" << opened << " previewFontFrame=" << before << "->" << previewClock
					<< " desktopFontFrame=" << desktopClock << "->" << currentDesktopClock
					<< " desktopPanel=" << desktopPanel << "->" << desktopPanelAfter
					<< " desktopPress=" << static_cast<int>(desktopPress) << "->" << static_cast<int>(desktopPressAfter)
					<< " whiteboardPanel=" << wbPanel << "->" << wbPanelAfter
					<< " whiteboardPress=" << static_cast<int>(wbPress) << "->" << static_cast<int>(wbPressAfter);
				report.Check(pressed && scaled && opened && previewClock != before
					&& desktopPanel == desktopPanelAfter && desktopPress == desktopPressAfter
					&& desktopClock == currentDesktopClock && wbPress == wbPressAfter
					&& wbPanel == wbPanelAfter, "bar.policy.three-instance-isolation", why.str());
			}
			else report.Check(false, "bar.policy.three-instance-isolation", "previewPainted="
				+ std::to_string(painted) + " previewDrawHit=" + std::to_string(draw != items.end())
				+ " previewHits=" + std::to_string(items.size()));

			const auto interval = std::chrono::milliseconds(16);
			Pipeline::FrameContext context{epoch, assets, input.time};
			unsigned frameNumber = 0, lastPresentedFrame = 0;
			Result issued = Result::Idle, completed = Result::Idle;
			HRESULT endDraw = S_OK;
			std::optional<HRESULT> receipt;
			decltype(whiteboard->PendingExternalFrameHits()) lastDrawnHits;
			// 外部帧只有宿主路径（任务 12-06 C）：每帧按宿主帧整块画进块存储（块外框左上角对齐），
			// 局部损伤与整块的逐像素比较由 bar.hosted.partial-damage-matches-full 负责。
			HostedBarFrame hosted;
			const auto render = [&](std::optional<HRESULT> failure = {})
			{
				++frameNumber;
				context.frameTime += interval;
				hosted = {};
				issued = whiteboard->RenderExternalFrame(context, block, interval, &hosted);
				receipt.reset();
				completed = issued;
				if (issued == Result::Continue)
				{
					lastDrawnHits = whiteboard->PendingExternalFrameHits();
					dc->BeginDraw();
					dc->SetTransform(D2D1::Matrix3x2F::Identity());
					dc->Clear(D2D1::ColorF(0, 0.f));
					const HRESULT painted = hosted.paint(dc, context.epoch.generation);
					endDraw = dc->EndDraw();
					receipt = FAILED(painted) ? painted : FAILED(endDraw) ? endDraw : failure.value_or(endDraw);
					completed = whiteboard->CompleteExternalFrame(*receipt);
					if (SUCCEEDED(*receipt)) lastPresentedFrame = frameNumber;
				}
				return completed;
			};
			const auto resultName = [](Result result)
			{
				switch (result)
				{
				case Result::Idle: return "Idle";
				case Result::Continue: return "Continue";
				case Result::Retry: return "Retry";
				case Result::DeviceLost: return "DeviceLost";
				case Result::Stop: return "Stop";
				}
				return "unknown";
			};
			const auto describeFrame = [&]
			{
				std::ostringstream why;
				why << "frame=" << frameNumber << " lastPresentedFrame=" << lastPresentedFrame
					<< " epoch=" << context.epoch.generation << " issued=" << resultName(issued)
					<< " result=" << resultName(completed) << " nextDue=";
				const auto due = whiteboard->ExternalNextDue();
				if (due == UiNoDeadline) why << "none";
				else if (due == std::chrono::steady_clock::time_point::min()) why << "immediate";
				else why << std::chrono::duration_cast<std::chrono::milliseconds>(due - context.frameTime).count() << "ms";
				why << std::hex << " endDraw=0x" << static_cast<unsigned long>(endDraw) << " receipt=";
				if (receipt) why << "0x" << static_cast<unsigned long>(*receipt);
				else why << "none";
				return why.str();
			};
			const auto idle = render();
			report.Check(idle == Result::Idle && whiteboard->ExternalNextDue() == UiNoDeadline, "bar.external.idle-before-publication",
				describeFrame());
			// 发布之后改变生产者状态，直到下一次发布才允许改变渲染图。
			std::thread interaction([&]
			{
				whiteboard->PublishExternalRenderSnapshot();
				whiteboard->barState.fold = true;
			});
			interaction.join();
			const auto continued = render();
			const bool firstFinal = hosted.finalFrame;
			const auto borderPixel = [](const Frame& pixels, int y, COLORREF rgb)
			{
				if (!pixels.Valid() || pixels.width <= 100 || pixels.height <= static_cast<unsigned>(y)) return false;
				const auto offset = (static_cast<size_t>(y) * pixels.width + 100) * 4;
				return pixels.bytes[offset] == GetBValue(rgb) && pixels.bytes[offset+1] == GetGValue(rgb)
					&& pixels.bytes[offset+2] == GetRValue(rgb) && pixels.bytes[offset+3] == 255;
			};
			const auto describePixels = [&](const Frame& pixels)
			{
				std::ostringstream why;
				why << std::boolalpha << " readback=" << pixels.Valid()
					<< " redAt(100,2)=" << borderPixel(pixels, 2, RGB(255,0,0))
					<< " greenAt(100,2)=" << borderPixel(pixels, 2, RGB(0,255,0))
					<< " blueAt(100,0)=" << borderPixel(pixels, 0, RGB(0,120,255));
				return why.str();
			};
			Frame first;
			const bool firstRead = ReadBitmap(dc, storage.TargetBitmap(), first);
			const auto firstWhy = describeFrame() + describePixels(first);
			report.Check(continued == Result::Continue && whiteboard->ExternalNextDue() == context.frameTime + interval,
				"bar.external.continue-deadline", firstWhy);
			// 宿主不画调试框（Draw3 在图层块里自画红/绿框）：活动帧不是末帧，静止末帧是末帧。
			report.Check(firstRead && !firstFinal, "bar.external.active-red-and-block-blue", firstWhy);
			const auto settle = [&]
			{
				for (unsigned n = 0; n < 360; ++n)
				{
					const auto result = render();
					if (result == Result::Idle) return whiteboard->ExternalNextDue() == UiNoDeadline;
					if (result != Result::Continue) return false;
				}
				return false;
			};
			Frame expanded, folded;
			const bool stable = settle();
			const auto expandedHits = lastDrawnHits;
			// 从已呈现表选实际按钮内部的点，再交给独立的交互实例验证旧版、拒收与乱序受理。
			std::optional<POINT> buttonPoint;
			for (LONG y=block.top; y<block.bottom && !buttonPoint; y+=8)
				for (LONG x=block.left; x<block.right; x+=8)
					// 收纳凸起先于按钮命中；这里只取主栏本体上的按钮。
					if (whiteboard->HitTestInstance({x,y})==BarHit::Button
						&& !HitTestButton(whiteboard->PresentedStowHit().tab, x / hosted.uiScale, y / hosted.uiScale))
					{
						buttonPoint=POINT{x,y};
						break;
					}
			auto receiver=std::make_unique<BarUISetClass>(BarInstancePolicy::Whiteboard());
			report.Check(expandedHits && buttonPoint && receiver->HitTestInstance(*buttonPoint)==BarHit::None,
				"bar.batch.before-accept");
			if (expandedHits) receiver->AcceptExternalHits(expandedHits);
			const auto queuedDownFrame = receiver->CaptureInputFrame();
			report.Check(buttonPoint && receiver->HitTestInstance(*buttonPoint)==BarHit::Button,
				"bar.batch.accept-expanded");
			// 即使未休眠也读回最后一帧，保留调试框颜色供失败诊断。
			const bool expandedRead = ReadBitmap(dc, storage.TargetBitmap(), expanded);
			const bool nonzero = std::any_of(expanded.bytes.begin(), expanded.bytes.end(), [](BYTE value) { return value != 0; });
			const auto expandedWhy = describeFrame() + describePixels(expanded) + " settled=" + std::to_string(stable)
				+ " nonzero=" + std::to_string(nonzero);
			report.Check(stable && lastPresentedFrame == frameNumber && expandedRead && nonzero,
				"bar.external.final-frame-and-sleep", expandedWhy);
			report.Check(stable && expandedRead && hosted.finalFrame,
				"bar.external.final-green", expandedWhy);

			whiteboard->PublishExternalRenderSnapshot();
			const auto publishedDue = whiteboard->ExternalNextDue();
			const bool publishWoke = publishedDue <= context.frameTime;
			const auto retry = render(E_FAIL);
			report.Check(retry == Result::Retry && whiteboard->ExternalNextDue() == context.frameTime + interval,
				"bar.external.retry-keeps-deadline", describeFrame());
			report.Check(buttonPoint && whiteboard->HitTestInstance(*buttonPoint)==BarHit::Button
				&& !whiteboard->PendingExternalFrameHits(), "bar.batch.discard-keeps-presented");
			const auto lost = render(DXGI_ERROR_DEVICE_REMOVED);
			report.Check(lost == Result::DeviceLost && whiteboard->ExternalNextDue() == UiNoDeadline,
				"bar.external.device-lost", describeFrame());
			++context.epoch.generation;
			const auto recoveryStart = frameNumber;
			const bool recovered = settle();
			const auto foldedHits=lastDrawnHits;
			if (foldedHits) receiver->AcceptExternalHits(foldedHits);
			report.Check(foldedHits && expandedHits && foldedHits->version>expandedHits->version
				&& buttonPoint && receiver->HitTestInstance(*buttonPoint)!=BarHit::Button,
				"bar.batch.accept-folded");
			if (queuedDownFrame.hits) receiver->BindInputFrame(queuedDownFrame);
			const POINT rigid = receiver->BottomDockRigidHitTestPoint(buttonPoint.value_or(POINT{}));
			report.Check(expandedHits && receiver->BottomDockPresentedSnapshot().serial == expandedHits->version
				&& buttonPoint && receiver->FrontPresentedPanel(rigid.x,rigid.y,~std::uint32_t{})
				&& receiver->HitTestInstance(*buttonPoint)!=BarHit::Button,
				"bar.routed.queued-down-keeps-presented-frame-after-later-fold");
			if (expandedHits) receiver->AcceptExternalHits(expandedHits);
			report.Check(buttonPoint && receiver->HitTestInstance(*buttonPoint)!=BarHit::Button,
				"bar.batch.ignore-late");
			const bool foldedRead = ReadBitmap(dc, storage.TargetBitmap(), folded);
			const bool different = expanded.Valid() && folded.Valid() && expanded.bytes != folded.bytes;
			report.Check(stable && expandedRead && publishWoke && recovered && lastPresentedFrame > recoveryStart
				&& foldedRead && different, "bar.external.republished-state-and-recovery",
				"expanded{" + expandedWhy + "} publishDuePresent=" + std::to_string(publishedDue != UiNoDeadline)
				+ " publishWoke=" + std::to_string(publishWoke) + " recoveryStart=" + std::to_string(recoveryStart)
				+ " recovery{" + describeFrame() + describePixels(folded) + "} settled=" + std::to_string(recovered)
				+ " different=" + std::to_string(different));

			BarSceneFactsTestAccess::Bind(*whiteboard, scenes);
			EnvironmentSceneFacts whiteboardFacts;
			whiteboardFacts.workspace = Workspace::Whiteboard;
			whiteboardFacts.hasContent = true;
			scenes.Publish(whiteboardFacts);
			const bool whiteboardSettled = settle();
			const auto own = whiteboard->ReadSceneFacts();
			EnvironmentSceneFacts desktopFacts;
			scenes.Publish(desktopFacts);
			desktopFacts.hasContent = true;
			scenes.Publish(desktopFacts);
			report.Check(whiteboardSettled && own.active && own.facts.hasContent &&
				!whiteboard->ReadSceneFacts().active && whiteboard->ReadSceneFacts().facts == own.facts &&
				whiteboard->ExternalNextDue() == UiNoDeadline && render() == Result::Idle,
				"bar.external.desktop-content-does-not-wake-whiteboard", describeFrame());
			whiteboardFacts.hasContent = false;
			scenes.Publish(whiteboardFacts);
			report.Check(whiteboard->ExternalNextDue() == std::chrono::steady_clock::time_point::min(),
				"bar.external.own-content-change-wakes-whiteboard", describeFrame());
		}

		void RunScene(const HostScene& scene, Report& report, const std::filesystem::path& directory,
			std::array<Frame,2>& lightSamples)
		{
			auto& owner = DesktopBarInstance();
			const std::string prefix = std::string(scene.name) + '.';
			const auto check = [&](bool ok, const char* name, const std::string& why = {}, std::source_location where = std::source_location::current())
			{ report.Check(ok, prefix + name, why, where); };
			const auto dump = [&](const char* name, const Frame& frame) { Dump(directory, prefix + name, frame); };
			unsigned windowViolations = floating_window != nullptr ? 1u : 0u;
			const unsigned windowsBefore = CountThreadWindows();

			// —— 基准：不接重放回调，只走现有 GDI 兼容路径（与像素基线入口完全相同的流程）。
			GdiCapture reference;
			{
				unsigned captures = 0;
				BarGoldenMainSceneHost host;
				host.captured = [&](const UPDATELAYEREDWINDOWINFO& info, const std::vector<BYTE>& bytes)
				{
					reference.frame.width = static_cast<UINT32>(info.psize->cx);
					reference.frame.height = static_cast<UINT32>(info.psize->cy);
					reference.frame.bytes = bytes;
					reference.source = *info.pptSrc; reference.destination = *info.pptDst;
					reference.serial = ++captures;
				};
				host.settled = [&](const std::function<bool()>& renderFrame) { return renderFrame(); };
				const HRESULT hr = RunGoldenMainSceneForHost(scene.drawAttribute, scene.dark, scene.scale, host);
				check(hr == S_OK && reference.frame.Valid(), "reference-scene",
					hr == S_FALSE ? "fixed-frame animation did not settle" : "scene setup, submit or BGRA readback failed");
				if (hr != S_OK || !reference.frame.Valid()) return;
			}
			if (floating_window != nullptr) ++windowViolations;

			// —— 同一场景再搭一遍并接上重放回调：现有路径照常提交，每帧提交成功后把同一帧内容交给三个第二宿主。
			GdiCapture gdi;
			unsigned captures = 0, replayCalls = 0, replayedFrames = 0;
			bool armed = false, hostsRendered = true;
			ReplayGeometry geometry;
			std::optional<SecondHost> plain, external, externalNoClip;
			const auto hosts = [&] { return std::array<SecondHost*, 3>{ &*plain, &*external, &*externalNoClip }; };
			bool phasesReached = false;

			BarGoldenMainSceneHost host;
			host.captured = [&](const UPDATELAYEREDWINDOWINFO& info, const std::vector<BYTE>& bytes)
			{
				gdi.frame.width = static_cast<UINT32>(info.psize->cx);
				gdi.frame.height = static_cast<UINT32>(info.psize->cy);
				gdi.frame.bytes = bytes;
				gdi.source = *info.pptSrc; gdi.destination = *info.pptDst;
				gdi.serial = ++captures;
			};
			host.replay = [&](const BarMainBarContentReplay& replay)
			{
				++replayCalls;
				if (floating_window != nullptr) ++windowViolations;
				if (!armed) return;
				geometry = { replay.mapping, replay.viewport, replay.contentBounds, replay.targetSize };
				const auto epoch = Pipeline::GetDeviceEpoch();
				for (auto* second : hosts()) hostsRendered = second->Render(replay, epoch) && hostsRendered;
				++replayedFrames;
			};
			host.settled = [&](const std::function<bool()>& renderFrame)
			{
				phasesReached = true;
				CheckPreview(scene,report,lightSamples);
				// 第二宿主在场景静止后才建立：三个各有自己的新绘制器与帧目标。
				plain.emplace(owner, FrameTargetKind::PlainBitmap, true);
				external.emplace(owner, FrameTargetKind::ExternalContext, true);
				externalNoClip.emplace(owner, FrameTargetKind::ExternalContext, false);
				owner.specTarget.DeviceContext()->SetDpi(96, 96);
				owner.specTarget.DeviceContext()->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_DEFAULT);
				armed = true;

				// ① 第一帧：现有路径提交一次，三个第二宿主各画一次。
				const unsigned gdiSerialBefore = gdi.serial;
				const bool rendered = renderFrame();
				const GdiCapture gdiFirst = gdi;
				const Frame plainFirst = plain->Pixels();
				const Frame externalFirst = external->Pixels();
				const Frame externalNoClipFirst = externalNoClip->Pixels();
				const ReplayGeometry first = geometry;
				CheckMatchingBarButton(scene,first,plainFirst,report);
				if (rendered && gdiFirst.frame.Valid())
				{
					const auto& image = gdiFirst.frame;
					// 对照真实 ULW 源的内部像素与透明背景，避开半透明抗锯齿边缘。
					unsigned inside = 0, outside = 0, differences = 0;
					for (unsigned y = 3; y + 3 < image.height; y += 7)
						for (unsigned x = 3; x + 3 < image.width; x += 7)
						{
							auto alpha = [&](unsigned px, unsigned py)
								{ return image.bytes[(static_cast<std::size_t>(py) * image.width + px) * 4 + 3]; };
							const auto a = alpha(x, y);
							if (a && a < 128) continue;
							bool interior = true;
							for (int dy = -3; dy <= 3 && interior; ++dy)
								for (int dx = -3; dx <= 3 && interior; ++dx)
									interior = a ? alpha(x + dx, y + dy) >= 128 : alpha(x + dx, y + dy) == 0;
							if (!interior) continue;
							const POINT point{first.viewport.left + static_cast<LONG>(x), first.viewport.top + static_cast<LONG>(y)};
							const auto hit = owner.HitTestInstance(point);
							if (a) ++inside; else ++outside;
							if ((hit != BarHit::None) != (a != 0)) ++differences;
						}
					check(inside && outside && !differences, "presented-instance-hit-vs-ulw-alpha",
						"painted=" + std::to_string(inside) + " transparent=" + std::to_string(outside)
						+ " mismatches=" + std::to_string(differences));
				}
				const auto epoch = Pipeline::GetDeviceEpoch();

				// 检查 1：第二宿主（普通位图形态 + 新绘制器）经内容绘制入口画入。
				{
					std::ostringstream why;
					auto* mainBitmap = owner.specTarget.TargetBitmap();
					auto* plainBitmap = plain->Target().TargetBitmap();
					const bool distinct = &plain->Renderer() != &owner.spec
						&& plain->Target().BoundRenderer() == &plain->Renderer()
						&& owner.specTarget.BoundRenderer() == &owner.spec
						&& plainBitmap && mainBitmap && plainBitmap != mainBitmap
						&& plain->Target().DeviceContext() && plain->Target().DeviceContext() != owner.specTarget.DeviceContext()
						&& plain->Renderer().GetDeviceContext() == plain->Target().DeviceContext();
					// 两条路径的目标形态确实不同：主栏带 GDI 兼容与 interop，第二宿主两者都没有。
					const bool forms = plain->Target().Kind() == FrameTargetKind::PlainBitmap
						&& !plain->Target().GdiInteropRenderTarget()
						&& plainBitmap && !(plainBitmap->GetOptions() & D2D1_BITMAP_OPTIONS_GDI_COMPATIBLE)
						&& (plainBitmap->GetOptions() & D2D1_BITMAP_OPTIONS_TARGET)
						&& owner.specTarget.Kind() == FrameTargetKind::GdiCompatibleBitmap
						&& owner.specTarget.GdiInteropRenderTarget()
						&& mainBitmap && (mainBitmap->GetOptions() & D2D1_BITMAP_OPTIONS_GDI_COMPATIBLE);
					const bool drawn = rendered && replayedFrames == 1 && gdiFirst.serial == gdiSerialBefore + 1
						&& plain->Frames() == 1 && plain->Recreations() == 1 && plainFirst.Valid()
						&& plainFirst.width == first.targetSize.width && plainFirst.height == first.targetSize.height
						&& plain->Renderer().GetDeviceGeneration() == epoch.generation;
					if (!rendered) why << "production frame was not committed; ";
					if (!plain->Failure().empty()) why << "second host: " << plain->Failure() << "; ";
					if (!distinct) why << "second host shares renderer, context or target with the main bar; ";
					if (!forms) why << "unexpected frame target forms; ";
					if (!drawn) why << "replayed=" << replayedFrames << " frames=" << plain->Frames()
						<< " recreations=" << plain->Recreations() << " size=" << plainFirst.width << 'x' << plainFirst.height;
					check(distinct && forms && drawn && plain->Failure().empty(), "second-host-plain-bitmap", why.str());
				}

				// 坐标映射自洽：现有路径提交到屏幕的位置经映射换回目标像素，应正好是它的 ULW 源裁剪起点。
				// （映射与 ULW 参数由宿主各自算出，这里交叉核对，之后用它定位视口。）
				const POINT viewportTarget = ScreenToTarget(first.mapping, gdiFirst.destination);
				const SIZE viewportSize{ first.viewport.right - first.viewport.left, first.viewport.bottom - first.viewport.top };
				{
					std::ostringstream why;
					const bool ok = viewportTarget.x == gdiFirst.source.x && viewportTarget.y == gdiFirst.source.y
						&& static_cast<LONG>(gdiFirst.frame.width) == viewportSize.cx
						&& static_cast<LONG>(gdiFirst.frame.height) == viewportSize.cy
						&& first.viewport.left - first.mapping.targetOrigin.x == gdiFirst.source.x
						&& first.viewport.top - first.mapping.targetOrigin.y == gdiFirst.source.y
						&& first.mapping.layoutScale == scene.scale && first.mapping.lightingOutset == 0
						&& first.targetSize.width == owner.specTarget.PixelSize().width
						&& first.targetSize.height == owner.specTarget.PixelSize().height;
					why << "mapped=(" << viewportTarget.x << ',' << viewportTarget.y << ") source=(" << gdiFirst.source.x << ','
						<< gdiFirst.source.y << ") viewport=" << viewportSize.cx << 'x' << viewportSize.cy << " gdi="
						<< gdiFirst.frame.width << 'x' << gdiFirst.frame.height << " scale=" << first.mapping.layoutScale;
					check(ok, "coordinate-mapping", why.str());
				}

				// 检查 2：与现有 GDI 兼容路径逐字节一致。现有路径的一帧就是它提交给窗口的 ULW 源裁剪（全幅）；
				// 第二宿主目标里视口以外的部分由检查 3 要求全透明，两者合起来覆盖第二宿主目标的每个像素。
				{
					Frame plainViewport;
					const bool cropped = Crop(plainFirst, gdiFirst.source,
						SIZE{ static_cast<LONG>(gdiFirst.frame.width), static_cast<LONG>(gdiFirst.frame.height) }, plainViewport);
					const std::string difference = cropped ? Difference(plainViewport, gdiFirst.frame)
						: std::string("viewport is outside the second host target");
					if (!difference.empty()) { dump("plain", plainFirst); dump("gdi", gdiFirst.frame); }
					check(difference.empty(), "matches-gdi-path", difference);
				}
				// 现有路径没有被重放扰动：接了重放回调的这次提交与不接回调的基准逐字节相同。
				{
					std::string difference = Difference(gdiFirst.frame, reference.frame);
					if (difference.empty() && (gdiFirst.source.x != reference.source.x || gdiFirst.source.y != reference.source.y
						|| gdiFirst.destination.x != reference.destination.x || gdiFirst.destination.y != reference.destination.y))
						difference = "ULW source or destination moved";
					if (!difference.empty()) { dump("gdi-with-replay", gdiFirst.frame); dump("gdi-reference", reference.frame); }
					check(difference.empty(), "gdi-path-undisturbed", difference);
				}

				// 检查 3：范围。预期矩形 = 已呈现内容范围：本帧内容的视觉外框（宿主在绘制前按布局算出，与读回像素无关）
				// 与现有路径实际提交到屏幕的窗口范围之交（内容超出显示器的部分不会被呈现），经坐标映射换到目标像素。
				// 主栏没有统一的光效外扩（lightingOutset 恒为 0），ExpandByLightingOutset 在这里不改变矩形。
				{
					const RECT contentScreen{
						first.contentBounds.left + first.mapping.screenOrigin.x, first.contentBounds.top + first.mapping.screenOrigin.y,
						first.contentBounds.right + first.mapping.screenOrigin.x, first.contentBounds.bottom + first.mapping.screenOrigin.y };
					const RECT presentedScreen{ gdiFirst.destination.x, gdiFirst.destination.y,
						gdiFirst.destination.x + static_cast<LONG>(gdiFirst.frame.width),
						gdiFirst.destination.y + static_cast<LONG>(gdiFirst.frame.height) };
					const POINT topLeft = ScreenToTarget(first.mapping, POINT{
						(std::max)(contentScreen.left, presentedScreen.left), (std::max)(contentScreen.top, presentedScreen.top) });
					const POINT bottomRight = ScreenToTarget(first.mapping, POINT{
						(std::min)(contentScreen.right, presentedScreen.right), (std::min)(contentScreen.bottom, presentedScreen.bottom) });
					const RECT expected = ExpandByLightingOutset(first.mapping, RECT{ topLeft.x, topLeft.y, bottomRight.x, bottomRight.y });
					const bool contained = expected.left >= 0 && expected.top >= 0 && expected.right > expected.left
						&& expected.bottom > expected.top && plainFirst.Valid()
						&& expected.right <= static_cast<LONG>(plainFirst.width) && expected.bottom <= static_cast<LONG>(plainFirst.height);
					size_t outside = 0, inside = 0;
					RECT visible{ LONG_MAX, LONG_MAX, LONG_MIN, LONG_MIN };
					if (plainFirst.Valid())
						for (LONG y = 0; y < static_cast<LONG>(plainFirst.height); ++y)
							for (LONG x = 0; x < static_cast<LONG>(plainFirst.width); ++x)
							{
								const BYTE* pixel = plainFirst.bytes.data() + (static_cast<size_t>(y) * plainFirst.width + x) * 4;
								// 预乘像素全透明即四个字节全为 0。
								if (!(pixel[0] | pixel[1] | pixel[2] | pixel[3])) continue;
								if (x < expected.left || x >= expected.right || y < expected.top || y >= expected.bottom) { ++outside; continue; }
								++inside;
								visible.left = (std::min)(visible.left, x); visible.top = (std::min)(visible.top, y);
								visible.right = (std::max)(visible.right, x + 1); visible.bottom = (std::max)(visible.bottom, y + 1);
							}
					// 矩形内不只是「有像素」：可见像素的外接框至少占预期矩形宽高的一半，排除只画出零星内容。
					const bool filled = inside > 0
						&& (visible.right - visible.left) * 2 >= expected.right - expected.left
						&& (visible.bottom - visible.top) * 2 >= expected.bottom - expected.top;
					std::ostringstream why;
					why << "expected=[" << expected.left << ',' << expected.top << ',' << expected.right << ',' << expected.bottom
						<< "] content=[" << first.contentBounds.left - first.mapping.targetOrigin.x << ','
						<< first.contentBounds.top - first.mapping.targetOrigin.y << ','
						<< first.contentBounds.right - first.mapping.targetOrigin.x << ','
						<< first.contentBounds.bottom - first.mapping.targetOrigin.y
						<< "] viewport=[" << viewportTarget.x << ',' << viewportTarget.y << ',' << viewportTarget.x + viewportSize.cx << ','
						<< viewportTarget.y + viewportSize.cy
						<< "] target=" << plainFirst.width << 'x' << plainFirst.height << " inside=" << inside << " outside=" << outside;
					if (inside) why << " visible=[" << visible.left << ',' << visible.top << ',' << visible.right << ',' << visible.bottom << ']';
					report.text << "INFO " << prefix << "content-range " << why.str() << '\n';
					if (!(contained && filled && outside == 0)) dump("plain-range", plainFirst);
					check(contained && filled && outside == 0, "content-range", why.str());
				}

				// 检查 4：外部上下文形态。宿主自建上下文与位图、自行 BeginDraw/EndDraw；结果与检查 1 的整幅目标逐字节相同。
				{
					std::string difference = external->Failure().empty() && external->Frames() == 1
						? Difference(externalFirst, plainFirst) : "external host: " + external->Failure();
					const bool separate = &external->Renderer() != &owner.spec && &external->Renderer() != &plain->Renderer()
						&& external->ExternalBitmap() && external->ExternalBitmap() != plain->Target().TargetBitmap()
						&& external->Target().DeviceContext() != plain->Target().DeviceContext()
						&& external->Target().Kind() == FrameTargetKind::ExternalContext;
					if (difference.empty() && !separate) difference = "external host shares renderer, context or target";
					if (!difference.empty()) { dump("external", externalFirst); dump("plain", plainFirst); }
					check(difference.empty(), "external-context", difference);
				}
				{
					// 同一形态、帧目标不推脏区裁剪（宿主自己裁到视口，绘制器不做脏区剔除）：结果仍须相同。
					std::string difference = externalNoClip->Failure().empty() && externalNoClip->Frames() == 1
						? Difference(externalNoClipFirst, plainFirst) : "external host: " + externalNoClip->Failure();
					if (!difference.empty()) { dump("external-noclip", externalNoClipFirst); dump("plain", plainFirst); }
					check(difference.empty(), "external-context-without-clip", difference);
				}

				// 连续多帧：两个绘制器交替使用同一批图元，结果不得漂移（字号修正、位图缓存、遮罩晋升）。
				{
					bool allRendered = true;
					for (unsigned frame = 0; frame < StabilityFrames; ++frame) allRendered = renderFrame() && allRendered;
					std::string difference;
					if (!allRendered || !hostsRendered || replayedFrames != 1 + StabilityFrames)
						difference = "a frame was not committed or replayed";
					if (difference.empty()) difference = Difference(plain->Pixels(), plainFirst);
					if (difference.empty()) difference = Difference(gdi.frame, gdiFirst.frame);
					if (difference.empty()) difference = Difference(external->Pixels(), plainFirst);
					if (difference.empty()) difference = Difference(externalNoClip->Pixels(), plainFirst);
					if (!difference.empty()) { dump("plain-later", plain->Pixels()); dump("gdi-later", gdi.frame); }
					check(difference.empty(), "stable-across-frames", difference);
				}

				// 检查 5：设备缓存归属。丢弃第二宿主的帧目标：它的绘制器必须清掉设备缓存（服务回调计数）并放下上下文；
				// 重建后再画一次，与丢弃前逐字节相同。旧位图与旧上下文在比较期间保持存活，新对象的地址不可能与之重合。
				{
					const Frame before = plain->Pixels();
					const unsigned resetsBefore = plain->Resets();
					const unsigned recreationsBefore = plain->Recreations();
					const ComPtr<ID2D1Bitmap1> oldBitmap = plain->Target().TargetBitmap();
					const ComPtr<ID2D1DeviceContext> oldContext = plain->Target().DeviceContext();
					plain->DiscardTarget();
					const unsigned resetsAfterDiscard = plain->Resets();
					const bool released = resetsAfterDiscard == resetsBefore + 1
						&& !plain->Renderer().GetDeviceContext() && plain->Renderer().GetDeviceGeneration() == 0
						&& !plain->Target().TargetBitmap() && !plain->Target().DeviceContext()
						&& plain->Target().DeviceGeneration() == 0;
					const unsigned framesBefore = plain->Frames();
					const bool rerendered = renderFrame() && plain->Frames() == framesBefore + 1;
					const bool rebuilt = plain->Recreations() == recreationsBefore + 1
						&& plain->Target().TargetBitmap() && plain->Target().TargetBitmap() != oldBitmap.Get()
						&& plain->Target().DeviceContext() && plain->Target().DeviceContext() != oldContext.Get()
						&& plain->Renderer().GetDeviceContext() == plain->Target().DeviceContext()
						&& plain->Renderer().GetDeviceGeneration() == Pipeline::GetDeviceEpoch().generation
						&& plain->Resets() > resetsBefore;
					std::ostringstream why;
					why << "resets " << resetsBefore << "->" << resetsAfterDiscard << "->" << plain->Resets()
						<< " recreations " << recreationsBefore << "->" << plain->Recreations();
					if (!plain->Failure().empty()) why << " second host: " << plain->Failure();
					report.text << "INFO " << prefix << "device-cache-reset " << why.str() << '\n';
					check(released && rerendered && rebuilt, "device-cache-reset", why.str());

					std::string difference = rerendered ? Difference(plain->Pixels(), before) : std::string("frame was not redrawn");
					if (!difference.empty()) { dump("plain-recreated", plain->Pixels()); dump("plain-before-discard", before); }
					check(difference.empty(), "recreated-target-matches", difference);

					// 第二宿主的清理经服务清掉了共用图元的位图缓存：现有路径与另外两个宿主照常重画，结果不变。
					difference = Difference(gdi.frame, gdiFirst.frame);
					if (difference.empty()) difference = Difference(external->Pixels(), before);
					if (difference.empty()) difference = Difference(externalNoClip->Pixels(), before);
					if (difference.empty() && !hostsRendered) difference = "a second host failed to render";
					if (!difference.empty()) dump("gdi-after-discard", gdi.frame);
					check(difference.empty(), "other-hosts-unaffected", difference);
				}
				return true;
			};
			const HRESULT hr = RunGoldenMainSceneForHost(scene.drawAttribute, scene.dark, scene.scale, host);
			// 第二宿主先于下一场景的夹具重建释放（清理回调会访问主栏的图元表）。
			externalNoClip.reset(); external.reset(); plain.reset();
			check(hr == S_OK && phasesReached, "replay-scene",
				hr == S_FALSE ? "fixed-frame animation did not settle" : "scene setup, submit or BGRA readback failed");
			if (floating_window != nullptr) ++windowViolations;

			// 全程没有窗口：主栏窗口句柄始终为空，本线程名下没有任何顶层或 message-only 窗口。
			{
				const unsigned windowsAfter = CountThreadWindows();
				std::ostringstream why;
				why << "floating_window violations=" << windowViolations << " thread windows " << windowsBefore << "->" << windowsAfter
					<< " replay callbacks=" << replayCalls;
				check(windowViolations == 0 && windowsBefore == 0 && windowsAfter == 0 && replayCalls > 0, "no-window", why.str());
			}
		}
	}

	namespace
	{
		// 日志验收：本入口早于产品的日志启动点返回，所以自己开一个写进隔离目录的日志会话；
		// 排空后核对 UI3 的帧目标生命周期记录确实落盘。日志入口是非阻塞的（拿不到锁即丢弃），
		// 因此只要求每类记录至少出现一次，不核对条数。
		void CheckLifecycleLog(Report& report, const std::filesystem::path& logDirectory, bool started)
		{
			Inkeys::Log::FlushAndStop();
			std::string text;
			std::error_code ignored;
			if (std::filesystem::exists(logDirectory, ignored))
				for (const auto& entry : std::filesystem::directory_iterator(logDirectory, ignored))
					if (entry.is_regular_file() && entry.path().extension() == L".log")
					{
						std::ifstream file(entry.path(), std::ios::binary);
						text.append(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
					}
			// 只数 UI3 模块的行：行格式为 [时间][级别][模块][线程]… 正文。
			const auto count = [&](std::string_view needle)
			{
				size_t found = 0;
				for (size_t begin = 0; begin < text.size();)
				{
					size_t end = text.find('\n', begin);
					if (end == std::string::npos) end = text.size();
					const std::string_view line(text.data() + begin, end - begin);
					if (line.find("[UI3]") != std::string_view::npos && line.find(needle) != std::string_view::npos) ++found;
					begin = end + 1;
				}
				return found;
			};
			const size_t recreated = count("frame target recreated"), attached = count("frame target attached"),
				discarded = count("frame target discarded");
			std::ostringstream why;
			why << "started=" << started << " bytes=" << text.size() << " recreated=" << recreated
				<< " attached=" << attached << " discarded=" << discarded;
			report.text << "INFO log.ui3-frame-target-lifecycle " << why.str() << '\n';
			report.Check(started && !text.empty(), "log.session", why.str());
			report.Check(recreated > 0 && attached > 0 && discarded > 0, "log.ui3-frame-target-lifecycle", why.str());
		}
	}

	int RunUi3HostOffscreenTest()
	{
		// 共享设备、字体与配置使用离屏环境；白板宿主用例在自身作用域内启停输入 worker。
		SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
		_CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE); _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
		Report report;
		report.text.imbue(std::locale::classic());
		std::ofstream results;
		struct RuntimeScope
		{
			std::wstring originalPath = globalPath;
			bool com = false, pipeline = false;
			~RuntimeScope()
			{
				SetThemeStyleSource(nullptr);
				Inkeys::Drawing::Draw3::PublishShapeUiSnapshot({});
				DesktopBarInstance().specTarget.Discard();
				if (pipeline) Pipeline::Shutdown();
				if (com) CoUninitialize();
				// 提前退出的路径上也要停掉测试日志会话（已停止时为空操作）。
				if (Inkeys::Log::Started()) Inkeys::Log::FlushAndStop();
				globalPath = originalPath;
			}
		} runtime;
		int exitCode = 0;
		try
		{
			const auto directory = std::filesystem::absolute(L"Build/ui3-host");
			std::filesystem::create_directories(directory / L"runtime-config/Inkeys/Config");
			// 产品配置归一化写回只会落在隔离目录；不调用任何用户配置加载器。
			globalPath = (directory / L"runtime-config").wstring() + L"\\";
			// 测试专用日志会话：只删本入口上次留下的日志，避免旧文件被当成这次的记录。
			const auto logDirectory = directory / L"runtime-config/Inkeys/Logs";
			{
				std::error_code ignored;
				if (std::filesystem::exists(logDirectory, ignored))
					for (const auto& entry : std::filesystem::directory_iterator(logDirectory, ignored))
						if (entry.is_regular_file() && entry.path().extension() == L".log")
							std::filesystem::remove(entry.path(), ignored);
			}
			Inkeys::Log::SessionInfo logSession;
			logSession.rootPath = globalPath;
			logSession.buildConfiguration = L"Dev";
			logSession.launch = L"ui3-host-offscreen-test";
			logSession.threshold = Inkeys::Log::Threshold::Info;
			const bool logStarted = Inkeys::Log::Start(logSession);
			// 只删除本入口上次留下的失败转储，避免旧文件被误认为这次的结果。
			for (const auto& entry : std::filesystem::directory_iterator(directory))
				if (entry.is_regular_file() && entry.path().extension() == L".bgra")
				{
					std::error_code ignored;
					std::filesystem::remove(entry.path(), ignored);
				}
			results.open(directory / L"results.log", std::ios::binary | std::ios::trunc);
			if (!results) throw std::runtime_error("output stream");
			const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
			runtime.com = SUCCEEDED(com);
			if (!runtime.com) exitCode = 2;
			else
			{
				runtime.pipeline = SUCCEEDED(Pipeline::Initialize());
				if (!runtime.pipeline) exitCode = 3;
			}
			if (exitCode) report.Check(false, "runtime", exitCode == 2 ? "COM initialization failed" : "RenderPipeline::Initialize failed");
			else
			{
				IdtFontFileLoader::IsLoaderInitialized(); IdtFontCollectionLoader::IsLoaderInitialized();
				const std::array<UINT, 4> fonts{IDR_TTF1, IDR_TTF7, IDR_TTF3, IDR_TTF8};
				const bool assets = SUCCEEDED(Pipeline::InitializeFontCollection(IdtFontFileLoader::GetLoader(),
					IdtFontCollectionLoader::GetLoader(), fonts));
				report.Check(assets, "font-collection", "font collection initialization failed");
				std::array<Frame,2> lightSamples;
				// 两个场景要互相比较，外部帧检查又依赖它们建好的桌面主栏，三者放在同一个分片。
				const bool desktopScenes = Inkeys::Testing::TakeShard();
				if (assets && desktopScenes)
					for (const auto& scene : HostScenes)
					{
						try { RunScene(scene, report, directory, lightSamples); }
						catch (...) { report.Check(false, std::string(scene.name) + ".exception", "scene or output exception"); }
					}
				if (assets)
				{
					if (desktopScenes) CheckExternalFrames(report);
					if (Inkeys::Testing::TakeShard()) CheckHostedFrameHandoff(report);
					if (Inkeys::Testing::TakeShard()) CheckHostedMoreCapacity(report);
					if (Inkeys::Testing::TakeShard()) CheckHostedRecallYield(report);
					if (Inkeys::Testing::TakeShard()) CheckHostedDrawCapacity(report);
					if (Inkeys::Testing::TakeShard()) CheckHostedPartialDamage(report);
					if (Inkeys::Testing::TakeShard()) CheckHostedRepublish(report);
					if (Inkeys::Testing::TakeShard()) try { CheckHostedHoverFeedback(report); }
					catch (...) { report.Check(false, "bar.hosted.hover.exception", "unexpected exception"); }
					if (Inkeys::Testing::TakeShard()) CheckMinimalUi3Surface(report);
					if (Inkeys::Testing::TakeShard()) CheckPreviewSurfacePartial(report);
					if (Inkeys::Testing::TakeShard()) CheckWhiteboardStateDeadlines(report);
					if (Inkeys::Testing::TakeShard()) CheckWhiteboardPagerIndependence(report);
					report.Check(I18n::load(1, L"JSON", L"zh-CN"), "whiteboard.pixels.language");
					for (const int mode : {ThemeModeLight, ThemeModeDark})
					{
						if (Inkeys::Testing::TakeShard()) CheckWhiteboardDevicePixels(report, true, mode);
						if (Inkeys::Testing::TakeShard()) CheckWhiteboardDevicePixels(report, false, mode);
					}
					SetThemeStyleSource(nullptr);
					if (Inkeys::Testing::TakeShard()) CheckFrozenPageHitLayout(report);
					if (Inkeys::Testing::TakeShard()) try { CheckMatchingDrawPanel(report); }
					catch (...) { report.Check(false, "preview.match.panel.draw.exception", "unexpected exception"); }
					if (Inkeys::Testing::TakeShard()) try { CheckRuntimeDrawPanelOrder(report); }
					catch (...) { report.Check(false, "real.draw-panel.runtime-order.exception", "unexpected exception"); }
					if (Inkeys::Testing::TakeShard()) try { CheckPreviewDrawEnvelope(report); }
				catch (...) { report.Check(false, "preview.draw.envelope.exception", "unexpected exception"); }
				if (Inkeys::Testing::TakeShard()) try { CheckPreviewDrawInput(report); }
					catch (...) { report.Check(false, "preview.draw.input.exception", "unexpected exception"); }
					if (Inkeys::Testing::TakeShard()) try { CheckMatchingEraserPanel(report); }
					catch (...) { report.Check(false, "preview.match.panel.eraser.exception", "unexpected exception"); }
					if (Inkeys::Testing::TakeShard()) try { CheckPreviewEraserInput(report); }
					catch (...) { report.Check(false, "preview.eraser.input.exception", "unexpected exception"); }
					if (Inkeys::Testing::TakeShard()) try { CheckPreviewEraserEnvelope(report); }
					catch (...) { report.Check(false, "preview.eraser.envelope.exception", "unexpected exception"); }
					if (Inkeys::Testing::TakeShard()) try { CheckMatchingGeometryPanel(report); }
					catch (...) { report.Check(false, "preview.match.panel.geometry.exception", "unexpected exception"); }
					if (Inkeys::Testing::TakeShard()) try { CheckPreviewGeometryInput(report); }
					catch (...) { report.Check(false, "preview.geometry.input.exception", "unexpected exception"); }
					if (Inkeys::Testing::TakeShard()) try { CheckPreviewGeometryEnvelope(report); }
					catch (...) { report.Check(false, "preview.geometry.envelope.exception", "unexpected exception"); }
					if (Inkeys::Testing::TakeShard()) try { CheckPreviewUnknownButtons(report); }
					catch (...) { report.Check(false, "preview.unknown.exception", "unexpected exception"); }
					if (Inkeys::Testing::TakeShard()) try { CheckTransactionUnwind(report); }
					catch (...) { report.Check(false, "transaction-unwind.exception", "unexpected exception"); }
					CheckHostedStow(report); // 含真实时钟等待，内部按尺寸分片。
					try { CheckLifecycleLog(report, logDirectory, logStarted); }
					catch (...) { report.Check(false, "log.exception", "unexpected exception"); }
				}
			}
		}
		catch (...)
		{
			report.Check(false, "runner", "output directory or stream failure");
		}
		report.Check(floating_window == nullptr, "no-window-at-exit", "floating_window is not null");
		std::ostringstream summary;
		summary << "checks=" << report.checks << " failures=" << report.failures;
		results << report.text.str() << summary.str() << '\n';
		results.close();
		if (!results)
		{
			// 结果文件写不出来时整次运行不能算通过。
			++report.failures;
			summary.str(std::string{});
			summary << "checks=" << report.checks << " failures=" << report.failures;
			Inkeys::Log::TryWrite(Inkeys::Log::Level::Error, Inkeys::Log::Module::Bar, std::nullopt,
				"Host offscreen test could not write results.log");
		}
		std::fprintf(stderr, "%s\n", summary.str().c_str());
		return exitCode ? exitCode : report.failures ? 1 : 0;
	}
}

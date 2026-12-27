#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#include <d3d11.h>
#include <wrl/client.h>
#include "Draw3.Product.h"
#include "Draw3.Bridge.h"
#include "Draw3.EnvironmentTarget.h"
#include "Draw3.Host.h"
#include "Draw3.Presentation.h"
#include "Draw3.PresentationState.h"
#include "Draw3.SpeedEraser.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <future>
#include <iomanip>
#include <initializer_list>
#include <locale>
#include <memory>
#include <optional>
#include <ostream>
#include <random>
#include <span>
#include <sstream>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <system_error>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

import Inkeys.Drawing.Draw3.canvas_navigation;
import Inkeys.Drawing.Draw3.contact_input;
import Inkeys.Drawing.Draw3.diagnostics;
import Inkeys.Drawing.Draw3.drawing_controller;
import Inkeys.Drawing.Draw3.graphics_initialization;
import Inkeys.Drawing.Draw3.ink_document;
import Inkeys.Drawing.Draw3.ink_history;
import Inkeys.Drawing.Draw3.ink_history_gpu;
import Inkeys.Drawing.Draw3.ink_prediction;
import Inkeys.Drawing.Draw3.paged_ink_store;
import Inkeys.Drawing.Draw3.renderer;
import Inkeys.Other.Config;
import Inkeys.Drawing.Draw3.transparent_presentation;
import Inkeys.Drawing.Draw3.window_control;
import draw3.uink_draw3_v11;

#pragma comment(lib, "psapi.lib")

namespace Inkeys::Drawing::Draw3
{
	namespace
	{
		using namespace std::chrono_literals;
		using namespace draw3::uink;
		constexpr std::uint64_t MiB = 1024 * 1024;
		constexpr const char* kTag = "[Draw3.CacheBudgetBenchmark]";
		struct Budget
		{
			const char* name;
			UndoCachePolicy undo;
			CompositionCachePolicy composition;
		};
		constexpr Budget kBudgets[] = {
			{"0.5x", {32 * MiB, 10}, {96 * MiB}},
			{"1x", {64 * MiB, 20}, {192 * MiB}},
			{"2x", {128 * MiB, 40}, {384 * MiB}},
			{"very_low", {8 * MiB, 20}, {24 * MiB}},
		};
		// 参考路径容量覆盖夹具的历史，不进入测量表。
		constexpr Budget kReference{"reference", {128 * MiB, 64}, {384 * MiB}};

		void Require(bool valid, const char* message)
		{
			if (!valid) throw std::runtime_error(message);
		}

		using Path = std::filesystem::path;
		Path CreateOutputDirectory()
		{
			const auto guid = CreateUInkGuid();
			Require(guid.has_value(), "create output identity");
			const Path folder = std::filesystem::temp_directory_path() /
				("Inkeys-Draw3-CacheBudget-" + FormatUInkGuid(*guid));
			Require(std::filesystem::create_directory(folder), "create private output directory");
			return folder;
		}

		struct ScratchDirectory
		{
			Path path;
			explicit ScratchDirectory(const Path& folder) : path(folder / L"ink")
			{
				Require(std::filesystem::create_directory(path), "create private ink directory");
			}
			~ScratchDirectory()
			{
				std::error_code ignored;
				std::filesystem::remove_all(path, ignored);
			}
		};

		struct Timing
		{
			std::vector<double> values;
			void Write(std::ostream& row)
			{
				std::sort(values.begin(), values.end());
				const auto percentile = [&](size_t percent)
				{
					row << ',';
					if (!values.empty()) row << values[(values.size() * percent + 99) / 100 - 1];
				};
				row << ',' << values.size();
				percentile(50);
				percentile(95);
				percentile(100);
			}
		};

		struct Measurements
		{
			std::optional<InkHistoryGpuResidency> peak, steady;
			std::optional<std::uint64_t> workingPeak, workingEnd;
			std::optional<std::uint64_t> surfaceBytes, rendererBytes, overviewBytes, retiringBytes;
			std::optional<double> vramMiB;
			Timing coldRead, cold, pan, environmentSwitch;
			std::optional<bool> revisitCanvasIdentityReused, compositionCacheResetOnFlip;
			size_t actions = 0, panInputFrames = 0;
			std::uint64_t panDistance = 0;
			D3D_DRIVER_TYPE driver = D3D_DRIVER_TYPE_UNKNOWN;

			void SampleProcess()
			{
				PROCESS_MEMORY_COUNTERS memory{};
				memory.cb = sizeof(memory);
				if (!GetProcessMemoryInfo(GetCurrentProcess(), &memory, memory.cb))
				{
					workingEnd.reset();
					return;
				}
				workingEnd = memory.WorkingSetSize;
				workingPeak = (std::max)(workingPeak.value_or(0), *workingEnd);
			}

			void SamplePools(InkHistoryGpuResidency sample)
			{
				steady = sample;
				if (!peak) peak = steady;
				auto& high = *peak;
				const auto& current = *steady;
				high.undoBytes = (std::max)(high.undoBytes, current.undoBytes);
				high.compositionBytes = (std::max)(high.compositionBytes, current.compositionBytes);
				high.hotEntries = (std::max)(high.hotEntries, current.hotEntries);
				high.hotTiles = (std::max)(high.hotTiles, current.hotTiles);
				high.residentNodes = (std::max)(high.residentNodes, current.residentNodes);
				high.compositionSlices = (std::max)(high.compositionSlices, current.compositionSlices);
			}

			void Finish(InkRenderer& renderer, const InkHistoryGpuCache* cache, std::uint64_t surface)
			{
				surfaceBytes = surface;
				rendererBytes = renderer.SizeDependentBytes();
				if (cache)
				{
					SamplePools(cache->Residency());
					overviewBytes = cache->PageOverviewBytes();
				}
				retiringBytes = 0; // 本夹具未切换目标。
				vramMiB = renderer.QueryVideoMemoryUsageMiB();
				SampleProcess();
			}
		};

		class Fixture
		{
		public:
			Fixture(int width, int height, bool needsPresenter)
				: width(width), height(height)
			{
				Require(InitializeGraphicsDevice(graphics), "initialize Draw3 graphics device");
				if (!needsPresenter)
				{
					Require(renderer.Init(graphics.device.Get(), graphics.context.Get(), nullptr,
						width, height, graphics.driverType, true), "initialize offscreen renderer");
					return;
				}
				// 与隐藏 Draw3 夹具一样使用无激活的隐藏 popup，且不附着全局产品 Host。
				hwnd.reset(CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"",
					WS_POPUP | WS_CLIPCHILDREN, -32000, -32000, width, height,
					nullptr, nullptr, GetModuleHandleW(nullptr), nullptr));
				Require(hwnd && window.AttachExternal(hwnd.get()), "attach hidden Draw3 window");
				TransparentPresentationOptions options;
				options.requireMode = true;
				options.requiredMode = TransparentPresentMode::UlwDirtyRect;
				options.enableUlwAsyncReadback = false;
				TransparentPresentationCallbacks callbacks;
				callbacks.setExtendedStyleFlags = [](void*, HWND target, DWORD set, DWORD clear)
				{
					SetLastError(ERROR_SUCCESS);
					const auto previous = SetWindowLongPtrW(target, GWL_EXSTYLE,
						(GetWindowLongPtrW(target, GWL_EXSTYLE) | set) & ~LONG_PTR(clear));
					return previous != 0 || GetLastError() == ERROR_SUCCESS;
				};
				Require(sessions->Create({Bridge::Workspace::Desktop, hwnd.get(), nullptr,
					TargetPresentationKind::TransparentOverlay, 1}, graphics, renderer, width, height,
					callbacks, options), "initialize hidden ULW presenter");
				window.SetInputCoordinator(&input);
				window.SetSelectionMode(false);
				window.SetActiveTool(DrawingTool::Pen);
				window.SetAutoSaveEnabled(false);
				window.SetCrashRecoverInkEnabled(false);
			}

			~Fixture()
			{
				if (hwnd) sessions->Active().Shutdown();
			}

			void WaitForGpu()
			{
				Microsoft::WRL::ComPtr<ID3D11Query> fence;
				const D3D11_QUERY_DESC description{D3D11_QUERY_EVENT, 0};
				Require(SUCCEEDED(graphics.device->CreateQuery(&description, fence.GetAddressOf())), "create GPU completion query");
				graphics.context->End(fence.Get());
				graphics.context->Flush();
				const auto deadline = std::chrono::steady_clock::now() + 15s;
				do
				{
					BOOL completed = FALSE;
					const auto status = graphics.context->GetData(fence.Get(), &completed, sizeof(completed),
						D3D11_ASYNC_GETDATA_DONOTFLUSH);
					Require(SUCCEEDED(status), "GPU completion query failed");
					if (status == S_OK && completed) return;
					std::this_thread::sleep_for(1ms);
				} while (std::chrono::steady_clock::now() < deadline);
				throw std::runtime_error("GPU completion query timed out");
			}

			void InitializeCache(InkHistoryGpuCache& cache, const Budget& budget)
			{
				DrawingController controller(input, window, renderer, sessions, CreateStrokeModelConfiguration(96));
				controller.SetUndoCachePolicy(budget.undo);
				controller.SetCompositionCachePolicy(budget.composition);
				Require(cache.Initialize(renderer, controller.GetUndoCachePolicy(),
					controller.GetCompositionCachePolicy()), "initialize history pools");
			}

			struct WindowDeleter { void operator()(HWND value) const noexcept { DestroyWindow(value); } };
			std::unique_ptr<std::remove_pointer_t<HWND>, WindowDeleter> hwnd;
			int width, height;
			ContactInputCoordinator input;
			WindowController window;
			GraphicsDeviceResources graphics;
			InkRenderer renderer;
			std::shared_ptr<TargetPresentationSessions> sessions = std::make_shared<TargetPresentationSessions>();
		};

		struct RasterPage
		{
			InkPage page;
			CanvasRuntimeHistory history;
			InkCanvas* canvas;
			explicit RasterPage(const Draw3UInkCanvasSnapshot& snapshot)
				: page(InkGuid(snapshot.pageGuid.Bytes())), canvas(page.GetOrCreateCanvas(kDefaultDeviceKey))
			{
				Require(canvas != nullptr, "create raster canvas");
				for (const auto& source : snapshot.strokes)
				{
					StoredInkStyle style;
					style.fallbackRgb = source.style.fallbackRgb;
					style.opacity = source.style.opacity;
					std::vector<StoredInkPoint> points;
					for (const auto& pt : source.points) points.push_back({pt.x, pt.y, pt.width});
					InkStroke stroke(style, std::move(points));
					auto footprint = BuildStrokeTileFootprint(stroke);
					const auto index = footprint ? canvas->AppendStroke(std::move(stroke)) : std::nullopt;
					Require(index && history.AppendStroke(*index, std::move(*footprint)), "materialize benchmark stroke");
				}
			}
		};

		Draw3UInkCanvasSnapshot MakePage(size_t page, unsigned strokes, int worldWidth,
			int height, bool ppt = false)
		{
			Draw3UInkCanvasSnapshot result;
			std::array<std::uint8_t, 16> id{};
			id[0] = 0xC6;
			id[15] = static_cast<std::uint8_t>(page + 1);
			result.pageGuid = UInkGuid(id);
			result.pageIndex = static_cast<std::uint32_t>(page);
			result.pageNumber = result.pageIndex + 1;
			if (ppt) result.slideId = 101 + static_cast<int>(page);
			std::mt19937 random(6421u + result.pageIndex);
			for (unsigned i = 0; i < strokes; ++i)
			{
				Draw3UInkStrokeSnapshot stroke;
				stroke.undoId = i + 1;
				stroke.style.fallbackRgb = (i % 2) ? 0x2D56A4u : 0xB83042u;
				const auto length = 180u + random() % 181u;
				const float x = 20.0f + static_cast<float>(random() % (worldWidth - 420));
				const float y = 20.0f + static_cast<float>(random() % (height - 90));
				for (unsigned j = 0; j < 8; ++j)
					stroke.points.push_back({x + length * j / 7.0f, y + 6.0f * (j % 3), 5.0f});
				result.strokes.push_back(std::move(stroke));
			}
			return result;
		}

		constexpr InkHistoryRasterKey kRaster{kDefaultDeviceKey, 1.0f, DXGI_FORMAT_B8G8R8A8_UNORM, 1};

		CompositionRestoreRequest RenderRequest(Fixture& fixture, const RasterPage& page, InkViewport view)
		{
			CompositionRestoreRequest request;
			request.canvas = {page.page.PageGuid(), kDefaultDeviceKey};
			request.rasterKey = kRaster;
			request.documentCanvas = page.canvas;
			request.history = &page.history;
			request.rangeEnd = page.history.Items().size();
			request.viewportX = view.x;
			request.viewportY = view.y;
			request.canvasWidth = fixture.width;
			request.canvasHeight = fixture.height;
			return request;
		}

		std::vector<SignedTileCoordinate> VisibleTiles(const RasterPage& page, const RasterCacheBounds& bounds)
		{
			const auto& rect = bounds.viewport;
			return page.history.VisibleCompositionTiles({static_cast<float>(rect.left),
				static_cast<float>(rect.top), static_cast<float>(rect.right), static_cast<float>(rect.bottom)});
		}

		void Restore(InkHistoryGpuCache& cache, const CompositionRestoreRequest& request)
		{
			Require(cache.RestoreComposition(request).path != CompositionRestorePath::Failed, "restore L2 tiles");
		}

		void ClearL2(InkRenderer& renderer)
		{
			Require(renderer.NormalizeL2(), "restore linear L2 before whole view clear");
			renderer.ClearRTV(renderer.layerL2RTV.Get(), kTransparentLayerClearColor);
		}

		// 冷页先按生产有序回放补清，再补建合成节点。参照固定走有序回放，避免树路径不同量化位置影响校验。
		void RenderFull(Fixture& fixture, InkHistoryGpuCache& cache, const RasterPage& page,
			InkViewport view, bool buildComposition)
		{
			ClearL2(fixture.renderer);
			const auto bounds = ComputeRasterCacheBounds(view, fixture.width, fixture.height);
			Require(bounds.has_value(), "compute full viewport raster bounds");
			auto request = RenderRequest(fixture, page, view);
			const auto tiles = VisibleTiles(page, *bounds);
			request.tiles = tiles;
			request.preferOrderedReplay = true;
			request.reuseResidentNodes = false;
			request.readinessRestore = true;
			Restore(cache, request);
			if (!buildComposition) return;
			request.preferOrderedReplay = false;
			for (const auto tile : tiles) cache.PrebuildCompositionTile(request, tile);
		}

		PagedInkCompletion Take(PagedInkStore& store)
		{
			const auto deadline = std::chrono::steady_clock::now() + 15s;
			do
			{
				if (auto result = store.Take())
				{
					Require(result->result == PagedInkResult::Succeeded && !result->degraded, "UInk worker request failed");
					return std::move(*result);
				}
				std::this_thread::sleep_for(1ms);
			} while (std::chrono::steady_clock::now() < deadline);
			throw std::runtime_error("UInk worker completion timed out");
		}

		void CheckStoredContent(const Draw3UInkCanvasSnapshot& expected, const Draw3UInkCanvasSnapshot& actual)
		{
			Require(actual.pageGuid == expected.pageGuid && actual.pageIndex == expected.pageIndex &&
				actual.pageNumber == expected.pageNumber && actual.slideId == expected.slideId &&
				actual.strokes.size() == expected.strokes.size(), "cold page identity or stroke count differs");
			for (size_t i = 0; i < expected.strokes.size(); ++i)
			{
				const auto& left = expected.strokes[i];
				const auto& right = actual.strokes[i];
				Require(left.style.kind == right.style.kind && left.style.fallbackRgb == right.style.fallbackRgb &&
					left.style.opacity == right.style.opacity && left.points.size() == right.points.size(),
					"cold stroke style differs");
				for (size_t p = 0; p < left.points.size(); ++p)
				{
					const auto& a = left.points[p];
					const auto& b = right.points[p];
					Require(std::abs(a.x - b.x) <= 0.001f && std::abs(a.y - b.y) <= 0.001f &&
						std::abs(a.width - b.width) <= 0.001f, "cold stroke geometry differs");
				}
			}
		}

		std::vector<std::uint32_t> ReadRaster(Fixture& fixture)
		{
			std::vector<std::uint32_t> pixels;
			pixels.reserve(static_cast<size_t>(fixture.width) * fixture.height);
			Require(fixture.renderer.NormalizeL2(), "normalize raster for compare");
			Require(fixture.renderer.VisitCanvasPixels([](void* state, const std::uint32_t* first,
				size_t pitch, std::uint32_t width, std::uint32_t height)
			{
				auto& result = *static_cast<std::vector<std::uint32_t>*>(state);
				for (std::uint32_t y = 0; y < height; ++y)
				{
					const auto* row = first + y * (pitch / sizeof(*first));
					result.insert(result.end(), row, row + width);
				}
			}, &pixels), "read raster for compare");
			return pixels;
		}

		void CheckRaster(Fixture& fixture, const RasterPage& page, InkViewport viewport)
		{
			const auto actual = ReadRaster(fixture);
			InkHistoryGpuCache reference;
			fixture.InitializeCache(reference, kReference);
			RenderFull(fixture, reference, page, viewport, false);
			const auto expected = ReadRaster(fixture);
			Require(actual.size() == expected.size() &&
				std::any_of(expected.begin(), expected.end(), [](auto pixel) { return pixel != 0; }),
				"reference viewport must contain ink");
			for (size_t i = 0; i < actual.size(); ++i)
			{
				if (actual[i] == expected[i]) continue;
				// 产品有序重放与合成节点量化位置的已知差异最多为每通道 1。
				for (unsigned shift = 0; shift < 32; shift += 8)
				{
					const auto a = static_cast<int>((actual[i] >> shift) & 0xFF);
					const auto b = static_cast<int>((expected[i] >> shift) & 0xFF);
					Require(std::abs(a - b) <= 1, "budgeted raster differs from ordered reference");
				}
			}
		}

		void ColdFlip(Fixture& fixture, const Budget& budget, const Path& root, Measurements& result, bool ppt)
		{
			ScratchDirectory scratch(root);
			PagedInkStoreOptions options;
			options.root = scratch.path.wstring();
			options.naming.kind = ppt ? PagedInkFileKind::Presentation : PagedInkFileKind::Whiteboard;
			const auto workspace = CreateUInkGuid();
			Require(workspace.has_value(), "create cold fixture workspace identity");
			options.pageContext.workspaceGuid = *workspace;
			options.pageContext.workspaceType = ppt ? 2 : 1;
			if (ppt)
			{
				options.naming.presentationName = L"CacheBudget.pptx";
				options.naming.presentationKey = *workspace;
				options.hostId = FormatUInkGuid(*workspace);
			}
			PagedInkStore store(std::move(options));
			const size_t pages = ppt ? 60 : 30;
			const unsigned strokes = ppt ? 64 : 96;
			std::vector<UInkGuid> pageIds;
			for (size_t page = 0; page < pages; ++page)
			{
				auto seed = MakePage(page, strokes, fixture.width, fixture.height, ppt);
				pageIds.push_back(seed.pageGuid);
				PagedInkSaveRequest request;
				request.identity.pageGuid = seed.pageGuid;
				request.identity.revision = request.identity.slotGeneration = 1;
				request.snapshot = std::move(seed);
				Require(store.Save(std::move(request)) == PagedInkAdmission::Accepted, "queue seed page write");
				Require(Take(store).confirmedRevision == 1, "seed page revision not confirmed");
			}

			std::vector<size_t> order;
			if (ppt)
			{
				// 第一页作为起点，去第 60 页再返回，共 118 次翻页。
				for (size_t i = 1; i < pages; ++i) order.push_back(i);
				for (size_t i = pages - 1; i > 0; --i) order.push_back(i - 1);
			}
			else
			{
				for (size_t i = 1; i <= 100; ++i) order.push_back(i % pages);
				std::mt19937 random(613);
				for (size_t i = 0; i < 100; ++i)
					order.push_back((order.back() + 1 + random() % (pages - 1)) % pages);
			}

			InkHistoryGpuCache cache;
			fixture.InitializeCache(cache, budget);
			// 冷页重访保留 UInk 页 GUID。产品白板翻页和 PPT 冷读安装都丢弃旧合成池。
			result.compositionCacheResetOnFlip = true;
			std::vector<bool> visited(pages);
			std::unique_ptr<RasterPage> last;
			for (const auto page : order)
			{
				last.reset(); // 每次只保留活动页的 CPU 笔迹及历史。
				const auto start = GetQpcTimeMilliseconds();
				Require(store.Load({pageIds[page], 1, result.actions + 1}) == PagedInkAdmission::Accepted,
					"queue single-page cold read");
				const auto loaded = Take(store);
				Require(loaded.snapshot.has_value() && !loaded.readDegraded, "cold read returned no healthy page");
				last = std::make_unique<RasterPage>(*loaded.snapshot);
				if (visited[page]) result.revisitCanvasIdentityReused = loaded.snapshot->pageGuid == pageIds[page];
				visited[page] = true;
				result.coldRead.values.push_back(GetQpcTimeMilliseconds() - start);

				cache.DiscardCompositionCache();
				ClearL2(fixture.renderer);
				const InkViewport viewport{};
				const auto bounds = ComputeRasterCacheBounds(viewport, fixture.width, fixture.height);
				Require(bounds.has_value(), "compute cold viewport");
				const auto tiles = VisibleTiles(*last, *bounds);
				auto request = RenderRequest(fixture, *last, viewport);
				PageOverviewRequest overview;
				overview.canvas = request.canvas;
				overview.documentCanvas = request.documentCanvas;
				overview.history = request.history;
				overview.focusX = fixture.width * 0.5f;
				overview.focusY = fixture.height * 0.5f;
				overview.screenWidth = fixture.width;
				overview.screenHeight = fixture.height;
				request.preferOrderedReplay = request.reuseResidentNodes = request.readinessRestore = true;
				double frameStart = GetQpcTimeMilliseconds();
				(void)cache.EnsurePageOverview(overview);
				for (size_t tile = 0; tile < tiles.size(); ++tile)
				{
					request.tiles = std::span(tiles).subspan(tile, 1);
					Restore(cache, request);
					const double end = GetQpcTimeMilliseconds();
					if (end - frameStart >= 4.0 || tile + 1 == tiles.size())
					{
						result.cold.values.push_back(end - frameStart);
						result.SamplePools(cache.Residency());
						frameStart = GetQpcTimeMilliseconds();
					}
				}
				request.preferOrderedReplay = false;
				for (const auto tile : tiles) cache.PrebuildCompositionTile(request, tile);
				result.SamplePools(cache.Residency());
				result.SampleProcess();
				CheckStoredContent(MakePage(page, strokes, fixture.width, fixture.height, ppt), *loaded.snapshot);
				++result.actions;
			}
			fixture.WaitForGpu();
			result.Finish(fixture.renderer, &cache, 0);
			Require(last != nullptr, "no cold page measured");
			CheckRaster(fixture, *last, {});
		}

		void Pan(Fixture& fixture, const Budget& budget, Measurements& result)
		{
			InkHistoryGpuCache cache;
			fixture.InitializeCache(cache, budget);
			const RasterPage page(MakePage(0, 300, fixture.width + 2048, fixture.height));
			constexpr int framesPerSecond = 60, framesPerGesture = 100, dragFrames = 30;
			constexpr int gestureCount = 72, pixelsPerDragFrame = 24;
			InkViewport viewport{};
			RenderFull(fixture, cache, page, viewport, true);
			result.SamplePools(cache.Residency());
			// 每次手势为 30 个拖动采样和 70 个惯性/停稳采样，无需墙钟等待。
			// 每帧只回补新露出的条带，计入提交到 D3D 即时上下文的 CPU 耗时。
			for (int gesture = 0; gesture < gestureCount; ++gesture)
			{
				// 最后一次继续向前，验证停在远处的视口而不是回到起点。
				const int sign = gesture % 2 && gesture != gestureCount - 1 ? -1 : 1;
				const float origin = viewport.x;
				CanvasPanFlingCurve fling;
				fling.Start({float(sign * pixelsPerDragFrame * framesPerSecond), 0},
					{float(fixture.width), float(fixture.height)});
				for (int f = 1; f <= framesPerGesture; ++f)
				{
					CanvasVector offset{}, velocity{};
					if (f > dragFrames) fling.Advance(double(f - dragFrames) / framesPerSecond, offset, velocity);
					const float next = origin + sign * pixelsPerDragFrame * (std::min)(f, dragFrames) + std::round(offset.x);
					++result.panInputFrames;
					if (next == viewport.x) continue;
					const auto started = GetQpcTimeMilliseconds();
					const LONG dx = static_cast<LONG>(next - viewport.x);
					const RECT source{(std::max)(0L, dx), 0, (std::min)(LONG(fixture.width), LONG(fixture.width) + dx), fixture.height};
					const RECT destination{source.left - dx, 0, source.right - dx, fixture.height};
					const RECT exposed = dx > 0
						? RECT{destination.right, 0, fixture.width, fixture.height}
						: RECT{0, 0, destination.left, fixture.height};
					viewport.x = next;
					Require(cache.TryShiftL2(source, destination, std::span(&exposed, 1)), "shift L2 and clear exposed strip");
					const auto bounds = ComputeRasterCacheBounds(viewport, fixture.width, fixture.height);
					Require(bounds.has_value(), "compute pan residency bounds");
					const auto x = static_cast<LONG>(viewport.x);
					const RECT world{exposed.left + x, exposed.top, exposed.right + x, exposed.bottom};
					auto request = RenderRequest(fixture, page, viewport);
					auto tiles = VisibleTiles(page, *bounds);
					request.clearTargetTiles = false; // TryShiftL2 已清除条带。
					request.readinessRestore = request.panStripRestore = true;
					request.preferOrderedReplay = request.reuseResidentNodes = true;
					const LONG tileSize = kCompositionTileSize;
					for (const auto& tile : tiles)
					{
						if (!RasterTileIntersects(tile, kCompositionTileSize, world)) continue;
						const RECT tileScreen{tile.x * tileSize - x, tile.y * tileSize,
							(tile.x + 1) * tileSize - x, (tile.y + 1) * tileSize};
						RECT clip{};
						if (!IntersectRect(&clip, &tileScreen, &exposed)) continue;
						request.tiles = std::span(&tile, 1);
						request.writeRects = std::span(&clip, 1);
						Restore(cache, request);
					}
					result.pan.values.push_back(GetQpcTimeMilliseconds() - started);
					result.panDistance += static_cast<std::uint64_t>(std::abs(dx));
					result.SamplePools(cache.Residency());
					if ((++result.actions % 60) == 0) result.SampleProcess();
				}
				const auto bounds = ComputeRasterCacheBounds(viewport, fixture.width, fixture.height);
				Require(bounds.has_value(), "compute stopped viewport residency");
				const auto tiles = VisibleTiles(page, *bounds);
				auto request = RenderRequest(fixture, page, viewport);
				for (const auto tile : tiles) cache.PrebuildCompositionTile(request, tile);
				result.SamplePools(cache.Residency());
				// 每次回收只处理有界批次；停稳后把当前视口外待释放项结算完。
				while (cache.EvictOutsideResidency(request.canvas, kRaster, page.history, *bounds, tiles)) {}
				while (cache.ReleaseEmptyPageAtRest()) {}
				result.SamplePools(cache.Residency());
			}
			fixture.WaitForGpu();
			result.Finish(fixture.renderer, &cache, 0);
			CheckRaster(fixture, page, viewport);
		}

		constexpr unsigned kBeforeClear = 25, kAfterClear = 24, kUndoCount = 50;
		using InkRows = std::array<bool, kBeforeClear + kAfterClear>;

		float StrokeY(unsigned stroke, int height)
		{
			return 32.0f + (height - 64.0f) * stroke / static_cast<float>(kBeforeClear + kAfterClear);
		}

		InkRows ReadUndoRows(Fixture& fixture)
		{
			InkRows result{};
			Require(fixture.renderer.VisitCanvasPixels([](void* state, const std::uint32_t* first,
				size_t pitch, std::uint32_t width, std::uint32_t height)
			{
				auto& rows = *static_cast<InkRows*>(state);
				for (unsigned i = 0; i < rows.size(); ++i)
				{
					const auto y = static_cast<unsigned>(StrokeY(i, static_cast<int>(height)));
					for (unsigned row = y - 2; row <= y + 2; ++row)
					{
						const auto* pixels = first + row * (pitch / sizeof(*first));
						rows[i] |= std::any_of(pixels + width / 3, pixels + width / 2,
							[](auto pixel) { return pixel != 0; });
					}
				}
			}, &result), "read undo stroke bands");
			return result;
		}

		struct UndoSequence
		{
			Fixture& fixture;
			Measurements& result;
			std::vector<InkRows> steps;
			unsigned issuedStrokes = 0, completedStrokes = 0, clearCount = 0, undoCount = 0;
			bool clearIssued = false, checkedClear = false, readingUndo = false;

			void Stroke()
			{
				LARGE_INTEGER time{}, frequency{};
				QueryPerformanceCounter(&time);
				QueryPerformanceFrequency(&frequency);
				const float y = StrokeY(issuedStrokes, fixture.height);
				const auto id = ++issuedStrokes;
				ContactSnapshot sample;
				sample.position = {64, y};
				sample.qpc = time.QuadPart - frequency.QuadPart / 30;
				sample.source.kind = SpeedEraser::SourceKind::Mouse;
				Require(fixture.input.PublishDown(1, id, InputDeviceType::MouseLeft, sample), "queue undo-fixture Down");
				sample.position.x = fixture.width / 2.0f;
				sample.phase = ContactPhase::Move;
				sample.qpc = time.QuadPart - frequency.QuadPart / 60;
				Require(fixture.input.PublishMove(1, id, sample), "queue undo-fixture Move");
				sample.position.x = fixture.width - 64.0f;
				sample.phase = ContactPhase::Up;
				sample.qpc = time.QuadPart;
				Require(fixture.input.PublishUp(1, id, sample), "queue undo-fixture Up");
			}

			void Command(CanvasCommandType type)
			{
				CanvasCommand command;
				command.type = type;
				fixture.window.EnqueueCanvasCommand(std::move(command));
			}

			void Presented()
			{
				if (issuedStrokes != completedStrokes) return;
				if (issuedStrokes == kBeforeClear && clearCount == 0)
				{
					if (!std::exchange(clearIssued, true))
					{
						const auto beforeClear = ReadUndoRows(fixture);
						for (unsigned i = 0; i < beforeClear.size(); ++i)
							Require(beforeClear[i] == (i < kBeforeClear), "Clear fixture did not seed the expected first interval");
						Command(CanvasCommandType::Clear);
					}
					return;
				}
				if (clearCount && !std::exchange(checkedClear, true))
					Require(ReadUndoRows(fixture) == InkRows{}, "Clear did not leave an empty canvas");
				if (issuedStrokes < kBeforeClear + kAfterClear)
				{
					Stroke();
					return;
				}

				if (readingUndo)
				{
					if (undoCount != steps.size() + 1) return;
					auto pixels = ReadUndoRows(fixture);
					InkRows expected{};
					if (undoCount <= kAfterClear)
					{
						for (unsigned i = kBeforeClear; i < kBeforeClear + kAfterClear - undoCount; ++i)
							expected[i] = true;
					}
					else
					{
						for (unsigned i = 0; i < kUndoCount - undoCount; ++i) expected[i] = true;
					}
					if (pixels != expected)
						throw std::runtime_error("Undo step " + std::to_string(undoCount) + ": different visible stroke bands");
					steps.push_back(pixels);
					result.actions = steps.size();
					if (undoCount == kUndoCount)
					{
						result.Finish(fixture.renderer, nullptr, fixture.sessions->Active().SurfacePayloadBytes());
						fixture.window.RequestExit();
						return;
					}
				}
				else
				{
					const auto beforeUndo = ReadUndoRows(fixture);
					for (unsigned i = 0; i < beforeUndo.size(); ++i)
						Require(beforeUndo[i] == (i >= kBeforeClear), "Clear fixture did not seed the expected second interval");
					readingUndo = true;
				}
				result.SampleProcess();
				Command(CanvasCommandType::Undo);
			}
		};

		std::vector<InkRows> Undo(Fixture& fixture, const Budget& budget, Measurements& result)
		{
			UndoSequence sequence{fixture, result};
			DrawingControllerRuntimeObserver observer;
			observer.context = &sequence;
			observer.cacheBudgetFrame = [](void* context, const InkHistoryGpuResidency& sample,
				std::uint64_t overviewBytes, bool authoritativePresent)
			{
				auto& state = *static_cast<UndoSequence*>(context);
				state.result.SamplePools(sample);
				state.result.overviewBytes = overviewBytes;
				// 跨 Clear 的首个成功提交可能还在显示概览，待 L2 可见块补齐再比对。
				if (authoritativePresent) state.Presented();
			};
			observer.strokeCompleted = [](void* context, Bridge::CompletedStrokeKind kind)
			{
				if (kind == Bridge::CompletedStrokeKind::Drawing) ++static_cast<UndoSequence*>(context)->completedStrokes;
			};
			observer.commandProcessed = [](void* context, CanvasCommandType type, size_t, size_t)
			{
				auto& state = *static_cast<UndoSequence*>(context);
				if (type == CanvasCommandType::Clear) ++state.clearCount;
				if (type == CanvasCommandType::Undo) ++state.undoCount;
			};
			auto config = CreateStrokeModelConfiguration(96);
			config.laserParticleOptions = 0;
			DrawingController controller(fixture.input, fixture.window, fixture.renderer, fixture.sessions, config, observer);
			controller.SetUndoCachePolicy(budget.undo);
			controller.SetCompositionCachePolicy(budget.composition);
			controller.SetGeneralDrawingOptions(false, InkPredictionMode::Disabled);
			controller.SetInterruptedStrokeReconnectEnabled(false);
			std::jthread watchdog([&](std::stop_token stop)
			{
				const auto deadline = std::chrono::steady_clock::now() + 60s;
				while (!stop.stop_requested() && std::chrono::steady_clock::now() < deadline)
					std::this_thread::sleep_for(50ms);
				if (!stop.stop_requested()) fixture.window.RequestExit();
			});
			fixture.window.RequestFullPresent();
			controller.Run();
			watchdog.request_stop();
			Require(sequence.clearCount == 1 && sequence.steps.size() == kUndoCount && result.steady.has_value(),
				"Undo sequence or frame sampling did not complete");
			return std::move(sequence.steps);
		}

		constexpr int kEnvironmentWidth = 1920, kEnvironmentHeight = 1080;
		constexpr int kEnvironmentOffscreen = -32000;
		constexpr auto kEnvironmentWindowStyle = WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
		constexpr wchar_t kEnvironmentWindowClass[] = L"Inkeys.Draw3.CacheBudget.Environment";
		constexpr wchar_t kEnvironmentHostProperty[] = L"Inkeys.CacheBudget.Host";

		LRESULT CALLBACK BenchmarkWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
		{
			if (message == WM_NCDESTROY) RemovePropW(hwnd, kEnvironmentHostProperty);
			auto* host = static_cast<Host*>(GetPropW(hwnd, kEnvironmentHostProperty));
			return host && host->Running() ? host->ForwardMessage(hwnd, message, wParam, lParam) :
				DefWindowProcW(hwnd, message, wParam, lParam);
		}

		bool IsBenchmarkWindowOffscreen(HWND hwnd)
		{
			RECT rect{};
			const auto style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
			return GetClientRect(hwnd, &rect) && rect.right == kEnvironmentWidth && rect.bottom == kEnvironmentHeight &&
				(style & kEnvironmentWindowStyle) == kEnvironmentWindowStyle && !(style & WS_EX_APPWINDOW) &&
				!MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL);
		}

		bool SetBenchmarkWindowVisible(HWND hwnd, bool visible)
		{
			return (!visible || IsBenchmarkWindowOffscreen(hwnd)) &&
				SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOZORDER |
					SWP_NOSIZE | SWP_NOMOVE | (visible ? SWP_SHOWWINDOW : SWP_HIDEWINDOW)) &&
				(IsWindowVisible(hwnd) != FALSE) == visible;
		}

		struct BenchmarkEnvironmentWindows
		{
			std::jthread owner;

			std::array<HWND, 3> Start()
			{
				std::promise<std::array<HWND, 3>> startup;
				auto ready = startup.get_future();
				owner = std::jthread([startup = std::move(startup)](std::stop_token stop) mutable
				{
					MSG message{};
					PeekMessageW(&message, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
					const std::stop_callback quit(stop, [thread = GetCurrentThreadId()]
					{
						PostThreadMessageW(thread, WM_QUIT, 0, 0);
					});

					// HWND 的消息循环独立于 Host::Start 线程；后者仍负责服务输入 owner 请求。
					const auto instance = GetModuleHandleW(nullptr);
					WNDCLASSW windowClass{};
					windowClass.hInstance = instance;
					windowClass.lpfnWndProc = BenchmarkWindowProc;
					windowClass.lpszClassName = kEnvironmentWindowClass;
					struct Unregister
					{
						HINSTANCE instance;
						ATOM atom;
						~Unregister() { if (atom) UnregisterClassW(kEnvironmentWindowClass, instance); }
					} registration{instance, RegisterClassW(&windowClass)};
					using Window = std::unique_ptr<std::remove_pointer_t<HWND>, Fixture::WindowDeleter>;
					std::array<Window, 3> windows;
					try
					{
						Require(registration.atom != 0, "register environment test window class");
						const auto create = [&](DWORD extraStyle)
						{
							return CreateWindowExW(kEnvironmentWindowStyle | extraStyle, kEnvironmentWindowClass,
								L"", WS_POPUP | WS_CLIPCHILDREN, kEnvironmentOffscreen, kEnvironmentOffscreen,
								kEnvironmentWidth, kEnvironmentHeight, nullptr, nullptr, instance, nullptr);
						};
						windows[0].reset(create(0));
						Require(windows[0] != nullptr, "create hidden desktop target HWND");
						const DWORD boardStyle = ShouldPreconfigureNoRedirectionBitmap() ? WS_EX_NOREDIRECTIONBITMAP : 0;
						windows[1].reset(create(boardStyle));
						Require(windows[1] != nullptr, "create hidden whiteboard target HWND");
						windows[2].reset(create(WS_EX_LAYERED | WS_EX_TRANSPARENT));
						Require(windows[2] != nullptr, "create hidden desktop auxiliary HWND");
						startup.set_value({windows[0].get(), windows[1].get(), windows[2].get()});
					}
					catch (...)
					{
						startup.set_exception(std::current_exception());
						return;
					}
					while (GetMessageW(&message, nullptr, 0, 0) > 0)
					{
						TranslateMessage(&message);
						DispatchMessageW(&message);
					}
				});
				return ready.get();
			}
		};

		struct BenchmarkWindowSnapshot
		{
			HWND previous, candidate;
			bool previousVisible, candidateVisible;
		};

		void CheckEnvironmentInk(const EnvironmentInkPixelsForTest& before, const EnvironmentInkPixelsForTest& after)
		{
			Require(before.width == after.width && before.height == after.height &&
				before.pixels.size() == after.pixels.size(), "environment ink extent changed");
			// 沿用 RunEnvironmentRetargetTest 的量化容差，逐像素比较实画与落盘重放。
			size_t changed = 0;
			for (size_t i = 0; i < before.pixels.size(); ++i)
			{
				if (before.pixels[i] == after.pixels[i]) continue;
				Require(++changed <= 3, "environment ink changed after return");
				for (unsigned shift = 0; shift < 32; shift += 8)
				{
					const int a = (before.pixels[i] >> shift) & 255u, b = (after.pixels[i] >> shift) & 255u;
					Require(std::abs(a - b) <= 1, "environment ink channel changed after return");
				}
			}
		}

		constexpr auto kEnvironmentColumns =
			"transaction,from,to,ms,previous_sessions,retirement_pending,previous_surface_bytes,"
			"before_surface_bytes,before_renderer_bytes,before_overview_bytes,before_undo_bytes,before_undo_pages,"
			"before_composition_bytes,before_composition_pages,before_undo_hits,before_undo_misses,before_composition_hits,before_composition_misses,"
			"after_surface_bytes,after_renderer_bytes,after_overview_bytes,after_undo_bytes,after_undo_pages,"
			"after_composition_bytes,after_composition_pages,after_undo_hits,after_undo_misses,after_composition_hits,after_composition_misses,"
			"released_surface_bytes,released_renderer_bytes,released_overview_bytes,released_undo_bytes,released_composition_bytes,"
			"vram_before_mib,vram_after_mib";

		void WriteEnvironmentSample(std::ostream& csv, Bridge::Workspace previous,
			const EnvironmentSwitchStatus& status, double elapsed)
		{
			using EnvironmentDiagnostics::WorkspaceName;
			std::ostringstream row;
			row.imbue(std::locale::classic());
			row << std::fixed << std::setprecision(4) << status.id << ',' << WorkspaceName(previous)
				<< ',' << WorkspaceName(status.destination) << ',' << elapsed << ',' << status.previousSessions
				<< ',' << status.retirementPending << ',' << status.gpu.previousSurfaceBytes;
			for (const auto* sample : {&status.gpu.before, &status.gpu.after})
			{
				row << ',' << sample->surface << ',' << sample->sizeBytes << ',' << sample->overviewBytes
					<< ',' << sample->undo.bytes << ',' << sample->undo.pages << ',' << sample->composition.bytes
					<< ',' << sample->composition.pages << ',' << sample->undoLookups.hits << ',' << sample->undoLookups.misses
					<< ',' << sample->compositionLookups.hits << ',' << sample->compositionLookups.misses;
			}
			const auto& released = status.gpu.released;
			row << ',' << released.surface << ',' << released.sizeBytes << ',' << released.overviewBytes
				<< ',' << released.undoBytes << ',' << released.compositionBytes << ',';
			if (status.gpu.vramMiB.before) row << *status.gpu.vramMiB.before;
			row << ',';
			if (status.gpu.vramMiB.after) row << *status.gpu.vramMiB.after;
			csv << row.str() << "\r\n";
			csv.flush();
			Require(static_cast<bool>(csv), "write environment transaction CSV row");
			std::fprintf(stderr, "%s environment %s\n", kTag, row.str().c_str());
		}

		HostStyleCallbacks BenchmarkStyles()
		{
			return {nullptr, [](void*, HWND hwnd, DWORD set, DWORD clear)
			{
				SetLastError(ERROR_SUCCESS);
				const auto style = (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) | set) & ~LONG_PTR(clear);
				const auto oldStyle = SetWindowLongPtrW(hwnd, GWL_EXSTYLE, style);
				return (oldStyle || GetLastError() == ERROR_SUCCESS) &&
					SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
						SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED) &&
					(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & (LONG_PTR(set) | LONG_PTR(clear))) == LONG_PTR(set);
			}};
		}

		void CheckProductBudgetPublication()
		{
			BenchmarkEnvironmentWindows windows;
			const auto [desktop, board, auxiliary] = windows.Start();
			auto& host = ProductHost();
			for (HWND hwnd : {desktop, auxiliary})
				Require(SetPropW(hwnd, kEnvironmentHostProperty, &host), "attach product budget fixture");
			auto& cache = Inkeys::config.Storage.CanvasCache;
			struct RestoreConfig
			{
				int tier, undo, composition;
				~RestoreConfig()
				{
					StopProduct();
					auto& value = Inkeys::config.Storage.CanvasCache;
					value.Tier = tier;
					value.CustomUndoMB = undo;
					value.CustomCompositionMB = composition;
				}
			} restore{cache.Tier.load(), cache.CustomUndoMB.load(), cache.CustomCompositionMB.load()};
			cache.Tier = static_cast<int>(CanvasCacheTier::High);
			HostStartOptions options;
			options.enableHiddenTestContactInjection = true;
			options.inputPreference = InputPreference::MouseCompatibility;
			Require(StartProduct({Bridge::Workspace::Desktop, desktop, auxiliary, TargetPresentationKind::TransparentOverlay, 1},
				BenchmarkStyles(), options), "start budget fixture through product");
			const auto waitApplied = [&](Bridge::CacheBudget expected) {
				const auto deadline = std::chrono::steady_clock::now() + 15s;
				do
				{
					const auto applied = host.CurrentCacheBudget();
					if (applied.generation && applied.budget == expected) return applied.generation;
					host.ServiceInputOwnerRequests(5ms);
				} while (host.Running() && std::chrono::steady_clock::now() < deadline);
				throw std::runtime_error("product budget did not reach drawing frame boundary");
			};
			const auto high = waitApplied({128 * MiB, 40, 384 * MiB});
			cache.Tier = static_cast<int>(CanvasCacheTier::Low);
			ApplyProductCacheBudget();
			Require(waitApplied({32 * MiB, 10, 96 * MiB}) == high + 1, "one generation for both pools");
			cache.Tier = static_cast<int>(CanvasCacheTier::Custom);
			cache.CustomUndoMB = 40;
			cache.CustomCompositionMB = 80;
			ApplyProductCacheBudget();
			Require(waitApplied({40 * MiB, 13, 80 * MiB}) == high + 2, "custom tier through storage publisher");
			cache.CustomUndoMB = 64;
			ApplyProductCacheBudget();
			Require(waitApplied({64 * MiB, 20, 80 * MiB}) == high + 3, "custom size edit without changing tier");
		}

		void CheckBudgetSlotLifetime()
		{
			Fixture fixture(640, 480, false);
			const RasterPage page(MakePage(0, 40, fixture.width, fixture.height));
			auto request = RenderRequest(fixture, page, {});
			const auto bounds = ComputeRasterCacheBounds({}, fixture.width, fixture.height);
			Require(bounds && !page.history.Items().front().compositionTiles.empty(), "single-page fixture contains ink");
			const auto tile = page.history.Items().front().compositionTiles.front();
			request.rangeEnd = kCompositionLeafItemCount;
			InkHistoryGpuCache pool;
			Require(pool.Initialize(fixture.renderer, {4 * kUndoTileBytes, 4}, {8 * kCompositionTileBytes}), "initialize small pools");
			Require(pool.PrebuildCompositionTile(request, tile), "prepare composition pin");
			const std::array<SignedTileCoordinate, 2> hot{{{0, 0}, {1, 0}}};
			const auto plan = PlanHotPreimageCapture(hot, {}, fixture.width, fixture.height);
			const auto capture = pool.CapturePreimage({request.canvas, page.history.Items().front().id, kRaster, 1, 2, plan});
			Require(capture.ticket && pool.SetCompositionTilePinnedForTesting(request.canvas, kRaster, tile, true),
				"hold both a capture and a node");
			pool.SetUndoPolicy({kUndoTileBytes, 4});
			pool.SetCompositionPolicy({kCompositionTileBytes});
			CacheBudgetDiagnostics budgetDiagnostics;
			budgetDiagnostics.Applied(pool, 1);
			Require(pool.SetCompositionTilePinnedForTesting(request.canvas, kRaster, tile, false) && !pool.ReclaimOneBudgetSlot() &&
				pool.SetCompositionTilePinnedForTesting(request.canvas, kRaster, tile, true) &&
				pool.CommitPreimage(capture.ticket) && !pool.ReclaimOneBudgetSlot(),
				"reclaim waits for committed capture and last pin");
			Require(pool.SetCompositionTilePinnedForTesting(request.canvas, kRaster, tile, false) &&
				pool.ReclaimOneBudgetSlot() && pool.Residency().hotTiles == 1, "release exactly one hot slot");
			Require(!budgetDiagnostics.AfterStep(pool, true), "unfinished shrink has no completion diagnostic");
			pool.SetUndoPolicy({4 * kUndoTileBytes, 4});
			pool.SetCompositionPolicy({8 * kCompositionTileBytes});
			budgetDiagnostics.Applied(pool, 2);
			Require(!budgetDiagnostics.AfterStep(pool, false), "superseded shrink has no completion diagnostic");
			Require(!pool.NeedsBudgetReclaim() && pool.Residency().undoBytes == 4 * kUndoTileBytes,
				"growing the target preserves the live page");
			pool.SetUndoPolicy({2 * kUndoTileBytes, 4});
			const auto one = PlanHotPreimageCapture(std::span(hot).first(1), {}, fixture.width, fixture.height);
			for (int i = 0; i < 2; ++i)
			{
				const auto held = pool.Residency();
				const auto insertion = pool.CapturePreimage({request.canvas, page.history.Items()[1].id, kRaster, 3, 4, one});
				Require(!insertion.ticket && pool.Residency().hotTiles == held.hotTiles && pool.ReclaimOneBudgetSlot(),
					"hot insertion cannot refill a retiring page");
			}
			Require(!pool.NeedsBudgetReclaim() && !pool.Residency().undoBytes, "final oversized page released");
		}

		void CheckBudgetReclaimFrames(const Path& root)
		{
			Fixture fixture(1920, 1080, false);
			const RasterPage page(MakePage(0, 1800, fixture.width, fixture.height));
			const auto request = RenderRequest(fixture, page, {});
			const auto bounds = ComputeRasterCacheBounds({}, fixture.width, fixture.height);
			Require(bounds.has_value(), "create reclaim viewport");
			const auto visible = VisibleTiles(page, *bounds);
			Require(!visible.empty(), "find visible tile for frame workload");
			auto frame = request;
			frame.tiles = std::span(visible).first(1);
			frame.rangeEnd = kCompositionLeafItemCount;
			frame.preferOrderedReplay = true;
			frame.readinessRestore = true;
			std::vector<SignedTileCoordinate> undoTiles;
			for (int y = 0; y < 8; ++y)
				for (int x = 0; x < 14; ++x) undoTiles.push_back({x, y});
			const auto plan = PlanHotPreimageCapture(undoTiles, {}, fixture.width, fixture.height);
			const auto seed = [&](InkHistoryGpuCache& pool) {
				fixture.InitializeCache(pool, kBudgets[2]);
				RenderFull(fixture, pool, page, {}, true);
				for (unsigned i = 0; i < 6; ++i)
				{
					const auto capture = pool.CapturePreimage({request.canvas, page.history.Items()[i].id,
						kRaster, i + 1, i + 2, plan});
					Require(capture.ticket && pool.CommitPreimage(capture.ticket), "seed committed hot entries");
				}
				fixture.WaitForGpu();
			};
			std::ofstream trace(root / L"cache-reclaim-frames.csv");
			Require(trace.is_open(), "open reclaim frame trace");
			trace << "phase,frame,cpu_ms,reclaim_ms,undo_held,composition_held\n";
			double maxFrame = 0, maxStep = 0, baseline = 0, applyMs = 0;
			std::vector<double> stepTimes, shrinkFrames, baselineFrames;
			size_t frames = 0;
			// 两次使用相同初态与可见瓦片工作量；先确定回收所需帧数，再跑等长高档基线。
			for (const bool shrink : {true, false})
			{
				InkHistoryGpuCache pool;
				seed(pool);
				CacheBudgetDiagnostics budgetDiagnostics;
				size_t completionRecords = 0;
				const auto before = pool.Residency();
				Require(before.undoBytes > kBudgets[0].undo.byteBudget &&
					before.compositionBytes > kBudgets[0].composition.byteBudget, "both pools exceed low budget before shrink");
				const auto allocations = pool.PageTextureAllocationsForTesting();
				const size_t limit = shrink ? before.hotTiles + before.residentNodes + before.undoPages + before.compositionPages + 4 : frames;
				for (size_t i = 0; i < limit; ++i)
				{
					const double start = GetQpcTimeMilliseconds();
					if (shrink && i == 0)
					{
						pool.SetUndoPolicy(kBudgets[0].undo);
						pool.SetCompositionPolicy(kBudgets[0].composition);
						budgetDiagnostics.Applied(pool, 1);
						applyMs = GetQpcTimeMilliseconds() - start;
					}
					Restore(pool, frame);
					const double maintenance = GetQpcTimeMilliseconds();
					if (shrink && budgetDiagnostics.AfterStep(pool, pool.ReclaimOneBudgetSlot())) ++completionRecords;
					const double end = GetQpcTimeMilliseconds();
					const double stepMs = shrink ? end - maintenance : 0;
					maxStep = (std::max)(maxStep, stepMs);
					if (shrink) stepTimes.push_back(stepMs);
					(shrink ? shrinkFrames : baselineFrames).push_back(end - start);
					auto& peak = shrink ? maxFrame : baseline;
					peak = (std::max)(peak, end - start);
					const auto held = pool.Residency();
					trace << (shrink ? "shrink" : "baseline") << ',' << i << ',' << end - start << ',' << stepMs
						<< ',' << held.undoBytes << ',' << held.compositionBytes << '\n';
					fixture.WaitForGpu(); // 避免上一帧的驱动排队影响下一次 CPU 提交。
					if (shrink && !pool.NeedsBudgetReclaim())
					{
						frames = i + 1;
						Require(!held.undoRetiringBytes && !held.compositionRetiringBytes &&
							held.undoBytes <= held.undoTargetBytes && held.compositionBytes <= held.compositionTargetBytes &&
							pool.PageTextureAllocationsForTesting() == allocations, "reclaim converges without replacement pages");
						break;
					}
				}
				// 完成后的下一次轮询也不能重复报告同一代次。
				if (budgetDiagnostics.AfterStep(pool, false)) ++completionRecords;
				Require(completionRecords == (shrink ? 1u : 0u), "one reclaimed diagnostic for the shrinking generation only");
				Require(frames > 1, "multi-frame retirement must converge within a slot per step");
			}
			Require(trace.good(), "write reclaim frame trace");
			std::fprintf(stderr, "%s reclaim frames=%zu baseline_max=%.3f shrink_max=%.3f step_max=%.3f apply=%.3f ms\n",
				kTag, frames, baseline, maxFrame, maxStep, applyMs);
			// design §2 的 CPU 单步目标为 1 ms；同工作负载的帧最多增加这一个切片。
			// 单个样本的最大值受系统调度抢占影响（同一构建两次运行的单步最大值为 0.84 ms 与 20 ms），最大值只打印。
			// 判据：单步直接计时取 99 分位；两轮各约千帧的整帧对照取中位数（两轮的 99 分位彼此相差可达 1.5 ms，无法分辨一个切片）。
			const auto percentile = [](std::vector<double> values, size_t percent)
			{
				if (values.empty()) return 0.0;
				std::sort(values.begin(), values.end());
				return values[(values.size() * percent + 99) / 100 - 1];
			};
			const double stepP99 = percentile(stepTimes, 99);
			const double shrinkMedian = percentile(shrinkFrames, 50), baselineMedian = percentile(baselineFrames, 50);
			std::fprintf(stderr, "%s reclaim step_p99=%.3f shrink_frame_p50=%.3f baseline_frame_p50=%.3f shrink_frame_p99=%.3f baseline_frame_p99=%.3f ms\n",
				kTag, stepP99, shrinkMedian, baselineMedian, percentile(shrinkFrames, 99), percentile(baselineFrames, 99));
			Require(stepP99 <= 1.0 && shrinkMedian <= baselineMedian + 1.0, "cache shrink exceeded one maintenance slice");
		}

		void EnvironmentRoundtrip(int width, int height, const Path& root, Measurements& result)
		{
			using Workspace = Bridge::Workspace;
			using Step = Retarget::Step;
			std::optional<ScratchDirectory> scratch;
			Host host;
			BenchmarkEnvironmentWindows windows;
			struct StopBeforeWindows
			{
				Host& host;
				~StopBeforeWindows() { host.Stop(); }
			} cleanup{host};
			const char* stage = "setup-dimensions";
			auto workspace = Workspace::Desktop;
			std::uint64_t serial = 0;
			unsigned roundNumber = 0;
			try
			{
				Require(width == kEnvironmentWidth && height == kEnvironmentHeight, "environment scenario must use 1920x1080");
				stage = "setup-storage";
				scratch.emplace(root);
				stage = "setup-windows";
				const auto [desktop, board, auxiliary] = windows.Start();
				Require(IsBenchmarkWindowOffscreen(desktop) && !IsWindowVisible(desktop), "desktop HWND is not a hidden offscreen test popup");
				Require(IsBenchmarkWindowOffscreen(board) && !IsWindowVisible(board), "whiteboard HWND is not a hidden offscreen test popup");
				Require(IsBenchmarkWindowOffscreen(auxiliary) && !IsWindowVisible(auxiliary), "auxiliary HWND is not a hidden offscreen test popup");
				Require(SetPropW(desktop, kEnvironmentHostProperty, &host), "attach Host routing to desktop HWND");
				Require(SetPropW(board, kEnvironmentHostProperty, &host), "attach Host routing to whiteboard HWND");
				Require(SetPropW(auxiliary, kEnvironmentHostProperty, &host), "attach Host routing to auxiliary HWND");
				// 这两个测试目标在同一个 Host run 内只创建一次，代次由夹具自己持有。
				const EnvironmentTarget desktopTarget{Workspace::Desktop, desktop, auxiliary,
					TargetPresentationKind::TransparentOverlay, 1};
				const EnvironmentTarget boardTarget{Workspace::Whiteboard, board, nullptr,
					TargetPresentationKind::OpaqueWindow, 2};
				const auto callbacks = BenchmarkStyles();
				HostStartOptions options;
				options.inputPreference = InputPreference::MouseCompatibility;
				options.enableHiddenTestContactInjection = true;
				options.autoSaveRoot = scratch->path.wstring();
				stage = "start-desktop-host";
				Require(host.Start(desktopTarget, callbacks, options), "start product Host on the desktop test target");
				stage = "register-whiteboard";
				Require(host.RegisterEnvironmentTarget(boardTarget), "register opaque whiteboard test target");
				stage = "show-initial-desktop";
				Require(SetBenchmarkWindowVisible(desktop, true) && !IsWindowVisible(board),
					"show only the initial offscreen desktop target");
				Bridge::ProductState drawing;
				drawing.selectionMode = false;
				host.PublishState(drawing);

				const auto until = [&](auto&& ready, const char* error, auto timeout)
				{
					const auto deadline = std::chrono::steady_clock::now() + timeout;
					while (std::chrono::steady_clock::now() < deadline && host.Running())
					{
						host.ServiceInputOwnerRequests(5ms);
						if (ready()) return;
					}
					throw std::runtime_error(error);
				};
				stage = "initial-ink-mode";
				until([&] { return !host.RuntimeSnapshot().selectionMode; }, "initial desktop did not enter ink mode", 15s);

				stage = "resolve-ppt";
				PresentationDescriptor descriptor;
				descriptor.status = PresentationDescriptorStatus::StableSlideIds;
				descriptor.provider = "PowerPoint";
				descriptor.fullName = R"(C:\benchmark\cache-budget.pptx)";
				descriptor.presentationName = "cache-budget.pptx";
				descriptor.applicationProcessId = static_cast<std::int32_t>(GetCurrentProcessId());
				descriptor.slideShowHwnd = reinterpret_cast<std::intptr_t>(desktop);
				descriptor.currentPage = descriptor.totalPage = 1;
				descriptor.currentSlideId = 101;
				descriptor.slideIds = {101};
				descriptor.bindingRevision = 1;
				auto target = ResolvePresentationTarget(descriptor);
				Require(target.has_value(), "resolve benchmark PPT slide");
				target->sessionRevision = 1;
				const auto page = std::make_shared<const Bridge::PresentationTarget>(*target);

				const auto seed = [&](Workspace destination, HWND hwnd, int y)
				{
					workspace = destination;
					stage = "seed-input-ready";
					until([&]
					{
						const auto state = host.RuntimeSnapshot();
						auto desired = host.ProductBridge().Snapshot();
						if (state.workspace != destination || !DrawpadPresentationReady(desired, state)) return false;
						const auto& token = state.whiteboardStyle;
						if (destination == Workspace::Whiteboard && token.hostGeneration == state.hostGeneration &&
							token.generation == state.whiteboardGeneration && token.serial && token.page == state.currentPageIndex &&
							token.backgroundRgb == state.whiteboardTheme.backgroundRgb && desired.whiteboardStyle != token)
						{
							desired.whiteboardStyle = token;
							host.PublishState(desired);
						}
						return !state.selectionMode && state.presentationInputReady;
					}, "seed environment did not admit ink input", 15s);
					stage = "seed-dispatch";
					const auto before = host.RuntimeSnapshot();
					const auto sample = [&](HiddenTestContactPhase phase, int x, const char* error)
					{
						Require(host.ForwardMessage(hwnd, kDraw3HiddenTestContactMessage,
							static_cast<WPARAM>(phase) | kHiddenTestMouseFlag, MAKELPARAM(x, y)) == 0,
							error);
					};
					sample(HiddenTestContactPhase::Down, 32, "dispatch seed stroke Down");
					std::this_thread::sleep_for(16ms);
					sample(HiddenTestContactPhase::Move, 64, "dispatch seed stroke Move");
					std::this_thread::sleep_for(16ms);
					sample(HiddenTestContactPhase::Up, 104, "dispatch seed stroke Up");
					stage = "seed-present";
					until([&]
					{
						const auto state = host.RuntimeSnapshot();
						return state.inputDownPublished == before.inputDownPublished + 1 && state.currentPageHasContent &&
							state.canUndo && state.contentRevision > before.contentRevision &&
							state.presentedContentRevision == state.contentRevision;
					}, "environment seed ink was not presented", 15s);
				};

				stage = "open-transaction-csv";
				const auto samplePath = root / L"cache-budget-environment-transactions.csv";
				std::ofstream samples(samplePath, std::ios::binary);
				Require(samples.is_open(), "open environment transaction CSV");
				samples << kEnvironmentColumns << "\r\n";
				std::fprintf(stderr, "%s environment CSV=%ls\n%s environment %s\n", kTag, samplePath.c_str(), kTag, kEnvironmentColumns);

				std::optional<decltype(HostRuntimeSnapshot{}.activeCanvas.pageGuid)> seededBoardPage;
				const auto transfer = [&](Workspace destination, bool measured)
				{
					stage = "T0-window-snapshot";
					workspace = destination;
					++serial;
					const auto old = host.RuntimeSnapshot();
					const auto previous = old.environmentTarget.primary;
					const auto candidate = destination == Workspace::Whiteboard ? board : desktop;
					const auto snapshot = std::make_shared<const BenchmarkWindowSnapshot>(BenchmarkWindowSnapshot{
						previous, candidate, IsWindowVisible(previous) != FALSE, IsWindowVisible(candidate) != FALSE});
					Require(previous && previous != candidate && snapshot->previousVisible && !snapshot->candidateVisible,
						"T0 expected the old target shown and the distinct candidate hidden");

					auto restored = std::make_shared<std::atomic<std::shared_ptr<const void>>>();
					EnvironmentSwitchRequest request;
					request.id = serial;
					request.destination = destination;
					if (destination == Workspace::Presentation) request.presentation = page;
					request.windowSnapshot = snapshot;
					request.captureInkPixelsForTest = !measured;
					request.changed = [restored](const EnvironmentSwitchStatus& status, std::shared_ptr<const void> payload)
					{
						// 绘制线程只交还 T0 快照，窗口显隐和回执由等待循环处理。
						if (status.step == Step::RestoreWindowSnapshot) restored->store(std::move(payload));
					};
					stage = "begin-switch";
					const auto start = GetQpcTimeMilliseconds();
					Require(host.BeginEnvironmentSwitch(std::move(request)), "Host rejected the environment switch request");
					stage = "wait-switch";
					EnvironmentSwitchStatus committed;
					double elapsed = 0;
					std::uint64_t replied = 0;
					bool shown = false, ready = false;
					until([&]
					{
						if (measured) result.SampleProcess();
						const auto state = host.QueryEnvironmentSwitch();
						if (state.id != serial || (replied && state.sequence == replied)) return false;
						switch (state.step)
						{
						case Step::WaitShown:
							stage = "T3-show-candidate";
							Require(shown || (!IsWindowVisible(candidate) && state.inputAdmissionBlocked &&
								state.previousSessions == 1), "T3 must start hidden with input blocked and old session retained");
							if (destination == Workspace::Whiteboard && seededBoardPage)
							{
								// 沿用往返自检的装页门槛，重访时等目标页装入再请求可见全帧。
								const auto runtime = host.RuntimeSnapshot();
								if (runtime.workspace != destination || runtime.whiteboardLoadPending ||
									runtime.commandScenePending || !runtime.currentPageHasContent ||
									runtime.activeCanvas.pageGuid != *seededBoardPage)
								{
									stage = "T3-wait-whiteboard-page";
									break;
								}
							}
							Require(SetBenchmarkWindowVisible(candidate, true), "show the offscreen candidate for T3");
							Require(host.ReplyEnvironmentSwitch(state, true), "Host rejected the T3 shown receipt");
							replied = state.sequence;
							shown = true;
							stage = "T4-wait-visible-frame";
							break;
						case Step::WaitWindowReady:
							stage = "T5a-prepare-windows";
							Require(shown && state.inputAdmissionBlocked && IsWindowVisible(candidate) &&
								state.confirmation == Retarget::Confirmation::Confirmed,
								"T5a expected a confirmed visible frame with input still blocked");
							Require(SetBenchmarkWindowVisible(previous, false), "hide the old offscreen target for T5a");
							Require(host.ReplyEnvironmentSwitch(state, true), "Host rejected the T5a window-ready receipt");
							replied = state.sequence;
							ready = true;
							stage = "T5b-wait-commit";
							break;
						case Step::HideNewWindow:
							stage = "rollback-B-hide-candidate";
							Require(state.inputAdmissionBlocked && SetBenchmarkWindowVisible(candidate, false),
								"rollback B could not hide the candidate while admission was blocked");
							Require(host.ReplyEnvironmentSwitch(state, true), "Host rejected the rollback B hidden receipt");
							replied = state.sequence;
							break;
						case Step::RestoreWindowSnapshot:
						{
							stage = "rollback-C-restore-snapshot";
							const auto payload = restored->load();
							if (!payload) break;
							const auto receipt = std::static_pointer_cast<const BenchmarkWindowSnapshot>(payload);
							Require(receipt == snapshot && state.inputAdmissionBlocked, "rollback C did not return the blocked T0 snapshot");
							Require(SetBenchmarkWindowVisible(receipt->candidate, receipt->candidateVisible),
								"rollback C could not restore candidate visibility");
							Require(SetBenchmarkWindowVisible(receipt->previous, receipt->previousVisible),
								"rollback C could not restore old target visibility");
							Require(host.ReplyEnvironmentSwitch(state, true), "Host rejected the rollback C restored receipt");
							replied = state.sequence;
							break;
						}
						case Step::Committed:
							if (!committed.id)
							{
								committed = state;
								elapsed = GetQpcTimeMilliseconds() - start;
							}
							stage = "T5b-wait-retirement";
							if (state.retirementPending) break;
							Require(ready && !state.previousSessions && !state.inputAdmissionBlocked,
								"T5b did not open admission and retire the old session");
							// Host 先发布事务状态，再发布运行态；等两份快照都指向提交目标。
							{
								const auto runtime = host.RuntimeSnapshot();
								return runtime.workspace == destination && runtime.environmentTarget.primary == candidate;
							}
						case Step::RolledBack:
							throw std::runtime_error("Host rolled back the environment switch");
						case Step::SafeFailure:
							throw std::runtime_error("Host entered safe failure during environment switch");
						default: break;
						}
						return false;
					}, "environment switch did not commit and retire within the wait budget", 50s);
					stage = "verify-committed-windows";
					Require(IsWindowVisible(candidate) && !IsWindowVisible(previous) &&
						host.RuntimeSnapshot().environmentTarget.primary == candidate, "committed window visibility or identity differs");
					if (measured)
					{
						stage = "write-transaction-csv";
						result.environmentSwitch.values.push_back(elapsed);
						WriteEnvironmentSample(samples, old.workspace, committed, elapsed);
						result.surfaceBytes = committed.gpu.after.surface;
						result.rendererBytes = committed.gpu.after.sizeBytes;
						result.overviewBytes = committed.gpu.after.overviewBytes;
						result.vramMiB = committed.gpu.vramMiB.after;
					}
					return committed;
				};

				struct InkBaseline
				{
					std::uint64_t hash = 0;
					decltype(HostRuntimeSnapshot{}.activeCanvas.pageGuid) pageGuid{};
				};
				InkBaseline desktopInk, boardInk, pptInk;
				{
					// 预置三份互异墨迹。量化容差只用于实画到首次冷重放的对照。
					seed(Workspace::Desktop, desktop, 48);
					const auto desktopSeed = transfer(Workspace::Whiteboard, false);
					seed(Workspace::Whiteboard, board, 96);
					seededBoardPage = host.RuntimeSnapshot().activeCanvas.pageGuid;
					const auto boardSeed = transfer(Workspace::Presentation, false);
					seed(Workspace::Presentation, desktop, 144);
					const auto pptSeed = transfer(Workspace::Whiteboard, false);
					const auto baseline = [&](const EnvironmentSwitchStatus& receipt, const EnvironmentSwitchStatus& seedReceipt)
					{
						stage = "verify-seed-baseline";
						Require(seedReceipt.previousInkHashForTest && seedReceipt.previousPixels &&
							receipt.firstFullInkHashForTest && receipt.firstFullPixels &&
							receipt.firstFullContent.SubmittedEvidence() == Retarget::FrameResult::Presented,
							"missing authoritative environment ink");
						CheckEnvironmentInk(*seedReceipt.previousPixels, *receipt.firstFullPixels);
						return InkBaseline{*receipt.firstFullInkHashForTest, host.RuntimeSnapshot().activeCanvas.pageGuid};
					};
					boardInk = baseline(pptSeed, boardSeed);
					desktopInk = baseline(transfer(Workspace::Desktop, false), desktopSeed);
					(void)transfer(Workspace::Whiteboard, false);
					pptInk = baseline(transfer(Workspace::Presentation, false), pptSeed);
					(void)transfer(Workspace::Whiteboard, false);
					(void)transfer(Workspace::Desktop, false);
				}

				// 计时阶段复用 T0/T4 的墨迹哈希；避免持有逐笔校验用的整帧 CPU 副本。
				const auto checkTransfer = [&](Workspace destination, const InkBaseline& leaving, const InkBaseline& returning)
				{
					stage = "verify-outgoing-page";
					workspace = destination;
					Require(host.RuntimeSnapshot().activeCanvas.pageGuid == leaving.pageGuid,
						"outgoing environment page identity differs");
					const auto receipt = transfer(destination, true);
					stage = "verify-returned-ink";
					Require(receipt.previousInkHashForTest == leaving.hash, "outgoing environment ink hash differs");
					Require(receipt.firstFullInkHashForTest == returning.hash, "returned environment ink hash differs");
					Require(host.RuntimeSnapshot().activeCanvas.pageGuid == returning.pageGuid, "returned environment page identity differs");
					Require(receipt.firstFullContent.SubmittedEvidence() == Retarget::FrameResult::Presented,
						"returned environment frame lacks complete content evidence");
				};
				for (roundNumber = 1; roundNumber <= 20; ++roundNumber)
				{
					checkTransfer(Workspace::Whiteboard, desktopInk, boardInk);
					checkTransfer(Workspace::Presentation, boardInk, pptInk);
					checkTransfer(Workspace::Whiteboard, pptInk, boardInk);
					checkTransfer(Workspace::Desktop, boardInk, desktopInk);
					++result.actions;
				}
				result.SampleProcess();
			}
			catch (const std::exception& error)
			{
				const auto status = host.QueryEnvironmentSwitch();
				const auto runtime = host.RuntimeSnapshot();
				const auto fallback = host.CanvasFallbackReport();
				const auto phase = EnvironmentDiagnostics::ForwardPhase(status.step);
				std::fprintf(stderr, "%s environment_roundtrip phase=%s workspace=%s round=%u tx=%llu "
					"host_tx=%llu step=%u host_phase=%s sequence=%llu confirmation=%u rollback=%u "
					"running=%d admission_blocked=%d previous_sessions=%u retirement_pending=%d whiteboard_route=%d "
					"runtime_workspace=%s input_ready=%d page_has_content=%d whiteboard_load_pending=%d "
					"command_scene_pending=%d presentation_mode=%u last_present_succeeded=%d "
					"recovery_status=%u recovery_reason=%u last_attempt_failure=%s reason=%s\n",
					kTag, stage, EnvironmentDiagnostics::WorkspaceName(workspace), roundNumber,
					static_cast<unsigned long long>(serial), static_cast<unsigned long long>(status.id),
					static_cast<unsigned>(status.step), phase ? phase : "-", static_cast<unsigned long long>(status.sequence),
					static_cast<unsigned>(status.confirmation), static_cast<unsigned>(status.rollback), host.Running(),
					status.inputAdmissionBlocked, status.previousSessions, status.retirementPending,
					status.whiteboardRoute ? static_cast<int>(*status.whiteboardRoute) : -1,
					EnvironmentDiagnostics::WorkspaceName(runtime.workspace), runtime.presentationInputReady, runtime.currentPageHasContent,
					runtime.whiteboardLoadPending, runtime.commandScenePending, static_cast<unsigned>(runtime.presentationMode),
					runtime.lastPresentSucceeded, static_cast<unsigned>(runtime.recovery.status), static_cast<unsigned>(runtime.recovery.reason),
					fallback.lastAttemptFailure.empty() ? "-" : fallback.lastAttemptFailure.c_str(), error.what());
				throw;
			}
		}

		enum class SceneKind { WhiteboardFlip, WhiteboardPan, PptFlip, Undo, Environment };
		struct Scene
		{
			const char* name;
			SceneKind kind;
			bool enabled;
		};
		// 临时设为 true 只跑环境往返，入口仍只接受全等的单一参数。
		constexpr bool kEnvironmentRoundtripOnly = false;
		constexpr Scene kScenes[] = {
			{"whiteboard_flip", SceneKind::WhiteboardFlip, !kEnvironmentRoundtripOnly},
			{"whiteboard_pan", SceneKind::WhiteboardPan, !kEnvironmentRoundtripOnly},
			{"ppt_flip", SceneKind::PptFlip, !kEnvironmentRoundtripOnly},
			{"undo_across_clear", SceneKind::Undo, !kEnvironmentRoundtripOnly},
			{"environment_roundtrip", SceneKind::Environment, true},
		};

		constexpr auto kColumns =
			"scene,budget,width,height,driver,undo_budget_bytes,undo_budget_entries,composition_budget_bytes,composition_budget_slots,"
			"actions,pan_input_frames,pan_distance_px,"
			"undo_peak_bytes,undo_end_bytes,undo_peak_entries,undo_peak_used_slots,undo_end_pages,undo_hits,undo_misses,undo_hit_rate,"
			"composition_peak_bytes,composition_end_bytes,composition_peak_nodes,composition_peak_allocated_slots,composition_end_pages,"
			"composition_hits,composition_misses,composition_hit_rate,pending_retire_peak_bytes,"
			"cold_read_samples,cold_read_p50_ms,cold_read_p95_ms,cold_read_max_ms,"
			"cold_frame_samples,cold_frame_p50_ms,cold_frame_p95_ms,cold_frame_max_ms,"
			"pan_frame_samples,pan_frame_p50_ms,pan_frame_p95_ms,pan_frame_max_ms,"
			"environment_switch_samples,environment_switch_p50_ms,environment_switch_p95_ms,environment_switch_max_ms,"
			"vram_end_mib,working_set_peak_sampled_bytes,working_set_end_bytes,surface_end_bytes,renderer_end_bytes,overview_end_bytes,revisit_canvas_identity_reused,composition_cache_reset_on_flip,correctness";

		void WriteLookups(std::ostream& row, GpuCacheLookupCounts counts)
		{
			row << ',' << counts.hits << ',' << counts.misses << ',';
			if (const auto total = counts.hits + counts.misses)
				row << static_cast<double>(counts.hits) / static_cast<double>(total);
		}

		std::string FormatRow(const Scene& scene, const Budget* budget, int width, int height,
			Measurements& result, const char* status)
		{
			std::ostringstream row;
			row.imbue(std::locale::classic());
			row << std::fixed << std::setprecision(4)
				<< scene.name << ',' << (budget ? budget->name : "product_default") << ',' << width << ',' << height << ',';
			if (result.driver != D3D_DRIVER_TYPE_UNKNOWN) row << static_cast<unsigned>(result.driver);
			if (budget)
				row << ',' << budget->undo.byteBudget << ',' << budget->undo.maxEntries << ','
					<< budget->composition.byteBudget << ',' << budget->composition.byteBudget / kCompositionTileBytes;
			else row << ",,,,";
			row << ',' << result.actions << ',' << result.panInputFrames << ',' << result.panDistance;
			if (result.peak && result.steady)
			{
				const auto& high = *result.peak;
				const auto& end = *result.steady;
				row << ',' << high.undoBytes << ',' << end.undoBytes << ',' << high.hotEntries
					<< ',' << high.hotTiles << ',' << end.undoPages;
				WriteLookups(row, end.undoLookups);
				row << ',' << high.compositionBytes << ',' << end.compositionBytes << ',' << high.residentNodes
					<< ',' << high.compositionSlices << ',' << end.compositionPages;
				WriteLookups(row, end.compositionLookups);
			}
			else row << ",,,,,,,,,,,,,,,,";
			const auto optional = [&](const auto& value)
			{
				row << ',';
				if (value) row << *value;
			};
			optional(result.retiringBytes);
			result.coldRead.Write(row);
			result.cold.Write(row);
			result.pan.Write(row);
			result.environmentSwitch.Write(row);
			optional(result.vramMiB);
			optional(result.workingPeak);
			optional(result.workingEnd);
			optional(result.surfaceBytes);
			optional(result.rendererBytes);
			optional(result.overviewBytes);
			optional(result.revisitCanvasIdentityReused);
			optional(result.compositionCacheResetOnFlip);
			row << ',' << status;
			return row.str();
		}
	}

	int RunCacheBudgetBenchmark() noexcept
	{
		try
		{
			const auto root = CreateOutputDirectory();
			const auto csvPath = root / L"cache-budget-benchmark.csv";
			std::ofstream csv(csvPath, std::ios::binary);
			Require(csv.is_open(), "open CSV in private self-test output directory");
			std::fprintf(stderr, "%s CSV=%ls\n", kTag, csvPath.c_str());
			const auto print = [&](const std::string& line)
			{
				csv << line << "\r\n";
				csv.flush();
				Require(static_cast<bool>(csv), "write benchmark CSV row");
				std::fprintf(stderr, "%s\n", line.c_str());
			};
			print(kColumns);
			int failures = 0;
			for (const auto height : {1080, 2160})
			{
				const int width = height * 16 / 9;
				std::optional<std::vector<InkRows>> undoReference;
				const auto budgets = std::span(kBudgets);
				for (size_t i = 0; i <= budgets.size(); ++i)
				{
					const Budget* budget = i < budgets.size() ? &budgets[i] : nullptr;
					if (height == 2160 && (!budget || budget->undo.byteBudget != MiB * 64)) continue;
					for (const auto& scene : kScenes)
					{
						if (!scene.enabled || (scene.kind == SceneKind::Environment) != (budget == nullptr)) continue;
						Measurements result;
						const char* status = "PASS";
						try
						{
							if (!budget) EnvironmentRoundtrip(width, height, root, result);
							else
							{
								const bool runsUndo = scene.kind == SceneKind::Undo;
								if (runsUndo && !undoReference)
								{
									Fixture reference(width, height, true);
									Measurements unused;
									undoReference = Undo(reference, kReference, unused);
								}
								Fixture fixture(width, height, runsUndo);
								result.driver = fixture.graphics.driverType;
								result.SampleProcess();
								switch (scene.kind)
								{
								case SceneKind::WhiteboardFlip:
									ColdFlip(fixture, *budget, root, result, false);
									break;
								case SceneKind::WhiteboardPan:
									Pan(fixture, *budget, result);
									break;
								case SceneKind::PptFlip:
									ColdFlip(fixture, *budget, root, result, true);
									break;
								case SceneKind::Undo:
									Require(Undo(fixture, *budget, result) == *undoReference, "Undo differs from the large-budget reference");
									break;
								case SceneKind::Environment:
									break;
								}
							}
						}
						catch (const std::exception& error)
						{
							++failures;
							status = "FAIL";
							std::fprintf(stderr, "%s FAIL %s %s %dx%d: %s\n", kTag,
								scene.name, budget ? budget->name : "product_default", width, height, error.what());
						}
						print(FormatRow(scene, budget, width, height, result, status));
					}
				}
			}
			// S6b 单独验收，不改变前面五个场景的 CSV、预算或断言。
			CheckProductBudgetPublication();
			CheckBudgetSlotLifetime();
			CheckBudgetReclaimFrames(root);
			std::fprintf(stderr, "%s failures=%d\n", kTag, failures);
			return failures ? 1 : 0;
		}
		catch (const std::exception& error)
		{
			std::fprintf(stderr, "%s FAIL %s\n", kTag, error.what());
			return 1;
		}
		catch (...)
		{
			std::fprintf(stderr, "%s FAIL unexpected exception\n", kTag);
			return 1;
		}
	}
}

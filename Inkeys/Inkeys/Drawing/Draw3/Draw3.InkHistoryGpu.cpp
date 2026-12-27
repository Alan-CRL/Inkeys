module;

#include "../../../Launch/IdtPerformanceTimeline.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "Draw3.Performance.h"
#include "Draw3.CacheRetirement.h"
#include "Draw3.DiagnosticOutput.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <utility>
#include <vector>
#include <d3d11.h>
#include <d3d11_1.h>
#include <dxgiformat.h>
#include <windows.h>
#include <wrl/client.h>
#include "../../Log/Log.h"
#include "Draw3.EnvironmentTarget.h"

module Inkeys.Drawing.Draw3.ink_history_gpu;

import Inkeys.Drawing.Draw3.diagnostics;
import Inkeys.Drawing.Draw3.ink_document;
import Inkeys.Drawing.Draw3.ink_prediction;

namespace Inkeys::Drawing::Draw3
{
	namespace
	{
		using Microsoft::WRL::ComPtr;

		template<class Resource, class Call>
		HRESULT TraceHistoryResource(InkRenderer& renderer, ComPtr<Resource>& resource,
			PerformanceGraphicsRole role, PerformanceGraphicsSite site, Call&& call)
		{
			auto* performance = renderer.PerformanceSessionForOwner();
			const HRESULT result = PerformanceGraphicsCall(performance, PerformanceGraphicsOperation::Other,
				role, site, [&] { return renderer.PerformanceArgumentsForOwner(); }, std::forward<Call>(call));
			if (performance) performance->RegisterResource(resource.Get(), role, site, result);
			return result;
		}

		template<class Call>
		void TraceHistoryBind(InkRenderer& renderer, PerformanceGraphicsSite site, Call&& call)
		{
			PerformanceGraphicsVoid(renderer.PerformanceSessionForOwner(), PerformanceGraphicsOperation::Bind,
				PerformanceGraphicsRole::LayerTexture, site, [&] { return renderer.PerformanceArgumentsForOwner(); },
				std::forward<Call>(call));
		}

		template<class Cleanup>
		struct ScopeExit
		{
			Cleanup cleanup;

			~ScopeExit() noexcept { cleanup(); }
		};

		constexpr float kCompositionShapeType = 14.0f;
		constexpr float kApplyCachedShapeType = 15.0f;

		struct CacheGlobalConstants
		{
			float width = 0.0f;
			float height = 0.0f;
			float shapeType = 0.0f;
			uint32_t bufferOffset = 0;
			float color[4] = {};
			uint32_t operatorKind = 0;
			float padding[3] = {};
		};

		static_assert(sizeof(CacheGlobalConstants) == 48);

		struct HistoryCacheConstants
		{
			float targetRect[4] = {};
			float sourceUvRect[4] = {};
			uint32_t earlierSlice = 0;
			uint32_t laterSlice = 0;
			uint32_t sourceSlice = 0;
			uint32_t padding = 0;
		};

		static_assert(sizeof(HistoryCacheConstants) == 48);
		static_assert(sizeof(HistoryCacheConstants) % 16 == 0);

		bool IsEmptyRectLocal(const RECT& rect) noexcept
		{
			return rect.left >= rect.right || rect.top >= rect.bottom;
		}

		void UnionRectLocal(RECT& target, const RECT& addition) noexcept
		{
			if (IsEmptyRectLocal(addition)) return;
			if (IsEmptyRectLocal(target))
			{
				target = addition;
				return;
			}
			target.left = std::min(target.left, addition.left);
			target.top = std::min(target.top, addition.top);
			target.right = std::max(target.right, addition.right);
			target.bottom = std::max(target.bottom, addition.bottom);
		}

		bool ContainsTile(std::span<const SignedTileCoordinate> tiles,
			SignedTileCoordinate tile) noexcept
		{
			return std::binary_search(tiles.begin(), tiles.end(), tile);
		}

		std::optional<RECT> TileRect(SignedTileCoordinate tile,
			uint32_t tileSize, int width, int height) noexcept
		{
			if (width <= 0 || height <= 0 || tileSize == 0) return std::nullopt;
			const int64_t left64 = static_cast<int64_t>(tile.x) * tileSize;
			const int64_t top64 = static_cast<int64_t>(tile.y) * tileSize;
			const int64_t right64 = left64 + tileSize;
			const int64_t bottom64 = top64 + tileSize;
			const int64_t clippedLeft = std::max<int64_t>(0, left64);
			const int64_t clippedTop = std::max<int64_t>(0, top64);
			const int64_t clippedRight = std::min<int64_t>(width, right64);
			const int64_t clippedBottom = std::min<int64_t>(height, bottom64);
			if (clippedLeft >= clippedRight || clippedTop >= clippedBottom)
				return std::nullopt;
			return RECT{
				static_cast<LONG>(clippedLeft), static_cast<LONG>(clippedTop),
				static_cast<LONG>(clippedRight), static_cast<LONG>(clippedBottom) };
		}

		struct TileScreenMapping
		{
			float canvasLeft = 0.0f;
			float canvasTop = 0.0f;
			float canvasRight = 0.0f;
			float canvasBottom = 0.0f;
			RECT dirty = {};
			InkViewport viewport = {};

			float ScreenX(float world) const noexcept { return world - viewport.x; }
			float ScreenY(float world) const noexcept { return world - viewport.y; }

			TileScreenMapping ScreenPiece(RECT rect) const noexcept
			{
				return { viewport.x + rect.left, viewport.y + rect.top,
					viewport.x + rect.right, viewport.y + rect.bottom, rect, viewport };
			}
		};

		std::optional<TileScreenMapping> MapTileToScreen(
			SignedTileCoordinate tile, uint32_t tileSize,
			const InkViewport& viewport, int width, int height) noexcept
		{
			if (viewport.scale != 1.0f || tileSize == 0 || width <= 0 || height <= 0 ||
				!std::isfinite(viewport.x) || !std::isfinite(viewport.y)) return std::nullopt;
			const double tileLeft = static_cast<double>(tile.x) * tileSize;
			const double tileTop = static_cast<double>(tile.y) * tileSize;
			const double canvasLeft = std::max(tileLeft, static_cast<double>(viewport.x));
			const double canvasTop = std::max(tileTop, static_cast<double>(viewport.y));
			const double canvasRight = std::min(tileLeft + tileSize,
				static_cast<double>(viewport.x) + width);
			const double canvasBottom = std::min(tileTop + tileSize,
				static_cast<double>(viewport.y) + height);
			if (!(canvasLeft < canvasRight && canvasTop < canvasBottom))
				return std::nullopt;
			TileScreenMapping mapping;
			mapping.viewport = viewport;
			mapping.canvasLeft = static_cast<float>(canvasLeft);
			mapping.canvasTop = static_cast<float>(canvasTop);
			mapping.canvasRight = static_cast<float>(canvasRight);
			mapping.canvasBottom = static_cast<float>(canvasBottom);
			mapping.dirty = {
				static_cast<LONG>(std::floor(canvasLeft - viewport.x)),
				static_cast<LONG>(std::floor(canvasTop - viewport.y)),
				static_cast<LONG>(std::ceil(canvasRight - viewport.x)),
				static_cast<LONG>(std::ceil(canvasBottom - viewport.y))
			};
			mapping.dirty.left = std::clamp(mapping.dirty.left, 0L, static_cast<LONG>(width));
			mapping.dirty.top = std::clamp(mapping.dirty.top, 0L, static_cast<LONG>(height));
			mapping.dirty.right = std::clamp(mapping.dirty.right, 0L, static_cast<LONG>(width));
			mapping.dirty.bottom = std::clamp(mapping.dirty.bottom, 0L, static_cast<LONG>(height));
			return IsEmptyRectLocal(mapping.dirty)
				? std::nullopt : std::optional<TileScreenMapping>(mapping);
		}

		int64_t TileOrigin(int32_t coordinate, uint32_t tileSize) noexcept
		{
			return static_cast<int64_t>(coordinate) * tileSize;
		}

		RECT HotPreimageRasterToScreen(RECT rasterRect, const InkViewport& viewport) noexcept
		{
			// 采集与贴回都在当前 1x 设备栅格内做整数平移。
			assert(viewport.scale == 1.0f);
			OffsetRect(&rasterRect, -static_cast<LONG>(viewport.x), -static_cast<LONG>(viewport.y));
			return rasterRect;
		}

		void ReportCacheFailureOnce(const wchar_t* message) noexcept
		{
			static bool reported = false;
			if (reported) return;
			reported = true;
			// 只报一次的缓存失败：定长转 UTF-8 后非阻塞投递统一日志，不在绘制线程分配或等待。
			char text[512]{};
			const int length = message ? WideCharToMultiByte(CP_UTF8, 0, message, -1,
				text, static_cast<int>(sizeof(text)), nullptr, nullptr) : 0;
			std::size_t size = length > 1 ? static_cast<std::size_t>(length - 1) : 0;
			while (size && (text[size - 1] == '\n' || text[size - 1] == '\r')) --size;
			if (size) (void)Inkeys::Log::TryWrite(Inkeys::Log::Level::Warn, Inkeys::Log::Module::Draw3,
				std::nullopt, std::string_view(text, size));
		}
	}

	namespace { std::atomic<uint64_t> compositionRestoreCallsTotal = 0; }

	struct InkHistoryGpuCache::Impl
	{
		struct UndoPage
		{
			ComPtr<ID3D11Texture2D> texture;
			uint32_t sliceCount = 0;
			bool retiring = false;
			GpuPoolPageAllocation allocation;
		};

		struct UndoSlot
		{
			uint32_t page = 0;
			uint32_t slice = 0;
		};

		struct HotTile
		{
			UndoSlot slot = {};
			SignedTileCoordinate rasterTile = {};
			RECT validCaptureRect = {};
		};

		struct HotEntry
		{
			UndoCacheEntryId id = {};
			HistoryCanvasIdentity canvas = {};
			RenderItemId item = {};
			InkHistoryRasterKey rasterKey = {};
			InkRasterStateToken beforeState = 0;
			InkRasterStateToken afterState = 0;
			bool committed = false;
			uint64_t lastUse = 0;
			std::vector<HotTile> tiles;
		};

		struct OperatorPage
		{
			ComPtr<ID3D11Texture2D> addTexture;
			std::vector<ComPtr<ID3D11ShaderResourceView>> addSRVs;
			std::vector<ComPtr<ID3D11RenderTargetView>> addRTVs;
			ComPtr<ID3D11Texture2D> retainTexture;
			std::vector<ComPtr<ID3D11ShaderResourceView>> retainSRVs;
			std::vector<ComPtr<ID3D11RenderTargetView>> retainRTVs;
			uint32_t sliceCount = 0;
			bool retiring = false;
			// 覆盖全部 slice 的 RTV（仅叶构建暂存池使用）：一次清除整组，代替逐项清除。
			ComPtr<ID3D11RenderTargetView> addRTVAll;
			ComPtr<ID3D11RenderTargetView> retainRTVAll;
			GpuPoolPageAllocation allocation;
		};

		struct OperatorSlot
		{
			uint32_t page = 0;
			uint32_t slice = 0;
		};

		struct FullCompositionKey
		{
			HistoryCanvasIdentity canvas = {};
			InkHistoryRasterKey rasterKey = {};
			SignedTileCoordinate tile = {};
			CompositionNodeId node = {};
			uint64_t tileGeneration = 0;

			friend bool operator==(const FullCompositionKey& left,
				const FullCompositionKey& right) noexcept
			{
				return left.canvas == right.canvas && left.rasterKey == right.rasterKey &&
					left.tile == right.tile && left.node == right.node &&
					left.tileGeneration == right.tileGeneration;
			}
		};

		struct ResidentNode
		{
			FullCompositionKey key = {};
			CompositionCacheKeyId plannerKey = {};
			OperatorSlot slot = {};
			bool predicted = false;
			uint64_t lastUse = 0;
		};

		struct NodeBuildContext
		{
			const RasterCacheBounds* bounds = nullptr;
			CompositionPrebuildFrame* prediction = nullptr;
			CompositionRestoreTileStats* stats = nullptr;
			bool background = false;
			std::span<const SignedTileCoordinate> protectedTiles = {};
			bool* capacityBlocked = nullptr;
		};

		struct NodeBuildResult
		{
			bool succeeded = false;
			bool rebuilt = false;
			CompositionCacheKeyId plannerKey = {};
			OperatorSlot slot = {};
			bool identity = false;
			bool predicted = false;
		};

		struct ReplayRangeResult
		{
			bool succeeded = false;
			bool usedDirect = false;
		};

		InkRenderer* renderer = nullptr;
		ComPtr<ID3D11DeviceContext1> context1;
		UndoCachePolicy undoPolicy = {};
		CompositionCachePolicy compositionPolicy = {};
		bool undoRetiring = false, compositionRetiring = false, trimPrediction = false;
		UndoCachePlanner undoPlanner;
		CompositionCachePlanner compositionPlanner;
		// 水位由下方纹理页持有，必须比它们先构造、后析构。
		GpuPoolWatermark undoAllocation, compositionAllocation;
		GpuCacheLookupCounts undoLookups, compositionLookups;
		std::vector<UndoPage> undoPages;
		std::vector<UndoSlot> freeUndoSlots;
		std::vector<HotEntry> hotEntries;
		std::vector<OperatorPage> compositionPages;
		std::vector<OperatorSlot> freeCompositionSlots;
		std::vector<ResidentNode> residentNodes;
		CompositionRestoreTileStats* prebuildDiagnosticStats = nullptr;
		std::vector<FullCompositionKey> predictionEvictions; // 仅诊断开启后记录，按完整代次归因。
		std::array<OperatorPage, 3> scratchPages;
		OperatorLayerResources directReplayTile; // 仅在就绪恢复降级到逐项直画时按需建立。
		// 叶构建暂存池（C2a S9）：每项光栅到一片预先清成单位算子的 slice，一叶只整体清除一次。
		// 实测逐项清除 256 暂存（两次 ClearRenderTargetView）约占冷恢复 CPU 的一半。
		OperatorPage itemPool;
		bool itemPoolUnavailable = false;
		ComPtr<ID3D11Buffer> cacheConstantBuffer;
		std::vector<InkPoint> pointScratch;
		HighlighterGeometry highlighterScratch;
		// 前像常规预留仍按 FIFO；收缩只在目标页上淘汰最近最少使用的槽。
		uint64_t cacheUseClock = 0;
		uint64_t nextHotEntryId = 1;
		uint64_t nextCompositionKeyId = 1;
		bool scratchReady = false;
		bool compositionPassAvailable = false;
		// 测试专用：走提速前的叶构建与单子节点复制路径，作为逐字节 A/B 参考；不随 Reset 清除。
		bool legacyRasterReference = false;
		bool failUndoPageAllocation = false;
		size_t nodeRegistrationsUntilThrow = 0;
		bool throwBeforeUndoCapturePublish = false;
		bool throwOnOverviewDraw = false;
		uint64_t restoreCalls = 0;
		uint64_t pageTextureAllocations = 0;
		bool failCompactionCopy = false;

		// 低分辨率概览（C2a S4）：每个画布一项，当前页之外按最近使用保留到 kPageOverviewRetainedBytes。
		struct OverviewEntry
		{
			HistoryCanvasIdentity canvas = {};
			uint64_t stamp = 0;
			bool stale = true;
			bool empty = false;
			bool clipped = false;
			float scale = 0.0f;
			int64_t pixelLeft = 0; // 概览像素网格（画布坐标 × scale）中的纹理左上角
			int64_t pixelTop = 0;
			int width = 0;
			int height = 0;
			size_t drawnItems = 0;
			uint64_t lastUse = 0;
			ComPtr<ID3D11Texture2D> texture;
			ComPtr<ID3D11RenderTargetView> rtv;
			ComPtr<ID3D11ShaderResourceView> srv;
		};
		std::vector<OverviewEntry> overviews;
		OperatorLayerResources overviewScratch;
		// 概览直接应用（C2a S9）：双源混合 Result = Add + Retain × 目标，逐图元作用于概览纹理，
		// 省去逐项暂存、单层合成与局部清除（实测局部清除约占概览构建的七成）。同一笔的重叠处会多作用一次，
		// 半透明笔与橡皮边缘略深，属设计允许的概览近似；参数图形仍走暂存精确路径。
		ComPtr<ID3D11BlendState> overviewDirectBlend;
		bool overviewDirectUnavailable = false;
		int overviewScratchWidth = 0;
		int overviewScratchHeight = 0;
		uint64_t overviewUseClock = 0;

		Impl() : undoPlanner(undoPolicy), compositionPlanner(compositionPolicy) {}

		// 逐页回收也会早于设备重建，释放前结束本次资源身份。
		void RetirePage(const UndoPage& page) const noexcept
		{
			if (renderer && renderer->PerformanceSessionForOwner())
				renderer->PerformanceSessionForOwner()->RetireResource(page.texture.Get());
		}

		void RetirePage(const OperatorPage& page) const noexcept
		{
			if (auto* performance = renderer ? renderer->PerformanceSessionForOwner() : nullptr)
			{
				performance->RetireResource(page.addTexture.Get());
				performance->RetireResource(page.retainTexture.Get());
			}
		}

		void DiscardHotPreimages() noexcept
		{
			undoRetiring = false;
			hotEntries.clear();
			freeUndoSlots.clear();
			if (renderer && renderer->PerformanceSessionForOwner())
				for (const auto& page : undoPages) RetirePage(page);
			undoPages.clear();
			undoPlanner = UndoCachePlanner(undoPolicy);
		}

		void DiscardCompositionCache() noexcept
		{
			compositionRetiring = trimPrediction = false;
			residentNodes.clear();
			predictionEvictions.clear();
			freeCompositionSlots.clear();
			if (renderer && renderer->PerformanceSessionForOwner())
				for (const auto& page : compositionPages) RetirePage(page);
			compositionPages.clear();
			compositionPlanner = CompositionCachePlanner(compositionPolicy);
		}

		void DiscardPageOverviews() noexcept
		{
			// 概览 SRV/RTV 可能刚用于合成或烘焙，先让即时上下文归还引用。
			UnbindAllShaderResources();
			if (renderer && renderer->context) renderer->context->OMSetRenderTargets(0, nullptr, nullptr);
			overviews.clear();
			overviewScratch = {};
			overviewScratchWidth = overviewScratchHeight = 0;
		}

		void Reset() noexcept
		{
			DiscardPageOverviews();
			DiscardHotPreimages();
			DiscardCompositionCache();
			undoLookups = compositionLookups = {};
			if (auto* performance = renderer ? renderer->PerformanceSessionForOwner() : nullptr)
			{
				performance->RetireResource(cacheConstantBuffer.Get());
				for (const auto& page : scratchPages) RetirePage(page);
				RetirePage(itemPool);
			}
			renderer = nullptr;
			context1.Reset();
			for (OperatorPage& page : scratchPages) page = {};
			directReplayTile = {};
			itemPool = {};
			itemPoolUnavailable = false;
			cacheConstantBuffer.Reset();
			pointScratch.clear();
			highlighterScratch.primitives.clear();
			highlighterScratch.bounds = {};
			failCompactionCopy = false;
			nodeRegistrationsUntilThrow = 0;
			throwBeforeUndoCapturePublish = false;
			throwOnOverviewDraw = false;
			nextHotEntryId = 1;
			nextCompositionKeyId = 1;
			scratchReady = false;
			compositionPassAvailable = false;
			overviewDirectBlend.Reset();
			overviewDirectUnavailable = false;
		}

		bool CreateUndoPage(uint32_t sliceCount, UndoPage& page)
		{
			if (!renderer || !renderer->device || sliceCount == 0) return false;
			D3D11_TEXTURE2D_DESC description = {};
			description.Width = kUndoTileSize;
			description.Height = kUndoTileSize;
			description.MipLevels = 1;
			description.ArraySize = sliceCount;
			description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
			description.SampleDesc.Count = 1;
			description.Usage = D3D11_USAGE_DEFAULT;
			if (FAILED(TraceHistoryResource(*renderer, page.texture, PerformanceGraphicsRole::LayerTexture,
				"history_create_1", [&] { return renderer->device->CreateTexture2D(
					&description, nullptr, page.texture.ReleaseAndGetAddressOf()); }))) return false;
			++pageTextureAllocations;
			page.allocation.Record(undoAllocation, TexturePayloadBytes(page.texture.Get()));
			page.sliceCount = sliceCount;
			return true;
		}

		bool EnsureUndoSlots(size_t required)
		{
			if (undoRetiring) return CacheRetirement::PrepareFreeSlots(undoPages, freeUndoSlots) >= required;
			const size_t capacity = undoPlanner.SlotCapacity();
			size_t allocated = 0;
			for (const UndoPage& page : undoPages) allocated += page.sliceCount;
			while (freeUndoSlots.size() < required && allocated < capacity)
			{
				const size_t remaining = capacity - allocated;
				const uint32_t slices = static_cast<uint32_t>(std::min<size_t>(
					remaining, kUndoTilesPerPage));
				// 先为整页槽账留空间，发布纹理之后归还槽位无需分配。
				freeUndoSlots.reserve(allocated + slices);
				UndoPage page;
				const ScopeExit retireUnpublished{ [&] { if (page.texture) RetirePage(page); } };
				if (failUndoPageAllocation || !CreateUndoPage(slices, page)) return false;
				const auto hole = std::find_if(undoPages.begin(), undoPages.end(),
					[](const UndoPage& entry) { return entry.sliceCount == 0; });
				const auto pageIndex = static_cast<uint32_t>(hole - undoPages.begin());
				if (hole == undoPages.end()) undoPages.push_back(std::move(page));
				else *hole = std::move(page);
				for (uint32_t slice = 0; slice < slices; ++slice)
					freeUndoSlots.push_back({ pageIndex, slice });
				allocated += slices;
			}
			return freeUndoSlots.size() >= required;
		}

		void FreeHotEntrySlots(const HotEntry& entry)
		{
			for (const HotTile& tile : entry.tiles) freeUndoSlots.push_back(tile.slot);
		}

		void RemoveHotEntry(UndoCacheEntryId id)
		{
			const auto iterator = std::find_if(hotEntries.begin(), hotEntries.end(),
				[&](const HotEntry& entry) { return entry.id == id; });
			if (iterator == hotEntries.end()) return;
			FreeHotEntrySlots(*iterator);
			hotEntries.erase(iterator);
		}

		void ApplyUndoEvictions(std::span<const UndoCacheEntryId> ids)
		{
			for (UndoCacheEntryId id : ids) RemoveHotEntry(id);
		}

		void UnbindAllShaderResources()
		{
			if (!renderer || !renderer->context) return;
			ID3D11ShaderResourceView* nullResources[14] = {};
			TraceHistoryBind(*renderer, "history_vssetshaderresources_3",
				[&] { renderer->context->VSSetShaderResources(0, 14, nullResources); });
			TraceHistoryBind(*renderer, "history_pssetshaderresources_4",
				[&] { renderer->context->PSSetShaderResources(0, 14, nullResources); });
		}

		template<class Page, class Slot>
		bool ReleaseEmptyPage(std::vector<Page>& pages, std::vector<Slot>& freeSlots, bool unbindViews) noexcept
		{
			for (size_t index = 0; index < pages.size(); ++index)
			{
				auto& page = pages[index];
				if (page.sliceCount == 0 || page.retiring) continue;
				const auto onPage = [index](const Slot& slot) { return slot.page == index; };
				// pin 和未提交票据仍持有物理槽；只有整页都已归还才可释放。
				if (static_cast<size_t>(std::count_if(freeSlots.begin(), freeSlots.end(), onPage)) != page.sliceCount)
					continue;

				if (unbindViews)
				{
					UnbindAllShaderResources();
					renderer->context->OMSetRenderTargets(0, nullptr, nullptr);
				}
				std::erase_if(freeSlots, onPage);
				// sliceCount 为 0 表示空洞。保留索引，让其他页的物理地址仍然有效。
				RetirePage(page);
				page = {};
				return true;
			}
			return false;
		}

		template<class Page, class Slot, class FindMovableSlot, class CopySlot>
		HistoryCacheCompactionStep CompactOneSlot(const std::vector<Page>& pages, std::vector<Slot>& freeSlots,
			FindMovableSlot findMovableSlot, CopySlot copySlot) noexcept
		{
			size_t fewestLive = (std::numeric_limits<size_t>::max)();
			Slot* source = nullptr;
			for (size_t index = 0; index < pages.size(); ++index)
			{
				const size_t slices = pages[index].sliceCount;
				// 从总空闲槽和页容量中扣掉同一页的空闲槽，即可判断其他页能否接收整页活槽。
				if (!slices || slices > freeSlots.size()) continue;
				const auto onPage = [index](const Slot& slot) { return slot.page == index; };
				const size_t free = static_cast<size_t>(std::count_if(freeSlots.begin(), freeSlots.end(), onPage));
				assert(free <= slices);
				const size_t live = slices - free;
				if (!live || live >= fewestLive) continue;
				if (Slot* candidate = findMovableSlot(index))
				{
					source = candidate;
					fewestLive = live;
				}
			}
			if (!source) return HistoryCacheCompactionStep::NoMove;
			const auto destination = std::find_if(freeSlots.begin(), freeSlots.end(),
				[&](const Slot& slot) { return slot.page != source->page; });
			assert(destination != freeSlots.end());

			auto& context = *renderer->context.Get();
			ID3D11ShaderResourceView* nullViews[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT] = {};
			context.VSSetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, nullViews);
			context.HSSetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, nullViews);
			context.DSSetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, nullViews);
			context.GSSetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, nullViews);
			context.PSSetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, nullViews);
			context.CSSetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, nullViews);
			TraceHistoryBind(*renderer, "history_omsetrendertargets_1",
				[&] { context.OMSetRenderTargets(0, nullptr, nullptr); });
			copySlot(*source, *destination);
			if (std::exchange(failCompactionCopy, false) || FAILED(renderer->device->GetDeviceRemovedReason()))
				return HistoryCacheCompactionStep::DeviceLost;

			// 同一 immediate context 保证顺序，更新唯一的持久引用后即可归还源槽。
			std::swap(*source, *destination);
			return HistoryCacheCompactionStep::Moved;
		}

		void CopyCompactionSlice(ID3D11Texture2D* source, uint32_t sourceSlice,
			ID3D11Texture2D* destination, uint32_t destinationSlice, PerformanceGraphicsSite site) noexcept
		{
			PerformanceGraphicsVoid(renderer->PerformanceSessionForOwner(), PerformanceGraphicsOperation::Copy,
				PerformanceGraphicsRole::LayerTexture, site,
				[&] { return renderer->PerformanceArgumentsForOwner(destination, 0, 0, source); }, [&] {
					renderer->context->CopySubresourceRegion(destination, D3D11CalcSubresource(0, destinationSlice, 1),
						0, 0, 0, source, D3D11CalcSubresource(0, sourceSlice, 1), nullptr);
				});
		}

		bool CreateOperatorPage(uint32_t sliceCount, OperatorPage& page, GpuPoolWatermark* allocation = nullptr)
		{
			if (!renderer || !renderer->device || sliceCount == 0) return false;
			D3D11_TEXTURE2D_DESC description = {};
			description.Width = kCompositionTileSize;
			description.Height = kCompositionTileSize;
			description.MipLevels = 1;
			description.ArraySize = sliceCount;
			description.SampleDesc.Count = 1;
			description.Usage = D3D11_USAGE_DEFAULT;
			description.BindFlags = D3D11_BIND_RENDER_TARGET |
				D3D11_BIND_SHADER_RESOURCE;

			auto createTextureAndViews = [&](DXGI_FORMAT format,
				ComPtr<ID3D11Texture2D>& texture,
				std::vector<ComPtr<ID3D11ShaderResourceView>>& srvs,
				std::vector<ComPtr<ID3D11RenderTargetView>>& rtvs)
			{
				description.Format = format;
				if (FAILED(TraceHistoryResource(*renderer, texture, PerformanceGraphicsRole::LayerTexture,
					"history_create_3", [&] { return renderer->device->CreateTexture2D(
						&description, nullptr, texture.ReleaseAndGetAddressOf()); }))) return false;
				++pageTextureAllocations;
				srvs.resize(sliceCount);
				rtvs.resize(sliceCount);
				for (uint32_t slice = 0; slice < sliceCount; ++slice)
				{
					// 每个 SRV 只覆盖一个 slice，父节点可安全写同一 array 的其他 slice。
					D3D11_SHADER_RESOURCE_VIEW_DESC srvDescription = {};
					srvDescription.Format = format;
					srvDescription.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
					srvDescription.Texture2DArray.MostDetailedMip = 0;
					srvDescription.Texture2DArray.MipLevels = 1;
					srvDescription.Texture2DArray.FirstArraySlice = slice;
					srvDescription.Texture2DArray.ArraySize = 1;
					if (FAILED(renderer->device->CreateShaderResourceView(texture.Get(),
						&srvDescription, srvs[slice].ReleaseAndGetAddressOf()))) return false;
					D3D11_RENDER_TARGET_VIEW_DESC rtvDescription = {};
					rtvDescription.Format = format;
					rtvDescription.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
					rtvDescription.Texture2DArray.MipSlice = 0;
					rtvDescription.Texture2DArray.FirstArraySlice = slice;
					rtvDescription.Texture2DArray.ArraySize = 1;
					if (FAILED(renderer->device->CreateRenderTargetView(texture.Get(),
						&rtvDescription, rtvs[slice].ReleaseAndGetAddressOf()))) return false;
				}
				return true;
			};

			OperatorPage created;
			const ScopeExit retireUnpublished{ [&] { if (created.addTexture) RetirePage(created); } };
			if (!createTextureAndViews(DXGI_FORMAT_B8G8R8A8_UNORM,
				created.addTexture, created.addSRVs, created.addRTVs)) return false;
			if (!createTextureAndViews(DXGI_FORMAT_R16_FLOAT,
				created.retainTexture, created.retainSRVs, created.retainRTVs)) return false;
			created.sliceCount = sliceCount;
			if (allocation)
				created.allocation.Record(*allocation, TexturePayloadBytes(created.addTexture.Get()) +
					TexturePayloadBytes(created.retainTexture.Get()));
			page = std::move(created);
			return true;
		}

		bool EnsureScratch()
		{
			if (scratchReady) return true;
			for (OperatorPage& page : scratchPages)
			{
				if (!CreateOperatorPage(1, page))
				{
					for (OperatorPage& cleanup : scratchPages)
					{
						RetirePage(cleanup);
						cleanup = {};
					}
					return false;
				}
			}
			scratchReady = true;
			return true;
		}

		bool EnsureItemPool()
		{
			if (itemPool.sliceCount) return true;
			if (itemPoolUnavailable) return false;
			OperatorPage created;
			const ScopeExit retireUnpublished{ [&] { if (created.addTexture) RetirePage(created); } };
			if (!CreateOperatorPage(kCompositionLeafItemCount, created))
			{
				itemPoolUnavailable = true;
				return false;
			}
			const auto createAll = [&](ID3D11Texture2D* texture, DXGI_FORMAT format, ComPtr<ID3D11RenderTargetView>& rtv)
			{
				D3D11_RENDER_TARGET_VIEW_DESC description = {};
				description.Format = format;
				description.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
				description.Texture2DArray.MipSlice = 0;
				description.Texture2DArray.FirstArraySlice = 0;
				description.Texture2DArray.ArraySize = kCompositionLeafItemCount;
				return SUCCEEDED(renderer->device->CreateRenderTargetView(texture, &description, rtv.GetAddressOf()));
			};
			if (!createAll(created.addTexture.Get(), DXGI_FORMAT_B8G8R8A8_UNORM, created.addRTVAll) ||
				!createAll(created.retainTexture.Get(), DXGI_FORMAT_R16_FLOAT, created.retainRTVAll))
			{
				itemPoolUnavailable = true;
				return false;
			}
			itemPool = std::move(created);
			return true;
		}

		// 整组清成单位算子（Add=0, Retain=1），与逐项 ClearOperator 写入的值完全相同。
		void ClearItemPool()
		{
			UnbindAllShaderResources();
			renderer->context->OMSetRenderTargets(0, nullptr, nullptr);
			const float addClear[4] = {};
			const float retainClear[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
			PerformanceGraphicsVoid(renderer->PerformanceSessionForOwner(), PerformanceGraphicsOperation::Clear,
				PerformanceGraphicsRole::LayerTexture, "history_clear_item_pool_add",
				[&] { return renderer->PerformanceArgumentsForOwner(itemPool.addTexture.Get(), 0, 0, nullptr, itemPool.sliceCount); },
				[&] { renderer->context->ClearRenderTargetView(itemPool.addRTVAll.Get(), addClear); });
			PerformanceGraphicsVoid(renderer->PerformanceSessionForOwner(), PerformanceGraphicsOperation::Clear,
				PerformanceGraphicsRole::LayerTexture, "history_clear_item_pool_retain",
				[&] { return renderer->PerformanceArgumentsForOwner(itemPool.retainTexture.Get(), 0, 0, nullptr, itemPool.sliceCount); },
				[&] { renderer->context->ClearRenderTargetView(itemPool.retainRTVAll.Get(), retainClear); });
		}

		bool EnsureCompositionSlot()
		{
			if (compositionRetiring) return CacheRetirement::PrepareFreeSlots(compositionPages, freeCompositionSlots) != 0;
			if (!freeCompositionSlots.empty()) return true;
			const size_t capacity = compositionPlanner.SlotCapacity();
			size_t allocated = 0;
			for (const OperatorPage& page : compositionPages) allocated += page.sliceCount;
			if (allocated >= capacity) return false;
			const uint32_t slices = static_cast<uint32_t>(std::min<size_t>(
				capacity - allocated, kCompositionTilesPerPage));
			// 先为整页槽账留空间，发布纹理之后归还槽位无需分配。
			freeCompositionSlots.reserve(allocated + slices);
			OperatorPage page;
			const ScopeExit retireUnpublished{ [&] { if (page.addTexture) RetirePage(page); } };
			if (!CreateOperatorPage(slices, page, &compositionAllocation)) return false;
			const auto hole = std::find_if(compositionPages.begin(), compositionPages.end(),
				[](const OperatorPage& entry) { return entry.sliceCount == 0; });
			const auto pageIndex = static_cast<uint32_t>(hole - compositionPages.begin());
			if (hole == compositionPages.end()) compositionPages.push_back(std::move(page));
			else *hole = std::move(page);
			for (uint32_t slice = 0; slice < slices; ++slice)
				freeCompositionSlots.push_back({ pageIndex, slice });
			return true;
		}

		OperatorPage& PageFor(OperatorSlot slot)
		{
			return compositionPages[slot.page];
		}

		void ClearOperator(OperatorPage& page, uint32_t slice)
		{
			UnbindAllShaderResources();
			ID3D11RenderTargetView* targets[] = {
				page.addRTVs[slice].Get(), page.retainRTVs[slice].Get() };
			TraceHistoryBind(*renderer, "history_omsetrendertargets_5",
				[&] { renderer->context->OMSetRenderTargets(2, targets, nullptr); });
			const float addClear[4] = {};
			const float retainClear[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
			PerformanceGraphicsVoid(renderer->PerformanceSessionForOwner(), PerformanceGraphicsOperation::Clear,
				PerformanceGraphicsRole::LayerTexture, "history_clearrendertargetview_6",
				[&] { return renderer->PerformanceArgumentsForOwner(); },
				[&] { renderer->context->ClearRenderTargetView(targets[0], addClear); });
			PerformanceGraphicsVoid(renderer->PerformanceSessionForOwner(), PerformanceGraphicsOperation::Clear,
				PerformanceGraphicsRole::LayerTexture, "history_clearrendertargetview_7",
				[&] { return renderer->PerformanceArgumentsForOwner(); },
				[&] { renderer->context->ClearRenderTargetView(targets[1], retainClear); });
		}

		void CopyOperator(OperatorPage& source, uint32_t sourceSlice,
			OperatorPage& destination, uint32_t destinationSlice)
		{
			UnbindAllShaderResources();
			TraceHistoryBind(*renderer, "history_omsetrendertargets_8",
				[&] { renderer->context->OMSetRenderTargets(0, nullptr, nullptr); });
			const UINT sourceSubresource = D3D11CalcSubresource(0, sourceSlice, 1);
			const UINT destinationSubresource = D3D11CalcSubresource(
				0, destinationSlice, 1);
			PerformanceGraphicsVoid(renderer->PerformanceSessionForOwner(), PerformanceGraphicsOperation::Copy,
				PerformanceGraphicsRole::LayerTexture, "history_copysubresourceregion_9",
				[&] { return renderer->PerformanceArgumentsForOwner(destination.addTexture.Get(), 0, 0, source.addTexture.Get()); }, [&] {
					renderer->context->CopySubresourceRegion(destination.addTexture.Get(),
						destinationSubresource, 0, 0, 0, source.addTexture.Get(),
						sourceSubresource, nullptr);
				});
			PerformanceGraphicsVoid(renderer->PerformanceSessionForOwner(), PerformanceGraphicsOperation::Copy,
				PerformanceGraphicsRole::LayerTexture, "history_copysubresourceregion_10",
				[&] { return renderer->PerformanceArgumentsForOwner(destination.retainTexture.Get(), 0, 0, source.retainTexture.Get()); }, [&] {
					renderer->context->CopySubresourceRegion(destination.retainTexture.Get(),
						destinationSubresource, 0, 0, 0, source.retainTexture.Get(),
						sourceSubresource, nullptr);
				});
		}

		bool UpdatePassConstants(float shapeType, float width, float height,
			const HistoryCacheConstants& historyConstants)
		{
			D3D11_MAPPED_SUBRESOURCE mapped = {};
			if (FAILED(PerformanceGraphicsCall(renderer->PerformanceSessionForOwner(), PerformanceGraphicsOperation::Map,
				PerformanceGraphicsRole::GlobalConstants, "history_map_11", [&] {
					auto arguments = renderer->PerformanceArgumentsForOwner(renderer->globalCB.Get());
					arguments.mapType = D3D11_MAP_WRITE_DISCARD;
					return arguments;
				}, [&] { return renderer->context->Map(renderer->globalCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped); }))) return false;
			CacheGlobalConstants constants = {};
			constants.width = width;
			constants.height = height;
			constants.shapeType = shapeType;
			PerformanceGraphicsVoid(renderer->PerformanceSessionForOwner(), PerformanceGraphicsOperation::WriteConstant,
				PerformanceGraphicsRole::GlobalConstants, "history_constant_memcpy_1",
				[&] { return renderer->PerformanceArgumentsForOwner(renderer->globalCB.Get(), sizeof(constants)); },
				[&] { std::memcpy(mapped.pData, &constants, sizeof(constants)); });
			PerformanceGraphicsVoid(renderer->PerformanceSessionForOwner(), PerformanceGraphicsOperation::Unmap,
				PerformanceGraphicsRole::GlobalConstants, "history_unmap_12",
				[&] { return renderer->PerformanceArgumentsForOwner(renderer->globalCB.Get()); },
				[&] { renderer->context->Unmap(renderer->globalCB.Get(), 0); });

			if (FAILED(PerformanceGraphicsCall(renderer->PerformanceSessionForOwner(), PerformanceGraphicsOperation::Map,
				PerformanceGraphicsRole::GlobalConstants, "history_map_13", [&] {
					auto arguments = renderer->PerformanceArgumentsForOwner(cacheConstantBuffer.Get());
					arguments.mapType = D3D11_MAP_WRITE_DISCARD;
					return arguments;
				}, [&] { return renderer->context->Map(cacheConstantBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped); }))) return false;
			PerformanceGraphicsVoid(renderer->PerformanceSessionForOwner(), PerformanceGraphicsOperation::WriteConstant,
				PerformanceGraphicsRole::GlobalConstants, "history_constant_memcpy_2",
				[&] { return renderer->PerformanceArgumentsForOwner(cacheConstantBuffer.Get(), sizeof(historyConstants)); },
				[&] { std::memcpy(mapped.pData, &historyConstants, sizeof(historyConstants)); });
			PerformanceGraphicsVoid(renderer->PerformanceSessionForOwner(), PerformanceGraphicsOperation::Unmap,
				PerformanceGraphicsRole::GlobalConstants, "history_unmap_14",
				[&] { return renderer->PerformanceArgumentsForOwner(cacheConstantBuffer.Get()); },
				[&] { renderer->context->Unmap(cacheConstantBuffer.Get(), 0); });
			return true;
		}

		void BindCommonCachePass()
		{
			TraceHistoryBind(*renderer, "history_iasetinputlayout_15",
				[&] { renderer->context->IASetInputLayout(nullptr); });
			TraceHistoryBind(*renderer, "history_iasetprimitivetopology_16",
				[&] { renderer->context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); });
			TraceHistoryBind(*renderer, "history_vssetshader_17",
				[&] { renderer->context->VSSetShader(renderer->vertexShader.Get(), nullptr, 0); });
			TraceHistoryBind(*renderer, "history_pssetshader_18",
				[&] { renderer->context->PSSetShader(renderer->pixelShader.Get(), nullptr, 0); });
			ID3D11Buffer* globalBuffers[] = { renderer->globalCB.Get() };
			ID3D11Buffer* cacheBuffers[] = { cacheConstantBuffer.Get() };
			PerformanceGraphicsVoid(renderer->PerformanceSessionForOwner(), PerformanceGraphicsOperation::Bind,
				PerformanceGraphicsRole::GlobalConstants, "history_vssetconstantbuffers_19",
				[&] { return renderer->PerformanceArgumentsForOwner(globalBuffers[0], 0, 0, nullptr, 0, 1); },
				[&] { renderer->context->VSSetConstantBuffers(0, 1, globalBuffers); });
			PerformanceGraphicsVoid(renderer->PerformanceSessionForOwner(), PerformanceGraphicsOperation::Bind,
				PerformanceGraphicsRole::GlobalConstants, "history_pssetconstantbuffers_20",
				[&] { return renderer->PerformanceArgumentsForOwner(globalBuffers[0], 0, 0, nullptr, 0, 1); },
				[&] { renderer->context->PSSetConstantBuffers(0, 1, globalBuffers); });
			PerformanceGraphicsVoid(renderer->PerformanceSessionForOwner(), PerformanceGraphicsOperation::Bind,
				PerformanceGraphicsRole::GlobalConstants, "history_vssetconstantbuffers_21",
				[&] { return renderer->PerformanceArgumentsForOwner(cacheBuffers[0], 0, 0, nullptr, 2, 1); },
				[&] { renderer->context->VSSetConstantBuffers(2, 1, cacheBuffers); });
			PerformanceGraphicsVoid(renderer->PerformanceSessionForOwner(), PerformanceGraphicsOperation::Bind,
				PerformanceGraphicsRole::GlobalConstants, "history_pssetconstantbuffers_22",
				[&] { return renderer->PerformanceArgumentsForOwner(cacheBuffers[0], 0, 0, nullptr, 2, 1); },
				[&] { renderer->context->PSSetConstantBuffers(2, 1, cacheBuffers); });
			ID3D11SamplerState* samplers[] = { renderer->operatorSampler.Get() };
			TraceHistoryBind(*renderer, "history_pssetsamplers_23",
				[&] { renderer->context->PSSetSamplers(0, 1, samplers); });
			TraceHistoryBind(*renderer, "history_rssetstate_24",
				[&] { renderer->context->RSSetState(renderer->rasterState.Get()); });
		}

		void FinishCachePass()
		{
			ID3D11ShaderResourceView* nullResources[4] = {};
			TraceHistoryBind(*renderer, "history_pssetshaderresources_25",
				[&] { renderer->context->PSSetShaderResources(10, 4, nullResources); });
			ID3D11Buffer* nullBuffer[] = { nullptr };
			PerformanceGraphicsVoid(renderer->PerformanceSessionForOwner(), PerformanceGraphicsOperation::Bind,
				PerformanceGraphicsRole::GlobalConstants, "history_vssetconstantbuffers_26",
				[&] { return renderer->PerformanceArgumentsForOwner(nullBuffer[0], 0, 0, nullptr, 2, 1); },
				[&] { renderer->context->VSSetConstantBuffers(2, 1, nullBuffer); });
			PerformanceGraphicsVoid(renderer->PerformanceSessionForOwner(), PerformanceGraphicsOperation::Bind,
				PerformanceGraphicsRole::GlobalConstants, "history_pssetconstantbuffers_27",
				[&] { return renderer->PerformanceArgumentsForOwner(nullBuffer[0], 0, 0, nullptr, 2, 1); },
				[&] { renderer->context->PSSetConstantBuffers(2, 1, nullBuffer); });
		}

		void FinishHistoryOperation(int width, int height) noexcept
		{
			if (!renderer || !renderer->context) return;
			UnbindAllShaderResources();
			FinishCachePass();
			TraceHistoryBind(*renderer, "history_omsetrendertargets_28",
				[&] { renderer->context->OMSetRenderTargets(0, nullptr, nullptr); });
			TraceHistoryBind(*renderer, "history_rssetstate_29",
				[&] { renderer->context->RSSetState(renderer->rasterState.Get()); });
			if (width > 0 && height > 0)
				renderer->SetScreenSize(
					static_cast<float>(width), static_cast<float>(height));
		}

		bool ComposeOperator(OperatorPage& earlier, uint32_t earlierSlice,
			OperatorPage& later, uint32_t laterSlice,
			OperatorPage& output, uint32_t outputSlice)
		{
			HistoryCacheConstants constants = {};
			constants.targetRect[2] = static_cast<float>(kCompositionTileSize);
			constants.targetRect[3] = static_cast<float>(kCompositionTileSize);
			constants.sourceUvRect[2] = 1.0f;
			constants.sourceUvRect[3] = 1.0f;
			constants.earlierSlice = 0;
			constants.laterSlice = 0;
			if (!UpdatePassConstants(kCompositionShapeType,
				static_cast<float>(kCompositionTileSize),
				static_cast<float>(kCompositionTileSize), constants)) return false;

			UnbindAllShaderResources();
			ID3D11RenderTargetView* targets[] = {
				output.addRTVs[outputSlice].Get(), output.retainRTVs[outputSlice].Get() };
			TraceHistoryBind(*renderer, "history_omsetrendertargets_30",
				[&] { renderer->context->OMSetRenderTargets(2, targets, nullptr); });
			ID3D11ShaderResourceView* sources[] = {
				earlier.addSRVs[earlierSlice].Get(), earlier.retainSRVs[earlierSlice].Get(),
				later.addSRVs[laterSlice].Get(), later.retainSRVs[laterSlice].Get() };
			TraceHistoryBind(*renderer, "history_pssetshaderresources_31",
				[&] { renderer->context->PSSetShaderResources(10, 4, sources); });
			D3D11_VIEWPORT viewport = { 0.0f, 0.0f,
				static_cast<float>(kCompositionTileSize),
				static_cast<float>(kCompositionTileSize), 0.0f, 1.0f };
			TraceHistoryBind(*renderer, "history_rssetviewports_32",
				[&] { renderer->context->RSSetViewports(1, &viewport); });
			BindCommonCachePass();
			TraceHistoryBind(*renderer, "history_omsetblendstate_33",
				[&] { renderer->context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF); });
			PerformanceGraphicsVoid(renderer->PerformanceSessionForOwner(), PerformanceGraphicsOperation::Draw,
				PerformanceGraphicsRole::LayerTexture, "history_draw_34",
				[&] { return renderer->PerformanceArgumentsForOwner(nullptr, 0, 0, nullptr, 6, 1); },
				[&] { renderer->context->Draw(6, 0); });
			if (auto* performance = renderer->PerformanceSessionForOwner()) performance->Draw();
			FinishCachePass();
			return true;
		}

		bool ApplyOperator(OperatorPage& source, uint32_t sourceSlice,
			SignedTileCoordinate tile, const InkViewport& view,
			int width, int height, std::span<const RECT> writeRects)
		{
			const auto mapping = MapTileToScreen(tile, kCompositionTileSize, view, width, height);
			if (!mapping) return true;
			const POINT origin = renderer->L2Origin();
			if (writeRects.empty() && origin.x == 0 && origin.y == 0)
				return ApplyMappedOperator(source, sourceSlice, tile, width, height, *mapping, {});

			const auto domain = writeRects.empty() ? std::span<const RECT>(&mapping->dirty, 1) : writeRects;
			for (const RECT& rect : domain)
			{
				const auto parts = renderer->MapL2Rect(rect);
				for (size_t i = 0; i < parts.count; ++i)
				{
					const auto& part = parts.pieces[i];
					// 源 UV 始终取屏幕子矩形对应的世界像素，只有目标几何跨缝绕回。
					const auto clipped = mapping->ScreenPiece(part.screen);
					const POINT offset = { part.texture.left - part.screen.left, part.texture.top - part.screen.top };
					if (!ApplyMappedOperator(source, sourceSlice, tile, width, height, clipped, offset))
						return false;
				}
			}
			return true;
		}

		bool ApplyMappedOperator(OperatorPage& source, uint32_t sourceSlice,
			SignedTileCoordinate tile, int width, int height,
			const TileScreenMapping& mapping, POINT offset)
		{
			const int64_t originX = TileOrigin(tile.x, kCompositionTileSize);
			const int64_t originY = TileOrigin(tile.y, kCompositionTileSize);
			HistoryCacheConstants constants = {};
			constants.targetRect[0] = mapping.ScreenX(mapping.canvasLeft) + offset.x;
			constants.targetRect[1] = mapping.ScreenY(mapping.canvasTop) + offset.y;
			constants.targetRect[2] = mapping.ScreenX(mapping.canvasRight) + offset.x;
			constants.targetRect[3] = mapping.ScreenY(mapping.canvasBottom) + offset.y;
			constants.sourceUvRect[0] =
				(mapping.canvasLeft - static_cast<float>(originX)) / kCompositionTileSize;
			constants.sourceUvRect[1] =
				(mapping.canvasTop - static_cast<float>(originY)) / kCompositionTileSize;
			constants.sourceUvRect[2] =
				(mapping.canvasRight - static_cast<float>(originX)) / kCompositionTileSize;
			constants.sourceUvRect[3] =
				(mapping.canvasBottom - static_cast<float>(originY)) / kCompositionTileSize;
			constants.sourceSlice = 0;
			if (!UpdatePassConstants(kApplyCachedShapeType,
				static_cast<float>(width), static_cast<float>(height), constants)) return false;

			UnbindAllShaderResources();
			renderer->SetOMTarget(renderer->layerL2RTV.Get());
			ID3D11ShaderResourceView* sources[] = {
				source.addSRVs[sourceSlice].Get(),
				source.retainSRVs[sourceSlice].Get(), nullptr, nullptr };
			TraceHistoryBind(*renderer, "history_pssetshaderresources_35",
				[&] { renderer->context->PSSetShaderResources(10, 4, sources); });
			D3D11_VIEWPORT viewport = { 0.0f, 0.0f,
				static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f };
			TraceHistoryBind(*renderer, "history_rssetviewports_36",
				[&] { renderer->context->RSSetViewports(1, &viewport); });
			BindCommonCachePass();
			TraceHistoryBind(*renderer, "history_omsetblendstate_37",
				[&] { renderer->context->OMSetBlendState(renderer->operatorResolveBlendState.Get(), nullptr, 0xFFFFFFFF); });
			PerformanceGraphicsVoid(renderer->PerformanceSessionForOwner(), PerformanceGraphicsOperation::Draw,
				PerformanceGraphicsRole::LayerTexture, "history_draw_38",
				[&] { return renderer->PerformanceArgumentsForOwner(nullptr, 0, 0, nullptr, 6, 1); },
				[&] { renderer->context->Draw(6, 0); });
			if (auto* performance = renderer->PerformanceSessionForOwner()) performance->Draw();
			FinishCachePass();
			return true;
		}

		bool ClearL2Rects(std::span<const RECT> rects)
		{
			const POINT origin = renderer->L2Origin();
			if (origin.x == 0 && origin.y == 0) return ClearPhysicalL2Rects(rects);
			// 一块瓦片最多四段缺失域，每段最多再拆成四片，合并为一次 ClearView。
			std::array<RECT, 16> physical;
			size_t count = 0;
			for (const RECT& rect : rects)
			{
				const auto parts = renderer->MapL2Rect(rect);
				for (size_t i = 0; i < parts.count; ++i)
				{
					if (count == physical.size())
					{
						if (!ClearPhysicalL2Rects(physical)) return false;
						count = 0;
					}
					physical[count++] = parts.pieces[i].texture;
				}
			}
			return ClearPhysicalL2Rects(std::span<const RECT>(physical.data(), count));
		}

		bool ClearPhysicalL2Rects(std::span<const RECT> rects)
		{
			if (rects.empty()) return true; // ClearView 的零矩形参数会清整个视图。
			UnbindAllShaderResources();
			renderer->context->OMSetRenderTargets(0, nullptr, nullptr);
			if (context1 && renderer->SupportsClearView())
			{
				const float transparent[4] = {};
				PerformanceGraphicsVoid(renderer->PerformanceSessionForOwner(), PerformanceGraphicsOperation::Clear,
					PerformanceGraphicsRole::LayerTexture, "history_clearview_39",
					[&] { return renderer->PerformanceArgumentsForOwner(); },
					[&] { context1->ClearView(renderer->layerL2RTV.Get(), transparent, rects.data(), static_cast<UINT>(rects.size())); });
				return true;
			}
			if (!EnsureScratch()) return false;
			ClearOperator(scratchPages[0], 0);
			TraceHistoryBind(*renderer, "history_omsetrendertargets_40",
				[&] { renderer->context->OMSetRenderTargets(0, nullptr, nullptr); });
			// 条带可能长于透明暂存块的边长，按块复制且不越过条带边界。
			constexpr LONG blockSize = static_cast<LONG>(kCompositionTileSize);
			for (const RECT& rect : rects)
				for (LONG y = rect.top; y < rect.bottom; y += blockSize)
					for (LONG x = rect.left; x < rect.right; x += blockSize)
					{
						const D3D11_BOX sourceBox = { 0, 0, 0,
							static_cast<UINT>((std::min)(blockSize, rect.right - x)),
							static_cast<UINT>((std::min)(blockSize, rect.bottom - y)), 1 };
						PerformanceGraphicsVoid(renderer->PerformanceSessionForOwner(), PerformanceGraphicsOperation::Copy,
							PerformanceGraphicsRole::LayerTexture, "history_copysubresourceregion_41",
							[&] { return renderer->PerformanceArgumentsForOwner(renderer->layerL2Texture.Get(), 0, 0, scratchPages[0].addTexture.Get()); }, [&] {
								renderer->context->CopySubresourceRegion(renderer->layerL2Texture.Get(), 0, x, y, 0,
									scratchPages[0].addTexture.Get(), 0, &sourceBox);
							});
					}
			return true;
		}

		bool RasterItem(const InkCanvas& canvas, const RenderItemState& item,
			SignedTileCoordinate tile, OperatorPage& destination, uint32_t slice, bool clearFirst = true)
		{
			if (item.strokeIndex >= canvas.Strokes().size()) return false;
			if (clearFirst) ClearOperator(destination, slice);
			OperatorLayerResources targetLayer;
			targetLayer.addRTV = destination.addRTVs[slice];
			targetLayer.retainRTV = destination.retainRTVs[slice];
			const int64_t originX = TileOrigin(tile.x, kCompositionTileSize);
			const int64_t originY = TileOrigin(tile.y, kCompositionTileSize);
			const StoredStrokeRasterTarget rasterTarget = {
				&targetLayer,
				static_cast<float>(originX), static_cast<float>(originY),
				static_cast<int>(kCompositionTileSize),
				static_cast<int>(kCompositionTileSize)
			};
			return DrawStoredStroke(canvas.Strokes()[item.strokeIndex], *renderer,
				rasterTarget, pointScratch, highlighterScratch).succeeded;
		}

		bool ReplayRangeDirect(const InkCanvas& canvas,
			const CanvasRuntimeHistory& history, SignedTileCoordinate tile,
			size_t begin, size_t end, const InkViewport& view,
			int width, int height, bool* wroteL2)
		{
			const std::optional<TileScreenMapping> mapping = MapTileToScreen(
				tile, kCompositionTileSize, view, width, height);
			if (!mapping) return true;
			const std::span<const RenderItemState> items = history.Items();
			end = std::min(end, items.size());
			renderer->ClearOperatorLayer(renderer->layerL0);
			for (size_t index = std::min(begin, end); index < end; ++index)
			{
				const RenderItemState& item = items[index];
				if (!item.visible || !ContainsTile(item.compositionTiles, tile) ||
					item.strokeIndex >= canvas.Strokes().size()) continue;
				renderer->ClearOperatorLayer(renderer->layerL1);
				const StoredStrokeRasterTarget target = {
					&renderer->layerL1, view.x, view.y, width, height };
				const StoredStrokeRasterResult rasterized = DrawStoredStroke(
					canvas.Strokes()[item.strokeIndex], *renderer,
					target, pointScratch, highlighterScratch);
				if (!rasterized.succeeded || !renderer->ApplyOperatorLayers(
					renderer->layerL2RTV.Get(), renderer->layerL1,
					renderer->layerL0, mapping->dirty))
				{
					renderer->ClearOperatorLayer(renderer->layerL1);
					return false;
				}
				if (wroteL2) *wroteL2 = true;
			}
			// 借用的 L1 留着最后一项：必须退休，否则帧合成会把它再叠一次（C2a 审查第 1 条）。
			renderer->ClearOperatorLayer(renderer->layerL1);
			return true;
		}

		// 就绪恢复的最后降级路径独占一块算子暂存；没有缓存常量缓冲时也能逐项写回。
		bool ReplayReadinessTile(const CompositionRestoreRequest& request, SignedTileCoordinate tile,
			const TileScreenMapping& mapping, size_t rangeEnd, std::optional<size_t> excluded, std::span<const RECT> domain, bool* wroteL2)
		{
			if (!directReplayTile.retainSRV)
			{
				OperatorLayerResources created;
				if (!renderer->CreateOperatorLayerResources(kCompositionTileSize, kCompositionTileSize, created))
					return false;
				directReplayTile = std::move(created);
			}
			const float originX = static_cast<float>(TileOrigin(tile.x, kCompositionTileSize));
			const float originY = static_cast<float>(TileOrigin(tile.y, kCompositionTileSize));
			const LONG left = static_cast<LONG>(mapping.ScreenX(originX));
			const LONG top = static_cast<LONG>(mapping.ScreenY(originY));
			const StoredStrokeRasterTarget target = { &directReplayTile, originX, originY,
				static_cast<int>(kCompositionTileSize), static_cast<int>(kCompositionTileSize) };
			const auto items = request.history->Items();
			for (size_t index = 0; index < rangeEnd; ++index)
			{
				const auto& item = items[index];
				if (excluded == index || !ItemContributesToTile(item, tile)) continue;
				if (item.strokeIndex >= request.documentCanvas->Strokes().size()) return false;
				renderer->ClearOperatorLayer(directReplayTile);
				if (!DrawStoredStroke(request.documentCanvas->Strokes()[item.strokeIndex], *renderer,
					target, pointScratch, highlighterScratch).succeeded) return false;
				// 降级路径仍在瓦片局部采样；移动输出 viewport，把每段落在实际纹理位置。
				for (const RECT& rect : domain)
				{
					const auto parts = renderer->MapL2Rect(rect);
					for (size_t i = 0; i < parts.count; ++i)
					{
						const auto& part = parts.pieces[i];
						const RECT local = { part.screen.left - left, part.screen.top - top,
							part.screen.right - left, part.screen.bottom - top };
						const D3D11_VIEWPORT destination = {
							static_cast<float>(part.texture.left - local.left),
							static_cast<float>(part.texture.top - local.top),
							static_cast<float>(kCompositionTileSize), static_cast<float>(kCompositionTileSize), 0.0f, 1.0f };
						renderer->context->RSSetViewports(1, &destination);
						if (!renderer->ApplyOperatorLayerToPhysicalL2(directReplayTile, local)) return false;
					}
				}
				if (wroteL2) *wroteL2 = true;
			}
			return true;
		}

		ReplayRangeResult ReplayRange(const InkCanvas& canvas,
			const CanvasRuntimeHistory& history,
			SignedTileCoordinate tile, size_t begin, size_t end,
			const InkViewport& view, int width, int height, bool allowDirectReplay,
			bool* wroteL2, std::span<const RECT> writeRects)
		{
			if (!compositionPassAvailable || !EnsureScratch())
			{
				// 直接回放借用 L0/L1；调用方禁止时按失败返回。
				if (!allowDirectReplay) return {};
				return { ReplayRangeDirect(
					canvas, history, tile, begin, end,
					view, width, height, wroteL2), true };
			}
			const std::span<const RenderItemState> items = history.Items();
			end = std::min(end, items.size());
			for (size_t index = std::min(begin, end); index < end; ++index)
			{
				const RenderItemState& item = items[index];
				if (!item.visible || !ContainsTile(item.compositionTiles, tile)) continue;
				if (!RasterItem(canvas, item, tile, scratchPages[2], 0)) return {};
				if (!ApplyOperator(scratchPages[2], 0, tile,
					view, width, height, writeRects)) return {};
				if (wroteL2) *wroteL2 = true;
			}
			return { true, false };
		}

		static bool ItemContributesToTile(const RenderItemState& item,
			SignedTileCoordinate tile) noexcept
		{
			return item.visible && ContainsTile(item.compositionTiles, tile);
		}

		// 叶内没有任何可见项覆盖该瓦片时，叶算子就是恒等算子（Add=0, Retain=1）。
		static bool LeafIsIdentityForTile(const CanvasRuntimeHistory& history,
			CompositionNodeId node, SignedTileCoordinate tile) noexcept
		{
			const RenderItemRange range = history.CompositionTree().NodeItemRange(node);
			const std::span<const RenderItemState> items = history.Items();
			const size_t end = std::min(range.end, items.size());
			for (size_t index = std::min(range.begin, end); index < end; ++index)
				if (ItemContributesToTile(items[index], tile)) return false;
			return true;
		}

		// 池化有序重放（C2a S9）：区间内贡献项依次光栅到预清的暂存片（每 32 项整组清除一次）并立即应用到 L2，
		// 省掉逐项清除与父节点合成；不借用 L0/L1。暂存池不可用时退回逐项清除的 ReplayRange。
		ReplayRangeResult ReplayRangePooled(const InkCanvas& canvas,
			const CanvasRuntimeHistory& history, SignedTileCoordinate tile, size_t begin, size_t end,
			const InkViewport& view, int width, int height, bool allowDirectReplay,
			bool* wroteL2, std::span<const RECT> writeRects)
		{
			if (!compositionPassAvailable || !EnsureScratch() || !EnsureItemPool())
				return ReplayRange(canvas, history, tile, begin, end, view,
					width, height, allowDirectReplay, wroteL2, writeRects);
			const std::span<const RenderItemState> items = history.Items();
			end = std::min(end, items.size());
			uint32_t poolSlice = 0;
			for (size_t index = std::min(begin, end); index < end; ++index)
			{
				const RenderItemState& item = items[index];
				if (!ItemContributesToTile(item, tile)) continue;
				if (poolSlice == 0) ClearItemPool();
				Inkeys::Launch::Timeline::Tile("tile_replay", tile.x, tile.y, poolSlice + 1);
				if (!RasterItem(canvas, item, tile, itemPool, poolSlice, false)) return {};
				if (!ApplyOperator(itemPool, poolSlice, tile, view, width, height, writeRects)) return {};
				if (wroteL2) *wroteL2 = true;
				poolSlice = poolSlice + 1 == kCompositionLeafItemCount ? 0 : poolSlice + 1;
			}
			return { true, false };
		}

		// 提速后的叶构建，与旧路径逐字节一致：
		// - 首项直接光栅化为累积值：旧路径 Compose(恒等, X) 中 Add = X.add + X.retain*0、Retain = X.retain*1，取值不变；
		// - 末项合成直接写目标槽：同一着色器、同一输入、同一格式，省去叶末 Add/Retain 两次 Copy。
		// 每一级仍按原顺序落 BGRA8 / R16F，不改变分组与量化位置。
		bool BuildNodeByOrderedItems(const InkCanvas& canvas,
			const CanvasRuntimeHistory& history, CompositionNodeId node,
			SignedTileCoordinate tile, OperatorPage& destination, uint32_t slice)
		{
			if (legacyRasterReference)
				return BuildNodeByOrderedItemsLegacy(canvas, history, node, tile, destination, slice);
			if (!EnsureScratch()) return false;
			const RenderItemRange range = history.CompositionTree().NodeItemRange(node);
			const std::span<const RenderItemState> items = history.Items();
			const size_t end = std::min(range.end, items.size());
			size_t first = end, last = end, contributing = 0;
			for (size_t index = std::min(range.begin, end); index < end; ++index)
			{
				if (!ItemContributesToTile(items[index], tile)) continue;
				if (contributing++ == 0) first = index;
				last = index;
			}
			if (contributing == 0)
			{
				ClearOperator(destination, slice);
				return true;
			}
			if (contributing == 1)
			{
				Inkeys::Launch::Timeline::Tile("tile_single", tile.x, tile.y, contributing);
				return RasterItem(canvas, items[first], tile, destination, slice);
			}
			if (EnsureItemPool())
			{
				// 暂存池路径（C2a S9）：第 j 个贡献项光栅到预清的 slice j，再按原顺序逐级合成，
				// 每级仍落同格式中间值；与下方逐项清除的路径逐字节一致，只省掉逐项清除。
				ClearItemPool();
				// 标记发生整组清除的重叠瓦片，不引入 GPU 同步读回。
				Inkeys::Launch::Timeline::Tile("tile_pool", tile.x, tile.y, contributing);
				uint32_t poolSlice = 0;
				if (!RasterItem(canvas, items[first], tile, itemPool, poolSlice, false)) return false;
				OperatorPage* accumulatorPage = &itemPool;
				uint32_t accumulatorSlice = poolSlice;
				uint32_t scratchAccumulator = 0;
				for (size_t index = first + 1; index <= last; ++index)
				{
					const RenderItemState& item = items[index];
					if (!ItemContributesToTile(item, tile)) continue;
					++poolSlice;
					if (!RasterItem(canvas, item, tile, itemPool, poolSlice, false)) return false;
					if (index == last)
						return ComposeOperator(*accumulatorPage, accumulatorSlice,
							itemPool, poolSlice, destination, slice);
					if (!ComposeOperator(*accumulatorPage, accumulatorSlice,
						itemPool, poolSlice, scratchPages[scratchAccumulator], 0)) return false;
					accumulatorPage = &scratchPages[scratchAccumulator];
					accumulatorSlice = 0;
					scratchAccumulator = scratchAccumulator == 0 ? 1 : 0;
				}
				return false;
			}
			Inkeys::Launch::Timeline::Tile("tile_fallback", tile.x, tile.y, contributing);
			if (!RasterItem(canvas, items[first], tile, scratchPages[0], 0)) return false;
			uint32_t accumulator = 0;
			for (size_t index = first + 1; index <= last; ++index)
			{
				const RenderItemState& item = items[index];
				if (!ItemContributesToTile(item, tile)) continue;
				if (!RasterItem(canvas, item, tile, scratchPages[2], 0)) return false;
				if (index == last)
					return ComposeOperator(scratchPages[accumulator], 0,
						scratchPages[2], 0, destination, slice);
				const uint32_t nextAccumulator = accumulator == 0 ? 1 : 0;
				if (!ComposeOperator(scratchPages[accumulator], 0,
					scratchPages[2], 0, scratchPages[nextAccumulator], 0)) return false;
				accumulator = nextAccumulator;
			}
			return false;
		}

		// 提速前的叶构建（测试参考，勿改）：清累积值 → 逐项合成 → 叶末复制到目标槽。
		bool BuildNodeByOrderedItemsLegacy(const InkCanvas& canvas,
			const CanvasRuntimeHistory& history, CompositionNodeId node,
			SignedTileCoordinate tile, OperatorPage& destination, uint32_t slice)
		{
			if (!EnsureScratch()) return false;
			ClearOperator(scratchPages[0], 0);
			uint32_t accumulator = 0;
			const RenderItemRange range = history.CompositionTree().NodeItemRange(node);
			const std::span<const RenderItemState> items = history.Items();
			const size_t end = std::min(range.end, items.size());
			for (size_t index = std::min(range.begin, end); index < end; ++index)
			{
				const RenderItemState& item = items[index];
				if (!item.visible || !ContainsTile(item.compositionTiles, tile)) continue;
				if (!RasterItem(canvas, item, tile, scratchPages[2], 0)) return false;
				const uint32_t nextAccumulator = accumulator == 0 ? 1 : 0;
				if (!ComposeOperator(scratchPages[accumulator], 0,
					scratchPages[2], 0, scratchPages[nextAccumulator], 0)) return false;
				accumulator = nextAccumulator;
			}
			CopyOperator(scratchPages[accumulator], 0, destination, slice);
			return true;
		}

		ResidentNode* FindResident(const FullCompositionKey& key)
		{
			const auto iterator = std::find_if(residentNodes.begin(), residentNodes.end(),
				[&](const ResidentNode& entry) { return entry.key == key; });
			return iterator == residentNodes.end() ? nullptr : &*iterator;
		}

		void RemoveResident(CompositionCacheKeyId key)
		{
			const auto iterator = std::find_if(residentNodes.begin(), residentNodes.end(),
				[&](const ResidentNode& entry) { return entry.plannerKey == key; });
			if (iterator == residentNodes.end()) return;
			freeCompositionSlots.push_back(iterator->slot);
			residentNodes.erase(iterator);
		}

		void ApplyCompositionEvictions(
			std::span<const CompositionCacheKeyId> keys)
		{
			for (CompositionCacheKeyId key : keys) RemoveResident(key);
		}

		void UnpinNode(CompositionCacheKeyId key)
		{
			const std::vector<CompositionCacheKeyId> evicted =
				compositionPlanner.Unpin(key);
			ApplyCompositionEvictions(evicted);
		}

		size_t PredictionResidentCount() const noexcept
		{
			return static_cast<size_t>(std::count_if(residentNodes.begin(), residentNodes.end(),
				[](const ResidentNode& entry) { return entry.predicted; }));
		}

		static bool SameRaster(const FullCompositionKey& key, HistoryCanvasIdentity canvas,
			const InkHistoryRasterKey& rasterKey) noexcept
		{
			return key.canvas == canvas && key.rasterKey == rasterKey;
		}

		static bool StaleContent(const FullCompositionKey& key, HistoryCanvasIdentity canvas,
			const CanvasRuntimeHistory& history) noexcept
		{
			return key.canvas == canvas &&
				key.tileGeneration != history.CompositionTree().TileGeneration(key.node, key.tile);
		}

		bool ChooseRankedSlot(const NodeBuildContext& work, const FullCompositionKey& target,
			const CanvasRuntimeHistory& history, std::optional<CompositionCacheKeyId>& replaceKey)
		{
			const size_t capacity = compositionPlanner.SlotCapacity();
			const size_t quota = capacity / kCompositionPrebuildSlotDivisor;
			if (work.prediction && (!quota || work.prediction->attempts >= kCompositionPrebuildNodesPerFrame)) return false;
			const bool atQuota = work.prediction && PredictionResidentCount() >= quota;
			if (!atQuota && residentNodes.size() < capacity) return true;

			const auto& bounds = *work.bounds;
			const bool targetVisible = RasterTileIntersects(target.tile, kCompositionTileSize, bounds.viewport);
			const double targetDistance = RasterTileDistanceSquared(target.tile, kCompositionTileSize, bounds.viewport);
			const ResidentNode* victim = nullptr;
			int victimPriority = 0;
			double victimDistance = 0.0;
			uint64_t victimUse = 0;
			for (const ResidentNode& entry : residentNodes)
			{
				if (atQuota && !entry.predicted) continue;
				// 旧内容即使仍在可见区或前缘，也不能保护一个已无法命中的槽。
				const bool stale = StaleContent(entry.key, target.canvas, history);
				const bool sameRaster = !stale && SameRaster(entry.key, target.canvas, target.rasterKey);
				const bool visible = sameRaster && RasterTileIntersects(entry.key.tile, kCompositionTileSize, bounds.viewport);
				const bool resident = sameRaster && bounds.ContainsTile(entry.key.tile, kCompositionTileSize);
				if (sameRaster && work.background && (entry.key.tile == target.tile || visible ||
					std::find(work.protectedTiles.begin(), work.protectedTiles.end(), entry.key.tile) != work.protectedTiles.end()))
					continue;

				const int priority = stale ? -1 : visible ? 3 : resident ? (entry.predicted ? 1 : 2) : 0;
				// 其他画布或栅格的坐标不可比较，同级候选只按最近使用顺序选择。
				const double distance = sameRaster
					? RasterTileDistanceSquared(entry.key.tile, kCompositionTileSize, bounds.viewport) : 0.0;
				// 屏外预建不能挤掉更高优先级或更近的余量；停稳补建先用驻留外的槽。
				if (!targetVisible && resident &&
					((work.prediction && !entry.predicted) || distance < targetDistance)) continue;
				if (victim && (priority > victimPriority || (priority == victimPriority && distance < victimDistance)))
					continue;
				const auto use = compositionPlanner.UnpinnedLastUse(entry.plannerKey);
				if (!use || (victim && priority == victimPriority && distance == victimDistance && *use >= victimUse))
					continue;
				victim = &entry;
				victimPriority = priority;
				victimDistance = distance;
				victimUse = *use;
			}
			if (!victim) return false;
			if (work.prediction && (work.stats || prebuildDiagnosticStats)) predictionEvictions.push_back(victim->key);
			replaceKey = victim->plannerKey;
			return true;
		}

		NodeBuildResult GetOrBuildNode(const InkCanvas& canvas,
			const CanvasRuntimeHistory& history, const HistoryCanvasIdentity& canvasIdentity,
			const InkHistoryRasterKey& rasterKey, CompositionNodeId node,
			SignedTileCoordinate tile, const NodeBuildContext* work = nullptr)
		{
			if (!history.CompositionTree().NodeTouchesTile(node, tile))
				return { true, false, {}, {}, true };
			// 叶内项全部隐藏（如已撤回）时直接视为恒等，不占槽也不清除/复制。
			if (!legacyRasterReference && node.blockCount == 1 &&
				LeafIsIdentityForTile(history, node, tile))
				return { true, false, {}, {}, true };
			const FullCompositionKey fullKey = {
				canvasIdentity, rasterKey, tile, node,
				history.CompositionTree().TileGeneration(node, tile)
			};
			if (ResidentNode* resident = FindResident(fullKey))
			{
				const CompositionCacheAcquireResult acquire =
					compositionPlanner.Acquire(resident->plannerKey);
				if (acquire.status == CompositionCacheAcquireStatus::Hit)
				{
					resident->lastUse = ++cacheUseClock;
					++compositionLookups.hits;
					compositionPlanner.Pin(resident->plannerKey);
					return { true, false, resident->plannerKey, resident->slot, false, resident->predicted };
				}
			}

			++compositionLookups.misses;

			NodeBuildResult earlierChild;
			NodeBuildResult laterChild;
			const auto unpinChild = [&](const NodeBuildResult& child)
			{
				if (child.succeeded && !child.identity) UnpinNode(child.plannerKey);
			};
			const ScopeExit releaseChildren{ [&]
			{
				unpinChild(laterChild);
				unpinChild(earlierChild);
			} };
			const std::optional<std::pair<CompositionNodeId, CompositionNodeId>> children =
				history.CompositionTree().NodeChildren(node);
			if (children)
			{
				// 子节点在父节点写完前保持 pin，避免 LRU 复用仍在采样的 slice。
				earlierChild = GetOrBuildNode(canvas, history, canvasIdentity,
					rasterKey, children->first, tile, work);
				if (!earlierChild.succeeded) return {};
				laterChild = GetOrBuildNode(canvas, history, canvasIdentity,
					rasterKey, children->second, tile, work);
				if (!laterChild.succeeded) return {};
				// 单子节点借用：另一侧为恒等时父算子与该子节点逐字节相同，直接返回子节点结果。
				// 子节点仍由本次调用持有 pin，调用方按返回的子键解除；父键不入缓存，
				// 父键失效必然伴随子键失效（同一项的 generation 沿叶到根一起递增）。
				if (!legacyRasterReference)
				{
					if (earlierChild.identity) return std::exchange(laterChild, NodeBuildResult{});
					if (laterChild.identity) return std::exchange(earlierChild, NodeBuildResult{});
				}
			}

			// 叶与父节点都在实际申请槽前检查，跨帧重试可复用已完成的子树。
			std::optional<CompositionCacheKeyId> replaceKey;
			if (work && work->bounds && !ChooseRankedSlot(*work, fullKey, history, replaceKey))
			{
				if (work->capacityBlocked) *work->capacityBlocked = true;
				return {};
			}
			if (work && work->prediction) ++work->prediction->attempts;
			const CompositionCacheKeyId plannerKey = { nextCompositionKeyId++ };
			const CompositionCacheAcquireResult acquire = replaceKey
				? compositionPlanner.AcquireReplacing(plannerKey, *replaceKey) : compositionPlanner.Acquire(plannerKey);
			if (acquire.status != CompositionCacheAcquireStatus::Allocated)
			{
				if (work && work->capacityBlocked) *work->capacityBlocked = true;
				return {};
			}

			// planner 先保留逻辑槽。光栅化完成后才登记可命中的节点，异常时归还两个槽。
			bool published = false;
			std::optional<OperatorSlot> reservedSlot;
			const ScopeExit cancelBuild{ [&]
			{
				if (published) return;
				compositionPlanner.Release(plannerKey);
				if (reservedSlot) freeCompositionSlots.push_back(*reservedSlot);
			} };
			if (acquire.evictedKey) RemoveResident(*acquire.evictedKey);
			if (!EnsureCompositionSlot()) return {};
			reservedSlot = freeCompositionSlots.back();
			freeCompositionSlots.pop_back();
			const OperatorSlot slot = *reservedSlot;
			if (nodeRegistrationsUntilThrow && --nodeRegistrationsUntilThrow == 0)
				throw std::bad_alloc{};
			OperatorPage& page = PageFor(slot);
			bool built = false;
			if (children)
			{
				if (earlierChild.identity && laterChild.identity)
				{
					ClearOperator(page, slot.slice);
					built = true;
				}
				else if (earlierChild.identity)
				{
					OperatorPage& laterPage = PageFor(laterChild.slot);
					CopyOperator(laterPage, laterChild.slot.slice, page, slot.slice);
					built = true;
				}
				else if (laterChild.identity)
				{
					OperatorPage& earlierPage = PageFor(earlierChild.slot);
					CopyOperator(earlierPage, earlierChild.slot.slice, page, slot.slice);
					built = true;
				}
				else
				{
					OperatorPage& earlierPage = PageFor(earlierChild.slot);
					OperatorPage& laterPage = PageFor(laterChild.slot);
					built = ComposeOperator(earlierPage, earlierChild.slot.slice,
						laterPage, laterChild.slot.slice, page, slot.slice);
				}
			}
			else
			{
				built = BuildNodeByOrderedItems(
					canvas, history, node, tile, page, slot.slice);
			}
			if (!built) return {};
			residentNodes.push_back({ fullKey, plannerKey, slot, work && work->prediction, ++cacheUseClock });
			compositionPlanner.Pin(plannerKey);
			published = true;
			if (work && work->prediction && (work->stats || prebuildDiagnosticStats)) ++work->prediction->nodes;
			if (!predictionEvictions.empty())
			{
				// 新代已无法命中被淘汰的旧代；只把实际重建的同一完整键记入诊断。
				std::erase_if(predictionEvictions, [&](const FullCompositionKey& previous)
				{
					if (previous.canvas != fullKey.canvas || previous.rasterKey != fullKey.rasterKey ||
						previous.tile != fullKey.tile || previous.node != fullKey.node) return false;
					auto* stats = work && work->stats ? work->stats : prebuildDiagnosticStats;
					if (previous.tileGeneration == fullKey.tileGeneration && stats) ++stats->prebuildEvictRebuilds;
					return true;
				});
			}
			return { true, true, plannerKey, slot };
		}

		// 区间按历史顺序消费，父区间命中时跳过其子区间，留下的连续空档合并回放。
		std::vector<ResidentNode*> FindReplayNodes(const CompositionRestoreRequest& request,
			SignedTileCoordinate tile, size_t rangeEnd, std::optional<size_t> excludedIndex)
		{
			const auto& tree = request.history->CompositionTree();
			std::vector<ResidentNode*> hits;
			for (auto& entry : residentNodes)
			{
				const auto& key = entry.key;
				if (key.tile != tile || !SameRaster(key, request.canvas, request.rasterKey)) continue;
				const auto range = tree.NodeItemRange(key.node);
				const auto end = (std::min)(range.end, request.history->Items().size());
				// 只有完整区间可复用。屏障改变时，受影响瓦片的节点代次也会更新。
				if (range.begin >= end || end > rangeEnd ||
					(excludedIndex && range.begin <= *excludedIndex && *excludedIndex < end) ||
					key.tileGeneration != tree.TileGeneration(key.node, tile)) continue;
				hits.push_back(&entry);
			}
			std::sort(hits.begin(), hits.end(), [](const ResidentNode* lhs, const ResidentNode* rhs)
			{
				if (lhs->key.node.firstBlock != rhs->key.node.firstBlock)
					return lhs->key.node.firstBlock < rhs->key.node.firstBlock;
				return lhs->key.node.blockCount > rhs->key.node.blockCount;
			});
			return hits;
		}

		bool IsNodeResident(const CanvasRuntimeHistory& history,
			const HistoryCanvasIdentity& canvasIdentity,
			const InkHistoryRasterKey& rasterKey, CompositionNodeId node,
			SignedTileCoordinate tile)
		{
			if (!legacyRasterReference)
			{
				if (!history.CompositionTree().NodeTouchesTile(node, tile)) return true;
				if (node.blockCount == 1 && LeafIsIdentityForTile(history, node, tile)) return true;
			}
			const FullCompositionKey fullKey = {
				canvasIdentity, rasterKey, tile, node,
				history.CompositionTree().TileGeneration(node, tile)
			};
			ResidentNode* resident = FindResident(fullKey);
			if (resident && compositionPlanner.Contains(resident->plannerKey)) return true;
			if (legacyRasterReference) return false;
			// 借用节点不入缓存：两侧子节点都能直接取得时按命中统计。
			const auto children = history.CompositionTree().NodeChildren(node);
			return children &&
				IsNodeResident(history, canvasIdentity, rasterKey, children->first, tile) &&
				IsNodeResident(history, canvasIdentity, rasterKey, children->second, tile);
		}

		// —— 低分辨率概览（C2a S4）——

		// 极端坐标项的足迹只代表当时视口，不画进概览（该处保持透明，由精绘补齐）。
		static bool OverviewItemDrawable(const RenderItemState& item) noexcept
		{
			return item.visible && !item.boundsLimitedToViewport;
		}

		static uint64_t OverviewTextureBytes(int width, int height) noexcept
		{
			return static_cast<uint64_t>(width) * static_cast<uint64_t>(height) * 4u;
		}

		bool CreateOverviewTexture(int width, int height, OverviewEntry& entry)
		{
			D3D11_TEXTURE2D_DESC description = {};
			description.Width = static_cast<UINT>(width);
			description.Height = static_cast<UINT>(height);
			description.MipLevels = 1;
			description.ArraySize = 1;
			description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
			description.SampleDesc.Count = 1;
			description.Usage = D3D11_USAGE_DEFAULT;
			description.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
			ComPtr<ID3D11Texture2D> texture;
			ComPtr<ID3D11RenderTargetView> rtv;
			ComPtr<ID3D11ShaderResourceView> srv;
			if (FAILED(renderer->device->CreateTexture2D(&description, nullptr, texture.GetAddressOf())) ||
				FAILED(renderer->device->CreateRenderTargetView(texture.Get(), nullptr, rtv.GetAddressOf())) ||
				FAILED(renderer->device->CreateShaderResourceView(texture.Get(), nullptr, srv.GetAddressOf())))
				return false;
			entry.texture = std::move(texture);
			entry.rtv = std::move(rtv);
			entry.srv = std::move(srv);
			entry.width = width;
			entry.height = height;
			return true;
		}

		// 暂存算子层与概览同尺寸：单层合成着色器按 uv 采样，尺寸必须一致。
		bool EnsureOverviewScratch(int width, int height)
		{
			if (overviewScratch.addTexture && overviewScratchWidth == width &&
				overviewScratchHeight == height) return true;
			overviewScratch = {};
			overviewScratchWidth = overviewScratchHeight = 0;
			D3D11_TEXTURE2D_DESC description = {};
			description.Width = static_cast<UINT>(width);
			description.Height = static_cast<UINT>(height);
			description.MipLevels = 1;
			description.ArraySize = 1;
			description.SampleDesc.Count = 1;
			description.Usage = D3D11_USAGE_DEFAULT;
			description.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
			OperatorLayerResources created;
			description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
			if (FAILED(renderer->device->CreateTexture2D(&description, nullptr, created.addTexture.GetAddressOf())) ||
				FAILED(renderer->device->CreateRenderTargetView(created.addTexture.Get(), nullptr, created.addRTV.GetAddressOf())) ||
				FAILED(renderer->device->CreateShaderResourceView(created.addTexture.Get(), nullptr, created.addSRV.GetAddressOf())))
				return false;
			description.Format = DXGI_FORMAT_R16_FLOAT;
			if (FAILED(renderer->device->CreateTexture2D(&description, nullptr, created.retainTexture.GetAddressOf())) ||
				FAILED(renderer->device->CreateRenderTargetView(created.retainTexture.Get(), nullptr, created.retainRTV.GetAddressOf())) ||
				FAILED(renderer->device->CreateShaderResourceView(created.retainTexture.Get(), nullptr, created.retainSRV.GetAddressOf())))
				return false;
			overviewScratch = std::move(created);
			overviewScratchWidth = width;
			overviewScratchHeight = height;
			return true;
		}

		// 把暂存层恢复为单位算子（Add=0，Retain=1）；rect 为空时整层清除。局部清除依赖 ClearView。
		void ClearOverviewScratch(const RECT* rect)
		{
			const float addClear[4] = {};
			const float retainClear[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
			UnbindAllShaderResources();
			renderer->context->OMSetRenderTargets(0, nullptr, nullptr);
			if (rect && context1)
			{
				const D3D11_RECT clearRect = { rect->left, rect->top, rect->right, rect->bottom };
				context1->ClearView(overviewScratch.addRTV.Get(), addClear, &clearRect, 1);
				context1->ClearView(overviewScratch.retainRTV.Get(), retainClear, &clearRect, 1);
				return;
			}
			renderer->context->ClearRenderTargetView(overviewScratch.addRTV.Get(), addClear);
			renderer->context->ClearRenderTargetView(overviewScratch.retainRTV.Get(), retainClear);
		}

		OverviewEntry& OverviewFor(const HistoryCanvasIdentity& canvas)
		{
			const auto found = std::find_if(overviews.begin(), overviews.end(),
				[&](const OverviewEntry& entry) { return entry.canvas == canvas; });
			if (found != overviews.end()) return *found;
			OverviewEntry created;
			created.canvas = canvas;
			overviews.push_back(std::move(created));
			return overviews.back();
		}

		// 当前画布之外按最近使用保留，超出额度即释放最久未用的概览。
		void TrimOverviews(const HistoryCanvasIdentity& keep)
		{
			while (true)
			{
				uint64_t bytes = 0;
				auto oldest = overviews.end();
				for (auto iterator = overviews.begin(); iterator != overviews.end(); ++iterator)
				{
					if (iterator->canvas == keep || !iterator->texture) continue;
					bytes += OverviewTextureBytes(iterator->width, iterator->height);
					if (oldest == overviews.end() || iterator->lastUse < oldest->lastUse) oldest = iterator;
				}
				if (bytes <= kPageOverviewRetainedBytes || oldest == overviews.end()) return;
				overviews.erase(oldest);
			}
		}

		static PageOverviewView OverviewView(const OverviewEntry& entry, bool rebuilt) noexcept
		{
			PageOverviewView view;
			view.built = !entry.stale;
			view.available = view.built && !entry.empty && entry.srv;
			view.rebuilt = rebuilt;
			view.clipped = entry.clipped;
			view.scale = entry.scale;
			if (entry.scale > 0.0f)
			{
				view.originX = static_cast<double>(entry.pixelLeft) / entry.scale;
				view.originY = static_cast<double>(entry.pixelTop) / entry.scale;
			}
			view.width = entry.width;
			view.height = entry.height;
			view.drawnItems = entry.drawnItems;
			view.srv = view.available ? entry.srv.Get() : nullptr;
			return view;
		}

		// 项在概览像素中的写域：足迹外扩 2 像素（缩小后的抗锯齿与 0.5 像素半径下限），裁到纹理范围。
		static RECT OverviewItemRect(const RenderItemState& item, const OverviewEntry& entry) noexcept
		{
			const double scale = entry.scale;
			const auto edge = [](double value, int64_t origin, int limit)
			{
				return static_cast<LONG>(std::clamp(value - static_cast<double>(origin), 0.0, static_cast<double>(limit)));
			};
			return {
				edge(std::floor(item.pixelBounds.left * scale) - 2.0, entry.pixelLeft, entry.width),
				edge(std::floor(item.pixelBounds.top * scale) - 2.0, entry.pixelTop, entry.height),
				edge(std::ceil(item.pixelBounds.right * scale) + 2.0, entry.pixelLeft, entry.width),
				edge(std::ceil(item.pixelBounds.bottom * scale) + 2.0, entry.pixelTop, entry.height) };
		}

		// 逐项：按比例画进同尺寸暂存算子层 → 单层合成到概览（Result = Add + Retain × 概览）→ 写域恢复为单位算子。
		// 与精绘使用同一套笔画/橡皮/荧光笔/图形着色器，橡皮的笔内 MIN 合并也由原有混合状态保证。
		bool EnsureOverviewDirectBlend()
		{
			if (overviewDirectBlend) return true;
			if (overviewDirectUnavailable) return false;
			D3D11_BLEND_DESC description = {};
			description.RenderTarget[0].BlendEnable = TRUE;
			description.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
			description.RenderTarget[0].DestBlend = D3D11_BLEND_SRC1_COLOR;
			description.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
			description.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
			description.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_SRC1_ALPHA;
			description.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
			description.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
			if (FAILED(renderer->device->CreateBlendState(&description, overviewDirectBlend.GetAddressOf())))
			{
				overviewDirectUnavailable = true;
				return false;
			}
			return true;
		}

		// 精确路径需要与概览同尺寸的暂存层；新建时整层清成单位算子（之后每项用完都恢复为单位）。
		bool PrepareOverviewScratch(const OverviewEntry& entry)
		{
			const bool fresh = !overviewScratch.addTexture || overviewScratchWidth != entry.width ||
				overviewScratchHeight != entry.height;
			if (!EnsureOverviewScratch(entry.width, entry.height)) return false;
			if (fresh) ClearOverviewScratch(nullptr);
			return true;
		}

		bool DrawOverviewItem(const InkCanvas& canvas, const RenderItemState& item, OverviewEntry& entry)
		{
			if (item.strokeIndex >= canvas.Strokes().size()) return false;
			RECT rect = OverviewItemRect(item, entry);
			if (IsEmptyRectLocal(rect)) return true;
			const InkStroke& stroke = canvas.Strokes()[item.strokeIndex];
			if (stroke.Style().inkType != StoredInkType::Shape && EnsureOverviewDirectBlend())
			{
				OperatorLayerResources direct;
				direct.addRTV = entry.rtv;
				const StoredStrokeRasterTarget directTarget = {
					&direct,
					static_cast<float>(static_cast<double>(entry.pixelLeft) / entry.scale),
					static_cast<float>(static_cast<double>(entry.pixelTop) / entry.scale),
					entry.width, entry.height, entry.scale, true };
				UnbindAllShaderResources();
				auto* previousBlend = renderer->SetOperatorBlendOverride(overviewDirectBlend.Get());
				// 概览光栅抛异常后，精绘仍须使用原来的混合状态。
				const ScopeExit restoreBlend{ [&] { renderer->SetOperatorBlendOverride(previousBlend); } };
				if (std::exchange(throwOnOverviewDraw, false)) throw std::bad_alloc{};
				const StoredStrokeRasterResult drawn = DrawStoredStroke(
					stroke, *renderer, directTarget, pointScratch, highlighterScratch);
				if (!drawn.succeeded) return false;
				++entry.drawnItems;
				return true;
			}
			if (!PrepareOverviewScratch(entry)) return false;
			const StoredStrokeRasterTarget target = {
				&overviewScratch,
				static_cast<float>(static_cast<double>(entry.pixelLeft) / entry.scale),
				static_cast<float>(static_cast<double>(entry.pixelTop) / entry.scale),
				entry.width, entry.height, entry.scale };
			const StoredStrokeRasterResult drawn = DrawStoredStroke(
				canvas.Strokes()[item.strokeIndex], *renderer, target, pointScratch, highlighterScratch);
			if (!drawn.succeeded) return false;
			UnionRectLocal(rect, drawn.dirty);
			if (!renderer->ApplyOperatorLayer(entry.rtv.Get(), overviewScratch, rect)) return false;
			ClearOverviewScratch(&rect);
			++entry.drawnItems;
			return true;
		}

		bool BuildOverview(const PageOverviewRequest& request, OverviewEntry& entry)
		{
			entry.stale = true;
			entry.drawnItems = 0;
			entry.clipped = false;
			const std::span<const RenderItemState> items = request.history->Items();
			double left = 0.0, top = 0.0, right = 0.0, bottom = 0.0;
			bool any = false;
			for (const RenderItemState& item : items)
			{
				if (!OverviewItemDrawable(item)) continue;
				const InkPixelBounds& bounds = item.pixelBounds;
				if (!any)
				{
					left = bounds.left; top = bounds.top; right = bounds.right; bottom = bounds.bottom;
					any = true;
					continue;
				}
				left = std::min<double>(left, bounds.left);
				top = std::min<double>(top, bounds.top);
				right = std::max<double>(right, bounds.right);
				bottom = std::max<double>(bottom, bounds.bottom);
			}
			entry.stamp = request.history->ContentStamp();
			if (!any)
			{
				// 空页：结果可信但没有可显示的纹理。
				entry.empty = true;
				entry.texture.Reset(); entry.rtv.Reset(); entry.srv.Reset();
				entry.width = entry.height = 0;
				entry.stale = false;
				return true;
			}
			entry.empty = false;
			// 比例从 1/8 起逐档减半，直到最长边与面积都在上限内，最小 1/256。
			float scale = kPageOverviewInitialScale;
			const auto fits = [&](float candidate)
			{
				const double width = (right - left) * candidate, height = (bottom - top) * candidate;
				return width <= kPageOverviewMaxEdge && height <= kPageOverviewMaxEdge &&
					width * height <= static_cast<double>(kPageOverviewMaxArea);
			};
			while (!fits(scale) && scale > kPageOverviewMinimumScale) scale *= 0.5f;
			int64_t pixelLeft = static_cast<int64_t>(std::floor(left * scale));
			int64_t pixelTop = static_cast<int64_t>(std::floor(top * scale));
			int64_t pixelRight = static_cast<int64_t>(std::ceil(right * scale));
			int64_t pixelBottom = static_cast<int64_t>(std::ceil(bottom * scale));
			int64_t width = (std::max<int64_t>)(1, pixelRight - pixelLeft);
			int64_t height = (std::max<int64_t>)(1, pixelBottom - pixelTop);
			if (width > kPageOverviewMaxEdge || height > kPageOverviewMaxEdge ||
				width * height > kPageOverviewMaxArea)
			{
				// 最小比例仍放不下：以焦点为中心截取能放下的范围，其余区域不显示占位。
				entry.clipped = true;
				width = (std::min<int64_t>)(width, kPageOverviewMaxEdge);
				height = (std::min<int64_t>)(height, (std::min<int64_t>)(kPageOverviewMaxEdge, kPageOverviewMaxArea / width));
				const auto centered = [](int64_t focus, int64_t size, int64_t first, int64_t last)
				{
					return std::clamp(focus - size / 2, first, (std::max)(first, last - size));
				};
				pixelLeft = centered(static_cast<int64_t>(std::floor(request.focusX * scale)), width, pixelLeft, pixelRight);
				pixelTop = centered(static_cast<int64_t>(std::floor(request.focusY * scale)), height, pixelTop, pixelBottom);
			}
			entry.scale = scale;
			entry.pixelLeft = pixelLeft;
			entry.pixelTop = pixelTop;
			// 直接应用路径不依赖 ClearView；只有参数图形的精确路径在没有 ClearView 时退回整层复位。
			if ((entry.width != width || entry.height != height || !entry.texture) &&
				!CreateOverviewTexture(static_cast<int>(width), static_cast<int>(height), entry)) return false;
			const float transparent[4] = {};
			UnbindAllShaderResources();
			renderer->context->OMSetRenderTargets(0, nullptr, nullptr);
			renderer->context->ClearRenderTargetView(entry.rtv.Get(), transparent);
			// 暂存层只在出现参数图形时按需创建；已存在时整层复位，防止上次失败留下残值。
			if (overviewScratch.addTexture && overviewScratchWidth == entry.width && overviewScratchHeight == entry.height)
				ClearOverviewScratch(nullptr);
			for (const RenderItemState& item : items)
			{
				if (!OverviewItemDrawable(item)) continue;
				if (!DrawOverviewItem(*request.documentCanvas, item, entry)) return false;
			}
			entry.stale = false;
			return true;
		}
	};

	HotPreimageCapturePlan PlanHotPreimageCapture(
		std::span<const SignedTileCoordinate> worldTiles,
		const InkViewport& viewport, int canvasWidth, int canvasHeight)
	{
		HotPreimageCapturePlan plan{ viewport, canvasWidth, canvasHeight };
		const auto rasterViewport = IntegerRasterViewport(viewport, canvasWidth, canvasHeight);
		if (!rasterViewport) return plan;

		// 1x 时世界足迹瓦片和设备栅格瓦片一一对应；有效域只包含窗口内的像素。
		for (SignedTileCoordinate rasterTile : worldTiles)
		{
			const int64_t tileLeft = TileOrigin(rasterTile.x, kUndoTileSize);
			const int64_t tileTop = TileOrigin(rasterTile.y, kUndoTileSize);
			const int64_t left = (std::max<int64_t>)(tileLeft, rasterViewport->left);
			const int64_t top = (std::max<int64_t>)(tileTop, rasterViewport->top);
			const int64_t right = (std::min<int64_t>)(tileLeft + kUndoTileSize, rasterViewport->right);
			const int64_t bottom = (std::min<int64_t>)(tileTop + kUndoTileSize, rasterViewport->bottom);
			if (left >= right || top >= bottom) continue;
			plan.tiles.push_back({ rasterTile, { static_cast<LONG>(left), static_cast<LONG>(top),
				static_cast<LONG>(right), static_cast<LONG>(bottom) } });
		}
		std::sort(plan.tiles.begin(), plan.tiles.end(), [](const auto& a, const auto& b)
			{ return a.rasterTile < b.rasterTile; });
		plan.tiles.erase(std::unique(plan.tiles.begin(), plan.tiles.end(), [](const auto& a, const auto& b)
			{ return a.rasterTile == b.rasterTile; }), plan.tiles.end());
		return plan;
	}

	InkHistoryGpuCache::InkHistoryGpuCache() : impl_(std::make_unique<Impl>()) {}
	InkHistoryGpuCache::~InkHistoryGpuCache() = default;
	InkHistoryGpuCache::InkHistoryGpuCache(InkHistoryGpuCache&&) noexcept = default;
	InkHistoryGpuCache& InkHistoryGpuCache::operator=(InkHistoryGpuCache&&) noexcept = default;

	bool InkHistoryGpuCache::Initialize(InkRenderer& renderer,
		UndoCachePolicy undoPolicy, CompositionCachePolicy compositionPolicy)
	{
		if (!impl_) impl_ = std::make_unique<Impl>();
		impl_->Reset();
		if (!renderer.device || !renderer.context || !renderer.layerL2Texture ||
			!renderer.layerL2RTV) return false;
		impl_->renderer = &renderer;
		renderer.context.As(&impl_->context1);
		impl_->undoPolicy = undoPolicy;
		impl_->compositionPolicy = compositionPolicy;
		impl_->undoPlanner = UndoCachePlanner(undoPolicy);
		impl_->compositionPlanner = CompositionCachePlanner(compositionPolicy);

		D3D11_BUFFER_DESC description = {};
		description.ByteWidth = sizeof(HistoryCacheConstants);
		description.Usage = D3D11_USAGE_DYNAMIC;
		description.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		description.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		impl_->compositionPassAvailable = SUCCEEDED(TraceHistoryResource(renderer, impl_->cacheConstantBuffer,
			PerformanceGraphicsRole::GlobalConstants, "history_create_4", [&] { return renderer.device->CreateBuffer(
				&description, nullptr, impl_->cacheConstantBuffer.ReleaseAndGetAddressOf()); }));
		if (!impl_->compositionPassAvailable)
			ReportCacheFailureOnce(
				L"[InkHistory] composition cache constants unavailable; hot undo remains enabled.\n");
		return true;
	}

	void InkHistoryGpuCache::Release() noexcept
	{
		if (impl_) impl_->Reset();
	}

	void InkHistoryGpuCache::SetUndoPolicy(UndoCachePolicy policy)
	{
		if (!impl_) return;
		impl_->undoPolicy = policy;
		impl_->undoPlanner.SetTarget(policy);
		impl_->undoRetiring = CacheRetirement::MarkPages(impl_->undoPages,
			policy.maxEntries ? impl_->undoPlanner.SlotCapacity() : 0);
	}

	void InkHistoryGpuCache::SetCompositionPolicy(CompositionCachePolicy policy)
	{
		if (!impl_) return;
		impl_->compositionPolicy = policy;
		impl_->compositionPlanner.SetTarget(policy);
		impl_->predictionEvictions.clear();
		const auto capacity = impl_->compositionPlanner.SlotCapacity();
		impl_->compositionRetiring = CacheRetirement::MarkPages(impl_->compositionPages, capacity);
		impl_->trimPrediction = impl_->PredictionResidentCount() > capacity / kCompositionPrebuildSlotDivisor;
	}

	namespace
	{
		void ReportCacheBudget(bool reclaimed, uint64_t generation, const InkHistoryGpuResidency& held,
			uint64_t steps, double elapsedMs)
		{
			DiagnosticOutput::Line line;
			line << "[Draw3Diag][cache-budget] phase=" << (reclaimed ? "reclaimed" : "applied") << " generation=" << generation
				<< " undoTarget=" << held.undoTargetBytes << " undoRetiring=" << held.undoRetiringBytes << " undoHeld=" << held.undoBytes
				<< " compositionTarget=" << held.compositionTargetBytes << " compositionRetiring=" << held.compositionRetiringBytes
				<< " compositionHeld=" << held.compositionBytes;
			if (reclaimed) line << " steps=" << steps << " elapsedMs=" << elapsedMs;
			line << std::endl;
		}
	}

	void CacheBudgetDiagnostics::Applied(const InkHistoryGpuCache& cache, uint64_t generation)
	{
		// 改档覆盖上一次尚未完成的回收，只为当前代次计步和计时。
		generation_ = generation;
		steps_ = 0;
		pending_ = cache.NeedsBudgetReclaim();
		startedMs_ = pending_ ? GetQpcTimeMilliseconds() : 0;
		ReportCacheBudget(false, generation_, cache.Residency(), 0, 0);
	}

	bool CacheBudgetDiagnostics::AfterStep(const InkHistoryGpuCache& cache, bool progressed)
	{
		if (!pending_) return false;
		if (progressed) ++steps_;
		if (cache.NeedsBudgetReclaim()) return false;
		const auto held = cache.Residency();
		if (held.undoRetiringBytes || held.compositionRetiringBytes ||
			held.undoBytes > held.undoTargetBytes || held.compositionBytes > held.compositionTargetBytes) return false;
		pending_ = false;
		ReportCacheBudget(true, generation_, held, steps_, GetQpcTimeMilliseconds() - startedMs_);
		return true;
	}

	bool InkHistoryGpuCache::NeedsBudgetReclaim() const noexcept
	{
		return impl_ && (impl_->undoRetiring || impl_->compositionRetiring || impl_->trimPrediction ||
			impl_->hotEntries.size() > impl_->undoPolicy.maxEntries);
	}

	bool InkHistoryGpuCache::ReclaimOneBudgetSlot() noexcept
	{
		if (!NeedsBudgetReclaim()) return false;
		auto& c = *impl_;
		// 顶层切片不跨前像提交和合成借用；被推迟时等待下一帧或当前事务结束。
		const bool borrowed = c.compositionPlanner.PinnedCount() != 0 || std::any_of(c.hotEntries.begin(), c.hotEntries.end(),
			[](const Impl::HotEntry& entry) { return !entry.committed; });
		auto unbind = [&] {
			c.UnbindAllShaderResources();
			TraceHistoryBind(*c.renderer, "history_omsetrendertargets_42",
				[&] { c.renderer->context->OMSetRenderTargets(0, nullptr, nullptr); });
		};
		auto hot = c.hotEntries.end();
		size_t tileIndex = 0;
		auto evictHot = [&] {
			if (!hot->tiles.empty())
			{
				c.undoPlanner.ReleaseTiles(hot->id, 1);
				hot->tiles[tileIndex] = hot->tiles.back();
				hot->tiles.pop_back();
			}
			if (hot->tiles.empty())
			{
				c.undoPlanner.Consume(hot->id);
				c.hotEntries.erase(hot);
			}
		};
		if (c.hotEntries.size() > c.undoPolicy.maxEntries)
		{
			if (borrowed) return false;
			hot = std::min_element(c.hotEntries.begin(), c.hotEntries.end(),
				[](const auto& a, const auto& b) { return a.lastUse < b.lastUse; });
			if (!hot->tiles.empty()) c.freeUndoSlots.push_back(hot->tiles.front().slot);
			evictHot();
			return true;
		}
		if (c.undoRetiring)
			return CacheRetirement::Advance(c.undoPages, c.freeUndoSlots, c.undoRetiring,
				c.undoPolicy.maxEntries ? c.undoPlanner.SlotCapacity() : 0, borrowed,
				[&](size_t index, bool migrating) -> Impl::UndoSlot* {
					for (auto entry = c.hotEntries.begin(); entry != c.hotEntries.end(); ++entry)
					{
						if (hot != c.hotEntries.end() && (migrating ? hot->lastUse >= entry->lastUse : hot->lastUse <= entry->lastUse)) continue;
						const auto tile = std::find_if(entry->tiles.begin(), entry->tiles.end(),
							[&](const auto& t) { return t.slot.page == index; });
						if (tile == entry->tiles.end()) continue;
						hot = entry;
						tileIndex = static_cast<size_t>(tile - entry->tiles.begin());
					}
					if (hot == c.hotEntries.end()) c.RetirePage(c.undoPages[index]);
					return hot == c.hotEntries.end() ? nullptr : &hot->tiles[tileIndex].slot;
				}, [&](Impl::UndoSlot from, Impl::UndoSlot to) {
					c.CopyCompactionSlice(c.undoPages[from.page].texture.Get(), from.slice,
						c.undoPages[to.page].texture.Get(), to.slice, "history_copysubresourceregion_2");
				}, evictHot, unbind);

		auto victim = c.residentNodes.end();
		auto selectMatching = [&](bool newest, auto matches) {
			for (auto node = c.residentNodes.begin(); node != c.residentNodes.end(); ++node)
				if (matches(*node) && (victim == c.residentNodes.end() ||
					(newest ? node->lastUse > victim->lastUse : node->lastUse < victim->lastUse))) victim = node;
		};
		auto evictNode = [&] {
			c.compositionPlanner.Release(victim->plannerKey);
			c.residentNodes.erase(victim);
		};
		const auto capacity = c.compositionPlanner.SlotCapacity();
		if (c.trimPrediction)
		{
			if (borrowed) return false;
			if (c.PredictionResidentCount() > capacity / kCompositionPrebuildSlotDivisor)
			{
				selectMatching(false, [](const auto& node) { return node.predicted; });
				c.freeCompositionSlots.push_back(victim->slot);
				evictNode();
				return true;
			}
			c.trimPrediction = false;
		}
		return CacheRetirement::Advance(c.compositionPages, c.freeCompositionSlots, c.compositionRetiring, capacity,
			borrowed, [&](size_t index, bool migrating) -> Impl::OperatorSlot* {
				selectMatching(migrating, [&](const auto& node) { return node.slot.page == index; });
				if (victim == c.residentNodes.end()) c.RetirePage(c.compositionPages[index]);
				return victim == c.residentNodes.end() ? nullptr : &victim->slot;
			}, [&](Impl::OperatorSlot from, Impl::OperatorSlot to) {
				unbind();
				const auto& source = c.PageFor(from);
				const auto& target = c.PageFor(to);
				c.CopyCompactionSlice(source.addTexture.Get(), from.slice, target.addTexture.Get(), to.slice, "history_copysubresourceregion_43");
				c.CopyCompactionSlice(source.retainTexture.Get(), from.slice, target.retainTexture.Get(), to.slice, "history_copysubresourceregion_44");
			}, evictNode, unbind);
	}

	HotPreimageCaptureResult InkHistoryGpuCache::CapturePreimage(
		const HotPreimageCaptureRequest& request)
	{
		HotPreimageCaptureResult result;
		const auto& plan = request.plan;
		if (!impl_ || !impl_->renderer || !request.item.IsValid() ||
			request.canvas.pageGuid.IsZero() || request.canvas.device != request.rasterKey.device ||
			request.beforeState == 0 || request.afterState == 0 ||
			request.beforeState == request.afterState || plan.tiles.empty() ||
			request.rasterKey.scale != plan.viewport.scale ||
			!IntegerRasterViewport(plan.viewport, plan.canvasWidth, plan.canvasHeight))
		{
			result.status = HotPreimageCaptureStatus::InvalidRequest;
			return result;
		}

		auto& renderer = *impl_->renderer;
		if (!request.preserveRingLayout && !renderer.NormalizeL2())
		{
			// 暂存失败时底图刚被清零，不能把透明像素记录成已就绪的前像。
			result.status = HotPreimageCaptureStatus::ResourceFailure;
			return result;
		}
		// 缩容期间避免一次新写入触发整批 FIFO 淘汰，未命中走既有冷恢复路径。
		const auto capacity = impl_->undoPlanner.SlotCapacity();
		const auto used = impl_->undoPlanner.UsedSlotCount();
		if (used > capacity || impl_->hotEntries.size() > impl_->undoPolicy.maxEntries ||
			(impl_->undoRetiring && (plan.tiles.size() > capacity - used || impl_->hotEntries.size() >= impl_->undoPolicy.maxEntries)))
		{
			result.status = HotPreimageCaptureStatus::ResourceFailure;
			return result;
		}
		const UndoCacheEntryId entryId = { impl_->nextHotEntryId++ };
		const UndoCacheReservation reservation = impl_->undoPlanner.Reserve(
			entryId, plan.tiles.size());
		if (reservation.status == UndoCacheReservationStatus::Disabled)
		{
			result.status = HotPreimageCaptureStatus::Disabled;
			return result;
		}
		if (reservation.status == UndoCacheReservationStatus::EntryTooLarge)
		{
			result.status = HotPreimageCaptureStatus::EntryTooLarge;
			return result;
		}
		if (reservation.status != UndoCacheReservationStatus::Reserved)
		{
			result.status = HotPreimageCaptureStatus::ResourceFailure;
			return result;
		}

		Impl::HotEntry entry;
		bool published = false;
		// 票据尚未交给调用方，任何失败都由采集方撤销预留并归还已取用的槽。
		const ScopeExit cancelCapture{ [&]
		{
			if (published) return;
			impl_->FreeHotEntrySlots(entry);
			impl_->undoPlanner.Cancel(entryId);
		} };
		impl_->ApplyUndoEvictions(reservation.evictedEntries);
		if (!impl_->EnsureUndoSlots(plan.tiles.size()))
		{
			result.status = HotPreimageCaptureStatus::ResourceFailure;
			return result;
		}
		entry.id = entryId;
		entry.canvas = request.canvas;
		entry.item = request.item;
		entry.rasterKey = request.rasterKey;
		entry.beforeState = request.beforeState;
		entry.lastUse = ++impl_->cacheUseClock;
		entry.afterState = request.afterState;
		entry.tiles.reserve(plan.tiles.size());

		impl_->UnbindAllShaderResources();
		TraceHistoryBind(renderer, "history_omsetrendertargets_45",
			[&] { renderer.context->OMSetRenderTargets(0, nullptr, nullptr); });
		for (const HotPreimageCaptureTile& planned : plan.tiles)
		{
			const RECT screenRect = HotPreimageRasterToScreen(planned.validCaptureRect, plan.viewport);
			const auto mapping = renderer.MapL2Rect(screenRect);
			const Impl::UndoSlot slot = impl_->freeUndoSlots.back();
			impl_->freeUndoSlots.pop_back();
			entry.tiles.push_back({ slot, planned.rasterTile, planned.validCaptureRect });
			const UINT destinationSubresource = D3D11CalcSubresource(0, slot.slice, 1);
			for (size_t i = 0; i < mapping.count; ++i)
			{
				const auto& piece = mapping.pieces[i];
				const D3D11_BOX sourceBox = {
					static_cast<UINT>(piece.texture.left), static_cast<UINT>(piece.texture.top), 0,
					static_cast<UINT>(piece.texture.right), static_cast<UINT>(piece.texture.bottom), 1
				};
				// 屏幕坐标差等于设备栅格坐标差，跨缝分片按采集域原点紧凑拼入同一个槽。
				PerformanceGraphicsVoid(renderer.PerformanceSessionForOwner(), PerformanceGraphicsOperation::Copy,
					PerformanceGraphicsRole::LayerTexture, "history_copysubresourceregion_46",
					[&] { return renderer.PerformanceArgumentsForOwner(impl_->undoPages[slot.page].texture.Get(), 0, 0, renderer.layerL2Texture.Get()); }, [&] {
						renderer.context->CopySubresourceRegion(
							impl_->undoPages[slot.page].texture.Get(), destinationSubresource,
							static_cast<UINT>(piece.screen.left - screenRect.left),
							static_cast<UINT>(piece.screen.top - screenRect.top), 0,
							renderer.layerL2Texture.Get(), 0, &sourceBox);
					});
			}
		}

		if (std::exchange(impl_->throwBeforeUndoCapturePublish, false)) throw std::bad_alloc{};
		impl_->hotEntries.push_back(std::move(entry));
		published = true;
		result.status = HotPreimageCaptureStatus::Captured;
		result.ticket = entryId.value;
		result.tileCount = plan.tiles.size();
		return result;
	}

	bool InkHistoryGpuCache::CommitPreimage(uint64_t ticket) noexcept
	{
		if (!impl_ || ticket == 0) return false;
		const UndoCacheEntryId id = { ticket };
		const auto iterator = std::find_if(impl_->hotEntries.begin(), impl_->hotEntries.end(),
			[&](const Impl::HotEntry& entry) { return entry.id == id; });
		if (iterator == impl_->hotEntries.end() || !impl_->undoPlanner.Commit(id)) return false;
		iterator->committed = true;
		return true;
	}

	void InkHistoryGpuCache::CancelPreimage(uint64_t ticket) noexcept
	{
		if (!impl_ || ticket == 0) return;
		const UndoCacheEntryId id = { ticket };
		impl_->undoPlanner.Cancel(id);
		impl_->RemoveHotEntry(id);
	}

	std::optional<HotPreimageRestorePlan> InkHistoryGpuCache::FindHotPreimage(
		HistoryCanvasIdentity canvas, RenderItemId item,
		InkHistoryRasterKey rasterKey, InkRasterStateToken currentState) const
	{
		if (!impl_ || !impl_->renderer || currentState == 0) return std::nullopt;
		const auto match = std::find_if(impl_->hotEntries.rbegin(),
			impl_->hotEntries.rend(), [&](const Impl::HotEntry& entry)
			{
				return entry.committed && entry.canvas == canvas && entry.item == item &&
					entry.rasterKey == rasterKey && entry.afterState == currentState;
			});
		if (match == impl_->hotEntries.rend())
		{
			++impl_->undoLookups.misses;
			return std::nullopt;
		}
		match->lastUse = ++impl_->cacheUseClock;
		++impl_->undoLookups.hits;
		HotPreimageRestorePlan plan{ match->id, match->beforeState };
		plan.tiles.reserve(match->tiles.size());
		for (const Impl::HotTile& tile : match->tiles)
			plan.tiles.push_back({ tile.rasterTile, tile.validCaptureRect });
		return plan;
	}

	HotPreimagePasteResult InkHistoryGpuCache::PasteHotPreimage(const HotPreimageRestorePlan& plan,
		const InkViewport& viewport, int canvasWidth, int canvasHeight, std::optional<RECT> clipRect)
	{
		HotPreimagePasteResult result;
		if (!impl_ || !impl_->renderer) return result;
		const auto match = std::find_if(impl_->hotEntries.begin(), impl_->hotEntries.end(),
			[&](const Impl::HotEntry& entry) { return entry.committed && entry.id == plan.entryId; });
		if (match == impl_->hotEntries.end()) return result;
		auto writeDomain = IntegerRasterViewport(viewport, canvasWidth, canvasHeight);
		if (!writeDomain || (clipRect && !IntersectRect(&*writeDomain, &*writeDomain, &*clipRect)))
			return result;

		auto& renderer = *impl_->renderer;
		impl_->UnbindAllShaderResources();
		TraceHistoryBind(renderer, "history_omsetrendertargets_47",
			[&] { renderer.context->OMSetRenderTargets(0, nullptr, nullptr); });
		for (const Impl::HotTile& tile : match->tiles)
		{
			const RECT& captured = tile.validCaptureRect;
			RECT rasterRect = {};
			if (!IntersectRect(&rasterRect, &captured, &*writeDomain)) continue;
			const auto mapping = renderer.MapL2Rect(HotPreimageRasterToScreen(rasterRect, viewport));
			const RECT captureScreen = HotPreimageRasterToScreen(captured, viewport);
			const UINT sourceSubresource = D3D11CalcSubresource(0, tile.slot.slice, 1);
			RECT written = {};
			for (size_t i = 0; i < mapping.count; ++i)
			{
				const auto& piece = mapping.pieces[i];
				// 两个屏幕矩形的差即栅格偏移；源盒相对紧贴槽原点的采集域。
				const D3D11_BOX sourceBox = {
					static_cast<UINT>(piece.screen.left - captureScreen.left),
					static_cast<UINT>(piece.screen.top - captureScreen.top),
					0,
					static_cast<UINT>(piece.screen.right - captureScreen.left),
					static_cast<UINT>(piece.screen.bottom - captureScreen.top),
					1
				};
				PerformanceGraphicsVoid(renderer.PerformanceSessionForOwner(), PerformanceGraphicsOperation::Copy,
					PerformanceGraphicsRole::LayerTexture, "history_copysubresourceregion_48",
					[&] { return renderer.PerformanceArgumentsForOwner(renderer.layerL2Texture.Get(), 0, 0, impl_->undoPages[tile.slot.page].texture.Get()); }, [&] {
						renderer.context->CopySubresourceRegion(
							renderer.layerL2Texture.Get(), 0,
							static_cast<UINT>(piece.texture.left), static_cast<UINT>(piece.texture.top), 0,
							impl_->undoPages[tile.slot.page].texture.Get(), sourceSubresource, &sourceBox);
					});
				UnionRectLocal(written, piece.screen);
			}
			UnionRectLocal(result.dirty, written);
			result.region.Add(written);
		}
		return result;
	}

	void InkHistoryGpuCache::SettleHotPreimage(UndoCacheEntryId entryId, bool consume) noexcept
	{
		if (consume && impl_ && impl_->undoPlanner.Consume(entryId))
			impl_->RemoveHotEntry(entryId);
	}

	size_t InkHistoryGpuCache::ConsecutiveHotDepth(HistoryCanvasIdentity canvas,
		InkHistoryRasterKey rasterKey, InkRasterStateToken currentState) const noexcept
	{
		if (!impl_ || currentState == 0) return 0;
		size_t depth = 0;
		InkRasterStateToken state = currentState;
		while (depth < impl_->undoPlanner.Policy().maxEntries)
		{
			const auto iterator = std::find_if(impl_->hotEntries.rbegin(),
				impl_->hotEntries.rend(), [&](const Impl::HotEntry& entry)
				{
					return entry.committed && !entry.tiles.empty() && entry.canvas == canvas &&
						entry.rasterKey == rasterKey && entry.afterState == state;
				});
			if (iterator == impl_->hotEntries.rend()) break;
			state = iterator->beforeState;
			++depth;
		}
		return depth;
	}

	void InkHistoryGpuCache::DiscardHotPreimages() noexcept
	{
		if (impl_) impl_->DiscardHotPreimages();
	}

	bool InkHistoryGpuCache::TryShiftL2(const RECT& source, const RECT& destination, std::span<const RECT> exposed)
	{
		if (!impl_ || !impl_->renderer || IsEmptyRectLocal(source)) return false;
		// 同一世界交集在两个屏幕中的位置之差，正是本次整数视口增量。
		impl_->renderer->AdvanceL2Origin(source.left - destination.left, source.top - destination.top);
		return impl_->ClearL2Rects(exposed);
	}

	CompositionRestoreResult InkHistoryGpuCache::RestoreComposition(
		const CompositionRestoreRequest& request)
	{
		CompositionRestoreResult result;
		if (impl_) ++impl_->restoreCalls;
		compositionRestoreCallsTotal.fetch_add(1, std::memory_order_relaxed);
		const InkViewport viewport = request.RasterViewport();
		if (!impl_ || !impl_->renderer || !request.documentCanvas || !request.history ||
			request.canvas.pageGuid.IsZero() || request.canvas.device != request.rasterKey.device ||
			request.canvasWidth <= 0 || request.canvasHeight <= 0 || !IsValidViewport(viewport))
			return result;

		const auto bounds = ComputeRasterCacheBounds(viewport, request.canvasWidth, request.canvasHeight);
		std::vector<SignedTileCoordinate> tiles(request.tiles.begin(), request.tiles.end());
		std::sort(tiles.begin(), tiles.end());
		tiles.erase(std::unique(tiles.begin(), tiles.end()), tiles.end());
		tiles.erase(std::remove_if(tiles.begin(), tiles.end(), [&](SignedTileCoordinate tile)
			{
				return !MapTileToScreen(tile, kCompositionTileSize, viewport,
					request.canvasWidth, request.canvasHeight).has_value();
			}), tiles.end());
		if (tiles.empty())
		{
			result.path = CompositionRestorePath::Empty;
			impl_->FinishHistoryOperation(request.canvasWidth, request.canvasHeight);
			return result;
		}

		// 普通历史回放允许借用屏幕 L0/L1；运动中的候选重画、回滚与补块全部走就绪路径。
		if (!request.readinessRestore && !impl_->renderer->NormalizeL2()) return result;

		const size_t rangeEnd = std::min(request.rangeEnd, request.history->Items().size());
		std::optional<size_t> excludedIndex;
		if (request.excludedItem)
		{
			const RenderItemState* excluded = request.history->Find(*request.excludedItem);
			if (!excluded || !excluded->visible || request.excludedItem->index >= rangeEnd)
			{
				impl_->FinishHistoryOperation(request.canvasWidth, request.canvasHeight);
				return result;
			}
			excludedIndex = request.excludedItem->index;
		}
		const auto replayRequestedRangeDirect = [&](SignedTileCoordinate tile, bool* wroteL2)
		{
			if (!excludedIndex)
				return impl_->ReplayRangeDirect(*request.documentCanvas, *request.history,
					tile, 0, rangeEnd, viewport,
					request.canvasWidth, request.canvasHeight, wroteL2);
			return impl_->ReplayRangeDirect(*request.documentCanvas, *request.history,
				tile, 0, *excludedIndex, viewport,
				request.canvasWidth, request.canvasHeight, wroteL2) &&
				impl_->ReplayRangeDirect(*request.documentCanvas, *request.history,
					tile, *excludedIndex + 1, rangeEnd, viewport,
					request.canvasWidth, request.canvasHeight, wroteL2);
		};
		bool usedRebuild = false;
		bool usedOrderedReplay = false;
		bool usedReplay = !impl_->compositionPassAvailable ||
			impl_->compositionPlanner.SlotCapacity() == 0;
		if (usedReplay && !request.allowDirectReplay && !request.readinessRestore)
		{
			// 只剩借用 L0/L1 的直接回放可用，而调用方禁止：不写任何像素。
			impl_->FinishHistoryOperation(request.canvasWidth, request.canvasHeight);
			return result;
		}
		if (!request.writeRects.empty() && (!request.readinessRestore || tiles.size() != 1 || request.writeRects.size() > 4))
			return result;
		// 缩容期间使用既有暂存池，禁用直接回放的调用也能恢复缺块。
		const bool orderedReplay = request.preferOrderedReplay || impl_->compositionRetiring;
		for (SignedTileCoordinate tile : tiles)
		{
			const auto mapping = *MapTileToScreen(tile, kCompositionTileSize, viewport,
				request.canvasWidth, request.canvasHeight);
			const RECT& tileDirty = mapping.dirty;
			const auto domain = request.writeRects.empty() ? std::span<const RECT>(&tileDirty, 1) : request.writeRects;
			for (const RECT& rect : request.writeRects)
				if (IsEmptyRectLocal(rect) || rect.left < tileDirty.left || rect.top < tileDirty.top ||
					rect.right > tileDirty.right || rect.bottom > tileDirty.bottom) return result;
			const auto clearDomain = [&] {
				return impl_->ClearL2Rects(domain);
			};
			const auto recordDirty = [&] {
				for (const RECT& rect : domain)
				{
					UnionRectLocal(result.dirty, rect);
					result.region.Add(rect);
				}
			};
			const auto failTile = [&] {
				// 就绪条目仍然缺失；前面成功提交的部分也必须恢复透明，不能让快照或 Clear 读到半成品。
				if (request.readinessRestore) (void)clearDomain();
				recordDirty();
				result.path = CompositionRestorePath::Failed;
				impl_->FinishHistoryOperation(request.canvasWidth, request.canvasHeight);
			};
			bool appliedNode = false, rebuiltNode = false, replayWroteL2 = false;
			bool appliedPrediction = false;
			size_t residentReplayHits = 0;
			const Impl::NodeBuildContext buildContext{ bounds ? &*bounds : nullptr, nullptr, request.tileStats };
			bool* const wroteL2 = request.tileStats ? &replayWroteL2 : nullptr;
			bool tileSucceeded = !request.clearTargetTiles || clearDomain();
			if (tileSucceeded && !usedReplay && orderedReplay)
			{
				const auto replaySpan = [&](size_t begin, size_t end)
				{
					if (begin == end) return true;
					usedOrderedReplay = true;
					const auto replay = impl_->ReplayRangePooled(*request.documentCanvas, *request.history, tile, begin, end,
						viewport, request.canvasWidth, request.canvasHeight,
						request.allowDirectReplay && !request.readinessRestore, wroteL2, request.writeRects);
					usedReplay = usedReplay || replay.usedDirect;
					return replay.succeeded;
				};
				const auto replayGap = [&](size_t begin, size_t end)
				{
					if (excludedIndex && begin <= *excludedIndex && *excludedIndex < end)
						return replaySpan(begin, *excludedIndex) && replaySpan(*excludedIndex + 1, end);
					return replaySpan(begin, end);
				};
				size_t next = 0;
				if (request.reuseResidentNodes)
				{
					const auto hits = impl_->FindReplayNodes(request, tile, rangeEnd, excludedIndex);
					for (Impl::ResidentNode* hit : hits)
					{
						const auto range = request.history->CompositionTree().NodeItemRange(hit->key.node);
						if (range.begin < next || !impl_->compositionPlanner.Contains(hit->plannerKey)) continue;
						if (!replayGap(next, range.begin) || usedReplay)
						{
							tileSucceeded = false;
							break;
						}
						hit->lastUse = ++impl_->cacheUseClock;
						(void)impl_->compositionPlanner.Acquire(hit->plannerKey);
						++impl_->compositionLookups.hits;
						tileSucceeded = impl_->ApplyOperator(impl_->PageFor(hit->slot), hit->slot.slice,
							tile, viewport, request.canvasWidth, request.canvasHeight, request.writeRects);
						if (!tileSucceeded) break;
						if (request.residentReplayHits) ++residentReplayHits;
						appliedNode = request.tileStats != nullptr;
						// 运动条带命中预测预建的节点时计入预建命中，与缓存路径的诊断口径一致。
						appliedPrediction = appliedPrediction || hit->predicted;
						next = (std::min)(range.end, rangeEnd);
					}
				}
				if (tileSucceeded) tileSucceeded = replayGap(next, rangeEnd);
				if (next == 0) usedOrderedReplay = true;
			}
			else if (tileSucceeded && !usedReplay)
			{
				std::optional<std::vector<CompositionRangePiece>> pieces =
					std::vector<CompositionRangePiece>{};
				const auto appendRange = [&](size_t begin, size_t end)
				{
					if (begin >= end) return true;
					const auto part = request.history->CompositionTree().DecomposeRange(
						begin, end, tile);
					if (!part) return false;
					pieces->insert(pieces->end(), part->begin(), part->end());
					return true;
				};
				if (excludedIndex)
				{
					if (!appendRange(0, *excludedIndex) ||
						!appendRange(*excludedIndex + 1, rangeEnd)) pieces.reset();
				}
				else if (!appendRange(0, rangeEnd)) pieces.reset();
				if (!pieces)
				{
					tileSucceeded = false;
				}
				else
				{
					for (const CompositionRangePiece& piece : *pieces)
					{
						if (piece.kind == CompositionRangePieceKind::CachedNode)
						{
							if (!impl_->IsNodeResident(*request.history, request.canvas,
								request.rasterKey, piece.node, tile)) usedRebuild = true;
							Impl::NodeBuildResult node = impl_->GetOrBuildNode(
								*request.documentCanvas, *request.history, request.canvas,
								request.rasterKey, piece.node, tile, &buildContext);
							if (!node.succeeded)
							{
								tileSucceeded = false;
								break;
							}
							usedRebuild = usedRebuild || node.rebuilt;
							if (!node.identity)
							{
								Impl::OperatorPage& page = impl_->PageFor(node.slot);
								tileSucceeded = impl_->ApplyOperator(page, node.slot.slice,
									tile, viewport,
									request.canvasWidth, request.canvasHeight, request.writeRects);
								impl_->UnpinNode(node.plannerKey);
								if (request.tileStats && tileSucceeded)
								{
									appliedNode = true;
									appliedPrediction = appliedPrediction || node.predicted;
									// 同一帧前面的预建或同步补齐也可能已建立这个节点。
									const uint64_t firstBuild = request.tileStats->firstBuildKey;
									rebuiltNode = rebuiltNode || node.rebuilt ||
										(firstBuild != 0 && node.plannerKey.value >= firstBuild);
								}
							}
							if (!tileSucceeded) break;
						}
						else
						{
							usedRebuild = true;
							const Impl::ReplayRangeResult replay = impl_->ReplayRange(
								*request.documentCanvas, *request.history,
								tile, piece.range.begin, piece.range.end, viewport,
								request.canvasWidth, request.canvasHeight, request.allowDirectReplay && !request.readinessRestore,
								wroteL2, request.writeRects);
							usedReplay = usedReplay || replay.usedDirect;
							if (!replay.succeeded)
							{
								tileSucceeded = false;
								break;
							}
						}
					}
				}
			}

			if ((usedReplay || !tileSucceeded) && !request.allowDirectReplay)
			{
				failTile();
				return result;
			}
			if (usedReplay || !tileSucceeded)
			{
				usedReplay = true;
				// 回退先清掉前一次尝试，只统计最后实际留在 L2 的写入路径。
				replayWroteL2 = false;
				appliedPrediction = false;
				residentReplayHits = 0;
				if (!clearDomain() || !(request.readinessRestore ?
					impl_->ReplayReadinessTile(request, tile, mapping, rangeEnd, excludedIndex, domain, wroteL2) :
					replayRequestedRangeDirect(tile, wroteL2)))
				{
					failTile();
					return result;
				}
			}
			if (request.residentReplayHits) *request.residentReplayHits += residentReplayHits;
			if (CompositionRestoreTileStats* stats = request.tileStats)
			{
				if (request.panStripRestore && appliedPrediction) ++stats->prebuildHits;
				// 混合区间中逐项回放优先归到 direct；缓存路径可能只做了清除。
				if (replayWroteL2) ++stats->directTiles;
				else if (!usedReplay && rebuiltNode) ++stats->cacheRebuildTiles;
				else if (!usedReplay && appliedNode) ++stats->cacheHitTiles;
				else if (usedReplay || request.clearTargetTiles) ++stats->emptyTiles;
			}
			recordDirty();
			++result.tileCount;
		}

		impl_->FinishHistoryOperation(request.canvasWidth, request.canvasHeight);
		result.path = usedReplay || usedOrderedReplay ? CompositionRestorePath::OrderedTileReplay
			: usedRebuild ? CompositionRestorePath::CompositionRebuild
			: CompositionRestorePath::CompositionCache;
		return result;
	}

	bool InkHistoryGpuCache::PrimeCompositionNode(HistoryCanvasIdentity canvas,
		InkHistoryRasterKey rasterKey, const InkCanvas& documentCanvas,
		const CanvasRuntimeHistory& history, CompositionNodeId node,
		SignedTileCoordinate tile, int canvasWidth, int canvasHeight)
	{
		if (!impl_ || !impl_->renderer || canvas.pageGuid.IsZero() ||
			canvas.device != rasterKey.device || !node.IsValid() ||
			canvasWidth <= 0 || canvasHeight <= 0) return false;
		const auto bounds = ComputeRasterCacheBounds(documentCanvas.Viewport(), canvasWidth, canvasHeight);
		if (!bounds || rasterKey.scale != documentCanvas.Viewport().scale ||
			!bounds->ContainsTile(tile, kCompositionTileSize)) return false;
		const RenderItemRange range = history.CompositionTree().NodeItemRange(node);
		const size_t existingEnd = std::min(range.end, history.Items().size());
		if (range.begin >= existingEnd) return false;
		const std::optional<std::vector<CompositionRangePiece>> plan =
			history.CompositionTree().DecomposeRange(range.begin, existingEnd, tile);
		if (!plan || plan->size() != 1 ||
			(*plan)[0].kind != CompositionRangePieceKind::CachedNode ||
			(*plan)[0].node != node) return false;

		const Impl::NodeBuildContext work{ &*bounds, nullptr, nullptr, true };
		Impl::NodeBuildResult built = impl_->GetOrBuildNode(documentCanvas, history,
			canvas, rasterKey, node, tile, &work);
		if (built.succeeded && !built.identity) impl_->UnpinNode(built.plannerKey);
		impl_->FinishHistoryOperation(canvasWidth, canvasHeight);
		return built.succeeded;
	}

	bool InkHistoryGpuCache::PrebuildCompositionTile(const CompositionRestoreRequest& request,
		SignedTileCoordinate tile, CompositionPrebuildFrame* prediction, std::span<const SignedTileCoordinate> postStopLeading)
	{
		const auto result = TryPrebuildCompositionTile(request, tile, prediction, postStopLeading);
		return result == CompositionPrebuildResult::Hit || result == CompositionPrebuildResult::Built;
	}

	CompositionPrebuildResult InkHistoryGpuCache::TryPrebuildCompositionTile(const CompositionRestoreRequest& request,
		SignedTileCoordinate tile, CompositionPrebuildFrame* prediction, std::span<const SignedTileCoordinate> postStopLeading)
	{
		if (!impl_ || !impl_->renderer || !impl_->compositionPassAvailable ||
			!request.documentCanvas || !request.history || request.canvas.pageGuid.IsZero() ||
			request.canvas.device != request.rasterKey.device || request.canvasWidth <= 0 || request.canvasHeight <= 0 ||
			!IsValidViewport(request.RasterViewport()) || request.excludedItem)
			return CompositionPrebuildResult::Unavailable;
		const auto bounds = ComputeRasterCacheBounds(request.RasterViewport(), request.canvasWidth, request.canvasHeight);
		if (!bounds || !bounds->ContainsTile(tile, kCompositionTileSize))
			return CompositionPrebuildResult::Unavailable;
		const auto plan = request.history->CompositionTree().DecomposeRange(0,
			(std::min)(request.rangeEnd, request.history->Items().size()), tile);
		if (!plan) return CompositionPrebuildResult::Unavailable;
		const auto firstBuild = impl_->nextCompositionKeyId;
		bool capacityBlocked = false, ready = true;
		const Impl::NodeBuildContext work{ &*bounds, prediction, request.tileStats, true,
			prediction ? prediction->protectedTiles : postStopLeading, &capacityBlocked };
		for (const CompositionRangePiece& piece : *plan)
		{
			// 历史屏障仍按序回放，只预建下次写回真正可以复用的区间。
			if (piece.kind != CompositionRangePieceKind::CachedNode) continue;
			const auto node = impl_->GetOrBuildNode(*request.documentCanvas, *request.history,
				request.canvas, request.rasterKey, piece.node, tile, &work);
			if (!node.succeeded)
			{
				ready = false;
				break;
			}
			if (!node.identity) impl_->UnpinNode(node.plannerKey);
		}
		// 已驻留的区间仅做 CPU 查询，无须重绑渲染目标。
		const bool built = impl_->nextCompositionKeyId != firstBuild;
		if (built) impl_->FinishHistoryOperation(request.canvasWidth, request.canvasHeight);
		if (!ready) return capacityBlocked ? CompositionPrebuildResult::CapacityBlocked : CompositionPrebuildResult::Unavailable;
		return built ? CompositionPrebuildResult::Built : CompositionPrebuildResult::Hit;
	}

	void InkHistoryGpuCache::SetPrebuildDiagnosticStats(CompositionRestoreTileStats* stats) noexcept
	{
		if (!impl_) return;
		impl_->prebuildDiagnosticStats = stats;
		if (!stats) impl_->predictionEvictions.clear();
	}

	uint64_t InkHistoryGpuCache::NextCompositionBuildKey() const noexcept
	{
		return impl_ ? impl_->nextCompositionKeyId : 0;
	}

	InkHistoryGpuResidency InkHistoryGpuCache::Residency() const noexcept
	{
		InkHistoryGpuResidency result;
		if (!impl_) return result;
		for (const auto& page : impl_->undoPages)
		{
			if (!page.texture) continue;
			if (page.retiring) result.undoRetiringBytes += page.sliceCount * kUndoTileBytes;
			result.undoSlices += page.sliceCount;
		}
		for (const auto& page : impl_->compositionPages)
		{
			if (!page.addTexture && !page.retainTexture) continue;
			if (page.retiring) result.compositionRetiringBytes += page.sliceCount * kCompositionTileBytes;
			result.compositionSlices += page.sliceCount;
		}
		result.undoTargetBytes = impl_->undoPolicy.byteBudget;
		result.compositionTargetBytes = impl_->compositionPolicy.byteBudget;
		result.hotEntries = impl_->hotEntries.size();
		result.residentNodes = impl_->residentNodes.size();
		result.prebuildNodes = impl_->PredictionResidentCount();
		// 空闲 slice 仍占纹理空间，按整页容量计；暂存纹理不属于这两池。
		result.undoPages = impl_->undoAllocation.pages;
		result.undoBytes = impl_->undoAllocation.bytes;
		result.compositionPages = impl_->compositionAllocation.pages;
		result.compositionBytes = impl_->compositionAllocation.bytes;
		result.undoLookups = impl_->undoLookups;
		result.compositionLookups = impl_->compositionLookups;
		result.hotTiles = impl_->undoPlanner.UsedSlotCount();
		return result;
	}

	void InkHistoryGpuCache::DiscardCompositionCache() noexcept
	{
		if (impl_) impl_->DiscardCompositionCache();
	}

	size_t InkHistoryGpuCache::EvictOutsideResidency(HistoryCanvasIdentity canvas,
		InkHistoryRasterKey rasterKey, const CanvasRuntimeHistory& history, const RasterCacheBounds& bounds,
		std::span<const SignedTileCoordinate> protectedTiles, size_t* evictedEntries, bool staleRasterOnly)
	{
		if (!impl_) return 0;
		size_t evictedSlots = 0;
		constexpr size_t kNodesPerBatch = 16, kHotTilesPerBatch = 32;
		auto& cache = *impl_;
		cache.freeCompositionSlots.reserve(cache.freeCompositionSlots.size() + kNodesPerBatch);
		const auto evict = [&](const Impl::ResidentNode& entry)
		{
			if (evictedSlots == kNodesPerBatch || !cache.compositionPlanner.Release(entry.plannerKey)) return false;
			// 父节点持有独立算子，释放子节点不影响已建成的父节点。
			cache.freeCompositionSlots.push_back(entry.slot);
			++evictedSlots;
			return true;
		};
		if (!staleRasterOnly)
		{
			std::erase_if(cache.residentNodes, [&](const Impl::ResidentNode& entry)
			{
				return evictedSlots < kNodesPerBatch && Impl::StaleContent(entry.key, canvas, history) && evict(entry);
			});
		}
		if (evictedSlots < kNodesPerBatch)
		{
			std::erase_if(cache.residentNodes, [&](const Impl::ResidentNode& entry)
			{
				// Resize 使所有画布的旧栅格失效；同栅格的其他画布仍按全局预算保留。
				return (entry.key.rasterKey != rasterKey || (!staleRasterOnly && entry.key.canvas == canvas &&
					!bounds.ContainsTile(entry.key.tile, kCompositionTileSize) &&
					std::find(protectedTiles.begin(), protectedTiles.end(), entry.key.tile) == protectedTiles.end())) && evict(entry);
			});
		}

		if (evictedEntries) *evictedEntries += evictedSlots;
		if (staleRasterOnly) return evictedSlots;

		size_t remaining = kHotTilesPerBatch;
		const auto outside = [&](const Impl::HotTile& tile)
		{
			return !bounds.ContainsTile(tile.rasterTile, kUndoTileSize);
		};
		for (auto& entry : cache.hotEntries)
		{
			if (!remaining) break;
			if (!entry.committed || entry.canvas != canvas || entry.rasterKey != rasterKey) continue;
			size_t count = (std::min)(remaining, static_cast<size_t>(std::count_if(entry.tiles.begin(), entry.tiles.end(), outside)));
			if (!count) continue;
			cache.freeUndoSlots.reserve(cache.freeUndoSlots.size() + count);
			if (!cache.undoPlanner.ReleaseTiles(entry.id, count)) continue;
			remaining -= count;
			evictedSlots += count;
			std::erase_if(entry.tiles, [&](const Impl::HotTile& tile)
			{
				if (!count || !outside(tile)) return false;
				cache.freeUndoSlots.push_back(tile.slot);
				--count;
				return true;
			});
			// 统计失去最后一个热槽的条目，元数据继续占用 FIFO。
			if (evictedEntries && entry.tiles.empty()) ++*evictedEntries;
		}
		return evictedSlots;
	}

	bool InkHistoryGpuCache::ReleaseEmptyPageAtRest() noexcept
	{
		if (!impl_ || !impl_->renderer || !impl_->renderer->context) return false;
		return (!impl_->undoRetiring && impl_->ReleaseEmptyPage(impl_->undoPages, impl_->freeUndoSlots, false)) ||
			(!impl_->compositionRetiring && impl_->ReleaseEmptyPage(impl_->compositionPages, impl_->freeCompositionSlots, true));
	}

	HistoryCacheCompactionStep InkHistoryGpuCache::CompactOneSlotAtRest(HistoryCanvasIdentity canvas,
		InkHistoryRasterKey rasterKey, const CanvasRuntimeHistory& history) noexcept
	{
		if (!impl_ || !impl_->renderer || !impl_->renderer->context || !impl_->renderer->device)
			return HistoryCacheCompactionStep::NoMove;
		auto& cache = *impl_;
		if (cache.undoRetiring || cache.compositionRetiring) return HistoryCacheCompactionStep::NoMove;
		if (FAILED(cache.renderer->device->GetDeviceRemovedReason())) return HistoryCacheCompactionStep::DeviceLost;
		[[maybe_unused]] const auto allocations = cache.pageTextureAllocations;
		// 顶层空闲点已退出所有物理槽借用，每步重新查询当前节点、票据与空闲表。
		auto result = cache.CompactOneSlot(cache.compositionPages, cache.freeCompositionSlots,
			[&](size_t page) -> Impl::OperatorSlot*
			{
				Impl::OperatorSlot* first = nullptr;
				for (auto& entry : cache.residentNodes)
				{
					if (entry.slot.page != page) continue;
					// 旧栅格与旧内容只能淘汰。无法腾空的页无需搬动其中的存活槽。
					if (entry.key.rasterKey != rasterKey || Impl::StaleContent(entry.key, canvas, history) ||
						!cache.compositionPlanner.UnpinnedLastUse(entry.plannerKey)) return nullptr;
					if (!first) first = &entry.slot;
				}
				return first;
			},
			[&](Impl::OperatorSlot source, Impl::OperatorSlot destination)
			{
				const auto& from = cache.PageFor(source);
				const auto& to = cache.PageFor(destination);
				cache.CopyCompactionSlice(from.addTexture.Get(), source.slice, to.addTexture.Get(), destination.slice, "history_copysubresourceregion_43");
				cache.CopyCompactionSlice(from.retainTexture.Get(), source.slice, to.retainTexture.Get(), destination.slice, "history_copysubresourceregion_44");
			});
		if (result == HistoryCacheCompactionStep::NoMove)
			result = cache.CompactOneSlot(cache.undoPages, cache.freeUndoSlots,
				[&](size_t page) -> Impl::UndoSlot*
				{
					Impl::UndoSlot* first = nullptr;
					for (auto& entry : cache.hotEntries)
					{
						for (auto& tile : entry.tiles)
						{
							if (tile.slot.page != page) continue;
							if (!entry.committed) return nullptr;
							if (!first) first = &tile.slot;
						}
					}
					return first;
				},
				[&](Impl::UndoSlot source, Impl::UndoSlot destination)
				{
					cache.CopyCompactionSlice(cache.undoPages[source.page].texture.Get(), source.slice,
						cache.undoPages[destination.page].texture.Get(), destination.slice, "history_copysubresourceregion_2");
				});
		assert(cache.pageTextureAllocations == allocations);
		return result;
	}

	InkHistoryGpuResidency InkHistoryGpuCache::Residency(HistoryCanvasIdentity canvas,
		InkHistoryRasterKey rasterKey, const RasterCacheBounds& bounds) const noexcept
	{
		auto result = Residency();
		if (!impl_) return result;
		for (const auto& entry : impl_->residentNodes)
			if (Impl::SameRaster(entry.key, canvas, rasterKey) &&
				!bounds.ContainsTile(entry.key.tile, kCompositionTileSize)) ++result.outsideNodes;
		for (const auto& entry : impl_->hotEntries)
			if (entry.canvas == canvas && entry.rasterKey == rasterKey)
				for (const auto& tile : entry.tiles)
					if (!bounds.ContainsTile(tile.rasterTile, kUndoTileSize)) ++result.outsideHotTiles;
		return result;
	}

	uint64_t CompositionRestoreCallsTotal() noexcept
	{
		return compositionRestoreCallsTotal.load(std::memory_order_relaxed);
	}

	uint64_t InkHistoryGpuCache::CompositionRestoreCount() const noexcept
	{
		return impl_ ? impl_->restoreCalls : 0;
	}

	void InkHistoryGpuCache::SetLegacyRasterReferenceForTesting(bool enabled) noexcept
	{
		if (impl_) impl_->legacyRasterReference = enabled;
	}

	void InkHistoryGpuCache::DisableClearViewForTesting() noexcept
	{
		if (impl_) impl_->context1.Reset();
	}

	size_t InkHistoryGpuCache::SetCompositionTilePinnedForTesting(HistoryCanvasIdentity canvas,
		InkHistoryRasterKey rasterKey, SignedTileCoordinate tile, bool pinned)
	{
		if (!impl_) return 0;
		std::vector<CompositionCacheKeyId> keys;
		for (const auto& entry : impl_->residentNodes)
			if (Impl::SameRaster(entry.key, canvas, rasterKey) && entry.key.tile == tile)
				keys.push_back(entry.plannerKey);
		size_t count = 0;
		for (const auto key : keys)
		{
			if (pinned) count += impl_->compositionPlanner.Pin(key);
			else
			{
				impl_->UnpinNode(key);
				++count;
			}
		}
		return count;
	}

	uint64_t InkHistoryGpuCache::PageTextureAllocationsForTesting() const noexcept
	{
		return impl_ ? impl_->pageTextureAllocations : 0;
	}

	std::optional<uint32_t> InkHistoryGpuCache::CompositionPageForTesting(HistoryCanvasIdentity canvas,
		InkHistoryRasterKey rasterKey, SignedTileCoordinate tile) const noexcept
	{
		if (!impl_) return std::nullopt;
		for (const auto& entry : impl_->residentNodes)
			if (Impl::SameRaster(entry.key, canvas, rasterKey) && entry.key.tile == tile) return entry.slot.page;
		return std::nullopt;
	}

	std::optional<uint32_t> InkHistoryGpuCache::HotPageForTesting(uint64_t ticket, SignedTileCoordinate tile) const noexcept
	{
		if (!impl_) return std::nullopt;
		for (const auto& entry : impl_->hotEntries)
		{
			if (entry.id != UndoCacheEntryId{ticket}) continue;
			for (const auto& candidate : entry.tiles)
				if (candidate.rasterTile == tile) return candidate.slot.page;
			break;
		}
		return std::nullopt;
	}

	void InkHistoryGpuCache::FailCompactionCopyForTesting() noexcept
	{
		if (impl_) impl_->failCompactionCopy = true;
	}

	void InkHistoryGpuCache::ThrowOnCompositionRegistrationForTesting(size_t registration) noexcept
	{
		if (impl_) impl_->nodeRegistrationsUntilThrow = registration;
	}

	void InkHistoryGpuCache::ThrowOnOverviewDrawForTesting() noexcept
	{
		if (impl_) impl_->throwOnOverviewDraw = true;
	}

	void InkHistoryGpuCache::ThrowBeforeUndoCapturePublishForTesting() noexcept
	{
		if (impl_) impl_->throwBeforeUndoCapturePublish = true;
	}

	void InkHistoryGpuCache::SetUndoPageAllocationFailureForTesting(bool enabled) noexcept
	{
		if (impl_) impl_->failUndoPageAllocation = enabled;
	}

	namespace
	{
		bool ValidOverviewRequest(const PageOverviewRequest& request) noexcept
		{
			return request.documentCanvas && request.history && !request.canvas.pageGuid.IsZero() &&
				request.screenWidth > 0 && request.screenHeight > 0 &&
				std::isfinite(request.focusX) && std::isfinite(request.focusY);
		}
	}

	PageOverviewView InkHistoryGpuCache::EnsurePageOverview(const PageOverviewRequest& request)
	{
		if (!impl_ || !impl_->renderer || !ValidOverviewRequest(request)) return {};
		Impl::OverviewEntry& entry = impl_->OverviewFor(request.canvas);
		entry.lastUse = ++impl_->overviewUseClock;
		bool rebuilt = false;
		if (entry.stale || entry.stamp != request.history->ContentStamp())
		{
			rebuilt = true;
			try { (void)impl_->BuildOverview(request, entry); }
			catch (...) { entry.stale = true; }
			impl_->FinishHistoryOperation(request.screenWidth, request.screenHeight);
		}
		const PageOverviewView view = Impl::OverviewView(entry, rebuilt);
		impl_->TrimOverviews(request.canvas);
		return view;
	}

	PageOverviewView InkHistoryGpuCache::FindPageOverview(HistoryCanvasIdentity canvas, uint64_t contentStamp) const noexcept
	{
		if (!impl_) return {};
		for (const Impl::OverviewEntry& entry : impl_->overviews)
			if (entry.canvas == canvas && !entry.stale && entry.stamp == contentStamp)
				return Impl::OverviewView(entry, false);
		return {};
	}

	bool InkHistoryGpuCache::AppendPageOverviewItem(const PageOverviewRequest& request,
		RenderItemId item, uint64_t previousStamp)
	{
		if (!impl_ || !impl_->renderer || !ValidOverviewRequest(request)) return false;
		const auto found = std::find_if(impl_->overviews.begin(), impl_->overviews.end(),
			[&](const Impl::OverviewEntry& entry) { return entry.canvas == request.canvas; });
		if (found == impl_->overviews.end()) return false;
		Impl::OverviewEntry& entry = *found;
		const std::span<const RenderItemState> items = request.history->Items();
		const RenderItemState* state = request.history->Find(item);
		// 只接受“恰好在已绘内容之上追加最新一项”；其余情况交给下一次整页重建。
		const bool consecutive = !entry.stale && !entry.empty && entry.stamp == previousStamp &&
			state && Impl::OverviewItemDrawable(*state) && item.index + 1 == items.size();
		const auto inside = [&]
		{
			// 新项必须完全落在纹理覆盖范围内，否则范围要扩大，只能重建。
			const double scale = entry.scale;
			return std::floor(state->pixelBounds.left * scale) - 2.0 >= static_cast<double>(entry.pixelLeft) &&
				std::floor(state->pixelBounds.top * scale) - 2.0 >= static_cast<double>(entry.pixelTop) &&
				std::ceil(state->pixelBounds.right * scale) + 2.0 <= static_cast<double>(entry.pixelLeft + entry.width) &&
				std::ceil(state->pixelBounds.bottom * scale) + 2.0 <= static_cast<double>(entry.pixelTop + entry.height);
		};
		if (!consecutive || !inside())
		{
			entry.stale = true;
			return false;
		}
		bool drawn = false;
		try { drawn = impl_->DrawOverviewItem(*request.documentCanvas, *state, entry); }
		catch (...) {}
		impl_->FinishHistoryOperation(request.screenWidth, request.screenHeight);
		if (!drawn)
		{
			entry.stale = true;
			return false;
		}
		entry.stamp = request.history->ContentStamp();
		entry.lastUse = ++impl_->overviewUseClock;
		return true;
	}

	void InkHistoryGpuCache::MarkPageOverviewStale(HistoryCanvasIdentity canvas) noexcept
	{
		if (!impl_) return;
		for (Impl::OverviewEntry& entry : impl_->overviews)
			if (entry.canvas == canvas) entry.stale = true;
	}

	void InkHistoryGpuCache::DiscardPageOverviews() noexcept
	{
		if (impl_) impl_->DiscardPageOverviews();
	}

	void InkHistoryGpuCache::ResetResourceLookupCounts() noexcept
	{
		if (impl_) impl_->undoLookups = impl_->compositionLookups = {};
	}

	uint64_t InkHistoryGpuCache::PageOverviewBytes() const noexcept
	{
		if (!impl_) return 0;
		uint64_t bytes = TexturePayloadBytes(impl_->overviewScratch.addTexture.Get()) +
			TexturePayloadBytes(impl_->overviewScratch.retainTexture.Get());
		for (const Impl::OverviewEntry& entry : impl_->overviews)
			bytes += TexturePayloadBytes(entry.texture.Get());
		return bytes;
	}
}

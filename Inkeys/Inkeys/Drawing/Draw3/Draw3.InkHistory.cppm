module;

#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

export module Inkeys.Drawing.Draw3.ink_history;

import Inkeys.Drawing.Draw3.dirty_region;
import Inkeys.Drawing.Draw3.ink_document;

export namespace Inkeys::Drawing::Draw3
{
	inline constexpr uint32_t kUndoTileSize = 128;
	inline constexpr uint64_t kUndoTileBytes =
		static_cast<uint64_t>(kUndoTileSize) * kUndoTileSize * 4;
	inline constexpr uint32_t kUndoTilesPerPage = 256;
	inline constexpr uint32_t kCompositionTileSize = 256;
	inline constexpr uint64_t kCompositionTileBytes =
		static_cast<uint64_t>(kCompositionTileSize) * kCompositionTileSize * 6;
	inline constexpr uint32_t kCompositionTilesPerPage = 64;
	inline constexpr uint32_t kCompositionLeafItemCount = 32;

	struct UndoCachePolicy
	{
		uint64_t byteBudget = 64ull * 1024ull * 1024ull;
		uint32_t maxEntries = 20;
	};

	struct CompositionCachePolicy
	{
		uint64_t byteBudget = 192ull * 1024ull * 1024ull;
	};

	// Tile 坐标始终位于 Canvas 空间，负值不会被裁成屏幕坐标。
	struct SignedTileCoordinate
	{
		int32_t x = 0;
		int32_t y = 0;

		friend auto operator<=>(const SignedTileCoordinate&,
			const SignedTileCoordinate&) noexcept = default;
	};

	// 半开像素区域 [left, right) x [top, bottom)。
	struct InkPixelBounds
	{
		float left = 0.0f;
		float top = 0.0f;
		float right = 0.0f;
		float bottom = 0.0f;
	};

	// 中期第 3 步后按白板虚拟边界调整四向余量，单位为设备像素。
	struct RasterResidencyMargins
	{
		int marginLeft = 0, marginRight = 0, marginTop = 0, marginBottom = 0;
	};

	struct RasterCacheBounds
	{
		RECT viewport = {};
		RECT residency = {};
		bool ContainsTile(SignedTileCoordinate tile, uint32_t tileSize) const noexcept;
	};

	std::optional<RECT> IntegerRasterViewport(const InkViewport& viewport, int width, int height) noexcept;
	std::optional<RasterCacheBounds> ComputeRasterCacheBounds(const InkViewport& viewport, int width, int height,
		std::optional<RasterResidencyMargins> margins = std::nullopt) noexcept;
	bool RasterTileIntersects(SignedTileCoordinate tile, uint32_t tileSize, const RECT& rect) noexcept;
	double RasterTileDistanceSquared(SignedTileCoordinate tile, uint32_t tileSize, const RECT& rect) noexcept;

	struct StrokeTileFootprint
	{
		InkPixelBounds pixelBounds = {};
		std::vector<SignedTileCoordinate> undoTiles;
		std::vector<SignedTileCoordinate> compositionTiles;
		bool boundsLimitedToViewport = false;
	};

	// 只枚举与当前可见区域相交的稀疏 Tile；无法安全量化坐标时返回空。
	std::optional<StrokeTileFootprint> BuildStrokeTileFootprint(
		const InkStroke& stroke,
		std::optional<InkPixelBounds> visibleBounds = std::nullopt);
	// 将撤回瓦片合并并裁成屏幕脏区，交由调用方按自身代价规整。
	DirtyRegion BuildStrokeScreenRegion(std::span<const SignedTileCoordinate> undoTiles,
		const InkViewport& viewport, int canvasWidth, int canvasHeight);
	std::optional<size_t> CountTilesCoveringPixelBounds(
		InkPixelBounds bounds, uint32_t tileSize) noexcept;

	struct RenderItemId
	{
		uint32_t index = 0;
		uint32_t generation = 0;

		constexpr bool IsValid() const noexcept { return generation != 0; }
		friend bool operator==(const RenderItemId&, const RenderItemId&) noexcept = default;
	};

	struct RenderItemState
	{
		RenderItemId id = {};
		size_t strokeIndex = 0;
		bool active = true;
		bool renderOnlyWhenLatest = false;
		// visible 是由 active 序列反向推导出的有效合成可见性。
		bool visible = true;
		bool compositionBarrier = false;
		InkPixelBounds pixelBounds = {};
		std::vector<SignedTileCoordinate> undoTiles;
		std::vector<SignedTileCoordinate> compositionTiles;
		uint64_t contentGeneration = 1;
		std::optional<uint32_t> previousVisibleIndex;
		bool boundsLimitedToViewport = false;
	};

	struct CompositionNodeId
	{
		uint32_t firstBlock = 0;
		uint32_t blockCount = 0;

		constexpr bool IsValid() const noexcept { return blockCount != 0; }
		friend auto operator<=>(const CompositionNodeId&,
			const CompositionNodeId&) noexcept = default;
	};

	struct RenderItemRange
	{
		size_t begin = 0;
		size_t end = 0;
	};

	enum class CompositionRangePieceKind : uint8_t
	{
		CachedNode,
		OrderedItems,
		BarrierItem
	};

	struct CompositionRangePiece
	{
		CompositionRangePieceKind kind = CompositionRangePieceKind::OrderedItems;
		RenderItemRange range = {};
		CompositionNodeId node = {};
	};

	// 树只保存 CPU 拓扑和 Tile generation，GPU operator 是可淘汰缓存。
	class CompositionRangeTree
	{
	public:
		bool AppendRenderItem(const RenderItemState& item);
		bool SetItemVisibility(RenderItemId id, bool visible);
		bool UpdateItemGeometry(RenderItemId id,
			InkPixelBounds bounds, std::span<const SignedTileCoordinate> compositionTiles);
		bool SetItemBarrier(RenderItemId id, bool barrier);

		size_t ItemCount() const noexcept;
		std::optional<CompositionNodeId> RootNode() const noexcept;
		std::optional<CompositionNodeId> LeafNodeForItem(size_t itemIndex) const noexcept;
		std::optional<std::pair<CompositionNodeId, CompositionNodeId>> NodeChildren(
			CompositionNodeId node) const noexcept;
		RenderItemRange NodeItemRange(CompositionNodeId node) const noexcept;
		uint64_t TileGeneration(CompositionNodeId node,
			SignedTileCoordinate tile) const noexcept;
		bool NodeTouchesTile(CompositionNodeId node,
			SignedTileCoordinate tile) const noexcept;

		// 指定 Tile 时，只把实际覆盖该 Tile 的非仿射项视为屏障。
		std::optional<std::vector<CompositionRangePiece>> DecomposeRange(
			size_t begin, size_t end,
			std::optional<SignedTileCoordinate> tile = std::nullopt) const;

	private:
		struct TreeItem
		{
			RenderItemId id = {};
			bool visible = true;
			bool barrier = false;
			InkPixelBounds bounds = {};
			std::vector<SignedTileCoordinate> tiles;
		};

		struct NodeTileKey
		{
			CompositionNodeId node = {};
			SignedTileCoordinate tile = {};

			friend auto operator<=>(const NodeTileKey&, const NodeTileKey&) noexcept = default;
		};

		void InvalidateTiles(size_t itemIndex,
			std::span<const SignedTileCoordinate> tiles);

		std::vector<TreeItem> items_;
		std::map<NodeTileKey, uint64_t> tileGenerations_;
		std::map<SignedTileCoordinate, std::vector<uint32_t>> tileBlocks_;
		size_t visibleBarrierCount_ = 0;
	};

	// 页面级空间索引的可见性过滤（C2a）。All 额外包含已撤回待重做的项；被丢弃的 redo 分支始终不返回。
	enum class SpatialQueryVisibility : uint8_t { VisibleOnly, All };

	// 操作顺序与绘制层序分离；追加不复制笔迹，编辑才保存语义前后快照。
	enum class CanvasOperationKind : uint8_t { Append, Replace };
	struct CanvasOperation
	{
		CanvasOperationKind kind = CanvasOperationKind::Append;
		RenderItemId item;
		std::optional<InkStroke> before, after;
		uint64_t operationSequence = 0;
	};

	// Render sidecar 管理绘制项可见性与 Tile，并分离撤回 active 与条件渲染后的有效 visible；文档操作 journal 由页面 runtime 统一持有。
	class CanvasRuntimeHistory
	{
	public:
		std::optional<RenderItemId> AppendStroke(size_t strokeIndex,
			StrokeTileFootprint footprint, bool affineOperator = true,
			bool renderOnlyWhenLatest = false);
		std::optional<RenderItemId> LastVisibleItem() const noexcept;
		bool UndoLastVisible(RenderItemId expected);
		std::optional<RenderItemId> UndoLastVisible();
		std::optional<RenderItemId> LastRedoItem() const noexcept;
		bool RedoLastUndone(RenderItemId expected);
		bool SetRenderOnlyWhenLatest(
			std::span<const RenderItemId> items, bool enabled);
		// 新分支开始前固化当前恢复的末尾条件组，并返回需同步到文档的项。
		std::vector<RenderItemId> ClearLatestConditionalGroup();
		void DiscardRedoBranch() noexcept;
		size_t RedoDepth() const noexcept;
		std::vector<uint32_t> RedoIndices() const;
		// 冷页恢复仅重建 CPU 语义，GPU/Tile 缓存由现有恢复路径生成。
		bool RestoreVisibility(std::span<const uint8_t> visibility,
			std::span<const uint32_t> redo);
		bool UpdateItemGeometry(RenderItemId id, StrokeTileFootprint footprint);
		bool SetItemBarrier(RenderItemId id, bool barrier);

		const RenderItemState* Find(RenderItemId id) const noexcept;
		std::span<const RenderItemState> Items() const noexcept;
		// 查询给定页面像素区域内的可见内容范围，C2 的页面级空间索引可接管此查询。
		std::optional<InkPixelBounds> VisibleContentBounds(InkPixelBounds region) const noexcept;
		// 由可见项引用计数维护稀疏索引，只枚举与查询范围相交的 Canvas Tile。
		std::vector<SignedTileCoordinate> VisibleCompositionTiles(
			InkPixelBounds bounds) const;
		// 页面级空间索引粗筛（C2a）：返回足迹与世界区域相交的项，按层序（历史索引）升序。
		// 世界 256 网格与倍率无关；足迹被限制在当时视口的极端项总是作为候选。几何精筛留给调用方。
		std::vector<RenderItemId> QueryItems(InkPixelBounds region,
			SpatialQueryVisibility visibility = SpatialQueryVisibility::VisibleOnly) const;
		uint64_t Revision() const noexcept;
		// 进程内全局唯一的内容戳（C2a）：任意可见性、几何或追加变化都换新值；不同历史对象不会撞值，
		// 用作低分辨率概览等派生缓存的新鲜度键。空历史为 0。
		uint64_t ContentStamp() const noexcept;
		const CompositionRangeTree& CompositionTree() const noexcept;

	private:
		RenderItemState* FindMutable(RenderItemId id) noexcept;
		bool SetEffectiveVisibility(RenderItemState& item, bool visible);
		bool SetTrailingConditionalVisibility(
			std::optional<uint32_t> start, bool visible);
		bool RecomputeEffectiveVisibility();
		void AddVisibleCompositionTiles(
			std::span<const SignedTileCoordinate> tiles);
		void RemoveVisibleCompositionTiles(
			std::span<const SignedTileCoordinate> tiles);
		void IndexItem(uint32_t index);
		void UnindexItem(uint32_t index);

		std::vector<RenderItemState> items_;
		CompositionRangeTree compositionTree_;
		std::map<SignedTileCoordinate, uint32_t> visibleCompositionTileReferences_;
		// 空间索引随历史区间一起复制、交换与销毁；含隐藏项，查询时按可见性过滤。
		std::map<SignedTileCoordinate, std::vector<uint32_t>> spatialIndex_;
		std::vector<uint32_t> unboundedItems_;
		uint64_t revision_ = 0;
		uint64_t contentStamp_ = 0;
		uint32_t nextItemGeneration_ = 1;
		std::optional<uint32_t> lastVisibleIndex_;
		std::vector<RenderItemId> redoItems_;
		size_t conditionalItemCount_ = 0;
	};

	struct UndoCacheEntryId
	{
		uint64_t value = 0;
		friend bool operator==(const UndoCacheEntryId&,
			const UndoCacheEntryId&) noexcept = default;
	};

	struct UndoCacheEntryState
	{
		UndoCacheEntryId id = {};
		size_t tileCount = 0;
		bool committed = false;
	};

	enum class UndoCacheReservationStatus : uint8_t
	{
		Reserved,
		Disabled,
		EntryTooLarge,
		DuplicateEntry,
		ReservationPending
	};

	struct UndoCacheReservation
	{
		UndoCacheReservationStatus status = UndoCacheReservationStatus::Disabled;
		UndoCacheEntryId id = {};
		size_t tileCount = 0;
		std::vector<UndoCacheEntryId> evictedEntries;
	};

	// 前像按 Stroke FIFO 淘汰，并提供 capture 前 reserve / 成功后 commit。
	class UndoCachePlanner
	{
	public:
		explicit UndoCachePlanner(UndoCachePolicy policy = {});

		void SetTarget(UndoCachePolicy policy) noexcept { policy_ = policy; }
		std::vector<UndoCacheEntryId> SetPolicy(UndoCachePolicy policy);
		UndoCacheReservation Reserve(UndoCacheEntryId id, size_t tileCount);
		bool Commit(UndoCacheEntryId id) noexcept;
		bool Cancel(UndoCacheEntryId id) noexcept;
		bool Consume(UndoCacheEntryId id) noexcept;
		bool ReleaseTiles(UndoCacheEntryId id, size_t tileCount) noexcept;
		bool Contains(UndoCacheEntryId id) const noexcept;

		const UndoCachePolicy& Policy() const noexcept;
		size_t SlotCapacity() const noexcept;
		size_t PageCount() const noexcept;
		size_t UsedSlotCount() const noexcept;
		std::span<const UndoCacheEntryState> Entries() const noexcept;

	private:
		std::vector<UndoCacheEntryId> TrimToPolicy();

		UndoCachePolicy policy_ = {};
		std::vector<UndoCacheEntryState> entries_;
		size_t usedSlotCount_ = 0;
	};

	struct CompositionCacheKeyId
	{
		uint64_t value = 0;
		friend bool operator==(const CompositionCacheKeyId&,
			const CompositionCacheKeyId&) noexcept = default;
	};

	struct CompositionCacheSlotId
	{
		uint32_t value = 0;
		friend bool operator==(const CompositionCacheSlotId&,
			const CompositionCacheSlotId&) noexcept = default;
	};

	enum class CompositionCacheAcquireStatus : uint8_t
	{
		Hit,
		Allocated,
		Disabled,
		AllUsableSlotsPinned
	};

	struct CompositionCacheAcquireResult
	{
		CompositionCacheAcquireStatus status = CompositionCacheAcquireStatus::Disabled;
		CompositionCacheSlotId slot = {};
		std::optional<CompositionCacheKeyId> evictedKey;
	};

	// Slot 规划器不持有 D3D 资源；pin 期间预算下降只延迟对应槽的释放。
	class CompositionCachePlanner
	{
	public:
		explicit CompositionCachePlanner(CompositionCachePolicy policy = {});

		void SetTarget(CompositionCachePolicy policy) noexcept { policy_ = policy; deferredTrim_ = true; }
		std::vector<CompositionCacheKeyId> SetPolicy(CompositionCachePolicy policy);
		CompositionCacheAcquireResult Acquire(CompositionCacheKeyId key);
		CompositionCacheAcquireResult AcquireReplacing(CompositionCacheKeyId key, CompositionCacheKeyId victim) noexcept;
		bool Pin(CompositionCacheKeyId key) noexcept;
		std::vector<CompositionCacheKeyId> Unpin(CompositionCacheKeyId key);
		std::optional<uint64_t> UnpinnedLastUse(CompositionCacheKeyId key) const noexcept;
		bool Release(CompositionCacheKeyId key) noexcept;
		bool Contains(CompositionCacheKeyId key) const noexcept;
		std::optional<CompositionCacheSlotId> SlotFor(
			CompositionCacheKeyId key) const noexcept;

		const CompositionCachePolicy& Policy() const noexcept;
		size_t SlotCapacity() const noexcept;
		size_t PageCount() const noexcept;
		size_t ResidentCount() const noexcept;
		size_t PinnedCount() const noexcept;

	private:
		struct ResidentEntry
		{
			CompositionCacheKeyId key = {};
			CompositionCacheSlotId slot = {};
			uint64_t lastUse = 0;
			uint32_t pinCount = 0;
		};

		std::vector<CompositionCacheKeyId> TrimToPolicy();
		void Touch(ResidentEntry& entry) noexcept;

		bool deferredTrim_ = false;
		CompositionCachePolicy policy_ = {};
		std::vector<ResidentEntry> entries_;
		uint64_t useClock_ = 0;
	};
}

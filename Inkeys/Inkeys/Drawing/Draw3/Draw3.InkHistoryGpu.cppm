module;

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>
#include <windows.h>
#include <d3d11.h>
#include "Draw3.EnvironmentTarget.h"

export module Inkeys.Drawing.Draw3.ink_history_gpu;

import Inkeys.Drawing.Draw3.dirty_region;
import Inkeys.Drawing.Draw3.ink_document;
import Inkeys.Drawing.Draw3.ink_history;
import Inkeys.Drawing.Draw3.renderer;

export namespace Inkeys::Drawing::Draw3
{
	struct HistoryCanvasIdentity
	{
		InkGuid pageGuid = {};
		DeviceKey device = {};

		friend bool operator==(const HistoryCanvasIdentity& left,
			const HistoryCanvasIdentity& right) noexcept
		{
			return left.pageGuid.Bytes() == right.pageGuid.Bytes() &&
				left.device.Value() == right.device.Value();
		}
	};

	// Raster key 隔离 DPI/格式/管线变化；viewport 平移不进入 key。
	struct InkHistoryRasterKey
	{
		DeviceKey device = {};
		float scale = 1.0f;
		uint32_t targetFormat = 0;
		uint64_t pipelineGeneration = 1;

		friend bool operator==(const InkHistoryRasterKey& left,
			const InkHistoryRasterKey& right) noexcept
		{
			return left.device.Value() == right.device.Value() &&
				left.scale == right.scale && left.targetFormat == right.targetFormat &&
				left.pipelineGeneration == right.pipelineGeneration;
		}
	};

	using InkRasterStateToken = uint64_t;

	enum class HotPreimageCaptureStatus : uint8_t
	{
		Captured,
		Disabled,
		EntryTooLarge,
		ResourceFailure,
		InvalidRequest
	};

	struct HotPreimageCaptureTile
	{
		SignedTileCoordinate rasterTile = {};
		RECT validCaptureRect = {};
	};

	struct HotPreimageCapturePlan
	{
		InkViewport viewport = {};
		int canvasWidth = 0;
		int canvasHeight = 0;
		std::vector<HotPreimageCaptureTile> tiles;
	};

	HotPreimageCapturePlan PlanHotPreimageCapture(
		std::span<const SignedTileCoordinate> worldTiles,
		const InkViewport& viewport, int canvasWidth, int canvasHeight);

	struct HotPreimageCaptureRequest
	{
		HistoryCanvasIdentity canvas = {};
		RenderItemId item = {};
		InkHistoryRasterKey rasterKey = {};
		InkRasterStateToken beforeState = 0;
		InkRasterStateToken afterState = 0;
		const HotPreimageCapturePlan& plan;
		bool preserveRingLayout = false;
	};

	struct HotPreimageCaptureResult
	{
		HotPreimageCaptureStatus status = HotPreimageCaptureStatus::InvalidRequest;
		uint64_t ticket = 0;
		size_t tileCount = 0;
	};

	struct HotPreimageRestorePlan
	{
		UndoCacheEntryId entryId = {};
		InkRasterStateToken restoredState = 0;
		std::vector<HotPreimageCaptureTile> tiles;
	};

	struct HotPreimagePasteResult
	{
		RECT dirty = {};
		DirtyRegion region;
	};

	enum class HistoryCacheCompactionStep { NoMove, Moved, DeviceLost };

	enum class CompositionRestorePath : uint8_t
	{
		CompositionCache,
		CompositionRebuild,
		OrderedTileReplay,
		Empty,
		Failed
	};

	// 预测最多占全池的四分之一（默认 128 槽），每帧至多提交四个新节点，含递归子节点。
	inline constexpr size_t kCompositionPrebuildSlotDivisor = 4;
	inline constexpr size_t kCompositionPrebuildNodesPerFrame = 4;

	struct CompositionPrebuildFrame
	{
		size_t nodes = 0; // 诊断开启时统计成功建立的节点。
		std::span<const SignedTileCoordinate> protectedTiles = {}; // 本帧即将露出的前缘瓦片。
		size_t attempts = 0; // GPU 失败的尝试也占本帧工作额度。
	};

	struct CompositionRestoreTileStats
	{
		size_t cacheHitTiles = 0;
		size_t cacheRebuildTiles = 0;
		size_t directTiles = 0;
		size_t emptyTiles = 0;
		uint64_t firstBuildKey = 0;
		size_t prebuildHits = 0;
		size_t prebuildEvictRebuilds = 0;
	};

	enum class CompositionPrebuildResult { Hit, Built, CapacityBlocked, Unavailable };

	struct CompositionRestoreRequest
	{
		HistoryCanvasIdentity canvas = {};
		InkHistoryRasterKey rasterKey = {};
		const InkCanvas* documentCanvas = nullptr;
		const CanvasRuntimeHistory* history = nullptr;
		std::span<const SignedTileCoordinate> tiles;
		size_t rangeEnd = 0;
		float viewportX = 0.0f;
		float viewportY = 0.0f;
		int canvasWidth = 0;
		int canvasHeight = 0;
		bool clearTargetTiles = true;
		// 冷撤回先按候选可见性重建，成功后再提交 CPU history。
		std::optional<RenderItemId> excludedItem;
		// 常规历史恢复的直接回放会借用并清除 L0/L1；就绪恢复降级时只用专用暂存层。
		// 书写或焦点层正在使用时沿用禁止降级的门控（C2a S5），
		// 此时缓存路径失败就直接返回 Failed，由调用方保持该块为“缺失”稍后重试。
		bool allowDirectReplay = true;
		// 渐进冷恢复（C2a S9）：不建合成缓存节点，按层序逐项光栅到预清暂存片并立即应用到 L2。
		// 冷翻页时一页所需节点远超缓存容量，建树大多白做；结果与树路径同为有序重放语义，量化位置不同可有 ±1 差。
		bool preferOrderedReplay = false;
		// 可选诊断，累加成功写回 L2 的瓦片，不改变兼容用的汇总 path。
		CompositionRestoreTileStats* tileStats = nullptr;
		// 就绪恢复按单块提交；writeRects 是该块互不相交的屏幕缺失域，留空表示整块。
		std::span<const RECT> writeRects = {};
		bool readinessRestore = false;
		bool panStripRestore = false;
		// 渐进回翻可直接消费驻留区间；未命中时仍沿用无建树的逐项回放。
		bool reuseResidentNodes = false;
		size_t* residentReplayHits = nullptr;

		InkViewport RasterViewport() const noexcept { return { viewportX, viewportY, rasterKey.scale }; }
	};

	struct CompositionRestoreResult
	{
		CompositionRestorePath path = CompositionRestorePath::Failed;
		RECT dirty = {};
		size_t tileCount = 0;
		DirtyRegion region;
	};

	// 绘制线程独占的 GPU cache；全部方法只提交即时上下文命令，不做 readback/wait。
	// 只统计缓存自身持有的资源引用，不推断驱动实际显存驻留。
	struct InkHistoryGpuResidency
	{
		size_t undoPages = 0, undoSlices = 0;
		size_t compositionPages = 0, compositionSlices = 0;
		size_t hotEntries = 0, residentNodes = 0;
		size_t prebuildNodes = 0;
		uint64_t undoTargetBytes = 0, compositionTargetBytes = 0;
		uint64_t undoRetiringBytes = 0, compositionRetiringBytes = 0;
		uint64_t undoBytes = 0, compositionBytes = 0;
		// 热前像查询与合成节点查询（含驻留区间复用），不把空恒等算子算成缺失。
		GpuCacheLookupCounts undoLookups, compositionLookups;
		size_t hotTiles = 0;
		size_t outsideNodes = 0, outsideHotTiles = 0;
	};

	// 诊断：进程内所有 cache 的 RestoreComposition 调用总数（隐藏窗口测试断言焦点期间不重放 tile）。
	uint64_t CompositionRestoreCallsTotal() noexcept;

	// 低分辨率全页概览（C2a S4）：近似光栅，只作呈现层占位；从不写入 L2，也不参与热前像、粒子取样等读取 L2 的操作。
	inline constexpr float kPageOverviewInitialScale = 1.0f / 8.0f;
	inline constexpr float kPageOverviewMinimumScale = 1.0f / 256.0f;
	inline constexpr int kPageOverviewMaxEdge = 2048;
	inline constexpr int kPageOverviewMaxArea = 1024 * 1024;
	inline constexpr uint64_t kPageOverviewRetainedBytes = 16ull * 1024ull * 1024ull;

	struct PageOverviewRequest
	{
		HistoryCanvasIdentity canvas = {};
		const InkCanvas* documentCanvas = nullptr;
		const CanvasRuntimeHistory* history = nullptr;
		// 页面在最小比例下仍放不下时，以该画布点为中心截取能放下的范围。
		float focusX = 0.0f;
		float focusY = 0.0f;
		// 构建结束后恢复渲染器的屏幕尺寸。
		int screenWidth = 0;
		int screenHeight = 0;
	};

	struct PageOverviewView
	{
		bool built = false;      // 本次结果可信（含空页）；false 表示不可用，调用方不显示占位
		bool available = false;  // 有可显示的纹理；空页为 false
		bool rebuilt = false;    // 本次调用实际重建了纹理
		bool clipped = false;    // 页面超出最小比例能放下的范围，只覆盖焦点附近
		float scale = 0.0f;      // 纹理像素/画布像素
		double originX = 0.0;    // 纹理 (0,0) 像素左上角对应的画布坐标
		double originY = 0.0;
		int width = 0;
		int height = 0;
		size_t drawnItems = 0;
		// 只在下一次概览或缓存操作之前有效；预乘 BGRA8。
		ID3D11ShaderResourceView* srv = nullptr;
	};

	class InkHistoryGpuCache
	{
	public:
		InkHistoryGpuCache();
		~InkHistoryGpuCache();
		InkHistoryGpuCache(InkHistoryGpuCache&&) noexcept;
		InkHistoryGpuCache& operator=(InkHistoryGpuCache&&) noexcept;
		InkHistoryGpuCache(const InkHistoryGpuCache&) = delete;
		InkHistoryGpuCache& operator=(const InkHistoryGpuCache&) = delete;

		bool Initialize(InkRenderer& renderer,
			UndoCachePolicy undoPolicy = {},
			CompositionCachePolicy compositionPolicy = {});
		void Release() noexcept;
		// 绘制线程顶层每轮至多调用一步；返回 false 表示没有推进（如仍有借用）。
		bool NeedsBudgetReclaim() const noexcept;
		bool ReclaimOneBudgetSlot() noexcept;
		void SetUndoPolicy(UndoCachePolicy policy);
		void SetCompositionPolicy(CompositionCachePolicy policy);

		HotPreimageCaptureResult CapturePreimage(
			const HotPreimageCaptureRequest& request);
		bool CommitPreimage(uint64_t ticket) noexcept;
		void CancelPreimage(uint64_t ticket) noexcept;
		// 计划只在绘制线程当前撤回事务内使用，槽位仍由缓存持有。
		std::optional<HotPreimageRestorePlan> FindHotPreimage(
			HistoryCanvasIdentity canvas, RenderItemId item,
			InkHistoryRasterKey rasterKey, InkRasterStateToken currentState) const;
		// clipRect 使用设备栅格坐标；返回屏幕脏区。
		HotPreimagePasteResult PasteHotPreimage(const HotPreimageRestorePlan& plan,
			const InkViewport& viewport, int canvasWidth, int canvasHeight,
			std::optional<RECT> clipRect = std::nullopt);
		void SettleHotPreimage(UndoCacheEntryId entryId, bool consume) noexcept;
		size_t ConsecutiveHotDepth(HistoryCanvasIdentity canvas,
			InkHistoryRasterKey rasterKey, InkRasterStateToken currentState) const noexcept;
		void DiscardHotPreimages() noexcept;

		// 用重叠区的屏幕位差更新环形原点并清空露出条带；失败时调用方整清重建。
		bool TryShiftL2(const RECT& source, const RECT& destination, std::span<const RECT> exposed);
		CompositionRestoreResult RestoreComposition(
			const CompositionRestoreRequest& request);
		bool PrimeCompositionNode(HistoryCanvasIdentity canvas,
			InkHistoryRasterKey rasterKey, const InkCanvas& documentCanvas,
			const CanvasRuntimeHistory& history, CompositionNodeId node,
			SignedTileCoordinate tile, int canvasWidth, int canvasHeight);
		// 按实际恢复区间预建可缓存段；空 frame 表示静止补建，可替换未受保护的离屏节点，均不写 L2。
		bool PrebuildCompositionTile(const CompositionRestoreRequest& request,
			SignedTileCoordinate tile, CompositionPrebuildFrame* prediction = nullptr,
			std::span<const SignedTileCoordinate> postStopLeading = {});
		CompositionPrebuildResult TryPrebuildCompositionTile(const CompositionRestoreRequest& request,
			SignedTileCoordinate tile, CompositionPrebuildFrame* prediction = nullptr,
			std::span<const SignedTileCoordinate> postStopLeading = {});
		// 回收旧栅格和当前画布驻留范围外的槽。evictedEntries 累加移除的节点与失去最后一个槽的热条目。
		size_t EvictOutsideResidency(HistoryCanvasIdentity canvas,
			InkHistoryRasterKey rasterKey, const CanvasRuntimeHistory& history, const RasterCacheBounds& bounds,
			std::span<const SignedTileCoordinate> protectedTiles, size_t* evictedEntries = nullptr,
			bool staleRasterOnly = false);
		// 仅在绘制线程顶层静止空闲点调用。每次最多释放一张全空页。
		bool ReleaseEmptyPageAtRest() noexcept;
		// 同一空闲点内最多迁移一个存活槽，物理槽引用不能跨调用借用。
		HistoryCacheCompactionStep CompactOneSlotAtRest(HistoryCanvasIdentity canvas, InkHistoryRasterKey rasterKey,
			const CanvasRuntimeHistory& history) noexcept;
		InkHistoryGpuResidency Residency(HistoryCanvasIdentity canvas,
			InkHistoryRasterKey rasterKey, const RasterCacheBounds& bounds) const noexcept;
		void DiscardCompositionCache() noexcept;
		// 让普通历史恢复和空闲维护造成的重建也归入当前诊断帧。
		void SetPrebuildDiagnosticStats(CompositionRestoreTileStats* stats) noexcept;
		uint64_t NextCompositionBuildKey() const noexcept; // 诊断用的帧首缓存节点分界。
		InkHistoryGpuResidency Residency() const noexcept;

		// 诊断：累计 RestoreComposition 调用次数，用于断言编辑焦点期间不重放 tile。
		uint64_t CompositionRestoreCount() const noexcept;
		// 测试专用：切换为提速前的合成节点构建路径，供逐字节 A/B 对比。
		void SetLegacyRasterReferenceForTesting(bool enabled) noexcept;
		// 测试专用：模拟没有 D3D11.1 ClearView 能力的设备，走局部清除的复制回退路径。
		void DisableClearViewForTesting() noexcept;
		// 测试专用：让指定瓦片的节点跨越空闲淘汰安全点保持 pin。
		size_t SetCompositionTilePinnedForTesting(HistoryCanvasIdentity canvas, InkHistoryRasterKey rasterKey,
			SignedTileCoordinate tile, bool pinned);
		void SetUndoPageAllocationFailureForTesting(bool enabled) noexcept;
		// 测试专用：从 1 开始计数，在指定节点保留槽后、光栅化前抛出一次异常。
		void ThrowOnCompositionRegistrationForTesting(size_t registration) noexcept;
		void ThrowOnOverviewDrawForTesting() noexcept;
		// 测试专用：在下一次采集取用物理槽后、交出热票据前抛出一次异常。
		void ThrowBeforeUndoCapturePublishForTesting() noexcept;
		// 累计成功创建的页纹理（含算子暂存页）；合成页的 Add / Retain 各计一次。
		uint64_t PageTextureAllocationsForTesting() const noexcept;
		std::optional<uint32_t> CompositionPageForTesting(HistoryCanvasIdentity canvas,
			InkHistoryRasterKey rasterKey, SignedTileCoordinate tile) const noexcept;
		std::optional<uint32_t> HotPageForTesting(uint64_t ticket, SignedTileCoordinate tile) const noexcept;
		// 测试专用：在下一次迁移拷贝之后、物理引用提交之前模拟设备丢失。
		void FailCompactionCopyForTesting() noexcept;

		// 取得当前历史内容的概览；内容戳未变时直接复用，否则整页重建。
		PageOverviewView EnsurePageOverview(const PageOverviewRequest& request);
		// 合成只查新鲜概览，不能触发整页构建。
		PageOverviewView FindPageOverview(HistoryCanvasIdentity canvas, uint64_t contentStamp) const noexcept;
		// 新追加一项后增量画进概览：要求概览恰好对应追加前的内容（previousStamp）且新项落在覆盖范围内；
		// 否则把该画布的概览标为过期并返回 false，下次 Ensure 时整页重建。
		bool AppendPageOverviewItem(const PageOverviewRequest& request,
			RenderItemId item, uint64_t previousStamp);
		// 该画布的概览不再代表当前内容（Undo、Redo、Replace、Clear 等）。
		void MarkPageOverviewStale(HistoryCanvasIdentity canvas) noexcept;
		void DiscardPageOverviews() noexcept;
		void ResetResourceLookupCounts() noexcept;
		// 诊断：概览纹理与暂存层占用的字节数。
		uint64_t PageOverviewBytes() const noexcept;

	private:
		struct Impl;
		std::unique_ptr<Impl> impl_;
	};

	class CacheBudgetDiagnostics
	{
	public:
		void Applied(const InkHistoryGpuCache& cache, uint64_t generation);
		bool Pending() const noexcept { return pending_; }
		bool AfterStep(const InkHistoryGpuCache& cache, bool progressed);

	private:
		bool pending_ = false;
		uint64_t generation_ = 0, steps_ = 0;
		double startedMs_ = 0;
	};
}

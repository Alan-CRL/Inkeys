#pragma once

#include "Draw3.CompositionClock.h"
#include <windows.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstddef>
#include <span>
#include <utility>
#include <limits>
#include <optional>
#include <vector>

namespace Inkeys::Drawing::Draw3::Layers
{
	enum class LayerKind { ShapeEditor, Controls, Cursor };
	// order 与 LayerKind 的槽位一一对应，显示顺序只用于挂接 visual 和重放脏区。
	inline constexpr std::array order{ LayerKind::ShapeEditor, LayerKind::Controls, LayerKind::Cursor };
	inline constexpr auto DisplayOrder(bool whiteboard) noexcept
	{
		return whiteboard ? std::array{ LayerKind::ShapeEditor, LayerKind::Cursor, LayerKind::Controls } : order;
	}

	struct LayerSleepLatch { bool sleeping = false, finalFramePending = false; };
	struct LayerDebugFrames { RECT damage{}; bool finalFrame = false, showCapacity = false; };
	// 与 UI3 SurfaceCapacityPolicy 同值；头文件不能导入模块，由 TransparentPresentation 映射。
	enum class CapacityPolicy : std::uint8_t { Fit, Dynamic, Viewport };
	struct LayerTile
	{
		RECT bounds{};
		SIZE capacity{};
		CapacityPolicy capacityPolicy = CapacityPolicy::Fit;
		SIZE capacityReserve{}; // Viewport：动画包络尺寸（块局部）。
		bool capacityAnimating = false; // Viewport：本帧仍在动画，容量只扩不收。
		bool visible = true, redraw = true;
		// 局部重画：partial 时 damage 是相对该块上一次光栅的块局部损伤（空表示无像素变化）；否则整块重画。
		bool partial = false;
		RECT damage{};
		LayerDebugFrames debug;
		bool alignPixelQuads = false; // 使用 fwidth 的图元需要与画布相同的 2×2 像素组起点。
		std::uint64_t mainBarHitVersion = 0; // 新目标首批受理前不能借用旧目标的命中。
		RECT mainBarBody{}; // 已提交主栏本体的客户区范围，弹出面板不参与形状编辑避让。
		SIZE capacityFloor{}; // 白板主栏本批保留的纹理下限，不参与绘制、命中和损伤。
	};
	// 蓝框沿实际分配的纹理边界绘制；命中与业务绘制仍使用 bounds。
	inline RECT LayerDisplayBounds(const LayerTile& tile) noexcept
	{
		RECT rect = tile.bounds;
		if (tile.debug.showCapacity)
		{
			rect.right = LONG((std::min)(std::int64_t((std::numeric_limits<LONG>::max)()), std::int64_t(rect.left) + tile.capacity.cx));
			rect.bottom = LONG((std::min)(std::int64_t((std::numeric_limits<LONG>::max)()), std::int64_t(rect.top) + tile.capacity.cy));
		}
		return rect;
	}

	struct PresentationLayer
	{
		LayerKind kind{};
		std::vector<LayerTile> tiles;
		LayerClock clock;
		LayerSleepLatch sleep;
		bool withdrawingHit = false; // 退场的首批在本轮受理前不能让位给后续动画。
		// 宿主有推进需求：准入后先开批次推进，再按各块损伤决定是否光栅（不再靠预标 redraw）。开批次、冻结与隐藏取消时清除。
		bool advanceRequested = false;
		std::uint64_t candidateRevision = 0, committedRevision = 0;
	};

	// 退场先撤下屏上旧命中。连续动画按预算排期，保底单元在画布提交后执行。
	inline bool AdmitLayerBatch(LayerWorkBudget& budget, bool guarantee, bool withdrawingHit,
		double nowMs, double deadlineMs, double reserveMs, std::span<const size_t> dirty) noexcept
	{
		return guarantee || withdrawingHit || dirty.empty() ||
			budget.Admit(nowMs, deadlineMs, reserveMs, budget.UnitEstimateMs(BatchMode::WholeBatch, dirty));
	}

	enum class SubmitResult { Unchanged, Accepted, Retry, Recover };
	struct CommittedLayer
	{
		std::uint64_t revision = 0;
		std::vector<LayerTile> tiles;
	};

	// 全部隐藏的计时从最后一个可见块消失时开始。未分配的桌面不会进入宽限期。
	struct CleanCanvasLifetime
	{
		static constexpr std::uint64_t hiddenGraceMs = 3000;
		std::optional<std::uint64_t> hiddenSince;
		bool Needed(bool allocated, bool whiteboard, bool selection, bool visible, std::uint64_t now)
		{
			if (whiteboard || selection || visible || !allocated)
			{
				hiddenSince.reset();
				return whiteboard || (!selection && visible);
			}
			if (!hiddenSince) hiddenSince = now;
			return now - *hiddenSince <= hiddenGraceMs;
		}
	};

	struct ManualDamage
	{
		RECT surface;
		std::array<RECT, 16> rects{};
		size_t count = 0;
		bool single = false;

		void Add(RECT rect)
		{
			if (!IntersectRect(&rect, &rect, &surface)) return;
			for (size_t i = 0; i < count;)
			{
				RECT overlap;
				if (!single && !IntersectRect(&overlap, &rects[i], &rect)) { ++i; continue; }
				UnionRect(&rect, &rect, &rects[i]);
				rects[i] = rects[--count];
				i = 0; // 外接矩形可能覆盖先前独立的一块。
			}
			if (count == rects.size())
			{
				single = true;
				while (count) UnionRect(&rect, &rect, &rects[--count]);
			}
			rects[count++] = rect;
		}
		std::span<const RECT> Regions() const { return {rects.data(), count}; }
	};

	// 块内容变化需要重新光栅化；同尺寸位移只改变 visual 或手动合成的位置。
	inline bool TileNeedsRaster(const LayerTile& tile, const LayerTile& old) noexcept
	{
		return tile.redraw || tile.alignPixelQuads != old.alignPixelQuads ||
			tile.capacity.cx != old.capacity.cx || tile.capacity.cy != old.capacity.cy ||
			tile.bounds.right - tile.bounds.left != old.bounds.right - old.bounds.left ||
			tile.bounds.bottom - tile.bounds.top != old.bounds.bottom - old.bounds.top;
	}

	inline bool TileChanged(const LayerTile& tile, const LayerTile& old, bool hidden)
	{
		// 末帧标记只改变调试框（红框收起）；关闭调试框时不为它多提交一次。
		const bool finalFrameChanged = (tile.debug.showCapacity || old.debug.showCapacity) && tile.debug.finalFrame != old.debug.finalFrame;
		return !EqualRect(&tile.mainBarBody, &old.mainBarBody) || finalFrameChanged || tile.debug.showCapacity != old.debug.showCapacity ||
			(tile.debug.showCapacity && !EqualRect(&tile.debug.damage, &old.debug.damage)) ||
			// 控件批次可以三块都无需光栅，仍要受理新的命中版本并排下一帧。
			tile.mainBarHitVersion != old.mainBarHitVersion ||
			tile.redraw || tile.alignPixelQuads != old.alignPixelQuads || !EqualRect(&tile.bounds, &old.bounds) || tile.capacity.cx != old.capacity.cx ||
			tile.capacity.cy != old.capacity.cy || (tile.visible && !hidden) != old.visible;
	}

	// 生命周期按已提交块统计，失败候选不会产生一次虚假的创建或释放。
	struct LayerDiagnostics
	{
		bool enabled = false;
		double maxDelayMs = 0.0;
		std::uint64_t created = 0, grown = 0, released = 0;
		std::uint64_t cleanCreated = 0, cleanReleased = 0, presents = 0, commits = 0;
		std::uint64_t sleepFrames = 0, activityWakes = 0;
		// 层纹理（DComp surface／手动合成纹理）新建与备用复用次数；对齐临时纹理新建次数。
		std::uint64_t surfacesCreated = 0, surfacesReused = 0, scratchCreated = 0;
		std::array<std::uint64_t, 3> controlWakes{}; // General、Command、Layer 控制标记实际出队次数。
		std::array<std::uint64_t, 5> unitCost{}; // ≤1、≤2、≤4、≤8、>8 ms。
		std::array<std::uint64_t, 5> batchCost{};
		static size_t CostBucket(double ms) noexcept { return ms <= 1 ? 0 : ms <= 2 ? 1 : ms <= 4 ? 2 : ms <= 8 ? 3 : 4; }
	};

	// 实机采样只在绘制线程访问。有待提交的候选跨汇总窗口保留，避免割断阶段时间。
	struct WhiteboardPacingDiagnostics
	{
		class TimingSamples
		{
		public:
			void Add(double ms) noexcept
			{
				if (!std::isfinite(ms) || ms < 0) return;
				const auto bucket = ms <= lastBucketMs ? static_cast<size_t>(std::ceil(ms)) : lastBucketMs + 1;
				++buckets_[bucket];
				++count_;
				maxMs_ = (std::max)(maxMs_, ms);
			}

			std::uint64_t Count() const noexcept { return count_; }
			double MaxMs() const noexcept { return maxMs_; }

			// 最近秩分位数取 1 ms 桶的上界，超过有限桶的尾部使用实际最大值。
			double PercentileMs(unsigned percent) const noexcept
			{
				if (!count_) return 0;
				auto rank = (count_ * std::clamp(percent, 1u, 100u) + 99) / 100;
				for (size_t i = 0; i <= lastBucketMs; ++i)
				{
					if (rank <= buckets_[i]) return (std::min)(maxMs_, static_cast<double>(i));
					rank -= buckets_[i];
				}
				return maxMs_;
			}

		private:
			static constexpr size_t lastBucketMs = 128;
			std::array<std::uint64_t, lastBucketMs + 2> buckets_{};
			std::uint64_t count_ = 0;
			double maxMs_ = 0;
		};

		struct Batch
		{
			double dueMs = 0, startedMs = 0, readyMs = 0, presentedMs = 0, gapMs = 0;
			double planMs = 0, workMs = 0, rasterMs = 0, maxTileRasterMs = 0;
			unsigned deferred = 0, estimated = 0, painted = 0, workAttempts = 0;
			bool guarantee = false, withdrawal = false, pixels = false, withCanvas = false;
			std::uint64_t revision = 0;
		};
		bool enabled = false;
		int uiFps = 0;
		double canvasFps = 0, reportStartMs = 0, previousUiMs = 0;
		struct Window
		{
			unsigned deferred = 0, normal = 0, guarantee = 0, withdrawal = 0, empty = 0;
			unsigned accepted = 0, withCanvas = 0, canvas = 0, rejected = 0;
			unsigned manualSubmits = 0, manualCursorOnly = 0, manualWithControls = 0;
			std::uint64_t totalManualDamagePx = 0, maxManualDamagePx = 0;
			double totalManualComposeMs = 0, maxManualComposeMs = 0, totalManualPresentMs = 0, maxManualPresentMs = 0;
			unsigned deadlineSamples = 0, planSamples = 0, workAttempts = 0, tileRasterSamples = 0;
			double deadlineLateMs = 0;
			double admissionMs = 0, prepareMs = 0, submitMs = 0;
			double planMs = 0, workMs = 0, rasterMs = 0;
			double maxPlanMs = 0, maxCandidateWorkMs = 0, maxCandidateRasterMs = 0, maxTileRasterMs = 0;
			TimingSamples inkUiGaps, canvasGaps, firstCanvasLags;
			Batch worstUi{}, worstInkUi{};
		} window;
		Batch pending{};

		void RecordDeadlineWake(double lateMs) noexcept
		{
			if (!enabled || !std::isfinite(lateMs)) return;
			++window.deadlineSamples;
			window.deadlineLateMs = (std::max)(window.deadlineLateMs, lateMs);
		}

		void ContactStarted(double nowMs) noexcept
		{
			if (!enabled) return;
			ContactEnded();
			contactStartMs_ = nowMs;
		}

		void ContactEnded() noexcept
		{
			contactStartMs_.reset();
			previousCanvasMs_.reset();
			previousContactUiMs_.reset();
		}

		void RecordPlan(double ms) noexcept
		{
			++window.planSamples;
			pending.planMs += ms;
			window.planMs += ms;
			window.maxPlanMs = (std::max)(window.maxPlanMs, ms);
		}

		void RecordPreparationAttempt(double ms) noexcept
		{
			++window.workAttempts;
			++pending.workAttempts;
			pending.workMs += ms;
			window.workMs += ms;
		}

		void RecordTileRaster(double ms) noexcept
		{
			++window.tileRasterSamples;
			pending.rasterMs += ms;
			pending.maxTileRasterMs = (std::max)(pending.maxTileRasterMs, ms);
			window.rasterMs += ms;
			window.maxTileRasterMs = (std::max)(window.maxTileRasterMs, ms);
		}

		void Prepared(double startedMs, double readyMs, unsigned estimated, unsigned painted,
			bool guarantee, bool withdrawal, bool pixels) noexcept
		{
			auto& batch = pending;
			if (!batch.dueMs) batch.dueMs = startedMs;
			batch.startedMs = startedMs;
			batch.readyMs = readyMs;
			batch.estimated = estimated;
			batch.painted = painted;
			batch.guarantee = guarantee;
			batch.withdrawal = withdrawal;
			batch.pixels = pixels;
			if (pixels)
			{
				if (guarantee) ++window.guarantee;
				else if (withdrawal) ++window.withdrawal;
				else ++window.normal;
			}
			window.admissionMs = (std::max)(window.admissionMs, startedMs - batch.dueMs);
			window.prepareMs = (std::max)(window.prepareMs, readyMs - startedMs);
			window.maxCandidateWorkMs = (std::max)(window.maxCandidateWorkMs, batch.workMs);
			window.maxCandidateRasterMs = (std::max)(window.maxCandidateRasterMs, batch.rasterMs);
		}

		void Accept(std::uint64_t revision, double nowMs, bool withCanvas) noexcept
		{
			auto batch = std::exchange(pending, {});
			if (batch.readyMs == 0) return;
			if (!batch.pixels) { ++window.empty; return; }
			++window.accepted;
			window.withCanvas += withCanvas;
			batch.revision = revision;
			batch.presentedMs = nowMs;
			batch.withCanvas = withCanvas;
			if (previousUiMs > 0) batch.gapMs = nowMs - previousUiMs;
			previousUiMs = nowMs;
			if (contactStartMs_ && nowMs >= *contactStartMs_)
			{
				if (previousContactUiMs_)
				{
					auto inkBatch = batch;
					inkBatch.gapMs = nowMs - *previousContactUiMs_;
					window.inkUiGaps.Add(inkBatch.gapMs);
					if (!window.worstInkUi.revision || inkBatch.gapMs > window.worstInkUi.gapMs)
						window.worstInkUi = inkBatch;
				}
				previousContactUiMs_ = nowMs;
			}
			window.submitMs = (std::max)(window.submitMs, nowMs - batch.readyMs);
			if (!window.worstUi.revision || batch.gapMs > window.worstUi.gapMs)
				window.worstUi = batch;
		}

		void CanvasSubmitted(double nowMs) noexcept
		{
			++window.canvas;
			if (!contactStartMs_ || nowMs < *contactStartMs_) return;
			if (previousCanvasMs_) window.canvasGaps.Add(nowMs - *previousCanvasMs_);
			else window.firstCanvasLags.Add(nowMs - *contactStartMs_);
			previousCanvasMs_ = nowMs;
		}

	private:
		// 每次落笔重置两条间隔链，汇总窗口切换时保留同一次接触的前帧。
		std::optional<double> contactStartMs_, previousCanvasMs_, previousContactUiMs_;
	};

	class LayerTable
	{
	public:
		LayerDiagnostics diagnostics;
		WhiteboardPacingDiagnostics whiteboardPacing;
		std::array<LayerWorkBudget, order.size()> workBudget;
		// 仅在一次提交事务内设置。顺延层继续以已提交的边界和纹理参与本轮合成。
		std::array<bool, order.size()> deferred{};
		template<class Paint>
		HRESULT MeasureTile(LayerKind kind, size_t index, Paint paint, double* measuredMs = nullptr)
		{
			const auto begin = std::chrono::steady_clock::now();
			const HRESULT result = paint();
			const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
			workBudget[static_cast<size_t>(kind)].RecordTile(index, ms);
			if (diagnostics.enabled) ++diagnostics.unitCost[LayerDiagnostics::CostBucket(ms)];
			if (measuredMs) *measuredMs = ms;
			return result;
		}
		SubmitResult RejectCandidate() noexcept
		{
			++rejections_;
			const bool repeated = retry_;
			retry_ = true;
			return repeated ? SubmitResult::Recover : SubmitResult::Retry;
		}
		std::uint64_t RejectionCount() const noexcept { return rejections_; }
		bool NeedsRebuild() const noexcept { return retry_; }
		bool LayerChanged(size_t i, bool hidden) const noexcept
		{
			const auto& old = committed_[i].tiles;
			const auto& slot = layers[i];
			if ((slot ? slot->tiles.size() : 0) != old.size()) return true;
			if (slot && slot->advanceRequested) return true;
			if (retry_ && !old.empty()) return true;
			for (size_t j = 0; j < old.size(); ++j)
				if (TileChanged(slot->tiles[j], old[j], hidden)) return true;
			return false;
		}
		// 固定槽按 Z 序遍历，空槽不占合成资源。
		std::array<std::optional<PresentationLayer>, order.size()> layers;
		PresentationLayer& Ensure(LayerKind kind)
		{
			const auto index = static_cast<size_t>(kind);
			auto& slot = layers[index];
			if (!slot)
			{
				auto& layer = slot.emplace();
				layer.kind = kind;
				layer.candidateRevision = layer.committedRevision = committed_[index].revision;
			}
			return *slot;
		}
		const CommittedLayer& Committed(LayerKind kind) const noexcept
		{
			return committed_[static_cast<size_t>(kind)];
		}
		RECT CommittedWhiteboardBarOnScreen(POINT origin) const noexcept
		{
			const auto& controls = Committed(LayerKind::Controls).tiles;
			if (controls.empty() || !controls.front().visible) return {};
			// 主栏占控件层首块；形状编辑的避让坐标是屏幕像素，不包含纹理的扩容留白。
			RECT bar = controls.front().mainBarBody;
			if (IsRectEmpty(&bar)) return {};
			OffsetRect(&bar, origin.x, origin.y);
			return bar;
		}
		std::span<const LayerTile> TilesForSubmit(size_t i, bool committedOnly = false) const noexcept
		{
			if (committedOnly || deferred[i]) return committed_[i].tiles;
			if (layers[i]) return layers[i]->tiles;
			return {};
		}
		bool HasTiles() const noexcept
		{
			for (size_t i = 0; i < layers.size(); ++i) if (!TilesForSubmit(i).empty()) return true;
			return false;
		}
		bool HasVisibleTiles(RECT region) const noexcept
		{
			RECT clip;
			for (size_t i = 0; i < layers.size(); ++i)
				for (const auto& tile : TilesForSubmit(i))
				{
					const RECT display = LayerDisplayBounds(tile);
					if (tile.visible && IntersectRect(&clip, &region, &display)) return true;
				}
			return false;
		}
		bool HasChanges(bool hidden) const noexcept
		{
			if (retry_ && std::none_of(deferred.begin(), deferred.end(), [](bool d) { return d; })) return true;
			for (size_t i = 0; i < layers.size(); ++i)
				if (!deferred[i] && LayerChanged(i, hidden)) return true;
			return false;
		}
		// 只由业务变化激活层。末帧的候选状态在提交成功后才消耗，拒收时继续重试。
		void UpdateSleepFrames(bool debugEnabled, bool hidden, bool cursorDue = true, bool editorDue = true,
			const std::array<bool, order.size()>& prepared = {}, bool controlsDue = true) noexcept
		{
			for (auto& slot : layers) if (slot)
			{
				auto& layer = *slot;
				if (prepared[static_cast<size_t>(layer.kind)]) continue;
				const auto& old = Committed(layer.kind).tiles;
				bool active = layer.tiles.size() != old.size() || layer.advanceRequested;
				for (size_t i = 0; !active && i < old.size(); ++i)
				{
					const auto& tile = layer.tiles[i];
					active = tile.redraw || (tile.visible && !hidden) != old[i].visible ||
						!EqualRect(&tile.bounds, &old[i].bounds) || tile.alignPixelQuads != old[i].alignPixelQuads ||
						tile.capacity.cx != old[i].capacity.cx || tile.capacity.cy != old[i].capacity.cy ||
						(tile.visible && !hidden && debugEnabled != old[i].debug.showCapacity);
				}
				const bool due = layer.kind == LayerKind::Controls ? controlsDue : layer.kind == LayerKind::Cursor ? cursorDue : editorDue;
				for (size_t i = 0; i < layer.tiles.size(); ++i)
				{
					auto& tile = layer.tiles[i];
					tile.debug.showCapacity = tile.visible && !hidden && debugEnabled;
					// 控件层各块的末帧由宿主逐块给出（主栏块与翻页块各自锁存）：层未活动时沿用已提交块自己的末帧，
					// 不能因层级状态把仍在动画的块标成末帧，也不能把已独立到末帧的块改回活动。
					const bool ownFinal = layer.kind == LayerKind::Controls && i < old.size() && old[i].debug.finalFrame;
					tile.debug.finalFrame = tile.visible && !hidden && !active &&
						((due && layer.sleep.finalFramePending) || layer.sleep.sleeping || ownFinal);
					if (!tile.debug.showCapacity) tile.debug.damage = {};
					else if (tile.debug.finalFrame || (active && (i >= old.size() || TileNeedsRaster(tile, old[i]))))
						tile.debug.damage = {0, 0, tile.bounds.right - tile.bounds.left, tile.bounds.bottom - tile.bounds.top};
					else if (active) tile.debug.damage = {}; // 只移位或其他块重画：清去上一帧框，不误标为重画。
					else if (i < old.size()) tile.debug.damage = old[i].debug.damage;
				}
			}
		}
		bool HasPendingFinalFrame() const noexcept
		{
			for (const auto& slot : layers) if (slot && slot->sleep.finalFramePending) return true;
			return false;
		}
		void AddChangedBounds(ManualDamage& damage, bool hidden) const
		{
			AddChangedBounds(damage, hidden, [](size_t, size_t) { return true; });
		}
		template<class CanUsePartial>
		void AddChangedBounds(ManualDamage& damage, bool hidden, CanUsePartial canUsePartial,
			std::optional<RECT> shapeCarry = RECT{}) const
		{
			for (size_t i = 0; i < layers.size(); ++i)
			{
				const auto& old = committed_[i].tiles;
				const auto& slot = layers[i];
				const size_t count = slot ? slot->tiles.size() : 0;
				if (deferred[i]) continue;
				for (size_t j = 0; j < (std::max)(old.size(), count); ++j)
				{
					if (!retry_ && j < old.size() && j < count)
					{
						const auto& tile = slot->tiles[j];
						const auto& prior = old[j];
						if (!TileChanged(tile, prior, hidden)) continue;
						// 编辑器只有一个块。未上屏的局部变化也要合成，空 optional 表示必须整块恢复。
						const bool editor = i == static_cast<size_t>(LayerKind::ShapeEditor) && j == 0;
						if (!hidden && prior.visible && tile.visible && tile.redraw && tile.partial && (!editor || shapeCarry) &&
							!prior.debug.showCapacity && !tile.debug.showCapacity && tile.alignPixelQuads == prior.alignPixelQuads &&
							EqualRect(&tile.bounds, &prior.bounds) && tile.capacity.cx == prior.capacity.cx &&
							tile.capacity.cy == prior.capacity.cy && canUsePartial(i, j))
						{
							// 备用纹理补齐历史时可多画。屏上只需更新相对已提交版本变化的部分。
							// 局部变化全在输出区外时退回整块：否则损伤为空，候选进不了提交、一直等待受理。
							RECT local = tile.damage, visible{};
							if (editor) UnionRect(&local, &tile.damage, &*shapeCarry);
							OffsetRect(&local, tile.bounds.left, tile.bounds.top);
							if (IntersectRect(&local, &local, &tile.bounds) && IntersectRect(&visible, &local, &damage.surface))
							{
								damage.Add(local);
								continue;
							}
						}
					}
					if (j < old.size() && old[j].visible) damage.Add(LayerDisplayBounds(old[j]));
					if (j < count && slot->tiles[j].visible && !hidden) damage.Add(LayerDisplayBounds(slot->tiles[j]));
				}
			}
		}
		template<class Draw>
		bool DrawIntersecting(RECT dirty, std::span<const LayerKind> displayOrder, Draw draw,
			bool committedOnly = false, bool includeCapacity = false) const
		{
			// 恢复底图后，静止的相交块也要重新混合，半透明控件不能按外框剔除下层。
			for (auto kind : displayOrder)
			{
				const auto tiles = TilesForSubmit(static_cast<size_t>(kind), committedOnly);
				for (size_t j = 0; j < tiles.size(); ++j)
				{
					const auto& tile = tiles[j];
					RECT clip{};
					const RECT bounds = includeCapacity ? LayerDisplayBounds(tile) : tile.bounds;
					if (tile.visible && IntersectRect(&clip, &dirty, &bounds) && !draw(kind, j, tile, clip)) return false;
				}
			}
			return true;
		}
		void Invalidate() noexcept
		{
			if (diagnostics.enabled)
				for (const auto& layer : committed_) diagnostics.released += layer.tiles.size();
			committed_ = {};
			retry_ = false;
			for (auto& layer : layers) if (layer)
			{
				layer->committedRevision = layer->candidateRevision = 0;
				layer->sleep = {};
				layer->withdrawingHit = false;
				for (auto& tile : layer->tiles) tile.redraw = true;
			}
		}

		// apply 准备候选，commit 确认 DComp 批次受理或手动输出提交成功，然后才发布命中。
		template<class Apply, class Commit>
		SubmitResult Submit(Apply apply, Commit commit, bool hidden = false)
		{
			std::array<bool, order.size()> changed{};
			std::array<CommittedLayer, order.size()> next;
			bool any = retry_;
			if (retry_ && std::any_of(deferred.begin(), deferred.end(), [](bool d) { return d; }))
				return SubmitResult::Unchanged; // 失败后的树须整批重建。
			for (size_t i = 0; i < layers.size(); ++i)
			{
				const auto& old = committed_[i].tiles;
				const auto& slot = layers[i];
				const size_t count = slot ? slot->tiles.size() : 0;
				if (deferred[i]) continue;
				bool dirty = count != old.size() || (retry_ && count);
				for (size_t j = 0; !dirty && j < count; ++j)
				{
					const auto& t = slot->tiles[j];
					const auto& c = old[j];
					dirty = TileChanged(t, c, hidden);
				}
				if (!dirty) continue;
				changed[i] = any = true;
				if (slot) next[i].tiles = slot->tiles;
				for (auto& tile : next[i].tiles) { tile.redraw = false; tile.visible &= !hidden; }
				next[i].revision = ++sequence_;
			}
			if (!any)
			{
				for (size_t i = 0; i < layers.size(); ++i) AdvanceIdleLatch(i, hidden);
				return SubmitResult::Unchanged;
			}
			bool ok = apply(changed, retry_);
			if (ok)
			{
				for (size_t i = 0; i < layers.size(); ++i)
					if (changed[i] && layers[i]) layers[i]->candidateRevision = next[i].revision;
				ok = commit();
			}
			if (!ok)
			{
				for (auto& layer : layers) if (layer) layer->candidateRevision = layer->committedRevision;
				return RejectCandidate();
			}
			for (size_t i = 0; i < layers.size(); ++i) if (changed[i])
			{
				if (diagnostics.enabled)
				{
					const auto& prior = committed_[i].tiles;
					const auto& current = next[i].tiles;
					const size_t retained = (std::min)(prior.size(), current.size());
					diagnostics.created += current.size() - retained;
					diagnostics.released += prior.size() - retained;
					for (size_t j = 0; j < retained; ++j)
						if (current[j].capacity.cx > prior[j].capacity.cx || current[j].capacity.cy > prior[j].capacity.cy)
							++diagnostics.grown;
				}
				committed_[i] = std::move(next[i]);
				if (!layers[i]) continue;
				layers[i]->committedRevision = committed_[i].revision;
				layers[i]->withdrawingHit = false;
				auto& sleep = layers[i]->sleep;
				const auto& tiles = committed_[i].tiles;
				const bool visible = std::any_of(tiles.begin(), tiles.end(), [](const LayerTile& t) { return t.visible; });
				// 层级休眠要求所有可见块都到末帧：控件层的主栏块可先于翻页块独立到末帧，
				// 不能因此把整层判为休眠（容量收回与调试末帧都按层级休眠读取）。
				const bool final = visible && std::all_of(tiles.begin(), tiles.end(), [](const LayerTile& t) { return !t.visible || t.debug.finalFrame; });
				if (diagnostics.enabled && final && sleep.finalFramePending) ++diagnostics.sleepFrames;
				if (diagnostics.enabled && visible && !final && sleep.sleeping) ++diagnostics.activityWakes;
				sleep.sleeping = !visible || final;
				sleep.finalFramePending = visible && !final;
				for (auto& tile : layers[i]->tiles) tile.redraw = false;
			}
			for (size_t i = 0; i < layers.size(); ++i) if (!changed[i]) AdvanceIdleLatch(i, hidden);
			retry_ = false;
			return SubmitResult::Accepted;
		}
		// 调用方在进入 Submit 前就判定无块变化（主循环、手动合成）时，同样推进无像素变化的末帧锁存。有变化的层留给提交。
		void SettleUnchanged(bool hidden) noexcept
		{
			if (retry_) return;
			for (size_t i = 0; i < layers.size(); ++i)
				if (!deferred[i] && !LayerChanged(i, hidden)) AdvanceIdleLatch(i, hidden);
		}
	private:
		// 关闭调试框时末帧没有像素变化：不提交，按受理后的同一规则把锁存推进为休眠，层随之停止唤醒。
		void AdvanceIdleLatch(size_t i, bool hidden) noexcept
		{
			auto& layer = layers[i];
			if (!layer || deferred[i] || !layer->sleep.finalFramePending) return;
			const auto& tiles = layer->tiles;
			// 与受理时同一规则：所有可见块都到末帧才休眠。
			const bool final = !hidden && std::any_of(tiles.begin(), tiles.end(), [](const LayerTile& t) { return t.visible; })
				&& std::all_of(tiles.begin(), tiles.end(), [](const LayerTile& t) { return !t.visible || t.debug.finalFrame; });
			if (!final) return;
			if (diagnostics.enabled) ++diagnostics.sleepFrames;
			layer->sleep.sleeping = true;
			layer->sleep.finalFramePending = false;
		}
		std::array<CommittedLayer, order.size()> committed_;
		std::uint64_t sequence_ = 0, rejections_ = 0;
		bool retry_ = false;
	};
}

#pragma once

#include "Draw3.CompositionClock.h"
#include <windows.h>
#include <algorithm>
#include <array>
#include <chrono>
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
	inline constexpr std::array order{ LayerKind::ShapeEditor, LayerKind::Controls, LayerKind::Cursor };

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

	class LayerTable
	{
	public:
		LayerDiagnostics diagnostics;
		std::array<LayerWorkBudget, order.size()> workBudget;
		// 仅在一次提交事务内设置。顺延层继续以已提交的边界和纹理参与本轮合成。
		std::array<bool, order.size()> deferred{};
		template<class Paint>
		HRESULT MeasureTile(LayerKind kind, size_t index, Paint paint)
		{
			const auto begin = std::chrono::steady_clock::now();
			const HRESULT result = paint();
			const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
			workBudget[static_cast<size_t>(kind)].RecordTile(index, ms);
			if (diagnostics.enabled) ++diagnostics.unitCost[LayerDiagnostics::CostBucket(ms)];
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
		void AddChangedBounds(ManualDamage& damage, bool hidden, std::optional<RECT> shapeCarry = RECT{}) const
		{
			for (size_t i = 0; i < layers.size(); ++i)
			{
				const auto& old = committed_[i].tiles;
				const auto& slot = layers[i];
				const size_t count = slot ? slot->tiles.size() : 0;
				if (deferred[i]) continue;
				for (size_t j = 0; j < (std::max)(old.size(), count); ++j)
				{
					if (!retry_ && j < old.size() && j < count && !TileChanged(slot->tiles[j], old[j], hidden)) continue;
					// 编辑器只有一个块。坐标和显示条件稳定时，只合成上次上屏后变化的像素。
					// 空 optional 表示已有未受理的整块光栅；备用纹理自身的历史损伤由光栅阶段维护。
					if (i == static_cast<size_t>(LayerKind::ShapeEditor) && j == 0 && shapeCarry &&
						!retry_ && !hidden && j < old.size() && j < count)
					{
						const auto& before = old[j];
						const auto& next = slot->tiles[j];
						if (next.redraw && next.partial && before.visible && next.visible &&
							!before.debug.showCapacity && !next.debug.showCapacity &&
							before.alignPixelQuads == next.alignPixelQuads &&
							before.capacity.cx == next.capacity.cx && before.capacity.cy == next.capacity.cy &&
							EqualRect(&before.bounds, &next.bounds))
						{
							RECT changed{};
							UnionRect(&changed, &next.damage, &*shapeCarry);
							const RECT extent{0, 0, next.bounds.right - next.bounds.left, next.bounds.bottom - next.bounds.top};
							if (IntersectRect(&changed, &changed, &extent))
							{
								OffsetRect(&changed, next.bounds.left, next.bounds.top);
								damage.Add(changed);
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
		bool DrawIntersecting(RECT dirty, Draw draw, bool committedOnly = false, bool includeCapacity = false) const
		{
			for (auto kind : order)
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

#include "../../Inkeys/Inkeys/Drawing/Draw3/Draw3.CompositionClock.h"
#include "../support/Record.h"
#include "../../Inkeys/Inkeys/Drawing/Draw3/Draw3.PresentationLayers.h"
#include "../../Inkeys/Inkeys/Drawing/Draw3/Draw3.LoopStallTrace.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <vector>
#include <initializer_list>
#include <iostream>
#include <optional>

namespace
{
	using namespace Inkeys::Drawing::Draw3;

	struct TestLayerCandidate
	{
		const int color;
		const int hit;
		const std::array<std::size_t, 2> dirtyTiles{0, 1};
		std::array<int, 2> pixels{};
	};

	constexpr double kPeriod60 = 1000.0 / 60.0;

	bool Near(double actual, double expected, double tolerance = 1e-6)
	{
		return std::abs(actual - expected) <= tolerance;
	}

	CompositionClock MakeClock(double vblankMs, double periodMs, double nowMs = 0.0)
	{
		CompositionClock clock;
		clock.Update({ true, vblankMs, periodMs }, nowMs);
		return clock;
	}
}

int RunDraw3CompositionClockTests()
{
	int failures = 0;
	const auto expect = [&](bool condition, const char* name, std::source_location where = std::source_location::current())
	{
		(void)Inkeys::Testing::Record(condition, name, where);
		if (condition) return;
		++failures;
		std::cerr << "[CompositionClock] failed: " << name << '\n';
	};

	{
		using namespace Layers;
		LayerTable table;
		auto& tile = table.Ensure(LayerKind::Controls).tiles.emplace_back();
		const RECT bounds{10, 20, 40, 40};
		tile.bounds = bounds;
		tile.capacity = {40, 30};
		tile.partial = true;
		tile.damage = {2, 3, 8, 9};
		const auto submit = [&](bool accept = true) {
			return table.Submit([](const auto&, bool) { return true; }, [&] { return accept; });
		};
		const auto covers = [&](RECT expected, bool localRaster = true) {
			ManualDamage damage{{0, 0, 100, 100}};
			table.AddChangedBounds(damage, false, [&](size_t, size_t) { return localRaster; });
			return damage.count == 1 && EqualRect(&damage.rects[0], &expected);
		};
		expect(covers(bounds) && submit() == SubmitResult::Accepted, "first tile covers its entire bounds");
		tile.redraw = true;
		expect(covers({12, 23, 18, 29}) && covers(bounds, false), "only a local raster with complete history narrows output");
		tile.partial = false;
		expect(covers(bounds), "full raster covers tile");
		tile.partial = true;
		++tile.capacity.cx;
		expect(covers(bounds), "capacity change covers tile");
		--tile.capacity.cx;
		OffsetRect(&tile.bounds, 5, 0);
		expect(covers({10, 20, 45, 40}), "move covers old and new tile");
		tile.bounds = bounds;
		tile.visible = false;
		expect(covers(bounds) && submit() == SubmitResult::Accepted, "hide restores tile");
		tile.visible = tile.redraw = true;
		expect(covers(bounds) && submit() == SubmitResult::Accepted, "show restores tile");
		tile.redraw = true;
		tile.debug.showCapacity = true;
		expect(covers({10, 20, 50, 50}) && submit() == SubmitResult::Accepted, "debug includes capacity");
		tile.debug.finalFrame = true;
		tile.redraw = true;
		expect(covers({10, 20, 50, 50}), "debug final frame covers capacity");
		tile.debug.showCapacity = false;
		expect(covers({10, 20, 50, 50}) && submit() == SubmitResult::Accepted, "debug off clears prior frame");
		tile.redraw = true;
		expect(submit(false) == SubmitResult::Retry && covers(bounds), "rejected partial retries entire tile");
		table.Invalidate();
		expect(covers(bounds), "invalidated table restores whole tile");
	}
	{
		// 按脏区恢复底图并重放半透明控件，逐像素对照整行，包含未刷新的区域。
		using namespace Layers;
		LayerTable table;
		auto& cursor = table.Ensure(LayerKind::Cursor).tiles.emplace_back();
		auto& panel = table.Ensure(LayerKind::Controls).tiles.emplace_back();
		cursor.bounds = {0, 0, 4, 1};
		panel.bounds = {3, 0, 7, 1};
		const RECT surface{0, 0, 8, 1};
		using Row = std::array<int, 8>;
		Row pixels{};
		int centerColor = 4;
		const auto frame = [&](RECT expectedDamage, Row expected) {
			ManualDamage damage{surface};
			table.AddChangedBounds(damage, false);
			if (damage.count != 1 || !EqualRect(&damage.rects[0], &expectedDamage)) return false;
			for (LONG x = expectedDamage.left; x < expectedDamage.right; ++x) pixels[x] = 0;
			if (!table.DrawIntersecting(damage.rects[0], DisplayOrder(true),
				[&](LayerKind kind, size_t, const LayerTile&, RECT clip) {
					for (LONG x = clip.left; x < clip.right; ++x)
						pixels[x] = kind == LayerKind::Cursor ? 8 : (pixels[x] + (x == 4 ? centerColor : 4)) / 2;
					return true;
				})) return false;
			return pixels == expected && table.Submit([](const auto&, bool) { return true; },
				[] { return true; }) == SubmitResult::Accepted;
		};
		expect(frame({0, 0, 7, 1}, {8, 8, 8, 6, 2, 2, 2, 0}), "whiteboard blends controls over cursor");
		cursor.bounds = {2, 0, 6, 1};
		expect(frame({0, 0, 6, 1}, {0, 0, 8, 6, 6, 6, 2, 0}), "moving cursor restores static controls");
		centerColor = 6;
		panel.redraw = panel.partial = true;
		panel.damage = {1, 0, 2, 1};
		expect(frame({4, 0, 5, 1}, {0, 0, 8, 6, 7, 6, 2, 0}), "partial control update restores cursor underneath");
		panel.visible = false;
		table.deferred[size_t(LayerKind::Controls)] = true;
		cursor.bounds = {4, 0, 8, 1};
		expect(frame({2, 0, 8, 1}, {0, 0, 0, 2, 7, 6, 6, 8}), "deferred controls retain committed coverage");
		table.deferred[size_t(LayerKind::Controls)] = false;
		expect(frame({3, 0, 7, 1}, {0, 0, 0, 0, 8, 8, 8, 8}), "hiding controls reveals static cursor");
	}
	{
		// 块部分越出输出区、局部变化全在区外：退回整块可见部分，候选仍能进入提交。
		using namespace Layers;
		LayerTable table;
		auto& tile = table.Ensure(LayerKind::Controls).tiles.emplace_back();
		tile.bounds = {80, 20, 120, 40};
		tile.capacity = {40, 20};
		tile.partial = true;
		tile.damage = {25, 2, 35, 8};
		ManualDamage first{{0, 0, 100, 100}};
		table.AddChangedBounds(first, false, [](size_t, size_t) { return true; });
		expect(table.Submit([](const auto&, bool) { return true; }, [] { return true; }) == SubmitResult::Accepted,
			"partly visible tile is accepted");
		tile.redraw = true;
		ManualDamage damage{{0, 0, 100, 100}};
		table.AddChangedBounds(damage, false, [](size_t, size_t) { return true; });
		const RECT visible{80, 20, 100, 40};
		expect(damage.count == 1 && EqualRect(&damage.rects[0], &visible),
			"off-surface local damage falls back to the visible tile");
	}
	{
		Layers::WhiteboardPacingDiagnostics pacing;
		pacing.pending.dueMs = 10;
		pacing.pending.deferred = 5;
		pacing.Prepared(61, 64, 3, 1, true, false, true);
		expect(pacing.window.guarantee == 1 && pacing.window.accepted == 0,
			"overdue preparation is separate from presentation");
		pacing.Accept(7, 70, true);
		expect(pacing.window.accepted == 1 && pacing.window.withCanvas == 1 &&
			pacing.window.admissionMs == 51 && pacing.window.prepareMs == 3 && pacing.window.submitMs == 6 &&
			pacing.window.worstUi.revision == 7 && pacing.window.worstUi.deferred == 5 &&
			pacing.window.worstUi.painted == 1 && pacing.window.worstUi.guarantee && !pacing.pending.readyMs,
			"whiteboard presentation retains preparation timing and admission reason");
		pacing.Prepared(82, 83, 3, 0, false, false, false);
		pacing.Accept(8, 84, false);
		expect(pacing.window.empty == 1 && pacing.window.accepted == 1 && pacing.previousUiMs == 70,
			"an empty whiteboard batch does not shorten the visible frame gap");
	}
	{
		Layers::WhiteboardPacingDiagnostics pacing;
		pacing.RecordDeadlineWake(10);
		pacing.enabled = true;
		pacing.RecordDeadlineWake(-0.25);
		pacing.RecordDeadlineWake(1.5);
		pacing.RecordDeadlineWake(0.75);
		expect(pacing.window.deadlineSamples == 3 && Near(pacing.window.deadlineLateMs, 1.5),
			"deadline diagnostics count only enabled wakes and preserve the largest lateness");

		pacing.RecordPlan(2);
		pacing.RecordTileRaster(3);
		pacing.RecordPreparationAttempt(6);
		pacing.Prepared(10, 16, 1, 1, false, false, true);
		pacing.Accept(1, 17, false);
		const auto& b = pacing.window.worstUi;
		expect(pacing.window.planSamples == 1 && pacing.window.workAttempts == 1 &&
			pacing.window.tileRasterSamples == 1 && pacing.window.workMs == 6 &&
			pacing.window.rasterMs == 3 && pacing.window.maxTileRasterMs == 3 &&
			pacing.window.prepareMs == 6 && pacing.window.maxCandidateWorkMs == 6 &&
			pacing.window.maxCandidateRasterMs == 3 && b.workAttempts == 1 &&
			b.planMs == 2 && b.workMs == 6 && b.rasterMs == 3 && b.maxTileRasterMs == 3,
			"whole batch records planning and raster work before presentation");
	}
	{
		Layers::WhiteboardPacingDiagnostics pacing;
		pacing.enabled = true;
		const auto accept = [&](std::uint64_t revision, double now, bool mixed, bool pixels = true) {
			pacing.Prepared(now - 2, now - 1, 1, pixels ? 1 : 0, false, false, pixels);
			pacing.Accept(revision, now, mixed);
		};
		accept(1, 90, false);
		pacing.ContactStarted(100);
		accept(2, 104, false);
		pacing.CanvasSubmitted(106);
		accept(3, 108, true, false);
		pacing.CanvasSubmitted(114);
		accept(4, 120, true);
		expect(pacing.window.inkUiGaps.Count() == 1 && pacing.window.inkUiGaps.MaxMs() == 16 &&
			pacing.window.canvasGaps.Count() == 1 && pacing.window.canvasGaps.MaxMs() == 8 &&
			pacing.window.firstCanvasLags.Count() == 1 && pacing.window.firstCanvasLags.MaxMs() == 6,
			"ink overlap counts consecutive pixel-bearing accepts regardless of a mixed commit");

		pacing.window = {};
		accept(5, 149, false);
		pacing.CanvasSubmitted(155);
		pacing.ContactEnded();
		accept(6, 180, false);
		pacing.CanvasSubmitted(181);
		pacing.ContactStarted(250);
		pacing.CanvasSubmitted(249);
		accept(7, 252, true);
		pacing.CanvasSubmitted(253);
		accept(8, 260, false);
		pacing.CanvasSubmitted(261);
		expect(pacing.window.inkUiGaps.Count() == 2 && pacing.window.inkUiGaps.MaxMs() == 29 &&
			pacing.window.worstInkUi.revision == 5 && pacing.window.worstInkUi.gapMs == 29 &&
			pacing.window.worstUi.revision == 7 &&
			pacing.window.canvasGaps.Count() == 2 && pacing.window.canvasGaps.MaxMs() == 41 &&
			pacing.window.firstCanvasLags.Count() == 1 && pacing.window.firstCanvasLags.MaxMs() == 3,
			"contact boundaries break gap chains while report boundaries preserve them");
	}
	{
		Layers::WhiteboardPacingDiagnostics::TimingSamples samples;
		expect(samples.Count() == 0 && samples.PercentileMs(95) == 0,
			"percentile is zero when there are no samples");
		for (int i = 0; i < 95; ++i) samples.Add(8.25);
		for (int i = 0; i < 4; ++i) samples.Add(16.4);
		samples.Add(225.5);
		expect(samples.Count() == 100 && samples.PercentileMs(95) == 9 &&
			samples.PercentileMs(99) == 17 && samples.PercentileMs(100) == 225.5,
			"fixed timing histogram uses nearest-rank bucket bounds and retains the worst tail");
	}
	{
		Layers::LayerClock cursor;
		expect(cursor.Due(1), "first cursor update is due immediately");
		cursor.Submitted(1, 120);
		expect(!cursor.Due(1) && !cursor.Due(9) && cursor.Due(1 + 1000.0 / 120),
			"cursor updates coalesce until the next display interval");
		cursor.Submitted(15, 60, {true, 0, kPeriod60});
		expect(!cursor.Due(16) && cursor.Due(kPeriod60), "canvas and cursor can advance in the next display slot");
		cursor.Submitted(20, 0);
		expect(!cursor.Due(36) && cursor.Due(37), "missing monitor timing uses the fallback interval");
	}
	{
		Layers::LayerClock editor, cursor;
		std::optional<double> earliest;
		editor.Submitted(10, 30);
		cursor.Submitted(10, 120);
		expect(!editor.Remaining(11) && !cursor.Remaining(11), "inactive layers have no wake deadline");
		editor.IncludeDeadline(earliest, 10);
		cursor.IncludeDeadline(earliest, 10);
		expect(!earliest, "static layers do not schedule a timer");
		editor.active = cursor.active = true;
		cursor.IncludeDeadline(earliest, 10);
		editor.IncludeDeadline(earliest, 10);
		expect(earliest && Near(*earliest, 1000.0 / 120), "earliest active layer wins independent of traversal order");
		expect(cursor.Due(20) && !editor.Due(20) && Near(*cursor.Remaining(20), 0) &&
			Near(*editor.Remaining(20), 1000.0 / 30 - 10), "independent clocks honor editor and display rates");
	}

	{
		Layers::LayerClock canvas, editor;
		canvas.Submitted(0, 30);
		editor.Submitted(0, 60);
		canvas.active = editor.active = true;
		std::optional<double> waitMs = canvas.Remaining(0);
		editor.IncludeDeadline(waitMs, 0);
		expect(waitMs && Near(*waitMs, kPeriod60) && editor.Due(*waitMs) && !canvas.Due(*waitMs),
			"60 Hz editor wakes halfway through an active 30 fps canvas interval");
	}

	{
		using namespace Layers;
		DurationEma canvasCost;
		canvasCost.Add(8.0);
		canvasCost.Add(4.0);
		const double reserve = canvasCost.EstimateMs(kCommitEstimateDefaultMs);
		LayerWorkBudget budget;
		const std::array<std::size_t, 2> tiles{3, 1};
		budget.RecordTile(3, 5.0);
		budget.RecordTile(3, 1.0);
		budget.RecordTile(1, 3.0);
		const double whole = budget.UnitEstimateMs(BatchMode::WholeBatch, tiles);
		expect(Near(reserve, 7.0) && Near(whole, 7.0) &&
			Near(budget.UnitEstimateMs(BatchMode::SnapshotTiles, tiles), 4.0),
			"canvas and per-tile EMA give distinct whole-batch and snapshot-unit estimates");
		expect(!budget.Admit(0, 13.9, reserve, whole) && !budget.GuaranteeDue(50) &&
			budget.GuaranteeDue(50.1), "whole batch waits for every tile and leaves the canvas reserve");
		expect(budget.GuaranteeWaitMs(20) && Near(*budget.GuaranteeWaitMs(20), 30) &&
			budget.GuaranteeWaitMs(50) && *budget.GuaranteeWaitMs(50) > 0 &&
			budget.GuaranteeWaitMs(51) == 0.0 && Near(budget.DelayMs(20), 20),
			"deferred work contributes a deadline until its strict guarantee boundary");
		budget.Started(50.1);
		expect(!budget.GuaranteeWaitMs(51), "finished guarantee removes its wake deadline");
		expect(Near(budget.MaxDelayMs(), 50.1) && !budget.GuaranteeDue(110) &&
			budget.Admit(70, 84, reserve, whole), "whole batch gets one guarantee and admits at exact budget");
	}


	{
		using namespace Layers;
		LayerTable table;
		constexpr auto kind = LayerKind::ShapeEditor;
		constexpr auto slot = static_cast<std::size_t>(kind);
		auto& layer = table.Ensure(kind);
		layer.tiles.resize(2);
		for (auto& tile : layer.tiles) tile.bounds = {0, 0, 8, 8};
		auto& budget = table.workBudget[slot];
		const std::array<std::size_t, 2> tiles{0, 1};
		budget.RecordTile(0, 1);
		budget.RecordTile(1, 12);
		const auto apply = [&](const auto& changed, bool) { return changed[slot]; };
		const auto accept = [] { return true; };
		expect(table.Submit(apply, accept) == SubmitResult::Accepted, "whole batch fixture publishes initial version");
		const auto prior = layer.committedRevision;
		for (auto& tile : layer.tiles) tile.bounds.right = 16;
		const auto whole = budget.UnitEstimateMs(BatchMode::WholeBatch, tiles);
		for (double now : {0.0, 30.0, 60.0})
		{
			table.deferred[slot] = !budget.Admit(now, now + 10.0, 3.0, whole);
			expect(table.Submit(apply, accept) == SubmitResult::Unchanged && layer.committedRevision == prior &&
				table.Committed(kind).tiles.back().bounds.right == 8,
				"deferred whole batch preserves both previously accepted tiles at each submission");
		}
		expect(budget.GuaranteeDue(63), "whole batch is eligible after third canvas submission");
		budget.Started(63);
		table.deferred[slot] = false;
		expect(table.Submit(apply, [] { return false; }) == SubmitResult::Retry &&
			layer.committedRevision == prior && table.Committed(kind).tiles.front().bounds.right == 8,
			"next round rejection retains previously committed whole-batch geometry");
		expect(table.Submit(apply, accept) == SubmitResult::Accepted && layer.committedRevision > prior &&
			table.Committed(kind).tiles.front().bounds.right == 16 && table.Committed(kind).tiles.back().bounds.right == 16 &&
			Near(budget.MaxDelayMs(), 63), "next accepted submission publishes all whole-batch geometry together");
	}

	{
		using namespace Layers;
		SnapshotTileBatches<TestLayerCandidate> batches;
		const auto paint = [](TestLayerCandidate& snapshot, std::size_t tile)
		{
			snapshot.pixels[tile] = snapshot.color;
			return tile == 0 ? 1.0 : 12.0;
		};
		std::vector<TestLayerCandidate> published;
		const auto publish = [&](const TestLayerCandidate& candidate)
		{
			published.push_back(candidate);
			return true;
		};
		// 单帧有 10ms 留给本轮画布及上层，完成提交后距下轮尚有 20ms 空档。
		// 12ms 的慢块只在此空档推进，测试时钟包含它实际消耗的时间。
		batches.budget.RecordTile(1, 12.0);
		batches.Offer(TestLayerCandidate{11, 21});
		double available = 0;
		for (int round = 0; round != 4; ++round)
		{
			const double start = 30.0 * round;
			const double deadline = start + 10.0;
			double now = (std::max)(start, available);
			batches.BeginRound();
			auto timedPaint = [&](TestLayerCandidate& candidate, std::size_t index)
			{
				const double cost = paint(candidate, index);
				now += cost;
				return cost;
			};
			if (round == 0)
			{
				expect(batches.PaintBeforeSubmit(now, deadline, 3.0, timedPaint),
					"snapshot first tile fits with canvas reserve");
				batches.Offer(TestLayerCandidate{12, 22});
			}
			if (round == 1) batches.Offer(TestLayerCandidate{13, 23});
			if (round < 3) expect(!batches.PaintBeforeSubmit(now, deadline, 3.0, timedPaint),
				"slow snapshot tile is deferred before every canvas submission");
			expect(!batches.PaintAfterSubmit(now, timedPaint), "guarantee cannot paint before submission");
			now += 3.0;
			expect(now <= deadline, "injected slow tile leaves each canvas submission on time");
			const bool accepted = batches.FinishSubmission(publish);
			expect(accepted == (round == 3), "complete guaranteed batch enters the following submission");
			const bool guaranteed = batches.PaintAfterSubmit(now, timedPaint);
			expect(guaranteed == (round == 2), "one guaranteed tile executes after submission past 50 ms");
			expect(!batches.FinishSubmission(publish), "post-submit candidate cannot publish in the same round");
			available = now;
		}
		expect(published.size() == 1 && published[0].pixels == std::array<int, 2>{11, 11} &&
			published[0].hit == 21 && Near(batches.budget.MaxDelayMs(), 62.0),
			"slow batch publishes frozen pixels and hit together and records its actual longest delay");
		batches.BeginRound();
		expect(batches.PaintBeforeSubmit(120, 150, 3, paint) &&
			batches.PaintBeforeSubmit(121, 150, 3, paint) && batches.FinishSubmission(publish),
			"latest queued version starts after the previous batch is accepted");
		expect(published.size() == 2 && published[1].pixels == std::array<int, 2>{13, 13} &&
			published[1].hit == 23, "intermediate state is skipped and latest hits match latest pixels");

		// 设置变化发生在部分完成之后；同时覆盖进行中的批次和待处理的最新快照。
		std::array<SnapshotBatchContext, 7> contexts{};
		contexts[0].device++;
		contexts[1].target++;
		contexts[2].window++;
		contexts[3].layout++;
		contexts[4].provider++;
		contexts[5].visible = false;
		contexts[6].registered = false;
		for (const auto& changed : contexts)
		{
			batches.SetContext({});
			batches.Offer(TestLayerCandidate{14, 24});
			batches.BeginRound();
			expect(batches.PaintBeforeSubmit(150, 200, 3, paint), "invalidation fixture painted first tile");
			batches.Offer(TestLayerCandidate{15, 25});
			batches.SetContext(changed);
			if (!changed.visible || !changed.registered) batches.Offer(TestLayerCandidate{17, 27});
			batches.BeginRound();
			expect(!batches.PaintBeforeSubmit(151, 200, 3, paint) && !batches.FinishSubmission(publish),
				"invalid device, target, window, layout, provider, visibility or registration drops all candidates");
		}
		batches.SetContext({});
		batches.Offer(TestLayerCandidate{16, 26});
		batches.BeginRound();
		expect(batches.PaintBeforeSubmit(200, 240, 0, paint) &&
			batches.PaintBeforeSubmit(201, 240, 0, paint) &&
			!batches.FinishSubmission([](const auto&) { return false; }) && published.size() == 2,
			"rejected submit leaves previously published pixels and hit intact");
		batches.BeginRound();
		expect(batches.FinishSubmission(publish) && published.back().hit == 26 &&
			published.back().pixels == std::array<int, 2>{16, 16}, "retry publishes the same completed version");
	}

	// 时钟：下一次垂直同步与截止时刻；垂直同步样本可在过去或未来。
	{
		const CompositionClock clock = MakeClock(100.0, kPeriod60);
		expect(clock.Valid() && Near(clock.PeriodMs(), kPeriod60), "valid sample");
		expect(Near(clock.NextVBlankMs(100.0), 100.0 + kPeriod60), "next vblank strictly after an exact vblank");
		expect(Near(clock.NextVBlankMs(110.0), 100.0 + kPeriod60), "next vblank inside the period");
		expect(Near(clock.NextVBlankMs(50.0), 100.0 - 2.0 * kPeriod60, 1e-3), "future sample projects backwards");
		expect(Near(clock.DeadlineAtOrAfter(105.0), 100.0 + kPeriod60 - kCompositionDeadlineMarginMs), "deadline is vblank minus margin");
		expect(Near(clock.DeadlineAtOrAfter(100.0 + kPeriod60 - 1.0), 100.0 + 2.0 * kPeriod60 - kCompositionDeadlineMarginMs),
			"inside the margin rolls to the next deadline");
		expect(Near(clock.DeadlineAtOrAfter(100.0 + kPeriod60 - kCompositionDeadlineMarginMs), 100.0 + kPeriod60 - kCompositionDeadlineMarginMs),
			"exact deadline is still reachable");
	}

	// 失效：读取失败、周期异常；约每 250 ms 重读，Invalidate 立即重读。
	{
		CompositionClock clock;
		expect(clock.NeedsRefresh(0.0) && !clock.Valid(), "fresh clock needs a sample");
		clock.Update({ false, 0.0, 0.0 }, 0.0);
		expect(!clock.Valid() && !clock.NeedsRefresh(10.0), "failed read invalidates and waits for reread interval");
		clock.Update({ true, 0.0, 0.5 }, 0.0);
		expect(!clock.Valid(), "period below 1 ms rejected");
		clock.Update({ true, 0.0, 150.0 }, 0.0);
		expect(!clock.Valid(), "period above 100 ms rejected");
		clock.Update({ true, 0.0, kPeriod60 }, 1000.0);
		expect(clock.Valid() && !clock.NeedsRefresh(1249.0) && clock.NeedsRefresh(1250.0), "reread every 250 ms");
		expect(clock.NeedsRefresh(900.0), "clock going backwards rereads");
		clock.Invalidate();
		expect(clock.NeedsRefresh(1001.0), "invalidate forces reread");
		// DWM 关闭后调用方不再重读，失效时钟不能继续提供关闭前的周期。
		expect(!clock.Valid() && clock.PeriodMs() == 0.0, "invalidate drops the stale period");
	}

	// 预设帧率与刷新率的关系。
	{
		expect(ClassifyCompositionCadence(1000.0 / 240.0, kPeriod60) == CompositionCadence::ThrottleToRefresh, "240/60 throttles");
		expect(ClassifyCompositionCadence(1000.0 / 120.0, kPeriod60) == CompositionCadence::ThrottleToRefresh, "120/60 throttles");
		expect(ClassifyCompositionCadence(1000.0 / 60.0, kPeriod60) == CompositionCadence::PhaseLock, "60/60 phase-locks");
		expect(ClassifyCompositionCadence(1000.0 / 60.0, 1000.0 / 59.94) == CompositionCadence::PhaseLock, "60/59.94 phase-locks");
		expect(ClassifyCompositionCadence(1000.0 / 30.0, kPeriod60) == CompositionCadence::PhaseLock, "30/60 divisor phase-locks");
		expect(ClassifyCompositionCadence(1000.0 / 60.0, 1000.0 / 120.0) == CompositionCadence::PhaseLock, "60/120 divisor phase-locks");
		expect(ClassifyCompositionCadence(1000.0 / 60.0, 1000.0 / 75.0) == CompositionCadence::CommitEveryFrame, "60/75 non-divisor");
		expect(ClassifyCompositionCadence(1000.0 / 120.0, 1000.0 / 144.0) == CompositionCadence::CommitEveryFrame, "120/144 non-divisor");
		expect(ClassifyCompositionCadence(0.0, kPeriod60) == CompositionCadence::CommitEveryFrame, "invalid interval commits every frame");
	}

	// 提交耗时估计：EMA 与最近 16 次最大值取较大者；无样本时用保守默认值。
	{
		CommitDurationEstimator estimator;
		expect(!estimator.HasSamples() && Near(estimator.EstimateMs(), kCommitEstimateDefaultMs), "default estimate");
		estimator.Add(1.0);
		estimator.Add(5.0);
		estimator.Add(1.0);
		expect(Near(estimator.EstimateMs(), 5.0), "recent max dominates");
		for (int index = 0; index < 16; ++index) estimator.Add(1.0);
		expect(estimator.EstimateMs() >= 1.0 && estimator.EstimateMs() < 1.05, "old spike leaves the window");
		estimator.Add(-1.0);
		estimator.Add(std::nan(""));
		expect(estimator.EstimateMs() < 1.05, "invalid samples ignored");
	}

	// 预设不高于刷新率：每帧都提交。
	{
		UlwCommitPlanner planner;
		const CompositionClock clock = MakeClock(0.0, kPeriod60);
		planner.OnCommitIssued(0.0, 0.0);
		expect(planner.Decide(1.0, kPeriod60, kPeriod60, false, clock).commit, "60/60 unaligned commits every frame");
		expect(planner.Decide(1.0, 1000.0 / 30.0, kPeriod60, true, clock).commit, "30/60 aligned commits every frame");
	}

	// 简单间隔节流（240/60）：不足一个刷新周期（留半帧容差）只合并；首帧总是提交。
	{
		UlwCommitPlanner planner;
		CompositionClock invalid;
		const double interval = 1000.0 / 240.0;
		expect(planner.Decide(0.0, interval, kPeriod60, false, invalid).commit, "first frame commits");
		planner.OnCommitIssued(0.0, 0.0);
		int commits = 1;
		double lastCommit = 0.0;
		bool spacingOk = true;
		for (int frame = 1; frame < 240; ++frame)
		{
			const double now = frame * interval;
			if (!planner.Decide(now, interval, kPeriod60, false, invalid).commit) continue;
			spacingOk = spacingOk && now - lastCommit >= kPeriod60 - interval * 0.5 - 1e-9;
			lastCommit = now;
			planner.OnCommitIssued(now, 0.0);
			++commits;
		}
		expect(spacingOk, "throttled commits are about one refresh apart");
		expect(commits >= 58 && commits <= 61, "about 60 commits per second at 240/60");
		planner.ForgetLastCommit();
		expect(planner.Decide(lastCommit + 1.0, interval, kPeriod60, false, invalid).commit, "forget commits immediately");
	}

	// 强制提交（整帧、空闲前收尾）不预支未来槽位：连续强制提交后，普通节流在一个周期后恢复。
	{
		UlwCommitPlanner planner;
		CompositionClock invalid;
		const double interval = 1000.0 / 240.0;
		for (int index = 0; index < 4; ++index) planner.OnCommitIssued(index * interval, 0.0, kPeriod60, true);
		const double lastForced = 3.0 * interval;
		expect(!planner.Decide(lastForced + interval, interval, kPeriod60, false, invalid).commit,
			"forced commit still occupies its period");
		expect(planner.Decide(lastForced + kPeriod60, interval, kPeriod60, false, invalid).commit,
			"normal throttle resumes one period after the last forced commit");
		planner.OnCommitIssued(lastForced + kPeriod60, 0.0, 0.0); // refresh=0 沿用上次周期
		expect(!planner.Decide(lastForced + kPeriod60 + interval, interval, kPeriod60, false, invalid).commit &&
			planner.Decide(lastForced + 2.0 * kPeriod60, interval, kPeriod60, false, invalid).commit,
			"refresh=0 keeps previous period");
		// 普通提交后不足半周期再强制提交：仍从强制提交起算，一个周期后恢复（不预支到下下个槽位）。
		UlwCommitPlanner mixed;
		mixed.OnCommitIssued(0.0, 0.0, kPeriod60);
		mixed.OnCommitIssued(12.5, 0.0, kPeriod60, true);
		expect(mixed.Decide(12.5 + kPeriod60, interval, kPeriod60, false, invalid).commit,
			"forced commit shortly before the slot resumes one period later");
	}

	// 简单间隔的长期提交率不超过刷新率（近刷新率组合、帧间隔抖动）：槽位推进保留余数。
	{
		struct RateCase { const char* name; double fps; double hz; double jitter; };
		constexpr RateCase cases[] = {
			{ "120/90", 120.0, 90.0, 0.0 }, { "240/165", 240.0, 165.0, 0.0 }, { "144/120", 144.0, 120.0, 0.0 },
			{ "240/60 jitter", 240.0, 60.0, 0.4 }, { "120/90 jitter", 120.0, 90.0, 0.3 },
		};
		for (const RateCase& rate : cases)
		{
			UlwCommitPlanner planner;
			CompositionClock invalid;
			const double interval = 1000.0 / rate.fps;
			const double refresh = 1000.0 / rate.hz;
			std::uint32_t jitterSeed = 12345u;
			int commits = 0;
			double now = 0.0;
			for (int frame = 0; frame < static_cast<int>(rate.fps) * 2; ++frame)
			{
				jitterSeed = jitterSeed * 1664525u + 1013904223u;
				const double jitter = ((jitterSeed >> 8) % 1000 / 999.0 - 0.5) * 2.0 * rate.jitter * interval;
				const double sample = now + jitter;
				if (planner.Decide(sample, interval, refresh, false, invalid).commit)
				{
					planner.OnCommitIssued(sample, 0.0, refresh);
					++commits;
				}
				now += interval;
			}
			// 两秒内最多 2×刷新率次（首帧另加 1），且不能退化到远低于刷新率。
			const int limit = static_cast<int>(rate.hz * 2.0) + 1;
			if (commits > limit || commits < static_cast<int>(rate.hz * 2.0 * 0.85))
			{
				++failures;
				std::cerr << "[CompositionClock] failed: long-term rate " << rate.name << " commits=" << commits
					<< " limit=" << limit << '\n';
			}
		}
	}

	// 对齐节流（240/60）：每个周期提交一次，且是赶得上截止的最后一帧。
	{
		UlwCommitPlanner planner;
		const CompositionClock clock = MakeClock(0.0, kPeriod60);
		const double interval = 1000.0 / 240.0;
		for (int sample = 0; sample < 16; ++sample) planner.OnCommitCompleted(1.0);
		planner.OnCommitIssued(-kPeriod60, -kCompositionDeadlineMarginMs);
		int commits = 0;
		bool oncePerPeriod = true;
		bool lastReachable = true;
		double lastDeadline = -1.0;
		for (int frame = 0; frame < 240; ++frame)
		{
			const double now = 0.3 + frame * interval;
			const UlwCommitDecision decision = planner.Decide(now, interval, kPeriod60, true, clock);
			if (!decision.commit) continue;
			oncePerPeriod = oncePerPeriod && decision.deadlineMs > lastDeadline + kPeriod60 * 0.5;
			// 本帧之后的下一帧（含抖动余量）已赶不上同一截止。
			lastReachable = lastReachable && now + 1.0 <= decision.deadlineMs &&
				now + interval * (1.0 + kCompositionNextFrameSlackRatio) + 1.0 > decision.deadlineMs;
			lastDeadline = decision.deadlineMs;
			planner.OnCommitIssued(now, decision.deadlineMs);
			++commits;
		}
		expect(oncePerPeriod, "aligned throttle commits at most once per period");
		expect(lastReachable, "aligned commit is the last frame that reaches the deadline");
		expect(commits >= 58 && commits <= 61, "about 60 aligned commits per second at 240/60");
	}

	// 对齐安全网：时钟异常导致两周期未提交时强制提交。
	{
		UlwCommitPlanner planner;
		const CompositionClock clock = MakeClock(0.0, kPeriod60);
		planner.OnCommitIssued(0.0, 1000.0); // 伪造远期截止
		expect(planner.Decide(2.0 * kPeriod60 + 0.1, 1000.0 / 240.0, kPeriod60, true, clock).commit, "overdue forces commit");
	}

	// 相位微调：每帧最多 10%，逐步收敛到“开始 + 工作 + 提交 ≈ 截止”；非约数与无工作样本不调。
	{
		UlwCommitPlanner planner;
		const CompositionClock clock = MakeClock(0.0, kPeriod60);
		const double interval = kPeriod60;
		expect(Near(planner.PhaseAdjustMs(0.0, interval, clock), 0.0), "no work sample no shift");
		planner.OnFrameWorkMeasured(3.0);
		for (int sample = 0; sample < 16; ++sample) planner.OnCommitCompleted(1.0);
		double start = 5.0; // 完成于 9 ms，距截止 14.67 约 5.67 ms
		bool bounded = true;
		for (int frame = 0; frame < 40; ++frame)
		{
			const double shift = planner.PhaseAdjustMs(start, interval, clock);
			bounded = bounded && std::abs(shift) <= interval * kCompositionPhaseStepRatio + 1e-9;
			start += interval + shift;
		}
		const double finish = start + 3.0 + 1.0;
		const double deadline = clock.DeadlineAtOrAfter(finish - 1e-6);
		expect(bounded, "phase step bounded to 10% per frame");
		expect(std::abs(finish - deadline) < 0.05 || std::abs(finish - (deadline - kPeriod60)) < 0.05, "phase converges onto a deadline");
		expect(Near(planner.PhaseAdjustMs(0.0, 1000.0 / 48.0, MakeClock(0.0, 1000.0 / 75.0)), 0.0),
			"non-divisor cadence never shifts");
		expect(Near(planner.PhaseAdjustMs(0.0, 1000.0 / 240.0, clock), 0.0), "throttle cadence never shifts");
		expect(Near(planner.PhaseAdjustMs(0.0, interval, CompositionClock{}), 0.0), "invalid clock never shifts");
	}

	// 合成统计使用自身 QPC 频率；分数刷新率不可截断为整数。
	{
		const auto sample = DcompTimingSample(1015000, 1000000, 1000000, 60000, 1001);
		expect(sample.valid && Near(sample.vblankMs, 1015.0) && Near(sample.periodMs, 1001.0 / 60.0),
			"DComp statistics convert QPC and fractional refresh");
		expect(!DcompTimingSample(999, 1000, 1000, 60, 1).valid &&
			!DcompTimingSample(1015, 1000, 0, 60, 1).valid &&
			!DcompTimingSample(1015, 1000, 1000, 0, 1).valid &&
			!DcompTimingSample(1015, 1000, 1000, 60, 0).valid, "invalid DComp statistics rejected");
	}

	// 连续运行同一时钟，覆盖动态刷新率双向切换以及每刷新周期绘制两帧。
	{
		struct Cadence { double fps; double hz; };
		constexpr Cadence cases[] = { {60, 60}, {120, 120}, {240, 120}, {60, 60} };
		CompositionClock clock;
		double start = 1.0;
		constexpr double workMs = 0.75;
		for (const auto rate : cases)
		{
			const double interval = 1000.0 / rate.fps;
			const double period = 1000.0 / rate.hz;
			const double anchor = start + 3.0;
			clock.Update({true, anchor, period}, start);
			const double initial = start;
			bool bounded = true;
			for (int frame = 0; frame < 120; ++frame)
			{
				const double shift = DcompPhaseAdjustMs(start + interval, interval, workMs, clock);
				bounded = bounded && std::abs(shift) <= kCompositionPhaseStepRatio * interval + 1e-9;
				start += interval + shift;
			}
			const double finish = start + workMs + kCompositionDeadlineMarginMs;
			expect(bounded && std::abs(std::remainder(finish - anchor, interval)) < 0.05,
				"DComp start converges to the display phase with bounded adjustment");
			expect(std::abs(start - initial - 120 * interval) < interval, "DComp retains the configured cadence");
		}
		expect(Near(DcompPhaseAdjustMs(start, 1000.0 / 75.0, workMs, clock), 0.0),
			"non-harmonic DComp pacing preserves the original deadline");
		expect(Near(DcompPhaseAdjustMs(start, kPeriod60, kPeriod60 + 0.1, clock), 0.0),
			"over-budget work never adds a DComp wait");
		clock.Update({}, start);
		expect(Near(DcompPhaseAdjustMs(start, kPeriod60, workMs, clock), 0.0), "failed read restores original frame budget");
		clock = MakeClock(start, kPeriod60);
		clock.Invalidate();
		expect(clock.NeedsRefresh(start) && Near(DcompPhaseAdjustMs(start, kPeriod60, workMs, clock), 0.0),
			"resize or composition change drops the old DComp timing sample");
	}

	{
		// 绘制循环慢窗口诊断：独占嵌套计时、阈值、关注条件与落笔重开窗口。
		using namespace LoopStall;
		static double fakeNow = 0.0;
		const Scope::Clock clock = [] { return fakeNow; };
		Window window;
		fakeNow = 100.0;
		window.Reset(fakeNow);
		{
			fakeNow = 110.0;
			Scope outer(&window, Section::Raster, clock);
			fakeNow = 115.0;
			{
				Scope inner(&window, Section::Commands, clock);
				fakeNow = 125.0;
			}
			fakeNow = 130.0;
		}
		expect(Near(window.TotalMs(Section::Raster), 10.0) && Near(window.TotalMs(Section::Commands), 10.0) &&
			Near(window.TotalMs(Section::Other), 10.0), "nested sections are credited exclusively");
		expect(Near(window.MaxMs(Section::Raster), 20.0) && window.Calls(Section::Raster) == 1 &&
			window.Calls(Section::Commands) == 1 && window.Current() == Section::Other,
			"section maximum is inclusive and the caller section is restored");
		expect(!window.ShouldReport(1000.0), "a slow window without interest is not reported");
		window.NoteInterest();
		expect(!window.ShouldReport(150.0) && window.ShouldReport(150.5), "exactly 50 ms is not slow");
		Scope disabled(nullptr, Section::IdleWait, clock);
		disabled.End();
		expect(window.Calls(Section::IdleWait) == 0, "a disabled scope records nothing");

		Window down;
		fakeNow = 0.0;
		down.Reset(fakeNow);
		down.NoteDown(400.0);
		expect(!down.ShouldReport(440.0) && down.ShouldReport(460.0) && down.FirstFrameSlow(460.0),
			"Down restarts an idle window and arms the first-frame check");
		const std::string line = down.Format(460.0, {3, 2, 1});
		expect(line.find("trigger=first-frame") != std::string::npos && line.find("gapMs=60.0") != std::string::npos &&
			line.find("maintQueue=3") != std::string::npos && line.find("other=60.0") != std::string::npos &&
			line.find("raster=") == std::string::npos, "format lists only used sections");
	}

	std::cout << "[CompositionClock] failures=" << failures << '\n';
	return failures;
}

INKEYS_SUITE("composition-clock", "[pure][draw3]", RunDraw3CompositionClockTests);

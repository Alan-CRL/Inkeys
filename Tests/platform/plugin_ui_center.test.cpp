// 界面状态中心（Inkeys.Plugin.UiCenter）的规则：快照比较、动作队列、执行者上下线、插件停止。
#include "../support/Fixture.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

import Inkeys.Plugin.UiCenter;
import Inkeys.Plugin.Indicators;

using namespace Inkeys::Testing;

namespace
{
	using namespace Inkeys::Plugin;

	[[nodiscard]] UiSample Sample()
	{
		UiSample sample;
		sample.desktop.elements.push_back({ "Inkeys.Bar.Draw", "bar", L"绘制", UiElementVisible | UiElementEnabled });
		sample.bar = UiBarState{ false, UiBarPlacement::BottomCentered, 800, 1000, { 0, 0, 1920, 1080 } };
		return sample;
	}
	[[nodiscard]] UiAction Action(std::string plugin, std::vector<UiActionResult>& results)
	{
		UiAction action;
		action.pluginId = std::move(plugin);
		action.element = "Inkeys.Bar.Draw";
		action.complete = [&results](UiActionResult result) { results.push_back(result); };
		return action;
	}
}

TEST_CASE("plugin-ui-changes", "[pure][platform][plugin]")
{
	UiCenter center;
	std::vector<std::uint32_t> notices;
	center.SetChangeListener([&](std::uint32_t changes) { notices.push_back(changes); });

	// 没有插件使用时标记变化不产生任何工作。
	int wakes = 0;
	center.SetSampleWake([&] { ++wakes; });
	const auto idle = center.DirtyRevision();
	center.MarkDirty();
	CHECK((center.DirtyRevision() == idle && wakes == 0));
	center.Activate();
	CHECK((center.DirtyRevision() != idle && wakes == 1));
	center.Activate();
	CHECK(wakes == 1);

	// 首次采样报告全部类别，之后只报告真正变化的。
	CHECK(!center.Snapshot().ready);
	// 其他状态先就绪、主栏还没停稳：位置仍算无效。停稳后即使恰好等于默认值也要通知一次。
	{
		UiCenter settling;
		auto early = Sample();
		early.bar.reset();
		CHECK((settling.Publish(early) == UiChangeAll && settling.Snapshot().ready && !settling.Snapshot().barReady));
		early.bar = UiBarState{};
		CHECK((settling.Publish(early) == UiChangeBar && settling.Snapshot().barReady && settling.Publish(early) == 0));
	}
	CHECK(center.Publish(Sample()) == UiChangeAll);
	CHECK(center.Snapshot().ready);
	CHECK(center.Publish(Sample()) == 0);
	auto sample = Sample();
	sample.tool.tool = UiTool::Eraser;
	CHECK(center.Publish(sample) == UiChangeTool);
	sample.presentation = { true, false, 2, 10 };
	sample.scene.scene = UiScene::Presentation;
	CHECK(center.Publish(sample) == (UiChangeScene | UiChangePresentation));
	sample.desktop.elements[0].flags |= UiElementSelected;
	CHECK(center.Publish(sample) == UiChangeElements);
	sample.appearance.dark = true;
	CHECK(center.Publish(sample) == UiChangeAppearance);
	// 主栏位置还不稳定时不带这一项，保留上一次的值。
	sample.bar.reset();
	CHECK((center.Publish(sample) == 0 && center.Snapshot().bar.x == 800));
	sample.bar = UiBarState{ false, UiBarPlacement::Floating, 300, 400, { 0, 0, 1920, 1080 } };
	CHECK(center.Publish(sample) == UiChangeBar);
	CHECK(notices.size() == 6);

	// 白板主栏与白板翻页由两个线程分别发布，读到的是合在一起的一份。
	UiElementSet pager;
	pager.elements.push_back({ "pager.whiteboard/Next", "pager.whiteboard", L"下一页", UiElementEnabled });
	CHECK(center.PublishWhiteboardPager(pager) == UiChangeElements);
	CHECK(center.PublishWhiteboardPager(pager) == 0);
	sample.whiteboard.elements.push_back({ "Inkeys.Bar.Draw", "bar", L"绘制", UiElementEnabled });
	CHECK(center.Publish(sample) == UiChangeElements);
	CHECK(center.Snapshot().whiteboard->elements.size() == 2);
	CHECK((center.Find(UiEnvironmentWhiteboard, "pager.whiteboard/Next") && !center.Find(UiEnvironmentDesktop, "pager.whiteboard/Next")));
	CHECK(!center.Find(9, "Inkeys.Bar.Draw"));
	CHECK(center.PublishWhiteboardPager({}) == UiChangeElements);
	CHECK(center.Snapshot().whiteboard->elements.size() == 1);
}

TEST_CASE("plugin-ui-actions", "[pure][platform][plugin]")
{
	CHECK(ResolveUiActionOwner(UiEnvironmentDesktop, "pager.presentation/Next") == UiActionOwner::Desktop);
	CHECK(ResolveUiActionOwner(UiEnvironmentWhiteboard, "pager.whiteboard/Next") == UiActionOwner::WhiteboardPager);
	CHECK(ResolveUiActionOwner(UiEnvironmentWhiteboard, "pager.whiteboard.background/Color1") == UiActionOwner::WhiteboardPager);
	CHECK(ResolveUiActionOwner(UiEnvironmentWhiteboard, "Inkeys.Bar.Draw") == UiActionOwner::Whiteboard);
	// 插件登记的主栏组件 ID 恰好以 pager. 开头时仍属于主栏。
	CHECK(ResolveUiActionOwner(UiEnvironmentWhiteboard, "pager.tools.next") == UiActionOwner::Whiteboard);
	CHECK(ResolveUiActionOwner(UiEnvironmentWhiteboard, "pager.whiteboard.next") == UiActionOwner::Whiteboard);
	CHECK(!ResolveUiActionOwner(0, "Inkeys.Bar.Draw"));

	UiCenter center;
	std::vector<UiActionResult> results;
	// 执行者没上线时不入队，也不回报。
	CHECK(center.Submit(UiActionOwner::Desktop, Action("a", results)) == UiActionResult::Ended);
	int wakes = 0;
	center.OpenOwner(UiActionOwner::Desktop, [&] { ++wakes; });
	CHECK(center.Submit(UiActionOwner::Desktop, Action("a", results)) == UiActionResult::Ok);
	CHECK((wakes == 1 && center.HasActions(UiActionOwner::Desktop) && !center.HasActions(UiActionOwner::Whiteboard)));
	auto taken = center.Take(UiActionOwner::Desktop);
	REQUIRE(taken);
	CompleteUiAction(*taken, UiActionResult::Ok);
	CompleteUiAction(*taken, UiActionResult::Busy); // 只回报一次
	CHECK((results == std::vector{ UiActionResult::Ok } && !center.Take(UiActionOwner::Desktop)));
	results.clear();

	// 每个插件的上限互不影响，跨执行者合计。
	center.OpenOwner(UiActionOwner::BarPlacement, {});
	for (std::size_t index = 0; index < MaxUiActionsPerPlugin; ++index)
		CHECK(center.Submit(index % 2 ? UiActionOwner::Desktop : UiActionOwner::BarPlacement, Action("a", results)) == UiActionResult::Ok);
	CHECK(center.Submit(UiActionOwner::Desktop, Action("a", results)) == UiActionResult::LimitReached);
	CHECK(center.Submit(UiActionOwner::Desktop, Action("b", results)) == UiActionResult::Ok);

	// 插件停止：它的动作直接丢弃，不回报；别的插件不受影响。
	CHECK(center.RemovePlugin("a") == MaxUiActionsPerPlugin);
	CHECK((results.empty() && !center.HasActions(UiActionOwner::BarPlacement) && center.HasActions(UiActionOwner::Desktop)));

	// 等待过久以“忙”结束；没到期的留在队列里。
	const auto now = std::chrono::steady_clock::now();
	CHECK(center.Expire(UiActionOwner::Desktop, now) > now);
	CHECK(results.empty());
	CHECK(center.Expire(UiActionOwner::Desktop, now + UiActionTimeout * 2) == std::chrono::steady_clock::time_point::max());
	CHECK(results == std::vector{ UiActionResult::Busy });
	results.clear();

	// 取出时也核对期限：过期的以“忙”结束，不会被执行。
	CHECK(center.Submit(UiActionOwner::Desktop, Action("b", results)) == UiActionResult::Ok);
	CHECK((!center.Take(UiActionOwner::Desktop, std::chrono::steady_clock::now() + UiActionTimeout * 2) && results == std::vector{ UiActionResult::Busy }));
	results.clear();
	// 提交者已停止：排着的不再取出也不回报，之后的提交不再入队。
	std::atomic<bool> stopped{ false };
	auto revocable = Action("c", results);
	revocable.revoked = &stopped;
	CHECK(center.Submit(UiActionOwner::Desktop, revocable) == UiActionResult::Ok);
	stopped = true;
	CHECK((!center.Take(UiActionOwner::Desktop) && results.empty() && !center.HasActions(UiActionOwner::Desktop)));
	CHECK(center.Submit(UiActionOwner::Desktop, std::move(revocable)) == UiActionResult::Ended);

	// 退出要等在途的唤醒结束：返回之后唤醒函数引用的对象就可以销毁。
	{
		UiCenter closing;
		std::atomic<bool> waking{ false }, release{ false }, closed{ false };
		closing.OpenOwner(UiActionOwner::WhiteboardPager, [&] { waking = true; while (!release) std::this_thread::yield(); });
		std::vector<UiActionResult> ignored;
		std::thread submitter([&] { (void)closing.Submit(UiActionOwner::WhiteboardPager, Action("a", ignored)); });
		while (!waking) std::this_thread::yield();
		std::thread closer([&] { closing.CloseOwner(UiActionOwner::WhiteboardPager); closed = true; });
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
		CHECK(!closed);
		release = true;
		submitter.join();
		closer.join();
		CHECK(closed);
	}

	// 执行者退出：排队中的动作以“已结束”回报，之后不再受理。
	CHECK(center.Submit(UiActionOwner::Desktop, Action("b", results)) == UiActionResult::Ok);
	center.CloseOwner(UiActionOwner::Desktop);
	CHECK(results == std::vector{ UiActionResult::Ended });
	CHECK(center.Submit(UiActionOwner::Desktop, Action("b", results)) == UiActionResult::Ended);
}

TEST_CASE("plugin-ui-threads", "[pure][platform][plugin]")
{
	UiCenter center;
	center.Activate();
	std::atomic<int> completed{ 0 }, accepted{ 0 };
	std::atomic<bool> stop{ false };
	center.OpenOwner(UiActionOwner::Desktop, {});
	std::thread worker([&]
	{
		while (!stop || center.HasActions(UiActionOwner::Desktop))
			if (auto action = center.Take(UiActionOwner::Desktop)) CompleteUiAction(*action, UiActionResult::Ok);
			else std::this_thread::yield();
	});
	std::thread publisher([&]
	{
		auto sample = Sample();
		for (int index = 0; index < 500; ++index)
		{
			sample.bar->x = index;
			(void)center.Publish(sample);
			(void)center.Snapshot();
		}
	});
	std::vector<std::thread> plugins;
	for (int plugin = 0; plugin < 4; ++plugin)
		plugins.emplace_back([&, id = "p" + std::to_string(plugin)]
		{
			for (int index = 0; index < 500; ++index)
			{
				UiAction action;
				action.pluginId = id;
				action.complete = [&](UiActionResult) { ++completed; };
				if (center.Submit(UiActionOwner::Desktop, std::move(action)) == UiActionResult::Ok) ++accepted;
				else std::this_thread::yield();
			}
		});
	for (auto& plugin : plugins) plugin.join();
	publisher.join();
	stop = true;
	worker.join();
	CHECK((accepted > 0 && completed == accepted));
}

namespace
{
	// 记下登记表要求显示的动作。显示能力是函数指针，所以用静态变量。
	std::vector<std::string> shownCalls;
	const IndicatorDisplay recordingDisplay{
		[](std::uint64_t key, std::uint32_t, std::uint32_t color, const std::wstring& text)
		{ shownCalls.push_back("show " + std::to_string(key & 0xFF) + " " + std::to_string(color) + " " + std::to_string(text.size())); },
		[](std::uint64_t key) { shownCalls.push_back("hide " + std::to_string(key & 0xFF)); },
		[](std::uint64_t key, double progress) { shownCalls.push_back("progress " + std::to_string(key & 0xFF) + " " + std::to_string(static_cast<int>(progress * 100))); } };
	[[nodiscard]] std::vector<std::string> TakeCalls() { return std::exchange(shownCalls, {}); }
}

TEST_CASE("plugin-indicators", "[pure][platform][plugin]")
{
	using Calls = std::vector<std::string>;
	IndicatorCatalog catalog;
	std::uint64_t first = 0, second = 0, other = 0;
	CHECK(catalog.Register("a", "one", L"One", 0, &first) == IndicatorResult::Ok);
	CHECK(catalog.Register("a", "one", L"Again", 0, &second) == IndicatorResult::AlreadyExists);
	CHECK(catalog.Register("a", "two", L"", 0, &second) == IndicatorResult::InvalidArgument);
	CHECK(catalog.Register("a", "two", L"Two", IndicatorIconCount, &second) == IndicatorResult::InvalidArgument);
	CHECK(catalog.Register("b", "one", L"Other", 3, &other) == IndicatorResult::Ok);

	// 插件的启动回调早于主栏：接上显示时补发，连同进度。
	CHECK(catalog.SetProgress(first, 0.5) == IndicatorResult::NotShown);
	CHECK((catalog.Show(first, L"text", 0x123456) == IndicatorResult::Ok && catalog.SetProgress(first, 0.5) == IndicatorResult::Ok));
	CHECK(TakeCalls().empty());
	catalog.SetDisplay(recordingDisplay);
	CHECK(TakeCalls() == Calls{ "show 1 " + std::to_string(0xFF123456u) + " 4", "progress 1 50" });

	// 用户关掉其中一个：撤下并告诉插件；期间的更新记下来，重新打开时显示最新内容。
	catalog.SetEnabled("a.one", false);
	CHECK((TakeCalls() == Calls{ "hide 1" } && !catalog.Allowed(first) && catalog.Allowed(other)));
	CHECK((catalog.Show(first, L"longer text", 0) == IndicatorResult::Blocked && catalog.SetProgress(first, -3) == IndicatorResult::Ok && TakeCalls().empty()));
	CHECK(catalog.DisabledIds() == std::set<std::string>{ "a.one" });
	catalog.SetEnabled("a.one", true);
	CHECK(TakeCalls() == Calls{ "show 1 " + std::to_string(0xFF000000u) + " 11" });
	// 总开关由主栏自己隐藏，这里只影响“是否允许”的回答。
	catalog.SetMasterEnabled(false);
	CHECK((!catalog.Allowed(first) && catalog.Show(first, L"x", 0) == IndicatorResult::Blocked && TakeCalls().size() == 1));
	catalog.SetMasterEnabled(true);

	CHECK((catalog.Hide(first) == IndicatorResult::Ok && catalog.Hide(first) == IndicatorResult::NotShown && TakeCalls() == Calls{ "hide 1" }));
	CHECK(catalog.Show(first, std::wstring(500, L'x'), 0) == IndicatorResult::Ok);
	CHECK(TakeCalls() == Calls{ "show 1 " + std::to_string(0xFF000000u) + " " + std::to_string(MaxIndicatorTextLength) });
	CHECK(catalog.Show(first, L"", 0) == IndicatorResult::InvalidArgument);

	// 上限：每个插件的注册数，以及所有插件同时显示的总数。
	for (std::size_t index = 1; index < MaxIndicatorsPerPlugin; ++index)
		CHECK(catalog.Register("a", "n" + std::to_string(index), L"N", 0, &second) == IndicatorResult::Ok);
	CHECK(catalog.Register("a", "more", L"N", 0, &second) == IndicatorResult::LimitReached);
	std::size_t shown = 1;
	for (int plugin = 0; shown < MaxIndicatorsShown; ++plugin)
		for (std::size_t index = 0; index < MaxIndicatorsPerPlugin && shown < MaxIndicatorsShown; ++index, ++shown)
		{
			std::uint64_t key = 0;
			CHECK(catalog.Register("p" + std::to_string(plugin), "i" + std::to_string(index), L"N", 0, &key) == IndicatorResult::Ok);
			CHECK(catalog.Show(key, L"t", 0) == IndicatorResult::Ok);
		}
	CHECK(catalog.Show(other, L"t", 0) == IndicatorResult::LimitReached);
	CHECK(catalog.Show(first, L"t", 0) == IndicatorResult::Ok); // 已在显示的可以继续更新

	// 插件停止：撤下它的全部，腾出名额；用户的开关保留。
	(void)TakeCalls();
	catalog.SetEnabled("a.one", false);
	(void)TakeCalls();
	CHECK((catalog.RemovePlugin("a") == MaxIndicatorsPerPlugin && TakeCalls().empty())); // 已被用户关掉，不再重复撤下
	CHECK((catalog.Show(first, L"t", 0) == IndicatorResult::NotFound && catalog.Show(other, L"t", 0) == IndicatorResult::Ok));
	CHECK((catalog.Remove(other) == IndicatorResult::Ok && catalog.Remove(other) == IndicatorResult::NotFound));
	CHECK(catalog.Register("a", "one", L"One", 0, &first) == IndicatorResult::Ok);
	CHECK(!catalog.Allowed(first));
}

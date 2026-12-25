#include "../support/Fixture.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <chrono>
#include <future>
#include <stdexcept>

import Inkeys.Helper.SessionEndGuard;

using namespace Inkeys::Testing;
using namespace std::chrono_literals;

// 消息由另一线程发给真实窗口，与系统关机时的投递方式一致。
TEST_CASE("关机时等退出完成才放行", "[window][launch]")
{
	std::atomic_int reasons = 0, ends = 0;
	std::future<LRESULT> released; // 先于守护对象声明：检查失败提前返回时，先放行消息再等发送线程
	Inkeys::Helper::SessionEndGuard guard;
	REQUIRE(guard.Start({
		.end = [&] { ++ends; throw std::runtime_error("end"); }, // 回调出错也不能提前放行或弄崩程序
		.reason = [&] { ++reasons; return std::wstring(L"saving"); } }));
	const HWND window = guard.Window();
	// 会话结束消息只发给顶层窗口。
	REQUIRE(GetAncestor(window, GA_PARENT) == GetDesktopWindow());
	CHECK_FALSE(IsWindowVisible(window));

	SECTION("取消关机后程序照常运行")
	{
		CHECK(SendMessageW(window, WM_QUERYENDSESSION, 0, 0) == TRUE);
		CHECK(reasons == 1);
		(void)SendMessageW(window, WM_ENDSESSION, FALSE, 0);
		CHECK(ends == 0);
		CHECK(IsWindow(window));
	}
	SECTION("外部关闭消息不能去掉守护")
	{
		(void)SendMessageW(window, WM_CLOSE, 0, 0);
		CHECK(IsWindow(window));
	}
	SECTION("安装程序要求关闭不算关机")
	{
		CHECK(SendMessageW(window, WM_QUERYENDSESSION, 0, ENDSESSION_CLOSEAPP) == TRUE);
		(void)SendMessageW(window, WM_ENDSESSION, TRUE, ENDSESSION_CLOSEAPP);
		CHECK(reasons == 0);
		CHECK(ends == 0);
	}
	SECTION("关机与注销都要等退出完成")
	{
		const LPARAM reason = GENERATE(LPARAM{ 0 }, static_cast<LPARAM>(ENDSESSION_LOGOFF));
		CAPTURE(reason);
		released = std::async(std::launch::async, [&] { return SendMessageW(window, WM_ENDSESSION, TRUE, reason); });
		REQUIRE(WaitUntil("正常退出已发起", [&] { return ends == 1; }, 5s));
		CHECK(released.wait_for(200ms) == std::future_status::timeout);
		guard.Finish();
		CHECK(released.wait_for(5s) == std::future_status::ready);
	}
	guard.Finish();
	CHECK_FALSE(IsWindow(window));
}

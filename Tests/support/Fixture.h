#pragma once

#include "Artifacts.h"
#include "Record.h"
// 用例可能先包含了带 min/max 宏的 Windows 头文件，它们会破坏 Catch2。
#undef min
#undef max
#include "../catch2/catch_amalgamated.hpp"

#include <chrono>
#include <functional>
#include <source_location>
#include <string>
#include <string_view>

namespace Inkeys::Testing
{
	// 标记当前进行到哪一步。失败、崩溃、超时的摘要都会带上最近的步骤；同一用例里重复调用即替换。
	void Step(std::string_view name);

	// 反复检查条件直到成立；超时则记一条失败，写明在等什么、等了多久、最后看到什么，然后返回 false。
	// observe 返回一段文字，描述当前观察到的值。
	bool WaitUntil(std::string_view what, const std::function<bool()>& condition,
		std::chrono::milliseconds limit = std::chrono::seconds(5),
		const std::function<std::string()>& observe = {},
		std::source_location where = std::source_location::current());

	// 与 WaitUntil 相同，但等待期间处理当前线程的窗口消息。
	bool PumpUntil(std::string_view what, const std::function<bool()>& condition,
		std::chrono::milliseconds limit = std::chrono::seconds(5),
		const std::function<std::string()>& observe = {},
		std::source_location where = std::source_location::current());

}

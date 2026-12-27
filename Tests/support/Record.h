#pragma once

#include <functional>
#include <source_location>
#include <string>
#include <string_view>

// 只需要 Record 的旧用例包含这个头，不必引入整个 Catch2，编译更快。
namespace Inkeys::Testing
{
	// 记录一条检查。旧用例的手写断言都转到这里，保留原描述并补上文件与行号；新用例直接用 CHECK。
#if INKEYS_TESTING
	bool Record(bool passed, std::string_view what, std::source_location where = std::source_location::current());
#else
	// 发布构建不含测试代码，残留在产品源文件里的自检函数不会被引用，这里只让它们能通过编译。
	inline bool Record(bool passed, std::string_view, std::source_location = std::source_location::current()) { return passed; }
#endif

	// 把一个旧入口登记为用例：返回值非零且没有任何具体失败时，会明确指出原因缺失。
	struct Suite
	{
		Suite(std::string name, std::string tags, std::function<int()> run,
			std::source_location where = std::source_location::current());
	};

	// 当前用例已经记录的失败条数，用来发现“返回了失败却没有说明原因”的旧用例。
	std::size_t RecordedFailures();

	// 需要真实子进程的自检：程序启动时先询问这些入口，返回 true 表示本次就是子进程，按 result 退出。
	struct Child
	{
		Child(bool (*run)(int& result));
	};

	// 用给定参数再启动一次本程序并等待结束，输出并入当前用例；返回退出码，超时返回 -1。
	int RunSelf(const std::wstring& arguments, unsigned long milliseconds = 120000);

	// 同一个自检拆成若干分片，各占一个用例：名字后面加 -1、-2……。被测代码用 Shard.h 的 TakeShard() 分配。
	struct ShardedSuite
	{
		ShardedSuite(const std::string& name, const std::string& tags, int count, std::function<int()> run,
			std::source_location where = std::source_location::current());
	};

	// 需要参数的人工工具，例如回放日志、导出调色板：<程序> --tool <名字> [参数…]。不是用例，运行器不会执行。
	struct Tool
	{
		Tool(const char* name, int (*run)(int argc, char** argv));
	};
}

// 旧入口的登记写法：INKEYS_SUITE("wake-signal", "[pure][platform]", RunWakeSignalTests);
#define INKEYS_SUITE_JOIN2(a, b) a##b
#define INKEYS_SUITE_JOIN(a, b) INKEYS_SUITE_JOIN2(a, b)
#define INKEYS_SUITE(name, tags, ...) \
	static const ::Inkeys::Testing::Suite INKEYS_SUITE_JOIN(inkeysSuite, __COUNTER__)(name, tags, __VA_ARGS__)
#define INKEYS_TOOL(name, ...) \
	static const ::Inkeys::Testing::Tool INKEYS_SUITE_JOIN(inkeysTool, __COUNTER__)(name, __VA_ARGS__)
#define INKEYS_CHILD(...) \
	static const ::Inkeys::Testing::Child INKEYS_SUITE_JOIN(inkeysChild, __COUNTER__)(__VA_ARGS__)
#define INKEYS_SHARDED_SUITE(name, tags, count, ...) \
	static const ::Inkeys::Testing::ShardedSuite INKEYS_SUITE_JOIN(inkeysSharded, __COUNTER__)(name, tags, count, __VA_ARGS__)

#pragma once

#include <filesystem>
#include <string>

// 覆盖率构建（python Tests/run.py --coverage）专用。编译器在每个分支插入一次回调，首次执行时记下位置。
// 其他构建里全部是空操作。
namespace Inkeys::Testing
{
#ifdef INKEYS_COVERAGE
	// 开始一个用例：清空，去掉静态初始化和前一个用例留下的记录；并让它启动的子进程知道自己属于谁。
	void BeginCoverage(const std::string& caseName);
	// 把执行过的位置写进运行器指定的目录；子进程用同一个用例名，由运行器合并。
	void WriteCoverage(const std::string& caseName);
	// 子进程开始与返回前调用；所属用例名由父进程通过环境变量传入。
	void BeginChildCoverage();
	void WriteChildCoverage();
	// 导出每个函数的位置、大小与源文件，供运行器换算。
	int WriteFunctionTable(const std::filesystem::path& path);
#else
	inline void BeginCoverage(const std::string&) {}
	inline void WriteCoverage(const std::string&) {}
	inline void BeginChildCoverage() {}
	inline void WriteChildCoverage() {}
	inline int WriteFunctionTable(const std::filesystem::path&) { return 2; }
#endif
}

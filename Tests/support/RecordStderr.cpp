#include "Record.h"

#include <cstdio>

// 主程序的开发构建也带着这些自检代码，但不链接测试夹具；这里只把失败写到 stderr。
namespace Inkeys::Testing
{
	bool Record(bool passed, std::string_view what, std::source_location where)
	{
		if (!passed) std::fprintf(stderr, "%s(%u): FAIL %.*s\n", where.file_name(), where.line(), static_cast<int>(what.size()), what.data());
		return passed;
	}
}

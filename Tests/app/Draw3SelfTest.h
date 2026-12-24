#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <io.h>

#include "../../Inkeys/Inkeys/Drawing/Draw3/Draw3.DiagnosticOutput.h"

namespace Inkeys::Testing
{
	// Draw3 自检的诊断行走标准流；先补齐 stderr 句柄，再启动诊断输出，测试结束时停止。
	template <class Test>
	int Draw3SelfTest(Test&& test)
	{
		const HANDLE errorHandle = GetStdHandle(STD_ERROR_HANDLE);
		if (!errorHandle || errorHandle == INVALID_HANDLE_VALUE)
		{
			const int descriptor = _fileno(stderr);
			const intptr_t redirected = descriptor >= 0 ? _get_osfhandle(descriptor) : -1;
			if (redirected != -1 && redirected != -2) (void)SetStdHandle(STD_ERROR_HANDLE, reinterpret_cast<HANDLE>(redirected));
		}
		Inkeys::Drawing::Draw3::DiagnosticOutput::Session diagnostics;
		(void)diagnostics.Start(Inkeys::Drawing::Draw3::DiagnosticOutput::Mode::StdStream);
		const int result = test();
		(void)diagnostics.Stop();
		return result;
	}
}

#pragma once

#include <windows.h>

#include "InkeysPluginSDK/include/inkeys/plugin/abi.h"

// 内置插件的创建函数：定义在各插件自己的源文件里（Builtin\<名称>\），由内置插件表（Plugin.Builtin.cpp）引用。
// 与第三方插件 DLL 导出的 InkeysPluginCreate 同型，但不导出——exe 不能导出这两个入口名。
extern "C++" {
namespace Inkeys::Plugin::Builtin
{
	HRESULT __cdecl CreateIslandCallerPlugin(IInkeysHost* host, IInkeysPlugin** plugin);
}
}

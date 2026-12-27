#include "IdtMain.h"

// 被多个模块引用的进程级变量。放在主程序入口之外，测试程序才能和主程序共用同一份编译结果。
// 版本号仍留在 IdtMain.cpp：发布流程用脚本从那里读取。
wstring userId;									// 用户GUID
wstring globalPath;								// 程序当前路径
wstring pluginPath;								// 数据保存的路径

wstring programArchitecture = L"win32";
wstring targetArchitecture = L"win32";
wstring windowsEdition;

IdtAtomic<int> offSignal;						// 关闭指令

IdtAtomic<bool> useMouseInput;

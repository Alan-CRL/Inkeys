#pragma once

#include "../IdtMain.h"

bool hasUiAccess(HANDLE tok);
void SurperTopMain(wstring lpCmdLine);
int RunSuperTopTokenFailureTest() noexcept;

extern IdtAtomic<bool> hasSuperTop;
void LaunchSurperTop(wstring cmdLine);

// 启动时怎样处理超级置顶。接力只做一次：接力后的进程仍没有 UIAccess 就是失败，
// 由启动流程关闭该设置，不能再次接力，也不能当作未启用而跳过。
enum class SuperTopStartup { Skip, Relay, Failed };
constexpr SuperTopStartup DecideSuperTopStartup(bool enabled, bool tokenReady, bool uiAccess, bool relayed) noexcept
{
	if (!enabled || !tokenReady || uiAccess) return SuperTopStartup::Skip;
	return relayed ? SuperTopStartup::Failed : SuperTopStartup::Relay;
}

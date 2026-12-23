#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../../Inkeys/IdtMain.h"
#include "../../Inkeys/Inkeys/Helper/FailedCleanupRealCases.h"
#include "../../Inkeys/Inkeys/Helper/Ui3PresentationFixtureAuth.h"

import Inkeys.UI.Bar.PresentationSource;

// 这两个夹具只能由真正的主程序入口承担，测试程序里一律拒绝。
namespace Inkeys::Shutdown
{
	int RunMainFailedCleanupUlwCounterexample(const VerifiedCleanupRealLaunch&) noexcept { return 84; }
}

namespace Inkeys::UI::Bar
{
	bool EnsureAuthorizedUi3FixtureDpiAwareness(const Ui3FixtureAuthorization&) noexcept { return false; }
}

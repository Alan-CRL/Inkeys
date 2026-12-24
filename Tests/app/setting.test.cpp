#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../../Inkeys/IdtMain.h"
#include "../../Inkeys/IdtI18n.h"
#include "../support/Record.h"
#include "Draw3SelfTest.h"

import Inkeys.UI.Setting;

using namespace Inkeys::UI::Setting;

INKEYS_SUITE("setting-business-cancellation", "[pure][setting][alone]", RunBusinessCancellationProductionTest);
INKEYS_SUITE("setting-font-lifecycle", "[warp][setting][alone]", RunFontLifecycleProductionTest);
INKEYS_SUITE("setting-texture-recovery", "[warp][setting][alone]", RunTextureRecoveryProductionTest);
INKEYS_SUITE("setting-palm-test-page", "[pure][setting][alone]", [] { return Inkeys::Testing::Draw3SelfTest([] { return RunPalmTestChildProbe(); }); });
INKEYS_SUITE("i18n-locales", "[pure][i18n][alone]", [] { return IdtTest::RunI18nLocaleTests(); });

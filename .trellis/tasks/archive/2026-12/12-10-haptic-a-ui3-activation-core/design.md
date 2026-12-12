# A 设计

见父任务 `design.md` §2（UI3 接口）、§3（Draw3 合同）、§6（规范）。本子任务细节：

- 文件：`UI/UI3/UI3.Interaction.cppm`（声明 + `ButtonPointerState` 内联调用）、`UI/UI3/UI3.Interaction.cpp`（线程局部绑定、`NotifyActivation`、识别器 `Emit` 处调用）、`Drawing/Draw3/Draw3.HapticRequest.h`（`activatedAt`、`Current`、`ClickInactiveReason`）、`UI/Bar/Bar.Haptics.cppm/.cpp`（`Activate`；`AcceptedClick` 内部改为“Up 且同源 → 返回源”，发布前由调用方 `Activate`）、`UI/Bar/Bar.Interaction.cpp`（仅 `AcceptBarButtonFeedback` 发布前调用 `Activate`，保持旧行为）。
- `NotifyActivation` 只读取线程局部 sink 并调用；sink 函数须 noexcept，禁止在其中做阻塞或 WinRT 调用（Bar 现有发布链只做原子与短锁入队，满足要求）。
- 识别器调用点放在 `Emit` 对 `GestureKind::Click/DoubleClick` 且 `button == Primary` 时，避免各调用方重复判断。
- 兼容：抬起激活的源 `activatedAt ≈ upAt`，与旧 `Current` 等价，桌面主栏行为不变。
- 测试放在现有 `InkeysHeadlessTests/draw3_haptic_tests.cpp` 与 `ui_pointer_tests.cpp`，只补行为必需用例。

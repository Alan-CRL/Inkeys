# A 执行计划

- [ ] 复核行号：`UI3.Interaction.cppm:139-259`、`UI3.Interaction.cpp`（识别器 `Emit`）、`Draw3.HapticRequest.h:12-41/168-255`、`Bar.Haptics.cppm:214-228`、`Bar.Interaction.cpp:988-1004`。
- [ ] UI3：sink / scope / `NotifyActivation`；`ButtonPointerState` Up 激活与识别器主键 Click/DoubleClick 调用。
- [ ] Draw3：`activatedAt`、`Current`、`not_activated`。
- [ ] Bar.Haptics：`Activate`；`AcceptBarButtonFeedback` 发布前 `Activate`，行为不变。
- [ ] 测试：按 prd AC 更新 / 补充 `draw3_haptic_tests.cpp`、`ui_pointer_tests.cpp`。
- [ ] 规范：`pen-haptics.md` 按钮章节与合同、`ui-pointer-session.md:164`。
- [ ] 验证：完整 `InkeysRepo.sln Debug|ARM64`；`InkeysHeadlessTests.exe --no-window`；`git diff --check`；BOM/CRLF。

回退点：本子任务单独提交；B/C/D 未开始前可直接回退。

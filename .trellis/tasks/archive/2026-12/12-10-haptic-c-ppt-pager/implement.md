# C 执行计划

- [ ] 复核 `research/investigation.md` §1、§2 行号。
- [ ] 抽出共用观察函数，Bar 改为转调（行为与诊断不变）。
- [ ] `PointerClient` 加 tokens/锁；WndProc 被动观察；`DeliverTouch` 绑定与取消。
- [ ] `SurfaceInputEvent::feedback`；`ProcessNativePointer` 填入。
- [ ] `PageControlInputEvent` 绑定接收者；方向键 Down 显式激活；长按 tick 不激活。
- [ ] 测试：方向键 Down 一次、长按零次、页码 Up 一次、鼠标 / 手指 / 禁用 / 取消零次；既有来源矩阵通过。
- [ ] 规范：`pen-haptics.md` 补 PPT 翻页条款。
- [ ] 验证：完整 solution、headless；`git diff --check`；BOM/CRLF；生成实机包交用户验 M6 / 屏幕笔。

回退点：单独提交；不影响 B/D。

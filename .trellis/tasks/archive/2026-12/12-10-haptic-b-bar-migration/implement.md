# B 执行计划

- [ ] 复核 `research/investigation.md` §4 全部行号与 `Bar.Button.cpp` 的 `RejectButtonAction` 调用。
- [ ] 绑定 Bar 接收者（`ResumeMainInteraction`）。
- [ ] 逐组核对原语自动激活点即动作执行点；不经原语者补显式 `NotifyActivation()`。
- [ ] 显式点：主按钮、滑块 / 预览 / FineDial、调色板、两处长按固定、色块按下。
- [ ] 删除旧接受机制及测试中的旧断言，改写为激活语义的真实路径断言。
- [ ] 验证：完整 solution、headless、必要隐藏自检子集；`git diff --check`；BOM/CRLF。
- [ ] 规范 `pen-haptics.md` 新控件接入规则改为“原语自动 / 自行判定处显式调用”。

回退点：单独提交；回退后 A 的接口仍在，主栏退回旧接受点（需同时恢复 A 中保留的旧函数）。

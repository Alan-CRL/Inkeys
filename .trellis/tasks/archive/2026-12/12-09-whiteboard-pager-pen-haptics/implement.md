# 父任务执行计划（集成）

父任务本身不改代码；按顺序推进子任务，最后做跨子任务验收。

## 顺序

1. `12-10-haptic-a-ui3-activation-core`（A）：接口、原语接入、Draw3 合同、规范草稿。A 完成后旧的 `AcceptBarButtonFeedback` 仍可工作（抬起即激活的源同样满足新 `Current`）。
2. `12-10-haptic-b-bar-migration`（B）与 `12-10-haptic-c-ppt-pager`（C）可先后进行，互不改同一文件（C 只从 `Bar.Interaction.cpp` 抽出观察函数——若与 B 同期，C 先于 B 提交该抽取，或由 B 一并完成；实施时按实际先后在对方 implement.md 记录）。
3. `12-10-haptic-d-whiteboard-window`（D）：依赖 B 在 `ResumeMainInteraction` 的宿主绑定。

## 集成验收（每个子任务收尾后增量执行，最后一次全量）

- [ ] 完整 `InkeysRepo.sln Debug|ARM64`（ARM64 原生 MSBuild，超时 ≥5 分钟）。
- [ ] `Build/ARM64/Debug/InkeysHeadlessTests.exe --no-window`。
- [ ] 必要的隐藏自检子集（白板控件、PageControl 路由）；按记忆规则不在用户用机时循环跑开窗自检。
- [ ] `git diff --check`；改动的 `.cpp/.cppm/.h` 保持 UTF-8 BOM + CRLF。
- [ ] 规范 `pen-haptics.md`、`ui-pointer-session.md` 与实现一致。
- [ ] 生成实机包，交用户按 PRD AC1–AC6 实测（Surface 笔、Pointer-only 数位板、屏幕笔；开启“测试触控反馈”诊断后日志可定位每次 Click 的发布与消费）。

## 回退点

- 每个子任务独立提交；B/C/D 任一可单独回退。A 回退前须先回退依赖它的子任务。

# C2.2 实施计划

Claude 写实现，Codex（Sol，High，`service_tier=default`，只读）独立审核。阶段二的修正方案在拿到日志后另行规划。

## 阶段一：诊断日志

1. `Log::Channel` 新增 `InputTrace`（名称 "InputTrace"）；配置 `Experimental.Inkeys3.ConsoleOutput.InputTrace`（默认 false、NoUpload）；调试页开关“输入报点与断触接续”与 i18n，接线照现有 `CanvasPan` 等开关（启动时读配置、重启生效）。与 C2.1 的“触摸面积回报”及分区改名合并为一次设置页/i18n 改动。
2. 输入报点：在 `Draw3.DrawingController.cpp` 消费接触快照处（RTS 与 WM_POINTER 汇合后）按通道开关输出 Down/Move/Up/Cancel（字段见 prd）。
3. 断触接续：
   - 等待重连开始：抬起被延迟处（约 26525 行，`kInterruptedStrokeReconnectWindowSeconds` 截止）。
   - 候选评估：约 25418 行候选循环内逐候选记录；`rejected`（约 25451 行）与 `linked`（约 25654 行）改由 `InputTrace` 通道控制，`linked` 增加新落点、候选终点、活动接触数与同时等待数。
   - 超时收尾：约 25820 行清除等待处。
4. 构建：`InkeysRepo.sln` Debug|ARM64；跑断线重连相关隐藏测试（`PanHistoryTests`、`InkPrediction` 重连用例）与 i18n 校验。
5. Codex 只读审核 diff；Claude 修正复审。
6. 交给用户按 prd 的复现方法取日志（阶段一可与 C2.1 一起交付构建）。

## 阶段二：定位与修正

7. 分析日志，写出误连成因与修正方案（`design.md`），请用户确认后实施、补测试、Codex 审核、实机复测。
8. 收尾：spec 更新、中期总任务地图、经授权提交、归档。

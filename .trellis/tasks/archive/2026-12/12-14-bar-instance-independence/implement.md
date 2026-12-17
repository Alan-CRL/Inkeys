# 主栏三处实例独立 · 执行计划

## 顺序

1. [x] `IdtState`：抽出工作区默认工具构造；新增 `GetWorkspaceStateModeSnapshot(Workspace)`；新增桌面实例所属非白板工作区的解析（只读现有字段）。
2. [x] 白板实例三处读取点改为读白板工作区（`Bar.RenderLoop.cpp:333`、`Bar.Interaction.cpp:9193`、`Bar.Main.cpp:500`）。
3. [x] 桌面实例读取点改为读所属非白板工作区（`GetCommittedStateModeSnapshot` 的调用处，以及 `Bar.Button.cpp:1186`、`:1459`）。
4. [x] `Bar.A2.cppm`：按实例解析白板按钮动作（新增 None），接入 `Bar.Button.cpp:620-628`。
5. [x] 跨实例 300 ms 白板请求守卫；常量与 `BarToggleClickCoalescer` 共用。
6. [x] 同步受影响用例（design §4）。

## 验证

- 构建：`InkeysRepo.sln`，`Debug | ARM64`，ARM64 原生 MSBuild，超时 ≥ 5 分钟。
- 无窗口自检：只跑 StateMode 生产测试、Bar 共享交互 worker 测试、Host/EraserAttribute 相关用例；会开窗的白板自检不在用户用机时成批跑。
- 实机（用户）：AC1–AC5。实机若再现闪变，先看 Log 再改代码。

## 约束

- UTF-8 BOM + CRLF；只改必要行。
- 全部子任务完成并实机后统一提交。

## 收尾

- 2026-12-17：用户确认已完成并要求归档（原话：“这两个任务 12-14-shape-color-sync 和 12-14-bar-instance-independence 我怎么记得是已经完成了的？……好像都可以归档并提交了”）。代码 0388fad1、白板形状类别点击与长按 eba09116（2026-12-15，refactoring/draw2），未推送。

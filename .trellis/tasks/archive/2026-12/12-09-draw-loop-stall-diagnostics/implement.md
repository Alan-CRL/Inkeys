# 执行计划（阶段 A）

1. 新建 `Draw3.LoopStallTrace.h`（UTF-8 BOM + CRLF），登记 `Inkeys.vcxproj`、`Inkeys.vcxproj.filters`、`InkeysHeadlessTests.vcxproj`。
2. `draw3_composition_clock_tests.cpp` 末尾追加 `LoopStall` 用例：独占嵌套计时、阈值边界（50 ms 恰好不触发）、无关注不触发、`NoteDown` 重开窗口、`Format` 只含非零段；在 `RunDraw3CompositionClockTests` 中调用。
3. `Draw3.DrawingController.cpp` / `Draw3.ShapeRuntimeActions.inl` 按 design 表接入段与边界；通道关闭时全部短路。
4. 构建：ARM64 原生 MSBuild，`InkeysRepo.sln` Debug|ARM64（≥5 分钟超时）。
5. 自检（不弹窗）：`InkeysHeadlessTests.exe --no-window` 只跑合成时钟子集（`--composition-clock-only`），`Inkeys.exe --draw3-hidden-test`、`--draw3-shape-focus-hidden-test`。
6. 交用户实机：日志等级不限，开“Draw3 日志”，复现问题二（及顺带问题一），读 `[Draw3Diag][loop-stall]`。
7. 依据数据回到规划，补写阶段 B 的 design/implement，用户裁定后再改。

回滚点：阶段 A 全部改动只新增诊断，整体还原即可。

## 实施记录

- 阶段 A：诊断已实现（`Draw3.LoopStallTrace.h`、绘制循环各段、上屏再拆五段与 `presentObserver`）；两轮实机日志定位到帧末“拒收接触按显示周期更新”等待（见 research 日志 4、5）。
- 阶段 B（方案二）：该等待封顶 `1000 / target_fps`，并单独计为 `contactPacingWait`。Debug|ARM64 构建通过，`--composition-clock-only` failures=0，`--draw3-shape-focus-hidden-test`、`--draw3-hidden-test` 退出码 0。待实机。
- 实机验证通过（2026-12-09，用户确认背景有内容时拖动形状不再卡顿）；代码与规范已提交 1cdc1ae2。

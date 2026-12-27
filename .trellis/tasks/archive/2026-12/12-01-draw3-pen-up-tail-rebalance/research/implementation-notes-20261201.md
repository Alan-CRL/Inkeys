# C2.4 实现记录（2026-12-01）

状态：代码已实现，构建与自检通过，**未实机、未提交**。`kDebugCompletedTailVisibility` 当前为 `true`（供实机观察），提交前必须改回 `false`。

## 改动文件

- `Inkeys/Inkeys/Drawing/Draw3/Draw3.InkPrediction.cppm`：`PenTerminalDecision`、`PenTerminalResult`；`ActiveStroke` 增加续写缓冲与诊断字段；声明 `AppendPenTerminalMovePoints`、`CommitPenTerminalContinuation`。
- `Inkeys/Inkeys/Drawing/Draw3/Draw3.StrokeGeometry.cpp`：运动估计、续写生成、收尾判定、并入函数；`ClearPenTerminalState` 清缓冲；`FinalizeStoredStroke` 不再调用旧尾段修正，反色标记改指续写段；尾段记录增加 `continuation` 一行；probe 用例。
- `Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp`：普通笔抬笔一律发 Move；抬笔分支改走新判定；立即抬笔当帧并入、延迟抬笔在 `completeModelUp` 并入；等待期显示续写段；带反色标记的笔走整笔重画。

## 与 design.md 的偏差

1. **最小转弯半径**取 `8 px × DPI 缩放`，不是设计里写的 15 px × DPI。原因：回放验证时用的是 200% 缩放下的 15 px，折算即 7.5 px × DPI。
2. **速度估计**：抬笔点常与最后一个 Move 同位置。同一位置的连续报点取最早的时间，否则速度会被低估约三分之一（自检中发现并修正）。
3. **笔尾修正关闭时**，断触等待期不再显示冻结的预测段。否则笔迹会多画一截、80 ms 后又缩回。
4. **`implement.md` 第 1 步没有按原计划做**：没有把实机采样的真实输入做成产品链路上的回放夹具，改为用合成圆弧和直线驱动真实 modeler。真实手写输入下的效果仍只有离线 Python 原型的数据（`source-fix-20261201.md`），产品代码上要靠实机确认。

## 自检结果

- 构建：`InkeysRepo.sln Debug|ARM64`，ARM64 原生 MSBuild，0 错误。
- `Inkeys.exe --draw3-pen-taper-test`：622438 条断言，0 失败。
- `Inkeys.exe --draw3-palm-eraser-test`（含单指接续与真实模型接续）：通过。
- `Inkeys.exe --draw3-pen-width-test`、`--draw3-device-policy-test`：通过。
- `InkeysHeadlessTests.exe --no-window`：通过（该工程不包含 Draw3 源文件，对本次改动没有覆盖）。
- 没有运行会创建窗口的隐藏窗口测试，没有启动 GUI。

新用例里续写的实测（真实 modeler，96 DPI 配置）：

| 半径 px | 速度 px/s | 抬笔时落后 px | 续写后末点到抬笔点 px | 喂入帧数 | 末段最大转角 rad |
|---|---|---|---|---|---|
| 150 | 1000 | 18.57 | 0.168 | 3 | 0.014 |
| 80 | 1500 | 28.91 | 0.399 | 3 | 0.041 |
| 40 | 600 | 11.43 | 0.179 | 3 | 0.032 |
| 300 | 3000 | 56.11 | 0.674 | 3 | 0.021 |

低速门槛两侧（55 与 65 px/s）末点到抬笔点分别为 0.000 与 0.003 px。

## 断言更新

失效的 10 条断言（共 82 次失败）全部属于合同变化：它们断言“定稿时旧尾段修正已生效并改变了几何”。逐条改为新合同：

| 原断言 | 改为 |
|---|---|
| normal-color finalization actually changes positions | 定稿结果与未修正基线逐点相同 |
| local finalization contract（已提交尾段被改写） | 已提交尾段不被改写 |
| applied tail debug metadata follows explicit switch | 没有续写就没有反色标记；另加“有续写时标记随开关出现、位置为续写第一点的前一段、几何不变” |
| raw absence retains applied normal-color geometry / raw-free debug metadata | 保持未修正基线、无标记 |
| one Up raw sample still publishes repaired geometry / single-Up debug metadata | 保持未修正基线、无标记 |
| untimed baseline confirms benchmark actually repairs geometry | 定稿不改变建模弧线 |
| benchmark debug metadata follows explicit switch | 基准定稿无标记 |

没有放宽与本次无关的断言。旧求解器自身的测试（`inkStrokeModelerTestTests`）未动。

## 新增用例

运动中抬笔续写（4 组半径与速度）、缓冲在确认结束前不进笔迹、并入恰好一次、续写前后 modeler 状态一致（之后喂同一 Move 输出逐点相同）、开关关闭停在落后笔尖、接续时丢弃缓冲、直线抬笔不越过抬笔点、停住后抬笔与慢速抬笔末点精确、门槛两侧连续。

## 自动测试没有覆盖的部分

控制器里的三处接线只经过编译和代码走查，没有自动用例：

- 延迟抬笔后在 `completeModelUp` 并入续写段。
- 断触等待期把续写段作为临时尾段显示。
- 切工具、页边界等直接收尾路径。

这些需要实机确认，重点是触摸快速书写时的断触接续。

## 待办

- 实机验收（`implement.md` 第 7 节）。
- 提交前：`kDebugCompletedTailVisibility` 改回 `false` 并重跑自检。
- 更新 spec 与中期总任务地图（`implement.md` 第 8 节）。

## 追加：第三轮实机后的修改

收尾方式已按实机反馈调整，详见 `round3-20261201.md`。本文件上面“与 design.md 的偏差”第 1、2 条所述的最小转弯半径与虚拟续写已不再存在。最新自检：`--draw3-pen-taper-test` 620983 条断言 0 失败。

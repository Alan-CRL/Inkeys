# 白板控件动画初步调查

## 源码确认

1. `WhiteboardControlsHost::Prepare` 读取 `config.UI.FrameRate` 为 30 或 60 Hz，登记 `advanceRequested`。`Accept` 在受理后取主栏及可见翻页中的最早期限，再写到控件层时钟。`RenderExternal` 的连续动画期限是本批实际开始时刻加间隔，空闲时改为实际的悬停期限或休眠。见 [Draw3.WhiteboardControlsHost.cpp:467](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.WhiteboardControlsHost.cpp#L467)、[Draw3.WhiteboardControlsHost.cpp:724](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.WhiteboardControlsHost.cpp#L724)、[Bar.RenderLoop.cpp:7624](../../../../Inkeys/Inkeys/UI/Bar/Bar.RenderLoop.cpp#L7624)。
2. `layerWait` 取上层时钟、重试与保底期限，画布空闲会等到它。活动绘制的 `waitForPacedFrame` 已允许上层在两个画布帧之间独立执行 `SubmitLayers`。只有上层严格早于画布期限才进入这个分支，同一时刻由主循环的画布轮次接手。见 [Draw3.DrawingController.cpp:24670](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp#L24670)、[Draw3.DrawingController.cpp:38812](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp#L38812)。
3. 提交前准备的预算要扣画布合成／提交预留，手动合成后端还可能取更早的合成相位。控件推进前无法得知实际脏块，准入用全部候选块的耗时估算，准入后才执行 `BeginBatch` 并确定真正要光栅的块。逐块无历史的估算默认 1 ms。`BeginBatch` 和资源准备也消耗绘制线程时间，逐块估算只覆盖光栅调用。见 [Draw3.DrawingController.cpp:38303](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp#L38303)、[Draw3.TransparentPresentation.cpp:3513](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.TransparentPresentation.cpp#L3513)、[Draw3.CompositionClock.h:59](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.CompositionClock.h#L59)。
4. 普通批次在预算不足时记录顺延，不推进 UI。严格超过 50 ms 后，`PrepareOverdueLayerWork` 可在本轮提交之后越过预算绘制一个工作单元，控件的单位是整批。候选还要等下一次受理。该保底没有下一画布截止的预算检查，因此可能把开销推到下一轮落笔或画布帧之前。命中退出也有单独的立即准入语义，修复需要保留该语义。见 [Draw3.TransparentPresentation.cpp:3500](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.TransparentPresentation.cpp#L3500)、[Draw3.PresentationLayers.h:66](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.PresentationLayers.h#L66)、[Draw3.DrawingController.cpp:38516](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp#L38516)。
5. 白板优先使用 DComp，失败后按照窗口样式回退到 HWND Flip 或 Win7 Sequential。DComp 的 `SubmitLayers` 使用 visual 提交，画布和控件可以各自提交。手动后端从 `cleanCanvas` 恢复控件覆盖区并提交同一交换链，额外 UI 提交也会产生合成和提交开销。见 [Draw3.EnvironmentTarget.h:130](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.EnvironmentTarget.h#L130)、[Draw3.TransparentPresentation.cpp:3635](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.TransparentPresentation.cpp#L3635)、[Draw3.TransparentPresentation.cpp:4205](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.TransparentPresentation.cpp#L4205)。

## 优先验证的原因

- **保底才绘制。** 连续书写时，3 个候选块可能只有主栏真的需要画。用 3 块估算时，批次会被判定放不进剩余时间，即使实际工作可能放得下。如果每个动画批次都如此，就会出现超过 50 ms 才推进、下一轮才提交的节奏。这能解释报告的现象，仍需同时记录预算拒绝及实际脏块验证。
- **批次迟到后，下一帧跟着迟到。** 主栏动画从实际准入时间计算下一次到期。当整批只能随画布提交或经常错过空隙，迟到会推后续帧。对照计划期限与实际准入时间，判断是否需要为连续动画保留固定相位。
- **先做完仍然迟交。** 对照光栅结束和提交受理。若只有手动后端的提交间隔不稳，重点看相位等待、输出耗时与交换链竞争。若只有 DComp 能按目标受理，继续区分应用内受理与实际显示。

## 建议修复顺序

1. 按控件批次记录到期、准入尝试及是否保底、脏块和实际耗时、提交结果和受理时间，带上呈现后端及两套帧率。用现有慢帧和上层统计作为起点。画布另记实际墨迹提交时间和落笔延迟，计入两次画布帧之间的上层工作造成的影响。
2. 若确认预算误判，优先缩小准入估算的粒度。在有限时间内准备可复用的 UI 候选计划，用实际待更新块及测得的计划、资源和提交成本作后续准入。保留候选版本，顺延时能继续处理或在失效时取消，避免每轮反复开批。DComp 上在确有余量时走已有独立提交，手动后端优先合入下一次合适的提交。两者都要在开不可中断任务前给下一个画布期限留足预算，50 ms 仅作为诊断长时间顺延的信号，不能用来迫使当前线程挤过画布期限。
3. 若实测存在持续相位漂移，连续动画采用固定周期推进下一次绝对期限，错过的周期合并为一次最新状态，动画本身仍按实际经过的时间推进。用户输入、工具切换与悬停提示保留各自的唤醒语义。
4. 白板控件与画布使用同一个绘制线程。120/60 FPS 时，连续绘制每 8.33 ms 保留一次画布机会，活动 UI 每 16.67 ms 有一次机会。在同轮 UI 成本会跨过画布截止时，将过时的 UI 帧合并为最新状态。画布空闲时 UI 仍有独立的到期机会，UI 休眠时跳过。界面比画布快的组合使用独立期限。

## 核查方法

- 基线比较使用同一画布设置、页面、输入序列、后端与显示器。每组先测仅书写，再测相同输入同时触发主栏面板或翻页动画。覆盖 120/60、60/60 和画布 30／界面 60（实际受支持的档位为准），另测界面 30、动画末帧和空闲。
- 应用帧内统计应区分批次运行与有效提交。若需要确认实际可见帧率，补显示端采样。`RecordActiveFrame` 在帧尾等待前采样，评估画布回退时还要看墨迹提交之间的时间，不能只比较工作耗时。
- 优先复用 `--draw3-layers-test` 和 `--draw3-whiteboard-window-test` 的提交／拒收探针。需要窗口或 GPU 呈现的实测留待相应运行环境。当前记录来自工作区源码和历史合同，尚无本轮运行数据。

## 2026-12-17 并发自检

使用 ARM64 原生 MSBuild 构建 `InkeysRepo.sln` 的 Debug | ARM64，退出 0。`Inkeys.exe --draw3-whiteboard-window-test` 退出 0。采样取该自检在原生选路上完成的「持续送笔输入并展开主栏」一段，夹具包含一次故意拒绝提交以检查命中重试。原始数据在 `TestResults/whiteboard-ui-animation-pacing/window.stderr.log`。

| 指标 | 结果 |
| --- | ---: |
| 预算拒绝尝试 | 7 |
| 完成的普通／保底／退出命中光栅批次 | 24／0／0 |
| 完成但无需光栅的控件批次 | 1 |
| 已完成批次的候选块累计／实际光栅块累计 | 75／24 |
| 最长准入顺延 | 4.641 ms |
| 受理的控件版本／与画布同轮受理 | 25／7 |
| 最长控件受理间隔 | 21.958 ms |
| 画布成功提交次数／最长间隔 | 63／15.075 ms |

该场景短暂遇到预算不足，未重复依赖 50 ms 保底。75／24 说明该段实际重画的块明显少于准入前估算覆盖的块，无法据此认定七次拒绝都能安全准入。统计来自应用受理和提交回执。测试没有采集相同笔迹下的无动画对照、实际屏幕显示间隔或现场高负载场景，不能据此给出画布 120 FPS 的无回退结论。诊断只在现有测量探针开启时记录数值并汇总，现有业务调度和呈现路径继续使用原条件。

## 手动复测前置修复

白板开始绘制时已有宿主活动通知，但原先只用于熄灭点光。现由该通知请求主栏交互线程收起二级面板（绘制、形状、橡皮、主栏「更多」及相关浮层），白板翻页「更多」沿用自身关闭入口。现有粗细滑块或取色手势的接触捕获继续完成。此修复沿用已有动画和画布节拍，用于手动复测收起动画。

## 实机复现与调查范围

用户确认白板绘制属性面板在完全展开后落笔可以收起，收起时肉眼可见停顿，笔迹没有可感知的卡顿。以 UI 动画与墨迹并发的共用调度为调查范围，同时覆盖主动展开和落笔收起。既有展开样本无法确定收起停顿是否涉及保底。准备阶段先关联两种场景的准入、光栅和受理阶段，确认原因后再调整共用逻辑。

## 实机诊断构建

在 PowerShell 中以 `INKEYS_WHITEBOARD_PACING=1` 启动新版 Inkeys，保持画布调试关闭。正式日志位于程序数据目录的 `Inkeys/Logs`。在同一白板页先单独持续绘制，再分别复测绘制中展开和绘制属性展开后落笔收起。记下每组的大致时间，然后正常退出以便写出末段统计。

`[WhiteboardPacing]` 约每秒汇总活跃数据。`guarantee` 是通过保底准备且产生画面变化的批次，`withdrawal` 是走命中退出准入的批次，`deferred` 是预算未准入尝试，`ui` 是已受理的有画面变化批次，`mixed` 是其中与画布同轮受理的批次。`worstUiRevision` 对应同一汇总段最大 UI 提交间隔的候选，四个 `OffsetMs` 共享该段起点。`canvas` 统计有活动接触时的画布提交，`contactToFirstCanvasMs` 从 Draw3 的活动通知计时。统计反映应用受理，不包含 DWM 实际显示间隔。

已通过 ARM64 原生 MSBuild 的 Debug | ARM64 构建、无窗口合成时钟专项、`--ui3-input-worker-test` 与 `--draw3-diagnostic-output-test`。普通白板的现场采样留待手测。


## 第二轮实机采样

12:57:27 会话确认了保底饥饿，正在绘制的汇总段共 25 段，预算拒绝 782 次，有画面变化的保底候选 128 个。无活动画布提交的 13 段预算拒绝 1 次，保底 0 次。12:57:44 五个有画面变化的 UI 提交全部走保底，最长间隔 82.7 ms。12:58:02 的长间隔样本等 65.1 ms 才准入，准备 22.4 ms，完成到受理 3.6 ms，估算 3 块、实画 1 块。12:57:48 有一段最大 UI 间隔 137.4 ms。最长画布间隔 75.7 ms，现有日志没有同负载的无动画前基线，无法把它全部归因给 UI。原始文件为 `Build/ARM64/Debug/Inkeys/Logs/2026-12-17T12-57-27.log`，用 252、268、270、320 行复核。


## 第三轮实机采样

13:24:55 会话在 DirectComposition、画布 120 FPS、UI 60 FPS 下复现落笔后冻结。13:25:06 至 13:25:08 连续三段每段 76 次画布提交、76 次预算顺延、0 次可见 UI 受理。随后一个只重画 1 块的候选顺延 338 次，等 4509.25 ms 才开始，准备耗时 5.22 ms，UI 受理间隔 4524.69 ms。原始日志为 Build/ARM64/Debug/Inkeys/Logs/2026-12-17T13-24-55.log 的第 230 至 233 行。

补充同线程调度。画布先提交，白板有被预算挡住的工作时，每个 UI 周期最多在事后放行一个超预算准备步骤。候选完成后随下一次画布提交受理，画布空闲时可以单独受理。诊断新增 afterCanvasSteps 和 maxAfterCanvasMs，用于复测时关联放行次数、耗时和画布间隔。单块光栅不可中断，超出帧尾余量时仍会压缩下一轮画布预算，性能验收需要现场对照。

## 第四轮实测与阶段计时

14:31:54 会话中，超预算候选已可在持续书写时推进。有画布提交的 15 个报告窗口共 90 个有画面变化的 UI 批次与画布同轮受理，画布后的超预算准备步骤共 179 次，旧 50 ms 保底计数为 0。用户报告卡顿较最初有所改善。该版汇总没有接触内 UI 间隔，跨停顿的大值混有无动画间隙。[14:31:54 原始日志](../../../../Build/ARM64/Debug/Inkeys/Logs/2026-12-17T14-31-54.log)

15:24:43 会话为最新分阶段诊断版，DirectComposition、画布 120 FPS、UI 60 FPS。用户确认落笔收起仍卡一下，笔迹体感正常。日志 36 个窗口中，20 个窗口有同一次书写内相邻可见变化的 UI 受理间隔。合计 113 个间隔，分段 P95 为 40.7–67.3 ms，20 个窗口均超过 33.3 ms。定时唤醒共采到 502 次，最大偏差 0.943 ms。上述 20 个并发窗口合计 211 次，最大偏差 0.656 ms，旧 50 ms 保底为 0。唤醒只统计选择控件期限、正超时并自然返回的样本。预算重试、已到期的工作、其他期限优先和输入提前打断不等价于这组唤醒。[15:24:43 原始日志](../../../../Build/ARM64/Debug/Inkeys/Logs/2026-12-17T15-24-43.log)

| 汇总时间与证据行 | 书写内 UI 间隔 | 到期到开始 | 实际准备 | 跨准备尝试 | 就绪到受理 | 单块光栅 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| [15:24:58.439 · 232](../../../../Build/ARM64/Debug/Inkeys/Logs/2026-12-17T15-24-43.log#L232) | 67.29 ms | 15.10 ms | 17.59 ms | 16.80 ms | 5.85 ms | 7.94 ms |
| [15:25:04.477 · 250](../../../../Build/ARM64/Debug/Inkeys/Logs/2026-12-17T15-24-43.log#L250) | 67.12 ms | 11.74 ms | 9.27 ms | 20.10 ms | 9.93 ms | 3.46 ms |
| [15:25:12.513 · 278](../../../../Build/ARM64/Debug/Inkeys/Logs/2026-12-17T15-24-43.log#L278) | 58.62 ms | 1.61 ms | 22.51 ms | 22.03 ms | 2.23 ms | 16.47 ms |
| [15:25:20.541 · 309](../../../../Build/ARM64/Debug/Inkeys/Logs/2026-12-17T15-24-43.log#L309) | 66.63 ms | 10.38 ms | 26.53 ms | 17.11 ms | 4.59 ms | 16.88 ms |

前一列 UI 间隔从上一次有画面变化的 UI 受理开始，其余列以当前候选为单位。当前候选四阶段之和是到期至受理，未包含前次受理到本次到期。单块光栅和规划均包含在实际准备内。各汇总窗可能混有独立运行的 UI 与实际书写，缺少操作标签时无法把每一行精确归到展开或收起。第 309 行的 `maxUiGapMs=1053.08` 跨活动边界，接触内对应 `maxInkUiGapMs=66.6323`，故采用后者。

画布共记 752 次接触内提交、727 个接触内提交间隔和 25 个首次提交延迟。首次延迟 0.44–3.97 ms，起点是 Draw3 识别接触，终点是应用确认画布提交。第 210–212 行没有可见 UI 受理的三个窗口含 113 个画布间隔，分段 P99 为 14.8–16.3 ms。20 个有书写内 UI 样本的窗口分段 P99 最大 26.6 ms，见第 217 行。每秒分位数和不同笔迹的手测只够定向调查，整体 P95/P99 与画布无回退需同输入复测。

记录新日志时优先取 `inkUiGapSamples`、`inkUiGapP95Ms`、`maxInkUiGapMs`、`worstInkUiRevision` 及 `inkBatch*`。规划和光栅同时过长的候选查准备成本，光栅便宜却长等的候选优先查准入和已就绪受理。计时字段合同见 [UI3 / Draw3 渲染诊断规范](../../../spec/native-desktop/ui3-render-diagnostics.md#白板控件帧节拍诊断)。

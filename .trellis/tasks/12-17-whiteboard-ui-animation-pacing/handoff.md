# 白板 UI 动画与画布调度交接

更新于 2026-12-17。任务 `whiteboard-ui-animation-pacing` 处于 `in_progress`。从本页接手，按需查阅 [需求](prd.md)、[已审批方案](design.md)、[实施与验证](implement.md) 和 [实测记录](research/frame-pacing.md)。

> **2026-12-17 夜更新（优先于下文）**：根因是控件与 120 FPS 画布同线程，预算顺延把 UI 拖慢。用户最终裁定（见 prd 末尾三节「用户裁定」）：控件仍在 Draw3 线程，到期即画、不再预算顺延；性能页新增「白板呈现方式」（自动 / DirectComposition / 手动合成，重启生效）；撤回同线程调度实验。新方案见 [design.md](design.md) 与 [implement.md](implement.md)，旧方案已移到 `research/superseded-*`。下文「下一步调查」已作废。
>
> **实施进度（2026-12-17 夜，用户挂机）**：用户批准开工，空唤醒移出范围。实现委派给 Codex（实例 `codex`，模型 `ccs-xxy-codex/gpt-6.2-sol`，reasoningEffort high，T3 子任务「白板控件到期即画与白板呈现方式（实现）」）。完成后由 Claude 验收 diff 与构建，再交另一个 Codex Sol 子任务做独立审查，最后跑开窗自检。不提交，提交等用户在场签名。
>
> **验收现状（2026-12-17 夜）**：Codex 已实现，`Debug|ARM64` 构建 0 警告 0 错误，`--composition-clock-only`、`--setting-home-only`、`--setting-attention-only`、`--ui3-host-offscreen-test`、`--draw3-layers-test` 退出 0，i18n check 通过，改动源文件均为 BOM + CRLF。Claude 已核对：准入、DComp 画布轮次先交墨迹再 `SubmitWhiteboardControls`（`hasLayerWork` 即 `upperLayers.HasChanges()`，只有控件变化时也会触发，不会饿死）、三档选路与回退、桌面偏好在白板会话中仍被重置。未决两项：
> - 完整 `--no-window` 有 3 条 `TestDCompRetirement` 失败，当时另一工作树 `Inkeys-draw` 的测试进程在跑，正在复核是否为既有问题。
> - `--draw3-whiteboard-window-test` 末段报 `sentinel remained occluded`。用户挂机后屏幕已锁定（`LogonUI.exe` 在运行），属 whiteboard.md 已登记的遮挡情形，需用户解锁后重跑。
>
> **独立审查（Codex Sol High，只读）与修正**：
> - 重要 1 条，Claude 已修：DComp 控件提交被拒后需要整树重建，原实现仍在画布轮次延后控件，画布后又以「现在」为截止重试，光标预算准入失败，持续书写时重建卡住。改为整树重建时不拆分控件（`PrepareLayerWork` 的 `deferControls` 加 `!NeedsRebuild()`），`SubmitWhiteboardControls` 遇到重建直接返回 Unchanged，交回画布整批路径（与 HEAD 一致）。whiteboard.md、draw3-integration.md 已同步。
> - 次要 2 条：生成文件 `IdtI18nKeys.g.h` 多出的 BOM 已去掉，与生成器一致；白板自检未断言 DComp 提交顺序，按「测试只做必要的」未补，已向用户说明。
> - 修正后重新构建 `Debug|ARM64` 退出 0。完整 `--no-window` 多次被另一会话（`Inkeys-draw` 工作树，OpenCode 手掌橡皮任务）按名字结束测试进程而中断（退出码 -1），改用临时重命名的副本复跑。
>
> **修正后验证结果（18:04）**：
> - 完整 `--no-window` 退出 0，`TestDCompRetirement` 通过，此前 3 条失败属负载干扰。
> - `--draw3-layers-test`、`--ui3-host-offscreen-test` 退出 0。
> - `--draw3-whiteboard-window-test` 只有末段 `sentinel remained occluded` 一项失败（锁屏遮挡），之前各段全部通过，含注入提交拒收后的重试。控件并发采样：预算顺延 0、保底 0、受理 26 次，其中 1 次随画布受理（拒收后整树重建），控件最长间隔 25.1 ms，画布最长间隔 18.3 ms。日志在 `TestResults/whiteboard-ui-animation-pacing/`（已被 gitignore）。
> - 解锁后重跑 `--draw3-whiteboard-window-test` 退出 0（全部通过）。待用户：实机测「自动」「手动合成」（重启生效）两种方式下的落笔收起、书写中展开、纯书写；在场时签名提交。纯书写空唤醒的来源 Codex 未找到。

## 当前结论

用户在白板的绘制属性完全展开后落笔并持续书写，面板会自动收起，但收起仍会卡一下。相较最初已有改善，笔迹没有可感知的卡顿。问题范围覆盖书写期间的展开和收起，落笔收起是主要复现场景。书写期间连续几秒没有可见 UI 帧的回归已缓解，当前仍有约 50–67 ms 的 UI 提交间隔。最新诊断支持优先检查白板候选在准入、准备、跨帧续做及受理之间的调度。采到的等待函数唤醒偏差不到 1 ms。

在 120 FPS 画布、60 FPS UI、DirectComposition 的最新实测中，20 个有书写内 UI 间隔样本的窗口均超过 33.3 ms 的分段 P95 验收线。总计 113 个间隔，最长 67.3 ms。典型轻候选只光栅一块，耗时 3.5 ms，跨准备调用等了 20.1 ms，准备完又等了 9.9 ms 才受理。另一个候选的单块光栅耗时 16.9 ms，超过 120 FPS 的 8.33 ms 画布周期。两类样本需要分别核对。[最新实测和日志行号](research/frame-pacing.md#第四轮实测与阶段计时)

用户体感与画布统计分别记录。25 次 Draw3 接触识别到首次画布提交均小于 4 ms。无可见 UI 更新的三个窗口中画布提交间隔 P99 为 14.8–16.3 ms，有 UI 并发的窗口中最高 26.6 ms。现有汇总覆盖不同笔迹和接触时长，尚欠同输入对照，不能据此判定画布无回退或量化 UI 的影响。

## 约束与现有实现

- 白板控件与画布继续由同一 Draw3 绘制线程调度。120/60 下目标是每两个画布周期安排一次 UI 机会，先处理到期墨迹。画布提交速率、提交间隔 P95/P99 和首次落笔响应要通过同输入对照检查。UI 休眠时撤销连续期限。
- 落笔自动收起绘制、形状、橡皮属性、主栏「更多」和白板翻页「更多」。已捕获的滑块与取色手势继续交给原控件。控件像素与命中在同批受理后发布，保留旧命中退出的优先级及冻结、切换、取消、拒收重试合同。
- 白板宿主按现有 30/60 FPS 设置维护绝对期限，丢弃过期节拍，动画按实际经过时间推进，另保留悬停和加载等业务期限。Presenter 先规划脏块，再逐块按预算准备，各轮复用同一个在途候选。
- 初版在书写中取消 50 ms 强制光栅后，实机有一批顺延 338 次，约 4.5 秒未准入。当前版在墨迹成功提交后按 UI 周期最多额外放行一个超预算准备步骤，完成的超预算候选通常随下一次画布提交受理。单块光栅仍可能压缩下一轮预算，严格按画布周期对齐的 120/60 节拍仍待验证。

## 代码入口

| 路径 | 接手时检查 |
| --- | --- |
| [Draw3.DrawingController.cpp](../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp#L38550) | 画布提交后调用 `PrepareControlsAfterCanvas`；`prepareLayerSubmit`、`roundDeadline` 和 `waitForPacedFrame` 决定实际剩余时间及上层独立提交机会。 |
| [Draw3.TransparentPresentation.cpp](../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.TransparentPresentation.cpp#L3597) | `PrepareControlsAfterCanvas`、`PrepareWorkUnit`、`ControlsAwaitCanvas` 与 `submitWithCanvas`。检查规划、逐块光栅、候选完成、随画布受理分别用了哪一轮。 |
| [Draw3.CompositionClock.h](../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.CompositionClock.h#L114) | `WhiteboardWorkAfterCanvas::Take` 控制额外准备机会，`AdmitStep` 在需要时只消费一次超预算许可。 |
| [Draw3.WhiteboardControlsHost.cpp](../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.WhiteboardControlsHost.cpp#L757) | `Prepare → BeginBatch → DrawEnded → Accept/Discard`，以及受理后的连续期限和业务期限。主栏宿主经过 `Bar.RenderLoop.cpp`，翻页业务期限经过 `PageControl.cpp`。 |
| [Draw3.ContactInput.cpp](../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.ContactInput.cpp#L1575) | 画布和白板控件共用 `WaitForFrameDeadline` 与 `WaitForWake`。两者先用事件粗等，尾段用 QPC 和 `YieldProcessor`，代码为粗等预留 1.25 ms。Draw3 绘制模式请求 `timeBeginPeriod(1)`。现场日志没有采集操作系统实际计时器分辨率。 |
| [Draw3.PresentationLayers.h](../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.PresentationLayers.h#L164) | `WhiteboardPacingDiagnostics` 的候选和接触统计，输出在 Presenter 的 `ReportWhiteboardPacing`。 |

## 下一步调查

1. 先用轻候选复现，核对规划与光栅是否各自消耗了一次画布后的额外机会，以及候选已就绪后为何仍等待下一次画布提交。用 [15:25:04 样本](../../../Build/ARM64/Debug/Inkeys/Logs/2026-12-17T15-24-43.log#L250) 对照各准入分支。如果已有汇总无法定位到具体轮次，用同一候选修订关联画布轮、预算余量、`Take` 结果、光栅完成和受理。日志只支持这个方向，具体多等一轮的条件仍待证实。
2. 确认低成本候选的冗余等待后，做局部调整，验证墨迹优先、已就绪候选的受理机会、输入唤醒，以及末帧、拒收和切换。对重候选查 `PlanTileRaster` 的实际损伤、备用 surface 是否匹配及块更新耗时。单块超过周期的情况下需要减少实际工作或重新评估该轮预算。
3. 以同一设备、显示器、页面、后端和固定输入分别测试仅绘制、绘制中展开、绘制属性完全展开后落笔收起。120/60 先行，然后覆盖同频、UI 快于画布和 UI 休眠。正常负载按 UI 提交间隔 P95 ≤ 33.3 ms、无可重复明显停顿、画布指标在仅绘制的重复测量波动内验收。实机观感与应用提交回执分别记载。窗口交互由用户验证。

## 工作区与验证

- 工作区 `D:/Project/Inkeys/Repo/Inkeys`，分支 `refactoring/draw`，交接时 HEAD `628a8ce28`。调度、落笔收起、诊断、回归和 Trellis 记录都在共享工作区，含 15 个已有修改的源码及测试文件。启动独立 worktree 前先确认这些未提交改动和本地日志均可见。本次交接仅更新文档，任务仍在进行中。
- 最新诊断构建使用 Visual Studio 原生 ARM64 MSBuild 构建 `InkeysRepo.sln` 的 `Debug | ARM64`，退出 0。无窗口 `--composition-clock-only` 和 `git diff --check` 通过。完整 `--no-window` 在上一版调度构建通过，最新诊断版验证到专项。早期 `--draw3-whiteboard-window-test` 是诊断基线，未覆盖最新调度。HWND Flip／Sequential 的最新版本与真实显示统计待验证。
- 构建前按 AGENTS.md 在同一个 PowerShell invocation 规范化 Path，设置 `MSBUILDDISABLENODEREUSE=1`。完整构建给至少五分钟。用户从仓库根目录设置 `$env:INKEYS_WHITEBOARD_PACING = '1'` 后启动 `.\Build\ARM64\Debug\Inkeys.exe`，日志在 [Build/ARM64/Debug/Inkeys/Logs](../../../Build/ARM64/Debug/Inkeys/Logs)。记录操作时间，正常退出后核对日志末段。原始日志在本地构建目录。

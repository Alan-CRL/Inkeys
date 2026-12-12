# 第二轮实机：按钮 Click 偶发“变弱”（12-12）

日志：`Build/ARM64/Debug/Inkeys/Logs/2026-12-12T09-00-49.log`（Surface Slim Pen 2，Windows 11 26300）。用户反馈：基本都震了，偶尔震动变弱，怀疑波形没放完。只读调查，未改代码。Astra 独立调查见 `codex-weak-click-1212-astra.md`（用户指定 `gpt-6.3-astra`，本机 Codex 报“not configured”，改用 `gpt-6.2-astra` High default 只读）。

## 1. 日志事实

- 141 次 Click（135 首发 + 6 次进入白板补发），全部 `0x1003`、显式强度 0.5、`hr=0`；笔声明支持 Click/Press/Release/Hover/Success/Error 与 7 种书写波形，支持强度、时长、次数。
- Click 发出后本程序一定会发 Stop：保护窗口到期 `click_end expired detach=1` 约 +250 ms（125 次）；连按时下一次落笔 `click_end revoked` 最早 +94 ms（8 次）；画布书写抢占 +225/+232 ms（2 次，无 `click_end`）。
- 白板内点控件：画布绑定 Detach 的 Stop 在 Click 之前 0–1 ms（20 次），按调用顺序不截断其后的 Click。
- 从桌面进入白板：首发后 117–281 ms 补发第二次 Click（6 次），用户可能感到“进入白板更强”，相对使普通单击显弱。
- 每次首发都重新 `GetFromPointerId` + `get_SimpleHapticsController`，到期 Detach 时先 Stop 再释放。
- 日志没有记录 Click 的设备声明时长（`ISimpleHapticsControllerFeedback::get_Duration`），因此**无法从日志确认 Stop 到达时 Click 是否仍在播放**。

## 2. 微软文档要点（联网核实）

- [Pen interactions and haptic feedback](https://learn.microsoft.com/en-us/windows/uwp/ui-input/pen-haptics) / [Pen haptic feedback（WinAppSDK）](https://learn.microsoft.com/en-us/windows/apps/develop/input/pen-haptics)：分“书写反馈”（连续，笔尖接触才播）与“交互反馈”（Click/Press/Release/Hover/Success/Error 等，**立即播放，不需要接触屏幕**）。“When using any of the non-continuous Interaction waveforms, it is not necessary to make a corresponding StopFeedback call.” 交互波形会临时打断书写波形，结束后书写波形恢复。
- [Haptic pen implementation guide](https://learn.microsoft.com/en-us/windows-hardware/design/component-guidelines/haptic-pen-implementation-guide)：离散波形收到后立即播放、播完回到原状态；**Stop 停止正在播放的波形**（含离散）；离散波形时长由设备 Duration List 声明（样例最长 50 ms）。
- [InputHapticsManager](https://learn.microsoft.com/en-us/windows/apps/develop/input/haptics)（系统级，路由到当前线程最近的输入设备，需 SDK 10.0.28000.1721+）：本机日志 `input_manager_api=false`，不可用；且它最终仍是同一类交互波形，不是另一种机制。

结论：用户记得的“专门给按钮点击、不需要接触屏幕的震动”就是交互波形 Click（也可选 Press/Release），**当前已经在用**。真正与文档不符的是：Click 之后程序总会补一个 Stop，而文档说离散交互波形不需要 Stop，且 Stop 会停掉仍在播放的波形。

## 3. 两个候选原因

1. **Stop 截断**：若该笔 Click 声明时长 + 蓝牙下发延迟 ≥ Stop 间隔（最短 94 ms，多为 250 ms），Click 会被截短。需要 Duration 诊断确认。
2. **强度对比**：按钮固定 0.5 强度，而书写波形与系统用的是设置里的强度；进入白板又会震两次。“变弱”也可能是相对感受。

## 4. 建议方案（待用户确认，未实施）

- **S1 诊断**：缓存反馈列表时记录各波形 `Duration`（ms），日志一行即可。
- **S2 最小修正**：后端 `DetachPointer()` 只在确有连续波形配置（`continuousFeedbackStarted`）时才 `StopFeedback()`，否则只清引用。到期、撤销、下一次 Click 前的解绑都不再给已发出的 Click 补 Stop；悬停预设与书写波形的停止语义不变（它们走 `Stop()` 或会令 `continuousFeedbackStarted=true`）。录制后端只记 Detach 调用，轨迹基线预计不变，需跑 `--draw3-haptic-trace-test` 确认。Astra 提醒：`continuousFeedbackStarted` 在 Stop 失败时也会清零，不能证明设备已停——属可接受的边缘。
- **S3 可选（另裁定）**：按钮 Click 改用系统强度（不传显式 0.5），或改用 Press；进入白板的补发保留与否。按用户 12-12 早先裁定，强弱调整在“都震”确认之后再做。

## 5. 实施记录（12-12，用户确认 S1+S2，未提交）

只改 `Draw3.HapticFeedback.cpp`（BOM+CRLF 保持；仲裁器 .inl 未动，G0 冻结不受影响）：

- S2：`DetachPointer()` 改为 `if (continuousFeedbackStarted || continuousStopFailed) StopFeedback();`，随后清 `continuousStopFailed` 再释放 controller。新增 `continuousStopFailed`：`StopFeedback()` 在“停前有连续配置（或上次停失败）且本次指针 Stop 返回失败”时置位，保证解绑仍重试一次（Sol r1 重要 1/3）；Shutdown 清零。InputHapticsManager 路径不跟踪（生产禁用回退）。
- S1：诊断开启时，缓存反馈列表的日志行追加 ` durations_ms=0xWWWW:毫秒 …`（`get_Duration`，100 ns 单位换算）。
- 验证：Solution Debug|ARM64 构建 0 错误；`--draw3-haptic-trace-test` 122/123 PASS，W12d 仅段号偏移（与 Sol 审查并发跑、负载导致），单跑 5/5 PASS；`InkeysHeadlessTests --no-window` 0 失败。Sol 6.2 High default 只读审查两轮：r1 无阻塞、2 条重要已采纳；r2 判 fixed，提出的低严重度状态清理已改。报告 `codex-weak-click-1212-s2-review-r1.md`、`-r2.md`。
- 实机要看：`event=backend pointer controller … durations_ms=` 中 `0x1003` 的时长；Click 后不应再出现 `click_end … detach=1` 紧跟的 `send kind=stop`（除非之前有连续波形）；按钮是否仍偶发变弱。

## 6. 第三轮实机与后续修改（12-12 午）

日志 `2026-12-12T11-29-02.log`：用户称震动完全正常（含强度），进入白板震两次。`durations_ms` 显示 Click 45 ms、Press/Release 60 ms、Hover 35 ms、Success 145 ms、Error 185 ms，连续波形约 2 s；`send kind=stop` 16 次、`click_end` 63 次（S2 生效）；`click_replay` 8 次（延迟 125–500 ms）。S3 不再需要。

用户裁定：① 取消进入白板补发；② 主按钮拖动与粗细滑块拖动改为抬笔即震（点击、拖动都震）。实施（未提交）：

- 取消补发：删除 12-11 的补发与“切换期间保持归属”整套——仲裁器常量、`transitionHold_`/`committedOpaque_`、`TrackEnvironment`/`HeldByTransition`/`MaybeReplayClick`、`UiClick` 补发字段、环境接口四个方法；DC 适配器对应 override 与 `environmentPending` 参数（`RearmPointer` 直接取场景主窗口）；`TransparentPresentation::EnvironmentHandoff()`（回到 HEAD）；`ITraceSink::EnvironmentForTest`；轨迹场景 W11a–f 与基线（基线移至 `%LOCALAPPDATA%\Temp\inkeys-codex\haptics-weak\removed-baselines\`）。e2b 门禁 G7 重冻（只变块 0、2），`e2b_gates.py` SHA 已更新。
- 主按钮：`BarSeekResult.released`（真实抬起、未取消、直接移动未失败），可拖布局 `allowClick || released` 即通知；不可拖布局（含白板固定底栏）仍按下即震。
- 粗细滑块 / 预览 / FineDial 浮窗：真实抬起即通知，去掉 `!gestureDragged`；判定在分支前取（`releaseActivation`），修正 Slider 浮窗轻点进 FineDial 原本漏震（Sol r3 重要 4）。FineDial 拨盘本身与 Drag Zone 不震；长按锁定后抬笔由同接触去重吸收。拖动超过 5 s（`ContactLifetimeMs`）抬笔不震。
- 规范 `pen-haptics.md` 主栏显式点与“拖动不激活”两条已同步；实机清单新增第四轮 Q1–Q4。
- 验证：构建 0 错误；轨迹 117/117；headless 0 失败；`--ui3-input-worker-test` PASS；e2b 门禁 PASS。Sol r3（无阻塞，1 重要已采纳）报告 `codex-weak-click-1212-r3.md`，r4 复核见 `codex-weak-click-1212-r4.md`。
- 未改（记录）：`Seek` 在等待窗口移动交接时被取消，会以默认 `allowClick=true` 返回并可能触发折叠与震动——r3 前已存在。

## 7. 追加裁定（12-12 午后，未提交）

用户：切换进入轮盘（FineDial）时震一次、转拨盘不震；激光笔加书写波形（先说 GalaxyPen，随即更正为 InkContinuous），各工具回退统一 InkContinuous；形状编辑模式下拖动画布控制点也要有书写波形。实施：

- FineDial：`ActivateFineDialDrag` 在原视图非 FineDial 时末尾 `NotifyActivation()`（停留切入、Drag Zone 过 slop、Slider 浮窗轻点）。
- 激光：`ContinuousAllowed` 删 laser 参数、DC 门禁去 Laser 实参（e2b G4 显式豁免）、`hapticEligible` 不再排除 Laser；波形走默认 Pen→InkContinuous（未新增枚举）。轨迹 S07b/S35a/S35b/W4a 重录（激光预设与书写 Ink；书写中 Click 被门禁拦下，抬笔后播放——与笔一致）。
- 形状编辑拖动：`ShapeEditorLayer` Pen Down 命中非按钮的 handle/body 时记 `penCanvasDrag_`；DC 路由 Claimed 后登记 `shapeHapticDrag{id, cursor}`，适配器 `ShapeDragCursor()`；仲裁器 `ServiceShapeDrag` 在已绑定同笔、门禁开、非保护期、无书写时 `TickStroke(Ink)`，结束只停同一绑定（cursor + 绑定代际，Sol r5 重要 1）并登记屏蔽以便回画布恢复预设。选择模式下门禁关闭不震（预期）。
- 验证：构建 0 错误；轨迹 117/117；headless 0 失败；ui3-input-worker、shape-editor-native-input PASS；e2b 门禁 PASS（G7 重冻）。Sol r5（无阻塞）/ r6 复核：`codex-weak-click-1212-r5.md`、`-r6.md`。形状拖动无轨迹覆盖，靠实机（清单 Q5–Q8）。

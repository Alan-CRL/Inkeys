# 白板控件到期即画与白板呈现方式

旧方案（同线程预算调度、分步候选、画布后放行）见 [research/superseded-design-v1-same-thread-budget.md](research/superseded-design-v1-same-thread-budget.md)，已作废。依据见 prd 中的三节「用户裁定」，调查见 [research/architecture-decoupling.md](research/architecture-decoupling.md)。

## 1. 控件到期即画

**范围。** 只改白板目标上的 Controls 层。形状编辑层与光标层保持现状（用户裁定），桌面不受影响。

**基线。** 从 HEAD 的调度出发，先撤回本任务的调度实验，见第 3 节。

**唤醒规则不变。**
- 交互和内容变化立即唤醒。
- 连续动画按界面 30/60 FPS 推进。动画按真实经过的时间求值，期限沿绝对节拍递增（保留现有改动）。
- 没有唤醒时不进入 UI 计算，与桌面一致。

**准入改为无条件。** 控件批次在 `PrepareWorkUnit` 里像 `withdrawingHit` 一样直接准入：不估算预算、不顺延，也不再经过 50 ms 保底。到期且有推进需求时，一次完成规划、光栅和受理，候选不跨轮。`AdmitLayerBatch` 与 `LayerWorkBudget` 仍服务形状编辑层和光标层。

**同一轮的先后（先交墨迹）。**
- **DComp。** 这一轮画布到期时，`prepareLayerSubmit` 在 `Present1` 之前不准备控件，控件标为本轮延后，画布这次 `Commit` 不带控件。画布 `Present1` 与本轮提交、同步完成后，再准备控件，接着调用 `SubmitLayers()` 单独提交 Controls 层；DComp 各层可以分别提交。这样落笔收起期间，墨迹上屏不会等 UI 的规划与光栅。
- **手动合成。** 控件仍在呈现前准备，与画布合成为一次提交。原因是额外呈现一次的代价高于延后控件：HWND flip 会轮换缓冲并追补累计损伤，可能阻塞到垂直同步。代价是这一轮墨迹会晚 UI 的耗时。

**画布不到期时。** 包括 UI 帧率高于画布、画布空闲两种情况，沿用现有「仅上层」轮次：按控件期限 `prepareLayerSubmit` 加 `SubmitLayers`，这里同样无条件准入。

**不变的合同。**
- 命中与像素在同批受理后发布。
- 旧命中退出（`withdrawingHit`）、拒收重试与 carry、冻结、隐藏、换窗、设备重建，均按现有路径。
- 落笔自动收起、已捕获的滑块与取色手势行为保持不变。

**代价。** 用户已接受：UI 动画期间（主要是落笔后自动收起的约 0.2–0.3 秒），带 UI 的画布帧会变长。

## 2. 白板呈现方式（性能页 › 底层设置）

**配置。** 新增 `Experimental.Inkeys3.Draw3.WhiteboardPresentationMode`（`IdtAtomic<int>`），0/1/2 = 自动 / DirectComposition / 手动合成，越界按 0 处理，重启生效。缺键时取 0，不做迁移。

**选路。** Draw3 启动时读取一次，与 `InitialWhiteboardRoute()` 一同确定，之后不热切换。

| 选项 | Win8+ | Win7 |
| --- | --- | --- |
| 自动（推荐） | 现有选路：探测 DComp，可用时带 `WS_EX_NOREDIRECTIONBITMAP` 建窗走 DComp；失败换普通窗口走 HWND flip | Sequential |
| DirectComposition | 与自动相同；失败回退时在「画布初始化信息」显示回退警告（主动指定后端失败才提示，沿用现有规则） | Sequential，设置行显示不支持警告 |
| 手动合成 | 普通窗口，不建 DComp 设备，置位 `forceWhiteboardSequential`，走 Win7 同款 Sequential 链与 `cleanCanvas` 手动合成；Sequential 失败再试 HWND flip | Sequential |

- 「手动合成」即用户所说的「传统叠加」，改用这个名字是为了直接说明由程序自己合成各层。
- `CreateWhiteboardRoute` 现在对 Sequential 失败直接返回 `Unavailable`。改为 Win8+ 上 Sequential 失败时再试 HWND flip，Win7 不变。
- 运行期 DComp 故障换窗（`whiteboardRebuilt → HwndFlip`）不受此选项影响。

**设置页。**
- 在 `##draw3-presentation` 之后新增 `##draw3-whiteboard-presentation` 组合框，带重启提示 i，选项「自动（推荐）」「DirectComposition」「手动合成」。
- 只在 Win7 选 DirectComposition 时显示黄色 `Design::Notice`：「当前 Windows 7 系统不支持 DirectComposition，将自动回退至手动合成。」
- 现有的 `PresentationMode.DcompUnsupported` 写的是「回退至 UpdateLayeredWindow」，不能复用。

**i18n。** 20 种语言新增 `SettingsUI.Performance.WhiteboardPresentationMode.{N, Manual, DcompUnsupported}`。「自动」复用 `PresentationMode.Automatic`，再拼 `RecommendedSuffix`。用 `i18n.ps1`（pwsh）重新生成键头。

**规范。**
- 更新 `settings-performance-and-drawing.md` 的配置表与性能页布局。
- 更新 `whiteboard.md` 的选路表与 3.7 节回退说明。
- 更新 `ui3-render-diagnostics.md` 的白板节拍字段。

## 3. 撤回调度实验（工作区）

撤回：
- `Draw3.CompositionClock.h` 的 `WhiteboardWorkAfterCanvas`；
- `Draw3.TransparentPresentation.{cpp,cppm}` 的分步候选（`controlsStartedMs`、`dirtyControls`、`nextControlTile`、`controlsPlanCost`）、`PrepareControlsAfterCanvas`、`ControlsAwaitCanvas`、`HasPlannedControlsWork`、`submitWithCanvas`、`protectCanvas`/`betweenCanvasFrames`/`stepAfterCanvas` 参数；
- `Draw3.DrawingController.cpp` 的相应接线；
- `draw3_composition_clock_tests.cpp` 中对应的用例。

保留：
- **落笔自动收起**：`Bar.Interaction.cpp` 的 `NotifyCanvasContactStarted`、`Bar.Main.cppm` 接口、宿主 `CanvasContactStarted` 接线。
- **按真实间隔推进动画与期限拆分**：`useActualAnimationElapsed`、`HostedBarWake`、`BusinessDeadline`、宿主的绝对期限。
- **`WhiteboardPacing` 诊断**：删去 `afterCanvasSteps`、`maxAfterCanvasMs` 等实验字段，保留到期、准入、规划、光栅、受理、画布提交与接触内统计，用于前后对照。

## 4. 纯书写时的空唤醒（移出本次范围）

用户裁定（见 prd「用户裁定：开工」）：这一项作为附带调查，留待以后统一解决；本次不加计数，也不改代码，知道原因时顺带报告即可。以下为已有调查记录。

15:24:43 会话中，纯书写、UI 无动画的窗口每秒有 2–3 次控件规划，0 次光栅，次数与落笔接近。已排除以下来源：
- 翻页 `unsaved`/`generation`；
- `RefreshSceneFacts`（值变化才唤醒）；
- 收起通知（无面板时不发布）；
- 画布上的悬停（不送主栏）；
- `DismissPageMenu`（无菜单时不动）。

实现时在 `WhiteboardPacing` 里记录触发 `Prepare` 的原因（宿主 dirty、页面事实、翻页修订、主栏 `ExternalNextDue == min`、时钟到期），以确定来源。若确属无画面变化的空唤醒，在来源处消除，并告知用户改动点。按第 1 节的顺序，它不会推迟墨迹上屏，但会占用下一帧的时间。

## 5. 风险与回退

- 控件准入无条件后，UI 高频交互与书写重叠时（不常见）画布会更卡。若实测不可接受，可以只对连续动画恢复一个简单上限，例如每画布帧最多一个控件批次。
- DComp 上画布与控件分开提交，两者可能落在不同的 DWM 帧。控件本就是独立层，命中只看已受理版本，不影响正确性。
- 每个阶段可以单独回退：第 3 节撤回实验、第 1 节准入、第 2 节选项，三者互不依赖。

## 6. 手动合成：M0 量化与 M1 局部输出损伤（2026-12-17 晚追加）

依据见 [research/cursor-issues.md](research/cursor-issues.md)「手动合成现状与方案」，用户裁定见 prd「用户裁定：M0 + M1」。M2 与光标策略（问题 2、3）不在本轮。

**M1 输出损伤按块内局部损伤。**
- 现状：`LayerTable::AddChangedBounds`（`Draw3.PresentationLayers.h`）对每个变化的块加入整块新旧外框（`LayerDisplayBounds`）。
- 改为：块与已提交版本相比位置不变、容量不变、可见性不变、调试框设置不变，且本次是局部重画（`partial` 为真、`damage` 非空，与 DComp 局部光栅所用为同一份损伤）时，只把 `damage` 平移到块的屏幕原点后加入输出损伤。
- 其余情况仍用整块新旧外框：新出现或撤下的块、整块重画、`RasterCarryPending`（未受理光栅补画）、拒收重试（`retry_`）、表重建、调试框开关或末帧重涂。
- 恢复底图（`cleanCanvas` → 后备缓冲）与混合（`DrawManualTiles`）已按损伤区裁剪，随之缩小。HWND flip 的双缓冲累计、ULW 的单矩形合并、`manualRetryBounds` 沿用现有逻辑。
- 适用所有手动后端：白板 Sequential、HWND flip，以及桌面 ULW、Win7Dwm 下的形状编辑层与光标层。DComp 路径不受影响。
- 正确性前提：块纹理在损伤区外的像素与已提交版本相同。手动块的局部光栅（`PaintManualTile` + 光栅历史）与 DComp 共用同一份块内损伤，备用纹理的历史链须已覆盖；若某块的纹理是新建或从历史不完整的备用槽整块重画，该块按整块处理。

**M0 手动合成量化（仅 `INKEYS_WHITEBOARD_PACING=1` 时采集，复用 `[WhiteboardPacing]` 每秒汇总）。**
- 每秒记录：手动提交次数，以及其中「只有光标块变化」与「含控件块变化」的次数；输出损伤面积的总和与最大值（像素）；恢复底图加混合的耗时（总和与最大）；`Present1` 耗时（总和与最大）。
- 诊断关闭时不计时、不分配，不改变任何调度或提交行为。

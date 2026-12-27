# 锁屏后 PPT→白板切换卡 T2 诊断与修复

## Goal

解锁后从 PPT 放映切白板，白板窗口丢失、不自动恢复、也不报错（事务卡 T2 约 83 s 直到退出）。先补切换链路的诊断日志并请用户复现，定位根因后再修复。

## 来源

- 震动任务 E 第一轮实机（12-11）C 项：`archive/2026-12/12-10-haptic-e-arbiter-refactor/research/realdevice-1211-fixes.md` C 节、`codex-realdevice-1211-review.md` C 节。
- 原始日志 `Build/ARM64/Debug/Inkeys/Logs/2026-12-11T21-22-42.log`。

## 已知事实（来自现有日志）

- 21:23:35 白板→桌面（tx=32）正常；21:24:15 解锁后 desktop→ppt（tx=0）正常。
- 21:24:35.546 tx=37 创建白板窗口 `0x1a51266`；35.633 新窗口首帧呈现成功，画布场景到达 whiteboard（viewportRevision 40）。
- 35.773 第二次点击白板键（触觉 `click_end reason=revoked`），35.779 画布场景被改回 PPT（workspace=2，viewportRevision 41，`navigation-stop reason=leave-workspace`），此时 tx=37 仍在 T2。
- 此后无任何窗口事务日志；21:25:58 退出时才记录 `tx=37 phase=T2 confirm=failed elapsedMs=83047 result=safeFailure`。
- 现有日志全部日志库里只有这一次 ppt→whiteboard 切换，没有正常对照。

## 代码阅读得到的假设（待日志证实）

- `Draw3.Host.cpp` T2（`PrepareHiddenFrame`）正向分支在场景不匹配时只 `break` 等待（`if (!matchingScene) break;`），既不作废重来也不超时；ConfirmFrame/WaitShown 等阶段则会 Invalidate。场景被外部改回 PPT 后，T2 永远等不到匹配帧，事务不失败，窗口层既不回滚也不弹“切换未完成”。
- 尚不清楚：第二次点击经哪条路径、在白板进入未完成时把产品工作区发布回 Presentation；锁屏是否真有关系（也可能只是首帧变慢放大了双击窗口）。

## 诊断日志（12-12 已加，未提交）

- `IdtState.cpp`，`Module::State` Info，前缀 `[WorkspaceTrace]`，每行带当时的 handoff（rev/desired/committed/pending/failed/minimized）与白板 phase：
  - `whiteboard-active`：主栏白板键等调用 `RequestWhiteboardActive`（value=1 进入、0 退出）；
  - `request`：工作区请求实际改变（新 rev）；
  - `scene-publish`：工具/场景记忆实际切换（`SwitchWorkspaceStateMode` changed）；
  - `ppt-target-attempt`：切换未结束（pending）时 PPT 轮询尝试直接发布/清除目标，同一 rev 只记一次；
  - `switch-begin` / `switch-superseded`（事务未结束就被新请求取代，记一次）/ `switch-committed` / `switch-failed`。
- `Draw3.Host.cpp`，`[Draw3Diag][environment-step]`：事务每次换步（含作废重入）Debug 一行；同一步停留 ≥2 s 起每 5 s Warn 一行（`event=stalled`）。字段含 tx/seq/step/rollback/from/to/stepMs/totalMs、帧的 workspace/tx/window/viewport/content、`match={workspace,auxiliary,presentation,sceneReady}`、frameResult、frameKeyed、hiddenMatches、presenter/scene 安装与候选失败。`matchingScene` 拆成四个局部量只为记录，合取结果不变。

## 代码阅读补充（待日志证实）

- 第二次点击 → `RequestWhiteboardActive(false)`，handoff desired 改回 PPT、phase 变 Exiting，`PptSceneWorkspaceEpoch()` 因此非零；但协调线程仍在等旧的进入事务（`whiteboardSwitch.Tick()` Pending），新请求不会开始。
- 与此同时 PPT 轮询的 `SyncPrimaryWorkspaceStateMode` / `PublishPrimaryPresentationTarget` 认为可以发布：因白板从未提交（committed 仍是 PPT），走的是直接发布分支而非“返回 PPT 暂存页”分支，于是 bridge 工作区被改回 Presentation，Draw3 T2 的 `matchWorkspace` 永远为假。

## 第一次带诊断日志复现（`2026-12-12T20-47-20.log`）

- 共 30 多次桌面/PPT↔白板切换，全部在 109–437 ms 内提交，无 `switch-superseded`、无 `event=stalled`、无双击重叠。
- 20:49:38.906 PPT→白板（tx=125）提交；20:49:39.3–20:49:57.8 无日志（推测锁屏）；20:49:59.8 起白板控件与画布接收输入（`env=whiteboard`，20:50:00–01 落笔并保存）；20:50:06 用户退出白板回 PPT（tx=126，437 ms 提交）；20:50:20 手动窗口快照（env=ppt，无异常）；20:50:27 退出。
- 用户描述（12-12）：解锁后仍在白板窗口；屏幕笔书写有震动但不出墨，主栏按钮点了没反应；按 Win 键后用鼠标点一下主栏，全部恢复。
- 对照日志：解锁后 20:49:59.8 主栏点击被白板控件认领并执行（`Panel target: id=More open=true`），20:50:00–01 两笔进入 `route=stroke env=whiteboard` 并已保存（`page-save ... success=1`）；DComp 等待计数正常（`acquired=64 timeouts=0`）。即**输入与逻辑都在工作，只是白板窗口（DComp 视觉树 + FLIP_SEQUENTIAL 交换链）的画面没有更新到屏幕**。“按 Win 键”会强制 DWM 重新合成，符合“显示停在旧帧”的推测（例如解锁后全屏窗口的独立翻转/覆盖平面未恢复，或 Present 一直返回 OCCLUDED）。
- 12-11 那次可能是同一根因：解锁后点白板键看不到变化，于是 150 ms 内再点一次，才撞上 T2 卡死。
- 结论：这次现象不是 12-11 的“双击撞上 T2”卡死，切换事务本身全程正常；“窗口丢失约 10 s 后自愈”在现有日志里没有对应的事务或窗口命令失败，需用户描述看到的画面再定向补日志（锁屏/解锁会话通知、白板窗口可见/前台/Z 序变化）。

## 第二轮诊断日志（12-12 已加，未提交）

- `Draw3.TransparentPresentation.cpp`（交换链 Present 路径，绘制线程，非阻塞写）：
  - `[Draw3Diag][present-result]`：Present1 原始结果变化时 Info 一行（如 S_OK↔`0x087A0001` OCCLUDED），带 hwnd、模式、是否白板；
  - `[Draw3Diag][present-stats]`：每秒最多采样一次 `GetFrameStatistics`/`GetLastPresentCount`，读取结果变化或“已提交−已上屏”差距进入（≥10，`event=lagging`）/离开（<3，`event=recovered`）积压时 Info 一行，带 submitted/displayed/presentRefresh/syncRefresh。
- `Display.cpp`（DisplayObserver 消息窗口，overlay owner 线程）：
  - `[SessionTrace] event=lock|unlock|…`：WTS 会话通知，各记前台窗口与主屏中心顶层窗口（类名、pid、是否本进程、可见、最小化、置顶、DWM cloaked；不读标题）；
  - 解锁后 1 s、5 s `event=after-unlock` 再探测一次；解锁后 60 s 内 `event=foreground-changed` 记每次前台切换。
- 预期判读：若解锁后白板 `present-stats` 出现 lagging 且按 Win 后 recovered → DWM 未消费交换链帧；若 present-result 为 OCCLUDED → 系统认为窗口被遮挡；若前台/中心窗口不是白板或白板 cloaked → 层级/前台问题。

## 第二轮复现结论（`2026-12-12T23-26-38.log`）

- 显示链路正常：三次锁屏/解锁中，锁屏时白板 Present 返回 OCCLUDED（`0x087A0001`），解锁后约 1 s 内恢复 S_OK；`present-stats` 未出现 lagging（submitted 与 displayed 差 2）；解锁后前台与主屏中心窗口都是白板窗口，未 cloaked。
- 用户实测确认：笔在悬停（air）范围内跨越锁屏/解锁时，解锁后笔光标不显示、书写有震动预设但不出墨；笔离开感应范围再回来即全部恢复。判断为系统/驱动在锁屏期间的笔悬停状态未刷新，非 Inkeys 窗口或切换事务问题。
- 12-11 的 T2 卡死与此相关但独立：用户在“看起来没反应”时连点白板键，撞上进入未完成时 PPT 轮询直接发布 Presentation、T2 正向分支无限等待的缺陷（见“代码阅读补充”）。该缺陷是 Inkeys 自身问题，待用户决定是否在本任务修复。

## 修复方案（12-13 用户确认 A+B，已实施，未提交）

两轮诊断日志已全部撤销（`git restore` 四个文件，工作区只剩本任务目录）。

- **A 根因修复（`IdtState.cpp`）**：StateMonitoring 开始“进入白板”事务（`whiteboardSwitch.Begin` 且目标为白板）时置一个原子标志，事务结束（`whiteboardOperation.reset()`）时清除。`PptSceneWorkspaceEpoch()` 在标志为真时返回 0，与 phase=Entering 时的现有语义一致：进入事务未结束前，即使第二次点击已把意图改回 PPT，PPT 轮询也不得直接发布场景/目标或切换工具。进入事务完成后：提交成功则 committed=白板，PPT 轮询走既有“返回 PPT 暂存页”分支，协调线程随即开始退出事务回到 PPT（表现为白板闪现后退回）；进入失败则 committed 仍为 PPT，按普通路径处理新请求。
- **B 兜底（`Draw3.Host.cpp`）**：T2 正向分支在场景已安装后，若帧工作区持续 ≥3 s 与目标不一致（外部改写，不会自行恢复），以失败完成该步进入回滚，并写一条 Warn。新请求已取代时回滚后无提示、直接处理新请求；未被取代时走既有“切换未完成”通知。只针对工作区不一致，不影响 sceneReady/加载慢等正常等待。
- 实施：A 新增 `whiteboardEnteringInFlight`，在 `whiteboardSwitch.Begin` 前置位（Begin 失败即清除），事务结束写回 committed 后清除，`PptSceneWorkspaceEpoch()` 置位时返回 0；B 新增 `sceneMismatchSince`，超时写 `[Draw3Diag][environment] … phase=T2 reason=scene-workspace-overwritten` 后 `Complete(step,false)`。
- 验证：Debug|ARM64 解决方案构建通过（只有原有 hashlib 警告）；未跑会弹窗的白板自检；12-13 实机（`2026-12-13T09-21-15.log`）：PPT 放映中反复快速切换，共 50 次切换（ppt↔whiteboard 各 24 次、desktop↔ppt 各 1 次）全部 committed，最长 421 ms，无 `scene-workspace-overwritten`、无失败提示或错误；用户反馈基本没有问题。注意：本次进入白板约 94–140 ms，最快两次点击间隔 201 ms，没有点击落在进入事务进行期间，A 的竞态路径本身未被实机触发（只证明无回归）。
- 12-13 第二次实机（`2026-12-13T09-25-55.log`）：26 次切换全部 committed，最长 390 ms，无 `scene-workspace-overwritten`、无错误；**有 4 次第二次点击落在进入白板期间**（tx=21/25/33/45，进入约 236–265 ms，点击落在第 161–180 ms）。以 tx=21 为例：进入期间画布场景保持白板（未像 12-11 那样被改回 PPT），35.438 进入提交，紧接着 tx=22 退回 PPT 于 35.596 完成，符合 A 的预期，竞态路径实机验证通过。
- 规范：`canvas-freeze-boundaries.md` Signatures 补充进入事务期间 `PptSceneWorkspaceEpoch()` 返回 0 与 T2 兜底的约定。

## 复现步骤

1. 日志等级保持“调试”（Debug 级才有 `environment-step` 换步行；`[WorkspaceTrace]` 与 stalled 在 Info/Warn 级也会写）。
2. 不锁屏：PPT 放映中快速双击白板键（两次间隔约 0.1–0.3 s），观察是否卡住；重复几次。
3. 锁屏解锁后：PPT 放映中点白板键，若未立即进入再点一次。
3a. 第二轮：PPT 放映中先进入白板，锁屏再解锁；画面不更新时先用笔写几笔、点几下主栏（约 5 s），再按 Win 键并点主栏恢复。
4. 卡住时等 10 s 以上再退出，发日志文件。

## Requirements

1. 第一步只加诊断日志，全部走 Log 通道（不得建控制台或写 stdout），不改行为。
2. 日志须能回答：
   - 每次工作区请求的来源、目标、修订号，以及当时窗口层/Draw3 事务的 pending 状态，被合并、拒绝还是接受；
   - 产品 bridge 工作区与 PPT 目标的每次发布（调用方、前后工作区、是否被 guard 拒绝）；
   - Draw3 环境事务每次阶段切换（tx、sequence、phase、耗时）与 `matchingScene` 各组成项（frame.workspace 与目标、auxiliary、presentation 身份、sceneReady）、`frameResult` 变化；
   - 某阶段等待超过阈值（如 2 s）时的限频告警，带上述状态。
3. 日志量受控：只在状态变化或限频时输出，不逐帧刷屏。
4. 根因定位后另行确定修复方案，修复遵循“窗口出现即可 + 置顶兜底”方向，不新增层级校验。

## Acceptance Criteria

- [x] 诊断日志落地，Debug|ARM64 解决方案构建通过。
- [x] 用户按复现步骤测试，日志能定位第二次点击把场景改回 PPT 的路径与 T2 不结束的原因（并查明解锁后“不出墨”是笔悬停跨锁屏的系统报点问题）。
- [x] 根因与修复方案经用户确认后实施，复现步骤下不再卡住；卡住时至少能失败回滚或报错（第二次实机竞态窗口命中 4 次均正常，见上）。
- [x] 诊断日志按用户裁定全部撤销。

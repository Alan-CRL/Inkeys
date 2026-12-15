# 多屏 9 · P9 每屏定格报告（2026-12-15）

## 1. 开工核对与最小验证

- 探针：`%TEMP%\inkeys-codex\mm\p9\magprobe.cpp`，独立 exe，不进仓库，以 PMv1 运行。
  - 同一进程建两组 `MagnifierHost/WC_MAGNIFIER`，沿用产品约定：宿主比屏幕少 1 像素高，源矩形为 `{L, T, R-1, B-1}`。
  - 步骤：
    1. 基线截图；
    2. 两组控件定格（alpha 255）；
    3. 在其后显示品红遮挡窗，截图应仍等于基线；
    4. 两组控件重新渲染，截图应变为品红；
    5. 撤下宿主，截图应为品红。
- 运行前后检查 `LogonUI`，均未锁屏。
- 结果：**PASS**。

  | 半区 | frozenDiff | coveredDiff | coveredMagenta | refreshedMagenta | revealedMagenta |
  |---|---|---|---|---|---|
  | 左 | 0.0000 | 0.0009 | 0.0009 | 1.0000 | 1.0000 |
  | 右 | 0.0000 | 0.0061 | 0.0009 | 0.9662 | 0.9676 |

  coveredMagenta 0.0009 正好是宿主少盖的底边 1 行。
- 结论：同进程两个放大镜控件可以同时工作，并各自定格、各自刷新。采用方案 A。
- **局限**：核对时本机只有一块屏处于活动状态（`SM_CMONITORS=1`，WMI 也只有一台），规则不允许改显示设置。
  - 探针因此把这一块屏左右各一半分给两个控件，只验证了“同进程多控件”这一核心前提。
  - 两块物理屏（含不同 DPI）的对齐尚未实测，留待接上副屏后补验。

## 2. 设计（方案 A：每屏一组宿主）

- **宿主组**
  - 每个副屏画布窗口对附带一组放大镜：`SecondaryCanvasRecord::magnifierHost/magnifierChild`。
  - 与画布对同建、同移、同销毁，规格照抄主放大镜（类、样式），只换几何与创建回调。
  - 宿主以主 `MagnifierHost` 为 owner，控件是宿主的子窗口；宿主覆盖该屏、比屏幕少 1 像素高。
  - 仅当主放大镜存在（Magnification 可用）时才建。
  - 建窗失败只记日志并留空：该屏画布照常工作，但定格事务会因宿主组不完整整体拒绝。
- **Z 序**
  - 每次放置时把副屏宿主排在主 `DrawpadPresentation` 之下、主放大镜之上，因而位于该屏画布对之下、其他应用之上。
  - 这与主屏 `Mag -> 画布对` 的关系一致；每次成功抬根后都会重排。
- **源矩形**：每个成员都按自身宿主矩形取 `{L, T, R-1, B-1}`，与原写法一致；副屏宿主矩形取不到时该步失败。
- **排除列表**：在原 9 个角色之外，加入全部副屏画布对与全部副屏放大镜宿主。
- **事务**
  - `Freeze.MagnifierCoordinator.h` 新增 `GroupOperations<Member, GroupCurrent>`，与原 `ExecutePresent` 配合。
  - 每一步依次作用于全部成员，任一成员失败即整步失败，由 `ExecutePresent` 撤下全部成员。
  - 撤下不短路：某个成员撤下失败，其余成员仍会撤下。
  - `GroupCurrent` 核对宿主组（拓扑与各屏句柄）自事务开始后未变，变了就按 `InvalidTarget` 撤回，并撤销本次定格。
  - 开关关闭或单屏时，宿主组只有主放大镜，行为与原来一致。
- **显隐**：副屏放大镜经 `Service::SetSecondaryMagnifierVisible` 在 owner 线程显示或隐藏宿主与控件，白板或退出期间拒绝显示。
- **拓扑变化**（保守路径）：`UpdateSecondaryCanvasPairs` 发出新的副屏期望集合前，若定格中则先 `DeactivateIfRevision` 退出定格，再增删或移屏。
  - 这与主画布移屏前退出定格一致。
  - 同一期望的失败重发不会重复退出。
  - 移屏时副屏宿主先撤下，旧帧不会出现在新位置。

## 3. 顺带修复的 P3 缺陷（窗口专项实测定位）

- `PlaceSecondaryCanvases` 原先带 `SWP_NOOWNERZORDER` 做兄弟相对放置。
- 窗口专项中，副屏用例之后对根的 `HWND_TOPMOST` 抬升只把 owned 窗口带进置顶带，根本身留在非置顶带底部。
- 由此失败 3 条：
  - `overlay root receives topmost style`
  - `root topmost refresh propagates band and owner order to every overlay`
  - `hidden root refresh raises root above competitor`
- 对照实验（临时环境变量探针，已全部撤除）：

  | 运行条件 | 这 3 条 | 副屏层级检查 |
  |---|---|---|
  | 跳过副屏用例 | 消失 | — |
  | 保留用例但不放置 | 消失 | 失败（预期） |
  | 保留用例，放置时去掉 `SWP_NOOWNERZORDER` | 消失 | 全部通过 |

- 已改为不带该标志，并在代码中写明原因。

## 4. 测试

- **编译**：以下文件按文件编译，0 个错误；警告与改动前相同，均为既有警告（hashlib、`Draw3.DiagnosticOutput.h` C4702、`IdtMain.cpp` C4244）。
  - 主工程：`Window.cppm`、`Window.cpp`、`IdtMagnification.cpp`、`IdtState.cpp`、`IdtMain.cpp`。
  - InkeysHeadlessTests：`Window.cppm`、`Window.cpp`、`window_tests.cpp`、`magnifier_coordinator_tests.cpp`。
- **构建**：headless 工程单独构建通过，未设 `SolutionDir`，exe 位于 `InkeysHeadlessTests/Build/ARM64/Debug/`。
- **`--no-window` 完整套件**：0 失败，退出码 0。其中包括新增的 `TestGroupTransaction`：
  - 宿主组全部成功才 Applied；
  - 任一成员失败时全部成员撤下；
  - 撤下不短路；
  - 拓扑变化或空组按 InvalidTarget 处理；
  - 原有定格状态测试同样通过。
- **`--window-contract-only`**：运行前后都检查了 `LogonUI`，未锁屏。
  - 新增的副屏放大镜检查全部通过：
    - 宿主 owner 与几何；
    - 控件为宿主子窗口；
    - Z 序位于主 DrawpadPresentation 与主放大镜之间；
    - 显隐入口，以及拒绝非副屏宿主；
    - 随画布对移屏；
    - 空请求时全部销毁。
  - 修复后剩 5 条失败，全部是设置窗挂入 Drawpad 后的 Z 序问题：
    - `hidden setting attach ...`
    - `visible selection setting ...`
    - `owned setting reshow ...`
    - `root refresh preserves visible owned setting ...`
    - `leave T5a keeps ...`
  - 现象：设置窗已挂到 Drawpad 下、根也已置顶，但设置窗仍停在非置顶带。
  - 跳过整个副屏用例时这 5 条照样失败，与副屏及 P9 无关；lead 在 09:12 构建的 exe 也有这 5 条。
  - 是否早于本项目，需要用 HEAD 基线确认（本轮未做）。

## 5. 未验证与风险

1. 两块物理屏（尤其 DPI 不同）的逐像素对齐，以及定格期间断开副屏，都未实机验证，原因是本机当前只有一块屏处于活动状态。
2. 产品级定格自检与 GUI 验收未运行：本轮没有包含这些改动的产品构建，全量构建由 lead 负责。
3. 定格期间只在副屏期望集合变化时退出定格。主屏几何变化沿用原有 `RequestCanvasHostFollow` 的退出逻辑；仅 DPI 变化、像素不变时不退出，旧帧像素仍然对齐。

## 6. 追加：窗口专项里 5 条设置窗 Z 序失败的归因（2026-12-15）

- **结论**：不是本工作树引入的，属于本机环境或系统层面的既有现象。
- **失败断言**（`InkeysHeadlessTests/window_tests.cpp`）：2258、2291、2309、2321、2453。
  - 共同现象：设置窗挂到 Drawpad 下之后，根抬升已执行（`lastRaise=Executed trigger=Setting band=HWND_TOPMOST`），设置窗却留在非置顶带（z≈147，topmost=0）。
- **代码对比**：相对 HEAD，以下逐段未改动：
  - `SetSettingOwnedByDrawpad`（HEAD:734 → 现 817）；
  - `PrepareSettingZOrder`（784 → 867）；
  - `case CommandType::SetSettingOwnedByDrawpad`（1170 → 1257）。
  
  以下文件无差异：`Window.ZOrderPolicy.h`（含 `RootRaiseNeedsSettle`）、`Window.CanvasPolicy.h`、`Window.MessageDispatch.h`、`Window.Whiteboard.inl`、`Setting.Layout.h`、`Inkeys/Message/*`。
  
  `RaiseEnvironmentRoot` 只多了一行 `PlaceSecondaryCanvases()`，没有副屏对时直接返回。
- **探针实验**：用临时环境变量开关，验证后已全部撤除。

  | 条件 | 5 条设置窗失败 |
  |---|---|
  | DisplayObserver 恢复为 message-only（P1） | 仍在 |
  | 跳过移屏跟随用例（P2，含 `ApplyDrawpadBounds` 移动放大镜宿主） | 仍在 |
  | 跳过副屏用例（P3/P9） | 仍在 |
  | 三项同时排除，连跑 3 次 | 每次都在 |

  三项同时排除时，本树新增代码在该路径上都不执行：没有副屏对，新命令从未提交，`WakeOwner` 与原 `SetEvent` 等价。测试文件相对 HEAD 只多了 `#include <thread>` 和这三段用例。
- **附带发现**：3 条根置顶断言（`overlay root receives topmost style` 等）在本机是偶发的。三项全排除时连跑 3 次，有 1 次出现。
  - 第 3 节去掉 `SWP_NOOWNERZORDER` 的修正仍然保留：带此标志的两次运行都失败，去掉后 5 次运行都未出现。
  - 但证据强度应按“偶发现象的改善”看待。代码注释已改为与此一致（`Window.cpp` 中 `PlaceSecondaryCanvases` 处）。
- **当前状态**：默认配置连跑 3 次，结果都是只有这 5 条失败，稳定；新增的副屏与放大镜断言全部通过。

## 7. Codex 复审修正（2026-12-15，10 条）

1. **撤下未确认就提交**（P1）：已修。
   - 新增 `ConcealConfirmed`（`IdtMagnification.cpp:377`）。撤下要等每个成员确认（透明、隐藏，或宿主已随画布对退休）才算完成。
   - 未确认时每 250 ms 重试（协调器新增 `WaitNewerOrStop`）。副屏成员的重试经窗口 owner 线程执行。
   - 期间有更新请求或停止时交给它；请求只在确认后提交。
2. **分配失败时空组“撤下成功”**：已修。
   - 协调线程保留最近一次显示成功的组 `lastShown`（553/579），撤下时与本次组一起处理。
   - 分配失败得到的空组不能显示，因为一致性检查为假。
3. **副屏窗口操作跨线程、HWND 可能被复用**：已修。
   - 新增 `Service::RunSecondaryMagnifierStep(host, generation, op)`（`Window.cpp:651`，处理在 5559）。
   - 在 owner 线程按（宿主, 代次）核对身份，且控件仍是宿主的子窗口，才执行透明度、过滤表、源矩形、同步重绘。
   - `SetSecondaryMagnifierVisible` 同样带代次。主放大镜按角色，路径不变。
4. **源矩形提交后宿主移屏或改尺寸**：已修。
   - 每个成员记下实际提交的源矩形，`TargetsCurrent` 复核（175/224）。
   - 不一致按 InvalidTarget 在揭开前撤回；主、副放大镜都适用。
5. **过滤表逐屏重建**：已修。
   - 整组共用一份过滤表（`MagnifierTransaction`，151/201），只在第一次提交时建立。
   - 组一致性检查在提交源矩形与揭开前复核它与当前应排除的窗口集合一致（342）。
6. **拓扑变化只投递了退出请求就改窗口**：已修。
   - `UpdateSecondaryCanvasPairs`（`IdtState.cpp:557`）在发出增删、移屏请求前要求：定格已关闭，且协调器 `IdleAndConcealed`（全部请求已处理、无放大镜在显示，`Freeze.MagnifierCoordinator.h:165`）。
   - 同期望的重发同样要过这道检查，但不重复退出定格。
7. **放大镜 Z 序失败被忽略**：已修。
   - 显示前把宿主排在本屏画布对的下层窗口（辅助窗）之下，并沿 Z 序核对（`Window.cpp:5525`）；失败则保持隐藏并返回失败。
   - 抬根后的重排改用同一锚点（5211）。
8. **HideAll 先撤画布后撤放大镜**：已修。先撤下全部副屏放大镜控件与宿主，再撤画布（4804）。
9. **移屏时放大镜 SetWindowPos 失败仍提交新几何**：已修。宿主或控件任一失败即返回失败，走既有的销毁、重建路径（5398）。
10. **放大镜建窗失败后同拓扑永不补建**：已修。
    - 已有画布对缺放大镜时，同一拓扑请求走补建分支（5454），成功后重新发布快照。
    - 产品侧的“已达成”判断把缺放大镜算作未达成（`IdtState.cpp:535`），按每秒一次节奏重发。
    - 移屏成功但补建失败时保留画布对，只记失败。

**测试**
- 改动文件逐个编译通过，0 个错误；编码仍为 BOM + CRLF；headless 工程构建通过。
- `--no-window` 完整套件：0 失败。其中包括新增的 `TestConcealGate`：门与重试等待、未确认不开门、停止结束重试。
- 新增窗口用例：
  - 拒绝错代次与非副屏句柄；
  - 定格步骤在 owner 线程执行，并拿到当前句柄；
  - 宿主显示后位于本屏辅助窗之下；
  - 放大镜被销毁后，同拓扑请求补建。
- **窗口专项未取得有效结果**：10:34 起本机锁屏（`LogonUI` 存在），一直持续到 11:08 后台等待脚本超时。锁屏期间的一次运行结果作废。需在解锁后重跑 `--window-contract-only`。

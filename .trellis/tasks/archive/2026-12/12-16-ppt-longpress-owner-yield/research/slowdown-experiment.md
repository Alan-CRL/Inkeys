# 小实验：彻底静默时 `Next` 变慢的原因

## 问题

前置实验 v2（owner 彻底静默）中，每步 `Next` 中位耗时从 2.6 ms 升到 54 ms，view-get 从 2.4 ms 升到 11 ms，每步间隔从 40 ms 升到 119 ms。候选原因有两个：

- (a) PowerPoint 连续处理 `Next` 本来就需要约 50 ms；现状中这段时间被 owner 的并发读取“吸收”了。
- (b) v2 把页面确认推迟到松手，按住期间 Inkeys 的“等待”提示一直显示或重绘，拖慢了 PowerPoint 的呈现。这一项是 Inkeys 特有的。

## 方法：脱离 Inkeys 的独立探针

`%TEMP%\inkeys-codex\ppt-nav\probe\PptNextProbe.exe`，源码 `PptNextProbe.cs` 在同目录，用 .NET Framework 4 的 csc（C# 5）编译。

- 进程为 MTA，与 Inkeys 业务线程和 owner 相同。通过 `GetActiveObject("PowerPoint.Application")` 绑定正在放映的 PowerPoint，用 IDispatch 晚绑定。每步做法与 Inkeys 直连一致：取 `View` → `Next` → 释放 `View`。
- 检测到 Inkeys 正在运行时拒绝运行，避免 owner 和覆盖层干扰。
- 起点必须是多步动画页的开头。步数取 `min(请求步数, GetClickCount − GetClickIndex)`，保证不跨页。
- 节拍：每 33 ms 一个 tick，模拟按钮的重复派发。上一次调用未返回时跳过 tick，下一次 `Next` 在返回后的第一个 tick 发出。
- 两种模式，按轮次交替（P,R / R,P / P,R）以抵消漂移：
  - **P（纯翻页）**：只发 `Next`，期间不做任何其他调用。
  - **R（并发读）**：另一个 MTA 线程，每次 `Next` 返回后被唤醒，读一轮与 owner 观察类似的属性，多次唤醒会合并。读取项为 ActivePresentation、SlideShowWindows.Count/Item、Slides.Count、View.State、View.Slide.SlideIndex/SlideID、CurrentShowPosition、FullName、Name，约 13 次跨进程调用。HWND 不读：规范记录了它无法用晚绑定取得。
- 每轮前进完成后，先停掉读取线程，再以约 40 ms 间隔 `Previous` 同样步数回到起点，核对位置后等 1.5 s，开始下一轮。位置不符就中止。
- 输出：日志记录每步的 view-get/invoke 耗时、每步开始时读取线程是否正在调用，以及读取线程每次调用的时间区间。日志写在 `%TEMP%\inkeys-codex\ppt-nav\probe-*.log`，末尾附各模式汇总。

## 判读

| P 模式结果 | 结论 |
| --- | --- |
| `Next` 中位约 50 ms，每步间隔约 100 ms | (a)：PowerPoint 本身如此，彻底静默必然变慢，修复方案要在“快”与“不卡”之间另找办法 |
| `Next` 中位只有几 ms，没有慢调用 | (b) 或其他 Inkeys 特有因素：PowerPoint 能又快又稳，修复方案可以以静默为基础，同时去掉按住期间的“等待” |
| P 模式也偶发超过 200 ms | `View.Next` 路径本身也会偶发停顿，与 v2 静默期 0/76 的结果相矛盾，需重新审视 |

R 模式用来在 Inkeys 之外独立复现“并发读引起停顿”：如果 R 模式出现慢调用而 P 模式没有，就进一步佐证了根因。

## 结果（12-16 18:45，`probe-20261216-184458.log`）

起点为第 5 张第 0/38 步，每轮 25 步，共 3 轮，P、R 交替。每轮结束后都回到了起点。整个过程没有任何调用失败。

| 模式 | 每步耗时（view-get + Next）p50 | 每步间隔 p50 | 25 步用时 | 超过 100 ms | 超过 200 ms |
| --- | --- | --- | --- | --- | --- |
| P（纯翻页） | 38–47 ms（view-get 中位 36 ms，Next 中位 1.4 ms） | 66 ms（两个 tick） | 1.55–1.78 s | 0 | 0 |
| R（并发读） | 12–15 ms（view-get 中位 11 ms，Next 中位 1.2 ms） | 33 ms（一个 tick） | 0.86–0.92 s | 0 | 0 |

- R 模式中，读取线程在 66/75 次 `Next` 开始时正在调用，但没有一次变慢。读取线程单次调用中位不到 2 ms，最大 43 ms。

## 结论

1. **变慢主要是 PowerPoint 本身的特性**（候选 a）。没有 Inkeys 时，`Next` 之后的第一次来访调用也要等 35–50 ms。有其他调用持续进来时，PowerPoint 反而应答得更快，每步只要一个 tick。所以“owner 彻底静默”本身就会让推进速度减半，不能作为修复方向。
2. **Inkeys 还额外拖慢了一些**（候选 b 部分成立）。v2 静默期每步耗时约 65 ms（view-get 11 + Next 54），每步间隔 119 ms，都比纯探针（约 45 ms、66 ms）更慢，差额可能来自“等待”提示或其他 Inkeys 因素。修复方案只要保留逐步的轻量观察，页面就会照常确认，这一项自然消失。
3. **轻量读取本身没有复现停顿。** 探针 R 模式的读取内容与 owner 的 observe、`descriptor-fast` 基本相同，但 0/75 次慢调用。按 A 的停顿率 3.5% 估算，这一结果的概率约 7%，所以只是提示，不是定论。Inkeys 中的停顿可能需要 Inkeys 独有的因素才会出现，候选有：
   - 维护中的 ROT 扫描（`ScanActivePowerPoint`：枚举 ROT，对文稿 moniker 执行 `GetObject`，逐个取 Application、ActivePresentation 等，每次都是新的封送接口；动画期间单次耗时 200–300 ms）；
   - 批注读取（View.PointerType）；
   - 已连接的 COM 事件接收器；
   - 覆盖在放映窗口上的 Inkeys 窗口。
4. 用三份 Inkeys 日志核对“停顿是否集中在维护轮次中”：轮次内 16/282 次慢调用，其他时段 6/256 次。有富集，但不是全部；v2 中有 4 次停顿发生在非维护的观察轮次里。

# 探针第二版：R 与 R+M 对照（12-16 用户批准）

## 目的

找出 Inkeys 中触发停顿的 owner 调用。第一版探针中，轻量读取 0/75 次复现停顿，因此要验证例行维护（ROT 扫描、批注读取）是否是触发条件。

## 改动（仍只在 `%TEMP%`，不改产品代码）

- 新增 **RM 模式**：轻量读取照旧；另外在每轮维护结束 500 ms 后，再做一次维护块，与 owner 的维护顺序一致：
  1. ROT 扫描，照 `ScanActivePowerPoint`：枚举 ROT 并读取显示名；对文稿文件或 PowerPoint 应用类 moniker 执行 `GetObject`，取 `Application`，用 IUnknown 去重；再读 `ActivePresentation`、`SlideShowWindow`、`Active`；最后逐个释放；
  2. 一轮轻量读取；
  3. 批注读取：`View.LaserPointerEnabled`、`View.PointerType`。
- 默认 `modes=R,RM`，`steps=36`，`rounds=4`，相邻轮次交换两种模式的先后顺序，每种模式约 144 步。
- 慢调用的判定改为“view-get + Next > 200 ms”。日志会记下每步开始时读取线程是否处在维护块中。
- 新增 `dryrun=1` 只读自检，不翻页。12-16 18:57 已在未放映状态下跑过一次：ROT 扫描绑定 2/2 项，耗时 61 ms；轻量读取因没有放映窗口按预期报错。

## 判读

| 结果 | 修复方向 |
| --- | --- |
| RM 有慢调用，R 没有 | 连续翻页期间暂停 ROT 扫描与批注读取，保留每步的轻量观察。必要时再拆开 ROT 与批注 |
| 两种模式都不慢 | 触发条件在 Inkeys 环境中（事件接收器、覆盖窗口等），改用 Inkeys 内临时实验验证“只暂停维护” |
| 两种模式都慢 | 与第一版 R 模式 0/75 矛盾，需要先排查测试条件有什么不同 |

## 探针第二版结果（12-16 19:05，`probe-20261216-190457.log`）

起点为第 5 张第 0/38 步，R、RM 交替各 4 轮，每轮 36 步，每轮结束后都回到了起点，没有任何调用失败。

| 模式 | 每步（view-get + Next）p50 / p90 / 最大 | 每步间隔 p50 | 超过 200 ms |
| --- | --- | --- | --- |
| R | 16.4 / 39.9 / 87.8 ms | 33 ms | 0/144 |
| RM | 13.6 / 33.3 / 102.9 ms | 33 ms | 0/144 |

- RM 的 8 次 ROT 扫描都绑定了 2/2 项，耗时 27–464 ms。批注读取 8 次，均无报错。维护块进行中开始的 `Next` 共 34 次，没有一次慢。
- 两版探针合计：带轻量读取 0/219，带维护 0/144。按 Inkeys 中 3.5% 的停顿率，363 次全不卡的概率约 e^-12.7 ≈ 3×10⁻⁶。**可以确定：只有 owner 风格的调用流量，不足以触发停顿。**

## 新假设：事件回调

- PptCOM 用原始 IDispatch 接收器订阅了整个 `EApplication`（`ComEventConnection.cs`），只处理 2011、2013、2014、2025，其余直接返回。PowerPoint 在每个动画步骤也会触发事件（如 SlideShowNextBuild、SlideShowNextClick、SlideShowOnNext），这些都是 PowerPoint 主线程发出的同步调用。
- PowerPoint 等待事件回调返回期间会泵消息，并处理新进来的调用（即重入）。这与 Inkeys 日志中“慢 `Next` 未返回时，owner 的读取照常得到应答”一致。
- 推测：`Next` 内部同步发出事件时，如果正好有 owner 的调用重入，PowerPoint 的处理就可能被拖到秒级；没有 owner 调用（v2 静默）或没有订阅事件（探针 R/RM）时，都不会卡。

## 探针第三版：S / SR / R

- 模式名按字母组合：
  - **S**：本轮期间用与 PptCOM 相同的原始接收器订阅 `EApplication`，只记录事件编号和时间，立即返回；
  - **R**：轻量读取；
  - **M**：维护块。
- 默认 `modes=S,SR,R`，4 轮，每轮 36 步，每轮期间建立和解除订阅。日志按轮记录各事件编号的次数和时间，可以确认每步都会触发哪些事件。
- `dryrun=1` 自检已验证订阅能建立和解除（19:21，未放映）。

| 结果 | 结论 |
| --- | --- |
| SR 卡，S 和 R 不卡 | 根因是“每步同步事件回调 + 同时有 owner 调用重入”。修复方向是只订阅需要的事件，或在连续翻页期间让 owner 避开 |
| 三种都不卡 | 触发条件还要求 Inkeys 的其他环境因素（覆盖窗口、GPU 等） |
| S 也卡 | 事件回调本身就足以触发，需要看回调返回是否被延迟 |

## 探针第三版结果（12-16 19:27，`probe-20261216-192644.log`）

起点为第 5 张第 0/38 步，S、SR、R 各 4 轮，每轮 36 步，每轮结束后都回到了起点，没有任何调用失败。

| 模式 | 每步（view-get + Next）p50 / 最大 | 每步间隔 p50 | 超过 200 ms |
| --- | --- | --- | --- |
| S | 46.8 / 144.4 ms | 66 ms | 0/144 |
| SR | 15.2 / 56.0 ms | 33 ms | 0/144 |
| R | 16.9 / 76.0 ms | 33 ms | 0/144 |

- **已确认：每推进一步动画，PowerPoint 都会同步触发 3 个事件**，每轮 36 步分别是 2012 SlideShowNextBuild 35 次、2019 SlideShowNextClick 35 次、2023 SlideShowOnNext 36 次。PptCOM 订阅了整个 `EApplication`，所以每一步都会收到这些回调，然后忽略。
- 只订阅事件（S）的表现和纯翻页（P）一样：约 47 ms 一步、66 ms 间隔。加上读取（SR）就和 R 一样快。
- **事件回调加并发读取，在 Inkeys 之外仍不能复现停顿。** 三版探针合计约 800 步，0 次超过 200 ms。
- Inkeys 日志在多数停顿的 ±1 s 内没有其他模块的 INFO 记录，只有换页时的 Draw3Gate 行，没有线索。

## 目前的结论

- 停顿需要 Inkeys 进程里的某些条件，只模拟它对 PowerPoint 的 COM 调用（读取、维护、事件订阅）不能复现。剩下的候选：
  1. Inkeys 的事件回调返回得慢，例如 CLR 或锁的影响；
  2. 窗口层面的交互，例如覆盖窗口与放映窗口的所有者关系、跨进程 SendMessage；
  3. GPU 争用；
  4. Inkeys 自身翻页路径每步引发的原生侧动作。
- 键盘按住在 Inkeys 运行、联动时是顺畅的。这时 Inkeys 有维护、有事件订阅、有覆盖窗口，只是没有每步观察，也没有 Inkeys 自己的翻页路径。

## 探针第四版：Inkeys 正常联动，由探针翻页（待用户实测）

- 新增 `inkeys=1`：允许与 Inkeys 同时运行。Inkeys 以 `INKEYS_PPT_PERF=1` 启动并正常联动，探针按 P 与 R 模式翻页（`modes=P,R`）。
- 探针日志记录 QPC 基准（`clock qpcBase=… frequency=…`），可与 Inkeys 的 PptPerf 对齐，看每次探针 `Next` 时 owner 在做什么。
- 这时 Inkeys 有维护、有事件订阅（每步 3 个事件，都被忽略）、有覆盖窗口，但不走 Inkeys 自己的翻页路径，也没有每步观察。用户反馈的“键盘按住顺畅”是同一环境。

| 结果 | 结论 |
| --- | --- |
| P 也卡 | Inkeys 在场（维护、回调、窗口）就会拖住 COM `Next`。与“键盘顺畅”对照，说明是 COM 调用路径与 Inkeys 环境的交互 |
| P 不卡、R 卡 | Inkeys 环境 + 并发读取会触发，与 Inkeys 自身每步观察的情况一致 |
| 都不卡 | 停顿需要 Inkeys 自己的翻页路径，原因在每次翻页时原生侧的动作（PageControl、Draw3、焦点检查等）；B 组去掉每步观察后仍卡，也支持这一点 |

## 探针第四版结果（12-16 19:33，`probe-20261216-193238.log`，Inkeys 日志 `2026-12-16T19-32-29.log`）

Inkeys 以 `INKEYS_PPT_PERF=1` 正常联动，由探针翻页，用户没有按 Inkeys 的按钮。P、R 各 4 轮，每轮 36 步，每轮结束后都回到了起点。

| 模式 | 每步 p50 / 最大 | 每步间隔 p50 | 超过 200 ms |
| --- | --- | --- | --- |
| P | 29.3 / 140.4 ms | 35 ms | 0/144 |
| R | 12.9 / 64.2 ms | 33 ms | 0/144 |

- 用 QPC 对齐后核实：探针运行的 41 s 内，Inkeys 的 owner 正常工作，共做了 65 轮维护（ROT、批注、观察）。owner 调 Office 的时间占 21%，共 1531 次叶子调用。探针 288 次 `Next` 中，有 124 次开始时 Inkeys owner 正好有调用在进行，0 次慢。Inkeys 自身没有发起翻页（native-request 为 0）。
- 对照：Inkeys 自己翻页时，owner 有调用在进行的 406 次中有 22 次慢（5.4%）。按这个比例，124 次全不卡的概率约为 0.95^124 ≈ 0.1%。
- **结论：停顿只在 Inkeys 自己发起翻页时出现。** Inkeys 在场（owner 的维护与读取、事件订阅、覆盖窗口）加上外部 COM 翻页并不触发，与“Inkeys 联动时键盘按住顺畅”一致。

## 排除的线索

- 窗口所有者关系只存在于 Inkeys 自己的窗口之间（设置窗口挂在画板下，`Window.cpp`），不涉及 PowerPoint 窗口。
- 翻页请求由请求线程投递到 PPT 业务线程（native-request 在 T51828 开始，在业务线程 T21436 结束），请求线程不同步等待结果。
- 用户长按用的是鼠标（Haptics 日志 `source=mouse`），重复由 Inkeys 窗口上的 `WM_TIMER` 驱动。`WM_CANCELMODE` 共 92 次，都不在任何一次 `Next` 调用期间，与停顿无关。

## 剩下的差别（Inkeys 按钮翻页 vs 探针翻页）

1. **进程内的调用耦合**：`Next` 由 Inkeys 进程发出，期间持有 `rootGate`，owner 的 `observe-session-commit` 在等这把锁；每步翻页后 owner 立即被唤醒观察（B 组去掉了这一步，仍然卡）。
2. **按住按钮期间的 Inkeys 界面活动**：鼠标按在 Inkeys 窗口上（捕获状态）、PageControl 的按下效果与重复触发、原生业务线程的焦点检查、Haptics 日志等。

## 第五轮：Inkeys 内部自动翻页（12-16 用户批准，临时改 PptCOM，测完还原、不提交）

- `PptCOM.cs` 新增临时开关 `INKEYS_PPT_AUTONAV=1`。打开时，PptComService 启动一个 MTA 后台线程，监视触发文件 `%TEMP%\inkeys-codex\ppt-nav\autonav.go`。文件出现后：删除文件，等 5 s，然后跑 4 轮。每轮按 33 ms 节拍（忙时跳过 tick）调用 `NavigateSlideShow(Next)` 36 次，再以约 40 ms 间隔调用同样次数的 `Previous`，轮间停 1.5 s。
- 调用的就是按钮所走的直连函数：持 `rootGate`，每步唤醒 owner 观察并刷新描述信息。不经过原生按钮、业务线程和焦点检查，也不需要鼠标。
- 日志：PptPerf 中 managed-request、view-get、invoke 的线程号就是自动翻页线程，另有零时长标记 `autonav-forward-begin` / `autonav-forward-end`。ManagedLog 中每轮写一行 `[PptCOM] autonav round=… moved=… failed=…`。
- 不设该变量时，线程不会启动，行为与 HEAD 相同。

| 结果 | 结论 |
| --- | --- |
| 自动翻页也卡（≥ 约 3%） | 根因在 Inkeys 进程内的调用耦合，即直连 `Next` 与 owner 的配合方式，修复集中在 PptCOM |
| 自动翻页不卡 | 根因在按钮一侧：原生业务线程路径、焦点检查、按住期间的 UI、鼠标捕获等 |

## 第五轮结果：Inkeys 内部自动翻页（12-16 20:19/20:20，日志 `2026-12-16T20-18-59.log`、`2026-12-16T20-20-07.log`）

| 运行 | 每步间隔 p50 | 超过 200 ms | 最大 |
| --- | --- | --- | --- |
| 第一次（放映窗口未切到前台） | 约 40 ms | 7/144 | 1000 ms |
| 第二次（前台） | 约 39 ms | 4/144 | 960 ms |

- 没有原生请求（native-request = 0），也没有鼠标操作，仍有 3.8% 的停顿，与按钮长按的 3.5% 相同。用户目测第二次有 4 次明显卡顿，与统计一致。
- **结论：根因在 Inkeys 进程内“直连 `Next` + owner 读取”的配合方式，与按钮、鼠标、原生路径无关。**

## 汇总分析：停顿只与 owner 的 View 类读取有关（五份 Inkeys 日志）

| `Next` 开始时 owner 在做什么 | 超过 200 ms |
| --- | --- |
| 正在读放映视图：View.State、View.Slide、SlideIndex、View 的释放、批注（View.PointerType 等）、描述信息快速读取（读当前页） | **33/520（6.3%）** |
| 正在读其他对象：ROT、Slides.Count、SlideShowWindows、ActivePresentation、Caption 等 | 0/160 |
| 空闲 | 0/146 |

- 如果与读取类别无关，33 次全部落在 View 类的概率约 0.63^33 ≈ 2×10⁻⁷。
- 停顿时，那次 View 读取大多在 `Next` 开始后 0–30 ms 内结束，很多是 View 的释放（`observe-view-release`、批注与描述信息末尾的释放）。View 读取在 `Next` 开始后 0–10 ms 内结束的情况下，Inkeys 18/56 次停顿（32%），**探针 0/164**。
- 探针中也有 297 次 `Next` 开始时正在读 View，但 0 次停顿。所以“并发读 View”本身不够，还需要 Inkeys 的读法。两者的差别：
  1. PptCOM 生产代码全部用 C# `dynamic`（`MarshalLateBoundComAccessor`），探针用反射 `InvokeMember`。`dynamic` 的 COM 绑定器遇到新的 RCW 时，可能额外向 Office 发出类型信息查询（`GetTypeInfo` 等），而 View 是每步新取的临时对象。
  2. PptCOM 的 owner 读 View 用的是与翻页线程同一个长期持有的放映窗口 RCW；探针的读取线程每轮重新取窗口。

## 探针第五版：D / W 开关

- **D**：主线程的 View 获取、`Next`、`Previous`，以及读取线程的全部读取，都改用 C# `dynamic`，与 PptCOM 相同。编译时加 `-r:Microsoft.CSharp.dll -r:System.Core.dll`。
- **W**：读取线程读 View 时，用主线程同一个长期持有的窗口对象。
- 默认 `modes=R,WR,DWR,SDWR`，4 轮，每轮 36 步。用户未在放映，`dynamic` 路径尚未自检；出错时探针会中止并打印原因。

| 结果 | 结论 |
| --- | --- |
| DWR/SDWR 卡，R/WR 不卡 | `dynamic` 是必要条件。修复方向：热路径（翻页与 View 读取）改用不触发类型信息查询的访问方式。这会改变 spec 中“生产用 dynamic”的规则，需要用户裁定 |
| WR 也卡 | 共用窗口 RCW 是必要条件 |
| 都不卡 | 还有其他 Inkeys 进程内的因素，例如 `rootGate` 时序；改用 Inkeys 内自动翻页逐项拆分 |

**注意：PptCOM 的临时自动翻页代码（`INKEYS_PPT_AUTONAV`）与对应的 `Inkeys/PptCOM.dll` 仍在工作区，尚未还原，计划用于后续候选修复的验证。本任务结束前必须还原，不提交。**

## 探针第五版结果（12-16 20:28，`probe-20261216-202819.log`）——在 Inkeys 之外复现

起点为第 5 张第 0/38 步，R、WR、DWR、SDWR 各 4 轮，每轮 36 步，相邻轮次交换顺序，每轮结束后都回到了起点，没有调用失败。

| 模式 | `Next` 超过 100 ms | 每步超过 200 ms | `Next` 最大 |
| --- | --- | --- | --- |
| R | 0 | 0 | 41 ms |
| WR | 0 | 0 | 40 ms |
| DWR | 2 | 1（第 0 步，view-get 681 ms，是 dynamic 首次绑定的冷启动，不计） | 148 ms |
| **SDWR** | **8** | **3** | **399 ms** |

- 除冷启动那一次外，11 次每步超过 100 ms 的慢调用，时间都花在 `Next` 本身。其中 10 次开始时，读取线程正在用 dynamic 取 `View` 或读 `View.State`，这次读取在 `Next` 开始后 0.4–27 ms 内结束，与 Inkeys 中的时间模式一致；另有 1 次正在读 `Slides.Count`。
- 对照：第三版的 SR（InvokeMember + 订阅事件 + 并发读）`Next` 最大 44 ms；本版 R、WR 最大约 40 ms。

## 结论：根因

**owner 用 C# `dynamic` 读放映视图（每步新取的 View 临时对象），在 Office 播动画时与翻页线程的 `View.Next` 并发；连接了 `EApplication` 事件接收器会明显放大这种影响。** 三个条件：

1. `dynamic`（COM 绑定器）：必要条件。同样的读取改用 InvokeMember，在数百步中都没有出现。推测绑定器遇到每个新的 RCW 时，会额外向 Office 查询类型信息（GetTypeInfo / ITypeInfo 往返，并封送、释放 ITypeInfo）。
2. 读取对象是 View，且与 `Next` 并发：Inkeys 中 33/33 次停顿都落在 View 类读取上。
3. 事件接收器：每一步 PowerPoint 都要同步回调 3 次。有接收器时，探针中超过 100 ms 的次数从 2 升到 8。

探针的峰值（约 0.4 s）比 Inkeys（约 1 s）低。Inkeys 每步的 owner 流量更多（observe、描述信息、Caption、维护），而且 View 读取更频繁。

## 修复候选（待验证、待用户裁定）

- **F-a**：翻页与 View 类读取（热路径）不用 `dynamic`，改用不查询类型信息的晚绑定（缓存 DISPID 的 IDispatch::Invoke，或 InvokeMember）。探针已间接验证（R/WR/SR 均不卡）。这会改变 spec“常规属性必须由生产 dynamic 访问”的规则，需要用户裁定。
- **F-b**：热路径改用 PIA 类型化接口调用。尚未验证，还要考虑 WPS 兼容性。
- **F-c**：保留 `dynamic`，但复用长期持有的 View RCW，避免每步新建 RCW 触发类型信息查询。尚未验证，会改变“View 是临时对象，每次取得后释放”的合同。
- **F-d**：连续翻页期间 owner 暂停 View 类读取，非 View 读取照常，靠换页事件确认跨页。尚未验证；还要看翻页自身的 `dynamic` 调用是否也有影响。
- 以上候选都可以先用探针验证：加 K（类型化）、C（缓存 View）等模式，与 SDWR 同场对照。然后再在 Inkeys 内用自动翻页验证选定的方案。

## 用户裁定（12-16）与方案 D 验证

- 不把 dynamic 换成反射或类型化访问（理由与长期方向已写入 prd 和 spec）。先验证 **方案 D：连续翻页期间 owner 不访问 View**；无效就保持现状。

### 实验 D（临时改 PptCOM，测完还原、不提交；自动翻页代码一起保留）

- 开关 `INKEYS_PPT_NAV_NOVIEW`：
  - `=1`：常开；
  - `=ab`：自动翻页 8 轮，偶数轮不让路、奇数轮让路，同场对照；每轮写 `autonav-mode-base` 或 `autonav-mode-yield` 标记。
- 让路窗口：有翻页在进行，或最近一次翻页后 700 ms 内。700 ms 能覆盖真实长按约 0.5 s 的起始间隙。
- 让路期间 owner 的处理：
  - `ObserveBoundShow` 跳过 View 块（取 View、读 State、读当前页、释放），沿用已发布的当前页，写 `observe-view-yield`。其余读取照常：ActivePresentation、身份、SlideShowWindows.Count、SlideShowWindow、Slides.Count、HWND、窗口身份、提交。让路结束后补一次完整观察（`viewObservationDeferred`）。
  - 描述信息刷新（快速读取会读 View）推迟，写 `descriptor-yield`，请求标志保留。
  - 维护中的批注刷新跳过，写 `annotation-yield`，下次维护再读。
  - ROT、Caption 等非 View 读取照常。
- 已知边界：让路状态在开始读 View 前检查。一次连续翻页的**第一步**仍可能与已经开始的 View 读取重叠，后续步骤不会。
- 测法：Inkeys 以 `INKEYS_PPT_PERF=1`、`INKEYS_PPT_AUTONAV=1`、`INKEYS_PPT_NAV_NOVIEW=ab` 启动，放映停在第 5 张开头，创建触发文件。分别统计不让路轮与让路轮的超过 200 ms 次数和每步间隔。

### 实验 D 结果（12-16 20:47，日志 `2026-12-16T20-46-56.log`）

不让路与让路各 4 轮，每轮 36 步。让路标记：`observe-view-yield` 215 次、`descriptor-yield` 268 次、`annotation-yield` 29 次。

| | 不让路 | 让路 |
| --- | --- | --- |
| `Next` 超过 200 ms | **3/144**（482、773、412 ms） | **0/144**（最大 82 ms） |
| `Next` 超过 100 ms | 5 | 0 |
| `Next` 开始时 View 读取在进行（每轮） | 28–32/36 | 0–1/36 |
| owner 忙碌占比（非 View 读取照常） | 66–98% | 65–80% |
| `Next` p50 | 2.0 ms | 4.5 ms |
| 每步间隔 p50 / p90 | 39 / 64 ms | 42 / 90 ms |

- 本次的不让路轮，加上此前两次自动翻页（同为不让路），共 14/432（3.2%）。让路 144 次全不卡的概率约为 0.968^144 ≈ 0.9%。
- 让路期间没有 WARN/ERROR，也没有 `show-observation=0`。界面上的“等待”提示不写日志，待用户确认。
- **结论：方案 D 有效**。owner 不读 View 就不会卡；非 View 读取保持了 Office 的应答节奏，每步间隔中位只多了 3 ms，p90 从 64 升到 90 ms。

### 正式方案需要解决的问题（进入设计）

1. **单击跨页的确认延迟**：实验版在每次翻页后 700 ms 内推迟 View 观察。单击翻到下一张时，新页确认会推迟到 700 ms 后，墨迹可用和“等待”都会受影响。正式方案要区分“连续翻页”和“单次翻页”，或者换页事件（2013）到达时要有确认路径。
2. **连续翻页第一步的竞争**：让路状态在 owner 开始读 View 前检查。如果一轮 View 读取已经开始，紧接着的第一次 `Next` 仍可能重叠。
3. 候选机制：
   - (D1) 让路窗口（本实验）。窗口长度要覆盖长按约 0.5 s 的起始间隙，并区分连续与单次。
   - (D2) View 互斥：owner 读 View（含释放）和直连 `Next` 用同一把短锁，保证不重叠，页面确认也不推迟。但 `Next` 可能要等一次进行中的 View 读取。需要再做一次 ab 实验，验证停顿和间隔。

## 实验 F：方案 D 加“翻页后同步读页数”（12-16 用户要求，临时改 PptCOM，测完还原、不提交）

- 用户的思路：
  - 回调注册成功时，靠回调跟随页数，不启用同步读页数，以免两套机制互相干扰、造成滞后；
  - 回调注册失败（COM 注册损坏、轮询模式）时，考虑在 `Next` 完成后由翻页线程顺带读页数，或者干脆不读、松手后再同步。
- 所以本实验在**关闭事件注册**的条件下进行：`INKEYS_PPT_NO_EVENTS=1`，`BindEvents` 直接返回，保持轮询模式。
- 开关：
  - `INKEYS_PPT_NAV_NOVIEW=1`：owner 在 View 上常让路（同实验 D）；
  - `INKEYS_PPT_NAV_FETCH=ab`：自动翻页 8 轮，偶数轮不读，奇数轮在 `Next`/`Previous` 成功后，于 `rootGate` 内、仍持本次 View 时顺序读 `Slide` → `SlideIndex`、`SlideID`（具名 temporary，finally 释放），计入 perf `nav-page-fetch`。
  - 每轮写 `autonav-mode-fetch` 或 `autonav-mode-nofetch` 标记。
- 判读：对比 fetch 轮与 nofetch 轮的“超过 200 ms”次数、每步间隔，以及 `nav-page-fetch` 自身的耗时。没有明显影响，就可以把“同步读页数”作为事件不可用时的跟随方式；有影响就不用，改为松手后同步。
- 同时已在后台委派 Codex `gpt-6.2-sol`（reasoningEffort=high，只读）审阅 design.md 与 implement.md。

### 实验 F 结果（12-16 21:33，日志 `2026-12-16T21-32-42.log`）

关闭事件注册（与其他开关在同一行命令中设置；其余开关的标记都已出现），8 轮全部让路，fetch 与 nofetch 各 4 轮交替。`nav-page-fetch` 共 288 次（前进 144、回退 144）。

| | 不读页数 | 每次翻页后读页数 |
| --- | --- | --- |
| `Next` 超过 200 ms | 0/144 | 0/144 |
| `Next` 最大 | 81 ms | 81 ms |
| 单次读页数（Slide→SlideIndex/SlideID） | — | p50 13.6、p90 121、最大 159 ms |
| 整次请求 p50 | 24–36 ms | 54–70 ms |
| 每步间隔 p50 / p90 | 53 / 105 ms | **80 / 254 ms** |
| 36 步用时 | 1.8–2.3 s | **3.3–4.1 s** |

- 翻页线程顺序读页数**不会引发停顿**，因为它与 `Next` 不并发。
- 但每步都读的代价很大：读取紧跟在 `Next` 之后，正赶上 PowerPoint 开始播动画，p90 达到 121 ms，推进速度降到约 0.55 倍。
- 只在发生跨页的那一步读（事件可用时，用 2013 做门控），成本可以忽略；轮询模式下每步都读，代价太高。
- 本场不读页数的轮次，每步间隔 p50 是 53 ms，比实验 D（有事件）的 42 ms 慢。可能与没有事件回调有关，未进一步验证。

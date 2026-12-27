# 阶段一实现审查记录（12-16 夜 – 12-17）

实现：Codex（gpt-6.2-sol，High），子线程“1a：PptCOM 连续翻页让路实现”（1a、1b 与各轮修正都在这个线程）。
审查：Claude 逐轮审 diff；阶段一整体另开只读 Codex（gpt-6.2-sol，High）独立复审，子线程“阶段一独立复审（只读）”。

## 1a（PptCOM）Claude 审查 → 已修

| # | 问题 | 处理 |
| --- | --- | --- |
| 1 | `ExpireContinuousNavigation` 在翻页进行中也会超时，单次 `Next` 超过 1 s 就让本次长按失去连续模式（违反 design §6） | 加 `navigationInFlight == 0` 条件；`OwnerWaitMilliseconds` 在翻页进行中不再以 1 ms 间隔空转 |
| 2 | 失效排空把补做的 pressId 清零，`continuousSettledPressId` 永不推进，原生墨迹门可能一直关着 | 进入 Idle 时总是记下补做的 pressId；结算仍要求同场新鲜完整观察 |
| 3 | 两个 `.cs` 的 BOM（Claude 简报两次写错） | 最终按用户规则：改动的 `.cs` 一律带 BOM |

## 1b（原生）Claude 审查

- 收口点都在锁外；重复在派发前拦截 EndShow；旧 DLL 原样回退；`FreeLibrary` 在业务线程结束之后。均已核对，无问题。
- 待修 F1：`AcknowledgePptPageUi` 在 UI::Ppt `stateMutex` 下取 `pptContinuousMutex`，并持锁调用 Draw3。
- 小问题（接受）：长按期间画布自动恢复的“等待”指示不显示。

## 阶段一独立复审（只读 Codex）

| # | 级别 | 问题 | Claude 核实 | 处理 |
| --- | --- | --- | --- | --- |
| 1 | 阻断 | `PptSession.cpp` 要求状态 JSON 恰好 7 个字段，新 DLL 输出 8 个（`continuousSettledPressId`），所有状态被判 `session_schema`，放映联动整体失效 | 属实（L66 `root.size() != 7`；现有测试只覆盖旧格式） | 修：7/8 字段兼容，并加按托管实际输出形状的契约测试 |
| 2 | 主要 | 已进入连续模式后翻页失败转旧路径，门提前打开，用户仍按住时旧路径继续翻页，轮询模式下可写到旧页 | 属实 | 修：进入后任何失败都结束本次按压，不再走旧路径 |
| 3 | 主要 | 墨迹门用含 HWND/PID 的 `MatchesPptSession`，同场锚点窗口更新会提前作废门 | 属实 | 修：门只比较 localSession、服务代次、放映代次、绑定 |
| 4 | 主要 | 旧路径 `NextPptSlides` 在编辑器失焦后重新取服务槽，期间换代会让旧按压调用新服务器 | 属实，但单击翻页现状相同 | **既有问题，本次不改**，已登记到 `12-17-pptcom-exit-generation-races` |
| 5 | 主要 | 退出时 owner 线程是 detached，业务线程只有界等待约 2.5 s；owner 卡在 Office 调用时主线程仍会 `FreeLibrary` | 属实，原有退出路径的缺口；本次新增的接口指针在业务线程 join 前已释放 | **既有问题，本次不改**；与用户重点“退出后正常清理”相关，已登记到 `12-17-pptcom-exit-generation-races` |

复审未发现死锁环、在途翻页期间重新开放 View 的路径、Office 临时引用泄漏或新的注册依赖。

## 阶段一实机第一轮（12-17 上午，PowerPoint，日志 `2026-12-17T08-47-03.log`）

- 连续模式 14 次，共 486 次 `Next`/`Previous`：**超过 100 ms 0 次**，最长 81 ms（实验 A 为 7/202 超过 200 ms）。
- 每步间隔 p50 34 ms、p90 66 ms，仍呈 33/66 阶梯（阶段一保留丢弃语义，阶段二处理）。
- 全日志 3 次超过 200 ms 的 `Next` 都在连续模式之外（单击或长按按下时的首次翻页，owner 正在读 View），属原有行为。
- `continuous-page-read` 为 0：事件可信时只在“本次 `Next` 期间收到 2013”才读页，实测从未满足，说明 2013 在 `Next` 返回之后才到达；按设计 §10.2 退回“松手后同步”。用户观察一致：页码松手后才刷新，无错位。
- 首次进入连续模式时，Begin 两次返回 -2（owner 正在做约 300 ms 的 descriptor-fast），连续模式晚进入约 200 ms；其余 Begin 多为 0 ms。
- 无 PPT 相关告警，`continuous-rejected` / `native-com-error` 为 0。

## 测量轮（12-17，`TEMP-PROBE`，强制每步 Next 后读页，日志 `2026-12-17T08-58-07.log`）

- 事件回调正常注册：441 步中 404 步跨页，每一步跨页都收到 2013，共 411 次。
- 2013 在 `Next` 返回**之后**到达：p50 0.29 ms、p90 0.83 ms、p99 1.86 ms、最长 6.6 ms，跨线程（RPC）回调。
- `Next` 返回后立刻读 `View.Slide`，已经是新页；下一步开始前再读，页码一致。
- `Next` 后读页耗时：跨页步 p50 5.4 ms、p90 12 ms。强制每步读页（外加一次翻页前读）时，节奏仍为 p50 33 ms、p90 37 ms。
- 交接值只有 41 次被提交、382 次被判过期：取代次的时刻在本步 2013 到达之前，本步自己的 2013 推进代次后，owner 提交时判过期。
- 结论：(1) 事件可信时“本次调用期间收到 2013 才读”的门控永不满足；(2) 设计 §8 的“代次变化就丢弃”违背用户 12-16 晚的裁定（旧页可以，不丢弃），已补录到 prd。修正方案待用户确认。
- 本轮没有采到动画页的步骤（非跨页的 37 步都是在第 1 页按“上一页”的空操作）。

## 读页修正（12-17，Claude 实现，Codex 只读复审）

- 改动：design §8 改为“上次读页以来收到过 2013 就读”；偏旧值不丢弃，只在换场时丢；新增 `continuousReadSequence`；`PublishContinuousPage` 去掉代次比较；`TEMP-TEST` 开关 `INKEYS_PPT_NO_EVENTS=1`（提交前删除）。
- 复审第一次因 429 限流失败，重试成功。两处 minor，均属实，已修：
  1. 读页失败也会记下序号，耗掉换页信号 → 改为取得有效页码、写入交接槽时才记序号，失败时下一拍重试。
  2. owner 已取出的样本可能在下一次按压开始后才提交 → 样本带 pressId，提交时在“会话锁 → 准入锁”顺序下确认属于当前（进行或排空中）的按压。
- 复审确认：不会提前推进 `continuousSettledPressId`，不会让墨迹门在错页重开；锁序与 Office 引用释放不变；临时开关等同事件绑定失败后的轮询。
- 托管测试、PptCOM Release、整体构建、内嵌核对均通过（DLL `2D3A6ECF…`）。

## 阶段一实机第二轮（12-17 上午，读页修正后，PowerPoint，同一份 70 多页的文稿）

用户主观体验：两个场景“完全正常”。分析脚本 `%TEMP%\inkeys-codex\ppt-nav\phase1_r2.py`、`phase1_r2b.py`。

| 指标 | 回调可用（`2026-12-17T09-17-48.log`） | 回调不可用，`INKEYS_PPT_NO_EVENTS=1`（`2026-12-17T09-18-39.log`） |
| --- | --- | --- |
| 连续模式 | 6 次（3 次下一页，3 次上一页），Begin 全部返回 1 | 3 次（2 次下一页，1 次上一页），Begin 全部返回 1 |
| 连续模式内翻页 | 354 次，超过 100 ms 0 次，最长 16 ms | 207 次，超过 100 ms 0 次，最长 20 ms |
| 连续模式外翻页 | 7 次，最长 12 ms | 3 次，最长 20 ms |
| 每步间隔 | p50 33 ms，p90 34–36 ms | p50 33 ms，p90 34–36 ms |
| 读页 | 每次跨页都读（只有每次按压的第一步不读，因为 2013 还没到）；在第 1 页按“上一页”的空操作不读 | 约每 10 步读一次，读页间隔 p50 329–330 ms |
| 读页耗时 | p50 4–6 ms，p90 9–14 ms | p50 8–14 ms，p90 11–15 ms |
| 读到提交 | p50 4.6 ms，p90 11 ms | p50 3.9 ms，p90 27 ms |
| 松手后 owner 首次提交 | 3–9 ms | 5–14 ms |

- 读页的那一步翻页并不更慢，每步节奏也没有被读页拉长。
- 没有 PPT 告警，`continuous-rejected` / `native-com-error` 为 0。两份日志都正常退出。
- **没有采到动画步**：回调可用场景中，所有不读页的步骤只有每次按压的第一步和第 1 页的空操作，说明这份文稿前 70 多页都没有动画。最初的停顿出在第 5 张、30 多步动画的那张幻灯片上；第一轮和测量轮也没有确认采到动画步。这个场景还需要实机确认。

## 阶段一实机第三轮：动画页（12-17 上午，第 5 张、30 多步动画）

用户主观体验：两个场景都正常。日志 `2026-12-17T09-36-08.log`（回调可用）、`2026-12-17T09-36-40.log`（回调不可用）。

- 连续模式内 321 次翻页（130 + 191），**超过 100 ms 0 次**，最长 81 ms。最初这一场景约 3.5% 的步骤卡 0.2–1.1 s。
- 动画页上 `Next` 本身就要 40–80 ms，下一页每步间隔 p50 约 53 ms、p90 约 104 ms，呈 33/66/99 阶梯；上一页（倒放动画）每步 p50 33 ms。阶梯由阶段二处理。
- 回调可用：动画步不触发 2013，所以长按期间不读页（符合设计）；松手后 owner 首次提交 157 / 401 ms（动画仍在播放，读取变慢；期间墨迹门关闭）。
- 回调不可用：读页间隔 p50 约 330 ms（下一页时每步更长，约 400 ms）；动画中读页 p90 约 50 ms，读到提交 p90 216 ms。延迟可接受（用户裁定）。
- Begin 在回调不可用时 2 次返回 -2（owner 正在做慢读取，等满 100 ms 屏障），下一次重复（约 130 ms 后）重试成功。全日志唯一超过 100 ms 的翻页（161 ms）是一次按压开头的单击，属原有行为。
- 退出后 POWERPNT 后台进程残留：用户确认是 PowerPoint 默认行为（Inkeys 不启动也如此），WPS 能立即退出说明清理到位（见 prd 用户裁定）。
- **阶段一实机通过**。用户 12-17 放行阶段二。

## 阶段二实现（12-17，Codex 实现，Claude 审查）

- 改动（阶段二单独的 diff：`%TEMP%\inkeys-codex\ppt-nav\phase2.diff`，基线 `phase2-baseline\`）：
  - `PptSessionToken.h` 新增纯值辅助 `PptRepeatSlot`（Submit：未占用则入队；占用时只接受已进入连续模式、属于当前按压的重复，同方向覆盖；Take 可按 pressId 取出），以及 `MatchesPptRepeatPress` / `MatchesPptRepeatContext`。
  - `IdtPlug-in.cpp`：`QueuePptRepeat` 自己处理入队（不再经 `QueuePptUiBusinessCommand`）；`CompletePptPageCommand` 在“连续按压锁 → 业务队列锁”内取出待发请求，复核按压、会话、工作区代次后补发并保留 outstanding，否则清 outstanding；`QueueContinuousEnd`（松手、换场、EndShow/ViewShow）清待发槽；关闭时清槽；`navigationEpoch` 与 perf span 在真正入队时分配。
  - 新 trace：`native-defer`（parked / overwritten），`native-discard`（defer-cancelled / defer-stale / defer-shutdown / enqueue-error）。
- Claude 审查：
  - 锁序：新增嵌套“连续按压锁 → 业务队列锁 → pptSessionMutex / workspaceHandoffMutex”，后两者的临界区只赋值或拷贝，不回取前两把锁，无反转。
  - `Submit(std::move(request))` 后在入队分支复用 request：只有 Defer/Overwrite 才真正移动，入队与丢弃分支未被移走，正确但较隐晦。
  - 松手与完成的各种先后：松手先到则槽被清；完成先到则已入队的请求由 `DispatchPptRepeat` 的 `readPress` 在调 COM 前拦截。
  - 未发现问题。
- 亲自核对：构建日志 `EXIT=0`；`--ppt-session-only`、`--page-control-only` 退出码 0；`--state-mode-production-test` 中 `[PptFocusProduction] failures=0`；内嵌 DLL `2D3A6ECF…` 未变；三个文件 BOM + CRLF、`git diff --check` 通过。

## 阶段二只读独立复审（Codex gpt-6.2-sol High，12-17）

| # | 严重度 | 发现 | 核实 | 处理 |
| --- | --- | --- | --- | --- |
| 1 | major | 补发的那一步出队、原生 `readPress()` 通过后，若恰在进入托管准入前松手，托管侧仍认为按压有效，照常 `Next`，松手后多翻一步；工作区替换也有同样的窗口 | 属实，但窗口极小：托管最终检查（`NavigateSlideShowCore` 内 `IsActivePressLocked`）紧挨 `view-get` 之前；实测 `native-com` → `view-get` 开始 p50 0.1 ms、p90 0.1 ms、最长约 3.6 ms（四份实机日志）。落在窗口里的这一步在松手前已经发出，与松手时 `Next` 正在执行没有区别。阶段一的每一步都有同样窗口（复审也指出） | **不改**：要让松手在托管准入点可见，需新增原生到托管的取消通道，收益只是把 0.1 ms 的窗口再缩小；检查之后的 `view-get`（动画中最长约 60 ms）与 `Next` 本身仍无法取消。设计 §4 以“派发前原生复核”为边界 |
| 2 | minor | 退出连续模式时 `QueueContinuousEnd` 向 deque 插入抛 `bad_alloc`，业务线程只捕获 `_com_error`，异常逃逸致进程终止 | 属实，仅内存耗尽时发生；阶段一代码；同文件 `QueuePptUiSettingsPersistence` 等既有入队也不捕获 | 不改，与现有入队惯例一致 |
| 3 | minor | 关闭时 Bar 持有业务回调副本，PPT 线程清队列退出后仍可迟到入队 | 属实，本任务之前就有的关闭竞态 | **既有问题，不改**，与阶段一复审 #5 同属退出路径，已登记到 `12-17-pptcom-exit-generation-races` |

- 复审确认：无锁序反转（含 Draw3 `productCallMutex`、`presentationTargetMutex`、Bridge 快照）；补发期间 outstanding 一直为 true，单击无法插入；槽最多一拍、方向固定、不会变成 EndShow；旧 DLL 和未进入连续模式的按压仍是丢弃语义；`Submit(std::move(request))` 的入队分支没有被移走；perf span 配对正确、锁内不写日志。
- 复审提到 `PptSessionToken.h` 原本无 BOM、这次加了 BOM：这是用户规则（改动的源文件一律 BOM + CRLF），不算偏离。
- 结论：阶段二不需要修改，进入实机。

## 阶段二实机（12-17 上午）与收尾

用户主观体验：“完全没有问题”。另外用户在放映中右键打开放映菜单时，Inkeys 正常显示“等待”；翻页过程中不再出现“等待”。日志：`2026-12-17T10-23-29.log`（回调可用）、`2026-12-17T10-25-00.log`（回调不可用）。脚本：`%TEMP%\inkeys-codex\ppt-nav\phase2_cadence.py`。

- 回调可用：5 次长按，共 365 次翻页，超过 100 ms 0 次，每步 p50 33 ms。这份日志里没有动画页长按（每次跨页都读页，只有 1 次 `native-defer`）。回调可用时动画步本就不读页，比不可用时更轻，待发槽逻辑两种场景相同，因此不再补测。
- 回调不可用：5 次长按，共 220 次翻页，超过 100 ms 0 次。其中 2 次在动画页上：
  - 待发槽 `parked` 30 次、`overwritten` 26 次，无 `defer-cancelled` / `defer-stale`；
  - 两次原生调用之间的空隙 p50 从阶段一的 15–19 ms 降到 0.2 / 5.9 ms，空隙小于 3 ms 的步数 14/29、18/27（阶段一 0–5 步）；
  - 每步 p50 36 / 41 ms（阶段一同场景 42–53 ms），剩余时间主要是 Office 自己的调用时间（原生调用 p50 21–37 ms）。
- 收尾：
  - 删除 `PptCOM.cs` 的 `TEMP-TEST`（`INKEYS_PPT_NO_EVENTS`）；托管测试 PASS，PptCOM Release `EXIT=0`。
  - DLL 同步为 `106FA5BB…`，TLB 未变（`98E9CBDF…`）。
  - 整体构建 `EXIT=0`，内嵌哈希一致；`--ppt-session-only`、`--page-control-only` 退出码 0。
- 未实机项：HWND = 0 退化路径未模拟；旧 DLL 退回、连续模式中显式结束放映或退出批注未单独测。
- spec：已按 design §9 在 `com-contract.md` 与 `native-session-ui3.md` 各加一个 Scenario（未提交）。

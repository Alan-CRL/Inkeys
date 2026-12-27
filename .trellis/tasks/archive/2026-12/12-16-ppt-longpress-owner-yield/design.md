# 设计（第三版）：PPT 长按连续翻页期间 owner 让出 View

第一版、第二版各经 Codex（gpt-6.2-sol，High）审阅一轮后修订，两轮意见见 `research/codex-design-review.md`。第三版的改动标注在相应小节。用户 12-16 的裁定：

- 放弃“两次翻页之间让 owner 确认页码”（审阅第 1 条的建议），风险太大。
- 事件可用时，由翻页线程在跨页那一步同步读页码，不在回调里读。
- 轮询模式下，约每 300 ms 读一次页码；读不读由 C++ 在每次请求中给出标志，C# 不持久化这个标志；事件可用时，C# 忽略这个标志。

## 1. 根因与依据

见 `research/slowdown-experiment.md`：

- 停顿的根因：owner 用 `dynamic` 读 View，与直连 `View.Next` 并发；事件接收器会放大这种影响。卡顿只出现在 owner 读 View 的时候：33/520，而读其他对象 0/160、空闲 0/146。
- 实验 D：owner 让出 View 后，自动翻页 0/144 次停顿，对照组 3/144。
- 实验 F：翻页线程在 `Next` 返回后顺序读页码，0/144 次停顿。但每步都读会使推进速度降到约 0.55 倍（每次读取 p50 14 ms、p90 121 ms）。
- 节奏不均匀的原因：原生队列在“上一次未完成”时直接丢弃重复请求，间隔被量化为 33 ms 的整数倍。

## 2. 目标与边界

- 按钮长按连续翻页期间，没有秒级停顿；节奏约为 max(系统键盘重复间隔, `Next` 耗时)。
- 单击翻页、键盘、翻页笔、Office 原生翻页的行为不变。
- 长按期间跨页时，页码尽量跟随；墨迹不写到错页。
- 不替换 `dynamic`，不模拟按键，不改长按的起始延迟和重复间隔（已按系统键盘设置换算，本机为 500 ms / 33 ms）。

## 3. 连续按压：按钮端（PageControl）

- **按压令牌 `pressId`**：每次按下分配一个新的单调递增值。
- **进入连续**：长按的第一次**重复**被实际派发为“上一页 / 下一页”时进入。按下时的那一次触发不算，单击永远不会进入。
- **重复绝不变成“结束放映”**：重复派发前先判断方向动作；如果判定为 EndShow（到了末页）或其他不可重复的动作，就不派发，直接结束这次按压。现有代码在不可重复时只清零状态、仍然调用 `InvokeDirection`，这里要改。按下时第一次在末页触发的 EndShow，仍走现有的显式路径。
- **显式携带来源**：重复的派发要带上 `{pressId, repeat=true}`，沿 `InvokeDirection` → PPT 回调 → `QueuePptInputDirection` → 业务请求一路传递，不靠事后快照推断。调试延迟路径也要带上同样的令牌。
- **统一结束**：所有结束路径都调用同一个幂等的 `RetireContinuousPress(pressId)`，包括：
  - 松手、失去捕获、取消；
  - 隐藏、恢复或会话变化、工作区变化；
  - 白板切换、销毁；
  - 到达不可重复的动作。
  
  回调在 UI 锁之外执行。

## 4. 原生业务队列：会话绑定与单个待发槽

- 原生侧维护当前活动的 `pressId` 与按压时的放映令牌（`PptSessionToken`）。`RetireContinuousPress` 只在 `pressId` 匹配时生效，所以迟到的退出不会清掉新的按压。
- 非重复请求（单击）：保持现有语义，有页命令未完成时直接丢弃。
- 重复请求，在 `pptUiBusinessMutex` 下串行处理：
  - 如果有页命令未完成，就写入**单个**待发槽：只接受当前 `pressId`，同方向时覆盖，并记 `native-defer`。
  - 补发：页命令完成时（`CompleteRequest`），在同一把锁内清 outstanding，同时检查待发槽。满足以下全部条件才入队并重新置 outstanding，整个过程原子完成：
    - 槽内的 `pressId` 仍是活动按压；
    - 会话令牌仍有效（`MatchesPptSession`）；
    - 工作区代次仍有效。
    
    `navigationEpoch` 在真正入队时才分配。焦点前台上下文沿用原请求捕获的值。
  - 取消：`RetireContinuousPress` 在同一把锁内清空待发槽。
  - 待发请求在入队时固定为 Next 或 Previous，**不重新解析方向动作**，因此不可能变成 EndShow。
- 重复请求的完成与 EndShow 的 `requestId` 完成分开处理。
- **派发前复核**（第三版）：每次真正调用 PptCOM 之前，包括 Begin 返回之后，都要再核对一遍：按压仍是活动按压、放映令牌、工作区代次、服务器代次，以及是否正在停止服务。任一不符就不调用，并结束这次按压。
- 待发槽是纯原生逻辑。但为了让旧 DLL 完全保持现在的行为，**只在 QueryInterface 取得 `IPptCOMNavigation` 之后才启用**；取不到时，重复请求仍是丢弃语义。按验证步骤，它在第二阶段单独打开、单独测量。

## 5. PptCOM：新扩展接口 `IPptCOMNavigation`

追加独立的 IUnknown 接口（新 IID），不改 `IPptCOMServer` 的 vtable：

```text
int  BeginContinuousNavigation(long showSessionRevision, long bindingRevision, long pressId)
int  NavigateContinuous(long showSessionRevision, long bindingRevision, long pressId, bool next, bool readPage)
void EndContinuousNavigation(long pressId)
```

- 实际签名以 TlbExp 生成的 C++ 包装为准；64 位值用 `long`（C# 的 Int64），参照 `IPptCOMLogging`。
- 同一次构建产出的 DLL 与 TLB 一起同步到 `Inkeys/`。
- 原生侧对 `IPptCOMNavigation` 执行 QueryInterface：
  - 失败（旧 DLL）：重复请求仍走现有的 `NextSlideShow` / `PreviousSlideShow`，不让路、不读页；
  - 成功：重复请求改走 `NavigateContinuous`。
- 返回值：
  - `1`：已调用 Office；
  - `0`：场次、按压或状态不匹配，或者处于排空、服务停止中，未调用；
  - `-1`：Office 调用抛出异常；
  - `-2`：准入超时，本次未调用。
- **指针生命周期**：原生侧取得的 `IPptCOMNavigation` 指针，与取得它的那个服务器实例及其代次绑定。服务器重建、PPT 联动线程退出时释放，且一定在 `FreeLibrary(pptComModule)` 之前释放（`IdtMain.cpp` 退出路径）。

## 6. PptCOM：View 准入与让路（原子）

- 新增一把纯值锁 `viewAdmissionGate`（锁内不调 COM）。状态包括：
  - `continuousPressId`（0 表示不在连续模式）；
  - 场次与绑定；
  - `ownerViewInFlight`；
  - `navigationInFlight`；
  - `endRequested`；
  - 最近一次活动的时间。
- **owner 访问 View**（观察的 View 块、描述信息刷新（快速与完整）、批注刷新）：
  - 先在锁内执行 `TryEnterOwnerView`：如果处于连续模式，就返回 false，走让路分支；否则 `ownerViewInFlight++`。检查与登记一步完成。
  - View 块（包括所有 View 及其子对象的释放）结束后，执行 `ExitOwnerView`（计数减一并唤醒等待者）。
  - 让路时：观察沿用已发布的当前页，或第 8 节的交接值；描述信息推迟，保留请求；批注跳过。非 View 读取照常进行，以维持 Office 的应答节奏。
- **`BeginContinuousNavigation`**：
  - 在锁内核对场次与绑定，设置 `continuousPressId`。这之后 owner 无法再进入 View。
  - 然后在锁上 `Wait`，直到 `ownerViewInFlight == 0`，最多等 100 ms。等待发生在 `rootGate` 与会话 gate 之外。
  - 超时返回 `-2`，**保持连续状态，不重新开放准入**。原生侧本拍跳过，下一拍先复查按压是否已结束，再重试。
- **`NavigateContinuous`**：
  - 在锁内核对 `pressId`、场次与绑定，然后 `navigationInFlight++`。
  - 照现有直连规则执行：持 `rootGate`、锁内复核场次、具名取 View、调用 `Next`/`Previous`。
  - 按第 8 节决定是否读页，然后在 finally 中释放 View。
  - 释放完成后，在锁内 `navigationInFlight--` 并刷新活动时间。
  - 成功后照旧置位观察提示并唤醒 owner，让 owner 继续非 View 的观察。
- **`EndContinuousNavigation(pressId)`**：
  - 只对匹配的 `pressId` 生效。
  - 如果 `navigationInFlight > 0`，只置 `endRequested`，由最后一次翻页在释放 View 后完成退出。
  - 退出时清 `continuousPressId`，并唤醒 owner 补做：一次完整观察（含 View）、描述信息刷新、批注刷新。
- **超时兜底**：连续模式下，超过 1 s 没有活动，**且** `navigationInFlight == 0`，owner 就自行退出连续模式。翻页在途时，永远不会因超时提前开放准入。
- **显式命令优先**：结束放映、退出批注、激活、切换到幻灯片浏览等命令：
  - 原生侧在排队前先 `RetireContinuousPress`；
  - PptCOM 的 owner 执行这类命令前，若仍处于连续模式，就转入**排空**（见 §6.1），等在途翻页结束后再执行。等待超时时不放弃这条命令，留到 owner 循环的下一个安全点重试。
- 放映场次变化、绑定清理（FullCleanup）、换窗、服务停止时，转入**排空**并作废按压与交接值，同时唤醒所有在屏障上等待的线程。旧按压之后的调用会因场次或按压不匹配而返回 0。

### 6.1 连续模式状态机（第三版，回应第二轮审阅 #2、#3）

| 状态 | owner 能否进入 View | 能否发起新翻页 | 如何离开 |
| --- | --- | --- | --- |
| Idle | 能（登记 `ownerViewInFlight`） | 只走非连续路径 | Begin 成功 → Active |
| Active(pressId) | 不能 | 只接受匹配的 pressId | End、超时、显式命令、清理 → Draining |
| Draining | 不能 | 一律拒绝（返回 0） | `navigationInFlight` 归零（最后一次翻页在 finally 中释放 View 之后）→ Idle，并唤醒 owner 补做 |

- **不可撤回点**：`NavigateContinuous` 拿到 `rootGate`、并在锁内复核场次、按压和状态为 Active 之后，这一次调用就不可撤回了；在此之前的任何复核失败都返回 0，不调用 Office。
- **Begin 的复核**：屏障等待结束后，在锁内**重新**核对 pressId、场次、绑定、状态以及 `offSignal`，任一不符就返回 0，并回到相应状态。这样，迟到醒来的 Begin 不会在按压结束或重绑之后报告成功。
- 1 s 超时只把状态从 Active 转入 Draining，从不直接回到 Idle。只要还有翻页在途，owner 就进不了 View。
- 所有等待（Begin 的屏障、显式命令的排空）都在 `rootGate` 与会话 gate 之外进行；锁顺序仍是 rootGate → 会话 gate，且持有 `viewAdmissionGate` 时不再去取另外两把锁。

## 7. 墨迹与“等待”（第三版，回应第二轮审阅 #1）

- 不改单击翻页的等待语义。重复请求不发布请求级等待，沿用现状，实验 D 中没有出现“等待”。
- **原生墨迹门**：以 `(pressId, 放映令牌)` 为键。在 `BeginContinuousNavigation` 成功之后、第一次重复派发**之前**关闭，**整个连续按压期间保持关闭，与有没有事件无关**。
  - 原因：`MarkPagePending` 只改写最新的缓存快照，原生侧异步轮询，可能根本采不到 `Unknown`；轮询模式下，中途读到的页码如果以 Valid 发布，也会在按压中途重新放开墨迹。把门放在原生侧，并在整个按压期间关闭，就不依赖这些时序。
  - 代价：长按翻页期间，另一只手或另一支笔不能书写。这是边缘场景，可以接受。
- **页码显示与墨迹门分离**：按压期间，翻页线程读到的页码更新页码标签；绝不因此放开墨迹（书写）。
  - **显示跟随翻页**（用户 12-16 夜裁定，取代原先“不让 Draw3 在按压中途切换目标”）：按压期间，owner 提交的可信页（`Valid` + 稳定拓扑）照常发布为 Draw3 的演示目标，Draw3 显示该页已有的墨迹，与现状长按的显示效果一致；但输入在整个按压期间保持挂起，页面状态不发布为 `InkReady`，不转发墨迹回执。原因：若停在按下时那一页，那一页的墨迹会一直叠在后续幻灯片上，直到松手。
- **重新开放**：按压结束（Draining → Idle）后，owner 做一次新鲜的完整观察，并且走完现有的 Draw3/UI 回执之后，墨迹门才打开。仅凭缓存页码，永远不打开。
  - **补充（实施时确定）**：原生侧靠状态 JSON 中新增的 `continuousSettledPressId` 判断“新鲜的完整观察已完成”。它是本服务器实例内单调不减的值：某次按压进入 Idle 后，owner 完成补做的完整观察（含 View）与被推迟的描述信息刷新并发布之后，置为该 `pressId`。原因：`SlideShowSessionCache` 在内容不变时不推进 `stateRevision`，原生侧无法只凭修订号区分“松手后的新观察”和“按压中提交的页码”。原生侧在同一服务器代次内，看到该值 ≥ 本次 `pressId`，并走完 Draw3/UI 回执，才重开墨迹门；新按压覆盖旧按压时，用 ≥ 比较即可。
- **事件可信**（本次绑定已收到过 2013）只影响第 8 节的读页门控，不再参与墨迹安全的判断。若某个提供方漏发后续事件，只影响按压期间的页码标签，松手后的完整观察会纠正。

## 8. 跨页时的读页（翻页线程，顺序执行）

`NavigateContinuous` 在 `Next`/`Previous` 成功之后、释放 View 之前，在**同一线程**按以下规则决定是否读页（12-17 修订，依据测量轮实测与用户裁定）：

| 条件 | 是否读页 |
| --- | --- |
| 事件可信，且**上次读页以来**换页序号变过（收到过 2013） | 读。忽略 `readPage` |
| 事件可信，上次读页以来没有 2013 | 不读。忽略 `readPage` |
| 事件不可信或轮询模式，且 `readPage = true` | 读 |
| 事件不可信或轮询模式，且 `readPage = false` | 不读 |

- **为什么不是“本次调用期间收到 2013”**（第三版的写法）：实测 PowerPoint 在 `Next` 返回**之后**约 0.3 ms（p99 1.9 ms）才发 2013，且 `Next` 返回时 `View.Slide` 已是新页。按旧条件永远读不到。改为与“上次读页时的换页序号”比较后，跨页后的下一步就会读：普通页每步都读（实测每步都读时节奏仍为 p50 33 ms、p90 37 ms），动画页只在跨页后那一步读一次。
- “上次读页时的换页序号”：每次连续按压在 Begin 成功时记下当时的序号作为起点；每次决定读页时，把读之前捕获的序号记为新的起点。只由翻页线程读写（连续模式下翻页调用是串行的）。
- 读取内容：`View.Slide`（具名临时对象）→ `SlideIndex`、`SlideID`。用现有的 `dynamic` 访问器。**先释放 Slide，再释放 View**，每次取得恰好释放一次。
- 交接值**只含纯值**：页码、SlideID（可能为空）、场次、绑定。槽位只保留最新一次读数，owner 取走即清空；离开连续模式（回到 Idle）时清空。
- **不丢弃偏旧的值**（用户 12-16 晚裁定：“拿到的可能是旧页没问题……肯定会比抬手后再获取好”）：owner 提交前只核对**场次、绑定**仍相同、放映仍为 Active；不再比较会话观察代次。偏旧的值由下一次读页或松手后的完整观察纠正。场次或绑定变了（已不是同一场放映）才丢弃，记 `continuous-page-stale`。
  - 第三版曾按代次丢弃，实测本步自己随后到达的 2013 会推进代次，约 90% 的正确读数被丢，与用户裁定相反，已删除。
- 提交只更新页码标签（§7）。描述信息用稳定拓扑缓存加 SlideID 更新；SlideID、拓扑或 HWND 不可用时，**保留只有页码的退化发布**，不阻塞。
- **轮询节奏**（C++ 端）：同一次按压内，距上一次**被准入的**读页请求满 300 ms 后，下一次重复请求才带上 `readPage = true`。被拒绝或跳过的请求不算。
- 松手后的完整观察，兜底长按期间的外部换页（例如有人按了键盘）、最后一步的跨页，以及换场时被丢弃的结果。

### 8.1 结束屏（用户裁定：不做保护）

- 第二轮审阅指出：连续模式下 owner 让出 View，识别不到结束屏，长按一路推下去，可能越过结束屏并退出放映。
- **用户 12-16 裁定：这是可以接受的正常行为。** 自 2026-12-15 起，结束页是可绘制页，Inkeys 不再拦截从结束页继续 `Next`（见 `native-session-ui3.md`），墨迹有自动恢复，不需要像 Inkeys2 那样拦住放映退出。
- 因此不在最后一页读 `View.State`，不设结束屏标志，也没有专门的返回码。读 `Slide` 失败（例如已在结束屏）时，本次不交接页码；松手后的完整观察会照旧把结束屏发布为 `-1`。

## 9. 合同变更（spec）

- `ppt-interop/com-contract.md`：
  - 新接口 `IPptCOMNavigation` 的 ABI 与旧 DLL 退回规则；
  - View 准入锁与让路规则；
  - 直连例外扩展：连续模式下可以在 `Next` 之后顺序读 `Slide/SlideIndex/SlideID`，按第 8 节的门控；
  - 连续模式的生命周期：进入屏障、结束、超时、显式命令优先、场次变化清除。
- `ppt-interop/native-session-ui3.md`：
  - 按压令牌与统一结束；
  - 重复绝不变成 EndShow；
  - 单个待发槽（只对重复生效，串行补发与取消）；
  - 轮询模式下按压期间暂停墨迹；
  - 300 ms 读页节奏。

## 10. 兼容与风险

### 10.1 用户的两个重点（第二轮审阅已确认方向）

- **COM 注册损坏时仍可用**：
  - 发现 Office 仍靠 ROT，访问仍靠 `dynamic`；新增的读取（Slide、SlideIndex、SlideID）也都走 `dynamic`。
  - `IPptCOMNavigation` 是 Inkeys 自己的进程内接口，和现有的两个扩展接口一样，靠 QueryInterface 取得。调用方和对象都在 MTA 中，CLR 的 COM 包装对象可以直接调用，不需要代理或存根，所以不依赖注册，也不用改 manifest。跨套间使用不在本设计范围内。
  - 事件绑定失败时自动走轮询（§7、§8），HWND 为 0 时用只有页码的退化发布。
  - 阶段一实机要覆盖“无事件”和“HWND = 0”两种路径，用临时测量开关模拟，测完还原。
- **退出后不残留 POWERPNT / WPP 进程**：
  - 新增的 Office 引用只有翻页线程上的 View、Slide 临时对象，按“先子后父、各释放一次”在 finally 中释放；交接值只含纯值。
  - 服务停止、重绑、FullCleanup 时，连续状态转入排空，作废按压、交接值和待发槽，并唤醒所有等待者；任何等待都有上限，并检查 `offSignal`。
  - `FullCleanup` 等 `rootGate` 的时间，最多多出一次在途翻页的读取。`offSignal` 无法中断一次已经开始的 Office 调用，这与现状相同。
  - 原生侧的接口指针在 `FreeLibrary` 之前释放（§5）。
  - 事件连接点的退役规则保持不变。注意现有限制：如果 `Unadvise` 持续失败，有限次重试后仍可能保留连接。
  - 实机要分别用 Office 和 WPS 验证：放映结束后、Inkeys 退出后，都没有残留进程。

### 10.2 其他风险

| 项 | 处理 |
| --- | --- |
| 旧 DLL | QueryInterface 失败就走现有路径，待发槽也不启用，行为与现状完全一致 |
| WPS 或不发 2013 的提供方 | 只影响按压期间的页码标签；墨迹门在整个按压期间都是关闭的 |
| 准入超时 | 本拍跳过，保持让路，下一拍重试 |
| 长按很久 | 批注和描述信息只是延后，松手后补做 |
| 跨页那一步变慢 | 只在跨页或每 300 ms 一次读页的那一步，多出约 14 ms（p90 约 120 ms） |
| `dynamic` 的固有代价 | 只在连续翻页这个场景规避，长期方向见 spec |
| 2013 是否在 `Next` 返回前到达、`Next` 返回时 Slide 是否已是新页 | 12-17 测量轮已实测：2013 在返回后约 0.3 ms 到达，返回时 Slide 已是新页；读页条件已按 §8 修订 |

## 11. 回滚

- 原生侧不进入连续模式（不调用 Begin，重复仍走 `NextSlideShow`），就完全回到现状。
- 待发槽可以独立关闭，恢复丢弃语义。

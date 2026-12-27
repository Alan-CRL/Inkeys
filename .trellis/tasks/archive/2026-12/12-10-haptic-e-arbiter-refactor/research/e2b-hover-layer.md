# E2b 悬停层屏蔽：实现记录（W7–W8）

依据：design §5.2、§10.3、§10.5（W7 增补）；E2a 基线见 `e2a-transition-table.md`。本文件记录实现取舍、前置裁定与覆盖边界。

## 0. 前置裁定（12-11，用户选“先实现，开窗等我”）

- **A-P 组（P1–P3、S27 原生变体）降级为代码审查，不补录**。理由：这些场景只在 WindowController 的 Pointer 后端分支上与 RTS 不同；接触最终同样经协调器 `PublishDown/Up/Cancelled` 进入 DC，经过的 DC 调用点（B2–B4、M4/M5）已在 Tier A 录制。E1、E2a 没有改 WC 的接触路径。E2b 在 WC 只做一处只增不改的改动：WndProc 悬停样本另外发布到可信通道（§1.2）。补录需要更多 WC 测试缝，还会引入时序不确定性，收益低。
- **B-W 组（S7f、W3-a、S33 恢复）与 E2b 前置（S16、S38、N1、W7-a 白板部分）推迟**：要么开窗，要么需要真实 provider 或 Host 夹具。等用户在场时一并录制（开窗前清空桌面，结束后还原）。录制顺序：先在 E2a 代码上录前置基线，再切回 E2b 核对白名单。代码切换只在临时副本中进行，不动工作区。
- 不开窗部分：Tier A 用轨迹接缝替换层命中与上层提交键（§3），覆盖 W7 的仲裁器决策；W8（Claimed 停止）要求真实 provider 认领，Tier A 不可达，归 S16/S38。

## 1. 数据源

### 1.1 只读层命中

`TargetInputRouter::ScanLayers` 是私有 const helper：自顶层扫描，先 `RejectWithdrawn` 再看已提交可见块，最后 `HitTest`，遇到首个撤下拦截或首个命中即停止。`Hover`、`RouteDown` 改为调用它。扫描顺序、可见性判定、HitTest 来源参数（Hover 传 `MouseLeft`，RouteDown 传接触设备）与原代码一致。新增的 `HitLayerReadOnly` 只返回 Canvas / Control / Withdrawn，不写 `hover_`、不调 `provider->Hover`、不预约。

### 1.2 可信悬停样本通道

`WindowController::trustedPenHover_` 是独立的 `DrawingCursorSampleMailbox`，在 `PublishPenCursorSampleImpl` 的同一把锁内、沿用来源替换**之前**判定是否写入。写入条件：来源已知、`!inContact`、`cursorId != 0`，且样本来自 RTS（空中包），或来自 Pointer 模式下已取得笔信息的 WndProc 样本（`trustedPointer`）。RTS 模式的 WndProc 样本来源未知，只能沿用 `lastKnownPenSource_`，因此不写入，也就覆盖不了可信样本。通道只在窗口替换或销毁时清空，不随接触结束清空（Up 后沿用路由层，§2.3）。唤醒沿用现有的光标渲染请求：悬停样本变化本来就会唤醒绘制线程。

## 2. 仲裁器状态

- `hoverLayer_ ∈ {Unknown, Canvas, Control}` 与所属笔 `hoverCursor_`；只有与绑定笔（`canvasPointer_.cursorId` 或新范围的 `pointer.cursorId`）相同时，Control 才生效。Unknown 视同 Canvas。
- `presetActive_`：最近一次 Tick 之后没有 Stop / Detach。全部连续反馈命令经 `Tick` / `Stop` / `Detach` 三个私有函数，状态与命令同步更新。
- `presetWithheld_`：预设因 Control 未发出或已停止。回到非 Control 层时只恢复这种预设：B3 之后 E2a 本来不预设，这里也不预设，避免把白名单外的行为一起改掉。

### 2.1 更新触发（每个触觉段至多一次命中）

`RefreshHoverLayer` 在 B8 之后、取范围请求之前调用。去重键为（样本坐标、cursorId、上层提交键），键不变就不重新命中，静止样本命中 0 次。上层提交键是有命中提供者的层（ShapeEditor、Controls）的已提交代际与可见性的哈希；光标层不参与，避免随指针重绘触发重查。

清除：Leave → Unknown，并记下当时的样本序号，此后不再采信序号不大于它的样本；样本无效、不可信或缺失 → Unknown（路由沿用期间除外）。

### 2.2 层边沿（`ApplyHoverLayer`，W7）

在 B15 与 #9 之后执行。前提：已绑定，不在 Click 保护期，没有笔接触，也没有未结束的合格笔划（书写波形归 B13 管）。
- 层为 Control 且 `presetActive_` → Stop（B24），保留绑定，置 `presetWithheld_`。
- 非 Control 且 `presetWithheld_`，门禁与绘制开关允许 → 按当前工具 Tick（B25）。

B12、B15、#9（B23）一律经 `TickPreset`：层为 Control 时只登记绑定、不 Tick；若已有预设在生效，先 Stop（B24）。

### 2.3 路由复核（`OnRouteResult`，W8）

DC 在 Pen 的 `RouteDown` 返回后调用：路由可能回收记录，所以笔身份在路由前读取，并且只采信 recognition 不为 Unknown / Conflict 的来源。Canvas 与 Claimed 都会记入悬停层并置 `hoverRouteHold_`，一直沿用到该笔 qpc 晚于本次 Down 的可信空中样本出现（接触期间可信通道不会更新）；沿用结束时强制重新命中。B26 的条件：Claimed、同笔、已绑定、范围代际未变、`presetActive_`、无未结束的合格笔划、不在保护期（r1 修订，见 §6）。Claimed、同笔、已绑定、`presetActive_`、不在保护期 → Stop（B26）。Rejected 不通知。

## 3. Tier A 测试接缝

`ITraceSink::HoverLayersForTest` / `HoverHitForTest` 有默认实现，返回 false 即走真实路由；生产环境 `trace_` 为空。录制器启用接缝后，用测试矩形应答命中，并为每次命中记一行 `hover hit x,y -> ...`，可直接核对“每段至多一次、静止 0 次”。`RouteClaimedForTest` 把下一次 Pen 路由的触觉通知标为 Claimed，只影响 `OnRouteResult`，不改路由。环境变量 `INKEYS_HAPTIC_TRACE_HOVER_CANVAS=1` 让命中恒为 Canvas，此时仲裁器不会进入 Control，命令序列即 E2a 行为，用作白名单对照。

## 4. 场景

| 场景 | 内容 | W |
| --- | --- | --- |
| W7a | 画布预设 → 悬停到控件（B24 Stop）→ 同坐标重复样本与空唤醒（不再命中）→ 回画布（B25 Tick）→ 书写 | W7 |
| W7b | 先悬停于控件再 Enter（B12 只登记绑定）→ 回画布恢复 | W7 |
| W7c | 悬停于控件时换工具（B15 不预设）→ 回画布按新工具恢复 | W7 |
| W7d | 悬停于控件时绘制震动关、重开（B15 不预设）→ 回画布恢复 | W7 |
| W7e | 静止笔下控件上屏（B24）、撤下（B25）；空唤醒不重复命中 | W7 |
| W7f | 不变断言：不可信样本、异笔样本、Leave 后的旧样本不改变命令 | 不变 |
| W7g | A 在控件上已停止预设，B 笔的样本不恢复 A；A 回画布才恢复（r1） | W7 |
| W7h | 屏蔽期间在画布书写，Up（B3）后回画布不恢复（r1） | 不变 |
| W8a | 接缝 Claimed 通知 → B26；迟到的 Down 前样本与异笔样本不解除沿用；Up 后同笔首个空中样本解除并重新命中（r1） | W8 |
| S16 / S38（推迟） | 真实 provider：悬停于按钮、Down Claimed（B26）、Click | W7、W8 |

## 5. 已知局限

- 提供者的命中状态摘要（`HitStateKey`）只覆盖已知会影响命中的字段。白板主栏布局在同一受理代际内变化时（理论上不应发生），要等下一个新坐标样本才会重新命中。
- 笔固件在接触瞬间自行开始书写波形：悬停判为 Canvas、实际落在控件边缘时，可能先短震再被 B26 停止（design §5.2 接缝局限，需实机）。
- Enter 与首个可信样本的先后取决于线程时序：范围请求先到时层仍为 Unknown，B12 照常预设，下一段命中 Control 后由 B24 停止。

## 6. Codex 阶段审核 r1 的处理（`codex-e2b-stage-review-r1.md`，未通过）

| 审核项 | 处理 |
| --- | --- |
| 1 Router 等价 | 已确认，无改动 |
| 2 单槽被异笔覆盖、`Conflict` 来源可写入 | WC：冲突来源一律不收；RTS 样本还须来源已识别（Unknown 的 cid 未与 Pointer cursor 对照）。仲裁器：已绑定时其他笔的样本直接忽略，既不改变绑定笔的层，也不解除路由沿用 |
| 3(a)(b) 异笔样本触发 B25 | 同上；回归 W7g |
| 3(c) B3 后仍可能 B25 | B3、B20 停止时清掉恢复资格（`presetWithheld_`），与 E2a 一致：Up 之后到下一次范围请求之前不预设；回归 W7h |
| 3(d) B26 停掉书写波形、不核对范围代际；B24 无笔划门禁 | B13 改走 `TickStroke`，不算悬停预设，B24/B26 停不到它。B26 额外要求范围代际未变、无未结束的合格笔划（`OnRouteResult` 接收环境）。`TickPreset` 在书写中照原样 Tick，不屏蔽 |
| 3(e) 路由沿用吞样本、异笔解除、旧键残留 | 沿用起点改为 Down 的 qpc：只有同笔、qpc 晚于 Down 的可信空中样本才结束沿用，结束时作废去重键并强制重新命中。改掉了 r1 之后自己加的“首次读取即记为起点”（`hoverRouteAdopt_`），它正是吞掉样本的原因；回归 W8a |
| 3(f) 读取失败清键；键缺目标 / 绑定代际 / provider 状态 | 读取竞争失败时保持现状。键增加后端绑定代际（`backendGen_`）、目标窗口（primary、workspace、generation），以及 `TargetInputRouter::HitStateKey()`：各提供者新增 `IInputHitProvider::HitStateKey()`，白板控件取可见、撤下命中是否存在、受理代际与翻页代际，形状浮条取提交代际与会话 |
| 4 `Tick` 忽略返回值、B13 记为预设 | 预设 Tick 与 B25 以后端返回值决定 `presetActive_`；B13 见 3(d) |
| 5 延期 | 接受；W8 的仲裁器转移由 W8a 经测试接缝覆盖：`ITraceSink::RouteClaimedForTest` 只把触觉通知标为 Claimed，不改路由。真实认领仍归 S16/S38 |

## 7. Codex 阶段审核 r2 的处理（`codex-e2b-stage-review-r2.md`）

r1 阻塞已关闭。剩余反例：A 绑定期间 B 的控件样本被忽略，同段内绑定换到 B 后 `TickPreset` 用的是未判定的层。处理：`TickPreset` 遇到与当前悬停层所属笔不同的笔（且不在路由沿用中）时，先用通道当前样本补判一次（`AdoptHoverFor`：样本须为该笔、有效、晚于 Leave）。单槽通道里只有一个样本，命中仍每段至多一次。回归 W7i：常规换笔时 B8 先解绑，由 `RefreshHoverLayer` 判定；补判覆盖的是范围请求在本段读取代际之后才发布的竞态，确定性夹具构造不出这条时序，由代码审查覆盖。

## 8. Codex 阶段审核 r3 的处理（`codex-e2b-stage-review-r3.md`）

- 同段两次命中：`RefreshHoverLayer` 每段只读一次通道，把有效样本存入 `hoverSectionSample_`；`AdoptHoverFor` 只用这个样本，不再读通道，且本段已命中过就跳过（`hoverHitThisSection_`）。本段读不到新笔样本时层为 Unknown，照原样预设，下一段命中后由 B24 修正，属于 §5 已登记的时序局限。
- A 的路由沿用阻挡 B：沿用只属于沿用所属的笔。通过绑定过滤的其他笔样本（换绑后，或未绑定时）会结束沿用并重新命中；换绑补判同样结束旧笔的沿用。回归 W7j（A Claimed、Up 后无新样本，B 悬停于控件并进入 → B12 只登记绑定）。

## 9. Codex 阶段审核 r4 的处理（`codex-e2b-stage-review-r4.md`）

r3 两项已关闭。新阻塞：A 未绑定、仍按住已认领的控件时，B 的样本提前结束 A 的沿用，A 的范围请求随后得到预设。处理：路由沿用从悬停槽中独立出来（`routeHold_{cursor, downQpc, claimed}`）。`HoverOnControl(c)` 先看 c 是否有自己的沿用，其他笔的样本只更新悬停槽；沿用只由所属笔 qpc 晚于 Down 的可信样本或 Leave 结束。换绑补判对处于沿用中的笔不生效。原阻塞路径在 Tier A 不可构造：接缝的 Claimed 通知必然建出真笔划，书写中 `TickPreset` 照常 Tick；选择模式开关、取消抬笔这类解绑路径都伴随 Leave。因此由代码审查覆盖。W7k 记录了相邻路径：Leave 结束沿用后按悬停槽判定。

## 10. Codex 阶段审核 r5 的处理（`codex-e2b-stage-review-r5.md`）

r4 已由构造关闭。剩余边界：沿用所属的笔离开时，若既无 Leave 也无后续可信样本，沿用不会结束（不产生可信样本的设备上会永久扣住预设）。处理：新增两个结束条件。一是取到沿用所属笔的**非接触**范围请求（`!pointer.inContact`），说明笔已抬起并重新悬停；仍在接触中的请求保留沿用，r4 场景不受影响。二是可信通道清空（样本无效）。回归 W7l：A 沿用 Claimed、抬笔，以新 pointer、同 cursor 重新进入，无可信样本 → 沿用结束，B12 照常预设。

## 11. Codex 阶段审核 r6 的处理（`codex-e2b-stage-review-r6.md`）

- 旧范围请求提前结束沿用：`RouteHold` 记录路由时的范围代际（`env.PointerRevision()`）。只有代际大于该值的非接触同笔请求才结束沿用，即路由之后新建的范围（重新进入）。路由前入队的请求、Begin 重投的旧范围，代际都不会更新。W8a 恢复为 r5 的轨迹。
- 空邮箱读出 `valid=false` 时清掉沿用：删去“样本无效即结束沿用”这一条（目标窗口替换时由该笔的新范围或 Leave 结束）。
- W6e 段数 2→1：第 2 步“进入空闲等待前的收尾轮数由帧调度决定”（E2a 测试自身的注释），属于不确定计数。该步改为不计段数（本步无轨迹行），W6e 基线需同步更新。

## 12. Codex 阶段审核 r7 的处理（`codex-e2b-stage-review-r7.md`）

- 异笔 Leave 结束沿用：Leave 不带笔身份，不再结束路由沿用。沿用所属笔回来时，Leave 已清除旧范围，必然新建范围（代际更新、非接触），由重入规则结束沿用。回归 W7n（A 沿用中，B 进入并离开，A 的接触中新范围 → 只登记绑定）。
- 重入后沿用旧命中：`EndRouteHoldOnReentry` 在结束沿用时作废去重键，把该笔仍留在通道里的旧样本标为不再采信，并清除该笔的悬停槽，新的层只由重入后的可信样本决定。回归 W7m（Down 前样本命中控件，Claimed 抬笔后重入画布、无新样本 → B12 照常预设）；W7l 因此不再在下一段重新命中旧样本。
- 基线同步：在阶段批准后一次冻结（W6e 更新，W7*/W8a 新增）。

## 13. Codex 阶段审核 r8 的处理（`codex-e2b-stage-review-r8.md`）

r7 两项已关闭。剩余反例：Leave 与另一支笔（或重入笔）的新样本在同一段处理时，Leave 分支会把新样本一并作废。处理：Leave 只作废上一段已经见过的样本（`hoverSeenSeq_`）；本段新到的样本可能发布于 Leave 之后，照常判定。回归 W7o：A 的 Leave、B 在控件上的样本、B 的范围请求同段处理 → B 命中控件，B12 只登记绑定。代价：Leave 前、上一段之后发布的离开笔样本也会被判定一次，影响只限于该笔再次绑定前的悬停槽，由其后续样本修正。

## 14. Codex 阶段审核 r9 的处理（`codex-e2b-stage-review-r9.md`）

r8 已关闭。新反例：A 在 Leave 之前发布的控件样本到 Leave 那一段才首次读到，越过了序号门槛，之后 A 重入时被误扣预设。根源是序号区分不了 Leave 前后的样本，§13 的做法因此作废，改为按时刻判定。`CanvasPointerMailbox` 新增可选的 QPC 时钟（`WindowController` 注入 `QueryHapticLeaveQpc`），`ClearRange` 时记录 `leaveQpc_`；仲裁器消费 Leave 时读取 `PointerLeaveQpc()`，qpc 不晚于 Leave 的样本一律不再采信，晚于 Leave 的照常判定。悬停样本与 Leave 同为 QPC 时间域。回归 W7p（A 的控件样本未及读取即 Leave，A 以新范围重入画布、无新样本 → B12 照常预设）；W7o 不变。

## 15. Codex 阶段审核 r10 的处理与跨线程时序契约（`codex-e2b-stage-review-r10.md`）

- Leave 标志被同段的 `TakePointer` 清掉、该次 QPC 漏记：每段都读取 `PointerLeaveQpc()`，不再依赖 Leave 标志；截点推进时作废去重键。
- 跨线程处理顺序与物理顺序不一致（RTS 解包与 `ClearRange` 不同线程；`Begin` / `End` / `Reset` 也会推进截点）：这是单槽全局通道的固有局限，不再逐个时序打补丁，改为明确以下契约，作为 E2b 的验收边界。

**悬停层时序契约**
1. 悬停层只是接触前的预设判断，不是安全屏障。笔真正接触控件时，路由判定为 Claimed，B26 无条件停止预设（同笔、已绑定、预设在生效、无书写、不在保护期），这是最后一道防线。固件在接触瞬间自启的波形属于 design §5.2 已登记的接缝局限，需实机确认。
2. 判定只依据通道里最新的可信样本。跨线程顺序造成的误判（误预设或误屏蔽）会在该笔下一个可信样本（序号前进、qpc 晚于截点）到来时纠正：截点或绑定变化会作废去重键，新样本必然重新命中。
3. 误判只影响预设，不影响书写（B13 不受悬停层控制）、Click（保护期内悬停层不发命令）或绑定。
4. 不会永久卡住：路由沿用由所属笔晚于 Down 的样本或重入新范围结束；预设屏蔽由回到画布（B25）、抬笔（B3/B20）或解绑结束；每次清除范围都会推进代际并触发 B8 解绑。

在此契约下，r10 指出的第二类时序（另一支笔的样本早于 Leave 处理入槽而被判旧，或静止笔遇到 `Begin` / `End` / `Reset` 截点）属于第 2 条：只影响该笔下一个样本到来之前的那一段预设。

## 16. Codex 阶段审核 r11 的处理（`codex-e2b-stage-review-r11.md`）

r10 第 1 项已关闭；r11 把几类短暂误判列为契约内可接受的局限。违反契约的一处由两个缺陷叠加而成：
- `EndRouteHoldOnReentry` 作废了该笔晚于 Down 的样本：改为只作废 qpc 不晚于 Down 的旧样本。回归 W7q：用 TakeLeave 标记处的分支屏障复现 Codex 的顺序（B 绑定、A 沿用中，A 的控件样本先到，A 的重入范围在本段读过代际之后才入队）→ B8 不解绑，补判命中控件，B12 只登记绑定。
- 同坐标的新可信样本不唤醒空闲的绘制线程，契约第 2 条在静止笔上不成立：绑定笔的悬停层未判定时（无样本、样本被判旧、通道里是别的笔），仲裁器每段调用 `WantFreshHoverSample()`，`WindowController` 置原子标志；下一次可信样本发布时唤醒绘制线程一次并清除标志，不会对静止笔的每个包都唤醒。

## 17. Codex 阶段审核 r12 的处理（`codex-e2b-stage-review-r12.md`）

r11 已关闭；契约内局限同 r11。剩余阻塞：补醒请求与样本发布之间会丢唤醒（经典的 lost wakeup）。处理：采用 Dekker 式握手。发布方是“`trustedPenHover_.Publish` → seq_cst 栅栏 → 交换标志”；请求方 `RequestTrustedHoverWake(seenSequence)` 是“置标志 → seq_cst 栅栏 → 复查通道序号”，序号已超过本段读到的值（`hoverSeenSeq_`），且能抢回标志时，立即调用 `RequestControlWake()`。两侧各有一道栅栏，至少一方会看到对方的写入。`RequestControlWake` 只对协调器做原子发布，可在绘制线程调用。

## 18. Codex 阶段审核 r13：通过（`codex-e2b-stage-review-r13.md`）

r12 的丢唤醒已关闭（两种顺序都能唤醒）。其余均为 §15 契约内的时序：本段读取样本后才发生 Leave；范围请求先于新的可信样本到达；全局截点把另一支笔的样本暂时判旧。**E2b approved — yes。** 基线冻结：W6e 更新（第 2 步不计段数），W7a–W7q、W8a 新增；88 个 E2a 场景不变。

## 19. 开窗场景降级（12-11 用户裁定）

B-W/B-H 触觉轨迹场景（S7f、W3-a、S33 恢复、S16、S38、N1、W7-a 白板部分、真实 W8）不再建夹具。理由：建夹具需给 Host 加测试缝（录制后端、轨迹接收器、可信笔接触标志、保存屏障），并把录制器移出 DC 编译单元，工作量大，且要反复开窗；仲裁器在真实控件下的决策逻辑已由 Tier A 接缝场景覆盖；真实控件与真笔的整合及震动手感只能实机验证。改由 `realdevice-checklist.md` 实机验证。开窗回归自检已通过：`--draw3-hidden-test`、`--draw3-shape-focus-hidden-test`、`--draw3-whiteboard-window-test`。

# 设计：已接纳按压不受例行画布准备影响

## 根因（已由日志和代码确认）

1. **Draw3 每页报一次"恢复中"**：每换一个放映目标页，Draw3 先发布 `CanvasRecoveryStatus::Recovering`（恢复债务），新页成功呈现后再发布 `None`（`Draw3.DrawingController.cpp:32577-32589`、`:38625-38632`）。
2. **层层转发到控件**：Host 给它赋予新的修订号（`Draw3.Host.cpp` 的 `RetireRecoveryForDesiredLocked`）。原生侧把它投影为 `PptRecovery::Kind::Recovering`（`Ppt.Recovery.h` 的 `Project`），再发布到 PageControl 的 `publishedPpt.recovery`（`IdtPlug-in.cpp:1541-1545`、`Ppt.cpp:362-376`）。窗口长度：实测 p50 10 ms、最长 27 ms。
3. **PageControl 把它算进按压身份**，有四处：
   - a. `NativePointerCurrent`（`PageControl.cpp:3402-3410`）比较 `input.pptRecovery == ppt.recovery`。窗口线程的 50 ms PointerTimer（`:3674-3691`）一旦判定不一致，就投递 WM_CANCELMODE。**实测 4 次全部走这一条。**
   - b. `CommitInputPresentationLocked`（`:513-521`）的输入语义身份包含 `pptRecovery`。窗口期内只要有一帧提交，语义修订号就会跳变，于是 a 的语义比较失败。
   - c. worker 的 WM_MOUSEMOVE（`:3012-3016`）比较 `pressedPptRecovery != livePpt.recovery`，不等就取消。
   - d. `AssignLoadState` 在 Recovering 时把三个按钮设为不可交互（`:1058-1061`）。命中测试随之返回 0（`Bar.Scene.cpp:755`、`UI3.Button.cpp:791`），worker 的 Move 因 `sameDirectionHit=false` 停止长按，并把场景按压视觉放开（`:3054-3070`）。触摸 Move 频繁，这条更容易触发。

## 方案

### 1. 按压身份里的恢复状态归一化（处理 a/b/c）

在 `PageControl.cpp` 匿名命名空间内新增一个纯函数（不进 `.cppm`，避免模块导入方重编）：

```cpp
// 每次换页 Draw3 都会先报"恢复中"、呈现后清除；这是例行页面准备，不属于已接纳按压的身份。
// 真实故障（冲突/读取/显示/终态失败）仍参与身份，照旧取消按压。
[[nodiscard]] constexpr PptRecovery::State PressRecoveryIdentity(const PptRecovery::State& value) noexcept
{
    return value.kind == PptRecovery::Kind::None || value.kind == PptRecovery::Kind::Recovering
        ? PptRecovery::State{} : value;
}
```

用在三处"按压是否仍有效"的判断上：

| 位置 | 现状 | 改为 |
|---|---|---|
| `CommitInputPresentationLocked` `same`（`:518`） | `previous.pptRecovery==pptRecovery` | 两边都套 `PressRecoveryIdentity` |
| `NativePointerCurrent`（`:3409`） | `input.pptRecovery==ppt.recovery` | 同上 |
| worker WM_MOUSEMOVE（`:3014`） | `state.pressedPptRecovery!=livePpt.recovery` | 同上 |

`inputPresentations[].pptRecovery` 与 `state.pressedPptRecovery` 仍然**保存原始值**，供下面这些照旧使用原始比较的地方用：
- WM_LBUTTONDOWN 准入（`:3098-3100`，`committed.pptRecovery != livePpt.recovery` 时拒绝）：新按压在恢复状态变化期间仍被拒绝；
- WM_LBUTTONUP 点击判定（`:3207`）：方向键的动作在 Down 时已经执行，Up 只决定页码/重试按钮是否激活；
- `InvokePptPreview` 的 `CanRetry`。

语义修订号也用于拒绝"排队中、跨了业务页面"的 Down。归一化后，例行 Recovering 不再推进语义修订号，但 Down 处理器另有原始的 `pptRecovery` 比较兜底（`:3098-3100`），准入边界不变。

### 2. 例行准备期间暂停 Move 的命中判定（处理 d）

worker WM_MOUSEMOVE 在拖动处理之后、长按命中判断之前，加一个判断：

```cpp
// 例行页面准备（Recovering）期间按钮暂时不可命中；已接纳的按压不据此判定为移出，
// 准备结束后的下一次 Move 再按真实命中判断。
if (state.pointerActive && livePpt.recovery.kind == PptRecovery::Kind::Recovering) return;
```

- 只在**已接纳按压期间**生效；悬停（没有按下）照常更新。
- 拖动（`dragPending/dragging`）在这一行之前已经处理完，不受影响。
- 代价：恢复中期间，按住时的悬停/按压视觉不更新，长按也不会因移出按钮而停止，直到准备结束后的第一次 Move。例行窗口约 10–30 ms，用户察觉不到。若出现长时间的真实"恢复中"（重试循环），长按会继续翻页，这与现状一致：长按 tick 和 `InvokeDirection` 本来就不检查恢复状态。

不选"只看几何的命中"：被禁用按钮的命中测试直接返回 0，要做几何命中就得给 `Bar.Scene` 加模块接口，改动面更大。

### 3. 不改动

- Draw3 的恢复债务协议、原生 `Project`、`PagePresented` 回执门控：改动会牵涉页面就绪协议，风险高。
- `AssignLoadState` 对 Recovering 锁定按钮：新按压在页面准备期间被拒绝，这是设计要求。
- PointerTimer 本身、捕获、触摸路由、WM_MOUSELEAVE 处理。

## 规范

在 `.trellis/spec/ppt-interop/native-session-ui3.md:57` 末尾补一句：同会话换页时 Draw3 例行发布的 `Kind::Recovering`（恢复债务，呈现后清除）不属于已接纳按压的身份，不能取消按压或停止长按；新按压准入与真实故障类恢复状态照旧。

## 风险

- 窗口期内松手：`acceptInput` 为 false，方向键不受影响；页码按钮这一次点击会被丢弃。与现状相同。
- 真实故障发生在按住期间：故障类身份变化，按压照旧取消。
- 触摸：同样走 PointerTimer 和 worker，修复对触摸同样有效；触摸路由的代次与取消逻辑不变。

## 独立审查后的修订方案（用户 12-16 已批准）

Codex 独立审查（gpt-6.2-sol，High）判定"需要修改"。Claude 逐条读码核实，全部成立：

| # | 问题 | 核实 |
|---|---|---|
| P1-a | 方案 §2 的提前返回按**实时**恢复状态判断。命中采样却来自**已提交帧**，比实时状态最多晚一帧：恢复清除后的十几毫秒里，Move 仍可能采到 `hit=0`，而此时提前返回已不再触发，长按照样被停止。 | 成立。`SamplePointer` 读 `committed`（`Bar.Scene.cpp:1323-1333`），实时恢复状态读 `publishedPpt` |
| P1-b | 归一化之后，"例行恢复帧提交"不再推进语义修订号。于是一个在正常帧里采到 `NextWidget`、排队等待的 Down，在恢复帧提交后被消费时，三道校验都能通过（原始恢复状态两边都是 Recovering），用排队时的按钮 ID 照样翻页。临近末页时，这一下可能被解释成"结束放映"。修复前，语义修订号跳变恰好把它拒掉了。 | 成立。design §1"原始比较足以兜底"漏掉了恢复帧已提交的情况 |
| P2 | 恢复期间指针移到其他按钮上停住，提前返回会把这次移出丢掉；恢复结束后也未必还有 Move，长按会继续翻页。`Project` 把真实故障的 `Retrying` 也映射为 `Kind::Recovering`，这个窗口可能持续整个自动重试阶段。 | 成立 |
| P2 | 离屏测试没有覆盖上面两种排队时序。 | 成立 |

修订：

1. **方案 §1 保留**：PointerTimer、语义修订号和 worker Move 身份三处使用归一化身份。
2. **用几何判定替换 §2 的提前返回**（解决 P1-a 与 P2）：
   - 给 `BarPageSurface` 新增一个加锁的只读查询 `bool CommittedButtonContains(BarSurfaceButtonId id, POINT logical) const noexcept`。它在已提交命中帧里按按钮几何判断，**忽略 enabled、要求 visible**，坐标口径与 `HitButton` 相同。这是新增成员函数，不改类布局，导入方按接口变更正常重编。
   - worker WM_MOUSEMOVE 中，对已接纳的方向键按压，若 `hit==0` 且点仍在原方向键几何内，就把本次命中视为原方向键：长按判断与 `ApplyPointer(Move)` 都使用这个命中。指针真的移到别处（几何外，或命中了别的按钮）时照常停止。不再依赖恢复状态是否仍为 Recovering。
   - 不用现有 `Layout()`：它读的是渲染线程的候选帧，并且不加锁，worker 调用会产生数据竞争。
3. **WM_LBUTTONDOWN 增加准入条件**（解决 P1-b）：已提交帧的原始恢复状态为 `Kind::Recovering` 时，拒绝落在按钮上的 Down（与 `AssignLoadState` 在 Recovering 时锁定全部按钮一致）。背景拖动不受影响。
4. **测试**补三个排队时序用例：
   - 正常帧采样的 Down，在恢复帧提交后消费 → 被拒绝；
   - 恢复帧采样的 `hit=0` Move（点在方向键几何内），在恢复清除后消费 → 长按保留；
   - 恢复期间 Move 到方向键几何之外 → 长按停止。

   几何查询需要已提交的场景帧，可复用现有带已提交帧的 PageControl/Bar 离屏夹具；若夹具不可行，则在 Bar 场景测试里单独验证 `CommittedButtonContains`。
5. **规范句**改为同时说明：`Kind::Recovering` 也覆盖真实自动重试（`Retrying`）；已接纳按压按几何判断是否移出；新按压在恢复帧期间被拒绝。

范围变化：新增 `Inkeys/Inkeys/UI/Bar/Bar.Scene.cppm`（一行声明）与 `Bar.Scene.cpp`（约 10 行实现），会触发 `Inkeys.UI.Bar` 导入方重编（直接导入方 9 个）。不新增数据成员，没有"布局变化而导入方未重编"导致崩溃的风险。

## 第二轮复审后的调整（Claude 裁定，仍在已批准范围内）

第二轮复审（gpt-6.2-sol，High）意见与裁定：

| # | 意见 | 裁定 |
|---|---|---|
| P1 | "恢复帧拒绝按钮 Down"把拖动柄（`DragWidget`，恢复帧中仍可命中）也拦掉了，用户抓拖动柄拖不动 | 成立。根源是这条一刀切的规则 |
| P1 | 正常帧采样的 Next Down 若在 `None→Recovering→None` 两次提交都结束后才被消费，语义修订号与原始恢复状态都一致，到末页时会被解释成 EndShow | 成立，属于老问题一类（修复前若恢复窗口内没有帧提交也会发生），由"把整个语义修订号归一化"带出 |
| P2 | 真实故障发布后、50 ms 定时器取消之前，长按 tick 仍可能再翻一次 | 成立，是既有窗口；修复只需一行 |
| P2 | 测试夹具漏还原 `idleFade[0].hovered` | 成立 |

调整：**把输入身份拆成两个修订号**，替换修订方案第 3 条：

- `InputPresentation` 的 `semanticRevision` 恢复为原始身份（包含原始 `pptRecovery`，与修复前完全一致），只用于**新 Down 准入**：worker Down 的 `event.semanticRevision` 比较、生产侧捕获后复查、触摸 probe。恢复帧一提交，排队中的旧 Down 就失效。
- 新增 `pressRevision`，按归一化身份计算（`PressRecoveryIdentity`），只用于**已接纳按压的继续条件**：Down 时由生产侧记入 `PointerClient`，`NativePointerCurrent` 比较 `pressRevision`。
- 删除"已提交帧为 Recovering 时拒绝按钮 Down"这条规则：拖动柄恢复正常；旧 Down 由原始语义修订号拒绝。
- 长按 tick 的 `enabled` 增加 `PressRecoveryIdentity(pressedPptRecovery)==PressRecoveryIdentity(ppt.recovery)`：真实故障出现后立即停止重复。
- 测试补充：完整恢复周期后才消费的旧 Down 被拒；恢复帧中拖动柄 Down 仍能开始拖动；故障期间 tick 不再翻页；还原 `hovered`。规范句同步修改。

## 第三轮终审（Claude 裁定）

| # | 意见 | 裁定 |
|---|---|---|
| P2 | 在恢复帧里按住拖动柄开始拖，恢复清除后再松手：Up 的 `acceptInput` 仍用原始恢复状态，结果跳过末段位移，以 `persist=false` 结束，拖动位置不会被保存。修复前这类拖动会被定时器提前取消，现在能拖却记不住位置，属于本次修复带出的退化 | **修**：Up 新增 `acceptDrag`（同 `acceptInput`，但恢复状态用归一化身份），只用于"松手时转为拖动"（`ShouldStartPptDragOnRelease`）和 `dragEnded`；按钮点击 `shouldInvokeClick` 仍用原始 `acceptInput`，`InvokePptPreview` 的重试身份不变。补一例：恢复帧开始拖动、恢复清除后松手，拖动正常完成 |
| P2（推断） | 故障帧已提交、实时状态又先清除、而定时器还没取消时，长按 tick 只比较按下时与实时的归一化身份（两边都为空），可能再翻一次 | **不修，记为残留**：需要真实故障在 50 ms 内出现又消失，且恰好撞上 tick；修复还要在 worker 记录已提交的按压修订号，收益不抵改动 |

## 第四轮复审（Claude 裁定）

- 点击判定与 HEAD 等价、拖动完成测试非空跑且还原完整：均已确认（代码确认）。
- 意见（推断）：Up 读取实时快照之后、末段位移和释放确认之前，若另一线程恰好发布真实故障，拖动位置仍会照常保存。**不修，记为残留**：这是原有"读一次快照后执行"竞态在新放行路径上的表现，窗口只有微秒级；后果只是翻页控件位置照常保存，与画布故障无关，用户感知不到。

## 残留风险汇总（已接受）

1. 故障帧已提交、实时状态先清除、定时器尚未取消时，长按 tick 可能多翻一次（第三轮，推断）。
2. Up 处理途中跨过真实故障时，拖动位置仍会保存（第四轮，推断）。
3. 排队的旧 Down 若在两次帧提交期间都未被消费、且恰好跨过"非恢复的普通页码修订"，仍按当前页解释，与修复前相同。

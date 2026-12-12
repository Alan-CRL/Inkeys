# E 设计：绘制线程触觉仲裁器（修订 r2）

证据：`research/haptic-callsite-inventory.md`（`B*`/`M*`/`S*` 编号均指该清单；DC = `Draw3.DrawingController.cpp`，WC = `Draw3.WindowControl.cpp`）；父任务 `research/realdevice-issues.md`、`research/codex-fixplan-review.md`；Codex 计划审查 r1 `research/codex-plan-review-r1.md`（4 阻塞，r2 全部纳入，见 §9 对照）。

## 1. 原则

- **先在生产路径上录下现状，再改**：E0 只加“录制缝”，在真实 `DrawingController::Run` 调度下录制现状命令轨迹作为基线；之后每一阶段都必须在同一组生产路径场景下复现基线，只允许白名单差异。
- **单一所有者**：重构完成后 DC 不再持有后端；只有仲裁器执行 Attach / Detach / Stop / Tick / Click，编译期保证。
- **保留读取时点**：提取时不把外部状态预先拍成值快照；仲裁器经环境接口在原位置、原顺序、原短路条件下读取（r1 阻塞 1）。
- **白名单**：E2a/E2b/E3 只允许改变 §6 列出的触发条件下的命令；其余轨迹逐条相同。

## 2. 阶段

| 阶段 | 内容 | 行为变化 |
| --- | --- | --- |
| E0 生产基线 | `IHapticBackend` 接口（机械替换类型）；录制后端；测试注入缝；隐藏窗口自检录制基线轨迹 | 无 |
| E1 提取 | 全部触觉逻辑搬入 `HapticArbiter`，经环境接口原位读取 | 无（轨迹与 E0 逐条相同） |
| E2a 播放归属与服务时点 | 状态机、优先级、Click 选择与保护窗口、所有可等待路径的服务 / 生命周期检查 | 白名单 W1–W6 |
| E2b 悬停层屏蔽 | 只读层命中、悬停层状态、按下复核 | 白名单 W7–W8 |
| E3 取消原因传播 | 切换事务原因令牌、`ClickSource` 原子状态、未知来源默认 Hard、已播放撤销的补停 | 白名单 W9 |

E3 依赖 E2a（仲裁器持有已播放凭据才能补停）。回退按逆序；单独回退 E2 前须先回退 E3。

## 3. E0：生产路径基线

### 3.1 录制缝（只加不改）

- `IHapticBackend`（新 `Draw3.HapticBackend.h`，header-only）：`AttachPointerId`、`DetachPointer`、`StopFeedback`、`TickContinuous`、`PlayDiscrete`、`SetEnabled`、`LogDiagnosticsSnapshot`，签名与 `PenHapticFeedback` 现有方法一致；`PenHapticFeedback` 实现它。DC 构造参数与成员类型由 `PenHapticFeedback*` 改为 `IHapticBackend*`——**纯类型替换**，调用语句文本不变（G0 检查）。
- `HapticTraceRecorder`（测试专用 `IHapticBackend`）：有序记录后端命令及结果；可注入 Attach / Send 失败。
- 轮次与分支标记：DC 在 Run 每轮开头与各跳过触觉段的分支（清单 §3.1 第 3、4、6、7–11、19 步）调用 `trace_->Mark(branch)`；`trace_` 默认 nullptr，生产不执行（G0 检查只新增 null 保护的标记语句）。
- 邮箱事件：录制 `CanvasPointerMailbox` 的 `Reset/Take/TakeLeave/Begin/End` 与 `ClickMailbox::Take` 结果（经测试注入的包装或已有诊断回调；不改邮箱逻辑）。
- 测试注入缝（仅测试入口可用）：`WindowController::ObserveHapticPointerForTest(pointerId, cursorId, eraserHint, start, inContact)`（直接调用现有 `hapticPointers_.Observe`）、`ButtonPenRange` 注入、笔悬停样本发布（现有 `PublishPenCursorSample`）。

### 3.2 基线场景（隐藏窗口自检 `--draw3-haptic-trace-test`）

- 构造真实 `DrawingController`（同 `Draw3.HiddenWindowTest.cpp` 现有构造），传入录制后端与真实 `ClickMailbox`；用协调器 `PublishDown`（Pen，`source.cursorId/recognition` 设定）驱动接触，用注入缝驱动 Pointer 范围与悬停，用已有测试钩子触发准入关闭、环境切换、Host 停止、工具 / 门禁变化。
- 覆盖清单 §4 的 40 个场景，并补 r1 要求的组合：同范围连写、Pointer 先到 / RTS 先到、笔划中 / Up 后换工具、橡皮 / 荧光笔 / 笔尾、Pan / 隔离 / Selection / Laser、多笔与迟到终态、空闲出队后下一轮服务、环境泵与挂起白板期间的发布、注入 Attach / Send 失败。
- 输出：每场景一份文本轨迹（轮次标记 + 命令 + 邮箱事件），提交为测试期望文件 `InkeysHeadlessTests/data/haptic-trace/*.txt`（由 `ed2c8292` 行为生成后冻结）。轨迹比对是之后每阶段的回归门禁。
- 已知缺陷场景（S8、S13、S14、S16–S21、S38、S39 等）同样冻结现状，并在文件头注明将由哪个 W 编号改变。

## 4. E1：提取（零行为变化）

- 新 `Draw3.HapticArbiter.h`：`HapticArbiter` 持有原 DC 局部状态（`hapticCanvasBound`、`hapticCanvasPointer`、`hapticCanvasRevision`、`hapticPresetTool`、`previousDrawingHapticsEnabled`、`hapticUiSource`）与 `IHapticBackend*`。
- **环境接口 `IHapticEnvironment`**：每个原读取点对应一个方法（如 `HapticPointerRevision()`、`ContinuousAllowedNow()`、`CanvasHapticsAvailableNow()`、`Now()`、`ActivePenSummaries()`、`ClickRun()`、`TakeCanvasPointer()`、`ResetCanvasPointer()`），由 DC 以 lambda/适配器实现，仲裁器在原代码相同位置、相同顺序、相同短路下调用。门禁表达式文本整体搬到适配器方法内（G4）。
- 事件方法与原代码块一一对应：`OnCanvasContactBegin`（26278-26303，调用位置不变，仍早于 Pan 抑制与建笔失败分支）、`OnCanvasContactEnd`（27415-27437）、`OnSeal`（27776-27782）、`OnPalmInterrupt`（34697-34699）、`ServiceFrame`（33832-33938）、`OnConfigurationDisabled`（B1，保留 `SetEnabled(bool)` 语义）、`OnRunExit`（B21 正常尾部 Stop）。Host 启动失败与异常仍走原 RAII 清理（`Draw3.Host.cpp:4259、4555` 不动）。
- 验收：40+ 场景轨迹与 E0 基线逐条相同；G1、G2、G4、G7。

## 5. E2：状态机

### 5.1 E2a 播放归属与服务时点

- 状态：`canvasBinding {pointerId, cursorId, revision, bound}`；`owner ∈ {None, CanvasPreset(W), CanvasStroke(W, contact), UiClick(click, pointerId, run, bindingGen, sentAt)}`。`UiClick` 保存凭据本身，可识别已出队凭据被撤销（r1 阻塞 3）。
- 三个独立期限：**待发期限**（凭据 `activatedAt + 250ms`，邮箱内未播放）；**保护窗口**（成功 `PlayDiscrete` 起 `ClickProtectMs`，取 250ms；窗口内画布预设 / 收尾延后，不对后端 Stop）；**硬撤销**（凭据 Revoked、run 变化、Host 停止、按钮开关关闭 → 立即结束 UiClick，必要时补停）。
- 优先级：生命周期 > 合格画布书写 > UiClick > 画布预设。**只有实际合格的画布接触**（`OnCanvasContactBegin` 匹配且本轮未被 Pan / 建笔失败吞掉，以原代码中进入 B13 持续 Tick 的时点为准）才抢占 UiClick；Begin 匹配后被 Pan 吞掉不抢占。
- 所有 Attach / Tick / Stop / Detach 经单一 `Decide()`：输入当前 owner 与意图，输出至多一条后端命令序列；延后的画布收尾在 owner 回到 None 时执行，执行前校验 `canvasBinding` 代际仍是登记时的代际（避免延后 Detach 误停新笔首笔，r1 阻塞 3 反例）。
- Click 选择：按 `activatedAt` 升序处理；同一服务内若最早者 Attach 失败，尝试下一个；保护窗口内来了新 Click：同笔则直接 `PlayDiscrete`（不 Detach），异笔则等窗口结束或其待发期限先到（到期丢弃并记录）。有效期内未播放的 Click 保留在仲裁器待发队列（不永久丢弃）。
- Click 门禁：保留“不抢占进行中的合格书写”；改为只看**未结束且非 `awaitingReconnect` 的合格笔划**、Pan 持有接触、隔离接触；门禁期间 Click 保留到待发期限（不在 Take 后立即丢弃）。
- 服务时点：抽出 `ServiceClicksAndLifecycle()`，在清单 §3.1 中所有可能跳过触觉段或进入等待的路径**等待之前**调用：环境泵（保存 / 重绘之前与 `WaitForWake` 之前）、挂起白板、白板重建、设备恢复 `continue`、`PrepareManualCanvas` 失败、帧延迟熔断、ULW 失败、空闲等待之前；空闲等待的超时取 `min(原超时, 仲裁器下一期限)`，保证保护窗口与待发期限的转移得到执行。保持 `CaptureWakeGeneration`、出队、ACK、复查与等待的原有顺序；每轮无论经几条路径，邮箱至多消费一次（以轮次标记断言）。

### 5.2 E2b 悬停层屏蔽（U1）

- 只读层命中：把 `TargetInputRouter::Hover`/`RouteDown` 共用的“自顶层扫描 + `RejectWithdrawn` + 已提交可见块 + `HitTest`”抽成私有 const helper，`Hover`、`RouteDown` 行为不变；新 `HitLayerReadOnly` 调用 helper，不写 `hover_`、不调 `provider->Hover`、不做预约。绘制线程调用；在样本锁释放后执行。
- 悬停层状态 `hoverLayer ∈ {Unknown, Canvas, Control}` 的更新触发：笔悬停样本坐标变化（同坐标去重）、上层已提交代际变化（静止笔遇控件上屏 / 撤下）、接触终态（Up 后按当前样本重算）；每轮至多一次查询。清除规则：样本 `!valid`、Pointer Leave / 出范围、目标窗口变化 → `Unknown`（`Unknown` 视同 Canvas，保持现状行为）。
- 样本来源可信度：只用 `inContact == false` 且来源为当前绑定笔（`cursorId` 与 `canvasBinding.cursorId` 相同）的样本；RTS 模式下 WndProc 写入的沿用来源样本（`lastKnownPenSource_`）不用于层判定（r1 阻塞 2）。
- 层边沿动作（经 `Decide()`）：Canvas→Control 且 owner 为 CanvasPreset → Stop，owner=None（保留绑定）；Control→Canvas、已绑定、门禁与绘制开关允许、owner=None → Tick(当前工具预设)。B12（新范围请求的预设）、B15（换工具 / 开关重开重设）在 `hoverLayer == Control` 时不 Tick，只记录绑定。
- 按下复核：DC 在 `RouteDown` 返回后对 Pen 调用 `OnRouteResult(handle, route, cursorId)`；只有 **Claimed**（控件 / 浮条认领）且同笔（cursorId 匹配绑定）才 Stop 预设；撤下拒收（Rejected）、取消抢先、预约失败不视为控件接触，保持原行为。路由为 Canvas 时不额外动作，由原 Begin / 合格书写时点恢复。
- 接缝局限（需实测）：笔固件在接触瞬间自行开始书写波形，悬停判为 Canvas 而落在控件边缘时可能短震后被停止。

## 6. 有意变更白名单（按触发条件与命令逐项）

| 编号 | 触发条件 | 原命令 | 新命令 | 阶段 |
| --- | --- | --- | --- | --- |
| W1 | owner=UiClick 且保护窗口内：seal（S13/S39-A）、门禁关闭（S7/S8）、新范围请求（S8）、Leave（S12）、画布 Up/Cancel 终态（S3/S29）、掌触（S32）、身份不符（S31） | 立即 `Detach`/`Stop`（截断 Click） | 不对后端发命令；登记画布收尾，窗口结束后（校验代际）执行原收尾命令 | E2a |
| W2 | S17：Click 保护窗口内开始合格画布书写 | `Detach`→`Attach`→`Tick` | 同原命令（书写优先），owner 转 CanvasStroke；明确不延后 | E2a（行为不变，仅注明） |
| W3 | 泵 / 挂起 / 重建 / 恢复 / 帧准备失败 / 等待路径上 Click 到达（S14/S39-C） | 跳过，过期丢弃 | 在该路径等待前消费并播放 | E2a |
| W4 | Click 待发期间存在已结束（`ended`）未回收笔划（S18 子情形） | Take 后永久丢弃 | 正常播放；未结束 / `awaitingReconnect` 笔划、Pan、隔离期间保留至待发期限 | E2a |
| W5 | 同轮或保护窗口内多个 Click（S19） | 按槽序逐个 `Detach/Attach/Click`，后者截断前者 | 按激活序；同笔直接 Click；异笔等窗口或到期丢弃；Attach 失败尝试下一个 | E2a |
| W6 | 保护窗口 / 待发期限到期（S15、S20、S40） | 下一轮任意唤醒时 `Detach`（可能截断，且可能远晚于 250ms） | 窗口到期只结束归属，不 Stop；`DetachPointer` 延后到下一次需要切换绑定时执行；空闲等待按期限唤醒 | E2a |
| W7 | 悬停层为 Control：Enter / 新范围请求（S16/S38 起点）、换工具（S5）、绘制开关重开（S10）、静止笔遇控件上屏 | `Attach`+`Tick(W 系统强度)` | 只登记绑定，不 Tick；已在播放的预设 Stop | E2b |
| W8 | Pen 路由 Claimed 且预设在播放（S16/S38 接缝） | 无命令（预设由固件播放） | `Stop` | E2b |
| W9 | 切换事务派生的取消作用于**已激活**凭据（S21/S39-B） | 撤销（未取走丢弃 / 已播放下一轮 Detach） | 保留；未激活仍撤销；非事务派生的取消不变 | E3 |

明确**不变**：`canvasHapticsAvailable` 与 `continuousAllowed` 的 Pan 判定差异；S6 笔划中换工具锁定波形；S26 多笔歧义；S29 RTS 取消清范围；S34 准入 / 加载拒绝；Click 不抢占进行中的合格书写；普通（非取消）Leave 保留已完成但未激活的 Up 凭据。

## 7. E3：取消原因传播

- **原因令牌**：工作区切换事务（`RequestWhiteboardActive` 等进入 `CloseWorkspaceAdmission` 的路径，以及监视线程的 `CancelPointerCapture` 广播）创建 `TeardownScope{generation, windows}`；该事务在其窗口上派生的取消（`WM_CANCELMODE`、隐藏、捕获释放、宿主撤下、路由 `CancelClaimed` 的关闸分支）读取当前作用域标记为 Teardown。作用域外、或无法归因的取消一律 Hard（r1 阻塞 4：安全桌面失效、无归因捕获丢失、入队失败、provider 注销、`cancel-epoch`、`source-cancel`、轨迹缺口均为 Hard）。
- `ClickSource` 原子 `state`：`Pending / Activated / Revoked` 与 `activatedAt` 以单次原子发布（打包或先时间后 release 状态）；`Activate` CAS `Pending→Activated` 失败则不发布；`RevokeTeardown` 仅 `Pending→Revoked`；`RevokeHard` 无条件。`valid`、`Current()` 由 `state` 推导。
- 已播放后被 Hard 撤销：仲裁器在 `ServiceClicksAndLifecycle` 中发现 `UiClick.click` 已 Revoked → 补 Stop（离散波形通常已结束，补停无害）。
- 测试：CAS 与 Publish / Take / Attach 后复核的交错；事务作用域内外的同类消息分类不同；未知来源默认 Hard。

## 8. 静态防回归门禁

- G0（E0）：DC diff 只含 `PenHapticFeedback*`→`IHapticBackend*` 类型替换与 null 保护的 `trace_->Mark(...)` 新增行；脚本校验。
- G1 单一所有者：E1 起 DC 不含 `haptics_`；`IHapticBackend` 只有仲裁器持有（构造注入，DC 无访问器）；全仓 grep `AttachPointerId|DetachPointer|StopFeedback|TickContinuous|PlayDiscrete` 仅出现在后端实现、仲裁器、测试；仲裁器方法入口断言绘制线程（Debug 下 `std::this_thread::get_id()` 与登记的绘制线程比对）。
- G2 搬运等价（E1）：逐块核对守卫、短路、求值时点与调用顺序（不做 `window_.X()`→`input.x` 的值替换）；比对结果写入 `research/e1-move-equivalence.md`；轨迹与 E0 基线逐条相同是最终判据。
- G3 白名单：每阶段轨迹 diff 自动按场景归类，只允许 W 编号对应场景变化；场景的输入轨迹（注入序列）本身不得改动。
- G4 门禁表达式文本一致（规范化空白后比对）。
- G5 调用点覆盖：清单 §1 全部调用（21 处后端 + 邮箱 + 状态写入）在 `research/e2-callsite-mapping.md` 逐条给出新位置与 W 编号或“不变”。
- G6 失效分类覆盖（E3）：全仓作用于 `ClickSource` 的失效调用逐条列出分类、所属事务与理由。
- G7 非触觉副作用不变：seal 的提交 / 隔离、RouteDown 的预约 / 交付、按钮动作次数、捕获与光标——由现有隐藏窗口 / 白板 / 翻页 / 浮条自检与 E0 场景中的非触觉断言覆盖；DC 中被改动函数的非触觉语句 diff 为空（脚本按行比对）。
- G8 锁外：诊断日志与后端调用不在 `productCallMutex`、UI 锁、邮箱锁内（代码审查 + Codex 核对）。
- 通用：BOM + CRLF、`git diff --check`、改签名后全仓（含 `InkeysHeadlessTests`）搜索调用点。

## 9. 与 Codex r1 意见对照

| r1 条目 | 处理 |
| --- | --- |
| 阻塞 1 值快照改时点 | 改为环境接口原位读取（§4）；G2 改为守卫 / 时点核对，判据为生产轨迹 |
| 阻塞 2 悬停只按序号 | 多触发更新、清除规则、来源可信度、Claimed 区分、B12/B15 覆盖（§5.2） |
| 阻塞 3 Click 状态缺转移 | 三期限分离、保存凭据与代际、所有等待路径服务、延后收尾校验代际、只有合格书写抢占（§5.1） |
| 阻塞 4 按消息名分类 | 事务原因令牌、未知默认 Hard、原子状态、补停（§7） |
| 重要：未覆盖生产调度 | E0 生产路径录制基线（§3） |
| 重要：C1–C9 漏项 / 扩张 | 重写为 W1–W9 按触发条件与命令（§6） |
| 重要：命中成本与唤醒 | 去重、每轮至多一次、锁外、服务路径逐条列出、轮次断言（§5.1、§5.2） |
| 建议：阶段拆分 | E0/E1/E2a/E2b/E3，逆序回退（§2） |
| 建议：实机验收 | 保留（implement.md） |

## 10. r2 补充契约（Codex 计划审查 r2，`research/codex-plan-review-r2.md`；优先于前文冲突处）

### 10.1 E0 可达性与确定性（r2 阻塞 1）

> E0 的夹具层级、确定性机制（步进锁、回执、K 段窗口）、注入原语、G0 逐条允许改动与降级为代码审查的项，以 `research/e0-scenario-reachability.md`（r3，§7 与 §9）为准，优先于本节、§3.1 与 §8 G0 的冲突处。接口 `IHapticBackend` 定义在 `haptic_feedback` 模块内（不另建头文件），含 `Initialize/Shutdown`。

- E0 的**第一个交付物**是 `research/e0-scenario-reachability.md`：每个场景列出注入入口、预期经过的 Run 分支、命令 / 邮箱断言；先交 Codex 审，通过后才录制基线。
- 注入必须经过生产路径，不绕过 WndProc：为 `WindowController` 增加测试专用的 Pointer 详情提供者（替换 `QueryPointerDetails`/`GetPointerInfo` 的读取，仅测试安装），向隐藏窗口投递真实 `WM_POINTER*` 消息，走原有准入、范围清除与唤醒；RTS 路径经协调器 `PublishDown` 并带 `source.cursorId/recognition`。不再以直接 `Observe` 作为主要注入方式。
- 不可达分支的钩子：B1 以“触觉关闭”配置构造（保留 `SetEnabled` 语义）；Host 启动 / 异常 / Shutdown 用真实 Host 注入后端；环境泵接实际 observer，分别覆盖返回 true / false、保存期间发布、挂起白板；白板重建复用 Host 现有故障钩子并断言强制 seal；ULW、帧延迟、`PrepareManualCanvas` 失败在对应返回边界注入。
- 确定性：仲裁器与 DC 触觉相关的时钟读取经可替换时钟（测试为手动推进）；跨线程交错用分支屏障与等待握手固定；“连跑 5 次一致”只作烟测，不作确定性证明。

### 10.2 E2a 转移表与等待契约（r2 阻塞 2）

- E2a 的第一个交付物是完整**转移表**（owner × 事件 → 命令序列 + 新 owner + 校验条件），连同等待契约交 Codex 审后再实现。
- 区分**逻辑范围代际**（`CanvasPointerMailbox` revision）与**后端绑定代际**（仲裁器每次 Attach 自增）；延后收尾同时校验 owner、后端绑定代际与范围代际，任何一个变化即放弃旧收尾。
- 保护窗口结束时若已绑定、门禁与绘制开关允许、悬停层为 Canvas、无活动笔划 → 由仲裁器主动恢复预设（不依赖新的范围请求；修复“B12 被抑制后笔不动则永不恢复”反例）。
- Attach / Send 失败：Click 失败保留在待发队列至期限、记录原因，不改变既有 owner；画布 Attach 失败沿用原行为。B12（新范围预设）与 B13（笔划 Tick）同轮时笔划优先。
- 等待契约：逐处列出 Run 中的每个等待点（空闲 `WaitDequeue`/`WaitForWake`、激光 Hold、帧节拍、挂起白板、环境泵内长操作、帧延迟、ULW），规定“仲裁器有期限时的最长等待 = 最近期限”；验证在 `Take` 后、`CaptureWakeGeneration` 前后、ACK 前后发布 Click 都会在期限内被服务。
- 每轮至多一次**批量提取** Click 邮箱；生命周期复查可多次。并列激活时间按槽位序稳定排序；待发队列上限 = 邮箱 8 槽；同时满足 250ms 待发期限与接触 5000ms 期限；同笔新 Click 成功后以新 Click 重开保护窗口，失败则保留旧归属。

### 10.3 E2b 可信悬停样本（r2 阻塞 3）

- 新增独立的**可信悬停样本**通道：只接收 RTS `InAirPackets` 与 Pointer 后端已核验 `cursorId` 的悬停样本，携带来源、目标窗口与范围身份；沿用身份（`lastKnownPenSource_`）的 WndProc 样本不写入该通道，不能覆盖可信样本。
- 去重键包含坐标、上层提交代际、绑定代际、可信度与 provider 可见性；任一变化都会失效并唤醒绘制线程重算。
- 层结果三态：命中控件（Control）、撤下阻挡（视同 Control，不预设）、未命中（Canvas）；无可信样本时为 Unknown（保持现状行为）。Up 之后在收到新的可信空中样本前，沿用 Down 时的路由层。
- Claimed 复核以“该接触 + 可信范围绑定”匹配，并在同轮阻止 B12 / B15 重新预设。

### 10.4 E3 随事件传递的原因令牌（r2 阻塞 4）

- 取消原因不再用线程局部或全局作用域判定；切换事务生成令牌 `{transaction, hostRun, target, contact/captureGeneration}`，**随其明确派生的命令或事件传递**（例如 `CancelPointerCapture(token)` 投递时携带、worker 取消包携带、路由 `CancelClaimed` 参数携带），消费方按令牌判定 Teardown，并以消费回执退役；事务回滚或被新事务替换时旧令牌失效。
- 未携带令牌的原生消息与取消一律 Hard；Hard 优先，并唤醒绘制线程复核、必要时补停已播放的 UiClick（W10）。
- 首个激活时间与状态单次原子提交（例如打包到一个 64 位原子：状态位 + 时间），CAS 失败方不得覆盖时间；覆盖 Attach 后、Send 前后被撤销的交错。

### 10.5 白名单修订（取代 §6 中对应行）

- W1 增补：B2 未匹配（Begin 返回 false）时的 Detach、以及保护窗口结束后对仍有效范围的恢复。
- W2 改为**不变断言**（书写开始时的命令与原序列相同）。
- W3 增补：合成变化失败（清单 §3.1 第 7 步）路径。
- W4 增补：不合格活动笔划（`hapticEligible == false`）与 Up 已发布但尚未消费的笔划。
- W6 改为**保留原解绑语义**：保护窗口到期时仍执行原 `Detach`（仅当 owner 仍为该 UiClick 且后端绑定代际未变）；唯一变化是计时起点由激活时刻改为成功发送时刻。
- W7 增补：悬停层回到 Canvas 时的 `Tick`。
- W10（新，E3）：已播放 UiClick 被 Hard 撤销时补 `Stop`。
- G3 改为按“场景 + 命令位置 + 触发条件”放行，不整场景放行。

### 10.6 E3 语义收窄（12-11 用户裁定 B，取代 §7 与 §10.4 的令牌方案及 W9 原文）

精确的事务原因令牌经两轮前置审（`research/codex-e3-design-review-r1.md`、`r2.md`）仍不成立：真正撤销凭据的代码多为异步执行，窗口作用域标记又会误判同窗口的并发取消。用户裁定改为按**取消粒度**分类，不再区分是否由切换事务派生：

- **凭据级（Hard，已激活也撤销）**：身份不符（设备 / cursor）、新接触取代、Host 停止 / 按钮开关换代（邮箱清队）、入队失败（动作未执行）、同一接触的真实取消（带取消标志的 Leave / Pointer、触摸路由取消、路由器 `source-cancel` / `trajectory-gap`）、桌面失效、源替换。
- **窗口级批量清理（只撤销未激活，`RevokePending`）**：`WM_CANCELMODE`、窗口隐藏、`WM_DESTROY`、`WM_POINTERCAPTURECHANGED` 对凭据表的整表作废；`ShutdownWindowInput` → `PublishBarPointerCancellation`；`ClearBarInteractionMessages`；窗口取消序号与出队的窗口取消消息引起的会话取消；路由器 `cancel-epoch`（`WM_CANCELMODE` / 失焦 / 失活）、`cancel-all-claimed`（Host S3）、`provider-unregistered`。
- **理由**：已激活意味着按钮动作已经执行，保留震动只是确认已执行的动作。真正需要拦截的安全情形都属于凭据级。
- **偏离记录**：与计划审查 r1 阻塞 4（“按消息名分类”、未知来源默认 Hard）的裁定相背，经用户同意。未知的窗口级取消会放过已激活凭据，这是接受的代价。
- **W9 改写**：窗口级批量清理作用于**已激活**凭据（S21、S39-B）时保留；未激活仍撤销；凭据级取消不变。W10 不变（Hard 撤销主动唤醒，§E3 实现见 `research/e3-teardown-tokens.md` §11）。

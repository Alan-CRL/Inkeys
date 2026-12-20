# UI3 Render Diagnostics

## 1. Scope / Trigger

修改UI3阶段计时、光影计数、共享Scheduler汇总、原始采样或[UI3Diag]日志时适用。观测复用现有渲染路径与成功呈现事务，默认不配置原始数组；实际Bar提交时刻/阶段另按真实producer接入。

## 2. Signatures

`Inkeys.UI.RenderPipeline` 导出轻量帧样本与注册接口：

```cpp
FrameDiagnostics* CurrentFrameDiagnostics() noexcept;
using DiagnosticsSink = std::function<bool(std::string_view)>;
bool Scheduler::SetDiagnosticsSink(DiagnosticsSink sink);
bool SetDiagnosticsSink(DiagnosticsSink sink); // 仅全局 Scheduler

FrameStageTimer(FrameDiagnostics*, FrameStage) noexcept;
void FrameStageTimer::Stop() noexcept;

bool Scheduler::ConfigureRawCapture(std::size_t capacity = 32768);
std::optional<RawCaptureReport> Scheduler::TakeRawCapture() noexcept;
bool ConfigureRawCapture(std::size_t capacity = 32768);
std::optional<RawCaptureReport> TakeRawCapture() noexcept;
```

`FrameDiagnostics` 只由当前客户端回调填写；包含 raw/animation dt、推进/尝试/成功/延后/退避标记、各阶段毫秒、实际 API 结果、资源几何和光影计数。`FrameAnimationClock::LastRawElapsedSeconds()` 是只读观测；Idle 后首次回调可报告完整 raw 间隔，同时动画 dt 为 0，后续活动帧仍受 `Tick()` 的 50 ms 上限约束。

`RenderPipeline.Diagnostics.h` 为内部纯数值聚合，置于 module/import 之后；生产 Scheduler 与无窗口测试共用同一实现，不作为新的通用遥测层。

## 3. Contracts

- TLS只在所属Scheduler的当前callback有效；仅当原异常sink或rawActive启用才提供FrameDiagnostics，raw-only也可非null。没有两者或callback外为nullptr，禁止跨帧/跨线程保留。多个Scheduler的sink/采样/恢复互不混用。
- Configure只允许stopped+真正join后的owner阶段，try_lock预约token+生命周期epoch，锁外一次分配两个数组；最大65536元素且总payload<=64MiB，乘法用除法先验。并发Start→Stop使旧预约失效；Reserved/Releasing时容量0/另一Configure拒绝。失败候选先释放再解除自己的预约，取消Prepared先Releasing再释放，不能两份预算叠加。
- render owner只写固定numeric槽，seen/retained/dropped分别保存；满后不扩容/覆盖前缀，不做文件I/O、格式化或任意raw回调。所有report payload无COM/HWND/地址/用户路径。原health sink及健康静默策略不因raw改变。
- Stop原jthread真实join后才seal。Take拒绝running/stopping/未join，仅移动一次封口report；早发running=false不等于完成。旧sealed可跨下一无采样Start保留，不能被新run写入。默认Start/Stop单owner前提仍成立，raw不增加导出等待。
- RawCaptureReport schemaVersion=2，保留steady_clock整数tick和period、run/batch/callback序号、client generation/设备epoch/idle segment、实际FrameDiagnostics与结果，callback/batch掉样及invalid分母。callback-end proxy 与 Bar 真实 CompleteAttempt 成功事务后、快照发布前的 barCommitTicks 分开；后者必须 GetDC/ULW/ReleaseDC/EndDraw 全成功且与 attempt/epoch/successSerial 相符。Absent/Unverified/Valid/Invalid 和 Idle/epoch/generation 断链分别保留，失败或代理时刻不能冒充成功事务，软件事务也不是光学可见或 GPU duration。sealed 不自动表示场景完整，runner 仍须核预期终态与零掉样。
- 新详细七阶段（WakeAndSnapshot、DisplayTransition、SubmitTargetsAndLayout、AdvanceAnimationsAndDeriveLayout、PrepareLightingAndDemand、DirtyAndPrepare、Resources）以及 StampBarCommit 必须同时受本帧 detailedCaptureEnabled 门控。Scheduler 仅在 rawActive 时赋 true；正常产品安装旧 DiagnosticsSink 形成 nonnull TLS 不授予新详细计时。nullptr 或门关闭不读新时钟、不写新 commit 字段；测试 clock 参数也不能绕门。旧六阶段/异常 sink 仍按原合同工作，Resources 是包含子阶段的 CPU 软件耗时，不将包含关系重复求和或归因到 GPU。
- 正常热路径只更新固定大小的数值与单调时钟；不做日志格式化、文件写入、每 packet 日志或逐分片时钟采样。`FrameStageTimer` 必须允许提前 Stop 且只计一次，nullptr 时不读时钟。
- `animationDtSeconds` 只在 `animationAdvanced` 时计入实际推进总量；退避已领取但未推进的 dt 不得被记成动画已使用。回调数、动画推进数、GetDC 尝试数、ULW 尝试数、成功数分别计数。
- `FrameResult::Retry` 可以是合法布局交接，不独立触发错误；由实际 API 失败、显式失败标记、回调异常或 DeviceLost 建立错误链。实际呈现失败须等到后续成功提交才记恢复，隐藏后的 Idle 不代表呈现恢复；纯回调/设备异常的恢复按回调结果另行判断，不修改重试决策。
- 活动批次/客户端间隔、单回调或整批耗时达到 50 ms 时触发诊断。真正 Scheduler idle、客户端上次 Idle 后的首次唤醒排除在活动间隔外；原始成功提交间隔仍可单列输出，不能混成活动长帧。
- 默认健康汇总关闭。异常或恢复聚合最多每秒尝试输出一次；sink 返回 false、拒绝入队或抛异常也消耗本次限频额度，并保留未被接收的聚合。
- 异常后进入 idle 时只为待输出诊断设置到期等待；到期可以发日志，不得制造任何客户端渲染请求。没有待输出诊断时沿用原来的无限 idle 等待。
- 不为诊断增加退出等待；Stop 仅尝试已到期的记录。因此立刻终止进程时，仍处冷却时间内的尾部记录不保证落盘。
- sink 在调度器内部锁外执行。产品日志桥（`IdtMain.cpp`）把聚合行交给统一日志服务的非阻塞入口 `Inkeys::Log::TryWrite`：拿不到锁或缓冲不足即丢弃并计数，不阻塞渲染；不新增日志线程，不改变统一日志的行格式与溢出策略（见 [errors-logging-and-resources.md](errors-logging-and-resources.md)）。
- 调试框只有一份描边：Bar、PageControl、Draw3 层块都用 `UI3::StrokeDebugFrames`（红/绿框标本帧损伤，蓝框 `ResolveDebugBoundaryRect` 沿表面边界内缩半像素）。帧画刷缓存按颜色取用时会改写同一支画刷（Bar `GetFrameSolidColorBrush`），必须取一支、画一支，不能先取齐两支再画。帧损伤兜底统一用 `UI3::ResolveFrameDamage`（桌面主栏、PPT 翻页），保活与红框重涂仍由调用方判定。
- 【2026-12-06，任务 12-06 A】调试覆盖层状态（开关观察、刷新待定、末帧锁存 `DebugFrameSleepLatch`、上一帧框/文字/窗口范围）收进 `UI3::SurfaceDebugOverlay`，由 `SurfaceFramePipeline` 的 `Classify`（开关切换刷新、末帧武装）、`ResolveDebugPresent`（新旧框、文字、开关刷新整窗、防御兜底并入提交范围）与 `Accept`（受理时记范围、关末帧）维护；保活资格、保活像素与绿框重涂判定在 `ResolvePresent`。桌面主栏已迁入；PPT 翻页在任务 12-06 D 迁入前仍持有自己的同名字段。
- mask 的 hit/miss/create/failure 描述实际查询/创建边界；创建耗时只在 miss 时采样。`slices` 是实际 FillOpacityMask 提交次数（含 exact 烘焙和整图单次绘制），不是 Gaussian 创建数；空片/零透明度跳过不计。
- exact fallback 原因只用于观察；拆分原因不能改变条件求值结果、缓存预算、失败 latch 或绘制质量。

## 4. Validation & Error Matrix

| 场景 | 必须行为 |
| --- | --- |
| 正常帧或合法 Retry、无其他异常 | 不输出异常日志 |
| 阶段超过 50 ms / 真实失败 | 保存阶段、计数与资源快照，按限频输出 |
| 多次失败后成功、期间被限频 | 错误与恢复证据均保留；不能只剩最后正常快照 |
| sink 拒绝或抛异常 | 不改变渲染结果；保留聚合，至少 1 秒后再尝试 |
| 长时间 idle 后首次请求 | 不把静置时长判为活动卡顿 |
| 异常后全部客户端 Idle | 到期输出日志，客户端回调数不增加 |
| 没有 sink、多个独立 Scheduler、Stop/restart | 无悬空 TLS、无实例之间串样或遗留 sink |
| 同一计时器 Stop 两次 / Stop 后析构 | 只累计一次 |
| raw-only无日志sink | callback内TLS/数值阶段有效，原异常logger不新增格式化 |
| 配置预约期间Start→Stop、容量0或释放 | 旧epoch候选拒绝，不能偷预约/并发超预算；默认调度仍可运行 |
| 数组满/逆时tick | seen=retained+dropped，保留invalid分母，不能当全程P95或将坏值夹为0 |
| running=false但尾controlTasks仍运行 | Take拒绝直到真正join/seal；重复Take返回空 |

## 5. Good / Base / Bad Cases

- Good：Bar 绘制快、Settings 回调慢，日志保留各客户端耗时，能够解释主栏下一帧为何延后。
- Base：GetDC 长耗时与绘制、ULW 分开；GetDC 会 flush，因此其耗时仍可能包含此前绘制等待。
- Bad：把Retry当失败、闲置首帧当活动长帧、回调数冒充成功帧；每帧写盘/日志阻塞；仅看running=false移出未完成数组，或把callback-end代理说成像素可见。

## 6. Tests Required

- 复用实际聚合器的确定时间测试：健康静默、50 ms 阈值、1 s 限频、拒绝保留、恢复保留、idle 排除、推进与回调分离。
- 真实Scheduler与假客户端：TLS、多client/多实例、动态sink/异常、Stop/restart、idle到期不增callback。R01–R14对raw-only/默认off、容量2溢出、真实结果/阶段、idle/gen/epoch、sink抛错、慢Settings、恢复无callback、尾tasks未join、配置ABA/Releasing做确定性断言；所有暂停超时先放行再join。当前桩六新断言红1→真实实现严格no-window绿0，仅证明计量合同，不证明真实主栏/GPU性能。
- B01–B06 复用真实 Scheduler/Stamp/validator：缺失或失败 stamp 不完成、serial/epoch/逆时拒绝、Idle/generation 断链；B06 用真正非空旧 sink 且 raw 容量0，旧 Draw timer 有值而新增七 timer/stamp/clock-read 仍为0。原四红与 B06 独立红保留，Debug 严格无窗口绿只证明这些软件计量合同。实际 Bar/SVG 完整目标、owned fixture 与三轮整帧采样仍另行验收。
- 帧计时测试：原始 dt 可见，Idle 首次回调动画 dt 为 0，后续活动帧的 clamp/负值回退与显式 Rebase 行为保持可测。
- 绘制计数使用实际函数体探针或真实 renderer 验证正常分片、exact 单次和跳过分支；不能把计数验证称为完整 GPU/ULW 性能复现。
- 完整 `InkeysRepo.sln Debug|ARM64` 与 `InkeysHeadlessTests --no-window`；主观流畅度和故障现场仍需独立运行证据。

## 7. Wrong vs Correct

```cpp
// Wrong：回调领到的 dt 不一定进入了动画，合法 Retry 也不一定是错误。
advancedSeconds += sample.animationDtSeconds;
failed = result == FrameResult::Retry;

// Correct：以实际阶段标记统计；错误来自真实 API 结果与显式失败。
if (sample.animationAdvanced) advancedSeconds += sample.animationDtSeconds;
failed = sample.presentFailed || result == FrameResult::DeviceLost;
```

完整失败判定还包含资源/DC/EndDraw HRESULT、ULW 错误和回调异常；上例仅说明统计语义。

## 公共 UI3 多目标无窗口基准

`Inkeys.exe --ui3-multitarget-benchmark` 调用真实主栏 coordinator 与四个分页生产回调，使用同一 `Scheduler`、共享 WARP epoch、真实 D2D/GetDC/ReleaseDC/EndDraw；只替换最终 HWND 提交 sink。主栏单独、PPT 四目标、白板两个可见目标分别覆盖 100%/150%/200%，每组预热 120 帧、采样 600 活动帧、三轮，默认光效开启。隐藏目标不得持续回调，白板最后一轮额外观测收起后的 Idle。活动负载使用真实标准按钮的连续按压动画（与输入反馈使用不同按钮）和每帧变化的页码内容；每个可见目标必须实际成功提交全部 600 个采样帧，不能以强制 Continue 的空回调充当活动帧。生产首次启动放置可能改变fold；无窗口fixture应在该批完成后按正常状态展开，并逐采样帧核对MainBar与真实Draw/Geometry图标、文字尺寸和可见alpha，main_visible_frames必须600；注册身份或成功提交数不能单独证明展开主栏负载。

- 基准输入经过生产 mailbox/dispatcher 和公共 `ButtonPointerState` 反馈；主栏输入使用无窗口标准按钮反馈适配器，分页使用真实已呈现命中与 `BarPageSurface::ApplyPointer`。这不是完整原生 WndProc、触摸驱动或主栏复杂属性手势的端到端延迟测量；相关取消/续接由独立生产 Pump 回归覆盖，原生链留人工验收。
- 原始 `*-metadata.json`、`*-batches.csv`、`*-callbacks.csv` 和 `summary.csv` 写入忽略目录 `TestResults/ui3-shared-runtime/`。检查 sealed、零掉样、同 batch frameTime、成功提交及预期倍率/活动帧数；计算、Draw、GetDC 与 batch 分别报告，不能把包含性阶段重复相加。main_culled_draws 在真实主栏 coordinator 提交后采样，需为正以证明公共脏区剔除进入生产路径；它不替代像素正确性。
- 热态目标为 batch P95≤16.67 ms、P99≤33.4 ms；同时报告主栏成功提交间隔、超过 50 ms 的异常来源和正常静置是否仍唤醒。资源计数按几何稳定的重复帧检查；回弹/改变几何产生合法新遮罩不能冒充缓存缺陷。
- `--ui3-input-worker-test` 直接验证生产注册、mailbox、dispatcher/续接、跨目标公平、超限取消和卸载排空；`InkeysHeadlessTests --no-window` 验证纯策略/状态合同。绘制/像素/命中/设备重建/失败提交回归使用 `--bar-eraser-offscreen-test` 中的真实公共实现。
- 基准通过也只证明此软件渲染事务和指定输入负载；不证明原生 ULW/DWM、真实 Office/WPS、触摸驱动或视觉帧率。未启动 GUI 时必须将原生转场与主观手感列为人工验收，不能由无窗口结果推断通过。

## 三态转场离屏采样与像素对照（2026-10-28）

### 1. Scope / Trigger

修改主栏三态动画、frame pacing、容量预约或转场性能fixture时适用。复用现有workspace-centering真实主栏coordinator、公共按钮/renderer及PageControl；固定16ms正确性Step不能冒充真实调度性能。

### 2. Signatures

- `Inkeys.exe --ui3-workspace-centering-test`：不设置以下性能变量时仍执行原几何/反向/失败正确性测试。
- `INKEYS_UI3_TRANSITION_PERF=pilot`：100%、一轮、每方向两次；`full`运行三倍率三轮，默认每方向30次。
- `INKEYS_UI3_TRANSITION_CYCLES=1..30`：完整模式的有界重复数，实际值必须随结果记录；不能将5次写成30次。
- `INKEYS_UI3_TRANSITION_PIXELS`：在原确定时间几何模式下额外保存选定帧的实际ULW source/viewport BGRA，用于前后对照；还须核对该attempt的完整呈现事务成功；不能同时当性能采样。

- `INKEYS_UI3_TRANSITION_SVG_TIMING`：仅转场性能fixture显式启用独立SVG数值采样；`INKEYS_UI3_TRANSITION_PERF=svg-pilot`选择100%/200%、一轮、每方向两次，不替代三倍率三轮验收。
- `Ui3SvgStageTimings`：`calls[Ui3SvgStageCount]`、`elapsedMs[Ui3SvgStageCount]`、`clockReads`，`Ui3SvgStageCount=Draw+1`，目前为Parse/Raster/Upload/Draw四项。
- `SvgStageTimingScope(Ui3SvgStageTimings*, Ui3SvgTimingClock=nullptr)`：独立owner线程TLS；注入时钟返回`steady_clock::duration`的tick计数，默认使用steady_clock；RAII恢复前一数值sink/时钟。

### 3. Contracts

- 性能模式走真实Scheduler和实际steady_clock；所有fixture状态/分页快照变更在同一render owner上，runner只等待完成，不并发裸写动画对象。保留默认动画/光效/字体路径、真实展开主栏和完整呈现事务。
- 六向分别报告batch、Bar、计算、Draw、GetDC、真实成功commit间隔及每transition内的target尺寸变化。成功样本使用生产stamp validator的Valid状态并核epoch/client generation/success serial；idle/失败/身份断链不串联间隔。空Continue不算成功帧，完整结束、sealed及零掉样必须核验。
- SVG数值scope不设置`CurrentUi3SvgScope`，不调用proof观察、NoteOperation或改变缓存/hidden/绘制决策；无数值sink且原probe关闭时，既有StageTimer不读钟。数值与原probe同时开启时共享同一对原probe读钟，原clockReads只增加2；null/嵌套scope按LIFO屏蔽及恢复。timer内只写固定数值，不分配、不做I/O、不持有COM资源。
- SVG分段复用实际Parse/Raster/Upload/Draw钩子，calls表示真实执行次数；Draw仅为CPU提交，Raster包含lunasvg内部工作，UTF转换/换色等前置CPU工作不在四段内，不将四段之和称为完整SVG函数或全部WARP耗时。
- 转场数值sidecar预先分配32768个固定帧槽，按Bar callback ordinal/frame_ticks/phase关联；Stop/join后写`*-svg.csv`，缺配、溢出或验真scope变化使fixture失败。RawCaptureReport原schema不变，metadata另记numericSvgTiming/svgStageCount/svgTimingDropped；新旧二进制证据分别保存。
- RawCaptureReport仍用既有schema。原始结果在忽略目录 `TestResults/ui3-workspace-transition/`，每个版本另存目录、EXE哈希、执行环境/倍率/光效/实际cycles；采样之间不并行构建或运行其它重负载。
- 当前fixture直接发布测试workspace，未覆盖真实Draw3/原生窗口协调、WhiteboardFreeze全屏背景或fresh容量；metadata必须明确这些边界，不能把场景直接切换称为完整业务请求到ACK的总延迟。首次新峰值扩容须另查实际尺寸序列，warm无resize不能外推cold。（2026-12-03：UI3 `Client::WhiteboardFreeze` 及其全屏背景已在第 3 步 S4d 随 Freeze 窗口删除，白板背景改由 Draw3 绘制；本场景中的“WhiteboardFreeze／Freeze”指删除前的边界，仅作历史记录。）
- 像素读回/文件写出仅在测试标志启用且指定帧发生，不进入默认产品帧；同一确定时间轨迹按实际source/viewport比较BGRA，不能只比较bitmap尺寸或裁剪中心。读回发生在ULW sink内、EndDraw之前，失败attempt的图片不能冒充成功帧。差异必须定位原因，不能以平均差很低自动宣称等价。

### 4. Validation & Error Matrix

| 条件 | 要求 |
| --- | --- |
| raw掉样/未封口、失败/无效stamp或没有有效活动提交 | 该组不得宣称通过，保留失败和分母 |
| fixture使用700ms场景间隔/空Continue | 仅实际成功提交纳入活动帧；不计作光学帧率 |
| cycles超出1..30、初始化/注册/执行超时 | 非零退出；先Stop/join再释放测试资源 |
| 固定时间Step或像素读回模式 | 只用于几何/像素正确性，不纳入真实Scheduler性能分位 |

### 5. Good / Base / Bad Cases

Good：同机同环境三轮A/B，batch与真实成功间隔分别报告，独立timer-only和容量候选归因。Base：原geometry入口保持原断言。Bad：拿callback-end当commit、拿固定16ms序列当60FPS、只选择最快一轮，或把未覆盖Freeze/native标成已测。

### 6. Tests Required

SVG计量接缝须确定性红绿覆盖default/null零读钟、四段数值、nested/null恢复、proof共存只读同一对时钟、真实cache复用与整幅BGRA透明性；同一callback的数值行与raw逐一关联、sealed且零掉样。其短采样不替代完整性能矩阵。

完整Debug|ARM64 Solution、frame pacing与Scheduler的headless --no-window、workspace-centering几何/失败/快速反向、适用真实公共renderer离屏回归。容量/映射变化还需相同确定轨迹的完整viewport BGRA对照，展开属性/拖动/倍率与设备失败恢复单独覆盖；高分timer兼容路径不代表真实Win7已测。性能沿用热态batch P95≤16.67ms/P99≤33.4ms，并保留未达标组、成功间隔和>50ms来源；不以性能改善自动替代原生视觉验收。

### 7. Wrong vs Correct

Wrong：前一batch只画8ms，下一次开始31ms，仍因绘制小于16.67ms宣称流畅。Correct：同时测batch起点截止的超时和真实commit间隔，先确认等待/调度与绘制各自成本，再独立A/B；保持最大60Hz和真正idle不唤醒。

## 屏外原生窗口候选采样（2026-10-28）

`INKEYS_PAGE_CONTROL_TRANSITION_PERF=1 Inkeys.exe --page-control-hidden-test` 使用生产 RenderSurface、屏外真实四 HWND、ULW 与 Window Service；保留原 `frames.csv/summary.csv/metadata.json` 字段。新增 native/pixel commit 计数、owner 完成时刻、candidate→receipt 延迟、队列深度及 coalesced/stale 计数必须区分回调工作量与成功提交，不将快速 Retry 或空 Idle 算作呈现。

候选计时仅在 `SetCandidateDiagnosticsEnabled(true)` 时采集；默认关闭不为诊断格式化/写盘。提交期限使用的生产时钟与诊断读钟分开。`completedTicks` 为 owner 实际完成的软件时刻，不是 UI 消费时刻、GPU完成或 DWM 光学显示。队列深度必须为实际固定邮箱占用，短锁争用不能伪造峰值。A/B 保存双方 EXE SHA-256、metadata、原始 CSV 和真实进程退出码；原基线缺少新增时刻列时明确缺口，不事后把 callback proxy 当作旧原生成功间隔。

P3 候选回执的 error 保存首个原生失败，rollbackError 独立保存恢复失败；不能在回滚后才用 GetLastError 推测原始阶段。lease 延后是正常 pending，不计为真实 HWND 失败。P4 progress notification 不等于窗口成功或 UI-ready，失败预算只按原有时间尺度和实际进展推进。

## Scenario: PPT 导航等待的有限数值链路（2026-11-01）

### 1. Scope / Trigger

用户在秒级导航中看不到三点，而业务enqueue/complete均正常时，用独立等待边界定位。PptNav enqueue仅证明Publish调用经过，不证明等待被UI接受或像素已提交；同页等待的真实绘制必须单独验证。

### 2. Signatures

内部 `Inkeys/PptWaitingDiagnostics.h`，命名空间 `Inkeys::Business::PptWaitTrace`：`Prepare()`、`Capture(Stage, Fields, Result)`、`DrawScope`、`FlushAfterProducersJoined()`。复用 `INKEYS_PPT_PERF=1`，默认关闭；正常入口在所有producer启动前Prepare，早期CLI测试不自动启用。

输出独立 `[PptWait] v=1 event=record`：ordinal/pid/tid/qpc/frequency、stage/result、session/epoch/direction/surface/mode、position_session/active_session/active_epoch/completed_epoch、layout_session/layout_epoch、publication/previous_publication、model_revision/previous_model_revision、candidate/frame/attempt/pixel_revision/scene_serial、flags/branches/dots/hr/error。stage固定为publish-decision、ppt-snapshot、complete-decision、clear-decision、session-reset、model-decision、scene-configure、render-attempt、scene-draw、pixels-result、native-receipt；所有payload为原有纯数值，不记录文稿/路径/墨迹/原始地址。

末尾 `event=summary sealed=1` 包含pid/capacity/seen/retained/dropped/invalid/output_errors；固定capacity=16384，seen=retained+dropped，invalid为retained中的无效时钟或pid/tid样本数。该协议与PptPerf span独立，不能把输出顺序当时间顺序。

### 3. Contracts

- Prepare仅显式开关启用时分配固定数组，默认关闭不分配、不读新时钟、不写采样槽；普通无等待snapshot/model/configure过滤。多producer原子认领独立槽，满后不扩容或覆盖，只增加dropped。认领不等于写完，不能并发读取尚在生产的槽。
- 状态锁内和render callback只复制既有数值/取时间并写独立槽；无格式化、文件/pipe输出、同步logger、任意sink、分配、新锁/等待或新渲染请求。诊断动作保存自身入口LastError，不跨业务操作恢复旧错误。TLS仅属于本次DrawScope，与导航TLS分离；nested/null scope须屏蔽outer并LIFO恢复。
- 原主退出顺序已完成UI3交互join及尾部business drain、state/PPT/PptInfo joins、Setting/Window/RenderPipeline停止后，才退休prepared入口并格式化输出借用stderr；退休开关不代替真实join，不新增日志线程/等待，storage保留至进程结束。
- 命令链路面向非零导航epoch（生产从1递增），无效0请求不作为导航采样；Preparing=1024明确标记独立页面准备，此类session使用真实layout.session、epoch=direction=0，不归到旧命令。Snapshot/Model/Draw/Receipt须一致允许该类，model不得用published旧请求回填；Session/Clear生命周期可另记。Publish记录原拒绝条件/水位及会话；model记录原merge结果/revision；配置记录实际scene状态；scene-draw在原Render边界结束采样，branches/dots仅计原三点分支/FillEllipse调用，不证明成功像素。通用准备当前为branches1/dots3（单个页码角标）；旧版本双按钮branches2/dots6只作历史样本；Preparing=false后的generic-only记录可能按epoch门过滤，缺失属unknown，不作为input-ready。
- 同一DrawScope的attempt在实际pixelsSubmitted时随私有completedPixels→pending.pixels传到原native receipt；receipt从该pending快照取身份，不借后来model或TLS背书旧帧。无damage复用attempt=0，不能伪造本次绘制。空Success、Retry、DeviceLost、候选失效及receipt拒绝分别保留；软件呈现成功仍不是DWM/光学可见证据。
- 关闭/崩溃或15秒兜底前未flush没有summary，属于incomplete，不是“没有等待”。掉样/invalid/输出失败使相应关联unknown；缺少阶段不能填0或当通过。诊断不改页码、等待、ready/输入或COM访问/释放。

### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 默认关闭或早期CLI未Prepare | 无新读钟/采样/分配，原渲染与结果不变 |
| 非零导航epoch的Publish会话/水位不符或model旧revision | 记录原拒绝值，不为诊断修改接受规则 |
| 实际三点分支未走/brush失败/Draw未调用 | 分别保留branches/dots/flags，不宣称已显示 |
| Preparing=1024、epoch0 | 作为通用页面准备，session和model独立关联，不回填旧request；清除后无记录属unknown |
| 多producer/容量满/无效时钟 | join后数值可核，保留前缀、dropped和invalid分母 |
| 空Success/延后/失败→恢复 | 不冒充新像素；恢复关联实际attempt和pending receipt |
| 输出抛错/无效stderr/强退无summary | 不影响业务/LastError；记录输出失败或判incomplete |

### 5. Good / Base / Bad Cases

Good：同一session/epoch追踪接受→model→scene→实际点调用→同attempt像素及receipt，核对零掉样后再定位消失边界。Base：关闭采样仍保持原UI/COM行为，旧页码等真实结果。Bad：只看enqueue称三点已画、用callback-end或后来snapshot当旧帧成功、在渲染线程写stderr、只设置env而测试入口从未Prepare就称on/off等价。

### 6. Tests Required

`InkeysHeadlessTests.exe --ppt-session-only` 验证defaultoff零采样、nested/null恢复、同attempt点/像素、固定槽溢出、四producer真实join、invalid分母和异常输出/LastError。既有 `Inkeys.exe --bar-eraser-offscreen-test` 的PageControl fixture覆盖四surface×100/150/200%×Previous/Next，同页等待对应按钮BGRA变化、另一方向与页码不变、partial=full、complete恢复；明确启用局部recorder且记录非空/单按钮三次点调用，验证on/off BGRA一致；通用准备还验证epoch0/direction0、单Page角标三次点调用、命令Complete后旧页Pending持续、InkReady新页/BasicControl target0清点与partial/full一致。读回失败/空bytes必须短路后续region读取。

完整Debug|ARM64 Solution及上述无窗口测试验证软件合同；真实Office/Window receipt/光学可见性仍由用户新样本单列，不由离屏测试通过推导。PptCOM源/DLL/TLB此轮保持，核对EXE内嵌资源；PrepareOnly不启动GUI或改配置。

### 7. Wrong vs Correct

Wrong：在DrawButton里格式化WriteFile，或者看到FillEllipse三次便称用户看到了三点。

Correct：DrawScope内仅记纯值；正常退出producer真实join后输出，并用原pending.pixels的attempt关联receipt。先核capacity/invalid，再结合用户观察区分模型、绘制、软件提交和光学可见边界。

## Scenario: 页码内容策略的窄取证（2026-11-01）

### 1. Scope / Trigger

普通数字应即时更新但用户偶发看到数字缩小/淡出时，先区分实际Numeric/Status策略，不把三点准备或逻辑kind当作已显示状态。此采样不改变动画策略，不将离屏可达机制当现场根因。

### 2. Signatures

内部PptWait新增`ContentScope(Fields, Recorder*=Current())`、`CaptureContentPolicy(Fields)`；独立stage=`content-policy`，仍用INKEYS_PPT_PERF与原固定16384槽、真实join后stderr导出。PageControl仅为实际PPT配置调用提供同快照session/layout/publication/model/surface/recovery/currentPage/totalPage；白板不借PPT身份。

### 3. Contracts

- ContentScope是独立TLS，强制epoch=direction=attempt=0、去Waiting/Preparing标记；无导航等待也可记录，禁止归到旧命令。null/无效/白板scope屏蔽outer并LIFO恢复；默认off零新clock/记录/格式化/分配。
- Scene在content=next前记录old_kind/new_kind（0 Numeric、1 Status、-1未知），content_policy为0未知/1 Initial/2 Immediate/3 Animated；content_target_changes bit1主、bit2次表示旧/新逻辑目标字符串变化，不等于跨Status的数字值变化。content_current_page/content_total_page是原PptState数字，保留-1语义而非猜错误。
- setter_changes同样bit1/bit2，记录原setter返回true；Animated分支返回false可能幂等，不能把分支选择当实际重启。原setter调用顺序/次数/分支不变，初次Configure单独Initial。
- primary/secondary_scale/pct_before/after_milli为公开数值的千分值，非法或未采=-1；仅代表setter前后，不证明timeline是否active/已过中点/文字已提交。AnimationEnabled=2048记录当时开关，之后开关或速度变化仍可能影响实际推进。禁止为诊断读取可能复制wstring的GetVal/GetTar或增加public文字API。
- 新字段仅content-policy有解释，其他stage默认值不能当文字状态。格式化仅停产后进行，固定输出buffer2048；max字段测试防截断，输出失败与掉样仍unknown。render无I/O/任意sink/新wait/heap/COM获取，不输出具体文字/路径。

### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 普通Numeric→Numeric | 原两槽Immediate，记录实际选择/返回值，不启动新策略 |
| Status相关 | 保留原Animated；记录选择及返回位，不称已光学显示 |
| 无等待/无Preparing的PPT内容变化 | ContentPolicy独立epoch0捕获，不被原等待门误过滤 |
| 白板/null/nested | 不借外层PPT session；LIFO恢复，原Draw/navigation TLS不变 |
| 字段非法/超长/容量满 | 数值unknown或显式错误/掉样，不填0冒充证据 |

### 5. Good / Base / Bad Cases

Good：实际Scene hook在local ContentScope产生记录，逐帧BGRA与无采样同轨迹一致，再用现场同session/model的类型轨迹核对。Base：关采样仍完全使用原策略。Bad：只手工Capture测试称hook覆盖；early CLI没Prepare却称两次开关等价；把scope记录当像素提交或将scale/pct当精确中点。

### 6. Tests Required

历史短Recovering误入Status的像素复现见任务repro-results；当前回归为Recovering保持Numeric/Immediate无动画，同值不重启，真实ReadFailed/Conflict的Status动画另验。local Recorder+实际Scene hook验证策略/返回位/epoch0及逐帧BGRA等价，PPT定向验证关闭/nested/未知值/2048最大格式；完整ARM64和171213人工通过。历史Animated观察断言不作为修复后规范。

### 7. Wrong vs Correct

Wrong：因有三点或零Recovery日志便断定没有Status，或因选了Animated便称用户屏幕发生动画。

Correct：记录真实Scene策略、原setter返回、同快照数字与前后数值；结合用户观察和实际帧边界判定，缺乏timeline/提交证据时明确unknown。

当前角标显示合同已改为每面Page右上角一组3点/1branch，旧双箭头6点/2branch仅为历史样本；方向仍是业务事实，不作为两个视觉marker。content-policy的content_current_page/total_page取实际视觉override后数字，控制currentPage另有身份语义，不能互换。详见PPT规范“恢复进度页码角标与稳定数字”。

## Scenario: Draw3 层调试框

### Signatures

UI3.DirtyRegion 导出 DebugTextureBoundaryColor。DrawTileDebugFrames 使用 ResolveDebugDamage、ResolveDebugFrameRect 和 ResolveDebugFrameColor，以物理像素绘制。

### Contracts

UI 调试显示开启时，红框表示本帧实际光栅化的块内容范围。只移动位置或只有相邻块重画时，清除旧框。休眠前的最终帧显示绿框。蓝线 RGB(0,120,255) 标出实际分配的纹理容量。块的可见内容小于容量时，两条边界可以相距多个像素。DComp 在块 surface 的图集偏移处绘制，手动后端在输出上覆盖相交块；布局命中仍使用编辑提供者已提交的几何。

### Validation & Error Matrix

| 状态 | 结果 |
| --- | --- |
| 一个活动提交结束 | 下一个层期限可提交一次最终帧 |
| 最终帧被拒 | 已提交版本保留，最终帧仍待处理 |
| 最终帧成功，内容静止 | 撤销该层期限；其他层可独立活动 |
| 手动输出 | cleanCanvas 相同位置保持画布像素 |

### Tests Required

LayerFinalFrameRequiresAcceptance 覆盖几何、到期、拒收与恢复。`--draw3-layers-test` 在形状编辑和光标块上抽取红、绿、蓝像素，并读取手动合成的底图作对照。

## Scenario: 绘制小对象创建计数（纹理尺寸 C，2026-12-05）

- `InkRenderer::DrawObjects()` 返回单调累计的 `DrawObjectCounters{d2dTargetBitmaps, renderTargetViews}`，每次实际新建时加一（命中缓存不计）。
- `[Draw3Diag][layers]` 行末输出 `d2dTargets=`、`rtvs=`，即上次报告以来的差值。基线在呈现器绑定渲染器时与诊断开启时重取；渲染器换绑导致计数回落时，基线归零。环境切换期间新旧会话共用同一渲染器，旧会话的末次报告可能计入候选会话首帧的创建，这只影响诊断口径。
- 测试要求：`--draw3-layers-test` 断言对齐临时纹理预热后 RTV 保持同一对象；手动合成预热时新建位图数等于新建块纹理数（单位图），轮换备用纹理的连续重画中两项计数都不增长；原生光标块连续重画不新建 RTV；带 HWND 的 D2D 互操作（`--draw3-renderer-pixel-test`）断言 flip 交换链后备缓冲经 D2D 绘制后仍能 `Resize`；D2D 互操作自检断言后备缓冲位图同代次命中、`D2DERR_RECREATE_TARGET` 后恰好重建一次；状态指示器离屏自检（`--bar-eraser-offscreen-test`）断言布局不变的连续帧 `drawObjectsCreated_` 不增长，主按钮平移后沿用缓存的绘制与清空缓存重画逐像素一致。
- DComp 路径每次更新仍新建 1 张位图（光标图集分支为 1 个 RTV），这是接口约定所致的预期结果，不算回归。

## 白板控件帧节拍诊断

### 范围与入口

涉及白板控件的 Draw3 期限、候选或呈现统计时适用。Draw3 启动时读取 `INKEYS_WHITEBOARD_PACING=1`。统计由绘制线程持有，使用 QPC 毫秒和固定大小的数值采样，`ReportWhiteboardPacing(double nowMs, bool flush)` 约每秒汇总 `[WhiteboardPacing]`，退出或重建时可刷新。诊断关闭时跳过新增计时和日志。

### 字段与边界

- `manualSubmits` 统计手动合成实际提交成功的次数（含纯画布）。按本次提交的上层变化分类，`manualCursorOnly` 仅光标层变化，`manualWithControls` 含控件层变化，均可与画布同帧。顺延层不计入变化，纯光标窗口也输出汇总。
- `totalManualDamagePx` / `maxManualDamagePx` 是输出损伤的累计面积和单次最大面积（像素），按裁剪、合并、补入重试与当前 flip 缓冲欠更新区域后的矩形求和。
- `totalManualComposeMs` / `maxManualComposeMs` 是从底图恢复到相交块混合结束的 CPU 侧累计及单次最大耗时。`totalManualPresentMs` / `maxManualPresentMs` 单独统计 `Present1`（同步 ULW 为 `UpdateLayeredWindowIndirect`）调用的累计及单次提交最大耗时，单位均为毫秒。两项只统计成功提交，均不代表屏幕显示延迟。该开关只在白板目标上启用，白板不走 ULW；ULW 异步读回批次在帧外完成，不保证计入，也可能与本帧采样错配，不能用于 ULW 的定量对照。
- `deadlineWakeSamples` 和 `maxDeadlineLateMs` 采集确实选中控件期限且自然超时的等待。输入提前唤醒、判断时已到期及其他期限唤醒不计入。零样本表示本窗口没有观测到符合条件的等待。
- `inkBatchAdmissionMs` 是候选从到期到开始准备的历时。`inkBatchWorkMs` 是同一轮整批准备的耗时。`inkBatchPlanMs`、`inkBatchRasterMs` 与 `inkBatchMaxTileRasterMs` 是实际工作中的细项，块光栅为 CPU 侧历时并包含 surface 或纹理准备。`inkBatchSubmitMs` 是就绪到受理的历时。
- `inkUiGapSamples` 只取同一次接触内相邻、确有画面变化的 UI 受理，覆盖独立提交与随画布合成提交。对应的最长间隔和阶段记录通过 `worstInkUiRevision` 关联。空批次跳过，接触结束断开间隔链，报告窗口切换保留同一次接触的前次受理。
- `canvasGapP95Ms`、`canvasGapP99Ms` 取同一次接触内的成功画布提交。`firstCanvasLag*` 从 Draw3 识别接触开始计时。分位数按每个报告窗口的 1 ms 固定桶估算，超过 128 ms 的尾桶使用实测最大值作上界。应用受理与屏幕显示是不同测量点。

### 验证与判读

无窗口 `--composition-clock-only` 覆盖整批准备计时、空批次排除、接触边界、最慢接触内候选和有限分位桶。开启诊断时按同一输入对照画布与 UI；读取同一修订的阶段数据。候选失败或取消走原回收路径，阶段累计可进入当前窗口，失败或未受理的候选不进入可见 UI 间隔。接触内性能验收使用 `inkUiGap*` 与样本数，`maxUiGapMs` 仅作辅助排查，跨窗口相邻受理可能横跨空闲。准备耗时可结合 `inkBatchMaxTileRasterMs` 判断单块成本。

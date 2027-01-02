# 画布等待、诊断输出与设置输入边界

本合同来自 `10-14-canvas-freeze-investigation` 及四个修复子任务。四项分别有确定的触发条件；不能由修复这些缺陷推定所有“UI 可操作而画布无响应”的用户现场具有相同根因。运行结果与平台边界见任务的验证报告。

## F1：Draw3 标准流诊断不得阻塞绘制与 RTS

### 1. Scope / Trigger

修改 Draw3/RTS 的 stdout、stderr 诊断、配对 debugger mirror、控制台初始化或主程序诊断输出器的退出时适用。真实 UInk/索引保存和显式开启的独立尾轨迹文件协议不属于可丢弃诊断。

### 2. Signatures

生产实现为 `Draw3.DiagnosticOutput.h/.cpp`，命名空间 `Inkeys::Drawing::Draw3::DiagnosticOutput`：

- `Available(Stream = Stream::Output, bool mirror = false) noexcept`。
- `Write(Stream, const char*, size_t, bool mirror = false)`、`Text`、`Printf`、定长 RAII `Line` 和 `Wake`。
- 唯一串行 owner 持有 `Session`，调用 `Start()`、`Stop()`、`Snapshot()`；`StopResult` 为 `Disabled / Stopped / IsolatedPending`。
- 早退命令 `app/draw3-diagnostic-output`，严格要求只有该参数；harness 关闭或多余参数返回 2，不启动 GUI。固定 helper fixture 必须在 harness 关闭时不参与编译。

### 3. Contracts

- 生产者只尝试路由与队列锁，不执行外部 I/O、阻塞取锁或同步 fallback。固定 `RecordCapacity=1024`、`TextCapacity=4096`；满、争用、关闭时可以丢弃诊断，不能影响业务准入。
- `Printf/Line` 及 Cursor/FrameTiming 在格式化前检查目的端可用性；其他已审入口按诊断开关可先做定长预格式化，再由 `Write/Text` 检查接纳，不宣称全部调用点在无 sink 时无格式化开销。`Line` 用本地定长缓冲，长记录标记 `[truncated]`。API 保留调用线程的 `GetLastError`。Cursor 重新启用可重置序号；序号标识生产事件，不保证跨线程取号顺序等于入队顺序。
- 唯一独立 worker 持有标准句柄副本，在队列锁外写原 stdout/stderr；原配对 mirror 也由该 worker 执行。部分写继续，零进度/断管/错误禁用对应端并更新接纳掩码，其他端仍可用；本 Session 不自动重连坏端。没有任何可用端且无 debugger 时不建立 worker。
- Snapshot 区分 accepted/written/full/contention/closing/truncated/sinkErrors 等；存活的停读端恢复读取后可输出统一 drop 摘要。truncated 仅计统一输出器自己的截断，上游 Cursor 320 字节截断有独立文本标记；不可用端的入口早退也不全计入 closing，零计数不能证明所有上游事件/文本完整。不能把 lossy 日志当成完整事件链。
- `Stop` 从首次进入起共享同一个 1000ms 绝对期限，最多 100ms drain，再重复 `CancelSynchronousIo` 和短等待。`ERROR_NOT_FOUND` 不证明后续没有 I/O，必须覆盖最后检查与实际提交之间的窗口。
- 只有路由解除且真实 worker signaled 后才释放 state/event。超期只保留一份不引用 Draw3、HWND、COM 或 owner 栈的独立状态，禁止第二 worker，不无限 join、不 `TerminateThread`。普通 15 秒退出监督或测试父进程强杀不算正常 Stop 通过。

### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| stdout/stderr pipe 读端存活但停止读取 | 阻塞只发生在诊断 worker；生产者有界返回，队列不增长到固定容量之外 |
| 无目的端或初始化失败 | 不发布半初始化路由；重复 Stop 安全 |
| 单端损坏 | 禁用该端，其他端继续，不在业务线程补写 |
| 首次取消早于实际 WriteFile | 后续取消仍能结束真实 pipe 写入 |
| 无法取消的外部 I/O | `IsolatedPending`，独立状态保活，后续启动被拒绝 |

### 5. Good / Base / Bad Cases

Good：停读管道时仍能画出新笔迹并正常退出。Base：普通文件与畅通管道保持目的流和文本字段。Bad：把同步 `cout` 换成绘制线程排空的队列，最终仍在同一绘制线程调用 WriteFile。

### 6. Tests Required

真实生产自检覆盖双目的端、实际 pipe 背压、恢复、部分写、四生产者饱和、断管、取消提交间隙、隔离和 GetLastError；实际 Cursor/HRESULT/PptTiming helper 进入同一生产输出器，并在普通文件中核对字段；真实 pipe 背压由独立用例覆盖。完整产品另验证停读时新墨迹、工具、Clear、设置响应与自然关闭；普通 console/QuickEdit、真实触摸/笔及 Win7 分别记录。所有直接编译迁移源的消费者必须链接同一实现，当前包括 Inkeys、InkeysHeadlessTests、inkStrokeModelerTestTests。

### 7. Wrong vs Correct

Wrong：RTS 入队，绘制线程 Flush 时同步写控制台；Stop 第一次取消返回 NOT_FOUND 就永久 join。Correct：业务线程只发布定长记录，唯一输出 worker 承担外部 I/O；按同一绝对期限重复取消并保留无法结束的独立状态。

## F2：PPT 已提交 UInk 的暂时不可读必须保留 IoError

### 1. Scope / Trigger

修改当前进程 PPT 冷 lane 加载、页导入、worker completion 或重试闸门时适用；与 [PPT slot 存储合同](draw3-integration.md#scenario-ppt-三态-slotuink-按页保存与当前进程恢复) 和 [uink-storage.md](uink-storage.md) 一起使用。2026-11-26 起底层改为 `PagedInkStore` 按页读取，下文原则不变。

### 2. Signatures

`PagedInkStore` 的 `LoadLane` worker 按确认目录对每页调用 `ReadUInkPage`（L2 `ReadRange`）；产品复用既有 current-load retry helpers 和 CLI `app/draw3-ppt-current-load-retry`、`app/draw3-pending-topology-load`，不新增无限重试入口或用户配置。（旧 `PresentationAutoSaveService`/`ReadUInkFile` 已删除。）

### 3. Contracts

- 读盘 I/O 失败（打开、共享冲突、定位、读取）时，回执保留读取失败及系统错误码，不能当作不存在文件并安装空白画布；“从未写过的 lane”只由内存中的确认登记判定，不由磁盘结果推断。
- 页身份（GUID/绑定/`pageIndex`/稳定页 `slideId`）、确认边界与结构检查继续按各自语义整页失败；页段部分损坏只降级不失败（见 uink-storage.md）。本进程不读其他进程的文件，旧 foreign session/track 策略随旧服务删除。
- 当前目标自动重试沿用四次预算及 250/500/1000/2000ms 退避。目标/代次变化、退出与迟到 completion 的原门控保持；Loaded 且已有恢复点的路径在真实 materialize/install 成功前不提前开放准入；已严格确认 NotFound 的独立空槽仍按原语义初始化，无需虚构一次 materialize。

### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 已选中提交文件临时共享冲突 | IoError 进入有限重试；解除占用后同目标恢复原墨迹 |
| source/key/workspace/revision 或内容严格校验不符 | 保持原拒绝/隔离语义，不因新分支安装错误数据 |
| 四次预算用尽 | 保持原耗尽语义，不自动无限尝试 |
| 目标、generation 改变或 PrepareExit | 不让旧 completion 改动新目标 |

### 5. Good / Base / Bad Cases

Good：短暂独占读取冲突解除后恢复已保存笔迹。Base：未修改的 warm slot 与正常 cold load 行为保持。Bad：将任何无 snapshot 情形都标记为 SourceChanged，使暂时 I/O 错误直接进入 manualOnly。

### 6. Tests Required

生产 CLI 必须用真实 worker 保存非空 UInk、真实不共享文件句柄制造失败、真实 completion 驱动既有重试并 materialize/install，核对原笔迹；保留预算、目标/代次/退出用例，覆盖页身份不符、坏 header 和截断 tail。`--paged-ink-store-only` 另验证页读取失败与降级分类；文件回归不代替真实 Office/WPS 联动。

### 7. Wrong vs Correct

Wrong：`读盘失败 -> 无快照 -> 当作空 lane -> 安装空白`。Correct：保留读取失败进入有限重试，其余结果继续身份与结构检查，成功后才安装对应目标数据。

## F3：橡皮 idle 交接必须保留下一次有效 Move

### 1. Scope / Trigger

修改 SpeedEraser 静止判定、coordinator Move mailbox、活动等待、deadline 或重启复位时适用。默认活动 Move 仍允许覆盖合并，不改成每 packet 内核通知。

### 2. Signatures

- `ContactInputCoordinator::ArmIdleMoveWake()`、`DisarmIdleMoveWake()`。
- `PublishMove(...) noexcept`、`TryReadSnapshot(...)`、`CaptureWakeGeneration()`、`WaitForWake(observedGeneration, timeoutMilliseconds)`。
- Controller 的生产 `EraserContactsIdle`、`WaitForEraserIdle` 同时被 Run 和 `app/draw3-control-fence` 的确定性回归调用。

### 3. Contracts

- 单消费者在决定 idle 后先 arm；使用每个仍有效 runtime 的真实 mailbox sequence 与 `lastConsumedSequence` 复查，终态、失效 handle 或不稳定快照均返回外层重读，不能入无限等待。
- 成功发布且路由匹配的 Move 以 `acq_rel exchange(false)` 消费一次订阅，再调用既有 `SignalWake`。非法/被拒 Move 不消费订阅；无订阅的普通 Move 不额外唤醒。
- 等待沿用本帧消费前保存的 `frameWakeGeneration`，不能在复查后重新捕获代次吞掉通知。arm/disarm 同样为配对的 RMW；有 deadline 的 idle 分支也走该握手。
- RAII 在正常返回、退出和异常时 disarm；Reset 只能在原生产者与消费者均已停止的边界清除订阅。Up/Cancel/control、接触面积和重连语义保持。

### 4. Validation & Error Matrix

| Move 到达窗口 | 必须保留的证据 |
| --- | --- |
| 最后消费后、arm 前 | arm 后真实 sequence 复查发现变化 |
| arm 后、复查前 | 一次通知与 sequence 至少一路保留 |
| 复查后、实际 wait 前 | 帧初 generation 仍能发现已发通知 |
| 已进入 WaitForWake 且尚未返回 | 通知唤醒，不依赖 Up 或额外 control |

### 5. Good / Base / Bad Cases

Good：按住橡皮直到收敛，继续 Move 即继续擦除。Base：持续移动时仍合并 mailbox，不每包 SetEvent。Bad：等待固定 generation，但 Move 永远只覆盖 mailbox，必须 Up 或其他窗口控制命令才能恢复。

### 6. Tests Required

生产 helper 用 Touch/Pen/MouseLeft/MouseRight × 四个交接窗口 × 有/无 deadline 共 32 组，验证共享 idle helper 的通知协议（测试 deadline 为传入的人工 2000ms），不能替代完整 Run/Host/GPU 或真实 area/reconnect deadline 计算；第四窗口以 WaitForWake 进入计数及短时间未返回确认，不声称进行了内核阻塞采样。成功条件不能依赖 Up 或隐藏 Host 注入附加的 ControlWake；另测 deadline、退出、异常、终态及失效 handle。headless 覆盖无订阅、一次订阅、burst、多接触、拒收/隔离与 Reset。逻辑设备枚举测试不等于真实触摸/笔硬件验收。

### 7. Wrong vs Correct

Wrong：复查后捕获新的 generation，再等待；或任何 Move 都发内核通知。Correct：一次 arm、复查真实已消费序号、等待帧初 generation，离开等待即 disarm。

## F4：设置隐藏必须结束原生捕获和旧 ImGui 输入会话

### 1. Scope / Trigger

修改 Setting 的 Hide/HideAll、快速重开、WM_SHOWWINDOW、捕获与 session 生命周期时适用；保持 [Setting 统一渲染与业务队列](rendering-and-ui.md#setting-统一渲染与业务队列合同) 的线程所有权。

### 2. Signatures

`Window::Service` 的 Setting owner-thread 隐藏事务；`SessionState::SetVisible(bool)`、`InvalidateSession()`、`Resolve(epoch, hasResident, hasPresentation)`、`InputResetSerial()`、`ConsumeInputReset(serial)`、`CommitEpoch(epoch)`、`ReleaseResident()`；Setting WndProc 的早期 `WM_CAPTURECHANGED`、`WM_SHOWWINDOW(FALSE)` 分支。

### 3. Contracts

- Hide、HideAll 与 Show 遇到 shutdown 的回退均在真实 HWND owner thread 检查 `GetCapture() == settingHwnd` 才 `ReleaseCapture()`；helper 不主动释放其他 HWND 的捕获，不全局取消 Draw3/RTS contact。可见 owned Setting 的原生 `SW_HIDE` 可能因系统激活切换取消同输入队列捕获，测试须与同条件原生隐藏对照；已经隐藏后重复 Hide 则必须保留其他 HWND 后来获得的新捕获。
- ReleaseCapture 可同步重入 WM_CAPTURECHANGED，该消息在 ImGui guard 前返回。原生隐藏消息也在该 guard 前处理，只用短状态锁 InvalidateSession，锁外请求 Settings 帧，不新增 owner 等待 render 的边。
- 逻辑 Hide 锁存失效；Show 和旧帧 CommitEpoch 不能清掉。迟到的实际 native Hide 也失效当前 session，但不覆盖更晚的逻辑 Show 意图。
- 输入失效通过独立序号传递：原渲染 owner 清理 IO 队列、键鼠与 ActiveId，并经 Win32 backend 的按键释放路径清除内部掩码，再消费本次观察的序号。后到的 Hide 留待下一帧，普通隐藏仍保留 context/backend/字体/SRV；呈现和设备资源按常驻会话合同管理。不在 HWND owner 直接改 ImGui 全局 IO。

### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 内容区 Down，按住时 Alt+F4，再正常 Up | 隐藏后不再捕获；同位置工具点击立即生效 |
| 捕获已经转移其他 HWND | 隐藏设置不释放其他窗口的捕获 |
| Hide→Show 合并或旧 Resolve 后才 Hide | 输入状态必须清理，旧 Commit 或旧输入序号不能吞掉新失效 |
| 新会话已建立，旧 FIFO native Hide 才到达 | 再次失效输入，保留更新的 Show 意图 |
| 退出时按住或重复 Hide | 幂等清理，不新增跨线程等待 |

### 5. Good / Base / Bad Cases

Good：按住设置时关闭仍能点选橡皮，重开首次点击正常。Base：普通 X、resize、occlusion、epoch 和正常退出语义保持。Bad：只在非 owner 的 Setting::Hide 线程调用 ReleaseCapture，或只修捕获而复用旧 backend 的按下状态。

### 6. Tests Required

真实 SessionState 头文件回归覆盖锁存与全部交错。`platform/window` 的真实 WindowService 测试须出现 `PASS setting capture ownership`，验证 owner/其他 HWND/HideAll/shutdown；依赖真实前台的部分在 `platform/window-foreground`。完整产品另走内容区 Down→Alt+F4→Up→同位置工具点击，检查实际 capture、新线、重开首次点击、正常 X 和按住退出；独立 probe WndProc 不代替完整 Settings/ImGui 验收。

### 7. Wrong vs Correct

Wrong：owner 持 ImGui 锁清 IO，或 Show 直接清失效而复用旧 session。Correct：owner 只结束自己的捕获并发布失效，原渲染线程清理旧输入并消费观察到的序号；常驻会话不为 Hide/Show 重建。


## PPT 暂停恢复、目标应用与存储等待（2026-10-17）

### 1. Scope / Trigger

修改 PptInfo raw/descriptor 消费、Bridge target 去重、Host 暂停门或 PPT 存储锁时应用。运行验证边界见父任务本轮报告；不由组件通过推定真实 Office/WPS 或全部用户现场已解决。

### 2. Signatures

- `Business::PptTargetCache::Update(descriptorChanged, descriptor, trustedPage, trustedEndScreen, session)` 与 `Current()`：已观察状态与成功应用目标分别记账。
- `Business::MatchesPptPageUi(target, session, revision, page, total)`：同一生产回执匹配逻辑供 PptInfo 与 headless 调用。
- `StateBridge::RequirePresentationTargetRefresh(expected)`：仅标记当前完整 ready identity；下一次有效 `PublishPresentationTarget` 分配新 revision。
- （历史，2026-11-26 已随旧服务删除）`PresentationAutoSave` 的 `NamedMutexGuard::Acquire` 单次等待上限 1000ms。现行存储每进程只写自己的文件，无命名锁、无索引。

### 3. Contracts

- raw 与 descriptor 暂时不一致时保留 pending，不能因为 observed revision 已前进就丢掉目标更新。只有成功解析可信目标才清 pending；失败或旧 target 仍 pending 时不能作为可信目标发布。清缓存、会话变化和 legacy 路径保持重算。
- 页码 UI 必须使用已接受 target 的 pageIndex/totalPages，不能拼接另一次 raw 读数。Slide 和 EndScreen 身份仍严格区分。
- 暂停清 UI-ready 并标记当前 target 待刷新；重复暂停幂等。恢复后的同页发布取得新 targetRevision，经过现有 Controller、成功 Present、PageControl 提交再开门。旧暂停/旧 ack 不可命中新代；不得直接设 ready 或绕过未初始化槽保护。
- 锁序保持 productCallMutex → presentationTargetMutex → bridge mutex，无 bridge 持锁向 Host 回调。暂时闭门本身不重启 Host/RTS。
- （历史）PPT 命名锁与索引条款已随旧服务删除。仍有效的原则：读盘失败不返回“不存在”，按原请求身份失败并由既有有界重试推进；重试耗尽仍保留未读墨迹保护，不以空白覆盖旧内容。

### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| raw=A、descriptor=B，下一轮 raw=B、无新 envelope | 目标最终应用 B，正常 heartbeat 不重复生成 revision |
| 解析失败、未知页、快速跳页/结束页 | 保留 pending，后续可信最新状态可收敛，旧身份不能可写 |
| 同页暂停占位被 UI 合并 | 恢复目标版本变化，真实新回执可以发送；旧 ack 拒绝 |
| refresh 后无效目标发布 | 失败不消耗待刷新状态；后续有效发布仍换 revision |
| 外部进程长期独占 PPT 文件 | Load 有限失败进入重试；Save 失败页保持 dirty；后续可恢复，不写空白 |
| 重试预算耗尽/身份冲突/损坏文件 | 继续安全停写；不能把数据保护解除冒充修复 |

### 5. Good / Base / Bad Cases

Good：同 descriptor revision 下 raw 追上后应用目标；同页恢复用新 revision 取得新 UI 确认。Base：未暂停的等价 heartbeat 仍去重。Bad：每个观察循环强制发新版本造成永远追不上，或超时后直接安装空白文稿。

### 6. Tests Required

`python Tests/run.py --all` 直接执行生产 cache/resolver/Bridge/回执谓词，覆盖到达顺序、重复观察、快速变化、失败后重算、拓扑、EndScreen、场次及 refresh 生命周期。（历史：旧 `--presentation-autosave-only` 的命名锁用例已随旧服务删除。）现行 `inkStrokeModelerTestTests --paged-ink-store-only` 覆盖加载不越过同页未落盘写入、读盘失败不当作空 lane、释放占用后旧墨迹可读。完整 Debug|ARM64 solution 编译。真实 Office/WPS、Host/GPU/PageControl 时序另验；禁止窗口期间不得执行默认 HWND suite。

### 7. Wrong vs Correct

Wrong：把 observedStateRevision 推进当作 target 已应用；暂停清 ready 后复用 UI 已确认过的 revision；对跨进程索引锁无限等待。

Correct：目标应用有独立 pending 状态；暂停后的可信发布产生新 revision 并等待真实完成；锁获取超时传播 IoError，同时维持墨迹安全准入。

## Setting 附加的排序补充

`PrepareSettingZOrder` 在 Drawpad owner 已建立且需要刷新时，由业务或状态协调线程同步请求一次根置顶。准备只检查 Setting 与 owner 的窗口身份，忽略根刷新结果。Setting owner 线程不等待 Overlay 根刷新。用户请求显示 Setting 时仍走正常显示与激活路径。白板环境下 Setting 的 owner 是白板窗口，不请求桌面根置顶（见 rendering-and-ui.md“独立白板窗口下的窗口层级与设置 owner”）。

## PPT 已接受请求的终态交接（2026-10-18；2026-11-26 存储层更新）

### 1. Scope / Trigger

修改 PPT（及同模式的 Desktop）Save/Load 接受、worker 完成发布、Host 转交 CanvasCommand 时使用。终态所有权保证不扩展到全部产品分配/GPU/Office 异常。2026-11-26 起存储层为 `PagedInkStore`/`DesktopInkSnapshots`，Desktop 日索引与命名锁已删除。

### 2. Signatures

`PagedInkStore::{Save, Load, Take}`（PPT 每文稿一个，Host 注册表持有）与 `DesktopInkSnapshots::{Save, Load, Take}`；`WindowController::TryEnqueuePresentationCompletion` 等预留槽与现有命令消费；`Host::Impl::DrainPresentationCompletions`；生产 CLI `app/draw3-ppt-completion-delivery` 仅在既有 presentation harness 开关中编译并在正常 GUI 初始化前分派。

### 3. Contracts

- 在返回 Accepted 前预留工作链表节点、shared completion 及原请求完整身份；分配失败在接受前返回 Invalid。原 ReplacedPending 的相邻 Save 合并语义保留，不承诺被主动取代 Save 各有一个终态。
- worker 的工作链表也是 service 成员；MSVC 空 std::list 的 sentinel 可能分配，不能出队后再临时创建链表。处理失败把预留终态改为同身份 IoError，不能丢失 loadKind/pageGuid/intervalOrdinal/slotGeneration。
- 完成发布用同一节点 splice；共享取出不分配。Host 保留尚未交付的 shared completion，只有 WindowController 成功接受才释放。
- 专用单槽终态与普通命令按接受时位置合并为同一 FIFO；后续目标不能跨终态合并，终态消费后发 wake 推进下一项，不依赖新输入。Detach/重启清槽与计数；Host 待交付状态仅在绘制 owner join 后重置。
- （历史）Desktop root+date 命名锁与 PPT root 锁已随旧服务删除；现行服务的终态合同见 [uink-storage.md](uink-storage.md)：准入时预留、成功/失败/合并/关闭取消各恰好一次、投递不分配。

### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 接受前节点/身份/shared 分配失败 | Invalid；不留下 accepted 请求 |
| 已接受 Current/PreviousInterval 在 worker 抛异常 | 原完整身份 IoError；旧非空墨迹文件不变 |
| 完成发布和共享取出时实际 operator new 故障已 armed | 不发生分配、不丢终态 |
| 专用终态槽已满 | Host 保留下一项，消费前项后的 wake 可继续推进 |
| 普通命令/目标命令跨终态 | 原 FIFO 保持，目标不跨终态合并 |

### 5. Good / Base / Bad Cases

Good：已接受 Load 在处理异常后仍收到同身份失败，释放占用后恢复原墨迹。Base：普通成功读写、目标去重与拒收保护保持。Bad：先从 service 丢弃终态，再 make_shared/deque push，异常后 Controller 永久保留 loadPending；或超时直接视为 NotFound。

### 6. Tests Required

`--paged-ink-store-only` 与 `--desktop-ink-snapshots-only` 覆盖准入预留、worker 异常、关闭取消与恰好一个终态；生产 completion CLI 执行真实 Host drain、WindowController FIFO、wake 与重启，额外参数返回2且不得启动GUI。完整 Debug|ARM64 solution 验证非 DRAW3_TESTING 产品路径。真实 PowerPoint 翻页/暂停/结束页/重入另验；组件通过不能代替设备现场证明。

### 7. Wrong vs Correct

Wrong：用成功计数或 worker 已处理来推定 Controller 已收到终态；捕获异常只记日志后继续。Correct：接受前预留终态所有权，处理失败保留原身份，worker→Host→命令入口每一步显式转交且不丢失。


## Overlay 根窗口置顶（2026-12-02）

### 1. Scope / Trigger

启动、周期刷新、PPT 放映进出、定格开启、工作区切换、Setting 改挂和异常恢复通过 Window Service 提交根窗口置顶；离开白板的环境切换事务在 T5a 以明确的目的环境抬桌面根。工作区策略仍单独核验样式和 region。

### 2. Signatures

`Service::RequestTopmostRefresh(RootRaiseTrigger, DWORD timeoutMilliseconds = 1500)`、`Service::RequestTopmostRefreshAsync(RootRaiseTrigger)`、`Service::RequestWorkspaceRootRaise(bool presentation, std::uint64_t transaction, stillDesired)`、`RaiseEnvironmentRoot(environment, trigger, txId, command)`、`PrepareSettingZOrder(bool forceRefresh)`；`Detail::RootRaiseEnvironment{Overlay, Desktop, Ppt, Whiteboard, Inactive}`、`Detail::RootRaiseState{Suspended, NoRoot, Stale, EnvironmentInactive, Executed, Failed}`、`Detail::RootRaiseBand(environment, overlayTopmost)`、`Detail::RootRaiseNeedsSettle(bandChanged, ownershipChanged)`。

### 3. Contracts

- `OverlayRootRole()` 选择当前可用角色，依次尝试 MagnifierHost、DrawpadPresentation、Drawpad、Bar（2026-12-03 起 Freeze 角色已删除）。带区由环境和 `overlayTopmost_` 决定：桌面／PPT 按策略使用 `HWND_TOPMOST` 或 `HWND_NOTOPMOST`。独立白板显示期间环境判定为白板，`RootRaiseBand` 对白板与不活动环境返回空，`RaiseEnvironmentRoot` 不调用 `SetWindowPos`，结果为 `EnvironmentInactive` 并按成功返回；白板窗口无 owner、非 TOPMOST，不在根置顶候选里，失去前台也不抬桌面根。
- 每次根刷新先由 `RejoinStrayedMembers` 看一遍根下各成员的 `WS_EX_TOPMOST` 标志（用户 2026-12-23 批准的唯一例外）。标志与目标带一致时什么都不做；不一致的成员逐个用 `SetWindowPos(成员, 目标带, …, RootRaiseFlags | SWP_NOOWNERZORDER)` 补进目标带，再照常对根调用两次规整顺序。只读自己窗口的标志，不读 Z 序，也不据此判定刷新成败，因此不影响 Wine 与 Win7。成员归属沿 `GW_OWNER` 查到根为止，不能用 `GA_ROOTOWNER`：它不认非 `WS_POPUP` 窗口的 owner，会漏掉设置窗口。补过成员时记一条 `[WindowTopmost] result=rejoined members=0x…`，位号为 `WindowRole`；同一状态不重复记。
- 必须这样做的原因：owner 链断开后（对根调用期间置顶层最上面的窗口恰好消失、设置窗口刚改挂、或中间窗口被单独置顶），只要调用线程不是前台线程，系统就把掉队成员插回它原来的前一个窗口之后。那里若是普通窗口，对根重复调用永远无效且每次都返回成功，表现为主栏在上、画布在下、中间夹着放映窗口。覆盖层不激活，所以几乎一直处于这种情况。证据见任务 `12-23-overlay-topmost-not-applied` 的 `research/root-cause.md`。
- 除上一条外，owner 线程每次原生根刷新只对根调用 `SetWindowPos`，flags 为 `SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE`，由 Win32 带动 owned 窗口。稳定状态下调用一次；有成员切换过带，或触发原因为 Setting 改挂（`RootRaiseTrigger::Setting`）时，对根再补一次相同调用（`Detail::RootRaiseNeedsSettle`）。用户 2026-12-04 确认允许在需要时对根置顶两次，程序内不检查 Z 序；这与桌面画布早先的约束同源：窗口链建好后先置顶一次，RTS 初始化后再置顶一次。依据是 2026-12-02 在 Win11 26300 上的最小实验（可见与隐藏窗口结果一致）：带切换或新窗口刚改挂进 owner 链时，第一次调用只完成带的切换，owned 窗口可能暂时排在各自 owner 之下（主栏落到画布下方），第二次根调用后系统才把它们规整到 owner 之上（该实验没有覆盖断链后夹入普通窗口的情况）；已在置顶带内时一次调用即保持兄弟顺序并越过竞争窗；在已置顶 owner 下新建的 owned 窗口自动进入置顶带并位于 owner 之上。补调用仍只作用于根，不逐窗抬升，不读回层级。owner 在创建、重建和 Setting 改挂时建立。外窗可以穿插，刷新结果无需全局排序、兄弟顺序或带区读回。
- 普通刷新只执行根调用，不附带 Shell 全屏标记（全屏标记只属于独立白板窗口，由白板窗口自己发布）。PPT 提升只对目标窗做一次相对 Bar 的 `SetWindowPos`，带 `SWP_NOOWNERZORDER`，不激活窗口。PPT 分页窗首次显示也会相对 Bar 放置。
- 离开白板时活动环境尚未提交，`RequestWorkspaceRootRaise` 使用事务明确指定的目的环境（桌面或 PPT）抬根，触发源为 `Workspace` 并带事务 ID；它是尽力操作，失败只记日志，不使事务失败。
- 窗口层级强制规则——平时只对根调用、只补缺少标志的成员、不读回 Z 序——同样适用于环境切换事务里的设置窗口改挂（进入白板、离开白板、白板窗口重建）：改挂之后不得读取其他窗口的层级位置，也不得把设置窗口插到某个窗口的相邻位置。
- 启动前保留 `PrepareDraw3WindowTopmost` 的 HWND/代次身份校验，根置顶结果不影响其返回值。首帧同步刷新成功立即报 `InitialTopmostRefresh`。失败记录日志并继续启动，设置补报标记后由首次成功刷新补报一次。该里程碑权重为 0。
- 设置窗口归属失败由 `ReconcileSettingOwnerDesiredState` 重试：同一目标 250 ms 起倍增、封顶 2 s，目标变化立即提交。该命令完成会唤醒状态循环，失败后不退避就会形成每秒数千次的空转（2026-12-24 实测约 8000 次/秒），并拖住所有等待窗口回执的界面。由 `app/setting-owner-retry` 覆盖。
- 设置窗口改挂命令可以切换设置窗口自身的置顶标志，这是“只对根调用”的受控例外（用户 2027-01-01 批准），仅限 `SetSettingOwnedByDrawpad` 命令内部。原因：UIAccess 进程的置顶窗口在更高的系统窗口层，owner 与被拥有窗口不同层时 `SetWindowLongPtrW(GWLP_HWNDPARENT)` 报 87，两个方向都一样。顺序固定为：先解绑，再切换置顶，最后挂到同层的新 owner；新旧 owner 置顶状态相同时只改挂。以 owner 的 `WS_EX_TOPMOST` 判断，不用 `GetWindowBand` 做业务判断。由 `app/setting-owner-whiteboard-*` 覆盖顺序，真实跨层只能在 uiAccess=1 的主程序上验证。
  - 改动设置窗口归属的每条路径都必须经 `MoveSettingTo`（解绑 → 换置顶 → 挂到同层），包括命令内部恢复与命令过期后的通用回滚 `RestoreCommandSnapshot`；回滚要连置顶一起恢复并核对。2027-01-02 实测：回滚曾直接改归属，超级置顶下报 87 后永远不成功，设置线程拒绝后续改挂，白板从此打不开。用例 `app/setting-owner-expired-rollback`；普通权限测不到系统限制，真机探测见任务 `01-02-setting-owner-rollback-87` 的 `research/probe`。
- 排查白板退出时设置窗口改挂报 87，按同一事务核对 Test 日志的 `[SettingOwnerProbe]` 和 `[WhiteboardWindow]`。以当前进程的 `uiAccess` 判断权限，启动摘要的 `superTop=0` 不能排除 UIAccess。若失败后 `command recovered` 对应的 `target` 与 `actual` 均为白板，只能说明白板归属已恢复。确认挂回画布需核对目标画布句柄与实际归属。窗口层编号仅供诊断。
- 普通根刷新与 PPT 提升无需恢复兄弟顺序。需要回滚的 Set 策略恢复保存的带区或全屏标志，再按 `Recovery` 抬当前根。工作区回滚继续处理它实际改动的窗口状态。

### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 根置顶 API 失败 | 在调用线程保存原生错误码，按 `[WindowTopmost]` 边沿记录。Draw3 启动继续，工作区 Prepare 仍处理原生调用结果 |
| 正常刷新遇到外窗穿插 | 由根 API 和保留的局部操作决定返回值 |
| 独立白板显示期间刷新（含周期刷新、Setting 触发） | 不调用根 API，状态为 `EnvironmentInactive`，按成功返回，记未执行边沿（`reason=environment-inactive`） |
| 离开白板的 T5a 抬根 | 以事务指定的桌面或 PPT 环境调用根 API；失败只记 `[WindowTopmost]`，事务继续 |
| 暂停、根缺失或命令过期 | 跳过根 API，按原因记录未执行边沿 |
| Setting 附加成功或 owned Setting 显示 | 需要刷新时请求根置顶，按窗口身份与正常窗口操作判断结果 |

### 5. Good / Base / Bad Cases

- Good：桌面刷新只抬根，即使竞争窗穿插，仍可完成原生刷新。
- Base：Win32 继承带区与 owner 顺序。绘制态 Setting 保持 Drawpad owner；白板环境下 Setting 挂在白板窗口上，随它处于普通窗口带。
- Bad：链完整时仍对覆盖层逐窗调用、对覆盖层逐窗执行 `HWND_TOP`、对外窗穿插返回策略失败、用根置顶结果阻止 Draw3 Host 启动，或在设置窗口改挂后读取别的窗口的 Z 序位置再把设置窗口插到相邻位置；先改挂再切换置顶（超级置顶下报 87，白板无法退出）。

### 6. Tests Required

无窗口测试覆盖 band、owner 联动 flags、失败／恢复／未执行边沿以及根刷新失败不阻止启动身份判定。真实 HWND 合同验证根带区、owned 窗高于 owner、根越过竞争窗、外窗穿插不导致刷新失败、PPT 相对 Bar 放置及 Setting attach/show。用 `platform/window` 执行窗口合同，其中包含断链后夹入普通窗口的必定复现检查；`platform/window-foreground` 覆盖真实前台下的设置窗口。在其他系统上用任务 `12-23-overlay-topmost-not-applied` 的 `research/field-test/TopmostCheck.exe` 验证，它会主动弄断正在运行的 Inkeys 的窗口链并计时恢复。设置可点击、Wine 启动和外窗穿插的场景仍需实机验收。

### 7. Wrong vs Correct

Wrong：根置顶后枚举桌面窗口并逐个补抬覆盖层。Correct：按当前环境只调用根窗口（带切换或 Setting 改挂时对根补一次），保留 Windows 的 owner 联动。

## 插件窗口与覆盖层（2027-01-01）

来源：任务 `01-01-plugin2-a-windows`。接口与点位规则见 [plugin-host.md](plugin-host.md) 的 3.9.1，这里只写窗口线程一侧的约束。

- **分工**：全部逻辑在 `Window/Window.ExternalHost.h` 的 `ExternalWindowHost`（登记表在 `Window.External.h`）。`Window.cpp` 只通知目标建好、撤下、设置窗口改挂，并在动 owner 组之前建一个 `Scope`。插件窗口的位置只由覆盖层窗口线程调整；维护线程只探测、判断、提出请求。唯一例外是解除之后取消置顶，由调用方线程异步提交。
- **动 owner 组之前必须先探测**。挂着的插件窗口若停止响应，抬根、`SW_SHOWNA`、新建可见的同级弹窗、销毁可见的 owner 都会等到它恢复；`SWP_ASYNCWINDOWPOS`、拆开输入队列与事后解除都救不回来。`Scope` 开始时探测，总计不超过约 100 毫秒，没响应的先解除。`Execute` 对所有命令默认建 `Scope`，`LeavesOwnerGroupAlone` 只列实测不会被卡住的高频命令；新增命令不用登记，加进例外清单前要先实测。
- **挂接、换点位、场景切换后都要排一次位置**，在 `Scope` 最外层结束时进行，也就是抬根之后。不能只靠抬根：它保留同级窗口原来的先后，已置顶的窗口从主栏换到画布会留在主栏之上。也不能由别的线程异步提交：抬根先记下次序再等插件窗口响应，期间的调整会被旧次序盖回去，窗口就停在错误位置。每次排好写一条 `[ExternalWindow] … placed anchor=…`。
- **每次挂上都要拆开输入队列**（`ExternalWindowOps::SplitInput`）。系统会把 owner 与 owned 窗口的线程连到同一条队列，实测拖动时三分之一的鼠标移动 100 毫秒内没跟上，拆开后恢复正常，归属与层级不变。登记表的 `Apply` 是改归属的唯一入口，不要在别处改插件窗口的 owner。
- **维护线程**第一次挂接时启动，每 500 毫秒检查一次：没响应的解除，恢复的挂回，掉出置顶层的请窗口线程重排。
- **白板期间**仍不抬桌面根，固定点位的窗口照样在 `Scope` 结束时单独排好，用 `SWP_NOOWNERZORDER`，不会带出隐藏的桌面组。
- **销毁 Inkeys 窗口之前先解除**（`DestroyWindowFor` 里的 `Retire`）。别的线程上的 owned 窗口不会被系统连带销毁，但不先解除，两个线程的输入队列会一直连着。
- **定格排除列表**：固定 9 个角色之后追加 `FreezeExcludedWindows()`，`static_assert` 仍只约束固定角色。

## 场景准入与白板交接（2026-10-24）

### Scope / Trigger

修改主画布穿透、PPT/白板场景发布、CPU 文稿切换、成功呈现回执或 UI-ready 准入时适用。用户报告“白板往返后恢复”不能单独证明线程死锁或某个现场根因。

### Signatures / Ownership

- `Window::Service::SetClickThrough(role, enabled, stillDesired={})` 在窗口 owner 内核对实际样式并应用；`Window.CanvasPolicy.h` 的生产策略保留未完成的 FRAMECHANGED。调用方不得用共享 HWND/布尔缓存替代真实样式。
- `PublishProductWorkspace`、`PublishProductPresentationTarget`、`ClearProductPresentationTarget` 的可选 guard 在共享 `productCallMutex` 内执行，与白板权威发布使用同一提交边界。
- `PptSceneWorkspaceEpoch()` 仅允许 Inactive / Exiting 且没有白板进入意图的偶数 epoch 发布完整 PPT 场景；既有 `PptInputWorkspaceEpoch()` 继续在整个白板事务期间拒绝业务输入。UI 显隐仍依照白板事务，不把场景恢复权限当成控件交互权限。
- （2026-12-13）进入白板的环境事务从 `whiteboardSwitch.Begin` 之前到写回 committed 之后置 `whiteboardEnteringInFlight`，期间 `PptSceneWorkspaceEpoch()` 一律返回 0：进入中再点白板键会把意图改回 PPT、phase 变 Exiting，但白板尚未提交，若放行 PPT 轮询会走直接发布分支把场景改回 Presentation，Draw3 T2 永远等不到白板帧（12-11 实机卡 83 s）。进入结束后由既有“返回 PPT 暂存页”或普通路径处理新请求。Draw3 侧兜底：T2 正向场景已装好后帧工作区持续 3 s 不是目标即失败回滚并写 `[Draw3Diag][environment] … reason=scene-workspace-overwritten`；sceneReady 未就绪等正常等待不计时。
- `PresentationSceneNeedsReady()` 包含已有 commandScenePending；`TryLatchPresentationUiReady()` 只锁存当前精确身份的真实 UI commit。Host 在 presentationTargetMutex 内调用，最终 gate 仍需 CPU、UI、加载、停止及事务条件全部满足。
- 绘制 owner 的 `requestedWorkspace` 与 `requestedPresentationTargetRevision` 只记录最后实际入队的场景，不由旧 ready 回写；`PresentationSceneNeedsDispatch()` 同时核对已呈现工作区与最后请求，返回原场景也能退休过期请求。
- `CanvasCommand::requireSceneMatch` 仅为普通业务绑定接受时的 workspace/target；最终 PrepareExit 不受其阻塞。

### Contracts

1. 稳定态窗口样式失败保留现有 250ms 协调重试。guard 失效不应用旧期望；样式位已写但 FRAMECHANGED 失败时，下次即使读到相同位也必须完成刷新。成功必须读取实际结果，不能用入队/函数缓存推断。同 role 的样式调用尚未退栈时，嵌套请求只能报告未完成并保留重试，不能在旧写位之前提前确认新相位；applying 状态以 RAII 退栈，仅在 owner 停止后重置。
2. 白板 Entering/Exiting 保留当前意图，等待时发现 Bridge 偏离应重新收敛。迟到 PPT Desktop/target/clear 必须在提交点拒绝；完整白板往返不能让旧 epoch 复活。所有 desired 写入维护同一 epoch，包括功能关闭路径。PPT 退出后的工具收尾仍受非白板事务限制，在真实退出边沿先采严格 input epoch 再采工具 revision，提交时在白板意图锁与模式锁内核验；不得使用尾部晚采样的场景 epoch。PPT 调用方必须先拒绝 epoch=0（参数默认0保留其它 revision-only 调用语义）；窗口/产品同步必须在锁外。
3. `SwitchPresentationCpuSlot` 的完整拓扑候选、运行时/文档页数及目标页校验在权威 swap 前完成；候选失败不消耗旧文稿、target、历史 fallback。target 相等本身不表示完整切换成功；same-target 回执和业务检查也必须检查实际页及完整文档。
4. PreviousInterval 活动终态（成功或失败）解除加载后，只有已初始化且完整有效的活动 CPU 场景可以 stage 其实际 target；停放槽不替活动场景回 ready。补发回执须推动实际 Present，仍只在成功呈现路径 publish，不能硬填 Bridge 期望身份。
5. CPU 场景应用失败只保留一份最新待重试场景，250/500/1000/2000ms 封顶退避，并合并 Run idle deadline。新场景/最终退出取消旧责任；最新意图返回已经呈现的原工作区时，也必须根据最后请求下发恢复命令，不能只比较 Host 已呈现值。它与既有 current-load 四次 I/O 预算独立，不能重置或放宽文件保护。
6. 正常业务维持既有 FIFO。若场景前缀因故障未完整应用，绑定该场景的 Clear/Undo 等普通业务明确失败，不能落到其他文稿或随重试重复执行；记录非阻塞取消诊断，并报告 processed 终态，避免页面控制方无限等待计数。最终退出 ACK 必须可达。
7. UI 与 CPU 的 ready 到达顺序可以交换。真实 UI commit 先到则独立保存，commandScenePending 或 CPU 未成功呈现仍保持关闸；旧 session/target、暂停和其他 workspace 的回执不能恢复旧目标。
8. 准入原因日志只在条件变化时发布到既有非阻塞诊断输出器，不记录文稿路径/标题。`reasons` 位为：1 停止、2 场景交接、4 白板加载、8 缺可信 PPT target、16 CPU 身份未就绪、32 暂停、64 UI 身份未就绪、128 正在离开 PPT、256 消费者 fatal、512 显式恢复状态。日志不是完整可靠事件流。

### Validation / Failure Matrix

| 条件 | 必须行为 |
|---|---|
| 穿透请求交错、旧 guard、一次写入/FRAMECHANGED 失败 | 最新意图收敛；失败保留刷新责任；不依赖白板往返恢复 |
| 旧 PPT 发布越过白板进入/完整往返 | 提交点拒绝旧 epoch；Exiting 恢复最新完整目标 |
| same/parked lane 重绑失败、候选页数不一致 | 权威 CPU/旧墨迹不变；同 target 不能伪造成功；资源恢复后稳定目标可重试 |
| PreviousInterval 成功/失败，切走/切回，active/parked | 当前有效活动目标在真实 Present 后 ready；旧页/停放 completion 不确认别的场景 |
| 一次 UI commit 遇到短暂 CPU 未就绪 | 回执保留，CPU 恢复后无须 UI 重发或工作区切换即可开放 |
| 桌面 no-op 仍欠 commandScenePending | 补一次成功呈现回执并清理债务 |
| Desktop/Whiteboard → 失败或未 ready 的 PPT → 原工作区 | 即使 Host 仍报告原工作区，也发恢复命令；旧场景重试退休，不等待过期文稿的加载 |
| PPT 退出尾部遇到白板 Exiting、进入意图或完整往返 | 场景恢复权限不能授权工具切换；旧 workspace epoch 即使工具 revision 未变也必须拒绝 |
| 持续无效文档/损坏/身份冲突/停止 | 保持保护，不能伪造空白或超时开放输入 |

复用现有 no-window CanvasPolicy/桥接回归与 `app/draw3-fallback-stable-lane` 生产 CLI；无窗口提取探针只证明其实际生产块及模型，不代替完整模块编译或 Win32/Office/GPU 端到端验证。完整构建遵守根 AGENTS 的 solution、Debug|ARM64、ARM64 原生 MSBuild 与 Path/PATH 环境规范。GUI/隐藏 HWND 测试仍须用户明确授权。

## 场景保护、窗口期限与人工恢复（2026-10-24）

### Scope / Signatures

适用于拓扑冲突、输入消费者 fatal、窗口跨线程命令、Shell 全屏通知、设置业务取消、外部组件管道和画布恢复 UI。生产接口为 `CanvasRecoveryState`、`Host::RetryCanvasRecovery`、`RetryProductCanvasRecovery`、`ContactInputCoordinator::SetConsumerFatal`，以及 Window 的 `CommandReceipt` 和带 `stillDesired` 的白板窗口命令/Overlay 策略命令。

### Contracts

1. 拓扑冲突不再提交无 target、未初始化的空白活动槽。保留原 lane、页历史及存储身份，明确发布 `ProtectedConflict`。只有真实 Current load 已严格证明 NotFound，且整 lane 无墨迹、undo/redo、retained、排队保存或未决加载时，才可退休并分配新 generation；新槽仍须正常 Load/Present，不能继承旧 initialized/ready。
2. fatal 消费者是独立单调门，与普通场景、shortcut 准入作 OR。常规 PublishState、工作区切换、UI-ready、解除 shortcut 和手动重试均不能清除；只有真实生命周期 Reset 可以清除。保留旧 CPU 数据与已结束/仍在途线程的实际所有权。
3. 恢复状态按请求的 workspace/完整 PPT identity 归属。Host 保留最后实际 Controller 报告并按最新期望投影；消费前合并的目标往返不能丢故障，投影为 None 也不等于实际 owner 已恢复。Host revision 跨同实例 Reset 保持单调。重试必须携带当前完整状态并在 Product/Host 提交边界再次校验。旧场景、旧错误、停止中、fatal 或失效白板 epoch 不得接受重试。current-load 普通同目标重发不能重置四次预算，显式有效 token 才可重新尝试。
4. 场景准备/呈现连续失败进入可见恢复状态，平台期 attempts 封顶、等价发布去重，避免后台重试不断使 UI token 失效。加载未决时保留 load 故障归属。保留最新场景的后台恢复责任；本次新建 Recovering 时同场景 no-op 也取得实际 stage/Present 责任，不能留下无帧触发的恢复债务。真实成功 Present 才可发布 ready 和清除对应状态。
5. PPT 故障文本不是普通数字的 UI-ready。错误状态参与渲染和输入呈现身份，Down/Move/Up 及重试均拒绝旧 token；正常数字重新真实呈现后才允许 ACK。设置绘图页提供同一 token 的有序重试入口。受保护失败不能靠超时或按钮解除墨迹准入。
6. 白板 Exiting 遇到当前目标的受保护失败，可在实际隐藏两画布后结束窗口/UI 交接，保留工具栏/分页恢复入口；不能伪造 firstFrame、content revision 或 UI-ready。普通恢复中的场景仍等待真实帧，窗口 guard 在物理提交处校验相位和 epoch。已停止的 fatal 消费者仅凭完整故障令牌允许隐藏/穿透清理，不依赖 Running 再次为真；Reset 后旧清理失效，停止态清理保持 250ms cadence。
7. 跨线程同步窗口命令默认 1500ms，区分 Queued/Executing/Committed/Rejected/Expired/Cancelled。停止等待不表示操作未发生；在途失效后由 owner 撤回物理副作用，撤回失败保留唯一恢复责任并阻止新事务越过。周期刷新合并排队责任；同 owner 重入不能越过未完成原生写入提前报成功。独立白板窗口由程序自身显隐操作引起的同步 WM_SIZE 不产生新的用户意图，不能使外层命令自我失效。恢复屏障期间只允许按 HWND generation 锁存的隐藏/开启穿透覆盖，旧 snapshot 与 CanvasPolicy 不能撤销；Show/关闭穿透仍须通过屏障并真实成功。原生 SetWindowPos/owner 联动仍可能同步进入其他窗口过程，期限不能抢占这些系统调用。
8. Shell 全屏 COM 只在独立 worker 中调用，持有私有共享状态，按 HWND generation/thread/process 和最新版本过滤；不借用 Service 或 owner 栈。2026-12-03 起目标只有一个：独立白板窗口，显示且非最小化时为 TRUE，隐藏、最小化或销毁时为 FALSE；桌面根、Drawpad 与其余窗口一律不标记。白板窗口被激活或任务栏重建（`TaskbarCreated`）时使邮箱失效并重申当前状态；最小化/退出的最新 FALSE 必须补偿迟到的旧 TRUE，不能由旧版本确认新状态。标记首次失败记 Warn，持续失败不重复，恢复记 Info。停止/过期尝试 COM 取消，无法结束时仅保留固定一组后台状态，不启动第二组；窗口样式成功不依赖 Explorer 返回。窗口 owner 的 stderr/debug 诊断使用既有非阻塞输出与固定缓冲 UTF-8 转换，不在恢复路径回退同步写流。
9. Setting Stop 先传播取消到活动弹窗，再排空已接纳的持久化，未开始的外部操作不继续启动。宿主内已没有走命名管道的内置组件（旧版 SecRandom 组件已删除，改由 C# 插件 `sectl.secrandom` 提供）；可取消命名管道 `NamedPipe.h` 已随 IslandCaller 移到它自己的插件仓库（内置第三方插件，见 `plugin-host.md` 3.11），主仓库不再含这份代码；下面的约束是该文件自己的规则：connect/read/write 观察同一 stop token。取消后最多等 250ms；未完成的 OVERLAPPED、句柄和 buffer 独立保活，最多四项、每项 64KiB，有隔离项就拒绝新请求，真实完成后可回收。不得用栈 buffer 或静态析构释放内核仍引用的地址。
10. Bar 属性捕获 Start 只确认原生 Down 签发的逻辑票据；不跨线程 SendMessage 等待窗口。Stop/Cancel 与异步原生释放绑定精确票据，先取消后迟到 Start 不得复活，旧释放不能碰新 Down，投递失败保留释放责任。

### Validation / Limits

`python Tests/run.py --all` 覆盖 fatal 门、恢复身份/ACK、有限命令回执、混合 band 快照，以及真实 pipe 读写、取消和固定容量隔离；实际 HWND band/owner 传播仍属于明确授权后的窗口合同测试。现有生产 CLI `app/draw3-fallback-stable-lane`、`app/draw3-ppt-current-load-retry`、`app/draw3-pending-topology-load`、`app/draw3-control-fence`、`app/bar-state-mode`、`app/bar-input-worker` 与严格早退的 `app/setting-business-cancellation` 验证产品路径。

不得把上述检查宣称为所有 Win32/COM/GPU/磁盘调用永不挂起的证明。Host Start/Stop 的最终保存、`PagedInkStore`/`DesktopInkSnapshots` 排空、GPU Map 和真实 join 仍保留资源所有权；不通过超时析构、借用 Host 的 detached thread 或提前启动第二实例逃离。最终退出沿用既有进程监督，真实 Office/WPS、桌面 z-order 与设备现场另行验收。

## 场景窗口政策与恢复写集（2026-10-27）

- 本节适用于桌面与 PPT 之间的工作区交接。2026-12-03 起涉及白板的切换走环境切换事务（whiteboard.md“独立白板窗口与环境切换”），不经过 Prepare/Complete；带白板政策的 Prepare，或桌面组因白板而隐藏期间的 Prepare，都被拒绝。
- 同一工作区政策以Prepare原生回执→Render/Host/UI实际ACK→Complete原生回执交错推进。owner返回消息循环，不持协调/窗口锁等待渲染。目标输出身份改变必须重准备，不能用旧帧完成新几何。
- Prepare/Complete绑定同政策版本和捕获的主辅表面身份、实际几何与目标显示上下文；Display全局generation变化只触发相关事实重验，无关任务栏/别屏变化不应直接使政策失败。
- 只写实际需要变化的字段；原先“撤全屏、离开白板样式”两步已随白板窗口组机制删除。根刷新、Setting 正常显示和 Shell worker 仍独立，已完成的 workspace 不因这些操作失败而撤销。
- 新场景政策恢复只处理其实际修改对象，不恢复Bar/PPT无关几何/显隐。补偿绑定旧HWND/generation/region/property，不得重新按当前role取新pair执行旧CanvasPolicy；同owner重入、取消后在途回执和安全覆盖保持真实责任。
- 不相交的Bar/PPT几何与capture取消可继续；普通Show/关穿透/新政策仍不得越过旧Canvas恢复。设置页的协调故障重试使用点击时捕获的当前workspace失败版本，不能伪装成Host CanvasRecovery token，也不能旧按钮重试新请求。

## UI3 窗口回执与恢复边界（2026-10-28）

PageControl 的 render callback 不使用上述同步命令等待合同；通过现有 Window Service 的固定 candidate/receipt 非阻塞发布/消费。同步兼容接口仅留给仍需要它的非渲染或生命周期调用。窗口 owner 的真实失败/恢复、1500ms命令期限与250ms失败重试不因异步化放宽；停止等待不能当作 owner 已退休。

恢复严格按 candidate 写集：ULW 已定位的 verify-only 几何不得进入 native bounds 回滚；显隐补偿不能改变未写入的 style/owner/region。旧 HWND/generation 在安全 Hide 锁存前就必须拒绝；pair 第二窗失败保留完整恢复责任，半完成不允许发布成功。UI/协调器仅消费 owner 的 known 快照，不用实时 HWND 查询或 desired 判断 prepared/active。详细接口与测试矩阵见 [窗口候选合同](rendering-and-ui.md#ui3-原生窗口候选与真实回执2026-10-28)。

异步 Prepare/Complete 使用独立 WorkspaceWindowReceipt，actual payload/快照先于终态通知。取消后的 Executing 仍代表物理恢复责任；原政策、product、Host、PPT 和窗口真值全部核验后才可 Committed。通知复用 runtime revision，250ms 无进展检查和原失败次数/退避不变。Bar/PPT 的 ULW 和 owner 几何写入用相应 role lease 互斥；回滚未退休不释放 lease。UI SyncDraw3State 只发布状态/期望并唤醒协调器，不同步等待 Setting 或画布窗口。

## 场景：删除 Freeze 窗口后的窗口结构与定格（2026-12-03）

来源：任务 `12-02-step3-s4-whiteboard-window` 的 S4d，父任务决定 D5。Freeze 窗口原先承担白板背景、任务栏锚点和最小化／关闭消息，这些职责已由独立白板窗口与 Draw3 背景栈取代（whiteboard.md）；本场景记录删除之后桌面覆盖层的结构和仍然保留的定格功能。

### 1. Scope / Trigger

修改 overlay owner 链、`OverlayRoot()` 的回退顺序、定格功能、放大镜排除表、启动里程碑权重或教学安全模式的故障槽时适用。

### 2. Signatures

- `Window::WindowRole`：`MagnifierHost, MagnifierChild, DrawpadPresentation, Drawpad, PptBottomLeft, PptBottomRight, PptMiddleLeft, PptMiddleRight, Bar, Setting, DisplayObserver, Whiteboard`，没有 `Freeze`。
- `Service::OverlayRoot() -> HWND`。
- 定格业务状态仍在 `Inkeys.UI.Freeze`：`Toggle()`、`Snapshot()`、`SetStateObserver()`、`DeactivateIfRevision(revision)`、`IsSupported()`、`IsActive()`；模块名与符号名沿用“Freeze”，指的是定格功能，不是已删除的窗口。
- `Startup::Milestone::Draw3FirstFrameCommitted`；`FailureSlot`（`Helper.Fatal.h`）；`BuildCurrentFilterList()`（`IdtMagnification.cpp`）。

### 3. Contracts

- **已删除**：`WindowRole::Freeze` 及其规格、创建销毁、样式与工作区状态；TopWindow 线程里对它的显示与就绪标志；`IdtFreezeFrame.cpp/.h`（向该窗口提交 ULW 的线程、PPT 加载页显示、`FreezeRecall` 提示）；`FailureSlot::Freeze` 与 `Reason::FreezeFailures`；UI3 `Client::WhiteboardFreeze` 与调度槽；`Whiteboard.cpp` 的 D2D 背景目标、ULW 提交、原生回执与相位跟随（连同 `Whiteboard.PatternFollow.h`、`Whiteboard.BackgroundState.h`）；Draw3 的 `ExternalFreeze`、视口发布函数与跨线程回调；`Log::Module::Freeze`。
- **owner 链**：`MagnifierHost → DrawpadPresentation → Drawpad → Bar／四个分页窗`，启动创建与动态重建一致。放大镜宿主缺失时 `DrawpadPresentation` 没有 owner，并成为根。Drawpad 仍是 `DrawpadPresentation` 的顶层 owned popup，不是 `WS_CHILD`。独立白板窗口不在这条链里。
- **`OverlayRoot()`**：按 MagnifierHost、DrawpadPresentation、Drawpad、Bar 的顺序取第一个存在的窗口。根置顶的规则见上文“Overlay 根窗口置顶”。
- **定格功能保留**：开关逻辑、与 PPT／白板的联动（进入时关闭并标记不可用）不变；定格画面由放大镜窗口显示，`MagnifierThread` 仍是唯一的更新与显示协调入口。进入白板的环境切换事务在隐藏桌面组之前，若定格开启先用 `DeactivateIfRevision` 关闭，返回桌面时放大镜宿主按已隐藏处理。
- **启动**：启动不再等待或显示旧窗口。里程碑 `FreezeFirstFrameCommitted` 已删除，它的 25 单位并入 `Draw3FirstFrameCommitted`（45 → 70）。权重表共 40 项，`static_assert(NominalTotal() == 1000)`；`InitialTopmostRefresh` 仍为 0。
- **故障槽**：旧表面连续失败不再有专属的 fatal 原因；其余原因保持已有崩溃报告里的编号（`ThreadHang` 仍为 6）。
- **放大镜排除表**：9 项——MagnifierHost、DrawpadPresentation、Drawpad、四个分页窗、Bar、Setting，数量由 `static_assert` 锁定。其后追加插件登记的窗口，见“插件窗口与覆盖层”。
- **诊断**：`[WindowSnapshot]` 的角色表去掉 Freeze 字段，包含 Whiteboard。
- **白板 UI 模块**：`Whiteboard.cpp` 保留页快照、主题、翻页状态、布局通知与 PageControl 生命周期，不再绘制画布背景。

### 4. Validation & Error Matrix

| 条件 | 必须行为 | 证据 |
| --- | --- | --- |
| 放大镜宿主存在 | `GW_OWNER(DrawpadPresentation) = MagnifierHost`，`GW_OWNER(Drawpad) = DrawpadPresentation`，根为 MagnifierHost | `dynamic drawpad surface owner chain` |
| 放大镜宿主缺失 | `DrawpadPresentation` 无 owner 并且是根，Drawpad 归它所有 | `absent magnifier leaves presentation ownerless and makes it the overlay root` |
| 启动权重 | 40 项、总和 1000；启用与禁用预览时 Draw3 首帧都是 70 | `RunStartupProgressTests`、`static_assert` |
| 放大镜排除表 | 9 个角色 | `static_assert(filterRoles.size() == 9)`、`TestFilterListValidationAndRefresh` |
| 工作区命令 | 不依赖旧背景租约或背景就绪回执；新请求重新开始等待预算 | `RunHiddenWorkspaceWindowContracts`、`app/bar-state-mode` 的 `new-workspace-request-restarts-target-wait-budget` |
| 残留引用 | 产品、测试、工程与现行脚本里 `WindowRole::Freeze`、`ExternalFreeze`、`WhiteboardFreeze`、`FreezeFirstFrameCommitted`、`FreezeRecall`、`IdtFreezeFrame` 为 0 命中；其余 `freeze` 字样属于定格功能、数据冻结与第三方库 | 全仓检索 |

### 5. Good / Base / Bad Cases

- Good：没有放大镜的环境（例如 `Magnification.dll` 不可用）下 `DrawpadPresentation` 直接作为根，Bar 仍通过 owner 传递高于两套画布表面。
- Base：定格按钮、快捷键与放映联动的行为和删除前一致。
- Bad：把 `DrawpadPresentation` 和 Drawpad 都直接挂到同一个 owner 上（Bar 失去对辅助呈现窗的层级保证）；为白板背景或任务栏锚点再建一个辅助窗口；删除里程碑时不把权重并入别处，使总和不等于 1000。

### 6. Tests Required

- `python Tests/run.py --all`：`RunStartupProgressTests`、放大镜排除表与 fatal 故障槽用例（`TestFilterListValidationAndRefresh`、`TestFailureThreshold`、`TestAtomicState`）、`RunRenderSchedulerTests`。
- `platform/window`：有、无放大镜宿主两组真实 HWND 的 owner 与根断言。
- `app/page-control-hidden`、`app/bar-state-mode`、`app/draw3-hidden`、`app/draw3-whiteboard-window`。
- 完整 `InkeysRepo.sln` `Debug|ARM64` 构建。TopWindow 的实际启动时序只做过静态核对。

### 7. Wrong vs Correct

Wrong：`CreateOwnedPopup(drawpadPresentation, freeze)`，或在根的回退顺序里保留一个已不存在的角色。

Correct：`CreateOwnedPopup(drawpadPresentation, magnifierHost /* 缺失时为 nullptr */); CreateOwnedPopup(drawpad, drawpadPresentation);`

### 8. 已知遗留（S4d 发现但未处理）

- 2026-12-04 已清理：`IdtI18n.cpp` 的旧“超级恢复”提示检查与 `UI.Operate.Recall` 键；`FreezeFrameStruct`／`FreezeFrame`；`SIGN4` 资源与 `src\sign3.png`；`FailureSlot::UiWhiteboard`；`CanvasBackground::Draw3Pattern` 及其后备图案路径（`CanvasPatternBlocksScroll`、控制器的 `DrawWhiteboardPatternUnder`、平移锚点的 `whiteboardPatternActive`）。
- 设置页的停用说明和 PPT 设置里 `ShowLoadingScreen=false` 的持久化兼容处理保留（属于配置兼容，不是死代码）。
- `Draw3.WhiteboardPattern.h`、`PageControl.cppm` 里有旧背景的历史注释。

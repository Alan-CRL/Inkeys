# RTS 启动回退与停产寿命调查

本文件是 2026-10-18 的静态研究及推荐设计，尚未实施、编译或运行测试。仅写入本研究文件；不修改产品代码、不启动 GUI、不激活实施、不提交或推送。

## 1. 直接确认的现状

| 事实 | 源码证据 |
| --- | --- |
| 基础属性确实只有 X/Y；扩展属性路径失败时在同一个 RTS 对象上调用基础描述，目前仅覆盖 SetDesiredPacketDescription 当场失败 | `Draw3.RealtimeStylus.cpp:65`、`:2585`、`:2595` |
| 最终 Enable 失败先 BeginKnownFailure，然后 Shutdown，直接 false；没有重新创建的 X/Y 尝试 | `Draw3.RealtimeStylus.cpp:2723`、`:2730`、`:2735` |
| RTS 收到的 Signal 就是 Host 的外层 options.failedCleanup；Host 也在 RTS false 时开始相同失败 episode | `Draw3.Host.cpp:1443`、`:1792`、`:1794` |
| 绘制 owner 先发布 graphicsReady，等待 stylusDecision；只有 stylusSucceeded 才创建 Controller、提交首帧 | `Draw3.Host.cpp:1591`、`:1605`、`:1609`、`:1639` |
| Shutdown 先 Disable，再 Remove plugin，然后 CloseAllProducerContacts、清光标、Release COM、CoUninitialize | `Draw3.RealtimeStylus.cpp:2745` 至 `:2785` |
| plugin 已加入时 Disable FAILED，或者 Remove FAILED，且有 publisher，直接 noreturn FailUnprovenProducerStop；不会进入 CloseAll/Release | `Draw3.RealtimeStylus.cpp:2755` 至 `:2767` |
| 已有 stateGate_ 仅协调 decoder/binding 的包只读与 lifecycle 写入；writer 退出后重新开放。StylusOutOfRange 等访问 sink 的 callback 不使用此门 | `Draw3.RealtimeStylus.cpp:83`、`:110`、`:124`、`:1128`、`:1786` |
| callback 一进入就可能使用 performance/sink/coordinator；例如 Down 的 PerformanceInputScope 早于 stateWriter，之后可直接发布 Down | `Draw3.RealtimeStylus.cpp:1141`、`:1151`、`:1219`、`:1233` |
| CloseAllProducerContacts 是发布 Cancelled 终态，不是停止 producer 或清空 FIFO | `Draw3.ContactInput.cpp:936` 至 `:963` |
| ResetForNextRun 的合同要求所有 producer 已静止并且 drawingThread 已 join；不能在当前 Host 的 RTS 重试中调用 | `Draw3.ContactInput.cpp:1101` 至 `:1104` |
| 正常 Stop 在 RTS Shutdown 后才执行保存屏障、绘制 owner join、撤 coordinator/窗口附着 | `Draw3.Host.cpp:1872` 至 `:1913` |

以上路径均位于 `Inkeys/Inkeys/Drawing/Draw3/`；文件名和行号以调查时工作树为准。

## 2. BeginKnownFailure 是否不可撤销

精确结论：**第一次 Begin 会固定共同绝对 grace，但在 grace 到达前，真实完成清理的 owner 仍可用 CompleteOrFatal 取消；Expired 竞争成功或 Complete 发现已到期后，不能恢复。** 因而不能简单写作“调用 Begin 就永远无法撤销”，也不能把它当可以随意重置的重试计时器。

- `FailedCleanupDeadline.cpp:185` 至 `:213`：Dormant=0，Cancelled=1。第一次 CAS 写 tick+15000；重复 Begin 返回原 tick，不延期；旧 Cancelled Signal 只能返回 0。
- `FailedCleanupDeadline.cpp:268` 至 `:294`：Complete 先竞争 Cancelled/Expired；到期则 noreturn；取消成功后仍需真实等待 monitor HANDLE signaled（1000ms），才释放句柄/状态。
- `FailedCleanupDeadline.cpp:42` 至 `:52`：grace=15s，随后 fatal=15s，monitor join=1s；停产无法证明使用专用退出码 0xE143001D。
- `.trellis/spec/native-desktop/errors-logging-and-resources.md` 的“已知初始化失败的清理寿命合同”：管理 owner 串行 Prepare/Complete；下一普通初始化须在旧 scope 真实取消和 monitor join 后建立；producer stop 无法证明时保留仍活的 Host/plugin/coordinator/HWND 到进程死亡。

当前若只在 Enable 失败后追加第二次 Initialize，仍沿用相同 Signal，那么第二次正常初始化已经被第一次 grace 计时覆盖。后续即使成功，可能因第一轮过期进入 fatal。若先取消原 Host scope 再重试，则破坏 Main 持有的外层失败清理跨度，且旧 Cancelled Signal 无法为下一次已知失败提供监督。两种方式都不可采用。

现有可复用范式是 `Draw3.TransparentPresentation.cpp:1191` 至 `:1222`：每个可恢复 startup mode 独立 Dormant scope，失败先 Begin，覆盖 ReleaseAttempt 和 fallback log，实际 Complete/join 后才下一 mode；终止整个 startup 的异常或 required failure 向 outer 继承原 tick。

## 3. 推荐的有界尝试与 scope 边界

推荐保持一个 Host 生命周期中的串行输入决策，不重建 GPU，不同时运行两个输入 producer：

```text
InputMode=Disabled，绘制 owner 等待 input decision
  → Extended RTS attempt（独立新 RTS + plugin + COM 生命周期）
      成功：选中 RtsExtended，取消本 attempt monitor
      失败：Begin → 安全停产/清理 → fallback 记录 → Complete/join
  → Required X/Y RTS attempt（独立新 RTS + plugin + COM 生命周期）
      成功：选中 RtsXY，取消本 attempt monitor
      失败：Begin → 安全停产/清理 → fallback 记录 → Complete/join
  → MouseCompatible（Window owner 建立/确认模式）
      成功：选中 MouseCompatible
      失败：outer Begin → 原 Host 失败握手及完整清理
  → input decision ready → Controller / first frame → 正常运行
```

1. 将现有 Initialize 的一次具体配置抽成内部 attempt，显式接受 Extended 或 RequiredXY 配置。删除“同一对象上临时换属性”的旧内嵌 fallback，使每种配置最多尝试一次，包括该配置后续 Query/插件加入/Enable 阶段的失败。二者使用相同 all-tablets、多点等配置；本轮不枚举额外 MultiTouchEnabled 开关组合。
2. 每次 attempt 在任何可能已知失败的操作之前 Prepare 独立 scope，publisher 复用 outer.Publisher；正常初始化时间仍是 Dormant，不设置 cold-start 15s 超时。候选 mode 的 HRESULT 失败只开始自己的 scope，不能提前开始 outer Host fatal scope。
3. 任何已知失败先锁存 operation/HRESULT，再 Begin，再日志和 Shutdown。完整清理及 fallback 日志后才能 Complete/join，随后才允许下一 attempt。不存在“仅 initialized=false 就算停完”。
4. 成功 attempt 的 scope 也真实 Complete。选定设计将 impl 的 failedCleanup 重新关联有效的外层 Host lifetime Signal，避免把已取消 attempt Signal 当作后续可 Begin 的监督；本地 attempt 的 Signal 不承担成功运行期寿命。
5. HWND 无效、Host 本身已停止等前置不变量失败不应被伪装成输入兼容性降级成功。意外 C++ 异常按现有 terminal Host catch 语义处理：开始本 attempt 失败并让 outer 继承同一 tick，安全清理后传播，不能以未知半初始化状态接鼠标。
6. RTS 的可恢复 false 必须只在两轮都**已经安全清理且 monitor Complete/join**后出现，或结果结构明确带 safelyStopped。停产无法证明时函数根本不返回；bool false 不承担“不安全但继续”的含义。
7. Host 应把 stylusDecision/stylusSucceeded 这一门改为输入决策/输入就绪，保存最终 mode。两轮 RTS false 后先尝试鼠标，只有鼠标建立失败才 outer Begin；Controller 仍只创建一次。启动里程碑要报告 InputReady 及真实 mode，不假报 RtsReady。

上述编排可以放在 RealTimeStylusInput 内部，也可以由 Host 调用单次 attempt；推荐保留现有公开 Initialize 的入口、把两个 attempt 放在其内部，新增结果/诊断只暴露最终配置与首个失败原因，避免 Host 了解 RTS 配置细节。MouseCompatible 仍由 Host/Window 边界管理。

## 4. RTS 停产证明：不能只依赖成功 HRESULT

当前合同明确要求成功 HRESULT 与真实回调静止分开证明。现有 stateGate_ 不能直接充当终止闩：它会重新开放，且未覆盖全部业务 callback。

推荐只增加每个 plugin 的寿命门，不改变现有 decoder/binding 的同步算法：

1. 为所有可能访问 coordinator、cursor sink、performance 或诊断借用的 callback 建立轻量 RAII lease。关闭位和 in-flight 计数放在**同一个原子状态**中，用 CAS 准入；不能用独立 bool+counter，避免 owner 看到 0 后新 callback 才加计数。lease 必须在 PerformanceInputScope/业务诊断之前取得。
2. owner 在调用 Disable 前单调关闭该 plugin 的业务准入；关闭后的 callback 只立即返回，不再访问业务指针。不要在持有 stateWriterMutex、diagnosticsMutex 或 coordinator 锁时调用 COM，避免 provider 的同步回调与 owner 锁互等。
3. 保留 owner plugin 强引用，调用 `put_Enabled(FALSE)`。plugin 已加入且 FAILED 时，立即 FailUnprovenProducerStop；不得因为本地门已关闭就吞掉失败继续降级。
4. 若 plugin 曾加入，调用 RemoveStylusSyncPlugin。FAILED 同样 noreturn；包括返回的 removedPlugin 临时强引用都保留到死亡。不能先 Release 后 fatal。
5. Disable/Remove 成功后等待已准入 lease 归零，证明已进入业务的旧 callback 都返回。当前 attempt 已知失败时，其独立监督保护这个 drain；不能 detach callback、TerminateThread、或计数未零就强行重置资源。
6. 然后才 CloseAllProducerContacts、清 pen cursor、撤诊断借用、释放 RTS/plugin、CoUninitialize。建议 owner plugin 和 removedPlugin 强引用保留到 stylus3/stylus Reset 完成后，以覆盖 RTS 释放过程中可能出现的已拒绝 callback。新 producer 只能在全部清理返回后建立。
7. 由于关闭准入后的 RealTimeStylusDisabled 会被拒绝业务访问，owner 必须负责最终 Cancelled/光标清理；不能依赖 Disabled callback 执行这一步。正常 Stop 仍保留原保存屏障、绘制 owner join 和窗口销毁顺序。

Microsoft 文档仅说明 disabled 时不接收事件、Remove 从集合移除 plugin，并未在所读页面给出完整的“成功返回即所有并发 callback 退出”保证，因此本地准入/排空证据不能省略。文档还说明同一 HWND 上启用且输入矩形重叠的多个 RTS 会产生未定义行为，支持串行清理后重建的设计。

- [IRealTimeStylus::put_Enabled](https://learn.microsoft.com/en-us/windows/win32/api/rtscom/nf-rtscom-irealtimestylus-put_enabled)
- [IRealTimeStylus::RemoveStylusSyncPlugin](https://learn.microsoft.com/en-us/windows/win32/api/rtscom/nf-rtscom-irealtimestylus-removestylussyncplugin)

这仍不承诺“首个未返回的 driver API 从调用起有硬截止”；合同只覆盖外层已观察到失败后的清理。不得因加入 attempt scope 就宣称系统 COM/驱动调用永不阻塞。

## 5. 失败 attempt 的输入与鼠标 producer 交接

Enable 返回失败前也可能已经有 callback；不能假定首次失败必定零 Down。Shutdown 发布 Cancelled 不能自动移除 FIFO 中旧 Down；在启动握手内直接 ResetForNextRun 又违反其 join 合同。

推荐候选 RTS 在建立 decoder/lifecycle 时保持**业务 contact 发布关闭**，选中最终输入模式后才开放新 Down。callback 生命周期 lease 与业务 contact gate 是不同责任：前者证明停产，后者防止候选输入进入 Controller。候选期间的 Down 不建立业务绑定，后续孤立 Move/Up 不创建新笔画；启动时已经按下的笔/鼠标需先抬起再重新按下。这使失败尝试不会留下可绘制首笔，不需要中途 Reset coordinator。

若实现选择复用 coordinator 的 AdmissionRevision 而不增加 publication gate，必须在绘制 owner 尚等待 input decision 时失效旧 Down，并保留原先 Presentation blocked 状态；不能随意 `SetAdmissionBlocked(false)` 提前打开 PPT 目标准入。此替代方案需要证明失败 Down 从未被 Controller 消费，且新 generation 不复用旧 route。推荐优先使用前述候选 publication gate，责任更窄。

MouseCompatible 的生产者是 Window owner 的 WM_MOUSE 消息，不是 RTS plugin。RTS Shutdown/CloseAll 不能代替鼠标停产：

- 模式互斥且按 Host generation 锁存；RTS 被选中时，WM_MOUSE 只维持现有光标行为，不能重复发布绘制 Contact。
- Host 只在 RTS 完整停产后请求 Window owner 安装 MouseCompatible，并获得同 generation 的串行确认；此后再开放 input decision。
- 鼠标停止时先单调关新 Down/Move 准入，由 Window owner 串行发布唯一终态、清 active handle，并在该 owner 上 ReleaseCapture；确认后才撤 inputCoordinator 或销毁窗口。
- ProductStopping 阻断入口只是一层；若它使终态消息也无法转发，owner 的专用停止命令必须能执行终态及 ReleaseCapture，不能只等待下一条 WM_LBUTTONUP。
- WM_CAPTURECHANGED、WM_CANCELMODE、窗口销毁/失活及 Host 停止都应收拢同一终态，后到 Up 幂等；模式停止期间不能因为同一 owner 的 capture 回调重入再造 Down。
- owner barrier 无法证明完成、RTS Disable/Remove 失败，均不能开始下一代或 Reset。涉及仍活 producer 的资源要保留并走不可恢复失败监督。

Host Stop 原顺序中的“再停止 RTS producer”（`:1884`）需成为“停止最终选定输入 producer”，保存屏障与 drawing join 的位置不变。失败启动清理（`:1818`）也要按实际选定模式停止。

## 6. 可复用验证与证据限制

### 无窗口验证

- `InkeysHeadlessTests/draw3_contact_tests.cpp:1351` 的 Contact 套件直接编译产品 coordinator，可扩展覆盖 Mouse snapshot 的 Down/Move/Up/Cancelled、重复终态、旧 route 不复用、模式关闭后新 Down 拒绝。`InkeysHeadlessTests/InkeysHeadlessTests.vcxproj:130` 至 `:137` 已链接产品 ContactInput、PenCursor、FailedCleanupDeadline。
- `InkeysHeadlessTests/animation_tests.cpp:1644` 支持 `--no-window`，但当前项目未编译产品 RealTimeStylus/Host。仅让此套件绿色不能证明 RTS fallback 或 Host 握手通过。
- `Inkeys.exe --shutdown-supervisor-tests --failed-cleanup-only` 当前是独立 primitive 模式，入口见 `ShutdownSupervisor.cpp:2800`。它可以回归 Dormant、Cancel/Expired、join、old Signal 等合同；当前不覆盖真实 RTS 停产。
- `inkStrokeModelerTestTests/contact_input_tests.cpp:641` 和 `:649` 有 RTS lifecycle/stateGate 测试，但 vcxproj `:187` 链接的是 `inkStrokeModelerTest/draw3/realtime_stylus.cpp` 原型副本，不能当作产品 `Inkeys/.../Draw3.RealtimeStylus.cpp` 的验证。

建议补的无窗口关键用例是实际 attempt 编排接 fake 操作：扩展描述失败、扩展 Enable 失败、X/Y 成功、两者失败转鼠标、初次成功不再尝试、Disable/Remove FAILED 永不调用下一 attempt、关闭 lease 与仍在执行 callback 的真实交错、旧 scope 取消后等待超过原 grace 仍存活、失败 callback/Down 不进入新输入代次。fake 操作只能证明控制流/所有权，不证明真实 provider 接受 X/Y。

### 已有真实模块 fixture

- `Draw3.FailedCleanupFixture.cpp:693` 的 startup failure 只覆盖 Presenter/Window hold/release；枚举见 `FailedCleanupRealCases.h:13`。目前没有 RTS Enable/Disable/Remove 故障用例。
- `Draw3.FailedCleanupFixture.cpp:854` 的 StartHiddenProduct 创建隐藏真实 Window 链、真实 Host、GPU 和 RTS，再通过私有 Contact 消息注入笔画（`:768`）。它能复用 exact-auth copied-child/私有目录/事件保活框架，适合未来增加真实 RTS 生命周期交错与 mode 证据。
- 该 fixture 创建 HWND/真实 owner，不能称作纯无窗口测试。用户当前未授权运行 GUI/Computer Use；本轮只研究，不运行。后续若仅运行无可见窗口 fixture，也需先确认仓库“不启动交互式 GUI”的边界及用户授权，不能借 headless 名称越过约束。
- 现有私有注入消息直接创建 Contact，不能证明正式 WM_MOUSE 捕获/取消/绘制路径。鼠标验收需通过正式 WM_MOUSE 路径，真实硬件/系统提升消息需单独验收。

### 编译与真实设备

实际验证产品编译时按仓库要求构建 `InkeysRepo.sln Debug|ARM64`（PptCOM 依赖），定位当前 VS 的 ARM64 原生 MSBuild，同一 PowerShell invocation 先移除 Env:PATH 冲突并禁用 node reuse，允许至少五分钟。当前阶段没有编译授权/实现，不执行构建。

编译、无窗口 fake/Contact 测试、真实 RTS provider、真实鼠标输入是四份不同证据：前两者通过，不能写成必现设备已修复。现场至少记录 Extended Enable 失败后 X/Y 是否真正 Enable 成功、实际属性数、回调/Down/Up、最终 mode、首帧，以及 X/Y 仍失败时 WM_MOUSE 左右键/捕获丢失能否正确结束、撤销/重做/保存是否沿既有链生效。关闭后不遗留活动 contact/capture，重启 Host 不继承旧 mode，且正常 RTS 模式鼠标不重复落笔。

## 7. 建议必须写入设计/验收的否决条件

1. 任意旧 producer 未证明静止、monitor 未真实 Complete/join、普通退出意图已成立时，不得进入新 RTS 或 MouseCompatible。
2. 不用空 Signal 绕过产品 cleanup 合同，不吞 Disable/Remove 错误，不在 runtime 中途 ResetForNextRun。
3. 不把等待中的 drawing owner 误判为卡死；每条失败/catch 都要发布 input decision 和唤醒，保留失败监督覆盖等待/join。
4. 诊断分别记录 attempt/profile/stage/HRESULT、cleanup 完成、最终 input mode；“配置成功”“启用成功”“输入就绪”“首帧成功”分别记录。
5. 自动进程重启属于上一轮建议的独立事项，本生命周期修正不能靠反复重启掩盖 RTS 或鼠标接管问题。

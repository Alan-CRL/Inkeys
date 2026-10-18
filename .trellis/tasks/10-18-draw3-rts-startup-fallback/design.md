# Draw3 RTS 启动回退与鼠标兼容输入：设计提案

日期：2026-10-18。状态：用户已批准，按本版范围实现。

## 1. 范围与目标行为

本任务在既有 Draw3 内补齐输入后端降级，保持唯一 Host / 唯一 DrawingController / 唯一活动输入 producer：

1. RtsExtended：保留现有 9 项属性及多点设置，成功即结束启动选择。
2. RtsBasicXY：完整配置不能建立或启用时，安全清理旧实例，用新 RTS 实例只申请 X/Y，成功即结束选择。
3. Win32Mouse：RTS 不可用且旧 producer 已安全静止时，由主 Drawpad 的 WM_MOUSE 提供独立输入。
4. Disabled：准备、失败、退出阶段不允许发布绘制 contact。

只在 Host 启动阶段选择模式；不新增运行期定时重试、配置开关或恢复旧 Draw2。图形/呈现器失败仍按原合同处理。通用进程自动重启不在本任务范围，不能把无限重启当作输入回退。

## 2. RTS 尝试与清理

- 让真实初始化过程接受内部的 Extended / BasicXY 配置，并返回可诊断的具体 stage、HRESULT 和最终模式。外层公开 bool 接口可保留，通过窄查询或结构结果向 Host 提供模式；不要扩大跨项目公共 ABI。
- 移除“扩展 SetDesired 失败后就在同一 RTS 对象上改 X/Y”的零散路径，收敛为统一的有界两档尝试；SetDesired 成功而 Enable 失败也必须进入同一基础档逻辑。
- 每档尝试最多一次，不能重复同一基础配置或枚举属性组合。COM/对象/HWND 等公共前置能力明确不可用时允许直接进入鼠标选择，不把所有错误都伪装为属性错误。
- 基础档只减少 packet description 为 X/Y，保留现有 all-tablets 与多点合同；不增加自动关闭多点、改变线程 apartment、切换设备或等待固定时长的第三档试错。
- 各个可恢复 RTS attempt 使用独立 FailedCleanupDeadline，继承调用方 publisher。失败先 BeginKnownFailure，随后停止 producer、移除插件、释放实例/配对 COM，并真实 CompleteOrFatal 取消/join 该 attempt 监督；完成后才启动下一档。
- 不能给同一尝试重新起表来延长已经开始的 deadline。Expired / Disable失败 / Remove失败 / drain不能完成均沿用受控致命退出，不能继续启用下一 producer。
- 成功实例的运行期 Shutdown 必须重新关联有效的 Host lifetime signal，不能留下已经 Complete 的 attempt signal。
- 在同步插件生产入口增加窄的关闭准入与在途回调排空屏障，所有会访问 Coordinator / CursorSink / decoder / performance 的 callback 都受同一生命周期门控制；关闭后到来的 callback 不再发布业务事件。关闭位与在途计数放同一原子状态，避免两个独立atomic之间漏入callback；等待由event/状态通知完成，不能高频忙等。在失败清理监督下等待已进入者退出，再 CloseAllProducerContacts 和释放借用对象。
- 同步插件的 COM 引用寿命与业务访问寿命分开证明；成功的 Disable/Remove HRESULT 只是一部分证据。实现需审计已有 writer/reader gate 的锁序，不能持其内部锁调用可能回调的 COM API。
- 绘制 consumer 在 RTS 选择期间仍停留在输入就绪门；失败尝试不能把 Down 遗留给新后端或新 Host 代次。
- put_Enabled(TRUE) 返回失败也可能已经触发回调；仅在失败后Cancel不会清除FIFO内旧Down。候选RTS允许初始化decoder但通过startup publication gate阻断业务Down，选定并就绪后才开放；此前已按下的接触必须抬起后重新Down。不允许在drawingThread仍存活时ResetForNextRun清队列。

## 3. Host 启动握手

- 将现有 stylus-only 启动批准条件改为 input backend ready；只有选定 RTS 档或完成鼠标 producer 接线后才放行 Controller / 首帧。
- 鼠标模式不伪装 stylus.IsInitialized=true，不触发 RTS-only 诊断/元数据查询。
- Host 保存实际模式，Startup / Performance diagnostics 同时记录 input_mode、原始 rts失败阶段、HRESULT、attempt序号和降级结果。
- 输入就绪里程碑改为后端无关语义（InputReady / Draw3InputReady）；保持枚举 ordinal、进度权重和既有顺序，避免兼容模式漏进度或把鼠标写成 RTS 成功。
- 成功使用鼠标时普通启动不弹阻塞错误；写一条降级 warning，继续既有首帧/窗口显示合同。
- 日志“Draw3 DComp 初始化失败”改为真实的 Host 整体失败后重建 ULW 描述；若增加窄的失败阶段查询，可在该日志附真实阶段。此次不重构 DComp/ULW 回退策略。

## 4. 鼠标输入适配

- 在 WindowController 所属窗口线程中，将 WM_LBUTTONDOWN/UP、WM_RBUTTONDOWN/UP、WM_MOUSEMOVE 转换为现有 ContactSnapshot，并发布给同一 ContactInputCoordinator。
- 用一个窄的可无窗口测试状态对象管理鼠标活动流；该对象不拥有 HWND / Renderer。真正的消息接线和捕获动作留在 owner thread，不建第二绘制线程。
- 正常 RTS 模式下，WM_MOUSE 仍仅维护现有光标；不得再发布 Contact，防止 RTS Mouse 与窗口 Mouse 双重落笔。
- 兼容模式沿用历史左右键语义：一个活动鼠标流，另一键 Down 先结束原流再创建新流；迟到的旧键 Up 不结束新流。右键交给现有 MouseRight 工具覆盖规则。
- Down 成功被接纳后才记录活动流和取得捕获；重复 Down 不新增 Stroke，Move 不能无 Down 自建接触。选择模式和页边界准入复用现有 Coordinator admission revision。
- 使用有符号客户区坐标和真实 QPC；压力、倾斜、接触面积保持未知值；source 标为 Mouse / compatibility，不伪装成有原生能力的 RTS Pen/Touch。
- Up 正常结束；CaptureChanged / CancelMode / 隐藏 / 销毁 / 退出取消活动流并清除本地状态。WM_MOUSELEAVE 不代替 Up；缺少 MK_* 的移动不能凭空创建笔画，丢失终态需以取消收口，不补造正常 Up。
- SetCapture / ReleaseCapture 仅 owner thread 调用，验证实际 capture；防止 ReleaseCapture 重入 CaptureChanged 导致重复终态。非激活 overlay 的系统捕获限制保留为真实窗口验收点。
- Win32Mouse 分支接收真实鼠标/触摸板，以及系统已提升成鼠标的单点 Pen/Touch；这部分分支位于 RTS 专用 promoted/cursor 过滤之前，避免有效降级消息被丢弃。
- 兼容模式不另从 WM_POINTER/WM_TOUCH 发布 Contact。Pointer 全生命周期一致交默认处理，避免其光标/Touch barrier 逻辑错误屏蔽兼容鼠标。系统不提供鼠标提升时不承诺该笔/触摸设备仍可用。

## 5. 停止、重建与所有权

- 停止先关闭新绘制输入准入和新 Contact 生产；不要先关闭所有业务命令，以免破坏已有最终保存屏障。
- RTS 后端执行其关闭/drain；鼠标后端通过 owner-thread 串行命令关闭 mode、终止活动流、释放本窗捕获并确认该动作已执行。
- Product 的 productStopping / productCallMutex 仍负责转发准入和已进入转发排空，锁不能跨 Host::Stop、owner等待或 drawing join。为必要的内部 stop 控制保留窄通道，避免它也被 productStopping 丢弃。
- 隐藏测试直接调用 Host 的路径同样需要显式 producer停止屏障，不能仅依赖产品包装层。
- 后端停止后再发布退出保存屏障所需的终态/唤醒，等待原有保存/consumer收尾；最后 DetachExternal、销毁窗口。所有 ResetForNextRun 之前必须已停止全部 producer 且旧 drawing consumer 已 join。
- 不使用 RTS Shutdown 中的 CloseAllProducerContacts 作为鼠标消息线程已停止的证明。不得引入低级全局鼠标 hook。

## 6. 最小文件边界

预期修改集中在 Draw3.RealtimeStylus.cpp/.cppm、Draw3.WindowControl.cpp/.cppm、Draw3.Host.cpp/.h 及必要的 Product 停止接线；IdtMain.cpp 和 Startup.Progress.cppm 仅做真实阶段/进度接线。

无窗口状态/尝试编排 helper 优先放邻近现有模块/头，复用 InkeysHeadlessTests；仅在新增生产可测文件确有必要时登记工程，不建立新构建系统。旧 IdtRts.cpp / IdtDrawpad.cpp 不重新加入编译。

Spec 更新限定 input-and-ink 的 RTS 回退段、draw3-integration 的唯一 producer/启动语义和必要的错误清理合同；当前规划不修改这些规范。

## 7. 验证与回退

无窗口验证：生产尝试编排的故障注入、真实生产鼠标状态对象→Coordinator、停止交错、Host模式和启动里程碑。真实 COM / HWND / RTS callbacks 的测试证据单独记录，纯 fake测试不能覆盖它们。

构建：定位当前 Visual Studio 的 ARM64 原生 MSBuild，先在同一 PowerShell invocation 规范化 PATH 并禁用 node reuse，构建 InkeysRepo.sln Debug|ARM64，预算至少5分钟；运行既有 InkeysHeadlessTests.exe --no-window。不修改SDK/toolchain解决环境错误。

本次未授权 GUI/Computer Use，故不启动主窗口、隐藏 HWND harness 或 GUI 测试；真实故障设备的后续验证需另获授权或由用户运行打包产物。

回退：按输入降级改动整体撤回相关 patch；保留原始日志，不更改设备驱动/系统/用户配置；不单独关闭清理监督来掩盖回归。

# Draw3 RTS / 鼠标回退代码检查

日期：2026-10-18。检查角色：独立 trellis-check 子代理。结论：当前稳定工作树的静态检查通过，未发现剩余阻塞缺陷；实际构建、无窗口运行结果由根代理另写验证记录。本检查没有运行产品、GUI、隐藏 HWND 或真实 RTS provider，也没有 commit / push。

## 检查范围和依据

已读取本任务 prd.md、design.md、implement.md、check.jsonl 中的规范与两份研究；核对所有本任务修改及新增生产头、测试、工程登记、启动里程碑和对应 spec。重点沿生产路径审查，不将原型副本或纯 fake 结果当作真实 COM / HWND 验证。

## 生产链审查结果

| 边界 | 静态证据与判断 |
|---|---|
| RTS 尝试顺序 | RealTimeStylusInput::Initialize 调用共享 InitializeWithFallback / SelectPacketProfile。Extended PacketDescription、InputConfiguration 或 Enable 失败才试 BasicXY 一次；现场 SetDesired 成功、Enable 返回 E_INVALIDARG 路径包含在内。BasicXY 调用新的 InitializeAttempt，在旧实例 Shutdown 后重新 CoInitialize / CoCreate / 配置。公共前置失败不枚举无关属性组合。 |
| 独立清理监督 | 每档创建独立 FailedCleanupDeadline，失败 Begin 后 Shutdown、诊断，再 CompleteOrFatal 真取消并 join，之后才可下一档；没有给原失败重新起表。异常向 outer 继承同一绝对截止，清理后传播，不选择鼠标。成功实例恢复 Host lifetime signal。 |
| Callback 寿命 | 访问 Coordinator、cursor sink、decoder、performance 的各 RTS 业务 callback 和 CopyTouchAreaContexts 均先获取 CallbackGate::Lease。关闭位与在途计数在同一 atomic；Close 后不再准入，Drain 等待最后 Leave 的 event 通知，未把 count==0 当作通知尾部已完成。 |
| COM 停产和引用 | Shutdown 关准入、撤诊断借用后无内部锁执行 Disable / Remove；plugin 已加入时的失败均进入 FailUnprovenProducerStop。等待 lease drain 后才 CloseAllProducerContacts、清光标、释放 COM；impl plugin 和 removedPlugin 强引用覆盖 stylus3 / stylus Reset。关闭后调用只访问仍由 COM 强引用保障的 plugin 自身，不触碰业务借用。 |
| 候选 Down 隔离 | StylusDown 在入口捕获 ContactPublicationGate permission；就绪前进入的 Down 即使在 EnableContactPublication 后续跑完，也不会变为可发布。拒绝的 Down 不建立 active binding，孤立 Move / Up 不补建 contact。没有在活 drawing consumer 上 ResetForNextRun。 |
| 唯一 producer | Host 只在 RTS 安全 false 后请求 Win32Mouse owner 建立；正常 RTS 不 Start 鼠标状态。兼容分支位于原 RTS 光标过滤前，Pointer 完整交默认处理，没有另建 Pointer / Touch 绘制 producer。 |
| 鼠标状态及准入 | 实际 MouseInputState 向原 ContactInputCoordinator 发布，保留 MouseLeft / MouseRight、未知压力/面积、有符号位置和 QPC。重复 Down、另一键接管、迟到旧键 Up、无 Down 的 Move、选择/页边界均有明确处理；Cancel 为 Cancelled，不伪造正常 Up。 |
| Owner 捕获和重入 | SetCapture / ReleaseCapture 在 owner 消息内并读回 GetCapture。终态先清 active，ReleaseCapture 重入不二次结束。控制使用 PostMessage 队列屏障和分立 start/stop event；超时不能证明停止。直接 owner 路径在 mouseDispatchDepth 非零时拒绝自等。 |
| 迟到请求 / event 寿命 | stop 单调撤销 mouseStartAllowed；pending start 会使 mouseOwnerStopped 为 false，必须 owner stop 确认，不可超时后直接释放。旧 start 与 stop 使用不同 event，不能冒充确认。正常 stop 在 depth==0 取消、释放捕获，写完成结果后 SetEvent，尾部只返回局部值；Detach 在成功确认和 drawing join 后关闭 event。WM_DESTROY 只在 depth==0 且捕获已失时发布 stopped；重入销毁不会越过外层 WM_MOUSE 的业务访问。失败或 HWND 消失而未能证明停产时保留资源并 fatal，不进行新代次。 |
| 退出保存 / Reset | ProductStopping 为内部 stop 保留窄通道，不持 productCallMutex 等待 owner。Host 关 contact admission 后仍可预约/消费 PrepareExitAutoSave；inputStopping 只封绘制准入，不封命令 pump。顺序为关准入、预约最终屏障、停止/排空 producer、发布最终唤醒、保存/worker drain、drawing join、Detach；下一 Start 才 Reset。 |
| 诊断 / 进度 | 每档记录 profile、stage、HRESULT、attempt，Host 记录实际 input_mode。Win32Mouse 不冒报 RTS 成功。InputReady 改名保持 enum 槽和原权重，Main 调用映射对应；Host/ULW 日志不再把整个启动失败一概归为 DComp 初始化失败。 |

## 检查中发现并已修正

1. **失捕获后丢失下一笔**：原 MouseInputState::Cancel 保留 physicalButtons；在别窗收到 Up 后，新同键 Down 被误判重复。已交根代理/实现代理修正，当前 CaptureLost 清物理追踪并独立保留启动/选择/页边界 quarantine，增加生产状态对象到真实 Coordinator 的回归用例。
2. **规格顶部旧事实冲突**：input-and-ink 原归一化图及 WM_MOUSE-only-cursor 陈述、native-desktop/index 原 TouchMode 产品链描述与新行为冲突。根代理已最小同步：RTS 与 Win32Mouse 明确互斥，TouchMode 链标为历史 Draw2。
3. **Headless 辅助消费把控制标记误判成缺少 Down**：统一首跑发现鼠标测试的 Take 只取一个 ingress 项，但 SetAdmissionBlocked 的真实实现会在准入版本变化时 PublishControlWake，实体 General 标记就是 nullptr。已复核最小修正：Take 用非阻塞 TryDequeue 循环，遇 nullptr 调用 AcknowledgeControlWake 后继续，非空返回真实 ContactHandle，队列耗尽才断言失败；没有等待、伪造 Down、绕过准入或修改生产 Coordinator。AcknowledgeControlWake 只在 LastDequeuedControlWakeKind 为 General 时清 pending，符合现有唯一 consumer 合同。本套鼠标测试不发布 Bridge Command，故不涉及命令业务执行。最终修正后的运行结果仍由根代理统一验证记录提供。

4. **普通头在模块实现中的可见性**：真实产品编译发现 WindowControl.cpp 使用鼠标控制常量却未直接 include Draw3.MouseInput.h；仅在 cppm 的全局片段包含不足以供实现单元名称查找。实现代理最小补一行并核对 Host/Product 的直接头链，最终solution构建通过。

## 测试和验证证据边界

- 新 RTS 用例调用实际生产共享编排、真实 FailedCleanupDeadline 和真实 ContactInputCoordinator，覆盖 Extended 成功、PacketDescription 失败、InputConfiguration 失败、Enable=E_INVALIDARG 后 BasicXY、两档失败、Create 公共失败、异常停止选择、旧 scope 取消、CallbackGate 关闭排空交错和候选 Down。
- 新鼠标用例调用生产 MouseInputState 和真实 Coordinator，覆盖左右键/负坐标/未知能力、重复和迟到终态、选择和页边界 admission revision、缺按键 Cancelled、capture loss 后外窗 Up 丢失、quarantine 保留、Stop 与 owner 消息交错及下一代次。
- Headless 没有编译执行实际 RealTimeStylus COM provider、WindowController owner 或 Host 首帧，不能用这些用例宣称真实设备 X/Y 成功、真实 HWND 捕获/队列屏障通过，或三模式 Host 动态首帧通过。本轮也未运行 Disable / Remove 失败的真实 child 或 15 秒 expiry provider 故障试验；原 primitive 覆盖不能替代这些证据。
- 根代理统一执行 InkeysRepo.sln Debug|ARM64 及 InkeysHeadlessTests.exe --no-window，本检查不重复启动构建；最终 exit code、测试结果、warning 和环境限制应以根代理验证记录为准。
- 静态执行 git diff --ignore-submodules=all --check 通过；全部已修改 tracked 文件 BOM 与 HEAD 保持一致，工作文件均为纯 CRLF，没有混入裸 LF，diff 为局部修改。HEAD blob 的 LF 与工作文件 CRLF 是 Git 归一化，不能据此判定本轮改了整文件换行。新增源头和测试已登记到既有工程/runner，没有新构建系统或依赖升级。

## 后续现场验收

按原计划单列故障设备 Extended→BasicXY 或 Win32Mouse 的实际启动/首帧/绘制；正常 RTS 无双笔画、真实窗口捕获/窗外 Up/失活、Pen/Touch 系统提升、桌面/PPT 撤销重做清屏和退出保存。此类验证须后续 GUI 授权或用户在设备上执行，当前静态检查不替代现场结论。

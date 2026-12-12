**建议采用修改后的最小修复，随后分步提取触觉仲裁器。** 两个症状都有静态可达的触发路径。原方案能堵住其中几条，但仍可能在 Down 前发送书写波形、在 Click 发出后截断它，也可能把真实取消误当成切换收尾。

以下 `Controller` 指 `Draw3.DrawingController.cpp`。只读核对了 `ed2c8292`，实机调查文档已在工作区中，Git 显示为未跟踪。未修改文件，未运行构建或实机测试。

## A. 逐条审查

1. **控件隔离有用，但从 Down 开始太晚。**【静态】`WM_POINTERENTER` 即可排入画布范围请求，零活动笔时身份检查自然通过，随后按系统强度发送连续波形。源码能证明发送早于 Down，悬停时笔是否已震须实测。Pointer 后端先观察范围再交付 Down，RTS 的 Down 独立到达，两种顺序都要覆盖。白板主栏、翻页和桌面图形浮条共用该风险。`Rejected` 还包含撤下命中区、取消和预留失败，不能等同于已认领。`Draw3.WindowControl.cpp:3640、3758、3844`，`Controller:27885、33869`，`Draw3.Environments.cppm:1022`

   建议保留可核验的范围和绑定准备，只在同笔已路由为合格画布接触后发送连续波形。沿用实际笔划的荧光笔、橡皮和倒转笔尾波形，实测首笔延迟。若保留悬停发送，须用已提交的控件命中快照覆盖 Enter 和移入。仅在接触期间屏蔽 `33906` 也不够，白板主栏 worker 可能在 Up 后才改工具。避免复用每帧 `ResetHapticPointer` 的门禁，否则 RTS 同范围下一笔可能等不到新 Enter。保持 Pan、隔离、Selection、输入路由和光标判定原样。`Controller:8087、24852、33906`，`Draw3.HapticRequest.h:80、116`，`Bar.Interaction.cpp:1621`

2. **按后端当前归属隔离停止操作。**【静态】画布清理须覆盖 `seal`、新范围、画布 Down 匹配失败、普通终态、掌触打断及绘制反馈开关。只给前两处加 `Current()` 判断仍有缺口，且跳过 Detach 后继续 Attach 或 Tick 仍可抢占。成功发送后，250ms 发送期限和 5000ms 接触期限仍会经 `canvas_detach` 调用 Stop。临近期限发送时，下一轮即可 Stop。Surface 是否实际被截断须实测。建议独立记录播放归属，从成功发送时起管理短窗口，仅由明确的设备或生命周期失效、合格书写抢占等事件结束。真实笔划优先恢复，避免为保护 Click 吞掉首段书写反馈。`Controller:26301、27430、27776、33842、33927、34697`，`Draw3.HapticRequest.h:37`，`Draw3.HapticFeedback.cpp:451、492、774`

3. **保留激活后的硬失效，只豁免明确的切换收尾。**【静态】进入白板先排 Click，再关准入。监视线程广播 `WM_CANCELMODE`，Pointer 观察器和主栏取消入口均能作废同一凭据。D1 要求动作开始即反馈，R2 同时保留取消语义。建议沿已知工作区切换路径标识收尾原因，覆盖它引出的捕获释放、隐藏和宿主撤下，仅保留已确认激活的同接触请求。原取消仍应完成输入清理。真实设备取消（含带取消标志的 Leave）、身份冲突、换笔或 ID 重用应撤销待发请求。Host 停止、按钮开关关闭或代际变化也应终止按钮播放。`activatedAt` 目前先写后检查 `valid`，不能单靠它豁免竞争中的取消。`IdtState.cpp:1854、5452`，`Window.cpp:3086`，`Bar.Haptics.Pointer.cpp:37`，`Bar.Interaction.cpp:908`，`Bar.Haptics.cppm:225`，`Draw3.Environments.cppm:838`，`PageControl.cpp:3591`，`Draw3.HapticRequest.h:284`，`prd.md:28`

4. **共用按钮消费入口，放在长操作和等待之前。**【静态】仅在环境泵 `continue` 前补消费，仍可能已经经过保存、重绘或等待。挂起白板和图形恢复也能绕过帧尾。建议共用有界消费函数，使用现有 control wake，在可等待或长操作前服务，并保持唤醒代际与检查顺序。保留现有活动笔划、Pan、隔离门，准入关闭本身继续只约束画布。避免重复扫邮箱、忙轮询、延长有效期或在泵里推进输入。`Controller:32942、33047、33067、33486、33919`，`Draw3.Host.cpp:5739`

## B. 方案尚未覆盖的失败路径

- **静态可达，发生率待日志。** Click 入队 → `Take` → `active` 非空（包括尚未回收的笔划）、Pan 持有接触或存在隔离接触 → 永久丢弃。另有不同接触的 Click 在同一轮被取走 → 后一个先 Detach → 前一个被 Stop。同接触去重堵不住这条路径。`Controller:33919`
- **静态可达，设备顺序待日志。** RTS Down 先于 Pointer 范围登记，或 cursor 未核验、冲突 → 白板动作正常、无凭据。桌面主栏和独立 PPT 翻页走各自的精确关联，抬起失配则激活时无凭据。即使入队成功，延迟绑定也可能在 `GetFromPointerId` 失败。应定位首个失败点，保留身份校验。`Controller:27885`，`Draw3.RealtimeStylus.cpp:941`，`Bar.Haptics.cppm:148、184`，`Bar.Interaction.cpp:947`，`PageControl.cpp:2982、3578`，`Draw3.HapticFeedback.cpp:471`
- **需实机。** 强震符合系统强度连续波形混入的路径，尚不能确定 Surface 当次播放了哪种波形。按钮传入 0.5，能力不足时可走系统默认，22ms 仅用于时长回退。HRESULT 只能验证 API 调用结果。蓝牙是否参与及下发延迟均待测。`Draw3.HapticFeedback.cppm:19`，`Draw3.HapticFeedback.cpp:744、774`

## C. 架构判断

**结构性根因是多个调用点能停止同一个后端，却没有统一的播放归属和抢占规则。** 共享一个绘制线程和设备控制器合理。保留 UI3 激活通知与宿主凭据边界，`WindowControl` 继续被动观察，`HapticRequest.h` 管身份、待发期限和代际。`HapticFeedback.cpp` 留在设备层，负责绑定、能力、发送和停止。`Controller:24044、27776、33832`，`UI3.Interaction.cpp:28`，`Draw3.Host.cpp:4259`

仲裁器由绘制线程独占，接收画布范围与接触、工具与门禁，以及通过校验的 Click。状态为**空闲、已绑定待写、连续播放、Click 播放**。Host 停止或设备身份失效优先清理对应归属。合格书写优先于 Click，Click 优先于悬停准备。画布 Up、Leave、seal 和工具变更只结束或更新画布所有的播放。Click 发出后按独立播放窗口收尾，密集请求按期限逐个仲裁，避免同轮互停。每轮选定一个后端状态转移，由它执行必要的 Stop、Attach、Send。`Controller:26297、27430、27776、33906、33927`

第一步在 `DrawingController::Run` 收口播放归属和 Click 服务入口，修复取消来源与悬停发送。第二步再提取仲裁状态与命令，把上述直接调用迁入。一次迁完会同时改变 RTS 范围复用、工具波形和切换时序，回归后较难定位。`Draw3.HapticRequest.h:86、104`，`Controller:33859`

## D. 验证重点

- **后端 fake 和无窗口测试**核对命令顺序。覆盖切换收尾与真实取消竞争、关开开关、换笔和 ID 复用、接近过期才发送、密集 Click、两种 Pointer/RTS 到达顺序、控件后同范围首笔、Pan/隔离/Selection。同步检查按钮动作次数、捕获、光标及输入准入。`InkeysHeadlessTests/draw3_haptic_tests.cpp`，`InkeysHeadlessTests/draw3_haptic_backend.inl`
- **Surface 实测**用同一单调时钟关联激活、入队、消费、Attach、波形和 Stop，复测桌面进白板、白板换工具和翻页、桌面与白板图形浮条、紧接着书写。强度、实际起停和设备延迟以实机为准，同时观察首笔延迟及高频悬停开销。`Controller:33853、33933`，`Draw3.HapticFeedback.cpp:561、787`
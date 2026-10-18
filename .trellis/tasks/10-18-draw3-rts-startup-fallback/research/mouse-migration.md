# 鼠标兼容回退迁移核对

日期：2026-10-18。仅静态调查与方案；未运行 GUI / Computer Use。

## 直接确认

1. `Inkeys/IdtRts.cpp:665-687` 的历史 `InitRTSLogic` 在 `SafeRTSInit` 失败时设置 `useMouseInput=true`。
2. `Inkeys/IdtDrawpad.cpp:445-447` 的历史画板在该开关开启时调用 `HandleMouseInput`；`IdtRts.cpp:401-638` 将 `WM_LBUTTON* / WM_RBUTTON* / WM_MOUSEMOVE` 写入旧 TouchMode / TouchTemp。左右键分别是 type 2/3；不要求真实鼠标来源，不使用 RTS 压感。
3. `Inkeys/Inkeys.vcxproj:926` 将旧 `IdtRts.cpp` 列为 None，不参与产品编译。
4. 产品 `Inkeys/IdtDrawpadFacade.cpp:64-92` 的旧 RTS 初始化入口为空/失败存根；`HandleMouseInput` 仅在 ProductRunning 时转发消息，不实现旧鼠标 producer。
5. `Draw3.WindowControl.cpp:1562-1744` 的 `WM_MOUSE*` 分支过滤 Pen/Touch 提升消息，最终只发布 `DrawingCursorSample`。没有调用 ContactInputCoordinator 的 PublishDown/Move/Up/Cancelled。
6. `Draw3.RealtimeStylus.cpp:1220-1234` 当前由 RTS 同步插件提供 MouseLeft/MouseRight 的真正绘制 contact。它不是 RTS 不可用时的独立输入源。
7. `Draw3.Host.cpp:1598-1616,1792-1838` 要求 stylusInitialized 为真才能继续 Controller/首帧；RTS 失败时不会进入可用鼠标模式。
8. `Draw3.Product.cpp:32-47,75-83` 的 StopProduct 先关闭调用准入，再通过 productCallMutex drain 已进入的转发；不跨 Host::Stop 持锁。增加鼠标 producer 后必须沿用该隔离，不能反向引入绘制线程→owner→产品调用锁的等待环。
9. `Draw3.Host.cpp:1884-1886` 现仅用 stylus.Shutdown 停止输入。它不足以停止新增的 owner-thread 鼠标 producer；必须增加各后端对应的关闭和终态屏障，再执行已有退出保存。
10. `Startup.Progress.cppm:38` 的 Draw3RtsReady 目前占固定进度权重，`IdtMain.cpp:3416-3417` 由 HostStartupStage::RtsReady 完成；鼠标降级不能冒报 RTS 成功，也不能漏掉输入就绪的进度。

## 方案约束

- 每代 Host 仅一个绘制 producer：RtsExtended、RtsBasicXY、Win32Mouse 三选一；Disabled 用于准备和退出。
- 默认尝试完整 RTS；基础 X/Y 成功仍是 RTS，不同时开启 WM_MOUSE 绘制。模式仅在启动阶段决定，运行期不做后台反复探测切回。
- 鼠标兜底通过 Draw3 现有 ContactInputCoordinator 和唯一 DrawingController 接入，不恢复旧 Draw2 源码、TouchTemp、旧全局 RTS 或 useMouseInput 路由。
- 鼠标模式只提供一个活动鼠标流，复用现有 MouseLeft/MouseRight 工具语义；重复 Down 幂等，另一键 Down 先终止旧键，匹配的 Up 恰好终止一次。
- 未知压力/倾斜/接触面积继续使用现有未知值，不伪造 Pen/Touch 能力。右键沿用当前 MouseRight 橡皮覆盖合同，不另定义新工具规则。
- 坐标使用有符号客户区坐标，不能 LOWORD 无符号截断；离开客户区后依靠 owner-thread 捕获并处理负坐标。
- 选择模式和 admission revision 继续由现有生产逻辑拒收；不能从 Move 凭空创建没有 Down 的笔画。
- `WM_CAPTURECHANGED / WM_CANCELMODE`、窗口隐藏/销毁、停止时取消活动 contact；捕获丢失不是正常 Up，不提交未完成 Stroke。WM_MOUSELEAVE 本身不等于抬起。
- 捕获只能由窗口 owner thread 获取/释放；SetCapture 的返回值是之前的 capture HWND，不能以非空作为成功判据，需要 GetCapture 读回。
- 停止前关闭鼠标发布入口、排空正在执行的 owner 回调并发布 Cancelled；保证之后不能再触碰即将 Reset 的 Coordinator。不能只清一个 atomic 指针就宣称 producer 静止。
- 兜底接收真实鼠标/触摸板及系统已经提升的单点 Pen/Touch 鼠标消息；不直接把 WM_POINTER 或 WM_TOUCH 也作为第二个绘制 producer。
- 必须给兼容模式独立的光标/来源分支：不能先被正常 RTS 模式的 promoted、Touch barrier、Pen owner 过滤丢掉，再尝试绘制。
- 在兼容模式下将完整的 Pointer 生命周期一致交给默认处理；不选择性吃掉一部分消息。系统是否提升鼠标消息取决于现场 Windows/驱动，不承诺恢复压感、多点、触控板原生手势或完整触摸功能。
- 输入就绪里程碑使用与后端无关的名称/语义，并保留原 ordinal / 权重；诊断额外记录实际后端，不能将 Win32Mouse 写成 rts_ready=true。

## 外部 API 依据

- [SetCapture](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-setcapture)：同线程窗口、捕获范围及返回前捕获窗口的约束。
- [WM_CAPTURECHANGED](https://learn.microsoft.com/en-us/windows/win32/inputdev/wm-capturechanged)：失去捕获需清理状态，不能在处理时再次抢捕获。
- [WM_POINTERDOWN](https://learn.microsoft.com/en-us/windows/win32/inputmsg/wm-pointerdown)：默认处理可能生成手势/鼠标；选择性消费 Pointer 并将剩余部分交默认处理是未定义行为。不能把调用默认处理等同于必然生成鼠标消息。

## 验证切口

无窗口测试必须调用生产状态对象与真实 Coordinator，覆盖两种 RTS 模式无鼠标重复、鼠标 Down/Move/Up、左右键交接、捕获丢失/Cancel、重复终态、负坐标、选择模式拒收、Stop 与消息交错、重新启动代次不继承旧状态。Windows 消息捕获、主画布显示、真实首帧、实体笔/触摸降级以及现场必现设备另做获得授权后的真实验证，不以 fake WM_MOUSE 数值测试宣称硬件兼容成功。

# Pointer HWND 重绑失败调查

## 结论

当前最可能的直接原因是 Pointer 输入启动时对已注册的 HWND 重复调用 RegisterPointerDeviceNotifications。开发机 Windows 11 ARM64 探针已证明首次成功后重复调用返回 FALSE。用户现场为 Windows 10 22H2 x64，本结论仍须在该 OS 上复测。

这与日志事务顺序吻合。初始桌面启动使用 Desktop HWND，进入白板切到 Whiteboard HWND，退出时再次绑定原 Desktop HWND，回滚时再绑定原 Whiteboard HWND。两个 HWND 都在首次使用时成功进入过已提交环境，因此都可能已有一次成功通知注册。Pointer 生产者重启时再次注册会令启动链失败。

## 日志事实

附件为 2026-12-20T17-51-10.log、2026-12-20T17-52-53.log、2026-12-20T18-16-56.log、2026-12-20T18-17-04.log。

- 三份故障日志均记录 Windows 10.0.19045、x64、Release 3.1.0-20261220a。
- 三份故障日志 tx=7 的桌面→白板事务提交成功。tx=8 白板→桌面各产生两条 environment input reason=4 complete=1，之后环境诊断为 safeFailure，绘制循环停止。
- OwnerResult 的枚举定义位于 Draw3.Host.cpp。数值 4 对应 StartFailed。
- 三份均出现 RTS Extended stage=ready，且该行出现在 StartFailed 回执之前。
- 初始运行行记录 Pointer、resolved=Pointer、fallback=none、touchpad=5。TouchpadAvailability::Ok 的数值是 5。
- 重启日志只有 60 行，记录用户恢复程序启动及 UI 表面变化，无白板关闭事件。
- 故障日志没有 touchpad-init 阶段记录，也没有 Pointer notification 注册结果。不能从 reason=4 或 RTS ready 单独证明失败发生在 Pointer producer 还是 DM owner。

## 源码调用链

1. Draw3.Host.cpp 的 ServiceInputOwner 先调用 RequestExternalRetarget(destination)，随后调用 StartTargetInputOnOwner。
2. StartTargetInputOnOwner 调用 InitializeInputProducers。Windows 10 x64 初始设置为 Pointer 输入；Pointer 路径调用 WindowController::StartPointerInput。
3. Draw3.WindowControl.cpp 的 Pointer owner start 分支调用 DrawingPointerApi().notifications(window, FALSE)，也就是 RegisterPointerDeviceNotifications。
4. 初始进程启动的输入 backend 选择在 Pointer callback 返回 false 后会尝试 RTS。运行期 StartTargetInputOnOwner 也调用 InitializeInputProducers，但完整调用会先结束 backend 选择，再初始化 DirectManipulation。若 DirectManipulation 初始化失败，该调用不会回到 backend 选择流程。故障日志中的 RTS ready 缺少与 tx=8 启动尝试的关联标识，不能单凭它认定白板退出事务进入了 RTS。
5. Windows 10 build 19045 的 RTS 实际模式在 SelectTouchpadEntry 中得到 RtsOnLegacyOs，不会创建当前所需的 DirectManipulation 触控板 owner。若本次启动实际进入 RTS，而旧目标先前 touchpad 为 Ok，StartTargetInputOnOwner 会拒绝这次能力丢失，停止新 producer 并返回 false。当前日志不足以确认这条分支是否发生。
6. 环境事务下一步重启旧目标输入。该 HWND 也曾成功工作，再次注册可能再次失败，形成第二条 reason=4 和 SafeFailure。

## 本机原生 API 探针

在 Windows 11 build 26300 ARM64 上，用 .NET P/Invoke 调用 USER32 API 和隐藏 STATIC HWND，不启动产品 GUI。

| 调用 | 结果 | GetLastError |
| --- | --- | --- |
| HWND A 第一次注册，notifyRange=FALSE | TRUE | 0 |
| HWND A 第二次注册，notifyRange=FALSE | FALSE | 0 |
| HWND A 再调用，notifyRange=TRUE | FALSE | 0 |
| HWND B 第一次注册，notifyRange=FALSE | TRUE | 0 |

该探针证明本机 USER32 的同 HWND 重复调用失败、新 HWND 首次调用成功。它没有直接证明 Windows 10 22H2 的实现完全一致，也没有测量真实 Pointer 接触或 DM 手势。

## 旧版与修复版对照实验（Windows 11 ARM64 build 26300）

在仓库外的临时目录构建 `8ce97e93`。先用原始版本核对既有隐藏窗口测试，再为旧版环境自检明确选择 Pointer，执行桌面→白板→桌面，记录真实通知调用和 `StartInputAndNavigation` 返回值。对照组只将传给该函数的 build 参数设为 19045，用于选择项目中的 Win10 触控板策略。系统 USER32、COM、驱动和进程架构均未改变。探针与参数替换均未写入产品。

- **旧版，原生策略**：DComp、ULW 两组均观察到桌面与白板首次注册成功；返回桌面时对同一 HWND 注册失败，错误码为 0。实际模式从 `Pointer(4)` 切换为 `RtsExtended(1)`，Win11 上触控板仍为 `Ok(5)`，事务提交。这解释了只检查“成功退出”会漏掉的后端变化。
- **旧版，19045 策略**：进入白板成功。返回桌面及回滚白板时分别在原 HWND 观察到 `ok=0 error=0`，两次均启动 RTS，触控板均为 `RtsOnLegacyOs(2)`，不满足来源 `Ok` 要求。输入回执连续两次 `reason=4 complete=1`，随后 `phase=T2 confirm=failed result=safeFailure`，自检返回 1。由此在开发机上复现了现场的故障顺序。
- **修复版，19045 策略**：在临时构建中同时运行 DComp 和 ULW 的 Pointer 专项。每组两个 HWND 各 `registered` 一次，后续共 `reused` 十次，全部成功。每组完成两轮双向提交、一次换绑拒绝回滚、一次 DM 启动拒绝回滚及两次返回桌面时的隐藏帧回滚；各次检查均为 Pointer + `Ok`，自检返回 0。

以上能证明该机制足以触发故障。现场旧日志没有逐次注册返回值，仍须在 Windows 10 22H2 x64 实机核对往返和真实双指手势。

## 修复前代码边界

- Draw3.WindowControl.cpp:1762-1768：每次 StartPointerInput 都进入窗口 owner 的启动请求。
- Draw3.WindowControl.cpp:3361-3374：owner 每次 Pointer start 都要求 RegisterPointerDeviceNotifications 返回 TRUE。
- Draw3.WindowControl.cpp:1800-1823：Mouse owner 启动和停止采用独立消息确认。
- Draw3.Host.cpp:4786-4850：统一的输入 backend 选择、RTS / Pointer / mouse 路径和 DM 启动。
- Draw3.Host.cpp:5197-5229：运行期重启输入并校验原有触控板能力。
- Draw3.RtsStartup.h:96-117：启动回退顺序。
- Draw3.RtsStartup.h:122-136：Windows 10 下 Pointer/RTS 的触控板入口判定。
- Draw3.EnvironmentTransaction.h:164-172：新输入失败和回滚输入失败的事务转移。
- Draw3.HiddenWindowTest.cpp:5601 以后：已有环境重绑自检当前明确使用 MouseCompatibility。Pointer 路径存在于 RunShapeFocusHiddenTest(true)，但没有白板环境往返。

## 实施建议与未确认项

- 维护成功注册的实际 HWND 生命周期，避免同一存活 HWND 重复注册。仅缓存 HWND 数值不足以处理销毁后的句柄复用，需结合 WM_NCDESTROY 或 Window Service generation。
- 将 Pointer producer 失败、窗口通知注册失败及 DM 初始化失败分成可诊断阶段。
- 在运行期环境重绑保留当前 Pointer producer 并禁止跨 backend 回退。初次进程启动继续使用现有回退。
- 自动化需覆盖桌面与白板两个 HWND 各注册一次后的多次往返、白板窗口销毁重建和回滚。
- Windows 10 22H2 实机验证仍是决定性确认。也要核实两个入口的实际 RegisterPointerDeviceNotifications 调用返回值和 DM 初始化阶段 HRESULT。

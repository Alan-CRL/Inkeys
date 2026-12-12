**结论**

1. r1 的问题大多已在设计层面回应，但还没有全部闭合。设计纳入了逐 HWND 标记、5545 安全退出排除、画布取消 epoch、Host 的 teardown 标志和 W10 弱唤醒句柄。**关键缺口是：设计没有说明异步触摸取消和画布终态如何保留并传递 teardown 身份。**

2. 同步窗口属性范围能覆盖 `SendMessage(WM_CANCELMODE)` 的窗口过程，以及 `ReleaseCapture` 引起的同步 `WM_CAPTURECHANGED` 重入。`SetWindowPos` 引发的窗口位置处理也在调用返回前执行。相关代码确实会在处理这些消息时同步取消触摸路由，例如 Bar 的 `CancelWindow` 和 PageControl 的 `CancelTouch`。

   但这不代表所有派生取消都在属性作用域内：触摸路由的取消回调可能 `PostMessage` 唤醒后再执行；画布的 `WM_CANCELMODE` 处理会更新 epoch 并唤醒消费者，实际 `source-cancel` 或 `cancel-epoch` 由后续 Host drain 处理；`CancelClaimed` 也在 Host 事务阶段执行。窗口属性届时已移除。若这些路径仍直接 `RevokeHard`，已激活的 Click 仍会被误撤销。设计必须明确如何把 teardown 原因随异步取消传递到真正撤销凭据的代码。

3. 有误分类风险。窗口属性是 HWND 级共享状态，不绑定消息或调用线程。作用域期间，同 HWND 上重入或并发到达的普通取消也可能读到当前 token。嵌套事务若替换 token，内层清理还可能移除外层标记；token 比较能避免部分陈旧读取，却不能区分同窗口上的无关取消。设计需定义嵌套、并发消息和属性原有值的处理方式。

4. 实施前还需补充：

- 说明 touch cancel 回调、画布终态和 Host `CancelClaimed` 如何携带 teardown 原因，并证明真正撤销处读到该原因。
- 将 `WM_SHOWWINDOW(FALSE)`、`WM_WINDOWPOSCHANGED(SWP_HIDEWINDOW)` 和由此触发的取消逐项映射到各窗口处理路径。确认它们是否只在预期的工作区隐藏流程中硬撤销。
- 定义可嵌套且按 HWND 配对清理的属性生命周期，并处理并发或重入期间的非事务取消。
- 解释 teardown token 如何绑定已激活 Click 的来源窗口。Bar 的 `MakeBarPointerCancel`、PageControl 的 `CancelTouch` 会直接硬撤销凭据，不能只靠后续窗口消息分类来保留已激活 Click。
- 说明 `HideDesktop` 的每个调用点如何传递 token；当前 `IdtState.cpp` 调用 `RequestDesktopGroupVisibility(before, true)` 时没有 token 参数。

E3-A 的代码状态和“107 条轨迹一致”未在本次只读审查中独立验证。

E3 design approved — no：先解决异步取消原因传递、作用域误分类和 `HideDesktop` token 传递。
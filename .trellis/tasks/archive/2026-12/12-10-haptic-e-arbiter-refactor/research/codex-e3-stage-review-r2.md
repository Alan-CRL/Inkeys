r1 **部分关闭**。`WM_CANCELMODE` 等整窗清理的常规路径已把窗口级标记传到主栏、翻页和白板 worker。`ContactTokens::Touch` 的身份失配已恢复 Hard，W9b 的文档与用例一致，W10a 也已从实际进入空闲等待起计时。三个新基线仍待批准后冻结，当前默认轨迹目录缺这三项。

- **捕获变化仍会 Hard 撤销。** 桌面主栏和翻页的 `WM_POINTERCAPTURECHANGED` 经共享 `cancelId()`，回调仍收到 `false`。画布也把同一消息与带取消标志的 Leave／Enter 合流，发布未标记的 `Cancelled`，路由器随后按接触级撤销。带取消标志的分支应继续走 Hard。
- **主栏取消样本入队失败仍会 Hard 撤销。** `CancelBarTouch` 已按窗口级处理，但 `EnqueueBarPointerSample` 失败时忽略 `hapticPendingOnly`，会撤销动作已经执行的凭据。
- **旧版 `WM_TOUCH` 解码失败被降为 pending-only。** 读包失败或解码异常复用 `CancelWindow(origin)`，因此输入失败触发的路由取消也被当成整窗清理。Pointer 查询失败仍走 Hard。

静态核对了生产与测试 adapter、`ContactRecord` 的初始化和序列保护读写，以及轨迹的整值复制，未发现签名或布局回归。`git diff --check` 通过。构建与运行结果采用 Claude 的报告，本轮未重跑。

E3 approved — no（`UiPointerInput.cpp:1091,1100`、`Draw3.WindowControl.cpp:3457`、`Bar.Interaction.cpp:1524`、`UiPointerInput.cpp:1151,1155`）

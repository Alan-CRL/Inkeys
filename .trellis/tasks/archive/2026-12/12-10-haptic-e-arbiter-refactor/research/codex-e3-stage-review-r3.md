**r2 的三项已关闭。** 捕获变化走窗口级撤销，画布带取消标志的 Leave／Enter 仍走 Hard。主栏取消样本入队失败时保留 `hapticPendingOnly` 的语义。旧版 `WM_TOUCH` 读包失败或解码异常恢复 Hard。

**另有一处阻塞。** 桌面主栏和翻页的 Pointer 路径仍可能漏掉真实取消。取消标志仅在 `wParam` 中时，触觉观察器仍可因查询结果有效而跳过 Hard，路由解码也只检查查询结果。此外，带 `POINTER_FLAG_CANCELED` 但已无 `INCONTACT` 的 Update 会先被当成悬停跳过，活动路由收不到取消。

`git diff --check` 通过。构建和测试结果采用 Claude 的报告，本轮未重跑。

E3 approved — no（`Bar.Haptics.Pointer.cpp:76`、`UiPointerInput.cpp:1060,1074`）

r4 项已关闭。两处桌面失效路径均先对凭据表执行 Hard 失效，再进入 `WM_CANCELMODE` 收尾，符合 design §10.6。

锁顺序没有问题。`hapticMutex` 与 `barHapticMutex` 都只包住本地 token 表操作，作用域在递归调用、`PostMessageW` 和会话 `RevokeHard()` 前结束。未发现与其他锁的反向嵌套或锁序反转。

没有其他阻塞项。构建、headless、`--ui3-input-worker-test`、`--page-control-hidden-test` 和 trace 110 均按报告通过，trace 与 r3 一致。

E3 approved — yes
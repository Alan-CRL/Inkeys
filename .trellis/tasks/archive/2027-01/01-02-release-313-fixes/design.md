# 设计

## R1 关机守护

- 整体带入，不改逻辑：独立线程上的隐藏顶层窗口接收 `WM_ENDSESSION`，发起正常退出，`wWinMain` 收尾后放行。上限沿用现有 15 秒强制结束。
- 试算结果：只有 `Tests/coverage-map.json` 冲突。取当前分支版本，最后用一次完整覆盖率运行重新生成。
- `dev` 现在显式列出测试文件并按文件夹分组，因此 `session_end_guard.test.cpp` 要登记到 `Tests/platform/platform.vcxproj`，`Helper.SessionEndGuard.cppm` 核对 `InkeysBase.vcxproj(.filters)` 的分组。
- 与 `98546e069`（停止时提高识别线程优先级）的关系：后者缩短退出时间，对 15 秒上限有利，没有代码交叉。

## R2 快捷键回执

现状（读代码得出，未复现）：`Draw3.DrawingController.cpp` 的命令循环中，多步构造的撤销、重做执行后直接 `continue`，此时 `ShortcutCompletionGuard` 还没创建，所以没有回执。`Bar.KeyboardShortcuts.cppm` 的 `Drain()` 在有等待请求时停止分发，且没有超时，直到页面、模式、前台窗口或配置变化才清空。3.1.x 已发布版本同样如此。

改法：
- 把回执对象与授权检查提前到 `ShapeInteraction` 分支之后、预览合并之前；两条提前返回的分支把结果置为 `Applied`。
- 授权先于任何画面改动，因此作废的撤销也不会再关闭编辑框。
- 结束编辑后重新发布一次快捷键上下文，因为后面的空页判断和回执要用新状态。
- **接触未抬起时的另一处入口**（复审发现，原设计漏掉）：`Draw3.ShapeRuntimeActions.inl` 的 `drainActiveShapeControlBarrier` 会先于主循环取走命令，直接执行撤销、重做，并为清空提前取消构造。两处共用 `authorizeShortcut`：未获授权的当场回执并丢弃（第二轮复审指出，留给主循环可能在条件恢复后被重新放行）；当场执行的撤销、重做当场回执。保留“按着笔撤销立即生效并作废本次落点”的原有手感。一次按住只在接触期间处理第一条命令，之后的留到抬笔再取（`commandBoundaryPending` 的原有规则），由主循环照常执行并回执；本次不改。
- 核对命令循环中该位置之前的所有 `continue`，确认快捷键命令不会从那里无回执离开。
- 主栏一侧不改，不加超时：超时会掩盖丢失的回执。

测试：从 `feature/hotkeys` 的 `RunShortcutCanvasHiddenTest` 移植 SK20–SK24 与 SK30–SK35，去掉依赖按住操作的部分，登记为独立用例。先在未修复的代码上确认失败。

## R3 超级置顶接力

`67542d587` 让已完成接力的进程跳过整段超级置顶代码。这会连带跳过 `SuperTopFailSignal = true`，而它是启动时自动把 `PlugIn.SuperTop.Enable` 关掉的唯一依据。原样摘取后，拿不到 UIAccess 的机器每次启动都会重新提权并失败一次。

现有保护靠 `superTop_try.signal` 的 30 秒时限判断“同一次尝试”。接力超过 30 秒，或信号文件写不进去时，会再次接力。

改法：已完成接力、仍启用超级置顶且没有 UIAccess 时，直接置 `SuperTopFailSignal`，不进入接力循环。信号文件的判断保留给没有该参数的路径。判断抽成无副作用的小函数，供测试覆盖四种组合。

## 合入

`origin/dev` 与本地 `dev` 都是 `bugfix/chore` 的祖先，可以快进；用户改定由自己开 PR 合入。`dev` 若在此期间前进，先合入 `bugfix/chore` 并重跑受影响用例。

## 回退

三项各自独立提交，可单独还原。

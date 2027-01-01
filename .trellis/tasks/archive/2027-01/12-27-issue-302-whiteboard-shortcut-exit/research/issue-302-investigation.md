# issue #302 初步调查记录

调查日期：2026-12-27
当前分支：`bugfix/chore`
产品源码状态：调查开始前工作区干净，未修改产品代码。

## Issue 现象

GitHub issue #302 的标题是“以快捷方式打开 Inkeys 白板后退出白板，Inkeys 主界面不显示”。报告环境为 Inkeys 3.1.2、Windows 10 x64。用户描述的现象是：

1. 通过“Inkeys 白板”快捷方式启动并等待白板出现。
2. 点击“关闭白板”。
3. 再启动普通“Inkeys”快捷方式。
4. 主界面没有正常出现，普通启动显示已有实例提示，任务管理器中仍有 Inkeys 进程。

Issue 没有提供日志，评论列表为空。视频链接存在，但本轮没有把视频作为本地复现证据。

## 已确认的启动路径

- `Inkeys/IdtMain.cpp:942` 通过 `CommandPipe::HasWhiteboardArgument()` 设置本次启动的 `LaunchState::openWhiteboard`。
- `Inkeys/IdtMain.cpp:995` 通过 `CommandPipe::Admit` 进入同目录准入。无实例的白板冷启动获得 `Accepted`，然后在 `Inkeys/IdtMain.cpp:1007-1013` 建立命令管道并排队一次性白板意图。
- `Inkeys/IdtMain.cpp:3086-3089` 等待启动里程碑完成后消费命令管道 pending，调用 `RequestWhiteboardFromShortcut()`。
- `Inkeys/IdtState.cpp:1866-1872` 的快捷方式入口只请求白板工作区，不创建第二套窗口或绕过工作区交接。

因此，白板快捷方式本身不是一个只运行白板窗口的独立进程。它启动的是完整 Inkeys 进程，只是在启动完成后把工作区切到白板。

## 已确认的关闭路径

- 白板栏的关闭按钮在 `Inkeys/Inkeys/UI/Bar/Bar.Button.cpp:907` 调用 `RequestWhiteboardWindowView(false)`。
- `Inkeys/IdtState.cpp:1849-1863` 将原生窗口请求转换为工作区请求。
- `Inkeys/IdtState.cpp:620` 对 Close/Minimize 请求使用 `CurrentPrimaryWorkspace()` 作为目标。`Inkeys/IdtState.cpp:291-294` 表明无 PPT 会选择 `Workspace::Desktop`。
- 白板退出不是单独隐藏一个窗口，而是要经过设置窗口 owner 改挂、白板窗口关闭、桌面组恢复、Draw3 状态提交等交接步骤。任一命令失败都会进入现有工作区失败与回滚逻辑，进程本身不会因此自动退出。

## 与 issue 现象的关系

普通启动没有 `-Whiteboard` 参数。它会再次经过 `CommandPipe::Admit` 和 `Launch::Acquire`。如果第一次启动的完整 Inkeys 进程仍在，普通启动得到 Duplicate 并显示已有实例提示。因此“已有实例”能够与“主界面不显示”同时出现，说明第二次启动被单实例门拒绝，并不能证明第一个进程已经退出失败。

已有任务 `12-26-whiteboard-exit-owner-87/design.md` 的真实 UIAccess 主程序记录显示，白板退出阶段曾发生以下序列：设置窗口隐藏，目标为 Drawpad，`SetWindowLongPtrW(GWLP_HWNDPARENT)` 返回错误 87，实际 owner 保持白板，工作区事务回滚，白板继续显示。当前实现对应的 owner 操作位于 `Inkeys/Inkeys/Window/Window.cpp:4562-4592`。

这与 issue #302 的组合症状相符，当前判断为高可能根因，但 issue 本身没有日志，仍需用白板快捷方式冷启动路径确认：

- 失败是否发生在退出阶段的 `MoveSetting` 或后续窗口命令。
- 失败后桌面主栏是否只是被隐藏，还是 Draw3/Bar 根本没有恢复提交。
- 普通启动时旧进程是否处于 `WorkspaceTransitionFailure`、白板仍显示、白板隐藏或退出清理状态。

## 现有专项验证

按 `.trellis/spec/native-desktop/testing.md` 先取得看板地址 `http://127.0.0.1:47831/`，运行以下现有用例：

```text
python Tests/run.py app/whiteboard-command app/setting-owner-whiteboard-desktop-close app/setting-owner-whiteboard-desktop-minimize app/setting-owner-whiteboard-ppt-close app/setting-owner-whiteboard-ppt-minimize platform/window
```

结果：退出码 0，6 项全部通过。

这些用例证明现有命令管道、普通窗口服务的白板关闭/最小化顺序和窗口层服务基线通过。它们没有覆盖 issue 的完整冷启动白板快捷方式、真实 UIAccess 跨窗口层级以及随后普通启动这一整条用户路径，因此不能排除 issue。

## 初步结论与下一步

初步因果链是：

```text
白板快捷方式冷启动完整 Inkeys
  -> 白板工作区启动成功
  -> 关闭白板触发返回 Desktop 事务
  -> 设置 owner 改挂或后续窗口命令失败
  -> 事务回滚，白板/窗口状态未恢复到 Desktop
  -> 进程仍存活并保留单实例身份
  -> 普通快捷方式得到 Duplicate，用户看到“已有实例”
```

下一步应优先补齐不依赖 GUI 操作的状态断言和日志复现入口，覆盖 `-Whiteboard` 冷启动、关闭白板、事务成功/失败、Desktop 主栏可见性和普通启动 Duplicate 行为。若真实 UIAccess 条件仍只能人工触发，则把产品日志作为验收证据，并将修复限制在退出事务的失败处理或 Desktop 恢复路径。

## 用户决策与交接边界

用户已确认关闭白板后的目标行为是恢复 Desktop 主界面，并继续使用当前完整 Inkeys 实例。安全退出进程不作为 issue #302 的首选结果。

本次只提交 Trellis 任务记录和调查证据。产品实现、额外调查和任务激活延后，后续与 `12-26-whiteboard-exit-owner-87` 的 UIAccess 白板退出修复合并处理。

## 2027-01-01 复现与独立根因

白板退出报 87 修复后，本问题仍然存在，原先“同一根因”的判断不成立。Windows 11 26200 x64，Test 主程序，`-Whiteboard` 冷启动后关闭白板：超级置顶开、关各一次，以及修复前代码两次，主栏均不显示，进程继续运行，日志无 87 与回滚。

- 进入白板的日志为 `hidden=[]`，正常流程为 `hidden=[Drawpad,Bar]`。启动里程碑完成后立即请求白板，此时主栏窗口尚未首次显示。
- 关闭白板的日志为 `shown=[DrawpadPresentation]`。离开事务按进入时的 T0 快照恢复桌面组，快照里的主栏不可见，因此主栏不再出现。
- 代码位置：`IdtMain.cpp` 的 `TakeReadyPending` 分支，`IdtState.cpp` 的 `End()` 保存 `desktop = before`，以及 `WindowSteps` 的 `ShowDesktop`。

- 迟到的首次显示也救不回来：`TopWindow()` 只调用一次 `Show(Bar)`，此时桌面组已隐藏，请求被拒绝且没有重试。
- 补充验证：复现后从外部只对主栏窗口执行一次显示，主栏立即完整显示。截图确认按钮与图标正常。

方案见 [design.md](../design.md)。上文“高可能根因”和“合并处理”的判断已被本节取代。

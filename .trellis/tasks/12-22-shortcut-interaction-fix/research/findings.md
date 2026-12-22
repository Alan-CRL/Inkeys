# 调查记录 · 2026-12-22

代码基线 9253dba6（feature/hotkeys）。本轮只读代码、配置和日志，没有编译、运行程序或复现。

## P1 按住 B 橡皮

**已排除**
- 保存。`Build/x64/Release/Inkeys/Config/main.json` 有 `HoldEraser, Key=66, Modifiers=0, Devices=7, Enabled=true, Global=false`，无冲突绑定。
- 本次失败由设置窗口占前台引起。19:58:49 重启后的日志显示 19:58:51 进入批注，设置窗口的渲染记录到 19:59:18 才出现。前提是用户在这段时间里试的 B，需向用户核对。
- 快照丢字段。`Draw3.ContactInput.cpp:261` 整体复制 `ContactSnapshot`，包含 `held`。
- 生产入口没接读取函数。`Draw3.Host.cpp:660` 传入 `CurrentHold`，RTS（`Draw3.RealtimeStylus.cpp:1410`）和 Pointer（`Draw3.WindowControl.cpp:1725`）都走 `PublishDown`。

**旁证**
12-18 日志 21:43:26 至 21:43:43，consumed 由 74 增到 146，submitted 保持 29。按住类绑定只消费不提交，所以很可能已经匹配到 B，断点在匹配之后。该计数不含绑定标识，不能当作证明。今天的日志没有开启追踪，没有计数。

**候选，按验证顺序**
1. 按住状态在落笔前被取消。`KeyboardShortcuts.Transport.h:393` 的 `PublishRoute` 遇到前台、批注、模态等变化即调用 `holds.Cancel()`。重复按下在 :224 提前返回，不会重新登记，键还按着也无法恢复。
2. 按下时路由过期。同文件 :274 只有 `fresh` 才登记，但按键已被拦截，也不计入 stale。
3. 按下边沿未到达。服务线程在两次泵消息之间会取配置锁、校准和唤醒 UI3，低级钩子超时后系统会跳过或移除钩子。目前没有回调耗时数据。
4. 按住字母键时系统抑制触控板。需先问清用户用的是触控板、鼠标、触摸还是笔。
5. 落笔已取得 `held`，后续工具选择或橡皮执行未生效。`Draw3.DrawingController.cpp:27120`、:27142 静态看正确，需运行确认。

另外，悬停光标由 `entryCanErase`（:26566）决定，不看按住状态。按下 B 后、落笔前光标仍是画笔，可能加重“没反应”的印象。

**测试缺口**
`keyboard_shortcut_input_tests.cpp:167` 只测匹配器，`draw3_contact_tests.cpp:82` 用假读取函数，`TestTemporaryTools` 只测选择函数。没有用例从按键走到实际笔迹。

## 实施中的运行结果

新增 `--draw3-shortcut-hidden-test`。修复前运行：
- 按住 B 的三种设备、三种基础工具全部擦除成功（SK03–SK09）。排除候选 5。
- 构造中的撤销、重做已执行但无回执（SK32、SK34 失败）。
- 已作废的撤销关闭了编辑框（SK22、SK23 失败）。

修复前，按住状态在前台变化或路由过期后不恢复（单元用例失败 3 项），Ctrl+E、Ctrl+Z、Ctrl+P 连按用例失败。主栏用例首次对照因测试顺序无效，调整顺序后分别用旧、新逻辑重跑，旧逻辑失败、新逻辑通过。

## P2 图形构造中的请求没有回执
`Draw3.DrawingController.cpp:32666`、:32673 执行撤销或重做后直接 `continue`。负责回执的 `ShortcutCompletionGuard` 在 :32700 才创建。主栏 `Bar.KeyboardShortcuts.cppm:307` 在有等待请求时停止分发，直到 :96 的 2 秒上限。12-18 日志有三次超时，能否归因于此尚不确定。

## P3 等待期间全部串行
画布命令只在 `active.empty()` 时消费（:32519）。撤销要等所有活动接触收尾，主栏同时停止分发所有快捷键。超时还会从队列移除撤销、重做和批注往返（`Timeout()`，:116）。

## P4 工具切换使后续按键作废
`Current()`（:134–143）要求意图的模式修订与当前一致。`Execute`（:266）切换工具后不更新 `ownRevision`：
- 同一批中后面的意图在 `Dispatch`（:221）静默返回。
- 下一轮 `Poll` 判为外部变化（:357），`Retire()` 清空队列并撤回正在等待的请求。
- 路由重新发布前按下的键带旧修订，计入 discarded。
12-18 日志 discard=0，说明第三种情况当时没有发生。第一种没有计数。

## P6 授权前的副作用
:32687–32688 先关闭编辑框或结束焦点，:32714 才检查授权。

## P7 设置窗口前台
`Bar.KeyboardShortcuts.cppm:347` 只要设置窗口是前台就置 `textInput`。画布对 `WM_MOUSEACTIVATE` 返回 `MA_NOACTIVATE`（`Draw3.WindowControl.cpp:4057`），主栏相同，因此在桌面上落笔不会让设置窗口失去前台。

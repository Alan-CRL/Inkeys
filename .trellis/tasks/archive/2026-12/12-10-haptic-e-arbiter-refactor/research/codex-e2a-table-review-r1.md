## 结论：需修改

#9 的恢复条件、硬撤销后的状态清理和等待契约都需要补齐。现有表会在画布门禁关闭时留下绑定，也会改变普通空闲收到 Down 后的处理顺序。以下为只读静态审查，未修改文件或运行测试。

## 阻塞

- **#4/#5/#8/#9 给延后范围补齐生命周期。** `Click → Enter 延后 → 合格 Down` 时，`Begin` 会重新投递同一 revision。#5 应消费这次请求，清掉旧 `deferredRange_`，并在实际满足 B13 条件时保留 W2 的 `D→A→T`。单凭 Begin 匹配、存在笔划或 Attach 成功都不足以确认书写接管。#8 保留 `ui_` 可以成立，但 seal、Leave、Cancel、身份失配和关门禁须使旧候选失效。到期时先处理当前失效和新范围，再核对范围 revision、后端绑定代际、两个画布门禁、绘制开关及活动笔划，**全部通过才 Attach，成功才置 `bound`**。当前 #9 把第二道门禁放在 Attach 之后，会留下一个以后可被 B13/B15 使用的旧绑定。即使绑定代际不符，#2 也要清掉过期 `ui_`，只跳过针对旧绑定的 `D`。 [转移表:30](<D:/Project/Inkeys/Repo/Inkeys/.trellis/tasks/12-10-haptic-e-arbiter-refactor/research/e2a-transition-table.md:30>) [范围邮箱:86](<D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticRequest.h:86>) [DC:24947](<D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:24947>)

- **#1/#13/#15/#16 明确撤销顺序。** E2a 保留立即 `D` 的语义，`D` 已调用 `StopFeedback`，无需额外发 `S`。若只撤销正在播放的第一项，第二项按自身凭据重新校验后走 `D→A→C`，不能再走同笔直发。若 run 变为 0 或换代，清除已取出的旧 run 待发项，阻止旧 `deferredRange_` 经 #9 恢复，并在发送前重读 run/valid，覆盖 Attach 期间发生的撤销。Host 直接退出时沿用 B21 `S` 和 Host `Shutdown`，同时清理仲裁器状态，别依赖再跑一轮 #1。 [邮箱:299](<D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticRequest.h:299>) [后端:492](<D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticFeedback.cpp:492>) [DC:36972](<D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:36972>) [Host:4555](<D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.Host.cpp:4555>)

- **等待契约有漏项，且普通空闲的 `WaitForWake → continue` 会改变非触觉行为。** 原 `WaitDequeue` 醒后在原位置出队并执行 `processCommandAndReconcile`，立即发布 Down 的绘制活动；直接 `continue` 会先经过下一轮的泵、seal 等逻辑。两处无限等待都应保留原位出队与处理，只有纯触觉超时才回到触觉服务。保留 generation 捕获、复查、ACK 和诊断停点，只在有期限时限时。 [DC:28001](<D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:28001>) [DC:34507](<D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:34507>) [输入等待:1411](<D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.ContactInput.cpp:1411>)

  | Run 等待点 | 覆盖情况与修正 |
  | --- | --- |
  | [环境泵、白板挂起:33107](<D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:33107>) | 表列出了外层 `environmentWait` 和 `250ms`，须明确两处都取期限最小值，并补泵回调内部长操作的边界。 |
  | [Laser Hold、普通空闲:34507](<D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:34507>) | 已列正常 Hold、载入重试、调试等待和普通无限等待。漏了 Hold 期限计算失败后的第二处无限 `WaitDequeue`。 |
  | [帧延迟及 ULW:33572](<D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:33572>)、[提交前相位等待:36254](<D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:36254>) | 表只列失败后的 `continue`。补实际阻塞前的服务及可控超时。ULW 的阻塞 `Map` 没有可传的超时，契约须说明该限制。 [ULW 读回:1031](<D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.TransparentPresentation.cpp:1031>) |
  | [帧尾:36737](<D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:36737>) | 逐项补节拍循环与提交失败重等、光栅失败 `16/250ms` 退避、拒收接触节拍、活动接触期限、纯上层等待。橡皮空闲还须把触觉期限传成 `hasDeadline=true`，否则会留在内部 `1000ms` 重等循环。帧节拍保留原呈现期限，触觉先到只服务触觉。 [橡皮等待:8045](<D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:8045>) |

## 重要

- **同 pointerId 只说明后端可能复用控制器。** `A(same id)` 确实直接返回，`C` 也不清连续播放标记。若画布预设后只做 `A(same)→C`，旧预设可能残留，后续同波形 `T` 会直接返回，换波形则会隐式 Stop。即使标记已清，`T` 仍会发送新波形，源码无法保证硬件保留 Click。白板同窗口或桌面栏跨窗口都应保留 `CanvasPreset→UiClick` 的 `D→A→C`。仅当当前 owner 确为 UiClick、pointer 与绑定代际均匹配时允许 #13 直接 `C`。保护期间无命令只能防止应用主动截断，不能证明同笔重发或设备端完整播放。 [后端:451](<D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticFeedback.cpp:451>) [后端:501](<D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticFeedback.cpp:501>) [单次发送:757](<D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticFeedback.cpp:757>)

- **§5 的两处设计冲突需要定稿。** W4 的 `awaitingReconnect` 在 §5.1 排除、§6 保留。建议明确采用 §6，续接等待只阻挡待发 Click，不触发 W2 抢占。#15 的失败即丢弃符合 E1 的失败轨迹，却与 §10.2 的失败保留冲突。建议明确区分「门禁或保护阻挡，保留至期限」与「实际 Attach/Send 失败，记录并尝试下一项」。先执行 `D` 的分支也必须同步清掉旧 owner，失败后不能仍声称持有旧绑定。 [设计:57](<D:/Project/Inkeys/Repo/Inkeys/.trellis/tasks/12-10-haptic-e-arbiter-refactor/design.md:57>) [设计:76](<D:/Project/Inkeys/Repo/Inkeys/.trellis/tasks/12-10-haptic-e-arbiter-refactor/design.md:76>) [设计:135](<D:/Project/Inkeys/Repo/Inkeys/.trellis/tasks/12-10-haptic-e-arbiter-refactor/design.md:135>) [失败基线:4](<D:/Project/Inkeys/Repo/Inkeys/InkeysHeadlessTests/data/haptic-trace/W5c.txt:4>)

## 建议

- **按命令位置核准 G3。** W1 改 `S08/S13/W1a/W1b`，另漏列 `S35b` 第 7 步的 B2；`W1c/d` 是新增用例。W2 的 `S17` 保持原命令。W3 改 `S14/S33/X6a/b/X7a/b`，按表在恢复 `continue` 前服务也会移动 `X5` 的命令，须补入映射。W4 改 `S18b/S35a/S07e`，其中 `S18e` 是 `S35a` 的别名。W5 改 `S19/S19b/W5a`，`W5b/c` 后端命令本已符合失败后尝试下一项。W6 的 `S20/W6a/b` 改解绑时点，`S15/S40` 验证到期唤醒与解绑位置，`W6c/d` 保持待发边界，`W6e` 新增。`Z3cBefore/After` 也经过 `Advance(260)→Wake→B8 D`，存在 W6 时点变化，不能预先承诺逐条相同。额外的空轮、重试命令或 Down/ACK 改序须按 G3 查明来源。 [场景映射:67](<D:/Project/Inkeys/Repo/Inkeys/.trellis/tasks/12-10-haptic-e-arbiter-refactor/research/e2a-transition-table.md:67>) [S35b:37](<D:/Project/Inkeys/Repo/Inkeys/InkeysHeadlessTests/data/haptic-trace/S35b.txt:37>) [X5:4](<D:/Project/Inkeys/Repo/Inkeys/InkeysHeadlessTests/data/haptic-trace/X5.txt:4>) [Z3cAfter:10](<D:/Project/Inkeys/Repo/Inkeys/InkeysHeadlessTests/data/haptic-trace/Z3cAfter.txt:10>)

- **把队列满载和期限边界写成明确规则。** #10 的「全部放入」与 8 项上限会在下一轮邮箱再次填满时冲突。规定稳定的并列次序与溢出处理，每轮最多提取一次，等待前仍可复查撤销。`Current()` 包含 `+250/+5000` 边界，待发项应在首个失效时刻唤醒，避免有效项卡在零超时循环。用真实等待补测期限前后 Down、ACK 前后发布、保护中 seal 后到期，以及第一项撤销时第二项仍待发。 [凭据边界:37](<D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticRequest.h:37>) [转移表:41](<D:/Project/Inkeys/Repo/Inkeys/.trellis/tasks/12-10-haptic-e-arbiter-refactor/research/e2a-transition-table.md:41>)
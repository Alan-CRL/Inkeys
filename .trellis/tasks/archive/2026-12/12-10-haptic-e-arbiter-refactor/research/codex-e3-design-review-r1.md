1. **G6 有漏项和误分类。** 全仓检索含 `InkeysHeadlessTests`，未发现表外的直接状态写入。激活入口还应列出主栏 `BarActivated`、PPT 翻页接收者、`WhiteboardControlsHost` 和 `ShapeEditorLayer`。失效分类须拆开 `MakeBarPointerCancel`、触摸取消回调、路由 `source-cancel` 和 `CancelClaimed` 的上游。它们都可能由切换事务触发。`ClickMailbox::Clear` 也由 `Start()` 调用。 [Bar.Interaction.cpp](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/UI/Bar/Bar.Interaction.cpp:956) · [Draw3.Host.cpp](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.Host.cpp:1985)

2. **令牌能修复 1‑B 已定位的两处直接撤销，但整条切换链仍有缺口。** `HideDesktop` 会隐藏包含主栏和 PPT 翻页窗的窗口组，设计仍把隐藏通知归为 Hard。同一条 `WM_CANCELMODE` 还会让主栏和翻页先走 `Touch::CancelWindow`，让画布 Pointer 后端先发布 `Cancelled`，随后才推进路由取消代际。正常 Up 会退役触摸生产者，所以触摸回调本身未证实会撤销这次 Up Click。普通 `WM_CAPTURECHANGED` 也不直接作废主栏笔槽，但 Window 服务兜底 `ReleaseCapture` 仍可能触发触摸或画布的二次取消。反向误判也存在：`IdtState:5545` 可在关闸失败后的 stopped/fatal 安全退出中执行。普通无标记消息仍会判 Hard，但仅凭当前令牌无法排除同令牌重放、错投或回滚后消费，也不满足 §10.4 的目标绑定和消费退役要求。 [IdtState.cpp](D:/Project/Inkeys/Repo/Inkeys/Inkeys/IdtState.cpp:4984) · [Window.cpp](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Window/Window.cpp:3049) · [Draw3.WindowControl.cpp](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.WindowControl.cpp:3465)

3. **打包原子状态可用。** CAS 成功用 `acq_rel`、失败和读取用 `acquire` 足够。首个时间戳不会被覆盖，Hard 保留时间戳且不可复活。`KeepCompleted` 在 `upAt` 写入与检查共用 token 锁的前提下等价于原意图，激活竞争由 `RevokePending` 的 CAS 裁决。应明确 `ActivateAt` 的有效时间范围 `0 < now < 2^62`，并让 `ClickInactiveReason` 从一次快照解码状态和时间。 [Draw3.HapticRequest.h](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticRequest.h:35) · [Bar.Haptics.cppm](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/UI/Bar/Bar.Haptics.cppm:49)

4. **路由代际规则按当前写法不成立。** 鼠标和笔／触摸使用不同代际。若先发布取消代际、再写 Hard 水位，消费者可能把真正的 Hard 当成 Teardown。应按设备域一致发布取消代际与 Hard 水位，并延续现有 Down／终态顺序，用该接触适用的取消区间判定原因。 [Draw3.ContactInput.cpp](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.ContactInput.cpp:1107)

5. **W10 需要主动唤醒。** `UiRevoked()` 复核后现有 `Detach` 已包含 Stop。`sentAt + 251 ms` 是保护到期的兜底，单靠它无法满足 §10.4 的撤销唤醒要求。沿用 Host 的 ControlWake，并覆盖 Attach 后、Send 前及 Send 后的撤销交错。 [Draw3.HapticArbiter.inl](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:428)

以上为只读源码审查，未修改文件，未运行实机测试。

E3 design approved — no（补齐 G6 和事务派生取消；限定令牌目标并按消费或回滚退役；按设备域一致发布路由取消原因；补上 Hard 撤销唤醒。）
**E3 不通过。** 直接调用点大体符合 G6，但窗口级清理仍能经主栏、翻页窗和画布的下游路径 Hard 撤销已激活凭据。

1. **G6 与 1-B。** `InvalidatePending`、取消序号、`ClearBarInteractionMessages` 和路由器三类批量取消的直接处理符合 §10.6。新 Down、Pointer 设备或 cursor 失配、真实接触取消、入队失败和邮箱清理仍是 Hard。遗漏在后续交付：
   - **桌面主栏／PPT 翻页窗。** `WM_CANCELMODE` 等窗口消息经 `Touch::CancelWindow` 同步进入 `CancelBarTouch`／`CancelTouch`，仍对当前凭据执行 Hard。`WM_POINTERCAPTURECHANGED` 也会通过共享 Pointer 路由进入同一回调。翻页方向键可在 Down 激活，因此松笔前可以命中已激活凭据。
   - **画布／白板主栏。** Pointer 后端在推进窗口取消代际前先发布 `Cancelled`，路由器会将该终态当作 `source-cancel`。即使路由器选择了 pending-only，`WhiteboardControlsHost::Cancel` 仍会投递普通 `Cancel`，白板主栏 worker 随后再次 Hard 撤销同一凭据。
   - **反向误降级。** `ContactTokens::Touch` 把 `hSource` 设备失配与普通 Up 关联失败一并改为 pending-only。G6 R4 允许保留普通终态关联失败的已激活凭据，§10.6 明定设备身份失配仍是 Hard。

2. **原子状态与 W10。** 三态 CAS、`acq_rel`／`acquire` 和单快照读取正确。`PublishControlWake` 只排入控制唤醒并发信号，入队锁内没有回调，也没有回到主栏或邮箱的反向锁路径。`Stop` 用同一把锁等正在执行的回调结束并清空回调，再取得邮箱锁清队。Host 析构先调用 `Stop`，凭据只持弱引用。2000 轮测试正确检查每轮的合法结果，但允许单方全胜。W10a 记录到了撤销后的解绑，但没有先确认绘制线程已进入空闲等待。

3. **验证缺口。** W9b 测的是未激活凭据的批量撤销，§11.2 指定的是已激活凭据在取走前被接触级 Hard 丢弃；原有 S21a 已覆盖直接 Hard 的结果。新增三个基线只在临时目录，默认轨迹命令会因缺少基线而失败。本轮只读核对了源码和轨迹文件，确认 107 个旧场景按比较器规则逐行一致。构建和运行结果采用 Claude 的报告。

E3 approved — no（`Bar.Interaction.cpp:3810,1633`、`PageControl.cpp:3597`、`Draw3.WindowControl.cpp:3466`、`Bar.Haptics.cppm:172`、`Draw3.HapticTraceTests.inl:1816,1948`）

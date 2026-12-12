**E2a 暂不批准。** 逐段核对了 E1→E2a 的轨迹、仲裁器和 Run 等待路径。以下是只读审查结果，未修改文件，未重跑构建或测试。

### 1. 状态机

- **硬撤销可能丢失解绑依据。** 播放中撤销凭据，若匹配 Begin 先于下一次服务执行，`Protected()` 返回 false，B2 只清 `ui_`，不解绑。匹配的普通 Up 同样只发 Stop 就清归属。下一次 #1 已无归属可检查，旧后端绑定可能一直留到下一次显式解绑。最小修复是让 B2/B3/B5 和 Click 服务共用归属收尾，在清 `ui_` 或选择 #13/#15 前先处理硬撤销及到期，并避免重复解绑。 [Draw3.HapticArbiter.inl:73](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:73) [Draw3.HapticArbiter.inl:347](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:347)
- **延后范围可能跨后端代际和 run 恢复。** 跳过路径可先解绑旧 Click，保留其延后范围，再播放新 Click。新 Click 到期后，`attached_ == 0` 仍允许恢复旧候选。若旧 Click 解绑后才换 run，`ui_` 已空，换代清理也会漏掉候选。最小修复是给候选保存所属 run 和绑定代际，在恢复前验证，并在 B14 身份不符时显式清除。另有一处反向偏差，#9 会被任意进行中的 Pen 拦下，超出了表中的「未结束且合格」条件，删掉这个额外循环即可。 [Draw3.HapticArbiter.inl:264](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:264) [Draw3.HapticArbiter.inl:388](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:388) [Draw3.HapticArbiter.inl:409](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:409)
- **满队列可让邮箱余项失去服务机会。** `pending_` 满 8 项时停止提取。若同轮门禁打开，8 项全部失效或发送失败，邮箱唤醒又已消费，下一次空闲等待就可能无限阻塞。最小修复是在提取触顶且本轮腾出槽位时安排一次复查。还要在 B16 前复查每项的 `Current()`，否则前一项慢速 Attach/Send 可让后一项跨过期限，后一项仍会先 Detach/Attach。另一个换代窗口沿自 E1：旧 context 传给 `Take()` 会移走新 run 的有效项。应在邮箱锁内先比较 run，失配时直接返回，并在下次提取重读。 [Draw3.HapticArbiter.inl:440](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:440) [Draw3.HapticArbiter.inl:493](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:493) [Draw3.HapticRequest.h:334](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticRequest.h:334)

常态下，#5 已检查绘制与画布门禁，#13 同时检查 pointer 和绑定代际，直发失败保留旧归属。队列按激活时刻稳定插入，同刻保留提取顺序，异笔等待允许后续同笔直发，符合 §7。Run 退出也会清队列和候选。 [Draw3.HapticArbiter.inl:138](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:138) [Draw3.HapticArbiter.inl:382](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:382) [Draw3.HapticArbiter.inl:453](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:453)

### 2. G3

87 份 E1 轨迹中 22 份变化，另新增 W6e。仓库中 88 份 E2a 基线正文与临时轨迹一致。

| 白名单 | 变化发生的位置 |
|---|---|
| W1 | S08、W1b 的 Enter 去掉旧绑定命令，S13 的 seal 去掉 B5，W1a、S35b 第 7 步的 Down 去掉 B2。W1d/W1e 的 Enter 延后，W1d 到期恢复，W1e 经 seal 后只解绑。 |
| W3 | S14 移到 pump skip 前播放，S33 移到 suspended skip 前提取并受隔离门禁阻挡，X6a/X6b 移到各自失败 skip 前播放。 |
| W4/W5 | S07e 在隔离解除后播放旧项，下一 Click 转为 W5 hold。S18b 在 Up 退休后播放，S35a/W1c 在 Laser 中播放。S19/S19b 批量提取后按激活顺序选择，W5a 同笔直发，W5b/W5c 只前移第二条 `click take`。 |
| W6 | S20/W6b 去掉旧凭据到期时的提前解绑，S14/W1d/W1e 按发送后的窗口解绑，W6e 新增空闲自行返回。 |

可见的命令变化均落在上述触发位置，S17 的 W2 命令序列相同。生产路径仍有第 1 节所列的跨时钟、跨 run 行为，固定时钟和成功路径基线覆盖不到。S07e 跨 W4/W5，W1c 的实际差异属于 W4，建议在 G3 映射中明确这两处。 [e2a-transition-table.md:124](/D:/Project/Inkeys/Repo/Inkeys/.trellis/tasks/12-10-haptic-e-arbiter-refactor/research/e2a-transition-table.md:124)

### 3. 等待与 G8

- **等待。** 两处无限等待的定时替代均按「捕获 generation → 尝试出队 → 等待 → 再出队」执行，成功后原位处理一条，`nullptr` 控制 marker 仍走原处理器。未发现 Down、ACK 或控制 marker 丢失、重复或改序。需封顶的等待均已覆盖，帧节拍、提交前相位及 `PrepareFrameLatency` 属于约定例外。期限计算与清理共用 tick 边界，正常到期不会持续返回 0。`GetTickCount64` 粒度和 QPC 的短轮询尾段可能造成短暂复查，满队列遗漏复查则是上面列出的实际问题。§6.5 仍写 `sentAt + 250`，实现和 §7 用 `+251`，需统一并测试两个边界。 [Draw3.DrawingController.cpp:25001](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:25001) [Draw3.ContactInput.cpp:1572](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.ContactInput.cpp:1572) [Draw3.HapticArbiter.inl:164](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:164)
- **G8。** 新服务点在泵回调返回或局部锁释放之后执行。邮箱 `Take()` 已返回才记录诊断或调用后端，隔离门禁读取原子状态。未发现新路径持有 DC、UI 或邮箱锁执行后端调用或诊断日志。 [Draw3.DrawingController.cpp:33134](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:33134) [Draw3.DrawingController.cpp:33502](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:33502) [Draw3.HapticArbiter.inl:445](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:445)

### 4. 测试

- **W1c 未走到受保护的 B3/B4。** 基线明确是 `mb End ... -> 0`，跳过 `OnCanvasContactEnd()` 也能通过。最小修复是构造匹配终态并断言 `End -> 1`，再核对该步无 Stop/Detach。W1d 已覆盖到期的 `B8→B22→B23`。W1e 覆盖 seal 场景的最终结果，但同轮 Leave 和 gate reset 也会作废候选，需隔离 seal 清理才能单独检出该分支回归。 [W1c.txt:30](/D:/Project/Inkeys/Repo/Inkeys/InkeysHeadlessTests/data/haptic-trace/W1c.txt:30) [W1d.txt:15](/D:/Project/Inkeys/Repo/Inkeys/InkeysHeadlessTests/data/haptic-trace/W1d.txt:15) [W1e.txt:12](/D:/Project/Inkeys/Repo/Inkeys/InkeysHeadlessTests/data/haptic-trace/W1e.txt:12)
- **W6e 证明能自行返回，未约束返回期限。** 推进的是触觉假时钟，等待用的是真实 QPC，`WaitParked(3000ms)` 可接受错误的长超时。补实际传入的等待上限和超时原因断言，并核对下一轮唯一的 B8。显式 `gate/hold/expire` 提高了可观察性，但删除 take 后的自动补记后，通用录制器不再检查每个 take 的处置。S14 的首段回执也弱于原 Click 事件回执。最小修复是断言 S14 的泵步先播放再 Skip，下一段只收尾，并对每个取出的 Click 核对其播放、失败或保留事件。 [Draw3.HapticTraceTests.inl:152](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticTraceTests.inl:152) [Draw3.HapticTraceTests.inl:1191](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticTraceTests.inl:1191) [Draw3.HapticTraceTests.inl:1525](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticTraceTests.inl:1525)

E2a approved — no（修复归属撤销、延后范围换代、待发队列复查与过期处理，并补实关键断言）。
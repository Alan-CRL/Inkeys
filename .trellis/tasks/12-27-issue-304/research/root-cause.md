# Issue #304 根因调查（补充分析）

## 新观察带来的结论修正

用户补充了两个关键条件：

- 通常在原地按住接近 10 秒后才出现。
- 卡住后将光标移动到主栏，主栏仍能正常显示光标，但画布上的激光笔光标也停止移动。

这两个条件削弱了“单纯准入 revision 变化导致合成 Up”的解释。准入 seal 仍是一个会产生旧位置 Up 的危险路径，但它不能单独解释稳定的约 10 秒阈值，也不能解释画布光标本身停止更新。

## 更准确的故障边界

RTS `Packets` 回调同时负责两件事：

1. `coordinator_.PublishMove(...)` 将接触位置写入 Draw3 接触 mailbox。
2. `PublishPenCursor(...)` 将画布笔光标位置发布给 Draw3 光标路径。

代码位置为 `Draw3.RealtimeStylus.cpp:1546-1608`。因此，当画布激光光标和绘制内容同时冻结，而主栏独立窗口仍能显示光标时，故障边界更可能在“画布窗口的 RTS/Draw3 输入路径”而不是激光粒子或激光几何渲染本身。主栏显示只能证明系统指针仍有输入，不能证明画布 HWND 仍收到 `Packets`。

如果画布没有收到新的 `Packets`，Draw3 会继续使用 `runtime.lastInputSnapshot`。真实 Up 到达时，终态模型自然会回到最后一个有效位置，于是出现“松开后瞬移到最后停下的地方”。

## 仍需区分的两个候选机制

### 候选 A：画布 RTS 进入停滞或失去窗口归属

- 约 10 秒是外部笔驱动、RTS 接触/窗口捕获或系统按住手势的时间阈值。
- 主栏是独立窗口，仍能收到自己的指针消息。
- 画布光标和绘制同时停滞，符合 `Packets` 不再进入画布窗口的特征。
- 该机制会影响所有依赖同一 RTS 画布输入路径的工具，包括普通笔、硬笔、荧光笔、激光、橡皮和几何工具。

### 候选 B：Draw3 绘制线程被卡住

- 画布光标由 Draw3 owner/renderer 消费路径更新，绘制线程卡住会同时冻结激光轨迹和画布光标。
- 主栏独立线程仍可显示光标。
- 需要性能/线程日志证明绘制线程在约 10 秒时停在 GPU 提交、锁或某个同步等待中。
- 当前代码中没有找到一个明确的 10 秒 Draw3 等待常量。激光粒子池按 1.1–2.5 秒寿命回收，也没有证据表明静止激光会持续发射粒子造成 10 秒后耗尽。

## 激光专属路径检查

激光粒子只在 `runtime.laserParticleMovedThisFrame` 对应真实移动时按速度发射，静止时 `motionSpeedDipPerSecond` 为 0，不能解释“原地按住接近 10 秒后才卡住”。激光生命周期 `BeginLaserContact/EndLaserContact` 也没有静止超时自动结束逻辑。

因此，当前证据不支持“激光粒子池耗尽”或“激光生命周期自身的 10 秒超时”作为根因。

## 其他工具类型的风险判断

普通笔、硬笔、荧光笔、激光、橡皮和几何工具都要经过相同的 RTS `Packets` → `PublishMove` → Draw3 mailbox 路径。因此：

- 若复现时画布光标也冻结，问题具有公共输入路径风险，其他工具都可能受到影响。
- 激光的特殊性只在消费后的激光 coverage/粒子路径，不能解释画布光标停止。
- 几何工具还会在 Draw3 消费层更新 `rawEndpoint`，所以一旦公共 Move 停止，也会表现为几何端点不再跟随。
- 橡皮和普通笔的视觉结果可能不同，但不能据此排除公共输入故障。

## 当前最可信结论

已确认的直接原因是：卡住期间画布窗口没有获得新的有效 Move 消费，Draw3 只能保持最后快照，最终 Up 使用该旧快照收尾。现在最需要确认的是“为什么约 10 秒后画布 RTS `Packets` 停止，或 Draw3 owner 停止消费”。原先把根因直接定为 admission seal 过早收尾证据不足，应降级为次要候选路径。

## 下一步所需诊断证据

在一次复现中同时记录：

- RTS `Packets` 到达、解码、`PublishMove` 返回值、`PublishPenCursor` 时间。
- `ContactInputCoordinator::PublishMove` 的失败原因，包括 `move-writer-busy`、`move-no-producer-route`、`move-route-closed-or-quarantined`。
- Draw3 frame heartbeat、最后消费 sequence、`runtime.lastInputSnapshot.qpc`、`activeContactCount`。
- `AdmissionRevision` 是否变化，以及 `sealPresentationContacts` 是否执行。
- 绘制线程是否停在 GPU Present、粒子提交、输入锁或其他同步点。

这些日志可以一次性区分 RTS 停止、mailbox 路由丢失、Draw3 消费停滞和 admission seal 四条路径。

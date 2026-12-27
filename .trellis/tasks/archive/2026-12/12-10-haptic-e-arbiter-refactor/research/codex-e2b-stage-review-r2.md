r1 的阻塞项已基本关闭：可信悬停样本校验、B3/B20 后的预设状态处理、B26 门控、读取失败保留状态和 provider 命中状态去重都有对应实现；W7g、W7h、W8a 也覆盖了原先指出的路径。RTS、Pointer 和 Down 样本都使用 `QueryPerformanceCounter` 时间戳，未发现时钟域不一致。`TickPreset` 在有未完成笔划时仍调用 backend，但不把该调用记作有效的悬停预设，这与笔划反馈继续工作的意图一致。

仍有一个换笔时序反例：A 绑定期间，B 的控件悬停样本会在 `RefreshHoverLayer` 被忽略；同一帧随后切换绑定到 B 并执行 `TickPreset`，此时 B 的 Control 层还未重新命中，可能在控件上启动预设。对应位置是 [Draw3.HapticArbiter.inl](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:544) 和 [Draw3.HapticArbiter.inl](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:281)。

E2b approved — no。最小待处理项是换笔绑定时，在首次 TickPreset 前确保新绑定笔的可信悬停层已判定。
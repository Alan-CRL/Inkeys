r6 的两项代码问题均已关闭。路由前排队的范围和 `Begin` 重投的范围都保留旧 revision，无效悬停样本也不会再解除 hold。以下是只读核查结果，未重跑测试。

- **异笔 Leave 仍可提前解除 hold。** A 按住控件时，B 的 `WM_POINTERLEAVE` 可以清掉全局范围。仲裁器消费这个 Leave 时会无条件解除 A 的 hold。`ClearRange()` 会清空旧请求，因此单纯递增 revision 不会让旧请求通过。 [Draw3.WindowControl.cpp:3647](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.WindowControl.cpp:3647) · [Draw3.HapticArbiter.inl:544](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:544)
- **抬笔重入仍可沿用旧命中。** 若 W7l 的 Down 前样本命中控件，随后抬笔重入画布且没有新的可信样本，范围请求会解除 hold，但旧 `Control` 仍会屏蔽 B12。现有 W7l 的旧样本命中的是画布。 [Draw3.HapticArbiter.inl:251](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:251) · [Draw3.HapticTraceTests.inl:1741](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticTraceTests.inl:1741)
- **默认轨迹基线尚未同步。** 工作区的 W6e 仍保留第 2 步的 `sections=` 行，W7l 和 W8a 基线缺失。 [W6e.txt:11](/D:/Project/Inkeys/Repo/Inkeys/InkeysHeadlessTests/data/haptic-trace/W6e.txt:11) · [Draw3.HapticTraceTests.inl:1859](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticTraceTests.inl:1859)

E2b approved — no
r8 原问题已关闭。B8 在 `RefreshHoverLayer` 前解绑并清除 `canvasBound_`，所以旧绑定的过滤器不会拦住 B。W7o 覆盖了 B 同段命中控件、B12 只登记绑定的路径。 [Draw3.HapticArbiter.inl:232](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:232) · [Draw3.HapticTraceTests.inl:1764](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticTraceTests.inl:1764)

- **新阻塞**。A 在 Leave 前发布的控件样本，若到 Leave 段才首次读到，会越过序号门槛。此时 B8 已解绑，绑定过滤也不会挡住它。若 A 随后重入画布，且范围请求先于新可信样本到达，B12 会沿用 A 离开前的控件命中，误扣预设。这个结果可跨段影响重绑。 [Draw3.HapticArbiter.inl:544](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:544) · [Draw3.HapticArbiter.inl:558](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:558) · [Draw3.HapticArbiter.inl:385](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:385)

本轮为只读代码审查，未重跑测试。

E2b approved — no
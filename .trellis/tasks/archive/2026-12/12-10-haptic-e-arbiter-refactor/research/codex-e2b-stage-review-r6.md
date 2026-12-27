W7l 覆盖的 r5 路径已关闭。抬笔后以新 pointer ID、同一 cursor ID 悬停重入，hold 解除，B12 恢复。WC 在悬停 `ENTER` 时按 `POINTER_FLAG_INCONTACT` 取值，只有 `DOWN` 强制为 `true`。但 `UP` 不投递范围请求，普通 `UPDATE` 也不刷新，所以先前标为接触中的范围可以留到抬笔后。 [Draw3.WindowControl.cpp](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.WindowControl.cpp:3816)

- **旧范围请求会提前解除 hold。** `inContact` 是入队时的状态。先前悬停时入队的请求可以在同一支笔已按住 Claimed 控件后才被取出。W8a 也显示，`Begin` 重投旧范围后，r6 在抬笔前对早于 Down 的样本多做了一次命中。 [Draw3.HapticArbiter.inl:250](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:250) · [Draw3.HapticRequest.h:100](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticRequest.h:100)
- **可信通道从未收到样本时也会提前解除 hold。** 初始空邮箱可成功读出 `valid=false`，因此从未发布可信样本的设备上，刚建立的 Claimed hold 会在下一次 `ServiceFrame` 被清除，即使笔仍按着。 [Draw3.HapticArbiter.inl:550](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:550)

本次只读比对了现有轨迹。除新增 W7l 和上述 W8a 差异外，W6e 的空闲等待段计数也从 2 变为 1。未独立重跑。

E2b approved — no
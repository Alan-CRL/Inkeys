r2 的三条原问题已处理：提前收尾造成的重复 Stop 已消除，`Attach` 前后都复查 run，每次 Click 服务最多提取两批。第 2、3 项未发现新阻塞。有限积压排完后，标志会在下一次服务清除。持续补入时可以连续零等待，但每轮仍回到绘制主循环处理输入。

第 1 项的 Up／Cancel 理由成立，匹配 Begin 的理由有反例。笔 A 的 Click 尚在播放时关闭按钮震动，笔 B 的匹配 Down 便会重排范围并清掉 `ui_`。如果窗口线程在 B9 前收到 `WM_POINTERCAPTURECHANGED`，它会清掉重排请求。此时画布未绑定，B8 不会解绑，B9 也无请求可处理，已撤销的 Click 会继续播完。这是生产源码可达的时序，未做实机复现。 [窗口消息处理](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.WindowControl.cpp:3565) [B8／B9](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:202)

本次仅做只读复核，未重跑构建或测试。

E2a approved — no（`Draw3.HapticArbiter.inl:86` 匹配 Begin 清除归属后，硬撤销可能漏停）
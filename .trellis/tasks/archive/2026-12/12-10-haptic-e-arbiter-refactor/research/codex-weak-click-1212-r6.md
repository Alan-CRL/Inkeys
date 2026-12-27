重要 1 **基本修复，但 `sameBinding == false` 的保护期路径仍有残留风险**。

正常重绑路径先 `Detach()`，后端会在旧连续反馈已启动时执行 `StopFeedback()`，因此旧拖动配置不会留在设备上。换笔、换范围导致后端代际变化时，这条清理路径成立。

例外是保护期内，`OnCanvasContactBegin/End` 可将 `canvasBound_` 置为 `false` 而不 `Detach()`；随后 `ServiceShapeDrag` 清除 `shapeDragPlaying_`，因 `sameBinding` 为假而直接返回。此时没有结束处理保证停止旧连续配置，之后也不会由这次拖动重试停止。依据见 [Draw3.HapticArbiter.inl](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:415) 与 [Draw3.HapticFeedback.cpp](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticFeedback.cpp:494)。因此不能判定所有情形都 fixed；这个边界需进一步处理或实机确认。
> 作者裁定（r6 残留风险）：保护期只能由已消费的 Click 开启；拖动期间该笔的 Click 走 #15 先 Detach（S2 下有连续波形即 Stop）。#13 直播路径保留绑定时，保护到期 W6 的 Detach 会停掉残留配置，残留上界为 250 ms 且笔在空中不播连续波形，接受不改。

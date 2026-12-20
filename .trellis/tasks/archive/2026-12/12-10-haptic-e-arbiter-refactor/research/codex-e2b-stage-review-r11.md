**r10 第 1 项已关闭。** `TakePointer()` 只清 Leave 标志。每个触觉段都独立读取 Leave QPC，截点推进即作废去重键。若清除发生在本段读取之后，下一段仍能读到。[Draw3.HapticRequest.h:142](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticRequest.h:142) · [Draw3.HapticArbiter.inl:541](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:541)

**§15 仍有一个阻塞。** A 抬笔后仍保留 Claimed 沿用，B 当前绑定。A 在控件上重入时，Pointer 后端先发布可信样本，再入队范围请求。若本段在两者之间读到 A 的样本，旧绑定 B 会跳过命中，随后同段取到 A 的范围请求，又会把这个已晚于 Down 和 Leave 的样本标成过期，导致 B12 误发预设。A 保持同坐标时，下一可信样本虽推进序号和 QPC，却不会唤醒空闲绘制线程，误发的预设可持续到其他事件唤醒。[Draw3.WindowControl.cpp:3796](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.WindowControl.cpp:3796) · [Draw3.HapticArbiter.inl:563](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:563) · [Draw3.HapticArbiter.inl:598](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:598) · [Draw3.WindowControl.cpp:2727](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.WindowControl.cpp:2727)

**可接受的时序限制。** 本段读完 QPC 后才发生 Leave、范围请求先于可信样本，以及异笔样本被 Leave 或 `Begin` / `End` / `Reset` 推进的全局截点判旧，都可造成短暂的预设误判。下一有效样本被处理后，B24/B25 可纠正。B13、Click 保护和绑定判定独立于悬停命中，同笔有效绑定上的 B26 也直接按 Claimed 停止。

本轮仅做源码核查。构建成功、106 个场景通过及 W6e 的差异采用 Claude 的运行结果。

E2b approved — no（`Draw3.HapticArbiter.inl:598`、`Draw3.WindowControl.cpp:2727`）

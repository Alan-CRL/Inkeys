r1 的主要修复已落地，但仍有三处阻塞。只读复核了源码和关键基线，未修改文件，也未重跑构建或轨迹测试。W1c 已命中匹配 Up，S14 的基线锁住了播放与跳过顺序，W1e 的组合验证可以接受。

保护仍有效时，Begin／End 会直接返回。旧 run 的 `Take` 会保留新 run 的 Click，成功发布会产生控制唤醒，下一服务点会重读 run。这两处未发现反例。

- **重复停止。** 已撤销或到期的 Click 遇到匹配 Down，B8 先解绑，Down 重排的范围请求随后走 B9 再解绑。匹配普通 Up 则会在 B8 解绑后再执行 B3 Stop。后端的 `DetachPointer()` 本身会调用 Stop。 [Draw3.HapticArbiter.inl:83](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:83) [B3](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:99) [B9](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:224)
- **延后范围仍可跨 run 恢复。** 如果按钮 run 在 `Attach` 期间换代，返回后的复查只看画布代际和门禁，旧候选仍会登记绑定并发送 Tick。 [Draw3.HapticArbiter.inl:417](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:417)
- **重提取没有单轮上限。** 有限积压会排完，但并发发布者若持续补满邮箱，且每批服务都能腾出槽位，例如 Attach 持续失败，绘制线程就能一直留在本轮，推迟处理输入。 [Draw3.HapticArbiter.inl:440](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:440)

E2a approved — no
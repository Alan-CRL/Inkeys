r3 两项均已关闭。每段只读一次可信通道，实际命中至多一次。A 抬笔后，B 的同段样本可以在换绑时补判，W7j 覆盖了 B 在控件上扣住预设、回到画布后由 B25 恢复。

B8 没有同段复用旧快照的问题。`Detach` 先执行，随后 `RefreshHoverLayer` 清空快照再读通道。若本段已消费 Leave，刷新直接返回，本段没有样本可供补判。

- **新增阻塞。** A 尚未绑定且仍按住已认领的控件时，B 的可信悬停样本可以提前结束 A 的 route hold。若本段随后消费 A 的范围请求，B12 会因当前层归属 B 而给 A 发预设。W7j 在 B 悬停前已经让 A 抬笔，未覆盖此路径。[Draw3.HapticArbiter.inl:550](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:550) · [Draw3.HapticArbiter.inl:379](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:379)

本轮仅做静态审查，未重跑构建或轨迹测试。

E2b approved — no
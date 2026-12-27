r7 两项代码问题已关闭。W7n 覆盖异笔 Leave 后仍保留 A 的路由沿用，W7m 覆盖无新样本重入时丢弃旧命中。正常收到笔 Leave 后，旧范围会被清空，即使同一 pointer ID 回返也会新建代际。W6e、W7*、W8a 基线按约定待批准后冻结。本轮只读审查，未重跑测试。 [Draw3.HapticRequest.h:128](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticRequest.h:128) · [Draw3.HapticRequest.h:152](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticRequest.h:152)

- **仍有一处阻塞。** A Leave 后，B 在控件上的新可信样本和范围请求若赶在同一触觉段被处理，Leave 分支会把 B 的新样本标为过期。随后 B12 按 Unknown 发出本应扣住的预设。A 自己重入并已发布新样本时也有同样的问题。 [Draw3.HapticArbiter.inl:543](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:543)

E2b approved — no
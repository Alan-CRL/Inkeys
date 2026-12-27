r12 的 blocker 已关闭。两种顺序都能唤醒：

- **先发布样本，后请求补醒**：`RequestTrustedHoverWake` 在置位并经过 `seq_cst` 栅栏后复查到更高序号，抢回标志并立即 `RequestControlWake()`。
- **先请求补醒，后发布样本**：请求方保留标志，发布方在 `Publish → seq_cst 栅栏 → exchange(false)` 中看到标志并在解锁后唤醒。

当前实现对应 `Draw3.WindowControl.cpp:2692-2697`、`Draw3.WindowControl.cppm:295-301`，`hoverSeenSeq_` 也已在 `RefreshHoverLayer` 读取样本序号后传入。

仍存在的属于 §15 契约内竞态，分别是：

- 本段读取悬停样本后才发生 Leave，当前段可能暂时沿用旧判断。
- 范围请求先于新的可信悬停样本到达，可能短暂按 Unknown 预设，下一样本纠正。
- Leave、Begin、End、Reset 的全局截点可能暂时把另一支笔的样本判旧，静止笔需等下一有效样本修正。

这些只造成契约允许的暂时预设误判，不违反 §15。用户提供的构建结果和 107 个场景两轮一致通过，与本次静态核对相符。

E2b approved — yes
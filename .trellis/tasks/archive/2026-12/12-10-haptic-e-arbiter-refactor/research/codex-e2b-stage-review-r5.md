r4 的问题已由构造解决：其他笔的样本只更新悬停槽，`HoverOnControl` 对持有路由沿用的笔优先返回沿用状态，换绑补判也不会解除它。

仍有一个未关闭的边界：若持有沿用的笔离开，但既没有 `Leave`，也没有该笔后续的可信有效悬停样本，`routeHold_` 不会结束。无效样本分支只把悬停槽设为 `Unknown`，不会清除沿用；此后同 cursor 的控制状态仍由沿用结果决定。[Draw3.HapticArbiter.inl](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:545)

B26 与 `ApplyHoverLayer` 的交互未见新的冲突：B26 仍受绑定笔、范围代际、预设状态、笔划和保护期条件约束；悬停恢复也会等待没有笔接触。遗留点是沿用缺少离开时的清除条件。

E2b approved — no**
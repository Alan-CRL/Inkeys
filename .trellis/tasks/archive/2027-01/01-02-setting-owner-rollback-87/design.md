# 设计

- 把 `SetSettingOwnedByDrawpad` 里的 `setOwner`、`moveTo` 两个局部函数提取为一个成员函数，返回错误码；正常改挂、命令内部恢复与 `RestoreCommandSnapshot` 共用。逻辑不变。
- `RestoreCommandSnapshot` 对设置窗口改走它。目标置顶状态：原来有 owner 时取该 owner 当前的状态，没有 owner 时取快照里的 `WS_EX_TOPMOST`，与命令内部恢复的规则相同。其他窗口保持原样。
- 归属相同但置顶不同也要恢复；最终核对同时看归属与置顶。
- 不改恢复责任的持有与重试方式：换层顺序正确之后它能成功，就会自行释放。

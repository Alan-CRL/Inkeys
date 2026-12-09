# C：执行计划

前置：A 已完成并有基线；验收数字已与用户确认；本文与 `design.md` 已按基线修订。

## 步骤

1. 读 `VisualMotionTracker.cpp/.h` 全文、`scroll-follow-tracking.md`、A 的 `research/baseline.md`。按基线修订 `design.md` 的参数与目标值，交用户确认。
2. C1：先验判定、预测位移、小窗搜索；参考帧派生量缓存。跑全套对比。
3. C2：小格与四类证据、区域判定、固定掩码；替换成员图与区域函数。重点跑长微动 500 与 2048 帧、重复段落新页、动画孔洞。
4. C3：有先验时的接受条件。重点看错误提交数是否仍为 0。
5. C4：锚点模板、变异退役、冷却。
6. C5：输入比例；与 B 对齐采集端灰度；按 B 的差异数字决定 0.5 倍率。
7. 调试快照与调试窗口显示新增字段。
8. 把已通过的新场景纳入 `--no-window`。
9. 收尾：全量一次；更新 `scroll-follow-tracking.md`。

每个阶段结束都在本任务 `research/` 下留一份对比记录：同一输入下改动前后的正确更新数、错误提交数、最大误差、耗时。失败的迭代也保留，不覆盖。

## 验证命令

```
InkeysHeadlessTests.exe --visual-target-only
InkeysHeadlessTests.exe --visual-target-v2-only
InkeysHeadlessTests.exe --scroll-follow-debug-only
InkeysHeadlessTests.exe --visual-motion-tracker-only     （较慢，每阶段结束跑一次）
```

耗时用 A 留下的 /O2 独立构建脚本量。

## 审查要点

- 先验是否只缩小了搜索范围，而没有在任何地方替代图像证据。
- 无先验路径的条件是否与改动前完全一致。
- 拒绝时是否仍然不提交任何状态。
- 新增的放宽条件在周期内容、两个等价目标、无重叠新页上是否仍然拒绝。
- 阈值是否为了让某个场景通过而被单独调整。

## 回退点

每个阶段独立可回退。整体可把 `VisualMotionTracker.cpp/.h` 回到 `dffe05d7`。

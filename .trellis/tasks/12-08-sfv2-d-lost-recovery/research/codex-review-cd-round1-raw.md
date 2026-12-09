**有阻塞问题。** 先验小窗和重定位各有一条可能提交错误位移的路径，属于源码推导，尚无新实测复现。另有两处原生尺寸测试断言确定与 `Lost` 语义冲突。本次仅做只读审查。已有评测中，非循环正文的快滚返回用例均在返回后第 2 帧恢复。

## 问题

- **P0 · 疑点 · 先验可以把窗外竞争峰变成“唯一”。** [VisualMotionTracker.cpp:548](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/VisualMotionTracker.cpp:548)、[829](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/VisualMotionTracker.cpp:829)、[1842](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/VisualMotionTracker.cpp:1842)。例如预测 −4、半径 9、真实位移 −22，间距 18 像素的重复行可让 −4 成为窗内唯一强峰。若采样漏掉区别文字，块、身份格和由别名初始化的双向 LK 都可自洽，成功后直接提交。原搜索若同时看到两峰，则可拒绝。这是最可能在真实桌面错提的一处，表格和列表常有局部重复，短暂失配后外推又更长。建议让窗外竞争仍能否决提交。
- **P0 · 疑点 · 重定位两次测量可共享同一坐标偏差。** [VisualMotionTracker.cpp:1747](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/VisualMotionTracker.cpp:1747)、[1767](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/VisualMotionTracker.cpp:1767)。若首帧错接到相似卡片，`pending.total` 已带偏差；下一帧即使局部增量正确，对同一旧帧仍可能选中相同别名。两路相等就会提交，其他关键帧也没有机会提出冲突。建议加入能区分绝对位置的证据，候选来源给出冲突坐标时保持 `Lost`。
- **P1 · 确定 · 旧测试仍要求超时锁存。** [visual_motion_tracker_tests.cpp:322](/D:/Project/Inkeys/Repo/Inkeys-draw/InkeysHeadlessTests/visual_motion_tracker_tests.cpp:322)。三组原生尺寸负例在首次拒绝后超过一秒仍断言 `Paused`，下一帧也要求继续暂停。按源码应先进入 `Lost`，再以当前帧重新发现。建议更新两处断言，保留拒绝期间累计量和参考帧不变的检查。
- **P1 · 确定 · 关键帧筛选可反复跳过正确帧。** [VisualMotionTracker.cpp:1774](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/VisualMotionTracker.cpp:1774)。若滚动区偏侧，缩略图中央可全是相同的固定纹理。多张关键帧同分时，停在圈中第三名之后的正确位置可一直试不到。建议用目标区筛选，失败后轮换候选，维持每帧尝试上限。
- **P1 · 疑点 · 区域证据可越过裁剪边界。** [VisualMotionTracker.cpp:1113](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/VisualMotionTracker.cpp:1113)、[1169](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/VisualMotionTracker.cpp:1169)、[1486](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/VisualMotionTracker.cpp:1486)。跨边格可由滚动部分拉过相关阈值，再把格内动画的变化像素一并纳入。少于 8 个模板时，越界会进入后续裁剪窗，反复把被遮挡位置计为应见。这是最可能长期跟不上的一处。建议只纳入自身通过同位移验证的局部证据。
- **P1 · 确定 · 到期帧的黑屏检查被跳过。** [VisualMotionTracker.cpp:1804](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/VisualMotionTracker.cpp:1804)。近黑恰逢恢复到期时，本帧先返回 `Lost`。后续仍黑才会暂停。建议先完成严重故障检查。
- **P2 · 确定 · 调试记录与实际测量不一致。** [VisualMotionTracker.cpp:1537](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/VisualMotionTracker.cpp:1537)、[1731](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/VisualMotionTracker.cpp:1731)。跳过 LK 的点仍标成已计算。重定位确认用 `pending` 的点，却沿用最后可信帧的快照，结果统计也只合并耗时，成功时没有提交阶段标记。建议按实际测量源填写快照和统计。

## 逐项核对

1. **不满足。** 拒绝后仍外推，窗外竞争仍会消失。首次锁定和普通关键帧恢复记录的是跨间隔均速，作为下一帧速度偏弱；重定位清零 `lastInterval` 合理。
2. **不满足。** 成员图平移取并集会留下陈旧成员，还可认证新点。跳过的点不改 `anchor`，但平移量与实际提交增量可不同，误差可积到复验。距离上限用预测预检，可被实测跨过。失败回退未推进计数。
3. **不满足。** 积分图四角下标正确。细窄边框可漏过对齐的 8×8 检查，同底色及未归类的有纹理格可连通，`evidence` 越界风险见上。
4. **不满足。** 仅凭 `Blank()` 纳入的落点，失配不计应见或反证；同时具有成员资格则照常计。匹配成功可补足两个三块门槛，也会给周期别名加票。
5. **无法确认。** 条件自洽。低唯一性的正文遇到持续较慢、唯一的视差元素时，可能反复被单个模板否决，现有评测未覆盖。
6. **不满足。** 独立性不足。图像引用计数和轨迹所有权安全；`Lost` 期间圈不变，找不到来源则清空待确认并重找。恢复更新参考和累计量，清拒绝计数，保留旧关键帧及圈。已在 `Lost` 时黑屏和几何变化会暂停。每帧最多 3 次 `Measure`，合计至多 9 个候选精查。
7. **不满足。** 浅拷贝入圈后未见原地改写，张数上限 16。近邻原位替换可覆盖起点帧，满圈按槽位淘汰，无法保证按实际帧龄淘汰。
8. **满足。** 无先验时 `coarseSize` 等于缩放后矩阵尺寸，默认 `Economy` 仍走全点、实算成员图和补点。
9. **不满足。** 已改断言确实覆盖超时、发现重启和两帧恢复。严重故障锁存仍有黑屏旧用例，但原生尺寸漏改，也缺少从较早圈内帧恢复的断言。
10. **满足。** 最可能错提的是先验隐藏窗外竞争峰；最可能长期跟不上的是稀疏模板下裁剪范围越界。
**结论：A、B0、B 暂不建议通过。** 只读审查发现 8 项 P1、1 项 P2，涉及退出卡死、识别漏发、旧提案落地和直线误判。

1. **P1｜停止识别可能卡住退出。** 事实：`RequestStop` 在等待用的 mutex 外置位并通知，`Run` 看到停止标志后直接退出。影响：通知若落在谓词检查与进入等待之间，析构的 `join()` 可能一直等下去。已经接收但尚未取出的任务也收不到终态。修复：在同一 mutex 下置位，退出前为已接收任务交付 `Cancelled`。 [等待](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.ShapeRecognition.cpp:2202) · [停机](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.ShapeRecognition.cpp:2327)

2. **P1｜重置后可能跳过新一笔。** 事实：`Reset` 立即清掉调度器的在途编号，worker 仍处于 `busy`。新任务若此时投递，会被拒收，绘制线程随即 `Settle` 并推进游标。影响：例如关闭直线但保留形状纠正时，切换后的第一笔可能从未参与识别。修复：保留旧任务编号直到收到终态，再投递新任务。 [重置](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.ShapeRecognition.cpp:1885) · [拒收处理](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:33638)

3. **P1｜关闭开关后，旧提案仍可能落地。** 事实：普通落地和再识别都在补齐底图图块前执行最后一次版本检查，随后分别追加替换笔画或重建替换画面。影响：用户在补图期间关闭对应开关，旧提案仍可写入。修复：把最终快照复查放到补图之后、首次写入纠正结果之前。 [普通落地](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:30868) · [再识别落地](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:33516)

4. **P1｜停钟和建模失败没有进入采集边界。** 事实：采集段号只在断触续接时推进。停钟恢复会改变 `modelTimeOffset`，常规 `Update` 失败也未标记运动块不完整。影响：恢复前后的同段样本可能跨停顿计入 `bell` 和转向积分，漏掉建模输出的笔也能继续拉直。修复：记录停钟、恢复和失败边界，按段积分，并让缺失输出的记录失去拉直资格。 [采集段号](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:26948) · [恢复时钟](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.StrokeGeometry.cpp:3443) · [失败分支](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:27874)

5. **P1｜停住再抬笔可能被判为出锋。** 事实：末次 `Up` 与上一点近乎同位时，`V_lift` 把窗口终点退到上一点，连同这段停留时间一起丢掉。影响：窗口可能只剩停住前的高速运动，触发 `Flick`。修复：以真实抬笔时刻限定窗口，保留正常间隔内的静止时间，缺测时走同源 Modeler 降级。 [抬笔速度](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/LineRecognition.cpp:420)

6. **P1｜已识别的端点抖动仍可否决整笔。** 事实：端点修正后的 `trimHead`、`trimTail` 只用于回退统计，`maxDeviation` 和折角仍遍历全笔。影响：已被认定可剔除的小钩若保留在存储几何中，仍可能触发 `Corner`。修复：用同一有效区间计算偏离、折角及端部小钩。 [裁剪范围](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/LineRecognition.cpp:463) · [折角](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/LineRecognition.cpp:686)

7. **P1｜末端修正证据会放过应否决的折角。** 事实：只要 `correction > 0`，代码就取消速度谷处的较低折角门槛，且没有要求修正证据与折点同位置。影响：桌面笔在速度谷处的 15° 折角可因另一处末端修正，从按 12° 否决变成按 20° 放行。修复：独立执行 §3.6 的折角硬否决，把 `I` 的作用保留在弯曲分区和容差。 [折角门槛](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/LineRecognition.cpp:715)

8. **P1｜逐笔识别存在二次复杂度。** 事实：`SignificantPeaks` 在等速平台上会隔点留峰，再反复从头扫描、求谷并删除峰。影响：16,384 个样本的上限仍允许数千万次比较，合并期间也不检查取消，后续任务会被单个在途任务阻塞。修复：把平台压成单峰，用线性扫描合并相邻峰谷，并在长循环中检查取消。 [峰谷处理](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/LineRecognition.cpp:129) · [样本上限](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.InkPrediction.cppm:543)

9. **P2｜格式 7 回放可对损坏字段执行未定义转换。** 事实：`strtod` 的结果直接转为 `uint8_t`，只检查元组长度。影响：例如日志阶段值为 `256` 时，块行数仍可通过校验，转换本身已是未定义行为。修复：先检查有限性、整数性及字段范围，再转换，无效时跳过该块。 [回放解析](D:/Project/Inkeys/Repo/Inkeys-draw/InkeysHeadlessTests/draw3_shape_recognition_tests.cpp:3045)

已核对所给 diff 与当前工作树，范围内 18 个 C++ 源文件均为 UTF-8 BOM + CRLF。以上影响基于静态代码推导。未构建、运行程序或测试，也未修改文件。
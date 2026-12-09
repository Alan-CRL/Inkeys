**有一项验收阻塞。** V2 入口与回放参数混用时可能产生输出，违反严格单参数约定。场景几何和位移标准答案通过核查。本次只读，未修改、构建或运行程序。

### 确定的问题

- **阻塞 · 命令行。** `--visual-motion-replay --visual-target-v2-only` 会先进入回放，把 V2 参数当作文件名。文件不存在时会向 stderr 写 `REPLAY_INVALID`。建议在回放分发前校验这类混用参数。 [animation_tests.cpp:1766](/D:/Project/Inkeys/Repo/Inkeys-draw/InkeysHeadlessTests/animation_tests.cpp:1766) · [visual_motion_replay.cpp:381](/D:/Project/Inkeys/Repo/Inkeys-draw/InkeysHeadlessTests/visual_motion_replay.cpp:381)
- **中 · 成绩解读。** 白文档 60 Hz 可因连续拒绝 24 帧在约 0.4 秒暂停。视频与固定元素的支持面积比实际为 0.32–0.65，且两个 60 Hz 结果的 `max_held=3`。惯性滑动在 960×540 仅 179/200 帧正确，未达标。建议按尺寸和帧率改写结论。 [baseline.md:66](/D:/Project/Inkeys/Repo/Inkeys-draw/.trellis/tasks/12-08-sfv2-a-eval-baseline/research/baseline.md:66)
- **中 · 错误提交解读。** 中速第 59 帧期望 −261，接受值 −375.925，跳变后绝对误差约 115 像素。旧 28 例也有十视口往返。建议修正“出错前后均在 0.03 像素内”，并将每段 6 帧限定为旧速度矩阵。 [baseline.md:69](/D:/Project/Inkeys/Repo/Inkeys-draw/.trellis/tasks/12-08-sfv2-a-eval-baseline/research/baseline.md:69) · [speed100_detail.log:58](/D:/Project/Inkeys/Repo/Inkeys-draw/.trellis/tasks/12-08-sfv2-a-eval-baseline/research/logs/speed100_detail.log:58)
- **中 · 耗时解读。** 放大组随内容视频的光流、拟合、补点均值合计 57.64 ms。阶段均值与整帧中位数也无法直接推导耗时占比，整帧计时包含调试快照。建议修正 20 ms 概括，标明快照开销，并用同口径均值算占比。 [baseline.md:114](/D:/Project/Inkeys/Repo/Inkeys-draw/.trellis/tasks/12-08-sfv2-a-eval-baseline/research/baseline.md:114) · [visual_target_tests.cpp:372](/D:/Project/Inkeys/Repo/Inkeys-draw/InkeysHeadlessTests/visual_target_tests.cpp:372)

### 疑点（需实测）

- **低 · 匹配原因。** 115 像素与五行间距吻合。快滚的错误是否由循环句子触发、小尺寸字高是否导致错配，现有日志不足以确认。建议用候选匹配明细或对照场景验证。 [baseline.md:68](/D:/Project/Inkeys/Repo/Inkeys-draw/.trellis/tasks/12-08-sfv2-a-eval-baseline/research/baseline.md:68)

### 逐项核对

1. **满足**。画面与期望位移都由预设相机位置生成。
2. **满足**。白文档每帧有文字，固定视频按屏幕坐标覆盖，随内容视频在全程可见，固定区域与吸顶条和侧栏吻合。快滚相邻帧及起跳点均无重叠，`mark` 指向首个返回帧，最深采样行 11362。各场景均未越界，60 Hz 时间戳、步长与取整符合实现。
3. **满足**。误差、正确与错误帧、连续未更新、暂停及返回统计符合定义。支持范围坐标换算正确，拒绝数与日志一致，各阶段取均值。
4. **满足**。七个原函数未改，`--no-window` 不调用 V2。
5. **不满足**。两种视觉入口前缀互不匹配，回放混参存在上述例外。
6. **不满足**。解读有上述偏差。中速、快速和行线场景的错误提交均为 Tracker 的实际输出，标准答案正确。
7. **满足**。两文件均保留 CRLF，`visual_target_tests.cpp` 无 BOM，`animation_tests.cpp` 有 UTF-8 BOM。
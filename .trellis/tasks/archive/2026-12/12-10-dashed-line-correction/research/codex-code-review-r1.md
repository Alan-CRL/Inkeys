发现 4 项阻塞、2 项重要问题和 1 项测试覆盖建议。以下结论均来自静态审查。未修改文件、编译或运行测试。

## 阻塞

1. **到期虚线可能一直不落地｜静态确认**  
   识别服务在截止前检查一次，绘制线程随后在截止后才走到空闲等待。此时 `heldDashedWaitMilliseconds` 返回 `-1`，和没有暂扣提案同义。关闭画布调试且没有其他定时唤醒时，线程进入无限等待，虚线会一直保留原稿，直到下一次输入。建议区分「无计时」和「已到期」，在具备释放条件时于睡前重新检查。 [Draw3.DrawingController.cpp:33505](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:33505) · [空闲等待:36289](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:36289)

2. **前两节可能先被合成实线，第三节无法组成虚线｜静态确认**  
   桌面笔档画三节同样式、各 70 DIP 的直线，笔宽 3 DIP，间隙各 10 DIP，逐笔运动合格，节间均小于 1 秒。若第二节的结果在第三节落笔前落地，前两节会先合成实线组。第三节到来时，虚线候选无法取该组的原稿，于是整条线失去虚线候选资格。建议对符合虚线节长和间隙条件的两笔实线候选暂缓落地，到下一笔结果或截止时再仲裁。 [Draw3.ShapeRecognition.cpp:1994](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.ShapeRecognition.cpp:1994) · [原始多笔仲裁:2020](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.ShapeRecognition.cpp:2020)

3. **延伸从组代表项起步时漏掉相邻拼接｜静态确认**  
   历史依次为相邻直线 P、隐藏原稿、已纠正直线 Q、Q 的新延伸笔。提案的首项是 Q 的代表项，`previousVisibleIndex` 指向 Q 的最后一条隐藏原稿。拼接只查这一项，找不到实际位于 Q 前方的 P。建议从首段最早的原稿向前沿历史链找第一个活动且可见的项，再检查它是否为直线。 [Draw3.DrawingController.cpp:33475](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:33475) · [Draw3.InkHistory.cpp:1108](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.InkHistory.cpp:1108)

4. **首尾重合的折返笔能被当成延伸｜静态确认**  
   原线沿 X 轴覆盖 `0→300`，新笔沿同轴画 `310→350→310`。弦长为零，折返和方向检查均跳过，但投影区间仍是 `[310,350]`，满足间隙和新增长度要求，最终被吞并。建议当弦长过短而路径跨度显著时，沿整体轴检查折返，或直接拒绝该笔。 [LineRecognition.cpp:1006](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/LineRecognition.cpp:1006) · [投影区间:1299](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/LineRecognition.cpp:1299)

## 重要

1. **重采样可能漏掉超出容差的原始点｜静态确认**  
   桌面笔档，水平原线 `0→300`，新笔走 `(305,0)→(354,0)→(354,61)→(354,0)→(5305,0)`。原始尖峰偏离 61 DIP，超过 60 DIP 的容差上限，但 256 点弧长采样的最近两点偏离均不足 52 DIP，延伸会通过。虚线整体共线检查也只看重采样点。建议用原始点算最大偏离，拟合和平均偏离可继续使用重采样。 [LineRecognition.cpp:1177](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/LineRecognition.cpp:1177) · [多笔偏离:1381](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/LineRecognition.cpp:1381)

2. **暂扣从提交算起，晚于最后一节实际抬笔｜静态确认**  
   最后一节走断触续接到期时，绘制线程先等 80 ms 的续接窗口，再提交并开始计时。无后续输入时，释放最早约在真实抬笔后 1.08 秒。任务设计与本次给出的抬笔口径有差异。按本次要求，建议以最后一次真实 `Up` 的 QPC 定截止时刻，继续保留续接和待处理记录检查。 [Draw3.DrawingController.cpp:33670](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:33670) · [续接截止:28197](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:28197)

## 建议

- **两处测试覆盖与描述不符｜静态确认**  
  「已落地虚线后的停顿」把三节中的前两节标为已落地组，且所有间隔都超时，因此无法单独检验组后首个间隔的豁免。另一个任务级用例已覆盖合法续画。建议纯函数用例改成前三节正常、只在第四节前留长停顿。拼接正例覆盖了四种端点配对中的三种，补上「新线终点接旧线起点」。 [draw3_shape_recognition_tests.cpp:3196](/D:/Project/Inkeys/Repo/Inkeys-draw/InkeysHeadlessTests/draw3_shape_recognition_tests.cpp:3196) · [拼接用例:3306](/D:/Project/Inkeys/Repo/Inkeys-draw/InkeysHeadlessTests/draw3_shape_recognition_tests.cpp:3306)

其余路径未发现明确问题。`after_dashed` 的结算和回退能在落地失败后重识别后续笔，成功时从首条恢复笔按新版本继续。两条落地路径均记录最终几何，重试从原始端点重算。虚线组排除、同样式组首约束、段计数、停留任务和原单笔判定分支也已核对。
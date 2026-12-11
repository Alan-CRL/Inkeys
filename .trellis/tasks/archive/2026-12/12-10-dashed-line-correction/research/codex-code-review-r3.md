第三轮只读复核。上轮 3 项阻塞均部分修复。以下判断为**静态确认**，运行未验证。未构建、未运行测试、未修改文件。

## 阻塞

1. **截止前入队的 Down｜部分修复。** 已在检查时排队的 Down 会拦住超时释放，但代码先查队列、再读时钟。若查到空队列后，第四节在截止前入队，而读钟时已到期，前三节仍会转为待落地，并挡住第四节的识别任务。建议先确认到期，再复查输入并决定是否转移。 [Draw3.DrawingController.cpp:34149](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:34149)
2. **`DashLike` 拦住实线｜部分修复。** 超长节和节间超时已放行。三笔各 70 DIP、间隙 10 和 0 DIP 时，虚线因相接被拒，整组三笔仍被 `DashLike` 拒绝，后缀可能只合并末两笔。建议只保留仍可续成虚线的候选，同时保留已接受的两短笔不合并行为。 [LineRecognition.cpp:1327](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/LineRecognition.cpp:1327)
3. **拼接后续画｜部分修复。** 纯横移已覆盖。若拼接沿轴把末端外移 20 DIP，沿可见末端留 10 DIP 补画，投影仍从原稿末端量出 30 DIP。其余间隙为 10 DIP 时，桌面笔档会判间隙不均。旋转拼接也会缩短旧节的投影间隙。建议保留已通过验证的组内几何，用落地端点检查新旧接缝。再识别组的原稿跨两端时，投影不会截断原稿，但也不会对齐两端。同端点会跳过投影并沿用原稿，无除零。 [Draw3.ShapeRecognition.cpp:1985](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.ShapeRecognition.cpp:1985) · [LineRecognition.cpp:1185](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/LineRecognition.cpp:1185)

## 重要

- **截断后的抬笔时间｜部分修复。** 暂扣回退到入库时间，避免误用续接前的 Up，但续接到期后才入库会推迟计时。`FillLinePiece` 仍用截断数组的末样本算节间隔，紧接着画也可能被判超时。建议独立记录最终真实 Up，供两处共用。 [Draw3.ShapeRecognition.cpp:1797](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.ShapeRecognition.cpp:1797) · [尾节计时:2130](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.ShapeRecognition.cpp:2130)
- **横弯误报折返、短补笔贡献下限｜已修复。** 前者改查轴向回退，后者使用锚点专用噪声下限。代表项跳过隐藏原稿、用原始点检查最大偏离，也维持已修复。 [折返:1306](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/LineRecognition.cpp:1306) · [贡献:1409](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/LineRecognition.cpp:1409) · [前驱:33478](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:33478) · [偏离:1177](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/LineRecognition.cpp:1177)
- **空闲积压｜未发现常规路径会永久挡住落地。** 悬停不建立接触，手掌观察到期退役，激光余迹和形状分步预览可在接触退役后继续存在。`HasPendingWork()` 查询的是待消费队列和通知。真实接触一直按住仍会等待，原提交检查同样会挡住。 [接触退役:34530](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:34530) · [手掌观察:36393](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:36393) · [队列:1429](/D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.ContactInput.cpp:1429)

## 建议

- **上轮测试建议｜部分补齐。** 已有长第三笔、短补笔、横弯和纯横移续画断言。补测截止前入队交错，以及拼接改变可见端点后的续画。 [draw3_shape_recognition_tests.cpp:3275](/D:/Project/Inkeys/Repo/Inkeys-draw/InkeysHeadlessTests/draw3_shape_recognition_tests.cpp:3275) · [纯横移:3444](/D:/Project/Inkeys/Repo/Inkeys-draw/InkeysHeadlessTests/draw3_shape_recognition_tests.cpp:3444)
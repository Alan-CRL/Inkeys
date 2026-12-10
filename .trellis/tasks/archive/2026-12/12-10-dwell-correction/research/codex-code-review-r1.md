**阻断合入。停留纠正可以显示预览并清掉手绘笔迹，但抬笔入库必定失败，整笔会消失。** 本次仅做静态审查，未构建、运行应用或测试，也未修改文件。

## 已由代码确认

### Blocker

1. **A/B · 任意停留纠正成功后，抬笔都会丢笔。** 转换保留原来的 `Pen` 或 `HardPen` 工具。提交从该工具取得 `StoredInkType::Pen`，再用空点列和形状对象构造 `InkStroke`。`InkStroke::IsValid()` 会拒绝它，提交尚未走到 `AppendShape` 就失败。画一条线，等停留预览出现后抬笔，即可触发。建议在通用形状提交分支直接用 `ShapeObject::style` 生成 `StoredInkType::Shape`，覆盖直线、抓点和定住三条路径。 [提交样式](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:6500) · [文档校验](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.InkDocument.cpp:147)

### Important

2. **A · 已到达的抬笔或移开事件会输给识别结果。** 一帧先处理停留结果，再消费接触快照。如果结果与 Up 同帧到达，代码会先转换，再因 `shape.active` 跳过原本的断触续接。若同帧到达的是超出停留范围的 Move，转换还会关闭检测器，使该 Move 无法推进 epoch。待处理的手掌面积更新也可能被抢先锁定。建议在消费终态、移动和手掌仲裁后再应用结果，并在换入前复查接触序号和准入状态。 [结果处理](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:35684) · [输入消费](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:36189) · [续接条件](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:27931)

3. **B · 抬笔点恰好等于上一帧预测点时，会提交较早的真实位置。** 例如矩形角上一帧真实位置是 X=100，预测位置是 X=110，真实 Up 落在 X=110。`primitive.end` 已等于 110，提前返回会跳过真实 `EditSession::Preview`。`FinalizeRuntimeShape` 的端点检查通过，但 `Commit()` 仍使用 X=100 的候选。建议分开记录真实编辑端点和显示端点，并在提交前用真实 Up 更新编辑会话。 [端点更新](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:6194) · [最终提交](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:6402)

4. **C · 从圆的左侧向外拖会缩小圆。** 识别生成的半径控制点在圆心右侧。`EditShape` 把指针位移加到这个控制点上，而停留映射只缩放位移。笔停在圆周最左侧时，向左外拖会把右侧控制点拉向圆心。建议先把笔下的径向方向旋转到控制点方向，再应用半径比例，或直接以笔尖到圆心的距离更新半径。 [抓取映射](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:6125) · [编辑语义](D:/Project/Inkeys/Repo/Inkeys-draw/inkStrokeModelerTest/draw3/shape_interaction.inl:248)

5. **A/D · 断触续接会把上一段的停留时间带进新接触。** 例如停住约 0.95 秒后短暂断触，在允许的时限内续接并保持不动。续接更新了句柄和 Down 快照，却保留原停留窗口，新接触可以几乎立即触发。若旧窗口已经触发，它也可能仍处于锁存状态。建议续接时保留整笔路径长度，以新 Down 重建停留窗口并推进 epoch。 [初次初始化](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:6091) · [续接接管](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:27189)

6. **D · 关闭两项抬笔识别会改变停留拉直的判断。** 停留任务只从抬笔识别窗口读取书写上下文，而两项抬笔识别均关闭时，普通笔迹在进入该窗口前就被跳过。相同的一组连续笔迹，紧邻前笔的长笔画可能在开着抬笔识别时因 `Writing` 被拒绝，在两项关闭时却被拉直。建议让停留纠正独立保留有限的近期书写记录，并按页面和场景失效。 [记录入口](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:33503) · [停留上下文](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DwellCorrection.inl:79) · [书写判定](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/LineRecognition.cpp:396)

### Minor

7. **A · 帧间移出再返回会被当成持续停留。** 高报点率下，笔尖可以在两次绘制帧之间移出阈值再返回。检测器只接收最新接触快照，中间的越界点无法打断停留。建议给停留检测提供有界的有序位置流，或在输入侧保留越界信息。 [快照读取](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.ContactInput.cpp:1043) · [检测入口](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:27848)

8. **E · 只有 Down 和一次 Move 时，停留直线会被样本数门槛拒绝。** 一次长 Move 后设备完全停止报点，即使建模点列满足几何要求，停留模式仍因物理样本少于三个而返回 `MotionIncomplete`。建议在停留模式只要求起点修正实际需要的样本，保留抬笔模式的三样本门槛。 [样本数检查](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/LineRecognition.cpp:266)

## 待实机确认

- **Minor · F · 快速抬笔可能截断停留 Click。** 停留 Click 发出后，60 ms 门槛只限制常规连续反馈恢复。若紧接着收到 Up，终态仍会调用设备的 `StopFeedback()`。调用顺序已确认，能否感到截断取决于设备。建议同一绑定普通 Up 时保留已发送的 Click，取消或离开感应范围时继续立即停止。 [Click 发送](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:33485) · [Up 停止](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:27920)

## A–G 核对结果

- **A** 已检查，有发现。也核对了共享层重建、多接触、取消和场景切换路径。
- **B** 已检查，有发现。画布与目标坐标的偏移往返一致。
- **C** 已检查，发现圆的拖动方向问题。矩形、顶点及约束三角形、正多边形和椭圆映射未发现额外问题。
- **D** 已检查，有发现。任务单飞、共享记录寿命、停止与析构汇合、单笔候选约束未发现额外问题。
- **E** 已检查，有发现。未发现缺少 Up 时的空指针解引用或空 `max_element`。`dwell=false` 的判定分支静态等价，未做回放验证。
- **F** 已检查，发现一项待实机确认的问题。两个抬笔落地点均在成功后调用反馈，并检查当前画布笔身份。
- **G** 已检查，未发现问题。默认值、设置下发、生成键和 20 个语言文件均已核对。
**第 2 轮结论：1、2、3、4、6 已修复，5 部分修复。** 另发现两处行为回归：撤销的笔画仍可能影响停留拉直，画布空闲时可能延迟回收已结束的识别任务。本轮仅做了静态审查，未构建、运行程序或测试，也未修改文件。

### 首轮修复判定

1. **已修复。** Pen / HardPen 转出的通用形状以 `StoredInkType::Shape` 通过中间校验，再由 `AppendShape` 按对象的颜色和透明度入库。普通 Shape 工具绕过新增分支，现有生产路径中也没有其他非 Shape 工具创建通用形状。[提交分支](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:6513) · [形状入库](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.InkDocument.cpp:218)
2. **已修复。** 本帧收到的 Up、越界 Move 和手掌中断先处理，结果再按终态和 epoch 校验。正常活动帧会经过服务调用，空闲分支要求 `active.empty()`。形状相关的静止模型推进、活动层重建和端点更新都在转换之后，静止推进也已跳过活动形状。[空闲条件](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:36001) · [处理顺序](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:36302) · [模型推进](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:36340) · [活动层重建](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:36524)
3. **已修复。** 真实 Up 即使恰好等于上一帧的预测点，只要真实端点变了，实际 `EditSession` 仍会推进。最终提交取该会话的结果。[端点更新](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:6204) · [提交](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:6419)
4. **已修复。** 矩阵符号与 `Apply` 的乘法顺序一致。圆左侧向外拖时，位移会旋转到右侧半径控制点的向外方向，半径随之增大。[矩阵应用](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:4270) · [圆的映射](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:6137)
5. **部分修复。** `Restart()` 保留路径长度并使旧窗口和结果失效，但生产代码没有把续接 Down 喂给检测器。设备续接后若静止且不再发 Move，等多久都不会触发。新增测试在 `Restart()` 后手动调用了 `Observe()`，因此漏掉这条路径。[续接 Down](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:27209) · [采样条件](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:27868) · [测试](D:/Project/Inkeys/Repo/Inkeys-draw/InkeysHeadlessTests/draw3_shape_recognition_tests.cpp:2982)
6. **已修复。** 两个抬笔开关关闭时仍会收集停留上下文，且不向抬笔调度器送记录。队列和任务共享不可变记录，入队不会再深拷贝。不过，仅开停留也会在抬笔帧复制整套点列和运动样本，前文实际只用边界、平均笔宽和起止时间。这个同步开销已确认，是否造成可见卡顿未经测量。[记录构建](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:33525) · [队列写入](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:33601) · [上下文读取](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.ShapeRecognition.cpp:1728)

### 新发现

- **中等｜撤销后的笔画还能阻止拉直。** 同页撤销短笔画后，快速再写一笔并在附近画线停留，已撤销笔画仍可能参与 `Writing` 判定。新队列只检查页和场景代次。原调度器在下一笔入队时遇到内容戳断点会重开窗口。建议在读取上下文时剔除已失效的历史项。[新过滤](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DwellCorrection.inl:79) · [原窗口边界](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.ShapeRecognition.cpp:1964) · [书写拒绝](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/LineRecognition.cpp:399)
- **轻微｜最后一笔抬起后，结果可能滞留到下一次输入。** 回调发出的控制唤醒可被空闲分支消费，但下一轮的空闲判断只看抬笔 worker 的就绪标志，可能再次休眠，跳过 `TakeResult()`。仍按着的笔不受这条空闲路径影响。建议把 `dwellWake.ready` 纳入空闲和等待前的复查。[回调](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:24380) · [空闲判断](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:36055) · [等待前复查](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:36153)

### 已知限制

- **7：接受本轮保留。** 帧间短暂越界仍可能被合并掉并误触发，因此 R5 的保证只覆盖实际消费到的样本。[快照读取](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:27841)
- **8：接受保留。** Down 加一次 Move 会被三样本门槛拒绝。两个点不足以判断中间轨迹是否弯曲。[样本门槛](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/CV/LineRecognition.cpp:269)
- **F：接受保留，仍需实机确认。** 60 ms 只延迟连续反馈恢复，Up 仍会调用设备的停止接口。Click 是否听感或触感上被截短取决于设备。[反馈恢复](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:35479) · [Up 停止](D:/Project/Inkeys/Repo/Inkeys-draw/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:27940)
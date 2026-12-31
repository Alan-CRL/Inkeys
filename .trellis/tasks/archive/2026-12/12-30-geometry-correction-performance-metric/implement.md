# 实施计划

## 1. 现状与接口核对
- [ ] 定位设备性能账本、日桶、签名记录和报告构造的完整调用链。
- [ ] 定位画笔、激光、形状拖动、形状识别和停留识别的完成事件，确认每类样本只提交一次。
- [ ] 定位抬笔纠正成功提交的最终时间点，确认可计算端到端延迟。

## 2. 性能模型与账本
- [ ] 在 `DevicePerformanceModel` 中加入工具样本计数、几何延迟和识别计算的累计字段与固定基准常量。
- [ ] 扩展日桶、签名记录、合并、序列化和反序列化，保持旧数据可读。
- [ ] 在 `BuildReport` 中应用各工具门槛和几何两项门槛，保持既有周期与自动平均。
- [ ] 为模型增加纯逻辑测试，覆盖门槛、平均、基准换算和超出基准行为。

## 3. Draw3 数据接入
- [ ] 在工具或手势完成路径登记有效样本，使用画笔 40、荧光笔 5、橡皮 5、激光笔 3、形状拖动和画布平移 2、形状识别 2、粒子效果 2 等门槛对应的类型。
- [ ] 在抬笔直线和图形纠正成功完成路径登记端到端延迟。
- [ ] 在抬笔和停留识别计算完成路径登记计算时间，排除取消、失败和缺少时间的样本。
- [ ] 确认同一识别不会被同步路径和后台路径重复登记。

## 4. 性能页
- [ ] 扩展 `PerformanceDashboardInput` 或报告引用，绘制“几何纠正”两段进度条。
- [ ] 按现有动画、颜色、无数据和布局机制接入，保持已有文案资源不变。
- [ ] 将各项维度的显示可用性从“有帧即可”改为“达到对应笔或手势门槛后可用”，保留 low sample 视觉提示。
- [ ] 增加预览数据或离屏测试覆盖几何条的布局、精度和超基准填充。

## 5. 验证
- [ ] 运行相关模型与性能页单元测试。
- [ ] 按仓库规则使用 `InkeysRepo.sln` 的 `Debug | ARM64` 构建验证依赖关系。
- [ ] 运行不打开 GUI 的 headless 测试，检查旧性能报告读取和新字段清除。
- [ ] 检查 `git diff --check` 和最小化 diff。

## 风险文件与回滚点

- `Inkeys/Inkeys/Drawing/Draw3/Draw3.DevicePerformanceModel.h`
- `Inkeys/Inkeys/Drawing/Draw3/Draw3.DevicePerformanceLedger.*`
- `Inkeys/Inkeys/Drawing/Draw3/Draw3.ShapeRecognition.*`
- `Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.*`
- `Inkeys/Inkeys/UI/Setting/Setting.PerformanceDashboard.*`

先完成模型纯逻辑和旧数据兼容，再接入识别完成事件。每个阶段保持可编译，若识别完成时间无法准确取得，回滚数据接入而保留已经验证的样本门槛模型。




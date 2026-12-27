# Inkeys3 直线意图识别与拉直：早期研究备忘录

- 日期：2026-12-09
- 目标分支：`feature/recognition`
- 源码核查基线：[`2572d6334e9b93921afc71f92c16d788f88c598b`](https://github.com/Alan-CRL/Inkeys/commit/2572d6334e9b93921afc71f92c16d788f88c598b)
- 历史参考：`inkeys2-final`
- 状态：早期研究（Research / Pre-design），不是最终技术设计、实施任务清单或验收规范。

> 本文供后续实现 Agent 理解开发者的原始需求、现有实现与研究方向。具体接口、阈值、特征组合、模块组织、性能预算和提交方式应以实现时的最新源码、仓库规范及真实笔迹实验为准。本文没有修改仓库，也未实际编译或运行候选识别算法。

## 1. 背景与开发者的核心需求

Inkeys2 已有开发者自主设计的直线识别算法，通过首尾连线、长度相关容差、往复运动限制及波动次数检测实现自动拉直。开发者此前在申请文书中还描述了通过梯形法则衡量笔迹与首尾连线之间偏离面积的思路，但该项尚未进入所检查的 Inkeys2 实现。Inkeys3 不应简单地以 PCA 拟合替换既有思想，而应继承端点约束与实际教学场景导向的识别设计。

### 1.1 明确的产品意图

1. **识别与重建分离。** 识别器要判断用户是否意图绘制直线，而不是仅仅判断哪一条数学直线最接近采样点。
2. **首尾端点优先保留。** 用户可能有意识地连接已有图形的两个顶点、坐标系中的两个点，或屏幕上的两个特定位置。最终线段默认连接真实落笔和抬笔位置，不应直接使用 PCA 或 Huber 拟合的投影极值替换端点。若末端存在明确且局部的抬笔抖动、整体直线意图充分，可在严格限制下轻微修正；已有端点吸附应作为独立策略考虑。
3. **不同设备和不同长度的容错。** Inkeys2 时代开发者曾将鼠标视为普通 PC 场景、触摸视为大屏场景。新版应继续考虑这种使用差异，并利用 Draw3 现有输入来源及可信物理尺寸体系，而非简单根据设备像素设置固定误差。长线段自然弯曲容差需要体现真实手绘行为，不应机械地收紧。
4. **区分有意曲线与非意图弯曲。** 排除明确的圆弧、折线、波浪线、往复笔迹等；但不能因为存在轻微弯曲就拒绝正常长直线。尤其是大屏手指绘制长直线时，人体关节运动、视觉反馈、临近目标后的方向修正都可能形成明显弧度。
5. **运动过程是重要证据。** 用户事先知道目标点时，可能先大致朝目标移动，随后发现偏离过大，减速、转向并修正到目标；没有明确终点的自由绘制可能呈现随机抖动或自然弯曲。沿既有高曲率或浅圆弧描边时，用户关注的是整个路径，不仅是终点。希望利用速度、加速度、方向与时间过程，辅助区分这些意图。
6. **减少误拉直优先。** 当直线与其他意图难以区分时，自动拉直宜保守，保留原墨迹。对于非常相似甚至完全相同的时空轨迹，不存在保证正确恢复主观意图的算法。
7. **利用现有基础设施。** Draw3 已通过 Google Ink Stroke Modeler 获得运动学状态，CV 模块已集成 OpenCV。优先复用这些能力，不要重新制造一套独立的建模、滤波或数学依赖体系。

### 1.2 需要覆盖的代表性场景

| 场景 | 理想行为 |
|---|---|
| 正常直线、水平/垂直/斜向直线 | 拉直，保留真实端点 |
| 有明确终点的长线，中途偏离，末段修正 | 在足够意图证据下拉直 |
| 自由手绘长线，随机抖动或轻度自然弧度 | 合理容错 |
| 有意描绘/描边圆弧（含浅弧） | 避免误拉直 |
| 小角度折线、圆角折线、末端小钩 | 检测局部结构，避免误拉直；区分抬笔抖动 |
| 低振幅但多周期波浪线 | 不拉直 |
| 近乎共线的往返涂画、过冲后回退 | 不拉直，允许少量设备噪声 |
| 轻微落笔或抬笔异常 | 仅在充分证据下进行小幅端点修正 |
| 多笔构成的矩形或其他闭合图形 | 直线修正不得破坏后续闭合图形识别和撤销语义 |

## 2. Inkeys2 历史实现及值得继承的内容

源码：[`IdtDraw.cpp` L249–341](https://github.com/Alan-CRL/Inkeys/blob/inkeys2-final/%E6%99%BA%E7%BB%98%E6%95%99/IdtDraw.cpp#L249-L341)、[`IdtDrawpad.cpp` L642–663](https://github.com/Alan-CRL/Inkeys/blob/inkeys2-final/%E6%99%BA%E7%BB%98%E6%95%99/IdtDrawpad.cpp#L642-L663)、[L708–805](https://github.com/Alan-CRL/Inkeys/blob/inkeys2-final/%E6%99%BA%E7%BB%98%E6%95%99/IdtDrawpad.cpp#L708-L805)。

- `isLine()` 以 `actualPoints.front()` 和 `actualPoints.back()` 确定参考线段；逐点检查最大偏离。
- 抬笔拉直容差为 `max(15*s, 0.03409*L + 10.9092*s)`，其中 `s=drawingScale`，`L` 为首尾距离；停留拉直调用将该容差扩大为两倍。还要求 `L/s >= 120` 及至少一个包围盒方向跨度达 120。
- 通过记录到终点的最小欧氏距离，拒绝后续距离增加超过 `L/4` 的笔迹，部分排除了往复运动。
- 通过有符号距离的峰谷变化做类似滞回的统计；阈值 `max(5*s, (maxD-minD)/3)`，允许 `fluctuate <= 4`。这是可继承的时间顺序信息，不是纯点云拟合。
- `actualPoints` 在累计移动距离约 4 px 后记录一次点，未做精确的等弧长插值；末点不保证等于真实抬笔位置。
- 拉直后可对两个端点做近邻吸附。端点吸附与自动识别应分开。
- `pointToLineSegmentDistance()` 对线段内部投影返回有符号距离，外部则返回非负端点距离，导致波动特征含义不一致；建议新算法统一使用点积/叉积坐标。
- 旧版动态容差可能让浅圆弧、小折角、低幅波浪通过；全局幅度影响波动阈值，也可能掩盖较小但有意义的变化。

**关于设备差异的核查限定：** 开发者明确希望区分鼠标和触摸大屏容错。已检查的旧代码中，`GetStopTimingError()` 确实有鼠标与物理尺寸相关的触摸停留范围分支，但上述抬笔几何容差公式在对应调用处相同；不要将停留检测容差与几何偏离容差混为一谈。若需完整复原历史设备策略，请再检查旧版输入配置与其他调用路径。

## 3. feature/recognition 现有架构与可复用能力

### 3.1 CV 与 Draw3 的识别边界

以下均为第 0 节所列提交中的源码事实，而非新增设计。

- [`vcpkg.json`](https://github.com/Alan-CRL/Inkeys/blob/2572d6334e9b93921afc71f92c16d788f88c598b/vcpkg.json)：OpenCV `4.10.0#3`，`default-features: false`，启用了 `dshow`、`msmf`、`intrinsics`、`thread`。
- [`CV/ShapeRecognition.cppm`](https://github.com/Alan-CRL/Inkeys/blob/2572d6334e9b93921afc71f92c16d788f88c598b/Inkeys/Inkeys/CV/ShapeRecognition.cppm)：已有 `ShapeRecognitionContext`、`ShapeRecognitionThresholds`、`ShapeHypothesis`、`ShapeEvaluation`、`ShapeSelection` 和诊断结构。CV 边界不暴露 OpenCV 类型；异常按 Unknown 处理。
- [`CV/ShapeRecognition.cpp`](https://github.com/Alan-CRL/Inkeys/blob/2572d6334e9b93921afc71f92c16d788f88c598b/Inkeys/Inkeys/CV/ShapeRecognition.cpp)：已有等弧长重采样、拟合/评分、闭合检测相关指标、`cv::fitLine(..., cv::DIST_HUBER, ...)`、`cv::fitEllipseDirect`、`cv::approxPolyDP`、多边形拟合及部分曲率证据。
- `ShapeModelKind` 有 `Line`，目前只是参与模型竞争的候选（L1513–1523）；`ShapeType` 无直线输出类型，`SelectShapeHypothesis()` 对 Line/Quadrilateral 存在 `UnsupportedShape` 处理（约 L1349–1352）。不要认为已有完整的自动拉直实现。
- [`Draw3.ShapeRecognition.cpp` L1114–1180](https://github.com/Alan-CRL/Inkeys/blob/2572d6334e9b93921afc71f92c16d788f88c598b/Inkeys/Inkeys/Drawing/Draw3/Draw3.ShapeRecognition.cpp#L1114-L1180)：当前主要回找有闭合迹象的笔画后缀，`SuffixLooksClosed()` 在完整评估之前过滤候选，因此普通开放直线不能只靠调整现有模型阈值进入输出流程。
- [`Draw3.ShapeRecognition.cppm`](https://github.com/Alan-CRL/Inkeys/blob/2572d6334e9b93921afc71f92c16d788f88c598b/Inkeys/Inkeys/Drawing/Draw3/Draw3.ShapeRecognition.cppm)：已有 `ShapeCorrectionPlan`、`ShapeStrokeProvenance`、`ShapeRecognitionTriggerLatch` 等对接机制。
- [`InkeysHeadlessTests/draw3_shape_recognition_tests.cpp`](https://github.com/Alan-CRL/Inkeys/blob/2572d6334e9b93921afc71f92c16d788f88c598b/InkeysHeadlessTests/draw3_shape_recognition_tests.cpp)：已有几何识别测试、日志诊断及 `RunDraw3ShapeRecognitionReplay()`（约 L2027）。现有日志/回放应扩展以支持运动学数据及可用性，而不是另起完全独立的数据链路。

建议：开放笔迹识别应有适合自己的入口和尺度保护，复用公共几何/设备/决策机制。保留现有闭合识别及历史事务契约。具体如何协调开放与闭合模型的选择，留待实现 Agent 设计。

### 3.2 设备与物理尺寸

现有 `ShapeInputClass`：`Indirect`（鼠标、触摸板、数位板）、`ScreenPen`（屏幕笔）、`DirectTouch`（手指直接触摸）。`ShapeRecognitionContext` 包含 X/Y DIP 转换、可信物理尺度、毫米/DIP、物理屏幕长边和回退原因；`ResolveShapeRecognitionThresholds()` 已按来源及物理尺度解析闭合图形参数。

开放直线应复用 context/provenance 机制，但设置独立的长度相关容差和最小线段尺度，不要直接套用闭合图形最小短边阈值。统一坐标系；存在 X/Y 不同尺度时，应先转换位置、速度与加速度的分量，再计算几何和运动指标。可信毫米尺度与 DIP 回退要有明确语义。避免把 DPI 等同于真实物理尺寸，或把 DirectTouch 无条件等同于大屏。

## 4. 关键发现：Google Ink Stroke Modeler 已经提供运动状态

**这是本轮研究的重要修正：不要从已经建模的点列重复估算整套速度和加速度，也不要默认引入新的滤波库。**

### 4.1 真实存在的 Modeler 输出结构

仓库内集成的 [`Inkeys/additional/ink_stroke_modeler/types.h` L193–209](https://github.com/Alan-CRL/Inkeys/blob/2572d6334e9b93921afc71f92c16d788f88c598b/Inkeys/additional/ink_stroke_modeler/types.h#L193-L209)：

```cpp
struct Result {
  Vec2 position{0, 0};
  Vec2 velocity{0, 0};
  Vec2 acceleration{0, 0};
  Time time{0};
  float pressure = -1;
  float tilt = -1;
  float orientation = -1;
  friend bool operator==(const Result&, const Result&) = default;
};
```

这些字段已经足够支持绝大部分候选运动学特征，包括速度、切向/法向加速度、转向角速度、曲率、目标方向偏离、运动阶段等。无需为获得这些基本量而进行额外的二次差分或再跑一个 Kalman 滤波器。

### 4.2 数据在 Draw3 中的生命周期

| 层级 | 数据/事实 |
|---|---|
| 输入事件 / `ContactSnapshot` | 真实输入坐标、QPC 时间、设备来源、可用的笔状态等 |
| `StrokeModeler::Update()` | 生成 `ink::stroke_model::Result`：位置、速度、加速度、建模时间及笔状态 |
| `ActiveStroke` | `modeledResults`、`modelScratch`、`predictedResults`、`realPoints`、`terminalContinuation`、`latestModeledResult` 等 |
| 渲染 `Draw3::InkPoint` | `float x,y,r,time`；固定 16 字节，匹配 GPU Structured Buffer 布局 |
| `FinalizeStoredStroke()` / `StoredInkPoint` | 最终画布坐标 `x,y,width`，不存时间与速度/加速度 |
| 现有 `CV::InkPoint` | `x,y,width`，现阶段仅支持空间几何识别 |

关键入口与代码证据：

- [`Draw3.InkPrediction.cppm` L527–610](https://github.com/Alan-CRL/Inkeys/blob/2572d6334e9b93921afc71f92c16d788f88c598b/Inkeys/Inkeys/Drawing/Draw3/Draw3.InkPrediction.cppm#L527-L610)：`ActiveStroke` 中各点列、尾窗、模型时钟及端点状态。
- [`Draw3.DrawingController.cpp` L27109–27140](https://github.com/Alan-CRL/Inkeys/blob/2572d6334e9b93921afc71f92c16d788f88c598b/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp#L27109-L27140)：真实按下点 `inputStartPoint`、初次 Modeler Update。
- [`Draw3.StrokeGeometry.cpp` L2898–2925](https://github.com/Alan-CRL/Inkeys/blob/2572d6334e9b93921afc71f92c16d788f88c598b/Inkeys/Inkeys/Drawing/Draw3/Draw3.StrokeGeometry.cpp#L2898-L2925)：`ConvertModeledResultToInkPoint()`，转换到渲染结构时未保留速度和加速度。
- [同文件 L3498–3528](https://github.com/Alan-CRL/Inkeys/blob/2572d6334e9b93921afc71f92c16d788f88c598b/Inkeys/Inkeys/Drawing/Draw3/Draw3.StrokeGeometry.cpp#L3498-L3528)：`AppendNewModeledPoints()` 通过 `convertedResultCount` 增量转换正常建模结果。常规绘制阶段已有累积的 `modeledResults`，不需要在每个普通 Move 另建完全重复的运动点列。
- [`Draw3.Renderer.cppm` L139–147](https://github.com/Alan-CRL/Inkeys/blob/2572d6334e9b93921afc71f92c16d788f88c598b/Inkeys/Inkeys/Drawing/Draw3/Draw3.Renderer.cppm#L139-L147)：`static_assert(sizeof(InkPoint) == 16)`。
- [`Draw3.StrokeGeometry.cpp` L929–977](https://github.com/Alan-CRL/Inkeys/blob/2572d6334e9b93921afc71f92c16d788f88c598b/Inkeys/Inkeys/Drawing/Draw3/Draw3.StrokeGeometry.cpp#L929-L977)：`FinalizeStoredStroke()` 从 `realPoints` 生成持久化墨迹，应用画布偏移等转换。
- [`Draw3.InkDocument.cppm` L80–117](https://github.com/Alan-CRL/Inkeys/blob/2572d6334e9b93921afc71f92c16d788f88c598b/Inkeys/Inkeys/Drawing/Draw3/Draw3.InkDocument.cppm#L80-L117)：`StoredInkPoint` 和 `InkStroke` 定义。
- [`Draw3.DrawingController.cpp` L6360–6397](https://github.com/Alan-CRL/Inkeys/blob/2572d6334e9b93921afc71f92c16d788f88c598b/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp#L6360-L6397)：提交后按 `RenderItemId` 旁挂近期笔迹的来源快照。
- [同文件 L32964–32985](https://github.com/Alan-CRL/Inkeys/blob/2572d6334e9b93921afc71f92c16d788f88c598b/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp#L32964-L32985)：全抬笔、无重连/导航/待处理输入等条件满足时，经 latch 消费后调用 `BuildShapeCorrectionPlan()`。

**当前实际缺口**：运动状态不是不存在，而是在识别调用之前已经被渲染/存储转换丢弃；应解决数据生命周期与可追溯性，而不是重新计算已有信息。

### 4.3 不同输出的语义不能混淆

- `modeledResults`：常规实际输入驱动的建模结果，主要候选来源；需检查实际路径和有效性，不能假定完整覆盖所有特殊阶段。
- `modelScratch`：停笔/恢复/抬笔等路径复用的临时输出，需在覆盖或清空前提取有价值的真实驱动部分，避免漏段、重复收集。
- `predictedResults` / `predictedPoints`：未来预测，仅用于视觉等用途，不应作为已发生的人手运动证据。
- `terminalContinuation`：当前普通笔的特殊抬笔续写策略生成的结果；可参与最终几何对照，不应用于推断抬笔后的真实人手运动。
- `realPoints`：被接受的渲染几何点，含半径及时间；可能发生门禁裁剪、精确端点钉住、恢复过滤、时间夹紧、人工尾段等操作，不必然与 `modeledResults` 逐点对应。
- `tailRawSamples`：固定容量物理尾窗（64），不是整笔原始输入记录。
- `modelTimeOffset`：模型可跳过已收敛的静止时间；`ResolvePenModelInputTime()` 将真实时间映射到模型时间。Modeler 时间及渲染 `InkPoint.time` 不一定等于真实物理时间。

重点核查 [`Draw3.StrokeGeometry.cpp` L3035–3095](https://github.com/Alan-CRL/Inkeys/blob/2572d6334e9b93921afc71f92c16d788f88c598b/Inkeys/Inkeys/Drawing/Draw3/Draw3.StrokeGeometry.cpp#L3035-L3095)、[L3420–3496](https://github.com/Alan-CRL/Inkeys/blob/2572d6334e9b93921afc71f92c16d788f88c598b/Inkeys/Inkeys/Drawing/Draw3/Draw3.StrokeGeometry.cpp#L3420-L3496) 及 [`Draw3.DrawingController.cpp` L27593–27670](https://github.com/Alan-CRL/Inkeys/blob/2572d6334e9b93921afc71f92c16d788f88c598b/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp#L27593-L27670) 中的实际路径：`AppendEndpointBoundedModeledPoints()`、`AppendRecoveryModeledPoints()`、`AppendPenTerminalMovePoints()`、`CommitPenTerminalContinuation()`。实现时还应检查断触重连、取消和异常提交路径。

### 4.4 Modeler 运动状态是估计，不是硬件直接测量

[`internal/position_modeler.cc` L17–21、L64–71](https://github.com/Alan-CRL/Inkeys/blob/2572d6334e9b93921afc71f92c16d788f88c598b/Inkeys/additional/ink_stroke_modeler/internal/position_modeler.cc#L17-L71) 中，虚拟笔尖由弹簧-阻尼模型驱动：

$$\mathbf a=(\mathbf p_{anchor}-\mathbf p)/m_s-c\mathbf v$$

使用数值积分更新速度和位置。Draw3 的 [`Draw3.InkPrediction.cpp` L285–300](https://github.com/Alan-CRL/Inkeys/blob/2572d6334e9b93921afc71f92c16d788f88c598b/Inkeys/Inkeys/Drawing/Draw3/Draw3.InkPrediction.cpp#L285-L300) 中 `spring_mass_constant = 11.f/32400`、`drag_constant = 72.f`，启用 wobble smoother，最小输出采样率来自 timing profile。模型会因采样时间及估计转角调整步数，不能假设相邻 Result 一定严格等间隔。

因此 Modeler 的 `velocity`/`acceleration` 适合稳定空间与运动方向特征，但会受平滑、弹簧响应、收敛及输出采样策略影响；用它推断主动减速或人的反馈修正时需留有余地。

Draw3 本身还已有基于真实输入的速度：[`Draw3.DrawingController.cpp` L27555–27574](https://github.com/Alan-CRL/Inkeys/blob/2572d6334e9b93921afc71f92c16d788f88c598b/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp#L27555-L27574) 根据 QPC 间隔计算 `measuredSpeed` 并指数平滑得到 `runtime.filteredInputSpeed`。`StrokeWidthEstimator::Append()`（[`Draw3.StrokeGeometry.cpp` L542–570](https://github.com/Alan-CRL/Inkeys/blob/2572d6334e9b93921afc71f92c16d788f88c598b/Inkeys/Inkeys/Drawing/Draw3/Draw3.StrokeGeometry.cpp#L542-L570)）也明确使用原始输入速度避免弹簧速度的起步坡度及过冲污染笔宽。这个标量目前是运行时状态，且在有效移动时才更新；不能把最后一次值当成整笔速度历史或直接把不移动时的保留值解释为真实速度。

建议优先使用 Modeler 的已有数据，必要时以真实 QPC/输入速度序列、停顿或阶段标记进行交叉验证。不要为了初版同时重建完整原始速度向量及加速度估计器，除非实验明确显示必要。

## 5. 候选空间几何算法

以下是研究候选，不是必须全部上线的特征清单。应以可解释、可测试的最小组合开始。

### 5.1 端点局部坐标系（推荐基础）

给定真实起点 $A$、终点 $B$，弦长 $L=\|B-A\|$，单位方向 $u=(B-A)/L$，法向 $n=(-u_y,u_x)$：

$$x_i=(P_i-A)\cdot u,\qquad y_i=(P_i-A)\cdot n.$$

统一表示前进距离和带符号横向偏离，无需垂直线特殊分支。先检查有限值及最小弦长。最终重建默认使用 $A,B$；另行判断端点异常、吸附等。

注意真实端点与建模/最终渲染末点可能不一致（尤其 C2.4 末端续写策略）；必须明确定义各端点来源与可用性，不能静默把 `realPoints.back()` 当作真实 Up。对于取消、断触续接或无可靠 Up 的样本应有保守策略。

### 5.2 梯形积分（开发者原始研究方向）

对于沿弦向前的笔迹，以绝对横向偏差衡量笔迹与参考线间面积：

$$A_{dev}=\int_0^L |y(x)|\,dx.$$

相邻同号点的分段线性积分为：

$$A_i=\frac{|y_i|+|y_{i+1}|}{2}\Delta x_i.$$

相邻异号时，可在过零点拆成两个三角形，精确计算绝对面积。若 $a=|y_i|,b=|y_{i+1}|$ 且异号，则 $A_i=\Delta x_i(a^2+b^2)/(2(a+b))$。避免有符号面积抵消，也避免回退使负的 $\Delta x$ 抵消面积。可先独立排除显著回退，对残余小回退采用明确的处理方式；若改用弧长加权，则应称为横向偏差的弧长积分，不能与严格的弦向面积混用。

候选指标：平均偏离 $A_{dev}/L$、无量纲偏离 $A_{dev}/L^2$，再结合最大偏离或分位数。与只看最大误差相比，积分有机会区分偶发局部异常和持续性偏离。

### 5.3 往复与波浪线

累计回退比例 $R_b=\sum_i\max(0,-\Delta x_i)/L$；最大回撤 $B_{max}=\max_i(\max_{j\le i}x_j-x_i)$。比到终点的欧氏距离变化更直接。可使用物理/设备噪声死区，不能将微小设备抖动等同于涂画。

路径比 $R_p=L/S$，$S=\sum_i\|P_{i+1}-P_i\|$。仅为辅助：浅弧、低幅波浪或小角度折线仍可能有接近 1 的路径比。

继承 Inkeys2 的峰谷滞回思想，结合适当平滑后的 $y_i$、显著峰谷次数、局部幅度和波长；避免单个全局极端偏差掩盖其他波动。与曲率符号的持续交替交叉验证。

### 5.4 折角、圆弧和全局拟合

- 复用 `cv::fitLine(..., cv::DIST_HUBER, ...)` 估计笔迹主体方向；`DIST_L2` 的正交最小二乘目标与二维 PCA 一致。PCA/Huber 不应直接改变最终端点。
- 复用 `cv::approxPolyDP(points, ..., epsilon, false)` 生成开放折线候选；通过局部方向差和真实角点证据确认，防止把光滑圆弧的 RDP 近似顶点误认为折角。
- 可借鉴 ShortStraw，在等弧长重采样后计算固定窗口弦长 `|P[i+w]-P[i-w]|`，找局部极小值；与转角、速度局部低谷联合确认。
- 圆弧拟合可使用 Kåsa 初值、Taubin/Pratt 或几何残差优化，复用 `cv::solve`/SVD。`minEnclosingCircle` 不是最小二乘圆拟合。对浅弧必须检查病态、圆心/半径稳定性、圆心角及与线模型的误差改善，不能以极小拟合残差单独否决直线。
- 可通过多个尺度的空间窗口方向、曲率分布、弧长加权转角识别稳定曲线、局部折角及波浪线。局部 PCA 作为备选或交叉验证，而非必需前置计算。

## 6. 候选运动学特征（优先使用 Modeler Result）

设 $v=(v_x,v_y)$，$a=(a_x,a_y)$，速度大小 $V=\|v\|$。在完成坐标尺度转换、有限值检查和有效速度门槛之后：

$$a_t=\frac{v\cdot a}{V},\qquad a_n=\frac{v_xa_y-v_ya_x}{V}$$

$$\omega=\frac{v_xa_y-v_ya_x}{V^2},\qquad \kappa=\frac{v_xa_y-v_ya_x}{V^3}.$$

- $a_t$：切向加速度，正负代表加速/减速的建模证据。
- $a_n$：有符号法向加速度，反映改变运动方向。
- $\omega$：转向角速度；$\kappa$：有符号曲率。屏幕 y 轴向下时其符号约定与标准数学坐标系可能相反，保持一致即可。
- 低速时曲率不稳定；排除无效区间而不是强制将其当成零曲率。固定时间采样的统计可能过度代表慢速区域，可按弧长加权；积分用实际时间差，不假设固定 120Hz。
- 这些量从同一建模运动状态导出，不是互相独立的证据；不应在评分中重复计权。几何窗口方向及真实输入速度可提供交叉验证。

### 6.1 转角分布与曲率稳定性

从可靠速度方向变化或 $\omega$ 的时间积分估计转角。可考察总绝对转角 $K$、净转角 $N$、方向一致性 $N/K$、局部转角集中度；对接近零的 $K$ 直接判定为方向稳定，避免除零。

典型（非确定）特征：

| 意图候选 | 可能表现 |
|---|---|
| 普通直线 | 曲率低或在零附近随机波动 |
| 目标导向的自然弯曲直线 | 持续偏离后，末段有较集中且指向目标的修正 |
| 圆弧描边 | 曲率同号并相对稳定，方向变化分布于较大范围 |
| 折线 | 转角局部集中，可能伴随速度谷值 |
| 波浪线 | 多次显著交替转向 |
| 往复 | 速度沿弦投影显著为负，并与位置回退一致 |

曲率稳定不等于有意圆弧；自然手臂运动也可能形成近似恒曲率。空间形状极相似时必须允许 Unknown。

### 6.2 目标方向修正（开发者提出的运动意图方向）

对于当前点 $P_i$、真实最终端点 $B$，定义 $g_i=B-P_i$，在 $V$ 和 $\|g_i\|$ 足够大时：

$$\alpha_i=\operatorname{atan2}(v_i\times g_i, v_i\cdot g_i),\qquad e_{miss,i}=\frac{|v_i\times g_i|}{V_i}.$$

前者是当前速度与目标方向的带符号夹角，后者是目标到当前运动切线的距离（只有朝前运动时才可以理解成前向外推的脱靶距离）。

可研究的事件组合：初期运动朝目标大致前进但偏离；随后减速与明确转向；新的运动方向较旧方向更朝向目标；后续稳定趋近目标。可尝试以同一当前位置比较修正前后方向的外推误差，减少单纯接近最终端点使脱靶距离自然变小的偏差。保留时间和空间阶段信息，排除极近终点、低速不可靠点与人工收尾区间。

**特别重要：** 最终端点是事后已知，并不等于用户落笔前就已选定该目标；任何曲线在末端都可能自然指向自己的终点。此指标只是候选证据，不能单独用于证明目标导向运动。速度/减速亦不直接等于意图。

### 6.3 可后续探索的人体运动研究

- 最小加加速度（Minimum Jerk）模型：归一化时间 $u=t/T$，位移 $x=L(10u^3-15u^4+6u^5)$，理想速度呈钟形。可研究真实速度峰值与该模型的偏离，但画曲线也可产生类似曲线。
- 修正子运动（Corrective Submovements）：初始主运动及后续小幅修正；可关注次级速度峰值和减速/转向/接近目标是否同步。
- 速度—曲率幂律（two-thirds power law）：某些曲线任务中 $V\propto |\kappa|^{-1/3}$，不适用于所有运动，也不应外推到零曲率；恒曲率圆弧的相关性分析本身缺少变化量。仅作实验性辅助，不是核心判据。

## 7. 容差与决策研究方向

建议保留旧版长度相关容差思想，以 `ShapeRecognitionContext` 解析设备/物理尺度参数。在此基础上，研究目标修正证据是否能有条件地放宽容差。例如概念模型：

$$T(L,D,I)=a_D+b_D L+g_D(L)I.$$

这里 $D$ 是设备/环境参数，$I$ 是未标定的目标修正证据分数。此公式仅说明设计思路，不指定阈值、线性关系或权重为最终方案。放宽必须有上限，不应覆盖明确往复、波浪、折角或曲线意图的拒绝证据。可针对自动抬笔与明确停留拉直分别评估，后者具有额外的交互意图信号，但不能将所有停顿视为请求拉直。

候选决策架构：少量硬性否决（退化输入、明显往复等）+ 质量/意图评分 + 模型竞争 + 不确定时保留墨迹。可先建立直线、圆弧、折线/波浪的拒绝模型，即使某些类型暂时不输出参数化对象。已有 `ShapeHypothesis`/`ShapeSelection` 提供可参考的竞争框架。不同模型残差与质量分必须可比较；若复杂模型更易过拟合，应考虑模型复杂度及证据质量。不要把启发式质量分误称为概率。

PCA/Huber 用于异常端点检测时，可保留起点 $A$、以主体方向 $u$ 得到候选终点 $B'=A+((B-A)\cdot u)u$；仅当异常局限在极短末段且修正量足够小、主体可信、不是有意折角/曲线时才考虑应用。默认原始端点不动。具体容差及端点吸附次序由实现设计确定。

## 8. 接入现有 Draw3 的候选方式（非最终架构）

1. **优先解决证据生命周期**：正常 `modeledResults` 已累积，不建议每帧无条件复制完整 `Result`。补充特殊路径需要保留的结果，或在合适的时点提取紧凑运动特征，并能区分实际输入、模型收敛、恢复、预测及续写。注意去重、排序、时钟映射和阶段边界。
2. 在真实正常提交之后、`ActiveStroke` 被回收之前，将识别所需证据交给后续阶段；可借鉴已有 `ShapeStrokeProvenance`，以 `RenderItemId` 关联近期笔迹的临时证据，按页面/历史生命周期管理。也可研究在提交前完成部分计算的方式。不要改变 GPU `InkPoint` 的 16 字节 ABI，不要默认修改 `StoredInkPoint` 或 UInk 持久化格式。源码中已有 `StoredInkType::SolidLine` 等和参数化 Shape 能力，实际使用哪种输出应由 Agent 检查现有创建/撤销契约后决定。
3. 保留几何点列和运动点列的独立语义。坐标需要与画布/Pan 偏移、显示代次和输入来源一致；建模时间与真实 QPC 不应混用。若证据不全，可回退保守几何识别或不纠正，不能伪造速度/加速度。
4. 将开放笔迹纳入识别入口，但不要让普通直线通过现有闭合短边/闭合后缀条件才能识别。是否独立模块（如 `OpenStrokeRecognition`、`LineRecognition`）或在现有 CV 模块内扩展，待最新源码评估。
5. 关注与闭合多笔识别的组合：一条线先修正后，后续多笔矩形识别不得无意丢失必要的原始笔迹/来源关系。检查 lookback 对已修正图形的过滤、撤销/重做及历史事务，防止重复转换和关联过期。
6. 避免在实时输入/渲染热路径引入昂贵的完整模型竞争、日志 I/O 或大量分配；限定采样/缓存预算，遵循现有全抬笔、重连与导航等门禁。延迟、内存、异常处理与线程归属由 Agent 设计并实测。

## 9. 依赖与可复用算法

初步推荐：**不新增正式运行时依赖**。保留既有 Win7 SP1 / x86 / x64 / ARM64 兼容性目标；实际构建与运行兼容性仍需测试，不能由算法无 OS API 依赖直接推导出整个程序的兼容性。

| 工具/库 | 推荐用途 |
|---|---|
| 仓库内 Google Ink Stroke Modeler | 直接复用 `Result` 的位置、速度、加速度、时间等 |
| OpenCV 4.10（现有 core/imgproc 能力） | `fitLine`、`PCA`（确需特征值时）、`approxPolyDP`、`solve`、`SVD`、椭圆与其他拟合 |
| 自主 C++20 基础数学 | 端点坐标、积分、回退/峰谷、运动学特征、目标修正及决策 |
| PaleoSketch / ShortStraw / Sezgin | 研究特征与折点检测；不建议直接引入 Java 框架 |
| Savitzky–Golay | 首版不必做完整重复滤波；如 Modeler 特征不稳定，才考虑局部多项式估计/特征平滑 |
| Eigen、Ceres、Boost.Math | 首版无必要，后续有明确复杂优化需求再评估 |
| Python NumPy/SciPy/scikit-learn | 离线统计、可视化、特征消融、阈值或轻量分类器标定；不要求生产环境部署 Python 或 ML Runtime |

如移植第三方源码，请核对具体版本、逐文件许可与署名要求；算法思想与代码复制是不同事项。GPLv3 仓库中的许可证兼容性需按实际集成方式确认。不要盲目引入新的 OpenCV 模块或 Contrib。

## 10. 数据集、回放和验证建议

最重要的实验不是比较数学拟合残差，而是采集几何形态相似但真实意图不同的样本。例如同一设备、相近起终点及长度，分别要求连接两个标记点、自由手绘长直线、沿预先显示的浅/深圆弧描边；再加入不同幅度的折角、波浪、回退、抬笔抖动。

- 在现有识别数据集日志/Headless Replay 基础上增加版本化运动证据记录：坐标尺度/设备、端点及来源、时间基准、Modeler `position/velocity/acceleration/time`、可用的真实 QPC/输入速度、阶段/有效性标记、配置版本。仅记录需要的数据，并沿用现有日志分段/诊断机制；注意笔迹日志的隐私与保留策略。
- 日志应能区分真实输入与人工延续/预测。旧日志缺失时间信息时明确标记为 geometry-only，不虚构速度。新增测试夹具可构造具时间意义的运动数据，必要时从原始输入经同版 Modeler 生成结果。
- 评估几何 baseline、加入 Modeler 特征、加入真实输入交叉证据三种方案；通过消融检验每个特征是否提供独立收益，而不是直接采用所有研究候选。
- 人工标注真实任务/意图及期望输出；训练/标定与验证按测试者和设备分离，避免重复样本泄漏。重点评价自动误拉直率（尤其描边、文字与短折角）、漏拉直率、不同长度/设备/意图下的表现、端点位移、P50/P95/P99 耗时、峰值内存及回放确定性。
- 覆盖正常抬笔、停留、末端收敛、断触重连、取消、多接触、坐标/设备变化、非等间隔采样、无效/重复时间戳、低速、画布 Pan、原始来源缺失等。保证现有闭合图形识别、历史撤销重做和渲染/持久化不回退。
- 可用离线 logistic regression 或小型树分析特征贡献、阈值/设备分档；生产仍可保持可解释 C++ 规则或轻量常量模型，是否引入模型由实测决定。

此前对话中出现过若干初始示例阈值（回退比例 2–3%、局部折角 10–15°、重采样 2–4 DIP 等），均未经过实测，且可能不适合大屏物理尺度，**不应作为此次实现的硬性参数或验收线**。优先使用真实样本进行标定。

## 11. 进一步研究参考（外部资料）

以下为早期研究入口，并不要求实现 Agent 移植完整算法；需要引用或采用代码时，请重新核实版本、论文及许可证。

- [Google Ink Stroke Modeler](https://github.com/google/ink-stroke-modeler)：但实际运行应以 Inkeys 仓库内的集成版本及本地修改为准。
- [OpenCV 4.10 shape analysis documentation](https://docs.opencv.org/4.10.0/d3/dc0/group__imgproc__shape.html)：直线、轮廓、多边形、椭圆等拟合。
- [OpenCV 4.10 core array operations](https://docs.opencv.org/4.10.0/d2/de8/group__core__array.html)：线性代数等基础运算。
- [Strontium / PaleoSketch](https://github.com/eyce9000/strontium)：在线手绘识别、曲线/折线特征及模型竞争参考。
- Wolin, Eoff, Hammond, *ShortStraw: A Simple and Effective Corner Finder for Polylines* (2008)，[论文入口](https://www.cs.ucf.edu/courses/cap6105/fall09/readings/Wolin_Eoff_Hammond_SBIM08.pdf)。
- Sezgin, Stahovich, Davis, *Sketch Based Interfaces: Early Processing for Sketch Understanding* (2001)，[论文入口](https://rationale.csail.mit.edu/publications/Sezgin2001Sketchbased.pdf)：速度极小值和曲率极大值联合辅助折点检测。
- [A Model for the Generation of Movements Requiring Endpoint Precision](https://pubmed.ncbi.nlm.nih.gov/1436478/)：目标精度及修正运动。
- [Spectrum of Power Laws for Curved Hand Movements](https://pmc.ncbi.nlm.nih.gov/articles/PMC4517202/)：曲线手部运动速度和曲率关系的研究。

## 12. 交给实现 Agent 的首要问题

在阅读最新分支与仓库 `AGENTS.md`/相关 Trellis 任务规范后，请优先确认：

1. 如何取得完整、顺序正确、来源可判别的实际输入驱动 Modeler 运动状态，并在全抬笔后识别时仍可使用？如何以最小成本处理 scratch/重连/末端续写？
2. 真实首尾端点在各提交路径如何定义和锁存？哪些情形允许轻微修正，哪些必须保留或拒绝？
3. 开放笔迹识别与现有闭合模型竞争、多笔 lookback 和历史事务如何协作？
4. 基于实际数据，长度/设备自适应容差、梯形积分、回退/峰谷、曲率、运动修正这几类证据的最小有效组合是什么？真实输入速度是否能补足 Modeler 的模型偏差？
5. 如何扩展日志/回放与测试，量化对 Inkeys2 思路和现有 Inkeys3 几何识别的实际改善，并避免自动误修正？

最终设计目标不是实现尽可能多的复杂算法，而是以最小必要复杂度实现可靠、保守、符合实际教学手绘习惯的直线意图识别：**端点约束 + 空间几何证据 + 已有 Modeler 运动学证据 + 设备/长度自适应 + 可回放验证**。

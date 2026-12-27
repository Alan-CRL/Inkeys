# 停留纠正 — 技术设计

路径相对 `Inkeys/Inkeys/`；DC = `Drawing/Draw3/Draw3.DrawingController.cpp`。入口调研见 `research/draw3-entry-points.md`。

## 1. 总体数据流

```
RTS 移动/每帧（绘制线程）
  └─ DwellDetector（每个接触一份，纯逻辑）——停留成立
        └─ 由活动笔画快照构造单笔 RecognitionJob（dwell = true）
              └─ 停留识别线程（第二个 ShapeRecognitionWorker，普通优先级，不受暂停）
                    └─ RecognizeJob（停留模式：直线判定跳过速度证据并放宽；形状门槛放宽）
  每帧 TakeResult ──> 校验（接触仍在、笔仍在停留范围、开关未关）
        ├─ 直线 → 运行时笔画改成“直线形状构造”，终点跟笔（预测）
        ├─ 形状且笔尖命中顶点 → 运行时持有 EditSession 拖该顶点（预测）
        └─ 形状但未命中顶点 → 形状定住，接触变为惰性直到抬笔
        └─ 震动一次（笔、绘制震动开）
  抬笔 → 形状对象入库（一条历史）→ shapeUi.pending* → publishShapeUi 打开编辑器
```

抬笔拉直/纠正的既有流程不变，只在落地点加一次震动（§6）。

## 2. 停留判定 `DwellDetector`

- 纯类，放在新文件 `Drawing/Draw3/Draw3.DwellDetector.h`（header-only，便于 headless 测试），输入为屏幕 DIP 坐标与 QPC 秒。
- 维护“最近的静止后缀”：双端队列保存样本；每进一个样本，若队列中点的外接框对角线 > D，就从队首弹出直到 ≤ D。停留时长 = now − 队首样本时间。
- 每帧也用当前时间检查一次（笔完全静止时数位板可能不再上报移动）。
- 触发条件：时长 ≥ 1.0 s、本静止段尚未触发过、本笔路径长度 ≥ 直线最短长度（不满足时直接不发任务，免算）。
- 触发后锁存“已触发”，直到队首被弹出（笔离开停留范围）才重新武装——满足 R6，也不会一次失败整笔作废。
- 坐标用屏幕尺度（与画布缩放无关）。位移阈值 D（外接框对角线）初值：

| 设备档 | 判定依据 | D |
|---|---|---|
| 屏幕笔（桌面） | `ShapeInputClass::ScreenPen` 且非大屏 | 1.5 mm（物理尺寸不可信时 6 DIP） |
| 手指（桌面） | `DirectTouch` 且非大屏 | 3 mm（12 DIP） |
| 鼠标、触摸板、数位板 | `Indirect` | 4 DIP |
| 大屏（笔与手指同档） | `ShapeDeviceMode::LargeTouch` | 4 mm（不可信时 0.0037 × 屏幕短边 DIP，下限 4 DIP） |

依据：Inkeys2 鼠标/笔 5 px、触摸约 3 mm；笔静止抖动约 0.2–0.5 mm，手指接触重心漂移 1–2 mm，红外框抖动 2–3 mm。物理换算复用 `ShapeRecognitionScaleSnapshot` 的 `millimetersPerDip` 与可信标记。数值写成常量并在诊断日志里输出，靠实机标定。

## 3. 停留模式的识别

- `RecognitionJob` 新增 `bool dwell = false`；停留任务只含当前这一笔的单项窗口、无分组、无再识别。
- 记录来源：活动笔画此刻的点列与运动采集（`MotionCapture`）复制一份；终点为停留段的中值点。
- **运动采集锁存**：DC:27301 改为 `(Pen || HardPen) && (LineStraighteningEnabled() || DwellCorrectionEnabled())`。
- **直线**（`CV::LineRecognitionInput` 新增 `bool dwell`）：
  - 跳过：`MotionIncomplete` 对建模流的要求、`MissingEndpoint` 的抬起点要求（终点取停留点）、出锋 `Flick`、单峰度 `SpeedProfile`、弧线判定里的速度证据（`bellShaped`）、拐角判定里的速度谷（`cornerSpeedValley`）。
  - 保留：最短长度、书写语境、回退、摆动、几何拐角、闭合、偏离。
  - 放宽：偏离容差 ×1.5（`kDwellToleranceScale`，Inkeys2 为 ×2），弧线改为只看放宽后的偏离。
- **形状**（`ShapeRecognitionContext` 新增 `bool dwell`，在 `ResolveShapeRecognitionThresholds` 末尾统一放宽）：
  - 轮廓带容差（`minimumEdgeBandDip`、`maximumEdgeBandDip`、`edgeBandShortSideRatio`）×1.3；
  - `minimumConfidence` −0.08；其余（尺寸、长宽比、闭合缺口）不变。
- 直线与形状的先后沿用 `RecognizeJob` 现有规则（闭合图形优先）；停留时开关一律视为两类都开（R2）。
- 抬笔流程的参数与结果不变（R：回放逐条一致）。

## 4. 停留识别线程

- 第二个 `ShapeRecognitionWorker` 实例（`dwellWorker`），与后台识别线程同生命周期；任务优先级固定 `Standard`，永不 `SetPaused`，满足 R16/R17。
- 同时最多一个停留任务；新的停留触发先 `CancelJob` 旧任务。
- 结果在每帧 `serviceDwellProposal` 中取回并校验：
  - 接触已抬起或取消 → 丢弃（抬笔已按原流程提交并送去后台识别，R18）；
  - 停留检测器已重新武装（笔离开停留范围）→ 丢弃；
  - 停留纠正开关已关、页/场景/交互代次变化 → 丢弃。

## 5. 运行时转换

### 5.1 直线
- 把活动 `RuntimeStroke` 改为形状状态：按 `InitializeRuntimeShape` 的方式填 `runtime.shape`（`tool` 取预设 Line，样式取原笔颜色与宽度，`primitive.start` = 识别起点），`shape.active = true`。
- 清掉本笔已画到 L0/L1 的手绘内容，后续每帧由 DC:36297 的形状分支驱动：`rawEndpoint` / 建模点 / 预测 → `ResolveShapeLiveEndpoint` → `SetShapeVisualEndpoint`。表现与形状工具画直线相同（R9）。
- 本笔原有的手绘笔迹不入库；抬笔走形状工具的 `CommitRuntimeStoredStrokeCpu` 路径，再设置 `shapeUi.pending*`，由 `publishShapeUi` 打开编辑器（R10、R15）。

### 5.2 形状
- 用识别得到的 `ShapeObject`（同 `BuildCorrectionStroke` 的产物）计算“抓取”：`{ handleId, pointMap }`，`pointMap` 是作用在笔尖坐标上的仿射映射（绕中心旋转或中心对称），把笔下的点换算成该控制点在编辑会话里的位置。命中半径 = 形状编辑命中半径（`Bar.ShapeEditor.cpp:995` 的 22 px，按画布缩放换算）。
  - 顶点类控制点（`EditHandleKind::Vertex/Endpoint`，矩形、一般三角形、四边形）：最近者命中即抓，映射为恒等。
  - `EditLayout::Regular`（正多边形、等边三角形，只有一个顶点控制点 `c->end`）：枚举 n 个顶点（`c->end` 绕中心旋转 2πk/n），命中第 k 个则映射为绕中心旋转 −2πk/n。
  - `EditLayout::Circle`：笔尖到圆周距离 ≤ 命中半径 → `EditHandleId::Radius`，恒等（`EditShape` 把半径点直接设为笔尖，见 `shape_interaction.inl:296`）。
  - `EditLayout::Ellipse`：四个轴端点（`Axis1`、`Axis2` 及其关于中心的对称点）命中其一 → 对应 Axis 控制点；对称点用中心对称映射（`EditShape` 对轴是关于中心对称伸缩，见 :315）。
  - 不考虑 Center、Rotate、Focus、Body。
- 命中 → 运行时新增 `std::optional<EditSession> dwellEdit` 与 `pointMap`，`Begin(object, handleId, map(penPoint))`，每帧以 `map(预测点)` `Preview`（预测只作用于副本，同 `processShapeUiAction`）。
- 未命中 → 形状定住；接触标记为惰性：后续移动不生成笔迹、不改形状（R13）。
- 抬笔：以 `dwellEdit->Commit()`（或定住的对象）作为最终 `ShapeObject` 提交一条历史，再进入编辑（R14）。
- 渲染：直接复用形状运行时的 L0 形状层；拖顶点期间与形状工具构造时同层，不用编辑器的 L1 焦点层（编辑器此时未打开）。

### 5.3 取消与异常
- 接触取消、隔离、平移接管、页切换：按形状工具同等路径放弃，不入库。
- 停留纠正后的接触不再参与“抬笔识别”（它已是形状）。

## 6. 震动

- 共用一个内部函数 `playCorrectionHaptic(source)`：要求 `drawingHapticsEnabled_`、来源为笔（`InputDeviceType::Pen`），且当前画布笔绑定（`CanvasPointerMailbox` / `hapticCanvasPointer`）与这笔的 tablet cursor 身份一致；然后 `AttachPointerId` + `PlayDiscrete(HapticDiscreteFeedback::Click, kButtonHapticIntensity)`。
- 停留纠正：笔在接触中，连续 `InkContinuous` 正在播放；离散 Click 之后标记连续反馈需要重发，下一帧 `TickContinuous` 恢复（形状仍按 Shape → InkContinuous）。
- 抬笔落地：`RecognitionStroke` 新增来源字段（设备类型与 tablet cursor id）；`applyShapeCorrection` / `applyRecognitionTransaction` 成功落地后，对代表笔画调用一次（一次落地只震一次）。落地本来就要等所有接触抬起，所以不会与书写中的连续反馈冲突。
- 笔已离开感应范围时绑定已清除，按 `pen-haptics.md` 不猜设备，不震（R21）。

## 7. 设置与配置

- `Other/Other.Config.cppm`：`X(ConfigUploadMode::NoUpload, "NaN", IdtAtomic<bool>, DwellCorrection, true)`；`IdtState.cpp` 赋值与比较。
- 下发：`Draw3.Bridge.h` → `Draw3.Product.cpp` → `Draw3.Host.cpp` → `WindowController` 开关快照新增 `kDwellCorrectionBit = 4`，`DwellCorrectionEnabled()`。
- `UI/Setting/Setting.cpp`：形状纠正之后、优先级之前插入 `ToggleRow("##draw-dwell-correction", …)`。
- i18n 键 `SettingsUI.Draw.General.DwellCorrection{N, E}`，zh-CN 初稿：
  - N：停留纠正
  - E：书写时停笔约 1 秒，就地拉直直线或纠正形状，并可继续拖动调整。

## 8. 诊断

沿用识别日志通道（不写 stdout）：`dwell_trigger`（设备档、D、停留时长、路径长度）、`dwell_result`（类型、拒绝原因、计算耗时）、`dwell_apply` / `dwell_discard`（原因）、`dwell_grab`（控制点 id 或 none）、`correction_haptic`（来源、是否发送）。

## 9. 风险

- 停留中笔尖微动被识别为“离开”导致结果作废：阈值靠实机日志标定。
- 写字时思考停笔 1 s：书写语境判定与最短长度仍生效；误触发可一步撤销。
- 形状识别在 Debug 下单笔约几十到两百毫秒，纠正会晚于 1 s 出现这么多；Release 会快很多。
- 运行时把自由笔画改为形状是新路径，需重点检查 L0/L1 清理与预测层残影。

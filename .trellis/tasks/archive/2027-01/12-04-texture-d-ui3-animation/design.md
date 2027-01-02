# D 设计：UI3 动画计算与面板动效收口

基线：A、B 合入后的树。行号基于 `9088b985`。调查依据：父任务 `research/findings.md` §13.3、§13.4。

## 1. 统一面板包络（D1）

- 在 A 的 `UiPredictRange`（当前→目标按段精确极值）之上增加（**UI3 接口只用通用几何类型** `D2D1_RECT_F`／`UiScalarRange`；`EraserAttributeRect` 属于 Bar（`Bar.EraserAttributeLayout.cppm:16`），由 Bar 侧转换）：
  ```cpp
  UiScalarRange UiCurveSweep(UiCurveSpecClass curve, double phase); // 从当前相位继续到终点时的极值，替代 peak²
  UiScalarRange UiPredictProgressRange(const UiPanelMotion&);       // 面板 0..1 进度在剩余段上的极值
  D2D1_RECT_F UiPanelEnvelope(D2D1_RECT_F panel, D2D1_RECT_F anchor, UiScalarRange progress, const UiPanelFrame* parent);
  ```
- **相位语义**：A 搬入的旧预测按“完整段”取极值（`Bar.WindowGeometry.cppm:66`）；面板包络须按“从实际相位续接到终点”取极值（中途反向时尤其不同，`UI3.Animation.cppm` 约 150）。两种语义都保留、显式命名，各调用点按原语义选择，不能悄悄换语义。
- 迁移对象（7 种现有算法，逐项列出前后差异）：

| 现有 | 位置 | 处理 |
| --- | --- | --- |
| 桌面主栏按段计算 | `Bar.WindowGeometry.cppm:46–91`（A 已移入 UI3） | 作为基准，不变 |
| 橡皮弹层相位网格 | `Bar.EraserAttributeMotion.cppm:43` `ResolveEraserPopupEnvelope`（预览 `Bar.ContentInstance.cpp:1556、1840` 也调用） | 改用 `UiPanelEnvelope` |
| 预览绘制面板 `peak²` | `Bar.ContentInstance.cpp:797–818` | 改用 `UiCurveSweep` + `UiPanelEnvelope` |
| 预览 More `reserveFor` | `Bar.ContentInstance.cpp:3314–3329` | 改用 `UiPanelEnvelope` |
| 主栏宽度 ×1.06 经验系数 | `Bar.RenderLoop.cpp:7846–7847` | 改用 `UiPredictRange` |
| 状态指示器 `EnterPeakScale=1.12` 与自带 Back 曲线 | `Bar.StatusIndicatorModel.cppm:50、90–91、1343–1364` | 曲线副本改用 UI3 Back 曲线（D8）；**`1.12` 是状态指示器的布局预留，不只是包络**，单独评估：若改由曲线极值推导会改变布局，列入差异表交用户确认，否则保留常量并注明来源 |
| 粗细弹窗 | `Bar.RenderLoop.cpp:9474、9535` | 已基于曲线极值，改为调用同一函数 |

- 对每一项，在 `research/envelope-diff.md` 记录迁移前后包络数值；**两档静态数值不足以证明像素不变**，另做逐帧对照：中途反向、父子面板联动、换边、预览相机重置。差异逐项说明；变大或变小的项交用户确认后再保留。预览包络直接决定预览缩放，相机相关差异单列。

## 2. 组件页预览相机（D2）

- `Bar.ContentInstance.cpp` 约 3307–3366：相机的内容宽度与上方预留改用 D1 的面板包络（以及 A 的主栏包络函数的“展开目标”结果），只增不减语义与 `ResetCamera` 行为不变。

## 3. 面板动效提升到 UI3（D3）

- `EraserSurfaceMotion`／`BarAttributePanelMotion`、`ResolveEraserSurfacePose`、`ComposeEraserPose`、`FitEraserSurfacePose`、`ResolveBarAttributePanelFrame`（`Bar.EraserAttributeMotion.cppm:13–129`）移入 UI3，改名 `UiPanelMotion`、`UiSurfacePose`（Resolve／Compose／Fit）、`UiPanelFrame`；Bar 侧用 `using` 别名过渡。
- UI3 的 `:Panel` 分区（`UI3.Panel.cppm`、`UI3.Panel.cpp`）经 UI3 总模块 `export import :Panel` 再导出（`UI3.cppm:16`），产品代码没有调用其中的动效接口（`PanelMotionSpec`／`Retarget`／`Advance`）。处理：删除这套重复动效；若整个 `Panel` 类型也无产品与测试使用，则删除分区并同步移除 `UI3.cppm` 的再导出、`UI3.Panel.cpp` 实现与三处工程登记；**保留 `PanelStack`（`Inkeys.UI.UI3.PanelStack`）的公共导出与 `ui3_panel_stack_tests.cpp`**。删除前全仓搜索确认无引用。

## 4. 换边计划与回弹约束（D4）

- `ResolveEraserSideSwitchDurations`（`Bar.EraserAttribute.cpp:45`）与 `ResolveRecallSideSwitchDurations`（`Bar.RecallAttribute.cpp:28`）及两处换边状态机（含 carry-dt）合为 UI3 `UiSideSwitchPlan`；图形属性（`Bar.GeometryAttribute.cpp` 约 860–870 简化版）改用同一份。
- 回弹峰值约束：`FitEditorPose`（`Bar.ShapeEditor.cpp:99–114`）与图形属性的同类约束合为一份（`UiSurfacePose::FitScaled`）。

## 5. 活动状态累计（D5）

- 主栏推进动画的唯一入口 `AdvanceAnimation`（`Bar.RenderLoop.cpp` 约 4600–4615）已带属性角色标签；增加 `UiActivityAccumulator`（按标签位累计本帧是否在动）。
- 三份清单：推进（约 4687–4814）、收集（约 8185–8222）、预测包络（约 9101–9135，A 已抽进 `PredictMainBarAnimationEnvelope`）改为 `Any(mask)` 加少数非值条件（拖动、spring）。
- 先逐项列出三份清单的差异（`research/activity-lists.md`），区分“有意”与“遗漏”；有意的用标签掩码表达，遗漏的交用户确认后修正。

## 6. 到期唤醒（D6）

- `PageLoadingDeadline`（`UI3.LoadingIndicator.cppm:101`）改名 `UiDeadline`，移到 `UI3.FramePacing.cppm`（或新 `UI3.WakeSignal`），保留 `PageLoadingDeadline` 别名过渡。
- 统一“没有下一次” = `time_point::max()`；提供 `UiEarliest(a, b)`。
- 迁移：图形属性 `ConsumeCarouselWake`／`ConsumeHoldWake`（`Bar.GeometryAttribute.cpp:313`，现用 `{}`）、形状编辑器 `TickToolbarIdle`（`Bar.ShapeEditor.cpp:866`，现用 `max`）、外部帧 `ExternalNextDue`（`Bar.RenderLoop.cpp:7307`，现用 `optional`）、白板控件汇总（`Draw3.WhiteboardControlsHost.cpp:624–636`）。

## 7. settle 与首帧（D7）

- `UiAnimationAdvanceContextClass::ForFrame(dt, speed, settle)` 替代至少 6 处 `{dt, speed, !settleAnimations && UiAnimationEnabled, false}`（ConstructionPrompt、Eraser、Geometry、Recall、`RenderLoop:7496`、`Scene:799`）。
- `UiHoldOnZeroDt(ctx, active)` 替代至少 4 处 `dt ≤ 0` 守卫。
- 翻页 `AdvanceBounds`（`PageControl.cpp:1203–1206`）改用 `FrameAnimationClock`。

## 8. 低优先级（D8、D9）

- 状态指示器改用 UI3 Back 曲线（见 §1 表）。
- 设备丢失判断去重：`IsBarSharedDeviceLost`（`Bar.PresentDecision.cppm:87`）与 `IsDeviceLost`（`PageControl.cpp:1463`）合为 UI3 一份（若 B 已做则跳过）。
- 主题明暗权重过渡对象 `UiThemeLightWeight`：翻页、形状编辑器、预览与主栏一致地渐变（变化时报整面损伤）。

## 9. 不进 UI3（D10）

Draw3 画布调度（层时钟、工作预算、层休眠锁存）；形状编辑器指针预测 `TickPrediction` 与取色器摆放；主栏底部吸附 spring 与业务几何（`:9255–9315` 同相收紧、`ResolveBarThicknessPreviewEnvelope`、`ResolveBarFixedDragEnvelope`）；翻页位图上限与只增策略 `ResolveStableBackingSize`。

## 10. 测试与风险

- 像素：`Bar.EraserAttribute.Test.cpp` 约 2371–2515 的过冲断言、主栏像素基准、`--bar-eraser-offscreen-test`、`--ui3-geometry-attribute-test`、`--ui3-attribute-dirty-test`、`--page-control-hidden-test`、预览相关 headless。
- 每一步只做一类迁移，单独构建与门禁；包络数值差异先记录再改。
- 风险：活动清单（D5）中有意差异被误合并 → 先出差异表、用户确认后再改。

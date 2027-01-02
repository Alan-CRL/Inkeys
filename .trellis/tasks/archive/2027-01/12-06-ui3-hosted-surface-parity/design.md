# 父任务设计：UI3 表面统一帧管线

本文件给出跨子任务的架构与合同；各子任务 `design.md` 只写本表面的接入细节。行号基于 HEAD `ff6bd0a4`，只用于定位，开工时以实际代码为准（每个子任务第 0 步核实）。

## 1. 分层

```
产品层（Bar / PageControl / ShapeEditor / ContentInstance）
  └─ 表面阶段 SurfaceStages：推进、观察、绘制（只写本表面内容，不写规则）
UI3 L4
  ├─ SurfaceFramePipeline：需求分类 → 损伤解析 → 计划 → 受理/重试 → 休眠唤醒（唯一实现）
  ├─ SurfaceLighting：光照推进与损伤（B 遗留的类，A 落地）
  ├─ SurfaceDebugOverlay：调试框状态（B 遗留的 DebugOverlayState，A 落地）
  └─ HoverPressReconciler：悬停/按压状态 → 视觉（B 落地）
呈现适配 SurfacePresenter（宿主提供）：能力声明 + 提交
  ├─ UlwPresenter（桌面主栏、PPT 翻页窗口）
  ├─ Draw3TilePresenter（白板主栏、白板翻页、白板形状编辑器）
  ├─ OverlayPresenter（桌面形状编辑器，现有呈现方式在 E0 核实）
  ├─ TexturePresenter（组件页预览，ImGui 纹理）
  └─ OffscreenPresenter（测试与插件示例）
```

UI3 不认识 Bar（`ui3-layers.md` §2 硬约束不变）：管线只依赖 UI3 自己的 `DirtyRegionTracker`、`VisualDirtyRegistry`、`SurfaceDamage`、`FrameTransaction`、`UiDeadline`。

## 2. 管线合同（A 实现，草案）

```cpp
export namespace Inkeys::UI::UI3
{
    // 推进阶段报告的事实；只报事实，不做分类。
    struct SurfaceAdvanceFacts
    {
        bool advanced = false;        // 动画/面板/成员登记表推进有变化（桌面 needRendering）
        bool progressOnly = false;    // 推进了但登记表确认像素未变（桌面 visualPanelsProgressOnly）
        bool sustain = false;         // 直接驱动（拖动整栏）
        bool renderOnce = false;      // 交互线程强制一帧
        bool fontRegistryCovered = false, fontUncovered = false;
        bool structural = false;      // 布局、面板、缩放、样式、场景投影、尺寸档、重试：整块
        bool settle = false;          // 定格
        UiWakeTime nextDue = UiNoDeadline;
    };

    // 呈现适配的能力声明；差异只能出现在这里。
    struct SurfacePresenterCaps
    {
        bool partial = true;            // 支持局部提交
        bool keepAlivePixel = false;    // 需要 1 px 保活维持节拍（ULW）
        bool deferredAcceptance = false;// 光栅与受理分离（Draw3 图层：光栅结束 ≠ 受理）
    };

    struct SurfaceFramePlan
    {
        enum class Kind { Idle, KeepAlive, Raster } kind;
        SurfaceDamage damage;          // 表面局部坐标；full 表示整块
        RECT present{};                // 呈现范围（含调试框）
        std::uint64_t revision = 0;    // 进入确认链
        bool finalFrame = false;       // 末帧（绿框）
    };

    class SurfaceFramePipeline
    {
    public:
        SurfaceFramePipeline(DirtyRegionTracker&, VisualDirtyRegistry*, SurfacePresenterCaps);
        void BeginFrame(RECT surfaceBounds);                 // 开帧、并入登记表损伤
        void ApplyLighting(const LightDamage&);              // 主光/点光键
        SurfaceFramePlan Plan(const SurfaceAdvanceFacts&, Observe observe); // 分类 + 观察 + 解析
        void Rasterized(std::uint64_t revision, HRESULT);    // 光栅结束（deferredAcceptance 时只记录）
        void Accepted(std::uint64_t revision);               // 真正受理：提交跟踪器/登记表/锁存
        void Rejected(std::uint64_t revision, bool forceFull); // 拒收/取消/失败：保留损伤
        void DeviceLost();
        UiWakeTime NextDue() const;
    };
}
```

分类规则逐条搬自桌面（等价搬移，不改语义）：`PrepareLightingAndDemand`（`Bar.RenderLoop.cpp` 6388–6446）、`RenderFrame` 字号需求（11250–11260）、`CalculateDirtyAndDrawPresent` 损伤段（9295–9310、9862–9980：`registryOnlyNoDamage`、`debugRecolorOnly`、`keepAliveEligible`、`ResolveFrameDamage`）。桌面专用的视口映射、吸附、拖动保留表面、ULW 失败退避留在 `UlwPresenter`/Bar。

## 3. 交互反馈合同（B 实现）

- 输入侧（交互线程、宿主分发、预览输入）只写**状态**：每个可悬停/可按压控件的 `hover` 与 `pressed`（序号或阶段），经快照（白板）或同图（桌面）到达渲染侧。
- 渲染侧推进阶段调用 `HoverPressReconciler::Reconcile(state, parts)`，内部用 `StartButtonHoverVisual`/`StopButtonHoverVisual`/`SetButtonPressedVisual`/`UpdateButtonHoverVisual`，与桌面现有视觉曲线一致。
- 删除：`QueueInteractionVisualFeedback` 中的视觉闭包（保留非视觉用途若有）、`RenderExternal` 的 `feedback` lambda、7 份 `appliedHover_` 对账。
- 交互线程的出帧信号（`renderOnceFlag`、`sustainFlag`）作为状态序号进入快照，渲染侧转成 `SurfaceAdvanceFacts`。

## 4. 修订确认链

`SurfaceFramePlan::revision` → 呈现适配提交 → `Accepted(revision)`/`Rejected(revision)`。Draw3 图层块（C）以层表受理为准；ULW 以事务成功为准；纹理/离屏以绘制成功为准。翻页 `PendingDamage` 返回 `SurfaceDamage`（不再返回 `RECT`）。

## 5. 迁移原则

1. 等价搬移优先：先原样搬进 UI3 并让桌面调用，桌面门禁全绿后再接其他表面（与 B3/B4 同样的两段式，`verify_move.py` 比对）。
2. 每接一个表面就删掉它的旧规则，不保留并行的两套。
3. 呈现差异只进 `SurfacePresenterCaps` 与适配器提交函数；出现“这个表面要特殊分类”的需求时停下来问用户，不在宿主里写分支。
4. 测试只走生产路径；删除测试专用帧分支时把测试改到生产路径。

## 6. 风险

- 桌面主栏帧函数体量大（`Bar.RenderLoop.cpp` 1.1 万行），需求分类与 ULW 逻辑交织：A 必须两段式搬移并用桌面像素基准、调试框自检把关。
- 交互反馈改模式可能改变悬停起止的帧时序：B 用读回比对与实机确认。
- 预览走 ImGui 纹理，整贴纹理时局部只节省 GPU 光栅：仍走同一管线，不做特殊规则。
- 与 D（纹理任务树）共享 `Bar.RenderLoop.cpp`：本树先做，D 剩余实机问题在本树后复核（部分可能随之消失）。

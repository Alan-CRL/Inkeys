# B 设计：悬停/按压对账

## 0. 开工先核实（B0）

- 列全旧模式入口：`Bar.Interaction.cpp` 的 `GetIndependentHoverVisual`（约 4897–4970 及其后）、`StartHover/StopHover/StartMainBarButtonHover/StopMainBarButtonHover/SetButtonPressed`（5062–5122）、`QueueInteractionVisualFeedback`（2158–2194）及悬停提示反馈（约 2197）；渲染侧 `UpdateHoverAnimation`（`Bar.RenderLoop.cpp` 约 4996–5120）；`RenderExternal` `feedback`（7454–7476）；`BarExternalSnapshot` 的 `hoverMembers`/`swatches`/`info`/`toneHover`/`closeHover`/`buttons`/`more`（246–441）。
- 列全新模式 7 处（审计 §3-2）及各自的“状态从哪来、何时对账”。
- 结果写 `research/b0-feedback-inventory.md`：每个控件一行（状态来源、视觉部件、现模式、目标模式、桌面时序）。

## 1. 对象

```cpp
export namespace Inkeys::UI::UI3
{
    struct HoverPressParts { UiPctClass* hoverPct; UiColorClass* hoverFill; IdtAtomic<ButtonHoverStageEnum>* stage; /* 或 ButtonClass& */ };
    class HoverPressReconciler   // 每个控件组一个；只在渲染侧推进阶段调用
    {
    public:
        // requestedHover/requestedPress：本帧状态（-1 无）；返回是否改了视觉
        bool Reconcile(int requestedHover, int requestedPress, std::span<HoverPressParts> parts, bool allowHover);
        void Reset(bool immediate);
    };
}
```

具体形态以 B0 清单定稿：既要覆盖“按钮列表 + 序号”（面板），也要覆盖“单个固定控件 + 阶段”（绘制属性各控件）。

## 2. 状态语义

- 悬停状态 = “指针当前在哪个控件上”（及是否被按压抑制），不再是 Showing/Fading 阶段；淡出阶段由渲染侧视觉自己推进。
- 按下：对账时 `StopButtonHoverVisual(…, immediate=true, preserveVisual=true)` 后 `SetButtonPressedVisual`，与现桌面一致。
- 白板快照：用状态替代阶段数组；桌面同图：交互线程直接写同一状态字段，渲染帧对账。

## 3. 时序差异

旧：交互闭包在 `PostControl` 的渲染线程回调里立即起动画；新：下一渲染帧推进时起动画。两者都在渲染线程，起点最多差一帧。B 用桌面读回比对逐帧核对；若出现可见差异，列表交用户裁定，不擅自补偿。

## 4. 测试

- 宿主离屏用例：属性面板悬停像素变化 + 局部损伤 = 桌面同操作（把父任务 `research/exp-hosted-dirty.patch` 里的场景改成正式用例，按钮坐标用命中点而非 `inhX`）。
- 桌面：悬停进入/离开/按下续接读回逐帧比对改动前快照。
- 变异：对账不调 Stop、按下不保留视觉、白板快照漏一个控件，各应被抓到。

## 开工前复核裁定（2026-12-07，优先于上文）

Q-B1 A：帧首对账（RenderFrame 顶部、白板 RenderExternal 的 updated 块），悬停提示来源同样并入帧首读取，`QueueInteractionVisualFeedback` 整体删除；Q-B2：forcedOverflow 悬停提示缺陷只记录。设计细节按 `research/b0-feedback-inventory.md` 与复核更正（序号+离开方式+按下位的原子请求、`LeaveAndPress`、ColorPicker 内部对账、快照补 forcedOverflow 且列表标识三值、`--ui3-input-worker-test` 入门禁、Scene 按下续接用序号语义）。
权威汇总：`12-06-ui3-hosted-surface-parity/research/prestart-review.md`（§2 统一合同、§5 更正）。

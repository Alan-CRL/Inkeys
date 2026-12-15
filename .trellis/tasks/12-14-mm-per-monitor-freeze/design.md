# 多屏 9 · 设计

## 1. 现状

- `MagnifierHost`/`MagnifierChild` 一组窗口（规格 `IdtMain.cpp:4196-4222`），源矩形 `{0, 0, SM_CXSCREEN-1, SM_CYSCREEN-1}`（`IdtMagnification.cpp:155-161`），排除列表由 Window Service 按 9 个角色重建（`IdtMagnification.cpp:~95-120`）；事务状态机在 `UI/Freeze/Freeze.MagnifierCoordinator.h`，状态在 `Freeze.cppm`。
- Owner 链：`Mag -> DrawpadPresentation -> Drawpad -> PPT/Bar`。

## 2. 方案（开工核对时二选一）

- **方案 A：每屏一组宿主**。每块在场屏一组 `MagnifierHost/Child`（与该屏画布对同步增删），源矩形 = 该屏 `bounds`（物理像素，`right-1/bottom-1` 与现有写法一致），宿主覆盖该屏；排除列表包含所有屏的 Inkeys 窗口（含副屏画布对、副屏白板等新角色）；事务对“宿主组”整体执行（任一失败整体回滚/隐藏）。
  - 前提：同进程多个放大镜控件可同时工作（开工核对先写最小验证：两块屏各一个控件同时 `MagSetWindowSource`，截图确认两屏都更新与冻结）。
- **方案 B：单宿主覆盖虚拟桌面**。宿主矩形 = `virtualBounds`，源矩形同；排除列表同 A。风险：跨两个不同 DPI 屏的单窗口在 PMv1 下的呈现、显示器间空隙区域、性能。
- 选择原则：A 可行则用 A（与每屏画布对结构一致、各屏 DPI 独立）；A 不可行再用 B 并验证混合 DPI 对齐。

## 3. 生命周期

- 定格状态机的 `Request` 扩为对宿主组生效；`PrepareHidden/SubmitFilter/SubmitSource/Invalidate/Redraw/Reveal/Conceal` 逐宿主执行，结果取“全部成功”。
- 显示变化：定格期间拓扑变化 → 先按现有状态机退出定格（保守），再重建宿主组；或在 A 下只重建受影响的屏（若状态机能自然支持）。
- 开关关闭：宿主组只有绘图面所在屏一组。

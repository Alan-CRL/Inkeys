# 实施计划：组件页属性面板编辑

分工（沿用前一子任务，开工时以用户当次指定为准）：Codex `gpt-6.2-sol` High（`service_tier=default`）写码、修复、只读独立审查；Claude 规划、简报、构建、跑门禁、核对与裁定。源文件 UTF-8 BOM + CRLF。每阶段结束：完整构建 `InkeysRepo.sln`（Debug|ARM64）→ 离屏 + headless 门禁 → golden 与 `style2`/上一阶段基线逐字节对比 + trace → 只读审查 → 修复。

## P0 预览面板基础设施（不含具体面板）
1. 预览状态：`openPanel` 与沙盒工具子状态；`Activate` 二次点击开合、与 More 互斥、面板外收起。
2. 命中种类 `PanelItem/PanelSurface/PanelControl` 与 `PanelItemRef`；相机包络加入展开面板外接矩形（先用占位尺寸接口，由各面板阶段提供）。
3. `PreviewPressInput` 身份泛化；`ResolvePanelDrop`、`PanelLayoutModel::Swap`；`ReadPanelLayout` 监视与取消；提交路径 `ApplyPanelLayout` + `queueWrite`；幽灵与跟随提示的面板项扩展点。
4. headless：`ResolvePanelDrop`、`Swap`；宿主测试：既有主栏编辑用例全部不变。

## P1 橡皮
5. 导出插值与映射；抽出视觉部件结构与共享推进/绘制（含灵敏度菜单）；真实面板改用共享函数。门禁：golden/trace 逐字节、橡皮离屏测试全过。
6. 预览接入橡皮面板（布局、视觉、沙盒点击、命中、缝隙、抓起放下、幽灵）。
7. 修复两项遗留问题并加回归测试。
8. `preview.match.panel.eraser.*` 与橡皮拖放用例。

## P2 绘制
9. 新建绘制面板共享模块；从 RenderLoop 搬出布局/推进/绘制（含曲线预览与笔型扩展菜单）；真实主栏改用。门禁同上，额外跑属性脏区测试。
10. 预览接入绘制面板（预览自持 `BarPenPreviewRenderer`），笔型切换粗细列表。
11. `preview.match.panel.draw.*` 与绘制拖放用例。

## P3 形状
12. 抽出 `ResolveGeometryAttributeLayout` 与视觉/绘制共享函数；测字经回调；真实面板改用。门禁同上，额外跑几何离屏测试。
13. 预览接入形状面板（分类按钮克隆、页签、参数行、样式行、沙盒工具状态）。
14. `preview.match.panel.geometry.*` 与形状拖放用例（页签与页内）。

## P4 收尾
15. spec 更新（design §6）。
16. 全量门禁 + golden + trace；最终只读审查；交用户实机验收。

## 验证命令
- 构建：`powershell -NoProfile -ExecutionPolicy Bypass -Command "Remove-Item Env:PATH ...; & ./build.ps1"`（`%TEMP%\inkeys-comp\build.ps1`，ARM64 原生 MSBuild，超时 ≥ 5 分钟）。
- 门禁：`%TEMP%\inkeys-comp\tests.ps1 -Tag <tag>`（5 项离屏 + headless）；golden/trace：`run.ps1 -Tag <tag>` 后与基线 `.bgra` 逐字节对比。
- 已知偶发：属性脏区测试 exit 9（animUnsettled，重跑）、几何 `pin-badge-hold` 3 项时序偶发。

## 回滚点
- P1/P2/P3 的“抽取”步骤（5、9、12）各自独立提交前验证；golden/trace 出现差异先定位，不更新基线。
- 预览接入失败可单独回退该面板的接入，不影响已抽取的共享函数。

## 开工前
- `implement.jsonl` / `check.jsonl` 已列入相关 spec。
- 用户批准最终规划摘要后再 `task.py start`。

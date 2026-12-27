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

## 实机反馈修正（2026-12-01，design §8）

分工：本轮不与 Codex 协作，Claude 规划、写码、构建、跑门禁与自审。源文件 UTF-8 BOM + CRLF。每阶段：构建 `InkeysRepo.sln`（Debug|ARM64）→ 相关离屏 + headless → golden/trace 与上一提交基线逐字节对比。

### Q1 小项
1. F2 重置含面板列表（`Setting.cpp`）+ 宿主测试。
2. F1 去掉面板/子浮层的 `cameraReady` 开合门禁 + 相机同时用例；更新原“相机落定后才展开”的断言。

### Q2 缺陷复现与修复
3. F5 写实栏粗细换序复现用例 → 定位 → 修复（若改实栏，golden/trace 差异须逐项解释，默认顺序下必须逐字节一致）。
4. F6 写清空拖放复现用例 → 定位 → 修复。

### Q3 列表语义（F7）
5. 绘制面板：抓起收拢、放下加入动画、取消原位加入。
6. 形状面板：同上（页签与页内网格）。
7. 橡皮面板：核对并对齐放下项表现。
8. 宿主用例：三面板抓起收拢、放下项不经原位。

### Q4 插入判定与插入线（F3/F4）
9. 面板插入线带行范围；“列表区域 + 按行 + 沿轴最近线”判定；去掉面板 Swap；headless 与宿主用例更新。
10. 颜色网格半高竖线；大尺寸主栏双行流竖线规则（含 2×2 满高）；更新主栏插入缝相关用例。

### Q5 收尾
11. spec 更新（design §8.7）。
12. 全量门禁 + golden 35 + trace 16；交用户实机验收。

回滚点：Q1–Q4 各自可独立回退；Q4 主栏插入线改动与面板判定分开提交。

## 第二轮实机反馈（2026-12-01 晚，design §9）

分工同上一轮（Claude 规划、写码、构建、门禁与自审，不与 Codex 协作）。源文件 UTF-8 BOM + CRLF。

### P1 相机固定（G1/G2/G4/G5）
1. 预览固定向上；删除面板 extent 参与相机、`panelExitExtents`、`reserveEraser`、半时长；引入 `contentWidth/topReserve` 只增不减与 `ResetCamera()`（宿主进入组件页调用）。
2. `overflowTop` 输入、纹理加高、越界区绘制与命中；面板越界补足上方预留。
3. 用例 GA1/GA2/GA3/GA5；改写受影响的旧相机用例。

### P2 水平限位（G3）
4. 三面板传主栏限位工作区（宽于主栏时居中）；用例 GA4。

### P3 橡皮分割线移除（G6）
5. 模型默认与 `Normalize` 剥离；布局/命中/组件页去掉 Divider 分支。
6. 橡皮离屏测试与 headless 更新；golden 橡皮场景逐帧比对，确认差异仅来自分割线后更新基线（其他场景必须逐字节一致）。

### P4 预览交互清理（G7–G9）
7. 绘制：Activate/命中清理、Custom 选中与主题色外圈。
8. 形状：`editorPreview` 输入（隐藏参数/样式行、三行固定高、固定宽）。
9. 橡皮：箭头并入自动粗细、去灵敏度菜单。
10. 用例 GA7/GA8；`preview.match.panel.*` 按 design §9.5 调整。

### P5 收尾
11. spec 更新（design §9.5）。
12. `InkeysRepo.sln` Debug|ARM64 构建；全量离屏 + headless + golden + trace；交用户实机验收。

回滚点：P1–P4 各自可独立回退；P3 改变实栏外观，单独提交。

### 第二轮验证记录（2026-12-01 晚）

- 实施：Claude 写码与自审（未与 Codex 协作）。P1–P4 全部实现，测试同步改写：形状像素对照改为结构断言 `preview.geometry.editor-preview.*`；绘制/橡皮像素对照只保留上方展开、菜单关闭状态，面板被限位（小尺寸绘制、大尺寸自定义橡皮顺序）时改为 `.limited-to-bar` 断言；相机相关用例改为“开合全程缩放、裁框、主栏、锚点逐帧不变”。
- 门禁：`InkeysRepo.sln` Debug|ARM64 构建通过；`--ui3-host-offscreen-test` 1018 项 0 失败；`--bar-eraser-offscreen-test`、`--ui3-geometry-attribute-test`、`--ui3-attribute-dirty-test`、`--ui3-shape-editor-test` 全过；headless 0 失败。
- golden（对 `fb-final`）：35/35 场景中只有 `bar-eraser-attr-light-100` 改变，差异 51 像素全部位于 x=405 的一列（被移除的可移动分割线），其余 34 场景逐字节一致；新基线 `Build/ui3-golden/r2-b`。trace 16/16 逐字节一致。
- 行为附注：实栏橡皮面板在倒转方向（向左展开）时，动作组整体保持 Clear/Automatic/Palm 顺序位于外侧（以前 Clear 被两条分割线单独隔在中间）；默认面板宽度仍为 408 DIP。
- 未完成：用户实机验收（组件页固定视角、面板越界覆盖标题、三面板限位与交互清理、橡皮分割线移除后的实栏外观）。

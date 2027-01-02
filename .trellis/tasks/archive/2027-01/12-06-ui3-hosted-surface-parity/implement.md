# 父任务执行计划（集成与收尾）

子任务各自的 `implement.md` 管本表面；本文件只管顺序、跨子任务门禁与收尾。

## 顺序

A → B → C →（A+B+C 合并实机）→ D → E → F → 父收尾。严格串行：A、B、C、D、F 都改 `Bar.RenderLoop.cpp` 或 `Bar.Interaction.cpp`，D、E、F 都依赖 A 的管线与 B 的对账对象。每个子任务授权后单独提交（代码＋规范一次、任务记录一次，与纹理任务树相同），子任务保持 in_progress，整棵树收尾时一起归档。

## 跨子任务门禁

- 每个子任务结束：本子任务门禁 + 桌面主栏像素基准与调试框自检（防止桌面回退）。
- C 结束：A+B+C 合并后用户实机（U1、U2 复现步骤）。
- 父收尾：IdtMain 中全部 `--draw3-*`、`--ui3-*`、`--page-control-hidden-test`、`--bar-eraser-offscreen-test` 等（基准、benchmark 除外）+ headless `--all`，Debug 与 Release 各一次；开窗自检先问用户。

## 父收尾步骤

- [ ] 检索验收：按 `ui3-layers.md` §7「判定方法」逐条检索全部表面代码，结果写 `research/final-grep.md`。
- [ ] 最小离屏宿主测试（R6）在最终树上通过。
- [ ] 全量门禁 Debug + Release。
- [ ] 用户实机：六个表面（桌面主栏、白板主栏、PPT 翻页、白板翻页、形状编辑器、组件页预览）红/绿框、悬停、光影、动画。
- [ ] 规范定稿：`ui3-layers.md` §7 的“存量分叉”改为“已全部删除”，模块表与宿主合同同步。
- [ ] 提醒用户：纹理任务树 D（`12-04-texture-d-ui3-animation`）剩余实机问题复核；纹理任务树 §11.3 四项；第3步集成待验项（Win7、WARP、兆芯、ULW、x64）。
- [ ] 归档 A–F 与本父任务（提交需用户授权）。

# 多屏 4 · 执行计划

1. 开工核对：§1 列出的全部入口按当前代码复核；统计 `kDefaultDeviceKey` 生产使用点并分类（取当前设备 / 遍历全部设备 / 兼容读入）；决定分组方案 A/B 与设备表位置；写入 `design.md` 修订。
2. 基线：构建并跑单屏回归（Draw3 相关 headless 专项 + `--draw3-hidden-test`、`--draw3-history-raster-test`、页面/白板/PPT 相关自检），保存结果作对照。
3. 设备表 + 机械替换（零行为变化），跑单屏回归与基线比对。
4. `RenderItemState` 设备维度与页级顺序（条件原稿、识别回找）。
5. journal 分组（A 或 B）+ 撤回/重做/移动中撤回/热前像适配。
6. 全设备清空与跨清空撤回。
7. 不在场设备语义。
8. `AppendGroupedStrokes`、`TransformDeviceContent` 入口。
9. 无窗口测试（prd 验收所列）。
10. 构建；单屏回归与基线一致；新增测试通过。
11. 自审 → Codex 复审（重点：撤回/重做顺序、条件原稿跨设备、热前像令牌）→ 修复 → 树快照；勾选验收。

门槛：第 10 步单屏回归不一致不得进入子任务 5（父 `implement.md` §6）。

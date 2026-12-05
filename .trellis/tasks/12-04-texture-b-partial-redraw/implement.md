# B 执行计划

前置：A 已完成并通过门禁。读本任务 `prd.md` → `design.md`，父任务 `handoff.md` 与 `research/findings.md` §11–§13。命令见父任务 `research/tooling.md`。

## 步骤

- [ ] B0 基线：A 完成后的树构建 + 门禁，存快照 `texture-b-base`。核实白板主栏现有主光落点（design §5.2“先核实”），结论写入本任务 `research/`。
- [ ] B1 UI3 损伤契约与帧损伤解析（design §1、§3 的 UI3 部分）+ headless 单测。
- [ ] B2 桌面主栏与 PPT 翻页改用 `ResolveFrameDamage`；调试框收口（§6）。桌面门禁全绿（像素基准、调试框、`--page-control-hidden-test`、`--ui3-host-offscreen-test`、`--ui3-attribute-dirty-test`），存快照。
- [ ] B3 观察段原样抽成 `ObserveBarVisuals`，桌面原位调用；桌面门禁全绿，存快照。
- [ ] B4 宿主主栏调用观察段 + 解析，`HostedBarFrame::damage`，`FrameTransaction` 按损伤裁剪；处理非宿主外部帧分支（design §3 末条）。
- [ ] B5 `BarPageSurface`／`WhiteboardPages` 接 `SurfaceDamage`；控件批次拆成“准入信号 / 光栅判定 / 三种收尾”（design §4），三块各自判断重画；拒收保留损伤与待受理命中。
- [ ] B6 Draw3 局部更新（design §2：按纹理已绘修订与坐标映射，历史完整才合并损伤，否则整块；绘制回调收到实际请求区），DComp 与手动合成；读回比对覆盖缩后再扩、连续拒收、顺延、只移位、开关调试框；变异：只用本帧损伤、忽略映射变化，各应被抓到。
- [ ] B7 光照统一（§5.1）：删除重复公式与比较，`SurfaceLighting`；宿主主栏、翻页、形状编辑器迁移。
- [ ] B8 光照域与主光规则（§5.2）：域化读取／发布／订阅／注销与环境退出清理；白板在平移确定后发布；形状编辑器按所在环境订阅；`ReadMainBarLightingInput` 检查按钮真实可见性；预览按沙盒工具定主光；提取桌面接触抑制的通用部分给白板与预览共用。工具按钮恒在主栏上，不加主光回退规则。
- [ ] B9 收尾门禁：Debug 与 Release；全量门禁；白板窗口自检 PNG 逐张看（红框只覆盖变化区域、无残影、光源正确）。
- [ ] B10 规范更新：`ui3-layers.md`（局部更新与按纹理已绘修订合并损伤）、`ui3-render-diagnostics.md`（UI3 调试框与帧损伤解析）、`rendering-and-ui.md`（表面损伤契约、光照域与主光规则）、`whiteboard.md`（白板光照域）。
- [ ] B11 独立审查：Claude 读 diff → Codex（Sol High，read-only）→ 修复；用户实机（白板主栏与翻页观感、三处光源）。

## 回滚点

B2、B3 各自存快照；B4 起出问题可回到 B3 快照（桌面已稳定）。光照（B7–B8）与局部重画（B4–B6）互不依赖，可分别回退。

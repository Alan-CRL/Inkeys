# A 执行计划

前置：读本任务 `prd.md` → `design.md`，父任务 `handoff.md` 与 `research/findings.md` §0–§12。构建与自检命令见父任务 `research/tooling.md`。

## 步骤

- [x] A0 基线：在当前树上 Debug|ARM64 构建，跑一次门禁（见 tooling.md“A 门禁”），记录基线结果与已知环境失败，存为树快照 `texture-a-base`。
- [x] A1 UI3 容量策略：新建 `UI3.SurfaceCapacity.cppm`（design §2，两轴独立、idle 不取整、`maxExtent` 截断），登记三处工程文件；headless 单测（三种策略、滞回、审核给出的 128↔129 抖动例、饱和、上限截断）。构建 + headless。
- [x] A2 层块策略接线：`LayerTile` 增加策略字段（design §3）；`ResolveTileCapacities` 改调 `ResolveSurfaceCapacity`；删除 `ResolveLayerCapacity` 与 `ResolveEraserCursorLayerCapacity`；光标层、形状编辑层、白板控件设置策略（主栏块暂时 Dynamic，A4 再切 Viewport）。更新旧容量断言期望值。构建 + `--draw3-hidden-test`、`--draw3-layers-test`。
- [x] A3 包络搬移（只搬桌面，不接宿主）：`UiPredictRange` 等移入 UI3（design §4.1）；`PredictMainBarAnimationEnvelope` 原样抽出（§4.2），桌面改调用。**单独构建、单独跑桌面门禁**（`--ui3-idle-capacity-test`、`--ui3-host-offscreen-test`、`--ui3-bottom-dock-transition-test`、headless 全量），全绿后存快照 `texture-a-envelope-desktop`。新增 `UiPredictRange` 与旧 lambda 一致性单测。
- [x] A4 宿主接包络：核对并补齐宿主路径的预测前置继承；`HostedBarFrame` 增加 `reserve`／`animating`；`WhiteboardControlsHost` 写入主栏块；主栏块切 Viewport。核对 `hosted->bounds` 与桌面视口口径。构建 + `--draw3-whiteboard-window-test`（开窗自检，先问用户是否在用机）+ `--draw3-hidden-test`。
- [x] A5 形状编辑层单块（design §5）。构建 + `--draw3-shape-focus-hidden-test`、`--ui3-shape-editor-test`、`--shape-editor-native-input-test`、`--draw3-hidden-test`；新增“大包络 1 块、每次更新 Draw 一次”断言。
- [x] A6 备用纹理轮换（design §6：受理后才交换所有权；DComp 与手动合成）与诊断计数。先写 §6.6 的读回用例（含延迟消费、拒收与画布交错），据结果决定一级或两级延迟。构建 + `--draw3-layers-test`、`--draw3-hidden-test`、`--draw3-ulw-pipeline-test`。变异：在 `ApplyLayer` 时就交换所有权、去掉“拒收时还回备用”、去掉“容量相等才复用”，各应被抓到。
- [x] A7 对齐临时纹理复用（design §7）。构建 + 激光相关自检（`--draw3-laser-resources-test`）与新增像素一致断言。
- [x] A8 末帧不多提交（design §8：含无像素变化的休眠推进）。构建 + `--draw3-layers-test`、`--draw3-hidden-test`；断言无空提交、停止唤醒、休眠后容量收缩；变异：去掉休眠推进应被抓到（层持续唤醒）。
- [x] A9 收尾门禁：Debug 与 Release 构建；tooling.md“全量门禁”；逐张看白板窗口自检输出的 PNG（蓝框贴合，参照记忆“外观要抓图验收”）。
- [x] A10 规范更新：`.trellis/spec/native-desktop/ui3-layers.md`（容量策略、备用纹理、末帧）、`draw3-cursors.md`（橡皮层容量不再按烘焙档）、`shapes.md`（编辑层单块）、`rendering-and-ui.md`（UI3 容量策略与包络模块）。
- [x] A11 独立审查：Claude 逐行读 diff → Codex（Sol High，read-only）审查 → 修复；然后交用户实机（桌面与白板蓝框）。

## 回滚点

每步结束存树快照（`git write-tree` 临时索引，不提交，登记到工作目录 `snapshots.txt`）；A3 失败可整体回退到 `texture-a-base` 再重做，不影响 A1–A2。

## 实施记录（2026-12-04）

- A0：基线 9 项自检与 headless `--no-window` 全部通过（418 s）。
- A1：`UI3.SurfaceCapacity.cppm`（`Inkeys.UI.UI3.SurfaceCapacity`）含 `ResolveSurfaceCapacity` 与 `SurfaceCapacityMaxExtent(featureLevel)`；headless `SurfaceCapacityPolicies` 替换旧 `LayerCapacityBucketsAndIdleShrink`。
- A2：光标只有橡皮精灵用 Dynamic（`EraserGripCircle` 未被使用，圆点／矩形光标尺寸随设置固定，按 Fit）。旧单测 `TestEraserCursorLayerCapacity` 随函数删除。分层自检中“红绿框与蓝框”用例原靠 2 的幂保留 64×64 容量，改为 Viewport（动画中、包络 64×64）保持原意图。
- A3：偏离 design §4.1 一处——`BarWindowViewportController` 未搬入 UI3。它的通用部分（动画中只扩、末帧收回）已由 `SurfaceCapacityPolicy::Viewport` 承担；剩余逻辑（已提交视口随窗口直移平移、贴边夹回布局范围）只属于桌面窗口，搬过去还要连带移动一组窗口矩形工具函数。纯函数 `UiScalarRange`／`UiResolveSegmentRange`／`UiResolveAnimationRange`／`UiResolveAnimatedRect`／`UiPredictRange` 在新模块 `UI3.AnimationRange.cppm`，`Bar.WindowGeometry.cppm` 用原名别名并 `export import`。`PredictMainBarAnimationEnvelope` 原样搬出（整段少一级缩进，diff 较大）；面板继承同步抽成 `SyncMainBarPanelInheritance`，桌面与宿主共用。
- A4：宿主在测量前同步面板继承；`HostedBarFrame::reserve` = bounds ∪ 预测包络（仅动画中），`animating` = 活动且非 settle；主栏块 Viewport，翻页块 Dynamic。
- A8 实现方式：`ResolveTileCapacities` 的 idle 取“已休眠或本帧为末帧”，动态容量的收缩随末帧一起提交；无像素变化的末帧由 `LayerTable::AdvanceIdleLatch` 推进休眠（`!any` 时与受理后未变化的层都推进）。
- A6 结论：采用**一级延迟**（受理后换下的 surface 立即作备用）。理由：备用只会是已被受理的 Commit 换下、不再挂在任何 visual 上的 surface，它的更新只在之后的 Commit 才可见；拒收后整树重建，`DropRetired` 放弃暂存。读回用例只能核对候选内容（离屏无法读 DWM），DWM 实际时序待用户实机（主栏动画、形状拖动有无闪旧帧）。
- 变异验证（全部被抓到）：在 `ApplyLayer` 就交换所有权、手动拒收不归还、不看容量复用、去掉休眠推进；审查后补：去掉 `UpdateLayerSleepFrames` 内的推进、手动候选直接写屏上纹理。

## 独立审查（Codex，2026-12-05）

`gpt-6.2-sol` high、`service_tier=default`、只读，报告 `research/review-a-codex.md`；结论“修复后交付”，3 阻塞 4 重要，逐条核对后处理：

1. 阻塞｜Dynamic 两次解析结果不同（休眠中变大先扩 1.25 倍、第二次按 idle 贴合；小尺寸取整后“减半收”又收到更小），预绘纹理与提交容量不一致——属实。改为幂等规则：idle 先判定精确贴合；收缩收到与扩容相同的余量且仅在余量更小时收。headless 补任意输入两次解析相同的穷举断言。
2. 阻塞｜随笔宽变化的圆点光标漏接 Dynamic（R2）——属实。`Circle`／`Rectangle` 改 Dynamic，箭头与笔图标仍 Fit；规范同步。
3. 阻塞｜手动合成在输出受理后才扩 `manualSpares`，`bad_alloc` 会让已提交层表与像素来源不一致——属实。备用槽改在提交前（异常保护区内）扩好，受理后只移动引用、只收缩。
4. 重要｜画布限帧期间的上层循环也只在 `HasChanges` 时提交，漏掉休眠推进——属实。推进并入呈现器 `UpdateLayerSleepFrames`（所有调用方生效），去掉单独入口；A8 用例改为在提交前断言已休眠。
5. 重要｜宿主预测包络在平移前按布局裁剪——属实。宿主不裁剪（只取尺寸），桌面不变。
6. 重要｜`SetLayerTree(false)` 撤下全部上层时对齐临时纹理不释放——属实。在该分支释放，并在光标撤下用例断言。
7. 重要｜测试漏洞：手动拒收用例改为结构断言（拒收当刻屏上纹理不变、归还的候选不是屏上纹理）；形状编辑“场景只画一次”未改——`DrawLayerTile` 每次只调用一次 `Draw`，A5 的改动点是块数，块数加光栅次数断言已覆盖，不为此给 `ShapeEditorSurface` 增加公开计数接口。

## 实机验收（2026-12-05，用户）

- 结论：效果正确，基本通过；授权提交 A。开窗自检 `--draw3-whiteboard-window-test` 未跑，由用户实机替代。
- 用户问：形状编辑层在近乎静止时纹理由大变小，会不会小卡顿。说明：末帧按 Dynamic 收回贴合尺寸（新建一块纹理并整块重画一次，随末帧提交），开销约等于拖动时的一帧，发生在画面不动时；走走停停时一次停顿前后最多多建 2–3 次纹理，耗时未在本机实测。**用户裁定：先不改动**（备选方案“休眠满 300–500 ms 再收”留作以后，需要时再做）。
- 用户观察：白板控件红框始终整块、没有绿框。说明：控件三块每批整块重画、宿主把红框写成整块、末帧标记由宿主与层锁存两套判断，属于 B 的范围（B3、B4、B6、B12）。**用户裁定：交给 B**。

# 合并 refactoring/drawpad-ui 到 refactoring/draw

## Goal

把 UI3 组件库分支 `refactoring/drawpad-ui` 合入 Draw3 分支 `refactoring/draw`，保住两侧已交付的行为，为中期重构第3步提供统一基线。本任务只做合并、冲突解决与验证，不推进第3步的多画布与窗口架构改造。

## 基线

| 对象 | 提交 |
| --- | --- |
| `refactoring/draw`（合并目标） | `d81b8400` |
| `refactoring/drawpad-ui`（合入） | `1406fd97` |
| 共同基点 | `7047db94` |

背景资料：父任务 `research/Inkeys-Draw3-与-Drawpad-UI-合并早期调查-2026-11-30.md`（早期预演，行号已过时），以及同目录的 C3 与第3步需求文档。

## Requirements

- 以 UI 侧的 UI3 宿主、帧事务与组件库结构为基底，把 Draw 侧新增行为接进去，不按文件择一边。
- 保留 Draw 的教学安全模式故障记账：真正提交成功才清失败计时；主动延后或放弃既不算成功也不算失败；共享设备丢失单独走设备恢复计数；宿主注销或隐藏时清除失败状态。
- 主栏共享策略 `ResolveMainBarPresentation` 补上两个显式输入：`laserVisible`（只有激光时也算有可见内容，不折叠选择态主栏，但“清空墨迹”仍只看墨迹）和 `freezeSupported`（放大 API 不受支持时只禁用 Freeze，不影响可见性与 A2 布局）。组件模块不依赖 Draw3 头文件；设置页预览按默认值（无激光、受支持）处理。
- 不恢复 UI 侧已迁为模块的旧头文件引用（`Bar.PresentDecision.h`、`Bar.Presentation.Source.h`、`Bar.InteractionWorker.h`、`StartupPlacement.h` 等）。
- 配置合并两侧行为：Draw 的旧呈现/输入/加速键迁移与退役键清理，UI 的紧凑布局和面板列表缺失保护。
- 两侧测试入口（`--fatal-watchdog-only`、`--visual-dirty-only`）与设置页断言都保留。
- Trellis 记录按内容合并，不整份择边。

## 冲突解法（15 个文件）

| 文件 | 解法 |
| --- | --- |
| `Bar.RenderLoop.cpp` | 采用 UI 的 include 列表，补回 `Helper.Fatal.h`；Draw 的 5 处 `UiBar` 记账已自动合入并核对位置 |
| `Bar.Button.cpp` / `Bar.MainContent.cpp(m)` | 采用 UI 的共享策略，新增 `laserVisible`、`freezeSupported` 两个带默认值的输入 |
| `SelectionOverlay.cpp` | 保留 UI 帧目标、宿主所有权与 `UI3::` 注销顺序；移植 Draw 的 `UiSelection` 记账与 `std::atomic<std::shared_ptr>`；`Bar.PresentDecision.h` 改为 `import Inkeys.UI.Bar.PresentDecision;` |
| `Whiteboard.cpp` | 采用 UI 帧事务；`ulwFailed` 移到提交 lambda 外，资源确保失败补 `UiWhiteboard` 记账 |
| `IdtMain.cpp` | 采用 UI 引用，补回 `Helper.Fatal.h` |
| `Other.Config.cpp` | 两侧逻辑并存 |
| `Setting.Controls.cpp`、`animation_tests.cpp`、`setting_design_tests.cpp` | 两侧并存（设置测试按 Draw 的 `AppearanceAnimation` 分区，加 UI 的 `uiSize` 断言） |
| 3 份 `native-desktop` 规范、父任务 `prd.md` / `task.json`、`workspace/codex/index.md` | 按内容合并 |

## Acceptance Criteria

- [x] 无冲突标记；冲突文件保持原有 BOM 与换行。
- [x] `InkeysRepo.sln` `Debug | ARM64` 构建成功（0 错误；首次构建遇到 `LNK1104` 打不开输出的 `Inkeys.exe`，没有进程占用，原样重跑通过）。
- [ ] `InkeysHeadlessTests` 全部通过：完整运行 3 项失败，均在窗口合同用例中（见下方“验证记录”），判断与合并无关。
- [x] Inkeys 隐藏自检通过：选定 41 项全部通过（`--config-boundary-test` 修正 UI 侧遗留的过期断言后通过，见下方）。
- [x] i18n 20 份语言文件键集合一致（各 1135 键），`Scripts/i18n.ps1 check` 退出码 0。
- [x] 合并已提交为 `10db0ee2`（2026-12-02 经用户授权，SSH 签名，未 push）；`settings-component-editor.md` 已记录主栏共享策略新增的两个输入。

## 验证记录（2026-12-01）

- **无界面测试**：完整运行 3 项失败：`window: promote ppt does not activate`、`window: reshow ppt does not activate`、`window: closing minimized whiteboard clears iconic anchor without restoring canvas`。`--window-contract-only` 单独连跑两次，失败的是 `topmost restore raises the complete owner tree again` 与上面最后一项，两条 PPT 激活失败没有复现。后两项在 C1、C1.3、B2、C1.4 的记录中均为基线既有项（依赖桌面竞争置顶窗口、前台状态）。`Inkeys/Inkeys/Window/` 与 `window_tests.cpp` 在合并结果中与 Draw 基线逐字一致，UI 侧没有改过。Draw 基线的产物已被覆盖，没有做同机对照。
- **`--config-boundary-test`**：失败在 `stage=taskbar scale device defaults`（`IdtMain.cpp` 中 `UseTaskbarHeightAsScaleBase.load() != defaultMode`）。断言要求默认值随设备变化（大屏 1、其他 0），但 UI 的 `de0f5e5b`（小尺寸模式）按规范把默认值统一改为 1，没有同步更新这条测试。UI 基线的构建上同样失败；Draw 基线（`12-01-draw3-pen-up-tail-rebalance` round3）通过。定位时临时加的行号打印已还原并重新构建。2026-12-02 经用户同意，在测试侧把 `defaultMode` 改为恒为 1（保留大屏/非大屏两次循环，用来确认与设备无关），产品代码不变；重新构建后连跑两次通过，后续阶段全部 PASS。
- **隐藏自检通过项**：UI3 离屏宿主、属性脏区、输入工作线程、形状编辑、几何属性、底部停靠过渡、工作区居中、空闲容量、橡皮离屏、形状编辑原生输入、形状工具状态、状态模式、分页与白板背景隐藏窗口、Freeze 资源生命周期、i18n 区域、设置纹理恢复、字体生命周期、业务取消、崩溃过滤生命周期、笔宽生产路径，以及 Draw3 的 hidden / eraser hidden / 辅助资源生命周期 / 形状焦点 / 接触测量 / 渲染提交失败 / PPT 完成投递与当前页重试 / 页面概览 / 瓦片就绪 / 平移滚动与位移 / 白板图案与存储 / ULW 流水线 / 形状核心 / 设备策略 / 画布调试 / 手掌橡皮 / 笔宽。

## 最终集成待验（不在本任务执行）

实机：组件布局排序重启后保留；形状浮层打开、关闭与选绘切换不闪烁；白板冷翻页和平移时背景一致；PPT 翻页不提前退旧窗；教学安全模式不误判、真实故障能触发保护且墨迹可恢复；只有激光时选择态主栏不折叠、清空不清激光；放大 API 不可用时 Freeze 按钮禁用但布局不变。两侧既有的 Win7、WM_POINTER、兆芯等待验项仍保留在父任务清单中。

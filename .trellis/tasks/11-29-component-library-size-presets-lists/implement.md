# 实施计划：组件库分尺寸预设与属性面板列表

路径相对 `Inkeys/Inkeys/`。源文件改动保持 UTF-8 BOM + CRLF；Git Bash 下不要用 `sed -i` 改源码。

## P1 配置与面板模型（纯数据，先行）

1. `Other/Other.Config.cppm`：新增 `BarButtonId::Redo`；`MakeDefaultCompactFixedButtonsA1/A2`；`UI.Bar.CompactFixedButtonsA1/A2`；`UI.Bar.Panels.*` 11 个 `ConfigSequence<std::string>`；`BarLayoutConfigValues` 扩字段；`GetBarLayout/ReplaceBarLayout` 与 `GetPanelLayout/ReplacePanelLayout`。
2. 新增 `UI/Bar/Bar.PanelLayoutModel.cppm`：`PanelListId`、`DefaultList`、`Normalize`、`Move`、`CanPlaceOnMainBar`；形状 key 默认值取自 `ShapeCategoryCatalog()` 的同一数据源（避免两份清单漂移，必要时把 key 列表抽为共享常量）。
3. headless：新增 `panel_layout_model_tests`（排列合法、缺项/重复/未知/跨页 → 该表回默认、`Move` 边界、`CanPlaceOnMainBar`）；配置读写往返用例。

回滚点：P1 独立，不影响运行行为。

## P2 主栏分尺寸

4. `Bar.LayoutModel.cppm`：`FromConfig/ToConfig/Reset` 加尺寸参数；必需集合按尺寸；Compact 缺失时从大尺寸派生（Recall 后插 Redo）。
5. `BarButtonSetClass`：注册 Redo 为小尺寸 A1 布局实体；已提交快照存完整五字段；`ReadBarLayout/ApplyBarLayout` 按当前 `SizeMode`；`SizeMode` 变化走布局重载。
6. 小尺寸 Redo 实体化：`Bar.Button.cpp` 去掉小尺寸伴随注入与 `Redo,Recall` 交换；`Bar.ContentInstance.cpp` 去掉编辑槽合并；`Bar.MainContent.cpp` 投影保持 `RecallChrome` 语义。
7. 测试：`bar_layout_model_tests`（两种尺寸各自严校验、派生、互不影响、Reset 只动当前尺寸 A 区）、`ui3_list_layout_tests`（删除交换后的小尺寸顺序）、`recall_attribute_tests`（合同不变）、`Bar.Host.Test.cpp` 中两种尺寸的预览与拖动用例（Redo 在小尺寸可独立排序、大尺寸不可见于模型）。

回滚点：P2 风险最高的是第 6 步；若破坏大尺寸撤回弹窗或命中，先回退第 6 步再定位。

## P3 橡皮属性

8. `Bar.EraserAttributeLayout.cppm` 按 design §4.3 接入 `Sizes/Actions`；`Bar.EraserAttribute.cpp` 从 `ReadPanelLayout()` 取值，变化时重求布局。
9. 测试：`eraser_attribute_tests` 增加非默认顺序（Clear 在末位仍对齐橡皮按钮、Divider 移动、小尺寸灵活分割线省略规则、reversed），默认顺序断言保持原值。

## P4 形状属性

10. `Bar.GeometryAttribute.cpp`：`categoryList_` 与页签按 `Pages` 和各页列表重排；页签点击按语义值。
11. 测试：`Bar.GeometryAttribute.Test.cpp` 增加页签重排、页内重排后的网格顺序、打开时跳到当前工具所在页；原默认用例不变。

## P5 绘制属性

12. 先核实 `Bar.Interaction.cpp` 中颜色/粗细/笔型的命中是否依赖字面坐标；再在 `Bar.RenderLoop.cpp` 按 design §4.1 改成槽位查表（颜色、笔型、粗细三处）。
13. 测试：新增离屏用例断言非默认顺序下按钮矩形落在对应槽、命中对应 ID、激光笔 3 槽位置、`Adjust` 移位后小三角位置与点击行为；golden 默认顺序像素不变。

## P6 收尾

14. 规格更新：`configuration-i18n-and-assets.md`（分尺寸 A 区、Redo、Panels 合同与矩阵）、`settings-component-editor.md`（预览按当前尺寸、小尺寸 Redo 独立）、`eraser-attributes.md`、`shapes.md`；绘制面板如无专门 spec，记入 `rendering-and-ui.md` 相应段。
15. 全量门禁（见下）后交用户实机：手改 `config.json` 中各列表顺序与切换大小尺寸验证。

## 验证命令

- 构建：`InkeysRepo.sln`，`Debug|ARM64`，ARM64 原生 MSBuild，超时 ≥ 5 分钟（脚本 `%TEMP%\inkeys-comp\build.ps1`，不存在则按同法重建）。
- headless：`InkeysHeadlessTests`（含新增 `panel_layout_model_tests`、`bar_layout_model_tests`、`eraser_attribute_tests`、`recall_attribute_tests`、`ui3_list_layout_tests`）。
- 离屏：主栏宿主测试、几何测试、橡皮测试、属性脏区测试、UI3 golden（默认顺序须与基线一致）。自检参数用 `& exe | Out-File`，避免误启动产品。
- 属性脏区测试偶发 exit 9（animUnsettled）重跑即可，几何测试 `pin-badge-hold` 3 项为已知时序偶发。

## 开工前检查

- `implement.jsonl` / `check.jsonl` 已列入相关 spec。
- 用户批准最终规划摘要后再 `task.py start`。

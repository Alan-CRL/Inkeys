# B0：白板主栏主光现有落点核实（2026-12-05，基线 `b0d7f94d`）

结论：**白板主栏的主光现在已经落在当前工具按钮上**；隐藏主按钮只作为坐标基准，不会被点亮（白板里没有“无对应工具”的模式）。B8 需要补的是“按钮真实可见性”检查与测试覆盖，不是改落点规则。

## 代码路径

1. 宿主帧：`Bar.RenderLoop.cpp` `RenderExternal` 约 7489 `frame.stateMode = inputs->tool.StateModeSelect`（白板环境自己的工具状态）；约 7542 调 `ResolveMainBarFrameLightingInput(&owner_, stateMode, …)`。
2. `ResolveMainBarFrameLightingInput`（`Bar.Main.cpp` 148–197）：工具 → 锚点 ID（笔→Draw、橡皮→Eraser、形状→Geometry、选择→Select、穿透→Pierce，其余→MainButton）；所需锚点不可用时退到锚点 0（主按钮）。
3. 锚点来自 `owner_.mainLightingInput`。宿主分支（约 7447）把它换成 `ReadMainBarLightingInput(&owner_)` + 宿主光标样本。
4. `ReadMainBarLightingInput`（`Bar.Main.cpp` 109–146）：
   - 需要 `superellipseMap[MainButton]` 存在（白板主栏保留了隐藏主按钮作布局锚点），锚点 0 = 主按钮左缘中线。
   - 工具锚点 = 主按钮原点 + 主栏偏移 + `barButtonSet.preset[p]->button.x/y`，**只判断 preset 指针非空，不判断按钮是否可见**（例如隐藏的 Pierce 停在 Freeze 槽位时仍会报“可用”，见 `Bar.MainContent.cpp:444 AnchorHiddenButton`）。
5. 白板工具状态只有笔／橡皮／形状／选择（`IdtClickThrough` 只在隐藏自检里切换，`Draw3.HiddenWindowTest.cpp:4082`），四种都映射到固定段里恒可见的官方按钮，所以现状白板主光 = 当前工具按钮，不会退到隐藏主按钮。

## 组件页预览

`Bar.ContentInstance.cpp` 约 3527–3535：遍历主栏取**第一个可见的非分隔按钮**作为主光锚点（`inhX + w/2`，按钮中心），与当前工具无关——这是 B8 要改的（按沙盒 `ToolMode()` 找对应且可见的按钮）。

## 对 B8 的影响

- 白板：保留现有落点规则；主按钮锚点按实例策略 `showMainButton` 提供（白板为假，不借隐藏主按钮）。工具按钮**不加**可见性检查：桌面主栏折叠时工具按钮不可见，加检查会让桌面主光改落主按钮，违背“桌面保持现状”；白板四种工具按钮恒可见，不受影响。
- 坐标口径：`UiShapeClass::x` 存的是中心（`PlaceShape` 设 `x = left + w/2`），所以主栏锚点与预览锚点（`inhX + w/2`）都是按钮中心，口径一致。（初稿误写为“左缘”，2026-12-05 更正。）
- 运行时确认（测试或日志）放在 B8 新增断言里完成；B0 只做代码核实，未改代码。

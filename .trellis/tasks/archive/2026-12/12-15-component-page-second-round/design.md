# 组件页第二轮 · 技术设计

路径基准 `Inkeys/Inkeys/UI/`。事实与行号见 `research/current-state.md`。

## 0. 原则

- 只改完成需求所必需的代码；实栏（桌面、白板）行为除 R3 颜色排列外不变。
- 源文件保持 UTF-8 BOM + CRLF；不用 `sed -i` 改源码。
- 临时诊断只走日志通道（不建控制台、不写 stdout），修复后全部移除。

## 1. R1 列表伸到底边，主栏浮在上方

### 1.1 列表尺寸（`Setting/Setting.cpp` 组件页分支）

- 列表下缘改为正文窗口外框底边：`libraryBottom = contentWindow->Pos.y + contentWindow->Size.y`，`libraryHeight = floor(libraryBottom − libraryTop)`（`libraryTop` 仍按外层未滚动位置计算）。与右缘伸到窗口右缘的现有做法对称；开 child 前已有的 `PushClipRect(parentClip.Min, outer.Max)` 已覆盖到外框底边。
- 列表内容底部留白由固定的 `WindowPadding.y` 改为 `WindowPadding.y + max(0, libraryBottom − (previewBodyTop − RowGap))`（`previewBodyTop` 沿用 `BlockBottom(...) − ReservedHeight()`，取上一帧已确认几何）：滚到底时最后一项停在与改动前“列表止于主栏上方一个 `RowGap`”完全相同的位置（截图核对）。
- 页面 `CursorMaxPos.y` 夹到 `componentPageBottom` 的现有处理保留，外层不因列表伸到底边而出现滚动。

### 1.2 主栏本体挡住列表（`Setting/Setting.ComponentEditor.cpp`）

- `ClaimOverlayHover()` 去掉“只在面板或 More 展开时生效”的前提，改为：预览已就绪时，指针落在上一帧呈现的主栏本体矩形（`Geometry().body`）内，或落在任何非空呈现命中（按钮、More、展开的面板）上，就把本帧悬停归还页面窗口。其余透明处不改写，列表照常受理。
- 预览侧的悬停与按下仍以页面窗口悬停为前提（不改 `Draw` 的 `over` 判定），因此透明处的按下只交给列表；面板展开时按透明处仍按“面板外按下”收起（12-01 R4 不变）。
- 滚轮在 `NewFrame` 已按原始悬停窗口（列表）分派，不受改写影响，指针在主栏上方时照常滚动列表。
- 拖动中预览持有活动项，悬停改写不影响拖放。
- 【实施补充】惯性接住在帧首按悬停窗口判定，早于列表前的认领：宿主在 `BeginDragScrolling` 之前再调用一次 `ClaimOverlayHoverBeforeScrolling()`（用上一帧记录的页面窗口，仅当上一帧画过组件页）。离页挂起清 `previewReady`。接受：主栏圆角外几个像素按矩形归预览；窗口缩放或 More 多行展开后一帧认领与按下所用原点可能不同。
- 【实施补充·R2 修复】`ReservedHeight()`/`BlockBottom()` 改读编辑器缓存的已确认本体（根因见 research §2.1）。

## 2. R2 点击闪烁：先诊断，再修复

静态读码未锁定原因（research §2）。先在**未做 R1 改动的代码**上诊断，避免布局改动掩盖原因。

### 2.1 临时诊断（只走日志通道，测完移除）

- 触发：组件页内出现左键按下边沿后连续记录 30 帧；按下前 3 帧也保留（环形缓冲，按下时一并写出）。
- 设置帧层（`Setting.cpp`）：ImGui 帧号、本帧是否进入组件页分支、`contentWindow` 的 `Scroll.y/ScrollMax.y`、`pageTransition.Opacity()`、`holdingPage`、`blockContentInput`、重复帧跳过标志与 Present 结果、`ImDrawData` 的 `CmdListsCount`、`TotalVtxCount`，以及正文窗口、列表子窗口、预览层子窗口各自的顶点数。
- 组件页层：`libraryTop`、`libraryHeight`、`componentPreviewBottom`、`ReservedHeight()`、`BlockBottom()`；列表子窗口的 `Active/Hidden/SkipItems/Size/ClipRect`。
- 预览层（`ComponentEditor::Draw`）：走到的提前返回分支、`Present` 结果、`plan.raster`、纹理是否新建、`origin/offset/overflowTop/extent`、`lastFrame` 是否连续。
- 日志 API 按工程现有日志通道（实现时 grep 确认）；字段一行一帧，便于比对。

### 2.2 复现

- 用户不用机时开窗（先问时间）。PowerShell 脚本只写 ASCII：`SetProcessDPIAware`，定位设置窗口，按固定坐标依次点击——预览工具按钮、预览主栏本体空白、列表卡片、页面标题空白，每类 10 次，间隔 0.5 秒。
- 从日志找“顶点数骤降 / 列表高度塌缩 / 某窗口 Hidden / 分支提前返回”等异常帧，与按下、松开的帧号对齐。

### 2.3 修复约束

- 修复必须对应日志证实的机理；若根因在设置通用代码（例如重复帧跳过、页面区块动画），修复范围以“消除该机理”为限，并检查其他页面不受影响。
- 修复后用同一脚本复测，日志无异常帧。
- 若诊断显示根因就在 R1 将要重写的列表尺寸计算里，R1 的新算法须避开同一机理，并在 R1 完成后复测一次。

## 3. R3 颜色行优先

### 3.1 身份与默认顺序拆开（`Bar/Bar.PanelLayoutModel.cppm`）

- 新增颜色身份表（导出常量）：`Color1`…`Color11`、`Custom`，下标 i 对应 `ColorSelect(i+1)`，第 12 项为调色盘入口。注释说明它只表示身份、与默认顺序无关。
- `DefaultList(DrawColors)` 改为 `Color1, Color3, Color5, Color7, Color9, Color11, Color2, Color4, Color6, Color8, Color10, Custom`。
- 身份查找改用身份表：`ResolveDrawAttributeLayout` 的 `colors`（`Bar/Bar.DrawAttribute.cpp:109`）、预览 `PreviewDrawPanel::ItemAt` 的 `ids`（`Bar/Bar.ContentInstance.cpp:739`）。实现时全仓 grep `DefaultList(PanelListId::DrawColors)` 与 `List({}, PanelListId::DrawColors)`，逐个判断是“身份”还是“默认顺序”用途。`Normalize`（完整排列校验）与配置默认值属于默认顺序用途，不改。

### 3.2 槽位（`Bar/Bar.DrawAttribute.cpp` `ResolveDrawAttributeLayout`）

- `columns = (colorSlots.size() + 1) / 2`（12 色为 6 列）；`x = 5 + 35 × (slot % columns)`，`slot < columns` 取上行 y，否则取下行 y。上下两行的 y 值与 `primaryBar` 方向的取值不变。
- 新默认顺序在行优先下的外观与旧默认顺序在列优先下完全一致。

### 3.3 插入线（`Bar/Bar.ContentInstance.cpp`）

- 颜色改用已有的行优先网格 `BuildPanelGridGaps(gaps, list, slots, liftedIndex, columns, reach, bounds, zoom)`，列数与 3.2 同式。
- `BuildPanelPairGaps` 只服务颜色，改用后删除。
- 抓起一色后可见 11 项为 6 + 5，末行空位位于末行候选带内，最近的是末尾线（自然满足末端空位可放置）。

### 3.4 旧配置

- 把配置字段 `UI.Bar.Panels.Draw.Colors` 改名（暂定 `ColorRows`），旧键不再读取。首次启动时所有人回到新默认（外观等于旧默认）。代价：曾自定义的颜色顺序也一并回到默认；旧顺序在新排列下本来就会换位置，这里不做逐格换算迁移（需要额外的 JSON 迁移代码，不符合最小改动）。
- 同步：`Other/Other.Config.cppm:569`、`Other/Other.Config.cpp:1379、1403`，`Bar/Bar.EraserAttribute.Test.cpp:739` 里写入的 JSON 键。实现时全仓 grep 确认没有其他引用（文档、架构说明、配置导出）。

## 4. R4 末端空位（`Bar/Bar.ContentInstance.cpp` `BuildPanelLineGaps`）

- 有抓起项（`lifted` 有值）时，候选带在末端再延伸一格：`tail = (vertical ? last.Height() : last.Width()) + gap`，带的末端由 `last + half` 改为 `last + half + tail`。末尾插入线位置不变，仍在 `last` 外侧半个间距处。
- 候选带仍与面板裁剪求交（`PushPanelGap`），不会越出面板。
- 指针在空位上时，候选带内最近的线就是末尾线，`ResolvePanelDrop` 不需要改。
- 一处改动同时覆盖笔类型（单列）、粗细档（单行）、形状页签（单行）。

## 5. R5 预览不显示笔型展开入口

- `DrawAttributeTargets`（`Bar/Bar.DrawAttribute.cppm`）末尾加 `bool penTypeExtension = true;`，注释：组件页预览为 false，不显示笔型展开入口，文字按无入口排布。
- `SubmitDrawAttributeTargets`（`Bar/Bar.DrawAttribute.cpp`）：`buttonShowsExtension` 与 `extensionVisible` 都先与 `in.penTypeExtension` 相与。扩展进度目标因此为 0，首帧 `SetDirect(0)`，绘制处按进度跳过，抓起时也不会在原位残留。
- 预览（`Bar/Bar.ContentInstance.cpp` `PreviewDrawPanel::Advance`）：`targets.penTypeExtension = false`；本地 `extensionVisible` 固定为 false（随之 `menuOpen` 为 false，`DeriveDrawAttributeExtension` 的交互区为 0）。同步改相关注释（981、1348-1349 行一带）。
- 实栏不设该字段，取默认 true，行为不变。

## 6. R6 形状面板放下项直接落在新槽

- 问题：`joining` 改的是按钮几何，而按钮几何每帧由位置值 `categoryX_/categoryY_`、`categoryTabSlots_` 经 `Place` 重写（research §6）。
- 修改：共享 `GeometryAttributeVisuals::AdvanceVisuals`（`Bar/Bar.Main.cppm` 声明、`Bar/Bar.GeometryAttribute.cpp` 定义）在 `lifted` 之后加带默认值的参数 `int joining = -1`：
  - 分类位置：`if (categoryChanged || index == joining)` 走现有的 `SetDirect(item.x/item.y)` 分支（与“新分类从自己的目标位置淡入”同一规则），否则照旧 `SetTar`。
  - 页签位置：`if (initializeLayout || SegmentBegin + tab == joining)` 走 `SetDirect(i)`，否则照旧 `SetTar`。
- 预览 `PreviewGeometryPanel::Advance` 把 `joining` 传入 `AdvanceVisuals`，删掉其后无效的按钮几何直设，保留 `joining = -1; active_ = true`。
- 只改放下项的起始位置；布局时间轴、曲线、淡入（`returnOpacity`）都不动。实栏不传该参数，行为不变。
- 绘制面板的 `joining`（直接设形状 x/y/w/h）本来正确，不改。

## 7. 测试影响

- `Bar/Bar.Host.Test.cpp` `preview.match.panel.draw.*`：软笔、硬笔用例的实栏带展开入口而预览没有。比对掩码排除实栏选中笔型的扩展入口区域（`DrawAttributeBar_PenTypeExtensionHit` 的像素矩形，含分割线）；若文字区因宽度不同出现差异，再把该笔型整行排除，并在测试注释写明原因。
- 颜色顺序与插入线相关断言：实现时 grep 测试中的 `DrawColors`、颜色槽位与插入线断言，按行优先更新预期。
- 新增（只加必要的）：
  - 默认外观不变：对默认顺序，`ResolveDrawAttributeLayout` 给出的 12 个颜色位置与旧列优先公式在旧默认顺序下的位置逐一相等。
  - 末端空位：在现有笔型拖动用例里，指针放在抓起后末端空位的中心，`PanelGaps` 最近项为末尾下标。
  - 放下位置：在现有形状面板放下用例里，放下后第一帧呈现的放下项矩形已在新槽（或与稳定后的矩形一致），不从末尾移过来。
- R1、R2 不加自动化测试，用开窗截图与诊断日志验收。

## 8. 风险

- R2 根因未知：可能在设置通用代码里，修复范围需按诊断结论再评估；若超出组件页，先向用户说明再改。
- R1 留白取上一帧预览几何：More 多行展开导致预览块变高时，留白滞后一帧，可接受。
- R3 配置改名：用户本机的颜色顺序会回到默认（外观与旧默认一致）。
- R5 像素对照测试的比对范围收窄（只排除扩展入口）。

## 10. R7 组件页静止跳过重复提交（2026-12-15 并入）

- `Setting/Setting.FrameSubmission.h` `FrameSubmissionCache::Visit`：`ImGui_ImplDX11_PremultipliedBegin/End` 只切换后端混合状态（`imgui_impl_dx11.cpp:632-637`），按回调指针与 `UserCallbackData` 的值参与比较；其他回调仍放弃比较、强制提交。
- `FrameSubmissionKey` 增加 `previewRevision`（仿照 `demoRevision`）。`ComponentEditor::Revision()` 在预览纹理实际光栅成功、浮层纹理（拖放幽灵、跟随提示）绘制成功时递增；设置帧在比较与确认处写入键。纹理新建时纹理 ID 本身也会变化。
- CPU 帧节奏不变（规范要求逐帧返回 `Continue`）。

## 9. 回滚

- R1、R3、R4、R5、R6 各自独立，可分别回退；R2 的修复按诊断结论单独成块。

# 设计

## R1 入场层级（`Setting.ComponentEditor.cpp`）

根因：预览的 `PageBlockScope` 建在页面窗口（列表与预览的共同父窗口），区块入场透明度 < 1 时 `CommitOpacityGroup` 把本帧新建的子窗口 `##component-preview-layer` 合并（`MergeChildDraw`）进页面窗口自己的绘制列表；页面窗口列表先于所有子窗口（含组件列表 `##component-library`）绘制，于是入场期间预览被卡片盖住；透明度到 1 后不再合并，子窗口照常晚于列表绘制，回到最上层。

改法：区块改在预览层子窗口内建立（`BeginChild` 之后），透明度组只包住子窗口自己的列表，子窗口不被合并，始终晚于列表绘制。

- 子窗口内没有布局项，光标不前进，区块底会等于顶；而预览块顶几乎贴页面可视区上沿（越界区），`Finish` 的可见判定 `bottom > clip.Min.y` 会失败、整块跳过入场。收尾前在子窗口内放一个宽 0、高为子窗口高度的 `Dummy`，区块底即预览块底；子窗口尺寸不变（`NoScrollbar`、`NoScrollWithMouse`、`NoInputs`），不引入滚动。
- `FinishPreviewBlock` 移到 `EndChild` 之前执行；预乘纹理的 RGB 补齐逻辑不变（列表仍是子窗口列表）。
- 区块起点（`origin_`）仍是预览块左上角，入场顺序号与上浮位移不变。页面级退场 `ApplyGroupOpacity(page)` 仍按子窗口提交顺序合并（列表在前、预览在后），退场时预览依旧在上。

## R2 形状面板加入动画（`Bar.ContentInstance.cpp`、`Bar.GeometryAttribute.cpp`、`Bar.Main.cppm`）

现状：`PreviewGeometryPanel::RestoreLift` 设 `returning = joining`，`returnOpacity` 0→1 淡入；位置由 `AdvanceVisuals(..., joining)` 直接落到新槽。绘制面板、橡皮面板与主栏的加入是按压倍率 0→1（`scale.SetDirect(0)` + `RetargetPressScale`）。

改法（与绘制/橡皮面板同一写法，只设加入起点）：

- `RestoreLift` 只设 `joining`，不再设 `returning` 与淡入。
- 推进前若 `joining >= 0`：`buttons_[joining]->pressScale.SetDirect(0)`；同帧 `AdvanceVisuals` 里 `RetargetButtonInteractionVisual` 按非按下态把目标设回 1（`UiDefaultOperationDur`、`ButtonReleaseCurve`），与 `RetargetPressScale(scale, false)` 相同。位置仍由 `joining` 直接落槽。
- 删除不再使用的淡入通道：`PreviewGeometryPanel::returning/returnOpacity`、`GeometryVisualDragState::returning/returnOpacity`、`DrawVisuals` 的 `returning/returnOpacity` 参数与 `PushPanelOpacity` 分支、登记表里的 `returnOpacity` 状态写入。按压倍率本就写入登记状态并参与包络（`GrowForPress`），脏区自动覆盖。

## R3 “更多”收起规则（`Setting.ComponentEditor.cpp`、`Bar.ContentInstance.{cpp,cppm}`）

- 删除宿主的外按收起（`ShouldDismissMoreOnPress` 调用块）及该接口本身。
- `Activate` 中 More 面板项不再按 `closeMoreAfterAction` 收起（预览不执行功能，保持展开便于连续拖入）；同时删除只为这一分支存在的测试钩子 `PreviewTestAccess::KeepMoreOpenAfterAction`。
- 保留：More 入口切换、× 收起、打开属性面板时收起（互斥）、布局替换/放下使 More 无可见项时清除。
- 切页收起：新增 `BarContentInstance::CollapseMore()`，清展开状态并把开合进度与透明度直接落到收起终点（无动画）；宿主在离页钩子（`EndFramePost`，上一帧画过本页而本帧未画）里调用。回到本页首帧即为收起态，不播放收起动画。

## R4 点“+”展开“更多”（`Setting.cpp`、`Setting.ComponentEditor.{h,cpp}`）

- 新增 `ComponentEditor::RevealMore()`：只记一个待处理标志（会话不存在时建会话）。
- `runAction` 中 `AutoAdd` 成功且新组件位于 `Segment::More` 时调用。卡片在预览 `Draw` 之前提交，同帧 `Draw` 在 `SyncLayout` 之后消费标志：`SetMoreExpanded(true)`（已展开或 More 无可见项时为空操作；展开会关闭属性面板，同实栏互斥）。`ApplyBarLayout` 未应用时 `SyncLayout` 读到的模型无新项，展开条件不成立，也只是空操作；标志用后清除。

## R5 白板翻页“更多”菜单间隙（`Bar.Scene.cpp`）

现状：`LargeMenuBounds/LargeThemeBounds` 底边为 -5（翻页根栏顶为 0），大小尺寸都是 5 DIP；主栏属性窗间隙 `attachedGap` 大 10、小 5。

改法：大尺寸基准上移 5（底边 -10，`LargeThemeAnchor` 同移），小尺寸按 `BarLargeSizeMetrics.attachedGap - sizeMetrics.attachedGap` 下移回 5 DIP，与现有水平平移 `dx` 一起施加。主题分割线由硬编码 y（-116/-115）改为相对 `ThemeBounds.top`（+185/+186），菜单按钮、主题预览、标题本来就相对菜单/主题框。命中、外框、脏区均由这些框推导。金样测试的墨迹判定区仍在新框内。

## R6 组件页预览透明度（`Setting.ComponentEditor.cpp`、`Bar.ContentInstance.{cpp,cppm}`、`Bar.DrawAttribute.{cpp,cppm}`）

- 主栏与 More 入口：预览实例的渲染器在 `State` 构造时固定 `SetExternalResidentBackgroundOpacity(ResidentBackgroundOpacityThemeDefault / 100.0)`（即 0，跟随主题默认）与 `SetExternalResidentContentOpacity(1.0)`，不再读进程主题来源的用户值。宿主 `Editor::Style` 删去 `contentOpacity/backgroundOpacity` 两项（不再影响预览，避免改设置时无谓整幅重画）。
- 展开面板：底板透明度取 `ThemeMaterial::DefaultResidentFillOpacity(lightWeight)`（Dark 0.80 / Light 0.92，即预览主栏的默认填充），与 95% 只差这一个数：
  - 绘制面板：`DrawAttributeTargets` 新增 `surfaceOpacity`（默认 `BarDrawAttributeSurfaceOpacity`，实栏不变），`SubmitDrawAttributeTargets` 展开目标用它；预览传主栏默认值。粗细预览浮窗、笔型菜单、帮助浮窗等子浮层不在本次范围（用户只要求展开的属性面板）。
  - 橡皮面板：预览每帧 `ConfigureEraserVisuals` 后设 `parts.surface_.pct`。
  - 形状面板：预览每帧 `Initialize()` 后设 `surface_.pct`。
  - More 面板：`PositionContentMore` 新增末尾默认参数 `surfaceOpacity`（默认 `BarDrawAttributeSurfaceOpacity`），预览传主栏默认值，实栏不传。
- 绘制面板、More 面板是 `themeSurface`（浅色端 `lightFillOpacityScale=1`），橡皮、形状面板用固定主题色，四者都直接取同一个绝对值，浅色端不再乘比例，结果与主栏一致。

## R7 设置名称（`Inkeys/src/i18n/*.jsonc`）

只改 `SettingsUI/Regular/Appearance/BackgroundOpacity|ContentOpacity` 的 `N`：zh-CN “栏目背景透明度/栏目内容透明度”，zh-TW/zh-HK “欄目背景透明度/欄目內容透明度”，ja-JP “バー背景の不透明度/バー内容の不透明度”，ko-KR “도구 모음 배경 불투명도/도구 모음 내용 불투명도”，pt-BR “Opacidade do fundo da barra/Opacidade do conteúdo da barra”；其余语言已是通称不动。键名不变，生成头 `IdtI18nKeys.g.h` 不需要重新生成。

## 规范同步

- `settings-component-editor.md`：层级与区块（R1）、More 收起规则（R3/R4）、形状加入（R2）、预览透明度（R6）、接口列表删 `ShouldDismissMoreOnPress` 增 `CollapseMore/RevealMore`。
- `bar-theme-material.md`、`configuration-i18n-and-assets.md`：弹出面板透明度的预览例外与“栏目”名称。
- `whiteboard.md`：翻页菜单间隙与 `attachedGap` 一致。

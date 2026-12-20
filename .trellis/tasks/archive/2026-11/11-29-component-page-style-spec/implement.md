# 组件页样式规范 — 实施计划

源文件改动遵守 UTF-8 BOM + CRLF（`.cpp/.cppm/.h`），用 Edit 或 perl 修改，不用 `sed -i`。

## 步骤

1. R6 跟手按钮选中外观：`Bar.ContentInstance.cpp` `DrawGhost` 只在非选中时强制 `pct=1`。
2. R4 圆角：`Bar.Metrics.cppm` 加 `BarHoverHintCornerRadiusDip = 4.0`，`DrawContentHint` 改用。
3. R3/R5 提示缩放与位置：预览输入加 `hintScale`（回落 `frame.scale`）；悬停提示定位/绘制与 `DrawFollowingHint` 用 `hintScale`；`DrawGhost` 偏移改为 `BarHoverHintCursorOffsetDip`；组件页（`Setting.ComponentEditor.cpp`）传 `Design::Pixels(1.0F)`。
3b. R8 真实主栏悬停提示：`Bar.RenderLoop.cpp` 以 `activeDisplayDpi / 96` 作为提示倍率，替换定位、脏区外扩、绘制与小尺寸预留容量中的 `frameZoom`。
4. R7 文案映射：`Setting.ComponentEditor.cpp:504-508` 预览内的 `CancelAdd`/`NotAllowed` 改显示 `DragNotHere`。
5. R1/R2 布局：`Setting.cpp` 组件页分支按 design §1 调整宽度并绘制分割线；记录最终采用的方案。
6. 更新 spec：`settings-component-editor.md`（幽灵选中外观、提示缩放与偏移、不可放置文案、分割线与库宽度）、`rendering-and-ui.md`（悬停提示圆角 4 DIP）。

## 验证

- 构建：`InkeysRepo.sln`，`Debug|ARM64`，ARM64 原生 MSBuild，超时 ≥ 5 分钟。
- 离屏测试：主栏宿主测试中组件编辑器与幽灵相关用例、UI3 golden（检查悬停提示圆角是否进入基线）；自检参数用 `& exe | Out-File`，避免误启动产品。
- 用户实机：AC1–AC7（深浅色、大小尺寸、100/150/200% 缩放）；实机问题先加诊断日志。

## 回滚点

- 每步独立；步骤 5（Setting.cpp 布局）风险最高，影响页面动效时先回退该步。

## 第二轮步骤（R9–R16）

7. R10：`DrawGhost` 去掉底色不透明度覆盖，清悬停/按压态。
8. R9/R11：在 `Bar.Host.Test.cpp` 加逐帧采样定位原因，再做最小修复（离屏复现不了则加诊断日志）。
9. R12：`Project()` 跳过抓起项与伴随项；删锚定收拢代码；放下/取消/交换换新克隆；更新离屏断言。
10. R16：`Swap` 模型操作、`ResolveDrop` 扩展、`NearestGaps`/`PlaceSwap`、宿主接线、`DragSwap` 20 语言与生成头、`drag_session_tests` 用例。
11. R13–R15：组件库 child 延伸到外层窗口右缘与底边，首块前 24 DIP、末尾底部留白，父级裁剪与 `CursorMaxPos` 处理。
12. 更新 spec（`settings-component-editor.md` 抓起、交换、放下判定表、库滚动区；`ui3-layers.md` 如接口表需要）。
13. 构建 + 离屏测试 + golden + headless（含 `drag_session_tests`）。

# 实施计划

前置：产品裁定已全部写入 prd.md。用户批准规划后，才运行 `task.py start`。

## 步骤

1. **纯函数与测试**：在 `Bar.BottomDock.cppm` 加可用判定、收起线、根位置合成、尺寸换算、水平夹取；在 `Tests/bar/bottom_dock.test.cpp` 覆盖两档尺寸、任务栏显隐、反向和窄主栏。
2. **UI3 凸起轮廓**：`UiTopTab`、路径缓存、柔光拆分、包络、视觉状态。检查点：无凸起时离屏像素与改前一致；有凸起时抓图看接缝。再用固定的第三光源沿上沿扫过凸起，检查根部连续性和遮罩新建次数。任一项不达标就先停下，不接产品层。
3. **凸起显隐**：`tabProgress`、绘制顺序调整、拖动锁存、步骤提示条继承主栏、箭头资源、容量预测。逐个打开二级浮层，确认凸起在最上层且主栏主体像素不变。此时点击无效果。
4. **收展运动**：`stowProgress`、`stowEdgeY`、反推点修正、视口裁底。检查点：反复收展后停靠 Y 不变；步骤提示条显示时收展，间距逐帧恒定。
5. **光影接入**：第一光源收纳锚点、第三光源可见范围、凸起光照损伤、展开露出条带的损伤。检查点：收起静止时主光中心与收起线、凸起中心对齐。
6. **输入**：凸起与扩展区命中、点击切换、门控、悬停与按压、自动折叠门禁。
7. **场景**：PPT 进出基线、换屏、尺寸切换。
8. **白板接入**：根位移、图形编辑器避让范围、进入时清除、白板光照。桌面链路稳定后再做。
9. **规范**：更新 `whiteboard.md`、`rendering-and-ui.md`、`ui3-layers.md`、`bar-icons.md` 中对应合同。

## 高风险位置

- `Bar.RenderLoop.cpp` 的 `ApplyDisplayTransition`（Y 所有权）和视口解析段。
- `UI3.Renderer.cpp` 的 `Shape` 与 `DrawPointLightFrame`（所有面板共用）。
- 模块接口改动后按既有经验触发导入方全量重编，避免旧 obj 崩溃。

## 验证

- 2026-12-24 合入 dev 后，构建与测试统一用 `python Tests/run.py`（见 `spec/native-desktop/testing.md`），运行前先发看板地址。
- 相关用例：`bar/` 的停靠与自动收起、`app/bar-bottom-dock-transition`（收纳与任务栏交错）、`app/bar-host-offscreen`、`app/bar-idle-capacity`、`app/bar-input-worker`、`app/visual-bar`。`app/draw3-whiteboard-window` 会抢前台，须先取得用户同意。
- 抓图：深浅色 × 两档尺寸 × 展开、半程、收起，另加两路光源各自单开。
- 实机（用户）：自动隐藏任务栏升降、触摸点击（含扩展区）、白板收展与落笔、鼠标光滑过凸起、PPT 放映、多显示器、Win7 与兆芯。
- 收尾检查 `git diff`、BOM 与 CRLF；不提交，等用户授权。

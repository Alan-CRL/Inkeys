# S4 实施计划

分工（2026-12-02 用户确认）：Claude 写代码、修复与自审；Codex `gpt-6.2-sol` High、`service_tier=default`、`--sandbox read-only` 只读审查。子代理一次一个；构建与跑测由 Claude 执行。依赖：S1、S2、S3 完成后开工；S5 紧随其后（S4 与 S5 之间不做实机交付）。

源文件规则：改动的 `.cpp/.cppm/.h/.inl` 保持 UTF-8 BOM + CRLF；不用 `sed -i` 改源码；着色器只提交 `.hlsl`；i18n 改动用 `Scripts/i18n.ps1 check`；新增光标资源登记到资源脚本与工程。

## 0. 基线

- [ ] 完整构建；基线门禁记录到 `research/baseline-gates.md`；记录现 Freeze 背景截图（三种纹理 × 深浅底色）作为图案外观对照。

## 1. S4a 白板窗口（回滚点 R1）

- [ ] `WindowRole::Whiteboard`：样式（`WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX`、`WS_EX_APPWINDOW`、按选路决定 `WS_EX_NOREDIRECTIONBITMAP`）、DPI 跟随、消息转发接入 Draw3（design §1.1）。
- [ ] 光标：`WM_SETCURSOR` 按 S3 策略；抓手（张开／握拳）光标资源与 DPI 处理（design §1.2）。
- [ ] 窗口状态机（含重入消息识别与关闭优先级）（design §1.3）；`ShellFullscreen` 失败日志；全屏标记单目标切换推迟到 S4c（S4a 期间保留旧路径）（design §1.4）。
- [ ] headless 状态机与全屏目标用例；真实 HWND 样式用例。
- [ ] 门禁 → 自审 → Codex → 提交。

## 2. S4b 不透明呈现器选路与背景同帧（回滚点 R2）

- [ ] 白板链选路表四种情形与注入失败下的选路断言；运行期重建白板窗口流程（design §2.1）。
- [ ] 背景栈接口与底色、纹理来源；按 S3 墨迹解析／under pass 合成；测试媒体来源验证顺序与脏区（design §2.2）。
- [ ] 图案解析抗锯齿；删除平移退整帧条件；CPU 参考与 GPU 读回逐像素验收（design §2.3）。
- [ ] 截图对照现 Freeze 外观，差异记录待用户确认。
- [ ] 门禁（含平移与图案系列）→ 自审 → Codex → 提交。

## 3. S4c 环境切换、任务栏、最小化、关闭（回滚点 R3）

- [ ] 进入／离开／还原接入 S2 事务的产品侧动作（design §3.1–3.3），含回滚 A／B 的窗口与设置意图恢复。
- [ ] 设置 owner 三态意图（design §3.4）。
- [ ] 替换现有白板样式切换、组最小化／恢复、`WhiteboardWindowGroupMinimized()` 读者；删除三处 PPT 禁用最小化（design §3.5）。
- [ ] 新自检 `--draw3-whiteboard-window-test`；真实 HWND 事务用例。
- [ ] 门禁 → 自审 → Codex → 提交。

## 4. S4d 删除 Freeze（回滚点 R4）

- [ ] 按 design §4 清单删除；启动权重并入 `Draw3FirstFrameCommitted`，总和 1000；S1 窗口快照角色表同步；`grep WindowRole::Freeze` 为空。
- [ ] 门禁（含启动、fatal、渲染调度、PageControl、window 测试）→ 自审 → Codex → 提交。

## 5. S4e 日志与规范（回滚点 R5）

- [ ] `[WhiteboardWindow]` 事件日志（带事务 ID）与失败边沿日志。
- [ ] 更新 `whiteboard.md`、`canvas-freeze-boundaries.md`、`rendering-and-ui.md`、`canvas-pan.md`、`shaders/cpu-gpu-contracts.md`。
- [ ] 全量门禁；`git diff --check`；BOM + CRLF；父任务地图登记 S4 状态与最终集成待验项（Win7 Aero／Basic 实际选路与任务栏逐时点、PPT 放映中进入与最小化、Win+D／Alt+Tab／Explorer 重启、抓手光标与触控板拖动、外窗插入、⑦ 评估结论）。
- [ ] 经用户授权后提交。

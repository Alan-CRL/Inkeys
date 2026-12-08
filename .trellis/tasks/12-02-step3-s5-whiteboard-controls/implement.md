# S5 实施计划

分工（2026-12-02 用户确认）：Claude 写代码、修复与自审；Codex `gpt-6.2-sol` High、`service_tier=default`、`--sandbox read-only` 只读审查。子代理一次一个；构建与跑测由 Claude 执行。依赖：S3、S4 完成后开工；S5a–S5c 只改结构，按用户定的顺序放在 S4 之后。

源文件规则：改动的 `.cpp/.cppm/.h/.inl` 保持 UTF-8 BOM + CRLF；不用 `sed -i` 改源码；i18n 改动用 `Scripts/i18n.ps1 check`（需 pwsh）；改设置侧栏或页面结构时注意 `setting_design_tests` 导航用例耦合。

## 0. 基线

- [ ] 完整构建；基线门禁记录到 `research/baseline-gates.md`（主栏、设置组件页、形状编辑、PPT 翻页、白板系列）。
- [ ] 生成 `research/bar-globals-inventory.md`：主栏全局状态完整清单（文件、符号、读写点），归类为实例运行状态、按环境的场景事实、进程级共享。

## 1. S5a 运行状态与场景事实收进实例（回滚点 R1，可分多次提交）

- [ ] 按清单分批：交互状态 → `BarAtomic` → `clickFunc` 签名 → 渲染辅助读全局 → 全局 `barUISet` 改为桌面实例。
- [ ] Draw3 按环境发布带场景修订的页／激光／撤回快照；实例只订阅自己环境（design §1）。
- [ ] 每批：构建、主栏 headless 与隐藏自检；自审 → Codex → 提交。

## 2. S5b 协调器与宿主接口、预览迁移（回滚点 R2）

- [ ] `IBarPresentSink` 三实现；协调器按实例；`BarInstancePolicy`；白板实例只经不可变 CPU 快照交给 Draw3 光栅化。
- [ ] 设置预览改为预览策略实例；预览外观与编辑交互对照；预览不调用产品函数。
- [ ] 门禁 → 自审 → Codex → 提交。

## 3. S5c 输入按实例与动作身份（回滚点 R3）

- [ ] UI3 多主内容注册与注销；实例邮箱（终态预留容量、只合并 Move）；宿主无关输入信封与 `IBarCapture`；`HitTestInstance`。
- [ ] 动作“宿主 ID + 环境 + 场景修订”校验与迟到动作丢弃；实例注销流程（design §3.2）。
- [ ] 用例：三实例隔离、两实例交错输入、同号触点、预览无产品动作、退出时有待处理动作。
- [ ] 门禁 → 自审 → Codex → 提交。

## 4. S5d 白板宿主与控件层（回滚点 R4）

- [ ] `WhiteboardControlsHost`；主栏白板实例经 `ExternalContextSink` 画入控件层块；翻页两实例从 PageControl 迁出；形状编辑层（S3）挂到白板目标并由主栏层块提供避让障碍。
- [ ] D10 布局与两级退让；页快照与主题直读控制器；更多菜单接 S4 事务。
- [ ] 像素对照（Draw3 D2D vs UI3 设备）。
- [ ] 门禁 → 自审 → Codex → 提交。

## 5. S5e 白板输入路由（回滚点 R5）

- [ ] 在 S3 `TargetInputRouter` 上注册主栏面板、主栏、左右翻页提供者（自上而下）；按“已路由”合同交付；鼠标悬停与捕获；平移手势只在画布接触生效；移动模式触控板拖动保持。
- [ ] 扩展 `--draw3-whiteboard-window-test` 路由与并发用例（颜色、撤回、面板动画与高频书写）。
- [ ] 门禁 → 自审 → Codex → 提交。

## 6. S5f 删除位置选项、诊断、规范（回滚点 R6）

- [ ] 删除白板位置选项与 i18n；配置忽略旧键。
- [ ] 实例、环境、事务 ID 与场景修订诊断字段。
- [ ] 更新规范（PRD R5）。
- [ ] 全量门禁；`git diff --check`；BOM + CRLF；父任务地图登记 S5 状态与最终集成待验项（白板实机：控件触摸路由、红外屏、Win7 手动合成下的控件层、主栏动画对墨迹帧的影响）。
- [ ] 经用户授权后提交。

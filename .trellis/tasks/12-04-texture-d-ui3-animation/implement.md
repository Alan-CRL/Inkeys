# D 执行计划

前置：A、B、C 已依次合入（D 与 B 都改 `Bar.RenderLoop.cpp`，与 C 都动状态指示器）。命令见父任务 `research/tooling.md`。

## 步骤

- [ ] D0 基线：构建 + 门禁，存快照 `texture-d-base`。
- [ ] D1 到期唤醒与 settle／首帧工具（design §6、§7）——纯工具、低风险，先做。构建 + headless + 主栏、属性面板、形状编辑器自检。
- [ ] D2 面板动效提升到 UI3（§3），先别名过渡、行为不变；处理 UI3 `Panel` 模块。构建 + 面板像素测试。
- [ ] D3 换边计划与回弹约束（§4）。构建 + `--bar-eraser-offscreen-test`、`--ui3-geometry-attribute-test`、`Bar.EraserAttribute.Test` 过冲断言。
- [ ] D4 包络统一（§1）：先写 `research/envelope-diff.md`（每项迁移前后数值 + 中途反向、父子联动、换边、相机重置的逐帧对照），差异交用户确认，再逐项迁移；每项单独构建 + 相关像素测试。
- [ ] D5 预览相机（§2）。构建 + 预览相关 headless（`setting_design_tests` 中组件页用例）。
- [ ] D6 活动累计（§5）：先写 `research/activity-lists.md` 差异表，交用户确认有意差异；再迁移。构建 + 桌面主栏门禁（动画结束与休眠时机不变）。
- [ ] D7 低优先级（§8）。
- [ ] D8 收尾门禁（Debug + Release，全量）；规范更新 `rendering-and-ui.md`（UI3 动画工具与面板动效）、`setting-motion.md`（如受影响）、`settings-component-editor.md`（预览相机）。
- [ ] D9 独立审查：Claude 读 diff → Codex（Sol High，read-only）→ 修复；用户实机（面板开合、换边、状态指示器、预览相机）。

## 需要用户确认的节点

- D4 包络数值差异表；D6 清单差异表。两处确认前不做对应迁移，其余步骤不受阻。

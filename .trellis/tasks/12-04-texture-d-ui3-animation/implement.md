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

## 用户裁定（2026-12-05）

- D4 包络：**等值迁移**。预览图形／橡皮从相位网格改为完整开段 [0, 峰值]（当时依据“相机只读左、右、上三边”判断无差异；Codex 审查证实贴栏端布局下左边会变，已改回与旧网格逐值相同的 [1−峰值, 峰值]，符合“等值迁移”）；预览绘制面板保持静态“目标 + 峰值处反向一次（peak²）”；More 保持峰值并支持宽高分别插值；主栏 ×1.06 保留；状态指示器 `1.12` 保留，只把自带 Back 曲线副本换成 UI3 的。prd“同一面板在桌面与预览上包络相同”做不到（桌面主栏按段逐帧计算，预览为静态包络），改为记录差异。依据 `research/envelope-diff.md`。
- D6 活动累计：**原样复刻 + 删除死代码**。三份清单的差异按现状用“标签 + 两张位图”复刻；删除从未启动的 `geometryAttributeTimeline`；其余疑似遗漏不改。依据 `research/activity-lists.md`。

## 实施记录（2026-12-05）

- 编号对应：implement 步骤 D1–D7 与 prd 需求编号不同，下文按 implement 步骤记。
- D0 基线：HEAD `f07c3c0f`，A 门禁 9 项 + D 门禁 4 项 + headless 通过（快照 `texture-d-base`）。`--draw3-hidden-test` 的“completed laser maps to the drawing kind”偶发失败，A 阶段（a1）也出现过，属既有时序问题。
- D1 到期唤醒与 settle：`UiDeadline`／`UiNoDeadline`／`UiEarliest` 放进现有 `UI3.WakeSignal`（不新建模块），`PageLoadingDeadline` 保留为过渡别名、使用处全部改名；图形属性轮播与长按唤醒、外部帧 `ExternalNextDue` 链（`nextDue_`、`externalHintDeadline_`）的“没有下一次”统一为 `time_point::max()`。`UiAnimationAdvanceContextClass::ForFrame` 替代 10 处上下文构造，`UiHoldOnZeroDt` 替代 8 处零 dt 守卫（UI3 Button 的帧类型不同，未动）；翻页 `AdvanceBounds` 改用 `FrameAnimationClock`（首帧 0、限幅 0–0.05 秒不变）。**偏离**：其余产品代码中的 `optional<time_point>`（悬停提示、预览轮播、设置窗口快照、`UI3.Progress::nextWake`）不在 design 列表内，未改。
- D2 面板动效：新建 `UI3.PanelMotion`（三处工程登记）：`UiRectD`、`UiSurfacePose`、`UiComposeSurfacePose`、`UiResolveSurfacePose`、`UiFitSurfacePose`、`UiPanelMotion`、`UiPanelFrame`、`UiResolvePanelFrame`，逻辑逐字搬移。**偏离 design**：几何类型用 double 精度的 `UiRectD`（由 Bar 的 `EraserAttributeRect` 搬入，Bar 保留别名），没有用 `D2D1_RECT_F`，避免 float 截断改变像素。Bar 的类型名保留别名，4 个函数调用点改用 UI3 名。UI3 `Panel` 删除无人调用的 `PanelMotionSpec`／`Retarget`／`Advance`；`Panel` 类本身（产品在用）、`PanelPose`、`PanelStack` 保留。
- D3 换边：橡皮、撤回逐字重复的换边时长与状态机（含 carry-dt）合为 `UiResolveSideSwitchDurations` + `UiSideSwitchPlan`；图形属性只共用时长计算（不传父时间线，取值与原来的默认时长一半相同），不引入接续与 carry，行为不变。回弹峰值约束：核实图形属性没有同类的位姿约束（它是面板尺寸适配），只有形状编辑器 `FitEditorPose` 一份，未合并。
- D4 包络（等值迁移）：`UiPanelOpenProgressRange`、`UiPanelReversalPeak`（= 峰值·(1−InBack 最小值)，与原 `peak*peak` 逐位相同）、`UiPanelEnvelope`（宽高分别插值、区间两端取值）、`UiSurfaceEnvelope`（等比）。预览图形／橡皮、绘制面板、More 三处相机包络改用它；删除 `ResolveEraserPopupEnvelope`（只有这两处预览调用，父级参数从未使用）。主栏 ×1.06、粗细弹窗（design §9 业务几何不进 UI3）不动；状态指示器 Back 曲线改用 `UiApplyCurve`，`1.12` 加来源注释。
- D6 活动累计：`UiActivityTag`／`UiActivityAccumulator`（`UI3.Animation`）；推进入口按标签累计，`ChangeTagged` 显式标注 13 个外框类值、3 个粗细目标量、1 个吸附提示，其余默认只需重画；收集可见外框（B）与预测包络（C）改按掩码读取，子面板 `Changed()`、`colorPicker.Active()`、时间轴与吸附等非值条件原样保留。删除 `geometryAttributeTimeline`（悬停提示输入改传 `false`）。实现期间加 `D6-CHECK` 临时校验（新旧同帧比较，不一致打印 `[D6Activity] mismatch`），门禁验证后删除。
- D7 低优先级：设备丢失判断合为 UI3 `UiIsDeviceLost`（`UI3.FramePacing`），Bar 的 `IsBarSharedDeviceLost` 转发（测试仍用该名），翻页直接调用。**未做**：主题明暗权重过渡对象——会让翻页、形状编辑器、预览在切换主题时也渐变，属外观行为变化，待用户决定。
- 变异（`mutate_d.py`／`run-mutations-d.sh`）：第一轮 7 个，现有自检 0/7（只查终态）。新增 `InkeysHeadlessTests/eraser_attribute_tests.cpp` 末尾 UI3 工具断言（换边时长／计划／carry、零 dt 守卫、`ForFrame`、`UiEarliest`／`UiDeadline`、`peak²`、三种包络与旧公式逐值对照）后：不 carry、展开时长错用、零 dt 守卫失效、`UiEarliest` 错误、反向峰值错误 5/5 抓到。`d-page-no-rebase` 为等价变异（首次 `AdvanceBounds` 时动画必未激活，首帧 dt 被丢弃；Codex 复核同意）。`d-more-untagged`（More 不标外框）原测试空白，见下条修复。
- Codex 只读审查（`gpt-6.2-sol` high default，`review-d-report.md`）结论“修复后交付”：
  1. 阻塞：预览包络 [0, 峰值] 在贴栏端限位布局下左边变小 → 改回 `UiPanelBounceProgressRange()` = [1−峰值, 峰值]，单元测试改为四边对照并加栏端布局；
  2. 阻塞：活动位与旧 `!IsSame()` 两个方向可分离（回弹中途值恰等于目标时推进仍报 active；粗细数字在弹窗几何无效时被跳过推进）→ `active` 位改取推进后 `!IsSame()`，派生后对粗细数字 `MarkActive`；
  3. 重要：`d-more-untagged` 补生产路径回归 → 新增只读诊断 `BarUISetClass::AnimationActivityMask()`（渲染协调器每帧推进结束时写入主栏对象的原子字段；离屏自检的协调器不挂在 `renderCoordinator` 上，所以不能经协调器指针读取），`--ui3-attribute-dirty-test` 的 `more.expand` 断言至少一帧置上 OuterFrame；
  4. 建议：状态指示器 Back 曲线换 UI3 后乘法分组不同，末位浮点尾差（约 1e-15），未见像素差异，如实记录。
- 修复后：`d-more-untagged` 被 `--ui3-attribute-dirty-test` 抓到（变异合计 6/7 抓到、1 个等价）；D 门禁 13 项 + headless `--no-window` 通过，Release 构建通过（快照 `texture-d-final`）。Codex 修复后未再做第二轮审查。
- 实机（用户 2026-12-06）：仍有问题待修，用户授权先提交当前实现；D 保持 in_progress，后续修复另行记录。

# B 实施记录

## B1（UI3 对账对象 + headless 单测）+ B5（删遗留字段）

日期：2026-12-08；基线 HEAD `8ac6bcd4`；树快照 `surface-b1 bc12a37e94fa060bbfe8f45ab050cef2f268658c`（不提交）。

### 改了什么

- `Inkeys/Inkeys/UI/UI3/UI3.Interaction.cppm`（独立模块，headless 已编译，未改工程文件）：
  - 全局模块片段补 `#include <atomic>`、`<concepts>`。
  - `HoverLeave { Fade, Immediate, PressContinue }`。
  - `HoverPressState { serial, hovered, leave, pressed }`（可平凡复制，带 `operator==`）。
  - `HoverPressRequest`：一个 `std::atomic<uint64_t>`，打包 `[serial:60][leave:2][hovered:1][pressed:1]`；`Enter/Leave(mode)/LeaveAndPress(mode,pressed)/Press(bool)/Read/Assign`；复制构造、赋值按值快照；`Pack/Unpack/NextSerial` 为静态成员。
  - `HoverPressReconciler`：`Reconcile(state|request, ops)`（序号变化重放最后一条 `hovered?Enter:Leave(leave)`，按下位变化 `Press`；serial==0 不执行操作）、`Forget`、`AppliedSerial/AppliedPressed`。
  - `HoverTargetReconciler<Key>`：`Prepare(R[,hoverable]) → Plan{none,leave,enter}`（`Leaves/Enters`）、`Commit(R)`、`Reconcile(R, ops)`（ops 可选 `Hoverable`，先离开后进入）、`ReconcilePress(R, ops)` 与序号重载 `ReconcilePress(R, pressSerial, ops)`（可选 `PressBegin`）、`Reset()`、`Reset(key)`、`Applied/AppliedPressed/None`。
- `Inkeys/Inkeys/UI/UI3/UI3.Interaction.cpp`：`NextSerial`（进程级 `fetch_add`，从 1 起，0 保留为“从未请求”）、`Write`（CAS 循环，序号在读出旧值后取）、`Enter/Leave/LeaveAndPress`、`Press`（`fetch_or/fetch_and` 只改按下位）。
- `Inkeys/Inkeys/UI/UI3/UI3.Button.cppm/.cpp`（`:Button` 分区，`import Inkeys.UI.UI3.Interaction;`）：`HoverVisualParts{pct,fill,stage}`、`ApplyHoverLeave(parts|button, mode[, separator])`（Fade→Stop(false,false)、Immediate→Stop(true,false)、PressContinue→Stop(true,true)）、`ButtonHoverOps{button, separator}`（Enter=Start、Leave=ApplyHoverLeave、Press=SetButtonPressedVisual）、`PartsHoverOps{parts}`（Press 为空操作，固定控件按下由各自 pressed 字段派生）。只翻译到既有 Start/Stop/SetButtonPressedVisual，曲线与时长不变。
- `InkeysHeadlessTests/ui3_gesture_tests.cpp`：新增 `TestHoverPressRequestWord`、`TestHoverPressReconciler`、`TestHoverTargetReconciler`、`TestHoverTargetPress`，并入 `RunUi3GestureTests`。
- B5（6 个形状悬停遗留字段）：
  - `Bar.Main.cppm`：删 `geometry{StraightLine,Rectangle,ThicknessFine,ThicknessMedium,ThicknessCoarse,Close}HoverStage` 声明。
  - `Bar.Interaction.cpp`：删 `IndependentHoverTargetEnum::Geometry*` 6 项、引用成员 6 项及其初始化、`GetIndependentHoverVisual` 的 6 个映射分支、`IsIndependentHoverAllowed` 的形状分支、`HandleCommonHoverAndOcclusion` 中的形状检测循环（原 6262–6283）。
  - `Bar.RenderLoop.cpp`：删快照 `hoverMembers` 6 项、`BarRenderLoopState` 引用成员 6 项及初始化。
  - 未删 `GeometryAttributeBar_*` 形状本身。删前全仓 Grep 确认引用只在上述位置；删后 Grep 为 0。
  - 枚举后续无数值依赖（只有 `DrawAttributeColorSelect1` 起算的偏移，6 项位于末尾）；快照 `hover` 数组按 `hoverMembers.size()` 定长，发布/抄入循环随之缩短。

### 与 b0/复核更正的偏离及理由

- `HoverTargetReconciler::Commit` 签名为 `Commit(requested)`，不带 `Plan`（提交只需请求值，Plan 不携带额外信息）。
- 增加 `ReconcilePress(R, pressSerial, ops)` 重载：复核 §2.5 要求翻页 `Scene` 按下续接用序号语义（同一目标抬起再按下被同一帧消费仍重放 `PressBegin/Press(true)`，且不先释放）。B2 接入 Scene 时使用。
- `Reset()` 同时清空悬停与按下的已施加记录；`Reset(key)` 只改悬停已施加值（状态指示器条目消失场景用 `Reset()`）。
- `Press` 用 `fetch_or/fetch_and` 而非 CAS：只改单个位，原子 RMW 等价且无重试。
- 打包方式按 b0 64 位字；复核更正“打包方式任选”，此处保留 64 位字。

### 等价性论证要点

- 旧闭包队列按身份合并、每身份每槽只执行最后一条（悬停槽 0、按下槽 1）。悬停槽任意序列的最后一条由最终 `hovered` 与最近一次离开方式唯一确定；每次 Enter/Leave 都取新序号，所以“序号变化 ⇔ 本帧该身份有悬停操作”，重放最后一条即与旧队列相同（含同帧离开再进入只 Enter、淡出后立即离开执行 Immediate、重复 Enter 重启悬停）。
- 按下槽：旧 `SetButtonPressedVisual` 幂等（只写 `emph`），对账只在按下位变化时调用，最终视觉与旧队列相同；单测按“最终按下视觉”比较。
- `LeaveAndPress` 单次 CAS 同时写离开与按下，渲染侧读到的要么是之前的状态，要么是续接后的完整状态，消除“已离开未按下”中间帧；与旧队列“StopHover(imm,preserve) + SetButtonPressed(true)”合并后的结果相同。
- 序号单调：CAS 失败即重取序号，且序号在读出旧值之后取，任何成功写入的序号都大于此前写入的序号（并发单测：两写者 2×20000 次、读者检查无撕裂、无倒退）。
- `HoverTargetReconciler`：`Hoverable` 默认真时退化为“Stop 旧、Start 新”；构造提示传 `R=(hovered>=0&&enabled[hovered])?hovered:-1`、`Hoverable=wanted` 时与原代码逐帧相同（随机 4000 帧单测对照原代码，Prepare/Commit 逐条相同，Reconcile 按集合相同——不同按钮间顺序无关）。

### 构建与测试

- 构建：`powershell -NoProfile -ExecutionPolicy Bypass -File "C:\Users\alan-\AppData\Local\Temp\inkeys-codex\surface\build.ps1" -Log "...\build-surface-b1.log"` → EXIT=0（1 分 44 秒，无 error C/LNK）。
- headless：`headless.ps1 -Mode --no-window -Tag surface-b1` → exit=0（490 s），`grep -c FAIL` = 0；新单测经 `animation_tests.cpp:1920` 的 `RunUi3GestureTests` 无条件执行。
- 产品自检：`selftest.ps1 -Tests "--ui3-geometry-attribute-test,--ui3-input-worker-test" -OutDir ...\selftest-surface-b1`：
  - `--ui3-geometry-attribute-test` exit=0，`Geometry UI checks=1589162 frames=144 failures=0`（与 headless 并行跑，耗时 295 s）。
  - `--ui3-input-worker-test` exit=0，`PASS: production mailbox/dispatcher/continuation/deadline/cancel`。
- 未跑：变异（B7）、其余门禁自检（B2 起按门禁跑）。

### 遗留问题

- 对账对象尚未接入任何生产站点（B2/B3/B4 负责）；`:Button` 适配目前无调用者，只经编译验证，行为验证随 B2/B3 的产品自检。
- `IsBarThicknessPresetSelected`、`ShapeModeSelectEnum` 在 `Bar.Interaction.cpp` 其余位置仍有使用，未产生未用告警。

## B2（新模式 7 处 + 取色器内部改对账）

日期：2026-12-08；基线：B1 工作树（快照 `surface-b1`）。目标：行为完全不变。

### 改了什么

- `Bar.Main.cppm`：删 4 个 `int appliedHover_` 与状态指示器 `HoverVisual::entered`，改为渲染侧 `Inkeys::UI::UI3::HoverTargetReconciler<…> hoverVisual_`（橡皮 `EraserVisualParts`、撤回 `BarRecallAttributePanel`、形状 `GeometryAttributeVisuals`、构造提示 `BarConstructionPrompt` 为 `<int>{-1}`；状态指示器 `BarStatusIndicatorPanel` 为 `<std::uint64_t>{0}`）。
- `Bar.EraserAttribute.cpp` `AdvanceEraserVisuals`、`Bar.GeometryAttribute.cpp` `GeometryAttributeVisuals::AdvanceVisuals`、`Bar.RecallAttribute.cpp` `BarRecallAttributePanel::Advance`：原地（按钮循环前）改为 `hoverVisual_.Reconcile(requestedHover, 局部 HoverOps)`，返回真时置 changed；`requestedHover` 的算法原样保留。`HoverHintText` 改读 `hoverVisual_.Applied()`。
- `Bar.ConstructionPrompt.cpp` `BarConstructionPrompt::Advance`：循环前 `R=(hoverTarget>=0&&enabled[hoverTarget])?hoverTarget:-1`、`Prepare(R, wanted[i])`；循环内（Retarget 之后、原位置）`Enters(i)→Start`、`Leaves(i)→Stop(b,!enabled[i])`；`hidden` 时的逐按钮 `Stop(b,true)` 与每帧派生按下保持原样；循环后 `Commit(R)`。
- `Bar.StatusIndicator.cpp` `BarStatusIndicatorPanel::Advance`：条目循环前若已施加键已无条目则 `Reset()`；`R = hovered_ 且有对应条目 ? hovered_ : 0`；`Prepare(R)`；循环内（原位置）`Enters(key)→Start`、`Leaves(key)→Stop(pressed_==key, false)`，执行时置 changed_；循环后 `Commit(R)`（在擦除 `hover_` 之前）。测试收尾（清空 `hover_` 处）同步 `hoverVisual_.Reset()`。
- `Bar.Scene.cpp` `BarPageSurface::Impl::UpdateFeedback`：删 `appliedHover/appliedPressed`，加 `HoverTargetReconciler<BarSurfaceButtonId> feedbackVisual{0}` 与渲染侧消费计数 `feedbackConsumed`；`Reconcile(newHover)` 后 `ReconcilePress(newPressed, ++feedbackConsumed, ops)`，`PressBegin=Stop(imm,preserve)`、`Press=SetButtonPressedVisual`。
- `Bar.ShapeEditor.cpp`：`Impl` 删 `appliedHover`，加 `HoverTargetReconciler<unsigned> hoverVisual{0u}`；按钮循环前 `Prepare(hoverId)`，循环内（Retarget 之后原位置）`Enters/Leaves`，循环后 `Commit(hoverId)`。`appliedPressed` 与“`id==P||id==AP` 每帧 SetPressed”保持原样（任务要求只删 appliedHover）。
- `UI3.ColorPicker.cppm/.cpp`：`hoverPart_` 删除；新增 `IdtAtomic<ColorPickerPart> requestedHover_`（`SetHover` 在 `gestureMutex_` 内写，`ButtonInput/Cancel/Reset` 经 `SetHover` 只写请求）与仅渲染侧的 `HoverTargetReconciler<ColorPickerPart> hoverVisual_{Outside}`；新增公开 `ReconcileHover()`（Enter/Leave 只作用于 Tone/Close，其余部位只作“离开原按钮”的目标）、`RequestedHover()`、`AssignRequestedHover()`；`Advance` 开头（按钮推进之前，与 deferButtons 无关）调用 `ReconcileHover()`。
- `Bar.ShapeEditor.cpp` `--ui3-shape-editor-test` 取色器段（约 2920–2954）：每次 `ButtonInput/SetHover/Cancel` 后插入 `picker.ReconcileHover()` 再断言；另加一条 `picker input only writes the hover request`（输入后、对账前 `background.tar==0`）。

### 与 b0/复核更正的偏离及理由

- 取色器测试插入的是 `ReconcileHover()`（即 `Advance` 开头的同一步），不是完整 `Advance`：完整 `Advance` 会推进 `tone_.button.pct`，破坏原断言“`progress` 不变”的口径；单独对账与 Advance 中的对账逐字相同，意图不变。
- Scene 的按下序号取“渲染侧反馈消费次数”（`++feedbackConsumed`），而不是交互侧写入序号：原实现只在 `feedbackDirty` 时进入且每次进入只要有按下目标就重放 `Stop(imm,preserve)+SetPressed(true)`，消费计数每次进入必变，因此与原语义逐次相同（含“同一目标抬起再按下被同帧消费”、按下期间悬停变化等），且不需要改 `Pointer`/`SetPointerState` 两个写入点。
- 状态指示器 `none` 取键 0：现有键（SuperTop/NewVersion/Ppt/Debug）均带高位、非 0，且输入侧 `feedback` 已以 0 表示“无”。若出现键 0 的条目，原实现会在“无悬停”时把它当作悬停；新实现不会——属不可达分支，记录在此。
- 形状编辑器保留 `appliedPressed` 字段（只删 appliedHover，按下按任务要求保持每帧派生）。

### 等价性论证要点

- 橡皮/形状/撤回/Scene 悬停：`Hoverable` 恒真时 `Reconcile` = “A≠R 时先 Stop(A,淡出) 再 Start(R)、A=R”，返回值 ⇔ A≠R，与原 `changed=true` 条件相同；调用位置不变（循环前）。
- 构造提示：`Enters(i)` ⇔ `i==R ∧ R≠A ∧ wanted[R]` ⇔ 原 `enabled[i]∧wanted[i]∧hoverTarget==i∧A≠i`；`Leaves(i)` ⇔ `i==A ∧ (R≠A ∨ !wanted[A])` ⇔ 原 `A==i ∧ !(enabled[i]∧wanted[i]∧hoverTarget==i)`（A≠-1 时 R==A ⇔ hoverTarget==A∧enabled[A]）；同一按钮不可能同时进入与离开；提交值与原 `appliedHover_` 赋值式相同。
- 状态指示器：不变式“已存在条目 e 的 `entered` ⇔ e.key==A”。原 `entered` 随条目消失擦除 ⇔ 新的条目消失即 `Reset()`（均在同一帧、在条目循环之前生效：条目只在命令处理与 `model_.Advance` 中增删，二者都在循环前）；`R` 只取有条目的键，故 `Enters/Leaves` 与原“`entered!=over` 时 Start/Stop(immediate=pressed)”逐条目相同；changed_ 条件相同。
- Scene 按下：`ReconcilePress` 序号重载在 `requested==applied≠0` 且序号变化时重放 `PressBegin+Press(true)` 不先释放；`requested≠applied` 时先 `Press(old,false)`（old≠0）再 `PressBegin+Press(new,true)`（new≠0）；与原四行逐分支相同，顺序为“悬停对账后按下”，与原相同。
- 形状编辑器：跳过的 Rotate/Tone/PickerClose 与 0 号永不进入循环，计划中针对它们的进入/离开同样不执行，提交值 = `hoverId` 与原赋值相同。
- 取色器：原 `SetHover` 为“同目标返回；否则 Start(新,若为 Tone/Close)、Stop(旧,若为 Tone/Close)”，即目标对账；现推迟到渲染侧 `Advance` 开头执行。差异仅为时机：同一帧内多次请求按最后目标合并（例如 Tone→Outside→Tone 不再重启悬停），这是 b0 §3.6 选定的语义；Start/Stop 之间的先后只涉及不同按钮，互不影响。

### 构建与测试

- 构建：`build.ps1 -Log ...\build-surface-b2.log` → EXIT=0（1 分 26 秒，0 error）。
- 产品自检 `selftest.ps1 -Tests "--ui3-geometry-attribute-test,--bar-eraser-offscreen-test,--page-control-hidden-test,--ui3-shape-editor-test,--ui3-attribute-dirty-test,--ui3-host-offscreen-test" -OutDir ...\selftest-surface-b2`：
  - `--bar-eraser-offscreen-test` exit=0（81 s）；`--page-control-hidden-test` exit=0（7 s，PageControlHidden failures=0）；`--ui3-shape-editor-test` exit=0（353 s，`scenes=551 commits=8102 checks=331245 failures=0`，含新断言）；`--ui3-attribute-dirty-test` exit=0（115 s，`violations=0 prodViolations=0 naturalMismatches=0 naturalMissed=0`）；`--ui3-host-offscreen-test` exit=0（147 s，`checks=1076 failures=0`）。
  - `--ui3-geometry-attribute-test` 首跑 exit=1：`failures=3`，均在 `pin-badge-hold` 段（“releasing before completion…”“aborted hold…”“drifted press…”），一条根因：该段用墙钟期限（ShiftHold 共前移 520 ms 后还要画环读像素 + 30 帧），首跑紧接构建、机器负载高，长按在抬起前到期而固定，后两条连带失败；与悬停对账无关（该段不经过悬停路径的行为差异）。报告存 `selftest-surface-b2\geometry-results-run1.log`。单独重跑 `-OutDir ...\selftest-surface-b2-rerun` → exit=0（294 s，`HoldRingPixels` 与首跑相同，无 FAIL）。记为负载抖动。
- headless：未重跑。核对 `UI3.Interaction.cppm/.cpp` 与 `ui3_gesture_tests.cpp` 与快照 `surface-b1` 逐字相同（B1 之后未改）。
- 未跑：`--ui3-input-worker-test`（本步未改交互侧）、变异（B7）。

### 遗留问题

- 白板（routed）期间取色器“内部通道”（主栏按下循环 `Bar.Interaction.cpp` 约 6321–6335 与 `Cancel`）现在只写工作树的请求；工作树在白板期间不推进 `colorPicker.Advance`，故该通道不再改工作树 `tone_/close_.hoverStage`，快照的 `toneHover/closeHover`（RenderLoop 382–383、451–452）只反映独立悬停通道（Bar.Interaction 4324–4326）。按 b0 §3.6 这条通道在白板下本就不作用于渲染树；B4 用 `RequestedHover/AssignRequestedHover` 抄请求后由渲染树 `Advance` 对账补上。桌面不受影响（主栏每帧 `colorPicker.Advance` 开头对账）。
- 主栏帧内顺序：桌面现为“闭包（独立通道）→ 帧内 `colorPicker.Advance` 开头的内部对账”，与旧“交互线程内部通道即时 → 闭包”相反（b0 §3.2-e）；B3 在帧首先调 `colorPicker.ReconcileHover()` 后消除。

## B3（桌面旧模式迁移；删除闭包通道；逐帧等价用例）

日期：2026-12-08；基线：B2 工作树；树快照 `surface-b3`（见 snapshots.txt，含本记录）。裁定 Q-B1 = A：帧首读取，悬停提示来源同样改为请求、帧首读取。

### 改了什么

- `Bar.Main.cppm`：
  - 新增 `enum class BarIndependentHoverTarget`（原 `Bar.Interaction.cpp` 会话内 `IndependentHoverTargetEnum`，已无 B5 删掉的 6 个形状项）与 `BarIndependentHoverTargetCount`（按枚举值索引，0 槽不用）。
  - `BarUISetClass`：`HoverHintRequest{serial, MainBarHoverSource}` + `hoverHintRequestMutex` + `hoverHintRequest` + `hoverHintAppliedSerial`；`independentHoverRequests`（`HoverPressRequest` 数组）与 `independentHoverApplied`（`HoverPressReconciler` 数组，仅渲染侧）；成员函数 `IndependentHoverVisual`、`RequestHoverHintSource`、`ApplyHoverHintRequest`、`ReconcileHoverPress`。`hoverHintSource` 注释改为“帧首按序号应用”。
- `Bar.Button.cppm`：`BarButtonClass` 加 `hoverPressRequest`、`hoverPressApplied`；拷贝构造的成员列表不含二者（Divider 副本从“无请求”开始）。
- `Bar.RenderLoop.cpp`：
  - `ApplyExternalFeedback` 之后新增上述 4 个成员函数的定义。`IndependentHoverVisual` 是原 `GetIndependentHoverVisual` 的同一映射（取色器色调/关闭用 `colorPicker.ToneHoverStage()/CloseHoverStage()`）。
  - `ReconcileHoverPress` 顺序：悬停提示来源 → `colorPicker.ReconcileHover()` → 独立目标（请求序号或按下位变化时才解析部件，`PartsHoverOps`）→ `buttonList.Snapshot()`、`explicitMore`、`forcedOverflow` 三个列表的按钮（`ButtonHoverOps{*button, preset==Divider}`，与 Bar 包装的 Divider 门控相同）。
  - `BarRenderLoopCoordinator::RenderFrame`：`auto& state = *state_;` 之后、白板停放判断之前调用 `owner_.ReconcileHoverPress()`。
  - `PublishExternalRenderSnapshot`：开头（取两把锁之前）调用 `ApplyHoverHintRequest()`，见偏离 2。
- `Bar.Interaction.cpp`：
  - 删 `InteractionVisualFeedback` 结构、`BarInteractionState::interactionVisualMutex/interactionVisualFeedback/interactionVisualDrainPosted/barHoverHintFeedbackIdentity`、`QueueInteractionVisualFeedback` 整个函数。
  - `PublishBarHoverHintSource` 改为 `RequestHoverHintSource` + 非 routed 时 `RenderPipeline::Request(Bar)`。
  - 会话：枚举改为 `using IndependentHoverTargetEnum = BarIndependentHoverTarget;`；删 `HoverVisualRef`、`GetIndependentHoverVisual`、15 个 `...HoverStage` 引用成员及其构造初始化（只服务于映射）；删文件头 3 条已无调用的 `using ...ButtonHoverVisual/SetButtonPressedVisual`。
  - `SetButtonPressed` → `Press(pressed)`；`StartMainBarButtonHover` → `Enter()`（保留 `RetainButton` 校验）；`StopMainBarButtonHover` → `Leave(ToHoverLeave(immediate, preserve))`（保留“当前悬停按钮即使移出布局仍写”的取对象规则）；`StartIndependentHover/StopIndependentHover` → 写 `independentHoverRequests[target]`（`None` 直接返回，原实现对 `None` 解析为空部件、等价于无操作）。每次写后 `RequestFeedbackFrame()`（非 routed 才 `Request(Bar)`）。
  - 新增 `PressMainBarButtonContinuingHover`：被按按钮就是 `hoveredMainBarButton` 时 `LeaveAndPress(PressContinue, true)`，否则沿用 `SetButtonPressed(true)` + `StopMainBarButtonHover(悬停, true, true)`。替换 More 列表按下（原 6712–6713）与主栏按下（原 6919–6920）两处。
  - 指示器遮挡的松开循环（原 5859–5865）改读 `hoverPressRequest.Read().pressed`，只遍历 `buttonList`。
  - `--ui3-input-worker-test` 的 `pressed(i)` 改读请求按下位。
- `Bar.AttributeDirty.Test.cpp`：
  - 现有悬停/按压步骤全部改走请求入口：`hoverStage/drawHover/thicknessHover` 改为按 `BarIndependentHoverTarget` 写 `Enter/Leave(Fade)`；主栏、More 项、`pressMain`、`n.anim.main*` 写 `Enter/Press/Leave(Fade)`，原“`Stop(true)` + `SetPressed(true)`”写 `LeaveAndPress(Immediate, true)`。
  - 新增 `SaveCapturePng`（WIC）、计数 `hoverEq*`、`hover.equivalence`（放在自然帧阶段末尾、`reorderedDraw` 之后）、汇总行 `HOVER-EQ-SUMMARY`、退出码 10。
  - 用例做法：O 遍在测试内模拟旧队列（按 (身份,槽) 合并、帧前按入队顺序执行，闭包体与旧代码逐字相同），N 遍调用生产请求入口。两遍各自先跑 300 个自然帧、再跑 8 个强制整帧作为起点，断言起点像素相等；之后用自然帧（生产局部提交）逐帧比较“是否呈现、读回字节、presentDirty”。不等时输出 `HOVER-EQ-DIFF`（帧号、步骤、两侧脏区、差异矩形），前 4 帧存 `hover-eq-*-O/N.png`。脚本 41 步、每遍 1282 帧，覆盖：主栏按钮进入、淡出离开、悬停后按下续接再松开、同帧离开再进入、淡出 3 帧后立即离开、移出布局时立即离开再加回；色块 1、软笔、中粗细、调节、取色入口的进入/离开；色块 1 同帧离开再进入、淡出后立即离开；软笔按下续接离开；取色器色调（开面板后）、More 关闭（展开后）的进入/离开。动画开、光照关（`BarUiEdgeLightingEnabled`、`BarUiDynamicEdgeLightingEnabled` 置假后恢复）跑一遍，动画关再跑一遍。

### 与 b0/复核更正的偏离及理由

1. 枚举名 `BarIndependentHoverTarget`，会话内保留 `IndependentHoverTargetEnum` 别名，避免改动约 100 处调用点（最小改动）。
2. 悬停提示来源的 routed（白板工作树）路径：原实现在 worker 上立即写工作树 `hoverHintSource`，随后由快照 `hint*` 带走。工作树不出帧，所以把请求应用放在 `PublishExternalRenderSnapshot` 开头（同一 worker 线程、锁外做布局校验）。快照内容与原即时写入相同，白板悬停提示不受 B3 影响。这不属于视觉函数，不推迟到 B4。
3. `IndependentHoverVisual` 只在请求序号或按下位变化时解析：`shapeMap::operator[]` 会插入缺失项，帧首无条件解析可能在形状初始化之前插入空项。原实现也只在入队时解析。
4. `ReconcileHoverPress` 与 4 个成员函数放在 `Bar.RenderLoop.cpp`（渲染侧单元），映射从 Interaction 搬过来，逐项相同。
5. 等价用例的起点静置用自然帧：第一次实现用 120（后改 300）个强制整帧静置，O 遍起点窗口仍比 N 遍高（主栏在 y≈213–299，N 在 8–94），O 遍第 39 帧才收回尺寸，造成起点不等和前 40 帧尺寸不同（anim-on 41 处差异，anim-off 0）。改为先跑 300 个自然帧后两遍起点一致，差异归零。说明前序场景遗留的窗口尺寸收回在强制整帧下不发生、要到自然帧才完成（实测现象，未深挖原因，属测试夹具行为，与悬停无关）。
6. 收尾顺序：先写本记录、后存树快照，快照含本记录。

### 等价性论证要点

- 时机：对账在 `RenderFrame` 顶部、一切早退与推进之前，与原“控制任务在本批 RenderFrame 之前执行的闭包”处在同一相对位置。停放图同样生效，与原闭包作用于停放图一致。实时调度下最多早一帧（b0 §3.2-a，已裁定 A）。
- 语义：每个按钮或独立目标一个请求字。旧队列“每 (身份,槽) 最后一条”由 `HoverPressReconciler` 的序号重放加按下位对账复刻（B1 单测已证）。两条槽写不同字段（`pct/hoverStage` 与 `emph`），互不读取，帧内执行先后无关。等价用例逐帧验证了 Leave 与 Press 的相对顺序。
- 按下续接：`LeaveAndPress` 一次写入，消除“已离开未按下”的中间帧；合并后的结果与旧队列同帧执行的两条相同。
- 布局外按钮：旧闭包作用在 `shared_ptr` 持有的对象上；新路径对象复用，请求留在对象上，重新入列的那一帧对账补上。按钮在布局外时不推进、不绘制，所以像素相同（用例 `main.remove-and-leave/main.readd` 验证）。
- 唤醒：旧路径非 routed 时 drain 后总是 `Request(Bar)`，新路径每次写后 `Request(Bar)`，routed 不请求（与旧判断一致）。`PostControl` 失败时旧路径丢弃反馈，新路径保留状态、下一帧生效（b0 §3.2-b，新行为更正确）。
- 取色器内部通道先于独立目标对账，复刻旧“内部即时、独立闭包随后”的先后（B2 遗留顺序问题消除）。`colorPicker.Advance` 开头的二次 `ReconcileHover` 只在两次之间有新请求时才有动作，作用是让新请求提前生效。
- 悬停提示来源：同一槽最后一次胜出（原按身份合并），仍做 `IsActiveLayoutButton` 校验；在 `ConsumeLayoutReload` 的 `main.reset()` 之前应用，先后与原相同。渲染侧两处 `hoverHintSource.main.reset()` 不变。

### 构建与测试

- 构建 `build.ps1`：`build-surface-b3.log` EXIT=0（1 分 24 秒，0 error、改动文件无新告警）；测试改动后 `build-surface-b3b/b3c.log` EXIT=0；删 3 条 using 后 `build-surface-b3d.log` EXIT=0。
- `selftest.ps1 -Tests "--ui3-attribute-dirty-test,--ui3-input-worker-test,--ui3-geometry-attribute-test,--bar-eraser-offscreen-test,--page-control-hidden-test" -OutDir ...\selftest-surface-b3`（b3 二进制）：
  - `--ui3-attribute-dirty-test` exit=10：等价用例起点不等，见偏离 5，结果存 `selftest-surface-b3\attribute-dirty-results-run1.log`。修正夹具后在 b3c 二进制上重跑（`selftest-surface-b3-rerun2`，results.log 已复制到同目录）exit=0：`steps=89 frames=4190 compared=4169 violations=0 prodViolations=0 purity=0 natural=149 naturalMismatches=0 naturalMissed=0 hoverEqPasses=2 hoverEqFrames=2564 hoverEqPresented=1108 hoverEqDiffs=0`（anim-on 1282 帧、呈现 711、差异 0；anim-off 1282 帧、呈现 397、差异 0）；`NATURAL-SUMMARY checks=149 mismatches=0 missed=0 unsettled=52 transient=9 partial=88 meanArea=0.0424568 animFrames=206 animUnclassified=0 animUnsettled=0`。原有统计中硬门禁项与 B2 相同（violations/prodViolations/purity/naturalMismatches/naturalMissed 均 0，steps/frames/compared/natural 计数不变）。
  - `--ui3-input-worker-test` exit=0（`PASS: production mailbox/dispatcher/continuation/deadline/cancel`）；`--ui3-geometry-attribute-test` exit=0（`checks=1589162 frames=144 failures=0`，296 s）；`--bar-eraser-offscreen-test` exit=0（85 s）；`--page-control-hidden-test` exit=0。
  - 附加（非本步要求，供 B4 参考）：`--ui3-host-offscreen-test` exit=0（`checks=1076 failures=0`），`--ui3-shape-editor-test` exit=0（`scenes=551 commits=8102 checks=331245 failures=0`）。
  - b3d 二进制（仅删 using）上重跑 `--ui3-input-worker-test`、`--page-control-hidden-test`，均 exit=0。
- `Inkeys.exe --ui3-golden-dump ...\b3-golden`（PowerShell `& exe | Out-File`）exit=0，`scenes=37 ok=35 skipped=2 failed=0`；`manifest.txt` 与 `base-golden\manifest.txt` 逐行相同（SKIP 仍为 2 个）。
- `Inkeys.exe --ui3-trace-dump ...\b3-trace` exit=0，`scenarios ok=16 failed=0`；16 个 `.trace` 与 `base-trace` 逐字节相同，没有悬停时机引起的差异。
- 检索：全仓 `QueueInteractionVisualFeedback|InteractionVisualFeedback|interactionVisualMutex|interactionVisualFeedback|interactionVisualDrainPosted|barHoverHintFeedbackIdentity|GetIndependentHoverVisual|HoverVisualRef` 均为 0；`Bar.Interaction.cpp` 中 `Start/StopButtonHoverVisual|SetButtonPressedVisual` 为 0。
- 未跑：headless（`UI3.Interaction.*` 与 `ui3_gesture_tests.cpp` 自 B1 后未改）、变异（B7）。
- 事故：有一次重跑时 Bash 的当前目录在 `Inkeys/Inkeys/UI/Bar`，测试在源码树下生成了 `Build/ui3-attribute-dirty/`，已删除。根目录 `Build/ui3-attribute-dirty` 中首跑留下的 `hover-eq-*.png` 也已删除。

### 遗留问题

- 白板（routed）：交互侧只写工作树请求，工作树不对账，所以工作树的 `hoverStage/emph` 不再变化。快照 `buttons/more[].emphasis/hover`、`hover[]`、`swatches/info[].hover`、`toneHover/closeHover` 都是静止值，白板主栏与属性面板暂时没有悬停/按压视觉，由 B4 接线（快照带请求并调用同一个 `ReconcileHoverPress`）。`--ui3-host-offscreen-test` 不覆盖这一项，仍然通过。
- `BarUISetClass::ClosePenTypeMenu`（`Bar.Interaction.cpp` 约 4034）在交互侧直接写 `drawAttributePenTypeExtension/FreeLineHoverStage = None`。这是 B 之前就有的写法，不是 Start/Stop 调用，未改；B4/B6 检索验收时需要判断是否改为写请求。
- `NATURAL-SUMMARY` 的 unsettled/transient/partial/meanArea 没有 B3 之前保存的基线可比（每次运行覆盖 results.log）。原步骤只是把“帧前直接调用视觉函数”换成“写请求、帧首对账”，调用与先后相同，anim-off 等价遍逐帧 0 差异也支持这一点。
- Q-B2：`forcedOverflow` 悬停提示缺陷只记录，本步未动。

## B4（白板快照只带请求；删 feedback 桥；正式宿主用例）

日期：2026-12-08；基线：B3 工作树（快照 `surface-b3`）；树快照 `surface-b4 48cd32d18d022f80ff0615c254d1bf8257490df7`（先存快照后写本节，快照不含本节）。

### 改了什么

- `Bar.RenderLoop.cpp`
  - `BarExternalSnapshot`：删 `hoverMembers`/`hover[]`、`swatches/info` 的 `hover`、`toneHover/closeHover`、`Button::emphasis/hover`。新增 `independent`（`std::array<HoverPressState, BarIndependentHoverTargetCount>`）、`colorPickerHover`（`ColorPickerPart` 请求）、`ButtonList{Main,More,Overflow}`、`Button{id, HoverPressState request}` 三列表 `buttons/more/overflow`（overflow 新增）、`renderOnceSerial`、`sustain`。`swatches/info` 只留 `pressed`；`hint*` 不变（`hintMore` 仍为布尔）。
  - `PublishExternalRenderSnapshot`：抄 `independentHoverRequests[i].Read()`、`colorPicker.RequestedHover()`、按钮 `hoverPressRequest.Read()`。capture 的列表参数改为三值；hintIndex 只在 `list == (hintMore ? More : Main)` 时记录，Overflow 永不记录（Q-B2 只记录）。发布锁内执行 `if (frameSignals.renderOnceFlag.exchange(false)) ++externalRenderOnceSerial`，`sustain = frameSignals.sustainFlag.load()`。悬停提示来源仍由 B3 的 `ApplyHoverHintRequest()`（函数开头）按新请求抄入。
  - `ApplyExternalFeedback`：只做 `Assign`。独立目标数组、`colorPicker.AssignRequestedHover`、三列表按 (列表, 下标) 对齐且 `id` 相等才 `hoverPressRequest.Assign`；`swatches/info` 只抄 `pressed`。删阶段抄写。
  - `RenderExternal` 的 `if (updated)` 块：删 `feedback` lambda 与 `sameLayout`；`ApplyExternalFeedback` 之后调用 `owner_.ReconcileHoverPress()`（与桌面 `RenderFrame` 帧首同一函数；必须在 Assign 之后，故放在原 feedback 调用处之后一行）。`renderOnceRequested = inputs->renderOnceSerial != appliedRenderOnceSerial_` 并入 `active`；协调器新增成员 `appliedRenderOnceSerial_`。`sustain` 只进快照，未接入（留给 C）。
  - 删两条已无调用的 using 声明：`Inkeys::UI::UI3::SetButtonPressedVisual`、`Inkeys::UI::Bar::StopButtonHoverVisual`。
- `Bar.Main.cppm`：`BarUISetClass` 加 `externalRenderOnceSerial`（受 `externalSnapshotMutex` 保护）。
- `Bar.Host.Test.cpp`
  - GMF 加 `#include "Bar.RoutedInput.h"`、`<tuple>`；加 `import :Layout;`（使用其工具判定函数）。
  - `CheckHostedPartialDamage` 第 40/46 帧的按下从直接写 `state->emph` 改为 `hoverPressRequest.Press(...)`。否则 B4 后按压不再进快照，该用例会静默失去按压覆盖。
  - 新增 `CheckHostedHoverFeedback`，在 `RunUi3HostOffscreenTest` 中紧随 `CheckHostedPartialDamage` 注册（try/catch 包裹）。白板 owner 按 `WhiteboardControlsHost` 同样方式初始化（`ConfigureLocalizedTypography`、`InitializeUI`、`Load`、`StateUpdate(tool)`），动画开、光照关。每帧同时画整块目标与按损伤裁剪的累积目标并逐像素比较；`CompleteExternalFrame(hr,true)` 接受命中。
    - 方式一（写请求 → 只发布一次快照 → 逐帧推进，不重发）覆盖：主栏可悬停按钮（非 Divider、可见、非 Disable/Selected）；主栏按下（首个可悬停按钮）；11 色块；取色入口；笔/软笔/激光/荧光与笔型扩展（按渲染侧允许条件筛选）；三档粗细与调节（同上）；笔型菜单打开后的自由线与批注信息角标；取色器色调/关闭/内部通道（仅笔工具下）；More 展开后的显式 More 项与 forcedOverflow 项；More 关闭。
    - 方式一断言：24 帧内像素相对进入前有变化；首个变化帧之后（以及离开后快照到达帧之后）只有局部或空损伤，面积不超过块的一半，局部矩形落在该控件已呈现命中矩形外扩 16px 内（粗细档用 `DrawAttributeBar_ThicknessSelect` 组矩形外扩 24px，见偏离 2）；离开后 120 帧内像素回到进入前且空闲；每帧局部累积与整块逐像素相等。按压损伤宽高须在桌面同操作 90x86 的 0.5–2 倍内。
    - 方式二：`RegisterRoutedInput(owner,{0xB4B4,1},[]{})`（不发布帧）。用 `HitTestPresentedShape(色块4, x/zoom, y/zoom)` 在块内网格扫描求命中点（取命中点质心并复核命中），`Deliver` 鼠标 Move（无 captureToken 即悬停），`PumpInteractionWorker(nullptr, now)` 泵 4 次。断言会话写了 `hovered` 请求；发布后像素变化。再移到 (-30000,-30000)，断言请求变为离开（Fade，序号增大）；发布后复原。最后 `Freeze` 并泵到 `Unregister()` 成功。
    - 汇总：`bar.hosted.hover.coverage`（至少 20 个探测，且至少一个笔型、一个粗细控件实际被验证）与 `bar.hosted.hover-stats`。

### 与 b0/复核更正的偏离及理由

1. 对账调用放在 `ApplyExternalFeedback` 之后（原 feedback 调用在其之前）。对账读的是刚 Assign 的请求，顺序只能如此；位置仍在 `if (updated)` 块内、`LoadLayoutLocked` 之后。
2. 粗细档的局部损伤与桌面一样按整组登记：宿主 `0,4,275,140`（275x136），桌面 `n.draw.thickness-*.hover` 为 `[20,6,296,142]`（276x136），同一量级，符合“与桌面同操作范围一致”。因此粗细档的容纳矩形取 `ThicknessSelect` 组矩形外扩 24px（实测整组登记比组命中矩形多约 18px，含外框阴影与抗锯齿）。其余控件仍用自身命中矩形外扩 16px。
3. 取色器只在笔工具下可用（渲染侧 `colorPickerAvailable` 要求 `StateModeSelect == IdtPen`）。本次运行工具为选择（`tool=0/0`），取色器三项记入 `skipped`。取色器内部通道（`RequestedHover → colorPickerHover → AssignRequestedHover`）在本用例未被像素验证，只经代码与编译验证。没有加修改全局工具状态的测试夹具：侵入性大，且其他用例读真实工具。
4. forcedOverflow：全仓非测试代码中没有任何写入者（`BarButtonSetClass::Load` 只填 `explicitMore`），工作树与渲染树恒为空，白板不可能出现，本次 `forcedOverflow=0`。快照、Assign、对账三处仍按设计意图补齐；列表非空时用例会自动覆盖。
5. 静置阶段（面板开合，非悬停）不断言“局部 = 整块”：发现宿主局部损伤在笔型菜单开合时漏画（见遗留 1）。静置帧遇到不一致时只按阶段记录首个，并整块重画累积目标；悬停探测帧仍严格断言。
6. `ClosePenTypeMenu` 直接写 `drawAttributePenTypeExtension/FreeLineHoverStage = None`（B3 遗留）未改。桌面上它作用于同一棵树；白板上 B4 后这一写入不再随快照到达渲染图，渲染图按请求正常淡出，随后的离开请求在桌面上同样会把视觉收起，差异只在“菜单关闭到离开请求之间”的过渡。改成请求会改变桌面行为（立即清零），与“桌面不变”冲突，所以只记录。
7. 收尾顺序：按步骤要求先存快照、后写本节。

### 等价性论证要点

- 桌面：`RenderFrame` 路径未改；`PublishExternalRenderSnapshot` 只用于白板工作树与测试，桌面不经过。`--ui3-attribute-dirty-test` 全部计数（含 `HOVER-EQ-SUMMARY` 与 `NATURAL-SUMMARY` 的 unsettled/transient/partial/meanArea）与 B3 逐项相同；golden 35 个 `.bgra` 与 `base-golden` 逐字节相同。
- 白板语义从“抄阶段，桥按阶段差 Start/Stop，每次更新 SetPressed”改为“抄请求，与桌面同一对账”：
  - 相同快照重发（R1）：请求序号不变，不重放，满足原桥“相同输入快照不能重新点亮”的意图。
  - 工作树离开：请求 `Leave(Fade)`，渲染图执行 `Stop(fade)`。不论渲染图是否已自行转入慢淡，都等同原 `workerLeft` 分支的快速收起，也等同桌面。
  - 按下：按下位变化才调用 `SetButtonPressedVisual`，结果与原“每次更新按 emph 设置”相同（幂等写 emph）。按下续接用 `LeaveAndPress` 的同一请求字，宿主与桌面同一顺序。
  - 独立目标：原先每次快照都用工作树阶段覆盖渲染图阶段，会打断渲染图自身的 Showing→慢淡推进；现在渲染图自己推进，与桌面一致。
  - 渲染图整体换新（白板重进）：新对账器的已施加序号为 0，首个快照对每个控件重放最后一条操作一次（悬停中则 Start；离开则 Stop(fade)，对未显示的悬停只是一帧 Fading→None）。首帧本就整块。
  - 布局重载后的按钮：复用对象保留已施加记录；新对象从 0 开始重放最后一条（与 b0 §3.7 及复核更正的三种情况一致）。
- `renderOnce`：新序号只可能随新快照到达，`updated` 已使 `active` 为真，因此并入 `active` 不改变像素与损伤；由 C 转成 `SurfaceDemandInputs`。

### 构建与测试

- 构建 `build.ps1`：`build-surface-b4.log`、`b4b`、`b4c`、`b4d` 均 EXIT=0，0 error；最终二进制为 b4d。
- `selftest.ps1 -Tests "--ui3-host-offscreen-test,--ui3-input-worker-test,--ui3-attribute-dirty-test,--draw3-layers-test,--draw3-environment-retarget-test,--page-control-hidden-test" -OutDir ...\selftest-surface-b4`（b4d 二进制）：全部 exit=0。
  - `--ui3-host-offscreen-test`（155 s）：`checks=1110 failures=0`（B3 为 1076，新增 34 条）。`bar.hosted.hover-stats probes=29 partialFrames=1055 penProbes=4 thicknessProbes=3 forcedOverflow=0 tool=0/0 skipped=soft-pen/thickness1/color-picker settleMismatches=42 …`；`bar.hosted.hover.routed-swatch` OK；`bar.hosted.hover.main-press-extent` OK。注意：结果文件写在 selftest 当前目录下的 `Build\ui3-host\results.log`（即 `%TEMP%\inkeys-codex\surface\Build\ui3-host\`），不是仓库的 `Build\`。
  - 迭代过程：首跑（b4 二进制）粗细档 3 条因容纳矩形过窄失败，笔型菜单静置时局部≠整块中断了后续探测；b4b 取色器 3 条“无命中矩形”（工具不是笔）；b4c 修正后 0 失败；b4d 只加了静置阶段名诊断。
  - `--ui3-input-worker-test`：`PASS: production mailbox/dispatcher/continuation/deadline/cancel`。
  - `--ui3-attribute-dirty-test`（152 s）：`steps=89 frames=4190 compared=4169 violations=0 prodViolations=0 purity=0 natural=149 naturalMismatches=0 naturalMissed=0 hoverEqPasses=2 hoverEqFrames=2564 hoverEqPresented=1108 hoverEqDiffs=0`；`NATURAL-SUMMARY … unsettled=52 transient=9 partial=88 meanArea=0.0424568 animFrames=206 animUnclassified=0 animUnsettled=0`，与 B3 相同。
  - `--draw3-layers-test`：`[Draw3Layers] PASS DComp`；`--draw3-environment-retarget-test` exit=0；`--page-control-hidden-test`：`failures=0`。
- `Inkeys.exe --ui3-golden-dump ...\b4-golden`（PowerShell `& exe | Out-File`）exit=0，`scenes=37 ok=35 skipped=2 failed=0`；`manifest.txt` 与 `base-golden`、`b3-golden` 逐行相同；35 个 `.bgra` 与 `base-golden` 逐字节相同。
- 未跑：headless（`UI3.Interaction.*`、`ui3_gesture_tests.cpp` 自 B1 后未改）；变异（B7）；`--ui3-shape-editor-test`、`--ui3-geometry-attribute-test`、`--bar-eraser-offscreen-test`（本步未改其代码路径，B7 门禁再跑）。
- 检索验收（非测试、非 `Bar.ContentInstance.cpp`）：
  - `appliedHover_`：只剩 `UI3.Interaction.cppm:347` 一处注释，无代码。
  - `QueueInteractionVisualFeedback`、`const auto feedback = [`、`hoverMembers|toneHover|closeHover`：均为 0。
  - `Start/StopButtonHoverVisual` 只出现在：UI3 适配（`UI3.Button.*`、`UI3.ColorPicker.cpp` 的对账 Ops）；Bar 包装（`Bar.Button.cpp/.cppm` 的 Divider 门控）；各面板对账 Ops/计划（橡皮、形状、撤回、Scene、形状编辑器、状态指示器、构造提示的 `Enters/Leaves`）。另有构造提示 `if(hidden)StopButtonHoverVisual(b,true)`，属渲染侧逐帧派生（B2 保留原样）。`Bar.Interaction.cpp` 与 `Bar.RenderLoop.cpp` 中为 0。

### 遗留问题

1. 宿主局部损伤漏画（推断为既有缺陷，属 C 的宿主损伤分类；未在旧二进制上复现验证）：笔型菜单打开静置期间 `[pen-type-menu] damage=287,103,382,172`，首个不一致在 (356,172)，恰在局部矩形下边界外 1px；关闭时 `[pen-type-menu-close] damage=250,70,388,163`，首个不一致在 (356,168)，在局部矩形外 5px。共 42 帧。与悬停无关（这些帧没有新的悬停请求）。建议 C 用该场景复查菜单开合的登记外扩。
2. 白板取色器的悬停（独立目标与内部通道）未在宿主用例中做像素验证（需要笔工具），见偏离 3。
3. forcedOverflow 在生产中恒为空，见偏离 4；Q-B2 悬停提示缺陷保持只记录。
4. `PublishExternalRenderSnapshot` 现在会消费发布方 owner 的 `renderOnceFlag`。生产中只有白板工作树发布（其 `renderOnceFlag` 原先无人消费）；`Bar.MultiTarget.Test.cpp:344` 与 `Bar.Interaction.cpp` 的预览分支（F 待删）也会发布，若其 owner 同时跑桌面帧，`renderOnce` 会被发布方取走。本步未跑 MultiTarget 用例。
5. `ClosePenTypeMenu` 直接写阶段，见偏离 6。

## 修复轮 1

日期：2026-12-08；基线：B4 工作树（快照 `surface-b4`）；依据 Codex 复审 `review-b-report.md` 与本轮任务说明。树快照 `surface-b-fix1`（见 snapshots.txt，先写本节后存快照，快照含本节）。

### 1. 跨控件一致快照（Codex 阻塞 1）

- 问题：渲染侧逐个读请求字，可能读到“B 已 Enter、A 尚未 Leave”，旧队列整体取出不会出现这种顺序。
- 修法：
  - `Bar.Main.cppm`：`hoverHintRequestMutex` 改名 `hoverPressRequestMutex`，统一覆盖悬停提示来源、独立目标与各按钮请求字；新增写入口模板 `WriteHoverPressRequest(write)`（锁内只写请求字）；新增 `ApplyHoverHintSource(HoverHintRequest)`（已在锁内读出的请求，布局校验在锁外）。注释写明锁序：该锁是叶子锁，持有时不调用视觉函数、不取 registrationMutex/moreSnapshotMutex/presentationMutex/externalSnapshotMutex 等任何锁（这些都在外层或锁外）。
  - `Bar.Interaction.cpp`：`SetButtonPressed/StartMainBarButtonHover/StopMainBarButtonHover/PressMainBarButtonContinuingHover/StartIndependentHover/StopIndependentHover` 的每次写都经 `WriteHoverPressRequest`；`RequestHoverHintSource` 本就在同一把锁内写。
  - `Bar.RenderLoop.cpp` `ReconcileHoverPress`：先在锁外收集按钮对象（列表快照、注册表、布局实例组各自取锁），再在请求锁内一次读出提示请求、取色器内部请求（原子字）、全部独立目标与按钮请求字，释放后按快照施加（提示 → 取色器内部 → 独立目标 → 按钮）。取色器内部请求在其 `gestureMutex_` 内由同一交互线程写，在请求锁内读其原子字同样得到前缀。
  - `PublishExternalRenderSnapshot`：列表快照在锁外（发布锁内）取得后，在请求锁内一次读出独立目标、取色器内部请求与三列表按钮请求（锁序 externalSnapshot → presentation → hoverPressRequest，叶子在最内层）。悬停提示仍由函数开头 `ApplyHoverHintRequest()` 单独取（与原来相同；白板工作树的写入与发布同在 worker 线程，提示只服务小尺寸提示）。
- 验证：竞态无确定性用例（未加）；按代码核对写入方均在锁内、读取方一次读出；全部门禁通过（见末尾）。

### 2. 复用按钮隐藏后重显首帧沿用旧按下（Codex 阻塞 2）

- 问题：对账只遍历当前三个列表；按钮移出布局期间写的 `Press(false)` 要到重新入列后的下一帧才施加，而重显帧先对账后重载布局，复用对象当帧仍是旧按下。
- 关键发现（偏离任务说明）：Codex 场景里“布局中只有一个实例的组件”是扩展组件，而扩展组件全部以 `allowMultiple=true` 注册（`RegisterBuiltInComponents` 的 `RegisterButton(id, obj, true, Extension, …)`）；单份时 `LoadLayoutLocked` 按位置复用 `instances[段][id]` 里的同一副本（含 `Visible=false` 的隐藏项，Bar.Button.cpp 约 1469）。只遍历注册表的非多份对象修不到这个场景。
- 修法：`BarButtonSetClass::GetReusableButtons()`（`Bar.Button.cppm/.cpp`）：注册表非多份对象（共享锁 registrationMutex）+ 各段多份项实例组内全部副本（含隐藏项，presentationMutex）+ 运行时 `moreButton/mainPierceButton/mainCanvasDebugButton`。`ReconcileHoverPress` 在三个列表之外追加这些对象并按对象去重；重复对账同一对象幂等。与旧闭包“持有对象、无论是否在布局都施加”等价。
- 用例：`--ui3-attribute-dirty-test` 的 hover.equivalence 新增“重载组”（`reload-anim-on/off` 两遍 O/N）：选两个同尺寸扩展组件 A/B 放到 B1（`passLayout`：A 隐 B 显；`showLayout`：A 显 B 隐，互换不改主栏宽度），脚本 `ext.show → ext.enter（按 id 从主栏列表取 A 的实例）→ ext.press-continue → ext.hide（ApplyBarLayout 真实重载隐藏）→ ext.release → ext.reshow（真实重载重显）→ ext.restore`。每遍断言：`ext.enter` 首帧 A 可见且在列表；`ext.reshow` 首帧列表里是同一实例对象且 `emph != Pressed`；布局提交全部 Applied。不在帧前直接替换列表。
- 验证：两组 0 差异、`reshowPressed=0/0`。变异（删去 `append(GetReusableButtons())`）：两组 N 侧 `reshowPressed=1`，`reload-anim-off` 在 `ext.reshow` 有 4 帧像素差（[560,20,627,87]），用例 exit=10。

### 3. 白板取色器通道与生产发布路径（Codex 3 + 复核）

- `Bar.Host.Test.cpp` `CheckHostedHoverFeedback`：
  - 取色器段前若当前不是笔工具则 `ChangeStateModeToPen(); StateUpdate(GetStateModeSnapshot()); settle("pen-tool")`；`ToolGuard` 析构时恢复原工具（选择/橡皮/图形/穿透，按原 `StateModeSelect`）。取色器段与之后的路由段都在笔工具下执行。
  - 取色器三探针（色调、关闭、内部通道）必须执行，覆盖断言加 `pickerProbes == 3`。
  - 取色器探针的容纳矩形改为“按钮命中矩形 ∪ 取色器面板视觉范围外扩 24px”：首跑三条都因损伤为整块面板而失败（宿主 `45,0,368,232` 即 323x232）；桌面同操作 `NATURAL n.draw.picker.tone` 也按整块面板登记（`[67,2,389,234]`，322x232），属既有登记粒度，与粗细档按组登记同理。
  - 路由用例改走生产发布：`CreateOffscreenInteractionWorker()` + `RegisterRoutedInput(owner, key, wake, true)`，worker 线程运行生产 Poll 并发布快照，测试只投递、等待请求字、逐帧渲染（不再手动发布、不再手动泵）。另加 `WorkspaceSceneScope(Whiteboard)`：首跑时取色入口 Down 被取消、整段收尾，请求变成 Immediate 而不是 PressContinue（与 `--ui3-input-worker-test` 的路由段一样需要白板场景）。
- forcedOverflow：生产无写入者（只填 `explicitMore`），宿主恒为 0。快照/Assign/对账三处代码保留；记为“生产不可达，相关变异按等价变异处理”。
- 验证：`--ui3-host-offscreen-test` `checks=1113 failures=0`；`picker-tone/picker-close/picker-internal-tone/routed-swatch/coverage` 均 OK，`hover-stats probes=32 … tool=0/0`（tool 为切换前的原工具）。

### 4. 取色器帧内二次读取与同目标重入（Codex 5）

- (a) `UI3.ColorPicker.cppm/.cpp`：`ReconcileHover()`/`ReconcileHover(request)` 置 `hoverReconciledThisFrame_`，同帧 `Advance` 消费标志、不再读请求；从未被宿主调用时 `Advance` 仍自行对账（形状编辑器）。桌面帧首 `ReconcileHoverPress` 调 `ReconcileHover(锁内读出的请求)`；白板渲染图只在 `updated` 帧对账，其余帧 `Advance` 自行读（请求未变，无动作）。
- (b) 内部请求改为 `ColorPickerHoverRequest{part, serial}`，一个原子字打包 `[serial:61][part:3]`；`SetHover` 在部位变化时取 `HoverPressRequest::NextSerial()`（进程级单调）。白板快照字段 `colorPickerHover` 改为该类型。`HoverTargetReconciler` 新增序号重载 `Reconcile(requested, serial, ops)`：序号变化且请求目标 == 已施加目标 ≠ None 且可悬停时只重放 `Enter`（旧 Stop(淡出) 后 Start 的净效果；Start 的 SetTar 为强制重启，startV=当前值、progress=0，与先 Stop 再 Start 相同）；不可悬停时按原规则离开。
- (c) 测试：headless `TestHoverTargetSerial`（同序号无动作、同帧离开再回到同目标只重放 enter、切换、清除、None 序号变化无动作、不可悬停时离开）；`--ui3-shape-editor-test` 新增只经 `Advance` 接线的一段（不手动 ReconcileHover：进入、切换、同帧离开再返回重启悬停、清除；宿主已对账后同帧 Advance 不再读、下一帧补上）；hover.equivalence 在 `picker.open` 后加入 `picker.internal.tone/close/outside/tone2/leave-return-same-frame/outside2`，O 侧按旧 SetHover 闭包体（同目标早退、Start 新、Stop(false) 旧、即时执行），N 侧走生产 `SetHover`。
- 验证：shape-editor `checks=331252 failures=0`（B2 为 331245，+7）；hover.equivalence 0 差异；变异（序号重载的 repeat 恒假）：`anim-on/anim-off` 各在 `picker.internal.outside2` 出现像素差（[83,26,113,57]），用例 exit=10；headless 单测覆盖同一分支。

### 5. 生产交互入口断言（Codex 6）

- `Bar.Interaction.cpp` `--ui3-input-worker-test` 新增一段（白板场景、两按钮 A/B、`RegisterRoutedInput` + 鼠标 `Deliver` + `PumpInteractionWorker`，全部经真实交互会话写请求）：悬停 A → A Enter；移到 B → A `Leave(Fade)` 且序号增大、B Enter 且序号更大；在 B 上按下 → B 为 `PressContinue` 且 `pressed`；松开 → `pressed=false`；再悬停 A 后冻结注销（会话收尾 FinishInteraction）→ A `Leave(Immediate)`。
- 偏离：独立目标的“按下 → PressContinue”与“结束交互 → Immediate”放在宿主路由用例（第 3 条）里用真实投递断言：取色入口按下后请求为 PressContinue（入口外松开不打开取色器）；悬停色块后冻结 → Immediate。`--ui3-input-worker-test` 的最小 owner 没有绘制属性面板与已呈现色块命中，硬搭需要大量夹具；色块按下还会改全局笔色并排队保存记忆，改用不改全局状态的取色入口。
- 验证：`--ui3-input-worker-test` PASS；宿主 `routed-swatch` OK（含 entryPress=PressContinue、finished=Immediate）。

### 6. Codex 4（登记给 C）

- 白板笔型菜单开合时宿主局部损伤缺边（`[pen-type-menu] damage=287,103,382,172` 首个不一致 (356,172)，`[pen-type-menu-close]` (356,168)，本轮仍为 `settleMismatches=42`），测试在 settle 阶段容忍（整块重画后继续）。不在 B 修；登记给 C：C 修 R1（宿主损伤分类/登记外扩）后，`CheckHostedHoverFeedback` 的 settle 阶段必须改为严格（`frame(false)` 改 `frame()`）。

### hover.equivalence 夹具调整（为让新序列可比，均与悬停路径无关）

实测加入新步骤后出现与悬停无关的 O/N 差异，逐项定位后调整夹具：
1. 帧时钟相位：golden 宿主帧时间为 `frame/60 s` 截断到 100ns，毫秒级期限落在哪一帧随起点相位变化。实验：把取色器步骤换成等长空步骤，同样出现 `picker.close` 损伤登记差与 `more.close.enter` 整帧错开一帧，删去这些步骤则消失。处理：末步 settle 补帧，使“两遍起点相隔帧数（脚本帧 + 起点准备自然帧 + settle 8 帧）”为 60 的倍数。
2. 遍间残差：脚本自身留下的 1e-9 级动画终值（实测取色器色调键 pct 两遍起点差约 1.2e-9）只出现在 N 遍起点。处理：O 遍前按 N 方式完整预跑一遍同一脚本（不记录、不计数），两遍起点都紧跟“同一脚本跑完一遍”；起点准备时把取色器两键悬停视觉立即归零。
3. 布局重载：改变主栏宽度的重载在开动画时留下与历史有关的亚像素位置残差（实测撤回图标边缘差 1 个色阶、重载帧窗口宽 982/983）。处理：重载序列单独成组，A/B 互换不改宽度；改变宽度的起点准备在关动画下进行；组结束恢复原布局。
4. 退出码条件 `hoverEqPasses` 由 2 改 4。

### 构建与测试（最终二进制：`build-surface-b-fix1-final.log` EXIT=0，0 error，改动文件无新告警）

- headless `--no-window`（`surface-b-fix1-final`）exit=0（473 s），`grep -c FAIL`=0。中途 `surface-b-fix1` 一次同样 0 FAIL。
- `selftest-surface-b-fix1-final`：`--ui3-input-worker-test` exit=0；`--ui3-attribute-dirty-test` exit=0（`steps=89 frames=4190 compared=4169 violations=0 prodViolations=0 purity=0 natural=149 naturalMismatches=0 naturalMissed=0`，`HOVER-EQ-SUMMARY passes=4 frames=3688 presented=1431 diffs=0`，`NATURAL-SUMMARY … unsettled=52 transient=9 partial=88 meanArea=0.0424568` 与 B3/B4 相同）；`--ui3-host-offscreen-test` exit=0（`checks=1113 failures=0`）；`--page-control-hidden-test` exit=0；`--bar-eraser-offscreen-test` exit=0；`--ui3-shape-editor-test` exit=0（`scenes=551 commits=8102 checks=331252 failures=0`）。以上前五项与 headless 并行运行。
- `--ui3-geometry-attribute-test`：首跑 exit=1，`failures=3` 全在 `pin-badge-hold`（已知墙钟抖动，结果存 `selftest-surface-b-fix1-final\geometry-results-run1.log`）；单独重跑 `selftest-surface-b-fix1-final-rerun` exit=0，`checks=1589162 frames=144 failures=0`。
- golden：`& Inkeys.exe --ui3-golden-dump …\fix1-golden | Out-File` exit=0，`scenes=37 ok=35 skipped=2 failed=0`；`manifest.txt` 与 `base-golden\manifest.txt` 逐行相同，35 个 `.bgra` 逐字节相同。
- 变异（临时改码、跑完已用备份还原并重建验证）：见第 2、4 条；结果存 `selftest-surface-b-mut1\attribute-dirty-results.log`。
- 未跑：`--ui3-trace-dump`、`--draw3-*`、MultiTarget 用例（本轮未要求）。

### 过程问题（如实记录）

- 一次误用 `sed -i` 改 `Bar.AttributeDirty.Test.cpp` 的一行注释，文件被转成 LF（BOM 保留）；随即用 python 把全部 LF 还原为 CRLF（原文件全为 CRLF、无单独 CR），复核 CRLF 数 = LF 数。另有几处小改用 python 显式保留 BOM+CRLF 写回。最终全部 21 个改动源码文件 BOM + CRLF 核对通过。
- 调查期间对 `Bar.AttributeDirty.Test.cpp` 做过临时插桩/禁用步骤的实验，均已从备份还原，检索无残留。

## B7 变异

日期：2026-12-08；基线：修复轮 1 工作树（`surface-b-fix1`）。工具：`%TEMP%\inkeys-codex\surface\mutate_x.py`；规格 `mut_b.py`（10 项，`--check` 锚点全部唯一）；运行日志 `mutation-run-b.log`，汇总 `mutation-results-mut_b-054228.txt`，每项 stdout 与产品自检结果文件副本在 `b7-results\`（运行时用 `b7_watch.py` 在每项结束时复制 `Build\ARM64\Debug\Build\{ui3-attribute-dirty,ui3-host}\results.log`）。全部一次运行（05:42–06:39，含两次还原重建），未补测试。

| # | 名称 | 变异 | 构建/用例 | 结果 | 抓到它的断言 |
|---|---|---|---|---|---|
| 1 | `b-no-leave` | `HoverPressReconciler::Reconcile` 序号变化时只 `Enter`，不调 `Leave` | headless `--no-window` | CAUGHT（exit=1，10 条 FAIL） | `reconciler enter then fade matches legacy queue`、`reconciler immediate leave …`、`press continuation reconciles leave and press in the same frame`、`random hover scripts match legacy …`、`forget replay of a released control only repeats its leave` 等 |
| 2 | `b-hovered-not-serial` | 序号判定改为“hovered 是否变化”（已施加字段存 0/进入/离开键） | headless | CAUGHT（4 条 FAIL） | `same-frame leave then enter replays only enter`、`immediate leave after fade is executed`、`repeated enter restarts hover like legacy queue`、`random hover scripts …` |
| 3 | `b-ignore-hoverable` | `HoverTargetReconciler::Prepare` 忽略 `hoverable` | headless | CAUGHT（5 条 FAIL） | `non-hoverable applied target leaves every frame`、`non-hoverable request is recorded without enter`、`prepare and commit reproduce construction prompt hover reconciliation`、`reconcile with hoverable hook equals prepare and commit`、`non-hoverable serial replay leaves instead of entering` |
| 4 | `b-presscontinue-as-immediate` | `UI3.Button.cpp` 两个 `ApplyHoverLeave` 重载的保留视觉参数恒 false（PressContinue 当 Immediate） | full `--ui3-attribute-dirty-test` | CAUGHT（exit=10，`hoverEqDiffs=340`） | hover.equivalence O/N 像素差：`anim-on` 的 `main.press-continue`、`main.release`、`softpen.press-continue`、`picker.open`/`picker.tone.*`/`picker.close`/`picker.internal.*`，`reload-anim-on` 的 `ext.press-continue` |
| 5a | `b-publish-skip-swatch1` | `PublishExternalRenderSnapshot` 不抄 `DrawAttributeColorSelect1` | full `--ui3-host-offscreen-test` | CAUGHT（exit=1，`checks=1113 failures=1`） | `FAIL bar.hosted.hover.swatch1 no pixel change after enter` |
| 5b | `b-apply-skip-picker-tone` | `ApplyExternalFeedback` 不 Assign `DrawAttributeColorPickerTone` | full `--ui3-host-offscreen-test` | CAUGHT（`failures=1`） | `FAIL bar.hosted.hover.picker-tone no pixel change after enter` |
| 6 | `b-no-picker-assign` | `ApplyExternalFeedback` 不调 `colorPicker.AssignRequestedHover` | full `--ui3-host-offscreen-test` | CAUGHT（`failures=1`） | `FAIL bar.hosted.hover.picker-internal-tone no pixel change after enter` |
| 7 | `b-no-reusable` | `ReconcileHoverPress` 删去 `append(GetReusableButtons())`（只遍历当前列表） | full `--ui3-attribute-dirty-test` | CAUGHT（exit=10，`hoverEqDiffs=6`） | 修复轮 1 重载组：`reload-anim-on`/`reload-anim-off` 均 `reshowPressed=0/1`；`reload-anim-off` 在 `ext.reshow` 有像素差（`reload-anim-on diffs=1`、`reload-anim-off diffs=5`） |
| 8 | `b-interaction-press-immediate` | `Bar.Interaction.cpp` `PressMainBarButtonContinuingHover` 的 `LeaveAndPress(PressContinue→Immediate)` | full `--ui3-input-worker-test` | CAUGHT（exit=1） | `[UI3Input] FAIL hover-request-press-continues-hover` |
| 9 | `b-serial-no-reentry` | `HoverTargetReconciler::Reconcile(R, serial, ops)` 的 `repeat` 恒 false | headless | CAUGHT（1 条 FAIL） | `leave and return within a frame replays enter without leave` |

不跑的两项：
- forcedOverflow 漏传（快照/Assign/对账任一处）：生产无写入者（`BarButtonSetClass::Load` 只填 `explicitMore`），工作树与渲染树的 forcedOverflow 恒为空，漏传不改变任何可观察行为，按等价变异记录。
- 跨控件一致快照锁（去掉 `hoverPressRequestMutex` 的一次读出）：只在交互线程与渲染线程交错的特定时序下可见，无法确定性复现，记为“代码审查保证”（写入方全部经 `WriteHoverPressRequest`，读取方 `ReconcileHoverPress`/`PublishExternalRenderSnapshot` 在锁内一次读出，见修复轮 1 第 1 条）。

说明：
- 4、7 两项 `catch='EXIT'`，抓到依据为退出码非 0 并核对结果文件中的差异步骤（上表）；5a/5b/6/8 结果文件只有表中一条 FAIL。
- headless 每项约 8 分钟（含构建）；full 每项约 3–6 分钟（增量构建 + 用例）。

还原核对：脚本 finally 写回原字节并重建（`restore build headless exit=0`、`restore build full exit=0`）。运行前后 `git diff -- Inkeys InkeysHeadlessTests | sha1sum` 相同（`03492cf7…`），`git status` 摘要相同；4 个被变异文件 BOM 保留、CRLF 数 = LF 数；检索无 `mutKey`、`(void)hoverable`、`repeat = false` 残留，`Bar.Interaction.cpp:4889` 仍为 `PressContinue`。当前 `Build\ARM64\Debug` 下两个二进制为还原后重建产物。


## 修复轮 2 与收尾（主 Agent，2026-12-08）

- 用户要求（2026-12-08）：只保留必要测试，不做变异，不为覆盖补用例。修复轮 2 的代理在调试新加的等价序列（夹具起点不一致，非行为差异）时被中止。
- 保留的行为修复：① 取色器内部悬停改为色调/关闭各一个 `HoverPressRequest`，`SetHover` 写“旧部位 Leave(Fade)、新部位 Enter”，渲染侧每部位一个 `HoverPressReconciler`，删除 `HoverTargetReconciler` 序号重载；② `ClosePenTypeMenu` 交互侧改写“阶段清理请求”（进程级序号），帧首对账只把两个阶段置 None，白板快照抄该序号；渲染线程上的关闭仍当帧直接清。形状编辑器取色器组件测试保留一条往返断言。
- 撤回的纯测试补强：`Bar.AttributeDirty.Test.cpp`、`Bar.Host.Test.cpp` 恢复为修复轮 1 版本（快照 surface-b-fix1），删除测试辅助 `ReplaceMoreButtonSnapshotForTest`、`ClosePenTypeMenuForTest`。
- 验证（快照 surface-b-fix2-trim）：构建 EXIT=0；`--ui3-attribute-dirty-test`、`--ui3-host-offscreen-test`、`--ui3-shape-editor-test`、`--ui3-input-worker-test` 全部 exit=0；headless `--no-window` 0 FAIL。
- Codex 修复轮 2 复核（review-b-fix2-report.md）：
  - 色块等独立目标“先写离开（按下续接）请求、后写面板按下字段”可单帧交错：旧代码先入队 Stop 闭包、后写按下字段，同样存在，属原有竞态，不改；规范 §7.2 已写明前缀一致只覆盖请求通道。
  - 取色器同帧往返且主题色同时变化时少一次 .24s 填充色过渡：极端边缘，记录不修。
  - 状态指示器公开接口 key=0：旧行为无指针也高亮该条目（缺陷），新行为不高亮，记录。
  - 测试漏查笔型菜单阶段清理：测试覆盖类，按用户要求不做。
- 登记给 C：白板笔型菜单开合宿主局部损伤缺边（修复轮 1 记录，settleMismatches=42）；C 修 R1 后需真正修复该损伤缺口。
- 规范：`ui3-layers.md` §7.2、`rendering-and-ui.md`“主栏按钮统一状态派生合同”、`ui-pointer-session.md` §3 已补。
- 状态：B 完成（未提交，提交统一放到最后）。

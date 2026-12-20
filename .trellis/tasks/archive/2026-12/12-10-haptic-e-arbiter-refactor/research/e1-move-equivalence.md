# E1 搬运等价核对（G2）

基准：E0 完成状态（`ed2c8292` + E0 补丁，复原于 `%LOCALAPPDATA%\Temp\inkeys-codex\e0-tree`）。E1 只把 DC 的触觉逻辑搬进 `Draw3.HapticArbiter.inl` 的 `HapticArbiter`，最终判据为轨迹自检与 E0 基线逐条相同（84 场景 ×3 轮 PASS）。

## 状态

| 原 Run 局部 | 新位置 | 初值 |
| --- | --- | --- |
| `hapticCanvasBound` | `canvasBound_` | `OnRunStart` 置 false（同原初值） |
| `previousDrawingHapticsEnabled` | `previousDrawingHapticsEnabled_` | `OnRunStart(drawingHapticsEnabled_)`，与原 Run 开头取值同一时点 |
| `hapticCanvasRevision` | `canvasRevision_` | 0 |
| `hapticCanvasPointer` | `canvasPointer_` | `{}` |
| `hapticPresetTool` | `presetTool_` | `DrawingTool::Pen` |
| `hapticUiSource` | `uiSource_` | 空 |
| 成员 `haptics_` | `HapticArbiter::backend_`（DC 只持 `unique_ptr<HapticArbiter>`） | 构造注入 |

## 事件点

| 原块 | 新代码 | 守卫 / 顺序核对 |
| --- | --- | --- |
| 构造 B1：`SITE(1); if (haptics_) SetEnabled` | `SetTrace(trace_); Configure(enabled)` → `SITE(1); if (backend_) SetEnabled` | 同 |
| Begin（`initializeStroke`）：守卫 `Pen && haptics_`；诊断读 `hapticCanvasBound`；`BeginHapticContact`；日志；Begin 标记；`SITE(2); if(!matched){Detach; bound=false} uiSource.reset()` | 守卫 `Pen && Available()`；诊断读 `CanvasBound()`；`BeginHapticContact`、日志、标记留在 DC；其后 `OnCanvasContactBegin(matched)` | `Available()` ≡ `haptics_ != nullptr`；后三句原样搬入，顺序不变 |
| End（`consumeLatestSnapshot`）：守卫 `terminal && Pen && haptics_`；`EndHapticContact` 真时 `SITE3 Stop SITE4 if(cancelled){Detach; bound=false} reset` | 守卫改 `Available()`；块体 → `OnCanvasContactEnd(cancelled)` | 结果标记留在 DC；块体顺序不变 |
| seal：`if(haptics_){Reset 标记; window Reset; SITE5; Detach} bound=false; reset` | `if(Available()){Reset 标记; window Reset} OnSeal()` → `if(backend_){SITE5; Detach} bound=false; reset` | 窗口 Reset 仍先于 Detach |
| 掌触：`SITE(20); if(Pen && haptics_ && End(...)) Stop; else 0 标记` | `if(Pen && Available() && End(...)) OnPalmInterrupt(); else 0 标记`，`OnPalmInterrupt` = `SITE(20); Stop` | 短路顺序不变；SITE 标记移到 End 之后，轨迹文本不变（Site 只标注其后的后端调用；End 不产生标记） |
| Run 尾部：`SITE(21); if(haptics_) Stop` | `OnRunExit()` | 同；异常出口仍无触觉调用 |
| 触觉段：`if (haptics_) { ... }` | `if (Available()) ServiceFrame(hapticEnvironment)` | 见下 |

## 触觉段（`ServiceFrame`）逐项

- 读取替换：`window_.HapticPointerRevision()`→`env.PointerRevision()`；`window_.ConsumeHapticPointerLeave()`→`env.TakePointerLeave()`；`window_.ConsumeHapticPointer`→`env.TakePointer`；`window_.ResetHapticPointer()`→`env.ResetPointer()`；`window_.ActiveTool()`→`env.ActiveTool()`；`hapticPenContacts()`→`env.PenContacts()`；`drawingHapticsEnabled_`→`env.DrawingHapticsEnabled()`（三处读取位置不变）；`hapticNow()`→`Now()`（同实现）。
- 门禁表达式整体搬入适配器（G4 文本比对通过）：`FrameContinuousAllowed`、`CanvasGateOpen`（原 `canvasHapticsAvailable` 中 Pan / 抑制取窗口状态的那组）、`ClickGateClosed`。`CanvasHapticsAvailable(env)` = `env.DrawingHapticsEnabled() && canvasBound_ && canvasRevision_ == env.PointerRevision() && env.CanvasGateOpen()`，与原 lambda 的求值顺序和短路相同。
- `active` 两处循环：原范围 for 在循环开始时固定区间，循环体不改 `active`；新代码在循环开始时取 `ActiveCount()`，按下标读取视图。视图字段为原循环逐项读取的 `metricDeviceType/ended/awaitingReconnect/hapticEligible/lastInputSnapshot.source` 与纯函数 `HapticFeedbackForRuntime(*runtime)`，同一位置读取、无副作用。
- 诊断日志：`canvas_pointer` 移入适配器 `LogCanvasPointer`（实参逐字），仍受 `HapticDiagnostics::Enabled()` 守卫；`canvas_detach`、`canvas_gate`、`click_drop`、`click_gate`、`click_consume` 原文保留在仲裁器（实参改为 env 读取）。
- 轨迹标记全部随代码搬入，位置不变。

## 门禁结果

- G1：DC / cppm 无 `haptics_`、无 `IHapticBackend*` 成员；全仓后端原语只在后端实现、仲裁器、测试与旧原型目录（`scripts/e1_gates.py`）。
- G4：三处门禁表达式在基线与当前各一次，文本一致。
- G7：E0→E1 的 DC 差异只含触觉相关行。
- 轨迹：84 场景与 E0 基线逐条相同（3 轮）。

## Codex 审核处理（r1、r2）

- r1 阻塞：活动笔划读取时点已恢复（`ActiveStrokeSkipped/Source/Eligible/Feedback` 在原守卫后逐项读取）；Click 凭据在 `Run()` 作用域结束时释放（`HapticRunScope` → `OnRunScopeEnd`）；`SITE(20)` 回到 DC 原位置。门禁 v2：G1 禁止 DC 中任何后端式调用与 `IHapticBackend` 成员；G4 比较完整 `return` 表达式；G7 冻结 E0→E1 的 16 个 DC 差异块，并以 SHA-256 固定仲裁器 `.inl` 与 DC `.cppm`（`scripts/e1_gates.py`、`e1_blocks.json`）。
- r2 意见 `make_unique<HapticArbiter>` 新增无条件堆分配：**不采纳**。DC 构造本已包含大量无条件堆分配（容器成员、`metricsState_`、笔划池等），多一次约百字节的分配不改变构造失败语义；值成员需要把仲裁器（及其依赖的 DC 内部工具函数）移入模块接口，扩大改动面。
- 结果：E1 门禁 PASS；轨迹 84 场景与 E0 逐条相同（3 轮）。快照 `%LOCALAPPDATA%\Temp\inkeys-codex\e1-snapshot\`。

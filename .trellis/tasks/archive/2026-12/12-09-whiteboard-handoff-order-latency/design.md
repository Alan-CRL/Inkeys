# 设计：白板进出交接顺序与延迟修正

## 1. 现状时序（以进入白板为例）

```
Begin ─(等一轮)─ T0 快照 ─(快照回执不唤醒)─ 建窗 ─(建窗回执不唤醒)─ BeginShow ─ Host T1/T2
  └ WaitShown ─(派发后等一轮)─ Apply 显示白板 ─ Host T4 确认
  └ WaitWindowReady ─(派发后等一轮)─ 改挂设置(不唤醒) ─ 隐藏桌面组(不唤醒) ─ Host T5b
  └ Committed ─(派发后等一轮)─ Commit
```

括号里每处最多 250 ms（`StateMonitoring` 的 `WaitForProductRuntimeRevision(…, 250, true)`）。重叠区间 = “Apply 显示白板”到“隐藏桌面组”。

## 2. 显隐顺序（`Window.cppm` `PlanWhiteboardWindowOperations`）

| 阶段 | 进入（entering） | 离开 |
| --- | --- | --- |
| ShowDestination（T3） | `HideDesktop, ApplyBoard` | `MoveSetting, ApplyBoard, ShowDesktop` |
| PrepareCommit（T5a） | `MoveSetting` | `MoveSetting, RaiseDesktop` |
| Restore（B/C） | 不变：`RestoreDesktop, RestoreSetting, RestoreBoard` | 不变：`RestoreBoard, RestoreSetting, HideDesktop` |

- 进入时设置窗口仍挂在置顶的 Drawpad 上：owner 隐藏不会隐藏 owned 窗口，置顶 owner 的 owned 窗口本身置顶，所以 T3 到 T5a 之间设置窗口一直在白板之上，T5a 再改挂到白板。
- 离开时白板最小化会让它的 owned 窗口一起被系统隐藏，所以 `MoveSetting` 必须排在 `ApplyBoard` 前。T5a 再做一次 `MoveSetting`：放映在 T3 之后结束时，`Invalidate` 只回到 `RequestShownFrame`，不会重做 T3，owner 要在 T5a 按新目的地（`presentationEnded`）核定；owner 未变时这次改挂是幂等的。
- `PollHost` 中离开方向的 `optionalRootRaise = 1` 仍指向 T5a 第二项 `RaiseDesktop`，不用改。
- `ShowDesktop` 依赖 T3 回执里的实际输出（`status.frame.auxiliary`、放映状态），仍在 T3 计算，不变。
- `ApplyBoard` 离开方向在执行前采集焦点（`focusBefore`），随步骤一起移到 T3，语义不变。
- 回滚：Draw3 侧 B（T3/T4 失败）与 C（T5a 后失败）在产品侧都走 `Restore()`，用同一恢复序列按 T0 快照恢复桌面组、设置 owner、白板窗口，原本就覆盖“旧组已隐藏”的情况。Draw3 `Transaction` 的 B/C 选择逻辑不改。

## 3. 即时推进

### 3.1 协调器（`IdtState.cpp` `WhiteboardEnvironmentSwitch::Impl::Tick`）

- `PollHost` 派发了新一批动作时，不再立即返回，继续进入提交循环。
- 一批动作全部结束、调用完成回调后：若回调又 `Dispatch` 了新一批（`finished` 非空）且事务仍 Pending，则在本轮继续提交；否则返回。只回复 Host 的情况不再在本轮调用 `PollHost`，避免回复被拒（例如 Host 已有未取走的回执）时空转。
- 回调链有限：每次 `Dispatch` 都在推进事务阶段或走向结束，`retryPlainWindow` 只发生一次（`plainWindow` 置位后不再重试）。

### 3.2 主循环（`StateMonitoring`）

- `whiteboardSwitch.Begin` 或 `BeginRecreationIfRequested` 成功后置一个局部标志，下一次循环跳过等待，立即 `Tick`。

### 3.3 回执唤醒（`Window.cpp`）

- 新增判断函数：命令终态需唤醒协调线程的类型为 `WhiteboardTransition`、`WhiteboardCandidate`、`CaptureEnvironmentSnapshot`（带 `environmentSnapshot` 的）、`DesktopGroupVisibility`、`WorkspaceRootRaise`、`DestroyWhiteboard`、白板角色的 `Create`、`SetSettingOwnedByDrawpad`，以及带 `workspaceRequest` 的命令。
- overlay 线程：沿用 `workspaceProgressPending_` + `DrainWorkspaceProgress()`。`CaptureEnvironmentSnapshot` 的早退路径也补上。
- Settings 线程（`IsSetting(command.role)`）：`workspaceProgressPending_` 只归 overlay 线程，Settings 线程改为直接调用 `NotifyWorkspaceProgress()`。观察者回调只发布运行期修订号；执行标记是 `thread_local`，跨线程调用安全。
- 这些命令都只在白板交接与设置 owner 协调时出现，不会在 UI 动画时高频唤醒 `StateMonitoring`。

### 3.4 Draw3 确认帧唤醒（`Draw3.Host.cpp` 呈现回调）

- 环境事务进行中，呈现回调把 `frameResult` 从 Pending 改成 Presented/Occluded/Failed 时，调用 `input.PublishControlWake()`。否则绘制线程可能按 `environmentWait`（T4 首次观察缺帧后是 250 ms）空等才回到 `AdvanceEnvironment`。只加唤醒，不改确认条件。

## 4. 不改的东西

- `FrameConfirmation` 的分类别 15 s 无进展预算与 250 ms→2 s 退避；`WorkspaceRetryBackoffCap` 结算重试；`WorkspaceHandoff` 预算。
- Draw3 `Transaction` 状态表、回滚点、`Invalidate` 规则。
- 白板换窗重建（`WindowSteps` 中 `recreate` 分支）与 `directClose`。

## 5. 风险

- T3 隐藏与显示之间若恰逢一次 DWM 合成，会看到一帧裸桌面（用户已接受）。
- 进入时白板窗口显示的是 T2 隐藏准备的整帧；若某后端在隐藏期间没有保留呈现内容，显示瞬间可能出现一帧空白。现行顺序下桌面覆盖层压在上面，这个问题被遮住了；新顺序下它会直接暴露。需要实机确认（DComp 与 HwndFlip 两条路径）。

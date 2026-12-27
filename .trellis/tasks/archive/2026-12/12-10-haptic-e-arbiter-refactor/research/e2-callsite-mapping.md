# E2a 调用点映射（G5）

基准：清单 `haptic-callsite-inventory.md` §1.1（B1–B21）、§1.2（M1–M20）。E1 已把 DC 内全部后端调用搬入 `Draw3.HapticArbiter.inl`（`e1-move-equivalence.md`）。下表给出 E2a 后每个调用点所在函数、转移表编号（`e2a-transition-table.md` §2/§6）与白名单编号；“不变”表示命令、条件、顺序与 E1 相同（轨迹 G3 佐证）。

## 后端命令（B1–B21）

| 清单 | E2a 位置（仲裁器） | 转移表 | 变化 |
| --- | --- | --- | --- |
| B1 SetEnabled | `Configure` | — | 不变（另记 `attached_ = 0`，仅仲裁器内部状态） |
| B2 Begin 未匹配 Detach | `OnCanvasContactBegin` | #8/#8a | W1：保护窗口内不发命令（匹配与否），不清 Click 归属；未匹配使延后范围失效 |
| B3 End Stop / B4 取消 Detach | `OnCanvasContactEnd` | #8/#8a | W1：保护窗口内不发命令；延后范围失效 |
| B5 seal Detach | `OnSeal` | #8/#8a | W1：保护窗口内不解绑；延后范围失效 |
| B6 诊断快照 | `ServiceFrame` 开头 | — | 不变（只在完整触觉段；跳过路径服务不调用） |
| B7 绘制开关 Stop | `ServiceFrame` | #7 | 不变（保护中画布未绑定，本就不发） |
| B8 画布失效 Detach | `ServiceFrame` | #3 | 画布部分不变 |
| B8 Click 收尾 Detach | `ServiceUiLifecycle`（`ServiceFrame` 与 `ServiceClicksAndLifecycle` 共用） | #1/#2 | 硬撤销不变（立即 D）；W6：到期以发送时刻 +250（含）为界，仅后端仍绑定该 Click 时 D；W3：跳过路径同样执行 |
| B9/B10/B11/B12 范围请求 | `ServiceFrame` 未保护分支 | #6 | 不变 |
| B9/B11/B12（保护中） | `TakeRangeWhileProtected` | #4/#5 | W1：非合格书写延后（无命令）；W2：合格书写（含 B13 门禁）命令同 E1 |
| B13/B14 笔划 Tick / 身份不符 | `ServiceFrame` | #7 | 不变 |
| B15 换工具 / 开关重开预设 | `ServiceFrame` | #7 | 不变 |
| 新 B22 Attach / B23 Tick | `RestoreDeferredRange` | #9 | W1 增补：保护结束后恢复延后范围；Attach 后复查失败时 B22 Detach |
| B16/B17/B18/B19 Click | `ServiceClicks` #15 | #15 | 不变（未保护时）；W5：按激活序；失败丢弃后继续下一项 |
| B18（同笔直发） | `ServiceClicks` #13 | #13 | W5：保护窗口内同笔且后端仍绑定该 Click 时只 Click，不 D/A |
| B20 掌触 Stop | `OnPalmInterrupt` | #8 | W1：保护窗口内不停止（补记匹配结果标记）；延后范围失效 |
| B21 Run 尾部 Stop | `OnRunExit` | #16 | 不变；另清空 Click 状态 |

## 邮箱与状态（M*）

| 清单 | E2a 位置 | 变化 |
| --- | --- | --- |
| M1 发布 Click | DC `publishDrawThreadClick` | 不变 |
| M2 `hapticPenContacts` | DC lambda | 不变 |
| M3 `canvasHapticsAvailable` | 仲裁器 `CanvasHapticsAvailable` + 适配器 `CanvasGateOpen` | 不变（G4） |
| M4/M5/M18 Begin/End | DC 原位置 | 不变 |
| M6 seal Reset | DC 原位置 | 不变（保护中照常 Reset 邮箱，只不对后端发命令） |
| M7/M8/M9 凭据生成与发布者 | DC 原位置 | 不变 |
| M10–M13 段内读取 | `ServiceFrame` | 不变（读取位置与顺序同 E1） |
| M14 B14 Reset | `ServiceFrame` | 不变 |
| M15 门禁 Reset | `ServiceFrame` | 不变 |
| M16 Click Take | `ExtractClicks` | W5：每次服务一次批量提取进待发队列（≤8，按激活序稳定插入）；W3：跳过路径同样提取；W4：被门禁阻挡的保留至期限 |
| M17 播放前复核 `Current` | `ServiceClicks` #13/#15 | 不变 |
| M19/M20 `hapticEligible` | DC 原位置 | 不变；W4 门禁 `UnfinishedEligiblePen` 读取它 |

## 等待点（转移表 §6.5、§6.8）

| DC 位置 | 处理 |
| --- | --- |
| 环境泵返回 true | `serviceHapticClicks()` 后照原捕获 / 出队；`WaitForWake(environmentWait)` 取触觉期限上限 |
| 挂起白板 | 同上；`WaitForWake(250)` 取上限 |
| 白板重建、合成变化失败、恢复中 `continue`、`PrepareManualCanvas` 失败、帧延迟熔断、ULW 失败 | `continue` 前 `serviceHapticClicks()` |
| 激光 Hold 定时等待 / 载入重试 | 取上限 |
| 激光 Hold 期限计算失败的无限 `WaitDequeue`、普通空闲无限 `WaitDequeue` | `waitDequeueOrHapticDeadline`：无期限照原阻塞；有期限时捕获 → 出队 → 定时等待 → 再出队，取到记录在原位置处理一次 |
| 普通空闲载入重试 / 画布调试等待 | 取上限 |
| 光栅失败退避（16/250 ms） | 取上限 |
| 活动接触期限等待 | 有期限时取上限；无期限时橡皮空闲以触觉期限为限（`hasDeadline=true`），其余照原零超时 |
| 拒收接触节拍、纯上层 `WaitForFrameDeadline` | 取上限 |
| 帧节拍 `waitForPacedFrame`、提交前相位等待、`PrepareFrameLatency` 内部、泵回调内部、ULW 阻塞 `Map` | 不改（上限一帧或无可传超时，已知限制） |

静态核对：`scripts/e2a_gates.py`（G1、G4 含 W4 门禁表达式、G7 冻结 E1→E2a 的 16 个 DC 差异块 `e2a_blocks.json`）。

## E2b 增补（W7–W8，`e2b-hover-layer.md`）

| 调用点 | E2b 位置（仲裁器） | 变化 |
| --- | --- | --- |
| B12（未保护 / 保护中合格书写）、B15、B23 | 经 `TickPreset` | W7：绑定笔的悬停层为 Control（含路由沿用）且无未结束的合格笔划时，只登记绑定、不 Tick；已生效的预设先停止（B24）。否则命令同 E2a（以后端返回值记录预设状态） |
| B13 笔划 Tick | 经 `TickStroke` | 命令不变；不算悬停预设（B24/B26 不停止书写波形） |
| B3 / B20 Stop | `OnCanvasContactEnd` / `OnPalmInterrupt` | 命令不变；清除恢复资格（`presetWithheld_`），与 E2a 一致：抬笔后不预设 |
| 新 B24 Stop | `TickPreset`、`ApplyHoverLayer` | W7：Canvas→Control 边沿，已绑定、预设在生效、无笔接触与未结束的合格笔划、不在保护期 |
| 新 B25 Tick | `ApplyHoverLayer` | W7 增补：Control→Canvas 边沿恢复被屏蔽的预设（门禁与绘制开关允许、无笔接触） |
| 新 B26 Stop | `OnRouteResult`（DC 在 Pen 的 `RouteDown` 后调用） | W8：Claimed、同笔、已绑定、范围代际未变、预设在生效、无未结束的合格笔划、不在保护期 |
| 新 M：可信悬停样本 | `IHapticEnvironment::TrustedHoverSample` → `WindowController::ReadTrustedPenHover` | 只读；每段一次 |
| 新 M：上层提交键 / 只读层命中 | `UpperLayerKey` / `HoverHitsControl` → `TargetInputRouter::HitStateKey` / `HitLayerReadOnly` | 只读，绘制线程；每段至多一次命中 |
| 新 M：Leave 时刻 | `PointerLeaveQpc` → `CanvasPointerMailbox::LeaveQpc` | 只读，每段一次 |
| 新 M：补醒请求 | `WantFreshHoverSample` → `WindowController::RequestTrustedHoverWake` | 绑定笔悬停层未判定时每段一次；与发布方栅栏配对 |

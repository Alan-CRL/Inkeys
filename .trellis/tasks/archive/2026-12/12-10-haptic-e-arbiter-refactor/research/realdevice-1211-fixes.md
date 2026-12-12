# 实机 12-11 第一轮修正（真实设备反馈后）

## 1. 实机结果（Surface 笔，日志 `Build/ARM64/Debug/Inkeys/Logs/2026-12-11T21-22-42.log`）

用户反馈结果比改造前糟。日志核对结论（Codex Astra 只读诊断见 `codex-realdevice-1211-review.md`，下列为主 Agent 复核后的结论）：

- **A. 按钮**：全场 78 次点击都 `click_consume sent=1`、`send kind=discrete hr=0`、强度 0.5，约 250–310 ms 后到期解绑（内含 Stop）。Astra 把“变弱”归因于到期 Stop，**不采信**：HEAD 在 250 ms 后同样经 `canvas_detach source_current=0` → `DetachPointer`（内含 Stop）。用户随后确认：**只有“进入白板”不震**，退出白板等其他按钮正常。
  - 进入白板：点击发出后 7 ms 建窗、约 120–150 ms 白板窗口显示并 `SetForegroundWindow`（`Window.Whiteboard.inl` ApplyTransition），笔悬停进入新窗口；退出白板的窗口变化在点击后约 400 ms。程序侧命令序列两者相同。推断：新窗口在悬停笔下出现 / 取得前台时，系统或笔丢弃了尚未播完的离散波形（日志无法直接证明，靠本轮补发实机验证）。
  - “变弱”另一可能：改造前问题 2 的系统强度书写波形在控件上误播，掩盖了 0.5 强度点击；E2b 屏蔽后只剩 0.5。用户裁定先保证都震，强弱之后再调。
- **B. 画布**：整场只有 6 次 `send kind=continuous`。主因：笔点主栏进白板时一直在范围内，进入新白板窗口那刻准入仍关闭 → `continuousAllowed=false` → `ResetPointer` 清掉范围；笔不离开范围就没有新的 Enter，之后所有 RTS Down 都 `await_range`、无书写波形。邮箱逻辑与 HEAD 相同（原有缺口），但这条操作路径必现。21:23:28 之后 gen 50/52/53 为激光笔期间，按设计不震。悬停 withhold 4 次之后都是点击控件，属设计行为，不改。
- **C. 锁屏后白板失效**：锁屏在 21:23:35–21:24:15；解锁后 PPT→白板（tx=37）切换中 150 ms 内第二次点白板键，事务卡在 T2 直到退出（83 s，`safeFailure`）。与触觉无关（Astra 同意），**按用户裁定记为后续处理**，需先给切换事务补诊断日志。

## 2. 本轮改动

1. **进入白板补发**（`Draw3.HapticArbiter.inl`）：Click 归属记录首次发送时刻与当时的绘制目标（`MakeUiClick`）。服务点（`ServiceUiLifecycle(env)`）中，若后端仍绑定该 Click、首次发送后 `ClickReplayWindowMs`=1000 内、绘制目标已提交为不透明窗口且发送时不是这个已提交的不透明目标，补发一次（`click_replay` 日志），保护窗口从补发时刻重算。退出白板提交的是透明层、白板内普通按钮目标不变，都不补发。
2. **切换期间保持归属**：切换事务进行中（`EnvironmentPending`）且尚未补发、仍在 1000 ms 内时 `Protected` 为真（`HeldByTransition`），`NextDeadlineMs` 以 10 ms 轮询，避免切换超过 250 ms 时 Click 先到期。
3. **门禁恢复补登记**（`Draw3.HapticRequest.h`、`Draw3.WindowControl.*`、仲裁器）。RTS 模式下画布窗口只收到 Enter / Leave / CancelMode（实机日志无任何 Update / Down），不能靠悬停 Update 补登记（Codex r1 #3）。改为：
   - 门禁关闭的重置改用 `ResetForGate`：把由悬停消息建立的范围（`!inContact`）留作候选；`Reset`（Leave、取消、窗口换绑、B14）及 `ClearRange` 的其他调用（身份冲突、取消终态）一律作废候选，新建真实范围也作废。
   - 范围记下建立它的窗口（`Observe(..., window)`）；门禁由假变真且未绑定时 `rearmPending_`，`Rearm(当前场景目标主窗口)` 以新代际重建一次范围（`rearmed=true`），RTS 接触未结束返回 -1 保留候选、接触结束后再试。
   - 补登记的范围不是重入，不结束 Claimed 路由沿用（否则按完控件停在其上方、切换选择模式后会在控件上预设，即问题 2 的路径）。
   - 补登记的预设在悬停层确认 Canvas 前暂缓（`hover_withhold reason=unconfirmed`），确认后由 ApplyHoverLayer 恢复；落笔的书写波形照常。
4. **补发比较对象**（Codex r2 #4）：每个服务点 `TrackEnvironment` 记录最近一次已提交的不透明目标（透明层提交为 0），发送时存入 `opaqueBefore`；补发要求当前已提交的不透明目标与之不同。退出白板回滚到原白板不补发。补发前复查 W4 Click 门禁。
5. **适配器**（`Draw3.DrawingController.cpp`）：`TargetWindowKey`、`OpaqueTargetCommitted`、`EnvironmentPending`（`observer_.environmentPending`）、`ResetPointerForGate`、`RearmPointer`；轨迹接缝 `ITraceSink::EnvironmentForTest`。
6. **等待期限**（Codex r1 #2）：保持归属期间 `NextDeadlineMs` 取 `min(now+10, firstSentAt+补发期限+1)`，不因已过的 250 ms 期限变成 0 空转。
7. **Codex r2–r4 追加**：
   - 补登记遇 RTS 接触未结束返回 -1、保留候选，接触结束后再试（`rearmPending_`）；异笔落笔、取消、身份冲突、新范围都作废候选；接触消息建立的范围不作候选。
   - 补登记的绑定（`canvasPointer_.rearmed`）在所有预设路径（B12、B15 换工具 / 重开绘制震动、#9 延后恢复、B25 恢复）都要求门禁重置后的可信 Canvas 命中；同笔的旧路由沿用（含上一笔的 Canvas 路由）不算确认，Claimed 仍阻止。
   - **准入封口（白板翻页、切换）也保留同窗候选**（`sealPresentationContacts` 改用 `ResetHapticPointerForGate`），`OnSeal` 置 `rearmPending_`。实机日志 21:23:03–04 翻页之后 05–08 的三笔 `await_range` 正是这条路径（B 问题的第二个来源）。
   - 补发期限 1000 → 2000 → 3000 ms：切换提交前 Host 可能同步等待旧呈现会话退休（单次上限 1000 ms）。
8. **Codex r5–r7 追加（补发判定）**：
   - “白板已激活”不再等切换 pending 清除，也不看输入准入（产品层切换门禁在旧会话退休完成前一直关闭）：改为场景目标为不透明窗口、已显示、未最小化，且呈现交接已结束（`TransparentPresentationController::EnvironmentHandoff()`，Host 在 T2 置位、提交激活新目标时清除，早于旧会话退休等待）。
   - 只补发“发送时没有已提交白板”的 Click（桌面 / PPT → 白板）；白板内按钮、退出、退出回滚、白板窗口重建都不补发。`committedOpaque_` 只按目标类型记录（不看准入），翻页短暂关闭准入不会把它清零。

## 2.1 有界契约（r8 按此审定）

- C1 每次 Click 至多补发一次，只针对发送时没有已提交白板的 Click，只在新不透明目标激活（可见、未最小化、交接结束）后、首次发送 3000 ms 内；更慢的切换退化为不补发（同改造前）。
- C2 白板内按钮、退出、退出回滚、重建、失败 / 回滚的进入都不补发。
- C3 补登记只复用同一窗口、由非接触消息建立、经门禁关闭重置或准入封口保留的悬停范围；Leave、取消、身份冲突、新范围、换窗都作废；可信 Canvas 命中之前不预设；Claimed 路由沿用照样阻止。亚 10 ms 竞态最多丢一笔预设，可接受。


## 3. 验证

- 构建通过；轨迹 123/123（另有 W11e 激活时补发不等旧会话退休、W11f 重建不补发）。此前：轨迹 121/121（另有 W12f 旧 Canvas 路由不算确认、W12g 封口保留候选；S07e、W1e 因封口保留候选而变化）。此前：轨迹 119/119。新增 W11a–W11d（补发：进入、退出、白板内按钮、退出回滚）、W12a–W12e（补登记：基本、Leave 作废、Claimed 沿用保持、恢复后立即落笔、控件上方暂缓）；改变 S35b（激光切回笔后悬停补登记，下一笔有波形）、W7k（选择模式开关后补登记暂缓、回画布恢复）。其余基线正文不变。
- `scripts/e2b_gates.py` 重新冻结（仅适配器块 0、2 变化），PASS。
- headless：5 条 `window:` 设置窗口 Z 序用例失败（`window_tests.cpp`），未触及相关代码，疑为用户桌面在用的环境因素，待桌面空闲时复跑确认。
- Codex Sol 审查 r1–r8（`codex-fix-1211-r1.md`…`r8.md`；r1 首次运行因沙箱并发被拒、重跑为 r1）：r1–r7 REQUEST CHANGES 均已处理，r8 按 §2.1 契约 **APPROVE**。

## 4. 实机待验（追加到 `realdevice-checklist.md` 的 A0/B0）

- 桌面主栏与 PPT 主栏“进入白板”：白板出现时能感到一次点击；日志应见 `click_consume` 后 `click_replay ... sent=1`。退出白板、白板内按钮不应有 `click_replay`、不应双震。
- 笔点主栏进白板后不离开范围直接书写：第一笔就有书写波形；日志见 `canvas_rearm ... rearmed=1`，RTS Down 为 `canvas_identity ... matched=1 reason=matched_range`。笔停在白板控件上方时可能先见 `hover_withhold reason=unconfirmed`，移到画布后 `hover_restore`。
- 激光笔切回普通笔、选择模式开关后不离开范围直接书写：同上应有书写波形。

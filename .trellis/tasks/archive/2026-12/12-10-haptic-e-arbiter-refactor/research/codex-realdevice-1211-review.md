**结论**

日志证实了两项明确回归：E2a 在每次 Click 结束时新增的 Stop 命令，以及 E2b 在笔进入范围时把控制件层误判后没有恢复书写预设的路径。锁屏后的白板失败则不同：新窗口已创建并成功呈现，但随后状态回到 PPT，事务最终因候选帧未确认而在 T2 超时失败。现有证据更支持工作区切换事务竞态，不能归因于 E3 触觉撤销逻辑。

**A. 按钮震动变弱或缺失**

日志中 77 次 Click 都记录为 `sent=1`，且对应的离散波形发送强度均为 `0.500`；每次随后都有 `click_end reason=expired detach=1`，共 72 次过期结束，另有 3 次硬撤销结束。每次结束都会发送 Stop，因此并非后端拒绝了 Click，而是 Click 后约 250–310 ms 发生了新增的 Stop/Detach。日志摘要未保留全部原始行号，但首例可在 digest 行 265、342–353 附近核对。

当前实现位于 [Draw3.HapticArbiter.inl](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:428)：`ServiceUiLifecycle()` 在保护期结束后对仍绑定的 Click 调用 `Detach()`，而 [Draw3.HapticFeedback.cppm](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticFeedback.cppm:79) 定义的后端 Detach 会调用 Stop。相较 HEAD 旧逻辑在绘制触觉服务段只延迟解绑、Click 结束时不主动 Stop，这是 E2a 的 W6 行为变更。Stop 是否会截断 Surface 笔固件中仍在播放或排队的离散波形，代码和日志无法证明；但“按钮弱或缺失”与这条新增命令的时序吻合。

建议先移除“Click 保护期结束即 Stop/Detach”这一行为，仅在下一次确实需要换绑时解绑；保留硬撤销的即时 Stop。风险是 Click 后遗留绑定更久，需确认下次画布绑定、离开范围和设备关闭仍会清理。

**B. 画布书写震动丢失或变弱**

日志 digest 行 1857–1862 显示 pointer 4070 在白板切换 admission 仍关闭时进入范围，记录 `allowed=0`。此时未形成画布候选绑定。之后笔留在范围内操作控件，再落笔时出现 `await_range`。digest 行 3786–3799、3921–3931、4059–4060 又显示 revision 变化后连续落笔仍为 `matched=0 reason=await_range`。全程仅有 6 次连续波形发送，与用户反馈一致。

E2b 的预设抑制以可信悬停样本及绑定身份为基础，悬停层刷新和恢复位于 [Draw3.HapticArbiter.inl](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:542) 和 [Draw3.HapticArbiter.inl](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:623)。当进入范围时 admission 关闭、导致该范围请求不绑定，之后若没有新悬停样本或范围请求，状态不会自然补建绑定。revision 变化后旧绑定也不能匹配新接触。HEAD 的旧逻辑没有 E2b 的悬停层过滤与恢复状态，但 `allowed=0` 时是否同样丢失绑定，需结合 HEAD 的范围请求守卫确认；因此，“进入受控层后不恢复预设”可归为 E2b，“准入关闭时进入范围未绑定”不能仅凭这段日志断言为新回归。

建议在 admission 从关闭转为开放时，基于当前有效笔样本重新评估范围绑定；在 revision 变化后，对仍在范围内的当前笔重新建立绑定。另需让从控制件移回画布的恢复不依赖一条可能已经错过的坐标变化事件。风险是恢复预设时机可能与真实路由结果竞态，需记录命中层及绑定代际验证。

**C. 锁屏后按钮失效、白板窗口丢失、无法绘制**

日志 digest 行 4773–4841 显示 tx=37 创建白板窗口，新 HWND `0x1a51266` 收到成功呈现，环境也曾到达 `whiteboard`。随后第二次点击在 digest 行 4864、4865 触发 `click_end reason=revoked` 和 Stop，紧接着行 4892 又有一次 Click 成功发送。行 4905 显示环境被改回 `ppt`、viewport revision 41。最终 digest 行 6612 记录 tx=37 在 `phase=T2`、耗时 83047 ms 后 `confirm=failed`。

T2 对应 `PrepareHiddenFrame`，定义见 [Draw3.EnvironmentTarget.h](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.EnvironmentTarget.h:364)。候选帧的确认依赖事务 sequence、目标身份与完整呈现结果，见 [Draw3.Host.cpp](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.Host.cpp:2094) 及 [Draw3.Host.cpp](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.Host.cpp:2734)。日志证实切换期间发生了第二次点击及环境从 whiteboard 回到 ppt，但未记录 transaction sequence 变化原因，也未显示“哪个确认回执被拒绝”。因此，具体竞态仍未证实。现有证据不支持把 T2 卡住归因于 `HapticArbiter::SetWake` 或 `RevokeHard`：唤醒回调只发布 control wake，见 [Draw3.Host.cpp](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.Host.cpp:4258)；而 T2 等待的是候选帧确认，不是触觉服务或仲裁器锁。

建议将重复工作区请求及事务 sequence、`PrepareHiddenFrame` 的 `matchingScene`、`frameSequence`、`frameResult` 和 `ObservePresented` 的确认键写入日志，再针对第二次点击触发的请求合并或重入路径检查事务所有权。风险是若在缺少这些字段时调整事务状态机，可能掩盖真实的候选帧确认失败。当前证据只能判为切换事务竞态待查，不能明确归类为 E3 回归。

**其他现象**

日志中 3 次 `click_end reason=revoked` 都对应 Hard 撤销，符合 E3 的设计，但需逐条确认用户是否当时仍在执行按钮激活操作。6 次 `[Laser] resources unavailable` 出现在白板窗口重建期间，可能解释 Laser 暂不可用，但它不是触觉按钮或普通书写反馈的直接证据。它们是否属于独立回归，未验证。

**修复建议与诊断**

我建议先 fix-forward E2a/E2b，不整体回退 E0–E3：先去掉 Click 结束时的 Stop/Detach，再修复准入开放、范围代际变化后的悬停重评估与画布恢复；E3 暂时保留，并把锁屏后 tx=37 作为独立的工作区事务问题追查。日志支持这两个 haptics 修复方向，但按钮变弱的固件因果、C 的事务竞态原因仍未完全证实。若要求最快恢复实机可用性，回退 E2b 是更低风险的诊断手段；它会恢复之前已知的控件上悬停书写波形问题。

下一轮日志至少应记录：每次 Stop/Detach 的调用原因、所属 owner、Click 发送时刻及后端绑定代际；悬停样本序号和时间、命中层、绑定 pointer/cursor/revision、admission 状态及恢复判断失败原因；切换事务每步的 sequence、目标窗口、候选帧键、匹配结果和 `frameResult` 变化来源。这样才能区分固件反馈被截断、画布绑定丢失和窗口事务未确认。
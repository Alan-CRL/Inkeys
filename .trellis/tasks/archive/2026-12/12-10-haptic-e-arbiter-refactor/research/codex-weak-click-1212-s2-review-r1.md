### 阻塞

无。

### 重要

**1. 标志无法覆盖 Stop 失败。** **静态确认**：`TickContinuous` 发送成功置位，同波形去重保留标志，换波形先 Stop 再发，新发送失败不置位。指针路径以 HRESULT 判成功，InputHapticsManager 还要求 `sent=true`，两路成功都置位。生产 Host 禁用 Manager 回退。直接换笔、缓存 controller、`Shutdown` 均先尝试 Stop，`SetEnabled(false)` 经 Detach。`StopFeedback` 在设备调用前清标志，指针失败仅记日志，Manager 的 HRESULT 和 `stopped` 均忽略。故连续波形已成功发送后，Stop 失败可使标志为 false。`Draw3.HapticFeedback.cpp:409–414、451–485、522–570、660–663、758–769、836–851、905–909`，`Draw3.Host.cpp:4264`。

**2. 调用方依赖 Detach 停连续波形。** **静态确认**：门禁关闭、离开及 seal 走 Detach，标志为 true 时仍发 Stop。控件悬停屏蔽、掌触、取消、Run 退出及绘制开关关闭走显式 Stop。设备确无连续配置时，跳过 Detach 的 Stop 符合 S2。关闭按钮触觉会撤销 Click 归属并触发 Detach，在途 Click 可自然播完。`Draw3.HapticArbiter.inl:120–179、203–208、267–281、462–495、725–735`，`Draw3.HapticRequest.h:390–396`。

**3. 取消时丢失一次重试。** **静态确认**：连续发送成功 → 取消先显式 Stop → HRESULT 失败且标志已清 → Detach 跳过第二次 Stop 并 Reset。旧版会再尝试一次。解绑后，Run 退出或 Shutdown 已无旧 controller 可调用。若首次失败发生在 Detach 内，两版都只尝试一次。**需实测**：设备在失败及释放引用后是否保留配置。`Draw3.HapticArbiter.inl:120–135`，`Draw3.HapticFeedback.cpp:409–414、492–500、556–570`。

### 建议

**4. S1 有一处格式瑕疵。** **静态确认**：零缓存项时会拼成 `waveforms=durations_ms=`。每次诊断开启的缓存最多新增 64 次同步 getter，HRESULT 失败输出 `?`。整数按 hex/dec 切换，double 独立输出六位有效数字，可用科学计数法。**需实测**：查询耗时是否让 Attach 后的 Click 复查跨过期限。`Draw3.HapticFeedback.cpp:680–723`，`Draw3.DiagnosticOutput.h:96–122`，`Draw3.DiagnosticOutput.cpp:495–504`，`Draw3.HapticArbiter.inl:856–859`。

**5. 无其他已确认的回归。** **需实测**：Click 变弱是否改善。到期解绑会跳过 Stop，Run 退出仍可在 Click controller 尚绑定时显式 Stop。`Draw3.HapticArbiter.inl:175–180、484–496`。

仅做了只读静态审查，未构建或运行。
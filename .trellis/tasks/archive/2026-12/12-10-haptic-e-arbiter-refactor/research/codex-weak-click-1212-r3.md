## 阻塞

无。

## 重要

**4. 粗细滑块有一条漏震路径。静态确认。** `sliderPopup` 轻点抬起会先调用 `ActivateFineDialDrag()`，把 `fineDialGesture` 置真，随后被抬笔通知条件排除。这是原有遗漏，本轮仍未覆盖。普通 Slider/Preview、`directTouchPreview`、留在 Slider 的浮窗拖动、`fineDialPopupReturn` 的轻点和拖动，均在真实 Up 后走一次通知。其中改值分支先提交宽度、后通知，晚于 D1 的动作开始点，业务返回值仍不影响通知。`Bar.Interaction.cpp:7408、8094、8154–8223`

长按锁定成功入队后，抬笔沿用同一凭据。凭据仍有效时由 `submitted` 去重，已过期时由有效期拦截。拨盘和 Drag Zone 排除抬笔反馈合理。拨盘改值后停住仍可触发原有长按锁定反馈。`Bar.Interaction.cpp:7234、7310、7748、8222`，`Draw3.HapticRequest.h:94、436`

## 建议

**1. 补发代码已删净，旧 A/B/C 路径未恢复。静态确认。** 未发现残留实现、调用或描述切换延长归属的代码注释，W11 注册及基线均已移除。A：seal 仍保护已发 Click，发送满 250 ms 后在首个到期服务点解绑，S2 对纯 Click 不发 Stop。B：窗口级取消仍保留已激活凭据。C：泵每轮返回后仍服务 Click，等待以 `sentAt + 251 ms` 等最近期限为上限。该上限约束泵外等待，单次泵回调内的同步退役仍可能推迟服务。取消补发后实机是否稳定只震一次，需实测。`Draw3.HapticArbiter.inl:123、207、456`，`Draw3.HapticFeedback.cpp:494`，`Bar.Haptics.Pointer.cpp:37`，`Draw3.DrawingController.cpp:33192–33210`，`Draw3.Host.cpp:2192`

**2. 无问题。静态确认。** `RearmPointer` 仍读 `SceneTarget().window.primary`，W12a–g 原先未启用删除的接缝，场景和基线均保留，跨窗拒绝仍有单测。G7 冻结清单的 SHA-256 与脚本一致。`Draw3.DrawingController.cpp:25027`，`Draw3.HapticTraceTests.inl:1851、1933`，`draw3_haptic_tests.cpp:508`，`e2b_gates.py:21`

**3. 正常凭据链无问题，提前取消有边界。静态确认。** 可拖布局点击与拖动共用 Down 会话和 Up 消息凭据，`BarActivated` 比对后才清会话。白板 routed 同样传递凭据，固定布局主按钮在 Down 激活。正常拖动循环内的取消、`offSignal`、`directMoveFailed`，以及按下命中底栏指示器的早退，均不通知。若在进入拖动循环前等待窗口移动交接时取消或关机，`Seek` 会返回默认 `allowClick=true`，可能拿仍在的 Down 凭据通知。该早退在 r3 前已存在，实际能否震到需实测。`Bar.Interaction.cpp:948、1627、1643、1859、6709–6751、10013–10053、10701–10790`，`Bar.Main.cppm:919`，`Bar.MainLayoutPolicy.cppm:29`

**5. 无其他本轮行为问题。静态确认。** 两处验收文字需同步。实机清单 R1/R2 仍把 `click_replay` 当作预期日志，仲裁器生命周期注释仍写“D 内含 Stop”。`realdevice-checklist.md:17–18`，`Draw3.HapticArbiter.inl:455`

本轮仅做只读审查，未修改、构建、跑测试或实测。
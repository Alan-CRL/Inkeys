本轮只读审查完成。**没有静态确认的阻塞缺陷**；有一项重要的拖动结束状态风险。以下均为静态审查结论，实机触觉行为仍需实测。

**阻塞**

无。

**重要**

1. **C(c)：形状拖动结束时可能 Stop 新范围的波形。** `shapeHapticDrag` 在 Down 记录后，直到原接触不再由形状层持有才失效；销毁形状层会令 `ShapeDragCursor()` 返回 0。若旧拖动因 Cancel、Leave、页面或环境切换结束后，同一帧已有新范围绑定或新笔划启动，`ServiceShapeDrag()` 仍依据旧的 `shapeDragPlaying_` 进入结束分支。它只检查当前 `canvasBound_` 和未结束笔划，没有核对本次播放绑定的 cursor / revision，就调用无条件 `Stop()`，可能停止新接触的波形。证据：[Draw3.ShapeEditorLayer.inl:155](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Drawing/Draw3/Draw3.ShapeEditorLayer.inl:155)、[Draw3.DrawingController.cpp:28047](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:28047)、[Draw3.HapticArbiter.inl:415](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:415)。**置信度：静态确认存在竞态窗口，实际是否可达需场景实测。**

2. **C(a)：形状编辑门禁并非始终开放。** `SelectionMode()` 为真会关闭 `FrameContinuousAllowed` / `CanvasGateOpen`。只有形状编辑处于允许绘制的模式、且画布笔范围已绑定到同一 cursor 时，拖动才会发波形。Route Down 的设备身份与范围身份核对在代码中存在，RTS 和 Pointer 都有 cursor 来源；桌面 / 白板共用该路径。但各模式下能否稳定取得同一范围，静态代码不足以完全确认。证据：[Draw3.DrawingController.cpp:24958](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:24958)、[Draw3.DrawingController.cpp:28028](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:28028)、[Draw3.WindowControl.cpp:1644](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Drawing/Draw3/Draw3.WindowControl.cpp:1644)、[Draw3.RealtimeStylus.cpp:1378](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Drawing/Draw3/Draw3.RealtimeStylus.cpp:1378)。**置信度：静态确认门禁条件；具体绑定路径需实测。**

3. **C(b)：持续拖动一般不会被悬停处理覆盖。** `ServiceShapeDrag` 在笔划循环后执行，`TickStroke` 清除预设状态，之后 `ApplyHoverLayer` 因 `PenContacts() != 0` 返回。但 `TakePointer` 可先对新范围执行 `TickPreset`，故拖动波形可能同帧被预设 Tick 覆盖一次。`OnRouteResult` 对当前绑定且有活动接触时不会 Stop。证据：[Draw3.HapticArbiter.inl:272](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:272)、[Draw3.HapticArbiter.inl:321](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:321)、[Draw3.HapticArbiter.inl:687](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:687)。**置信度：静态确认调用顺序；后端实际波形切换需实测。**

4. **A：进入通知只发生在状态由非 FineDial 变为 FineDial 的调用中。** dwell 达成、Drag Zone 越过 slop、Slider 浮窗轻点抬起三条路径调用同一 lambda；轻点在抬起分支不会再触发 `releaseActivation`。FineDial 拨盘起手的状态已是 FineDial，因此不通知。FineDial 浮窗返回手势不调用该 lambda，取消也不走成功轻点分支。通知执行于主栏交互 worker 的协程续接上下文内，作用域绑定 `BarActivated`，凭据再校验接触身份；非笔接触不会发布。证据：[Bar.Interaction.cpp:7381](D:/Project/Inkeys/Repo/Inkeys/Inkeys/UI/Bar/Bar.Interaction.cpp:7381)、[Bar.Interaction.cpp:8107](D:/Project/Inkeys/Repo/Inkeys/Inkeys/UI/Bar/Bar.Interaction.cpp:8107)、[Bar.Interaction.cpp:1919](D:/Project/Inkeys/Repo/Inkeys/Inkeys/UI/Bar/Bar.Interaction.cpp:1919)、[Bar.Interaction.cpp:948](D:/Project/Inkeys/Repo/Inkeys/Inkeys/UI/Bar/Bar.Interaction.cpp:948)。**置信度：静态确认路径；震动去重和设备表现需实测。**

**建议**

1. **B：未发现激光生命周期导致 `ended` / Click 门禁长期卡住的明确路径。** `hapticEligible` 仅赋给 Pen 设备，Laser 真实 Up、Cancel、切工具合成终态都会走消费 / 退休；激光资源与粒子收尾独立于触觉状态。awaitingReconnect 虽跳过逐笔播放，但仍是未结束合格笔，Click 会按现有规则等待续接或退休。倒转笔尾仍强制 InkContinuous。激光预设在工具变化帧由 `TickPreset` 更新，覆盖悬停激光切入、切出后的波形更新。证据：[Draw3.DrawingController.cpp:8086](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:8086)、[Draw3.DrawingController.cpp:27572](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:27572)、[Draw3.DrawingController.cpp:27949](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:27949)、[Draw3.DrawingController.cpp:32948](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:32948)。**置信度：静态确认主要终态路径；特殊设备故障需实测。**

2. **C(d)(e)：命中筛选较一致，设备范围符合预期。** 路由 HitTest 与 Down 处 `content_.Hit` 均基于同一已呈现形状帧。路由将按钮排除，并只把 Body / Center 归为主体；新标记要求 `!button && (handle || body)`，因此包括普通控制点，但不包括按钮。标记只从 Pen Down 写入，路由还要求可信 pen cursor 和 Claimed。多指接触会被形状层的首接触归属逻辑限制，鼠标不进入 Pen 标记。证据：[Draw3.ShapeEditorLayer.inl:92](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Drawing/Draw3/Draw3.ShapeEditorLayer.inl:92)、[Bar.ShapeEditor.cpp:945](D:/Project/Inkeys/Repo/Inkeys/Inkeys/UI/Bar/Bar.ShapeEditor.cpp:945)、[Draw3.ShapeEditorLayer.inl:137](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Drawing/Draw3/Draw3.ShapeEditorLayer.inl:137)。**置信度：静态确认。**

3. **轨迹基线与门禁调整合理，但覆盖有限。** 激光轨迹新增书写 Ink、Click 门禁及 Up 后播放序列，G4 仅豁免移除的 Laser 门禁实参，G7 冻结控制器差异。形状拖动目前未见对应触觉轨迹基线或仲裁器专用自检，拖动 Stop 与替换绑定的竞态也未被轨迹覆盖。既有 ShapeEditor 命中 / 输入自检会覆盖 Hit 语义，未覆盖触觉服务生命周期。证据：[Draw3.HapticTraceTests.inl:1349](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticTraceTests.inl:1349)、[e2b_gates.py:88](D:/Project/Inkeys/Repo/Inkeys/.trellis/tasks/12-10-haptic-e-arbiter-refactor/scripts/e2b_gates.py:88)、[Draw3.ShapeEditorLayer.inl:141](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Drawing/Draw3/Draw3.ShapeEditorLayer.inl:141)。**置信度：静态确认。**

本轮未构建、运行或修改文件，按只读约束完成。
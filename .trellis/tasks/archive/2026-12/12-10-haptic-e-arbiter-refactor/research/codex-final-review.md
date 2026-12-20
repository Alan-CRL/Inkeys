**阻塞**

无。静态检查显示后端命令集中在 `HapticArbiter`，`DrawingController` 通过环境适配器提供状态；Click 凭据使用原子状态迁移，arbiter 在发送前再次校验。连续波形的发送、停止及解绑路径也能闭合。置信度：静态确认。

**重要**

无已确认的合入阻塞项。12-12 的三个改动在代码链路上相互兼容：Laser 可通过 `FrameContinuousAllowed` 与合格笔划检查进入连续波形；形状拖动只在画布绑定、门禁开放且同一笔游标有效时播放 `InkContinuous`；拖动结束只停止仍匹配的绑定。后端 `DetachPointer` 仅在连续波形已启动或停止失败过时调用 Stop。对应位置见 [Draw3.HapticArbiter.inl](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:234)、[Draw3.DrawingController.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:24958)、[Draw3.HapticFeedback.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticFeedback.cpp:494)。置信度：静态确认，实机组合效果仍需实测。

**建议**

- 合入前值得补一条跨路径轨迹：Laser 接触进入连续波形后启动形状编辑拖动，再结束拖动、切换 hover 控件或解绑，确认 owner 转换时波形不会被误停或遗留。当前实现分别检查了 Laser 准入、形状拖动与 Detach，但本次读取到的材料未证明这三者组合已由同一条 arbiter 轨迹覆盖。建议覆盖 [Draw3.HapticArbiter.inl](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:415) 的拖动结束分支与 [Draw3.HapticFeedback.cpp](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticFeedback.cpp:494) 的 Detach 条件。置信度：需实测。
- 未发现需要报告的死代码或明确过期注释。arbiter 内仍有较多阶段性注释，但多数标注的是设计裁定和实机修正，与当前逻辑一致。工作区中的 `pen-haptics.md` 有未提交改动，本次未将其当作提交内容；因此规范一致性以目标提交及用户指定的设计、实机记录为准。置信度：静态确认。

仅做只读审查，未构建或运行测试。
> 作者处理（12-12）：建议 1（Laser 书写中切到形状拖动的组合轨迹）不补——同一支笔不能同时在画布书写与拖动形状控制点，多笔已被 `hapticPenContacts() <= 1` 门禁挡住，按“测试只做必要的”不为覆盖补用例；建议 2 无需处理（规范补写已在本轮完成）。

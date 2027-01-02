# 父任务收尾：ui3-layers.md §7 检索验收（2026-12-08）

范围：`Inkeys/Inkeys` 下的 `.cpp/.cppm/.h/.inl/.hpp`，即 F 修正后的工作区（快照 `surface-f-fix1`）。判定方法见 `.trellis/spec/native-desktop/ui3-layers.md` §7、§7.2。

| # | 检索 | 结果 | 结论 |
| --- | --- | --- | --- |
| 1 | `ForceFullDamage` / `unclassified` / `ResolveFrameDamage`（除 `UI/UI3/`） | 只命中诊断字符串与日志字段：`Draw3.RuntimeMetrics.cpp` 的分组名、`Bar.AttributeDirty.Test.cpp` 的输出字段、`Bar.RenderLoop.cpp` 的 `[FullWindowPresent]` 日志 | 通过：宿主没有直接调用 |
| 2 | `appliedHover_` | 只剩 `UI3.Interaction.cppm` 的注释（“面板 appliedHover_ 的唯一实现”） | 通过 |
| 3 | `StartButtonHoverVisual` / `StopButtonHoverVisual`（除 `UI/UI3/`） | `Bar.Button.cpp/.cppm` 是适配转发。各处对账操作集都在渲染侧：`ContentInstance` 的 `PreviewButtonHoverOps`，`EraserAttribute`、`GeometryAttribute`、`RecallAttribute`、`Scene` 的 Ops，`ConstructionPrompt`、`ShapeEditor`、`StatusIndicator` 的 `hoverPlan`（`HoverTargetReconciler::Prepare/Commit`）。其余在测试里（`AttributeDirty.Test` 的旧队列模拟、`MultiTarget.Test`） | 通过：没有交互线程直接调用 |
| 4 | `QueueInteractionVisualFeedback` | 无 | 通过 |
| 5 | 测试专用帧路径 `PresentShapeEditorFrame` / `HostedShapeEditor` / `ConfirmFrame(` | 无 | 通过 |
| 6 | 自累需求分支 `changed \|\| active`、`\|\| frame.active \|\|` | `ContentInstance.cpp` 橡皮面板 Advance 返回推进事实；`RenderLoop.cpp` 两处 `MarkChanged(registryDirtyKey)`（登记表观察）；`ShapeEditor.cpp` `ClassifyFrame(changed \|\| active)`（推进事实输入管线）；`Setting.ComponentEditor.cpp` 唤醒判断 | 通过：都是推进事实或唤醒，规范允许；没有自行决定整块或局部 |
| 7 | 主栏规则复制（工具→按钮映射、光照输入拼装） | 预览的 `toolPreset` 映射与 `UiFrameLightingInput lights;` 拼装已删除，改用 `ResolveMainBarFrameLightingInput(tool, …)` 和 `ResolveMainBarToolLightAnchors`；桌面与白板两处的激光映射复制已收进共享规则 | 通过 |

结论：§7 判定方法逐条检索，无命中缺陷。存量分叉表已清空（规范 §7 迁移进度：A–F 全部迁移完成）。

# issue #301 实施计划

1. 在 `Bar.BottomDock.cppm` 调整 `ShouldAllowBarBottomDockClick`，保留原始路径、取消、失败和模式变化门禁，移除弹性位移硬拒绝。
2. 在现有底栏测试入口增加点击资格边界测试，覆盖普通底栏与居中底栏共享判定的边界组合。
3. 运行针对性的 headless/UI3 底栏交互测试，确认真实脱离仍进入拖动、短手势仍可收起。
4. 按 InkeysRepo 规则构建 `InkeysRepo.sln` 的 `Debug | ARM64`，检查首个错误和相关 warning。
5. 复核 diff，确认只改动 issue #301 所需代码、测试和任务文档。

## 风险与回滚点

- 风险是原先依赖弹性位移拒绝的极端输入可能更容易被判为点击。`modeChanged` 和 20 px 原始路径阈值仍保留，测试需覆盖超过阈值和真实脱离。
- 若现有测试显示需要保留额外保护，应改为依据原始指针位移或真实模式状态，而不是恢复 3×zoom 的视觉弹性阈值。
- 代码改动集中在点击判定函数，必要时可单独回滚该提交。

## Verification result

- `python Tests/run.py --no-build bar/bottom-dock` passed 1 test with exit code 0.
- `InkeysRepo.sln` `Debug|ARM64` built successfully with native ARM64 MSBuild. Existing warnings remain in unrelated hashlib++, module environment, HiMsg and Draw3 code.
- The normal `python Tests/run.py bar` build path was blocked by pre-existing unresolved `draw3::Rts*ForTesting` symbols in `inkStrokeModelerTestTests`, unrelated to this change.

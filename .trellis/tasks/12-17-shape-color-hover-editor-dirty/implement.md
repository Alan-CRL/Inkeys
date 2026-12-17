# 实施与验证

1. 核对形状属性面板和编辑器的已呈现命中、悬停对账、自绘色块与选中对勾。复用绘制属性面板的绘制顺序恢复反馈，并检查动画关闭、退场及视觉登记采样。
2. 从 `PlanFrame` 沿 `ShapeEditorLayer::Update`、预绘及手动合成调用点核对损伤修订。让稳定编辑块的输出合成消费现有 UI3 局部损伤。检查备用纹理、取消、拒收、隐藏、块边界变化，以及无光栅命中提交。
3. 在现有离屏用例中覆盖两处预设色块与自定义色块的实际像素反馈。继续使用编辑层累积像素与整块参考比较，补上合成范围与未受理损伤场景的适配器检查。若要运行涉及 HWND 的 Draw3 用例，仅在得到 GUI 测试授权后执行。
4. 使用 Visual Studio 原生 ARM64 MSBuild 构建 `InkeysRepo.sln` 的 `Debug | ARM64`。按 AGENTS.md 在同一个 PowerShell 中规范化 PATH，留足构建时间。运行 `Inkeys.exe --ui3-geometry-attribute-test`、`Inkeys.exe --ui3-shape-editor-test` 等确认无需交互窗口的专项，并检查退出码、断言和 `git diff --check`。
5. 复核每项验收及改动范围，有新约定再同步规格。按仓库规则等待本任务的独立提交授权。

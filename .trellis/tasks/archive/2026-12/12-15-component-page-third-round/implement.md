# 执行计划

## 步骤

1. [x] R1：`Setting.ComponentEditor.cpp` 把预览区块移进 `##component-preview-layer`，`Dummy` 撑出块高，`FinishPreviewBlock` 移到 `EndChild` 之前。
2. [x] R2：`PreviewGeometryPanel` 加入改为按压倍率 0→1，删除淡入通道（`Bar.ContentInstance.cpp`、`Bar.GeometryAttribute.cpp`、`Bar.Main.cppm`）。
3. [x] R3：删外按收起与 `ShouldDismissMoreOnPress`；More 面板项不收起；新增 `CollapseMore()`，离页钩子调用；更新 `Bar.Host.Test.cpp` 相关断言并删 `KeepMoreOpenAfterAction`。
4. [x] R4：`ComponentEditor::RevealMore()` 与 `Setting.cpp` `runAction` 接线。
5. [x] R5：`Bar.Scene.cpp` 菜单/主题/锚点基准与小尺寸纵向偏移、主题分割线相对化。
6. [x] R6：预览渲染器固定常驻透明度默认值，`Editor::Style` 删两项；四个展开面板底板透明度取主栏默认值（`DrawAttributeTargets::surfaceOpacity`、`PositionContentMore` 末尾参数）。
7. [x] R7：20 个 i18n 文件中需要改的 5 个。
8. [x] 规范同步（见 design.md 末节）。
9. [x] 编码检查：改动源文件 UTF-8 BOM + CRLF，`git diff --stat` 无意外文件。
10. [x] 构建 `InkeysRepo.sln` `Debug|ARM64`（先跑 `touch-stale.sh` 防模块导入方旧 obj），再跑最小自检。
11. [x] Codex 独立复审（`gpt-6.2-sol`、High、`service_tier=default`、`--sandbox read-only`），处理结论。

## 验证命令

- 构建：ARM64 原生 MSBuild，`InkeysRepo.sln /p:Configuration=Debug /p:Platform=ARM64`，超时 ≥ 5 分钟。
- 自检（`& exe | Out-File`，参数全等匹配）：`--ui3-host-offscreen-test`、`--ui3-attribute-dirty-test`、`--ui3-geometry-attribute-test`；`InkeysHeadlessTests.exe --no-window`。
- 不开 GUI；实机验证交给用户（AC1–AC7）。

## 回退点

- 全部改动未提交，可按文件 `git restore`；本任务开始时工作区仅含 `Inkeys/PluginBootstrap/`（未跟踪、不提交）。

## 执行记录

- 2026-12-17：按当前代码重新构建（工作树的 `Inkeys.exe` 曾被别的会话按其他代码重建，自检只有 1145 项），`--ui3-host-offscreen-test` 1150/0、`--ui3-attribute-dirty-test` violations=0、`--ui3-geometry-attribute-test` 通过；`InkeysHeadlessTests.exe --no-window` 通过（第三轮小改前）。
- 2026-12-17：用户实机验证通过（原话：“实测通过，可以结束任务和提交 commit 与归档，但是不推送”）。代码已签名提交 b84ba727，未推送。

# 父任务 · 执行顺序与集成

父任务本身不改代码，只负责顺序、集成验证和统一提交。

## 顺序

1. [ ] `12-14-shape-color-sync`：改动集中在形状面板与 Draw3 的 SetStyle，独立。
2. [ ] `12-14-bar-instance-independence`：改动集中在 IdtState 读取接口、主栏读取点和白板按钮，独立。
3. [ ] `12-01-component-page-layout-refine`：改动集中在组件页与 `Bar.ContentInstance.cpp` 的预览相机。放在第 1 步之后，以便核对“组件页不出现形状颜色块”。

4. [ ] `12-15-component-page-second-round`（2026-12-15 新增）：在第 3 步已提交（f9fdb993）的基础上继续，改动集中在组件页、`Bar.ContentInstance.cpp`、绘制/形状面板共享代码与面板配置。

第 2、3 步都会碰 `Bar.Host.Test.cpp`，但用例不重叠，按顺序串行实施，不并行写同一文件。

## 集成验证

- [ ] `InkeysRepo.sln`，`Debug | ARM64` 完整构建通过（ARM64 原生 MSBuild，超时 ≥ 5 分钟）。
- [ ] 三个子任务涉及的无窗口自检子集合跑一次；全量门禁只在最后跑一次。
- [ ] 用户实机：三个子任务各自的 AC。

## 收尾

- [ ] 实机通过后统一签名提交（1Password 签名需用户在场），不加 AI 署名。
- [ ] 更新相关 spec：`shapes.md`（面板颜色块、填充色跟随）、`whiteboard.md` 或 `ui3-layers.md`（实例按工作区读取工具、白板按钮语义）、`settings-component-editor.md`（新布局、覆盖层、点外部收起）。
- [ ] 归档三个子任务与父任务。

## 收尾

- 2026-12-17：用户要求归档（原话：“把父任务和 12-01 也一起归档，不推送”）。四部分均已完成：形状颜色与主栏实例 0388fad1/eba09116，组件页布局 f9fdb993，组件页第二、三轮 7eb8cbbc/b84ba727；子任务均已归档。分支 refactoring/draw2，未推送。

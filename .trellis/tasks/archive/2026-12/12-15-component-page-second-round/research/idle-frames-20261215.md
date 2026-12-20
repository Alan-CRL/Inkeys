# 组件页静止时持续出帧：调查结论（2026-12-15）

## 结论

- 组件页静止时，设置窗口每帧都**真实提交（GPU/WARP 光栅 + Present）**，而其他页面静止时只跑 CPU 帧、跳过提交。原因是预览贴图前后各加了一个 ImDrawList 回调（`ImGui_ImplDX11_PremultipliedBegin/End`，`Setting/Setting.ComponentEditor.cpp:81、85`），而设置帧的重复帧判定遇到任何回调都放弃比较（`Setting/Setting.FrameSubmission.h:61`，`command.UserCallback` → `Visit` 返回 false），于是 `CanSkip` 恒为 false、`ConfirmPresented` 也存不下基准。共享渲染设备是 WARP，等于每帧用 CPU 重新光栅整个设置窗口。
- 设置窗口逐帧跑 CPU 帧本身是规范约定，不是缺陷：每个成功帧返回 `FrameResult::Continue`（`Setting/Setting.cpp` 帧末），`rendering-and-ui.md` 设置首页合同写明“CPU 侧仍逐帧 NewFrame……最终 DrawData 精确等于上次成功呈现时，可跳过 Present，但必须返回 Continue，不能从连续两帧相同推导整个设置客户端 Idle”。所以“60fps”里真正浪费的是组件页每帧的实际提交。
- 更正：此前报告里“预览每帧报告 `frame.active=true`”不成立。开窗实测（指针移出窗口静置约 30 秒）：预览 `Advance` 的活动来源掩码为 0，宿主唤醒原因全为 0（只有进入页面后的头两帧有光照稳定）。早先日志里的 `active=true` 来自指针停在预览上方或刚点击后的动画。

## 实测数据

- 临时计数只写日志通道，测完按备份还原（哈希校验一致）并重新构建。
- `[IdleDiag] advance n=60 active=0 mask=0x000 pointer=false edge=true dyn=false`、`[IdleDiag] host n=60 woke=0 reasons=0x00`，同时帧号每秒约增 59（f=389 @24.49 s → f=2129 @54.00 s）。
- 闪烁诊断时的帧末快照（同一页面静置）每帧 `dup=false`。

## 修复（2026-12-15 已实施，见 design §10；以下为当时的方案）

1. `Setting.FrameSubmission.h` 的 `Visit`：把 `ImGui_ImplDX11_PremultipliedBegin/End` 视为可比较的状态命令（比较回调指针与 `UserCallbackData` 的值），其余回调仍放弃比较。这两个回调在后端只切换混合状态（`imgui_impl_dx11.cpp:632-637`）。
2. 预览纹理内容会在绘制数据不变时改变（局部光栅、拖放幽灵与提示浮层），必须让它参与提交键：`FrameSubmissionKey` 增加预览修订号（仿照现有 `demoRevision`），组件页编辑器在预览纹理实际光栅成功或浮层纹理绘制时递增，设置帧比较与确认时写入。
3. 预期效果：组件页静止时跳过提交；有动画、悬停、拖动时修订号变化，照常提交。CPU 帧节奏按规范不变。
4. 测试：`setting_home_warp_tests.cpp` 已有提交缓存用例，补“含预乘回调的相同绘制数据可跳过、修订号变化不可跳过、其他回调仍不可跳过”。同步 `rendering-and-ui.md` 合同表“callback / 纹理事务 → 强制实际提交”一行。

## 补充：指针停在预览上时的逐帧重画（2026-12-15 实测，不是缺陷）

- 现象：指针静止停在主栏按钮上，预览约 5.5 秒内每帧光栅（修订号约 60/s），之后自行停止。
- 实测（临时计数，测完按备份还原并重建）：移入按钮后活动来源只有“主栏按钮推进”（`AdvanceButtonVisual`），光照、提示、面板都不活动；损伤范围只有被悬停的那个按钮（纹理坐标 (295,655)-(385,746)）；约 5.5 秒后推进与光栅都归零。停在主栏交界或预览块透明处没有持续活动。
- 原因：主栏按钮悬停状态机按设计在“显现完成”后进入 5 秒的自然淡出（`UI3.Button.cpp` `UpdateButtonHoverVisual`，`ButtonHoverFadeDurationSeconds = 5.0`，`UI3.Metrics.cppm:30`）。规范 `rendering-and-ui.md`“UI3 按钮悬停与按压衔接约定”写明这 5 秒是指针仍停留时悬停背景的自然淡出时长。动画期间每帧画面确实在变，逐帧重画与提交是动画本身的需要，结束后即恢复跳过。
- 结论：不需要修改。

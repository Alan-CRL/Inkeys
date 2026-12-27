# 实施计划

## 1. 固化 Pointer 注册语义与输入路径证据

- 检查 Microsoft Pointer notification API 合同和已有 UI Pointer registration 研究，确认通知的窗口作用域、失败语义和销毁生命周期。
- 在 Draw3.WindowControl 追踪 WM_NCDESTROY、外部 HWND detach/retarget 和 Window Service 的 generation 生命周期，确定可准确退休注册记录的边界。
- 对回执 StartFailed 增加或复用明确内部原因，验证失败可来自通知注册或 DirectManipulation 初始化。
- 保留 Windows 11 ARM64 隐藏 HWND 探针结果为研究证据，避免将其误写成 Windows 10 已验证。

## 2. 建立可重复测试

- 给 Pointer 通知注册增加最小测试 seam，默认仍调用 USER32。测试 seam 能记录 HWND 调用次数、返回值和错误码。
- 覆盖同 HWND 首次注册成功后再次启用不重复调用、两个 HWND 分别注册、首次注册失败可以安全重试、HWND 销毁后新窗口代次重新注册。
- 扩展 RunEnvironmentRetargetTest 或并列自检，在 Pointer 偏好下执行桌面→白板→桌面两轮，断言 committed 状态和 Pointer 模式。
- 加入故障注入，确认 DM 初始化失败和 Pointer 注册失败均不会在运行期环境切换中触发 RTS 或鼠标兼容回退，并仍遵循旧目标回滚/安全失败合同。

## 3. 最小修复和分阶段诊断

- 按每个实际 HWND 只注册一次的生命周期维护成功注册状态，确保销毁时准确退休记录。
- 在 Pointer owner、触控板初始化和环境 mailbox 回执处输出可区分的失败原因。Win32/HRESULT 必须在失败 API 返回后立即保存。
- 环境重绑采用原有实际输入 backend，不调用通用的跨 backend 回退链；进程初次启动路径保持现状。
- 只修改完成上述行为和验证所需文件，保持原编码和 CRLF。

## 4. 验证

- 项目构建系统为 Visual Studio solution。用 vswhere 定位 ARM64 原生 MSBuild，执行 `MSBuild.exe InkeysRepo.sln /m /p:Configuration=Debug /p:Platform=ARM64 /v:minimal /nologo`。
- 执行 Pointer 注册状态纯逻辑/注入测试、Pointer 环境重绑自检、既有 --draw3-environment-retarget-test、--draw3-hidden-test 和 --no-window。
- 执行 git diff --check，核实差异只包含本任务文件并保留原格式。
- 如果当前主机没有 Windows 10 22H2 build 19045，明确报告 Windows 11 ARM64 与自动化验证结果，并保留 Windows 10 实机验收待完成。

## 风险点

- HWND 数值可能在销毁后重用，注册记录必须关联实际窗口生命周期，避免漏注册或误认为新窗口已注册。
- 注入测试需要复用当前测试结构，不能引入新依赖或让生产注册路径变成全局可变行为。
- DirectManipulation 初始化结果和 Pointer producer 结果需分别记录，避免把设备或系统初始化失败归为重复 Pointer 注册。

## 退出前检查

- 初次启动回退行为未改变。
- 环境重绑期间没有 RTS 或 mouse backend 回退。
- 新旧 HWND 输入 owner 均有可核验的停止与启动回执。
- 触控板能力在每轮事务提交后保持 Ok。
- 构建、测试、目标系统实机限制和未解决问题已写入研究/验收记录。

## 当前实现与验证结果

- 窗口 owner 在准入检查通过后，以当前 HWND 上的专用窗口子类标记注册成功。普通 detach 和 retarget 保留标记；通知注册失败时先保存 Win32 错误再移除子类；`WM_NCDESTROY` 时子类自行移除。
- 环境重绑保存来源目标的实际输入后端类别及触控板能力，只尝试该 backend。停止候选目标不会覆盖来源快照。Pointer 启动失败时不会在重绑中启动 RTS 或鼠标兼容输入。进程初始启动仍允许原有 fallback。
- Pointer 通知失败、Pointer owner 启动失败及 DirectManipulation 初始化阶段/HRESULT 均写入常规错误输出。CanvasPan 诊断仍保留详细时序记录。
- 无窗口测试覆盖双窗口注册复用、失败保留错误及重试、模拟销毁重建、严格重绑不跨后端、DM 失败与来源快照。`--draw3-environment-retarget-test` 返回 0：原有 DComp/ULW 鼠标用例及新增 ULW Pointer + DM 两轮双向往返均通过。拒绝换绑（reason=3）、拒绝 DM 启动（reason=6）和返回桌面时隐藏帧失败均回滚，恢复后仍为 Pointer 且触控板为 Ok。
- `InkeysRepo.sln Debug|ARM64` 使用当前 Visual Studio ARM64 原生 MSBuild 构建通过。`InkeysHeadlessTests.exe --no-window` 全量通过，含 `[Draw3RtsStartup] PASS`。`git diff --check` 通过。
- `Inkeys.exe --draw3-hidden-test` 返回 1，单独复跑仍在两种呈现模式触发 `same-position Up preserves settled endpoint, radius and point count`。临时目录通过 `git archive` 提取未改动的 `8ce97e93`，按相同配置构建，运行同一命令也返回 1 且两次触发相同断言。该用例在 RTS 模式通过模拟鼠标接触检查笔迹几何，与 Pointer 重绑专项分列，未修改其断言或笔迹算法。
- OpenCode `openai/gpt-6.2-sol` 复审后修正了来源快照、同 HWND 回滚、生命周期、日志和回归覆盖。复核未发现阻塞项，已采纳 `SendMessageTimeoutW` 前清空 last-error 的建议并重建复测。
- 隔离对照实验在 Windows 11 ARM64 仅向输入选择函数传入 build 19045，修复前复现两次 `reason=4` 和 `T2 safeFailure`，修复后 DComp、ULW 各两轮成功，详见 [调查记录](research/pointer-notification-registration.md)。
- 本次尚未在 Windows 10 22H2 build 19045 上运行真实 Pointer/DirectManipulation 窗口往返。开发机 API 探针仅来自 Windows 11 ARM64，故实际现场根因仍需通过新日志和目标系统复测确认。
- 2026-12-21 静态复审（只读，未重新构建或测试）：修复正确，无阻断问题；无绕开 UI3/Window Service 或读回 Z 序的结构问题；记录了两处有意的约定偏离和运行期回退 RTS 的扩展要点，详见 [静态复审记录](research/static-review-20261221.md)。按用户裁定结束任务，遗留 Win10 实机验收、`CheckPenDwellAndResume` 既有失败与运行期回退 RTS。

# 技术设计

## 目标和证据边界

保持产品现有唯一 Pointer producer 与 DirectManipulation 触控板 owner，在桌面 HWND 与白板 HWND 之间可重复切换。运行期不启动 RTS 或 Win32 mouse 替代路径。

当前最强根因候选是重复注册窗口 Pointer 通知。产品首次启动和环境切换都调用同一个输入初始化流程。StartPointerInput 会在 HWND owner 线程执行 RegisterPointerDeviceNotifications(hwnd, FALSE)。开发机 Windows 11 ARM64 探针显示同一 HWND 首次调用成功、再次调用失败，新 HWND 首次调用成功。用户故障机 Windows 10 22H2 尚未复测，因此将其视为有强实验证据的假设，实施时用日志和自动化测试核实。

StartTargetInputOnOwner 还会在初始化全部输入能力后验证之前可用的触控板仍为 Ok。Pointer 启动和触控板初始化都可能让最终 StartFailed 回执出现。测试与诊断必须把两者拆开，不能把 RTS ready 日志当成 Pointer API 失败的直接证据。

## 生命周期设计

- Pointer producer 每次仍在当前窗口 owner 上建立。仅对尚未成功注册的具体 HWND 调用 Pointer 通知注册 API。
- 窗口 owner 用 `GetWindowSubclass` 检查当前 HWND 的专用子类。首次启动先安装子类，再调用通知注册；失败立即保留错误码并移除子类，下一次可以重试。
- 子类不持有 Host 或 WindowController，在 detach、retarget 后仍能接收原 HWND 的 `WM_NCDESTROY` 并移除自身。即使 USER32 复用数值句柄，新窗口仍执行首次注册。
- `StopOldInput` 保存来源实际后端与触控板能力，`StopNewInput` 不覆盖。回滚仍在原 HWND 时也重新执行 owner 绑定，以恢复已关闭的触控板入口。
- SetMouseCompatibilityEnabled 的 owner 启动仍执行原有状态前置条件。跳过重复的通知注册只改变每 HWND 的一次性初始化，不提前打开准入，不跳过 stop/drain，也不复用另一个 HWND 的 Pointer 状态。
- DirectManipulation 初始化继续作为 Pointer+触控板运行能力的一部分。环境重绑不允许以 RTS 或鼠标兼容模式补位。如果目标 HWND 的输入能力无法启动，沿环境事务的现有回滚和安全失败合同处理。

## 诊断

对 Pointer 启动记录 HWND、通知注册动作（首次调用或复用成功注册）、结果和失败时立即读取的 GetLastError。诊断不能用后续 API 调用读取错误码。

DirectManipulation 初始化记录失败阶段及原始 HRESULT，至少区分 COM apartment、manager 创建、update manager、viewport 创建/配置、窗口尺寸、content、handler 注册、Activate、Enable 和清理。owner 邮箱层对 BindFailed、Pointer StartFailed、触控板初始化失败和停止证明失败使用不同原因，避免把它们折叠为无信息的 reason=4。

日志记录不改变 producer 生命周期或回退顺序。若当前 release 日志渠道不适合逐次输出完整细节，按项目既有诊断等级和限频规则实现。

## 测试设计

- 在不需要物理触控板的无窗口测试中，为每个模拟 HWND 验证注册执行一次后，第二次启动复用注册成功状态；另一个 HWND 执行自己的首次注册。使用注入的注册函数覆盖成功与失败，不依赖当前主机的 Pointer driver。
- 对真实测试 HWND 验证 owner 回执、桌面/白板目标往返、已注册 HWND 再次启动，以及拒绝换绑或 DirectManipulation 启动时的回滚。确定性的句柄复用与注册失败重试使用无窗口模拟。
- 保留 MouseCompatibility 环境往返测试，避免更改其合同。
- 在 Windows 10 build 19045 上运行 Pointer + DirectManipulation 的实际往返，并检查有效双指手势。自动化 HWND/API 探针不能代替系统和触控板设备实测。

## 兼容和风险

- 首次启动时输入 backend 自动选择保持不变。
- Pointer 消息处理和 DM 输入配置不变，修复只覆盖每个 HWND 的通知注册生命周期及错误证据。
- Pointer 初始化失败后，既有启动流程可以保留原有回退。严格禁止其他后端回退的范围是已经运行的 Host 环境切换。
- HWND 销毁和句柄重用是注册状态表的主要生命周期风险。测试须覆盖白板销毁并重建。
- Windows 10 用户现场尚未提供可交互测试环境。若自动化与本机探针通过但该环境缺失，应保留实机验收未完成状态。

## 关键文件

- Inkeys/Inkeys/Drawing/Draw3/Draw3.WindowControl.cpp：Pointer owner 启动、通知注册、窗口消息与 DirectManipulation 生命周期。
- Inkeys/Inkeys/Drawing/Draw3/Draw3.WindowControl.cppm：WindowController 的 per-HWND 生命周期状态（若需新增）。
- Inkeys/Inkeys/Drawing/Draw3/Draw3.Host.cpp：区分初次启动与环境重绑的输入回退策略和 owner 失败诊断。
- Inkeys/Inkeys/Drawing/Draw3/Draw3.HiddenWindowTest.cpp：测试注入和 Pointer 环境往返回归。

## 回滚

若 per-HWND 状态或销毁观察无法证明与实际 HWND 代次一致，恢复到 fail-closed 行为，并保留诊断与测试，不通过忽略失败或切到 RTS 来掩盖问题。

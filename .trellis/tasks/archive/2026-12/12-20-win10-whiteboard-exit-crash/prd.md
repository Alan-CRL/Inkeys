# 修复 Windows 10 22H2 退出白板时 Draw3 异常停止

## Goal

修复 Windows 10 22H2 桌面与独立白板之间反复重绑 Pointer 输入时的失败，保持触控板 DirectManipulation 手势可用，并避免环境重绑切换到 RTS 或鼠标兼容后端。

## Background

- 三份故障日志（2026-12-20T17-51-10.log、2026-12-20T18-16-56.log、2026-12-20T18-17-04.log）都是 x64 Release 3.1.0-20261220a，系统版本为 10.0.19045。每份日志都记录白板进入事务提交成功，之后返回桌面的事务失败，Draw3 Host 随后停止。
- 每份故障日志的白板退出事务中都有两条输入 owner 启动失败回执，数值 reason=4 是 OwnerResult::StartFailed。代码回执只反映 StartTargetInputOnOwner() 最终失败，不能区分 Pointer producer 和附带触控板初始化。
- 初次启动诊断记录 Pointer 模式及 touchpad=5（TouchpadAvailability::Ok）。故障日志中的 RTS ready 行没有与 tx=8 输入启动尝试关联的标识，不能据此认定该事务尝试过 RTS。
- StartTargetInputOnOwner() 调用 InitializeInputProducers。一次调用先完成输入 backend 选择，再初始化 DirectManipulation。Pointer producer 或 DirectManipulation 失败都会让这次启动返回 StartFailed；DirectManipulation 失败不会回到同一次调用中的 backend 选择流程。故障日志没有区分这两种失败所需的阶段信息。
- WindowController::StartPointerInput() 每次实际启动都通过窗口 owner 调用 RegisterPointerDeviceNotifications(window, FALSE)。桌面和白板 HWND 在进程内跨环境切换复用，已成功注册过的窗口会在返回或回滚时再次经过此调用。
- 当前开发机是 Windows 11 ARM64。通过隐藏 HWND 原生 API 探针实测，RegisterPointerDeviceNotifications(hwnd, FALSE) 对同一 HWND 首次返回成功，第二次及之后返回失败，GetLastError() 为 0；对第二个新 HWND 的首次调用成功。该结果支持重复注册是 Pointer 重绑失败的强根因候选，但尚未在故障 Windows 10 22H2 机器复验。
- 本机行为与环境往返顺序吻合：首次桌面启动注册桌面 HWND，进入白板注册白板 HWND，退出时对已注册的桌面 HWND 再注册，回滚时又可能重试白板 HWND。需要调查 API 注册结果的生命周期语义，并用 Windows 10 及自动化回归确认。
- 第四份 2026-12-20T17-52-53.log 是故障后的重启日志，没有白板退出记录，不能作为往返成功证据。
- 当前生产日志缺少 Pointer 注册调用结果与 DirectManipulation 初始化阶段的配套记录。现有环境事务测试以 MouseCompatibility 为输入偏好，没有覆盖 Pointer 双 HWND 往返。

## Requirements

- 为 RegisterPointerDeviceNotifications 的每个 HWND 正确管理注册状态，避免对同一有效 HWND 重复执行导致 Pointer owner 启动失败；新建或销毁 HWND 后可正确处理其注册生命周期。
- 用诊断明确区分 Pointer API 可用性检查、窗口 owner 消息执行、Pointer 通知注册及 DirectManipulation 初始化失败，保留 Win32 错误或 HRESULT（若 API 提供）。
- 环境切换时保持 Pointer 与 DirectManipulation 触控板能力。重绑期间不回退至 RTS 或鼠标兼容输入；目标输入不可用时沿现有事务安全失败和清理合同处理。
- 不改变进程初次启动时现有输入后端选择与回退策略。
- 增加 Pointer 输入偏好下桌面与白板双向往返及回滚用例，覆盖同一 HWND 再次启动；保留既有输入与环境切换测试。

## Acceptance Criteria

- [ ] 在 Windows 10 22H2 build 19045 上重复进入及退出白板，环境事务提交成功，Draw3 Host 不停止。
- [ ] 桌面和白板 HWND 往返后实际输入仍为 Pointer，DirectManipulation 触控板能力保持可用，双指手势正常。
- [x] 对已注册 HWND 的再次启动不会因重复调用 Pointer 通知注册而失败。日志能区分注册阶段与 DirectManipulation 初始化阶段的失败。
- [x] Pointer 环境重绑失败路径不会启动 RTS 或鼠标兼容后端。
- [x] 自动化回归覆盖 Pointer 模式下至少两轮桌面→白板→桌面切换和相关回滚，既有环境重绑及无窗口输入测试通过。
- [ ] 完整 `--draw3-hidden-test` 通过。未改动的 `8ce97e93` 与修复版均在 `CheckPenDwellAndResume` 抬笔断言失败，详见 implement.md。
- [x] 若本机不具备 Windows 10 22H2 实机环境，明确记录已完成的自动化证据和仍未完成的系统实测。

## Scope

- 范围限于 Draw3 环境切换中的 Pointer 通知注册生命周期、输入 owner 诊断、DirectManipulation 配对和回归测试。
- 进程初始启动回退策略、绘制与存储、窗口外观、插件及全局系统配置不在范围内。

## Open Questions

- 无。用户已明确要求保留触控板手势，环境重绑暂不回退到其他输入后端。

## 用户裁定（2026-12-21）

- 静态复审后结束任务，未勾选的 Win10 实机验收与完整 hidden test 两项留作遗留，不阻塞归档。原话：“那么就把这些发现先记到 trellis 中，然后结束这个任务并提交 commit，然后不 push。这个自动回退 RTS 的问题也就是未来再做。”
- 运行期从 WM_POINTER 自动回退 RTS（Win10 及以下放弃触控板以保证可用）为未来工作，本任务不做。复审发现与届时的改动要点见 [静态复审记录](research/static-review-20261221.md)。

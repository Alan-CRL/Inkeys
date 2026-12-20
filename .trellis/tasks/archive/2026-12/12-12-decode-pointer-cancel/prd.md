# DecodePointer 漏判 Pointer 取消

## Goal

UI Pointer 路由解码（`Inkeys/Inkeys/Input/UiPointerInput.cpp` 的 `DecodePointer`）同时识别 wParam 与查询结果中的取消标志，已离开接触的取消 Update 不再当悬停放过。

来源：笔按钮震动任务 E3 审查登记的原有路由缺口（归档 `12-10-haptic-e-arbiter-refactor/research/e3-teardown-tokens.md` §11.5、`codex-e3-stage-review-r3.md` / `r4.md`）。触觉凭据已在观察器侧按 wParam 与查询结果 Hard 撤销，本任务只补路由。

## 现状缺口

1. 只看 `GetPointerInfo` 结果的 `POINTER_FLAG_CANCELED`，忽略 `IS_POINTER_CANCELED_WPARAM(wParam)`。取消只出现在 wParam 时，`WM_POINTERUP` 会被当成成功 Up，按钮等业务照常激活。
2. 悬停判断在取消判断之前：带取消标志但已无 `INCONTACT` 的 `WM_POINTERUPDATE` 返回 `NotHandled`，活动路由收不到取消，要等后续 Down / 捕获变化兜底。

## Requirements

- 取消 = `IS_POINTER_CANCELED_WPARAM(wParam)` 或查询结果含 `POINTER_FLAG_CANCELED`，任一成立即返回 `PointerDecode::Canceled`。
- 取消判断先于悬停判断；带取消标志的 Update 不论是否 `INCONTACT` 都按取消处理。
- 两个调用方（`HandlePointer`、设置窗 `Setting.PointerInput.cpp`）对 `Canceled` 的处理不变：撤销该 id 的接触且不产生成功 Up。
- 查询失败、捕获变化、Down 的按键过滤等其他分支语义不变。
- 最小改动；不改触觉观察器。

## 已知取舍

- 带取消标志、且没有任何路由持有的悬停 Update 由原来交 DefWindowProc 变为吞掉（两个调用方对 `Canceled` 都返回已处理）。取消的悬停不应再提升为鼠标移动，接受此变化。

## Acceptance Criteria

- [x] 仅 wParam 带取消标志的 `WM_POINTERUP` 撤销路由，且不产生成功 Up。
- [x] 带取消标志、无 `INCONTACT` 的 `WM_POINTERUPDATE` 撤销活动路由。
- [x] 普通悬停 Update 仍交 DefWindowProc，现有 `ui_pointer_tests` / `setting_pointer_input_tests` 用例通过。
- [x] Debug|ARM64 Solution 编译通过，headless 测试通过。

## 验证记录（2026-12-12）

- Debug|ARM64 Solution 编译通过；`ui_pointer_tests` 新增两条回归用例、`setting pointer input tests` 均通过。
- headless 的 `window:` 置顶类用例（设置窗在画布之上）失败，失败条数在 1 到 6 之间浮动；去掉本改动、在 HEAD 上构建也复现，与本任务无关，属桌面前台状态干扰。

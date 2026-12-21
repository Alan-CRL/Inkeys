# 修复与验证记录

2026-12-20，分支 `bugfix/shape`。使用 Visual Studio 原生 ARM64 MSBuild，两个解决方案的 Debug | ARM64 构建均成功。日志保存在本机 `TestResults/shape-ellipse-palette/`。

## 验收结果

| 验证入口 | 结果 |
| --- | --- |
| inkStrokeModelerTestTests.exe --shape-core-only | 0 失败。双轴、旋转与仿射、精确等轴、越界及退化输入 |
| Inkeys.exe --draw3-shape-core-test | 创建、编辑历史、交互、文档及共享核心均 0 失败 |
| Inkeys.exe --ui3-shape-editor-test | 552 个场景，347373 项检查，0 失败 |
| Inkeys.exe --ui3-geometry-attribute-test | 144 帧，1694652 项检查，0 失败 |
| Inkeys.exe --ui3-host-offscreen-test | 1268 项检查，0 失败，包含 125% 和 150% 下的白板左伸色块选色 |
| InkeysHeadlessTests.exe --no-window | 退出码 0 |

椭圆回归使用实际停留识别结果，装配活动编辑状态后从真实抬起位置提交，另验证绘后编辑的替换、撤销与重做。两个色板均检查默认和反序配置下的全部颜色身份及自定义入口。形状属性首轮测试发现写色成功后仍误报未接受，改用写色接口返回值后复跑通过。

## 复审与补充验证

指定模型 `codex/ccs-xxy-codex/gpt-6.2-sol` 未发现阻塞问题，指出手工命中快照没有覆盖完整的宿主输入流程。随后在 Bar.Host.Test.cpp 复用离屏白板夹具，从实际呈现的命中数据反算客户区坐标，通过 ContactInputCoordinator 和 TargetInputRouter 注入笔按下与抬起。两组均确认主面板左侧的预设色块可以写入目标笔色，下一次呈现后调色层仍可交互。150% 场景的宿主水平偏移为 89 像素。详见本机 Build/ui3-host/results.log 的 bar.hosted.geometry 用例。

未启动交互式 GUI，未使用物理笔或触摸屏。桌面的 RefreshBorderCursorVisibleRegions 只发布光照区域，无法据此确认原生窗口如何分派点击。已验证普通面板查询和指针处理，未独立复现桌面原生窗口的旧故障。

# 现有测试的组成与流程（2026-12-22，基线 72f31250）

## 1. 四套互不相通的测试

| 套件 | 代码量 | 入口 | 内容 |
| --- | --- | --- | --- |
| `InkeysHeadlessTests.exe` | 约 7.0 万行，约 80 个文件 | `InkeysHeadlessTests/animation_tests.cpp:1772` 的 `main` | 布局、动画、输入、配置、设置页、插件等；多数是纯计算，设置页与主页用 WARP 离屏渲染，少量建窗口 |
| 产品自检 `Inkeys.exe --xxx` | 约 3.8 万行，编进产品 Debug 程序 | `Inkeys/IdtMain.cpp:1981` 起，87 个参数，每个手写一段判断 | Draw3 渲染、主栏离屏、白板窗口、存储、崩溃恢复 |
| `inkStrokeModelerTestTests.exe` | 约 2.5 万行 | `contact_input_tests.cpp:3542` 的 `wmain`，不在主解决方案里 | 笔迹模型、UInk 文件、形状核心；与主工程的同名模块各编译一份 |
| `PptCOM.Tests.exe` | 约 4.5 千行 C# | `PptCOM.Tests/Program.cs` | PPT 互操作，用假对象模拟 Office |

CI（`.github/workflows/build-windows.yml`）没有运行以上任何一套，只有发布产物检查。

## 2. 一次验证实际发生什么

1. 构建整个 `InkeysRepo.sln`。`InkeysHeadlessTests` 在解决方案里声明依赖 `Inkeys`，所以即使只改一条测试也要先过产品工程。测试工程又把所需的产品源码逐个列出来重新编译一遍（232 个 obj），再链接成 78 MB 的单个程序。
2. 运行 `InkeysHeadlessTests.exe --no-window`：约 75 个 `RunXxxTests()` 在一个进程的主线程里依次执行。某个用例崩溃，后面的全部丢失；成功时基本不输出进度。
3. 逐个启动 `Inkeys.exe --xxx`：由 agent 凭经验挑选参数，串行运行。
4. agent 自己读日志判断成败。没有统一的结果格式、用例清单、耗时记录或历史。

## 3. 已确认的结构性问题

- **断言各写各的**：每个文件自带 `Check`／`Expect`／`check`，共 7500 多处调用；失败只有一句描述，没有实际值与期望值，多数没有行号。
- **接入成本**：新增一个测试文件要改 `InkeysHeadlessTests.vcxproj`（测试文件加上全部所需产品源码）、在 `animation_tests.cpp` 声明并调用，想单独跑还要再加一个 `--xxx-only` 开关。产品自检要在 `IdtMain.cpp` 再抄一段参数判断。`InkeysHeadlessTests.vcxproj` 与 `animation_tests.cpp` 自 2026-10 以来分别被改动 56 次、50 次。
- **粒度太粗**：`setting_design_tests.cpp` 一个文件 1.0 万行，`Draw3.HiddenWindowTest.cpp` 9.6 千行，只能整体运行。
- **基准混在正确性测试里**：无窗口全量每次都跑设置主页的多组 100 帧 WARP 基准（日志里的 `[HomeSubmission] benchmark=...`）。
- **测试专用编译分支**：`DRAW3_CONTACT_TESTING`、`INKEYS_MESSAGE_BOX_TESTING`、`INKEYS_IMGUI_DX11_TESTING`、`INKEYS_DISPLAY_TESTING`、`DRAW3_HAPTIC_TESTING` 等宏让测试编译出的产品代码与真正发布的不同，这也是两边不能共用 obj 的原因。
- **固定输出路径**：`Build/eraser-b`、`Build/shape-p2-ui`、`Build/ui3-attribute-dirty`、`TestResults/release-hardening` 等写死，同一用例不能同时跑两份。
- **计时敏感**：登记过的偶发失败包括 `--draw3-hidden-test`（激光、落笔冻结计数）、`--page-control-hidden-test`（`[PageDirectNative]`）、`--draw3-layers-test`、`--ui3-attribute-dirty-test`（exit 9）、`--draw3-whiteboard-window-test`（被遮挡或锁屏）。处理办法一直是“重跑”。
- **没有共用工具**：每个任务树都在 `%TEMP%` 里重写 `build.ps1`、`selftest.ps1`、`headless.ps1`、`gate.ps1`，任务结束就丢失（见 `12-04-step3-layer-texture-size/research/tooling.md`、`12-06-ui3-hosted-surface-parity/research/tooling.md`）。

## 4. 产物散落与磁盘占用

| 位置 | 占用 |
| --- | --- |
| 主工作树 `TestResults/` | 2.7 GB，其中 `release-hardening` 2.6 GB |
| 主工作树 `InkeysHeadlessTests/Cache` | 3.9 GB |
| 主工作树 `Inkeys/Cache`、`Build` | 各 1.8 GB |
| `%TEMP%` 下的 `inkeys*`、`Inkeys-*` | 884 MB，约 200 个目录，其中 `inkeys-eraser-settings-*` 152 个、`Inkeys-WhiteboardWindowTest-*` 36 个 |
| 仓库根 `ARM64/`、`inkStrokeModelerTest/ARM64/` | 485 MB、195 MB（旧独立工程的输出） |
| 测试程序旁 | `Build/ARM64/Debug/ShapeFocus-*`、`Build/ARM64/Debug/Build/` 等 |

D 盘剩余 21 GB。

## 5. 可直接利用的条件

- 编译器已输出依赖数据（`*.module.json`、`*.cpp.json`）。按它计算，80 个测试编译单元平均只触及 2 个产品模块（中位数），一个产品模块通常只被 1 个测试文件触及，按影响范围选测会很精准。未计入经 `.cpp` 实现文件传递的依赖，正式实现时要补上。
- 本机 12 核、15.6 GB 内存；VS 18 自带 CMake、Ninja 与 GoogleTest 适配器；MSBuild 的静态库工程默认向引用方公开全部模块接口（`AllProjectBMIsArePublic`）。
- 固定基线的 vcpkg 里有 Catch2 3.14.0、GoogleTest 1.17.0、doctest 2.5.2。

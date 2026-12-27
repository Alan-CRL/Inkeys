# 交接：插件框架第 2 步（2026-12-13 晚）

给压缩对话之后的自己，或接手的人。先读这份，再按需读 `prd.md`、`design.md`、`implement.md`。

## 1. 现在到哪了

- 分支 `feature/plugin`（工作树 `D:\Project\Inkeys\Repo\Inkeys-draw`）。当前 Trellis 任务是本目录（`in_progress`）；骨架任务 `12-12-plugin-a-skeleton` 也还是 `in_progress`（只差最后的 Codex 复审，不要归档）。
- 已提交、**都未推送**：
  - 骨架：`d3f2bf25`（代码）、`6625df30`（任务文件）。
  - PR `Alan-CRL/Inkeys` 278 已合入 dev（`0b1c3166`），其提交挑拣为 `68b21289`（作者 HickoryTrail）。
  - 第 2 步的阶段 1、2 及追加改动：本次提交（`git log -1` 可见，标题 `feat(plugin): add plugin bar components and declarative settings`）。
  - SDK 仓库 `D:\Project\Inkeys\PlugIn\SDK`（分支 `main`，无远程）：`15b88fa`（0.1.0）与本次的 0.2.0 提交。
- 用户已实机确认：骨架、阶段 1（主栏组件）、阶段 2（声明式设置项）、未知按钮，都“没有问题”。
- **2026-12-13 夜更新**：阶段 3 已实现并按用户指示提交（主仓库标题 `feat(plugin): move IslandCaller out of the host into a plugin`；插件仓库 `D:\Project\Inkeys\PlugIn\IslandCaller` 首个提交），都未推送。**用户决定阶段 3 的实机延后、先继续推进**，下一步内容由用户另行给出；最终集成前须提醒用户补测 IslandCaller（真实点名；IslandCaller 未运行时点击不卡并有警告日志。周期探测已于 2026-12-14 按用户裁定删除，按钮常亮）。

## 2. 八个阶段（用户 2026-12-13 批准“总体按顺序”）

> **2026-12-13 夜新路线（优先读这里）**：用户把剩余工作分为 Part A（本任务）与 Part B（`12-12-plugin-c-dotnet-sdk`），批准后挂机连续完成。Part A 依次为：IslandCaller 改为编译进 exe 的内置插件（始终运行，没有开关）与插件详情页改版 → 阶段 4 策略开关（不作用于白板）→ 阶段 5（文档迁到网站 `D:\Project\Inkeys\website\docs\plugin\`，只写简中；Codex 复审用 `gpt-6.2-sol`，等太久改自己复审）。Part B 的裁定在第 3 步任务 `prd.md`。细节见 `prd.md` 的 Part A 一节、`design.md` 第 12–14 节、`implement.md` 的“夜调整”与 B10–B12。挂机期间不提交、不再逐阶段停下等实机；开窗自检已放开（可能被锁屏遮挡）。下表与第 3 节里“独立仓库、单独分发”的说法已被取代。
>
> **执行顺序（用户 2026-12-13 夜：有 5 小时用量限制，子代理一次只跑一个）**：B10 内置化（进行中）→ B11 详情页 → B3 阶段 4 → 网站文档（曾启动后暂停，网站与 SDK 仓库里可能有半成品，恢复时先 `git status` 看清）→ 阶段 5 检查与复审 → Part B（调查曾启动后暂停，`12-12-plugin-c-dotnet-sdk/research/` 里可能有半成品）。`NamedPipe.h` 已改为归内置 IslandCaller 插件所有（用户追加）。
>
> **2026-12-14 进度**：B10、B11、B3、网站文档（`docs/plugin/` 12 页）、只读检查及修正、无界面全集（666 秒 0 失败）都已完成；Codex 两轮复审报告在 `research/codex-review-b.md`、`codex-review-b2.md`，处理记录在 `implement.md` 末尾。Part B 已 `task.py start`（当前任务切到 `12-12-plugin-c-dotnet-sdk`），D2（C# SDK）完成，D1（宿主托管加载）待做。
>
> **2026-12-14 挂机结束时的状态（用户回来先读这里）**：Part A 与 Part B（D1–D7）全部实现完毕，**四个仓库都未提交**：主仓库（`bcfaee93` 之上约 100 个文件）、SDK 仓库（`01c27d5` 之上，含新目录 `dotnet/`）、新仓库 `D:\Project\Inkeys\PlugIn\SecRandom`（已 `git init -b main`，无提交）、网站仓库（`docs/plugin/` 14 页 + 配置）。外部旧仓库 `D:\Project\Inkeys\PlugIn\IslandCaller` 未动、已被内置版取代。验证：ARM64 构建、无界面全集 0 FAIL、C++/C# Hello 自检全过（x64、Win32 也跑过 C#）、网站生成通过；Codex 三轮复审（Part A 两轮、Part B 一轮）与两次只读检查的意见都已处理（`research/codex-review-*.md` 与两个任务的 `implement.md`）。待用户：实机验收（本任务 `implement.md` 手工清单 1–13，第 3 步任务 `implement.md` 手工清单 1–7，以及阶段 3 IslandCaller 的真实点名）、决定提交方式、构建机需装 .NET SDK 10+。

| 阶段 | 状态 | 内容 |
|---|---|---|
| 1 主栏组件 | 完成、已实机、已提交 | 接口 0.2.0；`Plugin.BarCatalog`；四个主栏实例同步；SVG 与 PNG 图标；组件库“插件”分类；`authors` 数组；未知按钮；插件 ID 保留前缀 `Component` |
| 2 声明式设置项 | 完成、已实机、已提交 | `Plugin.Settings`；清单 `settings` 字段；三种新输入行；详情页按声明绘制；`inkeys.settings` 服务与事件 |
| 3 IslandCaller | 完成、已提交、实机延后 | 见第 3 节与 `implement.md` 阶段 3 记录；用户决定先推进，实机后补 |
| 4 策略开关 | 未开工 | 见第 4 节 |
| 5 收尾 | 未开工 | SDK 文档与宿主规范；全量测试；`trellis-check`；Codex 独立复审（骨架与第 2 步一起）；归档 |
| 6 .NET 10 加载 | 未规划 | 第 3 步任务 `12-12-plugin-c-dotnet-sdk`；开工前要先定“.NET 10 运行时从哪来”并写设计 |
| 7 C# SDK | 未规划 | 封装全部服务；NuGet 包与模板；C# 版 Hello |
| 8 SecRandom 闪抽 | 未规划 | C# 第三方插件（作者是用户、新仓库），用 NuGet `SecRandom.Integration.Client` 1.2.0；不可用时按钮自动禁用；删除宿主里旧版 SecRandom 的三个内置组件及随之无人使用的 `Helper.SecRandom.cppm`、`Helper/NamedPipe.h` |

每个阶段结束交用户实机，实机通过后再做下一个。

## 3. 阶段 3 要做的（IslandCaller，C++ 第三方插件）

用户已定、不要再问：

- 目录 `D:\Project\Inkeys\PlugIn\IslandCaller`，独立 git 仓库，单独分发，不随 Inkeys 自带。
- 插件 ID `hickorytrail.islandcaller`；许可证 GPL-3.0；`authors` 两人：AlanCRL、HickoryTrail，邮箱暂不填。
- 注册一个按钮（本地 ID `call`），图标用从宿主移过来的 `compRollCallSingle.svg`。
- 管道读写用“共享实现”：把宿主的 `Inkeys/Inkeys/Helper/NamedPipe.h` 复制进插件仓库并注明来源（插件是独立 DLL，调不到宿主内部代码）；协议部分取自 `Helper.IslandCaller.cppm`。连接预算 100 毫秒，一次写入 JSON，请求见 `research/pr-278-review.md`；读到对方断开为止，最多等 5 秒；失败写一条警告日志。
- 两个设置项：点名人数（整数 1–10，默认 1）；“IslandCaller 未运行时禁用按钮”（开关，默认开；开着时每 3 秒用 `WaitNamedPipeW` 探测管道是否存在，据此 `SetEnabled`）。
- 宿主侧删除内置的 IslandCaller：注册项与 `BarComponentId::IslandCaller2`、动作 `IslandCallerIpcLite`、`Helper.IslandCaller.cppm`、`ComponentActions` 里对应的后台实例、配置键 `UI.Bar.ShortcutButton.RollCall.IslandCaller2` 与旧开关导入、i18n 键 `IslandCaller2Title/Short/Description` 与 `IslandCallerRequirement`（20 个语言、快照、键头文件）、图标资源及其登记、组件库数组条目、写死组件清单的测试、规范里的对应行。`RollCallSection`、`RollCallLabel` 与 `NamedPipe.h` 保留（SecRandom 还在用）。
- 旧 ID 清理：布局读入时丢弃 `Component.ShortcutButton.RollCall.IslandCaller1` 与 `…IslandCaller2`。现在未知按钮已经可以手动删除，这一步与它有重叠，但用户当初选的是“由宿主清掉”，照做。
- 细节在 `design.md` 第 7 节。实机需要本机装有 ClassIsland 与开启 IpcLite 的 IslandCaller（没有的话只能验到“未运行时按钮变灰、点击不卡界面、日志有记录”）。

## 4. 阶段 4 要做的（策略开关）

- 服务 `inkeys.policy` 的接口已在 `abi.h` 里（`IInkeysPolicy::Deny`、`IInkeysPolicyToken::Revoke`），SDK 封装也已写好（取不到服务时安静降级）；宿主现在对它返回 `E_NOINTERFACE`，本阶段接通。
- 新模块 `Inkeys.Plugin.Policy`（纯逻辑，进无界面测试）；插件停止时自动收回凭据（`Plugin.Host` 里登记的 `pluginStopped` 清理函数再加一项）。
- 功能点两个：`bar.button:<组件ID>`、`annotation.enter`。
- **“进入批注”被禁用时的规则（用户裁定）**：不在批注时不能开始批注（按钮、快捷键、放映自动进入、穿透按钮带回都算）；已在某个批注工具时可以继续用并改笔形颜色粗细，但不能切到别的批注工具；可以退到选择或穿透，退出后禁用期间不能再进；清空按钮不受限；不强制退出正在进行的批注。工作区恢复（白板回桌面、放映场次变化、崩溃恢复）按“保持不变”处理、不拦。
- **是否作用于白板用户没说**，我暂按“不作用”写的；开工前可以顺口再确认一次。
- 禁用原因只记录、不显示（等以后的消息气泡）。
- 拦截位置与风险在 `design.md` 第 5 节与 `research/policy-gate-points.md`（工具状态 15 处写入点共用一把锁，没有单一入口）。
- 验收用 Hello 示例：加两个开关文件，“禁用进入批注”“禁用某个内置按钮”。

## 5. 做事方式（本轮行之有效）

- 接口头文件 `abi.h` 由主会话亲自写定；实现交给 `trellis-implement` 子代理，**顺序执行、不并行**（同一棵构建树）；每个子代理做完由主会话复核（改动范围、编码、重跑 `--plugin-only`、看离屏截图），再用 `trellis-check` 子代理做只读检查（明确要求只报告不改）。
- 子代理因 503 等中断时用 `SendMessage` 续接，不要重开；主栏相关的后续小改动继续发给同一个子代理更省。
- 任务说明里必须写的约束：UTF-8 带 BOM 与 CRLF；不提交；不启动可见界面；自检参数全等匹配、用 `& exe 参数 | Out-File`；先读自检实现确认不弹窗；不要 `git checkout`/`stash`/`reset`。
- 用户实机期间不要重新构建（会替换他正在用的 `Inkeys.exe`）。
- 提交只在用户当次明确说时做；从不推送。

## 6. 工具与路径

- 构建：`powershell -NoProfile -ExecutionPolicy Bypass -File "%TEMP%\inkeys-codex\plugin\build.ps1" -Repo 'D:\Project\Inkeys\Repo\Inkeys-draw' -Log <日志>`（`Debug | ARM64`，日志末尾 `EXIT=`；增量约 5 分钟，全量约 11 分钟）。
- 无界面测试：`Build\ARM64\Debug\InkeysHeadlessTests.exe --plugin-only`（秒级）；全集用 `%TEMP%\inkeys-codex\plugin\headless.ps1 -Mode --no-window -Tag <名> -OutDir … -Exe …`（约 7–9 分钟，日志不应有 `FAIL`）。
- 产品自检（不开窗口）：`Inkeys.exe --plugin-host-test <插件目录>`、`--bar-eraser-offscreen-test`、`--ui3-host-offscreen-test`。
- 多语言：`pwsh -NoProfile -File Scripts/i18n.ps1 check`。
- 示例插件的实机位置：`Build\ARM64\Debug\Inkeys\Plugin\example.hello`（`Build` 不进版本库）。那里的 `Data\click-sleep.flag` 是用户实机留下的，会让 `--plugin-host-test` 原地运行有 3 项失败；自检用不含它的副本。
- SDK 示例生成：`D:\Project\Inkeys\PlugIn\SDK\samples\cpp\Hello\Hello.sln`，输出布局在 `out\Debug\example.hello`。
- 离屏截图：`%TEMP%\inkeys-codex\plugin\shots\`。
- Codex 复审（最后做）：需要 `USE_PROXY=1`、不受沙箱限制的命令环境；脚本 `%TEMP%\inkeys-codex\plugin\run-codex.sh`；`gpt-6.3-astra` 可用、Fast 不可用；模型满载时每次重试等约 5 分半。
- SecRandom 文档站 WebFetch 抓不到，用 `curl` 直连可以。

## 7. 已知限制与留到收尾的事

- 规范文档没跟上：`plugin-host.md`（三项服务、`PostEvent`、停止通知、设置项）、`bar-icons.md`、`configuration-i18n-and-assets.md`、`settings-component-editor.md`（“未知 ID 在组件页不可见”已不成立）。
- SDK 文档没写：`docs/bar-components.md`、`docs/settings.md`、`docs/policy.md`（含命名规则、“本地 ID 是兼容性承诺，升级时不要改”、PNG 建议用正方形）；`README.md`、`AGENTS.md`、`docs/versioning.md` 里“当前 SDK 版本 0.1.0”的文字。
- 组件库“全部”页签里插件卡片的副标题用的是说明文字，很长时可能被截断。
- 未知按钮的悬停提示（“未知组件：完整 ID”）在大尺寸档也显示，超出原有“只在小尺寸档提示”的规则；用户实机后没有提出异议。
- ~~设置取值所在的 `Data` 目录不查目录联接。~~ 2026-12-14 已修（Codex 复审第 1 条）：取值文件、入口 DLL、暂存更新都改查重解析点。
- 干净检出缺 SDK 头文件（Codex 复审第 9 条，已知、不改）：主工程经 `Inkeys/additional/InkeysPluginSDK/` 引用 `abi.h` 与 `plugin.hpp`，现在是本机目录联接（指向 `D:\Project\Inkeys\PlugIn\SDK`），Git 树里没有这个路径。SDK 远程仓库建好后要换成子模块并固定到一个提交；在那之前，任何别的机器、CI 或发布构建都要先准备好这个目录，否则编译不过。
- `setting_design_tests.cpp` 的越南语字形用例对字体图集扩容时机敏感：新增界面文案可能让它走“重画一帧再比”的分支，这是预期的；如果它在别的原因下失败才需要查。
- 没验证过的：Release 构建、Win7 实机、模板工程在 Visual Studio 里按 F5、恶意 SVG 在光栅化库里的表现。
- 设置页布局用户说“后续统一处理”，不要在本任务里单独美化。

# 执行计划

按顺序执行；每步完成后在本文件末尾记一行。子代理一次只跑一个。

1. **外部仓库同步**：把主仓库内置版 `IslandCaller.cpp`、`NamedPipe.h`、`settings.json` 的行为改动移植到 `D:\Project\Inkeys\PlugIn\IslandCaller`，DLL 导出入口保持不变。编出 Release 的 Win32、x64、ARM64 三种架构，并打包到 `out/Release/hickorytrail.islandcaller/`。用 `--plugin-host-test` 跑本架构这一份做冒烟检查。
2. **放入主仓库**：复制打包产物到 `Inkeys/src/plugin/builtin/hickorytrail.islandcaller/`。在 `Inkeys.rc` 里按平台宏登记清单、设置、图标和本架构 DLL；在 `Inkeys.vcxproj` 里给 ResourceCompile 按平台加宏。
3. **移除内置 IslandCaller**：删除源码目录、对应的 rc 和 vcxproj 条目、`BuiltinEntries.h` 中的声明。内置表置空，改为 `std::span`。
4. **宿主数据与操作**：
   - 新增内置第三方插件表；
   - 扫描合并出占位条目和 `bundled`/`bundledVersion`；
   - “只有 Data 目录”的隐藏规则改为生成占位条目；
   - 实现 `InstallBundled`、`ReplaceWithBundled`、`UninstallBundled`；
   - 启动时处理 `.uninstall` 标记，不论总开关是否开启。
5. **设置页**：操作按钮行、启用开关的显示条件、版本提示、默认页签、卸载对话框（GDI+，× 表示取消）、新增 i18n 键（20 种语言）。
6. **测试**：
   - 改写 `--plugin-host-test` 里内置部分的断言，新增释放安装版的检查；
   - `plugin_tests.cpp` 增加占位条目和版本比较的用例；
   - 只跑必要子集：`--plugin-only`、插件宿主自检、`i18n.ps1 check`，`setting_design_tests` 中与插件页相关的部分。
7. **GDI+ 对话框 i18n 检查**：先用布局探针做无窗口检查。需要开窗抓图时先征得用户同意。
8. **规范与文档**：`plugin-host.md` 增加“内置第三方插件”一节；网站 `docs/plugin/` 中 IslandCaller 的说明改为内置第三方插件。
9. **构建与全量门禁**：ARM64 Debug 解决方案构建、Win32 和 x64 构建、全量 `--no-window` 跑一次。
10. **实机交给用户**：
    - 安装、启用、重启加载、点名；
    - 运行中升级或降级，重启后生效；
    - 卸载时分别点“是”“否”“×”；
    - 只有 Data 目录时，安装后沿用原来的设置。

## 回滚点

- 第 3 步之前：主仓库只多了资源文件，删掉即可恢复。
- 第 3 步之后：内置 IslandCaller 已删除，回滚需要用 `git restore` 恢复第 3 步删除的文件。

## 记录

- 2026-12-14 第 1 步：外部仓库同步了删除周期探测（`src/IslandCaller.cpp`、`settings.json`、`README.md`），Release 三架构重编（EXIT=0，DLL 160–201 KB）。
- 第 2–3 步：产物复制到 `Inkeys/src/plugin/builtin/hickorytrail.islandcaller/`；`Inkeys.rc` 改登记 `BUNDLED_ISLANDCALLER_*`（DLL 按 `INKEYS_RC_PLATFORM_<平台>` 选），`Inkeys.vcxproj` 加无条件的 ResourceCompile 宏；内置 IslandCaller 源码目录删除，内置表返回空 span。`ui3_input_tests.cpp` 里测 `NamedPipe.h` 的用例随文件一起移出主仓库（该文件现在只在插件仓库里）。
- 第 4 步：`Plugin.Builtin` 增加内置第三方插件表与 `WriteBundledPackage`；`Plugin.Host` 增加占位条目、`bundled*` 字段、`ItemState::NotInstalled`、安装/替换/卸载、卸载标记、扫描序号与“扫描中再请求不丢”。
- 第 5 步：详情页“插件属性”版本说明与操作按钮行、默认页签、未安装时的设置页签说明；`Setting.cpp` 新业务 `PluginPackage`（卸载确认框为 GDI+ Yes/No 加 ×）；20 种语言新增 21 个键，`i18n.ps1 sync`/`check` 通过。
- 第 6 步（部分）：ARM64 Debug 构建 EXIT=0；`--plugin-host-test`（C++ Hello）failures=0，含新断言“内置表为空”“安装版释放进只有 Data 的目录并通过检查”；`--plugin-only` failures=0；`--setting-attention-only` 加 `INKEYS_PLUGIN_ROW_SHOTS` 出了插件详情页样张（已安装可降级、未安装两种，深浅色），外观核对无误。
- 第 7 步：GDI+ 对话框按语言选字体（简繁中、日、韩各自候选，其余 Segoe UI），已有的 20 种语言布局探针覆盖按钮文字与越南语、土耳其语、罗马尼亚语、波兰语、乌克兰语的变音字母；新卸载框的标题、正文、按钮都经 `I18n::capture` 取当前语言。实际字形只能开窗看，留到实机。
- 第 8 步：`plugin-host.md` 新增 3.11 并改 3.8（内置表为空）与错误矩阵；`canvas-freeze-boundaries.md` 里 `NamedPipe.h` 的位置改正；网站 `docs/plugin/` 五个页面改为“内置第三方插件”，`pnpm docs:build` 通过。
- 第 9 步：x64、Win32 Debug 解决方案构建 EXIT=0；两者的 `--plugin-host-test`（C# Hello）failures=0，安装版断言用的是各自架构的 DLL；ARM64 全量 `--no-window` exit=0、0 FAIL（308 秒）。
- 未做：第 10 步实机（交给用户）；三个仓库（主仓库、IslandCaller、网站）均未提交。

## 追加：SecRandom 闪抽改为内置第三方插件（2026-12-14）

用户要求：SecRandom 插件也改成内置第三方插件，模式与 IslandCaller 一致。

- 外部仓库 `D:\Project\Inkeys\PlugIn\SecRandom` 重新 `dotnet build -c Release`（EXIT=0，仓库未改动）；`out\Release\sectl.secrandom\` 去掉 `pdb` 后复制到 `Inkeys/src/plugin/builtin/sectl.secrandom/`。
- 托管程序集是 AnyCPU：`Inkeys.rc` 无平台宏地登记清单、设置、图标与 `bin\dotnet\` 下 6 个文件（`BUNDLED_SECRANDOM_*`）；`Plugin.Builtin.cpp` 内置第三方插件表加第二项。宿主、设置页逻辑不用改。
- 自检：安装版断言里的 PE 架构核对只对原生入口做；消息带上插件 ID。
- 验证：ARM64 Debug 解决方案构建 EXIT=0；`--plugin-host-test`（C++ Hello）failures=0，两项安装版断言均 PASS；把安装版复制到临时目录直接作为自检目录加载，目录检查、加载与启动回调、.NET 运行时启动、按时退出均 PASS（其余是 Hello 专属断言）；`--plugin-only` failures=0。
- Win7 上仍显示“安装”，装好后按 `ManagedUnsupported` 拦下（与普通 C# 插件一致）。
- 未做：实机（安装、启用、重启加载、闪抽、卸载）。
- 实机反馈修正（2026-12-14）：① 运行中卸载 SecRandom 后重启，仍显示“将在下次启动时卸载”、本地版本 1.0.0。日志为 `Inkeys.Plugin.dll: Win32 error 5`：普通重启提前交接，旧进程仍映射着托管程序集。改为插件页重扫时对本次没加载过的插件补删（`RetryUninstallMarkers`）。② 卸载对话框正文只留“是否保留“{}”的用户数据？”，20 种语言同步，`i18n.ps1 check` 通过。ARM64 构建 EXIT=0，`--plugin-host-test` 与 `--plugin-only` failures=0。

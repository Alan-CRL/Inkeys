# 实施与检查顺序

- [x] 评审通过后再启动实施。实施和复核均需直接阅读 `.trellis/spec/native-desktop/configuration-i18n-and-assets.md` 第 392–492 行，自动注入会截断相关章节。记录分支、用户改动、旧 TTF 哈希与资源清单。按原编码及换行处理文件。先复查 IcoMoon 消费者和 Condensed 的资源编号、名称、加载路径，若发现真实依赖，先评估替代影响。
- [x] A 使用固定上游版本建立图标对应表，同步变更 TTF、RC、resource.h、工程与筛选器、设置引用、必要的控件常量和测试。清理两款旧图标字体与两份 Condensed。分别检查受跟踪缓存及实际产物。图标错误时将字体、映射和加载配置作为整体回退，保留其他工作区改动。
- [x] B 在 A 确定实际清单后核对用户 ZIP 和授权文件，更新 ThirdpartyLicenses、三份 README 与 NOTICE。保留 Noto 原文，核验引用和版权年份。确认 TOS、发布流程及未涉及的第三方文件无改动，未把协议打进 EXE。
- [x] C 依据 A 的图标和 B 的署名实现海报。验证 20 个地区的问候语、同文地区、热切换成功和失败、深浅主题、窄宽布局及缩放。新增断言复用现有设置无窗口测试，不能以资源存在代替字形检查。若布局有问题，可单独回退卡片和配套文案。
- [x] 运行 `pwsh -File Scripts/i18n.ps1 sync` 和 `pwsh -File Scripts/i18n.ps1 check`。定位 VS 原生 ARM64 MSBuild，在同一 PowerShell 调用内执行 `Remove-Item Env:PATH -ErrorAction SilentlyContinue`、`$env:MSBUILDDISABLENODEREUSE = '1'`、`& $msbuild InkeysRepo.sln /m /p:Configuration=Debug /p:Platform=ARM64`。至少留出 5 分钟，检查退出码和首个实质错误。
- [x] 在 `Build/ARM64/Debug` 使用 `InkeysHeadlessTests.exe --no-window --setting-font-pages-only` 和 `InkeysHeadlessTests.exe --no-window --setting-home-only`。确认 Debug harness 启用后运行 `Inkeys.exe --i18n-locales-test`、`Inkeys.exe --setting-font-lifecycle-test`，检查退出码。只运行无窗口入口，实际 GUI 观感留待授权。
- [x] 最终逐项对照字体文件、RC 与 EXE 的资源和哈希、旧图标残留、加载和绘制路径，确认正文八份字体不变。检查 `git diff --check`、`git diff --stat`、`git status --short` 以及新增文件。单列分发风险和未完成的视觉验证，不自动提交或推送。

## 2026-12-13 续接验收（copyright/font）

- HEAD 旧字体 SHA-256：Segoe Fluent Icons `82f5dc0e0cb9f41efad49e5423c76768ae0fc96e062a0893b6c729b863033013`，IcoMoon `ba2b01e4b3f7cf5b5b9b200de57cf7d1a40a043cc6bb0fe9d49732821f5dc950`，Condensed Bold `f4cab6822128e2fde6ea91751b9af4407001f01ca6235451ee6c968aa47ff022`，Regular `ef6accddbc7c494c87f5d264cfbf1b4d7def914d115b94528ffbe71f5cc7bf80`。图标对应见 [对照表](research/icon-map.md)。
- i18n sync、check 与 git diff HEAD --check 通过。清理 PATH 后本次进程路径为空，vcpkg 报错；仅恢复进程内单份 Path 后，原生 ARM64 MSBuild 构建 InkeysRepo.sln Debug|ARM64 成功（0 错误、531 警告）。
- 上述四项无窗口专项退出码均为 0。page-metrics.csv 共 1,664 条，覆盖 20 个地区、两种主题及两种加载器。未开启 GUI，图标语义、视觉观感与实际交互仍待人工验收。
- 新 EXE 的 TTF 资源 198、257、258、297、298、318–321 与 RC 和磁盘文件逐字节一致。八份正文与 HEAD 一致，EXE 未检出四份旧字体或独立许可文件的完整字节。单文件分发不会随附仓库许可文件，尚不能据此确认分发合规。TOS 留待后续更新，未改发布流程，未提交、推送或归档。

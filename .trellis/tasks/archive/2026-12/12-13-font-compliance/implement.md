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

## 2026-12-13 图标尺寸与映射复核（Claude）

- 用户实测发现新图标偏小、位置偏移。根因：旧 Segoe 字形撑满 em，Fluent 20 网格字形只占约 0.8。`ImFluent::SetIconFont` 增加 `glyph_scale`，设置页传入 `Design::IconGlyphScale = 1.25`；标题栏按钮按包围盒长边适配 12 DIP 并居中。逐字形对比：89 项中绝大多数缩放后与旧尺寸比值约为 1.00。
- 按旧字形轮廓重新比对，修正 19 项映射，详见[对照表](research/icon-map.md)。`_16`、`_24` 统一改用 20 网格。同步修改测试中的码位清单，真实页面快照夹具传入同一倍率。
- 原生 ARM64 MSBuild 完整构建 Debug|ARM64，退出码 0。`--setting-home-only` 退出码 0。`--setting-font-pages-only` 两次都只在 `[HomeWARP] bounded EVENT confirms draw/copy execution completed` 失败（10 秒 WARP 完成等待超时），两次失败位置不同（ru-RU 1.25 / ja-JP 2），其余检查均通过。尚未在 HEAD 上复跑以确认是否为既有的偶发问题。`zh-CN-200-dark-1-freetype.png` 快照中的图标尺寸与用户提供的旧版参照一致。真机标题栏按钮尚未核对。

## 2026-12-14 语言海报修订（Claude）

- 外围改为每个语种一个代表问候语（英、中、西的地区变体只取一个），共 16 个语种；当前语种整组退出外围，其余 15 个依次填入 15 个错落位置。编译期断言代表项覆盖全部语种且互不同族。位置绕开中央最大占位，字号 18–30 交错，26 及以上用粗体；透明度随字号增加，第四种色调取强调色淡色。
- 底部署名四行统一为 Body 字号、TextPrimary，不再加粗或用 Caption。`BeginCard` 圆角由 Overlay 8 DIP 改为 Control 4 DIP，与设置行、EDID 卡一致（赞助卡同步变化），并同步 rendering-and-ui 规范。无窗口测试改为检查四行署名整体位于问候语下方并留在卡片内。
- 原生 ARM64 MSBuild 构建 Debug|ARM64 退出码 0；`--setting-font-pages-only` 退出码 0（本次未复现 HomeWARP 超时）。已查看 zh-CN 100% 浅色、ja-JP 150% 深色语言页快照。
- `--setting-home-only` 首次运行在 `CheckVietnameseCaptionClipping`（scale 1.5 首帧）失败：海报多烘焙了正文字号，使该帧烘焙新字形时字图集重排、字形 UV 改变，而本帧已提交顶点仍是旧 UV，按 UV 匹配误报未绘制。测试改为先空跑一轮烘焙后再检查，产品绘制不受影响。重新构建后 `--setting-home-only` 退出码 0。

## 2026-12-14 提示图标复原（Claude）

- 用户实测发现提示行的蓝色 i 从实心变成了线框，且竖直方向偏上。Fluent System Icons Regular 不含任何填充字形，因此 `InfoTextAt` 改用 `DrawInfoBadge` 按旧 Segoe InfoSolid（U+F167）比例直接绘制：Accent 圆盘，圆径 0.9375 em；点与竖线用 `TextOnAccentPrimary`，等同旧字形镂空处在深浅主题下透出的底色。竖直方向改为按正文大写 H 的墨迹中线居中。FreeType 下字形重心比行槽中线低约 0.08 em，这就是原来偏上的原因。
- 测试：附注用例改为检查强调色圆盘的尺寸；手掌橡皮页改为以竖线的 4 个 TextOnAccent 顶点定位紧随其后的正文。规范 settings-attention-notes 与对照表同步更新。
- 原生 ARM64 构建退出码 0；`--setting-home-only`、`--setting-eraser-only` 退出码 0；`INKEYS_FONT_PAGE_LOCALE=zh-CN INKEYS_FONT_PAGE_SCALE=150 --setting-font-pages-only` 退出码 0，深浅主题快照中实心 i 与中文正文竖直对齐。

## 2026-12-14 图标居中与侧栏修正（Claude）

- 用户实测发现所有新图标偏上（汉堡、导航悬停块最明显），折叠态图标偏右。根因：`FluentSystemIcons-Regular.ttf` 的 glyf 头把 xMin/yMin 记为 0（如 info 头部 (0,0,451,450)、实际轮廓 (50,50,450,450)；汉堡 (0,0,451,401) 对 (50,125,450,400)），stb_truetype 直接采用头部包围盒，`DrawIcon` 按它居中会让墨迹偏右上，偏移量 0.05–0.125 em。修正：新增 `ImFluent::GetGlyphInkBounds`，从字图集像素求墨迹范围（按烘焙字号、码位、打包槽、纹理缓存），`DrawIcon` 与标题栏按钮改按墨迹居中并取整；上游字体文件保持原样。de-DE 200% 快照中无下伸字母的导航行，图标与文字中线差 ≤0.5 px（原为 2.5–5 px）。
- 侧栏宽度：`NavigationState::openPaneWidth` 由 `UpdateNavigationOpenWidth` 按当前语言实测标题、顶部、中段（含父项箭头、内联子项缩进与滚动条）、底部及浮层子项的标签宽度求得，取值 248–320 DIP；展开侧栏与折叠浮层共用，切换语言时已展开的侧栏直接换宽，不播放动画。
- 收起动画：行宽不足以把父项箭头放在 40 DIP 图标区右侧时，不画箭头、不缩窄父项，之后 40 DIP 内淡入，避免箭头在收起末段压住并裁掉父项图标。
- 折叠态：图标槽本身居中，原来的偏右来自上述包围盒问题。导航中段有滚动条时，行右缘距滑块留 4 DIP，与左侧距窗口边一致，按钮因此加宽 2 DIP。
- 本轮改动的 imfluent.h/.cpp、Setting.Design.h、Setting.Layout.h、Setting.Typography.h 补上 UTF-8 BOM。测试中侧栏图标居中改为检查墨迹，滚动条间隙断言改为距滑块 4 DIP 且不进入轨道。
- 验证：原生 ARM64 构建退出码 0；`--setting-home-only` 与 `--setting-eraser-only` 退出码 0（另把旧的“距轨道 4 DIP”间隙断言改为距滑块 4 DIP）；`INKEYS_FONT_PAGE_LOCALE=de-DE INKEYS_FONT_PAGE_SCALE=200 --setting-font-pages-only` 退出码 0。快照夹具不渲染折叠态，折叠态居中、滚动条间隙与收起动画由用户实机确认通过（2026-12-14）。

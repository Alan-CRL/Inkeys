# 字体与图标字体合规性整改

## 目标与边界

在 `copyright/font` 上使实际随附字体、界面图标、用户可见的署名和源代码仓库的许可说明相互一致。设置页保留原有操作含义和视觉风格，新增可随语言切换的问候海报。三个工作项共享同一份字体清单，在本任务内统一验收。

## 工作项与验收

### A　旧字体清理与图标替换

- 查清 IcoMoon 的资源、加载和实际字形消费者，处理仍依赖它的图标后，移除字体及相关现行说明。移除没有运行时使用者的 HarmonyOS Sans Condensed Regular / Bold，保留现有 SC、TC 和 Noto JP、KR 常规及粗体的原始文件。
- 移除随附的 Segoe Fluent Icons，采用 [Microsoft Fluent UI System Icons](https://github.com/microsoft/fluentui-system-icons/tree/main/fonts) 图标字体。逐项按原用途匹配设置页字面量和控件内部实际使用的图标，尽量保留原轮廓、大小、位置和选中状态差异。
- [ ] 源码、资源脚本、必要的工程登记和相关测试均不再依赖旧字体。当前分支受跟踪的字体副本和新构建的程序中无旧字体残留，无需用户安装旧字体。
- [ ] 设置导航、语言选择、反馈等控件在现有主题和缩放下无缺字、错图、截断，原操作和文字排版不变。

### B　字体声明与许可证

- 移除 README 中已停用的 Douyu Font 条目。更新 README.md、README_zh-CN.md、README_zh-TW.md、NOTICE 和相应第三方许可文件。区分实际内嵌的字体、适用许可及使用范围，保留原始版权和完整授权文本，明确各资源适用各自条款。README 说明当前资源清单时避免将新说明写成对未改 TOS 的逐字引述。
- 覆盖 HarmonyOS Sans、Noto Sans JP / KR（简述日、韩主字体与补字用途）、Fluent UI System Icons。注明可复核的上游来源，不凭名字推断版权或将项目许可证一概套用到字体。
- 已确认字体资源仅通过 RC 向 EXE 嵌入 TTF 文件。完整原始授权协议及许可证文件保存在仓库中，不加入 RC 或 EXE，不新增协议阅读弹窗，保留原有字体元数据及语言页署名。
- [ ] 三份 README、NOTICE 与实际字体清单一致，仓库可查到对应的版权及完整许可原文。RC 和 EXE 未额外包含字体许可证文件或协议全文。
- 分发风险仍需单列。仅获得 EXE 的用户不会随包获得仓库中的许可文件。完成上述改动不代表已确认单文件分发满足所有许可条件。

### C　设置 → 语言页海报

- 在当前语言选择控件下方放置与“赞助我们”相似的白色卡片。上部以所有受支持语言书写“你好”，中央仅用大字号展示当前生效语言的问候语，字体名称与版权信息仅在底部展示。其他语言的问候语环绕中心，向外逐渐变浅，可适度倾斜、重叠。下部独立一行明确说明使用 HarmonyOS Sans，保持醒目、无需交互即可阅读。版权和 Noto Sans JP / KR 的用途可用较小字号，均不随外围装饰渐隐。
- 2026-12-14 用户修订：外围不再出现与中心同语种的问候语（含同语种其他地区），每个语种在外围只出现一次；外围排布更错落、配色略作调整。底部署名四行统一用普通正文字号与颜色，不加粗。卡片圆角与设置行等其他块一致（4 DIP）。
- [ ] 覆盖现有 20 个语言地区选项，切换成功后，中心和外围问候语同步更新，例如从简体中文切到日语时，中心由「你好」变为「こんにちは」，且中心不显示字体族名。外围不遮挡中心和署名，深浅主题、窗口宽度及缩放变化下无缺字或控件遮挡。保留现有语言列表、排序、热切换及失败回退行为。

## 已查证的现状

- `Inkeys/Inkeys.rc:128–150`、`Inkeys/resource.h:45–49`、`Inkeys/Inkeys.vcxproj:1518–1519`、对应 `.filters:3408–3411` 登记了两种旧图标字体。`Inkeys/Inkeys/UI/Setting/Setting.cpp:2474–2485` 将 Segoe 和 IcoMoon 合并进旧字体，独立图标字体还直接使用资源号 257。`InkeysHeadlessTests/setting_design_tests.cpp:8639–8680,8893` 读取旧 TTF。对照 IcoMoon 码表，8 个图标为 U+F900–U+F907，产品与测试源码初查未见直接使用，尚未验证动态绘制。已跟踪的 `Inkeys/Inkeys.aps` 中逐字节匹配到两个旧字体全文。`Inkeys/Inkeys.vcxproj:1311` 编译 RC，普通构建不保证刷新 [VS 资源编辑器缓存](https://learn.microsoft.com/zh-cn/cpp/windows/resource-files-visual-studio)。现有 ARM64 Debug EXE 含四个 Noto 文件，APS 不含，二者需分别核验。
- `Setting.Shell.cpp:95–101,155` 与 `Setting.cpp:3396` 同时存在 ImFluent 宏和直接码位。`Inkeys/additional/imfluent/imfluent_icons.h:16–20` 使用 UTF-8 字节宏。微软 Regular 的上游 JSON 和字体含超出 U+FFFF 的码位，需核对所选图标在当前 ImGui 配置下可用。上游 [MIT 许可](https://github.com/microsoft/fluentui-system-icons/blob/main/LICENSE) 署名为 Microsoft Corporation，2020 年。
- 用户提供的 `HarmonyOS Sans_v1.9.zip` 通过 CRC 校验，SHA-256 与 [Scoop 1.9 清单](https://github.com/hoilc/scoop-lemon/blob/428935fc/bucket/harmonyos-sans.json) 一致。四个 SC、TC 文件均为 1.9，署名年份为 2021–2023。两个 Condensed 仍为 1.0，署名年份为 2021。六个文件均与仓库对应文件逐字节相同。此前的[华为 1.0 包](https://developer.huawei.com/images/download/general/HarmonyOS-Sans.zip)仅匹配两个 Condensed，[另一官方包](https://developer.huawei.com/images/download/next/HarmonyOS-Sans.zip)版本不同。七份 LICENSE.txt 一致，与此前核对的 1.0 包协议哈希也相同。第 2 节涉及显著声明、保留原始版权与协议、禁止修改和单独再分发。
- `Inkeys/Inkeys.rc:136–138` 和 `Inkeys/resource.h:69–70` 嵌入 Condensed Bold、Regular（ID 295、296），另见 `Inkeys/Inkeys.vcxproj:1510–1511`、`.filters:3384–3387`。已有本机 Debug EXE 和 APS 都含这两个文件。`Inkeys/IdtMain.cpp:3990–4005`、`RenderPipeline.cpp:1209–1224`、`Text.Font.cppm:207–211,262–265,345–349` 只按传入列表构造 DirectWrite 集合。`Setting.cpp:2436–2485` 和 `MessageBox.Window.cpp:500–516` 也只加载明确指定的资源，均未使用这两个 ID。全仓未找到按该字体族绘制的代码。
- `Inkeys/src/ttf/NotoSans-README.md` 记录 JP、KR 静态字重的来源，目录已有两份带 Adobe 版权的 [OFL 1.1](https://openfontlicense.org/open-font-license-official-text/) 原文。`NOTICE` 目前以代码库为主。`.github/workflows/build-windows.yml:748–754` 三架构更新包只打包 Inkeys.exe，仓库文件不会自动随包下发。
- `Inkeys/IdtI18nLocales.h:24–44` 定义 20 个地区项，部分同语言或共用字族。`Setting.cpp:3382–3404` 为语言选择区域，`:5599–5616` 为赞助卡片。

## 不在本次范围

- 不改 `TOS/zh-CN.md:310–312`、`TOS/en-US.md:311–313` 和线上条款。下次更新 TOS 时一并删除 Douyu 和旧图标条目，按最终字体清单补齐 HarmonyOS Sans、Noto JP/KR、Fluent 的版权与许可边界。
- 不调整无关 SVG、其他第三方库、语言配置或发布流程，不重写 Git 历史。未获明确授权不打开 GUI、不提交、不推送。

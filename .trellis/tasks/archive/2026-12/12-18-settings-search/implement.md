# 设置搜索实施与验证清单

方案已确认，实施分支为 `feature/search`，由本地 `refactoring/draw` 的 `a85c4b85` 创建。各阶段按下列顺序执行，验收编号对应 prd.md。

## 准备与实施

勾选表示实施和可执行的无窗口检查已完成，真实窗口及插件宿主的验证范围见下方逐项验收。

- [x] 核对当前任务、工作树和最新差异，按 Trellis 开发流程加载原生桌面、导航、语言、插件与动效规范。检查原有编码和换行，保护其他未提交内容。
- [x] R2、R8、R10 盘点 Setting.cpp、Setting.Pages.cpp、导航表、组件与特殊行，列出目标、父条件、共享行 ID、详情路由和下拉选项。首先用开机自启、主题、透明度、动态边缘光影和一个绘制详情页验证声明与渲染复用，然后覆盖其余内置设置。无窗口核对声明唯一性、目的地有效性、现有分页归属及首次未访问页。
- [x] R5、R12 增加独立别名资源、sync 和 check。用临时样本覆盖新键、空缺、重复同步、迁移、无效语言和错误值，确保现有填写内容不丢失。界面新增文案按基准语言和 i18n 生成流程处理。按全部 20 个地区语言逐项补充别名，保留各地常用表达和必要公共缩写。
- [x] R3、R4、R10、R11 编写可在无窗口环境运行的索引和匹配逻辑。建立空别名、英文补充、规范化、同名不同目标、稳定排序、通用选项和失败回退用例。记录实际条目数、首次构建和重复查询情况，验证空闲帧无重复评分。
- [x] R9、R10 接入宿主视图和插件设置修订，核对内置、已安装和已移除插件。测试未开详情时的标题、说明、选项和动态更新，失效选择不能触发其他目标。纯数据测试复用 SettingsStore 样本，避免把运行时插件宿主引入无窗口工程。
- [x] R1、R7、R13 接入 ImFluent 可选显示参数和标题栏搜索入口。先验证默认控件行为，再验证独立面板、双行右端省略、标题栏命中、键盘和输入法、失焦及清除。检查 720、960 DIP 和最大化宽度、多档 DPI、浅深色、滚动条、开屏可见性及窗口重开。
- [x] R6、R8、R9 连接现有导航、详情页、条件父项、外层滚动与高亮。测试同页、跨页、快速替换目标、禁动画、插件移除和原词再选。检查定位不引发设置修改，原有控件编辑与保存仍正常。

## 验证入口

在实施中新增搜索脚本后，按需执行生成命令，逐项检查实际差异。检查命令与写入命令分开运行，记录退出码及首个有意义的失败。

```powershell
pwsh -File .\Scripts\i18n.ps1 sync
pwsh -File .\Scripts\search.ps1 sync
pwsh -File .\Scripts\i18n.ps1 check
pwsh -File .\Scripts\search.ps1 check
```

用 Visual Studio 安装发现工具定位 ARM64 原生 MSBuild，复用现有解决方案依赖顺序。完整构建超时至少 5 分钟。在同一次 PowerShell 调用内处理 Path 与 PATH，确认有效搜索路径后构建。

```powershell
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$msbuild = & $vswhere -latest -products * -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\arm64\MSBuild.exe' | Select-Object -First 1
if (-not $msbuild) { throw '找不到 ARM64 原生 MSBuild' }
$buildSearchPath = $env:Path
Remove-Item Env:PATH -ErrorAction SilentlyContinue
if (-not $env:Path) { $env:Path = $buildSearchPath }
if (-not $env:Path) { throw '构建搜索路径不可用' }
$env:MSBUILDDISABLENODEREUSE = '1'
& $msbuild .\InkeysRepo.sln /m /p:Configuration=Debug /p:Platform=ARM64
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
.\Build\ARM64\Debug\InkeysHeadlessTests.exe --no-window
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
git diff --check
git status --short --untracked-files=all
```

- [x] 复用 setting_session_state_tests.cpp 的几何与会话样本，更新高度断言并保留原有拖窗、按钮、缩放边界检查。复用 setting_design_tests.cpp 的 CheckNavigationTree、CheckGeneralSections、CheckHierarchicalNavigation 与 ImGui 无窗口输入测试，覆盖 R1 至 R13。核对测试工程与主工程的真实链接范围，单独标记无法由无窗口环境验证的交互。
- [x] 跑完 PRD 里的代表性查询和全部语言检查，记录匹配目标、重复项、排序和翻译回退。检查资源打包、生成头、快照及新文件编码与换行。按仓库约定保持无窗口验证，原生拖窗、真实输入法及视觉效果若未实测，按未验证报告。
- [x] 最后由 Sonnet 5.5 做整体复核及全部 20 种语言的专项复核，核对实现、差异、测试证据、地区表达与误命中。记录实际模型、复核结论、必要修正与针对性复验。如指定模型届时不可用，明确报告待复核项。
- [x] 提交验收报告，按编号列出通过、未通过和未验证部分。重点回查共享 ImFluent 默认行为、标题栏与开屏偏移、插件目标失效和别名维护。回退时先解除搜索导航及控件接入，再处理本次声明和资源变更，避免覆盖其他工作。

## 已执行验证

- 完整解决方案 `InkeysRepo.sln` 的 Debug | ARM64 构建通过。审阅后复建为 0 个错误，9 条 C4267 警告均来自现有 hashlib++ 头文件。无窗口弹层和常规设置专项返回 0。完成审阅修正后，重新执行全量 `InkeysHeadlessTests.exe --no-window`，退出码为 0。
- `Scripts/i18n.ps1 check`、`Scripts/search.ps1 check` 和 Trellis 任务上下文校验通过。21 份嵌入程序的 JSONC 与源文件逐字节一致。两份声明合计 192 个目标、188 个标题键，20 种语言和公共词共 3,017 个别名。
- 临时样本验证了跨文件父项、错误父项行号和非法词表数据。只保留一项已填内容后，同步补入 187 个空对象，已有别名和注释保留，再次同步文件内容不变。
- ARM64 临时命令行使用实际匹配器，读取声明中的标题、说明、选项、英文标题和别名。20 种语言及简中空词表共 175 组查询，预期目标均进入前十。对每种语言的 GPU、Esc、PPT、FPS、DPI 逐条检查，所有命中均包含连续片段。简中和美式英语下 Esc 均只返回一个目标。该测试未加入路径、动态选项和插件，结果数仅指该数据集。单次优化构建样本中，192 项纯匹配索引构建耗时为美式英语 0.85 毫秒、简中 1.37 毫秒，未计资源解析和首帧绘制。
- 另用临时 ARM64 程序载入设置搜索的声明、索引、路径、条件和选中逻辑，以真实本地化文案和模拟宿主、输入、语言发布及配置状态检查全部 3,840 个本地化目标。每个目标有标题和路径，路由归一化后不变，搜标题能找到自身。200 组隐藏与可见子项的提示和跳转均符合预期。模拟英文准备失败后，原索引保持可用，下一次重建恢复英文补充。

## Sonnet 5.5 复核与修正

`model:claudeAgent/claude-sonnet-5-5` 完成实现及 20 种语言的只读审阅，未发现阻断项。审阅覆盖设置入口、ImFluent、搜索与定位、测试、脚本、界面翻译及别名。构建与运行验证由主执行者完成。

- 复现短缩写在长字段中跳字引入的误匹配。限制标题及别名间隙，说明、路径、选项及已登记短缩写改用连续命中。保留“栏背透”“崩溃墨迹”和 `opcty`，补充误匹配及索引刷新回归用例。
- 在输入编辑后按需读取橡皮快照，提示和确认使用同一份条件。具体指出所需的设备或动态粗细模式，跳转不改动设置。同步脚本校验父项，英文补充准备失败可在下次重建重试，插件导航函数明确包含页签切换。
- 补入日语、韩语的动画速度与土耳其语的启动位置别名，调整英国英语、香港繁体和巴西葡萄牙语的表达。下表按语言单独计数，公共词另列。

## 逐项验收

| 编号 | 已验证 | 尚未实测 |
|---|---|---|
| R1、R7 | 标题栏几何、不同缩放和窄窗、单独宽面板、滚动边界与省略绘制 | 原生窗口的拖动、双击最大化、浅深色外观 |
| R2、R4、R5、R11、R12 | 未访问页声明、词表同步、精确与模糊查询、英文补充、地区表达及缩写 | 无已知失败项 |
| R3 | 跨语言重建、英文准备失败恢复和翻译检查 | 真实字体或语言切换失败时的窗口表现 |
| R6、R8 | 鼠标与键盘选择、同名目标替换、实际设置行定位、父条件提示与路由 | 跨页动画中的滚动位置和高亮时序 |
| R9、R10 | 插件样本的标题、说明、选项、修订和移除，内置共用选项及排序 | 真实插件在结果展开期间装卸、动态更新及详情页定位 |
| R13 | 聚焦、全选、方向键、确认、Esc、清除、重开结果和保留原词 | 原生输入法、真实关窗重开焦点和快捷键分发 |

## 开窗预建与联想补充（R14、R15）

- 新增 31 个页面与子页、12 个主页和反馈入口、3 个侧栏按钮。内置目标共 238 个，233 个标题键，合计 3,951 个别名。上文的 192 项及构建耗时为扩展前样本，下表已更新。
- 指定的 `codex/gpt-6.2-sol` 已只读复审。按意见修正首次输入可能等待后台任务、失败后本次开窗不能重试的问题。后台任务未完成时保留查询，结果就绪后更新。自动重试限定为一次。
- 临时 ARM64 测试复用实际声明、导航、别名、匹配和选中逻辑，使用真实的 20 种语言数据并模拟宿主、配置、键盘选择与语言发布。检查 4,760 个本地化目标，其中 620 项为页面或子页。简中示例均首选命中，覆盖 GitHub、开源、代码、QQ 用户群、网站、建议、联系、社区、贡献者和打赏等。模拟延迟、连续显示、索引过期、插件修订和预建失败重试，合计 5,471 项检查通过。
- 扩展后的全量无窗口测试通过，含 12 个主页与反馈入口的定位断言。复审修正后再次构建完整 Debug | ARM64 解决方案通过，后台预建代码由上述独立测试验证。搜索和 i18n 脚本检查通过，已填写词表再次同步后哈希不变，程序内嵌词表与源文件逐字节一致。未启动真实窗口或外部网页，实际开屏流畅度与高亮观感待实机确认。

## 各语言别名覆盖

| 语言 | 有别名的标题数 | 别名数 | 栏目背景透明度查询样例 |
|---|---:|---:|---|
| de-DE | 66 | 129 | Transparenz der Symbolleiste |
| en-GB | 153 | 213 | toolbar transparency |
| en-US | 216 | 456 | toolbar opacity |
| es-ES | 66 | 125 | transparencia de la barra de herramientas |
| es-MX | 66 | 125 | barra de herramientas transparente |
| fr-FR | 66 | 130 | transparence de la barre d’outils |
| id-ID | 66 | 125 | transparansi bilah alat |
| it-IT | 66 | 122 | trasparenza della barra degli strumenti |
| ja-JP | 98 | 175 | メインバー背景の不透明度 |
| ko-KR | 98 | 172 | 주 도구 모음 배경 불투명도 |
| pl-PL | 66 | 123 | przezroczystość paska narzędzi |
| pt-BR | 66 | 128 | opacidade do fundo da barra principal |
| ro-RO | 66 | 120 | transparența barei de instrumente |
| ru-RU | 66 | 125 | прозрачность панели инструментов |
| tr-TR | 66 | 124 | araç çubuğu saydamlığı |
| uk-UA | 66 | 123 | прозорість панелі інструментів |
| vi-VN | 66 | 127 | độ trong suốt của thanh công cụ |
| zh-CN | 233 | 630 | 主栏透明度 |
| zh-HK | 184 | 295 | 主欄透明度 |
| zh-TW | 185 | 300 | 主欄透明度 |
| common | 59 | 84 | — |

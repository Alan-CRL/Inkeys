# Research: 声明式设置项的宿主现状与“快捷方式保障助手”现状

- **Query**: A. 设置窗口现有行控件、运行方式、配置系统、运行期文字、无界面测试；B. “快捷方式保障助手”现在做什么、在哪里、何时运行、与宿主的耦合、版本沿革、另外几项“假插件”的卡片画法
- **Scope**: internal（只读代码、规范、任务文档与 git 历史；未联网、未构建、未启动程序）
- **Date**: 2026-12-13
- **基线**: 分支 `feature/plugin`，HEAD `6625df30`。行号按该提交；路径相对仓库根。
- **标注**: 未特别说明的条目是直接读到的代码事实；“推断”表示由代码事实推出但没有直接证据；“未找到”表示检索后没有命中。

---

## 0. 先说两处与任务描述不一致的事实

1. **“快捷方式保障助手”现在不是设置“插件”页里的卡片。** 它的卡片与详情子页（`tabPlug3`）在 2026-11-03 的提交 `93607a5e` 里从插件页移除，两个开关搬到了“通用 > 快捷方式”子页（`Section::DesktopShortcuts`）。现在插件概览页只有三张内置卡片：PPT 演示助手、超级置顶、DDB（`Inkeys/Inkeys/UI/Setting/Setting.cpp:4870-4882`）。子页枚举里 `tabPlug2` 与 `tabSuperTop = 3` 之间留着编号 2 的空位（`Setting.cpp:3019-3026`）。
2. **现有“假插件”是三项，不是两项**：PPT 演示助手、超级置顶、DDB。

---

## A. 声明式设置项：宿主现状

### A1. 现有行控件清单

声明都在 `Inkeys/Inkeys/UI/Setting/Setting.Controls.h`（命名空间 `Inkeys::UI::Setting::Design`），实现都在 `Inkeys/Inkeys/UI/Setting/Setting.Controls.cpp`。所有文字参数都是 `const char*`（UTF-8），不是 i18n 键。

**整行控件（一次调用画完一行卡片）**

| 用途 | 签名（声明位置） | 实现 | 现有调用例子 |
| --- | --- | --- | --- |
| 页头 | `void PageHeader(const char* title, const char* description = nullptr)`（`Setting.Controls.h:58`） | `Setting.Controls.cpp:716` | `Setting.cpp:4863` |
| 页头 + 同行链接 | `bool PageHeaderWithLink(title, description, linkLabel)`（`:60`） | `:724` | `Setting.cpp:4828` |
| 分节标题 | `void SectionHeader(const char* title)`（`:61`） | `:742` | `Setting.Plugins.cpp:177`、`:271` |
| 说明文字（带蓝色 i 图标，自动换行） | `void InfoText(const char* text, ImFluentTextStyle style = ImFluentTextStyle_Caption)`（`:57`） | `:485` | `Setting.Plugins.cpp:209`、`:257` |
| 纯文字段落 | `void Text(const char* text, style, color)`（`:54`） | `:454` | `Setting.Controls.cpp:2081`（`Details` 内部） |
| 提示条（信息/警告，可带一个按钮） | `bool Notice(id, title, description, ImFluentInfoSeverity severity = Informational, const char* actionLabel = nullptr)`（`:234`），返回按钮是否被点 | `:2599` | `Setting.Plugins.cpp:181`、`Setting.cpp:4921` |
| 开关行 | `bool ToggleRow(id, title, description, glyph, bool& value, const char* note = nullptr, const InlineRowContent* inlineContent = nullptr, bool keepNoteAsInfo = false)`（`:148`） | `:2097` | `Setting.Plugins.cpp:192`、`Setting.cpp:4802` |
| 下拉行 | `bool ComboRow(id, title, description, glyph, int& value, const std::vector<std::string>& items, const char* note = nullptr, bool showNoteIcon = true, bool keepNoteAsInfo = false, int disabledItem = -1)`（`:178`） | `:2306` | `Setting.cpp:5032`、`Setting.Pages.cpp:1657` |
| 下拉行 + 左侧预览 | `bool ComboPreviewRow(..., const std::function<void(const LayoutRect&)>& preview, note)`（`:182`） | `:2320` | `Setting.Pages.cpp:771` |
| 滑块行（浮点） | `bool SliderRow(id, title, description, glyph, float& value, float minimum, float maximum, bool& active, const char* format = "%.2f", const char* note = nullptr)`（`:185`） | `:2340` | `Setting.cpp:5590` |
| 滑块行（整数） | `bool SliderIntRow(id, title, description, glyph, int& value, int minimum, int maximum, bool& active, const char* format = "%d", const char* note = nullptr)`（`:188`） | `:2359` | 产品代码里**没有调用点**；只有测试 `InkeysHeadlessTests/setting_design_tests.cpp:518` |
| 按钮行 | `bool ButtonRow(id, title, description, glyph, const char* label, bool accent = false, const char* note = nullptr)`（`:191`） | `:2378` | `Setting.Plugins.cpp:203`、`Setting.Pages.cpp:1899` |
| 多按钮行 | `int ButtonGroupRow(id, title, description, glyph, std::initializer_list<ButtonSpec> buttons, note)`（`:200`），返回被点按钮的序号；`ButtonSpec{ id, label, accent, disabled }`（`:193-199`） | `:2392` | `Setting.cpp:3483`、`:5700` |
| 导航行（整行可点，右侧箭头，可带 PNG 图标） | `bool NavigationRow(id, title, description, glyph, ImTextureID iconTexture = 0, ImU32 iconTint = IM_COL32_WHITE, const char* note = nullptr)`（`:202`） | `:2423` | `Setting.Plugins.cpp:222`、`Setting.cpp:4848` |
| 复选框组 | `void CheckboxGroup(id, title, glyph, std::initializer_list<CheckboxSpec>)`（`:142`） | `:2013` | `Setting.Pages.cpp:1685` |
| 可折叠详情 | `void Details(id, title, description)` / `Details(id, title, const std::function<void()>& content)`（`:144-145`） | `:2079`、`:2058` | — |
| 标签条 | `bool TabStrip(id, const std::vector<std::string>& labels, int& selected)`（`:205`） | `:2449` | `Setting.cpp:5276` |

**通用行（自己往右侧操作区里画控件）**

- `void SettingRow(id, title, description, glyph, float actionWidthDip, float actionHeightDip, const std::function<void(const LayoutRect&)>& action, ImU32 fill = Card, ImU32 border = Stroke, ImTextureID iconTexture = 0, ImU32 iconTint = IM_COL32_WHITE, bool keepDescriptionInline = false, const char* note = nullptr, bool showNoteIcon = true, const InlineRowContent* inlineContent = nullptr, bool keepNoteAsInfo = false)`（`Setting.Controls.h:74-79`，实现 `Setting.Controls.cpp:1072-1202`）。上表的各种行都是它的薄封装。
- 只读信息行的现成写法：`Setting.Plugins.cpp:145-149` 的 `InfoRow`（操作区宽高为 0、空回调）。
- 行内联区（父行下方再放一块内容）：`InlineRowContent{ height, render, visibilityId, visible }`（`Setting.Controls.h:67-73`）；现成的有 `InlineCombo`（`:152`）、`InlineCombos`（`:155`）、`InlineCheckboxes`（`:158`，例 `Setting.cpp:4009-4014`）、`InlineStack`（`:162`）、`InlinePreviewSelector`（`:177`）。
- 条件显隐：`ConditionalBlock`（`RetainText` 声明在 `Setting.Motion.h:94`），例 `Setting.cpp:4925-4930`、`Setting.Pages.cpp:1683`。

**裸控件（不带行卡片，要自己放进 `SettingRow` 的操作区或内联区）**

| 控件 | 签名 | 实现 | 产品里的用法 |
| --- | --- | --- | --- |
| 数字框 | `bool NumberBox(const char* label, double* value, double step = 1.0, double fastStep = 10.0, const char* format = "%.3f", ImGuiInputTextFlags flags = 0)`（`Setting.Controls.h:127`） | `Setting.Controls.cpp:1958`（转调 `ImFluent::NumberBox`） | **没有调用点** |
| 文本框 | `bool TextBox(const char* label, std::string& value, const char* hint = nullptr, ImGuiInputTextFlags flags = 0)` 与定长缓冲版本（`:129-132`） | `:1965`、`:1971` | 三处，都在自定义内联区里：`Setting.Pages.cpp:1762`（快捷方式自定义名称）、`:1851`（日志上限自定义值）、`:1940`（画布缓存容量） |
| 滑块 | `Slider` / `SliderInt`（`:123-126`） | `:1944`、`:1951` | 由滑块行使用 |
| 下拉框 | `ComboBox` 两个重载（`:119-122`） | `:1937`、`:1671` | 由下拉行使用；`Setting.Pages.cpp:1771` |
| 按钮类 | `Button`（`:91`）、`AccentButton`（`:94`）、`HyperlinkButton`（`:99`）、`CopyButton`（`:93`）、`IconButton`（`:101`） | `:1246` 起 | `Setting.cpp:4823`、`:4834`、`:5823` |
| 其他 | `Checkbox`、`RadioButton`、`ToggleSwitch`、`ToggleButton`（`:102-106`） | `:1368` 起 | — |

**目前没有现成整行控件的类型**

| 需求里的类型 | 现状 |
| --- | --- |
| 开关 | 有：`ToggleRow` |
| 下拉 | 有：`ComboRow` |
| 滑块 | 有：`SliderRow`（浮点） |
| 整数 | 有 `SliderIntRow`（滑块形态，产品里未使用过）；**没有“整数输入框行”**。产品里输入整数的两处都是页面私有的静态函数：`LogLimitRow`（`Setting.Pages.cpp:1823-1891`，预设下拉 + 自定义文本框，回车或失焦时校验 `1..maximum`）与 `CanvasCacheSizeLine`（`Setting.Pages.cpp:1916-1958`，`TextBox` + `std::from_chars` + 钳制） |
| 数字 | **没有“数字输入行”**。`NumberBox` 只是裸控件且无调用点 |
| 文本 | **没有“文本输入行”**。唯一的行内文本输入是快捷方式名称那一行，用 `SettingRow` + `InlineRowContent` 手写（`Setting.Pages.cpp:1737-1789`） |
| 按钮 | 有：`ButtonRow`、`ButtonGroupRow` |
| 分节标题 | 有：`SectionHeader` |
| 说明文字 | 有：`InfoText`；提示条有 `Notice` |

**行的“不可用”状态**：`ToggleRow` / `ComboRow` / `SliderRow` / `ButtonRow` 都没有 `disabled` 参数。现有做法是在行外包一层 `ImFluent::BeginDisabled(条件)` … `ImFluent::EndDisabled()`，例 `Setting.Pages.cpp:794-798`；多按钮行可逐个按钮用 `ButtonSpec::disabled`（`Setting.Controls.cpp:2410`）；下拉可禁用单个选项（`disabledItem`，`Setting.Controls.cpp:1895`）。

**行 ID 与图标**：行 ID 是 ImGui ID 字符串，同一窗口内必须唯一；行内状态（说明文字换行动画）按行 ID 存在窗口状态里（`Setting.Controls.cpp:1091-1117`）。循环里画同类行的现成写法是 `ImGui::PushID(序号)` 包住（`Setting.Pages.cpp:1714-1718`），或像 `Setting.Plugins.cpp:221` 那样把插件 ID 拼进行 ID。`glyph` 是图标字体的码位字符串（如 `"\ue7e8"`），传空串或 `nullptr` 则不留图标位（`Setting.Controls.cpp:1088-1089`）。

### A2. 设置页的运行方式

**协程与线程**

- 设置页是一个协程 `SettingSessionCoroutine RunSettingSession()`（`Setting.cpp:2663`），初始挂起（`Setting.cpp:1679`）。它由 `RenderSettingFrame(const FrameContext&)`（`Setting.cpp:6136`）恢复；该函数注册为共享渲染管线的 `Client::Settings` 客户端（`Setting.cpp:6450-6451`）。所以整个设置页运行在**共享渲染线程（UI3 调度线程）**上，不是独立线程。
- 首次恢复只做常驻资源预热，在 `Setting.cpp:2905` 挂起；之后每恢复一次画一帧：`while (!settingSessionShouldStop…)`（`Setting.cpp:2907`）里 `ImGui::NewFrame()`（`:2916`）→ 画整个窗口 → 帧末 `co_await suspend_always{}`（`:5976` 等）。恢复时持有 `settingImguiMutex`（`Setting.cpp:6367-6371`；该锁是递归锁，`Setting.cpp:122`）。
- **立即模式**：普通开关每帧从 `Inkeys::config` 现读，协程局部变量只保存跨帧的会话状态（注释在 `Setting.cpp:2737`）。典型写法见 `Setting.cpp:4801-4812`：读配置到局部变量 → 行控件返回“本帧被改了” → 写回 `Inkeys::config` 的原子字段 → 通知使用方 → `QueueConfigWrite()`。
- 协程里用宏把阻塞调用改道到队列：`#define ShellExecuteW QueueShellExecuteCompat` 等四个（`Setting.cpp:2666-2669`，在 `:6099` 取消）。**这些宏只在 `Setting.cpp` 这个翻译单元里生效**；`Setting.Plugins.cpp` 是另一个翻译单元，所以它改用回调参数 `queueWrite` / `shellOpen`（`Setting.Plugins.h:13-14`、`:26`），由 `Setting.cpp:4886-4887`、`:4905-4906` 传入 `QueueConfigWrite` 与包了 `QueueShellExecute` 的 lambda。
- 规范对渲染线程的限制：不读盘、不直接调用 `ShellExecute`（`.trellis/spec/native-desktop/plugin-host.md:109-111`）；不做桌面 I/O（`.trellis/spec/native-desktop/desktop-shortcuts.md:32`）。

**业务队列（FIFO worker）**

- `SettingBusinessQueue`（`Setting.cpp:1062-1457`）：一个 `jthread` worker（`:1075`）、一把锁、一个 `deque<SettingBusinessCommand>`。`Enqueue`（`:1102-1119`）要求节点完整拥有自己的数据（注释 `:1114`）。全局实例 `settingBusinessQueue`（`:1459`），在 `Setting::Initialize()` 里启动（`:6439`）。
- 命令种类是固定枚举 `SettingBusinessKind`（`Setting.cpp:1010-1037`，24 项）；负载是固定结构 `SettingBusinessCommand`（`:1039-1060`：`text`、`verb`、`parameters`、`directory`、`value`、`flag`、`secondaryFlag` 等）。执行在 `Execute`（`:1215-1447`）的一个 `switch` 里。
- `QueueConfigWrite()`（`Setting.cpp:1518-1522`）= 入队一条 `WriteConfig`；worker 执行时调用 `Inkeys::config.Write()`（`:1229-1231`），写出的是**执行时刻**的完整配置，不在入队时冻结。对外同义入口 `Inkeys::UI::Setting::RequestConfigWrite()`（`Setting.cpp:6425`，声明在 `Setting.cppm:20`）。
- `QueueShellExecute(target, verb, parameters, directory, showCommand)`（`Setting.cpp:1594-1605`）= 入队一条 `ShellExecute`；worker 上调用 `ShellExecuteW`（`:1232-1238`）。
- 退出时的行为：`Stop()`（`:1084-1100`）先请求停止再等 worker；停止后只有 `MustDrain` 列出的种类还会执行（`:1182-1189`：`WriteConfig`、DDB 三种、清安装器三种），`ShellExecute`、快捷方式、对话框类直接丢弃（`:1159`）。
- worker 做完一条命令后发布完成序号并请求设置页重画（`Setting.cpp:1170-1178`）。
- 设置窗口隐藏或离页时的补交：`SettingPendingEditsScope`（`Setting.cpp:130-135`）登记一个提交函数，`CommitSettingEditsBeforeSuspend`（`:140-143`、调用点 `:6168`）在释放呈现前调用它；现在登记的是 `commitGeneralSliders`（`Setting.cpp:2866-2879`），用来提交未回车的快捷方式自定义名称与拖动中的滑块。

**从设置页把“值变了 / 按钮被点了”通知到别的线程：现有的四种做法**

| 做法 | 例子 |
| --- | --- |
| 只改 `Inkeys::config` 的原子字段，使用方每次现读 | `Setting.cpp:4944-4945`（PPT 总开关，下次启动读） |
| 改配置后调用使用方提供的线程安全“发布”函数 | `Inkeys::UI::Ppt::NotifyConfigurationChanged(ConfigGroup)`（`Setting.cpp:1557`、`:3990`）；`ProductHost().SetHapticPreferences(...)`（`:4810`）；`Inkeys::UI::Bar::SetThemeMode(...)`（`:4114`）；`CrashHandler::SetFlag(...)`（`:4073`）；`topWindowNow = true`（`:4256`）；`SyncDraw3State()`（`:4078`，渲染中改走 `DeferDraw3SyncIfRendering`，`:6427-6433`） |
| 把耗时或阻塞的动作连同**冻结的参数**入业务队列 | 快捷方式创建/保障（`MakeDesktopShortcutCommand`，`Setting.cpp:1579-1592`；入队 `:2850-2865`）；DDB 配置（`:4995-5004`） |
| 改内存状态后发布不可变快照，读的一方只拷贝指针 | 插件宿主：`Host::SetPluginEnabled` 在 `hostMutex` 下改启用列表并 `PublishViewLocked()`（`Plugin.Host.cpp:435-453`）；`Host::Snapshot()`（`:396-400`）；重扫用一次性后台线程（`Host::RequestRescan`，`:402-424`） |

**通知到插件工作线程的现成途径：未找到。** 运行时对外只导出 `StartRuntime`、`NotifyReady`、`ShutdownRuntime`、`RuntimeSnapshot` 等（`Plugin.Runtime.cppm:72-77`）；工作线程的待办只有三种：`ItemKind { Callback, Stage, Shutdown }`（`Plugin.Runtime.cpp:239-245`），其中 `Callback` 只由插件自己经 `IInkeysTasks::Post` / `SetTimer` 放入。宿主一侧没有“向某个插件的队列投递一件事”的入口。`QueryService` 目前只认四个服务名（`Plugin.Runtime.cpp:861-872`）。

### A3. 配置系统

- 结构由编译期宏 `INKEYS_CONFIG_SCHEMA(GROUP, X, H)` 声明（`Inkeys/Inkeys/Other/Other.Config.cppm:516-894`），成员由宏展开成 `Config` 的字段（`:912-918`）。新增字段必须改 schema 并重新编译（维护说明 `:1026-1150`）。
- 支持的值类型（`Other.Config.cppm:1119-1126`）：`bool`、整数、浮点、`std::string`、`std::wstring`、`IdtAtomic<以上>`、`ConfigSequence<元素类型>`。**没有映射（键值表）类型，也没有“任意 JSON 值”类型。**
- 保存任意键值的现成途径：**没有正式途径**。相关的三点事实：
  - `ConfigSequence<std::string>` 可以存一串字符串，现有用法是 `PlugIn.ThirdParty.Enabled` 与 `AutoDisabled`（`Other.Config.cppm:889-893`）；`AutoDisabled` 每项自己编码成 `ID|原因编号|详情`（`plugin-host.md:54`）。
  - `Config::Write()` 在 `Config.AutoClean` 为假（默认，`Other.Config.cppm:518`）时以读到的原文档为底再覆盖 schema 值（`Other.Config.cpp:1176-1206`），所以 schema 之外的键会被原样保留；`AutoClean` 为真时被清掉。但 `Config` 没有读写未知键的公开接口（`loadedDocument` 是私有成员，`Other.Config.cppm:961`）。
  - 字符串字段跨线程必须走加锁访问器，不能直接读写成员（`configuration-i18n-and-assets.md:18`）。
- 规范原文（`.trellis/spec/native-desktop/configuration-i18n-and-assets.md`）：
  - `:9` ——“`Inkeys.Other.Config` …… **唯一**用户配置。所有新字段只能加入 `INKEYS_CONFIG_SCHEMA`”。
  - `:19` ——“**唯一保存入口**是 `Inkeys::config.Write()`：每次写出调用时最新的完整配置（持 `rwMutex`），后写者不会把别人的新值回退。设置页先改 `Inkeys::config` 再 `QueueConfigWrite()`，由 FIFO worker 在执行时调用 `Inkeys::config.Write()`……不得再在入队时复制 Config 快照稍后写盘。”
  - `:20` ——“不得再新建独立 JSON 配置文件或恢复 `SetListStruct` 式的全局结构。例外（2026-12-13，插件框架）：第三方插件自己目录（`Inkeys\Plugin\<插件ID>\`）里的文件归该插件所有，不受此限；宿主为插件保存的状态（总开关、启用列表、自动禁用记录）仍只进 `main.json` 的 `PlugIn.ThirdParty`，见 plugin-host.md。”
- 插件目录内的约定（`plugin-host.md:41`）：`Data\` 是用户数据，宿主保证它存在、更新时不碰；`.staged\` 是暂存更新，覆盖时跳过 `Data\`。SDK 规则要求插件自己的数据只写进 `Data\`（`Inkeys/additional/InkeysPluginSDK/AGENTS.md` 第 4 节）。
- 父任务的既定方向：设置值“由宿主存到该插件目录里的设置文件；改动后通知插件‘某个键变了’，插件再来读”（`.trellis/tasks/12-12-plugin-framework/design.md:138`）；本任务 PRD 写的是“值由宿主存到插件目录”（`.trellis/tasks/12-12-plugin-b-components/prd.md:23`）。
- 现有“宿主写、别人读”的独立 JSON 只有 DDB 的交换文件 `interaction_configuration.json`（`configuration-i18n-and-assets.md:13`），由 worker 写（`Setting.cpp:1436-1438`）。

### A4. 运行期文字能否直接显示

- **可行，且已有先例。** 行控件收的是 UTF-8 `const char*`，与 i18n 无关；`IA(key)` 只是 `I18n::getA(key)`（`Inkeys/IdtI18n.h:21`、`Inkeys/IdtI18n.cpp:154-160`），查不到键时返回空串。
- `Setting.Plugins.cpp` 的现成做法：
  - 名称：`DisplayName(item)` 直接用 `item.name`，开发加载时再拼上 i18n 的“开发加载”标签（`Setting.Plugins.cpp:139-142`），作为导航行标题（`:222`）与详情页页头（`:236`、`Setting.cpp:4904`）。
  - 说明：`item.description` 直接交给 `Design::InfoText(..., ImFluentTextStyle_Body)`（`Setting.Plugins.cpp:257`）。
  - 作者、版本、网址、能力、目录：拼进说明或只读信息行（`:216-220`、`:273-299`）；宽字符路径先 `Narrow` 成 UTF-8（`:42-50`、`:295`）。
- 这些文字在进入界面之前已经处理过：`Plugin.Host.cpp:147-161` 按界面语言取文案（`LocalizedTextFor(manifest, language)`）并按字节截断（`Clip`，`Plugin.Host.cpp:62-68`，落在 UTF-8 字符边界上，名称 96 字节、说明 600 字节、作者 96 字节、能力每项 96 字节且最多 32 项）；网址超过 300 字节不显示（`:153`），并且只有通过 `IsWebUrl` 才给“打开”按钮（`Setting.Plugins.cpp:152-162`、`:278-284`）。规范依据：`plugin-host.md:44`。
- 按语言提供多份文字的现成机制：清单的 `locales`（语言标记 → `{name, description}`，`Plugin.Manifest.cppm:48-52`、`:72`；解析 `Plugin.Manifest.cpp:285-295`），取用函数 `LocalizedTextFor`（`Plugin.Manifest.cppm:103-104`），缺该语言时回落到顶层 `name` / `description`。当前只覆盖名称与说明两项。清单的 `contributes` 现在只校验“是对象”，不解释内容（`Plugin.Manifest.cpp:281-283`；`plugin-host.md:152`）。
- 其他直接显示运行期文字的例子：PptCOM 版本串（`Setting.cpp:4866-4871`）、DDB 版本（`:4880`）、PPT 错误详情（`:4927-4929`）。
- 字形：设置窗口的字体由内嵌字库合并而成——当前语言的主字库，再合并其余几套（含日、韩的 Noto）作补缺（`Setting.cpp:2437-2463`），只排除了一个码位（`:2437`）。各内嵌字库具体覆盖哪些文字**本次未核对**。
- 语言热切换：设置页切语言是帧边界热切换（`Setting.cpp:6257-6275`）；i18n 文字每帧 `IA(...)` 现取所以自动更新。插件视图里的名称与说明是在 `PublishViewLocked()` 时按当时语言取好的（`Plugin.Host.cpp:133`、`:148`），要到下一次发布视图才换语言（进入插件页会触发重扫并重新发布，`Setting.Plugins.cpp:168-172`）。规范另有一句“外部插件内容和用户数据不改写”（`configuration-i18n-and-assets.md:471`）。

### A5. 无界面测试对“插件”页的断言

**测试工程里有哪些设置页源码**：`InkeysHeadlessTests/InkeysHeadlessTests.vcxproj:245-267` 编进了 `Setting.Controls.cpp`、`Setting.Shell.cpp`、`Setting.Pages.cpp`、`Setting.PointerInput.cpp`、`Setting.Scroll.cpp` 等；**没有** `Setting.cpp`，也**没有** `Setting.Plugins.cpp`。插件模块只编进了 `Manifest`、`Catalog`、`Guard` 三个纯逻辑模块（`:158-163`）；`Runtime` 与 `Host` 不在（规范 `plugin-host.md:23` 同此）。

因此：**插件页的行（三张内置卡片、“第三方插件”一节、详情子页）没有任何逐行断言。** 在 `Setting.Plugins.cpp` 的详情子页里新增行，不会打破现有用例。

与插件页沾边的断言只有这些：

| 位置 | 断言内容 | 什么改动会打破 |
| --- | --- | --- |
| `setting_design_tests.cpp:5004-5011` | 侧栏中部共 11 项、5 个带子页的组；`Components` 紧挨在 `Plugins` 之前 | 给“插件”页加侧栏子页、增删侧栏项、调整顺序 |
| `setting_design_tests.cpp:5012-5015` | 通用页有 3 个子页（基本、状态指示器、桌面快捷方式）等 | 删掉或增加通用页子页 |
| `setting_design_tests.cpp:5289-5293` | 点“性能”根项路由到独立页面（描述文字提到它位于绘制与插件之间） | 侧栏顺序变化 |
| `setting_design_tests.cpp:1353` | 主页入口 `home-plugins` 对应 `HomeAction::Plugins` | 改主页入口 ID |
| `setting_design_tests.cpp:8222` | 导航文案键列表含 `SettingsUI.PlugIn.N` | 改名或删除该键 |
| `setting_design_tests.cpp:8318-8374` | 各语言下 DDB 的开关标题/说明/注释与许可提示条的文字墨迹不超出行框（用 `ToggleRow` 与 `Notice` 在 360 与 620 DIP 宽度下实画） | 删除或改名这些 DDB 的 i18n 键 |
| `setting_design_tests.cpp:974-1000` | 越南语下 `PlugIn.SuperTop.Capability.SuperTop` 等文案的字形不被裁切 | 删除或改名该键 |
| `setting_design_tests.cpp:4197` | PPT 控件显示相关（键在 `PlugIn.PPTHelper.WidgetDisplay` 下，页面在“放映场景”） | 改这些键 |
| `setting_session_state_tests.cpp:39-68` | 页面切换状态机把 `{8, 3}`（插件页、子页 3）当作一条普通路由处理 | 改 `PageTransitionState` 的路由语义；只加新的子页编号不会打破 |
| `plugin_tests.cpp:57-64` | 插件 ID 规则：`Inkeys.` 开头（不分大小写）非法；`DesktopDrawpadBlocker` 不是合法 ID | 放宽 ID 规则 |
| `plugin_tests.cpp:211-226` | 扫描跳过目录名不是合法 ID 的子目录 | 改扫描规则 |

**行控件本身的断言**（改控件签名或行布局会打破，新增控件不会）：

- `setting_design_tests.cpp:504-530`：对 `ToggleRow`、`ComboRow`、`SliderRow`、`SliderIntRow`、`ButtonRow`、`ButtonGroupRow`、`NavigationRow` 七个封装逐个调用，断言带 `note` 时行更高；`InfoText("")` 不占布局、非空时占布局。
- `setting_design_tests.cpp:1501`、`:1511`、`:1791`、`:6771-6795`：`Notice`、`NavigationRow`、`ButtonRow` 的交互与条件显隐动画。

**与“快捷方式”子页有关的断言**（把这两个开关移走或改行 ID 会打破）：

- `setting_design_tests.cpp:4386-4387`、`:4442`：六个行 ID（`desktop-shortcut-create`、`desktop-shortcut-correct`、`desktop-shortcut-auto-create`、`whiteboard-shortcut-create`、`whiteboard-shortcut-correct`、`whiteboard-shortcut-auto-create`）必须且只在 `Section::DesktopShortcuts` 子页出现。
- `setting_design_tests.cpp:4409-4426`：空闲帧不得产生任何事件（含 `desktopCorrectChanged` 等十个快捷方式事件）。
- `setting_design_tests.cpp:4531-4718`：两个开关的键盘操作、名称下拉与自定义输入、非法名称与两类重名的就地提示、窄宽与 DPI 下输入框与下拉不重叠。
- `setting_design_tests.cpp:5307-5426`、`:5616-5617`、`:5689`：侧栏折叠、浮层等用例以 `Section::DesktopShortcuts` 作为“通用页的第三个子页”参与断言。
- `keyboard_shortcut_config_tests.cpp:106-179`（`RunDesktopShortcutConfigTests`）：`Application.Shortcut.*` 的默认值、四种开关组合的读写往返、非法预设回落、`ReadMini`、快照字符串独立、并发；其中 `:151-152` 断言旧键 `PlugIn.ShortcutAssistant.*` **不迁移**。
- 运行开关：`InkeysHeadlessTests.exe --desktop-shortcut-only`（`animation_tests.cpp:1828`、`:1915`）；插件逻辑 `--plugin-only`（`:1829`、`:1917`）。
- 产品自检：`Inkeys.exe --desktop-shortcut-test`（`Inkeys/IdtMain.cpp:2295-2305`，主体 `RunDesktopShortcutTest`，`:739-824`），直接调用全局对象 `shortcutAssistant` 的各个成员函数，在临时目录里用真实 ShellLink 验证；仅在 `INKEYS_ENABLE_UI3_PRESENTATION_HARNESS` 开启的构建里有主体。

**新增文案的门禁**：语言文件共 20 个（`Inkeys/src/i18n/`），改动后要跑 `Scripts/i18n.ps1 sync` 与 `check`（`plugin-host.md:148`）；键常量生成在 `Inkeys/IdtI18nKeys.g.h`，简中快照在 `Scripts/i18n.zh-CN.snapshot.jsonc`。

---

## B. “快捷方式保障助手”现状

### B1. 功能、文件、运行时机

**功能点**

| # | 功能 | 位置 |
| --- | --- | --- |
| 1 | 启动保障入口 `ShortcutAssistantClass::SetShortcut()`（无参）：取桌面目录 → 枚举桌面全部 `.lnk` → 取当前 exe 路径 → 取两类（应用程序、白板）的本地化预设名 → 读两类名称偏好并归一 → 两类名称相同则白板回落缺省名并记警告 → 归一结果与配置不同则写回并 `config.Write()` → 分别保障两类 → 发一次 `SHChangeNotify` | `Inkeys/IdtPlug-in.cpp:2111-2143` |
| 2 | “修正”（`correct`）：所选名称的文件存在但内容不符则重建；桌面上**同一类**的其他名称统一为所选名称（先保存新链接成功，再删旧链接） | `IdtPlug-in.cpp:2084-2104` |
| 3 | “补建”（`create`）：所选名称不存在或内容不符则创建；与“修正”开关互相独立 | `IdtPlug-in.cpp:2105-2106` |
| 4 | 分类：目标路径必须与本 exe 完整相同（不分大小写）；参数为空是“应用程序”；去首尾空白后恰为 `-Whiteboard`（不分大小写）是“白板”；其余一律“不是我们的” | `IdtPlug-in.cpp:2051-2062` |
| 5 | 内容比对 `MatchesShortcut`：白板要求参数精确为 `-Whiteboard`、图标路径为本 exe、图标索引为 `-IDI_ICON2`；应用程序要求参数为空且图标为缺省或本 exe 的 0 / `-IDI_ICON1` | `IdtPlug-in.cpp:2163-2174` |
| 6 | 读链接：`IShellLinkW` + `IPersistFile::Load`，取目标、参数（32768 字缓冲，贴近上限则拒绝分类）、图标 | `IdtPlug-in.cpp:2027-2049` |
| 7 | 写链接 `CreateShortcut`：`SetPath`、`SetArguments`、白板另设 `SetIconLocation(exe, -IDI_ICON2)`、`IPersistFile::Save` | `IdtPlug-in.cpp:2182-2195` |
| 8 | 带参数的保障入口 `SetShortcut(name, correct, create, desktopDirectory, kind, targetExePath)`：消费已冻结的请求，供设置页 worker 与自检使用 | `IdtPlug-in.cpp:2145-2155` |
| 9 | 设置页手动“创建桌面快捷方式”：只操作所选名称；已存在且内容相符则直接成功 | `Setting.cpp:1346-1362` |
| 10 | 设置页切换两个开关后的即时保障：`CorrectLnk` 被打开时立即保障一次；`CreateLnk` 改变且 `CorrectLnk` 为开时保障一次 | `Setting.cpp:4042-4053` |
| 11 | 名称预设、合法性校验、路径长度预算、重名判断（纯逻辑，只依赖 `Windows.h` 与标准库） | `Inkeys/Inkeys/Business/DesktopShortcut.h:1-105` |
| 12 | 取两类名称的本地化预设（并判断当前是否简中） | `IdtPlug-in.cpp:1994-2010` |
| 13 | 取桌面目录：`SHGetSpecialFolderPathW(CSIDL_DESKTOP)`（当前用户桌面） | `IdtPlug-in.cpp:2012-2016` |

只处理**桌面**上的 `.lnk`；开始菜单、任务栏固定项：**未找到**相关代码。没有后台周期检查。

**文件**

| 文件 | 内容 |
| --- | --- |
| `Inkeys/IdtPlug-in.h:67-86` | `CaptureDesktopShortcutNames`、`GetDesktopShortcutDirectory`、`ShortcutAssistantClass` 声明、全局 `shortcutAssistant` |
| `Inkeys/IdtPlug-in.cpp:1992-2195` | 实现（注释标题“快捷方式保障助手 插件”在 `:1992`） |
| `Inkeys/Inkeys/Business/DesktopShortcut.h` | 名称规则 |
| `Inkeys/Inkeys/Other/Other.Config.cppm:630-641`、`:937-940` | 配置字段与名称访问器 |
| `Inkeys/Inkeys/UI/Setting/Setting.Pages.cpp:1722-1802` | 子页界面 `RenderDesktopShortcuts` |
| `Inkeys/Inkeys/UI/Setting/Setting.Pages.h:303-318`、`:372-373`、`:390-395` | 草稿结构与事件 |
| `Inkeys/Inkeys/UI/Setting/Setting.cpp:1346-1362`、`:1561-1592`、`:2822-2865`、`:2921-2929`、`:4032-4059` | worker 执行、名称提交、命令冻结、每帧刷新草稿、事件接线 |
| `Inkeys/Inkeys/UI/Setting/Setting.Navigation.h:25`、`:51` | 子页 `Section::DesktopShortcuts` 与侧栏项 |
| `Inkeys/IdtMain.cpp:739-824`、`:2295-2305`、`:3881` | 自检与启动调用 |
| `.trellis/spec/native-desktop/desktop-shortcuts.md` | 合同（两个场景：应用程序 `:1-76`，白板扩展 `:78-120`） |

**运行时机与线程**

- 启动：`Inkeys/IdtMain.cpp:3881` `if (!isolatedStartupFailure) shortcutAssistant.SetShortcut();`，位于“插件初始化”块（`:3877-3888`）。它在 I18n 加载（`:3871`）之后、`StartDesktopDrawpadBlocker()`（`:3883`）与 `Inkeys::Plugin::Host::Initialize(...)`（`:3885`）之前；里程碑 `PluginsReady` 在 `:3886-3887`。此前已完成：日志启动（`:3570`）、`CoInitializeEx(COINIT_MULTITHREADED)`（`:3598`）、`config.ReadAll()`（`:3633`）。
- 线程：启动这一次在**主线程**（`wWinMain`）上同步执行，期间主线程做桌面目录枚举与 ShellLink 读写；必要时在主线程上直接 `Inkeys::config.Write()`（`IdtPlug-in.cpp:2133`）。设置页触发的在**设置业务 worker 线程**上执行，worker 自己 `CoInitializeEx`（`Setting.cpp:1350-1352`）。
- `isolatedStartupFailure`（内部的启动失败隔离子进程，`IdtMain.cpp:2374`）时不执行。
- 提权与外部进程：**都不依赖**。只用进程内 COM 的 `CLSID_ShellLink`、文件系统与 `SHChangeNotify`。SuperTop 三段式里每个走到这一步的进程都会执行一次（第一段成功时在更早处 `exit(0)`，走不到这里；`.trellis/tasks/12-12-plugin-framework/research/inkeys-current-state.md` 的“直接约束”第 9、10 条）。

### B2. 配置键、设置页开关与文案、资源

**配置键**（`main.json`，全部 `NoUpload`；`Other.Config.cppm:630-641`）

| 路径 | 类型 / 默认 |
| --- | --- |
| `Application.Shortcut.NamePreset` | `IdtAtomic<int>` / 0 |
| `Application.Shortcut.CustomName` | `std::wstring` / 空 |
| `Application.Shortcut.CorrectLnk` | `IdtAtomic<bool>` / true |
| `Application.Shortcut.CreateLnk` | `IdtAtomic<bool>` / false |
| `Application.WhiteboardShortcut.{NamePreset, CustomName, CorrectLnk, CreateLnk}` | 同上（预设取值范围 0..2） |

- 名称对（预设 + 自定义文本）只能经加锁访问器读写：`Get/SetShortcutNamePreference`、`Get/SetWhiteboardShortcutNamePreference`（`Other.Config.cppm:937-940`；规范 `desktop-shortcuts.md:33`）。
- **不在 `PlugIn` 组里。** Inkeys2 的旧键 `PlugIn.ShortcutAssistant.{CorrectLnk, CreateLnk}` 不读取、不迁移、不双写（`desktop-shortcuts.md:35`；测试 `keyboard_shortcut_config_tests.cpp:151-152`）。

**设置页**（“通用 > 快捷方式”，`Setting.Pages.cpp:1722-1802`）：按“应用程序”“白板”两节排列，每节三行——

| 行 ID | 控件 | 标题 / 说明的 i18n 键 |
| --- | --- | --- |
| `desktop-shortcut-create` / `whiteboard-shortcut-create` | `SettingRow` + “创建”按钮 + 内联区（名称下拉 `##desktop-shortcut-preset`，选“自定义”时左侧出现文本框 `##desktop-shortcut-custom`，非法时就地提示） | `SettingsUI.Regular.StartUp.Link.N` / `.E`；按钮 `Operate.Create` |
| `desktop-shortcut-correct` / `whiteboard-shortcut-correct` | `ToggleRow` | `SettingsUI.PlugIn.LnkHelper.Capability.FixLnk` / `FixLnkE` |
| `desktop-shortcut-auto-create` / `whiteboard-shortcut-auto-create` | `ToggleRow` | `SettingsUI.PlugIn.LnkHelper.Expansion.CreateLnk` / `CreateLnkE` |

**文案键**（简中原文在 `Inkeys/src/i18n/zh-CN.jsonc`）

| 键 | 简中原文 | 现在是否被代码引用 |
| --- | --- | --- |
| `SettingsUI.PlugIn.LnkHelper.N` | “快捷方式保障助手”（`:1508`） | **否**（全仓只有生成的键常量 `Inkeys/IdtI18nKeys.g.h:1511`） |
| `SettingsUI.PlugIn.LnkHelper.E` | “在程序启动时确保已经创建的智绘教Inkeys快捷方式是有效的。……”（`:1509`） | **否** |
| `SettingsUI.PlugIn.LnkHelper.Capability.N` | “基础能力”（`:1512`） | **否** |
| `SettingsUI.PlugIn.LnkHelper.Capability.FixLnk` / `FixLnkE` | “修正桌面快捷方式指向和名称” / “软件启动时将修正桌面已经存在的软件快捷方式。……”（`:1513-1514`） | 是（`Setting.Pages.cpp:1791-1792`） |
| `SettingsUI.PlugIn.LnkHelper.Expansion.N` | “拓展选项”（`:1518`） | **否** |
| `SettingsUI.PlugIn.LnkHelper.Expansion.CreateLnk` / `CreateLnkE` | “启动时创建桌面快捷方式” / “软件启动时，若桌面不存在软件的快捷方式，则创建一个。”（`:1519-1520`） | 是（`Setting.Pages.cpp:1794-1795`） |
| `SettingsUI.DesktopShortcut.*` | 子页名“快捷方式”、两节标题、名称标签、“自定义”、输入提示、两条错误提示、三个预设名（`:1625-1638`） | 是（`Setting.Navigation.h:51`、`Setting.Pages.cpp:1725-1779`、`IdtPlug-in.cpp:1998-1999`） |
| `SettingsUI.Regular.StartUp.Link.N` / `.E` | “创建桌面快捷方式” / “使用下方选定的名称创建桌面快捷方式。”（`:679-680`） | 是（`Setting.Pages.cpp:1783-1784`） |

**资源**

- 图标 `PluginFlag2.png`：`Inkeys/Inkeys.rc:85`（`PLUGINFLAG2 PNG "src\\PluginFlag2.png"`）。设置页仍把它加载到纹理槽 6（`Setting.cpp:2580`），且槽 6 仍在“必须加载成功”的列表里（`Setting.cpp:2590`），但**现在没有任何绘制点使用槽 6**——概览卡只传 5、10、8（`Setting.cpp:4872`、`:4876`、`:4881`）。旧卡片用的正是槽 6（`93607a5e^` 版本的 `Setting.cpp:3988-3991`；归档文档 `.trellis/tasks/archive/2026-10/09-06-setting-winui3-design-rebuild/research/plugin-png-icons-followup.md:9`）。
- 白板快捷方式的图标是 exe 资源 `IDI_ICON2`（`Inkeys/resource.h:108`，值 332；`Inkeys/Inkeys.rc:118` → `src\whiteboard.ico`）；应用程序图标 `IDI_ICON1`（`resource.h:13`，值 191）。

### B3. 与宿主其他部分的耦合；只用插件接口时缺什么

**现在用到的宿主内部函数与全局状态**

| 依赖 | 位置 | 用途 |
| --- | --- | --- |
| 全局 `Inkeys::config`：`Get/SetShortcutNamePreference`、`Get/SetWhiteboardShortcutNamePreference`、`Application.Shortcut.{CorrectLnk, CreateLnk}`、`Application.WhiteboardShortcut.{…}`、`Write()` | `IdtPlug-in.cpp:2120-2139` | 读开关与名称偏好；归一后**写回**并保存 |
| `I18n::capture(...)` 与键 `SettingsUI.DesktopShortcut.Preset*` | `IdtPlug-in.cpp:1994-2010` | 本地化的预设名（白板缺省名、“批注”“批注工具”），并由语言 ID 判断是否简中（决定品牌名是否可用） |
| `GetCurrentExePath()`（`Inkeys/IdtOther.h:5`） | `IdtPlug-in.cpp:2118`、`:2152`；`Setting.cpp:1587` | 链接目标 |
| `Inkeys::Log::Warn(Module::Plugin, …)` | `IdtPlug-in.cpp:2129`、`:2140` | 名称冲突的两条警告 |
| 资源号 `IDI_ICON1`、`IDI_ICON2` | `IdtPlug-in.cpp:2170`、`:2173`、`:2189` | 图标索引的写入与比对 |
| 调用线程已初始化 COM | 主线程 `IdtMain.cpp:3598`；worker `Setting.cpp:1350` | `CoCreateInstance(CLSID_ShellLink)` |
| `Inkeys::Business::DesktopShortcut`（头文件，纯逻辑） | `IdtPlug-in.h:67` | 名称规则 |
| 命令行约定 `-Whiteboard` | `IdtPlug-in.cpp:2060`、`:2169`、`:2188` | 白板快捷方式的内容合同；宿主的命令行解析与单实例转发按这个参数工作（`inkeys-current-state.md` C 节第 5、6 步） |
| 设置页一侧：`SettingBusinessKind::CreateShortcut / EnsureShortcut`、`MakeDesktopShortcutCommand`、草稿与事件、离页/隐藏补交、`Section::DesktopShortcuts` 侧栏子页 | `Setting.cpp:1030-1031`、`:1346-1362`、`:1561-1592`、`:2822-2879`、`:4032-4059`；`Setting.Pages.cpp:1722-1802`；`Setting.Navigation.h:51` | 设置界面与即时保障 |
| 自检直接调用全局对象 `shortcutAssistant` | `IdtMain.cpp:739-824` | `--desktop-shortcut-test` |

**插件接口现有的四项服务**（`Inkeys/additional/InkeysPluginSDK/include/inkeys/plugin/abi.h`）：日志 `IInkeysLog::Write`（`:138-143`）；路径 `IInkeysPaths::GetPluginDirectory / GetDataDirectory`（`:146-154`）；任务与定时器 `IInkeysTasks::Post / SetTimer / CancelTimer`（`:157-170`）；宿主信息 `IInkeysHostInfo::GetHostVersion / GetHostVersionString / GetArchitecture / GetSystemVersion / GetLanguage`（`:173-192`）。生命周期：`OnStage(INKEYS_STAGE_STARTUP | INKEYS_STAGE_READY)` 与 `OnShutdown`（`:50-53`、`:122-131`）。

**对照：只通过这些接口实现时缺的能力**

| 现功能需要的东西 | 接口现状 |
| --- | --- |
| 启动时被调用一次 | 有：`INKEYS_STAGE_STARTUP`（“日志、配置、多语言已就绪；窗口与画布尚未创建”，`abi.h:52`），接入点就是现在的“插件初始化”块（`plugin-host.md:64`）。区别：回调在插件专属工作线程上执行（`plugin-host.md:68`），宿主最多等 5 秒（`:69`），不在主线程上 |
| 写日志 | 有 |
| 读两个开关与名称偏好（现在存在 `Application.Shortcut.*`） | **缺**：没有读取宿主配置的服务，也没有插件设置项的存取服务（B2 声明式设置项尚未实现，`plugin-host.md:9`、`:155`） |
| 把归一后的名称偏好写回并保存 | **缺** |
| 设置项变化时得到通知（开关被打开后立即保障一次） | **缺**：没有“设置变更”回调，宿主也没有向插件队列投递事件的入口（见 A2 末尾） |
| 设置页上的“创建”按钮被点时回调 | **缺** |
| 本地化的预设名称 | 部分：只有 `GetLanguage`（语言标记）。预设名文案在宿主的 i18n 资源里（20 个语言），接口取不到；清单 `locales` 目前只承载插件自己的名称与说明 |
| 当前 exe 的完整路径 | 接口**没有**这一项（`IInkeysHostInfo` 无此方法）。进程内可用 Win32 自行取得 |
| 白板图标的资源号（332）与应用图标资源号（191） | 接口**没有**；现在是宿主 `resource.h` 里的编译期常量 |
| 调用线程的 COM 初始化 | 接口未约定。运行时的插件工作线程不调用 `CoInitializeEx`（`Inkeys/Inkeys/Plugin/` 下检索无命中；线程入口 `Plugin.Runtime.cpp:622-638`）。**推断**：主线程已建立 MTA，工作线程处于隐式 MTA |
| 设置界面：名称下拉与自定义文本框联动、就地校验提示、校验不过时禁用“创建”按钮、两类名称互斥 | 这一行不是“开关 / 下拉 / 滑块 / 整数 / 数字 / 文本 / 按钮”中的任何单一类型（`Setting.Pages.cpp:1737-1789`） |
| 在“启用第三方插件”总开关关闭时也运行 | **缺**：`Host::Initialize` 在总开关关闭时直接返回，不扫描不加载（`Plugin.Host.cpp:285-302`）；只加载 `PlugIn.ThirdParty.Enabled` 里列出的 ID（`:328`）；安全模式或无归因的崩溃重启时整体不加载（`:303-309`）。现功能默认开启（`CorrectLnk` 默认 true）且不受这些条件影响 |
| “内置”身份 | 未实现：插件 ID 不得以 `Inkeys.` 开头（`plugin-host.md:39`；`Plugin.Manifest.cpp:119`；测试 `plugin_tests.cpp:60`）；没有把内嵌资源释放成标准插件目录的代码（方向已定但未做，`design.md:195`）；清单 `entry.type` 的 `none` 只预留（`Plugin.Manifest.cpp:226`；`plugin-host.md:152`） |
| 出错后的处理 | 现功能出错只是返回 false。作为插件则受故障守卫约束：回调里出错会被隔离并自动禁用、从启用列表移除（`plugin-host.md:78-81`、`:57`） |

### B4. 版本沿革（git 历史与文档）

| 时间 | 提交 | 事实 |
| --- | --- | --- |
| 2024-01-27 | `fe656ffb`（“智绘教20240127a”） | 提交说明里有“当桌面快捷方式已经创建时，则不刷新桌面” |
| 2025-02-06 | `be171c4b` | `ShortcutAssistantClass` 首次出现在 `智绘教/IdtPlug-in.cpp`（`git log -S"ShortcutAssistantClass"` 的最早命中） |
| 2025-02-25 | `61a7faf0` | 版本串 `20250223a` 首次出现在设置代码里 |
| 2025-07-19 | `ff1af8ba` | i18n 键 `LnkHelper` 与文案“快捷方式保障助手”加入 `zh-CN.jsonc` |
| 2026-02-06 | `4663b727`、`dcb1edb9` | “PPT演示助手”改名“PPT演示助手 3 Lite”；DDB 名称改为“同类软件悬浮窗拦截助手 3 Lite”。同期**没有**给快捷方式保障助手加后缀 |
| 2026-11-03 | `93607a5e`（“add general shortcuts page with inline name selector”） | 插件页的卡片 `shortcut-helper`（名称 `LnkHelper.N`、版本串 `"20250223a"`、图标槽 6、子页 `tabPlug3`）与其详情子页被移除；开关搬到“通用 > 快捷方式”；配置从旧 `setlist.shortcutAssistant.{correctLnk, createLnk}` 换成 `Application.Shortcut.*`；新增名称预设。移除前的代码见 `git show 93607a5e^:Inkeys/Inkeys/UI/Setting/Setting.cpp` 的 `:3988-3991`（卡片）与 `:4024-4049`（详情子页：“基础能力 / 修正”“拓展选项 / 创建”两节，回调里直接同步调用 `shortcutAssistant.SetShortcut()`） |
| 2026-11-04 | `40ba6efe` | 增加白板快捷方式一类与 `-Whiteboard` 激活 |

- **“快捷方式保障助手 2”“快捷方式保障助手 3”“快捷方式保障助手 3 Lite”**：`git log --all -S` 对“快捷方式保障助手 3”“快捷方式保障助手3”“快捷方式保障助手 2”“保障助手2”四个字符串均无命中；`git log --all -i --grep` 对“快捷方式保障”“ShortcutAssistant”“LnkHelper”“保障助手”等无命中；工作区全文检索也无命中。**未找到。**
- 现有的“3 Lite”命名只用在另外两项上：`SettingsUI.PlugIn.PPTHelper.N` = “PPT演示助手 3 Lite”（`zh-CN.jsonc:1379`），`SettingsUI.PlugIn.DesktopDrawpadBlocker.N` = “同类软件悬浮窗拦截助手 3 Lite”（`zh-CN.jsonc:1465`）；20 个语言文件的这两个键都带“3 Lite”后缀（各语言文件的 `:1379`、`:1465`）。超级置顶的名称不带后缀。
- 这项功能出现过的版本标识只有日期串 `20250223a`（见上表）；现在的代码里已经没有这个串。
- 归档文档里对它的称呼：“LnkHelper”（`.trellis/tasks/archive/2026-10/09-06-setting-winui3-design-rebuild/research/full-page-binding-audit.md:116` 记录了当时的卡片“shortcut-helper | LnkHelper.N；20250223a | tabPlug3”）；“ShortcutAssistant”（代码类名与旧配置键）。
- 父任务对它的定位：“最简单，适合做第一个内置插件”（`.trellis/tasks/12-12-plugin-framework/design.md:209`）；“只在启动与设置变更时被调用”（`design.md:104`）；内置功能改成的插件应当是原生 C++ 插件（`design.md:75`）；五项内置功能现在不迁移、将来各开任务（`.trellis/tasks/12-12-plugin-framework/prd.md:32`、`:79`）。

### B5. 现有三项“假插件”在插件页的画法

**概览页**（`Setting.cpp:4861-4893`）

- 页头 `Design::PageHeader(IA(I18nKey.SettingsUI.PlugIn.N))` + `PageContentStart()`（`:4863-4864`）。
- 三张卡片都经同一个局部 lambda `renderPluginOverviewCard(id, title, status, description, iconIndex, target, note)`（`:4839-4851`）画出：说明文字 = 状态串 + 换行 + 介绍；调用 `Design::NavigationRow(id, title, 说明, nullptr, TextureSettingSign[iconIndex], IM_COL32_WHITE, note)`；被点时把 `settingPlugInTab` 设为目标子页。

| 卡片 | 行 ID | 标题键 | 状态串（说明第一行） | 介绍键 | 图标槽（资源） | 目标子页 | 注释键 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| PPT 演示助手 | `ppt-helper` | `PlugIn.PPTHelper.N` | PptCOM 版本串；以 `Error: ` 开头时换成 `PPTHelper.VersionError`（`:4866-4869`） | `PPTHelper.E` | 5（`PluginFlag1`） | `tabPlug2` | `PPTHelper.SupportNote` |
| 超级置顶 | `super-top` | `PlugIn.SuperTop.N` | 写死的 `"20260202a"`（`:4875`） | `SuperTop.E` | 10（`PluginFlag4`） | `tabSuperTop` | `SuperTop.SupportNote` |
| DDB | `ddb` | `PlugIn.DesktopDrawpadBlocker.N` | `ddbInteractionSetList.DdbEdition`（`:4880`） | `DesktopDrawpadBlocker.E` | 8（`PluginFlag3`） | `tabPlugDDB` | 无 |

- 图标是 30×30 的 PNG 资源，登记在纹理配方表里（`Setting.cpp:2579-2582`），槽 5、6、8、10 都在必须加载成功的列表里（`:2590`）。
- 三张卡片之后紧接“第三方插件”一节：`Plugins::DrawOverview(QueueConfigWrite, pluginShellOpen)`（`:4884-4891`），返回被点开的插件 ID，随后切到 `tabThirdParty`。规范要求这一节画在三张内置卡片之后、现有卡片不动（`plugin-host.md:107`）。

**第三方插件列表行的画法（对照）**（`Setting.Plugins.cpp:213-224`）：同样用 `Design::NavigationRow`，但图标是字体码位 `"\ue74c"` 而不是 PNG；说明两行——“版本 x.y.z · 作者”与“状态: 原因”；行 ID 是 `##third-party-<插件ID>`（开发加载为 `##third-party-dev-<插件ID>`）；没有 `note`。

**详情子页**

- 共用的页头 lambda `renderPluginHeader(title, subtitle, sourceUrl, inlineLinkLabel)`（`Setting.cpp:4820-4838`）：返回按钮 `Design::IconButton("##plugin-back", "\ue72b")` 回到 `tabPlug1`；然后 `PageHeader(title, subtitle)`（副标题位置放版本串）或 `PageHeaderWithLink`；可选的 GitHub 超链接；`PageContentStart()`。
- PPT（`tabPlug2`，`:4910-4948`）：页头带“详细介绍”同行链接 → 权限提示 `Notice`（带“解决”按钮）→ 版本异常与管理员告警（`ConditionalBlock` + `Notice`）→ `SectionHeader` → 一个总开关 `ToggleRow`（`note` 为“更改将在下次启动时生效。”，键 `SettingsUI.Design.NextStartupRequired`，`zh-CN.jsonc:397`）。
- 超级置顶（`tabSuperTop`，`:4950-4973`）：页头 → 警告 `Notice` → `SectionHeader` → 一个开关（说明文字随 `hasSuperTop` 二选一）。
- DDB（`tabPlugDDB`，`:4975-5111`）：页头带 GitHub 链接 → 许可警告 `Notice` → “使用插件”节的启用开关（入队 `ConfigureDdb`）→ “常规选项”节的管理员开关（入队 `RestartDdb`）与拦截间隔 `ComboRow` → “精确控制”节的 17 个 `ToggleRow`（用一张 `{id, 标题键, 说明键, 配置指针, 注释键}` 的表循环画出，`:5049-5104`；表里存的是稳定的键而不是临时译文指针，注释 `:5057`）。
- 第三方（`tabThirdParty`，`:4895-4908`）：`GetDetailHeader` 找不到插件时回到概览；否则用同一个 `renderPluginHeader(名称, 版本)`，正文由 `Plugins::DrawDetail`（`Setting.Plugins.cpp:241-300`）画：需要注意的状态 `Notice` → 说明 `InfoText` → 启用开关（开发加载的不显示）→ “插件信息”节的若干只读信息行与两个按钮行。

**子页路由**：`settingPlugInTabEnum { tabPlug1, tabPlug2, tabSuperTop = 3, tabPlugDDB, tabThirdParty }`（`Setting.cpp:3019-3026`）；子页编号参与页面切换路由键（`:3029-3033`、`:3236`）；第三方详情共用一个编号，具体插件由协程局部变量 `settingThirdPartyPlugin` 指定（`:2801-2802`；规范 `plugin-host.md:113`）。离开插件页再回来时子页复位到概览（`Setting.cpp:5932`）。

---

## 实现时要注意的风险

只列由上述事实直接推出的风险，不含做法建议。

1. **渲染线程上不能读写插件的设置文件。** 设置页跑在共享渲染线程，规范禁止在这里读盘（`plugin-host.md:109`）；现有“写盘”只有 `QueueConfigWrite()` 这一条写 `main.json` 的路，业务队列的命令种类与负载是固定的枚举和结构（`Setting.cpp:1010-1060`）。
2. **退出时的排空名单是写死的。** 新的命令种类如果不在 `MustDrain` 里（`Setting.cpp:1182-1189`），设置窗口关闭后紧接着退出时会被丢弃，最后一次改动可能不落盘。
3. **`Setting.Plugins.cpp` 用不到 `Setting.cpp` 里的宏和静态函数**（不同翻译单元），新能力要像 `queueWrite` / `shellOpen` 那样经参数传入（`Setting.Plugins.h:13-14`）。
4. **宿主到插件线程没有投递通道**（A2 末尾）。“值变了”“按钮被点了”目前无处可送；而宿主不得在自己的线程上调用插件代码（`plugin-host.md:68`），也不得持宿主锁调用插件代码（`:32`）。
5. **插件给的文字是不可信输入**（`plugin-host.md:44`）：现有截断只覆盖清单的名称、说明、作者、能力（`Plugin.Host.cpp:149-161`）；设置项的标题、说明、下拉选项、文本值、数值范围都是新的输入面。行 ID 由插件给的键拼成时，要注意 ImGui ID 里 `##` / `###` 的含义与同页唯一性。
6. **立即模式下文本与滑块的提交时机。** 文本框要在回车或失焦时才算提交（`Setting.Pages.cpp:1762-1764`、`:1851-1853`）；窗口隐藏后可能没有下一帧，现有补交钩子只登记了一个函数（`Setting.cpp:129-135`、`:2879`）。滑块拖动期间每帧都“变了”，现有约定是松手才写盘（`Setting.cpp:5587-5606`）。
7. **插件被停用、出错或已退出时详情页仍可打开。** 列表数据来自扫描结果而不是运行中的实例（`Plugin.Host.cpp:192-193`）；设置项的声明来源（清单还是运行期注册）决定了未加载的插件是否还有设置项可画。运行期“改某项的可用状态与说明文字”需要一份可被渲染线程无锁读取的快照（现有模式见 `Host::Snapshot()`，`Plugin.Host.cpp:396-400`）。
8. **语言切换。** 设置页是帧边界热切换；插件视图里的文字在发布视图时取定（`Plugin.Host.cpp:133-148`），按语言提供的设置项文字何时重取需要定义。
9. **把快捷方式保障做成插件时，现有行为会受启用条件影响。** 现在它默认开启、每次启动都执行；第三方插件的加载要过总开关、启用列表、安全模式、崩溃后跳过这几道门（`Plugin.Host.cpp:285-309`、`:328`），并且出错会被自动禁用。“内置插件”这一类在代码里还不存在。
10. **插件 ID 不能以 `Inkeys.` 开头**（规则、实现、测试三处一致，见 B3），内置插件的 ID 命名受此约束。
11. **配置键的归属。** 现在的值在 `Application.Shortcut.*` 与 `Application.WhiteboardShortcut.*`，由 `Config` 的加锁访问器保护；规范写明不迁移 Inkeys2 的旧键（`desktop-shortcuts.md:35`）。若值改存到插件目录，已有用户的开关与名称偏好如何延续是一个需要裁定的点；`keyboard_shortcut_config_tests.cpp:106-179` 的整组用例绑定在现有键上。
12. **设置界面超出声明式类型。** “创建”那一行是下拉 + 文本框联动 + 就地校验 + 按钮禁用 + 两类互斥（`Setting.Pages.cpp:1727-1797`），需求列出的九种类型都表达不了；`setting_design_tests.cpp:4531-4718` 有大量针对它的断言。
13. **侧栏结构与测试耦合。** “通用”页现有 3 个子页被 `setting_design_tests.cpp:5012` 写死，`Section::DesktopShortcuts` 在几十条导航用例里被用作“第三个子页”（`:5307-5426`、`:5616`、`:5689`）；移走该子页会成片打破。
14. **线程与时限的变化。** 现在启动保障在主线程同步跑完才继续；作为插件则在工作线程上跑，宿主最多等 5 秒，超时只记日志继续启动（`plugin-host.md:69-70`）。桌面目录在慢速磁盘或网络重定向时的耗时**未测量**。工作线程的 COM 初始化状态接口未约定（B3）。
15. **白板快捷方式的内容合同在宿主一侧**：参数 `-Whiteboard`、图标资源号 332 与宿主的命令行解析、资源编号绑定；资源号变化时旧链接会被判为“内容不符”而重建（`IdtPlug-in.cpp:2168-2170`）。
16. **产品自检直接依赖全局对象**：`--desktop-shortcut-test`（`IdtMain.cpp:739-824`）调用 `shortcutAssistant` 的成员函数；规范把它列为必测项（`desktop-shortcuts.md:62`、`:115`）。
17. **名称“快捷方式保障助手 3 Lite”是新名称**：仓库历史里没有出现过；现有键 `LnkHelper.N` 的文案是不带后缀的“快捷方式保障助手”，且 `LnkHelper.N` / `.E` / `Capability.N` / `Expansion.N` 四个键目前无人引用。改文案要同步 20 个语言文件与快照。图标 `PluginFlag2`（纹理槽 6）仍在加载但无绘制点。

---

## Caveats / Not Found

- 本次没有构建或运行程序；所有“运行时行为”都出自读代码。
- 内嵌字库对各种文字的覆盖范围未核对（A4）。
- 插件工作线程处于隐式 MTA 是推断，未实测（B3）。
- `git log -S` 的全历史检索只对列出的字符串做了；`20250223a` 之前是否用过别的版本串没有逐一追查。
- 开始菜单、任务栏固定项相关的快捷方式代码：未找到。
- 同目录下另有一份 `pr-278-review.md`，不是本次调查产出，未读取、未改动。

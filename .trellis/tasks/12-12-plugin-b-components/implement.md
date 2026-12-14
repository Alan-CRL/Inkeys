# 组件类插件实施计划

## 开工前置条件

- 用户批准本目录 `prd.md`、`design.md` 与本计划（`design.md` 第 9 节的事项已于 2026-12-13 裁定）。
- 批准后执行 `task.py start`；在此之前除 B0 外不改产品代码。

## 分工

- Claude 实现；Codex 只做独立复审，放在最后，与骨架一起复审（用户 2026-12-13）。
- 子代理不并行改同一批文件。

## 通用规则

- 最小改动；新增与改动的 `.cpp/.cppm/.h` 为 UTF-8 带 BOM、CRLF。
- 构建：`InkeysRepo.sln`、`Debug | ARM64`、ARM64 原生 MSBuild，超时不少于 5 分钟，看退出码。
- 测试只跑与改动相关的最小集合，全量无界面测试在最后跑一次；不开窗口的自检优先，开窗口的自检先问用户时间。
- 诊断信息写日志，不建控制台。
- 全部步骤做完并实机通过后统一提交（B0 除外，它是用户指定的单独提交）。

## 分阶段执行（用户 2026-12-13 批准）

总体按顺序做，每个阶段结束交用户实机。用户已批准开工阶段 1、2；阶段 3 以后等实机结果再继续。

| 阶段 | 对应步骤 | 内容 |
|---|---|---|
| 1 主栏组件 | B1、B2、B4、B6 | 接口 0.2.0（三组接口一次写全，策略服务到阶段 4 才接通）；宿主向插件投递事件与停止通知；插件组件目录；四个主栏实例同步；SVG 与 PNG 图标；组件库“插件”分类；作者字段改数组 |
| 2 声明式设置项 | B5 | 声明解析与取值存储；三种新输入行；详情页按声明绘制；变更与按钮项通知 |
| 3 IslandCaller | B7 | 插件仓库与插件；删除宿主内置组件；清理旧 ID |
| 4 策略开关 | B3 | 策略中心；主栏按钮禁用；“进入批注”的拦截与外观 |
| 5 收尾 | B8、B9 | 文档与规范；全量测试；只读检查；Codex 独立复审 |
| 6–8 | 第 3 步任务 | .NET 10 加载；C# SDK；SecRandom 闪抽插件 |

阶段 1 内部分两段实现：1a（接口封装、运行时、组件目录、`inkeys.bar` 服务、作者字段、Hello 示例，不动主栏界面代码）；1b（主栏实例同步、图标、状态、组件库）。

### 2026-12-13 夜调整：Part A 挂机连续执行

用户把剩余工作分为 Part A（本任务）与 Part B（第 3 步任务），批准后挂机连续完成。对上表的修改：

| 顺序 | 步骤 | 内容 |
|---|---|---|
| A1 | B10、B11 | IslandCaller 改为内置插件（`design.md` 第 12 节）；插件详情页改版与多语言规则统一（第 13 节） |
| A2 | B3 | 阶段 4 策略开关（不作用于白板，已裁定） |
| A3 | B8、B9、B12 | 阶段 5：文档迁到网站（第 14 节）与宿主规范；全量测试；`trellis-check`；Codex 复审 |
| → | 第 3 步任务 | Part B，见 `12-12-plugin-c-dotnet-sdk` |

挂机期间的规则：
- 不再每个阶段停下等实机；实机统一留到用户回来，手工验收清单照常维护。
- 开窗口的自检已对我放开（用户 2026-12-13 夜），可能被锁屏遮挡：抓图前先检查前台窗口，被遮挡就记下来、改用离屏自检，不反复重试。
- 不提交（签名需要用户在场）；所有仓库的改动留在工作区，用户回来后再按其指示提交。
- 子代理顺序执行，不并行改同一棵构建树。
- 能自己定的按 `design.md` 的默认取法做并记录；只有会推翻已裁定事项的问题才留给用户，并且先把不依赖它的部分做完。

## 步骤

- [x] **B0 PR 278 合入 dev 并挑拣到当前分支**（用户 2026-12-13 指定，先于规划批准执行）
  - PR 以合并提交方式合入 dev（合并提交 `0b1c3166`）。
  - `git cherry-pick 8851ee96`；冲突 5 个文件，另清理当前分支上 PR 未覆盖的 IslandCaller 1 引用。结果见“实施记录”。
- [ ] **B1 运行时补充**：`Runtime::PostEvent`、插件停止通知；无界面测试不涉及（运行时不在无界面工程里），用 `--plugin-host-test` 验。
- [ ] **B2 接口与 SDK 封装**：`abi.h` 升 0.2.0 并加三组接口；`plugin.hpp` 封装；宿主 `CheckAbi` 的版本常量随之更新；示例与模板重新生成。
- [x] **B3 策略中心与拦截**（2026-12-13 夜完成，未实机）
  - `Inkeys.Plugin.Policy`（纯逻辑）与无界面测试。
  - `inkeys.policy` 服务。
  - 主栏按钮：点击分发两处加清空入口、状态叠加。
  - 进入批注：状态层写入点的共用锁内函数（只拦“变成另一个批注工具”）、工作区恢复放行、PPT 自动接管前置检查、快捷键调用点、穿透与定格按钮的恢复、工具按钮外观。不做强制退出。
  - 原因只记录，不做界面提示。
- [ ] **B4 主栏组件**
  - `Inkeys.Plugin.BarCatalog`（纯逻辑）与无界面测试。
  - `BarButtonSetClass` 补注销与请求重载；四个实例的同步；状态入口；文字同步。
  - 图标从目录里的 SVG 文本或 PNG 数据加载（PNG 按原样、带透明通道）。
  - `inkeys.bar` 服务与点击投递。
  - 设置页组件库追加“插件”分类。
- [ ] **B5 声明式设置项**
  - 声明解析、取值存储（纯逻辑）与无界面测试；清单 `settings` 字段。
  - 三种新输入行；详情子页按声明绘制。
  - `inkeys.settings` 服务与事件投递。
- [ ] **B6 清单作者字段**：`author` 改为数组 `authors`（名字加选填邮箱）；解析、设置页显示、Schema、文档、Hello 与模板的清单、无界面测试。
- [x] **B7 IslandCaller**（2026-12-13 完成，待实机）
  - 新建 `D:\Project\Inkeys\PlugIn\IslandCaller`（需用户同意 `git init`），复制 `NamedPipe.h` 并注明来源，写插件并生成三种架构。
  - 宿主侧按 `design.md` 第 7 节删除内置组件，清理旧 ID，更新测试与规范，i18n 20 个语言同步并跑 `i18n.ps1 check`。
- [ ] **B8 示例、文档、规范**：Hello 扩充；新增界面文字的 20 个语言；`plugin-host.md` 等宿主规范更新。SDK 文档改为写到网站（`design.md` 第 14 节）：`docs/plugin/` 集合（简中），SDK 仓库删 `docs/` 与长篇 `AGENTS.md`、精简 `README.md`，模板里放指向网站的短说明；`pnpm docs:build` 通过。
- [ ] **B9 收尾**
  - `Debug | ARM64` 构建；无界面测试全量一次；`design.md` 第 10 节列出的产品自检。
  - `trellis-check` 只读检查，逐条核对后修正。
  - 把 Hello 复制到 `Build\ARM64\Debug\Inkeys\Plugin\`，删掉那里的第三方版 `hickorytrail.islandcaller`（已内置）。
  - 实机与提交留到用户回来。
- [x] **B10 IslandCaller 改为内置**（`design.md` 第 12 节；2026-12-13 夜完成，未实机）
  - 源码与三个文本文件移入 `Inkeys/Inkeys/Plugin/Builtin/IslandCaller/`，`NamedPipe.h` 由 `Helper/` 移入同一插件目录（用户追加）；`RCDATA` 资源与工程登记。
  - `Inkeys.Plugin.Builtin` 内置插件表；清单与设置声明的“从文本解析”入口；无界面测试。
  - 运行时 `LoadRequest` 的内置入口；图标从资源取；宿主启动顺序（内置插件不看总开关、启用列表、安全模式）；同名目录的阻止原因。
  - 产品自检：`--plugin-host-test` 增加内置插件加载与组件注册；总开关关闭时内置插件仍运行。
- [x] **B11 插件详情页改版**（`design.md` 第 13 节；2026-12-13 夜完成，真实窗口未抓图，只有离屏样张）
  - 纯白介绍卡片、“插件设置 / 插件属性”两个页签（默认设置、换插件重置）、无设置项提示、插件页“内置插件”一节。
  - 清单名称与说明改按“当前语言 → 同主语言 → 顶层”取，无界面测试补用例。
  - 新增文案 20 个语言，`i18n.ps1 check`；开窗抓图核对详情页（深浅色、内置与第三方各一个）。
- [ ] **B12 Codex 复审**：骨架与第 2 步全部改动一起；`gpt-6.2-sol`、`model_reasoning_effort=high`、`service_tier=default`、只读沙箱；模型排队累计超过约 20 分钟仍未开始，改为自己独立复审（另起不带我结论的子代理只看代码）。逐条核对后修正，结果记入本文件。

## 手工验收清单（对应 `prd.md` 的验收标准）

1. 内置 IslandCaller（第三方插件总开关开、关两种状态各看一次）：组件页的组件库里出现它的按钮；加入主栏后桌面与白板主栏都显示；切换深浅色图标跟着变。
2. ClassIsland 里的 IslandCaller 开启 IpcLite：点按钮出现点名；关闭 ClassIsland 后按钮仍然可点（不做探测，2026-12-14 用户裁定），点了不卡界面，日志有一条警告。
3. Hello 的“点击回调睡眠”开关打开：点它的按钮后主栏照常可操作。
4. Hello 详情子页：九种设置项逐个显示与改动；重启后保留；日志里有每次改动与按钮项被点的记录。
5. Hello 的“禁用进入批注”：在 `Build\ARM64\Debug\Inkeys\Plugin\example.hello\Data\` 放一个空文件 `deny-annotation.flag`（插件运行中放入也行，约 0.5 秒内生效；日志有“禁用了功能点 annotation.enter”一行）。
   - 从选择或穿透开始：画笔、橡皮、形状按钮变灰，Ctrl+Alt+X 无效，PPT 放映时不自动进入批注（PowerPoint 自己的批注也不被关掉），穿透按钮与定格按钮不会带回批注。
   - 从画笔开始：可以继续画，可以改笔形、颜色、粗细、换激光笔；橡皮、形状按钮变灰，画笔按钮保持选中、点它照常开属性面板；点选择退出后不能再进入。
   - 两种情况下清空按钮都可用；白板里不受影响（三个工具照常切换）；从白板回到桌面恢复原来的工具。
   - 删掉开关文件（约 0.5 秒内恢复，日志有“解除了功能点”）或停用插件后恢复。
6. Hello 的“禁用某个内置按钮”：在同一 `Data\` 下放 `deny-button.flag`，内容写组件的完整 ID（例如 `Inkeys.Bar.Eraser`、`Component.ShortcutButton.SystemTools.Explorer`、`example.hello.counter`），留空则禁用清空按钮 `Inkeys.Bar.Clean`。该按钮在桌面与白板主栏都变灰、点击无效（放在“更多”里时同样）；改文件内容换一个按钮；删除文件或停用插件后恢复。
7. 停用 Hello 并重启：主栏没有它的按钮、组件页显示为未知按钮；再启用并重启：按钮回到原位置。
8. 用升级前带旧 IslandCaller 组件的 `main.json` 启动：组件页没有残留的空位，配置里不再有那两个旧 ID。
9. 总开关关闭时：主栏、设置页、快捷键与现在一致。
10. IslandCaller 的详情页显示两位作者的名字，没有邮箱。
11. Hello 的 PNG 图标按钮正常显示，透明区域透出主栏底色。
12. 插件详情页：顶部纯白介绍卡片；“插件设置”“插件属性”两个页签、默认“插件设置”；IslandCaller 在“内置插件”一节、没有启用开关；中文与英文界面各看一次，文字按语言匹配。
13. 在 `Inkeys\Plugin\` 放一份第三方版 `hickorytrail.islandcaller`：显示“与内置插件同名”、不加载，点名人数的设置值延续。

## 回滚点

- B0 是单独一个提交，可单独回退。
- B1–B8 都未提交前，回退即丢弃工作区改动；SDK 仓库与 IslandCaller 仓库各自独立。
- Part A（B10–B12、B3、B8–B9）在 `bcfaee93` 之上全部未提交；回退即丢弃工作区改动。网站仓库与 SDK 仓库的改动各自独立。

## 实施记录

- **2026-12-13 规划**：用户调整范围（不做 IPC、不做内置插件、验收插件只做 IslandCaller、清单加邮箱字段），答复三项：快捷方式保障助手不迁移；IslandCaller 独立目录单独分发；PR 278 现在直接合入 dev。三路代码调查与 PR 审查结果在 `research/`。
- **B0**：PR 278 已合入 dev（`0b1c3166`）。挑拣 `8851ee96` 到 `feature/plugin`：
  - 冲突解决：`Inkeys.vcxproj` 只保留 `NamedPipe.h` 一行（PR 一侧另外两行指向当前分支已不存在的头文件）；`Bar.Button.cpp` 两处保留当前分支的 `BarComponentId` 写法并去掉 IslandCaller 1；`Setting.cpp` 取当前分支（组件页已重写，PR 改的旧开关列表不存在了）；`canvas-freeze-boundaries.md` 第 7、8 条取当前分支、第 9 条取 PR；`configuration-i18n-and-assets.md` 取当前分支并把组件数量由 16 改为 15。
  - 当前分支独有、PR 没覆盖到的 IslandCaller 1 引用一并删除：`Other.Config.cpp` 的旧开关导入、`Other.Config.cppm` 的 ID 常量、`Setting.cpp` 组件库条目、`IslandCaller1Short` 与 `IslandCaller1Description` 两个键（20 个语言、快照、生成的键头文件）、三处测试清单（`bar_layout_model_tests.cpp` 的末项下标随之由 15 改为 14）。
  - 验证：`Debug | ARM64` 构建通过（0 错误）；不开窗口的无界面测试全集无失败项（`%TEMP%\inkeys-codex\plugin\headless\no-window-pr278.log`）；`i18n.ps1 check` 20 个语言 100%。未做：IslandCaller 的实际管道调用（需要本机装有 ClassIsland 与开启 IpcLite 的 IslandCaller）、任何开窗口的测试。
  - 提交 `68b21289`（作者 HickoryTrail，已签名，未推送）。
- **2026-12-13 第二轮裁定**：“进入批注”被禁用时不能开始批注、不能在批注工具间切换、可改属性、可退出、清空不受限、不强制退出；禁用原因暂不显示（等消息气泡）；IslandCaller 插件按建议定，作者两人（AlanCRL、HickoryTrail，邮箱暂不填），管道读写用共享的 `NamedPipe.h`；清单作者字段改为数组；图标支持 SVG 与带透明通道的 PNG；未知布局条目的限制本任务不处理。“进入批注”不作用于白板是我的默认取法，用户未明确。
- **2026-12-13 用户追加**：再做一个 C# 的 SecRandom 闪抽插件（作者为用户、新仓库、复用对方的集成 SDK），宿主里旧版 SecRandom 的内置组件删除。它依赖 C# SDK，已写进第 3 步 `12-12-plugin-c-dotnet-sdk/prd.md` 的 C8，不在本任务内；本任务保留 `Helper/NamedPipe.h` 与 SecRandom 组件不动。
- **2026-12-13 开工**：用户批准按顺序执行并先做阶段 1、2；`task.py start` 已执行。`abi.h` 已升到 0.2.0：新增 `inkeys.bar`、`inkeys.settings`、`inkeys.policy` 三项服务的接口与常量，补充通用规则第 12、13 条。
- **2026-12-13 阶段 1a**（接口封装、运行时、组件目录、`inkeys.bar` 服务、作者字段、Hello 示例；未动主栏界面代码）
  - 运行时（`Plugin.Runtime`）：
    - `PostEvent(插件ID, 函数对象)`：宿主内部入口，待办进该插件的工作队列，在工作线程上经 `Guarded` 执行；插件不在“已加载”状态、宿主已开始退出或 `closed` 时返回假。
    - `RuntimeOptions::pluginStopped`：插件不再运行（已停止、已隔离、加载、创建或启动失败）时在它的工作线程结束前调用一次，不持运行时的锁；退出等待结束后由主线程给其余插件补调。
    - `inkeys.bar` v1 的服务对象与组件句柄。登记在插件的锁内做，与“停止后撤掉全部组件”互斥。接收对象受理时在调用方线程 `AddRef`，注销后交工作线程 `Release`；插件停止后不再释放。句柄最后一次 `Release` 等同 `Remove`；插件停止后句柄方法返回 `ERROR_INVALID_STATE`，注销之后再改状态返回 `ERROR_NOT_FOUND`，数量超限返回 `ERROR_NOT_ENOUGH_QUOTA`。
    - `QueryService` 认识 `inkeys.bar`；`inkeys.settings`、`inkeys.policy` 仍返回 `E_NOINTERFACE`。
    - 待释放队列由 `IInkeysCallback*` 改为 `IUnknown*`，回调对象与接收对象共用。
  - 新模块 `Inkeys.Plugin.BarCatalog`（纯逻辑，已进无界面测试工程）：类 `BarComponentCatalog` 加进程级的 `GlobalBarCatalog()`；注册、按 ID 或按插件移除、启用、选中、栏内文字、快照、两个可无锁读取的修订号、锁外触发点击。每次注册有一个编号，句柄凭它只影响自己那一次注册。图标读取 `ReadBarIconFile`：安全相对路径、逐级拒绝符号链接与目录联接、`.svg`（UTF-8、去 BOM、不超过 256 KiB、含 `<svg`）与 `.png`（不超过 1 MiB、文件头与 IHDR、宽高各不超过 1024）。文字写入目录时截断并把控制字符换成空格（名称 64、栏内文字 32、说明 256 个 UTF-16 码元）。
  - 宿主胶合（`Plugin.Host`）：登记 `pluginStopped`，清掉该插件在组件目录里的组件。界面一侧以后直接 `import Inkeys.Plugin.BarCatalog` 读取，`Plugin.Host` 没有新增对外入口。
  - 清单：`author` 改为 `authors`（选填；写了就必须是 1–8 项的数组，每项 `name` 必填、`email` 选填且不超过 254 个字符）；旧的 `author` 按未知字段忽略。`ViewItem::author` 为各名字用顿号连接，邮箱不进视图。
  - SDK（`D:\Project\Inkeys\PlugIn\SDK`）：`plugin.hpp` 增加 `BarComponent`、`PolicyToken`、`BarClick` 与 `PluginBase` 上的注册、设置读写、禁用方法及两个设置事件虚函数，取不到服务时安静降级；`Inkeys.Plugin.targets` 支持随插件携带资源文件（`None` 项加元数据 `InkeysPluginContent=true`）；`Inkeys.Plugin.props` 的 SDK 版本、Schema、`docs/manifest.md`、Hello 与模板的清单改为 `authors` 与 `0.2.0`；Hello 注册 `counter`（SVG）与 `pause`（PNG）两个组件，新增 `click-sleep.flag`。
  - 验证：
    - 主仓库 `Debug | ARM64` 构建 0 错误（`%TEMP%\inkeys-codex\plugin\build-1a.log`，`EXIT=0`）。
    - `InkeysHeadlessTests.exe --plugin-only`：`[Plugin] failures=0`（含组件目录、图标读取、`authors`；目录联接用例实际执行，符号链接用例因本机无创建权限被跳过）。
    - `Inkeys.exe --plugin-host-test <Hello 输出目录>`：正常情形 10 项全部 PASS，退出码 0。另跑了三种故障开关：`fault-crash` 与 `fault-shutdown-hang` 各只有“退出回调按时完成”一项 FAIL（与骨架阶段相同），“停止后组件被清掉”为 PASS；`fault-startup-throw` 下启动失败、没有组件残留。
    - SDK 的 Hello 与模板：Debug 的 ARM64、x64、Win32 生成通过，无警告。Hello 的输出布局已复制到 `Build\ARM64\Debug\Inkeys\Plugin\example.hello`，`Data` 里遗留的 `fault-shutdown-hang.flag` 已删。
  - 未做：主栏四个实例的同步、图标绘制与 PNG 解码、按钮状态与文字、组件库“插件”分类（阶段 1b）；设置与策略两项服务的宿主实现（阶段 2、4）；规范 `plugin-host.md` 与 SDK 的 `README.md`、`AGENTS.md`、`docs/versioning.md` 里“当前 SDK 版本 0.1.0”的文字（收尾阶段）。没有启动过主窗口，没有任何实机验证。
- **2026-12-13 阶段 1b**（主栏实例同步、图标、状态、组件库；`abi.h`、`Plugin.Runtime` 的事件与服务逻辑、SDK 仓库未动）
  - 组件目录（`Plugin.BarCatalog`）**新增一个对外入口** `SetChangeListener`：任一修订号递增之后，在目录的锁之外、发起修改的线程上调用一次。原有接口与行为不变。原因：主栏与设置页都是按需出帧，光有修订号没有人去比较；不加通知就只能轮询。无界面测试补了通知次数与锁外调用的断言。
  - `BarButtonSetClass` 新增：
    - `UnregisterExtensionButton(id)`：只删注册项（限扩展区、可多份的组件）。布局里的副本不动，下一次装载布局时因查不到注册项而按“未复用的实例”进退休列表，新帧成功呈现后释放；被注销的 ID 记入一张表，下一次装载前不复用它的旧副本（同一 ID 可能已重新注册成另一个组件）。
    - `RequestLayoutReload()`：置位与 `ApplyBarLayout` 相同的重载标志，由 `ConsumeLayoutReload` 消费（布局代次递增、命中暂停、退休列表都走原流程）。
    - `SyncPluginComponents()`：比较目录的两个修订号（无变化时只有两次原子读）；有变化时取一次快照，对照增删本实例的注册项（ID 为完整 ID、分类为新的“插件”、条目名取 `title`、栏内文字取 `label`），再把启用、选中、栏内文字写到原型与全部副本。建按钮（解析 SVG、解码 PNG）在主栏的锁外做；目录的锁不与主栏的锁嵌套。
    - `PluginComponentState(id)`：禁用优先，其次选中；不是插件组件时为空。
    - 状态的两个写入口（`ApplyMainPresentationLocked` 与预览的 `Project`）对插件组件改按目录取；内置组件的投影不变。
    - `RefreshLocalizedText` 里按 ID 取注册项由 `at` 改为查找（已注销、尚未重载的副本没有注册项），并刷新插件组件的分类名。
  - 四个实例的同步点：
    - 桌面：主栏线程初始化时先同步一次（在装载布局之前），随后登记目录的变化通知，主栏线程收尾时撤掉；渲染帧帧首同步，注册项有增删则请求重载，只有状态或文字变化则与语言切换一样整块重画。停放在白板后面时也同步注册表（设置的组件库读桌面实例的布局目录），重载与重画留到恢复后的那一帧。
    - 白板交互树：白板控件宿主创建时同步一次；之后随共享输入修订号的轮询同步，再走原有的装载、状态投影与快照发布。
    - 白板渲染图：创建时同步一次；每次收到新快照时同步，注册项有增删时即使布局模型没变也重新装载，并要求整块重画。
    - 组件页预览：原型初始化时同步一次；每次推进时同步，增删后按当前布局重建（新注册的 ID 换新副本），只改文字时把原型文字同步到副本。预览的点击沿用注册入口清空的机制，不投递。
    - 变化通知的处理（`NotifyPluginBarComponentsChanged`）只做唤醒：递增共享输入修订号并唤醒交互 worker、请求主栏一帧（不经 `UpdateRendering`，停放时也出帧）、请求设置页一帧。
  - 点击：按钮的点击闭包只调用 `GlobalBarCatalog().Click(id, 环境)`，环境按实例取桌面或白板；在 `DispatchButtonAction` 的准入检查之后执行，不持有主栏的锁。
  - 图标：SVG 文本交给现有的 `InitializationFromString`，之后与内置图标同一条着色、光栅化、缓存路径。PNG 用按钮已有的 PNG 载荷（`InitializationFromMemory` 解码成预乘位图），`icon` 只借它的宽高比做布局，不着色。图标不可用（PNG 解不开、SVG 解析不出尺寸）时按钮照常登记、不画图标，按“某一次注册”记一条 Warn 日志，其余实例不再尝试。设备丢失沿用 `ResetIconCaches`（原有 PNG 分支）与预览的 `ResetCaches`。
  - 设置页组件库：内置数组之后追加来自目录快照的条目（名称 `title`、说明 `description`，卡片图标用通用字形 `\ue74c`），只在目录结构修订号变化时重取；有插件组件时才多出“插件”页签，没有时页面与原来一致。加入、移除、拖动沿用现有布局接口。
  - 多语言：新增 `SettingsUI.Component.PluginSection`（“插件”），20 个语言、快照与键头文件已同步；译法与各语言“插件”页的名称一致。
  - 自动化：`--bar-eraser-offscreen-test` 新增 P1–P12（直接往目录注册 SVG、PNG 各一个测试组件，经真实离屏帧）：帧首同步出现注册项及其分类、名称、文字、图标；放进布局后有可见副本且两种图标都生成了位图；禁用、选中、改文字反映到副本且不被主栏自己的状态投影改回；禁用时迟到的点击被目录挡下；点击经 `DispatchButtonAction` 到处理函数并带桌面环境；从目录移除后按钮消失、布局条目保留、布局代次加一、退休副本在新帧后释放；再注册后回到原位置；两帧之间同一 ID 注销又注册得到新副本；解不开的 PNG 得到没有图标的按钮并能画帧；白板策略的实例点击带白板环境，预览策略的实例没有点击；全新的浅色实例在组件先于实例注册时首帧即出现在保存的位置。
  - 验证（均为最后一次构建之后的结果）：
    - `Debug | ARM64` 构建 0 错误（`%TEMP%\inkeys-codex\plugin\build-1b.log`，`EXIT=0`）；改动的源文件没有新增警告（`build-1b-warn.log` 里只有第三方 `hl_hashwrapper.h` 的 27 条）。
    - `InkeysHeadlessTests.exe --plugin-only`：`[Plugin] failures=0`。
    - `Inkeys.exe --plugin-host-test <Hello 输出目录>`：10 项全部 PASS，`[PluginHost] failures=0`，退出码 0。
    - `Inkeys.exe --bar-eraser-offscreen-test`：退出码 0，`[EraserVisual] failures=0`（`Build\eraser-b\offscreen-results.log`）。
    - `Inkeys.exe --ui3-host-offscreen-test`（预览实例与白板控件宿主的既有用例）：退出码 0，`checks=1127 failures=0`。
    - `InkeysHeadlessTests.exe --no-window` 全集：退出码 0，日志无 `FAIL`（`%TEMP%\inkeys-codex\plugin\headless\no-window-1b.log`）。
    - `pwsh -NoProfile -File Scripts/i18n.ps1 check`：19 个目标语言全部 100%、PASS（`%TEMP%\inkeys-codex\plugin\i18n-check-1b.log`）。
    - 截图（自检存出，底色为不透明衬底）：`%TEMP%\inkeys-codex\plugin\shots\plugin-buttons-dark.png`、`plugin-buttons-dark-disabled-selected.png`、`plugin-buttons-light-2x.png`。已看过：SVG 随深浅色着色，PNG 原样、圆外透出主栏底色，禁用灰显，选中为强调色底。
  - 未做或未验证：
    - 没有启动过主窗口与设置窗口：设置页组件库的“插件”页签与卡片、组件页预览里的插件按钮、白板主栏（交互树与渲染图在真实白板里的配合）、目录变化通知在真实运行中的唤醒，都只有编译与上述离屏用例，没有实机。
    - 既有测试没有需要改的：本阶段没有增删内置组件，目录为空时各实例的注册表与原来相同。
    - 规范（`plugin-host.md`、`bar-icons.md`、`configuration-i18n-and-assets.md` 里“PNG 路径无使用者”等说法）留到收尾阶段。
  - 已知限制：
    - PNG 按高度定尺寸、宽度按原图比例：很宽的图会超出按钮，文档里应建议用正方形图标。小图（如 16×16）在高倍缩放下会发虚。
    - 首次同步在该实例自己的线程上解析 SVG、解码 PNG（桌面实例运行期是共享渲染线程），大图标会带来一次性的卡顿；同一张 PNG 四个实例各解码一次，布局里每个副本各持一份像素。
    - 不可信的 SVG 直接交给 lunasvg：能解析出尺寸但光栅化失败的图会每帧重试（现有图元行为，每设备代次记一条日志）。
    - 小尺寸档按钮不显示文字，悬停提示取栏内文字；插件把栏内文字留空时提示也是空的。
    - 运行期注册或注销会触发一次布局重载（命中暂停到新帧呈现、正在按下的手势抬起时不执行），白板交互树沿用它原有的直接装载、不递增布局代次。
    - 图标失败的记录表按“注册编号”累积，不清理；预览实例里“已注销 ID”的表只在重建时才用到，不随装载清空（两者都以插件注册过的组件数为上界）。
- **2026-12-13 阶段 1b 追加**（复核后的两处小改动）
  - 运行期注册或注销插件组件时，只有该实例当前使用的布局里（各段，含 More 与隐藏项）有这个 ID 的条目才重载布局；没有时只更新注册项，不重载、不暂停命中（上面“已知限制”里“运行期注册或注销会触发一次布局重载”一条相应收窄为“布局里有该组件时”）。桌面实例与预览、白板渲染图都按各自的布局判断；白板交互树沿用原有的每次轮询都装载。设置页组件库读目录，不受影响。
  - 小尺寸档的悬停提示：插件组件的栏内文字为空时回落到它在组件库里的名称（`title`）；内置组件不变。
  - 主栏自检新增：P1 补“注册布局里没有的组件不重载”，P13（布局里没有条目的组件注册与注销都不改变布局代次、不暂停命中、没有待处理的重载；空栏内文字的提示取名称，有文字时取文字，内置组件取自己的文字）。
  - 验证（最后一次构建之后）：`Debug | ARM64` 构建 0 错误、改动文件无新增警告；`--plugin-only` 为 `[Plugin] failures=0`；`--plugin-host-test` 10 项 PASS；`--bar-eraser-offscreen-test` 退出码 0、`[EraserVisual] failures=0`；`--ui3-host-offscreen-test` 退出码 0、`checks=1127 failures=0`。无界面全集按要求没有重跑；仍然没有实机。
- **2026-12-13 阶段 2**（声明式设置项；`abi.h` 的接口、`Bar/**`、`Plugin.BarCatalog.*` 未动）
  - 声明文件格式（本阶段定稿，已写进 SDK 的 `schema/settings.schema.json`）：清单选填字段 `"settings"` 指向插件目录内的声明文件；`{ "version": 1, "items": [...] }`，九种条目 `section`、`note`、`toggle`、`select`、`slider`、`integer`、`number`、`text`、`button`；文字可写成字符串或“语言标记 → 字符串”的对象；任何一处不合法整份作废。
  - 新模块 `Inkeys.Plugin.Settings`（纯逻辑，已进无界面测试工程）：
    - 声明解析与校验 `ParseSettingsDeclaration`（出错时给出位置，如 `items[3].default`）；按语言取文字 `ResolveSettingText`；取值文件的解析与生成 `ParseSettingValues` / `SerializeSettingValues`；单个值的校验 `ValidateSettingValue`。
    - 进程级取值表 `SettingsStore`（`GlobalSettingsStore()`）：按插件 ID 分开，内部加锁，回调在锁外。读写值、运行期状态（是否可用、说明文字覆盖）、给界面的视图、可无锁读的修订号、只做唤醒的变化通知（做法同组件目录）。
    - 读盘 `LoadFromDisk`：声明文件须是插件目录内的安全相对路径，逐级拒绝符号链接与目录联接，不超过 256 KiB；取值读自 `Data\settings.json`，类型不符、越界、不是合法选项的值丢弃。已登记且声明没变时不重读（内存里的取值不被冲掉）；“固定”的登记（本次运行要加载的插件）之后不再重读。
    - 写盘 `Flush`：只存与默认值不同的项，先写 `settings.json.tmp` 再替换；失败时内存里的值不变、留着标记下次再试；全部回到默认值且文件本来不存在时不建文件。写盘内部串行。
  - 清单：`Manifest::settings`（选填，校验为安全相对路径）。
  - 宿主胶合（`Plugin.Host`）：启动时在运行时启动之前读入各插件的声明与取值（要加载的那些固定下来；开发加载的先登记）；进入插件页的后台扫描同样读入，所以没加载的插件也能查看和修改。声明作废时记一条 Warn（只在真的读了盘的那一次）。插件停止时清掉它的运行期状态。新增三个对外入口：`SetPluginSetting`、`ClickPluginSettingButton`（都不读写磁盘、不在调用线程上运行插件代码）、`FlushPluginSettings`（写盘，失败记日志）。
  - 运行时（`Plugin.Runtime`）：
    - `inkeys.settings` v1 接通（`inkeys.policy` 仍返回 `E_NOINTERFACE`）。类型不符 `ERROR_DATATYPE_MISMATCH`，找不到（含没有声明、声明作废）`ERROR_NOT_FOUND`，越界、不是选项、超长、非有限数 `E_INVALIDARG`，插件对象创建之前或停止之后 `ERROR_INVALID_STATE`，退出等待结束后 `E_ABORT`。
    - 插件调用 `Set*`：改取值表与修订号，在调用线程上当场写盘，不触发 `OnChanged`；写盘失败记一条 Warn，仍返回成功（值在本次运行里已生效）。
    - `SetItemEnabled` / `SetItemDescription` 在插件的锁内改，与“停止后清掉运行期状态”互斥。
    - `Subscribe`：每个插件一个接收对象；受理时在调用方线程 `AddRef`，被替换的交给工作线程 `Release`；插件停止或被隔离后指针直接丢弃、不再释放。SDK 在启动阶段、进入 `OnStartup` 之前订阅，此时已可受理。
    - 新增对外入口 `NotifySettingChanged` / `NotifySettingButton`：经 `PostEvent` 的同一条路投递到插件工作线程；条目 ID 在入队之前转好，事件体里只取接收对象并调用。
  - 设置页：
    - `Setting.Controls` 新增三种整行输入控件 `TextInputRow`、`IntegerInputRow`、`NumberInputRow`（封装现有的 `TextBox`、`NumberBox`）。编辑中的内容由输入框自己持有，回车或失去焦点才提交；数字行带加减按钮，不在编辑时点按钮立即提交。
    - `Setting.Plugins` 的详情子页在信息行之后按声明顺序画行：开关、下拉、滑块（松手时提交）、整数、数字、文本、按钮、分节标题、说明文字；被插件设为不可用的项用 `ImFluent::BeginDisabled` 外包；声明作废时显示一条提示并带出错位置。视图按“插件、取值表修订号、界面语言”缓存，平时每帧只有两次原子读。
    - `Setting.cpp`：后台队列新增命令 `WritePluginSettings`（列入退出时必须排空的名单），渲染线程只排队不写盘；设置页初始化后登记取值表的变化通知（只请求一帧），关闭时撤掉。
  - 多语言：新增 `SettingsUI.PlugIn.ThirdParty.Settings.{Section, InvalidTitle, Invalid}`，20 个语言、快照与键头文件已同步。
  - SDK（`D:\Project\Inkeys\PlugIn\SDK`）：新增 `schema/settings.schema.json`；`schema/plugin.schema.json` 与 `docs/manifest.md` 加 `settings` 字段；`plugin.hpp` 只改了一处注释（select 的值是选项的 `value`）。Hello 示例新增 `settings.json`（九种类型各至少一项，文字给 `zh-CN` 与 `en-US`），随布局携带；启动时把各项当前值写进日志；`greeting-enabled` 控制 `greeting` 是否可用；按钮 `test` 被点后把 `last-test` 写成当前时间并改自己的说明文字；`OnSettingChanged` 写一条带当前值的日志。原有的按钮与故障开关不变。
  - 测试：
    - `plugin_tests.cpp`：清单的 `settings` 字段；声明解析（九种类型、默认值的取法、各类非法情形及出错位置、上限与截断、多语言取值顺序）；取值文件（按类型读取、丢弃非法值、只存非默认值、往返）；取值表（读写与错误码、修订号与通知、运行期状态及其清理、作废的声明、固定）；读盘与写盘（重扫不重读、声明变了才重读、固定后不重读、撤掉登记、读不出的声明、目录联接、不建空文件、写盘失败后重试）。
    - `--plugin-host-test`：加载前收起并在结束时放回示例目录里已有的取值文件；新增 6 项——插件在启动回调里读到默认值；模拟界面改值后插件把依赖项设为不可用；模拟按钮项被点后文本项的值与说明文字变化；取值文件里恰好是非默认的两项且能读回；用户每改一次插件只收到一次通知、插件自己写的值不触发通知；插件停止后运行期状态清掉、取值保留、事件被拒绝。
    - `setting_design_tests.cpp`：公开行封装的用例加入三种新行（备注透传、空闲时不产生改动）；新增离屏样张（真实 DX11/WARP，不建窗口），只在设置了环境变量 `INKEYS_PLUGIN_ROW_SHOTS`（输出目录）并带 `--setting-attention-only` 时渲染。
  - 验证（均为最后一次构建之后的结果）：
    - 主仓库 `Debug | ARM64` 构建 0 错误（`%TEMP%\inkeys-codex\plugin\build-2.log`，`EXIT=0`）；本阶段改动与新增的源文件没有警告（`build-2-warn.log` 里只有第三方头文件与 `IdtMain.cpp` 原有的几条）。
    - `InkeysHeadlessTests.exe --plugin-only`：`[Plugin] failures=0`（目录联接用例实际执行）。
    - `Inkeys.exe --plugin-host-test <构建目录里的 example.hello>`：16 项全部 PASS，`[PluginHost] failures=0`，退出码 0；结束后 `Data` 目录里没有留下 `settings.json`。另跑了 `fault-crash.flag`：只有“退出回调按时完成”一项 FAIL（与之前相同），设置项各项与“停止后运行期状态被清掉”为 PASS，开关文件已删。
    - `InkeysHeadlessTests.exe --no-window` 全集：退出码 0，日志无 `FAIL`（`%TEMP%\inkeys-codex\plugin\headless\no-window-stage2.log`）。
    - `InkeysHeadlessTests.exe --setting-attention-only --no-window`（带样张输出）：退出码 0，无失败项。
    - `pwsh -NoProfile -File Scripts/i18n.ps1 check`：19 个目标语言全部 100%、PASS（`%TEMP%\inkeys-codex\plugin\i18n-check-2.log`）。
    - SDK 的 Hello 与模板：Debug 的 ARM64、x64、Win32 生成通过，无警告（`sdk2-hello-*.log`、`sdk2-template-*.log`）。Hello 的输出布局已复制到 `Build\ARM64\Debug\Inkeys\Plugin\example.hello`（程序文件、清单、图标、声明文件），`Data` 目录保留且为空。
    - 样张（离屏渲染，深浅色、100% 与 150%）：`%TEMP%\inkeys-codex\plugin\shots\plugin-setting-rows-{light,dark}-{100,150}.png`。已看过：三种新行与其他行的卡片、间距、字号一致；数字行带加减按钮；空文本显示提示文字。
  - 过程中的一次失败与处理：第一遍全集有 1 项失败（越南语说明文字的字图用例，`setting_design_tests.cpp` 的 `CheckVietnameseCaptionClipping`）。原因是我最初把三种新行加进了公共行封装的用例循环，它们往共享字体图集里多补了字形，改变了后面那条用例里图集扩容的时机；产品代码与那条用例都没有问题。改法：公共循环还原，新行的用例单独成函数 `CheckInputRowWrappers`，放在每档缩放的最后运行。之后重新构建并重跑全集，无失败。
  - 未做或未验证：
    - 没有启动过主窗口与设置窗口：详情页按声明绘制、九种条目的真实交互（输入、回车与失焦提交、滑块松手提交、加减按钮）、不可用项的外包禁用、声明作废的提示、后台队列的写盘与退出时排空、插件改值后详情页跟着刷新、未加载插件的查看与修改，都只有编译、无界面用例、自检与离屏样张，没有实机。
    - `inkeys.settings` 的各个失败码（类型不符、越界、找不到、插件停止后调用）只在取值表一层有用例；经接口边界的那一层只被 Hello 走过成功路径。
    - 规范（`plugin-host.md` 的服务清单与设置页一节、`configuration-i18n-and-assets.md`）与 SDK 的 `docs/settings.md`、`README.md`、`AGENTS.md` 留到收尾阶段。
    - `abi.h` 里 `inkeys.settings` 一节的注释写的是“select（值为选项的 key）”，声明格式定稿用的是 `value`；按约定没有改 `abi.h`，`plugin.hpp` 的同一句注释已改。收尾时请一并改掉。
  - 取法与已知限制：
    - 多语言对象“第一项”按语言标记的字典序取（JSON 解析库不保留书写顺序）。
    - 没写默认值时：开关为假、下拉为第一个选项、滑块与数字为 `min`、整数为 0（不在范围内时取最近的一端）、文本为空串。整数的 `min` / `max` 可以不写（不限）。滑块要求 `min < max`，数字允许相等。选项的 `value` 不能为空、不超过 128 字节、不含控制字符；选项与按钮的文字不写时分别用 `value` 与标题。
    - 插件未加载时的设置项在用户打开插件页（后台扫描）时才读入；启动路径上只读本次要加载的那些插件的声明与取值。
    - 本次运行里已加载的插件，声明与取值以启动时读到的为准，运行中改声明文件不生效。未加载的插件，声明文件内容变了才在下次扫描时重读（此时取值也按磁盘重读）。
    - 文本、整数、数字输入框在编辑途中直接切到别的页面，这次输入放弃（与设置页现有的输入行一致）。数字行在按住加减按钮时每次重复都提交一次。
    - 滑块的取值对齐到步长并保留 6 位小数；数字输入只去掉尾数、不强行对齐步长。没写步长时数字行的加减按钮每次走量程的十分之一（量程不小于 10 时走 1）。
    - 被设为不可用的行只有右侧控件变灰，标题与说明不变灰（设置页现有的外包禁用就是这样）。
    - 取值文件里的数按 17 位有效数字写出（保证读回不变），所以 `0.1` 会写成 `0.10000000000000001`。
    - 同一个 ID 同时有开发加载的目录与普通目录时，取值表只有一份，以正在运行的那一份为准。
- **2026-12-13 阶段 1–2 的只读质量检查（`trellis-check` 子代理，只报告）**：无阻塞级问题，1 处重要、6 条建议。逐条核对后的处理（**源码已改、尚未构建**——用户正在实机，等实机反馈一并构建验证）：
  - 已修（重要）：清单里的路径含非法 UTF-8（例如清单存成 GBK）或 JSON 嵌套过深时，异常会从读盘路径逃出，已启用的插件会让宿主启动崩溃。改法：`IsSafeRelativePath` 入口拒绝非法 UTF-8；`ParseManifest` 与设置项的 JSON 解析先校验 UTF-8、把嵌套上限收到 64 并接住异常；`Host::LoadSettings` 整体包一层。骨架里入口路径的同类问题随 `IsSafeRelativePath` 一并消除。补了无界面用例。
  - 已修（建议）：滑块与数字条目的 `min`、`max` 绝对值超过 1e15 时拒绝（否则界面控件溢出、Debug 下触发断言）。
  - 已改注释：两处变化通知“可能在插件实例锁内被调用，不得取界面一侧的锁”；`abi.h` 里图标路径上限改为“UTF-8 编码后不超过 240 字节”，失败码清单补 `ERROR_FILE_NOT_FOUND` 与 `E_FAIL`，select 的值写作 `value`。
  - 未改：组件库“全部”页签里插件卡片的副标题用说明文字（内置组件用的是精简说明，插件没有对应字段，实机看是否截断）；取值文件所在的 `Data` 目录不查目录联接（插件与宿主同权限，风险低）。
  - 检查未能确认、留给实机：白板主栏里插件按钮状态的刷新；撤掉监听后迟到的一次通知；恶意 SVG 在光栅化库里的行为。
- **2026-12-13 阶段 1 追加（未知按钮、保留前缀、撞号防护）**（用户实机后的新要求：插件停用或卸载后，组件页仍显示它的按钮为“未知按钮”，可移动、删除，主栏不显示，插件回来即恢复。此前“未知布局条目在组件页不可见、不可删，本任务不处理”的取法作废）
  - 组件页预览里的未知按钮（`Bar.ContentInstance.cpp`）：
    - 判定：布局条目的 ID 是扩展组件的格式、而预览实例里没有它的注册项（不问原因）。
    - 画法：占位按钮克隆自一个原型，图标用现有资源 `barQuestion`（没有新增图片），栏内文字“未知”，按禁用的样子画（灰显）；位置与尺寸取布局条目。它是预览条目表里的普通按钮，所以抓起、放下、交换、收进 More、隐藏与显示、拖到垃圾桶删除都走组件页原有的交互与布局接口，没有另写一套。
    - 恢复与退回：预览随目录的结构修订号同步；注册项出现时占位换成真按钮，注销时真按钮换回占位，位置都不变（同步结果里的新注册与刚注销的 ID 都不复用旧副本）。
    - 提示：悬停未知按钮显示“未知组件：<完整 ID>”，大尺寸档也显示（共享的提示函数新增可选的 `overrideText`，预览对未知按钮按小尺寸档的门禁处理）。组件页现有界面里没有别的显示组件名称的位置。
    - 组件库不列未知项；按 ID 插入未知项被布局规则拒绝（原有规则）。桌面主栏、白板主栏不变，仍不渲染未知条目。
  - 保留前缀：`IsValidPluginId` 把第一段为 `Component`（不分大小写）的插件 ID 判为不合法——内置扩展组件的 ID 是 `Component.ShortcutButton.<组>.<名>`，插件组件的完整 ID 是“插件 ID.本地 ID”，不保留就能拼出相同的 ID。无界面测试补了一条；SDK 的 `docs/manifest.md` 插件 ID 规则补了一句（SDK 仓库只改这一处）。
  - 撞号防护：各主栏实例同步插件组件时，目录里某个组件的完整 ID 已被本实例的非插件注册项占用就跳过，不覆盖、不替换，每个 ID 记一条 Warn（“未登记到主栏”的另一种原因——ID 不合扩展区规则——也改为每个 ID 只记一次）。设置页组件库只列桌面实例确实登记为插件组件的目录项，撞号的不会多出一张卡片。新增 `BarButtonSetClass::IsRegistered`。
  - 多语言：新增 `UI.Bar.Components.UnknownLabel`（“未知”）与 `SettingsUI.Component.UnknownHint`（“未知组件：{}”），20 个语言、快照与键头文件已同步。
  - 自动化：
    - `--ui3-host-offscreen-test` 新增 `preview.unknown.*` 17 项：布局里放一个没有注册项的 ID 时真实主栏的装载结果里没有它、预览里有占位按钮（文字、图标、禁用态，夹在两侧组件之间、尺寸相同）；大尺寸档悬停提示带完整 ID、内置组件没有提示；注册同一 ID 后占位换成真按钮且矩形不变、真实主栏在同一位置出现；注销后变回占位、真实主栏不再有它；在主栏内移动、隐藏与显示、收进 More、删除后布局随之变化；未知 ID 不能插入。
    - `--bar-eraser-offscreen-test` 新增 P14：ID 被非插件注册项占用时目录里的同名组件被跳过、原注册项不变；目录撤掉该组件时原注册项仍在。
  - 连带修正（不是本次功能的一部分，如实记录）：无界面全集第一次运行时 `setting_design_tests.cpp` 的越南语字图用例失败一项（`emitted=0`）。原因是该用例把帧内顶点的 UV 与帧后查到的字图比对，而那一帧里字体图集正好换了纹理（诊断输出 `atlas texture changed during the frame (9 -> 10)`），与裁切无关；阶段 2 的注释里已写明这个用例对图集扩容时机敏感，这次新增的文案改变了时机。改法：只在“没有比中字图且本帧图集纹理确实变了”时重画一帧再比，其余失败照旧算失败。
  - 验证（最后一次构建之后）：
    - `Debug | ARM64` 构建 0 错误（`%TEMP%\inkeys-codex\plugin\build-1c.log`，`EXIT=0`），主会话未构建的几处修正一并编过，没有需要改的；本次改动的文件无新增警告。
    - `InkeysHeadlessTests.exe --plugin-only`：`[Plugin] failures=0`（含主会话新增的用例）。
    - `Inkeys.exe --plugin-host-test`：对 `Build\ARM64\Debug\Inkeys\Plugin\example.hello` 原地运行有 3 项 FAIL，原因是其中 `Data\click-sleep.flag`（实机时留下的开关，点击回调睡 5 秒）；该文件没有动。对不含这个开关的副本（`%TEMP%\inkeys-codex\plugin\hosttest-clean\example.hello`）运行：16 项全部 PASS，`[PluginHost] failures=0`，退出码 0。
    - `Inkeys.exe --bar-eraser-offscreen-test`：退出码 0，`[EraserVisual] failures=0`。
    - `Inkeys.exe --ui3-host-offscreen-test`：退出码 0，`checks=1144 failures=0`。
    - `i18n.ps1 check`：19 个目标语言 100%、PASS（`i18n-check-1c.log`）。
    - `InkeysHeadlessTests.exe --no-window` 全集：退出码 0，日志无 `FAIL`（`%TEMP%\inkeys-codex\plugin\headless\no-window-stage1c.log`）。
    - 截图：`%TEMP%\inkeys-codex\plugin\shots\preview-unknown-button.png`（组件页预览里“文件管理器”与“控制面板”之间一个灰显的问号加“未知”，已看过）。
  - 未做或未验证：没有启动设置窗口，未知按钮在真实组件页里的拖动（宿主的指针路径）、垃圾桶删除、提示气泡都只有离屏用例（直接调用预览的抓起与放下接口和布局函数）；规范里“未知 ID 保留且不渲染”“组件页不可见”等说法（`configuration-i18n-and-assets.md`、`settings-component-editor.md`）与 `design.md` 的对应条目没有改。
- **2026-12-13 晚**：用户实机确认阶段 1、2 与未知按钮都没有问题，并要求把到此为止的改动提交一次（主仓库与 SDK 仓库各一个提交，均不推送）。接手入口见本目录 `handoff.md`。下一步是阶段 3（IslandCaller），开工前需用户再次同意。
- **2026-12-13 阶段 3**（IslandCaller 插件；宿主删除内置组件、清理退役 ID）
  - 插件仓库 `D:\Project\Inkeys\PlugIn\IslandCaller`（`git init -b main`，无远程，未提交）：`src/IslandCaller.cpp`、`src/NamedPipe.h`（与宿主那份除文件头外逐字节相同，来源提交 `ec2fcffe`）、`plugin.json`（版本 1.0.0，顶层英文、`locales` 给 `zh-CN`）、`settings.json`（`count` 1–10 默认 1；`disable-when-offline` 默认开）、`icons/call.svg`（即 `compRollCallSingle.svg`）、`LICENSE`（GPL-3.0，随插件携带）、`README.md`、`.gitignore`、`.gitattributes`、`IslandCaller.sln/.vcxproj`（SDK 默认 `..\SDK\`，可用环境变量 `INKEYS_PLUGIN_SDK` 指定）。
    - 点名请求在插件自己的 `std::jthread` 上，同一时间一个，在途时再点只记信息；`OnShutdown` 取消并等待（假宿主实测挂起时退出回调 0 毫秒返回）。写读共用 5 秒期限，从连接成功算起。
    - IslandCaller 回复后调用 `DisconnectNamedPipe`，客户端读到 `ERROR_PIPE_NOT_CONNECTED`，`DiscardUntilEof` 只认 `ERROR_BROKEN_PIPE`；插件里把前者也当作正常结束（宿主原实现吞掉所有失败，所以没暴露）。成功日志写作“已发出、已断开”，因为协议没有可靠的成功标志。
    - 探测：`WaitNamedPipeW(path, 1)`，成功或 `ERROR_SEM_TIMEOUT` 算存在；启动时先探一次，之后每 3 秒，只在变化时 `SetEnabled`；请求在途时跳过。不能用“连上就断开”的探测（IslandCaller 读到 0 字节会退出整个 IPC 服务）。
    - 按钮文字：宿主语言以 `zh` 开头用简体中文，否则英文（繁体用户看到简体，未处理）。
  - 宿主（`feature/plugin`，未提交；两项删除经 `git rm` 已在暂存区）：删除 `Helper.IslandCaller.cppm`、`compRollCallSingle.svg` 及其在 `.rc`、工程与筛选器里的登记；`ComponentActions` 去掉 `IslandCallerIpcLite` 与后台实例（通用 `AsyncComponentAction` 保留）；`Other.Config` 去掉 ID 常量、配置键与旧开关导入；`Bar.Button.cpp` 去掉注册与语言刷新；`Setting.cpp` 去掉组件库条目与写死的“IslandCaller”页签，分组号 SecRandom 3、NamePicker 4、ClassIsland 5、插件 6，ClassIsland 协议提示改按第 5 页；四个 i18n 键（20 个语言、快照、键头文件，经 `i18n.ps1 sync` 在副本上核对一致）；测试清单五处（`bar_layout_model_tests.cpp` 末项下标 14→13）；规范四份。`ComponentActions.cpp/.cppm` 原无 BOM，按规则补上（`/utf-8` 已开启，语义不变）。
    - 退役 ID 清理：`Bar.LayoutModel.cppm` 的 `FromConfig` B 区分支里，在未知按钮判定之前丢弃 `…RollCall.IslandCaller1/2`；启动规范化发现变化即写回。新用例 `TestRetiredComponents`。旧配置键 `UI.Bar.ShortcutButton.RollCall.IslandCaller2` 在 `AutoClean` 关闭时会原样留在 `main.json`（不再读取，未清理）。
  - 验证：
    - 插件：Debug、Release 的 ARM64、x64、Win32 生成通过，0 警告（`out\logs\`）；收尾小改后 Debug 三种架构重新生成通过。假宿主（`out\harness\`，ARM64）五个场景通过：管道不存在、正常回复后断开、直接关句柄、挂起时退出、6 秒超时。`--plugin-host-test` 是为 Hello 写的，对本插件只有清单、加载、限时退出、退出后撤组件几项有意义且通过。
    - 宿主：`Debug | ARM64` 构建 0 错误（`build-3b.log`）；`--plugin-only` 0 失败；`--no-window --setting-home-only` 无失败；`--bar-eraser-offscreen-test` 0 失败；`i18n.ps1 check` 全部 PASS；`--no-window` 全集退出码 0、无 `FAIL`（`headless\no-window-stage3.log`，363 秒）。补 BOM 后重新构建见 `build-3c.log`。
    - `trellis-check` 只读检查：无阻塞、无重要问题；采纳了成功日志措辞、清单默认语言、许可证携带、README 说明、补 BOM 五条。
  - 部署：插件 Debug 布局已复制到 `Build\ARM64\Debug\Inkeys\Plugin\hickorytrail.islandcaller`（需在插件页启用）。
  - 未做或未验证：没有启动主窗口；本机没有 ClassIsland / IslandCaller，真实点名未验证；探测在 IslandCaller 每次请求后重建管道的空档可能误灰最多 3 秒（未加防抖）；IslandCaller 以管理员运行时探测为存在、点击会被拒绝。
- **2026-12-13 夜 B10**（IslandCaller 改为内置插件；详情页改版 B11 不在本次）
  - 源码：`Inkeys/Inkeys/Plugin/Builtin/IslandCaller/`——`IslandCaller.cpp`（由插件仓库移入，只改了文件头、包含路径、把插件类放进匿名命名空间、入口改为 `Builtin::CreateIslandCallerPlugin`＝`CreatePlugin<类>`，不写 `INKEYS_PLUGIN_ENTRY`）、`plugin.json` 与 `settings.json`（去掉指向外部 SDK 的 `$schema`，其余原样，`entry` 照常校验但不使用）、`icons/call.svg`。三个文本文件以 `RCDATA` 登记在 `Inkeys.rc`（`PLUGIN_ISLANDCALLER_MANIFEST / SETTINGS / ICON_CALL`），工程与筛选器同步。外部仓库没动。
  - `NamedPipe.h`（用户追加裁定）：`git mv` 到 `Plugin/Builtin/IslandCaller/NamedPipe.h`，归 IslandCaller 插件所有，文件头补了归属说明（原无 BOM，补 BOM）；`Helper.SecRandom.cppm` 改为包含新路径并注明过渡（补 BOM）；无界面测试 `ui3_input_tests.cpp` 的包含路径同步；`canvas-freeze-boundaries.md` 里的路径同步。
  - 新模块 `Inkeys.Plugin.Builtin`（只进主工程）：内置插件表（ID、清单资源、“相对路径 → 资源”表、取 ABI 版本与创建两个函数指针）、`ReadBuiltinManifest`、`ReadBuiltinFile`、`FindBuiltinPlugin`、`InspectBuiltinPlugins`。创建函数的声明在 `Builtin/BuiltinEntries.h`。ABI 版本函数各内置插件共用一个（同一份 `abi.h` 编译）。
  - 纯逻辑（进无界面测试）：`Catalog` 新增 `InspectManifestText`（`InspectPluginDirectory` 改为读文本后调用它，行为不变）、`MarkBuiltinConflicts`、`PlanStartupLoad`，`Blocker::BuiltinConflict`；`BarCatalog` 新增 `ParseBarIconData`（内存里的图标，与读文件同一套校验）；`Settings` 新增 `SettingsStore::LoadFromText`（`LoadFromDisk` 改为读文本后走同一段 `LoadFromSource`，行为不变）。清单本身的“从文本解析”就是原有的 `ParseManifest`。
  - 运行时：`LoadRequest::builtin`（与 `entryPath` 二选一）；内置项跳过 `LoadLibraryExW`，其余流程不变；启动时不建插件目录与 `Data`，路径服务被调用时才建（设置写盘本来就会建目录）；注册按钮时图标经 `ReadBuiltinFile` + `ParseBarIconData`；隔离时不调 `autoDisable`；`RunStatus::builtin`。会话记录照常（内置插件的槽位不标开发加载，崩溃可归因到它）。
  - 宿主启动顺序：处理上次会话 → 故障判定后剔除内置插件（只写警告；剔除在判定之后，所以崩溃归因到内置插件时第三方插件本次照常加载）→ 读资源组装内置插件 → 只有总开关开且没有整体跳过时才应用暂存与扫描第三方 → `PlanStartupLoad`（内置在前、第三方按依赖，同名目录标 `BuiltinConflict`）→ 开发加载同名同样拒绝 → 设置项：内置先 `LoadFromText` 并固定，再第三方 → 有任何请求或总开关开着就启动运行时（`runtimeStarted` 随之置位，`NotifyReady`/`Shutdown` 正确）。`isolatedStartupFailure`（suppress）时仍什么都不加载、内置也不加载。总开关关闭时第三方行为不变。
  - 视图与设置页：`ViewItem::builtin`，内置条目总在视图最前（总开关关闭时也在）；插件页三张卡片之后、第三方区之前加“内置插件”一节（`NavigationRow`）；第三方列表不列内置项；详情页键对内置插件加 `builtin:` 前缀以区分同 ID 的第三方目录；内置插件详情页不显示启用开关与插件目录行。
  - 多语言：`SettingsUI.PlugIn.ThirdParty.BuiltinSection`（“内置插件”）、`…Reason.BuiltinConflict`（“与内置插件同名”），20 个语言，经 `i18n.ps1 sync` 生成键头文件与快照（diff 只有新增行）。
  - 规范：`plugin-host.md` 新增 3.8“内置插件”、模块表与错误矩阵三行、3.4 末条改写。
  - 验证：
    - `Debug | ARM64` 构建 0 错误（`%TEMP%\inkeys-codex\plugin\build-b10.log` 首次因 `ui3_input_tests.cpp` 仍包含旧路径失败，修正后 `build-b10b.log`、加自检后 `build-b10c.log`，`EXIT=0`）。
    - `InkeysHeadlessTests.exe --plugin-only`：`[Plugin] failures=0`（新增 `TestBuiltinSupport`：清单文本判定、同名标记、总开关关闭时仍规划内置插件、内存图标校验、`LoadFromText` 与固定）。
    - `Inkeys.exe --plugin-host-test`：不含 `click-sleep.flag` 的 Hello 副本 `hosttest-b10\example.hello` 21 项全部 PASS；旁边放第三方版 IslandCaller（`Data\settings.json` 写 `count: 4`）的 `hosttest-b10-conflict` 23 项全部 PASS，含“同名目录被标为同名、不进加载顺序”与“同名目录里已存的取值被内置插件读到”。日志 `hosttest-b10*.log`。
    - `Inkeys.exe --bar-eraser-offscreen-test`：退出码 0，`[EraserVisual] failures=0`（`Build\eraser-b\offscreen-results.log`）。
    - `i18n.ps1 check`：19 个目标语言 100%、PASS（`i18n-check-b10.log`）。
    - 验证“同名”之后已删除 `Build\ARM64\Debug\Inkeys\Plugin\hickorytrail.islandcaller`（其 `Data` 为空）。
  - 未做或未验证：没有启动主程序与设置窗口——插件页“内置插件”一节、详情页隐藏开关与目录行、总开关关闭时内置按钮出现在主栏与组件库，都只有编译与上述自检；真实点名同阶段 3；无界面全集与 `--ui3-host-offscreen-test` 本次没跑。
  - 取舍：清单保留原 `entry`（照常校验，保证声明的 SDK 版本也被检查）；内置插件在宿主模块内，回调里的 SEH 异常按现有规则不拦、走宿主崩溃流程，只有 C++ 异常会被隔离；内置插件崩溃后不自动禁用，若每次启动都崩会反复崩（没有兜底开关）；依赖内置插件 ID 的第三方插件按“依赖缺失”处理（内置插件不进第三方的依赖候选）；`Helper.SecRandom.cppm` 与 `NamedPipe.h` 原无 BOM，按规则补上。
- **2026-12-13 夜 B11**（插件详情页改版与多语言规则统一）
  - 详情页（`Setting.Plugins.cpp` 的 `DrawDetail`）：状态提示仍在最上面；介绍改为占满内容区宽度的 Filled 卡片（新增最小对外入口 `Design::TextCard(id, text)`：`BeginCard` + 正文自动换行、不带图标，空文本不画），由 `DrawIntroduction` 调用，以后换 Markdown 只改这一个函数；其下 `Design::TabStrip("plugin-detail-tabs")` 两个页签。页签状态按“详情键 + 帧号连续”判断：进入详情页（帧号断开）或换了插件（含内置与同 ID 第三方之间切换，键不同）都回到“插件设置”。
  - “插件设置”：`DrawSettings` 去掉开头的分节标题；没有声明时一行次要色正文“此插件没有设置项。”；声明作废时照旧显示警告。“插件属性”：第三方插件的启用开关在最上面（开发加载与内置插件没有），其后状态、ID、版本、作者、网址、SDK、最低宿主版本、权限、插件目录（内置插件没有目录行），原来的“插件信息”分节标题去掉。
  - 多语言规则：`Plugin.Manifest` 导出 `PrimaryLanguage`，`LocalizedTextFor` 改为名称与说明逐项“完全相同的语言 → 同主语言（按语言标记字典序取第一个）→ 清单顶层”；`Plugin.Settings.cpp` 删掉自己的那份 `PrimaryLanguage`，改用导出的（`Settings` 本来就依赖 `Manifest`）。设置声明的规则不变（仍多一步 en-US 与第一项）。
  - 文案：`Detail.InfoSection` 换成 `Detail.SettingsTab`（各语言沿用原 `Settings.Section` 的“插件设置”译法）与 `Detail.PropertiesTab`；`Settings.Section` 换成 `Settings.Empty`。两个旧键已无引用，一并删除。20 个语言、快照与键头文件经 `i18n.ps1 sync` 同步。
  - 规范：`plugin-host.md` 3.7 补详情页版式与清单文字回落规则两条。
  - 验证：
    - `Debug | ARM64` 构建 0 错误（`build-b11.log`，`EXIT=0`）。
    - `--plugin-only`：`[Plugin] failures=0`（`plugin-only-b11.log`；新增清单文字用例：只写一种、写多种、同主语言回落、逐项回落、`PrimaryLanguage`）。
    - `--plugin-host-test`（`hosttest-b10\example.hello`，不含 `click-sleep.flag`）：21 项全部 PASS（`hosttest-b11.log`）。
    - `InkeysHeadlessTests.exe --setting-attention-only --no-window`（带 `INKEYS_PLUGIN_ROW_SHOTS`）：退出码 0，无失败（`attention-b11.log`）；`--no-window --setting-home-only`：退出码 0，无失败（`setting-home-b11.log`）。
    - `i18n.ps1 check`：19 个目标语言 100%、PASS（`i18n-check-b11.log`）。
    - 样张（真实 DX11/WARP 离屏渲染，不建窗口）：`%TEMP%\inkeys-codex\plugin\shots\plugin-detail-{islandcaller,hello}-{settings,properties}-{light,dark}-100.png` 共 8 张。新增的 `CapturePluginDetailPages` 按 `DrawDetail` 的顺序用同一批控件（`Design::TextCard`、`TabStrip`、行控件）画；`DrawDetail` 本身依赖插件宿主、不在无界面工程里，所以样张里的文字是照清单、设置声明与 zh-CN 文案写的。已看过浅色 IslandCaller 设置页与深色 Hello 属性页。
  - 未做：真实设置窗口的抓图。仓库里没有能直接打开设置窗口并导航到插件详情页的自检入口（设置页的“窗口快照”是调试页里的手动按钮），只能启动主程序后手工点进去，按要求没有做。实机时请看：介绍卡片在深浅色下的观感、页签切换、换插件后回到“插件设置”、内置 IslandCaller 没有开关与目录行、同名第三方目录的详情页。
- **2026-12-13 夜 B3（阶段 4，策略开关）**
  - 新模块 `Inkeys.Plugin.Policy`（纯逻辑，主工程与无界面测试工程都登记）：`PolicyCenter` 加进程级 `GlobalPolicyCenter()`；功能点 → 若干条（插件、原因、凭据号）；`IsKnownPolicyFeature`（`annotation.enter`、`bar.button:<组件ID>`，组件 ID 只查格式不查注册）；界面用 `DeniedBarButtons()`（带锁取不可变集合的指针），状态层与键盘线程用原子 `AnnotationEntryDenied()`；修订号；锁外的变化通知。原因必填，截到 256 个 UTF-16 码元、控制字符换空格；每插件最多 64 个凭据。
  - 运行时 `inkeys.policy` v1 接通：`PolicyService::Deny` 与凭据句柄 `PolicyTokenHandle`（`Revoke` 重复调用 `S_FALSE`，最后一次 `Release` 等同 `Revoke`，插件停止后 `ERROR_INVALID_STATE`、退出等待结束后 `E_ABORT`）。不认识的功能点（含非 ASCII、超长）`ERROR_NOT_FOUND`，原因空或只有空白 `E_INVALIDARG`，超额 `ERROR_NOT_ENOUGH_QUOTA`。策略中心在插件实例锁之外调用（它的变化通知会唤醒主栏）；与停止通知的互斥靠“登记后在实例锁内再看 `acceptWork`/`stopNotified`，已停止就自己撤掉”。Deny 与解除各写一条 Info 日志（含原因）。
  - 自动收回：`Plugin.Host` 的 `PluginStopped` 与自检的 `SelfTestStopped` 各加 `RemovePlugin`。
  - 主栏：`DispatchButtonAction` 查禁用集合；清空按钮在 `ExecuteClearClick` 按 `Inkeys.Bar.Clean` 再查一次；`ApplyMainPresentationLocked` 在预设投影与插件组件目录状态之后叠加“被禁则禁用”（禁用优先于选中），并在非白板实例上把绘制、橡皮、几何三个按钮中不是当前顶层工具的设为禁用。变化通知 `NotifyPluginPolicyChanged` 只唤醒（共享输入修订号 + 桌面主栏出帧），由主栏线程初始化时登记、收尾时撤掉；桌面渲染帧与白板渲染图比较策略修订号后整块重画（按钮状态本来就在每帧的主栏投影里重算）。
  - 状态层：`IdtState.cpp` 新增锁内 `AnnotationEntryDeniedLocked(target)`（目标是批注类、与当前顶层工具不同、标志为真、当前工作区不是白板 → 拒绝）与对外的 `IsAnnotationEntryDenied(target)`（无禁用时一次原子读）。写入点逐个处理：
    - 拦：`ChangeStateModeToPen`、`ChangeStateModeToEraser`、`ChangeStateModeToShape`（同一工具放行）；`ChangeStateModeToPenTool`（已在画笔时换笔型、激光是改属性，放行）；`ChangeStateModeToPptAnnotation`；`ChangeStateModeForShortcutIfRevision` 的恢复分支；`ChangeStateModeToClickThroughImpl` 从穿透恢复；`ToggleFreezeFromButton` 在穿透时恢复（整次不做，不切定格）；`EnterCanvasDebugVisualLocked` 从选择或穿透借用批注工具身份（改为返回是否进入；`SetCanvasDebugEnabled` 忽略结果，`ToggleCanvasDebugVisualFromButton` 被拒时返回假）；`RestoreToolAfterShapeEditing` 回到入口的画笔或橡皮（保持形状，入口记录保留，解除后同一次入口仍能恢复）。
    - 放行：`ChangeStateModeToPenIfIdle`（唯一调用方是崩溃恢复后回到绘制，按裁定的“崩溃恢复不拦”）；`RestoreWorkspaceStateModeLocked` 及其调用方（白板进出、放映场次变化、协调提交）；进入选择与穿透的各函数、`SetSelectAndClickThroughMode`、`ApplyExitSelectionLocked`；自检里的两处整份恢复。
    - 快捷键：`Bar.KeyboardShortcuts.cppm` `Dispatch` 进入批注的唯一调用点之前 `IsAnnotationEntryDenied(IdtPen)` 则直接返回；路由 `modal` 位与开关掩码不动。PPT：`IdtPlug-in.cpp` 自动接管条件里在 `ExitPptSlideShowAnnotationTool` 之前加同一判断。
  - SDK 仓库只改 Hello：`deny-annotation.flag`（禁用进入批注）与 `deny-button.flag`（内容为组件完整 ID，空则 `Inkeys.Bar.Clean`），启动时检查一次、之后 0.5 秒一次的定时器；禁用失败只记一次日志直到文件删除或内容改变；文件头注释写明用法；`plugin.json` 的说明补“策略开关”。Debug 的 ARM64、x64、Win32 生成通过、无警告（`%TEMP%\inkeys-codex\plugin\b3\hello.log`）。ARM64 布局已复制到 `Build\ARM64\Debug\Inkeys\Plugin\example.hello`（`Data` 原本为空，未动、没有带入开关文件）。
  - 规范：`plugin-host.md` 模块表加 `Policy`，新增 3.9（功能点清单、策略中心与凭据、自动收回、变化通知、拦截位置表、状态层写入点归类表、已知取舍），错误矩阵四行，第 6 节补测试命令；第 1 节范围说明随之改写。
  - 自动化：
    - `plugin_tests.cpp` 新增 `TestPolicyCenter`：功能点判定（合法与各种畸形）、非法登记不改状态、多插件多凭据、禁用集合与旧快照、原因清理与截断、单个解除与重复解除、按插件收回、上限、通知在锁外、撤掉的监听不再调用。
    - `--plugin-host-test` 新增 6 项：服务可取；两次 `annotation.enter` 加一个按钮的登记与标志、集合；未知功能点、空组件 ID、空原因、空指针被拒且不给凭据；`Revoke`、重复 `Revoke`、只 `Release` 的解除；示例按开关文件禁用进入批注与 `Inkeys.Bar.Geometry`，删除按钮开关文件后只解除那一个；插件停止后凭据全部收回、留下的句柄 `Revoke` 失败。
    - `--state-mode-production-test` 新增阶段 `plugin-annotation-entry-policy`：从选择（按钮三函数、笔型、PPT 接管、快捷键，修订号不变）、画布调试、从穿透（穿透按钮、定格按钮、快捷键）都进不了批注；穿透可退到选择；崩溃恢复回到绘制放行；已在画笔时同工具、换笔型与激光、改宽色、PPT 接管换荧光笔都放行，切橡皮或形状被拒；退出后不能再进；形状编辑结束不能回到画笔、解除后同一入口能回；白板工作区不受影响；工作区恢复保持原工具；解除后各入口恢复。
    - `--bar-eraser-offscreen-test` 新增 P15：插件组件被禁时显示禁用（压过选中）且分发点不执行，解除后回到选中；内置绘制按钮被禁时显示禁用、分发点不执行、工具不变，解除后同一分发点能执行（对照）；进入批注被禁时选择态三个工具按钮都禁用、画笔态只有橡皮与几何禁用且切橡皮被拒；白板实例不受进入批注影响、但按钮禁用照常生效；两张截图。
  - 验证（最后一次构建之后）：
    - `Debug | ARM64` 构建 0 错误（`%TEMP%\inkeys-codex\plugin\build-b3.log`、`b3\build-b3b.log`、`b3\build-b3c.log`、`b3\build-b3d.log`，都是 `EXIT=0`）；最后一次触碰改动文件后的增量构建警告只有第三方 `hl_hashwrapper.h`（`b3\build-b3d-warn.log`）。
    - `InkeysHeadlessTests.exe --plugin-only`：`[Plugin] failures=0`（`b3\plugin-only.log`）。
    - `Inkeys.exe --plugin-host-test`（不含开关文件的 Hello 副本 `b3\hosttest\example.hello`）：28 项全部 PASS，`failures=0`，结束后 `Data` 为空（`b3\hosttest.log`）。
    - `--state-mode-production-test`、`--bar-eraser-offscreen-test`（`Build\eraser-b\offscreen-results.log` 为 `[EraserVisual] failures=0`）、`--ui3-host-offscreen-test`（`checks=1144 failures=0`）、`--ui3-input-worker-test`、`--ui3-attribute-dirty-test`（`violations=0`）：退出码都是 0（日志在 `b3\` 下）。
    - 截图 `%TEMP%\inkeys-codex\plugin\shots\policy-annotation-denied-{selection,pen}.png`，已看过：选择态绘制灰显（小尺寸选择态本来就收起橡皮与几何）；画笔态硬笔选中、橡皮与形状灰显、清空可用。
  - 过程中的一次失误：第一次跑 `--plugin-host-test` 时 PowerShell 把两个参数拼成了一个，`Inkeys.exe` 按普通启动运行了约 5 分钟（构建目录里的配置，未开窗口自检之外的操作），已结束进程；它没有写 `main.json`，消费了插件目录里旧的 `.session-31208`（无影响），留下的 `.session-4000` 已删除（读过：无正在执行回调的插件，不会触发自动禁用）。
  - 未做或未验证：没有实机。真实主栏上的灰显与点击、Ctrl+Alt+X、PPT 自动接管跳过、白板内外切换、穿透与定格按钮、“更多”里的按钮、设置页打开画布调试都只有上面的自检与离屏样张；无界面全集按“只跑最小集合”没有跑；`--shape-tool-state-test` 没跑（未改形状状态逻辑）。
  - 取舍：橡皮面板“清空后回到画笔或形状”属于批注工具之间切换，被禁时清空照常、工具留在橡皮；三态互斥使被 `bar.button` 禁用的当前工具按钮只显示为禁用；画布调试借用的批注工具身份按“当前工具”算（与 Draw3 实际接收接触一致）；穿透与定格按钮在“进入批注”被禁时外观不变，只是点击无效（它们不是批注工具按钮）；没有组件 ID 的伴随按钮不属于 `bar.button`。
- **2026-12-14 Codex 复审处理**（报告原文 `research/codex-review-b.md`；逐条先用代码证实或证伪，再按主会话的处理要求做；未提交）
  1. 文件操作越出插件目录——**证实**（`Plugin.Catalog.cpp` 入口只查 `is_regular_file`，`.staged` 根与目标父目录不查，`Plugin.Settings.cpp` 取值文件不查且临时文件 `CREATE_ALWAYS`）。改：`Inkeys.Plugin.Catalog` 新增 `CheckContainedPath`（由 `ReadBarIconFile` 的逐级检查抽出，图标与设置声明改为复用它）；入口 DLL、`.staged` 根（`symlink_status`）、各目标路径、`Data\settings.json` 的读与写都过它；普通安装的插件目录本身是联接时扫描与暂存更新跳过（开发加载照旧允许）；临时文件改 `CREATE_NEW`，已存在时删掉它本身再建。
  2. 暂存更新部分失败后加载新旧混合——**证实**（逐个 `rename`，失败直接返回，宿主照常扫描加载）。改：先全部检查目标再动手；旧文件先改名为同目录 `<文件名>.staged-old`，任一步失败逐项回滚（新文件回 `.staged`、旧文件回原位、新建的空目录删掉）→ `Failed`，Warn，照常加载旧版本；回滚也失败 → 新结果 `RollbackFailed`，Error，新增 `Blocker::UpdateIncomplete`（`MarkIncompleteUpdates`，启动与后台扫描都标），本次不加载；成功后删备份。新增文案 `Reason.UpdateIncomplete`（20 个语言）。
  3. 内置插件 SEH 结束宿主——**证实**，按裁定**不改代码**：`design.md` 第 12 节与规范 3.8、第 4 节写成已接受的限制；原有文字没有“SEH 也被隔离”的说法，只把 3.8 “运行期出错照常隔离”限定为 C++ 异常。
  4. 退出等待后仍能调用插件代码、清理可能未完成——**证实**（`ThreadMain` 补排不看 `closed`；`NotifyStopped` 先 `exchange` 再撤销，主线程看到标志即跳过；宿主信息的三个只读入口、`QueryService`、`GetAbiVersion` 在 `closed` 后仍返回成功）。改：`Bootstrap` 在创建与启动回调前、`ThreadMain` 补排前、`RunLoop` 每次派发前查 `closed`；撤销抽成幂等的 `RevokeHostRegistrations`，`ShutdownRuntime` 对每个插件无条件再撤一次；上述五个入口 `closed` 后返回 `E_ABORT`。
  5. PPT 接管时序——**证实**（`IdtPlug-in.cpp` 前置检查之后 `ExitPptSlideShowAnnotationTool`，`IdtState.cpp` `ChangeStateModeToPptAnnotation` 锁内再判）。PptCOM 只有 `GetSlideShowAnnotationTool` / `ExitSlideShowAnnotationTool`，**没有恢复原工具的函数**，按要求不改代码，规范 3.9 记为已知窗口。
  6. 同名第三方详情可编辑内置设置——**证实**（详情页用 `item->id` 查取值表，同 ID 时就是内置插件已固定的那份；后台扫描只按 `BuiltinConflict` 过滤，异因阻止的同名目录、开发目录仍会登记）。改：占用判断改用 `FindBuiltinPlugin`（不区分大小写，与 `blocker` 无关），启动的开发目录与后台扫描都不为它登记设置；视图新增 `ViewItem::builtinIdTaken`，详情页“插件设置”页签只显示一行说明，新增文案 `Settings.BuiltinConflict`（20 个语言）。
  7. 正常退出遗留回调引用——**证实**（退出回调后直接 `return`，`CancelTimer` / `Remove` 排进 `releases` 的对象没有机会释放；启动、就绪回调返回失败同样）。改：新增 `ReleasePendingAfterStop`，在退出回调返回、就绪失败、启动失败三处，停止受理后在工作线程上释放待释放队列、未执行的回调与定时器的回调对象（只 `Release`）；隔离与超时照旧放弃。`abi.h` 规则 9 只改注释。
  8. 写设置失败后同值重试不写盘——**证实**（`WriteSetting` 只在 `changed` 时 `Flush`）。改：成功的 `Set*` 一律调 `Flush`（不脏时直接返回成功）。取舍：**不改返回值**——SDK 封装 `SetSetting*` 把失败解释为“值被拒绝”，改成 `ERROR_WRITE_FAULT` 会让插件误判，而本次只允许改 `abi.h` 注释；仍返回 `S_OK`、写 Warn，`abi.h` 注释与规范写明语义。
  9. 干净检出缺 SDK 头文件——**证实**，按要求不改；`handoff.md` 第 7 节原来没有这条，已补。
  10. ABI 版本结构——采纳：`abi.h` 注明 `InkeysPluginAbiVersion` 布局永久冻结，加 `#include <stddef.h>` 与尺寸、偏移的 `static_assert`；宿主 `Plugin.Runtime.cpp` 加同样的断言。没有改布局与版本号。
  11. SVG 复杂度——查了 vcpkg 里的 lunasvg 3.5.0：`Document::loadFromData` 没有深度、元素数之类的可配置上限，只有位图边长 32768 的内部硬上限，宿主按按钮尺寸指定光栅尺寸。没有现成参数可设，不改代码，规范第 4 节记为已知限制。
  - 无界面测试新增 `TestPathContainment`：`CheckContainedPath` 各情形、入口经联接、插件目录本身是联接（扫描跳过、开发加载可用）、`.staged` 是联接、目标经联接、旧清单被占用时的回滚与放开后应用、`MarkIncompleteUpdates`、`Data` 是联接时不读不写、遗留临时文件；符号链接临时文件那一项没有权限时跳过。回滚失败（`RollbackFailed`）本身没有单测：单线程里造不出“回滚那一步失败”。
  - 验证：`Debug | ARM64` 构建 `EXIT=0`，无改动文件的警告（`%TEMP%\inkeys-codex\plugin\review-fix\build-1.log`）；`InkeysHeadlessTests.exe --plugin-only` `[Plugin] failures=0`（`review-fix\plugin-only.log`）；`--plugin-host-test`（`b3\hosttest\example.hello`）28 项 PASS、`failures=0`、结束后 `Data` 为空（`review-fix\hosttest.log`）；故障场景：`fault-crash` 隔离（`0xC0000005 @ Hello.dll+…`）、`fault-shutdown-hang` 3 秒放弃、总耗时 7.4 秒，两者都只有预期的“退出回调按时完成”一项 FAIL（`review-fix\hosttest-crash.log`、`hosttest-hang.log`）；`fault-startup-throw` 启动回调返回失败、宿主照常运行，依赖插件正常启动的 13 项（含退出那一项）随之 FAIL（自检按正常路径设计，属预期，`hosttest-throw.log`）；`--no-window --setting-home-only` 退出码 0、无 FAIL（`review-fix\setting-home.log`）；`Scripts/i18n.ps1 sync` 与 `check` 通过。
  - 未做或未验证：没有实机；无界面全集没跑；`--state-mode-production-test`、`--bar-eraser-offscreen-test` 没跑（未改状态层与主栏）；检查与打开之间没有句柄级锁定（并发换路径的竞态不在威胁模型内）；进程在暂存替换途中被结束时不回滚。
- **2026-12-14 Codex 第二轮处理**（报告 `research/codex-review-b2.md`，核对第一轮；Trellis 当前任务已切到 `12-12-plugin-c-dotnet-sdk`，本轮仍记在这里；SDK 仓库本轮未动；未提交）
  1. 备份名撞真实文件、先删后移丢文件——**证实**（`<文件名>.staged-old` 不是保留名，且先无条件 `fs::remove`）。改：有要覆盖的旧文件时，首次改动前用 `fs::create_directory`（只在真的新建时为真）取得独占的 `.staged-backup-<进程号>-<计数>`，旧文件按相对路径移进去；不再删除任何预先存在的同名项；目标顶层以 `.staged` 开头（不区分大小写）或为 `.update-incomplete` 一律整批拒绝。
  2. 回滚失败只挡本次普通加载——**证实**（开发加载另走 `InspectPluginDirectory`，标记只在内存）。改：`RollbackFailed` 时写 `.update-incomplete`（内容为原因），`InspectPluginDirectory` 见到它就标 `UpdateIncomplete`（扫描与开发加载都经过这里，原因只留可打印 ASCII、最多 200 字节）；下一次 `Applied` 删掉标记；回滚失败时保留备份目录。内存里的 `MarkIncompleteUpdates` 保留作标记写不出时的兜底。
  3. 内置基准目录与 `plugin.json` 绕过联接检查——**证实**。改：`LoadBuiltinSettings` 查 `Inkeys\Plugin\<内置ID>`，是重解析点时写 Warn 并以空目录登记（取值文件留空，不读不写）；普通插件读 `plugin.json` 前先过 `CheckContainedPath`。开发加载允许基准目录为联接的规则不变。
  4. 关闭检查与调用之间的竞态——**证实**。只改一处：`CallbackThunk` 在 `Invoke` 返回后若已 `closed` 就不 `Release`。其余（检查后被挂起、加载线程被放弃后仍调 ABI 导出）不改，规范 3.4 写成“退出时刻的已知限制”。
  5. 通知可晚于关闭——**证实**，不改代码，同上记为已知限制（只多唤醒一次界面）。
  6. 失败路径被当成功——**证实**。改：暂存枚举不再 `skip_permission_denied`，循环后补查 `error`，有遗漏整批 `Rejected`；要新建的各级目录在 `create_directories` 之前记入回滚清单；回滚删目录、成功后删备份 / `.staged` / 标记失败经新参数 `warnings` 交给宿主各写一条 Warn；`Rejected` / `Failed` 记入视图新字段 `ViewItem::updateSkipped`，详情页给一条信息级提示（新增文案 `Detail.UpdateSkippedTitle`、`Detail.UpdateSkipped`，20 个语言），不改变插件状态。
  7. 恢复默认值时丢重试——**证实**（`!fs::exists(file, error)` 不区分不存在与查询失败）。改：只有 `exists` 无错且为假才走快速路径；查询出错按写盘失败恢复脏标记，由调用方写 Warn。
  8. `CheckContainedPath` 漏验后缀——**证实**。改：先把整条相对路径转 UTF-8 用 `IsSafeRelativePath` 校验，再逐级查状态。连带影响：暂存更新的相对路径也受 240 字节上限约束，超长的整批拒绝。
  - 无界面测试补充：缺失节点之后的非法段；插件自有的 `p.dll.staged-old` 在失败回滚与成功更新后都原样保留、不留备份目录；回滚删掉两级新建目录；占用 `.staged-backup-*` / `.STAGED2` / `.update-incomplete` 的更新整批拒绝；标记文件让扫描与直接检查都阻止、原因被清理，完整替换成功后标记删除；成功时 `warnings` 为空。没有覆盖：枚举遇到无权访问子目录（测试里造不出 ACL 拒绝）、`exists` 查询出错、内置基准目录为联接（`Host` 不在无界面工程里）。
  - 验证：构建 `EXIT=0`（`review-fix\build-3.log`；`build-2.log` 是一次测试变量重名的编译失败，已改名重建），改动文件无警告；`--plugin-only` `failures=0`（`plugin-only-2.log`）；`--plugin-host-test`（`b3\hosttest\example.hello`）28 项 PASS、`Data` 为空（`hosttest-2.log`）；`fault-crash` / `fault-shutdown-hang` 复跑结果与上一轮相同，各只有预期的一项 FAIL（`hosttest-crash-2.log`、`hosttest-hang-2.log`）；`--no-window --setting-home-only` 退出码 0、无 FAIL（`setting-home-2.log`）；`i18n.ps1 sync` / `check` 通过（`i18n-check-2.log`）。
  - 未做或未验证：没有实机；“内置插件目录是联接”与“回滚失败写标记”两条路径只经代码审读；内置插件路径服务按需建 `Data` 目录时仍不查基准目录（插件自己的路径，未在本轮要求内）。
- **2026-12-14 实机**：用户实测 Part A/B 全部通过。发现插件页第三方列表里出现“hickorytrail.islandcaller 无法加载：找不到或无法读取 plugin.json”——那是内置 IslandCaller 按需建的数据目录（只有 `Data`），被扫描当成第三方插件。修正：`CatalogEntry` 记 `manifestMissing`（目录里根本没有 `plugin.json`），`MarkBuiltinConflicts` 把同 ID 且没有清单的目录从列表去掉；有清单的同名目录仍显示“与内置插件同名”。无界面测试补用例；构建、`--plugin-only`、`--plugin-host-test` 通过；规范 3.8 补一句。
- **2026-12-14 去掉 IslandCaller 的周期探测**（用户裁定：IslandCaller 服务端管道处理很脆弱，只在点名时连接，按钮常亮可点）：删除每 3 秒的 `WaitNamedPipeW` 探测、探测定时器、`OnSettingChanged` 与按钮启用状态切换，删除设置项 `disable-when-offline`（`settings.json` 只剩点名人数；旧取值文件里的这一键读取时被忽略、下次写盘去掉）；详情页离屏样张与网站 `samples.md` 同步。

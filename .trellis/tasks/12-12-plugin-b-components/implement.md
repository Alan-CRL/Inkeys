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

## 步骤

- [x] **B0 PR 278 合入 dev 并挑拣到当前分支**（用户 2026-12-13 指定，先于规划批准执行）
  - PR 以合并提交方式合入 dev（合并提交 `0b1c3166`）。
  - `git cherry-pick 8851ee96`；冲突 5 个文件，另清理当前分支上 PR 未覆盖的 IslandCaller 1 引用。结果见“实施记录”。
- [ ] **B1 运行时补充**：`Runtime::PostEvent`、插件停止通知；无界面测试不涉及（运行时不在无界面工程里），用 `--plugin-host-test` 验。
- [ ] **B2 接口与 SDK 封装**：`abi.h` 升 0.2.0 并加三组接口；`plugin.hpp` 封装；宿主 `CheckAbi` 的版本常量随之更新；示例与模板重新生成。
- [ ] **B3 策略中心与拦截**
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
- [ ] **B8 示例、文档、规范**：Hello 扩充；SDK 三份新文档与设置 Schema；`plugin-host.md` 等规范更新；新增界面文字的 20 个语言。
- [ ] **B9 收尾**
  - `Debug | ARM64` 构建；无界面测试全量一次；`design.md` 第 10 节列出的产品自检。
  - `trellis-check` 只读检查，逐条核对后修正。
  - 把 IslandCaller 与 Hello 复制到 `Build\ARM64\Debug\Inkeys\Plugin\`，交用户实机。
  - 实机通过后提交；Codex 独立复审在最后做。

## 手工验收清单（对应 `prd.md` 的验收标准）

1. 启用 IslandCaller 插件并重启：组件页的组件库里出现它的按钮；加入主栏后桌面与白板主栏都显示；切换深浅色图标跟着变。
2. ClassIsland 里的 IslandCaller 开启 IpcLite：点按钮出现点名；关闭 ClassIsland 后几秒内按钮变灰（设置项开着时）；关掉该设置项后按钮可点，点了不卡界面，日志有一条警告。
3. Hello 的“点击回调睡眠”开关打开：点它的按钮后主栏照常可操作。
4. Hello 详情子页：九种设置项逐个显示与改动；重启后保留；日志里有每次改动与按钮项被点的记录。
5. Hello 的“禁用进入批注”开关：
   - 从选择或穿透开始：画笔、橡皮、形状等按钮变灰，Ctrl+Alt+X 无效，PPT 放映时不自动进入批注，穿透按钮不会带回批注。
   - 从画笔开始：可以继续画，可以改笔形、颜色、粗细；橡皮、形状等按钮变灰；点选择退出后不能再进入。
   - 两种情况下清空按钮都可用；白板不受影响；删掉开关文件或停用插件后恢复。
6. Hello 的“禁用某个内置按钮”开关：该按钮变灰、点击无效；恢复同上。
7. 停用 IslandCaller 并重启：主栏没有它的按钮；再启用并重启：按钮回到原位置。
8. 用升级前带旧 IslandCaller 组件的 `main.json` 启动：组件页没有残留的空位，配置里不再有那两个旧 ID。
9. 总开关关闭时：主栏、设置页、快捷键与现在一致。
10. IslandCaller 的详情页显示两位作者的名字，没有邮箱。
11. Hello 的 PNG 图标按钮正常显示，透明区域透出主栏底色。

## 回滚点

- B0 是单独一个提交，可单独回退。
- B1–B8 都未提交前，回退即丢弃工作区改动；SDK 仓库与 IslandCaller 仓库各自独立。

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

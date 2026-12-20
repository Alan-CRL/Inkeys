# Research: 主栏组件现状（为插件运行期注册主栏按钮、迁移 IslandCaller 做准备）

- **Query**: 内置组件怎么注册、点击怎么分发、是否显示由什么决定、主栏有几个实例、图标怎么来、按钮有哪些状态、IslandCaller / SecRandom 的全部代码位置、相关自检有哪些。
- **Scope**: internal（只读代码与 `.trellis` 文档；未构建、未运行、未联网）
- **Date**: 2026-12-13
- **基线**: 分支 `feature/plugin`，HEAD `6625df30`。行号按该提交。
- **标注**: 未特别说明的条目都是直接读到的代码事实；“推断”表示由代码事实推出、没有直接证据；“未找到”表示检索后没有命中；“判断”只出现在 2.4 与第 9 节。

## 路径简写

文中只写文件名加行号。文件名在仓库内唯一，所在目录如下。

| 文件名前缀 | 目录 |
| --- | --- |
| `Bar.*` | `Inkeys/Inkeys/UI/Bar/` |
| `UI3.*` | `Inkeys/Inkeys/UI/UI3/` |
| `Setting.cpp`、`Setting.ComponentEditor.*` | `Inkeys/Inkeys/UI/Setting/` |
| `Other.Config.*` | `Inkeys/Inkeys/Other/` |
| `ComponentActions.*` | `Inkeys/Inkeys/Business/` |
| `Helper.SecRandom.cppm`、`SecRandom.PipeIo.h` | `Inkeys/Inkeys/Helper/` |
| `Load.cppm` | `Inkeys/Inkeys/Load/` |
| `Plugin.*` | `Inkeys/Inkeys/Plugin/` |
| `Draw3.*` | `Inkeys/Inkeys/Drawing/Draw3/` |
| `IdtMain.cpp`、`IdtI18nKeys.g.h`、`Inkeys.rc`、`Inkeys.vcxproj`、`Inkeys.vcxproj.filters` | `Inkeys/` |
| `*_tests.cpp` | `InkeysHeadlessTests/` |
| `zh-CN.jsonc` 等 | `Inkeys/src/i18n/` |
| 规范 `*.md` | `.trellis/spec/native-desktop/` |

## 0. 与父任务调查的出入

父任务 `inkeys-current-state.md` 的 D11 结论仍然成立，行号有偏移，另有五处它没有写到、对本任务有影响的事实。

| 项 | 父文档 | 现在 |
| --- | --- | --- |
| `RegisterBuiltInComponents` | `Bar.Button.cpp:834-892` | 函数 `Bar.Button.cpp:834-963`，其中 `registerComponent` 是 `:841-892` |
| `RefreshLocalizedText` | `:1084-1145` | `Bar.Button.cpp:1070-1187` |
| `LoadLayoutLocked` | `:1462-1511` | `Bar.Button.cpp:1462-1565` |
| 设置页读布局与提交 | `Setting.cpp:5131-5140` | `Setting.cpp:5157-5168` |
| “插件初始化”块 | `IdtMain.cpp:3855-3864` | `IdtMain.cpp:3877-3888` |
| 主栏线程启动 | `IdtMain.cpp:4561-4588` | `IdtMain.cpp:4585-4594` |

父文档没有写到的事实（详见各节）：

1. 设置页的**组件库清单是写死的数组**，不读注册表（3.3）。
2. 白板主栏是**两个** `BarUISetClass`：交互树与渲染图，各自注册一遍；两者之间只传布局、按钮 ID 与悬停/按压请求（4.2）。
3. 16 个内置组件以“可多份”注册，布局里每个条目是原型的一份**克隆**，克隆时连 `clickFunc`、文字、图标一起拷走（1.2、4.1）。
4. 按钮的 PNG 图标路径存在，但产品代码里没有任何按钮使用它（5.4）。
5. 主栏的悬停提示只在小尺寸、鼠标悬停时出现，内容只有按钮名称（6.3）。

## 1. 内置组件怎么注册

### 1.1 入口

| 位置 | 内容 |
| --- | --- |
| `Bar.Button.cppm:211`、`Bar.Button.cpp:834-963` | `BarButtonSetClass::RegisterBuiltInComponents()` |
| `Bar.Button.cpp:841-846` | 内部 lambda `registerComponent(id, categoryName, settingsName, shortText, iconResource, action)` |
| `Bar.Button.cpp:848-849` | 该 ID 已注册则直接返回（重复调用无副作用） |
| `Bar.Button.cpp:851-859` | 新建 `BarButtonClass`：`twoTwo`、`hide=false`；文字初值为 `shortText`；背景形状 |
| `Bar.Button.cpp:862-869` | 图标：初始色 `IconPrimary`，`icon.InitializationFromResource(L"UI", iconResource)`；资源取不到（`svg` 为空）就 `delete` 并放弃注册 |
| `Bar.Button.cpp:870-884` | `clickFunc`：见第 2 节 |
| `Bar.Button.cpp:886-891` | `RegisterButton(id, obj, /*allowMultiple*/ true, Extension, /*defaultUserVisible*/ true, categoryName, settingsName)` |
| `Bar.Button.cpp:894-962` | 16 次调用，顺序与设置页分组一致 |
| `Other.Config.cppm:201-219` | 16 个 ID 常量 `Inkeys::BarComponentId::*` |

### 1.2 `RegisterButton` 与 `registrations`

`RegisterButton`（`Bar.Button.cpp:123-174`）：

- ID 规则：固定区必须以 `Inkeys.` 开头；扩展区必须是“点分、至少两段、不以 `Inkeys.` 开头”，唯一例外是 `Inkeys.Bar.Setting`（`:135-145`；判定函数 `Other.Config.cppm:320-352`）。`Inkeys.` 前缀的比较区分大小写（`Other.Config.cppm:322-323`），而插件 ID 的同名规则不区分大小写（`plugin-host.md:39`）。
- 取 `registrationMutex` 独占锁，重复 ID 拒绝（`:147-148`）。
- 实例策略 `actionsLive` 为假时清空 `clickFunc`（`:150`）。
- 写回按钮元数据：`id`、`only = !allowMultiple`、`baseSize`、`baseUserVisible`、`userVisible`、`closeMoreAfterAction`（`:151-156`）。
- 注册表接管裸指针（`shared_ptr`，`:157`），写入 `registrations` 与 `registrationOrder`（`:158-172`）。
- `RegisterLayoutMarker` 只接受 `Inkeys.Bar.MoreBoundary`（`:176-195`）。

容器：`unordered_map<std::string, BarButtonRegistrationClass> registrations` 与 `vector<std::string> registrationOrder`（`Bar.Button.cppm:259-260`）。后者保存注册顺序，因为前者遍历无序。

`BarButtonRegistrationClass` 各字段（`Bar.Button.cppm:122-135`）：

| 字段 | 含义 | 读取方 |
| --- | --- | --- |
| `id` | 注册键，也是布局里的 `Id` | 各处 |
| `button` | 原型按钮。不可多份的项直接把它放进运行列表；可多份的项只当克隆模板 | `Bar.Button.cpp:1477-1478, 1493` |
| `kind` | `EntityButton` 或 `LayoutMarker`（只有 `MoreBoundary`，`button` 为空） | `Bar.Button.cpp:1290` |
| `allowMultiple` | 布局里能否出现多份。内置组件、用户分割线、交界分割线为真 | `Bar.Button.cpp:1477`、`Bar.LayoutModel.cppm:136, 200` |
| `zone` | `FixedA1` / `Extension` / `FixedA2` | `Bar.Button.cpp:1287-1288` |
| `defaultSize` | 注册时按钮的尺寸。已注册条目在布局里的 `Size` 一律归一为它 | `Bar.Button.cpp:1289`、`Bar.LayoutModel.cppm:122` |
| `defaultUserVisible` | 注册时写死的默认显隐 | `Bar.Button.cpp:154-155` |
| `categoryName`、`settingsName` | 设置页分类名与条目名。语言切换时由 `RefreshLocalizedText` 重写 | **产品代码无读取方**；只有测试读（`Bar.EraserAttribute.Test.cpp:1974`） |
| `closeMoreAfterAction` | 在 More 面板里点击后是否先收起面板 | 实际读的是按钮上的同名字段（`Bar.Interaction.cpp:6637`） |

由注册表派生的目录：`GetLayoutCatalog()`（`Bar.Button.cpp:1280-1293`）产出 `ID → { zone, size, entity, allowMultiple, compactOnly }`（`Bar.LayoutModel.cppm:25-32`），布局模型的规范化与放置判定都用它。

### 1.3 组件 ID 的几种写法

| 写法 | 例 | 现在用在哪里 |
| --- | --- | --- |
| `Component.ShortcutButton.<组>.<名>` | `Component.ShortcutButton.RollCall.IslandCaller2` | **当前的主栏按钮 ID**：注册键（`Other.Config.cppm:201-219`）、`main.json` 里 `UI.Bar.ExtensionButtons[].Id`、设置页组件库条目（`Setting.cpp:5220-5235`）、旧开关导入的映射（`Other.Config.cpp:1312-1330`）、测试 |
| `component.shortcutButton.<组>.<名>` | `component.shortcutButton.rollCall.IslandCaller2` | **源码里已没有任何出现**（除 `.trellis` 外全仓检索 0 命中）。它是旧版内存结构 `setlist.component.shortcutButton.*` 的字段路径，只留在归档文档里：`.trellis/tasks/archive/2026-11/11-16-config-and-project-cleanup/design.md:24`、`.trellis/tasks/archive/2026-08/08-02-register-built-in-components-ui3/prd.md:12` |
| `UI.Bar.ShortcutButton.<组>.<名>` | `UI.Bar.ShortcutButton.RollCall.IslandCaller2` | `main.json` 里 16 个旧布尔开关（`Other.Config.cppm:585-612`），只在启动时导入一次，见 3.1 |

归档设计文档 `design.md:24` 的三列对应关系：旧 `deploy.json` 键 `Component.ShortcutButton.*` → 旧字段 `component.shortcutButton.*` → 新键 `UI.Bar.ShortcutButton.*`。旧 `deploy.json` 已不再读取（`IdtMain.cpp:3191`）。

### 1.4 是否只能在启动时注册一次

- `RegisterButton` 没有“只在初始化期”的限制，任何时候都能调用，有锁（`Bar.Button.cpp:147`）。
- 但注册之后**没有任何机制让它出现**：
  - 布局重载标志 `reloadPending` 只在 `ApplyBarLayout` 里置位（`Bar.Button.cpp:1385`），由渲染帧 `ConsumeLayoutReload` 消费（`Bar.Button.cpp:1417-1428`，调用点 `Bar.RenderLoop.cpp:10842, 11233`）。没有公开的“请求重载”入口。
  - `InitializeBarLayout` 已初始化过就直接返回（`Bar.Button.cpp:1313`）。
- **没有注销**：对 `registrations` / `registrationOrder` 只有插入，没有删除；检索 `registrations.erase`、`Unregister…Button` 等无命中。
- 各实例的注册时机不同，白板与预览实例是按需创建、按需注册的（第 4 节），所以“注册一次”在现状里本来就是“每个实例各一次”。

### 1.5 运行期增删一个组件要动的地方

| 环节 | 位置 | 现状 |
| --- | --- | --- |
| 写入注册表 | `Bar.Button.cpp:123-174` | 可用 |
| 从注册表删除 | — | 无此函数 |
| 触发布局重载（桌面） | `Bar.Button.cpp:1385, 1417-1428` | 只有 `ApplyBarLayout` 能触发 |
| 触发布局重载（白板交互树） | `Bar.Interaction.cpp:9182-9194` | 共享输入修订号变化时 `Load()`；修订号由 `NotifyHostedBarInputsChanged()` 递增（`Bar.Main.cpp:597-601`，已导出 `Bar.Main.cppm:2240`） |
| 触发布局重载（白板渲染图） | `Bar.RenderLoop.cpp:7669-7673` | 只在快照里的布局模型与已应用的不相等时 `LoadLayoutLocked`；仅注册表变化、模型相等时不会重载 |
| 触发重建（预览） | `Bar.ContentInstance.cpp:2815-2825` | 只在模型变化或实例未初始化时 `Rebuild` |
| 目录与设置页清单 | `Bar.Button.cpp:1280-1293`、`Setting.cpp:5217-5236` | 目录随注册表即时变化；设置页清单是静态数组 |
| 语言切换时的文字 | `Bar.Button.cpp:1083-1183` | 按 16 个内置 ID 逐个写死 |
| 设备丢失时清图标缓存 | `Bar.Button.cpp:1576-1596` | 遍历注册表与全部实例，新注册项自动覆盖 |
| 悬停/按压对账 | `Bar.Button.cpp:228-249`、`Bar.RenderLoop.cpp:589-598` | 遍历注册表与实例组，新注册项自动覆盖 |

删除时要特别留意的现有代码：`RefreshLocalizedText` 对实例组里每个 ID 调 `registrations.at(id)`（`Bar.Button.cpp:1179-1182`），注册项被删而实例还在时会抛异常。

### 1.6 线程与锁

锁（都在 `BarButtonSetClass` 内，每个主栏实例一套）：

| 锁 | 位置 | 保护 |
| --- | --- | --- |
| `registrationMutex`（`shared_mutex`） | `Bar.Button.cppm:255` | `registrations`、`registrationOrder` |
| `presentationMutex`（`recursive_mutex`） | `Bar.Button.cppm:180-181` | 运行列表、实例组、有效投影 |
| `layoutCommitMutex` | `Bar.Button.cppm:269` | 已提交布局快照 |
| `layoutApplyMutex` | `Bar.Button.cppm:276-277` | 串行化启动导入与编辑提交 |
| `moreSnapshotMutex` | `Bar.Button.cppm:267` | More 列表快照 |

已出现的加锁顺序：先 `presentationMutex` 后 `registrationMutex`（`Bar.Button.cpp:982-983` 进 `:1050-1053`；`:1072` 进 `:1083`；`:1457-1458` 进 `:1476`；`:1580-1581`）。`PublishExternalRenderSnapshot` 是 `externalSnapshotMutex` → `presentationMutex` → 注册（`Bar.RenderLoop.cpp:321-328`）。没有看到先取 `registrationMutex` 再取 `presentationMutex` 的路径。

线程：

| 实例 | 谁写注册表 | 之后谁读 |
| --- | --- | --- |
| 桌面 | 主栏初始化线程（`IdtMain.cpp:4591-4592` → `Bar.Initialization.cpp:184-186`），早于登记渲染回调（`:239`）与交互线程启动（`:247`）。此后唯一的写入是语言切换时 `RefreshLocalizedText` 在渲染线程上改分类名与条目名（`Bar.Button.cpp:1083-1183`，调用点 `Bar.RenderLoop.cpp:3449-3454`） | 共享渲染线程：`Load`、`GetLayoutCatalog`、设置页（`Setting.cpp:5157-5159`；`index.md:69` 写明主栏、翻页控件与设置共用唯一串行渲染线程）。任何调用 `UpdateRendering(true)` 的线程：`StateUpdate` 遍历注册表（`Bar.Main.cpp:487-505` → `Bar.Button.cpp:1050-1053`） |
| 白板交互树 | Draw3 绘制线程上构造并注册（`Draw3.DrawingController.cpp:33074` → `Draw3.WhiteboardControlsHost.cpp:282-294`） | UI3 交互 worker 上 `Load()` 与发布快照（`Bar.Interaction.cpp:9192-9198`） |
| 白板渲染图 | 首次 `RenderExternal` 时创建并注册（`Bar.RenderLoop.cpp:7502-7515`）。推断在 Draw3 绘制线程（调用链经 `Draw3.DrawingController.cpp:34470` 的 `controlsHost->Prepare`） | 同一线程 |
| 预览 | 设置页渲染线程（`Bar.ContentInstance.cpp:2328-2336`；`settings-component-editor.md:31` 起） | 同一线程 |

结论：没有哪一个线程“拥有”全部注册表；每个实例的注册表各由一把 `shared_mutex` 保护，从任意线程调用 `RegisterButton` 对容器本身是安全的。按钮对象内部的字段没有统一的锁，见 6.4。

## 2. 点击如何分发

### 2.1 路径（桌面主栏，主列表里的按钮）

1. 交互协程遍历 `buttonList.Snapshot()`，跳过不可见、分割线、`WidgetState::Disable` 的按钮（`Bar.Interaction.cpp:6791-6797`）。
2. 按下时记下布局代次（`:6815`）；等到明确的抬起且手势判为单击或双击（`:6836-6841`）。
3. 抬起时复核：按钮仍在当前活动列表、布局代次未变（`:6844-6845`）。
4. More 入口与清空按钮单独处理（`:6853-6872`）；其余走 `barUISet.DispatchButtonAction(*temp)`（`:6873-6877`）。
5. More 面板里的按钮走同一个函数（`:6603-6648`，分发在 `:6639-6640`），之前按 `closeMoreAfterAction` 先收起面板（`:6637-6638`）。
6. `DispatchButtonAction`（`Bar.Interaction.cpp:494-499`）：`clickFunc` 非空，且 `CanExecuteInputAction(button.id)` 通过，才调用 `clickFunc(*this)`。按钮 ID 被当作动作名传入准入检查。
7. `CanExecuteInputAction`（`:476-484`）：实例策略 `actionsLive` 为真；有动作身份时再过 `BarActionCurrent`（`:435-467`：未取消、路由未冻结、宿主键相同、场景匹配、动作代次相同、接触代次未过期）。
8. 组件的 `clickFunc`（`Bar.Button.cpp:870-884`）：
   - `Escape`、`AltF4`、`LockWorkStation` 直接调 `ExecuteBuiltInComponentAction(action)`。
   - 其余 13 个经 `owner.QueueComponentAction([action] { ExecuteBuiltInComponentAction(action); })`。
9. `QueueComponentAction`（`Bar.Interaction.cpp:2226-2231`）：
   - `actionsLive` 为假、动作为空、离屏 worker 活动时拒绝。
   - 非路由实例（桌面）：`QueueInteractionComponentAction`（`UI3.HostInput.cpp:343-349`）→ 主内容处理器的 `queueComponentAction`（登记于 `Bar.Interaction.cpp:2276`）→ `QueueMainInteractionComponentAction`（`:2207-2210`）→ `SubmitInteractionBusiness(…, Component)`。
   - 路由实例（白板）：直接 `SubmitInteractionBusiness(*this, …, Component)`。
10. `SubmitInteractionBusiness`（`:2082-2107`）：记下动作身份（`:2087-2092`）；队列上限 128、已请求停止则拒收组件动作（`:2094-2095`）；入队；没有在排空时提交一个系统线程池回调（`:2099`）。
11. `DrainInteractionBusinessQueue`（`:2039-2081`）：线程池线程，每轮建一个 STA（`:2047`）；先进先出；已请求停止时跳过组件动作（`:2059`）；执行前再核一次动作身份（`:2060`）；`try { job.action(); } catch (...) {}`（`:2061`）。
12. `ExecuteBuiltInComponentAction`（`ComponentActions.cpp:58-128`）。枚举 `BuiltInComponentAction` 在 `ComponentActions.cppm:5-23`。`SecRandomQuickDraw` 另起一条 `jthread`（`ComponentActions.cpp:31-52`）。

### 2.2 运行在哪个线程

| 代码 | 线程 |
| --- | --- |
| 命中、手势、`DispatchButtonAction`、`clickFunc` | UI3 交互 worker（桌面由 `Bar.Initialization.cpp:247` 的 `interactionThread` 进入 `BarUISetClass::Interact()`，`Bar.Interaction.cpp:9264-9282`；白板的路由输入由同一 worker 泵，`:9164-9205`） |
| `Escape` / `AltF4` / `LockWorkStation` 的动作体 | 同上（`Bar.Button.cpp:874-878`） |
| 其余内置动作体 | 系统线程池上的 STA 排空回调（`Bar.Interaction.cpp:2039-2081`） |
| SecRandom 管道调用 | `quickDrawThread`（`ComponentActions.cpp:41-46`） |

### 2.3 退出时的处理

- `ShutdownComponentActions`（`ComponentActions.cpp:130-142`）请求停止并等 `quickDrawThread`，由主栏线程收尾时调用（`Bar.Initialization.cpp:269`）。
- 排队中的组件动作在退出后不再启动（`Bar.Interaction.cpp:2058-2059`）。

### 2.4 改为投递给插件工作线程的接入点

事实：

- `clickFunc` 是随注册项绑定的闭包（`Bar.Button.cppm:86`），克隆按钮时一并拷贝（`Bar.Button.cppm:57-69`）。
- `DispatchButtonAction` 是主栏按钮点击的唯一汇聚点（`Bar.Interaction.cpp:494-499`，调用点只有 `:6640`、`:6875` 与测试）。
- 预览实例不会执行 `clickFunc`：注册时清空（`Bar.Button.cpp:150`），克隆时再清一次（`Bar.ContentInstance.cpp:437-445`），`CanExecuteInputAction` 也恒为假（`Bar.Interaction.cpp:479`）。
- 插件工作队列是 `Instance::queue`（`Plugin.Runtime.cpp:264-266`），项的种类只有 `Callback`、`Stage`、`Shutdown`（`:239-245`）。对外只有给插件自己用的 `TasksService::Post(IInkeysCallback*)`（`:740-765`）。`Plugin.Runtime.cppm:69-105` 的导出清单里没有“宿主按插件 ID 投递一个事件”的函数。
- `QueryService` 目前只认四个服务名：日志、路径、任务、宿主信息（`Plugin.Runtime.cpp:861-872`；SDK `abi.h:71-74`）。

判断：最贴合现有结构的接入点是**注册时写进按钮的 `clickFunc` 闭包**，闭包体只做一次入队（加锁、压入、唤醒），不执行插件代码。理由：它位于 `DispatchButtonAction` 的准入检查之后；预览实例自动不投递；克隆出的每份按钮都带着同一个闭包。它不需要经过 `QueueComponentAction`——那条线程池队列是给宿主自己执行 Shell/COM 动作用的。缺的是运行时一侧“向指定插件的队列投递一次组件点击”的内部入口，以及队列里对应的项种类。

## 3. 组件“是否显示”的来源

### 3.1 现在是布局列表，不是布尔值

- 布局字段：`UI.Bar.ExtensionButtons`（`Other.Config.cppm:562`），元素 `{ Id, Size, Visible }`（`Other.Config.cppm:193-199`；读写 `Other.Config.cpp:386-421`）。大、小尺寸共用。
- 序列里的 `Inkeys.Bar.MoreBoundary` 把它分成 B1（主栏上）与 More（更多面板里）两段（`Bar.LayoutModel.cppm:112-120`；写回 `:155-158`）。
- 一个组件显示的条件：布局里有它的条目且 `Visible` 为真（`Bar.Button.cpp:1507-1509`），并且运行时 `hide` 为假（`IsVisible()`，`Bar.Button.cppm:71-74`）。组件按钮的预设类型是 `None`，统一投影不会隐藏它（`Bar.MainContent.cpp:91`）。
- 16 个旧布尔 `UI.Bar.ShortcutButton.*`（`Other.Config.cppm:585-612`）只在启动时导入：
  - `InitializeBarLayout` 读 `GetLegacyBarComponents()`（`Bar.Button.cpp:1314`；`Other.Config.cpp:1332-1341`）。
  - `NormalizeBarLayoutForStartup` → `ImportLegacy`：前两个进 B1，其余进 More（`Bar.LayoutModel.cppm:290-321`）。
  - `ReplaceBarLayout(normalized, true, …)` 把 16 个开关清零（`Bar.Button.cpp:1329`；`Other.Config.cpp:1355-1357`），需要时写盘（`Bar.Button.cpp:1325, 1339`）。
  - 运行期其他地方不读这些开关：检索 `ShortcutButton` 只命中 `Other.Config.cpp:1336, 1357` 与测试。
- “恢复默认布局”时也会清这些开关（`Setting.cpp:5184`，`resetLegacy = true`）。

### 3.2 布局存在哪、怎么提交

| 位置 | 内容 |
| --- | --- |
| `Other.Config.cppm:561-565` | 五个字段：`FixedButtonsA1`、`ExtensionButtons`、`FixedButtonsA2`、`CompactFixedButtonsA1`、`CompactFixedButtonsA2` |
| `Other.Config.cpp:1303-1309, 1343-1359` | `GetBarLayout()`、`ReplaceBarLayout()` |
| `Bar.Button.cppm:269-273` | 桌面实例的已提交快照 `committedLayout`、`committedSizeLayouts` |
| `Bar.Button.cpp:1342-1352` | `ReadBarLayout()`：返回当前尺寸档的模型 |
| `Bar.Button.cpp:1354-1389` | `ApplyBarLayout(expected, next, resetLegacy)`：核对 `expected`、规范化、替换内存配置、发布快照、置 `reloadPending`；**不写盘**，返回 `Applied / Unchanged / Stale` |
| `Setting.cpp:5162-5168` | 设置页提交：`Applied` 后 `QueueConfigWrite()` |

### 3.3 设置里的组件页如何列出可用组件

- 页面入口 `Setting.cpp:5116-5121`，预览块由 `ComponentEditor::Draw` 画。
- 布局与目录都取自**桌面实例**：`DesktopBarInstance().barButtonSet.ReadBarLayout()` 与 `GetLayoutCatalog()`（`Setting.cpp:5157-5159`；预览宿主同样，`Setting.ComponentEditor.cpp:397-415`）。
- **组件库清单是写死的**：局部数组 `entries[]`（`Setting.cpp:5207-5236`），每项是 ID、分组号（等于页签下标）、图标字体的字形、标题、短说明、完整说明、前置条件说明的多语言键。页签名也是写死的，其中 `"IslandCaller"`、`"SecRandom"`、`"NamePicker"`、`"ClassIsland"` 是字面量（`Setting.cpp:5273-5274`）。
- 它不读注册表里的 `categoryName` / `settingsName`，也不调用 `GetExtensionRegistrations()`。后者在产品代码里没有调用方，只被测试使用（`Bar.AttributeDirty.Test.cpp:959`、`Bar.Presentation.Test.cpp:746`）。
- 卡片上的图标是图标字体字形（`Setting.cpp:5295`），不是组件自己的 SVG。
- 操作：
  - 是否已加入：看 B1 / More 里有没有该 ID，含隐藏项（`Setting.cpp:5239-5248`）。
  - “+”：`AutoAdd`（`Setting.cpp:5261`；`Bar.LayoutModel.cppm:280-288`，B1 里已有两个以上扩展项就进 More，计数包含未注册的项）。
  - 垃圾桶：`RemoveAllOf`（`Setting.cpp:5259`；`Bar.LayoutModel.cppm:263-270`）。
  - 拖动：`BeginLibraryDrag(entry.id, …)`（`Setting.cpp:5264-5268`），之后由预览宿主接管；浮起的按钮由预览实例按 ID 从它自己的注册表克隆（`Bar.ContentInstance.cpp:2403-2411`）。
- 排序、移入移出 More、删除：在预览里拖放，经 `Move / Insert / Remove` 生成模型，再 `ApplyBarLayout`（`Setting.ComponentEditor.cpp:758`；规则见 `settings-component-editor.md:54-90`）。
- 尺寸：已注册条目在布局里的 `Size` 恒被归一为注册默认（`Bar.LayoutModel.cppm:122`；`configuration-i18n-and-assets.md:289`）。界面大小档（大 / 小）是另一回事，由 `BarSizeMode` 决定，两档各有自己的 A 区、共用 B 区。

### 3.4 布局里出现未知组件 ID 时

| 环节 | 位置 | 行为 |
| --- | --- | --- |
| 读配置 | `Other.Config.cpp:390-411` | 任意非空字符串 `Id` 都能解码 |
| 规范化 `FromConfig` | `Bar.LayoutModel.cppm:121-138` | 不符合扩展 ID 格式的丢弃（`:134`）；**未注册但格式合法的保留**，`Size` 归为 `twoTwo`（`:122`）；已注册但不是实体、不在扩展区、或单例重复的丢弃（`:135-136`） |
| 装载运行列表 | `Bar.Button.cpp:1475-1476` | 查不到注册就跳过，不渲染 |
| 预览重建 | `Bar.ContentInstance.cpp:2460-2461` | 同样跳过，该槽位没有按钮，因而没有命中、不能抓起 |
| 放置判定 `CanPlace` | `Bar.LayoutModel.cppm:196-205` | 来自组件库且目录里没有该 ID：`CannotInsert`（`:198`）；已在布局里的未知项允许移动 |
| 删除 | `Bar.LayoutModel.cppm:253-270` | 只看 ID 格式，可以删 |
| 设置页组件库 | `Setting.cpp:5217-5236` | 清单里没有它，界面上没有单独移除它的入口；“恢复默认布局”会清掉（`Setting.cpp:5184`；`Bar.LayoutModel.cppm:64-76`） |
| 写回 | `Bar.Button.cpp:1369-1371` | 提交时再次规范化，未知项原样带回 |

规范原文：`configuration-i18n-and-assets.md:290`（“未知/已卸载插件 ID 永久保留且不渲染”）、`:329`、`:337`。现有用例：`absent.plugin`（`Bar.EraserAttribute.Test.cpp:758`）、`missing.sample`（`config_metadata_tests.cpp:228-234`）。

## 4. 主栏有几个实例

### 4.1 四个 `BarUISetClass`

策略定义在 `Bar.MainLayoutPolicy.cppm:19-39`。

| 实例 | 策略 | 创建 | 注册调用 | 布局来源 |
| --- | --- | --- | --- | --- |
| 桌面主栏 | `Desktop()`：`actionsLive = true` | 静态对象 `desktopBar`（`Bar.Main.cpp:563-568`） | `Bar.Initialization.cpp:184-186`，随后 `InitializeBarLayout()` | 自己的已提交快照（`Bar.Button.cpp:1342-1352`） |
| 白板主栏·交互树 | `Whiteboard()`：`actionsLive = true` | `WhiteboardControlsHost::State::owner`（`Draw3.WhiteboardControlsHost.cpp:55`）。宿主对象随白板控件登记创建与销毁（`Draw3.DrawingController.cpp:33047-33074`） | `Draw3.WhiteboardControlsHost.cpp:292-294`，没有 `InitializeBarLayout()` | `Load()` 找不到已提交快照，回落到 `FromConfig(config.GetBarLayout(), 自己的目录)`（`Bar.Button.cpp:1455-1456`） |
| 白板主栏·渲染图 | 同上 | 首次 `RenderExternal` 时新建（`Bar.RenderLoop.cpp:7502-7515`） | `Bar.RenderLoop.cpp:7512-7513` | 交互树发布的快照里的 `layout`（`Bar.RenderLoop.cpp:334-336, 7669-7673`） |
| 组件页预览 | `Preview()`：`actionsLive = false` | `BarContentInstance::State::owner`（`Bar.ContentInstance.cpp:2248-2251`） | `Bar.ContentInstance.cpp:2331-2335` | 设置宿主每帧比较后 `SetLayout`（`Setting.ComponentEditor.cpp:147-176`；`Bar.ContentInstance.cpp:2815-2825`） |

另有一处兜底注册：`PublishExternalRenderSnapshot` 发现实例还没初始化时补做（`Bar.RenderLoop.cpp:323-328`）。

### 4.2 按钮对象是各自一份还是共享

- **实例之间完全不共享**：每个 `BarUISetClass` 有自己的 `barButtonSet`、注册表与按钮对象。
- **同一实例内**：
  - 不可多份的注册项（固定按钮、设置按钮）：运行列表里直接放注册对象（`Bar.Button.cpp:1478`）。
  - 可多份的注册项（16 个内置组件、用户分割线）：布局里每个条目是一份克隆，`state` 指向克隆自己的 `localState`（`Bar.Button.cpp:1477, 1491-1495`）。同段同 ID 的一组在数量、位置、显隐都不变时复用旧实例，否则整组换新（`:1482-1486`）；被换下的实例进退休列表，等下一帧成功呈现后释放（`:1499-1502, 1567-1574`）。
  - 预览：另有自己的 `entries` 与 `singletons`，全部是克隆，克隆时清掉 `clickFunc`（`Bar.ContentInstance.cpp:437-445, 2397-2411`）。
- **白板交互树到渲染图**只传 `BarExternalSnapshot`：布局模型、每个按钮的 `id` 与悬停/按压请求、工具状态、呈现环境等（`Bar.RenderLoop.cpp:305-312, 329-427`）。施加时按“列表、下标、ID”对齐（`:444-454`）。**不传**按钮文字、图标与 `WidgetState`：渲染图用自己注册表里的原型，再用快照带来的环境重新投影（`Bar.RenderLoop.cpp:7654-7656`；`Bar.Button.cpp:1013`）。

### 4.3 新增一个组件，每个实例里要做什么

1. 在该实例上 `RegisterButton`（否则装载与重建都跳过它）。
2. 让该实例重新装载布局，各自的触发方式见 1.5 的表。
3. 布局里要有这个 ID：已保存的布局里有，或经 `AutoAdd` / 拖入加进去（加入只需对桌面实例提交一次，其余实例读同一份配置或快照）。

白板实例是进入白板时才创建的，离开时销毁（`Draw3.DrawingController.cpp:33069-33074`）；预览实例首次进入组件页时才初始化。所以“已注册的扩展组件清单”必须在实例之外另有存放处，实例创建时再取。现状里没有这样的存放处。

## 5. 图标

### 5.1 资源名如何变成位图

| 步骤 | 位置 | 内容 |
| --- | --- | --- |
| 资源登记 | `Inkeys.rc:474-504` | `COMPALTF4  UI  "src\\UI\\compAltF4.svg"` 等；资源类型是 `UI`，名字大写 |
| 工程登记 | `Inkeys.vcxproj:1473-1488`、`Inkeys.vcxproj.filters:3320-3332` 一带 | `<None Include="src\UI\comp*.svg" />` |
| 取资源 | `Load.cppm:38-57` | `FindResourceW(NULL, 名字, L"UI")` → 整段读成 `std::string` |
| 进图元 | `UI3.Primitive.cpp:267-273, 261-266, 503-510` | `InitializationFromResource` → UTF-8 转 UTF-16 → `InitializationFromString` → 存进 `svg`，清缓存，解析一次取固有宽高（`CalcWH`，`:716-737`，lunasvg） |
| 取不到 | `UI3.Primitive.cpp:272`、`Bar.Button.cpp:864-868` | 记日志；组件注册被放弃 |

### 5.2 着色、深浅色、缩放、缓存

- **着色**：光栅化前把 SVG 文本里的占位色 `rgba(10,0,7,0)` 替换成 `color1`、`rgba(9,0,2,0)` 替换成 `color2`（`UI3.Primitive.cpp:547-596`；说明 `UI3.Primitive.cppm:371-375`）。没有给 `color1` 时占位色保持全透明（`bar-icons.md:43`）。
- **颜色由谁定**：注册时初值是 `IconPrimary`（`Bar.Button.cpp:839, 862`）。之后每次布局目标写入时按状态重定：选中用 `Accent`，否则 `IconPrimary`；禁用时内容不透明度降到 `DisabledContentOpacity`（`Bar.MainContent.cpp:303-307, 352-353`；`UI3.Button.cpp:170-232`）。深浅主题切换改变的是主题色表，图标随 `color1` 的新目标重新光栅化。
- **光栅化**：`UiSVGClass::CacheBitmap`（`UI3.Primitive.cpp:511-681`）用 lunasvg 按“DIP × 帧缩放”的像素尺寸渲染成 BGRA 位图，再建 D2D 位图。
- **缓存失效条件**（`UI3.Renderer.cpp:2255-2302`）：设备代次变化、颜色变化、外观键变化、静止时尺寸变化、动画中放大超过阈值。
- **尺寸**：由按钮布局种类统一设定（`Bar.MainContent.cpp:340-348`）。
- **设备丢失**：`ResetIconCaches` 清注册对象、全部实例、退休实例、交界线与 More 的位图缓存，保留 SVG 文本（`Bar.Button.cpp:1576-1596`，调用点 `Bar.Main.cpp:89-96`）。
- **运行期换图标**：`BarButtonClass::TransitionContent(iconResourceName, label, …)` 只接受资源名，走 `icon.TransitionToResource(L"UI", …)`（`Bar.Button.cpp:68-83`）。图元层另有 `TransitionToString`（`UI3.Primitive.cpp:291-317`）。
- 图标设计约束（单色占位色、24×24 画布、禁止写死颜色等）：`bar-icons.md:14-24`。

### 5.3 是否已有从磁盘文件加载的途径

- **没有**。检索 SVG / PNG 的文件读取（`stbi_load(`、按路径读 `.svg` 等）在产品代码里无命中。
- 已有的非资源入口：
  - `UiSVGClass::InitializationFromString(wstring)`（`UI3.Primitive.cpp:261-266`）。
  - `UiPNGClass::InitializationFromMemory(data, size)`（`UI3.Primitive.cpp:750-804`，stb_image 解码成预乘 BGRA）。
  - 两者目前只被测试调用（`Draw3.D2DInteropTest.cpp:100, 106`；`Bar.EraserAttribute.Test.cpp:2555` 等）。

### 5.4 PNG 路径的现状

- 按钮上有 `pngIcon` 与 `iconKind`（`UI3.Button.cppm:117-121`），克隆时一并拷贝（`:97-99`）。
- `iconKind == Png` 时绘制改用 `pngIcon`，位置、尺寸、透明度沿用 `icon` 的动画值（`UI3.Button.cpp:478-489`）；脏区采样（`UI3.VisualDirtySampler.cppm:218-254`）、缓存清理（`Bar.Button.cpp:1594`）都有分支。
- **产品代码里没有任何地方把 `iconKind` 设为 `Png`**：检索只命中比较，没有赋值。规范也写明“PNG 路径当前无内置使用者但保留”（`configuration-i18n-and-assets.md:267`）。
- PNG 没有着色：`UIRendering::Png` 只乘不透明度（`UI3.Renderer.cpp:2354-2370` 起），不会随主题或选中态变色。

### 5.5 要支持“图标来自插件目录里的 SVG / PNG 文件”需要动的地方

- `registerComponent` 的参数是资源名（`Bar.Button.cpp:845, 863`）。`RegisterButton` 接收的是已经构造好的按钮，本身不关心图标来源（`Bar.Button.cpp:123-131`）。
- 读文件这一步目前不存在，需要新增；读盘不能发生在渲染线程（`plugin-host.md:109, 141`）。
- 每个实例各自持有一份 SVG 文本或 PNG 解码像素（克隆也各拷一份）：图标数据要能交到四个实例手里，且白板、预览实例是后创建的。
- SVG 若不使用占位色就不会跟随主题与选中态（`bar-icons.md:42`）；PNG 完全不着色。
- 预览里对带样式的预设按钮会用资源名重新初始化图标，但组件按钮不走这个分支（`Bar.ContentInstance.cpp:2352-2383`）。
- 运行期换图标的 `TransitionContent` 只认资源名（`Bar.Button.cpp:78-79`）。
- 清单里的相对路径须过 `IsSafeRelativePath`，并按 UTF-8 显式转成路径（`plugin-host.md:42`）。

## 6. 按钮状态

### 6.1 有哪些可视状态

| 状态 | 表示 | 位置 |
| --- | --- | --- |
| 普通 / 禁用 / 选中 | `WidgetState { None, Disable, Selected }` | `UI3.Button.cppm:30-35` |
| 按下 | `WidgetEmphasize::Pressed`（`Hover` 一项标为废弃） | `UI3.Button.cppm:36-41` |
| 悬停 | `hoverStage { None, Showing, Fading }` | `UI3.Button.cppm:52-57, 114` |
| 用户显隐 / 运行时隐藏 | `userVisible`、`hide`，统一经 `IsVisible()` | `Bar.Button.cppm:71-74, 93-95` |
| 文字标签 | `name`（`UiWordClass`） | `UI3.Button.cppm:117` |
| 图标 | `icon` / `pngIcon` + `iconKind` | `UI3.Button.cppm:118-121` |
| 角标 | `badge`（可选，须在发布给渲染线程前挂好） | `UI3.Button.cppm:65-79, 123-124` |
| 尺寸 | `size`（有效值）与 `baseSize`（基准值） | `UI3.Button.cppm:106`、`Bar.Button.cppm:88-89` |

状态对象：`state` 指针指向 `localState` 或外部的 `ButtonStateClass`（`UI3.Button.cppm:126-127`）。克隆出的组件按钮用自己的 `localState`（`Bar.Button.cpp:1494`）。

### 6.2 由谁设置

- **主栏按钮的尺寸、隐藏、`WidgetState` 只有一个写入口**：`ApplyMainPresentationLocked` 里的 `apply`（`Bar.Button.cpp:1040-1049`），对注册表里的全部按钮、全部实例、交界线、More、穿透、调试按钮逐个执行（`:1050-1059`）。它调用 `ResolveMainBarPresentation(preset, baseSize, input)`（`Bar.MainContent.cpp:24-96`），按预设类型分支；**组件按钮的预设是 `None`，落入默认分支，结果恒为 `WidgetState::None`**（`:33, 91`）。每次 `StateUpdate` 都会重写一遍，外部直接写 `state` 会被覆盖。
- 触发时机：`UpdateRendering(true)`（`Bar.Main.cpp:487-505`）、`Load()`（`Bar.Button.cpp:1451-1460`）、语言切换（`Bar.Button.cpp:1185-1186`）、白板渲染图施加快照（`Bar.RenderLoop.cpp:7652-7693`）。
- 预览有自己的同构写入口（`Bar.ContentInstance.cpp:2528-2535`）。
- 状态到视觉：`ApplyMainBarButtonTargets` 读 `state` 决定禁用与选中（`Bar.MainContent.cpp:303-307`），再 `RetargetButtonInteractionVisual`（`:352-353`；`UI3.Button.cpp:170-232`）：选中用强调色并显示选中底，禁用降低内容不透明度。
- 禁用对输入的影响：命中循环直接跳过禁用按钮（`Bar.Interaction.cpp:6606, 6797, 5972, 5993`）；命中快照与悬停也排除（`Bar.Button.cpp:1897-1903`、`Bar.RenderLoop.cpp:5432`）。
- 按下与悬停：交互线程只写请求，渲染线程帧首对账（`Bar.Button.cppm:102-105`；`Bar.RenderLoop.cpp:584-598`）。
- 其他面板里的按钮各自写状态，不经过上面的入口（如 `Bar.GeometryAttribute.cpp:1033`、`Bar.ConstructionPrompt.cpp:229`）。

### 6.3 是否已有“禁用并显示原因”的提示

- **没有**。
- 主栏唯一的悬停提示（`UpdateMainBarHoverHint`，`Bar.MainContent.cpp:526-567`）：
  - 只在小尺寸档、鼠标悬停时出现（`:532`；发布端 `Bar.Interaction.cpp:5635-5639`），触摸与大尺寸都不出现。
  - 文字只有两种来源：属性面板给的文字，或按钮名称 `name.content.GetTar()`（`:536-538`）。
  - 命中包含选中与禁用的按钮（注释 `Bar.Interaction.cpp:5629-5630`），但显示的仍只是名称。
  - 延时 0.5 秒，最大文字宽度 240 DIP（`Bar.Metrics.cppm:254, 266`）。
- 小尺寸档的 1×1 按钮不显示文字（`Bar.MainContent.cpp:360`），名称只能从悬停提示看到。
- 其他带文字的浮层都是专用的：绘制面板里“批注不可用”的说明弹层（`Bar.RenderLoop.cpp:3464-3467`）；状态指示器 `PublishStatusIndicator`（`Bar.Main.cppm:2250`；规格 `Bar.StatusIndicatorModel.cppm:19-40`，种类是固定枚举：放映、超级置顶、新版本、调试）。

### 6.4 运行期改按钮文字与 `RefreshLocalizedText`

- 立即换字：`UiWordClass::SetStringImmediate`（`UI3.Primitive.cpp:944-963`），撤销在途的内容过渡并直接替换。
- 带过渡换字：`TransitionToString`（`UI3.Primitive.cpp:909-936`），先缩小淡出、在中点换字、再回弹。
- 图标与文字一起换：`BarButtonClass::TransitionContent`（`Bar.Button.cpp:68-83`），固定按钮（选择、绘制、橡皮、图形、白板、穿透）按状态切换时使用（`Bar.Button.cpp:1064-1068, 1189-1254`）。
- `RefreshLocalizedText`（`Bar.Button.cpp:1070-1187`）：
  - 取 `presentationMutex`（`:1072`）；固定按钮按预设逐个 `SetStringImmediate`（`:1074-1081`）。
  - 取 `registrationMutex` 独占锁（`:1083`）；对 16 个内置组件 ID **逐个写死**地更新分类名、条目名与原型文字（`:1084-1178`）。不遍历注册表，不认识其他 ID。
  - 把每个克隆实例的文字同步为其原型的文字（`:1179-1182`，`registrations.at(id)`）。
  - 最后带“立即换字”标志重做一次状态投影（`:1185-1186`）。
- 触发：渲染帧里 `RefreshLocalizedTypography()` 返回真（语言修订号变化）时才调用（`Bar.RenderLoop.cpp:3449-3454`；`UI3.Renderer.cpp:245-251`）。桌面每帧检查（`Bar.RenderLoop.cpp:10849`），白板渲染图每帧检查（`:7746`），预览在语言变化时经 `PreparePrototypes` 调用并逐个刷新克隆的标签（`Bar.ContentInstance.cpp:2336, 3395-3405`）。
- 因此“原型换字后同步到克隆”这一步只在语言切换时发生。平时只改原型的文字，已经在布局里的克隆不会跟着变；要改就得连克隆一起改（克隆在 `instances` 里，`Bar.Button.cppm:281-288`）。
- 文字宽度：按钮标签有按槽位宽度缩字号的逻辑，测试断言 16 个组件在 20 种语言下都放得进槽位（`Bar.EraserAttribute.Test.cpp:1966-1980`）。

## 7. IslandCaller 与 SecRandom 的全部代码位置

### 7.1 组件注册与动作

| 位置 | 内容 |
| --- | --- |
| `Other.Config.cppm:210-214` | ID 常量 `IslandCaller1`、`IslandCaller2`、`SecRandom1`、`SecRandom2`、`SecRandom2Compat` |
| `Bar.Button.cpp:926-945` | 五次 `registerComponent`：图标依次为 `compRollCallRandom`、`compRollCallSingle`、`compRollCallQuick`、`compRollCallQuick2`、`compRollCallQuickCompat`；动作依次为 `IslandCaller`、`IslandCallerSimple`、`SecRandomDirect`、`SecRandomQuickDraw`、`SecRandomQuickDrawCompat`；栏内文字都是 `RollCallLabel` |
| `Bar.Button.cpp:1125-1154` | `RefreshLocalizedText` 里对应的五段 |
| `ComponentActions.cppm:14-18` | 五个枚举值 |
| `ComponentActions.cpp:100-105` | `classisland://plugins/IslandCaller/Run`、`classisland://plugins/IslandCaller/Simple/1` |
| `ComponentActions.cpp:106-114` | `secrandom://direct_extraction`；`OpenSecRandomQuickDrawAsync()`；`secrandom://roll_call/quick_draw` |
| `ComponentActions.cpp:12, 16-19, 31-52, 130-142` | SecRandom 管道调用的线程与停止 |
| `Helper.SecRandom.cppm`（全文件，355 行） | 命名管道客户端；默认管道名 `SecRandom.secrandom`（`:22`）；导出 `Inkeys::SecRandom::OpenQuickDraw`（`:295` 起） |
| `SecRandom.PipeIo.h`（全文件） | 可取消的管道读写与操作登记表 |
| `Inkeys.vcxproj:494, 1034`、`Inkeys.vcxproj.filters:531, 2147` | 上面两个文件的工程登记 |

同一分组里的 `NamePicker`（`Bar.Button.cpp:946-949`，`namepicker://`，`ComponentActions.cpp:115-117`）与三个 ClassIsland 组件（`Bar.Button.cpp:951-962`，`ComponentActions.cpp:118-126`）不在本题范围，但与 IslandCaller 共用栏内文字键与分类键，见 7.4。

### 7.2 配置键

| 位置 | 内容 |
| --- | --- |
| `Other.Config.cppm:599-606` | `UI.Bar.ShortcutButton.RollCall.{IslandCaller1, IslandCaller2, SecRandom1, SecRandom2, SecRandom2Compat, NamePicker}`，旧布尔开关 |
| `Other.Config.cpp:1321-1325` | 旧开关到组件 ID 的映射（`VisitLegacyBarComponents`） |
| `main.json` 的 `UI.Bar.ExtensionButtons` | 用户布局里以 ID 字符串出现（运行期数据，不在源码里） |

### 7.3 设置页

| 位置 | 内容 |
| --- | --- |
| `Setting.cpp:5227-5231` | 组件库里的五个条目：分组 3（IslandCaller）与 4（SecRandom），字形 `\ue716` |
| `Setting.cpp:5273-5274` | 页签名字面量 `"IslandCaller"`、`"SecRandom"` |

设置页没有针对这五项的独立开关；“开关”即组件库条目上的加入 / 移除键。

### 7.4 图标资源

| 资源 | SVG 文件 | `Inkeys.rc` | `Inkeys.vcxproj` | `.filters` | 使用者 |
| --- | --- | --- | --- | --- | --- |
| `compRollCallRandom` | `Inkeys/src/UI/compRollCallRandom.svg` | `:488` | `:1480` | `:3320` | 仅 IslandCaller1（`Bar.Button.cpp:928`） |
| `compRollCallSingle` | `Inkeys/src/UI/compRollCallSingle.svg` | `:490` | `:1481` | `:3323` | 仅 IslandCaller2（`Bar.Button.cpp:932`） |
| `compRollCallQuick` | `Inkeys/src/UI/compRollCallQuick.svg` | `:492` | `:1482` | `:3326` | 仅 SecRandom1（`Bar.Button.cpp:936`） |
| `compRollCallQuick2` | `Inkeys/src/UI/compRollCallQuick2.svg` | `:494` | `:1483` | `:3329` | 仅 SecRandom2（`Bar.Button.cpp:940`） |
| `compRollCallQuickCompat` | `Inkeys/src/UI/compRollCallQuickCompat.svg` | `:496` | `:1484` | `:3332` | 仅 SecRandom2Compat（`Bar.Button.cpp:944`） |

**`compRollCallSingle` 没有被别的组件使用**：全仓检索该名字只命中上表四处与 `Bar.Button.cpp:932`，另有规范 `bar-icons.md:34` 的映射表。五个图标都是一对一。规范还规定“每个行为一个专属图标，禁止跨行为复用”（`bar-icons.md:26`）。这些资源以字符串名引用，`resource.h` 里没有对应的数字 ID。

### 7.5 多语言键

键定义在 `IdtI18nKeys.g.h`，简体中文原文在 `zh-CN.jsonc`，共 20 个语言文件（`Inkeys/src/i18n/*.jsonc`），另有快照 `Scripts/i18n.zh-CN.snapshot.jsonc`（同名键 `:119, 1530-1592`）。

| 键 | `IdtI18nKeys.g.h` | `zh-CN.jsonc` | 共用情况 |
| --- | --- | --- | --- |
| `UI/Bar/Components/RollCallLabel` | `:122` | `:119` | 栏内文字，IslandCaller 两项、SecRandom 三项、NamePicker **共用** |
| `SettingsUI/Component/RollCallSection` | `:1533` | `:1530` | 注册表分类名，同上六项共用 |
| `IslandCaller1Title`、`IslandCaller2Title` | `:1542-1543` | `:1539-1540` | |
| `SecRandom1Title`、`SecRandom2Title`、`SecRandom2CompatTitle` | `:1544-1546` | `:1541-1543` | |
| `IslandCallerRequirement` | `:1551` | `:1548` | IslandCaller 两项共用 |
| `SecRandomUrlRequirement`、`SecRandomIpcRequirement` | `:1552-1553` | `:1549-1550` | |
| `IslandCaller1Short` / `Description`、`IslandCaller2Short` / `Description` | `:1586-1589` | `:1583-1586` | |
| `SecRandom1…`、`SecRandom2…`、`SecRandom2Compat…` 的 `Short` / `Description` | `:1590-1595` | `:1587-1592` | |

改动文案后要跑 `pwsh -ExecutionPolicy Bypass -File Scripts/i18n.ps1 sync` 与 `check`（`plugin-host.md:148`）。

### 7.6 测试里的引用

| 位置 | 内容 |
| --- | --- |
| `Bar.EraserAttribute.Test.cpp:1945-1980` | 新建一个注册表、调 `RegisterBuiltInComponents()`，逐个语言断言 16 个 ID（含 `:1956-1960` 这五个）都注册成功，文字、分类名、条目名正确，文字放得进槽位 |
| `Bar.Presentation.Test.cpp:658-665` | 夹具默认值：把 16 个旧开关逐个置假（`:662-664` 是点名器一组） |
| `bar_layout_model_tests.cpp:265-288` | 旧开关导入：16 个 ID 的列表（`:269-270`） |
| `config_metadata_tests.cpp:193-234` | 旧开关逐项映射到稳定 ID（`:202-206`）；按 `Component.ShortcutButton.` 前缀拆出 JSON 字段（`:215-219`） |
| `setting_design_tests.cpp:8318-8400` | 组件页多语言排版：行文案表（`:8326-8328`）与组件库文案表（`:8383-8387`） |
| `ui3_input_tests.cpp:17, 239-328` | SecRandom 管道读写与取消（直接包含 `SecRandom.PipeIo.h`） |

`InkeysHeadlessTests` 里没有按 `IslandCaller` 字符串写死的 ID 文本，都经 `BarComponentId::*` 常量或多语言键引用。

### 7.7 规范与文档里的引用

- `bar-icons.md:34`：图标映射表。
- `settings-component-editor.md:94`：组件页页签列表。
- `configuration-i18n-and-assets.md:259, 265-266`：16 个旧开关与 16 个内置组件的说法。

## 8. 与主栏组件有关的自检

### 8.1 产品自检（`Inkeys.exe` 的参数，都在配置与窗口初始化之前早退）

| 开关 | 入口 | 测试文件 | 与组件注册的关系 |
| --- | --- | --- | --- |
| `--bar-eraser-offscreen-test` | `IdtMain.cpp:2433-2435` | `Bar.EraserAttribute.Test.cpp:776` | 关系最密：布局提交与重载的生命周期（`:398-420`）、旧开关导入（`:681-718`）、未知 ID 保留（`:755-763`）、16 个组件逐语言注册与文字（`:1945-1980`）、白板实例注册（`:1498-1501`） |
| `--ui3-host-offscreen-test` | `IdtMain.cpp:2265-2269` | `Bar.Host.Test.cpp:5943` | 第二宿主、预览实例全部用例、三种实例的点击准入（`:5303-5314`）、白板控件宿主（`:3921, 4032`） |
| `--ui3-attribute-dirty-test` | `IdtMain.cpp:2272-2276` | `Bar.AttributeDirty.Test.cpp:135` | 用 `GetExtensionRegistrations()` 挑两个不在 B1 的可多份扩展组件做悬停对照（`:947-997`）；可用的扩展组件少于两个时该项失败 |
| `--ui3-geometry-attribute-test` | `IdtMain.cpp:2244-2248` | `Bar.GeometryAttribute.Test.cpp:221` | 夹具里注册并初始化布局（`:378-379`） |
| `--ui3-golden-dump <目录>`、`--ui3-trace-dump <目录>` | `IdtMain.cpp:2250-2262` | `Bar.Golden.Test.cpp:824, 763` | 35 项逐字节与 16 个场景逐帧对照；夹具里注册（`:310, 653`） |
| `--ui3-multitarget-benchmark` | `IdtMain.cpp:2437-2439` | `Bar.MultiTarget.Test.cpp:612` | 多实例夹具里注册（`:301-302, 777-778, 1850-1851`） |
| `--ui3-input-worker-test` | `IdtMain.cpp:2446-2448` | `Bar.Interaction.cpp:2576` | 组件动作队列的顺序、冻结后丢弃、退出后拒收（`:2740-2759, 3399-3412`） |
| UI3 呈现夹具 | `IdtMain.cpp:1942` | `Bar.Presentation.Test.cpp:1441` | 旧开关默认值（`:658-665`）、给扩展注册项的 SVG 绑定观测（`:746-752`，只绑 SVG 图标）、注册（`:832-833`）。需要 `INKEYS_ENABLE_UI3_PRESENTATION_HARNESS` |
| `--draw3-hidden-test` | `IdtMain.cpp:2522-2523` | `Draw3.HiddenWindowTest.cpp` | 真实白板窗口上的控件层；按下标引用主栏按钮，不按组件 ID。会创建窗口 |
| `--plugin-host-test <目录>` | `IdtMain.cpp:1970-1978` | `Plugin.Runtime.cpp` 内 | 插件运行时自检；需要同一个宏 |

自检参数是整串全等匹配的（多数用 `CompareStringOrdinal(lpCmdLine, …)`），带尾空格会被当成普通启动。

### 8.2 无界面测试（`InkeysHeadlessTests.exe`）

| 开关 | 位置 | 覆盖 |
| --- | --- | --- |
| 无参数或 `--no-window` | `animation_tests.cpp:1845, 1923-2005` | 全量。与本题有关的：`RunBarLayoutModelTests`（`:1941`）、`RunDragSessionTests`（`:1940`）、`RunConfigMetadataTests`（`:1958`）、`RunSettingDesignTests`（`:1964`）、`RunUi3InputTests`（`:1937`）、`RunPluginTests`（`:1942`） |
| `--plugin-only` | `animation_tests.cpp:1829, 1917` | 清单、目录表、故障守卫的纯逻辑 |
| `--setting-home-only` | `animation_tests.cpp:1824, 1921` | 完整的 `RunSettingDesignTests()`，含组件页多语言排版（`setting_design_tests.cpp:9125`）。其余几个 `--setting-*-only` 走提前返回的分支（`setting_design_tests.cpp:9016-9054`），不含这一项 |

布局模型、配置映射、拖放判定没有单独的开关，只在全量里跑。

### 8.3 改动注册机制后最小需要跑的

按改动范围列出覆盖它的最小集合（事实对应关系，不是建议的测试策略）：

| 改动 | 覆盖它的自检 |
| --- | --- |
| `RegisterButton` / `registrations` / `LoadLayoutLocked` / 重载触发 | `--bar-eraser-offscreen-test` |
| 预览实例、白板实例的注册与装载 | `--ui3-host-offscreen-test` |
| 布局模型对未知 ID、单例、放置的规则 | 无界面全量里的 `RunBarLayoutModelTests`、`RunDragSessionTests` |
| 旧开关导入、配置字段 | 无界面全量里的 `RunConfigMetadataTests` |
| 把 IslandCaller 从 16 个内置组件里拿走 | `--bar-eraser-offscreen-test`（`:1945-1980` 写死 16 个 ID）、`RunBarLayoutModelTests`（`:267-271`）、`RunConfigMetadataTests`（`:194-211`）、`RunSettingDesignTests`（`:8326-8328, 8383-8387`）、`--ui3-attribute-dirty-test`（依赖还剩至少两个可用扩展组件） |
| 点击投递 | `--ui3-input-worker-test`、`--ui3-host-offscreen-test` 里的 `bar.policy.preview-action-count` |
| 按钮外观（状态、图标、文字） | `--ui3-golden-dump` 与 `--ui3-trace-dump` 对基线 |
| 插件运行时新增服务 | `--plugin-only`、`--plugin-host-test` |

## 9. 实现时要注意的风险

以下是由上面的事实推出的判断。

1. **状态会被覆盖**。组件按钮的 `WidgetState` 每次 `StateUpdate` 都被重写为 `None`（`Bar.Button.cpp:1040-1056`、`Bar.MainContent.cpp:91`），预览里同样（`Bar.ContentInstance.cpp:2528-2535`）。插件声明的启用 / 禁用 / 选中必须进这两个写入口，而不是直接写按钮。
2. **克隆带走了一切**。布局里的组件按钮是注册时原型的拷贝，包含 `clickFunc`、文字、图标（`Bar.Button.cpp:1493`）；位置不变时旧克隆被复用（`:1482-1486`）。之后只改原型，已显示的按钮不会变。改文字、图标要同时作用到 `instances` 里的克隆；同一 ID 注销后重新注册，旧克隆可能仍被复用。
3. **白板有两份，中间只传 ID**。交互树上改的文字、状态到不了渲染图（`Bar.RenderLoop.cpp:404-427, 444-454`）。渲染图只在布局模型变化时重载（`:7669`），仅注册表变化不会触发。
4. **实例是后创建的**。白板实例随进入白板创建（`Draw3.DrawingController.cpp:33074`），预览实例首次进组件页才初始化（`Bar.ContentInstance.cpp:2331-2335`）；插件的启动回调又早于桌面主栏线程启动（`IdtMain.cpp:3885` 对 `:4591`）。扩展组件的清单与当前状态需要一个实例之外的存放处，各实例创建时去取。
5. **没有重载入口**。桌面实例注册后要出现，需要一次 `ConsumeLayoutReload`；现在只有 `ApplyBarLayout` 能置位（`Bar.Button.cpp:1385`）。重载会递增布局代次、暂停命中，正在按下的手势抬起时不执行动作（`:1420-1423`；`Bar.Interaction.cpp:6844-6845`）——插件频繁注册 / 注销会打断用户正在进行的点击。
6. **注销后的悬空引用**。`RefreshLocalizedText` 对实例组用 `registrations.at(id)`（`Bar.Button.cpp:1182`）；注册项删除而实例未清时会抛异常。悬停提示来源、上次点击的按钮等处持有按钮的强 / 弱引用（`Bar.Main.cppm:1324`；`Bar.Interaction.cpp:6802`），对象不会悬空，但可能指向已不在布局里的按钮（已有 `IsActiveLayoutButton` 复核，`Bar.RenderLoop.cpp:578`）。
7. **单例与重复**。未注册的 ID 在规范化时不去重：`Bar.LayoutModel.cppm:135-136` 只对已注册的单例去重。插件若以“不可多份”注册，而已保存的布局里恰有两条同 ID，`LoadLayoutLocked` 会把同一个按钮对象放进列表两次（`Bar.Button.cpp:1478`），直到下一次带目录的规范化。内置组件都是“可多份”。
8. **设置页清单是静态的**。组件库条目与页签写死在 `Setting.cpp:5217-5236, 5273-5274`，且设置页运行在渲染线程。插件组件要出现在组件库里，需要一份可在渲染线程只读取用的清单快照（名称、说明、分组）；卡片图标现在用的是图标字体字形，插件没有对应字形。
9. **语言切换**。`RefreshLocalizedText` 不认识内置 16 个之外的 ID（`Bar.Button.cpp:1084-1178`）。插件文字随语言变化要另有路径；规范写明“外部插件内容和用户数据不改写”（`configuration-i18n-and-assets.md:471`）。
10. **图标**。读文件不能在渲染线程；PNG 不着色、SVG 不用占位色就不跟主题（5.4、5.5）；不可信的 SVG 文本会直接交给 lunasvg 解析并按按钮尺寸光栅化（`UI3.Primitive.cpp:602, 626`），大小与复杂度目前没有上限检查。解析失败时该图元每帧重试、每设备代次记一次日志（`:528-540`）。
11. **点击准入里的动作名**。`DispatchButtonAction` 把按钮 ID 当动作名传给 `CanExecuteInputAction`，目前只用于日志（`Bar.Interaction.cpp:496, 455-465`）。策略开关若以“主栏按钮 ID”为功能点名，这里是现成的汇聚点；但被禁用的按钮在命中循环里就被跳过了（`:6797`），不会走到这里。
12. **禁用原因无处显示**。现有提示只在小尺寸、鼠标悬停时出现且只显示名称（6.3）；触摸屏与大尺寸下没有任何提示通道。
13. **迁移 IslandCaller 的连带项**。
    - ID 会变（组件 ID 须以插件 ID 为前缀），用户已保存布局里的 `Component.ShortcutButton.RollCall.IslandCaller*` 会成为“未知 ID”：保留但不显示，界面上也删不掉（3.4）。
    - 旧开关导入仍会把这两个 ID 写进布局（`Other.Config.cpp:1321-1322`）。
    - `RollCallLabel` 与 `RollCallSection` 两个多语言键被 SecRandom 三项与 NamePicker 共用（7.5），不能随 IslandCaller 一起删。
    - 写死 16 个 ID 的测试有四处（7.6、8.3）。
    - 图标两张是一对一的，没有别的使用者（7.4）；移走时 `Inkeys.rc`、`Inkeys.vcxproj`、`.filters`、`bar-icons.md:34` 四处一起改。
14. **线程**。`RegisterButton` 对容器安全，但按钮内部字段（文字、图标内容、`clickFunc`）没有统一的锁：文字与图标的内容切换各自有时间线事务（`UI3.Primitive.cpp:296, 914`），`clickFunc` 是普通 `std::function`，交互 worker 调用它的同时被另一线程改写是数据竞争。已发布给渲染线程的按钮，角标等结构性字段不能再挂（`UI3.Button.cppm:123`）。

## Caveats / Not Found

- **活动任务不一致**：`python ./.trellis/scripts/task.py current --source` 返回的是 `.trellis/tasks/12-12-plugin-a-skeleton`（来源为会话记录）；本文按调用方给出的路径写在 `12-12-plugin-b-components/research/` 下。该目录里已有另一份文件 `pr-278-review.md`，不是本次调查产生的，未改动。
- **没有构建或运行**：所有“运行时行为”都出自读代码；没有验证任何自检当前是否通过。
- **白板渲染图所在线程**是推断（1.6），没有逐层追到线程入口。
- **输入从窗口线程到交互 worker 的前半段**（消息如何入邮箱）没有展开，只从命中循环开始写。
- **`component.shortcutButton.*` 小写写法**在当前源码里没有找到任何出现；若调用方是在别处（运行日志、用户配置、外部文档）见到它，请给出来源再核对。
- **`main.json` 实际内容**没有读（用户数据）；布局字段的形态依据解码器与规范。
- **组件页“尺寸预设”**：没有找到按组件设置尺寸的界面入口；看到的只有“条目尺寸归一为注册默认”的规则与界面大小两档。近期子任务 `component-library-size-presets-lists` 的具体改动点没有单独追。
- **SDK 头文件** `Inkeys/additional/InkeysPluginSDK/` 是指向仓库外目录的联接（实际路径 `D:\Project\Inkeys\PlugIn\SDK`），只检索了服务名与版本宏，没有通读。
- **未找到**：注销注册的函数；请求布局重载的公开入口；从磁盘加载 SVG / PNG 的代码；把 `iconKind` 设为 `Png` 的产品代码；带原因的禁用提示；宿主向插件队列投递事件的内部入口；扩展组件的中心清单。

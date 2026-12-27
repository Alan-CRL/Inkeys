# ClassIsland 插件系统调研

调研日期：2026-12-12。只读调研，未运行 ClassIsland，也未执行下载内容中的任何脚本或二进制；所有结论来自文档原文与源码阅读。标注“推断”的条目是读代码得出、未经运行验证的结论；查不到的写“未确认”。

## 0. 资料基线与引用约定

| 代号 | 仓库 | 版本 | 说明 |
| --- | --- | --- | --- |
| CI | `ClassIsland/ClassIsland` | 标签 `2.1.2.0`，提交 `d62329d0`（2026-11-04） | 位于 `develop/v2/misha-alpha` 分支，是 2.2 “Misha” 开发预览线，.NET 10 |
| CI-master | 同上 | `master`，提交 `235914a2`（2026-08-27） | 稳定线，.NET 8。`PluginService.cs`、`PluginLoadContext.cs`、`PluginManifest.cs` 与 CI 逐行比对，只差解析器命名与移动平台分支，加载逻辑相同 |
| DOC | `ClassIsland/classisland-docs-next` | 提交 `6b254076`（2026-07-13） | 即 https://docs.classisland.tech 的源文件；线上侧栏页面清单与仓库一致 |
| IC | `HickoryTrail/IslandCaller` | 提交 `7111f341`（2026-11-23） | 2.x 插件；旧版看标签 `1.0.4.0` |
| IDX | `ClassIsland/PluginIndex` | 提交 `adb0f54d` | 插件索引（清单仓库） |
| GEN | `ClassIsland/ClassIsland.PluginIndexGenerator` | 提交 `c2f1bcea` | 索引生成工具 |
| TPL | `ClassIsland/PluginTemplate2` | 提交 `c7517b1c` | 官方插件模板 |
| CLI | `ClassIsland/ClassIsland.PluginSdk.Cli` | 提交 `7cd92226` | `cipx` 命令行工具 |

引用写法：`代号:仓库内相对路径:行号`。文档同时给线上 URL。未特别说明时源码行号都指 CI。

官方开发文档里**没有**这些专页：API 版本、行动（Action）开发、触发器（Trigger）开发、扩展 IPC 接口。规则集只有一页架构说明（`DOC:src/dev/ruleset/README.md`），“规则提供方”页是空文件（`DOC:src/dev/ruleset/rule-provider.md`，0 行），“扩展 IPC 接口”是空链接（`DOC:src/dev/ipc/README.md:20`）。这几部分的结论全部来自源码。

---

## 1. 插件包格式

**容器与扩展名**
- 扩展名 `.cipx`（`ClassIsland.Core/Abstractions/Services/IPluginService.cs:17`）。
- 容器就是 zip：文档写“打包到一个扩展名为 `.cipx` 的 `zip` 压缩文件中”（https://docs.classisland.tech/dev/plugins/publishing.html ，`DOC:src/dev/plugins/publishing.md:21`）；宿主用 `ZipFile.OpenRead` 读、`ZipFile.ExtractToDirectory` 解（`ClassIsland/Services/PluginService.cs:79,97`）。

**内部布局**
- 没有额外的包装层：包内容 = 插件工程的生成输出目录原样压缩。SDK 的打包目标直接对 `$(OutputPath)` 做 `ZipDirectory`（`ClassIsland.PluginSdk/ClassIsland.PluginSdk.targets:28-30`）。
- 清单必须在 zip **根目录**，文件名固定 `manifest.yml`（`PluginService.cs:42,80`；缺清单时 SDK 打包报 `CISDK0001`，`ClassIsland.PluginSdk.targets:19-21`）。
- 根目录典型内容：`manifest.yml`、入口程序集 `X.dll`（及 `X.deps.json`）、私有依赖 dll、`icon.png`、`README.md`，以及可选的 `runtimes/<rid>/native/` 原生库或附带 exe（见第 8 节）。模板工程结构见 `DOC:src/dev/plugins/create-project.md:41-50`。

**清单格式与字段**
- YAML，键名 camelCase，未知键忽略（`PluginService.cs:68-72`）。
- 运行时清单字段（`ClassIsland.Core/Models/Plugin/PluginManifest.cs:10-73`；文档表 `DOC:src/dev/plugins/create-project.md:60-71`）：

| 键 | 类型 | 文档标注 | 含义 | 代码中的实际约束 |
| --- | --- | --- | --- | --- |
| `id` | string | 必填 | 插件唯一 id | 用作安装目录名与配置目录名（`PluginService.cs:86,209`）；重复 id 后者被跳过（`:160-161`）。代码没有校验字符集，id 含路径分隔符的后果未确认 |
| `entranceAssembly` | string | 必填 | 入口程序集文件名，如 `MyPlugin.dll` | 相对插件目录解析（`PluginService.cs:190`） |
| `apiVersion` | Version 字符串 | 必填 | 文档：面向的 ClassIsland 版本 | 实际只判断 `< 2.0.0.0`，见第 4 节 |
| `name` | string | 否 | 显示名 | — |
| `description` | string | 否 | 描述 | — |
| `url` | string | 否 | 主页 | — |
| `author` | string | 否 | 作者 | — |
| `version` | Version 字符串 | 否 | 插件版本，如 `1.0.0.0` | 用于市场更新比较（`PluginMarketService.cs:446-453`） |
| `icon` | string | 否 | 图标文件名，默认 `icon.png` | 相对插件目录（`PluginService.cs:150`） |
| `readme` | string | 否 | 自述文件名，默认 `README.md` | 插件页直接读取显示 |
| `dependencies` | 列表 | 否 | 每项 `id` + `isRequired`（默认 true） | `ClassIsland.Core/Models/Plugin/PluginDependency.cs:11,16`；没有版本范围字段 |
| `supportedOSPlatforms` | 列表 | 否 | 支持的系统，CI 默认 Windows/macOS/Linux/Android/iOS | 只在市场里给警告，不阻止安装或加载（`PluginMarketService.cs:459`，`PluginsSettingsPage.axaml.cs:443-457`） |

- 上架市场时另加的“仓库清单”字段（`DOC:src/dev/plugins/publishing.md:61-71`，`ClassIsland.Core/Models/Plugin/PluginRepoManifest.cs:15-31`）：`repoOwner`、`repoName`、`assetsRoot`（`<默认分支>/<工程相对路径>`，用来拼图标与自述的 raw 地址）、`artifactName`（Release 里要下载的资产名，缺省匹配第一个 `.cipx`）、`tagPattern`（选哪个 Release 的 glob）。这些字段只被索引生成器使用，宿主加载时忽略。

---

## 2. 发现与加载

**目录**（`ClassIsland.Core/CommonDirectories.cs:16-49`，`PluginService.cs:35-44`）
- 数据根 `AppRootFolderPath`：便携包为 `<包根>/data`，安装包为 `%AppData%\ClassIsland\Data`（`ClassIsland/App.axaml.cs:230-238`）。
- 已安装插件：`<数据根>/Plugins/<id>/`。
- 待安装包：`<数据根>/Cache/PluginPackages/*.cipx`。
- 插件配置：`<数据根>/Config/Plugins/<id>/`。
- 市场索引缓存：`<数据根>/Config/PluginsIndex/<索引id>/`。
- 开发期额外目录：命令行 `-externalPluginPath <目录>`（短名 `-epp`，`ClassIsland/Program.cs:48`）追加到扫描列表（`PluginService.cs:126-127`）；模板的启动配置就是 `-epp $(TargetDir)`（`TPL:ClassIsland.PluginTemplate2/Properties/launchSettings.json:6`）。

**扫描时机**：只在启动时扫描一次，没有运行期热发现。两步都在主机构建之前：
1. `PluginService.ProcessPluginsInstall()`（`App.axaml.cs:710`）处理待安装包。
2. `PluginService.InitializePlugins(context, services)` 在 `ConfigureServices` 的**最后一行**调用（`ClassIsland/App.Services.xaml.cs:350-353`），此时宿主自己的服务、组件、触发器、规则、行动都已注册完。

**预处理**（`PluginService.cs:129-175`）：逐目录读 `manifest.yml` → 有 `.uninstall` 标记就删目录并跳过 → 同 id 只认第一个 → 有 `.disabled` 标记记为 Disabled → 启用且 `apiVersion < 2.0.0.0` 记为 Error。

**加载顺序**：按依赖深度升序（`PluginService.cs:301-352`）。无依赖深度 1，否则 `max(依赖深度)+1`，`OrderBy` 稳定排序，被依赖者先加载。文档同此表述（`DOC:src/dev/plugins/dependency.md:8`）。
- 必选依赖缺失或处于不可加载状态：该插件置 Error，异常文本“依赖的必选插件 … 不存在或处于无法加载状态”（`:336-343`），其余插件照常加载。
- 循环依赖（推断）：`walkingNodes` 参数始终是传入的空列表，从未追加元素，而 `IsDiscovered` 先被检查并提前返回，所以 `:326-330` 的“检测到循环依赖”分支实际走不到；出现环时不会报错，只是按不完整的深度排序。

**隔离**（`ClassIsland/PluginLoadContext.cs`）
- 每个插件一个 `AssemblyLoadContext` 子类实例，名为 `ClassIsland.PluginLoadContext[<id>]`（`:22`）；没有传 `isCollectible`，全仓库也没有对它的卸载调用，即不可卸载。
- 托管程序集解析顺序（`:51-83`）：
  1. `WinRT.Runtime`、`Microsoft.Windows.SDK.NET` 强制返回 null，用宿主那份（`:53-58`，注释说明是避免重复初始化 WinRT）。
  2. 依次问清单里声明的依赖插件的加载上下文（`:60-72`）。
  3. 用 `AssemblyDependencyResolver`（基于入口程序集的 `.deps.json`）在插件目录里找（`:74-80`）。
  4. 都没有则返回 null，回落到默认上下文，即宿主已加载的程序集。
- **与宿主共享程序集**：是。`ClassIsland.Core`、Avalonia 等宿主程序集不随插件分发——模板对 SDK 包写了 `<ExcludeAssets>runtime; native</ExcludeAssets>`（`TPL:ClassIsland.PluginTemplate2/ClassIsland.PluginTemplate2.csproj:14-16`），所以第 3 步找不到、落到第 4 步，类型与宿主同一。文档的图示也是这个模型（`DOC:src/dev/plugins/dependency.md:63-101`）。
- 两个插件各带一份同名库时互不相干，同名类型不是同一类型（`DOC:src/dev/plugins/basics.md:5-13`）。

**入口定位**（`PluginService.cs:193-207`）
- 用 `LoadFromAssemblyName(入口程序集文件名去扩展名)` 加载入口程序集。
- 在 `ExportedTypes` 里取第一个满足“直接基类是 `PluginBase`”**或**“带 `[PluginEntrance]` 特性”的类型；文档要求两者都写（`DOC:src/dev/plugins/plugin-base.md:3`）。
- `Activator.CreateInstance` 无参构造，结果必须是 `PluginBase`。
- 找不到入口或不是 `PluginBase` 时只是 `continue`，状态停在 NotLoaded，不记异常（`:199-207`）。

**初始化签名**（`ClassIsland.Core/Abstractions/PluginBase.cs:12-30`）
```csharp
public abstract class PluginBase {
    public string PluginConfigFolder { get; internal set; }
    public PluginInfo Info { get; internal set; }
    public abstract void Initialize(HostBuilderContext context, IServiceCollection services);
}
```
- 直接接入宿主的 `Microsoft.Extensions.Hosting` 通用主机：插件拿到的就是宿主正在填充的那个 `IServiceCollection`。
- 调用 `Initialize` 前宿主先写好 `PluginConfigFolder`（并建目录）和 `Info`（`PluginService.cs:209-212`）；调用后把入口实例以 `PluginBase` 和其具体类型两种键注册为单例（`:224-225`），插件自己的服务可以构造函数注入入口对象（`DOC:src/dev/plugins/plugin-base.md:25-48`）。
- `Initialize` 期间用 `AsyncLocal` 记下“当前正在注册的插件”，组件注册时据此标记来源插件（`PluginService.cs:214-223`，`ClassIsland.Core/Extensions/Registry/ComponentRegistryExtensions.cs:65`）。只有组件做了来源标记，其他扩展点没有。

---

## 3. 生命周期

**相对宿主启动的位置**（文档流程图 https://docs.classisland.tech/dev/events.html ，`DOC:src/dev/events.md:21-37`；源码对应行）

| 顺序 | 阶段 | 位置 |
| --- | --- | --- |
| 1 | 单实例检查、目录可写检查、启动计数、恢复模式判定 | `App.axaml.cs:576-697` |
| 2 | 处理待安装包 | `App.axaml.cs:710` |
| 3 | 配置主机：宿主服务与扩展点注册，最后调用各插件 `Initialize` | `App.Services.xaml.cs:57-353` |
| 4 | `Host.Build()`；之后才写插件加载日志 | `App.axaml.cs:714-735` |
| 5 | 加载设置、档案等 | `App.axaml.cs:786-865` |
| 6 | `Host.StartAsync()`（插件注册的 `IHostedService` 在此启动）；加载市场索引缓存 | `App.axaml.cs:873-874` |
| 7 | 创建并显示主窗口 | `App.axaml.cs:945-960` |
| 8 | `AppStarted` 事件 → 启动 IPC 服务端 → 激活自动化服务 → 清启动计数 | `App.axaml.cs:1034-1042` |
| 9 | 运行期：主计时器每 50 ms 触发 `PreMainTimerTicked` / `PostMainTimerTicked` | `DOC:src/dev/events.md:74-96` |
| 10 | 退出：`AppStopping` 事件 → `Host.StopAsync(5s)` | `App.axaml.cs:1241-1245` |

**阶段钩子**
- 插件接口本身只有 `Initialize` 一个方法。CI 的 `PluginBase` 里**没有** `OnShutdown`；文档示例里出现的 `OnShutdown` 重写（`DOC:src/dev/plugins/basics.md:99-101`）在 CI 源码中找不到对应成员，属于文档遗留。
- 更晚的阶段靠订阅应用对象的事件：`AppBase.Current.AppStarted`、`AppStopping`（`ClassIsland.Core/AppBase.cs:65,70`）。文档明确说 `Initialize` 在主机启动前执行，需要主机的操作放到 `AppStarted`（`DOC:src/dev/plugins/plugin-base.md:92-94`）。`Initialize` 里 `IAppHost.Host` 还是 null，取不到任何服务。
- 也可以注册 `IHostedService` 获得 Start/Stop 回调（IC 旧版就这么做，`IC@1.0.4.0:IslandCaller.PluginForClassIsland/Plugin.cs:23`）。
- 没有比 `Initialize` 更早的插件钩子。`AppStopping` 的处理器里不要做异步操作（`DOC:src/dev/events.md:66-68`）。

**启用/禁用/卸载/安装/更新：全部重启后生效**
- 启用/禁用：在插件目录写或删空文件 `.disabled`，同时把 `RestartRequired` 置 true（`ClassIsland.Core/Models/Plugin/PluginInfo.cs:47-71`）。
- 卸载：写空文件 `.uninstall`（`PluginInfo.cs:77-100`，按钮在 `ClassIsland/Views/SettingPages/PluginsSettingsPage.axaml.cs:119-125`）；重启前可以撤销（`:127-132`）。下次启动预处理时整目录删除（`PluginService.cs:152-159`）。
- 本地安装：把 `.cipx` 复制到待安装目录，提示重启（`PluginsSettingsPage.axaml.cs:297-382`，复制在 `:359-364`）。安装前只读清单与图标做确认预览，不执行任何插件代码（`:190-295`）。
- 市场安装/更新：下载 → 校验 MD5 → 移动到待安装目录并命名为 `<id>.cipx` → 标记需要重启（`ClassIsland/Services/PluginMarketService.cs:294-400`）。
- 下次启动的落地动作（`PluginService.cs:74-107`）：读包内清单 → 目标 `Plugins/<id>` 已存在就整目录删除后重新解压 → 原来若是禁用状态则补回 `.disabled` → 删除包文件。单个包处理中抛异常只打印，包同样被删；但包内没有 `manifest.yml` 时是直接 `continue`（`:81-82`），包文件不会被删，之后每次启动都会再扫到它。
- 自动更新：索引缓存超过 7 天自动刷新（`PluginMarketService.cs:66-69`）；发现已启用插件有新版本时发通知，并在 `IsPluginsAutoUpdateEnabled`（默认 true，`ClassIsland/Models/Settings.cs:1905`）时自动下载，下次启动生效（`PluginMarketService.cs:170-185`）。

**卸载时的清理**
- 只删安装目录。`Config/Plugins/<id>/` 没有任何删除代码，配置保留。
- 插件自己写到别处的东西没有钩子清理：没有“卸载回调”，卸载发生在下次启动、插件代码未加载时。IC 注册的 `islandcaller://` 协议注册表项、`%AppData%\IslandCaller`、`HKCU\Software\IslandCaller` 都属于这一类。

---

## 4. 版本与兼容

**`apiVersion` 的实际判定**
- 加载时唯一的检查：能解析为 `System.Version` 且 `< 2.0.0.0` → Error，“插件的 API 版本需要至少为 2.0.0.0”（`PluginService.cs:169-174`）。
- 没有上限检查：`apiVersion` 高于宿主版本的插件照样加载。
- 解析失败或缺失时这条检查被跳过（`Version.TryParse` 为 false），插件照常加载；线上索引里确有一个插件 `ApiVersion` 为空。
- 市场列表只显示 `apiVersion >= 2.0.0.0` 的条目（`PluginMarketService.cs:434-436`）。
- 更新判定只比较插件版本号 `远端 > 本地`；API 版本的比较变量已解析但未使用，旁边留着 `// TODO: 在 2.0 发布后，添加 api 版本校验！`（`PluginMarketService.cs:446-453`）。
- 文档的两种说法：“此插件将只能在高于此版本的 ClassIsland 上工作”（`DOC:src/dev/plugins/create-project.md:64`）与“指定插件所支持的最低插件加载器版本。ClassIsland 2.0 起将拒绝加载此字段低于 `2.0.0.0` 的插件”（`DOC:src/dev/plugins/publishing.md:69`）。代码只实现了后一句。
- 结论：`apiVersion` 实际是“大版本代际门槛”，不是逐版本兼容判定。小版本间的不兼容没有加载前检查，靠 CLR 在调用点抛 `MissingMethodException` / `TypeLoadException` 暴露；`Initialize` 内抛出会被捕获并标 Error（`PluginService.cs:230-236`），之后才触发的则走崩溃处理（第 9 节）。

**宿主大版本升级（1.x → 2.x）的处理**
- 硬门槛拒绝旧插件（上文）。
- 索引按代际分目录、分文件：`index/plugins` → `index.json`（1.x），`index/plugins-v2` → `index.v2.json`（2.x）（`IDX:index/config.yml:1-7`）；2.x 宿主只读 `index.v2.json`（`PluginMarketService.cs:422`）。
- 同一仓库同时发两代插件时，用 `tagPattern` 让两份索引各取各的 Release（`DOC:src/dev/plugins/publishing.md:129-151`）。
- IPC 管道名带代际：`ClassIsland.IPC.v2.Server`（`ClassIsland.Shared.IPC/IpcClient.cs:14`）。

**SDK 包与宿主版本**
- NuGet 包 `ClassIsland.PluginSdk` 就是对 `ClassIsland.Core` 的打包引用加一个打包 targets（`ClassIsland.PluginSdk/ClassIsland.PluginSdk.csproj:17,22-23`），所以“SDK API 面”= `ClassIsland.Core` 的全部 public 类型。
- nuget.org 上的版本号与宿主发行版同号：2.0.1 … 2.1.0、2.1.0.1、2.1.1、2.1.1.1、2.1.2（查询 `api.nuget.org/v3-flatcontainer/classisland.pluginsdk/index.json`）；宿主发行标签为 2.1.0.0、2.1.0.1、2.1.1.0、2.1.1.1、2.1.2.0。
- 模板写浮动版本 `2.0.0.*`（`TPL:…csproj:10`）。IC 引用 SDK 2.1.2、清单 `apiVersion: 2.1.1.0`（`IC:IslandCaller.Plugin2/IslandCaller.Plugin2.csproj:27`，`IC:IslandCaller.Plugin2/manifest.yml:13`）。
- 另有常量 `IAppHost.CoreVersion`（CI 为 2.1.1.1，CI-master 为 2.0.0.0，`ClassIsland.Shared/IAppHost.cs:15`），只用于集控数据的主版本比对（`ClassIsland/Services/Management/ManagementService.cs:179,233`），不参与插件兼容判定。
- “SDK 版本 ↔ 宿主版本”的正式对应规则：未确认（文档没有说明，只能从版本号同步看出是随宿主一起发布）。

**破坏性变更的迁移机制**（都不是加载期的自动兼容层，而是分散的几种手段）
- 旧注册 API 保留为 `[Obsolete]` 适配器：行动 v2 的 `AddAction(id, name, …, onHandle)` 仍可用，内部包成 `ObsoleteV2ActionAdapter`（`ClassIsland.Core/Extensions/Registry/ActionRegistryExtensions.cs:96-169`）；宿主自己的“广播信号”行动还在用它（`App.Services.xaml.cs:284`）。
- 已保存数据里的 ID 迁移：找不到行动提供方时调用 `MigrateUnknownActionItem` 把旧 ID 改写成新 ID 与新设置（`ClassIsland.Core/Abstractions/Automation/ActionBase.cs:120-126`，`ClassIsland/Services/ActionService.cs:179-203`）；组件用 `[MigrateFrom(旧GUID)]` 特性登记迁移对（`ComponentRegistryExtensions.cs:53-56`）。
- 源码级迁移工具：`cipx migrate` 把 2.0/2.1 插件工程迁到 2.2+（目标框架 net10.0、Avalonia 12、FluentAvalonia 3），清单 `apiVersion` 已达 `2.2.0.0` 的工程跳过（`CLI:README.md`，`CLI:ClassIsland.PluginSdk.Cli/Migration/ManifestVersionGuard.cs:11-16`，`CLI:…/Migration/MigrationModels.cs:37-41`）。
- 截至 CI 与 `develop/v2/misha-alpha` 分支头，宿主加载门槛仍是 `2.0.0.0`，没有提到 `2.2.0.0`；2.2 正式版会不会提高门槛：未确认。
- 文档有“旧版文档”栏目，目前写“暂无已停止支持，即将移除的 API”（`DOC:src/dev/legacy/README.md`）。

---

## 5. 插件间依赖与协作

**声明**（https://docs.classisland.tech/dev/plugins/dependency.html ，`DOC:src/dev/plugins/dependency.md:12-27`）
```yaml
dependencies:
  - id: a.plugin
  - id: b.plugin
    isRequired: false
```
只有 id 和是否必选，没有版本约束。

**缺依赖时**
- 必选依赖缺失：本插件不加载（第 2 节）。
- 可选依赖缺失：照常加载；此时本插件加载自己目录里那份共享库副本，共享库里的状态不再跨插件共享（`DOC:src/dev/plugins/dependency.md:103-132`）。
- 市场安装时会递归解析依赖并一并下载；必选依赖在市场上找不到时弹窗让用户选择是否继续（`PluginsSettingsPage.axaml.cs:431-501`）。本地 `.cipx` 安装不做依赖检查。

**暴露服务的方式**
- 推荐结构：被依赖插件把接口拆到单独的 `A.Plugin.Core` 程序集（可发 NuGet），双方都引用它；被依赖方 `services.AddSingleton<IFoo, Foo>()`，使用方构造函数注入或 `IAppHost.GetService<IFoo>()`；可选依赖用 `IAppHost.TryGetService<T>()`（`DOC:src/dev/plugins/dependency.md:31-59`，`DOC:src/dev/basics/dependency-injection.md:135-185`）。
- 类型同一性的保证：声明依赖后，使用方的加载上下文先到被依赖插件的上下文里找 `A.Plugin.Core`，找到就不加载自己那份（`PluginLoadContext.cs:60-72`）。
- 因为所有插件往同一个 `IServiceCollection` 里注册，容器本身不区分服务属于谁；后注册的同类型服务会覆盖先注册的（.NET DI 的默认解析行为）。

**实际插件的做法（IC）**
- 三个可选依赖：`HickoryTrail.OmniTTS`、`lrs2187.sai`、`RemoteCI.Plugin`（`IC:IslandCaller.Plugin2/manifest.yml:20-26`）。
- 用法一：共享接口包 + DI。引用 NuGet `OmniTTS.Shared`、`SuperAutoIsland.Interface`，`AppStarted` 后先用 `IPluginService.LoadedPlugins` 判断对方在不在，再 `IAppHost.GetService<ISaiServer>()`；调用点单独放在标了 `NoInlining` 的方法里（推断用意：对方程序集缺失时，类型加载失败被限制在这个方法内，不波及调用者）（`IC:IslandCaller.Plugin2/Plugin.cs:69-72,124-155,157-164`）。
- 用法二：反射桥。对 RemoteCI 不做静态引用，运行时按程序集名和类型全名反射取注册表服务并动态生成代理，理由写在注释里：对方未安装或加载顺序不理想时自己仍能启动（`IC:IslandCaller.Plugin2/Extensions/RemoteCiBridge.cs:9-12,38-68`）。

---

## 6. 扩展点清单

**统一形态**：`IServiceCollection` 的扩展方法，定义在 `ClassIsland.Core/Extensions/Registry/`，在 `Initialize` 里调用。每个扩展方法做两件事：把类型注册进 DI（多数是按 ID 的 keyed transient），再把元数据写进一个**静态**注册表。元数据来源有两种：类上的特性（`[ComponentInfo]`、`[SettingsPageInfo]`、`[ActionInfo]`、`[TriggerInfo]`、`[NotificationProviderInfo]`），或方法参数（规则、天气图标、档案迁移）。ID 重复一律抛异常。宿主自己的内置功能走完全相同的注册路径（`App.Services.xaml.cs:159-348`）。

| 扩展点 | 注册 API | 标识 | 位置 |
| --- | --- | --- | --- |
| 主界面组件 | `AddComponent<TComponent>()` / `AddComponent<TComponent, TSettingsControl>()`，基类 `ComponentBase` / `ComponentBase<TSettings>` | GUID | `ComponentRegistryExtensions.cs:20,33`；https://docs.classisland.tech/dev/components.html |
| 设置页 | `AddSettingsPage<T>()`，基类 `SettingsPageBase`；`AddSettingsPageGroup(id, icon, name)` | 字符串 id；类别 Internal/External/About/Debug | `SettingsWindowRegistryExtensions.cs:22,60,76`；https://docs.classisland.tech/dev/settings-page.html |
| 提醒提供方 | `AddNotificationProvider<T>()` / `<T, TSettingsControl>()`，基类 `NotificationProviderBase`；类上可再挂 `[NotificationChannelInfo]` 声明提醒渠道 | GUID | `NotificationProviderRegistryExtensions.cs:22,36`；`DOC:src/dev/notifications/index.md`、`notification-channels.md` |
| 触发器 | `AddTrigger<TTrigger>()` / `<TTrigger, TSettingsControl>()`，基类 `TriggerBase` / `TriggerBase<TSettings>` | 字符串 id | `TriggerRegistryExtensions.cs:20,34` |
| 规则 | `AddRule(id, name, icon, onHandle)` / `AddRule<TSettings>(…)` / `AddRule<TSettings, TSettingsControl>(…)` | 字符串 id | `RulesetRegistryExtensions.cs:22,39,58` |
| 行动 | `AddAction<TAction>()` / `<TAction, TSettingsControl>()`，基类 `ActionBase` / `ActionBase<TSettings>` | 字符串 id | `ActionRegistryExtensions.cs:20,33` |
| 档案/课表附加设置 | `AddAttachedSettingsControl<T>()` | 特性里的 GUID | `AttachedSettingsRegistryExtensions.cs:22` |
| 认证提供方 | `AddAuthorizeProvider<T>()` | 特性 | `AuthorizeProviderRegistryExtensions.cs:20` |
| 语音提供方 | `AddSpeechProvider<T>()` / `<T, TSettingsControl>()`，接口 `ISpeechService` | 特性 | `SpeechProviderRegistryExtensions.cs:22,36` |
| 档案导入/导出 | `AddProfileTransferProvider(id, name, type, handler, icon)` / `<TProvider>(…)` | 字符串 id | `ProfileTransferRegisterExtensions.cs:27,51` |
| 天气图标模板 | `AddWeatherIconTemplate(id, name, template)` | 字符串 id | `WeatherIconTemplateRegistryExtensions.cs:23` |
| 界面主题 | `AddXamlTheme(uri, manifest)` | 清单 id | `XamlThemeRegisterExtensions.cs:19` |
| 教程 | `AddTutorialGroupByUri(uri)` | — | `TutorialRegistryExtensions.cs:18` |
| 视图 | `AddTransientView<TView>()` | — | `TransientViewRegistryExtensions.cs:10` |
| URI 导航 | 不是 DI 扩展：`IUriNavigationService.HandlePluginsNavigation(path, handler)` | 路径，固定挂在 `classisland://plugins/…` 下 | `ClassIsland.Core/Abstractions/Services/IUriNavigationService.cs:37`；https://docs.classisland.tech/dev/uri-navigation.html |
| 任意服务 | `services.AddSingleton<…>()` 等；`AddHostedService<…>()` | 类型 | `DOC:src/dev/basics/dependency-injection.md:53-124` |
| IPC 接口与事件 | `IIpcService.IpcProvider.CreateIpcJoint<T>(impl)`、`BroadcastNotificationAsync(id[, obj])` | 接口类型 / 字符串 id | 第 7 节 |

补充说明：
- 界面主题另有一套独立于插件的“主题包”体系（`themes.json` 索引、`XamlThemeService`），本次未展开。
- URI 导航对插件只开放 `plugins` 域；`HandleAppNavigation` 是 `internal`（`IUriNavigationService.cs:27-29`）。导航时目标路径未注册会逐级向上找父路径（`DOC:src/dev/uri-navigation.md:42-53`）。
- 没有“扩展菜单”文档页（目录里只有占位，`DOC:src/dev/README.md:80`）；IC 是直接往静态集合 `IActionService.ActionMenuTree` 里加菜单项（`IC:IslandCaller.Plugin2/Plugin.cs:111-122`）。

### 6.1 自动化体系：触发器 / 规则集 / 行动

这是宿主内部的事件与行动管线，内置功能与插件用同一套接口。

**数据模型（全部可 JSON 序列化）**

```
Workflow                         ClassIsland.Core/Models/Automation/Workflow.cs:9-33
├─ Triggers: [ { Id, Settings } ]        …/TriggerSettings.cs:12-61
├─ IsConditionEnabled: bool
├─ Ruleset                               ClassIsland.Core/Models/Ruleset/Ruleset.cs
│   ├─ Mode: And | Or，IsReversed
│   └─ Groups: [ RuleGroup ]             …/RuleGroup.cs
│        ├─ Mode: And | Or，IsReversed，IsEnabled
│        └─ Rules: [ { Id, Settings, IsReversed } ]   …/Rule.cs
└─ ActionSet                             ClassIsland.Shared/Models/Automation/ActionSet.cs
    ├─ Name，Guid，IsEnabled，IsRevertEnabled
    ├─ Status: Normal | Invoking | IsOn | Reverting   ClassIsland.Shared/Enums/ActionSetStatus.cs
    └─ ActionItems: [ { Id, Settings } ]              …/ActionItem.cs
```
- 工作流列表存为 `<数据根>/Config/Automations/<配置名>.json`，可有多份配置切换（`ClassIsland/Services/AutomationService.cs:27-32,173-210`）。
- 三类条目的 `Settings` 都是 `object?`：从 JSON 读出来先是 `JsonElement`，第一次使用时按注册表里的设置类型反序列化；类型不符就新建默认值（触发器 `AutomationService.cs:416-433`，规则 `RulesetService.cs:47-56`，行动 `ActionBase.cs:128-135`）。
- 行动组除了挂在工作流上，还能挂在课表的“行动”类型时间点上，到点直接执行、不经触发器和规则集（`AutomationService.cs:89-108`）。

**触发器（事件源）**（`ClassIsland.Core/Abstractions/Automation/TriggerBase.cs:9-58`）
- 契约：`Loaded()` 订阅事件源，`UnLoaded()` 取消订阅；内部调用受保护的 `Trigger()` 或 `TriggerRevert()` 上报。`TriggerBase<T>` 多一个强类型 `Settings`。
- 元数据：`[TriggerInfo(id, name, icon)]`（`ClassIsland.Core/Attributes/TriggerInfo.cs:13`）。
- 实例按 ID 从 DI 取（keyed transient），每个工作流里的每个触发器条目一个实例，构造函数可注入任意宿主服务（`AutomationService.cs:397-437`）。工作流增删、触发器条目增删或改 ID 时，对应实例即时卸载/加载（`:237-393`），所以触发器是运行期可装卸的，尽管插件本身不可卸载。
- 未注册的触发器 ID：实例为 null，条目保留但不生效（`:347-351`）。
- 内置：规则集更新、收到信号、调用 Uri、托盘菜单、Cron、应用启动/停止、上课/课间/放学、时间状态变化、时间点前（`App.Services.xaml.cs:252-263`）。

**规则（谓词）**
- 契约：`delegate bool HandleDelegate(object? settings)`（`ClassIsland.Core/Models/Ruleset/RuleRegistryInfo.cs:41-43`）。纯同步求值，无生命周期。
- 处理器可以在注册时给，也可以稍后用 `IRulesetService.RegisterRuleHandler(id, handler)` 补（`ClassIsland.Core/Abstractions/Services/IRulesetService.cs:40`）——注册（主机启动前）与处理器（需要服务，主机启动后）可以分两步。
- 求值：规则 → 组（And/Or、可取反、可停用）→ 规则集（And/Or、可取反），短路（`ClassIsland/Services/RulesetService.cs:74-147`）。
- 容错：规则未注册、没有处理器、处理器抛异常，都记警告并按 false 处理（`RulesetService.cs:41-71`）。
- 变化通知：规则提供方在自己的状态变化时调用 `IRulesetService.NotifyStatusChanged()`，服务发 `StatusUpdated`，所有使用规则集的地方重新求值（`RulesetService.cs:159-162`；架构图 https://docs.classisland.tech/dev/ruleset/ ，`DOC:src/dev/ruleset/README.md:7-48`）。通知不带“哪条规则变了”，是全量重算。
- 规则集不只给自动化用，是通用的条件表达机制：主窗口隐藏、主界面行与组件的显隐、轮播组件的暂停/停止都调用同一个 `IsRulesetSatisfied`（`ClassIsland/MainWindow.axaml.cs:453`，`ClassIsland/Controls/MainWindowLine.cs:401`，`ClassIsland.Core/Controls/ComponentPresenter.axaml.cs:328`，`ClassIsland/Controls/Components/SlideComponent.axaml.cs:85,186-187`）。

**行动（执行体）**（`ClassIsland.Core/Abstractions/Automation/ActionBase.cs:11-148`）
- 契约：重写 `Task OnInvoke()`；可选重写 `Task OnRevert()`（恢复）与 `Task OnInterrupted()`（被中断）。可读 `Settings`、`IsRevertable`、`InterruptCancellationToken`、所属 `ActionItem`（可写 `Progress` 0–100）与 `ActionSet`。
- 元数据：`[ActionInfo(id, name, icon, addDefaultToMenu, defaultGroupToMenu)]`（`ClassIsland.Core/Attributes/ActionInfo.cs:15`）。“是否支持恢复”不靠声明，而是反射看子类有没有重写 `OnRevert`（`ActionRegistryExtensions.cs:48,58-68`）。
- 执行（`ClassIsland/Services/ActionService.cs`）：行动组内按顺序逐项 `await`（`:20-45`）；单项抛异常只记日志、不中断后续项（`:104-111`）；执行中允许用户改动列表（`:137-173`）；`InterruptActionSetAsync` 通过取消令牌打断并等待收尾（`:77-91`）。
- 状态机：`Normal →(触发) Invoking →(完成且启用恢复) IsOn →(恢复) Reverting → Normal`；未启用恢复时完成后直接回 Normal（`ActionSet.cs:48-70`）。
- 内置：广播信号、运行程序/命令/文件、显示提醒、等待时长、修改应用设置、天气提醒、退出、重启（`App.Services.xaml.cs:284-291`）。

**管线语义**（`AutomationService.cs:117-168`）
1. 触发器 `Trigger()` → 自动化总开关开着、行动组启用、（启用恢复时）当前状态为 Normal → 若启用条件则规则集必须成立 → 执行行动组。
2. 触发器 `TriggerRevert()` → 仅当行动组处于 IsOn → 恢复行动组。
3. 规则集 `StatusUpdated` → 对所有“IsOn、启用恢复、启用条件”的工作流重新求值，规则集不再成立就恢复。

所以“启用恢复”的工作流表达的是一段**状态**（条件成立期间保持，结束时撤销），不启用恢复的表达的是一次**事件**。可恢复的典型实现是“修改应用设置”行动：触发时按行动组 Guid 加一层设置叠层，恢复时移除该叠层，而不是记住旧值再写回（`ClassIsland/Services/Automation/Actions/ModifyAppSettingsAction.cs:42-60`）。

**解耦用的两个内置对子**
- “广播信号”行动 ↔ “收到信号时”触发器：按信号名匹配，一个工作流可以驱动另一个；信号可带“恢复”方向（`ClassIsland/Services/Automation/Triggers/SignalTriggerHandlerService.cs:12-32`，`SignalTrigger.cs:24-36`）。
- “调用 Uri 时”触发器：外部程序或快捷方式通过 `classisland://` URI 触发工作流（`ClassIsland/Services/Automation/Triggers/UriTrigger.cs`）。

**安全相关**：`--safe` 启动时不加载任何触发器、不订阅规则变化（`AutomationService.cs:76,193`）；档案不受信任时不执行时间点行动（`:91`）。

---

## 7. IPC

**方案**（https://docs.classisland.tech/dev/ipc/ ，`DOC:src/dev/ipc/README.md:3-11`）
- 传输：本机命名管道；库：`dotnetCampus.Ipc` 2.0.0-alpha410（`ClassIsland.Shared.IPC/ClassIsland.Shared.IPC.csproj:20`）。
- 客户端库：NuGet 包 `ClassIsland.Shared.IPC`，里面是管道名常量、`IpcClient` 封装、公开服务接口和事件 ID 常量；CI 目标框架 `net10.0;net472`，CI-master 是 `net8.0;net472`（`…csproj:4-5`）。外部程序必须是 .NET。
- 管道名：`ClassIsland.IPC.v2.Server`（`ClassIsland.Shared.IPC/IpcClient.cs:14`）。
- 服务端在 `AppStarted` 之后才开始监听（`App.axaml.cs:1035-1036`）。

**两种通信形态**
1. 远程对象（RPC）：接口标 `[IpcPublic(IgnoresIpcException = true)]`，由 dotnetCampus.Ipc 的源生成器产生代理与对接代码。宿主侧 `IpcProvider.CreateIpcJoint<TInterface>(实现对象)`，客户端 `client.Provider.CreateIpcProxy<TInterface>(client.PeerProxy)`，之后像本地对象一样调用（`DOC:src/dev/ipc/ipc.md:28-51`）。
2. 路由通知（事件）：`JsonIpcDirectRoutedProvider`，按字符串 ID 推送，可带一个 JSON 序列化的对象。客户端必须在 `Connect()` 之前 `AddNotifyHandler(id, handler)`（`DOC:src/dev/ipc/ipc.md:25-26,53-79`）。宿主侧对每个已连接对端调用 `NotifyAsync`（`ClassIsland/Services/IpcService.cs:42-60`）。

**对外公开的服务**（`DOC:src/dev/ipc/reference.md:5-14`；接口在 `ClassIsland.Shared.IPC/Abstractions/Services/`）

| 接口 | 内容 | 宿主对接位置 |
| --- | --- | --- |
| `IPublicLessonsService` | 当前课表、当前/下一时间点与科目、距上课/下课剩余时间、`CurrentState`、按日期取课表 | `ClassIsland/Services/LessonsService.cs:699` |
| `IPublicProfileService` | 当前档案、保存档案、临时层课表与换课操作、是否受信任 | `ClassIsland/Services/ProfileService.cs:84` |
| `IPublicUriNavigationService` | `Navigate(uri)`、`NavigateWrapped(uri)` | `ClassIsland/Services/UriNavigationService.cs:26` |
| `IFooService` | 测试用 | `App.axaml.cs:974` |

做法是让内部服务接口继承公开接口（如 `IUriNavigationService : IPublicUriNavigationService`），对外只对接公开的那一部分。

**内置事件 ID**（`ClassIsland.Shared.IPC/IpcRoutedNotifyIds.cs:11-26`）：`classisland.lessonsService.onClass`、`.onBreakingTime`、`.onAfterSchool`、`.currentTimeStateChanged`，都不带参数；由 `LessonsService` 在对应内部事件里广播（`LessonsService.cs:723-738`）。

**连接模型**：双向对等。客户端 `Connect()` 时自己也起一个随机名管道服务端（`IpcClient.cs:42-47`）；宿主在 `PeerConnected` 时反向连回去并记入已连接列表，断开时移除（`IpcService.cs:29-40`）。

**宿主自己也是客户端**：第二个实例带 `--uri` 启动时，通过 IPC 调已运行实例的 `IPublicUriNavigationService.Navigate` 后退出（`ClassIsland/Program.cs:146-153`）。这也意味着外部程序借 `Navigate` + “调用 Uri 时”触发器可以驱动任意工作流。

**插件扩展 IPC**
- 文档称“支持通过插件扩展 IPC 接口”，但没有内容。
- 从接口看可行：`IIpcService` 是公开服务，暴露 `IpcProvider`、`JsonRoutedProvider` 和两个广播方法（`ClassIsland.Core/Abstractions/Services/IIpcService.cs:9-34`）。插件可以对接自己的 `[IpcPublic]` 接口、用自定义 ID 广播。
- 未确认：服务端启动之后再 `CreateIpcJoint` 是否有效（宿主自己的对接都发生在启动前）；本次没有找到实际这么做的插件。

**访问控制**：ClassIsland 的 IPC 代码里没有任何鉴权或对端校验逻辑，凡是能连上该管道的本机进程都能调用公开服务（包括写档案的方法）。dotnetCampus.Ipc 的帧格式与管道 ACL 默认值：未确认（没有读该库源码）。

---

## 8. 配置、数据目录与原生依赖

**插件配置目录**（https://docs.classisland.tech/dev/plugins/basics.html ，`DOC:src/dev/plugins/basics.md:66-109`）
- 约定位置 `<数据根>/Config/Plugins/<id>/`，宿主在 `Initialize` 前建好并通过 `PluginBase.PluginConfigFolder` 给出（`PluginService.cs:209-211`）。
- 里面放什么、什么格式由插件自定。官方提供 `ConfigureFileHelper.LoadConfig<T>(path)` / `SaveConfig<T>(path, obj)` 读写 JSON，推荐“对象属性变化即保存”。
- 文档警告不要把配置放在安装目录：不会被备份，更新时会被删除（`basics.md:107-109`）。对应实现：更新是整目录删除重建（`PluginService.cs:88-97`）；备份范围包含整个 `Config` 目录（`ClassIsland/Services/FileFolderService.cs:115-119`）。
- 没有强制：IC 2.x 不用这个目录，名单与历史放 `%AppData%\IslandCaller`，设置放注册表 `HKCU\Software\IslandCaller`，另提供自己的 `.iscdoc` 导入导出（`IC:README.md` “我的数据保存在哪里”）。这样的数据不在宿主的备份与迁移范围内。
- 扩展点的“每实例设置”不进插件配置目录，由宿主保存：触发器、规则、行动的设置随自动化配置 JSON 一起存（第 6.1 节）；组件的设置由 `ComponentBase<TSettings>` 封装，主界面上每个摆放的组件各自独立（`DOC:src/dev/components.md:79-114`）。提醒提供方设置的存放位置本次未核对。

**原生 DLL**
- 托管侧 P/Invoke 的库由 `PluginLoadContext.LoadUnmanagedDll` 解析（`PluginLoadContext.cs:89-100`）：Windows/Linux 用 `AssemblyDependencyResolver.ResolveUnmanagedDllToPath`，即按入口程序集 `.deps.json` 找 NuGet 原生资产（`runtimes/<rid>/native/`）与插件目录；macOS/Android 用自写解析器，按“插件目录 → `runtimes/<平台>/native` → `runtimes/<平台>-<架构>/native`”找（`:125-180`）。找不到返回 0，交回运行时默认探测。
- WinRT 投影程序集是例外，强制用宿主的（`:53-58`）。
- 清单没有架构字段，原生库与宿主进程架构不符时的行为没有专门处理（未确认，推断为加载时抛 `BadImageFormatException` 或 `DllNotFoundException`）。
- 实例：IC 1.x 带一个 C++ 写的 `Core.dll`（随机算法、TOTP、Windows Hello），C# 侧用写死的相对路径 `[DllImport(".\\Plugins\\Plugin.IslandCaller\\Core.dll", CallingConvention = Cdecl, CharSet = Unicode)]` 调用（`IC@1.0.4.0:IslandCaller.PluginForClassIsland/Models/Core.cs:8-23`）。这种写法依赖进程当前目录，绕过了宿主的解析器；2.x 已去掉原生核心，全部改为 C#。

**外部 exe**
- 宿主没有任何专门支持：没有清单字段、没有启动或回收机制。插件包里的任何文件都会被原样解压到 `Plugins/<id>/`，插件自己负责使用。
- 实例：IC 2.x 在包根目录带一个 AOT 编译的 `IslandCaller.UrlHandler.exe`，发布脚本会检查它确实在 `.cipx` 根目录（`IC:scripts/Package-Release.ps1:115-118`）；插件运行时用 `typeof(X).Assembly.Location` 定位自己的目录找到它（`IC:IslandCaller.Plugin2/Services/IpcLiteService.cs:174-186`）。

---

## 9. 安全与稳定性

**信任模型：完全信任，无隔离**
- 没有签名校验：`PluginService.cs`、`PluginMarketService.cs`、`PluginLoadContext.cs`、`PluginsSettingsPage.axaml.cs` 中没有任何证书、签名相关代码。
- 没有权限声明：清单没有权限字段。
- 没有沙箱：插件在宿主进程内、同权限运行；`AssemblyLoadContext` 只隔离程序集版本，不是安全边界。
- 用户侧的唯一防线是首次进入插件页时的告知，同意前不能安装（`PluginsSettingsPage.axaml.cs:299,557-560`）。原文：“插件可以以 ClassIsland 的身份使用各项系统资源并请求任意权限，还可以自由访问设备上的所有文件。请不要安装来路不明的插件…”（`ClassIsland/Views/SettingPages/PluginsSettingsPage.axaml:812`）。
- 市场侧的防线是人工审核：必须开源、托管在 GitHub、以 PR 提交清单（`DOC:src/dev/plugins/publishing.md:49-55,127`）。审核标准细则：未确认。
- 集控策略（`ClassIsland.Shared/Models/Management/ManagementPolicy.cs`）里没有限制插件的字段；集控只会收到插件安装/卸载的审计事件和插件列表（`PluginService.cs:242-266`）。

**初始化异常**
- 每个插件的“建加载上下文 → 找入口 → `Initialize`”包在一个 try/catch 里；失败置 `LoadStatus = Error` 并保存异常对象，继续加载下一个（`PluginService.cs:188-236`）。主机建好后统一写警告日志（`App.axaml.cs:728-735`）。
- 插件页按四种状态显示：NotLoaded / Loaded / Disabled / Error（`ClassIsland.Core/Enums/PluginLoadStatus.cs`）。
- 初始化失败不会自动禁用，下次启动还会再试。
- 注意点：`Initialize` 抛异常之前已经执行的 `services.AddXxx` 不会回滚，半注册状态会留在主机里（推断）。

**运行期崩溃：按堆栈归因并自动禁用**
- 入口：UI 线程未处理异常、未观察的 Task 异常、AppDomain 未处理异常都汇到 `ProcessUnhandledException`（`App.axaml.cs:347-381,392-457`，`ClassIsland/Services/DiagnosticService.cs:188-215`）。
- 归因：遍历异常（含内层异常）的堆栈帧，取每帧方法所属程序集的加载上下文，是 `PluginLoadContext` 就把对应插件记为嫌疑（`DiagnosticService.cs:274-304`）。
- 处置：设置项 `AutoDisableCorruptPlugins`（默认 true，`Settings.cs:1891`）开启时，给嫌疑插件写 `.disabled`，并记下“上次会话禁用过插件”（`DiagnosticService.cs:311-342`）。
- 告知：崩溃窗口顶部列出嫌疑插件，提示先向插件作者反馈（`App.axaml.cs:429-437`）；下次启动弹通知说明已自动禁用，带“打开插件设置”“管理异常插件行为”两个按钮（`App.axaml.cs:1047-1071`）。
- 启动完成后的非致命异常允许用户选择忽略并继续运行（`App.axaml.cs:449-455`）。“教学安全模式”下可配置为自动退出、静默重启、只发通知或直接忽略（`:459-488`）。
- 局限：只对托管异常有效。插件带的原生代码崩溃（访问冲突等）不经过这条路径，无法归因（推断）。

**宿主级兜底**
- 启动计数：启动时把计数写入 `<数据根>/.startup-count`，启动完成或正常退出时删除；连续累计到 5 次未成功，询问是否进入恢复模式（`App.axaml.cs:651-677,1042,326-345`）。
- 恢复模式可以“以安全模式重启”（`ClassIsland/Views/RecoveryPages/HomePage.axaml.cs:57`）或重置（会删除整个 `Plugins` 目录，`:190-193`）。
- 安全模式 `--safe`（`-s`）：完全跳过 `InitializePlugins`（`App.Services.xaml.cs:350`），同时不加载自动化触发器（`AutomationService.cs:76,193`），主题服务也跳过主题包安装与主题加载（`ClassIsland/Services/XamlThemeService.cs:87,101`）。
- 行动、规则的异常被各自的服务捕获（第 6.1 节）。触发器的 `Loaded()` 调用处没有 try/catch（`AutomationService.cs:355`），异常会走全局崩溃处理；组件、设置页是否有专门隔离本次未逐一核对。

---

## 10. 分发

**流程**
1. 作者在自己的 GitHub 仓库发 Release：标签必须严格是 `a.b.c.d`，资产里有 `.cipx`，发行说明里带一段 HTML 注释 `<!-- CLASSISLAND_PKG_MD5 {"文件名": "MD5"} -->`（`DOC:src/dev/plugins/publishing.md:95-120`）。`dotnet publish -p:CreateCipx=true` 会一并生成 `.cipx` 和含该注释的 `checksums.md`（`ClassIsland.PluginSdk.targets:7-35`，`ClassIsland.PluginSdk/generate-md5.ps1:22-25`）。
2. 作者向 IDX 提 PR，在 `index/plugins-v2/<id>.yml` 放一份带仓库字段的清单；PR 触发校验工作流（`IDX:.github/workflows/validate-pr.yml`）。
3. IDX 每次 push 和每天定时运行生成器（`IDX:.github/workflows/gen-index.yml:3-6`）：对每份清单用 GitHub API 取仓库的 Release，按 `tagPattern` 过滤后取版本号最大的，找到 `.cipx` 资产，从发行说明里抽 MD5，汇总成索引（`GEN:ClassIsland.PluginIndexGenerator/Abstractions/Generators/MarketplaceIndexGeneratorBase.cs:71-101`，`GEN:…/Generators/PluginIndexGenerator.cs:12-51`）。
4. 产物 `index.zip`（内含 `index.json`、`index.v2.json`、`themes.json`）发到 IDX 的 `latest` Release，并上传到自建存储（`gen-index.yml:39-52`，`IDX:tools/upload.ps1`）。
5. 宿主从 `https://get.classisland.tech/d/ClassIsland-Ningbo-S3/classisland/plugin/index.zip?time=<时间戳>` 下载并解压到索引缓存目录（`PluginMarketService.cs:128-165,212`）。用户可在设置里添加自定义索引源，每个源是一个 zip 地址（`:207-220`，`ClassIsland.Core/Models/Plugin/PluginIndexInfo.cs`）。

**索引结构**（`ClassIsland.Core/Models/Plugin/PluginIndex.cs`、`PluginIndexItem.cs`；并核对了 2026-12-11 生成的 `index.v2.json`，共 68 个插件）
```json
{
  "DownloadMirrors": { "github": "https://github.com", "ghproxy": "https://ghfast.top/https://github.com", "moeyy": "…" },
  "Plugins": [ {
    "Manifest": { "Id": "…", "Name": "…", "Version": "2.1.0.4", "ApiVersion": "…", "EntranceAssembly": "…",
                  "Readme": "{root}/<owner>/<repo>/raw/<assetsRoot>/README.md", "Dependencies": [], "…": "…" },
    "DownloadUrl": "{root}/<owner>/<repo>/releases/download/<tag>/<资产名>.cipx",
    "DownloadMd5": "…",
    "RealIconPath": "{root}/<owner>/<repo>/raw/<assetsRoot>/icon.png",
    "DownloadCount": 19566,
    "StarsCount": 27
  } ]
}
```
- 镜像：所有地址里的 `https://github.com` 被替换成 `{root}` 占位符（`MarketplaceIndexGeneratorBase.cs:51-52,100`），客户端按用户选的镜像替换回去（`PluginMarketService.cs:426-439`）。镜像表来自 `IDX:base.json`。
- 下载量是该仓库所有 Release 资产下载数之和，星标数取仓库星标（`MarketplaceIndexGeneratorBase.cs:95-96`，`PluginIndexGenerator.cs:34-35`）。

**校验**
- 算法 MD5，下载后比对不通过即抛异常、不进入待安装目录（`PluginMarketService.cs:352-357`，`ClassIsland.Core/Helpers/ChecksumHelper.cs:51-71`）。
- MD5 与包出自同一个 Release、同一个发布者，只能发现传输损坏，不能证明来源。
- 设置项 `IgnoreSslForPluginMirrors` 打开时，下载索引和插件期间会全局关闭证书校验（`PluginMarketService.cs:116-121,364-369`）。
- 本地 `.cipx` 安装不做任何校验。

**两个值得注意的事实**
- 索引里的 `Manifest` 来自 IDX 仓库里那份 yml，不是包内的 `manifest.yml`；生成器只覆盖 `Version`（取 Release 标签）和 `Readme`（`PluginIndexGenerator.cs:24-26`）。两者会漂移：IC 在索引里是 `ApiVersion 2.0.2.0`、无依赖（`IDX:index/plugins-v2/IslandCaller.Plugin2.yml:13`），包内清单是 `apiVersion 2.1.1.0`、三个可选依赖。市场的依赖解析与兼容过滤用的是索引那份。
- 与 Inkeys 直接相关：1.x 索引里已有 `InkeysCI_Linkage`（`IDX:index/plugins/InkeysCI_Linkage.yml`，`apiVersion 1.6.0.5`），2.x 索引目录里没有对应条目。

组织下另有 `KhaslanaMarketplace`（“市场基础设施”）和 `PhainonDistributionCenter`（“分发系统”）两个仓库，可能是下一代市场；本次未调研，与现行索引的关系未确认。

---

## 11. IslandCaller 具体做了什么

**先澄清形态**：现行 2.x 的 IslandCaller **没有独立的外部主程序**。点名逻辑、悬浮窗、结果窗口全部在 ClassIsland 进程内作为插件运行；仓库里唯一的外部进程是一个很小的 URL 协议处理程序。它也**不使用** ClassIsland 官方 IPC 库（全仓库没有对 `ClassIsland.Shared.IPC` 或 dotnetCampus 的引用）。1.x 是“C# 插件 + 进程内 C++ 原生核心 DLL”，同样没有外部进程（第 8 节）。

**向宿主注册的东西**（`IC:IslandCaller.Plugin2/Plugin.cs:34-53`）
- 一组自己的单例服务（状态、名单、历史、抽取核心、窗口管理、IpcLite 等）。
- 一个提醒提供方 `IslandCallerNotificationProviderNew`：点名结果用 ClassIsland 的提醒通道展示。
- 一个设置页 `SettingPage`。
- 四个行动：`IslandCaller.Call`（随机点名）、`IslandCaller.EnableHover`、`IslandCaller.DisableHover`、`IslandCaller.SwitchProfile`（带设置控件）。特性里 `addDefaultToMenu: false`，然后自己往 `IActionService.ActionMenuTree` 加一个“IslandCaller 行动”菜单组（`:111-122`）。
- 两条 URI 导航：`classisland://plugins/IslandCaller/Simple`（抽 1 人）与 `…/IslandCaller/Advanced/GUI`（打开自定义抽取窗口）（`IC:IslandCaller.Plugin2/Services/IslandCallerService.cs:98-108`）。
- 没有注册组件、触发器、规则。
- 真正的初始化都放在 `AppStarted` 里：加载设置、初始化服务、显示悬浮窗、启动 IpcLite、按需对接两个可选依赖插件；`AppStopping` 里停 IpcLite、注销远程扩展（`Plugin.cs:54-108`）。

**与外部进程的通信：自建“IpcLite”**（`IC:docs/IpcLiteDocs/README.md`，`IC:IslandCaller.Plugin2/Services/IpcLiteService.cs`）
- 传输：Windows 命名管道 `IslandCaller.Lite`，消息模式，同一时刻只服务一个客户端，一次连接一问一答后断开（`IpcLiteService.cs:13-15,31,161`）。
- 协议：UTF-8 JSON，JSON-RPC 2.0 风格信封外加自定的 `version: "1.0"`；目前只有一个方法 `getRandomStudent`，参数 `clientName`、`count`、`gender`、`notify`；错误码沿用 `-32700`（JSON 无法解析）、`-32600`（请求不合法）。附带请求与响应的 JSON Schema 文件。
- 服务端逐字段严格校验后才执行（`:224-295`）；读请求有 200 ms 超时和 1 MiB 上限（`:14-15,40-48`）。
- URL 协议链路：插件启动时在 `HKCU\Software\Classes\islandcaller` 注册 `islandcaller://`，命令指向插件目录里的 `IslandCaller.UrlHandler.exe "%1"`（`:167-217`）→ 该 exe 解析 URI 查询参数，连管道发一条 `notify = true` 的请求，打印响应后退出（`IC:IslandCaller.UrlHandler/Program.cs:25-57`）。
- 其他入口都在进程内：悬浮窗按钮、ClassIsland 行动、`classisland://plugins/…` URI、SuperAutoIsland 积木、RemoteCI 远程扩展。

**“课间禁用”状态怎么传递**
- 来源：进程内直接读宿主服务。初始化时取 `ILessonsService.CurrentState`，并订阅 `CurrentTimeStateChanged`（`IslandCallerService.cs:46,53,66-68`）。
- 计算：`IsTimeStatusAvailable = !(设置.下课禁用 && 当前状态 == Breaking)`；设置项变化时也重算（`:78-83`）。
- 聚合：`Status` 是一个响应式对象，`IsPluginReady = 四个服务已初始化 && IsTimeStatusAvailable && (当前空闲 || 允许打断)`（`IC:IslandCaller.Plugin2/Services/Status.cs:65-75`）。
- 消费：
  - 悬浮窗把按钮的可用状态绑定到 `IsPluginReady`，课间自动变灰（`IC:IslandCaller.Plugin2/ViewModels/HoverFluentViewModel.cs:73,94-96`）。
  - 所有点名入口最终都进 `ShowRandomStudent`，开头 `if (Status.IsPluginReady == false) return;`，不可用时静默不执行（`IslandCallerService.cs:210`）。
  - RemoteCI 桥在调用前自己再判一次，并把拒绝原因如实回给远端：课间 → `INVALID_REQUEST`“当前处于课间，点名未执行”，占用中 → `BUSY`（`IC:IslandCaller.Plugin2/Extensions/RemoteCiBridge.cs:184-223`）。
- 对外部进程：**状态没有传出去**。
  - IpcLite 没有状态查询方法，也没有任何推送。
  - `notify = true` 时服务端调用 `ShowRandomStudent` 后无条件回“点名成功。”，即使该调用因课间被静默拦下（`IpcLiteService.cs:117-131`）。
  - `notify = false` 时走 `GetRandomStudents`，这条路径完全不看 `Status`，课间也会返回名单（`IpcLiteService.cs:135`，`IslandCallerService.cs:189-197`）。
  - 所以“不可用时段禁用”只在进程内成立；外部调用方既看不到状态，也可能拿到与界面不一致的结果。这与 RemoteCI 桥的如实回执形成对照。

---

## 12. 值得借鉴的设计（对原生 C++ 宿主仍然成立）

**包与清单**
1. 包 = 普通 zip 改扩展名，清单放根目录，包内容就是可直接运行的目录。宿主在执行任何插件代码之前只需读清单就能做全部决定（展示、依赖、兼容、是否加载）。
2. 清单分两层：运行时清单随包走，市场清单是它的超集（多出仓库与下载字段）并只给索引工具用。借鉴时应让索引从包内清单生成，避免第 10 节那种两份清单漂移。
3. 清单里声明支持的平台。ClassIsland 只给警告；对原生宿主应换成“架构”（x86/x64/ARM64）并硬性拒绝不匹配的原生插件。

**安装与生命周期**
4. 安装、更新、卸载全部推迟到“下次启动、加载任何插件之前”：待安装包目录 + 插件目录里的 `.uninstall` / `.disabled` 标记文件。没有文件占用问题，没有运行期卸载的复杂度，状态靠文件系统自描述、不依赖宿主配置文件。原生 DLL 加载后文件被锁、卸载又不安全，这套做法对 C++ 宿主比对 .NET 更合适。
5. 更新时保留用户的禁用状态；卸载在重启前可以撤销。
6. 安装目录（可随时整体替换）与配置目录（持久、纳入宿主备份）严格分开，按插件 id 命名，目录由宿主建好再交给插件。
7. 插件接口只有一个初始化入口，其余时机通过订阅宿主事件获得；明确区分“注册阶段（宿主服务尚不可用）”与“启动完成之后”。
8. 开发期开关：命令行指定一个外部插件目录直接从构建输出加载，配合工程启动配置实现一键调试，不必每次打包安装。

**依赖与扩展点**
9. 依赖用 `id + 是否必选` 声明，按依赖深度排序加载，缺必选依赖只让该插件失败。借鉴时应补上真正的环检测和版本范围。
10. 可选依赖的运行时探测模式：先查“某插件是否已加载”，再取其服务；对方缺失时本插件功能降级而不是启动失败。
11. 扩展点的统一形状：稳定的字符串 ID（或 GUID）+ 元数据（名称、图标、说明）+ 工厂 + 可选的设置界面 + 以 JSON 持久化的每实例设置。宿主只按 ID 查注册表；ID 冲突在注册时立即报错；已保存数据里引用了未注册的 ID 时保留数据但令其失效（规则按 false、触发器不加载），插件装回来即恢复。
12. 宿主自己的内置功能走与插件完全相同的注册接口，接口因此天然被持续验证。
13. 注册时记录“来源插件”，用于界面标注和问题归因。ClassIsland 只给组件做了，应覆盖所有扩展点。
14. ID 改名的迁移表：`[MigrateFrom]`、未知 ID 迁移钩子，让已保存的用户数据跨版本存活。
15. 为插件保留独立的 URI 命名空间（`…://plugins/<插件>/…`），宿主自己的域不对插件开放；未命中时向上找父路径。

**自动化管线**（第 6.1 节，整体可移植，因为三类契约都只依赖“字符串 ID + JSON 设置 + 少量回调”）
16. 三分法：触发器是带装卸生命周期的事件源，规则是无状态的同步谓词，行动是可等待、可中断、可恢复、可报进度的执行体。三者正交组合成工作流。
17. 规则的“变化通知”与“求值”分离：提供方只说“可能变了”，使用方重新求值。简单且不易漏。
18. “可恢复”语义：一个工作流既能表达一次性事件，也能表达“条件成立期间保持、之后撤销”的状态；撤销用“按行动组标识的设置叠层”实现，而不是保存旧值写回，多个工作流叠加时不会互相覆盖。
19. 信号行动 ↔ 信号触发器、URI 触发器：用宿主内置的一对通用部件完成工作流之间、外部程序与工作流之间的解耦，插件不必为“被别人触发”各自发明接口。
20. 逐项容错：单个行动、单条规则出错只记日志并取保守结果，不拖垮整条管线。

**稳定性**
21. 插件加载状态四态并保留错误信息，在插件页直接可见。
22. 崩溃归因 → 自动禁用 → 下次启动明确告知并给出入口，且用户可以关掉自动禁用。归因手段需要换成原生可用的（见下节第 8 条），但这条用户流程值得照搬。
23. 启动失败计数文件 + 恢复模式 + “安全模式”启动参数（跳过全部插件）。实现极简，对原生宿主同样有效，而且能兜住无法归因的原生崩溃。
24. 首次使用插件功能前的明确风险告知与同意。

**IPC 与外部联动**
25. 对外只暴露专门裁剪过的公开接口，而不是内部服务本身；事件用带命名空间的字符串 ID 广播；管道名里带协议代际。
26. 宿主自己用同一套 IPC 做单实例转发，等于给 IPC 加了一条始终在跑的回归路径。
27. IslandCaller 的 IpcLite 是语言中立做法的小样本：命名管道 + UTF-8 JSON + JSON-RPC 风格信封 + 协议版本字段 + 随文档发布的 JSON Schema + 严格校验 + 大小与时间上限。原生宿主可以直接采用这一类协议。
28. IslandCaller 的状态聚合：把多种“不可用原因”收敛为一个就绪布尔量，所有入口走同一个准入点，界面绑定同一状态。借鉴时要补它缺的那一半：对外接口必须能查询状态，且拒绝时如实返回原因（RemoteCI 桥是正例，IpcLite 是反例）。

**分发**
29. 清单仓库 + PR 审核 + CI 定时聚合生成单个索引文件；下载地址用 `{root}` 占位符配镜像表；按宿主代际分索引文件；客户端缓存索引、定期刷新。整套不需要自建服务端。
30. 借鉴时应补强：校验和换成 SHA-256，并让校验和（或签名）来自与包不同的信任源；本地安装也应校验；不要提供全局关闭证书校验的开关。

---

## 13. 不能直接照搬的部分

以下做法之所以成立，是因为宿主与插件同为 .NET、共享同一个 DI 容器与类型系统。

1. **把宿主的 DI 容器直接交给插件**（`Initialize(HostBuilderContext, IServiceCollection)`）。
   依赖：插件与宿主对 `IServiceCollection`、服务接口有完全相同的类型定义，注入靠运行时反射构造。
   C++ 宿主：没有可共享的容器。C++ 插件之间连 `std::function`、虚表布局都不保证兼容；C# 插件运行在另一个运行时里，根本看不到 C++ 对象。必须改成显式的宿主 API 表（C ABI 函数指针或 COM 风格接口）加注册函数。

2. **靠反射找入口类并实例化**（特性或基类 + `Activator.CreateInstance`）。
   依赖：程序集自带完整元数据。
   C++ 宿主：原生 DLL 没有反射，只能约定固定的导出符号。C# 插件需要宿主内嵌 .NET 运行时（或放到独立进程），再由一层托管引导代码做反射，等于两套入口约定。

3. **`AssemblyLoadContext` 隔离 + 回落默认上下文共享宿主程序集**。
   依赖：CLR 按“程序集实例”判定类型同一性，并能让同名程序集的不同版本共存。
   C++ 宿主：没有对应机制。同名 DLL 在进程里只会加载一份；不同编译器或运行库版本之间不能跨边界传 `std::string`、容器、异常，也不能跨边界分配与释放内存。隔离只能靠“接口只用 C 兼容类型、谁分配谁释放、不跨边界抛异常”的纪律，或者进程隔离。

4. **整个 `ClassIsland.Core` 的 public 类型就是插件 API**，插件甚至直接改宿主的静态集合（IC 往 `IActionService.ActionMenuTree` 里加项）。
   依赖：.NET 按名称绑定成员，宿主增删字段、调整类布局不会破坏已编译的插件；成员缺失也只在调用点抛异常。
   C++ 宿主：类布局、内联函数、模板实例、虚函数顺序任何一处变化都是二进制不兼容，后果是未定义行为而不是异常。能给插件的只能是一个很窄、显式版本化、只增不改的接口面。

5. **`apiVersion` 只做代际下限，小版本不兼容留到运行期暴露**。
   依赖：CLR 的延迟绑定让“不兼容”退化成可捕获的异常，宿主还能据此归因并禁用插件。
   C++ 宿主：ABI 不匹配没有“延迟失败”。必须在加载 DLL 后、调用任何业务函数前做严格握手：主版本必须相等、插件要求的次版本不高于宿主、结构体带大小字段。清单里的版本也应在加载 DLL 之前先比一遍。

6. **插件间通过“共享接口程序集 + 同一容器注册 + 依赖方优先到被依赖方的加载上下文解析”来互调**。
   依赖：双方最终拿到同一个 CLR 类型。
   多语言下：C++ 插件与 C# 插件之间不存在共同的类型；即便都是 C++ 也有第 3 条的 ABI 问题。可行的替代是由宿主充当中介：按“接口 ID + 版本”登记的服务表（内容是 C ABI 函数表），或者消息/事件总线（如第 6.1 节的信号机制，载荷用 JSON）。IC 对 RemoteCI 的反射桥在 C++ 里没有等价物。

7. **UI 扩展 = 插件交出控件类型，宿主实例化后放进自己的可视树**（组件、设置页、行动/触发器/规则的设置控件）。
   依赖：同一个 UI 框架、同一个 UI 线程、同一套样式资源，控件还能直接绑定宿主对象。
   C++ 宿主 + 自绘界面：C# 插件无法提供能嵌进宿主渲染树的控件，C++ 插件也不应直接接触宿主的渲染内部。替代方向只有三类：声明式描述由宿主渲染（例如用 schema 描述设置项）、宿主提供受限的绘制/控件接口、插件自己开独立窗口。ClassIsland 的大多数扩展点（组件、设置页、各种设置控件）都落在这一条上，是照搬成本最高的部分。

8. **设置对象在宿主与插件之间共享同一实例**（`object` → `JsonElement` → 插件的 CLR 类型，界面改动通过属性变更通知实时作用到正在运行的行动）。
   依赖：反射反序列化到插件定义的类型，以及 `INotifyPropertyChanged`。
   跨语言：能共享的只有序列化后的数据。应定为“宿主持有 JSON，变更时回调通知插件重新读取”，并由插件提供默认值与校验。

9. **按托管堆栈归因崩溃**（栈帧 → 程序集 → 加载上下文 → 插件）以及**异常后可选择忽略并继续运行**。
   依赖：托管异常携带完整堆栈，且抛出后进程状态通常仍然一致。
   C++ 宿主：访问冲突之类的原生崩溃之后进程状态不可信，不能继续运行；归因要靠崩溃时的模块地址范围或转储分析，并用“上次崩溃标记文件”在下次启动时处置。C# 插件里的托管异常可以在托管边界上截住，但一旦以异常形式穿过原生边界同样是未定义行为。想要 ClassIsland 那样“坏插件不拖垮宿主”的效果，对不可信的插件只能放到独立进程。

10. **IPC 选型**（dotnetCampus.Ipc：源生成的远程对象代理、.NET 对象的 JSON 路由）。
    依赖：两端都是 .NET；外部客户端被限定为 .NET Framework 4.7.2+ 或现代 .NET。
    C++ 宿主：无法作为服务端使用该库，也不应把外部程序限定在某一种语言。应采用语言中立的线协议（第 12 节第 27 条）。它的分层思路（公开接口子集、字符串事件 ID）可以保留，库本身不能用。

11. **原生依赖的解析**（`AssemblyDependencyResolver` 读 `.deps.json`，按 `runtimes/<rid>/native` 找库）。
    依赖：.NET SDK 的生成产物与运行时的探测约定。
    C++ 宿主：加载原生插件及其依赖 DLL 要自己控制搜索路径（以插件目录为起点的显式路径加载），并防止不同插件的同名依赖互相顶替。IC 1.x 用进程当前目录的相对路径 `DllImport` 是这里的反面例子。

12. **“不可卸载、重启生效”背后的理由不同，但结论可以保留**。
    ClassIsland 不卸载是因为主机一旦构建，服务与静态注册表里到处是插件类型的引用；这是 .NET 容器模型带来的。C++ 宿主不卸载的理由是 `FreeLibrary` 之后任何残留的回调、线程、静态对象析构都会崩溃。做法相同，但不能沿用它“触发器可以运行期装卸”的那部分推论——那依赖 GC 回收实例，原生侧要显式定义每个扩展点对象的销毁时机与线程。

13. **完全信任 + 无签名**在 ClassIsland 是可接受的取舍（开源审核 + 告知），这条本身与语言无关，但风险量级不同：原生插件可以直接破坏宿主内存，且如果宿主以较高权限或特殊完整性级别运行，插件自动继承。是否照搬需要按宿主的实际权限单独评估，不能直接引用 ClassIsland 的结论。

---

## 14. 未确认事项

- dotnetCampus.Ipc 的帧格式、管道 ACL 默认值，以及对端身份校验能力（没有读该库源码）。
- 服务端启动后插件再对接 IPC 接口是否有效；是否有插件实际扩展了 ClassIsland IPC。
- 循环依赖、`Initialize` 半途抛异常后的半注册状态、原生库架构不符时的表现：均为读代码推断，未运行验证。
- 清单 `id` 含特殊字符或路径分隔符时的行为（代码未见校验）。
- SDK NuGet 版本与宿主版本的正式对应规则与支持周期（只观察到版本号同步）。
- 2.2 正式版是否把加载门槛提高到 `apiVersion 2.2.0.0`（开发分支当前仍是 `2.0.0.0`）。
- 插件市场的人工审核细则。
- `KhaslanaMarketplace`、`PhainonDistributionCenter` 与现行索引的关系；主题包体系（`ClassIsland.ThemeLoader`、`themes.json`）的细节。
- 官方文档缺失的部分（行动、触发器、规则提供方、扩展 IPC、API 版本）是否在别处有说明；本文这些部分只依据源码。

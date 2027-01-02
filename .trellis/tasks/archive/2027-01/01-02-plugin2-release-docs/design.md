# 设计

## 1. 版本规则

| 位 | 何时提高 | 对插件的影响 |
| --- | --- | --- |
| y | 改动或删除已有内容 | 必须重新构建并重新安装 |
| z | 增加服务、增加服务版本、改封装或文档 | 无 |

- `CheckAbi` 的逻辑不改，只改它旁边的注释。1.0 之后的规则不变。
- 不在 z 较新时拦截或提示：拦截违背“0.y 相同就兼容”，而已发布的 3.1.2 也无法补上提示。插件按服务查询来降级。
- 父任务原定“第 4 阶段升到 0.3.0”作废：第 3、4 阶段只增加服务时继续提高 z，有破坏性更改才升 0.3.0。

## 2. 清单

- 从 `Manifest`、`ParseManifest`、`InspectManifestText`、`ViewItem`、设置页删去 `minHostVersion`，连同 `Blocker::HostTooOld`。
- `HostEnvironment::hostVersion` 保留：`inkeys.hostinfo` 仍要报告宿主版本。
- i18n 键 `ThirdParty.Reason.HostTooOld` 与 `ThirdParty.Detail.MinHost` 从 20 种语言删除，由 `Scripts/i18n.ps1 sync` 重新生成键头文件。
- schema 删去该属性。schema 没有禁止多余属性，旧清单在编辑器里不会报错。

## 3. 版本号出现的位置

| 仓库 | 文件 |
| --- | --- |
| 两边 | `abi.h`：`INKEYS_PLUGIN_ABI_PATCH` 与两处“0.3.0”注释 |
| SDK | `build/Inkeys.Plugin.props`、`dotnet/src/Inkeys.Plugin/build/Inkeys.Plugin.props`、`Inkeys.Plugin.csproj`、`Inkeys.Plugin.Templates.csproj`、模板与示例的 `.csproj` 和 `plugin.json`、C++ 模板的 `plugin.json`、`plugin.hpp` 与 C# 源码里的“0.3.0”、schema 的 `sdk` 说明、README |
| 主仓库 | `plugin-host.md` 的 3.1、3.2、3.11 与第 4 节表格 |
| 官网 | 见第 4 节 |

- IslandCaller 与 SecRandom 的 `sdk` 仍是 0.2.0。规范里“外部仓库与主仓库的 SDK 版本必须一致”改为“0.y 必须一致”。两个插件的 README 有“失败只在 Inkeys 日志里写一条警告”的说法，一并改正，只动 README。
- C# 包换版本号后文件名随之变化，不会用到 NuGet 缓存里的旧包。`artifacts` 里的 0.2.0 包保留，SecRandom 仍引用它。

## 4. 官网文档

| 页 | 改动 |
| --- | --- |
| `windows.md`（新） | 查询窗口、三种点位、挂接状态、线程要求、失败与恢复、不进入定格画面 |
| `ui.md`（新） | 按钮查询与点击、按钮清单、移动主栏、状态订阅与读取、状态指示器 |
| `README.md` | 服务表由七项改为十一项，能力概述，版本号 |
| `lifecycle.md` | 服务一览、日志一节（位置、主动建立、查询、等级、32 MB 上限）、`OnStateChanged` |
| `versioning.md` | 按第 1 节重写规则与对照表，删去最低宿主版本一节 |
| `manifest.md` | 删去 `minHostVersion`，改写 `sdk` |
| `abi.md` | 新增的接收对象与句柄对象，0.y.z 说法 |
| `csharp.md`、两页快速开始 | 新服务的 C# 写法，包版本 |
| `samples.md` | Hello 新增的窗口与界面演示，日志位置 |
| `safety.md`、`settings.md`、`policy.md`、`bar.md` | 插件日志与宿主日志分清 |
| `ai.md` | 新服务的使用规则、日志、版本号 |
| `.vuepress/plume.config.ts` | 侧栏“宿主服务”增加两页 |

- “日志”逐处判断：插件自己写的在 `Logs\`；宿主记录的加载、隔离、注册等仍在 Inkeys 日志。不能整体替换。
- 按钮清单在官网放一份，SDK README 也保留一份供离线使用，用脚本核对两份内容一致。
- 示例代码先放进临时插件编译，再写进文档。

## 5. 兼容与回退

- 宿主改动不涉及插件目录、配置与用户数据；回退提交即可恢复。
- 已用 0.2.1 构建的插件在回退后的 0.2.0 宿主上仍能加载。

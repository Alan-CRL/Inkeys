# C# 插件 SDK：.NET 10 托管引导

## Goal

让插件作者可以用 C#（.NET 10）写出与 C++ 插件能力相同的插件。

父任务：`.trellis/tasks/12-12-plugin-framework`。已裁定事项见父任务 `design.md` 的 3.3。

**依赖**：第 1 步 `12-12-plugin-a-skeleton` 与第 2 步 `12-12-plugin-b-components` 完成后才能开始；C# SDK 是对它们已发布接口的封装，不为 C# 另开一套能力。

## Requirements

- C1 **运行时**：固定 .NET 10。一个进程内只有一份运行时，所有 C# 插件共用。只有存在已启用的托管插件时才启动运行时。
- C2 **系统范围**：Windows 7、8、8.1 上托管插件显示为“系统不支持”，不尝试加载；原生插件不受影响。
- C3 **托管引导**：宿主经 .NET 官方的原生承载接口启动运行时，由一个托管引导程序集加载各插件，每个插件一个独立的加载上下文。
- C4 **C# SDK**：封装第 1、2 步的全部接口；插件作者不需要直接写互操作代码。
- C5 **与 PptCOM 并存**：现有 .NET Framework 的 `PptCOM.dll` 继续工作，两种运行时同进程并存不互相影响。
- C6 **故障处理**：托管异常不得越过原生边界；未处理异常按第 1 步的规则归因并在下次启动禁用该插件。运行时缺失时，在插件页说明并给出处理办法。
- C7 **插件开发者流程（C#）**（用户 2026-12-12 提出，参照 ClassIsland）：与第 1 步给 C++ 作者的流程对等，形式换成 .NET 生态的习惯做法。规划本任务时细化，候选项：
  - SDK 以 NuGet 包提供，包内带生成目标（把清单与输出摆成标准插件目录）。
  - `dotnet new` 模板包。
  - 模板自带启动预设：启动 Inkeys 并用开发加载参数加载生成输出目录，Inkeys 路径取自环境变量。
  - 模板自带给 AI 编程助手看的说明文件。
  - C# SDK 与 C++ SDK 放同一个 SDK 仓库。
- C8 **验收插件：SecRandom 闪抽**（用户 2026-12-13 提出）：
  - 用 C# 写一个第三方插件，注册一个“闪抽”主栏按钮，点击后让外部的 SecRandom 执行一次快速抽取。作者为用户本人，放在新的独立仓库。
  - 与 SecRandom 的通信复用对方的集成 SDK：NuGet 包 `SecRandom.Integration.Client`（1.2.0，运行时目标 .NET 8 或兼容版本，GPLv3），快速抽取对应 v2 方法 `draw.quick.trigger`。要求桌面版 SecRandom 3.2.0 及以上并启用自动化 IPC，与 Inkeys 同机同用户。
  - SecRandom 不可用时按钮自动禁用：对方 SDK 已有状态接口（`PingAsync`、`GetIntegrationStatusAsync` 等），本任务一并实现。
  - 宿主里面向旧版 SecRandom 的三个内置组件（SecRandom 1 闪抽、SecRandom 2 闪抽、SecRandom 2 闪抽兼容）及其动作、配置键、文案、图标删除；随之不再有使用者的 `Helper.SecRandom.cppm`、`Helper/NamedPipe.h` 与 `ComponentActions` 里的后台请求管理一并删除。NamePicker 不动。布局里遗留的这三个旧 ID 由宿主清掉。
  - 参考文档：`https://secrandom.sectl.cn/dev/integration.html`、`https://secrandom.sectl.cn/dev/integration/api.html`。

## Out of Scope

- 进程外插件与面向其他语言的 SDK。
- 插件市场。

## Acceptance Criteria

- [ ] 用 C# 重写第 2 步的 Hello 示例，按钮、设置项、策略开关的行为与 C++ 版相同。
- [ ] SecRandom 闪抽插件启用后，主栏出现“闪抽”按钮；SecRandom 运行并启用自动化 IPC 时点击触发一次快速抽取；SecRandom 未运行或未启用自动化 IPC 时按钮为禁用态，恢复后自动变回可用。
- [ ] 宿主不再有 SecRandom 的内置组件；升级前布局里有这些组件的用户，升级后布局里不残留无法删除的条目。
- [ ] 没有启用任何托管插件时，进程内不加载 .NET 10 运行时。
- [ ] 启用托管插件后，PPT 联动照常工作。
- [ ] 在没有 .NET 10 运行时的机器上，托管插件不加载，插件页给出明确原因与处理办法，宿主其余功能正常。
- [ ] 托管插件抛出未处理异常时，宿主按规则处理，下次启动该插件被禁用并提示。
- [ ] Win32、x64、ARM64 三种架构的宿主都能加载同一个托管插件。

## 裁定记录（用户 2026-12-13 夜，Part B）

- **.NET 10 运行时从哪来**：只用系统已安装的；缺失时托管插件不加载，插件页说明原因并给出官方下载链接。不下载、不随包携带。
- **SecRandom 闪抽插件**：插件 ID `sectl.secrandom`；目录 `D:\Project\Inkeys\PlugIn\SecRandom`（新 git 仓库，分支 `main`，创建与 `git init` 已获批准）；许可证 GPL-3.0；作者 AlanCRL。
- **旧版 SecRandom 内置组件**：接受删除（Windows 7–8.1 用户从此没有 SecRandom 按钮）。
- **`NamedPipe.h`**：已由宿主 `Helper/` 移入内置 IslandCaller 插件目录（`Inkeys/Inkeys/Plugin/Builtin/IslandCaller/`，用户 2026-12-13 夜），归该插件所有，所以 C8 里“一并删除 `Helper/NamedPipe.h`”改为：删除 `Helper.SecRandom.cppm` 时去掉它对插件目录里那份的过渡包含，插件里的那份保留；`ComponentActions` 里无人使用的后台请求管理照删。
- **C# SDK 分发**（默认取法）：源码放 SDK 仓库 `dotnet/`；NuGet 包与 `dotnet new` 模板包在本机生成，不发布到 nuget.org；文档写到网站 `docs/plugin/` 的 C# 部分（简中）。
- **执行方式**：Part A 完成后接着做，不再停下等审阅：先调查（.NET 原生承载接口、SecRandom 集成文档）并写 `design.md`、`implement.md`，再 `task.py start` 实施。实机与提交留到用户回来。

## Open Questions

- 无（上面的裁定覆盖了原先四项）。

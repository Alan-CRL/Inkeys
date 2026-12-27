# nethost（.NET 原生承载）

插件宿主用它在需要时按需启动 .NET 10 运行时（`Inkeys.Plugin.Managed`）。

- 来源：.NET SDK 自带的 `Microsoft.NETCore.App.Host.win-<arch>` 10.0.16 包，`runtimes/win-<arch>/native/` 目录。
- `arm64/`、`x64/`、`x86/`：各架构的静态库 `libnethost.lib`（`/MT`、`_ITERATOR_DEBUG_LEVEL=0`）。使用前必须定义 `NETHOST_USE_AS_STATIC`。
- `nethost.h`、`hostfxr.h`、`coreclr_delegates.h`：三种架构的包里内容相同，只保留一份。
- 许可证：MIT（dotnet/runtime），见 `LICENSE.TXT`。

更新时从同一个包的同一版本整体替换，不要单独改其中的文件。

# Build and Compatibility

本文沿用根 Spec 的证据分级：`【直接确认】`、`【合理推断】`、`【待确认】`、`【历史/兼容】`。工程中存在某项配置，只能证明该构建入口被声明，不能证明产物已在对应系统或设备上运行验证。

## 主构建入口

日常验证用 `python Tests/run.py`（见 [testing.md](./testing.md)）：它构建优化过的 `Test | 当前设备原生架构`，只编受影响的测试；加 `--product` 时同时产出可直接运行的 `Build/<平台>/Test/Inkeys.exe`。

`【直接确认】` 需要手动构建整个解决方案时：

- 构建 `InkeysRepo.sln`，不要单独构建 `Inkeys/Inkeys.vcxproj`；
- 默认配置为 `Debug | ARM64`（用户 2026-12-23 裁定保留）；自动测试不受此影响，由 `Tests/run.py` 自行选用 `Test`；
- 当前主要开发机为 Windows 11 ARM64；
- 使用当前设备原生架构对应的 host `MSBuild.exe`（例如 x64 设备用 x64 host，ARM64 设备用 ARM64 host）；
- 构建超时至少 15 分钟：公共头文件或公共编译设置改动后全量重编约 8 分钟，中途一两分钟没有输出不代表卡死；
- 不涉及工程依赖的改动可以只做较小范围的静态检查；要确认产品能编译时，用上述 Solution 或 `python Tests/run.py --product --build-only`；
- 这是本机整体开发验证入口；本次发布流水线任务已明确授权独立构建。`PptCOM` 与 native 工程不再有项目依赖或自动复制，`PptCOM.cs` 等托管源码的实现或接口变化后，都必须另行手动同步新 DLL；TLB 变化时同步同次生成的 TLB，再验证 native。

等价参数形式为：

~~~text
MSBuild.exe InkeysRepo.sln /p:Configuration=Debug /p:Platform=<NativePlatform>
~~~

`MSBuild.exe` 的绝对路径取决于本机 Visual Studio 安装，不在 Spec 中硬编码。Release 或非当前原生架构（Win32/x64/ARM64 中未覆盖者）可以作为任务或风险要求下的额外平台证据，但不能替代 `Test | 当前设备原生架构` 的验证。构建是否通过必须引用具体任务验证记录，不能由本规范的入口说明推出。

`【直接确认】` 发布 CI 独立构建 `PptCOM/PptCOM.csproj` 和 `Inkeys/Inkeys.vcxproj`，以本次 artifact 交接 DLL/TLB。本机日常代理验证仍遵守上述 Solution 入口；独立 native 构建的 `SolutionDir` 默认回到仓库根，产物仍在 `Build/`。

## Solution 与工程配置事实

| 证据 | `【直接确认】`的内容 | 不能据此推出 |
| --- | --- | --- |
| `InkeysRepo.sln` | 声明 `Debug/Release × Win32/x64/ARM64` 与 `Test × x64/ARM64`；包含 `Inkeys`、`InkeysBase`、`InkeysApp`、`PptCOM`、`Tests` 与 `I18n` | 六种组合都已成功构建或运行 |
| `InkeysRepo.sln` / `Inkeys/Inkeys.vcxproj` | Inkeys 对 PptCOM 的 solution 依赖及两处 ProjectReference 已移除；测试工程保留，但三个 Release 配置均不默认构建测试 | native 构建会自动获得最新 DLL/TLB |
| `Inkeys/Inkeys.vcxproj` | Windows/Unicode 可执行程序，v143、SDK `10.0.26100.0`、C++20、`/utf-8`、module dependency scan、静态 CRT | 这些设置构成完整运行兼容矩阵 |
| `Inkeys/Inkeys.vcxproj` | 输出目录是 `Build/$(Platform)/$(Configuration)`；中间目录是 `Inkeys/Cache/...`；ARM64 定义 `IMGUI_DISABLE_SSE` | ARM64 已覆盖所有第三方库和 Office 组合 |
| `InkeysRepo.sln` 的项目配置映射 | 主 Solution 的各项配置把 `PptCOM` 映射到 `Release | Any CPU` | AnyCPU 与任意 Office 位数组合都已验证 |
| `.github/workflows/build-windows.yml` | PptCOM 单次 AnyCPU 构建后，Windows 2022 分别构建 native Release Win32/x64/ARM64 | 当前 CI 已实际完成构建或运行验证 |

## Vcpkg 集成

`【直接确认】` `Directory.Build.props`、`Directory.Build.targets`、`vcpkg.json` 和 `VcpkgTriplets/` 共同表明：

- 使用 manifest 模式，主 manifest 是 `vcpkg.json`；
- x86、x64、ARM64 使用仓库自定义静态 triplet；
- targets 在 C++ module 扫描前触发 manifest 安装目标；
- 构建说明不要求执行 `vcpkg integrate install`。

`vcpkg.json` 当前直接依赖并通过 overrides 固定：

| 包 | override 版本 |
| --- | --- |
| openssl | 3.0.8#2 |
| cpp-httplib | 0.22.0 |
| jsoncpp | 1.9.6 |
| libcuckoo | 0.3.1 |
| lunasvg | 3.5.0 |
| magic-enum | 0.9.7#1 |
| concurrentqueue | 1.0.4#1 |
| unordered-dense | 4.7.0 |
| spdlog | 1.17.0 |
| opencv4 | 4.10.0#3 |
| abseil | 20250512.1#0 |

`【直接确认】` `Vcpkg` 是第三方依赖子模块。本项目代码任务不得递归修改它；依赖变更应同时审查 manifest、triplet、许可和随附第三方产物。

## Scenario: OpenCV manifest 静态接入

### 1. Scope / Trigger

当任务引入或调整 OpenCV 时，使用根 manifest 和现有 x86/x64/ARM64 v143 静态 triplet；不直接修改 `Vcpkg/` port。

### 2. Signatures

~~~json
{
  "name": "opencv4",
  "default-features": false,
  "features": ["dshow", "msmf", "intrinsics", "thread"]
}
~~~

override 必须使用 `{"name":"opencv4","version":"4.10.0","port-version":3}`；该 port 在当前版本库采用 `version` 方案，不使用 `version-string`。

### 3. Contracts

- `builtin-baseline` 保持 `99a97de2cb371449d4fb9dc970f2ac562d689ec2`。
- 直接 feature 集合只有 `dshow`、`msmf`、`intrinsics`、`thread`；不启用 default features、world、FFmpeg、DNN、GUI、TBB 或 OpenMP。
- `VCPKG_CRT_LINKAGE` 和 `VCPKG_LIBRARY_LINKAGE` 均为 `static`，工具集为 v143。
- 对外许可声明复用 `ThirdpartyLicenses/Apache License 2.0`。

### 4. Validation & Error Matrix

| 条件 | 处理 |
| --- | --- |
| manifest 解析为其他 OpenCV 版本 | 停止，核对 baseline 和 override，不自动升级 |
| 安装 feature 出现额外项 | 停止，检查 `default-features:false` 和依赖图 |
| 产物出现 OpenCV/FFmpeg DLL | 停止，检查 triplet 和 OpenCV features |
| ARM64 完整 Solution 构建失败 | 保留 vcpkg/buildtrees 日志；不用动态链接或默认 features 规避 |

### 5. Good / Base / Bad Cases

- Good：`opencv4 4.10.0#3` 在 `arm64-windows-static-v143` 安装，只列出四个指定 feature，完整 Solution 通过。
- Base：官方 port 生成额外静态模块库；未被符号引用的对象不进入 EXE，不因此引入 overlay-port。
- Bad：使用 `opencv`、开启默认 features、新建重复 triplet 或在第一阶段修改 `BUILD_LIST`。

### 6. Tests Required

- JSON 解析并断言 baseline、dependency features 和 override。
- 按 [testing.md](testing.md) 运行 `python Tests/run.py --all --product`。
- 检查 `VcpkgInstalled/Arm64/vcpkg/status` 中版本/四个 feature，并用 PE 导入表确认最终 EXE 无 OpenCV/FFmpeg 动态依赖。

### 7. Wrong vs Correct

Wrong：`"opencv"` 或缺省 `default-features:false`。

Correct：使用上述 `opencv4` 对象和四个显式 feature，版本通过 `version` + `port-version` 锁定。

## PptCOM 构建链

`【直接确认】` `PptCOM/PptCOM.csproj` 是 .NET Framework 4.0、AnyCPU class library，引用 `Package/` 下的 Office/PowerPoint Interop。其 `ExportTlb` 构建后目标调用 SDK 4.0 的 `TlbExp.exe`，仅在自身输出目录生成 TLB，不复制 DLL/TLB。`Inkeys/PptCOM.dll` 与 TLB 均继续 Git 跟踪。修改 `PptCOM/PptCOM.cs` 或其他托管源码后（包括仅实现变化），必须先重建，再手动将 `PptCOM/bin/Release/PptCOM.dll` 拷贝到 `Inkeys/PptCOM.dll`；TLB 有变化时同步同次生成的 TLB。native 构建前核对源/目标 DLL 哈希；拷贝保留旧时间戳时要触发资源重编译，构建后运行 `.github/scripts/release-artifacts.ps1::Assert-EmbeddedPptCom` 核对 EXE 内嵌内容。CI 必须下载同次构建的两者并覆盖现有资源与 `#import` 位置。

## Scenario: Harness 发布边界与独立构建

### 1. Scope / Trigger

修改 native Harness 编译条件、Windows 发布 job或 artifact 交接时应用本合同。Win32 的 `Bar.Presentation.Test.cpp` 曾在 32 位宿主工具链报 C1002；独立 headless 测试成功不能代替主项目验证。

### 2. Signatures

~~~text
MSBuild PptCOM/PptCOM.csproj /p:Configuration=Release /p:Platform=AnyCPU
MSBuild Inkeys/Inkeys.vcxproj /p:Configuration=Release /p:Platform=Win32 /p:PreferredToolArchitecture=x64 /p:EnableUi3PresentationHarness=false
# Debug 默认 true；Release 默认 false；显式 true 保留测试入口。
~~~

`pptcom` job 输出 DLL 与同次 TLB 的 artifact ID，供 native 构建按 ID 下载。

### 3. Contracts

- `EnableUi3PresentationHarness` 决定编译宏 `INKEYS_TESTING` 的 0/1，所有测试代码共用这一个开关。关闭后移除 runner、授权测试实现及固定测试轨迹，保留无 fixture 时的产品输入/渲染连接；内部 Harness 参数必须在窗口初始化前非零退出，共用诊断与关闭监督不受影响。
- CI 显式 x64 宿主与目标架构分离；工程默认保留 ARM64 本机原生宿主，其余 64 位宿主选择相应工具。不得把 PreferredToolArchitecture 当作目标 Platform。
- `check → pptcom → build matrix → package → upload`。PptCOM 仅初始化 MSBuild、NuGet、.NET 4.0 引用程序集；native 仅初始化子模块/vcpkg，不做 .NET 安装或 solution NuGet restore。
- DLL 与同次 TLB 独立传递。下载以本次 job 的 artifact ID 为准，不按同名跨运行搜索。
- 每个 EXE 的 IDR_DLL1 字节 SHA-256 必须等于选定 DLL；检查不能执行 EXE。

### 4. Validation & Error Matrix

| 条件 | 处理 |
| --- | --- |
| 初始化、构建、artifact 上传/下载失败 | job 失败 |
| DLL/TLB 下载内容或 EXE 内嵌 DLL 不一致 | 阻止后续处理 |
| Release 收到内部 Harness 参数 | 初始化 GUI 前非零退出 |

### 5. Good / Base / Bad Cases

- Good：三架构都嵌入同一个选定 DLL。
- Base：本地随附 DLL/TLB 继续跟踪并由维护者手动同步。
- Bad：按名称消费旧 artifact，或仅禁用独立测试工程以处理主项目 C1002。

### 6. Tests Required

静态检查 YAML/PowerShell/工程 XML、job 依赖、Release 项目映射、工程属性 off/on 与实际宿主路径；独立 PptCOM DLL/TLB 生成且不覆盖本地资源；Win32 Release Harness off/on 构建；ARM64 Debug Solution 与 headless `--no-window`。产物模拟覆盖缺失输入、rerun 精确产物选择和清理。真实三架构 artifact 留待 Actions 验收。

### 7. Wrong vs Correct

~~~text
Wrong: msbuild InkeysRepo.sln Release，再按名称下载任意同名 DLL。
Correct: 独立构建 PptCOM → 选择本次 DLL/TLB ID → native 下载 ID 并构建 → Package 收集本次产物。
~~~

## 随附依赖与第三方边界

`【直接确认】` `Inkeys/additional/`、`Package/`、`ThirdpartyLicenses/` 和工程链接项可见 Dear ImGui、stb、WinToast、zip/hash、HiMsg、Office Interop 等随附代码或库。HiMsg 以 `Inkeys/additional/HiMsg` Git submodule 固定版本，并复用主仓 vcpkg 依赖；HiEasyX/EasyX 源码、头文件和静态库已删除。主项目还使用 Windows SDK/COM、D2D、DWrite、D3D11、DXGI、GDI+ 和 RealTimeStylus。

`【历史/兼容】` `Timeout/InkeysTimeout/json/` 内嵌一份 JsonCpp 源码；它不是主项目 vcpkg JsonCpp 使用方式的证据。除非任务明确覆盖 Timeout，不要把两套依赖路径合并。

## Windows 与架构：声明、配置与验证分开记录

| 级别 | 证据 | 结论 |
| --- | --- | --- |
| 项目声明 | `README.md` | 声明最低 Windows 7 RTM/SP0，并列出 32 位、64 位、ARM64 |
| 工程配置 | `InkeysRepo.sln` | 存在 Win32、x64、ARM64 的 Debug/Release 配置 |
| 工程配置 | `Inkeys/Inkeys.vcxproj` | 仅 `Release|Win32`、`Release|x64` 显式写 `MinimumRequiredVersion=6.01`；`Release|ARM64` 写 `6.02`；三个 Debug 配置未显式写该属性 |
| 工程配置 | `Inkeys/Inkeys.vcxproj` | ARM64 配置定义 `IMGUI_DISABLE_SSE` |
| 构建自动化配置 | `.github/workflows/build-windows.yml` | 被配置为构建 Release Win32/x64/ARM64；不是运行验证证据 |
| 兼容实现 | `Inkeys/IdtStart.cpp::GetWindowsVersion`、`Inkeys/IdtMain.cpp::wWinMain` | 启动时读取系统版本；部分 DPI API 通过动态加载并带回退 |
| 图形实现 | `Inkeys/IdtD2DPreparation.cpp::D2DStarup` | WARP 设备请求 D3D feature level 11.1/11.0，并创建 D2D device |
| 独立项目配置 | `Timeout/InkeysTimeout.sln` | 仅有 Win32/x64 的 Debug/Release；没有 ARM64 配置 |

`【待确认】` README 的支持声明没有在仓库内附带逐功能测试矩阵。Windows 7 是否要求 Platform Update、ARM64 的真实最低系统、各架构的 D2D/输入/Office/WPS 组合，以及 CI 最近是否成功，都不能由静态工程配置替代。

`【待确认】` `Timeout` 未被 `InkeysRepo.sln`、主项目、README 或当前 Windows CI 引用；目前只能确认它是仓库内独立 Win32 计时器工程，不能确认仍属于主产品发布范围。

## 后续构建变更的审查要求

以下除第一项外是根据当前构建结构形成的 `【合理推断】` 审查清单，不是声称仓库已有完整发布政策：

1. 日常构建与验证用 `python Tests/run.py`（`Test` 配置，自动选择对应架构的 MSBuild），见 [testing.md](testing.md)；确需直接构建 Solution 时，超时至少 15 分钟。
2. 新增源码、module、资源或 manifest 时，核对 `Inkeys/Inkeys.vcxproj` 的 Item 类型和条件配置。
3. 涉及平台宏、SIMD、指针宽度或 Win32 API 时，分别检查 Win32、x64、ARM64，而不是从单一配置外推。
4. 兼容性结论必须记录实际运行过的 Windows、架构和 Office/WPS 组合；未运行的只写“配置存在”或“项目声明”。
5. 不提交 `Build/`、`Inkeys/Cache/`、`VcpkgInstalled/`、`PptCOM/obj/` 等生成输出。

## 发布压缩包内容与命名

`【直接确认；发布要求】` `.github/workflows/build-windows.yml` 的三个完整发布 ZIP 保持原有顶层架构目录（`Inkeys`、`Inkeys64`、`InkeysArm64`），目录内仅含 `Inkeys.exe` 与 `Tips.txt`。不额外复制 README、NOTICE 或第三方许可证；仓库中的许可文件保持原位。更新 ZIP 根目录仍仅含 `Inkeys.exe`。

- 完整包：`Inkeys<editionDate>-<arch>.zip`。
- 更新包：`UpatePackage-Inkeys<editionDate>-<arch>.zip`，前缀按发布要求保留此拼写。
- `<arch>` 为 `x86`、`x64`、`arm64`，不附加渠道或中文版本标签。
- `<editionDate>` 使用源码完整字符串：当前 `3.0.0-20261010a`；后续源码改为 `3.0.0` 或 `3.0.1` 时，包名自然不再含日期后缀。
- `update.txt` 的九个下载 URL 与三个包大小字段必须对应上述更新包的实际名称与长度；哈希仍针对待替换 EXE。
- `Tips.txt` 的中英文快速开始文案由 workflow 生成，保留已有构建信息尾段。

验证应在隔离目录执行实际 `Compress-Archive` 命令，枚举三架构完整包与更新包的 ZIP entries，并检查带日期及纯版本号的名称、更新 URL、包大小和 Tips 文本。不能仅凭命令或仓库中存在文件推断发布包内容。

## ARM64 主机构建命令（2026-11-05）

- ARM64 开发机上用 arm64 版 MSBuild 主机整体构建：`<VS>\MSBuild\Current\Bin\arm64\MSBuild.exe InkeysRepo.sln -p:Configuration=Debug -p:Platform=ARM64 -m`。
- 增量链接偶发 `LNK1000` 崩溃，重跑即可，不视为代码问题。
- 新增 `.cppm` 必须同步 `Inkeys.vcxproj` 与 `.filters`（测试工程同理）。

## 本机构建的环境问题（2026-12-23 自用户全局说明移入）

以下都是执行环境问题，不要改工程或源码绕过。

- **`Path` 与 `PATH` 并存**：部分 Codex Windows 运行环境会同时带上两者，MSBuild 报 `MSB6001`、`MSB3883` 或 `System.ArgumentException`（`Key in dictionary: 'Path', Key being added: 'PATH'`）。`Tests/run.py` 已自动合并；只有直接调用 MSBuild 时才需要自己处理：在同一次 PowerShell 调用里先保存原值，执行 `Remove-Item Env:PATH -ErrorAction SilentlyContinue`，确认 `$env:Path` 仍完整（丢了就用保存的值恢复），设置 `$env:MSBUILDDISABLENODEREUSE = '1'`，再构建。
- **`Tests/run.py` 报“找不到 MSBuild”，但本机装有 Visual Studio**：先看是否正在更新。更新期间 `vswhere` 把安装标为不完整，默认不返回它；用 `vswhere -all -prerelease` 看 `isComplete`，或看有没有 `setup` 进程。等更新完成再构建，不要改用其他路径下的 MSBuild，以免混用新旧工具。

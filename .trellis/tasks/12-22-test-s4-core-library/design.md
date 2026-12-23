# S4 设计：产品静态库分层

总体方案见父任务 `design.md` §3，本文记录实际做法与偏差。

## 工程划分

| 工程 | 编译单元 | 内容 |
| --- | --- | --- |
| `Inkeys/InkeysBase.vcxproj` | 156 | 原先被无窗口测试工程重复编译的单元，另加从 `IdtMain.cpp` 拆出的全局变量 `IdtGlobals.cpp`、`IdtOffSignal.cpp` |
| `Inkeys/InkeysApp.vcxproj` | 184 | 其余产品源码、着色器、插件引导程序集 |
| `Inkeys/Inkeys.vcxproj` | 2（测试构建 3） | `IdtMain.cpp`、`Draw3.Win7Compat.cpp`、资源、清单、链接设置；测试构建另编入 `Tests/support/RecordStderr.cpp` |

共用设置在 `Inkeys.Compile.props`（编译与链接）和 `Inkeys.Configuration.props`（配置、中间目录、`Test` 配置、内存错误检查开关）。

## 关键做法

- **exe 直接链接库的目标文件**（`UseLibraryDependencyInputs=true`），不从 `.lib` 取。这样每个目标文件都会进入 exe，与迁移前完全等价，不存在“没被引用就静默丢弃”的问题。`Draw3.Win7Compat.cpp` 仍留在 exe 工程。
- **着色器与引导程序集移到 `InkeysApp`**，偏离父任务设计中“留在 exe 工程”。原因：测试程序也需要它们，且资源脚本只认输出目录；exe 通过属性取到同一位置。
- **`editionVersion`、`editionDate`、`buildTime` 留在 `IdtMain.cpp`**：CI 用正则从这个文件读取版本号。测试程序由 `Tests/support/ProductIdentity.cpp` 提供同名变量。
- **测试宏合并为 `INKEYS_TESTING`**：由 MSBuild 属性显式给出 0 或 1，源码里不再有默认值。CI 沿用 `EnableUi3PresentationHarness=false`，发布版恒为 0。
- 原设计列出的 9 个重名符号：7 个全局变量已移到 `IdtGlobals.cpp`；设置页测试伪造的 `I18n` 两个函数因分属不同程序，不再冲突，保留原样。

## 验证

`baseline.ps1` 从指定源码树按 CI 相同的参数构建三架构；`pecompare.py` 逐项对比导入表、延迟加载表、内嵌资源与头字段。结果见父任务 `research/implementation-results.md`。

## 回退

S3 的 C++ 部分与 S4 改动同一批工程文件，拆开后中间状态无法编译，因此合为一个可整体回退的提交。

# 测试

所有自动测试只有一个入口：`python Tests/run.py`。不要直接启动测试程序，也不要再写临时脚本；运行器负责构建、并行、隔离、诊断和留存结果。

## 每次测试的标准流程

1. **先发看板地址。** 执行 `python Tests/run.py --board`，把打印的地址、要跑什么、大概多久立即发到聊天里，再开始测试。每次测试前都要发，不能等跑完才写进总结；子 agent 不能直接和用户说话时，由主 agent 在派发前发出。
2. **日常迭代**：`python Tests/run.py`。改了哪里就跑哪里，通常几秒到几十秒。开始后命令行会给出更准确的预计时间。
3. **看结果**：先读失败摘要，见“读懂失败”。
4. **需要新用例时**：`--new <领域>/<名字>`，只新建一个文件。
5. **收尾**：`--all` 一次，约 3 分钟；新增过用例或大改过结构，再跑一次 `--all --coverage` 更新对照表；最后 `--clean`。
6. **报告**：写明命令、退出码、通过与失败数量，以及没得出结论的用例。

各模块对应的领域，供只想跑相关部分时筛选：

| 改动位置 | 筛选 |
| --- | --- |
| `Inkeys/Inkeys/UI/UI3` | `ui3` |
| 主栏、图形与橡皮面板（`UI/Bar`） | `bar` |
| 设置页（`UI/Setting`） | `setting` |
| 画布、笔迹、白板（`Drawing/Draw3`） | `draw3` |
| 翻页控件与 PPT 联动 | `ppt`、`pptcom` |
| 窗口层级、消息框、配置、启动预览、插件、快捷键 | `platform` |
| 单实例、重启、退出监督、崩溃恢复 | `launch` |
| `inkStrokeModelerTest` | `modeler` |
| 界面外观 | `visual` |

筛选只用来缩小范围，不能代替默认命令：一处改动影响哪些用例，以默认命令选出的为准。

**以本页为准。** 其他规范里写的“完整构建 `InkeysRepo.sln` 的 `Debug|ARM64`”“`--no-window`”“Headless”，日常验证一律用上面的流程代替：运行器会按依赖构建 `Test` 配置，等同于一次完整构建。只有任务明确要核对 `Debug`、`Release` 或其他架构时，才另外构建那个配置。

**预计时间怎么报**（本机）：只改 `.cpp` 构建约半分钟到一分半；改公共头文件约 3–5 分钟，改公共编译设置约 8 分钟；全量运行约 3 分钟。

**发地址的时机**：每一轮测试前发一次。同一轮里连续跑几条命令、或派出的子 agent 自己多次运行，不用重复发；隔了 30 分钟以上，或地址变了，要重新发。“马上能看到”是指直接发一条消息，或用当前环境的即时消息工具（例如 T3 Code 的 `send_to_user`），不要只写在思考或工具说明里。

**本来就失败的用例**：失败摘要写着“与上一次运行的失败相同”的，是改动前就有的问题。报告时单独列出，不算本次改动造成，但也不能说“全部通过”；新出现的失败必须处理。目前已知的有 `modeler/contact`（独立演示工程）和 `platform/window` 的 `setting detaches from whiteboard before it closes` 及其连带四条（隐藏桌面偶发超时，约 2%）。`platform/window` 与 `platform/window-foreground` 的层级断言已于 2026-12-23 修复，再失败就是新问题。

规划会改代码的任务时，把本文件写进任务的 `implement.jsonl` 和 `check.jsonl`，实施与检查的子 agent 才会自动读到：

```json
{"file": ".trellis/spec/native-desktop/testing.md", "reason": "测试入口、标准流程与看板地址要求"}
```

## 常用命令

| 目的 | 命令 |
| --- | --- |
| 启动看板并取得地址 | `python Tests/run.py --board` |
| 写完改动后验证（只构建、只跑受影响的） | `python Tests/run.py` |
| 换一个比较基准，例如整条分支 | `python Tests/run.py --since dev` |
| 全量（基准与抢前台的除外） | `python Tests/run.py --all` |
| 按名字、标签筛选 | `python Tests/run.py bar layout`、`python Tests/run.py [warp] ~setting` |
| 单个用例 | `python Tests/run.py ui3/input` |
| 重跑最近一次没有通过的 | `python Tests/run.py --failed` |
| 新建一个测试 | `python Tests/run.py --new bar/我的用例` |
| 只列出 | `python Tests/run.py --list bar` |
| 同时产出可直接运行的主程序 | `python Tests/run.py --product --build-only` |
| 构建 Release 主程序（可换 `Win32`、`ARM64`） | `python Tests/run.py --product --build-only --config Release --platform x64` |
| 连续跑多次查不稳定 | `python Tests/run.py ui3/input --repeat 20` |

`--repeat` 的各轮合成一条记录：有一轮没通过就不算通过，有过有不过记为“不稳定”，并写明是第几轮；报告、看板和 `--failed` 都按全部轮次算。

测试程序只有 `Debug` 与 `Test` 配置。`Release` 只能构建主程序，要求在 `Release` 下跑测试会立即提示并以 2 退出。

退出码：0 全部通过；1 有失败、崩溃、超时或不稳定；2 构建或用法错误；3 没有失败，但有用例没得出结论（环境不满足、画面等待批准、用例自己跳过，或点名的前台用例未获批准）。只有 0 能报告为“测试通过”；3 要写明是哪些、为什么。全量默认不含抢前台的用例，它们没跑不影响退出码，但会列出来。

看板汇总本机所有工作树正在进行的测试、历史、最慢与不稳定用例。通常是 `http://127.0.0.1:47831/`，端口被占用时顺延，以 `--board` 打印的为准。空闲 30 分钟自动退出，再执行一次 `--board` 即可恢复。

默认命令不会重跑与本次改动无关的旧失败，只会提醒还有哪些；它们不影响退出码，报告结果时要一并说明。改过 `Tests/runner` 后运行 `python Tests/run.py --self-test`。

## 什么时候跑什么

- 日常迭代：默认命令。它会说明选中了哪些测试文件，以及哪些改动“没有任何用例触及”。后者不等于通过，要自己判断是否需要补用例。
- 选择分两步：先按源码依赖关系选，再用 `Tests/coverage-map.json`（每个用例实际执行过哪些源文件）收窄。改 `.cpp` 或只改函数体时才收窄；改常量、类型、声明、工程文件、共享夹具时不收窄或退回全量。
- 收尾：`--all` 一次。
- 默认构建配置是 `Test`：开优化、带符号、编入测试代码。`Debug` 供在 VS 里断点调试，需要时加 `--config Debug`。
- `[bench]` 性能基准默认不跑，用 `--bench` 或完整编号点名。
- 覆盖率：`--coverage` 单独构建一份带标记的程序，报告各源文件的覆盖率，并更新上面的对照表。新增用例或大改结构后跑一次 `--all --coverage`，把更新后的对照表一起提交；没有更新时，新用例只是不参与收窄，不会漏跑。
- 内存错误（越界、释放后使用）：`--asan`，同样是单独一份构建，按需运行。ARM64 上只覆盖 `draw3`、`ppt`、`setting`、`ui3`：v143 工具集在 ARM64 上不支持这项检查，要借用更新的工具集，而应用层还不能用它编译；完整检查需要 x64 机器。没有真正带上检查时运行器会拒绝运行。它检查不出未初始化变量。

## 新增用例

只新建一个文件 `Tests/<领域>/<名字>.test.cpp`，不手工改工程、不加命令行开关。VS 不支持条目通配符，所以测试与头文件逐个列在各 `Tests/*/*.vcxproj` 里，由运行器（`Tests/runner/projects.py`）在 `--new` 和每次构建前自动对齐，改动随测试一起提交；只增减列表不会触发全量运行。绕过运行器直接编译时，没有列出的测试文件会报错。`--new` 会生成可直接编译的模板。

```cpp
#include "../support/Fixture.h"
import Inkeys.UI.Bar.Metrics;
using namespace Inkeys::Testing;

TEST_CASE("主栏展开后宽度等于内容宽度", "[pure][bar]")
{
	SECTION("默认缩放") { CHECK(BarWidth(1.0) == 320); }
}
```

- 用例编号是「领域/`TEST_CASE` 的名字」，与文件名无关；改了名字就用新编号运行，旧编号的历史不会跟过去。
- `SECTION` 会自动记为失败报告里的“步骤”，不用再写 `Step`；没有分段的长流程才用 `Step("…")`。
- 在循环里检查多个取值时，用 `CAPTURE(变量)` 带上当前取值，失败时会显示在“说明”里，否则看不出是哪一轮。
- 手工新建的文件同样要用 UTF-8 BOM 与 CRLF（`--new` 生成的已经符合），见 [cpp-conventions.md](cpp-conventions.md)。

领域：`platform`（窗口、配置、启动、插件）、`ui3`、`bar`、`setting`、`draw3`、`ppt`，它们只链接 `InkeysBase`，编译和运行都快；`app` 链接 `InkeysApp` 与完整资源，用来跑产品场景。能放前者就不要放 `app`。`launch` 也链接 `InkeysApp` 但不带资源，专供要把自身程序复制出去、启动真实父子进程的用例。

### 层级标签（必须且只能写一个，缺少时程序拒绝启动）

| 标签 | 用途 | 在哪里运行 |
| --- | --- | --- |
| `[pure]` | 纯计算 | 并行 |
| `[warp]` | 离屏软件渲染 | 并行 |
| `[gpu]` | 真实显卡 | 全机同时一个 |
| `[window]` | 要窗口和消息，不要求真实呈现 | 各自的隐藏桌面，不影响用户 |
| `[present]` | 需要真实画面呈现，但不抢前台 | 用户桌面，全机同时一个 |
| `[desktop]` | 必须真实前台、真实输入或系统级层级 | 默认不跑，须用户同意 |

附加标签：`[alone]` 独占一个进程（用到进程级单例时）；`[timing]` 计时敏感，运行时全机不并行；`[bench]` 性能基准；`[nohook]` 用例自己要接管崩溃处理；`[timeout:60]` 改超时秒数。

隐藏桌面不会被系统合成，真实交换链在上面返回 `0x087A0001`，所以需要呈现结果的用例不能写成 `[window]`。

### 夹具

- `Step("打开面板")`：标记步骤。失败、崩溃、超时的摘要都会带上最近的步骤。
- `WaitUntil("画面提交完成", 条件, 时限, 观察函数)`：代替手写循环等待；超时会说明在等什么、最后看到什么。需要处理窗口消息时用 `PumpUntil`。不要用固定时长的 `Sleep` 等结果。
- `ArtifactDirectory()`：本用例唯一的产物目录。截图、报告、临时配置只写这里，不写仓库根、源码目录或固定路径；`%TEMP%` 也已被重定向到运行目录。
- `RunSelf` 与 `INKEYS_CHILD`：需要真实子进程时，让测试程序启动自己。
- `INKEYS_SHARDED_SUITE` 与 `TakeShard()`：把大矩阵拆成几份并行。
- `INKEYS_TOOL`：需要参数的人工工具，不算用例，运行方式 `<程序>.exe --tool <名字> …`。

单个用例应在 30 秒内完成，超过就拆分；确实不能拆的在代码里写明原因。

## 读懂失败

命令行会直接给出失败摘要，先读它，不要急着重跑或加日志。

- 断言失败：文件、行号、表达式、实际值、步骤。
- 崩溃：异常类型、符号化调用栈、转储位置。
- 超时：各线程调用栈、最后步骤。
- `失败原因缺失`：用例只返回了退出码。这是用例自己的缺陷，应改成逐条 `Record` 或 `CHECK`。
- `不稳定`：首次失败、复跑通过。不算通过，要查原因，不能靠重跑放过。
- `环境不满足`：锁屏、熄屏等原因没有运行，或运行途中环境变化。条件恢复后看板会自动补跑；不能当作产品失败，也不能当作通过。

完整记录在 `Build/Tests/<编号>/report.json`。

## 需要用户同意的事

- `[desktop]` 用例：`--request <用例> --note 理由` 提出申请。用户在看板批准，或在对话里同意后执行 `--approve <用例> --note "用户原话"`，需要一段时间内有效时加 `--hours`。运行中途因锁屏、换显示器等环境变化作废的，同意会退回一次，供自动补跑使用。没有得到同意不得代为批准。一次性批准只够启动一次。
- 看板的批准、撤销按钮只给用户使用。看板能挡住其他网页，但挡不住以用户身份运行的本机程序，所以 agent 不得直接调用看板的接口，也不得改写事件库里的批准记录。
- 旧同意不会一直有效：一次性的同意一天内没用掉就作废。
- 旧残留数据：`--clean-legacy` 只列清单，用户确认后才能加 `--confirm`。

## 画面变化由 agent 自己核对

渲染结果与 `Tests/visual/` 下的基准图不同，或还没有基准图时，用例显示“待审批”。**正常情况下不需要用户参与**，由 agent 处理：

1. `python Tests/run.py --baselines` 列出每张的基准、实际、差异图路径。
2. **逐张打开看**，确认每一处变化都是这次改动应有的结果。`major`（重要画面）要看得更仔细。
3. 符合预期：`--accept-baseline <画面> --note 理由`。画面可以写编号、名字、`setting/*` 这样的前缀，多个用逗号分隔。理由要写明看过什么、为什么正确。没看过图不得采用。
4. 不符合预期：这是产品问题，去改代码；改好后请求会自动消失。
5. 拿不准，或变化超出了任务要求：`--ask-baseline <画面> --note 哪里拿不准`。看板的“审批”会出现红色未读标识，用户会去看；同时在聊天里说一声，并附上 `<看板地址>#approvals`。

看板的“审批”页把基准与实际并排显示，可以一键高亮差异、逐处定位、放大对照。用户随时可以采用、不采用或撤销。全部记录在 `Tests/visual/approvals.jsonl`，与基准图一起提交。

## 清理

任务收尾时运行 `python Tests/run.py --clean`，把当前任务的运行产物、以及覆盖率和内存检查的独立构建移到回收站并打印清单。其他任务和正在运行的不受影响。平时运行器也会按数量与大小上限自动收拾旧运行。

## 结构与约束

- `Inkeys/InkeysBase.vcxproj`：可以脱离主界面独立编译的模块。`Inkeys/InkeysApp.vcxproj`：其余产品代码，以及着色器和插件引导程序集的生成。`Inkeys/Inkeys.vcxproj`：入口、资源和链接设置。编译设置统一在 `Inkeys.Compile.props`。
- 新增产品源文件只登记一次：被 `InkeysBase` 里的模块用到、或希望快速测试的放 `InkeysBase`，否则放 `InkeysApp`。`InkeysBase` 不得导入 `InkeysApp` 的模块。
- 头文件、`.inl` 与着色器源文件登记在对应源文件所在的工程（没有同名源文件时：`InkeysBase` 用到的放 `InkeysBase`，否则放 `InkeysApp`；第三方库整库放在一个工程），不要都堆在 `Inkeys.vcxproj`，那里只留入口、`resource.h` 与资源。它们只影响 VS 里的显示，不影响编译。
- `.vcxproj.filters` 与本地目录一致：`Inkeys/` 对应 `Modules\Inkeys\…`，`additional/` 对应 `头文件\Additional\…`，`src/` 对应 `资源文件\…`，根目录的 `Idt*` 按 `头文件`、`源文件` 分开。新增、移动或删除文件时同步改筛选器。由 `.props` 导入的文件（如 Ink Stroke Modeler）不出现在工程文件里，但要在导入它的工程的筛选器里归类；核对时以 MSBuild `-getItem` 的求值结果为准。
- `InkeysRepo.sln` 的每个配置与平台必须两两齐全。缺一项时 VS 打开后会自动补全并改写整个文件，连同版本号和条目顺序。`Test|Win32` 只为补齐而存在，映射到 `Test|x64` 且不参与编译。
- `Draw3.Win7Compat.cpp` 靠链接器指令生效，必须留在主程序工程。
- 主程序直接链接两个库的目标文件（`UseLibraryDependencyInputs`），不会因为没被引用而漏掉。
- 测试代码用 `#if INKEYS_TESTING` 包住；发布构建该值为 0。不要再新增其他测试宏。
- 有三组自检必须从真实产品入口启动，会弹窗或启动真实主栏，不属于自动用例，需要时用 `Test` 或 `Debug` 构建的 `Inkeys.exe` 手动执行：`--shutdown-supervisor-tests` 的 `--startup-failure-only`、`--startup-no-hold-only`、`--failed-cleanup-real-only`，以及 `--ui3-fixture-auth-tests`、`--ui3-presentation-benchmark`。发布版不识别或直接拒绝这些参数。
- 新增带命令行入口的自检时，入口也要用 `#if INKEYS_TESTING` 包住，不能只包测试函数。
- 版本号 `editionVersion`、`editionDate` 必须留在 `Inkeys/IdtMain.cpp`，发布流程用脚本从那里读取。
- CI 只构建，不运行测试；工程入口仍是 `Inkeys/Inkeys.vcxproj`。

## 旧命令对照

| 以前 | 现在 |
| --- | --- |
| `InkeysHeadlessTests.exe --no-window` | `python Tests/run.py --all` |
| `InkeysHeadlessTests.exe --xxx-only` | `python Tests/run.py <领域>/<名字>` |
| `Inkeys.exe --draw3-xxx-test` | `python Tests/run.py app/draw3-xxx` |
| `Inkeys.exe --ui3-xxx-test`、`--bar-xxx-test` | `python Tests/run.py app/bar-xxx` |
| `Inkeys.exe --draw3-host-metrics-smoke --output-root <目录>` | `Build/<平台>/Test/Tests/app.exe --tool host-metrics <目录>` |
| `Inkeys.exe --ui3-golden-dump <目录>` | `Build/<平台>/Test/Tests/app.exe --tool ui3-golden <目录>` |
| `Inkeys.exe --shutdown-supervisor-tests` 及 `--failed-arm-only`、`--instance-lease-only` | `python Tests/run.py launch/shutdown-supervisor` |
| 同上 `--failed-cleanup-only`、`--fatal-entry-only`、`--ordinary-restart-only` | `launch/shutdown-cleanup`、`launch/shutdown-fatal-entry`、`launch/shutdown-restart` |
| `Inkeys.exe --plugin-host-test <目录>` | `Build/<平台>/Test/Tests/app.exe --tool plugin <目录>` |
| `inkStrokeModelerTestTests.exe` | `python Tests/run.py modeler/` |
| `PptCOM.Tests.exe` | `python Tests/run.py pptcom/` |

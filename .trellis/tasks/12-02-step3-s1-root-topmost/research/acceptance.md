# S1 验收记录（2026-12-02）

实现：Codex `gpt-6.2-sol` High（S1-A：implement §1–§4；S1-B：§5、§6 规范部分），主 Agent 审查、修正、构建与测试。未提交（用户决定本阶段不提交，以树快照与导出补丁保留回滚点）。

## 基线

- 基线构建：`InkeysRepo.sln` `Debug|ARM64` 通过（产物已是最新）。
- 基线门禁沿用 `archive/2026-12/12-01-merge-drawpad-ui-into-draw/prd.md` 的记录（合并后只有文档提交，源码未变）：无界面全量既有失败为 `window: closing minimized whiteboard clears iconic anchor without restoring canvas`；`topmost restore raises the complete owner tree again`、两条 PPT 激活用例为依赖前台竞争的偶发项；选定 41 项产品自检全部通过。

## 主 Agent 对 Codex 实现所做的修正

1. **撤回擅自新增的 `0xD203`**：Host 初始化失败仍只用 `0xD201`（设计未要求拆分错误码）。
2. **里程碑补报**：`InitialTopmostRefresh` 同步成功即上报；失败时置 `initialTopmostMilestonePending`，由之后首次成功的刷新补报一次（原实现用线程 ID 判断，且每次周期刷新都重复上报）。里程碑权重改为 0、原 15 并入 `Draw3FirstFrameCommitted`（Codex 的做法，保留：否则根置顶持续失败会卡住启动进度的 100% 门槛，等于变相保留启动门槛）。
3. **异步刷新过期**：只记一条“未执行（stale）”边沿日志，不调用 `SetWindowPos`（原实现在请求被取代但未过期时会在事务外多执行一次抬根）。
4. **带切换后的二次规整（与设计文字的偏差，见下）**。
5. **关闭设置不取消窗口快照**：延时 5 秒就是为了让用户关掉设置或切回 PPT；原实现在设置隐藏／销毁时取消等待。

## 与设计的偏差：根置顶在带切换或 Setting 改挂时对根调用两次

- 设计（design §1、PRD R1／AC1）写“只对根调用一次 `SetWindowPos`，由 Windows 带动 owned 窗口”。按此实现后窗口合同出现 4 条新失败（策略恢复后主栏落到画布之下、Setting 改挂后未进入置顶带之上等）。
- 最小 Win32 实验（Python ctypes，脚本与输出在 `%TEMP%\inkeys-codex\step3\zorder_experiment*.py`；Win11 26300，可见与隐藏窗口结果一致）：
  - 根从非置顶切到 `HWND_TOPMOST`：第一次调用后顺序为 `Bar > 竞争窗 > Root > Pres > Pad > Ppt`（owner 链倒置，且在竞争窗之下）；**第二次**根调用后为 `Bar > Ppt > Pad > Pres > Root > 竞争窗`（规整）。
  - 根已置顶时把 Setting 改挂到 Drawpad：第一次根调用后 Setting 进入置顶带但排在最底；第二次后位于 Drawpad 之上。
  - 已规整状态下一次根调用即保持兄弟顺序并越过竞争窗；`HWND_NOTOPMOST` 一次即规整；在已置顶 owner 下新建的 owned 窗口自动置顶并位于 owner 之上。
  - 带往返（置顶 → 非置顶 → 置顶）后 owned 兄弟之间的顺序可能反转（例如 `Setting > Ppt > Bar`）；这一点由设计保留的“PPT／形状编辑首次显示与按下时相对主栏放置”覆盖，S4 之后桌面组不再切换置顶带。
- 处理：`Detail::RootRaiseNeedsSettle(bandChanged, ownershipChanged)`——调用前读根自身的 `WS_EX_TOPMOST`，带发生切换或触发原因为 `Setting` 时对根补一次相同调用。仍只作用于根、不逐窗抬升、不读回层级、不作为成功条件。已写入 `canvas-freeze-boundaries.md`。
- **待用户确认**：这是对“只调用一次”字面的偏离，但符合 11-30 §6“只抬根、不逐窗、不读回”的本意。Win7 与正式版 Windows 上的表现列入最终集成待验。

## 门禁结果（最终状态）

| 门禁 | 结果 |
| --- | --- |
| `InkeysRepo.sln` `Debug|ARM64` | 通过（偶发 `LNK1000`：`Inkeys.ilk` 达 256 MiB，删除后重链） |
| `InkeysHeadlessTests --window-contract-only` ×2 | 两次均只有基线既有的 `closing minimized whiteboard clears iconic anchor without restoring canvas`（S4 重写） |
| `InkeysHeadlessTests --no-window` | exit 0，无失败 |
| `--draw3-hidden-test`、`--config-boundary-test`、`--setting-business-cancellation-test`、`--page-control-hidden-test`、`--i18n-locales-test`、`--state-mode-production-test` | 全部 exit 0 |
| `Scripts/i18n.ps1 check`／`sync` | 全部语言 1138/1138 PASS；生成头由脚本重新生成（无 BOM，属脚本生成物例外） |
| 改动源文件 BOM + CRLF | 全部符合 |

备注：`--page-control-hidden-test` 在机器高负载（两个 Codex 会话 + 无界面全量同时运行）时出现过一次 15 条 `[PageDirectNative]` 失败（耗时 48 s），空闲时重跑两次均 0 失败（17 s）；判定为负载下的时序敏感，非本次改动引入。

## 验收标准对照

- AC1 ✔（生产路径只剩根调用与两种相对放置；`EnumWindows` 复核与逐成员 `HWND_TOP` 已删；带切换／改挂时对根补一次，见上）。
- AC2 ✔（无窗口测试覆盖边沿记录器与“根置顶失败不阻止启动”）。
- AC3 ✔（工作区 Complete 不再读回 Z 序与 owner；Setting 接入与 PPT 提升不读回）。
- AC4 ✔（调试页“记录窗口快照”，延时 5 秒，`[WindowSnapshot]` 一行，不读窗口标题）。实机点击未验（不启动 GUI）。
- AC5 ✔（见门禁）。AC6 ✔（规范三份已更新）。AC7 ✔。

## 遗留与最终集成待验

- Win7／现代正式版系统上的外窗插入与“带切换后二次规整”的实际表现；Wine 启动不再被根置顶阻止。
- Setting 在绘制态的层级（改挂后根补调用 + 正常显示路径的 `HWND_TOP`）。
- 调试页快照按钮的实机操作（按下后切回 PPT 能采到目标前台窗）。
- `pptPresentationActive` 回调目前挂在 Freeze 的窗口规格上（仅用于日志里的环境取值）；S4 删除 Freeze 时迁到白板窗口状态或服务级回调。
- Codex 报告的并发边沿：新请求在预检之后、执行之前到达时，旧刷新仍可能记一条 `stale`（Debug 级，仅日志噪声），接受。

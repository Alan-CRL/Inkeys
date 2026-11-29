# C2c 接手说明（handoff）

> 写于 2026-11-29（C2b 收尾时）。**用户要求：C2b 完成后写本文件，等用户批准再开始 C2c。** 接手先读本文件，再读本任务 `prd.md`、`design.md`、`implement.md`、`research/r4-hot-preimage-residency.md`，以及 C2b（已归档：`.trellis/tasks/archive/2026-11/11-28-draw3-c2b-pan-incremental-display/`）的 `handoff.md` 第 0 节、`design.md` §12–§13 与 spec `draw3-integration.md` 的 C2b 场景。

## 1. 当前状态

- C2a 已提交归档（`bef75d77`/`aacbc1e1`/`120b754e`）。
- C2b 代码全部完成并通过两次实机检查点（`research/checkpoint1-20261129.md`、`checkpoint2-20261129.md`，用户：“基本没有问题”）、Astra 独立审查与修复；spec 已更新。2026-11-29 用户授权后已提交：代码 `4a0d4b80`、文档 `9b1dc11a`、归档 `db2e51e6`（以及修正本文件与 jsonl 路径的提交），均未 push。
- C2c 仍为 `planning`；`prd.md`、`design.md`、`implement.md` 已于 2026-11-29 去掉 `TranslateViewport` 提法。C2 整体规划已于 2026-11-28 获批；**开工前须得到用户对 C2c 的批准**，之后 `python ./.trellis/scripts/task.py start .trellis/tasks/11-28-draw3-c2c-hot-preimage-world`，从 S0 开始。

## 2. 分工（用户 2026-11-28 / 11-29 指定）

- **Codex 写代码与修复**：复杂步骤 `gpt-6.2-astra` High（`service_tier=default`，Astra 没有 fast）；中等或简单步骤 `gpt-6.2-sol` High 或 `gpt-6.1-terra`（`service_tier=fast`）。一次只跑一个写入 agent。
- **Claude 规划与监督**：写简报、构建、跑自检、读 diff（范围、编码、越界）、至少一次变异验证、裁定审查意见；不直接写产品代码（文档与 spec 除外）。
- C2c 结束时 Codex 只读独立审查一次（C2b 用的是 Astra High），C2 最终再审查一次。
- 简报目录 `%TEMP%\inkeys-codex\c2-plan\`：写入约束 `constraints-c2b-rw.txt`（可复制为 C2c 版，改任务路径），只读约束 `constraints-c2b-ro.txt`。调用模板见 C2a 归档 `handoff.md` §6（需本机代理 `127.0.0.1:7890`；Bash 调用 `dangerouslyDisableSandbox` + `run_in_background`）。

## 3. C2b 交付中 C2c 直接依赖的部分

- **环形 L2**（`design.md` §13 of C2b）：运动中 L2 以 `origin` 寻址（`InkRenderer::MapL2Rect`、`AdvanceL2Origin`、`NormalizeL2`）；静止首帧、绘制 Down 与不支持环形的读写方使用前转回。**当前热前像采集与贴回属于“使用前先转回”**（`Draw3.InkHistoryGpu.cpp` 采集/贴回入口调用 `NormalizeL2`）。
- **就绪表**（`TileReadiness`）：条目带世界坐标有效矩形，绑定创建时的 `rasterKey`；`EnsureTilesReady` 只补缺失部分；“无效域恒透明”，合成时无效域一律替换为占位或透明。
- **运动中撤回、重做**（C2b S6）：按候选历史当帧重画受影响的可见瓦片，成功后一起提交，失败清透明置 Missing；**运动中不读写热前像**。
- **预建与停下后补建**（C2b S5）：预建槽上限 = 全局容量 1/4、每帧至多 4 节点、保护可见/前缘/固定节点；静止首帧转回后先做停下后补建，满池可替换未受保护的屏外冷节点。
- **诊断**：`CanvasPan` 通道的 `render` / `render-gpu` / `pan-summary`（见 spec C2b 场景）；C2c S1 的撤回分类计数可沿用同一通道或 `Draw3` 通道。
- 键盘：画布与白板不接受原有快捷键以外的键盘操作；`TranslateViewport` 已删除（用户 2026-11-29 决定）。

## 4. 开工前须在 S0 定下的设计点

1. **运动中撤回用热前像（需求 3）与环形 L2 的关系**：若贴回仍走“先转回”，惯性中每次撤回都要整次转回（约拷贝 L2 两到四遍）。建议把热前像**贴回**改为支持环形（按 `MapL2Rect` 拆块拷贝，世界坐标 → 当前 `origin`），采集仍可保持静止时进行；S0 核对后写入 C2c `design.md`。
2. **热前像改为画布坐标后与就绪表、有效矩形的交互**：贴回的瓦片若在就绪表中部分有效或缺失，如何更新有效矩形与 `readyAt`；与 C2b S6 的“候选重画 + 一起提交”事务如何统一（热命中走贴回，未命中部分走重画）。
3. **驻留范围（视口 + 四周 1/4 余量）与 C2b 预建、停下后补建的关系**：预建与补建只应在驻留范围内建节点；静止淘汰与停下后补建的先后与预算分配。
4. **纹理整理（S4）与 C2b 的槽位保护规则**：整理不得移动 pin 与未提交票据的槽；与预建配额、停下后补建的“可替换冷节点”规则一致。

## 5. 未完成与登记项

- C2b 审查第 1 条（基线既有，C2b `handoff.md` §3.5）：构造激活时快捷键撤回/重做绕过消费时校验与回执。需单独任务，C2c 不处理。
- C2a 留下的：开门按身份结算真实提交、翻页计时加 GPU 时间戳、冷翻页全部清晰 150 ms 目标（需渲染器批处理）。
- 隐藏窗口自检 `--draw3-hidden-test`、`--draw3-eraser-hidden-test` 以 `0xE143001D` 退出（基线既有），其中的平移用例跑不到；平移与撤回像素正确性依赖 `--draw3-pan-shift-test` 等离屏自检。
- 最终集成时须提醒用户实机验证：Win7、WARP、兆芯、ULW、Win32/x64 构建。

## 6. 接续后的第一步

1. 等用户批准 C2c；批准后 `task.py start`。
2. S0：写只读简报交给 Sol（High，fast），对照 C2c `design.md` 与第 4 节核对 C2b 合入后的代码（热前像全部采集/匹配/丢弃点，就绪表与撤回事务接口，合成池与热前像池的纹理页与槽位引用，预建与停下后补建入口）。发现矛盾即停，由 Claude 修订设计。
3. S1 需要用户在 953 笔重页上实测“平移后撤回”的基线（现状一律冷路径），届时提醒用户；诊断开关已在 `Build\ARM64\Release\Inkeys\Config\main.json` 打开（`CanvasPan: true`）。

## 7. 工具与已知坑

- 构建 `%TEMP%\inkeys-c2\build.ps1 -Config Debug|Release`；自检 `%TEMP%\inkeys-c2\selftest.ps1 -Tests 'a,b'`（只运行 IdtMain 中存在的参数）；独立导航测试 `%TEMP%\inkeys-c2\build-modeler.ps1` 后运行 `ARM64\Debug\inkStrokeModelerTestTests.exe`（已知失败只有荧光笔 line 663）。
- 改 `inkPixelShader.hlsl` 后须用 `.trellis/tasks/archive/2026-10/10-18-draw3-cursor-policy/research/Generate-Win7-GuardedShader.ps1` 重新生成 `Draw3.Win7GuardedShader.h`（生成器输出 CRLF，仓库原文件为 LF，要改回 LF）；用 `INKEYS_DRAW3_WIN7_DIAGNOSTICS=1` + `INKEYS_DRAW3_WIN7_GUARDED_SHADER=1` 强制保护版跑像素自检，日志 `[Draw3ShaderSelection] actual=guarded` 确认。
- 变异验证用 perl 时：CRLF 文件的行尾正则要写 `\r?$`；Git Bash 会把参数里的 `\\` 吃成一个反斜杠，用 `\x5c`；Python heredoc 里的反斜杠路径用 `chr(0x5c)` 拼。
- Codex 遇到设计矛盾会零改动停下（C2b 共 6 次，均为真实问题或口径问题），看报告裁定后在简报末尾追加“SUPERVISOR DECISION”段重派即可。
- Codex 额度耗尽时三个模型同时不可用（2026-11-29 曾等到 11-30 23:50）；中断后核对工作区与回滚快照一致再重派。
- 回滚快照目录 `%TEMP%\inkeys-c2\c2b-patches\`（C2b 最终为 `c2b-final.diff`）。

## 8. C2c 完成状态（2026-11-29 晚）

- 用户 2026-11-29 批准 C2c 与 C2d。Astra 不可用，Sol/Terra 无 fast：全部步骤由 Sol High（`service_tier=default`）实现与修复，Claude 规划、裁定、构建、自检、变异验证。
- 完成：S0–S5（S2 拆为 S2a–S2f，S4 拆为 S4a–S4d），定案与追加修复见 `design.md` §8（第 1–11 条）。实测四次（`research/baseline-s1-20261129.md`、`checkpoint-s2-20261129.md`、`checkpoint-s4-20261129.md`），用户均“基本没有问题”。终审与裁定见 `research/review-c2c-20261129.md`。spec 已更新（`draw3-integration.md` C2c 场景、`canvas-pan.md`、`whiteboard.md`、`memory-resource-lifecycle.md`）。
- 工作区未提交；回滚快照 `%TEMP%\inkeys-c2\c2b-patches\c2c-*.diff`（最终 `c2c-final.diff`）。工程改动：`Inkeys.vcxproj` 仅为 `Draw3.DrawingController.cpp` 加 `/bigobj`。
- 后续：C2c 提交与归档（需用户授权）→ C2 最终 Codex 只读审查（C2a–C2c 整体，含 C2d 缩放就绪约束 1–9）→ C2d 与 C2 父任务归档。最终集成时提醒用户实机验证 Win7、WARP、兆芯、ULW、Win32/x64 构建。
- 新坑：用 perl 做变异时，`s/...$/.../` 里的 `$/` 会被当成 perl 变量；多行正则须写 `\r?\n`；每次变异后先用 `diff` 对比备份确认文件确实改动，不能只 grep `git diff`（会匹配到既有的 `+` 行，造成“变异未被抓到”的假象）。Git Bash 的 `grep -c $'\r'` 不可靠，检查 CRLF 用 Python 统计字节。

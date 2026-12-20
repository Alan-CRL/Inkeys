# S6 验收记录（实施中，2026-12-03 起）

实现：Codex `gpt-6.2-sol` High 编写；主 Agent 审查、构建与测试。未提交。

实施顺序与 implement.md 的出入：implement.md 把“存储”页排在档位与生效之后；为利用并行通道，先做了页面里**与档位数值无关**的骨架（S6c）。档位到字节数的解析、`Auto` 规则、自定义上下限的最终值、发布到 Draw3 与逐步回收，仍按 implement.md 在实测并与用户讨论之后进行。

## S6c “存储”页骨架与画布缓存配置项 —— 通过（并行通道，已合入主仓库）

- 配置项：`Storage.CanvasCache.Tier`（`0 Auto | 1 Low | 2 Medium | 3 High | 4 Custom`，默认 Auto，非法回默认）、`Storage.CanvasCache.CustomUndoMB`（默认 64）、`Storage.CanvasCache.CustomCompositionMB`（默认 192）。自定义值读取与输入都钳制到 `CanvasCacheCustomLimits`（`Other.Config.cppm`）：撤回 `[16, 1024]`、合成 `[48, 4096]`——**暂定值，待实测并与用户确认后调整**；校验、页面与测试只引用这组常量。
- 页面：`PageId::Storage = 22`，侧栏位于“日志与配置”之后，硬盘字形 U+EDA2，普通单页。一节“画布缓存”：档位下拉（复用性能页的 `ComboRow`）、两个 MB 数值框（非“自定义”时原位禁用；回车或失焦后钳制并保存）、一句说明。修改经 `QueueConfigWrite` 保存；**尚未应用到 Draw3**，保存接线处留了单点接入位置。
- i18n：`SettingsUI.Storage.*` 12 个键 × 20 份语言（`Scripts/i18n.ps1 sync` 后树不变，`check` 全 PASS，共 1147 键）。
- 导航耦合（逐条更新了依据）：中段根项 12 → 13、性能页下标 6 → 7、中段内容高度 476 → 516 DIP、滚轮夹具高度 640 → 680 DIP、字形 15 → 16、导航标签 9 → 10。**主 Agent 补了 Sol 漏掉的一处**：调试入口用例的夹具高度 700 → 740 DIP（新增一行后“组件”行被挤出可见区，点击落空，表现为 198 条蓝色指示条断言失败）。
- 门禁（并行通道构建）：`--config-boundary-test` exit 0；`--no-window` exit 0。
- 报告里提到的既有问题（未处理）：一条既有浮层测试的文字把“桌面快捷方式”写成了 “storage”（断言本身指向 `Section::DesktopShortcuts`）。

## S6a 缓存预算实测工具 —— 通过（并行通道，Sol；待合入主仓库）

- 内容：新增 `Draw3.CacheBudgetBenchmark.cpp` 与自检入口 `--draw3-cache-budget-benchmark`（`IdtMain.cpp` 全等匹配登记、工程登记）；四组预算（very_low／0.5×／1×／2×）× 五个场景（白板翻页、白板平移、PPT 冷读、跨 Clear 撤回、桌面⇄白板⇄PPT 往返 20 轮），1080p 全跑、4K 只跑 1×，环境往返只跑产品默认预算；汇总 CSV 21 行 54 列，环境事务 CSV 80 行 36 列。产品代码只增加两个只读探针块（`Draw3.DrawingController.cppm` 的 `cacheBudgetFrame` 回调指针、`Draw3.DrawingController.cpp` 帧尾的一次调用，探针为空时不执行）。
- 过程：第一轮交付四个场景，环境往返与撤回两池计量因缺少访问入口按简报停下；主 Agent 实跑发现撤回场景全部失败。**裁定**：环境往返只跑产品默认预算、不做预算注入入口；撤回场景允许加只读采样探针。fix1 查明撤回失败是夹具在首个成功呈现后立即读回 L2（跨 Clear 恢复会渐进补块）——改为等可见瓦片齐备且呈现成功后核对，校验强度未降；补上撤回两池指标与环境往返；翻页夹具改为与产品一致的“装入新页时清空合成池”。fix2：环境往返夹具改为自建隐藏测试窗口（`Role::Whiteboard` 自 S4a 起按需创建且为全屏样式，不能直接取句柄）。主 Agent 修了一处编译错误（窄字符串字段误用宽字面量）。
- 实跑（主 Agent，并行通道）：Debug|ARM64 157 秒、Release|ARM64 139 秒，退出码均为 0，五个场景在全部组合下内容校验通过。数据与读数见 `research/cache-measurements.md`。
- 合入：按锚点脚本合入（新文件＋`IdtMain.cpp` 两处、工程两处、控制器两处探针），已在“S5d-2 验收态＋S6a”的镜像上验证；主仓库在 S5e 落盘后合入。
- 用户在 2026-12-03 晚指示：不再停下讨论，按主 Agent 的推荐值先实现，全部完成后再看、需要再改。采用的数值记在 `research/cache-measurements.md` 第 5 节，**仍待用户事后确认**。

## S6b 档位解析、合并发布、逐步回收、驻留边界 —— 已落盘，修复中（Astra，并行通道）

- 落盘内容：`ResolveCanvasCacheBudget`（五档、`Auto` 门槛、查询失败回退、自定义条数换算）与正式上下限（`Other.Config.cppm`）；设备信息在启动线程采集一次（`Draw3.Product.cpp`）；合并发布入口（一把锁内更新两池并推进一个代次，绘制线程同一帧应用后回执，`Host::CurrentCacheBudget()` 可读回）；设置“存储”页写回草稿后发布；缩容改为标记待回收页＋空闲时每步迁移／淘汰一个槽或释放一张空页（新文件 `Draw3.CacheRetirement.h`），分配器排除待回收页，借用中或未提交前像推迟；`Residency()` 给出目标、待回收、持有三种字节；驻留范围在白板边界只裁预取余量，预取、驻留判断、驱逐共用 `RasterCacheBounds::ContainsTile`。新增 headless 用例 `TestCanvasCacheTiers`、`TestCacheBudgetPublication`、`TestDeferredCacheTargets`、`TestBudgetPageRetirement`，扩展 `TestRasterCacheResidency`；基准新增产品发布、槽生命周期、高转低逐帧计时三个阶段。
- 主 Agent 实跑（Debug|ARM64，并行通道）：一次构建通过；`--draw3-cache-budget-benchmark` 通过（217 秒；回收阶段 1005 帧，合成持有 384 MiB → 96 MiB、热前像 48 MiB → 32 MiB，单步最长 0.842 ms，回收期间最慢帧 6.8 ms，同负载基线最慢帧 18.2 ms）；`--draw3-pan-scroll-test`、`--draw3-pan-scroll-swapchain-test`、`--draw3-hidden-test`、`--config-boundary-test`、`--draw3-layers-test`、`--draw3-whiteboard-storage-test`、`InkeysHeadlessTests --no-window`（446 秒）通过。
- **失败：`--draw3-pan-shift-test` 的 `incremental shrink preserves rebuilt composition pixels`**（Astra 按逐步回收改写的那一段复合断言，尚不知是计数、恢复路径还是像素不成立）；另缺“回收完成”的诊断行。已交回（`s6b-fix1-brief.md`）：拆成逐项断言定位，像素或路径问题按产品正确性问题修，不改期望。
- 范围核对：改动 22 个文件，没有触碰白板控件相关文件；与主仓库的三方合并已试跑，无冲突。

## S6b 修复与合入 —— 通过

- fix1（Astra）：失败原因是逐步回收时待回收页上的旧节点先占了保留页最后一个空槽，较新的节点随后被淘汰（恢复路径变成重建）；改为有空槽时迁移最近使用的条目、无空槽时淘汰最久未用的条目；复合断言拆成逐项；补上 `[Draw3Diag][cache-budget] phase=reclaimed`（每次缩容恰好一条）。选页规则确定：按物理页序遍历，整页能放入剩余容量就保留，否则标记回收。
- 主 Agent 调整回收计时判据（基准文件）：单步最大值受系统调度抢占影响（同一构建两次运行单步最大值 0.84 ms 与 20 ms），判据改为单步 99 分位 ≤ 1 ms、整帧中位数不超过同负载基线中位数 + 1 ms，最大值与 99 分位只打印。改后连跑 3 次通过（单步 99 分位 0.42–0.52 ms）。
- 变异验证（并行通道，一次构建含四处，均已还原）：`Auto` 显卡内存门槛 `<` 改 `<=`、自定义条数下限 4 改 3、正向边界不裁右侧预取余量、分配器不排除待回收页 → `InkeysHeadlessTests --no-window` 报 16 条失败（`resolve complete cache tier`、`custom endpoints and half-up rounding`、`hot insertion cannot take a free slot on either oversized page`、`virtual boundary clips only prefetch margins on all four sides`、`prefetch, lookup and eviction share the half-open edge`），四处全部抓到。
- 合入主仓库：三方合并脚本 `merge-b.py`，22 个文件，只有 `Draw3.DrawingController.cpp` 需要真正合并，无冲突；编码、换行、合并标记核对通过。合并后的主仓库门禁：`--draw3-cache-budget-benchmark`、`--draw3-pan-shift-test`、`--draw3-pan-scroll-test`、`--draw3-pan-scroll-swapchain-test`、`--config-boundary-test`、`--draw3-layers-test`、`--draw3-whiteboard-storage-test`、`--draw3-whiteboard-pattern-test`、`--draw3-palm-eraser-test`、`--draw3-eraser-hidden-test`、`--draw3-renderer-pixel-test`、`--draw3-canvas-debug-test`、`--ui3-host-offscreen-test`、`--page-control-hidden-test`、`--state-mode-production-test`、`InkeysHeadlessTests --no-window`（510 秒）通过；`--draw3-hidden-test` 首次在机器高负载下失败（耗时 123 秒，正常约 23 秒），随即重跑两次通过，记为偶发。
- 规范：`draw3-integration.md` 新场景“画布缓存预算、档位与逐步回收”，`configuration-i18n-and-assets.md`、新建 `settings-storage.md`、`settings-navigation.md`、`canvas-pan.md`、`memory-resource-lifecycle.md`、`index.md`。
- 留给用户的事项：档位数值、上下限与 `Auto` 规则待确认（`cache-measurements.md` 第 5 节）；“存储”页说明文案（`SettingsUI.Storage.E`：“更大的缓存让翻页、平移和撤回更流畅”）与实测不符——翻页装入新页时会清空合成池，缓存大小对翻页没有帮助，建议改成“平移和撤回”（i18n 改动，未做）；`Auto` 只在启动时判定一次。

## 待做

- 无（等待用户确认档位数值与说明文案）。

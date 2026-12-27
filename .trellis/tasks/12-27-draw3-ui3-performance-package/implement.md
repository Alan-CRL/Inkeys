# 执行顺序

- [x] 核验工作树、分支和冲突，合入 dev，移植旧计量到新链路，核对生成文件与测试目标，检查暂存范围后完成第一次合并。
- [x] 梳理当前日志、采集和测试。合入 bugfix/zhaoxin，检查仅引入预期资料与探针，完成第二次合并。后续修改不提交。
- [x] 完善会话、UI3 / Bar 与 Draw3 关联、纠正合成现场、报告、手动与自动入口及脚本夹具。
- [x] 按仓库 PATH 规则用 ARM64 MSBuild 构建 InkeysRepo.sln /p:Configuration=Debug /p:Platform=ARM64。运行已核实的无窗口 CLI、脚本回归和离屏探针含异常模拟。
- [x] 构建 Release x64 / ARM64，打包并核验解压后文件、架构、哈希和依赖。检查 git diff --check、冲突标记、BOM、换行和非预期变更。
- [x] 报告复现场景、产物位置、验证边界。保留原始工作区内容，不覆盖用户更改，不自动回退或更改签名。

## 2026-12-27 验证记录

- 当前分支为 diagnostic/performance。解决 29 个冲突文件后，以 a47b71076 合入本地 dev 06320f748，再以 22deb8ecf 合入 bugfix/zhaoxin e9c2d4964。两者均为 HEAD 祖先。新增诊断功能保留在工作区，未推送。暂存区和未解决冲突均为空。
- ARM64 MSBuild 构建 InkeysRepo.sln 的 Debug ARM64、Release x64 和 Release ARM64 均退出 0。日志位于 Build 下的 *-final.perf.log。仍有第三方数值转换和 libnethost 缺少调试符号等警告。
- 原生无窗口测试通过 5 项，覆盖主栏自动收起及交互、接触输入、设备性能、渲染调度。详见 Build/Tests/1227-125653-a320/report.json。
- Windows PowerShell 5.1、PowerShell 7 分别运行 Test-Draw3-Performance.ps1，各 514 项通过，退出 0。前一轮并发链接时有一项合成 worker 超时。构建结束后保持原超时和断言重跑通过。详见 Build/ps51-recheck.perf.log 和 Build/ps7-retry.perf.log。
- 两份正式 ZIP 解压后检查目录层次、文件清单、哈希、实际 PE 架构、静态依赖和脚本来源。分别运行 performance-test、performance-launch-test、resource-probe-test、resource-probe-list、resource-probe-upload-test（均带 --draw3- 前缀），退出码均为 0。
- 两个解压副本的资源矩阵各完成硬件 28 项、WARP 28 项。x64 独立探针在本机 Adreno X1-85 和 WARP 通过。模拟错误清除时 B0、B1、B2、D1 如期失败，逐片对照通过。原始结果在 Build/Tools/PerformanceProbe 下的 v5-packed-x64、v5-packed-arm64 和 simulate。
- 两份包内分析器都通过 Windows PowerShell 5.1 离线组合验证。Build/Draw3PerformanceTests/synthetic-with-real-post-tests 中的 UI3 和书写数据来自合成夹具，仅资源矩阵及 x64 离屏探针为实测。两组均核验 56 个 worker，x64 探针核验成功，ARM64 如实标记未采集。
- git diff --check 通过。对照按工作区规则检出的 HEAD，原文件的 BOM 和换行保持一致。

## 正式交付

目录为 Build/Draw3PerformancePackages。压缩包 SHA256 如下。

| 平台 | 文件 | SHA256 |
|---|---|---|
| x64 | Draw3Performance-v5-x64-20261227-050319-7442814f57ce44888b6d0d985b9cd399.zip | 288c0f01661403a5c1a447ab109a28835a3efc0532df80ce834aae3c84e51bc2 |
| ARM64 | Draw3Performance-v5-arm64-20261227-050947-2ec8b31d15904ed293c1088bdb0f981c.zip | 14f4c63e1a1506f34abab83c41b18ae90ea5f87c6090e86046af29a5e3b42bda |

默认从 Run-Draw3-Performance.cmd 启动，展开主栏后重复起笔，比较空闲后首笔及手动收起。兆芯使用 x64 的 -ZhaoxinProbe -Zip，依次纠正相交圆和不相交圆，记录首次异常序号与位置。正常退出后检查并回传本轮完整结果。详细步骤见 Scripts/Draw3Performance/README.md。

本轮未启动产品 GUI、自动输入或压力负载，未运行需窗口的全套用例，也未在兆芯硬件上复现。软件提交时间不等同于显示时刻。目标设备的卡顿与纹理原因待实测确认。

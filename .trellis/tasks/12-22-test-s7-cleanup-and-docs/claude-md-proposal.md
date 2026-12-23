# 建议修改：用户全局 `CLAUDE.md` 第 2 部分第 3 节

用户批准开工时没有点名这份文件，所以没有修改，由用户决定是否采用。现有内容与新做法只有一处冲突：默认配置是 `Debug | ARM64`。

建议把该节替换为：

```markdown
## 3. InkeysRepo / Inkeys3 Specific Build Rules

以下规则只适用于 InkeysRepo / Inkeys3，不适用于 Inkeys2。

1. 验证改动统一使用 `python Tests/run.py`：它会构建并只运行受影响的测试。需要能直接运行的主程序时加 `--product`。不要直接启动测试程序，也不要另写测试脚本。
2. agent 的默认配置为 `Test | ARM64`（开优化、带测试代码），由上述命令自动选择。`Debug | ARM64` 留给用户在 Visual Studio 里断点调试；`Release` 只用于发布。
3. 需要直接构建时使用 `InkeysRepo.sln`，不要默认单独构建 `Inkeys.vcxproj`；PptCOM、InkeysBase、InkeysApp 与 Inkeys 的依赖顺序由 Solution 处理。
4. 当前主要开发机器为 Windows 11 ARM64，优先使用 Visual Studio 安装目录中的 ARM64 原生 `MSBuild.exe`；不硬编码 Visual Studio 版本号。
5. 完整 Solution Build 的超时时间至少为 15 分钟。公共头文件或公共编译设置改动后，全量重编约需 8 分钟。
6. 会抢占前台的测试默认不跑；需要时用 `--request` 申请，得到用户同意后再运行。
7. 每次运行测试前先执行 `python Tests/run.py --board`，把打印的看板地址立即发到聊天里，再开始测试。
8. 测试说明见仓库内 `.trellis/spec/native-desktop/testing.md`。
```

第 4 节（PATH 冲突）不需要改：运行器启动 MSBuild 时已经自行规范化环境变量。

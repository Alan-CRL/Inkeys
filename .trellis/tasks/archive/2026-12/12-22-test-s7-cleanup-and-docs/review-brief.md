# 复审说明（交给 Codex gpt-6.2-sol，只读）

## 背景

Inkeys 的测试体系推倒重建：四套入口合成 `python Tests/run.py`，产品源码改为两层静态库，产品内自检移出 `Inkeys.exe`。全部改动未提交，位于工作树 `D:\Project\Inkeys\Repo\Inkeys-draw`，分支 `feature/test`，基线 `72f31250`。

先读：
- 需求与验收：`.trellis/tasks/12-22-test-architecture-rebuild/prd.md`
- 设计与偏差：同目录 `design.md`（§8 是实施中的偏差，以它为准）
- 证据：同目录 `research/implementation-results.md`
- 使用说明：`.trellis/spec/native-desktop/testing.md`

查看改动：`git status --porcelain -uall`、`git diff -M HEAD`。大量文件是 `git mv` 后的小改动，请用 `-M` 避免误当成新文件。

## 请重点找这些问题

1. **发布版风险**：静态库分层、`INKEYS_TESTING` 合并、自检外移之后，Release 是否可能与迁移前行为不同？例如静态初始化顺序、未被链接的目标文件、宏默认值、`IdtMain.cpp` 启动流程被误删的逻辑、CI 工作流能否照旧工作。
2. **测试变弱**：迁移、分片（`TakeShard`）、断言改写是否让某些检查不再执行、恒为真、或失败被吞掉？重点看：
   - `Tests/support/Main.cpp`、`Record.h`、`Shard.h`
   - `Bar.AttributeDirty.Test.cpp`、`Bar.EraserAttribute.Test.cpp`、`Bar.GeometryAttribute.Test.cpp`、`Bar.MultiTarget.Test.cpp`、`Bar.ShapeEditor.cpp`、`Bar.Golden.Test.cpp` 的分片
   - `Draw3.HapticTraceTests.inl` 的 `WithoutEmptyLoops`
   - `Draw3.HiddenWindowTest.cpp` 的 `dragUntil`
   - `Tests/platform/window.test.cpp`、`message_box.test.cpp`
3. **运行器误报或漏报**：是否存在把失败、崩溃、超时、没有运行的用例报告为通过的路径？并发令牌、超时、补跑、复跑、批量执行、取消、多工作树同时运行时有没有竞态？
4. **受影响分析漏选**：`Tests/runner/affected.py` 的依赖图与 `Narrowing` 收窄规则，哪些真实改动会被错误地排除？
5. **看板安全**：`Tests/runner/dashboard.py` 是否可能被其他网页或本机其他程序借用来执行操作、读取仓库外文件？
6. **清理安全**：`Tests/runner/clean.py` 是否可能误删不属于测试的数据、跟随目录联接、或把“移到回收站”变成永久删除？
7. **规范与约定**：C++ 源文件应为 UTF-8 BOM + CRLF；是否有无关改动混入；文档与实际行为是否一致。

## 约束

- 只读。不要修改、暂存、提交任何文件，不要运行 `--clean`、`--approve`、`--accept-baseline`。
- 不要构建（机器正在被使用）。可以运行 `python Tests/run.py --no-build <用例>` 和 `--list` 之类的只读命令，也可以写脚本到系统临时目录做验证。
- 已知且已登记、不需要再报的问题见 `research/implementation-results.md` §5。

## 输出

按严重程度排序。每条包含：文件与行号、具体会怎样出错（给出触发条件）、依据、建议的最小修改。区分“确认”和“怀疑”。没有把握的不要写成确认。最后列出你检查过、认为没有问题的方面。

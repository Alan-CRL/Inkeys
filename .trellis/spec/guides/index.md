# Thinking Guides

> **Purpose**: Expand your thinking to catch things you might not have considered.

---

## Why Thinking Guides?

**Most bugs and tech debt come from "didn't think of that"**, not from lack of skill:

- Didn't think about what happens at layer boundaries → cross-layer bugs
- Didn't think about code patterns repeating → duplicated code everywhere
- Didn't think about edge cases → runtime errors
- Didn't think about future maintainers → unreadable code

These guides help you **ask the right questions before coding**.

---

## 运行测试（所有模块必读）

主产品、笔迹模型、着色器和 PptCOM 的自动测试只有一个入口：`python Tests/run.py`。写法、标签、失败解读和批准规则见 [testing.md](../native-desktop/testing.md)，写测试或验证改动前必读。

**每次运行测试前，先把看板地址发到聊天里**，让用户能实时看进度：

1. 执行 `python Tests/run.py --board`，几秒内会启动或复用看板，并打印真实地址。端口可能顺延，不要凭记忆写死。
2. 立即给用户发一条消息，写明地址、要跑什么、大概多久。要用能马上显示的方式发出，不能等测试跑完再写进总结。
3. 再运行测试。日常用 `python Tests/run.py`，只跑受改动影响的用例；收尾用 `--all` 跑一次全量。

其他底线：

- 子 agent 不能直接和用户说话时，由主 agent 在派发前发出地址；子 agent 在结果里也附上。
- 规划任务时，凡是会改代码的，都把 `.trellis/spec/native-desktop/testing.md` 写进 `implement.jsonl` 和 `check.jsonl`，这样子 agent 会自动读到。
- 只有退出码 0 才能说“测试通过”。退出码 3 表示有用例没得出结论，要写明是哪些、为什么。
- 失败时先读命令行给出的原因、位置和调用栈，不要靠反复重跑放过。
- 抢前台的用例必须由用户同意，不得代为批准。画面变化由 agent 逐张看图后自己采用，拿不准的才用 `--ask-baseline` 请用户看。
- 不直接启动测试程序，不另写测试脚本；CI 只构建，不跑测试。

---

## Available Guides

| Guide | Purpose | When to Use |
|-------|---------|-------------|
| [Code Reuse Thinking Guide](./code-reuse-thinking-guide.md) | Identify patterns and reduce duplication | When you notice repeated patterns |
| [Cross-Layer Thinking Guide](./cross-layer-thinking-guide.md) | Think through data flow across layers | Features spanning multiple layers |

---

## Quick Reference: Thinking Triggers

### When to Think About Cross-Layer Issues

- [ ] Feature touches 3+ layers (API, Service, Component, Database)
- [ ] Data format changes between layers
- [ ] Multiple consumers need the same data
- [ ] You're not sure where to put some logic
- [ ] You are adding an event kind, JSONL record, RPC payload, or config field
- [ ] UI / command code starts casting raw payload fields directly

→ Read [Cross-Layer Thinking Guide](./cross-layer-thinking-guide.md)

### When to Think About Code Reuse

- [ ] You're writing similar code to something that exists
- [ ] You see the same pattern repeated 3+ times
- [ ] You're adding a new field to multiple places
- [ ] **You're modifying any constant or config**
- [ ] **You're creating a new utility/helper function** ← Search first!
- [ ] Two files read the same untyped payload field with local casts
- [ ] Multiple branches update the same derived state from `kind` / `action`

→ Read [Code Reuse Thinking Guide](./code-reuse-thinking-guide.md)

### When Verifying AI Cross-Review Results

- [ ] Reviewer claims "user input can be malicious" → Check the actual data source (internal manifest? user config? external API?)
- [ ] Reviewer flags "missing validation" → Is the data from a trusted internal source?
- [ ] Reviewer says "behavior change" → Read the code comments — is it intentional design?
- [ ] Reviewer identifies a "bug" in test → Mentally delete the feature being tested — does the test still pass? If yes → tautological test

**Common AI reviewer false-positive patterns**:
1. **Trust boundary confusion**: Treating internal data (bundled JSON manifests) as untrusted external input
2. **Ignoring design comments**: Flagging intentional behavior documented in code comments as bugs
3. **Variable misreading**: Not tracing a variable to its actual definition (e.g., Map keyed by path vs name)

**Verification rule**: Every CRITICAL/WARNING finding must be verified against the actual code before prioritizing. Budget ~35% false-positive rate for AI reviews.

---

## Pre-Modification Rule (CRITICAL)

> **Before changing ANY value, ALWAYS search first!**

```bash
# Search for the value you're about to change
grep -r "value_to_change" .
```

This single habit prevents most "forgot to update X" bugs.

---

## How to Use This Directory

1. **Before coding**: Skim the relevant thinking guide
2. **During coding**: If something feels repetitive or complex, check the guides
3. **After bugs**: Add new insights to the relevant guide (learn from mistakes)

---

## Contributing

Found a new "didn't think of that" moment? Add it to the relevant guide.

---

**Core Principle**: 30 minutes of thinking saves 3 hours of debugging.

## Draw3 Cross-Layer Triggers

For Draw3 migration work, also check these boundaries before changing code:

- `InkPoint`, `HighlighterPrimitive`, constant buffers, and HLSL register layouts.
- L0/L1/L2 commit, composition, clear, and resize semantics.
- Window-procedure to drawing-thread mailboxes and transparent-presenter fallback.
- Residual `main2.cpp`, `main3.cpp`, `renderer2.h`, `shader.hlsl`, or `ResTest/` references.

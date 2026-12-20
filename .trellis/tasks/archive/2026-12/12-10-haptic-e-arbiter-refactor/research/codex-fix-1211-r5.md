**REQUEST CHANGES**

**Blocking — 旧呈现会话退役重试仍可能让「进入白板」漏震。**

- **证据**　Host 已激活白板并开放输入，随后才进入旧会话退役。单次 DComp 退役最多等待 1000 ms。超时后 Host 每隔 250 ms 重试，直到退役成功才清除 `environmentPending`。仲裁器在该标志清除前无法确认白板已提交，首次发送超过 2000 ms 后也不会再补发。W11a 只覆盖了 300 ms 后直接清除 pending 的路径。 [Draw3.Host.cpp:2172](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.Host.cpp:2172) · [Draw3.Host.cpp:1850](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.Host.cpp:1850) · [Draw3.Presentation.h:43](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.Presentation.h:43) · [Draw3.DrawingController.cpp:25035](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:25035) · [Draw3.HapticArbiter.inl:508](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:508) · [W11a.txt:14](/D:/Project/Inkeys/Repo/Inkeys/InkeysHeadlessTests/data/haptic-trace/W11a.txt:14)
- **场景**　笔点「进入白板」，首发振动在新窗口取得前台时丢失。白板已可用，但旧桌面会话的 DComp 退役在首次 Click 发出 2 秒后才重试成功。此时补发已过期，用户能进入白板，却感受不到按钮振动。
- **最小修复**　白板目标确认并成功激活后，在首次等待旧会话退役前处理一次 Click 补发，沿用现有绑定和 W4 门禁检查。补一条旧会话在 2 秒后才退役成功的用例，验证 Click 已在目标提交时补发一次。

只读核对了 W12f、W12g、S07e 和 W1e 的源码与基线。E2b G1/G4/G7、`git diff --check` 和 27 个 C++ 源文件的 UTF-8 BOM、CRLF 检查均通过。现有 ARM64 触觉自测两次启动均被 Windows 沙箱拒绝，提权请求也未能完成，因此本轮未独立复跑 121 条，也未做实机复测。
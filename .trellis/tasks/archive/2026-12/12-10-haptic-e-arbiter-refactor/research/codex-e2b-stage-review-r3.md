r2 原反例在无 route hold、第二次读取仍是 B 的有效样本时已关闭。B12 会先命中控件并扣住预设，B 回到画布后由 B25 恢复。W7i 覆盖常规换笔，竞态结论来自代码审查。

- **同段可命中两次。** `RefreshHoverLayer` 先命中 A，窗口线程随后发布 B 的样本和 Enter 请求，B12 换绑后 `AdoptHoverFor` 又命中 B。单槽邮箱的两次读取可以看到不同样本。 [Draw3.HapticArbiter.inl:241](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:241) · [Draw3.HapticArbiter.inl:574](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:574)
- **A 的 route hold 仍可让 B 在控件上误发预设。** 沿用期间 `TickPreset` 跳过补判，A 的层结果只对 A 生效，因此 B 换绑时会直接 Tick。换绑后，常规刷新会先过滤 A 的样本，B 的样本又无法解除 A 的沿用。 [Draw3.HapticArbiter.inl:379](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:379) · [Draw3.HapticArbiter.inl:545](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:545)

B15 和 `RestoreDeferredRange` 共用这条补判路径。B15 要求已有绑定，延后恢复要求 `attached_ == 0`，两者的门禁互斥。延后恢复仍可能在常规刷新已命中 A 后补判 B，属于第一项。 [Draw3.HapticArbiter.inl:304](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:304) · [Draw3.HapticArbiter.inl:488](/D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticArbiter.inl:488)

E2b approved — no
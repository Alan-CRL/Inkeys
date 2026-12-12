**重要 4 · fixed。** Slider 浮窗轻点在进入 FineDial 前锁存抬笔资格，收尾时会通知一次。普通拖动若在 Move 中已进入 FineDial，取值时 `fineDialGesture` 已为真，抬笔仍不通知。其他分支未发现回归。长按锁定若已成功入队，抬笔通知会由同一凭据的 `submitted` 去重。[抬笔判定](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/UI/Bar/Bar.Interaction.cpp:8103) · [去重](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticRequest.h:436)

**建议 3 · not fixed。** `Seek` 等待窗口移动交接时取消，仍可能带着默认 `allowClick=true` 返回，进入主按钮的反馈通知和点击业务分支。这是 r3 前已有的路径。[取消早退](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/UI/Bar/Bar.Interaction.cpp:10043)

**建议 5 · partial。** 仲裁器注释已修正，Q1–Q4 已补齐，R1/R2 的补发预期已标作废。新表 Q2 的抬笔预期应限定于可拖布局。Q3 日志栏沿用 Up 后入队的预期，与长按锁定时入队冲突，也漏写了中途进入 FineDial 后抬笔不震的例外。[实机清单](D:/Project/Inkeys/Repo/Inkeys/.trellis/tasks/12-10-haptic-e-arbiter-refactor/research/realdevice-checklist.md:17)

以上为只读静态复核，未构建、运行或实测。
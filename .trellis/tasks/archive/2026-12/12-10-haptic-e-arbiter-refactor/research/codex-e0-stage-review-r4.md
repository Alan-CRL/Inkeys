原来的无花括号 `if` 插标记变异会被拒绝，但 G0 仍未关闭。
[g0_check.py:167](D:/Project/Inkeys/Repo/Inkeys/.trellis/tasks/12-10-haptic-e-arbiter-refactor/scripts/g0_check.py:167) 放行 `Draw3.HiddenWindowTest.cpp` 的任意改动，而该文件编入正式程序。静态复核可见，在其中加入调用 `std::exit(1)` 的全局初始化器，能让正常启动提前退出，同时通过 `check()`，无需改脚本或清单。
E0 冻结、E1 可以开工？**否。**
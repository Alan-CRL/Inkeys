# 执行计划

1. `Draw3.DrawingController.cpp`：实现 `LiveCursorTip`，按 design §2 接入主指针、主指针激光点、触摸软/硬笔圆点、触摸激光点；补诊断字段。
2. 规范：`.trellis/spec/native-desktop/draw3-cursors.md` 光标层合同补“接触中自绘光标位置 = 可见笔迹末端；无预测时为输入最后点”。
3. 编码：UTF-8 BOM + CRLF。

## 验证

- 构建 `InkeysRepo.sln Debug|ARM64`。
- 自检：`InkeysHeadlessTests.exe --no-window`、`Inkeys.exe --draw3-hidden-test`（光标相关断言）；`--draw3-whiteboard-window-test` 会弹窗，先问用户。
- 实机：白板与桌面分别用笔、鼠标、触摸快速书写，开/关预测各一次；打开“光标调试信息”日志核对光标坐标与笔迹末端。

## 回退点

- 单文件改动，整体还原即可。

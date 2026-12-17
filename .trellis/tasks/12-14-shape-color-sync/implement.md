# 形状颜色同步 · 执行计划

## 顺序

1. [x] Draw3 SetStyle 入口归一两色 + Log 诊断（design §3）。
2. [x] `Draw3.ShapeRecognition.cpp` 三处补写填充色与填充透明度。
3. [x] 形状面板属性行插入颜色块 + 分隔线：控件下标、数组、分隔线位置、命中、绘制（design §1 控件与布局）。
4. [x] 颜色块调色层（11 预设 + 自定义），预设写笔色；自定义复用主栏 ColorPicker，扩展来源标记与锚点（design §1 调色层）。
5. [x] 关闭规则接入现有面板收起路径。
6. [x] 同步受影响断言：`Bar.GeometryAttribute.Test.cpp`（控件数 70→72 等）、ShapeEditor 颜色用例、必要的金样。

## 验证

- 构建：`InkeysRepo.sln`，`Debug | ARM64`，ARM64 原生 MSBuild，超时 ≥ 5 分钟。
- 无窗口自检：只跑相关子集（GeometryAttribute、ShapeEditor、AttributeDirty 如受影响），用 `& exe | Out-File`，避免参数尾空格误启动产品。
- 实机（用户）：AC1–AC6。

## 约束

- 改动的 .cpp/.cppm/.h/.inl 保持 UTF-8 BOM + CRLF；不用 sed -i 改源码。
- 只改必要行，不顺手重构浮条或绘制面板。
- 全部子任务完成并实机后统一提交。

## 收尾

- 2026-12-17：用户确认已完成并要求归档（原话：“这两个任务 12-14-shape-color-sync 和 12-14-bar-instance-independence 我怎么记得是已经完成了的？……好像都可以归档并提交了”）。代码 0388fad1（2026-12-15，refactoring/draw2），未推送。

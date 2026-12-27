# 初步调查记录

调查日期：2026-12-20
范围：只读源码与现有测试检查，未修改产品代码，未执行构建或运行测试。

## 椭圆编辑回退

- Inkeys/Inkeys.vcxproj:1330 将 inkStrokeModelerTest/draw3/shape_core.cpp 编入 Inkeys。shape_core.cpp 引入共享交互实现 shape_interaction.inl。
- Inkeys/Inkeys/Drawing/Draw3/Draw3.ShapeRecognition.cpp:475-485 在识别结果为椭圆时，根据识别几何分别构造 Circle 或 Ellipse 对象。
- inkStrokeModelerTest/draw3/shape_interaction.inl:186-197 为椭圆生成中心、长轴、短轴和焦点编辑控制点。:299-319 更新椭圆轴，并要求长轴不短于短轴。相等轴长是允许的。
- 同文件 :669-699 中，越界编辑预览会保留最近有效的视觉候选，但将 canCommit 设为 false。:712 中 Commit 仅在 canCommit 为 true 时返回对象。
- Inkeys/Inkeys/Drawing/Draw3/Draw3.ShapeRuntimeActions.inl:697-750 负责编辑预览和提交。提交没有候选对象时会撤销暂存预览。
- 由此可提出一个待验证假设：指针最终位置略微越过等轴边界，会导致抬起时提交失败并恢复旧对象。源码表明等轴本身有效，因此该假设不能替代对精确等轴和边界越界的回归测试。

## 颜色排列

- Inkeys/Inkeys/UI/Bar/Bar.PanelLayoutModel.cppm:45-61 定义 DrawColors 的稳定颜色键，并给出组件页默认排列。列表顺序保存在面板布局中。
- Inkeys/Inkeys/UI/Bar/Bar.DrawAttribute.cpp:143-150 使用 DrawColors 列表位置安排主栏颜色项。
- Inkeys/Inkeys/UI/Bar/Bar.GeometryAttribute.cpp:792-793 以及 Inkeys/Inkeys/UI/Bar/Bar.ShapeEditor.cpp:1540 按连续颜色下标排布形状色板。Bar.ShapeEditor.cpp:1554、1895、2489 按下标读取预设色，尚未使用组件页保存的列表顺序。
- 实施时应通过颜色键决定位置，再通过颜色身份决定颜色值和激活动作。用户要求两种形状色板与组件页当前设置一致，因此应包含保存后的自定义顺序。

## 形状属性色块命中

- Inkeys/Inkeys/UI/Bar/Bar.GeometryAttribute.cpp:1935-1936 通过已呈现的 f.palette 判断指针是否位于色板内，并将此判断与主属性面板所有权合并。
- 同文件 :1976-1984 在色板打开且按下被判断为色板外时关闭色板。:1913-1917 显示预设色点击应用颜色后按预期保持色板展开。
- Inkeys/Inkeys/UI/Bar/Bar.Interaction.cpp:9217 在公共输入阶段调用形状属性面板的 Pointer。左侧色块问题需要重点核对局部色板范围和各按钮命中矩形，而不仅是外层窗口是否接收事件。
- Inkeys/Inkeys/UI/Bar/Bar.GeometryAttribute.Test.cpp:443-475 现有覆盖包括首个预设色和自定义入口的悬停像素反馈及关闭按钮，没有覆盖全部预设色点击，也未覆盖主属性面板边界外的色块。
- 当前源码可解释被判断为色板外时为何会收起，但尚未确认可见的左侧色块为何落入该分支。需要补充直接指针命中回归用例。

## 现有验证入口

- 仓库根目录有 InkeysRepo.sln、InkeysHeadlessTests 工程以及 inkStrokeModelerTest.sln 和 inkStrokeModelerTestTests 工程。
- 本轮未改代码，因此没有执行构建或测试。具体目标与命令在实施前再按改动范围核实。
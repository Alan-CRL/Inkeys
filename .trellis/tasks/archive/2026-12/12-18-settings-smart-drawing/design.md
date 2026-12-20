# 智能绘图设计

[预览](smart-drawing-preview.html)默认打开详情。顶部的主题、宽度、重置仅用于评审。返回展示父页入口局部，重进保留预览状态。三项初值与优先级取自 Other.Config.cppm:667–673。

## 设置与导航

- 参照 Setting.Pages.cpp:807、1462 的 NavigationRow、返回按钮、PageHeader 和 PageContentStart。在 Setting.Pages.h:190 末尾追加 DrawingSubpage::SmartDrawing，沿用 NavigateDrawingSubpage 和独立滚动位置。复查 Setting.cpp 的绘制详情分支及父级设置切换。保留原「形状识别」分组和前后顺序。
- 沿用 Setting.cpp:5454 的三个 ToggleRow 与一个 ComboRow，继续使用 LineStraightening、ShapeCorrection、DwellCorrection、RecognitionPriority。仅值变化时调用 SyncDraw3State 与 QueueConfigWrite。导航与插图无写入。
- 按 Setting.cpp:5438、Setting.Controls.cpp:1212 的 InlineRowContent 设计内联区域。每项独立 visibilityId，开关关时仍保留摘要。复用条件动画和卡片分隔线。通过同一份布局计算测高和渲染，使用原生绘图线段、轮廓和主题色，按 DPI 缩放。图例无输入命中，无资源下载。设计稿的点阵背景用于区分手绘示意和控件。
- 宽度充分时线形三列、形状六列两行。空间不足时，线形改为一行一种，图形按实测标签宽度换行。步骤图保持先后顺序，避免把颜色作为唯一区分依据。沿用现有本地化资源和同步流程。

## 形状示例轮播

- 参照 Setting.Pages.cpp:1493、1521 的笔速橡皮示例区，按三页标题、说明与步骤图的最大高度预留空间，固定分页圆点和下方图集。沿用笔速橡皮的非交互圆点，仅指示当前页。保留同一位置的 InlineRowContent，切换场景只改变展示状态。
- 每页依次展示已有笔迹、本次添画和规整结果。补边示例三步。乱序示例四步，半条上边与右下角起初分离，第三步用其余笔画接起来。圆弧示例四步，先画一段弧，再沿同一轮廓大幅重描，补全圆周后呈现规整的圆。将重描笔画略微错开，便于辨认整段重叠。
- 每 8 秒自动切换一次，第三页后回到第一页。收起、离页、滚出可视区域时停止计时。减少动态效果时直接切换，仍可看到全部示例。轮播状态不写入配置。

## 图解依据

- CV/LineRecognition.cpp:477、1232 和 InkeysHeadlessTests/draw3_shape_recognition_tests.cpp:3828。高速出锋影响直线判断，减速为建议。直线可补两翼成箭头。
- Drawing/Draw3/Draw3.ShapeRecognition.cpp:2301 从三段起尝试虚线，InkeysHeadlessTests/draw3_shape_recognition_tests.cpp:3749 断言三段可形成虚线。Draw3.DrawingController.cpp:34487、34504 在等待续画时暂存结果，最后一段抬笔约 1 秒且无其它待处理输入后显示，另起无关笔画也可提前结束等待。图示手绘与输出都明确画三段。
- Drawing/Draw3/Draw3.ShapeRecognition.cpp:1675、InkeysHeadlessTests/draw3_shape_recognition_tests.cpp:1748 支持非顺序拼边，最终须连通。CV/ShapeRecognition.cpp:861、899 允许多笔重描，仍检查缺口和绕圈。不同笔画之间可以自由重叠，整段轮廓也可重复描画。这里说的是多笔重描，单笔连续绕圈仍有涂画判定。
- CV/ShapeRecognition.cppm:14、88，CV/ShapeRecognition.cpp:32、1867，Drawing/Draw3/Draw3.ShapeRecognition.cpp:459、1619、2093。图集按实际输出选样，三角形还可规整为等腰、等边等。正多边形仅五、六边。连续、相同样式的相关笔迹才有机会合并。
- InkeysHeadlessTests/draw3_shape_recognition_tests.cpp:2744 验证前三边已拉直后第四笔参与再识别。将「重回识别」解释为这个续画场景。已拉直示例以两项同时开启为前提，单独开启形状纠正也能分笔画。
- Drawing/Draw3/Draw3.DwellDetector.h:13、125 和 Draw3.DwellCorrection.inl:74、123、143。停留阈值为 1.0 秒。直线可跟随笔尖，形状命中控制点后可拖动，否则固定。

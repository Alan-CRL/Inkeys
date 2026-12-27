# 白板合成核对记录

以下为规划时核对的现状。规范路径相对 .trellis/spec/native-desktop，产品源码相对 Inkeys/Inkeys/Drawing/Draw3。旧规范中的白板层序由本任务 R1 调整，桌面仍按原合同。

| 查阅位置 | 与修改有关的约束 |
| --- | --- |
| draw3-integration.md:1117、1120 | 原层表从画布向上为 ShapeEditor、Controls、Cursor。空树根直接承载交换链，纯位移可只改偏移。手动路径从干净底图恢复相交区域，再逐层混合。 |
| whiteboard.md:448、467–474 | 上层在墨迹、背景及画布特效之后。白板手动链常驻 cleanCanvas。HWND flip 两份损伤独立累计，成功才清当前份并换缓冲。Sequential 也需重组所有相交层。 |
| whiteboard.md:539–543、559、570 | 控件整批受理，主栏及面板共用一块，左右翻页独立。块内损伤与整批受理分离，命中在提交成功后发布。窗口重建不可复用旧代次候选。 |
| draw3-cursors.md:249、whiteboard.md:254 | 画布光标、激光笔尖和标记属于光标层。窗口系统光标另行选择。Draw3.PenCursor.cpp:478 已处理控件上的系统默认指针。 |

## 复核入口

- Draw3.TransparentPresentation.cpp:2012、2045、3815 分别检查容器挂接、按层取槽及建树条件。6714–6726 的探针把挂接序与块更新序放在一起判断，白板验证必须按层身份追踪块的父容器。
- Draw3.PresentationLayers.h:98、484、521 分别检查损伤合并、局部损伤及相交遍历。Draw3.TransparentPresentation.cpp:1719、1734 分别回放像素和调试框，4404、4425、4443、4527、4617 分别涉及块变化、双缓冲、恢复、轮换及拒收修复。
- InkeysHeadlessTests/draw3_environment_tests.cpp:754 当前相交用例只有形状编辑和光标，不能发现控件层序回归。InkeysHeadlessTests/draw3_composition_clock_tests.cpp:64、106 可复用局部损伤和裁剪用例。

# 快捷键与按键的现有行为和验证边界

以下是 feature/hotkeys 建立任务时核对的产品路径。这里只记录现状和后续需要验证的差异，产品选择以[需求文档](../prd.md)为准。

## 绑定与范围

- [设置页](../../../../Inkeys/Inkeys/UI/Setting/Setting.Pages.cpp#L2457)按六个固定组合生成开关。[配置](../../../../Inkeys/Inkeys/Other/Other.Config.cppm#L638)是六个默认开启、排除上传的布尔字段。[配置测试](../../../../InkeysHeadlessTests/keyboard_shortcut_config_tests.cpp#L45)覆盖独立开关的保存、重启读取和上传排除。两种重做在界面上可归为同一行动，旧开关的值仍需分别保留。
- [全局注册](../../../../Inkeys/Inkeys/Input/KeyboardShortcuts.cpp#L88)目前只有 Ctrl+Alt+X。[普通快捷键](../../../../Inkeys/Inkeys/Input/KeyboardShortcuts.Transport.h#L230)依据批注、编辑焦点和模态状态判定归属。应用内两条绑定冲突与操作系统注册失败是不同情形，后者无法靠删除另一条应用内绑定解决。
- [主栏快捷键处理](../../../../Inkeys/Inkeys/UI/Bar/Bar.KeyboardShortcuts.cppm#L315)区分设置获得焦点、白板切换、最小化及页面变化。[交互循环](../../../../Inkeys/Inkeys/UI/Bar/Bar.Interaction.cpp#L8968)有统一的快捷键分发入口。分发位置与操作目标需分开验证，尤其是白板活跃、从白板返回桌面以及设置页预览时。
- [默认清空与往返规则](../../../spec/native-desktop/keyboard-shortcuts.md#L35)区分持续按住 Ctrl 期间的两次独立 Delete、按键自动重复和中途打断。[主栏业务测试](../../../../Inkeys/Inkeys/UI/Bar/Bar.KeyboardShortcuts.cppm#L446)覆盖清空与取消等路径，[白板测试](../../../../Inkeys/Inkeys/UI/Bar/Bar.KeyboardShortcuts.cppm#L641)覆盖往返时不清空。[识别第二次 Delete](../../../../Inkeys/Inkeys/UI/Bar/Bar.KeyboardShortcuts.cppm#L115)会检查清空意图和按键会话。[发起清空](../../../../Inkeys/Inkeys/UI/Bar/Bar.KeyboardShortcuts.cppm#L184)目前用 `!toggle` 标记第一次 Delete，[分发](../../../../Inkeys/Inkeys/UI/Bar/Bar.KeyboardShortcuts.cppm#L237)将普通清空交给该路径。上述连续按键识别仅描述旧实现。R4d 由执行时当前页的内容决定。原开关移交「清空（空白页进入选择）」的 Ctrl+Delete 绑定。复用现有页面身份、清空回执和空页复核，按行动标识区分两个入口。一次执行只走一个分支，成功清空不能在同一次触发中继续切到选择。后续请求等前一项完成再判断，失效、拒绝和失败不能当成空页。普通「清空」始终保留工具。

## 笔侧键和驱动映射

- [RTS 设备信息](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.RealtimeStylus.cpp#L1015)读取设备种类和集成标记，集成标记只有在成功取得设备能力时才有依据。不能据此推断具体按键可用，或把未知设备当成已确认的数位板。
- [生产订阅](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.RealtimeStylus.cpp#L84)未包含笔按钮事件，[按下和释放回调](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.RealtimeStylus.cpp#L1507)直接返回成功。[现有测试辅助函数](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.RealtimeStylus.cpp#L2141)精确核对订阅集合。驱动是否提供独立标识和成对事件需要实机验证。
- [键盘事件](../../../../Inkeys/Inkeys/Input/KeyboardShortcuts.cpp#L48)标记模拟输入，[匹配逻辑](../../../../Inkeys/Inkeys/Input/KeyboardShortcuts.Transport.h#L182)单独处理这类事件。需区分可识别的原生侧键、与实体键盘不可区分的普通键、带模拟标记的事件。仅收到字母 B 无法证明是笔侧键。当驱动与实体键盘上报相同的普通 B 时，按同一触发键处理，依据实际绘制接触的鼠标、触摸、笔分类筛选适用范围。屏幕笔和数位板笔共用笔这一类。带模拟标记的事件仍需单独验证。
- [画布落笔路径](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp#L27118)结合当前工具、笔尾、右键和选择模式决定本次接触使用的工具。侧键按住擦除要覆盖落笔前已按住、落笔中按下、擦除中释放、同笔按下又释放、取消接触及设备离开等情况。

## 临时工具与激光尾迹

- [落笔时的工具与样式](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp#L27067)来自当前窗口。已有活动接触时会[沿用首个接触记下的工具](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp#L27108)，[图形之间有例外](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp#L4629)。R7a 将按键切换限制在画布无接触时。[接触重叠判断](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp#L27085)还会按事件时间比较接触先后，需验证先收到抬起、后处理另一个较早落笔的情况。首个接触抬起时可能仍有其他接触在画布上。[右键和笔尾擦除](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp#L27129)可以让单个接触实际执行擦除，同时保留批次原工具。R7c 应验证原笔持续擦除、后加入的接触仍可写字。R7d 需要沿用多指激光的工具继承，区分首次按键激活的设备限制与后来接触的跟随。需保留原有接触准入、手势、掌擦和橡皮参数的判定。
- [画笔选择](../../../../Inkeys/IdtState.cpp#L2773)单独记忆激光开关与普通笔型。[样式约定](../../../spec/native-desktop/draw3-integration.md#L390)中激光笔有独立的颜色、粗细。需要验证从图形和橡皮临时使用两类笔时，接触锁定的是目标笔的样式，松键不会改写主栏的笔型记忆。
- [激光落笔检查](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp#L27131)要求窗口已选中激光并且[绘制资源准备成功](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp#L26185)。[资源同步](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp#L28564)还会检查当前选择与尾迹阶段。临时激光需同时覆盖准入和资源保留，验证松键、抬笔、尾迹消退、退出批注与资源准备失败。不得产生永久墨迹、额外撤销记录或丢弃普通笔迹和已转为掌擦的接触。参见[激光资源规范](../../../spec/native-desktop/memory-resource-lifecycle.md#L24)。

## 界面与行动

- [设置控件](../../../../Inkeys/Inkeys/UI/Setting/Setting.Controls.h#L103)已有开关、下拉框和设备多选，[页签条](../../../../Inkeys/Inkeys/UI/Setting/Setting.Controls.h#L232)可切换两类绑定。[折叠块](../../../../Inkeys/Inkeys/UI/Setting/Setting.Controls.cpp#L2184)基于 ImFluent 展开器。[对话框](../../../../Inkeys/additional/imfluent/imfluent.h#L641)可用于编辑，录入期间需核对默认的 Enter、Esc 和切换页签快捷键，避免一次按下既录入又提交、取消或切页。独立键帽、设备摘要和冲突前后差异可按现有设置主题绘制。
- [页面入口](../../../../Inkeys/Inkeys/UI/Setting/Setting.Pages.cpp#L2834)按当前目的地渲染并传回修改事件，[设置提交](../../../../Inkeys/Inkeys/UI/Setting/Setting.cpp#L4977)逐项写回并更新运行期开关。多条绑定发生部分替换时，应先在草稿中计算整次修改，确认后一次发布。取消、离开录入及保存失败时需核对原绑定和实际输入归属。
- [主栏显示状态](../../../../Inkeys/Inkeys/UI/Bar/Bar.MainContent.cpp#L51)和[隐藏按钮布局](../../../../Inkeys/Inkeys/UI/Bar/Bar.MainContent.cpp#L245)分别处理禁用与隐藏。编号要核对用户实际看到的顺序。[形状目录](../../../../Inkeys/Inkeys/UI/Bar/Bar.ShapeCategoryCatalog.inc#L2)中常规分类有 14 个带预设的条目，适合验证第 9 项和第 10 项的边界。
- [插件组件注册](../../../../Inkeys/Inkeys/Plugin/Plugin.Runtime.cpp#L1292)与[点击交付](../../../../Inkeys/Inkeys/Plugin/Plugin.Runtime.cpp#L1179)是两个阶段。[主栏点击入口](../../../../Inkeys/Inkeys/UI/Bar/Bar.Button.cpp#L309)传入组件 ID 和运行环境。[插件目录的点击处理](../../../../Inkeys/Inkeys/Plugin/Plugin.BarCatalog.cpp#L325)按 ID 查找注册项，拒绝不存在或禁用的组件，不检查主栏或「更多」布局。该检查只覆盖插件目录。
- [内置组件注册](../../../../Inkeys/Inkeys/UI/Bar/Bar.Button.cpp#L1120)为组件设置[执行回调](../../../../Inkeys/Inkeys/UI/Bar/Bar.Button.cpp#L1156)。Escape、Alt+F4 和锁屏直接执行，其他分支经过当前主栏的组件队列。快捷键需遵守相同的执行条件和调度方式。[主栏注册表](../../../../Inkeys/Inkeys/UI/Bar/Bar.Button.cpp#L1083)还登记了分隔线和「更多」边界，不能直接将整张表当作可执行行动列表。

本文依据源码和现有测试内容整理，没有执行实机或系统版本验证。

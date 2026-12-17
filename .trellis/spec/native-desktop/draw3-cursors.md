# Draw3 产品光标合同

当前规则：2026-11-04 按设备（鼠标/触摸/屏幕笔/数位板）独立选择光标，五种统一样式（鼠标/画笔/画笔（高亮）/小圆点/小圆点（高亮），触摸另有无光标）与专页；“笔设备高亮模式”已取消，高亮由样式本身决定。2026-10-19 的固定边缘规则与首次三场景独立高亮属于历史。

## 1. Scope / Trigger

修改设置页“绘制→光标”、Mouse/Pen 类型、按输入来源固定边缘、鼠标荧光笔预览或触摸系统光标显隐时适用。补充 [input-and-ink.md](input-and-ink.md) 的 Touch 归属/过滤/诊断合同，不改变橡皮响应、墨迹几何或历史层。

## 2. Signatures

- `Draw3.CursorSettings.h`：`CursorStyle { None=0, Arrow=1, Pen=2, HighlightPen=3, Dot=4, HighlightDot=5 }`（界面名：无光标/鼠标/画笔/画笔（高亮）/小圆点/小圆点（高亮））、`CursorDevice { Mouse, Touch, ScreenPen, Tablet }`、`CursorSettings{mouse,touch,screenPen,tablet,injectedMouseAsTablet,dotHideOnContact,penOpacity,highlightPenFillOpacity,dotOpacity,highlightDotFillOpacity}`（默认 Arrow/None/Dot/HighlightDot/false/ScreenPen/50/50/25/50）、`IsCursorStyleValueValid/RestoreCursorStyle/RestoreDeviceCursorStyle/LegacyCursorStyle`、`CursorStyleToItemIndex/FromItemIndex/ItemCount`（设置页下拉索引，触摸含“无光标”首项）、`DefaultCursorOpacityPercent/NormalizeCursorOpacityPercent/CursorOpacityPercent`、`PackCursorSettings/UnpackCursorSettings`（`uint64_t`：低位 mouse3|touch3|screenPen3|tablet3|injected1|valid1|dotHide2 不变，有效位仍为 bit13，四种百分比从 bit16 起各占 7 位，bit44 为 `unthrottledMouseMoveWhileDrawing`）与 `kCursor*Dip` 共用常量（渲染与设置页预览共用，避免漂移）。“小圆点”即随笔宽的圆形预览（旧“圆形”）；“鼠标”对鼠标是真实系统光标，对其它设备是 Draw3 自绘的同形状箭头。
- `DotCursorHideMode{Off=0,ScreenPen=1,Tablet=2,Both=3}`、`RestoreDotCursorHideMode(int)`、`ShouldHideDotCursorOnContact(CursorDevice,CursorStyle,DotCursorHideMode)`：只对两种 Dot 样式与命中的笔设备返回隐藏；非法整数还原为 ScreenPen。
- `Bridge::ProductState::cursorSettings` 是纯值快照；`Bridge::ResolveMouseCursorStyleForTool(Tool,CursorStyle)` 给出当前工具的有效鼠标样式（软/硬笔取所选，荧光笔固定为应用预览，其余回 Arrow），`Bridge::ResolveCursorSettingsForTool(Tool,CursorSettings)` 按值生成有效快照且只改 mouse；原始选择不得被该临时结果覆盖。
- `DrawingController::SetCursorSettings(const CursorSettings&) noexcept` 只由 Host owner 消费；`ResolvePrimaryDrawingCursorVisual(..., const CursorSettings* productSettings=nullptr, bool penIconAllowed=false, float dpiScale=1.0f)` 在显式接入后应用产品规则（`penIconAllowed` 仅对软/硬笔为真，同时门控设备样式）；`MakeTouchPenDrawingCursorVisual(x,y,appearance,CursorStyle,dpi)` 生成逐接触触摸光标。
- `ShouldHideSystemDrawingCursor(..., bool mouseSampleIsTablet=false, bool canvasPanMode=false)`：白板移动模式的Pen/Mouse及驱动注入数位板交还默认系统光标；Touch和无真实鼠标接管的活动Touch Pan仍隐藏，默认false保留普通绘制策略。Window实际应用与诊断必须传同一`CanvasPanMode()`。
- `FilterMouseCursorMessage(const MouseCursorMessageFilterInput&) noexcept`的输入携带当前持久`pointerAuthority`（默认Unknown）；Window RTS光标分支从既有`cursorOwner_`读取，不新增计时/归属状态。
- `DrawingCursorShape::{PenIcon,Arrow}`、`DrawingCursorAppearance::{outlineOpacity,centerOffsetX,centerOffsetY}` 保留既有shader/dirty合同；GPU type 21=笔形、22=自绘箭头（共用 type 4–6 的 quad/覆盖率路径，12×19 DIP 参考盒、射线奇偶内外判断）。`WindowController::RequestDrawingCursorRender() noexcept` 只发合并请求和wake，不操作HWND/GPU；`RequestDrawingCursorRenderPaced() noexcept` 置位同一合并标志但只发节拍唤醒（见文末“绘制时光标跟随画布帧率”）。

## 3. Contracts

### 配置与线程

唯一持久化位置 `Inkeys/Config/main.json` 的 `Drawing.Cursor`，均为 `NoUpload`：

| 字段 | 合法值 | 默认 |
| --- | --- | --- |
| `Mouse` / `ScreenPen` / `Tablet` | `1` 鼠标、`2` 画笔、`3` 画笔（高亮）、`4` 小圆点、`5` 小圆点（高亮） | `-1`（未设置：回落旧配置或设备默认） |
| `Touch` | 同上，另含 `0` 无光标 | `-1` |
| `InjectedMouseAsTablet`（bool） | 把驱动注入的鼠标当作数位板 | `false` |
| `DotHideOnContact`（int） | `0` 关闭、`1` 仅屏幕笔、`2` 仅数位板、`3` 屏幕笔和数位板 | `1` |
| `PenOpacity` / `HighlightPenFillOpacity` / `HighlightDotFillOpacity`（int 百分比） | `25..100` | `50` |
| `DotOpacity`（int 百分比） | `25..100` | `25` |
| `MouseStyle` / `PenStyle`（旧版，只读） | `0/1`，非法恢复 `0` | `0` |

`DotHideOnContact` 只接受能表示为 int 的 JSON int/uint 且范围 0..3；bool、浮点、超宽、越界及其它类型回默认 1。四个透明度字段同样先验整数类型和宽度，非法输入恢复各自默认值。配置→State 归一→Bridge 全值快照→Controller 单原子发布，只有模式或任一透明度变化也必须产生新 revision 和光标重绘。

设备键先验 JSON 整数类型与宽度；非整数、超宽、越界以及不属于该设备的值（非触摸的 `0`）一律读成 `-1`，不窄化。未设置的设备回落：鼠标旧 `MouseStyle=1`→画笔（高亮），否则鼠标；屏幕笔旧 `PenStyle=1`→画笔，否则小圆点；数位板旧 `PenStyle=1`→画笔（高亮），否则小圆点（高亮）；触摸→无光标。用户在专页改动某设备才写该设备键，旧键保留不写。`MouseHighlightEdge`、`ScreenPenHighlightEdge`、`DigitizerHighlightEdge` 以及已取消的 `PenHighlightMode` 不读/不输出；下一次写盘显式清理三个旧边缘键，即使 AutoClean=false，其它未知键依旧保留。

设置页“绘制→光标”只有一个入口，进入 `DrawingSubpage::Cursor` 专页（`RenderCursorPage`）：四个设备行各带内联预览。鼠标、屏幕笔、数位板的下拉依次为 鼠标/画笔/画笔（高亮）/小圆点/小圆点（高亮），触摸前面多一个“无光标”；另有“识别驱动注入的数位板”开关（无 `GetCurrentInputMessageSource` 的系统上置灰）。下拉索引与样式经 `CursorStyleToItemIndex/FromItemIndex` 转换。蓝色信息条紧接数位板识别开关；随后“透明度”分组按 Pen/HighlightPen/Dot/HighlightDot 提供四条 25%–100%、1% 步进的滑块与无文字重置按钮，普通样式控制整体 alpha，高亮只控制填充。拖动即时同步，松手、重置或离页保存。页底“精细控制”包含“小圆点光标落笔后自动隐藏”，四项顺序与 `DotCursorHideMode` 相同，默认仅屏幕笔。来源 API 缺失只禁用识别开关，不禁用透明度或精细控制。渲染作用域继续配置→deferred `SyncDraw3State()`→同一FIFO的冻结 `QueueConfigWrite()`，不得在 ImGui 锁内访问Controller/HWND。Product merge 必须完整复制 `cursorSettings`。

### 工具、来源与外观

| 入口 | 样式选择作用域 | 外描边规则 |
| --- | --- | --- |
| Mouse Pen/HardPen | 鼠标行：鼠标=真实系统光标（不自绘），其余为应用光标 | 画笔/小圆点普通边；带（高亮）者固定高亮边 |
| Pen Pen/HardPen | 屏幕笔行或数位板行（Unknown/Conflict 与开关开启的注入鼠标归数位板行）；“鼠标”样式自绘白底黑边箭头 | 同上，由样式决定，不再有全局高亮模式 |
| Touch Pen/HardPen | 触摸行，仅 contact 期间逐接触各一个；无光标不生成 visual | 同上 |
| Mouse/Pen/Touch Highlighter | 不受任何设备样式影响，保留矩形粗细预览；触摸荧光笔无光标 | 沿用旧规则：非屏幕笔高亮，屏幕笔不高亮 |
| Mouse Shape | 始终系统光标 | 不新增主光标 |
| Pen Shape | 保持原圆形，不应用设备样式 | 沿用旧规则：非屏幕笔高亮 |
| Eraser/Laser | 既有专用策略，不应用设备样式 | 专用alpha和生命周期保持 |

- 产品不再统一隐藏笔接触光标：先按来源解析设备行/样式，只有软/硬笔 Dot/HighlightDot 且 `dotHideOnContact` 命中时在 contact 隐藏。两种 Dot 的 hover 仍显示；Arrow/Pen/HighlightPen 与专用 Highlighter/Shape 的笔接触光标继续显示。真实 Mouse/Touch 不参加该模式；Unknown/Conflict 与 opt-in 注入鼠标按 Tablet；选中或倒转橡皮优先于隐藏条件。
- Host只传原始设置；Controller按实际 EffectiveDrawingCursorTool 进行生产工具投影，只改 mouse（见签名）。Window系统箭头和resolver使用同一有效策略（`mouse==Arrow` 才使用系统箭头）。活动contact锁存原工具时不能按新选择state.tool覆盖投影；抬起后重新投影，原始偏好始终保留。
- Unknown/Conflict Pen 使用数位板行，不改输入身份或橡皮模型。笔刚进入时 Pointer 路径发布的样本无来源，`WindowController::PublishPenCursorSample` 沿用最近一次已知来源（`lastKnownPenSource_`），避免错误设备行的瞬时闪现；换设备时由随后到达的 RTS 样本纠正。
- 数位板驱动（如 GAOMON M6 的 Windows Ink 虚拟 HID 设备）常被系统同时以 `POINTER_DEVICE_TYPE_INTEGRATED_PEN` 与 `THWC_Integrated` 报告为屏幕笔，但其 `POINTER_DEVICE_INFO.monitor` 为空；真实屏幕笔（Surface 内置笔）monitor 恒有效。`ClassifySource` 在指针设备已匹配、两路 Integrated 证据一致、已读到映射矩形且 monitor 为空时归为 `ExternalPen`；矩形读取失败、能力位与指针类型冲突或多重匹配仍按原规则（Unknown/Conflict）。依据为单机 Surface Laptop + GAOMON M6 的 2026-11-03 日志（见 11-03-tablet-recognition-investigation/research），其它数位板需设备验收。
- 小圆点即现有随笔宽的圆形预览（热点为圆心、沿用 Pen/HardPen 的 CursorAppearance），不新增 GPU type。普通 Pen/Dot 的灰边与填充统一使用各自整体百分比；HighlightPen/HighlightDot 只把百分比应用于填充，1 物理像素纯黑外圈与内侧白色环均不透明。黑边向内占用原轮廓，不扩大外框或移动热点；HighlightPen 白环保持 1.25 DIP，HighlightDot 白环为 `clamp(实际直径/8,1px,1.25 DIP×scale)`。触摸光标由 `MakeTouchPenDrawingCursorVisual` 按各 Touch runtime 的最新位置生成并消费同一 CursorSettings（缩放取该 runtime 的 visualStyle），Up/Cancel 随 runtime 消失，不改变系统触摸箭头始终隐藏与 Touch owner 合同。「鼠标」样式的自绘箭头使用 Windows 当前 `IDC_ARROW` 位图和 `GetIconInfo` 热点。按目标 DPI 的系统光标离散尺寸及辅助功能 `CursorBaseSize` 选择尺寸，上传预乘 BGRA 纹理并按物理像素原尺寸绘制。设置页用示意图。
- 非 Windows Ink 数位板以 `device=IMDT_MOUSE`、`origin=IMO_INJECTED` 的 WM_MOUSE* 到达（真鼠标为 `IMO_HARDWARE`）。仅当 `InjectedMouseAsTablet` 开启且来源 API 可用时，Window 把该样本标记 `SourceKind::ExternalPen`；resolver 据此走数位板行，`ShouldHideSystemDrawingCursor(…, mouseSampleIsTablet)` 隐藏系统箭头。默认关闭，因为远程桌面、AutoHotkey 等注入软件会被误判；Win7 无 API 时开关无效。
- PenIcon 仍24 DIP，左上尖端为输入热点、笔尾向右下；仅笔侧/笔尾四个非尖端角做内切圆角，目标半径3 DIP并等比缩放，切线长度各不超过相邻短边2/5以保留间隔；不能整体圆化而钝化笔头。偏移仅影响瞬态中心/quad/dirty，不移动 sample、不外扩外框，复用GPU type21。
- Highlighter矩形复用当前 `CanvasDiameterForTool` 和同一长宽比，填充有效alpha仍0.35；显式不透明高亮（outlineOpacity=1、GPU编码uv.x=2）时左右边缘为原宽度一半，上下保持原宽度，外框不动。ScreenPen非高亮与legacy默认编码0保持原公式，小尺寸inner coverage须非负且不超过outer；独立边缘alpha不改变工具墨迹。`outlineOpacity=-1` 保留旧整体opacity语义。
- 显式productSettings=nullptr时保留旧独立API行为，包括旧 Pen Contact 开关；产品接入后该开关不再覆盖新的小圆点策略，倒转橡皮、Laser及逐Touch保持。瞬态视觉不进入L0/L1/L2、文档或Undo。
- 穿透/选择清应用主光标，由当前命中窗口拥有系统光标；白板移动模式在自身HWND命中范围内让Pen/Mouse使用默认系统光标，不受画笔样式/接触隐藏配置影响。Touch终态保留的suppression仍解析为Touch，不能借旧Pen/Mouse归属恢复箭头。保持WindowFromPoint保护，不用全局ShowCursor计数或强制箭头覆盖其它应用。

### Pen离开后的主光标归属

- Pen Up/OutOfRange清Pen样本后仍保留Pen归属；Pen owner配空样本不能回退到旧Mouse样本。Controller的活动runtime只选择实际工具，不得代替新设备输入切换owner。
- API成功且`IMDT_UNAVAILABLE + IMO_SYSTEM`的`WM_MOUSEMOVE`在Pen归属时拒绝，不发布Mouse样本或改变owner；不限延迟、坐标和按键位。System样式原本不自绘，不能由默认光标正常推断Drawing不会错误回弹。
- 真实Mouse/TouchPad消息、显式按键Down和新Pen输入继续即时接管；API缺失/失败、未知来源及应用注入保留既有回退，独立Win32Mouse producer不套用该RTS光标过滤。

### Touch 与 Win7

- 主 Drawpad 的系统触摸反馈始终禁用，无 UI 开关、无持久化布尔值，不迁移/恢复 `HideTouchPointerBeta`。`TABLET_DISABLE_TOUCHUIFORCEOFF` 加入现有 Vista+ 固定策略，首次输入前的窗口属性和 `WM_TABLET_QUERYSYSTEMGESTURESTATUS` 使用同一标志。
- Touch 最后一指 Up/Cancel 及重复 Pen 清除都重新请求 UI owner 刷新系统光标；Touch suppression 保持到新的真实 Pen/Mouse 接管，不因终态恢复旧 Hover。
- 保留 `WindowFromPoint` 归属保护和既有来源过滤；Win7 无输入来源 API 不能成为拒绝一切未知 Mouse 的理由。不得以固定延时/全局 hook 替代来源判定。
- 关闭诊断时不采集/格式化系统光标信息。开启时记录 `GetCursorInfo` 实际 flags/handle 与策略决策，采样有界；不能把 SetCursor 调用或 headless 通过当成 Win7 桌面视觉验收。
- 新光标 shader 的正式 HLSL 与 Win7 完整 guarded PS 必须同步。保留已有 OS/driver 选择；FXC 编译成功不证明实际 Win7 WARP 已渲染。
- 新增 PenIcon（`21`）与箭头（`22`）GPU type 后，guarded DefaultInk 正向门必须使用 `type == 0 || type == 3 || type < 0 || type > 22`，排除新已知提前返回类型；`Draw3.Win7GuardedShader.h` 须用同步后的生成器（`.trellis/tasks/archive/2026-10/10-18-draw3-cursor-policy/research/Generate-Win7-GuardedShader.ps1`）重新生成。仅凭前部 return 不能证明 Win7 WARP 的尾部导数/控制流不影响该光标；生成器门限须随类型边界同步，未知 `>22`/`<0` 的旧输出继续保留。


## 4. Validation & Error Matrix

| 条件 | 行为 |
| --- | --- |
| 缺失类型/非法整数/超宽整数/bool/float/string/null | 对应恢复0；不把非法输入窄化/强转成笔形 |
| 仅改Mouse或Pen类型 | 只改变对应入口，旧快照不回写；静止时请求光标重绘 |
| MouseStyle=System，工具Highlighter | 仍矩形预览且隐藏系统箭头；填充0.35 |
| MouseStyle=Drawing，工具任一Shape | 仍系统默认；不产生Circle/PenIcon主光标 |
| PenStyle=PenIcon，工具Highlighter/Shape | 保留原矩形/圆形，不误用笔形 |
| 高亮矩形 / ScreenPen非高亮矩形 | 前者仅左右减半、上下不变；后者原公式保持；inner≤outer |
| PenIcon圆角 | 四个非尖端内切，尖端和外框不动，极小/非等宽高无非有限值或切点越界 |
| 旧高亮键任意值 | 读取忽略；写盘删除三键，不影响其它未知键 |
| Controller首次收到与默认相同偏好 | 仍同步Window策略；不能因等值早退漏接入 |
| Unknown/Conflict | 固定高亮；不伪造ScreenPen/ExternalPen身份 |
| Touch终态/重复Pen离开 | 仍请求隐藏刷新，不恢复旧hover；来源过滤保持 |
| Pen归属、样本清空、迟到/重复系统Move | 两MouseStyle均无主视觉；不复活旧Mouse mailbox |
| 真实Mouse/TouchPad移动或按键Down | 即时接管，Drawing恢复PenIcon，System沿既有系统策略 |
| 来源API缺失/失败或其它未知来源 | 不冒充已确认系统注入；保留Win7及既有回退 |
| 白板移动Pen/Mouse/注入数位板 | 默认系统光标；切回绘制保留原设备样式 |
| 白板移动Touch Up后的suppression | 继续隐藏，真实Pen/Mouse重新接管后恢复系统光标 |
| Win7尚未实测 | 待硬件验收，不宣布零闪现/双光标消失 |
| 触摸 TouchStyle=None | 不生成 visual；荧光笔/激光触摸行为不变 |
| 屏幕笔/数位板样式变化 | 只影响对应设备行；鼠标、触摸、荧光笔/图形不变 |
| 旧配置仅有 MouseStyle/PenStyle | 按“未设置回落”规则映射，其余设备取各自默认 |
| 注入鼠标开关关闭/真鼠标（HARDWARE） | 按普通鼠标，不走数位板行 |
| 四态小圆点接触隐藏 | Off均显示；ScreenPen/Tablet只隐藏对应笔设备的两种Dot；Both均隐藏；悬停仍显示 |
| 非Dot笔光标与专用工具 | 接触时仍显示，不被旧统一contact开关压制；倒转橡皮不进入Dot隐藏 |

## 5. Good / Base / Bad Cases

- Good：Mouse默认系统但Highlighter仍预览；选择Mouse笔形不改变Shape；Pen选择笔形后按实际来源固定边缘，重启保留两份类型。
- Base：没有配置时Mouse软/硬笔系统、Pen软/硬笔圆形；ScreenPen不高亮，其余高亮；没有边缘UI选项。
- Bad：让MouseStyle关闭荧光笔预览；把PenStyle套到荧光笔矩形；仍从旧bool读取边缘；只删UI而保存旧开关；把Unknown改成别的设备。把四边统一减半或把笔尖一起圆化同样违反外观合同。

## 6. Tests Required

- Arrow细边：共享helper的0.5/1/1.5/2/2.75/4倍率值、Touch路径与Controller独立预期；192DPI生产/guarded真实staging像素在竖直左边中段必须是1列不透明黑边后紧邻不透明白填充，旧2px实现须不满足；外框仍25×39、热点不变。不能只断言outlineWidth参数或通过缩小整个箭头制造细边。

- 新模式：Config 四态默认/ReadMini/ReadAll/冻结副本/NoUpload与非法类型；Bridge仅模式变化、6000合法组合打包；resolver四态×五样式×六来源的hover/contact、专用工具和橡皮优先。设置页真实Combo键盘选取四项，各仅一次事件，不改其它偏好；20语言×1/1.5/1.875 DPI×340/780 DIP布局与蓝色信息条在精细控制上方。
- 真实Config：四个设备键默认 -1、全部合法值与非法值（bool/float/字符串/超宽/越界/非触摸的 0）读成 -1、注入开关默认 false、往返/ReadMini/冻结副本、旧 `MouseStyle/PenStyle` 校验、旧高亮键忽略/保存清理、未知键保留与NoUpload。四个透明度另覆盖 25/50/100 边界、非法类型/超宽/越界、独立默认、重启和冻结副本。
- Bridge：只改任一设备样式或透明度仍发布新revision、旧快照不变；调用生产工具helper覆盖 mouse 样式×全部Tool，不复制映射；`Pack/UnpackCursorSettings` 覆盖全部旧合法组合和四个高位百分比，非法百分比恢复样式默认；`RestoreDeviceCursorStyle` 的旧配置回落。
- Resolver：五种样式 × 屏幕笔/数位板/Unknown/Conflict/注入鼠标（形状、尺寸、描边）、画笔热点/边界/DPI、鼠标行（鼠标不自绘、其余可见）、荧光笔与图形不受任何设备样式影响、Touch 工厂（None 无 visual、逐接触样式、NaN 拒绝）、Contact/Eraser/Laser回归；`ShouldHideSystemDrawingCursor` 的 `mouseSampleIsTablet`。普通灰边/填充同 alpha，高亮仅填充受控，黑/白边不透明；HighlightDot 覆盖 1px 下限、直径/8 增长和 DPI 上限。设置页以真实滑块/重置和 DrawList 验证四项独立编辑、预览透明度、深浅主题与横向布局。
- 完整 `InkeysRepo.sln Debug|<当前设备原生架构>`、`InkeysHeadlessTests.exe --no-window`、i18n sync/check、编码/BOM/EOL与diff --check；GUI需用户明确授权。既有无窗口 `Inkeys.exe --draw3-pen-width-test` 覆盖真实未附着 Window 的活动工具锁存、选择切换与释放后原始偏好恢复，不以纯 helper 断言替代该接线验证。`--draw3-renderer-pixel-test` 对正式与完整 guarded PS 的三层高亮圆点分别读回外黑边、白环和半透明填充像素。
- Pen→Mouse回归须使用生产filter、mailbox和visual resolver，参数化 Arrow/HighlightPen，覆盖旧Mouse→Pen Hover/Contact→清样本→约1秒/长间隔/重复系统Move仍隐藏，再覆盖真实Mouse/TouchPad/Down、新Pen恢复与API失败/Win7回退；固定tick只是测试输入，不是产品计时器。
- DPI 尺寸先区分理论appearance与实际可见像素。现有 `--draw3-pen-width-test` 使用未附着Window连续96/144/192/264 DPI验证生产上下文→resolver一次换算；无HWND `--draw3-renderer-upload-test` 读回正式/完整guarded PS的Arrow bbox与热点。不得用仅创建相同理论参数的断言证明桌面大小已修复，也不得无证据重复乘DPI。原生cursor测量须区分透明bitmap尺寸和非透明bbox，LR_SHARED相同句柄不能冒充多DPI样本。 真实运行取证复用已有 Cursor 诊断 Enabled 与 frame变化/100ms门禁：短 `frame-scale` 行记录 cursorDpi/cursorScale/contextRevision/displayDpi/viewport，紧随原 frame/visual 日志；关闭时不新增API、锁、循环或采样，不为加字段扩大通用320字节buffer。
- 修改光标shader数学时必须同步正式PS与完整Win7 guarded数组，并核对签名、原/还原DefaultInk尾部与正向guard；Win7实际可见行为不能沿用旧二进制或逻辑通过结论。
- 最终PE资源须逐字节等于项目实际生成的当前CSO；显式/O3参考与项目默认编译选项不同时不能强制同SHA。须区分身份，另核实际产品PS的签名/分支，不能仅靠参考ASM推断工程资源行为。

## 7. Wrong vs Correct

```cpp
// Wrong：把鼠标类型直接当作所有工具的系统光标策略。
window.SetMouseUsesSystemCursor(settings.mouseStyle == MouseCursorStyle::System);
// Correct：先按实际工具解析，荧光笔独立预览、形状固定系统。
auto effective = settings;
effective.mouseStyle = Bridge::ResolveMouseCursorStyleForTool(actualTool, settings.mouseStyle);
// 外描边由高亮模式 + 实际设备行决定（IsCursorEdgeHighlighted），不从配置恢复三份bool；预览与渲染共用该函数。
```

```cpp
// Wrong：产品仍先用旧统一开关隐藏笔，再去解析设备与样式。
if (pen && sample.inContact && !contactEnabled) return {};
// Correct：设备/样式来自既有来源分类；仅软硬笔的小圆点命中模式才隐藏。
if (sample.inContact && penIconAllowed &&
    ShouldHideDotCursorOnContact(device, style, settings.dotHideOnContact)) return {};
```

## Scenario: 橡皮缓存精灵（阶段 B，2026-11-07）

### 1. Scope / Trigger

主/逐 Touch 橡皮（含笔速、手掌）使用整枚精灵；阶段 C 配置、设置页与主栏预览另行接入。

### 2. Signatures

`Draw3.EraserCursor.h` 提供 `EraserCursorAppearance{shape,pattern,theme}`、`RasterizeEraserCursor(appearance,shortSidePx,cornerRadiusPx)`、`ResolveEraserCursorRecipe(...)`。Controller owner 调用 `SetEraserCursorAppearance(...)`；Renderer 提供 `InvalidateEraserCursorCache()`。GPU type 24，PS 使用 t15/s1，早返回预乘采样色乘 opacity。

### 3. Contracts

默认 Circle/Grips/Light；形状读取活动笔划 Down 锁存值，纹样/明暗即时共用。全帧共用当前基准尺寸/DPI，避免不同 contact 交替重烘焙。短边档为 32..1024 的 2 次幂，绘制短边超过当前档 1.25 倍才升档；圆角为 `min(6*dpi*baked/base,baked/2)`。CPU 生成预乘 BGRA8 及完整盒式 mip，含每边 2px 透明 padding；纹样阈值以传入栅格器的烘焙短边判定，动态尺寸只缩放整枚精灵。每外观保存独立配方与 Draw3 IMMUTABLE 纹理，不跨设备共享，不用 GenerateMips，不在 RTS 工作。

### 4. Validation & Error Matrix

移动/档内缩放复用；基准/DPI/外观变化或设备重建使相应配方失效。上传失败保留失败配方，等配方/设备变化重试，避免逐帧分配。Sprite dirty padding 为 `max(2.5,2*drawShort/1024)`，包含升档阈值和最大档外缩放。

### 5. Good/Base/Bad Cases

Good：活动与 Hover 形状不同仍各自复用纹理；Base：默认浅色抓手；Bad：按移动位置重烘焙、复用图层 point sampler、将精灵加入文档历史。

### 6. Tests Required

Headless 检查尺寸/mip/预乘/边缘与配色/纹样阈值/圆角与配方；既有 `RunRendererUploadValidation` 检查真实纹理 identity、升档与失效；生产 Palm probe 检查形状尺寸、Touch opacity 与 dirty。修改着色器后正式 CSO 与完整 Win7 guarded PS 须构建后用 `Generate-Win7-GuardedShader.ps1` 同步，保留唯一 AA 锚点与最终 return，不能将旧字节码视为验证。

### 7. Wrong vs Correct

Wrong：RTS 回调栅格化，或 `Sample * opacity` 后再次乘 alpha。Correct：绘制 owner 按配方烘焙一次，PS 输出 `samplePremultiplied * opacity`，Retain 为 `1-alpha`。

### 8. 阶段 C：配置、光标页与主栏预览（2026-11-07）

- 配置：`Drawing.Eraser.Shape`（Circle/Rectangle/Square）、`Drawing.Eraser.CursorPattern`（Grips/Inkeys/Sparkle）、`Drawing.Eraser.CursorTheme`（Light/Dark），均 `NoUpload`、`IdtAtomic<int>`、默认 0，非法类型/超宽整数/越界回落默认；橡皮光标明暗与应用主题无关。沿普通橡皮偏好路径到 Draw3 owner，再调用 `SetEraserCursorAppearance`；新笔划 Down 锁存形状。
- 设置“绘制 → 光标”页独立分类“橡皮光标”（位于“按设备设置”与“数位板识别”之间）只放“橡皮形状”入口；“绘制 → 交互与手势”的橡皮擦分类在笔速/手掌橡皮之后也有同一入口。两者进入 `DrawingSubpage::EraserShape` 专页（`RenderEraserShapePage`，返回时回到进入前的子页），其中“外观”卡：标题行明暗下拉；内联 `InlinePreviewSelector`（72 DIP 方块、8 DIP 圆角/间距、组间分割线、选中项 2 DIP 强调色环外扩 3 DIP、圆角 10 DIP、窄宽自动换行、标签按宽度换行），左三形状 | 右三纹样，无下拉。预览与主栏位图都只能调用 `RasterizeEraserCursor`，不得另写公式；按外观/尺寸/DPI/设备缓存。
- 主栏橡皮属性：尺寸预览、命中、选中环、焦点按形状半宽高与 6 DIP 圆角。
- 配色：所有纹样（抓手、星光、Inkeys 图标的屏幕与橡皮）统一用描边灰（浅色 207 / 深色 110），填充浅 255 / 深 40；不再使用独立纹样色或半透明屏幕色。
- 手掌橡皮：`Drawing.PalmEraser.Shape`（`IdtAtomic<int>`，-1 跟随默认 / 0..2 形状，非法回落 -1）→ `PalmEraser::Settings::shape`；`PromotePalmRuntime` 用 `PalmEraser::ResolveShape` 覆盖笔划形状（跟随时保留 Down 锁存），光标随笔划形状。手掌页：“适用工具”在“精细控制”内、“边擦边写”上方；末尾“橡皮光标”分类为 i 信息块（明暗/纹样跟随光标页）+ 形状卡（跟随默认 + 三形状预览，跟随项预览默认形状）。屏蔽范围随生效形状（圆形 r+max(0.15r,4px)，矩形/正方形各轴外扩 max(0.15h,4px)），手掌大小自定义见 palm-eraser.md。
- `Draw3.EraserCursor.h` 会被包含 `<windows.h>` 的 UI 代码引用：其中一律写 `(std::min)(...)` / `(std::max)(...)`，否则 `min/max` 宏导致 C2589。
- 测试：`--config-boundary-test`；`InkeysHeadlessTests --no-window --setting-eraser-only`（含橡皮形状专页卡片 20 语/缩放/浅深/窄宽）；`--draw3-renderer-upload-test`；全量 `--no-window`。

## Scenario: 绘制时光标跟随画布帧率（2026-11-17）

### 1. Scope / Trigger

修改鼠标/笔光标样本发布后的唤醒条件、帧尾等待分支、拒收接触的光标显示或 `UnthrottledMouseMoveWhileDrawing` 选项时适用。来源任务 `11-17-cursor-frame-pacing`（提交 `696cc4f1`，用户 2026-11-18 实机 30 FPS 重启后验证：按住鼠标书写每秒约 20–30 帧，选项开关按预期）。唤醒与观察通道的输入层合同见 `input-and-ink.md`“节拍唤醒与被观察的拒收接触”。

### 2. Signatures

- `WindowController::RequestDrawingCursorRenderPaced() noexcept`：置位同一 `drawingCursorRenderRequested` 合并标志 + `ContactInputCoordinator::PublishPacedWake()`。
- `WindowController::SetUnthrottledMouseMoveWhileDrawing(bool) noexcept`，成员 `std::atomic<bool> unthrottledMouseMoveWhileDrawing_`（窗口线程读）。
- `CursorSettings::unthrottledMouseMoveWhileDrawing`（bit44，默认 false）；`DrawingController::SetCursorSettings` 转发到窗口。
- `MouseInputState::CursorHeld() = Active() || (admissionHeldButtons_ & physicalButtons_) != 0`：兼容鼠标在准入拒收后仍按住视为光标接触；选择隔离不计入。
- Controller 内部：`registerRejectedTouchCursor` / `refreshRejectedTouchCursors` / `cursorContactPacingActive`，登记表 `rejectedTouchCursors{handle,tool,visualStyle,position,workspace}`。

### 3. Contracts

- **唤醒分级**：`stateChanged`（valid/inContact 变化）与悬停（未按下且非移动模式）仍用打断式 `RequestDrawingCursorRender`；**按下且非移动模式的纯位置变化**改用 `RequestDrawingCursorRenderPaced`。鼠标在选项开启时恢复打断式；笔不受选项影响。移动模式行为不变（见 `canvas-pan.md`）。
- **帧尾节流分支**：位于物理接触、漫游/动画分支之后，`!active.empty()` 之前，条件 `active.empty() && cursorContactPacingActive()`，动作 `WaitForFrameDeadline(1000/target_fps − workMs)`。节拍唤醒不打断该等待，所以每个帧间隔最多出一帧光标；光标不动时回到空闲等待，不空转出帧。必须要求“无物理接触笔画”，否则会绕过橡皮 F3 idle 交接。
- `cursorContactPacingActive`：选择模式或移动模式为 false；拒收触摸登记表非空为 true；否则鼠标信箱 `valid && inContact`，或笔信箱 `valid && inContact && !suppressed && !TouchPanActive && !suppressPenUntilRelease`（沿用现有抑制，不扩大）。
- **拒收后的光标**：准入阻塞（`!ContactAdmitted`）与关闭多指（`RejectIndependentTouch`）丢弃的 Pen/HardPen/Eraser 触摸登记观察，按帧率跟随、不出墨；橡皮用基础固定直径，笔仅在 `cursorSettings.touch != None` 时显示。手掌邻近拒收、平移抑制、选择模式、兼容消息抑制不登记。手掌拒收的笔/鼠标光标靠信箱照常跟随（D3），不记录拒收原因。
- **登记表退休**：进入选择模式全部清空；工作区变化的条目丢弃；`TryReadObservedContact` 为 Ended 时移除，Retry 保留本帧旧位置。登记表变化本身算一次光标渲染请求。
- **选项**：默认关；设置页改动调用 `SyncDraw3State()`，经 `PumpBridgeState`→`SetCursorSettings`→窗口原子量即时生效，不需重启。关闭时鼠标笔迹采样率随之降为预设帧率（用户已接受）。
- 热路径不新增日志、锁或分配；画布帧率仍只在启动时选定（改档必须重启后再验证）。

### 4. Validation & Error Matrix

| 条件 | 必需结果 |
|---|---|
| 30 FPS，按住鼠标快速书写，选项关 | 出帧约 30/s，笔迹连续 |
| 同上，选项开 | 恢复逐移动刷新，帧率明显升高；关掉即回落 |
| 鼠标悬停移动 | 打断式，光标即时跟随（不变） |
| 落笔/抬笔、valid 变化 | 仍打断帧尾等待 |
| 准入阻塞或关闭多指时的触摸 | 光标按帧率跟随，无墨迹；抬起后消失 |
| 拒收期间进入选择模式/切换工作区 | 拒收光标立即消失 |
| 按住不动 | 不持续出帧 |

### 5. Good / Base / Bad Cases

- Good：书写中光标位置变化只置标志 + 节拍唤醒，由已有活动帧按帧率读取。
- Base：悬停、移动模式、状态变化的唤醒与改动前一致。
- Bad：按下期间逐移动打断 `WaitForFrameDeadline`（冲到数百帧）；节流分支不检查 `active.empty()`；拒收触摸重新创建运行时笔画来显示光标。

### 6. Tests Required

- `RunCanvasPanProductionProbe`（`--draw3-control-fence-test`）：按下的 Pen/Mouse 位置变化发节拍唤醒、不递增帧唤醒代次；1000 次移动合并为 1 个控制标记；选项开启恢复打断式；悬停仍打断。
- `draw3_mouse_input_tests.cpp` `TestAdmissionRejectedCursorHeld`；观察通道单测见 `input-and-ink.md`。
- 帧尾节流分支没有整循环测试，必须实机验证（重启后在 30/120 FPS 下书写），可用 `Scripts/Start-StressLoad.cmd` 制造 CPU/GPU 负载。

### 7. Wrong vs Correct

Wrong：`if (!CanvasPanMode() || stateChanged) RequestDrawingCursorRender();`（按下书写时每次移动都打断帧节拍）。

Correct：`stateChanged`/悬停 → `RequestDrawingCursorRender()`；按下纯移动 → 选项开（仅鼠标）则 `RequestDrawingCursorRender()`，否则 `RequestDrawingCursorRenderPaced()`；帧尾 `active.empty() && cursorContactPacingActive()` 时按帧截止等待。

## Scenario: 光标层（2026-12-02 第3步 S3d）

### 1. Scope / Trigger

修改光标、激光笔尖、画布调试标记的绘制位置、提交节奏、容量规则，或白板窗口的光标呈现策略时适用。来源任务 `12-02-step3-s3-layered-composition`（S3d）。层模型与手动合成的合同见 `draw3-integration.md`“分层合成”场景。

### 2. Signatures

- 光标层：`LayerKind::Cursor`，白板上位于控件层下方、形状编辑层上方，其他目标仍位于层树最上。系统光标由窗口独立处理。`buildDrawingCursorVisuals` 产出的每个可见光标、每个激光笔尖、每个调试标记各占一块（`LayerTile`）；`FrameOverlaySet` 仍是“本帧叠加物描述”。
- 光标块容量：橡皮精灵与随笔宽变化的圆点（`Circle`）／荧光笔矩形（`Rectangle`）用 UI3 `SurfaceCapacityPolicy::Dynamic`，按当前画出的范围计算，与精灵烘焙档（`ResolveEraserCursorBakeShortSide`）脱钩；箭头、笔图标、激光笔尖、调试标记用 `Fit`（贴合内容）。规则见 `draw3-integration.md`“分层合成”。
- 光标槽的 `Layers::LayerClock`（`Draw3.CompositionClock.h`）保存 nextDue、rateHz 与 active，按已提交帧计算下次悬停更新期限。
- `CursorPresentation QueryProductCursorPresentation(bool mouseDragging) noexcept`（`Draw3.Product.h`）：返回画布光标／系统抓手张开／系统抓手握拳／系统默认（Windows 客户区光标）／无（触摸）。线程安全，供白板窗口在光标刷新消息或 `WM_SETCURSOR` 中查询。
- 诊断（画布调试开关下）：`[Draw3Diag][eraser-bake]`、`[Draw3Diag][eraser-composite]`、光标帧诊断（帧 QPC、输入 QPC、预测模式与点数、轨迹末端与笔尖坐标）。

### 3. Contracts

- **画在层里，不画进画布**：光标、激光笔尖、调试标记不再写入画布 backbuffer。激光轨迹、粒子、清屏碎裂仍是画布内容，绘制顺序不变。叠加物不进热前像、概览、页面历史。
- **各块独立**：普通光标是固定小块，容量贴合内容；橡皮块容量按画出范围动态扩缩（突破时 1.25 倍、休眠贴合），笔速橡皮变大后再变小，停住后容量收回；精灵纹理本身仍只升档。另一触点升高共享精灵档时，块内尺寸未变也要重画。多指时每个接触一块，不求并集、不出现覆盖所有手指的大纹理。块内像素不变时只更新偏移。
- **DirectComposition**：光标移动只改子 visual 偏移并 `Commit`，不重合成画布（纯光标帧的画布合成面积为 0）。平移规划（`CollectPanOverlayBounds`）与画布脏区收敛循环都不把光标当作不可滚动内容或需要补画的叠加物：光标可见时整数平移仍带滚动矩形提交；画布脏区落在光标正下方时，画布合成区域不因光标外扩，光标块不重画。
- **Win7Dwm／ULW**：光标块经 `cleanCanvas` 手动合成；`cleanCanvas` 的分配、释放与提交规则见 `draw3-integration.md`。
- **提交节奏**：本轮会提交画布帧（整帧、增量平移、可见画布脏区）时，光标块取最新位置随该帧一起暂存并提交，不受闸门限制——接触中的光标不落后于笔迹。只有“仅上层”的提交（悬停）受光标层时钟限制：每个显示刷新周期最多一次，过早到达的样本保留到期限再取最新位置；刷新率读不到时按 60 Hz。DComp 下 `Commit` 紧随 `Present1` 成功返回、在交接用的 `DwmFlush` 之前。
- **接触中的位置（2026-12-09）**：自绘光标（主指针的圆点、笔形、荧光笔矩形、笔设备的自绘箭头，触摸软/硬笔圆点，主指针与触摸的激光点）在接触中落在本帧可见笔迹末端：有预测点取最后一个预测点，本帧无预测点取最后真实点（`buildDrawingCursorVisuals` 内 `liveCursorTip`，光标描述在本帧笔划预测之后生成）。未开启预测（橡皮恒不预测）、笔划已结束、等待断触接续、手掌观察或形状工具时沿用输入最后点（主指针为最新 pen/mouse 样本，触摸为 `lastModelSnapshot`）。送入光标层前，自绘主光标、逐接触光标和激光笔尖的最终热点都对齐到最近的整数物理像素，再计算脏区，保留输入和笔迹的亚像素精度。光标诊断的 `runtime` 行记 `tip=stroke|input(x,y)`。
- **回执不受上层影响**：仅上层的提交不推进页面就绪、选择态、内容 ready 回执；这些回执仍只由画布成功呈现驱动。桌面选择态清空本帧光标描述，上层全部隐藏。
- **呈现策略**（按已提交目标、选择模式与有效 `CursorOwner()`）：桌面／PPT 绘制态为画布光标，桌面选择态无绘制光标；白板绘制态与桌面共用 `ShouldHideSystemDrawingCursor`。真实鼠标使用「鼠标」样式时由白板窗口显示系统箭头，其它设备或工具按同一规则交给光标层；白板移动模式光标层不画，改用系统光标——鼠标为抓手（悬停张开、拖动中握拳）、笔为系统默认、触摸无光标。**控件范围例外（2026-12-09）**：主指针（Pen/Mouse）在控件登记的命中外框内（与导航拦截同一份 `SetControlNavigationHitTest` 快照，按外框不按 alpha；白板主栏/属性面板/翻页、桌面与白板的形状编辑浮条）时，不论绘制态或移动模式都显示 Windows 真实系统光标（白板窗口 `SystemDefault` 交 `DefWindowProc`，Draw3 窗口 `SetCursor(IDC_ARROW)`），光标层不画主光标；悬停按当前位置，按下时锁存起点结果到抬起（`WindowController::PointerOnControls`）。不得用光标层自绘箭头代替。RTS 的笔或触摸在没有原生输入消息的情况下接管光标来源时，已有的光标刷新消息会让窗口线程重新查询。
- **橡皮跨档预烘焙**：下一档 ≥ 256 且绘制短边超过当前档位（进入 1.0×–1.25× 区间）时，在后台线程用同一个 `RasterizeEraserCursor` 准备下一档；跨过 1.25× 的那一帧结果已就绪则直接创建纹理（当帧不做 CPU 栅格化）；匹配的任务仍在运行时等待剩余计算；单样本直接跳档时同步生成。下一档 ≤ 128 保持同步烘焙。每个渲染器最多一个准备任务；未被使用的结果闲置 5 秒或外观／DPI／基准变化时释放；渲染器析构时工作线程已退出。预烘焙结果与同步烘焙逐字节一致。

### 4. Validation & Error Matrix

| 条件 | 必需结果 |
|---|---|
| DComp，光标悬停移动 | 只有上层 `Commit`；画布合成面积 0；每刷新周期至多一次提交 |
| DComp，同一刷新周期内两个接触画布帧 | 第二次提交后光标块位置等于最新接触位置 |
| DComp，光标可见时整数平移 | 带滚动矩形提交；传入平移规划的光标类叠加物面积为 0 |
| DComp，光标正下方 1×1 画布脏区 | 画布合成面积 1；光标重画数 0；光标已提交版本不变 |
| 两个分开的触摸点 | 两块互相独立的局部纹理，容量远小于两点间距 |
| 光标块绘制失败 | 候选被拒收，已提交版本保留，下一轮重试 |
| 桌面选择态 | 光标层为空；辅助输出读回不含上层 |
| 橡皮 `40 → 40.01`（下一档 64） | 当帧同步得到 68×68 纹理（不走预烘焙） |
| 橡皮进入区间后给足时间再跨到 ≥ 256 档 | 当帧同步栅格化次数不增加，纹理为新档 |
| 橡皮直接跳档 | 当帧得到新档纹理，未命中计数 +1 |

实测依据（Release|ARM64，Snapdragon X Elite，单次 CPU 栅格化含完整 mip 链）：256 → 512 圆形约 7 ms、矩形约 12 ms；512 → 1024 圆形约 28 ms、矩形约 45–57 ms；128 档及以下不足 2 ms。

### 5. Good / Base / Bad Cases

- Good：悬停移动只提交光标块偏移；书写时光标随画布帧一起提交。
- Base：Win7Dwm／ULW 下光标与画布在一次提交里合成，外观与改动前一致。
- Bad：让光标重新参与画布脏区收敛或平移的不可滚动集合；用刷新闸门限制接触帧的光标；仅上层的提交推进页面或选择态回执；为多指光标求并集纹理。

### 6. Tests Required

- `Inkeys.exe --draw3-layers-test`：三路后端的光标像素与旧画法对照（Win7Dwm 在非 Win7 机器上 SKIP，由 ULW 覆盖）；DComp 真实绘制循环（`RunHiddenCursorLayerFrameTest`）覆盖上表中 DComp 各行；显隐释放、失败重试、交接回执。
- `Inkeys.exe --draw3-renderer-upload-test`：`ValidateEraserCursorPreparation`（预烘焙命中、跳档未命中、外观变化丢弃、析构后线程退出、各级 mip 逐字节一致）与既有跨档断言。
- `InkeysHeadlessTests.exe --no-window`：`TestCursorPresentation`（目标 × 模式 × 输入来源全组合）、`TestEraserCursorLayerCapacity`、刷新闸门用例。
- 像素对照夹具注意：主 ULW 输出带命中底层 alpha（α ≤ 127 时 +1），参照要按同一公式换算；同一图元画进块纹理与整张画布，在恰为半覆盖的像素上可能有 1 LSB 的舍入差，夹具边缘避开半像素。
- 实机（最终集成）：书写时光标与笔迹的相对时序；Release 下预烘焙命中率；激光书写抽动的数据采集（`Drawing.InkPredictionMode` 0／1／2 对照）。

### 7. Wrong vs Correct

Wrong：`stageCursor = cursor.clock.Due(now)`（接触帧也被闸门拦住，同一周期内第二个画布帧带着旧光标位置上屏）。

Correct：先确定本轮画布脏区；有画布帧则暂存最新光标并随帧提交，只有仅上层的提交才检查 `cursor.clock.Due(now)`。

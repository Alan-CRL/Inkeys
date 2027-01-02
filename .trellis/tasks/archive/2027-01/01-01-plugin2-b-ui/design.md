# 设计：插件界面读取与操控

## 1. 服务划分

| 服务 | 用途 |
| --- | --- |
| `inkeys.ui` v1 | 枚举与查询按钮、点击、长按、改主栏点位 |
| `inkeys.state` v1 | 读场景、工具、放映、主栏、外观快照；订阅六类变化 |
| `inkeys.indicator` v1 | 注册与发布状态指示器 |

父任务原来只列了 `inkeys.ui`。分成三个是因为订阅与指示器各自独立，以后能单独出新版本。

接口要点（最终签名以 `abi.h` 为准）：

- `IInkeysUi::GetElements(environment, list)`、`GetElement(environment, id, info)`、`Invoke(environment, id, action, sink)`、`PlaceBar(placement, sink)`。`action` 为点击或长按；`sink` 可为空，结果在插件工作线程上送达。
- 能当场判定的失败（ID 不存在、不支持长按、已知不可点）直接返回，不进队列。
- `IInkeysState::GetScene / GetTool / GetPresentation / GetBar / GetAppearance`、`Subscribe(categories, sink)`；`sink` 只收到变化类别的位掩码。
- `IInkeysIndicators::Register(desc)` 返回句柄；句柄有 `Show(text, color)`、`SetProgress`、`Hide`、`GetEnabled`。用户关闭时 `Show` 返回 `S_FALSE` 并记住内容。最后一次 Release 等于注销（通用规则 13）。

## 2. 按钮 ID

- 主栏沿用现有组件 ID，与 `bar.button:` 功能点使用同一套。补上 `Inkeys.Bar.Main`（主按钮）、`Inkeys.Bar.More`、`Inkeys.Bar.ClickThrough`、`Inkeys.Bar.CanvasDebug`；只用于查询与点击，不写进布局配置。
- 面板用“列表/键”，键取 `PanelLayoutModel` 现有键名，例如 `draw.colors/Color3`、`draw.pens/Highlighter`、`geometry.regular/<图形键>`、`eraser.sizes/Small`。图形面板的参数、样式与调色层另立 `geometry.options/…`、`geometry.palette/…`。
- 关闭按钮为所在面板加 `/Close`，例如 `more/Close`、`geometry/Close`、`geometry.palette/Close`。
- 翻页：`pager.presentation/Previous|Page|Next`（四个翻页窗口是同一组按钮，只列一次）；`pager.whiteboard/Previous|Next|More`、`pager.whiteboard.menu/Close|Minimize|Background|Theme1…`。
- 固定按钮标志取自 A1、A2 固定区与面板固有按钮。完整清单写成一张表放进 `plugin-host.md`，并由测试核对。

## 3. 宿主一侧的结构

新增纯数据模块 `Inkeys.Plugin.UiCenter`（与 `BarCatalog`、`Policy` 同类：加锁、无界面对象、可在无界面工程测试）：

- **快照**：各界面所有者把自己那一份发布进来；中心与上一份比较，得出变化类别，在锁外通知运行时。插件读取只拷贝快照，不碰界面的锁。
- **动作箱**：每个所有者一个有界队列（每插件最多 32 条未完成）。插件线程入队并唤醒所有者，所有者在自己的线程取出执行，再回报结果。
- **启用标志**：有插件取得 `inkeys.ui` 或 `inkeys.state` 才开始发布；没有时只有一次原子读（R24）。

所有者与线程：

| 所有者 | 执行线程 | 发布时机 |
| --- | --- | --- |
| 桌面主栏 | 界面交互线程 | 投影或面板状态改变后 |
| 白板主栏 | 界面交互线程（路由输入） | 同上 |
| 放映翻页 | 界面交互线程 | 翻页状态发布时 |
| 白板翻页 | 绘制线程 | 页状态或菜单改变后 |
| 场景、工具、外观 | 不执行动作 | 各自的提交点 |

白板关闭时其所有者注销，队列里的动作以“已失效”结束。

## 4. 执行点击

1. 在所有者线程上，先看是否有进行中的手势（按压、拖动、滑块、取色器捕获）。有则留在队列，手势结束后继续；等待超过 2 秒以“忙”结束。
2. 重新核对：元素仍存在、环境是当前场景、没有切换中、没有灰显、策略没有禁用、当前工具与面板相符。
3. 调用与用户点击相同的动作函数，绑定当前场景身份，使 `CanExecuteInputAction` 的检查照常生效。
4. 不调用按压视觉与 `NotifyActivation`。
5. 工具按钮的开合受双击保护合并时，返回“忙”，不谎报成功。

需要的整理：

- **绘制面板**：把“选笔型、选颜色、选粗细档、打开调色、打开笔型菜单”从鼠标处理代码抽成 `BarUISetClass` 的函数，鼠标处理改为调用它们。只搬移，不改行为。
- **橡皮、图形、撤回面板**：`Execute` 增加“来自插件”的入口，跳过“面板已展开、处于同一页、按下时版本”的要求，其余检查不变。
- **清空**：走 `ExecuteClearClick(false)`，保留策略检查；不产生双击续接。
- **主按钮**：抽出展开与收起的公共函数，保留 `TryBeginToggle` 与收起时的收尾。不包含右键退出。
- **放映翻页**：新增不依赖按压状态的入口，取当前放映场次与工作区身份后调用现有回调。结束页上点“下一页”与用户点击一样会结束放映。
- **白板菜单**：关闭、最小化、换背景直接调用对应请求，不要求菜单先打开。
- **长按**：图形调用 `ToggleShapeToolPinIfRevision`；直线与箭头恒为固定，查询为不支持长按。

## 5. 改主栏位置

- 插件请求写入一个待处理点位，由桌面主栏的渲染线程在帧首消费，位置与场景切换的处理相同（`Bar.RenderLoop.cpp:11762` 起）：先用 `directWindowDragPhase` 取得与拖动互斥的所有权。用户正在拖动时立即以“忙”结束，不重试；只有上一次拖动的收尾交接（`Absorbing`）才等下一帧。
- 请求带“超出时移回屏幕”标志。有标志时把坐标限制在主栏所在显示器内，没有标志而坐标超出时返回 `ERROR_INVALID_PARAMETER` 类失败，主栏不动。范围判断与拖动结束后的规则一致；居中底栏由现有居中逻辑计算。
- 使用现有的过渡动画；动画关闭时直接到位。
- 不写 `desktop*` 基线：进入放映前改的位置自然成为基线，放映中改的位置离开后按现有规则恢复，与用户拖动一致。

## 6. 变化告知

- 运行时为每个插件保存订阅类别与待告知位。第一次置位时投递一个事件；事件执行时取走全部待告知位并调用一次 `sink`。插件处理期间的新变化会再投递一次，因此队列里每个插件最多一条。
- 返回失败或抛异常经 `ReportCallbackResult` 记入主日志。
- 主栏位置取已呈现快照，手势中、动画中不算变化，停稳后比较一次。
- 外观类在语言、深浅色、缩放与动画开关的现有提交点发布。

## 7. 状态指示器

- `StatusIndicatorKind` 增加 `Plugin`，`StatusIndicatorSpec` 增加注册 ID；显示条件改为“总开关且该 ID 没有被关闭”。插件的键值使用独立高位前缀。
- 插件指示器为常驻类型，`Evict()` 不淘汰它；数量上限在登记处控制。
- 配置在 `StatusIndicator` 下增加字符串键到布尔值的表，只保存用户关掉的项，未知项保留。配置宏现在没有这种类型，照 `Plugin.Settings` 与现有布局配置的写法单独读写。
- 设置页在内置勾选项之后，按插件分组列出已注册的指示器，名称来自注册时的标题；没有注册的不显示。

## 8. 兼容与回退

- 新服务在旧宿主上返回 `E_NOINTERFACE`，封装给出“没有”。
- 三个服务互不依赖，可以单独停用。风险最大的是抽取绘制面板的动作，单独提交，便于回退。

## 9. 主要风险

- 绘制面板代码长、状态多，搬移容易改变细节。先补现有行为的用例，再搬移。
- 插件在告知回调里再次点击，可能形成循环。动作箱有上限，告知会合并，循环只占用该插件自己的线程。
- 白板翻页在绘制线程执行，不能在那里等待任何插件或界面线程。

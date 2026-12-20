# 设置导航树与分类

## 1. Scope / Trigger

新增、移动或重命名设置页面/子页，或调整侧栏顺序、旧入口重定向时使用。只约束“设置项属于哪个页面、页内顺序如何、导航如何路由”；配置键、默认值、业务回调与保存时机由各自功能规范负责，迁移页面不得改变它们。

## 2. Signatures

- `Setting.Navigation.h`（`Inkeys::UI::Setting::Design`）：`PageId`、`Section`、`NavigationDestination{page, section}`、`NavigationChild{section, labelKey, glyph}`、`NavigationEntry{page, labelKey, glyph, children}`。
- 表：`NavigationMiddleEntries`（侧栏中部顺序，唯一数据源）、`GeneralChildren/DrawChildren/WindowChildren/LogsConfigChildren`、`NavigationMiddleItemCount`、`NavigationGroupCount`、`NavigationMaxChildren`。
- 查询：`NavigationEntryIndex/GroupIndex/GroupPage/Children/ChildIndex`、`PageForSection`、`DefaultSection`、`NormalizeDestination`、`DestinationForPage`（均 constexpr）。
- `NavigationState::groups[NavigationGroupCount]`（`NavigationGroupState{expanded, lastSection, reveal, parentBounds, chevronBounds, childBounds, flyoutChildBounds, parentItemId}`）、`activeGroup`、`TryGroup/Group/LastSection`。
- `RenderGeneral(GeneralDraft&, NavigationDestination)` 与 `RenderGeneral(GeneralDraft&, Section)`：通用、窗口与显示器、按键与快捷键、日志页共用同一草稿/事件结构；`Setting.Pages.cpp` 内按子页拆成 `RenderGeneralBasic/Appearance`、`RenderWindowDesktopScene/PresentationScene/Behavior`、`RenderKeyShortcuts` 等独立函数。
- `InkeysHeadlessTests.exe --no-window`：`CheckNavigationTree`（纯数据）、`CheckGeneralSections`（各子页行归属）、`CheckHierarchicalNavigation`（真实 DrawData 的分组展开/浮层/键盘）。

## 3. Contracts

- 侧栏顺序（中部）：通用、外观、绘制、窗口与显示器、按键与快捷键、日志与配置、性能、组件、插件、实验室、版本（“联动”页已撤销）。窗口与显示器的首个子页（点父项默认进入）是“行为”。子页：通用=基本/状态指示器/桌面快捷方式；外观=样式（主栏缩放、图标排列、透明度与设置窗口背景动态模糊）/主题（主题与光源）/动画；绘制=绘制效果/交互与手势/保存（画布缓存）；窗口与显示器=行为（顶部“窗口行为”：右键关闭、桌面画布非全屏、置顶间隔；随后自动收起）/桌面场景（启动后位置）/放映场景（主栏进入放映时的居中底栏，随后为 PPT 演示助手的控件显示、位置、缩放与实验选项；已停用的“显示加载页面”不再显示）/显示器（原“窗口”子页已撤销，`Section::WindowLayout` 已删除）；日志与配置=日志/配置。“存储”页已隐藏。
- 分类原则：每个设置项恰在一个页面出现；有逻辑关联的相邻（例：多指绘图（内联按工具子项）后紧跟断触接续）；最重要、最常用的靠前，低频、高级、诊断靠后（透明度在外观·样式页置底，激光笔粒子在绘制效果页置底）；通用页只放最重要内容（选择与穿透、交互模式、启动与崩溃处理），主栏缩放与图标排列归外观·样式，窗口位置/收起等归窗口与显示器，快捷键归按键与快捷键。
- 空页（窗口与显示器·显示器、日志与配置·日志）保留导航入口，只渲染页标题；后续功能接入时只在对应 `RenderXxx` 补内容，不改导航表。
- `NormalizeDestination` 是旧入口的唯一重定向点：`PageId::Configuration`→日志与配置·配置；`PageId::HotKeys`→按键与快捷键；有子页的页面收到不属于自己的 section 回落到首个子页；无子页页面 section 恒为 `None`。`PageId::Storage`（22，已从侧栏隐藏）→绘制·保存；`PageId::Linkage`（17，已撤销）→窗口与显示器·放映场景。旧页面编号保留，不复用；新页面 18/19/20（画布缓存内容见 [settings-storage.md](settings-storage.md)）。
- 每个带子页的分组各自保存展开状态、动画、命中框与记忆子页；允许多个分组同时展开；同一时刻只有 `activeGroup` 拥有浮层/子项焦点/回焦。紧凑侧栏的 flyout 内容取自活动分组的子页。禁止再为单个页面复制 `childKeys/childGlyphs` 之类的并行列表。
- 页面路由键 `(page<<32)|subpage`：普通页 `subpage=section`；绘制页 `subpage=(section<<4)|DrawingSubpage`（详情层：Overview/SpeedEraser/PalmEraser/Cursor/EraserShape/SmartDrawing），详情页仍属于“交互与手势”，侧栏高亮不变。
- 智能绘图由交互与手势的形状识别分组进入。三个开关各自控制内联图解，后台识别优先级沿用下拉行。形状示例按可见时间每 8 秒自动换页，页码圆点只作指示，三页高度按最长内容预留。切页不写回配置。
- 放映场景页先由 `RenderGeneral` 画主栏行，再由 `Setting.cpp` 同一分支用 `Section::WindowPresentationScene` 守卫渲染 PPT 演示助手控件设置，写回、`QueuePptComWriteSetting` 与 `Ppt::NotifyConfigurationChanged` 原样沿用。“接管放映批注”的“每次放映至多接管一次/接管成功时展开主栏”是开关下的内联复选框，开关关闭时随条件动画收起。插件页只保留 PPT 演示助手的介绍、版本号（同一行间隔 8 DIP 跟“详细介绍”官网链接，`PageHeaderWithLink`）、页头下方的“权限提示”信息块与版本异常/管理员告警（位置同 DDB 授权告警，位于“使用插件”分区之前），以及总开关。
- 通用类页面的事件接线集中在 `Setting.cpp` 的同一分支，用 `destination.section`/`page` 守卫仅作用于当前页的“从草稿回写”语句；事件驱动语句不需要守卫。配置页（日志与配置·配置）仍走独立业务分支。
- 墨迹预测、多指绘图共用一次 `SetGeneralDrawingOptions` 下发：每帧都先读取两项配置，只有当前页渲染的控件会改变值，因此绘制效果与交互与手势两页可各自提交而互不覆盖；拆页时不得改为只下发其中一项。
- 交互模式（大屏触控/桌面交互）在通用·基本页，`GeneralDraft::paintDevice` 每帧从 `Inkeys::config.Drawing.PaintDevice` 读取，写回时同步 Draw3 并刷新标尺。
- 新页面/子页名称为 i18n 键 `SettingsUI/Design/{NavWindowDisplay,WindowDesktopScene,WindowPresentationScene,WindowBehavior,WindowDisplay,NavKeysShortcuts,NavLogsConfig,LogsLog,LogsConfiguration,DrawEffects,DrawInteraction}`；页标题与侧栏项使用同一键。

## 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 旧 Configuration/HotKeys 路由或记忆页 | 重定向到新页面，不出现空白页 |
| 子页 section 与页面不匹配 | `NormalizeDestination` 回落首个子页 |
| 空页进入/离开/DPI/主题切换 | 只显示页标题，不产生编辑事件、不报错 |
| 拆页后在两个绘制子页分别改多指/笔锋/预测 | 三项值都不被另一页的旧值覆盖 |
| 窄窗/紧凑侧栏点击任一分组 | 首次导航到记忆子页，再次点击开 flyout；flyout 子项数取自该分组 |
| 分组 A 展开时操作分组 B | A 的展开、记忆子页与命中框不变 |
| 新增语言键 | 20 语言 `i18n.ps1 sync/check` 通过，无待译标记 |

## 5. Good / Base / Bad Cases

- Good：新增“显示器”设置只在 `RenderXxx` 内补行与事件，导航表不变。
- Base：现有设置项原样搬运（含 `QueueConfigWrite`、`SyncDraw3State` 与 ConditionalBlock）。
- Bad：在 Shell 中为新页面再写一份子页列表；移动设置项同时改配置键；把页内回写守卫误绑到不会渲染该控件的子页导致状态被陈旧草稿覆盖。

## 6. Tests Required

- `CheckNavigationTree`：表唯一性/顺序/子页数、重定向、跨页 section 回落、各分组记忆子页。
- `CheckGeneralSections`：每个子页与按键页的行归属、空页无编辑、草稿跨页保持。
- `CheckHierarchicalNavigation`：通用分组的完整真实绘制行为，以及绘制/窗口与显示器/日志与配置三组的展开、选中、记忆与互不干扰。
- 完整 `InkeysRepo.sln` `Debug|ARM64` 构建、`InkeysHeadlessTests.exe --no-window`、`Scripts/i18n.ps1 check`；不能把这些称为实际桌面 GUI 验收。

## 7. Wrong vs Correct

Wrong：在 Shell 或页面里硬编码“通用有 8 个子页”。

Correct：新增/调整页面只改 `Setting.Navigation.h` 的表和对应 `RenderXxx`，其余（侧栏、flyout、重定向、测试）从表推导。

## 设置搜索

### 1. 适用范围

新增、移动、隐藏或改名设置项，调整插件设置与下拉选项时，同时核对搜索结果、父条件和实际定位。设置搜索只负责导航，不写配置。

### 2. 声明与命令

- 在对应的 `Setting.Search.def` 或 `Setting.Search.Pages.def` 中用单行 `SEARCH_NAMED(name, "id", page, section, detail, "title", "description", "options", "parent")` 声明。页面使用同一份声明中的 ID 和标题。多段说明和选项使用 `|` 分隔的原始翻译键，完整路径来自生成头的键值。重复行须包含作用域并调用 `LocateRow`。父项填可定位的行 ID，脚本在读取全部声明后检查引用。
- 先同步界面翻译，再执行 `pwsh -File Scripts/search.ps1 sync` 与 `pwsh -File Scripts/search.ps1 check`。同步只向 `Inkeys/src/setting/SearchAliases.jsonc` 追加缺少的空对象，保留已有内容和待迁移旧键。

- 页面与子页由 `Setting.Navigation.h` 的 `ForEachNavigationPage` 提供。脚本从同一文件的 `NavigationEntry`、`NavigationChild` 声明收集标题键。主页链接和反馈卡片在 `Setting.Search.Pages.def` 登记。侧栏操作只高亮，搜索确认不能代替点击链接、重启或退出。

### 3. 数据与交互

- 词表按完整标题键组织，每个语言标签或 `common` 对应字符串数组。20 种语言按地区用语填写，允许空缺。搜索优先当前语言，公共缩写跨语言生效，英文标题和别名作为补充。插件由已发布视图和设置声明提供，不读取用户填写的值。
- 设置窗口首次可见帧按显示序号启动后台预建，无动画和直达入口同样生效。只在任务就绪后取结果，使用前核对语言、插件快照与修订。预建任务不保留会话或窗口地址。
- 查询和字段共用 Unicode 规范化。按文字系统、数字、空格和连字符分词，已知单位与数值合并。120fps、120 FPS 和 120帧等价，20fps 不能命中 120 FPS。
- 标题与别名可按顺序跳字，累计跳过的字符不超过查询词长度的两倍。说明、路径、选项、数字以及三字符以内的拉丁词只做连续匹配。常用缩写及公共别名中的短缩写检查词边界。完整快捷键只查主键与修饰键集合，固定组合键从界面共用的 FixedShortcutLabels 读取，说明里的其他组合键不代表当前绑定。
- Text.landing 标记页面、子页和插件入口，只在名称或别名命中时优先。说明中的完整短语不应压过标题和别名共同命中的设置。验证 PPT 首选插件、PPT控件优先放映控件、Ctrl+Z 不返回重做。
- 无空格的复合查询可以按连续片段检索。完整命中优先，其余按覆盖字数、最长片段和字段匹配质量排序。片段在同一目标内可以来自标题、分组路径、别名或选项。显式空格分开的词仍须全部命中同一目标。
- 标题栏高 40 DIP，输入框高 32 DIP。输入框、版本、主题、反馈和调试入口从首帧按正常宽度规则显示并保留客户区边界，开屏结束后统一开放交互。结果位于单独的圆角矩形，面板可宽于输入框。Ctrl+F 全选，方向键和回车选中，Esc 保留原词并退出搜索，关窗重开清空。
- SearchSynonyms.jsonc 以 locale 为键，每组至少两个可互换的词，同一语言的词只归一组。search.ps1 check 检查语言覆盖和重复项。只在当前语言按最长词单次扩展，不递归，完整直搜优先于同义词，部分命中最后补足。缺失资源保留基础检索。
- Matcher::Highlights(index) 与最近一次 Find 返回的原始下标对应。标题高亮使用原文 UTF-8 字节区间，按起点递增且互不重叠。ImFluentSuggestion 的区间指针仅在本次 SearchBox 调用有效。仅命中别名、英文补充或选项时显示强调色副标题前缀，前置条件提示优先，保留正常颜色的省略号。
- 调试页仅索引页面本身和脏区调试、画布调试、窗口快照。画布调试同时使用工具栏的可视化调试文案。

### 4. 异常与边界

| 情况 | 行为 |
|---|---|
| 缺语言、缺别名、空数组 | 仍可查原文、说明、选项和英文标题 |
| 旧标题键、重复项或非法值 | 检查命令报告问题，确认迁移后再删旧条目 |
| 目标被父项隐藏 | 提示前置条件并定位到父项 |
| 语言或插件视图变化 | 刷新查询，废弃失效目标，禁止按过期下标跳转 |

### 5. 示例

“栏背透”按字符顺序找到栏目背景透明度。“主栏透明度”可以用旧称别名命中。只在渲染时登记控件会遗漏尚未访问的页面。

### 6. 验证

运行上述脚本检查与无窗口测试。覆盖同名项、空词表、20 语言、插件变化、鼠标及键盘、720 DIP 窄窗、开屏和高 DPI。按实际显示路由检查同页与跨页的定位和滚动。

### 7. 定位注意事项

错误做法是用译文反查目标，或在旧页淡出时消费请求。正确做法是用稳定 ID 在目标页真实排版后定位到负责滚动的窗口。组件库使用自己的滚动区。

## 关联入口与多行定位

- 关联卡片只上报 RelatedSetting，由 SettingRows::RelatedTarget 复用真实行声明，在旧页提交结束后应用。跳页面或插件详情清空旧定位，跳设置项经 Search::State::SetTarget 共用搜索高亮。不要向索引重复注册导航卡片，名称需要参与搜索时补目标别名。
- 样式直达组件和预设、启动后位置和自动收起。行为直达超级置顶详情。绘制的交互页和效果页分别指向书写设备、画布帧率。性能指向缓存档位。动画打开时可从动画页直达实验室的速度。放映场景保留多来源空间。
- RowLocator::group 只引用稳定且按布局排序的行 ID。自动收起在同一帧依次匹配绘制、擦除、拖动、栏外点击，分别描边，末行提交后对整组只滚动一次。整组高于视口则首行靠上。CheckGeneralSections 覆盖四行定位、跳过无关行和小视口对齐。

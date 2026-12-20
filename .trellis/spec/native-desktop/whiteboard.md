# Whiteboard 初版合同

本合同来源于 2026-10-15 用户批准的 Whiteboard 初版计划，覆盖白板、共享分页、Draw3 页级存储及主栏场景生命周期；实现与验证记录见 `.trellis/tasks/10-15-whiteboard-v1/`。此前 08-17 白板任务中的无保存、统一墨绿背景、退出强制折叠和左右同宽约束由本合同替代。

2026-12-03 起（任务 `12-02-step3-s4-whiteboard-window`）白板画布在独立的全屏白板窗口里，背景由 Draw3 与墨迹同帧合成，Freeze 窗口已删除。窗口、环境切换、任务栏与背景的现行合同见文末三个场景：“独立白板窗口与环境切换”“运行期重建白板窗口”“白板背景栈与同帧合成”。2026-12-04 起（任务 `12-02-step3-s5-whiteboard-controls`）主栏、翻页与“更多”菜单画在白板窗口的控件层里，合同见文末“白板控件层、D10 布局与外观”。

## UI 与线程所有权

> 窗口结构说明（2026-12-03，S4；2026-12-04 S5 更新）：四个分页 HWND 与桌面主栏属于桌面覆盖层组，进入白板时整组隐藏。S5 起白板窗口里有独立的白板主栏实例与左右两个 `BarPageSurface`（含“更多”菜单与主题面板），由 Draw3 绘制线程画进控件层，见文末“白板控件层、D10 布局与外观”；PageControl 只保留 PPT 形态。本节及后文关于分页、菜单、主题面板和主栏按钮的条文描述控件自身的布局、动画与业务行为；其中“同一 HWND”“复用 PptBottom*”“PptBottomLeft/Right 上的 PageControl”等窗口说法已不是现行结构。

- PageControl 是四个分页 HWND 的唯一 owner；白板分页的控件实现仍是 PptBottomLeft/Right 上的 PageControl（承载窗口见上方说明）。白板的标准列表设计目标为左栏 305×80 DIP、右栏 230×80 DIP；PPT/白板的可见项及专用 Drag 槽通过同源列表布局计算背景宽度和按钮目标，主体侧边沿控件尺度留 5 DIP，底部按真实 DPI 保证可见描边外沿距屏幕底边 5 屏幕 DIP，透明光影包络不参与底距。分页、更多菜单与主题面板共用主栏三态缩放基准（关闭/DPI、48DIP基础量、任务栏真实量）×`UI.Bar.Zoom2`，不继承PPT局部倍率或保存位置；画布背景纹理仍按真实DPI绘制。
- 菜单及主题面板属于左下同一 HWND，但分别绘制独立矩形：菜单在分页栏上方回弹展开，主题在菜单右侧回弹展开，节奏复用主栏属性动画。菜单行使用左图标和左对齐文字。包络、命中、damage 与呈现基于同帧动画几何；左/底锚点不移动，不新建 popup HWND。分页列表与固定属性直接调用主栏公共按钮函数，BarPageSurface 仅负责数据和目标适配。
- More、面板外点击、翻页、最小化、workspace 转换收起菜单并取消 capture。键盘操作已移除（2026-11-15 第十一轮，仅保留全局快捷键与 PPT 转发）。白板返回放映时保留 More 实例与列表成员，使用共享 UI3 隐藏布局收拢到 Next 下层并渐隐，不得以空目标矩形或移除成员代替隐藏；按钮退场与列表背景宽度在同一布局批次连续变化，保留按钮和整条栏保持正常透明度；退场时不可命中，中途重入时宽度、位置与按钮透明度均从当前呈现值反向；首次隐藏配置从首帧保持透明。透明边界穿透，UI 操作不落笔。背景和预览共用同一组纹理视觉常量（24 DIP 间距、1 DIP 点半径/线宽、18% 黑/白、浅深判据），但不是同一个绘制调用：预览仍用 `DrawThemePattern`（以预览矩形中心为相位），画布背景由 Draw3 背景栈在画布交换链里绘制，见文末“白板背景栈与同帧合成”。
- 按钮在白板中显示关闭白板，有有效放映时显示返回放映；英文返回标签使用短文案 `Resume`，保持标准按钮字号与文字槽。白板最小化后（环境已回到桌面或放映，白板窗口留在任务栏），主栏按钮显示白板图标和“返回白板”（英文 `Resume`），点击经 `RequestWhiteboardWindowView(false)` 发起还原，即重新进入白板的环境切换事务，回到同一白板窗口与内容。最小化/还原边沿须立即刷新按钮内容，浮动和折叠主栏同样适用。菜单关闭使用同一退出事务。后台 PPT 结束不得结束白板。
- 主题按页保存，同进程新页继承当前页；新进程首张白板页读取最后一次成功修改的颜色/纹理偏好，缺省或非法配置回退墨绿 #123B32/空白。冷加载与切换已有页不回写偏好，重复或身份失效的主题请求不触发持久化；绘制 owner 只投递既有配置 FIFO，正常退出先停止生产者再排空写入。色板按三列两排：#123B32/#172A46/#000000，#FFFFFF/#E5E7EB/#F5F1E6；空白/点阵/网格，24 DIP 间距、1 DIP 点半径/线宽（视觉常量，按真实 DPI 缩放；画布纹理的绘制与随画布视口的相位见文末“白板背景栈与同帧合成”）。2026-11-02批准的共享样式合同替代“主题不改变画笔”：主题按实际RGB浅/深类别选择Brush的独立颜色记忆（浅首次红色、深首次白色），同类别/仅纹理变化不重置用户颜色；荧光/激光颜色各自全局共享、不随背景切色。主题不改变已有笔迹、不进入墨迹undo，修改使页dirty。
- UI 只发布带身份请求并消费快照，Draw3 绘制线程独占页内容/历史；I/O worker 不访问 UI、HWND 或可变 runtime。
- 白板首个 Next/Previous 页面命令在 Host 立即设置 `commandScenePending` 并关闭新 Down，沿用 PPT admission revision 的 contact 封口：旧页已接受笔按最后位置完成，旧 Move/Up 隔离到真实终态，不得跨页续写。协调器只保留一个页面事务，首请求不得再等待 `whiteboardLoadPending`，但在真实 ready 前不得发布第二事务；不扩展多冷页 latest-wins。
- 暖页重放和冷页严格加载后，只有真实 Present 回执才清除 pending 并重开输入。第一页 Previous、追加/加载失败或无效页命令留在原页时，必须补原页真实 ready，不能永久关闸；持续加载、呈现失败或身份不明不得伪造 ready。旧页保存、失败暖页和冷页完整性门禁不变。
- 首次尚未建立白板工具记忆时默认 SoftPen 绘制；Desktop/Presentation 的新工具记忆仍默认 Selection。已有工作区工具身份记忆及用户手动切换的拖动状态保持不变。样式按2026-11-02共享合同单独投影：三组宽度各自全局、Brush三范围颜色、荧光/激光全局颜色，不随旧工作区状态恢复旧值。

## 存储、历史与内存

2026-11-26 起（C1.4+C1.5）按 UInk 1.1 按页追加，合同见 [uink-storage.md](uink-storage.md)；旧版本文件、`current` 索引、流式整文件重写与 `inkeysWhiteboardHistory` 历史 JSON 已删除。

- 白板槽和存储 worker 在首次进入白板时创建。若启动后收到需装入的白板崩溃恢复包，可提前创建。离开白板后 worker 保留到 Host 结束。每个 Draw3 运行实例一个白板文件 `<exe>\Inkeys\Save\Ink\whiteboard\YYYY-MM-DD\HHmmssfff_<文件GUID前8位>.uink`，首次写入时创建；忽略桌面保存开关。同进程关闭重开续写。新进程新建文件，旧文件的恢复由崩溃恢复会话处理。
- 写入时机：Clear 时追加该页“上一区间 + Clear”，确认落盘后才释放上一区间内存副本；离页或离开白板时为待卸载页提交完整记录，正常退出时保存脏页（能撤回到上一区间时含“上一区间 + Clear”，每页最多一个 Clear，不写重做）。主题、新空页、Undo/Redo/Clear、视角平移都是 mutation；没有持久化义务的空白页不写盘。退出扫描 active 和 parked dirty 白板。
- 页面背景写官方 `background`，平移写 `viewport {x, y, 1}`（会话视角侧表优先）。绘制线程只截取快照，编码/写盘/读取/导入都在 worker；上一区间已释放时由 worker 从页目录读出盘上前缀拼接，确认边界不符则写入失败、页保脏。
- **冷读后的撤回状态**（热页保留完整运行时历史，含图形编辑版本，直到真正驱逐）：冷页丢弃重做、Clear 重做分支与图形修改前版本；当前区间重读后可逐笔撤回至空，含橡皮和图形；有上一区间时撤空后再撤回即“撤回 Clear”，装回上一区间并在内存建立该次的重做分支；冷读页上再次 Clear 或撤回后离页，按上面的写入时机写出当时的撤回范围。
- 翻页后可卸载非当前页，离开白板时原当前页也可以卸载。完整记录确认落盘、页修订／边界代次／身份仍匹配、非加载目标、未降级且文件健康时，持驱逐许可释放 CPU 笔迹与历史，保留页身份和视口记忆。写入或整理屏障解除后可重试。GPU 释放由目标事务负责。同页普通写入在同一 Clear 分段内合并，Clear 写入先进先出。
- 保存失败可继续翻页，失败页保持 warm 与 dirty，下一安全点重试；stale 回执不得释放新修改。冷加载锁定绘制/破坏命令，成功成对切主题/内容/页码；页身份/结构错误时保留原页而非创建空白覆盖，部分损坏时安装可显示内容并记 Warn（读取降级页不再驱逐）。
- 冷读一页的 CPU 成本（Release，合成 98/246 笔重页）约 8–9 ms：后台读盘+解码+导入约 2 ms，绘制线程足迹+安装约 6–7 ms；GPU 冷重建另计，属 C2。

## 场景与底栏

- 首次 Desktop→PPT/Whiteboard 记录桌面主栏快照。默认只把已展开底栏（含居中）按“位置”页策略变为居中底栏并贴屏底 5 DIP；折叠/悬浮仅在对应勾选命中时才变为居中底栏并展开，未命中保持原形态。详见 rendering-and-ui.md 场景入口条目。PPT↔Whiteboard 不重拍基线，不重复折叠/复位；有效放映且启用底栏时，共用底部分页按活动会话事实跨越分步可见性发布，不经过 Hidden 或整栏渐隐/重现。真正结束、配置关闭及白板最小化仍按原显隐合同。最终回 Desktop 恢复基线。同屏、PPT 底栏默认偏移为零且局部倍率为 1 时，分页主体和箭头的底部 Y 在进入白板时保持不变；Drag 槽收起和 More 增宽仍沿原内容形变。2026-12-04 起（S5）白板显示独立的白板主栏实例，桌面实例在白板期间停放（几何推进、呈现与动画时钟暂停，回到桌面或 PPT 时从离开前的可见帧续播），本条中进入白板时的变形与贴底改由文末“白板控件层、D10 布局与外观”取代，PPT 部分不变。
- 白板主屏，PPT 放映屏；同屏连续，跨屏适配显示快照/DPI，原显示器消失按既有回退。白板用户拖动吸附也显示标准底栏/居中底栏提示，沿同一手势资格和动画；程序进入、最小化恢复本身不建立提示资格。
- 最小化与关闭都是“离开白板”的环境切换事务，不再是窗口组操作：最小化回到桌面，放映有效时回到放映，白板窗口以最小化状态留在任务栏；关闭只关白板、不退出程序，任务栏按钮随窗口销毁消失。PPT 放映中允许最小化白板：菜单最小化行、动作入口和产品回调里的三处禁用已删除，按钮保持正常像素、悬停与按压，最小化动作收起菜单。最小化后白板分页不再显示；回到放映时四个分页窗按当前放映状态和底部、中部两组分页开关显示。从任务栏、Alt+Tab 或主栏“返回白板”还原即重新进入白板。白板窗口使用 exe 图标和国际化 Inkeys 白板标题；任务栏关闭、系统菜单关闭与 `WM_CLOSE` 都转为白板关闭意图，由事务完成保存与离场，不直接销毁窗口。白板窗口非 TOPMOST，Shell 全屏标记只针对白板窗口。合同见文末“独立白板窗口与环境切换”。
- 进入白板走环境切换事务：白板窗口隐藏准备首帧，隐藏桌面覆盖层组后紧接着显示白板，再按后端确认上屏，设置窗口改挂后提交。显示时尝试一次前台激活，被系统拒绝只记日志，白板仍完成进入，不周期抢焦点，用户可从任务栏切回。背景与墨迹同帧，没有单独的背景提交或背景就绪回执。设置的实际 Present 不持 ImGui 输入锁，避免与窗口焦点消息互等。
- 切换失败按回滚 A／B／C 回到原环境，并发布既有的工作区切换失败通知；首次创建的白板窗口随回滚销毁。事务开始前撤销白板控件的 capture 并收起主栏辅助面板。
- 画布缩放、旋转仍禁用；页面管理、历史 UI、手动导出、跨进程恢复不在初版内。2026-11-06 起白板"移动（Selection）"模式支持画布平移与每页视角，见文末"移动模式的画布平移与每页视角"和 [runtime-and-rendering.md](../native/runtime-and-rendering.md#scenario-free-canvas-navigation-and-predictive-recovery)；此前"平移缩放仍禁用"中的平移部分由其替代。

## 验证要求

- 生产分页适配器和主栏公共按钮的离屏像素/命中/包络测试，覆盖六色三纹理、动画反向/DPI/设备重建/透明区域；不能仅以公式测试代替。
- 真实存储与Controller测试覆盖多页 roundtrip、Clear/Full 写入时机与盘上前缀拼接、冷读后的撤回分组与撤回 Clear、主题空页、写失败/写入器封闭/部分损坏读取、快速重入与stale completion（`--draw3-whiteboard-storage-test`、`--paged-ink-store-only`）。
- 100 非空页保存遍历后非当前页内容/历史/CPU/GPU释放，不用失败warm页假冒正常回收通过；冷读性能用 `--draw3-whiteboard-load-benchmark` 无窗口基准。
- 完整 InkeysRepo.sln Debug|ARM64 与相关无窗口测试。GUI验收必须另获明确授权；编译/headless不能代替真实PPT/任务栏/视觉验收。

## 截图反馈回归约束

- 非活动白板入口图标为标准 2×2；分页文字在模式转换后仍必须呈现。
- 色板和纹理预览均为 70×70 DIP 圆角方形，选中只显示中央勾，复用主栏按钮悬停/按压反馈，不添加外围选中高亮。
- 居中白板主栏换向使用屏幕边缘，不把分页控件当作可用屏幕边界。

- StandardTwoTwo 的标签必须写入标准主文字槽（BarButtonClass::name）。页码的第二行使用明确的字号和槽位，不能把分页按钮标签写入字号为零的次级槽；回归需检查实际公共按钮的文字像素。

## UI3 统一菜单与主题合同（覆盖截图轮旧尺寸）
- 三项菜单操作使用共享按钮交互，140×32.5 DIP（4×1），左图标/文字，无子菜单箭头。菜单中心锚定 More 按钮中心；面板、行、预览间距均为5 DIP共享常量。
- 主题面板的背景颜色、背景样式标题和分割线沿用主栏 More 的视觉能力；预览是70×70 DIP标准2×2按钮，不能只套一层自绘hover/press。空白/点阵/网格文字在按钮内使用主栏相同标签槽和字重。
- 选中叠加已有 color/colorSelect SVG，30 DIP（主栏画笔色板15 DIP的两倍），不得绘制替代勾或增加外圈选中效果。点阵和网格相位相对于预览内容中心对称，保持24 DIP标尺。
- 两个固定面板的触发分别为 More 和 Theme；面板及内容由共享属性面板函数计算当前 pose，分页业务层不另行 easing 或递归节点编排。PageControl 屏幕 bounds 过渡不得给菜单再叠加第二套时钟。
- 纯文案/主题/编辑状态更新不应重新启动面板展开、重置输入锁或让静态目标持续绘制。动画遵循全局速度和禁用设置。

### 共享计算、输入与渲染防回归
- Main/MainMore/PPT/白板分页分别拥有稳定的 BarButtonListClass；主栏每批消费稳定 Snapshot，分页仅在拓扑/尺寸目标变化时重算并缓存列表布局与隐藏优先顺序，正常热帧不逐帧复制列表；主栏、分组网格和分页单行使用同一 ResolveBarButtonListLayout。固定属性/More/主题继续保留明确字段或数组，不建通用节点图或动态注册表。
- 标准按钮共用 ConfigureButtonVisualTargets、AdvanceButtonVisual、PrepareButtonVisualInheritance、DrawButtonVisual 和公共命中。Draw/Geometry 的固定 shape/SVG/Word 通过非拥有引用视图使用相同组件函数。特殊页码/主题只替换内容，不能重写按压、悬停、字体槽或另一份动画推进。
- 固定面板共用 BarAttributePanelMotion、ResolveBarAttributePanelFrame（即 UI3 `UiPanelMotion`、`UiResolvePanelFrame`）；不保留 popupClock/parentPanel/BuildWidgets。每批消费同一 frameTime，同目标同时间重复 Advance/Render 不再次推进。内容更新不重开运动或延长输入锁；同布局的页码和主题只更新对应数据及脏区，保留现有几何动画，不能以零时长配置把转换提前跳到终态。
- 每个目标独立持有 renderer/context/bitmap/cache，显式消费字体、倍率、光照和设备代次；不得构造完整 BarUISetClass 充当分页 renderer owner。分组透明度采用共享有界 PushPanelOpacity，不能对子按钮逐个创建覆盖整幅目标的透明层。
- `UI3::FrameTransaction` 在 Clear 和实际 draw 前设置脏区裁剪；`FinishDrawCommands` 在 GetDC 前清空 clip/layer，GetDC/ReleaseDC/EndDraw 与主栏使用同一事务实现。高水位只保留容量，实际提交、命中、dirty 和光源映射使用同帧当前包络。
- 预览底色、边框、圆角和反馈复用 renderer 的 Shape/按钮能力，纹理仅绘制内容；不再维护 ThemeDrawingResources 及自有圆角裁剪缓存。一个属性每帧只有一个最终目标，禁止标准图标尺寸或 opacity 先写默认值再覆盖造成永久重定向。
- 成功完成绘制/GDI/提交/必要窗口交接后才发布命中与几何、消费 dirty；失败保留旧已呈现快照和待绘制状态。PPT 成对拖动/布局 revision/pagePresented 门禁保持。
- 一个主栏交互 worker 公平处理全部目标；手势等待采用非阻塞续接，WndProc 仅标准化/入队和即时原生捕获。Move 可合并但不能跨 Down/Up/Cancel；fixture 来源保留精确队列出处。输入发布反馈、render 独占视觉对象；长按计时不在 render 执行业务。对话框和保存采用异步结果或原服务队列。退出显式唤醒邮箱；生产 Hook 的100ms租约收包不请求渲染，离屏 worker 静置只等待邮箱或手势期限。
- 无窗口 --ui3-multitarget-benchmark 运行实际主栏协调器及分页提交，保留 D2D/GetDC/ReleaseDC/EndDraw，仅替换最终 HWND sink；120 帧预热、600 活动帧、三轮、1/1.5/2 倍率，保存 raw callback/batch、时钟单位和丢样本计数。热态批次 P95≤16.67ms/P99≤33.4ms 为目标，另查成功主栏提交间隔及收起后静置。结果必须引用任务 validation，不能把此规范或公式测试当作性能通过。
- 默认不启动 GUI。无窗口像素/吞吐不证明真实 ULW/DWM、任务栏、跨屏或 Office 动画；这些仍须明确列人工未验证项。

### 分页菜单叠放与缩略预览
- 同一目标内从后向前绘制：主题面板、更多菜单、分页栏；重叠命中遵守相同可见层级，面板背景遮挡不能点击到其后的按钮。位置和共享展开动画不变。
- 主题样式纹理覆盖完整70×70按钮，文字绘制在纹理上方，不能按标签槽缩短纹理区域。点阵为中心对称3×3九点，网格为三横三竖九交点；与画布共用纹理视觉常量（预览本身仍是 `DrawThemePattern` 的 3×3 中心对称，不随视口；画布走带相位路径），画布24DIP密度保持不变。
- 色板显示、选中和点击请求使用同一顺序映射，第三项黑色为#000000。

## 三工作区统一交接（2026-10-27）

本轮已批准合同；实现和执行证据见任务 whiteboard-first-open-visibility 的最终报告，不能由本规范推定实机通过。2026-12-03 起进入、离开、还原白板改走环境切换事务（文末“独立白板窗口与环境切换”），桌面与 PPT 之间的交接仍按本节的 Prepare/Complete 流程；本节中关于 Freeze 背景与白板窗口组的旧条文已按现行结构改写。

- Desktop/Presentation/Whiteboard是三个稳定业务态。最新Desired、已完成Committed和仍有实际责任的Pending区分；焦点不是第四工作区，白板被切到后台仍是白板。白板最小化后提交的工作区是桌面或放映，白板窗口状态（最小化）与活动环境分开记录。统一协调快照是业务权威，主栏稳定工作区、工具和Desktop基线按Committed投影，分页可按Pending准备但不能据旧ACK开放业务。
- 接纳切换先真实关闭Host新Down，工具/场景准备和ControlWake、Frame/UI ACK、终态排空仍继续。桌面与PPT之间在实际目标工具/选择、匹配输出与原生Prepare/Complete结果就绪后统一提交；涉及白板的切换以环境切换事务的T5b为提交点。foreground、Shell COM成功和全局TOP/连续性不进入完成门。
- 业务epoch复用现有奇偶模型，白板显示/最小化语义变化也退休旧ACK；普通PPT页/工具/输出变化不推进工作区epoch。业务版本不替代session/target、slot、tool、device/output/content或HWND代际。
- 白板窗口覆盖主显示器完整rcMonitor，显示变化或DPI变化时重设大小并通知Draw3更新视图绑定。Desktop/PPT双画布底部1物理像素及定格/放大镜规则独立不变。白板背景由Draw3与墨迹同帧绘制，不参与窗口交接的就绪判定。
- 白板最小化保留页身份、视口与工具记忆，页内容与历史按“存储、历史与内存”一节的卸载与冷读规则处理；已最小化的白板可直接关闭，此时只走窗口命令，不发起环境切换事务。后台PPT变化只更新最新Primary事实，不能抢走白板。
- 普通失败停止无限重复显示/隐藏，保留owner真实责任；Pending/failed和输入fence继续保留，不能用源预览伪装切换成功。失败预算按类别独立计时（`WorkspaceFailureKind`：Wait / NativePrepare / NativeComplete）：某类别自上次进展起连续 15 秒仍失败才判死并发布唯一通知；退避 250ms 起翻倍、上限 2s，且夹紧到该类别判定时刻。Draw3/PPT ready的无进展等待（250ms 节拍判一次）计入 Wait，实际输出/内容进展或阶段变化才清零 Wait；Prepare/Complete 回执 Committed 且被消费才清零对应原生类别。一个类别的进展不得清零另一类别，避免 Prepare 成功、Complete 反复失败时无限重复显示/隐藏；新请求清零全部类别并重新开始等待预算，Cancelled/Expired 不计失败。
- DComp退休采用共享有界等待，超时/忙碌禁止第二worker、ULW和新HWND；能清除样式才走原ULW，否则运行期进入受保护故障退出；完整legacy窗口链重建仅限启动期UI客户端初始化前。旧generation的帧/completion不得确认新恢复，受保护/fatal只可在完整token及真实安全清理后退场，不等待已停消费者普通帧、不清fatal或伪造ready。
- Settings/安全UI与画布恢复的阻挡按实际写集区分；新场景Show/关穿透不得越过旧恢复，旧补偿不能作用于新HWND代际。保存/加载和失败warm数据规则不变。

桌面与 PPT 之间的 Prepare/Complete 为显式异步回执；新通知不作为 ready，也不加速原失败预算。参见 rendering-and-ui 的[窗口候选合同](rendering-and-ui.md#ui3-原生窗口候选与真实回执2026-10-28)与直移、工作区异步协调合同。

## 场景：冷页读取失败的原页补呈现（2026-10-31）

> 2026-11-26 起“读取失败”仅指页身份或结构错误（GUID/绑定/`pageIndex` 与确认记录不符、页段无 Canvas、范围越界、Clear 与确认边界不符）或读盘/导入失败；页段部分损坏时照常安装可显示内容并记 Warn，不走本节的原页补呈现。见 [uink-storage.md](uink-storage.md)。

### 1. Scope / Trigger

修改白板冷页失败、退出/重入或补 ready 命令时应用。防止失败完成后追加的通用 SetPage 在已切换工作区中切页或创建空页。

### 2. Signatures

- 内部 `CanvasCommandType::RePresentWhiteboardPage` 复用 `workspace/whiteboardGeneration/pageIndex/requireSceneMatch/sceneClosedAdmission`，只授权原白板页补呈现，不授权切页。
- `CompleteFailedWhiteboardPageLoad` 结算原 Next/Previous 后排队；`ApplyWhiteboardPageRecoveryCommand` 在消费时复核身份并调用既有 `acknowledgeUnchangedScene`。

### 3. Contracts

- 失败先清空本次 loading，保留原页；原翻页命令只结算一次，补呈现不得重复结算。
- 消费要求最终退出屏障尚未 `ExitPrepared`、仍为 Whiteboard、非零相同 generation、相同原页且无新 loading，并要求场景/准入标志齐备；退出重入即使回到同页，也因代次不同拒绝旧命令。
- 通过后只走既有 stageWorkspaceReady + forceFullPresent，等待真实 Present；不得经过 SetPage、创建页面或确认其他工作区输入。
- 不直接复用成功冷加载的 whiteboardLoading 校验：失败已 reset，该校验会错误阻断正常原页恢复。

### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 同场同页失败 | 原请求恰好一次终态，排队原页真实补呈现 |
| Desktop/Presentation 或退出后重入 | 丢弃旧补呈现，不切页/增页，不确认新场景 ready |
| 原页已变或新 loading | 拒绝旧恢复，不解除新页面输入门 |
| 最终退出保存已 ACK / ExitPrepared | 拒绝任何补呈现，不重开 ready，不重复结算原翻页 |
| FIFO 中退出先于补呈现 | 根据消费时场景拒绝，不依赖生成时检查 |

### 5. Good / Base / Bad Cases

- Good：冷页失败仍留原页，原页真正呈现后恢复输入。
- Base：成功冷页继续由原 SetPage + loading/generation 合同切入目标页。
- Bad：将无场景约束的 SetPage 追加到退出命令之后，误用白板页码修改桌面。

### 6. Tests Required

`--draw3-whiteboard-storage-test` 使用实际 WindowController FIFO 和生产生成/消费 helper，无 HWND，覆盖同场补呈现、恰好一次终态、Desktop/PPT、退出重入、换页、新 loading、退出排在恢复前，以及实际 ProcessPresentationExitBarrier 最终 ACK 后拒绝恢复。完整 Debug|ARM64 构建及无窗口测试仍须通过；该测试不代替真实画布 Present 的 GUI 验收。

### 7. Wrong vs Correct

- Wrong：失败后 `SetPage(currentPage)`，仅凭入队时仍在白板就授权后续执行。
- Correct：发送 `RePresentWhiteboardPage` 并携带原代次/原页；消费时核对后只补真实呈现。

## 场景：跨场景共享样式与白板首笔同步（2026-11-02）

### 1. Scope / Trigger

用户批准任务 shape-style-tablet-bar；涉及工具样式、工作区恢复、白板主题/页回执或Host输入准入时适用。此合同覆盖旧的工作区宽色隔离，不改变工具身份和页级墨迹存储边界。

### 2. Signatures

- `IsLightWhiteboardBackground(uint32_t rgb)` 位于 `Draw3.WhiteboardModel.h`，299R+587G+114B >128000为浅色，等值为深色；纹理不参与。
- `Bridge::WhiteboardStyleToken { hostGeneration, generation, page, backgroundRgb, serial }`；ProductState与HostRuntimeSnapshot携带同源token。
- `SetPenColorIfRevision(color,revision,save)` 与既有条件宽度setter共同约束长手势；同锁校验版本和写入范围。

### 3. Contracts

- Brush（软/硬/实线/虚线/矩形）颜色存Primary（桌面+PPT）、浅白板、深白板三份，浅首次现有红/深首次白，用户改色后按类别恢复。荧光/激光颜色各自全局，三组宽度各自全局，组间不合并。
- 工作区恢复仅恢复工具身份并投影最新共享样式；旧StateMode宽色字段只是快照/兼容投影，不能反写权威值。Preset/ExplicitDip与当前显示Context规则不变。
- 主题和翻页分类以Controller实际当前页为准，覆盖首次进入/冷恢复；预览、请求Accepted、主题持久化回调均不能代替实际接纳。模型允许任意合法RGB，不能只按六色索引分类。
- 新主题需要重新绑定样式时，Host先登记独立样式pending并关闭新Down，再发布主题/页身份。业务据同源token选择有效色；owner真正应用ProductState后，匹配token与应用版本才可清样式原因。不得复用workspaceTransitionEpoch，也不得绕过其余加载/呈现/恢复阻挡直接开门。
- 同页主题变化可能不推进generation，必须包含背景身份和单调serial（A→B→A也不能接纳第一份A的ACK）；旧Host/页/主题确认不释放新pending。同类重复通知保持幂等，不重置用户颜色。
- Host回调不持锁执行重型业务/窗口同步；业务不持状态锁等待Host应用。活动笔划在Down锁存，旧笔迹不改色。
- memory仅编码已有字段的权威样式投影，白板Brush色不污染Primary；不新增白板/Laser颜色schema，不启用停用的启动恢复。

### 4. Validation & Error Matrix

| 条件 | 预期 |
| --- | --- |
| 浅→深→浅或跨类翻页 | 选择相应记忆，首笔与新类一致 |
| 同类页、纹理变化、重复主题 | 不重置颜色，不覆盖全局宽度 |
| 无效/stale主题、cold load失败 | 保持实际旧页/主题颜色 |
| 已生效主题保存失败 | 保留当前颜色，仍报告未保存 |
| 旧token ACK、旧revision选色/粗细提交 | 不开新门，不写入新范围 |
| 工作区往返、显示Context变化 | 工具按工作区恢复，宽色按共享合同投影，DIP规则不变 |

### 5. Good / Base / Bad Cases

Good：白板深色手选黄，回浅色仍红，再回任意深色页恢复黄；PPT保留Primary色，全局宽度不回退。Base：首次深色白板Brush白色，荧光/激光保持各自全局默认色。Bad：themeEdited里只改UI颜色、先开门后发样式、把旧工作区整份宽色作为权威恢复。

### 6. Tests Required

生产State/Bar/Host测试覆盖三范围默认和改色记忆、三组全局Selection/颜色隔离、工作区工具恢复与保存快照、旧交互revision、同页改主题token、过期ACK、连续主题/翻页、加载失败/stale、pending未应用拒新Down且应用后仅清本原因；Headless直接调用公共RGB分类覆盖六色和阈值。完整ARM64 Debug Solution及适用初始化前探针必须记录退出码；GUI/实机结果不可由静态或headless推出。

### 7. Wrong vs Correct

Wrong：收到主题点击请求就选色；只比较generation认为同页主题没变化；收到任意新ProductState便直接开放输入。
Correct：实际当前页主题生成完整token；有效样式应用确认匹配本token，再清独立样式pending，其余准入原因继续生效。

## 移动模式的画布平移与每页视角（2026-11-06）

任务依据 `.trellis/tasks/archive/2026-11/11-06-whiteboard-canvas-pan-inertia/`（输入/视口/背景）及 `.trellis/tasks/archive/2026-11/11-08-chromium-touch-fling/`（替代动力学）；完整可执行合同（状态机、估速器、常量意图、终止原因、验证矩阵与未验证项）见 [runtime-and-rendering.md](../native/runtime-and-rendering.md#scenario-free-canvas-navigation-and-predictive-recovery)，本节只记录白板侧边界。

- 白板的"选择"按钮显示为"移动"，不新增 UI。平移只存在于"白板工作区 + 移动（Selection）模式"（`Bridge::MoveModePansCanvas`）；桌面/PPT 的 Selection 仍是穿透的电脑操作，绘制工具下不平移，绘制模式没有双指/手势触发。白板 Selection 仍从主画布输出（输出目标 `PrimaryDrawpad`，在白板环境下即白板窗口），没有辅助选择输出，白板窗口不穿透。
- 输入：触摸（任意指数，按质心）、鼠标左键、笔尖和笔尾可成为平移触点；鼠标右键仍丢弃。2026-11-12起PTP双指扩展暂停：DM与RTS同HWND输入委托冲突已由系统探针复现，当前禁止DM Activate落到主画布；保留的触控板配置不产生运动。按压拖动不新增独立识别。同一时刻一类接触持有，按Down及保留的native Running历史区间互斥。Win32 鼠标兜底路径（RTS 不可用）同样在白板移动模式放行左键，触摸被系统提升为单点鼠标，因此只有单点平移，属已知降级。用户的多指书写开关不影响移动模式的多指平移。
- 当前产品导航采用有序回调历史、逐指可靠尾段、向量摩擦与受限残余投影；Down停旧惯性、移动模式笔hover不急停，页面隔离保持；设置→绘制→通用提供总开关及五类惯性选择，默认Mouse/PenTail关，其余开。完整合同见[平移规范](canvas-pan.md)。
- 接触手势/估速/惯性及唯一业务视口由Draw3绘制线程持有；当前PTP DM COM在quarantine下不会初始化，不产生系统惯性或累计数值，保留的Bridge仅被无窗口测试覆盖。UI/Whiteboard 层不参与平移输入、手势与动力学。背景由同一绘制线程按同一视口与墨迹同帧绘制（文末“白板背景栈与同帧合成”），不存在向其他窗口或线程发布视口的通道。平移不改变页 `revision`、不使页变脏、不触发保存，也不进入墨迹 Undo；UInk 格式不变。
- 翻页与其它画布命令、工作区或 PPT 目标切换、白板冷页加载、白板最小化、窗口 Resize都立即终止手势与惯性（同一白板内离开移动模式自 C2c 起不再终止，见下文）；允许接管的笔Down先停旧惯性再开始新平移，不遗留速度；仍按着的手指只跟踪到终态，不会因此落笔或重新平移。
- 每页视角：各页保持自己的视角，新页从 `(0,0)` 起，不继承上一页；白板冷页被驱逐后重载同样恢复离页时的视角。视角在当前进程会话内记忆（侧表 `WhiteboardViewportMemory`）；2026-11-26 起写页时把非零平移写成 Canvas `viewport {x, y, 1}`，冷读时侧表优先、侧表没有才用文件值（见 [uink-storage.md](uink-storage.md)）；"新进程新建白板"的既有规则不变。
- 本节不包含缩放、旋转、边界阻力/回弹、键盘/普通滚轮平移、触控板按压拖动独立识别和历史浏览；移动模式的抓手光标自 2026-12-03 起由白板窗口提供（文末“独立白板窗口与环境切换”）。真机手感标定、RTS 鼠标拖出窗口行为与 Win32 兜底实机均未验证，见上述合同的"未验证项"。

## 冷翻页渐进显示（2026-11-28 阶段 C2a）

- 翻页后先显示约 50% 不透明度的低分辨率概览，瓦片逐块变清晰并淡入约 100 ms；概览帧一提交就允许书写，IO 与持久化门（`whiteboardLoading`、跨 Clear 读取、PPT `loadPending`）不变。
- 冷页的笔画、足迹、合成树与空间索引在 `PagedInkStore` worker 上预先物化，绘制线程只接管与分配 token。
- 视口始终为整数设备像素；旧版本留下的小数视口在载入时取整。
- 细节与验证见 `draw3-integration.md` 的 C2a 场景。

## 平移增量显示（2026-11-29 阶段 C2b）

- 拖动与惯性中复用上一帧：L2 以环形寻址只补画新露出的条带，DComp 交换链用滚动矩形；没有运动模糊，未就绪区域显示约 50% 概览占位，就绪后淡入约 100 ms。
- 撤回、重做不打断拖动或惯性；落笔、翻页、Clear、切换工作区仍停止惯性。
- 白板图案开启时 DComp 路径仍走滚动增量，HWND flip 回退与 Win7 链平移整帧；背景与墨迹同帧，不再有背景滞后于画布的现象（见“白板背景栈与同帧合成”）。
- 细节与验证见 `draw3-integration.md` 的 C2b 场景。

## 热前像与驻留（2026-11-29 阶段 C2c）

- 平移后撤回、重做可命中热前像；运动中撤回优先热拷回，重做按环形重新采集。
- 静止后合成缓存与热前像只为“视口 + 四周 1/4 余量”驻留，范围外分批淘汰，空出的纹理页释放、零散活槽迁移合并后释放；整理可被输入打断，不新分配纹理。
- 同一白板内从移动模式切到其它模式不停止惯性；落笔、翻页、Clear、切换工作区仍停止。
- 细节见 `draw3-integration.md` 的 C2c 场景。

## 场景：独立白板窗口与环境切换（2026-12-03）

来源：任务 `12-02-step3-s4-whiteboard-window`（S4a、S4c、S4e），父任务 `12-02-midterm-step3-whiteboard-window` 的决定 D5–D8、D15、D17；裁定与实跑证据见该任务 `research/acceptance.md`。Draw3 侧的事务阶段、上屏证据与回滚定义见 [draw3-integration.md](draw3-integration.md) 的“Draw3 环境宿主、目标事务与卸载”，光标层见 [draw3-cursors.md](draw3-cursors.md) 的“光标层”，窗口层级与设置 owner 见 [rendering-and-ui.md](rendering-and-ui.md) 的“独立白板窗口下的窗口层级与设置 owner”。本场景只写白板窗口与产品侧协调。

### 1. Scope / Trigger

修改白板窗口的创建销毁、样式、光标、原生最小化／还原／关闭消息，进入、离开、还原白板的产品协调，桌面覆盖层组显隐，或 `[WhiteboardWindow]` 日志时适用。

### 2. Signatures

- `Window::WindowRole::Whiteboard`；`WhiteboardWindowOptions{noRedirectionBitmap}`；`WhiteboardWindowIdentity{hwnd, generation, created}`。
- `Service::EnsureWhiteboardWindow(options) -> optional<WhiteboardWindowIdentity>`、`RequestEnsureWhiteboardWindow(options, identity, log)`、`RequestDestroyWhiteboardWindow(identity, log)`、`DestroyWhiteboardWindow() -> WhiteboardDestroyResult{Destroyed, SettingStillOwned, Failed}`。
- `Service::RequestWhiteboardTransition(identity, transaction, WhiteboardTransitionAction{BeginShow, BeginMinimize, BeginClose, Apply, Commit, Rollback})`。
- `WhiteboardWindowState{Closed, Opening, Shown, Minimized, Restoring, Closing}`；`WhiteboardWindowMachine::{Begin, Request, MatchesNativeReceipt, Finish, RestoringWithCloseQueued}`；`DecodeWhiteboardIntent(message, wParam, iconic) -> optional<WhiteboardIntentEvent{intent, source}>`。
- `Service::RequestEnvironmentWindowSnapshot(snapshot)`、`RequestDesktopGroupVisibility(snapshot, hide)`、`RequestWorkspaceRootRaise(presentation, transaction)`、`RequestSettingOwner(SettingOwnerIntent)`。
- `PlanWhiteboardWindowOperations(WhiteboardHandoffPhase{ShowDestination, PrepareCommit, Restore}, entering) -> vector<WhiteboardWindowOperation>`。
- `ResolveWhiteboardCursor(whiteboard, selection, pointer, dragging) -> WhiteboardCursor{CanvasCursor, SystemHandOpen, SystemHandGrab, SystemDefault, None}`；`WindowSpec::{whiteboardCursor, whiteboardIntent, whiteboardGeometryChanged}`；`Service::RequestWhiteboardCursorRefresh()`；`Draw3::QueryProductCursorPresentation(mouseDragging)`；光标资源 `IDC_WHITEBOARD_HAND_OPEN`、`IDC_WHITEBOARD_HAND_GRAB`（`Inkeys/src/cursor/handOpen.cur`、`handGrab.cur`）。
- 产品协调器 `Draw3::WhiteboardEnvironmentSwitch::{Begin(request, minimize, start, sendReply), BeginRecreationIfRequested(request), Tick() -> Result{Pending, Committed, Failed}}`，实现在 `IdtState.cpp`，由 `StateMonitoring` 线程独占。产品入口 `RequestWhiteboardActive(bool)`、`RequestWhiteboardWindowView(bool minimized)`、`NotifyWhiteboardWindowViewRequested(bool)`、`NotifyWhiteboardWindowCloseRequested()`。
- `Service::LogWhiteboardEvent(event, tx, result, from, to, state, before, elapsedMs)`；`Detail::FormatWhiteboardWindowEvent`、`Detail::RecordFailureEdge`。

### 3. Contracts

#### 3.1 窗口

- 白板窗口在 overlay 线程按需隐藏创建。启动只登记窗口规格（类名、标题、图标、消息转发和回调），第一次进入白板时由 `EnsureWhiteboardWindow` 创建；重复调用返回同一 HWND 与代次，`created` 只在本次确实新建时为真。关闭白板时销毁，最小化时保留。
- 样式固定为 `WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX` 加 `WS_EX_APPWINDOW`；DComp 选路时在建窗期加 `WS_EX_NOREDIRECTIONBITMAP`，建窗后不能更改。不带 `WS_EX_LAYERED`、`WS_EX_TOOLWINDOW`、`WS_EX_NOACTIVATE`、`WS_EX_TOPMOST`（`EnvironmentWindowExStyle`）。无 owner，不属于桌面 owner 链，不在根置顶候选里。没有标题栏，不承诺 `Alt+Space` 菜单；任务栏右键与 Shift＋右键的窗口菜单可以最小化、关闭。
- 类背景刷为空，`WM_ERASEBKGND` 返回 1。几何为主显示器 `rcMonitor`。`WM_DPICHANGED`、`WM_DISPLAYCHANGE` 时重设大小、按新 DPI 重新加载抓手光标，并经 `whiteboardGeometryChanged` 通知产品。
- 输入与其余消息转发给 Draw3 的目标消息回调（`EnvironmentTargetMsgCallback`）。白板窗口状态与光标资源只在 overlay owner 线程访问。
- 设置窗口仍以白板窗口为 owner 时，`DestroyWhiteboardWindow` 返回 `SettingStillOwned`，不销毁；必须先完成设置窗口改挂。
- 桌面组的 Drawpad 与 DrawpadPresentation 始终保持 `WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW`，不再有白板激活样式。

#### 3.2 光标

- `WM_SETCURSOR`（`HTCLIENT`）由白板窗口处理并返回 `TRUE`，非客户区交默认处理。策略由产品回调给出：回调查询 `QueryProductCursorPresentation(dragging)`，输入来源由 Draw3 发布，窗口线程只补充当前鼠标捕获状态。
- 绘制态复用桌面的 `ShouldHideSystemDrawingCursor`。真实鼠标使用「鼠标」样式时，白板将客户区光标交给 Windows。需要应用光标时，窗口通过 `SetCursor(nullptr)` 隐藏系统光标，由光标层绘制。移动模式用系统光标：鼠标为张开手，按下并取得捕获后为握拳手；笔交回 `DefWindowProc` 的客户区默认处理，由系统选择笔指示器；触摸无光标。
- 抓手光标是两份多分辨率 `.cur`（32／40／48／64／96／128 六档，两份热点一致，按下时不跳动），按当前 DPI 的系统光标尺寸加载（`QueryWhiteboardCursorSize`）。DPI 变化时先换掉正在使用的旧句柄，再释放旧光标。
- `WM_SETCURSOR` 在鼠标捕获期间不会重发。模式切换、按下取得捕获、抬起、失去捕获和输入来源变化时由窗口线程主动刷新（`Draw3SystemCursorRefreshMessage`、`RequestWhiteboardCursorRefresh`）；只有捕获在本窗口或指针正落在本窗口上时才应用。

#### 3.3 状态机

- 白板窗口状态与活动环境分开记录。只有事务提交才改变稳定状态，回滚回到事务开始前的状态。
- `SC_MINIMIZE`、`SC_RESTORE`、`SC_CLOSE`、`WM_CLOSE`，以及 iconic 状态确实翻转的 `WM_SIZE`（Shell 引起的最小化，例如 Win+D）解码为用户意图，经 `whiteboardIntent` 回调交给产品；这些系统命令和 `WM_CLOSE` 由白板窗口吞掉，不交默认处理。程序自身显隐操作产生的同步 `WM_SIZE` 不当作意图。Shell 已经改变 iconic 状态时，窗口先把显隐恢复到当前交接阶段应有的状态，等产品事务推进到相应阶段再真正变化。
- 关闭优先。事务进行中的新意图只保留最新一条，但已排队的关闭不被之后的还原或最小化覆盖。还原尚未显示时收到关闭，`Apply` 失败并回滚到最小化，再派发关闭；提交边界之后到达的关闭作为下一项意图派发。重复结算同一事务不重复派发排队意图。
- `WM_ACTIVATE` 失活不产生意图：白板被切到后台仍是白板环境，不切换、不释放。
- 无效意图被丢弃：非最小化状态下的还原、已最小化状态下的最小化、窗口已关闭后的任何意图。

#### 3.4 任务栏、后台、最小化与关闭（D8）

- 白板打开期间恰好一个任务栏按钮，即白板窗口自身，含最小化状态；其余窗口任何时刻都没有按钮。关闭后窗口销毁，按钮消失。
- 最小化（白板菜单、任务栏、系统菜单、Win+D 等）与关闭（白板菜单、任务栏关闭、`WM_CLOSE`）都是离开白板的事务，目的地是桌面，放映有效时是放映。关闭只关白板，不退出程序。
- PPT 放映中允许最小化白板，结果是回到放映，白板留在任务栏。
- 还原（任务栏、Alt+Tab、主栏“返回白板”）在当前环境不是白板时发起进入白板事务：窗口保持最小化直到 T2 准备完成，T3 才还原显示；T2 用最小化窗口的正常窗口尺寸准备画面。
- 已最小化的白板直接关闭时环境不是白板，只执行窗口命令（`BeginClose`、`Apply`、`Commit`）和随后的注销、销毁，不发起环境切换事务。

#### 3.5 环境切换事务的产品侧

协调器按 Draw3 事务的阶段回执推进窗口动作，每一步等到 owner 线程或 Settings 线程的回执才继续。

| 阶段 | 进入白板（含还原） | 离开白板（最小化或关闭） |
| --- | --- | --- |
| T0 | 等工具切换引起的设置改挂命令退休后采集窗口快照：桌面组各窗的 HWND、代次、显隐、iconic，设置窗口 owner，白板窗口状态与全屏标记 | 同左；白板窗口身份取自快照 |
| T2 前 | 隐藏建窗并登记白板目标；窗口命令 `BeginShow`；登记设置 owner 意图（此时不执行）；快照随请求交给 Draw3 | 窗口命令 `BeginMinimize` 或 `BeginClose`；登记设置 owner 意图 |
| T3 | 先隐藏桌面组（定格若开启先关闭），紧接着 `Apply`：显示白板窗口并尝试一次前台激活，发布全屏标记 | 先把设置窗口改挂到桌面 owner 并等回执；`Apply`：白板最小化（`SW_SHOWMINNOACTIVE`）或隐藏；紧接着按快照显示桌面组：四个分页窗按当前放映状态与分页开关，Drawpad 与 DrawpadPresentation 按 Draw3 回执指定的实际输出 |
| T4 | Draw3 按后端确认白板上屏 | Draw3 确认桌面或 PPT 目标上屏 |
| T5a | 设置窗口改挂到白板窗口并等 Settings 线程回执 | 按最终目的环境再核定一次设置 owner（放映在 T3 后结束时改按桌面；未变时幂等）；按目的环境抬桌面根（尽力操作，失败只记日志） |
| T5b | Draw3 提交且旧会话退休后，窗口命令 `Commit`，结束设置 owner 事务，记录事件日志 | 同左；关闭时随后注销白板目标并销毁窗口；前台按既有焦点交还接口处理 |

- **裁定 1**（2026-12-09 修订，任务 `12-09-whiteboard-handoff-order-latency`）：T3 先撤旧组、再显示新组，两步放在同一批窗口动作里紧接执行，上屏确认在其后。原“任何时刻不得两组都不可见”的硬性要求撤销：两组之间允许一次窗口命令的间隔，偶尔赶上一次合成时看到一帧去掉墨迹与主栏的桌面，这是接受的代价；不再允许两组长时间叠在一起。互斥仍在提交与各回滚的终态检查。
- 设置窗口全程可见：owned 窗口不随 owner 隐藏，进入时设置可暂挂在已隐藏的桌面组上（置顶 owner 的 owned 窗口仍置顶，压在白板之上），T5a 再改挂；白板最小化会连带藏起 owned 窗口，所以离开时必须先改挂再 `Apply`。
- 协调器在回执完成时即时推进：窗口服务对白板交接等待的命令（白板过渡与候选、环境快照、桌面组显隐、根置顶、白板建窗／销毁、设置窗口改挂）在终态唤醒 `StateMonitoring`；`Tick` 当轮提交 `PollHost` 或完成回调新派发的动作，只回复 Host 时交还主循环；事务开始后立即执行第一步。不靠 250 ms 轮询推进。
- **裁定 2**：关闭白板时 T5a 只改挂设置窗口并隐藏白板窗口；注销目标与销毁窗口延到 T5b 提交、旧会话退休之后，这样回滚 C 才能按快照恢复原 HWND 与代次。
- **裁定 3**：`WaitShown` 阶段接受失败回执，结果是回滚 B；前台激活失败只记日志；事务中途 Host 停止进入安全失败时，由协调器按 T0 快照恢复窗口状态，程序正在退出时不恢复。
- 进入时隐藏的桌面组是 MagnifierHost、DrawpadPresentation、Drawpad、四个分页窗和 Bar。逐窗隐藏（owned popup 不随 owner 隐藏），不隐藏外部 PowerPoint 窗口。动手前先核对全部成员的 HWND 与代次和 T0 快照一致。桌面组隐藏期间，除白板与设置窗口之外的 `Show`、非隐藏的画布显隐切换、显示型窗口候选和工作区 Prepare 都被拒绝。
- 事务中途接受 PPT 翻页与放映结束：放映结束时目的地改为桌面，工具与设置 owner 意图按桌面重新解析，回滚用的原 owner 不变。PPT 更新或停止使已发出的阶段回执作废时，已派发的窗口动作先退休，再按新的阶段重做。
- 提交之后的窗口结算（`Commit`、销毁）与各回滚的窗口恢复不能半途宣布完成：某一步失败时按工作区退避上限间隔重试；窗口服务已停止或程序正在退出时放弃，结果记为 `rejected:window-settlement-stopped`。

#### 3.6 回滚终态

| 分支 | 触发 | 终态 |
| --- | --- | --- |
| A | T2 新生产者启动、建链或隐藏帧准备失败 | 原环境可见，设置 owner 为 T0 值；首次创建的白板窗口注销并销毁，原已最小化的白板保持最小化 |
| B | T3 显示失败回执，或 T4 上屏确认失败 | 先做窗口恢复，再按 A |
| C | T5a 设置改挂或旧组退场失败，或发出 T5a 之后再次需要回滚 | 先做窗口恢复，再按 A |
| Host 停止 | 事务中途 Host 进入安全失败 | 窗口服务仍在运行且程序未退出时，协调器做窗口恢复，首次进入的候选窗口销毁；程序退出流程中不恢复 |

- B 与 C 的窗口恢复使用同一序列。进入方向：先恢复桌面组显隐，再把设置窗口改挂回 T0 owner，最后把白板窗口恢复到事务前的显隐。离开方向：先恢复白板窗口，再改挂设置窗口，最后隐藏桌面组。
- 首次进入失败后白板任务栏按钮数为 0；从最小化还原失败后仍为 1，窗口保持 iconic。
- 注销或销毁失败时保留退休责任，下一次进入白板前先重试；重试仍失败则本次进入被拒绝（`rejected:target-unregister`、`rejected:window-destroy`）。
- 失败后回到原环境。这次请求没有被更新的请求或白板窗口的原生意图取代时，发布既有的工作区切换失败通知。

#### 3.7 首次 DComp 建链失败

- 首次进入按 `ProductHost().InitialWhiteboardRoute()` 决定是否带 `WS_EX_NOREDIRECTIONBITMAP` 建窗。DComp 建链失败时 Draw3 回滚 A，并在回执里带 `RecreateWithoutRedirectionStyle`。协调器先完成回滚 A，注销并销毁这个窗口，记录旧事务的回滚事件，再用不带该样式的普通窗口和**新的事务 ID** 重走隐藏建窗与进入。
- 普通窗口在 Win8+ 上使用 HWND flip。选择手动合成时先尝试 Sequential，失败再试 HWND flip。Win7 只尝试 Sequential。普通窗口的候选用尽后回滚并留在原环境，发布失败通知。

#### 3.8 日志

- 事件日志为 Info，事务结算后各一条，格式固定：

  `[WhiteboardWindow] event=enter|minimize|restore|close|create|destroy|rebuild tx=<id> state=<closed|opening|shown|minimized|restoring|closing> result=<结果> from=<desktop|ppt|whiteboard> to=<desktop|ppt|whiteboard> shown=[<角色,…>] hidden=[<角色,…>] taskbar=present|absent fullscreen=0|1 setting=owner:<角色>|none elapsedMs=<毫秒>`

- `result` 为 `committed`、`rolled-back-A`、`rolled-back-B`、`rolled-back-C` 或 `rejected:<原因词>`。`state` 是结算后的白板窗口状态。
- `shown`／`hidden` 是 T0 到结算时可见性的净变化。最小化的窗口按不可见计，白板最小化记入 `hidden`；窗口换代时同一角色可以同时出现在两个列表里。`taskbar` 表示白板窗口可见且带 `WS_EX_APPWINDOW`，最小化仍算 `present`。`fullscreen` 是结算时发布给 Shell 的全屏意图。`setting` 是结算时设置窗口实际 owner 的角色名。
- `tx` 与 Draw3 事务 ID 一致。关联事务的 `create`／`destroy` 沿用该事务 ID；独立的原生建窗、销毁用 0；直接关闭已最小化的白板沿用窗口协调器的请求 ID。首次 DComp 建链失败后的重试产生两条：旧事务的回滚行和新事务的提交行。
- 失败边沿：创建、销毁、注销、重建首次失败记 Warn（`[WhiteboardWindow] operation=<create|destroy|unregister|rebuild> tx=… result=failed error=…`），持续失败不重复，恢复记 Info（`result=recovered`）。重建失败的 `error` 是窗口命令的通用错误码，并带回滚阶段；它不携带底层 HRESULT，呈现失败的细节在 `[Draw3Diag][environment]`。Shell 全屏标记失败沿用 `ShellFullscreen` worker 里的同一份失败状态，同样只记首次失败与恢复。
- 前台激活被拒记一条 Warn：`[WhiteboardWindow] foreground denied tx=… hwnd=…`。提交后的窗口结算进入重试时记 `[WhiteboardWindow] retry window settlement tx=… step=…`。

### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 重复 `EnsureWhiteboardWindow` | 返回同一 HWND 与代次，不重复建窗 |
| 白板显示期间桌面根刷新 | 不调用根 `SetWindowPos`，结果为 `EnvironmentInactive` 并计为成功 |
| 白板被切到后台、失去激活 | 环境不变，不保存、不卸载 |
| Shell 直接最小化白板（Win+D 等） | 产生一条最小化意图；窗口显隐先恢复，事务推进到 T5a 才真正最小化 |
| 最小化事务进行中收到关闭 | 关闭排队，不被后续还原或最小化覆盖 |
| 还原尚未显示时收到关闭 | 还原回滚到最小化，再执行关闭；不先进入白板 |
| T3 前台激活被系统拒绝 | 记一条 Warn，继续提交白板，不重试抢焦点 |
| T2 失败（首次进入） | 回滚 A：桌面组保持可见，白板窗口注销并销毁，按钮数 0 |
| T5a 改挂或隐藏失败 | 回滚 C：按快照恢复两组窗口与设置 owner，任何时刻不出现两组都不可见 |
| 关闭白板 | T5a 只隐藏白板窗口，注销与销毁在 T5b 提交之后 |
| DComp 首次建链失败 | 回滚 A、销毁，再用普通窗口与新事务 ID 重试；日志两条 |
| 普通窗口或 Win7 链也失败 | 留在原环境，发布失败通知 |
| 设置窗口仍挂在白板上时销毁白板 | 返回 `SettingStillOwned`，窗口保留 |
| 事务中途放映结束 | 目的地改为桌面，设置 owner 按桌面工具重新解析 |
| Host 中途停止，窗口服务仍在运行 | 协调器按 T0 快照恢复窗口状态 |

### 5. Good / Base / Bad Cases

- Good：进入白板时白板先在隐藏状态准备好首帧；T3 隐藏桌面组后紧接着显示白板，再确认上屏；设置窗口位置不变、一直可见。
- Base：白板被 Alt+Tab 切到后台后从任务栏切回，仍是同一白板，没有发生任何事务。
- Bad：在 T5a 就注销并销毁白板窗口，回滚 C 无法恢复原 HWND 与代次；把 Shell 引起的 `WM_SIZE` 当成程序回执而漏掉最小化意图；用 `WM_ACTIVATE` 失活触发离开白板。

### 6. Tests Required

- `InkeysHeadlessTests.exe --no-window`：`CheckWhiteboardWindowState`（六态、关闭优先、排队按最新意图、失活不切换、重入消息识别、设置 owner 三态与候选状态机）、`CheckWhiteboardCursorPolicy`（设备与模式组合、DPI 尺寸）、`RunWindowCommandCompletionTests`（事件日志字段顺序、空角色列表、失败边沿去重）、`WhiteboardWindowHandoffOrder`（两个方向的正常提交与 A／B／C，旧组退场前设置已离开会被最小化的白板，T3 之后只有新组可见，PPT 翻页使旧回执失效）、`RetargetShowFailureRollsBack`。
- `InkeysHeadlessTests.exe --window-contract-only`：`RunIndependentWhiteboardWindowTests`（样式、无 owner、非 TOPMOST、经原生事务命令显示／最小化／还原／回滚／关闭、设置改挂与过时代次拒绝、任务栏入口数）。已知的环境相关失败见“S4 已知事项与未验证项”。
- `Inkeys.exe --draw3-whiteboard-window-test`：驱动生产协调器的进入、最小化、还原、关闭往返，正向交接中两组不得同时可见（换窗重建仍要求任何时刻有可见窗口），回滚 A／B／C、Host 停止、DComp 建窗回退、PPT 翻页与结束；`failure restores T0 and retires candidate automatically`；各事件与各回滚分支各恰好一条对应事件日志且 `tx` 一致。
- `Inkeys.exe --state-mode-production-test`：`queued-close-survives-following-restore-and-minimize`、最小化提交桌面并保留白板入口、回滚的实际恢复顺序。
- `Inkeys.exe --page-control-hidden-test`：放映中最小化按钮可命中、保持正常像素与按压归属，最小化动作收起菜单。
- 实机项不能由上述自检代替，见“S4 已知事项与未验证项”。

### 7. Wrong vs Correct

Wrong：`显示白板 → 等首帧确认 → 改挂设置 → 隐藏桌面组`，中间每步等一次 250 ms 轮询（两组叠在一起 0.3–1 s，2026-12-09 实测）；未准备首帧就显示白板；离开时先最小化白板再改挂设置（设置随 owner 被藏起）；`关闭白板 → T5a 销毁窗口`。

Correct：`隐藏建窗并准备首帧 → 隐藏桌面组、显示白板（同一批紧接） → 确认上屏 → 改挂设置并等回执 → 提交 → 记录事件日志`；离开时 `改挂设置 → 最小化／隐藏白板、显示桌面组（同一批紧接） → 确认上屏 → 核定设置 owner、抬桌面根 → T5b 提交`，关闭时提交后再注销目标、销毁窗口。

## 场景：运行期重建白板窗口（2026-12-03）

来源：任务 `12-02-step3-s4-whiteboard-window` 的 S4c-2。带 `WS_EX_NOREDIRECTIONBITMAP` 的白板窗口在 DComp 会话运行期失败后不能原地改用 HWND 链，需要换一个普通窗口。

### 1. Scope / Trigger

修改白板不透明会话的运行期恢复出口、绘制循环的挂起、候选窗口命令或协调器的重建分支时适用。

### 2. Signatures

- `Targets::WhiteboardRoute::RecreateWithoutRedirectionStyle`；`Targets::WhiteboardRecreationRequest::{Publish, Take, Suspended}`；`Draw3::TakeWhiteboardRecreationRequest() -> optional<EnvironmentTarget>`。
- `Service::RequestCreateWhiteboardCandidate(transaction, identity)`、`RequestWhiteboardCandidateAction(identity, transaction, WhiteboardCandidateAction{Show, PrepareCommit, Restore, Hide, Commit, Discard})`；`WhiteboardCandidateMachine::{Begin, Allows, Applied}`。
- `WhiteboardEnvironmentSwitch::BeginRecreationIfRequested(request)`、`AfterRecreation(result, primary) -> optional<Workspace>`。

### 3. Contracts

- **绘制循环**：不透明会话的运行期恢复返回 `RecreateWithoutRedirectionStyle` 时循环不退出。它停止向旧目标呈现，关闭新输入准入；已接纳的持久笔按 T0 的普通 Up 路径写入当前页与撤回历史；随后发布一次带旧 HWND 与代次的重建请求。请求按故障代次只能领取一次，领取后旧代输入保持关闭，直到新目标提交。旧会话保留交换链与目标身份，交给事务退休；历史 GPU 缓存的释放推迟到确实要重建设备时。
- **候选窗口**：overlay 线程隐藏创建不带 `WS_EX_NOREDIRECTIONBITMAP` 的候选窗口，规格取自当前白板窗口；创建要求旧白板窗口可见、非最小化且程序未在退出。候选的代次沿用窗口服务的全局递增代次，可能跳号。提交前 `Handle(WindowRole::Whiteboard)` 仍指向旧窗，候选只能经返回的 identity 取得。
- 候选命令都核对事务 ID 与候选代次，迟到的回执不能操作下一个候选。`PrepareCommit` 只在候选已显示、设置窗口 owner 已不是旧窗时执行，它隐藏旧窗并把全屏标记转给候选；`Commit` 只在 `PrepareCommit` 之后允许；`PrepareCommit` 之后要放弃必须先 `Restore`（旧窗恢复可见并取回全屏标记），再 `Hide`、`Discard`。`Hide` 与 `Discard` 要求旧窗可见且设置窗口不挂在候选上。
- **产品侧**：`StateMonitoring` 在白板已提交且没有待处理请求时消费重建请求，要求请求的目标与当前环境目标一致，复用 `WhiteboardEnvironmentSwitch`，事务 ID 独立于工作区请求修订。T0 快照里的白板身份与请求不符时拒绝（`rejected:stale-window`）。候选作为同环境的下一代目标登记：登记后旧代继续活动，T5b 替换登记，回滚丢弃候选并保留代次水位。T2 在候选窗口上以 HWND flip 链准备首帧；T3 显示候选；T5a 等 Settings 线程确认改挂后隐藏旧窗；T5b 提交且旧会话退休后，`Commit` 把 `Whiteboard` 角色切到新窗并销毁旧窗。重建成功后同一产品 Host 跨 Stop／Start 记住 HWND flip 选路。
- **失败**：重建回滚（A／B／C）后，旧白板窗口只剩最后一帧、输入仍挂起。协调器丢弃候选并发起离开白板，目的地是桌面，放映有效时是放映。离开事务提交之后才发布既有的失败通知并开放重试，避免用户把仍挂起的旧窗当作已成功进入的白板。
- 换窗期间白板任务栏按钮数的合同是提交后恰好一个；T3 到 T5a 之间两代窗口可以短暂同时可见（裁定 1）。

### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 运行期 DComp 故障 | 会话保留，返回重建请求；绘制循环挂起但不退出 |
| 持笔中途故障 | 该笔按普通 Up 写入当前页与撤回历史，重建后可撤回 |
| 同一故障代次重复领取 | 只有第一次得到请求 |
| 重建成功 | 活动环境仍是白板；只有新窗可见，设置窗口挂在新窗上，旧 HWND 销毁，按钮数 1 |
| 候选创建、登记或 T2 建链失败 | 候选清理，随后离开白板；离开提交后发布失败通知 |
| T3／T4 失败 | 回滚 B：隐藏并丢弃候选，旧窗保持可见，随后离开白板 |
| T5a 失败 | 回滚 C：先恢复旧窗可见，再等设置改挂回旧窗，再隐藏候选，随后离开白板 |

### 5. Good / Base / Bad Cases

- Good：第二页写有墨迹并平移后注入运行期 DComp 故障，换到普通窗口后画面与独立 UInk 冷瓦片重放逐像素相等，撤回仍可用。
- Base：没有故障时不存在候选窗口，`Whiteboard` 角色始终指向同一 HWND。
- Bad：先销毁旧窗再建新窗（失去回滚所需的旧窗口）；重建失败后立即发通知并允许重试（用户看到的仍是挂起的旧窗）；让恢复失败的绘制循环直接退出。

### 6. Tests Required

- `InkeysHeadlessTests.exe --no-window`：`WhiteboardRecreationRequestIsGenerationScoped`（一次领取、代次隔离、领取后保持挂起）、`WhiteboardRecreationRollbackLeavesForPrimary`（回滚 A／B 后选择桌面或 PPT）、`NextEnvironmentTargetCommitsOrRollsBack`。
- `InkeysHeadlessTests.exe --window-contract-only`：候选状态机、提交前角色查询、设置改挂与恢复、旧 HWND 销毁、按进程与窗口类枚举到恰好一个可见的 `WS_EX_APPWINDOW` 窗口。
- `Inkeys.exe --draw3-whiteboard-window-test`：成功场景（写墨迹并平移 → 注入故障 → 换窗 → 与冷瓦片重放逐像素相等 → 撤回并等待新修订呈现）与失败场景（候选建链也失败 → 回到桌面、设置 owner 与任务栏入口正确、失败修订递增）；`active composition session recovers by switching to a new whiteboard generation`；`runtime composition failure preserves session and requests a new window`。
- 真实设备上的运行期 DComp 故障（驱动重置、远程桌面切换）无法注入，属实机项。

### 7. Wrong vs Correct

Wrong：`恢复失败 → 释放历史缓存 → 记录致命错误并退出绘制循环`。

Correct：`恢复返回重建请求 → 挂起呈现与新输入、结算已接纳的笔 → 产品在候选窗口上走同环境事务 → 提交后切换角色并销毁旧窗；失败则丢弃候选并离开白板`。

## 场景：白板背景栈与同帧合成（2026-12-03）

来源：任务 `12-02-step3-s4-whiteboard-window` 的 S4b 与 S4d，父任务决定 D13、D16、D17。本场景取代 2026-11-06 的“白板点阵/网格背景的归属与视口跟随”：Freeze 用 D2D 画背景并跟随视口的整套机制已删除，包括 `kWhiteboardPatternOwner` 归属开关、视口通道（`WhiteboardViewportSample`、`PublishCanvasViewport`、`Whiteboard.PatternFollow.h`）、背景候选与原生回执（`Whiteboard.BackgroundState.h`）和 `[WhiteboardPatternPerf]` 诊断。图案着色器合同见 [cpu-gpu-contracts.md](../shaders/cpu-gpu-contracts.md) 的“Whiteboard Background Under Pass”，分层合成见 [draw3-integration.md](draw3-integration.md) 的“分层合成”。

### 1. Scope / Trigger

修改 `BackgroundSource`／`BackgroundStack`、页主题到背景的绑定、`CompositeFinalRegions` 的合成顺序、白板不透明呈现链的选路、手动链的损伤累计，或主题纹理的视觉常量时适用。

### 2. Signatures

- `Draw3.Background.cppm`（模块 `Inkeys.Drawing.Draw3.background`）：`BackgroundKind{Solid, Pattern, Media}`；`BackgroundRenderContext::{Solid(rgb, dirty), Pattern(theme, viewport, dirty)}`；`BackgroundSource::{Kind, WorldBounds, Revision, Render}`；`BackgroundStack{sources[4], count}::{RenderUnder(context, viewport, dirty), Revisions()}`；`WhiteboardBackground::{SetTheme, Stack}`。
- `InkRenderer::DrawBackgroundStackUnder(stack, viewport, dpiScale, dirty)`、`DrawWhiteboardSolidUnder(rgb, dirty)`、`DrawWhiteboardPatternUnder(params, dirty)`；`Draw3.WhiteboardPattern.h` 的 `MakeWhiteboardPatternParams`、`WhiteboardPatternPhase`、`EnumerateWhiteboardPatternPrimitives`。
- `DrawingController::CompositeFinalRegions(rects, orderLiveOverStable, placeholder)`；`CanvasFrameTraits::background`（`CanvasBackground::Stack` 表示当前页有背景栈）；`ResolveCanvasFrameTraits(workspace, hasBackgroundStack)`。
- 选路：`Targets::WhiteboardRoute{Composition, HwndFlip, Win7Sequential, Unavailable, RecreateWithoutRedirectionStyle}`；`SelectWhiteboardRoute(flipPlatform, compositionAvailable)`；`CreateWhiteboardRoute(initial, noRedirectionBitmap, flipPlatform, tryCreate)`；`ProbeWhiteboardRoute(graphics)`；`TransparentPresentationController::WhiteboardRouteResult()`；`TargetPresentationKind::OpaqueWindow`；`TransparentPresentMode::{OpaqueHwndFlip, OpaqueWin7Sequential}`。

### 3. Contracts

#### 3.1 归属

- 背景栈属于页内容，由页主题构造，对应 UInk Canvas 的 `background`，文件格式不变。白板页的栈自下而上是底色（`Solid`）和纹理（`Pattern`），空白主题只有底色。桌面与 PPT 的栈为空，画布保持真透明。`Media`（将来的 PDF 页、图片对象）只有接口，没有产品实现。
- `WhiteboardBackground` 随内容引用按值携带页主题；栈只在渲染期间借用来源，不跨页保存指针。底色与纹理来源无界。
- 来源修订：底色修订随 RGB 变化，纹理修订随纹理种类和底色的明暗类别变化。任一来源修订变化都整帧重合成；视口位移不改变修订。
- 绘制线程是唯一的背景绘制者。UI 层只发布页主题与页快照，不绘制画布背景，不接收视口。

#### 3.2 合成顺序

- `CompositeFinalRegions` 的顺序固定：解析墨迹（含概览占位）得到透明墨迹 → 调试板 under → 背景栈 under pass → 清屏碎裂与激光 → 上层（从下向上为形状编辑、光标、控件）。背景栈从最靠近墨迹的来源开始垫：先纹理，后底色。
- under 混合是预乘的 `out = dst + (1 − dst.a) × src`，不幂等。每个来源只写脏区与画布的交集，并以 scissor 约束像素；重画某个区域前必须先恢复该区域的墨迹解析结果。底色不透明，垫完之后画布像素不透明。
- 橡皮与 Retain 只作用于墨迹。背景不进入 L2／L1／L0、历史、热前像、合成缓存和页面概览。
- DComp 画布链与手动链的 `cleanCanvas` 遵守同一合同。纯色与纹理按脏区解析绘制，不建常驻背景缓存池。
- 背景栈任一来源绘制失败时 `CompositeFinalRegions` 返回失败。

#### 3.3 视觉常量与相位

- 常量的唯一来源是 `Draw3.WhiteboardPattern.h`：间距 24 DIP，点半径 1 DIP，线宽 1 DIP，α 0.18；`IsLightWhiteboardBackground`（`299R + 587G + 114B > 128000`）为浅色时用黑，否则用白。按 DPI 缩放，`step = 24 × dpiScale` 像素；`dpiScale` 非有限或不在 `[0.5, 8]` 时不画纹理。修改常量必须同步主题预览的 `DrawThemePattern`。
- 相位 `phase = ((W/2 − viewport.x) mod step, (H/2 − viewport.y) mod step)`，W、H 是画布像素尺寸，视口 `(0,0)` 时格点以画布中心对称。必须用 `double` 做 `fmod`，负值补 `step`，并吸收舍入到 `step` 的情形。格点按序号 `phase + k × step` 直接计算，禁止累加。
- 主栏主题预览不变：仍调用 `DrawThemePattern`（70×70 DIP 内 3×3 中心对称），不随视口。

#### 3.4 白板链选路

白板链与桌面透明后端分开探测。性能页“白板呈现方式”重启生效。自动和 DirectComposition 采用相同选路，Win8+ 手选 DirectComposition 回退时在画布初始化信息中提示，Win7 手选时在设置行上方提示。手动合成跳过白板 DComp 探测，直接以普通窗口尝试 Sequential。

| 环境（选路结果） | 窗口 | 交换链 | waitable | 相位来源 | 上层合成 | 平移 |
| --- | --- | --- | --- | --- | --- | --- |
| Win8+，DComp 可用（`Composition`） | 带 `WS_EX_NOREDIRECTIONBITMAP` | composition 链，`B8G8R8A8_UNORM`、`FLIP_SEQUENTIAL`、2 缓冲、`DXGI_SCALING_STRETCH`、alpha `IGNORE` | 沿用画布 waitable 策略，只约束画布 | `IDCompositionDevice::GetFrameStatistics` | DComp 子 visual | 滚动矩形增量 |
| Win8+，DComp 不可用或失败，或手动合成的 Sequential 失败（`HwndFlip`） | 不带该样式 | HWND 链，`FLIP_SEQUENTIAL`、2 缓冲、`DXGI_SCALING_NONE`、alpha `IGNORE` | 无 | DWM 合成时序 | 手动合成，`cleanCanvas` 常驻 | 整帧 |
| Win7，或 Win8+ 选择手动合成（`Win7Sequential`） | 普通 | HWND 链，`SEQUENTIAL`、单缓冲、`DXGI_SCALING_STRETCH`、alpha `UNSPECIFIED` | 无 | Aero 用 DWM 合成时序；Basic 没有 DWM 合成，只按帧节拍 | 手动合成，`cleanCanvas` 常驻 | 整帧 |
| 以上都失败（`Unavailable`） | — | — | — | — | — | 留在原环境并提示 |

- 带 `WS_EX_NOREDIRECTIONBITMAP` 的窗口只尝试 composition 链，失败时返回 `RecreateWithoutRedirectionStyle`，由产品换窗（首次进入见“独立白板窗口与环境切换”3.7，运行期见“运行期重建白板窗口”）。普通窗口在 Win8+ 上按设置选择 HWND flip 或 Sequential，Sequential 失败还会尝试 HWND flip。Win7 的 Sequential 失败返回 `Unavailable`。运行期 DComp 故障换窗仍走 HWND flip。
- 白板目标是 `TargetPresentationKind::OpaqueWindow`，只有主画布输出，没有辅助选择输出，不建辅助 presenter、ULW DIB、staging 与异步读回。白板会话纳入每目标会话管理、DComp 退休、设备恢复与表面字节计量。
- 手动链（HWND flip、Win7）：`cleanCanvas` 在白板期间常驻，离开白板即释放。新旧均可见且边界、容量与像素对齐方式不变的块，在调试框关闭且备用纹理历史完整时，按本次非空的局部损伤平移到输出坐标。其余变化（含整块光栅、未受理补画、拒收重试与重建，以及局部损伤全在客户区外）取新旧可见外框。与画布损伤合并后，每次提交先从 `cleanCanvas` 恢复实际提交的区域，再按显示顺序混合所有相交的可见块，包括未重画的块。光标移到半透明控件下时复用控件纹理，控件收起时重放露出的光标。延迟提交的层仍取已提交版本。平移整帧，不用滚动矩形。
- HWND flip 的两个缓冲各自累计欠更新区域：每帧的损伤并入两个缓冲的待补集合，实际提交的是当前缓冲累计的全部区域；只有提交成功才清空当前缓冲的累计并轮换，被遮挡或被拒收时两份都保留。Resize 后清除旧尺寸的损伤并要求整帧。
- 上屏证据按 draw3-integration.md 的矩阵判定：DComp、HWND flip、Win7 Aero 要求可见、非最小化、显示后的完整帧 `S_OK` 与 `DwmFlush` 成功；Win7 Basic 不做 DWM flush。
- 本期不引入 `IDCompositionVirtualSurface`：底色与规则纹理已能按脏区解析绘制，DComp 画布链可复用滚动区域。等媒体背景来源产生独立瓦片驻留需求后再按实测评估。

#### 3.5 平移

- 图案对整数视口平移逐像素不变（解析抗锯齿，见 cpu-gpu-contracts.md）。DComp 路径下开启点阵或网格时平移仍用滚动矩形与增量呈现，露出的条带按世界坐标重画背景与墨迹，和平移复用的部分逐像素拼接；滚动帧占比不因图案下降。
- HWND flip 回退与 Win7 链只保证像素正确，不断言滚动增量。

### 4. Validation & Error Matrix

| 条件 | 必须行为 | 证据 |
| --- | --- | --- |
| 桌面、PPT | 栈为空，画布真透明，零背景像素 | `TestBackgroundStackUnder`、`TestCanvasFrameTraits` |
| 白板空白主题 | 只垫底色 | `TestBackgroundStackUnder` |
| 橡皮、荧光笔、冷页概览占位 | 橡皮露出背景；荧光笔与占位保持在不透明背景之上的混合结果 | `--draw3-whiteboard-window-test`：`eraser exposes background; highlighter and cold overview remain over opaque background` |
| 主题底色、纹理种类或明暗类别变化 | 来源修订变化，整帧重画 | `TestBackgroundStackUnder` |
| 三路建链 | 实际链的格式、缓冲数、缩放、alpha 与 waitable 符合选路表 | `opaque chain format, buffers, scaling and waitable contract`；`WhiteboardRouteCreationFailures` |
| 注入 DComp 建链失败 | 请求普通窗口 | `injected DComp failure requests plain HWND` |
| DComp 平移（三种图案） | 整数视口平移可滚动；只有 DComp 的移动帧带滚动矩形；图案不降低滚动帧占比 | `integer viewport translation is scrollable at each limit`、`only DComp moving frames submit a scroll rectangle`、`pattern retains DComp scroll frame ratio` |
| 滚动复用加露出条带 | 轮换回来的交换链表面与同一视口的完整重画逐像素相等（正负奇数偏移、分数 DPI、极限视口、Resize） | 同一自检的逐帧读回比较 |
| 拖动、惯性、停稳、冷翻页 | 网格与墨迹不相滑 | `restored marker stays on same world grid line through drag, coast, settle and page flip` |
| HWND flip 静止视口下连续局部脏区 | 更新保持局部；第三笔补丁包含上一缓冲欠的区域 | `stationary flip keeps canvas updates partial`、`third flip patch includes prior buffer damage` |

### 5. Good / Base / Bad Cases

- Good：平移时背景与墨迹在同一帧移动；DComp 下网格开启仍只补画露出的条带。
- Base：空白主题只有底色；桌面与 PPT 没有背景像素。
- Bad：不恢复墨迹解析结果就再垫一次背景（纹理 α 叠加变深）；把背景烘进 L2 或概览；在 HWND flip 链上只提交本帧脏区而不补另一缓冲欠的区域；为纯色或网格建常驻缓存池。

### 6. Tests Required

- `InkeysHeadlessTests.exe --no-window`：`TestBackgroundStackUnder`（顺序与脏区调用）、`TestAnalyticPatternTranslation`（CPU 参考下多 DPI、多偏移的平移不变性）、`TestWhiteboardPatternGeometry`、`TestCanvasFrameTraits`、`WhiteboardRouteCreationFailures`、`NextEnvironmentTargetCommitsOrRollsBack`。
- `Inkeys.exe --draw3-whiteboard-window-test`：DComp、HWND flip、Win7 sequential 三路都执行；上表的命名检查；18 种（三档 DPI × 两种底色 × 三种纹理）Draw3 截图输出。
- 回归：`Inkeys.exe --draw3-whiteboard-pattern-test`、`--draw3-whiteboard-storage-test`、`--draw3-pan-scroll-swapchain-test`、`--draw3-cold-flip-benchmark`、`--draw3-layers-test`。
- 完整 `InkeysRepo.sln` `Debug|ARM64` 构建。Win7 Aero 与 Basic 的实际选路、HWND flip 与 Win7 链的实机观感属实机项。

### 7. Wrong vs Correct

Wrong：`背景由另一个窗口、另一个线程按采样到的视口重画`（两窗口、两线程、两设备，平移时背景滞后于墨迹）。

Correct：`解析墨迹 → 同一渲染目标上按同一视口垫背景栈（脏区内）→ 碎裂与激光 → 上层 → 一次呈现`。

## 场景：白板控件层、D10 布局与外观（2026-12-04）

来源：任务 `12-02-step3-s5-whiteboard-controls`（S5d-2、S5e 及其修复轮），父任务决定 D1、D2、D10、D12、D15；裁定与实跑记录见该任务 `research/acceptance.md`。层表、预算与提交见 [draw3-integration.md](draw3-integration.md) 的“分层合成”；控件区的接触路由见 [ui-pointer-session.md](ui-pointer-session.md) 的“白板控件的接触路由”；多实例主内容输入见 [ui3-layers.md](ui3-layers.md) §4.2。S5f-2b（路由异常与故障按实例记录）不在本节。

### 1. Scope / Trigger

修改白板控件宿主的生命周期或批次接线、控件层的块划分与命中受理、D10 布局与贴底常量、白板实例的主题／透明度／尺寸来源、白板翻页的小尺寸或“更多”菜单尺寸、白板小尺寸悬停提示的计时，或 `--draw3-whiteboard-window-test` 的控件阶段时适用。

### 2. Signatures

- `Draw3::WhiteboardControlsHost`（`Inkeys/Inkeys/Drawing/Draw3/Draw3.WhiteboardControlsHost.{h,cpp}`）：生命周期 `Freeze`、`Resume`、`Unregister`、`Withdraw`、`Invalidate`；批次 `Changed`、`Prepare`、`BeginBatch`、`Paint(index, dc, generation)`、`DrawEnded`、`Accept`、`Discard(restage)`；命中 `InstanceHit(client) -> 0|1 主栏|2 左翻页|3 右翻页`、`AcceptedHitVersion`、`AcceptedLayerRevision`、`VisibleHitVersion(displayed)`；输入 `RegisterInput`、`UnregisterInput`、`UpdateMouseLighting`。内部持有 `BarInstancePolicy::Whiteboard()` 的 `BarUISetClass` 与 `PageControl::WhiteboardPages`（左右两个 `BarPageSurface`）。
- 控制器接线（`Draw3.DrawingController.cpp`）：`stageControls(nowMs)`、`syncControlsCommit(canvasPresented, upperPresented)`、`setControlsFrozen(bool)`（经 `EnvironmentDrawState` 交给 `Draw3.Host.cpp` 的事务步骤）、`invalidateControls`；宿主按 `observer_.whiteboardControlsRegistration` 的登记期创建与销毁。
- 层块：`Layers::LayerTile::{mainBarHitVersion, mainBarBody}`（`Draw3.PresentationLayers.h`）；`LayerTable::CommittedWhiteboardBarOnScreen(origin)`、`ShapeEditorLayer::BarObstacleOnScreen`。
- 主栏外部帧（`UI/Bar/Bar.RenderLoop.cpp`、`Bar.Main.cppm`）：`BarUISetClass::{RenderExternalFrame(context, block, interval, HostedBarFrame*), PendingExternalFrameHits, CompleteExternalFrame, AcceptExternalHits(hits, translation, clientOrigin, dpi), WithdrawExternalHits, ExternalNextDue, ExternalPanelMask, SyncHostedStyle}`；`Bar::HostedBarFrame{body, bounds, translation, style, sizeMode, uiScale, settleAnimations, finalFrame, paint, …}`。
- 翻页（`UI/PageControl/PageControl.cpp`）：`WhiteboardPages::{Prepare(side, body, scale, sizeMode, now, clientOrigin, settle), Draw, DrawEnded, Accept, Withdraw, Discard, Invoke, HitTest, NavigationHit}`；内部 `BarPageSurface::{FreezeHitLayout, AcceptHitLayout, WithdrawHitLayout}`。
- 布局（`UI/Bar/Bar.SurfaceLayout.cppm`）：`ResolveWhiteboardControlsLayout(client, mainContent, mode, dpiScale, uiScale) -> WhiteboardControlsLayout{mainBar, leftPager, rightPager, showRightPager}`、`WhiteboardDockedBodyBounds`、`WhiteboardStrokeBounds`；常量 `BarWhiteboardBottomInsetDip = 5`（`Bar.BottomDock.cppm`）、`ButtonGapDip = 5`（`UI3.Metrics.cppm`）、`PageControlGapDip = ButtonGapDip`（`PageControl.cppm`）。
- 主题：`UI3::SetThemeStyleSource(ThemeStyleState*)`、`UI3::ScopedThemeStyle`（`UI3.Theme.{cppm,cpp}`）。

### 3. Contracts

#### 3.1 块划分与批次

- 控件层是 `WholeBatch`：一块放主栏实例（本体、弹出面板、提示、取色器画在同一块，沿用原绘制顺序与 `COPY` 擦除，外框取并集）；左、右翻页各一块。右翻页隐藏时只有两块。首块另带 `mainBarHitVersion` 与 `mainBarBody`（主栏本体的客户区范围），形状编辑的避让障碍只读 `mainBarBody`，不读并集外框。
- `Prepare` 只登记待画块并置层时钟，以独立准入信号 `PresentationLayer::advanceRequested` 申请批次（不预标 `redraw`）：`LayerChanged` 在它为真时为真，`UpdateSleepFrames` 视其为活动，`beginControlsBatch` 条件为 `advanceRequested || 有脏块`。信号在 `BeginBatch` 首行（冻结判断之前）、`stageControls` 冻结/最小化分支、`Prepare` 冻结分支、隐藏（选区 ULW）取消处清除；`BeginBatch` 未成批时保留到下一轮重试，取消候选不清它。到期时 `BeginBatch` 才把主栏外部帧与两侧翻页各推进一次、确定包络，再**三块各自**判定是否重画与块局部损伤（`LayerTile::partial`／`damage`）：主栏取宿主外部帧经 UI3 表面帧管线（`ui3-layers.md` §7.1）给出的 `HostedBarFrame::damage`（无计划时为空、非整块）；翻页取 `WhiteboardPages::Plan(side, settleAnimations, debug, &final)`：两侧翻页场景各自内置 UI3 表面帧管线（与 PPT 翻页窗口同一 `BarPageSurface` 管线，声明 `ownsDebugOverlay`、无保活像素），定格帧 `RequireFull`，其余由 `TakeFrameFacts → Classify` 分类，出帧时 `BeginFramePlan → ResolveBusiness → ResolvePresent` 给出块局部损伤、整块位（跟踪器解析整块或空损伤兜底）与修订号，不出帧时为空、非整块；宿主不再写“动画中无登记即整块”之类的规则。主栏动画不连带重画翻页，翻页加载转圈不连带重画主栏。每轮只推进一次，不跨轮按块重放同一版本；`SnapshotTiles` 不用于白板控件。
- 主栏块按光栅确认（`ui3-layers.md` §7.1 的 Draw3 五条合同）：`DrawEnded(0, hr)` 成功受理本帧计划、失败拒收；块无需光栅时 Draw3 以 `controlsDrawEnded(j, S_FALSE)` 告知宿主，主栏外部帧**立即**按空批次收尾（`CompleteExternalFrame(S_OK, false, rasterized = false)`：推进登记表、末帧锁存与休眠，不调用 `NotifyExternalEndDraw`）；光栅前取消、层表拒收、准备或容量失败经 `Discard` 按 `E_FAIL` 拒收。三块都无需光栅的批次仍因 `mainBarHitVersion` 变化而提交，命中在层表受理时发布并排下一帧。
- 翻页块同样按光栅确认：`WhiteboardPages::DrawEnded(side, hr)` 在有打开的计划时，成功（含 `S_FALSE` 的空计划）先 `SurfacePresentDecision::CompleteAttempt(成功)` 再 `Accept(修订)`；失败或“有像素却未光栅”拒收（整块重试）；没有打开的计划时只通知外部目标、无其他副作用。`Accept(side)`（层表受理）只提交命中与面板几何（`AcceptBatchHitLayout`），不确认登记表与损伤；`Discard(side)` 拒收打开的计划；`Withdraw(side)` 作废在途计划并 `RequireFull`（再次显示的首帧整块）；`ReleaseDeviceResources` 作废在途计划。`NextDue(side)` 在管线仍有出帧需求（整块重试、开帧后提出的整块、末帧）时返回当前时刻，宿主受理后据此排下一批。
- 调试框：红框 = 该块纹理**实际重画**的范围（Draw3 光栅时随纹理内容记下 `SurfaceContent::mark`：整块退化为整块，历史合并为并集；局部重画后变小是预期）。DComp 光栅时把框画进纹理，手动合成在合成时按当前纹理的 `mark` 画框，两条路径一致。没有光栅的块保留上一次的框（与桌面主栏、PPT 翻页各为独立窗口时一样，不因相邻块重画而擦除），末帧重涂为绿框；蓝框沿纹理容量。宿主报告的 `debug.damage` 只参与变化判定（末帧无新损伤时作为重涂范围）。三块的末帧各自取自己管线的锁存（Q-D3 A）：主栏块取 `HostedBarFrame::finalFrame`，翻页块取本块 `Plan` 给出的末帧（定格帧、末帧锁存待呈现或本帧无活动）；各块报告本批损伤，无光栅时沿用该块已提交的框，宿主不自记框、不做联合末帧判定（宿主图与翻页场景都声明 `ownsDebugOverlay`，管线不出框）。调试开启时各块绿框出现的时机可以不同。
- 状态指示器只附着在主按钮上（策略 `showMainButton`）：白板没有主按钮，不显示；指示状态保留在全局队列，回到桌面主栏后再出现。
- 白板主栏块在绘制属性打开时合并一次反向回弹的局部四边，加按钮锚点后统一向外取整。客户区、缩放、块原点、容量和回收期限以受理为准。新倍率只影响候选，拒收后切回原倍率仍使用最后受理的基准。
- DComp 主栏预绘必须和已受理表面分离。换下的同规格表面受理后才可备用。取消的独立候选可归还备用槽。明确未调用 `Commit` 的拒收可复用独立存储，重建视觉树时整块重画。实际 `Commit` 失败或设备换代不沿用这条捷径。`INKEYS_WHITEBOARD_PACING=1` 下用 `WhiteboardBarRaster` 和 `WhiteboardBarSurface` 的设备代次、表面编号、用途及受理事件核对轮换。两张同规格表面可能分别承担当前显示和预绘。
- 块有未受理的光栅（预绘候选被取消或拒收）时，Draw3 即使本批没有新损伤也强制重画该块（`RasterCarryPending`），手动合成同时把它计入输出损伤；否则 UI 侧已按光栅确认的损伤会在屏上丢失。
- 状态变化批次（解冻首批、样式变化、面板收起、右翻页撤下、菜单变化）用 `withdrawingHit` 保留旧命中退出语义。白板控件有推进需求即准入。连续动画按界面 30／60 FPS 的绝对期限调度，按真实经过的时间推进。DComp 画布轮次先提交墨迹，再单独提交控件；层表需要整树重建时（如上次提交被拒）不拆分，控件随画布整批受理。手动合成在呈现前准备控件，与画布一起提交。画布未到期时沿用仅上层轮次。
- 渲染图由绘制线程独占；交互 worker 只发布不可变 CPU 快照，绘制线程在锁外光栅化。
- 受理后用 `ExternalNextDue()` 与两侧翻页的下一期限写入控件层时钟；都没有期限时层休眠。
- 块容量：主栏块按桌面主栏视口规则（`CapacityPolicy::Viewport`）——外部帧在测量前先 `SyncMainBarPanelInheritance`，再调用与桌面共用的 `PredictMainBarAnimationEnvelope(..., desktop = nullptr)`，`HostedBarFrame::reserve` = `bounds` ∪ 预测包络（仅动画中），`animating` = 活动且非 settle；宿主把 `reserve` 的尺寸写入 `capacityReserve`，动画中只扩，末帧贴合 `bounds`。翻页块用 `Dynamic`。

#### 3.1a 白板光照域

- 白板主栏、白板翻页、白板形状编辑器构成独立的**白板光照域**（`UI3::LightingDomain::Whiteboard`），与桌面域互不借用光源。宿主在批次**受理**（`Accept`）后把该批主栏光照（`HostedBarFrame::lighting`，布局坐标）加上已受理的平移与客户区原点换算到屏幕，`PublishSharedLighting(…, Whiteboard)`——未受理的候选光照不会被翻页与编辑器读到，翻页比主栏晚一批取光；控件撤下（`Withdraw`）或冻结、注销（`Freeze`）时发布空光照清场。
- 白板翻页 `SetSharedLightingDomain(Whiteboard)` 后订阅；形状编辑器两域都订阅，但只有所在目标的域（白板窗口 = 白板域）会唤醒它。
- 主光：白板主栏没有主按钮（实例策略 `showMainButton = false`），主光只落在当前工具对应的按钮上，不借隐藏的布局锚点主按钮；工具按钮恒在主栏固定段内，不设回退。点光跟随已提交控件块（主栏与两侧翻页）并集外扩光半径范围内的鼠标，接触中（按着拖动）的样本不跟随也不恢复；画布活动每次开始（起点计数变化：笔、触摸、鼠标任一物理接触）即熄灭，之后指针进入主栏或翻页才恢复（`WhiteboardControlsHost::CanvasContactStarted` + `UI3::PointLightContactGate`，与桌面主栏同一规则，不含 Win32 宽限计时）。

#### 3.2 命中只在整批受理时发布

- `EndDraw` 成功只说明画完。主栏命中候选（`PendingExternalFrameHits`）与翻页候选（`FreezeHitLayout`）随批次保存，只有控件层已提交修订推进、`syncControlsCommit` 调用 `Accept` 时才经 `AcceptExternalHits`、`AcceptHitLayout` 发布，同时记下层修订与实例命中版本这一对值。
- 层拒收或准备失败时 `Discard(false)` 丢弃候选，旧的已受理命中保留；作废的候选永不发布。迟到的旧版本被 `AcceptExternalHits` 忽略。
- 路由查询要求“已受理的层修订等于当前已提交修订，且首块的 `mainBarHitVersion` 等于已受理版本”；不满足时不认领，原命中区域在新版本受理前拒收到终态，不交给画布。“控件已绘制”从不当作系统实际命中。
- 进入白板时候选窗口上的控件像素可以先画好，命中随 T5b 开放（环境事务进行中不受理）。

#### 3.3 生命周期

- 宿主按白板登记期创建；注销要等交互 worker 确认取消（`Unregister()` 返回 false 时下一轮重试，析构时 `WaitForUnregister`）。
- **T0**：离开白板的 `CloseAdmission` 步骤调用 `setControlsFrozen(true)`：注销控件输入、丢弃候选、收起翻页菜单、冻结并注销交互邮箱；worker 未确认前事务等待。
- **T5b**：`releaseContentTextures` 在旧呈现会话退休的同一时刻调用 `controlsHost->Withdraw()`，清空主栏实例命中与两侧翻页命中，宿主进入停放状态。之后原按钮坐标的实例级查询必须未命中。
- **还原**：T2／T3 的控件层为空（停放期间 `setControlsFrozen(false)` 不解冻），不合成冻结前的旧块；事务结束后 `stageControls` 解冻，新 worker 发布首版快照后，T5b 之后的首批把所有在途动画直接落到终值，受理后休眠。离开事务回滚时同样从首批终值开始。
- **运行期换窗、设备丢失、Resize**：按目标代次或恢复路径调用 `invalidateControls`，丢弃候选、释放设备资源、重新登记输入，按新层代次整批重建；交互实例与其运行状态保留。白板窗口最小化（iconic）时控件层为空。

#### 3.4 D10 布局

- 每批按客户区尺寸、主栏本体尺寸、尺寸档、DPI 与 UI 倍率计算，不随画布平移。UI 倍率与桌面主栏同源（DPI 或任务栏基准 × `UI.Bar.Zoom2`，钳到 [0.5, 2]）。
- 主栏无主按钮、不可拖动、不可停靠；`x = (clientW − W) / 2`。左右翻页贴左下、右下，侧边距 `round(5 × uiScale)`。
- 重叠判据是“间距小于 `gap`”（`gap = round(ButtonGapDip × uiScale)`），不是矩形相交：`x < leftPager.right + gap` 时隐藏右翻页并令 `x = leftPager.right + gap`，主栏允许越过客户区右边、不夹回；否则只有 `x + W + gap ≤ rightPager.left` 时才显示右翻页。
- 贴底：主栏本体的描边外沿下沿 = 客户区底边 − `round(BarWhiteboardBottomInsetDip × dpiScale)`；翻页可见描边外沿下沿 = 客户区底边 − `round(ButtonGapDip × dpiScale)`。两者都是 5 屏幕 DIP（按真实 DPI，不乘 UI 倍率），底边对齐。纵向包络直接在像素域从整数底线求（`WhiteboardDockedBodyBounds`），阴影、柔光与抗锯齿留白只进入块外框，不参与贴底。
- 弹出面板沿用相对本体的姿态，与本体一起整组平移。

#### 3.5 主题、透明度与尺寸

- 进程主题来源（`UI3.Theme.cpp` 的 `themeStyleSource`）只由桌面实例绑定（`Bar.Initialization.cpp`，仅 `GdiCompatibleBitmap` 目标）；外部实例不得改绑它。
- 白板实例用 `SyncHostedStyle()` 从桌面实例取同一组请求值（深浅色、常驻背景透明度、内容透明度、尺寸档），随不可变快照传入；每批在 `ScopedThemeStyle`（线程局部覆盖）内绘制主栏与两侧翻页，三块使用同一份值。桌面实例在白板期间停放、不再更新“已应用值”，因此白板侧不能读进程来源的已应用值。共享配置变化经 `NotifyHostedBarInputsChanged()` 推进修订并唤醒 worker 重新发布。

#### 3.6 小尺寸

- 白板翻页按当批 `BarSizeMode` 使用小尺寸度量（宽高、D10 退让、按钮排布与 PPT 小尺寸翻页相同）。
- **“更多”菜单与主题面板在大小两档都用标准尺寸**（1×4 菜单行、2×2 主题按钮），小尺寸下只随“更多”按钮中心水平平移，不缩放（`Bar.Scene.cpp` 以 `LargeMenuBounds`、`LargeThemeBounds`、`LargeThemeAnchor` 加平移量）。这是用户纠正后的规则：不得给弹层乘小尺寸缩放比。

#### 3.7 小尺寸悬停提示

- 白板实例的提示期限由 Draw3 绘制线程推进：宿主用已受理布局命中鼠标样本、交给主栏 worker，worker 发布含悬停目标的快照；渲染图建立 500 ms 期限并记入 `externalHintDeadline_`，受理时经 `ExternalNextDue()` 写入控件层时钟，到期后准备含提示的新批次。不使用桌面窗口定时器（`PublishBarHoverHintDeadline` 只用于桌面实例），到期时也不再唤醒 worker。
- 布局时间轴（主栏批次或几何面板时间轴）仍在运行时提示计时暂缓；这期间即使当帧没有属性变化，宿主帧也要续帧，直到门禁解除、计时开始，不能提前休眠。

#### 3.8 “更多”菜单动作

- 关闭 → `NotifyWhiteboardWindowCloseRequested()`，最小化 → `NotifyWhiteboardWindowViewRequested(true)`，都进入 S4 的环境切换事务；主题 → 控制器的 `SetWhiteboardTheme` 画布命令，携带页身份与 `requireSceneMatch`。翻页动作绑定已受理批次的页代次与页号。

#### 3.9 主栏实例的工具读取与白板按钮（2026-12-14）

- 桌面栏、白板栏、组件页预览是三个独立的 `BarUISetClass`，按钮列表各一份，只共用组件顺序配置。工具高亮一律经 `GetBarWorkspaceStateModeSnapshot(policy.TrimForWhiteboard())` 读取实例所属工作区：白板栏读白板工作区；桌面栏读已提交的非白板工作区（否则取目标工作区，再否则 `CurrentPrimaryWorkspace()`）；该工作区是实时工作区时读实时值，否则读 `workspaceStateModes` 记忆，从未进入过时取与 `RestoreWorkspaceStateModeLocked` 相同的默认值（白板软笔、其余选择）。进出白板的交接期两边都不借用对方的实时工具。新增主栏读取点不得再用 `GetStateModeSnapshot()`/`GetCommittedStateModeSnapshot()` 投影按钮状态（桌面栏有限变更 `CurrentUi3FiniteMutation()` 期间除外）。
- 白板按钮按实例固定语义（`ResolveBarWhiteboardButtonActionFor`）：桌面栏只进入/恢复，白板已请求或进入中再按为 None；白板栏只退出，退出已请求后再按为 None。失败回滚的取消（`requested && failureRevision`）两边都保留。跨实例防连击由进程级 `WhiteboardRequestGuard()` 负责：只有解析为 Open/Close/Restore 的按下才计时（None 不占窗口），窗口取 `BarToggleMergeWindow`（300 ms）与系统 `GetDoubleClickTime()` 的较大者，早于已记录时刻的采样视为窗口内；记录（时间、来源实例、按下位置）成组读写；失败取消不受窗口限制。对面实例在窗口内、落在那一击附近（取系统双击矩形与 4 倍拖动阈值的较大者）的主按钮按下一律吞掉，不产生任何按钮语义（如退出后第二击落到桌面栏“定格”）。白板窗口每次进入都新建白板栏，“选择/拖动”与白板按钮的首帧内容在 `PresetInitialization` 按实例策略给出（白板栏即“拖动”“关闭白板”），不从桌面内容过渡。桌面栏在涉及白板的交接期优先读已属于非白板工作区的实时工具；渲染帧用 `GetBarWorkspaceStateSnapshot` 同时取场景与工具。
- 白板栏的面板顺序代次（`panelLayoutRevisions`）以交互 owner 为准：交互对象不持有已提交面板布局（发布时直读配置），由 `PublishedPanelRevisions` 按上次发布的列表逐项递增，经 `BarExternalSnapshot::panelRevisions` 交给渲染对象原样采用。渲染对象不得自行递增：形状面板的按下校验 `PressOrderIsCurrent` 同时比对呈现帧代次（来自渲染对象）与交互对象自身代次，两侧不同源会让图形类别点击和长按固定全部失效（2026-12-15 修正）。
- 白板 worker 的 `Poll` 只在消费了输入（或首帧、共享配置变更、面板请求）时发布快照；由期限推进、没有对应输入的结果（`TickMainInteractionInput` 里图形类别长按到期固定、进度环出现）以“tick 前后 `frameSignals.wait` 代次是否变化”判定，变化即补发一次快照并唤醒宿主。否则渲染对象看不到已提交的长按，进度环停在满格、要等抬起才选中（桌面栏直接读实时状态，无此问题）。新增期限驱动的状态变更必须调用 `UpdateRendering` 才会被补发。
- 长按进度环的淡入淡出相位只归渲染对象：worker 的 `HoldProgressState` 只在按下 `Start` 时变化、从不推进透明度，快照以 `geometryHoldSerial` 标识一次长按，渲染对象仅在序号变化时采用 worker 的计时，同一次长按内保留自己的副本。整份覆盖会把透明度清零（满格提交时进度环直接消失而非淡出、按住移动时重新淡入）。

### 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 控件层提交被拒或准备失败 | 候选丢弃，旧命中保留，重试一个新批次 |
| 主栏面板运动 | 首帧按轨迹预约绘制块。客户区四边能容纳轨迹才沿用原点，物理纹理按宽高独立复用。空轨迹不继承旧块，隐藏主按钮只参与定位。 |
| 主栏休眠末帧 | 收紧绘制块。受理后才为达到回收门槛的纹理设置 5 秒期限，同尺寸刷新不延期，维护被拒保留已到期状态。 |
| 翻页更多与主栏二级面板交替打开 | 以当前注册下的最新序号和 worker 确认为准。撤销旧面板的捕获，旧指针抬起不得提交笔宽。撤回属性让位立即切换到双按钮，3 秒后按当前历史结算。 |
| 连续移动光斑 | 只合并无命中、无捕获的连续追光，沿用上次开帧的时钟。进入、离开、捕获及到期业务保留原调度。 |
| T5b 离开白板 | 实例命中与两侧翻页命中清空，原坐标查询未命中 |
| 还原 T2／T3 | 控件层为空，不合成冻结版本 |
| T5b 后首批 | 动画直接为终值，一个批次后休眠 |
| 展开面板 | 形状编辑障碍仍等于本体，不是并集外框 |
| 左侧间距恰为 `gap` ／ 少 1 像素 | 不退让 ／ 隐藏右翻页并贴左 |
| 极窄客户区 | 主栏贴左翻页右侧，右端越界，不夹回 |
| 白板中改主题或透明度 | 主栏与两侧翻页同一批次使用同一组值 |
| 小尺寸 | 翻页为小尺寸；“更多”菜单与主题面板为标准尺寸，只水平平移 |
| “更多”菜单、主题面板与翻页栏的间隙 | 同主栏属性窗 `attachedGap`：大尺寸 10、小尺寸 5 DIP（2026-12-15）；大尺寸基准框底边 -10，小尺寸按两档差值下移，主题分割线相对主题框上沿 |
| 小尺寸悬停静止在按钮上、布局动画未结束 | 续帧到门禁解除，500 ms 后提示出现 |

### 5. Good / Base / Bad Cases

- Good：面板展开时绘制块稳定，各物理缓冲从自己上次绘制的修订合并损伤。历史断档时整块重绘。命中随该批受理，形状编辑仍只避让本体。
- Base：控件静止时层休眠，墨迹按自己的节奏提交。
- Bad：在 `EndDraw` 回执时发布命中；把翻页菜单在小尺寸下按比例缩小；白板实例读进程主题来源的已应用值；为提示到期在桌面窗口上设定时器。

### 6. Tests Required

- `InkeysHeadlessTests.exe --no-window`：`whiteboard_ui_tests.cpp` 的 `TestWhiteboardControlsLayout`（恰好 `gap`、少 1 像素、极窄窗口）、`TestWhiteboardLegacyOutlines`（常规／小尺寸 × 100%／150% 与旧版贴底坐标一致，含 1.2 倍 UI 的整数底线）、`TestCommittedWhiteboardBarObstacle`。
- `Inkeys.exe --ui3-host-offscreen-test`：`bar.batch.before-accept`、`accept-expanded`、`discard-keeps-presented`、`accept-folded`、`ignore-late`，`CheckFrozenPageHitLayout`，`CheckWhiteboardDevicePixels`（浅、深两组，硬件与 WARP）。
- `Inkeys.exe --draw3-whiteboard-window-test`：`rejected commit preserves hits and the retry advances a fresh batch`、`a rejected controls batch retries exactly once in either synchronization order`、`expanded toolbar avoids only the committed body and returns to sleep`、`More/Minimize withdraws committed controls and hits at T5b`（实例级查询由命中变为未命中）、`restore shows an empty controls layer at T3 and never composes a frozen control version`、`restore accepts the closed pager bounds and sleeps after one controls batch`、`leave rollback settles More and theme in its first accepted controls batch`、`visible body edges occur at the legacy screen coordinates`、`accepted appearance reaches final frame with matching hit layout`（浅／深 × 常规／小尺寸，输出整窗 PNG 到 `%TEMP%\Inkeys-WhiteboardWindowTest-<PID>\`）。
- 该自检显示真实的顶层白板窗口并尝试前台激活，不能在用户使用电脑时循环运行；需要重复运行时先与用户约定时间。
- “更多”菜单在小尺寸下保持标准尺寸：`--draw3-whiteboard-window-test` 外观阶段断言 `compact pager popup keeps the regular popup size`（与大尺寸弹层高度差 ≤ 1 DIP），并输出 `dark-compact-more`、`dark-compact-theme`、`light-regular-theme` 等 PNG 供抓图核对。

### 7. Wrong vs Correct

Wrong：`画完块 → EndDraw 成功 → 发布命中`；`冻结后保留已提交块，还原时先合成旧块再更新`；`小尺寸 → 弹层整体乘缩放比`。

Correct：`准入 → 推进一次并整批绘制 → 层提交受理 → 发布本批命中`；`T5b 撤下块与命中 → T2／T3 空层 → 解冻首批落终值`；`弹层保持标准尺寸，只随“更多”按钮水平平移`。

## S4 已知事项与未验证项（2026-12-03）

以下内容照实记录任务 `12-02-step3-s4-whiteboard-window` 验收时的状态，不代表合同放宽。

- **白板窗口里没有控件**：S4 完成时主栏、翻页与“更多”菜单尚未进入白板窗口。已由 S5 补上（文末“白板控件层、D10 布局与外观”）。
- **图案外观与旧 D2D 渲染的差异**（S4b 在删除 Freeze 之前采集；差异像素数／总像素数、最大通道差）：空白 0；点阵 100% 为 416／61440、maxDelta 12–13，150% 为 360／61440、maxDelta 6，200% 为 224／61440、maxDelta 6；网格 maxDelta ≤ 1。100% 下的点略深。对照图在任务 `research/pattern-compare.png`。主 Agent 判断可接受，留用户最终确认。删除 Freeze 后自检只保留 Draw3 截图输出，不再有双图统计。
- **往返后的栅格差异**：返回环境后的帧与“独立读取 UInk、按瓦片尺寸离屏重放”的结果严格相等，连续两次离开并返回同一页的两帧也逐像素相等。但实时帧与重放帧在墨迹边缘可能差 1 个灰度级（夹具上限 3 个像素、单通道 1 级，且差异必须能由同一份落盘几何按实时视口尺寸独立重现）。成因：实时落定按视口尺寸栅格化，冷恢复按 256×256 合成瓦片栅格化；顶点着色器按目标宽高换算位置，像素着色器用插值距离与 `fwidth` 求覆盖率，边缘像素可能量化到相邻的 8 位值。这是第3步之前就有的行为（白板冷翻页、平移补块、PPT 冷撤回），墨迹栅格算法没有改；第3步让离开并返回桌面或 PPT 也经历冷读。要完全一致需另开任务统一实时与重放的栅格目标。
- **窗口合同里设置窗口置顶类断言的环境敏感性**：`--window-contract-only` 中 `hidden setting attach to prepromoted root prepares ordering without show`、`visible selection setting immediately rises above both canvases on attach`、`owned setting reshow immediately stays above both canvases`、`root refresh preserves visible owned setting above both canvases`、`leave T5a keeps visible drawpad-owned setting above both canvases` 在验收机上随桌面环境时有时无，并曾与 `enter T5a keeps visible setting above whiteboard` 互相翻转。同一棵源码树在不同时刻结果不同，纯 Win32 最小实验在同一桌面上正常，原因未定位，结论是与代码无关，待用户确认。处理口径：门禁以这组为已知失败基线，其余断言不得新增失败；不得为此引入逐窗摆放或读回层级的做法。
- **偶发**：`--draw3-whiteboard-window-test` 的 `initialize or drain rotating buffers` 在机器负载下偶发失败，重跑通过，待加固。另：桌面上有其他窗口完全盖住测试窗口时（测试进程未能抢到前台），该段会稳定报 `sentinel remained occluded`（DXGI 判遮挡超 15 秒）；最小化其他窗口后重跑即通过（2026-12-10 实测）。
- **现状限制**：白板固定在主显示器；放映窗口若为置顶窗口，非置顶的白板可能被它盖住；放映在副屏时白板仍在主屏。
- **未实机验证**：Win7 Aero 与 Basic 的实际选路；HWND flip 回退与 Win7 链的观感；Win7 任务栏逐时点对照（冷启动、首次进入、后台、最小化、还原、关闭、再次进入）；Alt+Tab、Win 键、Win+D、任务栏切换与关闭、任务栏右键与 Shift＋右键窗口菜单；PPT 放映中进入与最小化；Explorer 重启；前台激活被系统拒绝时的表现；设置窗口在切换环境时保持可见、位置不变且在新画布之上；移动模式抓手光标与精确触控板拖动；真实设备上的运行期 DComp 故障（驱动重置、远程桌面切换）后的自动换窗、换窗期间的任务栏按钮数和失败通知的屏幕显示。

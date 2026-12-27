# Native Desktop Guidelines

本层主要覆盖 Inkeys/Inkeys.vcxproj 中的 Windows 桌面程序，并记录仓库内独立 Timeout Solution 的工程边界。证据等级沿用 [../index.md](../index.md)；现状、推断、待确认和历史/兼容路径不能互相替代。

**【直接确认】** 主程序编译 Idt* 业务协调与 Inkeys/Inkeys 下的 C++20 module；生产画布已由 IdtDrawpadFacade 和唯一 Draw3 Host 接管，旧 Draw2/键盘转译不参与编译。UI3 已是唯一悬浮栏入口；`IdtFloating` 与旧 `IdtWindow` 源码仅以工程 `None` 项暂存，不参与产品编译。

## 文档索引

- [directory-structure.md](directory-structure.md)：Solution、目录、文件归属与第三方边界。
- [testing.md](testing.md)：唯一的测试入口、标准流程、用例写法、标签、失败解读、批准与清理规则。写测试或验证改动前必读；每次运行测试前先用 `--board` 取得看板地址并发给用户。
- [build-and-compatibility.md](build-and-compatibility.md)：构建入口、Harness 发布边界、artifact 交接合同和 Windows 兼容约束。
- [cpp-conventions.md](cpp-conventions.md)：命名、模块、注释、共享状态和并发习惯。
- [rendering-and-ui.md](rendering-and-ui.md)：Win32、D3D11、D2D、GDI/EasyX、ImGui 的实际分工及Setting FreeType动态图集。
- [bar-theme-material.md](bar-theme-material.md)：Bar 颜色角色、整笔指示器、逐对象材质、完整收展过渡与阴影范围。
- [ppt-idle-fade.md](ppt-idle-fade.md)：PPT 闲置淡化三范围、背景/内容独立上限、主栏交互与附属面板保护。
- [bar-icons.md](bar-icons.md)：Bar SVG 图标设计语言、占位色着色、专属资源映射与 lint/预览流程。
- [setting-motion.md](setting-motion.md)：Setting页面入场、条件块、稳定正文轨道、开屏标题栏及resize/材质连续性。
- [whiteboard.md](whiteboard.md)：白板初版菜单、每页主题、按页存储与冷读撤回语义、底栏恢复合同；独立白板窗口、背景栈，以及白板控件层（主栏与翻页的整批绘制、命中受理、D10 布局与外观）。
- [canvas-pan.md](canvas-pan.md)：白板导航事件顺序、可靠释放、向量惯性与独立诊断开关。
- [canvas-pan-release-quality.md](canvas-pan-release-quality.md)：释放支持、Touch空间进展/停止年龄、boost与呈现速度分工。
- [ui3-layers.md](ui3-layers.md)：UI3 四层责任、`UI/UI3/` 模块表、依赖方向、帧目标/帧事务/输入接入的宿主合同、产品层引用约定与 UI3 日志规则。
- [ui3-render-diagnostics.md](ui3-render-diagnostics.md)：UI3 当前回调采样、限频聚合、非阻塞日志与无窗口验证边界。
- [input-and-ink.md](input-and-ink.md)：RTS、鼠标归一化、多点触控、墨迹合成和历史记录。
- [ui-pointer-session.md](ui-pointer-session.md)：Bar/PPT 私有 Raw Mouse、WM_TOUCH 来源会话、窗口外拖动与取消合同；白板控件的接触路由。
- [mouse-hook-and-autocollapse.md](mouse-hook-and-autocollapse.md)：有界鼠标 Hook、PPT 滚轮业务入口与独立 Inkeys3 自动收起策略。
- [keyboard-shortcuts.md](keyboard-shortcuts.md)：固定快捷键、按压归属、启动同步、条件画布命令与清空选择事务。
- [desktop-shortcuts.md](desktop-shortcuts.md)：桌面快捷方式名称、双开关保障、main.json 配置与设置 FIFO 合同。
- [plugin-host.md](plugin-host.md)：第三方插件的二进制接口、清单与目录、启用规则、生命周期与线程、故障隔离与会话记录、开发加载参数、设置页合同。
- [memory-resource-lifecycle.md](memory-resource-lifecycle.md)：Setting图片配方、Laser按工具持有、辅助ULW隐藏回执及隐藏UI资源退役合同。
- [errors-logging-and-resources.md](errors-logging-and-resources.md)：错误传播、日志、COM/DirectX/Win32 资源生命周期。
- [canvas-freeze-boundaries.md](canvas-freeze-boundaries.md)：Draw3 标准流隔离、PPT IoError 有限重试、橡皮 idle Move 握手与 Setting 隐藏输入会话。
- [configuration-i18n-and-assets.md](configuration-i18n-and-assets.md)：配置模式、二十语言映射、菜单排序与热切换、国际化生成链及字体资源归属。
- [settings-performance-and-drawing.md](settings-performance-and-drawing.md)：性能页、两套帧率、通用绘图每笔锁存和画布初始化信息合同。
- [settings-attention-notes.md](settings-attention-notes.md)：设置说明下的信息提示、响应式测高、文案分离与无窗口专项。
- [settings-component-editor.md](settings-component-editor.md)：设置组件页主栏编辑器：与实栏共享的内容编排、沙盒预览、UI3 拖放及落点、预乘合成与页面动效、组件库页面。
- [settings-navigation.md](settings-navigation.md)：设置页分类树、导航表（唯一数据源）、旧入口重定向、分组状态与空页约定。
- [settings-storage.md](settings-storage.md)：画布缓存设置（绘制·保存页，原“存储”页已隐藏）：档位与自定义容量、写回后立即发布到 Draw3、预留节位。
- [pen-haptics.md](pen-haptics.md)：笔触觉 Host 注入、设备绑定、UI3 接触凭据、失败回退与无窗口验证合同。
- [pen-width.md](pen-width.md)：画笔DIP、设备预设身份、显示上下文、连续输出与配置迁移合同。
- [draw3-integration.md](draw3-integration.md)：Draw3 外部 HWND、独立设备、输入所有权、生命周期和产品功能边界。
- [draw3-performance-diagnostics.md](draw3-performance-diagnostics.md)：Draw3 显式诊断开关、固定预算、真实输入/帧/GPU计量、最终进程握手和离线分析合同。
- [eraser-attributes.md](eraser-attributes.md)：UI3橡皮属性、全局尺寸/灵敏度、五入口事务及Clear回撤/重做合同。
- [shapes.md](shapes.md)：参数化图形、64字节图元、独立着色器、UInk 1.1 图形对象层合同。
- [uink-storage.md](uink-storage.md)：UInk 1.1 墨迹存储唯一权威合同：五层结构、写入格式与笔尖换算、按页追加、读取容错、足迹预算、`Module::UInk` 日志、白板/PPT/桌面服务与空闲整理。
- [palm-eraser.md](palm-eraser.md)：面积识别、10000系统DIP²回退、临时工具转换、并行/邻域、断触接续及设置实尺合同。
- [draw3-shaders.md](draw3-shaders.md)：Draw3 shader、资源 ID、FXC 预处理和透明像素约束。
- [draw3-cursors.md](draw3-cursors.md)：鼠标/笔类型选择、荧光笔独立预览与设备固定高亮、始终隐藏 Touch 与 Win7 生命周期边界。
- [single-instance-and-startup-handoff.md](single-instance-and-startup-handoff.md)：目录单实例、多开偏好、更新/重启与SuperTop连续占位交接。
- [startup-preview.md](startup-preview.md)：SuperTop 后三种启动效果、深浅/分层透明度、像素入场、真实进度、逻辑宽度缓存、Bar committed frame、alpha 交接与 Win7 合同。

PPT/WPS 的托管 COM 服务和原生边界另见 [../ppt-interop/index.md](../ppt-interop/index.md)。

## 开始修改前

1. 确认目标属于传统 Idt*、Inkeys.* module、设置窗口、UI3 Bar、IdtFloating、PPT 联动还是独立 Timeout。
2. 确认项目文件是否需要登记新源码、module、资源、shader 或 manifest。
3. 对渲染和输入修改，先画清窗口线程、渲染线程与共享状态的所有权。
4. 对配置修改，所有用户配置都在 `Inkeys/Config/main.json` 的 `Inkeys::Config` / `Inkeys::config`；Inkeys2 的 `opt/deploy.json`、`opt/pptcom_configuration.json` 完全不兼容，不读取、不迁移、不创建 `opt`（见 [configuration-i18n-and-assets.md](configuration-i18n-and-assets.md)）。
5. 构建与验证统一用 `python Tests/run.py`（默认 `Test` 配置；需要可直接运行的主程序时加 `--product`）。**每次运行前先执行 `--board`，把看板地址发给用户**，流程见 [testing.md](./testing.md)；跨平台风险按任务额外补充。

## 实施前决策门（阻塞）

- **UI 路线**：若任务没有明确目标，且从代码/发布上下文无法判断应修改 `IdtFloating`、`Inkeys.UI.Bar` 还是两者，必须在写代码前询问开发者；不得以“旧文件/新 module”为由自行选择。
- **配置归属**：新增字段一律进入 `Inkeys.Other.Config` schema；若需要新的独立 JSON 文件、改变既有键名或迁移旧数据，必须先询问开发者。
- **平台支持**：Solution、vcxproj、CI matrix 或 README 中存在 Win32/x64/ARM64/Windows 7 条目，只能证明声明或配置存在。若任务需要承诺、扩大或缩小平台支持，必须先取得开发者确认或任务明确要求的运行验证。

## 已直接确认的边界

- wWinMain 位于 Inkeys/IdtMain.cpp。新增其他入口会改变现有进程模型，属于架构变更，而不是本 Spec 已批准的路线。
- Draw3 由唯一 Host/选定输入后端绑定 Window Service 已创建的主 `WindowRole::Drawpad` HWND；同一 Host 可把 `WindowRole::DrawpadPresentation` 前置表面作为 selection-only ULW 呈现目标，但辅助窗不绑定输入、document 或第二套 runtime。Draw3 的 D3D11.1 device、swap chain 和 presenter 均独立于 `Inkeys.UI.RenderPipeline`；自动候选为 DComp/ULW，Win7（低于 6.2）上为 DComp/Win7Dwm/ULW（2026-11-21 阶段 A2）；Win7Dwm 只在 Win7 Aero 条件满足时启用。H0 曾未对齐，2026-09-27 工作区已做源码修补，真实 Win7 与运行期故障仍待验证。资源 ID 301-304 由 `draw3-integration.md` 统一维护。
- `Inkeys.UI.RenderPipeline` 在 UI 客户端启动前创建共享 D3D11 WARP、D2D 1.1 factory/device 和 DWrite 对象；UI3 Bar、`Inkeys.UI.PageControl` 的四个分页客户端与 Setting 共享同一 device epoch 和唯一串行渲染线程（原 Whiteboard Freeze 客户端已于 2026-12-03 删除）。
- 设置窗口的已编译产品实现是普通 Win32 顶层窗口上的 Dear ImGui + Direct3D 11；它复用 RenderPipeline 的 WARP device/immediate context，并独占 discard swap chain、RTV、图片 SRV 和 ImGui session。
- 当前Draw3的RTS或Win32鼠标兼容输入构造ContactSnapshot并发布到ContactInputCoordinator；TouchMode、TouchPos、TouchList、TouchTemp仅属于保留的历史Draw2链。
- 画布合成、撤销历史和按 PPT 页保存的墨迹彼此有关，不能只验证屏幕上的即时笔迹。
- 主 Solution 中 Inkeys 与 PptCOM 无项目依赖或自动复制，DLL/TLB 保持跟踪供本地独立构建；发布 CI 交接同次 artifacts。Timeout 属于另一个 Solution，且本次未发现主产品引用。
- 所有自动测试从 `python Tests/run.py` 进入，写法、标签与批准规则见 [testing.md](./testing.md)；创建 HWND 的用例运行在隐藏桌面，不影响用户。

## 历史/兼容与待确认

- `Experimental.Inkeys3.UI3` 容器仅保留 Animation、EdgeLighting 和 Debug 配置，不再包含路由开关；旧 JSON `Experimental.Inkeys3.UI3` 路由字段在写配置时清理。
- `IdtFloating` 保留一段迁移期供阅读，但不得重新加入编译或被生产代码 include；复用业务必须迁入 `Inkeys.Business` / `Inkeys.Input`。
- Timeout 的发布、打包和 ARM64 计划均待确认。

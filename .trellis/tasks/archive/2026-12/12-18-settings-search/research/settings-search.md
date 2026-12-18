# 设置搜索的代码与规范索引

这份任务记录供实施和复核共用。下列长规范请按主题打开原文，具体行为同时核对所列源码。路径均相对仓库根目录。

## 语言与资源

- 规范位于 .trellis/spec/native-desktop/configuration-i18n-and-assets.md。重点读 371–378 行的翻译同步流程、406 行附近的语言表与热切换、518 行起的生成标识符约束。
- Inkeys/IdtI18n.cpp:95–121 先载入简中，再合并目标语言的有效翻译。仅成功提交才更新语言版本。构建搜索数据时避免改变当前语言。英文标题单独读取，当前语言、公共词、英文补充按目标去重。
- Scripts/i18n.ps1:631 会把语言目录中的其他 JSONC 当作目标语言。新词表放在 Inkeys/src/setting，按实际标题 key 同步。Inkeys/IdtI18nLocales.h:24 的 20 个语言标记与语言目录已逐个核对。新增搜索界面文案走原翻译链，词表缺翻译不影响基础命中。
- 先前从两处设置页面抽样的 60 个直接引用标题仅用于验证匹配方向。简中标题有序匹配能找到“栏背透”和“崩溃墨迹”对应目标。“主栏透明度”适合作为旧称别名样例。完整清单应覆盖数组、条件项、详情页、动态插件和选项。

## 标题栏与建议列表

- 规范位于 .trellis/spec/native-desktop/rendering-and-ui.md，按标题栏、Setting、ImFluent 和窗口命中检索对应章节，可从第 1794 行附近读起。同时参考同目录 setting-motion.md 中的开屏、过渡、条件裁剪和滚动规则。
- Inkeys/Inkeys/UI/Setting/Setting.Layout.h:306 和 Setting.cpp:914、3738 共同决定窗口几何、绘制和非客户区命中。保持 DPI 只缩放一次。标题栏由 32 改为 40 DIP 时检查 Setting.cpp:3932 的开屏视口及窗口高度测试，避免修改普通控件高度。
- InkeysHeadlessTests/setting_session_state_tests.cpp:1029 提供标题文字 56 DIP、版本文字 80 DIP 的样本。按现有间距，720 DIP 窗口扣除左侧 104、右侧 266、版本区 104 和合计拖动空间 96 后，输入框可用 150 DIP。下方结果面板单独取 360 DIP 并限制在窗口内。展开不会移动标题栏控件。
- Inkeys/additional/imfluent/imfluent.cpp:4209、4260、4330、4348、4377 当前确认会改写输入内容，弹层等宽且单行。搜索需要原词、双行和独立宽度，测试默认调用方兼容性及同名选项。Setting.Shell.cpp:152、615 已处理 Esc，检查按键归属，避免一次关闭两层。

## 插件与定位

- 规范位于 .trellis/spec/native-desktop/plugin-host.md，先读 19–27 行的模块边界，再按设置声明、视图和内置插件主题核对，相关章节起点见第 116、137 行附近。沿用现有插件可见性和权限判断，搜索只使用宿主已提供的数据。
- Inkeys/Inkeys/UI/Setting/Setting.Plugins.cpp:149、269、470、537、715 和 Inkeys/Inkeys/Plugin/Plugin.Settings.cpp:911–956 分别提供详情标识、展示条件、修订缓存、设置页签和本地化文案。对照这两处确定可用项目。搜索只取声明及显示文字，插件设置值不进入索引。插件被移除时旧结果应失效。
- Inkeys/Inkeys/UI/Setting/Setting.cpp:3512、3863、3923、3945 区分请求路由、实际绘制路由与两层滚动窗口。等目标路由显示后再使用 Setting.Controls.cpp:1150 的行布局定位。Setting.Pages.cpp:1716 是子项隐藏时改为定位父开关的实际例子。
- 无窗口验证区分可链接的设置存储与主程序宿主。优先复用现有测试工程的 SettingsStore 和 ImGui 样本，并明确尚未通过真实设备或 GUI 覆盖的部分。

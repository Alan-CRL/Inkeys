# 智能绘图相关规范定位

设置改动按以下位置按需查阅完整段落，避免长文件被上下文截断。

- .trellis/spec/native-desktop/configuration-i18n-and-assets.md。搜索 i18n.ps1、zh-CN、SettingsUI，核对各语种资源、生成链和编码。复用已有键，修改共享键前先检查其它引用。既有四个设置不需要迁移或新增键。
- .trellis/spec/native-desktop/rendering-and-ui.md。搜索 Setting、内联、ToggleRow、笔速橡皮，核对设置正文、条件布局和图形绘制。按正文可用宽度测高，检查窄窗与高 DPI。沿用现有控件和调色板。
- 识别范围以 design.md 中列出的当前源码与测试为准。早期 12-09-recognition-more-shapes 的初版包含七边形、八边形，后续已明确收窄到正五边形和正六边形。

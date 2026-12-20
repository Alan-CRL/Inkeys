# 版本页相关约束

仅列出本任务涉及的规范位置和影响，方便在实施和检查时读取完整原文。

## 渲染与跳转

- .trellis/spec/native-desktop/rendering-and-ui.md:2844–2861 约定保留真实版本、更新通道和 CI/CD 元数据。此次用户指定的顺序替代第 2855 行中「版本页先显示更新状态及动作」的旧布局要求。实施时同步该处规范。
- 继续由 Setting.cpp 处理外链和详情页跳转。无真实自动构建信息时，显示手动构建并收起详情入口。设计稿的样本只用于评审。
- 使用实际文本和可用宽度计算高度。长内容完整折行，页面负责滚动。切换版本、语言、宽度或字体后，内容变短时也应及时收回多余空间。

## 标准设置行

- Inkeys/Inkeys/UI/Setting/Setting.cpp:4279 已有独立 Informational 通道说明块，使用 ChannelTip 多行译文。Setting.cpp:4293 的 ComboRow 继续使用空 description。保留两块现有顺序、选中值和写回逻辑。
- .trellis/spec/native-desktop/settings-attention-notes.md 约定普通说明与风险提示的字号、配色、换行和窄窗避让。自动更新的重启要求和架构风险放在各自条目的补充提示中。

## 本地化

- .trellis/spec/native-desktop/configuration-i18n-and-assets.md:365 起说明基准语言和生成流程。实现时以 Inkeys/src/i18n/zh-CN.jsonc 为准，通过 Scripts/i18n.ps1 sync 同步翻译结构、快照和生成头，审阅差异并运行 check。不得手工修改生成头。规划阶段无需同步。
- 面向用户的说明应描述操作影响。版本比较标签只陈述比较结果，检查和下载的具体进展在更新偏好内说明。区分「版本日期」与「构建时间」。

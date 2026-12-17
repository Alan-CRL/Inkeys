# 合并设计

## 输入与边界

以当前工作区为目标，使用本地分支已提交的历史进行普通双亲合并，保留待提交状态。来源检出于 D:/Project/Inkeys/Repo/Inkeys-draw，仅读取其分支引用。规划基线如下。

- refactoring/draw 为 1d5740215aa787ac02c1f6b75f596dff9ad07c3d
- refactoring/draw2 为 21448a2adab2ed40c6d8008dfd01ce4d5e48cafe
- merge-base 为 89de1e272765928a7124a84fa16fc2f775e9d7cb

以下行号基于 git merge-tree --write-tree --name-only HEAD refactoring/draw2 的临时树 940dec54247f68215c212903191064bbbd617ba2。对象可能被回收，按上述两端可重做预演。标记范围外也要对照双方原文。

## R2 合成与光栅历史

- Inkeys/Inkeys/Drawing/Draw3/Draw3.PresentationLayers.h 第 484–539 行和 Draw3.TransparentPresentation.cpp 第 4408–4438 行共同决定输出损伤。目标分支按图层和纹理块检查局部合成资格，来源分支给形状编辑器传递未受理损伤。预演中默认重载收到了 shapeCarry 却只转发回调，直接保留该重载会遗漏历史区域。
- 保留通用分块判断，并在同一判断路径处理编辑器的历史矩形。区分没有历史损伤、局部累积与整块失效。稳定条件下先在块内合并本次与未受理矩形，再裁剪并转换到输出坐标。备用纹理光栅补齐范围和相对已上屏版本的合成范围分别判断。检查已准备纹理和就地光栅两条路径，尤其是 partialOutput、RasterCarryPending 与 PlanTileRaster 读取历史的时点，避免提前清除或重复推进。
- 核对隐藏、重试、尺寸或位置变化、调试显示、原生光标和局部损伤在屏外时的保守回退。保留白板控件层序及其他图层的分块逻辑。对照 InkeysHeadlessTests/draw3_environment_tests.cpp 第 769、807 行两种调用，验证实际输出矩形和历史清除时点。

## R3 设置页与资源

- Inkeys/Inkeys/UI/Setting/Setting.cpp 第 92–96 行保留 Plugin.BarCatalog 与 Draw3.contact_measurement 两项依赖。第 5908–5917 行沿用来源的 libraryOrigin 和底部预览布局，去除依赖旧顶部预览的回退间距，保留目标分支的插件目录、图标与适用的分隔线样式。检查列表末尾可达、遮挡、滚动、卡片命中、面板和拖放。
- 第 7116–7121 行在释放呈现或重建设备时清理 palmPresentation，设备重建同时重置橡皮预览、光标及 IconTextures。核对页切换、隐藏与恢复时的子窗口生命周期、静止帧跳过及刷新条件。

## R1 文档与 R4 自动合并

- .trellis/spec/native-desktop/settings-component-editor.md 第 95–111 行按最终结构合写组件页规范，覆盖插件图标、预览缓存和交互。.trellis/workspace/codex/index.md 第 11、26、42 行合并两侧记录。预演的 journal-3.md 已含会话 205–212，保持编号和来源，按最终正文核对索引、行数和总数。
- 对照两端检查 Bar 的交互、内容实例和渲染循环，IdtMain、IdtState、Other.Config 的设备分类及配置传递，设置页、配置与 Draw3 测试，以及 20 份语言文件、中文快照和生成头。按实际证据修正冲突引入的偏差。生成文件遵循仓库生成流程。
- 若分支移动则重算差异。合并前记录工作区、索引和两端，保留本任务及无关改动。仅在确认本次合并仍在进行、退出不会覆盖其他工作且确需撤销时使用 git merge --abort。禁止强制重置或清理工作区。

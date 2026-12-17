# 源码调查

## 更多的布局变化直接落定

- 桌面与白板宿主共用 BarRenderLoopCoordinator::SubmitTargetsAndLayout。白板宿主在 Bar.RenderLoop.cpp:7795 调用它，桌面在 :11429 调用，更多由 :4916 进入 PositionContentMore。组件页由 Bar.ContentInstance.cpp:3613 进入同一函数。
- Bar.ContentInstance.cpp:104 经 Bar.Button.cpp:2038、:2067 调用 UI3 ResolveListLayout 的 GroupedGrid 得到目标。UI3.List.cppm:16 的 ButtonListOf 提供 Snapshot、Replace、Swap 等容器操作。UI3.ListLayout 的结果给出目标槽位。UI3.Animation.cppm:627 的 UiSetLayoutPositionTarget、UiTimelineClass 和 UiAdvanceAnimation 提供共同的过渡能力，主栏本体已在 Bar.MainContent.cpp:281 使用。
- PositionContentMore 每帧根据最新网格求尺寸、面板中心和各槽位，按开合的 progress 变换，然后用 SetDirect 写底板位置及尺寸（:175）、分隔线及 X（:207、:240）、按钮位置（:268），ConfigureButtonVisualTargets 也传 direct=true（:285）。SetDirect 会重置 start、target、duration（UI3.Animation.cppm:570）。图标和文字只乘面板开合透明度（:305），因此已展开时没有单项入场。一次开合仍有现成的开合进度和透明度动画（Bar.MainContent.cpp:512），悬停、选中、按压继续用 UI3。
- 历史对照中 0557a8611f 抽取 PositionContentMore 时，其父提交的实栏已直接写底板尺寸和按钮位置。现有证据可确认迁移沿用直接落位行为。Setting.ComponentEditor.cpp:309 的 UiAnimationEnabled=false 位于 TestPanelLayoutWatcher 测试，并有恢复作用域。
- 预览按实例管理按钮。Bar.ContentInstance.cpp:2441 复用单例及可匹配的重复项，:2902 / :2939 在落点重建被抓起项；同槽出来或取消也可能是新实例。需要区分新项和仍留在列表中的按钮，保留几何属性已有的「新项在目标处入场、其他项滑动」行为。避免用序号或组件类型当唯一键。更多里的坐标是主栏局部坐标，切换到更多局部布局值时需要继承当前姿态。

## 其他主栏属性

| 属性 | 已共享 | 当前专属部分 |
| --- | --- | --- |
| 几何 | Bar.GeometryAttribute.cpp:843、:995 的 UI3 网格和单行列表，:909 的面板运动，:1168 的按钮推进 | :891 的布局时间线派发，:949 的分类 X/Y，:999 的属性行 X，:965 的页签槽位。用 UI3 值推进，分类入场置于目标位置。 |
| 橡皮 | Bar.EraserAttributeMotion.cppm:16 的 UiPanelMotion 别名，Bar.EraserAttribute.cpp:359、:378 的标准按钮视觉，:278 的 UI3 标量推进 | :262 从专用布局求固定项位置并混合新旧矩形，橡皮尺寸、自动项、多行与换边联合处理。 |
| 绘制 | Bar.DrawAttribute.cpp:1040、:1069 的 UI3 固定按钮反馈以及 UiValueClass 的目标/曲线推进 | :105 按颜色、笔型、粗细列表身份计算槽位，:1490 附近组装开合/换边目标。预览也复用布局计算（Bar.ContentInstance.cpp:829、:1161），面板适配器还协调笔型扩展、粗细和提示等专属行为。 |
| 撤回 | Bar.RecallAttribute.cpp:146 的 UI3 面板推进、:219 至 :231 的通用按钮视觉 | 固定单项的布局与换边，无可重排的通用按钮列表。 |

## 设置预览跳变

- 「＋」同帧先同步布局再展开（Setting.ComponentEditor.cpp:477）。Bar.ContentInstance.cpp:3475、:3497 用新网格立刻测量目标包络。:3539 至 :3555 平滑推进 cameraZoom、cameraTop、cameraBottom，随后 :3559 用目标包络再次夹取本帧 zoom，:3561 用新 moreReserve 和仍在过渡中的 cameraTop 的较大值计算块高。:3588 仍用 cameraTop.val 定位主栏。
- 宿主从上一确认帧的块高建立本次输入和 overflowTop（Setting.ComponentEditor.cpp:490、:513），呈现成功后以本次块高重新贴底（:633、:655），用 Offset 减掉纹理 bounds.top（:277）。因此屏幕主栏上沿近似等于 floor(bottom - frame.extent.height) + cameraTop.val。块高先跳到新预留时，主栏被立即上移，然后 cameraTop 追上。窄或矮的预览另外会碰到 zoom 硬限幅。上一帧高度推导 overflowTop 还会滞后反映到裁剪、可用空间与属性包络，当它只作为坐标平移时在屏幕公式中可以抵消。
- 对公式做了独立数值代入。在无尺寸限幅的示例，初始屏幕 Y 为 466，新增 41 px 上方预留但相机尚未推进的采样为 425，下一采样开始向 466 返回。这验证了代码可产生突跳与回移。实际用户环境中的位移幅度、出现帧数和是否碰到高度上限需用离屏轨迹或现场画面核对。

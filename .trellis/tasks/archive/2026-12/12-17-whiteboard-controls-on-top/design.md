# 白板层序与局部合成设计

## 层身份和显示顺序

源码位于 Inkeys/Inkeys/Drawing/Draw3。保留 Draw3.PresentationLayers.h:19–20 的 LayerKind 数值及 Layers::order 的槽位映射。Draw3.TransparentPresentation.cpp:2045、3816–3822、4552 按索引关联纹理、绘制回调和修订。直接交换 order 中的两个值会破坏这些对应关系。

在现有层定义旁提供按目标选择的只读显示顺序。白板从底向上为 ShapeEditor → Cursor → Controls，其他目标沿用既有顺序。两条路径从当前呈现目标取得同一选择结果，沿用 PrepareManualCanvas（Draw3.TransparentPresentation.cpp:3440–3442）的白板判定。按 kind 访问原始槽位，同层块的顺序不变。避免引入新的持久状态或改动预算、准备、输入遍历。

## DComp

在 SubmitLayers 建树入口把显示顺序传给 SetLayerTree（Draw3.TransparentPresentation.cpp:2012–2038、3812–3819）。先挂画布，再逐个挂在前一个兄弟之上。空树、首批、撤空后重建、拒收重建和换窗均核对。已有树的纯位移沿用偏移更新，局部纹理更新保持原裁剪，由 DComp 合成相交内容。检查目标切换是否复用已挂接的树，只有跨层序复用时才需额外触发重建。

## 手动合成与脏区

1. Draw3.PresentationLayers.h:98–124、484–519 按发生变化的块计算输出损伤。移动和显隐覆盖新旧可见范围，同位置且历史可用的局部变化平移并裁到输出。保留历史不足、调试容量框、重建和重试等回退。检查预判入口（Draw3.TransparentPresentation.cpp:3502）与实际提交（4404–4419）的一致性。
2. 输出损伤取各层变化的并集，顺序本身不改变几何并集。把新的显示顺序用于每个脏区内的相交块计算和回放。无论哪一层触发，均要包括静止的相交块。控件可能有透明圆角、阴影或空白，不能按矩形剔除下层，也不必把整个控件标为重画。针对测试暴露的缺口修正边界计算。
3. 保留画布损伤、manualRetryBounds 和每个 flip 缓冲的欠更新区域（4391–4452、4525–4529、4616–4618）。先恢复实际需提交区域的 cleanCanvas，再由 DrawManualTiles 经 DrawIntersecting 按显示顺序逐块裁剪混合。维护 deferred 与 committedOnly 对已提交版本的选择。避免同一像素重复混合。
4. DrawManualTiles（1707–1743）有内容与调试框两轮遍历。两处都传入同一顺序，检查容量框的外扩、旧框清除和裁剪。保留既有诊断用途及脏区外像素，普通内容不受开关影响。区分块局部光栅损伤与屏幕合成损伤。

## 兼容与回退

维持既有受理后发布、拒收后保留旧版本的合同。无需配置或数据迁移。若出现路径分歧，将两处显示顺序选择一并恢复到原顺序，单独复核损伤修正。现行规范中旧白板顺序见 draw3-integration.md:1117、whiteboard.md:448、draw3-cursors.md:249，实施验证后同步修订。

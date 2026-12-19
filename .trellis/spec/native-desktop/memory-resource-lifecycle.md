# 按功能持有的图形资源生命周期

## 1. Scope / Trigger

覆盖 Setting 图片恢复、Draw3 Laser、辅助 Selection ULW、Bar/PageControl 的可重建像素资源，以及保存/加载CPU快照的释放判定。目标是普通静止与功能退出后的稳定占用下降；可自行释放的初始化/解码峰值允许存在。L0/L1/L2、UI共享WARP与Draw3独立hardware-first/fallback分工、正常画质和合法文档/历史不改变。

## 2. Signatures

- `InkRenderer::EnsureLaserResources(UINT width, UINT height)`、`LaserResourcesAvailable() const noexcept`、`ReleaseLaserResources() noexcept`、`LaserResourceBytes() const noexcept`。
- `TransparentPresentationController::AuxiliaryReadbackPayloadBytes() const noexcept`、`AuxiliaryReadbackNeedsFullPresent() const noexcept`。
- `ReleaseAuxiliaryReadbackResources(TransparentOutputTarget target, std::uint64_t outputRevision, std::uint64_t contentRevision) noexcept`。
- `Host::AcknowledgeAuxiliarySurfaceHidden(const HostRuntimeSnapshot& expected) noexcept`。
- `HostRuntimeSnapshot::auxiliaryReadbackPayloadBytes` 是名义纹理+DIB载荷，不是OS提交量。
- 内部 `AuxiliaryReleaseRequest` 含 `hostGeneration/productRevision/outputRevision/contentRevision/successfulPresents/target/width/height`，按值投递，不跨线程借用表面指针。
- Setting内部`SettingTextureRecipe`记录稳定`resourceName`、请求与实际宽高、`StraightBgra/WhiteAlphaMask`转换，不存长期解码PNG像素。
- 共享测试进程 `inkStrokeModelerTestTests.exe --save-snapshot-lifetime-only` 仅运行CPU保存/加载释放探针，不进入默认窗口/GPU套件；不新增产品命令行入口。

## 3. Contracts

### Setting

普通显示使用已上传纹理，只有首次图片准备与device epoch恢复执行解码。10个PNG槽只存配方；运行时HICON槽0保留64×64 BGRA小备份，未使用的1/2/4槽仍空。原资源、缩放取整、反预乘和白色alpha遮罩公式不变。恢复仅对有来源的槽工作，index<12失败沿必需资源失败处理，12/13保持可选降级；来源须能支撑失败后的重试。Shutdown归还vector容量并清配方，不仅clear大小。

### Laser

有效需求是选中Laser且不在Selection透传模式。在绘制owner的控制边界准备大纹理组，候选全部成功再发布；普通初始化、非Laser resize与新device不预分配主体。退出结束临时Laser层/尾迹/烘干，解绑SRV/RTV并释放主体/live/scratch；持续选中时保留原Up→Hold→Fade。失败不每帧反复分配，重入/图形恢复按既定控制边界重试。

退出只退休实际`runtime.tool==Laser`。`selectedTool`是接触接受时的身份，可能记忆Laser而当前已提升为Eraser；不能因此丢弃活动掌擦或已Up、等待提交的Eraser。后者继续原Move/Up、模型、存储和Undo/Redo路径，不依赖Laser纹理。

### Auxiliary ULW

HWND、device/context、尺寸和呈现证明与staging/DIB像素分离；首次需要时分配。资源重建后第一次实际辅助视觉帧必须全合成、全复制、全提交。`AuxiliaryReadbackNeedsFullPresent()`仅对SelectionUlw生效，只提升已有视觉帧；普通Primary不得因辅助资源缺失每帧全屏，General回收wake不能制造视觉帧。

原生隐藏证明由IdtState的成功成对显隐事务及最新场景守卫产生。Host在绘制owner消费回收请求，再核对host/product/output/content/成功提交计数/尺寸与ready；Selection目标还要求无内容和已有真实完整透明帧。Host不跨线程查询HWND来替代Window owner证明。回收不清零/伪造ready、clean或成功Present，也不销毁共享窗口；bytes=0后不重复投递回收wake。

### Freeze / Whiteboard / UI

2026-12-03 起 Freeze 窗口与 UI3 白板背景客户端已删除（第 3 步 S4d），原“Freeze 透明帧后归还 DIB、白板占有共享 HWND 时只归还自有像素”与“白板 inactive 后释放 client 目标”的合同随之失效。白板背景由 Draw3 背景栈按脏区绘制，不建常驻背景缓存，见 [whiteboard.md](whiteboard.md) 的“白板背景栈与同帧合成”；定格画面由放大镜窗口显示。

PageControl仅在真实Hide、动画及捕获结束后退役，重显走原完整重画和输入门。主栏按运动段从真实布局计算预测。More 用开合进度与网格，图形及调色层、橡皮及菜单、撤回和状态指示器使用 MotionBounds() 与 CapacityBounds()。前者用于普通桌面窗口的本段可见轨迹，后者为位图与白板主栏纹理额外保留反向余量。稳定后清空预约，当前像素、命中和损伤仍取本帧实际内容。固定拖动与释放沿用冻结映射。

主栏开合及左右换向时，中心与宽度同相的边缘按共同进度求极值。取色器、笔型菜单和帮助浮窗由进度直接布局，预测要读取驱动轨道并组合父级和锚点。紧凑布局还要覆盖提示的活动范围、指示器收窄时的停靠点。验收以目标改变为界，换向的收拢和再次展开算同一操作，逐帧核对首个成功提交后窗口和资源均无新增尺寸。

桌面只在休眠末帧按实际内容收窗，持续刷新时即使外框稳定也保持窗口。成功受理且 finalCommitted 为真、两轴无需增长、面积超过需求 2 倍、可节省至少 1 MiB 时保留原位图 5 秒。同尺寸刷新不重置期限。通过 PublishBarCapacityDeadline 发布一次性期限，交互线程只请求渲染。渲染线程重新检查尺寸、动画、拖动、显示环境和设备状态。停放取消期限，窗口租约忙时保留资源并重试。纯维护沿用已收窗几何，按新位图原点重算 source。拒收不推进成功快照，全脏恢复后可再提交一次休眠末帧。

白板仅主栏块由 WhiteboardBarCapacity 持有已受理规格。Prepare 在批次内固定到期决定，Apply 将本批 capacityFloor 与当前需求分开，Accept 成功后才更换期限。独立等待期限采用同样的 5 秒与收益条件，不占用动画时钟。非动画时仅写 reserve 无效。空业务损伤时由容量差触发整块光栅，拒收重试保留已受理规格。手动合成按前后台纹理分别核算，DComp 另计预绘。翻页与调试块下限为零。

验证用 --ui3-idle-capacity-test 检查首帧、反向、持续刷新、休眠和维护拒收。--ui3-host-offscreen-test 检查首帧预约及像素。--draw3-layers-test 与 --draw3-whiteboard-window-test 分别检查两种后端的实际创建、拒收和主栏静止唤醒。

PageControl的confirmed输入身份必须同时比较`inputLocked`；视觉/几何静止也不能沿用旧锁。锁变化先关闭nativeInputBarrier，沿正式candidate与Window owner ACK发布新输入快照，ACK前保留旧锁/nativePending，ACK后才收敛Idle；不能靠额外业务revision或直接写false替代。

### 保存/加载CPU快照

Desktop保存终态把大snapshot搬入本轮局部，在下次等待前销毁；PPT发布完成前将save/load请求赋空；Whiteboard每轮request离开作用域析构。失败与异常同样退休保存payload。不要将这些路径改成仅clear嵌套points，留下整个外层高水位。

`pending/queuedSnapshotBytes==0`、Whiteboard `Drain()`返回均可能先于本轮request析构，不是严格释放完成门。验证须在worker仍活着、Save回执尚未领取时观察登记分配真正经过delete；全局new/delete观察器只属于测试进程，固定容量、默认关闭、不自行分配，不修改既有分配失败注入或malloc/free行为。地址观察只覆盖已登记缓冲，中间副本需另审计，不能据此宣称全堆无泄漏或OS提交量归零。

成功Load完成回执合法持有shared/value快照；`CloseAndDrain()`只排空join worker，不丢弃未领取结果。消费端释放最后owner后才应销毁，失败Clear恢复点、Redo与retained业务页不能按idle无条件删除。Desktop会话幂等记录、PPT失败索引修复账/拓扑与文件权限账也可保留元数据，不能与已退休的大笔迹数组混计。

## 4. Validation & Error Matrix

| 条件 | 行为 |
| --- | --- |
| PNG/Texture/View准备失败 | 不发布半套纹理；必需恢复失败沿原重试，可选atlas降级且保留可恢复来源 |
| Laser候选中途失败 | 回滚候选，不破坏已有有效组/普通笔，不制造每帧重试 |
| 回收请求身份过期或隐藏事务未确认 | 拒绝回收，保留原资源与ready/clean，不强制推进 |
| 辅助缓冲不存在但无新视觉工作 | 保持idle，不能反复创建/释放 |
| 辅助重入仅带小dirty | 先完整合成/提交，不能将未更新backbuffer外区复制成“完整”DIB |
| UI隐藏/动画/捕获尚未完成 | 保留仍需资源，不能提前断开输入/提交证明 |

## 5. Good / Base / Bad Cases

- Good：普通Pen启动没有Laser主体；进入Laser建立，离开后名义bytes归零；提升为掌擦的Eraser仍提交且可撤销。
- Base：空白Selection真实透明帧→owner隐藏→归还像素→无新视觉工作保持零→再入有色内容完整呈现。
- Bad：只清RTV当作释放；按`selectedTool`取消实际Eraser；释放后每次General wake重新分配；用UI调用成功代替真实隐藏/成功帧。

## 6. Tests Required

- `--setting-texture-recovery-test`：独立原转换参考、真实GPU读回、两epoch、11活跃/3空槽、必需/可选失败及清理，PNG常驻CPU像素为零。
- `--draw3-laser-resources-test`：无主体启动、创建/解绑/退出/重入、普通笔和尺寸交集像素、第二device恢复及原子失败。
- `--draw3-palm-eraser-test`：真实Coordinator路线，Laser退出后活动及已Up的掌擦仍Move/Up→CPU文档Eraser→Undo/Redo。
- `--draw3-auxiliary-resource-lifecycle-test`：真实透明帧、精确隐藏票据、过期/非空拒绝、远端像素完整再入、resize及空闲提交数稳定。
- `--ui3-idle-capacity-test`：WARP 大小目标及像素、重复开合、反向、指示器入场、同尺寸刷新、交互泵消费、到期缩容和恢复休眠（原 `--freeze-resource-lifecycle-test` 已随 Freeze 窗口删除）。
- `--page-control-hidden-test`、`--draw3-hidden-test`与既有像素/故障回归：保持正式输入/ready/页/背景合同。fixture必须先发布Drawing并等真实Primary；模拟Whiteboard owner只回传精确匹配、已呈现的style token，再等Host恢复准入，不能为测试放宽产品门。
- 产品CLI先按argv识别，坏argc或harness关闭均早退2，不能落普通GUI启动。执行无窗口/离屏/隐藏测试时分别记录其范围。
- `--save-snapshot-lifetime-only`：真实worker与独有临时目录；Desktop覆盖成功/写或索引失败/重试/停止，PPT覆盖成功/索引失败/异常/替换/停止，两者Load检查最后owner释放；白板地址探针仅成功/文件系统失败。登记points与外层缓冲的实际释放，对clear保留容量作负控；保持既有CPU保存/文件回归通过。共享测试坏argc沿测试入口错误码返回，不套用产品入口的2。

## 7. Wrong vs Correct

```cpp
// Wrong：清空像素仍长期持有大纹理，接触身份也不能替代实际工具。
ClearLaserCoverage(laserCompositedColor);
if (runtime.selectedTool == DrawingTool::Laser) Cancel(runtime);

// Correct：绘制owner在切换边界退休实际Laser，保留Eraser等合法笔画。
if (runtime.tool == DrawingTool::Laser) Retire(runtime);
ReleaseLaserResources(); // 内部解除绑定，再释放views/textures。
```

像素载荷、Private Bytes、Working Set和GPU/映射分类不可直接相加；功能退出后的稳定值与短时重建峰值分开记录。

## C2a 新增 GPU 资源（2026-11-28）

- 低分辨率概览：当前页一张（≤ 2048 边长、≤ 1,048,576 像素，BGRA8 ≤ 4 MiB），其余页按最近使用保留到 16 MiB；参数图形的精确路径另有与概览同尺寸的暂存算子层（按需创建）。`DiscardPageOverviews` 与缓存 `Release` 一并释放。
- 叶构建暂存池：32 片 256² 算子（Add BGRA8 + Retain R16F，约 12 MiB），首次多项叶构建或池化重放时创建，随缓存 `Release` 释放。
- 概览 SRV 由概览缓存条目持有（随 `DiscardPageOverviews` 与缓存 `Release` 释放，离页概览按额度留存）；渐进显示与平移占位只在合成时临时借用，结束（完成、翻页、Clear、整清刷新）时只清显示状态；平移与冷翻页的占位显示生命周期分开（C2b）。

## C2b GPU 资源变化（2026-11-29）

- 删除可信快照（视口尺寸 BGRA8 纹理与 SRV）及其两个生产者。
- 环形 L2 转回暂存：横带 `W × min(64,H)` 与竖带 `min(64,W) × H` 两张 BGRA8，随尺寸资源创建与释放（2880×1920 约 1.17 MiB）；分配失败时转回改为整清并标缺。C2b 中途曾用过的第二张整屏 L2 已删除。
- 平移诊断的 GPU 时间戳环（5 槽查询）只在诊断开启时创建，设备丢失或渲染器重置时释放。

## C2c GPU 资源变化（2026-11-29）

- 合成池与热前像池页号稳定：静止维护释放全空页的纹理与 SRV/RTV，页项留作空洞，增长优先复用空洞；`Residency()` 只统计仍持有的页与字节。
- 静止维护顺序：可见 L2 恢复 → 可见合成树补建 → 范围外与旧栅格节点、范围外热前像小块分批淘汰 → 释放全空页 → 逐槽迁移活槽后再释放。迁移不新分配纹理（测试以纹理分配计数断言），每步可让出，新运动中止，设备丢失整体重置。
- 预算不变：合成 192 MiB / 512 槽，热前像 64 MiB / 20 条；热前像部分淘汰同步扣减规划器槽数，空条目仍占 FIFO。（2026-12-04 S6 起预算由档位决定、缩容逐步回收，以上为中档值，见 `draw3-integration.md`“画布缓存预算、档位与逐步回收”。）
- 合成节点构建失败或抛异常时，作用域守卫归还逻辑槽、物理槽与子节点 pin；节点构建成功后才可命中。

## 绘制小对象缓存与失效（纹理尺寸 C，2026-12-05）

- D2D 目标位图由**持有目标纹理的一方**保存（`D2DTargetBitmap`，经 `InkRenderer::BindD2DTarget` 建立）。位图持有表面引用，所以资源身份不会被新纹理复用；D2D 设备代次（`GraphicsDeviceResources::d2dGeneration`，进程内唯一）变化或绘制失败时重建。不要用裸指针做全局缓存键。
- 手动块（`ManualTile`）每张纹理只有一张 `TARGET`（不带 `CANNOT_DRAW`）位图，绘制与 `DrawBitmap` 合成共用。光标块的 RTV 同样随纹理保存，随备用纹理一起移动与释放。块绘制与合成不能在同一个 `BeginDraw` 区间。
- 对齐临时纹理的 RTV 随纹理保存，两者只经 `ReleaseAlignedScratch` 一起释放。
- 把 ComPtr 成员按指针传给可选缓存参数（如 `DrawCursorTile` 的 `cachedView`）时，必须用 `std::addressof`：WRL 的 `operator&` 返回 `ComPtrRef`，转成 `ComPtr<T>*` 时会先清空原指针，缓存就永远不会命中。
- 后备缓冲位图由渲染器保存，在 `ReleaseSizeDependentResources` 与 `CreateSizeDependentResources` 开头释放，必须早于 `ResizeBuffers`（DXGI 要求释放对后备缓冲的全部引用）。不能用交换链指针判断失效，因为缩放后指针不变。
- **DComp 图集表面不缓存**：`IDCompositionSurface::BeginDraw` 每次都可能返回不同对象，文档要求画完即释放。从它派生的位图、RTV 都每次新建，不传缓存。
- 调试框画刷按 D2D 设备代次缓存在渲染器，`ReleaseResources` 时释放。
- `D2DERR_RECREATE_TARGET` 重建 D2D 时，渲染器立即释放自己持有的后备缓冲位图与调试画刷。块上的位图（含备用纹理）在下次合成时按代次重建，或随块释放，不做全量清扫。
- 状态指示器的外形、遮挡遮罩、环位置与进度段按像素几何逐值匹配缓存，渐隐画刷按停止点缓存、每帧只改起止点；工厂或设备代次变化时随 `brush_` 清空。键不全的项不缓存。

# S3 实施计划

分工（2026-12-02 用户确认）：Claude 写代码、修复与自审；Codex `gpt-6.2-sol` High、`service_tier=default`、`--sandbox read-only` 只读审查。子代理一次一个；构建与跑测由 Claude 执行。依赖：S2 完成后开工（使用 S2 的每目标呈现器、切换事务与视图绑定）。

源文件规则：改动的 `.cpp/.cppm/.h/.inl` 保持 UTF-8 BOM + CRLF；不用 `sed -i` 改源码；新增源文件注册 `Inkeys.vcxproj`/`.filters`（headless 需要时同步）；着色器只提交 `.hlsl`，不提交 `.cso`。

## 0. 基线

- [ ] 完整构建；基线门禁记录到 `research/baseline-gates.md`（design §7 回归清单）；Release 构建下记录橡皮跨档烘焙耗时、悬停提交频率、墨迹输入到提交延迟基线。

## 1. S3a Draw3 D2D 与 UI3 工厂来源（回滚点 R1）

- [ ] `GraphicsDeviceResources` 增加单线程 D2D 工厂／设备／上下文，随设备创建与丢失重建；Draw3 线程独占。
- [ ] `UIRendering` 几何与描边样式改为取当前上下文的工厂（需要时 QI `ID2D1Factory1`）；几何缓存按“工厂 + 设备代次”；审计无上下文创建点。
- [ ] Draw3 侧 D2D 代次命名空间与 UI3 分开。
- [ ] D2D 绘制顺序：解除冲突绑定 → 绘制 → `EndDraw` 结果处理 → `SetTarget(nullptr)` → D3D 状态完整重绑；核对各 pass 状态设置。
- [ ] 自检：HARDWARE、WARP 上像素对照（固定 DPI、alpha、文字抗锯齿）；注入 `D2DERR_RECREATE_TARGET` 与设备移除。
- [ ] 门禁 → 自审 → Codex → 提交。

## 2. S3b 层模型、DComp 子 visual 与命中版本（回滚点 R2）

- [ ] 层类型、层表随目标建立／释放；容量扩缩规则 headless 用例。
- [ ] DComp V1 树增加上层容器与块 visual、composition surface 更新规则（design §2.2）；按需 `Commit`；纳入退休与恢复。
- [ ] 候选／已提交两版本；`Commit` 成功推进命中、失败丢弃候选并整层重画（design §2.3）；故障注入用例。
- [ ] 门禁 → 自审 → Codex → 提交。

## 3. S3c 墨迹解析／最终合成边界与手动合成（回滚点 R3）

- [ ] 合成拆为“墨迹解析”与“最终画布合成（背景 under pass）”两段（design §3.1）；读回验收活动橡皮、半透明荧光笔、冷页占位、滚动条带。
- [ ] `cleanCanvas` 生命周期（桌面按需、白板常驻）与四种情况断言（design §3.2）。
- [ ] 手动合成一次提交、命中按成功提交区域发布、ULW 部分成功处理、HWND flip 回退的损伤处理（design §3.3）。
- [ ] 门禁 → 自审 → Codex → 提交。

## 4. S3d 光标层（回滚点 R4）

- [ ] 光标、激光笔尖、调试标记迁到光标层各块；DComp 路径退出收敛循环与平移不可滚动集合。
- [ ] 光标提交节奏（每显示刷新周期最多一次）；光标呈现策略查询（含白板移动模式改用系统光标）。
- [ ] ④ 实测并按结果实现预烘焙或 GPU 生成；⑤ 激光抽动测量与结论；③ 评估。
- [ ] 新自检 `--draw3-layers-test`；回归清单。
- [ ] 门禁 → 自审 → Codex → 提交。

## 5. S3e 目标输入路由与形状编辑层（回滚点 R5）

- [ ] 协调器“已路由”状态与 `TargetInputRouter`（design §5.1）：有序事件、Down 前 Up 已到达、身份冻结、Down owner 固定、同线程／邮箱两种消费、邮箱终态不丢、取消与注销确认；不使用拒收观察通道。
- [ ] 路由全部用例（同轮 Down/Up、Down 前 Up、跨区拖动、失焦、失去捕获、切环境、邮箱拥塞、接触中注销）。
- [ ] `ShapeEditorSurface` 移到绘制线程；快照与 `ViewTransform` 直读；动作 sink 接控制器；光照唤醒改 `PublishControlWake(Layer)`；作为路由提供者。
- [ ] 工具恢复触发点移到快照发布回调；主栏联动保留。
- [ ] 删除 SelectionOverlay 窗口、客户端、Z 序放置代码与相关测试；形状编辑自检改为 Draw3 宿主。
- [ ] 门禁（含形状系列）→ 自审 → Codex → 提交。

## 6. S3f 调度、waitable／DWM 相位、休眠、调试框与规范（回滚点 R6）

- [ ] 层时钟与 `Layer` 唤醒种类；两条时间线（design §6.2）；waitable 只约束画布；DWM 相位对齐范围。
- [ ] 上层工作单元、EMA 预算、50 ms 保底（design §6.3）；headless 调度用例；AC 指标采集（提交次数、墨迹延迟、上层最长推迟、单元耗时）。
- [ ] 每层休眠锁存与红／绿／蓝框；蓝框常量提到 UI3 公共。
- [ ] 层诊断与路由／准入诊断（带事务 ID 与场景身份）。
- [ ] 更新 `draw3-cursors.md`、`shapes.md`、`draw3-integration.md`、`ui3-layers.md`、`canvas-pan.md`。
- [ ] 全量门禁；`git diff --check`；BOM + CRLF；父任务地图登记 S3 状态与最终集成待验项（Win7 Aero／Basic 下上层、Independent Flip 观察、D2D 在 WARP 与 Win7 PU 上、橡皮跨档与激光实测）。
- [ ] 经用户授权后提交。

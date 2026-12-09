# 白板交换链：FLIP_SEQUENTIAL 还是 FLIP_DISCARD（2026-11-28）

> 用户提问：Win8 及以上（第3步后白板在独立窗口、DComp 合成树中）应使用哪种 FLIP 交换链。两类场景：翻页与画布平移需要大范围重绘；书写只刷新小块脏区。性能第一。Win7 不考虑。
> 依据：微软文档原文（2026-11-28 下载）与当前代码（`e302280b`）。

## 结论

**继续使用 `DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL`。** 不建议换成 `FLIP_DISCARD`。

## 文档事实

1. `FLIP_DISCARD` **不能用于局部呈现**：“This flag cannot be used with multisampling and partial presentation.”（`DXGI_SWAP_EFFECT` 枚举文档）。局部呈现就是 `Present1` 的脏矩形与滚动矩形。用了 `FLIP_DISCARD`，每一帧都必须完整重画整个后台缓冲。
2. `FLIP_DISCARD` 在 D3D11 下 **Windows 10 起**才支持；`FLIP_SEQUENTIAL` 从 Windows 8 起支持。用 `FLIP_DISCARD` 时，Win8/8.1 仍要保留 `FLIP_SEQUENTIAL` 路径。
3. `FLIP_SEQUENTIAL` + 脏矩形的契约：应用必须保证**本帧脏矩形内的每个像素都是最新的**；运行时会把“上一帧脏区减去本帧脏区”的部分从上一帧拷进当前后台缓冲（“The runtime copies only the differences between updated areas of the previous frame and updated areas of the current frame onto the current back buffer”，DXGI 1.2 presentation improvements）。脏矩形同时减少系统合成所需的像素量与内存带宽。
4. `FLIP_SEQUENTIAL` 还支持**滚动矩形**（`pScrollRect` + `pScrollOffset`）：由运行时把上一帧的一块区域平移拷到新帧，应用只需画新露出的条带。滚动只在 flip 模型下可用，而 `FLIP_DISCARD` 又不允许局部呈现，所以实际上只有 `FLIP_SEQUENTIAL` 能用。
5. `FLIP_DISCARD` 的唯一额外好处：DirectFlip 的“反向合成”。窗口上方有其他内容时，DWM 可以直接把其他内容画到应用的缓冲上再送显，而不是整帧拷进自己的缓冲（“for best performance, use DXGI flip model”文档）。两种模式在应用独占屏幕时都能 DirectFlip/Independent Flip。

## 对照 Inkeys 的两类场景

| 场景 | FLIP_SEQUENTIAL | FLIP_DISCARD |
| --- | --- | --- |
| **书写**（最频繁、对延迟最敏感，脏区通常很小） | 只合成脏矩形；DWM 只重新合成脏矩形；运行时只补拷上一帧的小块脏区 | 每帧都要合成整个 4K 缓冲（L2 + L1/L0 的 BGRA8 与 R16F 全部读一遍），DWM 也按整窗处理。4K 下每帧要读约 200 MB、写 33 MB，120 Hz 时带宽约 28 GB/s，对核显是很重的负担 |
| **翻页、大范围平移** | 整帧呈现，与 DISCARD 工作量相同；还可以用滚动矩形只画新露出的条带（C2b 的“复用上一帧”可以直接利用） | 整帧呈现；窗口上方有其他内容（例如主栏）时，硬件合适就可能走反向合成 DirectFlip，省一次 DWM 拷贝 |

DISCARD 唯一的潜在收益落在大范围重绘的帧上，而且取决于硬件和窗口布局；它的代价则落在最频繁、最敏感的书写帧上。就“性能第一”而言，SEQUENTIAL 更合适。

## 现有代码已符合 SEQUENTIAL 契约

- DComp 主链为 `FLIP_SEQUENTIAL`、2 个缓冲（`Draw3.TransparentPresentation.cpp:2067`），局部呈现时把脏矩形交给 `Present1`（`:2248`）。
- Renderer 每帧从常驻的 L2/L1/L0 图层把**脏矩形内的全部内容**重新合成进后台缓冲，满足“脏矩形内每个像素都是最新的”这一要求；未变区域由运行时从上一帧补拷，不需要应用自己追踪前一帧脏区。

## 建议记入后续阶段（未验证，仅供评估）

0. **滚动矩形支持范围**（2026-11-28 补充，`DXGI_PRESENT_PARAMETERS` 文档原文）：“The scroll rectangle and offset are not supported for the DXGI_SWAP_EFFECT_DISCARD or DXGI_SWAP_EFFECT_SEQUENTIAL present option.” 即 DComp 的 `FLIP_SEQUENTIAL` 支持，Win7Dwm 的 `SEQUENTIAL`（bitblt 模型）不支持，只能用脏矩形；`FLIP_DISCARD` 不允许局部呈现，也不支持。文档还要求：应用必须更新脏矩形内的每个像素，不得写脏矩形以外的像素；脏矩形与滚动区重叠时以脏矩形为准。用户已决定平移视口始终为整数，C2b 在 DComp 路径采用滚动矩形（见 C2b `design.md` §3）。

1. **C2b 评估滚动矩形**：平移时用 `pScrollRect`/`pScrollOffset` 让运行时平移上一帧，应用只画 L 形条带。限制：偏移是整数像素，运动中视口需取整（与“运动中可以是小数、停下必须取整”的已定方向需要协调）；L2 本身也要跟着平移，或改为环形寻址。
2. **第3步评估 DComp 虚拟表面**（`IDCompositionVirtualSurface`）：白板移到独立 DComp 树之后，落定内容可以放进稀疏、分块的虚拟表面，平移只改 visual 偏移，缩放只改 visual 变换，由合成器完成，应用不重画；`Trim` 可以释放视口外的分块。它与 C2 的“缓存跟随画布、移出视口可释放”“缩放先拉伸后变清晰”高度契合。需要评估：Draw3 的算子图层（L0/L1）如何与之配合、内存占用、Win8.0 的可用性。
3. 第3步落地后，用 PresentMon 确认白板平移与书写时的呈现模式（Composed Flip / Independent Flip），再决定是否需要进一步优化。

## 来源

- `DXGI_SWAP_EFFECT` 枚举：https://learn.microsoft.com/en-us/windows/win32/api/dxgi/ne-dxgi-dxgi_swap_effect
- DXGI 1.2 presentation improvements（flip 模型、脏矩形、滚动矩形）：https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/dxgi-1-2-presentation-improvements
- For best performance, use DXGI flip model：https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/for-best-performance--use-dxgi-flip-model
- `DXGI_PRESENT_PARAMETERS`：https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_2/ns-dxgi1_2-dxgi_present_parameters

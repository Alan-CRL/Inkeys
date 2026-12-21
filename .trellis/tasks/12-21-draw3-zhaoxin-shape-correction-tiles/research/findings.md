# 兆芯形状纠正重复瓦片调查

代码基线为 `dev` 的 `182e06c9`。本轮对现象做了两次只读排查，并在仓库外编译运行了无窗口 D3D11 探针。

> **2026-12-21 复核更新（Claude）：** 用户补充的录屏表明首要假设应改为下文「视频复现与首要假设更新」一节的**暂存池多切片清除**。本文件后面「根因假设与区分方法」一节保留为原始记录，其中的首要假设已降为次要候选。

## 视频复现与首要假设更新

### 录屏观察

用户提供同一 KX-7000 设备的录屏 `录制_2026_12_21_17_49_29_262.mp4`（3840×2160，约 44 s，附件未入库）。关键帧存于 [video-frames/](video-frames/)。下表的红色像素按每 3 帧统计，阈值为 `R > 170, G < 90, B < 80`，统计范围为 4K 全帧。

| 时刻 | 红色像素 | 事件 |
| --- | --- | --- |
| 19.4–20.3 s | 约 0.4 万 → 1.5 万 | 画第 1 个圆 |
| 20.47 s | 1.46 万 → 1.42 万 | 第 1 次纠正，画面正常 |
| 21.2–22.0 s | → 2.5 万 | 画与第 1 个圆重叠的第 2 个圆 |
| 22.37 s | → 18.2 万 | 第 2 次纠正，出现杂块 |
| 25.07 s、29.07 s | → 31.7 万、57.2 万 | 再画线条并纠正，杂块逐次增多 |
| 30.27 s | 0.37 万 | 清空 |
| 31.97 s、33.97 s、36.67 s、38.17 s | 正常、16.2 万、60.0 万、76.1 万 | 第二轮重复同一规律 |

- 两轮都是第 1 次纠正正常、第 2 次起出现杂块，之后每次纠正都增多，属于可稳定复现的确定性故障。
- 坏块与 256×256 合成瓦片严格对齐，4K 全分辨率下坏块宽度正好 256 px。同一时刻所有坏块的图案相同。[4K 局部](video-frames/t22.4-4k-crop-x1700-y600.jpg)
- 坏块只出现在被两个及以上可见项同时覆盖的瓦片。第 2 次纠正后，两个圆重叠的左右两列损坏，中间一列每块只有一个圆经过，保持干净。[纠正前](video-frames/t22.2-before-2nd-correction.jpg) · [纠正后](video-frames/t22.4-after-2nd-correction.jpg)
- 杂线是笔宽一致的直线和不同曲率的弧段，像多块瓦片、多个图形的局部碎片在同一个瓦片坐标系里叠加。
- 第 2 次纠正时，受影响瓦片内的可见项只有两个已纠正的形状对象，没有可见的普通笔迹。

### 对应代码

- `BuildNodeByOrderedItems` 在叶内只有 1 个贡献项时，用单切片 RTV 先 `ClearOperator`，再 `RasterItem` 直接写目标槽。贡献项为 2 个及以上时，先 `EnsureItemPool`、`ClearItemPool`，各项以 `clearFirst=false` 依次光栅化到暂存池切片 0、1、2…，再逐级 `ComposeOperator`。 [叶构建](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.InkHistoryGpu.cpp#L1169)
- `ClearItemPool` 用 `addRTVAll`、`retainRTVAll` 各调用一次 `ClearRenderTargetView`。这两个视图是 `TEXTURE2DARRAY`、`FirstArraySlice=0`、`ArraySize=kCompositionLeafItemCount`（32）的多切片 RTV，也是 Draw3 中唯一的多切片 RTV。其他清除都使用单切片视图或 `ClearView`。D3D11 规定 `ClearRenderTargetView` 清除视图覆盖的全部切片。 [暂存池创建与清除](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.InkHistoryGpu.cpp#L679) · [池大小](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.InkHistory.cppm#L32)
- 有序回放路径同样依赖 `ClearItemPool`，每 32 项循环一次，再把池切片直接 `ApplyOperator` 到 L2。 [有序回放](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.InkHistoryGpu.cpp#L1141)

### 首要假设

**兆芯驱动对多切片 RTV 执行 `ClearRenderTargetView` 时，只清除了第 0 片，或者清除对非零切片不生效。** 依据：

- 第 1 片及以后的切片从未被清。第 2 个及之后的贡献项按算子混合累加进同一片，Add 累加、Retain 趋零。各瓦片、各次纠正以及后台预建节点画入的碎片都留在里面，因此在同一瓦片坐标系里叠出杂线。
- 所有多贡献瓦片都从同一组池切片合成，所以图案相同。累积内容和多贡献瓦片都随使用增加，所以每次纠正杂块增多。
- 单贡献项走单切片清除，所以第 1 次纠正和中间一列正常。
- Adreno 和 WARP 正确实现了多切片清除，所以其他设备无法复现。上一轮离屏探针覆盖了单切片 SRV 采样、L2 矩形清除和兼容上传，没有覆盖多切片 RTV 清除。
- 尚未在兆芯上读回证实。也存在另一种可能：驱动按多切片 RTV 清除正常，但后续单切片 RTV 写入的数据落到了错误位置。这两种情况都由下方探针区分。

### 原有假设的复核

- **单切片 SRV 采样串片**（原首要假设）：无法单独解释"第 1 次正常""只坏多贡献瓦片""逐次增多"，降为次要。原提议让兆芯纠正绕开纹理数组；如果连带绕开暂存池，可能碰巧生效，但没有对准根因，而且普通撤回、平移的预建节点仍会走暂存池。
- **兼容上传覆盖偏移 0 的数据冒险**（复核时曾提出）：第 2 次纠正的受影响瓦片只含画布坐标的形状对象，即使读到别的图元，也会画在正确位置，无法产生杂线，降为次要。
- 现场启动日志仍未取得，`compatibleUpload` 和 `ClearView` 的实际取值未知。

### 缩小范围的验证（按成本排序）

1. **现有版本，不改代码。** 在同一设备上分别做两次对照，每次改完设置后重启，并按录屏步骤复现：画圆 → 纠正 → 画重叠的圆 → 纠正。
   - 关闭「为兆芯设备启用兼容模式」，启动档不要选「硬件加速（兼容一）」。按首要假设，杂块仍会出现，从而排除兼容上传。
   - 关闭「启用绘图硬件加速」，改走 WARP。按首要假设，杂块消失，从而确认问题出在硬件驱动。
   - 两次都附上启动日志的 `Draw3 操作层局部清除` 行（`driver=`、`vendor=`、`compatibleUpload=`、`ClearView=`）。
2. **无窗口探针（已完成）。** [zhaoxin-probe/](zhaoxin-probe/README.md) 提供独立的 `zhaoxin-probe.exe`（x64、静态 CRT、不依赖着色器文件）。它覆盖多切片 RTV 整组清除、单切片逐片清除对照、单切片 SRV 采样，以及暂存池生产形态的多轮合成。在兆芯上双击运行，就会在同目录生成文本报告，逐项给出通过或失败。本机 Adreno 与 WARP 全部通过；在模拟"只清第 0 片"的自检模式下，关键项按预期失败。用法与判读见该目录的说明。原 [tile-probe.cpp](tile-probe.cpp) 保持不变。
3. **修复包。** 按录屏步骤，第 2、3 次纠正后重叠瓦片应无杂线。同时覆盖撤回、重做和白板平移。

## 现场观察

- 用户提供 `QQ_VGqs2xuOFU.png`（734×392）和 `QQ_aiN9IgC8eD.png`（823×518）。截图来自同一兆芯设备，桌面上的圆弧仍可见，红色杂线以矩形块叠在墨迹中。两图是同一场景的两份截图，无法当成两次独立复现。
- 像素比对使用红色阈值 `R > 170, G < 85, B < 65`。在 60×60 的块内比较红色像素集合，第一图横向平移 149 px、纵向平移 75 px 时，交并比分别约为 0.87、0.91。第二图横纵各平移 75 px，分别约为 0.84、0.88。取样起点均为截图中的 `(469, 172)`。交并比为两组红色像素的交集大小除以并集大小。
- Draw3 合成瓦片为 256×256 渲染像素。截图缩放未知，可确认的是规律性的二维平移重复。现场 GPU 驱动、`compatibleUpload`、`ClearView`、透明呈现后端和本次重画的 `path` 均未取得。截图中的硬件信息只能用于识别现场设备，实际 Draw3 设备需以启动日志为准。 [瓦片配置](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.InkHistory.cppm#L28)

## 已核对的调用链

1. `applyShapeCorrection` 在预演历史中提交条件原稿和替换图形，合并原稿可见性变化与新图形涉及的瓦片，再调用 `RestoreComposition` 写回 L2。CPU 缓存键含瓦片坐标、节点及瓦片代次。改变历史可见性会使相关瓦片换代。静态检查未发现这些代码把不同瓦片按同一 CPU 缓存键读取。 [纠正提交](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp#L31859) · [L2 写回调用](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp#L31918) · [缓存键](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.InkHistoryGpu.cpp#L269) · [代次更新](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.InkHistory.cpp#L870)
2. 成功纠正后，默认恢复路径逐块清除 L2，再应用完整历史范围。无屏障的完整范围即使只有少量历史项，也能进入 `CachedNode`。若叶内只有一个贡献项，`BuildNodeByOrderedItems` 会直接将它光栅化到目标缓存切片。纹理页最多 64 个切片，按递增顺序入空闲槽，分配从末尾取，因此干净画布上的第一次纠正也可能使用非零物理切片。 [范围拆分](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.InkHistory.cpp#L1043) · [槽分配](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.InkHistoryGpu.cpp#L720) · [单项光栅化](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.InkHistoryGpu.cpp#L1186) · [逐块恢复](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.InkHistoryGpu.cpp#L2407)
3. `CreateOperatorPage` 为每个物理切片做单切片的 RTV 和 SRV。RTV 负责写入该块，`ApplyMappedOperator` 绑定对应 SRV 给 `type == 15` 像素着色器，着色器采样视图内的第 0 层。采样到的颜色 `Add` 与保留系数 `Retain` 通过双源混合写入 L2，结果为 `Add + Retain × L2`。视图内索引 0 符合 D3D11 的视图相对寻址语义。 [单切片视图](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.InkHistoryGpu.cpp#L627) · [绑定与写回](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.InkHistoryGpu.cpp#L897) · [类型 15 着色器](../../../../Inkeys/Inkeys/Drawing/Draw3/Assets/inkPixelShader.hlsl#L502) · [Direct3D 视图规范](https://microsoft.github.io/DirectX-Specs/d3d/archive/D3D11_3_FunctionalSpec.htm#ResourceViews)
4. 兼容上传由实际 HARDWARE 设备和 VendorId `0x1D17` 加开关触发，也可由硬件加速「兼容一」强制触发。WARP 始终使用常规上传。兼容路径把 InkData 建为 3.2 MB 的 `DEFAULT` 结构化缓冲区，图形每批按实际字节数从 offset 0 执行 `UpdateSubresource`。圆和常规矩形在满足解析绘制条件时分别只需要一个 64 字节图元。单个错误图元难以单独解释截图中密集、跨块重复的杂线。 [模式门禁](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.Renderer.cpp#L54) · [图元上传](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.RendererShapes.cpp#L296) · [解析图元](../../../../inkStrokeModelerTest/draw3/shape_core.cpp#L667) · [UpdateSubresource 合同](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-updatesubresource)

## 根因假设与区分方法（原始记录，首要假设已由上文更新）

**首要怀疑是用于 L2 写回的颜色瓦片内容发生串用。** 如果多次 `ApplyMappedOperator` 各自使用正确的屏幕目标矩形，却从同一错误或残留的颜色切片取得 `Add`，会出现同一图案的规则平移。待区分的是，纹理已经在 RTV 写入或清除时被污染，还是 SRV 采样了错误的切片。两种机制都尚未在兆芯上验证。

- 若能做目标机读回，比较两处异常瓦片对应的实际纹理位置（page、slice）与 `ApplyMappedOperator` 前的实际 Add 像素。也可把同一物理切片复制到单独的 2D 暂存纹理，再与单切片数组 SRV 的采样输出比较。应记录瓦片坐标、page、slice、路径和前后像素结果，避免只凭最终画面区分写入与采样。
- 另一个能直接重复相同内容的候选是清除回退。L2 的局部清除优先使用 `ClearView`，能力不足时，会从同一块已清为透明的暂存纹理执行 `CopySubresourceRegion`。如果该源块有残留，会反复复制同一内容。图形材质层和合成层另有矩形 `ClearView` 与整层清除分支。现场没有 `ClearView=`，不能确定走了哪条分支。清除问题和纹理数组问题也可能同时出现。 [L2 清除](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.InkHistoryGpu.cpp#L960) · [图形暂存清除](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.RendererShapes.cpp#L172)
- 兼容上传仍是独立候选。该分支确实改变了硬件执行路径，但从源码没有发现此次形状图元的字节边界或偏移错误。在 HW 保持同一适配器的条件下分别启用和关闭兼容上传，可以单独验证这一变量。选择「硬件加速（兼容一）」会强制打开，不能作为关闭兼容的对照。 [启动模式设置](../../../../Inkeys/IdtMain.cpp#L4453)
- 若现场仍不可用，窄范围的兼容方案候选是让兆芯上的**纠正落地和对应恢复路径**绕开纹理数组缓存，验证现有直接回放能否保留原功能。保留兼容上传这个变量，以免把两个假设混在同一改动。普通的有序瓦片回放仍可使用纹理数组，不能视为已经绕开。直接回放本身会借用 L0/L1，并仍依赖 L2 清除，后续设计需检查落地、失败回滚、撤回重做和画布状态。 [恢复分支](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.InkHistoryGpu.cpp#L2570) · [直接回放](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.InkHistoryGpu.cpp#L1009)

如果已有现场日志，优先查初始化日志 `Draw3 操作层局部清除` 中的 `driver=`、`vendor=`、`compatibleUpload=`、`forced=` 和 `ClearView=`。开启「图形识别诊断日志」会在成功纠正时记录 `path=composition_cache`、`composition_rebuild` 或 `ordered_tile_replay` 等结果。汇总的 `path=` 不能替代逐块读回。 [初始化日志](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.Renderer.cpp#L1374) · [纠正日志](../../../../Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp#L32016)

## 离屏验证

保留[实际运行的探针源码](tile-probe.cpp)。它直接编译仓库的墨迹 VS/PS 和图形 VS/PS，在临时目录运行，没有创建 HWND 或交换链。

| 后端 | 特性级别与能力 | 类型 15 写回切片 0、62、63、1 | L2 矩形清除 | 连续 16 次图元上传 |
| --- | --- | --- | --- | --- |
| 本机 Qualcomm Adreno HARDWARE | FL 11.1，ClearView=1 | 262,144 像素，0 差异 | 0 差异 | DEFAULT 与动态 DISCARD 对照，0 差异，14,768 个像素的 alpha 非零 |
| WARP | FL 11.1，ClearView=1 | 262,144 像素，0 差异 | 0 差异 | DEFAULT 与动态 DISCARD 对照，0 差异，14,768 个像素的 alpha 非零 |

探针退出码 0。两边均未启用 D3D Debug Layer。第一项先把不同颜色写入数组物理切片，再执行实际类型 15 的采样和双源合成；第三项连续提交实际图形 VS/PS，对照相同的 64 字节结构化图元在两种上传方式下的最终像素。验证覆盖这些 D3D 操作，尚未运行完整形状纠正事务、`ClearView=0` 回退、窗口呈现或兆芯真机。结果说明同一调用组合在两个可用后端能正确工作，无法确认兆芯驱动的具体表现。

在 Windows 的 Visual Studio Developer PowerShell 中，从仓库根目录运行下列命令可重复探针。使用与本机架构相符的开发环境。着色器去 BOM 的临时副本与仓库的 FXC 处理方式一致。

```powershell
$task = '.trellis/tasks/12-21-draw3-zhaoxin-shape-correction-tiles'
$assets = (Resolve-Path 'Inkeys/Inkeys/Drawing/Draw3/Assets').Path
$probeDir = Join-Path ([IO.Path]::GetTempPath()) ('inkeys-tile-probe-' + [guid]::NewGuid())
New-Item -ItemType Directory -Path $probeDir | Out-Null
Copy-Item -LiteralPath (Join-Path $task 'research/tile-probe.cpp') -Destination $probeDir
$files = 'inkVertexShader.hlsl', 'inkPixelShader.hlsl', 'ink.hlsli', 'EraserGripVisual.h',
    'shapeVertexShader.hlsl', 'shapePixelShader.hlsl', 'shape.hlsli'
foreach ($name in $files) {
    $content = [IO.File]::ReadAllText((Join-Path $assets $name))
    [IO.File]::WriteAllText((Join-Path $probeDir $name), $content, [Text.UTF8Encoding]::new($false))
}
Push-Location -LiteralPath $probeDir
try {
    cl /nologo /std:c++17 /EHsc /O2 tile-probe.cpp d3d11.lib dxgi.lib d3dcompiler.lib
    if ($LASTEXITCODE -ne 0) { throw "探针编译失败（$LASTEXITCODE）" }
    & (Join-Path $probeDir 'tile-probe.exe') $probeDir
    if ($LASTEXITCODE -ne 0) { throw "探针运行失败（$LASTEXITCODE）" }
} finally {
    Pop-Location
}
```

## 项目约束

后续直接读取 [Draw3 实际设备及兼容上传约束](../../../spec/native-desktop/draw3-integration.md) 与 [CPU/GPU 数据合同](../../../spec/shaders/cpu-gpu-contracts.md) 的相关章节。两份完整文件超过 Trellis 单文件注入上限。

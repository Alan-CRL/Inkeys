# C3 终审记录（2026-12-01）

范围：基线 `f2d19371` → C3a `26111c30`、文档 `1093803c`、C3b `6c8fcc39`、C3c `f912cce0`、C3d（暂存，提交因 1Password 签名失败待重试）＋终审修复（工作区未暂存）。

## 审查方式

- Claude 独立审查：合并改动范围、受限文件（`Bar.*`、`SelectionOverlay.cpp`、`Whiteboard.cpp`、`Other.Config.cpp`、`Setting.Controls.cpp`、`ShapeInteraction.h`）未触碰；新增符号引用统计（发现未使用的 `ContactAreaPathName`）；源文件编码（UTF-8 BOM + CRLF）。
- Codex（`gpt-6.2-sol`，High，`service_tier=default`，只读）整体终审：合起来看无产品行为回归，与 `refactoring/drawpad-ui`（本地 `d79c8668`）合并风险小；工程文件与父任务 `task.json` 会有重叠，合并时保留两边记录。

## 终审发现与处理

| 发现 | 处理 |
| --- | --- |
| R1：后停缓存、瓦片恢复、空闲概览仍各自取当前页/画布 | 改为 `resolveCanvasFrameView()`；`Run()` 外成员函数（如 `DrawWhiteboardPatternUnder`）与写视口的 `beginViewportRefresh` 作为已知保留写入规范，第三步搬槽时收口 |
| R4：`Cancel` 语义、停止时未读在途落下未验 | PRD R4 写明 `Cancel`/`Stop` 语义；自检新增停止时未读在途落下（计入丢弃、无样本） |
| R3/AC4：规范把 `Present` 成功写成“已提交/上屏”；形状快照无视图修订 | 四态表改为“Present 返回成功”并写明 ULW 累计、DComp 遮挡；`Host.h` 注释修正；AC4 改为沿用 `ShapeUiIdentity` |
| R4：会话默认后端可能与产品配置不同 | 选项注释与规范写明调用方须传入产品配置的输入偏好与大屏模式 |
| RTS 笔/鼠标报告原始宽高时路径为 Unknown | 任何设备报告宽或高即为 `RtsPacket`，`RtsNotReported` 仅用于触摸 |
| R5：画布身份与呈现日志无法对齐 | `[Draw3Diag][present]` 事件行加 `canvasView=<修订>` |
| `ContactAreaPathName` 未使用 | 删除 |
| 研究文档行尾空格 | 保留：为用户原文 Markdown 换行写法 |
| 确认轮：写前补齐仍直接取页与画布；AC5 措辞与 Cancel/Stop 语义不一致；R3 正文仍要求形状快照视图修订；R5 无新增结果分类 | 写前补齐改用解析函数；PRD/规范写明 C3b 覆盖边界与保留项；AC5 按最终语义重写，停止报告加 `cancelledSamples` 并在两后端自检中断言；R3 正文改为沿用 `ShapeUiIdentity`；R5 记录为调整（沿用既有分类，第三步按需补） |

## 门禁（终审修复后）

- 完整 `InkeysRepo.sln` `Debug|ARM64` 构建通过（本机增量链接偶发 `LNK1000`，重跑即可）。
- 产品自检全部 exit 0：`--draw3-contact-measurement-test`、`--draw3-control-fence-test`、`--draw3-palm-eraser-test`、`--draw3-pan-scroll-test`、`--draw3-pan-shift-test`、`--draw3-history-raster-test`、`--draw3-page-overview-test`、`--draw3-tile-readiness-test`、`--draw3-whiteboard-pattern-test`、`--draw3-cold-flip-benchmark`；终审前另跑 `--draw3-pan-scroll-swapchain-test`、`--draw3-canvas-debug-test`、`--draw3-laser-resources-test`、PPT 系列、`--draw3-whiteboard-storage-test`、`--draw3-parked-desktop-exit-test` 全部通过。
- `--draw3-hidden-test`：与基线相同，`0xE143001D`，FAIL 名称集合不变（`CheckPenPhysicalRelease` 系列，部分时序抖动）。
- `InkeysHeadlessTests --no-window`：终审修复后全量通过（exit 0）。headless 曾有一次 `[CanvasDebug] an idle stable plate stops refreshing`，单独连跑 5 次均通过，判为时序抖动，与 C3 无关。

## 留给最终集成（实机）

- Win7 RTS（方向判定改为按实例窗口）、WM_POINTER 真实消息路径。
- 测量窗口与全屏 RTS 画布叠窗时的命中路由，及测量时产品画布零落笔（AC6 调整）。
- 红外屏测量值；DComp/Win7Dwm/ULW 三后端像素不变。
- hidden test 基线 `0xE143001D`（C2.4 后抬笔/断触接续断言）需另开任务修复，否则其后续 DComp/ULW、工作区与选择态用例不会执行。

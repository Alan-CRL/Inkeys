# 图形识别完善

## Goal

把 `feature/recognition` 上的手绘图形识别从“保守的水平矩形 MVP”完善为可用功能：修正后的原稿能随文件保存并在回读后撤回找回；手绘图形能被宽松而准确地识别，同时不误改圈画与书写；支持常见图形。

## Background

- 2026-12-09 用户提出本任务，包含三个方面，先细化第二点。
- 现状核查（2026-12-09，只读）：识别仅输出水平/竖直空心矩形，普通笔抬笔后常开自动尝试，没有面向用户的开关；会话内纠正后按一次撤回可回到原稿；保存时原稿被丢弃。
- 既有任务：`08-20-opencv-vision-recognition`（planning）及其子任务 `08-20-draw3-axis-aligned-rectangle-recognition`（in_progress）。本任务不改动它们的状态，是否归档由用户决定。

## Task Map

| 子任务 | 内容 | 状态 |
| --- | --- | --- |
| `12-09-recognition-source-persistence` | 原稿按 UInk 1.1 持久化与回读 | 待规划 |
| `12-09-recognition-accuracy-intent` | 识别精度、圈画与画图形的判别、分设备参数、回找、用户开关 | 规划完成，待用户确认 |
| `12-09-recognition-more-shapes` | 三角形、圆、椭圆、正方形、正五至八边形，输出为图形对象 | 规划完成，待用户确认 |

顺序约束：后两个子任务按用户决定一并实施，统一的实施计划记在 `12-09-recognition-accuracy-intent/implement.md`。原稿持久化单独规划，与后两者互不阻塞；修正结果改为图形对象后仍走现有图形的保存路径。

## Acceptance Criteria

- [ ] 三个子任务各自的验收标准全部满足。
- [ ] 修正、撤回、保存、冷加载后再撤回，在白板、桌面批注、PPT 批注三个工作区行为一致。

## Open Questions

- 既有两个 08-20 任务如何收尾（归档或并入本任务）。

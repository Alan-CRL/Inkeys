# 识别原稿持久化

## Goal

按 UInk 1.1 INK-15 / SAVE-4 保存与回读被修正隐藏的原稿，使页面冷加载（翻页回读、重启恢复）后仍可按一次撤回找回原稿。

## Confirmed Facts（2026-12-09 只读核查）

- 会话内语义已符合 INK-15：修正时原稿标为条件项并隐藏、追加未标记的修正图形；撤回修正图形后原稿重新显示（`Draw3.DrawingController.cpp:30633`）。
- UInk 编解码层已支持 Ink 与 Shape 的 `renderOnlyWhenLatest` 读写（`uink_codec.cpp:2197`、`uink_codec_encode.cpp:821`）。
- 写盘缺口：`CaptureCanvasTail` 只导出 `visible` 项，也不填 `renderOnlyWhenLatest`，隐藏的原稿不进文件（`Draw3.DrawingController.cpp:1732`）。
- 读盘缺口：导入时该标记只计入回退统计 `latestVisibility`，注释为“忽略”（`uink_draw3_v11.cppm:155`）。
- 修正图形不经 `submitStrokeAppend` 逐笔续接，只递增页修订号（`Draw3.DrawingController.cpp:30763` 附近）；崩溃恢复文件在下一次整页保存前的内容尚未核实。

## Requirements

- TBD（待本子任务规划时细化）

## Acceptance Criteria

- [ ] TBD

## Open Questions

- 崩溃恢复（逐笔续接）路径下，修正后、整页保存前的盘上内容是什么，是否需要处理。

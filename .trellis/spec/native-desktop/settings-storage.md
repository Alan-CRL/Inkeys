# 设置“存储”页

## 1. Scope / Trigger

修改设置“存储”页（`PageId::Storage`）的内容、控件、保存与生效路径，或在该页新增节时使用。配置键与钳制见 [configuration-i18n-and-assets.md](configuration-i18n-and-assets.md)“画布缓存配置合同”；档位数值、发布到 Draw3 与逐步回收见 [draw3-integration.md](draw3-integration.md)“画布缓存预算、档位与逐步回收”；导航位置见 [settings-navigation.md](settings-navigation.md)。

## 2. Signatures

- `Setting.Navigation.h`：`PageId::Storage = 22`；`NavigationMiddleEntries` 中位于“日志与配置”之后、“性能”之前，标签 `SettingsUI.Storage.N`，字形 U+EDA2，无子页。
- `Setting.Pages.h`：`CanvasCacheDraft{tier, customUndoMB, customCompositionMB}`、`bool RenderStorage(CanvasCacheDraft&)`（返回本帧是否有提交的修改）。
- `Setting.Pages.cpp`：`RenderCanvasCacheSection`、`CanvasCacheSizeRow`；行 ID `canvas-cache-tier`、`canvas-cache-undo`、`canvas-cache-composition`。
- `Setting.cpp` 的 `settingTabEnum::tabStorage` 分支：每帧从 `Inkeys::config.Storage.CanvasCache` 读草稿，`RenderStorage` 返回 true 时写回三项、调用 `Inkeys::Drawing::Draw3::ApplyProductCacheBudget()`、再 `QueueConfigWrite()`。

## 3. Contracts

- 本页目前只有“画布缓存”一节（`SettingsUI.Storage.CacheSection`）：
  - 档位：下拉单选（复用 `ComboRow`），五项依次为自动、低、中、高、自定义，说明文案 `SettingsUI.Storage.E`。
  - 撤回缓存、合成缓存两项 MB 数值框：只在档位为“自定义”时可编辑，其他档位原位禁用并显示已保存的值。回车或失焦后提交；不是合法整数时保持原值；超出 `int` 范围按符号取下限或上限；合法值钳到 `CanvasCacheCustomLimits`。值未变化不算修改。
- 保存与生效：写回配置后立即经 `ApplyProductCacheBudget()` 发布到 Draw3（两池一个代次），无需重启；写盘走 `QueueConfigWrite` 的既有队列。设置页不直接调用 Draw3 的单池 setter。
- 预留：页面结构可在“画布缓存”之后追加“占用空间”“日志清理”“过时桌面墨迹清理”等节；这些功能尚未实现，不得在本页放占位控件。
- 设置项只出现在本页；不在性能页等处重复放置。

## 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 档位非“自定义” | 两个数值框禁用，不产生保存 |
| 输入越界或超宽整数 | 钳到上下限后保存 |
| 输入非数字 | 不保存，保留原值 |
| 改档或改自定义值 | 写回配置、发布到 Draw3、排队写盘，各一次 |
| Draw3 未运行 | 只写配置；下次启动按配置解析首代预算 |

## 5. Good / Base / Bad Cases

- Good：新增“占用空间”节时只在 `RenderStorage` 内追加，导航表不变。
- Base：首次进入、仅浏览不修改时不写盘、不发布。
- Bad：在页面里写死上下限数字；先写盘再改配置原子导致发布读到旧值；为“自定义”以外的档位开放数值编辑。

## 6. Tests Required

- `InkeysHeadlessTests.exe --no-window`：`CheckStoragePage`（只渲染一节与三行、无日志行；档位切换；非“自定义”禁用；回车或失焦提交、钳制与保存计数）；导航相关的 `CheckNavigationTree`、`CheckHierarchicalNavigation`。
- `Inkeys.exe --draw3-cache-budget-benchmark` 的 `CheckProductBudgetPublication`：改配置后经 `ApplyProductCacheBudget()` 读回 Draw3 已应用的预算与代次。
- `Scripts/i18n.ps1 check`（`SettingsUI.Storage.*` 20 语言）。以上均不是实际桌面 GUI 验收。

## 7. Wrong vs Correct

Wrong：页面改档后只 `QueueConfigWrite()`，等重启生效。

Correct：写回三项配置后调用 `ApplyProductCacheBudget()`，Draw3 同一帧应用两池新预算，再排队写盘。

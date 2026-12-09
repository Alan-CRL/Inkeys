# 设置画布缓存（绘制·保存页）

## 1. Scope / Trigger

修改画布缓存设置（位于绘制·保存子页 `Section::DrawSave`；原“存储”页 `PageId::Storage` 已隐藏并重定向到此）的内容、控件、保存与生效路径时使用。配置键与钳制见 [configuration-i18n-and-assets.md](configuration-i18n-and-assets.md)“画布缓存配置合同”；档位数值、发布到 Draw3 与逐步回收见 [draw3-integration.md](draw3-integration.md)“画布缓存预算、档位与逐步回收”；导航位置见 [settings-navigation.md](settings-navigation.md)。

## 2. Signatures

- `Setting.Navigation.h`：`PageId::Storage = 22` 不在 `NavigationMiddleEntries` 中，`NormalizeDestination` 将其重定向到 `{Draw, DrawSave}`。
- `Setting.Pages.h`：`CanvasCacheDraft{tier, customUndoMB, customCompositionMB, displayUndoMB, displayCompositionMB}`、`bool RenderCanvasCache(CanvasCacheDraft&)`（只渲染“缓存”节，返回本帧是否有提交的修改）。
- `Setting.Pages.cpp`：`RenderCanvasCache`、`CanvasCacheSizeLine`；行 ID `canvas-cache-tier`，两行容量是其内联区，ID `canvas-cache-undo`、`canvas-cache-composition`。
- `Setting.cpp` 绘制页的 `Section::DrawSave` 分支：每帧从 `Inkeys::config.Storage.CanvasCache` 读草稿，显示值取 `Draw3::ResolveProductCacheBudgetMB(tier)`（自动档用 Host 启动时采集的设备信息；Host 持锁时不等待，按无设备信息解析），`RenderCanvasCache` 返回 true 时写回三项、调用 `Inkeys::Drawing::Draw3::ApplyProductCacheBudget()`、再 `QueueConfigWrite()`。

## 3. Contracts

- 绘制·保存页目前只有“缓存”一节（`SettingsUI.Storage.CacheSection`）：
  - 档位：下拉单选（复用 `ComboRow`），五项依次为自动、低、中、高、自定义，说明文案 `SettingsUI.Storage.E`。
  - 撤回缓存、合成缓存两项常驻在档位行的内联区（切档不改行高）：非“自定义”档位只显示当前档位实际容量文字“N MB”，不出现输入框；“自定义”显示输入框，单位 MB 跟在框后，编辑的是已保存的自定义值。回车或失焦后提交；不是合法整数时保持原值；超出 `int` 范围按符号取下限或上限；合法值钳到 `CanvasCacheCustomLimits`。值未变化不算修改。
- 保存与生效：写回配置后立即经 `ApplyProductCacheBudget()` 发布到 Draw3（两池一个代次），无需重启；写盘走 `QueueConfigWrite` 的既有队列。设置页不直接调用 Draw3 的单池 setter。
- 预留：页面结构可在“缓存”之后追加“占用空间”“日志清理”“过时桌面墨迹清理”等节；这些功能尚未实现，不得在本页放占位控件。
- 设置项只出现在绘制·保存页；不在性能页等处重复放置。

## 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 档位非“自定义” | 只显示容量文字，无输入框，不产生保存 |
| 输入越界或超宽整数 | 钳到上下限后保存 |
| 输入非数字 | 不保存，保留原值 |
| 改档或改自定义值 | 写回配置、发布到 Draw3、排队写盘，各一次 |
| Draw3 未运行 | 只写配置；下次启动按配置解析首代预算 |

## 5. Good / Base / Bad Cases

- Good：新增“占用空间”节时在绘制·保存分支内追加，导航表不变。
- Base：首次进入、仅浏览不修改时不写盘、不发布。
- Bad：在页面里写死上下限数字；先写盘再改配置原子导致发布读到旧值；为“自定义”以外的档位开放数值编辑。

## 6. Tests Required

- `InkeysHeadlessTests.exe --no-window`：`CheckStoragePage`（只渲染一节、档位行及两条内联容量、无日志行；档位切换；非“自定义”无输入；回车或失焦提交、钳制与保存计数）；导航相关的 `CheckNavigationTree`、`CheckHierarchicalNavigation`。
- `Inkeys.exe --draw3-cache-budget-benchmark` 的 `CheckProductBudgetPublication`：改配置后经 `ApplyProductCacheBudget()` 读回 Draw3 已应用的预算与代次。
- `Scripts/i18n.ps1 check`（`SettingsUI.Storage.*` 20 语言）。以上均不是实际桌面 GUI 验收。

## 7. Wrong vs Correct

Wrong：页面改档后只 `QueueConfigWrite()`，等重启生效。

Correct：写回三项配置后调用 `ApplyProductCacheBudget()`，Draw3 同一帧应用两池新预算，再排队写盘。

# Research: 桌面主栏三份“是否在动”清单逐项对照（D5）

- **Query**：逐项对照桌面主栏的推进清单、收集清单、预测包络清单，区分有意差异与遗漏，为 `UiActivityAccumulator` 设计标签掩码
- **Scope**：internal
- **Date**：2026-12-05
- **基线**：工作区当前树（`refactoring/draw`，HEAD `f07c3c0f` + 未提交的 D6/D7 改动；这些未提交改动只涉及 `NextDue`/`ForFrame`，不触及三份清单）。design.md 的行号基于 `9088b985`，已过期，下文全部按当前文件重新定位。

---

## 0. 三份清单在哪里、谁在用

| 清单 | 位置 | 判定语义 | 消费者 |
| --- | --- | --- | --- |
| A 推进清单 | `Bar.RenderLoop.cpp:4597` `AdvanceAnimationsAndDeriveLayout` 全函数；入口 lambda `AdvanceAnimation` 在 `:4657–4677`，逐属性调用集中在 `:4703–4875`，其后还有映射表、按钮、吸附、子面板等 | 本帧 `result.changed \|\| result.active`（`:4668`），累计到局部 `needRendering`；函数返回 `needRendering \|\| promptChanged \|\| geometryChanged \|\| eraserChanged \|\| recallChanged \|\| recallIdleDismissed \|\| statusChanged \|\| panelDamage`（`:6300–6301`） | 桌面：`RenderFrame` `:11333–11334` 再 OR `state.displayTransitionActive`，交 `PrepareLightingAndDemand`（`:6382–6443`）形成呈现需求；外部/白板宿主：`RenderExternal` `:7556` → `active`（`:7589`）→ 是否 Idle（`:7591–7598`） |
| B 收集清单 | `Bar.RenderLoop.cpp:9338–9382` `collectVisibleContentBoundsForWindowSizing` | 推进**之后**读 `!x.IsSame()`；子面板读 `Changed()`（仅 `changed_`） | 为真时重算全可见内容外框（`:9446`、`:9563–9575`），否则复用 `cachedVisibleContentBounds`（`:9576–9581`）。仅桌面 |
| C 预测包络清单 | `Bar.RenderLoop.cpp:7870` `PredictMainBarAnimationEnvelope`，门控布尔 `reserveAnimationEnvelope` 在 `:7899–7933`（另有 `:7883–7898` 的粗细预约） | 同 B：推进后 `!IsSame()`、子面板 `Changed()` | 桌面 `:9719–9721`：决定是否计算预测包络（进 viewport 候选 `:9745–9756`）以及能否收缩历史容量 `CanShrinkIdleBarBacking(..., !reserveAnimationEnvelope && !debugFrameSleepLatch.IsPending() && ...)`（`:9830–9832`）；白板宿主 `:7638–7641`：`hosted->animating` → `Draw3.WhiteboardControlsHost.cpp:626` `capacityAnimating`（纹理只扩不收，见 `.trellis/spec/native-desktop/whiteboard.md:545`） |

关键事实：

1. B、C 只在呈现帧中求值：`CalculateDirtyAndDrawPresent` 先过 `state.presentDecision.ShouldPresent()`（`:8969`），而需求来自 A。所以 **A 是总闸**，B/C 是呈现帧内部的子判定；只出现在 B/C、不在 A 的条件，只有在别的东西维持帧时才起作用。
2. 语义不同：`UiAdvanceAnimation`（`UI3.Animation.cpp:121–183`）进行中返回 `{changed, active=true}`，落地帧返回 `{changed=true, active=false}` 并 `FinishValue`，之后 `IsSame()==true`（`UI3.Animation.cppm:516`）。因此：
   - A 在**落地帧仍为真**（changed）；
   - B/C 对 `state.*` 值读推进后的 `!IsSame()`，等价于本帧 `result.active`，**落地帧已为假**；
   - B/C 对子面板读 `Changed()`（`Bar.Main.cppm:141、307、355、579、651`），而子面板 `Advance` 返回 `changed_ || active_`（如 `Bar.EraserAttribute.cpp:584`、`Bar.RecallAttribute.cpp:231`、`Bar.GeometryAttribute.cpp:737`、`Bar.StatusIndicator.cpp:230`）——B/C 用的是**含落地帧、但不含“dt=0 纯 active”帧**的 `changed_`。
   - 已核对推进之后到 B/C 求值之前（`:6304–9720`、外部路径 `:7357–7640`），B/C 清单内的值都没有被再次 `SetTar`（该区间只有 `bottomDockIndicatorTextWidthDip` 的 `SetTar` `:9099`，它不在 B/C 中），所以“推进后 `!IsSame()` ≡ 本帧 `active`”在当前代码里成立（唯一理论例外：曲线中途恰好 `val==tar` 且无中点，浮点上可忽略）。
3. 现有 `Ui3PropertyRole`（`UI3.PresentationProbe.cppm:189–204`）是**测试探针分类**：只在 `state.finiteObserver` 非空时（产品为空，仅私有夹具安装，`Bar.RenderLoop.cpp:10755`）上报；`Ui3FiniteObserver::ObserveProperty` 对 `Feedback`/`Lighting` 直接忽略（`UI3.PresentationProbe.cpp:1237–1244`）。它的粒度**不能**区分 B/C 需要的类别（例如 `drawAttributePenTypeMenuProgress` 与 `drawAttributeThicknessSliderProgress` 都是 `AttributePreview`，但只有前者在 B/C 中）。D5 需要一套新的活动标签，不能直接复用 `Ui3PropertyRole` 作为掩码。

---

## 1. 逐属性对照表

角色列 = 实际传给 `AdvanceAnimation` 的 `Ui3PropertyRole`（`ChangeValue` 未显式给角色时取当时的 `geometryRole`，`ChangePct` 取 `visibilityRole`，`ChangeColor` 取 `colorRole`；`:4627–4630` 初值 geometry/visibility/content=`AttributePreview`、color=`Feedback`，`:4841` 改为 `Feedback`，`:5155–5156` 改为 `DockDisplay`/`Feedback`）。脏区列：`drawAttributeDirtyKey`、`moreDirtyKey`、`mainMaterialDirtyKey`、`logoDirtyKey` 均等于 `registryDirtyKey`（`PanelMembers`，`:4620–4626、4696、4722`）。

### 1.1 三份都有

| 属性 | 角色 / 脏区 | A | B | C | 备注 |
| --- | --- | --- | --- | --- | --- |
| `morePanelProgress` | AttributePreview / PanelMembers | `:4830` | `:9351` | `:7909` | 顶层浮层 |
| `drawAttributeLaserShellProgress` | AttributePreview / PanelMembers | `:4751` | `:9353` | `:7910` | |
| `drawAttributeLaserOuterThickness` | 同上 | `:4753` | `:9354` | `:7911` | |
| `drawAttributeLaserCoreThickness` | 同上 | `:4755` | `:9355` | `:7912` | |
| `drawAttributeLaserCoreWhiteMix` | 同上 | `:4757` | `:9356` | `:7913` | 名称看是颜色混合，是否改外框未证实；B/C 保守包含 |
| `drawAttributeThicknessPresetNumberProgress` | 同上 | `:4759` | `:9357` | `:7914` | |
| `drawAttributePenTypeExtensionProgress[]` | 同上 | `:4762–4764` | `:9358–9361` | `:7915–7918` | |
| `drawAttributeThicknessPresetCircleDiameter[]` | 同上 | `:4765–4766` | `:9362–9365` | `:7919–7922` | |
| `drawAttributeThicknessPreviewPopupProgress` | 同上 | `:4777` | `:9368` | `:7923` | |
| `drawAttributeThicknessPreviewPopupRetargetProgress` | 同上 | `:4779–4782` | `:9369` | `:7924` | |
| `drawAttributeThicknessFineDialProgress` | 同上 | `:4787` | `:9370` | `:7925` | |
| `drawAttributeAnnotationPopupProgress` | 同上 | `:4816` | `:9371` | `:7926` | |
| `drawAttributeOverflowPopupProgress` | 同上 | `:4818` | `:9372` | `:7927` | |
| `drawAttributePenTypeMenuProgress` | 同上 | `:4822` | `:9373` | `:7928` | |
| `bottomDockTargetIndicatorProgress` | DockDisplay / DockTargetIndicator | `:5786–5788`（另 `:5789–5796` 值变化也置 needRendering） | `:9375` | `:7930` | 桌面另把 `dockTargetIndicatorEnvelopeBounds` 无条件并入容量（`:9708–9709`） |
| 取色器 | A：`colorPicker.Advance` 9 个值 + 2 个按钮（`UI3.ColorPicker.cpp:183–195`），经 `FixedVisualContext` 上报 Geometry→AttributePreview | `:4823–4826` | `:9374` `colorPicker.Active()` | `:7929` 同 | B/C 的 `Active()` 只看 `progress.val != progress.tar`（`UI3.ColorPicker.cppm:106`）；`toneMix`/`hold*`/`display_[]`/按钮只在 A。`observe` 回调对 9 个值都报 `Geometry`，**无法从回调区分 progress** |
| 子面板 ×5 | A：`constructionPrompt`/`geometryAttribute`/`eraserAttribute`/`recallAttribute`/`statusIndicator` `.Advance` 返回值（不经 `AdvanceAnimation` lambda） | `:6132–6170`，`:6300` | `:9346–9350` `Changed()` | `:7904–7908` `Changed()` | 语义差见 §0-2。外部宿主不推进 `statusIndicator`（`:6164` `!externalGraph_ &&`），C 在宿主路径读到的是该 owner 未推进过的 `changed_` |
| 布局时间轴 `mainBarBatch.timeline`、`drawAttributeTimeline` | 非值；推进在 `:6095–6099`（帧末），只上报探针 `:6103–6106` | **不进 needRendering**（仅 `:6191–6194` 小尺寸白板悬停特例） | `:9343–9344` | `:7901–7902` | 见 §2.3 |
| `geometryAttributeTimeline` | 非值 | 同上 | `:9345` | `:7903` | **从未 `Restart`**：全仓仅声明 `:1008` 与推进 `:6095`，恒为不活动，见 §2.2 |

### 1.2 仅 A + B（C 中有条件出现）

| 属性 | 角色 / 脏区 | A | B | C | 备注 |
| --- | --- | --- | --- | --- | --- |
| `drawAttributePenThickness` | AttributePreview / PanelMembers | `:4747` | `:9352` | 只经 `:7894` 进入 `ResolveBarThicknessPreviewReservationMode` | C 仅在 Popup 目标可见时预约，见 §2.1-①（有意） |
| `drawAttributeThicknessSliderNormalized` | 同上 | `:4767` | `:9366` | `:7895` 同上 | 同上 |
| `drawAttributeThicknessPreviewNumberInsideProgress` | **DockDisplay**（经 `DeriveDrawAttributeWidthPopup` 回调 `:5282` 推进，此时 `geometryRole` 已在 `:5155` 改为 DockDisplay；`SetTar` 在 `Bar.DrawAttribute.cpp:3247–3251`） | `:5282` | `:9367` | `:7896` 同上 | 探针角色是 DockDisplay 属于历史遗留归类，不影响产品 |

### 1.3 仅 A（B、C 都没有）

| 属性 | 角色 / 脏区 | A 行 | 归类 |
| --- | --- | --- | --- |
| `barLightMaterial`、`mainButtonLightMaterial` | AttributePreview / PanelMembers（材质变化另标多组键 `:4700–4708`） | `:4703`、`:4710` | 有意：主题明暗/光影，规范要求光影不改窗口（rendering-and-ui.md:738、742） |
| `mainLogoPenColor`（ChangeColor）、`mainLogoDrawingPct`（ChangePct） | Feedback / AttributePreview；PanelMembers | `:4724`、`:4726`；Logo 外观变化另置 needRendering `:4729–4734` | 有意：主按钮内部颜色 |
| `drawAttributePenPreviewMorph` | AttributePreview / PanelMembers | `:4749` | 推断有意（面板内），无注释证据 → 不清楚（低风险） |
| `drawAttributeThicknessHoldRingLockOpacity`/`HoldTextMix`/`HoldExchangeProgress`/`HoldGroupScale` | 同上 | `:4769–4775` | 推断有意：控制行内透明度/缩放（`:5333–5337` 注释“Hold 组在控制行右对齐”） |
| `drawAttributeThicknessSliderProgress`、`SliderTrackOpacity` | 同上 | `:4783`、`:4785` | 推断有意（面板内滑块），无注释证据 → 不清楚（低风险） |
| `drawAttributeThicknessFineDialRecognitionVisibility`/`DwellProgress`/`SelectionProgress`、`thicknessFineDialOld/NewRangeOpacity` | 同上 | `:4789–4799` | 推断有意：外形由 `FineDialProgress`（三份都有）决定，其余为透明度/选中 |
| `drawAttributeThicknessSliderThumbOpacity`/`ThumbScale`/`AccentOpacity`/`CenterDiameter` | 同上 | `:4808–4814` | 不清楚：`ThumbScale` 回弹是否越出面板外框未证实（低风险） |
| `drawAttributeOverflowBadgeProgress` | 同上 | `:4820` | 不清楚：角标位置未核实（`:3587` 只用作提示门槛） |
| `drawAttributeColorPickerEntryPressScale` | AttributePreview（在 `:4841` 之前） | `:4828` | 有意：按压（rendering-and-ui.md:738、742“按压”不改外框）；探针角色未归 Feedback 属历史遗留 |
| `morePanelOpacity` | AttributePreview / PanelMembers | `:4832` | 有意：与 `morePanelProgress` 同一次 `ApplyMainBarMoreTargets`、同时长（`Bar.MainContent.cpp:512–523`），终点相同帧 |
| 全部 `*PressScale`（`drawAttributeSwatch/InfoFeedback[].pressScale`、Brush/SoftPen/Laser/Highlight/PenTypeExtension/FreeLine/Thickness×4/AnnotationClose/OverflowClose、`moreClosePressScale`、`geometry*PressScale`×6） | Feedback；PanelMembers 或 GeometryAttributeGroup | `:4842–4875` | 有意：按压 |
| `shapeMap`/`superellipseMap`/`svgMap`/`pngMap`/`wordMap` 各对象属性 | 按键：MainBar→MainRootGeometry、DrawAttributeBar→DrawRootGeometry、属性/More 子项→AttributePreview、其余 Unspecified；superellipse→MainClickPulse（x/y 为 DockDisplay）；悬停色→Feedback（`:4878–4987`） | `:4878–4987` | 有意（依据规范）：顶层外框变化由布局批次时间轴代表（B/C 读时间轴），悬停/按压/颜色不改外框；逐对象未机械核实 |
| 主栏/More 按钮 `AdvanceButtonVisual` | Feedback / SvgSemantic / MainRootGeometry（`:5128–5146`） | `:5148` | 同上 |
| 悬停 `UpdateButtonHoverVisual`（色块、笔型、粗细档、关闭键…） | 不经 lambda | `:4989–5101` | 有意：hover。注意其 `pct/fill` 在下一帧由映射表推进计入 A |
| `bottomDockIndicatorWord` 文案过渡、`bottomDockIndicatorTextWidthDip` | DockDisplay / DockTargetIndicator | `:5769–5784`、`:5798–5800` | 有意：B 由 `bottomDockTargetIndicatorBoundsVisible`（`:9376`）覆盖，桌面容量无条件并入指示器包络（`:9708–9709`） |
| `pptIdleFade`（ChangePct） | **DockDisplay** / PanelMembers + StatusIndicator | `:6275`（重置时另置 needRendering `:6260–6268`） | 有意：整体透明度 |

### 1.4 不经 `AdvanceAnimation` 入口、三份都不直接列出的动画值

| 属性 | 推进位置 | 与三份清单的关系 |
| --- | --- | --- |
| `displayUiBaseScale`/`displayCenterX`/`displayCenterY` | `ApplyDisplayTransition` `:3066–3075`，原生 `UiAdvanceAnimation`，拖动时冻结 `:3084–3088` | 汇成 `displayTransitionActive`：A 在 `RenderFrame :11334` OR 进来；B `:9340`；C `:7900` |
| `mainBodyHeight` | `RenderFrame :11217–11219`，未落地时 `RequireVisualRetry()` | 三份都不含；尺寸档切换期间还会 `sizeScaleBlend` 逐帧 `SetDirect(displayUiBaseScale)` 并置 `unclassifiedDamagePending`（`:3090–3104`）。B/C 是否靠别的条件（布局时间轴/容量纪元）覆盖未核实 → 不清楚 |
| 底栏吸附四路 spring | `AdvanceBarBottomDockSpring` `:5585–5700`、`:5943–5953` | A：`visualChanged \|\| springActive...`（`:6023–6034`）；B：`bottomDockVisualActive`（`:5996–6005`）、`bottomDockBoundsChanged`（`:9331–9336`）、`HorizontalHandoffPending`、拖动/恢复；C：`desktopDockVisual` = `dragActive \|\| recoveryActive \|\| bottomDockVisualActive`（`:9711–9718`，经 `desktop->reserveBottomDockVisual` `:7882`） |

---

## 2. 差异归类

### 2.1 有意（有代码注释、提交说明或规范为证）

① **粗细目标量在 C 中有条件**（`drawAttributePenThickness`、`ThicknessSliderNormalized`、`ThicknessPreviewNumberInsideProgress`）：B 无条件重算外框；C 只在 `drawAttributeThicknessPreviewPopupTargetVisible` 时按目标预约（`Bar.WindowGeometry.cppm:76–91` 注释“连续手势优先预留完整量程；程序化动画只在 Popup 可见时预留已知目标”；规范 rendering-and-ui.md:745“Popup 已可见时……按目标预留紧致包络……不得退化为预留当前笔型完整量程”）。Headless `window_geometry_tests.cpp:178–186` 覆盖该函数。

② **粗细连续手势只在 C**（`reserveThicknessInteractionEnvelope` `:7883–7889`：Capture/Pressed/Dragging/PreviewDragging/FineDialDragging/FineDialPhysicsActive）：规范 rendering-and-ui.md:744、761 要求按下/捕获首帧预留最大 Popup，拖动中不再扩窗。A 只用其中 5 项维持重画（`:4737–4744`，不含 `thicknessSliderCapture`），B 不含（外框改由预约覆盖）。

③ **B 独有的“重测量”触发**：`capacityEpochChanged`（`:9012–9013`）、缓存为空、`frameSignals.sustainFlag`（整栏拖动）、`debugFrameSleepLatch.IsPending()`（最终 idle 帧）、`bottomDockTargetIndicatorBoundsVisible`、`bottomDockBoundsChanged`、`bottomDockHorizontalHandoffPending`（`83e41105` 引入）、`frame.bottomDockDragActive/RecoveryActive`。依据：rendering-and-ui.md:738“全可见内容边界只在首帧、DPI/容量纪元、顶层外框动画、整栏拖动和最终 idle 帧重算，普通 hover/按压/光影帧复用缓存”（`ba7ee145` 引入本布尔）。它们是“需要重新测量”而非“未来还会动”，故不进 C。

④ **C 独有的 `taskbarDockAnimationActive`、`whiteboardDockAnimationActive`**（`2c77d79c` 加入，配合“纵向结合真实 displayCenterY 驱动段的未来锚点 reach”，rendering-and-ui.md:741）：两者基本是 `displayTransitionActive` 的子集——`whiteboardDockAnimationActive` 在 `!displayTransitionActive` 时清零（`:3113–3114`），`:11281–11282` 两者同赋值；`taskbarDockAnimationActive` 在 `displayCenterY.IsSame()` 时清零（`:3116–3117`）。唯一不重合：拖动冻结显示过渡时 `displayTransitionActive=false`（`:3087`）而任务栏标志可能仍为真；此时 C 另有 `desktopDockVisual`/拖动条件。

⑤ **只在 A 的 hover/按压/颜色/光影/主题/Logo/整体透明度**：rendering-and-ui.md:738、742、761（“普通 hover、按压、帧率文字和光影不得将 HWND 扩到整个容量”）。

⑥ **`morePanelOpacity` 只在 A**：与 `morePanelProgress` 同调用、同时长（`Bar.MainContent.cpp:512–523`）。

⑦ **取色器 B/C 只看 `progress`**：`Active()` 定义即 `progress.val != progress.tar`（`UI3.ColorPicker.cppm:106`），其余 8 个值是色调/保持环/显示值，不改面板外形。

⑧ **落地帧语义差**（A 含落地帧，B/C 对 `state.*` 不含、对子面板含）：这是现行行为。B 在落地帧复用上一帧外框，下一帧由 `debugFrameSleepLatch` 最终帧（`DebugFrameSleepLatch::Update(true, ...)` 恒启用，`PrepareLightingAndDemand :6396–6397`；`UI3.FramePacing.cppm:280–291`）补重算；C 在落地帧已为假，使 `CanShrinkIdleBarBacking` 的 `geometrySettled` 可能在落地帧为真（最终帧因 `IsPending()` 反而为假）。**统一时若把 B/C 改成 changed||active 语义，会改变容量收缩时机。**

### 2.2 可能遗漏或冗余（需用户确认）

| 项 | 现状 | 可观察后果 | 建议 |
| --- | --- | --- | --- |
| `geometryAttributeTimeline` | B `:9345`、C `:7903`、悬停门禁 `:6194/:6198`、推进 `:6095` 都在用，但全仓从不 `Restart`（仅 `:1008` 声明） | 恒为假，无行为影响；图形属性已迁到 `BarGeometryAttributePanel`，其活动经 `geometryAttribute.Changed()` 进入 B/C | 统一时不给它分配标签/条件，同时删除声明与引用（行为不变）。需用户确认是否顺带删除 |
| 时间轴不进 A | `mainBarBatch.timeline`/`drawAttributeTimeline` 只进 B/C；A 只靠属性值。`:6191` 注释承认“布局时间轴可能仍在走，但这一帧没有属性值变化”，仅为小尺寸白板悬停补了 needRendering | 若某批次所有值早于时间轴落地（例如中途加入、`CanJoin` 用剩余时长 `:4311–4317`），主栏可能在时间轴仍“活动”时 idle；时间轴冻结在未完成状态，下次唤醒时 C 仍为真、阻止容量收缩，B 多做一次重测。未找到实测或自检证据证明会发生 | 不清楚，**不建议**在 D5 中改；若要确认，可在 `--ui3-trace-dump` 场景里记录“值全部落地帧”与“时间轴落地帧”是否同帧 |
| `thicknessSliderCapture` 只在 C | A 的拖动重画（`:4737–4744`）不含 Capture | 仅“已捕获但未按下/拖动”的瞬间不维持重画；推断 Capture 总伴随 Pressed，低风险 | 不清楚，保持现状 |
| `mainBodyHeight` 不在 B/C | 见 §1.4 | 尺寸档切换期间若没有布局时间轴同时活动，B 可能复用旧外框、C 不预约；是否总有时间轴同行未核实 | 不清楚；建议用户确认尺寸档切换是否必然重启 `mainBarBatch.timeline`（`Bar.MainContent.cpp:170–183` 的 `mainBarLayoutChange`） |
| 面板内值（§1.3 中标“不清楚”的 4 组） | 只在 A | 若任何一个能越出面板外框，B 会在它单独动画时复用旧外框、C 不预约（外框偏小一帧到多帧）；目前无证据 | 不清楚；统一时按现状归入“仅重画”标签，不改行为 |

### 2.3 不能用属性标签表达的非值条件

- **A**：粗细拖动/按下（`:4737–4744`）、保持提示/锁定（`:4801–4805`）、取色器按住保持（`:4834–4839`）、Logo 外观变化（`:4729–4734`）、吸附提示文案过渡（`:5771–5776`）与进度差（`:5789–5796`）、吸附 spring/映射变化（`:6023–6034`）、阶段收敛时 `taskbarDockRetargetPending`（`:6069`）、小尺寸白板悬停 + 时间轴（`:6191–6194`）、悬停提示变化（`:6222–6227`）、PPT 淡化重置（`:6260–6268`）、5 个子面板 `Advance` 返回值与 `recallIdleDismissed`（`:6300`）、登记表 `panelDamage`（`:6297`）；桌面再 OR `displayTransitionActive`（`:11334`）；需求阶段再 OR `sustainFlag`、光影、renderOnce、未分类脏区、重试、调试最终帧（`:6382–6443`）。宿主：`updated/sceneChanged/replaced/lightChanged/fontPending`（`:7589`）。
- **B**：`capacityEpochChanged`、`displayTransitionActive`、缓存空、`sustainFlag`、两条布局时间轴、5 个 `Changed()`、`colorPicker.Active()`、`bottomDockTargetIndicatorBoundsVisible`、`bottomDockBoundsChanged`、`bottomDockVisualActive`、`bottomDockHorizontalHandoffPending`、`frame.bottomDockDragActive`、`frame.bottomDockRecoveryActive`、`debugFrameSleepLatch.IsPending()`。
- **C**：`displayTransitionActive`、`taskbarDockAnimationActive`、`whiteboardDockAnimationActive`、两条布局时间轴、5 个 `Changed()`、`colorPicker.Active()`、`reserveThicknessInteractionEnvelope`（6 项手势）、`drawAttributeThicknessPreviewPopupTargetVisible`（与粗细目标量组合）、`desktopDockVisual`（仅桌面）。

---

## 3. `UiActivityAccumulator` 位布局建议

新标签与 `Ui3PropertyRole` 正交（后者继续服务测试探针，见 §0-3）。累计器每个标签记两张位图，以便精确复现现行语义：

```cpp
enum class UiActivityTag : std::uint32_t
{
    Repaint         = 1u << 0, // 只需重画：hover/按压/颜色/透明度/主题/Logo/面板内内容（§1.3）
    OuterFrame      = 1u << 1, // 可改变顶层可见外框的浮层/弹层进度（§1.1 的值）
    ThicknessTarget = 1u << 2, // 粗细目标量（§1.2 三项）
    DockIndicator   = 1u << 3, // 吸附提示进度（可并入 OuterFrame；单列便于宿主排除）
};
struct UiActivityAccumulator
{
    std::uint32_t touched = 0;     // result.changed || result.active —— A 的语义
    std::uint32_t activeAfter = 0; // result.active（≡ 推进后 !IsSame()）—— B/C 的语义
    void Observe(UiActivityTag tag, const UiAnimationAdvanceResultClass& r) noexcept
    {
        const auto bit = static_cast<std::uint32_t>(tag);
        if (r.changed || r.active) touched |= bit;
        if (r.active) activeAfter |= bit;
    }
    [[nodiscard]] bool AnyTouched(std::uint32_t mask) const noexcept { return (touched & mask) != 0; }
    [[nodiscard]] bool AnyActive(std::uint32_t mask) const noexcept { return (activeAfter & mask) != 0; }
};
```

在 `AdvanceAnimation` lambda（`:4657–4677`）里调用 `Observe`；`ChangeValue/ChangePct/ChangeColor` 需要多带一个 `UiActivityTag`，默认 `Repaint`，§1.1/§1.2 的值显式传 `OuterFrame`/`ThicknessTarget`/`DockIndicator`。`DeriveDrawAttributeWidthPopup` 的回调（`:5282`）需传 `ThicknessTarget`。

三个消费者复现现行行为所需的“掩码 + 非值条件”：

| 消费者 | 掩码 | 仍需保留的非值条件 |
| --- | --- | --- |
| A `needRendering` | `AnyTouched(全部位)`（注意：A 还承担脏区登记 `MarkChanged`，那部分不受累计器影响） | §2.3 A 列全部；子面板返回值；`displayTransitionActive`（桌面） |
| B 收集 | `AnyActive(OuterFrame \| ThicknessTarget \| DockIndicator)` | `capacityEpochChanged`、`displayTransitionActive`、缓存空、`sustainFlag`、`mainBarBatch/drawAttribute` 时间轴、5 个子面板 `Changed()`、`colorPicker.Active()`、吸附 6 项、`debugFrameSleepLatch.IsPending()` |
| C 预测包络 | `AnyActive(OuterFrame \| DockIndicator)`；`ResolveBarThicknessPreviewReservationMode(popupTargetVisible, interaction, AnyActive(ThicknessTarget), false, false)`（函数只对三项做 OR，合并成一个参数等价） | `displayTransitionActive`、`taskbarDockAnimationActive`、`whiteboardDockAnimationActive`、两条时间轴、5 个 `Changed()`、`colorPicker.Active()`、`reserveThicknessInteractionEnvelope`、`desktopDockVisual` |

不放进累计器、保持原样的部分：
- 子面板 `Changed()`：它们不经 lambda，且语义是 `changed_`（含落地帧、不含 dt=0 纯 active），与 `activeAfter` 不同；若改成子面板向累计器报告，必须单独一张 `changed` 位图，否则 B/C 落地帧行为变化。
- `colorPicker.Active()`：`observe` 回调对 9 个值都报 `Geometry`（`UI3.ColorPicker.cpp:191`），从回调无法只取 `progress`；要么保留 `Active()`，要么给 `ColorPicker::Advance` 增加按值区分的标签。
- 显示过渡三值、`mainBodyHeight`、底栏 spring、布局时间轴：不经 `AdvanceAnimation` 入口（与 design §5“少数非值条件（拖动、spring）”一致，再加显示过渡与时间轴）。

### 3.1 统一会改变行为的点

1. 若 B/C 用 `touched`（changed||active）代替 `activeAfter`：落地帧 B 多重算一次外框；C 落地帧仍为真，`CanShrinkIdleBarBacking` 在落地帧不能收缩，而下一帧（调试最终帧）`IsPending()` 又阻止收缩 → 历史大容量要等到下次唤醒才收缩。**必须保留两张位图。**
2. 若把粗细目标量直接放进 C 的 `OuterFrame`：Popup 不可见时也会预约，违反 rendering-and-ui.md:745。
3. 若把 `taskbar/whiteboardDockAnimationActive` 加进 B：除拖动冻结边角外无差别；去掉 C 中这两项则拖动冻结边角会少预约。建议原样保留。
4. 若把 `thicknessSliderCapture` 加进 A、或把手势 6 项加进 B：多维持重画/多做重测，属于行为变化。
5. 若删除 `geometryAttributeTimeline`：无行为变化（恒为假）。

### 3.2 建议修正的“遗漏”（全部需用户确认）

- 推荐：删除从未启动的 `geometryAttributeTimeline`（无行为变化）。
- 不推荐在 D5 内修：时间轴不进 A、`mainBodyHeight` 不进 B/C、`thicknessSliderCapture` 不进 A、面板内几项归属。它们缺少实测证据；D5 的验收是“结束与休眠时机不变”，按现状用掩码复刻即可，如需改另开任务并先加自检。

---

## 4. 钉住主栏动画结束/休眠时机的现有自检

| 自检 | 入口 / 位置 | 钉住什么 | 对 D5 的覆盖 |
| --- | --- | --- | --- |
| `--ui3-idle-capacity-test` | `IdtMain.cpp:2022–2031` → `RunIdleBackingResourceLifecycleTest` `Bar.RenderLoop.cpp:11386–11451` | 只测 `CanShrinkIdleBarBacking` 纯函数（`:11405–11408`）与资源复用 | **不经过三份清单**；不能证明 C 门控时机不变 |
| `--ui3-bottom-dock-transition-test` | `IdtMain.cpp:2426–2428` → `Bar.MultiTarget.Test.cpp:2685` `RunUi3GeometryTests(true)` | `Settle()` 180 帧内必须 Idle（`:2102–2110`）；折叠微点击释放后必须超出旧包络扩宽并回到 Idle（`:1050–1063`）；提前直移计数（`:1641`） | 覆盖 A 的吸附/spring 与 C 的 `desktopDockVisual` |
| `--ui3-workspace-centering-test` | `IdtMain.cpp:2423–2425` → `Bar.MultiTarget.Test.cpp:2640` | 场景切换等真实 Idle 且 ≥700ms（`:859`）；规范 rendering-and-ui.md:1174 要求 dt=0 首帧不跳、多帧 Y 移动、`firstIdleYJump` | 覆盖显示过渡（A 的 `displayTransitionActive`、C 的任务栏/白板标志） |
| `--ui3-host-offscreen-test` | `IdtMain.cpp:2248` → `Bar.Host.Test.cpp:4834` | 外部宿主发布前 Idle 且无下一次（`:4332–4334`）、360 帧内落定为 Idle（`:4366–4373`）、桌面内容不唤醒白板（`:4441–4456`）；预览 More 增行首帧预约包络（`:3433`，属 ContentInstance，不是这三份清单） | 覆盖宿主路径的 A（`animated`→`active`）；不直接断言 `hosted->animating` |
| `--ui3-attribute-dirty-test` | `IdtMain.cpp:2255–2259` → `Bar.AttributeDirty.Test.cpp:106`；返回 6 在 `:828–829` | 自然帧中“变化必须触发呈现”（rendering-and-ui.md:948） | 覆盖 A 的完整性（漏报会返回 6） |
| `--ui3-geometry-attribute-test` | `IdtMain.cpp:2227–2231` → `Bar.GeometryAttribute.Test.cpp:221`；`:1655` | 落定后 Idle 且 `!geometryAttribute.Active()` | 覆盖子面板进 A |
| `--ui3-trace-dump` | `IdtMain.cpp:2240–2245` → `Bar.Golden.Test.cpp:763` | 16 个固定步长场景逐帧逐值等于基准（settings-component-editor.md:119） | 钉轨迹，不钉 Idle 帧序号 |
| 私有有限呈现夹具 | `UI3.PresentationProbe.cpp:1237–1244`（pendingRoles）、`:1308–1311`（settled）；`Bar.Presentation.Test.cpp:1340`；`Bar.EraserAttribute.Test.cpp:2649–2660`（停止渲染后 `layoutSettled` 不再增加） | 布局角色全部落定才算完成 | 依赖 `Ui3PropertyRole` 上报；D5 若改 lambda 签名须保持 `ObserveRole` 调用不变 |
| Headless | `InkeysHeadlessTests/window_geometry_tests.cpp:178–186`（预约模式）、`:313–320`（`ShouldSettleBarWindowViewport`） | 纯函数 | 不经过清单 |

结论：**没有自检直接断言“B/C 在哪一帧由真变假”或“落地帧能否收缩容量”**。D5 若只按 §3 的掩码复刻，现有门禁可以把关 A；B/C 的逐帧等价建议在实现时临时加一次逐帧对照（旧布尔与新掩码同帧求值并断言相等，跑上述场景后删除），或新增一个最小自检。

## Caveats / Not Found

- 面板内几项（§1.3 标“不清楚”）是否可能越出面板外框，没有找到注释、提交说明或测试证据。
- “时间轴晚于属性值落地”是否在实际批次中发生，没有找到实测数据。
- 组件页预览（`Bar.ContentInstance.cpp`）有自己的活动/包络逻辑，不在本次三份清单范围内。

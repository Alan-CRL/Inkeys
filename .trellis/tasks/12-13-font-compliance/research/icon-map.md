# 设置界面图标对照

[Microsoft Fluent UI System Icons](https://github.com/microsoft/fluentui-system-icons/tree/e4d15eae757a9b04c9b22186c0b1806f7a7134cc/fonts) 的 `FluentSystemIcons-Regular.json` 与同版 TTF 配套。下表名称省略 `ic_fluent_` 和 `_regular`，末尾数字为上游设计尺寸，实际绘制仍使用原有槽位。旧名称取自 ImFluent 宏表，映射时以控件用途为准。

共 89 个旧码位、218 处调用。所选字形均在 U+E000–U+F8FF 范围（当前 ImWchar 为 16 位，超出 BMP 的字形无法使用）。没有引入额外 Filled 字体。

2026-12-13 复核修正：以旧字形轮廓为准，优先选用形状直接对应的字形，统一使用 20 网格。`OEM` 原形即 `apps`，`ViewAll` 原形即 `grid`，`Bookmarks` 原形为项目符号列表，此前三者错配。`Code`、`Diagnostic`、`FitPage`、`FullScreen`、`Movies`、`Slideshow`、`PenPalette`、`Touch`、`UpdateRestore`、`Click` 改用形状一致的字形。`lock_closed_20`（U+E78F）虽与 HarmonyOS Sans SC 私用区重码，但该冲突只影响正文合并字体；设置图标均经 `DrawIcon` 使用独立图标字体，因此锁定改回 `lock_closed`。`Mouse` 在上游没有鼠标字形，保留 `cursor`；`LocaleLanguage` 的对应字形 `local_language_globe_20` 只有 U+F0C88，超出 BMP，保留 `translate`。

尺寸：旧 Segoe Fluent Icons 字形撑满 em，Fluent System Icons 20 网格字形四周留 2 单位（约占 em 的 0.8）。`ImFluent::SetIconFont` 增加字形倍率，设置页传入 `Design::IconGlyphScale = 1.25`，使原有图标尺寸常量仍对应可见尺寸，按包围盒居中保持原位置。标题栏按钮四个字形留白各不相同，按包围盒长边统一缩放到原 12 DIP 视觉尺寸。

设置标题栏原来的 Bug、Feedback 宏改为业务侧直接引用新码位。现有设置调用未启用 ImFluent TextBox 的 ClearButton 标志，也未调用上游系统字体加载、InfoBar、评分、分页等使用旧码位的可选控件。未修改这些独立上游功能。若今后启用，需按同一新码表选择字形并核实字体绑定。

| 原码位 | 原图标 | 新图标 | 新码位 | 出现次数 |
| --- | --- | --- | --- | ---: |
| U+E700 | GlobalNavButton | `navigation_20` | U+F560 | 1 |
| U+E706 | Brightness | `weather_sunny_20` | U+F8A1 | 3 |
| U+E707 | MapPin | `location_20` | U+F4F8 | 1 |
| U+E708 | QuietHours | `weather_moon_20` | U+F87D | 1 |
| U+E70B | QuickNote | `note_20` | U+F56B | 1 |
| U+E70D | ChevronDown | `chevron_down_20` | U+F2A3 | 3 |
| U+E70F | Edit | `edit_20` | U+F3DD | 5 |
| U+E710 | Add | `add_20` | U+F109 | 1 |
| U+E711 | Cancel | `dismiss_20` | U+F369 | 1 |
| U+E713 | Settings | `settings_20` | U+F6A9 | 6 |
| U+E715 | Mail | `mail_20` | U+F506 | 1 |
| U+E716 | People | `people_20` | U+F5A8 | 8 |
| U+E718 | Pin | `pin_20` | U+F601 | 1 |
| U+E71B | Link | `link_20` | U+F4E4 | 6 |
| U+E72B | Back | `arrow_left_20` | U+F15B | 6 |
| U+E72C | Refresh | `arrow_clockwise_20` | U+F13D | 3 |
| U+E72E | Lock | `lock_closed_20` | U+E78F | 3 |
| U+E734 | FavoriteStar | `star_20` | U+F70F | 2 |
| U+E737 | Favicon | `app_generic_20` | U+E05C | 2 |
| U+E738 | Remove | `subtract_20` | U+EBD0 | 1 |
| U+E740 | FullScreen | `arrow_maximize_20` | U+F15F | 1 |
| U+E74C | OEM | `apps_20` | U+F133 | 1 |
| U+E74D | Delete | `delete_20` | U+F34C | 4 |
| U+E74E | Save | `save_20` | U+F67F | 1 |
| U+E756 | CommandPrompt | `window_console_20` | U+EE6F | 2 |
| U+E75C | EraseTool | `eraser_20` | U+E5E4 | 2 |
| U+E765 | KeyboardClassic | `keyboard_20` | U+F4B8 | 5 |
| U+E768 | Play | `play_20` | U+F605 | 5 |
| U+E76C | ChevronRight | `chevron_right_20` | U+F2B0 | 3 |
| U+E771 | Personalize | `paint_brush_20` | U+F592 | 3 |
| U+E774 | Globe | `globe_20` | U+F45A | 1 |
| U+E777 | UpdateRestore | `arrow_counterclockwise_20` | U+F13F | 2 |
| U+E77B | Contact | `person_20` | U+F5BD | 2 |
| U+E786 | Slideshow | `video_clip_20` | U+EDFF | 1 |
| U+E789 | Megaphone | `megaphone_20` | U+F537 | 1 |
| U+E790 | Color | `color_20` | U+F2F5 | 5 |
| U+E7B3 | RedEye | `eye_20` | U+E5F2 | 3 |
| U+E7BA | Warning | `warning_20` | U+F869 | 3 |
| U+E7C3 | Page | `document_20` | U+F378 | 1 |
| U+E7C4 | TaskView | `window_multiple_20` | U+F8BC | 1 |
| U+E7C9 | TouchPointer | `tap_single_20` | U+EC8D | 16 |
| U+E7E8 | PowerButton | `power_20` | U+F60E | 1 |
| U+E7F4 | TVMonitor | `desktop_20` | U+F359 | 14 |
| U+E7F8 | DeviceLaptopNoPic | `laptop_20` | U+F4C3 | 3 |
| U+E80F | Home | `home_20` | U+F480 | 1 |
| U+E815 | Touch | `tap_double_20` | U+EC8A | 1 |
| U+E81C | History | `history_20` | U+F47E | 2 |
| U+E81E | MapLayers | `layer_20` | U+F4CB | 1 |
| U+E823 | Recent | `clock_20` | U+F2DD | 1 |
| U+E838 | FolderOpen | `folder_open_20` | U+F42E | 2 |
| U+E895 | Sync | `arrow_sync_20` | U+F190 | 6 |
| U+E8A4 | Bookmarks | `text_bullet_list_ltr_20` | U+ECD9 | 2 |
| U+E8A5 | Document | `document_20` | U+F378 | 1 |
| U+E8A9 | ViewAll | `grid_20` | U+F462 | 3 |
| U+E8B0 | Click | `cursor_20` | U+E443 | 1 |
| U+E8B2 | Movies | `filmstrip_20` | U+EEFB | 1 |
| U+E8BB | ChromeClose | `dismiss_24` | U+F36A | 1 |
| U+E8C8 | Copy | `copy_20` | U+F32B | 1 |
| U+E8D2 | Font | `text_font_20` | U+F7E4 | 1 |
| U+E8F1 | Library | `library_20` | U+E762 | 1 |
| U+E8F9 | SwitchApps | `window_multiple_swap_20` | U+EE79 | 1 |
| U+E90C | DockLeft | `panel_left_20` | U+E8B0 | 1 |
| U+E90E | DockBottom | `panel_bottom_20` | U+E8AC | 1 |
| U+E90F | Repair | `wrench_20` | U+EE86 | 2 |
| U+E916 | Stopwatch | `timer_20` | U+ED88 | 2 |
| U+E921 | ChromeMinimize | `subtract_24` | U+EBD1 | 1 |
| U+E922 | ChromeMaximize | `square_24` | U+EB76 | 1 |
| U+E923 | ChromeRestore | `square_multiple_24` | U+F78C | 1 |
| U+E943 | Code | `braces_20` | U+E1D5 | 1 |
| U+E946 | Info | `info_20` | U+F4A3 | 4 |
| U+E962 | Mouse | `cursor_20` | U+E443 | 2 |
| U+E9A6 | FitPage | `page_fit_20` | U+F58F | 3 |
| U+E9D9 | Diagnostic | `pulse_square_20` | U+E9E0 | 10 |
| U+E9E9 | Equalizer | `options_20` | U+F587 | 1 |
| U+EA86 | Puzzle | `puzzle_piece_20` | U+E9E9 | 1 |
| U+EA8F | Ringer | `alert_20` | U+F114 | 2 |
| U+EB51 | Heart | `heart_20` | U+F479 | 1 |
| U+EBE8 | Bug | `bug_20` | U+E206 | 1 |
| U+EC4A | SpeedHigh | `top_speed_20` | U+ED9B | 1 |
| U+ECAA | AppIconDefault | `window_apps_20` | U+EE65 | 1 |
| U+ED15 | Feedback | `person_feedback_20` | U+F5D2 | 2 |
| U+ED62 | ClearAllInk | `slide_eraser_20` | U+EB15 | 2 |
| U+EDA2 | HardDrive | `hard_drive_20` | U+E6E3 | 1 |
| U+EDC6 | PenWorkspace | `pen_20` | U+E8D7 | 7 |
| U+EE56 | PenPalette | `signature_20` | U+F6DC | 1 |
| U+EF1F | BackgroundToggle | `color_background_20` | U+F2F7 | 1 |
| U+F167 | InfoSolid | `info_20` | U+F4A3 | 1 |
| U+F259 | ExploitProtectionSettings | `window_settings_20` | U+EE7D | 1 |
| U+F2B7 | LocaleLanguage | `translate_20` | U+F833 | 1 |

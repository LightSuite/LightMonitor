# LightMonitor - QA coverage inventory (derived from code)

Source of truth: `src\lightmonitor.c`, `src\updater.c`, `src\lightmonitor-cli.c`, `src\setup\setup.cpp`,
`src\tests\test_pure.c`, `src\tests\render_windows.c`.
Harnesses: `build\test_render.exe --flows build\qa\flows` (9 flows / 81 steps, default variant
`light-96`, 80 PNG) and `--render build\qa\renders` (64 PNG full matrix: 6 main + 6 tray +
4 settings cases x light/dark x 96/144; default lean light-96 = 16 PNG). Pure tests:
`build\LightMonitor-tests.exe` -> `TESTS_OK passed=13` (DEV identity/fail-closed/fake backend/
DEV gates/caps_parse/updater parse+verify+DEV wall/settings device check/update state machine/ui_scale/ui_icons).
Status: **probado** = driven by a flow step (real `wnd_proc`/`settings_wnd_proc`/`track_proc`/
`tray_flyout_dispatch` + DEV fake backend) or pure test; **falla** = known defect;
**no cubrible** = windowless cannot drive it (native dropdown, MessageBox, real tray icon/menu,
window placement, LightLink, real DDC/CI/Magnification/WinHTTP/UAC); **pendiente** = drivable / not yet covered.

Counts: 38 rows — probado 28, falla 0, no cubrible 9, pendiente 1.

## Main window (class `LightMonitorWindow[-DEV]`)

| Control / surface | Code | Status | Evidence / gap |
|---|---|---|---|
| Title `LightMonitor - <monitor> (DEV)` on monitor switch | `lightmonitor.c` (`make_main_title`) | probado | `main-monitor-startup 02` |
| Monitor combo (`ID_MONITOR`) fixed list + selection switch (reopen, save) | `lightmonitor.c` (create_controls/WM_COMMAND) | probado | `main-monitor-startup 01-03` (DEV key only); native dropdown list no cubrible |
| Brightness / Contrast sliders (`ID_BRIGHT/ID_CONTRAST`, drag preview, wheel ±2, debounce commit, clamps 0/100) | `lightmonitor.c` (trackbars/WM_HSCROLL/TIMER_APPLY/track_proc) | probado | `main-hw 01-10`; wheel arrows `track_proc` |
| Red / Green / Blue gain sliders (enabled only in User 1 preset) | `lightmonitor.c` (sliders/update_gain_state) | probado | `main-hw 08`, `main-preset-input 01-04`, `main-states 01` |
| Color preset combo (`ID_PRESET`) apply / write failure / unsupported | `lightmonitor.c` (WM_COMMAND ID_PRESET) | probado | `main-preset-input 02,03,04,07`, `main-states 01`; native dropdown no cubrible |
| Input source combo (`ID_INPUT`) apply / write failure / unsupported | `lightmonitor.c` (WM_COMMAND ID_INPUT) | probado | `main-preset-input 05,06,08`; native dropdown no cubrible |
| Driver color sliders: Color temperature / Brightness / Hue / Contrast / Saturation (preview, snap 100K, commit, persist, clamps -100/100, -30/30, 0/200, 4000-10000K) | `lightmonitor.c` (sw_sliders/WM_HSCROLL/TIMER_APPLY) | probado | `main-software 01-09`, `main-states 08,09` |
| Driver Reset button (`ID_SW_RESET`) restores defaults + persists | `lightmonitor.c` (WM_COMMAND ID_SW_RESET) | probado | `main-software 10`; disabled state `main-states 09` |
| Start with Windows toggle (`ID_STARTUP`) / status line in DEV (in-memory only) | `lightmonitor.c` (startup_* / WM_COMMAND) | probado | `main-monitor-startup 04,05` assert Run key untouched; pure test DEV toggles |
| Prod Start with Windows Run key (opt-in only, refreshed when enabled) + shortcut toggles + window placement save/load | `lightmonitor.c` (startup_* / shortcut_* / load/save_window_placement) | no cubrible | real HKCU Run / `.lnk` / window placement writes need live test (DEV gate + clamp asserted in pure tests) |
| Settings General card: Start with Windows, Desktop shortcut, Start Menu shortcut 40x20 toggles (live Run state, DEV in-memory) | `lightmonitor.c` (`settings_paint`, `settings_do_action`, `shortcut_*`) | probado | `settings-updater 10`, renders `settings/*` |
| Settings About & credits card (`LightMonitor <ver>`, Created by Daniel Khadour, MIT License, single `LightMonitor on GitHub` standard button) | `lightmonitor.c` (`settings_paint`, `settings_open_link`) | probado | `settings-updater 11` (button clickable/DEV blocked), renders `settings/*` |
| Refresh button (`ID_REFRESH`) re-reads VCP values | `lightmonitor.c` (WM_COMMAND ID_REFRESH) | probado | `main-monitor-startup 06` |
| Settings button (`ID_SETTINGS`) and tray menu `Settings...` open the Settings window | `lightmonitor.c` (`settings_open`, create_controls, `show_tray_context_menu` custom popup) | no cubrible | real HWND creation/custom WS_POPUP tray menu; settings window content driven by `settings-updater` flow |
| Status line / value labels / paint cards (card layout, headers) | `lightmonitor.c` (`paint_main_cards`, create_controls) | probado | status assertions in flows; renders `main/normal,long-names,extreme,open-fail,disabled,sw-disabled` |
| Disabled/unsupported states (partial caps, no response, open-fail, driver color unavailable) block wheel/drag/preset/input/reset | `lightmonitor.c` (update_gain_state / handlers) | probado | `main-states 01-09`, renders `main/open-fail,disabled,sw-disabled` |
| Main window close/minimize hide-to-tray, `--minimized/--window` show, single-instance restore, centering/foreground | `lightmonitor.c` (WM_CLOSE/SC_MINIMIZE/WinMain) | no cubrible | real window/message loop |
| WM_MOUSEWHEEL on main window trackbars / `track_proc` partial accumulation | `lightmonitor.c` (`track_proc`) | probado | `main-hw 04-06`, `main-software 06-09` |

## Settings window (class `LightMonitorSettings[-DEV]`)

| Control / surface | Code | Status | Evidence / gap |
|---|---|---|---|
| Device readiness summary + rows: monitors detected, DDC/CI VCP 0x10 probe, software color layer, standard-user permissions; repair hint | `lightmonitor.c` (`settings_refresh_device_check`, `settings_paint`) | probado | `settings-updater 01-02`, renders `settings/ready,no-monitor`; real DDC/CI hardware no cubrible |
| Refresh check button (`SET_ACT_REFRESH`) re-probes readiness | `lightmonitor.c` (`settings_do_action`) | probado | `settings-updater 02` (fake VCP failure -> bad + hint, recovery) |
| Single adaptive update button (`SET_ACT_UPDATE`): Check for updates (`SET_UPD_IDLE/UP_TO_DATE/CHECKING/ERROR`) -> Download & install (`SET_UPD_AVAILABLE`) -> Cancel download (`SET_UPD_DOWNLOADING/VERIFYING`) -> Installing... -> Update installed; GitHub release parse, version compare, error/DEV wall | `lightmonitor.c` (`settings_start_check`, `settings_update_label`, `settings_do_action`), `updater.c` | probado | `settings-updater 03,04,07,08,09`, renders `settings/ready,up-to-date,no-monitor,downloading`; unit tests `updater_parse`, `settings_update`; real WinHTTP/GitHub no cubrible |
| Download/install flow (`SET_ACT_UPDATE`): download progress bar in Updates card body below status/detail (track/accent, 6px, radius 3, card content insets), SHA-256 sidecar verify (BCrypt), setup elevated unattended or portable fallback, mismatch cleanup, cancel | `lightmonitor.c` (`settings_start_install`, `settings_install_fetch`), `updater.c` | probado | `settings-updater 04-07`, render `settings/downloading`; pure tests `updater_verify`, `settings_update`; real UAC/setup/portable helper no cubrible (covered by local delivery/acceptance) |
| Keyboard hover/focus/Tab/Enter/Esc close blocked while busy | `lightmonitor.c` (`settings_wnd_proc`) | no cubrible | real window message loop; hit-testing hover/click driven via `settings-updater` |
| Native real `LightMonitorSettings` window creation/centering/DWM theme | `lightmonitor.c` (`settings_open`) | no cubrible | real Win32 window creation not driven windowless |

## Tray icon, flyout and color helper

| Control / surface | Code | Status | Evidence / gap |
|---|---|---|---|
| Tray icon add/remove/tooltip/callback routing (single click gated by `TrayMiniLayout`, double click opens main, right click menu) | `lightmonitor.c` (add/remove_tray_icon, WM_TRAYICON) | no cubrible | native tray icon + popup menu; `TrayMiniLayout` toggle untested |
| Tray context menu: custom Win11 WS_POPUP (rounded 6 px, hairline border, 32 px rows, check accent, hover pill, 150 ms fade/slide, keyboard Up/Down/Enter/Esc, monitor-bounds placement opening left/up at cursor with bottom at tray cursor y, TOPMOST in front of taskbar) with Show quick panel (checked) / Start with Windows (checked) / Settings... / Quit | `lightmonitor.c` (`show_tray_context_menu`, `tray_menu_place`, `tray_menu_paint`, `tray_menu_proc`, `show_tray_popup_menu`) | probado (placement/theme pure) | `ui_scale` placement assertions + `ui_icons` menu tokens; modal HWND popup loop no cubrible (menu paint previewed manually light/dark) |
| Flyout header (LightMonitor, `v<ver>`, `(DEV)`, monitor, status, error color) | `lightmonitor.c` (`tray_flyout_paint`) | probado | `tray-gestures 01`, `tray-scroll-states 09-11`, renders `tray/normal,no-response,long-name` |
| Flyout hardware sliders drag preview + debounce flush + wheel ±2 + clamp 0/100 + contrast | `lightmonitor.c` (tray_* handlers) | probado | `tray-gestures 02-08` |
| Flyout Esc cancels in-flight drag without commit | `lightmonitor.c` (`tray_flyout_dispatch`) | probado | `tray-gestures 09` |
| Flyout outside button-up / watch timer / capture loss dismiss | `lightmonitor.c` (tray dispatch) | probado (dispatch logic) | `tray-gestures 10,11`, `tray-scroll-states 08`; real HWND proc/foreground/positioning no cubrible |
| Reset brightness & contrast inline confirm (asks first; Esc cancels keeping flyout; No cancels; Yes sets both 50) | `lightmonitor.c` (tray dispatch/paint) | probado | `tray-reset-rows 01-05`, render `tray/confirm-reset` |
| Refresh row (refreshes main+tray, stays open) | `lightmonitor.c` (tray row handler) | probado | `tray-reset-rows 06` |
| Open LightMonitor row (last row; chosen + closes) | `lightmonitor.c` (tray row handler) | probado | `tray-reset-rows 07`; post-close restore/positioning no cubrible |
| Short-screen scroll: thumb, VK_DOWN/UP/END/HOME/NEXT/PRIOR, wheel, scrollbar track click + drag | `lightmonitor.c` (tray scroll handlers) | probado | `tray-scroll-states 01-07`, render `tray/scrolled` |
| No-response / open-fail flyout (sliders + reset disabled, blocked input, error status) and recovery | `lightmonitor.c` (tray sync/paint) | probado | `tray-scroll-states 09-11`, renders `tray/no-response` |
| Hidden `--service` color helper (Magnification matrix, registry reload, single instance) | `lightmonitor.c` service section | no cubrible | real Magnification effect + hidden helper; DEV gate asserted in pure tests |
| LightLink publish `monitor` state + drain commands | `lightmonitor.c` LightLink section | no cubrible | file bus on real `%LOCALAPPDATA%`; DEV wall disables it |

## CLI, installer, tests

| Control / surface | Code | Status | Evidence / gap |
|---|---|---|---|
| CLI `list` / `features` / `caps` / `help` / `<feature> [value]` / `get\|set <code>` (`--dev` fake backend) | `lightmonitor-cli.c`, `lightmonitor.c` fake backend | pendiente | not exercised by flows; only `caps_parse` pure test; real DDC writes no cubrible |
| Installer/uninstaller UI (`LightMonitor.Setup`: checkboxes incl. Start with Windows (minimized to tray), Install/Update, Uninstall + remove-data, Finish/Close, SYSTEM CHECK) | `setup\setup.cpp` | no cubrible | not rendered by harness; HWND click-through + UAC; `--startup`/`--no-startup` parse + preserve-on-update by inspection |
| Installer hardening: app manifest asInvoker + PerMonitorV2, full static runtime + import guard, all-users shortcuts + legacy cleanup, unattended self-elevation, registry InstallLocation, unattended launch | `src\app.manifest`, `resources\lightmonitor.rc`, `scripts\build-incremental.ps1`, `setup\setup.cpp` | no cubrible | verified by build guard + local delivery/acceptance script; unattended install not in windowless harness |
| DEV identity / fail-closed / fake dxva2 / DEV gates (Run untouched, fake driver, no Magnification/LightLink/network) | `lightmonitor.c` DEV section, `src\tests\test_pure.c` | probado | `TESTS_OK passed=13` |
| Fatal startup errors use native TaskDialogIndirect (comctl32 v6 manifest dependency) with MessageBoxW fallback | `lightmonitor.c` (`ui_show_error`), `src\app.manifest`, `src\setup\setup.manifest` | no cubrible | real modal dialog not driven windowless; manifest dependency verified by inspection |
| Icon font resolves Segoe Fluent Icons -> Segoe MDL2 Assets -> Segoe UI Symbol -> Segoe UI; glyph constants shared by main/settings/tray | `lightmonitor.c` (`resolve_icon_face`, `create_app_fonts`, glyph defines) | probado | pure test `ui_icons`; main light-96 renders |

## UX review notes (2026-12-28)

- Settings window follows the LightAPO visual standard: centralized THEME tokens
  (`card_border/control_border/control_hover/control_pressed/good/warn/bad`) and font roles
  (26 display header, 14 body/title/button shared with main-window buttons, 11 small/small-strong, 12 MDL2 icons),
  16px outer card inset / 28px card padding, 8px card radius, 4px control radius, shared
  32px plain buttons and header 30px Close (Refresh check right edge shares the Close button
  right inset; one right-aligned adaptive update button with the progress bar below it);
  rendered in `settings/ready,no-monitor,downloading,up-to-date` to check layout, ellipsis,
  progress bar and severity colors at 96/144 DPI light/dark.
- Verified contract points: reset only on inline Yes; row order Refresh then Settings then Open;
  controls disabled on partial caps/no-response/open-fail; sliders clamp at extremes;
  update never executes without matching SHA-256 sidecar; DEV blocks real network/install;
  app runs asInvoker/unelevated (no UAC during normal use/update; installer elevates once).
- 2026-12-29 ruleset audit (v1.4.4): both manifests declare Common Controls 6.0; fatal startup
  errors call `TaskDialogIndirect` (MessageBoxW fallback); icon faces prefer Segoe Fluent Icons
  with MDL2 fallback; combo chevron and startup checkmark use Fluent glyphs instead of custom
  GDI strokes; paint uses `T.thumb_edge`/`T.accent_hover` theme tokens (no raw RGB in paint);
  main/settings window size + card rects + tray flyout metrics live in shared enums used by
  paint/layout/sizing; Settings/Refresh check/Update/Settings button show accent keyboard focus;
  main status static uses `SS_ENDELLIPSIS`. Settings cards now share `UI_CARD_PAD_Y=12`,
  `UI_CARD_GAP=12`, `UI_TITLE_ROW_H=32`, `UI_TITLE_GAP=8`, `UI_LINE_GAP=4`, `UI_BODY_LINE_H=22`,
  `UI_SMALL_LINE_H=16`, `UI_ROW_H=24`, `UI_PROGRESS_GAP=8`, `UI_PROGRESS_H=6`, with derived
  `UI_HEADER_CARD_H=76`, `UI_DEVICE_CARD_H=206`, `UI_UPDATE_CARD_H=106`,
  `UI_UPDATE_CARD_PROGRESS_H=120`, `UI_SETTINGS_H=450`; the adaptive update button sits in the
  Updates title row top-right sharing `UI_BUTTON_RIGHT_INSET` (`UI_BUTTON_PAD_X` measured min
  width) and the exact same rect across all states; render settings light-96 4/0, dark-96 flow
  9/0, flow settings-updater 9/0; main light-96 6/0; pure tests passed=13.
- 2026-12-29 main-window rhythm + Settings sizing (v1.4.4): `main_compute_layout` derives the
  three main cards from shared `UI_CARD_PAD_Y=12`, `UI_CARD_GAP=12`, `UI_TITLE_ROW_H=32`,
  `UI_TITLE_GAP=8`, `UI_LINE_GAP=4` plus `UI_MAIN_*` (`FIELD_H=26`, `LABEL_H=20`,
  `LABEL_CONTROL_GAP=2`, `TRACK_H=22`, `SLIDER_GAP=4`, `GROUP_GAP=8`) with derived
  `UI_MAIN_HW_CARD_H=402`, `UI_MAIN_SW_CARD_H=300`, `UI_MAIN_FOOTER_CARD_H=78`,
  `UI_MAIN_H=828`; Settings/Reset are 32px title-row buttons anchored to the card right inset
  (`UI_BUTTON_CARD_INSET=16`) and all main owner-drawn buttons share `ui_draw_button`;
  render main light-96 6/0, flow main-hw 10/0; Settings/main outer rect now computed with
  effective `g_dpi` for both client scaling and `AdjustWindowRectExForDpi` (Settings logical
  client 560x450; pure `ui_scale` checks 96/120/144/192 DPI outer/client consistency).
- 2026-12-29 caption/title-bar parity: main window style dropped `WS_THICKFRAME` so both
  main (`LM_MAIN_WINDOW_STYLE`) and Settings (`LM_SETTINGS_WINDOW_STYLE`) use native compact
  fixed-frame caption metrics; verified installed at 96 DPI: both nc top=26px, frame=6x29px
  (main outer 426x857/client 420x828, Settings outer 566x479/client 560x450), pure `ui_scale`
  asserts identical main/Settings outer rect at 96/120/144/192 DPI.
- 2026-12-29 Settings visual polish: Settings cards use 16 px window margins on all sides
  (`UI_SETTINGS_PAD=16`, `UI_HEADER_Y=16`), 12 px inter-card gap (`UI_CARD_GAP`), 16 px inner
  padding on every card (`UI_SETTINGS_CARD_PAD_Y=16`, `UI_CARD_INSET=16`, shared content x=32),
  "Settings" title at 20 px (`g_font_header`, Segoe UI Variable Display semibold), all action
  buttons same width (`settings_button_width()` fitting all labels with `UI_BUTTON_PAD_X=16`,
  min 120) and height 32, right-aligned to card content right edge (`UI_BUTTON_RIGHT_INSET=32`);
  section buttons vertically centered on title rows; readiness rows share layout rects
  (`SETTINGS_UI.rc_rows[4]`, height 24) so check glyph/label/value share one axis; derived
  `UI_HEADER_CARD_H=78`, `UI_DEVICE_CARD_H=214`, `UI_UPDATE_CARD_H=114`,
  `UI_UPDATE_CARD_PROGRESS_H=128`, `UI_SETTINGS_W=560`, `UI_SETTINGS_H=476`. Settings frame is
  native standard (`LM_SETTINGS_WINDOW_STYLE`: WS_CAPTION|WS_SYSMENU, no WS_EX_TOOLWINDOW, no
  custom cross/caption). Renders before/after in `build\qa\before` / `build\qa\after`; flow
  settings-updater light/dark-96 9/0; pure tests passed=13.
- Pending / not covered windowless: native combo dropdowns, TaskDialog/MessageBox dialogs, real
  tray icon/context menu, window chrome/placement/OS input, LightLink bus, real DDC/CI hardware,
  real Magnification, real WinHTTP/GitHub download, real UAC/setup/portable helper execution, CLI
  commands, installer UI, optional flow variants (`--flows ... all`).

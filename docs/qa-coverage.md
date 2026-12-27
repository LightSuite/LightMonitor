# LightMonitor - QA coverage inventory (derived from code)

Source of truth: `src\lightmonitor.c`, `src\lightmonitor-cli.c`, `src\setup\setup.cpp`, `src\tests\test_pure.c`, `src\tests\render_windows.c`.
Harnesses: `build\test_render.exe --flows build\qa\flows` (8 flows / 72 steps, default variant `light-96`, 72 PNG) and `--render build\qa\renders` (48 PNG: 6 main + 6 tray cases x light/dark x 96/144). Pure tests: `build\LightMonitor-tests.exe` -> `TESTS_OK passed=7` (DEV identity/fail-closed/fake backend/DEV gates/caps_parse).
Status: **probado** = driven by a flow step (real `wnd_proc`/`track_proc`/`tray_flyout_dispatch` + DEV fake backend) or pure test; **falla** = known defect; **no cubrible** = windowless cannot drive it (native dropdown, MessageBox, real tray icon/menu, window placement, LightLink, real DDC/CI/Magnification); **pendiente** = drivable / not yet covered.

Counts: 31 rows — probado 23, falla 0, no cubrible 7, pendiente 1.

## Main window (class `LightMonitorWindow[-DEV]`)

| Control / surface | Code | Status | Evidence / gap |
|---|---|---|---|
| Title `LightMonitor - <monitor> (DEV)` on monitor switch | `lightmonitor.c:3232-3234` (`make_main_title`) | probado | `main-monitor-startup 02` |
| Monitor combo (`ID_MONITOR`) fixed list + selection switch (reopen, save) | `lightmonitor.c:2994-3002,3223-3238` | probado | `main-monitor-startup 01-03` (DEV key only); native dropdown list no cubrible |
| Brightness / Contrast sliders (`ID_BRIGHT/ID_CONTRAST`, drag preview, wheel ±2, debounce commit, clamps 0/100) | `lightmonitor.c:3004-3025,3151-3161,3201-3208,1951-1965,565-601` | probado | `main-hw 01-10`; wheel arrows `track_proc` `:563-624` |
| Red / Green / Blue gain sliders (enabled only in User 1 preset) | `lightmonitor.c:3004-3025,1930-1949` | probado | `main-hw 08`, `main-preset-input 01-04`, `main-states 01` |
| Color preset combo (`ID_PRESET`) apply / write failure / unsupported | `lightmonitor.c:3029-3034,3269-3290` | probado | `main-preset-input 02,03,04,07`, `main-states 01`; native dropdown no cubrible |
| Input source combo (`ID_INPUT`) apply / write failure / unsupported | `lightmonitor.c:3038-3043,3291-3306` | probado | `main-preset-input 05,06,08`; native dropdown no cubrible |
| Driver color sliders: Color temperature / Brightness / Hue / Contrast / Saturation (preview, snap 100K, commit, persist, clamps -100/100, -30/30, 0/200, 4000-10000K) | `lightmonitor.c:1279-1283,3053-3078,3162-3181,3209-3215,1659-1709` | probado | `main-software 01-09`, `main-states 08,09` |
| Driver Reset button (`ID_SW_RESET`) restores defaults + persists | `lightmonitor.c:3080-3085,3253-3268` | probado | `main-software 10`; disabled state `main-states 09` |
| Start on startup checkbox (`ID_STARTUP`) / status line in DEV (in-memory only) | `lightmonitor.c:3087-3091,3243-3252,1711-1825` | probado | `main-monitor-startup 04,05` assert Run key untouched |
| Prod start-on-startup Run key write + shortcut refresh | `lightmonitor.c:1711-1825` | no cubrible | real HKCU Run / `.lnk` writes need live test (DEV gate asserted in pure tests) |
| Refresh button (`ID_REFRESH`) re-reads VCP values | `lightmonitor.c:3093-3096,3239-3242` | probado | `main-monitor-startup 06` |
| Status line / value labels / paint cards (card layout, headers) | `lightmonitor.c:703-712,3098-3106,1842-1928` | probado | status assertions in `main-hw 01-10`, `main-states 03-09`; renders `main/normal,long-names,extreme,open-fail,disabled,sw-disabled` |
| Disabled/unsupported states (partial caps, no response, open-fail, driver color unavailable) block wheel/drag/preset/input/reset | `lightmonitor.c:1930-1949,3151-3181,3223-3306` | probado | `main-states 01-09`, renders `main/open-fail,disabled,sw-disabled` |
| Main window close/minimize hide-to-tray, `--minimized/--window` show, single-instance restore, centering/foreground | `lightmonitor.c:3144-3149,3348-3357,1982-2029` | no cubrible | real window/message loop |
| WM_MOUSEWHEEL on main window trackbars / `track_proc` partial accumulation | `lightmonitor.c:563-624` | probado | `main-hw 04-06`, `main-software 06-09` (extremes via wheel/scroll) |

## Tray icon, flyout and color helper

| Control / surface | Code | Status | Evidence / gap |
|---|---|---|---|
| Tray icon add/remove/tooltip/callback routing (single click gated by `TrayMiniLayout`, double click opens main, right click menu) | `lightmonitor.c:2946-2964,3310-3329,3195-3200,2888-2905` | no cubrible | native tray icon + popup menu; `TrayMiniLayout` toggle in popup (`:2924-2944`) untested |
| Tray context menu: Show quick panel (checked) / Quit | `lightmonitor.c:2924-2944` | no cubrible | `TrackPopupMenuEx` modal loop |
| Flyout header (LightMonitor, `v<ver>`, `(DEV)`, monitor, status, error color) | `lightmonitor.c:2366-2405` | probado | `tray-gestures 01`, `tray-scroll-states 09-11`, renders `tray/normal,no-response,long-name` |
| Flyout hardware sliders drag preview + debounce flush + wheel ±2 + clamp 0/100 + contrast | `lightmonitor.c:2490-2503,2477-2488,2683-2708,2619-2654` | probado | `tray-gestures 02-08` |
| Flyout Esc cancels in-flight drag without commit | `lightmonitor.c:2721-2733` | probado | `tray-gestures 09` |
| Flyout outside button-up / watch timer / capture loss dismiss | `lightmonitor.c:2629-2659,2714-2718,2569-2574` | probado (dispatch logic) | `tray-gestures 10,11`, `tray-scroll-states 08`; real HWND proc/foreground/positioning no cubrible |
| Reset brightness & contrast inline confirm (asks first; Esc cancels keeping flyout; No cancels; Yes sets both 50) | `lightmonitor.c:2505-2525,2660-2671,2418-2447` | probado | `tray-reset-rows 01-05`, render `tray/confirm-reset` |
| Refresh row (refreshes main+tray, stays open) | `lightmonitor.c:2672-2675,2802-2804` | probado | `tray-reset-rows 06` |
| Open LightMonitor row (last row; chosen + closes) | `lightmonitor.c:2805-2807,2676-2680` | probado | `tray-reset-rows 07`; post-close `show_main_window` restore/positioning no cubrible |
| Short-screen scroll: thumb, VK_DOWN/UP/END/HOME/NEXT/PRIOR, wheel, scrollbar track click + drag | `lightmonitor.c:2527-2548,2245-2288,2683-2708,2734-2746,2603-2618` | probado | `tray-scroll-states 01-07`, render `tray/scrolled` |
| No-response / open-fail flyout (sliders + reset disabled, blocked input, error status) and recovery | `lightmonitor.c:2218-2243,2290-2313,2397-2405` | probado | `tray-scroll-states 09-11`, renders `tray/no-response` |
| Hidden `--service` color helper (Magnification matrix, registry reload, single instance) | `lightmonitor.c` service section | no cubrible | real Magnification effect + hidden helper; DEV gate asserted in pure tests |
| LightLink publish `monitor` state + drain commands (`brightness_set`, `contrast_set`, `preset_next`, `input_next`, `refresh`, `show_window`) | `lightmonitor.c:2031-2130` | no cubrible | file bus on real `%LOCALAPPDATA%`; DEV wall disables it |

## CLI, installer, tests

| Control / surface | Code | Status | Evidence / gap |
|---|---|---|---|
| CLI `list` / `features` / `caps` / `help` / `<feature> [value]` / `get\|set <code>` (`--dev` fake backend) | `lightmonitor-cli.c`, `lightmonitor.c` fake backend | pendiente | not exercised by flows; only `caps_parse` pure test (`test_pure.c`); real DDC writes no cubrible |
| Installer/uninstaller UI (`LightMonitor.Setup`: 3 checkboxes, Cancel, Install/Update, Uninstall + remove-data, Finish/Close, SYSTEM CHECK) | `setup\setup.cpp:801-825,875-895,955-1045` | no cubrible | not rendered by harness; HWND click-through + UAC; unattended install not in harness |
| DEV identity / fail-closed / fake dxva2 / DEV gates (Run untouched, fake driver, no Magnification/LightLink) | `lightmonitor.c` DEV sections, `src\tests\test_pure.c` | probado | `TESTS_OK passed=7` |

## UX review notes (2026-12-27)

- No contract contradiction found in code for the driven surfaces; no code change made in this pass.
- Verified contract points: reset only on inline Yes (No/Esc cancel; Esc in confirm keeps flyout), row order Refresh then Open last, controls disabled on partial caps/no-response/open-fail, sliders clamp at extremes (0/100, 4000-10000K, -100/100, -30/30, 0/200), DEV startup toggle never writes Run, DEV identity `(DEV)` in title/flyout header.
- Findings / design decisions NOT changed:
  - Flyout `Esc` while dragging cancels the drag and closes the flyout (does not commit); documented as expected in `tray-gestures 09`.
  - Main-window `WM_HSCROLL` commit is timer-debounced (120 ms) while flyout wheel commits immediately; accepted by flows.
  - `track_proc` wheel accumulation is per-control; partial-wheel reversal resets the accumulator.
- Pending / not covered: native combo dropdowns, MessageBox, real tray icon/context menu, window chrome/placement/OS input, `show_tray_flyout` anchor/position and Open/Refresh post-close window actions, LightLink bus, real DDC/CI hardware, real Magnification, CLI commands, installer UI, other flow variants (`--flows ... all` not re-run here; default `light-96` green).

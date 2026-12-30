# LightMonitor — Repo Agent Rules

Extends global (`~/.config/opencode/AGENTS.md`) and workspace (`windows_tools/AGENTS.md`).
Read `docs/agents/memory.md` first and update it at task close.

## UI look (mandatory)

**UI look**: read `windows_tools/UI-STANDARD.md` before any UI edit; it overrides older style wording.
Known visual gaps (seen in screenshots; some captures were mid-edit: confirm in code, delete the line if already fixed, fix only when that view is in scope):
- Settings has both caption X and a `Close` button: remove `Close`.
- Settings bottom margin must equal the side margins.
- `Start on startup` is a checkbox: use a toggle.

## Purpose and architecture

- Portable Win32 GUI + CLI for physical monitors via DDC/CI (VESA MCCS) with `dxva2.dll`
  loaded dynamically; optional software color layer via `magnification.dll`. C for app/CLI/
  tests (Win32 ANSI APIs); C++17 installer (DirectWrite/GDI+). No admin/service/driver in app;
  installer elevates internally.
- `src/lightmonitor.c`: GUI, DDC layer, software color, startup/shortcuts, LightLink, DEV
  sandbox (single large file).
- `src/lightmonitor-cli.c`: standalone CLI sharing the DDC layer; `--dev` supported.
- `src/lightlink.c` and `src/lightlink.h`: vendored file bus (`%LOCALAPPDATA%\LightSuite\link\state\monitor.state`,
  `cmd\monitor\*.cmd`, atomic rename).
- `src/app_version.h`: single version source. `src/setup/`: installer/uninstaller with
  embedded payload and `src/setup/ui/*`.
- `src/tests/test_pure.c` includes `../lightmonitor.c` textually (renames `WinMain`);
  `src/tests/render_windows.c` intercepts Win32 macros before including `lightmonitor.c` to
  build the windowless harness.

## Build, tests, and harness

- Build: `scripts\build.bat` (full: app, CLI, tests, render, setup) or
  `scripts\build.bat app-only` (fast iteration, skips setup; not a full build). All binaries
  link `-static -static-libgcc -static-libstdc++`; build guard rejects dynamic
  libwinpthread/libgcc/libstdc++ imports.
- Full build runs `build\LightMonitor-tests.exe` and fails unless it prints
  `TESTS_OK passed=13`; ends `BUILD_OK`.
- Outputs: `build\LightMonitor.exe`, `LightMonitor-DEV.exe`, `LightMonitor-cli.exe`,
  `LightMonitor-tests.exe`, `test_render.exe`, `LightMonitorSetup.exe`.
- Harness (`build\test_render.exe`, fake backend/state, no real DDC/magnification/registry):
  - `--render <out_dir> [main|tray|settings|all]` (default 1 pass light-96; `all` = full matrix).
  - `--flows <out_dir> [flow] [light-96|dark-96|light-144|dark-144|all]` (flows: `main-hw`,
    `main-preset-input`, `main-software`, `main-monitor-startup`, `main-states`,
    `tray-gestures`, `tray-reset-rows`, `tray-scroll-states`, `settings-updater`; default
    `light-96`).
  - Prints `RENDER_DONE`, `FLOWS_DONE`, `FLOWS_NOT_COVERED`; no `--qa`/`--all` flags.
- CLI exit codes: 0 ok, 1 dxva2/0 monitors/unknown feature/invalid number, 2 VCP no response
  or set failure (note: `help`/`features`/`list`/`caps` still enumerate monitors first).
- `scripts\release-local.ps1` builds, packages `dist\LightMonitor-v<ver>-win64.zip` and
  `-setup.exe` with `.sha256` sidecars; `-Install` runs setup elevated unattended and
  relaunches the installed copy. No CI workflow exists; GitHub release/tag/push stays manual.

## DEV sandbox and safety

- `g_dev` resolved in `WinMain` from `-DEV.` in exe name or exact `--dev` token before
  AUMID/mutex/class/registry/`--service`; `dev_identity_valid()` fail-closed with MessageBox +
  exit 1. Never fall back to production identity.
- DEV: `HKCU\Software\LightMonitor-DEV`, mutex `Local\LightMonitor-DEV.UI`/`.ColorService`,
  classes/AUMID/titles with DEV suffix; fake backend (2 fake monitors) and software fake.
- DEV walls: never load `dxva2.dll` or `magnification.dll`, no real Run key writes, no
  shortcuts, no LightLink, no real `--service`, startup changes in memory only, no network /
  update install (real updater backend refuses; tests inject a local fake backend). Any new
  Win32 API or side effect must have a `g_dev` guard and assertion in `test_pure.c`.
- Settings window (`LightMonitor.Settings[-DEV]`, opened from main Settings button / tray):
  device readiness rows (monitors, DDC/CI VCP probe, software color, standard-user
  permissions + repair hint; LightAPO-aligned tokens/fonts/cards/buttons) and update flow
  (Check -> Download & Install,
  SHA-256 sidecar verified with BCrypt before running setup `--unattended` or extracting
  portable fallback via `--apply-portable-update` helper). App itself stays asInvoker/unelevated.
- App never elevates or writes HKLM; only `src/setup/setup.cpp` elevates. No hardcoded user
  paths/drive letters: use `GetModuleFileName*`, `SHGetSpecialFolderPathW`,
  `HKCU\Software\LightMonitor(-DEV)`.
- Never run production `LightMonitor.exe` or the installed copy in agent tests; only
  `LightMonitor-DEV.exe`/`--dev` under parent phase-2 permission. Local delivery installs/
  relaunches the latest build per the global delivery rule; never touch `dist/` or tag/bump
  version without explicit request.

## Invariants

- Persisted app settings: `HKCU\Software\LightMonitor` values `Monitor`, `StartupTray`
  (DWORD), `TrayMiniLayout` (DWORD default 1), `ShortcutDesktop`/`ShortcutStartMenu` (DWORD
  default 1), window placement `WinLeft/WinTop/WinRight/WinBottom/WinMaximized`, software
  `ColorTemp/Brightness/Hue/Contrast/Saturation`. Run key `...\Run\LightMonitor` is opt-in
  (present only when `Start with Windows` is enabled, default OFF fresh,
  `"<exe>" --service --minimized`; legacy `MonitorControl` and old always-on `--service`
  entries are cleaned). Shortcuts are created only while their setting is enabled (per-user
  `LightMonitor.lnk` with `--window`, idempotent; toggle OFF removes per-user and own public
  link when writable; DEV blocked). Window placement is clamped to the work area.
- Settings window cards: device readiness, General (Start with Windows, Desktop shortcut,
  Start Menu shortcut as 40x20 toggles), Updates, About & credits (`LightMonitor <ver>`,
  Created by Daniel Khadour, MIT License, LightSuite/GitHub links via ShellExecute, DEV
  blocked).
- Software color helper `--service` uses mutex `Local\LightMonitor.ColorService`, arms
  `RegNotifyChangeKeyValue` before reload, survives UI close, restores `g_mag_base` and exits
  when defaults return; software color is desktop-global, test restoration.
- Single instance `Local\LightMonitor.UI` restores existing window; duplicate
  `--service --minimized`/`--silent` exits silently. `--silent` hides window/tray until
  `show_window`; LightLink timer 300 ms visible / 1000 ms hidden.
- Clamps: bright/contrast 0–100, temperature 4000–10000 K (100 K snap), bright sw -100..100,
  hue -30..30, contrast/saturation 0..200; DDC retries 5×80 ms; handle 0 valid; up to 16
  monitors; unsupported VCPs disabled from caps. Tray reset requires inline Yes.
- Keep test seams/signatures used by `test_pure.c` and `render_windows.c` (`dev_*`, `fake_*`,
  `startup_*`, `tray_flyout_dispatch`, `track_proc`, `wnd_proc`, `apply_slider`,
  `refresh_all`, `caps_parse`) and `static` linkage; UI changes must keep harness working and
  update `docs\qa-coverage.md`.
- Version bump requires coordinated `src\app_version.h`, `src\app.manifest`,
  `src\setup\setup.manifest` (`X.Y.Z.0`), and tag `vX.Y.Z` (manual; no workflow). Never
  hardcode version elsewhere.

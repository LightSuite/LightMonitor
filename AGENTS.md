# LightMonitor - Agent Guide

Tiny portable Win32 GUI + CLI controlling physical monitors over DDC/CI (VESA MCCS) via dynamically loaded `dxva2.dll`; optional all-users Win32 installer (`%ProgramFiles%\LightMonitor`, UAC). The app itself is per-user: no service, driver or admin rights.

Standalone in any clone: the condensed safety/delivery below is operative alone; full canonical phases/Safe testing and elevated UI QA live in `windows_tools\AGENTS.md`, precedence/context-zoom/generic rules in the global `AGENTS.md` — never soften them, fix conflicts in the same task.

## Safety & delivery (condensed, not softened)

- Phase 1 (default): investigation, tests, subagents, audits, docs-only — no launch/close/kill/elevate/install/schedule, no synthetic input or UAC, no touching the live session; pure tests, static review, temp-isolated sandbox only; report what was not verified live.
- Phase 2 (parent session only, code change, user present/on explicit request): ends with the latest build running for the user **per the recipe below**, verified by process/window + SHA256 vs `build\` — never a stale copy. Subagents/docs/audit stop at phase 1 (build + checks + unverified report).
- Hardware protection: phase 1 never writes DDC/CI or software-color values; phase 2 records the original, restores it after, asserts read-back; unsupported/unrestorable = `BLOCKED`, never PASS.
- Git/language: never commit/push/tag/publish unless asked (Conventional Commits, English). Chat in Spanish; code, docs and artifacts in English.
- Tests by phase: iterating = compile only (`app-only` fast path) + pure test exe when pure logic changed; full gate only at pre-release/release; delivery = build/tests + verify hash. Report actual output; say plainly if a check was not run or failed.

## Commands

| Command | Purpose |
|---|---|
| `scripts\build.bat` | Build `build\LightMonitor.exe`, copies it to `build\LightMonitor-DEV.exe` (warn-not-fail if locked), builds CLI, `test_render.exe`, `LightMonitor-tests.exe` and runs the pure tests (`TESTS_OK`), then `LightMonitorSetup.exe`; `app-only` skips setup |
| `build\LightMonitor-tests.exe` | Tests-only pure logic: DEV detection/identity/fail-closed, fake dxva2 backend wall, DEV gates, `caps_parse` (no window, no registry writes); wired into `scripts\build.bat` |
| `build\LightMonitor-cli.exe list` / `features` / `caps` / `help` | List monitors / feature names+codes / capabilities / usage |
| `build\LightMonitor-cli.exe <feature> [value]` / `get\|set <code>` | Read/write a DDC/CI feature (prod only; add `--dev` for the fake backend) |
| `build\test_render.exe --render build\qa\renders [main\|tray]` | Tests-only windowless PNG renders with fake state (no DDC/CI/window); rules in the engineering skill |
| `build\test_render.exe --flows build\qa\flows [flow] [light-96\|dark-96\|light-144\|dark-144\|all]` | Tests-only windowless flow harness (DEV fake backend + fake controls/registry, no window/input); PASS/FAIL per assertion + PNG per step; default variant `light-96` |

## Module map

- `src\lightmonitor.c` — single-file Win32 GUI: owner-drawn UI, tray flyout, resident `--service` color helper, per-user startup/shortcuts.
- `src\lightmonitor-cli.c` — standalone CLI with the same DDC/CI layer.
- `src\lightlink.*` — vendored LightLink bus (canonical protocol: `LightSuite\AGENTS.md`); publishes `monitor` state and drains `monitor` commands on the UI thread, failures silent/non-blocking.
- `src\app_version.h` — single version source; `resources\LightMonitorSetup.rc` derives FILEVERSION/strings, `src\setup\setup.manifest` mirrors `MAJOR.MINOR.PATCH.0`.
- `resources\lightmonitor.rc` + `resources\lightmonitor.ico` — app icon.
- `src\setup\setup.cpp` + `src\setup\ui\*` + `resources\LightMonitorSetup.rc` + `src\setup\setup.manifest` — self-contained installer/uninstaller: embeds `build\LightMonitor.exe` as RCDATA 501, UAC + `--auto`, Program Files, HKLM Uninstall, shortcuts with `--window`, SYSTEM CHECK (video driver + monitor/DDC/CI), Finish launches the installed app `--window` unelevated via shell token (no auto-launch before Finish).
- `src\tests\test_pure.c` — pure test executable (`LightMonitor-tests.exe`); `src\tests\render_windows.c` — windowless renders + flow harness (`test_render.exe`).
- `scripts\build.bat` — `gcc -O2 -Wall -Wextra -mwindows` (+g++/windres for setup), outputs to `build\`, runs the pure tests, ends with `BUILD_OK`.

## DEV sandbox (agent build - never the prod copy)

`build\LightMonitor-DEV.exe` is the agents' own sandbox: same binary as `build\LightMonitor.exe`, detected at startup by exe name (`-DEV.`) or the `--dev` token, resolved before AppUserModelID/mutex/class/registry/`--service`; fail-closed (aborts instead of falling back to prod identity). Isolated: `HKCU\Software\LightMonitor-DEV` (only store; no files), mutexes `Local\LightMonitor-DEV.UI`/`.ColorService`, classes `LightMonitorWindow-DEV`/`LightMonitorTrayFlyout-DEV`, AUMID `LightSuite.LightMonitor-DEV`, title `LightMonitor - <monitor> (DEV)`, flyout caption and tray tip `LightMonitor v<version> (DEV)`, flyout header `v<version> (DEV)`.

- Walls (`dev_*`/`g_dev` guards in `src\lightmonitor.c`, fake backend `fake_*`): `dxva2.dll` is never loaded — enumeration, open, caps and every VCP get/set only reach the in-memory fake (2 fake monitors; any non-fake `p*` pointer is refused); `magnification.dll`/the desktop color helper are never touched (driver sliders are an in-memory/DEV-key fake driver); startup checkbox toggles in memory only (Run key never read/written); no shortcuts, no LightLink bus, no elevation. CLI `--dev` or a `*-DEV.*` copy uses the same fake backend (no dxva2).
- Only the parent session (phase 2) launches the DEV copy, one instance, minimized; subagents never launch it and never touch the prod/installed copy. Windowless tests/flows use fake state and do not launch DEV.
- `--flows` runs with the real DEV fake backend plus a fake control/window/registry layer; it never covers native combo dropdown lists, MessageBox, real tray icon/context menu, window chrome/placement/OS input, `show_tray_flyout` positioning, LightLink, real DDC/CI hardware or the real Magnification effect (printed as `FLOWS_NOT_COVERED`).

## Repo invariants

- Behavior contracts, shared state, UI rules, QA profile and CLI exit codes: only home is `skills\lightmonitor-engineering\SKILL.md`.
- No hardcoded user paths/drive letters — `GetModuleFileName`, `SHGetSpecialFolderPathW`, `HKCU`, repo-relative paths. App never requires admin (installer alone elevates); binary small, dependency-free, no external runtime libs.
- DDC/CI failures show a clear message and never crash.

## Delivery recipe (phase 2 only)

Stop any running instance, rebuild with `scripts\build.bat`, relaunch non-elevated `build\LightMonitor.exe --window` from a non-elevated shell (desktop shell token if the shell is elevated), leave it open, and verify process + main-window title/version + SHA256 vs `build\`. If launch or a check is blocked, report the actual output and which build/version remains running.

## Skills & docs

- `skills\lightmonitor-engineering\SKILL.md` — invariants, shared state, UI rules, QA profile, CLI asserts.
- No dedicated UI/QA/release skill: packaging is `scripts\build.bat` (also builds `LightMonitorSetup.exe`); never publish/tag unless explicitly asked.
- `docs\memory.md` — short non-normative index; promote lasting invariants to this file or the skill.

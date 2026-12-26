---
name: lightmonitor-engineering
description: Work on LightMonitor's Win32 DDC/CI GUI/CLI, tray behavior, startup entry, desktop shortcut and release packaging. Use when modifying LightMonitor source, build scripts or docs.
---

# LightMonitor Engineering

## Key Files

- `src\lightmonitor.c` - GUI and tray; all UI is custom-painted with GDI and logical DPI scaling (`S()`).
- `src\lightmonitor-cli.c` - CLI; shares DDC/CI concepts but standalone.
- `resources\lightmonitor.rc` + `resources\lightmonitor.ico` - icon resource.
- `scripts\build.bat` - gcc/windres build; outputs to `build\`.
- `src\app_version.h` - single source of the app/installer version.
- `src\setup\setup.cpp` + `resources\LightMonitorSetup.rc` + `src\setup\setup.manifest` + `src\setup\ui\*` - self-contained Win32 installer/uninstaller like LightCleaner (`build\LightMonitorSetup.exe`): UAC elevation with `--auto` continuation (no second click), Program Files install, HKLM Uninstall, Start Menu + optional Desktop shortcuts, SYSTEM CHECK card detecting video driver + monitor/DDC/CI (5 retries, zero physical-monitor handles handled), and a Finish screen whose Finish button launches the installed app with `--window` unelevated via the shell token; payload RCDATA 501 = LightMonitor.exe. Built by `scripts\build.bat`.

## Context Zoom

Method: condensed Context zoom in this repo's `AGENTS.md` (Portable agent rules) governs; an optional user-level fuller method may expand it when present. Do not fork the method here.
LightMonitor delta only — shared state to enumerate before editing shared
infrastructure: DDC/CI device/handle registries, software-color helper
state, custom-paint caches. Never hold a handle into a registry across
nested calls that can mutate it; cache keys include DPI scale and monitor
identity. GDI app: DirectWrite/ClearType notes apply only where a
DirectWrite renderer exists.
Local levels: N0 register/value · N1 GUI/CLI component · N2 DDC/CI
pipeline · N3 global state (registry, helper process, caches) · N4 monitor
firmware, GPU driver, OS.

## Behavior Contracts

- **Startup**: registry value `LightMonitor` under `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`; checked writes `"<current exe path>" --service --minimized` (helper + tray UI), unchecked writes `"<current exe path>" --service` (helper only, so saved software color stays applied). The entry is always present and refreshed to the current executable path on launch, preserving the checked/unchecked state from `HKCU\Software\LightMonitor\StartupTray`; legacy entries without that flag are migrated as checked, and the legacy `MonitorControl` value is removed on toggle.
- **Shortcuts**: `LightMonitor.lnk` in both the user's Desktop and Start Menu (`Programs`) folders, target/working dir/icon updated to current exe on every launch. The portable exe has no installer dependency; the optional self-contained `LightMonitorSetup.exe` installs for all users to Program Files.
- **Resident color helper**: the UI spawns `LightMonitor.exe --service` hidden; it owns `MagSetFullscreenColorEffect`, watches `HKCU\Software\LightMonitor` with one open key + `RegNotifyChangeKeyValue` (reloading only on change, 100 ms poll fallback if notify cannot be armed), and survives closing/quitting the UI. Single instance via `Local\LightMonitor.ColorService` mutex. Default/Reset values restore the previous effect and exit the helper; changing a software value again respawns it.
- **Single UI instance**: `Local\LightMonitor.UI` mutex. A second launch restores the existing window (including a hidden sign-in/tray instance) and exits; duplicate `--service --minimized` launches exit silently. The color helper is separate (`Local\LightMonitor.ColorService`).
- **Close**: hides to tray (WM_CLOSE hides; does not exit). Quit closes the UI only; the color helper stays alive.
- **Minimize button**: `WM_SYSCOMMAND SC_MINIMIZE` hides to tray.
- **Show desktop**: do not hide on `WM_SIZE SIZE_MINIMIZED`; the window should minimize normally to the taskbar and restore.
- **Tray**: single left click opens the original compact panel (`LightMonitorTrayFlyout`, 324 logical px wide): header with version, monitor name/status, hardware Brightness/Contrast sliders (% values), **Reset brightness & contrast** button (sets both hardware sliders to 50, transforms inline into "Are you sure?" with Yes/No; No or Escape cancels; reset only happens on Yes; software color reset stays in the full window), and rows **Refresh** then **Open LightMonitor** (last/bottom row); it scrolls when the screen is short. Opening the panel from a single tray click never restores/shows the main window (it restores the previous hidden/iconic state after the panel closes; only the Open row or double-click opens the full window). Advanced controls stay in the full window. Setting `HKCU\Software\LightMonitor\TrayMiniLayout` (default 1) toggled by the right-click tray menu's checked "Show quick panel" item; when off, left click does nothing. Double click restores the main window. Right-click menu (native) also has Quit. Anchor the panel bottom-right of the anchor monitor work area (8 px margin, clamped); close on outside click (any mouse button-up), deactivation, capture loss, Esc and WM_CLOSE; arm dismiss handlers only after show/focus and guard against double-open.
- **Startup visibility**: normal launch starts hidden in the notification area (no window in front); `--window` shows the full window immediately; `--minimized` stays hidden for sign-in/duplicate launches.
- **Title**: `LightMonitor - <monitor name>`.
- **No admin / no install (portable app)**: the GUI/CLI stay portable and per-user; the optional `LightMonitorSetup.exe` is an all-users elevated installer with an uninstaller, no service or driver.
- **Spacing and text hierarchy**: use 4/8/12/16 logical px (`S()`) steps; keep >= 8 px between controls/buttons/combos, between cards, and between lists and scrollbars (center scrollbars in their gutter). Make section headers, labels, values, hints and status visually distinct with font/color; never ship flat text with no hierarchy. Inspect a screenshot of the changed window before finishing.
- **Interaction direction**: wheel up increases slider values or scrolls lists up; wheel down decreases values or scrolls down; dragging up/right increases and scrollbar thumbs move down/right with increasing offset. Never invert wheel/drag/scroll direction.

## Build & Test

```powershell
.\scripts\build.bat
.\build\LightMonitor.exe
.\build\LightMonitor-cli.exe list
```

- **Delivery (phase 2, parent session only):** stop any running instance, rebuild, relaunch `build\LightMonitor.exe`, verify the running process is the new build, and leave it open for the user to test. Subagents/docs-only tasks stop at build + plain report of which build/version remains running.
- Check window title and slider values against the physical monitor.
- Verify shortcut target/icon with the Windows shell after moving the folder.
- Verify Show desktop: window remains visible in taskbar as minimized (not hidden to tray), then restores.
- Test normal launch starts hidden with tray icon (no foreground window), `--window` shows the full window.
- Test tray clicks: single left click opens the flyout bottom-right of the work area (8 px margin), double click opens the main window, right click shows Show quick panel toggle + Quit (toggle persisted in registry `TrayMiniLayout`); with the toggle off, left click does nothing.
- Test the compact panel: Brightness/Contrast sliders update values, Reset brightness & contrast enters inline Yes/No confirmation (No/Escape cancels; Yes sets both hardware sliders to 50), Refresh/Open rows work, Escape/click-outside closes it, single tray click never opens the main window while hidden or minimized, and the scroll path works on short screens.
- Clean up any temporary test files; never leave personal paths in code/docs.

## Agent-driven Windows UI QA (elevated end-to-end, always)

Follow the global canonical method (`Agent-driven Windows UI QA` in the
user-level AGENTS.md) in every test situation. LightMonitor
profile: captures/clicks on the elevated QA instance are
same-integrity direct — from medium integrity, clicks on elevated windows
would be dropped by UIPI. Hardware
DDC/CI effects that cannot be exercised are declared `BLOCKED`/`not covered`,
never implied.

LightMonitor specifics (from source):

- **Identities**: main window class `LightMonitorWindow`, title
  `LightMonitor - <monitor name>`; tray flyout class `LightMonitorTrayFlyout`,
  title `LightMonitor`, `WS_POPUP`/`WS_EX_TOOLWINDOW`, 324 logical px wide;
  installer class `LightMonitor.Setup`. Single UI instance via
  `Local\LightMonitor.UI`; color helper via `Local\LightMonitor.ColorService`.
- **Launch states**: plain launch and `--minimized` start hidden in the tray
  (no visible window); `--window` shows the main window; `--service` is the
  hidden color helper only (no UI window to capture). A second plain launch
  restores the existing window even when tray-hidden. Close and the minimize
  button hide to tray; Windows Show desktop minimizes to the taskbar instead
  (no `SIZE_MINIMIZED` hide handler) — assert those states separately.
- **Capture limits**: `PrintWindow` (`PW_RENDERFULLCONTENT`) only when the
  target window is visible/restored; validate the PNG (size, dimensions,
  distinct-color count) and read it back. While tray-hidden or minimized,
  capture is `BLOCKED` — restore first (`--window` or a second launch in the
  phase-2 harness you launched yourself), never fake a capture and never
  `CopyFromScreen` hoping the window is in front.
- **Owner-drawn vs real controls**: the main window has real child controls
  (trackbars, combos, buttons) that UIA tools may see; the tray flyout is
  custom-painted with no UIA children, so drive it by `PostMessageW`
  (`WM_LBUTTONDOWN/UP`) to its HWND using paint geometry. Screenshots are
  evidence, never the assertion surface.
- **Deterministic asserts (phase-2 harness)**: `scripts\build.bat` ends with
  `BUILD_OK`; exe presence + SHA256 vs `build\`; window class/title; registry
  `HKCU\Software\LightMonitor` (`Monitor`, `TrayMiniLayout`, `StartupTray`,
  saved software-color values), Run entry
  `HKCU\Software\Microsoft\Windows\CurrentVersion\Run\LightMonitor`, and
  Desktop/Start Menu `LightMonitor.lnk` targets (`--window`). Back up and
  restore user registry/shortcut state around mutations; cleanup asserts
  their restoration/removal as applicable.
- **CLI asserts**: `LightMonitor-cli.exe` — `list`, `features`, bare run,
  `<feature> [value]`, `get/set <code>`, `caps`, `help`. Exit codes: `0` ok,
  `1` dxva2 load / no physical monitors / unknown feature / bad number,
  `2` VCP did not answer or set failed. Note `help`/`features` still return
  `1` when no physical monitor is found (monitor enumeration runs first).
  Read-only commands (`list`, `features`, feature read, `caps`) are safe
  asserts; writes change real hardware — see below.
- **Hardware blocking**: DDC/CI reads/writes (brightness, contrast, RGB,
  input, power, software color) need a real DDC/CI-capable monitor. When
  none is present, `caps`/reads fail, or the value cannot be restored,
  declare those asserts `BLOCKED`, never `PASS`. In phase 2, record the
  original value before any write, restore it after, and assert the
  read-back; phase 1 never writes hardware values.

## External skills (optional, not vendored)

- `microsoft/winappcli@winapp-ui-automation` (skills.sh: 203 installs,
  1.4K stars, Snyk Warn; local copy at `windows_tools\.agents\skills\`):
  optional, only with the `winapp` CLI installed and only for the main
  window's real UIA controls. Not canonical for the owner-drawn tray flyout;
  the `PrintWindow`/`PostMessageW` fallback above stays canonical.
- `affaan-m/ecc@windows-desktop-e2e` (skills.sh: 8.6K installs, 329K stars,
  Snyk Warn; pywinauto/UIA): rejected as canonical — its UIA-first model
  does not reach the custom-painted flyout. Condition-wait patterns only.
- `microsoft/win-dev-skills@winui-ui-testing` (202 installs, 540 stars):
  rejected — WinUI/XAML-focused; LightMonitor is owner-drawn Win32/GDI.
- `martinholovsky/claude-skills-generator@windows-ui-automation` (1.4K
  installs, 48 stars, self-rated HIGH risk): rejected — <100 stars, unknown
  single author, input-injection surface not needed here.

Re-verify installs/stars/audits on skills.sh before any future adoption;
never install without explicit user confirmation.

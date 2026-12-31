<div align="center">
  <img src="docs/screenshots/icon.png" alt="LightMonitor icon" width="96">
  <h1>LightMonitor</h1>
  <p><strong>Control your monitors without touching the OSD.</strong></p>
  <p>LightMonitor drives hardware brightness, contrast, color presets and input switching from the tray or a script, using DDC/CI — the protocol your monitor already speaks. When the monitor's built-in menu can't go far enough, a software color layer covers temperature, hue, saturation and more. No driver, no service, and no admin rights to run portably.</p>
  <p>
    <a href="https://github.com/LightSuite/LightMonitor/releases/latest"><img src="https://img.shields.io/github/v/release/LightSuite/LightMonitor?style=flat&label=release&color=08C" alt="Latest release"></a>
    <a href="#notes"><img src="https://img.shields.io/badge/Windows%2010%2022H2%20%7C%2011%20x64-4493F8?style=flat-square&logo=windows&logoColor=white" alt="Windows 10 22H2 and Windows 11 x64"></a>
    <a href="LICENSE"><img src="https://img.shields.io/github/license/LightSuite/LightMonitor?style=flat&color=08C" alt="MIT License"></a>
  </p>
  <p>
    <a href="https://github.com/LightSuite/LightMonitor/releases/latest">Download</a> ·
    <a href="#features">Features</a> ·
    <a href="#screenshots">Screenshots</a> ·
    <a href="#installation">Installation</a> ·
    <a href="#usage">Usage</a> ·
    <a href="#building-from-source">Build from source</a> ·
    <a href="#notes">Notes</a>
  </p>
</div>

<p align="center">
  <img src="docs/screenshots/demo.gif" alt="LightMonitor hardware and software color sliders" width="100%">
</p>

## Why LightMonitor

Adjusting brightness or color usually means reaching for the monitor buttons and clicking through the OSD, or installing a vendor utility that only understands its own display. LightMonitor talks DDC/CI directly to each physical monitor, shows what each one actually supports, and adds a desktop-wide software color layer for what the hardware can't do.

| | LightMonitor | Monitor OSD / vendor utility |
|---|---|---|
| Works across mixed monitor brands | Yes, one app | Usually one vendor per tool |
| Tray quick panel for brightness and contrast | Yes | No |
| Software color layer (temperature, hue, saturation) | Yes | Rarely |
| Scriptable from the command line | Yes, with `LightMonitor-cli` | No |
| Driver or background service needed | No | Often yes for vendor tools |
| Background network access | None — updates only when you check | Varies |
| License | MIT | Varies |

## Table of contents

- [Why LightMonitor](#why-lightmonitor)
- [Features](#features)
- [Screenshots](#screenshots)
- [Installation](#installation)
- [Usage](#usage)
- [Building from source](#building-from-source)
- [Notes](#notes)
- [Contributing](#contributing)
- [License](#license)
- [Acknowledgements](#acknowledgements)

## Features

**Hardware control**

- **Every monitor, minus the OSD:** hardware brightness, contrast, RGB gains, color preset and input source for each physical monitor. Capabilities are read from the monitor itself, and unsupported controls are disabled instead of failing.
- **Software color layer:** temperature, brightness, hue, contrast and saturation applied desktop-wide by a hidden helper that keeps running after you close the window. Reset restores the previous effect.

**Desktop**

- **Brightness in one click:** single-click the tray icon for a compact panel with Brightness and Contrast sliders, Reset brightness & contrast (with inline confirmation), Refresh and Open LightMonitor.
- **Tray and window:** starts hidden in the tray; single-click opens the quick panel, double-click or `--window` opens the full window.
- **Native look:** a single exe that follows Windows light/dark mode and your accent color.
- **Startup:** optional **Start on startup (minimized)** tray UI; the hidden color helper always starts at sign-in so saved software color stays applied.

**Command line**

- **Scriptable:** `LightMonitor-cli list|features|caps` inspects monitors, and you can read or set any feature or VCP code (`brightness 40`, `brightness +5`) for scripts and shortcuts.

**Setup and updates**

- **Know your setup is ready:** Settings checks monitors, DDC/CI response, software color and standard-user permissions, then explains in plain words what is available.
- **Updates on request:** update checks run only when you click **Check for updates**; downloads are installed from Settings after SHA-256 verification, and nothing checks or talks to the network in the background.
- **Clean exit:** uninstall from Settings > Apps; no service or driver is left behind.

## Screenshots

<p align="center">
  <img src="docs/screenshots/feature-hardware.png" alt="LightMonitor main window with hardware monitor sliders and settings" width="45%">
</p>
<p align="center">
  <img src="docs/screenshots/feature-tray.png" alt="LightMonitor tray quick panel with brightness, contrast and reset" width="32%">
</p>

## Installation

Download from [GitHub Releases](https://github.com/LightSuite/LightMonitor/releases/latest):

<details>
<summary><strong>Setup</strong> — <code>LightMonitor-v&lt;version&gt;-win64-setup.exe</code></summary>

All-users install; Windows asks for elevation once. Uninstall from Settings > Apps.

</details>

<details>
<summary><strong>Portable</strong> — <code>LightMonitor-v&lt;version&gt;-win64.zip</code></summary>

Unzip and run `LightMonitor.exe` from anywhere. No install needed.

</details>

Settings live in `HKCU\Software\LightMonitor`. Update checks run only when you ask, and downloads are verified with SHA-256 before installing.

## Usage

| To… | Do this |
|---|---|
| Open the quick panel | Single-click the tray icon. |
| Open the full window | Double-click the tray icon, or launch with `--window`. |
| Start hidden at sign-in | Check **Start on startup (minimized)**. The hidden color helper still starts at sign-in to keep saved software color applied. |
| Reset brightness and contrast | Use **Reset brightness & contrast** in the tray panel and confirm inline. |
| Inspect monitors from a script | Run `LightMonitor-cli list`, `LightMonitor-cli features` or `LightMonitor-cli caps`. |
| Set a value from a script | Run e.g. `LightMonitor-cli brightness 40` or `LightMonitor-cli brightness +5`. |
| Check device readiness | Open **Settings** to see monitor, DDC/CI, software color and permission results. |
| Update | Open **Settings** and click **Check for updates**. |

## Building from source

Requires MinGW-w64 `gcc`, `g++` and `windres` on `PATH`.

```powershell
.\scripts\build.bat           # full: GUI + CLI + setup
.\scripts\build.bat app-only  # iteration: GUI + CLI only, fast
```

To build, install, verify and launch the current production version locally:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\release-local-run.ps1
```

This closes the running app, runs the local release build and tests, packages the artifacts, installs the production build (showing UAC when needed), verifies the installed executable's SHA-256, and leaves the installed app running.


## Notes

- **Compatibility:** Windows 10 22H2 and Windows 11, x64.
- **DDC/CI:** must be enabled in the monitor OSD (many ship with it off). Laptop panels, docks, KVMs and some adapters may not expose it; unsupported controls are disabled and failures are reported, never crashed on.
- **Limits:** hardware brightness and contrast are clamped to 0–100; up to 16 monitors are supported; each VCP request is retried 5 times at 80 ms.
- **Software color scope:** affects the whole desktop and is not HDR-aware. Ranges: temperature 4000–10000 K (100 K steps), hue −30..30, brightness −100..100, contrast and saturation 0..200.
- **CLI exit codes:** 0 ok, 1 no monitor / unknown feature / invalid number, 2 VCP no response or set failure.
- **DEV sandbox:** `LightMonitor-DEV.exe` or `--dev` uses a fake backend and isolated identity, with DDC, magnification, startup, shortcuts, LightLink and updater side effects disabled.

## Contributing

Found a bug or have a suggestion? Open an issue on [GitHub Issues](https://github.com/LightSuite/LightMonitor/issues).

## License

MIT License — see [LICENSE](LICENSE). Made by Daniel Khadour.

## Acknowledgements

Designed and built by Daniel Khadour. Part of the [LightSuite](https://github.com/LightSuite) family.

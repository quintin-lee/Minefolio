# Minefolio Windows Desktop

Lightweight native **Win32 + Microsoft Edge WebView2** thin client for Windows 10/11 (x86_64).

It connects to any running Minefolio server — local Docker, WSL2 (`http://127.0.0.1:8080`), LAN NAS, or HTTPS reverse proxy — with zero Chromium bundle bloat.

## Prerequisites (Runtime)

- Windows 10 / Windows 11 (x86_64)
- **Microsoft Edge WebView2 Runtime** (pre-installed on Windows 11 and modern Windows 10)

## Quick Start

1. Launch `minefolio-desktop.exe`.
2. On first launch, enter your Minefolio server URL (for example `http://127.0.0.1:8080` for local Docker/WSL2, or `https://finance.example.com`) and click **测试并连接** (or **直接连接**).
3. Settings and WebView2 cache/cookies are saved under `%LOCALAPPDATA%\Minefolio\` (`desktop.ini` + `webview2\`).

## CLI Options & Shortcuts

```text
--url <URL>          Connect directly to Minefolio server (http:// or https://)
--config <PATH>      Override desktop.ini configuration file path
--devtools           Enable Edge WebView2 DevTools (F12)
--minimize-to-tray   Minimize to system tray when closing the window
--reset-server       Open server setup page on launch
--version            Print version and exit
--help, -h           Show this help message
```

- `F5`: Reload page
- `Ctrl+Shift+S`: Open server setup / switch server
- `F12`: Open Edge WebView2 DevTools (when `--devtools` is enabled)

## Building Locally on Windows

Requires Visual Studio 2022 (or Build Tools with C++17 + Windows SDK), CMake 3.20+, and optionally Inno Setup 6 (`iscc`) for the installer:

```powershell
pwsh -File desktop-win/scripts/build-windows.ps1
```

Outputs are generated in `desktop-win/dist/`:
- `minefolio-desktop-windows-x86_64-portable.zip` (+ `.sha256`)
- `minefolio-desktop-windows-x86_64-setup.exe` (+ `.sha256`, when Inno Setup 6 is installed)

## CI & Releases

`.github/workflows/ci.yml` (`desktop-windows` job) builds, tests (`test_win_config`), smoke-tests, and packages both the portable ZIP and Inno Setup installer on every push/PR, and attaches versioned artifacts to GitHub Releases on `v*` tags.

# Minefolio Linux Desktop

Native Linux desktop client powered by **GTK 3 + WebKitGTK 4.1** and the in-process **C23 `minefolio_core` / `csilk`** engine.

- Single process, zero external reverse proxy: binds `127.0.0.1` only (`loopback_only` guard) and serves both `/api/*` and the Vue 3 SPA (`frontend/dist`).
- Stores data in XDG standard directories (`~/.local/share/minefolio/minefolio.db`, `~/.config/minefolio/jwt.secret`, `~/.cache/minefolio/webkit`).
- Single-instance via `GtkApplication` (`io.minefolio.Desktop`), native save dialogs for CSV/backup exports, external link handoff, keyboard shortcuts, and optional Ayatana AppIndicator system tray.

## System Dependencies

### Arch Linux
```bash
sudo pacman -S gtk3 webkit2gtk-4.1 libayatana-appindicator cmake pkgconf
```

### Ubuntu / Debian
```bash
sudo apt install libgtk-3-dev libwebkit2gtk-4.1-dev libayatana-appindicator3-dev cmake pkg-config
```

### Fedora
```bash
sudo dnf install gtk3-devel webkit2gtk4.1-devel libayatana-appindicator-gtk3-devel cmake pkgconf-pkg-config
```

## Build & Run

```bash
# Build frontend + desktop binary (Release)
./scripts/build-desktop.sh

# Launch directly
./backend/build-desktop/minefolio-desktop
```

For development/sanitized unit tests:
```bash
cmake -S backend -B backend/build-desktop -G "Unix Makefiles" \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo -DMINEFOLIO_BUILD_DESKTOP=ON
./backend/tests/run_isolated.sh build backend/build-desktop
./backend/tests/run_isolated.sh unit backend/build-desktop
```

## CLI Options & Shortcuts

```text
--port <N>           Preferred loopback port (default: 18480)
--data-dir <PATH>    Override SQLite & runtime data directory
--static-dir <PATH>  Override frontend dist directory
--devtools           Enable WebKit Inspector (F12)
--minimize-to-tray   Hide to system tray on window close
--version            Print version and exit
```

- `F5` / `Ctrl+R`: Reload
- `Ctrl++` / `Ctrl+-` / `Ctrl+0`: Zoom in / out / reset
- `F12`: Open WebKit Inspector (requires `--devtools`)
- `Ctrl+Q`: Quit (exits cleanly even in tray mode and checkpoints SQLite WAL)

## Install & AppImage Packaging

Install into `~/.local`:
```bash
./scripts/build-desktop.sh --install-user
```

Stage an `AppDir` or build an `AppImage` locally (requires `appimagetool` on `PATH` or `APPIMAGETOOL=...`):
```bash
# Stage AppDir only
./scripts/build-desktop.sh --appdir ./Minefolio.AppDir

# Or build AppImage directly
./scripts/build-desktop.sh --appimage ./Minefolio-x86_64.AppImage
```

CI (`.github/workflows/ci.yml` `desktop-appimage` job) automatically builds `Minefolio-x86_64.AppImage` + `.sha256` on every push/PR and attaches `minefolio-desktop-<tag>-x86_64.AppImage` to GitHub Releases on `v*` tags.

## Troubleshooting (Wayland / NVIDIA)

If WebKitGTK shows a blank window or GPU compositing glitch on Wayland/NVIDIA systems, launch with:
```bash
WEBKIT_DISABLE_DMABUF_RENDERER=1 ./backend/build-desktop/minefolio-desktop
```

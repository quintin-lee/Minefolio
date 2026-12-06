#!/usr/bin/env bash
# scripts/build-desktop.sh — build, user-install, stage AppDir, or package AppImage
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
BUILD_DIR="${MINEFOLIO_DESKTOP_BUILD_DIR:-$ROOT_DIR/backend/build-desktop}"
BUILD_TYPE="${MINEFOLIO_BUILD_TYPE:-Release}"

SKIP_FRONTEND=0
SKIP_BUILD=0
INSTALL_USER=0
STAGE_APPDIR=0
BUILD_APPIMAGE=0
APPDIR_PATH="$ROOT_DIR/Minefolio.AppDir"
APPIMAGE_OUT="$ROOT_DIR/Minefolio-x86_64.AppImage"

usage() {
  cat <<'EOF'
Usage: build-desktop.sh [options]

Options:
  --skip-frontend      Skip 'npm --prefix frontend run build'
  --skip-build         Skip CMake configure/build (reuse existing BUILD_DIR)
  --install-user       Install binary, dist/, sql/, icon, and .desktop into ~/.local
  --appdir [DIR]       Stage an FHS AppDir (default: ./Minefolio.AppDir)
  --appimage [OUT]     Stage AppDir and build an AppImage (default: ./Minefolio-x86_64.AppImage)
  -h, --help           Show this help message

Environment:
  MINEFOLIO_DESKTOP_BUILD_DIR  CMake build directory (default: backend/build-desktop)
  MINEFOLIO_BUILD_TYPE         CMake build type (default: Release)
  APPIMAGETOOL                 Path to appimagetool executable (optional)
EOF
}

while [ "$#" -gt 0 ]; do
  case "$1" in
    --skip-frontend) SKIP_FRONTEND=1; shift ;;
    --skip-build)    SKIP_BUILD=1; shift ;;
    --install-user)  INSTALL_USER=1; shift ;;
    --appdir)
      STAGE_APPDIR=1
      if [ "${2:-}" != "" ] && [[ "${2:-}" != -* ]]; then
        APPDIR_PATH="$2"
        shift 2
      else
        shift
      fi
      ;;
    --appimage)
      STAGE_APPDIR=1
      BUILD_APPIMAGE=1
      if [ "${2:-}" != "" ] && [[ "${2:-}" != -* ]]; then
        APPIMAGE_OUT="$2"
        shift 2
      else
        shift
      fi
      ;;
    -h|--help) usage; exit 0 ;;
    *) printf '[build-desktop] Unknown option: %s\n' "$1" >&2; exit 2 ;;
  esac
done

MG_DIR="$ROOT_DIR/backend/tests"
if [ -f "$MG_DIR/memory_guard.sh" ]; then
  # shellcheck source=../backend/tests/memory_guard.sh
  source "$MG_DIR/memory_guard.sh"
fi

BUILD_JOBS="$(capped_parallel_flag 2>/dev/null || echo -j4)"
BUILD_MEM="${MINEFOLIO_BUILD_MEM_LIMIT:-6G}"

if [ "$SKIP_FRONTEND" -eq 0 ]; then
  echo "[build-desktop] Building frontend SPA..."
  npm --prefix "$ROOT_DIR/frontend" run build
fi

if [ ! -f "$ROOT_DIR/frontend/dist/index.html" ]; then
  echo "[build-desktop] ERROR: $ROOT_DIR/frontend/dist/index.html not found." >&2
  exit 1
fi

if [ "$SKIP_BUILD" -eq 0 ]; then
  echo "[build-desktop] Configuring CMake ($BUILD_TYPE) in $BUILD_DIR..."
  cmake -S "$ROOT_DIR/backend" -B "$BUILD_DIR" \
    -G "Unix Makefiles" \
    -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
    -DMINEFOLIO_BUILD_DESKTOP=ON

  echo "[build-desktop] Building minefolio-desktop ($BUILD_JOBS, cap $BUILD_MEM)..."
  if command -v run_mem_capped >/dev/null 2>&1; then
    run_mem_capped "$BUILD_MEM" cmake --build "$BUILD_DIR" --target minefolio-desktop "$BUILD_JOBS"
  else
    cmake --build "$BUILD_DIR" --target minefolio-desktop "$BUILD_JOBS"
  fi
fi

if [ ! -x "$BUILD_DIR/minefolio-desktop" ]; then
  echo "[build-desktop] ERROR: $BUILD_DIR/minefolio-desktop not found." >&2
  exit 1
fi

if [ "$INSTALL_USER" -eq 1 ]; then
  PREFIX="$HOME/.local"
  echo "[build-desktop] Installing to $PREFIX..."
  DESTDIR="" cmake --install "$BUILD_DIR" --component minefolio_desktop --prefix "$PREFIX"
  if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database "$PREFIX/share/applications" >/dev/null 2>&1 || true
  fi
  echo "[build-desktop] Installed: $PREFIX/bin/minefolio-desktop"
fi

bundle_safe_libs() {
  local bin_path="$1"
  local lib_dir="$2"
  mkdir -p "$lib_dir"

  # Only bundle portable non-system application/framework libs; leave glibc,
  # GTK3, WebKitGTK 4.1, GL/Wayland/X11, libcurl, sqlite3, zlib on host.
  local lib_path base_name
  while IFS= read -r lib_path; do
    [ -f "$lib_path" ] || continue
    base_name="$(basename "$lib_path")"
    case "$base_name" in
      libuv.so*|libyaml-*.so*|libnghttp2.so*|libllhttp.so*|\
      libayatana-appindicator3.so*|libayatana-ido3-*.so*|\
      libdbusmenu-glib.so*|libdbusmenu-gtk3.so*|\
      libcrypto.so.*|libssl.so.*)
        cp -L "$lib_path" "$lib_dir/$base_name"
        chmod 0755 "$lib_dir/$base_name"
        ;;
    esac
  done < <(ldd "$bin_path" | awk '/=> \// {print $3}')

  if command -v patchelf >/dev/null 2>&1; then
    patchelf --set-rpath '$ORIGIN/../lib' "$bin_path"
    for so_file in "$lib_dir"/*.so*; do
      [ -f "$so_file" ] || continue
      patchelf --set-rpath '$ORIGIN' "$so_file" || true
    done
  fi
}

stage_appdir() {
  echo "[build-desktop] Staging AppDir at $APPDIR_PATH..."
  rm -rf "$APPDIR_PATH"
  DESTDIR="$APPDIR_PATH" cmake --install "$BUILD_DIR" --component minefolio_desktop --prefix /usr
  rm -rf "$APPDIR_PATH/usr/include" \
         "$APPDIR_PATH/usr/lib/cmake" \
         "$APPDIR_PATH/usr/lib/pkgconfig" \
         "$APPDIR_PATH/usr/lib/"*.a

  local dist_dst="$APPDIR_PATH/usr/share/minefolio/dist"
  if [ ! -f "$dist_dst/index.html" ]; then
    mkdir -p "$dist_dst"
    cp -a "$ROOT_DIR/frontend/dist/." "$dist_dst/"
  fi
  if [ ! -f "$dist_dst/index.html" ]; then
    echo "[build-desktop] ERROR: $dist_dst/index.html missing after install." >&2
    exit 1
  fi

  cp "$ROOT_DIR/desktop/packaging/minefolio.desktop" "$APPDIR_PATH/minefolio.desktop"
  if command -v desktop-file-validate >/dev/null 2>&1; then
    desktop-file-validate "$APPDIR_PATH/minefolio.desktop"
  fi

  if [ -f "$ROOT_DIR/frontend/public/android-chrome-192x192.png" ]; then
    cp "$ROOT_DIR/frontend/public/android-chrome-192x192.png" "$APPDIR_PATH/minefolio.png"
    ln -sf minefolio.png "$APPDIR_PATH/.DirIcon"
  fi

  bundle_safe_libs "$APPDIR_PATH/usr/bin/minefolio-desktop" "$APPDIR_PATH/usr/lib"

  cat > "$APPDIR_PATH/AppRun" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
HERE="$(dirname "$(readlink -f "$0")")"
exec "$HERE/usr/bin/minefolio-desktop" "$@"
EOF
  chmod +x "$APPDIR_PATH/AppRun"
  echo "[build-desktop] AppDir ready at $APPDIR_PATH"
}

if [ "$STAGE_APPDIR" -eq 1 ]; then
  stage_appdir
fi

if [ "$BUILD_APPIMAGE" -eq 1 ]; then
  APPIMAGETOOL_BIN="${APPIMAGETOOL:-$(command -v appimagetool || true)}"
  if [ -z "$APPIMAGETOOL_BIN" ] || [ ! -x "$APPIMAGETOOL_BIN" ]; then
    echo "[build-desktop] ERROR: appimagetool not found (set APPIMAGETOOL or install it on PATH)." >&2
    exit 1
  fi
  mkdir -p "$(dirname "$APPIMAGE_OUT")"
  echo "[build-desktop] Building AppImage: $APPIMAGE_OUT"
  ARCH=x86_64 APPIMAGE_EXTRACT_AND_RUN=1 "$APPIMAGETOOL_BIN" --no-appstream "$APPDIR_PATH" "$APPIMAGE_OUT"
  ls -lh "$APPIMAGE_OUT"
fi

echo "[build-desktop] Done: $BUILD_DIR/minefolio-desktop"

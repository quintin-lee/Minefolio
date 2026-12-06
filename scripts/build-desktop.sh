#!/usr/bin/env bash
# scripts/build-desktop.sh — build, user-install, or stage AppDir for Minefolio Linux Desktop
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
BUILD_DIR="${MINEFOLIO_DESKTOP_BUILD_DIR:-$ROOT_DIR/backend/build-desktop}"
BUILD_TYPE="${MINEFOLIO_BUILD_TYPE:-Release}"

SKIP_FRONTEND=0
INSTALL_USER=0
STAGE_APPDIR=0
APPDIR_PATH="$ROOT_DIR/Minefolio.AppDir"

usage() {
  cat <<'EOF'
Usage: build-desktop.sh [options]

Options:
  --skip-frontend      Skip 'npm --prefix frontend run build'
  --install-user       Install binary, dist/, sql/, icon, and .desktop into ~/.local
  --appdir [DIR]       Stage an FHS AppDir (default: ./Minefolio.AppDir) for appimagetool
  -h, --help           Show this help message

Environment:
  MINEFOLIO_DESKTOP_BUILD_DIR  CMake build directory (default: backend/build-desktop)
  MINEFOLIO_BUILD_TYPE         CMake build type (default: Release)
EOF
}

while [ "$#" -gt 0 ]; do
  case "$1" in
    --skip-frontend) SKIP_FRONTEND=1; shift ;;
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

if [ "$INSTALL_USER" -eq 1 ]; then
  PREFIX="$HOME/.local"
  echo "[build-desktop] Installing to $PREFIX..."
  DESTDIR="" cmake --install "$BUILD_DIR" --prefix "$PREFIX"
  if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database "$PREFIX/share/applications" >/dev/null 2>&1 || true
  fi
  echo "[build-desktop] Installed: $PREFIX/bin/minefolio-desktop"
fi

if [ "$STAGE_APPDIR" -eq 1 ]; then
  echo "[build-desktop] Staging AppDir at $APPDIR_PATH..."
  rm -rf "$APPDIR_PATH"
  DESTDIR="$APPDIR_PATH" cmake --install "$BUILD_DIR" --prefix /usr
  cp "$ROOT_DIR/desktop/packaging/minefolio.desktop" "$APPDIR_PATH/minefolio.desktop"
  if [ -f "$ROOT_DIR/frontend/public/android-chrome-192x192.png" ]; then
    cp "$ROOT_DIR/frontend/public/android-chrome-192x192.png" "$APPDIR_PATH/minefolio.png"
  fi
  cat > "$APPDIR_PATH/AppRun" <<'EOF'
#!/usr/bin/env bash
HERE="$(dirname "$(readlink -f "$0")")"
exec "$HERE/usr/bin/minefolio-desktop" "$@"
EOF
  chmod +x "$APPDIR_PATH/AppRun"
  echo "[build-desktop] AppDir ready at $APPDIR_PATH"
fi

echo "[build-desktop] Done: $BUILD_DIR/minefolio-desktop"

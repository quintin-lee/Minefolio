#!/usr/bin/env bash
# desktop/scripts/linux-desktop-smoke.sh — L1 install + L2 GUI/WebKitGTK/embedded-server smoke test
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/../.." && pwd)"

APPIMAGE_PATH=""
BINARY_PATH=""
BUILD_DIR=""
OUT_DIR_ARG="linux-smoke-artifacts"
TIMEOUT_SEC=45
INSIDE_XVFB=0

usage() {
  cat <<'EOF'
Usage: linux-desktop-smoke.sh (--appimage PATH | --binary PATH) [options]

Options:
  --appimage PATH    AppImage artifact to test (APPIMAGE_EXTRACT_AND_RUN=1)
  --binary PATH      Native minefolio-desktop binary to test directly
  --build-dir PATH   CMake desktop build dir; runs isolated --install-user L1 verification
  --output-dir DIR   Directory for logs, marker, config, and screenshot (default: linux-smoke-artifacts)
  --timeout SEC      Startup and page-load timeout in seconds (default: 45)
  -h, --help         Show this help message
EOF
}

while [ "$#" -gt 0 ]; do
  case "$1" in
    --appimage)    APPIMAGE_PATH="$2"; shift 2 ;;
    --binary)      BINARY_PATH="$2"; shift 2 ;;
    --build-dir)   BUILD_DIR="$2"; shift 2 ;;
    --output-dir)  OUT_DIR_ARG="$2"; shift 2 ;;
    --timeout)     TIMEOUT_SEC="$2"; shift 2 ;;
    --inside-xvfb) INSIDE_XVFB=1; shift ;;
    -h|--help)     usage; exit 0 ;;
    *) printf '[linux-smoke] ERROR: unknown option: %s\n' "$1" >&2; exit 2 ;;
  esac
done

if [ -z "$APPIMAGE_PATH" ] && [ -z "$BINARY_PATH" ]; then
  echo "[linux-smoke] ERROR: specify either --appimage or --binary." >&2
  usage >&2
  exit 2
fi

case "$OUT_DIR_ARG" in
  /*) OUT_DIR="$OUT_DIR_ARG" ;;
  *)  OUT_DIR="$PWD/$OUT_DIR_ARG" ;;
esac
mkdir -p "$OUT_DIR"

WORK_DIR="$(mktemp -d "${TMPDIR:-/tmp}/mf-linux-desktop-smoke-XXXXXX")"
APP_PID=""
DBUS_SESSION_BUS_PID=""

kill_tree() {
  local pid="$1"
  local sig="${2:-TERM}"
  [ -n "$pid" ] || return 0
  if kill -0 "$pid" 2>/dev/null; then
    local child
    while IFS= read -r child; do
      [ -n "$child" ] && kill_tree "$child" "$sig"
    done < <(pgrep -P "$pid" 2>/dev/null || true)
    kill "-$sig" "$pid" 2>/dev/null || true
  fi
}

find_desktop_pid() {
  local root_pid="$1"
  local exe_path="" argv0="" comm=""
  exe_path="$(readlink -f "/proc/$root_pid/exe" 2>/dev/null || true)"
  exe_path="${exe_path% (deleted)}"
  if [ -n "$exe_path" ] && [ "${exe_path##*/}" = "minefolio-desktop" ]; then
    echo "$root_pid"
    return 0
  fi
  IFS= read -r -d '' argv0 < "/proc/$root_pid/cmdline" 2>/dev/null || true
  if [ -n "$argv0" ] && [ "${argv0##*/}" = "minefolio-desktop" ]; then
    echo "$root_pid"
    return 0
  fi
  comm="$(cat "/proc/$root_pid/comm" 2>/dev/null || true)"
  if [ "$comm" = "minefolio-desktop" ] || [ "$comm" = "minefolio-deskt" ]; then
    echo "$root_pid"
    return 0
  fi
  local child found=""
  while IFS= read -r child; do
    [ -n "$child" ] || continue
    found="$(find_desktop_pid "$child" || true)"
    if [ -n "$found" ]; then
      echo "$found"
      return 0
    fi
  done < <(pgrep -P "$root_pid" 2>/dev/null || true)
  return 1
}

cleanup() {
  local exit_code=$?
  set +e
  if [ -n "$APP_PID" ] && kill -0 "$APP_PID" 2>/dev/null; then
    kill_tree "$APP_PID" TERM
    sleep 1
    kill_tree "$APP_PID" KILL
    wait "$APP_PID" 2>/dev/null || true
  fi
  if [ -n "$DBUS_SESSION_BUS_PID" ] && kill -0 "$DBUS_SESSION_BUS_PID" 2>/dev/null; then
    kill "$DBUS_SESSION_BUS_PID" 2>/dev/null || true
  fi
  rm -rf "$WORK_DIR"
  exit "$exit_code"
}
trap cleanup EXIT

run_target_cli() {
  local target="$1"
  shift
  if [ "$TARGET_IS_APPIMAGE" -eq 1 ]; then
    APPIMAGE_EXTRACT_AND_RUN=1 "$target" "$@"
  else
    "$target" "$@"
  fi
}

check_cli_flags() {
  local target="$1"
  local label="$2"
  local ver_out help_out
  ver_out="$(run_target_cli "$target" --version)"
  if [[ "$ver_out" != *"minefolio-desktop"* ]]; then
    echo "[linux-smoke] ERROR: unexpected --version output from $label: $ver_out" >&2
    exit 1
  fi
  help_out="$(run_target_cli "$target" --help)"
  if [[ "$help_out" != *"--local"* ]] || [[ "$help_out" != *"--url"* ]]; then
    echo "[linux-smoke] ERROR: unexpected --help output from $label" >&2
    exit 1
  fi
  echo "[linux-smoke] CLI check PASS ($label): $ver_out"
}

# --- L1-a: Isolated --install-user verification ------------------------------
if [ "$INSIDE_XVFB" -eq 0 ] && [ -n "$BUILD_DIR" ]; then
  if [ ! -x "$BUILD_DIR/minefolio-desktop" ]; then
    echo "[linux-smoke] ERROR: $BUILD_DIR/minefolio-desktop not found/executable." >&2
    exit 1
  fi
  INSTALL_HOME="$WORK_DIR/install-home"
  mkdir -p "$INSTALL_HOME"
  echo "[linux-smoke] L1-a: verifying isolated --install-user in $INSTALL_HOME..."
  HOME="$INSTALL_HOME" MINEFOLIO_DESKTOP_BUILD_DIR="$BUILD_DIR" \
    "$ROOT_DIR/scripts/build-desktop.sh" --skip-frontend --skip-build --install-user \
    > "$OUT_DIR/install-user.log" 2>&1

  PREFIX="$INSTALL_HOME/.local"
  for req_file in \
    "$PREFIX/bin/minefolio-desktop" \
    "$PREFIX/share/minefolio/dist/index.html" \
    "$PREFIX/share/minefolio/sql/migration.sql" \
    "$PREFIX/share/minefolio/sql/migrations/sqlite" \
    "$PREFIX/share/applications/minefolio.desktop" \
    "$PREFIX/share/icons/hicolor/192x192/apps/minefolio.png"
  do
    if [ ! -e "$req_file" ]; then
      echo "[linux-smoke] ERROR: missing installed file/dir: $req_file" >&2
      cat "$OUT_DIR/install-user.log" >&2 || true
      exit 1
    fi
  done
  if [ ! -x "$PREFIX/bin/minefolio-desktop" ]; then
    echo "[linux-smoke] ERROR: installed binary is not executable." >&2
    exit 1
  fi
  if command -v desktop-file-validate >/dev/null 2>&1; then
    desktop-file-validate "$PREFIX/share/applications/minefolio.desktop"
  fi
  TARGET_IS_APPIMAGE=0 check_cli_flags "$PREFIX/bin/minefolio-desktop" "installed-user"
fi

# --- L1-b: Target artifact & checksum verification ---------------------------
if [ -n "$APPIMAGE_PATH" ]; then
  if [ ! -x "$APPIMAGE_PATH" ]; then
    chmod +x "$APPIMAGE_PATH" 2>/dev/null || true
  fi
  if [ ! -x "$APPIMAGE_PATH" ]; then
    echo "[linux-smoke] ERROR: AppImage not found/executable: $APPIMAGE_PATH" >&2
    exit 1
  fi
  if [ "$INSIDE_XVFB" -eq 0 ] && [ -f "${APPIMAGE_PATH}.sha256" ]; then
    (cd "$(dirname "$APPIMAGE_PATH")" && sha256sum -c "$(basename "${APPIMAGE_PATH}.sha256")")
  fi
  TARGET_BIN="$APPIMAGE_PATH"
  TARGET_IS_APPIMAGE=1
  if [ "$INSIDE_XVFB" -eq 0 ]; then
    check_cli_flags "$TARGET_BIN" "AppImage"
  fi
else
  if [ ! -x "$BINARY_PATH" ]; then
    echo "[linux-smoke] ERROR: binary not found/executable: $BINARY_PATH" >&2
    exit 1
  fi
  TARGET_BIN="$BINARY_PATH"
  TARGET_IS_APPIMAGE=0
  if [ "$INSIDE_XVFB" -eq 0 ]; then
    check_cli_flags "$TARGET_BIN" "binary"
  fi
fi

# --- L2: Headless Xvfb + WebKitGTK + embedded server runtime smoke -----------
if [ "$INSIDE_XVFB" -eq 0 ]; then
  for tool in xvfb-run curl python3; do
    if ! command -v "$tool" >/dev/null 2>&1; then
      echo "[linux-smoke] ERROR: required tool '$tool' not found on PATH." >&2
      exit 1
    fi
  done

  REEXEC_ARGS=(--inside-xvfb --output-dir "$OUT_DIR" --timeout "$TIMEOUT_SEC")
  if [ -n "$APPIMAGE_PATH" ]; then
    REEXEC_ARGS+=(--appimage "$APPIMAGE_PATH")
  else
    REEXEC_ARGS+=(--binary "$BINARY_PATH")
  fi
  rm -rf "$WORK_DIR"
  exec xvfb-run -a -e "$OUT_DIR/xvfb.log" -s "-screen 0 1280x840x24" \
    bash "$0" "${REEXEC_ARGS[@]}"
fi

if command -v dbus-launch >/dev/null 2>&1; then
  eval "$(dbus-launch --sh-syntax)"
  export DBUS_SESSION_BUS_ADDRESS DBUS_SESSION_BUS_PID
fi

PORT="$(python3 -c 'import socket
s = socket.socket()
s.bind(("127.0.0.1", 0))
print(s.getsockname()[1])
s.close()')"

SMOKE_HOME="$WORK_DIR/smoke-home"
DATA_DIR="$SMOKE_HOME/data"
CONFIG_PATH="$SMOKE_HOME/config/desktop.ini"
MARKER_FILE="$OUT_DIR/marker.txt"
mkdir -p "$SMOKE_HOME/config" "$SMOKE_HOME/cache" "$DATA_DIR"

export HOME="$SMOKE_HOME"
export XDG_CONFIG_HOME="$SMOKE_HOME/xdg-config"
export XDG_DATA_HOME="$SMOKE_HOME/xdg-data"
export XDG_CACHE_HOME="$SMOKE_HOME/xdg-cache"
mkdir -p "$XDG_CONFIG_HOME" "$XDG_DATA_HOME" "$XDG_CACHE_HOME"

echo "[linux-smoke] L2: launching target on DISPLAY=$DISPLAY port=$PORT..."
(
  export APPIMAGE_EXTRACT_AND_RUN=1
  export MINEFOLIO_DESKTOP_NO_DIALOGS=1
  export MINEFOLIO_DESKTOP_SMOKE_MARKER_FILE="$MARKER_FILE"
  export WEBKIT_DISABLE_DMABUF_RENDERER=1
  export WEBKIT_DISABLE_COMPOSITING_MODE=1
  export LIBGL_ALWAYS_SOFTWARE=1
  export GDK_BACKEND=x11
  export NO_AT_BRIDGE=1
  export GIO_USE_VFS=local
  exec "$TARGET_BIN" \
    --local \
    --port "$PORT" \
    --data-dir "$DATA_DIR" \
    --config "$CONFIG_PATH"
) > "$OUT_DIR/desktop.log" 2>&1 &
APP_PID=$!

HEALTH_OK=0
SPA_OK=0
MARKER_OK=0
DEADLINE=$(( $(date +%s) + TIMEOUT_SEC ))

while [ "$(date +%s)" -lt "$DEADLINE" ]; do
  if ! kill -0 "$APP_PID" 2>/dev/null; then
    wait "$APP_PID" || rc=$?
    APP_PID=""
    echo "[linux-smoke] ERROR: desktop process exited prematurely (rc=${rc:-?})." >&2
    cat "$OUT_DIR/desktop.log" >&2 || true
    exit 1
  fi

  if [ "$HEALTH_OK" -eq 0 ]; then
    if curl -fsS --max-time 2 "http://127.0.0.1:$PORT/healthz" > "$OUT_DIR/healthz.txt" 2>/dev/null; then
      HEALTH_OK=1
      echo "[linux-smoke] Embedded backend /healthz PASS"
    fi
  fi

  if [ "$HEALTH_OK" -eq 1 ] && [ "$SPA_OK" -eq 0 ]; then
    if curl -fsS --max-time 2 "http://127.0.0.1:$PORT/" | grep -qiE '<html|id="app"'; then
      SPA_OK=1
      echo "[linux-smoke] Embedded frontend SPA / PASS"
    fi
  fi

  if [ -s "$MARKER_FILE" ]; then
    MARKER_LINE="$(head -n 1 "$MARKER_FILE" | tr -d '\r\n')"
    if [[ "$MARKER_LINE" == FAILED* ]]; then
      echo "[linux-smoke] ERROR: desktop reported load/startup failure: $MARKER_LINE" >&2
      cat "$OUT_DIR/desktop.log" >&2 || true
      exit 1
    fi
    if [[ "$MARKER_LINE" == OK\ http://127.0.0.1:"$PORT"/* ]]; then
      MARKER_OK=1
      echo "[linux-smoke] WebKitGTK load finished PASS: $MARKER_LINE"
    fi
  fi

  if [ "$HEALTH_OK" -eq 1 ] && [ "$SPA_OK" -eq 1 ] && [ "$MARKER_OK" -eq 1 ]; then
    break
  fi
  sleep 0.3
done

if [ "$HEALTH_OK" -ne 1 ] || [ "$SPA_OK" -ne 1 ] || [ "$MARKER_OK" -ne 1 ]; then
  echo "[linux-smoke] ERROR: timed out waiting for desktop readiness (health=$HEALTH_OK spa=$SPA_OK marker=$MARKER_OK)." >&2
  [ -f "$MARKER_FILE" ] && { echo "--- marker.txt ---" >&2; cat "$MARKER_FILE" >&2; }
  echo "--- desktop.log ---" >&2
  cat "$OUT_DIR/desktop.log" >&2 || true
  exit 1
fi

sleep 0.5
if command -v import >/dev/null 2>&1; then
  import -window root "$OUT_DIR/linux-launch.png" 2>/dev/null || true
fi

# Verify persisted runtime artifacts
if [ ! -f "$CONFIG_PATH" ] || ! grep -q '^mode=local$' "$CONFIG_PATH"; then
  echo "[linux-smoke] ERROR: desktop.ini missing or not mode=local ($CONFIG_PATH)" >&2
  exit 1
fi
cp "$CONFIG_PATH" "$OUT_DIR/desktop.ini"

for artifact in "$DATA_DIR/minefolio.db" "$XDG_CONFIG_HOME/minefolio/jwt.secret"; do
  if [ ! -s "$artifact" ]; then
    echo "[linux-smoke] ERROR: expected non-empty runtime artifact missing: $artifact" >&2
    exit 1
  fi
done
if [ ! -d "$DATA_DIR/webkit" ]; then
  echo "[linux-smoke] ERROR: expected WebKit directory missing: $DATA_DIR/webkit" >&2
  exit 1
fi
echo "[linux-smoke] Runtime artifacts PASS (desktop.ini, minefolio.db, jwt.secret, webkit/)"

# Verify GtkApplication single-instance activation over D-Bus
if [ -n "${DBUS_SESSION_BUS_ADDRESS:-}" ]; then
  if command -v timeout >/dev/null 2>&1; then
    timeout 10 env APPIMAGE_EXTRACT_AND_RUN=1 MINEFOLIO_DESKTOP_NO_DIALOGS=1 \
      "$TARGET_BIN" --config "$CONFIG_PATH" >/dev/null 2>&1
  else
    APPIMAGE_EXTRACT_AND_RUN=1 MINEFOLIO_DESKTOP_NO_DIALOGS=1 \
      "$TARGET_BIN" --config "$CONFIG_PATH" >/dev/null 2>&1
  fi
  if ! kill -0 "$APP_PID" 2>/dev/null; then
    echo "[linux-smoke] ERROR: primary desktop instance died during single-instance check" >&2
    exit 1
  fi
  echo "[linux-smoke] Single-instance activation PASS"
fi

# Verify graceful SIGTERM shutdown and embedded server cleanup
TARGET_TERM_PID="$(find_desktop_pid "$APP_PID" || true)"
if [ -z "$TARGET_TERM_PID" ]; then
  if [ "$TARGET_IS_APPIMAGE" -eq 1 ]; then
    echo "[linux-smoke] ERROR: could not locate minefolio-desktop child under AppImage pid=$APP_PID" >&2
    ps -eo pid,ppid,comm,args >&2 || true
    exit 1
  fi
  TARGET_TERM_PID="$APP_PID"
fi
echo "[linux-smoke] Sending SIGTERM to minefolio-desktop pid=$TARGET_TERM_PID (root=$APP_PID)..."
kill -TERM "$TARGET_TERM_PID"

STOP_DEADLINE=$(( $(date +%s) + 15 ))
EXITED=0
while [ "$(date +%s)" -lt "$STOP_DEADLINE" ]; do
  if ! kill -0 "$APP_PID" 2>/dev/null; then
    EXITED=1
    break
  fi
  sleep 0.2
done

if [ "$EXITED" -ne 1 ]; then
  echo "[linux-smoke] ERROR: desktop process did not exit gracefully on SIGTERM within 15s" >&2
  cat "$OUT_DIR/desktop.log" >&2 || true
  exit 1
fi

EXIT_CODE=0
wait "$APP_PID" || EXIT_CODE=$?
APP_PID=""
if [ "$EXIT_CODE" -ne 0 ]; then
  echo "[linux-smoke] ERROR: desktop exited with non-zero code $EXIT_CODE on SIGTERM" >&2
  cat "$OUT_DIR/desktop.log" >&2 || true
  exit 1
fi

if curl -fsS --max-time 1 "http://127.0.0.1:$PORT/healthz" >/dev/null 2>&1; then
  echo "[linux-smoke] ERROR: embedded server still listening after desktop exit" >&2
  exit 1
fi

echo "[linux-smoke] Graceful shutdown & port release PASS"
echo "[linux-smoke] ALL CHECKS PASSED (artifacts in $OUT_DIR)"

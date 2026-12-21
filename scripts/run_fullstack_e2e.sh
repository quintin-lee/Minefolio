#!/usr/bin/env bash
# scripts/run_fullstack_e2e.sh — 启动临时 SQLite 真实 C23 后端 + Vite 桌面端并执行 Playwright 全栈 E2E
#
# 用法: ./scripts/run_fullstack_e2e.sh [-q|--quiet|-v|--verbose] [backend-build-dir]

set -euo pipefail

QUIET="${MINEFOLIO_QUIET:-0}"

usage() {
  cat <<'EOF'
Usage: ./scripts/run_fullstack_e2e.sh [-q|--quiet|-v|--verbose] [backend-build-dir]

Options:
  -q, --quiet    Compact Playwright output (--reporter=dot)
  -v, --verbose  Default Playwright reporter (overrides MINEFOLIO_QUIET=1)
  -h, --help     Show this help
EOF
}

while [ "$#" -gt 0 ]; do
  case "$1" in
    -q|--quiet)   QUIET=1; shift ;;
    -v|--verbose) QUIET=0; shift ;;
    -h|--help)    usage; exit 0 ;;
    --)           shift; break ;;
    -*)           echo "[fullstack-e2e] ERROR: 未知参数: $1" >&2; usage >&2; exit 2 ;;
    *)            break ;;
  esac
done

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
BACKEND_DIR="$ROOT_DIR/backend"
FRONTEND_DIR="$ROOT_DIR/frontend"
RAW_BUILD_DIR="${1:-$BACKEND_DIR/build}"
if [ ! -d "$RAW_BUILD_DIR" ]; then
  echo "[fullstack-e2e] ERROR: 构建目录不存在: $RAW_BUILD_DIR" >&2
  exit 1
fi
BUILD_DIR="$(cd "$RAW_BUILD_DIR" && pwd)"

if [ ! -x "$BUILD_DIR/minefolio" ]; then
  echo "[fullstack-e2e] ERROR: 后端二进制不存在: $BUILD_DIR/minefolio" >&2
  exit 1
fi

pick_port() {
  python3 - <<'PY'
import socket
s = socket.socket()
s.bind(('127.0.0.1', 0))
print(s.getsockname()[1])
s.close()
PY
}

BACKEND_PORT="${E2E_BACKEND_PORT:-$(pick_port)}"
FRONTEND_PORT="${E2E_FRONTEND_PORT:-$(pick_port)}"
WORK_DIR="$(mktemp -d /tmp/mf-fullstack-e2e.XXXXXX)"
BACKEND_PID=""
FRONTEND_PID=""

cleanup() {
  local rc=$?
  [ -n "$FRONTEND_PID" ] && kill "$FRONTEND_PID" 2>/dev/null || true
  [ -n "$BACKEND_PID" ] && kill "$BACKEND_PID" 2>/dev/null || true
  wait "$FRONTEND_PID" 2>/dev/null || true
  wait "$BACKEND_PID" 2>/dev/null || true
  if [ "$rc" -ne 0 ] && [ -d "$WORK_DIR" ]; then
    echo "=== backend.log tail ===" >&2
    tail -n 60 "$WORK_DIR/backend.log" >&2 || true
    echo "=== frontend.log tail ===" >&2
    tail -n 40 "$WORK_DIR/frontend.log" >&2 || true
  fi
  rm -rf "$WORK_DIR"
  exit "$rc"
}
trap cleanup EXIT

[ "$QUIET" -eq 0 ] && echo "[fullstack-e2e] workdir=$WORK_DIR backend=:$BACKEND_PORT frontend=:$FRONTEND_PORT"

# 在独立工作目录运行后端，避免污染仓库 config/ 或 data/
mkdir -p "$WORK_DIR/data"
ln -s "$BACKEND_DIR/sql" "$WORK_DIR/sql"
if [ -d "$BACKEND_DIR/config" ]; then
  cp -r "$BACKEND_DIR/config" "$WORK_DIR/config"
fi
if [ -d "$BUILD_DIR/share" ]; then
  ln -s "$BUILD_DIR/share" "$WORK_DIR/share"
fi

(
  cd "$WORK_DIR"
  MINEFOLIO_DB_DRIVER=sqlite \
  MINEFOLIO_DB_DSN="$WORK_DIR/data/minefolio.db" \
  MINEFOLIO_JWT_SECRET="e2e_fullstack_jwt_secret_key_32_bytes!" \
  MINEFOLIO_API_ENCRYPTION="${MINEFOLIO_API_ENCRYPTION:-optional}" \
  MINEFOLIO_PORT="$BACKEND_PORT" \
  PORT="$BACKEND_PORT" \
  exec "$BUILD_DIR/minefolio"
) >"$WORK_DIR/backend.log" 2>&1 &
BACKEND_PID=$!

for _ in $(seq 1 60); do
  if curl -fsS "http://127.0.0.1:$BACKEND_PORT/healthz" >/dev/null 2>&1; then
    break
  fi
  sleep 0.5
done
curl -fsS "http://127.0.0.1:$BACKEND_PORT/healthz" >/dev/null || {
  echo "[fullstack-e2e] ERROR: 后端健康检查超时" >&2
  exit 1
}

(
  cd "$FRONTEND_DIR"
  VITE_API_URL="/api" \
  VITE_API_PROXY_TARGET="http://127.0.0.1:$BACKEND_PORT" \
  exec npm run dev -- --host 127.0.0.1 --port "$FRONTEND_PORT" --strictPort
) >"$WORK_DIR/frontend.log" 2>&1 &
FRONTEND_PID=$!

for _ in $(seq 1 60); do
  if curl -fsS "http://127.0.0.1:$FRONTEND_PORT/" >/dev/null 2>&1; then
    break
  fi
  sleep 0.5
done
curl -fsS "http://127.0.0.1:$FRONTEND_PORT/" >/dev/null || {
  echo "[fullstack-e2e] ERROR: 前端 Vite 服务启动超时" >&2
  exit 1
}

cd "$FRONTEND_DIR"
PW_ARGS=(--config playwright.fullstack.config.ts)
if [ "$QUIET" -eq 1 ]; then
  PW_ARGS+=(--reporter=dot)
fi
E2E_FULLSTACK_URL="http://127.0.0.1:$FRONTEND_PORT" \
  npx playwright test "${PW_ARGS[@]}"

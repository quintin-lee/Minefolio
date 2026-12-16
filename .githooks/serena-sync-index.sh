#!/usr/bin/env bash
# Non-blocking hook helper to keep Serena index & build metadata accurate
# after git pull/merge or branch checkout. Safe no-op if Serena is unused; always exits 0.

set -u

[ "${SERENA_HOOK_SKIP:-0}" = "1" ] && exit 0

EVENT="${1:-manual}"
OLD_REF="${2:-}"
NEW_REF="${3:-HEAD}"
THRESHOLD="${SERENA_REINDEX_THRESHOLD:-10}"
ZERO_SHA="0000000000000000000000000000000000000000"

ROOT_DIR="$(git rev-parse --show-toplevel 2>/dev/null)" || exit 0
cd "$ROOT_DIR" || exit 0

[ -z "$OLD_REF" ] && exit 0
[ "$OLD_REF" = "$ZERO_SHA" ] && exit 0
[ "$NEW_REF" = "$ZERO_SHA" ] && exit 0

OLD_SHA="$(git rev-parse --verify -q "$OLD_REF" 2>/dev/null)" || exit 0
NEW_SHA="$(git rev-parse --verify -q "$NEW_REF" 2>/dev/null)" || exit 0
[ "$OLD_SHA" = "$NEW_SHA" ] && exit 0

NEED_COMPILE_DB=0
NEED_FRONTEND_SYNC=0
SOURCE_COUNT=0

is_c_source() {
  case "$1" in
    *.c|*.h|*.cpp|*.hpp|*.cc|*.cxx|*.hh) return 0 ;;
    *) return 1 ;;
  esac
}

is_indexed_source() {
  case "$1" in
    *.c|*.h|*.cpp|*.hpp|*.cc|*.cxx|*.hh|*.vue|*.ts|*.tsx|*.js|*.jsx|*.mts|*.mjs|*.cts|*.cjs) return 0 ;;
    *) return 1 ;;
  esac
}

check_path() {
  local status="$1"
  local path="$2"
  [ -z "$path" ] && return 0

  case "$path" in
    backend/CMakeLists.txt|desktop/CMakeLists.txt|desktop-win/CMakeLists.txt|backend/cmake/*)
      NEED_COMPILE_DB=1
      ;;
  esac

  case "$status" in
    A*|D*|R*)
      if is_c_source "$path"; then
        NEED_COMPILE_DB=1
      fi
      ;;
  esac

  case "$path" in
    frontend/package.json|frontend/package-lock.json|frontend/tsconfig*.json|docs/openapi/*)
      NEED_FRONTEND_SYNC=1
      ;;
  esac
}

while IFS=$'\t' read -r status path1 path2; do
  [ -z "$status" ] && continue
  check_path "$status" "$path1"
  if [ -n "${path2:-}" ]; then
    check_path "$status" "$path2"
    target_path="$path2"
  else
    target_path="$path1"
  fi
  if is_indexed_source "$target_path"; then
    SOURCE_COUNT=$((SOURCE_COUNT + 1))
  fi
done < <(git diff --name-status -M "$OLD_SHA" "$NEW_SHA" 2>/dev/null)

if [ "$NEED_COMPILE_DB" -eq 1 ]; then
  printf '[serena-hook] (%s) C/C++ build config or file list changed; refresh compile_commands.json (e.g. ./backend/tests/run_isolated.sh build backend/build)\n' "$EVENT"
fi

if [ "$NEED_FRONTEND_SYNC" -eq 1 ]; then
  printf '[serena-hook] (%s) Frontend deps/TS/OpenAPI config changed; consider running npm --prefix frontend ci (and openapi:types if schema changed)\n' "$EVENT"
fi

if [ "$SOURCE_COUNT" -ge "$THRESHOLD" ] && [ -f "$ROOT_DIR/.serena/project.yml" ]; then
  SERENA_BIN="$(command -v serena 2>/dev/null || true)"
  if [ -z "$SERENA_BIN" ] && [ -x "$HOME/.local/bin/serena" ]; then
    SERENA_BIN="$HOME/.local/bin/serena"
  fi

  if [ -n "$SERENA_BIN" ]; then
    if [ "${SERENA_HOOK_DRY_RUN:-0}" = "1" ]; then
      printf '[serena-hook] dry-run: would run background '\''serena project index'\'' (%d source files changed)\n' "$SOURCE_COUNT"
    else
      LOG_DIR="$ROOT_DIR/.serena/logs"
      mkdir -p "$LOG_DIR" 2>/dev/null || true
      LOG_FILE="$LOG_DIR/hook-reindex.log"
      LOCK_FILE="$LOG_DIR/hook-reindex.lock"
      if command -v flock >/dev/null 2>&1; then
        nohup sh -c 'flock -n 9 || exit 0; exec "$1" project index "$2" >>"$3" 2>&1' _ "$SERENA_BIN" "$ROOT_DIR" "$LOG_FILE" 9>"$LOCK_FILE" </dev/null >/dev/null 2>&1 &
      else
        nohup "$SERENA_BIN" project index "$ROOT_DIR" >>"$LOG_FILE" 2>&1 </dev/null &
      fi
      printf '[serena-hook] (%s) %d source files changed; refreshing Serena index in background (log: .serena/logs/hook-reindex.log)\n' "$EVENT" "$SOURCE_COUNT"
    fi
  fi
fi

exit 0

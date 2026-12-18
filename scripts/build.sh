#!/bin/bash
# scripts/build.sh — 构建生产版本
# 用法: ./scripts/build.sh [-q|--quiet|-v|--verbose]
# 环境变量: MINEFOLIO_QUIET=1  开启紧凑输出

set -e

QUIET="${MINEFOLIO_QUIET:-0}"

usage() {
  cat <<'EOF'
Usage: ./scripts/build.sh [-q|--quiet|-v|--verbose]

Options:
  -q, --quiet    Compact output (1-line PASS per step, tail-40 + log path on FAIL)
  -v, --verbose  Full output (overrides MINEFOLIO_QUIET=1)
  -h, --help     Show this help
EOF
}

while [ "$#" -gt 0 ]; do
  case "$1" in
    -q|--quiet)   QUIET=1; shift ;;
    -v|--verbose) QUIET=0; shift ;;
    -h|--help)    usage; exit 0 ;;
    *)            printf '[build] ERROR: unknown option: %s\n' "$1" >&2; usage >&2; exit 2 ;;
  esac
done

run_step() {
  local label="$1"; shift
  local logfile="/tmp/minefolio-build-${label}.$$.log"
  local start=$SECONDS
  local rc=0
  "$@" >"$logfile" 2>&1 || rc=$?
  local dur=$((SECONDS - start))
  if [ "$rc" -eq 0 ]; then
    rm -f "$logfile"
    printf '[build] PASS (%ss): %s\n' "$dur" "$label"
    return 0
  fi
  printf '[build] FAIL (%ss, exit=%s): %s (log=%s)\n' "$dur" "$rc" "$label" "$logfile" >&2
  tail -n 40 "$logfile" >&2 || true
  return "$rc"
}

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_DIR="$(dirname "$SCRIPT_DIR")"

# Memory-isolation guard: cap build parallelism + wrap the compile in a cgroup/
# ulimit ceiling so a csilk + ASan compile peak cannot OOM the host.
MG_DIR="${PROJECT_DIR}/backend/tests"
if [ -f "${MG_DIR}/memory_guard.sh" ]; then
  source "${MG_DIR}/memory_guard.sh"
fi

# -j flag: throttle to half of nproc (overridable via MINEFOLIO_BUILD_JOBS).
BUILD_JOBS="$(capped_parallel_flag 2>/dev/null || echo -j"$(nproc)")"
# Default build ceiling; raise via MINEFOLIO_BUILD_MEM_LIMIT for ASan builds.
BUILD_MEM="${MINEFOLIO_BUILD_MEM_LIMIT:-6G}"

# Static contract check: enforce safe numeric extraction from DB results
if [ -f "${PROJECT_DIR}/scripts/check_db_contract.sh" ]; then
  if [ "$QUIET" -eq 1 ]; then
    run_step "db-contract" bash "${PROJECT_DIR}/scripts/check_db_contract.sh"
  else
    bash "${PROJECT_DIR}/scripts/check_db_contract.sh"
  fi
fi

mkdir -p "${PROJECT_DIR}/backend/build"
cd "${PROJECT_DIR}/backend/build"
if [ "$QUIET" -eq 1 ]; then
  run_step "cmake-configure" cmake .. -DCMAKE_BUILD_TYPE=Release
  if command -v run_mem_capped >/dev/null 2>&1; then
    run_step "backend-build" run_mem_capped "$BUILD_MEM" make ${BUILD_JOBS}
  else
    run_step "backend-build" make ${BUILD_JOBS}
  fi
  cd "${PROJECT_DIR}/frontend"
  run_step "frontend-build" npm run build
else
  echo "Building backend... (parallelism ${BUILD_JOBS}, memory cap ${BUILD_MEM})"
  cmake .. -DCMAKE_BUILD_TYPE=Release > /dev/null
  # Run the compile under a hard memory ceiling. On failure the child's exit
  # code propagates (set -e still catches it).
  if command -v run_mem_capped >/dev/null 2>&1; then
    run_mem_capped "$BUILD_MEM" make ${BUILD_JOBS}
  else
    make ${BUILD_JOBS}
  fi

  echo "Building frontend..."
  cd "${PROJECT_DIR}/frontend"
  npm run build
fi

echo "Build complete."
echo "  Backend: ${PROJECT_DIR}/backend/build/minefolio"
echo "  Frontend: ${PROJECT_DIR}/frontend/dist/"

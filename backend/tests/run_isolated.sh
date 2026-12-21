#!/usr/bin/env bash
# Memory-isolated build & test runner using cgroups v2 (systemd-run) + ASan RSS limits.
# Prevents runaway test/build allocations from exhausting host RAM or swap.
#
# Examples:
#   ./backend/tests/run_isolated.sh -q unit [build_dir] [ctest_args...]
#   ./backend/tests/run_isolated.sh -q integration [build_dir]
#   ./backend/tests/run_isolated.sh -q build [build_dir] [cmake_args...]
#   ./backend/tests/run_isolated.sh -- ./backend/build-asan/test_ai_tools
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BACKEND_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
source "$SCRIPT_DIR/cgroup_helper.sh"

usage() {
  cat << 'EOF'
用法: run_isolated.sh [选项] <模式|命令>

模式:
  unit [build_dir] [ctest_args...]         在 cgroups v2 + ASan 上限下运行 CTest 单元测试 (默认 build-asan 若存在，否则 build)
  integration [build_dir]                  顺序运行 canonical fast 集成套件 + 慢速 test_ai_loop_hardening.sh
                                           (单进程 MemoryMax=2G, MemorySwapMax=0)
  build [build_dir] [cmake_args...]        限制并行度与内存峰值运行 cmake --build
  -- <command...>                          使用隔离参数运行任意命令

选项:
  -m, --mem <limit>        覆盖 cgroups MemoryMax (例如 2G / 4G / 6G)
  -j, --jobs <N>           覆盖构建/CTest 并行度 (默认 4，避免 32 核并发拉爆内存)
  --rss <MB>               覆盖 ASAN hard_rss_limit_mb (默认 2048)
  -q, --quiet              紧凑输出模式 (PASS 仅输出摘要，FAIL 输出关键错误与日志路径)
  -v, --verbose            完整输出模式 (覆盖 MINEFOLIO_QUIET=1)
  -h, --help               显示帮助

环境变量:
  SINGLE_SUITE_TIMEOUT_SECS  integration 模式下单个测试脚本超时秒数 (默认 180)
  MINEFOLIO_QUIET=1          启用紧凑输出模式（默认 0，完整输出）
EOF
}

MEM_OVERRIDE=""
JOBS_OVERRIDE=""
QUIET="${MINEFOLIO_QUIET:-0}"
while [ $# -gt 0 ]; do
  case "$1" in
    -m|--mem)
      MEM_OVERRIDE="$2"; shift 2 ;;
    -j|--jobs)
      JOBS_OVERRIDE="$2"; shift 2 ;;
    --rss)
      export MINEFOLIO_ASAN_RSS_LIMIT_MB="$2"
      unset ASAN_OPTIONS
      mf_setup_sanitizer_env
      shift 2 ;;
    -q|--quiet)
      QUIET=1; shift ;;
    -v|--verbose)
      QUIET=0; shift ;;
    -h|--help)
      usage; exit 0 ;;
    --)
      shift
      break ;;
    *)
      break ;;
  esac
done

if [ $# -eq 0 ]; then
  usage
  exit 1
fi

default_build_dir() {
  if [ -d "$BACKEND_DIR/build-asan" ]; then
    echo "$BACKEND_DIR/build-asan"
  else
    echo "$BACKEND_DIR/build"
  fi
}

default_jobs() {
  local cpus
  cpus="$(nproc 2>/dev/null || echo 4)"
  if [ "$cpus" -gt 4 ]; then
    echo 4
  else
    echo "$cpus"
  fi
}

MODE="$1"
case "$MODE" in
  unit)
    if [ $# -ge 2 ]; then
      BUILD_DIR="$2"
      shift 2
    else
      BUILD_DIR="$(default_build_dir)"
      shift
    fi
    JOBS="${JOBS_OVERRIDE:-${MINEFOLIO_TEST_JOBS:-$(default_jobs)}}"
    export MINEFOLIO_TEST_MEM_MAX="${MEM_OVERRIDE:-${MINEFOLIO_TEST_SCOPE_MEM:-4G}}"
    export MINEFOLIO_TEST_SWAP_MAX="${MINEFOLIO_TEST_SWAP_MAX:-0}"
    if [ "$QUIET" -eq 1 ]; then
      log="$(mktemp /tmp/minefolio-unit.XXXXXX.log)"
      start=$SECONDS
      if mf_run_isolated ctest --test-dir "$BUILD_DIR" --output-on-failure -j "$JOBS" "$@" >"$log" 2>&1; then
        printf '[unit] PASS (%ss) dir=%s\n' "$((SECONDS - start))" "$BUILD_DIR"
        grep -E '(tests passed|Total Test time|No tests were found)' "$log" || true
        rm -f "$log"
      else
        rc=$?
        printf '[unit] FAIL (%ss, exit=%s) dir=%s log=%s\n' "$((SECONDS - start))" "$rc" "$BUILD_DIR" "$log" >&2
        grep -E '(\*\*\*Failed|\*\*\*Timeout|\*\*\*Exception|The following tests FAILED:|^[[:space:]]+[0-9]+ - )' "$log" >&2 || true
        tail -n 50 "$log" >&2
        exit "$rc"
      fi
    else
      echo "== [Isolated CTest] dir=$BUILD_DIR mem=$MINEFOLIO_TEST_MEM_MAX swap=$MINEFOLIO_TEST_SWAP_MAX jobs=$JOBS rss=${MINEFOLIO_ASAN_RSS_LIMIT_MB:-2048}MB =="
      mf_run_isolated ctest --test-dir "$BUILD_DIR" --output-on-failure -j "$JOBS" "$@"
    fi
    ;;

  build)
    if [ $# -ge 2 ]; then
      BUILD_DIR="$2"
      shift 2
    else
      BUILD_DIR="$(default_build_dir)"
      shift
    fi
    JOBS="${JOBS_OVERRIDE:-${MINEFOLIO_BUILD_JOBS:-$(default_jobs)}}"
    export MINEFOLIO_TEST_MEM_MAX="${MEM_OVERRIDE:-${MINEFOLIO_BUILD_MEM:-6G}}"
    export MINEFOLIO_TEST_SWAP_MAX="${MINEFOLIO_TEST_SWAP_MAX:-0}"
    if [ "$QUIET" -eq 1 ]; then
      log="$(mktemp /tmp/minefolio-build.XXXXXX.log)"
      start=$SECONDS
      if mf_run_isolated cmake --build "$BUILD_DIR" --parallel "$JOBS" "$@" >"$log" 2>&1; then
        warns="$(grep -cE ':[0-9]+:[0-9]+: warning:' "$log" || true)"
        printf '[build] PASS (%ss, warnings=%s) dir=%s\n' "$((SECONDS - start))" "$warns" "$BUILD_DIR"
        if [ "$warns" -gt 0 ]; then
          grep -E ':[0-9]+:[0-9]+: warning:' "$log" | head -n 10
        fi
        rm -f "$log"
      else
        rc=$?
        printf '[build] FAIL (%ss, exit=%s) dir=%s log=%s\n' "$((SECONDS - start))" "$rc" "$BUILD_DIR" "$log" >&2
        errs="$(grep -E ':[0-9]+:[0-9]+: (fatal )?error:|undefined reference|ld returned|FAILED:|g?make(\[[0-9]+\])?: \*\*\*' "$log" | head -n 30 || true)"
        if [ -n "$errs" ]; then
          printf '%s\n' "$errs" >&2
        else
          tail -n 40 "$log" >&2
        fi
        exit "$rc"
      fi
    else
      echo "== [Isolated Build] dir=$BUILD_DIR mem=$MINEFOLIO_TEST_MEM_MAX swap=$MINEFOLIO_TEST_SWAP_MAX jobs=$JOBS =="
      mf_run_isolated cmake --build "$BUILD_DIR" --parallel "$JOBS" "$@"
    fi
    ;;

  integration)
    BUILD_DIR="${2:-$(default_build_dir)}"
    BUILD_DIR="$(cd "$BUILD_DIR" && pwd)"
    export MINEFOLIO_BUILD_DIR="$BUILD_DIR"
    export MINEFOLIO_TEST_MEM_MAX="${MEM_OVERRIDE:-${MINEFOLIO_TEST_MEM_MAX:-2G}}"
    export MINEFOLIO_TEST_SWAP_MAX="${MINEFOLIO_TEST_SWAP_MAX:-0}"
    SINGLE_SUITE_TIMEOUT_SECS="${SINGLE_SUITE_TIMEOUT_SECS:-180}"
    case "$SINGLE_SUITE_TIMEOUT_SECS" in
      ''|*[!0-9]*) echo "[integration] invalid SINGLE_SUITE_TIMEOUT_SECS; using 180" >&2; SINGLE_SUITE_TIMEOUT_SECS=180 ;;
    esac
    [ "$SINGLE_SUITE_TIMEOUT_SECS" -gt 0 ] || SINGLE_SUITE_TIMEOUT_SECS=180
    # Single source of truth: scripts/test.sh owns the canonical fast list
    # (CI consumes it too). Keep the deliberately slow suite explicit here to
    # mirror .github/workflows/ci.yml; do not reintroduce a hardcoded copy.
    TEST_SH="$BACKEND_DIR/../scripts/test.sh"
    mapfile -t SUITES < <(cd "$BACKEND_DIR/.." && ./scripts/test.sh list fast | sed -E 's/^[[:space:]]*[0-9]+[[:space:]]+//')
    if [ "${#SUITES[@]}" -eq 0 ]; then
      echo "[integration] ERROR: canonical fast suite list is empty ($TEST_SH)" >&2
      exit 2
    fi
    SUITES+=(test_ai_loop_hardening.sh)
    if [ "$QUIET" -eq 1 ]; then
      printf '[integration] build=%s suites=%d mem=%s timeout=%ss (quiet)\n' "$BUILD_DIR" "${#SUITES[@]}" "$MINEFOLIO_TEST_MEM_MAX" "$SINGLE_SUITE_TIMEOUT_SECS"
    else
      echo "== [Isolated Integration] build=$BUILD_DIR mem=$MINEFOLIO_TEST_MEM_MAX swap=$MINEFOLIO_TEST_SWAP_MAX rss=${MINEFOLIO_ASAN_RSS_LIMIT_MB:-2048}MB timeout=${SINGLE_SUITE_TIMEOUT_SECS}s =="
    fi
    FAILURES=0
    FAILED_SUITES=()
    for s in "${SUITES[@]}"; do
      if [ "$QUIET" -eq 1 ]; then
        slog="$(mktemp "/tmp/minefolio-int-${s%.sh}.XXXXXX.log")"
        s_start=$SECONDS
        if mf_run_isolated timeout -k 10s "$SINGLE_SUITE_TIMEOUT_SECS" bash "$SCRIPT_DIR/$s" >"$slog" 2>&1; then
          rm -f "$slog"
          printf '[integration] PASS %s (%ss)\n' "$s" "$((SECONDS - s_start))"
        else
          rc=$?
          if [ "$rc" -eq 124 ] || [ "$rc" -eq 137 ]; then
            printf '[integration] TIMEOUT %s (rc=%s, %ss) log=%s\n' "$s" "$rc" "$((SECONDS - s_start))" "$slog" >&2
          else
            printf '[integration] FAIL %s (rc=%s, %ss) log=%s\n' "$s" "$rc" "$((SECONDS - s_start))" "$slog" >&2
          fi
          tail -n 30 "$slog" | sed 's/^/  /' >&2
          FAILED_SUITES+=("$s")
          FAILURES=$((FAILURES + 1))
        fi
      else
        echo ">>> Running $s (isolated MemoryMax=$MINEFOLIO_TEST_MEM_MAX, MemorySwapMax=$MINEFOLIO_TEST_SWAP_MAX, timeout=${SINGLE_SUITE_TIMEOUT_SECS}s)..."
        if mf_run_isolated timeout -k 10s "$SINGLE_SUITE_TIMEOUT_SECS" bash "$SCRIPT_DIR/$s"; then
          echo "<<< PASS $s"
        else
          rc=$?
          if [ "$rc" -eq 124 ] || [ "$rc" -eq 137 ]; then
            echo "<<< TIMEOUT $s (rc=$rc, limit=${SINGLE_SUITE_TIMEOUT_SECS}s)" >&2
          else
            echo "<<< FAIL $s (rc=$rc)" >&2
          fi
          FAILED_SUITES+=("$s")
          FAILURES=$((FAILURES + 1))
        fi
      fi
    done
    printf '\n[integration] %d suites, %d failed\n' "${#SUITES[@]}" "$FAILURES"
    if [ "$FAILURES" -gt 0 ]; then
      printf '[integration] failed suites: %s\n' "${FAILED_SUITES[*]}" >&2
      exit 1
    fi
    ;;

  *)
    export MINEFOLIO_TEST_MEM_MAX="${MEM_OVERRIDE:-${MINEFOLIO_TEST_MEM_MAX:-2G}}"
    export MINEFOLIO_TEST_SWAP_MAX="${MINEFOLIO_TEST_SWAP_MAX:-0}"
    if [ "$QUIET" -eq 1 ]; then
      log="$(mktemp /tmp/minefolio-cmd.XXXXXX.log)"
      start=$SECONDS
      if mf_run_isolated "$@" >"$log" 2>&1; then
        rm -f "$log"
        printf '[isolated] PASS (%ss): %s\n' "$((SECONDS - start))" "$*"
      else
        rc=$?
        printf '[isolated] FAIL (%ss, exit=%s) log=%s: %s\n' "$((SECONDS - start))" "$rc" "$log" "$*" >&2
        tail -n 40 "$log" >&2
        exit "$rc"
      fi
    else
      mf_run_isolated "$@"
    fi
    ;;
esac

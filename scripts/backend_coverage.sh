#!/usr/bin/env bash
# scripts/backend_coverage.sh — backend unit coverage gate (local mirror of the
# CI `backend-coverage` job in .github/workflows/ci.yml).
#
# Why: frontend and gateway both have a local coverage gate reachable from
# `verify.sh --all`, but the backend only ran CTest — so the 40/50/29 overall
# gate, the stricter 75/90/60 financial/ledger core gate, and the diff-coverage
# gate could only be discovered in CI. This script closes that gap.
#
# Usage:
#   ./scripts/backend_coverage.sh [-q|--quiet] [build-dir]
#
# Env:
#   MINEFOLIO_COVERAGE_BUILD_DIR  coverage build dir (default: backend/build-cov)
#   MINEFOLIO_GCOVR               gcovr executable (default: gcovr)
#   MINEFOLIO_GCOV                gcov executable (default: auto-detected to match
#                                 the compiler that produced the .gcda files)
#   MINEFOLIO_SKIP_DIFF_COVER=1   skip the diff-coverage gate (report-only run)
#   MINEFOLIO_QUIET=1             compact output (passes -q to run_isolated.sh;
#                                 writes full gcovr tables to backend/coverage/*.txt)
#
# Thresholds mirror CI. Raise them together with new tests; never lower them to
# make a red build green (see AGENTS.md coverage gates).

set -uo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
BACKEND_DIR="$ROOT_DIR/backend"
RUNNER="$ROOT_DIR/backend/tests/run_isolated.sh"

QUIET="${MINEFOLIO_QUIET:-0}"

usage() {
  cat <<'EOF'
Usage: ./scripts/backend_coverage.sh [-q|--quiet|-v|--verbose] [build-dir]

Options:
  -q, --quiet    Compact output (passes -q to run_isolated.sh, writes full
                 gcovr tables to backend/coverage/*.txt, prints summaries only)
  -v, --verbose  Full output (overrides MINEFOLIO_QUIET=1)
  -h, --help     Show this help
EOF
}

while [ "$#" -gt 0 ]; do
  case "$1" in
    -q|--quiet)   QUIET=1; shift ;;
    -v|--verbose) QUIET=0; shift ;;
    -h|--help)    usage; exit 0 ;;
    --)           shift; break ;;
    -*)           printf '[backend-cov] ERROR: unknown option: %s\n' "$1" >&2; usage >&2; exit 2 ;;
    *)            break ;;
  esac
done

RUNNER_ARGS=()
if [ "$QUIET" -eq 1 ]; then
  RUNNER_ARGS=(-q)
fi

BUILD_DIR="${1:-${MINEFOLIO_COVERAGE_BUILD_DIR:-$BACKEND_DIR/build-cov}}"
GCOVR_BIN="${MINEFOLIO_GCOVR:-gcovr}"

# CI pins gcov to the compiler major version (gcov-14 for gcc-14): an older
# default gcov rejects the .gcda format and exits 3. Locally the compiler may be
# anything, so derive the matching gcov from the build's CMake compiler.
detect_gcov() {
  local cc="" major=""
  if [ -f "$BUILD_DIR/CMakeCache.txt" ]; then
    cc="$(sed -n 's/^CMAKE_C_COMPILER:[^=]*=//p' "$BUILD_DIR/CMakeCache.txt" | head -n1)"
  fi
  [ -n "$cc" ] || cc="gcc"
  major="$(basename "$cc" | grep -oE '[0-9]+$' || true)"
  if [ -n "$major" ] && command -v "gcov-$major" >/dev/null 2>&1; then
    echo "gcov-$major"
  else
    echo "gcov"
  fi
}

GCOV_BIN="${MINEFOLIO_GCOV:-$(detect_gcov)}"

fail() { printf '[backend-cov] FAIL: %s\n' "$*" >&2; exit 1; }

command -v "$GCOVR_BIN" >/dev/null 2>&1 || \
  fail "$GCOVR_BIN not found (pip install gcovr, or set MINEFOLIO_GCOVR)"

[ "$QUIET" -eq 0 ] && printf '[backend-cov] build=%s gcovr=%s gcov=%s\n' "$BUILD_DIR" "$GCOVR_BIN" "$GCOV_BIN"

# ---- configure + build (coverage instrumentation) --------------------------
# Out-of-source, Unix Makefiles (never Ninja / in-source — see AGENTS.md).
if [ ! -f "$BUILD_DIR/CMakeCache.txt" ]; then
  printf '[backend-cov] configuring %s\n' "$BUILD_DIR"
  if [ "$QUIET" -eq 1 ]; then
    cmake_log="/tmp/minefolio-cov-cmake.$$.log"
    if cmake -S "$BACKEND_DIR" -B "$BUILD_DIR" -G "Unix Makefiles" \
      -DCMAKE_BUILD_TYPE=Debug -DMINEFOLIO_COVERAGE=ON >"$cmake_log" 2>&1; then
      rm -f "$cmake_log"
    else
      tail -n 30 "$cmake_log" >&2 || true
      fail "cmake configure (log=$cmake_log)"
    fi
  else
    cmake -S "$BACKEND_DIR" -B "$BUILD_DIR" -G "Unix Makefiles" \
      -DCMAKE_BUILD_TYPE=Debug -DMINEFOLIO_COVERAGE=ON || fail "cmake configure"
  fi
fi

"$RUNNER" "${RUNNER_ARGS[@]}" build "$BUILD_DIR" || fail "isolated build"

# ---- clean-run guarantee --------------------------------------------------
# Leftover .gcda from an earlier build would inflate the report and let a stale
# snapshot satisfy the gate.
find "$BUILD_DIR" -name '*.gcda' -delete 2>/dev/null || true
rm -rf "$BACKEND_DIR/coverage.xml" "$BACKEND_DIR/coverage"

"$RUNNER" "${RUNNER_ARGS[@]}" unit "$BUILD_DIR" || fail "isolated CTest"

# ---- gates ----------------------------------------------------------------
BUILD_DIR_ABS="$(cd "$BUILD_DIR" && pwd)"
cd "$BACKEND_DIR" || fail "cannot cd to $BACKEND_DIR"
mkdir -p coverage

run_gcovr() {
  "$GCOVR_BIN" -r . --gcov-executable "$GCOV_BIN" \
    --gcov-ignore-parse-errors negative_hits.warn_once_per_file "$@" "$BUILD_DIR_ABS"
}

OVERALL_TXT_ARGS=(--txt --txt-summary)
CORE_TXT_ARGS=(--txt --txt-summary)
if [ "$QUIET" -eq 1 ]; then
  OVERALL_TXT_ARGS=(--txt coverage/summary.txt --txt-summary)
  CORE_TXT_ARGS=(--txt coverage/core-summary.txt --txt-summary)
fi

[ "$QUIET" -eq 0 ] && printf '[backend-cov] overall gate: lines>=40 functions>=50 branches>=29\n'
run_gcovr -f 'src/.*' -e 'tests/.*' \
  "${OVERALL_TXT_ARGS[@]}" --xml coverage.xml --html-details coverage/index.html \
  --fail-under-line 40 --fail-under-function 50 --fail-under-branch 29 \
  || fail "overall coverage below gate (lines 40 / functions 50 / branches 29)"

[ "$QUIET" -eq 0 ] && printf '[backend-cov] core gate: lines>=75 functions>=90 branches>=60\n'
run_gcovr -f 'src/core/financial/.*' -f 'src/core/ledger/.*' -e 'tests/.*' \
  "${CORE_TXT_ARGS[@]}" \
  --fail-under-line 75 --fail-under-function 90 --fail-under-branch 60 \
  || fail "financial/ledger core coverage below gate (lines 75 / functions 90 / branches 60)"

# Provenance: the diff-coverage gate rejects reports without matching metadata.
"$SCRIPT_DIR/coverage_run_meta.sh" "${RUNNER_ARGS[@]}" write coverage backend || fail "coverage provenance stamp"

if [ "${MINEFOLIO_SKIP_DIFF_COVER:-0}" = "1" ]; then
  [ "$QUIET" -eq 0 ] && printf '[backend-cov] MINEFOLIO_SKIP_DIFF_COVER=1 — diff-coverage gate skipped\n'
  exit 0
fi

"$SCRIPT_DIR/diff_coverage_gate.sh" "${RUNNER_ARGS[@]}" backend/coverage.xml \
  || fail "diff coverage below threshold"

printf '[backend-cov] PASS\n'

#!/usr/bin/env bash
# scripts/benchmark.sh — 可复现的微基准运行器
#
# 构建 backend/benchmarks 下的纯计算基准，采集机器/编译器信息，
# 生成 docs/benchmarks/BENCHMARK_REPORT.md（Markdown 表格）。
# 这些基准只覆盖定点数与账本纯数学运算，**不代表端到端 HTTP QPS**。
#
# 用法:
#   ./scripts/benchmark.sh                 # 默认每轮 200000 次
#   MINEFOLIO_BENCH_ITERS=1000000 ./scripts/benchmark.sh

set -uo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
BACKEND_DIR="$REPO_DIR/backend"
BUILD_DIR="${MINEFOLIO_BENCH_BUILD_DIR:-$BACKEND_DIR/build-bench}"
REPORT_DIR="$REPO_DIR/docs/benchmarks"
REPORT_FILE="$REPORT_DIR/BENCHMARK_REPORT.md"
ITERS="${MINEFOLIO_BENCH_ITERS:-200000}"

if ! command -v cmake >/dev/null 2>&1; then
  echo "cmake not found" >&2
  exit 3
fi

echo "[1/3] configuring micro-benchmark build at $BUILD_DIR"
EXTRA_CMAKE_ARGS=()
if [ -n "${MINEFOLIO_CMAKE_FC_ARGS:-}" ]; then
  read -r -a EXTRA_CMAKE_ARGS <<< "$MINEFOLIO_CMAKE_FC_ARGS"
fi
cmake -S "$BACKEND_DIR" -B "$BUILD_DIR" -G "Unix Makefiles" \
  -DCMAKE_BUILD_TYPE=Release -DMINEFOLIO_BUILD_BENCHMARKS=ON "${EXTRA_CMAKE_ARGS[@]}" >/dev/null || exit 3

if [ -n "${MINEFOLIO_FC_CACHE_DIR:-}" ] && [ "${MINEFOLIO_FC_CACHE_HIT:-false}" != "true" ] && [ -d "$BUILD_DIR/_deps" ]; then
  mkdir -p "$MINEFOLIO_FC_CACHE_DIR"
  for d in "$BUILD_DIR"/_deps/*-src; do
    [ -d "$d" ] || continue
    base="$(basename "$d")"
    if [ ! -d "$MINEFOLIO_FC_CACHE_DIR/$base" ]; then
      cp -a "$d" "$MINEFOLIO_FC_CACHE_DIR/$base"
      rm -rf "$MINEFOLIO_FC_CACHE_DIR/$base/.git"
    fi
  done
fi

echo "[2/3] building benchmarks"
cmake --build "$BUILD_DIR" --target bench_decimal bench_ledger_math --parallel "${JOBS:-2}" >/dev/null || exit 3

echo "[3/3] running benchmarks and writing $REPORT_FILE"
mkdir -p "$REPORT_DIR"

{
  echo "# Minefolio 微基准报告"
  echo
  echo "> 本报告由 \`scripts/benchmark.sh\` 自动生成。微基准只测量纯计算路径，**不能**用于推断端到端 HTTP 吞吐或常驻内存。"
  echo
  echo "## 运行环境"
  echo
  echo "- 日期（UTC）：$(date -u '+%Y-%m-%d %H:%M:%S')"
  echo "- 内核：$(uname -srmo)"
  echo "- CPU：$(grep -m1 'model name' /proc/cpuinfo 2>/dev/null | cut -d: -f2 | sed 's/^ *//' || echo 'unknown')"
  echo "- 编译器：$(cc --version 2>/dev/null | head -1 || echo 'unknown')"
  echo "- 迭代次数/轮：$ITERS（每基准 3 轮取中位数）"
  echo
  echo "## 结果"
  echo
  echo '```text'
  MINEFOLIO_BENCH_ITERS="$ITERS" "$BUILD_DIR/bench_decimal"
  MINEFOLIO_BENCH_ITERS="$ITERS" "$BUILD_DIR/bench_ledger_math"
  echo '```'
  echo
  echo "## 复现"
  echo
  echo '```bash'
  echo "./scripts/benchmark.sh"
  echo "# 或指定迭代次数：MINEFOLIO_BENCH_ITERS=1000000 ./scripts/benchmark.sh"
  echo '```'
} > "$REPORT_FILE" || exit 3

echo "done: $REPORT_FILE"
cat "$REPORT_FILE"

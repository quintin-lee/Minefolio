#!/usr/bin/env bash
# scripts/diff_coverage_gate.sh — 变更行覆盖率门禁（diff coverage）
#
# 对本次改动涉及的「被测量源码行」要求覆盖率 >= 阈值（默认 80%），防止整体
# 覆盖率稀释新增代码的测试缺口。基于 diff-cover（支持 Cobertura XML 与 lcov）：
#   - 后端: gcovr Cobertura XML（backend/coverage.xml，sourcefilename 相对 backend/）
#   - 前端: vitest v8 lcov（frontend/coverage/lcov.info，SF 路径相对 frontend/）
#
# 用法:
#   ./scripts/diff_coverage_gate.sh <coverage-report> [threshold]
# 示例:
#   ./scripts/diff_coverage_gate.sh backend/coverage.xml
#   ./scripts/diff_coverage_gate.sh frontend/coverage/lcov.info 80
#
# 行为:
#   - 报告文件不存在 → exit 2（CI 接线错误，必须修复）；
#   - 无 diff 基线可解析（浅克隆/首次推送）→ 警告并跳过（exit 0）；
#   - diff 中无被测量源码变更 → 跳过（exit 0）；
#   - diff-cover 安装失败 → 警告并跳过（exit 0），保证门禁永不因工具链问题误报；
#   - 变更行覆盖率低于阈值 → exit 1 阻塞流水线。
#
# 环境变量:
#   MINEFOLIO_DIFF_COV_MIN      默认阈值（80）
#
# 路径对齐: 报告中的 sourcefilename 相对第一级目录（backend/ 或 frontend/）。
# 用 `git diff --relative=<prefix>` 使 diff 文件路径与报告同根（如 src/...），
# diff-cover 即可直接匹配，无需额外归一化。

set -uo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

usage() {
  echo "用法: $0 <coverage-report> [threshold]"
  echo "  coverage-report: 相对仓库根目录的 Cobertura XML 或 lcov 报告路径"
  exit 2
}

[ $# -ge 1 ] || usage
REPORT="$1"
THRESHOLD="${2:-${MINEFOLIO_DIFF_COV_MIN:-80}}"

[ -f "$REPO_ROOT/$REPORT" ] || { echo "[diff-cov] ERROR: 报告不存在: $REPORT" >&2; exit 2; }

# 约定：报告路径的第一级目录即路径前缀（backend/...、frontend/...）。
PREFIX="${REPORT%%/*}"
cd "$REPO_ROOT" || exit 2

# --- 解析 diff 基线 ---------------------------------------------------------
# PR 事件：对比目标分支（完整 PR diff）；push 事件：对比上一个提交。
resolve_base() {
  if [ "${GITHUB_EVENT_NAME:-}" = "pull_request" ] && [ -n "${GITHUB_BASE_REF:-}" ]; then
    git fetch --depth=1 origin "$GITHUB_BASE_REF" || return 1
    echo "FETCH_HEAD"
    return 0
  fi
  if git rev-parse --verify -q HEAD~1 >/dev/null 2>&1; then
    echo "HEAD~1"
    return 0
  fi
  # 浅克隆：加深一层后重试
  if git fetch --deepen=1 origin "$GITHUB_REF" 2>/dev/null && \
    git rev-parse --verify -q HEAD~1 >/dev/null 2>&1; then
    echo "HEAD~1"
    return 0
  fi
  return 1
}

BASE="$(resolve_base)" || {
  echo "[diff-cov] WARN: 无法解析 diff 基线（浅克隆/首次推送），跳过门禁"
  exit 0
}

# --- 准备对齐路径的 diff 文件 ---------------------------------------------
DIFF_FILE="$(mktemp)"
trap 'rm -f "$DIFF_FILE"' EXIT
git diff --relative="$PREFIX" --unified=0 "$BASE" -- "$PREFIX/" > "$DIFF_FILE"

# 只统计被覆盖率报告测量的源码文件；无源码变更则跳过门禁。
if ! grep -Eq '^\+\+\+ b/.*\.(c|h|ts|vue)$' "$DIFF_FILE"; then
  echo "[diff-cov] diff 中无被测量的源码变更（$PREFIX/），跳过门禁"
  exit 0
fi

# --- 安装并运行 diff-cover --------------------------------------------------
# CI 中 diff-cover 由 workflow 预先安装（pip install diff-cover）；
# 本地/兜底安装失败不阻塞（门禁降级为 skip），仅门禁判定本身失败才 exit 1。
if ! command -v diff-cover >/dev/null 2>&1; then
  echo "[diff-cov] diff-cover 未安装，尝试本地安装 ..."
  if python3 -m pip install --quiet --user --break-system-packages diff-cover 2>/dev/null; then
    :
  elif ! command -v diff-cover >/dev/null 2>&1; then
    echo "[diff-cov] WARN: diff-cover 不可用，跳过门禁"
    exit 0
  fi
fi

# 报告路径相对 $PREFIX 目录（gcovr -r backend / vitest reportsDirectory），
# 故 diff-cover 需在 $PREFIX 下运行；diff 文件用绝对路径传入。
REL_REPORT="${REPORT#"$PREFIX"/}"
cd "$PREFIX" || exit 2
echo "[diff-cov] 报告: $REPORT | 基线: $BASE | 前缀: $PREFIX | 阈值: ${THRESHOLD}%"
if diff-cover "$REL_REPORT" \
    --diff-file "$DIFF_FILE" \
    --fail-under "$THRESHOLD"; then
  echo "[diff-cov] PASS"
  exit 0
fi

echo "[diff-cov] FAIL: 变更行覆盖率低于 ${THRESHOLD}%"
exit 1

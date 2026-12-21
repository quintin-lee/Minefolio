#!/usr/bin/env bash
# scripts/diff_coverage_gate.sh — 变更行覆盖率门禁（diff coverage）
#
# 对本次改动涉及的「被测量源码行」要求覆盖率 >= 阈值（默认 80%），防止整体
# 覆盖率稀释新增代码的测试缺口。基于 diff-cover（支持 Cobertura XML 与 lcov）：
#   - 后端: gcovr Cobertura XML（backend/coverage.xml，sourcefilename 相对 backend/）
#   - 前端: vitest v8 lcov（frontend/coverage/lcov.info，SF 路径相对 frontend/）
#   - 网关: Node 内置覆盖率 lcov（gateway/coverage/lcov.info，SF 路径相对 gateway/）
#
# 用法:
#   ./scripts/diff_coverage_gate.sh <coverage-report> [threshold]
# 示例:
#   ./scripts/diff_coverage_gate.sh backend/coverage.xml
#   ./scripts/diff_coverage_gate.sh frontend/coverage/lcov.info 80
#
# 行为:
#   - 报告文件不存在 → exit 2（CI 接线错误，必须修复）；
#   - 报告缺少 <prefix>/coverage/coverage-run.json，或其 SHA / 源码指纹与当前
#     检出不一致 → exit 1（拒绝旧快照、单 spec 运行或事后改源码的脏报告）；
#   - 无 diff 基线可解析（浅克隆/首次推送）→ 警告并跳过（exit 0）；
#   - diff 中无被测量源码变更 → 跳过（exit 0）；
#   - diff-cover 安装失败 → 警告并跳过（exit 0），保证门禁永不因工具链问题误报；
#   - 变更行覆盖率低于阈值 → exit 1 阻塞流水线。
# 所有警告/跳过原因同时写入 $GITHUB_STEP_SUMMARY，避免门禁被无声绕过。
#
# 环境变量:
#   MINEFOLIO_DIFF_COV_MIN           默认阈值（80）
#   MINEFOLIO_DIFF_COV_ALLOW_STALE=1 仅警告陈旧报告（本地逃生口）
#
# 路径对齐: 报告中的 sourcefilename 相对第一级目录（backend/ 或 frontend/）。
# 用 `git diff --relative=<prefix>` 使 diff 文件路径与报告同根（如 src/...），
# diff-cover 即可直接匹配，无需额外归一化。

set -uo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

QUIET="${MINEFOLIO_QUIET:-0}"

# Surface every skip/failure reason in the CI step summary as well as the log.
note_info() {
  [ "$QUIET" -eq 0 ] && printf '%s\n' "$*"
  if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
    printf '%s\n' "$*" >> "$GITHUB_STEP_SUMMARY"
  fi
}

note_err() {
  printf '%s\n' "$*" >&2
  if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
    printf '%s\n' "$*" >> "$GITHUB_STEP_SUMMARY"
  fi
}

record_diff_output() {
  [ -n "${GITHUB_STEP_SUMMARY:-}" ] || return 0
  printf '\n```text\n' >> "$GITHUB_STEP_SUMMARY"
  cat "$DIFF_OUT" >> "$GITHUB_STEP_SUMMARY"
  printf '```\n' >> "$GITHUB_STEP_SUMMARY"
}

usage() {
  local rc="${1:-2}"
  cat <<'EOF'
用法: diff_coverage_gate.sh [-q|--quiet|-v|--verbose] <coverage-report> [threshold]
  coverage-report  相对仓库根目录的 Cobertura XML 或 lcov 报告路径
  -q, --quiet      静默通过（仅失败时输出到 stderr；支持 MINEFOLIO_QUIET=1）
  -v, --verbose    完整输出（覆盖 MINEFOLIO_QUIET=1）
EOF
  exit "$rc"
}

while [ "$#" -gt 0 ]; do
  case "$1" in
    -q|--quiet)   QUIET=1; shift ;;
    -v|--verbose) QUIET=0; shift ;;
    -h|--help)    usage 0 ;;
    --)           shift; break ;;
    -*)           echo "[diff-cov] ERROR: unknown option: $1" >&2; usage 2 ;;
    *)            break ;;
  esac
done

[ $# -ge 1 ] || usage 2
REPORT="$1"
THRESHOLD="${2:-${MINEFOLIO_DIFF_COV_MIN:-80}}"

[ -f "$REPO_ROOT/$REPORT" ] || { echo "[diff-cov] ERROR: 报告不存在: $REPORT" >&2; exit 2; }

# 约定：报告路径的第一级目录即路径前缀（backend/...、frontend/...）。
PREFIX="${REPORT%%/*}"
cd "$REPO_ROOT" || exit 2

# --- 报告新鲜度：拒绝旧快照 / 单 spec 运行留下的脏报告 ---------------------
# 元数据优先与报告同目录（如 frontend/coverage-desktop/），否则回退旧约定 <prefix>/coverage/。
META_DIR="$(dirname "$REPORT")"
if [ -f "$REPO_ROOT/$META_DIR/coverage-run.json" ]; then
  META_FILE="$META_DIR/coverage-run.json"
else
  META_FILE="$PREFIX/coverage/coverage-run.json"
fi
META_ARGS=()
[ "$QUIET" -eq 1 ] && META_ARGS=(-q)
if ! "$SCRIPT_DIR/coverage_run_meta.sh" "${META_ARGS[@]}" check "$META_FILE"; then
  note_err "[diff-cov] FAIL: 覆盖率报告不是当前 commit 生成的，拒绝作为门禁依据"
  exit 1
fi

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
  note_info "[diff-cov] WARN: 无法解析 diff 基线（浅克隆/首次推送），跳过门禁"
  exit 0
}

# --- 准备对齐路径的 diff 文件 ---------------------------------------------
DIFF_FILE="$(mktemp)"
DIFF_OUT="$(mktemp)"
trap 'rm -f "$DIFF_FILE" "$DIFF_OUT"' EXIT
git diff --relative="$PREFIX" --unified=0 "$BASE" -- "$PREFIX/" > "$DIFF_FILE"

# 只统计被覆盖率报告测量的源码文件；无源码变更则跳过门禁。
if ! grep -Eq '^\+\+\+ b/.*\.(c|h|ts|vue|js)$' "$DIFF_FILE"; then
  note_info "[diff-cov] diff 中无被测量的源码变更（$PREFIX/），跳过门禁"
  exit 0
fi

# --- 安装并运行 diff-cover --------------------------------------------------
# CI 中 diff-cover 由 workflow 预先安装（pip install diff-cover）；
# 本地/兜底安装失败不阻塞（门禁降级为 skip），仅门禁判定本身失败才 exit 1。
if ! command -v diff-cover >/dev/null 2>&1; then
  note_info "[diff-cov] diff-cover 未安装，尝试本地安装 ..."
  if python3 -m pip install --quiet --user --break-system-packages diff-cover 2>/dev/null; then
    :
  elif ! command -v diff-cover >/dev/null 2>&1; then
    note_info "[diff-cov] WARN: diff-cover 不可用，跳过门禁"
    exit 0
  fi
fi

# 报告路径相对 $PREFIX 目录（gcovr -r backend / vitest reportsDirectory），
# 故 diff-cover 需在 $PREFIX 下运行；diff 文件用绝对路径传入。
REL_REPORT="${REPORT#"$PREFIX"/}"
cd "$PREFIX" || exit 2
note_info "[diff-cov] 报告: $REPORT | 基线: $BASE | 前缀: $PREFIX | 阈值: ${THRESHOLD}%"
if [ "$QUIET" -eq 1 ]; then
  if diff-cover "$REL_REPORT" \
      --diff-file "$DIFF_FILE" \
      --fail-under "$THRESHOLD" >"$DIFF_OUT" 2>&1; then
    record_diff_output
    note_info "[diff-cov] PASS"
    exit 0
  fi
  cat "$DIFF_OUT" >&2
  record_diff_output
  note_err "[diff-cov] FAIL: 变更行覆盖率低于 ${THRESHOLD}%"
  exit 1
fi

if diff-cover "$REL_REPORT" \
    --diff-file "$DIFF_FILE" \
    --fail-under "$THRESHOLD" 2>&1 | tee "$DIFF_OUT"; then
  record_diff_output
  note_info "[diff-cov] PASS"
  exit 0
fi

record_diff_output
note_err "[diff-cov] FAIL: 变更行覆盖率低于 ${THRESHOLD}%"
exit 1

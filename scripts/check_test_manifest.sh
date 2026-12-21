#!/usr/bin/env bash
# scripts/check_test_manifest.sh — CI integration-test manifest contract
#
# scripts/test.sh owns the canonical list of fast integration scripts
# (`test.sh list fast`). CI must consume that list instead of keeping a second
# hardcoded copy, otherwise a newly added test silently never runs in CI.
#
# This guard fails when:
#   - a test_*.sh exists on disk but is neither canonical nor classified as
#     slow/excluded by scripts/test.sh
#   - a canonical script is missing on disk
#   - a workflow hardcodes a test script that is not in the slow list
#   - a workflow no longer consumes the canonical list
#
# --self-test proves the guard detects an orphan test script.

set -uo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
TEST_SH="$ROOT_DIR/scripts/test.sh"
WORKFLOWS=("$ROOT_DIR/.github/workflows/ci.yml" "$ROOT_DIR/.github/workflows/sanitizers.yml")
TEST_SCRIPTS_DIR="${MINEFOLIO_MANIFEST_TEST_DIR:-$ROOT_DIR/backend/tests}"

usage() {
  cat <<'EOF'
用法: check_test_manifest.sh [--self-test] [-q|--quiet|-v|--verbose]

校验 scripts/test.sh 的 canonical fast 清单与磁盘测试脚本、CI workflow 一致。
--self-test    用一个临时的孤儿脚本验证本检查器确实会报错（预期退出码 1）。
-q, --quiet    静默通过（仅失败时输出到 stderr；支持 MINEFOLIO_QUIET=1）
-v, --verbose  完整输出（覆盖 MINEFOLIO_QUIET=1）
EOF
}

QUIET="${MINEFOLIO_QUIET:-0}"
SELF_TEST=0
while [ "$#" -gt 0 ]; do
  case "$1" in
    -q|--quiet)   QUIET=1; shift ;;
    -v|--verbose) QUIET=0; shift ;;
    --self-test)  SELF_TEST=1; shift ;;
    -h|--help)    usage; exit 0 ;;
    *)            printf '[manifest] ERROR: unknown argument: %s\n' "$1" >&2; exit 2 ;;
  esac
done

canonical_names() {
  "$TEST_SH" list fast | sed -E 's/^[[:space:]]*[0-9]+[[:space:]]+//' | sort -u
}

classified_names() {
  grep -E '^(SLOW_LIST|EXCLUDE_LIST)=' "$TEST_SH" \
    | grep -oE 'test_[a-z0-9_]+\.sh' | sort -u
}

disk_names() {
  local f
  for f in "$TEST_SCRIPTS_DIR"/test_*.sh; do
    [ -f "$f" ] || continue
    basename "$f"
  done | sort -u
}

CANONICAL="$(canonical_names)"
CLASSIFIED="$(classified_names)"
DISK="$(disk_names)"
ALLOWED="$(printf '%s\n%s\n' "$CANONICAL" "$CLASSIFIED" | sed '/^$/d' | sort -u)"

declare -a VIOLATIONS=()

in_list() { printf '%s\n' "$2" | grep -qx "$1"; }

# Every on-disk integration script must be reachable from the canonical list
# or explicitly classified as slow / excluded.
while IFS= read -r name; do
  [ -n "$name" ] || continue
  in_list "$name" "$ALLOWED" || VIOLATIONS+=("unclassified test script: $name (add it to test.sh lists or CI will never run it)")
done <<< "$DISK"

# The canonical list itself must not reference missing files.
while IFS= read -r name; do
  [ -n "$name" ] || continue
  [ -f "$ROOT_DIR/backend/tests/$name" ] || VIOLATIONS+=("canonical script missing on disk: $name")
done <<< "$CANONICAL"

# Workflows must consume the canonical list rather than a hardcoded copy.
for wf in "${WORKFLOWS[@]}"; do
  if ! grep -qF 'scripts/test.sh list fast' "$wf" 2>/dev/null; then
    VIOLATIONS+=("workflow does not consume canonical list: ${wf#$ROOT_DIR/}")
  fi
done

# The local isolated runner feeds verify.sh --all; it must consume the same
# canonical list or a locally "full" verification would run a different suite.
RUN_ISOLATED="$ROOT_DIR/backend/tests/run_isolated.sh"
if ! grep -qF 'scripts/test.sh list fast' "$RUN_ISOLATED" 2>/dev/null; then
  VIOLATIONS+=("isolated runner does not consume canonical list: backend/tests/run_isolated.sh")
fi

# Any remaining hardcoded test script must be one of the slow/excluded ones.
while IFS= read -r name; do
  [ -n "$name" ] || continue
  in_list "$name" "$CLASSIFIED" || VIOLATIONS+=("hardcoded test script in workflow (use canonical list instead): $name")
done < <(grep -hoE 'tests/test_[a-z0-9_]+\.sh' "${WORKFLOWS[@]}" 2>/dev/null | sed 's#.*/##' | sort -u)

if [ "$SELF_TEST" -eq 1 ]; then
  tmp="$(mktemp -d)"
  trap 'rm -rf "$tmp"' EXIT
  : > "$tmp/test_orphan_manifest.sh"
  if MINEFOLIO_MANIFEST_TEST_DIR="$tmp" bash "$0" >/dev/null 2>&1; then
    printf '[manifest] self-test FAILED: orphan script was not detected\n' >&2
    exit 1
  fi
  [ "$QUIET" -eq 0 ] && printf '[manifest] self-test PASS: orphan script detected\n'
  exit 0
fi

if [ "${#VIOLATIONS[@]}" -gt 0 ]; then
  printf '[manifest] FAIL — %d violation(s):\n' "${#VIOLATIONS[@]}" >&2
  for v in "${VIOLATIONS[@]}"; do printf '  - %s\n' "$v" >&2; done
  exit 1
fi

[ "$QUIET" -eq 0 ] && printf '[manifest] OK — %d canonical scripts, %d classified slow/excluded\n' \
  "$(printf '%s\n' "$CANONICAL" | sed '/^$/d' | wc -l)" \
  "$(printf '%s\n' "$CLASSIFIED" | sed '/^$/d' | wc -l)"
exit 0

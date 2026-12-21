#!/usr/bin/env bash
# scripts/check_i18n_hardcoded_cn.sh — Incremental ratchet against hardcoded Chinese text in views, mobile components, and desktop settings components.
# Compares hardcoded CJK lines in frontend/src/views/*.vue, frontend/src/views-mobile/*.vue,
# frontend/src/components/mobile/*.vue, and frontend/src/components/settings/*.vue against scripts/i18n_hardcoded_cn_baseline.json. Fails on regressions or new views with CJK text.

set -uo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
BASELINE_FILE="$SCRIPT_DIR/i18n_hardcoded_cn_baseline.json"

QUIET="${MINEFOLIO_QUIET:-0}"
UPDATE=0
while [ "$#" -gt 0 ]; do
  case "$1" in
    -q|--quiet)        QUIET=1; shift ;;
    -v|--verbose)      QUIET=0; shift ;;
    --update-baseline) UPDATE=1; shift ;;
    -h|--help)
      echo "Usage: $(basename "$0") [--update-baseline] [-q|--quiet|-v|--verbose]"
      exit 0 ;;
    *)
      echo "[i18n-cn] ERROR: unknown argument: $1" >&2
      exit 2 ;;
  esac
done

python3 - "$ROOT_DIR" "$BASELINE_FILE" "$UPDATE" "$QUIET" <<'PY'
import glob
import json
import os
import re
import sys

root = sys.argv[1]
baseline_path = sys.argv[2]
update_mode = sys.argv[3] == "1"
quiet = sys.argv[4] == "1"

CJK_RE = re.compile(r"[\u4e00-\u9fff]")
HTML_COMMENT_RE = re.compile(r"<!--.*?-->", re.DOTALL)
BLOCK_COMMENT_RE = re.compile(r"/\*.*?\*/", re.DOTALL)
LINE_COMMENT_RE = re.compile(r"(^|[^:])//.*$", re.MULTILINE)


def count_cjk_lines(path: str) -> int:
    text = open(path, encoding="utf-8").read()
    text = HTML_COMMENT_RE.sub("", text)
    text = BLOCK_COMMENT_RE.sub("", text)
    text = LINE_COMMENT_RE.sub(r"\1", text)
    return sum(1 for line in text.splitlines() if CJK_RE.search(line))


view_files = sorted(
    glob.glob(os.path.join(root, "frontend/src/views/*.vue"))
    + glob.glob(os.path.join(root, "frontend/src/views-mobile/*.vue"))
    + glob.glob(os.path.join(root, "frontend/src/components/mobile/*.vue"))
    + glob.glob(os.path.join(root, "frontend/src/components/settings/*.vue"))
)
current = {os.path.relpath(p, root): count_cjk_lines(p) for p in view_files}

if update_mode:
    non_zero = {k: v for k, v in current.items() if v > 0}
    with open(baseline_path, "w", encoding="utf-8") as fh:
        json.dump(non_zero, fh, indent=2, sort_keys=True)
        fh.write("\n")
    if not quiet:
        print(f"[i18n-cn] Updated baseline: {len(non_zero)} files ({sum(non_zero.values())} lines).")
    sys.exit(0)

if not os.path.isfile(baseline_path):
    print(f"[i18n-cn] ERROR: baseline file missing: {baseline_path}", file=sys.stderr)
    sys.exit(1)

baseline = json.load(open(baseline_path, encoding="utf-8"))
errors = []

for rel, count in current.items():
    allowed = baseline.get(rel, 0)
    if count > allowed:
        errors.append(f"  {rel}: {count} hardcoded CJK lines > baseline {allowed}")

for rel in baseline:
    if rel not in current:
        errors.append(f"  {rel}: stale baseline entry (file removed)")

if errors:
    print("[i18n-cn] FAIL: hardcoded Chinese regressions detected:", file=sys.stderr)
    for err in errors:
        print(err, file=sys.stderr)
    print(
        "[i18n-cn] Use vue-i18n $t()/t() keys instead of hardcoded Chinese, or ratchet down via --update-baseline.",
        file=sys.stderr,
    )
    sys.exit(1)

total_remaining = sum(current.values())
if not quiet:
    print(
        f"[i18n-cn] PASS: checked {len(current)} view/mobile/settings component files "
        f"(baseline files={len(baseline)}, remaining CJK lines={total_remaining})."
    )
PY

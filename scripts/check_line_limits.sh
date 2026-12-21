#!/usr/bin/env bash
# scripts/check_line_limits.sh — 手写源码 < 800 行棘轮门禁
#
# 规则（见 AGENTS.md）：
#   - 豁免自动生成文件（components*.d.ts、auto-imports*.d.ts、frontend/src/db/generated/*、
#     backend/sql/migrations/*、deps/*）。
#   - 未在 scripts/line-limit-baseline.txt 中的文件行数必须严格 < 800。
#   - 已在基线中的历史超限文件不得超过基线记录的行数（只允许缩减或拆分，禁止继续膨胀）。
#
# 用法:
#   ./scripts/check_line_limits.sh              # 校验模式（CI preflight）
#   ./scripts/check_line_limits.sh --update     # 刷新基线（仅用于拆分降行数后更新）

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
BASELINE_FILE="$SCRIPT_DIR/line-limit-baseline.txt"
LIMIT=800
QUIET="${MINEFOLIO_QUIET:-0}"
UPDATE=0

while [ "$#" -gt 0 ]; do
  case "$1" in
    -q|--quiet)   QUIET=1; shift ;;
    -v|--verbose) QUIET=0; shift ;;
    --update)     UPDATE=1; shift ;;
    -h|--help)
      echo "Usage: $(basename "$0") [--update] [-q|--quiet|-v|--verbose]"
      exit 0 ;;
    *)
      echo "[line-limit] ERROR: unknown argument: $1" >&2
      exit 2 ;;
  esac
done

if [ "$UPDATE" -eq 1 ]; then
  python3 - "$ROOT_DIR" "$BASELINE_FILE" "$LIMIT" "$QUIET" <<'PY'
import os, subprocess, sys
root, out_path, limit, quiet = sys.argv[1], sys.argv[2], int(sys.argv[3]), sys.argv[4] == '1'
files = sorted(set(subprocess.check_output(
    ['git', '-C', root, 'ls-files', '*.c', '*.h', '*.cpp', '*.hpp', '*.ts', '*.vue', '*.js', '*.mjs', '*.sh', '*CMakeLists.txt', '*.cmake'],
    text=True,
).splitlines()))
skip_prefixes = ('frontend/src/db/generated/', 'backend/sql/migrations/', 'deps/')
skip_names = ('components.d.ts', 'components.mobile.d.ts', 'auto-imports.d.ts', 'auto-imports.mobile.d.ts', 'openapi.generated.ts')
rows = []
for f in files:
    if f.startswith(skip_prefixes) or f.endswith(skip_names):
        continue
    full = f"{root}/{f}"
    if not os.path.isfile(full):
        continue
    with open(full, 'rb') as fh:
        n = sum(1 for _ in fh)
    if n >= limit:
        rows.append(f"{n}\t{f}\n")
with open(out_path, 'w', encoding='utf-8') as out:
    out.writelines(rows)
if not quiet:
    print(f"[line-limit] updated {out_path} ({len(rows)} baseline files)")
PY
  exit 0
fi

[ -f "$BASELINE_FILE" ] || { echo "[line-limit] ERROR: missing baseline $BASELINE_FILE" >&2; exit 2; }

python3 - "$ROOT_DIR" "$BASELINE_FILE" "$LIMIT" "$QUIET" <<'PY'
import os, subprocess, sys

root, baseline_path, limit, quiet = sys.argv[1], sys.argv[2], int(sys.argv[3]), sys.argv[4] == '1'
baseline = {}
with open(baseline_path, encoding='utf-8') as fh:
    for raw in fh:
        line = raw.strip()
        if not line or line.startswith('#'):
            continue
        cnt_s, path = line.split('\t', 1)
        baseline[path] = int(cnt_s)

exts = ['*.c', '*.h', '*.cpp', '*.hpp', '*.ts', '*.vue', '*.js', '*.mjs', '*.sh', '*CMakeLists.txt', '*.cmake']
tracked = subprocess.check_output(['git', '-C', root, 'ls-files', *exts], text=True).splitlines()
untracked = subprocess.check_output(
    ['git', '-C', root, 'ls-files', '--others', '--exclude-standard', *exts], text=True
).splitlines()
files = sorted(set(tracked) | set(untracked))
skip_prefixes = ('frontend/src/db/generated/', 'backend/sql/migrations/', 'deps/')
skip_names = ('components.d.ts', 'components.mobile.d.ts', 'auto-imports.d.ts', 'auto-imports.mobile.d.ts', 'openapi.generated.ts')

violations = []
checked = 0
for f in files:
    if f.startswith(skip_prefixes) or f.endswith(skip_names):
        continue
    full = f"{root}/{f}"
    if not os.path.isfile(full):
        continue
    checked += 1
    with open(full, 'rb') as fh:
        n = sum(1 for _ in fh)
    cap = baseline.get(f, limit - 1)
    if f in baseline:
        if n > cap:
            violations.append(f"  {f}: {n} lines > ratchet baseline {cap} (do not grow legacy >=800-line files)")
    elif n >= limit:
        violations.append(f"  {f}: {n} lines >= {limit} (split file below {limit} lines)")

if violations:
    print("[line-limit] FAIL: handwritten source file line-limit violation(s):", file=sys.stderr)
    print("\n".join(violations), file=sys.stderr)
    sys.exit(1)

if not quiet:
    print(f"[line-limit] PASS: checked {checked} files (limit={limit}, baseline={len(baseline)} legacy files)")
PY

#!/usr/bin/env bash
# scripts/check_flaky_registry.sh — flaky-test registry contract
#
# A CI-only Vitest retry keeps flaky tests from breaking the build. To stop the
# retry from silently hiding instability, every flaky test must have a registry
# entry with an owner-visible reason and a removal deadline. This guard fails
# when an entry is malformed, points at a missing test, or has expired.
#
# Usage: ./scripts/check_flaky_registry.sh

set -uo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
REGISTRY="$ROOT_DIR/frontend/tests/flaky-registry.json"
QUIET="${MINEFOLIO_QUIET:-0}"

while [ "$#" -gt 0 ]; do
  case "$1" in
    -q|--quiet)   QUIET=1; shift ;;
    -v|--verbose) QUIET=0; shift ;;
    -h|--help)
      echo "Usage: $(basename "$0") [-q|--quiet|-v|--verbose]"
      exit 0 ;;
    *)
      echo "[flaky-registry] ERROR: unknown argument: $1" >&2
      exit 2 ;;
  esac
done

[ -f "$REGISTRY" ] || { echo "[flaky-registry] ERROR: missing $REGISTRY" >&2; exit 2; }

python3 - "$REGISTRY" "$ROOT_DIR/frontend" "$QUIET" <<'PY'
import datetime
import json
import os
import sys

registry_path, frontend_dir, quiet = sys.argv[1], sys.argv[2], sys.argv[3] == '1'

try:
    with open(registry_path, encoding='utf-8') as fh:
        data = json.load(fh)
except Exception as exc:
    print(f'[flaky-registry] ERROR: 无法解析 {registry_path}: {exc}', file=sys.stderr)
    sys.exit(1)

if data.get('schemaVersion') != 1:
    print('[flaky-registry] ERROR: schemaVersion 必须为 1', file=sys.stderr)
    sys.exit(1)

entries = data.get('entries')
if not isinstance(entries, list):
    print('[flaky-registry] ERROR: entries 必须是数组', file=sys.stderr)
    sys.exit(1)

required = ('file', 'test', 'reason', 'since', 'removeBy')
today = datetime.date.today()
errors = []

for i, entry in enumerate(entries):
    label = f'entry #{i + 1}'
    if not isinstance(entry, dict):
        errors.append(f'{label}: 必须是对象')
        continue
    for key in required:
        if not isinstance(entry.get(key), str) or not entry[key].strip():
            errors.append(f'{label}: 缺少字段 {key}')

    path = os.path.join(frontend_dir, entry.get('file', ''))
    if not os.path.isfile(path):
        errors.append(f'{label}: 测试文件不存在 {entry.get("file")}')
    elif isinstance(entry.get('test'), str) and entry['test'] not in open(path, encoding='utf-8').read():
        errors.append(f'{label}: 用例名不在文件中 {entry["test"]}')

    try:
        since = datetime.date.fromisoformat(entry['since'])
        due = datetime.date.fromisoformat(entry['removeBy'])
    except (KeyError, ValueError):
        errors.append(f'{label}: since/removeBy 必须是 YYYY-MM-DD')
        continue
    if since > due:
        errors.append(f'{label}: since 晚于 removeBy')
    if today > due:
        errors.append(f'{label}: 已过期（{due}），请修复用例或移除该条')

if errors:
    print('[flaky-registry] FAIL:', file=sys.stderr)
    for err in errors:
        print(f'  - {err}', file=sys.stderr)
    sys.exit(1)

if not quiet:
    print(f'[flaky-registry] OK — {len(entries)} tracked flaky test(s)')
PY

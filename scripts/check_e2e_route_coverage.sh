#!/usr/bin/env bash
# scripts/check_e2e_route_coverage.sh — 前端桌面端一级路由 E2E 覆盖契约门禁
#
# 规则：
#   - 解析 frontend/src/router/index.ts 中主布局（path: '/'）下的所有非参数一级子路由；
#   - 校验每条路由都在 frontend/e2e/fullstack-*.spec.ts 中出现（至少保证真实后端加载无 5xx/pageerror）；
#   - 防止后续新增桌面端页面却遗漏在全栈 E2E 之外。

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
QUIET="${MINEFOLIO_QUIET:-0}"

while [ "$#" -gt 0 ]; do
  case "$1" in
    -q|--quiet)   QUIET=1; shift ;;
    -v|--verbose) QUIET=0; shift ;;
    -h|--help)
      echo "Usage: $(basename "$0") [-q|--quiet|-v|--verbose]"
      exit 0 ;;
    *)
      echo "[e2e-route-coverage] ERROR: unknown argument: $1" >&2
      exit 2 ;;
  esac
done

python3 - "$ROOT_DIR" "$QUIET" <<'PY'
import glob
import os
import re
import sys

root = sys.argv[1]
quiet = sys.argv[2] == '1'
router_path = os.path.join(root, 'frontend/src/router/index.ts')
with open(router_path, encoding='utf-8') as fh:
    router_src = fh.read()

# Extract children: [ ... ] block under the main layout route (path: '/')
m = re.search(r"path:\s*'/'\s*,\s*component:.*?children:\s*\[(.*?)\n\s*\],\s*\n\s*\}", router_src, re.S)
if not m:
    print('[e2e-route-coverage] FAIL: could not parse children block in frontend/src/router/index.ts', file=sys.stderr)
    sys.exit(1)

children_src = m.group(1)
raw_paths = re.findall(r"path:\s*'([^']*)'", children_src)
primary_routes = sorted({
    f'/{p}' for p in raw_paths
    if p and ':' not in p
})

if not primary_routes:
    print('[e2e-route-coverage] FAIL: no primary routes found in router', file=sys.stderr)
    sys.exit(1)

e2e_files = sorted(glob.glob(os.path.join(root, 'frontend/e2e/fullstack-*.spec.ts')))
e2e_blob = ''
for p in e2e_files:
    with open(p, encoding='utf-8') as fh:
        e2e_blob += fh.read() + '\n'

missing = [r for r in primary_routes if f"'{r}'" not in e2e_blob and f'"{r}"' not in e2e_blob]
if missing:
    print('[e2e-route-coverage] FAIL: primary desktop route(s) missing from frontend/e2e/fullstack-*.spec.ts:', file=sys.stderr)
    for r in missing:
        print(f'  {r}', file=sys.stderr)
    sys.exit(1)

if not quiet:
    print(f'[e2e-route-coverage] PASS: all {len(primary_routes)} primary desktop routes covered by fullstack E2E')
PY

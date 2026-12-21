#!/usr/bin/env bash
# scripts/check_layering_contract.sh — 后端单向分层依赖与头文件守卫契约门禁
#
# 规则（见 backend/AGENTS.md）：
#   1. main.c 仅允许引用 interfaces/http/controllers/*（禁止跨层直连 application/domain/infrastructure/services）。
#   2. interfaces/http/controllers/* 禁止直接引用 infrastructure/repositories/*。
#   3. domain/* 禁止引用 infrastructure/、application/、interfaces/、services/ 及 common/{db,http,sse}*。
#   4. backend/src/**/*.h 必须使用 #pragma once（豁免内部数据表 blowfish_sboxes.h）。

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
      echo "[layering] ERROR: unknown argument: $1" >&2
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
inc_re = re.compile(r'^\s*#\s*include\s*"([^"]+)"', re.M)
violations = []

# 1. main.c include boundary
main_c = os.path.join(root, 'backend/src/main.c')
if os.path.isfile(main_c):
    with open(main_c, encoding='utf-8') as fh:
        for m in inc_re.finditer(fh.read()):
            inc = m.group(1)
            if inc.startswith(('application/', 'infrastructure/', 'domain/', 'services/')):
                violations.append(f'backend/src/main.c: forbidden include "{inc}"')

# 2. controllers -> repositories ban
for p in sorted(glob.glob(os.path.join(root, 'backend/src/interfaces/http/controllers/*.[ch]'))):
    rel = os.path.relpath(p, root)
    with open(p, encoding='utf-8') as fh:
        for m in inc_re.finditer(fh.read()):
            inc = m.group(1)
            if 'repositories/' in inc:
                violations.append(f'{rel}: controller must not include repository "{inc}"')

# 3. domain -> infra/app/interfaces/services/db/http/sse ban
for p in sorted(glob.glob(os.path.join(root, 'backend/src/domain/**/*.[ch]'), recursive=True)):
    rel = os.path.relpath(p, root)
    with open(p, encoding='utf-8') as fh:
        for m in inc_re.finditer(fh.read()):
            inc = m.group(1)
            if inc.startswith((
                'infrastructure/',
                'application/',
                'interfaces/',
                'services/',
                'common/db',
                'common/http',
                'common/sse',
            )):
                violations.append(f'{rel}: domain layer must not include "{inc}"')

# 4. #pragma once in backend/src/**/*.h
pragma_exempt = {'backend/src/common/blowfish_sboxes.h'}
hdrs = sorted(glob.glob(os.path.join(root, 'backend/src/**/*.h'), recursive=True))
for p in hdrs:
    rel = os.path.relpath(p, root)
    if rel in pragma_exempt:
        continue
    with open(p, encoding='utf-8') as fh:
        if '#pragma once' not in fh.read():
            violations.append(f'{rel}: missing #pragma once')

# 5. Ban void* pool in domain/ and application/ headers (use common/pool_fwd.h)
void_pool_re = re.compile(r'\b(?:const\s+)?void\s*\*\s*(?:db_)?pool\b')
for sub in ('backend/src/application/**/*.h', 'backend/src/domain/**/*.h'):
    for p in sorted(glob.glob(os.path.join(root, sub), recursive=True)):
        rel = os.path.relpath(p, root)
        with open(p, encoding='utf-8') as fh:
            for lineno, line in enumerate(fh, 1):
                if void_pool_re.search(line):
                    violations.append(f'{rel}:{lineno}: forbidden void* pool (include common/pool_fwd.h and use csilk_db_pool_t*)')

if violations:
    print('[layering] FAIL: backend architectural layering violation(s):', file=sys.stderr)
    for v in violations:
        print(f'  {v}', file=sys.stderr)
    sys.exit(1)

if not quiet:
    print(f'[layering] PASS: checked main.c, controllers, domain, and {len(hdrs)} headers')
PY

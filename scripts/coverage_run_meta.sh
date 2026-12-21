#!/usr/bin/env bash
# scripts/coverage_run_meta.sh — coverage report lifecycle / provenance helper
#
# Commands:
#   clean <dir>           remove a coverage output directory (clean-run guarantee)
#   write <dir> [prefix]  write <dir>/coverage-run.json with commit SHA, source
#                         fingerprint, generation time and run id
#   check <file>          fail if metadata is missing, belongs to a different
#                         commit, or the measured sources changed since generation
#
# Why: an lcov/coverage.xml left over from an earlier run (or from before a
# source edit) can otherwise satisfy the diff-coverage gate. The gate calls
# `check` so only a report generated from the current checkout is accepted.
#
# Env:
#   MINEFOLIO_DIFF_COV_ALLOW_STALE=1  `check` warns instead of failing (escape hatch)

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

usage() {
  cat <<'EOF'
用法: coverage_run_meta.sh [-q|--quiet|-v|--verbose] <clean|write|check> <dir|file> [prefix]
  clean <dir>             删除覆盖率输出目录
  write <dir> [prefix]    写入 <dir>/coverage-run.json（commit SHA / 源码指纹 / 时间 / run id）
  check <file>            校验元数据与当前 HEAD 及源码一致，否则退出 1
  -q, --quiet             静默通过（仅失败时输出到 stderr；支持 MINEFOLIO_QUIET=1）
  -v, --verbose           完整输出（覆盖 MINEFOLIO_QUIET=1）
EOF
  exit 2
}

QUIET="${MINEFOLIO_QUIET:-0}"
while [ "$#" -gt 0 ]; do
  case "$1" in
    -q|--quiet)   QUIET=1; shift ;;
    -v|--verbose) QUIET=0; shift ;;
    -h|--help)    usage ;;
    --)           shift; break ;;
    -*)           echo "[coverage-meta] ERROR: unknown option: $1" >&2; usage ;;
    *)            break ;;
  esac
done

[ "$#" -ge 2 ] || usage
CMD="$1"
TARGET="$2"

case "$TARGET" in
  ''|'/'|'.'|'..')
    echo "[coverage-meta] ERROR: 非法目标路径: $TARGET" >&2
    exit 2
    ;;
esac

case "$CMD" in
  clean)
    rm -rf "$TARGET"
    ;;

  write)
    PREFIX="${3:-$(basename "$PWD")}"
    mkdir -p "$TARGET"
    python3 - "$TARGET/coverage-run.json" "$ROOT_DIR" "$PREFIX" "$QUIET" <<'PY'
import datetime
import hashlib
import json
import os
import subprocess
import sys

out, root, prefix, quiet = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4] == '1'
EXTS = ('.c', '.h', '.ts', '.vue', '.js', '.mjs')

def source_hash():
    files = subprocess.check_output(
        ['git', '-C', root, 'ls-files', '--', prefix], text=True
    ).splitlines()
    digest = hashlib.sha256()
    for name in sorted(files):
        base = os.path.basename(name)
        if not name.endswith(EXTS):
            continue
        # Auto-generated declarations are rewritten by typecheck/build and are
        # excluded from coverage reports; they must not invalidate provenance.
        if base.endswith('.d.ts') or '/src/db/generated/' in name:
            continue
        digest.update(name.encode('utf-8'))
        with open(os.path.join(root, name), 'rb') as fh:
            digest.update(fh.read())
    return digest.hexdigest()

sha = subprocess.check_output(['git', '-C', root, 'rev-parse', 'HEAD'], text=True).strip()
meta = {
    'sha': sha,
    'sourceHash': source_hash(),
    'generatedAt': datetime.datetime.now(datetime.timezone.utc).isoformat(),
    'runId': os.environ.get('GITHUB_RUN_ID', ''),
}
with open(out, 'w', encoding='utf-8') as fh:
    json.dump(meta, fh, indent=2)
    fh.write('\n')
if not quiet:
    print(f'[coverage-meta] wrote {out} (sha={sha[:12]}, sources of {prefix}/)')
PY
    ;;

  check)
    python3 - "$TARGET" "$ROOT_DIR" "${MINEFOLIO_DIFF_COV_ALLOW_STALE:-0}" "$QUIET" <<'PY'
import hashlib
import json
import os
import subprocess
import sys

path, root, allow, quiet = sys.argv[1], sys.argv[2], sys.argv[3] == '1', sys.argv[4] == '1'
EXTS = ('.c', '.h', '.ts', '.vue', '.js', '.mjs')

def bail(message):
    if not quiet:
        print(message)
    print(message, file=sys.stderr)
    sys.exit(0 if allow else 1)

def source_hash(prefix):
    files = subprocess.check_output(
        ['git', '-C', root, 'ls-files', '--', prefix], text=True
    ).splitlines()
    digest = hashlib.sha256()
    for name in sorted(files):
        base = os.path.basename(name)
        if not name.endswith(EXTS):
            continue
        # Auto-generated declarations are rewritten by typecheck/build and are
        # excluded from coverage reports; they must not invalidate provenance.
        if base.endswith('.d.ts') or '/src/db/generated/' in name:
            continue
        digest.update(name.encode('utf-8'))
        with open(os.path.join(root, name), 'rb') as fh:
            digest.update(fh.read())
    return digest.hexdigest()

try:
    with open(path, encoding='utf-8') as fh:
        meta = json.load(fh)
except Exception as exc:
    bail(f'[coverage-meta] FAIL: 无法读取 {path}: {exc}')

normalized = path.replace('\\', '/')
marker = normalized.find('/coverage')
if marker < 0:
    bail('[coverage-meta] FAIL: 无法从元数据路径推导源码前缀')
rest = normalized[marker + len('/coverage'):]
# 兼容旧约定 <prefix>/coverage/ 与新约定 <prefix>/coverage-<suffix>/（如 coverage-desktop）
if rest and rest[0] not in ('/', '-'):
    bail('[coverage-meta] FAIL: 无法从元数据路径推导源码前缀')
prefix = normalized[:marker]

sha = str(meta.get('sha', '')).strip()
head = subprocess.check_output(['git', '-C', root, 'rev-parse', 'HEAD'], text=True).strip()
if not sha or sha != head:
    bail(
        f'[coverage-meta] FAIL: 报告来自 commit {sha[:12] or "未知"}，'
        f'当前 HEAD={head[:12]}；请重新生成覆盖率报告'
    )

source = str(meta.get('sourceHash', '')).strip()
if not source or source != source_hash(prefix):
    bail(
        f'[coverage-meta] FAIL: {prefix}/ 源码在报告生成后被修改，'
        f'请重新运行覆盖率测试'
    )

if not quiet:
    print(f'[coverage-meta] OK: sha={sha[:12]} generatedAt={meta.get("generatedAt", "?")}')
PY
    ;;

  *)
    usage
    ;;
esac

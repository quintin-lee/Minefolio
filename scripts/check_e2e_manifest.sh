#!/usr/bin/env bash
# scripts/check_e2e_manifest.sh — Playwright E2E spec manifest contract
#
# An e2e/*.spec.ts that no project's `testMatch` selects never runs anywhere,
# and a project that CI never executes gives false confidence. This guard:
#   - enumerates frontend/e2e/*.spec.ts;
#   - resolves each file to exactly one Playwright project via the `testMatch`
#     regexes parsed from the actual config files (or an explicit `testIgnore`);
#   - checks every project that owns specs is either executed in CI or listed
#     in CI_SKIPPED_PROJECTS with a documented reason.
#
# Usage: ./scripts/check_e2e_manifest.sh [--self-test]
# Env:   MINEFOLIO_E2E_DIR  override the spec directory (used by --self-test)

set -uo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
E2E_DIR="${MINEFOLIO_E2E_DIR:-$ROOT_DIR/frontend/e2e}"
MAIN_CONFIG="$ROOT_DIR/frontend/playwright.config.ts"
FULLSTACK_CONFIG="$ROOT_DIR/frontend/playwright.fullstack.config.ts"
WORKFLOWS=("$ROOT_DIR/.github/workflows/ci.yml" "$ROOT_DIR/.github/workflows/sanitizers.yml")

# Desktop E2E targets a locally deployed nginx service that CI does not
# provision; verify.sh --all and the fullstack job cover the browser paths.
CI_SKIPPED_PROJECTS="chromium-desktop"

QUIET="${MINEFOLIO_QUIET:-0}"
SELF_TEST=0
while [ "$#" -gt 0 ]; do
  case "$1" in
    -q|--quiet)   QUIET=1; shift ;;
    -v|--verbose) QUIET=0; shift ;;
    --self-test)  SELF_TEST=1; shift ;;
    -h|--help)
      cat <<'EOF'
用法: check_e2e_manifest.sh [--self-test] [-q|--quiet|-v|--verbose]
  --self-test    用临时孤儿 spec 验证本检查器确实会报错（预期退出码 1）
  -q, --quiet    静默通过（仅失败时输出到 stderr；支持 MINEFOLIO_QUIET=1）
  -v, --verbose  完整输出（覆盖 MINEFOLIO_QUIET=1）
EOF
      exit 0 ;;
    *)
      printf '[e2e-manifest] ERROR: unknown argument: %s\n' "$1" >&2
      exit 2 ;;
  esac
done

if [ "$SELF_TEST" -eq 1 ]; then
  tmp="$(mktemp -d)"
  trap 'rm -rf "$tmp"' EXIT
  : > "$tmp/orphan.spec.ts"
  if MINEFOLIO_E2E_DIR="$tmp" bash "$0" >/dev/null 2>&1; then
    printf '[e2e-manifest] self-test FAILED: orphan spec was not detected\n' >&2
    exit 1
  fi
  [ "$QUIET" -eq 0 ] && printf '[e2e-manifest] self-test PASS: orphan spec detected\n'
  exit 0
fi

python3 - "$E2E_DIR" "$MAIN_CONFIG" "$FULLSTACK_CONFIG" "${WORKFLOWS[*]}" "$CI_SKIPPED_PROJECTS" "$QUIET" <<'PY'
import fnmatch
import glob
import os
import re
import sys

e2e_dir, main_config, fullstack_config, workflow_paths, skipped = sys.argv[1:6]
quiet = sys.argv[6] == '1'
skipped_projects = set(skipped.split())
violations = []


def read(path):
    try:
        with open(path, encoding='utf-8') as fh:
            return fh.read()
    except OSError as exc:
        violations.append(f'无法读取 {path}: {exc}')
        return ''


# --- parse configs ----------------------------------------------------------
main = read(main_config)
fullstack = read(fullstack_config)
workflow_blob = '\n'.join(read(path) for path in workflow_paths.split())

ignores = re.findall(r"testIgnore:\s*'([^']+)'", main)

projects = []
# Main config: project name followed by its own testMatch regex. The closing
# bracket must be matched at the config's indentation — `devices['Desktop
# Chrome']` inside a project contains its own `]`.
body = re.search(r'projects:\s*\[(.*?)\n  \]', main, re.S)
block = body.group(1) if body else ''
name_positions = list(re.finditer(r"name:\s*'([^']+)'", block))
for i, match in enumerate(name_positions):
    end = name_positions[i + 1].start() if i + 1 < len(name_positions) else len(block)
    chunk = block[match.start():end]
    tm = re.search(r'testMatch:\s*/([^/]+)/', chunk)
    if tm:
        projects.append((match.group(1), tm.group(1), 'playwright.config.ts'))

# Fullstack config: a single global testMatch and one project.
tm = re.search(r'testMatch:\s*/([^/]+)/', fullstack)
names = re.findall(r"name:\s*'([^']+)'", fullstack)
if tm and names:
    projects.append((names[0], tm.group(1), 'playwright.fullstack.config.ts'))
elif tm:
    violations.append('playwright.fullstack.config.ts 缺少 project name')

if not projects:
    violations.append('未从 Playwright 配置中解析到任何 project/testMatch')

# --- classify specs ---------------------------------------------------------
specs = sorted(os.path.basename(p) for p in glob.glob(os.path.join(e2e_dir, '*.spec.ts')))
project_specs = {name: [] for name, _, _ in projects}

for spec in specs:
    if any(fnmatch.fnmatch(spec, pattern) for pattern in ignores):
        continue
    matches = [p for p in projects if re.search(p[1], spec)]
    if not matches:
        violations.append(f'孤儿 E2E spec（不匹配任何 testMatch）: {spec}')
    elif len(matches) > 1:
        names = ', '.join(p[0] for p in matches)
        violations.append(f'E2E spec 同时匹配多个 project（{names}）: {spec}')
    else:
        project_specs[matches[0][0]].append(spec)

# --- CI execution -----------------------------------------------------------
for name, pattern, config in projects:
    owned = project_specs[name]
    if not owned:
        continue
    if config == 'playwright.fullstack.config.ts':
        executed = 'run_fullstack_e2e.sh' in workflow_blob
    else:
        executed = f'--project={name}' in workflow_blob
    if not executed and name not in skipped_projects:
        violations.append(
            f'project {name}（{len(owned)} specs）未在 CI 执行，且不在 CI_SKIPPED_PROJECTS 中'
        )

if violations:
    print('[e2e-manifest] FAIL:', file=sys.stderr)
    for item in violations:
        print(f'  - {item}', file=sys.stderr)
    sys.exit(1)

if not quiet:
    print(
        f'[e2e-manifest] OK — {len(specs)} specs, {len(projects)} projects, '
        f'{len(ignores)} ignored, {len(skipped_projects)} CI-skipped'
    )
PY

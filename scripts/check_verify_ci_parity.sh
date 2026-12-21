#!/usr/bin/env bash
# scripts/check_verify_ci_parity.sh — verify.sh ⇄ CI preflight parity contract
#
# Problem this guards: CI preflight grew from 2 gates to 6 over time, but
# scripts/verify.sh kept only 2 of them in --staged. A gate that exists only in
# CI cannot fail locally, so the exact class of "CI caught what the pre-commit
# check should have" drift the verify.sh runner was built to eliminate came
# back one release later.
#
# This guard fails when:
#   - a `scripts/check_*.sh` invoked by a CI workflow is absent from
#     `verify.sh --print-gates` (gate not enforced locally);
#   - a gate reported by `verify.sh --print-gates` is never run by any workflow
#     (gate enforced locally but not in CI — a local-only promise);
#   - a gate listed in either place does not exist on disk.
#
# `--self-test` proves the guard detects a gate that drifted out of verify.sh,
# by running the SAME check function against a tampered copy of verify.sh.
#
# Env:
#   MINEFOLIO_PARITY_VERIFY     override the verify.sh path (used by --self-test)
#   MINEFOLIO_PARITY_WORKFLOWS  override the workflow glob (used by --self-test)

set -uo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
VERIFY_SH="${MINEFOLIO_PARITY_VERIFY:-$ROOT_DIR/scripts/verify.sh}"

if [ -n "${MINEFOLIO_PARITY_WORKFLOWS:-}" ]; then
  mapfile -t WORKFLOWS < <(compgen -G "$MINEFOLIO_PARITY_WORKFLOWS" || true)
else
  mapfile -t WORKFLOWS < <(compgen -G "$ROOT_DIR/.github/workflows/*.yml" || true)
fi

usage() {
  cat <<'EOF'
用法: check_verify_ci_parity.sh [--self-test] [-q|--quiet|-v|--verbose]

校验 scripts/verify.sh 的仓库级契约门禁与 CI workflow 的门禁集合一致，
防止门禁只在 CI 生效（本地无法拦截）或只在本地生效（CI 不设防）。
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
    *)            printf '[verify-parity] ERROR: unknown argument: %s\n' "$1" >&2; exit 2 ;;
  esac
done

[ -f "$VERIFY_SH" ] || { printf '[verify-parity] ERROR: missing %s\n' "$VERIFY_SH" >&2; exit 2; }
[ "${#WORKFLOWS[@]}" -gt 0 ] || { printf '[verify-parity] ERROR: no workflows found\n' >&2; exit 2; }

# Single source of truth for the comparison: the self-test calls this same
# function against a tampered verify.sh, so it cannot drift from the real check.
run_parity_check() {
  python3 - "$ROOT_DIR" "$1" "$QUIET" "${WORKFLOWS[@]}" <<'PY'
import os
import re
import subprocess
import sys

root, verify_sh, quiet = sys.argv[1], sys.argv[2], sys.argv[3] == '1'
workflows = sys.argv[4:]
GATE_RE = re.compile(r'scripts/(check_[a-z0-9_]+\.sh)')

def fail(msg):
    print(f'[verify-parity] FAIL: {msg}', file=sys.stderr)
    sys.exit(1)

# --- gates verify.sh promises to enforce locally ---------------------------
try:
    local_gates = set(
        subprocess.check_output([verify_sh, '--print-gates'], text=True).split()
    )
except subprocess.CalledProcessError as exc:
    fail(f'{verify_sh} --print-gates exited {exc.returncode}')
except OSError as exc:
    fail(f'cannot execute {verify_sh}: {exc}')

if not local_gates:
    fail(f'{verify_sh} --print-gates returned no gates (contract broken)')

# --- gates CI actually runs ------------------------------------------------
# A gate invoked anywhere in a workflow counts as "CI enforced"; classifying
# job names would make the guard brittle against workflow restructuring.
ci_gates = {}
for path in workflows:
    try:
        with open(path, encoding='utf-8') as fh:
            text = fh.read()
    except OSError as exc:
        fail(f'cannot read {path}: {exc}')
    for gate in GATE_RE.findall(text):
        ci_gates.setdefault(gate, set()).add(path.rsplit('/', 1)[-1])

# --- existence --------------------------------------------------------------
missing = sorted(g for g in local_gates | set(ci_gates)
                 if not os.path.isfile(f'{root}/scripts/{g}'))
if missing:
    fail('gate script(s) referenced but missing on disk: ' + ', '.join(missing))

only_ci = sorted(set(ci_gates) - local_gates)
only_local = sorted(local_gates - set(ci_gates))

problems = []
if only_ci:
    problems.append(
        'gate(s) enforced by CI but NOT by verify.sh (cannot fail locally): '
        + ', '.join(f'{g} [{", ".join(sorted(ci_gates[g]))}]' for g in only_ci)
    )
if only_local:
    problems.append(
        'gate(s) enforced by verify.sh but NOT by any CI workflow: '
        + ', '.join(only_local)
    )

if problems:
    for p in problems:
        print(f'[verify-parity] FAIL: {p}', file=sys.stderr)
    print('[verify-parity] keep scripts/verify.sh CONTRACT_GATES and the CI '
          'preflight job in sync.', file=sys.stderr)
    sys.exit(1)

if not quiet:
    print(f'[verify-parity] PASS: {len(local_gates)} gate(s) enforced by both '
          f'verify.sh and CI ({", ".join(sorted(local_gates))})')
PY
}

if [ "$SELF_TEST" -eq 0 ]; then
  run_parity_check "$VERIFY_SH"
  exit $?
fi

# ---- --self-test ----------------------------------------------------------
# Build a tampered copy of verify.sh with one CONTRACT_GATES entry removed,
# then require the guard to reject it. Self-contained: does not depend on the
# real tree being drifted.
TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT
TAMPERED="$TMP_DIR/verify.sh"

if ! python3 - "$VERIFY_SH" "$TAMPERED" <<'PY'
import re
import sys

src, dst = sys.argv[1], sys.argv[2]
with open(src, encoding='utf-8') as fh:
    text = fh.read()

m = re.search(r'(CONTRACT_GATES=\(\n)(\s+)(\S+\n)', text)
if not m:
    print('[verify-parity] SELF-TEST ERROR: CONTRACT_GATES array not found',
          file=sys.stderr)
    sys.exit(2)
with open(dst, 'w', encoding='utf-8') as fh:
    fh.write(text[:m.start(3)] + text[m.end(3):])
PY
then
  printf '[verify-parity] SELF-TEST FAIL: could not build tampered verify.sh\n' >&2
  exit 1
fi
chmod +x "$TAMPERED"

# Baseline: the untampered tree must pass, otherwise the self-test proves nothing.
if ! run_parity_check "$VERIFY_SH" >/dev/null 2>&1; then
  printf '[verify-parity] SELF-TEST FAIL: real tree already fails the parity check\n' >&2
  exit 1
fi

if run_parity_check "$TAMPERED" >/dev/null 2>&1; then
  printf '[verify-parity] SELF-TEST FAIL: guard accepted a drifted verify.sh\n' >&2
  exit 1
fi

[ "$QUIET" -eq 0 ] && printf '[verify-parity] SELF-TEST PASS: drifted verify.sh rejected\n'
exit 0

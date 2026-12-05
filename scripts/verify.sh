#!/usr/bin/env bash
# scripts/verify.sh — unified local verification runner
#
# Modes:
#   --staged (default)  fast checks for files staged for commit (pre-commit hook default)
#   --all               full checks: CTest, coverage, both builds, isolated integration, E2E
#   --list              dry-run: print the planned checks without executing
#
# Env:
#   MINEFOLIO_VERIFY_SKIP=1   bypass (used by the pre-commit hook escape hatch)
#   MINEFOLIO_VERIFY_BUILD_DIR  backend build dir for --all (default: backend/build-verify)
#
# The fast mode mirrors CONTRIBUTING.md's pre-commit checklist; heavy work is left to CI.

set -uo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
BACKEND_DIR="$ROOT_DIR/backend"
FRONTEND_DIR="$ROOT_DIR/frontend"
GATEWAY_DIR="$ROOT_DIR/gateway"
BUILD_DIR="${MINEFOLIO_VERIFY_BUILD_DIR:-$BACKEND_DIR/build-verify}"
RUNNER="$ROOT_DIR/backend/tests/run_isolated.sh"

usage() {
  cat <<'EOF'
用法: verify.sh [模式]

模式:
  --staged   只校验 staged 改动（默认，快检查）
  --all      全量校验（CTest、覆盖率、双端构建、隔离集成测试、E2E）
  --list     干跑，打印将执行的命令（可与 --all 组合）

环境变量:
  MINEFOLIO_VERIFY_SKIP=1          跳过全部检查
  MINEFOLIO_VERIFY_BUILD_DIR=...   --all 时后端构建目录（默认 backend/build-verify；也用于 fullstack E2E）
EOF
}

MODE="staged"
DRY_RUN=0
while [ "$#" -gt 0 ]; do
  case "$1" in
    --staged) MODE="staged"; shift ;;
    --all) MODE="all"; shift ;;
    --list) DRY_RUN=1; shift ;;
    -h|--help) usage; exit 0 ;;
    *) printf '[verify] ERROR: unknown argument: %s\n' "$1" >&2; exit 2 ;;
  esac
done

if [ "${MINEFOLIO_VERIFY_SKIP:-0}" = "1" ] && [ "$DRY_RUN" -eq 0 ]; then
  printf '[verify] MINEFOLIO_VERIFY_SKIP=1 — skipped\n'
  exit 0
fi

declare -a CHECK_DESC=()
declare -a CHECK_CMD=()
declare -a LINE_FILES=()

add_check() { CHECK_DESC+=("$1"); CHECK_CMD+=("$2"); }

is_generated() {
  case "$1" in
    */components.d.ts|*/components.mobile.d.ts|*/auto-imports.d.ts|*/auto-imports.mobile.d.ts)
      return 0 ;;
    frontend/src/db/generated/*|backend/sql/migrations/*)
      return 0 ;;
    *) return 1 ;;
  esac
}

# ---- collect changed files -------------------------------------------------
if [ "$MODE" = "all" ]; then
  mapfile -t CHANGED < <(git -C "$ROOT_DIR" ls-files)
else
  mapfile -t CHANGED < <(git -C "$ROOT_DIR" diff --cached --name-only --diff-filter=ACMR)
fi

FRONTEND_CHANGED=0
BACKEND_CHANGED=0
GATEWAY_CHANGED=0
for f in "${CHANGED[@]}"; do
  case "$f" in
    frontend/*) FRONTEND_CHANGED=1 ;;
    backend/*)  BACKEND_CHANGED=1 ;;
    gateway/*)  GATEWAY_CHANGED=1 ;;
  esac
  case "$f" in
    *.c|*.h|*.ts|*.vue|*.js|*.mjs|*.sh)
      is_generated "$f" || LINE_FILES+=("$f") ;;
  esac
  case "$f" in
    *.sh)
      add_check "bash -n $f" "bash -n $(printf '%q' "$ROOT_DIR/$f")" ;;
    *.yml|*.yaml)
      add_check "YAML parse $f" \
        "python3 -c 'import sys,yaml; yaml.safe_load(open(sys.argv[1]))' $(printf '%q' "$ROOT_DIR/$f")" ;;
  esac
done

# ---- always-on checks ------------------------------------------------------
if [ "$MODE" = "all" ]; then
  add_check "git diff --check (working tree)" "git -C $(printf '%q' "$ROOT_DIR") diff HEAD --check"
else
  add_check "git diff --check (staged)" "git -C $(printf '%q' "$ROOT_DIR") diff --cached --check"
fi

if [ "${#LINE_FILES[@]}" -gt 0 ]; then
  LINE_ARGS=""
  for f in "${LINE_FILES[@]}"; do LINE_ARGS+=" $(printf '%q' "$ROOT_DIR/$f")"; done
  add_check "handwritten files < 800 lines" \
    "over=0; for f in $LINE_ARGS; do n=\$(wc -l < \"\$f\"); if [ \"\$n\" -ge 800 ]; then echo \"  \$f: \$n lines\"; over=1; fi; done; [ \"\$over\" -eq 0 ]"
fi

# ---- area-specific checks --------------------------------------------------
if [ "$FRONTEND_CHANGED" -eq 1 ] || [ "$MODE" = "all" ]; then
  add_check "frontend: lint" "cd $(printf '%q' "$FRONTEND_DIR") && npm run lint"
  add_check "frontend: format:check" "cd $(printf '%q' "$FRONTEND_DIR") && npm run format:check"
  add_check "frontend: typecheck" "cd $(printf '%q' "$FRONTEND_DIR") && npm run typecheck"
  add_check "frontend: unit tests" "cd $(printf '%q' "$FRONTEND_DIR") && npm test"
  if [ "$MODE" = "all" ]; then
    add_check "frontend: coverage gate" "cd $(printf '%q' "$FRONTEND_DIR") && npm run test:coverage"
    add_check "frontend: desktop build" "cd $(printf '%q' "$FRONTEND_DIR") && npm run build"
    add_check "frontend: mobile build" "cd $(printf '%q' "$FRONTEND_DIR") && npm run build:mobile"
  fi
fi

if [ "$BACKEND_CHANGED" -eq 1 ] || [ "$MODE" = "all" ]; then
  add_check "backend: DB JSON contract" "$(printf '%q' "$ROOT_DIR/scripts/check_db_contract.sh")"
  add_check "backend: migration versions" "$(printf '%q' "$ROOT_DIR/scripts/check_migration_versions.sh")"
  if [ "$MODE" = "all" ]; then
    add_check "backend: isolated build" "$(printf '%q' "$RUNNER") build $(printf '%q' "$BUILD_DIR")"
    add_check "backend: isolated CTest" "$(printf '%q' "$RUNNER") unit $(printf '%q' "$BUILD_DIR")"
  fi
fi

if [ "$GATEWAY_CHANGED" -eq 1 ] || [ "$MODE" = "all" ]; then
  if [ "$MODE" = "all" ]; then
    add_check "gateway: unit tests with coverage" "npm --prefix $(printf '%q' "$GATEWAY_DIR") run test:coverage"
  else
    add_check "gateway: unit tests" "npm --prefix $(printf '%q' "$GATEWAY_DIR") test"
  fi
fi

# --all only: process/browser-boundary checks (never in pre-commit fast mode).
if [ "$MODE" = "all" ]; then
  add_check "E2E manifest" "$(printf '%q' "$ROOT_DIR/scripts/check_e2e_manifest.sh")"
  add_check "backend: isolated integration" "$(printf '%q' "$RUNNER") integration $(printf '%q' "$BUILD_DIR")"
  # CI=1 keeps Playwright deterministic (workers=1, retries=1) and skips the
  # local globalSetup login attempt against a deployed desktop service.
  add_check "frontend: E2E mobile" \
    "cd $(printf '%q' "$FRONTEND_DIR") && CI=1 timeout -k 30s 15m npm run test:e2e -- --project=chromium-mobile"
  add_check "frontend: E2E fullstack" \
    "timeout -k 30s 15m $(printf '%q' "$ROOT_DIR/scripts/run_fullstack_e2e.sh") $(printf '%q' "$BUILD_DIR")"
fi

# ---- execute ---------------------------------------------------------------
if [ "${#CHECK_DESC[@]}" -eq 0 ]; then
  printf '[verify] nothing to check (mode=%s)\n' "$MODE"
  exit 0
fi

printf '[verify] mode=%s, %d checks\n' "$MODE" "${#CHECK_DESC[@]}"

FAIL=0
for i in "${!CHECK_DESC[@]}"; do
  desc="${CHECK_DESC[$i]}"
  cmd="${CHECK_CMD[$i]}"
  printf '[verify] %-44s' "$desc"
  if [ "$DRY_RUN" -eq 1 ]; then
    printf ' PLAN\n'
    continue
  fi
  start=$SECONDS
  if output="$(cd "$ROOT_DIR" && bash -c "$cmd" 2>&1)"; then
    printf ' PASS (%ss)\n' "$((SECONDS - start))"
  else
    rc=$?
    printf ' FAIL (%ss, exit=%s)\n' "$((SECONDS - start))" "$rc"
    printf '%s\n' "$output" | tail -n 30 | sed 's/^/       /'
    FAIL=$((FAIL + 1))
  fi
done

if [ "$DRY_RUN" -eq 1 ]; then
  printf '\n[verify] dry-run: %d checks planned\n' "${#CHECK_DESC[@]}"
  exit 0
fi

printf '\n[verify] %d checks, %d failed\n' "${#CHECK_DESC[@]}" "$FAIL"
[ "$FAIL" -eq 0 ]

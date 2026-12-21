#!/usr/bin/env bash
# scripts/verify.sh — unified local verification runner
#
# Modes:
#   --staged (default)  fast checks for files staged for commit (pre-commit hook default)
#   --all               full checks: CTest, coverage, both builds, isolated integration, E2E
#   --list              dry-run: print the planned checks without executing
#   --print-gates       print the repo-wide contract gates and exit (consumed by
#                       scripts/check_verify_ci_parity.sh to detect CI drift)
#
# Env:
#   MINEFOLIO_VERIFY_SKIP=1   bypass (used by the pre-commit hook escape hatch)
#   MINEFOLIO_VERIFY_BUILD_DIR  backend build dir for --all (default: backend/build-verify)
#
# NOTE (--all): the default build-verify dir is a plain out-of-source build that
# must be pre-configured before running --all, since fullstack E2E launches
# $BUILD_DIR/minefolio directly (an ASan build cannot start without LD_PRELOAD).
# Configure once with:
#   cmake -S backend -B backend/build-verify -G "Unix Makefiles" \
#     -DCMAKE_BUILD_TYPE=RelWithDebInfo -DMINEFOLIO_SANITIZE=OFF -DMINEFOLIO_COVERAGE=OFF
# or point at an existing configured dir via MINEFOLIO_VERIFY_BUILD_DIR.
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
用法: verify.sh [模式] [选项]

模式:
  --staged   只校验 staged 改动（默认，快检查）
  --all      全量校验（CTest、覆盖率、双端构建、隔离集成测试、E2E）
  --list     干跑，打印将执行的命令（可与 --all 组合）
  --print-gates  打印仓库级契约门禁清单后退出（供 check_verify_ci_parity.sh 使用）

选项:
  -q, --quiet    紧凑输出（成功仅打印 1 行汇总，失败保留尾部错误；支持 MINEFOLIO_QUIET=1）
  -v, --verbose  完整输出（覆盖 MINEFOLIO_QUIET=1）

环境变量:
  MINEFOLIO_QUIET=1                开启紧凑输出（默认 0，完整输出）
  MINEFOLIO_VERIFY_SKIP=1          跳过全部检查
  MINEFOLIO_VERIFY_BUILD_DIR=...   --all 时后端构建目录（默认 backend/build-verify；也用于 fullstack E2E）
                                   该目录需预先 cmake 配置为 plain 构建（无 ASan，fullstack E2E 直启服务），
                                   见脚本头部 NOTE(--all)
EOF
}

MODE="staged"
DRY_RUN=0
PRINT_GATES=0
QUIET="${MINEFOLIO_QUIET:-0}"
while [ "$#" -gt 0 ]; do
  case "$1" in
    --staged) MODE="staged"; shift ;;
    --all) MODE="all"; shift ;;
    --list) DRY_RUN=1; shift ;;
    --print-gates) PRINT_GATES=1; shift ;;
    -q|--quiet) QUIET=1; shift ;;
    -v|--verbose) QUIET=0; shift ;;
    -h|--help) usage; exit 0 ;;
    *) printf '[verify] ERROR: unknown argument: %s\n' "$1" >&2; exit 2 ;;
  esac
done

# Repo-wide contract gates. These are cheap (sub-second, python3 only) and must
# run in BOTH modes: they guard invariants that no amount of local testing can
# re-derive (CI manifest parity, flaky registry, line-limit ratchet, E2E spec
# coverage). Keeping them here — rather than only in CI preflight — is what
# stops a new gate from silently drifting out of the local runner.
CONTRACT_GATES=(
  check_db_contract.sh
  check_layering_contract.sh
  check_migration_versions.sh
  check_test_manifest.sh
  check_flaky_registry.sh
  check_e2e_manifest.sh
  check_e2e_route_coverage.sh
  check_line_limits.sh
  check_i18n_hardcoded_cn.sh
  check_openapi_contract.sh
  check_verify_ci_parity.sh
)

if [ "$PRINT_GATES" -eq 1 ]; then
  printf '%s\n' "${CONTRACT_GATES[@]}"
  exit 0
fi

if [ "${MINEFOLIO_VERIFY_SKIP:-0}" = "1" ] && [ "$DRY_RUN" -eq 0 ]; then
  [ "$QUIET" -eq 0 ] && printf '[verify] MINEFOLIO_VERIFY_SKIP=1 — skipped\n'
  exit 0
fi

export MINEFOLIO_QUIET="$QUIET"
CHILD_Q=""
[ "$QUIET" -eq 1 ] && CHILD_Q="-q "

declare -a CHECK_DESC=()
declare -a CHECK_CMD=()

add_check() { CHECK_DESC+=("$1"); CHECK_CMD+=("$2"); }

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

# Repo-wide contract gates run unconditionally in both modes. Line limits are
# enforced by check_line_limits.sh (ratchet baseline), NOT by an inline
# `< 800` threshold: the inline version flagged all 52 legacy baseline files
# and made `--all` fail unconditionally.
for gate in "${CONTRACT_GATES[@]}"; do
  add_check "contract: $gate" "$(printf '%q' "$ROOT_DIR/scripts/$gate")"
done

# ---- area-specific checks --------------------------------------------------
if [ "$FRONTEND_CHANGED" -eq 1 ] || [ "$MODE" = "all" ]; then
  add_check "frontend: lint" "cd $(printf '%q' "$FRONTEND_DIR") && npm run lint"
  add_check "frontend: format:check" "cd $(printf '%q' "$FRONTEND_DIR") && npm run format:check"
  add_check "frontend: typecheck" "cd $(printf '%q' "$FRONTEND_DIR") && npm run typecheck"
  add_check "frontend: unit tests" "cd $(printf '%q' "$FRONTEND_DIR") && npm test"
  if [ "$MODE" = "all" ]; then
    add_check "frontend: coverage gate" "cd $(printf '%q' "$FRONTEND_DIR") && npm run test:coverage"
    add_check "frontend: desktop coverage gate" "cd $(printf '%q' "$FRONTEND_DIR") && npm run test:coverage:desktop"
    add_check "frontend: desktop build" "cd $(printf '%q' "$FRONTEND_DIR") && npm run build"
    add_check "frontend: mobile build" "cd $(printf '%q' "$FRONTEND_DIR") && npm run build:mobile"
  fi
fi

if [ "$BACKEND_CHANGED" -eq 1 ] || [ "$MODE" = "all" ]; then
  # DB contract + migration versions are contract gates (see CONTRACT_GATES).
  if [ "$MODE" = "all" ]; then
    add_check "backend: isolated build" "$(printf '%q' "$RUNNER") ${CHILD_Q}build $(printf '%q' "$BUILD_DIR")"
    add_check "backend: isolated CTest" "$(printf '%q' "$RUNNER") ${CHILD_Q}unit $(printf '%q' "$BUILD_DIR")"
    add_check "backend: unit coverage gate" "$(printf '%q' "$ROOT_DIR/scripts/backend_coverage.sh")${CHILD_Q:+ -q}"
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
  add_check "backend: isolated integration" "$(printf '%q' "$RUNNER") ${CHILD_Q}integration $(printf '%q' "$BUILD_DIR")"
  # CI=1 keeps Playwright deterministic (workers=1, retries=1) and skips the
  # local globalSetup login attempt against a deployed desktop service.
  add_check "frontend: E2E mobile" \
    "cd $(printf '%q' "$FRONTEND_DIR") && CI=1 timeout -k 30s 15m npm run test:e2e -- --project=chromium-mobile"
  add_check "frontend: E2E fullstack" \
    "timeout -k 30s 15m $(printf '%q' "$ROOT_DIR/scripts/run_fullstack_e2e.sh") ${CHILD_Q}$(printf '%q' "$BUILD_DIR")"
fi

# ---- execute ---------------------------------------------------------------
if [ "${#CHECK_DESC[@]}" -eq 0 ]; then
  [ "$QUIET" -eq 0 ] && printf '[verify] nothing to check (mode=%s)\n' "$MODE"
  exit 0
fi

TOTAL_START=$SECONDS
if [ "$QUIET" -eq 0 ] || [ "$DRY_RUN" -eq 1 ]; then
  printf '[verify] mode=%s, %d checks\n' "$MODE" "${#CHECK_DESC[@]}"
fi

FAIL=0
for i in "${!CHECK_DESC[@]}"; do
  desc="${CHECK_DESC[$i]}"
  cmd="${CHECK_CMD[$i]}"
  if [ "$DRY_RUN" -eq 1 ]; then
    printf '[verify] %-44s PLAN\n' "$desc"
    continue
  fi
  [ "$QUIET" -eq 0 ] && printf '[verify] %-44s' "$desc"
  start=$SECONDS
  if output="$(cd "$ROOT_DIR" && bash -c "$cmd" 2>&1)"; then
    [ "$QUIET" -eq 0 ] && printf ' PASS (%ss)\n' "$((SECONDS - start))"
  else
    rc=$?
    if [ "$QUIET" -eq 1 ]; then
      printf '[verify] FAIL: %s (%ss, exit=%s)\n' "$desc" "$((SECONDS - start))" "$rc" >&2
      printf '%s\n' "$output" | tail -n 30 | sed 's/^/       /' >&2
    else
      printf ' FAIL (%ss, exit=%s)\n' "$((SECONDS - start))" "$rc"
      printf '%s\n' "$output" | tail -n 30 | sed 's/^/       /'
    fi
    FAIL=$((FAIL + 1))
  fi
done

if [ "$DRY_RUN" -eq 1 ]; then
  printf '\n[verify] dry-run: %d checks planned\n' "${#CHECK_DESC[@]}"
  exit 0
fi

TOTAL_DUR=$((SECONDS - TOTAL_START))
if [ "$QUIET" -eq 1 ]; then
  if [ "$FAIL" -eq 0 ]; then
    printf '[verify] PASS (mode=%s, %d checks, %ss)\n' "$MODE" "${#CHECK_DESC[@]}" "$TOTAL_DUR"
  else
    printf '[verify] FAIL (mode=%s, %d/%d failed, %ss)\n' "$MODE" "$FAIL" "${#CHECK_DESC[@]}" "$TOTAL_DUR" >&2
  fi
else
  printf '\n[verify] %d checks, %d failed\n' "${#CHECK_DESC[@]}" "$FAIL"
fi
[ "$FAIL" -eq 0 ]

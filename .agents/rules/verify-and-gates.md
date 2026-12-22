---
trigger: model_decision
description: "Use when running verification scripts, coverage gates, integration tests, local dev/build commands, or adding/modifying scripts/check_*.sh and CI preflight gates."
---

# Verification, Build Scripts & Coverage Gates

## Verification & Pre-Merge Gates

- **Fast staged verification**: `./scripts/verify.sh` (whitespace, repo-wide contract gates, lint/format/typecheck/unit tests for the touched area).
- **Final gate before merging to `main`/`master`**: clean full typecheck (`cd frontend && npx vue-tsc -b --force`) + `./scripts/verify.sh --all` (isolated build/CTest + backend coverage gate + canonical integration suites + mobile/fullstack E2E).
- **Quiet / verbose flags**: all verification and gate scripts (`verify.sh`, `check_*.sh`, `backend_coverage.sh`, `diff_coverage_gate.sh`, `coverage_run_meta.sh`, `run_fullstack_e2e.sh`, `test.sh`, `run_isolated.sh`) support `-q`/`--quiet` and `MINEFOLIO_QUIET=1` (overridden by `-v`/`--verbose`) for compact/silent output on pass while preserving full failure diagnostics on stderr.

## Contract Gates & CI Parity

- `scripts/verify.sh` enforces `CONTRACT_GATES` in both `--staged` and `--all` (DB/migration contracts, integration + E2E manifests, flaky registry, `<800`-line ratchet, local/CI gate parity). A gate that exists only in CI cannot fail locally.
- Before introducing a new `scripts/check_*.sh` script, first check whether the invariant can be merged into an existing gate to prevent gate sprawl across `CONTRACT_GATES` and CI `preflight`.
- When adding a standalone gate, update `CONTRACT_GATES` **and** the CI `preflight` job, then run `./scripts/check_verify_ci_parity.sh` — it fails on one-sided gates.

## Isolated Backend Build, Test & Dev Scripts

- Never run bare `cmake --build --parallel` or bare `ctest` locally. Always wrap with `run_isolated.sh` (cgroups v2 + ASan RSS cap; `-j 4` max if cgroups v2 unavailable):
  ```bash
  ./backend/tests/run_isolated.sh -q build backend/build-asan       # optional: --target <bin>
  ./backend/tests/run_isolated.sh -q unit backend/build-asan        # optional: -R <regex>
  ./backend/tests/run_isolated.sh -q integration backend/build-asan # full logs in /tmp/minefolio-*.log on fail
  ```
- **Common scripts**: `./scripts/dev.sh` (local `:8080` + `:5173`), `./scripts/build.sh -q` (Release build, compact output), `cd frontend && npm run check|lint|format:check|test|build|build:mobile`.
- **Integration test `curl`**: use `curl --data-binary @file` or heredoc for CSV (`-d` strips newlines).

## Coverage Gates (CI + Local)

- **Backend** (`-DMINEFOLIO_COVERAGE=ON`, local mirror `./scripts/backend_coverage.sh -q`): `lines≥40 / functions≥50 / branches≥29`; financial+ledger core: `lines≥75 / functions≥90 / branches≥60`.
- **Frontend**: `lines≥50 / functions≥42 / branches≥65 / statements≥50`.
- **Gateway** (`cd gateway && npm run test:coverage`): `lines≥80 / functions≥78 / branches≥75`.
- Add tests rather than lowering thresholds. Coverage must come from a clean run of the current commit: `npm run test:coverage` wipes `frontend/coverage` and stamps `coverage-run.json` with the commit SHA and a source fingerprint; `scripts/diff_coverage_gate.sh` rejects stale reports or reports from a different commit/source state.

# Repository Guidelines

Minefolio: self-hosted personal finance & investment tracker. Backend: C23 (`csilk`) with SQLite (3.35+) / PostgreSQL; Frontend: Vue 3 + TypeScript SPA; Mobile: Capacitor 6 + sql.js WASM (offline-first).

## Read On Demand (Do NOT Pre-Read Upfront)

Only read the guide matching the area you are modifying:

| When touching | Read |
|---|---|
| Locating modules / entry points | [`docs/CODE_MAP.md`](docs/CODE_MAP.md) (compact `<80`-line repo entry index) |
| `backend/**` | [`backend/AGENTS.md`](backend/AGENTS.md) |
| `frontend/**` | [`frontend/AGENTS.md`](frontend/AGENTS.md) |
| `deps/csilk/**` | [`deps/csilk/AGENTS.md`](deps/csilk/AGENTS.md) (**never read otherwise**) |
| Before `git commit` | [`CONTRIBUTING.md`](CONTRIBUTING.md) (commit format, scopes, pre-commit checklist) |
| Deep schema / AI / ops | [`docs/architecture.md`](docs/architecture.md) (1,314 lines — `quick_outline`/`batch_search` + ranged `read_file` only; never read whole file), [`docs/adr/`](docs/adr/), [`docs/ops/cli-tools.md`](docs/ops/cli-tools.md) |

## Build, Test & Verify

- **Fast verification & pre-merge gate**: `./scripts/verify.sh` (staged fast checks: whitespace, repo-wide contract gates, lint/format/typecheck/unit tests for the touched area) · **final gate before merging to `main`/`master`**: clean full typecheck (`cd frontend && npx vue-tsc -b --force`) + `./scripts/verify.sh --all` (full suite: isolated build/CTest + backend coverage gate + canonical integration suites + mobile/fullstack E2E). All verification and gate scripts (`verify.sh`, `check_*.sh`, `backend_coverage.sh`, `diff_coverage_gate.sh`, `coverage_run_meta.sh`, `run_fullstack_e2e.sh`, `test.sh`, `run_isolated.sh`) support `-q`/`--quiet` and `MINEFOLIO_QUIET=1` (overridden by `-v`/`--verbose`) for compact/silent output on pass while preserving full failure diagnostics on stderr.
- **Contract gates run in both modes**: `scripts/verify.sh` enforces `CONTRACT_GATES` in `--staged` and `--all` (DB/migration contracts, integration + E2E manifests, flaky registry, `<800`-line ratchet, local/CI gate parity). A gate that exists only in CI cannot fail locally. Before introducing a new `scripts/check_*.sh` script, first check whether the invariant can be merged into an existing gate to prevent gate sprawl across `CONTRACT_GATES` and CI `preflight`. When adding a standalone gate, update `CONTRACT_GATES` **and** the CI `preflight` job, then run `./scripts/check_verify_ci_parity.sh` — it fails on one-sided gates.
- **Backend build**: always out-of-source in `backend/build/` with `-G "Unix Makefiles"` (never Ninja — stale-dependency bugs; never in-source `cmake .`).
- **Mandatory local memory isolation**: never run bare `cmake --build --parallel` or bare `ctest` locally. Always wrap with `run_isolated.sh` (cgroups v2 + ASan RSS cap; `-j 4` max if cgroups v2 unavailable):
  ```bash
  ./backend/tests/run_isolated.sh -q build backend/build-asan       # optional: --target <bin>
  ./backend/tests/run_isolated.sh -q unit backend/build-asan        # optional: -R <regex>
  ./backend/tests/run_isolated.sh -q integration backend/build-asan # full logs in /tmp/minefolio-*.log on fail
  ```
- **Runtime env**: DB configured solely via `MINEFOLIO_DB_DRIVER` (`sqlite`/`postgres`) + `MINEFOLIO_DB_DSN` (`config/db.json` is ignored). `MINEFOLIO_JWT_SECRET` is mandatory in production (process exits if missing).
- **Scripts**: `./scripts/dev.sh` (local `:8080` + `:5173`), `./scripts/build.sh -q` (Release build, compact output), `cd frontend && npm run check|lint|format:check|test|build|build:mobile`.
- **Coverage gates (CI + local)**: backend (`-DMINEFOLIO_COVERAGE=ON`, local mirror `./scripts/backend_coverage.sh -q`) `lines≥40 / functions≥50 / branches≥29`, financial+ledger core `lines≥75 / functions≥90 / branches≥60`; frontend `lines≥50 / functions≥42 / branches≥65 / statements≥50`; gateway (`cd gateway && npm run test:coverage`) `lines≥80 / functions≥78 / branches≥75`. Add tests rather than lowering thresholds. Coverage must come from a clean run of the current commit: `npm run test:coverage` wipes `frontend/coverage` and stamps `coverage-run.json` with the commit SHA and a source fingerprint; `scripts/diff_coverage_gate.sh` rejects stale reports or reports from a different commit/source state.

## Universal Rules & Cross-Cutting Gotchas

- **File size limit**: handwritten files strictly `< 800` lines; split rather than appending past the limit (exempt: `components*.d.ts`, `auto-imports*.d.ts`, `frontend/src/types/openapi.generated.ts`, `frontend/src/db/generated/**`, SQL schema/migrations).
- **Password length**: `>= 6` chars enforced at all entry points.
- **Generated / auto-formatted churn**: `format_sources` in `backend/CMakeLists.txt` is an opt-in manual target (`cmake --build build --target format_sources`), so normal builds do not mutate tracked `backend/src/` files. `components*.d.ts` are gitignored generated artifacts (never hand-edit or force-add; regenerated locally by Vite).
- **Integration test `curl`**: use `curl --data-binary @file` or heredoc for CSV (`-d` strips newlines).
- **Commit discipline**: `type(scope): <emoji> subject` (lowercase imperative English; emoji matches type in [`CONTRIBUTING.md`](CONTRIBUTING.md)). One commit per task, verify first, explicit `git add <path>`, local commits only (never push unasked).

## Long-Term Architectural Constraints

- **Market/FX single-instance only**: both `exchange_rate_service.c` (`g_rates[]`) and `quote_indices.c` (`g_indices_cache`) cache state in process memory without cross-instance coordination; multi-replica deployment causes valuation and index-quote drift. Runtime detection is implemented via the `runtime_instances` lease table (`backend/src/infrastructure/database/instance_guard.{h,c}`, V069), `/healthz` (`instance_id`, `started_at`, `active_instances`, `multi_replica_detected`, `X-Minefolio-Instance-Id`), and optional hard-fail via `MINEFOLIO_SINGLE_INSTANCE_STRICT=1`.
- **Offline sync idempotency boundary**: `transactions`, `daily_expenses`, `accounts`, `assets`, `categories`, `tags`, and `transfers` offline creates all generate and persist a per-queue-item UUID `Idempotency-Key` (`sync:<table>:<uuid>`) from the initial online attempt through `SyncEngine.pushLocal()` retries and enforce server-side idempotency deduplication on `create`.

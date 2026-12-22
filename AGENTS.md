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

## Core Rules

- **Backend build & memory isolation**: always out-of-source in `backend/build/` with `-G "Unix Makefiles"` (never Ninja or in-source `cmake .`). Never run bare `cmake --build --parallel` or bare `ctest` locally — wrap with `./backend/tests/run_isolated.sh -q build|unit|integration backend/build-asan`.
- **Verification**: run `./scripts/verify.sh` before commits; before merging to `main`/`master`, run `cd frontend && npx vue-tsc -b --force` + `./scripts/verify.sh --all`. (Full gate/coverage/script details live in `.agents/rules/verify-and-gates.md`.)
- **File size limit**: handwritten files strictly `< 800` lines; split rather than appending past the limit (exempt: `components*.d.ts`, `auto-imports*.d.ts`, `frontend/src/types/openapi.generated.ts`, `frontend/src/db/generated/**`, SQL schema/migrations).
- **Password & runtime env**: password length `>= 6` chars at all entry points. DB configured solely via `MINEFOLIO_DB_DRIVER` (`sqlite`/`postgres`) + `MINEFOLIO_DB_DSN` (`config/db.json` ignored). `MINEFOLIO_JWT_SECRET` is mandatory in production (process exits if missing).
- **Generated files**: `format_sources` in `backend/CMakeLists.txt` is opt-in; `components*.d.ts` are gitignored generated artifacts (never hand-edit or force-add).
- **Commit discipline**: `type(scope): <emoji> subject` (lowercase imperative English; emoji matches [`CONTRIBUTING.md`](CONTRIBUTING.md)). One commit per task, verify first, explicit `git add <path>`, local commits only (never push unasked).

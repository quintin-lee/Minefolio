# Minefolio Code Map

> Compact entry-point index for fast navigation. Keep under 80 lines.
> Search tip: always scope `glob` queries to `backend/src`, `frontend/src`, `gateway`, `desktop`, or `scripts`.

## Backend (`backend/`)

- **Entry & HTTP wiring**: `backend/src/main.c` → `interfaces/http/server_bootstrap.c` → `interfaces/http/controllers/*_controller.{c,h}`
- **Middlewares**: `backend/src/middlewares/` — `jwt_middleware.c`, `csrf_middleware.c`, `cors_middleware.c`, `rate_limit.c`, `payload_crypto_middleware.c`, `gateway_auth.c`, `openapi_spec_middleware.c`
- **DDD layers (26 domains)**:
  - `backend/src/domain/<domain>/` — pure C models & repository contracts (`account`, `ai`, `asset`, `auth`, `budget`, `cashflow`, `category`, `daily_expense`, `dca`, `file`, `holding_import`, `import_export`, `insight`, `ledger`, `market`, `mcp`, `notification`, `portfolio`, `recurring`, `report`, `scheduler`, `skill`, `sync`, `tag`, `task`, `transaction`, `transfer`)
  - `backend/src/application/<domain>/` — use-case orchestration (takes `void* pool`, zero naked SQL)
  - `backend/src/infrastructure/repositories/*_repo_impl.{c,h}` — SQLite/Postgres SQL implementations; DB backup in `infrastructure/database/db_backup.c`
  - `backend/src/dtos/{request,response}.h` — shared HTTP DTO helpers
- **Financial, Ledger & Scheduler Core (`backend/src/core/`)**:
  - `core/financial/` — `decimal.{c,h}`, `money.{c,h}`, `currency.{c,h}`, `amortization.{c,h}`, `analytics.{c,h}`
  - `core/ledger/` — `ledger_engine*.c`, `ledger_math.c`, `ledger_rebuild.c` (owns `ledger_snapshots`)
  - `core/scheduler/` — `scheduler_engine.c`, `scheduler_job_runner.c`, `scheduler_worker_pool.c`, `cron_parser.c`
- **Shared plumbing (`backend/src/common/`)**: `db.{c,h}`, `sql_builder.{c,h}`, `balance.{c,h}`, `tx_types.{c,h}`, `response.h`, `request_body.{c,h}`, `sse.{c,h}`, `sse_async.{c,h}`, `jwt.{c,h}`, `token_version_cache.{c,h}`, `http_safety.{c,h}`, `user_purge*.c`
- **AI Runtime & Services (`backend/src/services/`)**:
  - `services/ai/{runtime,policy,model,tools,memory,trace,workflow,workflows}/` + `services/ai/ai_news_service.c`
  - `services/ai_service.c`, `ai_sse_bridge.c`, `ai_tools.c`, `ai_workflow_service.c`, `file_parser.c`, `export_service.c`
- **Config, Schema, CLI & Tests**:
  - `backend/src/config/{db_config,key_manager,secret}.c`
  - `backend/sql/migrations/{sqlite,postgres}/V*__*.sql`
  - `backend/tools/{delete-user,reset-password}.c`
  - `backend/tests/` (`run_isolated.sh` — mandatory local memory-isolated build/CTest/integration runner)

## Frontend (`frontend/src/`)

- **Entries & Routers**: Desktop `main.ts` + `router/index.ts` + `views/` (`Layout.vue`, `Dashboard.vue`, `Assets.vue`, `Holdings.vue`, `Chat.vue`, `Market.vue`, ...) · Mobile `main-mobile.ts` + `router/mobile.ts` + `views-mobile/` (`MobileLayout.vue`, `*Mobile.vue`)
- **API & Transport**: `api/<domain>.ts` → `utils/http.ts` (`utils/payload-crypto.ts`, `utils/offline-http.ts`, `utils/server-url.ts`); AI SSE in `api/ai.ts` & `api/ai-stream.ts`
- **Pinia Stores (`stores/`)**: `auth.ts`, `category.ts`, `chat.ts`, `chat-stream.ts`, `copilot.ts`, `display-settings.ts`, `ledger.ts`, `market.ts`, `notification.ts`, `sync.ts`, `theme.ts`
- **Mobile Offline DB & Sync**: `db/{local,schema,idb-store}.ts` + `db/generated/` (sql.js WASM) · `sync/{SyncEngine,pull,remap,idempotency,helpers,types}.ts`
- **UI, Logic & i18n**: `components/` (71 shared components), `composables/` (page & chat composables), `utils/{format,fx,investment-cost,transaction-payload,transaction-types}.ts`, `types/{index,core,market,ai-system,mobile,planning,scheduler}.ts`, `locales/{zh-CN,en-US}/`
- **Tests**: `frontend/tests/` (Vitest unit & contract specs) · `frontend/e2e/` (Playwright desktop/mobile E2E)

## Gateway, Desktop & Scripts

- **IM Gateway (`gateway/`)**: `index.js`, `cli.js`, `ilink-server.js`, `ilink/`, `adapters/{onebot,onebot-server,wechaty}.js`, `lib/media.js`, `tests/`
- **Desktop Wrappers**: Linux GTK3 `desktop/src/{main,embedded_server,window_gtk3,desktop_config,setup_page}.c` · Windows Win32 `desktop-win/src/{main,window_win32,config,setup_page}.cpp`
- **Verification & Tooling (`scripts/`)**: `verify.sh` (staged fast checks & `--all`), `check_*.sh` (DB/layering/migration/manifest/line-limit/i18n/OpenAPI/CI-parity gates), `backend_coverage.sh`, `diff_coverage_gate.sh`, `dev.sh`, `build.sh`, `build-desktop.sh`, `generate_openapi_{json,types}.py`

## Architecture Doc Index (`docs/architecture.md`, 1,314 lines — read by range only)

- `§0–1` Overview & Topology (`L9-144`) · `§2` Backend DDD (`L145-365`) · `§3` Schema (`L366-478`) · `§4` Data Flows (`L479-770`)
- `§5` Frontend & Mobile (`L771-868`) · `§6` Security (`L869-968`) · `§7` Deploy & Build (`L969-1120`) · `§8–11` Choices/SLO/Appendix (`L1121-1314`)

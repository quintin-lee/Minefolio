# Changelog

All notable changes to Minefolio will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

---

## [1.6.6] - 2026-12-28
### Fixed
- **Auth & RBAC**: Blocked cross-ledger asset mutation and RBAC bypass in daily expenses, enforced ledger/account RBAC on optimistic lock conflict payloads, prevented 2FA setup overwrite and revoked mobile refresh tokens on enable, failed closed when password updates affect zero rows, preserved OAuth state and submit state in callback, switched to locked RSA decrypt in setup with guarded JWK modulus buffer, hardened SSRF host validation and restricted the im_bind JWT allowlist, and read the mobile biometric refresh token via SecureStorage.
- **Core & Concurrency**: Released the async task manager mutex before blocking DB IO, fixed the SQL builder race, UTF-8 truncation, SSE framing, and backup path, deferred async SSE token release until channel refcount hits zero, handled async SSE dispatch failure and restored the async flag on submit error, hardened payload crypto against replay eviction and empty-body bypass, aligned crypto error codes and enforced required-mode response encryption, serialized DB backup creation, hardened SSRF resolve and gateway auth, resolved the AI lock-inversion deadlock and non-atomic cancel flags, checked decimal error codes in financial helpers, and authenticated headers on bodyless encrypted requests via x-enc-auth.
- **Dual-DB & Rollback**: Hardened user_purge commit rollback and the PostgreSQL aborted-transaction probe, and fixed dual-DB SQL in import rules, market sources, transfer, and sync redaction.
- **Transactions & Assets**: Attributed the shared-ledger daily PnL rebuild to the asset owner, fixed the inverted recurring category check and validated category ownership, guarded DCA confirm and skip with an atomic pending status check, scoped the legacy transfer fallback, and treated null-ledger categories as valid personal scope in the repo exists check.
- **Market Data**: Enforced write permission on market backfill, capped query bounds, waited for in-flight scheduler events on stop, and invalidated snapshots on NAV backfill.
- **Mobile Offline Sync**: Fixed offline sync self-conflict, false pull conflict, and biometric wipe, aligned mobile edit payloads, offline FX summaries, tags, and ledger scope, and prevented sync remap unique deadlock, transfer double-spend, and concurrent DB init.
- **Frontend Lifecycle**: Added async sequence guards, fixed mobile keyword pagination, report ECharts remount lifecycle, category loading, and reset per-account stores before the logout network call.
- **Desktop**: Fixed the win32 WebView2 handler and callback UAF, hardened desktop IPC, aligned fortify flags, and guarded UTF-8 config paths and navigation.
- **Server & Deployment**: Prevented OneBot queue starvation and ILINK orphan shutdown, removed the public 172.39.0.0/16 range from nginx ACLs, hardened proxy headers, raised max_body_size to 25m, guarded the shutdown race, and fixed the SPA static prefix.
### Build
- Restricted `-D_FORTIFY_SOURCE` to optimized non-coverage builds.
### Tests
- Aligned crypto error key and ledger expense category tests.

## [1.6.5] - 2026-12-22

### Added
- **AI Tool Router & Memory Recall**: Added data-driven keyword rules to the AI tool router and improved CJK memory-token recall via trigram fallback with wider stems.
- **Transfer Idempotency**: Added server-side `Idempotency-Key` dedup to transfer create.
- **Mobile Transfer Records**: Supported transfer records in the quick sheet and transactions view.
- **Transactions Cascader**: Switched transaction entry to an account-category-asset cascader.
- **Multi-Replica Safety**: Added multi-replica startup probe and healthz instance guard.

### Fixed
- **Mobile Offline Transfers**: Routed offline transfers through the transfers endpoint and aligned transfer currency fallback with `ExpenseQuickSheet`.
- **CI Release Bundles**: Included CTest tool binaries in release/asan bundles.

### Refactored
- **Shared AI Rate-Limit Component**: Extracted the duplicated per-user LRU rate limiter in `policy.c` and `mcp_bridge.c` into a shared `ai_rate_limit_t` component with an explicit responsibility boundary (global AI policy vs MCP-specific `MINEFOLIO_MCP_RATE_PER_MIN`).
- **Frontend Audit-Batch Specs**: Split audit-batch specs into per-module themed suites.
- **Server Shutdown & Large Files**: Hardened server shutdown and port parsing and split large files.
- **Market Drivers**: Replaced hardcoded drivers with a dynamic registry.
- **Decimal Backend**: Added a portable 2x64-bit fallback backend for 128-bit decimal.

### Tests
- **MCP Rate-Limit Wiring**: Wired an end-to-end `mcp_rate_limited` assertion for `MINEFOLIO_MCP_RATE_PER_MIN` in `test_policy_mcp_risk`.
- **Coverage Expansion**: Added transfer idempotency, mobile layout and dashboard coverage tests, whitebox unit tests for `migrateLegacyPositiveTempIds` and the sync entity-ref remap engine, and unit tests for budget/file rules and tag/file import repos.

### Documentation
- Split always-on `AGENTS.md` into on-demand rules.

### Build & CI
- Extracted the `minefolio_domain` target for domain unit tests and modularized backend CMake config with an enforced CMake line limit.
- Added a desktop-specific frontend coverage gate to local and CI runs, deduplicated CI deps with CMake/ccache caching and split build/test jobs, and enabled PR-level ASan integration tests in the sanitizers workflow.

---

## [1.6.4] - 2026-12-21

### Added
- **Unified IM Bookkeeping Proposals, Receipt OCR Drafts & Dual-Channel Confirmation (`V067`)**:
  - Generalized `im_pending_actions` across QQ (OneBot v11) and WeChat (iLink) (`V067__im_pending_actions_v2.sql` in SQLite & PostgreSQL) with opt-in per-binding capability (`readonly` / `query+confirm` via `PUT /api/im/bindings/capability`), multi-proposal capture (`propose_daily_expense`, `propose_transfer`, `propose_transaction`, up to 5 drafts/turn) preserving ADR-006 decimal strings, and atomic confirm/cancel APIs (`/api/im/pending-actions*`, `确认`/`取消`/`待确认`).
  - Added IM receipt/payment-screenshot OCR-to-draft pipeline (`im_bot_ocr_usecases.c`) reusing `receipt_scan_extract_structured()` with strict Base64 JPEG/PNG/WebP `<= 4 MiB` + magic-byte validation, SSRF-safe media fetching & iLink AES-128-ECB image decryption in `gateway/` (`gateway/lib/media.js`), and `MINEFOLIO_GATEWAY_TOKEN` (`X-Gateway-Token`) binding-route auth (`/api/gateway/im/bindings/*`).
  - Added IM Pending Drafts queue (`ImPendingActionsPanel.vue`), field-override review drawer (`ImPendingEditDrawer.vue`), per-binding capability switches (`ImBotSettings.vue` / `SettingsMobile.vue`), and `minefolio://im-pending?code=<8-CHAR>` deep-link routing on desktop and mobile.
- **Desktop Install/Runtime CI Verification & Developer Ergonomics**: Added Linux and Windows desktop install/runtime smoke checks in CI, compact `docs/CODE_MAP.md` entry index, quiet mode (`-q`) across build/test/isolated-runner scripts, and `post-merge`/`post-checkout` hook installers.

### Performance
- **Cold-Load Speedup, Parallel Quote Search & Unified Skeletons**: Accelerated cold-start loading, parallelized `/api/market/search` upstream requests, and unified loading skeleton states to eliminate stale cached-value flashes before fresh data loads.

### Fixed
- **Auth, Crypto & Gateway SSRF Hardening**: Hardened OAuth `state`/PKCE/`nonce` checks, encrypted persistent 2FA storage, added dummy bcrypt login timing guard, hardened gateway media SSRF / pinned redirect / iLink auth isolation, tightened frontend network error detection, and guarded crypto key cache.
- **AI Runtime, Market Pulse Streaming & Scheduler Reliability**: Honored explicit AI provider driver in embedding local/SSRF checks, classified `cmodel` timeouts and honored runtime `timeout_ms`, hardened market pulse SSE streaming/timeouts/worker recovery and frontend polling resume, removed duplicate DCA/AI news triggers, bounded scheduler worker queue and stop/bootstrap lifecycle, and added periodic pruning of expired scheduler job run logs.
- **Trading Guards, Search Decoding & Frontend Privacy/Localization**: Decoded Unicode escapes in market search results, bounded portfolio/HHI concentration ratios, added buy-overdraft balance validation, localized transaction type labels on the asset detail view, and redacted hidden amount text from the DOM and screen readers rather than relying solely on visual blur.
- **Mobile Offline Sync Temp-ID & Error Handling**: Unified negative temporary IDs and paused offline sync cleanly on transient errors.

### Refactored
- **Typed Backend DB Pool, Typed SQL Params & File-Size Modularization**: Replaced `void*` DB pool parameters with typed `csilk_db_pool_t*` across application/repository layers, added typed SQL parameter helpers with compiler-enforced `MINEFOLIO_STRICT_DB_JSON` guards, and split near-800-line backend (`server_bootstrap.c`, `market_controller.c`, etc.) and frontend AI/chat/receipt files while unifying the transfers API.
- **Declarative Mobile Sync Table Registry & Per-Table Recovery Cursors**: Replaced duplicated per-table FK/payload remap logic with a declarative sync table registry (`frontend/src/sync/registry.ts`) and 3-tier per-table discard recovery + incremental cursors (`frontend/src/sync/recovery.ts`).

---

## [1.6.3] - 2026-12-16

### Added
- **csilk v2.0.3 + csilk-ai + cmod Stack Upgrade**: Upgraded backend runtime to `csilk v2.0.3` with `csilk-ai`, `cmod`, and full `csilk_workflow` / `csilk_raft` / `csilk_vector` integration; localized `csv`, `bcrypt`, and `totp` modules; migrated accessors to `csilk_ctx_*` and updated Dockerfile pre-fetch.
- **Explicit AI Provider Driver Selection**: Added persisted explicit AI provider driver configuration (`openai` / `anthropic` / `ollama` + auto reset contract) across backend settings, probe endpoint, and frontend AI settings UI.
- **Expanded CI, Layering & Fullstack E2E Gates**: Added backend layering contract gate, hardened `<800`-line limit enforcement, full 18-route desktop E2E coverage (including auth redirect, 404 fallback, and iLink), and iOS plist configuration + simulator smoke verification.

### Fixed
- **Ledger & Asset Management Infrastructure Hardening (`V066`)**:
  - Hardened fixed-point decimal parsing/multiplication, amortization heap safety, ledger rebuild & balance hooks, and PostgreSQL `25P02` transaction commit safety.
  - Closed shared-ledger RBAC & removed-member creator bypasses, transfer/holding-import/rebuild/delete isolation, reconcile duplicate-asset & ledger lifecycle guards, and preserved cash `transfer_out` and deleted-asset audit log contracts.
  - Unified FX manual-override precedence (`manual=1 > exchange_rate_history > seed`), account/portfolio valuation math, and added dual-dialect `V066` hot-path composite indexes.
- **Offline Sync & Frontend Data Integrity**: Added parent temp-ID dependency deferral in `SyncEngine`, multi-server/2FA local DB isolation, `updated_at` local SQLite column migration, `server_time` cursor capture, explicit edit-payload clearing on `PUT /api/transactions`, SWR race guards, and offline mobile dashboard summaries.
- **AI Runtime, Security, Memory & Chat Reliability**: Hardened worker concurrency/shutdown & cross-thread curl/SSE cancellation, blocked prompt-injection external image leakage, fixed `http_safety` endianness & fail-closed same-origin checks, enforced `ratio_only` MCP/local-host gates, fixed subscription/JSON UAF & buffer issues, and hardened desktop/mobile chat SSE streaming, Mermaid SVG sanitization, and session routing.
- **Mobile Biometric Auth Lifecycle**: Preserved biometric credentials across 401 token expiry and revoked them cleanly on logout.

### Refactored
- **AI & Skill Modularization**: Split oversized backend AI modules, skill usecases, and `ChatMobile.vue` cleanly below the 800-line repository limit; removed temporary workflow stubs and untracked generated `components*.d.ts` files.

---

## [1.6.2] - 2026-12-14

### Added
- **Mobile Biometric Login & Device-Bound Refresh Tokens (`V065`)**: Added Capacitor biometric authentication + Keychain/Keystore storage, 30-day rotating device-bound refresh tokens (`/api/auth/mobile/biometric/{register,revoke}`, `/api/auth/mobile/refresh`), and aligned PC/Web JWT TTL to 24 hours (`86400s`).
- **Yearly/Custom Budget Periods & Real-Time Overspend Alerts**: Added yearly and custom budget period support alongside real-time overspend threshold alerts.
- **Market Source Management & CoinGecko Driver**: Added CoinGecko market data driver, market source CRUD/toggle APIs, and OpenAPI schema coverage.
- **Import Rule Engine Enhancements**: Added regex/exact matching, amount range filters, and automatic tag binding to import rules.
- **Price Direction Preference Toggle**: Added persisted red-up / green-up price direction preference (`data-price-direction`) with dynamic ECharts re-rendering.
- **Recurring Bills, Subscriptions & Loan/Installment Amortization Engine (`V059`, Milestone M1)**:
  - **128-bit Amortization Core (`core/financial/amortization.{h,c}`)**: Added integer-scaled fixed-point repayment calculators supporting `equal_installment` (等额本息), `equal_principal` (等额本金), `interest_only` (先息后本), and `fixed_fee_installment` (分期本金 + 固定费率), plus calendar due-date stepping (`weekly`, `biweekly`, `monthly`, `quarterly`, `semi_annual`, `annual`) and stock-loan `completed_periods` progress derivation.
  - **Dual-Dialect Schema & Domain (`V059__recurring_bills_and_amortization.sql`, `domain/recurring/`, `infrastructure/repositories/recurring_*`)**: Added `recurring_bills` and `recurring_bill_occurrences` tables (57 total tables across SQLite & PostgreSQL), idempotent creation/execution guards, user-purge cascading/transfer wiring, and explicit `remaining_principal` stock-loan override support alongside `credit_card_bill` (`auto_post=false` + positive debt suggested payment).
  - **Atomic Posting, Scheduler & HTTP API (`application/recurring/`, `recurring_bill_controller.{h,c}`)**: Implemented savepoint-isolated double-entry posting (`transfer_usecase_create` for liability payments + `daily_expense_usecase_create` for interest/fees/subscriptions), built-in `recurring_bill_tick` scheduler job, 10 `/api/recurring-bills*` endpoints, bidirectional `GET /api/cashflow/calendar` (`include_outflows`, `horizon_days`, `outflow_projected_total`, `net_projected_total`, `shortfall_warnings`), OpenAPI 3.1.0 + generated TS types, and `test_recurring_bills.sh`.
  - **AI Copilot & 7-Day Shortfall Proactive Insight (`recurring_tool.c`, `insight_recurring_detector.c`)**: Added `get_recurring_bills`, `propose_recurring_bill`, and `confirm_proposed_recurring_bill` (`internal_only`) AI tools with `mask_balance` redaction, plus a 7-day funding shortfall insight detector (`recurring_balance_shortfall`).
  - **Desktop & Mobile UI (`RecurringBillsTab.vue`, `CashflowCalendar.vue`, `PlansMobile.vue`)**: Added recurring bills & amortization preview tab/dialogs on desktop and mobile with full `zh-CN`/`en-US` i18n, bidirectional cashflow calendar markers and 30/90-day shortfall banners, and `frontend/tests/recurring-bills.spec.ts`.
- **Desktop AI Settings Localization (`frontend/src/locales/*/settingsAi.ts`)**: Localized all 6 desktop AI settings components (`AiConfigSettings`, `AiMcpManager`, `AiMemoryManager`, `AiMemoryStatsModal`, `AiNewsSettings`, `AiSkillManager`), extracted `useAiMemoryIo.ts` composable (`< 800` lines), and cleared `scripts/i18n_hardcoded_cn_baseline.json` to `{}` (`0` exemptions).
- **Mobile SyncEngine UUID Idempotency Closure (`frontend/src/sync/`)**: Added `sync_queue.idempotency_key` schema/migration (`sync:<table>:<uuid>`) and lazy backfill so ledger writes (`transactions`, `daily_expenses`) preserve one stable `Idempotency-Key` from online `http.request` through offline retry cycles; added `Idempotency-Key` to backend CORS allowed headers (`cors_middleware.c`).
- **Native Multi-Source Bill Importers & Structured Dedup (`POST /api/import/preview-dedup`, `POST /api/import/commit`)**: Added zero-dependency frontend parsers for **Alipay**, **WeChat Pay**, mainstream brokers (**IBKR Activity & Flex / Futu / Eastmoney**), **OFX (1.x SGML & 2.x XML)**, **Beancount**, and **Custom CSV Column Mapping** with reusable `localStorage` presets and UTF-8 BOM / GB18030 auto-decoding, paired with a 3-step `SmartBillImportDialog` wizard and backend DB + in-batch deduplication (`bill_import_usecases.c`, `import_helpers.c`).
- **Account Balance Reconciliation Mode (`POST /api/accounts/:id/reconcile/preview`, `/commit`)**: Added account balance reconciliation preview & atomic calibration flow with liability sign-flip handling, investment-asset guard, RBAC write + `is_balance_masked` checks, `batch_id` idempotency, and `AccountReconcileDialog.vue`.
- **Linux Desktop Local/Remote Dual-Mode (`desktop/`)**: Aligned Linux GTK3 + WebKitGTK desktop shell with Windows thin client UX by adding `desktop.ini` config persistence (`desktop_config.{h,c}`), embedded dual-mode HTML setup/offline pages (`setup_page.{h,c}`), `--local` / `--url` / `--config` / `--reset-server` CLI flags, `MINEFOLIO_SERVER_URL`, tray switcher item, and `Ctrl+Shift+S` mode switcher.

### Refactored
- **Frontend `src`-Wide Strict `no-explicit-any` Enforcement (`frontend/eslint.config.js`)**: Eliminated all explicit `any` across `composables/`, `views/`, `views-mobile/`, `components/`, and `icons/phosphor.ts`, and enabled `@typescript-eslint/no-explicit-any: 'error'` across all `src/**/*.{ts,tsx,mts,cts,vue}` (`0` errors/warnings, 100% OpenAPI coverage across all 33 API modules).
- **Fixed-Point `decimal_t` `fx_rate_to_cny` Closure (`common/balance*`, `core/ledger/*`, `application/transfer/usecases.c`)**: Added `balance_convert_price_fx_at_dec`, `balance_apply_delta_m_fx_at_dec`, and `apply_position_fc_dated_dec` (keeping `double` wrappers for external callers), switched internal ledger/transfer FX propagation to `decimal_t` with 8-decimal persistence, and verified with `test_financial_precision_edge.c`.
- **Line-Limit Baseline Cleared (53 → 0 legacy entries)**: Split `frontend/src/sync/SyncEngine.ts`, `backend/src/services/import_helpers.{h,c}`, 5 oversized backend application modules, and `frontend/src/types/index.ts` cleanly below 800 lines, bringing `scripts/line-limit-baseline.txt` to `0` exemptions.

### Fixed
- **Ledger Reversal Stamped FX Readback (`common/ledger_utils.c`)**: Added `CAST(fx_rate_to_cny AS TEXT) AS fx_rate_to_cny` to `tx_get_old()` so `ledger_reverse_tx()` uses the exact stamped historical rate rather than re-resolving potentially mutated exchange-rate history.

### Docs
- **v1.7 Architecture & Documentation Sync**: Updated `README.md`, `docs/architecture.md`, and `CHANGELOG.md` to reflect `V001`~`V059` migrations (57 core tables), 37 controllers, 40 repositories, 34 typed frontend API modules, 131 CTest suites, ADR-006 decimal-string entry closure, and v1.7 quality milestones.

---

## [1.6.1] - 2026-12-06

### Added
- **Linux Desktop Client**: GTK3 + WebKitGTK native desktop shell with embedded backend + Vue SPA, packaged as single-file AppImage via `scripts/build-desktop.sh`.
- **Windows Desktop Client**: Win32 + Edge WebView2 thin client shell with Inno Setup installer and portable zip packaging; cross-platform config and setup page.
- **CI Packaging & Release Assets**: Linux AppImage and Windows desktop zip/installer built in CI and attached to GitHub Releases.

### Changed
- **Embedded Server Bootstrap**: extracted reusable bootstrap from `main` for desktop clients.

### Fixed
- **Windows WebView2 Headers**: header include fixes for the Win32 WebView2 client.
- **Linux AppImage CMake Install Component**: packaging component fixes.
- **Desktop SPA Keep-Alive**: SPA files served synchronously to preserve HTTP keep-alive.

### Tests
- Unit and embedded-server tests for the Linux desktop client.

### Version Bump
- Synchronized version to `1.6.1` across backend, frontend, Windows desktop resources, Compose manifests, and documentation.

---

## [1.6.0] - 2026-12-06

### Added
- **Full-API Hybrid Payload Encryption**: RSA-OAEP encrypted payload channel with per-frame AES-GCM SSE streaming (backend middleware + axios client + pure-TS `aes-gcm` module); TLS 1.3 template, Android cleartext ban, and end-to-end encryption E2E.
- **UI/UX Refresh (Private-Wealth Editorial Theme)**: warm editorial tokens, local fonts, gold logo, login page framed centerpiece, card grid skeletons, unified `EmptyState`, route transition & count-up animations; mobile EmptyState/skeletons/tabular mono numerals aligned.
- **Contract Gates & Coverage Provenance**: local `verify.sh` now enforces the full `CONTRACT_GATES` set (DB/migration contracts, E2E manifests, flaky registry, <800-line ratchet, local/CI parity); coverage runs stamped with commit SHA + source fingerprint; `diff_coverage_gate.sh` rejects stale reports.

### Changed
- **Frontend Node 20 → 22** to match gateway job; public-key fetch timeout added and mocked in `http` test.
- **PageHeader / View Refactors**: dropped duplicate desktop page headers on AI, system, and core finance views; titleless mode in `PageHeader`; build bundles moved to `/static` so `/assets` routes survive refresh.
- **Core API Request Parsing**: all API request body parsing routed through `mf_bind_json`.
- **Core Coverage**: closed 10 uncovered functions in financial core with unit tests.
- **Documentation**: verified/coverage/flaky policies documented; `docs/architecture.md` version header synced to `v1.6.0`.
- **Version Bump**: Synchronized version to `1.6.0` across backend, frontend, Android (`versionCode` 10 → 11), Compose manifests, tests, and documentation.

### Fixed
- **Coverage Gate Node 22 Compatibility**: format reporter and Node-version gate now pass on Node 22.
- **Flaky Test Retries**: flaky tests in CI retried and tracked in flaky registry; orphan/unexecuted Playwright specs guarded.

---

## [1.5.1] - 2026-11-30

### Added
- **Default Income/Expense Tags (`V041`, `backend/sql/migrations/{sqlite,postgres}/V041__default_tag_seed_state.sql`)**: New users now receive 20 built-in tags with preset colors (v1: 固定支出/可报销/订阅/家庭/个人/人情/大额/一次性; v2: 必需品/改善型/冲动消费/待核对/分摊AA/工作相关/旅行度假/医疗健康/学习成长/宠物/礼物/退款). Added `tag_seed_state` and `tag_usecase_seed_defaults()` with idempotent lazy hooks on registration/setup/admin user creation, OAuth new-user creation, `auth_usecase_login()`, `GET /api/tags` and `GET /api/tags/suggestions`. Existing user tags with the same name are reused via `UNIQUE(user_id, name)` and never overwritten.
- **Desktop Tag Management (`frontend/src/views/Categories.vue`)**: Added a top-level 分类/标签 section switch with a paginated tag table, color preview, and full CRUD dialog backed by `el-color-picker`, matching the existing mobile `CategoryManageMobile.vue` + `TagSheet.vue` parity.
- **Embedded Context Copilot**: Added a global CopilotSidebar shell with keyboard shortcuts, page-context injection into the chat loop and traces, allowlisted `minefolio://` deep-links, a typed `minefolio:data-updated` refresh bus, and compact chat message mode across Dashboard, Holdings, AssetDetail, DailyExpenses, Reports, and Transactions.
- **Proactive Financial Insights (`V043`)**: Added five insight detectors with RBAC filtering, HTTP routes, a scheduler daily digest hook, a `ProactiveInsightsCard` dashboard mount, and dismiss/push-preference state tables.
- **Persistent AI Memory & Budgets (`V044`)**: Added long-term personal financial memory with prompt-injection defenses plus a budgets backend, an AI memory manager UI, undo pill, and Diff/danger ActionCards.
- **Standalone User Deletion CLI**: Added a `delete-user` binary with dry-run, backup, and ledger transfer backed by a unified `mf_user_purge` inspect/transfer/cascade engine, then routed admin cascade delete through it.
- **Expanded AI Tool Loop**: Completed update/delete, asset, budget, and DCA write tools, plus a `ratio_only` privacy mode that strips real amounts and shares only quantities.

### Changed
- **Versioned Tag Seed (`V042__tag_seed_version.sql`)**: `tag_seed_state` gained `seed_version INTEGER NOT NULL DEFAULT 1`. `mf_tag_repo_is_seeded()` was replaced by `mf_tag_repo_seed_version()` and `mf_tag_repo_mark_seeded(pool, user_id, version)`. Seeding is now incremental: version 0 seeds all 20 tags, version 1 seeds only the 12 v2 delta and upgrades to 2, version >= 2 is a no-op — so a deleted or renamed v1 default tag is never rebuilt.
- **Migration Range**: Schema is now `V001`~`V045` (45 versioned scripts per dialect; 50 persistent tables counted across the PostgreSQL baseline and migrations. The SQLite dialect has 52 `CREATE TABLE` statements because two are rename intermediates: `ai_news_reports_v2` and `transfers_new`).
- **Admin-Only Database Backup Settings (`frontend/src/views/Settings.vue`)**: The 数据灾备 tab is now gated behind `auth.isAdmin` alongside 用户管理. `ADMIN_TABS` also guards deep links (`?tab=backup` / `?tab=users` fall back to `profile` for non-admins), and an `auth.isAdmin` watcher resets the active tab when the admin role is revoked so no hidden tab can render a blank pane. All four `/api/system/backup/*` endpoints were already admin-only via `require_admin_actor()` (code `2001` for non-admins); added integration assertions to lock that contract.
- **Unified Parameterized SQL Builder**: Migrated 31 repositories to `mf_sql_builder_t` for dynamic `WHERE`/`IN`/`UPDATE SET` clauses and added a static DB contract gate that rejects legacy dynamic SQL macros across repository, service, and ledger-core code.
- **Modularity & Frontend Tooling**: Split large views, stores, AI tools, and C modules to keep every handwritten file under 800 lines; added ESLint 9 flat config and a Prettier baseline wired into CI.
- **Version Bump**: Synchronized version to `1.5.1` across backend, frontend, Android (`versionCode` 9 → 10), Compose manifests, tests, and documentation.

### Fixed
- **iLink Push Reliability**: Added non-blocking long-poll wakeup, context-refresh unlock, 23h context TTL, and realtime insight alerts; fixed the iLink heartbeat race and retried outbox pushes.
- **Dashboard Layout**: Balanced the bento grid, pinned chart heights and canvases against resize feedback loops, added a responsive pie legend, and pinned pagination outside scroll containers in list views.
- **Chat Tool Meta & Privacy**: Aligned `confirm_proposed_*_expense` tool names and switched the `ratio_only` write list to tool attributes instead of a hardcoded allowlist.
- **Tag Sync & Mobile**: Fixed expense tag loading/creation/object payload and offline sync remapping on mobile.

### Docs
- **Documentation Currency Refresh (2026-11-29)**: Synced `README.md`, `AGENTS.md`, `docs/architecture.md`, and `docs/ai-runtime-architecture.md` with the current codebase: `V001`~`V042` migrations (42 scripts, 45 tables), 28 controllers / 28 repositories / 21 DDD domains, 88 CTest targets, 91 frontend Vitest specs, 13 mobile views, 12 offline tables, and the new default-tag/seed-version architecture. Corrected the stale `/api/daily-expenses/:id/tags` route reference (tag associations are written through the `tags` field of daily-expense create/update). Historical `docs/superpowers/{specs,plans}` archives and dated analysis/audit snapshots remain untouched.
- **Financial/Ledger/Scheduler Core Comments**: Added detailed Chinese Doxygen comments across `backend/src/core/` covering 128-bit fixed-point arithmetic, the ledger state machine and rebuild flows, and cron/scheduler internals.
- **New Design Specs**: Added design specs and implementation plans for the safe user-delete CLI, codebase hardening, embedded context copilot, AI long-term memory, and proactive financial insights.

---

## [1.5.0] - 2026-11-28

### Added
- **Mobile Feature Parity (P0 & P1)**:
  - Added mobile Asset Detail, Market, and News routes with responsive mobile navigation adaptation.
  - Aligned mobile AI chat with workflows, receipt attachments, thinking mode, and session actions.
  - Added transaction filters, receipt scanner, asset drill-down, dashboard charts, holdings charts, and multi-tab reports on mobile, backed by a dedicated P0/P1 mobile parity unit test suite.
- **GitHub Actions CI & Release for IM Gateway (`Dockerfile.gateway`, `.github/workflows/ci.yml`)**:
  - Added `docker-build-gateway` job with non-root runtime smoke tests and in-container `npm test`, publishing `ghcr.io/<repo>-gateway` alongside backend and frontend images.
  - Added `type=semver,pattern={{version}}` tags across all three GHCR images (`minefolio`, `minefolio-frontend`, `minefolio-gateway`) and wired `docker-build-gateway` into the `release` job gate and release notes.

### Changed
- **Non-Root IM Gateway Hardening (`Dockerfile.gateway`, `.dockerignore`, `docker-compose*.yml`, `.gitea/workflows/deploy.yml`)**:
  - Switched `Dockerfile.gateway` to run as dedicated non-root user `minefolio` (UID/GID `10001`), pre-created `0700` `/data` and `/state` mount points, kept `/app` owned by `root:root`, and excluded local gateway runtime state from the Docker build context.
  - Updated `docker-compose.im.yml` to use `ghcr.io/quintin-lee/minefolio-gateway`, added idempotent `10001:10001` volume ownership migration to `.gitea/workflows/deploy.yml`, and synced `.env.example` and `README.md`.
- **Version Bump**: Synchronized version to `1.5.0` across backend, frontend, Android (`versionCode` 8 → 9), Compose manifests, tests, and documentation.

### Fixed
- **Global Amount Masking**: Added unified amount masking helpers/styles and covered previously unmasked monetary values across desktop views, mobile views, AI chat cards, starters, mentions, and tool summaries, with regression tests.
- **Global Market Indices & Quote Drivers**: Fixed quote driver parsing, symbol normalization, and OHLC extraction; prevented stale index overwrites; handled DST market clocks properly; removed hardcoded CN chart hours; wired manual index sync; and fixed DB pool / secret override cleanup in market indices unit tests.

---

## [1.4.1] - 2026-11-28

### Added
- **Operations Tooling (`scripts/`)**: Added backup/restore for SQLite and Postgres, deployment rollback, a unified maintenance entrypoint, health diagnostics, database maintenance, JWT secret rotation, release management, and an integration test runner.
- **Dedicated IM Gateway Image (`Dockerfile.gateway`)**: Built one Node-based image shared by the OneBot and iLink gateways; compose now uses the image instead of a bind-mounted source directory.

### Changed
- **Deployment Workflow (`.gitea/workflows/deploy.yml`)**: Uses the repository compose file, pins images to immutable commit-SHA tags, records deployment history for rollback, and no longer uploads `gateway/` for bind mounting.
- **Version Bump**: Synchronized version to `1.4.1` across backend, frontend, Android (`versionCode` 7 → 8), tests, and documentation.

### Fixed
- **Mobile AI SSE CORS Compatibility (`frontend/src/api/ai.ts`)**:
  - Updated native `fetch()` calls for AI SSE streaming (`chatStream` / `runWorkflowStream`) to pass `credentials: 'same-origin'` instead of `'include'`, fixing mobile WebView CORS preflight rejections against `Access-Control-Allow-Origin: *`.

### Docs
- **Documentation Sync**: Synchronized `README.md`, `AGENTS.md`, `gateway/README.md`, `docs/architecture.md`, `docs/ai-runtime-architecture.md`, and `docs/financial-core-architecture.md` with the current codebase (21 DDD domains, 27 controllers/repositories, `V001`~`V033` migrations, 37 SQL tables, 81 CTest targets, 21 backend test scripts, 53 frontend Vitest specs, 11 gateway adapter tests, and `csilk v1.2.0`).
- **Documentation Currency Refresh (2026-11-26)**: Rewrote the obsolete MVP drafts `docs/superpowers/specs/2026-08-10-minefolio-design.md` and `docs/superpowers/plans/2026-08-10-minefolio.md` in place into v1.4.0 current-state documents. Verified counts against code: 28 controllers / 28 repositories, 21 DDD domains, `V001`~`V038` migrations (45 tables), 25 built-in AI tool registrations, 13 workflows, 162 distinct `/api/*` paths, ~87 CTest targets. Corrected stale counts and `/ai/chat` → `/api/ai/chat` paths in `README.md`, `AGENTS.md`, `docs/architecture.md`, `docs/ai-runtime-architecture.md`. Added historical-snapshot notices to dated analysis/audit reports. The 179 historical `docs/superpowers/{specs,plans}` files remain untouched as archives.

---

## [1.4.0] - 2026-11-24

### Added
- **Agent Skills & MCP Toolbox Gallery (`backend/sql/migrations/{sqlite,postgres}/V022__ai_skills.sql`, `backend/src/{domain,application,infrastructure,interfaces}/**/skill*`, `frontend/src/`)**:
  - Added full DDD Agent Skills stack (`ai_skills` table in V022, 4 seeded financial skills, Markdown import/export, L1-L3 execution, `use_skill` and `list_skills` AI runtime discovery tools) along with dedicated Skills Library and MCP Tools Gallery views.
- **Scheduler Center & WeChat Push Notifications (`backend/sql/migrations/{sqlite,postgres}/V029__scheduled_jobs_and_logs.sql`, `V030__scheduled_jobs_builtin.sql`, `backend/src/services/scheduler/`, `frontend/src/`)**:
  - Implemented pure C 5-part cron parser, worker pool with dynamic sleep for NAS HDD spindown, built-in system job orchestration with toggle/delete protection, WeChat push integration (ServerChan / PushDeer / webhooks), concurrency guards for heavy AI prompt jobs, and the Scheduler management UI.
- **AI News / Market Pulse Two-Stage Digest (`backend/sql/migrations/{sqlite,postgres}/V024__ai_news_reports.sql`, `V028__ai_news_portfolio_isolation.sql`)**:
  - Added daily Market Pulse AI news analysis with scheduled generation, two-stage digest pipeline, portfolio data masking, ledger RBAC isolation, lazy on-demand generation with pagination, and the `get_market_pulse` AI chat tool.
- **IM Bot Read-Only Query & Gateway (`backend/sql/migrations/{sqlite,postgres}/V027__im_bot_bindings.sql`, `gateway/`)**:
  - Added `/api/im/*` read-only endpoints with `im_bind` token scope, self-bind pairing with rate limiting and 365-day persistent tokens (blocking single-factor password binding when 2FA is active), and standalone `gateway/` bridging QQ (OneBot v11 / NapCat) and WeChat (WeChaty) with disk-persisted bindings and CLI simulator.
- **Account-Level & Field-Level RBAC (`backend/sql/migrations/{sqlite,postgres}/V031__account_and_field_rbac.sql`)**:
  - Added `account_permissions` enforcing per-account visibility (`none`), balance/account-number masking (`mask_balance`, `mask_account_no`), write guards, and unmasked SQL aggregation filtering across reports, portfolio, and AI summaries.
- **Shared-Ledger Multi-User Collaboration & Mobile Offline Isolation**:
  - Enabled collaborative ledger-scoped transactions, daily expenses, categories, assets, accounts, reports, and AI runtime ledger context (`X-Ledger-Id`), plus mobile offline SQLite `ledger_id` isolation and sync scoping.
- **Unified Async Tasks Infrastructure (`backend/sql/migrations/{sqlite,postgres}/V033__async_tasks.sql`, `backend/src/application/task/async_task_manager.c`)**:
  - Added multi-worker HTTP config, recursive tx scope locking, and background `async_tasks` offloading for market/FX sync, CSV imports, multimodal receipt OCR, SQLite hot backups, ledger rebuilds, IM chat, and MCP/skill probes with real-time progress polling and abort support in the UI.
- **Position Overview, Cost Lots & Asset Detail Analytics (`backend/sql/migrations/{sqlite,postgres}/V021__asset_cost_method_and_lots.sql`, `V032__quantity_price_precision.sql`)**:
  - Added FIFO / lot-based cost tracking (V021), quantity/price precision expansion (V032), `GET /api/reports/position-overview`, interval returns, daily P&L card, HHI concentration badge, `AssetDetail` view, and `unit_cost` API/backfill.
- **Online SQLite Hot Backup, Disaster Recovery & Ops CLI (`backend/src/infrastructure/database/db_backup.c`, `backend/tools/`)**:
  - Implemented online SQLite hot backup engine with atomic file rotation, scheduled backup job, Settings Disaster Recovery dashboard, graceful `SIGTERM` WAL truncate checkpoint on shutdown, and standalone `reset-password` ops CLI tool (`env`-only DB config, dropping `config/db.json`).
- **Chat Experience & Mobile Enhancements (`frontend/src/`)**:
  - Added financial entity linking and hover micro-cards, smart follow-up chips and `@` account mentions, pinned sessions, live financial context capsule, multimodal paste/OCR attachments, WebCrypto non-extractable IDB encryption for offline SQLite, global amount mask toggle (`AmountMaskToggle`), mobile AI chat tab, and offline-bundled Phosphor icons.
- **Dynamic Workflow Branching & Saga Compensation (Milestone 4)**:
  - Extended workflow node schema with conditional branching, exponential retry, and Saga rollback compensation, enriching the financial health workflow with conditional liability analysis (`test_workflow_branching`).
- **Dual-Engine Integration Testing & PostgreSQL CI (`backend/tests/db_helper.sh`, `backend/tests/test_db_helper.sh`, `.github/workflows/ci.yml`, all 8 integration test suites)**:
  - Created modular database test helper `db_helper.sh` standardizing dynamic port selection, engine-agnostic schema resets (`sqlite3` / `psql`), server lifecycle management, and SQL verification across SQLite and PostgreSQL.
  - Adapted all 8 integration suites (`test_link.sh`, `test_2fa.sh`, `test_dca_cashflow.sh`, `test_ai_trace.sh`, `test_ai_tool_call.sh`, `test_market_sync.sh`, `test_ledgers.sh`, `test_fx_oauth.sh`) to support dual execution via `MINEFOLIO_DB_DRIVER=postgres`.
  - Added parallel `backend-postgres` job in `.github/workflows/ci.yml` running against a PostgreSQL 16 container service.
  - Normalized dialect differences across engines: fixed boolean comparisons (`AND NOT ac.archived` in `account_repo_impl.c`), explicit integer casting for boolean schema columns in assertions.
- **csilk JSON Ownership Model & DB String-Scalar Contract Documentation (`AGENTS.md`, `backend/src/common/db.h`, `backend/src/infrastructure/repositories/daily_expense_repo_impl.c`, `docs/architecture.md`)**:
  - Formalized `csilk_json_t` ownership model: documented mutable/immutable nodes, borrowed views vs cross-document deep-copy (`csilk_json_copy()`), and container ownership transfer to prevent UAF and double-free issues.
  - Established database driver layer string-scalar serialization invariant (`csilk_db_query_json_locked` in `deps/csilk/src/drivers/db/db.c:122`): all database columns are uniformly serialized as string scalars; numerical/boolean fields must be read via `db_get_num()`/`db_get_int()`/`db_get_bool()`/`db_get_decimal()`, and embedded JSON columns (`tags`, `config_json`, `metadata`) must be explicitly parsed via `csilk_json_parse()` before response mounting.
- **AI Tool Result Semantic Projection & Batch Confirmation Protocol (Milestone 3, in progress)**:
  - `services/ai/tools/projection.c`: read-only tool results (get_assets/get_daily_expenses/get_transactions) are projected before returning to the LLM — technical metadata stripped, arrays clamped to 15 items, ≥60% token reduction; non-query/error payloads pass through untouched (`test_ai_token_compact`).
  - `services/ai/policy/confirmation.c`: composite SHA-256 hashing over multi-action arrays + `mf_batch_v1` HMAC tokens bound to user/actions-hash/TTL, single-use with persisted nonces (`ai_confirmation_create_batch_token()` / `ai_confirmation_verify_and_consume_batch()`; `test_ai_batch_confirmation`). HTTP endpoint wiring (`POST /api/ai/actions/confirm-batch`) is still pending per `docs/superpowers/plans/2026-11-03-ai-compact-projection-and-batch-actions.md`.
- **Ledger Checkpoint Snapshots & Point-in-Time FX (`backend/sql/migrations/{sqlite,postgres}/V020__ledger_snapshots_and_tx_fx.sql`, `backend/src/infrastructure/repositories/ledger_snapshot_repo_impl.c`, `backend/src/core/ledger/ledger_engine.c`, `backend/src/application/transaction/usecases.c`, `backend/src/services/market/exchange_rate_service.c`)**:
  - **V020 Migration**: new `ledger_snapshots` table — per (user, asset, snapshot_date) position checkpoints (`quantity`, `cost_basis`, `net_value`, `current_value`, `realized_pnl`, `balance`, `tx_checkpoint_date/id`), indexed `(user_id, asset_id, snapshot_date DESC)`; plus `transactions.fx_rate_to_cny` column (default `1.0`, backfilled for CNY assets) stamping the exchange rate at transaction time.
  - **Incremental Rebuild**: `ledger_rebuild_*` now starts from the latest valid checkpoint instead of replaying full transaction history; snapshot repo (`ledger_snapshot_repo_impl.c`) handles read/write/invalidate.
  - **Cascade Invalidation**: editing or deleting a backdated transaction invalidates its snapshot and every downstream one (`ledger_snapshot_invalidate_from()`); the next read rebuilds from the prior valid checkpoint — no stale positions after retroactive edits.
  - **Point-in-Time FX Valuation**: transaction create/update stamps `exchange_rate_get_historical_or_latest()` at write time and historical asset-trend evaluation reads each transaction's stamped `fx_rate_to_cny` instead of today's rate, so historical PnL no longer drifts with later rate changes.
  - Added unit suites `test_ledger_rebuild_checkpoint` and extended `test_fx_semantics` (point-in-time rate scenarios).
- **AI Confirmation Nonce Persistence (`backend/sql/migrations/{sqlite,postgres}/V019__ai_consumed_nonces.sql`, `backend/src/services/ai/policy/confirmation.c`)**:
  - Consumed `draft_token` nonces are now persisted to the new `ai_consumed_nonces` table, so replayed confirmation tokens are rejected even across server restarts (previously only an in-memory cache guarded replay).
  - Added unit suite `test_nonce_persistence`.

### Changed
- **128-bit Decimal Enforcement in Use Cases (`backend/src/application/asset/usecases.c`, `backend/src/application/market/usecases.c`)**:
  - Asset and market use-case arithmetic/aggregation now runs in `decimal_t` (128-bit fixed-point) with double conversion only at the JSON DTO boundary; eliminates float accumulation drift in net-value and quote paths. Added `test_financial_precision_edge`.
- **Application Transactions on Native Savepoint Scopes (`backend/src/application/{transaction,transfer,daily_expense,dca}/usecases.c`)**:
  - Migrated all multi-step balance/position mutations to `db_tx_scope_t` (csilk nested savepoints); `balance_apply_delta_m()` is now atomic with an internal tx scope. Added `test_tx_scope_nesting`.

### Fixed
- **Transaction FX Rate Write-Back Hardening (`backend/src/application/transaction/usecases.c`, `backend/src/infrastructure/repositories/ledger_snapshot_repo_impl.c`)**:
  - The point-in-time FX write-back (`UPDATE transactions SET fx_rate_to_cny = ?`) is now scoped with `AND user_id = ?` and a length-guarded currency string, and a failed write-back rolls back the whole transaction scope instead of silently continuing; `ledger_snapshot_repo_impl.c` snapshot queries get the same guard.
- **Unauthenticated MCP Protocol (`backend/src/middlewares/jwt_middleware.c`, `backend/src/middlewares/rate_limit.c`, `backend/tests/test_mcp_server.sh`)**:
  - Unauthenticated and rate-limited `POST /mcp` requests now return JSON-RPC error `-32001` per the MCP spec instead of bare HTTP 401/429 responses; pinned by `test_mcp_server.sh` and `test_mcp_unauth_protocol`.
- **Temp File Parsing Race (`backend/src/services/file_parser.c`)**:
  - Uploaded files are parsed through `mkstemps`-created 0600 temp files instead of predictable `/tmp` paths, removing symlink-spoofing races. Added `test_file_parser_mkstemps`.

- **AI Agent & MCP Runtime Hardening (`backend/src/services/ai/tools/mcp/`, `backend/src/services/ai/runtime/`, `backend/src/services/ai/workflow/`, `backend/src/services/ai/memory/`, `backend/tests/unit/`)**:
  - **MCP Block-Buffered I/O & Dual-FD Anti-Deadlock (`mcp_client.h/c`)**: Replaced 1-byte syscall loop with 4KB `mcp_io_reader_t` and `memchr` newline fast-scan, eliminating ~100k syscall context switches on large JSON schemas; added dual-FD `poll()` monitoring both child stdout and stderr with non-blocking stderr drain to prevent 64KB pipe buffer deadlocks; safely clears `err_fd` on EOF/POLLHUP to prevent CPU 100% busy-polling.
  - **Child Process Sandbox FD Sanitation (`mcp_client.c`)**: Child process executes `dup2` for standard descriptors (0, 1, 2) followed by `closefrom(3)` before `execve`, preventing server listening sockets and database pool connections from leaking into external MCP child processes.
  - **Parallel Stateless Network Tool Dispatch (`loop.h/c`)**: While strictly protecting single-connection SQLite safety by keeping DB tools serialized, stateless web tools (`web_search`, `fetch_webpage`) are dispatched concurrently across pthreads with an exact turn-order gathering barrier, reducing multi-tool latency by 50%+.
  - **Explicit Deterministic Workflow Error Propagation (`executor.c`)**: Intermediate calculation step failures (NULL output or malformed JSON) now actively emit frontend-compatible `error` SSE events and halt execution before the terminal LLM report generator, eliminating financial hallucinations and wasted tokens.
  - **Asynchronous Summary Worker Pool & LRU Deduplication (`summary.h/c`, `ai_service.c`)**: Replaced unpooled native thread creation with a persistent 2-worker pthread pool; expanded staging slots to 64 with timestamp-based associative LRU replacement and session deduplication; fully managed lifecycle via `ai_summary_pool_init()` and `ai_summary_pool_shutdown()` with zero memory leaks.
  - Added 6 dedicated unit test targets in CMake: `test_mcp_client_io`, `test_mcp_stderr_capture`, `test_mcp_child_sanitation`, `test_ai_parallel_tools`, `test_workflow_step_error`, and `test_summary_worker_pool` (40/40 tests passing in 0.8s).

### Fixed
- **Frontend Thinking Mode Persistence (`frontend/src/components/ChatMessageContent.vue`, `frontend/tests/chat-message-thinking.spec.ts`)**:
  - Thinking process cards now remain expanded by default both during streaming and after completion, preventing cards from abruptly auto-collapsing while preserving manual click-to-toggle capability.

- **Account-Dimension Asset Management (`backend/sql/migrations/{sqlite,postgres}/V017__accounts_table.sql`, `backend/src/domain/account/`, `application/account/`, `infrastructure/repositories/account_repo_impl.c`, `interfaces/http/controllers/account_controller.c`, `frontend/src/`)**:
  - Introduced independent `accounts` table (V017) as pure container grouping assets per (user, ledger) with institution type, account number, currency, icon, note, manual sort order, and soft-archive flag; backfill migration auto-creates a "默认账户" per ledger and re-parents all existing assets.
  - Full DDD backend stack: domain rules (`mf_account_rule_*`), repository with `asset_count`/`total_value` aggregates, use cases with duplicate-name 1004 and delete-protection (assets/transactions present → 1004, guide to archive), lazy seeding of the default account alongside category seeds, and REST endpoints `GET/POST /api/accounts`, `PUT/DELETE /api/accounts/:id`.
  - Asset chain integration: `asset_list`/`asset_get` LEFT JOIN accounts (`account_name`, `institution`), optional `?account_id=` filter, `asset_insert` accepts `account_id` with default-account fallback for backwards compatibility; AI `asset_tool` gains optional `account_id` filter.
  - Desktop Assets page rewritten as account-card groups (header: icon + institution tag + subtotal + edit/archive; child asset rows), with `AccountDialog.vue` shared by desktop and mobile; mobile Assets page uses collapsible account cards (collapsed by default showing subtotal).
  - All 14 asset-picker entry points label options as `{account_name} · {asset name}`; transaction, DCA, cashflow, import, and transfer flows pick up the account dimension automatically.
  - Mobile offline sync: local sql.js schema adds `accounts` table and `assets.account_id`; `sync.ts` pulls/pushes accounts with `remapAccountRefs()` for offline-created account IDs; `offline-http.ts` maps `/api/accounts` paths.
  - Added accounts coverage in `test_link.sh` (174 assertions total, including archived-account list-filter regression).

- **AI Agent Loop Hardening (`backend/src/services/ai/runtime/{loop,limits}.c`, `backend/src/services/ai_service.c`, `frontend/src/{api/ai.ts,stores/chat.ts,views/Chat.vue}`)**:
  - **Client-Disconnect Cooperative Cancel**: any failed SSE write sets a `cancel_token` shared with the runtime; the loop checks it per turn and per stream chunk, aborts further tool execution, and persists exactly the partial text the client had seen — no ghost full-text rows, no wasted provider calls.
  - **Transient Provider Error Retry**: the runtime retries remaining transient errors (e.g. HTTP 500/504) twice with 0.5s/1.5s backoff, only while no body text has streamed to the client; configuration-class errors (400/401/403/404) and errors already retried inside `csilk_ai_chat` (CURL, 429/502/503) are not re-stormed.
  - **Budget-Exhaustion Wrap-Up**: when turns/tokens/timeout budgets run out, a final tool-less (`tool_choice="none"`) call converges the conversation into a real answer persisted with `finish_reason="budget"`, instead of ending on a bare error.
  - **Duplicate Tool-Call Guard**: identical (name+arguments) tool calls within one run are short-circuited with a `duplicate_call` replay notice and no longer consume the tool budget; oversized tool results are clamped to an 8KB JSON preview before entering model context (full results still reach SSE and persistence).
  - **Typed SSE Errors & Decoupled Frontend Failure UI**: `error` events now carry the runtime error code (e.g. 1001 model) and stream failures no longer overwrite already-streamed content — the store records `msg.error` and the UI renders a separate error strip with a retry action; deleting the active session aborts its in-flight stream; retry now resends the nearest preceding user message instead of the session's first one.
  - **Usage Stats on `done`**: the `done` SSE event carries prompt/completion/total tokens, estimated cost, elapsed time and finish reason; the chat UI renders a per-message usage line (tokens · $ · duration) with a `budget` badge.
  - Added integration test suite `test_ai_loop_hardening.sh` (28 assertions: retry, budget wrap-up + duplicate interception, mid-stream provider death, stalled-upstream timeout, confirmation enforcement) and frontend unit tests `chat-stream-error.spec.ts` (error decoupling, session-delete abort).

### Fixed
- **AI Settings Instance-Admin Gating (`backend/src/interfaces/http/controllers/ai_controller.c`, `backend/src/infrastructure/repositories/auth_repo_impl.c`)**:
  - `PUT /api/settings/ai` and the `POST /api/settings/ai/test` / `fetch-models` probe endpoints now require the instance admin (earliest registered account, i.e. the `/system/setup` user) via new `mf_auth_repo_is_instance_admin()`; previously any authenticated user could rewrite the global provider config (base_url/api_key) or use the probes as an SSRF surface. `GET /api/settings/ai` stays open to authenticated users (chat model defaults and receipt OCR depend on it, and the payload carries no secret material) and is pinned by a regression assertion.
  - `test_link.sh` case 35 extended with non-admin `1004` assertions on all three endpoints plus a tamper check.
- **Model Call HTTP Timeout (`backend/src/services/ai/runtime/loop.c`)**:
  - Chat and wrap-up model requests now carry a total HTTP timeout (default 300s; override via `MINEFOLIO_AI_HTTP_TIMEOUT_MS`, `0` restores the previous unlimited behaviour). A stalled upstream used to hold the request thread indefinitely (csilk runs curl synchronously) and csilk's internal retry multiplied the hang threefold. Network timeouts (`CURL error (28)`) now surface as runtime error `1004` (TIMEOUT) instead of `1001`, and the model-call failure path is excluded from the budget wrap-up so a dead upstream is never hit a second time.
  - `test_ai_loop_hardening.sh` scenario 4 pins it: hanging upstream → `error(1004)` within seconds, no `done`, exactly three provider attempts (csilk retries twice).
- **Async Summary Worker Taken Off the Shared DB Connection (`backend/src/services/ai/memory/summary.c`, `backend/src/services/ai_service.c`)**:
  - csilk's SQLite pool is a single connection with no cross-thread locking; the detached summary worker read history and upserted `ai_session_summaries` through the same connection as the request threads, racing on interleaved statements/transactions. The worker now performs only the LLM call — history and previous summary are read (and the prompt built) on the triggering thread, and the result is staged in process memory, then persisted by the main thread via new `ai_summary_flush_pending()` on the next interaction (summary trigger, chat memory build, `ai_runtime_run_loop`).
  - `test_ai_summary.c` now asserts the staged-then-flushed flow ("staged by detached worker, flushed by main thread").
- **Confirmation Enforcement End-to-End (`backend/src/services/ai/runtime/loop.c`, `backend/src/interfaces/http/controllers/ai_controller.c`, `frontend/src/components/ActionCard.vue`)**:
  - **Loop-level blocking**: `requires_confirmation` is now enforced. Calls without their own confirmation protocol (everything except the propose/confirm token tools — e.g. MCP mutations) are rejected with a `confirmation_required` notice returned to the model instead of executing silently; a new `requires_id` tool-registry flag (set on the 4 write tools) marks the self-confirming protocol.
  - **Signed confirm endpoint**: new `POST /api/ai/actions/confirm` routes the card payload through the tool dispatcher (`policy` + `audit` + HMAC `verify_and_consume`); the `draft_token` is re-bound server-side, so forged/tampered/replayed cards cannot write to the ledger.
  - **Frontend**: ActionCard renders a disabled "写入已禁用" state when the card lacks a server-issued `draft_token` (model-fabricated cards), and real confirms go through the token endpoint instead of raw REST writes — closing the policy/audit bypass. `propose_*` tool descriptions now instruct the model to embed `draft_token` in the rendered action card.
  - `test_ai_loop_hardening.sh` scenario 5: forged-token chat produces no ledger write; bogus-token confirm endpoint is rejected.
- **Archived Account List Filter (`backend/src/infrastructure/repositories/account_repo_impl.c`)**:
  - `account_list` passed the `archived=0` conditional filter and `ORDER BY` as extra `snprintf` arguments with no matching format specifier, silently dropping both; default list now hides archived accounts and `include_archived=1` includes them.

### Changed
- **Architecture, Layering & Dependency Updates**:
  - Pinned `csilk` dependency to `v1.2.0` (`backend/CMakeLists.txt`, `Dockerfile`), added `V023` reporting/FX query indices, modularized `ledger_engine` (`math`/`transaction`/`rebuild`), `report_asset_service`, and `loop.c`, extracted `application/ai/config_provider` with RCU snapshot, sunk residual naked SQL from `application/*` and controllers into `infrastructure/repositories/`, and removed user-facing language switcher UI (fixing UI locale to `zh-CN`).
- **Test Suite & CI Hardening**:
  - Added `.github/workflows/sanitizers.yml` (ASan/UBSan), static DB JSON contract check (`scripts/check_db_contract.sh`), `gateway` adapter unit tests, `test_ai_loop_hardening.sh`, and expanded unit/frontend test coverage.
- **Version Bump**: Bumped version to `1.4.0` across backend (`CMakeLists.txt`, `admin_controller.c`), frontend (`package.json`, `package-lock.json`), Android (`build.gradle`, `versionCode` 5 → 6), tests (`http.utils.spec.ts`, `mcp-settings.spec.ts`), and documentation (`README.md`, `docs/architecture.md`, `CHANGELOG.md`).

---

## [1.3.2] - 2026-10-24

### Added
- **AI Trace Detail Slide-over Drawer Redesign (`frontend/src/views/AiTraceDetail.vue`)**:
  - Replaced cramped 800px modal dialog with a modern right slide-over drawer (`el-drawer`), featuring width adaptability (75% on desktop, 100% on mobile) and a one-click maximize/restore toggle.
  - Added Bento performance & cost metrics bar displaying latency, TTFT, token breakdown (Prompt vs Completion), tok/s generation rate, cost in USD, and sampling parameters.
  - Implemented a two-column split workspace (`.workspace-split`) separating Prompt context cards from Assistant completion with independent vertical scroll containers, eliminating nested scroll conflicts.
  - Added Markdown vs raw text view mode toggle for model completions, structured JSON payload viewer, and single-click copy actions for messages, inputs, outputs, and JSON payloads.
  - Added unit test suite `ai-trace-detail.spec.ts`.
- **Chat Layout Optimization & Decoupling (`frontend/src/views/Chat.vue`, `frontend/src/views/Layout.vue`, `frontend/src/router/index.ts`)**:
  - **Full-Bleed Route Mode**: Introduced `meta.fullBleed: true` for the `/chat` route and `.is-full-bleed` styling in `Layout.vue`, removing default outer padding (`24px 28px`) and outer scrollbars to achieve seamless edge-to-edge docking for the AI workspace.
  - **Integrated Chat Toolbar (3-in-1 Topbar)**: Eliminated redundant top-level `page-header` (~52px vertical height savings). Consolidated model selector, thinking mode badge, stream status, export markdown, copy, and clear controls into an integrated `.chat-toolbar` inside `.chat-main`. Integrated "New Chat" shortcut directly into the session sidebar header.
  - **Flex Natural Input Docking**: Decoupled `.chat-input-area` from fragile `position: absolute; bottom: 18px` into normal vertical flex document flow (`flex-shrink: 0`), completely preventing input card expansion from obscuring trailing messages.
  - **Messages Container Isolation**: Wrapped `.messages` inside a relative `.messages-container` with normal padding (`20px 20px 24px`), anchoring `.scroll-bottom-btn` inside `.messages-container` at `bottom: 14px`.
  - Added unit test suites `layout-fullbleed.spec.ts`, `chat-toolbar.spec.ts`, and `chat-input-layout.spec.ts`.
- **AI Thinking / Reasoning Mode (`backend/sql/migrations/{sqlite,postgres}/V015__ai_messages_thinking_content.sql`, `backend/src/services/ai/`, `frontend/src/`)**:
  - **Database Schema Migration (V015)**: Added `thinking_content TEXT` column to `ai_messages` table across SQLite and PostgreSQL migrations.
  - **AI Runtime Streaming Support**: Enhanced SSE event stream protocol to transmit `data: {"type": "thinking", "content": "..."}` chunks, parsing `reasoning_content` (DeepSeek-R1 / OpenAI o-series) and `<think>` blocks.
  - **Session Repository Persistence**: Updated `ai_session_repo_impl.c` to persist `thinking_content` alongside assistant response messages.
  - **Frontend Streaming & Collapsible Card**: Updated `chat.store.ts` to consume thinking chunks, and implemented a collapsible thinking card in `ChatMessageContent.vue` with smooth typewriter animation, duration counter, and expand/collapse transitions.
  - Added unit test suites `chat-thinking.spec.ts` and `chat-message-thinking.spec.ts`.
- **AI Analysis Panel & 3-Column Studio (`frontend/src/views/Chat.vue`, `frontend/src/components/AnalysisPanel.vue`)**:
  - Introduced responsive 3-column workspace layout with draggable resize handle (`drag-handle`) and drawer fallback on mobile screens.
  - Integrated `AnalysisPanel.vue` for rendering comprehensive financial markdown reports, metric callouts, and Mermaid diagrams without crowding the primary conversation stream.
  - Added unit test suites `analysis-panel.spec.ts`, `chat-layout-panel.spec.ts`, `chat-message-content-panel.spec.ts`, and `chat-panel-extractor.spec.ts`.
- **Transfer Explicit Transactions (`backend/sql/migrations/{sqlite,postgres}/V014__transfer_explicit_transactions.sql`)**:
  - Added `from_tx_id` and `to_tx_id` explicit foreign keys referencing `transactions(id)` in `transfers` table.
  - Rescheduled transfer write sequence so transaction records are created and committed first, then linked to the `transfers` row.
  - Made transfer deletion deterministic via `from_tx_id = ? OR to_tx_id = ?`, with legacy `(from_asset_id, to_asset_id, amount)` attribute matching strictly preserved as backwards-compatibility fallback.
- **Global Market Indices & Minute Sync (`backend/sql/migrations/{sqlite,postgres}/V013__market_indices_table.sql`)**:
  - Added `market_indices` schema table and `/api/market/indices` endpoint for tracking major global market indices and intraday data.
  - Added `test_market_indices` unit test suite.
- **Exchange Rate Safe Semantics & Fallback Warning (`backend/src/services/market/exchange_rate_service.c/.h`)**:
  - Added `exchange_rate_get_to_cny_safe()` returning `-1` on unknown currency or invalid parameters.
  - Added `[WARN]` logging to `exchange_rate_get_to_cny()` fallback to prevent silent currency misconfigurations.
  - Added `test_fx_semantics` unit test suite.
- **Trade Performance Alignment & Fixed-Point Replay (`backend/src/application/portfolio/usecases.c`)**:
  - Migrated `/reports/transaction/performance` calculation to Financial Core fixed-point arithmetic (`money_t`, `quantity_t`, `price_t`, `decimal_t`), aligning with `/reports/holdings` domain rules.
  - Replaced static `trackers[256]` float array with dynamically allocated `asset_perf_tracker_t` array.
  - Added `test_portfolio_pnl_alignment` unit test suite.
- **Deterministic DTO Rounding (`backend/src/common/db.h`)**:
  - Added `mf_round_to_decimals(double val, int decimals)` helper to standardize float JSON DTO output, eliminating IEEE 754 tail residuals.
- **PostgreSQL Prepared Statement Engine (`csilk/src/drivers/db/postgres.c`)**:
  - Implemented full native prepared statement lifecycle in PostgreSQL driver: `?` parameter rewriting to `$1`, `$2`, ..., `PQprepare`, `PQexecPrepared`, parameter type binding, binary/text JSON conversion, and `DEALLOCATE` resource cleanup.
  - Resolved multi-instance concurrency lock failures (`UPDATE schema_migration_lock ... WHERE ... ?`) on PostgreSQL during database startup migrations, enabling flawless PostgreSQL deployments.
- **csilk Framework Feature Downstreaming & Integration (Phases 1-4)**:
  - **JSON Type Extraction (`<csilk/core/json.h>`)**: Adopted `csilk_json_as_int64`, `csilk_json_as_double`, and `csilk_json_as_bool` to safely handle column data types without string-to-number parse gotchas.
  - **Transaction Scope & Savepoint (`<csilk/drivers/db/db.h>`)**: Switched `db_tx_scope_*` to native `csilk_db_tx_scope_*` with full nested savepoint and rollback support.
  - **Database Migration Engine (`<csilk/drivers/db/migration.h>`)**: Downstreamed Flyway-style migration engine (`csilk_migration_*`) supporting discovery, strict version ordering, SHA-256 CRLF normalization, distributed locks, and auto-baseline (`V001`~`V016` at release; `V017` added post-release in [Unreleased]).
  - **CSV Processing (`<csilk/util/csv.h>`)**: Replaced custom CSV utility with RFC 4180 streaming parser and generator (`csilk_csv_*`).
  - **TOTP 2FA Engine (`<csilk/crypto/totp.h>`)**: Replaced internal TOTP implementation with csilk RFC 6238 standard TOTP engine (`csilk_totp_*`).
  - **Middleware Whitelist & Revocation**: Enhanced CSRF and JWT middlewares using csilk native route whitelisting (`csilk_csrf_whitelist_path`) and token revocation callbacks.
- **Database Migration V016 (AI Message Tool Calls)**:
  - Added `backend/sql/migrations/{sqlite,postgres}/V016__ai_messages_tool_calls.sql` introducing `tool_calls TEXT DEFAULT ''` column on `ai_messages` table.
  - Backend `ai_session_repo_impl.c` persists `tool_calls` JSON alongside message content for Agent Loop context reconstruction.
  - Frontend chat store renders persisted tool call state for message rehydration.

### Fixed
- **AI Chat Interaction Correctness (`backend/src/services/ai_service.c`, `backend/src/services/ai/runtime/{loop,loop.h}`, `backend/src/infrastructure/repositories/ai_session_repo_impl.c`, `frontend/src/stores/chat.ts`, `frontend/src/api/ai.ts`)**:
  - **Edit-Resend Server History Truncation**: `POST /api/ai/chat` now accepts `truncate_from_id` and deletes that message plus every later row *before* loading context, eliminating duplicate user rows and ghost replies that previously resurfaced after reload; the SSE stream returns the persisted `user_message_id` / `assistant_message_id` so the frontend addresses messages by real database id (`server_id`).
  - **Regenerate Delete Semantics**: `mf_ai_message_delete_last_assistant` now removes only assistant rows that follow the *last user row*, so a dangling user row from a failed turn can no longer cause the previous turn's answer to be deleted.
  - **Double-Submit Race Guard**: `sendMessage` / `regenerateLastMessage` / `editAndResend` / `runWorkflow` set `isStreaming` synchronously at entry, closing the `await createNewSession()` window in which a double Enter press could dispatch two concurrent turns.
  - **Tool-Call Live Re-render**: chat message `v-memo` now tracks `tool_calls` length and last result, so "executing → done" state flips appear immediately during streaming.
  - Added integration test suite `test_ai_truncate.sh` (14 assertions).
- **Portfolio Trade Events Fee Child Filtering (`backend/src/infrastructure/repositories/portfolio_repo_impl.c`)**:
  - Added `AND (parent_tx_id IS NULL OR parent_tx_id = 0)` in `mf_portfolio_repo_get_trade_events` to filter out child fee rows from holding PnL calculations.
- **Database Error Propagation in Position Updates (`backend/src/common/balance.c`)**:
  - Modified `apply_position_fc` and `rollback_position_fc` to return `-2` on DB update failure instead of silently returning 0, ensuring failure propagates to `ledger_apply_tx` for transaction rollback.
- **Transactional Scopes on Quote Sync & Asset Updates (`backend/src/application/market/usecases.c`, `backend/src/application/asset/usecases.c`)**:
  - Enclosed multi-step writes in `db_tx_scope_begin()` / `db_tx_scope_commit()`, checked `balance_apply_delta` return codes, and triggered rollback on error.
- **Strict HTTP Parameter Validation**:
  - Replaced ~70 instances of `atoll()` with `parse_query_int_strict()` across HTTP controllers (`transaction`, `ledger`, `asset`, `daily_expense`, `dca`, `ai_mcp`, `category`), rejecting non-numeric inputs with HTTP 1002 Bad Request.

### Removed
- **Redundant Glue Code**:
  - Removed internal migration engine `backend/src/infrastructure/database/migration/` (611+ lines).
  - Removed `backend/src/common/csv_utils.c/.h` and `backend/src/common/totp.c/.h` (~600 lines), reducing codebase footprint by ~2000 lines.

### Changed
- **Test Suite Expansion**:
  - Expanded CTest unit test suite matrix from 28 to 35 suites (added `test_market_indices`, `test_fx_semantics`, `test_portfolio_pnl_alignment`), achieving 100% pass rate.
  - Expanded integration test suite `test_link.sh` to 39 test cases (151 assertions).

- **Version Bump**: Bumped version to `1.3.2` across backend (`CMakeLists.txt`, `admin_controller.c`), frontend (`package.json`, `package-lock.json`), Android (`build.gradle`), tests (`http.utils.spec.ts`, `mcp-settings.spec.ts`), and documentation (`README.md`, `docs/architecture.md`, `CHANGELOG.md`).

---

## [1.3.1] - 2026-09-12

### Added
- **Mobile Server Address Configuration & Connectivity Testing (`frontend/src/`)**:
  - **Dynamic Server Address Resolution (`src/utils/server-url.ts`)**: Added comprehensive server URL utility managing format normalization (auto protocol prefix inference `http://` / `https://` and trailing slash trimming), validation (`isValidServerUrl`), and `localStorage` persistence (`minefolio_server_url`) with seamless fallback to `VITE_API_URL` or relative paths.
  - **Live Connectivity & Latency Probing (`testServerConnection`)**: Integrated diagnostic tool querying `/api/system/status` with a 6-second timeout, measuring round-trip latency in milliseconds, detecting Minefolio server version, and providing detailed error diagnostics.
  - **Dynamic Axios Re-binding (`src/utils/http.ts`)**: Wired Axios instance default `baseURL` and request interceptors to automatically react to server address mutations in real time without requiring application restart.
  - **RSA Public Key Cache Invalidation (`src/utils/crypto.ts`)**: Listens to server address change events and invalidates cached RSA-OAEP public keys, guaranteeing that authentication credentials are encrypted using the target server's active key.
  - **Reactive Composable (`src/composables/useServerUrl.ts`)**: Created reactive composable synchronizing server URL state (`serverUrl`, `isCustom`, `displayUrl`) across views and components.
  - **Mobile Server Config Dialog (`src/components/mobile/ServerConfigDialog.vue`)**: Implemented mobile-tailored modal providing server address editing, real-time connectivity testing with status badges, and one-click reset to default.
  - **Mobile Login Screen Integration (`src/views-mobile/LoginMobile.vue`)**: Added server status pill bar on the login view allowing pre-login server configuration and guidance on network connection errors.
  - **Mobile Settings Page Integration (`src/views-mobile/SettingsMobile.vue`)**: Added dedicated server address settings card with live ping test and safeguard confirmation dialog when offline records are pending sync.
  - **Unit Test Suites**: Added unit tests in `http.utils.spec.ts`, `use-server-url.spec.ts`, and `login-mobile.spec.ts`.

### Changed
- **Version Bump**: Bumped version to `1.3.1` across backend (`CMakeLists.txt`, `admin_controller.c`), frontend (`package.json`, `package-lock.json`), Android (`build.gradle`), and documentation (`README.md`, `docs/architecture.md`, `CHANGELOG.md`).

---

## [1.3.0] - 2026-09-11

### Added
- **DCA Plans Pagination & Aggregate Metrics (`backend/src/domain/dca/`, `application/dca/`, `infrastructure/repositories/dca_repo_impl.c`)**:
  - Full end-to-end backend pagination (`page`, `page_size`, `status`) across all DDD architecture layers.
  - New aggregate financial indicators: `active_plan_count`, `total_invested_amount`, `total_current_value`, `total_pnl`, `total_pnl_pct`.
  - Frontend `Plans.vue` integrated with status tab filtering (`all`, `active`, `paused`, `completed`), pagination controls, and reactive summary cards.
- **Bento Grid Studio & Comprehensive UI Modernization (`frontend/src/views/`)**:
  - **Dashboard**: Modern Bento Grid layout featuring a Hero Net-Worth card with an integrated multi-currency strip, Bloomberg-style asset breakdown donut with centered total metrics, modern area gradient net worth trend charts, and rounded gradient yearly income/expense bars.
  - **Ledger & Transactions**: Upgraded with stream tables, interactive hero amount inputs with type toggles, active row indicator accents, category pills, and streamlined filter bars.
  - **Holdings**: Bloomberg-style symbol display cells, visual weight allocation progress bars, and PnL status badges.
  - **SummaryCard Component**: Enhanced with glowing accent bars, trend capsules, and hover lift micro-interactions.
  - **Navigation & Layout**: Added active menu indicator bars, glowing quick-add CTA buttons, and smooth page fade transitions.
- **AI Chat Studio Modernization (`frontend/src/views/Chat.vue`)**:
  - Centered conversation stream layout with refined AI/User avatars and streaming micro-interactions.
  - Floating island input capsule with integrated financial workflows and action buttons.
  - Streamlined header bar and polished collapsible session sidebar.
  - Enhanced financial markdown tables, callout blocks, action card typography, and code block copy interactions.
  - Bento prompt starter cards with subtle hover lift for empty conversation states.
- **Brand Identity & AppLogo Redesign (`frontend/src/components/AppLogo.vue`, `frontend/public/`, `frontend/android/`)**:
  - Brand identity upgrade featuring a 3D faceted 'M' monogram with an upward momentum surge trendline.
  - Reusable `AppLogo.vue` component with gradient facets and glow effects.
  - Regenerated web favicon (`favicon.svg`, `favicon.ico`, multi-res PNGs, and PWA icons).
  - Unified Phosphor Duotone navigation iconography across desktop and mobile layouts.
  - Regenerated Android launcher icons, adaptive icons, and splash screens.
- **Database Migration V009 (Savings Goals)**:
  - Added schema migration `V009__savings_goals.sql` for SQLite and PostgreSQL.

### Changed
- **Full-Height Flex Table Layout Alignment**:
  - Aligned **Assets Table** (`Assets.vue`) and **DCA Plans Table** (`Plans.vue`) with **Transactions Table** (`Transactions.vue`).
  - Implemented vertical flex layout (`height: 100%; overflow: hidden; display: flex; flex-direction: column;`), extending tables to fill available page height down to the bottom with internal scrolling, and pinning pagination bars at the bottom right.
- **Version Bump**:
  - Bumped version to `1.3.0` across backend (`CMakeLists.txt`, `admin_controller.c`), frontend (`package.json`, `package-lock.json`), Android (`build.gradle`), and documentation (`README.md`, `AGENTS.md`, `docs/architecture.md`).

### Fixed
- **Multi-Tenant & Multi-Ledger Data Isolation**:
  - Strictly enforced `user_id` and `ledger_id` isolation in AI monthly expense reports and financial reports (`reports.c`, `ai_repo_impl.c`).
- **Receipt OCR Multipart Thread Safety**:
  - Made receipt multipart parser state thread-local (`receipt_ocr_service.c`), eliminating cross-thread heap corruption during concurrent receipt uploads.
- **Theme & Display Consistency**:
  - Fixed contrast and background color issues under light theme across Dashboard, Summary Cards, and Modals.
  - Resolved button tooltip display anomalies under dark and light themes.
  - Fixed login card displacement caused by unpositioned background particle canvas.
- **Test Suite Determinism**:
  - Added offline market mock driver for deterministic market test suite execution.
  - Fixed ledger_id propagation in category tree unit tests.

---

## [1.2.0] - 2026-09-09

### Verified
- **Full CI Green (2026-09-09)**:
  - All 6 CI jobs pass: Backend Build & Test, Frontend Typecheck+Build, iOS Build, Android Build, Frontend Docker Image, Docker Image Package.
  - Integration tests: `test_link.sh` 147/147, `test_2fa.sh` 17/17, `test_ai_trace.sh` 17/17, `test_ai_tool_call.sh` 15/15, `test_ledgers.sh` ALL, `test_fx_oauth.sh` 20/20.
  - Unit tests: 28/28 CTest suites pass.
  - Zero legacy repository files remaining. `backend/src/repositories/` directory deleted.

### Added
- **Legacy Repository Complete Deletion**:
  - Deleted ALL 17 legacy `repositories/*.c/h` files, eliminating the dual-track architecture.
  - All SQL now lives exclusively in `infrastructure/repositories/*_repo_impl.c` (18 files).
  - Created new infrastructure implementations: `ai_trace_repo_impl.h/.c`, `ai_session_repo_impl.h/.c`, `ai_settings_repo_impl.h/.c`, `import_rule_repo_impl.h/.c`.
  - Extracted shared ledger utilities to `common/ledger_utils.h/.c` (tx_get_old, tx_child_fee_rows, tx_delete_fee_children, ledger_get_default, ledger_get_user_role).
  - Updated ~30 source files to use new repository headers.
  - 28/28 unit tests pass, 100% build success.

- **DDD Four-Layer Architecture Migration (Complete)**:
  - Migrated all 16 business domains to Domain-Driven Design (DDD) four-layer architecture:
    - **Domain Layer** (`backend/src/domain/`): Pure business entities, repository contracts, and rules with zero external dependencies.
    - **Application Layer** (`backend/src/application/`): Use case orchestration with command objects and result DTOs.
    - **Infrastructure Layer** (`backend/src/infrastructure/repositories/`): SQL implementations of repository contracts.
    - **Interface Layer** (`backend/src/interfaces/http/controllers/`): Thin HTTP handlers delegating to use cases.
  - Migrated domains: tag, category, ledger, daily_expense, transfer, dca, report, file, import/export, auth, ai, market, asset, transaction, portfolio, cashflow.
  - Created ~135 new DDD files with ~10,000+ lines of code.
  - All 143 integration tests pass with zero regressions.

- **AI Subsystem Repository Abstraction**:
  - Created `domain/ai/repository.h` with unified data access interface for AI tools and workflows.
  - Implemented `infrastructure/repositories/ai_repo_impl.c` wrapping legacy repository functions.
  - Migrated all 6 AI tools (asset, cashflow, expense, portfolio, transaction, transfer) to use new repository interface.
  - Migrated all 4 AI workflows (cashflow_forecast, financial_health, monthly_review, portfolio_analysis) to use new repository interface.

### Fixed
- **Offline sync ID mapping** (`frontend/src/utils/offline-http.ts`, `frontend/src/stores/sync.ts`):
  - Fixed offline-created records using two different IDs (queue `record_id` vs SQLite auto-increment rowid), causing duplicate/wrong records after sync. Local rows now insert with explicit `id` matching the queue's `record_id`.
  - New `remapAssetRefs()` rewrites dependent local rows (transactions, daily_expenses) and queued payloads when an offline-created asset gets its real server ID.
  - Offline edits now update in place instead of inserting duplicate rows.
  - Added 4 regression tests in `offline-http.spec.ts` and `sync.store.spec.ts`.
- **Chat load-more scroll** (`frontend/src/views/Chat.vue`):
  - Replaced `watch(() => chat.messages.length)` (which fired on history prepend and forced scroll to bottom) with a watcher on the last message ID. Only auto-sticks when genuinely new content is appended.
- **UTC date defaults across 17 call sites** (`frontend/src/utils/format.ts`, 12 view/component files):
  - Added `localToday()` and `localThisMonth()` helpers returning local-timezone dates.
  - Replaced all `new Date().toISOString().slice(0, 10|7)` calls that produced UTC dates (wrong in UTC+ timezones between 00:00–08:00).
  - Added 3 unit tests in `format.spec.ts` including a fake-timer test at local midnight.
- **Chat state leak on logout** (`frontend/src/stores/auth.ts`, `frontend/src/stores/chat.ts`):
  - `logout()` now calls `chat.resetState()` (sessions, messages, streaming state, model selections) and clears chat drafts from localStorage.
- **Ledger/category state leak on logout** (`frontend/src/stores/ledger.ts`, `frontend/src/stores/category.ts`):
  - Added `reset()` methods to both stores; `logout()` now resets all three account-scoped stores.
- **Chat session-switch race** (`frontend/src/stores/chat.ts`):
  - Added `sessionSwitchSeq` counter to prevent stale `selectSession` / `loadMoreMessages` results from contaminating the current session.
  - Added 2 regression tests in `chat.store.spec.ts`.
- **Asset cascader operator precedence** (`frontend/src/views/Assets.vue`):
  - Fixed `&&` binding tighter than `||` causing lazy-loaded child asset categories to appear at root level.
- **Stale fee in transaction dialog** (`frontend/src/views/Transactions.vue`):
  - `openDialog()` edit branch now maps the row's real fee; reset branch sets `fee: 0`.
  - `onTransactionTypeChange()` clears fee when switching away from buy/sell.
- **Mobile initial sync** (`frontend/src/views-mobile/MobileLayout.vue`):
  - `onMounted` now triggers `syncNow()` once the protected mobile layout mounts.
- **Mobile daily expenses offline reads** (`frontend/src/views-mobile/DailyExpensesMobile.vue`):
  - `loadData()` now falls back to local sql.js when online list or month-summary requests fail.

### Added
- **Unified AI Runtime Architecture (`backend/src/services/ai/runtime/`, `backend/src/services/ai/memory/`)**:
  - Implemented Minefolio's centralized C-native AI Runtime architecture completely decoupling Controllers and Workflows from direct LLM invocations.
  - 8-Subsystem Runtime Architecture:
    - `Session`: Session persistence, auto-title generation, and history retrieval (`runtime/session.h`).
    - `Context`: Unified execution container `ai_runtime_context_t` consolidating user ID, session ID, message history, tool registry, permissions, trace metadata, limits, and runtime statistics (`runtime/context.h`).
    - `Model`: Provider abstraction layer, structured prompt formatting, token usage and cost estimation (`model/model.h`).
    - `Tool`: Schema-based tool definitions and dispatch pipeline with strict parameter validation (`tools/registry.h`).
    - `Workflow`: High-level multi-step financial DAG workflows delegating LLM turns to Runtime (`workflow/executor.h`).
    - `Policy`: Pre-execution security interception enforcing 5-tier financial risk assessments, confirmations, and frequency bounds (`policy/policy.h`).
    - `Trace`: End-to-end tracing capturing turn latencies, token consumption, and tool execution spans (`trace/trace.h`).
    - `Memory`: Sliding-window message context manager (`memory/memory.h`) guaranteeing system prompt retention and token budget compliance.
  - **Autonomous Agent Execution Loop (`runtime/loop.h/.c`)**:
    - Complete agent state machine: Context build $\to$ Memory sliding window $\to$ Pre-turn budget validation $\to$ Model stream invocation $\to$ Response parsing $\to$ Tool budget check $\to$ Policy evaluation $\to$ Tool execution $\to$ Trace recording $\to$ Context append $\to$ Loop continuation $\to$ Stream finish.
    - Unified stream entrypoint `ai_runtime_execute_stream()` and batch execution entrypoint `ai_runtime_execute()`.
  - **Runtime Limits & Budgets Enforcement (`runtime/limits.h/.c`)**:
    - Strict enforcement of `max_iterations`, `timeout_ms`, `token_budget`, `tool_budget`, and `cost_budget`.
    - Cooperative cancellation support via `cancellation_token` pointer for client disconnects or abort signals.
  - **Structured Error Taxonomy (`runtime/error.h/.c`)**:
    - Differentiated error codes: `AI_RUNTIME_ERR_OK`, `AI_RUNTIME_ERR_MODEL`, `AI_RUNTIME_ERR_TOOL`, `AI_RUNTIME_ERR_POLICY`, `AI_RUNTIME_ERR_TIMEOUT`, `AI_RUNTIME_ERR_CONTEXT_OVERFLOW`, `AI_RUNTIME_ERR_VALIDATION`, `AI_RUNTIME_ERR_CANCELLED`.
    - Human-readable error names and structured status objects with detail messages.
  - **Dedicated Unit Test Suite (`backend/tests/unit/test_ai_runtime.c`)**:
    - Added test cases verifying context lifecycle, error formatting, limit checks (iteration limit, token budget, tool budget, timeout), memory sliding window with system message pinning, and loop cancellation handling (CTest total reaches 27 suites).

### Changed
- `backend/src/services/ai_service.c`: Refactored `ai_chat_handler` and `ai_service_stream_report` to delegate completely to `ai_runtime_execute_stream()`, eliminating over 400 lines of duplicated conversation loops, manual token counting, and tool allocation boilerplate.
- `AGENTS.md`: Updated AI Architecture guidelines, runtime execution rules, and directory map.

### Summary
Complete elimination of legacy dual-track architecture. All 16 business domains now use DDD four-layer architecture exclusively. Zero legacy repository files remain.

### Changed
- Deleted `backend/src/repositories/` directory (17 legacy repo files removed).
- All SQL consolidated in `backend/src/infrastructure/repositories/*_repo_impl.c` (18 files).
- All 20 HTTP controllers in `interfaces/http/controllers/` (legacy controllers directory removed).
- Updated `docs/architecture.md` to reflect zero legacy components.

---

## [1.1.0] - 2026-09-04

### Added
- **DDD 4-Layer Architecture (`src/interfaces/`, `src/application/`, `src/domain/`, `src/infrastructure/`)**:
  - Full domain-driven design architectural decoupling across all core modules:
    - Pure domain entities and invariant business rules (`src/domain/`) with zero external framework dependencies.
    - Application use cases (`src/application/`) managing transaction boundaries, orchestration, and domain repository contracts.
    - Clean domain repository implementations (`src/infrastructure/database/`) with dual SQLite and PostgreSQL support.
    - Thin HTTP interface controllers (`src/interfaces/http/controllers/`) handling parameter extraction and response envelopes.
  - 11 domain rule and repository test suites registered in CTest (`test_domain_transaction`, `test_domain_asset`, `test_domain_auth`, `test_domain_ai`, `test_domain_portfolio`, `test_domain_cashflow`, `test_domain_market`, `test_domain_cost_basis`, `test_domain_pnl`, `test_domain_position`, `test_domain_multi_currency`, `test_database_repository`).

- **Containerization & Production CI/CD Hardening**:
  - Resolved backend container shared library loading failure (`libyyjson.so.0`) by enforcing static dependency linking (`BUILD_SHARED_LIBS=OFF`, `BUILD_STATIC_LIBS=ON`, `CSILK_BUILD_SHARED=OFF`) in both `CMakeLists.txt` and `Dockerfile`.
  - Added double-layer defense-in-depth in Dockerfile to collect build-stage shared objects to `/usr/local/lib/` and register them via `ldconfig`.
  - Aligned frontend distribution paths (`/opt/minefolio/frontend/dist` and `/usr/share/nginx/html`) across `Dockerfile.frontend` and Nginx configurations, eliminating 500 rewrite loops.
  - Implemented dynamic upstream DNS resolution (`resolver 127.0.0.11 valid=10s ipv6=off;` + variable `$backend_upstream`) in `nginx/minefolio.docker.conf`, making Nginx boot resilient against backend container initialization timing.
  - Made Docker image smoke tests mandatory in `.github/workflows/ci.yml` across all branches, tags, and pull requests prior to pushing images to GitHub Container Registry (GHCR).
- Fixed container timezone mismatch by installing `tzdata` in the Dockerfile runtime image and configuring `TZ=Asia/Shanghai` with `/etc/localtime` mount in `docker-compose.yml`, ensuring backend `localtime`/`strftime` outputs match the intended production timezone.

- **Database Migration System (`backend/src/infrastructure/database/migration/`, `backend/sql/migrations/`)**:
  - Replaced legacy 700+ line ad-hoc `col_exists()` and hardcoded `ALTER TABLE` routine in `db.c` with a formal native C migration engine.
  - Flyway-style versioned migration scripts for SQLite and PostgreSQL:
    - `V001__initial_auth_and_system.sql`: Core users, system settings, tokens.
    - `V002__categories_and_assets.sql`: Category tree, assets, price history.
    - `V003__transactions_and_expenses.sql`: Transactions, expenses, tags, parent_tx_id cascading.
    - `V004__ledgers_and_members.sql`: Multi-ledger spaces, member RBAC, and business table `ledger_id` links.
    - `V005__ai_traces_and_settings.sql`: AI chat sessions, messages, traces, and model configurations.
    - `V006__dca_and_cashflow.sql`: DCA recurring plans, execution history, and cashflow calendar schedules.
    - `V007__market_quotes_and_fx.sql`: Exchange rate pairs, FX history snapshots, smart import rules.
  - Tracking table `schema_migrations` storing `version`, `name`, `checksum`, `applied_at`, `execution_time_ms`, `execution_time`.
  - Mutex lock table `schema_migration_lock` with timeout lease preventing multi-instance race conditions.
  - SHA-256 CRLF-normalized hashing (`checksum.c`) ensuring platform-independent tamper detection.
  - Migration engine lifecycle: discovery, version sorting, validation, transactional apply, and status reporting.
  - Non-destructive Auto-Baseline mechanism automatically detecting legacy databases and recording V001~V007 as applied without wiping existing data.
  - Dedicated unit test suite: `test_migration_engine` covering hashing, discovery, mutex concurrency, idempotence, tamper detection, and auto-baseline.

- **Financial Core Engine (`backend/src/core/financial/`)**:
  - `money.h/.c`: 64-bit signed integer fixed-point money type with fractional units (cents) to completely eliminate floating-point rounding errors in currency operations.
  - `decimal.h/.c`: Arbitrary precision decimal calculations supporting rounding modes (Banker's, Truncate, Half Up).
  - `quantity.h/.c`: Position share precision calculations supporting crypto sub-units and micro-lots.
  - `price.h/.c`: Execution price arithmetic with currency matching.
  - `rate.h/.c`: Exchange rate and dividend yield calculations with bounded precision.
  - `percentage.h/.c`: Percentage and basis-point calculations.
  - `currency.h/.c`: ISO 4217 standard currency registry with code, symbol, display format, and standard decimal places.
  - `pnl.h/.c`: Realized and unrealized PnL computation models with cost basis attribution.
  - 8 financial unit test suites registered in CTest (`test_currency`, `test_decimal`, `test_money`, `test_quantity`, `test_price`, `test_rate`, `test_pnl`, `test_fx`).

- **Ledger Engine (`backend/src/core/ledger/`)**:
  - Centralized Ledger Engine serving as the single source of financial truth:
    $$\text{Transaction} \longrightarrow \text{Ledger Engine} \longrightarrow \text{Position, Balance, Cost Basis, Realized/Unrealized PnL, Portfolio}$$
  - `ledger_engine_apply_transaction`: Atomically calculates and applies positions, cost-basis adjustments, and cash balances from transaction facts.
  - `ledger_engine_reverse_transaction`: Reverses balance deltas and position adjustments safely upon deletion or rollback.
  - `ledger_engine_rebuild_position`: Replays the complete chronological transaction history for an asset from genesis to recalculate quantity, cost basis, and current net value.
  - `ledger_engine_rebuild_portfolio`: Full portfolio recomputation across all user assets.
  - Dedicated rebuild REST endpoints: `POST /api/assets/:id/rebuild` and `POST /api/assets/rebuild`.
  - CTest unit tests: `test_ledger_math` and `test_ledger_engine`.

- **Modular AI Architecture (`backend/src/services/ai/`)**:
  - Decoupled former monolithic `ai_workflow_service.c` into clean single-responsibility architectural subsystems:
    - `runtime/`: Execution loop, thread contexts, conversation session state machine.
    - `model/`: Provider abstraction, structured request building, SSE stream response decoding.
    - `workflow/`: Universal DAG engine, graph validation, node dispatching, state lifecycle execution.
    - `workflows/`: Pre-built finance workflows (`financial_health`, `cashflow_forecast`, `monthly_review`, `portfolio_analysis`).
    - `tools/`: Tool registry, dispatcher, schema validator, context isolation.
    - `policy/`: Authorization, permission management, risk evaluation, double-confirmation token lifecycle.
    - `trace/`: OpenTelemetry-compatible span tracing, latency accounting, token usage exporter.

- **AI Tool Framework (`backend/src/services/ai/tools/`)**:
  - Formal registration and schema definition framework: `ai_tool_t`, JSON Schema parameter validation, type-safe arguments parsing.
  - Decoupled into 7 domain-specific tool modules:
    - `asset_tool.c`: Query assets, balances, and account summaries.
    - `transaction_tool.c`: Query transaction records and propose transaction drafts.
    - `transfer_tool.c`: Propose cross-asset fund transfers.
    - `cashflow_tool.c`: Query upcoming cashflow schedules and projection calendars.
    - `expense_tool.c`: Query and record daily expense/income transactions.
    - `portfolio_tool.c`: Query portfolio weights, performance, and risk metrics.
    - `report_tool.c`: Fetch multi-currency summaries and FX gain/loss attribution.
  - Registered unit test suite: `test_ai_tools`.

- **AI Policy, Risk & Anti-Replay Confirmation Framework (`backend/src/services/ai/policy/`)**:
  - 5-Tier Financial Risk Matrix:
    - `READ_ONLY`: Asset/transaction/report queries (auto-approved).
    - `LOW`: Draft generation and non-financial state mutations.
    - `MEDIUM`: Standard transaction creation and expense recordings.
    - `HIGH`: Real monetary mutations, fund transfers, and ledger state alterations.
    - `CRITICAL`: Large fund transfers and destructive portfolio operations.
  - Bound Confirmation Tokens (`mf_v2.<payload>.<mac>`): Cryptographically binds `user_id`, `session_id`, `tool_name`, canonical SHA-256 arguments hash, `risk_level`, `timestamp`, unique random `nonce`, and `expiration`.
  - Constant-time memory comparison (`ai_confirmation_constant_time_memcmp`) to thwart timing attacks on HMAC signatures.
  - Thread-safe anti-replay nonce cache preventing token re-use and double execution.
  - Structured audit logging (`audit.h/.c`) with automatic redacting of sensitive JWT and API keys.
  - Registered unit test suite: `test_ai_policy`.

- **Unified Secret Provider (`backend/src/config/secret.h/.c`)**:
  - Centralized secret and configuration management eliminating scattered `getenv` calls.
  - Multi-tier provider resolution hierarchy:
    1. In-memory test overrides (`config_secret_set_test_override`) for complete testing isolation.
    2. External Secret Manager plugin (`config_secret_set_manager`) for future HashiCorp Vault / AWS Secrets Manager / K8s integrations.
    3. Environment variables (`MINEFOLIO_<KEY>` and `<KEY>`).
    4. File provider (`<KEY>_FILE`, `/run/secrets/<key_lower>`, `config/secrets/<key_lower>`) supporting Docker Secrets and K8s secret mounts with whitespace trimming.
  - Production Security Gate: Prohibits weak placeholders (`change-me`, `default-secret`, `hard-coded-secret`) and refuses server boot if detected in non-test mode.
  - 4-slot thread-local ring buffer preventing buffer clobbering across consecutive calls in the same expression.
  - Registered unit test suite: `test_secret_provider`.

### Changed
- `docker-compose.yml`: Made `MINEFOLIO_JWT_SECRET` mandatory via `${MINEFOLIO_JWT_SECRET:?MINEFOLIO_JWT_SECRET is required}`, preventing containers from launching with fallback secrets.
- `scripts/dev.sh`: Replaced static development secret fallback with on-the-fly 256-bit cryptographically secure random token generation (`openssl rand -hex 32`).
- `backend/src/main.c`: Enforced secret validation during boot sequence via `config_secret_is_valid("JWT_SECRET")`.
- `backend/src/common/jwt.c` and `backend/src/middlewares/jwt_middleware.c`: Replaced `getenv` calls with `config_secret_get`.
- `backend/src/common/db.c`: Replaced `getenv` calls for `DB_DRIVER` and `DB_DSN` with `config_secret_get` using stack buffers; delegated all database schema migrations to `mf_migration_engine_new()` and `mf_migration_apply()`.
- `backend/src/services/auth_service.c`: Migrated JWT and OAuth credentials resolution to `config_secret_get`.
- `backend/src/services/ai_service.c` and `backend/src/controllers/ai_controller.c`: Migrated configuration paths and API key overrides to `config_env_get` and `config_secret_get`.

---

## [1.0.0] - 2026-09-02

### Added
- **Core Financial Platform**:
  - Full asset lifecycle tracking: Cash, bank accounts, stocks, mutual funds, bonds, crypto, real estate, liabilities (loans, credit cards).
  - Liability sign flipping for accurate automated net-worth calculations.
  - Weighted average cost-basis tracking and PnL reporting.
  - Transaction fee cascade rollback via `parent_tx_id` column.
- **Multi-Currency & FX Engine**:
  - Real-time exchange rate sync via Yahoo Finance.
  - Dual-factor foreign exchange gain/loss attribution report (`reports/fx-pnl`).
- **Multi-Ledger Spaces & RBAC**:
  - Collaborative family, personal, and business ledger isolation.
  - Role-based access control (`Owner`, `Editor`, `Viewer`) and invite codes.
- **DCA & Cashflow Calendar**:
  - Dollar-Cost Averaging scheduled executions with one-click buying.
  - 30/90-day cashflow forecast calendar with dividend/rent confirmations.
- **Receipt OCR & Smart Import**:
  - Multimodal AI vision OCR for bills and receipts with offline heuristic rule fallback.
  - Merchant pattern matching and category auto-classification rules.
- **Security & SSO**:
  - End-to-end RSA-OAEP password encryption in frontend before transmission.
  - TOTP 2FA two-factor authentication with QR code generation.
  - GitHub OAuth2 and generic Enterprise OIDC Single Sign-On.
- **Observability**:
  - Integrated `/csilk-admin` dashboard with live RPS metrics, DAG workflow topology visualization, and 100Hz CPU flamegraph profiler.
- **Testing**:
  - 7 automated integration test suites with 134+ test cases verifying end-to-end HTTP and database state.

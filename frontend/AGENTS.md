# Frontend — Vue 3 / Mobile Guidelines

> Global build/commit rules: [`../AGENTS.md`](../AGENTS.md) · Architecture & mobile networking details: [`../docs/architecture.md`](../docs/architecture.md)

## Structure

- Entries: `main.ts` / `router/index.ts` / `views/` (desktop) and `main-mobile.ts` / `router/mobile.ts` / `views-mobile/` + `db/` sql.js WASM (mobile).
- Shared across desktop & mobile: `src/api/<domain>.ts`, `src/types/index.ts` (PascalCase interfaces), `src/stores/` (`auth`, `category`, `chat`, `display-settings`, `ledger`, `market`, `sync`, `theme`). Element Plus components auto-register via `unplugin-vue-components`.

## Conventions & Runtime Invariants

- **API layer (STRICT)**: **NEVER** call raw `fetch()` or `axios` in components — route all calls through `src/api/<domain>.ts` → `utils/http.ts`. Exceptions: CSV download (`axios.get` with `responseType: 'blob'`) and AI SSE in `src/api/ai.ts` (`fetch` with `credentials: 'same-origin'` for mobile WebView CORS).
- **Error resilience**: wrap every `onMounted` async init in `try/catch`; use `v-loading`; prefer `Promise.allSettled` over `Promise.all`.
- **Local dates (STRICT)**: **NEVER** use `.toISOString().slice(...)` for "today"/"this month" (drifts in UTC+08). Always use `localToday()` / `localThisMonth()` from `@/utils/format`.
- **Store & cache hygiene**:
  - Call `useCategoryStore().invalidate()` after any category mutation.
  - Chat store: never bypass `sessionSwitchSeq` race guard in async ops; history-prepend auto-scroll watches last message ID, **not** `chat.messages.length`.
  - Logout isolation: any new per-account Pinia store MUST implement `reset()` and be invoked from `auth.logout()`.
  - Transaction modal `fee`: reset to `0` on create, `Number(txn.fee) || 0` on edit, clear when switching off buy/sell.
- **Page layout**: `.page-header` uses `justify-content: space-between` + `<div class="header-actions">` (`gap: 8px`). `Layout.vue` `.main` is the single scroll container; immersive workspaces (e.g. `/chat`) set `meta: { fullBleed: true }`. Keep `.chat-input-area` in normal Flex flow (`flex-shrink: 0`) inside `.messages-container` (never `position: absolute`).
- **Lint & formatting gates**: CI enforces `npm run lint` (`eslint . --max-warnings 0`, avoid new `any`) and `npm run format:check` (`semi: false`, `singleQuote: true`, `printWidth: 100`). **Never hand-wrap lines** to fit visually — run `npm run format` across `frontend/` before committing.

## Mobile Offline, Build & Tests

- **Offline reads & sync**: fall back to local sql.js only inside `catch` when online API fails (never mask a successful response). All 6 registered synced tables (`transactions`, `daily_expenses`, `accounts`, `assets`, `categories`, `tags`) generate and persist a per-item UUID `Idempotency-Key` on offline creates from initial attempt through `SyncEngine.pushLocal()` retries with server-side deduplication; local INSERTs MUST include explicit `id` matching queue `record_id` and remap dependent FKs after sync. Runtime server URL lives in `src/utils/server-url.ts` (`localStorage: minefolio_server_url`).
- **sql.js WASM**: embedded as base64 in `src/db/generated/sql-wasm-base64.ts` — never revert to `locateFile`. Regen: `base64 -w0 node_modules/sql.js/dist/sql-wasm.wasm > /tmp/wasm_b64.txt`.
- **Android build/signing**:
  ```bash
  npm run build:mobile && npx cap sync android && (cd android && ./gradlew clean assembleDebug)
  ```
  CI runs `assembleRelease` with `ANDROID_KEYSTORE_*` secrets; never commit `*.jks`/`*.keystore`; bump `versionCode` in `frontend/android/app/build.gradle` on each release.
- **iOS build & Simulator smoke**:
  ```bash
  npm run build:mobile && npx cap sync ios && npm run ios:configure && bash scripts/ios-simulator-smoke.sh
  ```
  CI runs `ios-build` + Simulator smoke verification on `macos-15` for `workflow_dispatch` and `v*` tags.
- **Commands & coverage**: `npm run test`, `npm run test:coverage` (`lines≥50 / functions≥42 / branches≥65 / statements≥50`), `npm run test:e2e`, `npm run build`. Under cgroups v2, cap Vitest (`--pool=forks --poolOptions.forks.maxForks=2` with `-m 12G`).

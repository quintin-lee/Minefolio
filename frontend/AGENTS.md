# Frontend — Vue 3 Guidelines

> 全局规则见仓库根 `AGENTS.md`；提交规范见 `CONTRIBUTING.md`。

## Structure

```
Entry       main.ts (desktop) / main-mobile.ts (mobile)
Router      router/index.ts / router/mobile.ts
State       Pinia stores (auth, category, chat, display-settings, ledger, market, sync, theme)
API         src/api/*.ts — wraps http.ts (axios with JWT + CSRF)
Views       src/views/ (desktop) / src/views-mobile/ (mobile)
Components  Auto-registered via unplugin-vue-components (Element Plus)
Types       src/types/index.ts
Charts      ECharts (src/components/*.vue)
Offline DB  src/db/ — sql.js WASM with local SQLite for mobile
```

**Desktop and mobile share the same API layer** (`src/api/`) and TypeScript types. Mobile has its own view set and a lightweight layout. The mobile build uses `VITE_API_URL` as a default compile-time fallback, but supports dynamic runtime server address configuration via `src/utils/server-url.ts` and `localStorage` (`minefolio_server_url`).

## Conventions

### API Layer (STRICT)

- **NEVER** call raw `fetch()` or `axios` in Vue components
- Every API call lives in `frontend/src/api/<domain>.ts` using the central `http` client (`frontend/src/utils/http.ts`)
- **Exception**: `axios.get()` with `responseType: 'blob'` for CSV downloads (`http.get()` doesn't support blobs), and SSE streams in `frontend/src/api/ai.ts` using native `fetch()` with `credentials: 'same-origin'` (required so cross-origin mobile WebView requests are not blocked by `Access-Control-Allow-Origin: *`)

### Page Layout

- `.page-header` uses `justify-content: space-between`; action buttons wrapped in `<div class="header-actions">` with `gap: 8px`
- `Layout.vue` locks `.layout-container` to `height: 100vh; overflow: hidden`; `.main` (`flex: 1 1 0%; min-height: 0; overflow-y: auto`) is the default single scroll container, and `.aside` scrolls its menu internally
- Page containers use `height: 100%; overflow: hidden` so only data areas scroll
- **Full-Bleed Route Mode**: For immersive, full-bleed workspaces (e.g. `/chat`), configure `meta: { fullBleed: true }` in `router/index.ts`. `Layout.vue` conditionally attaches `.is-full-bleed` to `<el-main>`, eliminating outer padding (`padding: 0`) and outer scrollbars (`overflow: hidden`).
- **Chat Flex Input Docking & Messages Container**: Never use `position: absolute; bottom: ...` for `.chat-input-area` to avoid masking trailing messages. Place it directly in normal Flex vertical document flow (`flex-shrink: 0`). Wrap `.messages` inside a dedicated `.messages-container` (`flex: 1; min-height: 0; position: relative`), with `.scroll-bottom-btn` inside `.messages-container` anchored at `bottom: 14px`.

### Error Resilience

Every `onMounted` hook **MUST** wrap async initialization in `try/catch`. Use `v-loading` for loading states. Prefer `Promise.allSettled` over `Promise.all` for parallel API calls so partial failures don't crash the page.

### Category Cache

`useCategoryStore` caches category trees. Call `invalidate()` after any category mutation (create, update, delete).

### ESLint 9 & Prettier Formatting Gates (STRICT)

CI enforces both `npm run lint` (`eslint . --max-warnings 0`) and `npm run format:check` (`prettier --check .`) before tests and builds:

- **Zero ESLint errors & warnings**: Configured via flat config (`frontend/eslint.config.js`). Unused variables/args/caught errors must be removed or prefixed with `_`.
- **UTC date drift lint ban**: `no-restricted-syntax` blocks `.toISOString().slice(...)` at lint time — use `localToday()` / `localThisMonth()` from `@/utils/format`.
- **`any` policy**: `@typescript-eslint/no-explicit-any` is currently suppressed only for legacy occurrences; do not introduce unnecessary new `any` types.
- **Prettier baseline (`frontend/.prettierrc.json`)**: `semi: false`, `singleQuote: true`, `trailingComma: "all"`, `printWidth: 100`, `tabWidth: 2`, `endOfLine: "lf"`. Always run `npm run format` / `npm run format:check` across `frontend/` before committing.
- **Never hand-wrap lines**: Let Prettier decide line breaking (`printWidth: 100`). Do not manually split a long expression/condition into multiple lines just to fit visually — if Prettier would collapse it to a single line, `prettier --check .` fails and CI blocks. This caused a real CI failure in `MobileMemoryDrawer.vue` (`handleArchiveCold()` `if` condition). Run `npm run format` across `frontend/` (or at minimum `npx prettier --check <changed files>`) before every commit.

### Local Date Helpers (STRICT)

**NEVER** use `new Date().toISOString().slice(0, 10)` or `.slice(0, 7)` for "today" / "this month" defaults. In UTC+ timezones (e.g. China), UTC dates drift by one day between 00:00–08:00 local time.

**ALWAYS** use the local-date helpers from `frontend/src/utils/format.ts`:
```ts
import { localToday, localThisMonth } from '@/utils/format'
const today = localToday()      // 'YYYY-MM-DD' in local timezone
const month = localThisMonth()  // 'YYYY-MM' in local timezone
```

### Chat Session Race Guard

When switching chat sessions or loading more history, stale async results from a previous session must not contaminate the current one. The chat store uses a `sessionSwitchSeq` counter: `selectSession()` and `loadMoreMessages()` capture the current sequence number on entry and discard their result if the sequence advanced (i.e. the user switched sessions while the request was in flight).

**Rule:** Never bypass the sequence guard when adding new async operations to the chat store.

### Logout Store Isolation

On logout, the auth store resets all account-scoped Pinia stores (chat, ledger, category) via dynamic imports to avoid import cycles. Chat drafts are also purged from `localStorage`. If you add a new store that holds per-account data, you **must** add a `reset()` method and call it from `auth.logout()`.

### Mobile Offline Reads

Mobile views should fall back to the local sql.js DB when online API calls fail. Use the pattern from `DailyExpensesMobile.vue`:
```ts
try {
  const res = await api.list(params)
  data.value = res.list
} catch {
  loadLocalList()  // fallback to local sql.js
}
```
Do NOT mask a successful server response with stale local data — only use local fallback when the online request actually fails.

> **⚠️ 离线同步幂等性缺口**：`frontend/src/sync/SyncEngine.ts` 的 `pushLocal()` 在推送 create 操作时，若服务端已成功落库但响应在网络层丢失，队列项会保留并重试，可能导致**重复入账**。后端 `ledger_types.h` 虽预留了 `idempotency_key` 字段，但全仓未实际使用；写入端点也没有基于客户端请求 ID 的去重。移动端新增/修改写路径时请勿依赖"重试天然安全"这一假设；长期方案是为队列项生成稳定的客户端幂等键并在服务端写入端点校验去重。

### Mobile Server Address Configuration

Mobile users can customize the backend server address (e.g. LAN IP `http://192.168.1.100:8080` or domain reverse proxy) at runtime:
- **Persistence**: Managed via `src/utils/server-url.ts` under `localStorage` key `minefolio_server_url`. Fallback is `VITE_API_URL` or relative `/api`.
- **Normalization & Probing**: Automatically infers `http://` / `https://` protocol and trims trailing slashes. Includes `testServerConnection()` to probe `/api/system/status` with latency measurement and error diagnostics.
- **Dynamic Axios Synchronization**: `http.ts` listens to `onServerUrlChange` and dynamically rebinds Axios default `baseURL` and interceptor `config.baseURL`.
- **RSA Public Key Cache Invalidation**: `crypto.ts` invalidates `cachedCryptoKey` upon server URL changes to re-negotiate keys with the new instance.
- **UI Access**: Configurable on `LoginMobile.vue` (via `ServerConfigDialog.vue` status bar) before logging in, and on `SettingsMobile.vue` (via dedicated server address card with unsynced offline data safeguards).

### Naming

- Frontend API files: one per domain, named after the REST path segment
- TypeScript interfaces: PascalCase in `frontend/src/types/index.ts`

## Mobile Build & Signing

```bash
npm run build:mobile       # vite build --config vite.config.mobile.ts --mode mobile
npx cap sync android       # copy dist-mobile → android/app/src/main/assets/public
cd android && ./gradlew clean assembleDebug   # local development only (default debug key)
```

CI builds `assembleRelease` with a stable signing key injected from secrets (`ANDROID_KEYSTORE_BASE64`,
`ANDROID_KEYSTORE_PASSWORD`, `ANDROID_KEY_ALIAS`, `ANDROID_KEY_PASSWORD`); see root `AGENTS.md` Known Gotchas #15.
Never commit keystore files. Each release must bump `versionCode` in `frontend/android/app/build.gradle`.

**Mobile wasm**: sql.js wasm is embedded as base64 in `frontend/src/db/generated/sql-wasm-base64.ts`. Never revert to `locateFile` + network fetch for mobile builds. Regenerate with:

```bash
base64 -w0 node_modules/sql.js/dist/sql-wasm.wasm > /tmp/wasm_b64.txt
```

## Tests

```bash
cd frontend
npm test              # vitest run --config vite.config.mobile.ts (jsdom environment)
npm run test:coverage # vitest with v8 coverage + global thresholds (gate used in CI)
npm run test:e2e      # Playwright E2E; boots the mobile dev server via playwright.config.ts
npm run build         # Desktop type-check + build
npm run build:mobile  # Mobile type-check + build
```

Unit tests cover format helpers, crypto, auth store, offline-http sync, chat store race guards, chat composables, AI thinking/reasoning mode, analysis panel, chat layout decoupling, AI stream failure handling, scheduler, skills, and RBAC; the integration test suite (`test_link.sh`) covers the critical paths end-to-end. Mobile offline-sync E2E lives in `frontend/e2e/`; `e2e-test.spec.ts` stays manual because it requires a live backend. Under cgroups v2 isolation on multi-core hosts, cap Vitest concurrency (`--pool=forks --poolOptions.forks.maxForks=2`) and give `-m 12G` headroom for `esbuild` transforms.

**Coverage gates (enforced in CI):** frontend thresholds are configured in `frontend/vite.config.mobile.ts` (`lines ≥ 50%`, `functions ≥ 42%`, `branches ≥ 65%`, `statements ≥ 50%`). Reports are uploaded as artifacts; add tests rather than lowering thresholds when coverage drops.

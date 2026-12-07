# Minefolio OpenAPI 3.1 Contract Baseline

The canonical REST API contract for Minefolio lives at [`docs/openapi/openapi.yaml`](./openapi.yaml) (`openapi: 3.1.0`) and covers all `/api/*` endpoints registered by the C23 backend (`backend/src/interfaces/http/controllers/*.c`).

## Files & Scripts

| File / Command | Purpose |
|---|---|
| [`docs/openapi/openapi.yaml`](./openapi.yaml) | OpenAPI 3.1.0 baseline spec (paths, auth schemes, headers, core domain schemas) |
| [`frontend/src/types/openapi.generated.ts`](../../frontend/src/types/openapi.generated.ts) | Generated TypeScript interfaces & `OpenApiPaths` map |
| [`scripts/generate_openapi_types.py`](../../scripts/generate_openapi_types.py) | Regenerate (`python3 scripts/generate_openapi_types.py`) or verify (`--check`) TS types |
| [`scripts/check_openapi_contract.sh`](../../scripts/check_openapi_contract.sh) | Contract gate enforced in both `./scripts/verify.sh` and CI `preflight` |
| [`frontend/tests/contracts/openapi-contract.spec.ts`](../../frontend/tests/contracts/openapi-contract.spec.ts) | Compile-time & runtime structural parity check between frontend types and OpenAPI |

## Auth, Ledger Scoping & Idempotency

1. **JWT Bearer Auth**: Authenticate via `POST /api/auth/login` (and `POST /api/auth/2fa/verify-login` when 2FA is enabled) and send `Authorization: Bearer <token>`.
2. **Active Ledger Header**: Pass `X-Ledger-Id: <ledger_id>` to target a specific shared/personal ledger cleanly across scripts.
3. **Offline/Retry Idempotency**: Send `Idempotency-Key: sync:transactions:<uuid>` or `sync:daily_expenses:<uuid>` on creates to make script retries safe against duplicate ledger entries.
4. **Structured Error Envelope**: Errors return `{ code, error_key, message }`, where `error_key` (e.g. `errors.auth.invalidCredentials`) is a stable machine-readable key for client localization.

## Example Integration (curl)

```bash
TOKEN=$(curl -sS -X POST http://localhost:8080/api/auth/login \
  -H 'Content-Type: application/json' \
  -d '{"username":"admin","password":"your-password"}' | jq -r '.data.token')

# Fetch portfolio TWRR / XIRR / benchmark comparison
curl -sS 'http://localhost:8080/api/reports/portfolio/analytics?period=365d&benchmark=sh000300' \
  -H "Authorization: Bearer $TOKEN" \
  -H 'X-Ledger-Id: 1' | jq '.data.metrics'
```

## Updating Backend Routes

When adding, renaming, or modifying any `/api/*` endpoint or payload schema:

1. Update [`docs/openapi/openapi.yaml`](./openapi.yaml).
2. Regenerate frontend types:
   ```bash
   python3 scripts/generate_openapi_types.py
   ```
3. Run the contract gate & frontend check:
   ```bash
   ./scripts/check_openapi_contract.sh
   npm --prefix frontend run check
   ```

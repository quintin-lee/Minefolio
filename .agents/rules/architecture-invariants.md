---
trigger: model_decision
description: "Use when touching market/FX caching, multi-replica deployment, /healthz instance guard, or mobile/offline sync idempotency across accounts, assets, transactions, expenses, categories, tags, or transfers."
---

# Long-Term Architectural Constraints

- **Market/FX single-instance only**: both `exchange_rate_service.c` (`g_rates[]`) and `quote_indices.c` (`g_indices_cache`) cache state in process memory without cross-instance coordination; multi-replica deployment causes valuation and index-quote drift. Runtime detection is implemented via the `runtime_instances` lease table (`backend/src/infrastructure/database/instance_guard.{h,c}`, V069), `/healthz` (`instance_id`, `started_at`, `active_instances`, `multi_replica_detected`, `X-Minefolio-Instance-Id`), and optional hard-fail via `MINEFOLIO_SINGLE_INSTANCE_STRICT=1`.
- **Offline sync idempotency boundary**: `transactions`, `daily_expenses`, `accounts`, `assets`, `categories`, `tags`, and `transfers` offline creates all generate and persist a per-queue-item UUID `Idempotency-Key` (`sync:<table>:<uuid>`) from the initial online attempt through `SyncEngine.pushLocal()` retries and enforce server-side idempotency deduplication on `create`.

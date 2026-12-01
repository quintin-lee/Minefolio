# Minefolio 架构决策记录（ADR）

本目录记录 Minefolio 的关键架构决策及其后果，便于新维护者理解「为什么这样设计」而不是只看到「现在是什么样」。

| 编号 | 决策 | 状态 | 日期 |
| :--- | :--- | :--- | :--- |
| [ADR-001](ADR-001-c23-csilk.md) | 后端采用 C23 + csilk 框架 | 已接受 | 2026-11-30 |
| [ADR-002](ADR-002-fixed-point-financial-core.md) | 金融核心采用 128 位定点数而非浮点 | 已接受 | 2026-11-30 |
| [ADR-003](ADR-003-jwt-version-cache.md) | JWT token_version 缓存与吊销语义 | 已接受 | 2026-11-30 |
| [ADR-004](ADR-004-dual-database-migrations.md) | SQLite / PostgreSQL 双方言与版本化迁移 | 已接受 | 2026-11-30 |
| [ADR-005](ADR-005-mobile-offline-first.md) | 移动端离线优先（Capacitor + sql.js WASM） | 已接受 | 2026-11-30 |
| [ADR-006](ADR-006-fixed-point-boundary-string-contract.md) | 定点金融链路在 DB 列与命令结构体边界强制采用字符串契约 | 已接受 | 2026-12-01 |

每篇 ADR 使用统一结构：状态 / 日期 / 适用范围 / 上下文 / 决策 / 后果 / 替代方案 / 参考。历史设计文档见 `docs/design/`，代码级强约束见根目录 `AGENTS.md`。

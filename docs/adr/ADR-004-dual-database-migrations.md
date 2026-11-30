# ADR-004：SQLite / PostgreSQL 双方言与版本化迁移

- **状态**：已接受
- **日期**：2026-11-30
- **适用范围**：`backend/sql/migrations/`、`backend/src/infrastructure/database/`、`scripts/check_migration_versions.sh`、`scripts/check_db_contract.sh`

## 上下文

Minefolio 的默认部署是零依赖的 SQLite（Docker 卷持久化），生产环境可切换到 PostgreSQL。两者在 `RETURNING`、占位符、类型、DDL 上存在差异；同时数据库结构随版本演进（当前 V001~V044），必须支持存量库平滑升级。

## 决策

1. 每个迁移版本提供 SQLite 与 PostgreSQL 两个方言脚本，目录分别为 `sql/migrations/{sqlite,postgres}/VNNN__*.sql`。
2. 使用 csilk 原生 C 迁移引擎：严格版本发现排序、SHA-256 CRLF 规范化哈希防篡改、行锁分布式互斥、自动 Baseline。
3. PostgreSQL 驱动层自动把 `?` 占位符转 `$N` 并绑定参数；业务代码统一写参数化 SQL。
4. 应用层 SQL 必须通过统一参数化 SQL Builder（`mf_sql_builder_t`），CI 静态门禁拒绝遗留动态 SQL 宏。
5. 全量基准脚本 `migration.sql` / `migration_postgres.sql` 用于测试与初始化；PostgreSQL 基准 + 迁移共 49 张常驻表，SQLite 方言另有 2 张重命名中间表（`ai_news_reports_v2`、`transfers_new`）。

## 后果

**正面**

- 开发/小部署用 SQLite，生产用 PostgreSQL，业务代码无需分叉；
- 迁移可校验、可防篡改、可并发互斥；
- SQL 注入面被静态门禁收窄。

**负面**

- 每次 schema 变更需要写两份脚本并双引擎测试，工作量翻倍；
- SQLite 要求 ≥ 3.35（RETURNING），老系统不满足时需升级；
- 迁移脚本中历史中间表需在统计表数量时单独说明。

## 替代方案

- **仅 SQLite**：部署简单，但并发写入与网络访问能力不足。
- **仅 PostgreSQL**：运维复杂，偏离「极轻量自托管」定位。
- **ORM 生成迁移**：引入运行时依赖，且无法精细控制双方言差异。

## 参考

- `backend/sql/migrations/{sqlite,postgres}/`
- `backend/src/infrastructure/database/`
- `scripts/check_migration_versions.sh`、`scripts/check_db_contract.sh`
- `.github/workflows/ci.yml`（SQLite / PostgreSQL 双套集成测试）

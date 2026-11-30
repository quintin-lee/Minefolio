# Minefolio CLI 安全删除用户及相关数据工具设计方案

- **日期**: 2026-11-30
- **状态**: 定稿待确认（已通过 Builder Check 并吸收用户关于共享账本的决策）
- **范围**: 后端共享用户清理引擎（`backend/src/common/user_purge.{h,c}`）、独立 CLI 工具（`backend/tools/delete-user.c`）、运维包装脚本（`scripts/delete-user.sh` & `scripts/minefolio.sh`）、Docker/CMake 打包，以及双引擎单元测试与集成校验。

---

## 1. 背景与目标

### 1.1 现状问题

目前仓库仅通过后台管理 HTTP 接口 `DELETE /api/admin/users/:id`（`auth_usecase_admin_delete_user` → `mf_auth_repo_delete_user_cascade`）提供用户删除能力，没有面向运维/容器内执行的 CLI 工具，同时现有 `mf_auth_repo_delete_user_cascade`（`backend/src/infrastructure/repositories/auth_repo_impl.c:722-816`）存在多处安全与完整性缺陷：

1. **吞掉错误返回值**：除最后的 `DELETE FROM users` 外，中间 30 余条 `csilk_db_exec_param(...)` 均未检查返回值。SQLite 上会悄悄跳过失败步骤；PostgreSQL 上任意一条语句报错会使整个事务进入 aborted 状态，无法准确定位故障表。
2. **遗漏多张用户关联表**：`savings_goals`、`mcp_server_tool`、`mcp_server`、`im_push_outbox`、`im_bot_instances`、`im_pending_actions` 未在 `mf_auth_repo_delete_user_cascade` 中显式清理；此外 `expense_tags`、`asset_balance_logs`、`transaction_lots`、`ledger_snapshots`、`transfers`、`transactions`、`daily_expenses`、`budgets`、`assets`、`account_permissions`、`import_rules`、`job_run_logs` 等存在二次引用（例如 `budgets.category_id`、`assets.account_id`）需要严格按外键拓扑逆序清理。
3. **共享账本跨用户约束风险**：若被删用户 `U` 是某共享账本的 `owner_id`，直接执行 `DELETE FROM ledgers WHERE owner_id = ?` 会先触发 `accounts.ledger_id ON DELETE CASCADE`，若其他成员在该账本账户下建有资产（`assets.account_id ON DELETE RESTRICT`），将触发外键约束错误，甚至威胁其他用户数据完整。
4. **缺乏运维安全护栏**：没有只读影响预览（dry-run）、删除前自动快照/备份提示、最后一个活跃管理员误删防护，以及交互/非交互二次确认机制。

### 1.2 设计目标

- **单一份清理事实源**：抽取无重依赖的纯 C 模块 `user_purge.{h,c}`，同时服务于独立 CLI 二进制 `delete-user` 和后端 `mf_auth_repo_delete_user_cascade()`，杜绝两套 SQL 漂移。
- **零误删全局配置**：严格保留 `ai_settings` (`id=1`)、`exchange_rates`、`exchange_rate_history`、`market_indices`、`market_news_digests`、`schema_migrations`、`schema_migration_lock` 等全局或系统表。
- **跨方言一致**：兼容 SQLite（开启 `PRAGMA foreign_keys=ON; PRAGMA busy_timeout=5000;`）与 PostgreSQL（`csilk_db_tx_scope` 事务 + 原生 `$N` 绑定）。
- **默认安全、先查后删**：提供影响行数预览、共享账本冲突阻断与账本所有权移交选项、唯一活跃管理员拦截、SQLite 预删一致备份、确认校验，以及可机读 `--json` 输出。

### 1.3 非目标（Non-Goals）

- 不改动前端 Web UI 页面，不新增自助销户 HTTP 接口。
- 若被删用户的个人数据属于独立外部对象存储（当前仓库文件上传均通过 `mkstemps` 临时解析后即删，无磁盘持久化用户文件目录），本设计不虚构不存在的目录清理逻辑。
- 不替正在运行中的服务进程清理内存态 JWT 缓存（注：用户行本身已被删除，`auth_usecase_me` 等查库校验会拒绝；CLI 仍提示如容器在线建议配合用户端失效或重启，Web Admin 路径继续调用 `mf_auth_invalidate_user_jwt`）。

---

## 2. 技术路线对比（Approaches）

| 方案 | 实现方式 | 优缺点与取舍 |
|---|---|---|
| **方案 A（已选）**：独立 C CLI 工具 + 共享 `user_purge` 模块 + `minefolio.sh` 封装 | 新增 `backend/src/common/user_purge.{h,c}` 与 `backend/tools/delete-user.c`（仿照 `reset-password.c`，不链接 `minefolio_core`），打包为 `/app/delete-user`，并接入 `scripts/minefolio.sh delete-user`。 | **优点**：Web Admin 与 CLI 共享同一份 SQL/事务逻辑无漂移；不依赖 `JWT_SECRET` 或 HTTP 服务；同时支持本地库、`docker exec`、宿主机直连 PG，且可用 CTest 做真实双引擎测试。<br>**代价**：需在 `CMakeLists.txt` 与 `Dockerfile` 注册新可执行产物。 |
| **方案 B**：`minefolio --delete-user` 主程序参数 | 类似 `main.c --heal-migration-checksums`，复用 `minefolio_core` 连接池与仓库层。 | 耦合进主服务二进制，依赖 `libcurl` 与完整运行环境，无法像 `reset-password` 一样通过 `--driver/--dsn` 脱离环境变量临时指向任意库。 |
| **方案 C**：纯 Shell + `sqlite3`/`psql` 脚本 | 参照 `scripts/db.sh` 在容器内拼多条方言 SQL。 | 需双份维护 40+ 张表清理 SQL，极易与 schema 迁移漂移，仅限 Docker 容器内运行，缺少 C 级事务单元测试。 |

---

## 3. 架构与模块划分

### 3.1 共享清理核心：`backend/src/common/user_purge.{h,c}`

- **依赖边界**：仅依赖标准 C 库与 `csilk` 头文件（`csilk/drivers/db.h`、`csilk/json.h`），**严禁依赖 `common/db.c`、`config/secret.c`、`application/*` 或 `domain/*`**，从而可以被以下两方同时静态编译链接：
  1. `minefolio_core`（供 `auth_repo_impl.c:mf_auth_repo_delete_user_cascade()` 调用）；
  2. 独立工具 `delete-user`（链接 `csilk crypto pthread ${PQ_LIBRARIES}`，与 `reset-password` 依赖面一致）。
- 注意：结果提取统一使用 `csilk_json_as_int64()` / `csilk_json_get_string()`，不使用 `csilk_json_get_number()`（满足 `check_db_contract.sh` 契约，且兼容 string-encoded DB 列值）。

#### 3.1.1 核心数据结构

```c
typedef struct {
    const char* table;
    int64_t     row_count;
} mf_user_purge_table_stat_t;

typedef struct {
    int64_t ledger_id;
    char    name[128];
    bool    is_owner;           /* true: target 为 owner_id；false: target 仅作为成员加入他人账本 */
    int64_t owner_id;
    int64_t other_members;      /* ledger_members 中 user_id != target_uid 的成员数 */
    int64_t other_assets;       /* 该账本下其他成员的 assets 数或引用 target 账户/分类的资产数 */
    int64_t other_accounts;     /* 该账本下其他成员的 accounts 数 */
    int64_t other_txs;          /* 该账本下其他成员的 transactions / daily_expenses 或引用 target 数据的行数 */
} mf_user_purge_ledger_conflict_t;

typedef struct {
    int64_t user_id;
    char    username[64];
    char    role[32];
    bool    disabled;
    bool    is_last_active_admin;
    int64_t active_admin_count;
    int64_t total_related_rows;
    mf_user_purge_table_stat_t*      tables;       /* 动态数组，按清理表清单顺序 */
    size_t                           table_count;
    mf_user_purge_ledger_conflict_t* shared_ledgers; /* target 参与的全部共享/跨用户引用账本冲突信息 */
    size_t                           shared_ledger_count;
} mf_user_purge_report_t;

typedef struct {
    bool    force_last_admin;        /* 允许删除唯一活跃管理员（CLI 显式传入，Web 路径默认 false） */
    bool    force_shared_ledgers;    /* 允许清理“仅含空成员且无他人业务/跨用户引用”的 owned 账本 */
    bool    reassign_member_refs;    /* 若 target 作为成员在他人账本创建了被别人引用的账户/分类/资产，移交给该账本 owner（默认 false 直接拦截） */
    int64_t transfer_ledgers_to_uid; /* >0 时将 target 作为 owner 的共享账本（other_members > 0）连同账本内 target 数据一并移交给该现存用户 */
    bool    skip_admin_guard;        /* Web auth_usecase_admin_delete_user 已在 domain rules 校验过可设 true，CLI 默认 false */
} mf_user_purge_options_t;
```

#### 3.1.2 全量覆盖表清单与逆序删除拓扑

全局/系统表（**严禁触碰**）：`ai_settings`、`exchange_rates`、`exchange_rate_history`、`market_indices`、`market_news_digests`、`schema_migrations`、`schema_migration_lock`。

按外键依赖逆序清理的 **42 张用户域关联表 + 1 张主表**：

| 序号 | 表名 | 匹配条件（参数均为 `target_uid`） | 说明 |
|---|---|---|---|
| 1 | `dca_executions` | `user_id = ? OR plan_id IN (SELECT id FROM dca_plans WHERE user_id = ? OR target_asset_id IN (SELECT id FROM assets WHERE user_id = ?) OR funding_asset_id IN (SELECT id FROM assets WHERE user_id = ?)) OR transaction_id IN (SELECT id FROM transactions WHERE user_id = ?)` | 覆盖计划与交易外键 |
| 2 | `dca_plans` | `user_id = ? OR target_asset_id IN (SELECT id FROM assets WHERE user_id = ?) OR funding_asset_id IN (SELECT id FROM assets WHERE user_id = ?)` | `assets` 被引保护 |
| 3 | `cashflow_schedules` | `user_id = ? OR source_asset_id IN (SELECT id FROM assets WHERE user_id = ?) OR target_asset_id IN (SELECT id FROM assets WHERE user_id = ?)` | 同上 |
| 4 | `asset_balance_logs` | `user_id = ? OR asset_id IN (SELECT id FROM assets WHERE user_id = ?)` | `ON DELETE NO ACTION` |
| 5 | `transaction_lots` | `user_id = ? OR asset_id IN (SELECT id FROM assets WHERE user_id = ?) OR buy_tx_id IN (SELECT id FROM transactions WHERE user_id = ?)` | 持仓批次 |
| 6 | `ledger_snapshots` | `user_id = ? OR asset_id IN (SELECT id FROM assets WHERE user_id = ?)` | 账本检查点 |
| 7 | `transfers` | `user_id = ? OR from_asset_id IN (SELECT id FROM assets WHERE user_id = ?) OR to_asset_id IN (SELECT id FROM assets WHERE user_id = ?) OR from_tx_id IN (SELECT id FROM transactions WHERE user_id = ?) OR to_tx_id IN (SELECT id FROM transactions WHERE user_id = ?)` | 转账配对 |
| 8 | `transactions` | `user_id = ? OR asset_id IN (SELECT id FROM assets WHERE user_id = ?)` | 需先清 `parent_tx_id` 关联（`ON DELETE CASCADE`）或先清空引用 |
| 9 | `expense_tags` | `expense_id IN (SELECT id FROM daily_expenses WHERE user_id = ?) OR tag_id IN (SELECT id FROM tags WHERE user_id = ?)` | 多对多标签 |
| 10 | `daily_expenses` | `user_id = ? OR asset_id IN (SELECT id FROM assets WHERE user_id = ?)` | 消费流水 |
| 11 | `tags` | `user_id = ?` | 用户标签 |
| 12 | `budgets` | `user_id = ? OR category_id IN (SELECT id FROM categories WHERE user_id = ?)` | 预算设置（V044） |
| 13 | `asset_price_history` | `asset_id IN (SELECT id FROM assets WHERE user_id = ?)` | 行情快照 |
| 14 | `assets` | `user_id = ? OR account_id IN (SELECT id FROM accounts WHERE user_id = ?)` | 先于 `accounts` 与 `categories` 清理 |
| 15 | `account_permissions` | `user_id = ? OR account_id IN (SELECT id FROM accounts WHERE user_id = ?)` | 权限表（V031） |
| 16 | `accounts` | `user_id = ?` | 账户容器 |
| 17 | `import_rules` | `user_id = ? OR category_id IN (SELECT id FROM categories WHERE user_id = ?)` | 规则对分类有 `SET NULL` |
| 18 | `categories` | `user_id = ?` | 消费/资产分类 |
| 19 | `category_seed_state` | `user_id = ?` | 种子状态 |
| 20 | `tag_seed_state` | `user_id = ?` | 标签种子状态 |
| 21 | `savings_goals` | `user_id = ?` | 原逻辑遗漏表 |
| 22 | `mcp_server_tool` | `user_id = ? OR server_id IN (SELECT id FROM mcp_server WHERE user_id = ?)` | 原逻辑遗漏表 |
| 23 | `mcp_server` | `user_id = ?` | 原逻辑遗漏表 |
| 24 | `ai_session_summaries` | `user_id = ? OR session_id IN (SELECT id FROM ai_sessions WHERE user_id = ?)` | 先于 `ai_sessions` |
| 25 | `ai_traces` | `user_id = ? OR session_id IN (SELECT id FROM ai_sessions WHERE user_id = ?)` | 无 `ON DELETE CASCADE` |
| 26 | `ai_messages` | `session_id IN (SELECT id FROM ai_sessions WHERE user_id = ?)` | 对话消息 |
| 27 | `ai_sessions` | `user_id = ?` | 对话会话 |
| 28 | `ai_consumed_nonces` | `user_id = ?` | 确认防重放（V019） |
| 29 | `ai_skills` | `user_id = ?` | 自定义技能 |
| 30 | `ai_news_reports` | `user_id = ?` | AI 日报 |
| 31 | `ai_insight_dismissals` | `user_id = ?` | 洞察忽略状态（V043） |
| 32 | `ai_insight_push_prefs` | `user_id = ?` | 洞察推送偏好（V043） |
| 33 | `ai_user_memories` | `user_id = ?` | 用户记忆（V044） |
| 34 | `im_push_outbox` | `mf_user_id = ? OR instance_id IN (SELECT id FROM im_bot_instances WHERE mf_user_id = ?)` | 原逻辑遗漏表 |
| 35 | `im_pending_actions` | `user_id = ?` | 原逻辑遗漏表 |
| 36 | `im_bot_instances` | `mf_user_id = ?` | 原逻辑遗漏表 |
| 37 | `im_bot_bindings` | `mf_user_id = ?` | IM 绑定 |
| 38 | `job_run_logs` | `user_id = ? OR job_id IN (SELECT id FROM scheduled_jobs WHERE user_id = ?)` | 调度执行日志 |
| 39 | `scheduled_jobs` | `user_id = ?` | 定时任务 |
| 40 | `user_notification_channels` | `user_id = ?` | 通知通道 |
| 41 | `async_tasks` | `user_id = ?` | 异步任务（V033） |
| 42 | `ledger_members` / `ledgers` | 见 3.1.3 共享账本策略 | 按策略移交或清理 |
| 43 | `users` | `id = ? RETURNING id` | 必须在所有从表清理完毕后删除 |

> **注**：为兼容 SQLite 中自引用外键 `transactions.parent_tx_id` 或 `categories.parent_id`，执行 `DELETE FROM transactions WHERE user_id = ? ...` 前可先 `UPDATE transactions SET parent_tx_id = NULL WHERE user_id = ?`、对 `categories` 先 `UPDATE categories SET parent_id = NULL WHERE user_id = ?`，避免自引用行删除顺序问题。

#### 3.1.3 共享账本（`ledgers` / `ledger_members` / 跨用户外键）安全策略

1. **全向冲突扫描 (`mf_user_purge_inspect`)**：
   - **作为 owner 的账本** (`ledgers.owner_id = target_uid`)：统计 `other_members`（`ledger_members.user_id != target_uid`）以及该账本内归属其他成员的数据量（`accounts`、`assets`、`transactions`、`daily_expenses`）。
   - **作为成员加入的他人账本** (`ledgers.owner_id != target_uid` 且被删用户在其中建有记录)：扫描是否有其他成员的 `assets.account_id` 引用 `target_uid` 的 `accounts`，或其他成员的 `assets`/`transactions`/`daily_expenses` 引用 `target_uid` 的 `categories`/`assets`。只要存在此类跨用户外键依赖，标记 `is_owner = false` 的冲突项，**默认拦截删除**，防止破坏他人数据或触发 `ON DELETE RESTRICT` 失败。
2. **用户选择的移交策略（`--transfer-ledgers-to <recipient>` — 选项 1）**：
   - **移交范围**：仅移交 `target_uid` 名下的**共享账本**（`other_members > 0`），并强制将过户后的账本设为 `is_default = 0`（避免接收人出现多个 `is_default = 1` 账本）；`target_uid` 自己的非共享个人账本及其内部个人数据照常删除。
   - **账本级数据一并过户（先移交后删除）**：在同一事务内、`3.1.2` 的按 `user_id` 删除步骤**之前**，将上述被移交共享账本中归属 `target_uid` 的全部账本级业务数据迁移给 `recipient_uid`，确保不损坏任何同账本成员的外键与既有财务数据，再由后续 `DELETE ... WHERE user_id = target_uid` 清理个人数据：
     - `categories`（按 `ledger_id` 处理唯一定位）：若接收人在该共享账本内已存在同 `(parent/eff_parent, type, name)` 分类，先将引用旧分类 ID 的 `assets`/`transactions`/`daily_expenses`/`import_rules`/`budgets`/子 `categories.parent_id` 重绑到接收人的规范分类并删除冲突源分类；无冲突的直接 `UPDATE categories SET user_id = recipient_uid`。
     - `accounts`（约束 `UNIQUE(user_id, ledger_id, name)`）：若接收人在同账本已存在同名账户，自动为过户账户名追加不冲突后缀（如 ` (<target_username>)` / 递增序号）后再 `UPDATE accounts SET user_id = recipient_uid`，保持账户容器独立不合并。
     - `budgets`（约束 `UNIQUE(user_id, ledger_id, category_id)`）：分类合并后若与接收人同分类预算冲突则保留接收人规则、删除源冲突行，其余 `UPDATE ... SET user_id = recipient_uid`。
     - 其余账本级表（`assets`、`transactions`、`transfers`、`daily_expenses`、`dca_plans`、`dca_executions`、`cashflow_schedules`、`ledger_snapshots`、`transaction_lots`、`asset_balance_logs`、`ai_news_reports`、`ai_insight_dismissals`、`ai_insight_push_prefs`、`ai_user_memories`、`category_seed_state`）：按主键/唯一约束先去重冲突状态行，再 `UPDATE ... SET user_id = recipient_uid`（注：`expense_tags` 挂载在 `daily_expenses` 与个人 `tags` 之间——对于过户给接收人的 `daily_expenses`，将其关联 `tags` 如有需要先在目标用户去重或保留挂接：`tags` 若仅属 `target_uid` 且被过户消费引用，把对应 `tag` 合并/过户给接收人后再删其余个人 `tags`）。
     - 最后 `UPDATE ledgers SET owner_id = recipient_uid, is_default = 0 WHERE id = ?`，确保 `ledger_members` 中 `(ledger_id, recipient_uid)` 为 `'owner'`，并删除 `target_uid` 的 `ledger_members` 与 `account_permissions` 记录。
3. **非拥有共享账本的跨用户引用处理**：
   - 若 `target_uid` 在他人账本中被其他成员引用了 `categories` / `accounts` / `assets`：默认拒绝删除并输出冲突账本 ID/名称与引用计数；当显式传入 `--reassign-member-refs` 时，采用与上述相同的分类合并 / 账户防重名 / 资产移交逻辑，将被他人引用的条目先过户给对应账本的 `owner_id`，其余未被引用的条目照常删除。
4. **未配置移交且无跨用户引用时**：
   - 若 `target_uid` 拥有的账本仍有其他成员但无任何他人数据/跨用户引用（空成员）：CLI 默认阻止并提示可通过 `--force-shared-ledgers` 连带删除空 `ledger_members` 与 `account_permissions` 后删账本；若存在他人金融数据或跨用户外键引用，即使传 `--force-shared-ledgers` 也**绝不强删**，必须通过 `--transfer-ledgers-to`（及按需 `--reassign-member-refs`）移交。
5. **全流程严格事务检验**：任何步骤 `csilk_db_exec_param()` 返回非 0 均立即 `csilk_db_tx_scope_rollback()` 并返回明确错误信息，绝不静默继续。

#### 3.1.4 预留与主仓储衔接

- 保持原有 `mf_auth_repo_delete_user_cascade(void* pool, int64_t user_id)` 签名与返回语义（`0` / `-1`）兼容既有测试；
- 新增 `mf_auth_repo_delete_user_cascade_ex(void* pool, int64_t user_id, char* out_err, size_t out_err_sz)`（返回值：`0` 成功，`-2` 共享账本/跨用户业务冲突拦截，`-1` 数据库/事务异常）。
- `auth_usecase_admin_delete_user()` 改调 `mf_auth_repo_delete_user_cascade_ex()`：命中 `-2` 时映射为业务错误码 `1004` 并透传清晰冲突提示（账本 ID/名称与移交指引），`-1` 映射为 `500`；Web 端与 CLI 共享同一套全表清理与防误删保护。

---

### 3.2 独立 CLI 工具：`backend/tools/delete-user.c`

复用 `reset-password.c` 的数据库配置定位逻辑（`CLI --driver / --dsn > MINEFOLIO_* / DB_* > 默认值`，不读 `config/db.json`）：

#### 子命令设计

```text
delete-user list [--json]
delete-user inspect (<username> | --id <user_id>) [--json]
delete-user delete  (<username> | --id <user_id>) [选项]
delete-user help
```

- **定位用户**：支持位置参数 `<username>`（大小写不敏感匹配 `upper(username) = upper(?)`，同 `reset-password`）或显式 `--id <user_id>`；两者不可同时冲突。
- **核心选项**：
  - `--dry-run`：仅执行 `mf_user_purge_inspect()` 并打印影响汇总、共享账本冲突与拦截原因（等同 `inspect`，不写入任何数据）。
  - `--backup-dir <dir>`：仅对 SQLite（当 DSN 非 `:memory:` 时）在删除前通过 SQLite Online Backup API（`sqlite3_backup_init`/`step`）生成一致性预删快照 `<dir>/pre-delete-<username>-<utc_ts>.db`；默认在非 `--dry-run` 且未传 `--no-backup` 时自动写入 `<db_dir>/.backups/`，**若备份目录不可创建/不可写或备份失败，强制返回退出码 `1` 终止删除**（不静默跳过）。
  - **PostgreSQL 预删备份硬门禁（默认）**：当 `driver=postgres` 且执行非 `--dry-run` 删除时，默认拒绝直接执行（退出码 `1`），提示先使用 `pg_dump` / `scripts/backup.sh` 完成备份，或确认已备份后显式传入 `--no-backup` 放行。
  - `--no-backup`：显式跳过预删备份检查/操作（适用于 CI 临时库，以及 `scripts/delete-user.sh` 已先行调过 `scripts/backup.sh` 后的内部透传）。
  - `--confirm <username>`：显式校验输入的确认用户名与目标用户名一致。
  - `--yes`：跳过交互式终端提示；**非交互（piped stdin）必须同时提供 `--yes` 与 `--confirm <username>`**，交互 TTY 模式会先展示待删表统计，再要求用户输入完整用户名进行双重确认，输入不一致即取消退出。
  - `--force-last-admin`：默认禁止删除系统中最后一个 `role='admin' AND disabled=0` 的用户；仅传入此开关时放行。
  - `--force-shared-ledgers`：若用户拥有的账本仅包含无资产/无交易的空成员关系，允许连带清理并删除账本。
  - `--transfer-ledgers-to <username>`：将该用户拥有的共享账本连同其内归属该用户的账本级业务数据安全过户给另一位现存用户。
  - `--reassign-member-refs`：若目标用户在他人共享账本内建有被其他成员引用的分类/账户/资产，将其移交给对应账本拥有者。
  - `--driver <sqlite|postgres>`、`--dsn <dsn>`、`--json`（以 JSON 输出预览统计或删除结果摘要）。
- **退出码规范**（对标 `reset-password.c`）：
  - `0`: 成功（含 `--dry-run` 无冲突通过）
  - `1`: 运行期数据库 / 备份失败或安全规则阻断（如最后一个管理员、共享账本冲突）
  - `2`: 被用户取消确认或确认用户名不匹配
  - `64`: 参数语法错误
  - `65`: 数据库连接失败
  - `66`: 目标用户或移交接收用户不存在
  - `71`: 非交互环境下缺少 `--yes` + `--confirm <username>`
- **SQLite PRAGMA 对齐**：CLI 打开 SQLite 连接池后立即执行 `PRAGMA foreign_keys=ON; PRAGMA busy_timeout=5000;`，保证与服务进程一致的约束检查和短锁等待。

---

### 3.3 运维脚本与构建集成

1. **`backend/CMakeLists.txt`**：
   - 将 `src/common/user_purge.c` 加入 `minefolio_core` 源文件。
   - 新增可执行目标 `delete-user`（源码 `tools/delete-user.c src/common/user_purge.c`，编译选项与链接库同 `reset-password`，额外链接 `sqlite3` 以供 SQLite Online Backup API 生成一致性快照），并加入单元测试目标 `test_user_purge`。
2. **`Dockerfile`**：
   - `strip backend/build/delete-user` 并 `COPY` 到 `/app/delete-user`（与 `/app/reset-password` 一致）。
3. **`scripts/delete-user.sh` & `scripts/minefolio.sh`**：
   - `scripts/minefolio.sh` 新增 `delete-user` 命令映射，支持 `--host USER@HOST` 远程运维与 `--dry-run`。
   - `scripts/delete-user.sh` 检查容器运行状态后，在真实删除前自动调用 `scripts/backup.sh`（unless `--dry-run` / `--no-backup`）；当 `scripts/backup.sh` 成功后，脚本向容器内 `/app/delete-user` 自动追加 `--no-backup`（避免 SQLite 双重备份并放行 PG 备份硬门禁），交互模式透传 `-it`。

---

## 4. 测试与验证规划

1. **C 单元测试 (`backend/tests/unit/test_user_purge.c`)**：
   - 造完整测试夹具（用户 + 全部 42 张用户关联表行，含此前遗漏的 `savings_goals`、`mcp_server*`、`im_*`，以及全局 `ai_settings`、非目标用户 B 的数据）。
   - 验证 `inspect` / `--dry-run` 返回各表精确计数且不删除任何数据。
   - 验证 `execute` 成功删除目标用户全部关联数据后，42 张用户表归零，全局 `ai_settings` 与用户 B 数据 100% 完好。
   - 验证最后一名活跃管理员保护（默认拒绝，传 `force_last_admin=true` 允许）。
   - 验证共享账本冲突保护（账本内有用户 B 资产时拒绝删除；指定 `transfer_ledgers_to_uid` 后安全移交账本并完成用户 A 删除）。
   - 复用现有 `test_admin_user_management` 与 `test_link.sh` 验证 Web Admin 回归无异常。
2. **CLI 集成自测**：
   - 在测试 DB 上验证 `delete-user list`、`delete-user inspect --json`、`delete-user delete --dry-run`、缺少 `--confirm` 拒绝退出码 `71/2`、自动预删 SQLite 备份文件生成与完整性，以及最终删除成功与残留 0 行校验。
   - 运行 `scripts/check_db_contract.sh`、`scripts/check_migration_versions.sh` 与全套 CTest。

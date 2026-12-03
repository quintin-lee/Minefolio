# 运维 CLI 工具

后端提供两个与 `minefolio` 同源构建的独立运维二进制，均已打包进运行时镜像。

## Password Reset Tool (`reset-password`)

运维 CLI 工具，用于在管理员忘记账号密码（bcrypt 单向哈希无法逆向）时直接重置数据库中的密码。二进制与 `minefolio` 同源构建、同容器打包。

**设计**：
- 不链接 `minefolio_core`，仅链接 csilk (db + bcrypt + json) + SQLite/Postgres 驱动 + OpenSSL + pthread，体积与依赖面最小。
- 哈希算法与 cost 因子（bcrypt cost=12）与 `application/auth/usecases.c` 严格一致，保证写回的 hash 可被 Web 登录路径直接验证。
- 数据库定位解析顺序与 `common/db.c:db_init` 一致：`--driver/--dsn` CLI 参数 > `MINEFOLIO_DB_*`/`DB_*` 环境变量 > 缺省（`config/db.json` 不再被读取，env-only）。

**用法**：
```bash
# 列出所有用户（诊断）
MINEFOLIO_DB_DRIVER=sqlite MINEFOLIO_DB_DSN=./data/minefolio.db ./build/reset-password list

# 重置指定用户密码（交互确认 / 非交互 --yes）
MINEFOLIO_DB_DRIVER=sqlite MINEFOLIO_DB_DSN=./data/minefolio.db \
    ./build/reset-password reset admin --password 'NewPass123' --yes

# 密码文件（避免 argv 泄漏）
./build/reset-password reset admin --password-file /path/to/password.txt --yes

# 密码从 stdin（管道）
printf '%s' 'NewPass456' | ./build/reset-password reset admin --password-stdin --yes

# 验证某密码是否匹配库中 hash（不修改）
./build/reset-password verify admin --password 'NewPass123'

# 关闭 2FA（TOTP + 备用码）
./build/reset-password disable-2fa admin --yes

# 容器内使用（已打包至 /app/reset-password）
docker exec minefolio /app/reset-password list
docker exec minefolio /app/reset-password reset admin --password-file /tmp/pw --yes
```

**行为**：
- `reset` 在单事务中执行：写入新 bcrypt hash → `token_version + 1`（使所有现存 JWT 失效）→ 回读自检（验证新密码可匹配已写回的 hash）。
- `disable-2fa` 清空 `totp_secret`/`totp_enabled`/`totp_backup_codes`，同步 `token_version + 1`。
- `verify` 仅做 `csilk_bcrypt_verify`，不修改数据库。
- `list` 列出 `users` 表全部行（诊断用）。
- 密码长度校验与 `mf_auth_rule_validate_password` 一致（≥6, ≤128）。
- 非交互环境（管道/重定向 stdin）下，若未提供 `--password*` 任一形式，拒绝继续（退出码 71）。

**构建**：`cmake --build build --target reset-password`（与 `minefolio` 同源构建；CMake 已注册为默认目标，`cmake --build build` 自动构建）。

**容器打包**：Dockerfile Stage 3 将 `backend/build/reset-password` 拷入 `/app/reset-password`，运行时镜像无需额外依赖（与 `minefolio` 共享 libsqlite3/libcrypto/libpq5 等）。

## Safe User Deletion Tool (`delete-user`)

运维 CLI 工具与共享级联引擎（`backend/tools/delete-user.c` + `backend/src/common/user_purge*.{h,c}`），用于先备份后在单事务中安全删除用户及其 42 张用户关联表数据，同时保护共享账本成员数据与跨用户外键引用。Web 管理端删除（`mf_auth_repo_delete_user_cascade_ex` -> `usecases_admin.c`）复用同一核心引擎并将策略冲突统一映射为 `code=1004`。

**核心策略与备份门禁**：
- **共享账本（Option 1）**：默认拦截含其他成员/残余成员数据的 owned 账本及被他人引用的成员实体（CLI exit `2`，Web `code=1004`）；传 `--transfer-ledgers-to <username>` 仅过户目标拥有的共享账本（`is_default = 0`）及账本内业务数据，自动处理名称/V036 唯一键冲突；传 `--reassign-member-refs` 按 `assets -> accounts -> categories` 顺序转移跨用户引用的成员实体（含 `WITH RECURSIVE` 祖先分类链传播）。
- **管理员与空共享账本保护**：最后一个活跃管理员（`role='admin' AND disabled=0`）需 `--force-last-admin`；仅含空成员且无数据的 owned 共享账本需 `--force-shared-ledgers`。
- **预删备份**：SQLite 在非 `--dry-run` 下通过 Online Backup API 自动写入 `<db_dir>/.backups/pre-delete-<user>-<utc>.db`（或 `--backup-dir`，不可写时中止 exit `1`）；PostgreSQL 非 `--dry-run` 硬拦截，需先外置备份并传 `--no-backup`。容器封装脚本 `scripts/delete-user.sh`（已集成至 `scripts/minefolio.sh delete-user`）会自动先执行 `scripts/backup.sh` 再以 `--no-backup` 调用 `/app/delete-user`。

**用法**：
```bash
# 列出用户 / 只读影响扫描
./build/delete-user list [--json]
./build/delete-user inspect alice [--json]

# 影响预览（不备份不修改）
./build/delete-user delete alice --dry-run [--json]

# 实际删除（过户共享账本 + 非交互双确认）
./build/delete-user delete alice --transfer-ledgers-to bob --yes --confirm alice

# 容器与主机运维入口
./scripts/minefolio.sh delete-user inspect alice --json
./scripts/minefolio.sh delete-user delete alice --transfer-ledgers-to bob --yes --confirm alice
```

**构建与打包**：`cmake --build build --target delete-user`（不链接 `minefolio_core`）；Dockerfile Stage 3 strip 并拷入 `/app/delete-user`。

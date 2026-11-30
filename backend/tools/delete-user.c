/**
 * @file delete-user.c
 * @brief Minefolio 运维工具：安全预览、备份与级联删除用户及相关数据 (standalone CLI)
 *
 * 复用 `common/user_purge.{h,c}` 共享事务清理引擎，**不链接 `minefolio_core`**，
 * 仅链接 csilk + sqlite3 + crypto + pthread (+ libpq)。
 */

#include <errno.h>
#include <sqlite3.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <csilk/csilk.h>
#include <csilk/drivers/db.h>
#include "common/user_purge.h"

static const char*
env_or_minefolio(const char* key)
{
    static char file_buf[512];
    char        full[128];
    snprintf(full, sizeof(full), "MINEFOLIO_%s_FILE", key);
    const char* fpath = getenv(full);
    if (!fpath || !fpath[0]) {
        snprintf(full, sizeof(full), "%s_FILE", key);
        fpath = getenv(full);
    }
    if (fpath && fpath[0]) {
        FILE* f = fopen(fpath, "r");
        if (f) {
            size_t n = fread(file_buf, 1, sizeof(file_buf) - 1, f);
            fclose(f);
            file_buf[n] = '\0';
            while (n > 0 && (file_buf[n - 1] == '\n' || file_buf[n - 1] == '\r' ||
                             file_buf[n - 1] == ' ' || file_buf[n - 1] == '\t')) {
                file_buf[--n] = '\0';
            }
            if (file_buf[0]) {
                return file_buf;
            }
        }
    }

    if (strncasecmp(key, "MINEFOLIO_", 10) != 0) {
        snprintf(full, sizeof(full), "MINEFOLIO_%s", key);
        const char* v = getenv(full);
        if (v && v[0]) {
            return v;
        }
    }
    const char* v = getenv(key);
    return (v && v[0]) ? v : NULL;
}

static void
resolve_db_config(const char*  driver_arg,
                  const char*  dsn_arg,
                  const char** out_driver,
                  const char** out_dsn)
{
    static char driver_buf[64];
    static char dsn_buf[512];
    driver_buf[0] = '\0';
    dsn_buf[0] = '\0';

    if (driver_arg && driver_arg[0]) {
        snprintf(driver_buf, sizeof(driver_buf), "%s", driver_arg);
    } else {
        const char* drv_env = env_or_minefolio("DB_DRIVER");
        snprintf(driver_buf, sizeof(driver_buf), "%s", drv_env ? drv_env : "sqlite");
    }

    if (dsn_arg && dsn_arg[0]) {
        snprintf(dsn_buf, sizeof(dsn_buf), "%s", dsn_arg);
    } else {
        const char* dsn_env = env_or_minefolio("DB_DSN");
        if (dsn_env) {
            snprintf(dsn_buf, sizeof(dsn_buf), "%s", dsn_env);
        } else if (strcmp(driver_buf, "postgres") == 0) {
            snprintf(dsn_buf, sizeof(dsn_buf), "host=localhost user=minefolio dbname=minefolio");
        } else {
            snprintf(dsn_buf, sizeof(dsn_buf), "./data/minefolio.db");
        }
    }

    *out_driver = driver_buf;
    *out_dsn = dsn_buf;
}

static int
ensure_dir_recursive(const char* dir)
{
    if (!dir || !dir[0]) {
        return -1;
    }
    struct stat st;
    if (stat(dir, &st) == 0) {
        return S_ISDIR(st.st_mode) ? 0 : -1;
    }
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", dir);
    size_t len = strlen(tmp);
    while (len > 1 && tmp[len - 1] == '/') {
        tmp[--len] = '\0';
    }
    for (char* p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
                return -1;
            }
            struct stat pst;
            if (stat(tmp, &pst) != 0 || !S_ISDIR(pst.st_mode)) {
                return -1;
            }
            *p = '/';
        }
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
        return -1;
    }
    return (stat(tmp, &st) == 0 && S_ISDIR(st.st_mode)) ? 0 : -1;
}

static void
sanitize_filename_part(const char* src, char* dst, size_t dst_sz)
{
    size_t w = 0;
    for (size_t i = 0; src && src[i] && w + 1 < dst_sz; i++) {
        char c = src[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_') {
            dst[w++] = c;
        } else {
            dst[w++] = '_';
        }
    }
    if (w == 0 && dst_sz > 1) {
        dst[w++] = 'u';
    }
    dst[w] = '\0';
}

static int
create_sqlite_pre_delete_backup(const char* dsn,
                                const char* backup_dir_arg,
                                const char* username,
                                char*       out_backup_path,
                                size_t      out_sz,
                                char*       err_buf,
                                size_t      err_sz)
{
    if (!dsn || strcmp(dsn, ":memory:") == 0 || strncmp(dsn, "file::memory:", 13) == 0) {
        out_backup_path[0] = '\0';
        return 0;
    }

    char dir_buf[512];
    if (backup_dir_arg && backup_dir_arg[0]) {
        snprintf(dir_buf, sizeof(dir_buf), "%s", backup_dir_arg);
    } else {
        const char* slash = strrchr(dsn, '/');
        if (slash && slash > dsn) {
            size_t dlen = (size_t)(slash - dsn);
            if (dlen >= sizeof(dir_buf) - 16) {
                dlen = sizeof(dir_buf) - 16;
            }
            memcpy(dir_buf, dsn, dlen);
            dir_buf[dlen] = '\0';
            snprintf(dir_buf + dlen, sizeof(dir_buf) - dlen, "/.backups");
        } else {
            snprintf(dir_buf, sizeof(dir_buf), "./.backups");
        }
    }

    if (ensure_dir_recursive(dir_buf) != 0 || access(dir_buf, W_OK | X_OK) != 0) {
        snprintf(err_buf, err_sz, "备份目录不可用或不可写: %s（可传 --no-backup 显式跳过）", dir_buf);
        return -1;
    }

    char safe_uname[64];
    sanitize_filename_part(username, safe_uname, sizeof(safe_uname));
    time_t    now = time(NULL);
    struct tm tm_utc;
    gmtime_r(&now, &tm_utc);
    char ts[32];
    strftime(ts, sizeof(ts), "%Y%m%dT%H%M%SZ", &tm_utc);

    char final_path[640], tmp_path[660];
    snprintf(final_path, sizeof(final_path), "%s/pre-delete-%s-%s.db", dir_buf, safe_uname, ts);
    for (int seq = 1; seq < 1000 && access(final_path, F_OK) == 0; seq++) {
        snprintf(
            final_path, sizeof(final_path), "%s/pre-delete-%s-%s-%d.db", dir_buf, safe_uname, ts, seq);
    }
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%ld", final_path, (long)getpid());

    sqlite3* src = NULL;
    sqlite3* dst = NULL;
    if (sqlite3_open_v2(dsn, &src, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) {
        snprintf(err_buf, err_sz, "打开源 SQLite 数据库做备份失败: %s", src ? sqlite3_errmsg(src) : dsn);
        if (src) {
            sqlite3_close(src);
        }
        return -1;
    }
    sqlite3_busy_timeout(src, 5000);

    if (sqlite3_open_v2(tmp_path, &dst, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) != SQLITE_OK) {
        snprintf(err_buf, err_sz, "创建临时备份文件失败: %s", dst ? sqlite3_errmsg(dst) : tmp_path);
        if (dst) {
            sqlite3_close(dst);
        }
        sqlite3_close(src);
        unlink(tmp_path);
        return -1;
    }

    sqlite3_backup* bkp = sqlite3_backup_init(dst, "main", src, "main");
    if (!bkp) {
        snprintf(err_buf, err_sz, "初始化 SQLite 在线备份失败: %s", sqlite3_errmsg(dst));
        sqlite3_close(dst);
        sqlite3_close(src);
        unlink(tmp_path);
        return -1;
    }
    int brc = sqlite3_backup_step(bkp, -1);
    int frc = sqlite3_backup_finish(bkp);
    sqlite3_close(dst);
    sqlite3_close(src);
    if (brc != SQLITE_DONE || frc != SQLITE_OK) {
        snprintf(err_buf, err_sz, "执行 SQLite 预删备份失败 (step=%d, finish=%d)", brc, frc);
        unlink(tmp_path);
        return -1;
    }
    (void)chmod(tmp_path, 0600);
    if (rename(tmp_path, final_path) != 0) {
        snprintf(err_buf, err_sz, "落地备份文件重命名失败: %s", strerror(errno));
        unlink(tmp_path);
        return -1;
    }
    snprintf(out_backup_path, out_sz, "%s", final_path);
    return 0;
}

static csilk_json_t*
report_to_json(const mf_user_purge_report_t* r)
{
    csilk_json_t* root = csilk_json_object();
    csilk_json_t* uobj = csilk_json_object();
    csilk_json_add_int(uobj, "id", r->user_id);
    csilk_json_add_string(uobj, "username", r->username);
    csilk_json_add_string(uobj, "role", r->role);
    csilk_json_add_bool(uobj, "disabled", r->disabled);
    csilk_json_add_object(root, "user", uobj);

    csilk_json_add_bool(root, "is_last_active_admin", r->is_last_active_admin);
    csilk_json_add_int(root, "active_admin_count", r->active_admin_count);
    csilk_json_add_int(root, "total_related_rows", r->total_related_rows);

    csilk_json_t* tarr = csilk_json_array();
    for (size_t i = 0; i < r->table_count; i++) {
        if (r->tables[i].row_count > 0) {
            csilk_json_t* to = csilk_json_object();
            csilk_json_add_string(to, "table", r->tables[i].table);
            csilk_json_add_int(to, "rows", r->tables[i].row_count);
            csilk_json_array_append(tarr, to);
        }
    }
    csilk_json_add_array(root, "tables", tarr);

    csilk_json_t* sarr = csilk_json_array();
    for (size_t i = 0; i < r->shared_ledger_count; i++) {
        const mf_user_purge_ledger_conflict_t* c = &r->shared_ledgers[i];
        csilk_json_t*                          so = csilk_json_object();
        csilk_json_add_int(so, "ledger_id", c->ledger_id);
        csilk_json_add_string(so, "name", c->name);
        csilk_json_add_bool(so, "is_owner", c->is_owner);
        csilk_json_add_int(so, "owner_id", c->owner_id);
        csilk_json_add_int(so, "other_members", c->other_members);
        csilk_json_add_int(so, "other_accounts", c->other_accounts);
        csilk_json_add_int(so, "other_assets", c->other_assets);
        csilk_json_add_int(so, "other_txs", c->other_txs);
        csilk_json_array_append(sarr, so);
    }
    csilk_json_add_array(root, "shared_ledgers", sarr);
    return root;
}

static void
print_report_human(const mf_user_purge_report_t* r)
{
    printf("用户: id=%lld username=%s role=%s disabled=%s\n",
           (long long)r->user_id,
           r->username,
           r->role,
           r->disabled ? "true" : "false");
    printf("管理员状态: active_admins=%lld last_active_admin=%s\n",
           (long long)r->active_admin_count,
           r->is_last_active_admin ? "YES" : "no");
    printf("关联总行数: %lld\n", (long long)r->total_related_rows);
    for (size_t i = 0; i < r->table_count; i++) {
        if (r->tables[i].row_count > 0) {
            printf("  - %-28s %lld\n", r->tables[i].table, (long long)r->tables[i].row_count);
        }
    }
    if (r->shared_ledger_count > 0) {
        printf("共享账本/跨用户引用冲突 (%zu):\n", r->shared_ledger_count);
        for (size_t i = 0; i < r->shared_ledger_count; i++) {
            const mf_user_purge_ledger_conflict_t* c = &r->shared_ledgers[i];
            printf("  * ledger_id=%lld (%s) owner=%s other_members=%lld other_accounts=%lld "
                   "other_assets=%lld other_refs=%lld\n",
                   (long long)c->ledger_id,
                   c->name,
                   c->is_owner ? "self" : "other",
                   (long long)c->other_members,
                   (long long)c->other_accounts,
                   (long long)c->other_assets,
                   (long long)c->other_txs);
        }
    }
}

static int
cmd_list(csilk_db_pool_t* pool, bool json_out)
{
    csilk_json_t* rows = csilk_db_query_param_json(
        pool,
        "SELECT id, username, COALESCE(role, 'user') AS role, COALESCE(disabled, 0) AS disabled, "
        "COALESCE(CAST(created_at AS TEXT), '') AS created_at FROM users ORDER BY id ASC",
        (const char*[]){NULL});
    if (!rows) {
        fprintf(stderr, "查询 users 表失败\n");
        return 1;
    }

    size_t n = csilk_json_array_size(rows);
    if (json_out) {
        csilk_json_t* root = csilk_json_object();
        csilk_json_t* arr = csilk_json_array();
        for (size_t i = 0; i < n; i++) {
            const csilk_json_t* r = csilk_json_array_get(rows, i);
            const char*         uname = csilk_json_get_string(r, "username");
            const char*         rl = csilk_json_get_string(r, "role");
            const char*         cat = csilk_json_get_string(r, "created_at");
            csilk_json_t*       u = csilk_json_object();
            csilk_json_add_int(u, "id", csilk_json_as_int64(csilk_json_get(r, "id"), 0));
            csilk_json_add_string(u, "username", uname ? uname : "");
            csilk_json_add_string(u, "role", rl ? rl : "user");
            csilk_json_add_bool(u, "disabled", csilk_json_as_int64(csilk_json_get(r, "disabled"), 0) != 0);
            csilk_json_add_string(u, "created_at", cat ? cat : "");
            csilk_json_array_append(arr, u);
        }
        csilk_json_add_array(root, "users", arr);
        char* s = csilk_json_serialize(root, NULL);
        printf("%s\n", s ? s : "{\"users\":[]}");
        free(s);
        csilk_json_free(root);
        csilk_json_free(rows);
        return 0;
    }

    if (n == 0) {
        printf("(users 表为空)\n");
        csilk_json_free(rows);
        return 0;
    }
    printf("%-6s %-22s %-8s %-10s %s\n", "ID", "USERNAME", "ROLE", "DISABLED", "CREATED_AT");
    for (size_t i = 0; i < n; i++) {
        const csilk_json_t* r = csilk_json_array_get(rows, i);
        const char*         uname = csilk_json_get_string(r, "username");
        const char*         rl = csilk_json_get_string(r, "role");
        const char*         cat = csilk_json_get_string(r, "created_at");
        printf("%-6lld %-22s %-8s %-10s %s\n",
               (long long)csilk_json_as_int64(csilk_json_get(r, "id"), 0),
               uname ? uname : "(null)",
               rl ? rl : "user",
               csilk_json_as_int64(csilk_json_get(r, "disabled"), 0) ? "yes" : "no",
               cat ? cat : "-");
    }
    csilk_json_free(rows);
    return 0;
}

static void
print_help(const char* prog)
{
    printf("%s — Minefolio 安全删除用户及相关数据运维工具\n\n", prog);
    printf("用法:\n");
    printf("  %s list [--json]\n", prog);
    printf("  %s inspect (<username> | --id <user_id>) [--json]\n", prog);
    printf("  %s delete (<username> | --id <user_id>) [选项]\n", prog);
    printf("  %s help\n\n", prog);
    printf("选项:\n");
    printf("  --id <user_id>                 按用户 ID 指定目标\n");
    printf("  --dry-run                      仅预览影响范围与冲突检查，不修改数据库\n");
    printf("  --backup-dir <dir>             SQLite 预删快照目录（默认 <db_dir>/.backups）\n");
    printf("  --no-backup                    显式跳过预删备份（PG 环境非 dry-run 必须提供）\n");
    printf("  --confirm <username>           显式确认待删用户名（非交互模式必须提供）\n");
    printf("  --yes                          跳过交互提示（非交互模式需配 --confirm）\n");
    printf("  --force-last-admin             允许删除唯一活跃管理员\n");
    printf("  --force-shared-ledgers         允许删除仅含空成员的 owned 共享账本\n");
    printf("  --transfer-ledgers-to <user>   将目标拥有的共享账本及账本内业务数据过户给指定用户\n");
    printf("  --reassign-member-refs         将他人账本中被他人引用的成员实体过户给账本 owner\n");
    printf("  --driver <sqlite|postgres>     数据库驱动（默认 MINEFOLIO_DB_DRIVER / sqlite）\n");
    printf("  --dsn <dsn>                    数据源（默认 MINEFOLIO_DB_DSN）\n");
    printf("  --json                         以 JSON 格式输出结果\n");
}

int
main(int argc, char** argv)
{
    const char* prog = (argc > 0 && argv[0]) ? argv[0] : "delete-user";
    if (argc < 2) {
        print_help(prog);
        return 64;
    }

    const char* sub = argv[1];
    if (strcmp(sub, "help") == 0 || strcmp(sub, "-h") == 0 || strcmp(sub, "--help") == 0) {
        print_help(prog);
        return 0;
    }

    const char* target_username = NULL;
    int64_t     target_id_arg = 0;
    const char* driver_arg = NULL;
    const char* dsn_arg = NULL;
    const char* backup_dir_arg = NULL;
    const char* confirm_arg = NULL;
    const char* transfer_to_arg = NULL;
    bool        json_out = false;
    bool        dry_run = false;
    bool        no_backup = false;
    bool        assume_yes = false;
    bool        force_last_admin = false;
    bool        force_shared_ledgers = false;
    bool        reassign_member_refs = false;

    for (int i = 2; i < argc; i++) {
        const char* a = argv[i];
        if (strcmp(a, "--id") == 0 && i + 1 < argc) {
            char* endp = NULL;
            target_id_arg = strtoll(argv[++i], &endp, 10);
            if (!endp || *endp != '\0' || target_id_arg <= 0) {
                fprintf(stderr, "无效的 --id 参数\n");
                return 64;
            }
        } else if (strcmp(a, "--driver") == 0 && i + 1 < argc) {
            driver_arg = argv[++i];
        } else if (strcmp(a, "--dsn") == 0 && i + 1 < argc) {
            dsn_arg = argv[++i];
        } else if (strcmp(a, "--backup-dir") == 0 && i + 1 < argc) {
            backup_dir_arg = argv[++i];
        } else if (strcmp(a, "--confirm") == 0 && i + 1 < argc) {
            confirm_arg = argv[++i];
        } else if (strcmp(a, "--transfer-ledgers-to") == 0 && i + 1 < argc) {
            transfer_to_arg = argv[++i];
        } else if (strcmp(a, "--json") == 0) {
            json_out = true;
        } else if (strcmp(a, "--dry-run") == 0) {
            dry_run = true;
        } else if (strcmp(a, "--no-backup") == 0) {
            no_backup = true;
        } else if (strcmp(a, "--yes") == 0) {
            assume_yes = true;
        } else if (strcmp(a, "--force-last-admin") == 0) {
            force_last_admin = true;
        } else if (strcmp(a, "--force-shared-ledgers") == 0) {
            force_shared_ledgers = true;
        } else if (strcmp(a, "--reassign-member-refs") == 0) {
            reassign_member_refs = true;
        } else if (a[0] != '-' && !target_username) {
            target_username = a;
        } else {
            fprintf(stderr, "未知或缺少值的参数: %s\n", a);
            return 64;
        }
    }

    const char* driver = NULL;
    const char* dsn = NULL;
    resolve_db_config(driver_arg, dsn_arg, &driver, &dsn);

    bool is_list = (strcmp(sub, "list") == 0);
    bool is_inspect = (strcmp(sub, "inspect") == 0);
    bool is_delete = (strcmp(sub, "delete") == 0);
    if (!is_list && !is_inspect && !is_delete) {
        fprintf(stderr, "未知子命令: %s\n", sub);
        return 64;
    }

    if ((is_inspect || is_delete) &&
        ((!target_username && target_id_arg <= 0) || (target_username && target_id_arg > 0))) {
        fprintf(stderr, "%s 需要单一目标: <username> 或 --id <user_id>\n", sub);
        return 64;
    }

    if (is_delete && !dry_run && strcmp(driver, "postgres") == 0 && !no_backup) {
        fprintf(stderr,
                "PostgreSQL 安全护栏: 真实删除前请先用 pg_dump / scripts/backup.sh 备份数据库，"
                "确认后请显式传入 --no-backup\n");
        return 1;
    }

    csilk_db_init();
    csilk_db_pool_t* pool = csilk_db_pool_new_ex(driver, dsn, 1);
    if (!pool) {
        fprintf(stderr, "无法连接数据库 driver=%s\n", driver);
        return 65;
    }
    if (strcmp(driver, "sqlite") == 0) {
        (void)csilk_db_exec_param(pool, "PRAGMA foreign_keys = ON", (const char*[]){NULL});
        (void)csilk_db_exec_param(pool, "PRAGMA busy_timeout = 5000", (const char*[]){NULL});
    }

    if (is_list) {
        int rc = cmd_list(pool, json_out);
        csilk_db_pool_free(pool);
        return rc;
    }

    int64_t target_uid = 0;
    char    resolved_uname[64] = {0};
    int     fr = mf_user_purge_find_user(pool,
                                     target_username,
                                     target_id_arg,
                                     &target_uid,
                                     resolved_uname,
                                     sizeof(resolved_uname),
                                     NULL,
                                     0,
                                     NULL);
    if (fr != 0 || target_uid <= 0) {
        fprintf(stderr, "目标用户未找到\n");
        csilk_db_pool_free(pool);
        return fr == 1 ? 66 : 1;
    }

    char                   err[1024] = {0};
    mf_user_purge_report_t report = {0};
    int                    irc = mf_user_purge_inspect(pool, target_uid, &report, err, sizeof(err));
    if (irc != 0) {
        fprintf(stderr, "扫描用户数据失败: %s\n", err);
        csilk_db_pool_free(pool);
        return (irc == -3) ? 66 : 1;
    }

    if (is_inspect || (is_delete && dry_run)) {
        if (json_out) {
            csilk_json_t* root = report_to_json(&report);
            if (is_delete) {
                csilk_json_add_bool(root, "dry_run", true);
                csilk_json_add_bool(root, "deleted", false);
            }
            char* s = csilk_json_serialize(root, NULL);
            printf("%s\n", s ? s : "{}");
            free(s);
            csilk_json_free(root);
        } else {
            if (dry_run) {
                printf("[DRY-RUN] 仅预览，不会执行任何删除或备份操作\n");
            }
            print_report_human(&report);
        }
        mf_user_purge_report_free(&report);
        csilk_db_pool_free(pool);
        return 0;
    }

    /* 校验移交目标 */
    int64_t recipient_uid = 0;
    if (transfer_to_arg && transfer_to_arg[0]) {
        int rr = mf_user_purge_find_user(
            pool, transfer_to_arg, 0, &recipient_uid, NULL, 0, NULL, 0, NULL);
        if (rr != 0 || recipient_uid <= 0) {
            fprintf(stderr, "过户接收用户不存在: %s\n", transfer_to_arg);
            mf_user_purge_report_free(&report);
            csilk_db_pool_free(pool);
            return 66;
        }
    }

    /* 非交互与双重用户名确认护栏 */
    if (!isatty(fileno(stdin))) {
        if (!assume_yes || !confirm_arg) {
            fprintf(stderr, "非交互环境必须同时提供 --yes 与 --confirm <username>\n");
            mf_user_purge_report_free(&report);
            csilk_db_pool_free(pool);
            return 71;
        }
    }
    if (confirm_arg) {
        if (strcmp(confirm_arg, resolved_uname) != 0) {
            fprintf(stderr, "确认用户名不匹配（输入=%s, 目标=%s），已取消\n", confirm_arg, resolved_uname);
            mf_user_purge_report_free(&report);
            csilk_db_pool_free(pool);
            return 2;
        }
    } else if (!assume_yes) {
        print_report_human(&report);
        printf("请输入待删用户名 '%s' 以确认永久删除: ", resolved_uname);
        fflush(stdout);
        char line[128] = {0};
        if (!fgets(line, sizeof(line), stdin)) {
            mf_user_purge_report_free(&report);
            csilk_db_pool_free(pool);
            return 2;
        }
        size_t ln = strlen(line);
        while (ln > 0 && (line[ln - 1] == '\n' || line[ln - 1] == '\r')) {
            line[--ln] = '\0';
        }
        if (strcmp(line, resolved_uname) != 0) {
            fprintf(stderr, "用户名输入不一致，已取消\n");
            mf_user_purge_report_free(&report);
            csilk_db_pool_free(pool);
            return 2;
        }
    }

    /* 备份目录先检查与执行（必须在清理事务前落盘并成功） */
    char backup_file[640] = {0};
    if (strcmp(driver, "sqlite") == 0 && !no_backup) {
        if (create_sqlite_pre_delete_backup(
                dsn, backup_dir_arg, resolved_uname, backup_file, sizeof(backup_file), err, sizeof(err)) !=
            0) {
            fprintf(stderr, "预删备份失败: %s\n", err);
            mf_user_purge_report_free(&report);
            csilk_db_pool_free(pool);
            return 1;
        }
    }

    mf_user_purge_report_free(&report);

    mf_user_purge_options_t opts = {
        .force_last_admin = force_last_admin,
        .force_shared_ledgers = force_shared_ledgers,
        .reassign_member_refs = reassign_member_refs,
        .transfer_ledgers_to_uid = recipient_uid,
        .skip_admin_guard = false,
    };

    mf_user_purge_report_t before = {0};
    int                    erc = mf_user_purge_execute(pool, target_uid, &opts, &before, err, sizeof(err));
    if (erc != 0) {
        fprintf(stderr, "删除失败: %s\n", err);
        csilk_db_pool_free(pool);
        return (erc == -3) ? 66 : 1;
    }

    if (json_out) {
        csilk_json_t* root = report_to_json(&before);
        csilk_json_add_bool(root, "dry_run", false);
        csilk_json_add_bool(root, "deleted", true);
        csilk_json_add_string(root, "backup_file", backup_file);
        char* s = csilk_json_serialize(root, NULL);
        printf("%s\n", s ? s : "{}");
        free(s);
        csilk_json_free(root);
    } else {
        printf("[OK] 已安全删除用户 '%s' (id=%lld)，共清理关联记录 %lld 条\n",
               before.username,
               (long long)before.user_id,
               (long long)before.total_related_rows);
        if (backup_file[0]) {
            printf("[OK] 预删备份: %s\n", backup_file);
        }
    }

    mf_user_purge_report_free(&before);
    csilk_db_pool_free(pool);
    return 0;
}

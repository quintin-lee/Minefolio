/**
 * @file user_purge_transfer.c
 * @brief 共享账本数据安全过户与跨用户外键重绑辅助实现
 */

#include "common/user_purge_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int
query_id_str_list(csilk_db_pool_t* pool,
                  const char*      sql,
                  const char**     params,
                  int64_t**        out_ids,
                  size_t*          out_cnt)
{
    *out_ids = NULL;
    *out_cnt = 0;
    csilk_json_t* rows = csilk_db_query_param_json(pool, sql, params);
    if (!rows) {
        return -1;
    }
    size_t n = csilk_json_array_size(rows);
    if (n > 0) {
        int64_t* ids = (int64_t*)calloc(n, sizeof(int64_t));
        if (!ids) {
            csilk_json_free(rows);
            return -1;
        }
        for (size_t i = 0; i < n; i++) {
            ids[i] = csilk_json_as_int64(csilk_json_get(csilk_json_array_get(rows, i), "id"), 0);
        }
        *out_ids = ids;
        *out_cnt = n;
    }
    csilk_json_free(rows);
    return 0;
}

static int
merge_or_reparent_children_of_cat(csilk_db_pool_t* pool,
                                  int64_t          ledger_id,
                                  int64_t          old_parent_id,
                                  int64_t          new_parent_id,
                                  int64_t          to_uid,
                                  char*            err_buf,
                                  size_t           err_sz)
{
    char ls[32], ops[32], nps[32], tus[32];
    snprintf(ls, sizeof(ls), "%lld", (long long)ledger_id);
    snprintf(ops, sizeof(ops), "%lld", (long long)old_parent_id);
    snprintf(nps, sizeof(nps), "%lld", (long long)new_parent_id);
    snprintf(tus, sizeof(tus), "%lld", (long long)to_uid);

    csilk_json_t* children = csilk_db_query_param_json(
        pool,
        "SELECT id, name, type FROM categories WHERE ledger_id = ? AND parent_id = ? ORDER BY id",
        (const char*[]){ls, ops, NULL});
    if (!children) {
        snprintf(err_buf, err_sz, "查询子分类失败");
        return -1;
    }

    size_t n = csilk_json_array_size(children);
    for (size_t i = 0; i < n; i++) {
        const csilk_json_t* ch = csilk_json_array_get(children, i);
        int64_t             cid = csilk_json_as_int64(csilk_json_get(ch, "id"), 0);
        const char*         cname = csilk_json_get_string(ch, "name");
        const char*         ctype = csilk_json_get_string(ch, "type");
        if (cid <= 0 || !cname || !ctype) {
            continue;
        }
        char cs[32];
        snprintf(cs, sizeof(cs), "%lld", (long long)cid);

        csilk_json_t* dup = csilk_db_query_param_json(
            pool,
            "SELECT id FROM categories WHERE ledger_id = ? AND parent_id = ? AND type = ? AND "
            "name = ? AND id != ? LIMIT 1",
            (const char*[]){ls, nps, ctype, cname, cs, NULL});
        if (!dup) {
            csilk_json_free(children);
            snprintf(err_buf, err_sz, "检查目标子分类冲突失败");
            return -1;
        }

        if (csilk_json_array_size(dup) > 0) {
            int64_t canon_child =
                csilk_json_as_int64(csilk_json_get(csilk_json_array_get(dup, 0), "id"), 0);
            csilk_json_free(dup);
            char ccs[32];
            snprintf(ccs, sizeof(ccs), "%lld", (long long)canon_child);

            if (merge_or_reparent_children_of_cat(
                    pool, ledger_id, cid, canon_child, to_uid, err_buf, err_sz) != 0) {
                csilk_json_free(children);
                return -1;
            }

            const char* fk_updates[] = {
                "UPDATE assets SET category_id = ? WHERE category_id = ?",
                "UPDATE transactions SET category_id = ? WHERE category_id = ?",
                "UPDATE daily_expenses SET category_id = ? WHERE category_id = ?",
                "UPDATE import_rules SET category_id = ? WHERE category_id = ?",
                NULL};
            for (int j = 0; fk_updates[j]; j++) {
                if (mf_user_purge_exec_checked(pool,
                                               "remap child category FK",
                                               fk_updates[j],
                                               (const char*[]){ccs, cs, NULL},
                                               err_buf,
                                               err_sz) != 0) {
                    csilk_json_free(children);
                    return -1;
                }
            }
            if (mf_user_purge_exec_checked(
                    pool,
                    "dedup child category budget",
                    "DELETE FROM budgets WHERE category_id = ? AND EXISTS ("
                    "SELECT 1 FROM budgets b2 WHERE b2.user_id = budgets.user_id "
                    "AND b2.ledger_id = budgets.ledger_id AND b2.category_id = ?)",
                    (const char*[]){cs, ccs, NULL},
                    err_buf,
                    err_sz) != 0 ||
                mf_user_purge_exec_checked(
                    pool,
                    "remap child category budget",
                    "UPDATE budgets SET category_id = ? WHERE category_id = ?",
                    (const char*[]){ccs, cs, NULL},
                    err_buf,
                    err_sz) != 0 ||
                mf_user_purge_exec_checked(pool,
                                           "delete merged child category",
                                           "DELETE FROM categories WHERE id = ?",
                                           (const char*[]){cs, NULL},
                                           err_buf,
                                           err_sz) != 0) {
                csilk_json_free(children);
                return -1;
            }
        } else {
            csilk_json_free(dup);
            /* 处理 UNIQUE(user_id, name, parent_id) 跨 type 同名冲突 */
            int64_t name_clash = 0;
            if (mf_user_purge_query_i64(
                    pool,
                    "SELECT COUNT(*) AS v FROM categories WHERE user_id = ? AND parent_id = ? AND "
                    "name = ? AND id != ?",
                    (const char*[]){tus, nps, cname, cs, NULL},
                    &name_clash) != 0) {
                csilk_json_free(children);
                snprintf(err_buf, err_sz, "检查子分类唯一键冲突失败");
                return -1;
            }
            if (name_clash > 0) {
                char renamed[256];
                snprintf(renamed, sizeof(renamed), "%s (%s)", cname, ctype);
                if (mf_user_purge_exec_checked(
                        pool,
                        "disambiguate child category name",
                        "UPDATE categories SET name = ?, parent_id = ?, user_id = ? WHERE id = ?",
                        (const char*[]){renamed, nps, tus, cs, NULL},
                        err_buf,
                        err_sz) != 0) {
                    csilk_json_free(children);
                    return -1;
                }
            } else if (mf_user_purge_exec_checked(
                           pool,
                           "reparent child category",
                           "UPDATE categories SET parent_id = ?, user_id = ? WHERE id = ?",
                           (const char*[]){nps, tus, cs, NULL},
                           err_buf,
                           err_sz) != 0) {
                csilk_json_free(children);
                return -1;
            }
        }
    }
    csilk_json_free(children);
    return 0;
}

static int
transfer_categories_in_ledger(csilk_db_pool_t* pool,
                              int64_t          ledger_id,
                              int64_t          from_uid,
                              int64_t          to_uid,
                              bool             only_cross_refs,
                              char*            err_buf,
                              size_t           err_sz)
{
    char ls[32], fus[32], tus[32];
    snprintf(ls, sizeof(ls), "%lld", (long long)ledger_id);
    snprintf(fus, sizeof(fus), "%lld", (long long)from_uid);
    snprintf(tus, sizeof(tus), "%lld", (long long)to_uid);

    for (int iter = 0; iter < 16; iter++) {
        const char* sql =
            only_cross_refs
                ? "SELECT c.id, c.name, c.type, COALESCE(c.parent_id, 0) AS pid "
                  "FROM categories c "
                  "WHERE c.ledger_id = ? AND c.user_id = ? "
                  "AND (c.parent_id IS NULL OR c.parent_id NOT IN ("
                  "  SELECT p.id FROM categories p WHERE p.ledger_id = ? AND p.user_id = ?)) "
                  "AND ("
                  "  EXISTS (SELECT 1 FROM assets a WHERE a.category_id = c.id AND a.user_id != ?) "
                  "  OR EXISTS (SELECT 1 FROM transactions t WHERE t.category_id = c.id AND t.user_id != ?) "
                  "  OR EXISTS (SELECT 1 FROM daily_expenses e WHERE e.category_id = c.id AND e.user_id != ?) "
                  "  OR EXISTS (SELECT 1 FROM budgets b WHERE b.category_id = c.id AND b.user_id != ?) "
                  "  OR EXISTS (SELECT 1 FROM import_rules r WHERE r.category_id = c.id AND r.user_id != ?) "
                  "  OR EXISTS (SELECT 1 FROM categories ch WHERE ch.parent_id = c.id AND ch.user_id != ?)) "
                  "ORDER BY c.id"
                : "SELECT c.id, c.name, c.type, COALESCE(c.parent_id, 0) AS pid "
                  "FROM categories c "
                  "WHERE c.ledger_id = ? AND c.user_id = ? "
                  "AND (c.parent_id IS NULL OR c.parent_id NOT IN ("
                  "  SELECT p.id FROM categories p WHERE p.ledger_id = ? AND p.user_id = ?)) "
                  "ORDER BY c.id";

        const char*   p4[] = {ls, fus, ls, fus, NULL};
        const char*   p10[] = {ls, fus, ls, fus, fus, fus, fus, fus, fus, fus, NULL};
        csilk_json_t* rows = csilk_db_query_param_json(pool, sql, only_cross_refs ? p10 : p4);
        if (!rows) {
            snprintf(err_buf, err_sz, "查询待过户分类失败");
            return -1;
        }
        size_t n = csilk_json_array_size(rows);
        if (n == 0) {
            csilk_json_free(rows);
            return 0;
        }

        for (size_t i = 0; i < n; i++) {
            const csilk_json_t* r = csilk_json_array_get(rows, i);
            int64_t             cid = csilk_json_as_int64(csilk_json_get(r, "id"), 0);
            const char*         cname = csilk_json_get_string(r, "name");
            const char*         ctype = csilk_json_get_string(r, "type");
            int64_t             pid = csilk_json_as_int64(csilk_json_get(r, "pid"), 0);
            if (cid <= 0 || !cname || !ctype) {
                continue;
            }
            char cs[32], ps[32];
            snprintf(cs, sizeof(cs), "%lld", (long long)cid);
            snprintf(ps, sizeof(ps), "%lld", (long long)pid);

            csilk_json_t* dup = csilk_db_query_param_json(
                pool,
                "SELECT id FROM categories WHERE ledger_id = ? AND COALESCE(parent_id, 0) = ? "
                "AND type = ? AND name = ? AND user_id = ? AND id != ? LIMIT 1",
                (const char*[]){ls, ps, ctype, cname, tus, cs, NULL});
            if (!dup) {
                csilk_json_free(rows);
                snprintf(err_buf, err_sz, "查询接收方同名分类失败");
                return -1;
            }

            if (csilk_json_array_size(dup) > 0) {
                int64_t canon_id =
                    csilk_json_as_int64(csilk_json_get(csilk_json_array_get(dup, 0), "id"), 0);
                csilk_json_free(dup);
                char cns[32];
                snprintf(cns, sizeof(cns), "%lld", (long long)canon_id);

                if (merge_or_reparent_children_of_cat(
                        pool, ledger_id, cid, canon_id, to_uid, err_buf, err_sz) != 0) {
                    csilk_json_free(rows);
                    return -1;
                }

                const char* remaps[] = {
                    "UPDATE assets SET category_id = ? WHERE category_id = ?",
                    "UPDATE transactions SET category_id = ? WHERE category_id = ?",
                    "UPDATE daily_expenses SET category_id = ? WHERE category_id = ?",
                    "UPDATE import_rules SET category_id = ? WHERE category_id = ?",
                    NULL};
                for (int j = 0; remaps[j]; j++) {
                    if (mf_user_purge_exec_checked(pool,
                                                   "remap category FK",
                                                   remaps[j],
                                                   (const char*[]){cns, cs, NULL},
                                                   err_buf,
                                                   err_sz) != 0) {
                        csilk_json_free(rows);
                        return -1;
                    }
                }
                if (mf_user_purge_exec_checked(
                        pool,
                        "dedup merged category budget",
                        "DELETE FROM budgets WHERE category_id = ? AND EXISTS ("
                        "SELECT 1 FROM budgets b2 WHERE b2.user_id = budgets.user_id "
                        "AND b2.ledger_id = budgets.ledger_id AND b2.category_id = ?)",
                        (const char*[]){cs, cns, NULL},
                        err_buf,
                        err_sz) != 0 ||
                    mf_user_purge_exec_checked(
                        pool,
                        "remap merged category budget",
                        "UPDATE budgets SET category_id = ? WHERE category_id = ?",
                        (const char*[]){cns, cs, NULL},
                        err_buf,
                        err_sz) != 0 ||
                    mf_user_purge_exec_checked(pool,
                                               "delete duplicate category",
                                               "DELETE FROM categories WHERE id = ?",
                                               (const char*[]){cs, NULL},
                                               err_buf,
                                               err_sz) != 0) {
                    csilk_json_free(rows);
                    return -1;
                }
            } else {
                csilk_json_free(dup);
                if (pid > 0) {
                    int64_t clash = 0;
                    if (mf_user_purge_query_i64(
                            pool,
                            "SELECT COUNT(*) AS v FROM categories WHERE user_id = ? AND name = ? AND "
                            "parent_id = ? AND id != ?",
                            (const char*[]){tus, cname, ps, cs, NULL},
                            &clash) != 0) {
                        csilk_json_free(rows);
                        snprintf(err_buf, err_sz, "检查分类唯一约束失败");
                        return -1;
                    }
                    if (clash > 0) {
                        char alt[256];
                        snprintf(alt, sizeof(alt), "%s (%s)", cname, ctype);
                        if (mf_user_purge_exec_checked(
                                pool,
                                "rename category before transfer",
                                "UPDATE categories SET name = ?, user_id = ? WHERE id = ?",
                                (const char*[]){alt, tus, cs, NULL},
                                err_buf,
                                err_sz) != 0) {
                            csilk_json_free(rows);
                            return -1;
                        }
                        continue;
                    }
                }
                if (mf_user_purge_exec_checked(pool,
                                               "transfer category owner",
                                               "UPDATE categories SET user_id = ? WHERE id = ?",
                                               (const char*[]){tus, cs, NULL},
                                               err_buf,
                                               err_sz) != 0) {
                    csilk_json_free(rows);
                    return -1;
                }
            }
        }
        csilk_json_free(rows);
    }

    snprintf(err_buf, err_sz, "分类层级过深，无法完成过户合并");
    return -1;
}

static int
transfer_accounts_in_ledger(csilk_db_pool_t* pool,
                            int64_t          ledger_id,
                            int64_t          from_uid,
                            const char*      from_username,
                            int64_t          to_uid,
                            bool             only_cross_refs,
                            char*            err_buf,
                            size_t           err_sz)
{
    char ls[32], fus[32], tus[32];
    snprintf(ls, sizeof(ls), "%lld", (long long)ledger_id);
    snprintf(fus, sizeof(fus), "%lld", (long long)from_uid);
    snprintf(tus, sizeof(tus), "%lld", (long long)to_uid);

    const char* sql =
        only_cross_refs
            ? "SELECT a.id, a.name FROM accounts a "
              "WHERE a.ledger_id = ? AND a.user_id = ? "
              "AND EXISTS (SELECT 1 FROM assets ast WHERE ast.account_id = a.id AND ast.user_id != ?) "
              "ORDER BY a.id"
            : "SELECT a.id, a.name FROM accounts a WHERE a.ledger_id = ? AND a.user_id = ? ORDER BY a.id";

    const char*   p2[] = {ls, fus, NULL};
    const char*   p3[] = {ls, fus, fus, NULL};
    csilk_json_t* rows = csilk_db_query_param_json(pool, sql, only_cross_refs ? p3 : p2);
    if (!rows) {
        snprintf(err_buf, err_sz, "查询待过户账户失败");
        return -1;
    }

    size_t n = csilk_json_array_size(rows);
    for (size_t i = 0; i < n; i++) {
        const csilk_json_t* r = csilk_json_array_get(rows, i);
        int64_t             aid = csilk_json_as_int64(csilk_json_get(r, "id"), 0);
        const char*         aname = csilk_json_get_string(r, "name");
        if (aid <= 0 || !aname) {
            continue;
        }
        char as[32];
        snprintf(as, sizeof(as), "%lld", (long long)aid);

        char candidate[256];
        snprintf(candidate, sizeof(candidate), "%s", aname);
        int suffix = 0;
        while (1) {
            int64_t clash = 0;
            if (mf_user_purge_query_i64(
                    pool,
                    "SELECT COUNT(*) AS v FROM accounts WHERE user_id = ? AND ledger_id = ? "
                    "AND name = ? AND id != ?",
                    (const char*[]){tus, ls, candidate, as, NULL},
                    &clash) != 0) {
                csilk_json_free(rows);
                snprintf(err_buf, err_sz, "校验过户账户名称唯一性失败");
                return -1;
            }
            if (clash == 0) {
                break;
            }
            suffix++;
            if (suffix == 1) {
                snprintf(candidate,
                         sizeof(candidate),
                         "%s (%s)",
                         aname,
                         (from_username && from_username[0]) ? from_username : "transferred");
            } else {
                snprintf(candidate,
                         sizeof(candidate),
                         "%s (%s #%d)",
                         aname,
                         (from_username && from_username[0]) ? from_username : "transferred",
                         suffix);
            }
        }

        if (mf_user_purge_exec_checked(pool,
                                       "transfer account owner",
                                       "UPDATE accounts SET user_id = ?, name = ? WHERE id = ?",
                                       (const char*[]){tus, candidate, as, NULL},
                                       err_buf,
                                       err_sz) != 0) {
            csilk_json_free(rows);
            return -1;
        }
    }
    csilk_json_free(rows);
    return 0;
}

static int
transfer_tags_for_ledger_expenses(csilk_db_pool_t* pool,
                                  int64_t          ledger_id,
                                  int64_t          from_uid,
                                  int64_t          to_uid,
                                  char*            err_buf,
                                  size_t           err_sz)
{
    char ls[32], fus[32], tus[32];
    snprintf(ls, sizeof(ls), "%lld", (long long)ledger_id);
    snprintf(fus, sizeof(fus), "%lld", (long long)from_uid);
    snprintf(tus, sizeof(tus), "%lld", (long long)to_uid);

    csilk_json_t* rows = csilk_db_query_param_json(
        pool,
        "SELECT DISTINCT t.id, t.name, COALESCE(t.color, '') AS color "
        "FROM tags t "
        "JOIN expense_tags et ON et.tag_id = t.id "
        "JOIN daily_expenses e ON e.id = et.expense_id "
        "WHERE t.user_id = ? AND e.user_id = ? AND e.ledger_id = ?",
        (const char*[]){fus, fus, ls, NULL});
    if (!rows) {
        snprintf(err_buf, err_sz, "查询过户消费标签失败");
        return -1;
    }

    size_t n = csilk_json_array_size(rows);
    for (size_t i = 0; i < n; i++) {
        const csilk_json_t* r = csilk_json_array_get(rows, i);
        int64_t             src_tid = csilk_json_as_int64(csilk_json_get(r, "id"), 0);
        const char*         tname = csilk_json_get_string(r, "name");
        const char*         tcolor = csilk_json_get_string(r, "color");
        if (src_tid <= 0 || !tname) {
            continue;
        }
        char sts[32];
        snprintf(sts, sizeof(sts), "%lld", (long long)src_tid);

        csilk_json_t* dst = csilk_db_query_param_json(
            pool,
            "SELECT id FROM tags WHERE user_id = ? AND name = ? LIMIT 1",
            (const char*[]){tus, tname, NULL});
        if (!dst) {
            csilk_json_free(rows);
            snprintf(err_buf, err_sz, "查询接收人同名标签失败");
            return -1;
        }
        int64_t dst_tid = 0;
        if (csilk_json_array_size(dst) > 0) {
            dst_tid = csilk_json_as_int64(csilk_json_get(csilk_json_array_get(dst, 0), "id"), 0);
        }
        csilk_json_free(dst);

        if (dst_tid <= 0) {
            int64_t outside_cnt = 0;
            if (mf_user_purge_query_i64(
                    pool,
                    "SELECT COUNT(*) AS v FROM expense_tags et "
                    "JOIN daily_expenses e ON e.id = et.expense_id "
                    "WHERE et.tag_id = ? AND e.user_id = ? AND COALESCE(e.ledger_id, 0) != ?",
                    (const char*[]){sts, fus, ls, NULL},
                    &outside_cnt) != 0) {
                csilk_json_free(rows);
                snprintf(err_buf, err_sz, "检查标签跨账本引用失败");
                return -1;
            }
            if (outside_cnt == 0) {
                if (mf_user_purge_exec_checked(pool,
                                               "transfer tag owner",
                                               "UPDATE tags SET user_id = ? WHERE id = ?",
                                               (const char*[]){tus, sts, NULL},
                                               err_buf,
                                               err_sz) != 0) {
                    csilk_json_free(rows);
                    return -1;
                }
                continue;
            }
            csilk_json_t* ins = csilk_db_query_param_json(
                pool,
                "INSERT INTO tags (user_id, name, color) VALUES (?, ?, ?) RETURNING id",
                (const char*[]){tus, tname, tcolor ? tcolor : "", NULL});
            if (!ins || csilk_json_array_size(ins) == 0) {
                if (ins) {
                    csilk_json_free(ins);
                }
                csilk_json_free(rows);
                snprintf(err_buf, err_sz, "为接收人复制标签失败");
                return -1;
            }
            dst_tid = csilk_json_as_int64(csilk_json_get(csilk_json_array_get(ins, 0), "id"), 0);
            csilk_json_free(ins);
        }

        char dts[32];
        snprintf(dts, sizeof(dts), "%lld", (long long)dst_tid);
        if (mf_user_purge_exec_checked(
                pool,
                "copy expense_tags to target tag",
                "INSERT INTO expense_tags (expense_id, tag_id) "
                "SELECT et.expense_id, ? FROM expense_tags et "
                "JOIN daily_expenses e ON e.id = et.expense_id "
                "WHERE et.tag_id = ? AND e.user_id = ? AND e.ledger_id = ? "
                "AND NOT EXISTS (SELECT 1 FROM expense_tags et2 WHERE et2.expense_id = et.expense_id "
                "AND et2.tag_id = ?)",
                (const char*[]){dts, sts, fus, ls, dts, NULL},
                err_buf,
                err_sz) != 0 ||
            mf_user_purge_exec_checked(
                pool,
                "delete old expense_tags link",
                "DELETE FROM expense_tags WHERE tag_id = ? AND expense_id IN ("
                "SELECT id FROM daily_expenses WHERE user_id = ? AND ledger_id = ?)",
                (const char*[]){sts, fus, ls, NULL},
                err_buf,
                err_sz) != 0) {
            csilk_json_free(rows);
            return -1;
        }
    }
    csilk_json_free(rows);
    return 0;
}

int
mf_user_purge_transfer_ledger_data(csilk_db_pool_t* pool,
                                   int64_t          ledger_id,
                                   int64_t          from_uid,
                                   const char*      from_username,
                                   int64_t          to_uid,
                                   bool             only_cross_referenced_root_entities,
                                   char*            err_buf,
                                   size_t           err_sz)
{
    if (!pool || ledger_id <= 0 || from_uid <= 0 || to_uid <= 0 || from_uid == to_uid) {
        snprintf(err_buf, err_sz, "账本过户参数无效");
        return -1;
    }

    if (transfer_categories_in_ledger(
            pool, ledger_id, from_uid, to_uid, only_cross_referenced_root_entities, err_buf, err_sz) !=
        0) {
        return -1;
    }
    if (transfer_accounts_in_ledger(pool,
                                    ledger_id,
                                    from_uid,
                                    from_username,
                                    to_uid,
                                    only_cross_referenced_root_entities,
                                    err_buf,
                                    err_sz) != 0) {
        return -1;
    }

    char ls[32], fus[32], tus[32];
    snprintf(ls, sizeof(ls), "%lld", (long long)ledger_id);
    snprintf(fus, sizeof(fus), "%lld", (long long)from_uid);
    snprintf(tus, sizeof(tus), "%lld", (long long)to_uid);

    if (only_cross_referenced_root_entities) {
        /* 仅转移被他人交易/支出/定投/现金流引用的资产归属，避免破坏他人引用 */
        if (mf_user_purge_exec_checked(
                pool,
                "transfer cross-referenced member assets",
                "UPDATE assets SET user_id = ? "
                "WHERE ledger_id = ? AND user_id = ? AND ("
                "  EXISTS (SELECT 1 FROM transactions t WHERE t.user_id != ? AND (t.asset_id = assets.id OR t.linked_asset_id = assets.id)) "
                "  OR EXISTS (SELECT 1 FROM daily_expenses e WHERE e.user_id != ? AND e.asset_id = assets.id) "
                "  OR EXISTS (SELECT 1 FROM dca_plans d WHERE d.user_id != ? AND (d.target_asset_id = assets.id OR d.funding_asset_id = assets.id)) "
                "  OR EXISTS (SELECT 1 FROM cashflow_schedules c WHERE c.user_id != ? AND (c.source_asset_id = assets.id OR c.target_asset_id = assets.id))"
                ")",
                (const char*[]){tus, ls, fus, fus, fus, fus, fus, NULL},
                err_buf,
                err_sz) != 0) {
            return -1;
        }
        return 0;
    }

    /* 完整共享账本过户：保留账本内全部目标用户资产、交易、消费、标签、预算与状态 */
    if (transfer_tags_for_ledger_expenses(pool, ledger_id, from_uid, to_uid, err_buf, err_sz) != 0) {
        return -1;
    }

    /* 先搜集待过户资产 ID 以同步过户无 ledger_id 列的子表 */
    int64_t* asset_ids = NULL;
    size_t   asset_cnt = 0;
    if (query_id_str_list(pool,
                          "SELECT id FROM assets WHERE ledger_id = ? AND user_id = ?",
                          (const char*[]){ls, fus, NULL},
                          &asset_ids,
                          &asset_cnt) != 0) {
        snprintf(err_buf, err_sz, "查询待过户资产列表失败");
        return -1;
    }

    for (size_t i = 0; i < asset_cnt; i++) {
        char aid_s[32];
        snprintf(aid_s, sizeof(aid_s), "%lld", (long long)asset_ids[i]);
        const char* asset_sub_sqls[] = {
            "UPDATE asset_balance_logs SET user_id = ? WHERE asset_id = ? AND user_id = ?",
            "UPDATE transaction_lots SET user_id = ? WHERE asset_id = ? AND user_id = ?",
            NULL};
        for (int j = 0; asset_sub_sqls[j]; j++) {
            if (mf_user_purge_exec_checked(pool,
                                           "transfer asset sub-table owner",
                                           asset_sub_sqls[j],
                                           (const char*[]){tus, aid_s, fus, NULL},
                                           err_buf,
                                           err_sz) != 0) {
                free(asset_ids);
                return -1;
            }
        }
        /* ledger_snapshots 有 UNIQUE(user_id, asset_id, snapshot_date) */
        if (mf_user_purge_exec_checked(
                pool,
                "dedup snapshot before transfer",
                "DELETE FROM ledger_snapshots WHERE asset_id = ? AND user_id = ? AND EXISTS ("
                "SELECT 1 FROM ledger_snapshots s2 WHERE s2.asset_id = ledger_snapshots.asset_id "
                "AND s2.snapshot_date = ledger_snapshots.snapshot_date AND s2.user_id = ?)",
                (const char*[]){aid_s, fus, tus, NULL},
                err_buf,
                err_sz) != 0 ||
            mf_user_purge_exec_checked(
                pool,
                "transfer ledger_snapshots owner",
                "UPDATE ledger_snapshots SET user_id = ? WHERE asset_id = ? AND user_id = ?",
                (const char*[]){tus, aid_s, fus, NULL},
                err_buf,
                err_sz) != 0) {
            free(asset_ids);
            return -1;
        }
    }
    free(asset_ids);

    /* dca_executions 无 ledger_id，通过 plan_id 过户 */
    if (mf_user_purge_exec_checked(
            pool,
            "transfer dca_executions owner",
            "UPDATE dca_executions SET user_id = ? WHERE user_id = ? AND plan_id IN ("
            "SELECT id FROM dca_plans WHERE ledger_id = ?)",
            (const char*[]){tus, fus, ls, NULL},
            err_buf,
            err_sz) != 0) {
        return -1;
    }

    const char* ledger_updates[] = {
        "UPDATE dca_plans SET user_id = ? WHERE ledger_id = ? AND user_id = ?",
        "UPDATE cashflow_schedules SET user_id = ? WHERE ledger_id = ? AND user_id = ?",
        "UPDATE transfers SET user_id = ? WHERE ledger_id = ? AND user_id = ?",
        "UPDATE transactions SET user_id = ? WHERE ledger_id = ? AND user_id = ?",
        "UPDATE daily_expenses SET user_id = ? WHERE ledger_id = ? AND user_id = ?",
        "UPDATE assets SET user_id = ? WHERE ledger_id = ? AND user_id = ?",
        "UPDATE async_tasks SET user_id = ? WHERE ledger_id = ? AND user_id = ?",
        NULL};
    for (int i = 0; ledger_updates[i]; i++) {
        if (mf_user_purge_exec_checked(pool,
                                       "transfer ledger-scoped records",
                                       ledger_updates[i],
                                       (const char*[]){tus, ls, fus, NULL},
                                       err_buf,
                                       err_sz) != 0) {
            return -1;
        }
    }

    /* 有唯一约束的账本级状态表先删冲突再过户 */
    const char* dedup_and_transfer[][2] = {
        {"DELETE FROM budgets WHERE ledger_id = ? AND user_id = ? AND EXISTS ("
         "SELECT 1 FROM budgets b2 WHERE b2.ledger_id = budgets.ledger_id AND "
         "b2.category_id = budgets.category_id AND b2.user_id = ?)",
         "UPDATE budgets SET user_id = ? WHERE ledger_id = ? AND user_id = ?"},
        {"DELETE FROM category_seed_state WHERE ledger_id = ? AND user_id = ? AND EXISTS ("
         "SELECT 1 FROM category_seed_state c2 WHERE c2.ledger_id = category_seed_state.ledger_id "
         "AND c2.user_id = ?)",
         "UPDATE category_seed_state SET user_id = ? WHERE ledger_id = ? AND user_id = ?"},
        {"DELETE FROM ai_news_reports WHERE ledger_id = ? AND user_id = ? AND EXISTS ("
         "SELECT 1 FROM ai_news_reports r2 WHERE r2.ledger_id = ai_news_reports.ledger_id AND "
         "r2.report_date = ai_news_reports.report_date AND r2.user_id = ?)",
         "UPDATE ai_news_reports SET user_id = ? WHERE ledger_id = ? AND user_id = ?"},
        {"DELETE FROM ai_insight_dismissals WHERE ledger_id = ? AND user_id = ? AND EXISTS ("
         "SELECT 1 FROM ai_insight_dismissals d2 WHERE d2.ledger_id = ai_insight_dismissals.ledger_id "
         "AND d2.fingerprint = ai_insight_dismissals.fingerprint AND d2.user_id = ?)",
         "UPDATE ai_insight_dismissals SET user_id = ? WHERE ledger_id = ? AND user_id = ?"},
        {"DELETE FROM ai_insight_push_prefs WHERE ledger_id = ? AND user_id = ? AND EXISTS ("
         "SELECT 1 FROM ai_insight_push_prefs p2 WHERE p2.ledger_id = ai_insight_push_prefs.ledger_id "
         "AND p2.user_id = ?)",
         "UPDATE ai_insight_push_prefs SET user_id = ? WHERE ledger_id = ? AND user_id = ?"},
        {"DELETE FROM ai_user_memories WHERE ledger_id = ? AND user_id = ? AND EXISTS ("
         "SELECT 1 FROM ai_user_memories m2 WHERE m2.ledger_id = ai_user_memories.ledger_id AND "
         "m2.memory_key = ai_user_memories.memory_key AND m2.user_id = ?)",
         "UPDATE ai_user_memories SET user_id = ? WHERE ledger_id = ? AND user_id = ?"},
        {NULL, NULL}};
    for (int i = 0; dedup_and_transfer[i][0]; i++) {
        if (mf_user_purge_exec_checked(pool,
                                       "dedup ledger unique state",
                                       dedup_and_transfer[i][0],
                                       (const char*[]){ls, fus, tus, NULL},
                                       err_buf,
                                       err_sz) != 0 ||
            mf_user_purge_exec_checked(pool,
                                       "transfer ledger unique state",
                                       dedup_and_transfer[i][1],
                                       (const char*[]){tus, ls, fus, NULL},
                                       err_buf,
                                       err_sz) != 0) {
            return -1;
        }
    }

    return 0;
}

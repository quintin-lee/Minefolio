/**
 * @file user_purge_transfer_cats.c
 * @brief 共享账本过户时的分类树规范合并与名称去重辅助实现
 */

#include "common/user_purge_internal.h"
#include <stdio.h>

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

int
mf_user_purge_transfer_categories(csilk_db_pool_t* pool,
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
                  "  OR EXISTS (SELECT 1 FROM transactions t WHERE t.category_id = c.id AND "
                  "t.user_id != ?) "
                  "  OR EXISTS (SELECT 1 FROM daily_expenses e WHERE e.category_id = c.id AND "
                  "e.user_id != ?) "
                  "  OR EXISTS (SELECT 1 FROM budgets b WHERE b.category_id = c.id AND b.user_id "
                  "!= ?) "
                  "  OR EXISTS (SELECT 1 FROM import_rules r WHERE r.category_id = c.id AND "
                  "r.user_id != ?) "
                  "  OR EXISTS (SELECT 1 FROM categories ch WHERE ch.parent_id = c.id AND "
                  "ch.user_id != ?)) "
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
                    if (mf_user_purge_query_i64(pool,
                                                "SELECT COUNT(*) AS v FROM categories WHERE "
                                                "user_id = ? AND name = ? AND "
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

/**
 * @file user_purge_transfer_cats.c
 * @brief 共享账本过户时的分类树规范合并与名称去重辅助实现
 */

#include "common/user_purge_internal.h"
#include <stdio.h>

static int
resolve_unique_cat_name(csilk_db_pool_t* pool,
                        int64_t          ledger_id,
                        int64_t          target_owner_id,
                        int64_t          parent_id,
                        const char*      ctype,
                        const char*      base_name,
                        int64_t          self_id,
                        char*            out_name,
                        size_t           out_sz,
                        char*            err_buf,
                        size_t           err_sz)
{
    char ls[32], ows[32], ps[32], ss[32];
    snprintf(ls, sizeof(ls), "%lld", (long long)ledger_id);
    snprintf(ows, sizeof(ows), "%lld", (long long)target_owner_id);
    snprintf(ps, sizeof(ps), "%lld", (long long)parent_id);
    snprintf(ss, sizeof(ss), "%lld", (long long)self_id);

    snprintf(out_name, out_sz, "%s", base_name);
    for (int suffix = 0; suffix < 10000; suffix++) {
        if (suffix == 1) {
            snprintf(out_name, out_sz, "%.180s (%.24s)", base_name, ctype);
        } else if (suffix > 1) {
            snprintf(out_name, out_sz, "%.180s (%.24s #%d)", base_name, ctype, suffix);
        }

        int64_t clash = 0;
        if (mf_user_purge_query_i64(
                pool,
                "SELECT COUNT(*) AS v FROM categories WHERE id != ? AND ("
                "(user_id = ? AND COALESCE(parent_id, 0) = ? AND name = ?) OR "
                "(ledger_id = ? AND COALESCE(parent_id, 0) = ? AND type = ? AND name = ?))",
                (const char*[]){ss, ows, ps, out_name, ls, ps, ctype, out_name, NULL},
                &clash) != 0) {
            snprintf(err_buf, err_sz, "检查分类唯一键冲突失败");
            return -1;
        }
        if (clash == 0) {
            return 0;
        }
    }
    snprintf(err_buf, err_sz, "分类重名次数过多，无法完成过户");
    return -1;
}

static int
merge_or_reparent_children_of_cat(csilk_db_pool_t* pool,
                                  int64_t          ledger_id,
                                  int64_t          old_parent_id,
                                  int64_t          new_parent_id,
                                  int64_t          from_uid,
                                  int64_t          to_uid,
                                  char*            err_buf,
                                  size_t           err_sz)
{
    char ls[32], ops[32], nps[32], tus[32];
    snprintf(ls, sizeof(ls), "%lld", (long long)ledger_id);
    snprintf(ops, sizeof(ops), "%lld", (long long)old_parent_id);
    snprintf(nps, sizeof(nps), "%lld", (long long)new_parent_id);
    snprintf(tus, sizeof(tus), "%lld", (long long)to_uid);

    csilk_json_t* children =
        csilk_db_query_param_json(pool,
                                  "SELECT id, user_id, name, type FROM categories "
                                  "WHERE ledger_id = ? AND parent_id = ? ORDER BY id",
                                  (const char*[]){ls, ops, NULL});
    if (!children) {
        snprintf(err_buf, err_sz, "查询子分类失败");
        return -1;
    }

    size_t n = csilk_json_array_size(children);
    for (size_t i = 0; i < n; i++) {
        const csilk_json_t* ch = csilk_json_array_get(children, i);
        int64_t             cid = csilk_json_as_int64(csilk_json_get(ch, "id"), 0);
        int64_t             chid_uid = csilk_json_as_int64(csilk_json_get(ch, "user_id"), 0);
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
                    pool, ledger_id, cid, canon_child, from_uid, to_uid, err_buf, err_sz) != 0) {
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
            int64_t next_owner = (chid_uid == from_uid) ? to_uid : chid_uid;
            char    next_ows[32];
            snprintf(next_ows, sizeof(next_ows), "%lld", (long long)next_owner);
            char resolved[256];
            if (resolve_unique_cat_name(pool,
                                        ledger_id,
                                        next_owner,
                                        new_parent_id,
                                        ctype,
                                        cname,
                                        cid,
                                        resolved,
                                        sizeof(resolved),
                                        err_buf,
                                        err_sz) != 0) {
                csilk_json_free(children);
                return -1;
            }
            if (mf_user_purge_exec_checked(
                    pool,
                    "reparent child category",
                    "UPDATE categories SET name = ?, parent_id = ?, user_id = ? WHERE id = ?",
                    (const char*[]){resolved, nps, next_ows, cs, NULL},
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
                ? "WITH RECURSIVE ref_cats(id, parent_id) AS ("
                  "  SELECT c.id, c.parent_id FROM categories c "
                  "  WHERE c.ledger_id = ? AND c.user_id = ? AND ("
                  "    EXISTS (SELECT 1 FROM assets a WHERE a.category_id = c.id AND a.user_id != "
                  "?) "
                  "    OR EXISTS (SELECT 1 FROM transactions t WHERE t.category_id = c.id AND "
                  "t.user_id != ?) "
                  "    OR EXISTS (SELECT 1 FROM daily_expenses e WHERE e.category_id = c.id AND "
                  "e.user_id != ?) "
                  "    OR EXISTS (SELECT 1 FROM budgets b WHERE b.category_id = c.id AND b.user_id "
                  "!= ?) "
                  "    OR EXISTS (SELECT 1 FROM import_rules r WHERE r.category_id = c.id AND "
                  "r.user_id != ?) "
                  "    OR EXISTS (SELECT 1 FROM categories ch WHERE ch.parent_id = c.id AND "
                  "ch.user_id != ?)) "
                  "  UNION "
                  "  SELECT p.id, p.parent_id FROM categories p "
                  "  JOIN ref_cats rc ON p.id = rc.parent_id "
                  "  WHERE p.ledger_id = ? AND p.user_id = ?"
                  ") "
                  "SELECT c.id, c.name, c.type, COALESCE(c.parent_id, 0) AS pid "
                  "FROM categories c "
                  "WHERE c.id IN (SELECT id FROM ref_cats) "
                  "AND (c.parent_id IS NULL OR c.parent_id NOT IN ("
                  "  SELECT p.id FROM categories p WHERE p.ledger_id = ? AND p.user_id = ?)) "
                  "ORDER BY c.id"
                : "SELECT c.id, c.name, c.type, COALESCE(c.parent_id, 0) AS pid "
                  "FROM categories c "
                  "WHERE c.ledger_id = ? AND c.user_id = ? "
                  "AND (c.parent_id IS NULL OR c.parent_id NOT IN ("
                  "  SELECT p.id FROM categories p WHERE p.ledger_id = ? AND p.user_id = ?)) "
                  "ORDER BY c.id";

        const char*   p4[] = {ls, fus, ls, fus, NULL};
        const char*   p12[] = {ls, fus, fus, fus, fus, fus, fus, fus, ls, fus, ls, fus, NULL};
        csilk_json_t* rows = csilk_db_query_param_json(pool, sql, only_cross_refs ? p12 : p4);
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
                        pool, ledger_id, cid, canon_id, from_uid, to_uid, err_buf, err_sz) != 0) {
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
                char resolved[256];
                if (resolve_unique_cat_name(pool,
                                            ledger_id,
                                            to_uid,
                                            pid,
                                            ctype,
                                            cname,
                                            cid,
                                            resolved,
                                            sizeof(resolved),
                                            err_buf,
                                            err_sz) != 0 ||
                    mf_user_purge_exec_checked(pool,
                                               "transfer category owner",
                                               "UPDATE categories SET name = ?, user_id = ? WHERE "
                                               "id = ?",
                                               (const char*[]){resolved, tus, cs, NULL},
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

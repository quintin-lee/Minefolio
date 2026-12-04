#include "common/sql_builder.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void
test_basic_build_and_types(void)
{
    char             buf[256];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, buf, sizeof(buf));

    mf_sql_append(&qb, "SELECT * FROM items WHERE user_id=? AND price=? AND tag=?");
    mf_sql_bind_i64(&qb, 42);
    mf_sql_bind_f64(&qb, "%.2f", 12.34);
    mf_sql_bind_str(&qb, "stock");
    mf_sql_appendf(&qb, " AND active=%d", 1);

    assert(mf_sql_ok(&qb));
    assert(strcmp(mf_sql_str(&qb),
                  "SELECT * FROM items WHERE user_id=? AND price=? AND tag=? AND active=1") == 0);
    assert(mf_sql_param_count(&qb) == 3);

    const char* const* params = mf_sql_params(&qb);
    assert(strcmp(params[0], "42") == 0);
    assert(strcmp(params[1], "12.34") == 0);
    assert(strcmp(params[2], "stock") == 0);
    assert(params[3] == NULL);

    const csilk_db_param_t* typed = mf_sql_typed_params(&qb);
    assert(typed[0].kind == CSILK_DB_PARAM_INT64 && typed[0].int64_val == 42);
    assert(typed[1].kind == CSILK_DB_PARAM_DOUBLE && typed[1].double_val == 12.34);
    assert(typed[2].kind == CSILK_DB_PARAM_TEXT && strcmp(typed[2].text_val, "stock") == 0);
    assert(typed[3].kind > CSILK_DB_PARAM_NULL);
}

static void
test_typed_params_preserve_leading_zeros(void)
{
    mf_sql_clause_t cl;
    mf_sql_clause_init(&cl);
    mf_sql_clause_append(&cl, "symbol=?");
    {
        char tmp_sym[16] = "005827";
        mf_sql_clause_bind_str_copy(&cl, tmp_sym);
        memset(tmp_sym, 'X', sizeof(tmp_sym) - 1);
    }

    char             buf[256];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, buf, sizeof(buf));
    mf_sql_append(&qb, "INSERT INTO assets (user_id, symbol, account_no) VALUES (?,?,?)");
    mf_sql_bind_i64(&qb, 7);
    mf_sql_bind_str(&qb, "000001");
    mf_sql_bind_str(&qb, "001234");
    mf_sql_append(&qb, " WHERE ");
    mf_sql_append_clause(&qb, &cl);
    assert(mf_sql_ok(&qb));

    const csilk_db_param_t* typed = mf_sql_typed_params(&qb);
    assert(typed[0].kind == CSILK_DB_PARAM_INT64 && typed[0].int64_val == 7);
    assert(typed[1].kind == CSILK_DB_PARAM_TEXT && strcmp(typed[1].text_val, "000001") == 0);
    assert(typed[2].kind == CSILK_DB_PARAM_TEXT && strcmp(typed[2].text_val, "001234") == 0);
    assert(typed[3].kind == CSILK_DB_PARAM_TEXT && strcmp(typed[3].text_val, "005827") == 0);
    assert(typed[4].kind > CSILK_DB_PARAM_NULL);
}

static void
test_clause_append_in_str_block_scope_safety(void)
{
    mf_sql_clause_t where;
    mf_sql_clause_init(&where);
    mf_sql_clause_append(&where, "id IN ");
    {
        char        buf[2][16] = {"tag-10", "tag-20"};
        const char* ptrs[2] = {buf[0], buf[1]};
        mf_sql_clause_append_in_str(&where, ptrs, 2);
        memset(buf, 'Z', sizeof(buf));
    }

    char             sql[128];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb, "SELECT * FROM t WHERE ");
    mf_sql_append_clause(&qb, &where);

    assert(mf_sql_ok(&qb));
    const char** params = mf_sql_params(&qb);
    assert(strcmp(params[0], "tag-10") == 0);
    assert(strcmp(params[1], "tag-20") == 0);
    assert(params[2] == NULL);
}

static void
test_clause_reuse_with_leading_select_params(void)
{
    mf_sql_clause_t where;
    mf_sql_clause_init(&where);
    mf_sql_clause_append(&where, "a.user_id=?");
    mf_sql_clause_bind_i64(&where, 7);
    mf_sql_clause_append(&where, " AND a.category_id=?");
    mf_sql_clause_bind_str(&where, "cat-1");

    const int64_t ids[2] = {101, 202};
    mf_sql_clause_append(&where, " AND a.id IN ");
    mf_sql_clause_append_in_i64(&where, ids, 2);
    assert(mf_sql_clause_ok(&where));

    char             list_buf[512];
    mf_sql_builder_t list_qb;
    mf_sql_init(&list_qb, list_buf, sizeof(list_buf));
    mf_sql_append(&list_qb, "SELECT mask(?, ?) AS m, a.* FROM assets a WHERE ");
    mf_sql_bind_i64(&list_qb, 9);
    mf_sql_bind_i64(&list_qb, 9);
    mf_sql_append_clause(&list_qb, &where);
    mf_sql_append(&list_qb, " LIMIT ? OFFSET ?");
    mf_sql_bind_i64(&list_qb, 20);
    mf_sql_bind_i64(&list_qb, 0);

    char             cnt_buf[512];
    mf_sql_builder_t cnt_qb;
    mf_sql_init(&cnt_qb, cnt_buf, sizeof(cnt_buf));
    mf_sql_append(&cnt_qb, "SELECT COUNT(*) AS cnt FROM assets a WHERE ");
    mf_sql_append_clause(&cnt_qb, &where);

    assert(mf_sql_ok(&list_qb));
    assert(mf_sql_ok(&cnt_qb));
    assert(strcmp(mf_sql_str(&list_qb),
                  "SELECT mask(?, ?) AS m, a.* FROM assets a WHERE "
                  "a.user_id=? AND a.category_id=? AND a.id IN (?,?) LIMIT ? OFFSET ?") == 0);
    assert(strcmp(mf_sql_str(&cnt_qb),
                  "SELECT COUNT(*) AS cnt FROM assets a WHERE "
                  "a.user_id=? AND a.category_id=? AND a.id IN (?,?)") == 0);

    assert(mf_sql_param_count(&list_qb) == 8);
    const char* const* lp = mf_sql_params(&list_qb);
    assert(strcmp(lp[0], "9") == 0);
    assert(strcmp(lp[1], "9") == 0);
    assert(strcmp(lp[2], "7") == 0);
    assert(strcmp(lp[3], "cat-1") == 0);
    assert(strcmp(lp[4], "101") == 0);
    assert(strcmp(lp[5], "202") == 0);
    assert(strcmp(lp[6], "20") == 0);
    assert(strcmp(lp[7], "0") == 0);
    assert(lp[8] == NULL);

    assert(mf_sql_param_count(&cnt_qb) == 4);
    const char* const* cp = mf_sql_params(&cnt_qb);
    assert(strcmp(cp[0], "7") == 0);
    assert(strcmp(cp[1], "cat-1") == 0);
    assert(strcmp(cp[2], "101") == 0);
    assert(strcmp(cp[3], "202") == 0);
    assert(cp[4] == NULL);
}

static void
test_bind_str_copy_loop_isolation(void)
{
    char             buf[256];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, buf, sizeof(buf));
    mf_sql_append(&qb, "SELECT * FROM t WHERE a IN (?,?,?)");

    for (int i = 0; i < 3; i++) {
        char tmp[16];
        snprintf(tmp, sizeof(tmp), "item-%d", i);
        mf_sql_bind_str_copy(&qb, tmp);
        memset(tmp, 'X', sizeof(tmp) - 1);
    }

    assert(mf_sql_ok(&qb));
    const char* const* params = mf_sql_params(&qb);
    assert(strcmp(params[0], "item-0") == 0);
    assert(strcmp(params[1], "item-1") == 0);
    assert(strcmp(params[2], "item-2") == 0);
    assert(params[3] == NULL);
}

static void
test_update_set_helpers(void)
{
    char             buf[256];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, buf, sizeof(buf));
    bool has_set = false;

    mf_sql_append(&qb, "UPDATE jobs SET ");
    mf_sql_set_str(&qb, &has_set, "name", "daily");
    mf_sql_set_i64(&qb, &has_set, "enabled", 1);
    mf_sql_set_raw(&qb, &has_set, "updated_at=CURRENT_TIMESTAMP");
    mf_sql_append(&qb, " WHERE id=?");
    mf_sql_bind_i64(&qb, 55);

    assert(mf_sql_ok(&qb));
    assert(has_set);
    assert(strcmp(mf_sql_str(&qb),
                  "UPDATE jobs SET name=?, enabled=?, updated_at=CURRENT_TIMESTAMP WHERE id=?") ==
           0);
    const char* const* params = mf_sql_params(&qb);
    assert(strcmp(params[0], "daily") == 0);
    assert(strcmp(params[1], "1") == 0);
    assert(strcmp(params[2], "55") == 0);
    assert(params[3] == NULL);
}

static void
test_sticky_overflow_sql_params_arena(void)
{
    /* 1. SQL buffer overflow */
    {
        char             small_buf[16];
        mf_sql_builder_t qb;
        mf_sql_init(&qb, small_buf, sizeof(small_buf));
        mf_sql_append(&qb, "SELECT * FROM a_very_long_table_name");
        assert(!mf_sql_ok(&qb));
        /* Subsequent small append must not clear overflow */
        mf_sql_append(&qb, "x");
        assert(!mf_sql_ok(&qb));
    }

    /* 2. Param array overflow (> MF_SQL_MAX_PARAMS) */
    {
        char             buf[256];
        mf_sql_builder_t qb;
        mf_sql_init(&qb, buf, sizeof(buf));
        for (int i = 0; i < MF_SQL_MAX_PARAMS; i++) {
            mf_sql_bind_str(&qb, "x");
        }
        assert(mf_sql_ok(&qb));
        mf_sql_bind_str(&qb, "overflow");
        assert(!mf_sql_ok(&qb));
        assert(mf_sql_param_count(&qb) == MF_SQL_MAX_PARAMS);
    }

    /* 3. Arena exhaustion */
    {
        char             buf[256];
        mf_sql_builder_t qb;
        mf_sql_init(&qb, buf, sizeof(buf));
        char big[600];
        memset(big, 'a', sizeof(big) - 1);
        big[sizeof(big) - 1] = '\0';
        mf_sql_bind_str_copy(&qb, big);
        mf_sql_bind_str_copy(&qb, big);
        mf_sql_bind_str_copy(&qb, big);
        assert(mf_sql_ok(&qb));
        mf_sql_bind_str_copy(&qb, big);
        assert(!mf_sql_ok(&qb));
    }
}

static void
test_end_of_day_bound(void)
{
    char out[20];

    const char* day = mf_sql_end_of_day("2026-10-01", out);
    assert(strcmp(day, "2026-10-01 23:59:59") == 0);
    assert(day == out);

    const char* stamp = "2026-10-01 14:30:00";
    assert(mf_sql_end_of_day(stamp, out) == stamp);

    assert(mf_sql_end_of_day(NULL, out) == NULL);
    assert(strcmp(mf_sql_end_of_day("", out), "") == 0);
    const char* bad10 = "2026/10/01";
    assert(mf_sql_end_of_day(bad10, out) == bad10);

    mf_sql_clause_t cl;
    mf_sql_clause_init(&cl);
    {
        char short_date[16];
        snprintf(short_date, sizeof(short_date), "2026-10-01");
        mf_sql_clause_append(&cl, " AND d <= ?");
        mf_sql_clause_bind_end_of_day(&cl, short_date);
        memset(short_date, 'X', sizeof(short_date));
    }

    char             sql[128];
    mf_sql_builder_t qb;
    mf_sql_init(&qb, sql, sizeof(sql));
    mf_sql_append(&qb, "SELECT 1 WHERE 1=1");
    mf_sql_append_clause(&qb, &cl);
    mf_sql_bind_end_of_day(&qb, "2026-10-02");
    assert(mf_sql_ok(&qb));
    assert(mf_sql_param_count(&qb) == 2);
    const char** p = mf_sql_params(&qb);
    assert(strcmp(p[0], "2026-10-01 23:59:59") == 0);
    assert(strcmp(p[1], "2026-10-02 23:59:59") == 0);
}

int
main(void)
{
    printf("Running test_sql_builder...\n");
    test_end_of_day_bound();
    test_basic_build_and_types();
    test_typed_params_preserve_leading_zeros();
    test_clause_reuse_with_leading_select_params();
    test_bind_str_copy_loop_isolation();
    test_clause_append_in_str_block_scope_safety();
    test_update_set_helpers();
    test_sticky_overflow_sql_params_arena();
    printf("test_sql_builder PASSED.\n");
    return 0;
}

#include "services/import_helpers.h"
#include "common/db.h"
#include "infrastructure/repositories/account_permission_repo_impl.h"
#include <ctype.h>
#include <openssl/evp.h>
#include <regex.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char*
ci_strstr(const char* haystack, const char* needle)
{
    if (!haystack || !needle) {
        return NULL;
    }
    if (!*needle) {
        return haystack;
    }
    for (; *haystack; haystack++) {
        const char* h = haystack;
        const char* n = needle;
        while (*h && *n && (tolower((unsigned char)*h) == tolower((unsigned char)*n))) {
            h++;
            n++;
        }
        if (!*n) {
            return haystack;
        }
    }
    return NULL;
}

int
mf_import_parse_positive_decimal(const char* s, decimal_t* out_dec)
{
    if (!s || !s[0]) {
        return -1;
    }
    decimal_t d = decimal_zero();
    if (decimal_from_string(s, &d) != DECIMAL_OK) {
        return -1;
    }
    if (decimal_cmp(d, decimal_zero()) <= 0) {
        return -1;
    }
    if (out_dec) {
        *out_dec = d;
    }
    return 0;
}

int
mf_import_apply_smart_rules(csilk_json_t* rules_arr,
                            const char*   desc,
                            const char*   counterparty,
                            const char*   note,
                            int64_t*      io_category_id,
                            char*         io_target_type,
                            size_t        target_type_cap)
{
    if (!rules_arr || csilk_json_array_size(rules_arr) == 0) {
        return 0;
    }

    size_t count = csilk_json_array_size(rules_arr);
    for (size_t i = 0; i < count; i++) {
        csilk_json_t* r = csilk_json_array_get(rules_arr, i);
        if (!r) {
            continue;
        }
        int is_active = csilk_json_get(r, "is_active") ? db_get_bool(r, "is_active") : 1;
        if (!is_active) {
            continue;
        }

        const char* kw = csilk_json_get_string(r, "keyword");
        if (!kw || !kw[0]) {
            continue;
        }

        const char* field = csilk_json_get_string(r, "match_field");
        if (!field) {
            field = "all";
        }

        int matched = 0;
        if (strcmp(field, "all") == 0) {
            if ((desc && ci_strstr(desc, kw)) || (counterparty && ci_strstr(counterparty, kw)) ||
                (note && ci_strstr(note, kw))) {
                matched = 1;
            }
        } else if (strcmp(field, "description") == 0) {
            if (desc && ci_strstr(desc, kw)) {
                matched = 1;
            }
        } else if (strcmp(field, "counterparty") == 0) {
            if (counterparty && ci_strstr(counterparty, kw)) {
                matched = 1;
            }
        } else if (strcmp(field, "note") == 0) {
            if (note && ci_strstr(note, kw)) {
                matched = 1;
            }
        }

        if (matched) {
            int64_t rule_cid = db_get_int(r, "category_id");
            if (rule_cid > 0 && io_category_id && (*io_category_id <= 0)) {
                *io_category_id = rule_cid;
            }
            const char* rule_tt = csilk_json_get_string(r, "target_type");
            if (rule_tt && rule_tt[0] && io_target_type && target_type_cap > 0 &&
                (!io_target_type[0] || strcmp(io_target_type, "expense") == 0)) {
                snprintf(io_target_type, target_type_cap, "%s", rule_tt);
            }
            return 1;
        }
    }
    return 0;
}

static int
match_keyword(const char* text, const char* keyword, const char* match_type)
{
    if (!text || !keyword || !keyword[0]) {
        return 0;
    }
    if (!match_type || !match_type[0] || strcmp(match_type, "contains") == 0) {
        return ci_strstr(text, keyword) != NULL;
    }
    if (strcmp(match_type, "exact") == 0) {
        return strcasecmp(text, keyword) == 0;
    }
    if (strcmp(match_type, "regex") == 0) {
        regex_t reg;
        int     rc = regcomp(&reg, keyword, REG_EXTENDED | REG_ICASE | REG_NOSUB);
        if (rc != 0) {
            return 0;
        }
        rc = regexec(&reg, text, 0, NULL, 0);
        regfree(&reg);
        return rc == 0;
    }
    return 0;
}

static int
match_amount_range(const decimal_t* amount, const char* min_str, const char* max_str)
{
    if (!amount) {
        return 1;
    }
    decimal_t abs_amt = decimal_abs(*amount);

    if (min_str && min_str[0]) {
        decimal_t min_val = decimal_zero();
        if (decimal_from_string(min_str, &min_val) == DECIMAL_OK) {
            if (decimal_cmp(abs_amt, min_val) < 0) {
                return 0;
            }
        }
    }
    if (max_str && max_str[0]) {
        decimal_t max_val = decimal_zero();
        if (decimal_from_string(max_str, &max_val) == DECIMAL_OK) {
            if (decimal_cmp(abs_amt, max_val) > 0) {
                return 0;
            }
        }
    }
    return 1;
}

int
mf_import_apply_smart_rules_v2(csilk_json_t*             rules_arr,
                               const char*               desc,
                               const char*               counterparty,
                               const char*               note,
                               const decimal_t*          amount,
                               mf_smart_rule_match_v2_t* out_match)
{
    if (!rules_arr || !out_match) {
        return 0;
    }
    memset(out_match, 0, sizeof(*out_match));

    size_t count = csilk_json_array_size(rules_arr);
    for (size_t i = 0; i < count; i++) {
        csilk_json_t* r = csilk_json_array_get(rules_arr, i);
        if (!r) {
            continue;
        }
        int is_active = csilk_json_get(r, "is_active") ? db_get_bool(r, "is_active") : 1;
        if (!is_active) {
            continue;
        }

        const char* kw = csilk_json_get_string(r, "keyword");
        if (!kw || !kw[0]) {
            continue;
        }

        const char* field = csilk_json_get_string(r, "match_field");
        if (!field) {
            field = "all";
        }
        const char* mtype = csilk_json_get_string(r, "match_type");

        int matched = 0;
        if (strcmp(field, "all") == 0) {
            matched = match_keyword(desc, kw, mtype) || match_keyword(counterparty, kw, mtype) ||
                      match_keyword(note, kw, mtype);
        } else if (strcmp(field, "description") == 0) {
            matched = match_keyword(desc, kw, mtype);
        } else if (strcmp(field, "counterparty") == 0) {
            matched = match_keyword(counterparty, kw, mtype);
        } else if (strcmp(field, "note") == 0) {
            matched = match_keyword(note, kw, mtype);
        }

        if (!matched) {
            continue;
        }

        const char* amt_min = csilk_json_get_string(r, "amount_min");
        const char* amt_max = csilk_json_get_string(r, "amount_max");
        if (!match_amount_range(amount, amt_min, amt_max)) {
            continue;
        }

        out_match->matched_rule_id = db_get_int(r, "id");
        int64_t rule_cid = db_get_int(r, "category_id");
        if (rule_cid > 0) {
            out_match->category_id = rule_cid;
        }
        const char* rule_tt = csilk_json_get_string(r, "target_type");
        if (rule_tt && rule_tt[0]) {
            snprintf(out_match->target_type, sizeof(out_match->target_type), "%s", rule_tt);
        }
        const char* tids = csilk_json_get_string(r, "tag_ids");
        if (tids && tids[0]) {
            strncpy(out_match->tag_ids, tids, sizeof(out_match->tag_ids) - 1);
        }
        out_match->mark_transfer = db_get_bool(r, "mark_transfer");
        return 1;
    }
    return 0;
}

void
mf_import_append_error(char* buf, size_t cap, const char* fmt, ...)
{
    if (!buf || cap == 0 || !fmt) {
        return;
    }
    size_t used = strlen(buf);
    if (used + 1 >= cap) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf + used, cap - used, fmt, ap);
    va_end(ap);
}

static int
resolve_asset_by_query(csilk_db_pool_t* pool,
                       const char*      sql,
                       const char**     params,
                       int64_t*         out_asset_id,
                       int64_t*         out_account_id)
{
    csilk_json_t* res = csilk_db_query_param_json(pool, sql, params);
    if (!res || csilk_json_array_size(res) == 0) {
        if (res) {
            csilk_json_free(res);
        }
        return -1;
    }
    csilk_json_t* row = csilk_json_array_get(res, 0);
    int64_t       aid = db_get_int(row, "id");
    int64_t       acct_id = db_get_int(row, "account_id");
    csilk_json_free(res);
    if (out_asset_id) {
        *out_asset_id = aid;
    }
    if (out_account_id) {
        *out_account_id = acct_id;
    }
    return (aid > 0) ? 0 : -1;
}

int
mf_import_resolve_asset_by_name(csilk_db_pool_t* pool,
                                int64_t          user_id,
                                int64_t          ledger_id,
                                const char*      name,
                                int64_t*         out_asset_id,
                                int64_t*         out_account_id)
{
    if (!pool || user_id <= 0 || ledger_id <= 0 || !name || !name[0]) {
        return -1;
    }
    char uid_str[32], lid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
    snprintf(lid_str, sizeof(lid_str), "%lld", (long long)ledger_id);

    const char* sql = "SELECT a.id, COALESCE(a.account_id, 0) AS account_id "
                      "FROM assets a "
                      "WHERE a.name = ? "
                      "AND " MF_LEDGER_SHARED_ACCESS_SQL("a") " "
                                                              "AND " MF_RBAC_ASSET_VISIBLE_SQL(
                                                                  "a") " "
                                                                       "ORDER BY a.id ASC LIMIT 1";
    const char* params[] = {name, lid_str, uid_str, uid_str, uid_str, uid_str, uid_str, NULL};
    return resolve_asset_by_query(pool, sql, params, out_asset_id, out_account_id);
}

int
mf_import_resolve_asset_by_id(csilk_db_pool_t* pool,
                              int64_t          user_id,
                              int64_t          ledger_id,
                              int64_t          asset_id,
                              int64_t*         out_asset_id,
                              int64_t*         out_account_id)
{
    if (!pool || user_id <= 0 || ledger_id <= 0 || asset_id <= 0) {
        return -1;
    }
    char aid_str[32], uid_str[32], lid_str[32];
    snprintf(aid_str, sizeof(aid_str), "%lld", (long long)asset_id);
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
    snprintf(lid_str, sizeof(lid_str), "%lld", (long long)ledger_id);

    const char* sql =
        "SELECT a.id, COALESCE(a.account_id, 0) AS account_id "
        "FROM assets a "
        "WHERE a.id = ? "
        "AND " MF_LEDGER_SHARED_ACCESS_SQL("a") " "
                                                "AND " MF_RBAC_ASSET_VISIBLE_SQL("a") " "
                                                                                      "LIMIT 1";
    const char* params[] = {aid_str, lid_str, uid_str, uid_str, uid_str, uid_str, uid_str, NULL};
    return resolve_asset_by_query(pool, sql, params, out_asset_id, out_account_id);
}

int
mf_import_resolve_asset_by_symbol(csilk_db_pool_t* pool,
                                  int64_t          user_id,
                                  int64_t          ledger_id,
                                  const char*      symbol,
                                  int64_t*         out_asset_id,
                                  int64_t*         out_account_id)
{
    if (!pool || user_id <= 0 || ledger_id <= 0 || !symbol || !symbol[0]) {
        return -1;
    }
    char uid_str[32], lid_str[32];
    snprintf(uid_str, sizeof(uid_str), "%lld", (long long)user_id);
    snprintf(lid_str, sizeof(lid_str), "%lld", (long long)ledger_id);

    const char* sql = "SELECT a.id, COALESCE(a.account_id, 0) AS account_id "
                      "FROM assets a "
                      "WHERE UPPER(COALESCE(a.symbol, '')) = UPPER(?) "
                      "AND " MF_LEDGER_SHARED_ACCESS_SQL("a") " "
                                                              "AND " MF_RBAC_ASSET_VISIBLE_SQL(
                                                                  "a") " "
                                                                       "ORDER BY a.id ASC LIMIT 1";
    const char* params[] = {symbol, lid_str, uid_str, uid_str, uid_str, uid_str, uid_str, NULL};
    return resolve_asset_by_query(pool, sql, params, out_asset_id, out_account_id);
}

int64_t
mf_import_resolve_category_by_name(csilk_db_pool_t* pool,
                                   int64_t          user_id,
                                   int64_t          ledger_id,
                                   const char*      name)
{
    if (!pool || user_id <= 0 || ledger_id <= 0 || !name || !name[0]) {
        return 0;
    }
    const char* sql =
        "SELECT c.id FROM categories c "
        "WHERE c.name = ? AND " MF_LEDGER_SHARED_ACCESS_SQL("c") " "
                                                                 "ORDER BY c.id ASC LIMIT 1";
    const csilk_db_param_t params[] = {db_param_text(name),
                                       db_param_i64(ledger_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       db_param_i64(user_id),
                                       csilk_db_params_end()};
    csilk_json_t*          res = csilk_db_query_param_json_typed(pool, sql, params);
    int64_t                cid = 0;
    if (res && csilk_json_array_size(res) > 0) {
        cid = db_get_int(csilk_json_array_get(res, 0), "id");
    }
    if (res) {
        csilk_json_free(res);
    }
    return cid;
}

bool
mf_import_category_belongs_to_ledger(csilk_db_pool_t* pool,
                                     int64_t          user_id,
                                     int64_t          ledger_id,
                                     int64_t          cat_id)
{
    if (!pool || user_id <= 0 || ledger_id <= 0 || cat_id <= 0) {
        return false;
    }
    const char* sql =
        "SELECT c.id FROM categories c WHERE c.id = ? AND " MF_LEDGER_SHARED_ACCESS_SQL(
            "c") " LIMIT 1";
    csilk_json_t* res =
        csilk_db_query_param_json_typed(pool,
                                        sql,
                                        (const csilk_db_param_t[]){db_param_i64(cat_id),
                                                                   db_param_i64(ledger_id),
                                                                   db_param_i64(user_id),
                                                                   db_param_i64(user_id),
                                                                   db_param_i64(user_id),
                                                                   csilk_db_params_end()});
    bool ok = res && csilk_json_array_size(res) > 0;
    if (res) {
        csilk_json_free(res);
    }
    return ok;
}

static bool
is_clean_external_id(const char* s)
{
    if (!s || !s[0]) {
        return false;
    }
    size_t len = strlen(s);
    if (len > 64) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)s[i];
        if (ch <= 0x20 || ch >= 0x7F || ch == ':') {
            return false;
        }
    }
    return true;
}

int
mf_import_compute_key(const char* source,
                      const char* external_id,
                      const char* canonical_fields,
                      char*       out_key,
                      size_t      out_cap)
{
    if (!out_key || out_cap < 64) {
        return -1;
    }
    char   src[20] = {0};
    size_t si = 0;
    if (source) {
        for (size_t i = 0; source[i] && si < 16; i++) {
            unsigned char ch = (unsigned char)source[i];
            if (isalnum(ch) || ch == '_') {
                src[si++] = (char)tolower(ch);
            }
        }
    }
    if (si == 0) {
        snprintf(src, sizeof(src), "bill");
    }

    if (is_clean_external_id(external_id)) {
        int n = snprintf(out_key, out_cap, "imp:%s:%s", src, external_id);
        return (n > 0 && (size_t)n < out_cap) ? 0 : -1;
    }

    const char* payload =
        (external_id && external_id[0]) ? external_id : (canonical_fields ? canonical_fields : "");
    EVP_MD_CTX*   ctx = EVP_MD_CTX_new();
    unsigned char digest[32] = {0};
    unsigned int  dlen = 0;
    if (!ctx) {
        return -1;
    }
    bool ok = EVP_DigestInit_ex(ctx, EVP_sha256(), NULL) == 1 &&
              EVP_DigestUpdate(ctx, src, strlen(src)) == 1 && EVP_DigestUpdate(ctx, "|", 1) == 1 &&
              EVP_DigestUpdate(ctx, payload, strlen(payload)) == 1 &&
              EVP_DigestFinal_ex(ctx, digest, &dlen) == 1;
    EVP_MD_CTX_free(ctx);
    if (!ok || dlen < 16) {
        return -1;
    }

    char hex[33] = {0};
    for (int i = 0; i < 16; i++) {
        snprintf(hex + (size_t)i * 2, 3, "%02x", digest[i]);
    }
    int n = snprintf(out_key, out_cap, "imp:%s:%s", src, hex);
    return (n > 0 && (size_t)n < out_cap) ? 0 : -1;
}

char*
mf_import_serialize_result(int         imported,
                           int         skipped_duplicates,
                           int         errors,
                           int         matched_rules_count,
                           const char* errors_detail)
{
    csilk_json_t* resp = csilk_json_object();
    csilk_json_add_int(resp, "imported", imported);
    csilk_json_add_int(resp, "skipped_duplicates", skipped_duplicates);
    csilk_json_add_int(resp, "errors", errors);
    csilk_json_add_int(resp, "matched_rules", matched_rules_count);
    if (errors_detail && errors_detail[0]) {
        csilk_json_add_string(resp, "errors_detail", errors_detail);
    }
    char* json = csilk_json_serialize(resp, NULL);
    csilk_json_free(resp);
    return json;
}

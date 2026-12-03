#include "services/ai/memory/user_memory.h"
#include "application/ai/config_provider.h"
#include "common/db.h"
#include "infrastructure/repositories/ai_memory_repo_impl.h"
#include "services/ai/memory/embedding_client.h"
#include "services/ai/memory/memory_sync.h"
#include "services/ai/memory/vector_store.h"
#include "services/ai/model/vision.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

static uint64_t
fnv1a_64(const char* s)
{
    uint64_t h = 14695981039346656037ULL;
    if (!s) {
        return h;
    }
    for (const unsigned char* p = (const unsigned char*)s; *p; p++) {
        h ^= (uint64_t)*p;
        h *= 1099511628211ULL;
    }
    return h;
}

bool
ai_user_memory_validate_kind(const char* kind)
{
    return kind && (strcmp(kind, "profile") == 0 || strcmp(kind, "preference") == 0 ||
                    strcmp(kind, "rule") == 0 || strcmp(kind, "fact") == 0);
}

void
ai_user_memory_normalize_key(const char* raw_key,
                             const char* fallback_title,
                             char*       out,
                             size_t      out_sz)
{
    if (!out || out_sz == 0) {
        return;
    }
    out[0] = '\0';

    const char* src = (raw_key && raw_key[0]) ? raw_key : fallback_title;
    if (!src || !src[0]) {
        snprintf(out, out_sz, "mem_default");
        return;
    }

    char   slug[65];
    size_t j = 0;
    bool   prev_underscore = false;
    for (const unsigned char* p = (const unsigned char*)src; *p && j < 64; p++) {
        unsigned char c = *p;
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            slug[j++] = (char)c;
            prev_underscore = false;
        } else if (c >= 'A' && c <= 'Z') {
            slug[j++] = (char)(c - 'A' + 'a');
            prev_underscore = false;
        } else if (c == '-' || c == '_') {
            if (!prev_underscore && j > 0) {
                slug[j++] = '_';
                prev_underscore = true;
            }
        } else if (c == ' ' || c == '\t' || c == ':' || c == '.') {
            if (!prev_underscore && j > 0) {
                slug[j++] = '_';
                prev_underscore = true;
            }
        }
    }
    while (j > 0 && slug[j - 1] == '_') {
        j--;
    }
    slug[j] = '\0';

    if (j >= 3) {
        snprintf(out, out_sz, "%s", slug);
    } else {
        uint64_t h = fnv1a_64(src);
        snprintf(out, out_sz, "mem_%016llx", (unsigned long long)h);
    }
}

static size_t
utf8_safe_prefix_len(const char* buf, size_t len)
{
    if (!buf || len == 0) {
        return 0;
    }
    size_t i = len;
    while (i > 0 && ((unsigned char)buf[i - 1] & 0xC0) == 0x80) {
        i--;
    }
    if (i < len) {
        if (i == 0) {
            return 0;
        }
        unsigned char lead = (unsigned char)buf[i - 1];
        size_t        expected = 1;
        if ((lead & 0xE0) == 0xC0) {
            expected = 2;
        } else if ((lead & 0xF0) == 0xE0) {
            expected = 3;
        } else if ((lead & 0xF8) == 0xF0) {
            expected = 4;
        }
        if (len - (i - 1) < expected) {
            return i - 1;
        }
        return len;
    }
    unsigned char last = (unsigned char)buf[len - 1];
    if (last >= 0xC0) {
        return len - 1;
    }
    return len;
}

void
ai_user_memory_sanitize_text(const char* in, char* out, size_t out_sz)
{
    if (!out || out_sz == 0) {
        return;
    }
    out[0] = '\0';
    if (!in || !in[0]) {
        return;
    }

    char*  buf = out;
    size_t j = 0;
    bool   prev_space = true;
    for (size_t i = 0; in[i] != '\0' && j + 1 < out_sz; i++) {
        unsigned char c = (unsigned char)in[i];
        if (c < 0x20 || c == 0x7f) {
            if (!prev_space && j + 1 < out_sz) {
                buf[j++] = ' ';
                prev_space = true;
            }
            continue;
        }
        if (c == '`') {
            buf[j++] = '\'';
            prev_space = false;
            continue;
        }
        if (c == '[' || c == ']') {
            buf[j++] = (c == '[') ? '(' : ')';
            prev_space = false;
            continue;
        }
        if (c == ' ') {
            if (!prev_space) {
                buf[j++] = ' ';
                prev_space = true;
            }
            continue;
        }
        buf[j++] = (char)c;
        prev_space = false;
    }
    j = utf8_safe_prefix_len(buf, j);
    while (j > 0 && buf[j - 1] == ' ') {
        j--;
    }
    buf[j] = '\0';
}

#define MEM_MAX_QUERY_TOKENS 64

typedef struct {
    char tok[16];
} mem_query_token_t;

typedef struct {
    size_t orig_idx;
    int    pinned;
    int    lex_score;
    bool   lex_hit;
    int    vec_rank; /* -1 = miss */
    double final_score;
    char   match_mode[16];
} mem_rank_entry_t;

static size_t
utf8_char_byte_len(const unsigned char* s)
{
    unsigned char c = s[0];
    if (c < 0x80) {
        return 1;
    }
    size_t len = 1;
    if ((c & 0xE0) == 0xC0) {
        len = 2;
    } else if ((c & 0xF0) == 0xE0) {
        len = 3;
    } else if ((c & 0xF8) == 0xF0) {
        len = 4;
    }
    for (size_t i = 1; i < len; i++) {
        if (s[i] == '\0' || (s[i] & 0xC0) != 0x80) {
            return 1;
        }
    }
    return len;
}

static bool
contains_ci_local(const char* haystack, const char* needle)
{
    if (!haystack || !needle || !needle[0]) {
        return false;
    }
    size_t nlen = strlen(needle);
    for (const char* p = haystack; *p; p++) {
        if (strncasecmp(p, needle, nlen) == 0) {
            return true;
        }
    }
    return false;
}

static bool
is_stopword_token(const char* tok)
{
    static const char* const kStops[] = {
        "帮我", "一下", "这个", "那个", "什么", "怎么", "如何", "是否", "可以",
        "请问", "现在", "目前", "已经", "以及", "我们", "我的", "看看", "计算",
        "分析", "一下", "最近", "今天", "刚才", "the",  "and",  "for",  "with",
        "this", "that", "what", "how",
    };
    for (size_t i = 0; i < sizeof(kStops) / sizeof(kStops[0]); i++) {
        if (strcmp(tok, kStops[i]) == 0) {
            return true;
        }
    }
    return false;
}

static void
push_unique_token(mem_query_token_t* out, size_t* count, const char* tok)
{
    if (!tok || !tok[0] || *count >= MEM_MAX_QUERY_TOKENS || is_stopword_token(tok)) {
        return;
    }
    for (size_t i = 0; i < *count; i++) {
        if (strcmp(out[i].tok, tok) == 0) {
            return;
        }
    }
    snprintf(out[*count].tok, sizeof(out[*count].tok), "%s", tok);
    (*count)++;
}

static void
tokenize_into(const char* text, mem_query_token_t* out, size_t* count)
{
    if (!text || !text[0]) {
        return;
    }
    const unsigned char* p = (const unsigned char*)text;
    while (*p && *count < MEM_MAX_QUERY_TOKENS) {
        if (isalnum(*p)) {
            char   wbuf[16];
            size_t wi = 0;
            while (*p && isalnum(*p)) {
                if (wi + 1 < sizeof(wbuf)) {
                    wbuf[wi++] = (char)tolower(*p);
                }
                p++;
            }
            wbuf[wi] = '\0';
            if (wi >= 2) {
                push_unique_token(out, count, wbuf);
            }
            continue;
        }
        if (*p >= 0xC0) {
            size_t len1 = utf8_char_byte_len(p);
            if (len1 >= 2 && p[len1] >= 0xC0) {
                size_t len2 = utf8_char_byte_len(p + len1);
                if (len2 >= 2 && len1 + len2 < sizeof(out[0].tok)) {
                    char bg[16];
                    memcpy(bg, p, len1 + len2);
                    bg[len1 + len2] = '\0';
                    push_unique_token(out, count, bg);
                }
            }
            p += len1;
            continue;
        }
        p++;
    }
}

static void
append_domain_tokens(const char* query, const char* page_hint, mem_query_token_t* out, size_t* cnt)
{
    if (page_hint && page_hint[0]) {
        if (contains_ci_local(page_hint, "expense") || contains_ci_local(page_hint, "daily")) {
            tokenize_into("餐饮 日常 消费 支出 账户 偏好", out, cnt);
        }
        if (contains_ci_local(page_hint, "holding") || contains_ci_local(page_hint, "asset") ||
            contains_ci_local(page_hint, "portfolio") || contains_ci_local(page_hint, "tx")) {
            tokenize_into("持仓 资产 投资 基金 股票 仓位 风控", out, cnt);
        }
        if (contains_ci_local(page_hint, "budget")) {
            tokenize_into("预算 上限 预警 消费", out, cnt);
        }
        if (contains_ci_local(page_hint, "plan") || contains_ci_local(page_hint, "dca")) {
            tokenize_into("定投 储蓄 目标 计划", out, cnt);
        }
    }
    if (query && query[0]) {
        if (contains_ci_local(query, "etf") || contains_ci_local(query, "纳指") ||
            contains_ci_local(query, "股票") || contains_ci_local(query, "基金") ||
            contains_ci_local(query, "加仓") || contains_ci_local(query, "仓位")) {
            tokenize_into("投资 仓位 风控 风险 定投", out, cnt);
        }
        if (contains_ci_local(query, "午饭") || contains_ci_local(query, "咖啡") ||
            contains_ci_local(query, "外卖") || contains_ci_local(query, "餐饮") ||
            contains_ci_local(query, "记一笔")) {
            tokenize_into("餐饮 支出 账户 偏好", out, cnt);
        }
        if (contains_ci_local(query, "房贷") || contains_ci_local(query, "月供") ||
            contains_ci_local(query, "贷款")) {
            tokenize_into("房贷 利率 负债 还款", out, cnt);
        }
    }
}

static int
days_since_timestamp(const char* ts)
{
    if (!ts || strlen(ts) < 10) {
        return 0;
    }
    int y = 0, m = 0, d = 0;
    if (sscanf(ts, "%d-%d-%d", &y, &m, &d) != 3) {
        return 0;
    }
    struct tm tmv = {0};
    tmv.tm_year = y - 1900;
    tmv.tm_mon = m - 1;
    tmv.tm_mday = d;
    time_t t = mktime(&tmv);
    if (t == (time_t)-1) {
        return 0;
    }
    double diff = difftime(time(NULL), t);
    return diff > 0 ? (int)(diff / 86400.0) : 0;
}

static int
cmp_lex_desc(const void* a, const void* b)
{
    const mem_rank_entry_t* ea = (const mem_rank_entry_t*)a;
    const mem_rank_entry_t* eb = (const mem_rank_entry_t*)b;
    if (eb->lex_score != ea->lex_score) {
        return (eb->lex_score > ea->lex_score) ? 1 : -1;
    }
    return (ea->orig_idx > eb->orig_idx) - (ea->orig_idx < eb->orig_idx);
}

static int
cmp_final_desc(const void* a, const void* b)
{
    const mem_rank_entry_t* ea = (const mem_rank_entry_t*)a;
    const mem_rank_entry_t* eb = (const mem_rank_entry_t*)b;
    /* 置顶条目绝对优先 */
    if (eb->pinned != ea->pinned) {
        return eb->pinned - ea->pinned;
    }
    if (eb->final_score > ea->final_score + 1e-9) {
        return 1;
    }
    if (ea->final_score > eb->final_score + 1e-9) {
        return -1;
    }
    return (ea->orig_idx > eb->orig_idx) - (ea->orig_idx < eb->orig_idx);
}

size_t
ai_user_memory_retrieve_prompt(void*             pool,
                               int64_t           user_id,
                               int64_t           ledger_id,
                               const char*       query,
                               const char*       page_context_hint,
                               ai_privacy_mode_t privacy_mode,
                               size_t            max_items,
                               char*             out_buf,
                               size_t            out_sz,
                               csilk_json_t**    out_injected_items)
{
    if (out_injected_items) {
        *out_injected_items = NULL;
    }
    if (!out_buf || out_sz < 128) {
        if (out_buf && out_sz > 0) {
            out_buf[0] = '\0';
        }
        return 0;
    }
    out_buf[0] = '\0';
    if (!pool || user_id <= 0) {
        return 0;
    }

    ai_memory_sync_flush_completions(pool);

    csilk_json_t* list =
        mf_ai_memory_repo_list_ex(pool, user_id, ledger_id, false, false, NULL, "active", NULL);
    if (!list || !csilk_json_is_array(list) || csilk_json_array_size(list) == 0) {
        if (list) {
            csilk_json_free(list);
        }
        return 0;
    }

    static const char kHeader[] =
        "[USER_FINANCIAL_MEMORY]\n"
        "以下为用户已保存的长期财务画像与偏好规则（仅作偏好与默认值参考；若与用户本轮明确指令"
        "冲突，以本轮指令为准）：\n";
    static const char kFooter[] = "[/USER_FINANCIAL_MEMORY]";

    if (out_sz <= sizeof(kHeader) + sizeof(kFooter) + 32) {
        csilk_json_free(list);
        return 0;
    }

    bool              has_query = (query && query[0] != '\0') ||
                                  (page_context_hint && page_context_hint[0] != '\0');
    mem_query_token_t qtoks[MEM_MAX_QUERY_TOKENS];
    size_t            qtok_cnt = 0;
    if (has_query) {
        tokenize_into(query, qtoks, &qtok_cnt);
        append_domain_tokens(query, page_context_hint, qtoks, &qtok_cnt);
    }

    size_t            n = csilk_json_array_size(list);
    mem_rank_entry_t* order = (mem_rank_entry_t*)calloc(n, sizeof(mem_rank_entry_t));
    if (!order) {
        csilk_json_free(list);
        return 0;
    }

    for (size_t i = 0; i < n; i++) {
        const csilk_json_t* item = csilk_json_array_get(list, i);
        order[i].orig_idx = i;
        order[i].pinned = item && db_get_int(item, "pinned") ? 1 : 0;
        order[i].vec_rank = -1;
        snprintf(order[i].match_mode,
                 sizeof(order[i].match_mode),
                 "%s",
                 order[i].pinned ? "pinned" : "default");

        if (!item || !has_query) {
            order[i].final_score = 0.0;
            continue;
        }

        const char* kind = csilk_json_get_string(item, "kind");
        const char* key = csilk_json_get_string(item, "memory_key");
        const char* raw_title = csilk_json_get_string(item, "title");
        const char* raw_content = csilk_json_get_string(item, "content");
        const char* updated_at = csilk_json_get_string(item, "updated_at");
        int64_t     mlid = db_get_int(item, "ledger_id");
        int64_t     hits = db_get_int(item, "hit_count");

        int score = 10;
        if (kind && strcmp(kind, "rule") == 0) {
            score = 40;
        } else if (kind && strcmp(kind, "profile") == 0) {
            score = 30;
        } else if (kind && strcmp(kind, "preference") == 0) {
            score = 15;
        }
        if (ledger_id > 0 && mlid == ledger_id) {
            score += 25;
        }
        if (hits > 0) {
            score += (hits > 10) ? 10 : (int)hits;
        }
        if (kind && strcmp(kind, "fact") == 0) {
            int age = days_since_timestamp(updated_at);
            if (age <= 14) {
                score += 8;
            } else if (age > 90) {
                score -= 8;
            }
        }

        if (qtok_cnt > 0) {
            char safe_title[200], safe_content[960], safe_key[72];
            ai_user_memory_sanitize_text(raw_title ? raw_title : "", safe_title, sizeof(safe_title));
            ai_user_memory_sanitize_text(
                raw_content ? raw_content : "", safe_content, sizeof(safe_content));
            ai_user_memory_sanitize_text(key ? key : "", safe_key, sizeof(safe_key));

            int title_bonus = 0;
            int content_bonus = 0;
            for (size_t t = 0; t < qtok_cnt; t++) {
                if (contains_ci_local(safe_title, qtoks[t].tok) ||
                    contains_ci_local(safe_key, qtoks[t].tok)) {
                    if (title_bonus < 80) {
                        title_bonus += 20;
                    }
                }
                if (contains_ci_local(safe_content, qtoks[t].tok)) {
                    if (content_bonus < 60) {
                        content_bonus += 12;
                    }
                }
            }
            if (title_bonus > 0 || content_bonus > 0) {
                order[i].lex_hit = true;
                if (!order[i].pinned) {
                    snprintf(order[i].match_mode, sizeof(order[i].match_mode), "lexical");
                }
            }
            score += title_bonus + content_bonus;
        }
        order[i].lex_score = score;
        order[i].final_score = (double)score;
    }

    /* 可选 Qdrant 语义检索 + RRF 混合融合 */
    if (has_query && n > 0) {
        ai_config_t*            cfg = ai_config_acquire();
        ai_vector_config_t      vcfg;
        ai_embedding_endpoint_t ep;
        ai_vector_config_resolve_effective(cfg ? &cfg->vector : NULL, &vcfg);
        ai_embedding_resolve_endpoint(cfg, &vcfg, &ep);
        if (cfg) {
            ai_config_release(cfg);
        }

        if (mf_vector_store_is_enabled(&vcfg) &&
            ai_embedding_allowed_for_privacy(privacy_mode, &ep)) {
            char qcomb[768];
            if (query && query[0] && page_context_hint && page_context_hint[0]) {
                snprintf(qcomb, sizeof(qcomb), "%s (%s)", query, page_context_hint);
            } else {
                snprintf(qcomb,
                         sizeof(qcomb),
                         "%s",
                         (query && query[0]) ? query : page_context_hint);
            }
            float* qvec = NULL;
            size_t qdim = 0;
            char   err[128] = {0};
            if (ai_embedding_generate(&ep, qcomb, 1500, &qvec, &qdim, err, sizeof(err)) == 0 &&
                qvec && qdim > 0) {
                mf_vector_hit_t vhits[20];
                size_t          vhcnt = 0;
                if (mf_vector_store_search_filtered(&vcfg,
                                                    qvec,
                                                    qdim,
                                                    user_id,
                                                    ledger_id,
                                                    20,
                                                    0.25f,
                                                    vhits,
                                                    20,
                                                    &vhcnt,
                                                    err,
                                                    sizeof(err)) == 0 &&
                    vhcnt > 0) {
                    /* 先给词法排序定位 rank */
                    qsort(order, n, sizeof(mem_rank_entry_t), cmp_lex_desc);
                    for (size_t i = 0; i < n; i++) {
                        const csilk_json_t* item = csilk_json_array_get(list, order[i].orig_idx);
                        int64_t             mid = item ? db_get_int(item, "id") : 0;
                        int                 vrank = -1;
                        for (size_t k = 0; k < vhcnt; k++) {
                            if (vhits[k].id == mid) {
                                vrank = (int)k;
                                break;
                            }
                        }
                        order[i].vec_rank = vrank;
                        double rrf = 0.0;
                        if (order[i].lex_hit) {
                            rrf += 1.0 / (60.0 + (double)i);
                        }
                        if (vrank >= 0) {
                            rrf += 1.5 / (60.0 + (double)vrank);
                            if (!order[i].pinned) {
                                snprintf(order[i].match_mode,
                                         sizeof(order[i].match_mode),
                                         "%s",
                                         order[i].lex_hit ? "hybrid" : "vector");
                            }
                        }
                        order[i].final_score = (double)order[i].lex_score + rrf * 10000.0;
                    }
                }
            }
            free(qvec);
        }
        explicit_bzero(&vcfg, sizeof(vcfg));
        ai_embedding_endpoint_clear(&ep);
    }

    if (n > 1) {
        qsort(order, n, sizeof(mem_rank_entry_t), cmp_final_desc);
    }

    size_t limit = (max_items > 0) ? max_items : (has_query ? 12 : 30);
    size_t off = (size_t)snprintf(out_buf, out_sz, "%s", kHeader);
    size_t max_body = out_sz - sizeof(kFooter) - 1;
    size_t injected = 0;

    int64_t       injected_ids[32];
    size_t        injected_id_cnt = 0;
    csilk_json_t* refs = out_injected_items ? csilk_json_array() : NULL;

    for (size_t idx = 0; idx < n && injected < limit; idx++) {
        const csilk_json_t* item = csilk_json_array_get(list, order[idx].orig_idx);
        if (!item) {
            continue;
        }
        int64_t     mid = db_get_int(item, "id");
        const char* kind = csilk_json_get_string(item, "kind");
        const char* key = csilk_json_get_string(item, "memory_key");
        const char* raw_title = csilk_json_get_string(item, "title");
        const char* raw_content = csilk_json_get_string(item, "content");
        int64_t     mlid = db_get_int(item, "ledger_id");

        char safe_title[200];
        char safe_content[960];
        char safe_key[72];
        ai_user_memory_sanitize_text(raw_title ? raw_title : "", safe_title, sizeof(safe_title));
        ai_user_memory_sanitize_text(
            raw_content ? raw_content : "", safe_content, sizeof(safe_content));
        ai_user_memory_sanitize_text(key ? key : "", safe_key, sizeof(safe_key));
        if (!safe_content[0]) {
            continue;
        }
        if (privacy_mode == AI_PRIVACY_RATIO_ONLY) {
            if (safe_title[0]) {
                char* sc_t = ai_vision_sanitize_output_text(safe_title, AI_PRIVACY_RATIO_ONLY);
                if (sc_t) {
                    snprintf(safe_title, sizeof(safe_title), "%s", sc_t);
                    free(sc_t);
                } else {
                    ai_mask_pii_text(safe_title, safe_title, sizeof(safe_title));
                }
            }
            char* sc_c = ai_vision_sanitize_output_text(safe_content, AI_PRIVACY_RATIO_ONLY);
            if (sc_c) {
                snprintf(safe_content, sizeof(safe_content), "%s", sc_c);
                free(sc_c);
            } else {
                ai_mask_pii_text(safe_content, safe_content, sizeof(safe_content));
            }
        }

        char line[1400];
        int  w = 0;
        if (safe_title[0]) {
            if (mlid > 0) {
                w = snprintf(line,
                             sizeof(line),
                             "- (%s, ledger=%lld) %s: %s (key=%s)\n",
                             kind ? kind : "fact",
                             (long long)mlid,
                             safe_title,
                             safe_content,
                             safe_key);
            } else {
                w = snprintf(line,
                             sizeof(line),
                             "- (%s) %s: %s (key=%s)\n",
                             kind ? kind : "fact",
                             safe_title,
                             safe_content,
                             safe_key);
            }
        } else {
            w = snprintf(line,
                         sizeof(line),
                         "- (%s) %s (key=%s)\n",
                         kind ? kind : "fact",
                         safe_content,
                         safe_key);
        }

        if (w <= 0 || off + (size_t)w >= max_body) {
            break;
        }
        memcpy(out_buf + off, line, (size_t)w);
        off += (size_t)w;
        out_buf[off] = '\0';
        injected++;

        if (mid > 0 && injected_id_cnt < 32) {
            injected_ids[injected_id_cnt++] = mid;
        }
        if (refs) {
            csilk_json_t* r = csilk_json_object();
            csilk_json_add_int(r, "id", mid);
            csilk_json_add_string(r, "kind", kind ? kind : "fact");
            csilk_json_add_string(r, "title", safe_title);
            csilk_json_add_string(r, "memory_key", safe_key);
            csilk_json_add_int(r, "ledger_id", mlid);
            csilk_json_add_bool(r, "pinned", order[idx].pinned != 0);
            csilk_json_add_string(r, "match_mode", order[idx].match_mode);
            csilk_json_array_append(refs, r);
        }
    }

    free(order);
    csilk_json_free(list);

    if (injected == 0) {
        if (refs) {
            csilk_json_free(refs);
        }
        out_buf[0] = '\0';
        return 0;
    }

    off += (size_t)snprintf(out_buf + off, out_sz - off, "%s", kFooter);

    if (injected_id_cnt > 0) {
        (void)mf_ai_memory_repo_record_hits(pool, user_id, injected_ids, injected_id_cnt);
    }

    if (out_injected_items) {
        *out_injected_items = refs;
    }
    return off;
}

size_t
ai_user_memory_format_prompt_for_query(void*       pool,
                                       int64_t     user_id,
                                       int64_t     ledger_id,
                                       const char* query,
                                       size_t      max_items,
                                       char*       out_buf,
                                       size_t      out_sz)
{
    return ai_user_memory_retrieve_prompt(pool,
                                          user_id,
                                          ledger_id,
                                          query,
                                          NULL,
                                          AI_PRIVACY_FULL,
                                          max_items,
                                          out_buf,
                                          out_sz,
                                          NULL);
}

size_t
ai_user_memory_format_prompt(
    void* pool, int64_t user_id, int64_t ledger_id, char* out_buf, size_t out_sz)
{
    return ai_user_memory_format_prompt_for_query(
        pool, user_id, ledger_id, NULL, 30, out_buf, out_sz);
}

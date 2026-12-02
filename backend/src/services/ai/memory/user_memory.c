#include "services/ai/memory/user_memory.h"
#include "common/db.h"
#include "infrastructure/repositories/ai_memory_repo_impl.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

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
    /* 回退尾部所有 UTF-8 延续字节 (10xxxxxx) */
    while (i > 0 && ((unsigned char)buf[i - 1] & 0xC0) == 0x80) {
        i--;
    }
    if (i < len) {
        /* 存在截断位置前面的首字节，检查其声明的多字节长度是否完整 */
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
    /* 无尾随延续字节时，仍需检查最后一个字节是否为孤立的多字节首字节 (>= 0xC0) */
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
        /* 中和潜在 Markdown 代码围栏与方括号系统标记 */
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

#define MEM_MAX_QUERY_TOKENS 32

typedef struct {
    char tok[16];
} mem_query_token_t;

typedef struct {
    size_t orig_idx;
    int    score;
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

static void
push_unique_token(mem_query_token_t* out, size_t* count, const char* tok)
{
    if (!tok || !tok[0] || *count >= MEM_MAX_QUERY_TOKENS) {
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

static size_t
extract_query_tokens(const char* query, mem_query_token_t* out)
{
    size_t count = 0;
    if (!query || !query[0]) {
        return 0;
    }
    const unsigned char* p = (const unsigned char*)query;
    while (*p && count < MEM_MAX_QUERY_TOKENS) {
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
                push_unique_token(out, &count, wbuf);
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
                    push_unique_token(out, &count, bg);
                }
            }
            p += len1;
            continue;
        }
        p++;
    }
    return count;
}

static int
cmp_rank_entries(const void* a, const void* b)
{
    const mem_rank_entry_t* ea = (const mem_rank_entry_t*)a;
    const mem_rank_entry_t* eb = (const mem_rank_entry_t*)b;
    if (eb->score != ea->score) {
        return (eb->score > ea->score) ? 1 : -1;
    }
    return (ea->orig_idx > eb->orig_idx) - (ea->orig_idx < eb->orig_idx);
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

    csilk_json_t* list = mf_ai_memory_repo_list(pool, user_id, ledger_id, false, NULL);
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

    bool              has_query = (query && query[0] != '\0');
    mem_query_token_t qtoks[MEM_MAX_QUERY_TOKENS];
    size_t            qtok_cnt = has_query ? extract_query_tokens(query, qtoks) : 0;

    size_t            n = csilk_json_array_size(list);
    mem_rank_entry_t* order = (mem_rank_entry_t*)calloc(n, sizeof(mem_rank_entry_t));
    if (!order) {
        csilk_json_free(list);
        return 0;
    }

    for (size_t i = 0; i < n; i++) {
        order[i].orig_idx = i;
        order[i].score = 0;
        if (!has_query) {
            continue;
        }
        const csilk_json_t* item = csilk_json_array_get(list, i);
        if (!item) {
            continue;
        }
        const char* kind = csilk_json_get_string(item, "kind");
        const char* key = csilk_json_get_string(item, "memory_key");
        const char* raw_title = csilk_json_get_string(item, "title");
        const char* raw_content = csilk_json_get_string(item, "content");
        int64_t     mlid = db_get_int(item, "ledger_id");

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

        if (qtok_cnt > 0) {
            char safe_title[96], safe_content[260], safe_key[72];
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
            score += title_bonus + content_bonus;
        }
        order[i].score = score;
    }

    if (has_query && n > 1) {
        qsort(order, n, sizeof(mem_rank_entry_t), cmp_rank_entries);
    }

    size_t limit = (max_items > 0) ? max_items : (has_query ? 12 : 30);
    size_t off = (size_t)snprintf(out_buf, out_sz, "%s", kHeader);
    size_t max_body = out_sz - sizeof(kFooter) - 1;
    size_t injected = 0;

    for (size_t idx = 0; idx < n && injected < limit; idx++) {
        const csilk_json_t* item = csilk_json_array_get(list, order[idx].orig_idx);
        if (!item) {
            continue;
        }
        const char* kind = csilk_json_get_string(item, "kind");
        const char* key = csilk_json_get_string(item, "memory_key");
        const char* raw_title = csilk_json_get_string(item, "title");
        const char* raw_content = csilk_json_get_string(item, "content");
        int64_t     mlid = db_get_int(item, "ledger_id");

        char safe_title[96];
        char safe_content[260];
        char safe_key[72];
        ai_user_memory_sanitize_text(raw_title ? raw_title : "", safe_title, sizeof(safe_title));
        ai_user_memory_sanitize_text(
            raw_content ? raw_content : "", safe_content, sizeof(safe_content));
        ai_user_memory_sanitize_text(key ? key : "", safe_key, sizeof(safe_key));
        if (!safe_content[0]) {
            continue;
        }

        char line[512];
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
    }

    free(order);
    csilk_json_free(list);

    if (injected == 0) {
        out_buf[0] = '\0';
        return 0;
    }

    off += (size_t)snprintf(out_buf + off, out_sz - off, "%s", kFooter);
    return off;
}

size_t
ai_user_memory_format_prompt(
    void* pool, int64_t user_id, int64_t ledger_id, char* out_buf, size_t out_sz)
{
    return ai_user_memory_format_prompt_for_query(
        pool, user_id, ledger_id, NULL, 30, out_buf, out_sz);
}

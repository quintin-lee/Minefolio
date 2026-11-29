#include "services/ai/memory/user_memory.h"
#include "common/db.h"
#include "infrastructure/repositories/ai_memory_repo_impl.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>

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
    while (j > 0 && buf[j - 1] == ' ') {
        j--;
    }
    buf[j] = '\0';
}

size_t
ai_user_memory_format_prompt(
    void* pool, int64_t user_id, int64_t ledger_id, char* out_buf, size_t out_sz)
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

    size_t off = (size_t)snprintf(out_buf, out_sz, "%s", kHeader);
    size_t max_body = out_sz - sizeof(kFooter) - 1;
    size_t n = csilk_json_array_size(list);
    size_t injected = 0;

    for (size_t i = 0; i < n && injected < 30; i++) {
        const csilk_json_t* item = csilk_json_array_get(list, i);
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

    csilk_json_free(list);

    if (injected == 0) {
        out_buf[0] = '\0';
        return 0;
    }

    off += (size_t)snprintf(out_buf + off, out_sz - off, "%s", kFooter);
    return off;
}

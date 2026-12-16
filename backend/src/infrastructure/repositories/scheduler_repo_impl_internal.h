#pragma once

static inline void
mf_scheduler_repo_get_now_str(char* buf, size_t len)
{
    time_t    now = time(NULL);
    struct tm tm_now;
    gmtime_r(&now, &tm_now);
    strftime(buf, len, "%Y-%m-%d %H:%M:%S", &tm_now);
}

static csilk_json_t*
mf_scheduler_normalize_row(const csilk_json_t* row,
                           const char* const*  int_keys,
                           size_t              n_int,
                           const char* const*  str_keys,
                           size_t              n_str)
{
    if (!row) {
        return NULL;
    }
    csilk_json_t* obj = csilk_json_object();
    if (!obj) {
        return NULL;
    }
    for (size_t i = 0; i < n_int; ++i) {
        csilk_json_add_int(obj, int_keys[i], db_get_int(row, int_keys[i]));
    }
    for (size_t i = 0; i < n_str; ++i) {
        const char* v = csilk_json_get_string(row, str_keys[i]);
        csilk_json_add_string(obj, str_keys[i], v ? v : "");
    }
    return obj;
}

static inline csilk_json_t*
mf_scheduler_normalize_row_array(csilk_json_t*      raw,
                                 const char* const* int_keys,
                                 size_t             n_int,
                                 const char* const* str_keys,
                                 size_t             n_str)
{
    if (!raw) {
        return NULL;
    }
    csilk_json_t* out = csilk_json_array();
    if (!out) {
        csilk_json_free(raw);
        return NULL;
    }
    if (csilk_json_is_array(raw)) {
        size_t n = csilk_json_array_size(raw);
        for (size_t i = 0; i < n; ++i) {
            csilk_json_t* item = mf_scheduler_normalize_row(
                csilk_json_array_get(raw, i), int_keys, n_int, str_keys, n_str);
            if (item) {
                csilk_json_array_append(out, item);
            }
        }
    }
    csilk_json_free(raw);
    return out;
}

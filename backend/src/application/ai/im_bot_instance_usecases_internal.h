#pragma once

static void
im_inst_err(char* err, size_t err_cap, const char* msg)
{
    if (err && err_cap > 0) {
        snprintf(err, err_cap, "%s", msg ? msg : "");
    }
}

static const char*
im_inst_body_str(csilk_json_t* body, const char* key)
{
    if (!body) {
        return NULL;
    }
    const char* v = csilk_json_get_string(body, key);
    return (v && v[0]) ? v : NULL;
}

static csilk_json_t*
im_instance_normalize_row(const csilk_json_t* row)
{
    if (!row || !csilk_json_is_object(row)) {
        return NULL;
    }
    csilk_json_t* out = csilk_json_object();
    if (!out) {
        return NULL;
    }
    size_t n = csilk_json_object_size(row);
    for (size_t i = 0; i < n; i++) {
        const char*         key = csilk_json_object_key(row, i);
        const csilk_json_t* val = csilk_json_object_val(row, i);
        if (!key || !val) {
            continue;
        }
        if (strcmp(key, "id") == 0 || strcmp(key, "mf_user_id") == 0 ||
            strcmp(key, "login_epoch") == 0 || strcmp(key, "verify_attempts") == 0) {
            csilk_json_add_int(out, key, db_get_int(row, key));
        } else if (strcmp(key, "enabled") == 0) {
            csilk_json_add_bool(out, key, db_get_bool(row, key) != 0);
        } else {
            csilk_json_t* copy = csilk_json_copy(val);
            if (copy && !csilk_json_add_object(out, key, copy)) {
                csilk_json_free(copy);
            }
        }
    }
    return out;
}

static csilk_json_t*
im_instance_normalize_owned(csilk_json_t* row)
{
    if (!row) {
        return NULL;
    }
    csilk_json_t* norm = im_instance_normalize_row(row);
    csilk_json_free(row);
    return norm;
}

static csilk_json_t*
im_instance_normalize_list(csilk_json_t* list)
{
    csilk_json_t* out = csilk_json_array();
    if (!out) {
        if (list) {
            csilk_json_free(list);
        }
        return NULL;
    }
    if (list && csilk_json_is_array(list)) {
        size_t n = csilk_json_array_size(list);
        for (size_t i = 0; i < n; i++) {
            csilk_json_t* norm = im_instance_normalize_row(csilk_json_array_get(list, i));
            if (norm && !csilk_json_array_append(out, norm)) {
                csilk_json_free(norm);
            }
        }
    }
    if (list) {
        csilk_json_free(list);
    }
    return out;
}

static int
im_inst_valid_status(const char* status)
{
    static const char* kAllowed[] = {"pending_login",
                                     "qr_ready",
                                     "scanned",
                                     "need_verifycode",
                                     "active",
                                     "session_expired",
                                     "expired",
                                     "error",
                                     NULL};
    if (!status || !status[0]) {
        return 0;
    }
    for (int i = 0; kAllowed[i]; i++) {
        if (strcmp(status, kAllowed[i]) == 0) {
            return 1;
        }
    }
    return 0;
}

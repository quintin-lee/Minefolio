#include "common/sql_builder.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    char*        buf;
    size_t       cap;
    size_t*      len;
    const char** params;
    int*         param_count;
    char*        arena;
    size_t       arena_cap;
    size_t*      arena_used;
    bool*        overflow;
} sql_core_t;

static sql_core_t
builder_core(mf_sql_builder_t* b)
{
    sql_core_t c = {
        .buf = b->buf,
        .cap = b->cap,
        .len = &b->len,
        .params = b->params,
        .param_count = &b->param_count,
        .arena = b->arena,
        .arena_cap = sizeof(b->arena),
        .arena_used = &b->arena_used,
        .overflow = &b->overflow,
    };
    return c;
}

static sql_core_t
clause_core(mf_sql_clause_t* cl)
{
    sql_core_t c = {
        .buf = cl->buf,
        .cap = sizeof(cl->buf),
        .len = &cl->len,
        .params = cl->params,
        .param_count = &cl->param_count,
        .arena = cl->arena,
        .arena_cap = sizeof(cl->arena),
        .arena_used = &cl->arena_used,
        .overflow = &cl->overflow,
    };
    return c;
}

static void
core_append_n(sql_core_t* c, const char* s, size_t n)
{
    if (*c->overflow || !s) {
        return;
    }
    if (n == 0) {
        return;
    }
    if (*c->len + n >= c->cap) {
        *c->overflow = true;
        return;
    }
    memcpy(c->buf + *c->len, s, n);
    *c->len += n;
    c->buf[*c->len] = '\0';
}

static void
core_vappendf(sql_core_t* c, const char* fmt, va_list ap)
{
    if (*c->overflow || !fmt) {
        return;
    }
    size_t avail = c->cap - *c->len;
    int    n = vsnprintf(c->buf + *c->len, avail, fmt, ap);
    if (n < 0 || (size_t)n >= avail) {
        c->buf[*c->len] = '\0';
        *c->overflow = true;
        return;
    }
    *c->len += (size_t)n;
}

static void
core_bind_str(sql_core_t* c, const char* val)
{
    if (*c->overflow) {
        return;
    }
    if (*c->param_count >= MF_SQL_MAX_PARAMS) {
        *c->overflow = true;
        return;
    }
    c->params[(*c->param_count)++] = val ? val : "";
    c->params[*c->param_count] = NULL;
}

static void
core_bind_str_copy(sql_core_t* c, const char* val)
{
    if (*c->overflow) {
        return;
    }
    const char* src = val ? val : "";
    size_t      need = strlen(src) + 1;
    if (*c->arena_used + need > c->arena_cap) {
        *c->overflow = true;
        return;
    }
    char* dst = c->arena + *c->arena_used;
    memcpy(dst, src, need);
    *c->arena_used += need;
    core_bind_str(c, dst);
}

static void
core_bind_f64_or_i64(sql_core_t* c, const char* fmt, ...)
{
    if (*c->overflow) {
        return;
    }
    char    tmp[64];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= sizeof(tmp)) {
        *c->overflow = true;
        return;
    }
    core_bind_str_copy(c, tmp);
}

static void
core_append_in_i64(sql_core_t* c, const int64_t* ids, int count)
{
    if (*c->overflow) {
        return;
    }
    if (!ids || count <= 0) {
        *c->overflow = true;
        return;
    }
    core_append_n(c, "(", 1);
    for (int i = 0; i < count; i++) {
        core_append_n(c, i == 0 ? "?" : ",?", i == 0 ? 1 : 2);
        core_bind_f64_or_i64(c, "%lld", (long long)ids[i]);
    }
    core_append_n(c, ")", 1);
}

static void
core_append_in_str(sql_core_t* c, const char* const* vals, int count)
{
    if (*c->overflow) {
        return;
    }
    if (!vals || count <= 0) {
        *c->overflow = true;
        return;
    }
    core_append_n(c, "(", 1);
    for (int i = 0; i < count; i++) {
        core_append_n(c, i == 0 ? "?" : ",?", i == 0 ? 1 : 2);
        core_bind_str_copy(c, vals[i]);
    }
    core_append_n(c, ")", 1);
}

void
mf_sql_init(mf_sql_builder_t* b, char* buf, size_t cap)
{
    memset(b, 0, sizeof(*b));
    b->buf = buf;
    b->cap = cap;
    if (!buf || cap == 0) {
        b->overflow = true;
        return;
    }
    b->buf[0] = '\0';
}

bool
mf_sql_ok(const mf_sql_builder_t* b)
{
    return b && !b->overflow;
}

const char*
mf_sql_str(const mf_sql_builder_t* b)
{
    if (!b || !b->buf || b->overflow) {
        return "";
    }
    return b->buf;
}

const char**
mf_sql_params(mf_sql_builder_t* b)
{
    static const char* empty[1] = {NULL};
    if (!b || b->overflow) {
        return empty;
    }
    b->params[b->param_count] = NULL;
    return b->params;
}

int
mf_sql_param_count(const mf_sql_builder_t* b)
{
    return b ? b->param_count : 0;
}

void
mf_sql_append(mf_sql_builder_t* b, const char* literal)
{
    if (!b || !literal) {
        return;
    }
    sql_core_t c = builder_core(b);
    core_append_n(&c, literal, strlen(literal));
}

void
mf_sql_appendf(mf_sql_builder_t* b, const char* fmt, ...)
{
    if (!b || !fmt) {
        return;
    }
    sql_core_t c = builder_core(b);
    va_list    ap;
    va_start(ap, fmt);
    core_vappendf(&c, fmt, ap);
    va_end(ap);
}

void
mf_sql_bind_str(mf_sql_builder_t* b, const char* val)
{
    if (!b) {
        return;
    }
    sql_core_t c = builder_core(b);
    core_bind_str(&c, val);
}

void
mf_sql_bind_str_copy(mf_sql_builder_t* b, const char* val)
{
    if (!b) {
        return;
    }
    sql_core_t c = builder_core(b);
    core_bind_str_copy(&c, val);
}

void
mf_sql_bind_end_of_day(mf_sql_builder_t* b, const char* date)
{
    if (!b) {
        return;
    }
    char       out[20];
    sql_core_t c = builder_core(b);
    core_bind_str_copy(&c, mf_sql_end_of_day(date, out));
}

void
mf_sql_bind_i64(mf_sql_builder_t* b, int64_t val)
{
    if (!b) {
        return;
    }
    sql_core_t c = builder_core(b);
    core_bind_f64_or_i64(&c, "%lld", (long long)val);
}

void
mf_sql_bind_int(mf_sql_builder_t* b, int val)
{
    if (!b) {
        return;
    }
    sql_core_t c = builder_core(b);
    core_bind_f64_or_i64(&c, "%d", val);
}

void
mf_sql_bind_f64(mf_sql_builder_t* b, const char* fmt, double val)
{
    if (!b || !fmt) {
        if (b) {
            b->overflow = true;
        }
        return;
    }
    sql_core_t c = builder_core(b);
    core_bind_f64_or_i64(&c, fmt, val);
}

void
mf_sql_append_in_i64(mf_sql_builder_t* b, const int64_t* ids, int count)
{
    if (!b) {
        return;
    }
    sql_core_t c = builder_core(b);
    core_append_in_i64(&c, ids, count);
}

void
mf_sql_append_in_str(mf_sql_builder_t* b, const char* const* vals, int count)
{
    if (!b) {
        return;
    }
    sql_core_t c = builder_core(b);
    core_append_in_str(&c, vals, count);
}

static void
append_set_prefix(mf_sql_builder_t* b, bool* has_set)
{
    if (!has_set) {
        b->overflow = true;
        return;
    }
    if (*has_set) {
        mf_sql_append(b, ", ");
    }
    *has_set = true;
}

void
mf_sql_set_str(mf_sql_builder_t* b, bool* has_set, const char* col, const char* val)
{
    if (!b || !col) {
        if (b) {
            b->overflow = true;
        }
        return;
    }
    append_set_prefix(b, has_set);
    mf_sql_appendf(b, "%s=?", col);
    mf_sql_bind_str(b, val);
}

void
mf_sql_set_i64(mf_sql_builder_t* b, bool* has_set, const char* col, int64_t val)
{
    if (!b || !col) {
        if (b) {
            b->overflow = true;
        }
        return;
    }
    append_set_prefix(b, has_set);
    mf_sql_appendf(b, "%s=?", col);
    mf_sql_bind_i64(b, val);
}

void
mf_sql_set_raw(mf_sql_builder_t* b, bool* has_set, const char* assignment)
{
    if (!b || !assignment) {
        if (b) {
            b->overflow = true;
        }
        return;
    }
    append_set_prefix(b, has_set);
    mf_sql_append(b, assignment);
}

void
mf_sql_clause_init(mf_sql_clause_t* cl)
{
    memset(cl, 0, sizeof(*cl));
}

bool
mf_sql_clause_ok(const mf_sql_clause_t* cl)
{
    return cl && !cl->overflow;
}

void
mf_sql_clause_append(mf_sql_clause_t* cl, const char* literal)
{
    if (!cl || !literal) {
        return;
    }
    sql_core_t c = clause_core(cl);
    core_append_n(&c, literal, strlen(literal));
}

void
mf_sql_clause_appendf(mf_sql_clause_t* cl, const char* fmt, ...)
{
    if (!cl || !fmt) {
        return;
    }
    sql_core_t c = clause_core(cl);
    va_list    ap;
    va_start(ap, fmt);
    core_vappendf(&c, fmt, ap);
    va_end(ap);
}

void
mf_sql_clause_bind_str(mf_sql_clause_t* cl, const char* val)
{
    if (!cl) {
        return;
    }
    sql_core_t c = clause_core(cl);
    core_bind_str(&c, val);
}

void
mf_sql_clause_bind_str_copy(mf_sql_clause_t* cl, const char* val)
{
    if (!cl) {
        return;
    }
    sql_core_t c = clause_core(cl);
    core_bind_str_copy(&c, val);
}

void
mf_sql_clause_bind_end_of_day(mf_sql_clause_t* cl, const char* date)
{
    if (!cl) {
        return;
    }
    char       out[20];
    sql_core_t c = clause_core(cl);
    core_bind_str_copy(&c, mf_sql_end_of_day(date, out));
}

void
mf_sql_clause_bind_i64(mf_sql_clause_t* cl, int64_t val)
{
    if (!cl) {
        return;
    }
    sql_core_t c = clause_core(cl);
    core_bind_f64_or_i64(&c, "%lld", (long long)val);
}

void
mf_sql_clause_bind_int(mf_sql_clause_t* cl, int val)
{
    if (!cl) {
        return;
    }
    sql_core_t c = clause_core(cl);
    core_bind_f64_or_i64(&c, "%d", val);
}

void
mf_sql_clause_bind_f64(mf_sql_clause_t* cl, const char* fmt, double val)
{
    if (!cl || !fmt) {
        if (cl) {
            cl->overflow = true;
        }
        return;
    }
    sql_core_t c = clause_core(cl);
    core_bind_f64_or_i64(&c, fmt, val);
}

void
mf_sql_clause_append_in_i64(mf_sql_clause_t* cl, const int64_t* ids, int count)
{
    if (!cl) {
        return;
    }
    sql_core_t c = clause_core(cl);
    core_append_in_i64(&c, ids, count);
}

void
mf_sql_clause_append_in_str(mf_sql_clause_t* cl, const char* const* vals, int count)
{
    if (!cl) {
        return;
    }
    sql_core_t c = clause_core(cl);
    core_append_in_str(&c, vals, count);
}

void
mf_sql_append_clause(mf_sql_builder_t* b, const mf_sql_clause_t* cl)
{
    if (!b || !cl) {
        if (b) {
            b->overflow = true;
        }
        return;
    }
    if (b->overflow || cl->overflow) {
        b->overflow = true;
        return;
    }
    sql_core_t bc = builder_core(b);
    core_append_n(&bc, cl->buf, cl->len);
    for (int i = 0; i < cl->param_count && !b->overflow; i++) {
        const char* p = cl->params[i];
        if (p >= cl->arena && p < cl->arena + cl->arena_used) {
            core_bind_str_copy(&bc, p);
        } else {
            core_bind_str(&bc, p);
        }
    }
}

const char*
mf_sql_end_of_day(const char* date, char out[20])
{
    if (date == NULL || strlen(date) != 10 || date[4] != '-' || date[7] != '-') {
        return date;
    }
    snprintf(out, 20, "%s 23:59:59", date);
    return out;
}

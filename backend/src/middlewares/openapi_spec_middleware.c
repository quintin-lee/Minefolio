/**
 * @file openapi_spec_middleware.c
 * @brief Serve the canonical OpenAPI 3.1 JSON at GET /openapi.json
 */

#include "middlewares/openapi_spec_middleware.h"

#include "csilk/core/ctx/context.h"
#include "csilk/core/ctx/response.h"
#include "csilk/core/middleware.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Process-lifetime buffer; the spec is loaded once at startup. */
static char* s_spec_json = NULL;

static char*
read_spec_file(const char* path)
{
    FILE* f = fopen(path, "rb");
    if (!f) {
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long n = ftell(f);
    if (n <= 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    char* buf = malloc((size_t)n + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t got = fread(buf, 1, (size_t)n, f);
    fclose(f);
    if (got != (size_t)n) {
        free(buf);
        return NULL;
    }
    buf[got] = '\0';
    return buf;
}

static int
try_load_spec(const char* path)
{
    if (!path || path[0] == '\0') {
        return 0;
    }
    char* json = read_spec_file(path);
    if (!json) {
        return 0;
    }
    s_spec_json = json;
    CSILK_LOG_I("OpenAPI 3.1 spec loaded from %s", path);
    return 1;
}

void
mf_openapi_spec_init(int enabled)
{
    if (!enabled || s_spec_json) {
        return;
    }

    /* Env override first. getenv() may be NULL, so it must not be placed in a
     * NULL-terminated candidate array (it would terminate the loop early). */
    if (try_load_spec(getenv("MINEFOLIO_OPENAPI_SPEC_FILE"))) {
        return;
    }

    const char* candidates[] = {
        "/app/share/openapi.json",
        "docs/openapi/openapi.json",
        "../docs/openapi/openapi.json",
        NULL,
    };
    for (size_t i = 0; candidates[i] != NULL; ++i) {
        if (try_load_spec(candidates[i])) {
            return;
        }
    }
    CSILK_LOG_W(
        "OpenAPI 3.1 spec not found; /openapi.json falls back to csilk's auto-generated 3.0.3");
}

void
mf_openapi_spec_middleware(csilk_ctx_t* c)
{
    if (!s_spec_json) {
        csilk_next(c);
        return;
    }

    const char* method = csilk_ctx_get_method(c);
    const char* path = csilk_ctx_get_path(c);
    if (!method || !path || strcmp(method, "GET") != 0 || strcmp(path, "/openapi.json") != 0) {
        csilk_next(c);
        return;
    }

    csilk_ctx_set_header(c, "Content-Type", "application/json; charset=utf-8");
    csilk_string(c, CSILK_STATUS_OK, s_spec_json);
    csilk_abort(c);
}

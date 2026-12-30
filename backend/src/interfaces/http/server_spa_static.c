#include "interfaces/http/server_spa_static.h"

#include "csilk/core/ctx/context.h"
#include "csilk/core/ctx/response.h"
#include "csilk/core/log.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

static char g_spa_dist_dir[PATH_MAX] = {0};
static char g_spa_index_html[PATH_MAX] = {0};

static bool
path_has_control_or_traversal(const char* path)
{
    if (!path) {
        return true;
    }
    for (const char* p = path; *p; p++) {
        unsigned char ch = (unsigned char)*p;
        if (ch < 0x20 || ch == 0x7f || ch == '\\') {
            return true;
        }
        if (p[0] == '.' && p[1] == '.') {
            char prev = (p == path) ? '\0' : p[-1];
            char next = p[2];
            if ((prev == '\0' || prev == '/') && (next == '\0' || next == '/')) {
                return true;
            }
        }
    }
    return false;
}

static bool
path_matches_prefix(const char* path, const char* prefix)
{
    size_t len = strlen(prefix);
    return strncmp(path, prefix, len) == 0 && (path[len] == '\0' || path[len] == '/');
}

static bool
is_reserved_non_spa_path(const char* path)
{
    return path_matches_prefix(path, "/api") || path_matches_prefix(path, "/mcp") ||
           path_matches_prefix(path, "/csilk-admin") || path_matches_prefix(path, "/healthz") ||
           path_matches_prefix(path, "/readyz") || path_matches_prefix(path, "/openapi.json");
}

static bool
looks_like_static_asset_path(const char* path)
{
    if (strncmp(path, "/static/", 8) == 0) {
        return true;
    }
    const char* slash = strrchr(path, '/');
    const char* seg = slash ? slash + 1 : path;
    return strchr(seg, '.') != NULL;
}

static const char*
mime_type_for_path(const char* path)
{
    const char* dot = path ? strrchr(path, '.') : NULL;
    if (!dot) {
        return "application/octet-stream";
    }
    if (strcasecmp(dot, ".html") == 0 || strcasecmp(dot, ".htm") == 0) {
        return "text/html; charset=utf-8";
    }
    if (strcasecmp(dot, ".js") == 0 || strcasecmp(dot, ".mjs") == 0) {
        return "application/javascript; charset=utf-8";
    }
    if (strcasecmp(dot, ".css") == 0) {
        return "text/css; charset=utf-8";
    }
    if (strcasecmp(dot, ".json") == 0 || strcasecmp(dot, ".webmanifest") == 0) {
        return "application/json; charset=utf-8";
    }
    if (strcasecmp(dot, ".svg") == 0) {
        return "image/svg+xml";
    }
    if (strcasecmp(dot, ".png") == 0) {
        return "image/png";
    }
    if (strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0) {
        return "image/jpeg";
    }
    if (strcasecmp(dot, ".gif") == 0) {
        return "image/gif";
    }
    if (strcasecmp(dot, ".webp") == 0) {
        return "image/webp";
    }
    if (strcasecmp(dot, ".ico") == 0) {
        return "image/x-icon";
    }
    if (strcasecmp(dot, ".woff") == 0) {
        return "font/woff";
    }
    if (strcasecmp(dot, ".woff2") == 0) {
        return "font/woff2";
    }
    if (strcasecmp(dot, ".ttf") == 0) {
        return "font/ttf";
    }
    if (strcasecmp(dot, ".otf") == 0) {
        return "font/otf";
    }
    if (strcasecmp(dot, ".wasm") == 0) {
        return "application/wasm";
    }
    if (strcasecmp(dot, ".txt") == 0 || strcasecmp(dot, ".map") == 0) {
        return "text/plain; charset=utf-8";
    }
    return "application/octet-stream";
}

static void
serve_local_file_sync(csilk_ctx_t* c, const char* file_path)
{
    int fd = open(file_path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        csilk_string(c, CSILK_STATUS_NOT_FOUND, "Not Found");
        return;
    }

    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        csilk_string(c, CSILK_STATUS_NOT_FOUND, "Not Found");
        return;
    }
    if (st.st_size < 0 || (uint64_t)st.st_size > (64ULL * 1024ULL * 1024ULL)) {
        close(fd);
        csilk_string(c, 413, "Payload Too Large");
        return;
    }

    size_t sz = (size_t)st.st_size;
    char*  buf = malloc(sz > 0 ? sz : 1);
    if (!buf) {
        close(fd);
        csilk_string(c, CSILK_STATUS_INTERNAL_SERVER_ERROR, "Out of memory");
        return;
    }

    size_t off = 0;
    while (off < sz) {
        ssize_t r = read(fd, buf + off, sz - off);
        if (r < 0) {
            if (errno == EINTR) {
                continue;
            }
            close(fd);
            free(buf);
            csilk_string(c, CSILK_STATUS_INTERNAL_SERVER_ERROR, "Read error");
            return;
        }
        if (r == 0) {
            sz = off;
            break;
        }
        off += (size_t)r;
    }
    close(fd);

    const char* mime = mime_type_for_path(file_path);
    csilk_ctx_set_header(c, "Content-Type", mime);
    const char* dot = strrchr(file_path, '.');
    if (dot && (strcasecmp(dot, ".html") == 0 || strcasecmp(dot, ".htm") == 0)) {
        csilk_ctx_set_header(c, "Cache-Control", "no-cache");
    }
    csilk_status(c, CSILK_STATUS_OK);
    csilk_ctx_set_response_body_ex(c, buf, sz, CSILK_OWN_HEAP);
}

static void
spa_static_handler(csilk_ctx_t* c)
{
    const char* path = csilk_ctx_get_path(c);
    if (!path || !path[0]) {
        path = "/";
    }

    if (path_has_control_or_traversal(path)) {
        csilk_string(c, CSILK_STATUS_FORBIDDEN, "Forbidden");
        return;
    }

    if (is_reserved_non_spa_path(path)) {
        csilk_string(c, CSILK_STATUS_NOT_FOUND, "Not Found");
        return;
    }

    const char* rel = path;
    while (*rel == '/') {
        rel++;
    }
    if (*rel == '\0') {
        serve_local_file_sync(c, g_spa_index_html);
        return;
    }

    char candidate[PATH_MAX];
    int  n = snprintf(candidate, sizeof(candidate), "%s/%s", g_spa_dist_dir, rel);
    if (n < 0 || (size_t)n >= sizeof(candidate)) {
        csilk_string(c, CSILK_STATUS_FORBIDDEN, "Forbidden");
        return;
    }

    char resolved[PATH_MAX];
    if (realpath(candidate, resolved) != NULL) {
        size_t root_len = strlen(g_spa_dist_dir);
        if (strncmp(resolved, g_spa_dist_dir, root_len) != 0 ||
            (resolved[root_len] != '/' && resolved[root_len] != '\0')) {
            csilk_string(c, CSILK_STATUS_FORBIDDEN, "Forbidden");
            return;
        }
        struct stat st;
        if (stat(resolved, &st) == 0 && S_ISREG(st.st_mode)) {
            serve_local_file_sync(c, resolved);
            return;
        }
    }

    if (looks_like_static_asset_path(path)) {
        csilk_string(c, CSILK_STATUS_NOT_FOUND, "Not Found");
        return;
    }

    serve_local_file_sync(c, g_spa_index_html);
}

static const char*
resolve_default_dist_dir(const char* override_dir)
{
    if (override_dir && override_dir[0]) {
        return override_dir;
    }
    if (access("./frontend/dist", F_OK) == 0) {
        return "./frontend/dist";
    }
    if (access("../frontend/dist", F_OK) == 0) {
        return "../frontend/dist";
    }
    if (access("dist", F_OK) == 0) {
        return "dist";
    }
    return "./frontend/dist";
}

int
minefolio_server_mount_static(csilk_app_t* app,
                              const char*  static_dir,
                              bool         enable_spa_fallback,
                              char*        err_buf,
                              size_t       err_cap)
{
    const char* dist_raw = resolve_default_dist_dir(static_dir);
    if (enable_spa_fallback) {
        if (realpath(dist_raw, g_spa_dist_dir) == NULL) {
            if (err_buf && err_cap > 0) {
                snprintf(err_buf, err_cap, "Frontend dist directory not found: %s", dist_raw);
            }
            return -1;
        }
        int idx_n = snprintf(
            g_spa_index_html, sizeof(g_spa_index_html), "%s/index.html", g_spa_dist_dir);
        if (idx_n < 0 || (size_t)idx_n >= sizeof(g_spa_index_html) ||
            access(g_spa_index_html, R_OK) != 0) {
            if (err_buf && err_cap > 0) {
                snprintf(err_buf, err_cap, "Frontend entry not found: %s/index.html", g_spa_dist_dir);
            }
            return -1;
        }
        csilk_app_get(app, "/", spa_static_handler);
        csilk_app_get(app, "/*path", spa_static_handler);
        CSILK_LOG_I("SPA static serving enabled: %s", g_spa_dist_dir);
    } else {
        csilk_app_static(app, "/", dist_raw);
    }
    return 0;
}

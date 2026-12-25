#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "desktop_config.h"
#include "desktop_env.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

static void
set_cfg_err(char* err_buf, size_t err_cap, const char* fmt, ...)
{
    if (!err_buf || err_cap == 0 || !fmt) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err_buf, err_cap, fmt, ap);
    va_end(ap);
}

static char*
trim_ascii_inplace(char* s)
{
    if (!s) {
        return s;
    }
    while (*s && isspace((unsigned char)*s)) {
        s++;
    }
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) {
        s[--len] = '\0';
    }
    return s;
}

static bool
has_control_or_space(const char* s)
{
    for (const unsigned char* p = (const unsigned char*)s; *p; p++) {
        if (*p <= 0x20 || *p == 0x7f) {
            return true;
        }
    }
    return false;
}

static int
clamp_int(int val, int lo, int hi)
{
    if (val < lo) {
        return lo;
    }
    if (val > hi) {
        return hi;
    }
    return val;
}

static bool
parse_bool_val(const char* val)
{
    if (!val) {
        return false;
    }
    return strcmp(val, "1") == 0 || strcasecmp(val, "true") == 0 ||
           strcasecmp(val, "yes") == 0 || strcasecmp(val, "on") == 0;
}

void
mf_desktop_config_init_defaults(mf_desktop_config_t* cfg)
{
    if (!cfg) {
        return;
    }
    memset(cfg, 0, sizeof(*cfg));
    cfg->mode = MF_DESKTOP_MODE_LOCAL;
    cfg->server_url[0] = '\0';
    cfg->preferred_port = 18480;
    cfg->minimize_to_tray = false;
    cfg->devtools = false;
    cfg->window_width = 1280;
    cfg->window_height = 840;
}

int
mf_desktop_normalize_server_url(const char* raw,
                                char*       out_url,
                                size_t      out_cap,
                                char*       err_buf,
                                size_t      err_cap)
{
    if (out_url && out_cap > 0) {
        out_url[0] = '\0';
    }
    if (err_buf && err_cap > 0) {
        err_buf[0] = '\0';
    }
    if (!raw || !out_url || out_cap == 0) {
        set_cfg_err(err_buf, err_cap, "Invalid URL buffer.");
        return -1;
    }

    char   buf[1024];
    size_t raw_len = strlen(raw);
    if (raw_len >= sizeof(buf)) {
        set_cfg_err(err_buf, err_cap, "Server URL is too long.");
        return -1;
    }
    memcpy(buf, raw, raw_len + 1);
    char* trimmed = trim_ascii_inplace(buf);
    if (!trimmed[0]) {
        set_cfg_err(err_buf, err_cap, "Server URL cannot be empty.");
        return -1;
    }
    if (has_control_or_space(trimmed)) {
        set_cfg_err(err_buf, err_cap, "Server URL must not contain spaces or control characters.");
        return -1;
    }

    const char* scheme_pos = strstr(trimmed, "://");
    if (!scheme_pos) {
        set_cfg_err(err_buf, err_cap, "Server URL must start with http:// or https://.");
        return -1;
    }

    size_t scheme_len = (size_t)(scheme_pos - trimmed);
    char   scheme[16];
    if (scheme_len == 0 || scheme_len >= sizeof(scheme)) {
        set_cfg_err(err_buf, err_cap, "Only http:// and https:// URLs are supported.");
        return -1;
    }
    for (size_t i = 0; i < scheme_len; i++) {
        scheme[i] = (char)tolower((unsigned char)trimmed[i]);
    }
    scheme[scheme_len] = '\0';
    if (strcmp(scheme, "http") != 0 && strcmp(scheme, "https") != 0) {
        set_cfg_err(err_buf, err_cap, "Only http:// and https:// URLs are supported.");
        return -1;
    }

    const char* rest = scheme_pos + 3;
    if (!rest[0] || rest[0] == '/' || rest[0] == '?' || rest[0] == '#') {
        set_cfg_err(err_buf, err_cap, "Server URL must include a valid host name or IP address.");
        return -1;
    }

    const char* slash_pos = strpbrk(rest, "/?#");
    size_t      auth_len = slash_pos ? (size_t)(slash_pos - rest) : strlen(rest);
    if (auth_len == 0 || memchr(rest, '@', auth_len) != NULL) {
        set_cfg_err(err_buf, err_cap, "Server URL authority is invalid.");
        return -1;
    }

    int wn = snprintf(out_url, out_cap, "%s://%s", scheme, rest);
    if (wn <= 0 || (size_t)wn >= out_cap) {
        out_url[0] = '\0';
        set_cfg_err(err_buf, err_cap, "Server URL exceeds maximum length.");
        return -1;
    }

    size_t min_len = scheme_len + 3;
    size_t out_len = (size_t)wn;
    while (out_len > min_len && out_url[out_len - 1] == '/') {
        out_url[--out_len] = '\0';
    }
    return 0;
}

void
mf_desktop_extract_origin(const char* url, char* out, size_t out_cap)
{
    if (!out || out_cap == 0) {
        return;
    }
    out[0] = '\0';
    if (!url || !url[0]) {
        return;
    }
    const char* scheme_end = strstr(url, "://");
    if (!scheme_end || scheme_end == url) {
        return;
    }

    size_t scheme_len = (size_t)(scheme_end - url);
    if (scheme_len >= 16) {
        return;
    }
    char scheme[16];
    for (size_t i = 0; i < scheme_len; i++) {
        scheme[i] = (char)tolower((unsigned char)url[i]);
    }
    scheme[scheme_len] = '\0';

    const char* host_start = scheme_end + 3;
    const char* path_start = strpbrk(host_start, "/?#");
    size_t      auth_len = path_start ? (size_t)(path_start - host_start) : strlen(host_start);
    if (auth_len == 0) {
        return;
    }

    char auth_lower[512];
    if (auth_len >= sizeof(auth_lower)) {
        return;
    }
    for (size_t i = 0; i < auth_len; i++) {
        auth_lower[i] = (char)tolower((unsigned char)host_start[i]);
    }
    auth_lower[auth_len] = '\0';

    if (strcmp(scheme, "http") == 0 && auth_len > 3 && strcmp(auth_lower + auth_len - 3, ":80") == 0) {
        auth_len -= 3;
        auth_lower[auth_len] = '\0';
    } else if (strcmp(scheme, "https") == 0 && auth_len > 4 &&
               strcmp(auth_lower + auth_len - 4, ":443") == 0) {
        auth_len -= 4;
        auth_lower[auth_len] = '\0';
    }

    if (scheme_len + 3 + auth_len >= out_cap) {
        return;
    }

    memcpy(out, scheme, scheme_len);
    memcpy(out + scheme_len, "://", 3);
    memcpy(out + scheme_len + 3, auth_lower, auth_len + 1);
}

bool
mf_desktop_is_same_origin(const char* base_url, const char* target_uri)
{
    char base_origin[512];
    char target_origin[512];
    mf_desktop_extract_origin(base_url, base_origin, sizeof(base_origin));
    mf_desktop_extract_origin(target_uri, target_origin, sizeof(target_origin));
    return base_origin[0] != '\0' && strcmp(base_origin, target_origin) == 0;
}

int
mf_desktop_config_load(const char* path, mf_desktop_config_t* cfg)
{
    if (!path || !path[0] || !cfg) {
        return -1;
    }

    FILE* fp = fopen(path, "r");
    if (!fp) {
        return -1;
    }

    char line[1024];
    while (fgets(line, sizeof(line), fp) != NULL) {
        char* clean = trim_ascii_inplace(line);
        if (!clean[0] || clean[0] == '#' || clean[0] == ';') {
            continue;
        }
        char* eq = strchr(clean, '=');
        if (!eq) {
            continue;
        }
        *eq = '\0';
        char* key = trim_ascii_inplace(clean);
        char* val = trim_ascii_inplace(eq + 1);
        for (char* p = key; *p; p++) {
            *p = (char)tolower((unsigned char)*p);
        }

        if (strcmp(key, "mode") == 0) {
            if (strcasecmp(val, "remote") == 0) {
                cfg->mode = MF_DESKTOP_MODE_REMOTE;
            } else if (strcasecmp(val, "local") == 0) {
                cfg->mode = MF_DESKTOP_MODE_LOCAL;
            }
        } else if (strcmp(key, "server_url") == 0) {
            if (val[0]) {
                char norm[512];
                if (mf_desktop_normalize_server_url(val, norm, sizeof(norm), NULL, 0) == 0) {
                    snprintf(cfg->server_url, sizeof(cfg->server_url), "%s", norm);
                }
            } else {
                cfg->server_url[0] = '\0';
            }
        } else if (strcmp(key, "port") == 0) {
            char* endp = NULL;
            long  p = strtol(val, &endp, 10);
            if (endp != val && *endp == '\0' && p > 0 && p <= 65535) {
                cfg->preferred_port = (int)p;
            }
        } else if (strcmp(key, "minimize_to_tray") == 0) {
            cfg->minimize_to_tray = parse_bool_val(val);
        } else if (strcmp(key, "devtools") == 0) {
            cfg->devtools = parse_bool_val(val);
        } else if (strcmp(key, "window_width") == 0) {
            char* endp = NULL;
            long  w = strtol(val, &endp, 10);
            if (endp != val && *endp == '\0') {
                cfg->window_width = clamp_int((int)w, 800, 7680);
            }
        } else if (strcmp(key, "window_height") == 0) {
            char* endp = NULL;
            long  h = strtol(val, &endp, 10);
            if (endp != val && *endp == '\0') {
                cfg->window_height = clamp_int((int)h, 600, 4320);
            }
        }
    }

    fclose(fp);
    return 0;
}

int
mf_desktop_config_save(const char* path, const mf_desktop_config_t* cfg)
{
    if (!path || !path[0] || !cfg) {
        return -1;
    }

    char parent_copy[PATH_MAX];
    int  pn = snprintf(parent_copy, sizeof(parent_copy), "%s", path);
    if (pn <= 0 || (size_t)pn >= sizeof(parent_copy)) {
        return -1;
    }
    char* parent = dirname(parent_copy);
    if (parent && parent[0] && mf_desktop_mkdir_p(parent, 0700) != 0) {
        return -1;
    }

    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) {
        return -1;
    }
    (void)fchmod(fd, 0600);

    FILE* fp = fdopen(fd, "w");
    if (!fp) {
        close(fd);
        return -1;
    }

    const char* mode_str = (cfg->mode == MF_DESKTOP_MODE_REMOTE) ? "remote" : "local";
    int         width = clamp_int(cfg->window_width > 0 ? cfg->window_width : 1280, 800, 7680);
    int         height = clamp_int(cfg->window_height > 0 ? cfg->window_height : 840, 600, 4320);
    int         port = (cfg->preferred_port > 0 && cfg->preferred_port <= 65535)
                           ? cfg->preferred_port
                           : 18480;

    fprintf(fp,
            "# Minefolio Linux Desktop configuration\n"
            "mode=%s\n"
            "server_url=%s\n"
            "port=%d\n"
            "minimize_to_tray=%d\n"
            "devtools=%d\n"
            "window_width=%d\n"
            "window_height=%d\n",
            mode_str,
            cfg->server_url,
            port,
            cfg->minimize_to_tray ? 1 : 0,
            cfg->devtools ? 1 : 0,
            width,
            height);

    int err = ferror(fp);
    if (fclose(fp) != 0 || err != 0) {
        return -1;
    }
    return 0;
}

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "desktop_env.h"
#include "embedded_server.h"
#include "interfaces/http/server_bootstrap.h"

#include <arpa/inet.h>
#include <assert.h>
#include <ftw.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

static int
rm_cb(const char* fpath, const struct stat* sb, int typeflag, struct FTW* ftwbuf)
{
    (void)sb;
    (void)typeflag;
    (void)ftwbuf;
    return remove(fpath);
}

static void
rm_rf(const char* path)
{
    if (path && path[0]) {
        (void)nftw(path, rm_cb, 32, FTW_DEPTH | FTW_PHYS);
    }
}

static void
write_text_file(const char* path, const char* content)
{
    FILE* fp = fopen(path, "w");
    assert(fp != NULL);
    assert(fputs(content, fp) >= 0);
    assert(fclose(fp) == 0);
}

static int
http_get(int port, const char* req_path, char* body_out, size_t body_cap)
{
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    assert(fd >= 0);

    struct timeval tv = {.tv_sec = 5, .tv_usec = 0};
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)port);
    assert(connect(fd, (struct sockaddr*)&addr, sizeof(addr)) == 0);

    char req[512];
    int  rn = snprintf(req,
                      sizeof(req),
                      "GET %s HTTP/1.0\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\n\r\n",
                      req_path,
                      port);
    assert(rn > 0 && (size_t)rn < sizeof(req));
    size_t sent = 0;
    while (sent < (size_t)rn) {
        ssize_t w = send(fd, req + sent, (size_t)rn - sent, 0);
        assert(w > 0);
        sent += (size_t)w;
    }

    char   raw[16384];
    size_t total = 0;
    while (total + 1 < sizeof(raw)) {
        ssize_t r = recv(fd, raw + total, sizeof(raw) - 1 - total, 0);
        if (r <= 0) {
            break;
        }
        total += (size_t)r;
    }
    raw[total] = '\0';
    close(fd);

    int status = 0;
    assert(sscanf(raw, "HTTP/%*d.%*d %d", &status) == 1);

    if (body_out && body_cap > 0) {
        const char* hdr_end = strstr(raw, "\r\n\r\n");
        const char* body = hdr_end ? hdr_end + 4 : "";
        snprintf(body_out, body_cap, "%s", body);
    }
    return status;
}

static void
send_all_str(int fd, const char* s)
{
    size_t len = strlen(s);
    size_t sent = 0;
    while (sent < len) {
        ssize_t w = send(fd, s + sent, len - sent, 0);
        assert(w > 0);
        sent += (size_t)w;
    }
}

static void
read_http_response_on_conn(int fd, int* out_status, char* body_out, size_t body_cap)
{
    char   raw[16384];
    size_t total = 0;
    char*  hdr_end = NULL;
    while (!hdr_end && total + 1 < sizeof(raw)) {
        ssize_t r = recv(fd, raw + total, sizeof(raw) - 1 - total, 0);
        assert(r > 0);
        total += (size_t)r;
        raw[total] = '\0';
        hdr_end = strstr(raw, "\r\n\r\n");
    }
    assert(hdr_end != NULL);

    int status = 0;
    assert(sscanf(raw, "HTTP/%*d.%*d %d", &status) == 1);

    size_t content_len = 0;
    for (const char* line = raw; line < hdr_end;) {
        const char* eol = strstr(line, "\r\n");
        if (!eol || eol > hdr_end) {
            break;
        }
        if (strncasecmp(line, "Content-Length:", 15) == 0) {
            content_len = (size_t)strtoull(line + 15, NULL, 10);
        }
        line = eol + 2;
    }

    size_t hdr_bytes = (size_t)(hdr_end + 4 - raw);
    size_t need_total = hdr_bytes + content_len;
    assert(need_total < sizeof(raw));
    while (total < need_total) {
        ssize_t r = recv(fd, raw + total, need_total - total, 0);
        assert(r > 0);
        total += (size_t)r;
    }
    raw[total] = '\0';

    *out_status = status;
    if (body_out && body_cap > 0) {
        snprintf(body_out, body_cap, "%s", raw + hdr_bytes);
    }
}

static void
http_get_keepalive_pair(int port)
{
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    assert(fd >= 0);

    struct timeval tv = {.tv_sec = 5, .tv_usec = 0};
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)port);
    assert(connect(fd, (struct sockaddr*)&addr, sizeof(addr)) == 0);

    char req1[256];
    snprintf(req1,
             sizeof(req1),
             "GET / HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: keep-alive\r\n\r\n",
             port);
    send_all_str(fd, req1);

    int  st1 = 0;
    char body1[8192];
    read_http_response_on_conn(fd, &st1, body1, sizeof(body1));
    assert(st1 == 200);
    assert(strstr(body1, "Minefolio-SPA-OK") != NULL);

    char req2[256];
    snprintf(req2,
             sizeof(req2),
             "GET /dashboard HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\n\r\n",
             port);
    send_all_str(fd, req2);

    int  st2 = 0;
    char body2[8192];
    read_http_response_on_conn(fd, &st2, body2, sizeof(body2));
    assert(st2 == 200);
    assert(strstr(body2, "Minefolio-SPA-OK") != NULL);

    close(fd);
}

static void
test_loopback_ip_predicate(void)
{
    assert(minefolio_is_loopback_ip("127.0.0.1") == true);
    assert(minefolio_is_loopback_ip("::1") == true);
    assert(minefolio_is_loopback_ip("::ffff:127.0.0.1") == true);
    assert(minefolio_is_loopback_ip("::FFFF:127.0.0.1") == true);

    assert(minefolio_is_loopback_ip("192.168.1.10") == false);
    assert(minefolio_is_loopback_ip("0.0.0.0") == false);
    assert(minefolio_is_loopback_ip("10.0.0.1") == false);
    assert(minefolio_is_loopback_ip(NULL) == false);
    assert(minefolio_is_loopback_ip("") == false);
}

static void
test_port_picker(void)
{
    int listener = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    assert(listener >= 0);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(0);
    assert(bind(listener, (struct sockaddr*)&addr, sizeof(addr)) == 0);
    assert(listen(listener, 4) == 0);

    socklen_t len = sizeof(addr);
    assert(getsockname(listener, (struct sockaddr*)&addr, &len) == 0);
    int busy_port = ntohs(addr.sin_port);

    int picked = mf_desktop_pick_port(busy_port);
    assert(picked > 0);
    assert(picked != busy_port);

    close(listener);

    int free_picked = mf_desktop_pick_port(busy_port);
    assert(free_picked == busy_port);
}

static void
test_mkdir_and_jwt_secret(const char* tmp_root)
{
    char nested[PATH_MAX];
    snprintf(nested, sizeof(nested), "%s/a/b/c", tmp_root);
    assert(mf_desktop_mkdir_p(nested, 0700) == 0);

    struct stat st;
    assert(stat(nested, &st) == 0 && S_ISDIR(st.st_mode));

    char secret_path[PATH_MAX];
    snprintf(secret_path, sizeof(secret_path), "%s/cfg/jwt.secret", tmp_root);

    char secret1[128] = {0};
    assert(mf_desktop_ensure_jwt_secret(secret_path, secret1, sizeof(secret1)) == 0);
    assert(strlen(secret1) == 64);

    assert(stat(secret_path, &st) == 0);
    assert((st.st_mode & 0777) == 0600);

    char secret2[128] = {0};
    assert(mf_desktop_ensure_jwt_secret(secret_path, secret2, sizeof(secret2)) == 0);
    assert(strcmp(secret1, secret2) == 0);
}

int
main(void)
{
    char orig_cwd[PATH_MAX] = {0};
    assert(getcwd(orig_cwd, sizeof(orig_cwd)) != NULL);

    char tmp_tmpl[] = "/tmp/mf_desktop_test_XXXXXX";
    char* tmp_root = mkdtemp(tmp_tmpl);
    assert(tmp_root != NULL);

    test_loopback_ip_predicate();
    test_port_picker();
    test_mkdir_and_jwt_secret(tmp_root);

    /* Create temporary frontend dist + XDG directories */
    char dist_dir[PATH_MAX];
    char assets_dir[PATH_MAX];
    char data_dir[PATH_MAX];
    char cfg_home[PATH_MAX];
    char cache_home[PATH_MAX];
    snprintf(dist_dir, sizeof(dist_dir), "%s/dist", tmp_root);
    snprintf(assets_dir, sizeof(assets_dir), "%.4000s/assets", dist_dir);
    snprintf(data_dir, sizeof(data_dir), "%s/xdg_data", tmp_root);
    snprintf(cfg_home, sizeof(cfg_home), "%s/xdg_cfg", tmp_root);
    snprintf(cache_home, sizeof(cache_home), "%s/xdg_cache", tmp_root);
    assert(mf_desktop_mkdir_p(assets_dir, 0755) == 0);

    char index_file[PATH_MAX];
    snprintf(index_file, sizeof(index_file), "%.4000s/index.html", dist_dir);
    write_text_file(index_file, "<!doctype html><html><body>Minefolio-SPA-OK</body></html>");

    setenv("XDG_CONFIG_HOME", cfg_home, 1);
    setenv("XDG_CACHE_HOME", cache_home, 1);
    unsetenv("MINEFOLIO_DB_DRIVER");
    unsetenv("MINEFOLIO_DB_DSN");
    unsetenv("MINEFOLIO_JWT_SECRET");
    unsetenv("MINEFOLIO_CORS_ORIGIN");

    mf_desktop_paths_t paths;
    char               err_buf[512] = {0};
    assert(mf_desktop_resolve_paths(
               NULL, data_dir, dist_dir, &paths, err_buf, sizeof(err_buf)) == 0);
    assert(strcmp(paths.data_dir, data_dir) == 0);
    assert(strstr(paths.static_dir, "/dist") != NULL);
    assert(paths.sql_dir[0] != '\0');

    int port = mf_desktop_pick_port(19480);
    assert(port > 0);
    assert(mf_desktop_prepare_runtime(&paths, port, err_buf, sizeof(err_buf)) == 0);

    assert(strcmp(getenv("MINEFOLIO_DB_DRIVER"), "sqlite") == 0);
    assert(strcmp(getenv("MINEFOLIO_DB_DSN"), paths.db_path) == 0);
    assert(strlen(getenv("MINEFOLIO_JWT_SECRET")) == 64);

    char sql_link[PATH_MAX];
    snprintf(sql_link, sizeof(sql_link), "%.4000s/sql", paths.data_dir);
    struct stat lst;
    assert(lstat(sql_link, &lst) == 0 && S_ISLNK(lst.st_mode));

    minefolio_server_options_t srv_opts = {
        .port = port,
        .workers = 1,
        .static_dir = paths.static_dir,
        .loopback_only = true,
        .enable_spa_fallback = true,
    };
    mf_embedded_server_t* es = NULL;
    assert(mf_embedded_server_start(&srv_opts, &es, err_buf, sizeof(err_buf)) == 0);
    assert(es != NULL);

    char body[8192];
    assert(http_get(port, "/healthz", body, sizeof(body)) == 200);

    assert(http_get(port, "/dashboard", body, sizeof(body)) == 200);
    assert(strstr(body, "Minefolio-SPA-OK") != NULL);

    assert(http_get(port, "/assets/missing.js", body, sizeof(body)) == 404);
    assert(strstr(body, "Minefolio-SPA-OK") == NULL);

    assert(http_get(port, "/api/does-not-exist", body, sizeof(body)) == 404);
    assert(strstr(body, "Minefolio-SPA-OK") == NULL);

    assert(http_get(port, "/api/auth/public-key", body, sizeof(body)) == 200);
    assert(strstr(body, "\"code\"") != NULL);

    http_get_keepalive_pair(port);

    mf_embedded_server_stop(es);

    assert(chdir(orig_cwd) == 0);
    rm_rf(tmp_root);
    printf("All desktop_env + embedded_server tests passed.\n");
    return 0;
}

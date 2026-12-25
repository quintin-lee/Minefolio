#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "desktop_env.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <netinet/in.h>
#include <openssl/rand.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

static void
set_err(char* err_buf, size_t err_cap, const char* fmt, ...)
{
    if (!err_buf || err_cap == 0 || !fmt) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err_buf, err_cap, fmt, ap);
    va_end(ap);
}

static bool
is_dir(const char* path)
{
    struct stat st;
    return path && path[0] && stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool
is_readable_file(const char* path)
{
    struct stat st;
    return path && path[0] && stat(path, &st) == 0 && S_ISREG(st.st_mode) &&
           access(path, R_OK) == 0;
}

static bool
join_path(char* out, size_t out_cap, const char* a, const char* b)
{
    if (!out || out_cap == 0 || !a || !b) {
        return false;
    }
    size_t alen = strlen(a);
    while (alen > 1 && a[alen - 1] == '/') {
        alen--;
    }
    while (*b == '/') {
        b++;
    }
    int n = snprintf(out, out_cap, "%.*s/%s", (int)alen, a, b);
    return n > 0 && (size_t)n < out_cap;
}

int
mf_desktop_mkdir_p(const char* path, mode_t mode)
{
    if (!path || !path[0]) {
        errno = EINVAL;
        return -1;
    }
    char tmp[PATH_MAX];
    int  n = snprintf(tmp, sizeof(tmp), "%s", path);
    if (n <= 0 || (size_t)n >= sizeof(tmp)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    size_t len = (size_t)n;
    while (len > 1 && tmp[len - 1] == '/') {
        tmp[--len] = '\0';
    }
    for (char* p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, mode) != 0 && errno != EEXIST) {
                return -1;
            }
            if (!is_dir(tmp)) {
                errno = ENOTDIR;
                return -1;
            }
            *p = '/';
        }
    }
    if (mkdir(tmp, mode) != 0 && errno != EEXIST) {
        return -1;
    }
    if (!is_dir(tmp)) {
        errno = ENOTDIR;
        return -1;
    }
    return 0;
}

static int
fill_random_bytes(unsigned char* buf, size_t len)
{
    if (RAND_bytes(buf, (int)len) == 1) {
        return 0;
    }
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return -1;
    }
    size_t done = 0;
    while (done < len) {
        ssize_t r = read(fd, buf + done, len - done);
        if (r < 0) {
            if (errno == EINTR) {
                continue;
            }
            close(fd);
            return -1;
        }
        if (r == 0) {
            close(fd);
            return -1;
        }
        done += (size_t)r;
    }
    close(fd);
    return 0;
}

int
mf_desktop_ensure_jwt_secret(const char* secret_file, char* out_buf, size_t out_cap)
{
    if (!secret_file || !secret_file[0] || !out_buf || out_cap < 65) {
        errno = EINVAL;
        return -1;
    }

    FILE* fp = fopen(secret_file, "r");
    if (fp) {
        char buf[512] = {0};
        if (fgets(buf, sizeof(buf), fp) != NULL) {
            size_t len = strlen(buf);
            while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r' ||
                               buf[len - 1] == ' ' || buf[len - 1] == '\t')) {
                buf[--len] = '\0';
            }
            if (len >= 32 && len < out_cap) {
                memcpy(out_buf, buf, len + 1);
                fclose(fp);
                return 0;
            }
        }
        fclose(fp);
    }

    char parent_copy[PATH_MAX];
    snprintf(parent_copy, sizeof(parent_copy), "%s", secret_file);
    char* parent = dirname(parent_copy);
    if (mf_desktop_mkdir_p(parent, 0700) != 0) {
        return -1;
    }

    unsigned char raw[32];
    if (fill_random_bytes(raw, sizeof(raw)) != 0) {
        return -1;
    }

    static const char hex[] = "0123456789abcdef";
    char              secret_hex[66];
    for (size_t i = 0; i < sizeof(raw); i++) {
        secret_hex[i * 2] = hex[(raw[i] >> 4) & 0x0f];
        secret_hex[i * 2 + 1] = hex[raw[i] & 0x0f];
    }
    secret_hex[64] = '\n';
    secret_hex[65] = '\0';

    int fd = open(secret_file, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) {
        return -1;
    }
    (void)fchmod(fd, 0600);

    size_t written = 0;
    while (written < 65) {
        ssize_t w = write(fd, secret_hex + written, 65 - written);
        if (w < 0) {
            if (errno == EINTR) {
                continue;
            }
            close(fd);
            return -1;
        }
        written += (size_t)w;
    }
    close(fd);

    memcpy(out_buf, secret_hex, 64);
    out_buf[64] = '\0';
    return 0;
}

static int
try_bind_loopback(int port)
{
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return -1;
    }
    int reuse = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)port);

    if (bind(fd, (struct sockaddr*)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }

    int assigned = port;
    if (port == 0) {
        socklen_t len = sizeof(addr);
        if (getsockname(fd, (struct sockaddr*)&addr, &len) == 0) {
            assigned = ntohs(addr.sin_port);
        } else {
            assigned = -1;
        }
    }
    close(fd);
    return assigned;
}

int
mf_desktop_pick_port(int preferred_port)
{
    if (preferred_port > 0 && preferred_port <= 65535) {
        int picked = try_bind_loopback(preferred_port);
        if (picked > 0) {
            return picked;
        }
        for (int offset = 1; offset <= 19; offset++) {
            int candidate = preferred_port + offset;
            if (candidate > 65535) {
                break;
            }
            picked = try_bind_loopback(candidate);
            if (picked > 0) {
                return picked;
            }
        }
    }
    return try_bind_loopback(0);
}

static bool
validate_static_dir(const char* candidate, char* out, size_t out_cap)
{
    if (!candidate || !candidate[0]) {
        return false;
    }
    char resolved[PATH_MAX];
    if (!realpath(candidate, resolved)) {
        return false;
    }
    char index_path[PATH_MAX];
    if (!join_path(index_path, sizeof(index_path), resolved, "index.html")) {
        return false;
    }
    if (!is_readable_file(index_path)) {
        return false;
    }
    snprintf(out, out_cap, "%s", resolved);
    return true;
}

static bool
validate_sql_dir(const char* candidate, char* out, size_t out_cap)
{
    if (!candidate || !candidate[0]) {
        return false;
    }
    char resolved[PATH_MAX];
    if (!realpath(candidate, resolved)) {
        return false;
    }
    char sqlite_mig[PATH_MAX];
    if (!join_path(sqlite_mig, sizeof(sqlite_mig), resolved, "migrations/sqlite")) {
        return false;
    }
    if (!is_dir(sqlite_mig)) {
        return false;
    }
    snprintf(out, out_cap, "%s", resolved);
    return true;
}

static void
resolve_exe_dir(const char* exe_path, char* out, size_t out_cap)
{
    char raw[PATH_MAX] = {0};
    if (exe_path && exe_path[0]) {
        snprintf(raw, sizeof(raw), "%s", exe_path);
    } else {
        ssize_t n = readlink("/proc/self/exe", raw, sizeof(raw) - 1);
        if (n > 0) {
            raw[n] = '\0';
        } else {
            snprintf(raw, sizeof(raw), "./minefolio-desktop");
        }
    }
    char real_exe[PATH_MAX];
    if (realpath(raw, real_exe) != NULL) {
        snprintf(raw, sizeof(raw), "%s", real_exe);
    }
    char* dir = dirname(raw);
    snprintf(out, out_cap, "%s", dir ? dir : ".");
}

static void
resolve_xdg_app_dir(const char* env_name,
                    const char* home_fallback_rel,
                    char*       out,
                    size_t      out_cap)
{
    const char* xdg = getenv(env_name);
    if (xdg && xdg[0]) {
        if (join_path(out, out_cap, xdg, "minefolio")) {
            return;
        }
    }
    const char* home = getenv("HOME");
    if (home && home[0]) {
        char base[PATH_MAX];
        if (join_path(base, sizeof(base), home, home_fallback_rel) &&
            join_path(out, out_cap, base, "minefolio")) {
            return;
        }
    }
    snprintf(out, out_cap, "/tmp/minefolio-%lu", (unsigned long)geteuid());
    (void)mf_desktop_mkdir_p(out, 0700);
}

static void
resolve_icon_from_candidates(const char* exe_dir, const char* static_dir, mf_desktop_paths_t* out)
{
    if (!out || out->icon_path[0]) {
        return;
    }

    char        ic1[PATH_MAX], ic2[PATH_MAX], ic3[PATH_MAX], ic4[PATH_MAX], ic5[PATH_MAX];
    const char* icon_candidates[7];
    int         ic = 0;
    if (exe_dir && exe_dir[0]) {
        if (join_path(ic1, sizeof(ic1), exe_dir, "../share/icons/hicolor/256x256/apps/minefolio.png")) {
            icon_candidates[ic++] = ic1;
        }
        if (join_path(ic2, sizeof(ic2), exe_dir, "../share/icons/hicolor/192x192/apps/minefolio.png")) {
            icon_candidates[ic++] = ic2;
        }
        if (join_path(ic3, sizeof(ic3), exe_dir, "../share/minefolio/minefolio.png")) {
            icon_candidates[ic++] = ic3;
        }
    }
    if (static_dir && static_dir[0] &&
        join_path(ic4, sizeof(ic4), static_dir, "android-chrome-192x192.png")) {
        icon_candidates[ic++] = ic4;
    }
    if (exe_dir && exe_dir[0] &&
        join_path(ic5, sizeof(ic5), exe_dir, "../../frontend/public/android-chrome-192x192.png")) {
        icon_candidates[ic++] = ic5;
    }
    icon_candidates[ic++] = "./frontend/public/android-chrome-192x192.png";

    for (int i = 0; i < ic; i++) {
        if (is_readable_file(icon_candidates[i])) {
            char resolved_icon[PATH_MAX];
            if (realpath(icon_candidates[i], resolved_icon)) {
                snprintf(out->icon_path, sizeof(out->icon_path), "%s", resolved_icon);
            } else {
                snprintf(out->icon_path, sizeof(out->icon_path), "%s", icon_candidates[i]);
            }
            break;
        }
    }
}

int
mf_desktop_resolve_user_dirs(const char*         exe_path,
                             const char*         override_data_dir,
                             mf_desktop_paths_t* out,
                             char*               err_buf,
                             size_t              err_cap)
{
    if (!out) {
        set_err(err_buf, err_cap, "Output paths struct is NULL");
        return -1;
    }
    memset(out, 0, sizeof(*out));

    if (override_data_dir && override_data_dir[0]) {
        snprintf(out->data_dir, sizeof(out->data_dir), "%s", override_data_dir);
    } else {
        const char* env_data = getenv("MINEFOLIO_DATA_DIR");
        if (env_data && env_data[0]) {
            snprintf(out->data_dir, sizeof(out->data_dir), "%s", env_data);
        } else {
            resolve_xdg_app_dir("XDG_DATA_HOME", ".local/share", out->data_dir, sizeof(out->data_dir));
        }
    }

    resolve_xdg_app_dir(
        "XDG_CONFIG_HOME", ".config", out->config_dir, sizeof(out->config_dir));
    resolve_xdg_app_dir("XDG_CACHE_HOME", ".cache", out->cache_dir, sizeof(out->cache_dir));

    if (!join_path(out->db_path, sizeof(out->db_path), out->data_dir, "minefolio.db") ||
        !join_path(out->secret_path, sizeof(out->secret_path), out->config_dir, "jwt.secret")) {
        set_err(err_buf, err_cap, "Desktop data/config path exceeds PATH_MAX");
        return -1;
    }

    char exe_dir[PATH_MAX];
    resolve_exe_dir(exe_path, exe_dir, sizeof(exe_dir));
    resolve_icon_from_candidates(exe_dir, NULL, out);

    return 0;
}

int
mf_desktop_resolve_paths(const char*         exe_path,
                         const char*         override_data_dir,
                         const char*         override_static_dir,
                         mf_desktop_paths_t* out,
                         char*               err_buf,
                         size_t              err_cap)
{
    if (mf_desktop_resolve_user_dirs(exe_path, override_data_dir, out, err_buf, err_cap) != 0) {
        return -1;
    }

    char exe_dir[PATH_MAX];
    resolve_exe_dir(exe_path, exe_dir, sizeof(exe_dir));

    /* Resolve frontend dist directory */
    char        cand1[PATH_MAX], cand2[PATH_MAX], cand3[PATH_MAX];
    const char* static_candidates[8];
    int         sc = 0;
    if (override_static_dir && override_static_dir[0]) {
        static_candidates[sc++] = override_static_dir;
    }
    const char* env_static = getenv("MINEFOLIO_STATIC_DIR");
    if (env_static && env_static[0]) {
        static_candidates[sc++] = env_static;
    }
    if (join_path(cand1, sizeof(cand1), exe_dir, "../share/minefolio/dist")) {
        static_candidates[sc++] = cand1;
    }
    if (join_path(cand2, sizeof(cand2), exe_dir, "dist")) {
        static_candidates[sc++] = cand2;
    }
    if (join_path(cand3, sizeof(cand3), exe_dir, "../../frontend/dist")) {
        static_candidates[sc++] = cand3;
    }
    static_candidates[sc++] = "./frontend/dist";
    static_candidates[sc++] = "../frontend/dist";

    bool found_static = false;
    for (int i = 0; i < sc; i++) {
        if (validate_static_dir(static_candidates[i], out->static_dir, sizeof(out->static_dir))) {
            found_static = true;
            break;
        }
    }
    if (!found_static) {
        set_err(err_buf,
                err_cap,
                "Frontend bundle (index.html) not found. Build frontend with 'npm --prefix "
                "frontend run build' or pass --static-dir <path>.");
        return -1;
    }

    /* Resolve SQL migrations directory */
    char        sc1[PATH_MAX], sc2[PATH_MAX], sc3[PATH_MAX], sc4[PATH_MAX];
    const char* sql_candidates[8];
    int         qc = 0;
    const char* env_sql = getenv("MINEFOLIO_SQL_DIR");
    if (env_sql && env_sql[0]) {
        sql_candidates[qc++] = env_sql;
    }
    if (join_path(sc1, sizeof(sc1), exe_dir, "../share/minefolio/sql")) {
        sql_candidates[qc++] = sc1;
    }
    if (join_path(sc2, sizeof(sc2), exe_dir, "sql")) {
        sql_candidates[qc++] = sc2;
    }
    if (join_path(sc3, sizeof(sc3), exe_dir, "../sql")) {
        sql_candidates[qc++] = sc3;
    }
    if (join_path(sc4, sizeof(sc4), exe_dir, "../../backend/sql")) {
        sql_candidates[qc++] = sc4;
    }
    sql_candidates[qc++] = "./sql";
    sql_candidates[qc++] = "./backend/sql";

    bool found_sql = false;
    for (int i = 0; i < qc; i++) {
        if (validate_sql_dir(sql_candidates[i], out->sql_dir, sizeof(out->sql_dir))) {
            found_sql = true;
            break;
        }
    }
    if (!found_sql) {
        set_err(err_buf, err_cap, "SQL migrations directory (migrations/sqlite) not found");
        return -1;
    }

    /* Refine optional window/tray PNG icon with static_dir if not yet found */
    resolve_icon_from_candidates(exe_dir, out->static_dir, out);

    return 0;
}

int
mf_desktop_prepare_runtime(const mf_desktop_paths_t* paths, int port, char* err_buf, size_t err_cap)
{
    if (!paths || port <= 0) {
        set_err(err_buf, err_cap, "Invalid runtime preparation arguments");
        return -1;
    }

    if (mf_desktop_mkdir_p(paths->data_dir, 0700) != 0 ||
        mf_desktop_mkdir_p(paths->config_dir, 0700) != 0 ||
        mf_desktop_mkdir_p(paths->cache_dir, 0700) != 0) {
        set_err(err_buf, err_cap, "Failed to create XDG directories: %s", strerror(errno));
        return -1;
    }

    if (setenv("MINEFOLIO_DB_DRIVER", "sqlite", 0) != 0 ||
        setenv("MINEFOLIO_DB_DSN", paths->db_path, 0) != 0) {
        set_err(err_buf, err_cap, "Failed to configure database environment");
        return -1;
    }

    const char* existing_jwt = getenv("MINEFOLIO_JWT_SECRET");
    if (!existing_jwt || !existing_jwt[0]) {
        char secret_buf[128] = {0};
        if (mf_desktop_ensure_jwt_secret(paths->secret_path, secret_buf, sizeof(secret_buf)) != 0) {
            set_err(err_buf,
                    err_cap,
                    "Failed to initialize JWT secret at %s: %s",
                    paths->secret_path,
                    strerror(errno));
            return -1;
        }
        if (setenv("MINEFOLIO_JWT_SECRET", secret_buf, 1) != 0) {
            set_err(err_buf, err_cap, "Failed to export MINEFOLIO_JWT_SECRET");
            return -1;
        }
    }

    char origin[128];
    snprintf(origin, sizeof(origin), "http://127.0.0.1:%d", port);
    (void)setenv("MINEFOLIO_CORS_ORIGIN", origin, 1);

    char sql_link[PATH_MAX];
    if (!join_path(sql_link, sizeof(sql_link), paths->data_dir, "sql")) {
        set_err(err_buf, err_cap, "SQL symlink path exceeds PATH_MAX");
        return -1;
    }

    struct stat lst;
    if (lstat(sql_link, &lst) == 0) {
        if (S_ISLNK(lst.st_mode)) {
            if (unlink(sql_link) != 0 || symlink(paths->sql_dir, sql_link) != 0) {
                set_err(err_buf,
                        err_cap,
                        "Failed to update SQL symlink %s -> %s: %s",
                        sql_link,
                        paths->sql_dir,
                        strerror(errno));
                return -1;
            }
        }
    } else if (errno == ENOENT) {
        if (symlink(paths->sql_dir, sql_link) != 0) {
            set_err(err_buf,
                    err_cap,
                    "Failed to create SQL symlink %s -> %s: %s",
                    sql_link,
                    paths->sql_dir,
                    strerror(errno));
            return -1;
        }
    } else {
        set_err(err_buf, err_cap, "Failed to stat %s: %s", sql_link, strerror(errno));
        return -1;
    }

    if (chdir(paths->data_dir) != 0) {
        set_err(err_buf,
                err_cap,
                "Failed to chdir to data directory %s: %s",
                paths->data_dir,
                strerror(errno));
        return -1;
    }

    return 0;
}

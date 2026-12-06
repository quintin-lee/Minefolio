#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "desktop_config.h"
#include "desktop_env.h"
#include "setup_page.h"

#include <assert.h>
#include <ftw.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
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
test_url_normalization(void)
{
    char norm[512];
    char err[256];

    assert(mf_desktop_normalize_server_url(
               "  HTTP://127.0.0.1:8080///  ", norm, sizeof(norm), err, sizeof(err)) == 0);
    assert(strcmp(norm, "http://127.0.0.1:8080") == 0);

    assert(mf_desktop_normalize_server_url(
               "HTTPS://finance.example.com/app/", norm, sizeof(norm), err, sizeof(err)) == 0);
    assert(strcmp(norm, "https://finance.example.com/app") == 0);

    assert(mf_desktop_normalize_server_url("", norm, sizeof(norm), err, sizeof(err)) != 0);
    assert(mf_desktop_normalize_server_url("   ", norm, sizeof(norm), err, sizeof(err)) != 0);
    assert(mf_desktop_normalize_server_url(
               "127.0.0.1:8080", norm, sizeof(norm), err, sizeof(err)) != 0);
    assert(mf_desktop_normalize_server_url(
               "ftp://127.0.0.1:8080", norm, sizeof(norm), err, sizeof(err)) != 0);
    assert(mf_desktop_normalize_server_url(
               "http://my server:8080", norm, sizeof(norm), err, sizeof(err)) != 0);
    assert(mf_desktop_normalize_server_url(
               "http://user@127.0.0.1:8080", norm, sizeof(norm), err, sizeof(err)) != 0);
    assert(mf_desktop_normalize_server_url("http://", norm, sizeof(norm), err, sizeof(err)) != 0);
}

static void
test_origin_matching(void)
{
    char origin[512];
    mf_desktop_extract_origin("HTTPS://Example.COM:8443/dashboard?tab=1", origin, sizeof(origin));
    assert(strcmp(origin, "https://example.com:8443") == 0);

    assert(mf_desktop_is_same_origin(
               "https://Example.com:8443", "HTTPS://example.com:8443/assets") == true);
    assert(mf_desktop_is_same_origin(
               "http://127.0.0.1:8080", "http://127.0.0.1:9090/") == false);
    assert(mf_desktop_is_same_origin(
               "http://127.0.0.1:8080", "https://external.example.org") == false);
}

static void
test_config_roundtrip(const char* tmp_root)
{
    mf_desktop_config_t cfg;
    mf_desktop_config_init_defaults(&cfg);
    assert(cfg.mode == MF_DESKTOP_MODE_LOCAL);
    assert(cfg.preferred_port == 18480);
    assert(cfg.window_width == 1280);
    assert(cfg.window_height == 840);
    assert(cfg.minimize_to_tray == false);
    assert(cfg.devtools == false);

    cfg.mode = MF_DESKTOP_MODE_REMOTE;
    snprintf(cfg.server_url, sizeof(cfg.server_url), "https://nas.local:8443");
    cfg.preferred_port = 19480;
    cfg.minimize_to_tray = true;
    cfg.devtools = true;
    cfg.window_width = 99999; /* clamped on save/load */
    cfg.window_height = 200;  /* clamped on save/load */

    char ini_path[PATH_MAX];
    snprintf(ini_path, sizeof(ini_path), "%s/sub/desktop.ini", tmp_root);
    assert(mf_desktop_config_save(ini_path, &cfg) == 0);

    struct stat st;
    assert(stat(ini_path, &st) == 0);
    assert((st.st_mode & 0777) == 0600);

    mf_desktop_config_t loaded;
    mf_desktop_config_init_defaults(&loaded);
    assert(mf_desktop_config_load(ini_path, &loaded) == 0);
    assert(loaded.mode == MF_DESKTOP_MODE_REMOTE);
    assert(strcmp(loaded.server_url, "https://nas.local:8443") == 0);
    assert(loaded.preferred_port == 19480);
    assert(loaded.minimize_to_tray == true);
    assert(loaded.devtools == true);
    assert(loaded.window_width == 7680);
    assert(loaded.window_height == 600);
}

static void
test_user_dirs_without_local_assets(const char* tmp_root)
{
    char data_dir[PATH_MAX];
    char cfg_home[PATH_MAX];
    char cache_home[PATH_MAX];
    snprintf(data_dir, sizeof(data_dir), "%s/remote_only_data", tmp_root);
    snprintf(cfg_home, sizeof(cfg_home), "%s/remote_cfg_home", tmp_root);
    snprintf(cache_home, sizeof(cache_home), "%s/remote_cache_home", tmp_root);

    setenv("XDG_CONFIG_HOME", cfg_home, 1);
    setenv("XDG_CACHE_HOME", cache_home, 1);

    mf_desktop_paths_t paths;
    char               err_buf[512] = {0};
    assert(mf_desktop_resolve_user_dirs(
               "/nonexistent/minefolio-desktop", data_dir, &paths, err_buf, sizeof(err_buf)) == 0);
    assert(strcmp(paths.data_dir, data_dir) == 0);
    assert(strstr(paths.config_dir, cfg_home) == paths.config_dir);
    assert(strstr(paths.cache_dir, cache_home) == paths.cache_dir);
    assert(paths.static_dir[0] == '\0');
    assert(paths.sql_dir[0] == '\0');
}

static void
test_setup_and_offline_html(void)
{
    char* esc = mf_desktop_html_escape("<script>'\"&");
    assert(esc != NULL);
    assert(strcmp(esc, "&lt;script&gt;&#39;&quot;&amp;") == 0);
    free(esc);

    char* setup_html = mf_desktop_render_setup_html(
        MF_DESKTOP_MODE_REMOTE, "http://127.0.0.1:8080?x=\"<bad>\"", "Check <notice>");
    assert(setup_html != NULL);
    assert(strstr(setup_html, "window.webkit.messageHandlers.minefolioDesktop.postMessage") != NULL);
    assert(strstr(setup_html, "useLocal()") != NULL);
    assert(strstr(setup_html, "save_remote:") != NULL);
    assert(strstr(setup_html, "<bad>") == NULL);
    assert(strstr(setup_html, "&lt;bad&gt;") != NULL);
    assert(strstr(setup_html, "Check &lt;notice&gt;") != NULL);
    free(setup_html);

    char* offline_html = mf_desktop_render_offline_html(
        "https://finance.local:8443", "Connection <refused>", MF_DESKTOP_MODE_REMOTE);
    assert(offline_html != NULL);
    assert(strstr(offline_html, "https://finance.local:8443") != NULL);
    assert(strstr(offline_html, "Connection &lt;refused&gt;") != NULL);
    assert(strstr(offline_html, "open_setup") != NULL);
    assert(strstr(offline_html, "retry") != NULL);
    free(offline_html);
}

int
main(void)
{
    char tmp_tmpl[] = "/tmp/mf_desktop_cfg_XXXXXX";
    char* tmp_root = mkdtemp(tmp_tmpl);
    assert(tmp_root != NULL);

    test_url_normalization();
    test_origin_matching();
    test_config_roundtrip(tmp_root);
    test_user_dirs_without_local_assets(tmp_root);
    test_setup_and_offline_html();

    rm_rf(tmp_root);
    printf("All desktop_config + setup_page tests passed.\n");
    return 0;
}

#include "window.h"
#include "desktop_config.h"
#include "setup_page.h"

#include <gdk/gdkkeysyms.h>
#include <glib-unix.h>
#include <gtk/gtk.h>
#include <openssl/rand.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <webkit2/webkit2.h>

#ifdef MINEFOLIO_HAVE_APPINDICATOR
#include <libayatana-appindicator/app-indicator.h>
#endif

typedef struct {
    mf_desktop_window_config_t* cfg;
    mf_desktop_startup_fn       on_startup;
    mf_desktop_switch_mode_fn   on_switch_mode;
    mf_desktop_shutdown_fn      on_shutdown;
    void*                       user_data;

    GtkApplication* app;
    GtkWidget*      window;
    WebKitWebView*  webview;
    char            origin[512];
    char            ipc_nonce[33];
    bool            showing_internal_page;
    bool            startup_done;
    bool            startup_failed;
    bool            quitting;
    int             exit_code;
    guint           sigterm_id;
    guint           sigint_id;

#ifdef MINEFOLIO_HAVE_APPINDICATOR
    AppIndicator* indicator;
    GtkWidget*    tray_menu;
#endif
} mf_gtk_state_t;

static bool
env_flag_enabled(const char* name)
{
    const char* v = getenv(name);
    if (!v || !v[0]) {
        return false;
    }
    return strcmp(v, "1") == 0 || strcasecmp(v, "true") == 0 || strcasecmp(v, "yes") == 0;
}

static void
write_smoke_marker(const char* status, const char* detail)
{
    const char* path = getenv("MINEFOLIO_DESKTOP_SMOKE_MARKER_FILE");
    if (!path || !path[0] || !status || !status[0]) {
        return;
    }
    char tmp_path[PATH_MAX];
    int  n = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);
    const char* target = (n > 0 && (size_t)n < sizeof(tmp_path)) ? tmp_path : path;
    FILE*       fp = fopen(target, "w");
    if (!fp) {
        return;
    }
    fprintf(fp, "%s %s\n", status, (detail && detail[0]) ? detail : "");
    fflush(fp);
    fclose(fp);
    if (target == tmp_path) {
        if (rename(tmp_path, path) != 0) {
            remove(tmp_path);
        }
    }
}

static void
update_origin_from_cfg(mf_gtk_state_t* st)
{
    if (!st || !st->cfg) {
        return;
    }
    mf_desktop_extract_origin(st->cfg->url, st->origin, sizeof(st->origin));
}

static void
refresh_ipc_nonce(mf_gtk_state_t* st)
{
    unsigned char raw[16] = {0};
    if (RAND_bytes(raw, sizeof(raw)) != 1) {
        st->ipc_nonce[0] = '\0';
        return;
    }
    static const char kHex[] = "0123456789abcdef";
    for (size_t i = 0; i < sizeof(raw); i++) {
        st->ipc_nonce[i * 2] = kHex[(raw[i] >> 4) & 0x0f];
        st->ipc_nonce[i * 2 + 1] = kHex[raw[i] & 0x0f];
    }
    st->ipc_nonce[32] = '\0';
}

static void
load_setup_page(mf_gtk_state_t* st, const char* notice)
{
    if (!st || !st->webview) {
        return;
    }
    refresh_ipc_nonce(st);
    const char* current_url = st->cfg->saved_remote_url[0]
                                  ? st->cfg->saved_remote_url
                                  : ((st->cfg->mode == MF_DESKTOP_MODE_REMOTE) ? st->cfg->url : "");
    char* html = mf_desktop_render_setup_html_with_nonce(
        (mf_desktop_mode_t)st->cfg->mode, current_url, notice, st->ipc_nonce);
    if (!html) {
        return;
    }
    st->showing_internal_page = true;
    webkit_web_view_load_html(st->webview, html, "about:blank");
    free(html);
}

static bool
is_local_origin_uri(const mf_gtk_state_t* st, const char* uri)
{
    if (!uri || !uri[0]) {
        return false;
    }
    if (!st->origin[0]) {
        return false;
    }
    return mf_desktop_is_same_origin(st->origin, uri);
}

static void
open_external_uri(mf_gtk_state_t* st, const char* uri)
{
    if (!uri || !uri[0]) {
        return;
    }
    GError* err = NULL;
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    if (!gtk_show_uri_on_window(
            st && st->window ? GTK_WINDOW(st->window) : NULL, uri, GDK_CURRENT_TIME, &err)) {
        if (err) {
            g_warning("Failed to open external URI '%s': %s", uri, err->message);
            g_error_free(err);
        }
    }
#pragma GCC diagnostic pop
}

static gboolean
download_decide_dest_cb(WebKitDownload* download,
                        const gchar*    suggested_filename,
                        gpointer        user_data)
{
    mf_gtk_state_t* st = (mf_gtk_state_t*)user_data;
    GtkWidget*      dialog = gtk_file_chooser_dialog_new("Save File",
                                                    st && st->window ? GTK_WINDOW(st->window) : NULL,
                                                    GTK_FILE_CHOOSER_ACTION_SAVE,
                                                    "_Cancel",
                                                    GTK_RESPONSE_CANCEL,
                                                    "_Save",
                                                    GTK_RESPONSE_ACCEPT,
                                                    NULL);

    gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(dialog), TRUE);
    const gchar* downloads_dir = g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD);
    if (downloads_dir && downloads_dir[0]) {
        gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(dialog), downloads_dir);
    }
    gtk_file_chooser_set_current_name(
        GTK_FILE_CHOOSER(dialog),
        (suggested_filename && suggested_filename[0]) ? suggested_filename : "minefolio-export");

    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
        gchar* filename = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
        if (filename) {
            gchar* uri = g_filename_to_uri(filename, NULL, NULL);
            if (uri) {
                webkit_download_set_destination(download, uri);
                g_free(uri);
            } else {
                webkit_download_cancel(download);
            }
            g_free(filename);
        } else {
            webkit_download_cancel(download);
        }
    } else {
        webkit_download_cancel(download);
    }

    gtk_widget_destroy(dialog);
    return TRUE;
}

static void
download_started_cb(WebKitWebContext* context, WebKitDownload* download, gpointer user_data)
{
    (void)context;
    g_signal_connect(
        download, "decide-destination", G_CALLBACK(download_decide_dest_cb), user_data);
}

static gboolean
decide_policy_cb(WebKitWebView*           webview,
                 WebKitPolicyDecision*    decision,
                 WebKitPolicyDecisionType decision_type,
                 gpointer                 user_data)
{
    mf_gtk_state_t* st = (mf_gtk_state_t*)user_data;
    if (decision_type != WEBKIT_POLICY_DECISION_TYPE_NEW_WINDOW_ACTION &&
        decision_type != WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION) {
        return FALSE;
    }

    WebKitNavigationPolicyDecision* nav = WEBKIT_NAVIGATION_POLICY_DECISION(decision);
    WebKitNavigationAction*         action =
        webkit_navigation_policy_decision_get_navigation_action(nav);
    WebKitURIRequest* req = webkit_navigation_action_get_request(action);
    const gchar*      uri = req ? webkit_uri_request_get_uri(req) : NULL;
    if (!uri || !uri[0]) {
        return FALSE;
    }

    if (st->showing_internal_page && strcmp(uri, "about:blank") == 0) {
        return FALSE;
    }

    bool is_http = g_str_has_prefix(uri, "http://") || g_str_has_prefix(uri, "https://");
    if (decision_type == WEBKIT_POLICY_DECISION_TYPE_NEW_WINDOW_ACTION) {
        if (is_local_origin_uri(st, uri)) {
            st->showing_internal_page = false;
            webkit_web_view_load_uri(webview, uri);
        } else if (is_http) {
            open_external_uri(st, uri);
        }
        webkit_policy_decision_ignore(decision);
        return TRUE;
    }

    if (st->showing_internal_page) {
        if (strcmp(uri, "about:blank") != 0) {
            webkit_policy_decision_ignore(decision);
            return TRUE;
        }
        return FALSE;
    }

    if (is_http && !is_local_origin_uri(st, uri)) {
        open_external_uri(st, uri);
        webkit_policy_decision_ignore(decision);
        return TRUE;
    }

    if (!is_http && strcmp(uri, "about:blank") != 0 && !g_str_has_prefix(uri, "blob:")) {
        webkit_policy_decision_ignore(decision);
        return TRUE;
    }

    return FALSE;
}

static GtkWidget*
create_web_view_cb(WebKitWebView*          webview,
                   WebKitNavigationAction* action,
                   gpointer                user_data)
{
    mf_gtk_state_t*   st = (mf_gtk_state_t*)user_data;
    WebKitURIRequest* req = webkit_navigation_action_get_request(action);
    const gchar*      uri = req ? webkit_uri_request_get_uri(req) : NULL;
    if (uri && uri[0]) {
        if (is_local_origin_uri(st, uri)) {
            st->showing_internal_page = false;
            webkit_web_view_load_uri(webview, uri);
        } else if (g_str_has_prefix(uri, "http://") || g_str_has_prefix(uri, "https://")) {
            open_external_uri(st, uri);
        }
    }
    return NULL;
}

static gboolean
load_failed_cb(WebKitWebView*  webview,
               WebKitLoadEvent load_event,
               gchar*          failing_uri,
               GError*         error,
               gpointer        user_data)
{
    (void)load_event;
    mf_gtk_state_t* st = (mf_gtk_state_t*)user_data;
    const char*     reason = (error && error->message) ? error->message : "Unknown error";
    const char*     target = (failing_uri && failing_uri[0]) ? failing_uri : st->cfg->url;

    write_smoke_marker("FAILED", reason);

    refresh_ipc_nonce(st);
    char* html = mf_desktop_render_offline_html_with_nonce(
        target, reason, (mf_desktop_mode_t)st->cfg->mode, st->ipc_nonce);
    if (!html) {
        return FALSE;
    }

    st->showing_internal_page = true;
    webkit_web_view_load_html(webview, html, "about:blank");
    free(html);
    return TRUE;
}

static void
load_changed_cb(WebKitWebView* webview, WebKitLoadEvent load_event, gpointer user_data)
{
    mf_gtk_state_t* st = (mf_gtk_state_t*)user_data;
    if (!st || st->showing_internal_page || load_event != WEBKIT_LOAD_FINISHED) {
        return;
    }
    const gchar* uri = webkit_web_view_get_uri(webview);
    if (uri && uri[0]) {
        write_smoke_marker("OK", uri);
        fprintf(stderr, "[minefolio-desktop] load-finished: %s\n", uri);
        fflush(stderr);
    }
}

static void
script_message_cb(WebKitUserContentManager* manager,
                  WebKitJavascriptResult*   js_result,
                  gpointer                  user_data)
{
    (void)manager;
    mf_gtk_state_t* st = (mf_gtk_state_t*)user_data;
    if (!st || !st->showing_internal_page || !js_result) {
        return;
    }

    JSCValue* val = webkit_javascript_result_get_js_value(js_result);
    if (!val || !jsc_value_is_string(val)) {
        return;
    }

    gchar* raw_msg = jsc_value_to_string(val);
    if (!raw_msg) {
        return;
    }
    if (!st->ipc_nonce[0]) {
        g_free(raw_msg);
        return;
    }
    size_t nlen = strlen(st->ipc_nonce);
    if (strncmp(raw_msg, st->ipc_nonce, nlen) != 0 || raw_msg[nlen] != ':') {
        g_free(raw_msg);
        return;
    }
    const char* msg = raw_msg + nlen + 1;

    if (strcmp(msg, "open_setup") == 0) {
        load_setup_page(st, NULL);
    } else if (strcmp(msg, "retry") == 0) {
        if (st->cfg->url[0]) {
            st->showing_internal_page = false;
            webkit_web_view_load_uri(st->webview, st->cfg->url);
        } else {
            load_setup_page(st, NULL);
        }
    } else if (strcmp(msg, "use_local") == 0) {
        if (st->on_switch_mode) {
            char err_buf[512] = {0};
            if (st->on_switch_mode(st->user_data,
                                   MF_DESKTOP_MODE_LOCAL,
                                   NULL,
                                   st->cfg,
                                   err_buf,
                                   sizeof(err_buf)) == 0) {
                update_origin_from_cfg(st);
                st->showing_internal_page = false;
                webkit_web_view_load_uri(st->webview, st->cfg->url);
            } else {
                load_setup_page(st, err_buf[0] ? err_buf : "切换至本地内置服务失败");
            }
        }
    } else if (strncmp(msg, "save_remote:", 12) == 0) {
        const char* url = msg + 12;
        if (st->on_switch_mode) {
            char err_buf[512] = {0};
            if (st->on_switch_mode(st->user_data,
                                   MF_DESKTOP_MODE_REMOTE,
                                   url,
                                   st->cfg,
                                   err_buf,
                                   sizeof(err_buf)) == 0) {
                update_origin_from_cfg(st);
                st->showing_internal_page = false;
                webkit_web_view_load_uri(st->webview, st->cfg->url);
            } else {
                load_setup_page(st, err_buf[0] ? err_buf : "无效的服务端地址");
            }
        }
    }

    g_free(raw_msg);
}

static gboolean
key_press_cb(GtkWidget* widget, GdkEventKey* event, gpointer user_data)
{
    (void)widget;
    mf_gtk_state_t* st = (mf_gtk_state_t*)user_data;
    guint           mods = event->state & gtk_accelerator_get_default_mod_mask();
    guint           key = event->keyval;

    if ((mods & GDK_CONTROL_MASK) && (mods & GDK_SHIFT_MASK) &&
        (key == GDK_KEY_s || key == GDK_KEY_S)) {
        load_setup_page(st, NULL);
        return TRUE;
    }
    if (key == GDK_KEY_F5 || ((mods & GDK_CONTROL_MASK) && (key == GDK_KEY_r || key == GDK_KEY_R))) {
        if (!st->showing_internal_page && st->cfg->url[0]) {
            webkit_web_view_reload(st->webview);
        } else {
            load_setup_page(st, NULL);
        }
        return TRUE;
    }
    if ((mods & GDK_CONTROL_MASK) && (key == GDK_KEY_q || key == GDK_KEY_Q)) {
        st->quitting = true;
        g_application_quit(G_APPLICATION(st->app));
        return TRUE;
    }
    if ((mods & GDK_CONTROL_MASK) &&
        (key == GDK_KEY_plus || key == GDK_KEY_equal || key == GDK_KEY_KP_Add)) {
        gdouble z = webkit_web_view_get_zoom_level(st->webview);
        if (z < 2.5) {
            webkit_web_view_set_zoom_level(st->webview, z + 0.1);
        }
        return TRUE;
    }
    if ((mods & GDK_CONTROL_MASK) && (key == GDK_KEY_minus || key == GDK_KEY_KP_Subtract)) {
        gdouble z = webkit_web_view_get_zoom_level(st->webview);
        if (z > 0.5) {
            webkit_web_view_set_zoom_level(st->webview, z - 0.1);
        }
        return TRUE;
    }
    if ((mods & GDK_CONTROL_MASK) && (key == GDK_KEY_0 || key == GDK_KEY_KP_0)) {
        webkit_web_view_set_zoom_level(st->webview, 1.0);
        return TRUE;
    }
    if (key == GDK_KEY_F12 && st->cfg->enable_devtools) {
        WebKitWebInspector* insp = webkit_web_view_get_inspector(st->webview);
        if (insp) {
            webkit_web_inspector_show(insp);
        }
        return TRUE;
    }
    return FALSE;
}

static gboolean
window_delete_cb(GtkWidget* widget, GdkEvent* event, gpointer user_data)
{
    (void)event;
    mf_gtk_state_t* st = (mf_gtk_state_t*)user_data;
    if (st->cfg->minimize_to_tray && !st->quitting) {
#ifdef MINEFOLIO_HAVE_APPINDICATOR
        if (st->indicator) {
            gtk_widget_hide(widget);
            return TRUE;
        }
#endif
    }
    return FALSE;
}

#ifdef MINEFOLIO_HAVE_APPINDICATOR
static void
tray_toggle_cb(GtkMenuItem* item, gpointer user_data)
{
    (void)item;
    mf_gtk_state_t* st = (mf_gtk_state_t*)user_data;
    if (!st->window) {
        return;
    }
    if (gtk_widget_get_visible(st->window)) {
        gtk_widget_hide(st->window);
    } else {
        gtk_widget_show_all(st->window);
        gtk_window_present(GTK_WINDOW(st->window));
    }
}

static void
tray_switch_mode_cb(GtkMenuItem* item, gpointer user_data)
{
    (void)item;
    mf_gtk_state_t* st = (mf_gtk_state_t*)user_data;
    if (st->window) {
        gtk_widget_show_all(st->window);
        gtk_window_present(GTK_WINDOW(st->window));
    }
    load_setup_page(st, NULL);
}

static void
tray_open_browser_cb(GtkMenuItem* item, gpointer user_data)
{
    (void)item;
    mf_gtk_state_t* st = (mf_gtk_state_t*)user_data;
    if (st->cfg->url[0]) {
        open_external_uri(st, st->cfg->url);
    }
}

static void
tray_quit_cb(GtkMenuItem* item, gpointer user_data)
{
    (void)item;
    mf_gtk_state_t* st = (mf_gtk_state_t*)user_data;
    st->quitting = true;
    g_application_quit(G_APPLICATION(st->app));
}

static void
setup_tray_indicator(mf_gtk_state_t* st)
{
    const char* icon = (st->cfg->icon_path[0]) ? st->cfg->icon_path : "applications-office";
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    st->indicator = app_indicator_new(
        "io.minefolio.Desktop", icon, APP_INDICATOR_CATEGORY_APPLICATION_STATUS);
#pragma GCC diagnostic pop
    if (!st->indicator) {
        return;
    }
    app_indicator_set_status(st->indicator, APP_INDICATOR_STATUS_ACTIVE);
    app_indicator_set_title(st->indicator, st->cfg->title[0] ? st->cfg->title : "Minefolio");

    GtkWidget* menu = gtk_menu_new();
    GtkWidget* item_show = gtk_menu_item_new_with_label("Show / Hide Minefolio");
    GtkWidget* item_switch = gtk_menu_item_new_with_label("Switch Mode / Server...");
    GtkWidget* item_browser = gtk_menu_item_new_with_label("Open in Browser");
    GtkWidget* item_sep = gtk_separator_menu_item_new();
    GtkWidget* item_quit = gtk_menu_item_new_with_label("Quit");

    g_signal_connect(item_show, "activate", G_CALLBACK(tray_toggle_cb), st);
    g_signal_connect(item_switch, "activate", G_CALLBACK(tray_switch_mode_cb), st);
    g_signal_connect(item_browser, "activate", G_CALLBACK(tray_open_browser_cb), st);
    g_signal_connect(item_quit, "activate", G_CALLBACK(tray_quit_cb), st);

    gtk_menu_shell_append(GTK_MENU_SHELL(menu), item_show);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), item_switch);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), item_browser);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), item_sep);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), item_quit);
    gtk_widget_show_all(menu);

    app_indicator_set_menu(st->indicator, GTK_MENU(menu));
    st->tray_menu = menu;
}
#endif

static void
show_startup_error_dialog(const char* msg)
{
    const char* detail = (msg && msg[0]) ? msg : "Unknown initialization error";
    fprintf(stderr, "[minefolio-desktop] startup error: %s\n", detail);
    fflush(stderr);
    write_smoke_marker("FAILED", detail);

    if (env_flag_enabled("MINEFOLIO_DESKTOP_NO_DIALOGS")) {
        return;
    }

    GtkWidget* dlg = gtk_message_dialog_new(NULL,
                                            GTK_DIALOG_MODAL,
                                            GTK_MESSAGE_ERROR,
                                            GTK_BUTTONS_CLOSE,
                                            "Minefolio Desktop Failed to Start");
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dlg), "%s", detail);
    gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
}

static void
app_startup_cb(GApplication* app, gpointer user_data)
{
    mf_gtk_state_t* st = (mf_gtk_state_t*)user_data;
    st->app = GTK_APPLICATION(app);

    if (st->on_startup) {
        char err_buf[512] = {0};
        if (st->on_startup(st->user_data, st->cfg, err_buf, sizeof(err_buf)) != 0) {
            st->startup_failed = true;
            st->exit_code = 1;
            show_startup_error_dialog(err_buf);
            g_application_quit(app);
            return;
        }
    }
    st->startup_done = true;
    update_origin_from_cfg(st);
}

static void
app_activate_cb(GApplication* app, gpointer user_data)
{
    mf_gtk_state_t* st = (mf_gtk_state_t*)user_data;
    if (st->startup_failed) {
        return;
    }

    if (st->window) {
        gtk_widget_show_all(st->window);
        gtk_window_present(GTK_WINDOW(st->window));
        return;
    }

    GtkWidget* window = gtk_application_window_new(GTK_APPLICATION(app));
    gtk_window_set_title(
        GTK_WINDOW(window), st->cfg->title[0] ? st->cfg->title : "Minefolio");
    gtk_window_set_default_size(
        GTK_WINDOW(window),
        st->cfg->width > 0 ? st->cfg->width : 1280,
        st->cfg->height > 0 ? st->cfg->height : 840);
    if (st->cfg->icon_path[0]) {
        GError* icon_err = NULL;
        if (!gtk_window_set_icon_from_file(GTK_WINDOW(window), st->cfg->icon_path, &icon_err)) {
            if (icon_err) {
                g_warning("Failed to set window icon '%s': %s",
                          st->cfg->icon_path,
                          icon_err->message);
                g_error_free(icon_err);
            }
        }
    }

    WebKitWebsiteDataManager* data_mgr = webkit_website_data_manager_new(
        "base-data-directory",
        st->cfg->webkit_data_dir,
        "base-cache-directory",
        st->cfg->webkit_cache_dir,
        NULL);
    WebKitWebContext* web_ctx = webkit_web_context_new_with_website_data_manager(data_mgr);
    g_object_unref(data_mgr);

    gchar*               cookie_path = g_build_filename(st->cfg->webkit_data_dir, "cookies.sqlite", NULL);
    WebKitCookieManager* cookie_mgr = webkit_web_context_get_cookie_manager(web_ctx);
    if (cookie_mgr && cookie_path) {
        webkit_cookie_manager_set_persistent_storage(
            cookie_mgr, cookie_path, WEBKIT_COOKIE_PERSISTENT_STORAGE_SQLITE);
    }
    g_free(cookie_path);

    g_signal_connect(web_ctx, "download-started", G_CALLBACK(download_started_cb), st);

    WebKitUserContentManager* ucm = webkit_user_content_manager_new();
    webkit_user_content_manager_register_script_message_handler(ucm, "minefolioDesktop");
    g_signal_connect(ucm,
                     "script-message-received::minefolioDesktop",
                     G_CALLBACK(script_message_cb),
                     st);

    GtkWidget* webview_widget = GTK_WIDGET(g_object_new(
        WEBKIT_TYPE_WEB_VIEW, "web-context", web_ctx, "user-content-manager", ucm, NULL));
    g_object_unref(ucm);
    g_object_unref(web_ctx);
    WebKitWebView* webview = WEBKIT_WEB_VIEW(webview_widget);

    WebKitSettings* settings = webkit_web_view_get_settings(webview);
    webkit_settings_set_enable_smooth_scrolling(settings, TRUE);
    webkit_settings_set_enable_developer_extras(
        settings, st->cfg->enable_devtools ? TRUE : FALSE);

    g_signal_connect(webview, "decide-policy", G_CALLBACK(decide_policy_cb), st);
    g_signal_connect(webview, "create", G_CALLBACK(create_web_view_cb), st);
    g_signal_connect(webview, "load-changed", G_CALLBACK(load_changed_cb), st);
    g_signal_connect(webview, "load-failed", G_CALLBACK(load_failed_cb), st);
    g_signal_connect(window, "key-press-event", G_CALLBACK(key_press_cb), st);
    g_signal_connect(window, "delete-event", G_CALLBACK(window_delete_cb), st);

    gtk_container_add(GTK_CONTAINER(window), webview_widget);

    st->window = window;
    st->webview = webview;

#ifdef MINEFOLIO_HAVE_APPINDICATOR
    if (st->cfg->minimize_to_tray) {
        setup_tray_indicator(st);
    }
#endif

    if (st->cfg->start_in_setup || !st->cfg->url[0]) {
        load_setup_page(st, st->cfg->setup_notice[0] ? st->cfg->setup_notice : NULL);
    } else {
        st->showing_internal_page = false;
        webkit_web_view_load_uri(webview, st->cfg->url);
    }
    gtk_widget_show_all(window);
    gtk_window_present(GTK_WINDOW(window));
}

static void
app_shutdown_cb(GApplication* app, gpointer user_data)
{
    (void)app;
    mf_gtk_state_t* st = (mf_gtk_state_t*)user_data;
#ifdef MINEFOLIO_HAVE_APPINDICATOR
    if (st->indicator) {
        g_object_unref(st->indicator);
        st->indicator = NULL;
    }
#endif
    if (st->startup_done && st->on_shutdown) {
        st->on_shutdown(st->user_data);
    }
}

static gboolean
unix_signal_quit_cb(gpointer user_data)
{
    mf_gtk_state_t* st = (mf_gtk_state_t*)user_data;
    if (st) {
        guint cur_id = g_source_get_id(g_main_current_source());
        if (st->sigterm_id == cur_id) {
            st->sigterm_id = 0;
        }
        if (st->sigint_id == cur_id) {
            st->sigint_id = 0;
        }
        st->quitting = true;
        if (st->app) {
            g_application_quit(G_APPLICATION(st->app));
        }
    }
    return G_SOURCE_REMOVE;
}

int
mf_desktop_run_gui(int                         argc,
                   char**                      argv,
                   mf_desktop_window_config_t* cfg,
                   mf_desktop_startup_fn       on_startup,
                   mf_desktop_switch_mode_fn   on_switch_mode,
                   mf_desktop_shutdown_fn      on_shutdown,
                   void*                       user_data)
{
    if (!cfg) {
        return 1;
    }

    mf_gtk_state_t st;
    memset(&st, 0, sizeof(st));
    st.cfg = cfg;
    st.on_startup = on_startup;
    st.on_switch_mode = on_switch_mode;
    st.on_shutdown = on_shutdown;
    st.user_data = user_data;

#if GLIB_CHECK_VERSION(2, 74, 0)
    GApplicationFlags flags = G_APPLICATION_DEFAULT_FLAGS;
#else
    GApplicationFlags flags = G_APPLICATION_FLAGS_NONE;
#endif
    GtkApplication* app = gtk_application_new("io.minefolio.Desktop", flags);
    if (!app) {
        return 1;
    }

    g_signal_connect(app, "startup", G_CALLBACK(app_startup_cb), &st);
    g_signal_connect(app, "activate", G_CALLBACK(app_activate_cb), &st);
    g_signal_connect(app, "shutdown", G_CALLBACK(app_shutdown_cb), &st);

    st.sigterm_id = g_unix_signal_add(SIGTERM, unix_signal_quit_cb, &st);
    st.sigint_id = g_unix_signal_add(SIGINT, unix_signal_quit_cb, &st);

    int status = g_application_run(G_APPLICATION(app), argc, argv);

    if (st.sigterm_id > 0) {
        g_source_remove(st.sigterm_id);
        st.sigterm_id = 0;
    }
    if (st.sigint_id > 0) {
        g_source_remove(st.sigint_id);
        st.sigint_id = 0;
    }

    g_object_unref(app);
    return st.exit_code != 0 ? st.exit_code : status;
}

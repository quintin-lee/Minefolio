#include "window_win32_internal.h"
#include "setup_page.h"

#include <wincrypt.h>
#include <cstdint>
#include <cstdio>

namespace mf_win {

std::string
generate_ipc_nonce()
{
    unsigned char raw[16] = {};
    HCRYPTPROV    prov = 0;
    if (CryptAcquireContextW(&prov, nullptr, nullptr, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT)) {
        CryptGenRandom(prov, sizeof(raw), raw);
        CryptReleaseContext(prov, 0);
    } else {
        uint64_t a = GetTickCount64() ^ static_cast<uint64_t>(GetCurrentProcessId());
        uint64_t b = reinterpret_cast<uintptr_t>(&raw);
        for (size_t i = 0; i < 8; i++) {
            raw[i] = static_cast<unsigned char>((a >> (i * 8)) & 0xff);
            raw[i + 8] = static_cast<unsigned char>((b >> (i * 8)) & 0xff);
        }
    }
    static const char kHex[] = "0123456789abcdef";
    std::string       out(32, '0');
    for (size_t i = 0; i < sizeof(raw); i++) {
        out[i * 2] = kHex[(raw[i] >> 4) & 0x0f];
        out[i * 2 + 1] = kHex[raw[i] & 0x0f];
    }
    return out;
}

void
attach_webview_handlers(std::shared_ptr<AppState> st_ptr)
{
    std::weak_ptr<AppState> weak = st_ptr;
    ICoreWebView2Settings*  settings = nullptr;
    if (SUCCEEDED(st_ptr->webview->get_Settings(&settings)) && settings) {
        settings->put_AreDefaultContextMenusEnabled(TRUE);
        settings->put_AreDevToolsEnabled(st_ptr->cfg->devtools ? TRUE : FALSE);
        settings->put_IsStatusBarEnabled(FALSE);
        settings->Release();
    }

    auto* msg_handler = make_handler<
        ICoreWebView2WebMessageReceivedEventHandler,
        ICoreWebView2*,
        ICoreWebView2WebMessageReceivedEventArgs*>(
        [weak](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
            auto st = weak.lock();
            if (!st || st->destroyed || !st->webview || !st->is_internal_page || !args ||
                st->ipc_nonce.empty()) {
                return S_OK;
            }
            LPWSTR src_w = nullptr;
            if (SUCCEEDED(args->get_Source(&src_w)) && src_w) {
                const std::string src = wide_to_utf8(src_w);
                CoTaskMemFree(src_w);
                if (!src.empty() && src != "about:blank") {
                    return S_OK;
                }
            }
            LPWSTR raw_w = nullptr;
            if (FAILED(args->TryGetWebMessageAsString(&raw_w)) || !raw_w) {
                return S_OK;
            }
            std::string raw_msg = wide_to_utf8(raw_w);
            CoTaskMemFree(raw_w);

            const std::string prefix = st->ipc_nonce + ":";
            if (raw_msg.rfind(prefix, 0) != 0) {
                return S_OK;
            }
            const std::string msg = raw_msg.substr(prefix.size());

            if (msg == "retry") {
                navigate_to_server(st.get());
            } else if (msg == "open_setup") {
                navigate_to_setup(st.get(), {});
            } else if (msg.rfind("save_server:", 0) == 0) {
                std::string normalized, err;
                if (normalize_server_url(msg.substr(12), normalized, err)) {
                    st->cfg->server_url = normalized;
                    if (!st->config_path.empty()) {
                        DesktopConfig disk_cfg;
                        load_config(st->config_path, disk_cfg);
                        disk_cfg.server_url = normalized;
                        save_config(st->config_path, disk_cfg);
                    }
                    navigate_to_server(st.get());
                } else {
                    navigate_to_setup(st.get(), err);
                }
            }
            return S_OK;
        });
    if (SUCCEEDED(st_ptr->webview->add_WebMessageReceived(msg_handler, &st_ptr->tok_msg))) {
        st_ptr->has_msg_tok = true;
    }
    msg_handler->Release();

    auto* nav_start_handler = make_handler<
        ICoreWebView2NavigationStartingEventHandler,
        ICoreWebView2*,
        ICoreWebView2NavigationStartingEventArgs*>(
        [weak](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
            auto st = weak.lock();
            if (!st || st->destroyed || !st->webview || !args) {
                return S_OK;
            }
            LPWSTR uri_w = nullptr;
            if (SUCCEEDED(args->get_Uri(&uri_w)) && uri_w) {
                const std::string uri = wide_to_utf8(uri_w);
                CoTaskMemFree(uri_w);
                if (uri == "about:blank") {
                    return S_OK;
                }
                if (st->is_internal_page) {
                    args->put_Cancel(TRUE);
                    return S_OK;
                }
                if (st->cfg->server_url.empty() || is_same_origin(st->cfg->server_url, uri)) {
                    return S_OK;
                }
                args->put_Cancel(TRUE);
                if (is_http_or_https_url(uri)) {
                    open_external_browser(st->hwnd, uri);
                }
            }
            return S_OK;
        });
    if (SUCCEEDED(
            st_ptr->webview->add_NavigationStarting(nav_start_handler, &st_ptr->tok_nav_start))) {
        st_ptr->has_nav_start_tok = true;
    }
    nav_start_handler->Release();

    auto* nav_handler = make_handler<
        ICoreWebView2NavigationCompletedEventHandler,
        ICoreWebView2*,
        ICoreWebView2NavigationCompletedEventArgs*>(
        [weak](ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
            auto st = weak.lock();
            if (!st || st->destroyed || !st->webview || st->is_internal_page || !args) {
                return S_OK;
            }
            BOOL ok = FALSE;
            args->get_IsSuccess(&ok);
            if (ok) {
                std::string uri = st->cfg->server_url;
                LPWSTR      uri_w = nullptr;
                if (SUCCEEDED(st->webview->get_Source(&uri_w)) && uri_w) {
                    const std::string src = wide_to_utf8(uri_w);
                    CoTaskMemFree(uri_w);
                    if (!src.empty()) {
                        uri = src;
                    }
                }
                write_smoke_marker("OK", uri);
                std::fprintf(stderr, "[minefolio-desktop] navigation-completed: %s\n", uri.c_str());
                std::fflush(stderr);
            } else {
                COREWEBVIEW2_WEB_ERROR_STATUS status = COREWEBVIEW2_WEB_ERROR_STATUS_UNKNOWN;
                args->get_WebErrorStatus(&status);
                if (status != COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED) {
                    st->ipc_nonce = generate_ipc_nonce();
                    st->is_internal_page = true;
                    std::string reason =
                        "WebView2 navigation error (" + std::to_string(static_cast<int>(status)) +
                        ")";
                    write_smoke_marker("FAILED", reason);
                    const std::wstring html = utf8_to_wide(
                        render_offline_html_with_nonce(st->cfg->server_url, reason, st->ipc_nonce));
                    st->webview->NavigateToString(html.c_str());
                }
            }
            return S_OK;
        });
    if (SUCCEEDED(st_ptr->webview->add_NavigationCompleted(nav_handler, &st_ptr->tok_nav_done))) {
        st_ptr->has_nav_done_tok = true;
    }
    nav_handler->Release();

    auto* new_win_handler = make_handler<
        ICoreWebView2NewWindowRequestedEventHandler,
        ICoreWebView2*,
        ICoreWebView2NewWindowRequestedEventArgs*>(
        [weak](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
            auto st = weak.lock();
            if (!st || st->destroyed || !st->webview || !args) {
                return S_OK;
            }
            LPWSTR uri_w = nullptr;
            if (SUCCEEDED(args->get_Uri(&uri_w)) && uri_w) {
                const std::string uri = wide_to_utf8(uri_w);
                CoTaskMemFree(uri_w);
                args->put_Handled(TRUE);
                if (!st->cfg->server_url.empty() && is_same_origin(st->cfg->server_url, uri)) {
                    st->is_internal_page = false;
                    const std::wstring w = utf8_to_wide(uri);
                    st->webview->Navigate(w.c_str());
                } else {
                    open_external_browser(st->hwnd, uri);
                }
            }
            return S_OK;
        });
    if (SUCCEEDED(st_ptr->webview->add_NewWindowRequested(new_win_handler, &st_ptr->tok_new_win))) {
        st_ptr->has_new_win_tok = true;
    }
    new_win_handler->Release();

    auto* accel_handler = make_handler<
        ICoreWebView2AcceleratorKeyPressedEventHandler,
        ICoreWebView2Controller*,
        ICoreWebView2AcceleratorKeyPressedEventArgs*>(
        [weak](ICoreWebView2Controller*,
               ICoreWebView2AcceleratorKeyPressedEventArgs* args) -> HRESULT {
            auto st = weak.lock();
            if (!st || st->destroyed || !st->webview || !args) {
                return S_OK;
            }
            COREWEBVIEW2_KEY_EVENT_KIND kind = COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN;
            UINT                        vk = 0;
            args->get_KeyEventKind(&kind);
            args->get_VirtualKey(&vk);
            if (kind != COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN &&
                kind != COREWEBVIEW2_KEY_EVENT_KIND_SYSTEM_KEY_DOWN) {
                return S_OK;
            }
            bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (vk == VK_F5) {
                args->put_Handled(TRUE);
                if (st->is_internal_page) {
                    navigate_to_server(st.get());
                } else {
                    st->webview->Reload();
                }
            } else if (vk == VK_F12 && st->cfg->devtools) {
                args->put_Handled(TRUE);
                st->webview->OpenDevToolsWindow();
            } else if (ctrl && shift && vk == 'S') {
                args->put_Handled(TRUE);
                navigate_to_setup(st.get(), {});
            }
            return S_OK;
        });
    if (SUCCEEDED(
            st_ptr->controller->add_AcceleratorKeyPressed(accel_handler, &st_ptr->tok_accel))) {
        st_ptr->has_accel_tok = true;
    }
    accel_handler->Release();
}

} // namespace mf_win

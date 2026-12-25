#include "window_win32.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <objbase.h>
#include <unknwn.h>
#include <shellapi.h>
#include <cwchar>
#include <WebView2.h>

#include "resource.h"
#include "setup_page.h"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <utility>

namespace mf_win {

namespace {

constexpr wchar_t kWindowClassName[] = L"MinefolioDesktopWindow";
constexpr wchar_t kSingleInstanceMutex[] = L"Local\\io.minefolio.Desktop.Win";
constexpr UINT    kMsgRestoreWindow = WM_APP + 1;
constexpr UINT    kMsgTrayIcon = WM_APP + 2;
constexpr UINT    kTrayIconId = 1;

constexpr UINT kCmdTrayShowHide = 40001;
constexpr UINT kCmdTraySetup = 40002;
constexpr UINT kCmdTrayOpenBrowser = 40003;
constexpr UINT kCmdTrayQuit = 40004;

std::wstring
utf8_to_wide(const std::string& s)
{
    if (s.empty()) {
        return {};
    }
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &out[0], len);
    return out;
}

std::string
wide_to_utf8(const wchar_t* s)
{
    if (!s || !s[0]) {
        return {};
    }
    int len = WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr);
    if (len <= 1) {
        return {};
    }
    std::string out(static_cast<size_t>(len - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s, -1, &out[0], len, nullptr, nullptr);
    return out;
}

std::string
get_env_utf8_win(const wchar_t* name)
{
    DWORD needed = GetEnvironmentVariableW(name, nullptr, 0);
    if (needed == 0) {
        return {};
    }
    std::wstring buf(needed, L'\0');
    DWORD        written = GetEnvironmentVariableW(name, &buf[0], needed);
    if (written == 0 || written >= needed) {
        return {};
    }
    return wide_to_utf8(buf.c_str());
}

bool
is_no_dialogs_enabled()
{
    std::string val = get_env_utf8_win(L"MINEFOLIO_DESKTOP_NO_DIALOGS");
    for (char& c : val) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return val == "1" || val == "true" || val == "yes";
}

void
write_smoke_marker(const std::string& status, const std::string& detail)
{
    const std::string path = get_env_utf8_win(L"MINEFOLIO_DESKTOP_SMOKE_MARKER_FILE");
    if (path.empty() || status.empty()) {
        return;
    }
    const std::wstring wpath = utf8_to_wide(path);
    FILE*              fp = _wfopen(wpath.c_str(), L"wb");
    if (!fp) {
        return;
    }
    std::fprintf(fp, "%s %s\n", status.c_str(), detail.c_str());
    std::fflush(fp);
    std::fclose(fp);
}

template <typename Interface, typename Fn, typename... Args>
class ComHandler final : public Interface {
public:
    explicit ComHandler(Fn fn) : ref_count_(1), fn_(std::move(fn)) {}

    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return static_cast<ULONG>(InterlockedIncrement(&ref_count_));
    }

    ULONG STDMETHODCALLTYPE Release() override
    {
        ULONG rc = static_cast<ULONG>(InterlockedDecrement(&ref_count_));
        if (rc == 0) {
            delete this;
        }
        return rc;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override
    {
        if (!ppv) {
            return E_POINTER;
        }
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, __uuidof(Interface))) {
            *ppv = static_cast<Interface*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE Invoke(Args... args) override
    {
        return fn_(args...);
    }

private:
    ~ComHandler() = default;
    LONG ref_count_;
    Fn   fn_;
};

template <typename Interface, typename... Args, typename Fn>
Interface*
make_handler(Fn fn)
{
    return new ComHandler<Interface, Fn, Args...>(std::move(fn));
}

struct AppState {
    HWND                       hwnd = nullptr;
    ICoreWebView2Controller*   controller = nullptr;
    ICoreWebView2*             webview = nullptr;
    DesktopConfig*             cfg = nullptr;
    std::string                config_path;
    std::string                webview2_data_dir;
    bool                       force_setup = false;
    bool                       is_internal_page = false;
    bool                       tray_added = false;
    bool                       quitting = false;
    bool                       destroyed = false;
    int                        exit_code = 0;
};

void
resize_webview(AppState* st)
{
    if (!st || !st->controller || !st->hwnd) {
        return;
    }
    RECT bounds{};
    GetClientRect(st->hwnd, &bounds);
    st->controller->put_Bounds(bounds);
}

void
navigate_to_setup(AppState* st, const std::string& notice)
{
    if (!st || !st->webview) {
        return;
    }
    st->is_internal_page = true;
    const std::wstring html = utf8_to_wide(render_setup_html(st->cfg->server_url, notice));
    st->webview->NavigateToString(html.c_str());
}

void
navigate_to_server(AppState* st)
{
    if (!st || !st->webview) {
        return;
    }
    if (st->cfg->server_url.empty()) {
        navigate_to_setup(st, {});
        return;
    }
    st->is_internal_page = false;
    const std::wstring url = utf8_to_wide(st->cfg->server_url);
    st->webview->Navigate(url.c_str());
}

void
open_external_browser(HWND hwnd, const std::string& uri)
{
    if (!is_http_or_https_url(uri)) {
        return;
    }
    const std::wstring wuri = utf8_to_wide(uri);
    ShellExecuteW(hwnd, L"open", wuri.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void
add_tray_icon(AppState* st)
{
    if (!st || !st->hwnd || st->tray_added) {
        return;
    }
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = st->hwnd;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = kMsgTrayIcon;
    nid.hIcon = static_cast<HICON>(LoadImageW(
        GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON, 16, 16, LR_SHARED));
    if (!nid.hIcon) {
        nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    }
    wcsncpy_s(nid.szTip, L"Minefolio Desktop", _TRUNCATE);
    if (Shell_NotifyIconW(NIM_ADD, &nid)) {
        st->tray_added = true;
    }
}

void
remove_tray_icon(AppState* st)
{
    if (!st || !st->tray_added || !st->hwnd) {
        return;
    }
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = st->hwnd;
    nid.uID = kTrayIconId;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    st->tray_added = false;
}

void
restore_window(HWND hwnd)
{
    ShowWindow(hwnd, SW_RESTORE);
    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
}

void
show_tray_menu(AppState* st)
{
    if (!st || !st->hwnd) {
        return;
    }
    HMENU menu = CreatePopupMenu();
    if (!menu) {
        return;
    }
    AppendMenuW(menu, MF_STRING, kCmdTrayShowHide, L"Show / Hide Minefolio");
    AppendMenuW(menu, MF_STRING, kCmdTraySetup, L"Switch Server...");
    if (!st->cfg->server_url.empty()) {
        AppendMenuW(menu, MF_STRING, kCmdTrayOpenBrowser, L"Open in Browser");
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdTrayQuit, L"Quit");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(st->hwnd);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, st->hwnd, nullptr);
    PostMessageW(st->hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

void
save_window_geometry(AppState* st)
{
    if (!st || !st->hwnd || !st->cfg || st->config_path.empty()) {
        return;
    }
    if (!IsIconic(st->hwnd) && !IsZoomed(st->hwnd)) {
        RECT r{};
        if (GetWindowRect(st->hwnd, &r)) {
            int w = r.right - r.left;
            int h = r.bottom - r.top;
            if (w >= 800 && h >= 600) {
                st->cfg->window_width = w;
                st->cfg->window_height = h;
            }
        }
    }
    save_config(st->config_path, *st->cfg);
}

void
attach_webview_handlers(AppState* st)
{
    ICoreWebView2Settings* settings = nullptr;
    if (SUCCEEDED(st->webview->get_Settings(&settings)) && settings) {
        settings->put_AreDefaultContextMenusEnabled(TRUE);
        settings->put_AreDevToolsEnabled(st->cfg->devtools ? TRUE : FALSE);
        settings->put_IsStatusBarEnabled(FALSE);
        settings->Release();
    }

    EventRegistrationToken tok{};
    auto* msg_handler = make_handler<
        ICoreWebView2WebMessageReceivedEventHandler,
        ICoreWebView2*,
        ICoreWebView2WebMessageReceivedEventArgs*>(
        [st](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
            if (!st->is_internal_page || !args) {
                return S_OK;
            }
            LPWSTR raw_w = nullptr;
            if (FAILED(args->TryGetWebMessageAsString(&raw_w)) || !raw_w) {
                return S_OK;
            }
            std::string msg = wide_to_utf8(raw_w);
            CoTaskMemFree(raw_w);

            if (msg == "retry") {
                navigate_to_server(st);
            } else if (msg == "open_setup") {
                navigate_to_setup(st, {});
            } else if (msg.rfind("save_server:", 0) == 0) {
                std::string normalized, err;
                if (normalize_server_url(msg.substr(12), normalized, err)) {
                    st->cfg->server_url = normalized;
                    if (!st->config_path.empty()) {
                        save_config(st->config_path, *st->cfg);
                    }
                    navigate_to_server(st);
                } else {
                    navigate_to_setup(st, err);
                }
            }
            return S_OK;
        });
    st->webview->add_WebMessageReceived(msg_handler, &tok);
    msg_handler->Release();

    auto* nav_start_handler = make_handler<
        ICoreWebView2NavigationStartingEventHandler,
        ICoreWebView2*,
        ICoreWebView2NavigationStartingEventArgs*>(
        [st](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
            if (st->is_internal_page || !args || st->cfg->server_url.empty()) {
                return S_OK;
            }
            LPWSTR uri_w = nullptr;
            if (SUCCEEDED(args->get_Uri(&uri_w)) && uri_w) {
                const std::string uri = wide_to_utf8(uri_w);
                CoTaskMemFree(uri_w);
                if (uri == "about:blank" || is_same_origin(st->cfg->server_url, uri)) {
                    return S_OK;
                }
                args->put_Cancel(TRUE);
                if (is_http_or_https_url(uri)) {
                    open_external_browser(st->hwnd, uri);
                }
            }
            return S_OK;
        });
    st->webview->add_NavigationStarting(nav_start_handler, &tok);
    nav_start_handler->Release();

    auto* nav_handler = make_handler<
        ICoreWebView2NavigationCompletedEventHandler,
        ICoreWebView2*,
        ICoreWebView2NavigationCompletedEventArgs*>(
        [st](ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
            if (st->is_internal_page || !args) {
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
                    st->is_internal_page = true;
                    std::string reason =
                        "WebView2 navigation error (" + std::to_string(static_cast<int>(status)) + ")";
                    write_smoke_marker("FAILED", reason);
                    const std::wstring html =
                        utf8_to_wide(render_offline_html(st->cfg->server_url, reason));
                    st->webview->NavigateToString(html.c_str());
                }
            }
            return S_OK;
        });
    st->webview->add_NavigationCompleted(nav_handler, &tok);
    nav_handler->Release();

    auto* new_win_handler = make_handler<
        ICoreWebView2NewWindowRequestedEventHandler,
        ICoreWebView2*,
        ICoreWebView2NewWindowRequestedEventArgs*>(
        [st](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
            if (!args) {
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
    st->webview->add_NewWindowRequested(new_win_handler, &tok);
    new_win_handler->Release();

    auto* accel_handler = make_handler<
        ICoreWebView2AcceleratorKeyPressedEventHandler,
        ICoreWebView2Controller*,
        ICoreWebView2AcceleratorKeyPressedEventArgs*>(
        [st](ICoreWebView2Controller*, ICoreWebView2AcceleratorKeyPressedEventArgs* args) -> HRESULT {
            if (!args) {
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
                    navigate_to_server(st);
                } else {
                    st->webview->Reload();
                }
            } else if (vk == VK_F12 && st->cfg->devtools) {
                args->put_Handled(TRUE);
                st->webview->OpenDevToolsWindow();
            } else if (ctrl && shift && vk == 'S') {
                args->put_Handled(TRUE);
                navigate_to_setup(st, {});
            }
            return S_OK;
        });
    st->controller->add_AcceleratorKeyPressed(accel_handler, &tok);
    accel_handler->Release();
}

void
init_webview2(std::shared_ptr<AppState> st)
{
    const std::wstring data_dir = utf8_to_wide(st->webview2_data_dir);
    auto*              env_handler = make_handler<
        ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler,
        HRESULT,
        ICoreWebView2Environment*>(
        [st](HRESULT hr, ICoreWebView2Environment* env) -> HRESULT {
            if (st->destroyed || !st->hwnd) {
                return S_OK;
            }
            if (FAILED(hr) || !env) {
                st->exit_code = 1;
                char msg[128];
                std::snprintf(msg,
                              sizeof(msg),
                              "WebView2 environment creation failed (0x%08lx)",
                              static_cast<unsigned long>(hr));
                std::fprintf(stderr, "[minefolio-desktop] %s\n", msg);
                std::fflush(stderr);
                write_smoke_marker("FAILED", msg);
                if (!is_no_dialogs_enabled()) {
                    MessageBoxW(
                        st->hwnd,
                        L"Microsoft Edge WebView2 Runtime is required.\n"
                        L"Please install the WebView2 Evergreen Runtime from Microsoft and retry.",
                        L"Minefolio Desktop",
                        MB_OK | MB_ICONERROR);
                }
                st->quitting = true;
                DestroyWindow(st->hwnd);
                return S_OK;
            }

            auto* ctrl_handler = make_handler<
                ICoreWebView2CreateCoreWebView2ControllerCompletedHandler,
                HRESULT,
                ICoreWebView2Controller*>(
                [st](HRESULT chr, ICoreWebView2Controller* controller) -> HRESULT {
                    if (st->destroyed || !st->hwnd) {
                        if (controller) {
                            controller->Close();
                        }
                        return S_OK;
                    }
                    if (FAILED(chr) || !controller) {
                        st->exit_code = 1;
                        char msg[128];
                        std::snprintf(msg,
                                      sizeof(msg),
                                      "WebView2 controller creation failed (0x%08lx)",
                                      static_cast<unsigned long>(chr));
                        std::fprintf(stderr, "[minefolio-desktop] %s\n", msg);
                        std::fflush(stderr);
                        write_smoke_marker("FAILED", msg);
                        st->quitting = true;
                        DestroyWindow(st->hwnd);
                        return S_OK;
                    }
                    st->controller = controller;
                    st->controller->AddRef();
                    if (FAILED(st->controller->get_CoreWebView2(&st->webview)) || !st->webview) {
                        st->exit_code = 1;
                        std::fprintf(stderr, "[minefolio-desktop] get_CoreWebView2 failed\n");
                        std::fflush(stderr);
                        write_smoke_marker("FAILED", "get_CoreWebView2 failed");
                        st->quitting = true;
                        DestroyWindow(st->hwnd);
                        return S_OK;
                    }

                    resize_webview(st.get());
                    attach_webview_handlers(st.get());

                    if (st->force_setup || st->cfg->server_url.empty()) {
                        navigate_to_setup(st.get(), {});
                    } else {
                        navigate_to_server(st.get());
                    }
                    return S_OK;
                });

            HRESULT c_hr = env->CreateCoreWebView2Controller(st->hwnd, ctrl_handler);
            ctrl_handler->Release();
            if (FAILED(c_hr)) {
                st->exit_code = 1;
                char msg[128];
                std::snprintf(msg,
                              sizeof(msg),
                              "CreateCoreWebView2Controller failed (0x%08lx)",
                              static_cast<unsigned long>(c_hr));
                std::fprintf(stderr, "[minefolio-desktop] %s\n", msg);
                std::fflush(stderr);
                write_smoke_marker("FAILED", msg);
                st->quitting = true;
                DestroyWindow(st->hwnd);
            }
            return S_OK;
        });

    HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
        nullptr, data_dir.empty() ? nullptr : data_dir.c_str(), nullptr, env_handler);
    env_handler->Release();
    if (FAILED(hr)) {
        st->exit_code = 1;
        char msg[128];
        std::snprintf(msg,
                      sizeof(msg),
                      "CreateCoreWebView2EnvironmentWithOptions failed (0x%08lx)",
                      static_cast<unsigned long>(hr));
        std::fprintf(stderr, "[minefolio-desktop] %s\n", msg);
        std::fflush(stderr);
        write_smoke_marker("FAILED", msg);
        if (!is_no_dialogs_enabled()) {
            MessageBoxW(
                st->hwnd,
                L"Failed to initialize WebView2 environment.\n"
                L"Ensure WebView2Loader.dll and Microsoft Edge WebView2 Runtime are installed.",
                L"Minefolio Desktop",
                MB_OK | MB_ICONERROR);
        }
        st->quitting = true;
        DestroyWindow(st->hwnd);
    }
}

LRESULT CALLBACK
wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    auto* st = reinterpret_cast<AppState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lparam);
        st = static_cast<AppState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        if (st) {
            st->hwnd = hwnd;
        }
        return TRUE;
    }

    if (!st) {
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }

    switch (msg) {
    case WM_SIZE:
        resize_webview(st);
        return 0;
    case kMsgRestoreWindow:
        restore_window(hwnd);
        return 0;
    case kMsgTrayIcon:
        if (lparam == WM_LBUTTONDBLCLK) {
            restore_window(hwnd);
        } else if (lparam == WM_RBUTTONUP || lparam == WM_CONTEXTMENU) {
            show_tray_menu(st);
        }
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wparam)) {
        case kCmdTrayShowHide:
            if (IsWindowVisible(hwnd)) {
                ShowWindow(hwnd, SW_HIDE);
            } else {
                restore_window(hwnd);
            }
            return 0;
        case kCmdTraySetup:
            restore_window(hwnd);
            navigate_to_setup(st, {});
            return 0;
        case kCmdTrayOpenBrowser:
            open_external_browser(hwnd, st->cfg->server_url);
            return 0;
        case kCmdTrayQuit:
            st->quitting = true;
            DestroyWindow(hwnd);
            return 0;
        default:
            break;
        }
        break;
    case WM_CLOSE:
        if (st->cfg->minimize_to_tray && !st->quitting && st->tray_added) {
            ShowWindow(hwnd, SW_HIDE);
            return 0;
        }
        st->quitting = true;
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        st->destroyed = true;
        save_window_geometry(st);
        remove_tray_icon(st);
        st->hwnd = nullptr;
        if (st->webview) {
            st->webview->Release();
            st->webview = nullptr;
        }
        if (st->controller) {
            st->controller->Close();
            st->controller->Release();
            st->controller = nullptr;
        }
        PostQuitMessage(st->exit_code);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

} // namespace

int
run_window(DesktopConfig&     cfg,
           const std::string& config_path,
           const std::string& webview2_data_dir,
           bool               force_setup)
{
    HANDLE mutex = CreateMutexW(nullptr, TRUE, kSingleInstanceMutex);
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(kWindowClassName, nullptr);
        if (existing) {
            PostMessageW(existing, kMsgRestoreWindow, 0, 0);
        }
        CloseHandle(mutex);
        return 0;
    }

    HINSTANCE   hinst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hinst;
    wc.hIcon = LoadIconW(hinst, MAKEINTRESOURCEW(IDI_APP_ICON));
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    wc.lpszClassName = kWindowClassName;

    if (!RegisterClassExW(&wc)) {
        if (mutex) {
            CloseHandle(mutex);
        }
        return 1;
    }

    auto st = std::make_shared<AppState>();
    st->cfg = &cfg;
    st->config_path = config_path;
    st->webview2_data_dir = webview2_data_dir;
    st->force_setup = force_setup;

    HWND hwnd = CreateWindowExW(0,
                                kWindowClassName,
                                L"Minefolio",
                                WS_OVERLAPPEDWINDOW,
                                CW_USEDEFAULT,
                                CW_USEDEFAULT,
                                cfg.window_width,
                                cfg.window_height,
                                nullptr,
                                nullptr,
                                hinst,
                                st.get());
    if (!hwnd) {
        if (mutex) {
            CloseHandle(mutex);
        }
        return 1;
    }

    if (cfg.minimize_to_tray) {
        add_tray_icon(st.get());
    }

    ShowWindow(hwnd, SW_SHOWDEFAULT);
    UpdateWindow(hwnd);
    init_webview2(st);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (mutex) {
        CloseHandle(mutex);
    }
    return static_cast<int>(msg.wParam);
}

} // namespace mf_win

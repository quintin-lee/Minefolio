#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <objbase.h>
#include <unknwn.h>
#include <shellapi.h>
#include <WebView2.h>

#include "config.h"

#include <memory>
#include <string>
#include <utility>

namespace mf_win {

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
    HWND                     hwnd = nullptr;
    ICoreWebView2Controller* controller = nullptr;
    ICoreWebView2*           webview = nullptr;
    DesktopConfig*           cfg = nullptr;
    std::string              config_path;
    std::string              webview2_data_dir;
    std::string              ipc_nonce;
    EventRegistrationToken   tok_msg{};
    EventRegistrationToken   tok_nav_start{};
    EventRegistrationToken   tok_nav_done{};
    EventRegistrationToken   tok_new_win{};
    EventRegistrationToken   tok_accel{};
    bool                     has_msg_tok = false;
    bool                     has_nav_start_tok = false;
    bool                     has_nav_done_tok = false;
    bool                     has_new_win_tok = false;
    bool                     has_accel_tok = false;
    bool                     force_setup = false;
    bool                     is_internal_page = false;
    bool                     tray_added = false;
    bool                     quitting = false;
    bool                     destroyed = false;
    int                      exit_code = 0;
};

std::wstring utf8_to_wide(const std::string& s);
std::string  wide_to_utf8(const wchar_t* s);
void         write_smoke_marker(const std::string& status, const std::string& detail);
std::string  generate_ipc_nonce();
void         navigate_to_setup(AppState* st, const std::string& notice);
void         navigate_to_server(AppState* st);
void         open_external_browser(HWND hwnd, const std::string& uri);
void         attach_webview_handlers(std::shared_ptr<AppState> st_ptr);

} // namespace mf_win

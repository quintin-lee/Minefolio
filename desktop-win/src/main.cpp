#include "config.h"
#include "window_win32.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <objbase.h>
#include <shlobj.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#ifndef MINEFOLIO_VERSION
#define MINEFOLIO_VERSION "1.6.5"
#endif

namespace {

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
get_env_utf8(const wchar_t* name)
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

void
ensure_dir_exists(const std::wstring& dir)
{
    if (!dir.empty()) {
        SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    }
}

std::string
resolve_appdata_dir()
{
    const std::string override_dir = get_env_utf8(L"MINEFOLIO_DESKTOP_DATA_DIR");
    if (!override_dir.empty()) {
        ensure_dir_exists(utf8_to_wide(override_dir));
        return override_dir;
    }
    PWSTR raw = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &raw)) && raw) {
        std::wstring base(raw);
        CoTaskMemFree(raw);
        std::wstring dir = base + L"\\Minefolio";
        ensure_dir_exists(dir);
        return wide_to_utf8(dir.c_str());
    }
    return ".";
}

void
print_help()
{
    std::printf(
        "Minefolio Windows Desktop (%s)\n"
        "\n"
        "Usage: minefolio-desktop.exe [options]\n"
        "\n"
        "Options:\n"
        "  --url <URL>          Connect directly to Minefolio server (http:// or https://)\n"
        "  --config <PATH>      Override desktop.ini configuration file path\n"
        "  --devtools           Enable Edge WebView2 DevTools (F12)\n"
        "  --minimize-to-tray   Minimize to system tray when closing the window\n"
        "  --reset-server       Open server setup page on launch\n"
        "  --version            Print version and exit\n"
        "  --help, -h           Show this help message\n",
        MINEFOLIO_VERSION);
}

} // namespace

int
wmain(int argc, wchar_t** argv)
{
    std::vector<std::string> args;
    args.reserve(argc > 1 ? static_cast<size_t>(argc - 1) : 0);
    for (int i = 1; i < argc; ++i) {
        args.push_back(wide_to_utf8(argv[i]));
    }

    mf_win::CliOptions cli;
    std::string        cli_err;
    if (!mf_win::parse_cli_args(args, cli, cli_err)) {
        std::fprintf(stderr, "Error: %s\n", cli_err.c_str());
        return 1;
    }

    if (cli.show_version) {
        std::printf("minefolio-desktop %s\n", MINEFOLIO_VERSION);
        return 0;
    }
    if (cli.show_help) {
        print_help();
        return 0;
    }

    const std::string app_dir = resolve_appdata_dir();
    const std::string wv2_dir = app_dir + "\\webview2";
    ensure_dir_exists(utf8_to_wide(wv2_dir));

    const std::string config_path =
        cli.config_path.empty() ? (app_dir + "\\desktop.ini") : cli.config_path;

    mf_win::DesktopConfig cfg;
    mf_win::load_config(config_path, cfg);

    const std::string env_url = get_env_utf8(L"MINEFOLIO_SERVER_URL");
    if (!env_url.empty()) {
        std::string norm, err;
        if (mf_win::normalize_server_url(env_url, norm, err)) {
            cfg.server_url = norm;
        }
    }
    if (!cli.url.empty()) {
        cfg.server_url = cli.url;
        mf_win::save_config(config_path, cfg);
    }
    if (cli.devtools_set) {
        cfg.devtools = cli.devtools;
    }
    if (cli.tray_set) {
        cfg.minimize_to_tray = cli.minimize_to_tray;
    }

    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(hr)) {
        std::fprintf(stderr, "CoInitializeEx failed: 0x%08lx\n", static_cast<unsigned long>(hr));
        return 1;
    }

    int rc = mf_win::run_window(cfg, config_path, wv2_dir, cli.reset_server);
    CoUninitialize();
    return rc;
}

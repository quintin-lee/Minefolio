#pragma once

#include <string>
#include <vector>

namespace mf_win {

struct DesktopConfig {
    std::string server_url;
    bool        minimize_to_tray = false;
    bool        devtools = false;
    int         window_width = 1280;
    int         window_height = 840;
};

struct CliOptions {
    std::string url;
    std::string config_path;
    bool        devtools = false;
    bool        devtools_set = false;
    bool        minimize_to_tray = false;
    bool        tray_set = false;
    bool        reset_server = false;
    bool        show_help = false;
    bool        show_version = false;
};

bool        is_http_or_https_url(const std::string& uri);
bool        normalize_server_url(const std::string& raw,
                                 std::string&       out_url,
                                 std::string&       out_err);
std::string extract_origin(const std::string& url);
bool        is_same_origin(const std::string& server_url, const std::string& target_uri);
bool        load_config(const std::string& path, DesktopConfig& cfg);
bool        save_config(const std::string& path, const DesktopConfig& cfg);
bool        parse_cli_args(const std::vector<std::string>& args,
                           CliOptions&                     out,
                           std::string&                    out_err);

} // namespace mf_win

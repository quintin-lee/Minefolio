#include "config.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace mf_win {

namespace {

std::string
trim_ascii(const std::string& s)
{
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return s.substr(start, end - start);
}

std::string
to_lower_ascii(std::string s)
{
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

bool
has_control_or_space(const std::string& s)
{
    for (unsigned char ch : s) {
        if (ch <= 0x20 || ch == 0x7f) {
            return true;
        }
    }
    return false;
}

int
clamp_int(int val, int lo, int hi)
{
    return std::max(lo, std::min(hi, val));
}

bool
parse_bool(const std::string& val)
{
    const std::string lower = to_lower_ascii(trim_ascii(val));
    return lower == "1" || lower == "true" || lower == "yes" || lower == "on";
}

} // namespace

bool
is_http_or_https_url(const std::string& uri)
{
    if (uri.empty() || has_control_or_space(uri)) {
        return false;
    }
    size_t scheme_pos = uri.find("://");
    if (scheme_pos == std::string::npos || scheme_pos == 0) {
        return false;
    }
    std::string scheme = to_lower_ascii(uri.substr(0, scheme_pos));
    if (scheme != "http" && scheme != "https") {
        return false;
    }
    std::string rest = uri.substr(scheme_pos + 3);
    if (rest.empty() || rest[0] == '/' || rest[0] == '?' || rest[0] == '#') {
        return false;
    }
    return true;
}

bool
normalize_server_url(const std::string& raw, std::string& out_url, std::string& out_err)
{
    out_url.clear();
    out_err.clear();

    std::string trimmed = trim_ascii(raw);
    if (trimmed.empty()) {
        out_err = "Server URL cannot be empty.";
        return false;
    }
    if (has_control_or_space(trimmed)) {
        out_err = "Server URL must not contain spaces or control characters.";
        return false;
    }

    size_t scheme_pos = trimmed.find("://");
    if (scheme_pos == std::string::npos) {
        out_err = "Server URL must start with http:// or https://.";
        return false;
    }

    std::string scheme = to_lower_ascii(trimmed.substr(0, scheme_pos));
    if (scheme != "http" && scheme != "https") {
        out_err = "Only http:// and https:// URLs are supported.";
        return false;
    }

    std::string rest = trimmed.substr(scheme_pos + 3);
    if (rest.empty() || rest[0] == '/') {
        out_err = "Server URL must include a valid host name or IP address.";
        return false;
    }

    size_t      auth_end = rest.find_first_of("/?#");
    std::string authority = (auth_end == std::string::npos) ? rest : rest.substr(0, auth_end);
    if (authority.empty() || authority.find('@') != std::string::npos) {
        out_err = "Server URL authority is invalid.";
        return false;
    }

    // Strip query/fragment if pasted accidentally? Keep path if subpath hosted, just trim trailing '/'.
    std::string normalized = scheme + "://" + rest;
    while (normalized.size() > scheme.size() + 3 && normalized.back() == '/') {
        normalized.pop_back();
    }

    out_url = normalized;
    return true;
}

std::string
extract_origin(const std::string& url)
{
    size_t scheme_end = url.find("://");
    if (scheme_end == std::string::npos) {
        return {};
    }
    std::string scheme = to_lower_ascii(url.substr(0, scheme_end));
    size_t      host_start = scheme_end + 3;
    size_t      path_start = url.find_first_of("/?#", host_start);
    std::string authority = (path_start == std::string::npos)
                                ? url.substr(host_start)
                                : url.substr(host_start, path_start - host_start);
    if (authority.empty()) {
        return {};
    }
    std::string lower_auth = to_lower_ascii(authority);
    if (scheme == "http" && lower_auth.size() > 3 &&
        lower_auth.compare(lower_auth.size() - 3, 3, ":80") == 0) {
        lower_auth.resize(lower_auth.size() - 3);
    } else if (scheme == "https" && lower_auth.size() > 4 &&
               lower_auth.compare(lower_auth.size() - 4, 4, ":443") == 0) {
        lower_auth.resize(lower_auth.size() - 4);
    }
    return scheme + "://" + lower_auth;
}

bool
is_same_origin(const std::string& server_url, const std::string& target_uri)
{
    std::string base_origin = extract_origin(server_url);
    std::string target_origin = extract_origin(target_uri);
    return !base_origin.empty() && base_origin == target_origin;
}

bool
load_config(const std::string& path, DesktopConfig& cfg)
{
    std::ifstream in(std::filesystem::u8path(path));
    if (!in.is_open()) {
        return false;
    }

    std::string line;
    while (std::getline(in, line)) {
        std::string clean = trim_ascii(line);
        if (clean.empty() || clean[0] == '#' || clean[0] == ';') {
            continue;
        }
        size_t eq = clean.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        std::string key = to_lower_ascii(trim_ascii(clean.substr(0, eq)));
        std::string val = trim_ascii(clean.substr(eq + 1));

        if (key == "server_url") {
            std::string normalized;
            std::string err;
            if (normalize_server_url(val, normalized, err)) {
                cfg.server_url = normalized;
            }
        } else if (key == "minimize_to_tray") {
            cfg.minimize_to_tray = parse_bool(val);
        } else if (key == "devtools") {
            cfg.devtools = parse_bool(val);
        } else if (key == "window_width") {
            char* endp = nullptr;
            long  w = std::strtol(val.c_str(), &endp, 10);
            if (endp != val.c_str()) {
                cfg.window_width = clamp_int(static_cast<int>(w), 800, 7680);
            }
        } else if (key == "window_height") {
            char* endp = nullptr;
            long  h = std::strtol(val.c_str(), &endp, 10);
            if (endp != val.c_str()) {
                cfg.window_height = clamp_int(static_cast<int>(h), 600, 4320);
            }
        }
    }

    return true;
}

bool
save_config(const std::string& path, const DesktopConfig& cfg)
{
    std::ofstream out(std::filesystem::u8path(path), std::ios::trunc);
    if (!out.is_open()) {
        return false;
    }

    out << "# Minefolio Windows Desktop configuration\n";
    out << "server_url=" << cfg.server_url << "\n";
    out << "minimize_to_tray=" << (cfg.minimize_to_tray ? "1" : "0") << "\n";
    out << "devtools=" << (cfg.devtools ? "1" : "0") << "\n";
    out << "window_width=" << clamp_int(cfg.window_width, 800, 7680) << "\n";
    out << "window_height=" << clamp_int(cfg.window_height, 600, 4320) << "\n";
    out.flush();
    return out.good();
}

bool
parse_cli_args(const std::vector<std::string>& args, CliOptions& out, std::string& out_err)
{
    out = CliOptions{};
    out_err.clear();

    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if (arg == "--help" || arg == "-h") {
            out.show_help = true;
        } else if (arg == "--version") {
            out.show_version = true;
        } else if (arg == "--devtools") {
            out.devtools = true;
            out.devtools_set = true;
        } else if (arg == "--minimize-to-tray") {
            out.minimize_to_tray = true;
            out.tray_set = true;
        } else if (arg == "--reset-server") {
            out.reset_server = true;
        } else if (arg == "--url") {
            if (i + 1 >= args.size()) {
                out_err = "--url requires a value.";
                return false;
            }
            std::string normalized;
            if (!normalize_server_url(args[++i], normalized, out_err)) {
                return false;
            }
            out.url = normalized;
        } else if (arg == "--config") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                out_err = "--config requires a file path.";
                return false;
            }
            out.config_path = args[++i];
        } else {
            out_err = "Unknown option: " + arg;
            return false;
        }
    }
    return true;
}

} // namespace mf_win

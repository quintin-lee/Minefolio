#pragma once

#include <string>

namespace mf_win {

std::string html_escape(const std::string& text);
std::string render_setup_html(const std::string& current_url, const std::string& notice);
std::string render_setup_html_with_nonce(const std::string& current_url,
                                         const std::string& notice,
                                         const std::string& ipc_nonce);
std::string render_offline_html(const std::string& failed_url, const std::string& reason);
std::string render_offline_html_with_nonce(const std::string& failed_url,
                                           const std::string& reason,
                                           const std::string& ipc_nonce);

} // namespace mf_win

#pragma once

#include "config.h"

#include <string>

namespace mf_win {

int run_window(DesktopConfig&     cfg,
               const std::string& config_path,
               const std::string& webview2_data_dir,
               bool               force_setup);

} // namespace mf_win

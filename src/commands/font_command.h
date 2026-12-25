#pragma once

/// @file font_command.h
/// @brief `reflet font bake-fmts` — native MTSDF `.bin` + `.json` to `.fmts` v1 converter.

#include <string>
#include <vector>

namespace reflet::cli {

  [[nodiscard]] int runFontBakeFmtsCommand(const std::string& bin_path,
                                           const std::string& json_path,
                                           const std::string& out_path,
                                           const std::vector<std::string>& generate_cmd);

}  // namespace reflet::cli

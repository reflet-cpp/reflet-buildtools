#pragma once

/// @file pack_command.h
/// @brief `reflet pack` — builds signed `.fpak` v1 bundles via the standalone `fpak` library.

#include <string>
#include <vector>

namespace reflet::cli {

  struct PackOptions {
    std::string out_path{};
    std::string hmac_key{};
    std::string ed25519_key{};
    std::string compression{"none"};  // none | zstd | lzma | auto
    bool no_sign{false};
    bool preserve_dirs{false};
    bool verbose{false};
    std::vector<std::string> excludes{};
    std::vector<std::string> shader_dirs{};
    std::vector<std::string> shader_files{};
    std::vector<std::string> font_dirs{};
    std::vector<std::string> font_files{};
    std::vector<std::string> asset_dirs{};
    std::vector<std::string> asset_files{};
    std::vector<std::string> pipeline_dirs{};
    std::vector<std::string> pipeline_files{};
  };

  [[nodiscard]] int runPackCommand(const PackOptions& opts);

}  // namespace reflet::cli

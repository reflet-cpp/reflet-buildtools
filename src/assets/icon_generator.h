#pragma once

/// @file icon_generator.h
/// @brief Cross-platform app icon generator (`android`, `windows`, `macos`, `linux`, `web`).

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace reflet::cli {

  struct IconGenOptions {
    std::filesystem::path project_dir{"."};
    std::filesystem::path source_png{};
    std::filesystem::path monochrome_png{};
    std::string background_hex{"#1E293B"};
    std::string app_name{"Reflet App"};
    std::string slug{"reflet_app"};
    std::string theme_color{"#0f172a"};
    std::vector<std::string> platforms{};
  };

  struct IconGenResult {
    std::vector<std::string> generated_files{};
  };

  /// @brief Generates multi-platform launcher icons, adaptive Android icons, `.ico`, `.icns`, hicolor PNGs, and PWA
  /// assets.
  [[nodiscard]] bool generateAppIcons(const IconGenOptions& opts, IconGenResult& result, std::string& err_out);

}  // namespace reflet::cli

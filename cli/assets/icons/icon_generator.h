#pragma once

/// @file icon_generator.h
/// @brief Cross-platform app icon generator (`android`, `windows`, `macos`, `linux`, `web`) with native SVG and
/// built-in default Mid Gray Duo Reflet icon support.

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace reflet::cli {

  struct IconGenOptions {
    std::filesystem::path project_dir{"."};
    std::filesystem::path source_png{};       // .svg, .png, or .jpg; empty = built-in default Reflet icon.
    std::filesystem::path foreground_path{};  // Optional separate .svg, .png, or .jpg adaptive foreground layer.
    std::string background{};                 // #RRGGBB hex color OR path to .svg/.png/.jpg (empty -> background_hex).
    std::filesystem::path monochrome_png{};   // Optional separate .svg, .png, or .jpg Android 13+ monochrome layer.
    std::string background_hex{"#DCE1E9"};    // Default Mid Gray Duo background (and legacy fallback).
    std::string app_name{"Reflet App"};
    std::string slug{"reflet_app"};
    std::string theme_color{"#DCE1E9"};
    bool adaptive{true};
    std::vector<std::string> platforms{};
  };

  struct IconGenResult {
    std::vector<std::string> generated_files{};
  };

  /// @brief Returns the embedded default Reflet icon SVG (`reflet_default_icon.svg`, etc.) by filename.
  [[nodiscard]] std::string loadEmbeddedDefaultIconSvg(const char* name);

  /// @brief Generates multi-platform launcher icons, adaptive Android VectorDrawable/PNG icons, `.ico`, `.icns`,
  /// hicolor SVGs/PNGs, and PWA assets.
  [[nodiscard]] bool generateAppIcons(const IconGenOptions& opts, IconGenResult& result, std::string& err_out);

}  // namespace reflet::cli

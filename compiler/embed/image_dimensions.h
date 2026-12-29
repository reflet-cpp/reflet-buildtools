#pragma once

/// @file image_dimensions.h
/// @brief Fast header-only binary/SVG dimension parser for SVG, PNG, GIF, BMP, WebP, and JPEG.

#include <cstdint>
#include <filesystem>

namespace reflet::compiler {

  struct ImageDimensions {
    uint32_t width{24};
    uint32_t height{24};
  };

  /// @brief Extracts intrinsic pixel dimensions (falls back to 24x24 on unrecognized/malformed headers).
  [[nodiscard]] ImageDimensions extractImageDimensions(const std::filesystem::path& file_path) noexcept;

}  // namespace reflet::compiler

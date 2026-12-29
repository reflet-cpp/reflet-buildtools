#pragma once

/// @file fmts_baker.h
/// @brief `msdf-atlas-gen` `.bin` + `.json` -> `.fmts` v1 serializer backed by pure `fmts` and `nlohmann/json`.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace reflet::compiler {

  struct FmtsBuildStats {
    uint16_t width{0};
    uint16_t height{0};
    float pxrange{0.0f};
    uint32_t glyph_count{0};
    std::size_t pixel_bytes{0};
  };

  /// @brief Converts raw RGBA8 atlas bytes and `msdf-atlas-gen` JSON metadata into `.fmts` v1 binary format.
  [[nodiscard]] bool encodeFmtsFromMemory(std::span<const uint8_t> raw_rgba,
                                          std::string_view json_text,
                                          std::vector<uint8_t>& out_fmts,
                                          FmtsBuildStats& stats_out,
                                          std::string& err_out);

  /// @brief Returns true if `msdf-atlas-gen` output indicates partial glyph loading or missing codepoints.
  [[nodiscard]] bool generatorOutputHasMissingGlyphs(std::string_view text);

  /// @brief Executes optional `msdf-atlas-gen` generator command and bakes `.bin` + `.json` into `.fmts` v1.
  [[nodiscard]] int runFmtsBakeCommand(const std::string& bin_path,
                                       const std::string& json_path,
                                       const std::string& out_path,
                                       const std::vector<std::string>& generate_cmd);

}  // namespace reflet::compiler

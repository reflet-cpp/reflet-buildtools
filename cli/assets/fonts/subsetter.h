#pragma once

/// @file subsetter.h
/// @brief Font subsetter wrapper (`hb-subset` -> `pyftsubset` -> OS install error or `--allow-unstripped` copy).

#include "cli/base/cli_context.h"

#include <filesystem>
#include <string_view>

namespace reflet::cli {

  struct SubsetterTool {
    std::string kind;
    std::filesystem::path path;

    [[nodiscard]] bool valid() const noexcept {
      return !path.empty();
    }
  };

  /// @brief Discovers `hb-subset` (preferred) or `pyftsubset` fallback.
  [[nodiscard]] SubsetterTool findFontSubsetter(const CliContext& ctx) noexcept;

  /// @brief Subsets @p font_in to @p font_out using @p tool and Unicode CSV.
  [[nodiscard]] bool runFontSubsetter(const SubsetterTool& tool,
                                      const std::filesystem::path& font_in,
                                      const std::filesystem::path& font_out,
                                      std::string_view unicodes_csv,
                                      std::string_view variations);

  /// @brief Prints a before/after file size reduction summary line.
  void printSubsetSizeDelta(const char* label, const std::filesystem::path& src, const std::filesystem::path& dst);

  /// @brief Prints OS-specific instructions when neither subsetter is available.
  void printMissingSubsetterError();

}  // namespace reflet::cli

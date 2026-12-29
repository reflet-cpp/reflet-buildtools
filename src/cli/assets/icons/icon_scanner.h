#pragma once

/// @file icon_scanner.h
/// @brief Scans C++ sources for `MaterialIcon::*` and `materialIconFromName("...")` references.

#include <cstdint>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace reflet::cli {

  struct IconTables {
    std::map<std::string, uint32_t> enum_to_cp;
    std::map<std::string, uint32_t> snake_to_cp;
    std::map<std::string, std::string> snake_to_enum;
  };

  struct IconScanResult {
    std::map<std::string, uint32_t> used;
    std::set<std::string> unresolved;
  };

  /// @brief Loads icon codepoints from `material_icons.h` and/or an optional `.codepoints` file.
  void loadMaterialIconTables(const std::filesystem::path& header_path,
                              const std::filesystem::path& codepoints_path,
                              IconTables& tables);

  /// @brief Scans C++ source text for icon references.
  void scanSourceForIcons(std::string_view text, const IconTables& tables, IconScanResult& result);

  /// @brief Recursively scans files/directories for icon references.
  IconScanResult scanPathsForIcons(const std::vector<std::string>& src_paths,
                                   const IconTables& tables,
                                   std::string_view extra_icons_csv);

  /// @brief Converts `snake_case` to `PascalCase`.
  [[nodiscard]] std::string snakeToPascal(std::string_view name);

  /// @brief Normalizes Unicode ranges (`U+0020-007E,U+00A0`) to subsetter CSV (`0020-007E,00A0`).
  [[nodiscard]] bool parseUnicodeRanges(std::string_view spec, std::string& out_csv, std::string& err_out);

  /// @brief Generates `reflet_used_icons.h` with `constexpr` arrays of used icons and codepoints.
  [[nodiscard]] bool emitUsedIconsHeader(const std::filesystem::path& out_path,
                                         const std::map<std::string, uint32_t>& used);

}  // namespace reflet::cli

#pragma once

/// @file kit_manifest.h
/// @brief Parser and CMake/TOML helpers for `reflet-kit.toml` (schema v1) and custom/unofficial kits.

#include "cli/base/cli_context.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace reflet::cli {

  struct KitManifest {
    int schema{1};
    std::string id;
    std::string name;
    std::string version;
    std::string kind{"external"};
    std::string description;
    std::string repo;
    std::string cmake_target;
    std::string cmake_package;
    std::string headers_prefix;
    std::string upstream;
    uint32_t min_reflet_abi{1u};
    std::vector<std::string> depends;
    std::filesystem::path root_dir;
  };

  struct CustomKitEntry {
    std::string id;
    std::string source{"local"};  // "local" | "git" | "submodule"
    std::string path;             // local or submodule relative/abs path
    std::string repo;             // git URL for "git" / "submodule"
    std::string ref;              // optional branch/tag/sha
    std::string cmake_target;
    std::string cmake_package;
    std::string headers_prefix;
    std::string version;
  };

  /// @brief Parses `<dir>/reflet-kit.toml` (schema v1) if present.
  [[nodiscard]] bool loadKitManifest(const std::filesystem::path& kit_dir, KitManifest& out, std::string& err_out);

  /// @brief Infers `id` and `cmake_target` by inspecting `<dir>/CMakeLists.txt` when no `reflet-kit.toml` exists.
  [[nodiscard]] bool inferKitFromCMake(const std::filesystem::path& kit_dir,
                                       std::string_view id_override,
                                       std::string_view target_override,
                                       KitManifest& out,
                                       std::string& err_out);

  /// @brief Loads `[[kits.custom]]` entries from a parsed `reflet.toml`.
  [[nodiscard]] std::vector<CustomKitEntry> loadCustomKitsFromToml(const toml::table& doc);

  /// @brief Loads `registries = [...]` URLs/paths from a parsed `reflet.toml`.
  [[nodiscard]] std::vector<std::string> loadRegistriesFromToml(const toml::table& doc);

  /// @brief Returns true if @p spec looks like a git URL or SSH clone spec.
  [[nodiscard]] bool isGitUrl(std::string_view spec) noexcept;

  /// @brief Returns true if @p spec looks like an explicit filesystem path.
  [[nodiscard]] bool isPathLike(std::string_view spec) noexcept;

  /// @brief Generates `reflet.kits.cmake` beside `reflet.toml`, collecting kit dirs into `REFLET_EXTRA_KITS`
  ///        and exporting `INTERFACE` target `reflet_project_kits` linking all active kit targets.
  [[nodiscard]] bool syncKitsCmakeFile(const CliContext& ctx,
                                       const std::filesystem::path& toml_path,
                                       const std::filesystem::path& out_path,
                                       std::string& err_out);

  /// @brief Rewrites `reflet.toml` replacing `[[kits.custom]]` entries cleanly while preserving other sections.
  [[nodiscard]] bool upsertCustomKitInToml(const std::filesystem::path& toml_path,
                                           const CustomKitEntry& entry,
                                           std::string& err_out);

  /// @brief Removes a kit from `[[kits.custom]]` and/or `[kits].enabled` in `reflet.toml`.
  [[nodiscard]] bool removeKitFromToml(const std::filesystem::path& toml_path,
                                       std::string_view kit_id,
                                       std::optional<CustomKitEntry>& removed_custom_out,
                                       bool& removed_any_out,
                                       std::string& err_out);

}  // namespace reflet::cli

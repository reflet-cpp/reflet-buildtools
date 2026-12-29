#pragma once

/// @file registry.h
/// @brief Dynamic GitHub Org kit registry loader, updater, and sibling kit resolver.

#include "cli/base/cli_context.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace reflet::cli {

  inline constexpr std::string_view kDefaultRegistryUrl =
      "https://raw.githubusercontent.com/reflet-cpp/reflet-registry/main/kits.json";

  struct KitRegistryEntry {
    std::string id;
    std::string kind;  // "external" or "builtin"
    std::string repo;
    std::string sibling_dir;
    std::string cmake_package;
    std::string cmake_target;
    std::string version;
    std::string upstream_manifest;
    uint32_t min_reflet_abi{1u};
    std::string description;
  };

  struct KitRegistry {
    int schema_version{0};
    std::string organization;
    std::string registry_url;
    std::filesystem::path source_path;
    std::vector<KitRegistryEntry> kits;

    [[nodiscard]] const KitRegistryEntry* find(std::string_view id) const noexcept;
  };

  struct ResolvedKitPaths {
    std::filesystem::path repo_root;  // e.g. ../reflet-material or <reflet_root>
    std::filesystem::path
        kit_dir;  // e.g. ../reflet-material/reflet_kits/material or <reflet_root>/reflet_kits/material
    std::filesystem::path manifest_path;  // e.g. ../reflet-material/upstream.json or <kit_dir>/upstream.json
    bool is_external_sibling{false};
  };

  /// @brief Loads the kit registry from:
  ///        1. `$REFLET_REGISTRY_FILE`
  ///        2. `cacheDir() / "registry" / "kits.json"`
  ///        3. Sibling `../reflet-registry/kits.json` (probed relative to cwd, reflet root, and exe repo root)
  [[nodiscard]] bool loadKitRegistry(const CliContext& ctx, KitRegistry& out, std::string& err_out);

  /// @brief Fetches `kits.json` from `url_override` / `$REFLET_REGISTRY_URL` / `kDefaultRegistryUrl`,
  ///        validates Schema v1 via `nlohmann/json`, and atomically writes `cacheDir() / "registry" / "kits.json"`.
  [[nodiscard]] bool updateKitRegistry(const CliContext& ctx, std::string_view url_override, std::string& err_out);

  /// @brief Resolves a kit's local directory and `upstream.json` manifest (sibling repo first, then in-tree).
  [[nodiscard]] std::optional<ResolvedKitPaths> resolveKitSource(const CliContext& ctx, std::string_view kit_id);

}  // namespace reflet::cli

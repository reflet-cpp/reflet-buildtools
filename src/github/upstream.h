#pragma once

/// @file upstream.h
/// @brief Native `upstream.json` Schema v2 operations powered by `nlohmann/json` (zero Python).

#include "base/cli_context.h"

#include <filesystem>
#include <string>
#include <string_view>

namespace reflet::cli {

  /// @brief Prints track status from `<kit_root>/upstream.json`.
  [[nodiscard]] int upstreamStatus(const CliContext& ctx, std::string_view kit);

  /// @brief Verifies `.h`/`.cpp` coverage against `tracks[].mappings` and `reflet_only`.
  [[nodiscard]] int upstreamVerifyMap(const CliContext& ctx, std::string_view kit);

  /// @brief Prints `sync_history` entries from `upstream.json`.
  [[nodiscard]] int upstreamHistory(const CliContext& ctx, std::string_view kit);

  /// @brief Checks upstream remote branch heads via `git ls-remote` (non-interactive).
  [[nodiscard]] int upstreamCheck(const CliContext& ctx, std::string_view kit);

  /// @brief Generates (or checks with `--check`) the compile-time `*_upstream.h` header from `upstream.json`.
  [[nodiscard]] int upstreamGenerate(const CliContext& ctx, std::string_view kit, bool check_only);

  /// @brief Computes an upstream sync plan comparing remote head against pinned `commit_sha` via GitHub Compare API.
  [[nodiscard]] int upstreamPlan(const CliContext& ctx,
                                 std::string_view kit,
                                 std::string_view track_filter,
                                 bool json_out);

  /// @brief Downloads pinned track assets and prunes stale files tracked in `.reflet_assets.lock.json`.
  [[nodiscard]] int upstreamFetchAssets(const CliContext& ctx,
                                        std::string_view kit,
                                        const std::filesystem::path& out_dir,
                                        std::string_view track_filter,
                                        bool force,
                                        bool keep_old);

  /// @brief Cleans stale lockfile-tracked assets no longer listed in `upstream.json`.
  [[nodiscard]] int upstreamCleanAssets(const CliContext& ctx, const std::filesystem::path& assets_dir);

}  // namespace reflet::cli

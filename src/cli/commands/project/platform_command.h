#pragma once

/// @file platform_command.h
/// @brief `reflet platform <list|add|update|remove>` — manage target platform folders and `reflet.toml`.

#include "cli/core/cli_context.h"

#include <string_view>

namespace reflet::cli {

  [[nodiscard]] int runPlatformListCommand(std::string_view toml_file);
  [[nodiscard]] int runPlatformAddCommand(const CliContext& ctx,
                                          std::string_view platform_spec,
                                          std::string_view toml_file);
  [[nodiscard]] int runPlatformRemoveCommand(std::string_view platform, bool delete_files, std::string_view toml_file);
  [[nodiscard]] int runPlatformUpdateCommand(const CliContext& ctx,
                                             std::string_view platform_spec,
                                             std::string_view toml_file,
                                             bool force = false,
                                             bool dry_run = false);

  struct ProjectSetOptions {
    std::string file{"reflet.toml"};
    std::string name{};
    std::string org{};
    std::string app_id{};
    std::string version{};
    int version_code{0};
  };

  /// @brief Updates project identity fields in `reflet.toml`, syncs CMake bootstrap and all platform identities.
  [[nodiscard]] int runProjectSetCommand(const CliContext& ctx, const ProjectSetOptions& opts);

}  // namespace reflet::cli

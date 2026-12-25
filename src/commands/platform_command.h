#pragma once

/// @file platform_command.h
/// @brief `reflet platform <list|add|update|remove>` — manage target platform folders and `reflet.toml`.

#include "base/cli_context.h"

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

}  // namespace reflet::cli

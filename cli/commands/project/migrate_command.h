#pragma once

/// @file migrate_command.h
/// @brief `reflet migrate` — inspects and migrates `reflet.toml` across schema versions.

#include "cli/base/cli_context.h"

#include <filesystem>

namespace reflet::cli {

  struct MigrateOptions {
    std::filesystem::path toml_path{"reflet.toml"};
    bool dry_run{false};
    int target_version{0};  ///< 0 means latest (`kCurrentProjectSchemaVersion`).
  };

  [[nodiscard]] int runMigrateCommand(const CliContext& ctx, const MigrateOptions& opts);

}  // namespace reflet::cli

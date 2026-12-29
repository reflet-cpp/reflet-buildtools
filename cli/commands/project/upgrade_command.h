#pragma once

/// @file upgrade_command.h
/// @brief `reflet upgrade` — upgrades project schema, engine pin, kits, tools, and platform scaffolds.

#include "cli/base/cli_context.h"

#include <filesystem>
#include <string>

namespace reflet::cli {

  struct UpgradeOptions {
    std::filesystem::path toml_path{"reflet.toml"};
    std::string engine_version{};
    bool kits{false};
    bool tools{false};
    bool platforms{false};
    bool dry_run{false};
    bool offline{false};
  };

  [[nodiscard]] int runUpgradeCommand(const CliContext& ctx, const UpgradeOptions& opts);

}  // namespace reflet::cli

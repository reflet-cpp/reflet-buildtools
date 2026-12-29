#pragma once

/// @file build_command.h
/// @brief `reflet build [--preset <name>] [--strip] [--pack]`.

#include "cli/base/cli_context.h"

#include <string>
#include <vector>

namespace reflet::cli {

  struct BuildOptions {
    std::string preset{};
    std::string platform{"host"};
    std::string config_file{"reflet.toml"};
    std::string device{};
    int port{8080};
    bool strip{false};
    bool pack{false};
    bool bundle{false};
  };

  /// @brief Auto-generates app icons if `[icons]` (or legacy `[assets.icon]`) is set and `.reflet/icon-cache.json` is
  /// stale.
  [[nodiscard]] bool ensureIconsUpToDate(const CliContext& ctx,
                                         const std::filesystem::path& toml_path,
                                         bool& regenerated_out,
                                         std::string& err_out);

  [[nodiscard]] int runBuildCommand(const CliContext& ctx, const BuildOptions& opts);
  [[nodiscard]] int runRunCommand(const CliContext& ctx,
                                  const BuildOptions& opts,
                                  const std::vector<std::string>& app_args);

}  // namespace reflet::cli

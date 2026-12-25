#pragma once

/// @file build_command.h
/// @brief `reflet build [--preset <name>] [--strip] [--pack]`.

#include "base/cli_context.h"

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
  };

  [[nodiscard]] int runBuildCommand(const CliContext& ctx, const BuildOptions& opts);
  [[nodiscard]] int runRunCommand(const CliContext& ctx,
                                  const BuildOptions& opts,
                                  const std::vector<std::string>& app_args);

}  // namespace reflet::cli

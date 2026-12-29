#pragma once

/// @file package_command.h
/// @brief `reflet package` distribution bundler (`aab`, `apk`, `appimage`, `deb`, `rpm`, `tar`, `nsis`, `zip`, `dmg`,
/// `web`).

#include "cli/core/cli_context.h"

#include <string>

namespace reflet::cli {

  struct PackageOptions {
    std::string platform{"host"};
    std::string format{"auto"};
    std::string preset{"release"};
    std::string out_dir{"dist"};
    std::string config_file{"reflet.toml"};
    std::string sign_identity{};
    bool skip_build{false};
  };

  [[nodiscard]] int runPackageCommand(const CliContext& ctx, const PackageOptions& opts);

}  // namespace reflet::cli

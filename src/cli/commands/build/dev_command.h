#pragma once

/// @file dev_command.h
/// @brief `reflet devices`, `reflet logs`, `reflet clean`, `reflet test` command handlers.

#include "cli/core/cli_context.h"

#include <string>

namespace reflet::cli {

  struct LogsOptions {
    std::string device{};
    std::string tag{};
    std::string config_file{"reflet.toml"};
    bool clear{false};
  };

  struct TestOptions {
    std::string preset{};
    std::string filter{};
  };

  [[nodiscard]] int runDevicesCommand(const CliContext& ctx, bool json_out);
  [[nodiscard]] int runLogsCommand(const CliContext& ctx, const LogsOptions& opts);
  [[nodiscard]] int runCleanCommand(bool clean_all);
  [[nodiscard]] int runTestCommand(const CliContext& ctx, const TestOptions& opts);

}  // namespace reflet::cli

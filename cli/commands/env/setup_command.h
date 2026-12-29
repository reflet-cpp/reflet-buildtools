#pragma once

/// @file setup_command.h
/// @brief `reflet setup [--tool hb-subset|shaderc|msdf-atlas-gen|gradle|emsdk|android|all] [--check] [--update]`.

#include "cli/base/cli_context.h"

#include <string_view>

namespace reflet::cli {

  [[nodiscard]] int runSetupCommand(const CliContext& ctx,
                                    std::string_view tool_filter,
                                    bool check_only,
                                    bool force_update = false);

}  // namespace reflet::cli

#pragma once

/// @file setup_command.h
/// @brief `reflet setup [--tool hb-subset|shaderc|msdf-atlas-gen|all] [--check]`.

#include "base/cli_context.h"

#include <string_view>

namespace reflet::cli {

  [[nodiscard]] int runSetupCommand(const CliContext& ctx, std::string_view tool_filter, bool check_only);

}  // namespace reflet::cli

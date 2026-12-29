#pragma once

/// @file doctor_command.h
/// @brief `reflet doctor [-v] [--json]` — Flutter-style grouped environment checks.

#include "cli/core/cli_context.h"

namespace reflet::cli {

  [[nodiscard]] int runDoctorCommand(const CliContext& ctx, bool verbose, bool json_mode);

}  // namespace reflet::cli

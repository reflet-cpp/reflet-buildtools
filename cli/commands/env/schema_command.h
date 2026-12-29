#pragma once

/// @file schema_command.h
/// @brief `reflet schema list` and `reflet schema print <name>` commands.

#include <string_view>

namespace reflet::cli {

  int runSchemaListCommand(bool as_json = false);
  int runSchemaPrintCommand(std::string_view name);

}  // namespace reflet::cli

#pragma once

/// @file platform_command.h
/// @brief `reflet platform <list|add|remove>` — manage target platform folders and `reflet.toml`.

#include <string_view>

namespace reflet::cli {

  [[nodiscard]] int runPlatformListCommand(std::string_view toml_file);
  [[nodiscard]] int runPlatformAddCommand(std::string_view platform_spec, std::string_view toml_file);
  [[nodiscard]] int runPlatformRemoveCommand(std::string_view platform, bool delete_files, std::string_view toml_file);

}  // namespace reflet::cli

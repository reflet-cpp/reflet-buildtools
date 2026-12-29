#pragma once

/// @file config_command.h
/// @brief `reflet config sync` — parses `reflet.toml` via real `toml++` and emits flag-free `reflet.config.cmake`.

#include <filesystem>
#include <string>

namespace reflet::cli {

  /// @brief Generates a flag-free `reflet.config.cmake` from `reflet.toml`.
  [[nodiscard]] bool syncConfigFile(const std::filesystem::path& toml_path,
                                    const std::filesystem::path& out_path,
                                    std::string& err_out);

  /// @brief Generates `reflet.deps.cmake` (`reflet_project_deps` target) from `[[dependencies]]` in `reflet.toml`.
  [[nodiscard]] bool syncDepsCmakeFile(const std::filesystem::path& toml_path,
                                       const std::filesystem::path& out_path,
                                       std::string& err_out);

  [[nodiscard]] int runConfigSyncCommand(const std::filesystem::path& toml_path, const std::filesystem::path& out_path);

}  // namespace reflet::cli

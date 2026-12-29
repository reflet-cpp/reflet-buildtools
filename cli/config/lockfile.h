#pragma once

/// @file lockfile.h
/// @brief Deterministic `reflet.lock` generator recording resolved engine, kit, dependency, and tool versions.

#include "cli/base/cli_context.h"

#include <filesystem>
#include <string>
#include <toml++/toml.hpp>

namespace reflet::cli {

  inline constexpr std::string_view kProjectLockfileName = "reflet.lock";

  /// @brief Writes `<project_dir>/reflet.lock` deterministically from `reflet.toml` and resolved tool/engine metadata.
  [[nodiscard]] bool writeProjectLockfile(const CliContext& ctx,
                                          const std::filesystem::path& toml_path,
                                          std::string& err_out);

  /// @brief Returns the lockfile path sibling to @p toml_path.
  [[nodiscard]] std::filesystem::path projectLockfilePath(const std::filesystem::path& toml_path);

}  // namespace reflet::cli

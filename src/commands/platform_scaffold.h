#pragma once

/// @file platform_scaffold.h
/// @brief Template-driven multiplatform project scaffolding (`android`, `macos`, `windows`, `linux`, `web`).

#include "templates/scaffold_guard.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace reflet::cli {

  struct PlatformScaffoldOptions {
    std::string name{};
    std::string org{"com.example"};
    bool ota{false};
    std::string gradle_version{};
    std::string gradle_download_url{};
    std::string agp_version{};
    std::string kotlin_version{};
  };

  /// @brief Expands comma-separated platform names (`desktop`, `mobile`, `all` aliases supported).
  [[nodiscard]] bool parsePlatformList(std::string_view spec, std::vector<std::string>& out, std::string& err_out);

  /// @brief Returns the normalized host platform name (`linux`, `windows`, `macos`).
  [[nodiscard]] std::string defaultHostPlatform();

  /// @brief Normalizes a project name into a lowercase identifier slug (`[a-z0-9_]`).
  [[nodiscard]] std::string projectSlug(std::string_view name);

  /// @brief Generates or non-destructively updates platform folder files using `.inja` templates and `ScaffoldLock`.
  [[nodiscard]] bool scaffoldPlatform(const std::filesystem::path& project_dir,
                                      std::string_view platform,
                                      const PlatformScaffoldOptions& opts,
                                      ScaffoldLock& lock,
                                      const ScaffoldWriteOptions& write_opts,
                                      ScaffoldReport& report,
                                      std::string& err_out);

  /// @brief Removes the platform directory (and `src/android_bridge.cpp` for `android`).
  [[nodiscard]] bool removePlatformFiles(const std::filesystem::path& project_dir,
                                         std::string_view platform,
                                         std::string& err_out);

  /// @brief Returns the primary directory/folder name for a platform.
  [[nodiscard]] std::string_view platformFolderName(std::string_view platform) noexcept;

}  // namespace reflet::cli

#pragma once

/// @file toolchain_versions.h
/// @brief Catalog-driven toolchain endpoint loader and dynamic version resolution (24h cache).

#include "cli/base/cli_context.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace reflet::cli {

  struct ToolchainToolEntry {
    std::string id{};
    std::string version{};
    std::string archive_format{"raw"};  ///< "raw", "tar.gz", "zip", or "platform_archive"
    std::string asset_template{};
    std::string install_layout{"bin"};  ///< "bin" or "versioned_tools"
    std::string purpose{};
    std::string release_url{};
    std::string download_base{};
    std::string hint_linux{};
    std::string hint_macos{};
    std::string hint_windows{};
  };

  struct EngineVersionsInfo {
    std::string engine_version{};
    std::string engine_suffix{};
    std::string engine_full{};
    std::string engine_tag{};
    std::string android_group{"io.github.reflet-cpp"};
    std::string android_plugin_id{"io.github.reflet-cpp.android"};
    std::string android_version{};
    std::string refletc_version{};
    std::string keepsync_version{};
  };

  struct ToolchainCatalog {
    int schema_version{1};
    std::string engine_repo{};
    std::string engine_version{};
    std::string engine_tag{};
    std::vector<ToolchainToolEntry> tools{};
    std::string gradle_current_api{};
    std::string gradle_dist_template{};
    std::string agp_maven_metadata{};
    std::string kotlin_maven_metadata{};
    std::string emsdk_git_repo{};
    std::string source{};  ///< "env", "config", "sibling", "cache", or "remote"

    [[nodiscard]] const ToolchainToolEntry* findTool(std::string_view id) const noexcept {
      for (const auto& t : tools) {
        if (t.id == id) {
          return &t;
        }
      }
      return nullptr;
    }
  };

  struct AndroidToolchainVersions {
    std::string gradle_version{};
    std::string gradle_download_url{};
    std::string agp_version{};
    std::string kotlin_version{};
    std::string source{};  ///< "live", "cache", or "installed"
  };

  struct AndroidSdkPackages {
    std::string platform_pkg{};     ///< e.g. "platforms;android-36"
    std::string build_tools_pkg{};  ///< e.g. "build-tools;37.0.0"
    std::string cmake_pkg{};        ///< e.g. "cmake;3.22.1"
    std::string ndk_pkg{};          ///< e.g. "ndk;30.0.16248370"
  };

  /// @brief Loads `toolchains.json` from env override, user config, sibling `reflet-registry`, cache, or remote URL.
  [[nodiscard]] bool loadToolchainCatalog(const CliContext& ctx,
                                          ToolchainCatalog& out_catalog,
                                          bool force_refresh = false);

  /// @brief Loads `<reflet_root>/versions.json` (single source of truth) if present.
  [[nodiscard]] bool loadEngineVersionsJson(const std::filesystem::path& reflet_root, EngineVersionsInfo& out_info);

  /// @brief Resolves latest stable Gradle, AGP, and Kotlin versions (live APIs -> 24h cache -> installed fallback).
  [[nodiscard]] AndroidToolchainVersions resolveAndroidToolchainVersions(const CliContext& ctx,
                                                                         bool force_refresh = false);

  /// @brief Resolves latest stable Gradle distribution version and URL using the toolchain catalog.
  [[nodiscard]] bool resolveLatestGradleVersion(const CliContext& ctx,
                                                std::string& out_version,
                                                std::string& out_download_url,
                                                bool force_refresh = false);

  /// @brief Resolves the highest numeric semver `<version>` from a Maven `maven-metadata.xml` endpoint.
  [[nodiscard]] std::string resolveLatestMavenStable(const CliContext& ctx, std::string_view metadata_url);

  /// @brief Parses `sdkmanager --list` output to pick the latest stable platform, build-tools, cmake, and ndk.
  [[nodiscard]] AndroidSdkPackages resolveLatestAndroidSdkPackages(const CliContext& ctx, std::string_view sdk_dir);

  /// @brief Extracts numeric major version from a semver string (e.g. "9.5.3" -> 9). Returns 0 on failure.
  [[nodiscard]] int semverMajor(std::string_view version) noexcept;

  /// @brief Compares two numeric dotted version strings (`a < b` -> -1, `a == b` -> 0, `a > b` -> 1).
  [[nodiscard]] int compareDottedVersion(std::string_view a, std::string_view b) noexcept;

  /// @brief Returns the highest installed `gradle-<ver>` version found in `<cache>/reflet/tools`, or empty string.
  [[nodiscard]] std::string findInstalledGradleVersion();

  /// @brief Reads `distributionUrl` version from `android/gradle/wrapper/gradle-wrapper.properties`, if present.
  [[nodiscard]] std::string readGradleWrapperVersion(const std::filesystem::path& android_dir);

}  // namespace reflet::cli

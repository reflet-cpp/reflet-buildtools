#pragma once

/// @file platform_scaffold.h
/// @brief Template-driven multiplatform project scaffolding & identity sync (`android`, `macos`, `windows`, `linux`,
/// `web`).

#include "cli/base/cli_context.h"
#include "cli/templates/scaffold_guard.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace reflet::cli {

  struct ShortcutItem {
    std::string id{};
    std::string short_label{};
    std::string long_label{};
    std::string route{};
    std::string icon{};
  };

  struct PlatformScaffoldOptions {
    std::string name{};
    std::string cmake_target{};
    std::string org{"com.example"};
    std::string app_id{};
    std::string version{"0.1.0"};
    int version_code{1};
    bool ota{false};
    bool shader_auto_prune{false};
    std::string toolchain_storage{"global"};
    std::string toolchain_cache_dir{".reflet"};
    std::string android_activity_class{"dev/reflet/runtime/RefletActivity"};
    std::string reflet_android_gradle_plugin_dir{};
    std::string gradle_version{};
    std::string gradle_download_url{};
    std::string agp_version{};
    std::string kotlin_version{};
    int android_min_sdk{24};
    int android_compile_sdk_override{0};
    int android_target_sdk_override{0};
    std::vector<std::string> android_abis{};
    std::vector<std::string> android_permissions{};
    std::string android_orientation{};
    bool android_predictive_back{true};
    bool android_supports_pip{true};
    std::vector<ShortcutItem> shortcuts{};
    std::string android_sign_store_file{};
    std::string android_sign_store_password{};
    std::string android_sign_key_alias{};
    std::string android_sign_key_password{};
    std::string reflet_version{"2026.0.2-alpha.1"};
    std::string reflet_android_runtime_dir{};

    std::string win_company{};
    std::string win_copyright{};
    std::string win_description{};
    std::string win_dpi_awareness{"PerMonitorV2"};
    std::string win_uac_level{"asInvoker"};

    std::string macos_category{};
    std::string macos_min_version{"12.0"};
    std::string macos_copyright{};
    std::string macos_camera_usage{};
    std::string macos_microphone_usage{};

    std::string linux_categories{"Graphics;Utility;"};
    std::string linux_comment{};
    bool linux_terminal{false};
    std::string linux_wm_class{};
    std::string linux_icon{};

    std::string web_title{};
    std::string web_theme_color{"#0f172a"};
    std::string web_bg_color{"#0f172a"};
    std::string web_canvas_id{"canvas"};
    bool web_pwa{false};
    bool web_pwa_explicit{false};
  };

  /// @brief Expands comma-separated platform names (`desktop`, `mobile`, `all` aliases supported).
  [[nodiscard]] bool parsePlatformList(std::string_view spec, std::vector<std::string>& out, std::string& err_out);

  /// @brief Returns the normalized host platform name (`linux`, `windows`, `macos`).
  [[nodiscard]] std::string defaultHostPlatform();

  /// @brief Normalizes a project name into a lowercase identifier slug (`[a-z0-9_]`).
  [[nodiscard]] std::string projectSlug(std::string_view name);

  /// @brief Normalizes a display name into a valid CMake/C++ identifier (`[A-Za-z][A-Za-z0-9_]*`).
  [[nodiscard]] std::string cmakeTargetName(std::string_view name);

  /// @brief Generates or non-destructively updates platform folder files using `.inja` templates and `ScaffoldLock`.
  [[nodiscard]] bool scaffoldPlatform(const std::filesystem::path& project_dir,
                                      std::string_view platform,
                                      const PlatformScaffoldOptions& opts,
                                      ScaffoldLock& lock,
                                      const ScaffoldWriteOptions& write_opts,
                                      ScaffoldReport& report,
                                      std::string& err_out);

  /// @brief Non-destructively syncs identity/version/permission managed regions across all present platform folders
  /// from `reflet.toml` (including safe Android `MainActivity.kt` package migration).
  [[nodiscard]] bool syncPlatformIdentitiesFromToml(const CliContext& ctx,
                                                    const std::filesystem::path& toml_path,
                                                    std::string& err_out);

  /// @brief Removes the platform directory (and legacy `src/android_bridge.cpp` if present).
  [[nodiscard]] bool removePlatformFiles(const std::filesystem::path& project_dir,
                                         std::string_view platform,
                                         std::string& err_out);

  /// @brief Returns the primary directory/folder name for a platform.
  [[nodiscard]] std::string_view platformFolderName(std::string_view platform) noexcept;

}  // namespace reflet::cli

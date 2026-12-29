#pragma once

/// @file paths.h
/// @brief OS directories, executable discovery, file I/O, and string helpers.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace reflet::cli {

  [[nodiscard]] constexpr std::string_view hostOsName() noexcept {
#if defined(_WIN32)
    return "windows";
#elif defined(__APPLE__)
    return "macos";
#elif defined(__linux__)
    return "linux";
#else
    return "unknown";
#endif
  }

  [[nodiscard]] constexpr std::string_view hostArchName() noexcept {
#if defined(__x86_64__) || defined(_M_X64)
    return "x64";
#elif defined(__aarch64__) || defined(_M_ARM64)
    return "arm64";
#elif defined(__i386__) || defined(_M_IX86)
    return "x86";
#else
    return "unknown";
#endif
  }

  [[nodiscard]] constexpr std::string_view exeSuffix() noexcept {
#if defined(_WIN32)
    return ".exe";
#else
    return "";
#endif
  }

  [[nodiscard]] std::string getEnvVar(std::string_view name) noexcept;
  [[nodiscard]] std::filesystem::path homeDir() noexcept;
  [[nodiscard]] std::filesystem::path cacheDir() noexcept;
  [[nodiscard]] std::filesystem::path refletCacheDir() noexcept;
  void setActiveRefletCacheDir(std::filesystem::path dir) noexcept;
  void clearActiveRefletCacheDir() noexcept;
  [[nodiscard]] bool hasActiveRefletCacheDirOverride() noexcept;
  /// @brief Reads `[toolchain]` from `project_dir/reflet.toml` and activates project-local cache when `storage =
  /// "project"`.
  void activateProjectCacheFromToml(const std::filesystem::path& project_dir) noexcept;
  [[nodiscard]] std::filesystem::path configDir() noexcept;
  [[nodiscard]] std::filesystem::path executablePath() noexcept;

  /// @brief Checks whether @p dir looks like a Reflet engine repository root.
  [[nodiscard]] bool looksLikeRefletRoot(const std::filesystem::path& dir) noexcept;

  /// @brief Locates an executable in `<reflet_cache>/bin`, `<reflet_cache>/tools/<name>/*/<plat>`,
  ///        `reflet-buildtools` `bin/<tool>/<os>`, `<root>/CMake/build/*/bin`, then `PATH`.
  [[nodiscard]] std::optional<std::filesystem::path> findExecutable(
      std::string_view name,
      const std::optional<std::filesystem::path>& reflet_root = std::nullopt) noexcept;

  [[nodiscard]] std::string pathToUtf8(const std::filesystem::path& p) noexcept;
  [[nodiscard]] std::string pathToGenericUtf8(const std::filesystem::path& p) noexcept;

  [[nodiscard]] std::optional<std::vector<uint8_t>> readAllBytes(const std::filesystem::path& p) noexcept;
  [[nodiscard]] std::optional<std::string> readAllText(const std::filesystem::path& p) noexcept;
  [[nodiscard]] bool writeAllBytes(const std::filesystem::path& p, std::span<const uint8_t> data) noexcept;
  [[nodiscard]] bool writeAllText(const std::filesystem::path& p, std::string_view text) noexcept;

  [[nodiscard]] std::string_view trimView(std::string_view s) noexcept;
  [[nodiscard]] std::string firstLine(std::string_view text);
  [[nodiscard]] std::string toLowerAscii(std::string_view s);
  [[nodiscard]] std::string toUpperAscii(std::string_view s);
  [[nodiscard]] std::string replaceAll(std::string text, std::string_view from, std::string_view to);

}  // namespace reflet::cli

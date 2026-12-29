#pragma once

/// @file cli_context.h
/// @brief Shared CLI runtime context (Reflet root discovery + real `toml++` config loading).

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <toml++/toml.hpp>

namespace reflet::cli {

  struct CliContext {
    std::string explicit_reflet_root{};
    bool verbose{false};

    /// @brief Resolves the Reflet engine root via:
    ///        1. `--reflet-root`
    ///        2. `$REFLET_ROOT`
    ///        3. Upward walk from cwd
    ///        4. Sibling directory scan matching Reflet root signature (preferring `"reflet"`)
    ///        5. Upward walk / sibling scan from executable path
    [[nodiscard]] std::optional<std::filesystem::path> resolveRefletRoot() const noexcept;

    /// @brief Convenience wrapper around `findExecutable` passing `resolveRefletRoot()`.
    [[nodiscard]] std::optional<std::filesystem::path> findTool(std::string_view name) const noexcept;
  };

  /// @brief Parses a `reflet.toml` file using real `toml++`.
  [[nodiscard]] bool loadTomlFile(const std::filesystem::path& path, toml::table& out_table, std::string& err_out);

  /// @brief Parses TOML text using real `toml++`.
  [[nodiscard]] bool parseTomlText(std::string_view text, toml::table& out_table, std::string& err_out);

}  // namespace reflet::cli

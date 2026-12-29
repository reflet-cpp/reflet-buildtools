#pragma once

/// @file auth.h
/// @brief Zero-prompt GitHub token resolution (`GITHUB_TOKEN` -> `GH_TOKEN` -> `gh auth token` -> `git credential`).

#include <string>
#include <string_view>

namespace reflet::cli {

  struct GitHubAuthInfo {
    std::string token;
    std::string source;
    std::string hint;

    [[nodiscard]] bool authenticated() const noexcept {
      return !token.empty();
    }
  };

  /// @brief Resolves a GitHub token without prompting interactively.
  [[nodiscard]] GitHubAuthInfo resolveGitHubToken() noexcept;

  /// @brief Masks a token for safe terminal/log display (e.g. `ghp_...****`).
  [[nodiscard]] std::string redactToken(std::string_view token);

}  // namespace reflet::cli

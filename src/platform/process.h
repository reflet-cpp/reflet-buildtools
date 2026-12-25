#pragma once

/// @file process.h
/// @brief Cross-platform process spawning (CreateProcessW / fork+execvp+poll) without shell invocation.

#include <string>
#include <utility>
#include <vector>

namespace reflet::cli {

  struct ProcessResult {
    bool launched{false};
    int exit_code{-1};
    std::string stdout_text;
    std::string stderr_text;
  };

  struct ProcessOptions {
    std::string cwd{};
    std::string stdin_data{};
    bool merge_stderr{false};
    bool inherit_stdio{false};
    std::vector<std::pair<std::string, std::string>> env_overrides{};
  };

  /// @brief Executes @p args directly (no shell) and returns exit status + captured output.
  [[nodiscard]] ProcessResult runProcess(const std::vector<std::string>& args,
                                         const ProcessOptions& opts = {}) noexcept;

  /// @brief Formats an argv vector for display in logs.
  [[nodiscard]] std::string formatCommand(const std::vector<std::string>& args);

}  // namespace reflet::cli

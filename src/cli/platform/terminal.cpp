#include "cli/platform/terminal.h"

#include "cli/platform/paths.h"

#include <cstdio>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace reflet::cli {

  bool enableAnsiColors() noexcept {
    if (!getEnvVar("NO_COLOR").empty()) {
      return false;
    }
#if defined(_WIN32)
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (h == INVALID_HANDLE_VALUE || h == nullptr) {
      return false;
    }
    DWORD mode = 0;
    if (!GetConsoleMode(h, &mode)) {
      return false;
    }
    if ((mode & ENABLE_VIRTUAL_TERMINAL_PROCESSING) == 0) {
      SetConsoleMode(h, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }
    return _isatty(_fileno(stdout)) != 0;
#else
    return ::isatty(STDOUT_FILENO) != 0;
#endif
  }

  const char* statusBadge(CheckStatus status, bool color) noexcept {
    if (!color) {
      switch (status) {
        case CheckStatus::Ok:
          return "[OK]";
        case CheckStatus::Warn:
          return "[!]";
        case CheckStatus::Error:
          return "[X]";
      }
      return "[?]";
    }
    switch (status) {
      case CheckStatus::Ok:
        return "\033[32m[\xe2\x9c\x93]\033[0m";
      case CheckStatus::Warn:
        return "\033[33m[!]\033[0m";
      case CheckStatus::Error:
        return "\033[31m[\xe2\x9c\x97]\033[0m";
    }
    return "[?]";
  }

  const char* statusName(CheckStatus status) noexcept {
    switch (status) {
      case CheckStatus::Ok:
        return "ok";
      case CheckStatus::Warn:
        return "warn";
      case CheckStatus::Error:
        return "error";
    }
    return "unknown";
  }

}  // namespace reflet::cli

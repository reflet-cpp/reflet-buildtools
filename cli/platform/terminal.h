#pragma once

/// @file terminal.h
/// @brief ANSI / Win32 VT color helpers and status glyph formatting.

namespace reflet::cli {

  enum class CheckStatus { Ok, Warn, Error };

  /// @brief Enables ANSI VT color sequences on interactive terminals (respects NO_COLOR).
  [[nodiscard]] bool enableAnsiColors() noexcept;

  /// @brief Returns `[✓]` / `[!]` / `[✗]` (or ASCII fallback when color is disabled).
  [[nodiscard]] const char* statusBadge(CheckStatus status, bool color) noexcept;

  /// @brief Returns `"ok"` / `"warn"` / `"error"`.
  [[nodiscard]] const char* statusName(CheckStatus status) noexcept;

}  // namespace reflet::cli

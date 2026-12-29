#pragma once

/// @file hex.h
/// @brief Hexadecimal encoding/decoding, 32-byte key loading, and OS CSPRNG helpers.

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace reflet::compiler {

  /// @brief Formats a byte span as lowercase hexadecimal.
  [[nodiscard]] std::string toHex(std::span<const uint8_t> bytes);

  /// @brief Decodes a hexadecimal string (optional `0x` prefix, ignores whitespace).
  [[nodiscard]] std::optional<std::vector<uint8_t>> fromHex(std::string_view hex);

  /// @brief Loads a 32-byte Ed25519 seed/public key from either a file path (raw 32B or 64-char hex) or literal hex.
  [[nodiscard]] std::optional<std::array<uint8_t, 32>> loadKey32(std::string_view file_or_hex, std::string& err_out);

  /// @brief Generates 32 cryptographically strong random bytes using the OS CSPRNG.
  [[nodiscard]] bool generateCsprngBytes32(std::array<uint8_t, 32>& out);

}  // namespace reflet::compiler

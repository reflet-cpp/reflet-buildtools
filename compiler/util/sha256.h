#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace reflet::compiler {

  // Computes lowercase FIPS 180-4 SHA-256 hex digest of raw bytes.
  std::string sha256Hex(std::span<const uint8_t> data);

  // Computes lowercase FIPS 180-4 SHA-256 hex digest of a string view.
  std::string sha256Hex(std::string_view text);

  // Streams a file and computes its lowercase FIPS 180-4 SHA-256 hex digest.
  bool sha256File(const std::filesystem::path& path, std::string& out_hex, std::string* err = nullptr);

}  // namespace reflet::compiler

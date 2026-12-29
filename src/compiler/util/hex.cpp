#include "compiler/util/hex.h"

#include "compiler/util/fs_util.h"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#include <windows.h>

#include <bcrypt.h>
#endif

namespace reflet::compiler {

  namespace {

    int hexNibble(char c) noexcept {
      if (c >= '0' && c <= '9') {
        return c - '0';
      }
      if (c >= 'a' && c <= 'f') {
        return 10 + (c - 'a');
      }
      if (c >= 'A' && c <= 'F') {
        return 10 + (c - 'A');
      }
      return -1;
    }

  }  // namespace

  std::string toHex(std::span<const uint8_t> bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2u);
    for (const uint8_t b : bytes) {
      out.push_back(kHex[(b >> 4u) & 0x0Fu]);
      out.push_back(kHex[b & 0x0Fu]);
    }
    return out;
  }

  std::optional<std::vector<uint8_t>> fromHex(std::string_view hex) {
    hex = trimView(hex);
    if (hex.size() >= 2u && hex[0] == '0' && (hex[1] == 'x' || hex[1] == 'X')) {
      hex.remove_prefix(2u);
    }
    std::string clean;
    clean.reserve(hex.size());
    for (const char c : hex) {
      if (std::isspace(static_cast<unsigned char>(c)) == 0) {
        clean.push_back(c);
      }
    }
    if (clean.empty() || (clean.size() % 2u) != 0u) {
      return std::nullopt;
    }
    std::vector<uint8_t> out;
    out.reserve(clean.size() / 2u);
    for (std::size_t i = 0; i < clean.size(); i += 2u) {
      const int hi = hexNibble(clean[i]);
      const int lo = hexNibble(clean[i + 1u]);
      if (hi < 0 || lo < 0) {
        return std::nullopt;
      }
      out.push_back(static_cast<uint8_t>((hi << 4) | lo));
    }
    return out;
  }

  std::optional<std::array<uint8_t, 32>> loadKey32(std::string_view file_or_hex, std::string& err_out) {
    if (file_or_hex.empty()) {
      err_out = "Key argument is empty.";
      return std::nullopt;
    }

    std::error_code ec;
    const std::filesystem::path p(file_or_hex);
    if (std::filesystem::is_regular_file(p, ec) && !ec) {
      std::vector<uint8_t> raw;
      if (!readFileBytes(p, raw)) {
        err_out = "Failed to read key file: " + std::string(file_or_hex);
        return std::nullopt;
      }
      if (raw.size() == 32u) {
        std::array<uint8_t, 32> key{};
        std::memcpy(key.data(), raw.data(), 32u);
        return key;
      }
      const std::string_view text(reinterpret_cast<const char*>(raw.data()), raw.size());
      if (const auto decoded = fromHex(text); decoded && decoded->size() == 32u) {
        std::array<uint8_t, 32> key{};
        std::memcpy(key.data(), decoded->data(), 32u);
        return key;
      }
      err_out = "Key file must contain 32 raw bytes or 64 hex chars: " + std::string(file_or_hex);
      return std::nullopt;
    }

    if (const auto decoded = fromHex(file_or_hex); decoded && decoded->size() == 32u) {
      std::array<uint8_t, 32> key{};
      std::memcpy(key.data(), decoded->data(), 32u);
      return key;
    }
    err_out = "Expected a readable 32-byte key file or 64-character hex string: " + std::string(file_or_hex);
    return std::nullopt;
  }

  bool generateCsprngBytes32(std::array<uint8_t, 32>& out) {
#if defined(_WIN32)
    return BCryptGenRandom(nullptr, out.data(), static_cast<ULONG>(out.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
#else
    std::FILE* f = std::fopen("/dev/urandom", "rb");
    if (!f) {
      return false;
    }
    const std::size_t got = std::fread(out.data(), 1u, out.size(), f);
    std::fclose(f);
    return got == out.size();
#endif
  }

}  // namespace reflet::compiler

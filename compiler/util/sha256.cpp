#include "compiler/util/sha256.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>

namespace reflet::compiler {

  namespace {

    constexpr std::array<uint32_t, 64> kRoundConstants = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
    };

    constexpr uint32_t rotr(uint32_t x, uint32_t n) noexcept {
      return (x >> n) | (x << (32u - n));
    }

    constexpr uint32_t readBe32(const uint8_t* p) noexcept {
      return (static_cast<uint32_t>(p[0]) << 24u) | (static_cast<uint32_t>(p[1]) << 16u) |
             (static_cast<uint32_t>(p[2]) << 8u) | static_cast<uint32_t>(p[3]);
    }

    class Sha256State {
     public:
      void update(const uint8_t* data, std::size_t len) noexcept {
        total_bits_ += static_cast<uint64_t>(len) * 8u;
        while (len > 0) {
          const std::size_t space = 64u - buf_len_;
          const std::size_t copy_len = len < space ? len : space;
          std::memcpy(buf_.data() + buf_len_, data, copy_len);
          buf_len_ += copy_len;
          data += copy_len;
          len -= copy_len;
          if (buf_len_ == 64u) {
            compress(buf_.data());
            buf_len_ = 0;
          }
        }
      }

      std::string finalizeHex() noexcept {
        buf_[buf_len_++] = 0x80u;
        if (buf_len_ > 56u) {
          while (buf_len_ < 64u) {
            buf_[buf_len_++] = 0u;
          }
          compress(buf_.data());
          buf_len_ = 0;
        }
        while (buf_len_ < 56u) {
          buf_[buf_len_++] = 0u;
        }
        for (int i = 7; i >= 0; --i) {
          buf_[buf_len_++] = static_cast<uint8_t>((total_bits_ >> (static_cast<uint64_t>(i) * 8u)) & 0xffu);
        }
        compress(buf_.data());

        static constexpr char kHex[] = "0123456789abcdef";
        std::string out(64u, '0');
        for (std::size_t i = 0; i < 8u; ++i) {
          const uint32_t word = h_[i];
          for (std::size_t b = 0; b < 4u; ++b) {
            const uint8_t byte = static_cast<uint8_t>((word >> (24u - static_cast<uint32_t>(b) * 8u)) & 0xffu);
            out[i * 8u + b * 2u] = kHex[byte >> 4u];
            out[i * 8u + b * 2u + 1u] = kHex[byte & 0x0fu];
          }
        }
        return out;
      }

     private:
      void compress(const uint8_t* block) noexcept {
        std::array<uint32_t, 64> w{};
        for (std::size_t i = 0; i < 16u; ++i) {
          w[i] = readBe32(block + i * 4u);
        }
        for (std::size_t i = 16u; i < 64u; ++i) {
          const uint32_t s0 = rotr(w[i - 15u], 7u) ^ rotr(w[i - 15u], 18u) ^ (w[i - 15u] >> 3u);
          const uint32_t s1 = rotr(w[i - 2u], 17u) ^ rotr(w[i - 2u], 19u) ^ (w[i - 2u] >> 10u);
          w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
        }

        uint32_t a = h_[0];
        uint32_t b = h_[1];
        uint32_t c = h_[2];
        uint32_t d = h_[3];
        uint32_t e = h_[4];
        uint32_t f = h_[5];
        uint32_t g = h_[6];
        uint32_t h = h_[7];

        for (std::size_t i = 0; i < 64u; ++i) {
          const uint32_t s1 = rotr(e, 6u) ^ rotr(e, 11u) ^ rotr(e, 25u);
          const uint32_t ch = (e & f) ^ ((~e) & g);
          const uint32_t temp1 = h + s1 + ch + kRoundConstants[i] + w[i];
          const uint32_t s0 = rotr(a, 2u) ^ rotr(a, 13u) ^ rotr(a, 22u);
          const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
          const uint32_t temp2 = s0 + maj;

          h = g;
          g = f;
          f = e;
          e = d + temp1;
          d = c;
          c = b;
          b = a;
          a = temp1 + temp2;
        }

        h_[0] += a;
        h_[1] += b;
        h_[2] += c;
        h_[3] += d;
        h_[4] += e;
        h_[5] += f;
        h_[6] += g;
        h_[7] += h;
      }

      std::array<uint32_t, 8> h_{
          0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au, 0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
      };
      std::array<uint8_t, 64> buf_{};
      std::size_t buf_len_{0};
      uint64_t total_bits_{0};
    };

  }  // namespace

  std::string sha256Hex(std::span<const uint8_t> data) {
    Sha256State state;
    if (!data.empty()) {
      state.update(data.data(), data.size());
    }
    return state.finalizeHex();
  }

  std::string sha256Hex(std::string_view text) {
    Sha256State state;
    if (!text.empty()) {
      state.update(reinterpret_cast<const uint8_t*>(text.data()), text.size());
    }
    return state.finalizeHex();
  }

  bool sha256File(const std::filesystem::path& path, std::string& out_hex, std::string* err) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
      if (err) {
        *err = "Failed to open file for SHA-256: " + path.string();
      }
      return false;
    }

    Sha256State state;
    std::array<uint8_t, 65536> buf{};
    while (in) {
      in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
      const std::streamsize count = in.gcount();
      if (count > 0) {
        state.update(buf.data(), static_cast<std::size_t>(count));
      }
    }
    if (in.bad()) {
      if (err) {
        *err = "Read error while hashing file: " + path.string();
      }
      return false;
    }
    out_hex = state.finalizeHex();
    return true;
  }

}  // namespace reflet::compiler

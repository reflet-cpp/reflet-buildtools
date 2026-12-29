#include "compiler/embed/image_dimensions.h"

#include "compiler/util/fs_util.h"

#include <stb_image.h>

#include <cctype>
#include <cstring>
#include <fstream>
#include <string>
#include <string_view>

namespace reflet::compiler {

  namespace {

    namespace fs = std::filesystem;

    uint32_t readLe24(const uint8_t* p) noexcept {
      return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8u) | (static_cast<uint32_t>(p[2]) << 16u);
    }

    uint16_t readLe16(const uint8_t* p) noexcept {
      return static_cast<uint16_t>(static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8u));
    }

    std::size_t readPrefixBytes(const fs::path& file_path, uint8_t* buf, std::size_t max_bytes) noexcept {
      std::ifstream ifs(file_path, std::ios::binary);
      if (!ifs) {
        return 0;
      }
      ifs.read(reinterpret_cast<char*>(buf), static_cast<std::streamsize>(max_bytes));
      return static_cast<std::size_t>(ifs.gcount());
    }

    bool parseSvgAttrValue(std::string_view text, std::string_view attr_eq, std::string_view& val_out) noexcept {
      std::size_t pos = 0;
      while ((pos = text.find(attr_eq, pos)) != std::string_view::npos) {
        const std::size_t qpos = pos + attr_eq.size();
        if (qpos >= text.size()) {
          return false;
        }
        const char quote = text[qpos];
        if (quote != '"' && quote != '\'') {
          pos += attr_eq.size();
          continue;
        }
        const std::size_t end = text.find(quote, qpos + 1u);
        if (end == std::string_view::npos) {
          return false;
        }
        val_out = text.substr(qpos + 1u, end - qpos - 1u);
        return true;
      }
      return false;
    }

    bool parsePositiveIntPrefix(std::string_view s, uint32_t& out) noexcept {
      while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())) != 0) {
        s.remove_prefix(1u);
      }
      if (s.empty() || std::isdigit(static_cast<unsigned char>(s.front())) == 0) {
        return false;
      }
      uint64_t val = 0;
      while (!s.empty() && std::isdigit(static_cast<unsigned char>(s.front())) != 0) {
        val = val * 10u + static_cast<uint64_t>(s.front() - '0');
        s.remove_prefix(1u);
      }
      if (val == 0 || val > 65535u) {
        return false;
      }
      out = static_cast<uint32_t>(val);
      return true;
    }

    void parseSvg(std::string_view text, ImageDimensions& out) noexcept {
      std::string_view vb;
      if (parseSvgAttrValue(text, "viewBox=", vb)) {
        uint32_t nums[4]{};
        int found = 0;
        std::size_t i = 0;
        while (i < vb.size() && found < 4) {
          while (i < vb.size() && (vb[i] == ' ' || vb[i] == '\t' || vb[i] == ',')) {
            ++i;
          }
          if (i >= vb.size()) {
            break;
          }
          const std::size_t start = i;
          while (i < vb.size() && (std::isdigit(static_cast<unsigned char>(vb[i])) != 0 || vb[i] == '.')) {
            ++i;
          }
          if (i == start) {
            break;
          }
          uint32_t int_part = 0;
          nums[found++] = parsePositiveIntPrefix(vb.substr(start, i - start), int_part) ? int_part : 0u;
        }
        if (found == 4) {
          if (nums[2] > 0) {
            out.width = nums[2];
          }
          if (nums[3] > 0) {
            out.height = nums[3];
          }
          return;
        }
      }

      std::string_view ws;
      std::string_view hs;
      if (parseSvgAttrValue(text, "width=", ws) && parseSvgAttrValue(text, "height=", hs)) {
        uint32_t w = 0;
        uint32_t h = 0;
        if (parsePositiveIntPrefix(ws, w) && w > 0) {
          out.width = w;
        }
        if (parsePositiveIntPrefix(hs, h) && h > 0) {
          out.height = h;
        }
      }
    }

    void parseWebp(const uint8_t* buf, std::size_t n, ImageDimensions& out) noexcept {
      if (n < 30u || std::memcmp(buf, "RIFF", 4u) != 0 || std::memcmp(buf + 8u, "WEBP", 4u) != 0) {
        return;
      }
      if (std::memcmp(buf + 12u, "VP8 ", 4u) == 0) {
        const uint32_t w = readLe16(buf + 26u) & 0x3FFFu;
        const uint32_t h = readLe16(buf + 28u) & 0x3FFFu;
        if (w > 0 && h > 0) {
          out.width = w;
          out.height = h;
        }
      } else if (std::memcmp(buf + 12u, "VP8L", 4u) == 0) {
        const uint32_t b0 = buf[21u];
        const uint32_t b1 = buf[22u];
        const uint32_t b2 = buf[23u];
        const uint32_t b3 = buf[24u];
        out.width = 1u + (b0 | ((b1 & 0x3Fu) << 8u));
        out.height = 1u + ((b1 >> 6u) | (b2 << 2u) | ((b3 & 0x0Fu) << 10u));
      } else if (std::memcmp(buf + 12u, "VP8X", 4u) == 0) {
        out.width = 1u + readLe24(buf + 24u);
        out.height = 1u + readLe24(buf + 27u);
      }
    }

  }  // namespace

  ImageDimensions extractImageDimensions(const fs::path& file_path) noexcept {
    ImageDimensions res{};
    const std::string ext = toLowerAscii(pathToUtf8(file_path.extension()));

    // Formats not covered by stb_image: SVG (vector XML) and WebP (RIFF/VP8*).
    if (ext == ".svg") {
      uint8_t buf[8192];
      const std::size_t n = readPrefixBytes(file_path, buf, sizeof(buf));
      if (n > 0) {
        parseSvg(std::string_view(reinterpret_cast<const char*>(buf), n), res);
      }
      return res;
    }

    if (ext == ".webp") {
      uint8_t buf[32];
      const std::size_t n = readPrefixBytes(file_path, buf, sizeof(buf));
      parseWebp(buf, n, res);
      return res;
    }

    // All raster formats supported by vendored stb_image (PNG, JPEG, BMP, GIF, TGA, PSD, HDR, PIC, PNM)
    // without decoding pixel buffers.
    std::vector<uint8_t> bytes;
    if (readFileBytes(file_path, bytes) && !bytes.empty()) {
      int w = 0;
      int h = 0;
      int comp = 0;
      if (stbi_info_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &comp) != 0 && w > 0 && h > 0) {
        res.width = static_cast<uint32_t>(w);
        res.height = static_cast<uint32_t>(h);
      }
    }
    return res;
  }

}  // namespace reflet::compiler

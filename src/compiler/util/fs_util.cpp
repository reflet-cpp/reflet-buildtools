#include "compiler/util/fs_util.h"

#include <atomic>
#include <cctype>
#include <chrono>
#include <cstring>
#include <fstream>
#include <system_error>

namespace reflet::compiler {

  namespace {

    namespace fs = std::filesystem;

    bool isCIdentChar(char c) noexcept {
      return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
    }

    bool isAsciiDigit(char c) noexcept {
      return c >= '0' && c <= '9';
    }

  }  // namespace

  std::string pathToUtf8(const fs::path& path) {
    const auto u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
  }

  std::string pathToGenericUtf8(const fs::path& path) {
    const auto u8 = path.generic_u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
  }

  std::string toLowerAscii(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (const char c : input) {
      out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
  }

  std::string_view trimView(std::string_view input) noexcept {
    while (!input.empty() && std::isspace(static_cast<unsigned char>(input.front())) != 0) {
      input.remove_prefix(1u);
    }
    while (!input.empty() && std::isspace(static_cast<unsigned char>(input.back())) != 0) {
      input.remove_suffix(1u);
    }
    return input;
  }

  bool readFileBytes(const fs::path& path, std::vector<uint8_t>& out, std::string* err) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs) {
      if (err) {
        *err = "Failed to open file for reading: " + pathToUtf8(path);
      }
      return false;
    }
    const std::streamoff size = ifs.tellg();
    if (size < 0) {
      if (err) {
        *err = "Failed to determine file size: " + pathToUtf8(path);
      }
      return false;
    }
    out.resize(static_cast<std::size_t>(size));
    ifs.seekg(0, std::ios::beg);
    if (size > 0 && !ifs.read(reinterpret_cast<char*>(out.data()), size)) {
      if (err) {
        *err = "Failed to read file contents: " + pathToUtf8(path);
      }
      return false;
    }
    return true;
  }

  bool readTextFile(const fs::path& path, std::string& out, std::string* err) {
    std::vector<uint8_t> bytes;
    if (!readFileBytes(path, bytes, err)) {
      return false;
    }
    out.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    return true;
  }

  bool writeFileAtomic(const fs::path& path, std::span<const uint8_t> data, std::string* err) {
    std::error_code ec;
    if (path.has_parent_path()) {
      fs::create_directories(path.parent_path(), ec);
      if (ec) {
        if (err) {
          *err = "Failed to create directory '" + pathToUtf8(path.parent_path()) + "': " + ec.message();
        }
        return false;
      }
    }

    static std::atomic<uint64_t> seq{0};
    const uint64_t stamp = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
    const uint64_t id = seq.fetch_add(1u, std::memory_order_relaxed);
    const fs::path tmp =
        path.parent_path() / (pathToUtf8(path.filename()) + ".tmp." + std::to_string(stamp) + "." + std::to_string(id));

    {
      std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
      if (!ofs) {
        if (err) {
          *err = "Failed to open temporary file for writing: " + pathToUtf8(tmp);
        }
        return false;
      }
      if (!data.empty()) {
        ofs.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
      }
      ofs.flush();
      if (!ofs) {
        std::error_code rm_ec;
        fs::remove(tmp, rm_ec);
        if (err) {
          *err = "Failed to write temporary file: " + pathToUtf8(tmp);
        }
        return false;
      }
    }

    fs::rename(tmp, path, ec);
    if (ec) {
      std::error_code rm_ec;
      fs::remove(path, rm_ec);
      ec.clear();
      fs::rename(tmp, path, ec);
      if (ec) {
        fs::remove(tmp, rm_ec);
        if (err) {
          *err = "Failed to move temporary file to '" + pathToUtf8(path) + "': " + ec.message();
        }
        return false;
      }
    }
    return true;
  }

  bool writeFileIfChangedBytes(const fs::path& path, std::span<const uint8_t> data, std::string* err) {
    std::error_code ec;
    if (fs::is_regular_file(path, ec) && !ec) {
      const uintmax_t existing_size = fs::file_size(path, ec);
      if (!ec && existing_size == data.size()) {
        std::vector<uint8_t> existing;
        if (readFileBytes(path, existing) && existing.size() == data.size() &&
            (data.empty() || std::memcmp(existing.data(), data.data(), data.size()) == 0)) {
          return true;
        }
      }
    }
    return writeFileAtomic(path, data, err);
  }

  bool writeFileIfChanged(const fs::path& path, std::string_view content, std::string* err) {
    return writeFileIfChangedBytes(
        path, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(content.data()), content.size()), err);
  }

  bool copyFileIfDifferent(const fs::path& src, const fs::path& dst, std::string* err) {
    std::vector<uint8_t> bytes;
    if (!readFileBytes(src, bytes, err)) {
      return false;
    }
    return writeFileIfChangedBytes(dst, bytes, err);
  }

  std::string makeCIdentifier(std::string_view input) {
    std::string out;
    out.reserve(input.size() + 1u);
    if (!input.empty() && isAsciiDigit(input.front())) {
      out.push_back('_');
    }
    for (const char c : input) {
      out.push_back(isCIdentChar(c) ? c : '_');
    }
    return out;
  }

  std::string makeImageVarName(std::string_view rel_path) {
    std::string out;
    out.reserve(rel_path.size());
    for (const char c : rel_path) {
      if (c == '/' || c == '\\' || c == '.' || c == ' ' || c == '-') {
        out.push_back('_');
      } else {
        out.push_back(c);
      }
    }
    return out;
  }

}  // namespace reflet::compiler

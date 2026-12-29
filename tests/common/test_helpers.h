#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>

namespace reflet::cli::test {

  namespace fs = std::filesystem;

  struct TempDir {
    fs::path path;

    explicit TempDir(const char* tag) {
      const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
      path = fs::temp_directory_path() / ("reflet_test_" + std::string(tag) + "_" + std::to_string(stamp));
      std::error_code ec;
      fs::remove_all(path, ec);
      fs::create_directories(path, ec);
    }

    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;

    ~TempDir() {
      std::error_code ec;
      fs::remove_all(path, ec);
    }
  };

  inline std::span<const uint8_t> asBytes(std::string_view sv) {
    return {reinterpret_cast<const uint8_t*>(sv.data()), sv.size()};
  }

  inline bool writeTextFile(const fs::path& p, std::string_view content) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
      return false;
    }
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.flush();
    return out.good();
  }

  inline bool readTextFile(const fs::path& p, std::string& out) {
    std::ifstream in(p, std::ios::binary);
    if (!in.is_open()) {
      return false;
    }
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return in.good() || in.eof();
  }

  inline bool contains(std::string_view haystack, std::string_view needle) {
    return haystack.find(needle) != std::string_view::npos;
  }

}  // namespace reflet::cli::test

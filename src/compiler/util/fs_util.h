#pragma once

/// @file fs_util.h
/// @brief Shared zero-CLI-dependency filesystem, string, and C identifier helpers for `refletc`.

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace reflet::compiler {

  [[nodiscard]] std::string pathToUtf8(const std::filesystem::path& path);
  [[nodiscard]] std::string pathToGenericUtf8(const std::filesystem::path& path);
  [[nodiscard]] std::string toLowerAscii(std::string_view input);
  [[nodiscard]] std::string_view trimView(std::string_view input) noexcept;

  [[nodiscard]] bool readFileBytes(const std::filesystem::path& path,
                                   std::vector<uint8_t>& out,
                                   std::string* err = nullptr);
  [[nodiscard]] bool readTextFile(const std::filesystem::path& path, std::string& out, std::string* err = nullptr);
  [[nodiscard]] bool writeFileIfChangedBytes(const std::filesystem::path& path,
                                             std::span<const uint8_t> data,
                                             std::string* err = nullptr);
  [[nodiscard]] bool writeFileIfChanged(const std::filesystem::path& path,
                                        std::string_view content,
                                        std::string* err = nullptr);
  [[nodiscard]] bool writeFileAtomic(const std::filesystem::path& path,
                                     std::span<const uint8_t> data,
                                     std::string* err = nullptr);
  [[nodiscard]] bool copyFileIfDifferent(const std::filesystem::path& src,
                                         const std::filesystem::path& dst,
                                         std::string* err = nullptr);

  /// @brief Matches CMake `string(MAKE_C_IDENTIFIER ...)`.
  [[nodiscard]] std::string makeCIdentifier(std::string_view input);

  /// @brief Matches `reflet_embed_images` regex replacement `[/\\. -]` -> `_`.
  [[nodiscard]] std::string makeImageVarName(std::string_view rel_path);

}  // namespace reflet::compiler

#pragma once

/// @file fpak_packer.h
/// @brief Shared `.fpak` v1 bundle packer used by both `refletc pack` and `reflet pack`.

#include <cstdint>
#include <string>
#include <vector>

namespace reflet::compiler {

  /// @brief Reflet semantic entry kind tags stored inside `fpak::Entry::kind`.
  enum class RefletEntryKind : uint8_t {
    Asset = 0,
    Shader = 1,
    ComputeShader = 2,
    FontFmts = 3,
    PipelineBlob = 4,
  };

  struct PackOptions {
    std::string out_path{};
    std::string hmac_key{};
    std::string ed25519_key{};
    std::string compression{"none"};  // none | zstd | lzma | auto
    bool no_sign{false};
    bool preserve_dirs{false};
    bool verbose{false};
    std::vector<std::string> excludes{};
    std::vector<std::string> shader_dirs{};
    std::vector<std::string> shader_files{};
    std::vector<std::string> font_dirs{};
    std::vector<std::string> font_files{};
    std::vector<std::string> asset_dirs{};
    std::vector<std::string> asset_files{};
    std::vector<std::string> pipeline_dirs{};
    std::vector<std::string> pipeline_files{};
  };

  [[nodiscard]] int runPackCommand(const PackOptions& opts);

}  // namespace reflet::compiler

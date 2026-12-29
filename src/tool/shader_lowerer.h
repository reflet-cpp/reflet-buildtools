#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace reflet::tool {

  // Shared file I/O utilities for zero-dependency tool components.
  bool readFileBytes(const std::filesystem::path& path, std::vector<uint8_t>& out, std::string* err = nullptr);
  bool readTextFile(const std::filesystem::path& path, std::string& out, std::string* err = nullptr);
  bool writeFileIfChangedBytes(const std::filesystem::path& path,
                               std::span<const uint8_t> data,
                               std::string* err = nullptr);
  bool writeFileIfChanged(const std::filesystem::path& path, std::string_view content, std::string* err = nullptr);
  bool copyFileIfDifferent(const std::filesystem::path& src,
                           const std::filesystem::path& dst,
                           std::string* err = nullptr);

  // Infers "vs", "cs", or "fs" from a shader filename stem.
  std::string_view inferShaderStage(const std::filesystem::path& input_path);

  // Lowers a shader file containing a uniform block to canonical vec4 u_vp[N]/u_p[N]
  // and canonical s_<slot> sampler names. Shaders without a uniform block pass through verbatim.
  bool lowerShaderFile(const std::filesystem::path& input_shader,
                       const std::filesystem::path& output_shader,
                       std::string_view stage,
                       std::span<const std::filesystem::path> include_dirs,
                       std::string* err = nullptr);

}  // namespace reflet::tool

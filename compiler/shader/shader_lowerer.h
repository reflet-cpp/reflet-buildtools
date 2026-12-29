#pragma once

#include "compiler/util/fs_util.h"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace reflet::compiler {

  // Infers "vs", "cs", or "fs" from a shader filename stem.
  std::string_view inferShaderStage(const std::filesystem::path& input_path);

  // Lowers a shader file containing a uniform block to canonical vec4 u_vp[N]/u_p[N]
  // and canonical s_<slot> sampler names. Shaders without a uniform block pass through verbatim.
  bool lowerShaderFile(const std::filesystem::path& input_shader,
                       const std::filesystem::path& output_shader,
                       std::string_view stage,
                       std::span<const std::filesystem::path> include_dirs,
                       std::string* err = nullptr);

}  // namespace reflet::compiler

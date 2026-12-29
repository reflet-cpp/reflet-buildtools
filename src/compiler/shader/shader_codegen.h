#pragma once

#include "compiler/util/fs_util.h"

#include <filesystem>
#include <string>
#include <vector>

namespace reflet::compiler {

  struct ShaderGenOptions {
    std::filesystem::path header_path;
    std::filesystem::path source_path;
    std::string include_name;
    std::filesystem::path manifest_path;
    std::filesystem::path sources_path;
    std::string var_namespace;
    std::string strip_prefix;
    std::string legacy_namespace;
    bool use_cpp_embed{false};
    bool strip_names{false};
    std::vector<std::filesystem::path> include_dirs;
  };

  // Generates the typed C++ shader header (<include>.h) and lookup source (embedded_shaders0.cpp).
  bool generateShaderHeader(const ShaderGenOptions& opts, std::string* err = nullptr);
  bool generateShaderLookup(const ShaderGenOptions& opts, std::string* err = nullptr);

  // Embeds a compiled shader binary into a C++ translation unit with byte array + size.
  bool embedShaderFile(const std::filesystem::path& input_bin,
                       const std::filesystem::path& output_cpp,
                       std::string_view var_namespace,
                       std::string* err = nullptr);

}  // namespace reflet::compiler

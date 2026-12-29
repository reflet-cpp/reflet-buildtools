#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace reflet::compiler {

  struct ShaderCompileOptions {
    std::filesystem::path shaderc;
    std::filesystem::path input;
    std::filesystem::path output;
    std::filesystem::path cache_dir;
    std::filesystem::path varying_def;
    std::string shaderc_hash;
    std::vector<std::filesystem::path> include_dirs;
    bool preprocess{false};
    bool auto_lower{false};
    std::string stage;
    std::vector<std::string> shaderc_args;
  };

  // Compiles a shader via shaderc with v2 persistent content-addressed caching,
  // cycle-safe BFS transitive include hashing, optional --preprocess key hashing,
  // optional pre-compilation uniform-block lowering, and atomic cache writes.
  bool compileShaderCached(const ShaderCompileOptions& opts, std::string* err = nullptr);

}  // namespace reflet::compiler

#pragma once

/// @file shader_batch_builder.h
/// @brief Batched multi-threaded shader library builder (`refletc shader build`) with Ninja depfile,
///        optional LZ4-HC compression, clean single-line status output, and JSON manifest generation.

#include <filesystem>
#include <string>

namespace reflet::compiler {

  struct ShaderBatchBuildOptions {
    std::filesystem::path manifest_json;
    std::filesystem::path depfile_out;
    unsigned int jobs{0u};  ///< 0 = hardware_concurrency
    bool compact{false};    ///< Short single-line output for Ninja/CMake builds.
    bool verbose{false};
  };

  /// @brief Executes a full shader library build (lower -> cached compile -> optional LZ4 -> codegen + depfile).
  [[nodiscard]] bool buildShaderBatch(const ShaderBatchBuildOptions& opts, std::string* err = nullptr);

}  // namespace reflet::compiler

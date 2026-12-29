#pragma once

/// @file image_atlas_embedder.h
/// @brief Native replacement for `create_image_header.cmake` (compile-time 2D POT shelf sprite atlas codegen).

#include <cstdint>
#include <filesystem>
#include <string>

namespace reflet::compiler {

  struct EmbedImagesOptions {
    std::filesystem::path header_path;
    std::filesystem::path source_path;
    std::string include_name;
    std::filesystem::path manifest_path;  ///< Lines of `abs_path|rel_path`
    std::string var_namespace;
    uint32_t max_atlas_size{2048};
    bool use_cpp_embed{false};
    bool strip_names{false};
    std::string compression{"none"};  ///< "none" or "lz4"
    std::filesystem::path manifest_out;
  };

  /// @brief Generates the constexpr image atlas registry header and lookup translation unit.
  bool embedImageAtlas(const EmbedImagesOptions& opts, std::string* err = nullptr);

}  // namespace reflet::compiler

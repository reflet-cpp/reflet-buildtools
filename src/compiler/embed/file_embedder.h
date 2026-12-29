#pragma once

/// @file file_embedder.h
/// @brief Native replacement for `embed_file.cmake`, `embed_image_file.cmake`, `create_embed_header.cmake`, and
/// `create_file_lookup.cmake`.

#include <filesystem>
#include <string>
#include <string_view>

namespace reflet::compiler {

  struct EmbedRegistryOptions {
    std::filesystem::path header_path;
    std::filesystem::path source_path;
    std::string include_name;
    std::filesystem::path file_list_path;
    std::string var_namespace;
    bool use_cpp_embed{false};
    bool strip_names{false};
    std::string compression{"none"};  ///< "none" or "lz4"
    std::filesystem::path manifest_out;
  };

  /// @brief Emits a single translation unit defining `::reflet::EmbeddedFile <var_name>`.
  bool embedSingleFile(const std::filesystem::path& input_file,
                       const std::filesystem::path& output_cpp,
                       std::string_view var_namespace,
                       std::string_view var_name_override = {},
                       std::string* err = nullptr,
                       bool strip_names = false,
                       std::string_view compression = "none");

  /// @brief Emits header + FNV-1a constexpr lookup source for a list of embedded files.
  bool embedFileRegistry(const EmbedRegistryOptions& opts, std::string* err = nullptr);

}  // namespace reflet::compiler

#pragma once

/// @file font_embedder.h
/// @brief Native replacement for `create_font_header.cmake` and `create_font_lookup.cmake`.

#include "compiler/embed/file_embedder.h"

namespace reflet::compiler {

  /// @brief Emits constexpr font registry header and lookup translation unit.
  bool embedFontRegistry(const EmbedRegistryOptions& opts, std::string* err = nullptr);

}  // namespace reflet::compiler

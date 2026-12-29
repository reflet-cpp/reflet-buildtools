#pragma once

/// @file template_render.h
/// @brief Lightweight Inja template renderer backed by compiled-in `resources/templates/compiler/*.inja`.

#include <nlohmann/json.hpp>

#include <string>
#include <string_view>

namespace reflet::compiler {

  /// @brief Renders an embedded compiler `.inja` template (relative to `resources/templates/compiler/`).
  [[nodiscard]] bool renderCompilerTemplate(std::string_view rel_path,
                                            const nlohmann::json& ctx,
                                            std::string& out_text,
                                            std::string* err = nullptr);

}  // namespace reflet::compiler

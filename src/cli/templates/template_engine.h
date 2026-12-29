#pragma once

/// @file template_engine.h
/// @brief File-based Jinja2/Inja template loader and renderer with override cascade.

#include <nlohmann/json.hpp>

#include <string>
#include <string_view>

namespace reflet::cli {

  /// @brief Loads a template source file from override dir, user config dir, repo dir, or compiled-in bundle.
  /// @param rel_path Template path relative to `resources/templates/`, e.g.
  /// `"platforms/android/build.gradle.kts.inja"`.
  /// @param out_src Loaded template content.
  /// @param source_kind_out Optional source label: `"env"`, `"config"`, `"local"`, or `"embedded"`.
  [[nodiscard]] bool loadTemplateSource(std::string_view rel_path,
                                        std::string& out_src,
                                        std::string* source_kind_out = nullptr);

  /// @brief Renders a `.inja` template with the given JSON context.
  [[nodiscard]] bool renderTemplate(std::string_view rel_path,
                                    const nlohmann::json& ctx,
                                    std::string& out_text,
                                    std::string& err_out);

}  // namespace reflet::cli

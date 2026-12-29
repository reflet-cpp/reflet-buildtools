#include "compiler/util/template_render.h"

#include "embedded_compiler_templates.h"

#include <exception>
#include <inja/inja.hpp>

namespace reflet::compiler {

  bool renderCompilerTemplate(std::string_view rel_path,
                              const nlohmann::json& ctx,
                              std::string& out_text,
                              std::string* err) {
    std::string_view src;
    bool found = false;
    for (const auto& entry : embedded_templates::all()) {
      if (entry.path == rel_path) {
        src = entry.content;
        found = true;
        break;
      }
    }
    if (!found) {
      if (err) {
        *err = "Embedded compiler template not found: " + std::string(rel_path);
      }
      return false;
    }

    try {
      inja::Environment env;
      env.set_trim_blocks(true);
      env.set_lstrip_blocks(false);
      out_text = env.render(src, ctx);
      return true;
    } catch (const inja::InjaError& e) {
      if (err) {
        *err = "Template error in '" + std::string(rel_path) + "': " + e.what();
      }
      return false;
    } catch (const std::exception& e) {
      if (err) {
        *err = "Template failure in '" + std::string(rel_path) + "': " + e.what();
      }
      return false;
    }
  }

}  // namespace reflet::compiler

#include "cli/templates/template_engine.h"

#include "cli/platform/paths.h"
#include "embedded_templates.h"

#include <filesystem>
#include <inja/inja.hpp>
#include <system_error>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;

    bool tryReadTemplateFile(const fs::path& full_path, std::string& out_src) {
      std::error_code ec;
      if (!fs::is_regular_file(full_path, ec) || ec) {
        return false;
      }
      const auto data = readAllText(full_path);
      if (!data.has_value()) {
        return false;
      }
      out_src = *data;
      return true;
    }

  }  // namespace

  bool loadTemplateSource(std::string_view rel_path, std::string& out_src, std::string* source_kind_out) {
    const std::string rel(rel_path);

    // 1. Explicit environment override ($REFLET_TEMPLATES_DIR)
    const std::string env_dir = std::string(trimView(getEnvVar("REFLET_TEMPLATES_DIR")));
    if (!env_dir.empty() && tryReadTemplateFile(fs::path(env_dir) / rel, out_src)) {
      if (source_kind_out) {
        *source_kind_out = "env";
      }
      return true;
    }

    // 2. User config directory (<config>/reflet/templates)
    const fs::path cfg_dir = configDir();
    if (!cfg_dir.empty() && tryReadTemplateFile(cfg_dir / "reflet" / "templates" / rel, out_src)) {
      if (source_kind_out) {
        *source_kind_out = "config";
      }
      return true;
    }

    // 3. Adjacent repository templates (dev / installed tree)
    const fs::path exe = executablePath();
    if (!exe.empty()) {
      const fs::path exe_dir = exe.parent_path();
      for (const fs::path& base :
           {exe_dir / "resources" / "templates", exe_dir / ".." / "resources" / "templates",
            exe_dir / ".." / ".." / "resources" / "templates", exe_dir / ".." / ".." / ".." / "resources" / "templates",
            exe_dir / "templates", exe_dir / ".." / "templates", exe_dir / ".." / ".." / "templates",
            exe_dir / ".." / ".." / ".." / "templates", exe_dir / ".." / "share" / "reflet" / "templates"}) {
        if (tryReadTemplateFile(base / rel, out_src)) {
          if (source_kind_out) {
            *source_kind_out = "local";
          }
          return true;
        }
      }
    }

    // 4. Compiled-in embedded bundle
    for (const auto& entry : embedded_templates::all()) {
      if (entry.path == rel_path) {
        out_src.assign(entry.content.data(), entry.content.size());
        if (source_kind_out) {
          *source_kind_out = "embedded";
        }
        return true;
      }
    }
    return false;
  }

  bool renderTemplate(std::string_view rel_path,
                      const nlohmann::json& ctx,
                      std::string& out_text,
                      std::string& err_out) {
    std::string src;
    if (!loadTemplateSource(rel_path, src)) {
      err_out = "Template not found: " + std::string(rel_path);
      return false;
    }
    try {
      inja::Environment env;
      env.set_trim_blocks(true);
      env.set_lstrip_blocks(false);
      out_text = env.render(src, ctx);
      return true;
    } catch (const inja::InjaError& e) {
      err_out = "Template error in '" + std::string(rel_path) + "': " + e.what();
      return false;
    } catch (const std::exception& e) {
      err_out = "Template failure in '" + std::string(rel_path) + "': " + e.what();
      return false;
    }
  }

}  // namespace reflet::cli

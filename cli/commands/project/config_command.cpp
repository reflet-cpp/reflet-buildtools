#include "cli/commands/project/config_command.h"

#include "cli/assets/fonts/font_registry.h"
#include "cli/base/cli_context.h"
#include "cli/commands/project/create_command.h"
#include "cli/commands/project/platform_scaffold.h"
#include "cli/config/lockfile.h"
#include "cli/config/schema_migration.h"
#include "cli/github/registry/kit_manifest.h"
#include "cli/platform/paths.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <initializer_list>
#include <string_view>
#include <utility>
#include <vector>

namespace reflet::cli {

  namespace {

    std::string cmakeQuote(std::string_view value) {
      std::string escaped;
      escaped.reserve(value.size());
      for (const char c : value) {
        if (c == '\\') {
          escaped.push_back('/');
        } else if (c == '"') {
          escaped += "\\\"";
        } else {
          escaped.push_back(c);
        }
      }
      if (escaped.empty() || escaped.find(' ') != std::string::npos || escaped.find(';') != std::string::npos) {
        return "\"" + escaped + "\"";
      }
      return escaped;
    }

    std::vector<std::string> splitCsvOrSemi(std::string_view s) {
      std::vector<std::string> out;
      std::size_t pos = 0;
      while (pos <= s.size()) {
        const std::size_t sep = s.find_first_of(",;", pos);
        const std::size_t len = (sep == std::string_view::npos) ? (s.size() - pos) : (sep - pos);
        const std::string_view tok = trimView(s.substr(pos, len));
        if (!tok.empty()) {
          out.emplace_back(tok);
        }
        if (sep == std::string_view::npos) {
          break;
        }
        pos = sep + 1u;
      }
      return out;
    }

    toml::node_view<const toml::node> findFirst(const toml::table& doc, std::initializer_list<std::string_view> paths) {
      for (const std::string_view p : paths) {
        auto nv = doc.at_path(p);
        if (nv) {
          return nv;
        }
      }
      return {};
    }

    std::string nodeAsString(toml::node_view<const toml::node> nv) {
      if (!nv) {
        return {};
      }
      if (auto s = nv.value<std::string>()) {
        return *s;
      }
      if (auto i = nv.value<int64_t>()) {
        return std::to_string(*i);
      }
      if (auto d = nv.value<double>()) {
        return std::to_string(*d);
      }
      if (auto b = nv.value<bool>()) {
        return *b ? "true" : "false";
      }
      return {};
    }

    std::vector<std::string> nodeAsList(toml::node_view<const toml::node> nv) {
      std::vector<std::string> out;
      if (!nv) {
        return out;
      }
      if (const auto* arr = nv.as_array()) {
        for (const auto& elem : *arr) {
          if (auto s = elem.value<std::string>()) {
            out.push_back(*s);
          } else if (auto i = elem.value<int64_t>()) {
            out.push_back(std::to_string(*i));
          }
        }
        return out;
      }
      if (auto s = nv.value<std::string>()) {
        return splitCsvOrSemi(*s);
      }
      if (const std::string scalar = nodeAsString(nv); !scalar.empty()) {
        out.push_back(scalar);
      }
      return out;
    }

    std::string joinList(const std::vector<std::string>& items, bool quote) {
      std::string out;
      for (std::size_t i = 0; i < items.size(); ++i) {
        if (i > 0) {
          out.push_back(' ');
        }
        out += quote ? cmakeQuote(items[i]) : items[i];
      }
      return out;
    }

    bool dirHasFontFiles(const std::filesystem::path& dir) noexcept {
      std::error_code ec;
      if (!std::filesystem::is_directory(dir, ec) || ec) {
        return false;
      }
      for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (ec) {
          break;
        }
        if (!entry.is_regular_file(ec) || ec) {
          continue;
        }
        const std::string ext = toLowerAscii(pathToUtf8(entry.path().extension()));
        if (ext == ".ttf" || ext == ".otf" || ext == ".woff2" || ext == ".woff" || ext == ".fmts") {
          return true;
        }
      }
      return false;
    }

    std::string renderConfigCmake(const toml::table& doc,
                                  const std::filesystem::path& project_dir,
                                  std::string_view source_name,
                                  std::string& err_out) {
      std::vector<std::pair<std::string, std::string>> entries;

      auto addScalar = [&](const char* cmake_key, toml::node_view<const toml::node> nv, bool upper = false) {
        const std::string s = std::string(trimView(nodeAsString(nv)));
        if (s.empty()) {
          return;
        }
        entries.emplace_back(cmake_key, upper ? toUpperAscii(s) : cmakeQuote(s));
      };

      auto addBool = [&](const char* cmake_key, toml::node_view<const toml::node> nv) {
        if (!nv) {
          return;
        }
        if (auto b = nv.value<bool>()) {
          entries.emplace_back(cmake_key, *b ? "ON" : "OFF");
        }
      };

      auto addList = [&](const char* cmake_key, toml::node_view<const toml::node> nv, bool quote = false) {
        const auto items = nodeAsList(nv);
        if (items.empty()) {
          return;
        }
        entries.emplace_back(cmake_key, joinList(items, quote));
      };

      if (auto std_nv = findFirst(doc, {"engine.standard", "build.standard", "standard"})) {
        const std::string std_str = nodeAsString(std_nv);
        if (std_str != "20" && std_str != "23" && std_str != "26" && std_str != "29") {
          err_out = "Invalid C++ standard '" + std_str + "'; expected 20, 23, 26, or 29.";
          return {};
        }
        entries.emplace_back("STANDARD", std_str);
      }

      addList("BACKEND", findFirst(doc, {"engine.backend", "build.backend", "backend"}));
      addScalar("SHADER_TIERS", findFirst(doc, {"engine.shader_tiers", "build.shader_tiers", "shader_tiers"}), true);
      addScalar("BLUR_QUALITY", findFirst(doc, {"engine.blur_quality", "build.blur_quality", "blur_quality"}), true);
      addScalar("BLUR_HALF_PRECISION",
                findFirst(doc, {"engine.blur_half_precision", "build.blur_half_precision", "blur_half_precision"}),
                true);

      addList("KITS", findFirst(doc, {"kits.enabled", "kits"}));
      addList("WIDGETS", findFirst(doc, {"engine.widgets", "build.widgets", "widgets"}));

      // Deliberately NO MATERIAL_PRESETS / MATERIAL_ICON_VECTOR_FALLBACK flags — linker GC handles dead code.
      struct BoolSpec {
        const char* cmake_key;
        const char* k1;
        const char* k2;
        const char* k3;
      };
      constexpr BoolSpec kBoolSpecs[] = {
          {"STRIP_UNUSED", "engine.strip_unused", "build.strip_unused", "strip_unused"},
          {"SHADER_AUTO_PRUNE", "engine.shader_auto_prune", "build.shader_auto_prune", "shader_auto_prune"},
          {"TRACEQL", "engine.traceql", "build.traceql", "traceql"},
          {"TESTS", "engine.tests", "build.tests", "tests"},
          {"TEXT", "features.text", "engine.text", "text"},
          {"SVG", "features.svg", "engine.svg", "svg"},
          {"BLIT", "features.blit", "engine.blit", "blit"},
          {"MSDF", "features.msdf", "engine.msdf", "msdf"},
          {"FREETYPE", "features.freetype", "engine.freetype", "freetype"},
          {"HARFBUZZ", "features.harfbuzz", "engine.harfbuzz", "harfbuzz"},
          {"WOFF2", "features.woff2", "engine.woff2", "woff2"},
          {"DEFAULT_FONTS", "assets.default_fonts", "assets.embed_default_fonts", "default_fonts"},
          {"SYSTEM_FONTS", "assets.system_fonts", "engine.system_fonts", "system_fonts"},
          {"DEFAULT_IMAGES", "assets.default_images", "assets.embed_default_images", "default_images"},
      };
      for (const auto& bs : kBoolSpecs) {
        addBool(bs.cmake_key, findFirst(doc, {bs.k1, bs.k2, bs.k3}));
      }

      auto resolveCmakePath = [](std::string_view raw) -> std::string {
        std::string p(trimView(raw));
        std::replace(p.begin(), p.end(), '\\', '/');
        if (p.empty() || p.front() == '/' || p.starts_with("${") || p.starts_with("$<") ||
            (p.size() >= 2u && std::isalpha(static_cast<unsigned char>(p[0])) && p[1] == ':')) {
          return p;
        }
        return "${CMAKE_SOURCE_DIR}/" + p;
      };

      auto addPathList = [&](const char* cmake_key, toml::node_view<const toml::node> nv) {
        auto items = nodeAsList(nv);
        if (items.empty()) {
          return;
        }
        for (auto& item : items) {
          item = resolveCmakePath(item);
        }
        entries.emplace_back(cmake_key, joinList(items, true));
      };

      const std::string mode = toLowerAscii(trimView(nodeAsString(findFirst(doc, {"assets.mode", "assets_mode"}))));
      const bool has_fpak_section =
          static_cast<bool>(doc.at_path("assets.fpak")) || static_cast<bool>(doc.at_path("fpak"));
      if (mode == "fpak" || has_fpak_section) {
        if (auto out_nv = findFirst(doc, {"assets.fpak.output", "fpak.output"})) {
          const std::string out_s = resolveCmakePath(nodeAsString(out_nv));
          if (!out_s.empty()) {
            entries.emplace_back("FPAK_OUTPUT", cmakeQuote(out_s));
          }
        }
        addScalar("FPAK_KEY", findFirst(doc, {"assets.fpak.key", "fpak.key"}));
        addBool("FPAK_NO_SIGN", findFirst(doc, {"assets.fpak.no_sign", "fpak.no_sign"}));
        addBool("FPAK_PRESERVE_DIRS", findFirst(doc, {"assets.fpak.preserve_dirs", "fpak.preserve_dirs"}));
        addPathList("FPAK_ASSETS", findFirst(doc, {"assets.fpak.assets", "fpak.assets"}));
        addPathList("FPAK_FILES", findFirst(doc, {"assets.fpak.files", "fpak.files"}));
        addPathList("FPAK_FONTS", findFirst(doc, {"assets.fpak.fonts", "fpak.fonts"}));
        addPathList("FPAK_FONT_FILES", findFirst(doc, {"assets.fpak.font_files", "fpak.font_files"}));
        addPathList("FPAK_SHADERS", findFirst(doc, {"assets.fpak.shaders", "fpak.shaders"}));
        addPathList("FPAK_SHADER_FILES", findFirst(doc, {"assets.fpak.shader_files", "fpak.shader_files"}));
        addPathList("FPAK_PIPELINES", findFirst(doc, {"assets.fpak.pipelines", "fpak.pipelines"}));
        addPathList("FPAK_PIPELINE_FILES", findFirst(doc, {"assets.fpak.pipeline_files", "fpak.pipeline_files"}));
        addList("FPAK_EXCLUDE", findFirst(doc, {"assets.fpak.exclude", "fpak.exclude"}), true);
      } else {
        addPathList("EXTRA_FONTS", doc.at_path("assets.extra_fonts"));
        addPathList("EXTRA_FONT_FILES", doc.at_path("assets.extra_font_files"));
        addPathList("EXTRA_IMAGES", doc.at_path("assets.extra_images"));
        addPathList("EXTRA_ASSETS", doc.at_path("assets.extra_assets"));
      }

      if (doc.at_path("assets.msdf") || doc.at_path("msdf")) {
        addScalar("MSDF_BAKE_QUALITY", findFirst(doc, {"assets.msdf.quality", "msdf.quality"}));
        addScalar("MSDF_BAKE_ATLAS_SIZE", findFirst(doc, {"assets.msdf.atlas_size", "msdf.atlas_size"}));
        addScalar("MSDF_BAKE_GLYPH_SCALE", findFirst(doc, {"assets.msdf.glyph_scale", "msdf.glyph_scale"}));
        addScalar("MSDF_BAKE_PX_RANGE", findFirst(doc, {"assets.msdf.px_range", "msdf.px_range"}));
        addScalar("MSDF_BAKE_COLORING", findFirst(doc, {"assets.msdf.coloring", "msdf.coloring"}));
        addScalar("MSDF_BAKE_CHARSET", findFirst(doc, {"assets.msdf.charset", "msdf.charset"}));
        addScalar("MSDF_BAKE_STORAGE", findFirst(doc, {"assets.msdf.storage", "msdf.storage"}));
        addList("MSDF_BAKE_FONTS", findFirst(doc, {"assets.msdf.fonts", "msdf.fonts"}), true);
        addList("MSDF_BAKE_VARIATIONS", findFirst(doc, {"assets.msdf.variations", "msdf.variations"}), true);
      }

      std::string out = "# Generated by `reflet config sync` from ";
      out += source_name;
      out += ". Do not edit by hand.\n";
      const std::string storage =
          toLowerAscii(trimView(doc.at_path("toolchain.storage").value_or(std::string("global"))));
      if (storage == "project") {
        std::string cache_rel = doc.at_path("toolchain.cache_dir").value_or(std::string(".reflet"));
        if (cache_rel.empty()) {
          cache_rel = ".reflet";
        }
        cache_rel = replaceAll(cache_rel, "\\", "/");
        out += "set(REFLET_CACHE_DIR \"${CMAKE_CURRENT_LIST_DIR}/" + cache_rel +
               "\" CACHE PATH \"Project-local Reflet cache\" FORCE)\n\n";
      }
      out += "reflet_configure(\n";
      for (const auto& [k, v] : entries) {
        out += "  " + k + " " + v + "\n";
      }
      out += ")\n";

      // Wire [fonts] section from reflet.toml.
      const FontsConfig fonts_cfg = readFontsConfig(doc);
      const std::string font_dir_rel = fonts_cfg.dir.empty() ? std::string(kDefaultFontDir) : fonts_cfg.dir;
      const std::filesystem::path font_dir_abs = std::filesystem::path(font_dir_rel).is_absolute()
                                                     ? std::filesystem::path(font_dir_rel)
                                                     : (project_dir / font_dir_rel);
      const bool has_font_files = dirHasFontFiles(font_dir_abs);
      if (has_font_files || !fonts_cfg.default_family.empty()) {
        out += "\n# Font settings synced from [fonts] in ";
        out += source_name;
        out += "\n";
        if (has_font_files) {
          const std::string quoted_dir = cmakeQuote(pathToGenericUtf8(std::filesystem::path(font_dir_rel)));
          out += "list(APPEND REFLET_EXTRA_FONT_DIRS " + quoted_dir + ")\n";
        }
        if (!fonts_cfg.default_family.empty()) {
          out += "set(REFLET_DEFAULT_FONT_FAMILY \"" + replaceAll(fonts_cfg.default_family, "\"", "\\\"") +
                 "\" CACHE STRING \"Default font family\")\n";
        }
      }
      return out;
    }

  }  // namespace

  bool syncConfigFile(const std::filesystem::path& toml_path,
                      const std::filesystem::path& out_path,
                      std::string& err_out) {
    toml::table doc;
    if (!loadTomlFile(toml_path, doc, err_out)) {
      return false;
    }
    const std::filesystem::path project_dir =
        toml_path.parent_path().empty() ? std::filesystem::path(".") : toml_path.parent_path();
    const std::string rendered = renderConfigCmake(doc, project_dir, pathToUtf8(toml_path.filename()), err_out);
    if (!err_out.empty()) {
      return false;
    }
    if (!writeAllText(out_path, rendered)) {
      err_out = "Failed to write output file: " + pathToUtf8(out_path);
      return false;
    }
    return true;
  }

  bool syncDepsCmakeFile(const std::filesystem::path& toml_path,
                         const std::filesystem::path& out_path,
                         std::string& err_out) {
    toml::table doc;
    if (!loadTomlFile(toml_path, doc, err_out)) {
      return false;
    }
    std::string out =
        "# Generated by `reflet config sync` from " + pathToUtf8(toml_path.filename()) + ". Do not edit by hand.\n";
    out += "if(NOT TARGET reflet_project_deps)\n  add_library(reflet_project_deps INTERFACE)\nendif()\n";

    if (const auto* deps = doc["dependencies"].as_array()) {
      for (const auto& elem : *deps) {
        const auto* tbl = elem.as_table();
        if (!tbl) {
          continue;
        }
        const std::string name = (*tbl)["name"].value_or(std::string());
        const std::string source = toLowerAscii(trimView((*tbl)["source"].value_or(std::string("local"))));
        if (name.empty()) {
          continue;
        }
        const std::string target = (*tbl)["cmake_target"].value_or(name);
        const std::string pkg = (*tbl)["cmake_package"].value_or(name);
        std::string safe_id = name;
        for (char& c : safe_id) {
          if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_') {
            c = '_';
          }
        }
        out += "\n# Dependency: " + name + " (" + source + ")\n";
        if (const auto* opt_tbl = (*tbl)["options"].as_table()) {
          for (const auto& [ok, ov] : *opt_tbl) {
            if (auto b = ov.value<bool>()) {
              out += "set(" + std::string(ok.str()) + " " + (*b ? "ON" : "OFF") + " CACHE BOOL \"\" FORCE)\n";
            } else if (auto i = ov.value<int64_t>()) {
              out += "set(" + std::string(ok.str()) + " \"" + std::to_string(*i) + "\" CACHE STRING \"\" FORCE)\n";
            } else if (auto s = ov.value<std::string>()) {
              out += "set(" + std::string(ok.str()) + " " + cmakeQuote(*s) + " CACHE STRING \"\" FORCE)\n";
            }
          }
        }
        if (source == "local" || source == "submodule") {
          std::string path_s = (*tbl)["path"].value_or(std::string("third_party/" + name));
          path_s = replaceAll(path_s, "\\", "/");
          std::string expr = path_s;
          if (!std::filesystem::path(path_s).is_absolute() && !path_s.starts_with("${")) {
            expr = "${CMAKE_CURRENT_SOURCE_DIR}/" + path_s;
          }
          out += "if(NOT TARGET " + target + " AND EXISTS \"" + expr + "/CMakeLists.txt\")\n";
          out += "  add_subdirectory(\"" + expr + "\" \"${CMAKE_BINARY_DIR}/deps/" + safe_id + "\" EXCLUDE_FROM_ALL)\n";
          out += "endif()\n";
          out += "if(TARGET " + target + ")\n  target_link_libraries(reflet_project_deps INTERFACE " + target +
                 ")\nendif()\n";
        } else if (source == "git") {
          const std::string repo = (*tbl)["repo"].value_or(std::string());
          const std::string ref = (*tbl)["ref"].value_or(std::string("main"));
          if (!repo.empty()) {
            out += "if(NOT TARGET " + target + ")\n";
            out += "  include(FetchContent)\n";
            out += "  FetchContent_Declare(\n    dep_" + safe_id + "\n    GIT_REPOSITORY " + cmakeQuote(repo) +
                   "\n    GIT_TAG " + cmakeQuote(ref) + "\n    GIT_SHALLOW TRUE\n  )\n";
            out += "  FetchContent_MakeAvailable(dep_" + safe_id + ")\n";
            out += "endif()\n";
            out += "if(TARGET " + target + ")\n  target_link_libraries(reflet_project_deps INTERFACE " + target +
                   ")\nendif()\n";
          }
        } else if (source == "find_package") {
          out += "find_package(" + pkg + " REQUIRED)\n";
          out += "target_link_libraries(reflet_project_deps INTERFACE " + target + ")\n";
        }
      }
    }

    if (!writeAllText(out_path, out)) {
      err_out = "Failed to write output file: " + pathToUtf8(out_path);
      return false;
    }
    return true;
  }

  int runConfigSyncCommand(const std::filesystem::path& toml_path, const std::filesystem::path& out_path) {
    const std::filesystem::path proj_dir =
        toml_path.parent_path().empty() ? std::filesystem::path(".") : toml_path.parent_path();
    activateProjectCacheFromToml(proj_dir);

    std::string err;
    {
      toml::table warn_doc;
      std::string werr;
      if (loadTomlFile(toml_path, warn_doc, werr)) {
        emitSchemaWarnings(warn_doc, proj_dir);
      }
    }
    if (!syncConfigFile(toml_path, out_path, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    CliContext ctx;
    const std::filesystem::path base_dir =
        out_path.parent_path().empty() ? toml_path.parent_path() : out_path.parent_path();
    const std::filesystem::path kits_out = base_dir / "reflet.kits.cmake";
    if (!syncKitsCmakeFile(ctx, toml_path, kits_out, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    const std::filesystem::path deps_out = base_dir / "reflet.deps.cmake";
    if (!syncDepsCmakeFile(toml_path, deps_out, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    std::string lock_err;
    if (!writeProjectLockfile(ctx, toml_path, lock_err)) {
      std::fprintf(stderr, "WARNING: Failed updating reflet.lock: %s\n", lock_err.c_str());
    }
    const std::filesystem::path bootstrap_path = base_dir / "cmake" / "reflet_bootstrap.cmake";
    std::error_code ec;
    if (std::filesystem::is_regular_file(bootstrap_path, ec) && !ec) {
      if (!syncBootstrapCmakeFromToml(ctx, toml_path, err)) {
        std::fprintf(stderr, "ERROR: %s\n", err.c_str());
        return 1;
      }
      if (!syncPlatformIdentitiesFromToml(ctx, toml_path, err)) {
        std::fprintf(stderr, "ERROR: %s\n", err.c_str());
        return 1;
      }
      std::printf("Generated %s, %s, %s, and %s from %s (platform identities synced)\n", pathToUtf8(out_path).c_str(),
                  pathToUtf8(kits_out).c_str(), pathToUtf8(deps_out).c_str(), pathToUtf8(bootstrap_path).c_str(),
                  pathToUtf8(toml_path).c_str());
      return 0;
    }
    std::printf("Generated %s, %s, and %s from %s\n", pathToUtf8(out_path).c_str(), pathToUtf8(kits_out).c_str(),
                pathToUtf8(deps_out).c_str(), pathToUtf8(toml_path).c_str());
    return 0;
  }

}  // namespace reflet::cli

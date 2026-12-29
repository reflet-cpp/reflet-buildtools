#include "cli/github/registry/kit_manifest.h"

#include "cli/github/registry/registry.h"
#include "cli/platform/paths.h"
#include "compiler/util/schema_registry.h"

#include <algorithm>
#include <cctype>
#include <regex>
#include <sstream>
#include <system_error>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;

    std::string toPascalCase(std::string_view s) {
      std::string out;
      bool cap = true;
      for (const char c : s) {
        if (c == '_' || c == '-' || c == '.') {
          cap = true;
        } else if (cap) {
          out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
          cap = false;
        } else {
          out.push_back(c);
        }
      }
      return out;
    }

    std::string sanitizeSlug(std::string_view s) {
      std::string out;
      out.reserve(s.size());
      for (const unsigned char c : s) {
        if (std::isalnum(c) != 0 || c == '_') {
          out.push_back(static_cast<char>(std::tolower(c)));
        } else {
          out.push_back('_');
        }
      }
      if (out.empty()) {
        out = "kit";
      }
      return out;
    }

    std::string tomlStr(const toml::table& tbl, std::string_view key, std::string_view fallback = {}) {
      if (auto v = tbl.get_as<std::string>(key)) {
        return v->get();
      }
      return std::string(fallback);
    }

    std::string tomlQuote(std::string_view s) {
      std::string out;
      out.push_back('"');
      for (const char c : s) {
        if (c == '\\' || c == '"') {
          out.push_back('\\');
        }
        out.push_back(c);
      }
      out.push_back('"');
      return out;
    }

    std::string cmakeEscapePath(std::string_view p) {
      std::string out;
      out.reserve(p.size());
      for (const char c : p) {
        if (c == '\\') {
          out.push_back('/');
        } else if (c == '"') {
          out += "\\\"";
        } else {
          out.push_back(c);
        }
      }
      return out;
    }

    std::string formatCustomKitBlock(const CustomKitEntry& e) {
      std::ostringstream oss;
      oss << "[[kits.custom]]\n";
      oss << "id = " << tomlQuote(e.id) << "\n";
      oss << "source = " << tomlQuote(e.source) << "\n";
      if (!e.path.empty()) {
        oss << "path = " << tomlQuote(e.path) << "\n";
      }
      if (!e.repo.empty()) {
        oss << "repo = " << tomlQuote(e.repo) << "\n";
      }
      if (!e.ref.empty()) {
        oss << "ref = " << tomlQuote(e.ref) << "\n";
      }
      if (!e.cmake_target.empty()) {
        oss << "cmake_target = " << tomlQuote(e.cmake_target) << "\n";
      }
      if (!e.cmake_package.empty()) {
        oss << "cmake_package = " << tomlQuote(e.cmake_package) << "\n";
      }
      if (!e.headers_prefix.empty()) {
        oss << "headers_prefix = " << tomlQuote(e.headers_prefix) << "\n";
      }
      if (!e.version.empty()) {
        oss << "version = " << tomlQuote(e.version) << "\n";
      }
      return oss.str();
    }

    // Strips all existing [[kits.custom]] table blocks from TOML text so we can re-emit cleanly.
    std::string stripCustomKitBlocks(std::string_view text) {
      std::string out;
      out.reserve(text.size());
      std::size_t pos = 0;
      bool skipping = false;
      while (pos < text.size()) {
        const std::size_t nl = text.find('\n', pos);
        const std::size_t end = (nl == std::string_view::npos) ? text.size() : nl + 1u;
        const std::string_view line = text.substr(pos, end - pos);
        const std::string_view trimmed = trimView(line);
        if (!trimmed.empty() && trimmed.front() == '[') {
          skipping = (trimmed == "[[kits.custom]]");
        }
        if (!skipping) {
          out.append(line.data(), line.size());
        }
        pos = end;
      }
      while (!out.empty() && out.back() == '\n') {
        out.pop_back();
      }
      if (!out.empty()) {
        out.push_back('\n');
      }
      return out;
    }

    std::string deriveIdFromUrlOrPath(std::string_view spec) {
      std::string s(spec);
      while (!s.empty() && (s.back() == '/' || s.back() == '\\')) {
        s.pop_back();
      }
      const std::size_t slash = s.find_last_of("/:\\");
      std::string base = (slash == std::string::npos) ? s : s.substr(slash + 1u);
      if (base.size() > 4u && base.substr(base.size() - 4u) == ".git") {
        base.resize(base.size() - 4u);
      }
      if (base.rfind("reflet-", 0) == 0 && base.size() > 7u) {
        base = base.substr(7u);
      }
      return toLowerAscii(base);
    }

  }  // namespace

  bool isGitUrl(std::string_view spec) noexcept {
    return spec.rfind("https://", 0) == 0 || spec.rfind("http://", 0) == 0 || spec.rfind("ssh://", 0) == 0 ||
           spec.rfind("git://", 0) == 0 || spec.rfind("git@", 0) == 0 ||
           (spec.size() > 4u && spec.substr(spec.size() - 4u) == ".git");
  }

  bool isPathLike(std::string_view spec) noexcept {
    if (spec.empty() || isGitUrl(spec)) {
      return false;
    }
    if (spec.find('/') != std::string_view::npos || spec.find('\\') != std::string_view::npos || spec == "." ||
        spec == "..") {
      return true;
    }
    std::error_code ec;
    return fs::is_directory(fs::path(spec), ec) && !ec;
  }

  bool loadKitManifest(const fs::path& kit_dir, KitManifest& out, std::string& err_out) {
    const fs::path manifest_path = kit_dir / "reflet-kit.toml";
    toml::table doc;
    if (!loadTomlFile(manifest_path, doc, err_out)) {
      return false;
    }
    KitManifest m;
    m.schema = static_cast<int>(doc.get_as<int64_t>("schema")
                                    ? doc.get_as<int64_t>("schema")->get()
                                    : static_cast<int64_t>(reflet::compiler::kitManifestSchemaVersion()));
    m.id = tomlStr(doc, "id");
    m.name = tomlStr(doc, "name", m.id);
    m.version = tomlStr(doc, "version");
    m.kind = tomlStr(doc, "kind", "external");
    m.description = tomlStr(doc, "description");
    m.repo = tomlStr(doc, "repo");
    m.cmake_target = tomlStr(doc, "cmake_target");
    m.cmake_package = tomlStr(doc, "cmake_package");
    m.headers_prefix = tomlStr(doc, "headers_prefix");
    m.upstream = tomlStr(doc, "upstream");
    if (auto abi = doc.get_as<int64_t>("min_reflet_abi")) {
      m.min_reflet_abi = static_cast<uint32_t>(std::max<int64_t>(0, abi->get()));
    }
    if (const auto* deps = doc.get_as<toml::array>("depends")) {
      for (const auto& d : *deps) {
        if (auto s = d.value<std::string>()) {
          m.depends.push_back(*s);
        }
      }
    }
    m.root_dir = kit_dir;
    if (m.id.empty()) {
      err_out = "reflet-kit.toml missing required 'id' field: " + pathToUtf8(manifest_path);
      return false;
    }
    if (m.cmake_target.empty()) {
      m.cmake_target = "Reflet::Kit::" + toPascalCase(m.id);
    }
    out = std::move(m);
    return true;
  }

  bool inferKitFromCMake(const fs::path& kit_dir,
                         std::string_view id_override,
                         std::string_view target_override,
                         KitManifest& out,
                         std::string& err_out) {
    const fs::path cm_path = kit_dir / "CMakeLists.txt";
    const auto text = readAllText(cm_path);
    if (!text) {
      err_out = "No reflet-kit.toml or CMakeLists.txt found in " + pathToUtf8(kit_dir);
      return false;
    }

    KitManifest m;
    m.root_dir = kit_dir;
    m.id = id_override.empty() ? deriveIdFromUrlOrPath(pathToUtf8(kit_dir)) : std::string(id_override);
    m.cmake_target = std::string(target_override);

    try {
      // Inspect `reflet_add_kit(<name> ... ALIAS <target> ...)` or `add_library(<target> ALIAS ...)`
      const std::regex alias_re(R"(add_library\s*\(\s*([A-Za-z0-9_:\.-]+)\s+ALIAS\s+([A-Za-z0-9_:\.-]+))");
      std::smatch match;
      if (m.cmake_target.empty() && std::regex_search(*text, match, alias_re)) {
        m.cmake_target = match[1].str();
      }
      const std::regex kit_re(R"(reflet_add_kit\s*\(([\s\S]*?)\))");
      if (std::regex_search(*text, match, kit_re)) {
        const std::string body = match[1].str();
        const std::regex name_re(R"(\bNAME\s+([A-Za-z0-9_-]+))");
        const std::regex target_re(R"(\bTARGET\s+([A-Za-z0-9_:-]+))");
        const std::regex kit_alias_re(R"(\bALIAS\s+([A-Za-z0-9_:-]+))");
        std::smatch km;
        if (id_override.empty() && std::regex_search(body, km, name_re)) {
          m.id = toLowerAscii(km[1].str());
        }
        if (m.cmake_target.empty() && std::regex_search(body, km, kit_alias_re)) {
          m.cmake_target = km[1].str();
        } else if (m.cmake_target.empty() && std::regex_search(body, km, target_re)) {
          m.cmake_target = km[1].str();
        }
      }
    } catch (const std::regex_error&) {
    }

    if (m.id.empty()) {
      err_out = "Unable to infer kit id from " + pathToUtf8(cm_path) + "; pass --id <name>.";
      return false;
    }
    if (m.cmake_target.empty()) {
      m.cmake_target = "Reflet::Kit::" + toPascalCase(m.id);
    }
    m.name = toPascalCase(m.id);
    out = std::move(m);
    return true;
  }

  std::vector<CustomKitEntry> loadCustomKitsFromToml(const toml::table& doc) {
    std::vector<CustomKitEntry> out;
    const auto* arr = doc.at_path("kits.custom").as_array();
    if (!arr) {
      return out;
    }
    for (const auto& node : *arr) {
      const auto* tbl = node.as_table();
      if (!tbl) {
        continue;
      }
      CustomKitEntry e;
      e.id = tomlStr(*tbl, "id");
      if (e.id.empty()) {
        continue;
      }
      e.source = tomlStr(*tbl, "source", "local");
      e.path = tomlStr(*tbl, "path");
      e.repo = tomlStr(*tbl, "repo");
      e.ref = tomlStr(*tbl, "ref");
      e.cmake_target = tomlStr(*tbl, "cmake_target");
      e.cmake_package = tomlStr(*tbl, "cmake_package");
      e.headers_prefix = tomlStr(*tbl, "headers_prefix");
      e.version = tomlStr(*tbl, "version");
      out.push_back(std::move(e));
    }
    return out;
  }

  std::vector<std::string> loadRegistriesFromToml(const toml::table& doc) {
    std::vector<std::string> out;
    auto readArr = [&](const toml::node_view<const toml::node>& nv) {
      if (const auto* arr = nv.as_array()) {
        for (const auto& elem : *arr) {
          if (auto s = elem.value<std::string>(); s && !s->empty()) {
            out.push_back(*s);
          }
        }
      }
    };
    readArr(doc.at_path("registries"));
    readArr(doc.at_path("kits.registries"));
    return out;
  }

  bool syncKitsCmakeFile(const CliContext& ctx,
                         const fs::path& toml_path,
                         const fs::path& out_path,
                         std::string& err_out) {
    toml::table doc;
    if (!loadTomlFile(toml_path, doc, err_out)) {
      return false;
    }

    const auto custom_kits = loadCustomKitsFromToml(doc);
    std::vector<std::string> enabled_kits;
    if (const auto* arr = doc.at_path("kits.enabled").as_array()) {
      for (const auto& elem : *arr) {
        if (auto s = elem.value<std::string>()) {
          if (!s->empty() && toLowerAscii(*s) != "none") {
            enabled_kits.push_back(*s);
          }
        }
      }
    }

    KitRegistry reg;
    std::string reg_err;
    const bool has_reg = loadKitRegistry(ctx, reg, reg_err);
    const std::string source_name = pathToUtf8(toml_path.filename());

    std::ostringstream oss;
    oss << "# Generated by `reflet` from " << source_name << ". Do not edit by hand.\n";
    oss << "# Include this file in CMakeLists.txt and link `reflet_project_kits`.\n\n";
    oss << "if(NOT TARGET reflet_project_kits)\n";
    oss << "  add_library(reflet_project_kits INTERFACE)\n";
    oss << "endif()\n\n";
    oss << "set(_reflet_project_extra_kits \"\")\n";

    struct DeferredFetchKit {
      std::string cmake_name{};
      std::string target{};
      std::string repo{};
      std::string ref{"main"};
    };
    std::vector<DeferredFetchKit> deferred_fetches;

    std::vector<std::string> link_targets;
    auto pushUniqueTarget = [&](const std::string& t) {
      if (!t.empty() && std::find(link_targets.begin(), link_targets.end(), t) == link_targets.end()) {
        link_targets.push_back(t);
      }
    };

    // 1. Registered/enabled kits (local folders first; git fetches deferred until after add_subdirectory(reflet)).
    for (const auto& kit_id : enabled_kits) {
      const KitRegistryEntry* entry = has_reg ? reg.find(kit_id) : nullptr;
      const std::string target =
          (entry && !entry->cmake_target.empty()) ? entry->cmake_target : ("Reflet::Kit::" + toPascalCase(kit_id));
      const bool is_builtin = entry && entry->kind == "builtin";
      if (!is_builtin) {
        oss << "\n# Kit: " << kit_id << "\n";
        oss << "if(NOT TARGET " << target << " AND EXISTS \"${CMAKE_CURRENT_LIST_DIR}/kits/" << kit_id
            << "/CMakeLists.txt\")\n";
        oss << "  list(APPEND _reflet_project_extra_kits \"${CMAKE_CURRENT_LIST_DIR}/kits/" << kit_id << "\")\n";
        oss << "endif()\n";
        if (entry && !entry->repo.empty() && entry->repo != "in-tree") {
          deferred_fetches.push_back(DeferredFetchKit{
              .cmake_name = "reflet_kit_" + sanitizeSlug(kit_id),
              .target = target,
              .repo = entry->repo,
              .ref = "main",
          });
        }
      }
      pushUniqueTarget(target);
    }

    // 2. Unofficial / custom kits from [[kits.custom]]
    for (const auto& ck : custom_kits) {
      const std::string target = ck.cmake_target.empty() ? ("Reflet::Kit::" + toPascalCase(ck.id)) : ck.cmake_target;
      const std::string slug = sanitizeSlug(ck.id);
      oss << "\n# Custom kit: " << ck.id << " (source=" << ck.source << ")\n";
      if (!ck.path.empty()) {
        const fs::path p(ck.path);
        const std::string cmake_path =
            p.is_absolute() ? cmakeEscapePath(ck.path) : ("${CMAKE_CURRENT_LIST_DIR}/" + cmakeEscapePath(ck.path));
        oss << "if(NOT TARGET " << target << " AND EXISTS \"" << cmake_path << "/CMakeLists.txt\")\n";
        oss << "  list(APPEND _reflet_project_extra_kits \"" << cmake_path << "\")\n";
        oss << "endif()\n";
      } else if (!ck.repo.empty()) {
        deferred_fetches.push_back(DeferredFetchKit{
            .cmake_name = "reflet_custom_" + slug,
            .target = target,
            .repo = ck.repo,
            .ref = ck.ref.empty() ? "main" : ck.ref,
        });
      }
      pushUniqueTarget(target);
    }

    oss << "\nif(_reflet_project_extra_kits)\n";
    oss << "  if(DEFINED REFLET_EXTRA_KITS AND NOT \"${REFLET_EXTRA_KITS}\" STREQUAL \"\")\n";
    oss << "    list(APPEND REFLET_EXTRA_KITS ${_reflet_project_extra_kits})\n";
    oss << "  else()\n";
    oss << "    set(REFLET_EXTRA_KITS ${_reflet_project_extra_kits})\n";
    oss << "  endif()\n";
    oss << "  list(REMOVE_DUPLICATES REFLET_EXTRA_KITS)\n";
    oss << "endif()\n\n";

    oss << "function(reflet_link_project_kits target_name)\n";
    for (const auto& df : deferred_fetches) {
      oss << "  if(NOT TARGET " << df.target << " AND NOT REFLET_OFFLINE)\n";
      oss << "    include(FetchContent)\n";
      oss << "    FetchContent_Declare(" << df.cmake_name << " GIT_REPOSITORY \"" << df.repo << "\" GIT_TAG \""
          << df.ref << "\" GIT_SHALLOW TRUE)\n";
      oss << "    FetchContent_MakeAvailable(" << df.cmake_name << ")\n";
      oss << "  endif()\n";
    }
    for (const auto& t : link_targets) {
      oss << "  if(TARGET " << t << ")\n";
      oss << "    target_link_libraries(${target_name} INTERFACE " << t << ")\n";
      oss << "  endif()\n";
    }
    oss << "endfunction()\n\n";
    oss << "# Call reflet_link_project_kits(reflet_project_kits) after add_subdirectory(reflet).\n";
    oss << "if(TARGET Reflet::Ui OR TARGET RefletUi)\n";
    oss << "  reflet_link_project_kits(reflet_project_kits)\n";
    oss << "endif()\n";

    if (!writeAllText(out_path, oss.str())) {
      err_out = "Failed to write " + pathToUtf8(out_path);
      return false;
    }
    return true;
  }

  bool upsertCustomKitInToml(const fs::path& toml_path, const CustomKitEntry& entry, std::string& err_out) {
    toml::table doc;
    if (!loadTomlFile(toml_path, doc, err_out)) {
      return false;
    }
    const auto text = readAllText(toml_path);
    if (!text) {
      err_out = "Failed to read " + pathToUtf8(toml_path);
      return false;
    }

    auto customs = loadCustomKitsFromToml(doc);
    bool replaced = false;
    for (auto& existing : customs) {
      if (existing.id == entry.id) {
        existing = entry;
        replaced = true;
        break;
      }
    }
    if (!replaced) {
      customs.push_back(entry);
    }

    std::string rebuilt = stripCustomKitBlocks(*text);
    for (const auto& ck : customs) {
      rebuilt += "\n" + formatCustomKitBlock(ck);
    }
    if (!writeAllText(toml_path, rebuilt)) {
      err_out = "Failed to write " + pathToUtf8(toml_path);
      return false;
    }
    return true;
  }

  bool removeKitFromToml(const fs::path& toml_path,
                         std::string_view kit_id,
                         std::optional<CustomKitEntry>& removed_custom_out,
                         bool& removed_any_out,
                         std::string& err_out) {
    removed_custom_out.reset();
    removed_any_out = false;

    toml::table doc;
    if (!loadTomlFile(toml_path, doc, err_out)) {
      return false;
    }
    const auto text = readAllText(toml_path);
    if (!text) {
      err_out = "Failed to read " + pathToUtf8(toml_path);
      return false;
    }

    auto customs = loadCustomKitsFromToml(doc);
    std::vector<CustomKitEntry> kept_customs;
    for (auto& ck : customs) {
      if (ck.id == kit_id) {
        removed_custom_out = ck;
        removed_any_out = true;
      } else {
        kept_customs.push_back(std::move(ck));
      }
    }

    std::string rebuilt = stripCustomKitBlocks(*text);

    // Also drop from [kits].enabled if listed there.
    if (const auto* arr = doc.at_path("kits.enabled").as_array()) {
      std::vector<std::string> enabled;
      bool dropped_enabled = false;
      for (const auto& elem : *arr) {
        if (auto s = elem.value<std::string>()) {
          if (*s == kit_id) {
            dropped_enabled = true;
            removed_any_out = true;
          } else {
            enabled.push_back(*s);
          }
        }
      }
      if (dropped_enabled) {
        std::string new_arr = "enabled = [";
        if (enabled.empty()) {
          new_arr += "\"NONE\"";
        } else {
          for (std::size_t i = 0; i < enabled.size(); ++i) {
            if (i > 0) {
              new_arr += ", ";
            }
            new_arr += tomlQuote(enabled[i]);
          }
        }
        new_arr += "]";
        const std::size_t kits_hdr = rebuilt.find("[kits]");
        if (kits_hdr != std::string::npos) {
          const std::size_t en_pos = rebuilt.find("enabled", kits_hdr);
          const std::size_t next_sec = rebuilt.find("\n[", kits_hdr + 6u);
          if (en_pos != std::string::npos && (next_sec == std::string::npos || en_pos < next_sec)) {
            const std::size_t eol = rebuilt.find('\n', en_pos);
            rebuilt.replace(en_pos, (eol == std::string::npos ? rebuilt.size() : eol) - en_pos, new_arr);
          }
        }
      }
    }

    for (const auto& ck : kept_customs) {
      rebuilt += "\n" + formatCustomKitBlock(ck);
    }

    if (!removed_any_out) {
      return true;
    }
    if (!writeAllText(toml_path, rebuilt)) {
      err_out = "Failed to write " + pathToUtf8(toml_path);
      return false;
    }
    return true;
  }

}  // namespace reflet::cli

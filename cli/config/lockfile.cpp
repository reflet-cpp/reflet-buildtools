#include "cli/config/lockfile.h"

#include "cli/config/schema_migration.h"
#include "cli/github/registry/registry.h"
#include "cli/github/release/toolchain_versions.h"
#include "cli/platform/paths.h"

#include <algorithm>
#include <nlohmann/json.hpp>
#include <vector>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;
    using json = nlohmann::json;

  }  // namespace

  std::filesystem::path projectLockfilePath(const fs::path& toml_path) {
    const fs::path dir = toml_path.parent_path().empty() ? fs::path(".") : toml_path.parent_path();
    return dir / std::string(kProjectLockfileName);
  }

  bool writeProjectLockfile(const CliContext& ctx, const fs::path& toml_path, std::string& err_out) {
    toml::table doc;
    if (!loadTomlFile(toml_path, doc, err_out)) {
      return false;
    }

    ToolchainCatalog catalog;
    (void)loadToolchainCatalog(ctx, catalog, false);

    KitRegistry reg;
    std::string reg_err;
    const KitRegistry* reg_ptr = loadKitRegistry(ctx, reg, reg_err) ? &reg : nullptr;

    const std::string storage =
        toLowerAscii(trimView(doc.at_path("toolchain.storage").value_or(std::string("global"))));
    const std::string cache_rel = doc.at_path("toolchain.cache_dir").value_or(std::string(".reflet"));
    const std::string kit_source = toLowerAscii(trimView(doc.at_path("kits.source").value_or(std::string("local"))));
    std::string engine_version = doc.at_path("engine.version").value_or(std::string());
    std::string engine_ref = doc.at_path("engine.ref").value_or(std::string());
    if (engine_version.empty()) {
      engine_version = catalog.engine_version.empty() ? std::string("2026.0.2-alpha.1") : catalog.engine_version;
    }
    if (engine_ref.empty()) {
      engine_ref = catalog.engine_tag.empty() ? ("v" + engine_version) : catalog.engine_tag;
    }

    std::string engine_repo =
        catalog.engine_repo.empty() ? std::string("https://github.com/reflet-cpp/reflet.git") : catalog.engine_repo;

    json kits_arr = json::array();
    if (const auto* arr = doc.at_path("kits.enabled").as_array()) {
      for (const auto& elem : *arr) {
        auto id_opt = elem.value<std::string>();
        if (!id_opt || toLowerAscii(*id_opt) == "none") {
          continue;
        }
        const std::string& id = *id_opt;
        json entry = {{"id", id}, {"source", kit_source}};
        if (reg_ptr) {
          if (const KitRegistryEntry* k = reg_ptr->find(id)) {
            if (!k->repo.empty()) {
              entry["repo"] = k->repo;
            }
            if (!k->cmake_target.empty()) {
              entry["target"] = k->cmake_target;
            }
            entry["ref"] = engine_ref;
          }
        }
        kits_arr.push_back(std::move(entry));
      }
    }
    if (const auto* custom_arr = doc.at_path("kits.custom").as_array()) {
      for (const auto& elem : *custom_arr) {
        const auto* tbl = elem.as_table();
        if (!tbl) {
          continue;
        }
        json entry = {
            {"id", (*tbl)["id"].value_or(std::string())},
            {"source", (*tbl)["source"].value_or(std::string("local"))},
        };
        if (auto v = (*tbl)["repo"].value<std::string>(); v && !v->empty()) {
          entry["repo"] = *v;
        }
        if (auto v = (*tbl)["path"].value<std::string>(); v && !v->empty()) {
          entry["path"] = *v;
        }
        if (auto v = (*tbl)["ref"].value<std::string>(); v && !v->empty()) {
          entry["ref"] = *v;
        }
        if (auto v = (*tbl)["cmake_target"].value<std::string>(); v && !v->empty()) {
          entry["target"] = *v;
        }
        kits_arr.push_back(std::move(entry));
      }
    }

    json deps_arr = json::array();
    if (const auto* darr = doc["dependencies"].as_array()) {
      for (const auto& elem : *darr) {
        const auto* tbl = elem.as_table();
        if (!tbl) {
          continue;
        }
        json entry = {
            {"name", (*tbl)["name"].value_or(std::string())},
            {"source", (*tbl)["source"].value_or(std::string("local"))},
        };
        for (const char* field : {"repo", "path", "ref", "cmake_package", "cmake_target"}) {
          if (auto v = (*tbl)[field].value<std::string>(); v && !v->empty()) {
            entry[field] = *v;
          }
        }
        deps_arr.push_back(std::move(entry));
      }
    }

    json tools_obj = json::object();
    for (const auto& t : catalog.tools) {
      if (!t.version.empty()) {
        tools_obj[t.id] = t.version;
      }
    }
    if (!tools_obj.contains("refletc")) {
      tools_obj["refletc"] = "1.0.0";
    }
    if (!tools_obj.contains("keepsync")) {
      tools_obj["keepsync"] = "0.2.0";
    }

    json lock = {
        {"schema_version", 1},
        {"project",
         {
             {"name", doc.at_path("project.name").value_or(std::string("app"))},
             {"version", doc.at_path("project.version").value_or(std::string("0.1.0"))},
             {"manifest_schema_version",
              static_cast<int>(doc["schema_version"].value_or(int64_t{kCurrentProjectSchemaVersion}))},
         }},
        {"toolchain_storage", (storage == "project") ? "project" : "global"},
        {"cache_dir", cache_rel},
        {"engine",
         {
             {"source", kit_source},
             {"repo", engine_repo},
             {"version", engine_version},
             {"ref", engine_ref},
         }},
        {"tools", std::move(tools_obj)},
        {"kits", std::move(kits_arr)},
        {"dependencies", std::move(deps_arr)},
    };

    const fs::path out_path = projectLockfilePath(toml_path);
    if (!writeAllText(out_path, lock.dump(2) + "\n")) {
      err_out = "Failed writing lockfile: " + pathToUtf8(out_path);
      return false;
    }
    return true;
  }

}  // namespace reflet::cli

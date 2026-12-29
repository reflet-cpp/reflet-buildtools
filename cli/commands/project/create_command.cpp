#include "cli/commands/project/create_command.h"

#include "cli/assets/fonts/font_registry.h"
#include "cli/assets/icons/icon_generator.h"
#include "cli/commands/project/config_command.h"
#include "cli/commands/project/platform_scaffold.h"
#include "cli/config/lockfile.h"
#include "cli/config/schema_migration.h"
#include "cli/github/registry/kit_manifest.h"
#include "cli/github/registry/registry.h"
#include "cli/github/release/toolchain_versions.h"
#include "cli/platform/paths.h"
#include "cli/platform/process.h"
#include "cli/templates/scaffold_guard.h"
#include "cli/templates/template_engine.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <string_view>
#include <system_error>
#include <toml++/toml.hpp>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;
    using json = nlohmann::json;

    bool isValidProjectName(std::string_view name) noexcept {
      if (name.empty() || !std::isalpha(static_cast<unsigned char>(name.front()))) {
        return false;
      }
      for (const unsigned char c : name) {
        if (!std::isalnum(c) && c != '_' && c != '-') {
          return false;
        }
      }
      return true;
    }

    std::string kitTargetName(const KitRegistry* reg, std::string_view kit, bool github_mode) {
      if (reg) {
        if (const KitRegistryEntry* entry = reg->find(kit)) {
          if (!github_mode && !entry->cmake_package.empty()) {
            return entry->cmake_package;
          }
          if (!entry->cmake_target.empty()) {
            return entry->cmake_target;
          }
        }
      }
      const std::string k = toLowerAscii(kit);
      std::string pascal;
      bool cap = true;
      for (const char c : k) {
        if (c == '_' || c == '-') {
          cap = true;
        } else if (cap) {
          pascal.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
          cap = false;
        } else {
          pascal.push_back(c);
        }
      }
      return github_mode ? ("Reflet::Kit::" + pascal) : ("RefletKit" + pascal);
    }

    json buildExternalKitsJson(const std::vector<std::string>& kits, const KitRegistry* reg) {
      json arr = json::array();
      if (!reg) {
        return arr;
      }
      for (const auto& k : kits) {
        const KitRegistryEntry* entry = reg->find(k);
        if (!entry || entry->kind != "external" || entry->repo.empty()) {
          continue;
        }
        const std::string target = entry->cmake_target.empty() ? kitTargetName(reg, k, true) : entry->cmake_target;
        arr.push_back({
            {"name", k},
            {"lower_name", toLowerAscii(k)},
            {"repo", entry->repo},
            {"target", target},
        });
      }
      return arr;
    }

    bool renderAndWriteFile(const fs::path& project_dir,
                            std::string_view tpl_rel,
                            std::string_view out_rel,
                            const json& ctx,
                            ScaffoldPolicy policy,
                            ScaffoldLock& lock,
                            const ScaffoldWriteOptions& write_opts,
                            ScaffoldReport& report,
                            std::string& err_out) {
      std::string rendered;
      if (!renderTemplate(tpl_rel, ctx, rendered, err_out)) {
        return false;
      }
      ScaffoldAction action = ScaffoldAction::Unchanged;
      if (!writeScaffoldFile(project_dir, out_rel, rendered, policy, lock, write_opts, action, err_out)) {
        return false;
      }
      report.record(out_rel, action);
      return true;
    }

  }  // namespace

  bool syncBootstrapCmakeFromToml(const CliContext& ctx, const fs::path& toml_path, std::string& err_out) {
    toml::table doc;
    try {
      doc = toml::parse_file(pathToUtf8(toml_path));
    } catch (const toml::parse_error& e) {
      err_out = "Failed to parse " + pathToUtf8(toml_path) + ": " + std::string(e.description());
      return false;
    }

    const fs::path project_dir = toml_path.parent_path().empty() ? fs::path(".") : toml_path.parent_path();
    const std::string project_name = doc.at_path("project.name").value_or(std::string("app"));
    const std::string target_name = cmakeTargetName(project_name);
    const std::string org = doc.at_path("project.org").value_or(std::string("com.example"));
    const std::string app_id = doc.at_path("project.app_id").value_or(org + "." + projectSlug(project_name));
    const std::string app_version = doc.at_path("project.version").value_or(std::string("0.1.0"));
    const std::string kit_source = doc.at_path("kits.source").value_or(std::string("local"));
    const std::string android_activity_class =
        doc.at_path("android.activity_class").value_or(std::string("dev/reflet/runtime/RefletActivity"));
    const std::string android_log_tag = doc.at_path("android.log_tag").value_or(app_id);
    const std::string toolchain_storage =
        toLowerAscii(trimView(doc.at_path("toolchain.storage").value_or(std::string("global"))));
    const std::string toolchain_cache_dir = doc.at_path("toolchain.cache_dir").value_or(std::string(".reflet"));

    std::vector<std::string> kits;
    if (const auto* arr = doc.at_path("kits.enabled").as_array()) {
      for (const auto& elem : *arr) {
        if (auto s = elem.value<std::string>()) {
          if (toLowerAscii(*s) != "none") {
            kits.push_back(*s);
          }
        }
      }
    }

    std::string reflet_path;
    if (const auto root = ctx.resolveRefletRoot()) {
      reflet_path = pathToUtf8(*root);
    } else {
      reflet_path = "../reflet";
    }

    KitRegistry reg;
    std::string reg_err;
    const KitRegistry* reg_ptr = loadKitRegistry(ctx, reg, reg_err) ? &reg : nullptr;
    ToolchainCatalog tc_catalog;
    (void)loadToolchainCatalog(ctx, tc_catalog, false);
    EngineVersionsInfo eng_ver;
    if (const auto root = ctx.resolveRefletRoot()) {
      (void)loadEngineVersionsJson(*root, eng_ver);
    }
    std::string engine_version = doc.at_path("engine.version").value_or(std::string());
    std::string engine_ref = doc.at_path("engine.ref").value_or(std::string());
    if (engine_version.empty()) {
      engine_version =
          !eng_ver.engine_full.empty()
              ? eng_ver.engine_full
              : (tc_catalog.engine_version.empty() ? std::string("2026.0.2-alpha.1") : tc_catalog.engine_version);
    }
    if (engine_ref.empty()) {
      engine_ref = !eng_ver.engine_tag.empty()
                       ? eng_ver.engine_tag
                       : (tc_catalog.engine_tag.empty() ? ("v" + engine_version) : tc_catalog.engine_tag);
    }

    const json tctx = {
        {"project_name", project_name},
        {"cmake_target", target_name},
        {"slug", projectSlug(project_name)},
        {"app_id", app_id},
        {"app_version", app_version},
        {"android_activity_class", android_activity_class},
        {"android_log_tag", android_log_tag},
        {"kit_source", kit_source},
        {"toolchain_storage", (toolchain_storage == "project") ? "project" : "global"},
        {"toolchain_cache_dir", replaceAll(toolchain_cache_dir.empty() ? ".reflet" : toolchain_cache_dir, "\\", "/")},
        {"reflet_path", replaceAll(reflet_path, "\\", "/")},
        {"engine_repo", tc_catalog.engine_repo.empty() ? std::string("https://github.com/reflet-cpp/reflet.git")
                                                       : tc_catalog.engine_repo},
        {"engine_version", engine_version},
        {"engine_ref", engine_ref},
        {"external_kits", buildExternalKitsJson(kits, reg_ptr)},
    };

    std::string rendered;
    if (!renderTemplate("common/cmake/reflet_bootstrap.cmake.inja", tctx, rendered, err_out)) {
      return false;
    }
    ScaffoldLock lock;
    lock.load(project_dir);
    ScaffoldAction action = ScaffoldAction::Unchanged;
    ScaffoldWriteOptions wopts;
    wopts.is_update = true;
    if (!writeScaffoldFile(project_dir, "cmake/reflet_bootstrap.cmake", rendered, ScaffoldPolicy::Generated, lock,
                           wopts, action, err_out)) {
      return false;
    }
    return lock.save(project_dir, err_out);
  }

  int runCreateCommand(const CliContext& ctx, const CreateOptions& opts) {
    if (!isValidProjectName(opts.name)) {
      std::fprintf(stderr, "ERROR: Invalid project name '%s' (must start with a letter and use [A-Za-z0-9_-]).\n",
                   opts.name.c_str());
      return 1;
    }

    std::vector<std::string> kits;
    for (const auto& raw : opts.kits) {
      std::size_t pos = 0;
      while (pos <= raw.size()) {
        const std::size_t sep = raw.find_first_of(",;", pos);
        const std::size_t len = (sep == std::string::npos) ? (raw.size() - pos) : (sep - pos);
        const std::string tok(trimView(std::string_view(raw.data() + pos, len)));
        if (!tok.empty() && toLowerAscii(tok) != "none" && std::find(kits.begin(), kits.end(), tok) == kits.end()) {
          kits.push_back(tok);
        }
        if (sep == std::string::npos) {
          break;
        }
        pos = sep + 1u;
      }
    }

    if (!opts.kits_specified) {
      if (opts.tmpl == "material") {
        kits.push_back("material");
      } else if (opts.tmpl == "cupertino") {
        kits.push_back("cupertino");
      }
      if (opts.ota && std::find(kits.begin(), kits.end(), "ota") == kits.end()) {
        kits.push_back("ota");
      }
    } else if (opts.ota && std::find(kits.begin(), kits.end(), "ota") == kits.end()) {
      kits.push_back("ota");
    }

    std::error_code ec;
    const fs::path parent_abs = fs::weakly_canonical(fs::path(opts.parent_dir), ec);
    const fs::path project_dir = (ec ? fs::path(opts.parent_dir) : parent_abs) / opts.name;
    ec.clear();
    if (fs::exists(project_dir, ec) && !ec) {
      auto it = fs::directory_iterator(project_dir, ec);
      if (!ec && it != fs::directory_iterator{}) {
        std::fprintf(stderr, "ERROR: Target directory is not empty: %s\n", pathToUtf8(project_dir).c_str());
        return 1;
      }
    }

    std::string reflet_path;
    if (!opts.reflet_path.empty()) {
      reflet_path = pathToUtf8(fs::weakly_canonical(fs::path(opts.reflet_path), ec));
      if (ec) {
        reflet_path = opts.reflet_path;
      }
    } else if (const auto root = ctx.resolveRefletRoot()) {
      reflet_path = pathToUtf8(*root);
    } else {
      reflet_path = "../reflet";
    }

    fs::create_directories(project_dir / "app", ec);
    fs::create_directories(project_dir / "assets", ec);

    std::vector<std::string> platforms;
    std::string plat_err;
    if (!parsePlatformList(opts.platforms, platforms, plat_err)) {
      std::fprintf(stderr, "ERROR: %s\n", plat_err.c_str());
      return 1;
    }
    const bool has_web = std::find(platforms.begin(), platforms.end(), "web") != platforms.end();
    const bool has_android = std::find(platforms.begin(), platforms.end(), "android") != platforms.end();
    const bool has_material =
        std::any_of(kits.begin(), kits.end(), [](const std::string& k) { return toLowerAscii(k) == "material"; });
    const std::string target_name = cmakeTargetName(opts.name);
    const std::string app_id = opts.org + "." + projectSlug(opts.name);

    std::string material_default_kit = "MaterialExpressiveKit";
    std::string material_scheme = "kExpressiveLightScheme";
    if (opts.preset == "m2") {
      material_default_kit = "Material2Kit";
      material_scheme = "kMaterial2LightScheme";
    } else if (opts.preset == "m3") {
      material_default_kit = "MaterialKit";
      material_scheme = "kLightScheme";
    }

    const std::string effective_kit_source = (opts.kit_source_explicit || opts.kit_source != "local")
                                                 ? opts.kit_source
                                                 : (ctx.resolveRefletRoot().has_value() ? "local" : "github");
    const std::string effective_storage =
        (opts.local_cache || toLowerAscii(opts.toolchain_storage) == "project") ? "project" : "global";
    const std::string effective_cache_dir = replaceAll(opts.cache_dir.empty() ? ".reflet" : opts.cache_dir, "\\", "/");

    if (effective_storage == "project") {
      setActiveRefletCacheDir(project_dir / effective_cache_dir);
    }

    KitRegistry reg;
    std::string reg_err;
    const KitRegistry* reg_ptr = loadKitRegistry(ctx, reg, reg_err) ? &reg : nullptr;
    ToolchainCatalog tc_catalog;
    (void)loadToolchainCatalog(ctx, tc_catalog, false);
    EngineVersionsInfo eng_ver;
    if (const auto root = ctx.resolveRefletRoot()) {
      (void)loadEngineVersionsJson(*root, eng_ver);
    }
    const std::string engine_version =
        !eng_ver.engine_full.empty()
            ? eng_ver.engine_full
            : (tc_catalog.engine_version.empty() ? std::string("2026.0.2-alpha.1") : tc_catalog.engine_version);
    const std::string engine_ref =
        !eng_ver.engine_tag.empty() ? eng_ver.engine_tag
                                    : (tc_catalog.engine_tag.empty() ? ("v" + engine_version) : tc_catalog.engine_tag);
    const std::string engine_repo = tc_catalog.engine_repo.empty()
                                        ? std::string("https://github.com/reflet-cpp/reflet.git")
                                        : tc_catalog.engine_repo;

    const json tctx = {
        {"schema_version", kCurrentProjectSchemaVersion},
        {"project_name", opts.name},
        {"cmake_target", target_name},
        {"slug", projectSlug(opts.name)},
        {"tmpl", opts.tmpl},
        {"org", opts.org},
        {"app_id", app_id},
        {"app_version", "0.1.0"},
        {"platforms", platforms},
        {"has_web", has_web},
        {"has_android", has_android},
        {"kit_source", effective_kit_source},
        {"toolchain_storage", effective_storage},
        {"toolchain_cache_dir", effective_cache_dir},
        {"engine_version", engine_version},
        {"engine_ref", engine_ref},
        {"kits", kits},
        {"has_material", has_material},
        {"material_default_kit", material_default_kit},
        {"material_scheme", material_scheme},
        {"assets_mode", opts.assets_mode},
        {"strip_fonts", opts.strip_fonts},
        {"traceql", opts.traceql},
        {"default_fonts", opts.tmpl != "embedded"},
        {"no_default_font", opts.no_default_font || opts.tmpl == "embedded"},
        {"ota", opts.ota},
        {"reflet_path", replaceAll(reflet_path, "\\", "/")},
        {"engine_repo", engine_repo},
        {"external_kits", buildExternalKitsJson(kits, reg_ptr)},
        {"android_activity_class", "dev/reflet/runtime/RefletActivity"},
        {"android_log_tag", app_id},
        {"bg_color", (opts.tmpl == "cupertino") ? "#f2f2f7" : "#0f172a"},
    };

    ScaffoldLock lock;
    ScaffoldReport report;
    ScaffoldWriteOptions wopts;
    std::string err;

    if (!renderAndWriteFile(project_dir, "common/reflet.toml.inja", "reflet.toml", tctx, ScaffoldPolicy::UserOwned,
                            lock, wopts, report, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }

    const fs::path toml_path = project_dir / "reflet.toml";
    const fs::path cfg_path = project_dir / "reflet.config.cmake";
    if (!syncConfigFile(toml_path, cfg_path, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    report.record("reflet.config.cmake", ScaffoldAction::Created);

    const fs::path kits_cmake_path = project_dir / "reflet.kits.cmake";
    if (!syncKitsCmakeFile(ctx, toml_path, kits_cmake_path, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    report.record("reflet.kits.cmake", ScaffoldAction::Created);

    const fs::path deps_cmake_path = project_dir / "reflet.deps.cmake";
    if (!syncDepsCmakeFile(toml_path, deps_cmake_path, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    report.record("reflet.deps.cmake", ScaffoldAction::Created);

    if (!writeProjectLockfile(ctx, toml_path, err)) {
      std::fprintf(stderr, "WARNING: Failed writing reflet.lock: %s\n", err.c_str());
    } else {
      report.record("reflet.lock", ScaffoldAction::Created);
    }

    std::string main_tpl = "apps/default/main.cpp.inja";
    if (opts.tmpl == "material") {
      main_tpl = "apps/material/main.cpp.inja";
    } else if (opts.tmpl == "embedded") {
      main_tpl = "apps/embedded/main.cpp.inja";
    }

    const bool ok =
        renderAndWriteFile(project_dir, "common/CMakeLists.txt.inja", "CMakeLists.txt", tctx, ScaffoldPolicy::UserOwned,
                           lock, wopts, report, err) &&
        renderAndWriteFile(project_dir, "common/cmake/reflet_bootstrap.cmake.inja", "cmake/reflet_bootstrap.cmake",
                           tctx, ScaffoldPolicy::Generated, lock, wopts, report, err) &&
        renderAndWriteFile(project_dir, "common/CMakePresets.json.inja", "CMakePresets.json", tctx,
                           ScaffoldPolicy::UserOwned, lock, wopts, report, err) &&
        renderAndWriteFile(project_dir, main_tpl, "app/main.cpp", tctx, ScaffoldPolicy::UserOwned, lock, wopts, report,
                           err) &&
        renderAndWriteFile(project_dir, "common/gitignore.inja", ".gitignore", tctx, ScaffoldPolicy::UserOwned, lock,
                           wopts, report, err) &&
        writeAllText(project_dir / "assets" / ".gitkeep", "");
    if (!ok) {
      std::fprintf(stderr, "ERROR: %s\n",
                   err.empty() ? ("Failed writing project files in " + pathToUtf8(project_dir)).c_str() : err.c_str());
      return 1;
    }
    report.record("assets/.gitkeep", ScaffoldAction::Created);

    // Generate built-in default Mid Gray Duo Reflet icons for all enabled platforms before scaffolding platform
    // manifests so AndroidManifest.xml / Info.plist / app.rc / .desktop / index.html automatically set has_icon = true.
    {
      IconGenOptions icon_opts;
      icon_opts.project_dir = project_dir;
      icon_opts.background_hex = "#DCE1E9";
      icon_opts.background = "#DCE1E9";
      icon_opts.app_name = opts.name;
      icon_opts.slug = projectSlug(opts.name);
      icon_opts.theme_color = (opts.tmpl == "cupertino") ? "#F2F2F7" : "#DCE1E9";
      icon_opts.adaptive = true;
      icon_opts.platforms = platforms;
      IconGenResult icon_res;
      if (!generateAppIcons(icon_opts, icon_res, err)) {
        std::fprintf(stderr, "ERROR: Failed generating default app icons: %s\n", err.c_str());
        return 1;
      }
      for (const auto& f : icon_res.generated_files) {
        report.record(f, ScaffoldAction::Created);
      }
    }

    PlatformScaffoldOptions sopts;
    sopts.name = opts.name;
    sopts.cmake_target = target_name;
    sopts.org = opts.org;
    sopts.app_id = app_id;
    sopts.version = "0.1.0";
    sopts.version_code = 1;
    sopts.ota = opts.ota;
    sopts.toolchain_storage = effective_storage;
    sopts.toolchain_cache_dir = effective_cache_dir;
    sopts.reflet_version = engine_version;
    sopts.android_activity_class = "dev/reflet/runtime/RefletActivity";
    if (std::find(platforms.begin(), platforms.end(), "android") != platforms.end()) {
      const AndroidToolchainVersions tv = resolveAndroidToolchainVersions(ctx, false);
      sopts.gradle_version = tv.gradle_version;
      sopts.gradle_download_url = tv.gradle_download_url;
      sopts.agp_version = tv.agp_version;
      sopts.kotlin_version = tv.kotlin_version;
    }
    for (const auto& p : platforms) {
      if (!scaffoldPlatform(project_dir, p, sopts, lock, wopts, report, plat_err)) {
        std::fprintf(stderr, "ERROR: %s\n", plat_err.c_str());
        return 1;
      }
    }

    if (!lock.save(project_dir, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    report.record(ScaffoldLock::kLockRelPath, ScaffoldAction::Created);

    if (!opts.no_default_font && opts.tmpl != "embedded") {
      const FontEnsureResult ensured = ensureDefaultFont(ctx, toml_path);
      if (ensured.installed) {
        std::printf("Installed default font '%s' from %s (%zu file(s)) into assets/fonts\n", ensured.family.c_str(),
                    ensured.source.c_str(), ensured.files.size());
      } else if (!ensured.warning.empty()) {
        std::fprintf(stderr, "%s\n", ensured.warning.c_str());
      }
    }

    if (effective_kit_source == "submodule") {
      std::error_code gec;
      const bool has_git = fs::exists(project_dir / ".git", gec);
      if (opts.init_submodules || has_git) {
        if (const auto git = ctx.findTool("git")) {
          if (!has_git) {
            (void)runProcess({pathToUtf8(*git), "init"}, ProcessOptions{.cwd = pathToUtf8(project_dir)});
          }
          const ProcessResult sub =
              runProcess({pathToUtf8(*git), "submodule", "add", engine_repo, "third_party/reflet"},
                         ProcessOptions{.cwd = pathToUtf8(project_dir)});
          if (!sub.launched || sub.exit_code != 0) {
            std::fprintf(stderr,
                         "NOTE: Could not auto-add submodule 'third_party/reflet'. Run:\n"
                         "  cd %s && git submodule add %s third_party/reflet\n",
                         pathToUtf8(project_dir).c_str(), engine_repo.c_str());
          }
        }
      } else {
        std::printf("Next step (submodule mode):\n  cd %s && git init && git submodule add %s third_party/reflet\n",
                    pathToUtf8(project_dir).c_str(), engine_repo.c_str());
      }
    }

    std::printf("Created Reflet project '%s' in %s (kit-source=%s, toolchain-storage=%s)\n", opts.name.c_str(),
                pathToUtf8(project_dir).c_str(), effective_kit_source.c_str(), effective_storage.c_str());
    report.printSummary();
    return 0;
  }

}  // namespace reflet::cli

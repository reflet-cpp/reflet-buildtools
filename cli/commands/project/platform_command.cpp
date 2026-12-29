#include "cli/commands/project/platform_command.h"

#include "cli/commands/project/config_command.h"
#include "cli/commands/project/create_command.h"
#include "cli/commands/project/platform_scaffold.h"
#include "cli/github/release/toolchain_versions.h"
#include "cli/platform/paths.h"
#include "cli/templates/scaffold_guard.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <sstream>
#include <string>
#include <system_error>
#include <toml++/toml.hpp>
#include <vector>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;

    std::vector<std::string> readEnabledPlatforms(const toml::table& doc) {
      std::vector<std::string> out;
      if (const auto* arr = doc.at_path("project.platforms").as_array()) {
        for (const auto& elem : *arr) {
          if (auto s = elem.value<std::string>()) {
            out.push_back(toLowerAscii(*s));
          }
        }
      }
      return out;
    }

    bool updateTomlPlatforms(const fs::path& path, const std::vector<std::string>& platforms, std::string& err_out) {
      toml::table doc;
      if (!loadTomlFile(path, doc, err_out)) {
        return false;
      }
      toml::array arr;
      for (const auto& p : platforms) {
        arr.push_back(p);
      }
      if (!doc.contains("project")) {
        doc.insert("project", toml::table{});
      }
      if (auto* proj = doc["project"].as_table()) {
        proj->insert_or_assign("platforms", std::move(arr));
      }
      std::ostringstream oss;
      oss << doc << "\n";
      if (!writeAllText(path, oss.str())) {
        err_out = "Failed to write " + pathToUtf8(path);
        return false;
      }
      return true;
    }

    void populateCommonOptions(const toml::table& doc, PlatformScaffoldOptions& sopts) {
      sopts.name = doc.at_path("project.name").value_or(std::string("app"));
      sopts.cmake_target = cmakeTargetName(sopts.name);
      sopts.org = doc.at_path("project.org").value_or(std::string("com.example"));
      sopts.app_id = doc.at_path("project.app_id").value_or(std::string(""));
      sopts.version = doc.at_path("project.version").value_or(std::string("0.1.0"));
      sopts.version_code = static_cast<int>(doc.at_path("project.version_code").value_or<int64_t>(1));
      sopts.ota = doc.at_path("patch.enabled").value_or(false);
      sopts.shader_auto_prune = doc.at_path("engine.shader_auto_prune").value_or(false);
      sopts.toolchain_storage =
          toLowerAscii(trimView(doc.at_path("toolchain.storage").value_or(std::string("global"))));
      sopts.toolchain_cache_dir = doc.at_path("toolchain.cache_dir").value_or(std::string(".reflet"));
      sopts.android_activity_class =
          doc.at_path("android.activity_class").value_or(std::string("dev/reflet/runtime/RefletActivity"));
      sopts.android_min_sdk = static_cast<int>(doc.at_path("android.min_sdk").value_or<int64_t>(24));
      sopts.android_compile_sdk_override = static_cast<int>(doc.at_path("android.compile_sdk").value_or<int64_t>(0));
      sopts.android_target_sdk_override = static_cast<int>(doc.at_path("android.target_sdk").value_or<int64_t>(0));
      if (const auto* arr = doc.at_path("android.abis").as_array()) {
        for (const auto& elem : *arr) {
          if (auto s = elem.value<std::string>()) {
            sopts.android_abis.push_back(*s);
          }
        }
      }
    }

    void populateAndroidOptions(const CliContext& ctx,
                                const toml::table& doc,
                                bool force_refresh,
                                PlatformScaffoldOptions& sopts,
                                AndroidToolchainVersions& tv_out) {
      tv_out = resolveAndroidToolchainVersions(ctx, force_refresh);
      sopts.gradle_version = doc.at_path("android.gradle_version").value_or(tv_out.gradle_version);
      sopts.gradle_download_url = tv_out.gradle_download_url;
      if (sopts.gradle_version != tv_out.gradle_version || sopts.gradle_download_url.empty()) {
        ToolchainCatalog cat;
        if (loadToolchainCatalog(ctx, cat, false) && !cat.gradle_dist_template.empty()) {
          sopts.gradle_download_url = cat.gradle_dist_template;
          const std::string token = "{version}";
          if (const std::size_t pos = sopts.gradle_download_url.find(token); pos != std::string::npos) {
            sopts.gradle_download_url.replace(pos, token.size(), sopts.gradle_version);
          }
        }
      }
      sopts.agp_version = doc.at_path("android.agp_version").value_or(tv_out.agp_version);
      sopts.kotlin_version = doc.at_path("android.kotlin_version").value_or(tv_out.kotlin_version);
    }

  }  // namespace

  int runPlatformListCommand(std::string_view toml_file) {
    const fs::path toml_path(toml_file);
    toml::table doc;
    std::string err;
    if (!loadTomlFile(toml_path, doc, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    const fs::path proj_dir = toml_path.parent_path().empty() ? fs::path(".") : toml_path.parent_path();
    const auto enabled = readEnabledPlatforms(doc);
    std::printf("Platforms in %s:\n", pathToUtf8(toml_path).c_str());
    for (const char* p : {"linux", "windows", "macos", "android", "web"}) {
      const bool on = std::find(enabled.begin(), enabled.end(), p) != enabled.end();
      std::error_code ec;
      const bool has_dir = fs::is_directory(proj_dir / p, ec) && !ec;
      std::printf("  [%c] %-8s %s\n", on ? 'x' : ' ', p, has_dir ? "(folder present)" : "(no folder)");
    }
    return 0;
  }

  int runPlatformAddCommand(const CliContext& ctx, std::string_view platform_spec, std::string_view toml_file) {
    const fs::path toml_path(toml_file);
    toml::table doc;
    std::string err;
    if (!loadTomlFile(toml_path, doc, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    std::vector<std::string> requested;
    if (!parsePlatformList(platform_spec, requested, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }

    PlatformScaffoldOptions sopts;
    populateCommonOptions(doc, sopts);
    AndroidToolchainVersions tv;
    if (std::find(requested.begin(), requested.end(), "android") != requested.end()) {
      populateAndroidOptions(ctx, doc, false, sopts, tv);
    }

    const fs::path proj_dir = toml_path.parent_path().empty() ? fs::path(".") : toml_path.parent_path();
    auto enabled = readEnabledPlatforms(doc);

    ScaffoldLock lock;
    lock.load(proj_dir);
    ScaffoldWriteOptions wopts;
    ScaffoldReport report;

    for (const auto& p : requested) {
      if (!scaffoldPlatform(proj_dir, p, sopts, lock, wopts, report, err)) {
        std::fprintf(stderr, "ERROR: %s\n", err.c_str());
        return 1;
      }
      if (std::find(enabled.begin(), enabled.end(), p) == enabled.end()) {
        enabled.push_back(p);
      }
    }

    if (!lock.save(proj_dir, err) || !updateTomlPlatforms(toml_path, enabled, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    std::printf("Added platform(s): %s (%zu created, %zu skipped)\n", std::string(platform_spec).c_str(),
                report.created.size(), report.skipped.size());
    report.printSummary();
    return 0;
  }

  int runPlatformRemoveCommand(std::string_view platform, bool delete_files, std::string_view toml_file) {
    const std::string p = toLowerAscii(platform);
    if (platformFolderName(p).empty()) {
      std::fprintf(stderr, "ERROR: Unknown platform '%s'.\n", std::string(platform).c_str());
      return 1;
    }
    const fs::path toml_path(toml_file);
    toml::table doc;
    std::string err;
    if (!loadTomlFile(toml_path, doc, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    auto enabled = readEnabledPlatforms(doc);
    enabled.erase(std::remove(enabled.begin(), enabled.end(), p), enabled.end());
    if (!updateTomlPlatforms(toml_path, enabled, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    if (delete_files) {
      const fs::path proj_dir = toml_path.parent_path().empty() ? fs::path(".") : toml_path.parent_path();
      if (!removePlatformFiles(proj_dir, p, err)) {
        std::fprintf(stderr, "ERROR: %s\n", err.c_str());
        return 1;
      }
    }
    std::printf("Removed platform '%s'%s.\n", p.c_str(), delete_files ? " (deleted folder)" : "");
    return 0;
  }

  int runPlatformUpdateCommand(const CliContext& ctx,
                               std::string_view platform_spec,
                               std::string_view toml_file,
                               bool force,
                               bool dry_run) {
    const fs::path toml_path(toml_file);
    toml::table doc;
    std::string err;
    if (!loadTomlFile(toml_path, doc, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    std::vector<std::string> requested;
    if (!parsePlatformList(platform_spec, requested, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }

    PlatformScaffoldOptions sopts;
    populateCommonOptions(doc, sopts);
    AndroidToolchainVersions tv;
    if (std::find(requested.begin(), requested.end(), "android") != requested.end()) {
      populateAndroidOptions(ctx, doc, true, sopts, tv);
    }

    const fs::path proj_dir = toml_path.parent_path().empty() ? fs::path(".") : toml_path.parent_path();
    ScaffoldLock lock;
    lock.load(proj_dir);
    ScaffoldWriteOptions wopts;
    wopts.is_update = true;
    wopts.force = force;
    wopts.dry_run = dry_run;
    ScaffoldReport report;

    for (const auto& p : requested) {
      if (!scaffoldPlatform(proj_dir, p, sopts, lock, wopts, report, err)) {
        std::fprintf(stderr, "ERROR: %s\n", err.c_str());
        return 1;
      }
    }
    if (!dry_run && !lock.save(proj_dir, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }

    std::printf("%s platform(s): %s (gradle=%s, agp=%s, kotlin=%s, source=%s)\n",
                dry_run ? "Dry-run update" : "Updated", std::string(platform_spec).c_str(),
                sopts.gradle_version.c_str(), sopts.agp_version.c_str(), sopts.kotlin_version.c_str(),
                tv.source.c_str());
    std::printf("  Summary: %zu created, %zu patched, %zu updated, %zu unchanged, %zu skipped\n", report.created.size(),
                report.patched.size(), report.updated.size(), report.unchanged.size(), report.skipped.size());
    report.printSummary();
    return 0;
  }

  int runProjectSetCommand(const CliContext& /*ctx*/, const ProjectSetOptions& opts) {
    const fs::path toml_path(opts.file);
    toml::table doc;
    std::string err;
    if (!loadTomlFile(toml_path, doc, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    if (!doc.contains("project")) {
      doc.insert("project", toml::table{});
    }
    auto* proj = doc["project"].as_table();
    if (!proj) {
      std::fprintf(stderr, "ERROR: [project] in %s is not a TOML table.\n", pathToUtf8(toml_path).c_str());
      return 1;
    }
    if (!opts.name.empty()) {
      proj->insert_or_assign("name", opts.name);
    }
    if (!opts.org.empty()) {
      proj->insert_or_assign("org", opts.org);
    }
    if (!opts.app_id.empty()) {
      proj->insert_or_assign("app_id", opts.app_id);
    } else if (!opts.name.empty() || !opts.org.empty()) {
      const std::string cur_org = doc.at_path("project.org").value_or(std::string("com.example"));
      const std::string cur_name = doc.at_path("project.name").value_or(std::string("app"));
      proj->insert_or_assign("app_id", cur_org + "." + projectSlug(cur_name));
    }
    if (!opts.version.empty()) {
      proj->insert_or_assign("version", opts.version);
    }
    if (opts.version_code > 0) {
      proj->insert_or_assign("version_code", static_cast<int64_t>(opts.version_code));
    }

    std::ostringstream oss;
    oss << doc << "\n";
    if (!writeAllText(toml_path, oss.str())) {
      std::fprintf(stderr, "ERROR: Failed to write %s\n", pathToUtf8(toml_path).c_str());
      return 1;
    }

    const fs::path proj_dir = toml_path.parent_path().empty() ? fs::path(".") : toml_path.parent_path();
    const fs::path cfg_out = proj_dir / "reflet.config.cmake";
    return runConfigSyncCommand(toml_path, cfg_out);
  }

}  // namespace reflet::cli

#include "cli/commands/project/upgrade_command.h"

#include "cli/commands/env/setup_command.h"
#include "cli/commands/project/config_command.h"
#include "cli/commands/project/platform_command.h"
#include "cli/config/lockfile.h"
#include "cli/config/schema_migration.h"
#include "cli/github/registry/registry.h"
#include "cli/github/release/toolchain_versions.h"
#include "cli/platform/paths.h"

#include <cstdio>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

namespace reflet::cli {

  int runUpgradeCommand(const CliContext& ctx, const UpgradeOptions& opts) {
    const std::filesystem::path toml_path = opts.toml_path;
    const std::filesystem::path proj_dir =
        toml_path.parent_path().empty() ? std::filesystem::path(".") : toml_path.parent_path();
    activateProjectCacheFromToml(proj_dir);

    std::error_code ec;
    if (!std::filesystem::is_regular_file(toml_path, ec) || ec) {
      std::fprintf(stderr, "ERROR: %s not found. Run inside a Reflet project.\n", pathToUtf8(toml_path).c_str());
      return 1;
    }

    const bool do_all = (!opts.kits && !opts.tools && !opts.platforms && opts.engine_version.empty());
    const bool do_kits = do_all || opts.kits;
    const bool do_tools = do_all || opts.tools;
    const bool do_platforms = do_all || opts.platforms;

    std::vector<std::string> summary;

    // 1. Refresh registry & toolchain catalog unless offline/dry-run.
    ToolchainCatalog catalog;
    if (!opts.offline && !opts.dry_run) {
      std::string reg_err;
      if (do_kits) {
        if (updateKitRegistry(ctx, "", reg_err)) {
          summary.emplace_back("Refreshed kit registry (kits.json)");
        } else if (!reg_err.empty()) {
          std::fprintf(stderr, "WARNING: Could not refresh kit registry: %s\n", reg_err.c_str());
        }
      }
      if (loadToolchainCatalog(ctx, catalog, true)) {
        summary.emplace_back("Refreshed toolchain catalog (toolchains.json)");
      }
    } else {
      (void)loadToolchainCatalog(ctx, catalog, false);
    }

    // 2. Migrate reflet.toml schema if needed.
    MigrationResult mig;
    std::string err;
    if (!migrateProjectToml(toml_path, opts.dry_run, kCurrentProjectSchemaVersion, mig, err)) {
      std::fprintf(stderr, "ERROR: Schema migration failed: %s\n", err.c_str());
      return 1;
    }
    if (mig.changed) {
      summary.push_back(std::string(opts.dry_run ? "[dry-run] Would migrate" : "Migrated") + " reflet.toml v" +
                        std::to_string(mig.from_version) + " -> v" + std::to_string(mig.to_version));
    }

    // 3. Resolve target engine version/ref and update [engine] in reflet.toml.
    EngineVersionsInfo eng_info;
    if (const auto root = ctx.resolveRefletRoot()) {
      (void)loadEngineVersionsJson(*root, eng_info);
    }
    std::string target_ver = opts.engine_version;
    if (target_ver.empty()) {
      target_ver = !eng_info.engine_full.empty() ? eng_info.engine_full : catalog.engine_version;
    }
    if (!target_ver.empty()) {
      const std::string target_ref = (target_ver.starts_with('v') ? target_ver : ("v" + target_ver));
      toml::table doc;
      if (loadTomlFile(toml_path, doc, err)) {
        const std::string cur_ver = doc.at_path("engine.version").value_or(std::string());
        const std::string cur_ref = doc.at_path("engine.ref").value_or(std::string());
        if (cur_ver != target_ver || cur_ref != target_ref) {
          summary.push_back(std::string(opts.dry_run ? "[dry-run] Would pin engine" : "Pinned engine") + " " +
                            (cur_ver.empty() ? "<unpinned>" : cur_ver) + " -> " + target_ver + " (" + target_ref + ")");
          if (!opts.dry_run) {
            if (!doc.contains("engine")) {
              doc.insert("engine", toml::table{});
            }
            if (auto* eng = doc["engine"].as_table()) {
              eng->insert_or_assign("version", target_ver);
              eng->insert_or_assign("ref", target_ref);
            }
            const auto raw = readAllText(toml_path);
            std::string header;
            if (raw && raw->starts_with("#:schema ")) {
              const std::size_t nl = raw->find('\n');
              header = (nl == std::string::npos ? *raw : raw->substr(0, nl)) + "\n";
            }
            std::ostringstream oss;
            oss << header << toml::toml_formatter(doc) << "\n";
            if (!writeAllText(toml_path, oss.str())) {
              std::fprintf(stderr, "ERROR: Failed updating %s\n", pathToUtf8(toml_path).c_str());
              return 1;
            }
          }
        }
      }
    }

    // 4. Upgrade companion tools in active cache (respects project-local storage!).
    if (do_tools && !opts.offline) {
      if (opts.dry_run) {
        summary.push_back("[dry-run] Would check/upgrade companion tools in " + pathToUtf8(refletCacheDir()));
      } else {
        for (const char* tool : {"refletc", "keepsync", "shaderc", "msdf-atlas-gen"}) {
          (void)runSetupCommand(ctx, tool, false, true);
        }
        summary.push_back("Checked/upgraded companion tools in " + pathToUtf8(refletCacheDir()));
      }
    }

    // 5. Update platform managed regions & regenerate CMake + lockfile.
    if (do_platforms) {
      if (opts.dry_run) {
        summary.emplace_back("[dry-run] Would run `reflet platform update all`");
      } else {
        (void)runPlatformUpdateCommand(ctx, "all", pathToUtf8(toml_path), false, false);
        summary.emplace_back("Updated enabled platform scaffolds");
      }
    }

    if (!opts.dry_run) {
      const int rc = runConfigSyncCommand(toml_path, proj_dir / "reflet.config.cmake");
      if (rc != 0) {
        return rc;
      }
      if (!writeProjectLockfile(ctx, toml_path, err)) {
        std::fprintf(stderr, "WARNING: Failed updating reflet.lock: %s\n", err.c_str());
      } else {
        summary.emplace_back("Updated reflet.lock");
      }
    } else {
      summary.emplace_back(
          "[dry-run] Would regenerate reflet.config.cmake, reflet.kits.cmake, reflet.deps.cmake, "
          "cmake/reflet_bootstrap.cmake, and reflet.lock");
    }

    std::printf("\nUpgrade summary:\n");
    if (summary.empty()) {
      std::printf("  Project is already up to date.\n");
    } else {
      for (const auto& s : summary) {
        std::printf("  - %s\n", s.c_str());
      }
    }
    return 0;
  }

}  // namespace reflet::cli

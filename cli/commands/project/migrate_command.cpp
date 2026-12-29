#include "cli/commands/project/migrate_command.h"

#include "cli/config/lockfile.h"
#include "cli/config/schema_migration.h"
#include "cli/platform/paths.h"

#include <cstdio>
#include <string>

namespace reflet::cli {

  int runMigrateCommand(const CliContext& ctx, const MigrateOptions& opts) {
    const std::filesystem::path proj_dir =
        opts.toml_path.parent_path().empty() ? std::filesystem::path(".") : opts.toml_path.parent_path();
    activateProjectCacheFromToml(proj_dir);

    MigrationResult result;
    std::string err;
    const int target = (opts.target_version > 0) ? opts.target_version : kCurrentProjectSchemaVersion;
    if (!migrateProjectToml(opts.toml_path, opts.dry_run, target, result, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }

    if (!result.changed) {
      std::printf("%s is already at schema v%d with no deprecated keys.\n", pathToUtf8(opts.toml_path).c_str(),
                  result.to_version);
      return 0;
    }

    std::printf("%s %s (v%d -> v%d):\n", opts.dry_run ? "[dry-run] Would migrate" : "Migrated",
                pathToUtf8(opts.toml_path).c_str(), result.from_version, result.to_version);
    for (const auto& action : result.actions) {
      std::printf("  - %s\n", action.c_str());
    }

    if (!opts.dry_run) {
      if (!writeProjectLockfile(ctx, opts.toml_path, err)) {
        std::fprintf(stderr, "WARNING: Failed updating reflet.lock: %s\n", err.c_str());
      } else {
        std::printf("Updated %s\n", pathToUtf8(projectLockfilePath(opts.toml_path)).c_str());
      }
    }
    return 0;
  }

}  // namespace reflet::cli

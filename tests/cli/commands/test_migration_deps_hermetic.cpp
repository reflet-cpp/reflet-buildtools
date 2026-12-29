#include "cli/base/cli_context.h"
#include "cli/commands/project/config_command.h"
#include "cli/commands/project/create_command.h"
#include "cli/config/lockfile.h"
#include "cli/config/schema_migration.h"
#include "cli/platform/paths.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>

namespace reflet::cli {
  namespace {

    namespace fs = std::filesystem;

    struct TempDir {
      fs::path path;
      explicit TempDir(const char* name) {
        std::error_code ec;
        path = fs::temp_directory_path(ec) / name;
        fs::remove_all(path, ec);
        fs::create_directories(path, ec);
      }
      ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
      }
    };

    TEST(SchemaMigrationTest, DetectsAndMigratesLegacyV1ToV2) {
      TempDir td("reflet_test_migrate_v1_v2");
      const fs::path toml_path = td.path / "reflet.toml";
      ASSERT_TRUE(writeAllText(toml_path,
                               "#:schema https://example.com/reflet.toml.schema.json\n"
                               "assets_mode = \"fpak\"\n"
                               "[project]\n"
                               "name = \"LegacyApp\"\n"
                               "[engine]\n"
                               "demo = true\n"
                               "[fpak]\n"
                               "output = \"out.fpak\"\n"
                               "[msdf]\n"
                               "quality = \"high\"\n"));

      toml::table parsed;
      std::string err;
      ASSERT_TRUE(loadTomlFile(toml_path, parsed, err)) << err;
      const SchemaInspectionReport rep = inspectProjectSchema(parsed);
      EXPECT_EQ(rep.detected_version, 1);
      EXPECT_TRUE(rep.needsMigration());
      EXPECT_GE(rep.diagnostics.size(), 4u);

      MigrationResult dry;
      ASSERT_TRUE(migrateProjectToml(toml_path, true, 2, dry, err)) << err;
      EXPECT_TRUE(dry.changed);
      EXPECT_EQ(dry.from_version, 1);
      EXPECT_EQ(dry.to_version, 2);
      // Original file untouched during dry-run.
      const auto unchanged = readAllText(toml_path);
      ASSERT_TRUE(unchanged.has_value());
      EXPECT_NE(unchanged->find("demo = true"), std::string::npos);

      MigrationResult applied;
      ASSERT_TRUE(migrateProjectToml(toml_path, false, 2, applied, err)) << err;
      EXPECT_TRUE(applied.changed);
      const auto after = readAllText(toml_path);
      ASSERT_TRUE(after.has_value());
      EXPECT_NE(after->find("schema_version = 2"), std::string::npos);
      EXPECT_EQ(after->find("demo ="), std::string::npos);
      EXPECT_EQ(after->find("\nassets_mode ="), std::string::npos);
      EXPECT_NE(after->find("[assets.fpak]"), std::string::npos);
      EXPECT_NE(after->find("[assets.msdf]"), std::string::npos);
      EXPECT_TRUE(after->find("mode = \"fpak\"") != std::string::npos ||
                  after->find("mode = 'fpak'") != std::string::npos);

      // Idempotent second run.
      MigrationResult second;
      ASSERT_TRUE(migrateProjectToml(toml_path, false, 2, second, err)) << err;
      EXPECT_FALSE(second.changed);
    }

    TEST(DepsAndLockfileTest, EmitsDepsCmakeAndDeterministicLockfile) {
      TempDir td("reflet_test_deps_lockfile");
      const fs::path toml_path = td.path / "reflet.toml";
      ASSERT_TRUE(writeAllText(toml_path,
                               "schema_version = 2\n"
                               "[project]\n"
                               "name = \"DepsApp\"\n"
                               "[toolchain]\n"
                               "storage = \"project\"\n"
                               "cache_dir = \".reflet\"\n"
                               "[kits]\n"
                               "source = \"local\"\n"
                               "enabled = [\"NONE\"]\n"
                               "[[dependencies]]\n"
                               "name = \"fmt\"\n"
                               "source = \"git\"\n"
                               "repo = \"https://github.com/fmtlib/fmt.git\"\n"
                               "ref = \"11.0.2\"\n"
                               "cmake_target = \"fmt::fmt\"\n"
                               "[dependencies.options]\n"
                               "FMT_DOC = false\n"
                               "[[dependencies]]\n"
                               "name = \"zlib\"\n"
                               "source = \"find_package\"\n"
                               "cmake_package = \"ZLIB\"\n"
                               "cmake_target = \"ZLIB::ZLIB\"\n"));

      std::string err;
      const fs::path deps_cmake = td.path / "reflet.deps.cmake";
      ASSERT_TRUE(syncDepsCmakeFile(toml_path, deps_cmake, err)) << err;
      const auto deps_text = readAllText(deps_cmake);
      ASSERT_TRUE(deps_text.has_value());
      EXPECT_NE(deps_text->find("add_library(reflet_project_deps INTERFACE)"), std::string::npos);
      EXPECT_NE(deps_text->find("set(FMT_DOC OFF CACHE BOOL \"\" FORCE)"), std::string::npos);
      EXPECT_NE(deps_text->find("FetchContent_Declare("), std::string::npos);
      EXPECT_NE(deps_text->find("find_package(ZLIB REQUIRED)"), std::string::npos);
      EXPECT_NE(deps_text->find("ZLIB::ZLIB"), std::string::npos);

      const fs::path cfg_cmake = td.path / "reflet.config.cmake";
      ASSERT_TRUE(syncConfigFile(toml_path, cfg_cmake, err)) << err;
      const auto cfg_text = readAllText(cfg_cmake);
      ASSERT_TRUE(cfg_text.has_value());
      EXPECT_NE(cfg_text->find("REFLET_CACHE_DIR \"${CMAKE_CURRENT_LIST_DIR}/.reflet\""), std::string::npos);

      CliContext ctx;
      ASSERT_TRUE(writeProjectLockfile(ctx, toml_path, err)) << err;
      const auto lock_text = readAllText(td.path / "reflet.lock");
      ASSERT_TRUE(lock_text.has_value());
      EXPECT_NE(lock_text->find("\"schema_version\": 1"), std::string::npos);
      EXPECT_NE(lock_text->find("\"toolchain_storage\": \"project\""), std::string::npos);
      EXPECT_NE(lock_text->find("\"name\": \"fmt\""), std::string::npos);
    }

    TEST(HermeticProjectTest, LocalCacheWritesHermeticTemplates) {
      TempDir td("reflet_test_hermetic_create");
      CliContext ctx;
      CreateOptions opts;
      opts.name = "HermeticUnitApp";
      opts.parent_dir = pathToUtf8(td.path);
      opts.platforms = "linux,android";
      opts.kit_source = "github";
      opts.kit_source_explicit = true;
      opts.local_cache = true;
      opts.no_default_font = true;
      opts.assets_mode = "embedded";

      const int rc = runCreateCommand(ctx, opts);
      clearActiveRefletCacheDir();
      ASSERT_EQ(rc, 0);

      const fs::path proj = td.path / "HermeticUnitApp";
      EXPECT_TRUE(fs::is_regular_file(proj / "reflet.lock"));
      EXPECT_TRUE(fs::is_regular_file(proj / "reflet.deps.cmake"));

      const auto toml = readAllText(proj / "reflet.toml");
      ASSERT_TRUE(toml.has_value());
      EXPECT_NE(toml->find("schema_version = 2"), std::string::npos);
      EXPECT_NE(toml->find("storage = \"project\""), std::string::npos);

      const auto presets = readAllText(proj / "CMakePresets.json");
      ASSERT_TRUE(presets.has_value());
      EXPECT_NE(presets->find("REFLET_CACHE_DIR"), std::string::npos);

      const auto gitignore = readAllText(proj / ".gitignore");
      ASSERT_TRUE(gitignore.has_value());
      EXPECT_NE(gitignore->find(".reflet/"), std::string::npos);

      const auto gprops = readAllText(proj / "android" / "gradle.properties");
      ASSERT_TRUE(gprops.has_value());
      EXPECT_NE(gprops->find("reflet.cacheDir=../.reflet"), std::string::npos);
      EXPECT_NE(gprops->find("reflet.jniActivityClass=dev/reflet/runtime/RefletActivity"), std::string::npos);

      const auto bootstrap = readAllText(proj / "cmake" / "reflet_bootstrap.cmake");
      ASSERT_TRUE(bootstrap.has_value());
      EXPECT_NE(bootstrap->find("FETCHCONTENT_BASE_DIR"), std::string::npos);
      EXPECT_EQ(bootstrap->find("GIT_TAG main"), std::string::npos);

      const auto app_gradle = readAllText(proj / "android" / "app" / "build.gradle.kts");
      ASSERT_TRUE(app_gradle.has_value());
      EXPECT_NE(app_gradle->find("id(\"dev.reflet.android\")"), std::string::npos);
      EXPECT_NE(app_gradle->find("DREFLET_CACHE_DIR="), std::string::npos);
    }

  }  // namespace
}  // namespace reflet::cli

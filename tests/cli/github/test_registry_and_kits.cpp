#include "cli/base/cli_context.h"
#include "cli/commands/project/create_command.h"
#include "cli/commands/registry/kit_command.h"
#include "cli/github/registry/kit_manifest.h"
#include "cli/github/registry/registry.h"
#include "cli/github/release/upstream.h"
#include "cli/platform/paths.h"
#include "common/test_helpers.h"

#include <gtest/gtest.h>
#include <string>

namespace {

  namespace fs = std::filesystem;
  namespace cli = reflet::cli;
  using cli::test::TempDir;

  TEST(RefletCliGithubRegistryAndKits, RegistryAndSiblingKitResolution) {
    cli::CliContext ctx;
    cli::KitRegistry reg;
    std::string err;
    if (!cli::loadKitRegistry(ctx, reg, err)) {
      if (!fs::is_directory(fs::path("..") / "reflet-registry")) {
        GTEST_SKIP() << "reflet-registry unavailable: " << err;
      }
      FAIL() << err;
    }
    EXPECT_EQ(reg.schema_version, 1);
    EXPECT_NE(reg.find("material"), nullptr);
    EXPECT_NE(reg.find("cupertino"), nullptr);
    EXPECT_NE(reg.find("ota"), nullptr);

    const auto mat = cli::resolveKitSource(ctx, "material");
    if (!mat.has_value() || !mat->is_external_sibling) {
      GTEST_SKIP() << "Sibling reflet-material checkout not present";
    }
    EXPECT_TRUE(fs::is_regular_file(mat->manifest_path));

    // Verify native `upstreamGenerate --check` matches regenerated material header cleanly.
    EXPECT_EQ(cli::upstreamGenerate(ctx, "material", true), 0);
  }

  TEST(RefletCliGithubRegistryAndKits, UnofficialKitAddAndRemove) {
    TempDir tmp("custom_kit");
    const fs::path kit_dir = tmp.path / "my-fancy-kit";
    const fs::path proj_dir = tmp.path / "demo-app";
    std::error_code ec;
    fs::create_directories(kit_dir, ec);

    EXPECT_TRUE(cli::writeAllText(kit_dir / "CMakeLists.txt",
                                  "cmake_minimum_required(VERSION 3.25)\n"
                                  "project(my_fancy_kit LANGUAGES CXX)\n"
                                  "add_library(fancy_kit INTERFACE)\n"
                                  "add_library(Fancy::Kit ALIAS fancy_kit)\n"));
    EXPECT_TRUE(cli::writeAllText(kit_dir / "reflet-kit.toml",
                                  "schema = 1\n"
                                  "id = \"fancy\"\n"
                                  "name = \"Fancy Kit\"\n"
                                  "version = \"0.2.0\"\n"
                                  "kind = \"external\"\n"
                                  "description = \"Test custom kit\"\n"
                                  "cmake_target = \"Fancy::Kit\"\n"
                                  "min_reflet_abi = 1\n"));

    cli::CliContext ctx;
    cli::CreateOptions co;
    co.name = "demo-app";
    co.parent_dir = cli::pathToUtf8(tmp.path);
    co.tmpl = "app";
    co.kit_source = "local";
    EXPECT_EQ(cli::runCreateCommand(ctx, co), 0);

    const auto app_cm = cli::readAllText(proj_dir / "CMakeLists.txt");
    const auto app_bs = cli::readAllText(proj_dir / "cmake" / "reflet_bootstrap.cmake");
    ASSERT_TRUE(app_cm.has_value());
    EXPECT_NE(app_cm->find("cmake/reflet_bootstrap.cmake"), std::string::npos);
    ASSERT_TRUE(app_bs.has_value());
    EXPECT_NE(app_bs->find("reflet.kits.cmake"), std::string::npos);
    EXPECT_NE(app_bs->find("reflet_project_kits"), std::string::npos);

    const fs::path toml_path = proj_dir / "reflet.toml";
    EXPECT_EQ(cli::runKitAddCommand(ctx, cli::pathToUtf8(kit_dir), "local", "", "", "", cli::pathToUtf8(toml_path)), 0);

    const auto toml_after_add = cli::readAllText(toml_path);
    ASSERT_TRUE(toml_after_add.has_value());
    EXPECT_NE(toml_after_add->find("[[kits.custom]]"), std::string::npos);
    EXPECT_NE(toml_after_add->find("id = \"fancy\""), std::string::npos);

    const auto kits_cmake = cli::readAllText(proj_dir / "reflet.kits.cmake");
    ASSERT_TRUE(kits_cmake.has_value());
    EXPECT_NE(kits_cmake->find("REFLET_EXTRA_KITS"), std::string::npos);
    EXPECT_NE(kits_cmake->find("Fancy::Kit"), std::string::npos);
    EXPECT_NE(kits_cmake->find("reflet_link_project_kits"), std::string::npos);

    EXPECT_EQ(cli::runKitRemoveCommand(ctx, "fancy", false, cli::pathToUtf8(toml_path)), 0);
    const auto kits_cmake_rm = cli::readAllText(proj_dir / "reflet.kits.cmake");
    ASSERT_TRUE(kits_cmake_rm.has_value());
    EXPECT_EQ(kits_cmake_rm->find("Fancy::Kit"), std::string::npos);
  }

}  // namespace

#include "cli/assets/icons/icon_generator.h"
#include "cli/base/cli_context.h"
#include "cli/commands/build/build_command.h"
#include "cli/commands/build/dev_command.h"
#include "cli/commands/build/package_command.h"
#include "cli/commands/project/create_command.h"
#include "cli/commands/project/platform_scaffold.h"
#include "cli/platform/paths.h"
#include "common/test_helpers.h"

#include <gtest/gtest.h>
#include <stb_image_write.h>
#include <cstdint>
#include <string>
#include <vector>

namespace {

  namespace fs = std::filesystem;
  namespace cli = reflet::cli;
  using cli::test::TempDir;

  TEST(RefletCliBuildDevPackage, DevPackageAutoIconsAndSigning) {
    TempDir tmp("dev_pkg");
    cli::CliContext ctx;

    // 1. devices --json smoke
    EXPECT_EQ(cli::runDevicesCommand(ctx, true), 0);

    // 2. Create project with [android.signing] and [assets.icon]
    cli::CreateOptions opts;
    opts.name = "ShipApp";
    opts.parent_dir = cli::pathToUtf8(tmp.path);
    opts.tmpl = "app";
    opts.platforms = "android,web";
    opts.org = "io.acme";
    EXPECT_EQ(cli::runCreateCommand(ctx, opts), 0);

    const fs::path proj = tmp.path / "ShipApp";
    const fs::path master = tmp.path / "icon.png";
    std::vector<uint8_t> rgba(64u * 64u * 4u, 200u);
    EXPECT_NE(stbi_write_png(cli::pathToUtf8(master).c_str(), 64, 64, 4, rgba.data(), 64 * 4), 0);

    const fs::path toml_path = proj / "reflet.toml";
    const auto base_toml = cli::readAllText(toml_path);
    ASSERT_TRUE(base_toml.has_value());
    std::string ext = *base_toml;
    ext +=
        "\n[android.signing]\n"
        "store_file = \"release.keystore\"\n"
        "store_password = \"\"\n"
        "key_alias = \"upload\"\n"
        "key_password = \"\"\n"
        "\n[assets.icon]\n"
        "source = \"" +
        cli::pathToGenericUtf8(master) +
        "\"\n"
        "background = \"#112233\"\n";
    EXPECT_TRUE(cli::writeAllText(toml_path, ext));

    std::string err;
    ASSERT_TRUE(cli::syncPlatformIdentitiesFromToml(ctx, toml_path, err)) << err;
    const auto gradle = cli::readAllText(proj / "android" / "app" / "build.gradle.kts");
    EXPECT_TRUE(gradle.has_value() && gradle->find("release.keystore") != std::string::npos &&
                gradle->find("upload") != std::string::npos);

    // 3. Auto-icon cache: first call generates, second call skips!
    bool regen1 = false;
    ASSERT_TRUE(cli::ensureIconsUpToDate(ctx, toml_path, regen1, err)) << err;
    EXPECT_TRUE(regen1);
    EXPECT_TRUE(fs::is_regular_file(proj / ".reflet" / "icon-cache.json"));

    bool regen2 = true;
    ASSERT_TRUE(cli::ensureIconsUpToDate(ctx, toml_path, regen2, err)) << err;
    EXPECT_FALSE(regen2);

    // 4. Web package staging (--skip-build)
    std::error_code ec;
    const fs::path old_cwd = fs::current_path(ec);
    fs::current_path(proj, ec);
    fs::create_directories("build/web", ec);
    EXPECT_TRUE(cli::writeAllText("build/web/ShipApp.html", "<html></html>"));
    EXPECT_TRUE(cli::writeAllText("build/web/ShipApp.js", "js"));
    EXPECT_TRUE(cli::writeAllText("build/web/ShipApp.wasm", "wasm"));

    cli::PackageOptions popts;
    popts.platform = "web";
    popts.out_dir = "dist";
    popts.skip_build = true;
    EXPECT_EQ(cli::runPackageCommand(ctx, popts), 0);
    EXPECT_TRUE(fs::is_regular_file(proj / "dist" / "web" / "ShipApp.wasm"));
    EXPECT_TRUE(fs::is_regular_file(proj / "dist" / "web" / "manifest.webmanifest"));

    // 5. clean removes build/ and dist/
    EXPECT_EQ(cli::runCleanCommand(true), 0);
    EXPECT_FALSE(fs::exists(proj / "build"));
    EXPECT_FALSE(fs::exists(proj / "dist"));
    EXPECT_FALSE(fs::exists(proj / ".reflet" / "icon-cache.json"));

    fs::current_path(old_cwd, ec);
  }

}  // namespace

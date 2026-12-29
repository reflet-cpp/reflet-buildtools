#include "cli/assets/icons/icon_generator.h"
#include "cli/assets/icons/icon_scanner.h"
#include "cli/base/cli_context.h"
#include "cli/commands/project/create_command.h"
#include "cli/commands/project/platform_scaffold.h"
#include "cli/platform/paths.h"
#include "common/test_helpers.h"

#include <gtest/gtest.h>
#include <stb_image_write.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace {

  namespace fs = std::filesystem;
  namespace cli = reflet::cli;
  using cli::test::TempDir;

  TEST(RefletCliAssetsIcons, IconScanner) {
    TempDir tmp("icons_scan");
    const fs::path hdr = tmp.path / "material_icons.h";
    EXPECT_TRUE(cli::writeAllText(hdr, R"(
      enum class MaterialIcon : uint16_t { Home, Search, Settings };
      constexpr IconInfo kIcons[] = {
        {0xE88Au, "home"},
        {0xE8B6u, "search"},
        {0xE8B8u, "settings"},
      };
    )"));

    cli::IconTables tables;
    cli::loadMaterialIconTables(hdr, {}, tables);
    cli::IconScanResult scan;
    cli::scanSourceForIcons("auto a = MaterialIcon::Home; auto b = materialIconFromName(\"search\");", tables, scan);
    EXPECT_EQ(scan.used.size(), 2u);
    EXPECT_EQ(scan.used["Home"], 0xE88Au);
    EXPECT_EQ(scan.used["Search"], 0xE8B6u);

    std::string csv;
    std::string err;
    EXPECT_TRUE(cli::parseUnicodeRanges("U+0020-007E, 0x00A0", csv, err)) << err;
    EXPECT_EQ(csv, "0020-007E,00A0");
  }

  TEST(RefletCliAssetsIcons, IconGeneratorAllPlatforms) {
    TempDir tmp("icons_gen");
    cli::CliContext ctx;

    cli::CreateOptions opts;
    opts.name = "IconApp";
    opts.parent_dir = cli::pathToUtf8(tmp.path);
    opts.tmpl = "app";
    opts.platforms = "all";
    opts.org = "io.acme";
    EXPECT_EQ(cli::runCreateCommand(ctx, opts), 0);

    const fs::path proj = tmp.path / "IconApp";
    const fs::path master = tmp.path / "master.png";
    constexpr int kSz = 128;
    std::vector<uint8_t> rgba(static_cast<std::size_t>(kSz * kSz * 4), 0u);
    for (int y = 0; y < kSz; ++y) {
      for (int x = 0; x < kSz; ++x) {
        const std::size_t i = static_cast<std::size_t>((y * kSz + x) * 4);
        const bool inside = (x >= 16 && x < 112 && y >= 16 && y < 112);
        rgba[i + 0] = 0x38;
        rgba[i + 1] = 0xBD;
        rgba[i + 2] = 0xF8;
        rgba[i + 3] = inside ? 255 : 0;
      }
    }
    EXPECT_NE(stbi_write_png(cli::pathToUtf8(master).c_str(), kSz, kSz, 4, rgba.data(), kSz * 4), 0);

    cli::IconGenOptions gopts;
    gopts.project_dir = proj;
    gopts.source_png = master;
    gopts.background_hex = "#0F172A";
    gopts.app_name = "IconApp";
    gopts.slug = "iconapp";
    gopts.theme_color = "#0F172A";
    cli::IconGenResult gres;
    std::string err;
    ASSERT_TRUE(cli::generateAppIcons(gopts, gres, err)) << err;
    EXPECT_GE(gres.generated_files.size(), 20u);

    // Check ICO magic: 00 00 01 00
    const auto ico = cli::readAllBytes(proj / "windows" / "app.ico");
    ASSERT_TRUE(ico.has_value() && ico->size() > 64u);
    EXPECT_EQ((*ico)[0], 0);
    EXPECT_EQ((*ico)[1], 0);
    EXPECT_EQ((*ico)[2], 1);
    EXPECT_EQ((*ico)[3], 0);

    // Check ICNS magic: 'i' 'c' 'n' 's'
    const auto icns = cli::readAllBytes(proj / "macos" / "AppIcon.icns");
    ASSERT_TRUE(icns.has_value() && icns->size() > 64u);
    EXPECT_EQ((*icns)[0], 'i');
    EXPECT_EQ((*icns)[1], 'c');
    EXPECT_EQ((*icns)[2], 'n');
    EXPECT_EQ((*icns)[3], 's');

    // Check Android adaptive + monochrome + Linux hicolor + Web PWA
    EXPECT_TRUE(fs::is_regular_file(proj / "android" / "app" / "src" / "main" / "res" / "mipmap-anydpi-v26" /
                                    "ic_launcher.xml"));
    EXPECT_TRUE(fs::is_regular_file(proj / "android" / "app" / "src" / "main" / "res" / "drawable" /
                                    "ic_launcher_monochrome.png"));
    EXPECT_TRUE(fs::is_regular_file(proj / "linux" / "icons" / "hicolor" / "256x256" / "apps" / "iconapp.png"));
    EXPECT_TRUE(fs::is_regular_file(proj / "web" / "favicon.ico"));
    EXPECT_TRUE(fs::is_regular_file(proj / "web" / "apple-touch-icon.png"));
    EXPECT_TRUE(fs::is_regular_file(proj / "web" / "icon-512.png"));
    EXPECT_TRUE(fs::is_regular_file(proj / "web" / "manifest.webmanifest"));

    // Syncing platforms picks up generated icons automatically.
    ASSERT_TRUE(cli::syncPlatformIdentitiesFromToml(ctx, proj / "reflet.toml", err)) << err;
    const auto rc = cli::readAllText(proj / "windows" / "app.rc");
    ASSERT_TRUE(rc.has_value());
    EXPECT_NE(rc->find("1 ICON \"app.ico\""), std::string::npos);
    const auto man = cli::readAllText(proj / "android" / "app" / "src" / "main" / "AndroidManifest.xml");
    ASSERT_TRUE(man.has_value());
    EXPECT_NE(man->find("android:icon=\"@mipmap/ic_launcher\""), std::string::npos);
    const auto plist = cli::readAllText(proj / "macos" / "Info.plist");
    ASSERT_TRUE(plist.has_value());
    EXPECT_NE(plist->find("<string>AppIcon</string>"), std::string::npos);
    const auto html = cli::readAllText(proj / "web" / "index.html");
    ASSERT_TRUE(html.has_value());
    EXPECT_NE(html->find("manifest.webmanifest"), std::string::npos);
  }

}  // namespace

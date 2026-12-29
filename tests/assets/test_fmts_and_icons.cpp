#include "assets/fmts_baker.h"
#include "assets/icon_generator.h"
#include "assets/icon_scanner.h"
#include "base/cli_context.h"
#include "commands/project/create_command.h"
#include "commands/project/platform_scaffold.h"
#include "common/test_helpers.h"
#include "platform/paths.h"

#include <gtest/gtest.h>
#include <stb_image_write.h>
#include <cstddef>
#include <cstdint>
#include <fmts/fmts.hpp>
#include <string>
#include <vector>

namespace {

  namespace fs = std::filesystem;
  namespace cli = reflet::cli;
  using cli::test::TempDir;

  TEST(RefletCliAssetsFmtsAndIcons, SharedFmtsBaker) {
    const std::vector<uint8_t> rgba = {
        1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16,
    };
    const std::string meta = R"({
      "atlas": { "type": "mtsdf", "distanceRange": 4, "width": 2, "height": 2, "yOrigin": "bottom" },
      "metrics": { "emSize": 1, "lineHeight": 1.25, "ascender": 0.9, "descender": -0.25, "capHeight": 0.7 },
      "glyphs": [
        {
          "unicode": 65,
          "advance": 0.6,
          "planeBounds": { "left": 0.0, "bottom": 0.0, "right": 0.5, "top": 0.7 },
          "atlasBounds": { "left": 0.0, "bottom": 0.0, "right": 2.0, "top": 2.0 }
        }
      ]
    })";
    std::vector<uint8_t> bytes;
    cli::FmtsBuildStats stats{};
    std::string err;
    ASSERT_TRUE(cli::encodeFmtsFromMemory(rgba, meta, bytes, stats, err)) << err;
    const auto view = fmts::View::parse(bytes);
    ASSERT_TRUE(view.has_value());
    EXPECT_EQ(view->header().magic, fmts::kMagic);
    EXPECT_EQ(view->header().version, fmts::kVersion);
    EXPECT_EQ(view->glyphCount(), 1u);
    const auto g = view->findGlyph(65);
    ASSERT_TRUE(g.has_value());
    EXPECT_EQ(g->code_point, 65u);
    const auto px = view->rgba8Pixels();
    ASSERT_EQ(px.size(), 16u);
    EXPECT_EQ(px[0], 9u);
    EXPECT_EQ(px[1], 10u);
    EXPECT_EQ(px[2], 11u);
    EXPECT_EQ(px[3], 12u);

    EXPECT_TRUE(cli::generatorOutputHasMissingGlyphs("Loaded geometry of 90 out of 95 glyphs"));
    EXPECT_FALSE(cli::generatorOutputHasMissingGlyphs("Loaded geometry of 95 out of 95 glyphs"));
    EXPECT_TRUE(cli::generatorOutputHasMissingGlyphs("Warning: missing 3 codepoints"));
    EXPECT_FALSE(cli::generatorOutputHasMissingGlyphs("Missing 0 codepoints"));
  }

  TEST(RefletCliAssetsFmtsAndIcons, IconScanner) {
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

  TEST(RefletCliAssetsFmtsAndIcons, IconGeneratorAllPlatforms) {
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

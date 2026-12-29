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
#include <nlohmann/json.hpp>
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

  TEST(RefletCliAssetsIcons, DefaultMidGrayDuoAndVectorDrawable) {
    TempDir tmp("icons_default");
    cli::CliContext ctx;

    cli::CreateOptions opts;
    opts.name = "DefaultIconApp";
    opts.parent_dir = cli::pathToUtf8(tmp.path);
    opts.tmpl = "app";
    opts.platforms = "all";
    opts.org = "io.acme";
    EXPECT_EQ(cli::runCreateCommand(ctx, opts), 0);

    const fs::path proj = tmp.path / "DefaultIconApp";
    const fs::path res = proj / "android" / "app" / "src" / "main" / "res";

    // Default Mid Gray Duo VectorDrawable layers emitted in 108dp viewport.
    const auto bg_xml = cli::readAllText(res / "drawable" / "ic_launcher_background.xml");
    const auto fg_xml = cli::readAllText(res / "drawable" / "ic_launcher_foreground.xml");
    const auto mono_xml = cli::readAllText(res / "drawable" / "ic_launcher_monochrome.xml");
    ASSERT_TRUE(bg_xml.has_value());
    ASSERT_TRUE(fg_xml.has_value());
    ASSERT_TRUE(mono_xml.has_value());
    EXPECT_NE(bg_xml->find("#DCE1E9"), std::string::npos);
    EXPECT_NE(bg_xml->find("android:pathData=\"M0,0H108V108H0Z\""), std::string::npos);
    EXPECT_NE(bg_xml->find("android:viewportWidth=\"108\""), std::string::npos);
    EXPECT_NE(fg_xml->find("#0C88FC"), std::string::npos);
    EXPECT_NE(fg_xml->find("#145FB3"), std::string::npos);
    EXPECT_NE(fg_xml->find("android:viewportWidth=\"108\""), std::string::npos);
    EXPECT_NE(mono_xml->find("#FFFFFF"), std::string::npos);

    const auto adapt = cli::readAllText(res / "mipmap-anydpi-v26" / "ic_launcher.xml");
    const auto adapt_round = cli::readAllText(res / "mipmap-anydpi-v26" / "ic_launcher_round.xml");
    ASSERT_TRUE(adapt.has_value());
    ASSERT_TRUE(adapt_round.has_value());
    EXPECT_NE(adapt->find("<background android:drawable=\"@drawable/ic_launcher_background\" />"), std::string::npos);
    EXPECT_NE(adapt->find("<foreground android:drawable=\"@drawable/ic_launcher_foreground\" />"), std::string::npos);
    EXPECT_NE(adapt->find("<monochrome android:drawable=\"@drawable/ic_launcher_monochrome\" />"), std::string::npos);
    EXPECT_NE(adapt_round->find("<monochrome android:drawable=\"@drawable/ic_launcher_monochrome\" />"),
              std::string::npos);

    // Android manifest sets has_icon = true on create.
    const auto man = cli::readAllText(proj / "android" / "app" / "src" / "main" / "AndroidManifest.xml");
    ASSERT_TRUE(man.has_value());
    EXPECT_NE(man->find("android:icon=\"@mipmap/ic_launcher\""), std::string::npos);
    EXPECT_NE(man->find("android:roundIcon=\"@mipmap/ic_launcher_round\""), std::string::npos);

    // Linux scalable SVG + PNG buckets.
    const auto linux_svg =
        cli::readAllText(proj / "linux" / "icons" / "hicolor" / "scalable" / "apps" / "defaulticonapp.svg");
    ASSERT_TRUE(linux_svg.has_value());
    EXPECT_NE(linux_svg->find("#0C88FC"), std::string::npos);
    EXPECT_TRUE(fs::is_regular_file(proj / "linux" / "icons" / "hicolor" / "256x256" / "apps" / "defaulticonapp.png"));

    // Web favicon.svg + manifest purpose "any maskable".
    const auto fav_svg = cli::readAllText(proj / "web" / "favicon.svg");
    ASSERT_TRUE(fav_svg.has_value());
    EXPECT_NE(fav_svg->find("#DCE1E9"), std::string::npos);
    const auto web_html = cli::readAllText(proj / "web" / "index.html");
    ASSERT_TRUE(web_html.has_value());
    EXPECT_NE(web_html->find("favicon.svg"), std::string::npos);
    const auto web_manifest_text = cli::readAllText(proj / "web" / "manifest.webmanifest");
    ASSERT_TRUE(web_manifest_text.has_value());
    const auto web_manifest = nlohmann::json::parse(*web_manifest_text);
    ASSERT_TRUE(web_manifest.contains("icons") && web_manifest["icons"].is_array() && !web_manifest["icons"].empty());
    EXPECT_EQ(web_manifest["icons"][0].value("purpose", ""), "any maskable");
  }

  TEST(RefletCliAssetsIcons, CustomSvgAndSeparateLayers) {
    TempDir tmp("icons_svg_layers");
    const fs::path proj = tmp.path / "SvgApp";
    for (const char* p : {"android", "linux", "web"}) {
      fs::create_directories(proj / p);
    }

    const fs::path src_svg = tmp.path / "src.svg";
    const fs::path fg_svg = tmp.path / "fg.svg";
    const fs::path mono_svg = tmp.path / "mono.svg";
    const fs::path complex_svg = tmp.path / "complex.svg";
    EXPECT_TRUE(cli::writeAllText(src_svg,
                                  "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 256 256\">"
                                  "<rect width=\"256\" height=\"256\" fill=\"#102030\"/>"
                                  "<circle cx=\"128\" cy=\"128\" r=\"64\" fill=\"#00AAFF\"/>"
                                  "</svg>"));
    EXPECT_TRUE(cli::writeAllText(fg_svg,
                                  "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 256 256\">"
                                  "<circle cx=\"128\" cy=\"128\" r=\"56\" fill=\"#22CC88\"/>"
                                  "</svg>"));
    EXPECT_TRUE(cli::writeAllText(mono_svg,
                                  "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 256 256\">"
                                  "<rect x=\"72\" y=\"72\" width=\"112\" height=\"112\" rx=\"20\" fill=\"#000000\"/>"
                                  "</svg>"));
    EXPECT_TRUE(cli::writeAllText(complex_svg,
                                  "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 256 256\">"
                                  "<defs><linearGradient id=\"g\"><stop offset=\"0\" stop-color=\"#ff0000\"/>"
                                  "<stop offset=\"1\" stop-color=\"#0000ff\"/></linearGradient></defs>"
                                  "<circle cx=\"128\" cy=\"128\" r=\"96\" fill=\"url(#g)\"/>"
                                  "</svg>"));

    // 1. Simple SVG + separate foreground/monochrome/background -> VectorDrawable XMLs.
    cli::IconGenOptions opts;
    opts.project_dir = proj;
    opts.source_png = src_svg;
    opts.foreground_path = fg_svg;
    opts.monochrome_png = mono_svg;
    opts.background = "#112233";
    opts.app_name = "SvgApp";
    opts.slug = "svgapp";
    opts.theme_color = "#112233";
    cli::IconGenResult gres;
    std::string err;
    ASSERT_TRUE(cli::generateAppIcons(opts, gres, err)) << err;

    const fs::path res = proj / "android" / "app" / "src" / "main" / "res";
    const auto bg_xml = cli::readAllText(res / "drawable" / "ic_launcher_background.xml");
    const auto fg_xml = cli::readAllText(res / "drawable" / "ic_launcher_foreground.xml");
    const auto mono_xml = cli::readAllText(res / "drawable" / "ic_launcher_monochrome.xml");
    ASSERT_TRUE(bg_xml.has_value() && fg_xml.has_value() && mono_xml.has_value());
    EXPECT_NE(bg_xml->find("#112233"), std::string::npos);
    EXPECT_NE(fg_xml->find("#22CC88"), std::string::npos);
    EXPECT_NE(mono_xml->find("#FFFFFF"), std::string::npos);
    EXPECT_TRUE(fs::is_regular_file(proj / "linux" / "icons" / "hicolor" / "scalable" / "apps" / "svgapp.svg"));
    EXPECT_TRUE(fs::is_regular_file(proj / "web" / "favicon.svg"));

    // 2. Complex SVG with linearGradient falls back cleanly to 432x432 drawable-xxxhdpi PNG (stale XML removed).
    cli::IconGenOptions c_opts;
    c_opts.project_dir = proj;
    c_opts.source_png = complex_svg;
    c_opts.background = "#0F172A";
    c_opts.app_name = "SvgApp";
    c_opts.slug = "svgapp";
    ASSERT_TRUE(cli::generateAppIcons(c_opts, gres, err)) << err;
    EXPECT_FALSE(fs::exists(res / "drawable" / "ic_launcher_foreground.xml"));
    EXPECT_TRUE(fs::is_regular_file(res / "drawable-xxxhdpi" / "ic_launcher_foreground.png"));
    EXPECT_FALSE(fs::exists(res / "drawable" / "ic_launcher_monochrome.xml"));
    EXPECT_TRUE(fs::is_regular_file(res / "drawable-xxxhdpi" / "ic_launcher_monochrome.png"));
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

    // Check Android adaptive + monochrome PNG fallback (stale default XML removed) + Linux hicolor + Web PWA
    EXPECT_TRUE(fs::is_regular_file(proj / "android" / "app" / "src" / "main" / "res" / "mipmap-anydpi-v26" /
                                    "ic_launcher.xml"));
    EXPECT_FALSE(
        fs::exists(proj / "android" / "app" / "src" / "main" / "res" / "drawable" / "ic_launcher_foreground.xml"));
    EXPECT_TRUE(fs::is_regular_file(proj / "android" / "app" / "src" / "main" / "res" / "drawable-xxxhdpi" /
                                    "ic_launcher_foreground.png"));
    EXPECT_FALSE(
        fs::exists(proj / "android" / "app" / "src" / "main" / "res" / "drawable" / "ic_launcher_monochrome.xml"));
    EXPECT_TRUE(fs::is_regular_file(proj / "android" / "app" / "src" / "main" / "res" / "drawable-xxxhdpi" /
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

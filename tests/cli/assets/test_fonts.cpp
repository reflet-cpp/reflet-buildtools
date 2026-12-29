#include "cli/assets/fonts/font_registry.h"
#include "cli/base/cli_context.h"
#include "cli/commands/assets/font_command.h"
#include "cli/commands/project/config_command.h"
#include "cli/commands/project/create_command.h"
#include "cli/platform/http_server.h"
#include "cli/platform/paths.h"
#include "common/test_helpers.h"

#include <gtest/gtest.h>
#include <string>
#if !defined(_WIN32)
#include <thread>
#endif
#include <vector>

namespace {

  namespace fs = std::filesystem;
  namespace cli = reflet::cli;
  using cli::test::TempDir;

  TEST(RefletCliAssetsFonts, FontParsers) {
    std::string err;

    // 1. Fontsource catalog + metadata JSON
    std::vector<cli::FontCatalogEntry> fs_cat;
    const char* fs_catalog_json = R"json([
      {"id":"lato","family":"Lato","category":"sans-serif","subsets":["latin","latin-ext"],"weights":[400,700],"styles":["normal","italic"]},
      {"id":"inter","family":"Inter","category":"sans-serif","subsets":["latin","cyrillic"],"weights":[400,500,700],"styles":["normal"]}
    ])json";
    ASSERT_TRUE(cli::parseFontsourceCatalog(fs_catalog_json, fs_cat, err)) << err;
    ASSERT_EQ(fs_cat.size(), 2u);
    EXPECT_TRUE(fs_cat[0].id == "lato" && fs_cat[0].family == "Lato" && fs_cat[0].source == "fontsource");
    EXPECT_TRUE(fs_cat[1].subsets.size() == 2u && fs_cat[1].subsets[1] == "cyrillic");

    cli::FontFamilyMeta fs_meta;
    const char* fs_meta_json = R"json({
      "id":"lato",
      "family":"Lato",
      "subsets":["latin","latin-ext"],
      "weights":[400,700],
      "styles":["normal"],
      "variants":{
        "400":{"normal":{"latin":{"url":{"ttf":"https://example.test/lato-latin-400.ttf","woff2":"https://example.test/lato-latin-400.woff2"}}}},
        "700":{"normal":{"latin":{"url":{"woff2":"https://example.test/lato-latin-700.woff2"}}}}
      }
    })json";
    ASSERT_TRUE(cli::parseFontsourceMetadata(fs_meta_json, fs_meta, err)) << err;
    EXPECT_EQ(fs_meta.id, "lato");
    ASSERT_EQ(fs_meta.faces.size(), 2u);
    EXPECT_TRUE(fs_meta.faces[0].urls.front().ends_with(".ttf"));  // ttf preferred over woff2

    // 2. Bunny list JSON
    std::vector<cli::FontCatalogEntry> bunny_cat;
    const char* bunny_json = R"json({
      "roboto":{"familyName":"Roboto","category":"sans-serif","subsets":["latin","cyrillic"],"weights":[400,700],"styles":["normal","italic"]}
    })json";
    ASSERT_TRUE(cli::parseBunnyList(bunny_json, bunny_cat, err)) << err;
    ASSERT_EQ(bunny_cat.size(), 1u);
    EXPECT_TRUE(bunny_cat[0].family == "Roboto" && bunny_cat[0].source == "bunny");

    // 3. Google / Bunny CSS2 extraction
    const char* css2 = R"css(
/* cyrillic */
@font-face {
  font-family: 'Lato';
  font-style: normal;
  font-weight: 400;
  src: url(https://fonts.gstatic.com/s/lato/v24/lato-cyr.ttf) format('truetype');
}
/* latin */
@font-face {
  font-family: 'Lato';
  font-style: normal;
  font-weight: 400;
  src: url(https://fonts.gstatic.com/s/lato/v24/lato-latin-400.woff2) format('woff2');
}
/* latin */
@font-face {
  font-family: 'Lato';
  font-style: italic;
  font-weight: 700;
  src: url(https://fonts.gstatic.com/s/lato/v24/lato-latin-700i.ttf) format('truetype');
}
)css";
    const auto faces = cli::parseCss2FontFaces(css2);
    ASSERT_EQ(faces.size(), 3u);
    EXPECT_TRUE(faces[0].subset == "cyrillic" && faces[0].weight == 400 && !faces[0].italic);
    EXPECT_TRUE(faces[1].subset == "latin" && faces[1].urls.front().ends_with(".woff2"));
    EXPECT_TRUE(faces[2].subset == "latin" && faces[2].weight == 700 && faces[2].italic);

    const std::string gurl = cli::buildCss2Url("https://fonts.googleapis.com", "Open Sans", {700, 400}, true);
    EXPECT_NE(gurl.find("Open+Sans"), std::string::npos);
    EXPECT_NE(gurl.find("ital,wght@0,400;0,700;1,400;1,700"), std::string::npos);

    // 4. Google catalog JSON (with XSSI prefix)
    std::vector<cli::FontCatalogEntry> g_cat;
    const char* g_json =
        ")]}'\n{\"familyMetadataList\":[{\"family\":\"Inter\",\"category\":\"SANS_SERIF\",\"subsets\":[\"latin\"],"
        "\"fonts\":{\"400\":{},\"700i\":{}}}]}";
    ASSERT_TRUE(cli::parseGoogleCatalog(g_json, g_cat, err)) << err;
    ASSERT_EQ(g_cat.size(), 1u);
    EXPECT_TRUE(g_cat[0].id == "inter" && g_cat[0].weights.size() == 2u);

    // 5. Custom JSON registry parsing
    std::vector<cli::FontFamilyMeta> custom_metas;
    const char* custom_json = R"json({
      "fonts": [{
        "id": "brand-sans",
        "family": "Brand Sans",
        "subsets": ["latin"],
        "weights": [400, 700],
        "styles": ["normal"],
        "files": {
          "400-normal": "files/brand-400.ttf",
          "700-normal": "https://cdn.example.test/brand-700.woff2"
        }
      }]
    })json";
    ASSERT_TRUE(cli::parseCustomFontRegistry(custom_json, "http://127.0.0.1:9999/registry.json", custom_metas, err))
        << err;
    ASSERT_EQ(custom_metas.size(), 1u);
    EXPECT_EQ(custom_metas[0].faces.size(), 2u);
    bool saw_resolved = false;
    for (const auto& f : custom_metas[0].faces) {
      if (f.weight == 400 && f.urls.front() == "http://127.0.0.1:9999/files/brand-400.ttf") {
        saw_resolved = true;
      }
    }
    EXPECT_TRUE(saw_resolved);
    EXPECT_TRUE(cli::isDirectFontUrl("https://example.test/MyFont-Regular.ttf"));
    EXPECT_FALSE(cli::isDirectFontUrl("Lato"));
    EXPECT_EQ(cli::fontSlug("Open Sans"), "open-sans");
  }

#if !defined(_WIN32)
  TEST(RefletCliAssetsFonts, RegistryMockServerAndConfigSync) {
    TempDir tmp("font_mock");
    const fs::path srv_root = tmp.path / "srv";
    const fs::path proj = tmp.path / "proj";
    const fs::path cache = tmp.path / "cache";
    const fs::path sources_toml = tmp.path / "font_sources.toml";
    std::error_code mkdir_ec;
    fs::create_directories(srv_root / "v1" / "fonts", mkdir_ec);
    fs::create_directories(srv_root / "cdn" / "lato@latest", mkdir_ec);
    fs::create_directories(srv_root / "direct", mkdir_ec);
    fs::create_directories(proj, mkdir_ec);

    // Minimal valid TrueType binary header (sfnt 0x00010000).
    const std::string fake_ttf("\x00\x01\x00\x00\x00\x0C\x00\x80\x00\x03\x00\x40", 12u);
    EXPECT_TRUE(cli::writeAllText(srv_root / "cdn" / "lato@latest" / "latin-400-normal.ttf", fake_ttf));
    EXPECT_TRUE(cli::writeAllText(srv_root / "cdn" / "lato@latest" / "latin-700-normal.ttf", fake_ttf));
    EXPECT_TRUE(cli::writeAllText(srv_root / "cdn" / "lato@latest" / "latin-ext-400-normal.ttf", fake_ttf));
    EXPECT_TRUE(cli::writeAllText(srv_root / "cdn" / "lato@latest" / "latin-ext-700-normal.ttf", fake_ttf));
    EXPECT_TRUE(cli::writeAllText(srv_root / "direct" / "MyBrand-Regular.ttf", fake_ttf));

    cli::StaticHttpServer srv;
    std::string err;
    ASSERT_TRUE(srv.start(srv_root, "127.0.0.1", 0, err)) << err;
    const std::string base = "http://127.0.0.1:" + std::to_string(srv.port());

    const std::string fs_catalog =
        R"([{"id":"lato","family":"Lato","category":"sans-serif","subsets":["latin","latin-ext"],"weights":[400,700],"styles":["normal"]}])";
    const std::string fs_lato =
        R"({"id":"lato","family":"Lato","subsets":["latin","latin-ext"],"weights":[400,700],"styles":["normal"],"variants":{)"
        R"("400":{"normal":{"latin":{"url":{"ttf":")" +
        base + R"(/cdn/lato@latest/latin-400-normal.ttf"}},"latin-ext":{"url":{"ttf":")" + base +
        R"(/cdn/lato@latest/latin-ext-400-normal.ttf"}}}},)"
        R"("700":{"normal":{"latin":{"url":{"ttf":")" +
        base + R"(/cdn/lato@latest/latin-700-normal.ttf"}},"latin-ext":{"url":{"ttf":")" + base +
        R"(/cdn/lato@latest/latin-ext-700-normal.ttf"}}}}}})";
    EXPECT_TRUE(cli::writeAllText(srv_root / "v1" / "fonts.json", fs_catalog));
    EXPECT_TRUE(cli::writeAllText(srv_root / "v1" / "fonts" / "lato", fs_lato));

    const std::string custom_reg =
        R"({"fonts":[{"id":"brand","family":"Brand","subsets":["latin"],"weights":[400],"styles":["normal"],"files":{"400-normal":")" +
        base + R"(/direct/MyBrand-Regular.ttf"}}]})";
    EXPECT_TRUE(cli::writeAllText(srv_root / "custom.json", custom_reg));

    std::thread th([&]() { srv.serveLoop(); });

    cli::CliContext ctx;
    cli::FontRegistryOptions reg_opts;
    reg_opts.fontsource_url = base;
    reg_opts.fontsource_cdn_url = base + "/cdn";
    reg_opts.bunny_url = "http://127.0.0.1:1";
    reg_opts.google_url = "http://127.0.0.1:1";
    reg_opts.google_catalog_url = "http://127.0.0.1:1";
    reg_opts.cache_dir = cache;
    reg_opts.user_sources_file = sources_toml;

    const fs::path toml_path = proj / "reflet.toml";
    EXPECT_TRUE(cli::writeAllText(toml_path, "[project]\nname = \"FontApp\"\n\n[assets]\nmode = \"directory\"\n"));

    // Auto-Lato via ensureDefaultFont
    const cli::FontEnsureResult ens = cli::ensureDefaultFont(ctx, toml_path, reg_opts);
    EXPECT_TRUE(ens.installed && ens.family == "Lato" && ens.source == "fontsource");
    EXPECT_TRUE(fs::is_regular_file(proj / "assets" / "fonts" / "lato-latin-400-normal.ttf"));
    EXPECT_TRUE(fs::is_regular_file(proj / "assets" / "fonts" / "lato-latin-700-normal.ttf"));
    EXPECT_TRUE(fs::is_regular_file(cache / "fontsource" / "lato" / "lato-latin-400-normal.ttf"));

    // Cache hit verification on second fetch
    {
      cli::FontRegistry reg(ctx, reg_opts);
      cli::FontRequest req;
      req.family = "Lato";
      req.weights = {400, 700};
      req.subsets = {"latin", "latin-ext"};
      req.source = "fontsource";
      cli::FetchedFontFamily fetched;
      EXPECT_TRUE(reg.fetch(req, fetched, err)) << err;
      EXPECT_TRUE(fetched.all_from_cache && reg.stats().downloads == 0 && reg.stats().cache_hits == 4);
    }

    // sources add / list / remove + add from custom source + direct URL
    EXPECT_EQ(cli::runFontSourcesAddCommand("corp", base + "/custom.json", reg_opts), 0);
    EXPECT_EQ(cli::runFontSourcesListCommand(cli::pathToUtf8(toml_path), reg_opts), 0);

    cli::FontAddOptions add_custom;
    add_custom.family_or_url = "Brand";
    add_custom.source = "corp";
    add_custom.weights = "400";
    add_custom.subsets = "latin";
    add_custom.toml_path = cli::pathToUtf8(toml_path);
    EXPECT_EQ(cli::runFontAddCommand(ctx, add_custom, reg_opts), 0);

    cli::FontAddOptions add_url;
    add_url.family_or_url = base + "/direct/MyBrand-Regular.ttf";
    add_url.make_default = true;
    add_url.toml_path = cli::pathToUtf8(toml_path);
    EXPECT_EQ(cli::runFontAddCommand(ctx, add_url, reg_opts), 0);

    EXPECT_EQ(cli::runFontListCommand(cli::pathToUtf8(toml_path)), 0);
    EXPECT_EQ(cli::runFontDefaultCommand("Lato", cli::pathToUtf8(toml_path)), 0);

    cli::FontRemoveOptions rm_opts;
    rm_opts.family = "Brand";
    rm_opts.delete_files = true;
    rm_opts.toml_path = cli::pathToUtf8(toml_path);
    EXPECT_EQ(cli::runFontRemoveCommand(rm_opts), 0);

    cli::FontSyncOptions sync_opts;
    sync_opts.toml_path = cli::pathToUtf8(toml_path);
    EXPECT_EQ(cli::runFontSyncCommand(ctx, sync_opts, reg_opts), 0);
    EXPECT_EQ(cli::runFontSourcesRemoveCommand("corp", reg_opts), 0);

    // config sync wires REFLET_EXTRA_FONT_DIRS & REFLET_DEFAULT_FONT_FAMILY,
    // and bootstrap template uses REFLET_BUILD_TESTS OFF + EXCLUDE_FROM_ALL.
    const fs::path cfg_out = proj / "reflet.config.cmake";
    EXPECT_EQ(cli::runConfigSyncCommand(toml_path, cfg_out), 0);
    const auto cfg_text = cli::readAllText(cfg_out);
    ASSERT_TRUE(cfg_text.has_value());
    EXPECT_TRUE(cfg_text->find("REFLET_EXTRA_FONT_DIRS assets/fonts") != std::string::npos ||
                cfg_text->find("REFLET_EXTRA_FONT_DIRS \"assets/fonts\"") != std::string::npos);
    EXPECT_NE(cfg_text->find("REFLET_DEFAULT_FONT_FAMILY \"Lato\""), std::string::npos);

    // Verify bootstrap template (no removed REFLET_BUILD_DEMO/DEMOS flags, EXCLUDE_FROM_ALL present)
    const fs::path boot_proj = tmp.path / "boot_proj";
    cli::CreateOptions copts;
    copts.name = "BootApp";
    copts.parent_dir = cli::pathToUtf8(boot_proj);
    copts.tmpl = "app";
    copts.no_default_font = true;
    EXPECT_EQ(cli::runCreateCommand(ctx, copts), 0);
    const auto boot_text = cli::readAllText(boot_proj / "BootApp" / "cmake" / "reflet_bootstrap.cmake");
    ASSERT_TRUE(boot_text.has_value());
    EXPECT_NE(boot_text->find("REFLET_BUILD_TESTS OFF"), std::string::npos);
    EXPECT_EQ(boot_text->find("REFLET_BUILD_DEMO"), std::string::npos);
    EXPECT_EQ(boot_text->find("REFLET_BUILD_DEMOS"), std::string::npos);
    EXPECT_NE(boot_text->find("EXCLUDE_FROM_ALL"), std::string::npos);

    // Offline auto-Lato with an empty cache never hard-fails
    cli::FontRegistryOptions offline_opts = reg_opts;
    offline_opts.cache_dir = tmp.path / "empty_cache";
    offline_opts.offline = true;
    const cli::FontEnsureResult off = cli::ensureDefaultFont(ctx, boot_proj / "BootApp" / "reflet.toml", offline_opts);
    EXPECT_FALSE(off.installed);
    EXPECT_NE(off.warning.find("reflet font sync"), std::string::npos);

    srv.stop();
    th.join();
  }
#endif

}  // namespace

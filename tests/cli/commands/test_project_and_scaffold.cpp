#include "cli/base/cli_context.h"
#include "cli/commands/env/doctor_command.h"
#include "cli/commands/project/config_command.h"
#include "cli/commands/project/create_command.h"
#include "cli/commands/project/platform_command.h"
#include "cli/commands/project/platform_scaffold.h"
#include "cli/platform/paths.h"
#include "common/test_helpers.h"

#include <gtest/gtest.h>
#include <cstddef>
#include <string>

namespace {

  namespace fs = std::filesystem;
  namespace cli = reflet::cli;
  using cli::test::TempDir;

  TEST(RefletCliProjectAndScaffold, TomlConfigAndCreate) {
    TempDir tmp("create");
    cli::CliContext ctx;
    cli::CreateOptions opts;
    opts.name = "MyDemo";
    opts.parent_dir = cli::pathToUtf8(tmp.path);
    opts.tmpl = "material";
    opts.preset = "m3";
    opts.kit_source = "github";
    opts.strip_fonts = true;
    opts.traceql = true;
    opts.ota = true;
    EXPECT_EQ(cli::runCreateCommand(ctx, opts), 0);

    const fs::path proj = tmp.path / "MyDemo";
    const auto cfg = cli::readAllText(proj / "reflet.config.cmake");
    ASSERT_TRUE(cfg.has_value());
    EXPECT_NE(cfg->find("STANDARD 26"), std::string::npos);
    EXPECT_NE(cfg->find("TRACEQL ON"), std::string::npos);
    EXPECT_EQ(cfg->find("MATERIAL_PRESETS"), std::string::npos);
    EXPECT_EQ(cfg->find("MATERIAL_ICON_VECTOR_FALLBACK"), std::string::npos);

    // Verify --kit-source submodule emits `if(NOT TARGET ...)` + `third_party/reflet` + `kits/...`
    cli::CreateOptions sub_opts;
    sub_opts.name = "SubDemo";
    sub_opts.parent_dir = cli::pathToUtf8(tmp.path);
    sub_opts.tmpl = "material";
    sub_opts.kit_source = "submodule";
    EXPECT_EQ(cli::runCreateCommand(ctx, sub_opts), 0);
    const auto sub_cm = cli::readAllText(tmp.path / "SubDemo" / "CMakeLists.txt");
    const auto sub_bs = cli::readAllText(tmp.path / "SubDemo" / "cmake" / "reflet_bootstrap.cmake");
    const auto sub_kits_cm = cli::readAllText(tmp.path / "SubDemo" / "reflet.kits.cmake");
    ASSERT_TRUE(sub_cm.has_value());
    EXPECT_NE(sub_cm->find("cmake/reflet_bootstrap.cmake"), std::string::npos);
    ASSERT_TRUE(sub_bs.has_value());
    EXPECT_NE(sub_bs->find("if(NOT TARGET Reflet::Ui)"), std::string::npos);
    EXPECT_NE(sub_bs->find("third_party/reflet"), std::string::npos);
    EXPECT_NE(sub_bs->find("reflet.kits.cmake"), std::string::npos);
    ASSERT_TRUE(sub_kits_cm.has_value());
    EXPECT_NE(sub_kits_cm->find("kits/material"), std::string::npos);

    const fs::path bad_toml = tmp.path / "bad.toml";
    EXPECT_TRUE(cli::writeAllText(bad_toml, "[broken\nkey = "));
    std::string err;
    EXPECT_FALSE(cli::syncConfigFile(bad_toml, tmp.path / "bad.cmake", err));
    EXPECT_FALSE(err.empty());
  }

  TEST(RefletCliProjectAndScaffold, MultiplatformScaffolding) {
    TempDir tmp("multiplat");
    cli::CliContext ctx;

    // 1. All 5 platforms with --org dev.reflet
    cli::CreateOptions all_opts;
    all_opts.name = "MultiApp";
    all_opts.parent_dir = cli::pathToUtf8(tmp.path);
    all_opts.tmpl = "app";
    all_opts.platforms = "android,linux,macos,windows,web";
    all_opts.org = "dev.reflet";
    all_opts.ota = true;
    EXPECT_EQ(cli::runCreateCommand(ctx, all_opts), 0);

    const fs::path multi = tmp.path / "MultiApp";
    EXPECT_TRUE(fs::is_regular_file(multi / "android" / "settings.gradle.kts"));
    EXPECT_TRUE(fs::is_regular_file(multi / "android" / "build.gradle.kts"));
    EXPECT_TRUE(fs::is_regular_file(multi / "android" / "app" / "build.gradle.kts"));
    EXPECT_TRUE(fs::is_regular_file(multi / "android" / "app" / "src" / "main" / "AndroidManifest.xml"));
    EXPECT_TRUE(fs::is_regular_file(multi / "android" / "app" / "src" / "main" / "java" / "dev" / "reflet" /
                                    "multiapp" / "MainActivity.kt"));
    const auto multi_settings = cli::readAllText(multi / "android" / "settings.gradle.kts");
    const auto multi_gradle = cli::readAllText(multi / "android" / "app" / "build.gradle.kts");
    EXPECT_TRUE(multi_settings.has_value() && multi_settings->find("includeBuild(") != std::string::npos);
    EXPECT_TRUE(multi_gradle.has_value() && multi_gradle->find("dev.reflet:reflet-android:") != std::string::npos &&
                multi_gradle->find("isMinifyEnabled = true") != std::string::npos &&
                multi_gradle->find("c++_static") != std::string::npos &&
                multi_gradle->find("vcsInfo { include = false }") != std::string::npos &&
                multi_gradle->find("reflet-jni-r8-sync.gradle.kts") != std::string::npos);
    EXPECT_FALSE(fs::exists(multi / "android" / "app" / "src" / "main" / "java" / "dev" / "reflet" / "runtime" /
                            "RefletActivity.kt"));
    EXPECT_FALSE(fs::exists(multi / "src" / "android_bridge.cpp"));
    EXPECT_TRUE(fs::is_regular_file(multi / "macos" / "Info.plist"));
    EXPECT_TRUE(fs::is_regular_file(multi / "windows" / "app.manifest"));
    EXPECT_TRUE(fs::is_regular_file(multi / "windows" / "app.rc"));
    EXPECT_TRUE(fs::is_regular_file(multi / "linux" / "multiapp.desktop"));
    EXPECT_TRUE(fs::is_regular_file(multi / "web" / "index.html"));

    const auto multi_main = cli::readAllText(multi / "app" / "main.cpp");
    EXPECT_FALSE(fs::exists(multi / "src"));
    ASSERT_TRUE(multi_main.has_value());
    EXPECT_NE(multi_main->find("class MultiAppApp final : public reflet::Application"), std::string::npos);
    EXPECT_NE(multi_main->find("REFLET_APP(MultiAppApp)"), std::string::npos);
    EXPECT_EQ(multi_main->find("int main("), std::string::npos);

    const auto multi_cm = cli::readAllText(multi / "CMakeLists.txt");
    const auto multi_bs = cli::readAllText(multi / "cmake" / "reflet_bootstrap.cmake");
    ASSERT_TRUE(multi_cm.has_value());
    EXPECT_NE(multi_cm->find("cmake/reflet_bootstrap.cmake"), std::string::npos);
    ASSERT_TRUE(multi_bs.has_value());
    EXPECT_NE(multi_bs->find("if(ANDROID)"), std::string::npos);
    EXPECT_NE(multi_bs->find("add_library(MultiApp SHARED app/main.cpp)"), std::string::npos);
    EXPECT_NE(multi_bs->find("add_dependencies(MultiApp RefletFpakBundle)"), std::string::npos);
    const auto multi_cfg = cli::readAllText(multi / "reflet.config.cmake");
    ASSERT_TRUE(multi_cfg.has_value());
    EXPECT_NE(multi_cfg->find("FPAK_ASSETS ${CMAKE_SOURCE_DIR}/assets"), std::string::npos);
    EXPECT_EQ(multi_bs->find("android_bridge.cpp"), std::string::npos);
    EXPECT_NE(multi_bs->find("elseif(EMSCRIPTEN)"), std::string::npos);
    EXPECT_NE(multi_bs->find("MACOSX_BUNDLE TRUE"), std::string::npos);
    const auto web_html = cli::readAllText(multi / "web" / "index.html");
    EXPECT_TRUE(web_html.has_value() && web_html->find("{{{ SCRIPT }}}") != std::string::npos);

    const auto man = cli::readAllText(multi / "android" / "app" / "src" / "main" / "AndroidManifest.xml");
    EXPECT_TRUE(man.has_value() && man->find("android.permission.INTERNET") != std::string::npos);
    EXPECT_TRUE(man.has_value() && man->find("android:icon=\"@mipmap/ic_launcher\"") != std::string::npos);
    EXPECT_TRUE(fs::is_regular_file(multi / "android" / "app" / "src" / "main" / "res" / "drawable" /
                                    "ic_launcher_foreground.xml"));
    EXPECT_TRUE(fs::is_regular_file(multi / "android" / "app" / "src" / "main" / "res" / "drawable" /
                                    "ic_launcher_monochrome.xml"));
    EXPECT_TRUE(fs::is_regular_file(multi / "android" / "app" / "src" / "main" / "res" / "drawable" /
                                    "ic_launcher_background.xml"));
    EXPECT_TRUE(fs::is_regular_file(multi / "linux" / "icons" / "hicolor" / "scalable" / "apps" / "multiapp.svg"));
    EXPECT_TRUE(fs::is_regular_file(multi / "web" / "favicon.svg"));

    // 2. Single-platform create -> no other folders -> platform add android -> platform remove android --delete
    cli::CreateOptions single_opts;
    single_opts.name = "SingleApp";
    single_opts.parent_dir = cli::pathToUtf8(tmp.path);
    single_opts.tmpl = "app";
    single_opts.platforms = "linux";
    EXPECT_EQ(cli::runCreateCommand(ctx, single_opts), 0);

    const fs::path single = tmp.path / "SingleApp";
    EXPECT_TRUE(fs::is_directory(single / "linux"));
    EXPECT_FALSE(fs::exists(single / "android"));
    EXPECT_FALSE(fs::exists(single / "macos"));
    EXPECT_FALSE(fs::exists(single / "windows"));
    EXPECT_FALSE(fs::exists(single / "web"));

    const std::string single_toml = cli::pathToUtf8(single / "reflet.toml");
    EXPECT_EQ(cli::runPlatformAddCommand(ctx, "android", single_toml), 0);
    EXPECT_TRUE(fs::is_regular_file(single / "android" / "settings.gradle.kts"));
    const auto single_gradle = cli::readAllText(single / "android" / "app" / "build.gradle.kts");
    EXPECT_TRUE(single_gradle.has_value() && single_gradle->find("dev.reflet:reflet-android:") != std::string::npos &&
                single_gradle->find("c++_static") != std::string::npos &&
                single_gradle->find("vcsInfo { include = false }") != std::string::npos &&
                single_gradle->find("reflet-jni-r8-sync.gradle.kts") != std::string::npos);
    EXPECT_FALSE(fs::exists(single / "android" / "app" / "src" / "main" / "java" / "dev" / "reflet" / "runtime" /
                            "RefletActivity.kt"));
    EXPECT_FALSE(fs::exists(single / "src" / "android_bridge.cpp"));
    EXPECT_EQ(cli::runPlatformListCommand(single_toml), 0);

    EXPECT_EQ(cli::runPlatformRemoveCommand("android", true, single_toml), 0);
    EXPECT_FALSE(fs::exists(single / "android"));
  }

  TEST(RefletCliProjectAndScaffold, FileTemplatesAndNonDestructiveUpdates) {
    TempDir tmp("tpl_guard");
    cli::CliContext ctx;

    cli::CreateOptions opts;
    opts.name = "GuardApp";
    opts.parent_dir = cli::pathToUtf8(tmp.path);
    opts.tmpl = "app";
    opts.platforms = "android,linux,web";
    opts.org = "dev.reflet";
    EXPECT_EQ(cli::runCreateCommand(ctx, opts), 0);

    const fs::path proj = tmp.path / "GuardApp";
    EXPECT_TRUE(fs::is_regular_file(proj / ".reflet" / "scaffold-lock.json"));
    EXPECT_TRUE(fs::is_regular_file(proj / "cmake" / "reflet_bootstrap.cmake"));

    // Simulate user edits outside managed regions and a stale version inside a managed block.
    const fs::path cm_path = proj / "CMakeLists.txt";
    const auto orig_cm = cli::readAllText(cm_path);
    ASSERT_TRUE(orig_cm.has_value());
    EXPECT_TRUE(cli::writeAllText(cm_path, *orig_cm + "\n# USER_CUSTOM_CMAKE\n"));

    const fs::path main_path = proj / "app" / "main.cpp";
    const auto orig_main = cli::readAllText(main_path);
    ASSERT_TRUE(orig_main.has_value());
    EXPECT_TRUE(cli::writeAllText(main_path, *orig_main + "\n// USER_CUSTOM_MAIN\n"));

    const fs::path app_gradle_path = proj / "android" / "app" / "build.gradle.kts";
    const auto orig_gradle = cli::readAllText(app_gradle_path);
    ASSERT_TRUE(orig_gradle.has_value());
    std::string mod_gradle = *orig_gradle + "\n// USER_CUSTOM_GRADLE_DEP\n";
    const std::size_t cm_beg = mod_gradle.find("// >>> reflet:managed:cmake >>>");
    const std::size_t cm_end = mod_gradle.find("// <<< reflet:managed:cmake <<<");
    ASSERT_TRUE(cm_beg != std::string::npos && cm_end != std::string::npos);
    mod_gradle.replace(cm_beg, cm_end - cm_beg, "// >>> reflet:managed:cmake >>>\n      version = \"3.10.2\"\n      ");
    EXPECT_TRUE(cli::writeAllText(app_gradle_path, mod_gradle));

    const std::string toml = cli::pathToUtf8(proj / "reflet.toml");

    // 1. Dry-run must leave file untouched
    EXPECT_EQ(cli::runPlatformUpdateCommand(ctx, "android", toml, false, true), 0);
    const auto after_dry = cli::readAllText(app_gradle_path);
    EXPECT_TRUE(after_dry.has_value() && after_dry->find("3.10.2") != std::string::npos);

    // 2. Non-destructive update patches managed block while keeping user edits
    EXPECT_EQ(cli::runPlatformUpdateCommand(ctx, "android", toml, false, false), 0);
    const auto after_upd = cli::readAllText(app_gradle_path);
    ASSERT_TRUE(after_upd.has_value());
    EXPECT_NE(after_upd->find("USER_CUSTOM_GRADLE_DEP"), std::string::npos);
    EXPECT_EQ(after_upd->find("3.10.2"), std::string::npos);

    const auto after_cm = cli::readAllText(cm_path);
    const auto after_main = cli::readAllText(main_path);
    EXPECT_TRUE(after_cm.has_value() && after_cm->find("USER_CUSTOM_CMAKE") != std::string::npos);
    EXPECT_TRUE(after_main.has_value() && after_main->find("USER_CUSTOM_MAIN") != std::string::npos);

    // 3. Config sync refreshes cmake/reflet_bootstrap.cmake without overwriting CMakeLists.txt
    EXPECT_EQ(cli::runConfigSyncCommand(proj / "reflet.toml", proj / "reflet.config.cmake"), 0);
    const auto after_sync_cm = cli::readAllText(cm_path);
    EXPECT_TRUE(after_sync_cm.has_value() && after_sync_cm->find("USER_CUSTOM_CMAKE") != std::string::npos);

    // 4. Add android manifest user edit outside managed region, then `platform update` keeps it
    const fs::path man_path = proj / "android" / "app" / "src" / "main" / "AndroidManifest.xml";
    const auto orig_man = cli::readAllText(man_path);
    ASSERT_TRUE(orig_man.has_value());
    EXPECT_TRUE(cli::writeAllText(man_path, *orig_man + "<!-- USER_CUSTOM_MANIFEST -->\n"));
    EXPECT_EQ(cli::runPlatformUpdateCommand(ctx, "android", toml, false, false), 0);
    const auto after_man = cli::readAllText(man_path);
    EXPECT_TRUE(after_man.has_value() && after_man->find("USER_CUSTOM_MANIFEST") != std::string::npos);

    // 5. All bundled .inja templates render cleanly (smoke check on `reflet doctor`)
    const int doc_rc = cli::runDoctorCommand(ctx, false, true);
    EXPECT_TRUE(doc_rc == 0 || doc_rc == 1);
  }

  TEST(RefletCliProjectAndScaffold, IdentityRenameAndMigration) {
    TempDir tmp("id_migrate");
    cli::CliContext ctx;

    cli::CreateOptions opts;
    opts.name = "OldApp";
    opts.parent_dir = cli::pathToUtf8(tmp.path);
    opts.tmpl = "app";
    opts.platforms = "android,linux,macos,windows,web";
    opts.org = "com.example";
    EXPECT_EQ(cli::runCreateCommand(ctx, opts), 0);

    const fs::path proj = tmp.path / "OldApp";
    const fs::path old_kt =
        proj / "android" / "app" / "src" / "main" / "java" / "com" / "example" / "oldapp" / "MainActivity.kt";
    ASSERT_TRUE(fs::is_regular_file(old_kt));
    const auto orig_kt = cli::readAllText(old_kt);
    ASSERT_TRUE(orig_kt.has_value());
    EXPECT_TRUE(cli::writeAllText(old_kt, *orig_kt + "\n// CUSTOM_USER_KOTLIN\n"));

    // Rename org, display name, version, version_code via `reflet project set`
    cli::ProjectSetOptions sopt;
    sopt.file = cli::pathToUtf8(proj / "reflet.toml");
    sopt.name = "Renamed App";
    sopt.org = "io.acme";
    sopt.version = "2.3.4";
    sopt.version_code = 42;
    EXPECT_EQ(cli::runProjectSetCommand(ctx, sopt), 0);

    // Old MainActivity.kt removed & empty com/example pruned; new io/acme/renamed_app/MainActivity.kt has user edit!
    EXPECT_FALSE(fs::exists(old_kt));
    EXPECT_FALSE(fs::exists(proj / "android" / "app" / "src" / "main" / "java" / "com"));
    const fs::path new_kt =
        proj / "android" / "app" / "src" / "main" / "java" / "io" / "acme" / "renamed_app" / "MainActivity.kt";
    const auto migrated_kt = cli::readAllText(new_kt);
    ASSERT_TRUE(migrated_kt.has_value());
    EXPECT_NE(migrated_kt->find("package io.acme.renamed_app"), std::string::npos);
    EXPECT_NE(migrated_kt->find("CUSTOM_USER_KOTLIN"), std::string::npos);

    const auto gradle = cli::readAllText(proj / "android" / "app" / "build.gradle.kts");
    ASSERT_TRUE(gradle.has_value());
    EXPECT_NE(gradle->find("applicationId = \"io.acme.renamed_app\""), std::string::npos);
    EXPECT_NE(gradle->find("versionCode = 42"), std::string::npos);
    EXPECT_NE(gradle->find("versionName = \"2.3.4\""), std::string::npos);

    const auto strings = cli::readAllText(proj / "android" / "app" / "src" / "main" / "res" / "values" / "strings.xml");
    EXPECT_TRUE(strings.has_value() &&
                strings->find("<string name=\"app_name\">Renamed App</string>") != std::string::npos);

    const auto plist = cli::readAllText(proj / "macos" / "Info.plist");
    ASSERT_TRUE(plist.has_value());
    EXPECT_NE(plist->find("<string>Renamed App</string>"), std::string::npos);
    EXPECT_NE(plist->find("<string>io.acme.renamed_app</string>"), std::string::npos);
    EXPECT_NE(plist->find("<string>2.3.4</string>"), std::string::npos);
    EXPECT_NE(plist->find("<string>42</string>"), std::string::npos);

    const auto rc = cli::readAllText(proj / "windows" / "app.rc");
    ASSERT_TRUE(rc.has_value());
    EXPECT_NE(rc->find("FILEVERSION 2,3,4,42"), std::string::npos);
    EXPECT_NE(rc->find("\"ProductName\", \"Renamed App\\0\""), std::string::npos);
  }

  TEST(RefletCliProjectAndScaffold, PlatformConfigSyncAllPlatforms) {
    TempDir tmp("plat_cfg");
    cli::CliContext ctx;

    cli::CreateOptions opts;
    opts.name = "CfgApp";
    opts.parent_dir = cli::pathToUtf8(tmp.path);
    opts.tmpl = "app";
    opts.platforms = "all";
    opts.org = "io.acme";
    EXPECT_EQ(cli::runCreateCommand(ctx, opts), 0);

    const fs::path proj = tmp.path / "CfgApp";
    const fs::path toml_path = proj / "reflet.toml";
    const auto base_toml = cli::readAllText(toml_path);
    ASSERT_TRUE(base_toml.has_value());
    std::string ext_toml = *base_toml;
    const std::string anchor = "[android]";
    const std::size_t pos = ext_toml.find(anchor);
    ASSERT_NE(pos, std::string::npos);
    ext_toml.insert(pos + anchor.size(),
                    "\npermissions = [\"android.permission.CAMERA\"]\n"
                    "orientation = \"portrait\"\n"
                    "enable_predictive_back = true");
    ext_toml +=
        "\n[windows]\n"
        "company = \"Acme Corp\"\n"
        "copyright = \"Copyright 2026 Acme\"\n"
        "description = \"Acme Studio\"\n"
        "dpi_awareness = \"PerMonitorV2\"\n"
        "uac_level = \"requireAdministrator\"\n"
        "\n[macos]\n"
        "category = \"public.app-category.graphics-design\"\n"
        "min_version = \"13.0\"\n"
        "copyright = \"Copyright 2026 Acme\"\n"
        "camera_usage = \"Capture preview\"\n"
        "\n[linux]\n"
        "categories = \"Graphics;Design;\"\n"
        "comment = \"Vector Editor\"\n"
        "terminal = false\n"
        "startup_wm_class = \"cfgapp\"\n"
        "\n[web]\n"
        "title = \"CfgApp Web\"\n"
        "theme_color = \"#112233\"\n"
        "background_color = \"#001122\"\n"
        "canvas_id = \"app-canvas\"\n"
        "pwa = true\n"
        "\n[[shortcuts]]\n"
        "id = \"new_doc\"\n"
        "short_label = \"New\"\n"
        "long_label = \"New Document\"\n"
        "route = \"/new\"\n"
        "icon = \"ic_new\"\n"
        "\n[[shortcuts]]\n"
        "id = \"recent\"\n"
        "short_label = \"Recent\"\n"
        "long_label = \"Recent Files\"\n"
        "route = \"/recent\"\n";
    EXPECT_TRUE(cli::writeAllText(toml_path, ext_toml));

    // Add user comment outside managed region to verify non-destructive sync.
    const fs::path web_html_path = proj / "web" / "index.html";
    const auto orig_html = cli::readAllText(web_html_path);
    ASSERT_TRUE(orig_html.has_value());
    EXPECT_TRUE(cli::writeAllText(web_html_path, *orig_html + "<!-- USER_WEB_COMMENT -->\n"));

    std::string err;
    ASSERT_TRUE(cli::syncPlatformIdentitiesFromToml(ctx, toml_path, err)) << err;

    const auto man = cli::readAllText(proj / "android" / "app" / "src" / "main" / "AndroidManifest.xml");
    EXPECT_TRUE(man.has_value() && man->find("android.permission.CAMERA") != std::string::npos);
    EXPECT_TRUE(man.has_value() && man->find("android:supportsPictureInPicture=\"true\"") != std::string::npos);
    EXPECT_TRUE(man.has_value() && man->find("android:resizeableActivity=\"true\"") != std::string::npos);
    EXPECT_TRUE(man.has_value() && man->find("android.app.shortcuts") != std::string::npos);

    const auto sc_xml = cli::readAllText(proj / "android" / "app" / "src" / "main" / "res" / "xml" / "shortcuts.xml");
    const auto sc_str =
        cli::readAllText(proj / "android" / "app" / "src" / "main" / "res" / "values" / "shortcuts_strings.xml");
    EXPECT_TRUE(sc_xml.has_value() && sc_xml->find("android:shortcutId=\"new_doc\"") != std::string::npos &&
                sc_xml->find("android:shortcutShortLabel=\"@string/shortcut_new_doc_short\"") != std::string::npos &&
                sc_xml->find("android:shortcutLongLabel=\"@string/shortcut_new_doc_long\"") != std::string::npos &&
                sc_xml->find("android:value=\"/new\"") != std::string::npos &&
                sc_xml->find("android:icon=\"@drawable/ic_new\"") != std::string::npos &&
                sc_xml->find("android:shortcutId=\"recent\"") != std::string::npos);
    EXPECT_TRUE(sc_str.has_value() &&
                sc_str->find("<string name=\"shortcut_new_doc_short\">New</string>") != std::string::npos);

    const auto proj_settings = cli::readAllText(proj / "android" / "settings.gradle.kts");
    const auto proj_gradle = cli::readAllText(proj / "android" / "app" / "build.gradle.kts");
    EXPECT_TRUE(proj_settings.has_value() && proj_settings->find("includeBuild(") != std::string::npos);
    EXPECT_TRUE(proj_gradle.has_value() && proj_gradle->find("dev.reflet:reflet-android:") != std::string::npos &&
                proj_gradle->find("isMinifyEnabled = true") != std::string::npos);
    EXPECT_FALSE(fs::exists(proj / "android" / "app" / "src" / "main" / "java" / "dev" / "reflet" / "runtime" /
                            "RefletActivity.kt"));

    const auto rc = cli::readAllText(proj / "windows" / "app.rc");
    EXPECT_TRUE(rc.has_value() && rc->find("Acme Corp") != std::string::npos &&
                rc->find("Acme Studio") != std::string::npos);
    const auto wman = cli::readAllText(proj / "windows" / "app.manifest");
    EXPECT_TRUE(wman.has_value() && wman->find("requireAdministrator") != std::string::npos);

    const auto plist = cli::readAllText(proj / "macos" / "Info.plist");
    EXPECT_TRUE(plist.has_value() && plist->find("public.app-category.graphics-design") != std::string::npos &&
                plist->find("NSCameraUsageDescription") != std::string::npos &&
                plist->find("13.0") != std::string::npos &&
                plist->find("UIApplicationShortcutItems") != std::string::npos &&
                plist->find("io.acme.cfgapp.shortcut.new_doc") != std::string::npos &&
                plist->find("/new") != std::string::npos);

    const auto desk = cli::readAllText(proj / "linux" / "cfgapp.desktop");
    EXPECT_TRUE(desk.has_value() && desk->find("Comment=Vector Editor") != std::string::npos &&
                desk->find("StartupWMClass=cfgapp") != std::string::npos &&
                desk->find("Actions=new_doc;recent;") != std::string::npos &&
                desk->find("[Desktop Action new_doc]") != std::string::npos &&
                desk->find("--route=/new") != std::string::npos);

    const auto html = cli::readAllText(web_html_path);
    EXPECT_TRUE(html.has_value() && html->find("CfgApp Web") != std::string::npos &&
                html->find("#112233") != std::string::npos && html->find("USER_WEB_COMMENT") != std::string::npos);
  }

}  // namespace

#include "cli/commands/build/build_command.h"

#include "cli/commands/assets/assets_command.h"
#include "cli/commands/env/setup_command.h"
#include "cli/commands/project/config_command.h"
#include "cli/commands/project/platform_scaffold.h"
#include "cli/github/registry/kit_manifest.h"
#include "cli/github/release/toolchain_versions.h"
#include "cli/platform/http_server.h"
#include "cli/platform/paths.h"
#include "cli/platform/process.h"
#include "compiler/util/hex.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fpak/hash.hpp>
#include <nlohmann/json.hpp>
#include <system_error>
#include <vector>

namespace reflet::cli {

  bool ensureIconsUpToDate(const CliContext& ctx,
                           const std::filesystem::path& toml_path,
                           bool& regenerated_out,
                           std::string& err_out) {
    namespace fs = std::filesystem;
    regenerated_out = false;
    std::error_code ec;
    if (!fs::is_regular_file(toml_path, ec) || ec) {
      return true;
    }
    toml::table doc;
    if (!loadTomlFile(toml_path, doc, err_out)) {
      return false;
    }
    const std::string src_rel =
        doc.at_path("icons.source").value_or(doc.at_path("assets.icon.source").value_or(std::string("")));
    const std::string fg_rel = doc.at_path("icons.foreground").value_or(std::string(""));
    if (src_rel.empty() && fg_rel.empty()) {
      return true;
    }
    const fs::path proj_dir = toml_path.parent_path().empty() ? fs::path(".") : toml_path.parent_path();
    std::vector<uint8_t> hash_input;
    auto appendFileBytes = [&](const std::string& rel, const char* label, bool required) -> bool {
      if (rel.empty()) {
        return true;
      }
      const fs::path p = fs::path(rel).is_absolute() ? fs::path(rel) : (proj_dir / rel);
      const auto bytes = readAllBytes(p);
      if (!bytes) {
        if (required) {
          err_out = std::string("Configured ") + label + " not found: " + pathToUtf8(p);
          return false;
        }
        return true;
      }
      hash_input.insert(hash_input.end(), bytes->begin(), bytes->end());
      return true;
    };
    if (!appendFileBytes(src_rel, "[icons].source", true) || !appendFileBytes(fg_rel, "[icons].foreground", true)) {
      return false;
    }
    const std::string mono_rel =
        doc.at_path("icons.monochrome").value_or(doc.at_path("assets.icon.monochrome").value_or(std::string("")));
    const std::string bg = doc.at_path("icons.background")
                               .value_or(doc.at_path("assets.icon.background").value_or(std::string("#DCE1E9")));
    const std::string theme_color = doc.at_path("icons.theme_color").value_or(std::string(""));
    const bool adaptive = doc.at_path("icons.adaptive").value_or(true);

    if (!appendFileBytes(mono_rel, "[icons].monochrome", false)) {
      return false;
    }
    if (!bg.empty() && bg.front() != '#') {
      if (!appendFileBytes(bg, "[icons].background", false)) {
        return false;
      }
    }
    hash_input.insert(hash_input.end(), bg.begin(), bg.end());
    hash_input.insert(hash_input.end(), theme_color.begin(), theme_color.end());
    hash_input.push_back(adaptive ? 1u : 0u);
    const auto digest = fpak::Sha256::hash(hash_input);
    const std::string digest_hex = reflet::compiler::toHex(digest);

    const fs::path cache_file = proj_dir / ".reflet" / "icon-cache.json";
    if (const auto cached = readAllText(cache_file)) {
      const auto j = nlohmann::json::parse(*cached, nullptr, false);
      if (j.is_object() && j.value("digest", "") == digest_hex) {
        return true;
      }
    }

    AssetsIconsOptions iopts;
    iopts.project_dir = pathToUtf8(proj_dir);
    iopts.config_file = pathToUtf8(toml_path);
    if (!src_rel.empty()) {
      const fs::path src_path = fs::path(src_rel).is_absolute() ? fs::path(src_rel) : (proj_dir / src_rel);
      iopts.source = pathToUtf8(src_path);
    }
    if (!fg_rel.empty()) {
      const fs::path fg_path = fs::path(fg_rel).is_absolute() ? fs::path(fg_rel) : (proj_dir / fg_rel);
      iopts.foreground = pathToUtf8(fg_path);
    }
    iopts.monochrome = mono_rel;
    iopts.background = bg;
    iopts.theme_color = theme_color;
    iopts.adaptive = adaptive;
    iopts.adaptive_explicit = true;
    if (runAssetsIconsCommand(ctx, iopts) != 0) {
      err_out = "Auto icon generation failed.";
      return false;
    }
    fs::create_directories(cache_file.parent_path(), ec);
    const nlohmann::json out_j = {{"digest", digest_hex}, {"source", src_rel}, {"background", bg}};
    (void)writeAllText(cache_file, out_j.dump(2) + "\n");
    regenerated_out = true;
    return true;
  }

  int runBuildCommand(const CliContext& ctx, const BuildOptions& opts) {
    namespace fs = std::filesystem;
    const fs::path toml_path(opts.config_file);
    std::vector<std::string> scan_dirs;
    std::string ranges = "U+0020-007E";
    std::string extra_icons_csv;

    std::error_code ec;
    if (fs::is_regular_file(toml_path, ec) && !ec) {
      std::string icon_err;
      bool icons_regen = false;
      if (!ensureIconsUpToDate(ctx, toml_path, icons_regen, icon_err)) {
        std::fprintf(stderr, "ERROR: %s\n", icon_err.c_str());
        return 1;
      }
      std::string kit_asset_err;
      if (!syncKitAssetsFromToml(ctx, toml_path, kit_asset_err)) {
        std::fprintf(stderr, "ERROR: %s\n", kit_asset_err.c_str());
        return 1;
      }
      const fs::path out_cfg = toml_path.parent_path() / "reflet.config.cmake";
      std::string err;
      if (!syncConfigFile(toml_path, out_cfg, err)) {
        std::fprintf(stderr, "ERROR: %s\n", err.c_str());
        return 1;
      }
      const fs::path out_kits = toml_path.parent_path() / "reflet.kits.cmake";
      if (!syncKitsCmakeFile(ctx, toml_path, out_kits, err)) {
        std::fprintf(stderr, "ERROR: %s\n", err.c_str());
        return 1;
      }
      std::printf("Synced %s and %s from %s\n", pathToUtf8(out_cfg).c_str(), pathToUtf8(out_kits).c_str(),
                  pathToUtf8(toml_path).c_str());

      toml::table doc;
      if (loadTomlFile(toml_path, doc, err)) {
        if (const auto* arr = doc.at_path("assets.strip.scan_dirs").as_array()) {
          for (const auto& elem : *arr) {
            if (auto s = elem.value<std::string>()) {
              scan_dirs.push_back(*s);
            }
          }
        }
        if (auto r = doc.at_path("assets.strip.unicode_ranges").value<std::string>()) {
          ranges = *r;
        }
        if (const auto* ex = doc.at_path("assets.strip.extra_icons").as_array()) {
          for (const auto& elem : *ex) {
            if (auto s = elem.value<std::string>()) {
              if (!extra_icons_csv.empty()) {
                extra_icons_csv.push_back(',');
              }
              extra_icons_csv += *s;
            }
          }
        }
      }
    }

    if (opts.strip) {
      AssetsStripOptions sopts;
      sopts.src_dirs = scan_dirs;
      if (sopts.src_dirs.empty()) {
        std::error_code dec;
        if (fs::is_directory("app", dec) && !dec) {
          sopts.src_dirs.emplace_back("app");
        } else {
          dec.clear();
          sopts.src_dirs.emplace_back((fs::is_directory("src", dec) && !dec) ? "src" : ".");
        }
      }
      sopts.out_dir = "assets/stripped";
      sopts.ranges = ranges;
      sopts.extra_icons = extra_icons_csv;
      sopts.emit_header = "assets/stripped/reflet_used_icons.h";
      if (sopts.icons_font.empty()) {
        const fs::path cached_rounded =
            cacheDir() / "reflet" / "kits" / "material" / "assets" / "MaterialSymbolsRounded[FILL,GRAD,opsz,wght].ttf";
        if (fs::is_regular_file(cached_rounded, ec) && !ec) {
          sopts.icons_font = pathToUtf8(cached_rounded);
        }
      }
      const int rc = runAssetsStripCommand(ctx, sopts);
      if (rc != 0) {
        return rc;
      }
    }

    if (opts.pack && fs::is_directory("assets", ec) && !ec) {
      reflet::compiler::PackOptions popts;
      popts.out_path = "build/assets.fpak";
      popts.preserve_dirs = true;
      const int rc = runAssetsPackCommand("assets", "asset", std::move(popts));
      if (rc != 0) {
        return rc;
      }
    }

    const std::string plat = toLowerAscii(opts.platform);
    ProcessOptions popts;
    popts.inherit_stdio = true;

    if (plat == "android") {
      const fs::path android_dir("android");
      if (!fs::is_directory(android_dir, ec) || ec) {
        std::fprintf(stderr, "ERROR: android/ directory not found. Run `reflet platform add android` first.\n");
        return 1;
      }

      const fs::path local_props = android_dir / "local.properties";
      if (!fs::is_regular_file(local_props, ec) || ec) {
        std::string sdk = std::string(trimView(getEnvVar("ANDROID_HOME")));
        if (sdk.empty()) {
          sdk = std::string(trimView(getEnvVar("ANDROID_SDK_ROOT")));
        }
        if (sdk.empty()) {
          const fs::path h = homeDir();
          for (const fs::path& cand :
               {h / "Android" / "Sdk", h / "Library" / "Android" / "sdk", cacheDir() / "Android" / "Sdk"}) {
            ec.clear();
            if (!h.empty() && fs::is_directory(cand, ec) && !ec) {
              sdk = pathToUtf8(cand);
              break;
            }
          }
        }
        if (!sdk.empty()) {
          std::replace(sdk.begin(), sdk.end(), '\\', '/');
          (void)writeAllText(local_props, "sdk.dir=" + sdk + "\n");
        }
      }

      const fs::path gradlew = android_dir / (hostOsName() == "windows" ? "gradlew.bat" : "gradlew");
      popts.cwd = pathToUtf8(android_dir);
      const bool is_debug = (toLowerAscii(opts.preset) == "debug");
      const std::string task =
          opts.bundle ? (is_debug ? "bundleDebug" : "bundleRelease") : (is_debug ? "assembleDebug" : "assembleRelease");
      std::vector<std::string> cmd;

      ec.clear();
      if (fs::is_regular_file(gradlew, ec) && !ec) {
        cmd = {pathToUtf8(fs::absolute(gradlew)), task};
      } else {
        auto gradle = ctx.findTool("gradle");
        if (!gradle) {
          std::printf("Gradle not found; installing via `reflet setup --tool gradle` ...\n");
          if (runSetupCommand(ctx, "gradle", false) == 0) {
            gradle = ctx.findTool("gradle");
          }
        }
        if (!gradle) {
          std::fprintf(stderr, "ERROR: Neither android/gradlew nor gradle found.\n");
          return 1;
        }
        std::string wrap_ver = readGradleWrapperVersion(android_dir);
        if (wrap_ver.empty()) {
          std::string unused_url;
          (void)resolveLatestGradleVersion(ctx, wrap_ver, unused_url, false);
        }
        std::vector<std::string> wrap_cmd = {pathToUtf8(*gradle), "wrapper"};
        if (!wrap_ver.empty()) {
          wrap_cmd.push_back("--gradle-version");
          wrap_cmd.push_back(wrap_ver);
        }
        std::printf("+ %s\n", formatCommand(wrap_cmd).c_str());
        const ProcessResult wres = runProcess(wrap_cmd, popts);
        if (wres.launched && wres.exit_code == 0 && fs::is_regular_file(gradlew, ec) && !ec) {
          cmd = {pathToUtf8(fs::absolute(gradlew)), task};
        } else {
          cmd = {pathToUtf8(*gradle), task};
        }
      }
      std::printf("+ %s\n", formatCommand(cmd).c_str());
      const ProcessResult res = runProcess(cmd, popts);
      return res.launched ? res.exit_code : 1;
    }

    const auto cmake = ctx.findTool("cmake");
    if (!cmake) {
      std::fprintf(stderr, "ERROR: cmake not found on PATH.\n");
      return 1;
    }

    if (plat == "web") {
      auto emcmake = ctx.findTool("emcmake");
      if (!emcmake) {
        std::printf("Emscripten SDK not found; installing via `reflet setup --tool emsdk` ...\n");
        if (runSetupCommand(ctx, "emsdk", false) == 0) {
          emcmake = ctx.findTool("emcmake");
        }
      }
      if (!emcmake) {
        std::fprintf(stderr, "ERROR: emcmake (Emscripten SDK) not found.\n");
        return 1;
      }
      const std::string btype = (toLowerAscii(opts.preset) == "debug") ? "Debug" : "Release";
      std::vector<std::string> cfg_cmd = {
          pathToUtf8(*emcmake), pathToUtf8(*cmake), "-B", "build/web", "-G", "Ninja", "-DCMAKE_BUILD_TYPE=" + btype};
      std::printf("+ %s\n", formatCommand(cfg_cmd).c_str());
      const ProcessResult cfg_res = runProcess(cfg_cmd, popts);
      if (!cfg_res.launched || cfg_res.exit_code != 0) {
        return cfg_res.launched ? cfg_res.exit_code : 1;
      }
      std::vector<std::string> bld_cmd = {pathToUtf8(*cmake), "--build", "build/web"};
      std::printf("+ %s\n", formatCommand(bld_cmd).c_str());
      const ProcessResult bld_res = runProcess(bld_cmd, popts);
      return bld_res.launched ? bld_res.exit_code : 1;
    }

    std::vector<std::string> cfg_cmd = {pathToUtf8(*cmake)};
    if (!opts.preset.empty()) {
      cfg_cmd.insert(cfg_cmd.end(), {"--preset", opts.preset});
    } else {
      cfg_cmd.insert(cfg_cmd.end(), {"-B", "build"});
    }
    std::printf("+ %s\n", formatCommand(cfg_cmd).c_str());
    const ProcessResult cfg_res = runProcess(cfg_cmd, popts);
    if (!cfg_res.launched || cfg_res.exit_code != 0) {
      return cfg_res.launched ? cfg_res.exit_code : 1;
    }

    std::vector<std::string> bld_cmd = {pathToUtf8(*cmake), "--build"};
    if (!opts.preset.empty()) {
      bld_cmd.insert(bld_cmd.end(), {"--preset", opts.preset});
    } else {
      bld_cmd.push_back("build");
    }
    std::printf("+ %s\n", formatCommand(bld_cmd).c_str());
    const ProcessResult bld_res = runProcess(bld_cmd, popts);
    return bld_res.launched ? bld_res.exit_code : 1;
  }

  int runRunCommand(const CliContext& ctx, const BuildOptions& opts, const std::vector<std::string>& app_args) {
    namespace fs = std::filesystem;
    const int build_rc = runBuildCommand(ctx, opts);
    if (build_rc != 0) {
      return build_rc;
    }

    std::string proj_name;
    std::string org = "com.example";
    std::string app_id;
    toml::table doc;
    std::string err;
    if (loadTomlFile(opts.config_file, doc, err)) {
      if (auto n = doc.at_path("project.name").value<std::string>()) {
        proj_name = *n;
      }
      if (auto o = doc.at_path("project.org").value<std::string>()) {
        org = *o;
      }
      if (auto a = doc.at_path("project.app_id").value<std::string>()) {
        app_id = *a;
      }
    }
    if (proj_name.empty()) {
      std::error_code ec;
      proj_name = pathToUtf8(fs::current_path(ec).filename());
    }
    if (app_id.empty()) {
      app_id = org + "." + projectSlug(proj_name);
    }

    const std::string plat = toLowerAscii(opts.platform);
    if (plat == "android") {
      const bool is_debug = (toLowerAscii(opts.preset) == "debug");
      const std::string variant = is_debug ? "debug" : "release";
      const fs::path apk_dir = fs::path("android") / "app" / "build" / "outputs" / "apk" / variant;
      fs::path apk_path = apk_dir / ("app-" + variant + ".apk");
      std::error_code ec;
      if (!fs::is_regular_file(apk_path, ec) || ec) {
        ec.clear();
        const fs::path unsigned_apk = apk_dir / ("app-" + variant + "-unsigned.apk");
        if (fs::is_regular_file(unsigned_apk, ec) && !ec) {
          apk_path = unsigned_apk;
        } else {
          std::fprintf(stderr, "ERROR: Built APK not found under %s.\n", pathToUtf8(apk_dir).c_str());
          return 1;
        }
      }

      std::optional<fs::path> adb = ctx.findTool("adb");
      if (!adb) {
        for (const char* env_name : {"ANDROID_HOME", "ANDROID_SDK_ROOT"}) {
          const std::string sdk = std::string(trimView(getEnvVar(env_name)));
          if (!sdk.empty()) {
            const fs::path cand = fs::path(sdk) / "platform-tools" / ("adb" + std::string(exeSuffix()));
            if (fs::is_regular_file(cand, ec) && !ec) {
              adb = cand;
              break;
            }
          }
        }
      }
      if (!adb) {
        std::fprintf(stderr, "ERROR: adb not found on PATH or under ANDROID_HOME/platform-tools.\n");
        return 1;
      }

      ProcessOptions popts;
      popts.inherit_stdio = true;
      std::vector<std::string> base = {pathToUtf8(*adb)};
      if (!opts.device.empty()) {
        base.push_back("-s");
        base.push_back(opts.device);
      }

      std::vector<std::string> install_cmd = base;
      install_cmd.insert(install_cmd.end(), {"install", "-r", pathToUtf8(apk_path)});
      std::printf("+ %s\n", formatCommand(install_cmd).c_str());
      const ProcessResult ires = runProcess(install_cmd, popts);
      if (!ires.launched || ires.exit_code != 0) {
        return ires.launched ? ires.exit_code : 1;
      }

      std::vector<std::string> start_cmd = base;
      start_cmd.insert(start_cmd.end(), {"shell", "am", "start", "-n", app_id + "/.MainActivity"});
      std::printf("+ %s\n", formatCommand(start_cmd).c_str());
      const ProcessResult sres = runProcess(start_cmd, popts);
      return sres.launched ? sres.exit_code : 1;
    }

    if (plat == "web") {
      const fs::path web_dir("build/web");
      std::string entry_html = "index.html";
      std::error_code ec;
      if (fs::is_directory(web_dir, ec) && !ec) {
        for (const auto& entry : fs::directory_iterator(web_dir, ec)) {
          if (entry.is_regular_file(ec) && !ec && entry.path().extension() == ".html") {
            entry_html = pathToUtf8(entry.path().filename());
            break;
          }
        }
      }
      StaticHttpServer server;
      std::string serr;
      if (!server.start(web_dir, "127.0.0.1", opts.port, serr)) {
        std::fprintf(stderr, "ERROR: %s\n", serr.c_str());
        return 1;
      }
      std::printf("Serving %s at http://127.0.0.1:%d/%s (Ctrl+C to stop)\n", pathToUtf8(web_dir).c_str(), server.port(),
                  entry_html.c_str());
      std::fflush(stdout);
      server.serveLoop();
      return 0;
    }

    const fs::path build_dir = opts.preset.empty() ? fs::path("build") : (fs::path("build") / opts.preset);
    const std::string exe_name = proj_name + std::string(exeSuffix());
    fs::path binary;
    std::error_code ec;
    for (const fs::path& cand : {build_dir / "bin" / exe_name, build_dir / exe_name,
                                 build_dir / "bin" / "Release" / exe_name, build_dir / "Release" / exe_name}) {
      if (fs::is_regular_file(cand, ec) && !ec) {
        binary = cand;
        break;
      }
      ec.clear();
    }
    if (binary.empty()) {
      std::fprintf(stderr, "ERROR: Built executable '%s' not found under %s.\n", exe_name.c_str(),
                   pathToUtf8(build_dir).c_str());
      return 1;
    }

    std::vector<std::string> cmd = {pathToUtf8(binary)};
    cmd.insert(cmd.end(), app_args.begin(), app_args.end());
    std::printf("+ %s\n", formatCommand(cmd).c_str());
    ProcessOptions popts;
    popts.inherit_stdio = true;
    const ProcessResult res = runProcess(cmd, popts);
    return res.launched ? res.exit_code : 1;
  }

}  // namespace reflet::cli

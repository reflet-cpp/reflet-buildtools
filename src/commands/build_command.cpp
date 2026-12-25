#include "commands/build_command.h"

#include "commands/assets_command.h"
#include "commands/config_command.h"
#include "commands/setup_command.h"
#include "github/kit_manifest.h"
#include "github/toolchain_versions.h"
#include "platform/paths.h"
#include "platform/process.h"

#include <algorithm>

#include <cstdio>
#include <filesystem>
#include <system_error>
#include <vector>

namespace reflet::cli {

  int runBuildCommand(const CliContext& ctx, const BuildOptions& opts) {
    namespace fs = std::filesystem;
    const fs::path toml_path(opts.config_file);
    std::vector<std::string> scan_dirs;
    std::string ranges = "U+0020-007E";
    std::string extra_icons_csv;

    std::error_code ec;
    if (fs::is_regular_file(toml_path, ec) && !ec) {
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
        sopts.src_dirs.emplace_back((fs::is_directory("src", dec) && !dec) ? "src" : ".");
      }
      sopts.out_dir = "assets/stripped";
      sopts.ranges = ranges;
      sopts.extra_icons = extra_icons_csv;
      sopts.emit_header = "assets/stripped/reflet_used_icons.h";
      const int rc = runAssetsStripCommand(ctx, sopts);
      if (rc != 0) {
        return rc;
      }
    }

    if (opts.pack && fs::is_directory("assets", ec) && !ec) {
      PackOptions popts;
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
      popts.cwd = android_dir;
      const std::string task = (toLowerAscii(opts.preset) == "debug") ? "assembleDebug" : "assembleRelease";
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
    toml::table doc;
    std::string err;
    if (loadTomlFile(opts.config_file, doc, err)) {
      if (auto n = doc.at_path("project.name").value<std::string>()) {
        proj_name = *n;
      }
    }
    if (proj_name.empty()) {
      std::error_code ec;
      proj_name = pathToUtf8(fs::current_path(ec).filename());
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

#include "commands/build_command.h"

#include "commands/assets_command.h"
#include "commands/config_command.h"
#include "platform/paths.h"
#include "platform/process.h"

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
      std::printf("Synced %s from %s\n", pathToUtf8(out_cfg).c_str(), pathToUtf8(toml_path).c_str());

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

    const auto cmake = ctx.findTool("cmake");
    if (!cmake) {
      std::fprintf(stderr, "ERROR: cmake not found on PATH.\n");
      return 1;
    }

    std::vector<std::string> cfg_cmd = {pathToUtf8(*cmake)};
    if (!opts.preset.empty()) {
      cfg_cmd.insert(cfg_cmd.end(), {"--preset", opts.preset});
    } else {
      cfg_cmd.insert(cfg_cmd.end(), {"-B", "build"});
    }
    std::printf("+ %s\n", formatCommand(cfg_cmd).c_str());
    ProcessOptions popts;
    popts.inherit_stdio = true;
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

}  // namespace reflet::cli

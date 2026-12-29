#include "cli/commands/build/dev_command.h"

#include "cli/commands/project/config_command.h"
#include "cli/platform/paths.h"
#include "cli/platform/process.h"

#include <cstdio>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <sstream>
#include <system_error>
#include <toml++/toml.hpp>
#include <vector>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;
    using json = nlohmann::json;

    std::optional<fs::path> locateAdb(const CliContext& ctx) {
      if (auto p = ctx.findTool("adb")) {
        return p;
      }
      std::error_code ec;
      for (const char* env_name : {"ANDROID_HOME", "ANDROID_SDK_ROOT"}) {
        const std::string sdk = std::string(trimView(getEnvVar(env_name)));
        if (!sdk.empty()) {
          const fs::path cand = fs::path(sdk) / "platform-tools" / ("adb" + std::string(exeSuffix()));
          if (fs::is_regular_file(cand, ec) && !ec) {
            return cand;
          }
          ec.clear();
        }
      }
      return std::nullopt;
    }

  }  // namespace

  int runDevicesCommand(const CliContext& ctx, bool json_out) {
    json devices = json::array();
    devices.push_back({
        {"id", "host"},
        {"name", std::string(hostOsName()) + "-" + std::string(hostArchName())},
        {"platform", std::string(hostOsName())},
        {"kind", "desktop"},
        {"state", "ready"},
    });

    if (ctx.findTool("emcmake")) {
      devices.push_back({
          {"id", "web"},
          {"name", "WebAssembly (Emscripten)"},
          {"platform", "web"},
          {"kind", "browser"},
          {"state", "ready"},
      });
    }

    if (const auto adb = locateAdb(ctx)) {
      const ProcessResult res = runProcess({pathToUtf8(*adb), "devices", "-l"});
      if (res.launched && res.exit_code == 0) {
        std::istringstream iss(res.stdout_text);
        std::string line;
        while (std::getline(iss, line)) {
          const std::string_view tv = trimView(line);
          if (tv.empty() || tv.starts_with("List of devices") || tv.starts_with("* daemon")) {
            continue;
          }
          std::istringstream ls{std::string(tv)};
          std::string serial;
          std::string state;
          if (!(ls >> serial >> state)) {
            continue;
          }
          std::string model = serial;
          std::string kv;
          while (ls >> kv) {
            if (kv.starts_with("model:")) {
              model = kv.substr(6u);
            }
          }
          devices.push_back({
              {"id", serial},
              {"name", model},
              {"platform", "android"},
              {"kind", "mobile"},
              {"state", state},
          });
        }
      }
    }

    if (json_out) {
      std::printf("%s\n", devices.dump(2).c_str());
      return 0;
    }

    std::printf("%zu connected target(s):\n", devices.size());
    for (const auto& d : devices) {
      std::printf("  %-18s %-24s %-8s %s\n", d.value("id", "").c_str(), d.value("name", "").c_str(),
                  d.value("platform", "").c_str(), d.value("state", "").c_str());
    }
    return 0;
  }

  int runLogsCommand(const CliContext& ctx, const LogsOptions& opts) {
    const auto adb = locateAdb(ctx);
    if (!adb) {
      std::fprintf(stderr, "ERROR: adb not found on PATH or under ANDROID_HOME/platform-tools.\n");
      return 1;
    }
    std::string tag = opts.tag;
    if (tag.empty()) {
      toml::table doc;
      std::string err;
      if (loadTomlFile(opts.config_file, doc, err)) {
        tag = doc.at_path("android.log_tag").value_or(std::string(""));
        if (tag.empty()) {
          tag = doc.at_path("project.app_id").value_or(std::string(""));
        }
      }
    }

    ProcessOptions popts;
    popts.inherit_stdio = true;
    std::vector<std::string> base = {pathToUtf8(*adb)};
    if (!opts.device.empty()) {
      base.push_back("-s");
      base.push_back(opts.device);
    }

    if (opts.clear) {
      std::vector<std::string> ccmd = base;
      ccmd.insert(ccmd.end(), {"logcat", "-c"});
      (void)runProcess(ccmd, popts);
    }

    std::vector<std::string> cmd = base;
    cmd.push_back("logcat");
    if (!tag.empty()) {
      cmd.push_back("-s");
      cmd.push_back(tag + ":V");
      cmd.push_back("AndroidRuntime:E");
    }
    std::printf("+ %s\n", formatCommand(cmd).c_str());
    const ProcessResult res = runProcess(cmd, popts);
    return res.launched ? res.exit_code : 1;
  }

  int runCleanCommand(bool clean_all) {
    const std::vector<fs::path> targets = {
        "build", "android/app/build", "android/app/.cxx", "assets/stripped", "dist",
    };
    int removed = 0;
    std::error_code ec;
    for (const auto& t : targets) {
      if (fs::exists(t, ec) && !ec) {
        fs::remove_all(t, ec);
        if (!ec) {
          std::printf("  - %s\n", pathToUtf8(t).c_str());
          ++removed;
        }
      }
      ec.clear();
    }
    if (clean_all) {
      const fs::path icon_cache = ".reflet/icon-cache.json";
      if (fs::is_regular_file(icon_cache, ec) && !ec) {
        fs::remove(icon_cache, ec);
        std::printf("  - %s\n", pathToUtf8(icon_cache).c_str());
        ++removed;
      }
    }
    std::printf("Cleaned %d path(s).\n", removed);
    return 0;
  }

  int runTestCommand(const CliContext& ctx, const TestOptions& opts) {
    const auto ctest = ctx.findTool("ctest");
    if (!ctest) {
      std::fprintf(stderr, "ERROR: ctest not found on PATH.\n");
      return 1;
    }
    std::vector<std::string> cmd = {pathToUtf8(*ctest), "--output-on-failure"};
    if (!opts.preset.empty()) {
      cmd.insert(cmd.end(), {"--test-dir", "build/" + opts.preset});
    } else {
      cmd.insert(cmd.end(), {"--test-dir", "build"});
    }
    if (!opts.filter.empty()) {
      cmd.insert(cmd.end(), {"-R", opts.filter});
    }
    std::printf("+ %s\n", formatCommand(cmd).c_str());
    ProcessOptions popts;
    popts.inherit_stdio = true;
    const ProcessResult res = runProcess(cmd, popts);
    return res.launched ? res.exit_code : 1;
  }

}  // namespace reflet::cli

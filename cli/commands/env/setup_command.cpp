#include "cli/commands/env/setup_command.h"

#include "cli/github/auth/auth.h"
#include "cli/github/release/toolchain_versions.h"
#include "cli/platform/paths.h"
#include "cli/platform/process.h"
#include "cli/platform/terminal.h"

#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;

    std::string_view toolInstallHint(const ToolchainToolEntry& spec) noexcept {
#if defined(_WIN32)
      return spec.hint_windows;
#elif defined(__APPLE__)
      return spec.hint_macos;
#else
      return spec.hint_linux;
#endif
    }

    bool downloadToolBinary(const CliContext& ctx, const ToolchainToolEntry& spec, const fs::path& bin_dir) {
      if (spec.download_base.empty()) {
        return false;
      }
      const auto curl = ctx.findTool("curl");
      if (!curl) {
        return false;
      }
      const std::string ext(exeSuffix());
      const std::string asset = spec.id + "-" + std::string(hostOsName()) + "-" + std::string(hostArchName()) + ext;
      std::string base = spec.download_base;
      while (!base.empty() && base.back() == '/') {
        base.pop_back();
      }
      const std::string url = base + "/" + asset;

      std::error_code ec;
      fs::create_directories(bin_dir, ec);
      const fs::path dst = bin_dir / (spec.id + ext);
      fs::path tmp = dst;
      tmp += ".tmp";

      const GitHubAuthInfo auth = resolveGitHubToken();
      std::vector<std::string> cmd = {pathToUtf8(*curl), "-fsSL", "--retry", "2", "-o", pathToUtf8(tmp)};
      if (auth.authenticated()) {
        cmd.push_back("-H");
        cmd.push_back("Authorization: Bearer " + auth.token);
      }
      cmd.push_back(url);
      const ProcessResult res = runProcess(cmd);
      if (!res.launched || res.exit_code != 0) {
        std::error_code rm_ec;
        fs::remove(tmp, rm_ec);
        return false;
      }
      fs::rename(tmp, dst, ec);
      if (ec) {
        std::error_code rm_ec;
        fs::remove(tmp, rm_ec);
        return false;
      }
#if !defined(_WIN32)
      fs::permissions(dst, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
                      fs::perm_options::add, ec);
#endif
      return true;
    }

    std::string detectAndroidSdkDir() {
      std::string sdk = std::string(trimView(getEnvVar("ANDROID_HOME")));
      if (sdk.empty()) {
        sdk = std::string(trimView(getEnvVar("ANDROID_SDK_ROOT")));
      }
      if (!sdk.empty()) {
        return sdk;
      }
      const fs::path h = homeDir();
      std::error_code ec;
      for (const fs::path& cand :
           {h / "Android" / "Sdk", h / "Library" / "Android" / "sdk", cacheDir() / "Android" / "Sdk"}) {
        if (!h.empty() && fs::is_directory(cand, ec) && !ec) {
          return pathToUtf8(cand);
        }
        ec.clear();
      }
      return {};
    }

    bool installGradle(const CliContext& ctx,
                       const fs::path& bin_dir,
                       bool force_update,
                       std::string& installed_path,
                       std::string& installed_version) {
      const auto curl = ctx.findTool("curl");
      if (!curl) {
        std::fprintf(stderr, "ERROR: curl is required to download Gradle.\n");
        return false;
      }

      std::string target_ver;
      std::string target_url;
      if (!resolveLatestGradleVersion(ctx, target_ver, target_url, force_update)) {
        std::fprintf(stderr,
                     "ERROR: Could not determine latest Gradle version (network unreachable and cache empty).\n");
        return false;
      }

      const fs::path tools_dir = cacheDir() / "reflet" / "tools";
      std::error_code ec;
      fs::create_directories(tools_dir, ec);
      fs::create_directories(bin_dir, ec);

      const fs::path extracted = tools_dir / ("gradle-" + target_ver);
      const fs::path gradle_bin = extracted / "bin" / (hostOsName() == "windows" ? "gradle.bat" : "gradle");
      if (!fs::is_regular_file(gradle_bin, ec) || ec) {
        const fs::path zip_tmp = tools_dir / ("gradle-" + target_ver + ".zip.tmp");
        std::printf("Downloading Gradle %s from %s ...\n", target_ver.c_str(), target_url.c_str());
        ProcessOptions dl_opts;
        dl_opts.inherit_stdio = true;
        const ProcessResult dl =
            runProcess({pathToUtf8(*curl), "-fSL", "--retry", "3", "-o", pathToUtf8(zip_tmp), target_url}, dl_opts);
        if (!dl.launched || dl.exit_code != 0) {
          std::error_code rm_ec;
          fs::remove(zip_tmp, rm_ec);
          return false;
        }

        std::printf("Extracting Gradle %s to %s ...\n", target_ver.c_str(), pathToUtf8(tools_dir).c_str());
        ProcessResult ex;
#if defined(_WIN32)
        ex = runProcess({"tar", "-xf", pathToUtf8(zip_tmp), "-C", pathToUtf8(tools_dir)}, dl_opts);
        if (!ex.launched || ex.exit_code != 0) {
          ex = runProcess({"powershell", "-NoProfile", "-Command",
                           "Expand-Archive -Force -Path '" + pathToUtf8(zip_tmp) + "' -DestinationPath '" +
                               pathToUtf8(tools_dir) + "'"},
                          dl_opts);
        }
#else
        if (const auto unzip = ctx.findTool("unzip")) {
          ex = runProcess({pathToUtf8(*unzip), "-q", "-o", pathToUtf8(zip_tmp), "-d", pathToUtf8(tools_dir)}, dl_opts);
        } else {
          std::fprintf(stderr, "ERROR: unzip is required to extract Gradle.\n");
        }
#endif
        std::error_code rm_ec;
        fs::remove(zip_tmp, rm_ec);
        if (!ex.launched || ex.exit_code != 0 || !fs::is_regular_file(gradle_bin, ec) || ec) {
          return false;
        }
      }

#if defined(_WIN32)
      const fs::path shim = bin_dir / "gradle.bat";
      if (!writeAllText(shim, "@echo off\r\n\"" + pathToUtf8(gradle_bin) + "\" %*\r\n")) {
        return false;
      }
#else
      fs::permissions(gradle_bin, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
                      fs::perm_options::add, ec);
      const fs::path shim = bin_dir / "gradle";
      std::error_code rm_ec;
      fs::remove(shim, rm_ec);
      fs::create_symlink(gradle_bin, shim, ec);
      if (ec) {
        ec.clear();
        if (!writeAllText(shim, "#!/bin/sh\nexec \"" + pathToUtf8(gradle_bin) + "\" \"$@\"\n")) {
          return false;
        }
        fs::permissions(shim, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
                        fs::perm_options::add, ec);
      }
#endif
      installed_path = pathToUtf8(shim);
      installed_version = target_ver;
      return true;
    }

    bool installEmsdk(const CliContext& ctx,
                      const ToolchainCatalog& catalog,
                      bool force_update,
                      std::string& installed_path) {
      const auto git = ctx.findTool("git");
      if (!git) {
        std::fprintf(stderr, "ERROR: git is required to install Emscripten SDK (emsdk).\n");
        return false;
      }
      const fs::path tools_dir = cacheDir() / "reflet" / "tools";
      const fs::path emsdk_dir = tools_dir / "emsdk";
      std::error_code ec;
      fs::create_directories(tools_dir, ec);

      ProcessOptions opts;
      opts.inherit_stdio = true;
      if (!fs::is_directory(emsdk_dir / ".git", ec) || ec) {
        if (catalog.emsdk_git_repo.empty()) {
          std::fprintf(stderr, "ERROR: emsdk git_repo is not defined in toolchains.json.\n");
          return false;
        }
        std::printf("Cloning emsdk into %s ...\n", pathToUtf8(emsdk_dir).c_str());
        const ProcessResult cl = runProcess(
            {pathToUtf8(*git), "clone", "--depth", "1", catalog.emsdk_git_repo, pathToUtf8(emsdk_dir)}, opts);
        if (!cl.launched || cl.exit_code != 0) {
          return false;
        }
      } else if (force_update) {
        opts.cwd = pathToUtf8(emsdk_dir);
        (void)runProcess({pathToUtf8(*git), "pull", "--ff-only"}, opts);
      }

      const fs::path emsdk_cmd = emsdk_dir / (hostOsName() == "windows" ? "emsdk.bat" : "emsdk");
      opts.cwd = pathToUtf8(emsdk_dir);
      std::printf("Installing Emscripten (latest) ...\n");
      const ProcessResult inst = runProcess({pathToUtf8(emsdk_cmd), "install", "latest"}, opts);
      if (!inst.launched || inst.exit_code != 0) {
        return false;
      }
      const ProcessResult act = runProcess({pathToUtf8(emsdk_cmd), "activate", "latest"}, opts);
      if (!act.launched || act.exit_code != 0) {
        return false;
      }
      const fs::path emcmake =
          emsdk_dir / "upstream" / "emscripten" / (hostOsName() == "windows" ? "emcmake.bat" : "emcmake");
      if (!fs::is_regular_file(emcmake, ec) || ec) {
        return false;
      }
      installed_path = pathToUtf8(emcmake);
      return true;
    }

    bool installAndroidSdkComponents(const CliContext& ctx, std::string& detail_out) {
      const std::string sdk_str = detectAndroidSdkDir();
      if (sdk_str.empty()) {
        detail_out = "ANDROID_HOME / ANDROID_SDK_ROOT not found (install Android Studio or cmdline-tools)";
        return false;
      }
      const fs::path sdk(sdk_str);
      std::error_code ec;
      const fs::path platforms_dir = sdk / "platforms";
      const fs::path build_tools_dir = sdk / "build-tools";
      const fs::path cmake_dir = sdk / "cmake";
      const fs::path ndk_dir = sdk / "ndk";

      bool has_platform = false;
      if (fs::is_directory(platforms_dir, ec) && !ec) {
        for (const auto& entry : fs::directory_iterator(platforms_dir, ec)) {
          const std::string name = pathToUtf8(entry.path().filename());
          if (name.starts_with("android-")) {
            has_platform = true;
            break;
          }
        }
      }
      ec.clear();
      bool has_build_tools = fs::is_directory(build_tools_dir, ec) && !ec && !fs::is_empty(build_tools_dir, ec);
      ec.clear();
      bool has_cmake = false;
      if (fs::is_directory(cmake_dir, ec) && !ec) {
        for (const auto& entry : fs::directory_iterator(cmake_dir, ec)) {
          const std::string name = pathToUtf8(entry.path().filename());
          if (!name.empty() && compareDottedVersion(name, "3.28") >= 0) {
            has_cmake = true;
            break;
          }
        }
      }
      ec.clear();
      bool has_ndk = fs::is_directory(ndk_dir, ec) && !ec && !fs::is_empty(ndk_dir, ec);

      if (has_platform && has_build_tools && has_cmake && has_ndk) {
        detail_out = "SDK=" + sdk_str + " (platform, build-tools, cmake, ndk ready)";
        return true;
      }

      const AndroidSdkPackages latest = resolveLatestAndroidSdkPackages(ctx, sdk_str);
      std::vector<std::string> missing_pkgs;
      if (!has_platform && !latest.platform_pkg.empty()) {
        missing_pkgs.push_back(latest.platform_pkg);
      }
      if (!has_build_tools && !latest.build_tools_pkg.empty()) {
        missing_pkgs.push_back(latest.build_tools_pkg);
      }
      if (!has_cmake && !latest.cmake_pkg.empty()) {
        missing_pkgs.push_back(latest.cmake_pkg);
      }
      if (!has_ndk && !latest.ndk_pkg.empty()) {
        missing_pkgs.push_back(latest.ndk_pkg);
      }

      if (missing_pkgs.empty()) {
        detail_out = "Missing Android SDK components and could not query sdkmanager --list";
        return false;
      }

      auto sdkmgr = ctx.findTool("sdkmanager");
      if (!sdkmgr) {
        const fs::path local_sm =
            sdk / "cmdline-tools" / "latest" / "bin" / (hostOsName() == "windows" ? "sdkmanager.bat" : "sdkmanager");
        if (fs::is_regular_file(local_sm, ec) && !ec) {
          sdkmgr = local_sm;
        }
      }
      if (!sdkmgr) {
        detail_out = "sdkmanager not found to install missing Android packages";
        return false;
      }

      std::vector<std::string> cmd = {pathToUtf8(*sdkmgr), "--sdk_root=" + sdk_str};
      cmd.insert(cmd.end(), missing_pkgs.begin(), missing_pkgs.end());
      ProcessOptions opts;
      opts.inherit_stdio = true;
      const ProcessResult res = runProcess(cmd, opts);
      if (!res.launched || res.exit_code != 0) {
        detail_out = "sdkmanager failed to install required Android SDK packages";
        return false;
      }
      detail_out = "SDK=" + sdk_str + " (installed latest packages)";
      return true;
    }

  }  // namespace

  int runSetupCommand(const CliContext& ctx, std::string_view tool_filter, bool check_only, bool force_update) {
    bool matched_any = false;
    int missing = 0;
    const bool color = enableAnsiColors();
    const fs::path bin_dir = cacheDir() / "reflet" / "bin";
    std::printf("Reflet tool cache directory: %s\n", pathToUtf8(bin_dir).c_str());

    ToolchainCatalog catalog;
    (void)loadToolchainCatalog(ctx, catalog, force_update);
    for (const auto& spec : catalog.tools) {
      if (tool_filter != "all" && tool_filter != spec.id) {
        continue;
      }
      matched_any = true;
      if (const auto found = ctx.findTool(spec.id)) {
        std::printf("  %s %s: %s\n", statusBadge(CheckStatus::Ok, color), spec.id.c_str(), pathToUtf8(*found).c_str());
        continue;
      }

      if (!check_only && downloadToolBinary(ctx, spec, bin_dir)) {
        const fs::path installed = bin_dir / (spec.id + std::string(exeSuffix()));
        std::printf("  %s %s: downloaded -> %s\n", statusBadge(CheckStatus::Ok, color), spec.id.c_str(),
                    pathToUtf8(installed).c_str());
        continue;
      }

      ++missing;
      std::printf("  %s %s — %s\n", statusBadge(CheckStatus::Error, color), spec.id.c_str(), spec.purpose.c_str());
      if (!check_only) {
        const std::string_view cmd = toolInstallHint(spec);
        if (!cmd.empty()) {
          std::printf("      install (%.*s): %.*s\n", static_cast<int>(hostOsName().size()), hostOsName().data(),
                      static_cast<int>(cmd.size()), cmd.data());
        }
        if (!spec.release_url.empty()) {
          std::printf("      releases: %s\n", spec.release_url.c_str());
        }
      }
    }

    if (tool_filter == "all" || tool_filter == "gradle") {
      matched_any = true;
      const auto found = ctx.findTool("gradle");
      if (found && !force_update) {
        std::printf("  %s gradle: %s\n", statusBadge(CheckStatus::Ok, color), pathToUtf8(*found).c_str());
      } else if (!check_only) {
        std::string installed;
        std::string installed_ver;
        if (installGradle(ctx, bin_dir, force_update, installed, installed_ver)) {
          std::printf("  %s gradle %s: installed -> %s\n", statusBadge(CheckStatus::Ok, color), installed_ver.c_str(),
                      installed.c_str());
        } else {
          ++missing;
          std::printf("  %s gradle — failed to auto-install latest Gradle\n", statusBadge(CheckStatus::Error, color));
        }
      } else {
        ++missing;
        std::printf("  %s gradle — missing (run `reflet setup --tool gradle`)\n",
                    statusBadge(CheckStatus::Error, color));
      }
    }

    if (tool_filter == "all" || tool_filter == "emsdk") {
      matched_any = true;
      const auto found = ctx.findTool("emcmake");
      if (found && !force_update) {
        std::printf("  %s emsdk (emcmake): %s\n", statusBadge(CheckStatus::Ok, color), pathToUtf8(*found).c_str());
      } else if (!check_only) {
        std::string installed;
        if (installEmsdk(ctx, catalog, force_update, installed)) {
          std::printf("  %s emsdk (emcmake): installed -> %s\n", statusBadge(CheckStatus::Ok, color),
                      installed.c_str());
        } else {
          ++missing;
          std::printf("  %s emsdk — failed to auto-install Emscripten SDK\n", statusBadge(CheckStatus::Error, color));
        }
      } else {
        ++missing;
        std::printf("  %s emsdk — missing (run `reflet setup --tool emsdk`)\n", statusBadge(CheckStatus::Error, color));
      }
    }

    if (tool_filter == "all" || tool_filter == "android") {
      matched_any = true;
      std::string detail;
      if (check_only) {
        const std::string sdk = detectAndroidSdkDir();
        if (!sdk.empty()) {
          std::printf("  %s android: %s\n", statusBadge(CheckStatus::Ok, color), sdk.c_str());
        } else {
          ++missing;
          std::printf("  %s android — ANDROID_HOME / ANDROID_SDK_ROOT not found\n",
                      statusBadge(CheckStatus::Error, color));
        }
      } else if (installAndroidSdkComponents(ctx, detail)) {
        std::printf("  %s android: %s\n", statusBadge(CheckStatus::Ok, color), detail.c_str());
      } else {
        ++missing;
        std::printf("  %s android — %s\n", statusBadge(CheckStatus::Error, color), detail.c_str());
      }
    }

    if (!matched_any) {
      std::fprintf(
          stderr,
          "ERROR: Unknown tool '%.*s' (expected hb-subset, shaderc, msdf-atlas-gen, gradle, emsdk, android, or "
          "all).\n",
          static_cast<int>(tool_filter.size()), tool_filter.data());
      return 1;
    }

    if (missing == 0) {
      std::printf("All requested companion tools are ready.\n");
      return 0;
    }
    if (check_only) {
      std::printf("%d companion tool(s) missing. Run `reflet setup --tool %.*s` to download or view install hints.\n",
                  missing, static_cast<int>(tool_filter.size()), tool_filter.data());
      return 1;
    }
    std::printf("\nAfter installing, re-run `reflet setup --check` or `reflet doctor` to verify.\n");
    return 1;
  }

}  // namespace reflet::cli

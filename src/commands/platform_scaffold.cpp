#include "commands/platform_scaffold.h"

#include "github/toolchain_versions.h"
#include "platform/paths.h"
#include "templates/template_engine.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <system_error>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;
    using json = nlohmann::json;

    std::string sanitizePkgSegment(std::string_view s) {
      std::string out;
      out.reserve(s.size());
      for (const unsigned char c : s) {
        if (std::isalnum(c)) {
          out.push_back(static_cast<char>(std::tolower(c)));
        } else {
          out.push_back('_');
        }
      }
      if (out.empty() || !std::isalpha(static_cast<unsigned char>(out.front()))) {
        out = "app_" + out;
      }
      return out;
    }

    std::string orgToPath(std::string_view pkg) {
      std::string out(pkg);
      std::replace(out.begin(), out.end(), '.', '/');
      return out;
    }

    std::string orgToJniPrefix(std::string_view pkg) {
      std::string out;
      out.reserve(pkg.size() + 4u);
      for (const char c : pkg) {
        if (c == '.') {
          out.push_back('_');
        } else if (c == '_') {
          out += "_1";
        } else {
          out.push_back(c);
        }
      }
      return out;
    }

    bool isNumericDotted(std::string_view s) noexcept {
      if (s.empty() || s.front() == '.' || s.back() == '.') {
        return false;
      }
      bool has_digit = false;
      for (char ch : s) {
        if (ch >= '0' && ch <= '9') {
          has_digit = true;
        } else if (ch != '.') {
          return false;
        }
      }
      return has_digit;
    }

    int detectAndroidCompileSdk(const std::string& sdk_dir) {
      if (sdk_dir.empty()) {
        return 35;
      }
      std::error_code ec;
      const fs::path plats = fs::path(sdk_dir) / "platforms";
      if (!fs::is_directory(plats, ec) || ec) {
        return 35;
      }
      int best = 0;
      for (const auto& entry : fs::directory_iterator(plats, ec)) {
        if (!entry.is_directory(ec) || ec) {
          ec.clear();
          continue;
        }
        const std::string fname = pathToUtf8(entry.path().filename());
        if (fname.starts_with("android-")) {
          const std::string api_str = fname.substr(8);
          if (!api_str.empty() &&
              std::all_of(api_str.begin(), api_str.end(), [](unsigned char c) { return std::isdigit(c); })) {
            const int api = std::atoi(api_str.c_str());
            if (api > best) {
              best = api;
            }
          }
        }
      }
      return (best >= 34) ? best : 35;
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

    std::string detectAndroidCmakeVersion(const std::string& sdk_dir) {
      if (sdk_dir.empty()) {
        return {};
      }
      std::error_code ec;
      const fs::path cmake_dir = fs::path(sdk_dir) / "cmake";
      if (!fs::is_directory(cmake_dir, ec) || ec) {
        return {};
      }
      std::string best_modern;
      std::string best_any;
      for (const auto& entry : fs::directory_iterator(cmake_dir, ec)) {
        if (!entry.is_directory(ec) || ec) {
          ec.clear();
          continue;
        }
        const std::string ver = pathToUtf8(entry.path().filename());
        if (!isNumericDotted(ver)) {
          continue;
        }
        if (best_any.empty() || compareDottedVersion(ver, best_any) > 0) {
          best_any = ver;
        }
        if (compareDottedVersion(ver, "3.28") >= 0 &&
            (best_modern.empty() || compareDottedVersion(ver, best_modern) > 0)) {
          best_modern = ver;
        }
      }
      return best_modern.empty() ? best_any : best_modern;
    }

    std::string detectAndroidNdkVersion(const std::string& sdk_dir) {
      if (sdk_dir.empty()) {
        return {};
      }
      std::error_code ec;
      const fs::path ndk_dir = fs::path(sdk_dir) / "ndk";
      if (!fs::is_directory(ndk_dir, ec) || ec) {
        return {};
      }
      std::string best;
      for (const auto& entry : fs::directory_iterator(ndk_dir, ec)) {
        if (!entry.is_directory(ec) || ec) {
          ec.clear();
          continue;
        }
        const std::string ver = pathToUtf8(entry.path().filename());
        if (!isNumericDotted(ver)) {
          continue;
        }
        const fs::path tc = entry.path() / "build" / "cmake" / "android.toolchain.cmake";
        if (!fs::is_regular_file(tc, ec) || ec) {
          ec.clear();
          continue;
        }
        if (best.empty() || compareDottedVersion(ver, best) > 0) {
          best = ver;
        }
      }
      return best;
    }

    bool renderAndWrite(const fs::path& project_dir,
                        std::string_view tpl_rel,
                        std::string_view out_rel,
                        const json& ctx,
                        ScaffoldPolicy policy,
                        ScaffoldLock& lock,
                        const ScaffoldWriteOptions& write_opts,
                        ScaffoldReport& report,
                        std::string& err_out) {
      std::string rendered;
      if (!renderTemplate(tpl_rel, ctx, rendered, err_out)) {
        return false;
      }
      ScaffoldAction action = ScaffoldAction::Unchanged;
      if (!writeScaffoldFile(project_dir, out_rel, rendered, policy, lock, write_opts, action, err_out)) {
        return false;
      }
      report.record(out_rel, action);
      return true;
    }

    bool scaffoldAndroid(const fs::path& project_dir,
                         const PlatformScaffoldOptions& opts,
                         ScaffoldLock& lock,
                         const ScaffoldWriteOptions& write_opts,
                         ScaffoldReport& report,
                         std::string& err_out) {
      if (opts.gradle_version.empty() || opts.agp_version.empty()) {
        err_out = "Missing resolved Gradle/AGP versions (check reflet-registry/toolchains.json or network access).";
        return false;
      }
      const bool agp_builtin_kotlin = semverMajor(opts.agp_version) >= 9;
      if (!agp_builtin_kotlin && opts.kotlin_version.empty()) {
        err_out = "Missing resolved Kotlin version required for AGP < 9.";
        return false;
      }
      std::string dist_url = opts.gradle_download_url;
      if (dist_url.empty()) {
        err_out =
            "Missing Gradle distribution URL (check reflet-registry/toolchains.json or run `reflet platform update`).";
        return false;
      }
      if (const std::size_t pos = dist_url.find("://"); pos != std::string::npos) {
        dist_url.replace(pos, 3, "\\://");
      }

      const std::string slug = sanitizePkgSegment(opts.name);
      const std::string pkg = opts.org + "." + slug;
      const std::string pkg_path = orgToPath(pkg);
      const std::string jni_pkg = orgToJniPrefix(pkg);
      const std::string lib_name = projectSlug(opts.name);
      const std::string sdk_dir = detectAndroidSdkDir();
      const int compile_sdk = detectAndroidCompileSdk(sdk_dir);
      const std::string cmake_ver = detectAndroidCmakeVersion(sdk_dir);
      const std::string ndk_ver = detectAndroidNdkVersion(sdk_dir);

      json ctx = {
          {"project_name", opts.name},
          {"slug", slug},
          {"org", opts.org},
          {"pkg", pkg},
          {"pkg_path", pkg_path},
          {"jni_pkg", jni_pkg},
          {"lib_name", lib_name},
          {"ota", opts.ota},
          {"compile_sdk", compile_sdk},
          {"target_sdk", compile_sdk},
          {"ndk_version", ndk_ver},
          {"cmake_version", cmake_ver},
          {"gradle_version", opts.gradle_version},
          {"gradle_dist_url_escaped", dist_url},
          {"agp_version", opts.agp_version},
          {"kotlin_version", opts.kotlin_version},
          {"agp_builtin_kotlin", agp_builtin_kotlin},
      };

      struct FileSpec {
        const char* tpl;
        std::string out;
        ScaffoldPolicy policy;
      };
      const std::vector<FileSpec> specs = {
          {"platforms/android/settings.gradle.kts.inja", "android/settings.gradle.kts", ScaffoldPolicy::UserOwned},
          {"platforms/android/build.gradle.kts.inja", "android/build.gradle.kts", ScaffoldPolicy::ManagedRegions},
          {"platforms/android/gradle.properties.inja", "android/gradle.properties", ScaffoldPolicy::UserOwned},
          {"platforms/android/app/build.gradle.kts.inja", "android/app/build.gradle.kts",
           ScaffoldPolicy::ManagedRegions},
          {"platforms/android/app/proguard-rules.pro.inja", "android/app/proguard-rules.pro",
           ScaffoldPolicy::UserOwned},
          {"platforms/android/gradle/wrapper/gradle-wrapper.properties.inja",
           "android/gradle/wrapper/gradle-wrapper.properties", ScaffoldPolicy::ManagedRegions},
          {"platforms/android/app/src/main/AndroidManifest.xml.inja", "android/app/src/main/AndroidManifest.xml",
           ScaffoldPolicy::UserOwned},
          {"platforms/android/app/src/main/res/values/strings.xml.inja", "android/app/src/main/res/values/strings.xml",
           ScaffoldPolicy::UserOwned},
          {"platforms/android/app/src/main/res/values/styles.xml.inja", "android/app/src/main/res/values/styles.xml",
           ScaffoldPolicy::UserOwned},
          {"platforms/android/app/src/main/java/MainActivity.kt.inja",
           "android/app/src/main/java/" + pkg_path + "/MainActivity.kt", ScaffoldPolicy::UserOwned},
          {"platforms/android/src/android_bridge.cpp.inja", "src/android_bridge.cpp", ScaffoldPolicy::UserOwned},
      };

      for (const auto& s : specs) {
        if (!renderAndWrite(project_dir, s.tpl, s.out, ctx, s.policy, lock, write_opts, report, err_out)) {
          return false;
        }
      }

      if (!sdk_dir.empty()) {
        std::string escaped = sdk_dir;
        std::replace(escaped.begin(), escaped.end(), '\\', '/');
        ScaffoldAction act = ScaffoldAction::Unchanged;
        if (!writeScaffoldFile(project_dir, "android/local.properties", "sdk.dir=" + escaped + "\n",
                               ScaffoldPolicy::Generated, lock, write_opts, act, err_out)) {
          return false;
        }
        report.record("android/local.properties", act);
      }
      return true;
    }

  }  // namespace

  std::string defaultHostPlatform() {
    const std::string_view os = hostOsName();
    if (os == "windows" || os == "macos" || os == "linux") {
      return std::string(os);
    }
    return "linux";
  }

  std::string projectSlug(std::string_view name) {
    std::string out;
    out.reserve(name.size());
    for (const unsigned char c : name) {
      if (std::isalnum(c)) {
        out.push_back(static_cast<char>(std::tolower(c)));
      } else {
        out.push_back('_');
      }
    }
    return out.empty() ? "app" : out;
  }

  bool parsePlatformList(std::string_view spec, std::vector<std::string>& out, std::string& err_out) {
    out.clear();
    auto pushUnique = [&](const std::string& p) {
      if (std::find(out.begin(), out.end(), p) == out.end()) {
        out.push_back(p);
      }
    };

    std::size_t pos = 0;
    while (pos <= spec.size()) {
      const std::size_t sep = spec.find_first_of(",;", pos);
      const std::size_t len = (sep == std::string_view::npos) ? (spec.size() - pos) : (sep - pos);
      const std::string tok = toLowerAscii(trimView(spec.substr(pos, len)));
      if (!tok.empty()) {
        if (tok == "all") {
          for (const char* p : {"linux", "windows", "macos", "android", "web"}) {
            pushUnique(p);
          }
        } else if (tok == "desktop") {
          for (const char* p : {"linux", "windows", "macos"}) {
            pushUnique(p);
          }
        } else if (tok == "mobile") {
          pushUnique("android");
        } else if (tok == "linux" || tok == "windows" || tok == "macos" || tok == "android" || tok == "web") {
          pushUnique(tok);
        } else {
          err_out =
              "Unknown platform '" + tok + "' (expected: linux, windows, macos, android, web, desktop, mobile, all).";
          return false;
        }
      }
      if (sep == std::string_view::npos) {
        break;
      }
      pos = sep + 1u;
    }

    if (out.empty()) {
      pushUnique(defaultHostPlatform());
    }
    return true;
  }

  std::string_view platformFolderName(std::string_view platform) noexcept {
    if (platform == "android" || platform == "macos" || platform == "windows" || platform == "linux" ||
        platform == "web") {
      return platform;
    }
    return {};
  }

  bool scaffoldPlatform(const fs::path& project_dir,
                        std::string_view platform,
                        const PlatformScaffoldOptions& opts,
                        ScaffoldLock& lock,
                        const ScaffoldWriteOptions& write_opts,
                        ScaffoldReport& report,
                        std::string& err_out) {
    const std::string slug = projectSlug(opts.name);
    const json ctx = {{"project_name", opts.name}, {"slug", slug}, {"org", opts.org}};

    if (platform == "android") {
      return scaffoldAndroid(project_dir, opts, lock, write_opts, report, err_out);
    }
    if (platform == "macos") {
      return renderAndWrite(project_dir, "platforms/macos/Info.plist.inja", "macos/Info.plist", ctx,
                            ScaffoldPolicy::UserOwned, lock, write_opts, report, err_out);
    }
    if (platform == "windows") {
      return renderAndWrite(project_dir, "platforms/windows/app.manifest.inja", "windows/app.manifest", ctx,
                            ScaffoldPolicy::UserOwned, lock, write_opts, report, err_out) &&
             renderAndWrite(project_dir, "platforms/windows/app.rc.inja", "windows/app.rc", ctx,
                            ScaffoldPolicy::UserOwned, lock, write_opts, report, err_out);
    }
    if (platform == "linux") {
      return renderAndWrite(project_dir, "platforms/linux/app.desktop.inja", "linux/" + slug + ".desktop", ctx,
                            ScaffoldPolicy::UserOwned, lock, write_opts, report, err_out);
    }
    if (platform == "web") {
      return renderAndWrite(project_dir, "platforms/web/index.html.inja", "web/index.html", ctx,
                            ScaffoldPolicy::UserOwned, lock, write_opts, report, err_out);
    }
    err_out = "Unsupported platform: " + std::string(platform);
    return false;
  }

  bool removePlatformFiles(const fs::path& project_dir, std::string_view platform, std::string& err_out) {
    const std::string_view folder = platformFolderName(platform);
    if (folder.empty()) {
      err_out = "Unsupported platform: " + std::string(platform);
      return false;
    }
    std::error_code ec;
    fs::remove_all(project_dir / folder, ec);
    if (ec) {
      err_out = "Failed removing " + std::string(folder) + ": " + ec.message();
      return false;
    }
    if (platform == "android") {
      fs::remove(project_dir / "src" / "android_bridge.cpp", ec);
    }
    return true;
  }

}  // namespace reflet::cli

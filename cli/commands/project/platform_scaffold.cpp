#include "cli/commands/project/platform_scaffold.h"

#include "cli/base/cli_context.h"
#include "cli/github/release/toolchain_versions.h"
#include "cli/platform/paths.h"
#include "cli/templates/template_engine.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <system_error>
#include <toml++/toml.hpp>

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

    std::string resolveEffectiveAppId(const PlatformScaffoldOptions& opts) {
      if (!opts.app_id.empty()) {
        return opts.app_id;
      }
      return opts.org + "." + sanitizePkgSegment(opts.name);
    }

    std::string formatVersionComma(std::string_view version, int version_code) {
      int parts[4] = {0, 0, 0, std::max(0, version_code)};
      int idx = 0;
      int cur = 0;
      bool in_num = false;
      for (const char ch : version) {
        if (ch >= '0' && ch <= '9') {
          cur = cur * 10 + (ch - '0');
          in_num = true;
        } else if (ch == '.' && idx < 3) {
          parts[idx++] = cur;
          cur = 0;
          in_num = false;
        } else {
          break;
        }
      }
      if (in_num && idx < 3) {
        parts[idx] = cur;
      }
      return std::to_string(parts[0]) + "," + std::to_string(parts[1]) + "," + std::to_string(parts[2]) + "," +
             std::to_string(parts[3]);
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

    std::string xmlEscape(std::string_view input) {
      std::string out;
      out.reserve(input.size());
      for (const char ch : input) {
        switch (ch) {
          case '&':
            out += "&amp;";
            break;
          case '<':
            out += "&lt;";
            break;
          case '>':
            out += "&gt;";
            break;
          case '"':
            out += "&quot;";
            break;
          case '\'':
            out += "\\'";
            break;
          default:
            out.push_back(ch);
            break;
        }
      }
      return out;
    }

    std::string sanitizeResourceKey(std::string_view input) {
      std::string out;
      out.reserve(input.size());
      for (const unsigned char c : input) {
        if (std::isalnum(c)) {
          out.push_back(static_cast<char>(std::tolower(c)));
        } else {
          out.push_back('_');
        }
      }
      if (out.empty()) {
        out = "item";
      }
      return out;
    }

    json buildShortcutsJson(const std::vector<ShortcutItem>& shortcuts) {
      json arr = json::array();
      for (const auto& sc : shortcuts) {
        if (sc.id.empty()) {
          continue;
        }
        const std::string short_label = sc.short_label.empty() ? sc.id : sc.short_label;
        const std::string long_label = sc.long_label.empty() ? short_label : sc.long_label;
        arr.push_back({
            {"id", sc.id},
            {"res_key", sanitizeResourceKey(sc.id)},
            {"short_label", short_label},
            {"long_label", long_label},
            {"short_label_xml", xmlEscape(short_label)},
            {"long_label_xml", xmlEscape(long_label)},
            {"route", sc.route},
            {"icon", sc.icon},
        });
      }
      return arr;
    }

    std::string buildLinuxActionsList(const json& shortcuts_json) {
      std::string out;
      for (const auto& sc : shortcuts_json) {
        out += sc.at("id").get<std::string>();
        out.push_back(';');
      }
      return out;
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
      const bool has_gradle = !opts.gradle_version.empty() && !opts.agp_version.empty();
      if (!has_gradle) {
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
      const std::string pkg = resolveEffectiveAppId(opts);
      const std::string pkg_path = orgToPath(pkg);
      const std::string lib_name = projectSlug(opts.name);
      const std::string sdk_dir = detectAndroidSdkDir();
      const int compile_sdk = (opts.android_compile_sdk_override > 0) ? opts.android_compile_sdk_override
                                                                      : detectAndroidCompileSdk(sdk_dir);
      const int target_sdk = (opts.android_target_sdk_override > 0) ? opts.android_target_sdk_override : compile_sdk;
      const int min_sdk = std::max(21, opts.android_min_sdk);
      const std::string cmake_ver = detectAndroidCmakeVersion(sdk_dir);
      const std::string ndk_ver = detectAndroidNdkVersion(sdk_dir);
      const std::vector<std::string> abis =
          opts.android_abis.empty() ? std::vector<std::string>{"arm64-v8a"} : opts.android_abis;

      std::error_code iec;
      const fs::path res_dir = project_dir / "android" / "app" / "src" / "main" / "res";
      const bool android_has_icon =
          (fs::is_regular_file(res_dir / "mipmap-anydpi-v26" / "ic_launcher.xml", iec) && !iec) ||
          (fs::is_regular_file(res_dir / "mipmap-hdpi" / "ic_launcher.png", iec) && !iec);

      const json shortcuts_json = buildShortcutsJson(opts.shortcuts);
      const bool has_shortcuts = !shortcuts_json.empty();

      json ctx = {
          {"project_name", opts.name},
          {"slug", slug},
          {"org", opts.org},
          {"pkg", pkg},
          {"app_id", pkg},
          {"pkg_path", pkg_path},
          {"lib_name", lib_name},
          {"version", opts.version.empty() ? "0.1.0" : opts.version},
          {"version_code", std::max(1, opts.version_code)},
          {"ota", opts.ota},
          {"shader_auto_prune", opts.shader_auto_prune},
          {"toolchain_storage", (toLowerAscii(opts.toolchain_storage) == "project") ? "project" : "global"},
          {"toolchain_cache_dir",
           replaceAll(opts.toolchain_cache_dir.empty() ? ".reflet" : opts.toolchain_cache_dir, "\\", "/")},
          {"android_activity_class", opts.android_activity_class.empty()
                                         ? std::string("dev/reflet/runtime/RefletActivity")
                                         : opts.android_activity_class},
          {"has_icon", android_has_icon},
          {"enable_predictive_back", opts.android_predictive_back},
          {"supports_pip", opts.android_supports_pip},
          {"has_shortcuts", has_shortcuts},
          {"shortcuts", shortcuts_json},
          {"android_orientation", opts.android_orientation},
          {"android_permissions", opts.android_permissions},
          {"android_sign_store_file", opts.android_sign_store_file},
          {"android_sign_store_password", opts.android_sign_store_password},
          {"android_sign_key_alias", opts.android_sign_key_alias},
          {"android_sign_key_password", opts.android_sign_key_password},
          {"compile_sdk", compile_sdk},
          {"target_sdk", target_sdk},
          {"min_sdk", min_sdk},
          {"abis", abis},
          {"ndk_version", ndk_ver},
          {"cmake_version", cmake_ver},
          {"gradle_version", opts.gradle_version},
          {"gradle_dist_url_escaped", dist_url},
          {"agp_version", opts.agp_version},
          {"kotlin_version", opts.kotlin_version},
          {"agp_builtin_kotlin", agp_builtin_kotlin},
          {"reflet_version", opts.reflet_version.empty() ? std::string("2026.0.2-alpha.1") : opts.reflet_version},
          {"android_maven_group",
           [&]() {
             if (const auto root = CliContext{}.resolveRefletRoot()) {
               EngineVersionsInfo info;
               if (loadEngineVersionsJson(*root, info) && !info.android_group.empty()) {
                 return info.android_group;
               }
             }
             return std::string("io.github.reflet-cpp");
           }()},
          {"android_plugin_id",
           [&]() {
             if (const auto root = CliContext{}.resolveRefletRoot()) {
               EngineVersionsInfo info;
               if (loadEngineVersionsJson(*root, info) && !info.android_plugin_id.empty()) {
                 return info.android_plugin_id;
               }
             }
             return std::string("io.github.reflet-cpp.android");
           }()},
          {"reflet_android_runtime_dir",
           [&]() {
             if (!opts.reflet_android_runtime_dir.empty()) {
               return opts.reflet_android_runtime_dir;
             }
             auto tryCandidate = [&](const fs::path& cand) -> std::optional<std::string> {
               std::error_code rec;
               if (fs::is_directory(cand, rec) && !rec) {
                 const fs::path rel = fs::relative(cand, project_dir / "android", rec);
                 if (!rec && !rel.empty()) {
                   return pathToGenericUtf8(rel);
                 }
               }
               return std::nullopt;
             };
             // 1. Inside reflet-buildtools checkout relative to executable
             if (const fs::path exe = executablePath(); !exe.empty()) {
               fs::path cur = exe.parent_path();
               for (int i = 0; i < 5 && !cur.empty(); ++i) {
                 if (auto r = tryCandidate(cur / "android" / "runtime")) {
                   return *r;
                 }
                 if (cur == cur.parent_path()) {
                   break;
                 }
                 cur = cur.parent_path();
               }
             }
             // 2. Sibling ../reflet-buildtools/android/runtime relative to engine root
             if (const auto root = CliContext{}.resolveRefletRoot()) {
               if (auto r = tryCandidate(root->parent_path() / "reflet-buildtools" / "android" / "runtime")) {
                 return *r;
               }
             }
             return std::string("../../reflet-buildtools/android/runtime");
           }()},
          {"reflet_android_gradle_plugin_dir",
           [&]() {
             if (!opts.reflet_android_gradle_plugin_dir.empty()) {
               return opts.reflet_android_gradle_plugin_dir;
             }
             auto tryCandidate = [&](const fs::path& cand) -> std::optional<std::string> {
               std::error_code rec;
               if (fs::is_directory(cand, rec) && !rec) {
                 const fs::path rel = fs::relative(cand, project_dir / "android", rec);
                 if (!rec && !rel.empty()) {
                   return pathToGenericUtf8(rel);
                 }
               }
               return std::nullopt;
             };
             // 1. Inside reflet-buildtools checkout relative to executable
             if (const fs::path exe = executablePath(); !exe.empty()) {
               fs::path cur = exe.parent_path();
               for (int i = 0; i < 5 && !cur.empty(); ++i) {
                 if (auto r = tryCandidate(cur / "android" / "gradle-plugin")) {
                   return *r;
                 }
                 if (cur == cur.parent_path()) {
                   break;
                 }
                 cur = cur.parent_path();
               }
             }
             // 2. Sibling ../reflet-buildtools/android/gradle-plugin relative to engine root
             if (const auto root = CliContext{}.resolveRefletRoot()) {
               if (auto r = tryCandidate(root->parent_path() / "reflet-buildtools" / "android" / "gradle-plugin")) {
                 return *r;
               }
             }
             return std::string("../../reflet-buildtools/android/gradle-plugin");
           }()},
      };

      // Migrate MainActivity.kt cleanly before rendering if `org`/`app_id` changed.
      if (!migrateAndroidMainActivity(project_dir, pkg, lib_name, lock, write_opts, report, err_out)) {
        return false;
      }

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
           ScaffoldPolicy::ManagedRegions},
          {"platforms/android/app/src/main/res/values/strings.xml.inja", "android/app/src/main/res/values/strings.xml",
           ScaffoldPolicy::ManagedRegions},
          {"platforms/android/app/src/main/res/values/styles.xml.inja", "android/app/src/main/res/values/styles.xml",
           ScaffoldPolicy::UserOwned},
          {"platforms/android/app/src/main/java/MainActivity.kt.inja",
           "android/app/src/main/java/" + pkg_path + "/MainActivity.kt", ScaffoldPolicy::UserOwned},
      };

      for (const auto& s : specs) {
        if (s.tpl == std::string_view("platforms/android/app/src/main/java/MainActivity.kt.inja")) {
          // Never overwrite an existing user MainActivity.kt (migration above already handled package renames).
          std::error_code mec;
          if (!write_opts.force && fs::is_regular_file(project_dir / s.out, mec) && !mec) {
            report.record(s.out, ScaffoldAction::Unchanged);
            continue;
          }
        }
        if (!renderAndWrite(project_dir, s.tpl, s.out, ctx, s.policy, lock, write_opts, report, err_out)) {
          return false;
        }
      }

      if (has_shortcuts) {
        if (!renderAndWrite(project_dir, "platforms/android/app/src/main/res/values/shortcuts_strings.xml.inja",
                            "android/app/src/main/res/values/shortcuts_strings.xml", ctx, ScaffoldPolicy::Generated,
                            lock, write_opts, report, err_out)) {
          return false;
        }
        if (!renderAndWrite(project_dir, "platforms/android/app/src/main/res/xml/shortcuts.xml.inja",
                            "android/app/src/main/res/xml/shortcuts.xml", ctx, ScaffoldPolicy::Generated, lock,
                            write_opts, report, err_out)) {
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

  std::string cmakeTargetName(std::string_view name) {
    std::string out;
    out.reserve(name.size());
    for (const unsigned char c : name) {
      if (std::isalnum(c) || c == '_') {
        out.push_back(static_cast<char>(c));
      } else if (!out.empty() && out.back() != '_') {
        out.push_back('_');
      }
    }
    if (out.empty() || !std::isalpha(static_cast<unsigned char>(out.front()))) {
      out = "App_" + out;
    }
    return out;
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
    const std::string target = opts.cmake_target.empty() ? cmakeTargetName(opts.name) : opts.cmake_target;
    const std::string app_id = resolveEffectiveAppId(opts);
    const std::string version = opts.version.empty() ? "0.1.0" : opts.version;
    const int ver_code = std::max(1, opts.version_code);
    std::error_code iec;
    const bool win_has_icon = fs::is_regular_file(project_dir / "windows" / "app.ico", iec) && !iec;
    iec.clear();
    const bool macos_has_icon = fs::is_regular_file(project_dir / "macos" / "AppIcon.icns", iec) && !iec;
    iec.clear();
    const bool web_has_icon = fs::is_regular_file(project_dir / "web" / "favicon.ico", iec) && !iec;
    iec.clear();
    const bool web_has_manifest = fs::is_regular_file(project_dir / "web" / "manifest.webmanifest", iec) && !iec;
    iec.clear();
    const bool linux_has_icon =
        fs::is_regular_file(project_dir / "linux" / "icons" / "hicolor" / "256x256" / "apps" / (slug + ".png"), iec) &&
        !iec;
    const std::string eff_linux_icon = !opts.linux_icon.empty() ? opts.linux_icon : (linux_has_icon ? slug : "");

    const json shortcuts_json = buildShortcutsJson(opts.shortcuts);
    const bool has_shortcuts = !shortcuts_json.empty();
    const std::string linux_actions = buildLinuxActionsList(shortcuts_json);

    const json ctx = {
        {"project_name", opts.name},
        {"cmake_target", target},
        {"slug", slug},
        {"org", opts.org},
        {"app_id", app_id},
        {"version", version},
        {"version_code", ver_code},
        {"ver_comma", formatVersionComma(version, ver_code)},
        {"has_icon", platform == "windows" ? win_has_icon : (platform == "macos" ? macos_has_icon : false)},
        {"has_shortcuts", has_shortcuts},
        {"shortcuts", shortcuts_json},
        {"linux_actions", linux_actions},
        {"win_company", opts.win_company},
        {"win_copyright", opts.win_copyright},
        {"win_description", opts.win_description.empty() ? opts.name : opts.win_description},
        {"win_dpi_awareness", opts.win_dpi_awareness.empty() ? "PerMonitorV2" : opts.win_dpi_awareness},
        {"win_uac_level", opts.win_uac_level.empty() ? "asInvoker" : opts.win_uac_level},
        {"macos_category", opts.macos_category},
        {"macos_min_version", opts.macos_min_version.empty() ? "12.0" : opts.macos_min_version},
        {"macos_copyright", opts.macos_copyright},
        {"macos_camera_usage", opts.macos_camera_usage},
        {"macos_microphone_usage", opts.macos_microphone_usage},
        {"linux_categories", opts.linux_categories.empty() ? "Graphics;Utility;" : opts.linux_categories},
        {"linux_comment", opts.linux_comment},
        {"linux_terminal", opts.linux_terminal ? "true" : "false"},
        {"linux_wm_class", opts.linux_wm_class},
        {"linux_icon", eff_linux_icon},
        {"web_title", opts.web_title.empty() ? opts.name : opts.web_title},
        {"web_theme_color", opts.web_theme_color.empty() ? "#0f172a" : opts.web_theme_color},
        {"web_bg_color", opts.web_bg_color.empty() ? "#0f172a" : opts.web_bg_color},
        {"web_canvas_id", opts.web_canvas_id.empty() ? "canvas" : opts.web_canvas_id},
        {"web_has_icon", web_has_icon},
        {"web_pwa", opts.web_pwa_explicit ? opts.web_pwa : web_has_manifest},
    };

    if (platform == "android") {
      return scaffoldAndroid(project_dir, opts, lock, write_opts, report, err_out);
    }
    if (platform == "macos") {
      return renderAndWrite(project_dir, "platforms/macos/Info.plist.inja", "macos/Info.plist", ctx,
                            ScaffoldPolicy::ManagedRegions, lock, write_opts, report, err_out);
    }
    if (platform == "windows") {
      return renderAndWrite(project_dir, "platforms/windows/app.manifest.inja", "windows/app.manifest", ctx,
                            ScaffoldPolicy::ManagedRegions, lock, write_opts, report, err_out) &&
             renderAndWrite(project_dir, "platforms/windows/app.rc.inja", "windows/app.rc", ctx,
                            ScaffoldPolicy::ManagedRegions, lock, write_opts, report, err_out);
    }
    if (platform == "linux") {
      return renderAndWrite(project_dir, "platforms/linux/app.desktop.inja", "linux/" + slug + ".desktop", ctx,
                            ScaffoldPolicy::ManagedRegions, lock, write_opts, report, err_out);
    }
    if (platform == "web") {
      return renderAndWrite(project_dir, "platforms/web/index.html.inja", "web/index.html", ctx,
                            ScaffoldPolicy::ManagedRegions, lock, write_opts, report, err_out);
    }
    err_out = "Unsupported platform: " + std::string(platform);
    return false;
  }

  bool syncPlatformIdentitiesFromToml(const CliContext& ctx, const fs::path& toml_path, std::string& err_out) {
    toml::table doc;
    if (!loadTomlFile(toml_path, doc, err_out)) {
      return false;
    }
    const fs::path proj_dir = toml_path.parent_path().empty() ? fs::path(".") : toml_path.parent_path();

    PlatformScaffoldOptions sopts;
    sopts.name = doc.at_path("project.name").value_or(std::string("app"));
    sopts.cmake_target = cmakeTargetName(sopts.name);
    sopts.org = doc.at_path("project.org").value_or(std::string("com.example"));
    sopts.app_id = doc.at_path("project.app_id").value_or(std::string(""));
    sopts.version = doc.at_path("project.version").value_or(std::string("0.1.0"));
    sopts.version_code = static_cast<int>(doc.at_path("project.version_code").value_or<int64_t>(1));
    sopts.ota = doc.at_path("patch.enabled").value_or(false);
    sopts.shader_auto_prune = doc.at_path("engine.shader_auto_prune").value_or(false);
    sopts.android_min_sdk = static_cast<int>(doc.at_path("android.min_sdk").value_or<int64_t>(24));
    sopts.android_compile_sdk_override = static_cast<int>(doc.at_path("android.compile_sdk").value_or<int64_t>(0));
    sopts.android_target_sdk_override = static_cast<int>(doc.at_path("android.target_sdk").value_or<int64_t>(0));
    if (const auto* arr = doc.at_path("android.abis").as_array()) {
      for (const auto& elem : *arr) {
        if (auto s = elem.value<std::string>()) {
          sopts.android_abis.push_back(*s);
        }
      }
    }
    if (const auto* parr = doc.at_path("android.permissions").as_array()) {
      for (const auto& elem : *parr) {
        if (auto s = elem.value<std::string>()) {
          sopts.android_permissions.push_back(*s);
        }
      }
    }
    sopts.android_orientation = doc.at_path("android.orientation").value_or(std::string(""));
    sopts.android_predictive_back = doc.at_path("android.enable_predictive_back").value_or(true);
    sopts.android_supports_pip = doc.at_path("android.supports_pip").value_or(true);
    if (const auto* sarr = doc.get_as<toml::array>("shortcuts")) {
      for (const auto& elem : *sarr) {
        if (const auto* tbl = elem.as_table()) {
          ShortcutItem item;
          item.id = (*tbl)["id"].value_or(std::string(""));
          item.short_label = (*tbl)["short_label"].value_or(std::string(""));
          item.long_label = (*tbl)["long_label"].value_or(std::string(""));
          item.route = (*tbl)["route"].value_or(std::string(""));
          item.icon = (*tbl)["icon"].value_or(std::string(""));
          if (!item.id.empty()) {
            sopts.shortcuts.push_back(std::move(item));
          }
        }
      }
    }
    sopts.android_sign_store_file = doc.at_path("android.signing.store_file").value_or(std::string(""));
    sopts.android_sign_store_password = doc.at_path("android.signing.store_password").value_or(std::string(""));
    sopts.android_sign_key_alias = doc.at_path("android.signing.key_alias").value_or(std::string(""));
    sopts.android_sign_key_password = doc.at_path("android.signing.key_password").value_or(std::string(""));

    sopts.win_company = doc.at_path("windows.company").value_or(std::string(""));
    sopts.win_copyright = doc.at_path("windows.copyright").value_or(std::string(""));
    sopts.win_description = doc.at_path("windows.description").value_or(std::string(""));
    sopts.win_dpi_awareness = doc.at_path("windows.dpi_awareness").value_or(std::string("PerMonitorV2"));
    sopts.win_uac_level = doc.at_path("windows.uac_level").value_or(std::string("asInvoker"));

    sopts.macos_category = doc.at_path("macos.category").value_or(std::string(""));
    sopts.macos_min_version = doc.at_path("macos.min_version").value_or(std::string("12.0"));
    sopts.macos_copyright = doc.at_path("macos.copyright").value_or(std::string(""));
    sopts.macos_camera_usage = doc.at_path("macos.camera_usage").value_or(std::string(""));
    sopts.macos_microphone_usage = doc.at_path("macos.microphone_usage").value_or(std::string(""));

    sopts.linux_categories = doc.at_path("linux.categories").value_or(std::string("Graphics;Utility;"));
    sopts.linux_comment = doc.at_path("linux.comment").value_or(std::string(""));
    sopts.linux_terminal = doc.at_path("linux.terminal").value_or(false);
    sopts.linux_wm_class = doc.at_path("linux.startup_wm_class").value_or(std::string(""));
    sopts.linux_icon = doc.at_path("linux.icon").value_or(std::string(""));

    sopts.web_title = doc.at_path("web.title").value_or(std::string(""));
    sopts.web_theme_color = doc.at_path("web.theme_color").value_or(std::string("#0f172a"));
    sopts.web_bg_color = doc.at_path("web.background_color").value_or(std::string("#0f172a"));
    sopts.web_canvas_id = doc.at_path("web.canvas_id").value_or(std::string("canvas"));
    if (auto pwa = doc.at_path("web.pwa").value<bool>()) {
      sopts.web_pwa = *pwa;
      sopts.web_pwa_explicit = true;
    }

    ScaffoldLock lock;
    lock.load(proj_dir);
    ScaffoldWriteOptions wopts;
    wopts.is_update = true;
    ScaffoldReport report;
    std::error_code ec;

    if (fs::is_directory(proj_dir / "android", ec) && !ec) {
      const AndroidToolchainVersions tv = resolveAndroidToolchainVersions(ctx, false);
      sopts.gradle_version = doc.at_path("android.gradle_version").value_or(tv.gradle_version);
      sopts.gradle_download_url = tv.gradle_download_url;
      if (sopts.gradle_version != tv.gradle_version || sopts.gradle_download_url.empty()) {
        ToolchainCatalog cat;
        if (loadToolchainCatalog(ctx, cat, false) && !cat.gradle_dist_template.empty()) {
          sopts.gradle_download_url = cat.gradle_dist_template;
          const std::string token = "{version}";
          if (const std::size_t pos = sopts.gradle_download_url.find(token); pos != std::string::npos) {
            sopts.gradle_download_url.replace(pos, token.size(), sopts.gradle_version);
          }
        }
      }
      sopts.agp_version = doc.at_path("android.agp_version").value_or(tv.agp_version);
      sopts.kotlin_version = doc.at_path("android.kotlin_version").value_or(tv.kotlin_version);
      if (!scaffoldAndroid(proj_dir, sopts, lock, wopts, report, err_out)) {
        return false;
      }
    }
    for (const char* p : {"macos", "windows", "linux", "web"}) {
      ec.clear();
      if (fs::is_directory(proj_dir / p, ec) && !ec) {
        if (!scaffoldPlatform(proj_dir, p, sopts, lock, wopts, report, err_out)) {
          return false;
        }
      }
    }
    return lock.save(proj_dir, err_out);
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

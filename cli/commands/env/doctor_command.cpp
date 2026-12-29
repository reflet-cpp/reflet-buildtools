#include "cli/commands/env/doctor_command.h"

#include "cli/commands/project/config_command.h"
#include "cli/config/schema_migration.h"
#include "cli/github/auth/auth.h"
#include "cli/github/release/toolchain_versions.h"
#include "cli/platform/paths.h"
#include "cli/platform/process.h"
#include "cli/platform/terminal.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;
    using json = nlohmann::json;

    struct CheckItem {
      std::string group;
      std::string name;
      CheckStatus status{CheckStatus::Ok};
      std::string detail;
      std::vector<std::string> bullets;
      std::string hint;
    };

    std::string installHintFor(std::string_view tool) {
#if defined(_WIN32)
      if (tool == "cmake") {
        return "winget install Kitware.CMake  (or: choco install cmake)";
      }
      if (tool == "ninja") {
        return "winget install Ninja-build.Ninja  (or: choco install ninja)";
      }
      if (tool == "compiler") {
        return "Install Visual Studio Build Tools (MSVC) or LLVM/Clang via `winget install LLVM.LLVM`";
      }
      if (tool == "git") {
        return "winget install Git.Git";
      }
      if (tool == "hb-subset") {
        return "Run `reflet setup --tool hb-subset` or install HarfBuzz via vcpkg/choco";
      }
      if (tool == "curl") {
        return "curl.exe ships with Windows 10/11; check C:\\Windows\\System32\\curl.exe";
      }
#elif defined(__APPLE__)
      if (tool == "cmake") {
        return "brew install cmake";
      }
      if (tool == "ninja") {
        return "brew install ninja";
      }
      if (tool == "compiler") {
        return "xcode-select --install  (or: brew install llvm)";
      }
      if (tool == "git") {
        return "brew install git";
      }
      if (tool == "hb-subset") {
        return "brew install harfbuzz  (or: reflet setup --tool hb-subset)";
      }
      if (tool == "curl") {
        return "brew install curl";
      }
#else
      if (tool == "cmake") {
        return "Fedora: sudo dnf install cmake | Ubuntu: sudo apt install cmake | Arch: sudo pacman -S cmake";
      }
      if (tool == "ninja") {
        return "Fedora: sudo dnf install ninja-build | Ubuntu: sudo apt install ninja-build | Arch: sudo pacman -S "
               "ninja";
      }
      if (tool == "compiler") {
        return "Fedora: sudo dnf install gcc-c++ clang | Ubuntu: sudo apt install g++ clang | Arch: sudo pacman -S gcc "
               "clang";
      }
      if (tool == "git") {
        return "Fedora: sudo dnf install git | Ubuntu: sudo apt install git | Arch: sudo pacman -S git";
      }
      if (tool == "hb-subset") {
        return "Fedora: sudo dnf install harfbuzz-utils | Ubuntu: sudo apt install libharfbuzz-bin | Arch: sudo pacman "
               "-S harfbuzz";
      }
      if (tool == "curl") {
        return "Fedora: sudo dnf install curl | Ubuntu: sudo apt install curl | Arch: sudo pacman -S curl";
      }
#endif
      return "Run `reflet setup --tool " + std::string(tool) + "`";
    }

    std::string probeVersion(const fs::path& exe, const std::vector<std::string>& args) {
      std::vector<std::string> cmd = {pathToUtf8(exe)};
      cmd.insert(cmd.end(), args.begin(), args.end());
      ProcessOptions opts;
      opts.merge_stderr = true;
      const ProcessResult res = runProcess(cmd, opts);
      return res.launched ? firstLine(res.stdout_text) : std::string{};
    }

    std::vector<CheckItem> collectChecks(const CliContext& ctx, bool verbose) {
      std::vector<CheckItem> out;
      const auto root = ctx.resolveRefletRoot();

      // 1. Reflet Buildtools
      {
        const std::string g = "Reflet Buildtools";
        const fs::path self = executablePath();
        out.push_back({g, "reflet CLI (standalone)", CheckStatus::Ok,
                       std::string(hostOsName()) + "-" + std::string(hostArchName()),
                       self.empty() ? std::vector<std::string>{} : std::vector<std::string>{pathToUtf8(self)}, ""});

        if (root) {
          out.push_back({g, "Reflet workspace", CheckStatus::Ok, pathToUtf8(*root), {}, ""});
        } else {
          out.push_back({g,
                         "Reflet workspace",
                         CheckStatus::Warn,
                         "Not found",
                         {},
                         "Pass --reflet-root, set REFLET_ROOT, or place reflet-buildtools next to a Reflet checkout."});
        }

        if (const fs::path rcdir = refletCacheDir(); !rcdir.empty()) {
          const std::string mode = hasActiveRefletCacheDirOverride() ? "project-local/override" : "global";
          out.push_back({g, "Tool cache dir", CheckStatus::Ok, pathToUtf8(rcdir) + " (" + mode + ")", {}, ""});
        }
      }

      // 2. C++ Compilers & Build
      {
        const std::string g = "C++ Compilers & Build";
        std::vector<std::string> compiler_bullets;
        for (const char* cc : {"g++", "clang++", "cl"}) {
          if (const auto p = ctx.findTool(cc)) {
            if (verbose) {
              const std::string ver = probeVersion(*p, {std::string_view(cc) == "cl" ? "/?" : "--version"});
              compiler_bullets.push_back(ver.empty() ? (std::string(cc) + ": " + pathToUtf8(*p))
                                                     : (std::string(cc) + ": " + ver + " (" + pathToUtf8(*p) + ")"));
            } else {
              compiler_bullets.push_back(std::string(cc) + ": " + pathToUtf8(*p));
            }
          }
        }
        if (!compiler_bullets.empty()) {
          out.push_back({g, "C++ compilers", CheckStatus::Ok, std::to_string(compiler_bullets.size()) + " found",
                         std::move(compiler_bullets), ""});
        } else {
          out.push_back({g,
                         "C++ compilers",
                         CheckStatus::Error,
                         "No C++ compiler (g++/clang++/cl) found",
                         {},
                         installHintFor("compiler")});
        }

        if (const auto cmake = ctx.findTool("cmake")) {
          const std::string ver = probeVersion(*cmake, {"--version"});
          out.push_back({g, "CMake", CheckStatus::Ok, ver.empty() ? "installed" : ver, {pathToUtf8(*cmake)}, ""});
        } else {
          out.push_back({g, "CMake", CheckStatus::Error, "cmake not found on PATH", {}, installHintFor("cmake")});
        }

        if (const auto ninja = ctx.findTool("ninja")) {
          const std::string ver = probeVersion(*ninja, {"--version"});
          out.push_back({g, "Ninja", CheckStatus::Ok, ver.empty() ? "installed" : ver, {pathToUtf8(*ninja)}, ""});
        } else {
          out.push_back({g, "Ninja", CheckStatus::Warn, "ninja not found on PATH", {}, installHintFor("ninja")});
        }

        if (const auto cf = ctx.findTool("clang-format")) {
          const std::string ver = probeVersion(*cf, {"--version"});
          out.push_back({g, "clang-format", CheckStatus::Ok, ver.empty() ? "installed" : ver, {pathToUtf8(*cf)}, ""});
        } else {
          out.push_back({g,
                         "clang-format",
                         CheckStatus::Warn,
                         "clang-format not found",
                         {},
                         "Optional: needed only for formatting Reflet patches."});
        }
      }

      // 3. Android Toolchain
      {
        const std::string g = "Android Toolchain";
        std::string sdk = std::string(trimView(getEnvVar("ANDROID_HOME")));
        if (sdk.empty()) {
          sdk = std::string(trimView(getEnvVar("ANDROID_SDK_ROOT")));
        }
        if (sdk.empty()) {
          const fs::path h = homeDir();
          std::error_code ec;
          for (const fs::path& cand :
               {h / "Android" / "Sdk", h / "Library" / "Android" / "sdk", cacheDir() / "Android" / "Sdk"}) {
            if (!h.empty() && fs::is_directory(cand, ec) && !ec) {
              sdk = pathToUtf8(cand);
              break;
            }
          }
        }

        auto isNumericDotted = [](std::string_view s) noexcept -> bool {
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
        };

        auto findHighestSubdir = [&](const fs::path& root, auto&& pred) -> std::string {
          std::error_code ec;
          if (!fs::is_directory(root, ec) || ec) {
            return {};
          }
          std::string best;
          for (const auto& entry : fs::directory_iterator(root, ec)) {
            if (!entry.is_directory(ec) || ec) {
              ec.clear();
              continue;
            }
            const std::string name = pathToUtf8(entry.path().filename());
            if (!pred(entry.path(), name)) {
              continue;
            }
            if (best.empty() || compareDottedVersion(name, best) > 0) {
              best = name;
            }
          }
          return best;
        };

        if (sdk.empty()) {
          out.push_back({g,
                         "Android SDK",
                         CheckStatus::Warn,
                         "not configured",
                         {},
                         "Optional: install Android SDK & cmdline-tools for mobile builds."});
        } else {
          std::vector<std::string> sdk_bullets = {"SDK: " + sdk};
          // Highest installed platform API (e.g. android-36)
          int best_api = 0;
          {
            std::error_code ec;
            const fs::path plats = fs::path(sdk) / "platforms";
            if (fs::is_directory(plats, ec) && !ec) {
              for (const auto& e : fs::directory_iterator(plats, ec)) {
                const std::string n = pathToUtf8(e.path().filename());
                if (n.starts_with("android-")) {
                  const std::string a = n.substr(8);
                  if (!a.empty() && std::all_of(a.begin(), a.end(), [](unsigned char c) { return std::isdigit(c); })) {
                    best_api = std::max(best_api, std::atoi(a.c_str()));
                  }
                }
              }
            }
          }
          if (best_api > 0) {
            sdk_bullets.push_back("Platform: android-" + std::to_string(best_api));
          }
          const std::string best_bt = findHighestSubdir(
              fs::path(sdk) / "build-tools", [&](const fs::path&, std::string_view n) { return isNumericDotted(n); });
          if (!best_bt.empty()) {
            sdk_bullets.push_back("Build-Tools: " + best_bt);
          }
          const fs::path sm = fs::path(sdk) / "cmdline-tools" / "latest" / "bin" /
                              (hostOsName() == "windows" ? "sdkmanager.bat" : "sdkmanager");
          std::error_code sm_ec;
          if (fs::is_regular_file(sm, sm_ec) && !sm_ec) {
            sdk_bullets.push_back("sdkmanager: " + pathToUtf8(sm));
          }

          if (best_api == 0 || best_bt.empty()) {
            out.push_back({g, "Android SDK", CheckStatus::Warn, "incomplete", std::move(sdk_bullets),
                           "Run `reflet setup --tool android` to install missing SDK platform/build-tools."});
          } else {
            out.push_back({g, "Android SDK", CheckStatus::Ok, "configured", std::move(sdk_bullets), ""});
          }

          // Separate check: Android SDK CMake (>= 3.28 required for C++26)
          const std::string best_cmake = findHighestSubdir(
              fs::path(sdk) / "cmake", [&](const fs::path&, std::string_view n) { return isNumericDotted(n); });
          if (best_cmake.empty()) {
            out.push_back({g,
                           "Android SDK CMake",
                           CheckStatus::Warn,
                           "missing",
                           {},
                           "Run `reflet setup --tool android` to install CMake >= 3.28 (required for C++26)."});
          } else if (compareDottedVersion(best_cmake, "3.28") < 0) {
            out.push_back({g,
                           "Android SDK CMake",
                           CheckStatus::Warn,
                           best_cmake + " (< 3.28 required for C++26)",
                           {pathToUtf8(fs::path(sdk) / "cmake" / best_cmake)},
                           "Run `reflet setup --tool android` to install CMake >= 3.28."});
          } else {
            out.push_back({g,
                           "Android SDK CMake",
                           CheckStatus::Ok,
                           best_cmake,
                           {pathToUtf8(fs::path(sdk) / "cmake" / best_cmake)},
                           ""});
          }

          // Separate check: Android NDK
          std::string ndk = std::string(trimView(getEnvVar("ANDROID_NDK_HOME")));
          if (ndk.empty()) {
            ndk = std::string(trimView(getEnvVar("ANDROID_NDK_ROOT")));
          }
          std::string ndk_ver;
          if (ndk.empty()) {
            ndk_ver = findHighestSubdir(fs::path(sdk) / "ndk", [&](const fs::path& p, std::string_view n) {
              if (!isNumericDotted(n)) {
                return false;
              }
              std::error_code tec;
              return fs::is_regular_file(p / "build" / "cmake" / "android.toolchain.cmake", tec) && !tec;
            });
            if (!ndk_ver.empty()) {
              ndk = pathToUtf8(fs::path(sdk) / "ndk" / ndk_ver);
            }
          } else {
            ndk_ver = pathToUtf8(fs::path(ndk).filename());
          }
          if (!ndk.empty()) {
            out.push_back({g, "Android NDK", CheckStatus::Ok, ndk_ver.empty() ? "configured" : ndk_ver, {ndk}, ""});
          } else {
            out.push_back({g,
                           "Android NDK",
                           CheckStatus::Warn,
                           "missing",
                           {},
                           "Run `reflet setup --tool android` to install Android NDK."});
          }
        }

        if (const auto java = ctx.findTool("java")) {
          ProcessOptions jopts;
          jopts.merge_stderr = true;
          const ProcessResult jres = runProcess({pathToUtf8(*java), "-version"}, jopts);
          std::string jdk_ver;
          int jdk_major = 0;
          if (jres.launched && !jres.stdout_text.empty()) {
            const std::size_t q1 = jres.stdout_text.find('"');
            const std::size_t q2 = (q1 == std::string::npos) ? q1 : jres.stdout_text.find('"', q1 + 1);
            if (q1 != std::string::npos && q2 != std::string::npos && q2 > q1 + 1) {
              jdk_ver = jres.stdout_text.substr(q1 + 1, q2 - q1 - 1);
              jdk_major = semverMajor(jdk_ver);
            }
          }
          if (jdk_major > 0 && jdk_major < 17) {
            out.push_back({g,
                           "Java (JDK)",
                           CheckStatus::Warn,
                           "JDK " + jdk_ver + " (< 17 required by AGP 9)",
                           {pathToUtf8(*java)},
                           "Install JDK 17+ (e.g. Temurin 21) for Android Gradle builds."});
          } else {
            out.push_back({g,
                           "Java (JDK)",
                           CheckStatus::Ok,
                           jdk_ver.empty() ? "installed" : ("JDK " + jdk_ver),
                           {pathToUtf8(*java)},
                           ""});
          }
        } else {
          out.push_back({g,
                         "Java (JDK)",
                         CheckStatus::Warn,
                         "java not found on PATH",
                         {},
                         "Optional: install JDK 17+ for Android Gradle builds."});
        }
        if (const auto gradle = ctx.findTool("gradle")) {
          const std::string gv = findInstalledGradleVersion();
          out.push_back({g, "Gradle", CheckStatus::Ok, gv.empty() ? "installed" : gv, {pathToUtf8(*gradle)}, ""});
        } else {
          out.push_back({g,
                         "Gradle",
                         CheckStatus::Warn,
                         "gradle not found on PATH",
                         {},
                         "Run `reflet setup --tool gradle` (or Android Studio ships ./gradlew)."});
        }
      }

      // 3b. Web & Apple Toolchains (optional)
      {
        const std::string g = "Cross-Platform Targets";
        const auto emcmake = ctx.findTool("emcmake");
        const auto emcc = ctx.findTool("emcc");
        if (emcmake) {
          std::string em_summary = "ready";
          if (emcc) {
            const std::string em_line = probeVersion(*emcc, {"--version"});
            if (!em_line.empty()) {
              em_summary = em_line;
            }
          }
          std::vector<std::string> b = {"emcmake: " + pathToUtf8(*emcmake)};
          if (emcc) {
            b.push_back("emcc: " + pathToUtf8(*emcc));
          }
          if (const auto host_cmake = ctx.findTool("cmake")) {
            const std::string cm_line = probeVersion(*host_cmake, {"--version"});
            const std::size_t sp = cm_line.rfind(' ');
            const std::string cm_ver = (sp == std::string::npos) ? cm_line : cm_line.substr(sp + 1);
            if ((compareDottedVersion(cm_ver, "4.2.0") >= 0 && compareDottedVersion(cm_ver, "4.2.5") <= 0) ||
                (compareDottedVersion(cm_ver, "4.3.0") >= 0 && compareDottedVersion(cm_ver, "4.3.2") <= 0)) {
              b.push_back("Note: host CMake " + cm_ver + " does not support Emscripten shared libs (static WASM OK)");
            }
          }
          out.push_back({g, "Emscripten (Web/WASM)", CheckStatus::Ok, std::move(em_summary), std::move(b), ""});
        } else {
          out.push_back({g,
                         "Emscripten (Web/WASM)",
                         CheckStatus::Warn,
                         "emcmake not found on PATH",
                         {},
                         "Run `reflet setup --tool emsdk` for Web builds."});
        }
#if defined(__APPLE__)
        if (const auto xc = ctx.findTool("xcodebuild")) {
          out.push_back({g, "Xcode (xcodebuild)", CheckStatus::Ok, pathToUtf8(*xc), {}, ""});
        } else {
          out.push_back({g,
                         "Xcode (xcodebuild)",
                         CheckStatus::Warn,
                         "xcodebuild not found",
                         {},
                         "Optional: install Xcode for macOS bundles."});
        }
#endif
      }

      // 4. Desktop & Graphics
      {
        const std::string g = "Desktop & Graphics";
        std::vector<std::string> gpu_bullets;
        if (const auto vk = ctx.findTool("vulkaninfo")) {
          const ProcessResult res = runProcess({pathToUtf8(*vk), "--summary"});
          std::string dev;
          std::size_t pos = 0;
          while (pos < res.stdout_text.size()) {
            const std::size_t nl = res.stdout_text.find('\n', pos);
            const std::size_t len = (nl == std::string::npos) ? (res.stdout_text.size() - pos) : (nl - pos);
            const std::string_view line = trimView(std::string_view(res.stdout_text.data() + pos, len));
            if (line.rfind("deviceName", 0) == 0) {
              const std::size_t eq = line.find('=');
              dev = std::string(eq == std::string_view::npos ? line : trimView(line.substr(eq + 1u)));
              break;
            }
            if (nl == std::string::npos) {
              break;
            }
            pos = nl + 1u;
          }
          gpu_bullets.push_back(dev.empty() ? "Vulkan: vulkaninfo present" : ("Vulkan: " + dev));
        }
        if (const auto glx = ctx.findTool("glxinfo")) {
          const ProcessResult res = runProcess({pathToUtf8(*glx), "-B"});
          std::string gl_line;
          std::size_t pos = 0;
          while (pos < res.stdout_text.size()) {
            const std::size_t nl = res.stdout_text.find('\n', pos);
            const std::size_t len = (nl == std::string::npos) ? (res.stdout_text.size() - pos) : (nl - pos);
            const std::string_view line = trimView(std::string_view(res.stdout_text.data() + pos, len));
            const std::string_view key = "OpenGL renderer string:";
            const std::size_t kpos = line.find(key);
            if (kpos != std::string_view::npos) {
              gl_line = std::string(trimView(line.substr(kpos + key.size())));
              break;
            }
            if (nl == std::string::npos) {
              break;
            }
            pos = nl + 1u;
          }
          gpu_bullets.push_back(gl_line.empty() ? "OpenGL: glxinfo present" : ("OpenGL: " + gl_line));
        }
#if defined(_WIN32)
        if (gpu_bullets.empty()) {
          gpu_bullets.push_back("Direct3D/Vulkan host (Windows)");
        }
#elif defined(__APPLE__)
        if (gpu_bullets.empty()) {
          gpu_bullets.push_back("Metal host (macOS)");
        }
#endif
        if (!gpu_bullets.empty()) {
          out.push_back({g, "GPU / Graphics", CheckStatus::Ok, std::to_string(gpu_bullets.size()) + " backend(s)",
                         std::move(gpu_bullets), ""});
        } else {
          out.push_back({g,
                         "GPU / Graphics",
                         CheckStatus::Warn,
                         "Neither vulkaninfo nor glxinfo found",
                         {},
                         "Optional: install vulkan-tools / mesa-utils to inspect GPU drivers."});
        }
      }

      // 5. Shader & Asset Pipeline
      {
        const std::string g = "Shader & Asset Pipeline";
        if (const auto sh = ctx.findTool("shaderc")) {
          out.push_back({g, "shaderc", CheckStatus::Ok, pathToUtf8(*sh), {}, ""});
        } else {
          out.push_back({g,
                         "shaderc",
                         CheckStatus::Warn,
                         "Not found in cache, bundled tools, or PATH",
                         {},
                         installHintFor("shaderc")});
        }

        if (const auto hb = ctx.findTool("hb-subset")) {
          const std::string ver = probeVersion(*hb, {"--version"});
          out.push_back({g, "Font subsetter", CheckStatus::Ok, ver.empty() ? "hb-subset" : ver, {pathToUtf8(*hb)}, ""});
        } else if (const auto pyft = ctx.findTool("pyftsubset")) {
          out.push_back({g,
                         "Font subsetter",
                         CheckStatus::Ok,
                         "pyftsubset fallback",
                         {pathToUtf8(*pyft)},
                         installHintFor("hb-subset")});
        } else {
          out.push_back({g,
                         "Font subsetter",
                         CheckStatus::Warn,
                         "Neither hb-subset nor pyftsubset found",
                         {},
                         installHintFor("hb-subset")});
        }

        if (const auto msdf = ctx.findTool("msdf-atlas-gen")) {
          out.push_back({g, "msdf-atlas-gen", CheckStatus::Ok, pathToUtf8(*msdf), {}, ""});
        } else {
          out.push_back({g,
                         "msdf-atlas-gen",
                         CheckStatus::Warn,
                         "Not found in cache, bundled tools, or PATH",
                         {},
                         installHintFor("msdf-atlas-gen")});
        }

        if (const auto curl = ctx.findTool("curl")) {
          out.push_back({g, "curl", CheckStatus::Ok, pathToUtf8(*curl), {}, ""});
        } else {
          out.push_back({g,
                         "curl",
                         CheckStatus::Warn,
                         "curl not found (needed for `reflet assets fetch`)",
                         {},
                         installHintFor("curl")});
        }

        ToolchainCatalog tc_cat;
        (void)loadToolchainCatalog(ctx, tc_cat, false);
        EngineVersionsInfo eng_ver;
        if (root) {
          (void)loadEngineVersionsJson(*root, eng_ver);
        }
        auto extractSemver = [](std::string_view s) -> std::string {
          std::size_t i = 0;
          while (i < s.size()) {
            if (std::isdigit(static_cast<unsigned char>(s[i]))) {
              const std::size_t start = i;
              int dots = 0;
              while (i < s.size() && (std::isdigit(static_cast<unsigned char>(s[i])) || s[i] == '.')) {
                if (s[i] == '.') {
                  ++dots;
                }
                ++i;
              }
              std::string_view cand = s.substr(start, i - start);
              while (!cand.empty() && cand.back() == '.') {
                cand.remove_suffix(1);
                --dots;
              }
              if (dots >= 2) {
                return std::string(cand);
              }
            } else {
              ++i;
            }
          }
          return {};
        };

        auto checkVersionedTool = [&](const std::string& name, const std::optional<fs::path>& exe,
                                      const std::string& expected, const std::string& missing_hint) {
          if (!exe) {
            out.push_back(
                {g, name, CheckStatus::Warn, name + " not found in REFLET_CACHE_DIR/tools or PATH", {}, missing_hint});
            return;
          }
          const std::string raw_ver = probeVersion(*exe, {"--version"});
          const std::string detected = extractSemver(raw_ver);
          if (!expected.empty() && !detected.empty() && detected != expected) {
            out.push_back({g,
                           name,
                           CheckStatus::Warn,
                           detected + " (expected " + expected + ")",
                           {pathToUtf8(*exe)},
                           "Run `reflet setup --tool " + name + " --force-update` to align versions."});
          } else {
            out.push_back({g, name, CheckStatus::Ok, raw_ver.empty() ? "installed" : raw_ver, {pathToUtf8(*exe)}, ""});
          }
        };

        const std::string exp_refletc = !eng_ver.refletc_version.empty()
                                            ? eng_ver.refletc_version
                                            : (tc_cat.findTool("refletc") ? tc_cat.findTool("refletc")->version : "");
        const std::string exp_keepsync =
            !eng_ver.keepsync_version.empty()
                ? eng_ver.keepsync_version
                : (tc_cat.findTool("keepsync") ? tc_cat.findTool("keepsync")->version : "");

        checkVersionedTool("refletc", ctx.findTool("refletc"), exp_refletc,
                           "Optional: run `reflet setup --tool refletc` or download prebuilt refletc into "
                           "REFLET_CACHE_DIR/tools/refletc/<version>/<platform>/.");
        checkVersionedTool(
            "keepsync", ctx.findTool("keepsync"), exp_keepsync,
            "Optional: run `reflet setup --tool keepsync` or download KeepSync into "
            "REFLET_CACHE_DIR/tools/keepsync/<version>/<platform>/ for post-link JNI/R8 and shader auto-pruning.");

        if (const auto traceql = ctx.findTool("traceql")) {
          out.push_back({g, "traceql", CheckStatus::Ok, pathToUtf8(*traceql), {}, ""});
        } else if (verbose) {
          out.push_back({g,
                         "traceql",
                         CheckStatus::Warn,
                         "traceql not built or on PATH",
                         {},
                         "Optional: build target `traceql` for live telemetry inspection."});
        }
      }

      // 6. Git & GitHub Auth
      {
        const std::string g = "Git & GitHub Auth";
        if (const auto git = ctx.findTool("git")) {
          const std::string ver = probeVersion(*git, {"--version"});
          out.push_back({g, "git", CheckStatus::Ok, ver.empty() ? "installed" : ver, {pathToUtf8(*git)}, ""});
        } else {
          out.push_back({g, "git", CheckStatus::Error, "git not found on PATH", {}, installHintFor("git")});
        }

        const GitHubAuthInfo auth = resolveGitHubToken();
        if (auth.authenticated()) {
          out.push_back({g,
                         "GitHub auth",
                         CheckStatus::Ok,
                         "authenticated via " + auth.source + " (" + redactToken(auth.token) + ")",
                         {},
                         ""});
        } else {
          out.push_back(
              {g, "GitHub auth", CheckStatus::Warn, "unauthenticated (public rate limits apply)", {}, auth.hint});
        }
      }

      // 7. Project Kit Assets (when running inside a Reflet project with reflet.toml)
      {
        std::error_code tec;
        const fs::path toml_path("reflet.toml");
        if (fs::is_regular_file(toml_path, tec) && !tec) {
          toml::table doc;
          std::string terr;
          if (loadTomlFile(toml_path, doc, terr)) {
            const SchemaInspectionReport srep = inspectProjectSchema(doc, fs::current_path(tec));
            for (const auto& d : srep.diagnostics) {
              if (d.severity != SchemaDiagnosticSeverity::Info) {
                out.push_back({"Project Schema",
                               d.key_path,
                               CheckStatus::Warn,
                               d.message,
                               {},
                               "Run `reflet migrate` to upgrade reflet.toml."});
              }
            }
            bool material_enabled = false;
            if (const auto* arr = doc.at_path("kits.enabled").as_array()) {
              for (const auto& elem : *arr) {
                if (auto s = elem.value<std::string>()) {
                  if (toLowerAscii(*s) == "material") {
                    material_enabled = true;
                    break;
                  }
                }
              }
            }
            if (material_enabled) {
              const std::string g = "Project Kit Assets";
              std::string style = doc.at_path("material.icons_style").value_or(std::string("Rounded"));
              const std::string sl = toLowerAscii(style);
              style = (sl == "outlined") ? "Outlined" : ((sl == "sharp") ? "Sharp" : "Rounded");
              const fs::path dst_ttf = fs::path("assets") / "fonts" / ("MaterialSymbols" + style + ".ttf");
              const fs::path cache_ttf = refletCacheDir() / "kits" / "material" / "assets" /
                                         ("MaterialSymbols" + style + "[FILL,GRAD,opsz,wght].ttf");
              if (fs::is_regular_file(dst_ttf, tec) && !tec) {
                out.push_back(
                    {g, "Material Symbols (" + style + ")", CheckStatus::Ok, "synced", {pathToUtf8(dst_ttf)}, ""});
              } else if (fs::is_regular_file(cache_ttf, tec) && !tec) {
                out.push_back({g,
                               "Material Symbols (" + style + ")",
                               CheckStatus::Warn,
                               "cached, not yet synced into project",
                               {pathToUtf8(cache_ttf)},
                               "Run `reflet build` to auto-subset into assets/fonts/."});
              } else {
                out.push_back({g,
                               "Material Symbols (" + style + ")",
                               CheckStatus::Warn,
                               "not downloaded yet",
                               {},
                               "Run `reflet build` (or `reflet assets fetch --kit material --track icons`)."});
              }
            }
          }
        }
      }

      return out;
    }

  }  // namespace

  int runDoctorCommand(const CliContext& ctx, bool verbose, bool json_mode) {
    const std::vector<CheckItem> checks = collectChecks(ctx, verbose);
    int errors = 0;
    int warnings = 0;
    for (const auto& c : checks) {
      if (c.status == CheckStatus::Error) {
        ++errors;
      } else if (c.status == CheckStatus::Warn) {
        ++warnings;
      }
    }
    const bool ok = (errors == 0);

    if (json_mode) {
      json report;
      report["ok"] = ok;
      report["errors"] = errors;
      report["warnings"] = warnings;
      report["checks"] = json::array();
      for (const auto& c : checks) {
        report["checks"].push_back({
            {"group", c.group},
            {"name", c.name},
            {"status", statusName(c.status)},
            {"detail", c.detail},
            {"bullets", c.bullets},
            {"hint", c.hint},
        });
      }
      std::printf("%s\n", report.dump(2).c_str());
      return ok ? 0 : 1;
    }

    const bool color = enableAnsiColors();
    std::printf("Doctor summary (to see JSON output, run `reflet doctor --json`):\n");
    std::string last_group;
    for (const auto& c : checks) {
      if (c.group != last_group) {
        last_group = c.group;
        std::printf("\n%s\n", c.group.c_str());
      }
      std::printf("  %s %s — %s\n", statusBadge(c.status, color), c.name.c_str(), c.detail.c_str());
      for (const auto& b : c.bullets) {
        std::printf("      • %s\n", b.c_str());
      }
      if (!c.hint.empty()) {
        std::printf("      hint: %s\n", c.hint.c_str());
      }
    }

    if (errors > 0) {
      std::printf("\n! Doctor found %d error(s) and %d warning(s).\n", errors, warnings);
    } else if (warnings > 0) {
      std::printf("\n• No blocking errors (%d optional warning(s)).\n", warnings);
    } else {
      std::printf("\n• No issues found!\n");
    }
    return ok ? 0 : 1;
  }

}  // namespace reflet::cli

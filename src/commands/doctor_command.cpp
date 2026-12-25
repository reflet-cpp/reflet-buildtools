#include "commands/doctor_command.h"

#include "github/auth.h"
#include "platform/paths.h"
#include "platform/process.h"
#include "platform/terminal.h"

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

      // 1. Reflet Toolchain
      {
        const std::string g = "Reflet Toolchain";
        const fs::path self = executablePath();
        out.push_back({g, "reflet CLI (standalone)", CheckStatus::Ok,
                       std::string(hostOsName()) + "-" + std::string(hostArchName()) +
                           (self.empty() ? "" : " (" + pathToUtf8(self) + ")"),
                       ""});

        if (root) {
          out.push_back({g, "Reflet workspace", CheckStatus::Ok, pathToUtf8(*root), ""});
        } else {
          out.push_back({g, "Reflet workspace", CheckStatus::Warn, "Not found",
                         "Pass --reflet-root, set REFLET_ROOT, or place reflet-cli next to a Reflet checkout."});
        }

        if (const fs::path cdir = cacheDir(); !cdir.empty()) {
          out.push_back({g, "Tool cache dir", CheckStatus::Ok, pathToUtf8(cdir / "reflet" / "bin"), ""});
        }
      }

      // 2. C++ Compilers & Build
      {
        const std::string g = "C++ Compilers & Build";
        std::vector<std::string> compilers;
        for (const char* cc : {"g++", "clang++", "cl"}) {
          if (const auto p = ctx.findTool(cc)) {
            std::string entry = cc;
            if (verbose) {
              const std::string ver = probeVersion(*p, {std::string_view(cc) == "cl" ? "/?" : "--version"});
              entry += ver.empty() ? (" (" + pathToUtf8(*p) + ")") : (": " + ver);
            } else {
              entry += " (" + pathToUtf8(*p) + ")";
            }
            compilers.push_back(std::move(entry));
          }
        }
        if (!compilers.empty()) {
          std::string joined;
          for (std::size_t i = 0; i < compilers.size(); ++i) {
            if (i > 0) {
              joined += "; ";
            }
            joined += compilers[i];
          }
          out.push_back({g, "C++ compiler", CheckStatus::Ok, joined, ""});
        } else {
          out.push_back({g, "C++ compiler", CheckStatus::Error, "No C++ compiler (g++/clang++/cl) found",
                         installHintFor("compiler")});
        }

        if (const auto cmake = ctx.findTool("cmake")) {
          const std::string ver = probeVersion(*cmake, {"--version"});
          out.push_back({g, "CMake", CheckStatus::Ok,
                         ver.empty() ? pathToUtf8(*cmake) : ver + " (" + pathToUtf8(*cmake) + ")", ""});
        } else {
          out.push_back({g, "CMake", CheckStatus::Error, "cmake not found on PATH", installHintFor("cmake")});
        }

        if (const auto ninja = ctx.findTool("ninja")) {
          const std::string ver = probeVersion(*ninja, {"--version"});
          out.push_back({g, "Ninja", CheckStatus::Ok,
                         ver.empty() ? pathToUtf8(*ninja) : ver + " (" + pathToUtf8(*ninja) + ")", ""});
        } else {
          out.push_back({g, "Ninja", CheckStatus::Warn, "ninja not found on PATH", installHintFor("ninja")});
        }

        if (const auto cf = ctx.findTool("clang-format")) {
          const std::string ver = probeVersion(*cf, {"--version"});
          out.push_back({g, "clang-format", CheckStatus::Ok,
                         ver.empty() ? pathToUtf8(*cf) : ver + " (" + pathToUtf8(*cf) + ")", ""});
        } else {
          out.push_back({g, "clang-format", CheckStatus::Warn, "clang-format not found",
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
        std::string ndk = std::string(trimView(getEnvVar("ANDROID_NDK_HOME")));
        if (ndk.empty()) {
          ndk = std::string(trimView(getEnvVar("ANDROID_NDK_ROOT")));
        }
        if (ndk.empty() && !sdk.empty()) {
          const fs::path ndk_root = fs::path(sdk) / "ndk";
          std::error_code ec;
          if (fs::is_directory(ndk_root, ec) && !ec) {
            std::vector<fs::path> versions;
            for (const auto& entry : fs::directory_iterator(ndk_root, ec)) {
              if (ec) {
                break;
              }
              std::error_code dec;
              if (entry.is_directory(dec) && !dec) {
                versions.push_back(entry.path());
              }
            }
            if (!versions.empty()) {
              std::sort(versions.begin(), versions.end());
              ndk = pathToUtf8(versions.back());
            }
          }
        }
        if (!sdk.empty() && !ndk.empty()) {
          out.push_back({g, "Android SDK/NDK", CheckStatus::Ok, "SDK=" + sdk + ", NDK=" + ndk, ""});
        } else if (!sdk.empty()) {
          out.push_back({g, "Android SDK/NDK", CheckStatus::Warn, "SDK=" + sdk + ", NDK not found",
                         "Install Android NDK and set ANDROID_NDK_HOME for Android targets."});
        } else {
          out.push_back({g, "Android SDK/NDK", CheckStatus::Warn, "ANDROID_HOME / ANDROID_NDK_HOME not set",
                         "Optional: install Android SDK & NDK for mobile builds."});
        }
        if (const auto java = ctx.findTool("java")) {
          out.push_back({g, "Java (JDK)", CheckStatus::Ok, pathToUtf8(*java), ""});
        } else {
          out.push_back({g, "Java (JDK)", CheckStatus::Warn, "java not found on PATH",
                         "Optional: needed for Android Gradle builds."});
        }
        if (const auto gradle = ctx.findTool("gradle")) {
          out.push_back({g, "Gradle", CheckStatus::Ok, pathToUtf8(*gradle), ""});
        } else {
          out.push_back({g, "Gradle", CheckStatus::Warn, "gradle not found on PATH",
                         "Optional: Android Studio ships Gradle wrapper (./gradlew)."});
        }
      }

      // 3b. Web & Apple Toolchains (optional)
      {
        const std::string g = "Cross-Platform Targets";
        if (const auto emcmake = ctx.findTool("emcmake")) {
          out.push_back({g, "Emscripten (emcmake)", CheckStatus::Ok, pathToUtf8(*emcmake), ""});
        } else {
          out.push_back({g, "Emscripten (emcmake)", CheckStatus::Warn, "emcmake not found on PATH",
                         "Optional: source emsdk_env.sh for Web builds."});
        }
        if (const auto emcc = ctx.findTool("emcc")) {
          out.push_back({g, "Emscripten (emcc)", CheckStatus::Ok, pathToUtf8(*emcc), ""});
        }
#if defined(__APPLE__)
        if (const auto xc = ctx.findTool("xcodebuild")) {
          out.push_back({g, "Xcode (xcodebuild)", CheckStatus::Ok, pathToUtf8(*xc), ""});
        } else {
          out.push_back({g, "Xcode (xcodebuild)", CheckStatus::Warn, "xcodebuild not found",
                         "Optional: install Xcode for macOS bundles."});
        }
#endif
      }

      // 4. Desktop & Graphics
      {
        const std::string g = "Desktop & Graphics";
        std::string parts;
        if (const auto vk = ctx.findTool("vulkaninfo")) {
          const ProcessResult res = runProcess({pathToUtf8(*vk), "--summary"});
          std::string dev;
          std::size_t pos = 0;
          while (pos < res.stdout_text.size()) {
            const std::size_t nl = res.stdout_text.find('\n', pos);
            const std::size_t len = (nl == std::string::npos) ? (res.stdout_text.size() - pos) : (nl - pos);
            const std::string_view line = trimView(std::string_view(res.stdout_text.data() + pos, len));
            if (line.rfind("deviceName", 0) == 0) {
              dev = std::string(line);
              break;
            }
            if (nl == std::string::npos) {
              break;
            }
            pos = nl + 1u;
          }
          parts += dev.empty() ? "Vulkan: vulkaninfo present" : ("Vulkan: " + dev);
        }
        if (const auto glx = ctx.findTool("glxinfo")) {
          const ProcessResult res = runProcess({pathToUtf8(*glx), "-B"});
          std::string gl_line;
          std::size_t pos = 0;
          while (pos < res.stdout_text.size()) {
            const std::size_t nl = res.stdout_text.find('\n', pos);
            const std::size_t len = (nl == std::string::npos) ? (res.stdout_text.size() - pos) : (nl - pos);
            const std::string_view line = trimView(std::string_view(res.stdout_text.data() + pos, len));
            if (line.find("OpenGL renderer string:") != std::string_view::npos) {
              gl_line = std::string(line);
              break;
            }
            if (nl == std::string::npos) {
              break;
            }
            pos = nl + 1u;
          }
          if (!parts.empty()) {
            parts += "; ";
          }
          parts += gl_line.empty() ? "OpenGL: glxinfo present" : ("OpenGL: " + gl_line);
        }
#if defined(_WIN32)
        if (parts.empty()) {
          parts = "Direct3D/Vulkan host (Windows)";
        }
#elif defined(__APPLE__)
        if (parts.empty()) {
          parts = "Metal host (macOS)";
        }
#endif
        if (!parts.empty()) {
          out.push_back({g, "GPU / Graphics", CheckStatus::Ok, parts, ""});
        } else {
          out.push_back({g, "GPU / Graphics", CheckStatus::Warn, "Neither vulkaninfo nor glxinfo found",
                         "Optional: install vulkan-tools / mesa-utils to inspect GPU drivers."});
        }
      }

      // 5. Shader & Asset Pipeline
      {
        const std::string g = "Shader & Asset Pipeline";
        if (const auto sh = ctx.findTool("shaderc")) {
          out.push_back({g, "shaderc", CheckStatus::Ok, pathToUtf8(*sh), ""});
        } else {
          out.push_back({g, "shaderc", CheckStatus::Warn, "Not found in cache, bundled tools, or PATH",
                         installHintFor("shaderc")});
        }

        if (const auto hb = ctx.findTool("hb-subset")) {
          const std::string ver = probeVersion(*hb, {"--version"});
          out.push_back({g, "Font subsetter", CheckStatus::Ok,
                         ver.empty() ? pathToUtf8(*hb) : ver + " (" + pathToUtf8(*hb) + ")", ""});
        } else if (const auto pyft = ctx.findTool("pyftsubset")) {
          out.push_back({g, "Font subsetter", CheckStatus::Ok, "pyftsubset fallback (" + pathToUtf8(*pyft) + ")",
                         installHintFor("hb-subset")});
        } else {
          out.push_back({g, "Font subsetter", CheckStatus::Warn, "Neither hb-subset nor pyftsubset found",
                         installHintFor("hb-subset")});
        }

        if (const auto msdf = ctx.findTool("msdf-atlas-gen")) {
          out.push_back({g, "msdf-atlas-gen", CheckStatus::Ok, pathToUtf8(*msdf), ""});
        } else {
          out.push_back({g, "msdf-atlas-gen", CheckStatus::Warn, "Not found in cache, bundled tools, or PATH",
                         installHintFor("msdf-atlas-gen")});
        }

        if (const auto curl = ctx.findTool("curl")) {
          out.push_back({g, "curl", CheckStatus::Ok, pathToUtf8(*curl), ""});
        } else {
          out.push_back({g, "curl", CheckStatus::Warn, "curl not found (needed for `reflet assets fetch`)",
                         installHintFor("curl")});
        }

        if (const auto traceql = ctx.findTool("traceql")) {
          out.push_back({g, "traceql", CheckStatus::Ok, pathToUtf8(*traceql), ""});
        } else if (verbose) {
          out.push_back({g, "traceql", CheckStatus::Warn, "traceql not built or on PATH",
                         "Optional: build target `traceql` for live telemetry inspection."});
        }
      }

      // 6. Git & GitHub Auth
      {
        const std::string g = "Git & GitHub Auth";
        if (const auto git = ctx.findTool("git")) {
          const std::string ver = probeVersion(*git, {"--version"});
          out.push_back(
              {g, "git", CheckStatus::Ok, ver.empty() ? pathToUtf8(*git) : ver + " (" + pathToUtf8(*git) + ")", ""});
        } else {
          out.push_back({g, "git", CheckStatus::Error, "git not found on PATH", installHintFor("git")});
        }

        const GitHubAuthInfo auth = resolveGitHubToken();
        if (auth.authenticated()) {
          out.push_back({g, "GitHub auth", CheckStatus::Ok,
                         "authenticated via " + auth.source + " (" + redactToken(auth.token) + ")", ""});
        } else {
          out.push_back({g, "GitHub auth", CheckStatus::Warn, "unauthenticated (public rate limits apply)", auth.hint});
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
      std::printf("  %s %s: %s\n", statusBadge(c.status, color), c.name.c_str(), c.detail.c_str());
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

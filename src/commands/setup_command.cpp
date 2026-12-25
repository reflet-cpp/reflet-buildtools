#include "commands/setup_command.h"

#include "github/auth.h"
#include "platform/paths.h"
#include "platform/process.h"
#include "platform/terminal.h"

#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;

    struct ToolSpec {
      std::string_view name;
      std::string_view purpose;
      std::string_view release_url;
      std::string_view win_cmd;
      std::string_view mac_cmd;
      std::string_view linux_cmd;
    };

    constexpr ToolSpec kTools[] = {
        {
            "hb-subset",
            "HarfBuzz variable-font & icon glyph subsetter (used by `reflet assets strip`)",
            "https://github.com/harfbuzz/harfbuzz/releases",
            "choco install harfbuzz  (or place hb-subset.exe in %LOCALAPPDATA%\\reflet\\bin\\)",
            "brew install harfbuzz",
            "Fedora: sudo dnf install harfbuzz-utils | Ubuntu: sudo apt install libharfbuzz-bin | Arch: sudo pacman -S "
            "harfbuzz",
        },
        {
            "shaderc",
            "BGFX offline shader compiler (compiles .sc -> platform bytecode)",
            "https://github.com/reflet-cpp/reflet/releases/tag/tools-latest",
            "Place shaderc.exe in %LOCALAPPDATA%\\reflet\\bin\\ or <reflet_root>/CMake/reflet_tools/shaderc/win32/",
            "Place shaderc in ~/Library/Caches/reflet/bin/ or <reflet_root>/CMake/reflet_tools/shaderc/macos/",
            "Place shaderc in ~/.cache/reflet/bin/ or <reflet_root>/CMake/reflet_tools/shaderc/linux/",
        },
        {
            "msdf-atlas-gen",
            "Offline MTSDF font atlas generator (paired with `reflet font bake-fmts`)",
            "https://github.com/Chlumsky/msdf-atlas-gen/releases",
            "Download release zip and place msdf-atlas-gen.exe in %LOCALAPPDATA%\\reflet\\bin\\",
            "Download/build msdf-atlas-gen and place in ~/Library/Caches/reflet/bin/",
            "Download/build msdf-atlas-gen and place in ~/.cache/reflet/bin/ or /usr/local/bin/",
        },
    };

    std::string_view osInstallCmd(const ToolSpec& spec) noexcept {
#if defined(_WIN32)
      return spec.win_cmd;
#elif defined(__APPLE__)
      return spec.mac_cmd;
#else
      return spec.linux_cmd;
#endif
    }

    bool downloadToolBinary(const CliContext& ctx, std::string_view name, const fs::path& bin_dir) {
      const auto curl = ctx.findTool("curl");
      if (!curl) {
        return false;
      }
      const std::string ext(exeSuffix());
      const std::string asset =
          std::string(name) + "-" + std::string(hostOsName()) + "-" + std::string(hostArchName()) + ext;
      const std::string url = "https://github.com/reflet-cpp/reflet/releases/download/tools-latest/" + asset;

      std::error_code ec;
      fs::create_directories(bin_dir, ec);
      const fs::path dst = bin_dir / (std::string(name) + ext);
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

  }  // namespace

  int runSetupCommand(const CliContext& ctx, std::string_view tool_filter, bool check_only) {
    bool matched_any = false;
    int missing = 0;
    const bool color = enableAnsiColors();
    const fs::path bin_dir = cacheDir() / "reflet" / "bin";
    std::printf("Reflet tool cache directory: %s\n", pathToUtf8(bin_dir).c_str());

    for (const auto& spec : kTools) {
      if (tool_filter != "all" && tool_filter != spec.name) {
        continue;
      }
      matched_any = true;
      if (const auto found = ctx.findTool(spec.name)) {
        std::printf("  %s %.*s: %s\n", statusBadge(CheckStatus::Ok, color), static_cast<int>(spec.name.size()),
                    spec.name.data(), pathToUtf8(*found).c_str());
        continue;
      }

      if (!check_only && downloadToolBinary(ctx, spec.name, bin_dir)) {
        const fs::path installed = bin_dir / (std::string(spec.name) + std::string(exeSuffix()));
        std::printf("  %s %.*s: downloaded -> %s\n", statusBadge(CheckStatus::Ok, color),
                    static_cast<int>(spec.name.size()), spec.name.data(), pathToUtf8(installed).c_str());
        continue;
      }

      ++missing;
      std::printf("  %s %.*s — %.*s\n", statusBadge(CheckStatus::Error, color), static_cast<int>(spec.name.size()),
                  spec.name.data(), static_cast<int>(spec.purpose.size()), spec.purpose.data());
      if (!check_only) {
        const std::string_view cmd = osInstallCmd(spec);
        std::printf("      install (%.*s): %.*s\n", static_cast<int>(hostOsName().size()), hostOsName().data(),
                    static_cast<int>(cmd.size()), cmd.data());
        std::printf("      releases: %.*s\n", static_cast<int>(spec.release_url.size()), spec.release_url.data());
      }
    }

    if (!matched_any) {
      std::fprintf(stderr, "ERROR: Unknown tool '%.*s' (expected hb-subset, shaderc, msdf-atlas-gen, or all).\n",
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

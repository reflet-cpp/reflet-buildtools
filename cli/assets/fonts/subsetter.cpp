#include "cli/assets/fonts/subsetter.h"

#include "cli/platform/paths.h"
#include "cli/platform/process.h"

#include <cstdio>
#include <system_error>
#include <vector>

namespace reflet::cli {

  SubsetterTool findFontSubsetter(const CliContext& ctx) noexcept {
    if (auto hb = ctx.findTool("hb-subset")) {
      return {"hb-subset", std::move(*hb)};
    }
    if (auto pyft = ctx.findTool("pyftsubset")) {
      return {"pyftsubset", std::move(*pyft)};
    }
    return {};
  }

  bool runFontSubsetter(const SubsetterTool& tool,
                        const std::filesystem::path& font_in,
                        const std::filesystem::path& font_out,
                        std::string_view unicodes_csv,
                        std::string_view variations) {
    std::error_code ec;
    if (!font_out.parent_path().empty()) {
      std::filesystem::create_directories(font_out.parent_path(), ec);
    }

    std::vector<std::string> cmd = {
        pathToUtf8(tool.path),
        pathToUtf8(font_in),
        "--output-file=" + pathToUtf8(font_out),
        "--unicodes=" + (unicodes_csv.empty() ? std::string("*") : std::string(unicodes_csv)),
    };
    if (!variations.empty()) {
      std::string v(variations);
      if (tool.kind == "hb-subset") {
        v = replaceAll(v, "..", ":");
        v = replaceAll(v, ",", " ");
      }
      cmd.push_back("--variations=" + v);
    }

    ProcessOptions opts;
    opts.merge_stderr = true;
    const ProcessResult res = runProcess(cmd, opts);
    if (!res.launched || res.exit_code != 0) {
      const std::string_view err_sv = trimView(res.stdout_text);
      std::fprintf(stderr, "ERROR: %s failed (%d): %.*s\n", tool.kind.c_str(), res.exit_code,
                   static_cast<int>(err_sv.size()), err_sv.data());
      return false;
    }
    return true;
  }

  void printSubsetSizeDelta(const char* label, const std::filesystem::path& src, const std::filesystem::path& dst) {
    std::error_code ec1;
    std::error_code ec2;
    const auto before = std::filesystem::file_size(src, ec1);
    const auto after = std::filesystem::file_size(dst, ec2);
    if (ec1 || ec2) {
      return;
    }
    const double pct = before > 0 ? (100.0 * static_cast<double>(before - after) / static_cast<double>(before)) : 0.0;
    std::printf("  [%s] %s -> %s: %.1f KB -> %.1f KB (%.1f%% reduction)\n", label, pathToUtf8(src.filename()).c_str(),
                pathToUtf8(dst.filename()).c_str(), static_cast<double>(before) / 1024.0,
                static_cast<double>(after) / 1024.0, pct);
  }

  void printMissingSubsetterError() {
    std::fprintf(
        stderr,
        "ERROR: Neither hb-subset nor pyftsubset found.\n"
#if defined(_WIN32)
        "Install HarfBuzz: choco install harfbuzz  (or place hb-subset.exe in %%LOCALAPPDATA%%\\reflet\\bin\\)\n"
#elif defined(__APPLE__)
        "Install HarfBuzz: brew install harfbuzz\n"
#else
        "Install HarfBuzz: sudo dnf install harfbuzz-utils | sudo apt install libharfbuzz-bin | sudo pacman -S "
        "harfbuzz\n"
#endif
        "Or run `reflet setup --tool hb-subset`.\n"
        "To proceed with unstripped full fonts instead, pass --allow-unstripped.\n");
  }

}  // namespace reflet::cli

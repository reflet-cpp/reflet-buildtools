#include "commands/font_command.h"

#include "assets/fmts_baker.h"
#include "platform/paths.h"
#include "platform/process.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>

namespace reflet::cli {

  namespace {

    int runGenerator(const std::vector<std::string>& cmd) {
      if (cmd.empty()) {
        std::fprintf(stderr, "ERROR: --generate requires a command to execute.\n");
        return 1;
      }
      ProcessOptions opts;
      opts.merge_stderr = true;
      const ProcessResult res = runProcess(cmd, opts);
      if (!res.launched) {
        std::fprintf(stderr, "ERROR: Failed to launch generator executable: %s\n", cmd[0].c_str());
        return 1;
      }
      if (!res.stdout_text.empty()) {
        std::fwrite(res.stdout_text.data(), 1u, res.stdout_text.size(), stdout);
        if (res.stdout_text.back() != '\n') {
          std::fputc('\n', stdout);
        }
      }
      if (res.exit_code != 0) {
        return res.exit_code;
      }
      const bool has_charset = std::find(cmd.begin(), cmd.end(), "-charset") != cmd.end();
      if (has_charset && generatorOutputHasMissingGlyphs(res.stdout_text)) {
        std::fprintf(stderr,
                     "The font does not cover the requested charset. Choose another face or revise the ranges.\n");
        return 1;
      }
      return 0;
    }

  }  // namespace

  int runFontBakeFmtsCommand(const std::string& bin_path,
                             const std::string& json_path,
                             const std::string& out_path,
                             const std::vector<std::string>& generate_cmd) {
    if (!generate_cmd.empty()) {
      const int rc = runGenerator(generate_cmd);
      if (rc != 0) {
        return rc;
      }
    }

    const auto raw_opt = readAllBytes(std::filesystem::path(bin_path));
    if (!raw_opt) {
      std::fprintf(stderr, "ERROR: Failed to read atlas binary: %s\n", bin_path.c_str());
      return 1;
    }
    const auto json_opt = readAllText(std::filesystem::path(json_path));
    if (!json_opt) {
      std::fprintf(stderr, "ERROR: Failed to read atlas JSON: %s\n", json_path.c_str());
      return 1;
    }

    std::vector<uint8_t> fmts_bytes;
    FmtsBuildStats stats{};
    std::string err;
    if (!encodeFmtsFromMemory(*raw_opt, *json_opt, fmts_bytes, stats, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }

    if (!writeAllBytes(std::filesystem::path(out_path), fmts_bytes)) {
      std::fprintf(stderr, "ERROR: Failed to write output FMTS file: %s\n", out_path.c_str());
      return 1;
    }

    std::printf("wrote %s: %ux%u pxrange=%.6g glyphs=%u px=%zu\n", out_path.c_str(), static_cast<unsigned>(stats.width),
                static_cast<unsigned>(stats.height), static_cast<double>(stats.pxrange),
                static_cast<unsigned>(stats.glyph_count), stats.pixel_bytes);
    return 0;
  }

}  // namespace reflet::cli

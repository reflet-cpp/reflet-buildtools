#include "compiler/font/fmts_baker.h"

#include "compiler/driver/process_runner.h"
#include "compiler/util/fs_util.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fmts/fmts.hpp>
#include <fmts/writer.hpp>
#include <nlohmann/json.hpp>

namespace reflet::compiler {

  namespace {

    namespace fs = std::filesystem;
    using json = nlohmann::json;

    double numOr(const json& obj, const char* key, double fallback) {
      if (!obj.is_object()) {
        return fallback;
      }
      const auto it = obj.find(key);
      if (it == obj.end() || !it->is_number()) {
        return fallback;
      }
      return it->get<double>();
    }

    std::string strOr(const json& obj, const char* key, const char* fallback) {
      if (!obj.is_object()) {
        return fallback;
      }
      const auto it = obj.find(key);
      if (it == obj.end() || !it->is_string()) {
        return fallback;
      }
      return it->get<std::string>();
    }

    bool parseUnsignedAt(std::string_view s, std::size_t& pos, uint64_t& val_out) noexcept {
      if (pos >= s.size() || !std::isdigit(static_cast<unsigned char>(s[pos]))) {
        return false;
      }
      uint64_t v = 0;
      while (pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos]))) {
        v = v * 10u + static_cast<uint64_t>(s[pos] - '0');
        ++pos;
      }
      val_out = v;
      return true;
    }

    int runGenerator(const std::vector<std::string>& cmd) {
      if (cmd.empty()) {
        std::fprintf(stderr, "ERROR: --generate requires a command to execute.\n");
        return 1;
      }
      const ProcessResult res = runProcess(cmd, true);
      if (!res.launch_error.empty()) {
        std::fprintf(stderr, "ERROR: Failed to launch generator executable: %s (%s)\n", cmd[0].c_str(),
                     res.launch_error.c_str());
        return 1;
      }
      const std::string combined = res.stdout_text + res.stderr_text;
      if (!res.stdout_text.empty()) {
        std::fwrite(res.stdout_text.data(), 1u, res.stdout_text.size(), stdout);
        if (res.stdout_text.back() != '\n') {
          std::fputc('\n', stdout);
        }
      }
      if (!res.stderr_text.empty()) {
        std::fwrite(res.stderr_text.data(), 1u, res.stderr_text.size(), stderr);
        if (res.stderr_text.back() != '\n') {
          std::fputc('\n', stderr);
        }
      }
      if (res.exit_code != 0) {
        return res.exit_code;
      }
      const bool has_charset = std::find(cmd.begin(), cmd.end(), "-charset") != cmd.end();
      if (has_charset && generatorOutputHasMissingGlyphs(combined)) {
        std::fprintf(stderr,
                     "The font does not cover the requested charset. Choose another face or revise the ranges.\n");
        return 1;
      }
      return 0;
    }

  }  // namespace

  bool encodeFmtsFromMemory(std::span<const uint8_t> raw_rgba,
                            std::string_view json_text,
                            std::vector<uint8_t>& out_fmts,
                            FmtsBuildStats& stats_out,
                            std::string& err_out) {
    out_fmts.clear();
    stats_out = {};

    json meta;
    try {
      meta = json::parse(json_text.begin(), json_text.end());
    } catch (const json::exception& e) {
      err_out = std::string("invalid atlas JSON: ") + e.what();
      return false;
    }
    if (!meta.is_object()) {
      err_out = "atlas JSON root must be an object";
      return false;
    }

    const auto atlas_it = meta.find("atlas");
    if (atlas_it == meta.end() || !atlas_it->is_object()) {
      err_out = "missing 'atlas' object in metadata JSON";
      return false;
    }
    const json& atlas = *atlas_it;
    const json metrics = meta.contains("metrics") && meta["metrics"].is_object() ? meta["metrics"] : json::object();

    const int64_t w = static_cast<int64_t>(numOr(atlas, "width", 0.0));
    const int64_t h = static_cast<int64_t>(numOr(atlas, "height", 0.0));
    const double pxrange = numOr(atlas, "distanceRange", 4.0);
    const std::string atlas_type = strOr(atlas, "type", "mtsdf");
    if (atlas_type != "mtsdf" || w <= 0 || w > 2048 || h <= 0 || h > 2048 || !std::isfinite(pxrange) ||
        pxrange <= 0.0) {
      err_out = "expected an MTSDF atlas up to 2048 x 2048 with a positive distance range";
      return false;
    }

    const double line_height = numOr(metrics, "lineHeight", 1.2);
    const double raw_em = numOr(metrics, "emSize", 1.0);
    const double em = (raw_em != 0.0 && std::isfinite(raw_em)) ? raw_em : 1.0;
    const double asc_raw = numOr(metrics, "ascender", 0.8);
    const double ascender = asc_raw / em;
    const double descender = std::fabs(numOr(metrics, "descender", -0.2)) / em;
    const double cap_height = numOr(metrics, "capHeight", asc_raw * 0.7) / em;

    const std::size_t pixel_bytes = static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u;
    if (raw_rgba.size() < pixel_bytes) {
      err_out = "atlas.bin too small: " + std::to_string(raw_rgba.size()) + " < " + std::to_string(pixel_bytes);
      return false;
    }

    const auto glyphs_it = meta.find("glyphs");
    if (glyphs_it == meta.end() || !glyphs_it->is_array() || glyphs_it->empty() || glyphs_it->size() > 65535u) {
      err_out = "FMTS v1 requires 1..65535 Unicode glyph records";
      return false;
    }

    std::vector<const json*> sorted_json;
    sorted_json.reserve(glyphs_it->size());
    for (const auto& g : *glyphs_it) {
      if (!g.is_object() || !g.contains("unicode") || !g["unicode"].is_number_integer()) {
        err_out = "FMTS v1 requires 1..65535 Unicode glyph records";
        return false;
      }
      sorted_json.push_back(&g);
    }
    std::sort(sorted_json.begin(), sorted_json.end(), [](const json* a, const json* b) {
      return (*a)["unicode"].get<int64_t>() < (*b)["unicode"].get<int64_t>();
    });

    const double wf = static_cast<double>(w);
    const double hf = static_cast<double>(h);
    std::vector<fmts::GlyphMetric> glyph_metrics;
    glyph_metrics.reserve(sorted_json.size());
    for (const json* g : sorted_json) {
      fmts::GlyphMetric m{};
      m.code_point = static_cast<uint32_t>((*g)["unicode"].get<int64_t>());
      m.advance = static_cast<float>(numOr(*g, "advance", 0.0) / em);

      const auto pb_it = g->find("planeBounds");
      const auto ab_it = g->find("atlasBounds");
      if (pb_it != g->end() && pb_it->is_object() && ab_it != g->end() && ab_it->is_object()) {
        const double left = numOr(*pb_it, "left", 0.0) / em;
        const double bottom = numOr(*pb_it, "bottom", 0.0) / em;
        const double right = numOr(*pb_it, "right", 0.0) / em;
        const double top = numOr(*pb_it, "top", 0.0) / em;
        m.width = static_cast<float>(right - left);
        m.height = static_cast<float>(top - bottom);
        m.bearing_x = static_cast<float>(left);
        m.bearing_y = static_cast<float>(top);

        const double al = numOr(*ab_it, "left", 0.0);
        const double ar = numOr(*ab_it, "right", 0.0);
        const double abot = numOr(*ab_it, "bottom", 0.0);
        const double at = numOr(*ab_it, "top", 0.0);
        m.uv[0] = static_cast<float>(al / wf);
        m.uv[2] = static_cast<float>(ar / wf);
        const double v_top = 1.0 - at / hf;
        const double v_bot = 1.0 - abot / hf;
        m.uv[1] = static_cast<float>(std::min(v_top, v_bot));
        m.uv[3] = static_cast<float>(std::max(v_top, v_bot));
      }
      glyph_metrics.push_back(m);
    }

    // Flip bottom-origin atlas rows into top-origin RGBA8 layout expected by `.fmts` v1.
    std::vector<uint8_t> pixels;
    pixels.reserve(pixel_bytes);
    const std::string y_origin = strOr(atlas, "yOrigin", "bottom");
    const std::size_t row_bytes = static_cast<std::size_t>(w) * 4u;
    if (y_origin == "bottom") {
      for (int64_t i = 0; i < h; ++i) {
        const std::size_t src_row = static_cast<std::size_t>(h - 1 - i) * row_bytes;
        pixels.insert(pixels.end(), raw_rgba.data() + src_row, raw_rgba.data() + src_row + row_bytes);
      }
    } else {
      pixels.assign(raw_rgba.data(), raw_rgba.data() + pixel_bytes);
    }

    fmts::Header hdr{};
    hdr.magic = fmts::kMagic;
    hdr.version = fmts::kVersion;
    hdr.flags = 0u;
    hdr.atlas_width = static_cast<uint16_t>(w);
    hdr.atlas_height = static_cast<uint16_t>(h);
    hdr.px_range = static_cast<float>(pxrange);
    hdr.line_height_em = static_cast<float>(line_height);
    hdr.ascent_em = static_cast<float>(ascender);
    hdr.descent_em = static_cast<float>(descender);
    hdr.cap_height_em = static_cast<float>(cap_height);
    hdr.glyph_count = static_cast<uint32_t>(glyph_metrics.size());
    hdr.reserved = 0u;

    out_fmts = fmts::serialize(hdr, glyph_metrics, pixels);
    if (out_fmts.empty()) {
      err_out = "fmts::serialize failed for atlas dimensions/payload";
      return false;
    }

    stats_out.width = hdr.atlas_width;
    stats_out.height = hdr.atlas_height;
    stats_out.pxrange = hdr.px_range;
    stats_out.glyph_count = hdr.glyph_count;
    stats_out.pixel_bytes = pixel_bytes;
    return true;
  }

  bool generatorOutputHasMissingGlyphs(std::string_view text) {
    constexpr std::string_view kPrefix = "Loaded geometry of ";
    constexpr std::string_view kMid = " out of ";
    constexpr std::string_view kSuffix = " glyphs";
    std::size_t pos = 0;
    while ((pos = text.find(kPrefix, pos)) != std::string_view::npos) {
      std::size_t p = pos + kPrefix.size();
      uint64_t got = 0;
      uint64_t total = 0;
      if (parseUnsignedAt(text, p, got) && text.substr(p, kMid.size()) == kMid) {
        p += kMid.size();
        if (parseUnsignedAt(text, p, total) && text.substr(p, kSuffix.size()) == kSuffix && got != total) {
          return true;
        }
      }
      pos += kPrefix.size();
    }

    const std::string lower = toLowerAscii(text);
    constexpr std::string_view kMiss = "missing ";
    pos = 0;
    while ((pos = lower.find(kMiss, pos)) != std::string_view::npos) {
      std::size_t p = pos + kMiss.size();
      if (p < lower.size() && lower[p] >= '1' && lower[p] <= '9') {
        uint64_t n = 0;
        if (parseUnsignedAt(lower, p, n) && lower.substr(p, 10u) == " codepoint") {
          return true;
        }
      }
      pos += kMiss.size();
    }
    return false;
  }

  int runFmtsBakeCommand(const std::string& bin_path,
                         const std::string& json_path,
                         const std::string& out_path,
                         const std::vector<std::string>& generate_cmd) {
    if (!generate_cmd.empty()) {
      const int rc = runGenerator(generate_cmd);
      if (rc != 0) {
        return rc;
      }
    }

    std::vector<uint8_t> raw_rgba;
    std::string io_err;
    if (!readFileBytes(fs::path(bin_path), raw_rgba, &io_err)) {
      std::fprintf(stderr, "ERROR: Failed to read atlas binary: %s\n", bin_path.c_str());
      return 1;
    }
    std::string json_text;
    if (!readTextFile(fs::path(json_path), json_text, &io_err)) {
      std::fprintf(stderr, "ERROR: Failed to read atlas JSON: %s\n", json_path.c_str());
      return 1;
    }

    std::vector<uint8_t> fmts_bytes;
    FmtsBuildStats stats{};
    std::string err;
    if (!encodeFmtsFromMemory(raw_rgba, json_text, fmts_bytes, stats, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }

    if (!writeFileAtomic(fs::path(out_path), fmts_bytes, &io_err)) {
      std::fprintf(stderr, "ERROR: Failed to write output FMTS file: %s (%s)\n", out_path.c_str(), io_err.c_str());
      return 1;
    }

    std::printf("wrote %s: %ux%u pxrange=%.6g glyphs=%u px=%zu\n", out_path.c_str(), static_cast<unsigned>(stats.width),
                static_cast<unsigned>(stats.height), static_cast<double>(stats.pxrange),
                static_cast<unsigned>(stats.glyph_count), stats.pixel_bytes);
    return 0;
  }

}  // namespace reflet::compiler

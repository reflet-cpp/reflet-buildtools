#include "assets/icon_generator.h"

#include "platform/paths.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wunused-function"
#endif

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string_view>
#include <system_error>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;

    struct ImageRgba {
      int width{0};
      int height{0};
      std::vector<uint8_t> pixels{};  // width * height * 4
    };

    bool parseHexColor(std::string_view hex, uint8_t& r, uint8_t& g, uint8_t& b) noexcept {
      if (!hex.empty() && hex.front() == '#') {
        hex.remove_prefix(1u);
      }
      if (hex.size() != 6u && hex.size() != 8u) {
        return false;
      }
      auto nibble = [](char ch) noexcept -> int {
        if (ch >= '0' && ch <= '9') {
          return ch - '0';
        }
        if (ch >= 'a' && ch <= 'f') {
          return 10 + (ch - 'a');
        }
        if (ch >= 'A' && ch <= 'F') {
          return 10 + (ch - 'A');
        }
        return -1;
      };
      auto byte = [&](std::size_t off, uint8_t& out) noexcept {
        const int hi = nibble(hex[off]);
        const int lo = nibble(hex[off + 1u]);
        if (hi < 0 || lo < 0) {
          return false;
        }
        out = static_cast<uint8_t>((hi << 4) | lo);
        return true;
      };
      return byte(0u, r) && byte(2u, g) && byte(4u, b);
    }

    bool loadRgbaPng(const fs::path& path, ImageRgba& out, std::string& err_out) {
      int w = 0;
      int h = 0;
      int channels = 0;
      const std::string pstr = pathToUtf8(path);
      unsigned char* data = stbi_load(pstr.c_str(), &w, &h, &channels, 4);
      if (!data || w <= 0 || h <= 0) {
        const char* reason = stbi_failure_reason();
        err_out = "Failed to decode source image '" + pstr + "': " + (reason ? reason : "unknown error");
        if (data) {
          stbi_image_free(data);
        }
        return false;
      }
      out.width = w;
      out.height = h;
      out.pixels.assign(data, data + static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u);
      stbi_image_free(data);
      return true;
    }

    // High-quality area-averaging resampler (handles both downscaling and upscaling without aliasing).
    ImageRgba resizeRgba(const ImageRgba& src, int dst_w, int dst_h) {
      ImageRgba dst;
      dst.width = dst_w;
      dst.height = dst_h;
      dst.pixels.assign(static_cast<std::size_t>(dst_w) * static_cast<std::size_t>(dst_h) * 4u, 0u);

      if (src.width <= 0 || src.height <= 0 || dst_w <= 0 || dst_h <= 0) {
        return dst;
      }

      const double sx = static_cast<double>(src.width) / static_cast<double>(dst_w);
      const double sy = static_cast<double>(src.height) / static_cast<double>(dst_h);

      if (dst_w <= src.width && dst_h <= src.height) {
        for (int dy = 0; dy < dst_h; ++dy) {
          const double y0 = dy * sy;
          const double y1 = (dy + 1) * sy;
          const int iy0 = std::max(0, static_cast<int>(std::floor(y0)));
          const int iy1 = std::min(src.height - 1, static_cast<int>(std::ceil(y1)) - 1);

          for (int dx = 0; dx < dst_w; ++dx) {
            const double x0 = dx * sx;
            const double x1 = (dx + 1) * sx;
            const int ix0 = std::max(0, static_cast<int>(std::floor(x0)));
            const int ix1 = std::min(src.width - 1, static_cast<int>(std::ceil(x1)) - 1);

            double sum_r = 0.0;
            double sum_g = 0.0;
            double sum_b = 0.0;
            double sum_a = 0.0;
            double total_w = 0.0;

            for (int iy = iy0; iy <= iy1; ++iy) {
              const double wy = std::min(y1, static_cast<double>(iy + 1)) - std::max(y0, static_cast<double>(iy));
              if (wy <= 0.0) {
                continue;
              }
              for (int ix = ix0; ix <= ix1; ++ix) {
                const double wx = std::min(x1, static_cast<double>(ix + 1)) - std::max(x0, static_cast<double>(ix));
                if (wx <= 0.0) {
                  continue;
                }
                const double w = wx * wy;
                const std::size_t si = (static_cast<std::size_t>(iy) * static_cast<std::size_t>(src.width) +
                                        static_cast<std::size_t>(ix)) *
                                       4u;
                const double a = static_cast<double>(src.pixels[si + 3u]) / 255.0;
                sum_r += static_cast<double>(src.pixels[si + 0u]) * a * w;
                sum_g += static_cast<double>(src.pixels[si + 1u]) * a * w;
                sum_b += static_cast<double>(src.pixels[si + 2u]) * a * w;
                sum_a += a * w;
                total_w += w;
              }
            }

            const std::size_t di =
                (static_cast<std::size_t>(dy) * static_cast<std::size_t>(dst_w) + static_cast<std::size_t>(dx)) * 4u;
            if (sum_a > 1e-6 && total_w > 0.0) {
              dst.pixels[di + 0u] = static_cast<uint8_t>(std::clamp(std::lround(sum_r / sum_a), 0L, 255L));
              dst.pixels[di + 1u] = static_cast<uint8_t>(std::clamp(std::lround(sum_g / sum_a), 0L, 255L));
              dst.pixels[di + 2u] = static_cast<uint8_t>(std::clamp(std::lround(sum_b / sum_a), 0L, 255L));
              dst.pixels[di + 3u] = static_cast<uint8_t>(std::clamp(std::lround((sum_a / total_w) * 255.0), 0L, 255L));
            }
          }
        }
        return dst;
      }

      // Bilinear sampling when upscaling (or mixed axis).
      for (int dy = 0; dy < dst_h; ++dy) {
        const double fy = std::clamp((dy + 0.5) * sy - 0.5, 0.0, static_cast<double>(src.height - 1));
        const int y0 = static_cast<int>(std::floor(fy));
        const int y1 = std::min(y0 + 1, src.height - 1);
        const double ty = fy - y0;
        for (int dx = 0; dx < dst_w; ++dx) {
          const double fx = std::clamp((dx + 0.5) * sx - 0.5, 0.0, static_cast<double>(src.width - 1));
          const int x0 = static_cast<int>(std::floor(fx));
          const int x1 = std::min(x0 + 1, src.width - 1);
          const double tx = fx - x0;

          auto sample = [&](int x, int y, int c) -> double {
            return static_cast<double>(src.pixels[(static_cast<std::size_t>(y) * static_cast<std::size_t>(src.width) +
                                                   static_cast<std::size_t>(x)) *
                                                      4u +
                                                  static_cast<std::size_t>(c)]);
          };

          const std::size_t di =
              (static_cast<std::size_t>(dy) * static_cast<std::size_t>(dst_w) + static_cast<std::size_t>(dx)) * 4u;
          for (int c = 0; c < 4; ++c) {
            const double top = sample(x0, y0, c) * (1.0 - tx) + sample(x1, y0, c) * tx;
            const double bot = sample(x0, y1, c) * (1.0 - tx) + sample(x1, y1, c) * tx;
            dst.pixels[di + static_cast<std::size_t>(c)] =
                static_cast<uint8_t>(std::clamp(std::lround(top * (1.0 - ty) + bot * ty), 0L, 255L));
          }
        }
      }
      return dst;
    }

    ImageRgba applyRoundMask(ImageRgba img) {
      const double cx = (img.width - 1) * 0.5;
      const double cy = (img.height - 1) * 0.5;
      const double radius = std::min(img.width, img.height) * 0.5;
      for (int y = 0; y < img.height; ++y) {
        for (int x = 0; x < img.width; ++x) {
          const double dist = std::hypot(static_cast<double>(x) - cx, static_cast<double>(y) - cy);
          const double cov = std::clamp(radius - dist + 0.5, 0.0, 1.0);
          const std::size_t idx =
              (static_cast<std::size_t>(y) * static_cast<std::size_t>(img.width) + static_cast<std::size_t>(x)) * 4u +
              3u;
          img.pixels[idx] = static_cast<uint8_t>(std::lround(static_cast<double>(img.pixels[idx]) * cov));
        }
      }
      return img;
    }

    ImageRgba centerInSafeZone(const ImageRgba& src, int canvas_size, double scale_fraction) {
      ImageRgba canvas;
      canvas.width = canvas_size;
      canvas.height = canvas_size;
      canvas.pixels.assign(static_cast<std::size_t>(canvas_size) * static_cast<std::size_t>(canvas_size) * 4u, 0u);
      const int inner = std::max(1, static_cast<int>(std::lround(canvas_size * scale_fraction)));
      const ImageRgba scaled = resizeRgba(src, inner, inner);
      const int ox = (canvas_size - inner) / 2;
      const int oy = (canvas_size - inner) / 2;
      for (int y = 0; y < inner; ++y) {
        const std::size_t src_off = static_cast<std::size_t>(y) * static_cast<std::size_t>(inner) * 4u;
        const std::size_t dst_off =
            (static_cast<std::size_t>(oy + y) * static_cast<std::size_t>(canvas_size) + static_cast<std::size_t>(ox)) *
            4u;
        std::memcpy(canvas.pixels.data() + dst_off, scaled.pixels.data() + src_off,
                    static_cast<std::size_t>(inner) * 4u);
      }
      return canvas;
    }

    ImageRgba toWhiteSilhouette(ImageRgba img) {
      for (std::size_t i = 0u; i + 3u < img.pixels.size(); i += 4u) {
        img.pixels[i + 0u] = 255u;
        img.pixels[i + 1u] = 255u;
        img.pixels[i + 2u] = 255u;
      }
      return img;
    }

    void pngWriteCallback(void* context, void* data, int size) {
      if (!context || !data || size <= 0) {
        return;
      }
      auto* vec = static_cast<std::vector<uint8_t>*>(context);
      const auto* bytes = static_cast<const uint8_t*>(data);
      vec->insert(vec->end(), bytes, bytes + size);
    }

    std::vector<uint8_t> encodePngBytes(const ImageRgba& img) {
      std::vector<uint8_t> bytes;
      bytes.reserve(static_cast<std::size_t>(img.width) * static_cast<std::size_t>(img.height));
      stbi_write_png_to_func(&pngWriteCallback, &bytes, img.width, img.height, 4, img.pixels.data(), img.width * 4);
      return bytes;
    }

    bool writeBytes(const fs::path& project_dir,
                    const fs::path& path,
                    const std::vector<uint8_t>& bytes,
                    IconGenResult& result,
                    std::string& err_out) {
      std::error_code ec;
      fs::create_directories(path.parent_path(), ec);
      std::ofstream out(path, std::ios::binary | std::ios::trunc);
      if (!out) {
        err_out = "Failed to open output file: " + pathToUtf8(path);
        return false;
      }
      out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
      if (!out) {
        err_out = "Failed to write output file: " + pathToUtf8(path);
        return false;
      }
      ec.clear();
      const fs::path rel = fs::relative(path, project_dir, ec);
      result.generated_files.push_back(ec ? pathToUtf8(path) : pathToUtf8(rel));
      return true;
    }

    bool writeText(const fs::path& project_dir,
                   const fs::path& path,
                   std::string_view text,
                   IconGenResult& result,
                   std::string& err_out) {
      std::vector<uint8_t> bytes(text.begin(), text.end());
      return writeBytes(project_dir, path, bytes, result, err_out);
    }

    void appendLe16(std::vector<uint8_t>& out, uint16_t v) {
      out.push_back(static_cast<uint8_t>(v & 0xFFu));
      out.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
    }

    void appendLe32(std::vector<uint8_t>& out, uint32_t v) {
      out.push_back(static_cast<uint8_t>(v & 0xFFu));
      out.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
      out.push_back(static_cast<uint8_t>((v >> 16u) & 0xFFu));
      out.push_back(static_cast<uint8_t>((v >> 24u) & 0xFFu));
    }

    void appendBe32(std::vector<uint8_t>& out, uint32_t v) {
      out.push_back(static_cast<uint8_t>((v >> 24u) & 0xFFu));
      out.push_back(static_cast<uint8_t>((v >> 16u) & 0xFFu));
      out.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
      out.push_back(static_cast<uint8_t>(v & 0xFFu));
    }

    std::vector<uint8_t> buildIcoContainer(const ImageRgba& src, const std::vector<int>& sizes) {
      std::vector<std::vector<uint8_t>> chunks;
      chunks.reserve(sizes.size());
      for (const int sz : sizes) {
        chunks.push_back(encodePngBytes(resizeRgba(src, sz, sz)));
      }

      std::vector<uint8_t> ico;
      // ICONDIR header (6 bytes)
      appendLe16(ico, 0u);
      appendLe16(ico, 1u);
      appendLe16(ico, static_cast<uint16_t>(sizes.size()));

      uint32_t offset = static_cast<uint32_t>(6u + sizes.size() * 16u);
      for (std::size_t i = 0u; i < sizes.size(); ++i) {
        const uint8_t dim = (sizes[i] >= 256) ? 0u : static_cast<uint8_t>(sizes[i]);
        ico.push_back(dim);   // width
        ico.push_back(dim);   // height
        ico.push_back(0u);    // palette count
        ico.push_back(0u);    // reserved
        appendLe16(ico, 1u);  // color planes
        appendLe16(ico, 32u);
        appendLe32(ico, static_cast<uint32_t>(chunks[i].size()));
        appendLe32(ico, offset);
        offset += static_cast<uint32_t>(chunks[i].size());
      }
      for (const auto& c : chunks) {
        ico.insert(ico.end(), c.begin(), c.end());
      }
      return ico;
    }

    std::vector<uint8_t> buildIcnsContainer(const ImageRgba& src) {
      struct IcnsEntry {
        const char type[5];
        int size;
      };
      constexpr std::array<IcnsEntry, 7> kEntries = {{
          {"icp4", 16},
          {"icp5", 32},
          {"icp6", 64},
          {"ic07", 128},
          {"ic08", 256},
          {"ic09", 512},
          {"ic10", 1024},
      }};

      std::vector<uint8_t> body;
      for (const auto& e : kEntries) {
        const std::vector<uint8_t> png = encodePngBytes(resizeRgba(src, e.size, e.size));
        body.insert(body.end(), e.type, e.type + 4);
        appendBe32(body, static_cast<uint32_t>(8u + png.size()));
        body.insert(body.end(), png.begin(), png.end());
      }

      std::vector<uint8_t> icns;
      icns.reserve(8u + body.size());
      icns.insert(icns.end(), {'i', 'c', 'n', 's'});
      appendBe32(icns, static_cast<uint32_t>(8u + body.size()));
      icns.insert(icns.end(), body.begin(), body.end());
      return icns;
    }

    bool hasPlatform(const std::vector<std::string>& list, std::string_view p) {
      if (list.empty()) {
        return true;
      }
      return std::find(list.begin(), list.end(), p) != list.end();
    }

    bool shouldEmitPlatform(const IconGenOptions& opts, std::string_view p, const fs::path& folder) {
      if (!opts.platforms.empty()) {
        return hasPlatform(opts.platforms, p);
      }
      std::error_code ec;
      return fs::is_directory(opts.project_dir / folder, ec) && !ec;
    }

  }  // namespace

  bool generateAppIcons(const IconGenOptions& opts, IconGenResult& result, std::string& err_out) {
    result.generated_files.clear();
    if (opts.source_png.empty()) {
      err_out = "Icon source image path is empty.";
      return false;
    }

    uint8_t bg_r = 0x1E;
    uint8_t bg_g = 0x29;
    uint8_t bg_b = 0x3B;
    std::string bg_hex = opts.background_hex.empty() ? "#1E293B" : opts.background_hex;
    if (!parseHexColor(bg_hex, bg_r, bg_g, bg_b)) {
      err_out = "Invalid background hex color '" + bg_hex + "' (expected #RRGGBB).";
      return false;
    }
    if (bg_hex.front() != '#') {
      bg_hex = "#" + bg_hex;
    }

    ImageRgba src;
    if (!loadRgbaPng(opts.source_png, src, err_out)) {
      return false;
    }

    ImageRgba mono_src;
    if (!opts.monochrome_png.empty()) {
      if (!loadRgbaPng(opts.monochrome_png, mono_src, err_out)) {
        return false;
      }
    }

    // Android
    if (shouldEmitPlatform(opts, "android", "android")) {
      const fs::path res = opts.project_dir / "android" / "app" / "src" / "main" / "res";
      struct DensitySpec {
        const char* dir;
        int px;
      };
      constexpr std::array<DensitySpec, 5> kDensities = {{
          {"mipmap-mdpi", 48},
          {"mipmap-hdpi", 72},
          {"mipmap-xhdpi", 96},
          {"mipmap-xxhdpi", 144},
          {"mipmap-xxxhdpi", 192},
      }};
      for (const auto& d : kDensities) {
        const ImageRgba square = resizeRgba(src, d.px, d.px);
        const ImageRgba round = applyRoundMask(square);
        if (!writeBytes(opts.project_dir, res / d.dir / "ic_launcher.png", encodePngBytes(square), result, err_out) ||
            !writeBytes(opts.project_dir, res / d.dir / "ic_launcher_round.png", encodePngBytes(round), result,
                        err_out)) {
          return false;
        }
      }

      // Adaptive icon layers (API 26+, 108dp => 432x432px at xxxhdpi; safe zone is ~66%).
      const ImageRgba fg = centerInSafeZone(src, 432, 0.66);
      const ImageRgba mono = mono_src.pixels.empty() ? toWhiteSilhouette(fg) : centerInSafeZone(mono_src, 432, 0.66);
      if (!writeBytes(opts.project_dir, res / "drawable" / "ic_launcher_foreground.png", encodePngBytes(fg), result,
                      err_out) ||
          !writeBytes(opts.project_dir, res / "drawable" / "ic_launcher_monochrome.png", encodePngBytes(mono), result,
                      err_out)) {
        return false;
      }

      const std::string bg_xml =
          "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
          "<resources>\n"
          "  <color name=\"ic_launcher_background\">" +
          bg_hex +
          "</color>\n"
          "</resources>\n";
      const std::string adaptive_xml =
          "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
          "<adaptive-icon xmlns:android=\"http://schemas.android.com/apk/res/android\">\n"
          "  <background android:drawable=\"@color/ic_launcher_background\" />\n"
          "  <foreground android:drawable=\"@drawable/ic_launcher_foreground\" />\n"
          "  <monochrome android:drawable=\"@drawable/ic_launcher_monochrome\" />\n"
          "</adaptive-icon>\n";
      if (!writeText(opts.project_dir, res / "values" / "ic_launcher_background.xml", bg_xml, result, err_out) ||
          !writeText(opts.project_dir, res / "mipmap-anydpi-v26" / "ic_launcher.xml", adaptive_xml, result, err_out) ||
          !writeText(opts.project_dir, res / "mipmap-anydpi-v26" / "ic_launcher_round.xml", adaptive_xml, result,
                     err_out)) {
        return false;
      }
    }

    // Windows multi-size .ico
    if (shouldEmitPlatform(opts, "windows", "windows")) {
      const std::vector<uint8_t> ico = buildIcoContainer(src, {16, 24, 32, 48, 64, 128, 256});
      if (!writeBytes(opts.project_dir, opts.project_dir / "windows" / "app.ico", ico, result, err_out)) {
        return false;
      }
    }

    // macOS .icns
    if (shouldEmitPlatform(opts, "macos", "macos")) {
      const std::vector<uint8_t> icns = buildIcnsContainer(src);
      if (!writeBytes(opts.project_dir, opts.project_dir / "macos" / "AppIcon.icns", icns, result, err_out)) {
        return false;
      }
    }

    // Linux hicolor PNGs
    if (shouldEmitPlatform(opts, "linux", "linux")) {
      const std::string slug = opts.slug.empty() ? "reflet_app" : opts.slug;
      for (const int sz : {48, 128, 256, 512}) {
        const std::string bucket = std::to_string(sz) + "x" + std::to_string(sz);
        const fs::path dst = opts.project_dir / "linux" / "icons" / "hicolor" / bucket / "apps" / (slug + ".png");
        if (!writeBytes(opts.project_dir, dst, encodePngBytes(resizeRgba(src, sz, sz)), result, err_out)) {
          return false;
        }
      }
    }

    // Web PWA icons + manifest.webmanifest
    if (shouldEmitPlatform(opts, "web", "web")) {
      const fs::path web = opts.project_dir / "web";
      const std::vector<uint8_t> fav = buildIcoContainer(src, {16, 32});
      if (!writeBytes(opts.project_dir, web / "favicon.ico", fav, result, err_out) ||
          !writeBytes(opts.project_dir, web / "apple-touch-icon.png", encodePngBytes(resizeRgba(src, 180, 180)), result,
                      err_out) ||
          !writeBytes(opts.project_dir, web / "icon-192.png", encodePngBytes(resizeRgba(src, 192, 192)), result,
                      err_out) ||
          !writeBytes(opts.project_dir, web / "icon-512.png", encodePngBytes(resizeRgba(src, 512, 512)), result,
                      err_out)) {
        return false;
      }
      nlohmann::json manifest = {
          {"name", opts.app_name},
          {"short_name", opts.app_name},
          {"start_url", "./"},
          {"display", "standalone"},
          {"background_color", bg_hex},
          {"theme_color", opts.theme_color.empty() ? bg_hex : opts.theme_color},
          {"icons", nlohmann::json::array({
                        {{"src", "icon-192.png"}, {"sizes", "192x192"}, {"type", "image/png"}},
                        {{"src", "icon-512.png"}, {"sizes", "512x512"}, {"type", "image/png"}},
                    })},
      };
      if (!writeText(opts.project_dir, web / "manifest.webmanifest", manifest.dump(2) + "\n", result, err_out)) {
        return false;
      }
    }

    return true;
  }

}  // namespace reflet::cli

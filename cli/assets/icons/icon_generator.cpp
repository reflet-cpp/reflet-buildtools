#include "cli/assets/icons/icon_generator.h"

#include "cli/platform/paths.h"
#include "embedded_icons.h"

#if defined(_MSC_VER)
#pragma warning(push, 0)
#elif defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wpedantic"
#if defined(__clang__)
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#else
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#endif

#include <stb_image.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#define NANOSVG_IMPLEMENTATION
#include <nanosvg.h>

#define NANOSVGRAST_IMPLEMENTATION
#include <nanosvgrast.h>

#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <limits>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <vector>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;

    struct ImageRgba {
      int width{0};
      int height{0};
      std::vector<uint8_t> pixels{};  // width * height * 4
    };

    std::string toLowerCopy(std::string_view s) {
      std::string out(s);
      std::transform(out.begin(), out.end(), out.begin(),
                     [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      return out;
    }

    bool isSvgPath(const fs::path& p) {
      return toLowerCopy(pathToUtf8(p.extension())) == ".svg";
    }

    bool parseHexColorRgba(std::string_view hex, uint8_t& r, uint8_t& g, uint8_t& b, uint8_t& a) noexcept {
      if (!hex.empty() && hex.front() == '#') {
        hex.remove_prefix(1u);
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
      if (hex.size() == 3u) {
        const int r0 = nibble(hex[0]);
        const int g0 = nibble(hex[1]);
        const int b0 = nibble(hex[2]);
        if (r0 < 0 || g0 < 0 || b0 < 0) {
          return false;
        }
        r = static_cast<uint8_t>((r0 << 4) | r0);
        g = static_cast<uint8_t>((g0 << 4) | g0);
        b = static_cast<uint8_t>((b0 << 4) | b0);
        a = 255u;
        return true;
      }
      if (hex.size() != 6u && hex.size() != 8u) {
        return false;
      }
      auto byte = [&](std::size_t off, uint8_t& out) noexcept {
        const int hi = nibble(hex[off]);
        const int lo = nibble(hex[off + 1u]);
        if (hi < 0 || lo < 0) {
          return false;
        }
        out = static_cast<uint8_t>((hi << 4) | lo);
        return true;
      };
      a = 255u;
      if (!byte(0u, r) || !byte(2u, g) || !byte(4u, b)) {
        return false;
      }
      if (hex.size() == 8u && !byte(6u, a)) {
        return false;
      }
      return true;
    }

    bool parseHexColor(std::string_view hex, uint8_t& r, uint8_t& g, uint8_t& b) noexcept {
      uint8_t a = 255u;
      return parseHexColorRgba(hex, r, g, b, a);
    }

    std::string normalizeHex6(uint8_t r, uint8_t g, uint8_t b) {
      char buf[16];
      std::snprintf(buf, sizeof(buf), "#%02X%02X%02X", static_cast<unsigned>(r), static_cast<unsigned>(g),
                    static_cast<unsigned>(b));
      return std::string(buf);
    }

    bool parseSvgColorToAndroidHex(std::string_view raw, std::string& out_hex, bool& is_none) {
      raw = trimView(raw);
      is_none = false;
      if (raw.empty()) {
        return false;
      }
      const std::string lower = toLowerCopy(raw);
      if (lower == "none" || lower == "transparent") {
        is_none = true;
        return true;
      }
      if (lower == "white") {
        out_hex = "#FFFFFF";
        return true;
      }
      if (lower == "black") {
        out_hex = "#000000";
        return true;
      }
      if (lower == "red") {
        out_hex = "#FF0000";
        return true;
      }
      if (lower == "green") {
        out_hex = "#008000";
        return true;
      }
      if (lower == "blue") {
        out_hex = "#0000FF";
        return true;
      }
      if (raw.front() == '#') {
        uint8_t r = 0;
        uint8_t g = 0;
        uint8_t b = 0;
        uint8_t a = 255;
        if (!parseHexColorRgba(raw, r, g, b, a)) {
          return false;
        }
        char buf[16];
        if (a == 255u) {
          std::snprintf(buf, sizeof(buf), "#%02X%02X%02X", static_cast<unsigned>(r), static_cast<unsigned>(g),
                        static_cast<unsigned>(b));
        } else {
          std::snprintf(buf, sizeof(buf), "#%02X%02X%02X%02X", static_cast<unsigned>(a), static_cast<unsigned>(r),
                        static_cast<unsigned>(g), static_cast<unsigned>(b));
        }
        out_hex = buf;
        return true;
      }
      return false;
    }

    std::string fmtFloat(double v) {
      if (std::fabs(v) < 1e-6) {
        return "0";
      }
      std::ostringstream oss;
      oss.imbue(std::locale::classic());
      oss << std::fixed << std::setprecision(4) << v;
      std::string s = oss.str();
      if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') {
          s.pop_back();
        }
        if (!s.empty() && s.back() == '.') {
          s.pop_back();
        }
      }
      return s;
    }

    bool parseNumber(std::string_view s, double& out) {
      s = trimView(s);
      if (s.empty()) {
        return false;
      }
      // Strip common SVG unit suffixes (`px`, `dp`, `pt`).
      if (s.size() > 2u) {
        const std::string tail = toLowerCopy(s.substr(s.size() - 2u));
        if (tail == "px" || tail == "dp" || tail == "pt") {
          s.remove_suffix(2u);
        }
      }
      const std::string tmp(s);
      char* end = nullptr;
      const double v = std::strtod(tmp.c_str(), &end);
      if (end == tmp.c_str() || !std::isfinite(v)) {
        return false;
      }
      while (*end != '\0' && std::isspace(static_cast<unsigned char>(*end))) {
        ++end;
      }
      if (*end != '\0') {
        return false;
      }
      out = v;
      return true;
    }

    std::string xmlEscapeAttr(std::string_view s) {
      std::string out;
      out.reserve(s.size());
      for (const char ch : s) {
        switch (ch) {
          case '&':
            out += "&amp;";
            break;
          case '"':
            out += "&quot;";
            break;
          case '<':
            out += "&lt;";
            break;
          case '>':
            out += "&gt;";
            break;
          default:
            out.push_back(ch);
            break;
        }
      }
      return out;
    }

    // -------------------------------------------------------------------------
    // Lightweight SVG -> Android VectorDrawable converter (simple geometric SVGs)
    // -------------------------------------------------------------------------

    struct SvgAttrMap {
      std::unordered_map<std::string, std::string> kv{};

      std::string_view get(const char* key) const {
        const auto it = kv.find(key);
        return (it == kv.end()) ? std::string_view{} : std::string_view(it->second);
      }

      bool has(const char* key) const {
        return kv.find(key) != kv.end();
      }
    };

    struct VectorStyleState {
      std::string fill{"#000000"};
      bool fill_none{false};
      std::string stroke{};
      bool stroke_none{true};
      std::string stroke_width{};
      std::string stroke_linecap{};
      std::string stroke_linejoin{};
      std::string fill_rule{};
      std::string fill_opacity{};
      std::string stroke_opacity{};
    };

    void skipWs(std::string_view s, std::size_t& pos) {
      while (pos < s.size() && std::isspace(static_cast<unsigned char>(s[pos]))) {
        ++pos;
      }
    }

    bool parseSvgAttributes(std::string_view s, std::size_t& pos, SvgAttrMap& attrs) {
      attrs.kv.clear();
      while (pos < s.size()) {
        skipWs(s, pos);
        if (pos >= s.size() || s[pos] == '>' || s[pos] == '/') {
          return true;
        }
        const std::size_t name_start = pos;
        while (pos < s.size() && !std::isspace(static_cast<unsigned char>(s[pos])) && s[pos] != '=' && s[pos] != '>' &&
               s[pos] != '/') {
          ++pos;
        }
        if (pos == name_start) {
          return false;
        }
        const std::string name = toLowerCopy(s.substr(name_start, pos - name_start));
        skipWs(s, pos);
        if (pos >= s.size() || s[pos] != '=') {
          return false;
        }
        ++pos;
        skipWs(s, pos);
        if (pos >= s.size() || (s[pos] != '"' && s[pos] != '\'')) {
          return false;
        }
        const char quote = s[pos++];
        const std::size_t val_start = pos;
        while (pos < s.size() && s[pos] != quote) {
          ++pos;
        }
        if (pos >= s.size()) {
          return false;
        }
        attrs.kv[name] = std::string(s.substr(val_start, pos - val_start));
        ++pos;
      }
      return false;
    }

    bool applyStyleFromAttrs(const SvgAttrMap& attrs, VectorStyleState& st) {
      if (attrs.has("style")) {
        return false;  // Defer CSS-styled SVGs to raster fallback.
      }
      if (attrs.has("transform") || attrs.has("filter") || attrs.has("clip-path") || attrs.has("mask") ||
          attrs.has("stroke-dasharray") || attrs.has("stroke-dashoffset")) {
        return false;
      }
      if (attrs.has("opacity")) {
        double op = 1.0;
        if (!parseNumber(attrs.get("opacity"), op) || std::fabs(op - 1.0) > 1e-4) {
          return false;
        }
      }
      if (attrs.has("fill")) {
        const std::string_view fv = attrs.get("fill");
        if (toLowerCopy(fv).find("url(") != std::string::npos) {
          return false;
        }
        std::string hex;
        bool is_none = false;
        if (!parseSvgColorToAndroidHex(fv, hex, is_none)) {
          return false;
        }
        st.fill_none = is_none;
        if (!is_none) {
          st.fill = hex;
        }
      }
      if (attrs.has("stroke")) {
        const std::string_view sv = attrs.get("stroke");
        if (toLowerCopy(sv).find("url(") != std::string::npos) {
          return false;
        }
        std::string hex;
        bool is_none = false;
        if (!parseSvgColorToAndroidHex(sv, hex, is_none)) {
          return false;
        }
        st.stroke_none = is_none;
        if (!is_none) {
          st.stroke = hex;
        }
      }
      if (attrs.has("stroke-width")) {
        double w = 0.0;
        if (!parseNumber(attrs.get("stroke-width"), w) || w < 0.0) {
          return false;
        }
        st.stroke_width = fmtFloat(w);
      }
      if (attrs.has("stroke-linecap")) {
        const std::string lc = toLowerCopy(attrs.get("stroke-linecap"));
        if (lc == "butt" || lc == "round" || lc == "square") {
          st.stroke_linecap = lc;
        } else {
          return false;
        }
      }
      if (attrs.has("stroke-linejoin")) {
        const std::string lj = toLowerCopy(attrs.get("stroke-linejoin"));
        if (lj == "miter" || lj == "round" || lj == "bevel") {
          st.stroke_linejoin = lj;
        } else {
          return false;
        }
      }
      if (attrs.has("fill-rule")) {
        const std::string fr = toLowerCopy(attrs.get("fill-rule"));
        if (fr == "evenodd") {
          st.fill_rule = "evenOdd";
        } else if (fr == "nonzero") {
          st.fill_rule = "nonZero";
        } else {
          return false;
        }
      }
      if (attrs.has("fill-opacity")) {
        double fo = 1.0;
        if (!parseNumber(attrs.get("fill-opacity"), fo)) {
          return false;
        }
        st.fill_opacity = fmtFloat(std::clamp(fo, 0.0, 1.0));
      }
      if (attrs.has("stroke-opacity")) {
        double so = 1.0;
        if (!parseNumber(attrs.get("stroke-opacity"), so)) {
          return false;
        }
        st.stroke_opacity = fmtFloat(std::clamp(so, 0.0, 1.0));
      }
      return true;
    }

    std::string buildRectPath(double x, double y, double w, double h, double rx, double ry) {
      if (rx <= 0.0 && ry <= 0.0) {
        return "M" + fmtFloat(x) + "," + fmtFloat(y) + "H" + fmtFloat(x + w) + "V" + fmtFloat(y + h) + "H" +
               fmtFloat(x) + "Z";
      }
      if (rx <= 0.0) {
        rx = ry;
      }
      if (ry <= 0.0) {
        ry = rx;
      }
      rx = std::min(rx, w * 0.5);
      ry = std::min(ry, h * 0.5);
      return "M" + fmtFloat(x + rx) + "," + fmtFloat(y) + "H" + fmtFloat(x + w - rx) + "A" + fmtFloat(rx) + "," +
             fmtFloat(ry) + " 0 0 1 " + fmtFloat(x + w) + "," + fmtFloat(y + ry) + "V" + fmtFloat(y + h - ry) + "A" +
             fmtFloat(rx) + "," + fmtFloat(ry) + " 0 0 1 " + fmtFloat(x + w - rx) + "," + fmtFloat(y + h) + "H" +
             fmtFloat(x + rx) + "A" + fmtFloat(rx) + "," + fmtFloat(ry) + " 0 0 1 " + fmtFloat(x) + "," +
             fmtFloat(y + h - ry) + "V" + fmtFloat(y + ry) + "A" + fmtFloat(rx) + "," + fmtFloat(ry) + " 0 0 1 " +
             fmtFloat(x + rx) + "," + fmtFloat(y) + "Z";
    }

    std::string buildEllipsePath(double cx, double cy, double rx, double ry) {
      return "M" + fmtFloat(cx - rx) + "," + fmtFloat(cy) + "A" + fmtFloat(rx) + "," + fmtFloat(ry) + " 0 1 0 " +
             fmtFloat(cx + rx) + "," + fmtFloat(cy) + "A" + fmtFloat(rx) + "," + fmtFloat(ry) + " 0 1 0 " +
             fmtFloat(cx - rx) + "," + fmtFloat(cy) + "Z";
    }

    std::string buildPolyPath(std::string_view points, bool closed) {
      std::vector<double> nums;
      std::size_t i = 0;
      while (i < points.size()) {
        while (i < points.size() && (std::isspace(static_cast<unsigned char>(points[i])) || points[i] == ',')) {
          ++i;
        }
        if (i >= points.size()) {
          break;
        }
        const std::string s(points.substr(i));
        char* end = nullptr;
        const double v = std::strtod(s.c_str(), &end);
        if (end == s.c_str() || !std::isfinite(v)) {
          return {};
        }
        nums.push_back(v);
        i += static_cast<std::size_t>(end - s.c_str());
      }
      if (nums.size() < 4u || (nums.size() % 2u) != 0u) {
        return {};
      }
      std::string d = "M" + fmtFloat(nums[0]) + "," + fmtFloat(nums[1]);
      for (std::size_t k = 2u; k < nums.size(); k += 2u) {
        d += "L" + fmtFloat(nums[k]) + "," + fmtFloat(nums[k + 1u]);
      }
      if (closed) {
        d += "Z";
      }
      return d;
    }

    void emitVectorPathXml(const std::string& path_data,
                           const VectorStyleState& st,
                           bool force_monochrome,
                           std::string& out_paths) {
      if (path_data.empty()) {
        return;
      }
      const bool has_fill = !st.fill_none && !st.fill.empty();
      const bool has_stroke = !st.stroke_none && !st.stroke.empty();
      if (!has_fill && !has_stroke) {
        return;
      }
      out_paths += "    <path\n";
      if (has_fill) {
        out_paths += "        android:fillColor=\"" + (force_monochrome ? std::string("#FFFFFF") : st.fill) + "\"\n";
        if (!st.fill_opacity.empty()) {
          out_paths += "        android:fillAlpha=\"" + st.fill_opacity + "\"\n";
        }
        if (st.fill_rule == "evenOdd") {
          out_paths += "        android:fillType=\"evenOdd\"\n";
        }
      }
      if (has_stroke) {
        out_paths +=
            "        android:strokeColor=\"" + (force_monochrome ? std::string("#FFFFFF") : st.stroke) + "\"\n";
        out_paths +=
            "        android:strokeWidth=\"" + (st.stroke_width.empty() ? std::string("1") : st.stroke_width) + "\"\n";
        if (!st.stroke_opacity.empty()) {
          out_paths += "        android:strokeAlpha=\"" + st.stroke_opacity + "\"\n";
        }
        if (!st.stroke_linecap.empty()) {
          out_paths += "        android:strokeLineCap=\"" + st.stroke_linecap + "\"\n";
        }
        if (!st.stroke_linejoin.empty()) {
          out_paths += "        android:strokeLineJoin=\"" + st.stroke_linejoin + "\"\n";
        }
      }
      out_paths += "        android:pathData=\"" + xmlEscapeAttr(path_data) + "\" />\n";
    }

    /// @brief Converts a simple geometric SVG into a `108dp x 108dp` Android VectorDrawable XML.
    /// Returns false on complex SVGs (gradients, filters, masks, transforms, CSS, text, embedded images) so the
    /// caller falls back cleanly to a `432x432` raster PNG.
    bool tryConvertSvgToVectorDrawable(std::string_view svg_text,
                                       double safe_scale,
                                       bool force_monochrome,
                                       std::string& out_xml) {
      const std::string lower = toLowerCopy(svg_text);
      for (const char* banned : {"<lineargradient", "<radialgradient", "<filter", "<mask", "<clippath", "<pattern",
                                 "<image", "<text", "<use", "<style", "<symbol", "url("}) {
        if (lower.find(banned) != std::string::npos) {
          return false;
        }
      }

      double vb_x = 0.0;
      double vb_y = 0.0;
      double vb_w = 0.0;
      double vb_h = 0.0;
      bool saw_root = false;

      std::vector<VectorStyleState> stack;
      stack.emplace_back();
      std::string paths_xml;
      std::size_t path_count = 0u;

      std::size_t pos = 0;
      while (pos < svg_text.size()) {
        const std::size_t lt = svg_text.find('<', pos);
        if (lt == std::string_view::npos) {
          break;
        }
        pos = lt + 1u;
        if (pos >= svg_text.size()) {
          return false;
        }
        // Skip XML declaration and comments.
        if (svg_text.substr(pos).starts_with("!--")) {
          const std::size_t end = svg_text.find("-->", pos + 3u);
          if (end == std::string_view::npos) {
            return false;
          }
          pos = end + 3u;
          continue;
        }
        if (svg_text[pos] == '?') {
          const std::size_t end = svg_text.find("?>", pos + 1u);
          if (end == std::string_view::npos) {
            return false;
          }
          pos = end + 2u;
          continue;
        }
        const bool is_close = (svg_text[pos] == '/');
        if (is_close) {
          ++pos;
        }
        const std::size_t tag_start = pos;
        while (pos < svg_text.size() && !std::isspace(static_cast<unsigned char>(svg_text[pos])) &&
               svg_text[pos] != '>' && svg_text[pos] != '/') {
          ++pos;
        }
        const std::string tag = toLowerCopy(svg_text.substr(tag_start, pos - tag_start));
        if (tag.empty()) {
          return false;
        }
        if (is_close) {
          const std::size_t gt = svg_text.find('>', pos);
          if (gt == std::string_view::npos) {
            return false;
          }
          pos = gt + 1u;
          if ((tag == "g" || tag == "svg") && stack.size() > 1u) {
            stack.pop_back();
          }
          continue;
        }

        SvgAttrMap attrs;
        if (!parseSvgAttributes(svg_text, pos, attrs)) {
          return false;
        }
        skipWs(svg_text, pos);
        bool self_closing = false;
        if (pos < svg_text.size() && svg_text[pos] == '/') {
          self_closing = true;
          ++pos;
        }
        skipWs(svg_text, pos);
        if (pos >= svg_text.size() || svg_text[pos] != '>') {
          return false;
        }
        ++pos;

        if (tag == "svg") {
          saw_root = true;
          if (attrs.has("viewbox")) {
            std::vector<double> vals;
            const std::string vb(attrs.get("viewbox"));
            std::size_t vi = 0;
            while (vi < vb.size()) {
              while (vi < vb.size() && (std::isspace(static_cast<unsigned char>(vb[vi])) || vb[vi] == ',')) {
                ++vi;
              }
              if (vi >= vb.size()) {
                break;
              }
              char* end = nullptr;
              const double num = std::strtod(vb.c_str() + vi, &end);
              if (end == vb.c_str() + vi || !std::isfinite(num)) {
                return false;
              }
              vals.push_back(num);
              vi = static_cast<std::size_t>(end - vb.c_str());
            }
            if (vals.size() != 4u || vals[2] <= 0.0 || vals[3] <= 0.0) {
              return false;
            }
            vb_x = vals[0];
            vb_y = vals[1];
            vb_w = vals[2];
            vb_h = vals[3];
          } else {
            double w = 0.0;
            double h = 0.0;
            if (!parseNumber(attrs.get("width"), w) || !parseNumber(attrs.get("height"), h) || w <= 0.0 || h <= 0.0) {
              return false;
            }
            vb_x = 0.0;
            vb_y = 0.0;
            vb_w = w;
            vb_h = h;
          }
          VectorStyleState next = stack.back();
          if (!applyStyleFromAttrs(attrs, next)) {
            return false;
          }
          if (!self_closing) {
            stack.push_back(std::move(next));
          }
          continue;
        }

        if (tag == "defs" || tag == "title" || tag == "desc" || tag == "metadata") {
          if (!self_closing) {
            const std::string close_tok = "</" + tag;
            const std::size_t ci = lower.find(close_tok, pos);
            if (ci == std::string::npos) {
              return false;
            }
            const std::size_t gt = svg_text.find('>', ci);
            if (gt == std::string_view::npos) {
              return false;
            }
            pos = gt + 1u;
          }
          continue;
        }

        if (tag == "g") {
          VectorStyleState next = stack.back();
          if (!applyStyleFromAttrs(attrs, next)) {
            return false;
          }
          if (!self_closing) {
            stack.push_back(std::move(next));
          }
          continue;
        }

        VectorStyleState st = stack.back();
        if (!applyStyleFromAttrs(attrs, st)) {
          return false;
        }

        std::string d;
        if (tag == "path") {
          d = std::string(attrs.get("d"));
          if (d.empty()) {
            return false;
          }
        } else if (tag == "rect") {
          double x = 0.0;
          double y = 0.0;
          double w = 0.0;
          double h = 0.0;
          double rx = 0.0;
          double ry = 0.0;
          if (attrs.has("x") && !parseNumber(attrs.get("x"), x)) {
            return false;
          }
          if (attrs.has("y") && !parseNumber(attrs.get("y"), y)) {
            return false;
          }
          if (!parseNumber(attrs.get("width"), w) || !parseNumber(attrs.get("height"), h) || w <= 0.0 || h <= 0.0) {
            return false;
          }
          if (attrs.has("rx") && !parseNumber(attrs.get("rx"), rx)) {
            return false;
          }
          if (attrs.has("ry") && !parseNumber(attrs.get("ry"), ry)) {
            return false;
          }
          d = buildRectPath(x, y, w, h, rx, ry);
        } else if (tag == "circle") {
          double cx = 0.0;
          double cy = 0.0;
          double r = 0.0;
          if (attrs.has("cx") && !parseNumber(attrs.get("cx"), cx)) {
            return false;
          }
          if (attrs.has("cy") && !parseNumber(attrs.get("cy"), cy)) {
            return false;
          }
          if (!parseNumber(attrs.get("r"), r) || r <= 0.0) {
            return false;
          }
          d = buildEllipsePath(cx, cy, r, r);
        } else if (tag == "ellipse") {
          double cx = 0.0;
          double cy = 0.0;
          double rx = 0.0;
          double ry = 0.0;
          if (attrs.has("cx") && !parseNumber(attrs.get("cx"), cx)) {
            return false;
          }
          if (attrs.has("cy") && !parseNumber(attrs.get("cy"), cy)) {
            return false;
          }
          if (!parseNumber(attrs.get("rx"), rx) || !parseNumber(attrs.get("ry"), ry) || rx <= 0.0 || ry <= 0.0) {
            return false;
          }
          d = buildEllipsePath(cx, cy, rx, ry);
        } else if (tag == "polygon" || tag == "polyline") {
          d = buildPolyPath(attrs.get("points"), tag == "polygon");
          if (d.empty()) {
            return false;
          }
        } else {
          return false;  // Unsupported SVG tag; fall back to raster PNG.
        }

        emitVectorPathXml(d, st, force_monochrome, paths_xml);
        ++path_count;
      }

      if (!saw_root || vb_w <= 0.0 || vb_h <= 0.0 || path_count == 0u || paths_xml.empty()) {
        return false;
      }

      const double vp = 108.0;
      const double scale = (vp / std::max(vb_w, vb_h)) * safe_scale;
      const double tx = (vp - vb_w * scale) * 0.5 - vb_x * scale;
      const double ty = (vp - vb_h * scale) * 0.5 - vb_y * scale;

      out_xml =
          "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
          "<vector xmlns:android=\"http://schemas.android.com/apk/res/android\"\n"
          "    android:width=\"108dp\"\n"
          "    android:height=\"108dp\"\n"
          "    android:viewportWidth=\"108\"\n"
          "    android:viewportHeight=\"108\">\n"
          "  <group\n"
          "      android:translateX=\"" +
          fmtFloat(tx) +
          "\"\n"
          "      android:translateY=\"" +
          fmtFloat(ty) +
          "\"\n"
          "      android:scaleX=\"" +
          fmtFloat(scale) +
          "\"\n"
          "      android:scaleY=\"" +
          fmtFloat(scale) + "\">\n" + paths_xml +
          "  </group>\n"
          "</vector>\n";
      return true;
    }

    std::string buildSolidColorVectorDrawable(std::string_view hex) {
      return "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
             "<vector xmlns:android=\"http://schemas.android.com/apk/res/android\"\n"
             "    android:width=\"108dp\"\n"
             "    android:height=\"108dp\"\n"
             "    android:viewportWidth=\"108\"\n"
             "    android:viewportHeight=\"108\">\n"
             "  <path\n"
             "      android:fillColor=\"" +
             std::string(hex) +
             "\"\n"
             "      android:pathData=\"M0,0H108V108H0Z\" />\n"
             "</vector>\n";
    }

    // -------------------------------------------------------------------------
    // Native SVG & raster decoding + resampling
    // -------------------------------------------------------------------------

    bool rasterizeSvgText(std::string_view svg_text, int dst_w, int dst_h, ImageRgba& out, std::string& err_out) {
      if (dst_w <= 0 || dst_h <= 0) {
        err_out = "Invalid target SVG raster size.";
        return false;
      }
      std::string mutable_svg(svg_text);
      NSVGimage* image = nsvgParse(mutable_svg.data(), "px", 96.0f);
      if (!image || image->width <= 0.0f || image->height <= 0.0f) {
        if (image) {
          nsvgDelete(image);
        }
        err_out = "Failed to parse SVG document with NanoSVG.";
        return false;
      }
      NSVGrasterizer* rast = nsvgCreateRasterizer();
      if (!rast) {
        nsvgDelete(image);
        err_out = "Failed to allocate NanoSVG rasterizer.";
        return false;
      }

      const float scale_x = static_cast<float>(dst_w) / image->width;
      const float scale_y = static_cast<float>(dst_h) / image->height;
      const float scale = std::min(scale_x, scale_y);
      const float tx = (static_cast<float>(dst_w) - image->width * scale) * 0.5f;
      const float ty = (static_cast<float>(dst_h) - image->height * scale) * 0.5f;

      out.width = dst_w;
      out.height = dst_h;
      out.pixels.assign(static_cast<std::size_t>(dst_w) * static_cast<std::size_t>(dst_h) * 4u, 0u);
      nsvgRasterize(rast, image, tx, ty, scale, out.pixels.data(), dst_w, dst_h, dst_w * 4);

      nsvgDeleteRasterizer(rast);
      nsvgDelete(image);
      return true;
    }

    bool loadImageFile(const fs::path& path, int svg_size, ImageRgba& out, std::string& err_out) {
      const std::string pstr = pathToUtf8(path);
      if (isSvgPath(path)) {
        const auto text = readAllText(path);
        if (!text.has_value()) {
          err_out = "Failed to read SVG file '" + pstr + "'.";
          return false;
        }
        return rasterizeSvgText(*text, svg_size, svg_size, out, err_out);
      }

      int w = 0;
      int h = 0;
      int channels = 0;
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
      if (src.width == dst_w && src.height == dst_h) {
        dst.pixels = src.pixels;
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

    ImageRgba compositeOver(const ImageRgba& bg, const ImageRgba& fg) {
      ImageRgba out = bg;
      const ImageRgba fg_fit =
          (fg.width == bg.width && fg.height == bg.height) ? fg : resizeRgba(fg, bg.width, bg.height);
      const std::size_t count = static_cast<std::size_t>(bg.width) * static_cast<std::size_t>(bg.height);
      for (std::size_t i = 0; i < count; ++i) {
        const std::size_t off = i * 4u;
        const double fa = static_cast<double>(fg_fit.pixels[off + 3u]) / 255.0;
        const double ba = static_cast<double>(bg.pixels[off + 3u]) / 255.0;
        const double oa = fa + ba * (1.0 - fa);
        if (oa <= 1e-6) {
          out.pixels[off + 0u] = 0u;
          out.pixels[off + 1u] = 0u;
          out.pixels[off + 2u] = 0u;
          out.pixels[off + 3u] = 0u;
          continue;
        }
        for (int c = 0; c < 3; ++c) {
          const double fv = static_cast<double>(fg_fit.pixels[off + static_cast<std::size_t>(c)]);
          const double bv = static_cast<double>(bg.pixels[off + static_cast<std::size_t>(c)]);
          out.pixels[off + static_cast<std::size_t>(c)] =
              static_cast<uint8_t>(std::clamp(std::lround((fv * fa + bv * ba * (1.0 - fa)) / oa), 0L, 255L));
        }
        out.pixels[off + 3u] = static_cast<uint8_t>(std::clamp(std::lround(oa * 255.0), 0L, 255L));
      }
      return out;
    }

    ImageRgba makeSolidImage(int size, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255u) {
      ImageRgba img;
      img.width = size;
      img.height = size;
      img.pixels.resize(static_cast<std::size_t>(size) * static_cast<std::size_t>(size) * 4u);
      for (std::size_t i = 0; i + 3u < img.pixels.size(); i += 4u) {
        img.pixels[i + 0u] = r;
        img.pixels[i + 1u] = g;
        img.pixels[i + 2u] = b;
        img.pixels[i + 3u] = a;
      }
      return img;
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

    void removeIfExists(const fs::path& p) {
      std::error_code ec;
      if (fs::exists(p, ec) && !ec) {
        fs::remove(p, ec);
      }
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

    struct ResolvedLayer {
      bool is_svg{false};
      bool is_hex{false};
      std::string hex{"#DCE1E9"};
      std::string svg_text{};
      ImageRgba raster{};
    };

    bool loadLayerFromPath(const fs::path& path, int svg_size, ResolvedLayer& out, std::string& err_out) {
      out = ResolvedLayer{};
      if (isSvgPath(path)) {
        const auto text = readAllText(path);
        if (!text.has_value()) {
          err_out = "Failed to read SVG file '" + pathToUtf8(path) + "'.";
          return false;
        }
        out.is_svg = true;
        out.svg_text = *text;
        return rasterizeSvgText(out.svg_text, svg_size, svg_size, out.raster, err_out);
      }
      return loadImageFile(path, svg_size, out.raster, err_out);
    }

  }  // namespace

  std::string loadEmbeddedDefaultIconSvg(const char* name) {
    if (!name) {
      return {};
    }
    const std::string_view target(name);
    for (const auto& entry : embedded_icons::all()) {
      if (entry.path == target) {
        return std::string(entry.content);
      }
    }
    return {};
  }

  bool generateAppIcons(const IconGenOptions& opts, IconGenResult& result, std::string& err_out) {
    result.generated_files.clear();

    const bool use_default = opts.source_png.empty() && opts.foreground_path.empty();
    constexpr int kMasterRasterSize = 1024;
    constexpr int kAdaptiveRasterSize = 432;

    // Resolve background (hex color or image/SVG path).
    ResolvedLayer bg_layer;
    const std::string bg_spec =
        opts.background.empty() ? (opts.background_hex.empty() ? "#DCE1E9" : opts.background_hex) : opts.background;
    uint8_t bg_r = 0xDC;
    uint8_t bg_g = 0xE1;
    uint8_t bg_b = 0xE9;
    std::string bg_hex = "#DCE1E9";

    if (parseHexColor(bg_spec, bg_r, bg_g, bg_b)) {
      bg_hex = normalizeHex6(bg_r, bg_g, bg_b);
      bg_layer.is_hex = true;
      bg_layer.hex = bg_hex;
      bg_layer.raster = makeSolidImage(kAdaptiveRasterSize, bg_r, bg_g, bg_b);
      if (use_default && bg_hex == "#DCE1E9") {
        bg_layer.svg_text = loadEmbeddedDefaultIconSvg("reflet_default_background.svg");
        bg_layer.is_svg = !bg_layer.svg_text.empty();
      }
    } else {
      const fs::path bg_path(bg_spec);
      if (!loadLayerFromPath(bg_path, kAdaptiveRasterSize, bg_layer, err_out)) {
        return false;
      }
      bg_hex = opts.background_hex.empty() ? "#DCE1E9" : opts.background_hex;
      if (parseHexColor(bg_hex, bg_r, bg_g, bg_b)) {
        bg_hex = normalizeHex6(bg_r, bg_g, bg_b);
      } else {
        bg_hex = "#DCE1E9";
      }
    }

    // Resolve source, foreground, and monochrome layers.
    ResolvedLayer src_layer;
    ResolvedLayer fg_layer;
    ResolvedLayer mono_layer;
    double fg_safe_scale = 0.66;
    double mono_safe_scale = 0.66;

    if (use_default) {
      const std::string def_icon = loadEmbeddedDefaultIconSvg("reflet_default_icon.svg");
      const std::string def_fg = loadEmbeddedDefaultIconSvg("reflet_default_foreground.svg");
      const std::string def_mono = loadEmbeddedDefaultIconSvg("reflet_default_monochrome.svg");
      if (def_icon.empty() || def_fg.empty() || def_mono.empty()) {
        err_out = "Built-in default Reflet icon SVGs are missing from embedded_icons.h.";
        return false;
      }

      fg_layer.is_svg = true;
      fg_layer.svg_text = def_fg;
      if (!rasterizeSvgText(def_fg, kAdaptiveRasterSize, kAdaptiveRasterSize, fg_layer.raster, err_out)) {
        return false;
      }
      fg_safe_scale = 1.0;

      mono_layer.is_svg = true;
      mono_layer.svg_text = def_mono;
      if (!rasterizeSvgText(def_mono, kAdaptiveRasterSize, kAdaptiveRasterSize, mono_layer.raster, err_out)) {
        return false;
      }
      mono_safe_scale = 1.0;

      if (bg_layer.is_hex && bg_layer.hex == "#DCE1E9") {
        src_layer.is_svg = true;
        src_layer.svg_text = def_icon;
        if (!rasterizeSvgText(def_icon, kMasterRasterSize, kMasterRasterSize, src_layer.raster, err_out)) {
          return false;
        }
      } else {
        // Composite default brackets over custom background.
        ImageRgba fg_master;
        if (!rasterizeSvgText(def_fg, kMasterRasterSize, kMasterRasterSize, fg_master, err_out)) {
          return false;
        }
        src_layer.raster = compositeOver(resizeRgba(bg_layer.raster, kMasterRasterSize, kMasterRasterSize), fg_master);
      }
    } else {
      if (!opts.source_png.empty()) {
        if (!loadLayerFromPath(opts.source_png, kMasterRasterSize, src_layer, err_out)) {
          return false;
        }
      }
      if (!opts.foreground_path.empty()) {
        if (!loadLayerFromPath(opts.foreground_path, kAdaptiveRasterSize, fg_layer, err_out)) {
          return false;
        }
        fg_safe_scale = 1.0;
        if (opts.source_png.empty()) {
          ImageRgba fg_master = fg_layer.raster;
          if (fg_layer.is_svg) {
            if (!rasterizeSvgText(fg_layer.svg_text, kMasterRasterSize, kMasterRasterSize, fg_master, err_out)) {
              return false;
            }
          }
          src_layer.raster =
              compositeOver(resizeRgba(bg_layer.raster, kMasterRasterSize, kMasterRasterSize), fg_master);
        }
      } else {
        fg_layer = src_layer;
        fg_safe_scale = 0.66;
      }

      if (!opts.monochrome_png.empty()) {
        if (!loadLayerFromPath(opts.monochrome_png, kAdaptiveRasterSize, mono_layer, err_out)) {
          return false;
        }
        mono_safe_scale = 1.0;
      } else {
        mono_layer = fg_layer;
        mono_safe_scale = fg_safe_scale;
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
        const ImageRgba square = resizeRgba(src_layer.raster, d.px, d.px);
        const ImageRgba round = applyRoundMask(square);
        if (!writeBytes(opts.project_dir, res / d.dir / "ic_launcher.png", encodePngBytes(square), result, err_out) ||
            !writeBytes(opts.project_dir, res / d.dir / "ic_launcher_round.png", encodePngBytes(round), result,
                        err_out)) {
          return false;
        }
      }

      if (opts.adaptive) {
        // Background layer: VectorDrawable XML for hex or simple SVG, else 432x432 drawable-xxxhdpi PNG.
        std::string bg_vd_xml;
        bool bg_is_xml = false;
        if (bg_layer.is_hex) {
          bg_vd_xml = buildSolidColorVectorDrawable(bg_layer.hex);
          bg_is_xml = true;
        } else if (bg_layer.is_svg && tryConvertSvgToVectorDrawable(bg_layer.svg_text, 1.0, false, bg_vd_xml)) {
          bg_is_xml = true;
        }
        removeIfExists(res / "drawable" / "ic_launcher_background.png");
        if (bg_is_xml) {
          removeIfExists(res / "drawable-xxxhdpi" / "ic_launcher_background.png");
          if (!writeText(opts.project_dir, res / "drawable" / "ic_launcher_background.xml", bg_vd_xml, result,
                         err_out)) {
            return false;
          }
        } else {
          removeIfExists(res / "drawable" / "ic_launcher_background.xml");
          const ImageRgba bg_432 = resizeRgba(bg_layer.raster, kAdaptiveRasterSize, kAdaptiveRasterSize);
          if (!writeBytes(opts.project_dir, res / "drawable-xxxhdpi" / "ic_launcher_background.png",
                          encodePngBytes(bg_432), result, err_out)) {
            return false;
          }
        }

        // Foreground layer: VectorDrawable XML for default or simple user SVG, else 432x432 drawable-xxxhdpi PNG.
        std::string fg_vd_xml;
        const bool fg_is_xml =
            fg_layer.is_svg && tryConvertSvgToVectorDrawable(fg_layer.svg_text, fg_safe_scale, false, fg_vd_xml);
        removeIfExists(res / "drawable" / "ic_launcher_foreground.png");
        if (fg_is_xml) {
          removeIfExists(res / "drawable-xxxhdpi" / "ic_launcher_foreground.png");
          if (!writeText(opts.project_dir, res / "drawable" / "ic_launcher_foreground.xml", fg_vd_xml, result,
                         err_out)) {
            return false;
          }
        } else {
          removeIfExists(res / "drawable" / "ic_launcher_foreground.xml");
          const ImageRgba fg_432 = (fg_safe_scale < 0.999)
                                       ? centerInSafeZone(fg_layer.raster, kAdaptiveRasterSize, fg_safe_scale)
                                       : resizeRgba(fg_layer.raster, kAdaptiveRasterSize, kAdaptiveRasterSize);
          if (!writeBytes(opts.project_dir, res / "drawable-xxxhdpi" / "ic_launcher_foreground.png",
                          encodePngBytes(fg_432), result, err_out)) {
            return false;
          }
        }

        // Monochrome layer (Android 13+ Material You themed icons).
        std::string mono_vd_xml;
        const bool mono_is_xml =
            mono_layer.is_svg && tryConvertSvgToVectorDrawable(mono_layer.svg_text, mono_safe_scale, true, mono_vd_xml);
        removeIfExists(res / "drawable" / "ic_launcher_monochrome.png");
        if (mono_is_xml) {
          removeIfExists(res / "drawable-xxxhdpi" / "ic_launcher_monochrome.png");
          if (!writeText(opts.project_dir, res / "drawable" / "ic_launcher_monochrome.xml", mono_vd_xml, result,
                         err_out)) {
            return false;
          }
        } else {
          removeIfExists(res / "drawable" / "ic_launcher_monochrome.xml");
          const ImageRgba mono_432 =
              opts.monochrome_png.empty()
                  ? toWhiteSilhouette((mono_safe_scale < 0.999)
                                          ? centerInSafeZone(mono_layer.raster, kAdaptiveRasterSize, mono_safe_scale)
                                          : resizeRgba(mono_layer.raster, kAdaptiveRasterSize, kAdaptiveRasterSize))
                  : ((mono_safe_scale < 0.999)
                         ? centerInSafeZone(mono_layer.raster, kAdaptiveRasterSize, mono_safe_scale)
                         : resizeRgba(mono_layer.raster, kAdaptiveRasterSize, kAdaptiveRasterSize));
          if (!writeBytes(opts.project_dir, res / "drawable-xxxhdpi" / "ic_launcher_monochrome.png",
                          encodePngBytes(mono_432), result, err_out)) {
            return false;
          }
        }

        const std::string bg_values_xml =
            "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
            "<resources>\n"
            "  <color name=\"ic_launcher_background\">" +
            bg_hex +
            "</color>\n"
            "</resources>\n";
        const std::string adaptive_xml =
            "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
            "<adaptive-icon xmlns:android=\"http://schemas.android.com/apk/res/android\">\n"
            "  <background android:drawable=\"@drawable/ic_launcher_background\" />\n"
            "  <foreground android:drawable=\"@drawable/ic_launcher_foreground\" />\n"
            "  <monochrome android:drawable=\"@drawable/ic_launcher_monochrome\" />\n"
            "</adaptive-icon>\n";
        if (!writeText(opts.project_dir, res / "values" / "ic_launcher_background.xml", bg_values_xml, result,
                       err_out) ||
            !writeText(opts.project_dir, res / "mipmap-anydpi-v26" / "ic_launcher.xml", adaptive_xml, result,
                       err_out) ||
            !writeText(opts.project_dir, res / "mipmap-anydpi-v26" / "ic_launcher_round.xml", adaptive_xml, result,
                       err_out)) {
          return false;
        }
      }
    }

    // Windows multi-size .ico
    if (shouldEmitPlatform(opts, "windows", "windows")) {
      const std::vector<uint8_t> ico = buildIcoContainer(src_layer.raster, {16, 24, 32, 48, 64, 128, 256});
      if (!writeBytes(opts.project_dir, opts.project_dir / "windows" / "app.ico", ico, result, err_out)) {
        return false;
      }
    }

    // macOS .icns
    if (shouldEmitPlatform(opts, "macos", "macos")) {
      const std::vector<uint8_t> icns = buildIcnsContainer(src_layer.raster);
      if (!writeBytes(opts.project_dir, opts.project_dir / "macos" / "AppIcon.icns", icns, result, err_out)) {
        return false;
      }
    }

    // Linux hicolor scalable SVG (when SVG source available) + PNG buckets.
    if (shouldEmitPlatform(opts, "linux", "linux")) {
      const std::string slug = opts.slug.empty() ? "reflet_app" : opts.slug;
      if (src_layer.is_svg && !src_layer.svg_text.empty()) {
        const fs::path svg_dst =
            opts.project_dir / "linux" / "icons" / "hicolor" / "scalable" / "apps" / (slug + ".svg");
        if (!writeText(opts.project_dir, svg_dst, src_layer.svg_text, result, err_out)) {
          return false;
        }
      }
      for (const int sz : {48, 128, 256, 512}) {
        const std::string bucket = std::to_string(sz) + "x" + std::to_string(sz);
        const fs::path dst = opts.project_dir / "linux" / "icons" / "hicolor" / bucket / "apps" / (slug + ".png");
        if (!writeBytes(opts.project_dir, dst, encodePngBytes(resizeRgba(src_layer.raster, sz, sz)), result, err_out)) {
          return false;
        }
      }
    }

    // Web PWA icons + favicon.svg + manifest.webmanifest
    if (shouldEmitPlatform(opts, "web", "web")) {
      const fs::path web = opts.project_dir / "web";
      if (src_layer.is_svg && !src_layer.svg_text.empty()) {
        if (!writeText(opts.project_dir, web / "favicon.svg", src_layer.svg_text, result, err_out)) {
          return false;
        }
      }
      const std::vector<uint8_t> fav = buildIcoContainer(src_layer.raster, {16, 32});
      if (!writeBytes(opts.project_dir, web / "favicon.ico", fav, result, err_out) ||
          !writeBytes(opts.project_dir, web / "apple-touch-icon.png",
                      encodePngBytes(resizeRgba(src_layer.raster, 180, 180)), result, err_out) ||
          !writeBytes(opts.project_dir, web / "icon-192.png", encodePngBytes(resizeRgba(src_layer.raster, 192, 192)),
                      result, err_out) ||
          !writeBytes(opts.project_dir, web / "icon-512.png", encodePngBytes(resizeRgba(src_layer.raster, 512, 512)),
                      result, err_out)) {
        return false;
      }
      nlohmann::json manifest = {
          {"name", opts.app_name},
          {"short_name", opts.app_name},
          {"start_url", "./"},
          {"display", "standalone"},
          {"background_color", bg_hex},
          {"theme_color", opts.theme_color.empty() ? bg_hex : opts.theme_color},
          {"icons",
           nlohmann::json::array({
               {{"src", "icon-192.png"}, {"sizes", "192x192"}, {"type", "image/png"}, {"purpose", "any maskable"}},
               {{"src", "icon-512.png"}, {"sizes", "512x512"}, {"type", "image/png"}, {"purpose", "any maskable"}},
           })},
      };
      if (!writeText(opts.project_dir, web / "manifest.webmanifest", manifest.dump(2) + "\n", result, err_out)) {
        return false;
      }
    }

    return true;
  }

}  // namespace reflet::cli

#include "assets/font_registry.h"

#include "platform/paths.h"
#include "platform/process.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <regex>
#include <set>
#include <sstream>
#include <system_error>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;
    using json = nlohmann::json;

    constexpr std::string_view kLegacyCssUserAgent = "Mozilla/5.0 (compatible; MSIE 10.0; Windows NT 6.1)";
    constexpr std::string_view kModernUserAgent =
        "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36";

    bool isTruthyEnv(std::string_view v) noexcept {
      const std::string lower = toLowerAscii(trimView(v));
      return lower == "1" || lower == "true" || lower == "yes" || lower == "on";
    }

    std::string stripTrailingSlash(std::string s) {
      while (!s.empty() && s.back() == '/') {
        s.pop_back();
      }
      return s;
    }

    std::string urlHost(std::string_view url) {
      const std::size_t scheme = url.find("://");
      if (scheme == std::string_view::npos) {
        return {};
      }
      const std::size_t start = scheme + 3u;
      const std::size_t end = url.find_first_of("/?#", start);
      return std::string(url.substr(start, end == std::string_view::npos ? url.size() - start : end - start));
    }

    std::string urlEncode(std::string_view s) {
      static constexpr char kHex[] = "0123456789ABCDEF";
      std::string out;
      out.reserve(s.size() * 2u);
      for (const unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
          out.push_back(static_cast<char>(c));
        } else if (c == ' ') {
          out.push_back('+');
        } else {
          out.push_back('%');
          out.push_back(kHex[(c >> 4u) & 0x0Fu]);
          out.push_back(kHex[c & 0x0Fu]);
        }
      }
      return out;
    }

    int formatRank(std::string_view fmt) noexcept {
      if (fmt == "ttf") {
        return 0;
      }
      if (fmt == "otf") {
        return 1;
      }
      if (fmt == "woff2") {
        return 2;
      }
      if (fmt == "woff") {
        return 3;
      }
      return 4;
    }

    void addUniqueString(std::vector<std::string>& vec, std::string val) {
      if (val.empty()) {
        return;
      }
      if (std::find(vec.begin(), vec.end(), val) == vec.end()) {
        vec.push_back(std::move(val));
      }
    }

    void addUniqueInt(std::vector<int>& vec, int val) {
      if (val <= 0) {
        return;
      }
      if (std::find(vec.begin(), vec.end(), val) == vec.end()) {
        vec.push_back(val);
      }
    }

    void sortUrlsByPreference(std::vector<std::string>& urls) {
      std::stable_sort(urls.begin(), urls.end(), [](const std::string& a, const std::string& b) {
        return formatRank(fontFormatFromUrl(a)) < formatRank(fontFormatFromUrl(b));
      });
    }

    bool parseWeightStyleKey(std::string_view key, int& weight_out, bool& italic_out) noexcept {
      const std::string k = toLowerAscii(trimView(key));
      if (k.empty()) {
        return false;
      }
      std::size_t pos = 0;
      int w = 0;
      while (pos < k.size() && std::isdigit(static_cast<unsigned char>(k[pos]))) {
        w = w * 10 + (k[pos] - '0');
        ++pos;
      }
      if (w == 0) {
        return false;
      }
      weight_out = w;
      italic_out = (k.find("italic") != std::string::npos);
      return true;
    }

    std::string subsetFromUrlFilename(std::string_view url) {
      std::string clean = std::string(url);
      if (const std::size_t q = clean.find_first_of("?#"); q != std::string::npos) {
        clean.resize(q);
      }
      const std::size_t slash = clean.find_last_of('/');
      const std::string_view fname =
          slash == std::string_view::npos ? std::string_view(clean) : std::string_view(clean).substr(slash + 1u);
      const std::string lower = toLowerAscii(fname);
      static constexpr std::array<std::string_view, 12> kKnownSubsets = {
          "cyrillic-ext", "greek-ext", "latin-ext", "cyrillic", "vietnamese", "devanagari",
          "hebrew",       "arabic",    "greek",     "korean",   "japanese",   "latin",
      };
      for (const std::string_view sub : kKnownSubsets) {
        if (lower.find(sub) != std::string::npos) {
          return std::string(sub);
        }
      }
      return {};
    }

    bool isLocalPath(std::string_view loc) noexcept {
      return !loc.starts_with("http://") && !loc.starts_with("https://");
    }

    bool isFreshFile(const fs::path& p, int ttl_hours) noexcept {
      if (ttl_hours <= 0) {
        return false;
      }
      std::error_code ec;
      if (!fs::is_regular_file(p, ec) || ec) {
        return false;
      }
      const auto ftime = fs::last_write_time(p, ec);
      if (ec) {
        return false;
      }
      const auto now = fs::file_time_type::clock::now();
      const auto age = now - ftime;
      return age < std::chrono::hours(ttl_hours);
    }

    std::string extractFirstFontFileHead(const fs::path& p) {
      std::ifstream in(p, std::ios::binary);
      if (!in) {
        return {};
      }
      std::string buf(16u, '\0');
      in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
      buf.resize(static_cast<std::size_t>(in.gcount()));
      return buf;
    }

    bool fileMatchesCachedFont(const fs::path& p) {
      std::error_code ec;
      if (!fs::is_regular_file(p, ec) || ec) {
        return false;
      }
      const auto sz = fs::file_size(p, ec);
      if (ec || sz < 4u) {
        return false;
      }
      return looksLikeFontData(extractFirstFontFileHead(p));
    }

    std::string sanitizeTomlKey(std::string_view key) {
      return std::string(trimView(key));
    }

    bool isSubcommandFailure(std::string_view err) {
      return err.find("curl") != std::string_view::npos || err.find("HTTP") != std::string_view::npos ||
             err.find("connect") != std::string_view::npos || err.find("resolve") != std::string_view::npos;
    }

    bool containsCaseInsensitive(std::string_view haystack, std::string_view needle) {
      if (needle.empty()) {
        return true;
      }
      return toLowerAscii(haystack).find(toLowerAscii(needle)) != std::string::npos;
    }

    std::string faceKey(int weight, bool italic) {
      return std::to_string(weight) + (italic ? "-italic" : "-normal");
    }

  }  // namespace

  // ---------------------------------------------------------------------------------------------
  // FontRegistryOptions
  // ---------------------------------------------------------------------------------------------

  FontRegistryOptions FontRegistryOptions::fromEnvironment() {
    FontRegistryOptions opts;
    if (const std::string v = getEnvVar("REFLET_FONT_FONTSOURCE_URL"); !v.empty()) {
      opts.fontsource_url = stripTrailingSlash(v);
    }
    if (const std::string v = getEnvVar("REFLET_FONT_FONTSOURCE_CDN_URL"); !v.empty()) {
      opts.fontsource_cdn_url = stripTrailingSlash(v);
    }
    if (const std::string v = getEnvVar("REFLET_FONT_BUNNY_URL"); !v.empty()) {
      opts.bunny_url = stripTrailingSlash(v);
    }
    if (const std::string v = getEnvVar("REFLET_FONT_GOOGLE_URL"); !v.empty()) {
      opts.google_url = stripTrailingSlash(v);
    }
    if (const std::string v = getEnvVar("REFLET_FONT_GOOGLE_CATALOG_URL"); !v.empty()) {
      opts.google_catalog_url = stripTrailingSlash(v);
    }
    if (const std::string v = getEnvVar("REFLET_FONT_GITHUB_RAW_URL"); !v.empty()) {
      opts.github_raw_url = stripTrailingSlash(v);
    }
    if (const std::string v = getEnvVar("REFLET_FONT_CACHE_DIR"); !v.empty()) {
      opts.cache_dir = fs::path(v);
    } else if (const fs::path cdir = cacheDir(); !cdir.empty()) {
      opts.cache_dir = cdir / "reflet" / "fonts";
    }
    if (const std::string v = getEnvVar("REFLET_FONT_SOURCES_FILE"); !v.empty()) {
      opts.user_sources_file = fs::path(v);
    } else if (const fs::path cfg = configDir(); !cfg.empty()) {
      opts.user_sources_file = cfg / "reflet" / "font_sources.toml";
    }
    if (const std::string v = getEnvVar("REFLET_FONT_OFFLINE"); !v.empty()) {
      opts.offline = isTruthyEnv(v);
    }
    return opts;
  }

  // ---------------------------------------------------------------------------------------------
  // Pure helpers & parsers
  // ---------------------------------------------------------------------------------------------

  std::string fontSlug(std::string_view family) {
    std::string out;
    out.reserve(family.size());
    bool prev_dash = false;
    for (const unsigned char c : family) {
      if (std::isalnum(c)) {
        out.push_back(static_cast<char>(std::tolower(c)));
        prev_dash = false;
      } else if (!prev_dash && !out.empty()) {
        out.push_back('-');
        prev_dash = true;
      }
    }
    while (!out.empty() && out.back() == '-') {
      out.pop_back();
    }
    return out;
  }

  bool isDirectFontUrl(std::string_view s) {
    const std::string_view trimmed = trimView(s);
    if (!trimmed.starts_with("http://") && !trimmed.starts_with("https://")) {
      return false;
    }
    const std::string fmt = fontFormatFromUrl(trimmed);
    return fmt == "ttf" || fmt == "otf" || fmt == "woff2" || fmt == "woff";
  }

  std::string fontFormatFromUrl(std::string_view url) {
    std::string_view clean = url;
    if (const std::size_t q = clean.find_first_of("?#"); q != std::string_view::npos) {
      clean = clean.substr(0u, q);
    }
    const std::size_t dot = clean.find_last_of('.');
    if (dot == std::string_view::npos) {
      return {};
    }
    const std::string ext = toLowerAscii(clean.substr(dot + 1u));
    if (ext == "ttf" || ext == "otf" || ext == "woff2" || ext == "woff") {
      return ext;
    }
    return {};
  }

  std::string fontFileName(std::string_view slug, const FontFace& face, std::string_view ext) {
    std::string out(slug.empty() ? "font" : slug);
    if (!face.subset.empty()) {
      out.push_back('-');
      out += fontSlug(face.subset);
    }
    out.push_back('-');
    out += std::to_string(face.weight > 0 ? face.weight : 400);
    out += face.italic ? "-italic." : "-normal.";
    out += ext.empty() ? "ttf" : ext;
    return out;
  }

  int guessFontWeight(std::string_view name) {
    const std::string lower = toLowerAscii(name);
    static constexpr std::array<std::pair<std::string_view, int>, 18> kNames = {{
        {"extrablack", 950},
        {"extrabold", 800},
        {"ultrabold", 800},
        {"extralight", 200},
        {"ultralight", 200},
        {"semibold", 600},
        {"demibold", 600},
        {"hairline", 100},
        {"regular", 400},
        {"normal", 400},
        {"medium", 500},
        {"light", 300},
        {"heavy", 900},
        {"black", 900},
        {"bold", 700},
        {"thin", 100},
        {"book", 400},
        {"roman", 400},
    }};
    for (const auto& [tok, w] : kNames) {
      if (lower.find(tok) != std::string::npos) {
        return w;
      }
    }
    // Check explicit numeric weights like -400- or _700.
    for (int w = 100; w <= 900; w += 100) {
      const std::string s = std::to_string(w);
      std::size_t pos = lower.find(s);
      while (pos != std::string::npos) {
        const bool left_ok = pos == 0 || !std::isdigit(static_cast<unsigned char>(lower[pos - 1u]));
        const bool right_ok =
            pos + s.size() >= lower.size() || !std::isdigit(static_cast<unsigned char>(lower[pos + s.size()]));
        if (left_ok && right_ok) {
          return w;
        }
        pos = lower.find(s, pos + 1u);
      }
    }
    return 400;
  }

  FontFace fontFaceFromUrl(std::string_view url) {
    std::string_view clean = url;
    if (const std::size_t q = clean.find_first_of("?#"); q != std::string_view::npos) {
      clean = clean.substr(0u, q);
    }
    const std::size_t slash = clean.find_last_of('/');
    const std::string_view fname =
        slash == std::string_view::npos ? clean : clean.substr(slash + 1u);
    const std::string lower = toLowerAscii(fname);
    FontFace face;
    face.subset = subsetFromUrlFilename(url);
    face.weight = guessFontWeight(fname);
    face.italic = (lower.find("italic") != std::string::npos || lower.find("oblique") != std::string::npos);
    face.urls.emplace_back(url);
    return face;
  }

  std::string familyFromFontUrl(std::string_view url) {
    std::string_view clean = url;
    if (const std::size_t q = clean.find_first_of("?#"); q != std::string_view::npos) {
      clean = clean.substr(0u, q);
    }
    const std::size_t slash = clean.find_last_of('/');
    std::string_view fname = slash == std::string_view::npos ? clean : clean.substr(slash + 1u);
    if (const std::size_t dot = fname.find_last_of('.'); dot != std::string_view::npos) {
      fname = fname.substr(0u, dot);
    }
    // Trim common suffix like "-Regular", "-Bold", "-latin-400-normal".
    std::string stem(fname);
    if (const std::size_t dash = stem.find('-'); dash != std::string::npos) {
      stem.resize(dash);
    }
    if (const std::size_t under = stem.find('_'); under != std::string::npos) {
      stem.resize(under);
    }
    if (stem.empty()) {
      return "CustomFont";
    }
    stem[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(stem[0])));
    return stem;
  }

  bool looksLikeFontData(std::string_view head) {
    if (head.size() < 4u) {
      return false;
    }
    const auto b0 = static_cast<unsigned char>(head[0]);
    const auto b1 = static_cast<unsigned char>(head[1]);
    const auto b2 = static_cast<unsigned char>(head[2]);
    const auto b3 = static_cast<unsigned char>(head[3]);
    // TrueType sfnt 0x00010000 or 'true'
    if (b0 == 0x00 && b1 == 0x01 && b2 == 0x00 && b3 == 0x00) {
      return true;
    }
    const std::string_view magic = head.substr(0u, 4u);
    return magic == "OTTO" || magic == "wOF2" || magic == "wOFF" || magic == "true" || magic == "ttcf";
  }

  std::string resolveRelativeUrl(std::string_view base, std::string_view ref) {
    const std::string_view r = trimView(ref);
    if (r.starts_with("http://") || r.starts_with("https://")) {
      return std::string(r);
    }
    if (r.starts_with("//")) {
      const std::size_t colon = base.find(':');
      const std::string_view scheme = (colon == std::string_view::npos) ? std::string_view("https") : base.substr(0u, colon);
      return std::string(scheme) + ":" + std::string(r);
    }
    const std::size_t scheme = base.find("://");
    if (scheme == std::string_view::npos) {
      if (isLocalPath(base) && isLocalPath(r)) {
        return pathToGenericUtf8(fs::path(base).parent_path() / fs::path(r));
      }
      return std::string(r);
    }
    const std::size_t path_start = base.find('/', scheme + 3u);
    if (r.starts_with('/')) {
      const std::string_view origin =
          (path_start == std::string_view::npos) ? base : base.substr(0u, path_start);
      return std::string(origin) + std::string(r);
    }
    const std::size_t last_slash = base.find_last_of('/');
    const std::string_view dir =
        (last_slash == std::string_view::npos || last_slash < scheme + 3u) ? base : base.substr(0u, last_slash + 1u);
    std::string out(dir);
    if (!out.empty() && out.back() != '/') {
      out.push_back('/');
    }
    out += r;
    return out;
  }

  bool parseFontsourceCatalog(std::string_view json_text,
                              std::vector<FontCatalogEntry>& out,
                              std::string& err) {
    json j = json::parse(json_text, nullptr, false);
    if (j.is_discarded() || !j.is_array()) {
      err = "Invalid Fontsource catalog JSON (expected array).";
      return false;
    }
    out.clear();
    out.reserve(j.size());
    for (const auto& item : j) {
      if (!item.is_object()) {
        continue;
      }
      FontCatalogEntry entry;
      entry.id = item.value("id", std::string{});
      entry.family = item.value("family", entry.id);
      entry.source = "fontsource";
      entry.category = item.value("category", std::string{});
      if (entry.id.empty() && entry.family.empty()) {
        continue;
      }
      if (entry.id.empty()) {
        entry.id = fontSlug(entry.family);
      }
      if (item.contains("subsets") && item["subsets"].is_array()) {
        for (const auto& s : item["subsets"]) {
          if (s.is_string()) {
            addUniqueString(entry.subsets, s.get<std::string>());
          }
        }
      }
      if (item.contains("weights") && item["weights"].is_array()) {
        for (const auto& w : item["weights"]) {
          if (w.is_number_integer()) {
            addUniqueInt(entry.weights, w.get<int>());
          } else if (w.is_string()) {
            addUniqueInt(entry.weights, std::atoi(w.get<std::string>().c_str()));
          }
        }
      }
      if (item.contains("styles") && item["styles"].is_array()) {
        for (const auto& s : item["styles"]) {
          if (s.is_string()) {
            addUniqueString(entry.styles, s.get<std::string>());
          }
        }
      }
      out.push_back(std::move(entry));
    }
    return true;
  }

  bool parseFontsourceMetadata(std::string_view json_text, FontFamilyMeta& out, std::string& err) {
    json j = json::parse(json_text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
      err = "Invalid Fontsource metadata JSON (expected object).";
      return false;
    }
    out = FontFamilyMeta{};
    out.id = j.value("id", std::string{});
    out.family = j.value("family", out.id);
    if (out.id.empty() && out.family.empty()) {
      err = "Fontsource metadata JSON missing 'id' and 'family'.";
      return false;
    }
    if (out.id.empty()) {
      out.id = fontSlug(out.family);
    }
    if (j.contains("subsets") && j["subsets"].is_array()) {
      for (const auto& s : j["subsets"]) {
        if (s.is_string()) {
          addUniqueString(out.subsets, s.get<std::string>());
        }
      }
    }
    if (j.contains("weights") && j["weights"].is_array()) {
      for (const auto& w : j["weights"]) {
        if (w.is_number_integer()) {
          addUniqueInt(out.weights, w.get<int>());
        } else if (w.is_string()) {
          addUniqueInt(out.weights, std::atoi(w.get<std::string>().c_str()));
        }
      }
    }
    if (j.contains("styles") && j["styles"].is_array()) {
      for (const auto& s : j["styles"]) {
        if (s.is_string()) {
          addUniqueString(out.styles, s.get<std::string>());
        }
      }
    }
    if (j.contains("variants") && j["variants"].is_object()) {
      for (const auto& [w_key, styles_obj] : j["variants"].items()) {
        const int weight = std::atoi(w_key.c_str());
        if (weight <= 0 || !styles_obj.is_object()) {
          continue;
        }
        addUniqueInt(out.weights, weight);
        for (const auto& [style_key, subsets_obj] : styles_obj.items()) {
          const bool italic = toLowerAscii(style_key) == "italic";
          addUniqueString(out.styles, italic ? "italic" : "normal");
          if (!subsets_obj.is_object()) {
            continue;
          }
          for (const auto& [sub_key, url_obj] : subsets_obj.items()) {
            addUniqueString(out.subsets, sub_key);
            if (!url_obj.is_object()) {
              continue;
            }
            const json* urls_node = &url_obj;
            if (url_obj.contains("url") && url_obj["url"].is_object()) {
              urls_node = &url_obj["url"];
            }
            FontFace face;
            face.subset = sub_key;
            face.weight = weight;
            face.italic = italic;
            for (const char* k : {"ttf", "otf", "woff2", "woff"}) {
              if (urls_node->contains(k) && (*urls_node)[k].is_string()) {
                addUniqueString(face.urls, (*urls_node)[k].get<std::string>());
              }
            }
            if (!face.urls.empty()) {
              sortUrlsByPreference(face.urls);
              out.faces.push_back(std::move(face));
            }
          }
        }
      }
    }
    return true;
  }

  bool parseBunnyList(std::string_view json_text, std::vector<FontCatalogEntry>& out, std::string& err) {
    json j = json::parse(json_text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
      err = "Invalid Bunny Fonts list JSON (expected object).";
      return false;
    }
    out.clear();
    out.reserve(j.size());
    for (const auto& [key, item] : j.items()) {
      if (!item.is_object()) {
        continue;
      }
      FontCatalogEntry entry;
      entry.id = key;
      entry.family = item.value("familyName", key);
      entry.source = "bunny";
      entry.category = item.value("category", std::string{});
      if (item.contains("subsets") && item["subsets"].is_array()) {
        for (const auto& s : item["subsets"]) {
          if (s.is_string()) {
            addUniqueString(entry.subsets, s.get<std::string>());
          }
        }
      }
      if (item.contains("weights") && item["weights"].is_array()) {
        for (const auto& w : item["weights"]) {
          if (w.is_number_integer()) {
            addUniqueInt(entry.weights, w.get<int>());
          } else if (w.is_string()) {
            addUniqueInt(entry.weights, std::atoi(w.get<std::string>().c_str()));
          }
        }
      }
      if (item.contains("styles") && item["styles"].is_array()) {
        for (const auto& s : item["styles"]) {
          if (s.is_string()) {
            addUniqueString(entry.styles, s.get<std::string>());
          }
        }
      }
      out.push_back(std::move(entry));
    }
    return true;
  }

  bool parseGoogleCatalog(std::string_view json_text, std::vector<FontCatalogEntry>& out, std::string& err) {
    // Google's /metadata/fonts prefixes its JSON with `)]}'\n`.
    if (json_text.starts_with(")]}'")) {
      json_text.remove_prefix(4u);
      while (!json_text.empty() && (json_text.front() == '\r' || json_text.front() == '\n' || json_text.front() == ' ')) {
        json_text.remove_prefix(1u);
      }
    }
    json j = json::parse(json_text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
      err = "Invalid Google Fonts catalog JSON.";
      return false;
    }
    if (!j.contains("familyMetadataList") || !j["familyMetadataList"].is_array()) {
      err = "Google Fonts catalog JSON missing 'familyMetadataList'.";
      return false;
    }
    out.clear();
    const auto& list = j["familyMetadataList"];
    out.reserve(list.size());
    for (const auto& item : list) {
      if (!item.is_object()) {
        continue;
      }
      FontCatalogEntry entry;
      entry.family = item.value("family", std::string{});
      if (entry.family.empty()) {
        continue;
      }
      entry.id = fontSlug(entry.family);
      entry.source = "google";
      entry.category = item.value("category", std::string{});
      if (item.contains("subsets") && item["subsets"].is_array()) {
        for (const auto& s : item["subsets"]) {
          if (s.is_string()) {
            addUniqueString(entry.subsets, s.get<std::string>());
          }
        }
      }
      if (item.contains("fonts") && item["fonts"].is_object()) {
        for (const auto& [fk, _] : item["fonts"].items()) {
          int w = 400;
          bool it = false;
          if (parseWeightStyleKey(fk, w, it)) {
            addUniqueInt(entry.weights, w);
            addUniqueString(entry.styles, it ? "italic" : "normal");
          }
        }
      }
      out.push_back(std::move(entry));
    }
    return true;
  }

  std::vector<FontFace> parseCss2FontFaces(std::string_view css) {
    std::vector<FontFace> faces;
    std::string current_subset;
    std::size_t pos = 0;

    while (pos < css.size()) {
      const std::size_t block_pos = css.find("@font-face", pos);
      if (block_pos == std::string_view::npos) {
        break;
      }
      // Look for the nearest preceding /* subset */ comment between pos and block_pos.
      const std::string_view before = css.substr(pos, block_pos - pos);
      const std::size_t c_end = before.rfind("*/");
      if (c_end != std::string_view::npos) {
        const std::size_t c_start = before.rfind("/*", c_end);
        if (c_start != std::string_view::npos) {
          const std::string_view label = trimView(before.substr(c_start + 2u, c_end - c_start - 2u));
          if (!label.empty() && label.size() < 40u) {
            current_subset = std::string(label);
          }
        }
      }

      const std::size_t brace_open = css.find('{', block_pos);
      if (brace_open == std::string_view::npos) {
        break;
      }
      const std::size_t brace_close = css.find('}', brace_open + 1u);
      if (brace_close == std::string_view::npos) {
        break;
      }
      const std::string body(css.substr(brace_open + 1u, brace_close - brace_open - 1u));
      pos = brace_close + 1u;

      FontFace face;
      face.subset = current_subset;

      // font-style
      static const std::regex kStyleRe(R"(font-style\s*:\s*([a-zA-Z]+))", std::regex::icase);
      std::smatch sm;
      if (std::regex_search(body, sm, kStyleRe)) {
        face.italic = (toLowerAscii(sm[1].str()) == "italic" || toLowerAscii(sm[1].str()) == "oblique");
      }

      // font-weight (single weight or range like "400 700")
      static const std::regex kWeightRe(R"(font-weight\s*:\s*([0-9]+))", std::regex::icase);
      if (std::regex_search(body, sm, kWeightRe)) {
        face.weight = std::atoi(sm[1].str().c_str());
      }

      // src: url(...)
      static const std::regex kUrlRe(R"(url\(\s*['"]?([^'")\s]+)['"]?\s*\))", std::regex::icase);
      auto it = std::sregex_iterator(body.begin(), body.end(), kUrlRe);
      auto end = std::sregex_iterator();
      for (; it != end; ++it) {
        const std::string u = (*it)[1].str();
        if (u.starts_with("http://") || u.starts_with("https://") || u.starts_with("//")) {
          addUniqueString(face.urls, u.starts_with("//") ? ("https:" + u) : u);
        }
      }

      if (face.urls.empty()) {
        continue;
      }
      if (face.subset.empty()) {
        face.subset = subsetFromUrlFilename(face.urls.front());
      }
      sortUrlsByPreference(face.urls);

      // Merge duplicate subset+weight+italic faces (e.g. separate ttf/woff2 entries).
      auto existing = std::find_if(faces.begin(), faces.end(), [&](const FontFace& f) {
        return f.subset == face.subset && f.weight == face.weight && f.italic == face.italic;
      });
      if (existing != faces.end()) {
        for (auto& u : face.urls) {
          addUniqueString(existing->urls, std::move(u));
        }
        sortUrlsByPreference(existing->urls);
      } else {
        faces.push_back(std::move(face));
      }
    }
    return faces;
  }

  std::string buildCss2Url(std::string_view base,
                           std::string_view family,
                           const std::vector<int>& weights,
                           bool italic) {
    std::vector<int> ws = weights;
    if (ws.empty()) {
      ws = {400};
    }
    std::sort(ws.begin(), ws.end());
    ws.erase(std::unique(ws.begin(), ws.end()), ws.end());

    std::string url = stripTrailingSlash(std::string(base)) + "/css2?family=" + urlEncode(family) + ":";
    if (italic) {
      url += "ital,wght@";
      bool first = true;
      for (const int ital : {0, 1}) {
        for (const int w : ws) {
          if (!first) {
            url.push_back(';');
          }
          first = false;
          url += std::to_string(ital) + "," + std::to_string(w);
        }
      }
    } else {
      url += "wght@";
      for (std::size_t i = 0; i < ws.size(); ++i) {
        if (i > 0) {
          url.push_back(';');
        }
        url += std::to_string(ws[i]);
      }
    }
    url += "&display=swap";
    return url;
  }

  bool parseCustomFontRegistry(std::string_view json_text,
                               std::string_view base_location,
                               std::vector<FontFamilyMeta>& out,
                               std::string& err) {
    json j = json::parse(json_text, nullptr, false);
    if (j.is_discarded()) {
      err = "Invalid custom font registry JSON.";
      return false;
    }
    const json* arr = nullptr;
    if (j.is_array()) {
      arr = &j;
    } else if (j.is_object() && j.contains("fonts") && j["fonts"].is_array()) {
      arr = &j["fonts"];
    } else {
      err = "Custom font registry JSON must be an object with a 'fonts' array (or an array).";
      return false;
    }

    out.clear();
    out.reserve(arr->size());
    for (const auto& item : *arr) {
      if (!item.is_object()) {
        continue;
      }
      FontFamilyMeta meta;
      meta.id = item.value("id", std::string{});
      meta.family = item.value("family", meta.id);
      if (meta.id.empty() && meta.family.empty()) {
        continue;
      }
      if (meta.id.empty()) {
        meta.id = fontSlug(meta.family);
      }
      if (item.contains("subsets") && item["subsets"].is_array()) {
        for (const auto& s : item["subsets"]) {
          if (s.is_string()) {
            addUniqueString(meta.subsets, s.get<std::string>());
          }
        }
      }
      if (item.contains("weights") && item["weights"].is_array()) {
        for (const auto& w : item["weights"]) {
          if (w.is_number_integer()) {
            addUniqueInt(meta.weights, w.get<int>());
          } else if (w.is_string()) {
            addUniqueInt(meta.weights, std::atoi(w.get<std::string>().c_str()));
          }
        }
      }
      if (item.contains("styles") && item["styles"].is_array()) {
        for (const auto& s : item["styles"]) {
          if (s.is_string()) {
            addUniqueString(meta.styles, s.get<std::string>());
          }
        }
      }
      if (item.contains("files") && item["files"].is_object()) {
        for (const auto& [k, v] : item["files"].items()) {
          int w = 400;
          bool it = false;
          if (!parseWeightStyleKey(k, w, it)) {
            continue;
          }
          addUniqueInt(meta.weights, w);
          addUniqueString(meta.styles, it ? "italic" : "normal");

          auto addFaceUrl = [&](std::string_view raw_u, std::string_view sub) {
            const std::string resolved = resolveRelativeUrl(base_location, raw_u);
            auto found = std::find_if(meta.faces.begin(), meta.faces.end(), [&](const FontFace& f) {
              return f.weight == w && f.italic == it && f.subset == sub;
            });
            if (found == meta.faces.end()) {
              FontFace face;
              face.subset = std::string(sub);
              face.weight = w;
              face.italic = it;
              face.urls.push_back(resolved);
              meta.faces.push_back(std::move(face));
            } else {
              addUniqueString(found->urls, resolved);
              sortUrlsByPreference(found->urls);
            }
          };

          if (v.is_string()) {
            addFaceUrl(v.get<std::string>(), "");
          } else if (v.is_array()) {
            for (const auto& u : v) {
              if (u.is_string()) {
                addFaceUrl(u.get<std::string>(), "");
              }
            }
          } else if (v.is_object()) {
            for (const auto& [sub, uv] : v.items()) {
              addUniqueString(meta.subsets, sub);
              if (uv.is_string()) {
                addFaceUrl(uv.get<std::string>(), sub);
              }
            }
          }
        }
      }
      out.push_back(std::move(meta));
    }
    return true;
  }

  // ---------------------------------------------------------------------------------------------
  // FontRegistry
  // ---------------------------------------------------------------------------------------------

  FontRegistry::FontRegistry(const CliContext& ctx, FontRegistryOptions opts)
      : ctx_(ctx), opts_(std::move(opts)) {
    opts_.fontsource_url = stripTrailingSlash(opts_.fontsource_url);
    opts_.fontsource_cdn_url = stripTrailingSlash(opts_.fontsource_cdn_url);
    opts_.bunny_url = stripTrailingSlash(opts_.bunny_url);
    opts_.google_url = stripTrailingSlash(opts_.google_url);
    opts_.google_catalog_url = stripTrailingSlash(opts_.google_catalog_url);
    opts_.github_raw_url = stripTrailingSlash(opts_.github_raw_url);
  }

  void FontRegistry::setCustomSources(std::vector<FontSourceSpec> sources) {
    custom_sources_ = std::move(sources);
  }

  bool FontRegistry::isBuiltinSource(std::string_view name) noexcept {
    const std::string lower = toLowerAscii(name);
    return lower == "fontsource" || lower == "bunny" || lower == "google" || lower == "url";
  }

  std::string FontRegistry::builtinSourceUrl(std::string_view name) const {
    const std::string lower = toLowerAscii(name);
    if (lower == "fontsource") {
      return opts_.fontsource_url;
    }
    if (lower == "bunny") {
      return opts_.bunny_url;
    }
    if (lower == "google") {
      return opts_.google_url;
    }
    return {};
  }

  fs::path FontRegistry::familyCacheDir(std::string_view source, std::string_view slug) const {
    if (opts_.cache_dir.empty()) {
      return {};
    }
    return opts_.cache_dir / fontSlug(source) / (slug.empty() ? "unknown" : fontSlug(slug));
  }

  bool FontRegistry::httpGetText(const std::string& url,
                                 const std::string& user_agent,
                                 std::string& body,
                                 std::string& err) {
    if (opts_.offline) {
      err = "offline mode enabled (REFLET_FONT_OFFLINE)";
      return false;
    }
    const std::string host = urlHost(url);
    if (!host.empty() && unreachable_hosts_.contains(host)) {
      err = "host unreachable: " + host;
      return false;
    }
    const auto curl = ctx_.findTool("curl");
    if (!curl) {
      err = "curl not found on PATH.";
      return false;
    }
    std::vector<std::string> cmd = {
        pathToUtf8(*curl), "-fsSL", "--max-time", "15", "--retry", "1", "-w", "\n%{http_code}",
    };
    if (!user_agent.empty()) {
      cmd.push_back("-A");
      cmd.push_back(user_agent);
    }
    cmd.push_back(url);
    ++stats_.http_requests;
    const ProcessResult res = runProcess(cmd);
    if (!res.launched) {
      err = "Failed to launch curl.";
      return false;
    }
    if (res.exit_code != 0) {
      // curl exit codes 6 (DNS), 7 (connect), 28 (timeout) indicate unreachable host.
      if (!host.empty() && (res.exit_code == 6 || res.exit_code == 7 || res.exit_code == 28)) {
        unreachable_hosts_.insert(host);
      }
      err = "curl failed (" + std::to_string(res.exit_code) + ") for " + url + ": " +
            std::string(trimView(res.stderr_text));
      return false;
    }
    const std::size_t nl = res.stdout_text.rfind('\n');
    if (nl == std::string::npos) {
      body = res.stdout_text;
      return true;
    }
    const int status = std::atoi(res.stdout_text.substr(nl + 1u).c_str());
    if (status >= 400) {
      err = "HTTP " + std::to_string(status) + " for " + url;
      return false;
    }
    body = res.stdout_text.substr(0u, nl);
    return true;
  }

  bool FontRegistry::downloadFile(const std::string& url, const fs::path& dest, std::string& err) {
    if (opts_.offline) {
      err = "offline mode enabled (REFLET_FONT_OFFLINE)";
      return false;
    }
    const std::string host = urlHost(url);
    if (!host.empty() && unreachable_hosts_.contains(host)) {
      err = "host unreachable: " + host;
      return false;
    }
    const auto curl = ctx_.findTool("curl");
    if (!curl) {
      err = "curl not found on PATH.";
      return false;
    }
    std::error_code ec;
    if (!dest.parent_path().empty()) {
      fs::create_directories(dest.parent_path(), ec);
    }
    const fs::path tmp = fs::path(pathToUtf8(dest) + ".part");
    std::vector<std::string> cmd = {
        pathToUtf8(*curl), "-fsSL", "--max-time", "30", "--retry", "2", "-o", pathToUtf8(tmp), url,
    };
    ++stats_.http_requests;
    const ProcessResult res = runProcess(cmd);
    if (!res.launched || res.exit_code != 0) {
      fs::remove(tmp, ec);
      if (!host.empty() && (res.exit_code == 6 || res.exit_code == 7 || res.exit_code == 28)) {
        unreachable_hosts_.insert(host);
      }
      err = "Failed to download " + url + ": " + std::string(trimView(res.stderr_text));
      return false;
    }
    if (!fileMatchesCachedFont(tmp)) {
      fs::remove(tmp, ec);
      err = "Downloaded file from " + url + " is not a valid font binary (TTF/OTF/WOFF2/WOFF).";
      return false;
    }
    fs::rename(tmp, dest, ec);
    if (ec) {
      fs::remove(dest, ec);
      ec.clear();
      fs::rename(tmp, dest, ec);
      if (ec) {
        fs::remove(tmp, ec);
        err = "Failed to move downloaded font into cache: " + pathToUtf8(dest);
        return false;
      }
    }
    ++stats_.downloads;
    return true;
  }

  bool FontRegistry::downloadFace(const FontFace& face,
                                  const fs::path& dir,
                                  std::string_view slug,
                                  CachedFontFile& out,
                                  std::string& err) {
    if (face.urls.empty()) {
      err = "No URLs available for face " + faceKey(face.weight, face.italic);
      return false;
    }
    std::vector<std::string> ordered = face.urls;
    sortUrlsByPreference(ordered);

    // Check cache first across all candidate formats.
    for (const auto& url : ordered) {
      const std::string ext = fontFormatFromUrl(url).empty() ? "ttf" : fontFormatFromUrl(url);
      const std::string fname = fontFileName(slug, face, ext);
      const fs::path cached = dir / fname;
      if (fileMatchesCachedFont(cached)) {
        out.path = cached;
        out.filename = fname;
        out.subset = face.subset;
        out.weight = face.weight;
        out.italic = face.italic;
        out.url = url;
        ++stats_.cache_hits;
        return true;
      }
    }

    // Download first working format.
    std::string last_err;
    for (const auto& url : ordered) {
      const std::string ext = fontFormatFromUrl(url).empty() ? "ttf" : fontFormatFromUrl(url);
      const std::string fname = fontFileName(slug, face, ext);
      const fs::path dest = dir / fname;
      if (downloadFile(url, dest, last_err)) {
        out.path = dest;
        out.filename = fname;
        out.subset = face.subset;
        out.weight = face.weight;
        out.italic = face.italic;
        out.url = url;
        return true;
      }
    }
    err = last_err;
    return false;
  }

  bool FontRegistry::loadCustomRegistry(const FontSourceSpec& spec,
                                        std::vector<FontFamilyMeta>& out,
                                        std::string& err) {
    std::string body;
    if (isLocalPath(spec.location)) {
      const auto text = readAllText(fs::path(spec.location));
      if (!text) {
        err = "Failed to read custom font source file: " + spec.location;
        return false;
      }
      body = *text;
    } else {
      if (!httpGetText(spec.location, std::string(kModernUserAgent), body, err)) {
        return false;
      }
    }
    return parseCustomFontRegistry(body, spec.location, out, err);
  }

  bool FontRegistry::loadCatalog(const std::string& source,
                                 std::vector<FontCatalogEntry>& out,
                                 std::string& err) {
    const std::string lower = toLowerAscii(source);
    const fs::path cache_file = opts_.cache_dir.empty()
                                    ? fs::path{}
                                    : (opts_.cache_dir / "_catalogs" / (fontSlug(lower) + ".json"));

    auto parseFor = [&](std::string_view text) -> bool {
      if (lower == "fontsource") {
        return parseFontsourceCatalog(text, out, err);
      }
      if (lower == "bunny") {
        return parseBunnyList(text, out, err);
      }
      if (lower == "google") {
        return parseGoogleCatalog(text, out, err);
      }
      return false;
    };

    if (isBuiltinSource(lower) && lower != "url") {
      if (!cache_file.empty() && isFreshFile(cache_file, opts_.catalog_ttl_hours)) {
        if (const auto cached = readAllText(cache_file); cached && parseFor(*cached)) {
          ++stats_.cache_hits;
          return true;
        }
      }
      std::string url;
      if (lower == "fontsource") {
        url = opts_.fontsource_url + "/v1/fonts";
      } else if (lower == "bunny") {
        url = opts_.bunny_url + "/list";
      } else if (lower == "google") {
        url = opts_.google_catalog_url;
      }
      std::string body;
      if (!httpGetText(url, std::string(kModernUserAgent), body, err)) {
        // Fallback to stale cache if offline.
        if (!cache_file.empty()) {
          if (const auto cached = readAllText(cache_file); cached && parseFor(*cached)) {
            err.clear();
            ++stats_.cache_hits;
            return true;
          }
        }
        return false;
      }
      if (!parseFor(body)) {
        return false;
      }
      if (!cache_file.empty()) {
        (void)writeAllText(cache_file, body);
      }
      return true;
    }

    // Custom source
    auto it = std::find_if(custom_sources_.begin(), custom_sources_.end(), [&](const FontSourceSpec& s) {
      return toLowerAscii(s.name) == lower;
    });
    if (it == custom_sources_.end()) {
      err = "Unknown font source: " + source;
      return false;
    }
    std::vector<FontFamilyMeta> metas;
    if (!loadCustomRegistry(*it, metas, err)) {
      return false;
    }
    out.clear();
    for (const auto& m : metas) {
      FontCatalogEntry e;
      e.id = m.id;
      e.family = m.family;
      e.source = it->name;
      e.subsets = m.subsets;
      e.weights = m.weights;
      e.styles = m.styles;
      out.push_back(std::move(e));
    }
    return true;
  }

  bool FontRegistry::search(std::string_view query,
                            std::string_view source,
                            std::string_view subset,
                            std::size_t limit,
                            std::vector<FontCatalogEntry>& out,
                            std::vector<std::string>& warnings,
                            std::string& err) {
    out.clear();
    std::vector<std::string> targets;
    const std::string src_lower = toLowerAscii(trimView(source));
    if (src_lower.empty() || src_lower == "all") {
      targets = {"fontsource", "bunny", "google"};
      for (const auto& cs : custom_sources_) {
        targets.push_back(cs.name);
      }
    } else {
      targets.push_back(std::string(source));
    }

    int succeeded = 0;
    std::string last_err;
    std::set<std::string> seen;
    for (const auto& t : targets) {
      std::vector<FontCatalogEntry> cat;
      std::string cat_err;
      if (!loadCatalog(t, cat, cat_err)) {
        warnings.push_back(t + ": " + cat_err);
        last_err = cat_err;
        continue;
      }
      ++succeeded;
      for (auto& entry : cat) {
        if (!query.empty() && !containsCaseInsensitive(entry.family, query) &&
            !containsCaseInsensitive(entry.id, query)) {
          continue;
        }
        if (!subset.empty()) {
          const bool has_sub = std::any_of(entry.subsets.begin(), entry.subsets.end(), [&](const std::string& s) {
            return toLowerAscii(s) == toLowerAscii(subset);
          });
          if (!has_sub) {
            continue;
          }
        }
        const std::string dedup = toLowerAscii(entry.source) + ":" + fontSlug(entry.family);
        if (seen.insert(dedup).second) {
          out.push_back(std::move(entry));
        }
      }
    }

    if (succeeded == 0) {
      err = last_err.empty() ? "No font catalogs could be loaded." : last_err;
      return false;
    }

    std::stable_sort(out.begin(), out.end(), [&](const FontCatalogEntry& a, const FontCatalogEntry& b) {
      const bool a_exact = !query.empty() && toLowerAscii(a.family) == toLowerAscii(query);
      const bool b_exact = !query.empty() && toLowerAscii(b.family) == toLowerAscii(query);
      if (a_exact != b_exact) {
        return a_exact;
      }
      return toLowerAscii(a.family) < toLowerAscii(b.family);
    });
    if (limit > 0 && out.size() > limit) {
      out.resize(limit);
    }
    return true;
  }

  bool FontRegistry::resolveFontsource(const FontRequest& req, FontFamilyMeta& meta, std::string& err) {
    const std::string slug = fontSlug(req.family);
    const std::string url = opts_.fontsource_url + "/v1/fonts/" + slug;
    std::string body;
    if (httpGetText(url, std::string(kModernUserAgent), body, err)) {
      if (parseFontsourceMetadata(body, meta, err)) {
        // Also ensure CDN fallback URLs are present for requested combinations.
        for (const auto& sub : req.subsets) {
          for (const int w : req.weights) {
            for (const bool it : req.italic ? std::vector<bool>{false, true} : std::vector<bool>{false}) {
              auto found = std::find_if(meta.faces.begin(), meta.faces.end(), [&](const FontFace& f) {
                return f.subset == sub && f.weight == w && f.italic == it;
              });
              const std::string style = it ? "italic" : "normal";
              const std::string cdn_ttf = opts_.fontsource_cdn_url + "/" + slug + "@latest/" + sub + "-" +
                                          std::to_string(w) + "-" + style + ".ttf";
              const std::string cdn_woff2 = opts_.fontsource_cdn_url + "/" + slug + "@latest/" + sub + "-" +
                                            std::to_string(w) + "-" + style + ".woff2";
              if (found != meta.faces.end()) {
                addUniqueString(found->urls, cdn_ttf);
                addUniqueString(found->urls, cdn_woff2);
                sortUrlsByPreference(found->urls);
              }
            }
          }
        }
        return true;
      }
    }
    // If metadata failed because offline/missing, still construct direct jsDelivr CDN candidates when not strictly HTTP unreachable.
    if (isSubcommandFailure(err) && opts_.offline) {
      return false;
    }
    meta = FontFamilyMeta{};
    meta.id = slug;
    meta.family = req.family;
    meta.subsets = req.subsets;
    meta.weights = req.weights;
    meta.styles = req.italic ? std::vector<std::string>{"normal", "italic"} : std::vector<std::string>{"normal"};
    for (const auto& sub : req.subsets) {
      for (const int w : req.weights) {
        for (const bool it : req.italic ? std::vector<bool>{false, true} : std::vector<bool>{false}) {
          FontFace f;
          f.subset = sub;
          f.weight = w;
          f.italic = it;
          const std::string style = it ? "italic" : "normal";
          f.urls.push_back(opts_.fontsource_cdn_url + "/" + slug + "@latest/" + sub + "-" + std::to_string(w) + "-" +
                           style + ".ttf");
          f.urls.push_back(opts_.fontsource_cdn_url + "/" + slug + "@latest/" + sub + "-" + std::to_string(w) + "-" +
                           style + ".woff2");
          meta.faces.push_back(std::move(f));
        }
      }
    }
    err.clear();
    return true;
  }

  bool FontRegistry::resolveCss(const std::string& source,
                                const FontRequest& req,
                                FontFamilyMeta& meta,
                                std::string& err) {
    const std::string& base = (source == "bunny") ? opts_.bunny_url : opts_.google_url;
    const std::string url = buildCss2Url(base, req.family, req.weights, req.italic);
    std::string css;
    if (!httpGetText(url, std::string(kLegacyCssUserAgent), css, err)) {
      return false;
    }
    auto faces = parseCss2FontFaces(css);
    if (faces.empty()) {
      err = "No @font-face rules found in CSS2 response from " + url;
      return false;
    }
    meta = FontFamilyMeta{};
    meta.id = fontSlug(req.family);
    meta.family = req.family;
    for (const auto& f : faces) {
      addUniqueInt(meta.weights, f.weight);
      addUniqueString(meta.styles, f.italic ? "italic" : "normal");
      if (!f.subset.empty()) {
        addUniqueString(meta.subsets, f.subset);
      }
    }
    meta.faces = std::move(faces);
    return true;
  }

  bool FontRegistry::resolveGoogle(const FontRequest& req, FontFamilyMeta& meta, std::string& err) {
    return resolveCss("google", req, meta, err);
  }

  bool FontRegistry::resolveCustom(const std::string& source,
                                   const FontRequest& req,
                                   FontFamilyMeta& meta,
                                   std::string& err) {
    const std::string lower = toLowerAscii(source);
    auto it = std::find_if(custom_sources_.begin(), custom_sources_.end(), [&](const FontSourceSpec& s) {
      return toLowerAscii(s.name) == lower;
    });
    if (it == custom_sources_.end()) {
      err = "Unknown font source: " + source;
      return false;
    }
    std::vector<FontFamilyMeta> metas;
    if (!loadCustomRegistry(*it, metas, err)) {
      return false;
    }
    const std::string want_slug = fontSlug(req.family);
    for (auto& m : metas) {
      if (fontSlug(m.id) == want_slug || fontSlug(m.family) == want_slug) {
        meta = std::move(m);
        return true;
      }
    }
    err = "Font '" + req.family + "' not found in custom source '" + source + "'.";
    return false;
  }

  bool FontRegistry::fetchFromSource(const std::string& source,
                                     const FontRequest& req,
                                     FetchedFontFamily& out,
                                     std::string& err) {
    out = FetchedFontFamily{};
    const std::string src_lower = toLowerAscii(source);

    // Direct URL source.
    if (src_lower == "url") {
      std::vector<std::string> urls = req.urls;
      if (urls.empty() && isDirectFontUrl(req.family)) {
        urls.push_back(req.family);
      }
      if (urls.empty()) {
        err = "No direct font URL provided.";
        return false;
      }
      out.family = (!req.family.empty() && !isDirectFontUrl(req.family)) ? req.family : familyFromFontUrl(urls.front());
      out.id = fontSlug(out.family);
      out.source = "url";
      out.urls = urls;
      const fs::path dir = familyCacheDir("url", out.id);
      const int hits_before = stats_.cache_hits;
      const int dl_before = stats_.downloads;
      for (const auto& u : urls) {
        FontFace face = fontFaceFromUrl(u);
        CachedFontFile cf;
        if (!downloadFace(face, dir, out.id, cf, err)) {
          return false;
        }
        out.files.push_back(std::move(cf));
      }
      out.all_from_cache = (stats_.downloads == dl_before) && (stats_.cache_hits > hits_before);
      return true;
    }

    // Check warm cache fast path for provider-backed fonts when all requested faces already exist.
    const std::string slug = fontSlug(req.family);
    const fs::path cache_dir = familyCacheDir(src_lower, slug);
    const std::vector<int> req_weights = req.weights.empty() ? std::vector<int>{400} : req.weights;
    const std::vector<std::string> req_subsets = req.subsets.empty() ? std::vector<std::string>{"latin"} : req.subsets;
    const std::vector<bool> req_italics = req.italic ? std::vector<bool>{false, true} : std::vector<bool>{false};

    if (!cache_dir.empty() && fs::is_directory(cache_dir)) {
      std::vector<CachedFontFile> hit_files;
      bool all_present = true;
      for (const auto& sub : req_subsets) {
        for (const int w : req_weights) {
          for (const bool it : req_italics) {
            FontFace probe;
            probe.subset = sub;
            probe.weight = w;
            probe.italic = it;
            bool found_one = false;
            for (const char* ext : {"ttf", "otf", "woff2", "woff"}) {
              const std::string fname = fontFileName(slug, probe, ext);
              const fs::path p = cache_dir / fname;
              if (fileMatchesCachedFont(p)) {
                hit_files.push_back({p, fname, sub, w, it, {}});
                found_one = true;
                break;
              }
            }
            if (!found_one) {
              all_present = false;
              break;
            }
          }
          if (!all_present) {
            break;
          }
        }
        if (!all_present) {
          break;
        }
      }
      if (all_present && !hit_files.empty()) {
        out.id = slug;
        out.family = req.family;
        out.source = source;
        out.files = std::move(hit_files);
        out.all_from_cache = true;
        stats_.cache_hits += static_cast<int>(out.files.size());
        return true;
      }
    }

    // Resolve metadata from provider.
    FontFamilyMeta meta;
    bool ok = false;
    if (src_lower == "fontsource") {
      ok = resolveFontsource(req, meta, err);
    } else if (src_lower == "bunny") {
      ok = resolveCss("bunny", req, meta, err);
    } else if (src_lower == "google") {
      ok = resolveGoogle(req, meta, err);
    } else {
      ok = resolveCustom(source, req, meta, err);
    }
    if (!ok) {
      return false;
    }

    out.id = meta.id.empty() ? slug : meta.id;
    out.family = meta.family.empty() ? req.family : meta.family;
    out.source = source;

    const fs::path dir = familyCacheDir(src_lower, out.id);
    const int dl_before = stats_.downloads;
    const int hits_before = stats_.cache_hits;

    for (const auto& sub : req_subsets) {
      for (const int w : req_weights) {
        for (const bool it : req_italics) {
          auto face_it = std::find_if(meta.faces.begin(), meta.faces.end(), [&](const FontFace& f) {
            return f.weight == w && f.italic == it && toLowerAscii(f.subset) == toLowerAscii(sub);
          });
          if (face_it == meta.faces.end()) {
            // Fall back to subset-agnostic face (custom registries / unlabelled CSS2).
            face_it = std::find_if(meta.faces.begin(), meta.faces.end(), [&](const FontFace& f) {
              return f.weight == w && f.italic == it && f.subset.empty();
            });
          }
          if (face_it == meta.faces.end()) {
            out.missing.push_back(sub + "-" + faceKey(w, it));
            continue;
          }
          CachedFontFile cf;
          std::string dl_err;
          if (!downloadFace(*face_it, dir, out.id, cf, dl_err)) {
            err = dl_err;
            out.missing.push_back(sub + "-" + faceKey(w, it));
            continue;
          }
          out.files.push_back(std::move(cf));
        }
      }
    }

    if (out.files.empty()) {
      if (err.empty()) {
        err = "No matching font files found for '" + req.family + "' on source '" + source + "'.";
      }
      return false;
    }
    out.all_from_cache = (stats_.downloads == dl_before) && (stats_.cache_hits > hits_before);
    return true;
  }

  bool FontRegistry::fetch(const FontRequest& req, FetchedFontFamily& out, std::string& err) {
    const std::string src = toLowerAscii(trimView(req.source));
    if (isDirectFontUrl(req.family) || !req.urls.empty() || src == "url") {
      return fetchFromSource("url", req, out, err);
    }
    if (!src.empty() && src != "auto") {
      return fetchFromSource(req.source, req, out, err);
    }
    // Auto order: fontsource -> bunny -> google -> configured custom sources.
    std::vector<std::string> order = {"fontsource", "bunny", "google"};
    for (const auto& cs : custom_sources_) {
      order.push_back(cs.name);
    }
    std::string combined;
    for (const auto& s : order) {
      std::string one_err;
      if (fetchFromSource(s, req, out, one_err)) {
        return true;
      }
      if (!combined.empty()) {
        combined += "; ";
      }
      combined += s + ": " + one_err;
    }
    err = combined.empty() ? "No font provider succeeded." : combined;
    return false;
  }

  bool FontRegistry::install(const FetchedFontFamily& family,
                             const fs::path& dest_dir,
                             std::vector<std::string>& installed,
                             std::string& err) {
    std::error_code ec;
    fs::create_directories(dest_dir, ec);
    if (ec) {
      err = "Failed to create font directory: " + pathToUtf8(dest_dir);
      return false;
    }
    installed.clear();
    for (const auto& cf : family.files) {
      const fs::path dst = dest_dir / cf.filename;
      fs::copy_file(cf.path, dst, fs::copy_options::overwrite_existing, ec);
      if (ec) {
        err = "Failed to copy font to " + pathToUtf8(dst) + ": " + ec.message();
        return false;
      }
      installed.push_back(cf.filename);
    }
    return true;
  }

  // ---------------------------------------------------------------------------------------------
  // TOML `[fonts]` configuration helpers
  // ---------------------------------------------------------------------------------------------

  FontFamilyConfig* FontsConfig::find(std::string_view family) noexcept {
    const std::string want = fontSlug(family);
    for (auto& f : families) {
      if (fontSlug(f.family) == want) {
        return &f;
      }
    }
    return nullptr;
  }

  const FontFamilyConfig* FontsConfig::find(std::string_view family) const noexcept {
    const std::string want = fontSlug(family);
    for (const auto& f : families) {
      if (fontSlug(f.family) == want) {
        return &f;
      }
    }
    return nullptr;
  }

  FontsConfig readFontsConfig(const toml::table& doc) {
    FontsConfig cfg;
    if (auto b = doc.at_path("assets.system_fonts").value<bool>()) {
      cfg.system_fonts = *b;
    }
    const auto* fonts_tbl = doc.get_as<toml::table>("fonts");
    if (!fonts_tbl) {
      return cfg;
    }
    if (auto d = (*fonts_tbl)["dir"].value<std::string>()) {
      cfg.dir = *d;
    }
    if (auto df = (*fonts_tbl)["default"].value<std::string>()) {
      cfg.default_family = *df;
    }
    if (auto sf = (*fonts_tbl)["system_fonts"].value<bool>()) {
      cfg.system_fonts = *sf;
    }
    if (const auto* srcs = fonts_tbl->get_as<toml::table>("sources")) {
      for (const auto& [k, v] : *srcs) {
        if (auto loc = v.value<std::string>()) {
          cfg.sources.push_back({std::string(k.str()), *loc});
        }
      }
    }
    if (const auto* fams = fonts_tbl->get_as<toml::table>("families")) {
      for (const auto& [k, v] : *fams) {
        const auto* ft = v.as_table();
        if (!ft) {
          continue;
        }
        FontFamilyConfig fc;
        fc.family = std::string(k.str());
        if (auto s = (*ft)["source"].value<std::string>()) {
          fc.source = *s;
        }
        if (auto it = (*ft)["italic"].value<bool>()) {
          fc.italic = *it;
        }
        if (const auto* ws = ft->get_as<toml::array>("weights")) {
          for (const auto& elem : *ws) {
            if (auto i = elem.value<int64_t>()) {
              fc.weights.push_back(static_cast<int>(*i));
            }
          }
        }
        if (const auto* subs = ft->get_as<toml::array>("subsets")) {
          for (const auto& elem : *subs) {
            if (auto s = elem.value<std::string>()) {
              fc.subsets.push_back(*s);
            }
          }
        }
        if (const auto* fs_arr = ft->get_as<toml::array>("files")) {
          for (const auto& elem : *fs_arr) {
            if (auto s = elem.value<std::string>()) {
              fc.files.push_back(*s);
            }
          }
        }
        if (const auto* u_arr = ft->get_as<toml::array>("urls")) {
          for (const auto& elem : *u_arr) {
            if (auto s = elem.value<std::string>()) {
              fc.urls.push_back(*s);
            }
          }
        }
        cfg.families.push_back(std::move(fc));
      }
    }
    return cfg;
  }

  void writeFontsConfig(toml::table& doc, const FontsConfig& cfg) {
    toml::table fonts_tbl;
    fonts_tbl.insert_or_assign("dir", cfg.dir.empty() ? std::string(kDefaultFontDir) : cfg.dir);
    if (!cfg.default_family.empty()) {
      fonts_tbl.insert_or_assign("default", cfg.default_family);
    }
    if (cfg.system_fonts) {
      fonts_tbl.insert_or_assign("system_fonts", true);
    }
    if (!cfg.sources.empty()) {
      toml::table srcs;
      for (const auto& s : cfg.sources) {
        srcs.insert_or_assign(sanitizeTomlKey(s.name), s.location);
      }
      fonts_tbl.insert_or_assign("sources", std::move(srcs));
    }
    if (!cfg.families.empty()) {
      toml::table fams;
      for (const auto& f : cfg.families) {
        toml::table ft;
        ft.insert_or_assign("source", f.source);
        if (!f.weights.empty()) {
          toml::array ws;
          for (const int w : f.weights) {
            ws.push_back(static_cast<int64_t>(w));
          }
          ft.insert_or_assign("weights", std::move(ws));
        }
        if (!f.subsets.empty()) {
          toml::array subs;
          for (const auto& s : f.subsets) {
            subs.push_back(s);
          }
          ft.insert_or_assign("subsets", std::move(subs));
        }
        if (f.italic) {
          ft.insert_or_assign("italic", true);
        }
        if (!f.files.empty()) {
          toml::array files;
          for (const auto& file : f.files) {
            files.push_back(file);
          }
          ft.insert_or_assign("files", std::move(files));
        }
        if (!f.urls.empty()) {
          toml::array urls;
          for (const auto& u : f.urls) {
            urls.push_back(u);
          }
          ft.insert_or_assign("urls", std::move(urls));
        }
        fams.insert_or_assign(sanitizeTomlKey(f.family), std::move(ft));
      }
      fonts_tbl.insert_or_assign("families", std::move(fams));
    }
    doc.insert_or_assign("fonts", std::move(fonts_tbl));
  }

  bool loadFontsConfigFile(const fs::path& toml_path, FontsConfig& out, std::string& err) {
    out = FontsConfig{};
    std::error_code ec;
    if (!fs::is_regular_file(toml_path, ec) || ec) {
      return true;
    }
    toml::table doc;
    if (!loadTomlFile(toml_path, doc, err)) {
      return false;
    }
    out = readFontsConfig(doc);
    return true;
  }

  bool saveFontsConfigFile(const fs::path& toml_path, const FontsConfig& cfg, std::string& err) {
    toml::table doc;
    std::error_code ec;
    if (fs::is_regular_file(toml_path, ec) && !ec) {
      if (!loadTomlFile(toml_path, doc, err)) {
        return false;
      }
    }
    writeFontsConfig(doc, cfg);
    std::ostringstream oss;
    oss << doc << "\n";
    if (!writeAllText(toml_path, oss.str())) {
      err = "Failed to write " + pathToUtf8(toml_path);
      return false;
    }
    return true;
  }

  std::vector<FontSourceSpec> loadUserFontSources(const fs::path& file) {
    std::vector<FontSourceSpec> out;
    if (file.empty()) {
      return out;
    }
    std::error_code ec;
    if (!fs::is_regular_file(file, ec) || ec) {
      return out;
    }
    toml::table doc;
    std::string err;
    if (!loadTomlFile(file, doc, err)) {
      return out;
    }
    const toml::table* tbl = doc.get_as<toml::table>("sources");
    if (!tbl) {
      if (const auto* ft = doc.get_as<toml::table>("fonts")) {
        tbl = ft->get_as<toml::table>("sources");
      }
    }
    if (!tbl) {
      return out;
    }
    for (const auto& [k, v] : *tbl) {
      if (auto loc = v.value<std::string>()) {
        out.push_back({std::string(k.str()), *loc});
      }
    }
    return out;
  }

  bool saveUserFontSources(const fs::path& file,
                           const std::vector<FontSourceSpec>& sources,
                           std::string& err) {
    if (file.empty()) {
      err = "No user font sources file path configured.";
      return false;
    }
    toml::table doc;
    toml::table srcs;
    for (const auto& s : sources) {
      srcs.insert_or_assign(sanitizeTomlKey(s.name), s.location);
    }
    doc.insert_or_assign("sources", std::move(srcs));
    std::ostringstream oss;
    oss << doc << "\n";
    if (!writeAllText(file, oss.str())) {
      err = "Failed to write font sources file: " + pathToUtf8(file);
      return false;
    }
    return true;
  }

  std::vector<FontSourceSpec> mergeFontSources(const std::vector<FontSourceSpec>& user,
                                               const std::vector<FontSourceSpec>& project) {
    std::vector<FontSourceSpec> out = user;
    for (const auto& p : project) {
      const std::string lower = toLowerAscii(p.name);
      auto it = std::find_if(out.begin(), out.end(), [&](const FontSourceSpec& s) {
        return toLowerAscii(s.name) == lower;
      });
      if (it != out.end()) {
        it->location = p.location;
      } else {
        out.push_back(p);
      }
    }
    return out;
  }

  bool installFontFamilyToProject(FontRegistry& registry,
                                  const fs::path& project_dir,
                                  FontsConfig& cfg,
                                  const FontRequest& req,
                                  std::string_view out_dir,
                                  bool make_default,
                                  FontFamilyConfig& installed,
                                  std::vector<std::string>& notes,
                                  std::string& err) {
    FetchedFontFamily fetched;
    if (!registry.fetch(req, fetched, err)) {
      return false;
    }
    const std::string rel_dir = out_dir.empty() ? (cfg.dir.empty() ? std::string(kDefaultFontDir) : cfg.dir)
                                                : std::string(out_dir);
    cfg.dir = rel_dir;
    const fs::path dest = fs::path(rel_dir).is_absolute() ? fs::path(rel_dir) : (project_dir / rel_dir);
    std::vector<std::string> files;
    if (!FontRegistry::install(fetched, dest, files, err)) {
      return false;
    }
    for (const auto& m : fetched.missing) {
      notes.push_back("missing variant: " + m);
    }

    FontFamilyConfig entry;
    entry.family = fetched.family.empty() ? req.family : fetched.family;
    entry.source = fetched.source;
    entry.weights = req.weights;
    entry.subsets = req.subsets;
    entry.italic = req.italic;
    entry.files = std::move(files);
    entry.urls = fetched.urls;

    if (FontFamilyConfig* existing = cfg.find(entry.family)) {
      *existing = entry;
    } else {
      cfg.families.push_back(entry);
    }
    if (make_default || cfg.default_family.empty()) {
      cfg.default_family = entry.family;
    }
    installed = std::move(entry);
    return true;
  }

  FontRequest fontRequestFromConfig(const FontFamilyConfig& fam) {
    FontRequest req;
    req.family = fam.family;
    req.source = fam.source.empty() ? "auto" : fam.source;
    req.weights = fam.weights.empty() ? std::vector<int>{400, 700} : fam.weights;
    req.subsets = fam.subsets.empty() ? std::vector<std::string>{"latin"} : fam.subsets;
    req.italic = fam.italic;
    req.urls = fam.urls;
    return req;
  }

  std::string fontOfflineHint(std::string_view family, std::string_view reason) {
    std::string msg = "WARNING: Could not download default font '" + std::string(family) + "'";
    if (!reason.empty()) {
      msg += " (" + std::string(reason) + ")";
    }
    msg += ". Run 'reflet font sync' when online to install it.";
    return msg;
  }

  FontEnsureResult ensureDefaultFontFiles(const CliContext& ctx,
                                          const fs::path& project_dir,
                                          FontsConfig& cfg,
                                          const FontRegistryOptions& opts) {
    FontEnsureResult res;
    if (cfg.system_fonts || !cfg.families.empty()) {
      res.already_configured = true;
      res.family = cfg.default_family;
      return res;
    }
    FontRegistry registry(ctx, opts);
    registry.setCustomSources(mergeFontSources(loadUserFontSources(opts.user_sources_file), cfg.sources));

    FontRequest req;
    req.family = cfg.default_family.empty() ? std::string(kDefaultFontFamily) : cfg.default_family;
    req.weights = {400, 700};
    req.subsets = {"latin", "latin-ext"};
    req.source = "auto";

    FontFamilyConfig installed;
    std::vector<std::string> notes;
    std::string err;
    if (!installFontFamilyToProject(registry, project_dir, cfg, req, cfg.dir, true, installed, notes, err)) {
      res.family = req.family;
      res.warning = fontOfflineHint(req.family, err);
      return res;
    }
    res.installed = true;
    res.family = installed.family;
    res.source = installed.source;
    res.files = installed.files;
    return res;
  }

  FontEnsureResult ensureDefaultFont(const CliContext& ctx,
                                     const fs::path& toml_path,
                                     const FontRegistryOptions& opts) {
    FontEnsureResult res;
    FontsConfig cfg;
    std::string err;
    if (!loadFontsConfigFile(toml_path, cfg, err)) {
      res.warning = fontOfflineHint(kDefaultFontFamily, err);
      return res;
    }
    const fs::path project_dir = toml_path.parent_path().empty() ? fs::path(".") : toml_path.parent_path();
    res = ensureDefaultFontFiles(ctx, project_dir, cfg, opts);
    if (res.installed) {
      std::string save_err;
      if (!saveFontsConfigFile(toml_path, cfg, save_err)) {
        res.warning = "Installed default font but failed to update reflet.toml: " + save_err;
      }
    }
    return res;
  }

}  // namespace reflet::cli

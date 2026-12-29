#include "cli/github/release/toolchain_versions.h"

#include "cli/github/registry/registry.h"
#include "cli/platform/paths.h"
#include "cli/platform/process.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <sstream>
#include <system_error>
#include <vector>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;
    using json = nlohmann::json;

    constexpr std::int64_t kCacheTtlSeconds = 24LL * 60LL * 60LL;

    std::int64_t nowUnixSeconds() noexcept {
      const auto now = std::chrono::system_clock::now();
      return std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();
    }

    bool isPureNumericVersion(std::string_view v) noexcept {
      if (v.empty()) {
        return false;
      }
      int dots = 0;
      bool digit_in_part = false;
      for (const char ch : v) {
        if (ch == '.') {
          if (!digit_in_part) {
            return false;
          }
          ++dots;
          digit_in_part = false;
        } else if (std::isdigit(static_cast<unsigned char>(ch))) {
          digit_in_part = true;
        } else {
          return false;
        }
      }
      return digit_in_part && dots >= 1 && dots <= 3;
    }

    std::vector<int> parseVersionParts(std::string_view v) {
      std::vector<int> parts;
      std::size_t pos = 0;
      while (pos < v.size()) {
        const std::size_t dot = v.find('.', pos);
        const std::size_t len = (dot == std::string_view::npos) ? (v.size() - pos) : (dot - pos);
        const std::string_view seg = v.substr(pos, len);
        int val = 0;
        for (const char c : seg) {
          if (!std::isdigit(static_cast<unsigned char>(c))) {
            break;
          }
          val = val * 10 + (c - '0');
        }
        parts.push_back(val);
        if (dot == std::string_view::npos) {
          break;
        }
        pos = dot + 1u;
      }
      return parts;
    }

    std::string expandTemplate(std::string_view tmpl, std::string_view placeholder, std::string_view value) {
      std::string out(tmpl);
      std::size_t pos = 0;
      while ((pos = out.find(placeholder, pos)) != std::string::npos) {
        out.replace(pos, placeholder.size(), value);
        pos += value.size();
      }
      return out;
    }

    std::string curlFetchText(const CliContext& ctx, std::string_view url) {
      if (url.empty()) {
        return {};
      }
      const auto curl = ctx.findTool("curl");
      if (!curl) {
        return {};
      }
      ProcessOptions opts;
      opts.merge_stderr = false;
      const ProcessResult res = runProcess({pathToUtf8(*curl), "-fsSL", "--max-time", "6", std::string(url)}, opts);
      if (!res.launched || res.exit_code != 0) {
        return {};
      }
      return res.stdout_text;
    }

    std::string deriveRemoteToolchainsUrl() {
      const std::string explicit_url = std::string(trimView(getEnvVar("REFLET_TOOLCHAINS_URL")));
      if (!explicit_url.empty()) {
        return explicit_url;
      }
      const std::string reg_base = std::string(trimView(getEnvVar("REFLET_REGISTRY_BASE_URL")));
      if (!reg_base.empty()) {
        std::string b = reg_base;
        while (!b.empty() && b.back() == '/') {
          b.pop_back();
        }
        return b + "/toolchains.json";
      }
      std::string url(kDefaultRegistryUrl);
      const std::size_t slash = url.rfind('/');
      if (slash != std::string::npos) {
        url.replace(slash + 1u, url.size() - (slash + 1u), "toolchains.json");
      }
      return url;
    }

    fs::path catalogCachePath() {
      const fs::path c = refletCacheDir();
      return c.empty() ? fs::path{} : (c / "toolchains.json");
    }

    fs::path versionsCachePath() {
      const fs::path c = refletCacheDir();
      return c.empty() ? fs::path{} : (c / "toolchain-versions.json");
    }

    bool parseCatalogJson(std::string_view text, ToolchainCatalog& out) {
      try {
        const json j = json::parse(text);
        if (!j.is_object()) {
          return false;
        }
        out.schema_version = j.value("schema_version", j.value("schema", 1));
        out.engine_repo = j.value("engine_repo", "");
        out.engine_version = j.value("engine_version", "");
        out.engine_tag = j.value("engine_tag", "");
        out.tools.clear();
        if (j.contains("tools") && j["tools"].is_object()) {
          for (const auto& [key, val] : j["tools"].items()) {
            if (!val.is_object()) {
              continue;
            }
            ToolchainToolEntry entry;
            entry.id = key;
            entry.version = val.value("version", "");
            entry.archive_format = val.value("archive_format", "raw");
            entry.asset_template = val.value("asset_template", "");
            entry.install_layout = val.value("install_layout", "bin");
            entry.purpose = val.value("purpose", "");
            entry.release_url = val.value("release_url", "");
            entry.download_base = val.value("download_base", "");
            if (val.contains("install_hints") && val["install_hints"].is_object()) {
              const auto& h = val["install_hints"];
              entry.hint_linux = h.value("linux", "");
              entry.hint_macos = h.value("macos", "");
              entry.hint_windows = h.value("windows", "");
            }
            out.tools.push_back(std::move(entry));
          }
        }
        if (j.contains("sdks") && j["sdks"].is_object()) {
          const auto& s = j["sdks"];
          if (s.contains("gradle") && s["gradle"].is_object()) {
            out.gradle_current_api = s["gradle"].value("current_api", "");
            out.gradle_dist_template = s["gradle"].value("distribution_url_template", "");
          }
          if (s.contains("agp") && s["agp"].is_object()) {
            out.agp_maven_metadata = s["agp"].value("maven_metadata", "");
          }
          if (s.contains("kotlin") && s["kotlin"].is_object()) {
            out.kotlin_maven_metadata = s["kotlin"].value("maven_metadata", "");
          }
          if (s.contains("emsdk") && s["emsdk"].is_object()) {
            out.emsdk_git_repo = s["emsdk"].value("git_repo", "");
          }
        }
        return true;
      } catch (...) {
        return false;
      }
    }

    bool loadVersionsCache(AndroidToolchainVersions& out, bool ignore_ttl) {
      const fs::path p = versionsCachePath();
      if (p.empty()) {
        return false;
      }
      const auto text = readAllText(p);
      if (!text) {
        return false;
      }
      try {
        const json j = json::parse(*text);
        const std::int64_t fetched_at = j.value("fetched_at", std::int64_t{0});
        if (!ignore_ttl && (nowUnixSeconds() - fetched_at) > kCacheTtlSeconds) {
          return false;
        }
        out.gradle_version = j.value("gradle_version", "");
        out.gradle_download_url = j.value("gradle_download_url", "");
        out.agp_version = j.value("agp_version", "");
        out.kotlin_version = j.value("kotlin_version", "");
        if (out.gradle_version.empty() || out.agp_version.empty() || out.kotlin_version.empty()) {
          return false;
        }
        out.source = "cache";
        return true;
      } catch (...) {
        return false;
      }
    }

    void saveVersionsCache(const AndroidToolchainVersions& v) {
      const fs::path p = versionsCachePath();
      if (p.empty()) {
        return;
      }
      json j = {
          {"fetched_at", nowUnixSeconds()},
          {"gradle_version", v.gradle_version},
          {"gradle_download_url", v.gradle_download_url},
          {"agp_version", v.agp_version},
          {"kotlin_version", v.kotlin_version},
      };
      (void)writeAllText(p, j.dump(2) + "\n");
    }

  }  // namespace

  bool loadToolchainCatalog(const CliContext& ctx, ToolchainCatalog& out_catalog, bool force_refresh) {
    out_catalog = ToolchainCatalog{};
    std::error_code ec;

    // 1. Explicit env path override
    if (const std::string env_path = std::string(trimView(getEnvVar("REFLET_TOOLCHAINS_PATH"))); !env_path.empty()) {
      if (const auto text = readAllText(fs::path(env_path)); text && parseCatalogJson(*text, out_catalog)) {
        out_catalog.source = "env";
        return true;
      }
    }

    // 2. User config override (~/.config/reflet/toolchains.json)
    if (const fs::path cfg = configDir(); !cfg.empty()) {
      const fs::path user_file = cfg / "reflet" / "toolchains.json";
      if (fs::is_regular_file(user_file, ec) && !ec) {
        if (const auto text = readAllText(user_file); text && parseCatalogJson(*text, out_catalog)) {
          out_catalog.source = "config";
          return true;
        }
      }
    }

    // 3. Sibling reflet-registry/toolchains.json relative to reflet_root or executable
    auto trySibling = [&](const fs::path& base) -> bool {
      if (base.empty()) {
        return false;
      }
      const fs::path parent = base.parent_path();
      if (parent.empty()) {
        return false;
      }
      const fs::path cand = parent / "reflet-registry" / "toolchains.json";
      ec.clear();
      if (fs::is_regular_file(cand, ec) && !ec) {
        if (const auto text = readAllText(cand); text && parseCatalogJson(*text, out_catalog)) {
          out_catalog.source = "sibling";
          return true;
        }
      }
      return false;
    };
    if (const auto root = ctx.resolveRefletRoot(); root && trySibling(*root)) {
      return true;
    }
    const fs::path exe = executablePath();
    if (!exe.empty()) {
      fs::path cur = exe.parent_path();
      for (int i = 0; i < 4 && !cur.empty(); ++i) {
        if (trySibling(cur)) {
          return true;
        }
        cur = cur.parent_path();
      }
    }

    // 4. Cached remote catalog (24h TTL unless force_refresh)
    const fs::path cache_file = catalogCachePath();
    if (!force_refresh && !cache_file.empty() && fs::is_regular_file(cache_file, ec) && !ec) {
      const auto mtime = fs::last_write_time(cache_file, ec);
      if (!ec) {
        const auto age = std::chrono::file_clock::now() - mtime;
        if (age < std::chrono::seconds(kCacheTtlSeconds)) {
          if (const auto text = readAllText(cache_file); text && parseCatalogJson(*text, out_catalog)) {
            out_catalog.source = "cache";
            return true;
          }
        }
      }
    }

    // 5. Remote registry URL (overridable via REFLET_TOOLCHAINS_URL / REFLET_REGISTRY_BASE_URL)
    const std::string remote_url = deriveRemoteToolchainsUrl();
    const std::string remote_text = curlFetchText(ctx, remote_url);
    if (!remote_text.empty() && parseCatalogJson(remote_text, out_catalog)) {
      if (!cache_file.empty()) {
        (void)writeAllText(cache_file, remote_text);
      }
      out_catalog.source = "remote";
      return true;
    }

    // Stale cache fallback when offline
    ec.clear();
    if (!cache_file.empty() && fs::is_regular_file(cache_file, ec) && !ec) {
      if (const auto text = readAllText(cache_file); text && parseCatalogJson(*text, out_catalog)) {
        out_catalog.source = "cache";
        return true;
      }
    }
    return false;
  }

  int semverMajor(std::string_view version) noexcept {
    int val = 0;
    bool any = false;
    for (const char c : version) {
      if (std::isdigit(static_cast<unsigned char>(c))) {
        val = val * 10 + (c - '0');
        any = true;
      } else {
        break;
      }
    }
    return any ? val : 0;
  }

  int compareDottedVersion(std::string_view a, std::string_view b) noexcept {
    const auto pa = parseVersionParts(a);
    const auto pb = parseVersionParts(b);
    const std::size_t n = std::max(pa.size(), pb.size());
    for (std::size_t i = 0; i < n; ++i) {
      const int va = (i < pa.size()) ? pa[i] : 0;
      const int vb = (i < pb.size()) ? pb[i] : 0;
      if (va < vb) {
        return -1;
      }
      if (va > vb) {
        return 1;
      }
    }
    return 0;
  }

  bool loadEngineVersionsJson(const fs::path& reflet_root, EngineVersionsInfo& out_info) {
    out_info = EngineVersionsInfo{};
    const fs::path p = reflet_root / "versions.json";
    const auto text = readAllText(p);
    if (!text) {
      return false;
    }
    try {
      const json j = json::parse(*text);
      if (j.contains("engine") && j["engine"].is_object()) {
        const auto& e = j["engine"];
        out_info.engine_version = e.value("version", "");
        out_info.engine_suffix = e.value("suffix", "");
        out_info.engine_full = e.value("full", out_info.engine_version + out_info.engine_suffix);
        out_info.engine_tag = e.value("tag", out_info.engine_full.empty() ? "" : ("v" + out_info.engine_full));
      }
      if (j.contains("android") && j["android"].is_object()) {
        out_info.android_group = j["android"].value("group", "io.github.reflet-cpp");
        out_info.android_plugin_id = j["android"].value("plugin_id", out_info.android_group + ".android");
        out_info.android_version = j["android"].value("version", out_info.engine_full);
      }
      if (j.contains("tools") && j["tools"].is_object()) {
        if (j["tools"].contains("refletc") && j["tools"]["refletc"].is_object()) {
          out_info.refletc_version = j["tools"]["refletc"].value("version", "");
        }
        if (j["tools"].contains("keepsync") && j["tools"]["keepsync"].is_object()) {
          out_info.keepsync_version = j["tools"]["keepsync"].value("version", "");
        }
      }
      return !out_info.engine_version.empty();
    } catch (...) {
      return false;
    }
  }

  std::string findInstalledGradleVersion() {
    const fs::path rcdir = refletCacheDir();
    if (rcdir.empty()) {
      return {};
    }
    const fs::path tools = rcdir / "tools";
    std::error_code ec;
    if (!fs::is_directory(tools, ec) || ec) {
      return {};
    }
    std::string best;
    for (const auto& entry : fs::directory_iterator(tools, ec)) {
      if (ec) {
        break;
      }
      const std::string name = pathToUtf8(entry.path().filename());
      if (!name.starts_with("gradle-")) {
        continue;
      }
      const std::string ver = name.substr(7);
      if (!isPureNumericVersion(ver)) {
        continue;
      }
      if (best.empty() || compareDottedVersion(ver, best) > 0) {
        best = ver;
      }
    }
    return best;
  }

  std::string readGradleWrapperVersion(const fs::path& android_dir) {
    const auto text = readAllText(android_dir / "gradle" / "wrapper" / "gradle-wrapper.properties");
    if (!text) {
      return {};
    }
    const std::string_view marker = "gradle-";
    std::size_t pos = text->find("distributionUrl=");
    if (pos == std::string::npos) {
      return {};
    }
    const std::size_t line_end = text->find('\n', pos);
    const std::string_view line(text->data() + pos, (line_end == std::string::npos ? text->size() : line_end) - pos);
    const std::size_t gpos = line.rfind(marker);
    if (gpos == std::string_view::npos) {
      return {};
    }
    const std::size_t vstart = gpos + marker.size();
    const std::size_t vend = line.find_first_of("-/", vstart);
    const std::string_view ver =
        (vend == std::string_view::npos) ? line.substr(vstart) : line.substr(vstart, vend - vstart);
    return isPureNumericVersion(ver) ? std::string(ver) : std::string{};
  }

  std::string resolveLatestMavenStable(const CliContext& ctx, std::string_view metadata_url) {
    const std::string xml = curlFetchText(ctx, metadata_url);
    if (xml.empty()) {
      return {};
    }
    std::string best;
    std::size_t pos = 0;
    const std::string_view open_tag = "<version>";
    const std::string_view close_tag = "</version>";
    while ((pos = xml.find(open_tag, pos)) != std::string::npos) {
      const std::size_t vstart = pos + open_tag.size();
      const std::size_t vend = xml.find(close_tag, vstart);
      if (vend == std::string::npos) {
        break;
      }
      const std::string_view ver = trimView(std::string_view(xml.data() + vstart, vend - vstart));
      if (isPureNumericVersion(ver) && (best.empty() || compareDottedVersion(ver, best) > 0)) {
        best = std::string(ver);
      }
      pos = vend + close_tag.size();
    }
    return best;
  }

  bool resolveLatestGradleVersion(const CliContext& ctx,
                                  std::string& out_version,
                                  std::string& out_download_url,
                                  bool force_refresh) {
    if (!force_refresh) {
      AndroidToolchainVersions cached;
      if (loadVersionsCache(cached, false) && !cached.gradle_version.empty()) {
        out_version = cached.gradle_version;
        out_download_url = cached.gradle_download_url;
        return true;
      }
    }

    ToolchainCatalog catalog;
    (void)loadToolchainCatalog(ctx, catalog, force_refresh);

    const std::string body = curlFetchText(ctx, catalog.gradle_current_api);
    if (!body.empty()) {
      try {
        const json j = json::parse(body);
        const std::string ver = j.value("version", "");
        const std::string url = j.value("downloadUrl", "");
        if (isPureNumericVersion(ver)) {
          out_version = ver;
          out_download_url = url.empty() ? expandTemplate(catalog.gradle_dist_template, "{version}", ver) : url;
          AndroidToolchainVersions v;
          (void)loadVersionsCache(v, true);
          v.gradle_version = out_version;
          v.gradle_download_url = out_download_url;
          if (!v.agp_version.empty() && !v.kotlin_version.empty()) {
            saveVersionsCache(v);
          }
          return true;
        }
      } catch (...) {
      }
    }

    AndroidToolchainVersions stale;
    if (loadVersionsCache(stale, true) && !stale.gradle_version.empty()) {
      out_version = stale.gradle_version;
      out_download_url = stale.gradle_download_url;
      return true;
    }

    const std::string installed = findInstalledGradleVersion();
    if (!installed.empty()) {
      out_version = installed;
      out_download_url = catalog.gradle_dist_template.empty()
                             ? ""
                             : expandTemplate(catalog.gradle_dist_template, "{version}", installed);
      return true;
    }
    return false;
  }

  AndroidToolchainVersions resolveAndroidToolchainVersions(const CliContext& ctx, bool force_refresh) {
    AndroidToolchainVersions out;
    if (!force_refresh && loadVersionsCache(out, false)) {
      return out;
    }

    ToolchainCatalog catalog;
    (void)loadToolchainCatalog(ctx, catalog, force_refresh);

    std::string gv;
    std::string gurl;
    if (resolveLatestGradleVersion(ctx, gv, gurl, true)) {
      out.gradle_version = std::move(gv);
      out.gradle_download_url = std::move(gurl);
    }
    out.agp_version = resolveLatestMavenStable(ctx, catalog.agp_maven_metadata);
    out.kotlin_version = resolveLatestMavenStable(ctx, catalog.kotlin_maven_metadata);

    if (!out.gradle_version.empty() && !out.agp_version.empty() && !out.kotlin_version.empty()) {
      out.source = "live";
      saveVersionsCache(out);
      return out;
    }

    AndroidToolchainVersions stale;
    if (loadVersionsCache(stale, true)) {
      if (out.gradle_version.empty()) {
        out.gradle_version = stale.gradle_version;
        out.gradle_download_url = stale.gradle_download_url;
      }
      if (out.agp_version.empty()) {
        out.agp_version = stale.agp_version;
      }
      if (out.kotlin_version.empty()) {
        out.kotlin_version = stale.kotlin_version;
      }
      out.source = "cache";
    }

    if (out.gradle_version.empty()) {
      out.gradle_version = findInstalledGradleVersion();
      if (!out.gradle_version.empty()) {
        out.gradle_download_url = catalog.gradle_dist_template.empty()
                                      ? ""
                                      : expandTemplate(catalog.gradle_dist_template, "{version}", out.gradle_version);
        out.source = "installed";
      }
    }
    return out;
  }

  AndroidSdkPackages resolveLatestAndroidSdkPackages(const CliContext& ctx, std::string_view sdk_dir) {
    AndroidSdkPackages pkgs;
    const fs::path sdk(sdk_dir);
    std::error_code ec;
    auto sdkmgr = ctx.findTool("sdkmanager");
    if (!sdkmgr) {
      const fs::path local_sm =
          sdk / "cmdline-tools" / "latest" / "bin" / (hostOsName() == "windows" ? "sdkmanager.bat" : "sdkmanager");
      if (fs::is_regular_file(local_sm, ec) && !ec) {
        sdkmgr = local_sm;
      }
    }
    if (!sdkmgr) {
      return pkgs;
    }

    ProcessOptions opts;
    opts.merge_stderr = false;
    const ProcessResult res = runProcess({pathToUtf8(*sdkmgr), "--sdk_root=" + std::string(sdk_dir), "--list"}, opts);
    if (!res.launched || res.exit_code != 0) {
      return pkgs;
    }

    int best_api = 0;
    std::string best_bt;
    std::string best_cmake;
    std::string best_ndk;

    std::istringstream iss(res.stdout_text);
    std::string line;
    while (std::getline(iss, line)) {
      const std::string_view sv = trimView(line);
      if (sv.empty()) {
        continue;
      }
      const std::size_t sep = sv.find_first_of(" \t|");
      const std::string_view id = sv.substr(0, sep);
      if (id.starts_with("platforms;android-") || id.starts_with("platforms/android-")) {
        const std::string_view api_str = id.substr(18);
        if (!api_str.empty() &&
            std::all_of(api_str.begin(), api_str.end(), [](unsigned char c) { return std::isdigit(c); })) {
          const int api = std::atoi(std::string(api_str).c_str());
          if (api > best_api) {
            best_api = api;
            pkgs.platform_pkg = "platforms;android-" + std::string(api_str);
          }
        }
      } else if (id.starts_with("build-tools;") || id.starts_with("build-tools/")) {
        const std::string_view ver = id.substr(12);
        if (isPureNumericVersion(ver) && (best_bt.empty() || compareDottedVersion(ver, best_bt) > 0)) {
          best_bt = std::string(ver);
          pkgs.build_tools_pkg = "build-tools;" + best_bt;
        }
      } else if (id.starts_with("cmake;") || id.starts_with("cmake/")) {
        const std::string_view ver = id.substr(6);
        if (isPureNumericVersion(ver) && (best_cmake.empty() || compareDottedVersion(ver, best_cmake) > 0)) {
          best_cmake = std::string(ver);
          pkgs.cmake_pkg = "cmake;" + best_cmake;
        }
      } else if (id.starts_with("ndk;") || id.starts_with("ndk/")) {
        const std::string_view ver = id.substr(4);
        if (isPureNumericVersion(ver) && (best_ndk.empty() || compareDottedVersion(ver, best_ndk) > 0)) {
          best_ndk = std::string(ver);
          pkgs.ndk_pkg = "ndk;" + best_ndk;
        }
      }
    }
    return pkgs;
  }

}  // namespace reflet::cli

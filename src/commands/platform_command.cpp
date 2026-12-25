#include "commands/platform_command.h"

#include "base/cli_context.h"
#include "commands/platform_scaffold.h"
#include "github/toolchain_versions.h"
#include "platform/paths.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;

    std::string formatTomlStringArray(const std::vector<std::string>& items) {
      std::string out = "[";
      for (std::size_t i = 0; i < items.size(); ++i) {
        if (i > 0) {
          out += ", ";
        }
        out += "\"" + items[i] + "\"";
      }
      out += "]";
      return out;
    }

    bool updateTomlPlatforms(const fs::path& toml_path,
                             const std::vector<std::string>& platforms,
                             std::string& err_out) {
      const auto text_opt = readAllText(toml_path);
      if (!text_opt) {
        err_out = "Failed to read " + pathToUtf8(toml_path);
        return false;
      }
      std::string text = *text_opt;
      const std::string line = "platforms = " + formatTomlStringArray(platforms);
      const std::size_t proj_hdr = text.find("[project]");
      if (proj_hdr == std::string::npos) {
        err_out = "Missing [project] section in " + pathToUtf8(toml_path);
        return false;
      }
      const std::size_t next_sec = text.find("\n[", proj_hdr + 9u);
      const std::size_t key_pos = text.find("\nplatforms", proj_hdr);
      if (key_pos != std::string::npos && (next_sec == std::string::npos || key_pos < next_sec)) {
        const std::size_t eol = text.find('\n', key_pos + 1u);
        const std::size_t end = (eol == std::string::npos) ? text.size() : eol;
        text.replace(key_pos + 1u, end - (key_pos + 1u), line);
      } else {
        const std::size_t insert_at = (next_sec == std::string::npos) ? text.size() : next_sec;
        text.insert(insert_at, (insert_at > 0 && text[insert_at - 1u] != '\n' ? "\n" : "") + line + "\n");
      }
      if (!writeAllText(toml_path, text)) {
        err_out = "Failed to write " + pathToUtf8(toml_path);
        return false;
      }
      return true;
    }

    std::vector<std::string> readEnabledPlatforms(const toml::table& doc) {
      std::vector<std::string> out;
      if (const auto* arr = doc.at_path("project.platforms").as_array()) {
        for (const auto& elem : *arr) {
          if (auto s = elem.value<std::string>(); s && !s->empty()) {
            out.push_back(toLowerAscii(*s));
          }
        }
      }
      return out;
    }

  }  // namespace

  int runPlatformListCommand(std::string_view toml_file) {
    const fs::path toml_path(toml_file);
    toml::table doc;
    std::string err;
    if (!loadTomlFile(toml_path, doc, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    const fs::path proj_dir = toml_path.parent_path().empty() ? fs::path(".") : toml_path.parent_path();
    const auto enabled = readEnabledPlatforms(doc);
    std::printf("Platforms in %s:\n", pathToUtf8(toml_path).c_str());
    for (const char* p : {"linux", "windows", "macos", "android", "web"}) {
      const bool on = std::find(enabled.begin(), enabled.end(), p) != enabled.end();
      std::error_code ec;
      const bool has_dir = fs::is_directory(proj_dir / p, ec) && !ec;
      std::printf("  %-10s enabled=%-3s folder=%s\n", p, on ? "yes" : "no", has_dir ? "present" : "missing");
    }
    return 0;
  }

  int runPlatformAddCommand(const CliContext& ctx, std::string_view platform_spec, std::string_view toml_file) {
    const fs::path toml_path(toml_file);
    toml::table doc;
    std::string err;
    if (!loadTomlFile(toml_path, doc, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }

    std::vector<std::string> requested;
    if (!parsePlatformList(platform_spec, requested, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }

    const AndroidToolchainVersions tv = (std::find(requested.begin(), requested.end(), "android") != requested.end())
                                            ? resolveAndroidToolchainVersions(ctx, false)
                                            : AndroidToolchainVersions{};

    PlatformScaffoldOptions sopts;
    sopts.name = doc.at_path("project.name").value_or(std::string("app"));
    sopts.org = doc.at_path("project.org").value_or(std::string("com.example"));
    sopts.ota = doc.at_path("patch.enabled").value_or(false);
    sopts.gradle_version = doc.at_path("android.gradle_version").value_or(tv.gradle_version);
    sopts.gradle_download_url = tv.gradle_download_url;
    if (sopts.gradle_version != tv.gradle_version || sopts.gradle_download_url.empty()) {
      ToolchainCatalog cat;
      if (loadToolchainCatalog(ctx, cat, false) && !cat.gradle_dist_template.empty()) {
        sopts.gradle_download_url = cat.gradle_dist_template;
        const std::string token = "{version}";
        if (const std::size_t pos = sopts.gradle_download_url.find(token); pos != std::string::npos) {
          sopts.gradle_download_url.replace(pos, token.size(), sopts.gradle_version);
        }
      }
    }
    sopts.agp_version = doc.at_path("android.agp_version").value_or(tv.agp_version);
    sopts.kotlin_version = doc.at_path("android.kotlin_version").value_or(tv.kotlin_version);

    const fs::path proj_dir = toml_path.parent_path().empty() ? fs::path(".") : toml_path.parent_path();
    auto enabled = readEnabledPlatforms(doc);
    std::vector<std::string> created;

    for (const auto& p : requested) {
      if (!scaffoldPlatform(proj_dir, p, sopts, created, err)) {
        std::fprintf(stderr, "ERROR: %s\n", err.c_str());
        return 1;
      }
      if (std::find(enabled.begin(), enabled.end(), p) == enabled.end()) {
        enabled.push_back(p);
      }
    }

    if (!updateTomlPlatforms(toml_path, enabled, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    std::printf("Added platform(s): %s (%zu file(s) written)\n", std::string(platform_spec).c_str(), created.size());
    return 0;
  }

  int runPlatformRemoveCommand(std::string_view platform, bool delete_files, std::string_view toml_file) {
    const std::string p = toLowerAscii(platform);
    if (platformFolderName(p).empty()) {
      std::fprintf(stderr, "ERROR: Unknown platform '%s'.\n", std::string(platform).c_str());
      return 1;
    }
    const fs::path toml_path(toml_file);
    toml::table doc;
    std::string err;
    if (!loadTomlFile(toml_path, doc, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    auto enabled = readEnabledPlatforms(doc);
    enabled.erase(std::remove(enabled.begin(), enabled.end(), p), enabled.end());
    if (!updateTomlPlatforms(toml_path, enabled, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    if (delete_files) {
      const fs::path proj_dir = toml_path.parent_path().empty() ? fs::path(".") : toml_path.parent_path();
      if (!removePlatformFiles(proj_dir, p, err)) {
        std::fprintf(stderr, "ERROR: %s\n", err.c_str());
        return 1;
      }
    }
    std::printf("Removed platform '%s'%s.\n", p.c_str(), delete_files ? " (deleted folder)" : "");
    return 0;
  }

  int runPlatformUpdateCommand(const CliContext& ctx, std::string_view platform_spec, std::string_view toml_file) {
    const fs::path toml_path(toml_file);
    toml::table doc;
    std::string err;
    if (!loadTomlFile(toml_path, doc, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    std::vector<std::string> requested;
    if (!parsePlatformList(platform_spec, requested, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    const AndroidToolchainVersions tv = resolveAndroidToolchainVersions(ctx, true);
    PlatformScaffoldOptions sopts;
    sopts.name = doc.at_path("project.name").value_or(std::string("app"));
    sopts.org = doc.at_path("project.org").value_or(std::string("com.example"));
    sopts.ota = doc.at_path("patch.enabled").value_or(false);
    sopts.gradle_version = doc.at_path("android.gradle_version").value_or(tv.gradle_version);
    sopts.gradle_download_url = tv.gradle_download_url;
    if (sopts.gradle_version != tv.gradle_version || sopts.gradle_download_url.empty()) {
      ToolchainCatalog cat;
      if (loadToolchainCatalog(ctx, cat, false) && !cat.gradle_dist_template.empty()) {
        sopts.gradle_download_url = cat.gradle_dist_template;
        const std::string token = "{version}";
        if (const std::size_t pos = sopts.gradle_download_url.find(token); pos != std::string::npos) {
          sopts.gradle_download_url.replace(pos, token.size(), sopts.gradle_version);
        }
      }
    }
    sopts.agp_version = doc.at_path("android.agp_version").value_or(tv.agp_version);
    sopts.kotlin_version = doc.at_path("android.kotlin_version").value_or(tv.kotlin_version);

    const fs::path proj_dir = toml_path.parent_path().empty() ? fs::path(".") : toml_path.parent_path();
    std::vector<std::string> updated;
    for (const auto& p : requested) {
      if (!scaffoldPlatform(proj_dir, p, sopts, updated, err)) {
        std::fprintf(stderr, "ERROR: %s\n", err.c_str());
        return 1;
      }
    }
    std::printf("Updated platform(s): %s (gradle=%s, agp=%s, kotlin=%s, source=%s)\n",
                std::string(platform_spec).c_str(), sopts.gradle_version.c_str(), sopts.agp_version.c_str(),
                sopts.kotlin_version.c_str(), tv.source.c_str());
    return 0;
  }

}  // namespace reflet::cli

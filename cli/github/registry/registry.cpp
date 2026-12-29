#include "cli/github/registry/registry.h"

#include "cli/github/auth/auth.h"
#include "cli/platform/paths.h"
#include "cli/platform/process.h"

#include <cstdio>
#include <nlohmann/json.hpp>
#include <system_error>
#include <vector>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;
    using json = nlohmann::json;

    std::string jstr(const json& obj, const char* key, const char* fallback = "") {
      if (!obj.is_object()) {
        return fallback;
      }
      const auto it = obj.find(key);
      if (it == obj.end() || !it->is_string()) {
        return fallback;
      }
      return it->get<std::string>();
    }

    uint32_t ju32(const json& obj, const char* key, uint32_t fallback = 1u) {
      if (!obj.is_object()) {
        return fallback;
      }
      const auto it = obj.find(key);
      if (it == obj.end() || !it->is_number_unsigned()) {
        return fallback;
      }
      return it->get<uint32_t>();
    }

    bool parseRegistryJson(std::string_view text, const fs::path& src_path, KitRegistry& out, std::string& err_out) {
      json doc;
      try {
        doc = json::parse(text.begin(), text.end());
      } catch (const json::exception& e) {
        err_out = "Invalid registry JSON (" + pathToUtf8(src_path) + "): " + e.what();
        return false;
      }
      if (!doc.is_object() || !doc.contains("schema_version") || !doc["schema_version"].is_number_integer() ||
          !doc.contains("kits") || !doc["kits"].is_array()) {
        err_out = "Registry JSON missing required 'schema_version' or 'kits' array: " + pathToUtf8(src_path);
        return false;
      }

      KitRegistry reg;
      reg.schema_version = doc["schema_version"].get<int>();
      reg.organization = jstr(doc, "organization");
      reg.registry_url = jstr(doc, "registry_url", std::string(kDefaultRegistryUrl).c_str());
      reg.source_path = src_path;

      for (const auto& item : doc["kits"]) {
        if (!item.is_object()) {
          continue;
        }
        const std::string id = jstr(item, "id");
        if (id.empty()) {
          continue;
        }
        KitRegistryEntry entry;
        entry.id = id;
        entry.kind = jstr(item, "kind", "external");
        entry.repo = jstr(item, "repo");
        entry.sibling_dir = jstr(item, "sibling_dir");
        entry.cmake_package = jstr(item, "cmake_package");
        entry.cmake_target = jstr(item, "cmake_target");
        entry.version = jstr(item, "version");
        entry.upstream_manifest = jstr(item, "upstream_manifest");
        entry.min_reflet_abi = ju32(item, "min_reflet_abi", 1u);
        entry.description = jstr(item, "description");
        reg.kits.push_back(std::move(entry));
      }

      out = std::move(reg);
      return true;
    }

    std::vector<fs::path> collectParentDirs(const CliContext& ctx) {
      std::vector<fs::path> parents;
      auto pushUnique = [&](const fs::path& p) {
        if (p.empty()) {
          return;
        }
        for (const auto& existing : parents) {
          if (existing == p) {
            return;
          }
        }
        parents.push_back(p);
      };

      std::error_code ec;
      if (const auto root = ctx.resolveRefletRoot()) {
        const fs::path abs = fs::weakly_canonical(*root, ec);
        pushUnique((ec ? *root : abs).parent_path());
      }
      ec.clear();
      if (const fs::path cwd = fs::current_path(ec); !ec) {
        const fs::path abs = fs::weakly_canonical(cwd, ec);
        pushUnique((ec ? cwd : abs).parent_path());
      }
      if (const fs::path exe = executablePath(); !exe.empty()) {
        fs::path cur = exe.parent_path();
        for (int i = 0; i < 6 && !cur.empty(); ++i) {
          pushUnique(cur.parent_path());
          const fs::path next = cur.parent_path();
          if (next == cur) {
            break;
          }
          cur = next;
        }
      }
      return parents;
    }

    bool atomicWriteFile(const fs::path& target, std::string_view content, std::string& err_out) {
      std::error_code ec;
      if (!target.parent_path().empty()) {
        fs::create_directories(target.parent_path(), ec);
        if (ec) {
          err_out = "Failed to create directory " + pathToUtf8(target.parent_path()) + ": " + ec.message();
          return false;
        }
      }
      fs::path tmp = target;
      tmp += ".tmp";
      if (!writeAllText(tmp, content)) {
        err_out = "Failed to write temporary file: " + pathToUtf8(tmp);
        return false;
      }
      fs::rename(tmp, target, ec);
      if (ec) {
        std::error_code rm_ec;
        fs::remove(tmp, rm_ec);
        err_out = "Failed to rename " + pathToUtf8(tmp) + " -> " + pathToUtf8(target) + ": " + ec.message();
        return false;
      }
      return true;
    }

  }  // namespace

  const KitRegistryEntry* KitRegistry::find(std::string_view id) const noexcept {
    for (const auto& entry : kits) {
      if (entry.id == id) {
        return &entry;
      }
    }
    return nullptr;
  }

  bool loadKitRegistry(const CliContext& ctx, KitRegistry& out, std::string& err_out) {
    // 1. $REFLET_REGISTRY_FILE
    if (const std::string env_file = std::string(trimView(getEnvVar("REFLET_REGISTRY_FILE"))); !env_file.empty()) {
      const fs::path p(env_file);
      const auto text = readAllText(p);
      if (!text) {
        err_out = "REFLET_REGISTRY_FILE not readable: " + env_file;
        return false;
      }
      return parseRegistryJson(*text, p, out, err_out);
    }

    // 2. Active cache: refletCacheDir() / "registry" / "kits.json"
    if (const fs::path rcdir = refletCacheDir(); !rcdir.empty()) {
      const fs::path cached = rcdir / "registry" / "kits.json";
      std::error_code ec;
      if (fs::is_regular_file(cached, ec) && !ec) {
        if (const auto text = readAllText(cached)) {
          if (parseRegistryJson(*text, cached, out, err_out)) {
            return true;
          }
        }
      }
      // Legacy fallback only when not running in explicit/hermetic cache mode.
      if (!hasActiveRefletCacheDirOverride()) {
        if (const fs::path cdir = cacheDir(); !cdir.empty()) {
          const fs::path legacy = cdir / "registry" / "kits.json";
          ec.clear();
          if (fs::is_regular_file(legacy, ec) && !ec) {
            if (const auto text = readAllText(legacy)) {
              if (parseRegistryJson(*text, legacy, out, err_out)) {
                return true;
              }
            }
          }
        }
      }
    }

    // 3. Sibling ../reflet-registry/kits.json
    for (const auto& parent : collectParentDirs(ctx)) {
      const fs::path cand = parent / "reflet-registry" / "kits.json";
      std::error_code ec;
      if (fs::is_regular_file(cand, ec) && !ec) {
        if (const auto text = readAllText(cand)) {
          return parseRegistryJson(*text, cand, out, err_out);
        }
      }
    }

    err_out =
        "No kit registry found. Run `reflet kit update` to fetch kits.json from GitHub, "
        "or set REFLET_REGISTRY_FILE to a local kits.json path.";
    return false;
  }

  bool updateKitRegistry(const CliContext& ctx, std::string_view url_override, std::string& err_out) {
    std::string url;
    if (!url_override.empty()) {
      url = std::string(url_override);
    } else if (const std::string env_url = std::string(trimView(getEnvVar("REFLET_REGISTRY_URL"))); !env_url.empty()) {
      url = env_url;
    } else {
      url = std::string(kDefaultRegistryUrl);
    }

    const GitHubAuthInfo auth = resolveGitHubToken();
    std::string payload;

    if (const auto curl = ctx.findTool("curl")) {
      std::vector<std::string> cmd = {pathToUtf8(*curl), "-fsSL", "--retry", "2"};
      if (auth.authenticated()) {
        cmd.push_back("-H");
        cmd.push_back("Authorization: Bearer " + auth.token);
      }
      cmd.push_back(url);
      const ProcessResult res = runProcess(cmd);
      if (!res.launched || res.exit_code != 0) {
        err_out = "Failed to fetch registry from " + url + " (curl exit " + std::to_string(res.exit_code) + ")";
        return false;
      }
      payload = res.stdout_text;
    } else if (const auto gh = ctx.findTool("gh")) {
      const ProcessResult res = runProcess({pathToUtf8(*gh), "api", url});
      if (!res.launched || res.exit_code != 0) {
        err_out = "Failed to fetch registry via gh api from " + url;
        return false;
      }
      payload = res.stdout_text;
    } else {
      err_out = "Neither curl nor gh found on PATH; cannot fetch kit registry.";
      return false;
    }

    const fs::path cdir = refletCacheDir();
    if (cdir.empty()) {
      err_out = "Unable to determine Reflet cache directory.";
      return false;
    }
    const fs::path target = cdir / "registry" / "kits.json";

    KitRegistry validated;
    if (!parseRegistryJson(payload, target, validated, err_out)) {
      return false;
    }
    if (!atomicWriteFile(target, payload, err_out)) {
      return false;
    }

    std::printf("Updated kit registry (%zu kits) -> %s\n", validated.kits.size(), pathToUtf8(target).c_str());
    return true;
  }

  std::optional<ResolvedKitPaths> resolveKitSource(const CliContext& ctx, std::string_view kit_id) {
    // Check registry entry for custom sibling_dir / upstream_manifest name if available.
    std::string sibling_name = "reflet-" + std::string(kit_id);
    std::string manifest_name = "upstream.json";
    KitRegistry reg;
    std::string reg_err;
    if (loadKitRegistry(ctx, reg, reg_err)) {
      if (const KitRegistryEntry* entry = reg.find(kit_id)) {
        if (!entry->sibling_dir.empty()) {
          sibling_name = entry->sibling_dir;
        }
        if (!entry->upstream_manifest.empty()) {
          manifest_name = entry->upstream_manifest;
        }
      }
    }

    // 1. Sibling standalone repository (e.g. ../reflet-material)
    for (const auto& parent : collectParentDirs(ctx)) {
      const fs::path repo = parent / sibling_name;
      std::error_code ec;
      if (!fs::is_directory(repo, ec) || ec) {
        continue;
      }
      ResolvedKitPaths resolved;
      resolved.repo_root = repo;
      resolved.is_external_sibling = true;
      const fs::path nested_kit = repo / "reflet_kits" / kit_id;
      resolved.kit_dir = (fs::is_directory(nested_kit, ec) && !ec) ? nested_kit : repo;
      const fs::path root_manifest = repo / manifest_name;
      ec.clear();
      const fs::path nested_manifest = resolved.kit_dir / manifest_name;
      if (fs::is_regular_file(root_manifest, ec) && !ec) {
        resolved.manifest_path = root_manifest;
      } else if (ec.clear(), fs::is_regular_file(nested_manifest, ec) && !ec) {
        resolved.manifest_path = nested_manifest;
      } else {
        resolved.manifest_path = root_manifest;
      }
      return resolved;
    }

    // 2. In-tree kit inside the Reflet engine repository
    if (const auto root = ctx.resolveRefletRoot()) {
      const fs::path kit_dir = *root / "reflet_kits" / kit_id;
      std::error_code ec;
      if (fs::is_directory(kit_dir, ec) && !ec) {
        ResolvedKitPaths resolved;
        resolved.repo_root = *root;
        resolved.kit_dir = kit_dir;
        resolved.manifest_path = kit_dir / manifest_name;
        resolved.is_external_sibling = false;
        return resolved;
      }
    }

    return std::nullopt;
  }

}  // namespace reflet::cli

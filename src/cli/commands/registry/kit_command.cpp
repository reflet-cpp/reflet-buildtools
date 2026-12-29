#include "cli/commands/registry/kit_command.h"

#include "cli/commands/assets/assets_command.h"
#include "cli/commands/project/config_command.h"
#include "cli/github/registry/kit_manifest.h"
#include "cli/github/registry/registry.h"
#include "cli/github/release/upstream.h"
#include "cli/platform/paths.h"
#include "cli/platform/process.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;

    bool syncProjectFiles(const CliContext& ctx, const fs::path& toml_path, std::string& err_out) {
      const fs::path proj_dir = toml_path.parent_path().empty() ? fs::path(".") : toml_path.parent_path();
      if (!syncConfigFile(toml_path, proj_dir / "reflet.config.cmake", err_out)) {
        return false;
      }
      return syncKitsCmakeFile(ctx, toml_path, proj_dir / "reflet.kits.cmake", err_out);
    }

  }  // namespace

  int runKitListCommand(const CliContext& ctx) {
    KitRegistry reg;
    std::string err;
    if (!loadKitRegistry(ctx, reg, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }

    std::printf("Available Reflet kits (registry: %s):\n", pathToUtf8(reg.source_path).c_str());
    for (const auto& k : reg.kits) {
      const auto resolved = resolveKitSource(ctx, k.id);
      std::string origin = k.repo;
      if (fs::is_directory(fs::path("kits") / k.id)) {
        origin = "submodule";
      } else if (resolved) {
        origin = resolved->is_external_sibling ? "sibling" : "local";
      }
      const std::string target = k.cmake_target.empty() ? "-" : k.cmake_target;
      std::printf("  %-14s %-24s [%s] %s\n", k.id.c_str(), target.c_str(), origin.c_str(), k.description.c_str());
    }

    std::error_code ec;
    if (fs::is_regular_file("reflet.toml", ec) && !ec) {
      toml::table doc;
      std::string terr;
      if (loadTomlFile("reflet.toml", doc, terr)) {
        const auto customs = loadCustomKitsFromToml(doc);
        if (!customs.empty()) {
          std::printf("\nCustom kits (reflet.toml):\n");
          for (const auto& ck : customs) {
            const std::string loc = !ck.path.empty() ? ck.path : ck.repo;
            std::printf("  %-14s %-24s [%s] %s\n", ck.id.c_str(), ck.cmake_target.c_str(), ck.source.c_str(),
                        loc.c_str());
          }
        }
      }
    }
    return 0;
  }

  int runKitUpdateCommand(const CliContext& ctx, std::string_view url_override) {
    std::string err;
    if (!updateKitRegistry(ctx, url_override, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    return 0;
  }

  int runKitAddCommand(const CliContext& ctx,
                       std::string_view spec,
                       std::string_view source,
                       std::string_view ref_override,
                       std::string_view id_override,
                       std::string_view target_override,
                       std::string_view toml_file) {
    const fs::path toml_path(toml_file);
    const fs::path proj_dir = toml_path.parent_path().empty() ? fs::path(".") : toml_path.parent_path();
    const auto text = readAllText(toml_path);
    if (!text) {
      std::fprintf(stderr, "ERROR: Cannot read %.*s. Run inside a Reflet app project.\n",
                   static_cast<int>(toml_file.size()), toml_file.data());
      return 1;
    }

    toml::table doc;
    std::string err;
    if (!parseTomlText(*text, doc, err)) {
      std::fprintf(stderr, "ERROR: Failed parsing %.*s: %s\n", static_cast<int>(toml_file.size()), toml_file.data(),
                   err.c_str());
      return 1;
    }

    // Check if spec is a local path or git URL (unofficial / custom kit flow).
    const bool treat_as_git = isGitUrl(spec);
    const bool treat_as_path = isPathLike(spec);
    if (treat_as_git || treat_as_path) {
      CustomKitEntry entry;
      std::string kerr;
      KitManifest manifest;

      if (treat_as_path) {
        std::error_code ec;
        const fs::path raw_p(spec);
        const fs::path abs_dir = fs::weakly_canonical(raw_p.is_absolute() ? raw_p : (proj_dir / raw_p), ec);
        const fs::path kit_dir = ec ? raw_p : abs_dir;
        if (!fs::is_directory(kit_dir, ec) || ec) {
          std::fprintf(stderr, "ERROR: Local kit directory not found: %s\n", pathToUtf8(kit_dir).c_str());
          return 1;
        }
        const bool has_manifest = fs::is_regular_file(kit_dir / "reflet-kit.toml", ec) && !ec;
        if (has_manifest) {
          if (!loadKitManifest(kit_dir, manifest, kerr)) {
            std::fprintf(stderr, "ERROR: %s\n", kerr.c_str());
            return 1;
          }
        } else {
          if (!inferKitFromCMake(kit_dir, id_override, target_override, manifest, kerr)) {
            std::fprintf(stderr, "ERROR: %s\n", kerr.c_str());
            return 1;
          }
        }

        entry.id = id_override.empty() ? manifest.id : std::string(id_override);
        entry.source = "local";
        entry.path = pathToGenericUtf8(kit_dir);
        entry.cmake_target = target_override.empty() ? manifest.cmake_target : std::string(target_override);
        entry.cmake_package = manifest.cmake_package;
        entry.headers_prefix = manifest.headers_prefix;
        entry.version = manifest.version;
      } else {
        // Git URL: derive provisional id, optionally clone as submodule into kits/<id>.
        std::string url_str(spec);
        std::string derived = std::string(id_override);
        if (derived.empty()) {
          std::string base = url_str;
          while (!base.empty() && base.back() == '/') {
            base.pop_back();
          }
          const std::size_t slash = base.find_last_of("/:");
          derived = (slash == std::string::npos) ? base : base.substr(slash + 1u);
          if (derived.size() > 4u && derived.substr(derived.size() - 4u) == ".git") {
            derived.resize(derived.size() - 4u);
          }
          if (derived.rfind("reflet-", 0) == 0 && derived.size() > 7u) {
            derived = derived.substr(7u);
          }
          derived = toLowerAscii(derived);
        }

        entry.id = derived;
        entry.repo = url_str;
        entry.ref = std::string(ref_override);
        entry.source = (source == "submodule") ? "submodule" : "git";
        entry.cmake_target = std::string(target_override);

        if (source == "submodule") {
          const fs::path sub_rel = fs::path("kits") / entry.id;
          const fs::path sub_abs = proj_dir / sub_rel;
          std::error_code gec;
          if (fs::exists(proj_dir / ".git", gec) && !gec && !fs::exists(sub_abs, gec)) {
            if (const auto git = ctx.findTool("git")) {
              ProcessOptions popts;
              popts.cwd = pathToUtf8(proj_dir);
              std::vector<std::string> cmd = {pathToUtf8(*git), "submodule", "add"};
              if (!entry.ref.empty()) {
                cmd.push_back("-b");
                cmd.push_back(entry.ref);
              }
              cmd.push_back(entry.repo);
              cmd.push_back(pathToGenericUtf8(sub_rel));
              const ProcessResult res = runProcess(cmd, popts);
              if (!res.launched || res.exit_code != 0) {
                std::fprintf(stderr, "WARNING: git submodule add failed (exit %d); recording repo URL.\n",
                             res.exit_code);
              } else {
                entry.path = pathToGenericUtf8(sub_rel);
                std::printf("Added git submodule %s -> %s\n", entry.repo.c_str(), entry.path.c_str());
              }
            }
          }
          if (!entry.path.empty() && fs::is_directory(sub_abs, gec)) {
            if (fs::is_regular_file(sub_abs / "reflet-kit.toml", gec) && loadKitManifest(sub_abs, manifest, kerr)) {
              if (target_override.empty()) {
                entry.cmake_target = manifest.cmake_target;
              }
              entry.cmake_package = manifest.cmake_package;
              entry.headers_prefix = manifest.headers_prefix;
              entry.version = manifest.version;
            } else if (target_override.empty() && inferKitFromCMake(sub_abs, entry.id, {}, manifest, kerr)) {
              entry.cmake_target = manifest.cmake_target;
            }
          }
        } else {
          // Probe manifest/CMake via temporary shallow clone when possible so cmake_target is accurate.
          if (const auto git = ctx.findTool("git")) {
            const fs::path probe = fs::temp_directory_path() / ("reflet_kit_probe_" + entry.id);
            std::error_code tec;
            fs::remove_all(probe, tec);
            std::vector<std::string> cmd = {pathToUtf8(*git), "clone", "--depth=1"};
            if (!entry.ref.empty()) {
              cmd.push_back("--branch");
              cmd.push_back(entry.ref);
            }
            cmd.push_back(entry.repo);
            cmd.push_back(pathToUtf8(probe));
            const ProcessResult res = runProcess(cmd);
            if (res.launched && res.exit_code == 0) {
              if (fs::is_regular_file(probe / "reflet-kit.toml", tec) && loadKitManifest(probe, manifest, kerr)) {
                if (id_override.empty()) {
                  entry.id = manifest.id;
                }
                if (target_override.empty()) {
                  entry.cmake_target = manifest.cmake_target;
                }
                entry.cmake_package = manifest.cmake_package;
                entry.headers_prefix = manifest.headers_prefix;
                entry.version = manifest.version;
              } else if (target_override.empty() && inferKitFromCMake(probe, entry.id, {}, manifest, kerr)) {
                entry.cmake_target = manifest.cmake_target;
              }
            }
            fs::remove_all(probe, tec);
          }
        }
      }

      if (!upsertCustomKitInToml(toml_path, entry, err)) {
        std::fprintf(stderr, "ERROR: %s\n", err.c_str());
        return 1;
      }
      if (!syncProjectFiles(ctx, toml_path, err)) {
        std::fprintf(stderr, "ERROR: %s\n", err.c_str());
        return 1;
      }
      std::printf("Added custom kit '%s' (source=%s, target=%s) and updated reflet.kits.cmake.\n", entry.id.c_str(),
                  entry.source.c_str(), entry.cmake_target.c_str());
      return 0;
    }

    // Registered kit ID flow
    std::vector<std::string> enabled;
    if (const auto* arr = doc.at_path("kits.enabled").as_array()) {
      for (const auto& elem : *arr) {
        if (auto s = elem.value<std::string>()) {
          if (toLowerAscii(*s) != "none") {
            enabled.push_back(*s);
          }
        }
      }
    }

    const std::string target_kit(spec);
    if (std::find(enabled.begin(), enabled.end(), target_kit) != enabled.end()) {
      std::printf("Kit '%s' is already enabled in %.*s.\n", target_kit.c_str(), static_cast<int>(toml_file.size()),
                  toml_file.data());
      return 0;
    }
    enabled.push_back(target_kit);

    std::string new_arr = "enabled = [";
    for (std::size_t i = 0; i < enabled.size(); ++i) {
      if (i > 0) {
        new_arr += ", ";
      }
      new_arr += "\"" + enabled[i] + "\"";
    }
    new_arr += "]";

    std::string updated = *text;
    const std::size_t kits_hdr = updated.find("[kits]");
    if (kits_hdr != std::string::npos) {
      const std::size_t en_pos = updated.find("enabled", kits_hdr);
      const std::size_t next_sec = updated.find("\n[", kits_hdr + 6u);
      if (en_pos != std::string::npos && (next_sec == std::string::npos || en_pos < next_sec)) {
        const std::size_t eol = updated.find('\n', en_pos);
        updated.replace(en_pos, (eol == std::string::npos ? updated.size() : eol) - en_pos, new_arr);
      } else {
        const std::size_t eol = updated.find('\n', kits_hdr);
        updated.insert(eol == std::string::npos ? updated.size() : eol + 1u, new_arr + "\n");
      }
    } else {
      if (!updated.empty() && updated.back() != '\n') {
        updated.push_back('\n');
      }
      updated += "\n[kits]\nsource = \"" + std::string(source) + "\"\n" + new_arr + "\n";
    }

    if (!writeAllText(toml_path, updated)) {
      std::fprintf(stderr, "ERROR: Failed to update %.*s\n", static_cast<int>(toml_file.size()), toml_file.data());
      return 1;
    }
    if (!syncProjectFiles(ctx, toml_path, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    if (toLowerAscii(target_kit) == "material") {
      if (!syncKitAssetsFromToml(ctx, toml_path, err)) {
        std::fprintf(stderr, "WARNING: Kit added, but automatic symbol font sync failed: %s\n", err.c_str());
      }
    }
    if (source == "submodule") {
      KitRegistry reg;
      std::string rerr;
      if (loadKitRegistry(ctx, reg, rerr)) {
        if (const KitRegistryEntry* entry = reg.find(target_kit);
            entry && !entry->repo.empty() && entry->repo != "in-tree") {
          std::error_code gec;
          if (fs::exists(proj_dir / ".git", gec) && !gec) {
            if (const auto git = ctx.findTool("git")) {
              ProcessOptions popts;
              popts.cwd = pathToUtf8(proj_dir);
              const std::string sub_path = "kits/" + target_kit;
              const ProcessResult res =
                  runProcess({pathToUtf8(*git), "submodule", "add", entry->repo, sub_path}, popts);
              if (!res.launched || res.exit_code != 0) {
                std::fprintf(stderr, "WARNING: git submodule add %s %s failed (exit %d); config updated.\n",
                             entry->repo.c_str(), sub_path.c_str(), res.exit_code);
              } else {
                std::printf("Added git submodule %s -> %s\n", entry->repo.c_str(), sub_path.c_str());
              }
            }
          }
        }
      }
    }
    std::printf("Added kit '%s' (source=%.*s) and synced reflet.config.cmake + reflet.kits.cmake.\n",
                target_kit.c_str(), static_cast<int>(source.size()), source.data());
    return 0;
  }

  int runKitRemoveCommand(const CliContext& ctx,
                          std::string_view kit_id,
                          bool delete_files,
                          std::string_view toml_file) {
    const fs::path toml_path(toml_file);
    const fs::path proj_dir = toml_path.parent_path().empty() ? fs::path(".") : toml_path.parent_path();

    std::optional<CustomKitEntry> removed_custom;
    bool removed_any = false;
    std::string err;
    if (!removeKitFromToml(toml_path, kit_id, removed_custom, removed_any, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    if (!removed_any) {
      std::printf("Kit '%.*s' is not present in %.*s.\n", static_cast<int>(kit_id.size()), kit_id.data(),
                  static_cast<int>(toml_file.size()), toml_file.data());
      return 0;
    }

    const fs::path kit_sub = proj_dir / "kits" / std::string(kit_id);
    std::error_code ec;
    if (fs::exists(kit_sub, ec) && !ec) {
      if (delete_files) {
        fs::remove_all(kit_sub, ec);
        if (ec) {
          std::fprintf(stderr, "WARNING: Failed removing %s: %s\n", pathToUtf8(kit_sub).c_str(), ec.message().c_str());
        } else {
          std::printf("Removed directory %s\n", pathToUtf8(kit_sub).c_str());
        }
      } else {
        std::printf("Note: %s still exists on disk (pass --delete to remove it).\n", pathToUtf8(kit_sub).c_str());
      }
    }

    if (!syncProjectFiles(ctx, toml_path, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    std::printf("Removed kit '%.*s' and updated reflet.config.cmake + reflet.kits.cmake.\n",
                static_cast<int>(kit_id.size()), kit_id.data());
    return 0;
  }

  int runKitGenerateCommand(const CliContext& ctx, std::string_view kit, bool check_only) {
    return upstreamGenerate(ctx, kit, check_only);
  }

  int runKitPlanCommand(const CliContext& ctx, std::string_view kit, std::string_view track_filter, bool json_out) {
    return upstreamPlan(ctx, kit, track_filter, json_out);
  }

  int runKitSubcommand(const CliContext& ctx, std::string_view sub, std::string_view kit) {
    if (sub == "status") {
      return upstreamStatus(ctx, kit);
    }
    if (sub == "verify-map") {
      return upstreamVerifyMap(ctx, kit);
    }
    if (sub == "history") {
      return upstreamHistory(ctx, kit);
    }
    if (sub == "check") {
      return upstreamCheck(ctx, kit);
    }
    std::fprintf(stderr, "ERROR: Unknown kit subcommand: %.*s\n", static_cast<int>(sub.size()), sub.data());
    return 1;
  }

}  // namespace reflet::cli

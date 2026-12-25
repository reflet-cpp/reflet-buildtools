#include "commands/kit_command.h"

#include "commands/config_command.h"
#include "github/registry.h"
#include "github/upstream.h"
#include "platform/paths.h"
#include "platform/process.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;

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
                       std::string_view kit_name,
                       std::string_view source,
                       std::string_view toml_file) {
    const fs::path toml_path(toml_file);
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

    const std::string target_kit(kit_name);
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
    std::string sync_err;
    const fs::path out_cfg = toml_path.parent_path() / "reflet.config.cmake";
    if (!syncConfigFile(toml_path, out_cfg, sync_err)) {
      std::fprintf(stderr, "ERROR: %s\n", sync_err.c_str());
      return 1;
    }
    if (source == "submodule") {
      KitRegistry reg;
      std::string rerr;
      if (loadKitRegistry(ctx, reg, rerr)) {
        if (const KitRegistryEntry* entry = reg.find(target_kit);
            entry && !entry->repo.empty() && entry->repo != "in-tree") {
          std::error_code gec;
          const fs::path proj_dir = toml_path.parent_path().empty() ? fs::path(".") : toml_path.parent_path();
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
    std::printf("Added kit '%s' (source=%.*s) and synced %s.\n", target_kit.c_str(), static_cast<int>(source.size()),
                source.data(), pathToUtf8(out_cfg).c_str());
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

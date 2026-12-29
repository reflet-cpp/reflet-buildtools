#pragma once

/// @file font_command.h
/// @brief `reflet font` subcommands — multi-source font manager plus `bake-fmts`.

#include "cli/assets/fonts/font_registry.h"
#include "cli/base/cli_context.h"

#include <string>
#include <vector>

namespace reflet::cli {

  struct FontSearchOptions {
    std::string query;
    std::string source{"all"};
    std::string subset;
    std::size_t limit{20};
    std::string toml_path{"reflet.toml"};
  };

  struct FontAddOptions {
    std::string family_or_url;
    std::string weights{"400,700"};
    bool italic{false};
    std::string subsets{"latin"};
    std::string source{"auto"};
    bool make_default{false};
    std::string out_dir;  ///< Empty keeps `[fonts].dir` (default `assets/fonts`).
    std::string toml_path{"reflet.toml"};
  };

  struct FontRemoveOptions {
    std::string family;
    bool delete_files{false};
    std::string toml_path{"reflet.toml"};
  };

  struct FontSyncOptions {
    std::string out_dir;  ///< Empty keeps `[fonts].dir` (default `assets/fonts`).
    std::string toml_path{"reflet.toml"};
  };

  [[nodiscard]] int runFontBakeFmtsCommand(const std::string& bin_path,
                                           const std::string& json_path,
                                           const std::string& out_path,
                                           const std::vector<std::string>& generate_cmd);

  [[nodiscard]] int runFontSearchCommand(const CliContext& ctx,
                                         const FontSearchOptions& opts,
                                         const FontRegistryOptions& reg_opts = FontRegistryOptions::fromEnvironment());

  [[nodiscard]] int runFontAddCommand(const CliContext& ctx,
                                      const FontAddOptions& opts,
                                      const FontRegistryOptions& reg_opts = FontRegistryOptions::fromEnvironment());

  [[nodiscard]] int runFontListCommand(const std::string& toml_path = "reflet.toml");

  [[nodiscard]] int runFontRemoveCommand(const FontRemoveOptions& opts);

  [[nodiscard]] int runFontDefaultCommand(const std::string& family, const std::string& toml_path = "reflet.toml");

  [[nodiscard]] int runFontSyncCommand(const CliContext& ctx,
                                       const FontSyncOptions& opts,
                                       const FontRegistryOptions& reg_opts = FontRegistryOptions::fromEnvironment());

  [[nodiscard]] int runFontSourcesListCommand(
      const std::string& toml_path = "reflet.toml",
      const FontRegistryOptions& reg_opts = FontRegistryOptions::fromEnvironment());

  [[nodiscard]] int runFontSourcesAddCommand(
      const std::string& name,
      const std::string& url,
      const FontRegistryOptions& reg_opts = FontRegistryOptions::fromEnvironment());

  [[nodiscard]] int runFontSourcesRemoveCommand(
      const std::string& name,
      const FontRegistryOptions& reg_opts = FontRegistryOptions::fromEnvironment());

}  // namespace reflet::cli

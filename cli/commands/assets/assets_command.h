#pragma once

/// @file assets_command.h
/// @brief `reflet assets <fetch|strip|pack|clean>` command handlers.

#include "cli/base/cli_context.h"
#include "compiler/pack/fpak_packer.h"

#include <filesystem>
#include <string>
#include <vector>

namespace reflet::cli {

  struct AssetsFetchOptions {
    std::string kit{"material"};
    std::string out_dir{};
    std::string track{};
    bool force{false};
    bool keep_old{false};
  };

  struct AssetsStripOptions {
    std::vector<std::string> src_dirs{};
    std::string out_dir{};
    std::string icons_font{};
    std::string text_font{};
    std::string ranges{"U+0020-007E"};
    std::string extra_icons{};
    std::string variations{};
    std::string codepoints_file{};
    std::string emit_header{};
    bool allow_unstripped{false};
  };

  struct AssetsIconsOptions {
    std::string source{};
    std::string foreground{};
    std::string monochrome{};
    std::string background{};
    std::string theme_color{};
    bool adaptive{true};
    bool adaptive_explicit{false};
    std::string platforms{};
    std::string project_dir{"."};
    std::string config_file{"reflet.toml"};
  };

  struct AssetsSyncOptions {
    std::string project_dir{"."};
    std::string output{"reflet.assets.lock"};
  };

  [[nodiscard]] int runAssetsFetchCommand(const CliContext& ctx, const AssetsFetchOptions& opts);
  [[nodiscard]] int runAssetsStripCommand(const CliContext& ctx, const AssetsStripOptions& opts);
  [[nodiscard]] int runAssetsPackCommand(const std::string& in_dir,
                                         const std::string& kind,
                                         reflet::compiler::PackOptions pack_opts);
  [[nodiscard]] int runAssetsCleanCommand(const CliContext& ctx, const std::string& dir);
  [[nodiscard]] int runAssetsIconsCommand(const CliContext& ctx, const AssetsIconsOptions& opts);
  [[nodiscard]] int runAssetsSyncCommand(const CliContext& ctx, const AssetsSyncOptions& opts);

  /// @brief Automatically downloads (into cache) and subsets kit symbol fonts declared in `reflet.toml`.
  [[nodiscard]] bool syncKitAssetsFromToml(const CliContext& ctx,
                                           const std::filesystem::path& toml_path,
                                           std::string& err_out);

}  // namespace reflet::cli

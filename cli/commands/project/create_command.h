#pragma once

/// @file create_command.h
/// @brief `reflet create <name>` — scaffolds a new Reflet application project from `.inja` templates.

#include "cli/base/cli_context.h"

#include <filesystem>
#include <string>
#include <vector>

namespace reflet::cli {

  struct CreateOptions {
    std::string name;
    std::string parent_dir{"."};
    std::string tmpl{"app"};
    std::string preset{};
    std::vector<std::string> kits{};
    bool kits_specified{false};
    std::string kit_source{"local"};
    bool kit_source_explicit{false};
    std::string toolchain_storage{"global"};
    std::string cache_dir{".reflet"};
    bool local_cache{false};
    bool init_submodules{false};
    std::string assets_mode{"fpak"};
    bool strip_fonts{false};
    bool no_default_font{false};
    bool traceql{false};
    bool ota{false};
    std::string reflet_path{};
    std::string platforms{};
    std::string org{"com.example"};
  };

  [[nodiscard]] int runCreateCommand(const CliContext& ctx, const CreateOptions& opts);

  /// @brief Regenerates `cmake/reflet_bootstrap.cmake` from `reflet.toml` without touching user `CMakeLists.txt`.
  [[nodiscard]] bool syncBootstrapCmakeFromToml(const CliContext& ctx,
                                                const std::filesystem::path& toml_path,
                                                std::string& err_out);

}  // namespace reflet::cli

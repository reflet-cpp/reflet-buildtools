#pragma once

/// @file kit_command.h
/// @brief `reflet kit <list|update|add|status|check|generate|plan|verify-map|history>` and `reflet upstream` alias.

#include "cli/base/cli_context.h"

#include <string_view>

namespace reflet::cli {

  [[nodiscard]] int runKitListCommand(const CliContext& ctx);
  [[nodiscard]] int runKitUpdateCommand(const CliContext& ctx, std::string_view url_override);
  [[nodiscard]] int runKitAddCommand(const CliContext& ctx,
                                     std::string_view spec,
                                     std::string_view source,
                                     std::string_view ref_override,
                                     std::string_view id_override,
                                     std::string_view target_override,
                                     std::string_view toml_file);
  [[nodiscard]] int runKitRemoveCommand(const CliContext& ctx,
                                        std::string_view kit_id,
                                        bool delete_files,
                                        std::string_view toml_file);
  [[nodiscard]] int runKitGenerateCommand(const CliContext& ctx, std::string_view kit, bool check_only);
  [[nodiscard]] int runKitPlanCommand(const CliContext& ctx,
                                      std::string_view kit,
                                      std::string_view track_filter,
                                      bool json_out);
  [[nodiscard]] int runKitSubcommand(const CliContext& ctx, std::string_view sub, std::string_view kit);

}  // namespace reflet::cli

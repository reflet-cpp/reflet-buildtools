#pragma once

/// @file release_command.h
/// @brief `reflet release create` — records a base release manifest & SHA-256 via `nlohmann/json`.

#include <cstdint>
#include <string>

namespace reflet::cli {

  struct ReleaseCreateOptions {
    std::string version{};
    std::string base_fpak{};
    std::string out_dir{".reflet/releases"};
    std::string channel{"stable"};
    uint32_t engine_abi{1u};
    uint32_t kit_abi{1u};
    std::string design_schema{"0"};
    std::string ui_schema{"0"};
    std::string host_api_hash{"0"};
    std::string ed25519_key{};
  };

  [[nodiscard]] int runReleaseCreateCommand(const ReleaseCreateOptions& opts);

}  // namespace reflet::cli

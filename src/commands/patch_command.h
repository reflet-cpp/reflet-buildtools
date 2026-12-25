#pragma once

/// @file patch_command.h
/// @brief `reflet patch <keygen|create|inspect|verify>` — Ed25519/HMAC `.rpatch` tooling.

#include <cstdint>
#include <string>

namespace reflet::cli {

  struct PatchCreateOptions {
    std::string base_path{};
    std::string new_path{};
    std::string out_path{};
    std::string platform{};
    std::string kind{"assets"};
    std::string hmac_key{};
    std::string ed25519_key{};
    std::string compression{"auto"};  // auto | zstd | lzma | none
    bool no_delta{false};
    std::string design_path{};
    std::string ui_path{};
    std::string native_module_path{};
    std::string channel{"stable"};
    uint32_t patch_number{0u};
    uint32_t min_abi{1u};
    uint32_t contract_engine_abi{1u};
    uint32_t contract_kit_abi{1u};
    std::string contract_design_schema{"0"};
    std::string contract_ui_schema{"0"};
    std::string contract_host_api_hash{"0"};
    std::string contract_min_host{"0.0.0"};
    std::string contract_max_host{"65535.65535.65535"};
  };

  struct PatchVerifyOptions {
    std::string file_path{};
    std::string base_path{};
    std::string hmac_key{};
    std::string ed25519_pub{};
    std::string platform{};
    bool has_engine_abi{false};
    uint32_t engine_abi{1u};
    bool has_kit_abi{false};
    uint32_t kit_abi{1u};
    std::string host_version{};
  };

  [[nodiscard]] int runPatchKeygenCommand(const std::string& out_dir);
  [[nodiscard]] int runPatchCreateCommand(const PatchCreateOptions& opts);
  [[nodiscard]] int runPatchInspectCommand(const std::string& file_path,
                                           const std::string& hmac_key,
                                           const std::string& ed25519_pub = {});
  [[nodiscard]] int runPatchVerifyCommand(const PatchVerifyOptions& opts);

}  // namespace reflet::cli

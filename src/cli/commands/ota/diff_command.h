#pragma once

/// @file diff_command.h
/// @brief `reflet diff` and `reflet apply` — arbitrary file/directory delta patching via `.fpatch` (`.fpak`).

#include <string>

namespace reflet::cli {

  struct DiffOptions {
    std::string base_path{};
    std::string new_path{};
    std::string out_path{};
    std::string version{};
    std::string base_version{};
    std::string compression{"auto"};  // auto | zstd | lzma | none
    bool no_delta{false};
    std::string ed25519_key{};
    std::string hmac_key{};
  };

  struct ApplyOptions {
    std::string patch_path{};
    std::string target_path{};
    std::string ed25519_pub{};
    std::string hmac_key{};
    std::string backup_dir{};
    bool dry_run{false};
  };

  [[nodiscard]] int runDiffCommand(const DiffOptions& opts);
  [[nodiscard]] int runApplyCommand(const ApplyOptions& opts);

}  // namespace reflet::cli

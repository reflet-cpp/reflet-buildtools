#pragma once

/// @file publish_client.h
/// @brief HTTP & GitHub Releases publishing helpers for `reflet-ota-server` (via `curl` / `gh`).

#include "base/cli_context.h"

#include <cstdint>
#include <string>
#include <string_view>

namespace reflet::cli {

  struct ReleasePublishOptions {
    std::string server{};
    std::string token{};
    std::string app_id{};
    std::string app_name{};
    std::string channel{"stable"};
    std::string version{};
    std::string platform{};
    std::string arch{};
    std::string file_path{};
    std::string ed25519_pub{};
    std::string github_release{};  // owner/repo
    std::string tag{};
  };

  struct PatchPublishOptions {
    std::string server{};
    std::string token{};
    std::string app_id{};
    std::string channel{"stable"};
    std::string version{};
    std::string platform{};
    std::string arch{};
    std::string file_path{};
    uint32_t patch_number{0u};
    uint32_t rollout_pct{100u};
    bool is_delta{false};
    std::string compression{"none"};  // none | zstd | lzma | auto
    std::string ed25519_pub{};
    std::string ed25519_sig{};
    std::string github_release{};  // owner/repo
    std::string tag{};
  };

  struct PatchRolloutOptions {
    std::string server{};
    std::string token{};
    std::string patch_id{};
    uint32_t pct{100u};
  };

  struct PatchRollbackOptions {
    std::string server{};
    std::string token{};
    std::string patch_id{};
  };

  [[nodiscard]] int runReleasePublishCommand(const CliContext& ctx, const ReleasePublishOptions& opts);
  [[nodiscard]] int runPatchPublishCommand(const CliContext& ctx, const PatchPublishOptions& opts);
  [[nodiscard]] int runPatchRolloutCommand(const CliContext& ctx, const PatchRolloutOptions& opts);
  [[nodiscard]] int runPatchRollbackCommand(const CliContext& ctx, const PatchRollbackOptions& opts);

}  // namespace reflet::cli

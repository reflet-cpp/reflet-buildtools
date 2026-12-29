#include "cli/github/release/publish_client.h"

#include "cli/github/auth/auth.h"
#include "cli/platform/paths.h"
#include "cli/platform/process.h"
#include "compiler/util/hex.h"
#include "compiler/util/schema_registry.h"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fpak/ed25519.hpp>
#include <fpak/hash.hpp>
#include <nlohmann/json.hpp>
#include <set>
#include <system_error>
#include <vector>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;
    using json = nlohmann::json;

    std::string resolveAuthToken(std::string_view explicit_tok) {
      if (!explicit_tok.empty()) {
        return std::string(explicit_tok);
      }
      if (const std::string env_tok = std::string(trimView(getEnvVar("REFLET_OTA_TOKEN"))); !env_tok.empty()) {
        return env_tok;
      }
      return {};
    }

    std::string trimTrailingSlash(std::string_view url) {
      std::string out(url);
      while (!out.empty() && out.back() == '/') {
        out.pop_back();
      }
      return out;
    }

    bool uploadToGitHubRelease(const CliContext& ctx,
                               const std::string& repo,
                               const std::string& tag,
                               const fs::path& file_path,
                               std::string& download_url_out,
                               std::string& err_out) {
      const auto gh = ctx.findTool("gh");
      if (!gh) {
        err_out = "`gh` CLI is required for --github-release uploads.";
        return false;
      }
      const std::string fname = pathToUtf8(file_path.filename());
      const std::vector<std::string> cmd = {pathToUtf8(*gh),       "release", "upload", tag,
                                            pathToUtf8(file_path), "--repo",  repo,     "--clobber"};
      const ProcessResult res = runProcess(cmd);
      if (!res.launched || res.exit_code != 0) {
        err_out = "gh release upload failed: " +
                  std::string(trimView(res.stderr_text.empty() ? res.stdout_text : res.stderr_text));
        return false;
      }
      download_url_out = "https://github.com/" + repo + "/releases/download/" + tag + "/" + fname;
      return true;
    }

    bool curlJsonRequest(const CliContext& ctx,
                         const std::string& method,
                         const std::string& url,
                         const std::string& token,
                         const std::string& json_body,
                         std::string& response_out,
                         int& http_status_out,
                         std::string& err_out) {
      const auto curl = ctx.findTool("curl");
      if (!curl) {
        err_out = "curl not found on PATH.";
        return false;
      }
      std::vector<std::string> cmd = {
          pathToUtf8(*curl), "-sS", "-w", "\n%{http_code}", "-X", method, "-H", "Content-Type: application/json"};
      if (!token.empty()) {
        cmd.push_back("-H");
        cmd.push_back("Authorization: Bearer " + token);
      }
      if (!json_body.empty()) {
        cmd.push_back("--data-binary");
        cmd.push_back(json_body);
      }
      cmd.push_back(url);
      const ProcessResult res = runProcess(cmd);
      if (!res.launched || res.exit_code != 0) {
        err_out = "curl failed (" + std::to_string(res.exit_code) + "): " + std::string(trimView(res.stderr_text));
        return false;
      }
      const std::size_t nl = res.stdout_text.rfind('\n');
      if (nl == std::string::npos) {
        err_out = "Unexpected curl response format.";
        return false;
      }
      response_out = res.stdout_text.substr(0u, nl);
      http_status_out = std::atoi(res.stdout_text.substr(nl + 1u).c_str());
      return true;
    }

    bool curlMultipartRequest(const CliContext& ctx,
                              const std::string& url,
                              const std::string& token,
                              const std::string& metadata_json,
                              const fs::path& file_path,
                              std::string& response_out,
                              int& http_status_out,
                              std::string& err_out) {
      const auto curl = ctx.findTool("curl");
      if (!curl) {
        err_out = "curl not found on PATH.";
        return false;
      }
      std::vector<std::string> cmd = {
          pathToUtf8(*curl),
          "-sS",
          "-w",
          "\n%{http_code}",
          "-X",
          "POST",
          "-F",
          "metadata=" + metadata_json + ";type=application/json",
          "-F",
          "file=@" + pathToUtf8(file_path) + ";type=application/octet-stream",
      };
      if (!token.empty()) {
        cmd.push_back("-H");
        cmd.push_back("Authorization: Bearer " + token);
      }
      cmd.push_back(url);
      const ProcessResult res = runProcess(cmd);
      if (!res.launched || res.exit_code != 0) {
        err_out = "curl multipart upload failed (" + std::to_string(res.exit_code) +
                  "): " + std::string(trimView(res.stderr_text));
        return false;
      }
      const std::size_t nl = res.stdout_text.rfind('\n');
      if (nl == std::string::npos) {
        err_out = "Unexpected curl response format.";
        return false;
      }
      response_out = res.stdout_text.substr(0u, nl);
      http_status_out = std::atoi(res.stdout_text.substr(nl + 1u).c_str());
      return true;
    }

    void ensureAppRegistered(const CliContext& ctx,
                             const std::string& server,
                             const std::string& token,
                             const std::string& app_id,
                             const std::string& app_name,
                             const std::string& pubkey_hex) {
      json app_body;
      app_body["app_id"] = app_id;
      app_body["name"] = app_name.empty() ? app_id : app_name;
      if (!pubkey_hex.empty()) {
        app_body["ed25519_pubkey_hex"] = pubkey_hex;
      }
      std::string resp;
      std::string err;
      int code = 0;
      static_cast<void>(curlJsonRequest(ctx, "POST", server + "/api/v1/apps", token, app_body.dump(), resp, code, err));
    }

    std::string normalizeCompressionField(std::string_view c) {
      const std::string l = toLowerAscii(c);
      if (l == "zstd" || l == "lzma") {
        return l;
      }
      return "none";
    }

    std::string isoUtcNow() {
      const std::time_t now = std::time(nullptr);
      std::tm utc{};
#if defined(_WIN32)
      gmtime_s(&utc, &now);
#else
      gmtime_r(&now, &utc);
#endif
      char buf[32]{};
      std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &utc);
      return buf;
    }

    bool atomicWriteText(const fs::path& target, std::string_view content, std::string& err_out) {
      std::error_code ec;
      if (!target.parent_path().empty()) {
        fs::create_directories(target.parent_path(), ec);
        if (ec) {
          err_out = "Failed to create directory " + pathToUtf8(target.parent_path()) + ": " + ec.message();
          return false;
        }
      }
      fs::path tmp = target;
      tmp += ".tmp";
      if (!writeAllText(tmp, content)) {
        err_out = "Failed to write " + pathToUtf8(tmp);
        return false;
      }
      fs::rename(tmp, target, ec);
      if (ec) {
        std::error_code rm_ec;
        fs::remove(tmp, rm_ec);
        err_out = "Failed to rename " + pathToUtf8(tmp) + ": " + ec.message();
        return false;
      }
      return true;
    }

    bool signStaticManifest(const fs::path& manifest_path,
                            const std::string& manifest_text,
                            const std::string& ed25519_key,
                            std::string& err_out) {
      if (ed25519_key.empty()) {
        return true;
      }
      const auto seed = reflet::compiler::loadKey32(ed25519_key, err_out);
      if (!seed) {
        return false;
      }
      const std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(manifest_text.data()),
                                           manifest_text.size());
      const auto sig = fpak::ed25519::sign(*seed, bytes);
      const std::string sig_hex = reflet::compiler::toHex(sig) + "\n";
      fs::path sig_path = manifest_path;
      sig_path += ".sig";
      return atomicWriteText(sig_path, sig_hex, err_out);
    }

    bool updateAppPolicy(const CliContext& ctx,
                         const std::string& server,
                         const std::string& token,
                         const std::string& app_id,
                         const std::string& min_supported_version,
                         const std::string& force_update_url,
                         std::string& err_out) {
      json body = json::object();
      if (!min_supported_version.empty()) {
        body["min_supported_release_version"] = min_supported_version;
      }
      if (!force_update_url.empty()) {
        body["force_update_url"] = force_update_url;
      }
      std::string resp;
      int status = 0;
      const std::string url = server + "/api/v1/apps/" + app_id + "/policy";
      if (!curlJsonRequest(ctx, "PATCH", url, token, body.dump(), resp, status, err_out)) {
        return false;
      }
      if (status < 200 || status >= 300) {
        err_out = "Policy update failed (HTTP " + std::to_string(status) + "): " + resp;
        return false;
      }
      return true;
    }

  }  // namespace

  int runReleasePublishCommand(const CliContext& ctx, const ReleasePublishOptions& opts) {
    if (opts.file_path.empty() || opts.app_id.empty() || opts.version.empty() || opts.platform.empty() ||
        opts.arch.empty()) {
      std::fprintf(stderr, "ERROR: --app-id, --version, --platform, --arch, and --file are required.\n");
      return 1;
    }
    const fs::path file_path(opts.file_path);
    const auto raw = readAllBytes(file_path);
    if (!raw) {
      std::fprintf(stderr, "ERROR: Failed to read release artifact: %s\n", opts.file_path.c_str());
      return 1;
    }
    const std::string sha_hex = reflet::compiler::toHex(fpak::Sha256::hash(*raw));

    std::string pub_hex;
    if (!opts.ed25519_pub.empty()) {
      std::string kerr;
      const auto pub = reflet::compiler::loadKey32(opts.ed25519_pub, kerr);
      if (!pub) {
        std::fprintf(stderr, "ERROR: %s\n", kerr.c_str());
        return 1;
      }
      pub_hex = reflet::compiler::toHex(*pub);
    }

    std::string artifact_url;
    if (!opts.github_release.empty()) {
      if (opts.tag.empty()) {
        std::fprintf(stderr, "ERROR: --tag is required with --github-release.\n");
        return 1;
      }
      std::string gh_err;
      if (!uploadToGitHubRelease(ctx, opts.github_release, opts.tag, file_path, artifact_url, gh_err)) {
        std::fprintf(stderr, "ERROR: %s\n", gh_err.c_str());
        return 1;
      }
      std::printf("Uploaded release artifact: %s\n", artifact_url.c_str());
    }

    if (opts.server.empty()) {
      if (artifact_url.empty()) {
        std::fprintf(stderr, "ERROR: Either --server or --github-release must be provided.\n");
        return 1;
      }
      return 0;
    }

    const std::string server = trimTrailingSlash(opts.server);
    const std::string token = resolveAuthToken(opts.token);
    ensureAppRegistered(ctx, server, token, opts.app_id, opts.app_name, pub_hex);

    json meta;
    meta["app_id"] = opts.app_id;
    meta["channel"] = opts.channel;
    meta["release_version"] = opts.version;
    meta["platform"] = opts.platform;
    meta["arch"] = opts.arch;
    meta["base_fpak_sha256"] = sha_hex;
    if (!pub_hex.empty()) {
      meta["ed25519_pubkey_hex"] = pub_hex;
    }
    if (!artifact_url.empty()) {
      meta["artifact_url"] = artifact_url;
    }

    std::string resp;
    std::string err;
    int status = 0;
    const bool ok =
        artifact_url.empty()
            ? curlMultipartRequest(ctx, server + "/api/v1/releases", token, meta.dump(), file_path, resp, status, err)
            : curlJsonRequest(ctx, "POST", server + "/api/v1/releases", token, meta.dump(), resp, status, err);
    if (!ok) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    if (status < 200 || status >= 300) {
      std::fprintf(stderr, "ERROR: Server returned HTTP %d: %s\n", status, resp.c_str());
      return 1;
    }
    std::printf("%s\n", resp.c_str());
    return 0;
  }

  int runPatchPublishCommand(const CliContext& ctx, const PatchPublishOptions& opts) {
    if (opts.file_path.empty() || opts.app_id.empty() || opts.version.empty() || opts.platform.empty() ||
        opts.arch.empty()) {
      std::fprintf(stderr, "ERROR: --app-id, --version, --platform, --arch, and --file are required.\n");
      return 1;
    }
    if (opts.rollout_pct > 100u) {
      std::fprintf(stderr, "ERROR: --rollout must be between 0 and 100.\n");
      return 1;
    }
    const fs::path file_path(opts.file_path);
    const auto raw = readAllBytes(file_path);
    if (!raw) {
      std::fprintf(stderr, "ERROR: Failed to read patch artifact: %s\n", opts.file_path.c_str());
      return 1;
    }
    const std::string sha_hex = reflet::compiler::toHex(fpak::Sha256::hash(*raw));

    std::string pub_hex;
    if (!opts.ed25519_pub.empty()) {
      std::string kerr;
      const auto pub = reflet::compiler::loadKey32(opts.ed25519_pub, kerr);
      if (!pub) {
        std::fprintf(stderr, "ERROR: %s\n", kerr.c_str());
        return 1;
      }
      pub_hex = reflet::compiler::toHex(*pub);
    }

    std::string artifact_url;
    if (!opts.github_release.empty()) {
      if (opts.tag.empty()) {
        std::fprintf(stderr, "ERROR: --tag is required with --github-release.\n");
        return 1;
      }
      std::string gh_err;
      if (!uploadToGitHubRelease(ctx, opts.github_release, opts.tag, file_path, artifact_url, gh_err)) {
        std::fprintf(stderr, "ERROR: %s\n", gh_err.c_str());
        return 1;
      }
      std::printf("Uploaded patch artifact: %s\n", artifact_url.c_str());
    }

    if (!opts.static_out.empty()) {
      if (opts.patch_number == 0u) {
        std::fprintf(stderr, "ERROR: --patch-number (>= 1) is required with --static-out.\n");
        return 1;
      }
      const fs::path static_root(opts.static_out);
      const std::string rel_patch = "patches/" + opts.version + "/" + opts.platform + "-" + opts.arch + "/patch_" +
                                    std::to_string(opts.patch_number) + ".rpatch";
      const fs::path dest_patch = static_root / fs::path(rel_patch);
      std::error_code ec;
      fs::create_directories(dest_patch.parent_path(), ec);
      if (ec) {
        std::fprintf(stderr, "ERROR: Failed to create %s: %s\n", pathToUtf8(dest_patch.parent_path()).c_str(),
                     ec.message().c_str());
        return 1;
      }
      fs::copy_file(file_path, dest_patch, fs::copy_options::overwrite_existing, ec);
      if (ec) {
        std::fprintf(stderr, "ERROR: Failed to copy patch to %s: %s\n", pathToUtf8(dest_patch).c_str(),
                     ec.message().c_str());
        return 1;
      }

      const fs::path manifest_path = static_root / "manifest.json";
      json manifest;
      if (const auto existing = readAllText(manifest_path)) {
        try {
          manifest = json::parse(*existing);
        } catch (const json::exception& e) {
          std::fprintf(stderr, "ERROR: Existing manifest.json invalid: %s\n", e.what());
          return 1;
        }
      }
      if (!manifest.is_object()) {
        manifest = json::object();
      }
      manifest["schema"] = reflet::compiler::cdnManifestSchemaVersion();
      manifest["app_id"] = opts.app_id;
      manifest["channel"] = opts.channel;
      manifest["updated_at"] = isoUtcNow();
      if (!opts.min_supported_version.empty()) {
        manifest["min_supported_release_version"] = opts.min_supported_version;
      }
      if (!opts.force_update_url.empty()) {
        manifest["force_update_url"] = opts.force_update_url;
      }
      if (!manifest.contains("releases") || !manifest["releases"].is_object()) {
        manifest["releases"] = json::object();
      }

      const std::string target_key = opts.platform + "/" + opts.arch;
      auto& rel_obj = manifest["releases"][opts.version];
      if (!rel_obj.is_object()) {
        rel_obj = json::object();
      }
      auto& tgt_obj = rel_obj[target_key];
      if (!tgt_obj.is_object()) {
        tgt_obj = json::object();
      }
      if (!tgt_obj.contains("rolled_back_patch_numbers") || !tgt_obj["rolled_back_patch_numbers"].is_array()) {
        tgt_obj["rolled_back_patch_numbers"] = json::array();
      }
      if (!tgt_obj.contains("patches") || !tgt_obj["patches"].is_array()) {
        tgt_obj["patches"] = json::array();
      }

      // Remove from rolled_back_patch_numbers if re-publishing.
      json kept_rb = json::array();
      for (const auto& v : tgt_obj["rolled_back_patch_numbers"]) {
        if (!v.is_number_unsigned() || v.get<uint32_t>() != opts.patch_number) {
          kept_rb.push_back(v);
        }
      }
      tgt_obj["rolled_back_patch_numbers"] = std::move(kept_rb);

      // Upsert patch entry sorted by number.
      json patch_entry;
      patch_entry["number"] = opts.patch_number;
      patch_entry["hash"] = sha_hex;
      if (!opts.ed25519_sig.empty()) {
        patch_entry["hash_signature"] = opts.ed25519_sig;
      }
      patch_entry["download_url"] = rel_patch;
      patch_entry["size_bytes"] = raw->size();
      patch_entry["is_delta"] = opts.is_delta;
      patch_entry["compression"] = normalizeCompressionField(opts.compression);
      patch_entry["rollout_pct"] = opts.rollout_pct;

      std::vector<json> merged_patches;
      bool replaced = false;
      for (const auto& p : tgt_obj["patches"]) {
        if (p.is_object() && p.value("number", 0u) == opts.patch_number) {
          merged_patches.push_back(patch_entry);
          replaced = true;
        } else {
          merged_patches.push_back(p);
        }
      }
      if (!replaced) {
        merged_patches.push_back(patch_entry);
      }
      std::sort(merged_patches.begin(), merged_patches.end(),
                [](const json& a, const json& b) { return a.value("number", 0u) < b.value("number", 0u); });
      tgt_obj["patches"] = std::move(merged_patches);

      const std::string out_text = manifest.dump(2) + "\n";
      std::string werr;
      if (!atomicWriteText(manifest_path, out_text, werr) ||
          !signStaticManifest(manifest_path, out_text, opts.ed25519_key, werr)) {
        std::fprintf(stderr, "ERROR: %s\n", werr.c_str());
        return 1;
      }
      std::printf("Published static patch #%u -> %s (manifest: %s%s)\n", opts.patch_number,
                  pathToUtf8(dest_patch).c_str(), pathToUtf8(manifest_path).c_str(),
                  opts.ed25519_key.empty() ? "" : ", signed .sig");
      return 0;
    }

    if (opts.server.empty()) {
      if (artifact_url.empty()) {
        std::fprintf(stderr, "ERROR: Either --server, --static-out, or --github-release must be provided.\n");
        return 1;
      }
      return 0;
    }

    const std::string server = trimTrailingSlash(opts.server);
    const std::string token = resolveAuthToken(opts.token);

    json meta;
    meta["app_id"] = opts.app_id;
    meta["channel"] = opts.channel;
    meta["release_version"] = opts.version;
    meta["platform"] = opts.platform;
    meta["arch"] = opts.arch;
    if (opts.patch_number > 0u) {
      meta["patch_number"] = opts.patch_number;
    }
    meta["kind"] = "fpak";
    meta["compression"] = normalizeCompressionField(opts.compression);
    meta["is_delta"] = opts.is_delta;
    meta["rollout_pct"] = opts.rollout_pct;
    meta["sha256"] = sha_hex;
    meta["size_bytes"] = raw->size();
    if (!pub_hex.empty()) {
      meta["ed25519_pubkey_hex"] = pub_hex;
    }
    if (!opts.ed25519_sig.empty()) {
      meta["ed25519_sig_hex"] = opts.ed25519_sig;
    }
    if (!artifact_url.empty()) {
      meta["artifact_url"] = artifact_url;
    }

    std::string resp;
    std::string err;
    int status = 0;
    const bool ok =
        artifact_url.empty()
            ? curlMultipartRequest(ctx, server + "/api/v1/patches", token, meta.dump(), file_path, resp, status, err)
            : curlJsonRequest(ctx, "POST", server + "/api/v1/patches", token, meta.dump(), resp, status, err);
    if (!ok) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    if (status < 200 || status >= 300) {
      std::fprintf(stderr, "ERROR: Server returned HTTP %d: %s\n", status, resp.c_str());
      return 1;
    }
    if (!opts.min_supported_version.empty() || !opts.force_update_url.empty()) {
      std::string perr;
      if (!updateAppPolicy(ctx, server, token, opts.app_id, opts.min_supported_version, opts.force_update_url, perr)) {
        std::fprintf(stderr, "ERROR: %s\n", perr.c_str());
        return 1;
      }
    }
    std::printf("%s\n", resp.c_str());
    return 0;
  }

  int runPatchRolloutCommand(const CliContext& ctx, const PatchRolloutOptions& opts) {
    if (opts.server.empty() || opts.patch_id.empty()) {
      std::fprintf(stderr, "ERROR: --server and --id are required.\n");
      return 1;
    }
    if (opts.pct > 100u) {
      std::fprintf(stderr, "ERROR: --pct must be between 0 and 100.\n");
      return 1;
    }
    const std::string url = trimTrailingSlash(opts.server) + "/api/v1/patches/" + opts.patch_id + "/rollout";
    json body;
    body["rollout_pct"] = opts.pct;
    std::string resp;
    std::string err;
    int status = 0;
    if (!curlJsonRequest(ctx, "PATCH", url, resolveAuthToken(opts.token), body.dump(), resp, status, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    if (status < 200 || status >= 300) {
      std::fprintf(stderr, "ERROR: Server returned HTTP %d: %s\n", status, resp.c_str());
      return 1;
    }
    std::printf("%s\n", resp.c_str());
    return 0;
  }

  int runPatchRollbackCommand(const CliContext& ctx, const PatchRollbackOptions& opts) {
    if (opts.static_rollback) {
      if (opts.static_out.empty() || opts.version.empty() || opts.platform.empty() || opts.arch.empty() ||
          opts.patch_number == 0u) {
        std::fprintf(stderr,
                     "ERROR: --static-out, --version, --platform, --arch, and --patch-number (>= 1) are required "
                     "with --static-rollback.\n");
        return 1;
      }
      const fs::path manifest_path = fs::path(opts.static_out) / "manifest.json";
      const auto existing = readAllText(manifest_path);
      if (!existing) {
        std::fprintf(stderr, "ERROR: Failed to read %s\n", pathToUtf8(manifest_path).c_str());
        return 1;
      }
      json manifest;
      try {
        manifest = json::parse(*existing);
      } catch (const json::exception& e) {
        std::fprintf(stderr, "ERROR: Invalid manifest.json: %s\n", e.what());
        return 1;
      }
      const std::string target_key = opts.platform + "/" + opts.arch;
      auto& tgt_obj = manifest["releases"][opts.version][target_key];
      if (!tgt_obj.is_object()) {
        tgt_obj = json::object();
      }
      json kept = json::array();
      if (tgt_obj.contains("patches") && tgt_obj["patches"].is_array()) {
        for (const auto& p : tgt_obj["patches"]) {
          if (!p.is_object() || p.value("number", 0u) != opts.patch_number) {
            kept.push_back(p);
          }
        }
      }
      tgt_obj["patches"] = std::move(kept);

      std::set<uint32_t> rb;
      if (tgt_obj.contains("rolled_back_patch_numbers") && tgt_obj["rolled_back_patch_numbers"].is_array()) {
        for (const auto& v : tgt_obj["rolled_back_patch_numbers"]) {
          if (v.is_number_unsigned()) {
            rb.insert(v.get<uint32_t>());
          }
        }
      }
      rb.insert(opts.patch_number);
      tgt_obj["rolled_back_patch_numbers"] = json::array();
      for (const uint32_t n : rb) {
        tgt_obj["rolled_back_patch_numbers"].push_back(n);
      }
      manifest["updated_at"] = isoUtcNow();

      const std::string out_text = manifest.dump(2) + "\n";
      std::string werr;
      if (!atomicWriteText(manifest_path, out_text, werr) ||
          !signStaticManifest(manifest_path, out_text, opts.ed25519_key, werr)) {
        std::fprintf(stderr, "ERROR: %s\n", werr.c_str());
        return 1;
      }
      std::printf("Rolled back patch #%u in %s%s\n", opts.patch_number, pathToUtf8(manifest_path).c_str(),
                  opts.ed25519_key.empty() ? "" : " (re-signed .sig)");
      return 0;
    }

    if (opts.server.empty() || opts.patch_id.empty()) {
      std::fprintf(stderr, "ERROR: --server and --id are required.\n");
      return 1;
    }
    const std::string url = trimTrailingSlash(opts.server) + "/api/v1/patches/" + opts.patch_id + "/rollback";
    std::string resp;
    std::string err;
    int status = 0;
    if (!curlJsonRequest(ctx, "POST", url, resolveAuthToken(opts.token), "{}", resp, status, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }
    if (status < 200 || status >= 300) {
      std::fprintf(stderr, "ERROR: Server returned HTTP %d: %s\n", status, resp.c_str());
      return 1;
    }
    std::printf("%s\n", resp.c_str());
    return 0;
  }

}  // namespace reflet::cli

#include "github/publish_client.h"

#include "base/hex.h"
#include "github/auth.h"
#include "platform/paths.h"
#include "platform/process.h"

#include <cstdio>
#include <filesystem>
#include <fpak/hash.hpp>
#include <nlohmann/json.hpp>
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
    const std::string sha_hex = toHex(fpak::Sha256::hash(*raw));

    std::string pub_hex;
    if (!opts.ed25519_pub.empty()) {
      std::string kerr;
      const auto pub = loadKey32(opts.ed25519_pub, kerr);
      if (!pub) {
        std::fprintf(stderr, "ERROR: %s\n", kerr.c_str());
        return 1;
      }
      pub_hex = toHex(*pub);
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
    const std::string sha_hex = toHex(fpak::Sha256::hash(*raw));

    std::string pub_hex;
    if (!opts.ed25519_pub.empty()) {
      std::string kerr;
      const auto pub = loadKey32(opts.ed25519_pub, kerr);
      if (!pub) {
        std::fprintf(stderr, "ERROR: %s\n", kerr.c_str());
        return 1;
      }
      pub_hex = toHex(*pub);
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

    if (opts.server.empty()) {
      if (artifact_url.empty()) {
        std::fprintf(stderr, "ERROR: Either --server or --github-release must be provided.\n");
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

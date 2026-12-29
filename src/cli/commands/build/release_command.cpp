#include "cli/commands/build/release_command.h"

#include "cli/platform/paths.h"
#include "compiler/util/hex.h"

#include <fpak/ed25519.hpp>
#include <fpak/hash.hpp>

#include <array>
#include <cctype>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <string_view>
#include <system_error>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;
    using json = nlohmann::json;

    bool parseSemver(std::string_view s, std::array<uint16_t, 3>& out) noexcept {
      out = {0u, 0u, 0u};
      std::size_t pos = 0;
      for (std::size_t part = 0; part < 3u; ++part) {
        const std::size_t dot = s.find('.', pos);
        const std::size_t len = (dot == std::string_view::npos) ? (s.size() - pos) : (dot - pos);
        if (len == 0u) {
          return false;
        }
        uint32_t num = 0;
        for (const char c : s.substr(pos, len)) {
          if (!std::isdigit(static_cast<unsigned char>(c))) {
            return false;
          }
          num = num * 10u + static_cast<uint32_t>(c - '0');
          if (num > 0xFFFFu) {
            return false;
          }
        }
        out[part] = static_cast<uint16_t>(num);
        if (dot == std::string_view::npos) {
          return part == 2u;
        }
        pos = dot + 1u;
      }
      return false;
    }

    bool parseU64(const std::string& s, uint64_t& out) noexcept {
      if (s.empty()) {
        return false;
      }
      char* end = nullptr;
      const unsigned long long v = std::strtoull(s.c_str(), &end, 0);
      if (end != s.c_str() + s.size()) {
        return false;
      }
      out = static_cast<uint64_t>(v);
      return true;
    }

  }  // namespace

  int runReleaseCreateCommand(const ReleaseCreateOptions& opts) {
    std::array<uint16_t, 3> parsed_ver{};
    if (!parseSemver(opts.version, parsed_ver)) {
      std::fprintf(stderr, "ERROR: --version must be a valid semver (major.minor.patch).\n");
      return 1;
    }
    if (opts.base_fpak.empty()) {
      std::fprintf(stderr, "ERROR: --base-fpak is required.\n");
      return 1;
    }

    uint64_t design_schema = 0u;
    uint64_t ui_schema = 0u;
    uint64_t host_api_hash = 0u;
    if (!parseU64(opts.design_schema, design_schema) || !parseU64(opts.ui_schema, ui_schema) ||
        !parseU64(opts.host_api_hash, host_api_hash)) {
      std::fprintf(stderr, "ERROR: Invalid schema/host-api hash value (expected decimal or 0x hex).\n");
      return 1;
    }

    const auto base_bytes = readAllBytes(fs::path(opts.base_fpak));
    if (!base_bytes) {
      std::fprintf(stderr, "ERROR: Failed to read base bundle: %s\n", opts.base_fpak.c_str());
      return 1;
    }

    const auto base_sha = fpak::Sha256::hash(*base_bytes);
    const std::string base_sha_hex = reflet::compiler::toHex(base_sha);
    const uint64_t created_utc = static_cast<uint64_t>(std::time(nullptr));

    const fs::path rel_dir = fs::path(opts.out_dir) / opts.version;
    std::error_code ec;
    fs::create_directories(rel_dir, ec);
    if (ec) {
      std::fprintf(stderr, "ERROR: Failed to create release directory: %s\n", pathToUtf8(rel_dir).c_str());
      return 1;
    }

    const fs::path dst_fpak = rel_dir / "base.fpak";
    if (!writeAllBytes(dst_fpak, *base_bytes)) {
      std::fprintf(stderr, "ERROR: Failed to write %s\n", pathToUtf8(dst_fpak).c_str());
      return 1;
    }

    json manifest;
    manifest["version"] = opts.version;
    manifest["channel"] = opts.channel;
    manifest["base_fpak"] = "base.fpak";
    manifest["base_release_sha256"] = base_sha_hex;
    manifest["engine_abi"] = opts.engine_abi;
    manifest["kit_abi"] = opts.kit_abi;
    manifest["design_schema_hash"] = design_schema;
    manifest["ui_schema_hash"] = ui_schema;
    manifest["host_api_table_hash"] = host_api_hash;
    manifest["channel_hash"] = fpak::fnv1a64(opts.channel);
    manifest["created_utc"] = created_utc;
    manifest["base_fpak_size"] = base_bytes->size();

    if (!opts.ed25519_key.empty()) {
      std::string kerr;
      const auto seed = reflet::compiler::loadKey32(opts.ed25519_key, kerr);
      if (!seed) {
        std::fprintf(stderr, "ERROR: %s\n", kerr.c_str());
        return 1;
      }
      const auto pub = fpak::ed25519::derivePublicKey(*seed);
      const auto sig = fpak::ed25519::sign(*seed, base_sha);
      manifest["ed25519_public_key"] = reflet::compiler::toHex(pub);
      manifest["base_release_ed25519_sig"] = reflet::compiler::toHex(sig);
    }

    const fs::path manifest_path = rel_dir / "release.json";
    if (!writeAllText(manifest_path, manifest.dump(2) + "\n")) {
      std::fprintf(stderr, "ERROR: Failed to write %s\n", pathToUtf8(manifest_path).c_str());
      return 1;
    }

    std::printf("Created release %s in %s\n", opts.version.c_str(), pathToUtf8(rel_dir).c_str());
    std::printf("  channel=%s base_sha256=%s\n", opts.channel.c_str(), base_sha_hex.c_str());
    std::printf("  engine_abi=%u kit_abi=%u design_schema=0x%" PRIx64 " ui_schema=0x%" PRIx64 "\n", opts.engine_abi,
                opts.kit_abi, design_schema, ui_schema);
    return 0;
  }

}  // namespace reflet::cli

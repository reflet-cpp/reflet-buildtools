#include "cli/commands/ota/patch_command.h"

#include "cli/ota/patch_format.h"
#include "cli/platform/paths.h"
#include "compiler/util/hex.h"

#include <array>
#include <cctype>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fpak/builder.hpp>
#include <fpak/fpak.hpp>
#include <fpak/hash.hpp>
#include <map>
#include <span>
#include <string_view>
#if !defined(_WIN32)
#include <sys/stat.h>
#endif

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;

    bool parsePlatform(std::string_view s, RefletPatchTargetPlatform& out) noexcept {
      const std::string l = toLowerAscii(s);
      if (l == "any") {
        out = RefletPatchTargetPlatform::Any;
        return true;
      }
      if (l == "linux") {
        out = RefletPatchTargetPlatform::Linux;
        return true;
      }
      if (l == "windows") {
        out = RefletPatchTargetPlatform::Windows;
        return true;
      }
      if (l == "android") {
        out = RefletPatchTargetPlatform::Android;
        return true;
      }
      if (l == "macos" || l == "darwin") {
        out = RefletPatchTargetPlatform::MacOS;
        return true;
      }
      if (l == "wasm") {
        out = RefletPatchTargetPlatform::Wasm;
        return true;
      }
      return false;
    }

    bool parsePatchKind(std::string_view s, RefletPatchKind& out) noexcept {
      const std::string l = toLowerAscii(s);
      if (l == "assets") {
        out = RefletPatchKind::AssetsAndShaders;
        return true;
      }
      if (l == "native") {
        out = RefletPatchKind::NativeModule;
        return true;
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

    std::string formatUtcIso(uint64_t epoch_sec) {
      const std::time_t tt = static_cast<std::time_t>(epoch_sec);
      std::tm tm_utc{};
#if defined(_WIN32)
      gmtime_s(&tm_utc, &tt);
#else
      gmtime_r(&tt, &tm_utc);
#endif
      char buf[80];
      std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02dZ", tm_utc.tm_year + 1900, tm_utc.tm_mon + 1,
                    tm_utc.tm_mday, tm_utc.tm_hour, tm_utc.tm_min, tm_utc.tm_sec);
      return buf;
    }

    bool mountInputBundle(std::span<const uint8_t> raw,
                          std::span<const uint8_t> key,
                          fpak::View& out_view,
                          std::string& err_out) {
      if (raw.size() < sizeof(fpak::Header)) {
        err_out = "Buffer too small for fpak::Header.";
        return false;
      }
      fpak::Header hdr{};
      std::memcpy(&hdr, raw.data(), sizeof(hdr));
      fpak::Status st = fpak::Status::Ok;
      std::optional<fpak::View> mounted;
      if ((hdr.flags & fpak::flags::kHasEd25519) != 0u) {
        if (key.size() == 32u) {
          mounted = fpak::View::mountEd25519(raw, key.first<32>(), &st);
        } else {
          err_out = "Input bundle is Ed25519-signed; provide matching public key.";
          return false;
        }
      } else {
        const std::span<const uint8_t> verify_key =
            ((hdr.flags & fpak::flags::kHasHmacSha256) != 0u) ? key : std::span<const uint8_t>{};
        mounted = fpak::View::mount(raw, verify_key, &st);
      }
      if (!mounted) {
        err_out = fpakStatusString(st);
        return false;
      }
      for (uint32_t i = 0; i < mounted->entryCount(); ++i) {
        const auto e = mounted->entryAt(i);
        if (!e || !mounted->verifyEntryCrc(*e)) {
          char buf[96];
          std::snprintf(buf, sizeof(buf), "CRC-32 mismatch for entry 0x%016" PRIx64 ".", e ? e->id : uint64_t{0});
          err_out = buf;
          return false;
        }
      }
      out_view = *mounted;
      return true;
    }

  }  // namespace

  int runPatchKeygenCommand(const std::string& out_dir) {
    std::array<uint8_t, 32> seed{};
    if (!reflet::compiler::generateCsprngBytes32(seed)) {
      std::fprintf(stderr, "ERROR: Failed to read 32 random bytes from OS CSPRNG.\n");
      return 1;
    }
    const auto pub = fpak::ed25519::derivePublicKey(seed);
    const fs::path dir = out_dir.empty() ? fs::path(".") : fs::path(out_dir);
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) {
      std::fprintf(stderr, "ERROR: Failed to create directory: %s\n", pathToUtf8(dir).c_str());
      return 1;
    }
    const fs::path key_path = dir / "ota_ed25519.key";
    const fs::path pub_path = dir / "ota_ed25519.pub";
    if (!writeAllText(key_path, reflet::compiler::toHex(seed) + "\n") ||
        !writeAllText(pub_path, reflet::compiler::toHex(pub) + "\n")) {
      std::fprintf(stderr, "ERROR: Failed to write keypair files in %s\n", pathToUtf8(dir).c_str());
      return 1;
    }
#if !defined(_WIN32)
    ::chmod(key_path.c_str(), 0600);
#endif
    std::printf(
        "Generated Ed25519 keypair:\n  seed (keep secret!): %s\n  public key:          %s\n  pubkey hex:          %s\n",
        pathToUtf8(key_path).c_str(), pathToUtf8(pub_path).c_str(), reflet::compiler::toHex(pub).c_str());
    return 0;
  }

  int runPatchCreateCommand(const PatchCreateOptions& opts) {
    if (opts.base_path.empty() || opts.new_path.empty() || opts.out_path.empty() || opts.platform.empty()) {
      std::fprintf(stderr, "ERROR: --base, --new, --out, and --platform are required.\n");
      return 1;
    }
    if (opts.patch_number < 1u) {
      std::fprintf(stderr, "ERROR: --patch-number must be >= 1.\n");
      return 1;
    }
    if (opts.min_abi < 1u) {
      std::fprintf(stderr, "ERROR: --min-abi must be >= 1.\n");
      return 1;
    }

    uint64_t design_schema = 0u;
    uint64_t ui_schema = 0u;
    uint64_t host_api_hash = 0u;
    std::array<uint16_t, 3> min_host{};
    std::array<uint16_t, 3> max_host{};
    if (!parseU64(opts.contract_design_schema, design_schema) || !parseU64(opts.contract_ui_schema, ui_schema) ||
        !parseU64(opts.contract_host_api_hash, host_api_hash)) {
      std::fprintf(stderr, "ERROR: Invalid --contract-*-schema/hash value.\n");
      return 1;
    }
    if (!parseSemver(opts.contract_min_host, min_host) || !parseSemver(opts.contract_max_host, max_host)) {
      std::fprintf(stderr, "ERROR: Invalid --contract-min-host / --contract-max-host semver.\n");
      return 1;
    }

    RefletPatchTargetPlatform platform{};
    if (!parsePlatform(opts.platform, platform)) {
      std::fprintf(stderr, "ERROR: Unknown --platform '%s'.\n", opts.platform.c_str());
      return 1;
    }
    RefletPatchKind patch_kind{};
    if (!parsePatchKind(opts.kind, patch_kind)) {
      std::fprintf(stderr, "ERROR: Unknown --kind '%s' (expected assets|native).\n", opts.kind.c_str());
      return 1;
    }
    if (!opts.native_module_path.empty()) {
      patch_kind = RefletPatchKind::NativeModule;
    }
    if (patch_kind == RefletPatchKind::NativeModule && !platformAllowsNativeCodePatch(platform)) {
      std::fprintf(stderr,
                   "ERROR: Refusing native code patch on platform '%s'. "
                   "Native code patches are permitted ONLY on linux and windows "
                   "(W^X & Play Store compliance).\n",
                   patchPlatformName(platform));
      return 1;
    }

    const auto base_raw = readAllBytes(fs::path(opts.base_path));
    const auto new_raw = readAllBytes(fs::path(opts.new_path));
    if (!base_raw) {
      std::fprintf(stderr, "ERROR: Failed to read --base file: %s\n", opts.base_path.c_str());
      return 1;
    }
    if (!new_raw) {
      std::fprintf(stderr, "ERROR: Failed to read --new file: %s\n", opts.new_path.c_str());
      return 1;
    }

    std::optional<std::array<uint8_t, 32>> ed_seed;
    std::array<uint8_t, 32> ed_pub{};
    std::span<const uint8_t> mount_key(reinterpret_cast<const uint8_t*>(opts.hmac_key.data()), opts.hmac_key.size());
    if (!opts.ed25519_key.empty()) {
      std::string kerr;
      ed_seed = reflet::compiler::loadKey32(opts.ed25519_key, kerr);
      if (!ed_seed) {
        std::fprintf(stderr, "ERROR: %s\n", kerr.c_str());
        return 1;
      }
      ed_pub = fpak::ed25519::derivePublicKey(*ed_seed);
      mount_key = ed_pub;
    }

    fpak::View base_view{};
    fpak::View new_view{};
    std::string err;
    if (!mountInputBundle(*base_raw, mount_key, base_view, err)) {
      std::fprintf(stderr, "ERROR (base): %s\n", err.c_str());
      return 1;
    }
    if (!mountInputBundle(*new_raw, mount_key, new_view, err)) {
      std::fprintf(stderr, "ERROR (new): %s\n", err.c_str());
      return 1;
    }

    std::map<uint64_t, fpak::Entry> base_map;
    for (uint32_t i = 0; i < base_view.entryCount(); ++i) {
      if (const auto e = base_view.entryAt(i)) {
        base_map[e->id] = *e;
      }
    }
    std::map<uint64_t, fpak::Entry> new_map;
    for (uint32_t i = 0; i < new_view.entryCount(); ++i) {
      if (const auto e = new_view.entryAt(i)) {
        new_map[e->id] = *e;
      }
    }

    fpak::Builder builder;
    OtaCapabilities caps = OtaCapabilities::None;
    auto recordCap = [&](uint8_t k) {
      const auto ek = static_cast<RefletEntryKind>(k);
      if (ek == RefletEntryKind::Shader || ek == RefletEntryKind::ComputeShader ||
          ek == RefletEntryKind::PipelineBlob) {
        caps |= OtaCapabilities::Shaders;
      } else if (ek == RefletEntryKind::FontFmts) {
        caps |= OtaCapabilities::Fonts;
      } else {
        caps |= OtaCapabilities::Assets;
      }
    };

    const std::string comp = toLowerAscii(opts.compression);
    if (comp != "auto" && comp != "zstd" && comp != "lzma" && comp != "none") {
      std::fprintf(stderr, "ERROR: Invalid --compression '%s' (expected auto|zstd|lzma|none).\n",
                   opts.compression.c_str());
      return 1;
    }

    std::size_t added = 0;
    std::size_t modified = 0;
    std::size_t deleted = 0;
    std::size_t raw_total_bytes = 0;
    std::size_t encoded_total_bytes = 0;

    auto addPatchEntry = [&](uint64_t eid, uint8_t kind, std::span<const uint8_t> new_data,
                             std::optional<std::span<const uint8_t>> base_data) {
      raw_total_bytes += new_data.size();
      const bool use_delta = !opts.no_delta && base_data.has_value() && !base_data->empty();
      if (comp == "none") {
        builder.add(eid, new_data, kind, fpak::entry_flags::kNone);
        encoded_total_bytes += new_data.size();
      } else if (comp == "zstd") {
        bool ok = use_delta ? builder.addDelta(eid, *base_data, new_data, fpak::DeltaCodec::Zstd, kind)
                            : builder.addCompressed(eid, new_data, fpak::CompressionCodec::Zstd, kind);
        if (!ok) {
          builder.add(eid, new_data, kind, fpak::entry_flags::kNone);
        }
      } else if (comp == "lzma") {
        bool ok = use_delta ? builder.addDelta(eid, *base_data, new_data, fpak::DeltaCodec::Lzma, kind)
                            : builder.addCompressed(eid, new_data, fpak::CompressionCodec::Lzma, kind);
        if (!ok) {
          builder.add(eid, new_data, kind, fpak::entry_flags::kNone);
        }
      } else {
        builder.addAutoEncoded(eid, new_data, use_delta ? base_data : std::nullopt, kind);
      }
    };

    for (const auto& [eid, nrec] : new_map) {
      if (isReservedOtaEntryId(eid)) {
        continue;
      }
      // Decode new entry to raw bytes first so re-encoding/deltaing works cleanly on compressed inputs too.
      std::vector<uint8_t> new_decoded;
      std::optional<std::span<const uint8_t>> new_raw_opt;
      if ((nrec.flags & fpak::entry_flags::kCodecMask) == 0u) {
        new_raw_opt = new_view.payloadFor(nrec);
      } else {
        if (new_view.decodeEntry(nrec, std::nullopt, new_decoded) != fpak::Status::Ok) {
          new_raw_opt = new_view.payloadFor(nrec);
        } else {
          new_raw_opt = new_decoded;
        }
      }
      if (!new_raw_opt) {
        continue;
      }
      const auto bit = base_map.find(eid);
      if (bit == base_map.end()) {
        addPatchEntry(eid, nrec.kind, *new_raw_opt, std::nullopt);
        recordCap(nrec.kind);
        ++added;
      } else {
        std::vector<uint8_t> base_decoded;
        std::optional<std::span<const uint8_t>> base_raw_opt;
        if ((bit->second.flags & fpak::entry_flags::kCodecMask) == 0u) {
          base_raw_opt = base_view.payloadFor(bit->second);
        } else if (base_view.decodeEntry(bit->second, std::nullopt, base_decoded) == fpak::Status::Ok) {
          base_raw_opt = base_decoded;
        } else {
          base_raw_opt = base_view.payloadFor(bit->second);
        }
        const bool same_bytes =
            base_raw_opt.has_value() && (new_raw_opt->size() == base_raw_opt->size()) &&
            (new_raw_opt->empty() || std::memcmp(new_raw_opt->data(), base_raw_opt->data(), new_raw_opt->size()) == 0);
        if (bit->second.kind != nrec.kind || !same_bytes) {
          addPatchEntry(eid, nrec.kind, *new_raw_opt, base_raw_opt);
          recordCap(nrec.kind);
          ++modified;
        }
      }
    }

    for (const auto& [eid, brec] : base_map) {
      if (isReservedOtaEntryId(eid)) {
        continue;
      }
      if (new_map.find(eid) == new_map.end()) {
        builder.addTombstone(eid, brec.kind);
        recordCap(brec.kind);
        ++deleted;
      }
    }

    if (!opts.design_path.empty()) {
      const auto dbytes = readAllBytes(fs::path(opts.design_path));
      if (!dbytes) {
        std::fprintf(stderr, "ERROR: Failed to read --design payload: %s\n", opts.design_path.c_str());
        return 1;
      }
      builder.add(kOtaDesignEntryId, *dbytes, static_cast<uint8_t>(RefletEntryKind::Asset));
      caps |= OtaCapabilities::DesignTokens;
    }

    if (!opts.ui_path.empty()) {
      const auto ubytes = readAllBytes(fs::path(opts.ui_path));
      if (!ubytes) {
        std::fprintf(stderr, "ERROR: Failed to read --ui payload: %s\n", opts.ui_path.c_str());
        return 1;
      }
      builder.add(kOtaUiEntryId, *ubytes, static_cast<uint8_t>(RefletEntryKind::Asset));
      caps |= OtaCapabilities::DeclarativeUi;
    }

    if (!opts.native_module_path.empty()) {
      const auto mbytes = readAllBytes(fs::path(opts.native_module_path));
      if (!mbytes) {
        std::fprintf(stderr, "ERROR: Failed to read --native-module payload: %s\n", opts.native_module_path.c_str());
        return 1;
      }
      builder.add(kOtaModuleEntryId, *mbytes, static_cast<uint8_t>(RefletEntryKind::Asset));
      caps |= OtaCapabilities::NativeCode;
    } else if (patch_kind == RefletPatchKind::NativeModule) {
      caps |= OtaCapabilities::NativeCode;
    }

    const auto base_sha = fpak::Sha256::hash(*base_raw);

    RefletPatchMeta meta{};
    meta.magic = RefletPatchMeta::kMagic;
    meta.format_version = RefletPatchMeta::kFormatVersion;
    meta.target_platform = static_cast<uint8_t>(platform);
    meta.patch_kind = static_cast<uint8_t>(patch_kind);
    meta.patch_number = opts.patch_number;
    meta.min_engine_abi = opts.min_abi;
    meta.created_utc = static_cast<uint64_t>(std::time(nullptr));
    std::memcpy(meta.base_release_sha256, base_sha.data(), 32u);

    OtaContractDescriptor contract{};
    contract.magic = OtaContractDescriptor::kMagic;
    contract.version = OtaContractDescriptor::kVersion;
    contract.engine_abi = opts.contract_engine_abi;
    contract.kit_abi = opts.contract_kit_abi;
    contract.design_schema_hash = design_schema;
    contract.ui_schema_hash = ui_schema;
    contract.host_api_table_hash = host_api_hash;
    contract.capabilities_mask = static_cast<uint32_t>(caps);
    for (std::size_t i = 0; i < 3u; ++i) {
      contract.min_host_semver[i] = min_host[i];
      contract.max_host_semver[i] = max_host[i];
    }
    std::memcpy(contract.base_release_sha256, base_sha.data(), 32u);
    contract.channel_hash = fpak::fnv1a64(opts.channel);

    std::vector<uint8_t> out_bytes;
    const char* sign_mode = "SHA-256";
    if (ed_seed.has_value()) {
      out_bytes = buildRpatchEd25519(builder, meta, contract, *ed_seed);
      sign_mode = "Ed25519";
    } else {
      const std::span<const uint8_t> hmac_span(reinterpret_cast<const uint8_t*>(opts.hmac_key.data()),
                                               opts.hmac_key.size());
      out_bytes = buildRpatch(builder, meta, contract, hmac_span);
      sign_mode = hmac_span.empty() ? "SHA-256" : "HMAC-SHA256";
    }
    if (!writeAllBytes(fs::path(opts.out_path), out_bytes)) {
      std::fprintf(stderr, "ERROR: Failed to write output patch: %s\n", opts.out_path.c_str());
      return 1;
    }

    (void)encoded_total_bytes;
    double savings_pct = 0.0;
    if (raw_total_bytes > 0u && out_bytes.size() < raw_total_bytes) {
      savings_pct =
          100.0 * static_cast<double>(raw_total_bytes - out_bytes.size()) / static_cast<double>(raw_total_bytes);
    }
    std::printf(
        "Wrote %s (%zu bytes, signed=%s, compression=%s, delta=%s)\n"
        "  patch_number=%u platform=%s kind=%s min_abi=%u\n"
        "  capabilities=%s\n"
        "  base_sha256=%s\n"
        "  delta: +%zu added, ~%zu modified, -%zu tombstones (raw=%zu B, saved=%.1f%%)\n",
        opts.out_path.c_str(), out_bytes.size(), sign_mode, comp.c_str(), opts.no_delta ? "off" : "on",
        opts.patch_number, patchPlatformName(platform),
        patch_kind == RefletPatchKind::NativeModule ? "native" : "assets", opts.min_abi,
        formatOtaCapabilities(contract.capabilities_mask).c_str(), reflet::compiler::toHex(base_sha).c_str(), added,
        modified, deleted, raw_total_bytes, savings_pct);
    return 0;
  }

  int runPatchInspectCommand(const std::string& file_path,
                             const std::string& hmac_key,
                             const std::string& ed25519_pub) {
    const auto raw = readAllBytes(fs::path(file_path));
    if (!raw || raw->size() < sizeof(fpak::Header)) {
      std::fprintf(stderr, "ERROR: Cannot read valid .rpatch/.fpak: %s\n", file_path.c_str());
      return 1;
    }

    fpak::Header hdr{};
    std::memcpy(&hdr, raw->data(), sizeof(hdr));
    if (hdr.magic != fpak::Header::kMagic || hdr.version != fpak::Header::kVersion || hdr.total_size > raw->size()) {
      std::fprintf(stderr, "ERROR: Invalid FPAK header in %s\n", file_path.c_str());
      return 1;
    }

    const bool has_hmac = (hdr.flags & fpak::flags::kHasHmacSha256) != 0u;
    const bool has_ed = (hdr.flags & fpak::flags::kHasEd25519) != 0u;
    const std::span<const uint8_t> key_span(reinterpret_cast<const uint8_t*>(hmac_key.data()), hmac_key.size());
    bool sig_verified = false;
    fpak::Status st = fpak::Status::Ok;

    if (has_ed && !ed25519_pub.empty()) {
      std::string kerr;
      const auto pub = reflet::compiler::loadKey32(ed25519_pub, kerr);
      if (!pub) {
        std::fprintf(stderr, "ERROR: %s\n", kerr.c_str());
        return 1;
      }
      if (!fpak::View::mountEd25519(*raw, *pub, &st)) {
        std::fprintf(stderr, "ERROR: Ed25519 verification failed: %s\n", fpakStatusString(st));
        return 1;
      }
      sig_verified = true;
    } else if (has_hmac && !key_span.empty()) {
      if (!fpak::View::mount(*raw, key_span, &st)) {
        std::fprintf(stderr, "ERROR: HMAC-SHA256 verification failed: %s\n", fpakStatusString(st));
        return 1;
      }
      sig_verified = true;
    } else if (!has_hmac && !has_ed) {
      if (!fpak::View::mount(*raw, {}, &st)) {
        std::fprintf(stderr, "ERROR: Integrity verification failed: %s\n", fpakStatusString(st));
        return 1;
      }
    }

    const std::string suffix = (has_ed && !sig_verified)
                                   ? " (unverified; pass --ed25519-pub to verify Ed25519)"
                                   : ((has_hmac && !sig_verified) ? " (unverified; pass --key to verify HMAC)" : "");
    std::printf("File: %s (%" PRIu64 " bytes)\n", file_path.c_str(), hdr.total_size);
    std::printf("  FPAK v%u flags=[%s]%s\n", hdr.version, formatFpakFlags(hdr.flags).c_str(), suffix.c_str());
    std::printf("  entries=%u toc_offset=%u payload_offset=%" PRIu64 "\n", hdr.entry_count, hdr.toc_offset,
                hdr.payload_offset);
    std::printf("  digest=%s\n", reflet::compiler::toHex(hdr.digest).c_str());

    const uint64_t toc_bytes = static_cast<uint64_t>(hdr.entry_count) * sizeof(fpak::Entry);
    if (hdr.toc_offset < sizeof(fpak::Header) || hdr.toc_offset + toc_bytes > hdr.payload_offset ||
        hdr.payload_offset > hdr.total_size) {
      std::fprintf(stderr, "ERROR: Corrupt TOC bounds.\n");
      return 1;
    }

    auto readEntry = [&](uint32_t idx) -> fpak::Entry {
      fpak::Entry e{};
      std::memcpy(&e, raw->data() + hdr.toc_offset + static_cast<std::size_t>(idx) * sizeof(e), sizeof(e));
      return e;
    };

    bool saw_meta = false;
    bool saw_contract = false;
    for (uint32_t i = 0; i < hdr.entry_count; ++i) {
      const fpak::Entry e = readEntry(i);
      if (static_cast<uint64_t>(e.offset) + e.size > hdr.total_size || e.offset < hdr.payload_offset) {
        continue;
      }
      if (e.id == kPatchMetaEntryId && e.size == sizeof(RefletPatchMeta)) {
        RefletPatchMeta meta{};
        std::memcpy(&meta, raw->data() + e.offset, sizeof(meta));
        if (meta.magic == RefletPatchMeta::kMagic) {
          saw_meta = true;
          std::printf("  RefletPatchMeta:\n");
          std::printf("    patch_number=%u platform=%s kind=%s min_abi=%u\n", meta.patch_number,
                      patchPlatformName(static_cast<RefletPatchTargetPlatform>(meta.target_platform)),
                      meta.patch_kind == static_cast<uint8_t>(RefletPatchKind::NativeModule) ? "native" : "assets",
                      meta.min_engine_abi);
          std::printf("    created_utc=%s (%" PRIu64 ")\n", formatUtcIso(meta.created_utc).c_str(), meta.created_utc);
          std::printf("    base_release_sha256=%s\n", reflet::compiler::toHex(meta.base_release_sha256).c_str());
        }
      } else if (e.id == kOtaContractEntryId && e.size == sizeof(OtaContractDescriptor)) {
        OtaContractDescriptor c{};
        std::memcpy(&c, raw->data() + e.offset, sizeof(c));
        if (c.magic == OtaContractDescriptor::kMagic) {
          saw_contract = true;
          std::printf("  OtaContractDescriptor:\n");
          std::printf("    engine_abi=%u kit_abi=%u capabilities=%s\n", c.engine_abi, c.kit_abi,
                      formatOtaCapabilities(c.capabilities_mask).c_str());
          std::printf("    design_schema=0x%" PRIx64 " ui_schema=0x%" PRIx64 " host_api=0x%" PRIx64 "\n",
                      c.design_schema_hash, c.ui_schema_hash, c.host_api_table_hash);
          std::printf("    host_semver=[%u.%u.%u .. %u.%u.%u] channel_hash=0x%" PRIx64 "\n", c.min_host_semver[0],
                      c.min_host_semver[1], c.min_host_semver[2], c.max_host_semver[0], c.max_host_semver[1],
                      c.max_host_semver[2], c.channel_hash);
        }
      }
    }
    if (!saw_meta) {
      std::printf("  RefletPatchMeta: (none)\n");
    }
    if (!saw_contract) {
      std::printf("  OtaContractDescriptor: (none)\n");
    }

    std::printf("  TOC:\n");
    for (uint32_t i = 0; i < hdr.entry_count; ++i) {
      const fpak::Entry e = readEntry(i);
      std::string tags;
      auto addTag = [&](const char* t) {
        if (!tags.empty()) {
          tags += ", ";
        }
        tags += t;
      };
      if (e.id == kPatchMetaEntryId) {
        addTag("META");
      } else if (e.id == kOtaContractEntryId) {
        addTag("CONTRACT");
      } else if (e.id == kOtaDesignEntryId) {
        addTag("DESIGN");
      } else if (e.id == kOtaUiEntryId) {
        addTag("UI");
      } else if (e.id == kOtaModuleEntryId) {
        addTag("MODULE");
      }
      if ((e.flags & fpak::entry_flags::kTombstone) != 0u) {
        addTag("TOMBSTONE");
      } else if ((e.flags & fpak::entry_flags::kDeltaZstd) != 0u) {
        addTag("DELTA-ZSTD");
      } else if ((e.flags & fpak::entry_flags::kDeltaLzma) != 0u) {
        addTag("DELTA-LZMA");
      } else if ((e.flags & fpak::entry_flags::kCompressedZstd) != 0u) {
        addTag("ZSTD");
      } else if ((e.flags & fpak::entry_flags::kCompressedLzma) != 0u) {
        addTag("LZMA");
      } else {
        addTag("RAW");
      }
      std::printf("    0x%016" PRIx64 "  kind=%-14s off=%-6u size=%-8u crc32=0x%08x%s%s%s\n", e.id,
                  entryKindName(e.kind), e.offset, e.size, e.crc32, tags.empty() ? "" : " [", tags.c_str(),
                  tags.empty() ? "" : "]");
    }
    return 0;
  }

  int runPatchVerifyCommand(const PatchVerifyOptions& opts) {
    const auto raw = readAllBytes(fs::path(opts.file_path));
    if (!raw) {
      std::fprintf(stderr, "FAIL: Cannot read %s\n", opts.file_path.c_str());
      return 1;
    }

    fpak::Status st = fpak::Status::Ok;
    std::optional<fpak::View> mounted;
    if (!opts.ed25519_pub.empty()) {
      std::string kerr;
      const auto pub = reflet::compiler::loadKey32(opts.ed25519_pub, kerr);
      if (!pub) {
        std::fprintf(stderr, "FAIL: %s\n", kerr.c_str());
        return 1;
      }
      mounted = fpak::View::mountEd25519(*raw, *pub, &st);
    } else {
      const std::span<const uint8_t> key_span(reinterpret_cast<const uint8_t*>(opts.hmac_key.data()),
                                              opts.hmac_key.size());
      mounted = fpak::View::mount(*raw, key_span, &st);
    }
    if (!mounted) {
      std::fprintf(stderr, "FAIL: Digest/header verification failed: %s\n", fpakStatusString(st));
      return 1;
    }

    for (uint32_t i = 0; i < mounted->entryCount(); ++i) {
      const auto e = mounted->entryAt(i);
      if (!e || !mounted->verifyEntryCrc(*e)) {
        std::fprintf(stderr, "FAIL: CRC-32 mismatch for entry 0x%016" PRIx64 "\n", e ? e->id : uint64_t{0});
        return 1;
      }
    }

    const auto meta_opt = extractPatchMeta(*mounted);
    if (!meta_opt) {
      std::fprintf(stderr, "FAIL: Missing or invalid __reflet_patch_meta entry.\n");
      return 1;
    }
    const RefletPatchMeta& meta = *meta_opt;
    const auto target_plat = static_cast<RefletPatchTargetPlatform>(meta.target_platform);
    const auto kind = static_cast<RefletPatchKind>(meta.patch_kind);

    if (kind == RefletPatchKind::NativeModule && !platformAllowsNativeCodePatch(target_plat)) {
      std::fprintf(stderr, "FAIL: Policy violation: native patch targets disallowed platform '%s'.\n",
                   patchPlatformName(target_plat));
      return 1;
    }

    RefletPatchTargetPlatform check_plat = target_plat;
    if (!opts.platform.empty()) {
      if (!parsePlatform(opts.platform, check_plat)) {
        std::fprintf(stderr, "FAIL: Unknown --platform '%s'.\n", opts.platform.c_str());
        return 1;
      }
      if (target_plat != RefletPatchTargetPlatform::Any && target_plat != check_plat) {
        std::fprintf(stderr, "FAIL: Platform mismatch: patch targets '%s', expected '%s'.\n",
                     patchPlatformName(target_plat), patchPlatformName(check_plat));
        return 1;
      }
      if (kind == RefletPatchKind::NativeModule && !platformAllowsNativeCodePatch(check_plat)) {
        std::fprintf(stderr, "FAIL: Policy violation: native patch cannot be applied on '%s'.\n",
                     patchPlatformName(check_plat));
        return 1;
      }
    }

    if (opts.has_engine_abi && meta.min_engine_abi > opts.engine_abi) {
      std::fprintf(stderr, "FAIL: ABI mismatch: patch requires min_engine_abi=%u, runtime has %u.\n",
                   meta.min_engine_abi, opts.engine_abi);
      return 1;
    }

    if (!opts.base_path.empty()) {
      const auto base_raw = readAllBytes(fs::path(opts.base_path));
      if (!base_raw) {
        std::fprintf(stderr, "FAIL: Cannot read --base file: %s\n", opts.base_path.c_str());
        return 1;
      }
      const auto base_sha = fpak::Sha256::hash(*base_raw);
      if (!fpak::Sha256::constantTimeEquals(base_sha, meta.base_release_sha256)) {
        std::fprintf(stderr,
                     "FAIL: Base release SHA-256 mismatch:\n"
                     "  patch expects: %s\n"
                     "  actual base:   %s\n",
                     reflet::compiler::toHex(meta.base_release_sha256).c_str(),
                     reflet::compiler::toHex(base_sha).c_str());
        return 1;
      }

      // Verify compressed and delta entries decode cleanly against the supplied base bundle.
      fpak::Status bst = fpak::Status::Ok;
      std::optional<fpak::View> base_view;
      if (base_raw->size() >= sizeof(fpak::Header)) {
        fpak::Header bhdr{};
        std::memcpy(&bhdr, base_raw->data(), sizeof(bhdr));
        if ((bhdr.flags & fpak::flags::kHasEd25519) != 0u && !opts.ed25519_pub.empty()) {
          std::string kerr;
          if (const auto pub = reflet::compiler::loadKey32(opts.ed25519_pub, kerr)) {
            base_view = fpak::View::mountEd25519(*base_raw, *pub, &bst);
          }
        } else if ((bhdr.flags & fpak::flags::kHasEd25519) == 0u) {
          const std::span<const uint8_t> key_span(reinterpret_cast<const uint8_t*>(opts.hmac_key.data()),
                                                  opts.hmac_key.size());
          base_view = fpak::View::mount(
              *base_raw, (bhdr.flags & fpak::flags::kHasHmacSha256) != 0u ? key_span : std::span<const uint8_t>{},
              &bst);
        }
      }
      for (uint32_t i = 0; i < mounted->entryCount(); ++i) {
        const auto e = mounted->entryAt(i);
        if (!e || (e->flags & fpak::entry_flags::kCodecMask) == 0u) {
          continue;
        }
        std::optional<std::span<const uint8_t>> base_entry_data;
        std::vector<uint8_t> base_entry_decoded;
        if (base_view.has_value()) {
          if (const auto be = base_view->findEntry(e->id)) {
            if ((be->flags & fpak::entry_flags::kCodecMask) == 0u) {
              base_entry_data = base_view->payloadFor(*be);
            } else if (base_view->decodeEntry(*be, std::nullopt, base_entry_decoded) == fpak::Status::Ok) {
              base_entry_data = base_entry_decoded;
            }
          }
        }
        std::vector<uint8_t> decoded;
        const fpak::Status dst = mounted->decodeEntry(*e, base_entry_data, decoded);
        if (dst != fpak::Status::Ok) {
          std::fprintf(stderr, "FAIL: Failed to decode entry 0x%016" PRIx64 " against base: %s\n", e->id,
                       fpakStatusString(dst));
          return 1;
        }
      }
    }

    std::string contract_summary = "none";
    if (const auto contract_opt = extractOtaContract(*mounted)) {
      const OtaContractDescriptor& c = *contract_opt;
      if (hasCapability(c.capabilities_mask, OtaCapabilities::NativeCode) &&
          !platformAllowsNativeCodePatch(check_plat)) {
        std::fprintf(stderr, "FAIL: Contract policy violation: NativeCode disallowed on '%s'.\n",
                     patchPlatformName(check_plat));
        return 1;
      }
      if (opts.has_engine_abi && c.engine_abi != opts.engine_abi) {
        std::fprintf(stderr, "FAIL: Contract engine_abi mismatch: patch=%u runtime=%u.\n", c.engine_abi,
                     opts.engine_abi);
        return 1;
      }
      if (opts.has_kit_abi && c.kit_abi != opts.kit_abi) {
        std::fprintf(stderr, "FAIL: Contract kit_abi mismatch: patch=%u runtime=%u.\n", c.kit_abi, opts.kit_abi);
        return 1;
      }
      if (!opts.host_version.empty()) {
        std::array<uint16_t, 3> host_ver{};
        if (!parseSemver(opts.host_version, host_ver)) {
          std::fprintf(stderr, "FAIL: Invalid --host-version semver.\n");
          return 1;
        }
        auto cmp = [&](const uint16_t (&b)[3]) {
          for (std::size_t i = 0; i < 3u; ++i) {
            if (host_ver[i] != b[i]) {
              return host_ver[i] < b[i] ? -1 : 1;
            }
          }
          return 0;
        };
        if (cmp(c.min_host_semver) < 0 || cmp(c.max_host_semver) > 0) {
          std::fprintf(stderr, "FAIL: Host version %u.%u.%u outside contract range [%u.%u.%u .. %u.%u.%u].\n",
                       host_ver[0], host_ver[1], host_ver[2], c.min_host_semver[0], c.min_host_semver[1],
                       c.min_host_semver[2], c.max_host_semver[0], c.max_host_semver[1], c.max_host_semver[2]);
          return 1;
        }
      }
      contract_summary = formatOtaCapabilities(c.capabilities_mask);
    } else if (mounted->findEntry(kOtaContractEntryId)) {
      std::fprintf(stderr, "FAIL: Corrupt __reflet_ota_contract entry.\n");
      return 1;
    }

    const char* digest_desc =
        ((mounted->header().flags & fpak::flags::kHasEd25519) != 0u)
            ? "Ed25519"
            : (((mounted->header().flags & fpak::flags::kHasHmacSha256) != 0u)
                   ? "HMAC-SHA256"
                   : (((mounted->header().flags & fpak::flags::kHasSha256) != 0u) ? "SHA-256" : "UNSIGNED"));
    std::printf(
        "OK: %s verified (digest=%s, patch_number=%u, platform=%s, kind=%s, min_abi=%u, contract=%s, entries=%u)\n",
        opts.file_path.c_str(), digest_desc, meta.patch_number, patchPlatformName(target_plat),
        kind == RefletPatchKind::NativeModule ? "native" : "assets", meta.min_engine_abi, contract_summary.c_str(),
        mounted->entryCount());
    return 0;
  }

}  // namespace reflet::cli

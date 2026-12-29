#include "cli/commands/ota/diff_command.h"

#include "cli/ota/patch_format.h"
#include "cli/platform/paths.h"
#include "compiler/util/hex.h"
#include "compiler/util/schema_registry.h"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <filesystem>
#include <fpak/builder.hpp>
#include <fpak/fpak.hpp>
#include <fpak/hash.hpp>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace reflet::cli {

  namespace {

    namespace fs = std::filesystem;
    using json = nlohmann::json;

#if defined(REFLET_OTA_HAS_FILE_PATCH_MANIFEST_ID)
    inline constexpr uint64_t kManifestEntryId = reflet::ota_wire::kFilePatchManifestEntryId;
#else
    inline constexpr uint64_t kManifestEntryId = fpak::fnv1a64("__reflet_file_patch_manifest");
#endif

    std::string formatIdHex(uint64_t id) {
      char buf[24]{};
      std::snprintf(buf, sizeof(buf), "0x%016" PRIx64, id);
      return buf;
    }

    std::optional<uint64_t> parseEntryId(const json& val) {
      if (val.is_number_unsigned()) {
        return val.get<uint64_t>();
      }
      if (val.is_string()) {
        const std::string s = val.get<std::string>();
        if (s.empty()) {
          return std::nullopt;
        }
        try {
          std::size_t idx = 0;
          const uint64_t parsed = std::stoull(s, &idx, 0);
          if (idx == s.size()) {
            return parsed;
          }
        } catch (...) {
          return std::nullopt;
        }
      }
      return std::nullopt;
    }

    bool isSafeRelativePath(std::string_view p) {
      if (p.empty() || p.front() == '/' || p.find('\0') != std::string_view::npos ||
          p.find('\\') != std::string_view::npos || p.find(':') != std::string_view::npos) {
        return false;
      }
      std::size_t pos = 0;
      while (pos <= p.size()) {
        const std::size_t slash = p.find('/', pos);
        const std::size_t len = (slash == std::string_view::npos) ? (p.size() - pos) : (slash - pos);
        const std::string_view seg = p.substr(pos, len);
        if (seg.empty() || seg == "." || seg == "..") {
          return false;
        }
        if (slash == std::string_view::npos) {
          break;
        }
        pos = slash + 1u;
      }
      return true;
    }

    bool isExecutableFile(const fs::path& p) noexcept {
#if defined(_WIN32)
      static_cast<void>(p);
      return false;
#else
      std::error_code ec;
      const auto st = fs::status(p, ec);
      if (ec) {
        return false;
      }
      const auto exec_mask = fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec;
      return (st.permissions() & exec_mask) != fs::perms::none;
#endif
    }

    bool setExecutableBit(const fs::path& p, bool executable) noexcept {
#if defined(_WIN32)
      static_cast<void>(p);
      static_cast<void>(executable);
      return true;
#else
      std::error_code ec;
      const auto exec_mask = fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec;
      if (executable) {
        fs::permissions(p, exec_mask, fs::perm_options::add, ec);
      } else {
        fs::permissions(p, exec_mask, fs::perm_options::remove, ec);
      }
      return !ec;
#endif
    }

    struct ScannedFile {
      fs::path abs_path;
      std::string rel_path;
      bool executable{false};
      std::uintmax_t size{0u};
    };

    bool collectFiles(const fs::path& root, std::map<std::string, ScannedFile>& out, std::string& err_out) {
      std::error_code ec;
      if (fs::is_regular_file(root, ec) && !ec) {
        ScannedFile sf;
        sf.abs_path = root;
        sf.rel_path = pathToUtf8(root.filename());
        sf.executable = isExecutableFile(root);
        sf.size = fs::file_size(root, ec);
        if (ec) {
          err_out = "Failed to stat file: " + pathToUtf8(root);
          return false;
        }
        out.emplace(sf.rel_path, std::move(sf));
        return true;
      }
      ec.clear();
      if (!fs::is_directory(root, ec) || ec) {
        err_out = "Path does not exist or is neither file nor directory: " + pathToUtf8(root);
        return false;
      }
      for (const auto& entry :
           fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec)) {
        if (ec) {
          err_out = "Failed iterating directory " + pathToUtf8(root) + ": " + ec.message();
          return false;
        }
        std::error_code fec;
        if (!entry.is_regular_file(fec) || fec) {
          continue;
        }
        const fs::path rel = fs::relative(entry.path(), root, fec);
        if (fec) {
          err_out = "Failed computing relative path for: " + pathToUtf8(entry.path());
          return false;
        }
        std::string rel_str = pathToGenericUtf8(rel);
        if (!isSafeRelativePath(rel_str)) {
          err_out = "Unsafe relative path encountered: " + rel_str;
          return false;
        }
        ScannedFile sf;
        sf.abs_path = entry.path();
        sf.rel_path = rel_str;
        sf.executable = isExecutableFile(entry.path());
        sf.size = entry.file_size(fec);
        if (fec) {
          err_out = "Failed to stat file: " + pathToUtf8(entry.path());
          return false;
        }
        out.emplace(std::move(rel_str), std::move(sf));
      }
      return true;
    }

    bool addEncodedPayload(fpak::Builder& builder,
                           uint64_t entry_id,
                           std::span<const uint8_t> new_bytes,
                           const std::vector<uint8_t>* base_bytes,
                           const std::string& compression,
                           bool no_delta,
                           std::string& err_out) {
      const bool use_delta = !no_delta && (base_bytes != nullptr);
      if (compression == "none") {
        builder.add(entry_id, new_bytes, static_cast<uint8_t>(RefletEntryKind::Asset));
        return true;
      }
      if (compression == "auto") {
        const std::optional<std::span<const uint8_t>> base_opt =
            use_delta ? std::optional<std::span<const uint8_t>>(*base_bytes) : std::nullopt;
        builder.addAutoEncoded(entry_id, new_bytes, base_opt, static_cast<uint8_t>(RefletEntryKind::Asset));
        return true;
      }
      if (compression == "zstd") {
        if (use_delta) {
          if (!builder.addDelta(entry_id, *base_bytes, new_bytes, fpak::DeltaCodec::Zstd,
                                static_cast<uint8_t>(RefletEntryKind::Asset))) {
            err_out = "Zstd delta encoding failed.";
            return false;
          }
          return true;
        }
        if (!builder.addCompressed(entry_id, new_bytes, fpak::CompressionCodec::Zstd,
                                   static_cast<uint8_t>(RefletEntryKind::Asset))) {
          err_out = "Zstd compression failed.";
          return false;
        }
        return true;
      }
      if (compression == "lzma") {
        if (use_delta) {
          if (!builder.addDelta(entry_id, *base_bytes, new_bytes, fpak::DeltaCodec::Lzma,
                                static_cast<uint8_t>(RefletEntryKind::Asset))) {
            err_out = "LZMA delta encoding failed.";
            return false;
          }
          return true;
        }
        if (!builder.addCompressed(entry_id, new_bytes, fpak::CompressionCodec::Lzma,
                                   static_cast<uint8_t>(RefletEntryKind::Asset))) {
          err_out = "LZMA compression failed.";
          return false;
        }
        return true;
      }
      err_out = "Unknown compression mode: " + compression;
      return false;
    }

  }  // namespace

  int runDiffCommand(const DiffOptions& opts) {
    if (opts.base_path.empty() || opts.new_path.empty() || opts.out_path.empty()) {
      std::fprintf(stderr, "ERROR: --base, --new, and --out are required.\n");
      return 1;
    }
    if (!opts.ed25519_key.empty() && !opts.hmac_key.empty()) {
      std::fprintf(stderr, "ERROR: --ed25519-key and --key are mutually exclusive.\n");
      return 1;
    }

    std::optional<std::array<uint8_t, 32>> ed_seed;
    if (!opts.ed25519_key.empty()) {
      std::string kerr;
      ed_seed = reflet::compiler::loadKey32(opts.ed25519_key, kerr);
      if (!ed_seed) {
        std::fprintf(stderr, "ERROR: %s\n", kerr.c_str());
        return 1;
      }
    }

    const fs::path base_p(opts.base_path);
    const fs::path new_p(opts.new_path);
    std::error_code ec;
    const bool base_is_file = fs::is_regular_file(base_p, ec);
    ec.clear();
    const bool new_is_file = fs::is_regular_file(new_p, ec);
    ec.clear();
    const bool base_is_dir = fs::is_directory(base_p, ec);
    ec.clear();
    const bool new_is_dir = fs::is_directory(new_p, ec);

    if (!((base_is_file && new_is_file) || (base_is_dir && new_is_dir))) {
      std::fprintf(stderr, "ERROR: --base and --new must both be regular files or both be directories.\n");
      return 1;
    }

    std::map<std::string, ScannedFile> base_files;
    std::map<std::string, ScannedFile> new_files;
    std::string err;
    if (!collectFiles(base_p, base_files, err) || !collectFiles(new_p, new_files, err)) {
      std::fprintf(stderr, "ERROR: %s\n", err.c_str());
      return 1;
    }

    // In single-file mode, pair them under new file's basename even if filenames differ.
    if (base_is_file && new_is_file && base_files.size() == 1u && new_files.size() == 1u) {
      const std::string key = new_files.begin()->first;
      ScannedFile bfile = std::move(base_files.begin()->second);
      bfile.rel_path = key;
      base_files.clear();
      base_files.emplace(key, std::move(bfile));
    }

    fpak::Builder builder;
    json manifest_files = json::array();
    std::size_t added = 0u;
    std::size_t modified = 0u;
    std::size_t deleted = 0u;
    std::uint64_t raw_bytes = 0u;

    const std::string compression = toLowerAscii(opts.compression);

    for (const auto& [rel, nf] : new_files) {
      const auto new_bytes = readAllBytes(nf.abs_path);
      if (!new_bytes) {
        std::fprintf(stderr, "ERROR: Failed to read %s\n", pathToUtf8(nf.abs_path).c_str());
        return 1;
      }
      const std::string new_sha = reflet::compiler::toHex(fpak::Sha256::hash(*new_bytes));
      const uint64_t entry_id = fpak::fnv1a64(rel);

      const auto bit = base_files.find(rel);
      std::optional<std::vector<uint8_t>> base_bytes;
      std::string base_sha;
      bool is_modified = false;
      if (bit != base_files.end()) {
        base_bytes = readAllBytes(bit->second.abs_path);
        if (!base_bytes) {
          std::fprintf(stderr, "ERROR: Failed to read %s\n", pathToUtf8(bit->second.abs_path).c_str());
          return 1;
        }
        base_sha = reflet::compiler::toHex(fpak::Sha256::hash(*base_bytes));
        if (base_sha == new_sha && bit->second.executable == nf.executable) {
          continue;  // unchanged
        }
        is_modified = true;
      }

      if (!addEncodedPayload(builder, entry_id, *new_bytes, base_bytes ? &(*base_bytes) : nullptr, compression,
                             opts.no_delta, err)) {
        std::fprintf(stderr, "ERROR: %s (%s)\n", err.c_str(), rel.c_str());
        return 1;
      }

      raw_bytes += new_bytes->size();
      if (is_modified) {
        ++modified;
      } else {
        ++added;
      }

      manifest_files.push_back({
          {"path", rel},
          {"entry_id", formatIdHex(entry_id)},
          {"action", "upsert"},
          {"base_sha256", base_sha},
          {"target_sha256", new_sha},
          {"target_size", new_bytes->size()},
          {"executable", nf.executable},
      });
    }

    for (const auto& [rel, bf] : base_files) {
      if (new_files.contains(rel)) {
        continue;
      }
      const auto base_bytes = readAllBytes(bf.abs_path);
      const std::string base_sha = base_bytes ? reflet::compiler::toHex(fpak::Sha256::hash(*base_bytes)) : "";
      const uint64_t entry_id = fpak::fnv1a64(rel);
      builder.addTombstone(entry_id, static_cast<uint8_t>(RefletEntryKind::Asset));
      ++deleted;

      manifest_files.push_back({
          {"path", rel},
          {"entry_id", formatIdHex(entry_id)},
          {"action", "delete"},
          {"base_sha256", base_sha},
          {"target_sha256", ""},
          {"target_size", 0},
          {"executable", false},
      });
    }

    json manifest;
    manifest["schema"] = reflet::compiler::fpatchManifestSchemaVersion();
    manifest["version"] = opts.version;
    manifest["base_version"] = opts.base_version;
    manifest["files"] = std::move(manifest_files);
    const std::string manifest_str = manifest.dump(2) + "\n";
    builder.add(kManifestEntryId,
                std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(manifest_str.data()), manifest_str.size()),
                static_cast<uint8_t>(RefletEntryKind::Asset));

    std::vector<uint8_t> archive;
    const char* sig_label = "SHA-256";
    if (ed_seed) {
      archive = builder.buildEd25519(*ed_seed);
      sig_label = "Ed25519";
    } else if (!opts.hmac_key.empty()) {
      const std::span<const uint8_t> key_bytes(reinterpret_cast<const uint8_t*>(opts.hmac_key.data()),
                                               opts.hmac_key.size());
      archive = builder.build(fpak::flags::kHasHmacSha256, key_bytes);
      sig_label = "HMAC-SHA256";
    } else {
      archive = builder.build(fpak::flags::kHasSha256);
    }

    if (archive.empty()) {
      std::fprintf(stderr, "ERROR: Failed to serialize .fpatch archive.\n");
      return 1;
    }

    const fs::path out_p(opts.out_path);
    if (!writeAllBytes(out_p, archive)) {
      std::fprintf(stderr, "ERROR: Failed to write %s\n", opts.out_path.c_str());
      return 1;
    }

    double saved_pct = 0.0;
    if (raw_bytes > 0u && archive.size() < raw_bytes) {
      saved_pct = 100.0 * static_cast<double>(raw_bytes - archive.size()) / static_cast<double>(raw_bytes);
    }
    std::printf("Wrote %s (%zu bytes, signed=%s, compression=%s, delta=%s)\n", opts.out_path.c_str(), archive.size(),
                sig_label, compression.c_str(), opts.no_delta ? "off" : "on");
    std::printf("  files: +%zu added, ~%zu modified, -%zu deleted (raw=%" PRIu64 " B, saved=%.1f%%)\n", added, modified,
                deleted, raw_bytes, saved_pct);
    return 0;
  }

  int runApplyCommand(const ApplyOptions& opts) {
    if (opts.patch_path.empty() || opts.target_path.empty()) {
      std::fprintf(stderr, "ERROR: --patch and --target are required.\n");
      return 1;
    }
    const auto raw = readAllBytes(fs::path(opts.patch_path));
    if (!raw) {
      std::fprintf(stderr, "ERROR: Failed to read patch file: %s\n", opts.patch_path.c_str());
      return 1;
    }

    std::optional<fpak::View> view;
    fpak::Status status = fpak::Status::Ok;
    if (!opts.ed25519_pub.empty()) {
      std::string kerr;
      const auto pub = reflet::compiler::loadKey32(opts.ed25519_pub, kerr);
      if (!pub) {
        std::fprintf(stderr, "ERROR: %s\n", kerr.c_str());
        return 1;
      }
      view = fpak::View::mountEd25519(*raw, *pub, &status);
    } else {
      const std::span<const uint8_t> key_bytes(reinterpret_cast<const uint8_t*>(opts.hmac_key.data()),
                                               opts.hmac_key.size());
      view = fpak::View::mount(*raw, key_bytes, &status);
    }
    if (!view) {
      std::fprintf(stderr, "ERROR: Patch verification failed: %s\n", fpakStatusString(status));
      return 1;
    }

    std::vector<uint8_t> manifest_bytes;
    if (view->decodeEntry(kManifestEntryId, std::nullopt, manifest_bytes) != fpak::Status::Ok) {
      std::fprintf(stderr, "ERROR: Missing or corrupt __reflet_file_patch_manifest entry.\n");
      return 1;
    }

    json manifest;
    try {
      manifest = json::parse(manifest_bytes.begin(), manifest_bytes.end());
    } catch (const json::exception& e) {
      std::fprintf(stderr, "ERROR: Invalid manifest JSON: %s\n", e.what());
      return 1;
    }
    if (!manifest.is_object() || manifest.value("schema", 0) != reflet::compiler::fpatchManifestSchemaVersion() ||
        !manifest.contains("files") || !manifest["files"].is_array()) {
      std::fprintf(stderr, "ERROR: Unsupported file patch manifest schema.\n");
      return 1;
    }

    const auto& files = manifest["files"];
    const fs::path target_p(opts.target_path);
    std::error_code ec;
    const bool target_is_dir = fs::is_directory(target_p, ec);
    ec.clear();
    const bool single_file_mode = !target_is_dir && files.size() == 1u;

    struct PlannedOp {
      std::string rel_path;
      fs::path dest_path;
      fs::path staged_path;
      fs::path backup_path;
      bool is_delete{false};
      bool is_skipped{false};
      bool executable{false};
      bool existed_before{false};
      std::vector<uint8_t> decoded;
    };

    std::vector<PlannedOp> ops;
    ops.reserve(files.size());
    std::size_t skipped_count = 0u;

    // Phase 1: Validate all entries, base hashes, decoded payloads, and target hashes BEFORE touching disk.
    for (const auto& item : files) {
      if (!item.is_object()) {
        std::fprintf(stderr, "ERROR: Malformed file entry in manifest.\n");
        return 1;
      }
      const std::string rel = item.value("path", "");
      if (!isSafeRelativePath(rel)) {
        std::fprintf(stderr, "ERROR: Unsafe path in manifest: '%s'\n", rel.c_str());
        return 1;
      }
      const auto id_opt = item.contains("entry_id") ? parseEntryId(item["entry_id"]) : std::nullopt;
      if (!id_opt) {
        std::fprintf(stderr, "ERROR: Invalid entry_id for '%s'.\n", rel.c_str());
        return 1;
      }
      const std::string action = item.value("action", "");
      const std::string base_sha = toLowerAscii(item.value("base_sha256", ""));
      const std::string target_sha = toLowerAscii(item.value("target_sha256", ""));
      const std::uint64_t target_size = item.value("target_size", std::uint64_t{0u});
      const bool executable = item.value("executable", false);

      PlannedOp op;
      op.rel_path = rel;
      op.dest_path = single_file_mode ? target_p : (target_p / fs::path(rel));
      op.executable = executable;
      op.existed_before = fs::is_regular_file(op.dest_path, ec);
      ec.clear();

      std::optional<std::vector<uint8_t>> base_bytes;
      if (op.existed_before) {
        base_bytes = readAllBytes(op.dest_path);
        if (!base_bytes) {
          std::fprintf(stderr, "ERROR: Failed to read existing target file: %s\n", pathToUtf8(op.dest_path).c_str());
          return 1;
        }
      }

      if (action == "delete") {
        op.is_delete = true;
        if (!op.existed_before) {
          op.is_skipped = true;
          ++skipped_count;
          ops.push_back(std::move(op));
          continue;
        }
      } else if (action == "upsert") {
        op.is_delete = false;
        // Idempotent fast-path: if target already matches target_size + target_sha256, skip decoding/writing.
        if (base_bytes && base_bytes->size() == target_size &&
            reflet::compiler::toHex(fpak::Sha256::hash(*base_bytes)) == target_sha) {
          if (!opts.dry_run && executable) {
            static_cast<void>(setExecutableBit(op.dest_path, true));
          }
          op.is_skipped = true;
          ++skipped_count;
          ops.push_back(std::move(op));
          continue;
        }
      } else {
        std::fprintf(stderr, "ERROR: Unknown manifest action '%s' for '%s'.\n", action.c_str(), rel.c_str());
        return 1;
      }

      if (!base_sha.empty()) {
        if (!base_bytes) {
          std::fprintf(stderr, "ERROR: Base file missing for '%s' (expected sha256=%s).\n", rel.c_str(),
                       base_sha.c_str());
          return 1;
        }
        const std::string actual_base_sha = reflet::compiler::toHex(fpak::Sha256::hash(*base_bytes));
        if (actual_base_sha != base_sha) {
          std::fprintf(stderr, "ERROR: Base SHA-256 mismatch for '%s'.\n", rel.c_str());
          return 1;
        }
      }

      if (!op.is_delete) {
        const std::optional<std::span<const uint8_t>> base_span =
            base_bytes ? std::optional<std::span<const uint8_t>>(*base_bytes) : std::nullopt;
        const fpak::Status dec_st = view->decodeEntry(*id_opt, base_span, op.decoded);
        if (dec_st != fpak::Status::Ok) {
          std::fprintf(stderr, "ERROR: Failed to decode '%s': %s\n", rel.c_str(), fpakStatusString(dec_st));
          return 1;
        }
        if (op.decoded.size() != target_size) {
          std::fprintf(stderr, "ERROR: Decoded size mismatch for '%s' (got %zu, expected %" PRIu64 ").\n", rel.c_str(),
                       op.decoded.size(), target_size);
          return 1;
        }
        const std::string actual_sha = reflet::compiler::toHex(fpak::Sha256::hash(op.decoded));
        if (actual_sha != target_sha) {
          std::fprintf(stderr, "ERROR: Decoded SHA-256 mismatch for '%s'.\n", rel.c_str());
          return 1;
        }
      }

      ops.push_back(std::move(op));
    }

    if (opts.dry_run) {
      std::printf("Dry run OK (%zu operation(s), skipped=%zu):\n", ops.size(), skipped_count);
      for (const auto& op : ops) {
        std::printf("  [%s] %s%s\n", op.is_skipped ? "SKIP" : (op.is_delete ? "DELETE" : "UPSERT"), op.rel_path.c_str(),
                    op.executable ? " (+x)" : "");
      }
      return 0;
    }

    // Phase 2: Prepare backup dir and stage all temp files.
    const bool own_backup_dir = opts.backup_dir.empty();
    fs::path backup_root;
    if (own_backup_dir) {
      const fs::path parent = target_p.parent_path().empty() ? fs::current_path(ec) : target_p.parent_path();
      ec.clear();
      backup_root = parent / (".reflet_apply_backup_" + pathToUtf8(target_p.filename()));
      fs::remove_all(backup_root, ec);
      ec.clear();
    } else {
      backup_root = fs::path(opts.backup_dir);
    }
    fs::create_directories(backup_root, ec);
    if (ec) {
      std::fprintf(stderr, "ERROR: Failed to create backup dir %s: %s\n", pathToUtf8(backup_root).c_str(),
                   ec.message().c_str());
      return 1;
    }

    auto cleanupStaged = [&]() {
      std::error_code cec;
      for (const auto& op : ops) {
        if (!op.staged_path.empty()) {
          fs::remove(op.staged_path, cec);
          cec.clear();
        }
      }
      if (own_backup_dir) {
        fs::remove_all(backup_root, cec);
      }
    };

    for (std::size_t i = 0; i < ops.size(); ++i) {
      auto& op = ops[i];
      if (op.is_skipped) {
        continue;
      }
      if (!op.dest_path.parent_path().empty()) {
        fs::create_directories(op.dest_path.parent_path(), ec);
        if (ec) {
          std::fprintf(stderr, "ERROR: Failed to create parent dir for %s: %s\n", pathToUtf8(op.dest_path).c_str(),
                       ec.message().c_str());
          cleanupStaged();
          return 1;
        }
      }
      if (op.existed_before) {
        op.backup_path = backup_root / (std::to_string(i) + ".bak");
        fs::copy_file(op.dest_path, op.backup_path, fs::copy_options::overwrite_existing, ec);
        if (ec) {
          std::fprintf(stderr, "ERROR: Failed to back up %s: %s\n", pathToUtf8(op.dest_path).c_str(),
                       ec.message().c_str());
          cleanupStaged();
          return 1;
        }
      }
      if (!op.is_delete) {
        op.staged_path = op.dest_path;
        op.staged_path += ".reflet_tmp";
        if (!writeAllBytes(op.staged_path, op.decoded) || !setExecutableBit(op.staged_path, op.executable)) {
          std::fprintf(stderr, "ERROR: Failed to stage %s\n", pathToUtf8(op.staged_path).c_str());
          cleanupStaged();
          return 1;
        }
      }
    }

    // Phase 3: Commit atomically; roll back ALL previously committed operations on any failure.
    std::size_t committed = 0u;
    bool commit_ok = true;
    for (const auto& op : ops) {
      if (op.is_skipped) {
        ++committed;
        continue;
      }
      if (op.is_delete) {
        if (op.existed_before) {
          fs::remove(op.dest_path, ec);
          if (ec) {
            std::fprintf(stderr, "ERROR: Failed to delete %s: %s\n", pathToUtf8(op.dest_path).c_str(),
                         ec.message().c_str());
            commit_ok = false;
            break;
          }
        }
      } else {
        fs::rename(op.staged_path, op.dest_path, ec);
        if (ec) {
          std::fprintf(stderr, "ERROR: Failed to commit %s: %s\n", pathToUtf8(op.dest_path).c_str(),
                       ec.message().c_str());
          commit_ok = false;
          break;
        }
      }
      ++committed;
    }

    if (!commit_ok) {
      std::error_code rec;
      for (std::size_t i = committed; i-- > 0;) {
        const auto& op = ops[i];
        if (op.is_skipped) {
          continue;
        }
        if (op.existed_before && !op.backup_path.empty()) {
          fs::copy_file(op.backup_path, op.dest_path, fs::copy_options::overwrite_existing, rec);
          rec.clear();
        } else if (!op.is_delete) {
          fs::remove(op.dest_path, rec);
          rec.clear();
        }
      }
      cleanupStaged();
      std::fprintf(stderr, "Rolled back all changes after apply failure.\n");
      return 1;
    }

    if (own_backup_dir) {
      fs::remove_all(backup_root, ec);
    }
    std::printf("Applied %zu operation(s) to %s (skipped=%zu).\n", ops.size() - skipped_count, opts.target_path.c_str(),
                skipped_count);
    return 0;
  }

}  // namespace reflet::cli

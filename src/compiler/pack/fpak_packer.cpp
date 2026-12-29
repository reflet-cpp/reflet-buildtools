#include "compiler/pack/fpak_packer.h"

#include "compiler/util/fs_util.h"
#include "compiler/util/hex.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fpak/builder.hpp>
#include <span>
#include <string_view>
#include <system_error>

namespace reflet::compiler {

  namespace {

    namespace fs = std::filesystem;

    bool globMatch(std::string_view pattern, std::string_view text) noexcept {
      std::size_t p = 0;
      std::size_t t = 0;
      std::size_t star = std::string_view::npos;
      std::size_t match = 0;

      while (t < text.size()) {
        if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == text[t])) {
          ++p;
          ++t;
        } else if (p < pattern.size() && pattern[p] == '*') {
          star = p++;
          match = t;
        } else if (star != std::string_view::npos) {
          p = star + 1u;
          t = ++match;
        } else {
          return false;
        }
      }
      while (p < pattern.size() && pattern[p] == '*') {
        ++p;
      }
      return p == pattern.size();
    }

    bool isExcluded(const PackOptions& opts, std::string_view entry_name, std::string_view filename) noexcept {
      for (const auto& pat : opts.excludes) {
        if (globMatch(pat, entry_name) || globMatch(pat, filename)) {
          return true;
        }
      }
      return false;
    }

    RefletEntryKind resolveKind(RefletEntryKind kind, std::string_view filename) noexcept {
      if (kind == RefletEntryKind::Shader && filename.rfind("cs_", 0) == 0) {
        return RefletEntryKind::ComputeShader;
      }
      return kind;
    }

    bool addSingleFile(fpak::Builder& builder,
                       const fs::path& p,
                       RefletEntryKind kind,
                       std::string_view entry_name,
                       const PackOptions& opts,
                       std::size_t& count) {
      const std::string fname = pathToUtf8(p.filename());
      if (isExcluded(opts, entry_name, fname)) {
        return true;
      }
      std::vector<uint8_t> bytes;
      if (!readFileBytes(p, bytes)) {
        std::fprintf(stderr, "[refletc pack] warning: failed to read %s\n", pathToUtf8(p).c_str());
        return false;
      }
      const RefletEntryKind effective_kind = resolveKind(kind, fname);
      const std::string comp = toLowerAscii(opts.compression);
      if (comp == "lz4") {
        if (!builder.addCompressed(entry_name, bytes, fpak::CompressionCodec::Lz4,
                                   static_cast<uint8_t>(effective_kind))) {
          std::fprintf(stderr, "[refletc pack] warning: lz4 failed for %s; storing raw\n", pathToUtf8(p).c_str());
          builder.add(entry_name, bytes, static_cast<uint8_t>(effective_kind), fpak::entry_flags::kNone);
        }
      } else if (comp == "zstd") {
        if (!builder.addCompressed(entry_name, bytes, fpak::CompressionCodec::Zstd,
                                   static_cast<uint8_t>(effective_kind))) {
          std::fprintf(stderr, "[refletc pack] warning: zstd failed for %s; storing raw\n", pathToUtf8(p).c_str());
          builder.add(entry_name, bytes, static_cast<uint8_t>(effective_kind), fpak::entry_flags::kNone);
        }
      } else if (comp == "lzma") {
        if (!builder.addCompressed(entry_name, bytes, fpak::CompressionCodec::Lzma,
                                   static_cast<uint8_t>(effective_kind))) {
          std::fprintf(stderr, "[refletc pack] warning: lzma failed for %s; storing raw\n", pathToUtf8(p).c_str());
          builder.add(entry_name, bytes, static_cast<uint8_t>(effective_kind), fpak::entry_flags::kNone);
        }
      } else if (comp == "auto") {
        builder.addAutoEncoded(entry_name, bytes, std::nullopt, static_cast<uint8_t>(effective_kind));
      } else {
        builder.add(entry_name, bytes, static_cast<uint8_t>(effective_kind), fpak::entry_flags::kNone);
      }
      ++count;
      if (opts.verbose) {
        std::printf("  + %.*s (kind=%u, %zu B)\n", static_cast<int>(entry_name.size()), entry_name.data(),
                    static_cast<unsigned>(effective_kind), bytes.size());
      }
      return true;
    }

    void addDirectoryEntries(fpak::Builder& builder,
                             const fs::path& dir,
                             RefletEntryKind kind,
                             const PackOptions& opts,
                             std::string_view ext_filter,
                             std::size_t& count) {
      std::error_code ec;
      if (!fs::exists(dir, ec) || ec || !fs::is_directory(dir, ec) || ec) {
        return;
      }
      std::vector<fs::path> files;
      for (const auto& entry : fs::recursive_directory_iterator(dir, ec)) {
        if (ec) {
          break;
        }
        std::error_code fec;
        if (!entry.is_regular_file(fec) || fec) {
          continue;
        }
        const fs::path& p = entry.path();
        if (!ext_filter.empty() && pathToUtf8(p.extension()) != ext_filter) {
          continue;
        }
        files.push_back(p);
      }
      std::sort(files.begin(), files.end());
      for (const auto& p : files) {
        std::error_code rec;
        std::string entry_name =
            opts.preserve_dirs ? pathToGenericUtf8(fs::relative(p, dir, rec)) : pathToUtf8(p.filename());
        if (rec || entry_name.empty()) {
          entry_name = pathToUtf8(p.filename());
        }
        static_cast<void>(addSingleFile(builder, p, kind, entry_name, opts, count));
      }
    }

  }  // namespace

  int runPackCommand(const PackOptions& opts) {
    if (opts.out_path.empty()) {
      std::fprintf(stderr, "[refletc pack] error: --out is required\n");
      return 1;
    }

    fpak::Builder builder;
    std::size_t packed_count = 0;

    for (const auto& d : opts.shader_dirs) {
      addDirectoryEntries(builder, fs::path(d), RefletEntryKind::Shader, opts, {}, packed_count);
    }
    for (const auto& f : opts.shader_files) {
      const fs::path p(f);
      static_cast<void>(
          addSingleFile(builder, p, RefletEntryKind::Shader, pathToUtf8(p.filename()), opts, packed_count));
    }
    for (const auto& d : opts.font_dirs) {
      addDirectoryEntries(builder, fs::path(d), RefletEntryKind::FontFmts, opts, ".fmts", packed_count);
    }
    for (const auto& f : opts.font_files) {
      const fs::path p(f);
      static_cast<void>(
          addSingleFile(builder, p, RefletEntryKind::FontFmts, pathToUtf8(p.filename()), opts, packed_count));
    }
    for (const auto& d : opts.asset_dirs) {
      addDirectoryEntries(builder, fs::path(d), RefletEntryKind::Asset, opts, {}, packed_count);
    }
    for (const auto& f : opts.asset_files) {
      const fs::path p(f);
      static_cast<void>(
          addSingleFile(builder, p, RefletEntryKind::Asset, pathToUtf8(p.filename()), opts, packed_count));
    }
    for (const auto& d : opts.pipeline_dirs) {
      addDirectoryEntries(builder, fs::path(d), RefletEntryKind::PipelineBlob, opts, {}, packed_count);
    }
    for (const auto& f : opts.pipeline_files) {
      const fs::path p(f);
      static_cast<void>(
          addSingleFile(builder, p, RefletEntryKind::PipelineBlob, pathToUtf8(p.filename()), opts, packed_count));
    }

    const bool sign = !opts.no_sign;
    std::vector<uint8_t> bytes;
    const char* sign_mode = "none";
    if (!opts.ed25519_key.empty()) {
      std::string kerr;
      const auto seed = loadKey32(opts.ed25519_key, kerr);
      if (!seed) {
        std::fprintf(stderr, "[refletc pack] error: %s\n", kerr.c_str());
        return 1;
      }
      bytes = builder.buildEd25519(*seed);
      sign_mode = "ed25519";
    } else {
      const std::span<const uint8_t> key_span(reinterpret_cast<const uint8_t*>(opts.hmac_key.data()),
                                              opts.hmac_key.size());
      const uint16_t hdr_flags =
          !sign ? fpak::flags::kNone : (opts.hmac_key.empty() ? fpak::flags::kHasSha256 : fpak::flags::kHasHmacSha256);
      bytes = builder.build(hdr_flags, key_span);
      sign_mode = !sign ? "none" : (opts.hmac_key.empty() ? "sha256" : "hmac-sha256");
    }
    std::string io_err;
    if (!writeFileAtomic(fs::path(opts.out_path), bytes, &io_err)) {
      std::fprintf(stderr, "[refletc pack] error: failed to write %s (%s)\n", opts.out_path.c_str(), io_err.c_str());
      return 1;
    }
    std::printf("[refletc pack] wrote %s (%zu entries, %zu bytes, signed=%s)\n", opts.out_path.c_str(), packed_count,
                bytes.size(), sign_mode);
    return 0;
  }

}  // namespace reflet::compiler

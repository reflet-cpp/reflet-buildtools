#include "compiler/embed/file_embedder.h"

#include "compiler/util/fs_util.h"
#include "compiler/util/hex.h"
#include "compiler/util/schema_registry.h"
#include "compiler/util/template_render.h"

#include <fpak/hash.hpp>
#include <fpak/lz4_block.hpp>
#include <nlohmann/json.hpp>
#include <vector>

namespace reflet::compiler {

  namespace {

    namespace fs = std::filesystem;

    std::string formatIdHex(uint64_t id) {
      char buf[24];
      std::snprintf(buf, sizeof(buf), "0x%016llxULL", static_cast<unsigned long long>(id));
      return std::string(buf);
    }

    // Attempts LZ4-HC compression; falls back to raw bytes when compressed >= 95% of raw.
    void preparePayload(const std::vector<uint8_t>& raw,
                        std::string_view compression,
                        std::vector<uint8_t>& stored_out,
                        uint32_t& uncompressed_size_out,
                        std::string& codec_out) {
      stored_out = raw;
      uncompressed_size_out = 0u;
      codec_out = "none";
      if (toLowerAscii(compression) != "lz4" || raw.size() < 32u || raw.size() > 0xFFFFFFFFu) {
        return;
      }
      std::vector<uint8_t> compressed;
      if (fpak::lz4::compressBlockHC(raw, compressed) && compressed.size() < (raw.size() * 95u) / 100u) {
        stored_out = std::move(compressed);
        uncompressed_size_out = static_cast<uint32_t>(raw.size());
        codec_out = "lz4";
      }
    }

    std::string buildHexByteList(const std::vector<uint8_t>& bytes) {
      static constexpr char kHex[] = "0123456789abcdef";
      std::string out;
      out.reserve(bytes.size() * 5u);
      for (const uint8_t b : bytes) {
        out.append("0x");
        out.push_back(kHex[(b >> 4u) & 0x0Fu]);
        out.push_back(kHex[b & 0x0Fu]);
        out.push_back(',');
      }
      return out;
    }

    std::vector<std::string> readNonEmptyLines(const fs::path& list_path, std::string* err) {
      std::string content;
      if (!readTextFile(list_path, content, err)) {
        return {};
      }
      std::vector<std::string> lines;
      std::size_t pos = 0;
      while (pos <= content.size()) {
        std::size_t nl = content.find('\n', pos);
        const bool has_nl = (nl != std::string::npos);
        const std::size_t end = has_nl ? nl : content.size();
        std::string_view line(content.data() + pos, end - pos);
        if (!line.empty() && line.back() == '\r') {
          line.remove_suffix(1u);
        }
        if (!line.empty()) {
          lines.emplace_back(line);
        }
        if (!has_nl) {
          break;
        }
        pos = nl + 1u;
      }
      return lines;
    }

  }  // namespace

  bool embedSingleFile(const fs::path& input_file,
                       const fs::path& output_cpp,
                       std::string_view var_namespace,
                       std::string_view var_name_override,
                       std::string* err,
                       bool strip_names,
                       std::string_view compression) {
    std::vector<uint8_t> raw;
    if (!readFileBytes(input_file, raw, err)) {
      return false;
    }

    std::vector<uint8_t> stored;
    uint32_t uncompressed_size = 0u;
    std::string codec;
    preparePayload(raw, compression, stored, uncompressed_size, codec);

    const std::string var_name =
        var_name_override.empty() ? makeCIdentifier(pathToUtf8(input_file.filename())) : std::string(var_name_override);

    nlohmann::json ctx = {
        {"namespace", std::string(var_namespace)},
        {"var_name", var_name},
        {"is_empty", stored.empty()},
        {"strip_names", strip_names},
        {"uncompressed_size", uncompressed_size},
        {"hex_bytes", stored.empty() ? std::string() : buildHexByteList(stored)},
    };

    std::string rendered;
    if (!renderCompilerTemplate("embed_file.cpp.inja", ctx, rendered, err)) {
      return false;
    }
    return writeFileIfChanged(output_cpp, rendered, err);
  }

  bool embedFileRegistry(const EmbedRegistryOptions& opts, std::string* err) {
    std::string read_err;
    const auto files = readNonEmptyLines(opts.file_list_path, &read_err);
    if (!read_err.empty()) {
      if (err) {
        *err = read_err;
      }
      return false;
    }

    const bool use_lz4 = (toLowerAscii(opts.compression) == "lz4");
    const fs::path sidecar_dir = opts.source_path.parent_path() / "_lz4";

    nlohmann::json items = nlohmann::json::array();
    nlohmann::json manifest_entries = nlohmann::json::array();
    std::size_t total_raw = 0u;
    std::size_t total_stored = 0u;
    for (const auto& f : files) {
      const fs::path p(f);
      const std::string fname = pathToUtf8(p.filename());
      const std::string var_name = makeCIdentifier(fname);
      const uint64_t id = fpak::fnv1a64(var_name);
      bool is_empty = false;
      bool inline_hex = false;
      std::string hex_bytes;
      fs::path embed_path = p;
      uint32_t uncompressed_size = 0u;
      std::string codec = "none";
      std::size_t raw_bytes = 0u;
      std::size_t stored_bytes = 0u;

      if (use_lz4) {
        std::vector<uint8_t> raw;
        if (!readFileBytes(p, raw, err)) {
          return false;
        }
        std::vector<uint8_t> stored;
        preparePayload(raw, opts.compression, stored, uncompressed_size, codec);
        raw_bytes = raw.size();
        stored_bytes = stored.size();
        is_empty = stored.empty();
        if (uncompressed_size > 0u) {
          if (opts.use_cpp_embed) {
            std::error_code ec;
            fs::create_directories(sidecar_dir, ec);
            const fs::path sidecar = sidecar_dir / (var_name + ".lz4");
            if (!writeFileIfChangedBytes(sidecar, stored, err)) {
              return false;
            }
            embed_path = sidecar;
          } else {
            inline_hex = true;
            hex_bytes = buildHexByteList(stored);
          }
        }
      } else if (opts.use_cpp_embed) {
        std::error_code ec;
        const auto sz = fs::file_size(p, ec);
        if (ec) {
          if (err) {
            *err = "Failed to stat file for #embed: " + f;
          }
          return false;
        }
        is_empty = (sz == 0u);
        raw_bytes = static_cast<std::size_t>(sz);
        stored_bytes = raw_bytes;
      }

      total_raw += raw_bytes;
      total_stored += stored_bytes;
      items.push_back({
          {"var_name", var_name},
          {"id_hex", formatIdHex(id)},
          {"embed_path", pathToGenericUtf8(embed_path)},
          {"is_empty", is_empty},
          {"inline_hex", inline_hex},
          {"hex_bytes", std::move(hex_bytes)},
          {"uncompressed_size", uncompressed_size},
      });
      manifest_entries.push_back({
          {"id", formatIdHex(id)},
          {"kind", "asset"},
          {"name", var_name},
          {"filename", fname},
          {"raw_bytes", raw_bytes},
          {"stored_bytes", stored_bytes},
          {"codec", codec},
          {"storage", "embedded"},
      });
    }

    if (!opts.manifest_out.empty()) {
      nlohmann::json manifest = {
          {"schema", assetsManifestSchema()},   {"kind", "files"},
          {"namespace", opts.var_namespace},    {"compression", use_lz4 ? "lz4" : "none"},
          {"strip_names", opts.strip_names},    {"total_raw_bytes", total_raw},
          {"total_stored_bytes", total_stored}, {"entries", std::move(manifest_entries)},
      };
      if (!writeFileIfChanged(opts.manifest_out, manifest.dump(2) + "\n", err)) {
        return false;
      }
    }

    nlohmann::json ctx = {
        {"namespace", opts.var_namespace},
        {"include_name", opts.include_name},
        {"use_cpp_embed", opts.use_cpp_embed},
        {"strip_names", opts.strip_names},
        {"count", files.size()},
        {"items", std::move(items)},
    };

    std::string hdr;
    std::string src;
    if (!renderCompilerTemplate("embed_files.h.inja", ctx, hdr, err) ||
        !renderCompilerTemplate("embed_files.cpp.inja", ctx, src, err)) {
      return false;
    }
    return writeFileIfChanged(opts.header_path, hdr, err) && writeFileIfChanged(opts.source_path, src, err);
  }

}  // namespace reflet::compiler

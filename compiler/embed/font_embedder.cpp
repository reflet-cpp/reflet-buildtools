#include "compiler/embed/font_embedder.h"

#include "compiler/util/fs_util.h"
#include "compiler/util/schema_registry.h"
#include "compiler/util/template_render.h"

#include <cstdio>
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

  bool embedFontRegistry(const EmbedRegistryOptions& opts, std::string* err) {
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
      const std::string fname_wle = pathToUtf8(p.stem());  // Matches CMake NAME_WLE
      const std::string var_name = makeCIdentifier(fname);
      const uint64_t id = fpak::fnv1a64(fname_wle);
      bool is_empty = false;
      fs::path embed_path = p;
      uint32_t uncompressed_size = 0u;
      std::string codec = "none";
      std::size_t raw_bytes = 0u;
      std::size_t stored_bytes = 0u;

      if (use_lz4 && opts.use_cpp_embed) {
        std::vector<uint8_t> raw;
        if (!readFileBytes(p, raw, err)) {
          return false;
        }
        raw_bytes = raw.size();
        stored_bytes = raw.size();
        is_empty = raw.empty();
        if (raw.size() >= 32u && raw.size() <= 0xFFFFFFFFu) {
          std::vector<uint8_t> compressed;
          if (fpak::lz4::compressBlockHC(raw, compressed) && compressed.size() < (raw.size() * 95u) / 100u) {
            std::error_code ec;
            fs::create_directories(sidecar_dir, ec);
            const fs::path sidecar = sidecar_dir / (var_name + ".lz4");
            if (!writeFileIfChangedBytes(sidecar, compressed, err)) {
              return false;
            }
            embed_path = sidecar;
            uncompressed_size = static_cast<uint32_t>(raw.size());
            stored_bytes = compressed.size();
            codec = "lz4";
          }
        }
      } else if (opts.use_cpp_embed) {
        std::error_code ec;
        const auto sz = fs::file_size(p, ec);
        if (ec) {
          if (err) {
            *err = "Failed to stat font file for #embed: " + f;
          }
          return false;
        }
        is_empty = (sz == 0);
        raw_bytes = static_cast<std::size_t>(sz);
        stored_bytes = raw_bytes;
      }

      total_raw += raw_bytes;
      total_stored += stored_bytes;
      items.push_back({
          {"name", fname_wle},
          {"filename", fname},
          {"var_name", var_name},
          {"id_hex", formatIdHex(id)},
          {"embed_path", pathToGenericUtf8(embed_path)},
          {"is_empty", is_empty},
          {"uncompressed_size", uncompressed_size},
      });
      manifest_entries.push_back({
          {"id", formatIdHex(id)},
          {"kind", "font"},
          {"name", fname_wle},
          {"filename", fname},
          {"raw_bytes", raw_bytes},
          {"stored_bytes", stored_bytes},
          {"codec", codec},
          {"storage", "embedded"},
      });
    }

    if (!opts.manifest_out.empty()) {
      nlohmann::json manifest = {
          {"schema", assetsManifestSchema()},   {"kind", "fonts"},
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
    if (!renderCompilerTemplate("embed_fonts.h.inja", ctx, hdr, err) ||
        !renderCompilerTemplate("embed_fonts.cpp.inja", ctx, src, err)) {
      return false;
    }
    return writeFileIfChanged(opts.header_path, hdr, err) && writeFileIfChanged(opts.source_path, src, err);
  }

}  // namespace reflet::compiler

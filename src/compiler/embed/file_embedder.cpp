#include "compiler/embed/file_embedder.h"

#include "compiler/util/fs_util.h"
#include "compiler/util/template_render.h"

#include <nlohmann/json.hpp>
#include <vector>

namespace reflet::compiler {

  namespace {

    namespace fs = std::filesystem;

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
                       std::string* err) {
    std::vector<uint8_t> bytes;
    if (!readFileBytes(input_file, bytes, err)) {
      return false;
    }

    const std::string var_name =
        var_name_override.empty() ? makeCIdentifier(pathToUtf8(input_file.filename())) : std::string(var_name_override);

    nlohmann::json ctx = {
        {"namespace", std::string(var_namespace)},
        {"var_name", var_name},
        {"is_empty", bytes.empty()},
        {"hex_bytes", bytes.empty() ? std::string() : buildHexByteList(bytes)},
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

    nlohmann::json items = nlohmann::json::array();
    for (const auto& f : files) {
      const fs::path p(f);
      const std::string var_name = makeCIdentifier(pathToUtf8(p.filename()));
      bool is_empty = false;
      if (opts.use_cpp_embed) {
        std::error_code ec;
        const auto sz = fs::file_size(p, ec);
        if (ec) {
          if (err) {
            *err = "Failed to stat file for #embed: " + f;
          }
          return false;
        }
        is_empty = (sz == 0);
      }
      items.push_back({
          {"var_name", var_name},
          {"embed_path", pathToGenericUtf8(p)},
          {"is_empty", is_empty},
      });
    }

    nlohmann::json ctx = {
        {"namespace", opts.var_namespace}, {"include_name", opts.include_name}, {"use_cpp_embed", opts.use_cpp_embed},
        {"count", files.size()},           {"items", std::move(items)},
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

#include "tool/shader_lowerer.h"

#include "tool/shader_block_parser.h"

#include <cstring>
#include <fstream>
#include <sstream>

namespace reflet::tool {

  namespace {

    namespace fs = std::filesystem;

    bool isIdentChar(char c) noexcept {
      return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
    }

    bool isHorizSpace(char c) noexcept {
      return c == ' ' || c == '\t';
    }

    bool isSpace(char c) noexcept {
      return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    }

    char laneChar(uint32_t lane, bool& ok) noexcept {
      ok = true;
      switch (lane) {
        case 0u:
          return 'x';
        case 1u:
          return 'y';
        case 2u:
          return 'z';
        case 3u:
          return 'w';
        default:
          ok = false;
          return 'x';
      }
    }

    bool rewriteArrayAccess(std::string& text,
                            std::string_view inst,
                            std::string_view field,
                            uint32_t base_slot,
                            std::string_view arr_name,
                            const fs::path& input_shader,
                            std::string* err) {
      std::string needle;
      needle.reserve(inst.size() + 1u + field.size() + 1u);
      needle.append(inst);
      needle.push_back('.');
      needle.append(field);
      needle.push_back('[');

      std::string out;
      out.reserve(text.size() + 64u);
      std::size_t cursor = 0;

      while (cursor < text.size()) {
        const std::size_t pos = text.find(needle, cursor);
        if (pos == std::string::npos) {
          out.append(text, cursor, text.size() - cursor);
          break;
        }

        const bool left_ok = (pos == 0u) || !isIdentChar(text[pos - 1u]);
        if (!left_ok) {
          const std::size_t next = pos + needle.size();
          out.append(text, cursor, next - cursor);
          cursor = next;
          continue;
        }

        out.append(text, cursor, pos - cursor);
        const std::size_t expr_start = pos + needle.size();
        int depth = 1;
        std::size_t idx = expr_start;
        std::size_t close_idx = std::string::npos;
        while (idx < text.size()) {
          if (text[idx] == '[') {
            ++depth;
          } else if (text[idx] == ']') {
            --depth;
            if (depth == 0) {
              close_idx = idx;
              break;
            }
          }
          ++idx;
        }

        if (close_idx == std::string::npos) {
          if (err) {
            *err = "Reflet: Unmatched '[' in '" + needle + "...' while lowering '" + input_shader.string() + "'";
          }
          return false;
        }

        const std::string_view expr(text.data() + expr_start, close_idx - expr_start);
        out.append(arr_name);
        out.push_back('[');
        if (base_slot != 0u) {
          out.append(std::to_string(base_slot));
          out.append(" + ");
        }
        out.push_back('(');
        out.append(expr);
        out.append(")]");
        cursor = close_idx + 1u;
      }

      text = std::move(out);
      return true;
    }

    void rewriteExprAccess(std::string& text,
                           std::string_view inst,
                           std::string_view field,
                           std::string_view replacement) {
      std::string needle;
      needle.reserve(inst.size() + 1u + field.size());
      needle.append(inst);
      needle.push_back('.');
      needle.append(field);

      std::string out;
      out.reserve(text.size() + 64u);
      std::size_t cursor = 0;

      while (cursor < text.size()) {
        const std::size_t pos = text.find(needle, cursor);
        if (pos == std::string::npos) {
          out.append(text, cursor, text.size() - cursor);
          break;
        }

        const std::size_t after = pos + needle.size();
        const bool left_ok = (pos == 0u) || !isIdentChar(text[pos - 1u]);
        const bool right_ok = (after >= text.size()) || !isIdentChar(text[after]);
        if (left_ok && right_ok) {
          out.append(text, cursor, pos - cursor);
          out.append(replacement);
          cursor = after;
        } else {
          out.append(text, cursor, after - cursor);
          cursor = after;
        }
      }

      text = std::move(out);
    }

    void rewriteSamplerDecl(std::string& text, std::string_view old_name, uint32_t slot) {
      static constexpr std::string_view kKinds[] = {"SAMPLER2DARRAY", "SAMPLER2D", "SAMPLER3D", "SAMPLERCUBE"};
      const std::string slot_str = std::to_string(slot);
      const std::string canon = "s_" + slot_str;

      std::string out;
      out.reserve(text.size());
      std::size_t cursor = 0;

      while (cursor < text.size()) {
        std::size_t pos = text.find("SAMPLER", cursor);
        if (pos == std::string::npos) {
          out.append(text, cursor, text.size() - cursor);
          break;
        }

        out.append(text, cursor, pos - cursor);

        std::string_view matched_kind;
        for (const auto kind : kKinds) {
          if (std::string_view(text).substr(pos, kind.size()) == kind) {
            matched_kind = kind;
            break;
          }
        }
        if (matched_kind.empty() || (pos > 0u && isIdentChar(text[pos - 1u]))) {
          out.append(text, pos, 7u);
          cursor = pos + 7u;
          continue;
        }

        std::size_t i = pos + matched_kind.size();
        while (i < text.size() && isSpace(text[i])) {
          ++i;
        }
        if (i >= text.size() || text[i] != '(') {
          out.append(text, pos, matched_kind.size());
          cursor = pos + matched_kind.size();
          continue;
        }
        ++i;
        while (i < text.size() && isSpace(text[i])) {
          ++i;
        }
        if (std::string_view(text).substr(i, old_name.size()) != old_name) {
          out.append(text, pos, matched_kind.size());
          cursor = pos + matched_kind.size();
          continue;
        }
        i += old_name.size();
        while (i < text.size() && isSpace(text[i])) {
          ++i;
        }
        if (i >= text.size() || text[i] != ',') {
          out.append(text, pos, matched_kind.size());
          cursor = pos + matched_kind.size();
          continue;
        }
        ++i;
        while (i < text.size() && isSpace(text[i])) {
          ++i;
        }
        if (std::string_view(text).substr(i, slot_str.size()) != slot_str) {
          out.append(text, pos, matched_kind.size());
          cursor = pos + matched_kind.size();
          continue;
        }
        i += slot_str.size();
        if (i < text.size() && (text[i] == 'u' || text[i] == 'U')) {
          ++i;
        }
        while (i < text.size() && isSpace(text[i])) {
          ++i;
        }
        if (i >= text.size() || text[i] != ')') {
          out.append(text, pos, matched_kind.size());
          cursor = pos + matched_kind.size();
          continue;
        }
        ++i;

        out.append(matched_kind);
        out.push_back('(');
        out.append(canon);
        out.append(", ");
        out.append(slot_str);
        out.push_back(')');
        cursor = i;
      }

      text = std::move(out);
    }

    void rewriteSamplerIdent(std::string& text, std::string_view old_name, std::string_view new_name) {
      std::string out;
      out.reserve(text.size() + 32u);
      std::size_t cursor = 0;

      while (cursor < text.size()) {
        const std::size_t pos = text.find(old_name, cursor);
        if (pos == std::string::npos) {
          out.append(text, cursor, text.size() - cursor);
          break;
        }

        // Skip replacement inside preprocessor directives (#include / #define).
        const std::size_t last_nl = text.rfind('\n', pos);
        const std::size_t line_start = (last_nl == std::string::npos) ? 0u : (last_nl + 1u);
        std::size_t p = line_start;
        while (p < pos && isHorizSpace(text[p])) {
          ++p;
        }
        const bool is_directive = (p < text.size() && text[p] == '#');

        const bool left_ok = (pos == 0u) || (!isIdentChar(text[pos - 1u]) && text[pos - 1u] != '.');
        const std::size_t after = pos + old_name.size();
        const bool right_ok = (after >= text.size()) || !isIdentChar(text[after]);

        if (!is_directive && left_ok && right_ok) {
          out.append(text, cursor, pos - cursor);
          out.append(new_name);
          cursor = after;
        } else {
          out.append(text, cursor, after - cursor);
          cursor = after;
        }
      }

      text = std::move(out);
    }

    bool replaceBlockSpan(std::string& text,
                          std::size_t block_start,
                          std::size_t block_end,
                          uint32_t total_vec4s,
                          std::string_view arr_name,
                          const fs::path& input_shader,
                          std::string* err) {
      if (block_end <= block_start || block_end > text.size()) {
        if (err) {
          *err = "Reflet: Failed to locate uniform block span for replacement in '" + input_shader.string() + "'";
        }
        return false;
      }
      std::string replacement = "uniform vec4 ";
      replacement.append(arr_name);
      replacement.push_back('[');
      replacement.append(std::to_string(total_vec4s));
      replacement.append("];");
      text.replace(block_start, block_end - block_start, replacement);
      return true;
    }

    bool parseIncludeLine(std::string_view line, std::string_view& out_inc, bool& out_angle) {
      std::size_t i = 0;
      while (i < line.size() && isHorizSpace(line[i])) {
        ++i;
      }
      if (i >= line.size() || line[i] != '#') {
        return false;
      }
      ++i;
      while (i < line.size() && isHorizSpace(line[i])) {
        ++i;
      }
      if (line.substr(i, 7u) != "include") {
        return false;
      }
      i += 7u;
      if (i >= line.size() || !isHorizSpace(line[i])) {
        return false;
      }
      while (i < line.size() && isHorizSpace(line[i])) {
        ++i;
      }
      if (i >= line.size() || (line[i] != '"' && line[i] != '<')) {
        return false;
      }
      out_angle = (line[i] == '<');
      const char close_ch = out_angle ? '>' : '"';
      ++i;
      const std::size_t start = i;
      while (i < line.size() && line[i] != close_ch && line[i] != '"' && line[i] != '>') {
        ++i;
      }
      if (i == start || i >= line.size() || line[i] != close_ch) {
        return false;
      }
      out_inc = line.substr(start, i - start);
      return true;
    }

    bool inlineBlockInclude(std::string_view text,
                            const fs::path& base_dir,
                            std::span<const fs::path> include_dirs,
                            const fs::path& target_file,
                            const std::string& lowered_block_text,
                            std::string& out_text,
                            int depth) {
      if (depth > 64) {
        return false;
      }
      const std::string target_key = target_file.lexically_normal().generic_string();
      std::string result;
      result.reserve(text.size() + lowered_block_text.size());
      bool did_inline = false;

      std::size_t pos = 0;
      while (pos <= text.size()) {
        const std::size_t nl = text.find('\n', pos);
        const bool has_nl = (nl != std::string_view::npos);
        const std::size_t line_end = has_nl ? nl : text.size();
        const std::string_view line = text.substr(pos, line_end - pos);

        bool replaced_this_line = false;
        if (!did_inline) {
          std::string_view inc;
          bool is_angle = false;
          if (parseIncludeLine(line, inc, is_angle) && !isSkippedShaderHeader(inc)) {
            const fs::path resolved = resolveShaderInclude(inc, base_dir, include_dirs, is_angle);
            if (!resolved.empty()) {
              if (resolved.lexically_normal().generic_string() == target_key) {
                result.append(lowered_block_text);
                did_inline = true;
                replaced_this_line = true;
              } else {
                std::string nested_raw;
                std::string nested_out;
                if (readTextFile(resolved, nested_raw) &&
                    inlineBlockInclude(nested_raw, resolved.parent_path(), include_dirs, target_file,
                                       lowered_block_text, nested_out, depth + 1)) {
                  result.append(nested_out);
                  did_inline = true;
                  replaced_this_line = true;
                }
              }
            }
          }
        }

        if (!replaced_this_line) {
          result.append(line);
        }
        if (!has_nl) {
          break;
        }
        result.push_back('\n');
        pos = nl + 1u;
      }

      if (did_inline) {
        out_text = std::move(result);
        return true;
      }
      return false;
    }

  }  // namespace

  bool readFileBytes(const fs::path& path, std::vector<uint8_t>& out, std::string* err) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) {
      if (err) {
        *err = "Failed to open file: " + path.string();
      }
      return false;
    }
    const std::streampos end_pos = in.tellg();
    if (end_pos < 0) {
      if (err) {
        *err = "Failed to determine file size: " + path.string();
      }
      return false;
    }
    out.resize(static_cast<std::size_t>(end_pos));
    in.seekg(0, std::ios::beg);
    if (!out.empty()) {
      in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
      if (!in) {
        if (err) {
          *err = "Failed to read file: " + path.string();
        }
        return false;
      }
    }
    return true;
  }

  bool readTextFile(const fs::path& path, std::string& out, std::string* err) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
      if (err) {
        *err = "Failed to open file: " + path.string();
      }
      return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    if (in.bad()) {
      if (err) {
        *err = "Failed to read file: " + path.string();
      }
      return false;
    }
    out = std::move(ss).str();
    return true;
  }

  bool writeFileIfChangedBytes(const fs::path& path, std::span<const uint8_t> data, std::string* err) {
    std::error_code ec;
    if (fs::exists(path, ec) && !ec) {
      const auto existing_size = fs::file_size(path, ec);
      if (!ec && existing_size == data.size()) {
        std::vector<uint8_t> existing;
        if (readFileBytes(path, existing, nullptr) && existing.size() == data.size() &&
            (data.empty() || std::memcmp(existing.data(), data.data(), data.size()) == 0)) {
          return true;
        }
      }
    }

    const fs::path parent = path.parent_path();
    if (!parent.empty()) {
      fs::create_directories(parent, ec);
      if (ec) {
        if (err) {
          *err = "Failed to create directory '" + parent.string() + "': " + ec.message();
        }
        return false;
      }
    }

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
      if (err) {
        *err = "Failed to open output file for writing: " + path.string();
      }
      return false;
    }
    if (!data.empty()) {
      out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    }
    out.flush();
    if (!out) {
      if (err) {
        *err = "Failed to write output file: " + path.string();
      }
      return false;
    }
    return true;
  }

  bool writeFileIfChanged(const fs::path& path, std::string_view content, std::string* err) {
    const std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(content.data()), content.size());
    return writeFileIfChangedBytes(path, bytes, err);
  }

  bool copyFileIfDifferent(const fs::path& src, const fs::path& dst, std::string* err) {
    std::vector<uint8_t> bytes;
    if (!readFileBytes(src, bytes, err)) {
      return false;
    }
    return writeFileIfChangedBytes(dst, bytes, err);
  }

  std::string_view inferShaderStage(const fs::path& input_path) {
    const std::string stem = input_path.stem().string();
    if (stem.starts_with("vs_")) {
      return "vs";
    }
    if (stem.starts_with("cs_")) {
      return "cs";
    }
    return "fs";
  }

  bool lowerShaderFile(const fs::path& input_shader,
                       const fs::path& output_shader,
                       std::string_view stage,
                       std::span<const fs::path> include_dirs,
                       std::string* err) {
    const std::string effective_stage = stage.empty() ? std::string(inferShaderStage(input_shader)) : std::string(stage);
    std::string_view u_arr;
    if (effective_stage == "vs") {
      u_arr = "u_vp";
    } else if (effective_stage == "fs" || effective_stage == "cs") {
      u_arr = "u_p";
    } else {
      if (err) {
        *err = "Reflet: Unknown SHADER_STAGE '" + effective_stage + "' for '" + input_shader.string() +
               "' (expected vs, fs, or cs)";
      }
      return false;
    }

    std::error_code ec;
    const fs::path input_abs = fs::absolute(input_shader, ec).lexically_normal();
    if (ec || !fs::exists(input_abs, ec)) {
      if (err) {
        *err = "Reflet: Input shader does not exist: " + input_shader.string();
      }
      return false;
    }

    ParsedShaderBindings parsed;
    if (!parseShaderBindings(input_abs, include_dirs, parsed, err)) {
      return false;
    }

    if (!parsed.has_block) {
      return copyFileIfDifferent(input_abs, output_shader, err);
    }

    std::string src;
    if (!readTextFile(input_abs, src, err)) {
      return false;
    }

    const fs::path block_abs = fs::absolute(parsed.block_file, ec).lexically_normal();
    if (block_abs.generic_string() == input_abs.generic_string()) {
      if (!replaceBlockSpan(src, parsed.block_start, parsed.block_end, parsed.total_vec4s, u_arr, input_shader, err)) {
        return false;
      }
    } else {
      std::string blk_raw;
      if (!readTextFile(block_abs, blk_raw, err)) {
        return false;
      }
      if (!replaceBlockSpan(blk_raw, parsed.block_start, parsed.block_end, parsed.total_vec4s, u_arr, input_shader,
                            err)) {
        return false;
      }
      std::string inlined;
      if (!inlineBlockInclude(src, input_abs.parent_path(), include_dirs, block_abs, blk_raw, inlined, 0)) {
        if (err) {
          *err = "Reflet: Could not inline uniform block header '" + block_abs.string() + "' into '" +
                 input_abs.string() + "'";
        }
        return false;
      }
      src = std::move(inlined);
    }

    // Rewrite indexed vec4_array and mat4 accesses first so u.m[i] is never rewritten as mtxFromCols4(...)[i].
    for (const auto& field : parsed.fields) {
      if (field.kind == UniformFieldKind::Vec4Array || field.kind == UniformFieldKind::Mat4) {
        if (!rewriteArrayAccess(src, parsed.block_inst, field.name, field.vec4_slot, u_arr, input_shader, err)) {
          return false;
        }
      }
    }

    // Rewrite non-indexed scalar/vector/mat4 member accesses.
    for (const auto& field : parsed.fields) {
      const std::string slot_str = std::to_string(field.vec4_slot);
      switch (field.kind) {
        case UniformFieldKind::Float: {
          bool ok = false;
          const char lc = laneChar(field.lane_offset, ok);
          if (!ok) {
            if (err) {
              *err = "Reflet: Invalid lane offset '" + std::to_string(field.lane_offset) + "' (expected 0..3)";
            }
            return false;
          }
          std::string rep;
          rep.append(u_arr);
          rep.push_back('[');
          rep.append(slot_str);
          rep.append("].");
          rep.push_back(lc);
          rewriteExprAccess(src, parsed.block_inst, field.name, rep);
          break;
        }
        case UniformFieldKind::Int: {
          bool ok = false;
          const char lc = laneChar(field.lane_offset, ok);
          if (!ok) {
            if (err) {
              *err = "Reflet: Invalid lane offset '" + std::to_string(field.lane_offset) + "' (expected 0..3)";
            }
            return false;
          }
          std::string rep = "int(floatBitsToUint(";
          rep.append(u_arr);
          rep.push_back('[');
          rep.append(slot_str);
          rep.append("].");
          rep.push_back(lc);
          rep.append("))");
          rewriteExprAccess(src, parsed.block_inst, field.name, rep);
          break;
        }
        case UniformFieldKind::UInt: {
          bool ok = false;
          const char lc = laneChar(field.lane_offset, ok);
          if (!ok) {
            if (err) {
              *err = "Reflet: Invalid lane offset '" + std::to_string(field.lane_offset) + "' (expected 0..3)";
            }
            return false;
          }
          std::string rep = "floatBitsToUint(";
          rep.append(u_arr);
          rep.push_back('[');
          rep.append(slot_str);
          rep.append("].");
          rep.push_back(lc);
          rep.push_back(')');
          rewriteExprAccess(src, parsed.block_inst, field.name, rep);
          break;
        }
        case UniformFieldKind::Vec2: {
          std::string_view sw;
          if (field.lane_offset == 0u) {
            sw = "xy";
          } else if (field.lane_offset == 2u) {
            sw = "zw";
          } else {
            if (err) {
              *err = "Reflet: Invalid vec2 lane offset '" + std::to_string(field.lane_offset) + "' for '" +
                     parsed.block_name + "." + field.name + "' in '" + input_shader.string() + "'";
            }
            return false;
          }
          std::string rep;
          rep.append(u_arr);
          rep.push_back('[');
          rep.append(slot_str);
          rep.append("].");
          rep.append(sw);
          rewriteExprAccess(src, parsed.block_inst, field.name, rep);
          break;
        }
        case UniformFieldKind::Vec3: {
          std::string rep;
          rep.append(u_arr);
          rep.push_back('[');
          rep.append(slot_str);
          rep.append("].xyz");
          rewriteExprAccess(src, parsed.block_inst, field.name, rep);
          break;
        }
        case UniformFieldKind::Vec4: {
          std::string rep;
          rep.append(u_arr);
          rep.push_back('[');
          rep.append(slot_str);
          rep.push_back(']');
          rewriteExprAccess(src, parsed.block_inst, field.name, rep);
          break;
        }
        case UniformFieldKind::Mat4: {
          std::string rep = "mtxFromCols4(";
          for (uint32_t c = 0; c < 4u; ++c) {
            if (c > 0u) {
              rep.append(", ");
            }
            rep.append(u_arr);
            rep.push_back('[');
            rep.append(std::to_string(field.vec4_slot + c));
            rep.push_back(']');
          }
          rep.push_back(')');
          rewriteExprAccess(src, parsed.block_inst, field.name, rep);
          break;
        }
        case UniformFieldKind::Vec4Array:
          break;
      }
    }

    // Rewrite named SAMPLER2D/SAMPLER2DARRAY/SAMPLER3D/SAMPLERCUBE declarations and identifier uses.
    for (const auto& sampler : parsed.samplers) {
      const std::string canon = "s_" + std::to_string(sampler.slot);
      if (sampler.name != canon) {
        rewriteSamplerDecl(src, sampler.name, sampler.slot);
        rewriteSamplerIdent(src, sampler.name, canon);
      }
    }

    return writeFileIfChanged(output_shader, src, err);
  }

}  // namespace reflet::tool

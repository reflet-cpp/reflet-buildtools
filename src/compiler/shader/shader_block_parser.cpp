#include "compiler/shader/shader_block_parser.h"

#include <charconv>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

namespace reflet::compiler {

  namespace {

    namespace fs = std::filesystem;

    bool isIdentStart(char c) noexcept {
      return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
    }

    bool isIdentChar(char c) noexcept {
      return isIdentStart(c) || (c >= '0' && c <= '9');
    }

    bool isDigit(char c) noexcept {
      return c >= '0' && c <= '9';
    }

    bool isHorizSpace(char c) noexcept {
      return c == ' ' || c == '\t';
    }

    bool isSpace(char c) noexcept {
      return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    }

    bool readWholeText(const fs::path& path, std::string& out) {
      std::ifstream in(path, std::ios::binary);
      if (!in) {
        return false;
      }
      std::ostringstream ss;
      ss << in.rdbuf();
      out = std::move(ss).str();
      return !in.bad();
    }

    void collectSourcesRecursive(const fs::path& file_path,
                                 std::span<const fs::path> include_dirs,
                                 std::set<std::string>& visited,
                                 std::vector<fs::path>& ordered) {
      std::error_code ec;
      const fs::path abs = fs::absolute(file_path, ec).lexically_normal();
      if (ec || !fs::exists(abs, ec)) {
        return;
      }
      const std::string key = abs.generic_string();
      if (!visited.insert(key).second) {
        return;
      }
      ordered.push_back(abs);

      std::string raw;
      if (!readWholeText(abs, raw)) {
        return;
      }
      const std::string clean = stripShaderComments(raw);
      const fs::path dir = abs.parent_path();

      std::size_t pos = 0;
      while (pos < clean.size()) {
        std::size_t nl = clean.find('\n', pos);
        if (nl == std::string::npos) {
          nl = clean.size();
        }
        std::string_view line(clean.data() + pos, nl - pos);
        pos = nl + 1u;

        std::size_t i = 0;
        while (i < line.size() && isHorizSpace(line[i])) {
          ++i;
        }
        if (i >= line.size() || line[i] != '#') {
          continue;
        }
        ++i;
        while (i < line.size() && isHorizSpace(line[i])) {
          ++i;
        }
        if (line.substr(i, 7u) != "include") {
          continue;
        }
        i += 7u;
        if (i >= line.size() || !isHorizSpace(line[i])) {
          continue;
        }
        while (i < line.size() && isHorizSpace(line[i])) {
          ++i;
        }
        if (i >= line.size() || (line[i] != '"' && line[i] != '<')) {
          continue;
        }
        const bool is_angle = (line[i] == '<');
        const char close_ch = is_angle ? '>' : '"';
        ++i;
        const std::size_t start = i;
        while (i < line.size() && line[i] != close_ch && line[i] != '"' && line[i] != '>') {
          ++i;
        }
        if (i == start || i >= line.size() || line[i] != close_ch) {
          continue;
        }
        const std::string_view inc = line.substr(start, i - start);
        if (isSkippedShaderHeader(inc)) {
          continue;
        }
        const fs::path resolved = resolveShaderInclude(inc, dir, include_dirs, is_angle);
        if (!resolved.empty()) {
          collectSourcesRecursive(resolved, include_dirs, visited, ordered);
        }
      }
    }

    bool parseUnsignedIntLiteral(std::string_view sv, uint32_t& out) noexcept {
      if (sv.empty()) {
        return false;
      }
      if (sv.back() == 'u' || sv.back() == 'U') {
        sv.remove_suffix(1u);
      }
      if (sv.empty()) {
        return false;
      }
      for (char c : sv) {
        if (!isDigit(c)) {
          return false;
        }
      }
      uint32_t val = 0;
      const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), val);
      if (ec != std::errc{} || ptr != sv.data() + sv.size()) {
        return false;
      }
      out = val;
      return true;
    }

    void collectIntDefines(std::string_view clean_text, std::map<std::string, uint32_t, std::less<>>& defines) {
      std::size_t pos = 0;
      while (pos < clean_text.size()) {
        std::size_t nl = clean_text.find('\n', pos);
        if (nl == std::string_view::npos) {
          nl = clean_text.size();
        }
        std::string_view line = clean_text.substr(pos, nl - pos);
        pos = nl + 1u;

        std::size_t i = 0;
        while (i < line.size() && isHorizSpace(line[i])) {
          ++i;
        }
        if (i >= line.size() || line[i] != '#') {
          continue;
        }
        ++i;
        while (i < line.size() && isHorizSpace(line[i])) {
          ++i;
        }
        if (line.substr(i, 6u) != "define") {
          continue;
        }
        i += 6u;
        if (i >= line.size() || !isHorizSpace(line[i])) {
          continue;
        }
        while (i < line.size() && isHorizSpace(line[i])) {
          ++i;
        }
        if (i >= line.size() || !isIdentStart(line[i])) {
          continue;
        }
        const std::size_t name_start = i;
        while (i < line.size() && isIdentChar(line[i])) {
          ++i;
        }
        const std::string_view name = line.substr(name_start, i - name_start);
        if (i >= line.size() || !isHorizSpace(line[i])) {
          continue;
        }
        while (i < line.size() && isHorizSpace(line[i])) {
          ++i;
        }
        const std::size_t val_start = i;
        while (i < line.size() && !isHorizSpace(line[i])) {
          ++i;
        }
        const std::string_view val_sv = line.substr(val_start, i - val_start);
        while (i < line.size() && isHorizSpace(line[i])) {
          ++i;
        }
        if (i != line.size()) {
          continue;
        }
        uint32_t val = 0;
        if (parseUnsignedIntLiteral(val_sv, val)) {
          defines[std::string(name)] = val;
        }
      }
    }

    // Lexer helper over raw shader text tracking 1-based line numbers and skipping comments.
    class RawScanner {
     public:
      explicit RawScanner(std::string_view text) : text_(text) {
      }

      std::size_t pos() const noexcept {
        return pos_;
      }
      std::size_t line() const noexcept {
        return line_;
      }
      bool eof() const noexcept {
        return pos_ >= text_.size();
      }
      char peek(std::size_t off = 0) const noexcept {
        return (pos_ + off < text_.size()) ? text_[pos_ + off] : '\0';
      }

      char advance() noexcept {
        const char c = text_[pos_++];
        if (c == '\n') {
          ++line_;
        } else if (c == '\r') {
          if (pos_ < text_.size() && text_[pos_] == '\n') {
            ++pos_;
          }
          ++line_;
        }
        return c;
      }

      void skipWsAndComments() noexcept {
        while (!eof()) {
          const char c = peek();
          if (isSpace(c)) {
            advance();
          } else if (c == '/' && peek(1u) == '/') {
            pos_ += 2u;
            while (!eof() && peek() != '\n' && peek() != '\r') {
              ++pos_;
            }
          } else if (c == '/' && peek(1u) == '*') {
            pos_ += 2u;
            while (!eof()) {
              if (peek() == '*' && peek(1u) == '/') {
                pos_ += 2u;
                break;
              }
              advance();
            }
          } else {
            break;
          }
        }
      }

      std::string_view readIdent() noexcept {
        if (eof() || !isIdentStart(peek())) {
          return {};
        }
        const std::size_t start = pos_;
        while (!eof() && isIdentChar(peek())) {
          ++pos_;
        }
        return text_.substr(start, pos_ - start);
      }

      void seek(std::size_t pos, std::size_t line) noexcept {
        pos_ = pos;
        line_ = line;
      }

     private:
      std::string_view text_;
      std::size_t pos_{0};
      std::size_t line_{1};
    };

    struct FoundBlock {
      bool found{false};
      std::string name;
      std::string inst;
      std::size_t start{0};
      std::size_t end{0};
      std::size_t body_start{0};
      std::size_t body_end{0};
      std::size_t body_line{1};
      std::size_t block_line{1};
    };

    FoundBlock findUniformBlockInRaw(std::string_view raw) {
      FoundBlock result;
      RawScanner sc(raw);
      while (!sc.eof()) {
        sc.skipWsAndComments();
        if (sc.eof()) {
          break;
        }
        const std::size_t tok_pos = sc.pos();
        const std::size_t tok_line = sc.line();
        if (isIdentStart(sc.peek())) {
          const std::string_view word = sc.readIdent();
          if (word == "uniform") {
            const std::size_t save_pos = sc.pos();
            const std::size_t save_line = sc.line();

            sc.skipWsAndComments();
            const std::string_view block_name = sc.readIdent();
            if (!block_name.empty()) {
              sc.skipWsAndComments();
              if (!sc.eof() && sc.peek() == '{') {
                sc.advance();
                const std::size_t body_start = sc.pos();
                const std::size_t body_line = sc.line();
                int depth = 1;
                std::size_t body_end = std::string_view::npos;
                while (!sc.eof()) {
                  sc.skipWsAndComments();
                  if (sc.eof()) {
                    break;
                  }
                  const char c = sc.peek();
                  if (c == '{') {
                    ++depth;
                    sc.advance();
                  } else if (c == '}') {
                    --depth;
                    if (depth == 0) {
                      body_end = sc.pos();
                      sc.advance();
                      break;
                    }
                    sc.advance();
                  } else {
                    sc.advance();
                  }
                }
                if (body_end != std::string_view::npos) {
                  sc.skipWsAndComments();
                  const std::string_view inst = sc.readIdent();
                  if (!inst.empty()) {
                    sc.skipWsAndComments();
                    if (!sc.eof() && sc.peek() == ';') {
                      sc.advance();
                      result.found = true;
                      result.name = std::string(block_name);
                      result.inst = std::string(inst);
                      result.start = tok_pos;
                      result.end = sc.pos();
                      result.body_start = body_start;
                      result.body_end = body_end;
                      result.body_line = body_line;
                      result.block_line = tok_line;
                      return result;
                    }
                  }
                }
              }
            }
            sc.seek(save_pos, save_line);
          }
          continue;
        }
        sc.advance();
      }
      return result;
    }

    std::string collapseWhitespace(std::string_view sv) {
      std::string out;
      bool pending_space = false;
      for (char c : sv) {
        if (isSpace(c)) {
          if (!out.empty()) {
            pending_space = true;
          }
        } else {
          if (pending_space) {
            out.push_back(' ');
            pending_space = false;
          }
          out.push_back(c);
        }
      }
      return out;
    }

    std::string formatError(const fs::path& file, std::size_t line, const std::string& msg) {
      return file.string() + ":" + std::to_string(line) + ": Reflet: " + msg;
    }

    bool parseUniformFields(const std::string_view body,
                            const std::size_t start_line,
                            const std::string& block_name,
                            const fs::path& block_file,
                            const std::map<std::string, uint32_t, std::less<>>& defines,
                            std::vector<UniformField>& out_fields,
                            uint32_t& out_total_vec4s,
                            std::string* err) {
      RawScanner sc(body);
      uint32_t slot = 0;
      uint32_t lane = 0;

      while (!sc.eof()) {
        sc.skipWsAndComments();
        if (sc.eof()) {
          break;
        }
        const std::size_t stmt_line = start_line + sc.line() - 1u;
        const std::size_t stmt_start = sc.pos();
        std::vector<std::string> tokens;
        bool saw_semi = false;

        while (!sc.eof()) {
          sc.skipWsAndComments();
          if (sc.eof()) {
            break;
          }
          const char c = sc.peek();
          if (c == ';') {
            saw_semi = true;
            sc.advance();
            break;
          }
          if (isIdentStart(c)) {
            tokens.emplace_back(sc.readIdent());
          } else if (isDigit(c)) {
            const std::size_t num_start = sc.pos();
            while (!sc.eof() && isIdentChar(sc.peek())) {
              sc.advance();
            }
            tokens.emplace_back(body.substr(num_start, sc.pos() - num_start));
          } else {
            tokens.emplace_back(1u, sc.advance());
          }
        }

        if (tokens.empty()) {
          continue;
        }
        if (!saw_semi) {
          const std::string raw_stmt = collapseWhitespace(body.substr(stmt_start));
          if (err) {
            *err = formatError(block_file, stmt_line,
                               "Missing ';' after uniform block field '" + raw_stmt + "' in '" + block_name + "'");
          }
          return false;
        }

        auto isValidIdent = [](std::string_view tok) -> bool {
          if (tok.empty() || !isIdentStart(tok[0])) {
            return false;
          }
          for (char c : tok) {
            if (!isIdentChar(c)) {
              return false;
            }
          }
          return true;
        };

        auto reconstruct = [&]() {
          std::string s;
          for (std::size_t i = 0; i < tokens.size(); ++i) {
            if (i > 0) {
              s.push_back(' ');
            }
            s += tokens[i];
          }
          return s;
        };

        if (tokens.size() == 5u && tokens[0] == "vec4" && isValidIdent(tokens[1]) && tokens[2] == "[" &&
            tokens[4] == "]") {
          const std::string& fname = tokens[1];
          const std::string& raw_cnt = tokens[3];
          uint32_t cnt = 0;
          if (!parseUnsignedIntLiteral(raw_cnt, cnt)) {
            auto it = defines.find(raw_cnt);
            if (it == defines.end()) {
              if (err) {
                *err = formatError(
                    block_file, stmt_line,
                    "Cannot resolve array length '" + raw_cnt + "' for field '" + block_name + "." + fname + "'");
              }
              return false;
            }
            cnt = it->second;
          }
          if (cnt == 0u) {
            if (err) {
              *err =
                  formatError(block_file, stmt_line, "Array length must be > 0 for '" + block_name + "." + fname + "'");
            }
            return false;
          }
          if (lane != 0u) {
            ++slot;
            lane = 0u;
          }
          out_fields.push_back({UniformFieldKind::Vec4Array, fname, cnt, slot, 0u, 4u});
          slot += cnt;
          continue;
        }

        if (tokens.size() == 2u && isValidIdent(tokens[1])) {
          const std::string& type_tok = tokens[0];
          const std::string& fname = tokens[1];
          if (type_tok == "float" || type_tok == "int" || type_tok == "uint") {
            const UniformFieldKind kind = (type_tok == "float")
                                              ? UniformFieldKind::Float
                                              : (type_tok == "int" ? UniformFieldKind::Int : UniformFieldKind::UInt);
            if (lane > 3u) {
              ++slot;
              lane = 0u;
            }
            out_fields.push_back({kind, fname, 1u, slot, lane, 1u});
            ++lane;
            if (lane == 4u) {
              ++slot;
              lane = 0u;
            }
            continue;
          }
          if (type_tok == "vec2") {
            if (lane == 1u) {
              lane = 2u;
            } else if (lane > 2u) {
              ++slot;
              lane = 0u;
            }
            out_fields.push_back({UniformFieldKind::Vec2, fname, 1u, slot, lane, 2u});
            lane += 2u;
            if (lane == 4u) {
              ++slot;
              lane = 0u;
            }
            continue;
          }
          if (type_tok == "vec3") {
            if (lane != 0u) {
              ++slot;
              lane = 0u;
            }
            out_fields.push_back({UniformFieldKind::Vec3, fname, 1u, slot, 0u, 3u});
            lane = 3u;
            continue;
          }
          if (type_tok == "vec4") {
            if (lane != 0u) {
              ++slot;
              lane = 0u;
            }
            out_fields.push_back({UniformFieldKind::Vec4, fname, 1u, slot, 0u, 4u});
            ++slot;
            continue;
          }
          if (type_tok == "mat4") {
            if (lane != 0u) {
              ++slot;
              lane = 0u;
            }
            out_fields.push_back({UniformFieldKind::Mat4, fname, 4u, slot, 0u, 4u});
            slot += 4u;
            continue;
          }
        }

        if (err) {
          *err = formatError(block_file, stmt_line,
                             "Unsupported field syntax '" + reconstruct() + "' in uniform block '" + block_name +
                                 "'. Supported: float f;, int f;, uint f;, vec2 f;, vec3 f;, vec4 f;, vec4 f[N];, "
                                 "mat4 f;");
        }
        return false;
      }

      out_total_vec4s = slot + (lane > 0u ? 1u : 0u);
      return true;
    }

    void extractSamplers(std::string_view clean_text, std::vector<ResourceBinding>& out) {
      std::set<std::string> seen;
      RawScanner sc(clean_text);
      while (!sc.eof()) {
        if (!isIdentStart(sc.peek())) {
          sc.advance();
          continue;
        }
        const std::string_view ident = sc.readIdent();
        if (ident != "SAMPLER2D" && ident != "SAMPLER2DARRAY" && ident != "SAMPLER3D" && ident != "SAMPLERCUBE") {
          continue;
        }
        const std::size_t save_pos = sc.pos();
        const std::size_t save_line = sc.line();
        sc.skipWsAndComments();
        if (sc.eof() || sc.peek() != '(') {
          sc.seek(save_pos, save_line);
          continue;
        }
        sc.advance();
        sc.skipWsAndComments();
        const std::string_view name = sc.readIdent();
        if (name.empty()) {
          sc.seek(save_pos, save_line);
          continue;
        }
        sc.skipWsAndComments();
        if (sc.eof() || sc.peek() != ',') {
          sc.seek(save_pos, save_line);
          continue;
        }
        sc.advance();
        sc.skipWsAndComments();
        const std::size_t num_start = sc.pos();
        while (!sc.eof() && isIdentChar(sc.peek())) {
          sc.advance();
        }
        const std::string_view slot_sv = clean_text.substr(num_start, sc.pos() - num_start);
        uint32_t slot = 0;
        if (!parseUnsignedIntLiteral(slot_sv, slot)) {
          sc.seek(save_pos, save_line);
          continue;
        }
        sc.skipWsAndComments();
        if (sc.eof() || sc.peek() != ')') {
          sc.seek(save_pos, save_line);
          continue;
        }
        sc.advance();
        const std::string name_str(name);
        if (seen.insert(name_str).second) {
          out.push_back({name_str, slot});
        }
      }
    }

    void extractComputeBindings(std::string_view clean_text,
                                std::string_view prefix,
                                std::vector<ResourceBinding>& out) {
      std::set<std::string> seen;
      RawScanner sc(clean_text);
      const std::string ro = std::string(prefix) + "_RO";
      const std::string wo = std::string(prefix) + "_WO";
      const std::string rw = std::string(prefix) + "_RW";

      while (!sc.eof()) {
        if (!isIdentStart(sc.peek())) {
          sc.advance();
          continue;
        }
        const std::string_view ident = sc.readIdent();
        if (ident != ro && ident != wo && ident != rw) {
          continue;
        }
        const std::size_t save_pos = sc.pos();
        const std::size_t save_line = sc.line();
        sc.skipWsAndComments();
        if (sc.eof() || sc.peek() != '(') {
          sc.seek(save_pos, save_line);
          continue;
        }
        sc.advance();
        sc.skipWsAndComments();
        const std::string_view name = sc.readIdent();
        if (name.empty()) {
          sc.seek(save_pos, save_line);
          continue;
        }
        sc.skipWsAndComments();
        if (sc.eof() || sc.peek() != ',') {
          sc.seek(save_pos, save_line);
          continue;
        }
        sc.advance();
        sc.skipWsAndComments();
        const std::string_view type_name = sc.readIdent();
        if (type_name.empty()) {
          sc.seek(save_pos, save_line);
          continue;
        }
        sc.skipWsAndComments();
        if (sc.eof() || sc.peek() != ',') {
          sc.seek(save_pos, save_line);
          continue;
        }
        sc.advance();
        sc.skipWsAndComments();
        const std::size_t num_start = sc.pos();
        while (!sc.eof() && isIdentChar(sc.peek())) {
          sc.advance();
        }
        const std::string_view slot_sv = clean_text.substr(num_start, sc.pos() - num_start);
        uint32_t slot = 0;
        if (!parseUnsignedIntLiteral(slot_sv, slot)) {
          sc.seek(save_pos, save_line);
          continue;
        }
        sc.skipWsAndComments();
        if (sc.eof() || sc.peek() != ')') {
          sc.seek(save_pos, save_line);
          continue;
        }
        sc.advance();
        const std::string name_str(name);
        if (seen.insert(name_str).second) {
          out.push_back({name_str, slot});
        }
      }
    }

  }  // namespace

  std::string stripShaderComments(std::string_view text) {
    // Normalize CRLF/CR to LF.
    std::string norm;
    norm.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
      if (text[i] == '\r') {
        norm.push_back('\n');
        if (i + 1u < text.size() && text[i + 1u] == '\n') {
          ++i;
        }
      } else {
        norm.push_back(text[i]);
      }
    }

    std::string out;
    out.reserve(norm.size());
    std::size_t i = 0;
    while (i < norm.size()) {
      if (norm[i] == '/' && i + 1u < norm.size() && norm[i + 1u] == '*') {
        i += 2u;
        while (i < norm.size()) {
          if (norm[i] == '*' && i + 1u < norm.size() && norm[i + 1u] == '/') {
            i += 2u;
            break;
          }
          if (norm[i] == '\n') {
            out.push_back('\n');
          }
          ++i;
        }
      } else if (norm[i] == '/' && i + 1u < norm.size() && norm[i + 1u] == '/') {
        i += 2u;
        while (i < norm.size() && norm[i] != '\n') {
          ++i;
        }
      } else {
        out.push_back(norm[i]);
        ++i;
      }
    }
    return out;
  }

  bool isSkippedShaderHeader(std::string_view header_name) {
    const std::size_t slash = header_name.find_last_of("/\\");
    const std::string_view base = (slash == std::string_view::npos) ? header_name : header_name.substr(slash + 1u);
    return base == "bgfx_shader.sh" || base == "bgfx_compute.sh" || base == "shader_include.sh" ||
           base == "reflet_common.sh" || base.starts_with("bgfx_");
  }

  fs::path resolveShaderInclude(std::string_view inc_name,
                                const fs::path& base_dir,
                                std::span<const fs::path> include_dirs,
                                bool is_angle) {
    std::error_code ec;
    auto tryDir = [&](const fs::path& dir) -> fs::path {
      if (dir.empty()) {
        return {};
      }
      const fs::path candidate = dir / inc_name;
      if (fs::exists(candidate, ec) && !ec) {
        return fs::absolute(candidate, ec).lexically_normal();
      }
      return {};
    };

    if (is_angle) {
      for (const auto& dir : include_dirs) {
        if (fs::path found = tryDir(dir); !found.empty()) {
          return found;
        }
      }
      return tryDir(base_dir);
    }

    if (fs::path found = tryDir(base_dir); !found.empty()) {
      return found;
    }
    for (const auto& dir : include_dirs) {
      if (fs::path found = tryDir(dir); !found.empty()) {
        return found;
      }
    }
    return {};
  }

  bool parseShaderBindings(const fs::path& shader_file,
                           std::span<const fs::path> include_dirs,
                           ParsedShaderBindings& out,
                           std::string* err) {
    out = {};
    std::error_code ec;
    const fs::path root_abs = fs::absolute(shader_file, ec).lexically_normal();
    if (ec || !fs::exists(root_abs, ec)) {
      if (err) {
        *err = "Reflet: Shader file does not exist: " + shader_file.string();
      }
      return false;
    }

    std::set<std::string> visited;
    collectSourcesRecursive(root_abs, include_dirs, visited, out.included_files);

    std::map<std::string, uint32_t, std::less<>> defines;
    std::string all_clean;
    std::string block_raw;
    FoundBlock block_info;

    for (const auto& f : out.included_files) {
      std::string raw;
      if (!readWholeText(f, raw)) {
        if (err) {
          *err = "Reflet: Failed to read shader file: " + f.string();
        }
        return false;
      }
      const std::string clean = stripShaderComments(raw);
      collectIntDefines(clean, defines);
      all_clean += clean;
      all_clean.push_back('\n');

      if (!block_info.found) {
        FoundBlock fb = findUniformBlockInRaw(raw);
        if (fb.found) {
          block_info = std::move(fb);
          out.block_file = f;
          block_raw = std::move(raw);
        }
      }
    }

    if (block_info.found) {
      out.has_block = true;
      out.block_name = block_info.name;
      out.block_inst = block_info.inst;
      out.block_start = block_info.start;
      out.block_end = block_info.end;

      const std::string_view body(block_raw.data() + block_info.body_start,
                                  block_info.body_end - block_info.body_start);
      if (!parseUniformFields(body, block_info.body_line, out.block_name, out.block_file, defines, out.fields,
                              out.total_vec4s, err)) {
        return false;
      }
      if (out.total_vec4s == 0u) {
        if (err) {
          *err = formatError(out.block_file, block_info.block_line,
                             "Uniform block '" + out.block_name + "' must contain at least one field");
        }
        return false;
      }
      extractSamplers(all_clean, out.samplers);
    }

    const std::string stem = root_abs.stem().string();
    if (stem.starts_with("cs_")) {
      extractComputeBindings(all_clean, "BUFFER", out.buffers);
      extractComputeBindings(all_clean, "IMAGE2D", out.images);
    }

    return true;
  }

  std::string_view uniformFieldKindName(UniformFieldKind kind) noexcept {
    switch (kind) {
      case UniformFieldKind::Float:
        return "float";
      case UniformFieldKind::Int:
        return "int";
      case UniformFieldKind::UInt:
        return "uint";
      case UniformFieldKind::Vec2:
        return "vec2";
      case UniformFieldKind::Vec3:
        return "vec3";
      case UniformFieldKind::Vec4:
        return "vec4";
      case UniformFieldKind::Vec4Array:
        return "vec4_array";
      case UniformFieldKind::Mat4:
        return "mat4";
    }
    return "unknown";
  }

}  // namespace reflet::compiler
